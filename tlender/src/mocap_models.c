#include "mocap_models.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "net_http.h"
#include "platform.h"
#include "platform_files.h"
#include "tflite_onnx.h"
#include "tl_crypto.h"
#include "zip_read.h"

// The three files made from MediaPipe's face_landmarker.task (its entries, converted)
static const char* const k_face_entries[3] = { "face_detector.tflite", "face_landmarks_detector.tflite", "face_blendshapes.tflite" };
static const char* const k_face_files[3] = { "mp_face_detector.onnx", "mp_face_landmarks.onnx", "mp_face_blendshapes.onnx" };
// MC8: the two of hand_landmarker.task (the palm detector, the 21 landmarks)
static const char* const k_hand_entries[2] = { "hand_detector.tflite", "hand_landmarks_detector.tflite" };
static const char* const k_hand_files[2] = { "mp_hand_detector.onnx", "mp_hand_landmarks.onnx" };

// The MediaPipe bundles: their TFLite entries and the ONNX files made of them (0: not a bundle)
static int bundle_files(const MocapModelInfo* m, const char* const** entries, const char* const** files) {
    if (m->kind == MOCAP_MODEL_FACE) return *entries = k_face_entries, *files = k_face_files, 3;
    if (m->kind == MOCAP_MODEL_HAND) return *entries = k_hand_entries, *files = k_hand_files, 2;
    return 0;
}

// Licenses confirmed on 2026-11-19: MMPose (RTMW, the YOLOX of the HumanArt detector) Apache 2.0, the repository's
// LICENSE; MediaPipe's BlazeFace, Face Mesh V2 and Blendshape V2 model cards "Licensed under Apache License,
// Version 2.0"; the ONNX Runtime MIT. MC8: MediaPipe's Hand Tracking (Lite/Full) model card, "Licensed under Apache
// License, Version 2.0" (its 3D from Google's GHUM). MC6: BlazePose GHUM 3D's model card (the pose landmarker)
// "Apache License, Version 2.0" (Google's own data and its GHUM body model, not SMPL); MotionBERT was not taken: its
// code is Apache 2.0 but its weights are trained on Human3.6M and AMASS (SMPL+H), both for non commercial research only.
static const MocapModelInfo k_models[] = {
    { "det-yolox-m", "YOLOX-m HumanArt", N_("Detector de pessoas (alta qualidade)"), MOCAP_MODEL_DETECTOR, MOCAP_SET_HIGH,
      "OpenMMLab (MMPose / MMDetection)", "Apache 2.0", "https://github.com/open-mmlab/mmpose/blob/main/LICENSE",
      "https://download.openmmlab.com/mmpose/v1/projects/rtmposev1/onnx_sdk/yolox_m_8xb8-300e_humanart-c2c7a14a.zip",
      94223081ull, "a000224fd8ba283202bc62d4a5fcdfe353adb9f468777dbac1ea2ada2093adde", "end2end.onnx",
      "yolox_m_humanart.onnx", false },
    { "det-yolox-tiny", "YOLOX-tiny HumanArt", N_("Detector de pessoas (ao vivo e celular)"), MOCAP_MODEL_DETECTOR,
      MOCAP_SET_LIVE, "OpenMMLab (MMPose / MMDetection)", "Apache 2.0", "https://github.com/open-mmlab/mmpose/blob/main/LICENSE",
      "https://download.openmmlab.com/mmpose/v1/projects/rtmposev1/onnx_sdk/yolox_tiny_8xb8-300e_humanart-6f3252f9.zip",
      18887737ull, "36e09ca555916253fa1b5d51bec01e48e98e1f0af966c51ce3e844d8c8fc4cfc", "end2end.onnx",
      "yolox_tiny_humanart.onnx", true },
    { "body-rtmw-x", "RTMW-x 384x288", N_("Corpo inteiro: 133 pontos (corpo, pés, mãos, rosto), alta qualidade"),
      MOCAP_MODEL_BODY, MOCAP_SET_HIGH, "OpenMMLab (MMPose)", "Apache 2.0", "https://github.com/open-mmlab/mmpose/blob/main/LICENSE",
      "https://download.openmmlab.com/mmpose/v1/projects/rtmw/onnx_sdk/rtmw-dw-x-l_simcc-cocktail14_270e-384x288_20231122.zip",
      213433855ull, "a87e1af41a0a067776dba7d46e1c21c8f6e9f18e247e0e606718dd1f31e96ffd", "end2end.onnx",
      "rtmw_x_384x288.onnx", false },
    { "body-rtmw-m", "RTMW-m 256x192", N_("Corpo inteiro: 133 pontos (corpo, pés, mãos, rosto), ao vivo e celular"),
      MOCAP_MODEL_BODY, MOCAP_SET_LIVE, "OpenMMLab (MMPose)", "Apache 2.0", "https://github.com/open-mmlab/mmpose/blob/main/LICENSE",
      "https://download.openmmlab.com/mmpose/v1/projects/rtmw/onnx_sdk/rtmw-dw-l-m_simcc-cocktail14_270e-256x192_20231122.zip",
      120002068ull, "a6d08a575c9d8b8da7ce6c13e1c7341047fca35594a6d35de04b739eba51139c", "end2end.onnx",
      "rtmw_m_256x192.onnx", true },
    { "face-mediapipe", "MediaPipe Face Landmarker", N_("Rosto: 478 pontos e as 52 formas ARKit"), MOCAP_MODEL_FACE,
      MOCAP_SET_LIVE | MOCAP_SET_HIGH, "Google (MediaPipe)", "Apache 2.0",
      "https://storage.googleapis.com/mediapipe-assets/Model%20Card%20Blendshape%20V2.pdf",
      "https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task",
      3758596ull, "64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff", NULL, "mp_face_detector.onnx", true },
    // MC8: MediaPipe's hand_landmarker.task (the palm detector for a hand alone in the frame, the 21 landmarks)
    { "hand-mediapipe", "MediaPipe Hand Landmarker", N_("Mãos: 21 pontos por mão (2D e 3D em metros), no recorte ampliado"),
      MOCAP_MODEL_HAND, MOCAP_SET_LIVE | MOCAP_SET_HIGH, "Google (MediaPipe)", "Apache 2.0",
      "https://storage.googleapis.com/mediapipe-assets/Model%20Card%20Hand%20Tracking%20(Lite_Full)%20with%20Fairness%20Oct%202021.pdf",
      "https://storage.googleapis.com/mediapipe-models/hand_landmarker/hand_landmarker/float16/1/hand_landmarker.task",
      7819105ull, "fbc2a30080c3c557093b5ddfc334698132eb341044ccee322ccf8bcf3607cde1", NULL, "mp_hand_detector.onnx", true },
    // MC6: the body's 3D from one camera. Only the landmarks network of the bundle (the region comes from the body's
    // points or the previous frame; the bundle's detector is not needed), converted to ONNX. The version 1 files (the
    // "latest" of the full model changed under the same name), pinned by SHA-256.
    { "pose3d-full", "MediaPipe Pose Landmarker (full)", N_("Corpo em 3D com uma câmera: 33 pontos no espaço, ao vivo e celular"),
      MOCAP_MODEL_POSE3D, MOCAP_SET_LIVE, "Google (MediaPipe)", "Apache 2.0",
      "https://storage.googleapis.com/mediapipe-assets/Model%20Card%20BlazePose%20GHUM%203D.pdf",
      "https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_full/float16/1/pose_landmarker_full.task",
      9398198ull, "5134a3aad27a58b93da0088d431f366da362b44e3ccfbe3462b3827a839011b1", "pose_landmarks_detector.tflite",
      "mp_pose_full.onnx", true },
    { "pose3d-heavy", "MediaPipe Pose Landmarker (heavy)", N_("Corpo em 3D com uma câmera: 33 pontos no espaço, alta qualidade"),
      MOCAP_MODEL_POSE3D, MOCAP_SET_HIGH, "Google (MediaPipe)", "Apache 2.0",
      "https://storage.googleapis.com/mediapipe-assets/Model%20Card%20BlazePose%20GHUM%203D.pdf",
      "https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_heavy/float16/1/pose_landmarker_heavy.task",
      30664242ull, "64437af838a65d18e5ba7a0d39b465540069bc8aae8308de3e318aad31fcbc7b", "pose_landmarks_detector.tflite",
      "mp_pose_heavy.onnx", false },
    // 20/11: the body's 3D from one camera by RTMW3D-L (MMPose's rtmpose3d project, OpenMMLab, Apache 2.0; trained on
    // Cocktail14 + H3WB): the same 133 points as RTMW in 2D (SimCC) plus a SimCC of each point's depth relative to the
    // hips (+-2.17 m). Tried as the replacement of BlazePose (MC6 had measured BlazePose as the limit) and measured
    // worse as a prior, on the bench and on a real webcam take (mocap_mono_run.c): in no set, for study only
    // (TLENDER_MONO_3D=rtmw3d; tlender_tests mocap-nn checks it against the Python decode). OpenMMLab publishes only
    // the PyTorch checkpoint; the ONNX export is PocketPose's (Apache 2.0), pinned by SHA-256.
    { "body3d-rtmw3d-l", "RTMW3D-L 384x288", N_("Corpo inteiro em 3D com uma câmera: 133 pontos com profundidade (RTMW3D), alta qualidade"),
      MOCAP_MODEL_BODY3D, 0, "OpenMMLab (MMPose), ONNX por PocketPose", "Apache 2.0",
      "https://github.com/open-mmlab/mmpose/blob/main/LICENSE",
      "https://huggingface.co/pocketpose/onnx-models/resolve/main/rtmw3d/ccwb3d_td-cc_rtmw3d-l_coco-wholebody_384x288.onnx",
      230001310ull, "2248034a393622c17a20c63ae04a8dbdf81f1cbab1fe036bbb38a6c89125d41c", NULL, "rtmw3d_l_384x288.onnx", false },
    // 25/11/2026, the key (rotoscoping without a green screen): ViTMatte (Yao et al. 2023, hustvl), an image + a trimap
    // -> the alpha with hair and soft edges. Code MIT (github.com/hustvl/ViTMatte); the Hugging Face weights
    // (hustvl/vitmatte-*-composition-1k) "license: apache-2.0" (model card, read 25/11/2026); trained on
    // Composition-1k (Adobe's matting set, research terms: the model's license is what applies to its use). The ONNX
    // is the transformers.js conversion of the same weights (Xenova, Hugging Face), pinned by commit and SHA-256.
    // MEMatte was not taken: its weights are on Google Drive without a license of their own.
    { "matte-vitmatte-s", "ViTMatte-S (Composition-1k)", N_("Recorte fino: alfa contínuo na borda (cabelo, bordas suaves) a partir da máscara"),
      MOCAP_MODEL_MATTE, MOCAP_SET_KEY, "hustvl (ViTMatte), ONNX por Xenova (Hugging Face)", "Apache 2.0",
      "https://huggingface.co/hustvl/vitmatte-small-composition-1k",
      "https://huggingface.co/Xenova/vitmatte-small-composition-1k/resolve/6bc1297f6140f055a227b6d2cfe8c093281f35d2/onnx/model.onnx",
      103885865ull, "bf28d2e0be2c073286e88d60ad649d7123da2749a2d99133fd1098d5887e0225", NULL, "vitmatte_s.onnx", false },
    { "matte-vitmatte-b", "ViTMatte-B (Composition-1k)", N_("Recorte fino, alta qualidade (mais lento, usado quando instalado)"),
      MOCAP_MODEL_MATTE, MOCAP_SET_KEY_HQ, "hustvl (ViTMatte), ONNX por Xenova (Hugging Face)", "Apache 2.0",
      "https://huggingface.co/hustvl/vitmatte-base-composition-1k",
      "https://huggingface.co/Xenova/vitmatte-base-composition-1k/resolve/1290b014b994e95ca1b9dd9c5f72c3b6d5b7236a/onnx/model.onnx",
      387371620ull, "f6978437f5068849bcbf49b1f4e37b90aaca5155744e9fde4e6c689f70c2b9ee", NULL, "vitmatte_b.onnx", false },
    // 25/11/2026, the key's PBR maps (key_pbr.h). MoGe-2 (Microsoft Research, Wang et al. 2025): code MIT
    // (github.com/microsoft/MoGe, its DINOv2 part Apache 2.0), the Hugging Face weights "license: mit"
    // (Ruicheng/moge-2-vits-normal, -vitb-normal, read 25/11/2026); the official ONNX (docs/onnx.md:
    // Ruicheng/moge-2-*-normal-onnx), pinned by commit and SHA-256. The ViT-S is the phone's too.
    { "pbr-moge2-vits", "MoGe-2 ViT-S (normal)", N_("Mapa normal do recorte: a direção da superfície em cada pixel"),
      MOCAP_MODEL_PBR, MOCAP_SET_PBR, "Microsoft (MoGe-2)", "MIT", "https://github.com/microsoft/MoGe/blob/main/LICENSE",
      "https://huggingface.co/Ruicheng/moge-2-vits-normal-onnx/resolve/e50ffda41565591092adea54c6ac83d6212e1e23/model.onnx",
      140852051ull, "24eacb5dc7a2c54c7bc98f7de085ffbed79ad006ea5b664c2c2cdc02ff3a52f0", NULL, "moge2_vits_normal.onnx", true },
    { "pbr-moge2-vitb", "MoGe-2 ViT-B (normal)", N_("Mapa normal do recorte, alta qualidade (usado no lugar do ViT-S quando instalado)"),
      MOCAP_MODEL_PBR, MOCAP_SET_PBR_HQ, "Microsoft (MoGe-2)", "MIT", "https://github.com/microsoft/MoGe/blob/main/LICENSE",
      "https://huggingface.co/Ruicheng/moge-2-vitb-normal-onnx/resolve/2d247a122ada42ce700fe59273cd62e076da1f32/model.onnx",
      419411850ull, "bbf14e07a30f11e69d36ab861590123f5598ababcbc8946a063eb4a966f35a21", NULL, "moge2_vitb_normal.onnx", false },
    // Marigold IID-appearance v1-1 (ETH Zurich PRS; prs-eth/marigold-iid-appearance-v1-1): code Apache 2.0, weights
    // CreativeML Open RAIL++-M (redistributable, passing on its use restrictions and the license). No official ONNX:
    // tools/fetch_marigold.ps1 downloads the official fp16 safetensors (pinned commit, SHA-256 checked) and
    // tools/marigold_export.py exports the three parts here, on the user's machine (nothing of it is in the package or
    // hosted by us), so these files have no URL nor hash of their own: installed from that folder only. PC only.
    { "pbr-marigold-vae-enc", "Marigold IID: VAE encoder", N_("Albedo, rugosidade e metálico do recorte (Marigold): a imagem no espaço latente"),
      MOCAP_MODEL_PBR, MOCAP_SET_PBR_MAT, "ETH Zürich PRS (Marigold), Stability AI (SD 2)", "CreativeML Open RAIL++-M",
      "https://huggingface.co/prs-eth/marigold-iid-appearance-v1-1/blob/main/README.md", NULL, 0, NULL, NULL,
      "marigold_iid_vae_encoder.onnx", false },
    { "pbr-marigold-unet", "Marigold IID: UNet", N_("Albedo, rugosidade e metálico do recorte (Marigold): a rede de difusão"),
      MOCAP_MODEL_PBR, MOCAP_SET_PBR_MAT, "ETH Zürich PRS (Marigold), Stability AI (SD 2)", "CreativeML Open RAIL++-M",
      "https://huggingface.co/prs-eth/marigold-iid-appearance-v1-1/blob/main/README.md", NULL, 0, NULL, NULL,
      "marigold_iid_unet.onnx", false },
    { "pbr-marigold-vae-dec", "Marigold IID: VAE decoder", N_("Albedo, rugosidade e metálico do recorte (Marigold): os mapas a partir do latente"),
      MOCAP_MODEL_PBR, MOCAP_SET_PBR_MAT, "ETH Zürich PRS (Marigold), Stability AI (SD 2)", "CreativeML Open RAIL++-M",
      "https://huggingface.co/prs-eth/marigold-iid-appearance-v1-1/blob/main/README.md", NULL, 0, NULL, NULL,
      "marigold_iid_vae_decoder.onnx", false },
    { "runtime-android", "ONNX Runtime 1.24.3 (Android)", N_("O motor que roda as redes no celular (NNAPI, XNNPACK)"),
      MOCAP_MODEL_RUNTIME, MOCAP_SET_LIVE | MOCAP_SET_HIGH, "Microsoft", "MIT",
      "https://github.com/microsoft/onnxruntime/blob/main/LICENSE",
      "https://repo1.maven.org/maven2/com/microsoft/onnxruntime/onnxruntime-android/1.24.3/onnxruntime-android-1.24.3.aar",
      40948335ull, "67397e4a970e75617f765d2015ceaf911917e1d822276cfb5792744e8085cbce", "jni/arm64-v8a/libonnxruntime.so",
      "libonnxruntime.so", true },
};
#define MODEL_COUNT ((int)(sizeof k_models / sizeof k_models[0]))

int mocap_model_count(void) { return MODEL_COUNT; }
const MocapModelInfo* mocap_model_at(int i) { return i >= 0 && i < MODEL_COUNT ? &k_models[i] : NULL; }
const MocapModelInfo* mocap_model_find(const char* id) {
    for (int i = 0; id && i < MODEL_COUNT; i++)
        if (strcmp(k_models[i].id, id) == 0) return &k_models[i];
    return NULL;
}

#ifdef __ANDROID__
#define ON_PHONE true
#else
#define ON_PHONE false
#endif

int mocap_model_set(int set, const MocapModelInfo** out, int cap) {
    int n = 0;
    for (int i = 0; i < MODEL_COUNT && n < cap; i++) {
        const MocapModelInfo* m = &k_models[i];
        if (m->kind == MOCAP_MODEL_RUNTIME) {
            if (!ON_PHONE) continue;
        } else if (m->kind == MOCAP_MODEL_MATTE || m->kind == MOCAP_MODEL_PBR || !(set & MOCAP_SETS_MOCAP)) { // the key's sets
            if (!(m->sets & set) || (ON_PHONE && !m->android)) continue;
        } else if (ON_PHONE ? !m->android : !(m->sets & set)) {
            continue; // the phone takes the light ones in both mocap sets
        }
        out[n++] = m;
    }
    return n;
}

void mocap_models_dir(char* out, size_t cap) {
    const char* env = getenv("TLENDER_MOCAP_MODELS");
    if (env && env[0]) snprintf(out, cap, "%s", env);
    else {
        char cfg[900];
        if (!tl_config_dir(cfg, sizeof cfg)) snprintf(cfg, sizeof cfg, ".");
        snprintf(out, cap, "%s/models/mocap", cfg);
    }
    tl_make_dirs(out);
}

void pbr_models_dir(char* out, size_t cap) {
    const char* env = getenv("TLENDER_PBR_MODELS");
    if (env && env[0]) snprintf(out, cap, "%s", env);
    else {
        char cfg[900];
        if (!tl_config_dir(cfg, sizeof cfg)) snprintf(cfg, sizeof cfg, ".");
        snprintf(out, cap, "%s/models/pbr", cfg);
    }
    tl_make_dirs(out);
}

void matte_models_dir(char* out, size_t cap) {
    const char* env = getenv("TLENDER_MATTE_MODELS");
    if (env && env[0]) snprintf(out, cap, "%s", env);
    else {
        char cfg[900];
        if (!tl_config_dir(cfg, sizeof cfg)) snprintf(cfg, sizeof cfg, ".");
        snprintf(out, cap, "%s/models/matte", cfg);
    }
    tl_make_dirs(out);
}

static void runtime_dir(char* out, size_t cap) {
    char cfg[900];
    if (!tl_config_dir(cfg, sizeof cfg)) snprintf(cfg, sizeof cfg, ".");
    snprintf(out, cap, "%s/nn", cfg);
}

void mocap_model_path(const MocapModelInfo* m, const char* file, char* out, size_t cap) {
    char dir[1024];
    if (m->kind == MOCAP_MODEL_RUNTIME) runtime_dir(dir, sizeof dir);
    else if (m->kind == MOCAP_MODEL_MATTE) matte_models_dir(dir, sizeof dir);
    else if (m->kind == MOCAP_MODEL_PBR) pbr_models_dir(dir, sizeof dir);
    else mocap_models_dir(dir, sizeof dir);
    snprintf(out, cap, "%s/%s", dir, file ? file : m->file);
}

static bool has_file(const char* p) {
    int64_t size = 0, mtime = 0;
    return tl_file_info(p, &size, &mtime) && size > 0;
}

bool mocap_model_installed(const MocapModelInfo* m) {
    char p[1200];
    if (!m) return false;
    const char* const* entries;
    const char* const* files;
    int nb = bundle_files(m, &entries, &files);
    if (nb) {
        for (int i = 0; i < nb; i++) {
            mocap_model_path(m, files[i], p, sizeof p);
            if (!has_file(p)) return false;
        }
        return true;
    }
    mocap_model_path(m, NULL, p, sizeof p);
    return has_file(p);
}

bool mocap_models_ready(int set) {
    const MocapModelInfo* ms[8];
    int n = mocap_model_set(set, ms, 8);
    for (int i = 0; i < n; i++)
        if (!mocap_model_installed(ms[i])) return false;
    return n > 0;
}

void mocap_model_remove(const MocapModelInfo* m) {
    char p[1200];
    const char* const* entries;
    const char* const* files;
    int nb = bundle_files(m, &entries, &files);
    if (nb)
        for (int i = 0; i < nb; i++) {
            mocap_model_path(m, files[i], p, sizeof p);
            tl_remove_file(p);
        }
    else {
        mocap_model_path(m, NULL, p, sizeof p);
        tl_remove_file(p);
    }
}

static const char* url_base(const char* url) {
    const char* b = url;
    for (const char* q = url; *q; q++)
        if (*q == '/') b = q + 1;
    return b;
}

typedef struct DlCtx {
    const MocapModelInfo* m;
    MocapModelProgress fn;
    void* user;
} DlCtx;

static bool dl_progress(void* user, uint64_t done, uint64_t total) {
    DlCtx* c = user;
    return !c->fn || c->fn(c->user, c->m, done, total ? total : c->m->size);
}

static uint8_t* read_all(const char* path, size_t* n) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* b = len > 0 ? malloc((size_t)len) : NULL;
    if (b && fread(b, 1, (size_t)len, f) != (size_t)len) free(b), b = NULL;
    fclose(f);
    *n = b ? (size_t)len : 0;
    return b;
}

static bool write_all(const char* path, const void* d, size_t n) {
    char tmp[1300];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    bool ok = f && fwrite(d, 1, n, f) == n;
    if (f && fclose(f) != 0) ok = false;
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) tl_remove_file(tmp);
    return ok;
}

bool mocap_model_install(const MocapModelInfo* m, const char* src_dir, MocapModelProgress progress, void* user, char* err,
                         size_t cap) {
    char tmp[256];
    if (!err) err = tmp, cap = sizeof tmp;
    err[0] = 0;
    if (!m) return false;
    char dir[1024], dl[1300], dst[1300];
    if (m->kind == MOCAP_MODEL_MATTE) matte_models_dir(dir, sizeof dir);
    else if (m->kind == MOCAP_MODEL_PBR) pbr_models_dir(dir, sizeof dir);
    else mocap_models_dir(dir, sizeof dir);
    if (m->kind == MOCAP_MODEL_RUNTIME) {
        runtime_dir(dst, sizeof dst);
        tl_make_dirs(dst);
    }
    bool own_download = !(src_dir && src_dir[0]);
    if (own_download && !m->url) { // made on the user's machine (Marigold's export): only from its folder
        snprintf(err, cap, TR("%s: instale a partir da pasta do export (tools/fetch_marigold.ps1)."), m->name);
        return false;
    }
    if (own_download) {
        snprintf(dl, sizeof dl, "%s/%s.download", dir, m->id);
        DlCtx ctx = { m, progress, user };
        HttpRequest req = { 0 };
        req.url = m->url, req.out_path = dl, req.progress = dl_progress, req.user = &ctx, req.timeout_ms = 60000;
        HttpResponse r = { 0 };
        bool ok = http_request(&req, &r);
        int status = r.status;
        if (!ok || status < 200 || status >= 300) {
            snprintf(err, cap, TR("Não foi possível baixar %s (%s)."), m->name, r.error[0] ? r.error : (status ? "HTTP" : "?"));
            if (ok && status) snprintf(err + strlen(err), cap - strlen(err), " %d", status);
            http_response_free(&r);
            tl_remove_file(dl);
            return false;
        }
        http_response_free(&r);
    } else { // the official file's name, or the installed one's (two downloads named alike: the key's model.onnx)
        snprintf(dl, sizeof dl, "%s/%s", src_dir, m->url ? url_base(m->url) : m->file);
        if (!has_file(dl)) snprintf(dl, sizeof dl, "%s/%s", src_dir, m->file);
    }
    // the size and the SHA-256 of the official file
    int64_t size = 0, mtime = 0;
    uint8_t h[TL_SHA256_LEN];
    char hex[2 * TL_SHA256_LEN + 1];
    if (!m->sha256) { // a file made on the user's machine: only that it is there
        if (!tl_file_info(dl, &size, &mtime) || size <= 0) {
            snprintf(err, cap, TR("%s: arquivo não encontrado (%s)."), m->name, dl);
            return false;
        }
    } else if (!tl_file_info(dl, &size, &mtime) || (uint64_t)size != m->size || !tl_sha256_file(dl, h)) {
        snprintf(err, cap, TR("%s: o arquivo baixado não tem o tamanho esperado (%lld de %llu bytes)."), m->name,
                 (long long)size, (unsigned long long)m->size);
        if (own_download) tl_remove_file(dl);
        return false;
    }
    if (m->sha256) tl_hex_encode(h, TL_SHA256_LEN, hex);
    if (m->sha256 && strcmp(hex, m->sha256) != 0) {
        snprintf(err, cap, TR("%s: o SHA-256 do arquivo baixado não confere (%s)."), m->name, hex);
        if (own_download) tl_remove_file(dl);
        return false;
    }
    if (progress) progress(user, m, m->size, m->size);
    bool ok = true;
    char zerr[256] = "";
    const char* const* entries;
    const char* const* files;
    int nb = bundle_files(m, &entries, &files);
    if (nb) { // the TFLite models of the bundle, converted to ONNX
        for (int i = 0; i < nb && ok; i++) {
            char tfl[1300], out[1300];
            snprintf(tfl, sizeof tfl, "%s/%s.tmp", dir, entries[i]);
            mocap_model_path(m, files[i], out, sizeof out);
            ok = zip_extract_one(dl, entries[i], tfl, zerr, sizeof zerr);
            size_t n = 0;
            uint8_t* b = ok ? read_all(tfl, &n) : NULL;
            uint8_t* onnx = NULL;
            size_t on = 0;
            if (ok) ok = b && tflite_to_onnx(b, n, &onnx, &on, zerr, sizeof zerr);
            if (ok) ok = write_all(out, onnx, on);
            if (!ok && !zerr[0]) snprintf(zerr, sizeof zerr, "%s", out);
            free(b), free(onnx);
            tl_remove_file(tfl);
        }
    } else {
        mocap_model_path(m, NULL, dst, sizeof dst);
        size_t el = m->entry ? strlen(m->entry) : 0;
        if (el > 7 && strcmp(m->entry + el - 7, ".tflite") == 0) { // a TFLite network of a bundle, converted to ONNX
            char tfl[1320];
            snprintf(tfl, sizeof tfl, "%s.tflite.tmp", dst);
            ok = zip_extract_one(dl, m->entry, tfl, zerr, sizeof zerr);
            size_t n = 0;
            uint8_t* b = ok ? read_all(tfl, &n) : NULL;
            uint8_t* onnx = NULL;
            size_t on = 0;
            if (ok) ok = b && tflite_to_onnx(b, n, &onnx, &on, zerr, sizeof zerr);
            if (ok) ok = write_all(dst, onnx, on);
            if (!ok && !zerr[0]) snprintf(zerr, sizeof zerr, "%s", dst);
            free(b), free(onnx);
            tl_remove_file(tfl);
        } else if (m->entry) {
            char part[1320];
            snprintf(part, sizeof part, "%s.part", dst);
            ok = zip_extract_one(dl, m->entry, part, zerr, sizeof zerr) && tl_replace_file(part, dst);
            if (!ok) tl_remove_file(part);
        } else if (own_download) { // the download is the file: moved into place (the matting models are 100-400 MB)
            ok = tl_replace_file(dl, dst);
        } else { // copied in pieces (Marigold's UNet is 1.7 GB)
            char tmpf[1320];
            snprintf(tmpf, sizeof tmpf, "%s.tmp", dst);
            FILE* in = tl_fopen(dl, "rb");
            FILE* out = in ? tl_fopen(tmpf, "wb") : NULL;
            ok = in && out;
            static char buf[1 << 20];
            size_t got;
            while (ok && (got = fread(buf, 1, sizeof buf, in)) > 0) ok = fwrite(buf, 1, got, out) == got;
            if (in) fclose(in);
            if (out && fclose(out) != 0) ok = false;
            if (ok) ok = tl_replace_file(tmpf, dst);
            if (!ok) tl_remove_file(tmpf);
        }
    }
    if (own_download) tl_remove_file(dl);
    if (!ok) {
        snprintf(err, cap, TR("%s: não foi possível instalar (%s)."), m->name, zerr);
        mocap_model_remove(m);
        return false;
    }
    return true;
}

// --- The background job -----------------------------------------------------------------------------------------------

static MocapModelsJob g_job;
static const MocapModelInfo* g_queue[8];
static TlThread* g_thread; // joined by the next start (it has ended by then)

static bool job_progress(void* user, const MocapModelInfo* m, uint64_t done, uint64_t total) {
    (void)user, (void)m;
    g_job.done = done, g_job.total = total;
    return !tl_atomic_load(&g_job.cancel);
}

static int job_main(void* arg) {
    (void)arg;
    for (int i = 0; i < g_job.count; i++) {
        if (tl_atomic_load(&g_job.cancel)) {
            snprintf(g_job.error, sizeof g_job.error, "%s", TR("Cancelado."));
            break;
        }
        g_job.index = i, g_job.current = g_queue[i], g_job.done = 0, g_job.total = g_queue[i]->size;
        if (mocap_model_installed(g_queue[i])) continue;
        char err[512];
        if (!mocap_model_install(g_queue[i], NULL, job_progress, NULL, err, sizeof err)) {
            snprintf(g_job.error, sizeof g_job.error, "%s", tl_atomic_load(&g_job.cancel) ? TR("Cancelado.") : err);
            break;
        }
    }
    g_job.current = NULL;
    tl_atomic_store(&g_job.running, 0);
    return 0;
}

bool mocap_models_start(int set) {
    if (!tl_atomic_cas(&g_job.running, 0, 1)) return false;
    g_job.cancel = 0, g_job.error[0] = 0, g_job.done = g_job.total = 0, g_job.index = 0;
    if (g_thread) tl_thread_join(g_thread);
    g_job.count = mocap_model_set(set, g_queue, 8);
    g_thread = tl_thread_start(job_main, NULL);
    if (!g_thread) {
        tl_atomic_store(&g_job.running, 0);
        return false;
    }
    return true; // the app may close while it runs: a half download is redone the next time
}

const MocapModelsJob* mocap_models_job(void) { return &g_job; }
void mocap_models_cancel(void) { tl_atomic_store(&g_job.cancel, 1); }
