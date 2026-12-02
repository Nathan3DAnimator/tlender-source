#include "matpreview.h"
#include "shgroup.h"
#include "render_attr.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "node_preview.h"
#include "nodes.h"
#include "render_tables.h"
#include "matchannel.h"
#include "svm_compile.h"

#include "kernel/kernel_types.h"

// --- The kernel on the CPU (matpreview_shade_cpu): no triangles and no rays, the block's tables and programs ---

struct KernelGlobals {
    const float* f;
    const uint32_t* tex;
    vec3 env; // the uniform environment's radiance
};
static inline float kfetch(const KernelGlobals* kg, int i) { return kg->f[i]; }
static inline kuint ktex_fetch(const KernelGlobals* kg, int i) { return kg->tex ? kg->tex[i] : 0u; }
static inline KTriangle fetch_triangle(const KernelGlobals* kg, int prim) { // the Attribute node only: no triangles
    (void)kg, (void)prim;
    KTriangle t;
    memset(&t, 0, sizeof t);
    return t;
}
static inline float ktime(const KernelGlobals* kg) { (void)kg; return 0.5f; }
static inline void kset_time(const KernelGlobals* kg, float t) { (void)kg, (void)t; }

#include "kernel/kernel_svm.h"

static inline vec3 preview_env_diffuse(const KernelGlobals* kg, vec3 n) { (void)n; return kg->env; }
static inline vec3 preview_env_specular(const KernelGlobals* kg, vec3 r, float rough) { (void)r, (void)rough; return kg->env; }

#include "matpreview_kernel.h"

// --- Building ---

static void kput_int(float* f, int at, int v) { memcpy(&f[at], &v, sizeof v); }
static int kget_int(const float* f, int at) {
    int v;
    memcpy(&v, &f[at], sizeof v);
    return v;
}
static void kput3(float* f, int at, vec3 v) {
    f[at] = v.x;
    f[at + 1] = v.y;
    f[at + 2] = v.z;
}
static void kput_rows(float* f, mat4 m) { // rows of the 3 x 4 affine part of a column-major mat4
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) f[r * 4 + c] = m.m[c * 4 + r];
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

uint64_t matpreview_materials_key(const Scene* s) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &s->material_count, sizeof s->material_count);
    h = fnv(h, &s->object_count, sizeof s->object_count);
    for (int i = 0; i < s->material_count; i++) {
        const NodeTree* t = s->materials[i].tree;
        int o = t ? nodetree_output_node(t) : -1;
        uint64_t k = o >= 0 ? node_preview_hash(t, o, 0, 0) : 0; // the output's subtree, images and their revisions
        h = fnv(h, &k, sizeof k);
    }
    return h;
}

// Four bytes at a time (the key of every object's placement, each frame: byte by byte it was ~1 ms for 10 000 objects)
static uint64_t fnv_words(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        uint32_t w;
        memcpy(&w, b + i, 4);
        h = (h ^ w) * 1099511628211ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

uint64_t matpreview_objects_key(const Scene* s) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        mat4 m = object_matrix(o);
        h = fnv_words(h, m.m, sizeof m.m);
        h = fnv_words(h, o->color, sizeof o->color);
        if (object_has_mesh(o)) {
            const Mesh* me = &s->meshes[o->mesh];
            h = fnv_words(h, &me->bmin, sizeof me->bmin);
            h = fnv_words(h, &me->bmax, sizeof me->bmax);
        }
    }
    return h;
}

void matpreview_write_objects(const Scene* s, float* rec) {
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        float* g = rec + (size_t)i * KOBJ_SIZE;
        memset(g, 0, sizeof(float) * KOBJ_SIZE);
        mat4 model = object_matrix(o), inv;
        if (!mat4_inverse(model, &inv)) inv = mat4_identity();
        kput_rows(g + KOBJ_TFM, model);
        kput_rows(g + KOBJ_ITFM, inv);
        g[KOBJ_COLOR] = o->color[0];
        g[KOBJ_COLOR + 1] = o->color[1];
        g[KOBJ_COLOR + 2] = o->color[2];
        g[KOBJ_RANDOM] = (float)(hash_u32((kuint)i * 2654435761u + 17u) >> 8) * (1.0f / 16777216.0f); // as render.c
        kput_int(g, KOBJ_GRIDS, -1);
        kput_int(g, KOBJ_LIGHT_SET, -1);
        kput_int(g, KOBJ_SHADOW_SET, -1);
        // Generated coordinates: object space mapped from the mesh's bounds to 0..1 (the render's are the evaluated mesh's)
        vec3 bmin = v3(0, 0, 0), ext = v3(1, 1, 1);
        if (object_has_mesh(o)) {
            const Mesh* m = &s->meshes[o->mesh];
            bmin = m->bmin;
            ext = v3_sub(m->bmax, m->bmin);
        }
        float sc[3] = { ext.x > 1e-8f ? 1.0f / ext.x : 1.0f, ext.y > 1e-8f ? 1.0f / ext.y : 1.0f, ext.z > 1e-8f ? 1.0f / ext.z : 1.0f };
        float bm[3] = { bmin.x, bmin.y, bmin.z };
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) g[KOBJ_GENERATED + r * 4 + c] = inv.m[c * 4 + r] * sc[r];
            g[KOBJ_GENERATED + r * 4 + 3] = (inv.m[12 + r] - bm[r]) * sc[r];
        }
    }
}

// The images the programs read, in the order of their kernel records (render.c's image table).
#define MP_MAX_IMAGES 256
typedef struct MpImages {
    const TlImage* img[MP_MAX_IMAGES];
    int kind[MP_MAX_IMAGES];
    int n;
} MpImages;

static int mp_image_id(void* user, const char* path, int kind) {
    MpImages* t = user;
    const TlImage* im = image_cache_get(path);
    bool any_tile = false; // a UDIM image with no readable tile reads magenta, like a missing file
    for (int k = 0; im && k < im->tile_count && !any_tile; k++) any_tile = im->tile[k] && im->tile[k]->texels;
    if (!im || (!im->texels && !any_tile)) return -1;
    for (int i = 0; i < t->n; i++)
        if (t->img[i] == im && t->kind[i] == kind) return i;
    if (t->n == MP_MAX_IMAGES) return -1;
    t->img[t->n] = im;
    t->kind[t->n] = kind;
    return t->n++;
}

// The image paths the materials read, from their trees (image_cache_prefetch decodes them together; the compiler itself
// would load each one as it reaches its node)
typedef struct MpPaths {
    char path[MP_MAX_IMAGES][TL_IMAGE_PATH_LEN];
    const char* list[MP_MAX_IMAGES];
    int n;
} MpPaths;

static void mp_collect_path(MpPaths* t, const char* path) {
    if (!path[0]) return;
    for (int i = 0; i < t->n; i++)
        if (strcmp(t->path[i], path) == 0) return;
    if (t->n < MP_MAX_IMAGES && strlen(path) < sizeof t->path[0]) {
        memcpy(t->path[t->n], path, strlen(path) + 1);
        t->list[t->n] = t->path[t->n];
        t->n++;
    }
}

// The textures of the materials not loaded yet (their Image and Environment Texture nodes), decoded on the thread pool
// before the compiler asks for them one by one (a scene with 71 large textures: the first frame of Material Preview
// took 20 s decoding them in a row).
static void prefetch_images(const Scene* s) {
    MpPaths* t = calloc(1, sizeof *t);
    if (!t) return;
    int groups = shgroup_count(s);
    for (int i = 0; i < s->material_count + groups; i++) { // the materials' trees, then the node groups'
        const NodeTree* tree = i < s->material_count ? s->materials[i].tree : shgroup_at(s, i - s->material_count)->tree;
        for (int k = 0; tree && k < tree->node_count; k++) {
            int type = tree->nodes[k].type;
            if (type == NODE_TEX_IMAGE || type == NODE_TEX_ENVIRONMENT) mp_collect_path(t, tree->nodes[k].image);
        }
    }
    image_cache_prefetch(t->list, t->n);
    free(t);
}

// The attribute names the programs read get the block's ids. Of the reserved "tl_" names only the Geometry node's
// Pointiness is drawn here (rnd_uv_buffer computes it); the simulations' inputs stay missing.
static int mp_attr_id(void* user, const char* name, bool color) {
    MatPreviewBlock* b = user;
    if (strncmp(name, "tl_", 3) == 0 && (color || strcmp(name, RENDER_ATTR_POINTINESS) != 0)) return -1;
    for (int i = 0; i < b->nattr; i++)
        if (b->attr_color[i] == color && strcmp(b->attr_name[i], name) == 0) return i;
    if (b->nattr == MATPREVIEW_ATTRS) return -1;
    snprintf(b->attr_name[b->nattr], sizeof b->attr_name[0], "%s", name);
    b->attr_color[b->nattr] = color;
    return b->nattr++;
}

void matpreview_free(MatPreviewBlock* b) {
    free(b->f);
    free(b->tex);
    free(b->mat_flags);
    free(b->ch_display);
    free(b->ch_scale);
    memset(b, 0, sizeof *b);
}

static bool build_block(const Scene* s, MatPreviewBlock* b, bool texels, int per_mat);

bool matpreview_build(const Scene* s, MatPreviewBlock* b) { return matpreview_build_ex(s, b, true); }

bool matpreview_build_ex(const Scene* s, MatPreviewBlock* b, bool texels) { return build_block(s, b, texels, 1); }

bool matpreview_build_channels(const Scene* s, MatPreviewBlock* b, bool texels) { return build_block(s, b, texels, MCH_COUNT); }

// A constant as a program (the channels' unlinked sockets): the Emission of an RGB node's color.
static void compile_constant(const float v[3], SvmCompiled* out) {
    static NodeTree* tmp; // main thread (the compiler is)
    if (!tmp) {
        tmp = malloc(sizeof *tmp);
        if (!tmp) {
            svm_compile_preview(NULL, -1, -1, out, NULL, NULL);
            return;
        }
        nodetree_init(tmp);
        nodetree_add_node(tmp, NODE_RGB, 0.0f, 0.0f);
    }
    tmp->nodes[0].value[0] = v[0], tmp->nodes[0].value[1] = v[1], tmp->nodes[0].value[2] = v[2];
    tmp->nodes[0].value[3] = 1.0f;
    svm_compile_preview(tmp, 0, 0, out, NULL, NULL);
}

// Compiles the records: per_mat 1, each material's surface (the render's programs); MCH_COUNT, each material's
// channels (matchannel.h: the value of the socket as an Emission), record = material * MCH_COUNT + channel.
static bool build_block(const Scene* s, MatPreviewBlock* b, bool texels, int per_mat) {
    memset(b, 0, sizeof *b);
    int nsmat = s->material_count, nobj = s->object_count, nmat = nsmat * per_mat;
    SvmCompiled* comp = calloc((size_t)(nmat ? nmat : 1), sizeof *comp);
    MpImages* images = calloc(1, sizeof *images);
    b->mat_flags = calloc((size_t)(nmat ? nmat : 1), 1);
    if (per_mat > 1) {
        b->ch_display = calloc((size_t)(nmat ? nmat : 1), 1);
        b->ch_scale = calloc((size_t)(nmat ? nmat : 1), sizeof(float));
    }
    if (!comp || !images || !b->mat_flags || (per_mat > 1 && (!b->ch_display || !b->ch_scale))) {
        free(comp);
        free(images);
        matpreview_free(b);
        return false;
    }
    b->per_mat = per_mat;
    int prog = 0;
    svm_set_attribute_resolver(mp_attr_id, b);
    prefetch_images(s);
    for (int i = 0; i < nmat; i++) {
        if (per_mat == 1) {
            // force_svm off: a plain Principled BSDF uses the packed constants, as the render does
            svm_compile_material_ex(s->materials[i].tree, &comp[i], false, mp_image_id, images);
        } else {
            const NodeTree* t = s->materials[i / per_mat].tree;
            NodeTree* flat = NULL; // the channel is looked for inside the node groups too (a failure: the tree as it is)
            if (t && shgroup_flatten(t, &flat, NULL, 0) && flat) t = flat;
            int ch = i % per_mat;
            MatChannelSource src;
            if (ch == MCH_IMAGE) { // not drawn from here (the image shows through the textured pipelines)
                memset(&src, 0, sizeof src);
                src.node = -1;
                src.scale = 1.0f;
            } else {
                mat_channel_source(t, ch, &src);
            }
            if (src.node >= 0) {
                svm_compile_preview(t, src.node, src.sock, &comp[i], mp_image_id, images);
            } else {
                float v[3] = { src.value[0] * src.scale, src.value[1] * src.scale, src.value[2] * src.scale };
                compile_constant(v, &comp[i]);
                src.scale = 1.0f;
            }
            b->ch_display[i] = (uint8_t)src.display;
            b->ch_scale[i] = src.scale;
            free(flat);
        }
        prog += svm_compiled_size(&comp[i]);
        b->node_groups |= comp[i].node_groups;
    }
    svm_set_attribute_resolver(NULL, NULL);
    int tile_recs = 0;
    size_t ntex = 0;
    for (int i = 0; i < images->n; i++) {
        const TlImage* im = images->img[i];
        if (im->tile_count == 0) ntex += image_kernel_words(im);
        for (int k = 0; k < im->tile_count; k++)
            if (im->tile[k] && im->tile[k]->texels) ntex += image_kernel_words(im->tile[k]), tile_recs++;
    }
    uint32_t mat_off = KFLOATS_FIXED, obj_off = mat_off + (uint32_t)nmat * KMAT_SIZE;
    uint32_t img_off = obj_off + (uint32_t)nobj * KOBJ_SIZE;
    uint32_t prog_off = img_off + (uint32_t)(images->n + tile_recs) * KIMG_SIZE;
    b->nf = prog_off + (uint32_t)prog + 1;
    b->f = calloc(b->nf, sizeof(float));
    b->ntex = (uint32_t)(ntex ? ntex : 1);
    b->tex = texels ? calloc(b->ntex, sizeof(uint32_t)) : NULL;
    uint64_t tk = 1469598103934665603ull;
    for (int i = 0; i < images->n; i++) {
        const TlImage* im = images->img[i];
        uint64_t parts[5] = { (uint64_t)(uintptr_t)im, (uint64_t)im->revision, (uint64_t)images->kind[i], (uint64_t)im->width,
                              (uint64_t)im->tile_count };
        tk = fnv(tk, parts, sizeof parts);
        for (int k = 0; k < im->tile_count; k++) {
            uint64_t tp[2] = { (uint64_t)(uintptr_t)im->tile[k], im->tile[k] ? (uint64_t)im->tile[k]->revision : 0 };
            tk = fnv(tk, tp, sizeof tp);
        }
    }
    b->tex_key = tk;
    if (!b->f || (texels && !b->tex)) {
        for (int i = 0; i < nmat; i++) svm_compiled_free(&comp[i]);
        free(comp);
        free(images);
        matpreview_free(b);
        return false;
    }
    float* f = b->f;
    memcpy(f, render_tables(), sizeof(float) * LUT_SIZE);
    float* kd = f + KD_OFFSET;
    kput_int(kd, KD_NUM_MATERIALS, nmat);
    kput_int(kd, KD_MAT_OFFSET, (int)mat_off);
    kput_int(kd, KD_NUM_OBJECTS, nobj);
    kput_int(kd, KD_OBJ_OFFSET, (int)obj_off);
    kput_int(kd, KD_NUM_IMAGES, images->n);
    kput_int(kd, KD_IMAGE_OFFSET, (int)img_off);
    kput_int(kd, KD_WORLD_MAT, -1);
    kput_int(kd, KD_WORLD_LIGHT, -1);
    kput_int(kd, KD_WORLD_MAP, -1);
    kput_int(kd, KD_WORLD_VOLUME, -1);
    kd[KD_PIXEL_BASE] = 0.002f;
    kd[KD_CAM_HALF_W] = kd[KD_CAM_HALF_H] = 1.0f;
    kput3(kd, KD_CAM_FWD, v3(0, 0, -1));
    kput3(kd, KD_CAM_RIGHT, v3(1, 0, 0));
    kput3(kd, KD_CAM_UP, v3(0, 1, 0));
    // the images (render.c's records: one per image, UDIM tiles after them)
    size_t tex_at = 0;
    uint32_t tile_at = img_off + (uint32_t)images->n * KIMG_SIZE;
    for (int i = 0; i < images->n; i++) {
        const TlImage* im = images->img[i];
        float* rec = f + img_off + (size_t)i * KIMG_SIZE;
        int fmt;
        if (im->tile_count > 0) {
            int cnt = 0;
            kput_int(rec, KIMG_OFFSET, (int)tile_at);
            for (int k = 0; k < im->tile_count; k++) {
                const TlImage* ti = im->tile[k];
                if (!ti || !ti->texels) continue;
                float* tr = f + tile_at;
                const uint32_t* src = image_kernel_texels(ti, (ImageTexels)images->kind[i], &fmt);
                kput_int(tr, KIMG_OFFSET, (int)tex_at);
                kput_int(tr, KIMG_WIDTH, ti->width);
                kput_int(tr, KIMG_HEIGHT, ti->height);
                kput_int(tr, KIMG_TILES, im->tile_number[k]);
                kput_int(tr, KIMG_FORMAT, fmt);
                if (b->tex) memcpy(b->tex + tex_at, src, sizeof(uint32_t) * image_kernel_words(ti));
                tex_at += image_kernel_words(ti);
                tile_at += KIMG_SIZE;
                cnt++;
            }
            kput_int(rec, KIMG_TILES, cnt);
            continue;
        }
        // made on the GPU: copied there (renderer_matpreview.c), never read back; its texels are the associated ones of
        // every kind (a provided image has no file to take raw texels from)
        ImageGpuSource gs;
        size_t words = image_kernel_words(im);
        if (b->ngpu < MATPREVIEW_GPU_IMAGES && image_gpu_source(im, &gs) &&
            (gs.format == KIMG_FORMAT_RGBA8 || gs.format == KIMG_FORMAT_RGBA16) && gs.bytes == words * 4) {
            kput_int(rec, KIMG_OFFSET, (int)tex_at);
            kput_int(rec, KIMG_WIDTH, im->width);
            kput_int(rec, KIMG_HEIGHT, im->height);
            kput_int(rec, KIMG_FORMAT, gs.format);
            b->gpu_img[b->ngpu] = im;
            b->gpu_at[b->ngpu] = (uint32_t)tex_at;
            b->gpu_words[b->ngpu] = (uint32_t)words;
            b->gpu_rev[b->ngpu++] = 0;
            tex_at += words;
            continue;
        }
        const uint32_t* src = image_kernel_texels(im, (ImageTexels)images->kind[i], &fmt);
        kput_int(rec, KIMG_OFFSET, (int)tex_at);
        kput_int(rec, KIMG_WIDTH, im->width);
        kput_int(rec, KIMG_HEIGHT, im->height);
        kput_int(rec, KIMG_FORMAT, fmt);
        if (b->tex) memcpy(b->tex + tex_at, src, sizeof(uint32_t) * image_kernel_words(im));
        tex_at += image_kernel_words(im);
    }
    matpreview_write_objects(s, f + obj_off);
    uint32_t at = prog_off;
    for (int i = 0; i < nmat; i++) {
        float* rec = f + mat_off + (size_t)i * KMAT_SIZE;
        svm_compiled_emit(&comp[i], f, (int)at, rec);
        at += (uint32_t)svm_compiled_size(&comp[i]);
        int flags = kget_int(rec, KMAT_FLAGS);
        if (flags & KMAT_FLAG_HAIR) b->extended = true;
        b->mat_flags[i] = (uint8_t)(((flags & KMAT_FLAG_SURFACE) ? MATPREVIEW_SURFACE : 0) |
                                    (kget_int(rec, KMAT_SVM_SURFACE) >= 0 ? MATPREVIEW_PROGRAM : 0));
        svm_compiled_free(&comp[i]);
    }
    free(comp);
    free(images);
    b->obj_off = obj_off;
    b->nobj = nobj;
    b->nmat = nmat;
    b->key = matpreview_materials_key(s);
    if (per_mat > 1) b->key = fnv(b->key, &per_mat, sizeof per_mat);
    b->obj_key = matpreview_objects_key(s);
    return true;
}

void matpreview_shade_cpu(const MatPreviewBlock* b, const MatPreviewEnv* env, int mat, int object, vec3 P, vec3 N, vec3 Ng,
                          vec3 wo, float u, float v, vec3 dpdu, vec3 dpdv, float rgb[3], float* alpha) {
    KernelGlobals kg = { b->f, b->tex, v3(env->color[0], env->color[1], env->color[2]) };
    const float d = 1e-3f; // screen derivatives: a small step along the UV map's tangents
    vec3 dpx = v3_scale(dpdu, d), dpy = v3_scale(dpdv, d);
    float2 duvx = make_float2(d, 0.0f), duvy = make_float2(0.0f, d);
    bool front = v3_dot(Ng, wo) >= 0.0f;
    ShadingData sd = preview_shading_data(&kg, P, N, dpx, dpy, make_float2(u, v), duvx, duvy, front, v3_norm(wo), mat, object,
                                          0.002f, 1.0f);
    Closure c = shader_eval_surface(&kg, sd, true);
    float a = preview_closure_alpha(c);
    // the lobes and the emission carry the opacity in their weights: the opaque part's color is them divided by it
    vec3 L = v3_scale(v3_add(preview_closure_light(&kg, c, sd), c.emission), 1.0f / fmaxf(a, 1e-3f));
    rgb[0] = isfinite(L.x) ? L.x : 0.0f;
    rgb[1] = isfinite(L.y) ? L.y : 0.0f;
    rgb[2] = isfinite(L.z) ? L.z : 0.0f;
    *alpha = a;
}
