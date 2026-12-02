// The app's neural networks: the catalog (what each one is, its license, where it comes from, its size and SHA-256)
// and the downloader. Born for the mocap, also the key's (rotoscoping) matting models since 25/11/2026: a model's kind
// says its folder (<settings>/models/mocap, <settings>/models/matte, <settings>/nn for the runtime) and its sets say
// which download button takes it. The weights never go in the package: they are downloaded on the first use, only from the
// official sources (OpenMMLab for the person detector and the whole body, Google's MediaPipe for the face and the
// body's 3D, Maven
// Central for the ONNX Runtime of Android), checked by size and SHA-256, and kept in <settings>/models/mocap
// (TLENDER_MOCAP_MODELS changes it). MediaPipe's TFLite files are converted to ONNX here (tflite_onnx.c).
// Every model allows commercial use (Apache 2.0; the runtime MIT); nothing depends on SMPL/SMPL-X/MANO/FLAME (the hand's
// 3D comes from Google's own GHUM, not MANO). Since 20/11 the rule is looser: Tlender is not sold, so a model for
// non-commercial use may come in too, as long as its weights may be redistributed (SMPL-X's cannot).
// tools/fetch_mocap_models.ps1 puts the same files in external/mocap for the tests. No UI here (ui_mocap_models.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum MocapModelKind {
    MOCAP_MODEL_DETECTOR, // people's boxes
    MOCAP_MODEL_BODY,     // 133 whole-body points (body, feet, hands, face) with a confidence each
    MOCAP_MODEL_FACE,     // face detector + 478 points + the 52 ARKit shapes
    MOCAP_MODEL_POSE3D,   // the body in 3D from one camera (MC6: MediaPipe's pose landmarks, BlazePose GHUM 3D)
    MOCAP_MODEL_RUNTIME,  // the ONNX Runtime itself (Android)
    MOCAP_MODEL_HAND,     // the hand in a crop: 21 points (2D and metric 3D), presence, handedness (MC8)
    MOCAP_MODEL_BODY3D,   // the 133 whole-body points with a depth each (RTMW3D: the body's 3D from one camera, 20/11)
    MOCAP_MODEL_MATTE,    // the key's matting: an image + a trimap -> a continuous alpha (ViTMatte; roto_matte.h)
    MOCAP_MODEL_PBR,      // the key's PBR maps (key_pbr.h): MoGe-2's normals, Marigold's albedo / roughness / metallic
} MocapModelKind;

// Which sets use a model (bits). The mocap's: live, high quality. The key's: the matting (KEY), its high quality
// variant (KEY_HQ, optional). The key's PBR maps (A5): the normals (PBR: MoGe-2 ViT-S, also the phone's; PBR_HQ: ViT-B) and
// the material (PBR_MAT: Marigold IID-appearance, PC only, installed from the folder of tools/fetch_marigold.ps1).
enum {
    MOCAP_SET_LIVE = 1, MOCAP_SET_HIGH = 2, MOCAP_SET_KEY = 4, MOCAP_SET_KEY_HQ = 8,
    MOCAP_SET_PBR = 16, MOCAP_SET_PBR_HQ = 32, MOCAP_SET_PBR_MAT = 64,
};
#define MOCAP_SETS_MOCAP (MOCAP_SET_LIVE | MOCAP_SET_HIGH)

typedef struct MocapModelInfo {
    const char* id;          // "det-yolox-m"
    const char* name;        // "YOLOX-m HumanArt"
    const char* what;        // what it does (msgid, translated by the UI)
    MocapModelKind kind;
    int sets;                // MOCAP_SET_*
    const char* author;      // "OpenMMLab (MMPose)"
    const char* license;     // "Apache 2.0"
    const char* license_url;
    const char* url;         // the official download (NULL: only installed from a folder, mocap_model_install's src_dir)
    uint64_t size;           // its bytes (0: not checked, a file made on the user's machine)
    const char* sha256;      // its SHA-256 (hex; NULL: not checked, a file made on the user's machine)
    const char* entry;       // the file taken out of the download (a zip), NULL: the download is the file
    const char* file;        // the installed file in the folder (for the face and the hands: the first of the bundle's)
    bool android;            // the model of the phone (the runtime: only there)
} MocapModelInfo;

int mocap_model_count(void);
const MocapModelInfo* mocap_model_at(int i);
const MocapModelInfo* mocap_model_find(const char* id);
// The ids of a set for this platform: the detector, the body, the face and the hands (the runtime first on Android).
int mocap_model_set(int set, const MocapModelInfo** out, int cap);

// The folder (created), UTF-8. TLENDER_MOCAP_MODELS changes it.
void mocap_models_dir(char* out, size_t cap);
// The key's matting models' folder (created), UTF-8: <settings>/models/matte. TLENDER_MATTE_MODELS changes it.
void matte_models_dir(char* out, size_t cap);
// The key's PBR models' folder (created), UTF-8: <settings>/models/pbr. TLENDER_PBR_MODELS changes it.
void pbr_models_dir(char* out, size_t cap);
// The installed file of a model (the path, also when it is not there yet).
void mocap_model_path(const MocapModelInfo* m, const char* file, char* out, size_t cap);
// True when every file of the model is in the folder (checked by size, not by hash: that was done when installed).
bool mocap_model_installed(const MocapModelInfo* m);
// True when every model of the set is installed.
bool mocap_models_ready(int set);

// The download's progress: bytes of this model so far and its total; false cancels.
typedef bool (*MocapModelProgress)(void* user, const MocapModelInfo* m, uint64_t done, uint64_t total);
// Downloads, checks and installs one model (blocking, any thread). src_dir: take the download from this folder
// instead (the tests: external/mocap, as tools/fetch_mocap_models.ps1 left it), NULL: from its URL. False with err.
bool mocap_model_install(const MocapModelInfo* m, const char* src_dir, MocapModelProgress progress, void* user, char* err,
                         size_t cap);
// Deletes a model's files.
void mocap_model_remove(const MocapModelInfo* m);

// The background job of the UI: installs the missing models of a set, one after the other.
typedef struct MocapModelsJob {
    volatile int32_t running, cancel;
    const MocapModelInfo* current;
    volatile uint64_t done, total;   // of the current one
    int index, count;                // which one of how many
    char error[512];                 // "" when it went well
} MocapModelsJob;
bool mocap_models_start(int set);  // false when one runs already
const MocapModelsJob* mocap_models_job(void);
void mocap_models_cancel(void);
