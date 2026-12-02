// Sculpt Mode's core (see sculpt.h): the mesh's sculpt data, the settings and brush defaults, and the session's PBVH
// (built over the triangles in parallel, updated node by node, ray cast, drawn by node).
#include "sculpt.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "sculpt_intern.h"
#include "shapekey.h"
#include "sculpt_layers.h"
#include "mesh_attr.h"

// ---------------------------------------------------------------------------------------------------------------
// Mesh data
// ---------------------------------------------------------------------------------------------------------------

MeshSculptData* sculpt_data_get(Mesh* m) {
    if (!m->sd) {
        m->sd = calloc(1, sizeof *m->sd);
        if (!m->sd) return NULL;
        m->sd->fset_default = 1;
        m->sd->voxel_size = 0.1f;
        m->sd->remesh_preserve_volume = true;
        m->sd->remesh_preserve_mask = true;
        m->sd->remesh_preserve_fsets = true;
    }
    return m->sd;
}

void sculpt_data_free(MeshSculptData* sd) {
    if (!sd) return;
    free(sd->mask);
    free(sd->fset);
    free(sd->hide);
    multires_free(sd->mr);
    sculpt_layers_unref(sd->layers);
    free(sd);
}

// --- I31: Polypaint and Selection Sets ---

float* sculpt_polypaint_target(Mesh* m) {
    const MeshAttr* a = mesh_attr_first_color(m);
    if (a && a->domain == MESH_ATTR_POINT && a->comps == 4 && a->count == m->vert_count) return a->data;
    char name[MESH_ATTR_NAME_LEN] = "Color";
    if (a) snprintf(name, sizeof name, "%s", "Polypaint"); // the active one is on the corners: a point one beside it
    bool fresh = !mesh_attr_find(m, name);
    float* d = mesh_attr_ensure(m, name, MESH_ATTR_POINT, 4, true);
    if (!d) return NULL;
    if (fresh)
        for (uint32_t v = 0; v < m->vert_count; v++) d[v * 4] = d[v * 4 + 1] = d[v * 4 + 2] = d[v * 4 + 3] = 1.0f;
    mesh_attr_set_active_color(m, name);
    mesh_attr_changed(m, name);
    const MeshAttr* b = mesh_attr_find(m, name);
    return b ? b->data : NULL;
}

const float* sculpt_polypaint_colors(const Mesh* m) {
    const MeshAttr* a = mesh_attr_first_color(m);
    return a && a->domain == MESH_ATTR_POINT && a->comps == 4 && a->count == m->vert_count ? a->data : NULL;
}

static bool selset_name(char* out, size_t cap, const char* name) {
    if (!name || !name[0] || strlen(name) + strlen(SCULPT_SELSET_PREFIX) >= MESH_ATTR_NAME_LEN) return false;
    snprintf(out, cap, "%s%s", SCULPT_SELSET_PREFIX, name);
    return true;
}

bool sculpt_selset_save(Mesh* m, const char* name) {
    char an[MESH_ATTR_NAME_LEN];
    if (!selset_name(an, sizeof an, name) || !m->face_count) return false;
    const uint8_t* hide = sculpt_hide(m);
    float* d = mesh_attr_ensure(m, an, MESH_ATTR_FACE, 1, false);
    if (!d) return false;
    for (uint32_t f = 0; f < m->face_count; f++) d[f] = hide && hide[f] ? 0.0f : 1.0f;
    mesh_attr_changed(m, an);
    return true;
}

static const float* selset_data(const Mesh* m, const char* name) {
    char an[MESH_ATTR_NAME_LEN];
    if (!selset_name(an, sizeof an, name)) return NULL;
    const MeshAttr* a = mesh_attr_find(m, an);
    return a && a->domain == MESH_ATTR_FACE && a->comps == 1 && a->count == m->face_count ? a->data : NULL;
}

bool sculpt_selset_show(Mesh* m, const char* name) {
    const float* d = selset_data(m, name);
    uint8_t* hide = d ? sculpt_hide_ensure(m) : NULL;
    if (!hide) return false;
    for (uint32_t f = 0; f < m->face_count; f++) hide[f] = d[f] > 0.5f ? 0 : 1;
    m->sd->revision++;
    return true;
}

bool sculpt_selset_mask(Mesh* m, const char* name) {
    const float* d = selset_data(m, name);
    float* mask = d ? sculpt_mask_ensure(m) : NULL;
    if (!mask) return false;
    // a vertex is free when a face of the set uses it, masked otherwise
    for (uint32_t v = 0; v < m->vert_count; v++) mask[v] = 1.0f;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (d[f] <= 0.5f) continue;
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) mask[m->loops[l]] = 0.0f;
    }
    m->sd->revision++;
    return true;
}

bool sculpt_selset_remove(Mesh* m, const char* name) {
    char an[MESH_ATTR_NAME_LEN];
    return selset_name(an, sizeof an, name) && mesh_attr_remove(m, an);
}

int sculpt_selset_list(const Mesh* m, char (*out)[64], int cap) {
    int n = 0;
    size_t pl = strlen(SCULPT_SELSET_PREFIX);
    for (int i = 0; m->attrs && i < m->attrs->count && n < cap; i++) {
        const MeshAttr* a = &m->attrs->items[i];
        if (strncmp(a->name, SCULPT_SELSET_PREFIX, pl) != 0 || !selset_data(m, a->name + pl)) continue;
        snprintf(out[n++], 64, "%s", a->name + pl);
    }
    return n;
}

static void* dup_n(const void* p, uint32_t n, size_t elem) {
    if (!p || !n) return NULL;
    void* q = malloc(elem * n);
    if (q) memcpy(q, p, elem * n);
    return q;
}

MeshSculptData* sculpt_data_copy(const MeshSculptData* sd, uint32_t verts, uint32_t faces) {
    if (!sd) return NULL;
    MeshSculptData* c = malloc(sizeof *c);
    if (!c) return NULL;
    *c = *sd;
    c->mask = sd->mask_n == verts ? dup_n(sd->mask, verts, sizeof(float)) : NULL;
    c->mask_n = c->mask_cap = c->mask ? verts : 0;
    c->fset = sd->fset_n == faces ? dup_n(sd->fset, faces, sizeof(int32_t)) : NULL;
    c->fset_n = c->fset_cap = c->fset ? faces : 0;
    c->hide = sd->hide_n == faces ? dup_n(sd->hide, faces, 1) : NULL;
    c->hide_n = c->hide_cap = c->hide ? faces : 0;
    c->mr = multires_ref(sd->mr);
    c->layers = sculpt_layers_ref(sd->layers); // copied on write (I30)
    return c;
}

float* sculpt_mask(const Mesh* m) { return m->sd && m->sd->mask && m->sd->mask_n == m->vert_count ? m->sd->mask : NULL; }
int32_t* sculpt_fsets(const Mesh* m) { return m->sd && m->sd->fset && m->sd->fset_n == m->face_count ? m->sd->fset : NULL; }
uint8_t* sculpt_hide(const Mesh* m) { return m->sd && m->sd->hide && m->sd->hide_n == m->face_count ? m->sd->hide : NULL; }

static bool reserve_arr(void** p, uint32_t* cap, uint32_t need, size_t elem) {
    if (*p && *cap >= need) return true;
    uint32_t c = *cap ? *cap : 16;
    while (c < need) c = c * 2 > c ? c * 2 : need;
    void* q = realloc(*p, (size_t)c * elem);
    if (!q) return false;
    *p = q;
    *cap = c;
    return true;
}

float* sculpt_mask_ensure(Mesh* m) {
    float* a = sculpt_mask(m);
    if (a) return a;
    MeshSculptData* sd = sculpt_data_get(m);
    if (!sd || !reserve_arr((void**)&sd->mask, &sd->mask_cap, m->vert_count ? m->vert_count : 1, sizeof(float))) return NULL;
    memset(sd->mask, 0, sizeof(float) * m->vert_count);
    sd->mask_n = m->vert_count;
    return sd->mask;
}

int32_t* sculpt_fsets_ensure(Mesh* m) {
    int32_t* a = sculpt_fsets(m);
    if (a) return a;
    MeshSculptData* sd = sculpt_data_get(m);
    if (!sd || !reserve_arr((void**)&sd->fset, &sd->fset_cap, m->face_count ? m->face_count : 1, sizeof(int32_t))) return NULL;
    for (uint32_t f = 0; f < m->face_count; f++) sd->fset[f] = 1;
    sd->fset_n = m->face_count;
    return sd->fset;
}

uint8_t* sculpt_hide_ensure(Mesh* m) {
    uint8_t* a = sculpt_hide(m);
    if (a) return a;
    MeshSculptData* sd = sculpt_data_get(m);
    if (!sd || !reserve_arr((void**)&sd->hide, &sd->hide_cap, m->face_count ? m->face_count : 1, 1)) return NULL;
    memset(sd->hide, 0, m->face_count);
    sd->hide_n = m->face_count;
    return sd->hide;
}

bool sculpt_any_hidden(const Mesh* m) {
    const uint8_t* h = sculpt_hide(m);
    for (uint32_t f = 0; h && f < m->face_count; f++)
        if (h[f]) return true;
    return false;
}

void sculpt_data_vert_added(Mesh* m) {
    MeshSculptData* sd = m->sd;
    sculpt_layers_vert_added(m); // I30
    if (sd->mask && sd->mask_n + 1 == m->vert_count) {
        if (reserve_arr((void**)&sd->mask, &sd->mask_cap, m->vert_count, sizeof(float))) sd->mask[sd->mask_n++] = 0.0f;
    }
}

void sculpt_data_face_added(Mesh* m) {
    MeshSculptData* sd = m->sd;
    if (sd->fset && sd->fset_n + 1 == m->face_count) {
        int32_t v = sd->fset_n ? sd->fset[sd->fset_n - 1] : 1; // a new face joins the face set of the one before
        if (reserve_arr((void**)&sd->fset, &sd->fset_cap, m->face_count, sizeof(int32_t))) sd->fset[sd->fset_n++] = v;
    }
    if (sd->hide && sd->hide_n + 1 == m->face_count) {
        if (reserve_arr((void**)&sd->hide, &sd->hide_cap, m->face_count, 1)) sd->hide[sd->hide_n++] = 0;
    }
}

void sculpt_data_remap_verts(Mesh* m, const uint32_t* remap, uint32_t old_count, uint32_t new_count) {
    MeshSculptData* sd = m->sd;
    if (sd) sculpt_layers_remap(m, remap, old_count, new_count); // I30
    if (!sd || !sd->mask || sd->mask_n != old_count) return;
    float* tmp = malloc(sizeof(float) * (new_count ? new_count : 1));
    if (!tmp) {
        sd->mask_n = 0;
        return;
    }
    memset(tmp, 0, sizeof(float) * new_count);
    for (uint32_t v = 0; v < old_count; v++)
        if (remap[v] != UINT32_MAX && remap[v] < new_count) tmp[remap[v]] = sd->mask[v];
    free(sd->mask);
    sd->mask = tmp;
    sd->mask_n = sd->mask_cap = new_count;
}

void sculpt_data_remap_faces(Mesh* m, const uint32_t* remap, uint32_t old_count, uint32_t new_count) {
    MeshSculptData* sd = m->sd;
    if (!sd) return;
    if (sd->fset && sd->fset_n == old_count) {
        int32_t* tmp = malloc(sizeof(int32_t) * (new_count ? new_count : 1));
        if (tmp) {
            for (uint32_t f = 0; f < new_count; f++) tmp[f] = 1;
            for (uint32_t f = 0; f < old_count; f++)
                if (remap[f] != UINT32_MAX && remap[f] < new_count) tmp[remap[f]] = sd->fset[f];
        }
        free(sd->fset);
        sd->fset = tmp;
        sd->fset_n = sd->fset_cap = tmp ? new_count : 0;
    }
    if (sd->hide && sd->hide_n == old_count) {
        uint8_t* tmp = calloc(new_count ? new_count : 1, 1);
        for (uint32_t f = 0; tmp && f < old_count; f++)
            if (remap[f] != UINT32_MAX && remap[f] < new_count) tmp[remap[f]] = sd->hide[f];
        free(sd->hide);
        sd->hide = tmp;
        sd->hide_n = sd->hide_cap = tmp ? new_count : 0;
    }
}

// Blender's face set colors: the golden ratio over the hue from the id and the seed, saturation and value fixed
// (BKE_paint_face_set_overlay_color_get).
void sculpt_fset_color(int fset, int seed, float rgb[3]) {
    uint32_t h = (uint32_t)fset * 2654435761u + (uint32_t)seed * 0x9E3779B9u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    float hue = (float)(h & 0xffffff) / (float)0x1000000;
    float s = 0.5f + 0.25f * (float)((h >> 24) & 3) / 3.0f, v = 0.9f;
    float hh = hue * 6.0f;
    int i = (int)hh;
    float f = hh - (float)i, p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
    switch (i % 6) {
    case 0: rgb[0] = v, rgb[1] = t, rgb[2] = p; break;
    case 1: rgb[0] = q, rgb[1] = v, rgb[2] = p; break;
    case 2: rgb[0] = p, rgb[1] = v, rgb[2] = t; break;
    case 3: rgb[0] = p, rgb[1] = q, rgb[2] = v; break;
    case 4: rgb[0] = t, rgb[1] = p, rgb[2] = v; break;
    default: rgb[0] = v, rgb[1] = p, rgb[2] = q; break;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------------------------------------------

static const char* const BRUSH_IDS[SB_COUNT] = {
    "draw", "draw_sharp", "clay", "clay_strips", "clay_thumb", "layer", "inflate", "blob", "crease", "smooth",
    "flatten", "fill", "scrape", "multiplane_scrape", "pinch", "grab", "elastic_deform", "snake_hook", "thumb", "pose",
    "nudge", "rotate", "slide_relax", "boundary", "cloth", "simplify", "mask", "draw_face_sets",
    "displacement_eraser", "displacement_smear", "topology", "paint"
};
static const char* const BRUSH_NAMES[SB_COUNT] = {
    N_("Desenhar"), N_("Desenhar nítido"), N_("Argila"), N_("Tiras de argila"), N_("Polegar de argila"), N_("Camada"),
    N_("Inflar"), N_("Bolha"), N_("Vinco"), N_("Suavizar"), N_("Achatar"), N_("Preencher"), N_("Raspar"),
    N_("Raspar em planos"), N_("Beliscar"), N_("Agarrar"), N_("Deformação elástica"), N_("Gancho de cobra"),
    N_("Polegar"), N_("Pose"), N_("Empurrar"), N_("Girar"), N_("Deslizar / relaxar"), N_("Borda"), N_("Tecido"),
    N_("Simplificar"), N_("Máscara"), N_("Desenhar face sets"), N_("Apagar deslocamento"), N_("Espalhar deslocamento"),
    N_("Mover topológico"), N_("Pintar (Polypaint)")
};

const char* sculpt_brush_id(int type) { return type >= 0 && type < SB_COUNT ? BRUSH_IDS[type] : "draw"; }
const char* sculpt_brush_name(int type) { return type >= 0 && type < SB_COUNT ? BRUSH_NAMES[type] : BRUSH_NAMES[0]; }

int sculpt_brush_from_id(const char* id) {
    for (int t = 0; id && t < SB_COUNT; t++)
        if (strcmp(BRUSH_IDS[t], id) == 0) return t;
    return -1;
}

void sculpt_brush_defaults(SculptBrush* b, int type) {
    memset(b, 0, sizeof *b);
    b->radius = 50.0f;
    b->unprojected = 0.1f;
    b->strength = 0.5f;
    b->curve = SCURVE_SMOOTH;
    b->curve_n = 4;
    static const float lin[4][2] = { { 0, 1 }, { 0.33f, 0.9f }, { 0.66f, 0.4f }, { 1, 0 } };
    memcpy(b->curve_pts, lin, sizeof lin);
    b->stroke = SSTROKE_SPACE;
    b->spacing = 10.0f;
    b->rate = 0.1f;
    b->space_atten = true;
    b->stab_radius = 75.0f;
    b->stab_factor = 0.75f;
    b->pressure_strength = true;
    b->normal_radius = 0.5f;
    b->plane_trim = 0.5f;
    b->tip_roundness = 1.0f;
    b->tip_scale_x = 1.0f;
    b->crease_pinch = 0.5f;
    b->multiplane_angle = 60.0f;
    b->pose_smooth = 4;
    b->pose_segments = 1;
    b->elastic_volume = 0.4f;
    b->boundary_offset = 0.05f;
    b->cloth_mass = 1.0f;
    b->cloth_damping = 0.01f;
    b->cloth_sim_limit = 2.5f;
    b->tex_scale = 1.0f;
    b->tex_map = STEX_VIEW_PLANE;
    switch (type) {
    case SB_DRAW_SHARP:
        b->curve = SCURVE_SHARPER;
        b->spacing = 5.0f;
        b->original_normal = true;
        break;
    case SB_CLAY: b->normal_radius = 1.0f; break;
    case SB_CLAY_STRIPS: // the Clay Strips brush asset of Blender 5.1 (essentials)
        b->strength = 0.5f;
        b->tip_roundness = 0.15f;
        b->normal_radius = 1.2f;
        b->spacing = 5.0f;
        b->plane_offset = 0.15f;
        b->space_atten = false; // its Adjust Strength for Spacing is off: 6x stronger than with it
        b->curve = SCURVE_SMOOTHER;
        break;
    case SB_CLAY_THUMB: b->normal_radius = 1.0f; break;
    case SB_LAYER: b->strength = 1.0f; break;
    case SB_BLOB: b->curve = SCURVE_SPHERE; break;
    case SB_CREASE: b->curve = SCURVE_SHARP; break;
    case SB_SMOOTH: b->spacing = 5.0f; break;
    case SB_MULTIPLANE_SCRAPE: b->strength = 1.0f; break;
    case SB_GRAB:
    case SB_TOPOLOGY:
        b->strength = 1.0f;
        b->normal_radius = 0.0f;
        b->stroke = SSTROKE_DRAG_DOT;
        if (type == SB_TOPOLOGY) b->automask = SAM_TOPOLOGY;
        break;
    case SB_ELASTIC_DEFORM:
    case SB_POSE:
    case SB_BOUNDARY:
    case SB_ROTATE:
        b->strength = 1.0f;
        b->stroke = type == SB_ELASTIC_DEFORM ? SSTROKE_DRAG_DOT : SSTROKE_ANCHORED;
        if (type == SB_POSE || type == SB_BOUNDARY) b->stroke = SSTROKE_DRAG_DOT;
        break;
    case SB_SNAKE_HOOK: b->strength = 1.0f; break;
    case SB_CLOTH:
        b->strength = 1.0f;
        b->curve = SCURVE_SMOOTH;
        break;
    case SB_MASK:
        b->strength = 1.0f;
        b->pressure_strength = true;
        break;
    case SB_DRAW_FACE_SETS: b->strength = 0.5f; break;
    case SB_DISPLACEMENT_ERASER: b->strength = 1.0f; break;
    default: break;
    }
}

void sculpt_settings_defaults(SculptSettings* s) {
    memset(s, 0, sizeof *s);
    for (int t = 0; t < SB_COUNT; t++) sculpt_brush_defaults(&s->brush[t], t);
    s->tool = SB_DRAW;
    s->symmetry = 1; // Blender: X on for meshes
    s->radial[0] = s->radial[1] = s->radial[2] = 1;
    s->detail_type = SDET_RELATIVE;
    s->detail_px = 12.0f;
    s->detail_resolution = 3.0f;
    s->detail_percent = 25.0f;
    s->refine = SREFINE_BOTH;
    s->cavity_factor = 0.5f;
    s->show_mask = s->show_fsets = true;
    s->mask_opacity = 0.75f;
    s->paint_color[0] = s->paint_color[1] = s->paint_color[2] = 1.0f; // I31
    s->fset_opacity = 1.0f;
    s->filter_strength = 1.0f;
    s->filter_axes = 7;
    s->expand_falloff = 1.0f;
}

// The custom curve: a monotone cubic through the points (x ascending), clamped.
static float custom_curve(const SculptBrush* b, float x) {
    int n = b->curve_n < 2 ? 2 : (b->curve_n > SCULPT_CURVE_POINTS ? SCULPT_CURVE_POINTS : b->curve_n);
    const float(*p)[2] = b->curve_pts;
    if (x <= p[0][0]) return p[0][1];
    if (x >= p[n - 1][0]) return p[n - 1][1];
    int i = 0;
    while (i + 1 < n - 1 && x > p[i + 1][0]) i++;
    float x0 = p[i][0], x1 = p[i + 1][0], y0 = p[i][1], y1 = p[i + 1][1];
    float h = x1 - x0 > 1e-6f ? x1 - x0 : 1e-6f, t = (x - x0) / h;
    // Catmull-Rom tangents from the neighbors (the end points use their segment's slope)
    float m0 = i > 0 ? (y1 - p[i - 1][1]) / fmaxf(x1 - p[i - 1][0], 1e-6f) : (y1 - y0) / h;
    float m1 = i + 2 < n ? (p[i + 2][1] - y0) / fmaxf(p[i + 2][0] - x0, 1e-6f) : (y1 - y0) / h;
    float t2 = t * t, t3 = t2 * t;
    float y = (2 * t3 - 3 * t2 + 1) * y0 + (t3 - 2 * t2 + t) * h * m0 + (-2 * t3 + 3 * t2) * y1 + (t3 - t2) * h * m1;
    return clampf(y, 0.0f, 1.0f);
}

float sculpt_curve_strength(const SculptBrush* b, float d, float r) {
    if (r <= 0.0f || d >= r) return 0.0f;
    float p = d / r;
    if (b->hardness > 0.0f) p = p < b->hardness ? 0.0f : (p - b->hardness) / fmaxf(1.0f - b->hardness, 1e-6f);
    float x = 1.0f - p; // Blender evaluates the presets on 1 - distance
    switch (b->curve) {
    case SCURVE_CUSTOM: return custom_curve(b, p);
    case SCURVE_SHARP: return x * x;
    case SCURVE_SMOOTH: return 3.0f * x * x - 2.0f * x * x * x;
    case SCURVE_SMOOTHER: return x * x * x * (x * (x * 6.0f - 15.0f) + 10.0f);
    case SCURVE_ROOT: return sqrtf(x);
    case SCURVE_LINEAR: return x;
    case SCURVE_CONSTANT: return 1.0f;
    case SCURVE_SPHERE: return sqrtf(fmaxf(2.0f * x - x * x, 0.0f));
    case SCURVE_SHARPER: return x * x * x * x;
    case SCURVE_INVSQUARE: return x * (2.0f - x);
    default: return x;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The tree
// ---------------------------------------------------------------------------------------------------------------

#define LEAF_LIMIT_MIN 1500u
#define LEAF_LIMIT_MAX 6000u
#define PAR_CHUNK 16384

typedef struct BuildJob {
    SculptSession* ss;
    const vec3* cen;
    uint32_t* order;
    // frontier ranges of the level-by-level top
    uint32_t (*range)[2];
    int* range_node;
    int range_count;
} BuildJob;

static uint32_t subtree_nodes(uint32_t n, uint32_t limit) {
    if (n <= limit) return 1;
    uint32_t h = n / 2;
    return 1 + subtree_nodes(h, limit) + subtree_nodes(n - h, limit);
}

static inline float cen_axis(const vec3* c, uint32_t t, int axis) { return axis == 0 ? c[t].x : (axis == 1 ? c[t].y : c[t].z); }

// Moves the k-th smallest (by centroid along axis) of order[lo..hi) to k, smaller ones before it (introselect-ish).
static void select_kth(uint32_t* order, uint32_t lo, uint32_t hi, uint32_t k, const vec3* cen, int axis) {
    while (hi - lo > 16) {
        uint32_t mid = lo + (hi - lo) / 2;
        float a = cen_axis(cen, order[lo], axis), b = cen_axis(cen, order[mid], axis), c = cen_axis(cen, order[hi - 1], axis);
        float pivot = a < b ? (b < c ? b : (a < c ? c : a)) : (a < c ? a : (b < c ? c : b));
        uint32_t i = lo, j = hi - 1;
        for (;;) {
            while (cen_axis(cen, order[i], axis) < pivot) i++;
            while (cen_axis(cen, order[j], axis) > pivot) j--;
            if (i >= j) break;
            uint32_t t = order[i];
            order[i] = order[j];
            order[j] = t;
            i++;
            j--;
        }
        uint32_t split = j + 1; // [lo, split) <= pivot <= [split, hi)
        if (split <= lo || split >= hi) return; // never seen; any split still makes a valid tree
        if (k < split) hi = split;
        else lo = split;
    }
    for (uint32_t i = lo + 1; i < hi; i++) { // insertion sort of the small rest
        uint32_t x = order[i];
        float key = cen_axis(cen, x, axis);
        uint32_t j = i;
        while (j > lo && cen_axis(cen, order[j - 1], axis) > key) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = x;
    }
}

static int split_axis(const vec3* cen, const uint32_t* order, uint32_t lo, uint32_t hi) {
    vec3 mn = cen[order[lo]], mx = mn;
    for (uint32_t i = lo + 1; i < hi; i++) {
        vec3 c = cen[order[i]];
        if (c.x < mn.x) mn.x = c.x;
        if (c.y < mn.y) mn.y = c.y;
        if (c.z < mn.z) mn.z = c.z;
        if (c.x > mx.x) mx.x = c.x;
        if (c.y > mx.y) mx.y = c.y;
        if (c.z > mx.z) mx.z = c.z;
    }
    vec3 d = v3_sub(mx, mn);
    return d.x >= d.y && d.x >= d.z ? 0 : (d.y >= d.z ? 1 : 2);
}

// Node `node` over order[lo..hi) with its subtree's nodes from node on (preorder: the left subtree right after it)
static void build_subtree(SculptSession* ss, const vec3* cen, uint32_t* order, uint32_t lo, uint32_t hi, int node, int parent) {
    SculptNode* n = &ss->nodes[node];
    memset(n, 0, sizeof *n);
    n->parent = parent;
    n->child = n->child2 = -1;
    n->range_lo = lo;
    n->range_hi = hi;
    if (hi - lo <= ss->leaf_limit) return;
    uint32_t mid = lo + (hi - lo) / 2;
    select_kth(order, lo, hi, mid, cen, split_axis(cen, order, lo, hi));
    int left = node + 1, right = node + 1 + (int)subtree_nodes(mid - lo, ss->leaf_limit);
    n->child = left;
    n->child2 = right;
    build_subtree(ss, cen, order, lo, mid, left, node);
    build_subtree(ss, cen, order, mid, hi, right, node);
}

static void build_frontier_split(void* arg, int i) {
    BuildJob* j = arg;
    uint32_t lo = j->range[i][0], hi = j->range[i][1];
    uint32_t mid = lo + (hi - lo) / 2;
    select_kth(j->order, lo, hi, mid, j->cen, split_axis(j->cen, j->order, lo, hi));
}

static void build_frontier_subtree(void* arg, int i) {
    BuildJob* j = arg;
    int node = j->range_node[i];
    build_subtree(j->ss, j->cen, j->order, j->range[i][0], j->range[i][1], node, j->ss->nodes[node].parent);
}

typedef struct OwnJob {
    SculptSession* ss;
    const uint32_t* order;
    volatile int32_t* owner; // per vertex: the smallest position (in order) of its triangles
    int* leaves;
    int leaf_count;
    const Mesh* m;
} OwnJob;

static void own_claim(void* arg, int c) {
    OwnJob* j = arg;
    SculptSession* ss = j->ss;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < ss->tri_count ? a + PAR_CHUNK : ss->tri_count;
    for (uint32_t p = a; p < b; p++) {
        uint32_t t = j->order[p];
        for (int k = 0; k < 3; k++) {
            volatile int32_t* o = &j->owner[ss->tri[t][k]];
            int32_t cur = tl_atomic_load(o);
            while ((cur < 0 || cur > (int32_t)p) && !tl_atomic_cas(o, cur, (int32_t)p)) cur = tl_atomic_load(o);
        }
    }
}

static void leaf_fill(void* arg, int i) {
    OwnJob* j = arg;
    SculptSession* ss = j->ss;
    int node = j->leaves[i];
    SculptNode* n = &ss->nodes[node];
    uint32_t lo = n->range_lo, hi = n->range_hi;
    n->tri_count = hi - lo;
    n->tri_cap = n->tri_count + n->tri_count / 4 + 16;
    n->tris = malloc(sizeof *n->tris * n->tri_cap);
    n->vert_cap = n->tri_count + 32;
    n->verts = malloc(sizeof *n->verts * n->vert_cap);
    if (!n->tris || !n->verts) return;
    for (uint32_t p = lo; p < hi; p++) {
        uint32_t t = j->order[p];
        n->tris[p - lo] = t;
        ss->tri_leaf[t] = (uint32_t)node;
        ss->tri_slot[t] = p - lo;
        for (int k = 0; k < 3; k++) {
            uint32_t v = ss->tri[t][k];
            if (j->owner[v] != (int32_t)p) continue;
            if (k > 0 && ss->tri[t][0] == v) continue; // degenerate corner repeated
            if (k > 1 && ss->tri[t][1] == v) continue;
            if (n->vert_count >= n->vert_cap) {
                uint32_t nc = n->vert_cap * 2;
                uint32_t* nv = realloc(n->verts, sizeof *nv * nc);
                if (!nv) return;
                n->verts = nv;
                n->vert_cap = nc;
            }
            ss->vert_leaf[v] = (uint32_t)node;
            ss->vert_slot[v] = n->vert_count;
            n->verts[n->vert_count++] = v;
        }
    }
}

static void free_nodes(SculptSession* ss) {
    for (int i = 0; i < ss->node_count; i++) {
        SculptNode* n = &ss->nodes[i];
        free(n->tris);
        free(n->verts);
        free(n->dverts);
        free(n->dcolor);
        free(n->didx);
    }
    ss->node_count = 0;
}

void sculpt_update_bounds_all(SculptSession* ss);

// Builds the tree over every live triangle (the session's arrays must be set).
bool sculpt_build_tree(SculptSession* ss) {
    free_nodes(ss);
    static uint32_t s_tree_ids;
    ss->tree_id = ++s_tree_ids;
    uint32_t T = ss->tri_count;
    uint32_t live = 0;
    for (uint32_t t = 0; t < T; t++) live += !(ss->tri_dead && ss->tri_dead[t]);
    uint32_t limit = live / 1500;
    ss->leaf_limit = limit < LEAF_LIMIT_MIN ? LEAF_LIMIT_MIN : (limit > LEAF_LIMIT_MAX ? LEAF_LIMIT_MAX : limit);
    uint32_t nn = live ? subtree_nodes(live, ss->leaf_limit) : 1;
    if ((int)nn > ss->node_cap) {
        SculptNode* nodes = realloc(ss->nodes, sizeof *nodes * nn);
        if (!nodes) return false;
        ss->nodes = nodes;
        ss->node_cap = (int)nn;
    }
    uint32_t* order = malloc(sizeof *order * (live ? live : 1));
    vec3* cen = malloc(sizeof *cen * (T ? T : 1));
    volatile int32_t* owner = malloc(sizeof *owner * (ss->m->vert_count ? ss->m->vert_count : 1));
    if (!order || !cen || !owner) {
        free(order);
        free(cen);
        free((void*)owner);
        return false;
    }
    const vec3* co = ss->m->co;
    for (uint32_t t = 0, k = 0; t < T; t++) {
        if (ss->tri_dead && ss->tri_dead[t]) continue;
        order[k++] = t;
        vec3 a = co[ss->tri[t][0]], b = co[ss->tri[t][1]], c = co[ss->tri[t][2]];
        cen[t] = v3((a.x + b.x + c.x) * (1.0f / 3.0f), (a.y + b.y + c.y) * (1.0f / 3.0f), (a.z + b.z + c.z) * (1.0f / 3.0f));
    }
    ss->node_count = (int)nn;
    ss->root = 0;
    // The top levels one level at a time (each level's splits in parallel), then the subtrees in parallel
    BuildJob bj = { ss, cen, order, NULL, NULL, 0 };
    int cap = 256;
    bj.range = malloc(sizeof *bj.range * (size_t)cap);
    bj.range_node = malloc(sizeof *bj.range_node * (size_t)cap);
    uint32_t (*next)[2] = malloc(sizeof *next * (size_t)cap);
    int* next_node = malloc(sizeof *next_node * (size_t)cap);
    bool ok = bj.range && bj.range_node && next && next_node;
    if (ok) {
        bj.range[0][0] = 0;
        bj.range[0][1] = live;
        bj.range_node[0] = 0;
        bj.range_count = 1;
        SculptNode* r = &ss->nodes[0];
        memset(r, 0, sizeof *r);
        r->parent = -1;
        r->child = r->child2 = -1;
        int threads = tl_pool_threads();
        while (bj.range_count < threads * 4 && bj.range_count * 2 <= cap) {
            // split every range bigger than a leaf; the others stay
            int splittable = 0;
            for (int i = 0; i < bj.range_count; i++) splittable += bj.range[i][1] - bj.range[i][0] > ss->leaf_limit;
            if (!splittable) break;
            uint32_t (*sr)[2] = malloc(sizeof *sr * (size_t)splittable);
            int* sidx = malloc(sizeof *sidx * (size_t)splittable);
            if (!sr || !sidx) {
                free(sr);
                free(sidx);
                ok = false;
                break;
            }
            int s = 0;
            for (int i = 0; i < bj.range_count; i++)
                if (bj.range[i][1] - bj.range[i][0] > ss->leaf_limit) {
                    sr[s][0] = bj.range[i][0];
                    sr[s][1] = bj.range[i][1];
                    sidx[s++] = i;
                }
            BuildJob sj = bj;
            sj.range = sr;
            sj.range_count = s;
            if (s > 1) tl_parallel_for(s, build_frontier_split, &sj);
            else build_frontier_split(&sj, 0);
            int nc = 0;
            for (int i = 0, si = 0; i < bj.range_count; i++) {
                uint32_t lo = bj.range[i][0], hi = bj.range[i][1];
                int node = bj.range_node[i];
                if (si < s && sidx[si] == i) {
                    si++;
                    uint32_t mid = lo + (hi - lo) / 2;
                    int left = node + 1, right = node + 1 + (int)subtree_nodes(mid - lo, ss->leaf_limit);
                    SculptNode* n = &ss->nodes[node];
                    n->child = left;
                    n->child2 = right;
                    for (int c = 0; c < 2; c++) {
                        int cn = c ? right : left;
                        SculptNode* ch = &ss->nodes[cn];
                        memset(ch, 0, sizeof *ch);
                        ch->parent = node;
                        ch->child = ch->child2 = -1;
                        next[nc][0] = c ? mid : lo;
                        next[nc][1] = c ? hi : mid;
                        next_node[nc++] = cn;
                    }
                } else {
                    next[nc][0] = lo;
                    next[nc][1] = hi;
                    next_node[nc++] = node;
                }
            }
            free(sr);
            free(sidx);
            memcpy(bj.range, next, sizeof *next * (size_t)nc);
            memcpy(bj.range_node, next_node, sizeof *next_node * (size_t)nc);
            bj.range_count = nc;
        }
        if (ok) {
            if (bj.range_count > 1) tl_parallel_for(bj.range_count, build_frontier_subtree, &bj);
            else build_frontier_subtree(&bj, 0);
        }
    }
    free(bj.range);
    free(bj.range_node);
    free(next);
    free(next_node);
    // Leaves: their triangles and the vertices they own (the leaf of a vertex's first triangle in the order)
    int leaves = 0;
    int* leaf_list = ok ? malloc(sizeof *leaf_list * (size_t)ss->node_count) : NULL;
    if (leaf_list) {
        for (int i = 0; i < ss->node_count; i++)
            if (ss->nodes[i].child < 0) leaf_list[leaves++] = i;
        for (uint32_t v = 0; v < ss->m->vert_count; v++) owner[v] = -1;
        OwnJob oj = { ss, order, owner, leaf_list, leaves, ss->m };
        int chunks = (int)((live + PAR_CHUNK - 1) / PAR_CHUNK);
        if (chunks > 1) tl_parallel_for(chunks, own_claim, &oj);
        else if (chunks) own_claim(&oj, 0);
        for (uint32_t v = 0; v < ss->m->vert_count; v++) ss->vert_leaf[v] = UINT32_MAX;
        if (leaves > 1) tl_parallel_for(leaves, leaf_fill, &oj);
        else if (leaves) leaf_fill(&oj, 0);
        for (int i = 0; i < leaves; i++) {
            SculptNode* n = &ss->nodes[leaf_list[i]];
            if (!n->tris || !n->verts) ok = false;
            n->flags = SNF_REBUILD | SNF_REDRAW;
            n->draw_serial = n->list_serial = 1;
        }
    } else {
        ok = false;
    }
    free(leaf_list);
    free(order);
    free(cen);
    free((void*)owner);
    if (ok) sculpt_update_bounds_all(ss);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// Adjacency, normals, bounds
// ---------------------------------------------------------------------------------------------------------------

typedef struct AdjJob {
    SculptSession* ss;
    const Mesh* m;
    uint32_t* fill;
} AdjJob;

static void adj_count_vt(void* arg, int c) {
    AdjJob* j = arg;
    SculptSession* ss = j->ss;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < ss->tri_count ? a + PAR_CHUNK : ss->tri_count;
    for (uint32_t t = a; t < b; t++)
        for (int k = 0; k < 3; k++) tl_atomic_add((volatile int32_t*)&ss->vt_start[ss->tri[t][k] + 1], 1);
}

static void adj_fill_vt(void* arg, int c) {
    AdjJob* j = arg;
    SculptSession* ss = j->ss;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < ss->tri_count ? a + PAR_CHUNK : ss->tri_count;
    for (uint32_t t = a; t < b; t++)
        for (int k = 0; k < 3; k++) {
            uint32_t v = ss->tri[t][k];
            uint32_t slot = (uint32_t)tl_atomic_add((volatile int32_t*)&j->fill[v], 1) - 1;
            ss->vt[slot] = t;
        }
}

static void sort_u32(uint32_t* a, uint32_t n) {
    for (uint32_t i = 1; i < n; i++) {
        uint32_t x = a[i], k = i;
        while (k > 0 && a[k - 1] > x) {
            a[k] = a[k - 1];
            k--;
        }
        a[k] = x;
    }
}

static void adj_sort_vt(void* arg, int c) {
    AdjJob* j = arg;
    SculptSession* ss = j->ss;
    uint32_t nv = j->m->vert_count;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < nv ? a + PAR_CHUNK : nv;
    for (uint32_t v = a; v < b; v++) sort_u32(ss->vt + ss->vt_start[v], ss->vt_start[v + 1] - ss->vt_start[v]);
}

// Neighbors from the faces' edges (with repeats: an edge of two faces twice), then sorted and made unique per vertex;
// an edge seen once is a boundary.
static void adj_count_vv(void* arg, int c) {
    AdjJob* j = arg;
    const Mesh* m = j->m;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < m->face_count ? a + PAR_CHUNK : m->face_count;
    for (uint32_t f = a; f < b; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t u = m->loops[s + i], w = m->loops[s + (i + 1) % n];
            if (u == w) continue;
            tl_atomic_add((volatile int32_t*)&j->ss->vv_start[u + 1], 1);
            tl_atomic_add((volatile int32_t*)&j->ss->vv_start[w + 1], 1);
        }
    }
}

static void adj_fill_vv(void* arg, int c) {
    AdjJob* j = arg;
    const Mesh* m = j->m;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < m->face_count ? a + PAR_CHUNK : m->face_count;
    for (uint32_t f = a; f < b; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t u = m->loops[s + i], w = m->loops[s + (i + 1) % n];
            if (u == w) continue;
            j->ss->vv[(uint32_t)tl_atomic_add((volatile int32_t*)&j->fill[u], 1) - 1] = w;
            j->ss->vv[(uint32_t)tl_atomic_add((volatile int32_t*)&j->fill[w], 1) - 1] = u;
        }
    }
}

// Per vertex: sorted, the repeats counted (boundary flags), then the unique count into fill[v]
static void adj_unique_vv(void* arg, int c) {
    AdjJob* j = arg;
    SculptSession* ss = j->ss;
    uint32_t nv = j->m->vert_count;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < nv ? a + PAR_CHUNK : nv;
    for (uint32_t v = a; v < b; v++) {
        uint32_t* l = ss->vv + ss->vv_start[v];
        uint32_t n = ss->vv_start[v + 1] - ss->vv_start[v];
        sort_u32(l, n);
        uint32_t u = 0, bnd = 0;
        for (uint32_t i = 0; i < n;) {
            uint32_t k = i;
            while (k < n && l[k] == l[i]) k++;
            if (k - i == 1) bnd++;
            l[u++] = l[i];
            i = k;
        }
        uint8_t f = 0;
        if (bnd) f |= SVF_BOUNDARY;
        if (bnd && u <= 2) f |= SVF_CORNER;
        if (n == 0) f |= SVF_DEAD;
        ss->vflag[v] = (uint8_t)((ss->vflag[v] & ~(SVF_BOUNDARY | SVF_CORNER | SVF_DEAD)) | f);
        j->fill[v] = u;
    }
}

static bool build_adjacency(SculptSession* ss) {
    const Mesh* m = ss->m;
    uint32_t nv = m->vert_count;
    free(ss->vt_start);
    free(ss->vt);
    free(ss->vv_start);
    free(ss->vv);
    ss->vt_start = calloc((size_t)nv + 1, sizeof *ss->vt_start);
    ss->vv_start = calloc((size_t)nv + 1, sizeof *ss->vv_start);
    ss->vt = malloc(sizeof *ss->vt * ((size_t)ss->tri_count * 3 + 1));
    ss->vv = malloc(sizeof *ss->vv * ((size_t)m->loop_count * 2 + 1));
    uint32_t* fill = malloc(sizeof *fill * (nv ? nv : 1));
    if (!ss->vt_start || !ss->vv_start || !ss->vt || !ss->vv || !fill) {
        free(fill);
        return false;
    }
    AdjJob j = { ss, m, fill };
    int tc = (int)((ss->tri_count + PAR_CHUNK - 1) / PAR_CHUNK), fc = (int)((m->face_count + PAR_CHUNK - 1) / PAR_CHUNK);
    int vc = (int)((nv + PAR_CHUNK - 1) / PAR_CHUNK);
#define RUN(n, fn) do { if ((n) > 1) tl_parallel_for((n), (fn), &j); else if (n) (fn)(&j, 0); } while (0)
    RUN(tc, adj_count_vt);
    for (uint32_t v = 0; v < nv; v++) ss->vt_start[v + 1] += ss->vt_start[v];
    memcpy(fill, ss->vt_start, sizeof *fill * nv);
    RUN(tc, adj_fill_vt);
    RUN(vc, adj_sort_vt);
    RUN(fc, adj_count_vv);
    for (uint32_t v = 0; v < nv; v++) ss->vv_start[v + 1] += ss->vv_start[v];
    memcpy(fill, ss->vv_start, sizeof *fill * nv);
    RUN(fc, adj_fill_vv);
    RUN(vc, adj_unique_vv);
#undef RUN
    // compact the unique neighbors
    uint32_t w = 0;
    for (uint32_t v = 0; v < nv; v++) {
        uint32_t s = ss->vv_start[v], n = fill[v];
        memmove(ss->vv + w, ss->vv + s, sizeof *ss->vv * n);
        ss->vv_start[v] = w;
        w += n;
    }
    ss->vv_start[nv] = w;
    free(fill);
    return true;
}

uint32_t sculpt_vert_neighbors(const SculptSession* ss, uint32_t v, uint32_t* out, uint32_t cap) {
    if (!ss->dyntopo) {
        uint32_t s = ss->vv_start[v], n = ss->vv_start[v + 1] - s;
        if (n > cap) n = cap;
        memcpy(out, ss->vv + s, sizeof *out * n);
        return n;
    }
    uint32_t n = 0;
    for (uint32_t c = ss->vert_corner[v]; c != UINT32_MAX; c = ss->corner_next[c]) {
        uint32_t t = c / 3, k = c % 3;
        uint32_t o[2] = { ss->tri[t][(k + 1) % 3], ss->tri[t][(k + 2) % 3] };
        for (int i = 0; i < 2; i++) {
            bool seen = false;
            for (uint32_t q = 0; q < n && !seen; q++) seen = out[q] == o[i];
            if (!seen && n < cap) out[n++] = o[i];
        }
    }
    return n;
}

uint32_t sculpt_vert_tris(const SculptSession* ss, uint32_t v, uint32_t* out, uint32_t cap) {
    if (!ss->dyntopo) {
        uint32_t s = ss->vt_start[v], n = ss->vt_start[v + 1] - s;
        if (n > cap) n = cap;
        memcpy(out, ss->vt + s, sizeof *out * n);
        return n;
    }
    uint32_t n = 0;
    for (uint32_t c = ss->vert_corner[v]; c != UINT32_MAX && n < cap; c = ss->corner_next[c]) out[n++] = c / 3;
    return n;
}

bool sculpt_vert_visible(const SculptSession* ss, uint32_t v) {
    const uint8_t* hide = sculpt_hide(ss->m);
    if (!hide) return true;
    uint32_t tris[64];
    uint32_t n = sculpt_vert_tris(ss, v, tris, 64);
    for (uint32_t i = 0; i < n; i++)
        if (!hide[ss->tri_face[tris[i]]]) return true;
    return n == 0;
}

int32_t sculpt_vert_fset(const SculptSession* ss, uint32_t v) {
    const int32_t* fs = sculpt_fsets(ss->m);
    if (!fs) return 1;
    uint32_t t;
    if (sculpt_vert_tris(ss, v, &t, 1) == 0) return 1;
    return fs[ss->tri_face[t]];
}

static inline vec3 tri_normal_raw(const vec3* co, const uint32_t* t) {
    vec3 a = co[t[0]], b = co[t[1]], c = co[t[2]];
    return v3_cross(v3_sub(b, a), v3_sub(c, a));
}

static vec3 vert_normal(const SculptSession* ss, uint32_t v) {
    vec3 n = v3(0, 0, 0);
    if (!ss->dyntopo) {
        for (uint32_t i = ss->vt_start[v]; i < ss->vt_start[v + 1]; i++) n = v3_add(n, ss->tri_nor[ss->vt[i]]);
    } else {
        for (uint32_t c = ss->vert_corner[v]; c != UINT32_MAX; c = ss->corner_next[c]) n = v3_add(n, ss->tri_nor[c / 3]);
    }
    float l = v3_len(n);
    return l > 1e-30f ? v3_scale(n, 1.0f / l) : v3(0, 0, 1);
}

typedef struct UpdJob {
    SculptSession* ss;
    int* leaves;
    int count;
    uint8_t* redraw; // per node: needs a redraw (set by neighbors' vertices)
} UpdJob;

static void upd_tri_normals(void* arg, int i) {
    UpdJob* j = arg;
    SculptSession* ss = j->ss;
    SculptNode* n = &ss->nodes[j->leaves[i]];
    if (!(n->flags & SNF_NORMALS)) return;
    const vec3* co = ss->m->co;
    for (uint32_t k = 0; k < n->tri_count; k++) {
        uint32_t t = n->tris[k];
        ss->tri_nor[t] = tri_normal_raw(co, ss->tri[t]);
    }
}

static void upd_vert_normals(void* arg, int i) {
    UpdJob* j = arg;
    SculptSession* ss = j->ss;
    int li = j->leaves[i];
    SculptNode* n = &ss->nodes[li];
    if (!(n->flags & SNF_NORMALS)) return;
    // every vertex of its (visible) triangles once: the draw lists have them. A vertex other leaves draw too has them
    // redrawn when its normal changed.
    if (n->dlists != n->list_serial) sculpt_node_draw_lists(ss, li);
    for (uint32_t k = 0; k < n->dvert_count; k++) {
        uint32_t v = n->dverts[k];
        vec3 nn = vert_normal(ss, v);
        vec3 old = ss->vnor[v];
        ss->vnor[v] = nn;
        if (!(ss->dyntopo || (ss->vflag[v] & SVF_SHARED)) || (old.x == nn.x && old.y == nn.y && old.z == nn.z)) continue;
        if (!ss->dyntopo) {
            for (uint32_t q = ss->vt_start[v]; q < ss->vt_start[v + 1]; q++) {
                uint32_t l = ss->tri_leaf[ss->vt[q]];
                if (l != (uint32_t)li) j->redraw[l] = 1;
            }
        } else {
            for (uint32_t q = ss->vert_corner[v]; q != UINT32_MAX; q = ss->corner_next[q]) {
                uint32_t l = ss->tri_leaf[q / 3];
                if (l != (uint32_t)li && l < (uint32_t)ss->node_count) j->redraw[l] = 1;
            }
        }
    }
}

void sculpt_leaf_bounds(SculptSession* ss, SculptNode* n) {
    const vec3* co = ss->m->co;
    vec3 mn = v3(1e30f, 1e30f, 1e30f), mx = v3(-1e30f, -1e30f, -1e30f);
    for (uint32_t k = 0; k < n->tri_count; k++) {
        const uint32_t* t = ss->tri[n->tris[k]];
        for (int c = 0; c < 3; c++) {
            vec3 p = co[t[c]];
            if (p.x < mn.x) mn.x = p.x;
            if (p.y < mn.y) mn.y = p.y;
            if (p.z < mn.z) mn.z = p.z;
            if (p.x > mx.x) mx.x = p.x;
            if (p.y > mx.y) mx.y = p.y;
            if (p.z > mx.z) mx.z = p.z;
        }
    }
    for (uint32_t k = 0; k < n->vert_count; k++) { // its own vertices too (dyntopo may move their triangles away)
        vec3 p = co[n->verts[k]];
        mn = v3_min(mn, p);
        mx = v3_max(mx, p);
    }
    if (n->tri_count == 0 && n->vert_count == 0) mn = mx = v3(0, 0, 0);
    n->bmin = mn;
    n->bmax = mx;
}

static void upd_bounds(void* arg, int i) {
    UpdJob* j = arg;
    SculptNode* n = &j->ss->nodes[j->leaves[i]];
    if (n->flags & (SNF_BOUNDS | SNF_REBUILD)) sculpt_leaf_bounds(j->ss, n);
}

void sculpt_inner_bounds(SculptSession* ss, int node) {
    SculptNode* n = &ss->nodes[node];
    if (n->child < 0) return;
    SculptNode* a = &ss->nodes[n->child];
    SculptNode* b = &ss->nodes[n->child2];
    bool ea = sculpt_node_leaf(a) && a->tri_count == 0, eb = sculpt_node_leaf(b) && b->tri_count == 0;
    if (ea && !eb) {
        n->bmin = b->bmin, n->bmax = b->bmax;
    } else if (eb && !ea) {
        n->bmin = a->bmin, n->bmax = a->bmax;
    } else {
        n->bmin = v3_min(a->bmin, b->bmin);
        n->bmax = v3_max(a->bmax, b->bmax);
    }
}

void sculpt_update_bounds_all(SculptSession* ss) {
    int* leaves = malloc(sizeof *leaves * (size_t)(ss->node_count ? ss->node_count : 1));
    if (!leaves) return;
    int n = 0;
    for (int i = 0; i < ss->node_count; i++)
        if (ss->nodes[i].child < 0) {
            ss->nodes[i].flags |= SNF_BOUNDS;
            leaves[n++] = i;
        }
    UpdJob j = { ss, leaves, n, NULL };
    if (n > 1) tl_parallel_for(n, upd_bounds, &j);
    else if (n) upd_bounds(&j, 0);
    for (int i = ss->node_count - 1; i >= 0; i--) sculpt_inner_bounds(ss, i); // preorder: children after their parent
    for (int i = 0; i < n; i++) ss->nodes[leaves[i]].flags &= ~SNF_BOUNDS;
    free(leaves);
}

void sculpt_update(SculptSession* ss) {
    if (!ss || !ss->node_count) return;
    int* leaves = malloc(sizeof *leaves * (size_t)ss->node_count);
    uint8_t* redraw = calloc((size_t)ss->node_count, 1);
    if (!leaves || !redraw) {
        free(leaves);
        free(redraw);
        return;
    }
    int n = 0;
    bool normals = false, bounds = false;
    for (int i = 0; i < ss->node_count; i++) {
        SculptNode* nd = &ss->nodes[i];
        if (nd->child >= 0 || !(nd->flags & (SNF_REDRAW | SNF_REBUILD | SNF_NORMALS | SNF_BOUNDS))) continue;
        leaves[n++] = i;
        normals |= (nd->flags & SNF_NORMALS) != 0;
        bounds |= (nd->flags & (SNF_BOUNDS | SNF_REBUILD)) != 0;
    }
    if (n) {
        UpdJob j = { ss, leaves, n, redraw };
        bool par = n >= 12; // waking the pool costs more than a few leaves' work
        if (normals) {
            if (par) {
                tl_parallel_for(n, upd_tri_normals, &j);
                tl_parallel_for(n, upd_vert_normals, &j);
            } else {
                for (int i = 0; i < n; i++) upd_tri_normals(&j, i);
                for (int i = 0; i < n; i++) upd_vert_normals(&j, i);
            }
        }
        if (bounds) {
            if (par) tl_parallel_for(n, upd_bounds, &j);
            else for (int i = 0; i < n; i++) upd_bounds(&j, i);
            // the ancestors of the changed leaves (preorder: parents before children, so walk up)
            for (int i = 0; i < n; i++)
                for (int p = ss->nodes[leaves[i]].parent; p >= 0; p = ss->nodes[p].parent) sculpt_inner_bounds(ss, p);
        }
        for (int i = 0; i < n; i++) {
            SculptNode* nd = &ss->nodes[leaves[i]];
            if (nd->flags & (SNF_REDRAW | SNF_NORMALS)) nd->draw_serial++;
            if (nd->flags & SNF_REBUILD) {
                nd->list_serial++;
                nd->draw_serial++;
            }
            nd->flags &= SNF_STROKE;
            redraw[leaves[i]] = 0; // redrawn already
        }
        for (int i = 0; i < ss->node_count; i++)
            if (redraw[i] && ss->nodes[i].child < 0) ss->nodes[i].draw_serial++;
        ss->serial++;
    }
    free(leaves);
    free(redraw);
}

void sculpt_mark_all(SculptSession* ss, uint32_t flags) {
    for (int i = 0; i < ss->node_count; i++)
        if (ss->nodes[i].child < 0) ss->nodes[i].flags |= flags;
}

void sculpt_mark_verts(SculptSession* ss, const uint32_t* verts, uint32_t n, uint32_t flags) {
    for (uint32_t i = 0; i < n; i++) {
        uint32_t l = ss->vert_leaf[verts[i]];
        if (l < (uint32_t)ss->node_count) ss->nodes[l].flags |= flags;
    }
}

uint32_t sculpt_visible_tris(const SculptSession* ss) {
    const uint8_t* hide = sculpt_hide(ss->m);
    uint32_t n = 0;
    for (uint32_t t = 0; t < ss->tri_count; t++)
        if (!(ss->tri_dead && ss->tri_dead[t]) && !(hide && hide[ss->tri_face[t]])) n++;
    return n;
}

// ---------------------------------------------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------------------------------------------

static bool box_sphere(vec3 mn, vec3 mx, vec3 c, float r) {
    float d = 0.0f, e;
    if (c.x < mn.x) e = mn.x - c.x, d += e * e;
    else if (c.x > mx.x) e = c.x - mx.x, d += e * e;
    if (c.y < mn.y) e = mn.y - c.y, d += e * e;
    else if (c.y > mx.y) e = c.y - mx.y, d += e * e;
    if (c.z < mn.z) e = mn.z - c.z, d += e * e;
    else if (c.z > mx.z) e = c.z - mx.z, d += e * e;
    return d <= r * r;
}

// The infinite line c + t d against the box grown by r (conservative test for the projected falloff)
static bool box_line(vec3 mn, vec3 mx, vec3 c, vec3 d, float r) {
    float t0 = -1e30f, t1 = 1e30f;
    float o[3] = { c.x, c.y, c.z }, dd[3] = { d.x, d.y, d.z }, lo[3] = { mn.x - r, mn.y - r, mn.z - r },
          hi[3] = { mx.x + r, mx.y + r, mx.z + r };
    for (int a = 0; a < 3; a++) {
        if (fabsf(dd[a]) < 1e-12f) {
            if (o[a] < lo[a] || o[a] > hi[a]) return false;
            continue;
        }
        float inv = 1.0f / dd[a], ta = (lo[a] - o[a]) * inv, tb = (hi[a] - o[a]) * inv;
        if (ta > tb) {
            float x = ta;
            ta = tb;
            tb = x;
        }
        if (ta > t0) t0 = ta;
        if (tb < t1) t1 = tb;
        if (t0 > t1) return false;
    }
    return true;
}

int sculpt_nodes_in_sphere(const SculptSession* ss, vec3 center, float radius, const vec3* dir, int* out, int cap) {
    if (!ss->node_count) return 0;
    int stack[128], sp = 0, n = 0;
    stack[sp++] = ss->root;
    while (sp) {
        int i = stack[--sp];
        const SculptNode* nd = &ss->nodes[i];
        if (nd->child < 0 && nd->tri_count == 0) continue;
        bool in = dir ? box_line(nd->bmin, nd->bmax, center, *dir, radius) : box_sphere(nd->bmin, nd->bmax, center, radius);
        if (!in) continue;
        if (nd->child < 0) {
            if (n < cap) out[n] = i;
            n++;
            if (n > cap) return cap + 1;
        } else if (sp + 2 <= 128) {
            stack[sp++] = nd->child2;
            stack[sp++] = nd->child;
        }
    }
    // in node order (deterministic sums)
    for (int a = 1; a < n; a++) {
        int x = out[a], b = a;
        while (b > 0 && out[b - 1] > x) {
            out[b] = out[b - 1];
            b--;
        }
        out[b] = x;
    }
    return n;
}

static bool ray_box(vec3 ro, vec3 inv, vec3 mn, vec3 mx, float tmax, float* tnear) {
    float t1 = (mn.x - ro.x) * inv.x, t2 = (mx.x - ro.x) * inv.x;
    float tmin = t1 < t2 ? t1 : t2, tmx = t1 < t2 ? t2 : t1;
    t1 = (mn.y - ro.y) * inv.y, t2 = (mx.y - ro.y) * inv.y;
    tmin = fmaxf(tmin, t1 < t2 ? t1 : t2);
    tmx = fminf(tmx, t1 < t2 ? t2 : t1);
    t1 = (mn.z - ro.z) * inv.z, t2 = (mx.z - ro.z) * inv.z;
    tmin = fmaxf(tmin, t1 < t2 ? t1 : t2);
    tmx = fminf(tmx, t1 < t2 ? t2 : t1);
    *tnear = tmin;
    return tmx >= fmaxf(tmin, 0.0f) && tmin <= tmax;
}

static float ray_tri(vec3 ro, vec3 rd, vec3 a, vec3 b, vec3 c) {
    vec3 e1 = v3_sub(b, a), e2 = v3_sub(c, a), p = v3_cross(rd, e2);
    float det = v3_dot(e1, p);
    if (fabsf(det) < 1e-20f) return -1.0f;
    float inv = 1.0f / det;
    vec3 s = v3_sub(ro, a);
    float u = v3_dot(s, p) * inv;
    if (u < 0.0f || u > 1.0f) return -1.0f;
    vec3 q = v3_cross(s, e1);
    float w = v3_dot(rd, q) * inv;
    if (w < 0.0f || u + w > 1.0f) return -1.0f;
    float t = v3_dot(e2, q) * inv;
    return t > 0.0f ? t : -1.0f;
}

float sculpt_raycast(const SculptSession* ss, vec3 ro, vec3 rd, vec3* hit, vec3* normal, uint32_t* tri, bool original) {
    if (!ss->node_count) return -1.0f;
    const vec3* co = original && ss->orig_co ? ss->orig_co : ss->m->co;
    const uint8_t* hide = sculpt_hide(ss->m);
    vec3 inv = v3(1.0f / (fabsf(rd.x) > 1e-20f ? rd.x : 1e-20f), 1.0f / (fabsf(rd.y) > 1e-20f ? rd.y : 1e-20f),
                  1.0f / (fabsf(rd.z) > 1e-20f ? rd.z : 1e-20f));
    float best = 1e30f;
    uint32_t bt = UINT32_MAX;
    int stack[128], sp = 0;
    stack[sp++] = ss->root;
    while (sp) {
        int i = stack[--sp];
        const SculptNode* nd = &ss->nodes[i];
        float tn;
        if (!ray_box(ro, inv, nd->bmin, nd->bmax, best, &tn)) continue;
        if (nd->child >= 0) {
            if (sp + 2 <= 128) {
                stack[sp++] = nd->child2;
                stack[sp++] = nd->child;
            }
            continue;
        }
        for (uint32_t k = 0; k < nd->tri_count; k++) {
            uint32_t t = nd->tris[k];
            if (hide && hide[ss->tri_face[t]]) continue;
            const uint32_t* tv = ss->tri[t];
            float d = ray_tri(ro, rd, co[tv[0]], co[tv[1]], co[tv[2]]);
            if (d > 0.0f && d < best) {
                best = d;
                bt = t;
            }
        }
    }
    if (bt == UINT32_MAX) return -1.0f;
    if (hit) *hit = v3_add(ro, v3_scale(rd, best));
    if (normal) *normal = v3_norm(tri_normal_raw(co, ss->tri[bt]));
    if (tri) *tri = bt;
    return best;
}

uint32_t sculpt_tri_nearest_vert(const SculptSession* ss, uint32_t tri, vec3 p) {
    const uint32_t* t = ss->tri[tri];
    uint32_t best = t[0];
    float bd = 1e30f;
    for (int k = 0; k < 3; k++) {
        vec3 d = v3_sub(ss->m->co[t[k]], p);
        float l = v3_dot(d, d);
        if (l < bd) {
            bd = l;
            best = t[k];
        }
    }
    return best;
}

void sculpt_node_save_orig(SculptSession* ss, int node) {
    SculptNode* n = &ss->nodes[node];
    if (n->stroke == ss->stroke) return;
    n->stroke = ss->stroke;
    n->flags |= SNF_STROKE;
    const vec3* co = ss->m->co;
    const float* mask = sculpt_mask(ss->m);
    for (uint32_t k = 0; k < n->vert_count; k++) {
        uint32_t v = n->verts[k];
        ss->orig_co[v] = co[v];
        ss->orig_no[v] = ss->vnor[v];
        ss->orig_mask[v] = mask ? mask[v] : 0.0f;
        ss->layer[v] = 0.0f;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Draw lists
// ---------------------------------------------------------------------------------------------------------------

static inline uint32_t mix32(uint64_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdull;
    k ^= k >> 33;
    return (uint32_t)k;
}

void sculpt_node_draw_lists(SculptSession* ss, int node) {
    SculptNode* n = &ss->nodes[node];
    if (n->child >= 0 || n->dlists == n->list_serial) return;
    const Mesh* m = ss->m;
    const int32_t* fs = sculpt_fsets(m);
    const uint8_t* hide = sculpt_hide(m);
    int seed = m->sd ? m->sd->fset_seed : 0, def = m->sd ? m->sd->fset_default : 1;
    uint32_t corners = n->tri_count * 3;
    uint32_t cap = 64;
    while (cap < corners * 2) cap *= 2;
    uint64_t* keys = malloc(sizeof *keys * cap);
    uint32_t* vals = malloc(sizeof *vals * cap);
    uint32_t* dverts = malloc(sizeof *dverts * (corners ? corners : 1));
    uint32_t* dcolor = malloc(sizeof *dcolor * (corners ? corners : 1));
    uint32_t* didx = malloc(sizeof *didx * (corners ? corners : 1));
    if (!keys || !vals || !dverts || !dcolor || !didx) {
        free(keys), free(vals), free(dverts), free(dcolor), free(didx);
        return;
    }
    for (uint32_t i = 0; i < cap; i++) keys[i] = UINT64_MAX;
    uint32_t nv = 0, ni = 0;
    int32_t last_fs = INT32_MIN;
    uint32_t last_word = 0;
    for (uint32_t k = 0; k < n->tri_count; k++) {
        uint32_t t = n->tris[k], f = ss->tri_face[t];
        if (hide && hide[f]) continue;
        int32_t s = fs ? fs[f] : 1;
        bool flat = !(m->fflag && f < m->face_count && (m->fflag[f] & MESH_FACE_SMOOTH));
        if (ss->dyntopo) flat = !(m->fflag && f < m->face_count && (m->fflag[f] & MESH_FACE_SMOOTH));
        uint32_t word;
        if (s == last_fs) {
            word = last_word & 0xffffffu;
        } else {
            word = 0xffffffu;
            if (s != def) {
                float rgb[3];
                sculpt_fset_color(s, seed, rgb);
                word = (uint32_t)(rgb[0] * 255.0f + 0.5f) | ((uint32_t)(rgb[1] * 255.0f + 0.5f) << 8) |
                       ((uint32_t)(rgb[2] * 255.0f + 0.5f) << 16);
            }
            last_fs = s;
            last_word = word;
        }
        word |= flat ? 1u << 24 : 0u;
        for (int c = 0; c < 3; c++) {
            uint32_t v = ss->tri[t][c];
            uint64_t key = ((uint64_t)word << 32) | v;
            uint32_t h = mix32(key) & (cap - 1);
            while (keys[h] != UINT64_MAX && keys[h] != key) h = (h + 1) & (cap - 1);
            if (keys[h] == UINT64_MAX) {
                keys[h] = key;
                vals[h] = nv;
                dverts[nv] = v;
                dcolor[nv] = word;
                nv++;
            }
            didx[ni++] = vals[h];
        }
    }
    free(keys);
    free(vals);
    free(n->dverts);
    free(n->dcolor);
    free(n->didx);
    n->dverts = dverts;
    n->dcolor = dcolor;
    n->didx = didx;
    n->dvert_count = nv;
    n->didx_count = ni;
    n->dlists = n->list_serial;
}

// ---------------------------------------------------------------------------------------------------------------
// The session
// ---------------------------------------------------------------------------------------------------------------

// The triangles of the faces (the mesh's own triangulation when its render vertices follow the loops)
static bool session_tris(SculptSession* ss) {
    Mesh* m = ss->m;
    uint32_t T = 0;
    for (uint32_t f = 0; f < m->face_count; f++) T += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
    ss->tri_cap = T + 16;
    if (!ss->tri_alias) free(ss->tri);
    ss->tri_alias = false;
    free(ss->tri_face);
    free(ss->tri_leaf);
    free(ss->tri_slot);
    free(ss->tri_nor);
    ss->tri = malloc(sizeof *ss->tri * ss->tri_cap);
    ss->tri_face = malloc(sizeof *ss->tri_face * ss->tri_cap);
    ss->tri_leaf = malloc(sizeof *ss->tri_leaf * ss->tri_cap);
    ss->tri_slot = malloc(sizeof *ss->tri_slot * ss->tri_cap);
    ss->tri_nor = malloc(sizeof *ss->tri_nor * ss->tri_cap);
    if (!ss->tri || !ss->tri_face || !ss->tri_leaf || !ss->tri_slot || !ss->tri_nor) return false;
    bool packed = m->tri_count == T && m->rindex_count == 3 * T && m->tri_face;
    for (uint32_t f = 0, sum = 0; packed && f < m->face_count; f++) {
        packed = m->face_start[f] == sum;
        sum += m->face_size[f];
    }
    if (packed) {
        for (uint32_t t = 0; t < T; t++) {
            for (int k = 0; k < 3; k++) ss->tri[t][k] = m->loops[m->rindices[3 * t + k]];
            ss->tri_face[t] = m->tri_face[t];
        }
    } else {
        uint32_t t = 0, buf[3 * 64];
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t n = m->face_size[f], s = m->face_start[f];
            if (n < 3) continue;
            uint32_t* out = n <= 66 ? buf : malloc(sizeof *out * 3 * (n - 2));
            if (!out) return false;
            mesh_face_triangles(m, f, 0, out);
            for (uint32_t i = 0; i < n - 2; i++, t++) {
                for (int k = 0; k < 3; k++) ss->tri[t][k] = m->loops[s + out[3 * i + k]];
                ss->tri_face[t] = f;
            }
            if (out != buf) free(out);
        }
    }
    ss->tri_count = T;
    return true;
}

bool sculpt_session_verts(SculptSession* ss, uint32_t cap) {
    ss->vert_cap = cap ? cap : 1;
    void** arrs[] = { (void**)&ss->vert_leaf, (void**)&ss->vert_slot, (void**)&ss->vnor, (void**)&ss->vflag,
                      (void**)&ss->orig_co, (void**)&ss->orig_no, (void**)&ss->orig_mask, (void**)&ss->layer };
    size_t sizes[] = { 4, 4, sizeof(vec3), 1, sizeof(vec3), sizeof(vec3), 4, 4 };
    for (int i = 0; i < 8; i++) {
        void* p = realloc(*arrs[i], sizes[i] * ss->vert_cap);
        if (!p) return false;
        *arrs[i] = p;
    }
    return true;
}

typedef struct NrmJob {
    SculptSession* ss;
} NrmJob;

static void all_tri_normals(void* arg, int c) {
    SculptSession* ss = ((NrmJob*)arg)->ss;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < ss->tri_count ? a + PAR_CHUNK : ss->tri_count;
    for (uint32_t t = a; t < b; t++) ss->tri_nor[t] = tri_normal_raw(ss->m->co, ss->tri[t]);
}

static void all_vert_normals(void* arg, int c) {
    SculptSession* ss = ((NrmJob*)arg)->ss;
    uint32_t nv = ss->m->vert_count;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < nv ? a + PAR_CHUNK : nv;
    for (uint32_t v = a; v < b; v++) ss->vnor[v] = vert_normal(ss, v);
}

void sculpt_all_normals(SculptSession* ss) {
    NrmJob j = { ss };
    int tc = (int)((ss->tri_count + PAR_CHUNK - 1) / PAR_CHUNK), vc = (int)((ss->m->vert_count + PAR_CHUNK - 1) / PAR_CHUNK);
    if (tc > 1) tl_parallel_for(tc, all_tri_normals, &j);
    else if (tc) all_tri_normals(&j, 0);
    if (vc > 1) tl_parallel_for(vc, all_vert_normals, &j);
    else if (vc) all_vert_normals(&j, 0);
}

// The face sets' boundary flags of the vertices of the given leaves (all when NULL)
typedef struct FlagJob {
    SculptSession* ss;
    const int32_t* fs;
    const uint8_t* hide;
} FlagJob;

static void face_flags_chunk(void* arg, int c) {
    FlagJob* j = arg;
    SculptSession* ss = j->ss;
    uint32_t nv = ss->m->vert_count;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < nv ? a + PAR_CHUNK : nv;
    uint32_t tris[64];
    for (uint32_t v = a; v < b; v++) {
        bool bnd = false, hidden = false;
        if (j->fs || j->hide) {
            uint32_t n = sculpt_vert_tris(ss, v, tris, 64);
            if (j->fs)
                for (uint32_t i = 1; i < n && !bnd; i++) bnd = j->fs[ss->tri_face[tris[i]]] != j->fs[ss->tri_face[tris[0]]];
            if (j->hide && n) {
                hidden = true;
                for (uint32_t i = 0; i < n && hidden; i++) hidden = j->hide[ss->tri_face[tris[i]]] != 0;
            }
        }
        uint8_t f = (uint8_t)(ss->vflag[v] & ~(SVF_FSET_BOUNDARY | SVF_HIDDEN));
        ss->vflag[v] = (uint8_t)(f | (bnd ? SVF_FSET_BOUNDARY : 0) | (hidden ? SVF_HIDDEN : 0));
    }
}

// The vertex flags that come from the faces: face set boundaries, hidden vertices (every face hidden)
void sculpt_fset_boundaries(SculptSession* ss) {
    FlagJob j = { ss, sculpt_fsets(ss->m), sculpt_hide(ss->m) };
    int chunks = (int)((ss->m->vert_count + PAR_CHUNK - 1) / PAR_CHUNK);
    if (chunks > 1) tl_parallel_for(chunks, face_flags_chunk, &j);
    else if (chunks) face_flags_chunk(&j, 0);
}

// Sorts the mesh's faces and vertices along a tree of its faces: the faces of a leaf next to each other, a vertex
// where its first face is. Every per-face, per-loop and per-vertex array follows.
// The mesh's order is already coherent (a grid or primitive made in order, or a mesh this reordered and saved): the
// faces of a sample use close vertex numbers, and consecutive faces too. Then reordering would only cost time.
static bool mesh_order_coherent(const Mesh* m) {
    uint32_t nf = m->face_count, step = nf > 65536 ? nf / 65536 : 1, n = 0, ok = 0;
    const uint32_t far = 16384;
    for (uint32_t f = 0; f + 1 < nf; f += step) {
        uint32_t lo = UINT32_MAX, hi = 0, nlo = UINT32_MAX;
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) {
            lo = m->loops[l] < lo ? m->loops[l] : lo;
            hi = m->loops[l] > hi ? m->loops[l] : hi;
        }
        for (uint32_t l = m->face_start[f + 1]; l < m->face_start[f + 1] + m->face_size[f + 1]; l++) // the next face
            nlo = m->loops[l] < nlo ? m->loops[l] : nlo;
        n++;
        if (hi - lo <= far && (nlo > lo ? nlo - lo : lo - nlo) <= far) ok++;
    }
    return n && ok >= n - n / 20;
}

static bool mesh_reorder_spatial(Mesh* m) {
    uint32_t nf = m->face_count, nv = m->vert_count, nl = m->loop_count;
    if (nf < 2 || mesh_order_coherent(m)) return true;
    vec3* cen = malloc(sizeof *cen * nf);
    uint32_t* order = malloc(sizeof *order * nf);
    uint32_t* vremap = malloc(sizeof *vremap * (nv ? nv : 1));
    if (!cen || !order || !vremap) {
        free(cen), free(order), free(vremap);
        return false;
    }
    for (uint32_t f = 0; f < nf; f++) {
        order[f] = f;
        cen[f] = mesh_face_center(m, f);
    }
    // a median split down to small groups (the order of the groups is the tree's)
    uint32_t stack[256][2], sp = 0;
    stack[sp][0] = 0, stack[sp][1] = nf, sp++;
    while (sp) {
        sp--;
        uint32_t lo = stack[sp][0], hi = stack[sp][1];
        if (hi - lo <= 64) continue;
        uint32_t mid = lo + (hi - lo) / 2;
        select_kth(order, lo, hi, mid, cen, split_axis(cen, order, lo, hi));
        if (sp + 2 > 256) continue;
        stack[sp][0] = mid, stack[sp][1] = hi, sp++; // the right half processed after the left (LIFO)
        stack[sp][0] = lo, stack[sp][1] = mid, sp++;
    }
    free(cen);
    // new vertex numbers in the order of first use
    for (uint32_t v = 0; v < nv; v++) vremap[v] = UINT32_MAX;
    uint32_t next = 0;
    for (uint32_t i = 0; i < nf; i++) {
        uint32_t f = order[i];
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++)
            if (vremap[m->loops[l]] == UINT32_MAX) vremap[m->loops[l]] = next++;
    }
    for (uint32_t e = 0; e < m->loose_count; e++)
        for (int k = 0; k < 2; k++)
            if (vremap[m->loose[e][k]] == UINT32_MAX) vremap[m->loose[e][k]] = next++;
    for (uint32_t v = 0; v < nv; v++)
        if (vremap[v] == UINT32_MAX) vremap[v] = next++;
    // per vertex
    vec3* co = malloc(sizeof *co * (nv ? nv : 1));
    bool* vsel = malloc(sizeof *vsel * (nv ? nv : 1));
    float* w = malloc(sizeof *w * (nv ? nv : 1));
    uint32_t* loops = malloc(sizeof *loops * (nl ? nl : 1));
    float(*uv)[2] = malloc(sizeof *uv * (nl ? nl : 1));
    uint8_t* lflag = malloc(nl ? nl : 1);
    uint32_t* fstart = malloc(sizeof *fstart * nf);
    uint32_t* fsize = malloc(sizeof *fsize * nf);
    uint16_t* fmat = malloc(sizeof *fmat * nf);
    uint16_t* fpick = malloc(sizeof *fpick * nf);
    uint8_t* fflag = malloc(nf);
    uint32_t* fremap = malloc(sizeof *fremap * nf);
    bool ok = co && vsel && w && loops && uv && lflag && fstart && fsize && fmat && fpick && fflag && fremap;
    if (ok) {
        for (uint32_t v = 0; v < nv; v++) co[vremap[v]] = m->co[v], vsel[vremap[v]] = m->vsel[v];
        memcpy(m->co, co, sizeof *co * nv);
        memcpy(m->vsel, vsel, sizeof *vsel * nv);
        for (int g = 0; g < m->vgroup_count; g++) {
            for (uint32_t v = 0; v < nv; v++) w[vremap[v]] = m->vgroups[g].w[v];
            memcpy(m->vgroups[g].w, w, sizeof *w * nv);
        }
        if (m->vgroup_count) mesh_weights_changed(m);
        if (m->sk) shapekeys_remap(m, vremap, nv);
        sculpt_data_remap_verts(m, vremap, nv, nv);
        uint32_t l = 0;
        for (uint32_t i = 0; i < nf; i++) {
            uint32_t f = order[i], s = m->face_start[f], n = m->face_size[f];
            fremap[f] = i;
            fstart[i] = l;
            fsize[i] = n;
            fmat[i] = m->face_mat ? m->face_mat[f] : 0;
            fpick[i] = m->face_pick ? m->face_pick[f] : 0;
            fflag[i] = m->fflag ? m->fflag[f] : 0;
            for (uint32_t k = 0; k < n; k++, l++) {
                loops[l] = vremap[m->loops[s + k]];
                uv[l][0] = m->uv ? m->uv[s + k][0] : 0.0f;
                uv[l][1] = m->uv ? m->uv[s + k][1] : 0.0f;
                lflag[l] = m->lflag ? m->lflag[s + k] : 0;
            }
        }
        memcpy(m->loops, loops, sizeof *loops * nl);
        if (m->uv) memcpy(m->uv, uv, sizeof *uv * nl);
        if (m->lflag) memcpy(m->lflag, lflag, nl);
        memcpy(m->face_start, fstart, sizeof *fstart * nf);
        memcpy(m->face_size, fsize, sizeof *fsize * nf);
        if (m->face_mat) memcpy(m->face_mat, fmat, sizeof *fmat * nf);
        if (m->face_pick) memcpy(m->face_pick, fpick, sizeof *fpick * nf);
        if (m->fflag) memcpy(m->fflag, fflag, nf);
        sculpt_data_remap_faces(m, fremap, nf, nf);
        for (uint32_t e = 0; e < m->loose_count; e++) {
            uint32_t a = vremap[m->loose[e][0]], b = vremap[m->loose[e][1]];
            m->loose[e][0] = a < b ? a : b;
            m->loose[e][1] = a < b ? b : a;
        }
        // edge flags are matched by vertex pair in the rebuild: renumber the old edges
        for (uint32_t e = 0; e < m->edge_count; e++) {
            uint32_t a = vremap[m->edges[e][0]], b = vremap[m->edges[e][1]];
            m->edges[e][0] = a < b ? a : b;
            m->edges[e][1] = a < b ? b : a;
        }
        m->shade_revision++;
        m->uv_revision++;
        m->pick_revision++;
        mesh_rebuild(m);
    }
    free(co), free(vsel), free(w), free(loops), free(uv), free(lflag), free(fstart), free(fsize), free(fmat), free(fpick),
        free(fflag), free(fremap), free(order), free(vremap);
    return ok;
}

// SVF_SHARED: the vertices whose triangles are in more than one leaf
static void shared_chunk(void* arg, int c) {
    SculptSession* ss = arg;
    uint32_t nv = ss->m->vert_count;
    uint32_t a = (uint32_t)c * PAR_CHUNK, b = a + PAR_CHUNK < nv ? a + PAR_CHUNK : nv;
    for (uint32_t v = a; v < b; v++) {
        bool shared = false;
        uint32_t s = ss->vt_start[v], e = ss->vt_start[v + 1];
        for (uint32_t q = s + 1; q < e && !shared; q++) shared = ss->tri_leaf[ss->vt[q]] != ss->tri_leaf[ss->vt[s]];
        ss->vflag[v] = (uint8_t)(shared ? ss->vflag[v] | SVF_SHARED : ss->vflag[v] & ~SVF_SHARED);
    }
}

bool sculpt_session_rebuild(SculptSession* ss) {
    double t0 = tl_time_seconds();
    Mesh* m = ss->m;
    if (!session_tris(ss) || !sculpt_session_verts(ss, m->vert_cap > m->vert_count ? m->vert_cap : m->vert_count)) return false;
    memset(ss->vflag, 0, ss->vert_cap);
    if (!build_adjacency(ss) || !sculpt_build_tree(ss)) return false;
    int vchunks = (int)((m->vert_count + PAR_CHUNK - 1) / PAR_CHUNK);
    if (vchunks > 1) tl_parallel_for(vchunks, shared_chunk, ss);
    else if (vchunks) shared_chunk(ss, 0);
    sculpt_all_normals(ss);
    sculpt_fset_boundaries(ss);
    ss->vert_count = m->vert_count;
    ss->build_ms = (tl_time_seconds() - t0) * 1000.0;
    ss->serial++;
    return true;
}

SculptSession* sculpt_session_create(Mesh* m, int object, bool reorder) {
    if (!m || !m->face_count) return NULL;
    SculptSession* ss = calloc(1, sizeof *ss);
    if (!ss) return NULL;
    ss->m = m;
    ss->object = object;
    if (reorder && !m->sk && !(m->sd && m->sd->mr)) mesh_reorder_spatial(m);
    if (!sculpt_session_rebuild(ss)) {
        sculpt_session_free(ss);
        return NULL;
    }
    return ss;
}

void sculpt_session_free(SculptSession* ss) {
    if (!ss) return;
    free_nodes(ss);
    free(ss->nodes);
    if (!ss->tri_alias) free(ss->tri);
    free(ss->tri_face), free(ss->tri_leaf), free(ss->tri_slot), free(ss->tri_nor), free(ss->tri_dead);
    free(ss->free_tris);
    free(ss->vert_leaf), free(ss->vert_slot), free(ss->vnor), free(ss->vflag), free(ss->orig_co), free(ss->orig_no);
    free(ss->orig_mask), free(ss->layer);
    free(ss->vt_start), free(ss->vt), free(ss->vv_start), free(ss->vv), free(ss->corner_next), free(ss->vert_corner);
    free(ss);
}

void sculpt_session_sync_mesh(SculptSession* ss) {
    if (!ss) return;
    Mesh* m = ss->m;
    if (ss->dyntopo && ss->topo_dirty) {
        sculpt_dyntopo_write_mesh(ss);
        return;
    }
    // the vertices of the leaves the stroke touched
    uint32_t n = 0;
    for (int i = 0; i < ss->node_count; i++)
        if (ss->nodes[i].child < 0 && (ss->nodes[i].flags & SNF_STROKE)) n += ss->nodes[i].vert_count;
    if (!n) return;
    uint32_t* verts = malloc(sizeof *verts * n);
    if (!verts) {
        mesh_update_positions(m);
    } else {
        uint32_t k = 0;
        for (int i = 0; i < ss->node_count; i++) {
            SculptNode* nd = &ss->nodes[i];
            if (nd->child < 0 && (nd->flags & SNF_STROKE)) {
                memcpy(verts + k, nd->verts, sizeof *verts * nd->vert_count);
                k += nd->vert_count;
            }
        }
        mesh_update_positions_verts(m, verts, k);
        free(verts);
    }
    for (int i = 0; i < ss->node_count; i++) ss->nodes[i].flags &= ~SNF_STROKE;
}

void sculpt_session_restored(SculptSession* ss, const uint8_t* vert_blocks, uint32_t block_verts) {
    Mesh* m = ss->m;
    bool same = !ss->dyntopo && ss->vt_start && ss->tri_count && m->vert_count == ss->vert_count &&
                ss->vt_start[m->vert_count] == ss->tri_count * 3;
    uint32_t T = 0;
    for (uint32_t f = 0; f < m->face_count; f++) T += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
    same = same && T == ss->tri_count;
    if (!same || ss->dyntopo) {
        bool dyn = ss->dyntopo;
        ss->dyntopo = false;
        if (ss->tri_alias) {
            ss->tri = NULL;
            ss->tri_alias = false;
        }
        free(ss->corner_next), free(ss->vert_corner), free(ss->tri_dead), free(ss->free_tris);
        ss->corner_next = ss->vert_corner = NULL;
        ss->tri_dead = NULL;
        ss->free_tris = NULL;
        ss->free_tri_count = ss->free_tri_cap = 0;
        sculpt_session_rebuild(ss);
        if (dyn) {
            char err[8];
            sculpt_dyntopo_enable(ss, err, sizeof err);
        }
        return;
    }
    if (!vert_blocks) {
        sculpt_mark_all(ss, SNF_NORMALS | SNF_BOUNDS | SNF_REDRAW | SNF_REBUILD);
    } else {
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (vert_blocks[v / block_verts]) {
                uint32_t l = ss->vert_leaf[v];
                if (l < (uint32_t)ss->node_count) ss->nodes[l].flags |= SNF_NORMALS | SNF_BOUNDS | SNF_REDRAW;
            }
    }
    sculpt_fset_boundaries(ss);
    sculpt_update(ss);
}

// ---------------------------------------------------------------------------------------------------------------
// The view
// ---------------------------------------------------------------------------------------------------------------

bool sculpt_view_project(const SculptView* v, vec3 p, float* sx, float* sy) {
    vec4 c = mat4_mul_v4(v->viewproj, (vec4){ p.x, p.y, p.z, 1.0f });
    if (c.w <= 1e-8f) return false;
    *sx = v->vx + (c.x / c.w * 0.5f + 0.5f) * v->vw;
    *sy = v->vy + (c.y / c.w * 0.5f + 0.5f) * v->vh;
    return true;
}

void sculpt_view_ray(const SculptView* v, float sx, float sy, vec3* ro, vec3* rd) {
    mat4 inv;
    if (!mat4_inverse(v->viewproj, &inv)) inv = mat4_identity();
    float nx = (sx - v->vx) / v->vw * 2.0f - 1.0f, ny = (sy - v->vy) / v->vh * 2.0f - 1.0f;
    vec4 a = mat4_mul_v4(inv, (vec4){ nx, ny, 0.0f, 1.0f }), b = mat4_mul_v4(inv, (vec4){ nx, ny, 1.0f, 1.0f });
    vec3 pa = v3(a.x / a.w, a.y / a.w, a.z / a.w), pb = v3(b.x / b.w, b.y / b.w, b.z / b.w);
    *ro = pa;
    *rd = v3_norm(v3_sub(pb, pa));
}

float sculpt_view_pixel_size(const SculptView* v, vec3 p_mesh) {
    vec3 w = mat4_mul_point(v->obj, p_mesh);
    float sx, sy, tx, ty;
    // the screen distance of a small step across the view at that depth, back in mesh units
    vec3 side = v3_norm(v3_cross(v->view_dir, fabsf(v->view_dir.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0)));
    float step = 0.01f * (1.0f + v3_len(v3_sub(w, v->eye)));
    if (!sculpt_view_project(v, w, &sx, &sy) || !sculpt_view_project(v, v3_add(w, v3_scale(side, step)), &tx, &ty))
        return 0.01f;
    float px = sqrtf((tx - sx) * (tx - sx) + (ty - sy) * (ty - sy));
    vec3 ms = mat4_mul_dir(v->obj_inv, v3_scale(side, step));
    return px > 1e-6f ? v3_len(ms) / px : 0.01f;
}
