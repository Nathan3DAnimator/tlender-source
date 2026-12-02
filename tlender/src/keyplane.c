// The key's image plane and its areas (keyplane.h).
#include "keyplane.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "camera.h"
#include "curve.h"
#include "i18n.h"
#include "image.h"
#include "imageout.h"
#include "key_pbr.h"
#include "imagelib.h"
#include "mask.h"
#include "movieclip.h"
#include "nodes.h"
#include "platform.h"
#include "platform_files.h"
#include "render.h"
#include "scene.h"
#include "video_in.h"

void keyplane_default(KeyPlane* k) {
    memset(k, 0, sizeof *k);
    k->shading = KP_SHADE_LIT;
    k->cast_shadow = true;
    k->receive_shadow = true;
    k->distance = 3.0f;
    k->layer = -1;
    k->pbr_normal = 1.0f;
}

const char* keyplane_shading_name(int shading) {
    if (shading == KP_SHADE_PBR) return N_("Iluminado pela cena (mapas PBR)");
    return shading == KP_SHADE_FOOTAGE ? N_("Cor da filmagem (sem sombreamento)") : N_("Iluminado (Principled)");
}

static const char* const k_pbr_suffix[KP_PBR_KEYS] = { "|albedo", "|normal", "|material" };

void keyplane_pbr_key(const char* object_name, int which, char* out, size_t cap) {
    snprintf(out, cap, "%s%s%s", KEYPLANE_PREFIX, object_name ? object_name : "",
             which >= 0 && which < KP_PBR_KEYS ? k_pbr_suffix[which] : "");
}

void keyplane_key(const char* object_name, char* out, size_t cap) {
    snprintf(out, cap, "%s%s", KEYPLANE_PREFIX, object_name ? object_name : "");
}

bool object_is_keyplane(const Object* o) { return o && o->type == OBJ_MESH && o->keyplane.on && o->mesh >= 0; }

static int find_object(const Scene* s, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

int keyplane_camera(const Scene* s, int plane) {
    if (plane < 0 || plane >= s->object_count) return -1;
    int p = s->objects[plane].parent;
    return p >= 0 && p < s->object_count && s->objects[p].type == OBJ_CAMERA ? p : -1;
}

const Mask* keyplane_mask(const Scene* s, const Object* plane) {
    if (!plane || !plane->keyplane.mask[0] || !s->masks) return NULL;
    int i = mask_set_find(s->masks, plane->keyplane.mask);
    return i >= 0 ? &s->masks->masks[i] : NULL;
}

void keyplane_image_size(const Scene* s, const Object* plane, int* w, int* h) {
    const Mask* m = keyplane_mask(s, plane);
    if (m && m->width > 0 && m->height > 0) {
        *w = m->width, *h = m->height;
        return;
    }
    *w = s->render.res_x > 0 ? s->render.res_x : 1920;
    *h = s->render.res_y > 0 ? s->render.res_y : 1080;
}

// --- Projection ---------------------------------------------------------------------------------------------------

bool keyplane_projection(const Scene* s, int camera, mat4 cam_world, KeyPlaneProj* out) {
    if (camera < 0 || camera >= s->object_count || s->objects[camera].type != OBJ_CAMERA) return false;
    const Object* c = &s->objects[camera];
    // the frame without scale (camera rays ignore the object's scale)
    mat4 w = cam_world;
    for (int k = 0; k < 3; k++) {
        vec3 a = v3(w.m[k * 4 + 0], w.m[k * 4 + 1], w.m[k * 4 + 2]);
        float l = v3_len(a);
        if (l > 1e-12f)
            for (int r = 0; r < 3; r++) w.m[k * 4 + r] /= l;
    }
    if (!mat4_inverse(w, &out->view)) return false;
    CameraView cv;
    camera_view_params(&c->cam, c->cam_lens_mm, s->render.res_x > 0 ? s->render.res_x : 1920,
                       s->render.res_y > 0 ? s->render.res_y : 1080, &cv);
    if (cv.half_w <= 0.0f || cv.half_h <= 0.0f) return false;
    out->half_w = cv.half_w, out->half_h = cv.half_h;
    out->off_x = cv.off_x, out->off_y = cv.off_y;
    out->near_z = c->cam.clip_start > 1e-3f ? c->cam.clip_start : 1e-3f;
    return true;
}

static void cam_to_norm(const KeyPlaneProj* p, vec3 c, float* nx, float* ny) {
    float iz = 1.0f / -c.z;
    *nx = 0.5f * ((c.x * iz - p->off_x) / p->half_w + 1.0f);
    *ny = 0.5f * ((c.y * iz - p->off_y) / p->half_h + 1.0f);
}

bool keyplane_project(const KeyPlaneProj* p, vec3 world, float* nx, float* ny, float* depth) {
    vec3 c = mat4_mul_point(p->view, world);
    if (depth) *depth = -c.z;
    if (-c.z <= 1e-9f) return false;
    cam_to_norm(p, c, nx, ny);
    return true;
}

// --- The plane ------------------------------------------------------------------------------------------------------

static vec3 object_axis_scale(mat4 m) {
    vec3 s;
    for (int k = 0; k < 3; k++) {
        float l = sqrtf(m.m[k * 4 + 0] * m.m[k * 4 + 0] + m.m[k * 4 + 1] * m.m[k * 4 + 1] + m.m[k * 4 + 2] * m.m[k * 4 + 2]);
        (&s.x)[k] = l > 1e-12f ? l : 1.0f;
    }
    return s;
}

// The plane's local transform under its camera: (loc, scale) of the 2 x 2 plane primitive.
static bool plane_local(const Scene* s, const Object* o, int cam, vec3* loc, vec3* scale) {
    const Object* c = &s->objects[cam];
    CameraView cv;
    camera_view_params(&c->cam, c->cam_lens_mm, s->render.res_x > 0 ? s->render.res_x : 1920,
                       s->render.res_y > 0 ? s->render.res_y : 1080, &cv);
    if (cv.half_w <= 0.0f || cv.half_h <= 0.0f || c->cam.type == CAM_PANO) return false;
    float d = o->keyplane.distance > 1e-3f ? o->keyplane.distance : 1e-3f;
    // the camera's scale is undone (its rays don't have it, its children do)
    vec3 cs = object_axis_scale(object_matrix(c));
    if (c->cam.type == CAM_ORTHO) d = 1.0f; // orthographic: the frame's size does not depend on the distance
    float zd = o->keyplane.distance > 1e-3f ? o->keyplane.distance : 1e-3f;
    *loc = v3(cv.off_x * d / cs.x, cv.off_y * d / cs.y, -zd / cs.z);
    *scale = v3(cv.half_w * d / cs.x, cv.half_h * d / cs.y, 1.0f / cs.z);
    return true;
}

bool keyplane_fit(Scene* s, int plane) {
    if (plane < 0 || plane >= s->object_count) return false;
    Object* o = &s->objects[plane];
    int cam = keyplane_camera(s, plane);
    if (cam < 0) return false;
    vec3 loc, scale;
    if (!plane_local(s, o, cam, &loc, &scale)) return false;
    o->loc = loc;
    o->rot = v3(0, 0, 0);
    o->scale = scale;
    o->parent_inv = mat4_identity();
    return true;
}

void keyplane_corners(const Scene* s, const Object* plane, mat4 cam_world, vec3 out[4]) {
    int pi = (int)(plane - s->objects);
    int cam = keyplane_camera(s, pi);
    vec3 loc = v3(0, 0, 0), scale = v3(1, 1, 1);
    if (cam >= 0) plane_local(s, plane, cam, &loc, &scale);
    mat4 m = mat4_mul(cam_world, mat4_trs(loc, v3(0, 0, 0), scale));
    static const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    for (int k = 0; k < 4; k++) out[k] = mat4_mul_point(m, v3(2.0f * uv[k][0] - 1.0f, 2.0f * uv[k][1] - 1.0f, 0.0f));
}

static int add_node(NodeTree* t, int type, float x, float y) { return nodetree_add_node(t, type, x, y); }

// An Image Texture of a PBR key (Non-Color for the normal and the material).
static int pbr_tex(NodeTree* t, const char* object, int which, float x, float y, const char* label) {
    int n = add_node(t, NODE_TEX_IMAGE, x, y);
    if (n < 0) return -1;
    Node* tn = &t->nodes[n];
    keyplane_pbr_key(object, which, tn->image, sizeof tn->image);
    tn->prop[0] = IMAGE_INTERP_LINEAR;
    tn->prop[1] = IMAGE_EXT_EXTEND;
    tn->prop[2] = which == KP_PBR_ALBEDO ? IMAGE_COLORSPACE_SRGB : IMAGE_COLORSPACE_NONCOLOR;
    tn->prop[3] = IMAGE_ALPHA_STRAIGHT;
    snprintf(tn->label, sizeof tn->label, "%s", label);
    return n;
}

static void build_tree(NodeTree* t, const char* key, const KeyPlane* k) {
    nodetree_init(t);
    int out = add_node(t, NODE_OUTPUT_MATERIAL, 900, 0);
    int tex = add_node(t, NODE_TEX_IMAGE, -700, 0);
    if (out < 0 || tex < 0) return;
    Node* tn = &t->nodes[tex];
    snprintf(tn->image, sizeof tn->image, "%s", key);
    tn->prop[0] = IMAGE_INTERP_LINEAR;
    tn->prop[1] = IMAGE_EXT_CLIP; // outside the frame: nothing
    tn->prop[2] = IMAGE_COLORSPACE_SRGB;
    tn->prop[3] = IMAGE_ALPHA_STRAIGHT;
    snprintf(tn->label, sizeof tn->label, "%s", TR("Recorte (filmagem + alfa)"));
    int surf = -1, lp = -1;
    if (k->shading == KP_SHADE_FOOTAGE) {
        // diffuse for the light it bounces, its own colors as emission for the camera and the reflections
        int p = add_node(t, NODE_BSDF_PRINCIPLED, -250, 250);
        int em = add_node(t, NODE_EMISSION, -250, -50);
        lp = add_node(t, NODE_LIGHT_PATH, -250, -300);
        int m1 = add_node(t, NODE_MIX_SHADER, 100, 100);
        int m2 = add_node(t, NODE_MIX_SHADER, 350, 50);
        int tr = add_node(t, NODE_BSDF_TRANSPARENT, 350, 250);
        int m3 = add_node(t, NODE_MIX_SHADER, 600, 100);
        if (p < 0 || em < 0 || lp < 0 || m1 < 0 || m2 < 0 || tr < 0 || m3 < 0) return;
        t->nodes[p].in[2][0] = 1.0f;  // Roughness
        t->nodes[p].in[12][0] = 0.0f; // Specular IOR Level: a matte card
        t->nodes[em].in[1][0] = 1.0f; // Strength
        nodetree_link(t, tex, 0, p, 0);
        nodetree_link(t, tex, 0, em, 0);
        nodetree_link(t, lp, 3, m1, 0); // Is Glossy Ray: the reflections see the footage
        nodetree_link(t, p, 0, m1, 1);
        nodetree_link(t, em, 0, m1, 2);
        nodetree_link(t, lp, 0, m2, 0); // Is Camera Ray
        nodetree_link(t, m1, 0, m2, 1);
        nodetree_link(t, em, 0, m2, 2);
        nodetree_link(t, tex, 1, m3, 0); // the alpha: transparent outside the cutout
        nodetree_link(t, tr, 0, m3, 1);
        nodetree_link(t, m2, 0, m3, 2);
        surf = m3;
        t->nodes[out].prop[NODE_OUTPUT_EMIT_PROP] = k->receive_shadow ? OUTPUT_EMIT_SEEN_SHADOWED : OUTPUT_EMIT_SEEN;
    } else if (k->shading == KP_SHADE_PBR) {
        // the baked maps: the albedo, the normal (tangent space: the plane's UVs are the image), roughness and
        // metallic; the alpha is the footage key's (its matte)
        const char* object = key + strlen(KEYPLANE_PREFIX);
        int p = add_node(t, NODE_BSDF_PRINCIPLED, 300, 100);
        int ta = pbr_tex(t, object, KP_PBR_ALBEDO, -700, 350, TR("Albedo (mapa PBR)"));
        int tnm = pbr_tex(t, object, KP_PBR_NORMAL, -700, -350, TR("Normal (mapa PBR)"));
        int tm = pbr_tex(t, object, KP_PBR_MATERIAL, -700, -650, TR("Rugosidade e metálico (mapa PBR)"));
        int nm = add_node(t, NODE_NORMAL_MAP, -250, -350);
        int sep = add_node(t, NODE_SEPARATE_COLOR, -250, -650);
        if (p < 0 || ta < 0 || tnm < 0 || tm < 0 || nm < 0 || sep < 0) return;
        t->nodes[p].in[12][0] = 0.5f; // Specular IOR Level: the default
        t->nodes[nm].in[0][0] = k->pbr_normal > 0 ? k->pbr_normal : 1.0f;
        nodetree_link(t, ta, 0, p, 0);   // Base Color
        nodetree_link(t, tex, 1, p, 4);  // Alpha
        nodetree_link(t, tnm, 0, nm, 1); // Color -> Normal Map
        nodetree_link(t, nm, 0, p, 5);   // Normal
        nodetree_link(t, tm, 0, sep, 0);
        nodetree_link(t, sep, 0, p, 2); // R: Roughness
        nodetree_link(t, sep, 1, p, 1); // G: Metallic
        surf = p;
    } else {
        int p = add_node(t, NODE_BSDF_PRINCIPLED, -250, 100);
        if (p < 0) return;
        t->nodes[p].in[2][0] = 0.85f;  // Roughness: skin and cloth
        t->nodes[p].in[12][0] = 0.25f; // Specular IOR Level
        nodetree_link(t, tex, 0, p, 0);
        nodetree_link(t, tex, 1, p, 4);
        surf = p;
    }
    if (!k->cast_shadow) { // shadow rays pass
        if (lp < 0) lp = add_node(t, NODE_LIGHT_PATH, 350, -300);
        int tr = add_node(t, NODE_BSDF_TRANSPARENT, 600, -150);
        int mx = add_node(t, NODE_MIX_SHADER, 750, 0);
        if (lp < 0 || tr < 0 || mx < 0) return;
        nodetree_link(t, lp, 1, mx, 0); // Is Shadow Ray
        nodetree_link(t, surf, 0, mx, 1);
        nodetree_link(t, tr, 0, mx, 2);
        surf = mx;
    }
    nodetree_link(t, surf, 0, out, 0);
    t->active = tex;
}

int keyplane_build_material(Scene* s, int plane) {
    if (plane < 0 || plane >= s->object_count) return -1;
    Object* o = &s->objects[plane];
    int mi = o->slot_count > 0 ? o->mat_slots[0] : -1;
    // its own material: made by this module for this plane (not shared with another object)
    bool own = mi >= 0 && mi < s->material_count;
    for (int i = 0; own && i < s->object_count; i++)
        if (i != plane)
            for (int k = 0; k < s->objects[i].slot_count; k++)
                if (s->objects[i].mat_slots[k] == mi) own = false;
    if (!own) {
        char name[TL_MAT_NAME_LEN];
        snprintf(name, sizeof name, "%s %s", TR("Recorte"), o->name);
        mi = scene_add_material(s, name);
        if (mi < 0) return -1;
        o = &s->objects[plane];
        o->slot_count = 1;
        o->active_slot = 0;
        o->mat_slots[0] = mi;
    }
    char key[TL_IMAGE_PATH_LEN];
    keyplane_key(o->name, key, sizeof key);
    build_tree(s->materials[mi].tree, key, &o->keyplane);
    imagelib_sync(s);
    return mi;
}

// --- Areas ----------------------------------------------------------------------------------------------------------

int keyplane_area_owner(const Scene* s, const Object* area) {
    if (!area || area->type != OBJ_CURVE || !area->keyplane_area[0]) return -1;
    int i = find_object(s, area->keyplane_area);
    return i >= 0 && object_is_keyplane(&s->objects[i]) ? i : -1;
}

// Sutherland-Hodgman against the plane z = -near (camera space: in front is z <= -near). n points in, the clipped
// polygon out (cap at least 2 n).
static int clip_near(const vec3* in, int n, float near_z, vec3* out) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        vec3 a = in[i], b = in[(i + 1) % n];
        bool ia = -a.z >= near_z, ib = -b.z >= near_z;
        if (ia) out[m++] = a;
        if (ia != ib) {
            float t = (-near_z - a.z) / (b.z - a.z);
            out[m++] = v3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, -near_z);
        }
    }
    return m;
}

// One side of the guard band (Sutherland-Hodgman in the image's normalized space): axis 0 x / 1 y, keep v >= lim
// (sign 1) or v <= lim (sign -1). n points of 2 floats in, the clipped ones out (cap 2 n).
static int clip_side(const float* in, int n, int axis, float lim, float sign, float* out) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        const float* a = &in[2 * i];
        const float* b = &in[2 * ((i + 1) % n)];
        bool ia = (a[axis] - lim) * sign >= 0, ib = (b[axis] - lim) * sign >= 0;
        if (ia) out[2 * m] = a[0], out[2 * m + 1] = a[1], m++;
        if (ia != ib) {
            float t = (lim - a[axis]) / (b[axis] - a[axis]);
            out[2 * m] = a[0] + (b[0] - a[0]) * t, out[2 * m + 1] = a[1] + (b[1] - a[1]) * t, m++;
        }
    }
    return m;
}

bool keyplane_areas_raster(const Scene* s, int plane, const KeyPlaneProj* p, float frame, int w, int h, float* out) {
    memset(out, 0, sizeof(float) * (size_t)w * h);
    if (plane < 0 || plane >= s->object_count) return true;
    Mask m;
    mask_init(&m, "areas");
    m.width = w, m.height = h;
    int li = mask_add_layer(&m, "areas", MASK_LAYER_SPLINES);
    if (li < 0) {
        mask_free(&m);
        return false;
    }
    MaskLayer* l = &m.layers[li];
    l->holes = false; // overlapping areas: their union
    int splines = 0;
    for (int oi = 0; oi < s->object_count; oi++) {
        const Object* a = &s->objects[oi];
        if (a->type != OBJ_CURVE || !a->visible || keyplane_area_owner(s, a) != plane) continue;
        const Curve* cu = object_curve_c(s, a);
        if (!cu) continue;
        mat4 to_cam = mat4_mul(p->view, object_matrix(a));
        for (int si = 0; si < cu->spline_count; si++) {
            const CurveSpline* sp = &cu->splines[si];
            if (!sp->cyclic || !spline_valid(sp)) continue;
            int res = sp->resolu > 0 ? sp->resolu * 4 : 48; // curved segments: dense (a projection bends them)
            bool cyc = false;
            int n = spline_eval_points(sp, res, NULL, 0, &cyc);
            if (n < 3) continue;
            vec3* pts = malloc(sizeof(vec3) * (size_t)n * 3);
            // the projected polygon and the guard band's passes (each side can add a point per edge)
            float* q = malloc(sizeof(float) * 2 * (size_t)(32 * n + 16) * 2); // each side at most doubles it
            if (!pts || !q) {
                free(pts), free(q);
                continue;
            }
            n = spline_eval_points(sp, res, pts, n, &cyc);
            for (int k = 0; k < n; k++) pts[k] = mat4_mul_point(to_cam, pts[k]);
            vec3* clipped = pts + n;
            int nc = clip_near(pts, n, p->near_z, clipped);
            // a point near the camera's plane projects far out of the frame: the polygon is cut to the image's edges
            // (the same coverage inside; mask_raster's edge accumulation is exact only for edges inside its box: an
            // edge that leaves the frame sideways within a row moved coverage between the border columns)
            float* q0 = q;
            float* q1 = q + 2 * (32 * n + 16);
            for (int k = 0; k < nc; k++) cam_to_norm(p, clipped[k], &q0[2 * k], &q0[2 * k + 1]);
            const float G = 0.0f;
            nc = clip_side(q0, nc, 0, -G, 1.0f, q1);
            nc = clip_side(q1, nc, 0, 1.0f + G, -1.0f, q0);
            nc = clip_side(q0, nc, 1, -G, 1.0f, q1);
            nc = clip_side(q1, nc, 1, 1.0f + G, -1.0f, q0);
            if (nc >= 3) {
                int sidx = mask_layer_add_spline(l, MASK_SPLINE_BEZIER);
                if (sidx >= 0) {
                    MaskSpline* ms = &m.layers[li].splines[sidx];
                    ms->cyclic = true;
                    ms->fill = true;
                    for (int k = 0; k < nc; k++) {
                        MaskPointValue v;
                        memset(&v, 0, sizeof v);
                        v.co[0] = q0[2 * k], v.co[1] = q0[2 * k + 1];
                        v.h1[0] = v.h2[0] = v.co[0];
                        v.h1[1] = v.h2[1] = v.co[1];
                        mask_spline_add_point(ms, -1, &v, MASK_HANDLE_VECTOR);
                    }
                    mask_spline_calc_handles(ms); // straight segments between the samples
                    splines++;
                }
                l = &m.layers[li];
            }
            free(pts), free(q);
        }
    }
    bool ok = true;
    if (splines) {
        MaskRasterOptions ro;
        mask_raster_options_default(&ro, w, h, frame);
        ro.feather = false;
        ro.render = true;
        ok = mask_rasterize(&m, &ro, out);
    }
    mask_free(&m);
    return ok;
}

// Where the camera's ray through the normalized image point (nx, ny) meets the floor z = 0, in front of the camera.
static bool floor_hit(const KeyPlaneProj* p, mat4 cam_world, float nx, float ny, vec3* hit) {
    vec3 dc = v3(p->off_x + (2.0f * nx - 1.0f) * p->half_w, p->off_y + (2.0f * ny - 1.0f) * p->half_h, -1.0f);
    mat4 inv;
    if (!mat4_inverse(p->view, &inv)) return false;
    vec3 o = mat4_mul_point(inv, v3(0, 0, 0));
    vec3 d = mat4_mul_dir(inv, dc);
    (void)cam_world;
    if (fabsf(d.z) < 1e-9f) return false;
    float t = -o.z / d.z;
    if (t <= 0.0f) return false;
    *hit = v3_add(o, v3_scale(d, t));
    return true;
}

int keyplane_add_area(Scene* s, int plane, char* err, size_t err_cap) {
    if (plane < 0 || plane >= s->object_count || !object_is_keyplane(&s->objects[plane])) {
        if (err) snprintf(err, err_cap, "%s", TR("Selecione um plano do recorte."));
        return -1;
    }
    int cam = keyplane_camera(s, plane);
    KeyPlaneProj p;
    vec3 q[4];
    bool on_floor = cam >= 0 && keyplane_projection(s, cam, object_matrix(&s->objects[cam]), &p);
    // the lower part of the frame (where the floor of a filmed scene usually is)
    static const float img[4][2] = { { 0.05f, 0.02f }, { 0.95f, 0.02f }, { 0.95f, 0.4f }, { 0.05f, 0.4f } };
    for (int k = 0; on_floor && k < 4; k++) on_floor = floor_hit(&p, object_matrix(&s->objects[cam]), img[k][0], img[k][1], &q[k]);
    if (!on_floor) { // the floor is not in view: a square of 4 m at the origin
        q[0] = v3(-2, -2, 0), q[1] = v3(2, -2, 0), q[2] = v3(2, 2, 0), q[3] = v3(-2, 2, 0);
    }
    int ci = scene_alloc_curve(s);
    if (ci < 0) {
        if (err) snprintf(err, err_cap, "%s", TR("Sem memória."));
        return -1;
    }
    Curve* cu = &s->curves[ci];
    cu->is_3d = true; // no fill: the area is not geometry (it never renders)
    CurveSpline* sp = curve_add_spline(cu, CURVE_POLY);
    if (!sp) {
        if (err) snprintf(err, err_cap, "%s", TR("Sem memória."));
        return -1;
    }
    sp->cyclic = true;
    for (int k = 0; k < 4; k++) {
        CurvePoint* cp = spline_add_point(sp);
        if (!cp) break;
        cp->co = q[k];
        cp->h1 = cp->h2 = q[k];
    }
    curve_changed(cu);
    Object* o = scene_new_curve_object(s, ci, TR("Área do recorte"), v3(0, 0, 0));
    if (!o) {
        if (err) snprintf(err, err_cap, "%s", TR("Sem memória."));
        return -1;
    }
    o->hide_render = true;

    snprintf(o->keyplane_area, sizeof o->keyplane_area, "%s", s->objects[plane].name);
    o->color[0] = 0.2f, o->color[1] = 0.9f, o->color[2] = 0.4f;
    return (int)(o - s->objects);
}

int keyplane_area_snap_floor(Scene* s, int area) {
    if (area < 0 || area >= s->object_count || s->objects[area].type != OBJ_CURVE) return 0;
    Object* o = &s->objects[area];
    Curve* cu = object_curve(s, o);
    if (!cu) return 0;
    mat4 w = object_matrix(o), inv;
    if (!mat4_inverse(w, &inv)) return 0;
    int moved = 0;
    for (int si = 0; si < cu->spline_count; si++)
        for (int k = 0; k < cu->splines[si].count; k++) {
            CurvePoint* cp = &cu->splines[si].pts[k];
            vec3* v[3] = { &cp->co, &cp->h1, &cp->h2 };
            for (int j = 0; j < 3; j++) {
                vec3 wp = mat4_mul_point(w, *v[j]);
                if (fabsf(wp.z) > 1e-7f) moved += j == 0;
                wp.z = 0.0f;
                *v[j] = mat4_mul_point(inv, wp);
            }
        }
    curve_changed(cu);
    return moved;
}

// --- Frames ---------------------------------------------------------------------------------------------------------

// The lens of a solved clip of that file (as scene_ref_lens): false when there is none.
static bool clip_lens(const Scene* s, const char* path, RefLens* out) {
    const TrackingData* td = s->tracking;
    for (int i = 0; td && path && path[0] && i < td->clip_count; i++) {
        const MovieClip* c = &td->clips[i];
        if (strcmp(c->path, path) != 0 || c->width <= 0 || c->height <= 0) continue;
        memset(out, 0, sizeof *out);
        out->cam = c->camera;
        out->f = clip_focal_px(c);
        clip_principal(c, &out->cx, &out->cy);
        out->w = c->width, out->h = c->height;
        return out->f > 0;
    }
    return false;
}

// The footage at the scene frame: top-row-first RGBA8 (malloc'd), NULL when it cannot be read.
static uint8_t* footage_rgba(const Scene* s, const char* path, int frame, int* w, int* h) {
    if (!path || !path[0]) return NULL;
    int i = imagelib_find(s, path);
    int kind = i >= 0 ? imagelib_video_kind(&s->images[i]) : (video_path_is_movie(path) ? VIDEO_MOVIE : VIDEO_NONE);
    if (kind != VIDEO_NONE) {
        ImageUser u;
        if (i >= 0) u = s->images[i].user;
        else {
            image_user_default(&u);
            const VideoInfo* vi = video_info(path, kind);
            if (vi) image_user_for_video(&u, vi);
        }
        return video_in_read_rgba(path, kind, image_user_frame(&u, frame), w, h);
    }
    TlImage im;
    memset(&im, 0, sizeof im);
    if (!image_load_file(&im, path) || !im.texels) {
        image_data_free(&im);
        return NULL;
    }
    uint8_t* out = malloc((size_t)im.width * im.height * 4);
    if (out)
        for (int y = 0; y < im.height; y++) // texels: bottom row first
            memcpy(out + (size_t)y * im.width * 4, im.texels + (size_t)(im.height - 1 - y) * im.width, (size_t)im.width * 4);
    *w = im.width, *h = im.height;
    image_data_free(&im);
    return out;
}

typedef struct ComposeJob {
    const uint8_t* rgb; // footage, top row first (fw x fh), may be NULL
    int fw, fh;
    const float* alpha; // the mask, bottom row first (w x h), may be NULL
    const float* areas; // bottom row first (w x h)
    const RefLens* lens; // NULL: no remap
    int w, h;
    uint16_t* out;      // top row first
} ComposeJob;

static void bilerp_rgb(const uint8_t* img, int w, int h, float fx, float fy, float out[3]) {
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    if (fx > (float)(w - 1)) fx = (float)(w - 1);
    if (fy > (float)(h - 1)) fy = (float)(h - 1);
    int x0 = (int)fx, y0 = (int)fy;
    int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    float ax = fx - (float)x0, ay = fy - (float)y0;
    for (int k = 0; k < 3; k++) {
        float a = img[((size_t)y0 * w + x0) * 4 + k] * (1 - ax) + img[((size_t)y0 * w + x1) * 4 + k] * ax;
        float b = img[((size_t)y1 * w + x0) * 4 + k] * (1 - ax) + img[((size_t)y1 * w + x1) * 4 + k] * ax;
        out[k] = a + (b - a) * ay;
    }
}

// a (bottom row first) at top-first coordinates (fx, fy); 0 outside
static float bilerp_alpha(const float* a, int w, int h, float fx, float fy) {
    if (fx < -0.5f || fy < -0.5f || fx > (float)w - 0.5f || fy > (float)h - 0.5f) return 0.0f;
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    if (fx > (float)(w - 1)) fx = (float)(w - 1);
    if (fy > (float)(h - 1)) fy = (float)(h - 1);
    int x0 = (int)fx, y0 = (int)fy;
    int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    float ax = fx - (float)x0, ay = fy - (float)y0;
    const float* r0 = a + (size_t)(h - 1 - y0) * w;
    const float* r1 = a + (size_t)(h - 1 - y1) * w;
    float u = r0[x0] * (1 - ax) + r0[x1] * ax, v = r1[x0] * (1 - ax) + r1[x1] * ax;
    return u + (v - u) * ay;
}

static void compose_row(void* arg, int y) {
    ComposeJob* j = arg;
    int w = j->w, h = j->h;
    for (int x = 0; x < w; x++) {
        // the output pixel's center (pinhole, y down) -> where the lens put it on the frame (y down)
        float X = (float)x + 0.5f, Y = (float)y + 0.5f;
        if (j->lens) {
            const RefLens* L = j->lens;
            float sx = L->w > 0 ? (float)w / (float)L->w : 1.0f, sy = L->h > 0 ? (float)h / (float)L->h : 1.0f;
            float px, py;
            clip_distort(&L->cam, L->f, L->cx, L->cy, (X / sx - L->cx) / L->f, (Y / sy - L->cy) / L->f, &px, &py);
            X = px * sx, Y = py * sy;
        }
        float fx = X - 0.5f, fy = Y - 0.5f; // the source pixel (output grid; the footage is scaled to it below)
        bool inside = fx >= -0.5f && fy >= -0.5f && fx <= (float)w - 0.5f && fy <= (float)h - 0.5f;
        float rgb[3] = { 0, 0, 0 };
        if (j->rgb && inside) {
            float gx = (fx + 0.5f) * (float)j->fw / (float)w - 0.5f, gy = (fy + 0.5f) * (float)j->fh / (float)h - 0.5f;
            bilerp_rgb(j->rgb, j->fw, j->fh, gx, gy, rgb);
        }
        float a = j->alpha ? bilerp_alpha(j->alpha, w, h, fx, fy) : 0.0f;
        float ar = j->areas[(size_t)(h - 1 - y) * w + x];
        if (ar > a) a = ar;
        if (!inside) a = ar;
        if (a < 0) a = 0;
        if (a > 1) a = 1;
        uint16_t* o = &j->out[((size_t)y * w + x) * 4];
        for (int k = 0; k < 3; k++) o[k] = (uint16_t)(rgb[k] * 257.0f + 0.5f);
        o[3] = (uint16_t)(a * 65535.0f + 0.5f);
    }
}

bool keyplane_frame_rgba16(const Scene* s, int plane, int frame, mat4 cam_world, uint16_t** out, int* w, int* h,
                           char* err, size_t err_cap) {
    *out = NULL;
    if (plane < 0 || plane >= s->object_count || !object_is_keyplane(&s->objects[plane])) {
        if (err) snprintf(err, err_cap, "%s", TR("Não é um plano do recorte."));
        return false;
    }
    const Object* o = &s->objects[plane];
    int W, H;
    keyplane_image_size(s, o, &W, &H);
    const Mask* m = keyplane_mask(s, o);
    size_t np = (size_t)W * H;
    float* alpha = m ? malloc(sizeof(float) * np) : NULL;
    float* areas = malloc(sizeof(float) * np);
    uint16_t* img = malloc(sizeof(uint16_t) * 4 * np);
    if ((m && !alpha) || !areas || !img) {
        free(alpha), free(areas), free(img);
        if (err) snprintf(err, err_cap, "%s", TR("Sem memória."));
        return false;
    }
    if (m) {
        MaskRasterOptions ro;
        mask_raster_options_default(&ro, W, H, (float)frame);
        ro.render = true;
        ro.only_layer = o->keyplane.layer >= 0 && o->keyplane.layer < m->layer_count ? o->keyplane.layer : -1;
        if (!mask_rasterize(m, &ro, alpha)) memset(alpha, 0, sizeof(float) * np);
    }
    int cam = keyplane_camera(s, plane);
    KeyPlaneProj p;
    if (cam >= 0 && keyplane_projection(s, cam, cam_world, &p)) keyplane_areas_raster(s, plane, &p, (float)frame, W, H, areas);
    else memset(areas, 0, sizeof(float) * np);
    int fw = 0, fh = 0;
    uint8_t* rgb = m ? footage_rgba(s, m->clip, frame, &fw, &fh) : NULL;
    RefLens lens;
    bool undist = m && clip_lens(s, m->clip, &lens);
    ComposeJob j = { rgb, fw, fh, alpha, areas, undist ? &lens : NULL, W, H, img };
    tl_parallel_for(H, compose_row, &j);
    free(rgb), free(alpha), free(areas);
    *out = img;
    *w = W, *h = H;
    return true;
}

// --- The frames' cache ----------------------------------------------------------------------------------------------

typedef struct PlaneState {
    char key[TL_IMAGE_PATH_LEN];
    uint64_t hash;
    bool seen;
} PlaneState;
static PlaneState* g_state;
static int g_state_count, g_state_cap;
static const Scene* g_scene; // the scene of the last update (the provider's first requests)
static int g_frame;
static bool g_registered;

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// What a plane's image at the frame depends on.
static uint64_t plane_hash(const Scene* s, int plane, int frame, mat4 cam_world) {
    const Object* o = &s->objects[plane];
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &o->keyplane, sizeof o->keyplane);
    h = fnv(h, &cam_world, sizeof cam_world);
    int cam = keyplane_camera(s, plane);
    if (cam >= 0) {
        const Object* c = &s->objects[cam];
        h = fnv(h, &c->cam_lens_mm, sizeof c->cam_lens_mm);
        h = fnv(h, &c->cam, sizeof c->cam);
    }
    h = fnv(h, &s->render.res_x, sizeof s->render.res_x);
    h = fnv(h, &s->render.res_y, sizeof s->render.res_y);
    const Mask* m = keyplane_mask(s, o);
    if (m) {
        uint64_t mh = mask_hash(m, (float)frame);
        h = fnv(h, &mh, sizeof mh);
        h = fnv(h, &m->revision, sizeof m->revision);
        h = fnv(h, m->clip, strlen(m->clip));
        int i = imagelib_find(s, m->clip);
        int fr = i >= 0 ? imagelib_frame_at(&s->images[i], frame) : frame;
        h = fnv(h, &fr, sizeof fr);
        RefLens L;
        if (clip_lens(s, m->clip, &L)) h = fnv(h, &L, sizeof L);
    }
    for (int i = 0; i < s->object_count; i++) {
        const Object* a = &s->objects[i];
        if (a->type != OBJ_CURVE || keyplane_area_owner(s, a) != plane) continue;
        const Curve* cu = object_curve_c(s, a);
        mat4 am = object_matrix(a);
        h = fnv(h, &am, sizeof am);
        h = fnv(h, &a->visible, sizeof a->visible);
        if (cu) {
            h = fnv(h, &cu->revision, sizeof cu->revision);
            for (int si = 0; si < cu->spline_count; si++)
                h = fnv(h, cu->splines[si].pts, sizeof(CurvePoint) * (size_t)cu->splines[si].count);
        }
    }
    return h ? h : 1;
}

static PlaneState* state_of(const char* key) {
    for (int i = 0; i < g_state_count; i++)
        if (strcmp(g_state[i].key, key) == 0) return &g_state[i];
    if (g_state_count == g_state_cap) {
        int nc = g_state_cap ? g_state_cap * 2 : 8;
        PlaneState* n = realloc(g_state, sizeof *n * (size_t)nc);
        if (!n) return NULL;
        g_state = n, g_state_cap = nc;
    }
    PlaneState* p = &g_state[g_state_count++];
    memset(p, 0, sizeof *p);
    snprintf(p->key, sizeof p->key, "%s", key);
    return p;
}

// The plane of a key and which image of it (-1 the footage, else KP_PBR_*).
static int plane_of_key_ex(const Scene* s, const char* key, int* which) {
    size_t n = strlen(KEYPLANE_PREFIX);
    if (which) *which = -1;
    if (!s || strncmp(key, KEYPLANE_PREFIX, n) != 0) return -1;
    int i = find_object(s, key + n);
    if (i >= 0 && object_is_keyplane(&s->objects[i])) return i;
    size_t kl = strlen(key);
    for (int w = 0; w < KP_PBR_KEYS; w++) { // "<object>|albedo" ...
        size_t sl = strlen(k_pbr_suffix[w]);
        if (kl <= n + sl || strcmp(key + kl - sl, k_pbr_suffix[w]) != 0) continue;
        char name[TL_IMAGE_PATH_LEN];
        snprintf(name, sizeof name, "%.*s", (int)(kl - n - sl), key + n);
        i = find_object(s, name);
        if (i >= 0 && object_is_keyplane(&s->objects[i])) {
            if (which) *which = w;
            return i;
        }
    }
    return -1;
}

// --- The PBR maps' frames ---------------------------------------------------------------------------------------------

void keyplane_pbr_path(const char* dir, int frame, int map, char* out, size_t cap) {
    snprintf(out, cap, "%s/f%05d_%s.png", dir ? dir : "", frame, key_pbr_map_name(map));
}

// The baked frames of a folder (its albedo files), sorted; refreshed when a bake ran or the folder changed.
typedef struct PbrIndex {
    char dir[KEYPLANE_PBR_LEN];
    int rev;
    int* frames;
    int count, cap;
} PbrIndex;
static PbrIndex g_pbr_index[4];
static int g_pbr_rev = 1, g_pbr_next;

static void pbr_index_add(void* user, const char* name) {
    PbrIndex* x = user;
    int f = 0;
    char tail[32];
    if (sscanf(name, "f%d_%31s", &f, tail) != 2 || strcmp(tail, "albedo.png") != 0) return;
    if (x->count == x->cap) {
        int nc = x->cap ? x->cap * 2 : 64;
        int* n = realloc(x->frames, sizeof(int) * (size_t)nc);
        if (!n) return;
        x->frames = n, x->cap = nc;
    }
    x->frames[x->count++] = f;
}
static int cmp_int(const void* a, const void* b) {
    int x = *(const int*)a, y = *(const int*)b;
    return (x > y) - (x < y);
}

static const PbrIndex* pbr_index(const char* dir) {
    for (int i = 0; i < 4; i++)
        if (strcmp(g_pbr_index[i].dir, dir) == 0 && g_pbr_index[i].rev == g_pbr_rev) return &g_pbr_index[i];
    PbrIndex* x = NULL;
    for (int i = 0; i < 4 && !x; i++)
        if (strcmp(g_pbr_index[i].dir, dir) == 0) x = &g_pbr_index[i];
    if (!x) x = &g_pbr_index[g_pbr_next++ % 4];
    snprintf(x->dir, sizeof x->dir, "%s", dir);
    x->rev = g_pbr_rev;
    x->count = 0;
    tl_list_dir(dir, pbr_index_add, x);
    if (x->count > 1) qsort(x->frames, (size_t)x->count, sizeof(int), cmp_int);
    return x;
}

int keyplane_pbr_frame(const char* dir, int frame) {
    if (!dir || !dir[0]) return -1;
    const PbrIndex* x = pbr_index(dir);
    if (!x->count) return -1;
    int best = -1;
    for (int i = 0; i < x->count; i++)
        if (x->frames[i] <= frame) best = x->frames[i];
    return best >= 0 ? best : x->frames[0];
}

static uint8_t* read_file(const char* path, size_t* n) {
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

// A map file as RGBA16 (top row first), 8-bit files widened; NULL when it cannot be read.
static uint16_t* read_map16(const char* path, int* w, int* h) {
    size_t n = 0;
    uint8_t* b = read_file(path, &n);
    if (!b) return NULL;
    uint16_t* s16 = NULL;
    char err[128];
    uint8_t* rgba = png_decode_rgba16(b, n, w, h, &s16, err, sizeof err);
    free(b);
    if (rgba && !s16) {
        s16 = malloc(sizeof(uint16_t) * 4 * (size_t)*w * *h);
        for (size_t i = 0; s16 && i < (size_t)*w * *h * 4; i++) s16[i] = (uint16_t)(rgba[i] * 257);
    }
    free(rgba);
    return s16;
}

// The PBR image of a plane at a frame (RGBA16 opaque, top row first): the albedo, the normal, or roughness in R and
// metallic in G. Without maps: a neutral texel (gray 0.8 albedo, a flat normal, the rough 0.6 of the defaults).
static uint16_t* pbr_image(const Object* o, int which, int frame, int* w, int* h) {
    int bf = keyplane_pbr_frame(o->keyplane.pbr_dir, frame);
    uint16_t* img = NULL;
    if (bf >= 0) {
        char p[1200];
        if (which == KP_PBR_MATERIAL) {
            int rw = 0, rh = 0, mw = 0, mh = 0;
            keyplane_pbr_path(o->keyplane.pbr_dir, bf, KPBR_MAP_ROUGH, p, sizeof p);
            uint16_t* r = read_map16(p, &rw, &rh);
            keyplane_pbr_path(o->keyplane.pbr_dir, bf, KPBR_MAP_METAL, p, sizeof p);
            uint16_t* m = read_map16(p, &mw, &mh);
            if (r) {
                img = r;
                *w = rw, *h = rh;
                for (size_t i = 0; i < (size_t)rw * rh; i++) {
                    img[i * 4 + 1] = m && mw == rw && mh == rh ? m[i * 4] : 0;
                    img[i * 4 + 2] = 0, img[i * 4 + 3] = 65535;
                }
            }
            free(m);
        } else {
            keyplane_pbr_path(o->keyplane.pbr_dir, bf, which == KP_PBR_ALBEDO ? KPBR_MAP_ALBEDO : KPBR_MAP_NORMAL, p,
                              sizeof p);
            img = read_map16(p, w, h);
            for (size_t i = 0; img && i < (size_t)*w * *h; i++) img[i * 4 + 3] = 65535; // the alpha is the footage's
        }
    }
    if (!img) {
        img = malloc(sizeof(uint16_t) * 4);
        if (!img) return NULL;
        *w = *h = 1;
        static const uint16_t neutral[KP_PBR_KEYS][4] = { { 59110, 59110, 59110, 65535 }, { 32768, 32768, 65535, 65535 },
                                                          { 39321, 0, 0, 65535 } };
        memcpy(img, neutral[which >= 0 && which < KP_PBR_KEYS ? which : 0], sizeof(uint16_t) * 4);
    }
    return img;
}

static uint64_t pbr_hash(const Object* o, int which, int frame) {
    uint64_t h = 1469598103934665603ull;
    int bf = keyplane_pbr_frame(o->keyplane.pbr_dir, frame);
    h = fnv(h, o->keyplane.pbr_dir, strlen(o->keyplane.pbr_dir));
    h = fnv(h, &bf, sizeof bf);
    h = fnv(h, &which, sizeof which);
    h = fnv(h, &g_pbr_rev, sizeof g_pbr_rev);
    return h ? h : 1;
}

static mat4 camera_world(const Scene* s, int plane) {
    int cam = keyplane_camera(s, plane);
    return cam >= 0 ? object_matrix(&s->objects[cam]) : mat4_identity();
}

// The first request of a key (image_cache_get): the frame of the last update.
static uint16_t* provide(const char* key, int* w, int* h, char* err, size_t err_cap) {
    const Scene* s = g_scene;
    int which = -1;
    int plane = plane_of_key_ex(s, key, &which);
    uint16_t* img = NULL;
    if (plane >= 0 && which >= 0) {
        img = pbr_image(&s->objects[plane], which, g_frame, w, h);
        PlaneState* st = state_of(key);
        if (st) st->hash = pbr_hash(&s->objects[plane], which, g_frame);
        if (img) return img;
    }
    if (plane >= 0 && keyplane_frame_rgba16(s, plane, g_frame, camera_world(s, plane), &img, w, h, err, err_cap)) {
        PlaneState* st = state_of(key);
        if (st) st->hash = plane_hash(s, plane, g_frame, camera_world(s, plane));
        return img;
    }
    // no plane (yet): one transparent texel, replaced by the next update
    img = calloc(4, sizeof(uint16_t));
    *w = *h = 1;
    return img;
}

static void ensure_provider(void) {
    if (g_registered) return;
    image_set_key16_provider(KEYPLANE_PREFIX, provide);
    g_registered = true;
}

bool keyplane_update_frames(const Scene* s, int frame, bool wait) {
    (void)wait; // the frames are made at once (their decode waits)
    ensure_provider();
    g_scene = s;
    g_frame = frame;
    bool changed = false;
    for (int i = 0; i < s->object_count; i++) {
        if (!object_is_keyplane(&s->objects[i])) continue;
        char key[TL_IMAGE_PATH_LEN];
        keyplane_key(s->objects[i].name, key, sizeof key);
        if (!image_cache_peek(key)) continue; // nothing shows it
        mat4 cw = camera_world(s, i);
        uint64_t hh = plane_hash(s, i, frame, cw);
        PlaneState* st = state_of(key);
        if (!st || st->hash == hh) continue;
        uint16_t* img = NULL;
        int w = 0, h = 0;
        if (!keyplane_frame_rgba16(s, i, frame, cw, &img, &w, &h, NULL, 0)) continue;
        image_cache_put16(key, img, w, h);
        st->hash = hh;
        changed = true;
    }
    for (int i = 0; i < s->object_count; i++) { // the PBR maps of the frame
        const Object* o = &s->objects[i];
        if (!object_is_keyplane(o) || o->keyplane.shading != KP_SHADE_PBR) continue;
        for (int wk = 0; wk < KP_PBR_KEYS; wk++) {
            char key[TL_IMAGE_PATH_LEN];
            keyplane_pbr_key(o->name, wk, key, sizeof key);
            if (!image_cache_peek(key)) continue;
            uint64_t hh = pbr_hash(o, wk, frame);
            PlaneState* st = state_of(key);
            if (!st || st->hash == hh) continue;
            int w = 0, h = 0;
            uint16_t* img = pbr_image(o, wk, frame, &w, &h);
            if (!img) continue;
            image_cache_put16(key, img, w, h);
            st->hash = hh;
            changed = true;
        }
    }
    return changed;
}

void keyplane_reset(void) {
    free(g_state);
    g_state = NULL;
    g_state_count = g_state_cap = 0;
    g_scene = NULL;
    g_pbr_rev++;
    image_cache_drop_prefix(KEYPLANE_PREFIX);
}

// --- "Recorte -> plano na câmera" -----------------------------------------------------------------------------------

float keyplane_floor_distance(const Scene* s, int plane, mat4 cam_world) {
    const Object* o = &s->objects[plane];
    const Mask* m = keyplane_mask(s, o);
    int cam = keyplane_camera(s, plane);
    KeyPlaneProj p;
    if (!m || cam < 0 || !keyplane_projection(s, cam, cam_world, &p) || m->width <= 0 || m->height <= 0) return 0.0f;
    // the matte at a reduced size: its lowest row with the subject (a foot on the floor)
    int W = m->width, H = m->height;
    float sc = W > H ? 512.0f / (float)W : 512.0f / (float)H;
    if (sc > 1.0f) sc = 1.0f;
    int w = (int)(W * sc + 0.5f), h = (int)(H * sc + 0.5f);
    if (w < 8 || h < 8) return 0.0f;
    float* a = malloc(sizeof(float) * (size_t)w * h);
    if (!a) return 0.0f;
    MaskRasterOptions ro;
    mask_raster_options_default(&ro, w, h, (float)s->frame_current);
    ro.render = true;
    ro.only_layer = o->keyplane.layer >= 0 && o->keyplane.layer < m->layer_count ? o->keyplane.layer : -1;
    float nx = -1, ny = -1;
    if (mask_rasterize(m, &ro, a))
        for (int y = 0; y < h && nx < 0; y++) { // bottom row first
            double sx = 0, sw = 0;
            for (int x = 0; x < w; x++)
                if (a[(size_t)y * w + x] > 0.5f) sx += x + 0.5, sw += 1;
            if (sw >= 2) nx = (float)(sx / sw / w), ny = ((float)y + 0.5f) / (float)h;
        }
    free(a);
    if (nx < 0) return 0.0f;
    // the distorted clip point -> the pinhole's normalized image point (the plane's image is undistorted)
    RefLens L;
    if (clip_lens(s, m->clip, &L)) {
        float xn, yn;
        clip_undistort(&L.cam, L.f, L.cx, L.cy, nx * (float)L.w, (1.0f - ny) * (float)L.h, &xn, &yn);
        nx = (L.cx + L.f * xn) / (float)L.w;
        ny = 1.0f - (L.cy + L.f * yn) / (float)L.h;
    }
    vec3 hit;
    if (!floor_hit(&p, cam_world, nx, ny, &hit)) return 0.0f;
    float depth = 0;
    float ux, uy;
    if (!keyplane_project(&p, hit, &ux, &uy, &depth)) return 0.0f;
    return depth;
}

int keyplane_from_mask(Scene* s, int mask, int layer, int camera, char* err, size_t err_cap) {
    MaskSet* ms = scene_masks(s);
    if (!ms || mask < 0 || mask >= ms->count) {
        if (err) snprintf(err, err_cap, "%s", TR("Nenhuma máscara."));
        return -1;
    }
    const Mask* m = &ms->masks[mask];
    char mask_name[KEYPLANE_MASK_LEN];
    snprintf(mask_name, sizeof mask_name, "%s", m->name);
    if (camera < 0) { // the tracking camera of the mask's clip, else the scene's
        const TrackingData* td = s->tracking;
        for (int i = 0; td && i < td->clip_count && camera < 0; i++)
            if (strcmp(td->clips[i].path, m->clip) == 0) {
                int ci = find_object(s, td->clips[i].objects[0].scene_object_name);
                if (ci >= 0 && s->objects[ci].type == OBJ_CAMERA) camera = ci;
            }
        if (camera < 0) camera = render_find_camera(s);
    }
    if (camera < 0 || camera >= s->object_count || s->objects[camera].type != OBJ_CAMERA) {
        if (err) snprintf(err, err_cap, "%s", TR("Nenhuma câmera: monte a cena do tracking antes."));
        return -1;
    }
    if (layer >= m->layer_count) layer = -1;
    int pi = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    if (pi < 0) {
        if (err) snprintf(err, err_cap, "%s", TR("Sem memória."));
        return -1;
    }
    char name[TL_NAME_LEN];
    snprintf(name, sizeof name, "%s %s", TR("Recorte"), mask_name);
    scene_rename_object(s, pi, name);
    Object* o = &s->objects[pi];
    keyplane_default(&o->keyplane);
    o->keyplane.on = true;
    snprintf(o->keyplane.mask, sizeof o->keyplane.mask, "%s", mask_name);
    o->keyplane.layer = layer;
    if (!scene_set_parent(s, pi, camera, PARENT_OBJECT, NULL, PARENT_SET_NO_INVERSE)) {
        if (err) snprintf(err, err_cap, "%s", TR("Não foi possível prender o plano à câmera."));
        return -1;
    }
    scene_update_world(s);
    float d = keyplane_floor_distance(s, pi, object_matrix(&s->objects[camera]));
    s->objects[pi].keyplane.distance = d > 0.1f && d < 1000.0f ? d : 3.0f;
    keyplane_fit(s, pi);
    scene_update_world(s);
    if (keyplane_build_material(s, pi) < 0) {
        if (err) snprintf(err, err_cap, "%s", TR("Sem espaço para o material."));
        return -1;
    }
    ensure_provider();
    return pi;
}

// --- PBR maps: the bake -------------------------------------------------------------------------------------------------

void keyplane_pbr_default_dir(const char* scene_path, const char* object_name, char* out, size_t cap) {
    if (scene_path && scene_path[0]) {
        const char* dot = strrchr(scene_path, '.');
        const char* sl = strrchr(scene_path, '/');
        const char* bs = strrchr(scene_path, '\\');
        if (bs > sl) sl = bs;
        size_t n = dot && (!sl || dot > sl) ? (size_t)(dot - scene_path) : strlen(scene_path);
        snprintf(out, cap, "%.*s_pbr/%s", (int)n, scene_path, object_name ? object_name : "plano");
    } else {
        char cfg[900];
        if (!tl_config_dir(cfg, sizeof cfg)) snprintf(cfg, sizeof cfg, ".");
        snprintf(out, cap, "%s/keypbr/%s", cfg, object_name ? object_name : "plano");
    }
}

int keyplane_pbr_bake(Scene* s, int plane, int f0, int f1, int step, const KeyPbrParams* p, bool exr,
                      KeyPlaneBakeProgress progress, void* user, KeyPbrReport* rep, char* err, size_t err_cap) {
    char tmp[256];
    if (!err) err = tmp, err_cap = sizeof tmp;
    err[0] = 0;
    if (plane < 0 || plane >= s->object_count || !object_is_keyplane(&s->objects[plane])) {
        snprintf(err, err_cap, "%s", TR("Não é um plano do recorte."));
        return -1;
    }
    Object* o = &s->objects[plane];
    if (!o->keyplane.pbr_dir[0]) {
        snprintf(err, err_cap, "%s", TR("Escolha a pasta dos mapas PBR."));
        return -1;
    }
    tl_make_dirs(o->keyplane.pbr_dir);
    if (step < 1) step = 1;
    if (f1 < f0) f1 = f0;
    int total = (f1 - f0) / step + 1, done = 0;
    mat4 cw = camera_world(s, plane);
    for (int f = f0; f <= f1; f += step) {
        uint16_t* img = NULL;
        int w = 0, h = 0;
        if (!keyplane_frame_rgba16(s, plane, f, cw, &img, &w, &h, err, err_cap)) break;
        size_t n = (size_t)w * h;
        RotoRGB rgb = { w, h, malloc(sizeof(float) * n * 3) };
        float* alpha = malloc(sizeof(float) * n);
        bool ok = rgb.p && alpha;
        for (int y = 0; ok && y < h; y++) // top row first -> row 0 at the bottom
            for (int x = 0; x < w; x++) {
                const uint16_t* q = &img[((size_t)(h - 1 - y) * w + x) * 4];
                size_t d = (size_t)y * w + x;
                for (int k = 0; k < 3; k++) rgb.p[d * 3 + k] = (float)q[k] / 65535.0f;
                alpha[d] = (float)q[3] / 65535.0f;
            }
        free(img);
        KeyPbrMaps maps;
        memset(&maps, 0, sizeof maps);
        if (!ok) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        if (ok) ok = key_pbr_compute(&rgb, alpha, p, &maps, rep, err, err_cap);
        char prefix[KEYPLANE_PBR_LEN + 16];
        snprintf(prefix, sizeof prefix, "%s/f%05d", o->keyplane.pbr_dir, f);
        if (ok) ok = key_pbr_write_maps(prefix, &maps, IMF_PNG, err, err_cap);
        if (ok && exr) ok = key_pbr_write_maps(prefix, &maps, IMF_OPEN_EXR, err, err_cap);
        key_pbr_maps_free(&maps);
        roto_rgb_free(&rgb);
        free(alpha);
        if (!ok) break;
        done++;
        g_pbr_rev++; // the frames' index and the images of the new maps
        if (progress && !progress(user, done, total)) break;
    }
    return err[0] && !done ? -1 : done;
}
