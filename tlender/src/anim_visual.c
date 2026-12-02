// Visualization and physics help for the animator (anim_visual.h).
#include "anim_visual.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "anim_trail.h"
#include "charmap.h"
#include "joint_limits.h"

// --- Ghosting --------------------------------------------------------------------------------------------------------

static bool object_keyed_at(Scene* s, int object, int frame) {
    AnimFilter f = { false, -1, true, object };
    return anim_keys_any_at(s, &f, (float)frame);
}

int ghost_frames_compute(Scene* s, int object, const GhostSettings* g, int current, int* frames, float* offsets, int cap) {
    int n = 0;
    int step = g->step > 0 ? g->step : 1;
    if (g->mode == GHOST_RANGE) {
        int a = g->range_start, b = g->range_end;
        if (a > b) {
            int t = a;
            a = b, b = t;
        }
        if (b - a > 20000) b = a + 20000;
        for (int f = a; f <= b && n < cap; f += step) {
            if (f == current) continue;
            if (g->only_keys && !object_keyed_at(s, object, f)) continue;
            frames[n] = f;
            offsets[n++] = (float)(f - current);
        }
        // only keys: every key of the range, not only those on the step (step 1 among the keys)
        if (g->only_keys && step > 1) {
            n = 0;
            for (int f = a; f <= b && n < cap; f++) {
                if (f == current || !object_keyed_at(s, object, f)) continue;
                frames[n] = f;
                offsets[n++] = (float)(f - current);
            }
        }
        return n;
    }
    if (g->only_keys) { // the neighboring keyframes of the object (any bone): before ones from the farthest
        AnimFilter f = { false, -1, true, object };
        int before[64], nb = 0;
        float fr = (float)current;
        for (int k = 0; k < g->before && nb < 64; k++) {
            if (!anim_adjacent_key(s, &f, fr, -1, &fr)) break;
            before[nb++] = (int)lroundf(fr);
        }
        for (int k = nb - 1; k >= 0 && n < cap; k--) {
            frames[n] = before[k];
            offsets[n++] = (float)(before[k] - current);
        }
        fr = (float)current;
        for (int k = 0; k < g->after && n < cap; k++) {
            if (!anim_adjacent_key(s, &f, fr, 1, &fr)) break;
            frames[n] = (int)lroundf(fr);
            offsets[n++] = fr - (float)current;
        }
        return n;
    }
    for (int k = g->before; k >= 1 && n < cap; k--) {
        frames[n] = current - k * step;
        offsets[n++] = (float)(-k * step);
    }
    for (int k = 1; k <= g->after && n < cap; k++) {
        frames[n] = current + k * step;
        offsets[n++] = (float)(k * step);
    }
    return n;
}

// --- Arc tracker -------------------------------------------------------------------------------------------------------

bool arc_vertex_track(Scene* s, int object, int vertex, int f0, int f1, int skip_deform, vec3* out) {
    if (object < 0 || object >= s->object_count || vertex < 0 || f1 < f0) return false;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return false;
    AnimStateSave st;
    if (!anim_state_save(s, &st)) return false;
    bool ok = true;
    for (int f = f0; f <= f1 && ok; f++) {
        anim_evaluate_scene(s, (float)f);
        scene_evaluate(s, skip_deform);
        const Mesh* m = object_eval_mesh(s, &s->objects[object]);
        if (!m || (uint32_t)vertex >= m->vert_count) {
            ok = false;
            break;
        }
        out[f - f0] = mat4_mul_point(object_matrix(&s->objects[object]), m->co[vertex]);
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    anim_state_restore(s, &st);
    scene_evaluate(s, skip_deform);
    return ok;
}

bool arc_vertex_driver(const Scene* s, int object, int vertex, int* target, int* bone) {
    if (object < 0 || object >= s->object_count) return false;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return false;
    const Mesh* m = &s->meshes[o->mesh];
    if (vertex < 0 || (uint32_t)vertex >= m->vert_count) return false;
    *target = object;
    *bone = -1;
    int arm = object_deform_armature(s, o);
    if (arm >= 0 && s->objects[arm].type == OBJ_ARMATURE && s->objects[arm].armature >= 0) {
        const Armature* a = &s->armatures[s->objects[arm].armature];
        float best = 0.0f;
        for (int g = 0; g < m->vgroup_count; g++) {
            float w = mesh_weight(m, g, (uint32_t)vertex);
            if (w <= best) continue;
            int b = armature_find_bone(a, m->vgroups[g].name);
            if (b < 0 || !a->bones[b].deform) continue;
            best = w;
            *target = arm;
            *bone = b;
        }
        if (*bone >= 0) return true;
    }
    // parented to a bone: that bone moves it
    if (o->parent >= 0 && o->parent_type == PARENT_BONE && s->objects[o->parent].type == OBJ_ARMATURE &&
        s->objects[o->parent].armature >= 0) {
        const Armature* a = &s->armatures[s->objects[o->parent].armature];
        int b = armature_find_bone(a, o->parent_bone);
        if (b >= 0) {
            *target = o->parent;
            *bone = b;
        }
    }
    return true;
}

int arc_nearest_vertex(const Scene* s, int object, vec3 p) {
    if (object < 0 || object >= s->object_count) return -1;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return -1;
    const Mesh* m = object_eval_mesh(s, o);
    if (!m) return -1;
    mat4 w = object_matrix(o);
    int best = -1;
    float bd = 1e30f;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float d = v3_len(v3_sub(mat4_mul_point(w, m->co[v]), p));
        if (d < bd) bd = d, best = (int)v;
    }
    return best;
}

// --- Spacing chart -----------------------------------------------------------------------------------------------------

int spacing_marks(const FCurve* c, int k, float* frames, float* u, int cap) {
    if (!c || k < 0 || k + 1 >= c->count) return 0;
    const BezKey *a = &c->keys[k], *b = &c->keys[k + 1];
    float dv = b->value - a->value;
    if (fabsf(dv) < 1e-9f) return 0;
    int n = 0;
    for (int f = (int)floorf(a->frame) + 1; (float)f < b->frame - 1e-4f && n < cap; f++) {
        if ((float)f <= a->frame + 1e-4f) continue;
        frames[n] = (float)f;
        u[n++] = (fcurve_eval(c, (float)f) - a->value) / dv;
    }
    return n;
}

void spacing_get_ease(const FCurve* c, int k, float* ease_out, float* ease_in) {
    *ease_out = *ease_in = 0.0f;
    if (!c || k < 0 || k + 1 >= c->count) return;
    const BezKey *a = &c->keys[k], *b = &c->keys[k + 1];
    float dt = b->frame - a->frame, dv = b->value - a->value;
    if (dt <= 0.0f || fabsf(dv) < 1e-9f) return;
    // inverse of spacing_set_ease: e <= 1 from the height, e > 1 from the length of a flat handle
    float h0 = (a->ry - a->value) / dv * 3.0f, h1 = (b->value - b->ly) / dv * 3.0f;
    float l0 = (a->rx - a->frame) / dt, l1 = (b->frame - b->lx) / dt;
    *ease_out = h0 > 1e-4f || l0 <= 1.0f / 3.0f + 1e-4f ? 1.0f - h0 : 1.0f + (l0 - 1.0f / 3.0f) / (0.5f - 1.0f / 3.0f);
    *ease_in = h1 > 1e-4f || l1 <= 1.0f / 3.0f + 1e-4f ? 1.0f - h1 : 1.0f + (l1 - 1.0f / 3.0f) / (0.5f - 1.0f / 3.0f);
}

static void ease_handle(float e, float dt, float dv, float* hx, float* hy) {
    e = e < -1.0f ? -1.0f : (e > 2.0f ? 2.0f : e);
    if (e <= 1.0f) {
        *hx = dt / 3.0f;
        *hy = (1.0f - e) * dv / 3.0f;
    } else { // flat and longer: up to half the segment (the two handles never cross)
        *hx = dt * (1.0f / 3.0f + (e - 1.0f) * (0.5f - 1.0f / 3.0f));
        *hy = 0.0f;
    }
}

bool spacing_set_ease(FCurve* c, int k, float ease_out, float ease_in) {
    if (!c || k < 0 || k + 1 >= c->count) return false;
    BezKey *a = &c->keys[k], *b = &c->keys[k + 1];
    float dt = b->frame - a->frame, dv = b->value - a->value;
    if (dt <= 0.0f) return false;
    float hx, hy;
    ease_handle(ease_out, dt, dv, &hx, &hy);
    a->rx = a->frame + hx;
    a->ry = a->value + hy;
    ease_handle(ease_in, dt, dv, &hx, &hy);
    b->lx = b->frame - hx;
    b->ly = b->value - hy;
    a->interp = INTERP_BEZIER;
    a->hr = HANDLE_FREE;
    b->hl = HANDLE_FREE;
    // the other side of each key: an automatic handle would be recalculated against this one; an aligned one follows
    fcurve_handles_recalc(c);
    a = &c->keys[k], b = &c->keys[k + 1];
    ease_handle(ease_out, dt, dv, &hx, &hy);
    a->rx = a->frame + hx, a->ry = a->value + hy;
    ease_handle(ease_in, dt, dv, &hx, &hy);
    b->lx = b->frame - hx, b->ly = b->value - hy;
    return true;
}

static float u_at(FCurve* c, int k, float frame) {
    float dv = c->keys[k + 1].value - c->keys[k].value;
    return (fcurve_eval(c, frame) - c->keys[k].value) / dv;
}

float spacing_drag_mark(FCurve* c, int k, float frame, float u) {
    if (!c || k < 0 || k + 1 >= c->count) return NAN;
    float t0 = c->keys[k].frame, t1 = c->keys[k + 1].frame;
    if (frame <= t0 || frame >= t1 || fabsf(c->keys[k + 1].value - c->keys[k].value) < 1e-9f) return NAN;
    float eo, ei;
    spacing_get_ease(c, k, &eo, &ei);
    float s = (frame - t0) / (t1 - t0);
    int which = fabsf(s - 0.5f) < 0.02f ? 2 : (s < 0.5f ? 0 : 1); // 0 ease out, 1 ease in, 2 both
    // u at the frame against the moved ease: a larger ease out slows the start (lower u), a larger ease in slows the
    // end (higher u). Bisection over [-1, 2] in the direction that makes u grow.
    float lo = -1.0f, hi = 2.0f;
    for (int it = 0; it < 40; it++) {
        float m = 0.5f * (lo + hi);
        float e0 = which == 1 ? eo : m, e1 = which == 0 ? ei : m;
        if (which == 2) e0 = e1 = m;
        spacing_set_ease(c, k, e0, e1);
        float um = u_at(c, k, frame);
        // which 0: u falls as m grows; which 1: u rises; which 2: u moves toward 0.5
        bool grow;
        if (which == 0) grow = um > u;
        else if (which == 1) grow = um < u;
        else grow = s < 0.5f ? um > u : um < u;
        if (grow) lo = m;
        else hi = m;
    }
    float m = 0.5f * (lo + hi);
    float e0 = which == 1 ? eo : m, e1 = which == 0 ? ei : m;
    if (which == 2) e0 = e1 = m;
    spacing_set_ease(c, k, e0, e1);
    return u_at(c, k, frame);
}

// --- Physics help ------------------------------------------------------------------------------------------------------

vec3 phys_gravity(const Scene* s) {
    if (s->use_gravity && v3_len(s->gravity) > 1e-6f) return s->gravity;
    return v3(0.0f, 0.0f, -9.81f);
}

vec3 phys_ballistic(vec3 p0, vec3 p1, float T, vec3 g, float t) {
    if (T <= 1e-6f) return p0;
    // p(t) = p0 + v t + g t^2 / 2 with p(T) = p1
    vec3 v = v3_sub(v3_scale(v3_sub(p1, p0), 1.0f / T), v3_scale(g, 0.5f * T));
    return v3_add(v3_add(p0, v3_scale(v, t)), v3_scale(g, 0.5f * t * t));
}

static const Armature* char_armature(const Scene* s, int object) {
    const Object* o = &s->objects[object];
    if (o->type == OBJ_ARMATURE && o->armature >= 0) return &s->armatures[o->armature];
    return NULL;
}

int phys_root_bone(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return -1;
    const Armature* a = char_armature(s, object);
    if (!a || !a->bone_count) return -1;
    if (a->charmap) {
        int h = charmap_bone(a, a->charmap, CR_HIPS);
        if (h >= 0) return h;
    }
    int best = -1, best_n = -1;
    for (int b = 0; b < a->bone_count; b++) {
        if (a->bones[b].parent >= 0) continue;
        int n = 0;
        for (int c = 0; c < a->bone_count; c++) {
            int p = c;
            while (p >= 0 && p != b) p = a->bones[p].parent;
            if (p == b && a->bones[c].deform) n++;
        }
        if (n > best_n) best_n = n, best = b;
    }
    return best;
}

// The meshes a character's center of mass is weighed from (mesh_ghost_objects: the object, or what an armature deforms
// or carries).
static bool mesh_com(const Scene* s, int object, vec3* com, vec3* lowest, vec3* support) {
    int objs[64];
    int no = mesh_ghost_objects(s, object, objs, 64);
    double vx = 0, vy = 0, vz = 0, vol = 0, ax = 0, ay = 0, az = 0;
    long cnt = 0;
    float lowz = 1e30f;
    vec3 low = v3(0, 0, 0);
    for (int i = 0; i < no; i++) {
        const Object* o = &s->objects[objs[i]];
        const Mesh* m = object_eval_mesh(s, o);
        if (!m || !m->vert_count) continue;
        mat4 w = object_matrix(o);
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t fs = m->face_start[f], fn = m->face_size[f];
            vec3 p0 = mat4_mul_point(w, m->co[m->loops[fs]]);
            for (uint32_t c = 2; c < fn; c++) {
                vec3 p1 = mat4_mul_point(w, m->co[m->loops[fs + c - 1]]), p2 = mat4_mul_point(w, m->co[m->loops[fs + c]]);
                double v = (double)v3_dot(p0, v3_cross(p1, p2)) / 6.0; // signed volume of the tetrahedron with the origin
                vol += v;
                vx += v * (p0.x + p1.x + p2.x) / 4.0;
                vy += v * (p0.y + p1.y + p2.y) / 4.0;
                vz += v * (p0.z + p1.z + p2.z) / 4.0;
            }
        }
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(w, m->co[v]);
            ax += p.x, ay += p.y, az += p.z, cnt++;
            if (p.z < lowz) lowz = p.z, low = p;
        }
    }
    if (!cnt) return false;
    if (fabs(vol) > 1e-9) *com = v3((float)(vx / vol), (float)(vy / vol), (float)(vz / vol));
    else *com = v3((float)(ax / cnt), (float)(ay / cnt), (float)(az / cnt)); // an open mesh: the vertices' middle
    *lowest = low;
    // the support: the middle of the vertices within 2 cm of the lowest
    double sx = 0, sy = 0, sz = 0;
    long sn = 0;
    for (int i = 0; i < no; i++) {
        const Object* o = &s->objects[objs[i]];
        const Mesh* m = object_eval_mesh(s, o);
        if (!m) continue;
        mat4 w = object_matrix(o);
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(w, m->co[v]);
            if (p.z - lowz > 0.02f) continue;
            sx += p.x, sy += p.y, sz += p.z, sn++;
        }
    }
    *support = sn ? v3((float)(sx / sn), (float)(sy / sn), (float)(sz / sn)) : low;
    return true;
}

static void bone_low(const Armature* a, mat4 w, vec3* lowest, vec3* support) {
    bool any_deform = false;
    for (int b = 0; b < a->bone_count; b++) any_deform = any_deform || a->bones[b].deform;
    float lowz = 1e30f;
    vec3 low = v3(0, 0, 0);
    for (int b = 0; b < a->bone_count; b++) {
        if (any_deform && !a->bones[b].deform) continue;
        vec3 h = mat4_mul_point(w, bone_pose_head(&a->bones[b])), t = mat4_mul_point(w, bone_pose_tail(&a->bones[b]));
        if (h.z < lowz) lowz = h.z, low = h;
        if (t.z < lowz) lowz = t.z, low = t;
    }
    *lowest = low;
    vec3 sum = v3(0, 0, 0);
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) {
        if (any_deform && !a->bones[b].deform) continue;
        vec3 p[2] = { mat4_mul_point(w, bone_pose_head(&a->bones[b])), mat4_mul_point(w, bone_pose_tail(&a->bones[b])) };
        for (int k = 0; k < 2; k++)
            if (p[k].z - lowz <= 0.02f) sum = v3_add(sum, p[k]), n++;
    }
    *support = n ? v3_scale(sum, 1.0f / (float)n) : low;
}

bool phys_sample(Scene* s, int object, int skip_deform, PhysSample* out) {
    (void)skip_deform;
    memset(out, 0, sizeof *out);
    if (object < 0 || object >= s->object_count) return false;
    const Object* o = &s->objects[object];
    const Armature* a = char_armature(s, object);
    mat4 w = object_matrix(o);
    vec3 mlow, msup, mcom;
    bool has_mesh = mesh_com(s, object, &mcom, &mlow, &msup);
    if (a && a->charmap) {
        vec3 com;
        float total = 0.0f;
        if (charmap_center_of_mass(a, a->charmap, &com, &total) && total > 0.0f) {
            out->com = mat4_mul_point(w, com);
            out->source = PHYS_COM_CHARMAP;
        }
    }
    if (!out->source && has_mesh) {
        out->com = mcom;
        out->source = PHYS_COM_MESH;
    }
    if (!out->source && a && a->bone_count) { // the bones by length
        bool any_deform = false;
        for (int b = 0; b < a->bone_count; b++) any_deform = any_deform || a->bones[b].deform;
        vec3 sum = v3(0, 0, 0);
        float mass = 0.0f;
        for (int b = 0; b < a->bone_count; b++) {
            if (any_deform && !a->bones[b].deform) continue;
            vec3 h = bone_pose_head(&a->bones[b]), t = bone_pose_tail(&a->bones[b]);
            float l = v3_len(v3_sub(t, h)) + 1e-4f;
            sum = v3_add(sum, v3_scale(v3_scale(v3_add(h, t), 0.5f), l));
            mass += l;
        }
        if (mass > 0.0f) {
            out->com = mat4_mul_point(w, v3_scale(sum, 1.0f / mass));
            out->source = PHYS_COM_BONES;
        }
    }
    if (!out->source) return false;
    if (has_mesh) {
        out->lowest = mlow;
        out->support = msup;
    } else if (a) {
        bone_low(a, w, &out->lowest, &out->support);
    } else {
        out->lowest = out->support = object_world_pos(o);
    }
    return true;
}

bool phys_sample_range(Scene* s, int object, int f0, int f1, int skip_deform, PhysSample* out) {
    if (f1 < f0) return false;
    AnimStateSave st;
    if (!anim_state_save(s, &st)) return false;
    bool ok = true;
    for (int f = f0; f <= f1 && ok; f++) {
        anim_evaluate_scene(s, (float)f);
        scene_evaluate(s, skip_deform);
        ok = phys_sample(s, object, skip_deform, &out[f - f0]);
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    anim_state_restore(s, &st);
    scene_evaluate(s, skip_deform);
    return ok;
}

float phys_contacts(const PhysSample* smp, int n, float tol, uint8_t* contact) {
    float floor_z = 1e30f;
    for (int i = 0; i < n; i++) floor_z = fminf(floor_z, smp[i].lowest.z);
    for (int i = 0; i < n; i++) contact[i] = smp[i].lowest.z - floor_z <= tol;
    return floor_z;
}

int phys_air_intervals(const uint8_t* contact, int n, int f0, int* out, int cap) {
    int count = 0;
    int i = 0;
    while (i < n && count < cap) {
        if (contact[i]) {
            i++;
            continue;
        }
        int a = i - 1; // the last frame with support (before the air)
        int b = i;
        while (b < n && !contact[b]) b++;
        if (a >= 0 && b < n) {
            out[count * 2] = f0 + a;
            out[count * 2 + 1] = f0 + b;
            count++;
        }
        i = b;
    }
    return count;
}

static vec3 root_point(Scene* s, int object, int bone) { return motion_trail_point(s, object, bone); }

int phys_fix_trajectory(Scene* s, int object, int f0, int f1, int layer, int skip_deform) {
    if (object < 0 || object >= s->object_count || f1 - f0 < 2 || layer < 0 || layer >= s->layer_count || s->layers[layer].lock)
        return 0;
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    int bone = phys_root_bone(s, object);
    PhysSample a, b;
    PhysSample* ends = malloc(sizeof *ends * (size_t)(f1 - f0 + 1));
    if (!ends || !phys_sample_range(s, object, f0, f1, skip_deform, ends)) {
        free(ends);
        return 0;
    }
    a = ends[0], b = ends[f1 - f0];
    free(ends);
    vec3 g = phys_gravity(s);
    float T = (float)(f1 - f0) / fps;
    AnimStateSave st;
    if (!anim_state_save(s, &st)) return 0;
    // the frames around keep their places: keys with their own values just outside and at the ends
    int pins[4] = { f0 - 1, f0, f1, f1 + 1 };
    for (int i = 0; i < 4; i++) {
        anim_evaluate_scene(s, (float)pins[i]);
        scene_update_world(s);
        motion_trail_move_key(s, object, bone, pins[i], root_point(s, object, bone), layer);
    }
    int keyed = 0;
    for (int f = f0 + 1; f < f1; f++) {
        vec3 want = phys_ballistic(a.com, b.com, T, g, (float)(f - f0) / fps);
        for (int it = 0; it < 4; it++) { // the root moves the body, but IK targets and other roots may not follow: iterate
            anim_evaluate_scene(s, (float)f);
            scene_evaluate(s, skip_deform);
            PhysSample now;
            if (!phys_sample(s, object, skip_deform, &now)) break;
            vec3 d = v3_sub(want, now.com);
            if (v3_len(d) < 1e-5f) break;
            vec3 p = root_point(s, object, bone);
            if (motion_trail_move_key(s, object, bone, f, v3_add(p, d), layer) == TRAIL_MOVE_NONE) break;
            if (it == 0) keyed++;
        }
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    anim_state_restore(s, &st);
    anim_evaluate_scene(s, (float)s->frame_current); // the keyed root shows its new keys
    scene_evaluate(s, skip_deform);
    return keyed;
}
