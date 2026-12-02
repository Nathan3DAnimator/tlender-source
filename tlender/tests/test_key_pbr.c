// The key's PBR maps (Key inteligente A5, key_pbr.h) and the plane lit by the scene with them (keyplane.h).
// - The own pieces against exact truths: the silhouette inflation of a disk is a sphere (its normals), the light fit of a
//   sphere under a known sun finds the sun, the own albedo of a textured sphere under it is the texture.
// - A synthetic scene rendered by Tlender itself (textured spheres, a cube, a metal ball, a sun and an ambient light) with
//   its truths rendered too: the albedo (the textures as emission), roughness and metallic (as emission colors) and the
//   normals (the render's first-hit guide, in the camera's frame). The maps of the own path and of the networks
//   (MoGe-2, Marigold, when installed from external/pbr) are measured: the mean angle of the normals, the albedo's
//   scale-invariant RMSE (linear), the roughness' and metallic's mean error; the networks must beat the own path.
// - Relighting: the render of the scene under another sun against the key's plane (the first render as the footage, its
//   alpha the matte) baked with the maps and lit by that sun: closer than the plane lit with the footage as its color
//   (the old light counted twice) and than the footage's own colors.
// - The catalog's PBR sets, the bake's files (PNG 16 bits, EXR), the provider's images, the material, the .tlend v105.
//   tlender_tests key-pbr                   these checks
//   tlender_tests key-pbr-video <folder>    the proof on TLENDER_KEY_VIDEO: frame 121's four maps and the plane relit by
//                                           a side light (and the same plane with the footage's colors)
//   tlender_tests key-pbr-ref <folder>      the input and the app's Marigold output for tools/marigold_export.py --ref

#include "imageout.h"
#include "key_pbr.h"
#include "keyplane.h"
#include "mocap_models.h"
#include "platform_files.h"

#define KPB_W 200
#define KPB_H 150

static float kpb_lin(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static float kpb_srgb(float c) {
    c = c < 0 ? 0 : (c > 1 ? 1 : c);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

static uint8_t* read_file_bytes(const char* path, size_t* n) {
    FILE* f = fopen(path, "rb");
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

// The models of the test: installed from external/pbr into tests/data/pbr_models_tmp (never the user's folder).
static void kpb_models(bool* moge, bool* marigold) {
    char models[1100], dl[1100], err[512];
    snprintf(models, sizeof models, "%s/tests/data/pbr_models_tmp", TLENDER_SOURCE_DIR);
    key_setenv("TLENDER_PBR_MODELS", models);
    char md[1100];
    pbr_models_dir(md, sizeof md);
    CHECK(strcmp(md, models) == 0, "key-pbr: TLENDER_PBR_MODELS muda a pasta dos modelos PBR");
    const MocapModelInfo* list[8];
    int n = mocap_model_set(MOCAP_SET_PBR, list, 8);
    CHECK(n == 1 && strcmp(list[0]->id, "pbr-moge2-vits") == 0 && list[0]->android && list[0]->sha256,
          "key-pbr: o conjunto do normal é o MoGe-2 ViT-S (também no celular, com SHA-256)");
    n = mocap_model_set(MOCAP_SET_PBR_HQ, list, 8);
    CHECK(n == 1 && strcmp(list[0]->id, "pbr-moge2-vitb") == 0, "key-pbr: o de alta qualidade é o ViT-B");
    n = mocap_model_set(MOCAP_SET_PBR_MAT, list, 8);
    CHECK(n == 3 && !list[0]->url && !list[1]->sha256 && !list[2]->android,
          "key-pbr: o Marigold são 3 partes, só no PC, instaladas da pasta do export (%d)", n);
    n = mocap_model_set(MOCAP_SET_LIVE, list, 8);
    bool clean = true;
    for (int i = 0; i < n; i++) clean &= list[i]->kind != MOCAP_MODEL_PBR;
    CHECK(clean, "key-pbr: os modelos PBR não entram nos conjuntos do mocap");
    const MocapModelInfo* mg = mocap_model_find("pbr-marigold-unet");
    CHECK(mg && !mocap_model_install(mg, NULL, NULL, NULL, err, sizeof err) && strstr(err, "fetch_marigold"),
          "key-pbr: o Marigold não se baixa sozinho (%s)", err);
    *moge = *marigold = false;
    const MocapModelInfo* mv = mocap_model_find("pbr-moge2-vits");
    snprintf(dl, sizeof dl, "%s/external/pbr/downloads", TLENDER_SOURCE_DIR);
    if (mv && !mocap_model_installed(mv)) {
        char probe[1200];
        snprintf(probe, sizeof probe, "%s/%s", dl, mv->file);
        int64_t sz = 0, mt = 0;
        if (tl_file_info(probe, &sz, &mt)) {
            bool ok = mocap_model_install(mv, dl, NULL, NULL, err, sizeof err);
            CHECK(ok && mocap_model_installed(mv), "key-pbr: MoGe-2 instalado da pasta, SHA-256 conferido (%s)", err);
        }
    }
    *moge = key_pbr_moge_available(false, err, sizeof err);
    if (!*moge) printf("    AVISO: MoGe-2 ausente (external/pbr/downloads/moge2_vits_normal.onnx): partes puladas (%s)\n", err);
    snprintf(dl, sizeof dl, "%s/external/pbr/marigold", TLENDER_SOURCE_DIR);
    for (int i = 0; i < 3; i++) {
        static const char* const ids[3] = { "pbr-marigold-vae-enc", "pbr-marigold-unet", "pbr-marigold-vae-dec" };
        const MocapModelInfo* m = mocap_model_find(ids[i]);
        char probe[1200];
        snprintf(probe, sizeof probe, "%s/%s", dl, m ? m->file : "");
        int64_t sz = 0, mt = 0;
        if (m && !mocap_model_installed(m) && tl_file_info(probe, &sz, &mt)) mocap_model_install(m, dl, NULL, NULL, err, sizeof err);
    }
    *marigold = key_pbr_marigold_available(err, sizeof err);
    if (!*marigold) printf("    AVISO: Marigold ausente (tools/fetch_marigold.ps1): partes puladas (%s)\n", err);
}

// --- The own pieces --------------------------------------------------------------------------------------------------

static void test_key_pbr_own_pieces(void) {
    printf("key-pbr: inflação da silhueta, luz e albedo próprios contra verdades exatas\n");
    const int W = 160, H = 120;
    size_t n = (size_t)W * H;
    float cx = 80, cy = 60, R = 45;
    RotoRGB img = { W, H, malloc(sizeof(float) * n * 3) };
    float* a = malloc(sizeof(float) * n);
    float* nt = malloc(sizeof(float) * n * 3);
    float* no = malloc(sizeof(float) * n * 3);
    float* alb = malloc(sizeof(float) * n * 3);
    float* talb = malloc(sizeof(float) * n * 3);
    float* in = malloc(sizeof(float) * n);
    vec3 L = v3_norm(v3(-0.5f, 0.45f, 0.75f));
    for (int y = 0; y < H; y++) // row 0 at the bottom: y up
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy, r2 = dx * dx + dy * dy;
            a[i] = r2 < R * R ? 1.0f : 0.0f;
            float z = r2 < R * R ? sqrtf(R * R - r2) : 0;
            nt[i * 3] = dx / R, nt[i * 3 + 1] = dy / R, nt[i * 3 + 2] = z / R;
            // a texture of two colors in stripes, lit by the sun and an ambient
            float stripe = ((int)floorf(((float)x + 0.6f * (float)y) / 9.0f) & 1) ? 1.0f : 0.0f;
            float base[3] = { 0.25f + 0.5f * stripe, 0.4f, 0.65f - 0.4f * stripe };
            float c = nt[i * 3] * L.x + nt[i * 3 + 1] * L.y + nt[i * 3 + 2] * L.z;
            float sh = 0.15f + 0.85f * (c > 0 ? c : 0);
            for (int k = 0; k < 3; k++) {
                talb[i * 3 + k] = kpb_srgb(base[k]);
                img.p[i * 3 + k] = a[i] > 0 ? kpb_srgb(base[k] * sh) : 0.2f;
            }
            float rr = sqrtf(r2);
            in[i] = rr < R - 2.5f ? 1.0f : 0.0f; // the measure away from the edge (its normals are horizontal there)
        }
    double t0 = tl_time_seconds();
    bool ok = key_pbr_normals_own(&img, a, 0.0f, no);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    double ang = ok ? key_pbr_angular_error(no, nt, in, n) : 999;
    CHECK(ok && ang < 3.0, "key-pbr: a silhueta de um disco infla numa esfera (erro médio %.2f graus, %.0f ms)", ang, ms);
    float d[3], amb, str;
    bool lf = key_pbr_light_fit(&img, a, nt, d, &amb, &str);
    float dang = acosf(fminf(1.0f, d[0] * L.x + d[1] * L.y + d[2] * L.z)) * 57.29578f;
    CHECK(lf && dang < 6.0f && amb > 0 && str > amb, "key-pbr: a luz achada é a do sol (%.2f graus; ambiente %.3f, sol %.3f)",
          dang, amb, str);
    bool ab = lf && key_pbr_albedo_own(&img, a, nt, d, amb, str, alb);
    double ae = ab ? key_pbr_albedo_error(alb, talb, in, n) : 9;
    double ie = key_pbr_albedo_error(img.p, talb, in, n); // the footage itself as the albedo
    CHECK(ab && ae < 0.25 * ie, "key-pbr: albedo próprio (normais certas) %.4f contra a filmagem %.4f", ae, ie);
    // the own normals feeding the own light and albedo (the whole own path on the phone)
    KeyPbrParams p;
    key_pbr_params_default(&p);
    p.normal_engine = p.material_engine = KPBR_OWN;
    KeyPbrMaps m;
    KeyPbrReport rep;
    char err[256];
    bool all = key_pbr_compute(&img, a, &p, &m, &rep, err, sizeof err);
    double ae2 = all ? key_pbr_albedo_error(m.albedo, talb, in, n) : 9;
    CHECK(all && rep.normal_by == KPBR_OWN && rep.material_by == KPBR_OWN && ae2 < 0.5 * ie && m.rough[0] == p.roughness &&
              m.normal[2] == 1.0f && m.albedo[0] == 0.0f,
          "key-pbr: caminho próprio inteiro: albedo %.4f, fora do alfa neutro, rugosidade constante", ae2);
    key_pbr_maps_free(&m);
    free(img.p), free(a), free(nt), free(no), free(alb), free(talb), free(in);
}

// --- The synthetic scene -------------------------------------------------------------------------------------------

typedef struct KpbScene {
    float* beauty;  // linear RGB, top row first
    float* alpha;
    uint8_t* srgb;  // the beauty tonemapped (the footage), RGBA8 top row first
    float* albedo;  // the truths, row 0 at the bottom (as the maps): sRGB-encoded
    float* normal;  // camera frame, unit
    float* rough;
    float* metal;
    float* inner;   // the measure's weight: inside (alpha > 0.98)
} KpbScene;

static void kpb_free(KpbScene* k) {
    free(k->beauty), free(k->alpha), free(k->srgb), free(k->albedo), free(k->normal), free(k->rough), free(k->metal),
        free(k->inner);
    memset(k, 0, sizeof *k);
}

// A texture PNG (64 x 64): kind 0 soft color patches, 1 a checker.
static bool kpb_texture(const char* path, int kind) {
    uint8_t px[64 * 64 * 4];
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            float c[3];
            if (kind == 0) { // a head: skin tones with blotches, dark hair over the top (the texture's top rows: v ~ 1)
                float u = (float)x / 64.0f * 6.2832f, v = (float)y / 64.0f * 6.2832f;
                float b = 0.5f + 0.25f * sinf(3 * u + 0.7f * v) + 0.25f * sinf(5 * v - u);
                c[0] = 0.72f + 0.12f * b, c[1] = 0.5f + 0.08f * b, c[2] = 0.4f + 0.05f * b;
                if (y < 18 + (int)(4.0f * sinf(u * 2))) c[0] = 0.18f + 0.05f * b, c[1] = 0.11f + 0.03f * b, c[2] = 0.07f;
            } else if (kind == 1) {
                int ch = ((x / 8) + (y / 8)) & 1;
                c[0] = ch ? 0.85f : 0.2f, c[1] = ch ? 0.75f : 0.35f, c[2] = ch ? 0.3f : 0.6f;
            } else if (kind == 2) { // a wall: soft vertical stripes, light
                float v = 0.5f + 0.5f * sinf((float)x / 64.0f * 6.2832f * 3.0f);
                c[0] = 0.62f + 0.1f * v, c[1] = 0.6f + 0.06f * v, c[2] = 0.55f;
            } else { // a floor: planks
                int plank = y / 16;
                float g = 0.5f + 0.5f * sinf(((float)x + 13.0f * (float)plank) * 0.35f);
                c[0] = 0.42f + 0.1f * g + 0.04f * (float)(plank & 1), c[1] = 0.28f + 0.06f * g, c[2] = 0.16f + 0.03f * g;
                if (y % 16 == 0) c[0] *= 0.5f, c[1] *= 0.5f, c[2] *= 0.5f;
            }
            for (int k = 0; k < 3; k++) px[(y * 64 + x) * 4 + k] = (uint8_t)lrintf(c[k] * 255.0f);
            px[(y * 64 + x) * 4 + 3] = 255;
        }
    return png_write_rgba(path, px, 64, 64);
}

// The material of an object in a mode: 0 the Principled (textured base color, roughness, metallic), 1 the albedo as
// emission, 2 roughness / metallic as an emission color.
static int kpb_material(Scene* s, const char* name, const char* tex, const float base[3], float rough, float metal, int mode) {
    int mi = scene_add_material(s, name);
    NodeTree* t = s->materials[mi].tree;
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 600, 0);
    int ti = -1;
    if (tex && mode != 2) {
        ti = nodetree_add_node(t, NODE_TEX_IMAGE, -400, 0);
        snprintf(t->nodes[ti].image, sizeof t->nodes[ti].image, "%s", tex);
    }
    if (mode == 0) {
        int p = nodetree_add_node(t, NODE_BSDF_PRINCIPLED, 200, 0);
        for (int k = 0; k < 3; k++) t->nodes[p].in[0][k] = base[k];
        t->nodes[p].in[1][0] = metal, t->nodes[p].in[2][0] = rough;
        if (ti >= 0) nodetree_link(t, ti, 0, p, 0);
        nodetree_link(t, p, 0, out, 0);
    } else {
        int e = nodetree_add_node(t, NODE_EMISSION, 200, 0);
        t->nodes[e].in[1][0] = 1.0f;
        if (mode == 1) {
            for (int k = 0; k < 3; k++) t->nodes[e].in[0][k] = base[k];
            if (ti >= 0) nodetree_link(t, ti, 0, e, 0);
        } else {
            t->nodes[e].in[0][0] = rough, t->nodes[e].in[0][1] = metal, t->nodes[e].in[0][2] = 0;
        }
        nodetree_link(t, e, 0, out, 0);
    }
    imagelib_sync(s);
    return mi;
}

static void kpb_smooth(Scene* s, int o) {
    Mesh* me = &s->meshes[s->objects[o].mesh];
    if (!me->fflag) me->fflag = calloc(me->face_cap > me->face_count ? me->face_cap : me->face_count, 1);
    for (uint32_t f = 0; me->fflag && f < me->face_count; f++) me->fflag[f] |= MESH_FACE_SMOOTH;
    mesh_rebuild(me);
}

// A sun travelling along Lc (the camera's frame) of strength st.
static int kpb_sun(Scene* s, mat4 cw, vec3 Lc, float st) {
    vec3 L = v3_norm(mat4_mul_dir(cw, v3_norm(Lc)));
    int li = scene_add_light_type(s, v3(0, 0, 5), LIGHT_SUN);
    Object* lo = &s->objects[li];
    lo->light_power_w = st;
    lo->light_angle = 0.01f;
    vec3 z = v3_scale(L, -1.0f), up = fabsf(z.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0);
    vec3 x = v3_norm(v3_cross(up, z)), y = v3_cross(z, x);
    mat4 m = mat4_identity();
    m.m[0] = x.x, m.m[1] = x.y, m.m[2] = x.z;
    m.m[4] = y.x, m.m[5] = y.y, m.m[6] = y.z;
    m.m[8] = z.x, m.m[9] = z.y, m.m[10] = z.z;
    m.m[14] = 5;
    object_set_world_matrix(lo, m);
    return li;
}

static void kpb_base(Scene* s, float world) {
    scene_init_empty(s);
    s->render.samples = 32;
    s->render.max_bounces = 3;
    s->render.view_transform = VIEW_STANDARD;
    s->render.filter_type = PIXEL_FILTER_BOX;
    s->render.filter_width = 1.0f;
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = world;
    s->render.film_transparent = true;
    s->render.res_x = KPB_W, s->render.res_y = KPB_H, s->render.res_percent = 100;
    s->frame_current = 1;
    scene_update_world(s);
}

static int kpb_camera(Scene* s) {
    int ci = scene_add_camera(s, v3(0, -5.0f, 0.4f), v3(TL_PI * 0.5f, 0, 0));
    Object* c = &s->objects[ci];
    c->cam_lens_mm = 50.0f;
    c->cam.sensor_w = 36.0f;
    c->cam.sensor_fit = CAM_FIT_HORIZONTAL;
    c->cam.clip_start = 0.1f;
    return ci;
}

// The objects in a mode (kpb_material): a textured "head" sphere, a smaller textured sphere, a rotated checker cube, a
// gold metal ball; in the beauty (mode 0) a room behind them too (a striped wall and a plank floor), as a footage has.
// tex: the folder's texture paths (kpb_textures).
static void kpb_objects(Scene* s, int mode, char tex[4][1100]) {
    static const float white[3] = { 1, 1, 1 }, gold[3] = { 0.9f, 0.62f, 0.25f };
    const char* tex0 = tex[0];
    const char* tex1 = tex[1];
    if (mode == 0) {
        int w = scene_add_primitive(s, PRIM_PLANE, v3(0, 1.6f, 0.6f));
        s->objects[w].scale = v3(4, 4, 1);
        s->objects[w].rot = v3(TL_PI * 0.5f, 0, 0);
        object_set_material(&s->objects[w], kpb_material(s, "Parede", tex[2], white, 0.7f, 0.0f, 0));
        int f = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, -0.95f));
        s->objects[f].scale = v3(4, 4, 1);
        object_set_material(&s->objects[f], kpb_material(s, "Chão", tex[3], white, 0.5f, 0.0f, 0));
    }
    int a = scene_add_uv_sphere(s, 64, 32, 0.62f, v3(-0.35f, 0.3f, 0.55f));
    object_set_material(&s->objects[a], kpb_material(s, "Cabeça", tex0, white, 0.35f, 0.0f, mode));
    kpb_smooth(s, a);
    int b = scene_add_uv_sphere(s, 48, 24, 0.3f, v3(0.55f, -0.2f, 0.85f));
    object_set_material(&s->objects[b], kpb_material(s, "Bola", tex1, white, 0.55f, 0.0f, mode));
    kpb_smooth(s, b);
    int c = scene_add_primitive(s, PRIM_CUBE, v3(0.6f, 0.2f, -0.25f));
    s->objects[c].scale = v3(0.32f, 0.32f, 0.32f);
    s->objects[c].rot = v3(0.5f, 0.3f, 0.7f);
    object_set_material(&s->objects[c], kpb_material(s, "Cubo", tex1, white, 0.8f, 0.0f, mode));
    int d = scene_add_uv_sphere(s, 48, 24, 0.22f, v3(-0.55f, -0.4f, -0.35f));
    object_set_material(&s->objects[d], kpb_material(s, "Ouro", NULL, gold, 0.3f, 1.0f, mode));
    kpb_smooth(s, d);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// Renders the scene (CPU) into linear RGB (top row first), and the alpha / the guides' normals when given.
static float* kpb_render(Scene* s, int spp, float* alpha, float* normal) {
    RenderCamera rc;
    render_camera_from_scene(s, render_find_camera(s), KPB_W, KPB_H, &rc);
    char err[256] = "";
    RenderJob* job = render_start_ex(s, &rc, spp, 0, err, sizeof err);
    CHECK(job != NULL, "key-pbr: render iniciou (%s)", err);
    if (!job) return NULL;
    RenderStatus st;
    wait_render(job, &st);
    float* img = malloc(sizeof(float) * 3 * KPB_W * KPB_H);
    float* alb = malloc(sizeof(float) * 3 * KPB_W * KPB_H);
    render_read(job, img, alb, normal);
    if (alpha) render_read_alpha(job, alpha);
    render_free(job);
    free(alb);
    return img;
}

// The scene's textures in a folder: key_pbr_tex0..3.png.
static bool kpb_textures(const char* dir, char tex[4][1100]) {
    bool ok = true;
    for (int i = 0; i < 4; i++) {
        snprintf(tex[i], 1100, "%s/key_pbr_tex%d.png", dir, i);
        ok &= kpb_texture(tex[i], i);
    }
    return ok;
}

// The scene and its truths under a sun along Lc (the textures in the folder dir). The alpha is the objects' (the
// truths' renders have no room).
static bool kpb_scene(KpbScene* k, vec3 Lc, const char* dir) {
    memset(k, 0, sizeof *k);
    char tex[4][1100];
    if (!kpb_textures(dir, tex)) return false;
    size_t n = (size_t)KPB_W * KPB_H;
    static Scene s;
    kpb_base(&s, 0.12f);
    int cam = kpb_camera(&s);
    scene_update_world(&s);
    mat4 cw = object_matrix(&s.objects[cam]);
    kpb_sun(&s, cw, Lc, 3.0f);
    kpb_objects(&s, 0, tex);
    k->alpha = malloc(sizeof(float) * n);
    float* gn = malloc(sizeof(float) * n * 3);
    k->beauty = kpb_render(&s, 64, NULL, gn);
    scene_clear(&s);
    // the truths: the albedo, then roughness / metallic, as emission without lights
    kpb_base(&s, 0.0f);
    cam = kpb_camera(&s);
    scene_update_world(&s);
    kpb_objects(&s, 1, tex);
    float* ta = kpb_render(&s, 16, k->alpha, NULL);
    scene_clear(&s);
    kpb_base(&s, 0.0f);
    cam = kpb_camera(&s);
    scene_update_world(&s);
    kpb_objects(&s, 2, tex);
    float* tm = kpb_render(&s, 16, NULL, NULL);
    scene_clear(&s);
    if (!k->beauty || !ta || !tm || !gn) {
        free(ta), free(tm), free(gn);
        kpb_free(k);
        return false;
    }
    k->srgb = malloc(n * 4);
    render_tonemap_image(k->beauty, KPB_W, KPB_H, 0.0f, VIEW_STANDARD, k->srgb);
    for (size_t i = 0; i < n; i++) k->srgb[i * 4 + 3] = 255;
    k->albedo = malloc(sizeof(float) * n * 3);
    k->normal = malloc(sizeof(float) * n * 3);
    k->rough = malloc(sizeof(float) * n);
    k->metal = malloc(sizeof(float) * n);
    k->inner = malloc(sizeof(float) * n);
    for (int y = 0; y < KPB_H; y++)
        for (int x = 0; x < KPB_W; x++) {
            size_t t = (size_t)y * KPB_W + x, b = (size_t)(KPB_H - 1 - y) * KPB_W + x; // top first -> bottom first
            float al = k->alpha[t];
            for (int c = 0; c < 3; c++) k->albedo[b * 3 + c] = kpb_srgb(al > 1e-3f ? ta[t * 3 + c] / al : 0);
            k->rough[b] = al > 1e-3f ? tm[t * 3] / al : 0;
            k->metal[b] = al > 1e-3f ? tm[t * 3 + 1] / al : 0;
            // the guide's world normal into the camera's frame (x right, y up, z toward the camera)
            vec3 wn = v3(gn[t * 3], gn[t * 3 + 1], gn[t * 3 + 2]);
            float* o = &k->normal[b * 3];
            o[0] = wn.x * cw.m[0] + wn.y * cw.m[1] + wn.z * cw.m[2];
            o[1] = wn.x * cw.m[4] + wn.y * cw.m[5] + wn.z * cw.m[6];
            o[2] = wn.x * cw.m[8] + wn.y * cw.m[9] + wn.z * cw.m[10];
            float l = sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
            if (l > 1e-6f) o[0] /= l, o[1] /= l, o[2] /= l;
            k->inner[b] = al > 0.98f && l > 0.5f ? 1.0f : 0.0f;
        }
    // the alpha bottom first too (the maps' order); beauty stays top first (the renders')
    float* ab = malloc(sizeof(float) * n);
    for (int y = 0; y < KPB_H; y++) memcpy(ab + (size_t)(KPB_H - 1 - y) * KPB_W, k->alpha + (size_t)y * KPB_W, sizeof(float) * KPB_W);
    free(k->alpha);
    k->alpha = ab;
    free(ta), free(tm), free(gn);
    return true;
}

// The maps of the scene by the given engines.
static bool kpb_maps(const KpbScene* k, int normal, int material, KeyPbrMaps* m, KeyPbrReport* rep) {
    RotoRGB img;
    if (!roto_rgb_from_rgba(&img, k->srgb, KPB_W, KPB_H)) return false;
    KeyPbrParams p;
    key_pbr_params_default(&p);
    p.normal_engine = normal, p.material_engine = material;
    char err[256] = "";
    bool ok = key_pbr_compute(&img, k->alpha, &p, m, rep, err, sizeof err);
    CHECK(ok, "key-pbr: mapas calculados (%s)", err);
    roto_rgb_free(&img);
    return ok;
}

// --- Relighting: the truth under another sun against the key's plane ------------------------------------------------

// The plane (the footage = the first render, its alpha the matte) under the sun Lc2 in a mode: shading, the maps'
// folder (KP_SHADE_PBR). Returns the render (linear, top first) and its alpha.
static float* kpb_plane_render(const KpbScene* k, const char* foot, int shading, const char* dir, vec3 Lc2, float* alpha,
                               int* out_plane_frames) {
    static Scene s;
    kpb_base(&s, 0.12f);
    int cam = kpb_camera(&s);
    scene_update_world(&s);
    imagelib_open_media(&s, foot, 0);
    MaskSet* set = scene_masks(&s);
    int mi = mask_set_add(set, "Pessoa");
    Mask* m = &set->masks[mi];
    snprintf(m->clip, sizeof m->clip, "%s", foot);
    m->width = KPB_W, m->height = KPB_H;
    m->frame_start = m->frame_end = 1;
    int li = mask_add_layer(m, "Key", MASK_LAYER_MATTE);
    uint16_t* a16 = malloc(sizeof(uint16_t) * KPB_W * KPB_H);
    for (int i = 0; i < KPB_W * KPB_H; i++) a16[i] = (uint16_t)lrintf(fminf(1, fmaxf(0, k->alpha[i])) * 65535.0f);
    mask_matte_set16(&m->layers[li], 1, a16, KPB_W, KPB_H);
    free(a16);
    char err[256] = "";
    int pl = keyplane_from_mask(&s, mi, li, cam, err, sizeof err);
    CHECK(pl >= 0, "key-pbr: plano do recorte (%s)", err);
    if (pl < 0) {
        scene_clear(&s);
        return NULL;
    }
    s.objects[pl].keyplane.distance = 5.0f;
    s.objects[pl].keyplane.shading = (uint8_t)shading;
    s.objects[pl].keyplane.cast_shadow = false;
    snprintf(s.objects[pl].keyplane.pbr_dir, sizeof s.objects[pl].keyplane.pbr_dir, "%s", dir ? dir : "");
    keyplane_fit(&s, pl);
    keyplane_build_material(&s, pl);
    if (out_plane_frames && dir) {
        KeyPbrParams p;
        key_pbr_params_default(&p);
        int nb = keyplane_pbr_bake(&s, pl, 1, 1, 1, &p, true, NULL, NULL, NULL, err, sizeof err);
        *out_plane_frames = nb;
    }
    scene_update_world(&s);
    mat4 cw = object_matrix(&s.objects[cam]);
    kpb_sun(&s, cw, Lc2, 3.0f);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    imagelib_update_frames(&s, 1, true, 0);
    float* img = kpb_render(&s, 64, alpha, NULL);
    scene_clear(&s);
    keyplane_reset();
    return img;
}

// The relative error of a render against the truth inside the matte (linear RGB, top first; weight bottom first).
static double kpb_relerr(const float* a, const float* t, const float* inner_bottom) {
    double e = 0, s = 0;
    for (int y = 0; y < KPB_H; y++)
        for (int x = 0; x < KPB_W; x++) {
            size_t i = (size_t)y * KPB_W + x;
            if (inner_bottom[(size_t)(KPB_H - 1 - y) * KPB_W + x] <= 0) continue;
            for (int c = 0; c < 3; c++) e += fabs((double)a[i * 3 + c] - t[i * 3 + c]), s += fabs((double)t[i * 3 + c]);
        }
    return s > 0 ? e / s : 0;
}

// The same after the best single scale of a against t (an exposure).
static double kpb_relerr_si(const float* a, const float* t, const float* inner_bottom) {
    double at = 0, aa = 0;
    for (int y = 0; y < KPB_H; y++)
        for (int x = 0; x < KPB_W; x++) {
            size_t i = (size_t)y * KPB_W + x;
            if (inner_bottom[(size_t)(KPB_H - 1 - y) * KPB_W + x] <= 0) continue;
            for (int c = 0; c < 3; c++) at += (double)a[i * 3 + c] * t[i * 3 + c], aa += (double)a[i * 3 + c] * a[i * 3 + c];
        }
    double sc = aa > 0 ? at / aa : 1.0, e = 0, s = 0;
    for (int y = 0; y < KPB_H; y++)
        for (int x = 0; x < KPB_W; x++) {
            size_t i = (size_t)y * KPB_W + x;
            if (inner_bottom[(size_t)(KPB_H - 1 - y) * KPB_W + x] <= 0) continue;
            for (int c = 0; c < 3; c++) e += fabs(sc * a[i * 3 + c] - t[i * 3 + c]), s += fabs((double)t[i * 3 + c]);
        }
    return s > 0 ? e / s : 0;
}

// Writes the truth maps as a baked frame (the upper bound of the relighting).
static bool kpb_write_truth(const KpbScene* k, const char* dir) {
    KeyPbrMaps m;
    if (!key_pbr_maps_alloc(&m, KPB_W, KPB_H)) return false;
    size_t n = (size_t)KPB_W * KPB_H;
    memcpy(m.albedo, k->albedo, sizeof(float) * n * 3);
    memcpy(m.normal, k->normal, sizeof(float) * n * 3);
    memcpy(m.rough, k->rough, sizeof(float) * n);
    memcpy(m.metal, k->metal, sizeof(float) * n);
    memcpy(m.alpha, k->alpha, sizeof(float) * n);
    for (size_t i = 0; i < n; i++)
        if (m.normal[i * 3] == 0 && m.normal[i * 3 + 1] == 0 && m.normal[i * 3 + 2] == 0) m.normal[i * 3 + 2] = 1;
    tl_make_dirs(dir);
    char prefix[1200], err[256];
    snprintf(prefix, sizeof prefix, "%s/f%05d", dir, 1);
    bool ok = key_pbr_write_maps(prefix, &m, IMF_PNG, err, sizeof err);
    key_pbr_maps_free(&m);
    return ok;
}

static void test_key_pbr_scene(bool moge, bool marigold) {
    printf("key-pbr: cena sintética renderizada pelo Tlender (albedo, normal e rugosidade verdadeiros)\n");
    char foot[1100];
    snprintf(foot, sizeof foot, "%s/key_pbr_footage.png", ".");
    KpbScene k;
    vec3 L1 = v3(-0.55f, 0.5f, 0.68f); // toward the light, the camera's frame: upper left in front
    double t0 = tl_time_seconds();
    if (!kpb_scene(&k, v3(-L1.x, -L1.y, -L1.z), ".")) {
        CHECK(false, "key-pbr: cena sintética");
        return;
    }
    printf("    cena e verdades em %.1f s\n", tl_time_seconds() - t0);
    png_write_rgba("key_pbr_footage.png", k.srgb, KPB_W, KPB_H);
    size_t n = (size_t)KPB_W * KPB_H;
    double cover = 0;
    for (size_t i = 0; i < n; i++) cover += k.inner[i];
    CHECK(cover > 0.15 * (double)n, "key-pbr: os objetos cobrem a imagem (%.0f%%)", 100.0 * cover / (double)n);
    // the own path
    KeyPbrMaps own, net;
    KeyPbrReport ro, rn;
    memset(&net, 0, sizeof net);
    bool okown = kpb_maps(&k, KPBR_OWN, KPBR_OWN, &own, &ro);
    double own_ang = okown ? key_pbr_angular_error(own.normal, k.normal, k.inner, n) : 999;
    double own_alb = okown ? key_pbr_albedo_error(own.albedo, k.albedo, k.inner, n) : 9;
    double own_rgh = okown ? key_pbr_scalar_error(own.rough, k.rough, k.inner, n) : 9;
    double own_met = okown ? key_pbr_scalar_error(own.metal, k.metal, k.inner, n) : 9;
    // the footage itself as the albedo (no correction at all)
    float* fs = malloc(sizeof(float) * n * 3);
    for (int y = 0; y < KPB_H; y++)
        for (int x = 0; x < KPB_W; x++)
            for (int c = 0; c < 3; c++)
                fs[((size_t)(KPB_H - 1 - y) * KPB_W + x) * 3 + c] = k.srgb[((size_t)y * KPB_W + x) * 4 + c] / 255.0f;
    double foot_alb = key_pbr_albedo_error(fs, k.albedo, k.inner, n);
    free(fs);
    printf("    próprio: normal %.2f graus, albedo %.4f (filmagem %.4f), rugosidade %.3f, metálico %.3f (%.0f + %.0f ms)\n",
           own_ang, own_alb, foot_alb, own_rgh, own_met, ro.ms_normal, ro.ms_material);
    CHECK(okown && own_ang < 40.0 && own_alb < foot_alb, "key-pbr: caminho próprio melhor que nada (albedo %.4f < %.4f)",
          own_alb, foot_alb);
    float Ld[3] = { ro.light_dir[0], ro.light_dir[1], ro.light_dir[2] };
    vec3 L1n = v3_norm(L1);
    float lang = acosf(fminf(1.0f, Ld[0] * L1n.x + Ld[1] * L1n.y + Ld[2] * L1n.z)) * 57.29578f;
    printf("    luz achada a %.1f graus da verdadeira\n", lang);
    double net_ang = 999, net_alb = 9, net_rgh = 9, net_met = 9, hyb_alb = 9;
    if (moge || marigold) {
        bool okn = kpb_maps(&k, moge ? KPBR_NETWORK : KPBR_OWN, marigold ? KPBR_NETWORK : KPBR_OWN, &net, &rn);
        if (okn) {
            net_ang = key_pbr_angular_error(net.normal, k.normal, k.inner, n);
            net_alb = key_pbr_albedo_error(net.albedo, k.albedo, k.inner, n);
            net_rgh = key_pbr_scalar_error(net.rough, k.rough, k.inner, n);
            net_met = key_pbr_scalar_error(net.metal, k.metal, k.inner, n);
            printf("    redes: normal %.2f graus (%s, %s, %.0f ms), albedo %.4f, rugosidade %.3f, metálico %.3f (%s, %s, %.0f ms)\n",
                   net_ang, rn.normal_model, rn.normal_device, rn.ms_normal, net_alb, net_rgh, net_met, rn.material_model,
                   rn.material_device, rn.ms_material);
            // the maps for a look (the build folder): key_pbr_net_*.png, and the truth's key_pbr_truth_*.png
            char werr[256];
            key_pbr_write_maps("key_pbr_net", &net, IMF_PNG, werr, sizeof werr);
            KeyPbrMaps tm;
            if (key_pbr_maps_alloc(&tm, KPB_W, KPB_H)) {
                memcpy(tm.albedo, k.albedo, sizeof(float) * n * 3), memcpy(tm.normal, k.normal, sizeof(float) * n * 3);
                memcpy(tm.rough, k.rough, sizeof(float) * n), memcpy(tm.metal, k.metal, sizeof(float) * n);
                memcpy(tm.alpha, k.alpha, sizeof(float) * n);
                key_pbr_write_maps("key_pbr_truth", &tm, IMF_PNG, werr, sizeof werr);
                key_pbr_maps_free(&tm);
            }
        }
        if (moge) {
            CHECK(okn && rn.normal_by == KPBR_NETWORK && net_ang < own_ang,
                  "key-pbr: normal do MoGe-2 melhor que o próprio (%.2f < %.2f graus)", net_ang, own_ang);
            // the phone without Marigold: MoGe-2's normals into the own light and albedo
            KeyPbrMaps hy;
            KeyPbrReport rh;
            if (kpb_maps(&k, KPBR_NETWORK, KPBR_OWN, &hy, &rh)) {
                hyb_alb = key_pbr_albedo_error(hy.albedo, k.albedo, k.inner, n);
                printf("    MoGe-2 + albedo próprio (o celular): albedo %.4f\n", hyb_alb);
                CHECK(hyb_alb < foot_alb, "key-pbr: com as normais do MoGe-2 o albedo próprio também melhora (%.4f)", hyb_alb);
                key_pbr_maps_free(&hy);
            }
        }
        if (marigold) {
            CHECK(okn && rn.material_by == KPBR_NETWORK && net_alb < own_alb,
                  "key-pbr: albedo do Marigold melhor que o próprio (%.4f < %.4f)", net_alb, own_alb);
            // regression (the reference video, 1080 x 1920): a portrait image whose 768 side gives a 432-wide input, a
            // latent of 54 that the exported UNet refused (Marigold fell back to the own path without a word)
            {
                RotoRGB pimg = { 90, 160, malloc(sizeof(float) * 90 * 160 * 3) };
                for (int i = 0; pimg.p && i < 90 * 160 * 3; i++) pimg.p[i] = 0.3f + 0.4f * (float)((i / 3) % 90) / 90.0f;
                float* pa = malloc(sizeof(float) * 90 * 160 * 3);
                char e4[256] = "", dv[48];
                bool pok = pimg.p && pa && key_pbr_material_marigold(&pimg, 4, 768, pa, NULL, NULL, dv, sizeof dv, e4, sizeof e4);
                CHECK(pok, "key-pbr: Marigold num quadro em pé (90x160 -> 432x768) (%s)", e4);
                free(pa);
                roto_rgb_free(&pimg);
            }
            CHECK(okn && net_rgh < own_rgh, "key-pbr: rugosidade do Marigold melhor que a constante (%.3f < %.3f)", net_rgh,
                  own_rgh);
            CHECK(okn && fabs(net_met - own_met) < 1e-6, "key-pbr: metálico constante por padrão também com o Marigold (%.3f)",
                  net_met);
            // its own metallic map, measured (not the default: see KeyPbrParams.metal_from_network)
            RotoRGB im2;
            if (roto_rgb_from_rgba(&im2, k.srgb, KPB_W, KPB_H)) {
                KeyPbrParams pm;
                key_pbr_params_default(&pm);
                pm.normal_engine = KPBR_OWN, pm.material_engine = KPBR_NETWORK, pm.metal_from_network = true;
                KeyPbrMaps mm;
                char e3[256];
                if (key_pbr_compute(&im2, k.alpha, &pm, &mm, NULL, e3, sizeof e3)) {
                    double mg_met = key_pbr_scalar_error(mm.metal, k.metal, k.inner, n);
                    double gold = 0, gw = 0, rest = 0, rw = 0; // its metallic on the gold ball and on the rest
                    for (size_t i = 0; i < n; i++) {
                        if (k.inner[i] <= 0) continue;
                        if (k.metal[i] > 0.5f) gold += mm.metal[i], gw++;
                        else rest += mm.metal[i], rw++;
                    }
                    printf("    metálico do Marigold (opcional): erro %.3f (constante %.3f); média no ouro %.2f, no resto %.2f\n",
                           mg_met, own_met, gw > 0 ? gold / gw : 0, rw > 0 ? rest / rw : 0);
                    CHECK(gw > 0 && rw > 0 && gold / gw > rest / rw, "key-pbr: o Marigold vê o ouro mais metálico que o resto");
                    key_pbr_maps_free(&mm);
                }
                roto_rgb_free(&im2);
            }
        }
    }
    // the files: PNG 16 bits and EXR of the four maps
    {
        char err[256] = "";
        bool w1 = key_pbr_write_maps("key_pbr_own", &own, IMF_PNG, err, sizeof err);
        bool w2 = w1 && key_pbr_write_maps("key_pbr_own", &own, IMF_OPEN_EXR, err, sizeof err);
        int iw = 0, ih = 0;
        size_t fl = 0;
        uint8_t* fb = read_file_bytes("key_pbr_own_normal.png", &fl);
        uint16_t* s16 = NULL;
        uint8_t* d8 = fb ? png_decode_rgba16(fb, fl, &iw, &ih, &s16, err, sizeof err) : NULL;
        // the center pixel of the image (inside the head) back from the 16-bit file
        bool same = s16 && iw == KPB_W && ih == KPB_H;
        if (same) {
            int x = 60, yb = KPB_H - 1 - 60;
            for (int c = 0; c < 3; c++)
                same &= fabsf((float)s16[((size_t)60 * KPB_W + x) * 4 + c] / 65535.0f -
                              (own.normal[((size_t)yb * KPB_W + x) * 3 + c] * 0.5f + 0.5f)) < 2e-4f;
        }
        int64_t sz = 0, mt = 0;
        CHECK(w2 && same && tl_file_info("key_pbr_own_albedo.exr", &sz, &mt) && sz > 0,
              "key-pbr: os 4 mapas em PNG 16 bits (lidos de volta) e EXR (%s)", err);
        free(fb), free(d8), free(s16);
        for (int mp = 0; mp < KPBR_MAP_COUNT; mp++) {
            char p[256];
            snprintf(p, sizeof p, "key_pbr_own_%s.png", key_pbr_map_name(mp));
            remove(p);
            snprintf(p, sizeof p, "key_pbr_own_%s.exr", key_pbr_map_name(mp));
            remove(p);
        }
    }
    // relighting: a sun from the right in front
    printf("key-pbr: reiluminar o plano com outra luz contra o render da verdade\n");
    vec3 L2 = v3(0.75f, 0.15f, 0.64f);
    vec3 L2t = v3(-L2.x, -L2.y, -L2.z);
    KpbScene k2;
    double tr = tl_time_seconds();
    bool ok2 = kpb_scene(&k2, L2t, ".");
    CHECK(ok2, "key-pbr: a verdade sob o outro sol");
    if (ok2) {
        float* tlin = k2.beauty;
        char dir_own[256] = "key_pbr_bake_own", dir_truth[256] = "key_pbr_bake_truth", dir_net[256] = "key_pbr_bake_net";
        float* al = malloc(sizeof(float) * n);
        float* r_lit = kpb_plane_render(&k, foot, KP_SHADE_LIT, NULL, L2t, al, NULL);
        float* r_foot = kpb_plane_render(&k, foot, KP_SHADE_FOOTAGE, NULL, L2t, al, NULL);
        kpb_write_truth(&k, dir_truth);
        float* r_truth = kpb_plane_render(&k, foot, KP_SHADE_PBR, dir_truth, L2t, al, NULL);
        // the own maps baked through the plane itself (keyplane_pbr_bake: the plane's image, the own engines)
        int nb = 0;
        char env_n[16], env_m[16];
        (void)env_n, (void)env_m;
        bool had_moge = moge, had_mg = marigold;
        // the bake uses AUTO: hide the networks for the own run by pointing the models elsewhere
        char models[1100], none[1100];
        snprintf(models, sizeof models, "%s/tests/data/pbr_models_tmp", TLENDER_SOURCE_DIR);
        snprintf(none, sizeof none, "%s/tests/data/pbr_models_tmp/none", TLENDER_SOURCE_DIR);
        key_setenv("TLENDER_PBR_MODELS", none);
        key_pbr_release_all();
        float* r_own = kpb_plane_render(&k, foot, KP_SHADE_PBR, dir_own, L2t, al, &nb);
        CHECK(nb == 1, "key-pbr: bake do plano gravou o quadro (%d)", nb);
        key_setenv("TLENDER_PBR_MODELS", models);
        float* r_net = NULL;
        if (had_moge || had_mg) r_net = kpb_plane_render(&k, foot, KP_SHADE_PBR, dir_net, L2t, al, &nb);
        double e_lit = r_lit ? kpb_relerr(r_lit, tlin, k.inner) : 9, e_foot = r_foot ? kpb_relerr(r_foot, tlin, k.inner) : 9;
        double e_tru = r_truth ? kpb_relerr(r_truth, tlin, k.inner) : 9, e_own = r_own ? kpb_relerr(r_own, tlin, k.inner) : 9;
        double e_net = r_net ? kpb_relerr(r_net, tlin, k.inner) : 9;
        printf("    erro relativo sob a luz nova: mapas verdadeiros %.3f, redes %.3f, próprio %.3f | iluminado pela filmagem %.3f, "
               "cor da filmagem %.3f (%.1f s)\n",
               e_tru, e_net, e_own, e_lit, e_foot, tl_time_seconds() - tr);
        // (what is left with the true maps: the shadows the objects cast on each other and their bounced light, which a
        // flat plane cannot have)
        CHECK(e_tru < 0.2 && e_tru < 0.3 * e_lit,
              "key-pbr: com os mapas verdadeiros o plano reiluminado é o render da verdade (%.3f)", e_tru);
        CHECK(e_own < e_lit && e_own < e_foot, "key-pbr: mapas próprios reiluminam melhor que a filmagem (%.3f < %.3f, %.3f)",
              e_own, e_lit, e_foot);
        // the same up to one exposure (the footage's light strength is unknown, so is the albedo's scale): the shading
        // and the colors the maps give under the new light
        double s_tru = r_truth ? kpb_relerr_si(r_truth, tlin, k.inner) : 9, s_own = r_own ? kpb_relerr_si(r_own, tlin, k.inner) : 9;
        double s_net = r_net ? kpb_relerr_si(r_net, tlin, k.inner) : 9, s_lit = r_lit ? kpb_relerr_si(r_lit, tlin, k.inner) : 9;
        double s_foot = r_foot ? kpb_relerr_si(r_foot, tlin, k.inner) : 9;
        printf("    a menos da exposição: mapas verdadeiros %.3f, redes %.3f, próprio %.3f | iluminado pela filmagem %.3f, "
               "cor da filmagem %.3f\n",
               s_tru, s_net, s_own, s_lit, s_foot);
        CHECK(s_own < s_lit && s_own < s_foot, "key-pbr: a menos da exposição, próprio melhor que a filmagem (%.3f)", s_own);
        if (r_net) {
            CHECK(e_net < e_own, "key-pbr: mapas das redes reiluminam melhor que os próprios (%.3f < %.3f)", e_net, e_own);
            CHECK(s_net < s_own, "key-pbr: a menos da exposição, redes melhor que o próprio (%.3f < %.3f)", s_net, s_own);
        }
        // the proof images: truth | truth maps | networks | own | footage colors
        uint8_t* row = malloc((size_t)KPB_W * 5 * KPB_H * 4);
        float* imgs[5] = { tlin, r_truth, r_net ? r_net : r_own, r_own, r_foot };
        for (int q = 0; q < 5; q++) {
            uint8_t* t8 = malloc((size_t)KPB_W * KPB_H * 4);
            if (imgs[q]) render_tonemap_image(imgs[q], KPB_W, KPB_H, 0.0f, VIEW_STANDARD, t8);
            else memset(t8, 0, (size_t)KPB_W * KPB_H * 4);
            for (int y = 0; y < KPB_H; y++) memcpy(row + ((size_t)y * KPB_W * 5 + (size_t)q * KPB_W) * 4, t8 + (size_t)y * KPB_W * 4, (size_t)KPB_W * 4);
            free(t8);
        }
        for (size_t i = 0; i < (size_t)KPB_W * 5 * KPB_H; i++) row[i * 4 + 3] = 255;
        png_write_rgba("key_pbr_relight.png", row, KPB_W * 5, KPB_H);
        free(row);
        free(r_lit), free(r_foot), free(r_truth), free(r_own), free(r_net), free(al);
        const char* dirs[3] = { dir_own, dir_truth, dir_net };
        for (int d = 0; d < 3; d++)
            for (int mp = 0; mp < KPBR_MAP_COUNT; mp++) {
                char p[400];
                snprintf(p, sizeof p, "%s/f00001_%s.png", dirs[d], key_pbr_map_name(mp));
                remove(p);
                snprintf(p, sizeof p, "%s/f00001_%s.exr", dirs[d], key_pbr_map_name(mp));
                remove(p);
            }
        kpb_free(&k2);
    }
    key_pbr_maps_free(&own);
    key_pbr_maps_free(&net);
    kpb_free(&k);
}

// --- The plane's material, the provider, the file ----------------------------------------------------------------------

static void test_key_pbr_plane(void) {
    printf("key-pbr: material PBR do plano, imagens por quadro e .tlend v105\n");
    static Scene s;
    kpb_base(&s, 0.1f);
    int cam = kpb_camera(&s);
    scene_update_world(&s);
    // a footage and a matte: a disk
    uint8_t* px = malloc((size_t)KPB_W * KPB_H * 4);
    uint16_t* a16 = malloc(sizeof(uint16_t) * KPB_W * KPB_H);
    for (int y = 0; y < KPB_H; y++)
        for (int x = 0; x < KPB_W; x++) {
            float dx = (float)x + 0.5f - 100, dy = (float)y + 0.5f - 75;
            bool in = dx * dx + dy * dy < 50 * 50;
            uint8_t* p = &px[((size_t)y * KPB_W + x) * 4];
            p[0] = in ? 200 : 40, p[1] = in ? 150 : 40, p[2] = in ? 100 : 40, p[3] = 255;
            a16[(size_t)(KPB_H - 1 - y) * KPB_W + x] = in ? 65535 : 0;
        }
    png_write_rgba("key_pbr_disk.png", px, KPB_W, KPB_H);
    free(px);
    imagelib_open_media(&s, "key_pbr_disk.png", 0);
    MaskSet* set = scene_masks(&s);
    int mi = mask_set_add(set, "Pessoa");
    Mask* m = &set->masks[mi];
    snprintf(m->clip, sizeof m->clip, "%s", "key_pbr_disk.png");
    m->width = KPB_W, m->height = KPB_H;
    m->frame_start = 1, m->frame_end = 10;
    int li = mask_add_layer(m, "Key", MASK_LAYER_MATTE);
    for (int f = 1; f <= 10; f++) mask_matte_set16(&m->layers[li], f, a16, KPB_W, KPB_H);
    free(a16);
    char err[256] = "";
    int pl = keyplane_from_mask(&s, mi, li, cam, err, sizeof err);
    CHECK(pl >= 0, "key-pbr: plano (%s)", err);
    if (pl < 0) {
        scene_clear(&s);
        return;
    }
    KeyPlane* kp = &s.objects[pl].keyplane;
    kp->shading = KP_SHADE_PBR;
    kp->pbr_normal = 0.8f;
    snprintf(kp->pbr_dir, sizeof kp->pbr_dir, "%s", "key_pbr_bake_plane");
    int mat = keyplane_build_material(&s, pl);
    const NodeTree* t = mat >= 0 ? s.materials[mat].tree : NULL;
    int ntex = 0, nmap = -1, sep = -1, pr = -1;
    bool keys[KP_PBR_KEYS] = { false };
    for (int i = 0; t && i < t->node_count; i++) {
        const Node* nd = &t->nodes[i];
        if (nd->type == NODE_TEX_IMAGE) {
            ntex++;
            for (int w = 0; w < KP_PBR_KEYS; w++) {
                char key[TL_IMAGE_PATH_LEN];
                keyplane_pbr_key(s.objects[pl].name, w, key, sizeof key);
                if (strcmp(nd->image, key) == 0) keys[w] = (w == KP_PBR_ALBEDO) == (nd->prop[2] == IMAGE_COLORSPACE_SRGB);
            }
        }
        if (nd->type == NODE_NORMAL_MAP) nmap = i;
        if (nd->type == NODE_SEPARATE_COLOR) sep = i;
        if (nd->type == NODE_BSDF_PRINCIPLED) pr = i;
    }
    CHECK(t && ntex == 4 && keys[0] && keys[1] && keys[2] && nmap >= 0 && sep >= 0 && pr >= 0 &&
              fabsf(t->nodes[nmap].in[0][0] - 0.8f) < 1e-6f,
          "key-pbr: material com albedo (sRGB), normal e material (Non-Color), Normal Map com a força");
    // bake frames 1, 4, 7 (every 3rd) and the provider's choice
    KeyPbrParams p;
    key_pbr_params_default(&p);
    p.normal_engine = p.material_engine = KPBR_OWN;
    p.roughness = 0.4f, p.metallic = 0.2f;
    int calls = 0;
    int nb = keyplane_pbr_bake(&s, pl, 1, 7, 3, &p, false, NULL, NULL, NULL, err, sizeof err);
    (void)calls;
    CHECK(nb == 3, "key-pbr: bake de 3 quadros (1, 4, 7) (%d, %s)", nb, err);
    CHECK(keyplane_pbr_frame(kp->pbr_dir, 1) == 1 && keyplane_pbr_frame(kp->pbr_dir, 3) == 1 &&
              keyplane_pbr_frame(kp->pbr_dir, 5) == 4 && keyplane_pbr_frame(kp->pbr_dir, 10) == 7 &&
              keyplane_pbr_frame(kp->pbr_dir, 0) == 1 && keyplane_pbr_frame("", 3) == -1,
          "key-pbr: o quadro dos mapas é o último assado até ele (o primeiro antes do início)");
    // the images through the cache: the material one = roughness in R, metallic in G
    char key[TL_IMAGE_PATH_LEN];
    keyplane_pbr_key(s.objects[pl].name, KP_PBR_MATERIAL, key, sizeof key);
    imagelib_update_frames(&s, 5, true, 0);
    const TlImage* im = image_cache_get(key);
    bool matok = im && im->width == KPB_W && im->height == KPB_H && im->tex16;
    if (matok) {
        uint32_t w0 = im->tex16[((size_t)75 * KPB_W + 100) * 2]; // R | G << 16 at the disk's center
        float r = (float)(w0 & 0xFFFF) / 65535.0f, g = (float)(w0 >> 16) / 65535.0f;
        matok = fabsf(r - 0.4f) < 0.002f && fabsf(g - 0.2f) < 0.002f;
    }
    CHECK(matok, "key-pbr: imagem do material (rugosidade R, metálico G, 16 bits) servida pelo plano");
    keyplane_pbr_key(s.objects[pl].name, KP_PBR_NORMAL, key, sizeof key);
    im = image_cache_get(key);
    bool nok = im && im->width == KPB_W && im->tex16;
    if (nok) { // the disk's center faces the camera: (0.5, 0.5, 1)
        uint32_t w0 = im->tex16[((size_t)75 * KPB_W + 100) * 2], w1 = im->tex16[((size_t)75 * KPB_W + 100) * 2 + 1];
        nok = fabsf((float)(w0 & 0xFFFF) / 65535.0f - 0.5f) < 0.02f && fabsf((float)(w0 >> 16) / 65535.0f - 0.5f) < 0.02f &&
              (float)(w1 & 0xFFFF) / 65535.0f > 0.98f;
    }
    CHECK(nok, "key-pbr: imagem do normal servida (o centro do disco de frente para a câmera)");
    // .tlend v105
    const char* path = "key_pbr_plane.tlend";
    View3D view;
    view3d_init(&view);
    bool saved = scene_save_file(&s, &view, path, err, sizeof err);
    CHECK(saved, "key-pbr: gravar .tlend (%s)", err);
    static Scene r;
    scene_init_empty(&r);
    bool loaded = saved && scene_load_file(&r, &view, path, err, sizeof err);
    CHECK(loaded, "key-pbr: ler .tlend (%s)", err);
    int rp = -1;
    for (int i = 0; loaded && i < r.object_count; i++)
        if (strcmp(r.objects[i].name, s.objects[pl].name) == 0) rp = i;
    const KeyPlane* rk = rp >= 0 ? &r.objects[rp].keyplane : NULL;
    CHECK(rk && rk->shading == KP_SHADE_PBR && fabsf(rk->pbr_normal - 0.8f) < 1e-6f && strcmp(rk->pbr_dir, kp->pbr_dir) == 0,
          "key-pbr: .tlend guarda o modo PBR, a pasta e a força do normal");
    int others = 0;
    for (int i = 0; loaded && i < r.object_count; i++)
        if (i != rp) others += r.objects[i].keyplane.pbr_dir[0] != 0 || r.objects[i].keyplane.pbr_normal != 1.0f;
    CHECK(loaded && others == 0, "key-pbr: os outros objetos ficam sem mapas (%d)", others);
    scene_clear(&r);
    remove(path);
    for (int f = 1; f <= 7; f += 3)
        for (int mp = 0; mp < KPBR_MAP_COUNT; mp++) {
            char fp[400];
            keyplane_pbr_path(kp->pbr_dir, f, mp, fp, sizeof fp);
            remove(fp);
        }
    char dd[600];
    keyplane_pbr_default_dir("C:/cenas/quarto.tlend", "Plano", dd, sizeof dd);
    CHECK(strcmp(dd, "C:/cenas/quarto_pbr/Plano") == 0, "key-pbr: pasta padrão ao lado da cena (%s)", dd);
    scene_clear(&s);
    keyplane_reset();
    remove("key_pbr_disk.png");
}

static void test_key_pbr_all(void) {
    bool moge = false, marigold = false;
    kpb_models(&moge, &marigold);
    test_key_pbr_own_pieces();
    test_key_pbr_plane();
    test_key_pbr_scene(moge, marigold);
    key_pbr_release_all();
}

// --- The proof on the reference video --------------------------------------------------------------------------------

static int key_pbr_video(const char* outdir) {
    const char* path = getenv("TLENDER_KEY_VIDEO");
    if (!path || !path[0]) {
        printf("AVISO: TLENDER_KEY_VIDEO não definida: a prova foi pulada\n");
        return 0;
    }
    const VideoInfo* vi = video_info(path, VIDEO_MOVIE);
    if (!vi || vi->kind != VIDEO_MOVIE) {
        printf("key-pbr-video: não consegui ler o vídeo\n");
        return 1;
    }
    bool moge = false, marigold = false;
    kpb_models(&moge, &marigold);
    char models[1100];
    snprintf(models, sizeof models, "%s/tests/data/key_models_tmp", TLENDER_SOURCE_DIR);
    if (!getenv("TLENDER_MATTE_MODELS")) key_setenv("TLENDER_MATTE_MODELS", models);
    tl_make_dirs(outdir);
    int frame = 121;
    if (frame > vi->frame_count) frame = vi->frame_count;
    char err[512] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    static Scene s;
    scene_init_empty(&s);
    s.frame_current = frame;
    int W = vi->width, H = vi->height;
    imagelib_open_media(&s, path, 0);
    MaskSet* set = scene_masks(&s);
    int mi = mask_set_add(set, "Pessoa");
    Mask* m = &set->masks[mi];
    snprintf(m->clip, sizeof m->clip, "%s", path);
    m->width = W, m->height = H;
    m->frame_start = 1, m->frame_end = frame;
    int li = mask_add_layer(m, "Key", MASK_LAYER_MATTE);
    float pts[16][3], rad[16];
    MaskSeed sd;
    memset(&sd, 0, sizeof sd);
    sd.frame = 1, sd.box[0] = 1, sd.box[2] = 0, sd.count = key_video_pins(pts, rad, 16), sd.pts = pts, sd.radius = rad;
    mask_seed_set(&m->layers[li], &sd);
    char why[256];
    KeyVideo kv = { path, W, H };
    RotoAutoReport rep;
    double ms = key_video_run(m, li, &kv, frame, roto_sam_available(why, sizeof why) ? ROTO_ENGINE_SAM : ROTO_ENGINE_OWN,
                              ROTO_MATTING_AUTO, &rep);
    printf("key-pbr-video: key até o quadro %d, %.0f ms/quadro (%s, %s)\n", frame, ms, rep.sam ? "SAM 2" : "próprio",
           rep.matting == ROTO_MATTING_VITMATTE ? "ViTMatte" : "recorte próprio");
    int cam = scene_add_camera(&s, v3(0, -3.2f, 1.25f), v3(TL_PI * 0.5f, 0, 0));
    s.objects[cam].cam_lens_mm = 26.0f;
    s.objects[cam].cam.sensor_w = 36.0f;
    s.objects[cam].cam.sensor_fit = CAM_FIT_AUTO;
    int rw = W / 2, rh = H / 2;
    s.render.res_x = rw, s.render.res_y = rh, s.render.res_percent = 100;
    s.render.samples = 64;
    s.render.max_bounces = 3;
    s.render.view_transform = VIEW_STANDARD;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.03f;
    s.render.film_transparent = false;
    scene_update_world(&s);
    int pl = keyplane_from_mask(&s, mi, li, cam, err, sizeof err);
    if (pl < 0) {
        printf("key-pbr-video: %s\n", err);
        return 1;
    }
    KeyPlane* kp = &s.objects[pl].keyplane;
    kp->distance = 3.0f;
    kp->shading = KP_SHADE_PBR;
    kp->cast_shadow = false;
    snprintf(kp->pbr_dir, sizeof kp->pbr_dir, "%s", outdir);
    keyplane_fit(&s, pl);
    keyplane_build_material(&s, pl);
    scene_update_world(&s);
    KeyPbrParams p;
    key_pbr_params_default(&p);
    KeyPbrReport pr;
    // the frame before first (the networks' sessions are made there), then frame 121: its time is the steady one
    double t0 = tl_time_seconds();
    int nb = keyplane_pbr_bake(&s, pl, frame - 1, frame - 1, 1, &p, false, NULL, NULL, &pr, err, sizeof err);
    double first = tl_time_seconds() - t0;
    t0 = tl_time_seconds();
    if (nb == 1) nb = keyplane_pbr_bake(&s, pl, frame, frame, 1, &p, true, NULL, NULL, &pr, err, sizeof err);
    if (nb != 1) {
        printf("key-pbr-video: bake falhou (%s)\n", err);
        return 1;
    }
    printf("key-pbr-video: mapas do quadro %d em %.1f s (o primeiro quadro, abrindo as redes: %.1f s): normal %s (%s, %.0f ms), "
           "material %s (%s, %.0f ms)\n",
           frame, tl_time_seconds() - t0, first, pr.normal_model, pr.normal_device, pr.ms_normal, pr.material_model,
           pr.material_device, pr.ms_material);
    if (pr.why[0]) printf("  (rede não usada: %s)\n", pr.why);
    for (int mp = 0; mp < KPBR_MAP_COUNT; mp++) {
        char fp[1200];
        keyplane_pbr_path(outdir, frame, mp, fp, sizeof fp);
        printf("  %s\n", fp);
    }
    // a side light (from the person's left, in front) and a dim fill; a dark floor-less room
    mat4 cw = object_matrix(&s.objects[cam]);
    int l1 = scene_add_light_type(&s, mat4_mul_point(cw, v3(-2.6f, 0.4f, -1.6f)), LIGHT_POINT);
    s.objects[l1].light_power_w = 1400.0f;
    s.objects[l1].light_radius = 0.15f;
    s.objects[l1].light_color[0] = 1.0f, s.objects[l1].light_color[1] = 0.85f, s.objects[l1].light_color[2] = 0.7f;
    scene_update_world(&s);
    scene_evaluate(&s, frame);
    int outs = 0;
    for (int pass = 0; pass < 2; pass++) { // the PBR plane, then the same light on the footage's own colors (lit)
        kp->shading = pass == 0 ? KP_SHADE_PBR : KP_SHADE_LIT;
        keyplane_build_material(&s, pl);
        imagelib_update_frames(&s, frame, true, 0);
        RenderCamera rc;
        render_camera_from_scene(&s, cam, rw, rh, &rc);
        float* img = NULL;
        if (g_gpu_ok) {
            GpuRenderJob* job = gpu_render_start_ex(&g_gpu, &s, &rc, 64, err, sizeof err);
            if (job) {
                gpu_render_wait(job);
                img = malloc(sizeof(float) * 3 * (size_t)rw * rh);
                gpu_render_read(job, img, NULL, NULL);
                gpu_render_free(job);
            }
        }
        if (!img) {
            RenderJob* job = render_start_ex(&s, &rc, 64, 0, err, sizeof err);
            if (job) {
                RenderStatus st;
                wait_render(job, &st);
                img = malloc(sizeof(float) * 3 * (size_t)rw * rh);
                render_read(job, img, NULL, NULL);
                render_free(job);
            }
        }
        if (!img) continue;
        uint8_t* rgba = malloc((size_t)rw * rh * 4);
        render_tonemap_image(img, rw, rh, 0.0f, VIEW_STANDARD, rgba);
        char op[1200];
        snprintf(op, sizeof op, "%s/quadro_%d_%s.png", outdir, frame, pass == 0 ? "reiluminado_pbr" : "luz_sobre_a_filmagem");
        bool ok = png_write_rgba(op, rgba, rw, rh);
        printf("  %s (%dx%d, %s)\n", ok ? op : "falhou", rw, rh, g_gpu_ok ? "GPU" : "CPU");
        outs += ok;
        free(rgba), free(img);
    }
    scene_clear(&s);
    keyplane_reset();
    key_pbr_release_all();
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    return outs == 2 ? 0 : 1;
}

// --- Marigold against diffusers (tools/marigold_export.py --ref) ----------------------------------------------------

void key_pbr_marigold_noise(float* p, int lw, int lh);
void key_pbr_marigold_size(int w, int h, int side, int* pw, int* ph);

static int key_pbr_ref(const char* folder) {
    bool moge = false, marigold = false;
    kpb_models(&moge, &marigold);
    if (!marigold) return 1;
    tl_make_dirs(folder);
    KpbScene k;
    if (!kpb_scene(&k, v3(0.55f, -0.5f, -0.68f), folder)) return 1;
    char p[1200];
    snprintf(p, sizeof p, "%s/pbr_ref_rgb.png", folder);
    png_write_rgba(p, k.srgb, KPB_W, KPB_H);
    int steps = 4, side = 768, pw, ph;
    key_pbr_marigold_size(KPB_W, KPB_H, side, &pw, &ph);
    int lw = (pw + 63) / 64 * 8, lh = (ph + 63) / 64 * 8; // as key_pbr_material_marigold (diffusers pads less: compare
                                                           // where both agree, a 768 x 576 input)
    float* noise = malloc(sizeof(float) * 8 * (size_t)lw * lh);
    key_pbr_marigold_noise(noise, lw, lh);
    snprintf(p, sizeof p, "%s/pbr_ref_noise.f32", folder);
    FILE* f = fopen(p, "wb");
    if (f) fwrite(noise, sizeof(float), 8 * (size_t)lw * lh, f), fclose(f);
    free(noise);
    snprintf(p, sizeof p, "%s/pbr_ref_meta.txt", folder);
    f = fopen(p, "w");
    if (f) fprintf(f, "steps=%d side=%d lw=%d lh=%d\n", steps, side, lw, lh), fclose(f);
    RotoRGB img;
    roto_rgb_from_rgba(&img, k.srgb, KPB_W, KPB_H);
    size_t n = (size_t)KPB_W * KPB_H;
    float* alb = malloc(sizeof(float) * n * 3);
    float* rg = malloc(sizeof(float) * n);
    float* mt = malloc(sizeof(float) * n);
    char err[256], dev[48];
    bool ok = key_pbr_material_marigold(&img, steps, side, alb, rg, mt, dev, sizeof dev, err, sizeof err);
    if (ok) { // as diffusers' prediction: [2, H, W, 3] top row first (albedo; roughness, metallic, -)
        float* o = calloc(2 * n * 3, sizeof(float));
        for (int y = 0; y < KPB_H; y++)
            for (int x = 0; x < KPB_W; x++) {
                size_t b = (size_t)(KPB_H - 1 - y) * KPB_W + x, t = (size_t)y * KPB_W + x;
                for (int c = 0; c < 3; c++) o[t * 3 + c] = alb[b * 3 + c];
                o[(n + t) * 3] = rg[b], o[(n + t) * 3 + 1] = mt[b];
            }
        snprintf(p, sizeof p, "%s/pbr_ref_app.f32", folder);
        f = fopen(p, "wb");
        if (f) fwrite(o, sizeof(float), 2 * n * 3, f), fclose(f);
        free(o);
        printf("key-pbr-ref: Marigold do app (%s) gravado em %s\n", dev, p);
    } else printf("key-pbr-ref: %s\n", err);
    free(alb), free(rg), free(mt);
    roto_rgb_free(&img);
    kpb_free(&k);
    key_pbr_release_all();
    return ok ? 0 : 1;
}
