#include "node_preview.h"
#include "shgroup.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "math3d.h"
#include "platform.h"
#include "render.h"

void node_preview_settings_default(NodePreviewSettings* s) {
    s->on = false;
    s->shape = NODE_PREVIEW_SPHERE;
    s->size = 96;
}

int node_preview_socket(const Node* n) {
    const NodeDef* d = node_def(n->type);
    if (!d || d->nout == 0 || n->type == NODE_OUTPUT_MATERIAL || n->type == NODE_OUTPUT_WORLD) return -1;
    for (int o = 0; o < d->nout; o++)
        if (d->out[o].type == SOCK_SHADER && node_output_available(n, o)) return o;
    for (int o = 0; o < d->nout; o++)
        if (node_output_available(n, o)) return o;
    return -1;
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

uint64_t node_preview_hash(const NodeTree* t, int node, int shape, int size) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &shape, sizeof shape);
    h = fnv(h, &size, sizeof size);
    if (!t || node < 0 || node >= t->node_count) return h;
    bool seen[NT_MAX_NODES] = { false };
    int stack[NT_MAX_NODES], sp = 0;
    stack[sp++] = node;
    seen[node] = true;
    while (sp > 0) {
        int n = stack[--sp];
        const Node* nd = &t->nodes[n];
        h = fnv(h, &n, sizeof n);
        h = fnv(h, &nd->type, sizeof nd->type);
        if (node_type_is_shgroup(nd->type)) { // what the node group holds
            uint64_t gk = shgroup_node_key(nd->type);
            h = fnv(h, &gk, sizeof gk);
        }
        h = fnv(h, nd->prop, sizeof nd->prop);
        h = fnv(h, nd->in, sizeof nd->in);
        h = fnv(h, nd->value, sizeof nd->value);
        h = fnv(h, &nd->ramp_count, sizeof nd->ramp_count);
        h = fnv(h, nd->ramp, sizeof nd->ramp[0] * (size_t)(nd->ramp_count > 0 ? nd->ramp_count : 0));
        if (nd->image[0]) {
            h = fnv(h, nd->image, strlen(nd->image));
            const TlImage* im = node_type_uses_image(nd->type) ? image_cache_peek(nd->image) : NULL;
            if (im) h = fnv(h, &im->revision, sizeof im->revision); // Reload
        }
        for (int l = 0; l < t->link_count; l++) {
            const NodeLink* k = &t->links[l];
            if (k->to != n) continue;
            h = fnv(h, k, sizeof *k);
            if (!seen[k->from]) {
                seen[k->from] = true;
                stack[sp++] = k->from;
            }
        }
    }
    return h;
}

// --- What a node shows ---

static bool is_volume_shader(int type) {
    return type == NODE_PRINCIPLED_VOLUME || type == NODE_VOLUME_ABSORPTION || type == NODE_VOLUME_SCATTER ||
           type == NODE_VOLUME_FIRE || type == NODE_VOLUME_SMOKE || type == NODE_VOLUME_EXPLOSION;
}

// A shader output that only carries volumes: a volume shader, or a Mix / Add Shader whose linked shaders all are.
static bool shader_is_volume(const NodeTree* t, int node, int depth) {
    int type = t->nodes[node].type;
    if (is_volume_shader(type)) return true;
    if ((type != NODE_MIX_SHADER && type != NODE_ADD_SHADER) || depth > 32) return false;
    const NodeDef* d = node_def(type);
    int linked = 0;
    for (int i = 0; i < d->nin; i++) {
        if (d->in[i].type != SOCK_SHADER) continue;
        int l = nodetree_input_link(t, node, i);
        if (l < 0) continue;
        if (!shader_is_volume(t, t->links[l].from, depth + 1)) return false;
        linked++;
    }
    return linked > 0;
}

static bool tree_is_world(const NodeTree* t) {
    int o = nodetree_output_node(t);
    return o >= 0 && t->nodes[o].type == NODE_OUTPUT_WORLD;
}

int node_preview_kind(const NodeTree* t, int node, int shape) {
    if (!t || node < 0 || node >= t->node_count) return NODE_PREVIEW_KIND_NONE;
    int sock = node_preview_socket(&t->nodes[node]);
    if (sock < 0) return NODE_PREVIEW_KIND_NONE;
    if (tree_is_world(t)) return NODE_PREVIEW_KIND_WORLD;
    if (node_def(t->nodes[node].type)->out[sock].type != SOCK_SHADER) return NODE_PREVIEW_KIND_IMAGE;
    if (shader_is_volume(t, node, 0)) return NODE_PREVIEW_KIND_BOX;
    return shape == NODE_PREVIEW_PLANE ? NODE_PREVIEW_KIND_PLANE : NODE_PREVIEW_KIND_SPHERE;
}

// --- Rendering ---

static uint8_t to8(float c) {
    c = c > 0.0f ? c : 0.0f;
    if (c >= 1.0f) return 255;
    c = c < 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
    return (uint8_t)(c * 255.0f + 0.5f);
}

#define BOX_BG 0.08f // the dark background behind the volumes and above and below the panorama

// The box's view: orthographic, from the front left and above, onto the unit box [-1, 1]^3 (its texture space).
static void box_camera(vec3* fwd, vec3* right, vec3* up) {
    *fwd = v3_norm(v3(0.55f, 0.75f, -0.42f)); // toward +Y (as the sphere's camera), looking down
    *right = v3_norm(v3_cross(*fwd, v3(0, 0, 1)));
    *up = v3_cross(*right, *fwd);
}

// The ray o + t d meets the box between t0 and t1 (false: it misses).
static bool box_hit(vec3 o, vec3 d, float* t0, float* t1) {
    float lo = -1e30f, hi = 1e30f;
    float oc[3] = { o.x, o.y, o.z }, dc[3] = { d.x, d.y, d.z };
    for (int a = 0; a < 3; a++) {
        if (fabsf(dc[a]) < 1e-8f) {
            if (oc[a] < -1.0f || oc[a] > 1.0f) return false;
            continue;
        }
        float ta = (-1.0f - oc[a]) / dc[a], tb = (1.0f - oc[a]) / dc[a];
        if (ta > tb) {
            float s = ta;
            ta = tb;
            tb = s;
        }
        lo = fmaxf(lo, ta);
        hi = fminf(hi, tb);
    }
    *t0 = lo;
    *t1 = hi;
    return hi > lo;
}

// Distance in pixels from (px, py) to the projected box's edges (its wireframe, drawn faintly over the volume).
static float box_edge_distance(float px, float py, vec3 right, vec3 up, float scale, float half) {
    float best = 1e30f;
    for (int e = 0; e < 12; e++) { // 3 axes x 4 edges
        int axis = e / 4, a = e % 4;
        float c0[3], c1[3];
        for (int k = 0, j = 0; k < 3; k++) {
            if (k == axis) {
                c0[k] = -1.0f;
                c1[k] = 1.0f;
            } else {
                c0[k] = c1[k] = (a >> j & 1) ? 1.0f : -1.0f;
                j++;
            }
        }
        vec3 p0 = v3(c0[0], c0[1], c0[2]), p1 = v3(c1[0], c1[1], c1[2]);
        float ax = half + v3_dot(p0, right) * scale, ay = half - v3_dot(p0, up) * scale;
        float bx = half + v3_dot(p1, right) * scale, by = half - v3_dot(p1, up) * scale;
        float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
        float l2 = vx * vx + vy * vy, t = l2 > 0.0f ? (wx * vx + wy * vy) / l2 : 0.0f;
        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        float dx = wx - vx * t, dy = wy - vy * t;
        best = fminf(best, sqrtf(dx * dx + dy * dy));
    }
    return best;
}

// A volume shader filling the box: its emission and the single scattering of an ambient light and a key light
// (shadowed through the volume), over a dark background, with the box's edges.
static void preview_box(const RenderShaderEval* e, int size, uint8_t* rgba) {
    vec3 fwd, right, up;
    box_camera(&fwd, &right, &up);
    vec3 key = v3_norm(v3(-0.5f, -0.6f, 0.8f));
    const float view = 1.85f; // half the view's width (the box's projection fits in it)
    const int steps = 20, light_steps = 4;
    float half = 0.5f * (float)size, scale = half / view;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float fx = ((float)x + 0.5f) / (float)size * 2.0f - 1.0f, fy = 1.0f - ((float)y + 0.5f) / (float)size * 2.0f;
            vec3 o = v3_sub(v3_add(v3_scale(right, fx * view), v3_scale(up, fy * view)), v3_scale(fwd, 4.0f));
            float rgb[3] = { BOX_BG, BOX_BG, BOX_BG };
            float t0, t1;
            if (box_hit(o, fwd, &t0, &t1)) {
                float h = (t1 - t0) / (float)steps, T = 1.0f, L[3] = { 0, 0, 0 };
                for (int k = 0; k < steps && T > 1e-3f; k++) {
                    vec3 p = v3_add(o, v3_scale(fwd, t0 + h * ((float)k + 0.5f)));
                    float v[7];
                    render_shader_eval_volume(e, p, v);
                    float ext = expf(-v[0] * h), w = 1.0f - ext;
                    float lit = 0.3f;
                    if (v[0] > 1e-4f && v[1] + v[2] + v[3] > 1e-4f) { // the key light, through the volume toward it
                        float l0, l1, od = 0.0f;
                        if (box_hit(p, key, &l0, &l1) && l1 > 0.0f) {
                            float lh = l1 / (float)light_steps;
                            for (int j = 0; j < light_steps; j++) {
                                float lv[7];
                                render_shader_eval_volume(e, v3_add(p, v3_scale(key, lh * ((float)j + 0.5f))), lv);
                                od += lv[0] * lh;
                            }
                        }
                        lit += 1.6f * expf(-od);
                    }
                    for (int c = 0; c < 3; c++) L[c] += T * (v[1 + c] * lit * w + v[4 + c] * (v[0] > 1e-4f ? w / v[0] : h));
                    T *= ext;
                }
                for (int c = 0; c < 3; c++) rgb[c] = L[c] + T * BOX_BG;
            }
            float edge = box_edge_distance((float)x + 0.5f, (float)y + 0.5f, right, up, scale, half);
            float ea = edge < 1.0f ? 0.35f * (1.0f - edge) : 0.0f;
            uint8_t* out = rgba + ((size_t)y * size + x) * 4;
            for (int c = 0; c < 3; c++) out[c] = to8(rgb[c] * (1.0f - ea) + 0.6f * ea);
            out[3] = 255;
        }
}

// A World tree's node: its output in every direction, a latitude-longitude panorama (the equirectangular map of
// Cycles: +X in the middle, up at the top) across the middle of the square, dark above and below.
static void preview_world(const RenderShaderEval* e, int size, uint8_t* rgba) {
    int h = size / 2, top = (size - h) / 2;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            uint8_t* out = rgba + ((size_t)y * size + x) * 4;
            out[3] = 255;
            if (y < top || y >= top + h) {
                out[0] = out[1] = out[2] = to8(BOX_BG);
                continue;
            }
            float acc[3] = { 0, 0, 0 };
            for (int s = 0; s < 4; s++) {
                float u = ((float)x + 0.25f + 0.5f * (float)(s & 1)) / (float)size;
                float v = 1.0f - ((float)(y - top) + 0.25f + 0.5f * (float)(s >> 1)) / (float)h;
                float phi = (u - 0.5f) * 2.0f * TL_PI, theta = (v - 0.5f) * TL_PI; // u = -atan2(y, x) / 2pi + 0.5
                vec3 d = v3(cosf(theta) * cosf(phi), -cosf(theta) * sinf(phi), sinf(theta));
                float rgb[3];
                render_shader_eval_world(e, d, rgb);
                for (int c = 0; c < 3; c++) acc[c] += rgb[c] * 0.25f;
            }
            for (int c = 0; c < 3; c++) out[c] = to8(acc[c]);
        }
}

// The pixels of a compiled preview, RGBA8 top row first. Spheres and planes: 2 x 2 samples a pixel (the sphere's edge).
static void preview_pixels(const RenderShaderEval* e, int kind, int size, uint8_t* rgba) {
    if (kind == NODE_PREVIEW_KIND_BOX) {
        preview_box(e, size, rgba);
        return;
    }
    if (kind == NODE_PREVIEW_KIND_WORLD) {
        preview_world(e, size, rgba);
        return;
    }
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float acc[3] = { 0, 0, 0 }, cover = 0.0f;
            for (int s = 0; s < 4; s++) {
                float fx = ((float)x + 0.25f + 0.5f * (float)(s & 1)) / (float)size * 2.0f - 1.0f;
                float fy = 1.0f - ((float)y + 0.25f + 0.5f * (float)(s >> 1)) / (float)size * 2.0f;
                float rgb[3];
                if (kind != NODE_PREVIEW_KIND_SPHERE) { // the flat image (the plane's coordinates), or a shader on the plane
                    render_shader_eval_shade(e, v3(fx, fy, 0.0f), v3(0, 0, 1), v3(0, 0, 1), 0.5f + 0.5f * fx, 0.5f + 0.5f * fy, rgb);
                } else {
                    float r2 = fx * fx + fy * fy;
                    if (r2 > 1.0f) continue;
                    vec3 n = v3(fx, -sqrtf(1.0f - r2), fy); // the camera looks along +Y at the unit sphere
                    float u = atan2f(n.y, n.x) / (2.0f * TL_PI) + 0.5f, vv = 0.5f + asinf(fminf(fmaxf(n.z, -1.0f), 1.0f)) / TL_PI;
                    render_shader_eval_shade(e, n, n, v3(0, -1, 0), u, vv, rgb);
                }
                for (int c = 0; c < 3; c++) acc[c] += rgb[c];
                cover += 1.0f;
            }
            uint8_t* o = rgba + ((size_t)y * size + x) * 4;
            for (int c = 0; c < 3; c++) o[c] = cover > 0.0f ? to8(acc[c] / cover) : 0;
            o[3] = (uint8_t)(cover * 0.25f * 255.0f + 0.5f);
        }
}

static RenderShaderEval* preview_compile(const NodeTree* t, int node, int shape, int* kind) {
    int sock = node_preview_socket(&t->nodes[node]);
    *kind = node_preview_kind(t, node, shape);
    if (sock < 0 || *kind == NODE_PREVIEW_KIND_NONE) return NULL;
    return render_shader_eval_new(t, RSE_PREVIEW, node, sock, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
}

bool node_preview_render(const NodeTree* t, int node, int shape, int size, uint8_t* rgba) {
    if (!t || node < 0 || node >= t->node_count || size < 1) return false;
    int kind;
    RenderShaderEval* e = preview_compile(t, node, shape, &kind);
    if (!e) return false;
    preview_pixels(e, kind, size, rgba);
    render_shader_eval_free(e);
    return true;
}

// --- The cache and the jobs ---

typedef struct PreviewJob {
    RenderShaderEval* eval;
    int kind, size;
    uint8_t* rgba;
    volatile int32_t done;
    TlThread* thread;
} PreviewJob;

typedef struct PreviewEntry {
    bool used;
    int tree_id, node;
    uint64_t key, want; // the hash of the image shown, of the job running
    TlImage image;      // texels bottom row first; its path names it in the texture cache
    PreviewJob* job;
    uint64_t seen;      // last request (tick)
} PreviewEntry;

#define PREVIEW_MAX_JOBS 3
static PreviewEntry* g_entries;
static int g_count, g_cap, g_running;
static uint64_t g_tick, g_serial;

static int job_main(void* arg) {
    PreviewJob* j = arg;
    preview_pixels(j->eval, j->kind, j->size, j->rgba);
    tl_atomic_store(&j->done, 1);
    return 0;
}

static void job_free(PreviewJob* j) {
    if (!j) return;
    if (j->thread) tl_thread_join(j->thread);
    render_shader_eval_free(j->eval);
    free(j->rgba);
    free(j);
}

int node_preview_jobs_running(void) { return g_running; }

static void entry_collect(PreviewEntry* e) {
    PreviewJob* j = e->job;
    if (!j || !tl_atomic_load(&j->done)) return;
    int n = j->size;
    uint32_t* tx = malloc(sizeof(uint32_t) * (size_t)n * n);
    if (tx) {
        for (int y = 0; y < n; y++) // bottom row first, like the images
            for (int x = 0; x < n; x++) {
                const uint8_t* p = j->rgba + ((size_t)(n - 1 - y) * n + x) * 4;
                tx[(size_t)y * n + x] = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
            }
        free(e->image.texels);
        e->image.texels = tx;
        e->image.width = e->image.height = n;
        e->image.revision++;
        e->key = e->want;
    }
    job_free(j);
    e->job = NULL;
    g_running--;
}

const TlImage* node_preview_get(const NodeTree* t, int tree_id, int node, int shape, int size, bool* done) {
    if (done) *done = false;
    if (!t || node < 0 || node >= t->node_count) return NULL;
    size = size < NODE_PREVIEW_MIN ? NODE_PREVIEW_MIN : size > NODE_PREVIEW_MAX ? NODE_PREVIEW_MAX : size;
    PreviewEntry* e = NULL;
    for (int i = 0; i < g_count && !e; i++)
        if (g_entries[i].used && g_entries[i].tree_id == tree_id && g_entries[i].node == node) e = &g_entries[i];
    if (!e) {
        for (int i = 0; i < g_count && !e; i++)
            if (!g_entries[i].used) e = &g_entries[i];
        if (!e) {
            if (g_count == g_cap) {
                int cap = g_cap ? g_cap * 2 : 32;
                PreviewEntry* ne = realloc(g_entries, sizeof *ne * (size_t)cap);
                if (!ne) return NULL;
                g_entries = ne;
                g_cap = cap;
            }
            e = &g_entries[g_count++];
        }
        memset(e, 0, sizeof *e);
        e->used = true;
        e->tree_id = tree_id;
        e->node = node;
        snprintf(e->image.path, sizeof e->image.path, "nodepreview:%llu", (unsigned long long)++g_serial);
    }
    e->seen = g_tick;
    entry_collect(e);
    uint64_t h = node_preview_hash(t, node, node_preview_kind(t, node, shape), size); // the shape only matters to surface shaders
    if (e->key == h && e->image.texels) {
        if (done) *done = true;
    } else if (!e->job && g_running < PREVIEW_MAX_JOBS) {
        PreviewJob* j = calloc(1, sizeof *j);
        if (j) {
            j->eval = preview_compile(t, node, shape, &j->kind);
            j->size = size;
            j->rgba = malloc((size_t)size * size * 4);
            if (j->eval && j->rgba) j->thread = tl_thread_start(job_main, j);
            if (!j->thread) {
                job_free(j);
            } else {
                e->job = j;
                e->want = h;
                g_running++;
            }
        }
    }
    return e->image.texels ? &e->image : NULL;
}

void node_preview_tick(void) {
    g_tick++;
    for (int i = 0; i < g_count; i++) {
        PreviewEntry* e = &g_entries[i];
        if (!e->used) continue;
        entry_collect(e);
        if (!e->job && e->seen + 600 < g_tick) { // not shown for ~10 s
            free(e->image.texels);
            e->image.texels = NULL; // node_preview_clear frees the texels of every entry, used or not
            e->used = false;
        }
    }
}

void node_preview_clear(void) {
    for (int i = 0; i < g_count; i++) {
        if (g_entries[i].job) job_free(g_entries[i].job);
        free(g_entries[i].image.texels);
    }
    free(g_entries);
    g_entries = NULL;
    g_count = g_cap = g_running = 0;
}
