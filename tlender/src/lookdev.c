// Lookdev (plan item I43): see lookdev.h.
#include "lookdev.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "render.h"

static void pivot_name(const Scene* s, int target, char* out, size_t cap) {
    snprintf(out, cap, "Turntable %s", s->objects[target].name);
}

static int find_named(const Scene* s, const char* name, int type) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == type && strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

int lookdev_turntable_pivot(const Scene* s, int target) {
    if (target < 0 || target >= s->object_count) return -1;
    char name[TL_NAME_LEN];
    pivot_name(s, target, name, sizeof name);
    return find_named(s, name, OBJ_EMPTY);
}

int lookdev_turntable(Scene* s, int target, int frames, float elevation_deg) {
    if (target < 0 || target >= s->object_count || frames < 2) return -1;
    vec3 lo, hi;
    object_world_bounds(s, &s->objects[target], &lo, &hi);
    if (!(hi.x >= lo.x)) lo = hi = s->objects[target].loc; // no bounds: its origin
    vec3 center = v3_scale(v3_add(lo, hi), 0.5f);
    float radius = 0.5f * v3_len(v3_sub(hi, lo));
    if (radius < 1e-3f) radius = 1.0f;
    char pname[TL_NAME_LEN], cname[TL_NAME_LEN];
    pivot_name(s, target, pname, sizeof pname);
    snprintf(cname, sizeof cname, "%s Camera", pname);
    int pivot = find_named(s, pname, OBJ_EMPTY);
    if (pivot < 0) {
        pivot = scene_add_empty(s, center);
        if (pivot < 0) return -1;
        snprintf(s->objects[pivot].name, sizeof s->objects[pivot].name, "%s", pname);
    }
    int cam = find_named(s, cname, OBJ_CAMERA);
    if (cam < 0) {
        cam = scene_add_camera(s, v3(0, 0, 0), v3(0, 0, 0));
        if (cam < 0) return -1;
        snprintf(s->objects[cam].name, sizeof s->objects[cam].name, "%s", cname);
    }
    Object* p = &s->objects[pivot];
    p->loc = center;
    p->rot = v3(0, 0, 0);
    // the camera: far enough that the bounding sphere fits the narrower field of view, looking at the pivot
    Object* c = &s->objects[cam];
    float aspect = s->render.res_y > 0 ? (float)s->render.res_x / (float)s->render.res_y : 16.0f / 9.0f;
    float hf = 0.8f, vf = 0.5f;
    render_camera_fov(c->cam_lens_mm, aspect, &hf, &vf);
    float fov = fminf(hf, vf);
    float dist = radius / sinf(0.5f * fov) * 1.1f;
    float e = elevation_deg * TL_PI / 180.0f;
    c->parent = pivot;
    c->parent_type = PARENT_OBJECT;
    c->parent_inv = mat4_identity();
    c->loc = v3(0.0f, -dist * cosf(e), dist * sinf(e));
    c->rot = v3(0.5f * TL_PI - e, 0.0f, 0.0f); // Blender's camera looks down its -Z: +90 degrees on X looks along +Y
    // one turn, linear, from the scene's first frame
    int f0 = s->frame_start;
    Action* a = anim_object_action(s, pivot, 0, true);
    if (a) {
        FCurve* rz = action_find_curve(a, NULL, CH_ROT_Z, NULL);
        if (rz) rz->count = 0; // a turntable made again starts over
    }
    p->rot.z = 0.0f;
    anim_key_object_channels(s, pivot, (float)f0, 1u << CH_ROT_Z, 0, 0);
    p = &s->objects[pivot];
    p->rot.z = 2.0f * TL_PI;
    anim_key_object_channels(s, pivot, (float)(f0 + frames), 1u << CH_ROT_Z, 0, 0);
    a = anim_object_action(s, pivot, 0, false);
    FCurve* rz = a ? action_find_curve(a, NULL, CH_ROT_Z, NULL) : NULL;
    if (rz) {
        for (int k = 0; k < rz->count; k++) rz->keys[k].interp = INTERP_LINEAR;
        rz->post = EXTRAP_LINEAR;
    }
    s->frame_end = f0 + frames - 1;
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return cam;
}

void lookdev_shot_free(LookdevShot* s) {
    free(s->rgb);
    memset(s, 0, sizeof *s);
}

bool lookdev_shot_take(LookdevShot* s, const float* rgb, int w, int h, const char* label) {
    if (!rgb || w <= 0 || h <= 0) return false;
    float* c = malloc(sizeof *c * 3 * (size_t)w * (size_t)h);
    if (!c) return false;
    memcpy(c, rgb, sizeof *c * 3 * (size_t)w * (size_t)h);
    lookdev_shot_free(s);
    s->rgb = c;
    s->w = w, s->h = h;
    snprintf(s->label, sizeof s->label, "%s", label ? label : "");
    return true;
}

static const float* b_pixel(const LookdevAB* ab, int x, int y) {
    int bx = (int)((long long)x * ab->b.w / ab->a.w), by = (int)((long long)y * ab->b.h / ab->a.h);
    return ab->b.rgb + 3 * ((size_t)by * ab->b.w + bx);
}

bool lookdev_compose_ab(const LookdevAB* ab, float* out) {
    if (!ab->a.rgb || !ab->b.rgb) return false;
    int w = ab->a.w, h = ab->a.h;
    float sp = ab->split < 0.0f ? 0.0f : ab->split > 1.0f ? 1.0f : ab->split;
    int cut = (int)(sp * (float)w + 0.5f);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float* o = out + 3 * ((size_t)y * w + x);
            const float* src = x < cut ? ab->a.rgb + 3 * ((size_t)y * w + x) : b_pixel(ab, x, y);
            if (x == cut && cut > 0 && cut < w) o[0] = o[1] = o[2] = 1.0f;
            else o[0] = src[0], o[1] = src[1], o[2] = src[2];
        }
    return true;
}

float lookdev_ab_difference(const LookdevAB* ab) {
    if (!ab->a.rgb || !ab->b.rgb) return 0.0f;
    double d = 0.0;
    for (int y = 0; y < ab->a.h; y++)
        for (int x = 0; x < ab->a.w; x++) {
            const float* p = ab->a.rgb + 3 * ((size_t)y * ab->a.w + x);
            const float* q = b_pixel(ab, x, y);
            d += fabsf(p[0] - q[0]) + fabsf(p[1] - q[1]) + fabsf(p[2] - q[2]);
        }
    return (float)(d / (3.0 * ab->a.w * ab->a.h));
}
