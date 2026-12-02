// The shelf's material previews (texthumb.h): the preview shapes, the studio, the composite and the rasterizer.
#include "texthumb.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "image.h"
#include "mesh.h"
#include "platform.h"
#include "studiolight.h"
#include "texcomp.h"
#include "texlib.h"
#include "texstore.h"

#define PI_F 3.14159265f

static float sat(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }
static float mixf(float a, float b, float t) { return a + (b - a) * t; }
static float srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static float linear_to_srgb(float c) {
    c = sat(c);
    return c <= 0.0031308f ? 12.92f * c : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

// --- The preview shapes -------------------------------------------------------------------------------------------

// A rounded cube (half size 1, edge radius R) with a shallow groove around its middle, built on a lattice of N cells
// per face side so the faces share their border vertices (smooth normals across the edges); one UV cell per face in a
// 3 x 2 atlas, the side faces with v up.
#define CUBE_N 96
#define CUBE_R 0.22f
#define GROOVE_HALF 0.06f  // half height of the groove
#define GROOVE_DEPTH 0.16f
#define RECESS_R 0.46f     // the round recess on top
#define RECESS_DEPTH 0.20f
#define ATLAS_PAD 0.02f

typedef struct CubeFace {
    int n, s;       // normal axis and sign
    int u, us;      // u axis and its direction
    int v, vs;
    int cx, cy;     // atlas cell
} CubeFace;
static const CubeFace FACES[6] = {
    { 0, 1, 1, 1, 2, 1, 0, 1 },   // +X: u +Y, v +Z
    { 1, 1, 0, -1, 2, 1, 1, 1 },  // +Y: u -X, v +Z
    { 0, -1, 1, -1, 2, 1, 2, 1 }, // -X: u -Y, v +Z
    { 1, -1, 0, 1, 2, 1, 0, 0 },  // -Y: u +X, v +Z (the face toward the camera)
    { 2, 1, 0, 1, 1, 1, 1, 0 },   // +Z: u +X, v +Y
    { 2, -1, 0, 1, 1, -1, 2, 0 }, // -Z: u +X, v -Y
};

static vec3 cube_point(int i, int j, int k) {
    float c[3] = { i * 2.0f / CUBE_N - 1.0f, j * 2.0f / CUBE_N - 1.0f, k * 2.0f / CUBE_N - 1.0f }, q[3], d[3];
    const float in = 1.0f - CUBE_R;
    for (int a = 0; a < 3; a++) {
        q[a] = c[a] < -in ? -in : c[a] > in ? in : c[a];
        d[a] = c[a] - q[a];
    }
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    vec3 p = v3(c[0], c[1], c[2]);
    if (l > 1e-6f) p = v3(q[0] + d[0] / l * CUBE_R, q[1] + d[1] / l * CUBE_R, q[2] + d[2] / l * CUBE_R);
    // the groove: the sides pushed in around z = 0, with soft lips
    float az = fabsf(p.z);
    if (az < GROOVE_HALF) {
        float t = sat((GROOVE_HALF - az) / (GROOVE_HALF * 0.30f));
        t = t * t * (3.0f - 2.0f * t);
        float hx = p.x, hy = p.y, hl = sqrtf(hx * hx + hy * hy);
        // the outward horizontal direction of the rounded square at that point
        float ox = hx - (hx < -in ? -in : hx > in ? in : hx), oy = hy - (hy < -in ? -in : hy > in ? in : hy);
        float ol = sqrtf(ox * ox + oy * oy);
        if (ol > 1e-6f && hl > 1e-6f) {
            p.x -= ox / ol * GROOVE_DEPTH * t;
            p.y -= oy / ol * GROOVE_DEPTH * t;
        }
    }
    // the round recess in the top face (a cavity seen from above: dirt, dust and rust gather there)
    if (p.z > 1.0f - CUBE_R * 0.5f) {
        float rr = sqrtf(p.x * p.x + p.y * p.y);
        float t = sat((RECESS_R - rr) / (RECESS_R * 0.10f));
        p.z -= RECESS_DEPTH * t * t * (3.0f - 2.0f * t);
    }
    return p;
}

static void build_cube(Mesh* m) {
    const int L = CUBE_N + 1;
    int32_t* ids = malloc(sizeof(int32_t) * (size_t)L * L * L);
    if (!ids) return;
    memset(ids, 0xff, sizeof(int32_t) * (size_t)L * L * L);
    for (int f = 0; f < 6; f++) {
        const CubeFace* F = &FACES[f];
        for (int b = 0; b < CUBE_N; b++)
            for (int a = 0; a < CUBE_N; a++) {
                uint32_t vi[4];
                float uv[4][2];
                static const int ca[4] = { 0, 1, 1, 0 }, cb[4] = { 0, 0, 1, 1 };
                for (int c = 0; c < 4; c++) {
                    int pa = a + ca[c], pb = b + cb[c], l[3];
                    l[F->n] = F->s > 0 ? CUBE_N : 0;
                    l[F->u] = F->us > 0 ? pa : CUBE_N - pa;
                    l[F->v] = F->vs > 0 ? pb : CUBE_N - pb;
                    int32_t* id = &ids[((size_t)l[0] * L + l[1]) * L + l[2]];
                    if (*id < 0) *id = (int32_t)mesh_add_vert(m, cube_point(l[0], l[1], l[2]));
                    vi[c] = (uint32_t)*id;
                    uv[c][0] = (F->cx + ATLAS_PAD + (1.0f - 2.0f * ATLAS_PAD) * pa / CUBE_N) / 3.0f;
                    uv[c][1] = (F->cy + ATLAS_PAD + (1.0f - 2.0f * ATLAS_PAD) * pb / CUBE_N) / 2.0f;
                }
                mesh_add_face_uv(m, vi, (const float(*)[2])uv, 4);
            }
    }
    free(ids);
    mesh_rebuild(m);
    mesh_set_smooth(m, true);
}

static int add_shape(Scene* s, TexThumbShape shape) {
    if (shape == TEXTHUMB_SPHERE) {
        int o = scene_add_uv_sphere(s, 96, 48, 1.0f, v3(0, 0, 0));
        if (o >= 0 && s->objects[o].mesh >= 0) mesh_set_smooth(&s->meshes[s->objects[o].mesh], true);
        return o;
    }
    if (!scene_reserve_objects(s, s->object_count + 1)) return -1;
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return -1;
    build_cube(&s->meshes[mi]);
    s->meshes[mi].refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "PreviewCube", v3(0, 0, 0));
    o->mesh = mi;
    return s->object_count - 1;
}

// The cube's mesh maps, baked once (curvature, AO, position, object normal, thickness) and shared by every preview
static TexMaps* g_cube_maps;

static bool cube_maps(char* err, size_t err_cap) {
    if (g_cube_maps) return true;
    Scene s;
    scene_init_empty(&s);
    int o = add_shape(&s, TEXTHUMB_CUBE);
    bool ok = false;
    TexMaps* m = calloc(1, sizeof *m);
    if (o >= 0 && m && (m->tiles = calloc(1, sizeof *m->tiles)) != NULL) {
        scene_evaluate(&s, 0);
        meshmaps_settings_default(&m->settings);
        m->settings.width = m->settings.height = 512;
        m->settings.map_mask = (1u << MESHMAP_AO) | (1u << MESHMAP_CURVATURE) | (1u << MESHMAP_POSITION) |
                               (1u << MESHMAP_WORLD_NORMAL) | (1u << MESHMAP_THICKNESS) | (1u << MESHMAP_OPACITY);
        m->settings.ao_rays = 24;
        m->settings.cpu_rays = true;
        m->settings.curvature_scale = 0.08f; // the edges' radius is a fifth of the size: a clear wear line
        m->refs = 1;
        m->tile_count = 1;
        m->serial = 1;
        ok = meshmaps_bake(&s, o, &m->settings, &m->tiles[0], 0, err, err_cap);
    }
    if (ok) g_cube_maps = m;
    else if (m) {
        if (m->tiles) meshmaps_free(&m->tiles[0]);
        free(m->tiles);
        free(m);
    }
    scene_clear(&s);
    return ok;
}

void texthumb_shutdown(void) {
    if (!g_cube_maps) return;
    meshmaps_free(&g_cube_maps->tiles[0]);
    free(g_cube_maps->tiles);
    free(g_cube_maps);
    g_cube_maps = NULL;
}

TexThumbShape texthumb_shape_for(int tex_asset_type) {
    return tex_asset_type == TAT_SMART_MATERIAL || tex_asset_type == TAT_SMART_MASK ? TEXTHUMB_CUBE : TEXTHUMB_SPHERE;
}

static uint32_t g_uid = 0x58000000u;

bool texthumb_begin(TexThumb* th, TexThumbShape shape, int res, char* err, size_t err_cap) {
    memset(th, 0, sizeof *th);
    th->shape = shape;
    if (shape == TEXTHUMB_CUBE && !cube_maps(err, err_cap)) return false;
    Scene* s = &th->scene;
    scene_init_empty(s);
    th->object = add_shape(s, shape);
    if (th->object < 0) {
        snprintf(err, err_cap, "%s", TR("Sem memória"));
        return false;
    }
    s->active = th->object;
    scene_evaluate(s, 0);
    TexPaintData* d = texpaint_data(s);
    if (!d) return false;
    d->next_uid = g_uid; // each preview's uids apart (the image keys of the projects never meet)
    g_uid += 4096;
    th->project = texproject_create(s, th->object, "full", res, false);
    if (!th->project || th->project->set_count < 1) {
        snprintf(err, err_cap, "%s", TR("Sem memória"));
        return false;
    }
    th->set = &th->project->sets[0];
    if (shape == TEXTHUMB_CUBE) th->set->maps = g_cube_maps; // shared: unset before the scene is freed
    return true;
}

static bool fill_reads_images(const TexFill* f) {
    for (int c = 0; c < TCH_COUNT; c++)
        if (f->src[c].kind == TSRC_IMAGE) return true;
    return false;
}

bool texthumb_reads_images(const TexThumb* th) {
    const TexSet* t = th->set;
    for (int l = 0; t && l < t->layer_count; l++) {
        const TexLayer* L = &t->layers[l];
        for (int e = 0; e < L->content_count; e++)
            if (fill_reads_images(&L->content[e].fill)) return true;
        for (int e = 0; e < L->mask_count; e++)
            if (fill_reads_images(&L->mask[e].fill)) return true;
    }
    return false;
}

void texthumb_end(TexThumb* th) {
    for (int c = 0; c < TCH_COUNT; c++) teximage_free(&th->ch[c]);
    teximage_free(&th->cavity);
    if (th->set) th->set->maps = th->shape == TEXTHUMB_CUBE ? NULL : th->set->maps;
    scene_clear(&th->scene);
    memset(th, 0, sizeof *th);
}

// --- The composite ---------------------------------------------------------------------------------------------------

static bool plane_constant(const TexPlane* p) {
    for (int i = 0; i < p->bw * p->bh * p->tiles; i++)
        if (p->blocks[i]) return false;
    return true;
}

// Box blur of a 1-channel image with wrapping edges (sums along rows, then columns).
static void blur_wrap(const float* in, float* out, float* tmp, int w, int h, int r) {
    float n = (float)(2 * r + 1);
    for (int y = 0; y < h; y++) {
        const float* row = in + (size_t)y * w;
        float acc = 0;
        for (int k = -r; k <= r; k++) acc += row[((k % w) + w) % w];
        for (int x = 0; x < w; x++) {
            tmp[(size_t)y * w + x] = acc / n;
            acc += row[(x + r + 1) % w] - row[((x - r) % w + w) % w];
        }
    }
    for (int x = 0; x < w; x++) {
        float acc = 0;
        for (int k = -r; k <= r; k++) acc += tmp[(size_t)(((k % h) + h) % h) * w + x];
        for (int y = 0; y < h; y++) {
            out[(size_t)y * w + x] = acc / n;
            acc += tmp[(size_t)((y + r + 1) % h) * w + x] - tmp[(size_t)(((y - r) % h + h) % h) * w + x];
        }
    }
}

// Whether any layer gives channel c something else than its default (a source, a paint, a filter): the others stay
// constant and are not composited (most of the "full" template's channels for most assets).
static bool channel_used(const TexSet* t, int c) {
    const float* def = texchannel_def(c)->def;
    for (int l = 0; l < t->layer_count; l++) {
        const TexLayer* L = &t->layers[l];
        if (!(L->ch_on & (1u << c))) continue;
        for (int e = 0; e < L->content_count; e++) {
            const TexEffect* E = &L->content[e];
            if (!E->on) continue;
            if (E->type == TFX_PAINT && E->paint[c]) return true;
            if ((E->type == TFX_FILTER || E->type == TFX_LEVELS) && (!E->ch_mask || (E->ch_mask >> c) & 1u)) return true;
            if (E->type != TFX_FILL) continue;
            const TexSource* s = &E->fill.src[c];
            if (s->kind == TSRC_IMAGE || s->kind == TSRC_PROCEDURAL) return true;
            if (s->kind == TSRC_UNIFORM && (fabsf(s->value[0] - def[0]) > 1e-4f || fabsf(s->value[1] - def[1]) > 1e-4f ||
                                            fabsf(s->value[2] - def[2]) > 1e-4f))
                return true;
        }
    }
    return false;
}

static void dump_image(const TexImage* im, const char* name, bool encode) {
    const char* dir = getenv("TLENDER_THUMB_DUMP");
    if (!dir || !im->data) return;
    uint8_t* px = malloc((size_t)im->width * im->height * 4);
    for (int i = 0; px && i < im->width * im->height; i++)
        for (int c = 0; c < 4; c++) {
            float v = im->data[(size_t)i * im->channels + (c < im->channels ? c : 0)];
            px[(size_t)i * 4 + c] = c == 3 ? 255 : (uint8_t)(sat(encode ? linear_to_srgb(v) : v) * 255.0f);
        }
    char path[1200];
    snprintf(path, sizeof path, "%s/%s.png", dir, name);
    if (px) png_write_rgba(path, px, im->width, im->height);
    free(px);
}

bool texthumb_composite(TexThumb* th) {
    if (th->composited) return true;
    double t0 = tl_time_seconds();
    TexSet* t = th->set;
    if (!t) return false;
    for (int c = 0; c < TCH_COUNT; c++) {
        const TexChannelDef* d = texchannel_def(c);
        for (int k = 0; k < 3; k++) th->chc[c][k] = d->def[k];
        if (c >= TCH_USER0 || !t->ch[c].on || (c != TCH_NORMAL && !channel_used(t, c))) continue;
        double tc0 = tl_time_seconds();
        const TexPlane* p = c == TCH_NORMAL ? texcomp_normal_final(&th->scene, th->project, t) : texcomp_channel(&th->scene, th->project, t, c);
        if (getenv("TLENDER_THUMB_VERBOSE")) printf("      canal %s: %.0f ms\n", texchannel_def(c)->id, (tl_time_seconds() - tc0) * 1000);
        if (!p) continue;
        bool srgb = d->kind == TCK_COLOR && t->ch[c].format == TCF_SRGB8;
        int nc = d->kind == TCK_GRAY ? 1 : 3;
        if (plane_constant(p)) {
            for (int k = 0; k < 3; k++) th->chc[c][k] = srgb ? srgb_to_linear(p->def[k]) : p->def[k];
            continue;
        }
        float* dense = malloc(sizeof(float) * 4 * (size_t)p->width * p->height);
        if (!dense || !texplane_read_dense(p, 0, dense) || !teximage_alloc(&th->ch[c], p->width, p->height, nc)) {
            free(dense);
            teximage_free(&th->ch[c]);
            continue;
        }
        size_t n = (size_t)p->width * p->height;
        for (size_t i = 0; i < n; i++)
            for (int k = 0; k < nc; k++) {
                float v = dense[i * 4 + k];
                th->ch[c].data[i * nc + k] = srgb ? srgb_to_linear(v) : v;
            }
        free(dense);
    }
    // cavity: how far the height sits below its surroundings, at two radii (crevices, mortar, scratches darken)
    const TexImage* h = &th->ch[TCH_HEIGHT];
    if (h->data) {
        int w = h->width, hh = h->height;
        size_t n = (size_t)w * hh;
        float* b1 = malloc(sizeof(float) * n), *b2 = malloc(sizeof(float) * n), *tmp = malloc(sizeof(float) * n);
        double sum = 0;
        for (size_t i = 0; i < n; i++) sum += h->data[i];
        th->h_mean = (float)(sum / (double)n);
        if (b1 && b2 && tmp && teximage_alloc(&th->cavity, w, hh, 1)) {
            blur_wrap(h->data, b1, tmp, w, hh, w / 256 > 1 ? w / 256 : 1);
            blur_wrap(h->data, b2, tmp, w, hh, w / 48 > 2 ? w / 48 : 2);
            float k = 40.0f * (t->height_strength > 0.05f ? t->height_strength : 0.05f);
            for (size_t i = 0; i < n; i++) {
                float d1 = b1[i] - h->data[i], d2 = b2[i] - h->data[i];
                float occ = 1.0f - k * (0.6f * (d1 > 0 ? d1 : 0) + 0.4f * (d2 > 0 ? d2 : 0));
                th->cavity.data[i] = occ < 0.25f ? 0.25f : occ;
            }
        }
        free(b1);
        free(b2);
        free(tmp);
    }
    if (getenv("TLENDER_THUMB_DUMP")) { // the channels and the shape's maps as images (debugging the composite)
        static int serial;
        int sn = serial++;
        static const int show[5] = { TCH_BASE_COLOR, TCH_ROUGHNESS, TCH_METALLIC, TCH_HEIGHT, TCH_NORMAL };
        char name[64];
        for (int k = 0; k < 5; k++) {
            snprintf(name, sizeof name, "thumb%03d_%s", sn, texchannel_def(show[k])->id);
            dump_image(&th->ch[show[k]], name, show[k] != TCH_NORMAL);
        }
        snprintf(name, sizeof name, "thumb%03d_cavity", sn);
        dump_image(&th->cavity, name, false);
        if (th->shape == TEXTHUMB_CUBE && g_cube_maps) {
            dump_image(&g_cube_maps->tiles[0].map[MESHMAP_AO], "cube_ao", false);
            dump_image(&g_cube_maps->tiles[0].map[MESHMAP_CURVATURE], "cube_curvature", false);
        }
    }
    th->composited = true;
    th->composite_ms = (tl_time_seconds() - t0) * 1000.0;
    return true;
}

// --- The studio ------------------------------------------------------------------------------------------------------
// In the camera's frame (x right, y away from the camera, z up): a tall key softbox upper left in front, a strip rim
// light behind on the right, a big soft fill on the left, a top light, over a dark gray gradient with a darker floor.

#define V3C(x, y, z) { x, y, z }
static const StudioHdri STUDIO[2] = {
    { "studio", V3C(0.24f, 0.25f, 0.27f), V3C(0.36f, 0.36f, 0.37f), V3C(0.15f, 0.145f, 0.14f), 8,
      { V3C(-0.62f, -0.56f, 0.55f), V3C(-0.60f, -0.58f, 0.63f), V3C(-0.58f, -0.60f, 0.71f), // key: a tall softbox
        V3C(0.86f, 0.42f, 0.12f), V3C(0.84f, 0.42f, 0.30f), V3C(0.80f, 0.42f, 0.48f),       // rim: a strip behind right
        V3C(-0.90f, 0.40f, 0.10f),                                                          // fill
        V3C(0.10f, 0.25f, 0.96f) },                                                         // top
      { V3C(1.55f, 1.50f, 1.42f), V3C(1.60f, 1.55f, 1.47f), V3C(1.55f, 1.50f, 1.42f),
        V3C(0.95f, 1.00f, 1.08f), V3C(0.95f, 1.00f, 1.08f), V3C(0.95f, 1.00f, 1.08f),
        V3C(0.55f, 0.60f, 0.70f),
        V3C(0.65f, 0.65f, 0.65f) },
      { 260, 260, 260, 900, 900, 900, 9, 22 } },
    { "studio-2", V3C(0, 0, 0), V3C(0, 0, 0), V3C(0, 0, 0), 4,
      { V3C(0.0f, -1.0f, -0.25f), V3C(-0.25f, 0.95f, 0.15f), V3C(0.75f, -0.35f, -0.55f), V3C(-0.6f, 0.2f, -0.75f) },
      { V3C(0.30f, 0.29f, 0.27f), V3C(0.10f, 0.11f, 0.13f), V3C(0.22f, 0.22f, 0.23f), V3C(0.12f, 0.12f, 0.13f) },
      { 6, 40, 14, 10 } }, // bounce cards in front and on the floor (a lower half that is not flat), a window behind
};
#undef V3C

static void env_spec(vec3 d, float blur, float out[3]) {
    float b[3];
    studio_hdri_eval(&STUDIO[0], d, blur, out);
    studio_hdri_eval(&STUDIO[1], d, blur, b);
    for (int k = 0; k < 3; k++) out[k] += b[k];
}

static void env_irr(vec3 n, float out[3]) {
    float b[3];
    studio_hdri_irradiance(&STUDIO[0], n, out);
    studio_hdri_irradiance(&STUDIO[1], n, b);
    for (int k = 0; k < 3; k++) out[k] += b[k];
}

// Karis' analytic fit of the split-sum's scale and bias (UE4 mobile).
static void env_brdf(float rough, float nv, float* a, float* b) {
    float r0 = rough * -1.0f + 1.0f, r1 = rough * -0.0275f + 0.0425f, r2 = rough * -0.572f + 1.04f, r3 = rough * 0.022f - 0.04f;
    float a004 = fminf(r0 * r0, exp2f(-9.28f * nv)) * r0 + r1;
    *a = a004 * -1.04f + r2;
    *b = a004 * 1.04f + r3;
}

static float tone(float x) { // ACES (Narkowicz) with a touch more contrast in the mids
    x = x < 0.0f ? 0.0f : x;
    float t = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
    return linear_to_srgb(t);
}

// --- The rasterizer --------------------------------------------------------------------------------------------------

typedef struct Cam {
    vec3 eye, r, u, f; // f into the scene
    float tan_half, cx, cy;
} Cam;

static void cam_project(const Cam* c, vec3 p, float* x, float* y, float* w) {
    vec3 d = v3_sub(p, c->eye);
    *w = v3_dot(d, c->f);
    *x = v3_dot(d, c->r) / (*w * c->tan_half) - c->cx;
    *y = v3_dot(d, c->u) / (*w * c->tan_half) - c->cy;
}

static Cam make_cam(const Mesh* m, TexThumbShape shape) {
    Cam c;
    float az = shape == TEXTHUMB_CUBE ? 0.62f : 0.0f, el = shape == TEXTHUMB_CUBE ? 0.46f : 0.20f, dist = 7.0f;
    vec3 dir = v3(sinf(az) * cosf(el), -cosf(az) * cosf(el), sinf(el)); // from the target toward the eye
    c.eye = v3_scale(dir, dist);
    c.f = v3_scale(dir, -1.0f);
    c.r = v3_norm(v3_cross(c.f, v3(0, 0, 1)));
    c.u = v3_cross(c.r, c.f);
    c.tan_half = 1.0f;
    c.cx = c.cy = 0.0f;
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (uint32_t i = 0; i < m->rvert_count; i++) {
        float x, y, w;
        cam_project(&c, v3(m->rverts[i].pos[0], m->rverts[i].pos[1], m->rverts[i].pos[2]), &x, &y, &w);
        x0 = fminf(x0, x), x1 = fmaxf(x1, x), y0 = fminf(y0, y), y1 = fmaxf(y1, y);
    }
    float ext = fmaxf(x1 - x0, y1 - y0) * 0.5f / (shape == TEXTHUMB_CUBE ? 0.90f : 0.93f);
    c.tan_half = ext;
    c.cx = (x0 + x1) * 0.5f / ext;
    c.cy = (y0 + y1) * 0.5f / ext;
    return c;
}

typedef struct Tri {
    vec3 p[3], n[3];
    float uv[3][2];
    vec3 dpdu, dpdv; // the UV derivatives (the tangent frame, as svm_normal_map)
    float sign;      // the bitangent's handedness
} Tri;

typedef struct Raster {
    const TexThumb* th;
    const Tri* tris;
    const int32_t* id; // per pixel, -1 empty
    const float* bary; // per pixel: b1, b2 (perspective correct)
    int R;
    Cam cam;
    float* out;        // R * R * 3 display values
} Raster;

static void fetch(const TexImage* im, const float* cst, float u, float v, float out[3]) {
    if (!im->data) {
        out[0] = cst[0], out[1] = cst[1], out[2] = cst[2];
        return;
    }
    int w = im->width, h = im->height, nc = im->channels;
    float x = u * w - 0.5f, y = v * h - 0.5f;
    float fx = floorf(x), fy = floorf(y), tx = x - fx, ty = y - fy;
    int x0 = ((int)fx % w + w) % w, y0 = ((int)fy % h + h) % h, x1 = (x0 + 1) % w, y1 = (y0 + 1) % h;
    const float* a = im->data + ((size_t)y0 * w + x0) * nc, *b = im->data + ((size_t)y0 * w + x1) * nc;
    const float* c = im->data + ((size_t)y1 * w + x0) * nc, *d = im->data + ((size_t)y1 * w + x1) * nc;
    for (int k = 0; k < 3; k++) {
        int kk = k < nc ? k : 0;
        out[k] = mixf(mixf(a[kk], b[kk], tx), mixf(c[kk], d[kk], tx), ty);
    }
}

static float fetch1(const TexImage* im, float cst, float u, float v) {
    float c3[3] = { cst, cst, cst }, o[3];
    fetch(im, c3, u, v, o);
    return o[0];
}

static void background(float x, float y, float out[3]) { // display values: a soft vignette on dark gray
    float r2 = x * x + y * y;
    float g = mixf(0.205f, 0.125f, sat(r2 * 0.55f)) - 0.02f * y;
    out[0] = out[1] = out[2] = g;
}

static void shade_row(void* arg, int py) {
    const Raster* r = arg;
    const TexThumb* th = r->th;
    const TexSet* t = th->set;
    const float hs = t->height_strength;
    const TexImage* map_ao = th->shape == TEXTHUMB_CUBE && g_cube_maps ? &g_cube_maps->tiles[0].map[MESHMAP_AO] : NULL;
    for (int px = 0; px < r->R; px++) {
        float* o = r->out + ((size_t)py * r->R + px) * 3;
        float nx = (px + 0.5f) / r->R * 2.0f - 1.0f, ny = 1.0f - (py + 0.5f) / r->R * 2.0f;
        int32_t ti = r->id[(size_t)py * r->R + px];
        if (ti < 0) {
            background(nx, ny, o);
            continue;
        }
        const Tri* T = &r->tris[ti];
        float b1 = r->bary[((size_t)py * r->R + px) * 2], b2 = r->bary[((size_t)py * r->R + px) * 2 + 1], b0 = 1.0f - b1 - b2;
        vec3 P = v3_add(v3_add(v3_scale(T->p[0], b0), v3_scale(T->p[1], b1)), v3_scale(T->p[2], b2));
        vec3 Ns = v3_norm(v3_add(v3_add(v3_scale(T->n[0], b0), v3_scale(T->n[1], b1)), v3_scale(T->n[2], b2)));
        float u = T->uv[0][0] * b0 + T->uv[1][0] * b1 + T->uv[2][0] * b2;
        float v = T->uv[0][1] * b0 + T->uv[1][1] * b1 + T->uv[2][1] * b2;
        vec3 V = v3_norm(v3_sub(r->cam.eye, P));
        if (v3_dot(V, Ns) < 0.0f) Ns = v3_scale(Ns, -1.0f);
        vec3 Tg = v3_sub(T->dpdu, v3_scale(Ns, v3_dot(Ns, T->dpdu)));
        float tl = v3_len(Tg);
        Tg = tl > 1e-8f ? v3_scale(Tg, 1.0f / tl) : v3_norm(v3_cross(Ns, v3(0, 0, 1)));
        vec3 Bg = v3_scale(v3_cross(Ns, Tg), T->sign);
        // parallax: the height seen along the view, a few refinement steps (the sphere's limb fades it out)
        if (th->ch[TCH_HEIGHT].data && hs > 0.0f) {
            float vx = v3_dot(V, Tg), vy = v3_dot(V, Bg), vz = v3_dot(V, Ns);
            float lu = v3_len(T->dpdu), lv = v3_len(T->dpdv), luv = 0.5f * (lu + lv);
            float k = 0.02f * hs * luv / fmaxf(vz, 0.35f) * sat(vz * 3.0f);
            float u0 = u, v0 = v, h0 = th->h_mean;
            for (int it = 0; it < 4; it++) {
                float hh = fetch1(&th->ch[TCH_HEIGHT], 0.5f, u, v) - h0;
                u = u0 + vx * k * hh / (lu > 1e-8f ? lu : 1.0f);
                v = v0 + vy * k * hh / (lv > 1e-8f ? lv : 1.0f);
            }
        }
        float base[3], nrm[3], metal3[3], rough3[3], emis[3], aov[3];
        fetch(&th->ch[TCH_BASE_COLOR], th->chc[TCH_BASE_COLOR], u, v, base);
        fetch(&th->ch[TCH_NORMAL], th->chc[TCH_NORMAL], u, v, nrm);
        fetch(&th->ch[TCH_METALLIC], th->chc[TCH_METALLIC], u, v, metal3);
        fetch(&th->ch[TCH_ROUGHNESS], th->chc[TCH_ROUGHNESS], u, v, rough3);
        fetch(&th->ch[TCH_EMISSIVE], th->chc[TCH_EMISSIVE], u, v, emis);
        fetch(&th->ch[TCH_AO], th->chc[TCH_AO], u, v, aov);
        float metal = sat(metal3[0]), rough = fmaxf(sat(rough3[0]), 0.03f);
        float spec_lvl = fetch1(&th->ch[TCH_SPECULAR], th->chc[TCH_SPECULAR][0], u, v);
        float coat = sat(fetch1(&th->ch[TCH_COAT], th->chc[TCH_COAT][0], u, v));
        float coat_r = fmaxf(sat(fetch1(&th->ch[TCH_COAT_ROUGHNESS], th->chc[TCH_COAT_ROUGHNESS][0], u, v)), 0.03f);
        float sheen = sat(fetch1(&th->ch[TCH_SHEEN], th->chc[TCH_SHEEN][0], u, v));
        float sss = sat(fetch1(&th->ch[TCH_SCATTERING], th->chc[TCH_SCATTERING][0], u, v));
        float trans = sat(fetch1(&th->ch[TCH_TRANSMISSION], th->chc[TCH_TRANSMISSION][0], u, v));
        float opacity = sat(fetch1(&th->ch[TCH_OPACITY], th->chc[TCH_OPACITY][0], u, v));
        float sheen_c[3];
        fetch(&th->ch[TCH_SHEEN_COLOR], th->chc[TCH_SHEEN_COLOR], u, v, sheen_c);
        // the normal: the tangent-space map (OpenGL) in the frame
        vec3 tn = v3(nrm[0] * 2.0f - 1.0f, nrm[1] * 2.0f - 1.0f, nrm[2] * 2.0f - 1.0f);
        vec3 N = v3_norm(v3_add(v3_add(v3_scale(Tg, tn.x), v3_scale(Bg, tn.y)), v3_scale(Ns, fmaxf(tn.z, 0.05f))));
        float nv = v3_dot(N, V);
        if (nv < 0.02f) { // a normal facing away (bumps at the limb): bent back toward the viewer
            N = v3_norm(v3_add(N, v3_scale(V, 0.02f - nv)));
            nv = 0.02f;
        }
        // occlusion: the AO channel, the shape's baked AO, the cavity of the height
        float occ = sat(aov[0]);
        if (map_ao && map_ao->data) occ *= fetch1(map_ao, 1.0f, u, v);
        if (th->cavity.data) occ *= fetch1(&th->cavity, 1.0f, u, v);
        float spec_occ = sat(powf(nv + occ, exp2f(-16.0f * rough - 1.0f)) - 1.0f + occ);
        // into the studio's frame (x right, y away from the camera, z up)
        vec3 Nc = v3(v3_dot(N, r->cam.r), v3_dot(N, r->cam.f), v3_dot(N, r->cam.u));
        vec3 Rw = v3_sub(v3_scale(N, 2.0f * nv), V);
        if (v3_dot(Rw, Ns) < 0.0f) Rw = v3_norm(v3_sub(Rw, v3_scale(Ns, 1.05f * v3_dot(Rw, Ns)))); // horizon
        vec3 Rc = v3(v3_dot(Rw, r->cam.r), v3_dot(Rw, r->cam.f), v3_dot(Rw, r->cam.u));
        float irr[3], env[3], ea, eb;
        env_irr(Nc, irr);
        env_spec(Rc, rough * rough, env);
        env_brdf(rough, nv, &ea, &eb);
        float f0d = 0.08f * spec_lvl, col[3];
        float coat_f = 0.04f + 0.96f * powf(1.0f - nv, 5.0f);
        float cenv[3] = { 0, 0, 0 }, ca = 0, cb = 0;
        if (coat > 0.001f) {
            vec3 Rcw = v3_sub(v3_scale(Ns, 2.0f * v3_dot(Ns, V)), V);
            vec3 Rcc = v3(v3_dot(Rcw, r->cam.r), v3_dot(Rcw, r->cam.f), v3_dot(Rcw, r->cam.u));
            env_spec(Rcc, coat_r * coat_r, cenv);
            env_brdf(coat_r, fmaxf(v3_dot(Ns, V), 0.02f), &ca, &cb);
        }
        float tr[3] = { 0, 0, 0 };
        if (trans > 0.001f) { // a glassy look: the studio seen through, bent and tinted
            vec3 Tw = v3_norm(v3_sub(v3_scale(N, -0.6f), V));
            env_spec(v3(v3_dot(Tw, r->cam.r), v3_dot(Tw, r->cam.f), v3_dot(Tw, r->cam.u)), rough * rough + 0.05f, tr);
        }
        for (int k = 0; k < 3; k++) {
            float f0 = mixf(f0d, base[k], metal);
            float spec = env[k] * (f0 * ea + eb) * spec_occ;
            float e_spec = f0 * ea + eb;
            float diff_alb = base[k] * (1.0f - metal);
            float wrap = sss > 0.0f ? mixf(1.0f, 1.15f, sss) : 1.0f;
            float diff = irr[k] * diff_alb * (1.0f - e_spec) * occ * wrap;
            if (sss > 0.0f) diff += sss * 0.18f * base[k] * irr[k] * (1.0f - nv); // light leaking at the rim
            float sh = sheen * sheen_c[k] * irr[k] * (0.15f + 0.85f * powf(1.0f - nv, 3.0f)) * occ;
            float c = diff + spec + sh;
            if (trans > 0.0f) c = mixf(c, tr[k] * base[k] * (1.0f - e_spec) + spec, trans * (1.0f - metal));
            if (coat > 0.001f) c = c * (1.0f - coat * coat_f) + cenv[k] * (0.04f * ca + cb) * coat * spec_occ;
            c += emis[k] * 1.6f;
            col[k] = c;
        }
        float bg[3];
        background(nx, ny, bg);
        for (int k = 0; k < 3; k++) o[k] = mixf(bg[k], tone(col[k] * 1.15f), opacity);
    }
}

static int clampi(int x, int a, int b) { return x < a ? a : x > b ? b : x; }

bool texthumb_render(TexThumb* th, int size, uint8_t* rgba) {
    if (!texthumb_composite(th)) return false;
    double t0 = tl_time_seconds();
    const Object* ob = &th->scene.objects[th->object];
    const Mesh* m = ob->mesh >= 0 ? &th->scene.meshes[ob->mesh] : NULL;
    if (!m || !m->uv || !m->rindex_count) return false;
    const int SS = 2, R = size * SS;
    int ntri = (int)(m->rindex_count / 3);
    Tri* tris = malloc(sizeof(Tri) * (size_t)ntri);
    int32_t* id = malloc(sizeof(int32_t) * (size_t)R * R);
    float* bary = malloc(sizeof(float) * 2 * (size_t)R * R);
    float* depth = malloc(sizeof(float) * (size_t)R * R);
    float* out = malloc(sizeof(float) * 3 * (size_t)R * R);
    bool ok = tris && id && bary && depth && out;
    Cam cam = make_cam(m, th->shape);
    if (ok) {
        for (int i = 0; i < R * R; i++) {
            id[i] = -1;
            depth[i] = 0.0f; // 1/w: nearer is larger
        }
        for (int ti = 0; ti < ntri; ti++) {
            Tri* T = &tris[ti];
            float sx[3], sy[3], iw[3];
            bool behind = false;
            for (int c = 0; c < 3; c++) {
                uint32_t li = m->rindices[ti * 3 + c];
                const MeshVertex* mv = &m->rverts[li];
                T->p[c] = v3(mv->pos[0], mv->pos[1], mv->pos[2]);
                T->n[c] = v3(mv->nrm[0], mv->nrm[1], mv->nrm[2]);
                T->uv[c][0] = m->uv[li][0];
                T->uv[c][1] = m->uv[li][1];
                float x, y, w;
                cam_project(&cam, T->p[c], &x, &y, &w);
                if (w <= 1e-4f) behind = true;
                sx[c] = (x + 1.0f) * 0.5f * R;
                sy[c] = (1.0f - y) * 0.5f * R;
                iw[c] = 1.0f / w;
            }
            vec3 e1 = v3_sub(T->p[1], T->p[0]), e2 = v3_sub(T->p[2], T->p[0]);
            float du1 = T->uv[1][0] - T->uv[0][0], dv1 = T->uv[1][1] - T->uv[0][1];
            float du2 = T->uv[2][0] - T->uv[0][0], dv2 = T->uv[2][1] - T->uv[0][1];
            float det = du1 * dv2 - du2 * dv1, inv = fabsf(det) > 1e-12f ? 1.0f / det : 0.0f;
            T->dpdu = v3_scale(v3_sub(v3_scale(e1, dv2), v3_scale(e2, dv1)), inv);
            T->dpdv = v3_scale(v3_sub(v3_scale(e2, du1), v3_scale(e1, du2)), inv);
            vec3 fn = v3_cross(e1, e2);
            T->sign = v3_dot(v3_cross(fn, T->dpdu), T->dpdv) < 0.0f ? -1.0f : 1.0f;
            if (behind) continue;
            float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
            if (area >= 0.0f) continue; // back faces (screen y points down: front faces are clockwise here)
            int xa = clampi((int)floorf(fminf(sx[0], fminf(sx[1], sx[2]))), 0, R - 1);
            int xb = clampi((int)ceilf(fmaxf(sx[0], fmaxf(sx[1], sx[2]))), 0, R - 1);
            int ya = clampi((int)floorf(fminf(sy[0], fminf(sy[1], sy[2]))), 0, R - 1);
            int yb = clampi((int)ceilf(fmaxf(sy[0], fmaxf(sy[1], sy[2]))), 0, R - 1);
            float ia = 1.0f / area;
            for (int y = ya; y <= yb; y++)
                for (int x = xa; x <= xb; x++) {
                    float qx = x + 0.5f, qy = y + 0.5f;
                    float l0 = ((sx[1] - qx) * (sy[2] - qy) - (sx[2] - qx) * (sy[1] - qy)) * ia;
                    float l1 = ((sx[2] - qx) * (sy[0] - qy) - (sx[0] - qx) * (sy[2] - qy)) * ia;
                    float l2 = 1.0f - l0 - l1;
                    if (l0 < -1e-5f || l1 < -1e-5f || l2 < -1e-5f) continue;
                    float z = l0 * iw[0] + l1 * iw[1] + l2 * iw[2];
                    size_t pi = (size_t)y * R + x;
                    if (z <= depth[pi]) continue;
                    depth[pi] = z;
                    id[pi] = ti;
                    bary[pi * 2] = l1 * iw[1] / z;
                    bary[pi * 2 + 1] = l2 * iw[2] / z;
                }
        }
        Raster r = { th, tris, id, bary, R, cam, out };
        tl_parallel_for(R, shade_row, &r);
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++) {
                float acc[3] = { 0, 0, 0 };
                for (int sy = 0; sy < SS; sy++)
                    for (int sx = 0; sx < SS; sx++) {
                        const float* s = out + ((size_t)(y * SS + sy) * R + x * SS + sx) * 3;
                        for (int k = 0; k < 3; k++) acc[k] += s[k];
                    }
                uint8_t* d = rgba + ((size_t)y * size + x) * 4;
                for (int k = 0; k < 3; k++) d[k] = (uint8_t)(sat(acc[k] / (SS * SS)) * 255.0f + 0.5f);
                d[3] = 255;
            }
    }
    free(tris);
    free(id);
    free(bary);
    free(depth);
    free(out);
    th->render_ms = (tl_time_seconds() - t0) * 1000.0;
    if (getenv("TLENDER_THUMB_VERBOSE")) printf("    texthumb: composite %.0f ms, render %.0f ms\n", th->composite_ms, th->render_ms);
    return ok;
}
