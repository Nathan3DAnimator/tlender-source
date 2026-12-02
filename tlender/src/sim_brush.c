// The velocity brush of the directed simulation (sim_brush.h).
#include "sim_brush.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "physics.h"
#include "scene.h"

void sim_stroke_clear(SimStroke* st) { st->count = 0; }

void sim_stroke_free(SimStroke* st) {
    free(st->s);
    memset(st, 0, sizeof *st);
}

bool sim_stroke_add(SimStroke* st, vec3 pos, float frame, float min_dist) {
    if (st->count > 0) {
        const SimStrokeSample* l = &st->s[st->count - 1];
        if (l->frame == frame && v3_len(v3_sub(pos, l->pos)) < min_dist) return true;
        if (frame < l->frame) frame = l->frame; // the timeline looped or was scrubbed back: the stroke goes on
    }
    if (st->count == st->cap) {
        int cap = st->cap ? st->cap * 2 : 64;
        SimStrokeSample* n = realloc(st->s, sizeof *n * (size_t)cap);
        if (!n) return false;
        st->s = n;
        st->cap = cap;
    }
    st->s[st->count++] = (SimStrokeSample){ pos, frame };
    return true;
}

float sim_stroke_length(const SimStroke* st) {
    float len = 0.0f;
    for (int i = 1; i < st->count; i++) len += v3_len(v3_sub(st->s[i].pos, st->s[i - 1].pos));
    return len;
}

void sim_brush_defaults(SimBrushSettings* b) {
    b->strength = 12.0f;
    b->radius = 0.5f;
    b->still_frames = 12;
}

// Painted with the timeline stopped: every sample has the same frame.
static bool stroke_still(const SimStroke* st) { return st->count > 0 && st->s[st->count - 1].frame - st->s[0].frame < 0.5f; }

bool sim_stroke_range(const SimStroke* st, int still_frames, int* first, int* last) {
    if (!st || st->count == 0) return false;
    int f0 = (int)floorf(st->s[0].frame + 0.5f);
    int f1 = stroke_still(st) ? f0 + (still_frames > 1 ? still_frames : 1) - 1 : (int)floorf(st->s[st->count - 1].frame + 0.5f);
    if (first) *first = f0;
    if (last) *last = f1;
    return true;
}

// The stroke's point at a parameter: by the samples' frames, or by the length along it (0..1) when it was painted still.
static vec3 stroke_point(const SimStroke* st, bool still, float u) {
    if (st->count == 1) return st->s[0].pos;
    if (still) {
        float total = sim_stroke_length(st), want = (u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u) * total, len = 0.0f;
        for (int i = 1; i < st->count; i++) {
            float d = v3_len(v3_sub(st->s[i].pos, st->s[i - 1].pos));
            if (len + d >= want && d > 0.0f) return v3_add(st->s[i - 1].pos, v3_scale(v3_sub(st->s[i].pos, st->s[i - 1].pos), (want - len) / d));
            len += d;
        }
        return st->s[st->count - 1].pos;
    }
    if (u <= st->s[0].frame) return st->s[0].pos;
    for (int i = 1; i < st->count; i++) {
        if (u > st->s[i].frame) continue;
        // the samples of one frame: the last one stands for the frame (where the brush was when the frame ended)
        float span = st->s[i].frame - st->s[i - 1].frame;
        if (span <= 0.0f) continue;
        return v3_add(st->s[i - 1].pos, v3_scale(v3_sub(st->s[i].pos, st->s[i - 1].pos), (u - st->s[i - 1].frame) / span));
    }
    return st->s[st->count - 1].pos;
}

bool sim_stroke_at(const SimStroke* st, int still_frames, float frame, vec3* pos, vec3* dir) {
    int f0, f1;
    if (!sim_stroke_range(st, still_frames, &f0, &f1)) return false;
    bool still = stroke_still(st);
    float span = (float)(f1 - f0);
    // the parameter of a frame, and of a little before and after it for the direction
    float u = still ? (span > 0.0f ? (frame - (float)f0) / span : 0.0f) : frame;
    float du = still ? (span > 0.0f ? 0.5f / span : 0.5f) : 0.5f;
    vec3 p = stroke_point(st, still, u);
    vec3 a = stroke_point(st, still, u - du), b = stroke_point(st, still, u + du);
    vec3 d = v3_sub(b, a);
    if (v3_len(d) < 1e-7f) { // at an end or at a pause: the stroke's nearest direction
        d = v3_sub(stroke_point(st, still, u + 4.0f * du), stroke_point(st, still, u - 4.0f * du));
        if (v3_len(d) < 1e-7f) d = v3_sub(st->s[st->count - 1].pos, st->s[0].pos);
    }
    if (pos) *pos = p;
    if (dir) *dir = v3_len(d) > 1e-9f ? v3_norm(d) : v3(0, 0, 1);
    return true;
}

// Euler XYZ of a frame whose +Z is dir (a Wind field blows along its object's +Z).
static vec3 euler_toward(vec3 dir) {
    vec3 z = v3_norm(dir);
    vec3 up = fabsf(z.z) < 0.99f ? v3(0, 0, 1) : v3(1, 0, 0);
    vec3 x = v3_norm(v3_cross(up, z));
    vec3 y = v3_cross(z, x);
    mat4 m = mat4_identity();
    m.m[0] = x.x, m.m[1] = x.y, m.m[2] = x.z;
    m.m[4] = y.x, m.m[5] = y.y, m.m[6] = y.z;
    m.m[8] = z.x, m.m[9] = z.y, m.m[10] = z.z;
    return mat4_to_euler_xyz(m);
}

int sim_stroke_to_force(Scene* s, const SimStroke* st, const SimBrushSettings* b) {
    int f0, f1;
    if (!s || !b || !sim_stroke_range(st, b->still_frames, &f0, &f1) || sim_stroke_length(st) < 1e-3f) return -1;
    vec3 p0, d0;
    sim_stroke_at(st, b->still_frames, (float)f0, &p0, &d0);
    Object* o = scene_new_object(s, OBJ_EMPTY, "Traço de velocidade", p0);
    if (!o) return -1;
    int obj = (int)(o - s->objects);
    phys_field_defaults(&o->field, FIELD_WIND);
    o->field.strength = b->strength;
    o->field.flow = 0.0f;
    o->field.use_max_distance = true;
    o->field.distance_max = b->radius > 0.01f ? b->radius : 0.01f;
    o->field.falloff_power = 1.0f;
    // a key per frame of the stroke; one before and one after with the scale at zero (the field is off there)
    for (int f = f0 - 1; f <= f1 + 1; f++) {
        float at = (float)(f < f0 ? f0 : f > f1 ? f1 : f);
        vec3 p, d;
        sim_stroke_at(st, b->still_frames, at, &p, &d);
        o = &s->objects[obj];
        o->loc = p;
        o->rot = euler_toward(d);
        o->scale = f < f0 || f > f1 ? v3(0, 0, 0) : v3(1, 1, 1);
        if (anim_key_object(s, obj, (float)f, KEY_ALL, 0, 0) <= 0) return obj; // (kept: an object without keys)
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return obj;
}
