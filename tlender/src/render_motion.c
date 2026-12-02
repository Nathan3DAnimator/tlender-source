#include "render_motion.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature.h"
#include "hair_render.h"
#include "mesh_attr.h"
#include "modifier_eval.h"
#include "shapekey.h"
#include "sim.h"

// --- The values the animation writes, saved and put back (as the exporters do) ---------------------------------------
typedef struct SavedState {
    vec3* ob;     // loc, rot, scale per object
    float** sk;   // per mesh slot: the shape key values and the evaluation time
    Bone** bones; // per armature slot
    float* props;
} SavedState;

static void saved_free(Scene* s, SavedState* st) {
    for (int a = 0; st->bones && a < s->armature_cap; a++) free(st->bones[a]);
    for (int mi = 0; st->sk && mi < s->mesh_cap; mi++) free(st->sk[mi]);
    free(st->ob);
    free(st->bones);
    free(st->sk);
    free(st->props);
    memset(st, 0, sizeof *st);
}

static bool save_state(Scene* s, SavedState* st) {
    memset(st, 0, sizeof *st);
    st->ob = malloc(sizeof(vec3) * 3 * ((size_t)s->object_count + 1));
    st->bones = calloc((size_t)s->armature_cap + 1, sizeof *st->bones);
    st->props = malloc(sizeof(float) * ((size_t)s->rig.prop_count + 1));
    st->sk = calloc((size_t)s->mesh_cap + 1, sizeof *st->sk);
    if (!st->ob || !st->bones || !st->props || !st->sk) return false;
    for (int i = 0; i < s->object_count; i++) {
        st->ob[i * 3] = s->objects[i].loc;
        st->ob[i * 3 + 1] = s->objects[i].rot;
        st->ob[i * 3 + 2] = s->objects[i].scale;
    }
    for (int a = 0; a < s->armature_cap; a++) {
        if (!s->armatures[a].used || !s->armatures[a].bone_count) continue;
        st->bones[a] = malloc(sizeof(Bone) * (size_t)s->armatures[a].bone_count);
        if (!st->bones[a]) return false;
        memcpy(st->bones[a], s->armatures[a].bones, sizeof(Bone) * (size_t)s->armatures[a].bone_count);
    }
    for (int mi = 0; mi < s->mesh_cap; mi++) {
        const ShapeKeys* sk = s->meshes[mi].used ? s->meshes[mi].sk : NULL;
        if (!sk) continue;
        st->sk[mi] = malloc(sizeof(float) * ((size_t)sk->count + 1));
        if (!st->sk[mi]) return false;
        for (int k = 0; k < sk->count; k++) st->sk[mi][k] = sk->keys[k].value;
        st->sk[mi][sk->count] = sk->eval_time;
    }
    for (int p = 0; p < s->rig.prop_count; p++) st->props[p] = s->rig.props[p].value;
    return true;
}

static void restore_state(Scene* s, SavedState* st) {
    for (int i = 0; i < s->object_count; i++) {
        s->objects[i].loc = st->ob[i * 3];
        s->objects[i].rot = st->ob[i * 3 + 1];
        s->objects[i].scale = st->ob[i * 3 + 2];
    }
    for (int a = 0; a < s->armature_cap; a++) {
        if (!st->bones[a]) continue;
        for (int b = 0; b < s->armatures[a].bone_count; b++) {
            Bone* bn = &s->armatures[a].bones[b];
            const Bone* sv = &st->bones[a][b];
            bn->loc = sv->loc;
            memcpy(bn->quat, sv->quat, sizeof bn->quat);
            bn->scale = sv->scale;
            bn->bbone_pose = sv->bbone_pose;
            memcpy(bn->cons, sv->cons, sizeof bn->cons);
        }
    }
    for (int p = 0; p < s->rig.prop_count; p++) s->rig.props[p].value = st->props[p];
    for (int mi = 0; mi < s->mesh_cap; mi++) {
        ShapeKeys* sk = s->meshes[mi].used ? s->meshes[mi].sk : NULL;
        if (!sk || !st->sk[mi]) continue;
        for (int k = 0; k < sk->count; k++) sk->keys[k].value = st->sk[mi][k];
        sk->eval_time = st->sk[mi][sk->count];
    }
}

// --- Transforms ---------------------------------------------------------------------------------------------------------

static float det3(const float* m) { // columns 0, 4, 8 of a mat4
    return m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
}

void render_motion_decompose(mat4 m, float* out) {
    double M[3][3]; // M[c][r]: column c
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++) M[c][r] = m.m[c * 4 + r];
    double sign = det3(m.m) < 0.0f ? -1.0 : 1.0;
    // Polar decomposition (Higham's iteration R <- (R + R^-T) / 2) of sign * M: a proper rotation
    double R[3][3];
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++) R[c][r] = sign * M[c][r];
    for (int it = 0; it < 32; it++) {
        // inverse transpose by cofactors: cof[c] = R[c+1] x R[c+2] (columns), / det
        double cof[3][3];
        for (int c = 0; c < 3; c++) {
            const double* a = R[(c + 1) % 3];
            const double* b = R[(c + 2) % 3];
            cof[c][0] = a[1] * b[2] - a[2] * b[1];
            cof[c][1] = a[2] * b[0] - a[0] * b[2];
            cof[c][2] = a[0] * b[1] - a[1] * b[0];
        }
        double det = R[0][0] * cof[0][0] + R[0][1] * cof[0][1] + R[0][2] * cof[0][2];
        if (fabs(det) < 1e-30) break;
        double diff = 0.0;
        for (int c = 0; c < 3; c++)
            for (int r = 0; r < 3; r++) {
                double n = 0.5 * (R[c][r] + cof[c][r] / det);
                diff += fabs(n - R[c][r]);
                R[c][r] = n;
            }
        if (diff < 1e-12) break;
    }
    // Quaternion of R (w x y z)
    double tr = R[0][0] + R[1][1] + R[2][2], w, x, y, z;
    if (tr > 0.0) {
        double s4 = sqrt(tr + 1.0) * 2.0;
        w = 0.25 * s4;
        x = (R[1][2] - R[2][1]) / s4;
        y = (R[2][0] - R[0][2]) / s4;
        z = (R[0][1] - R[1][0]) / s4;
    } else if (R[0][0] > R[1][1] && R[0][0] > R[2][2]) {
        double s4 = sqrt(1.0 + R[0][0] - R[1][1] - R[2][2]) * 2.0;
        w = (R[1][2] - R[2][1]) / s4;
        x = 0.25 * s4;
        y = (R[1][0] + R[0][1]) / s4;
        z = (R[2][0] + R[0][2]) / s4;
    } else if (R[1][1] > R[2][2]) {
        double s4 = sqrt(1.0 + R[1][1] - R[0][0] - R[2][2]) * 2.0;
        w = (R[2][0] - R[0][2]) / s4;
        x = (R[1][0] + R[0][1]) / s4;
        y = 0.25 * s4;
        z = (R[2][1] + R[1][2]) / s4;
    } else {
        double s4 = sqrt(1.0 + R[2][2] - R[0][0] - R[1][1]) * 2.0;
        w = (R[0][1] - R[1][0]) / s4;
        x = (R[2][0] + R[0][2]) / s4;
        y = (R[2][1] + R[1][2]) / s4;
        z = 0.25 * s4;
    }
    double ql = sqrt(w * w + x * x + y * y + z * z);
    if (ql > 0.0) w /= ql, x /= ql, y /= ql, z /= ql;
    out[KMO_POS] = m.m[12];
    out[KMO_POS + 1] = m.m[13];
    out[KMO_POS + 2] = m.m[14];
    out[KMO_ROT] = (float)w;
    out[KMO_ROT + 1] = (float)x;
    out[KMO_ROT + 2] = (float)y;
    out[KMO_ROT + 3] = (float)z;
    // S = R^T M: column c of S has the dot products of R's columns with M's column c
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++)
            out[KMO_SCALE + c * 3 + r] = (float)(R[r][0] * M[c][0] + R[r][1] * M[c][1] + R[r][2] * M[c][2]);
}

bool render_motion_shutter_table(const float curve[MB_CURVE_POINTS], float* table) {
    bool flat = true;
    for (int i = 0; i < MB_CURVE_POINTS; i++) flat = flat && fabsf(curve[i] - curve[0]) < 1e-6f;
    if (flat) return false;
    enum { STEPS = 4096 };
    double cdf[STEPS + 1];
    cdf[0] = 0.0;
    for (int i = 1; i <= STEPS; i++) {
        double x = (i - 0.5) / STEPS * (MB_CURVE_POINTS - 1);
        int k = (int)x;
        if (k > MB_CURVE_POINTS - 2) k = MB_CURVE_POINTS - 2;
        double y = curve[k] + (curve[k + 1] - curve[k]) * (x - k);
        cdf[i] = cdf[i - 1] + (y > 0.0 ? y : 0.0);
    }
    if (!(cdf[STEPS] > 0.0)) return false; // a closed shutter: as a flat one
    int k = 0;
    for (int i = 0; i < SHUTTER_TABLE_SIZE; i++) {
        double u = (double)i / (SHUTTER_TABLE_SIZE - 1) * cdf[STEPS];
        while (k < STEPS && cdf[k + 1] < u) k++;
        double span = cdf[k + 1] - cdf[k], t = span > 0.0 ? (u - cdf[k]) / span : 0.0;
        if (t > 1.0) t = 1.0;
        table[i] = (float)((k + t) / STEPS);
    }
    return true;
}

static bool mat_close(mat4 a, mat4 b) {
    float scale = 1.0f;
    for (int k = 0; k < 16; k++) scale = fmaxf(scale, fabsf(a.m[k]));
    for (int k = 0; k < 16; k++)
        if (fabsf(a.m[k] - b.m[k]) > 1e-6f * scale) return false;
    return true;
}

static bool cam_close(const RenderCamera* a, const RenderCamera* b) {
    return v3_len(v3_sub(a->pos, b->pos)) < 1e-6f && v3_len(v3_sub(a->fwd, b->fwd)) < 1e-6f &&
           v3_len(v3_sub(a->up, b->up)) < 1e-6f && fabsf(a->half_w - b->half_w) < 1e-7f &&
           fabsf(a->half_h - b->half_h) < 1e-7f;
}

// --- Deformations -------------------------------------------------------------------------------------------------------

// Something at the pose deforms object i's mesh: shape keys or an Armature modifier.
static bool deforms_with_pose(const Scene* s, int i) {
    const Object* o = &s->objects[i];
    if (o->type != OBJ_MESH || o->mesh < 0) return false;
    return shapekeys_active(&s->meshes[o->mesh]) || object_deform_armature(s, o) >= 0;
}

// The vertices object i's render mesh has at the current pose (its space), as scene_evaluate and the modifier stack
// make them; *n of them. NULL without memory.
static vec3* pose_positions(Scene* s, int i, bool final, uint32_t* n) {
    Object* o = &s->objects[i];
    Mesh* r = final ? mods_eval_render(s, i) : NULL;
    if (!r && mods_object_uses_stack(s, i, false)) r = mods_eval_export(s, i, true, false);
    if (r) {
        vec3* out = malloc(sizeof *out * (r->vert_count ? r->vert_count : 1));
        if (out) memcpy(out, r->co, sizeof *out * r->vert_count);
        *n = r->vert_count;
        mods_mesh_delete(r);
        return out;
    }
    Mesh* m = &s->meshes[o->mesh];
    vec3* out = malloc(sizeof *out * (m->vert_count ? m->vert_count : 1));
    if (!out) return NULL;
    *n = m->vert_count;
    bool sk = shapekeys_active(m);
    int ai = object_deform_armature(s, o);
    const Armature* a = ai >= 0 ? object_armature_c(s, &s->objects[ai]) : NULL;
    mat4 inv;
    if (!a || a->bone_count == 0 || m->vgroup_count == 0 || !mat4_inverse(object_matrix(o), &inv)) a = NULL;
    const vec3* in = m->co;
    if (sk) {
        shapekeys_evaluate(m, out);
        in = out;
    }
    if (a) armature_deform_from(a, mat4_mul(inv, object_matrix(&s->objects[ai])), m, in, out);
    else if (!sk) memcpy(out, m->co, sizeof *out * m->vert_count);
    return out;
}

static bool positions_close(const vec3* a, const vec3* b, uint32_t n) {
    float scale = 1.0f;
    for (uint32_t k = 0; k < n; k++) scale = fmaxf(scale, fmaxf(fabsf(a[k].x), fmaxf(fabsf(a[k].y), fabsf(a[k].z))));
    float tol = 1e-5f * scale;
    for (uint32_t k = 0; k < n; k++)
        if (fabsf(a[k].x - b[k].x) > tol || fabsf(a[k].y - b[k].y) > tol || fabsf(a[k].z - b[k].z) > tol) return false;
    return true;
}

// --- Capture ------------------------------------------------------------------------------------------------------------

float render_motion_subframe = 0.0f;

void render_motion_free(RenderMotion* mo) {
    for (int k = 0; mo->hair && k < mo->steps; k++) hair_render_free(&mo->hair[k]);
    free(mo->hair);
    for (int i = 0; mo->co && i < mo->nobj; i++) free(mo->co[i]);
    free(mo->co);
    free(mo->m);
    free(mo->kind);
    free(mo->vcount);
    memset(mo, 0, sizeof *mo);
}

bool render_motion_capture(Scene* s, const Mesh* const* rmesh, bool final, int cam, int w, int h, RenderMotion* mo) {
    memset(mo, 0, sizeof *mo);
    const RenderSettings* rs = &s->render;
    float f = (float)s->frame_current;
    bool blur = rs->motion_blur && rs->mb_shutter > 1e-4f;
    // The footage's rolling shutter without Motion Blur (R5): the interval is the sensor's read-out time around the
    // frame (the solved pose is the middle line's), with no shutter to blur over
    bool roll = !blur && rs->rolling_readout > 1e-5f;
    if (!blur && !roll && !rs->pass_vector) return true;
    int K = 3;
    if (roll) {
        K = 5;
        float sh = rs->rolling_readout;
        for (int k = 0; k < K; k++) mo->frames[k] = f - 0.5f * sh + sh * (float)k / (float)(K - 1);
        mo->interval = sh;
        mo->rolling_only = true;
        blur = true; // the rays get times (one per sensor line)
    } else if (blur) {
        int st = rs->mb_steps < 1 ? 1 : (rs->mb_steps > 3 ? 3 : rs->mb_steps);
        K = (1 << st) + 1; // Cycles' motion steps: an odd count, one position at the middle
        if (K > MB_MAX_STEPS) K = MB_MAX_STEPS;
        float sh = rs->mb_shutter;
        float off = rs->mb_position == MB_POSITION_START ? 0.0f : rs->mb_position == MB_POSITION_END ? -sh : -0.5f * sh;
        for (int k = 0; k < K; k++) mo->frames[k] = f + off + sh * (float)k / (float)(K - 1);
        mo->interval = sh;
    } else { // the Vector pass alone: the previous and the next frame, as Blender's
        for (int k = 0; k < K; k++) mo->frames[k] = f - 1.0f + (float)k;
        mo->interval = 2.0f;
    }
    mo->steps = K;
    mo->blur = blur;
    mo->extra = blur && !roll && rs->mb_extra;
    bool hair_any = false; // S35: the strands at every step (the deformations evaluated there: scene_evaluate)
    for (int i = 0; mo->extra && i < s->object_count; i++)
        hair_any = hair_any || (s->objects[i].type == OBJ_HAIR && object_renders(&s->objects[i]));
    if (hair_any) mo->hair = calloc((size_t)K, sizeof *mo->hair);
    int n = mo->nobj = s->object_count;
    mo->m = malloc(sizeof *mo->m * ((size_t)n * K + 1));
    mo->kind = calloc((size_t)n + 1, 1);
    mo->co = calloc((size_t)n + 1, sizeof *mo->co);
    mo->vcount = calloc((size_t)n + 1, sizeof *mo->vcount);
    mat4* ref = malloc(sizeof *ref * ((size_t)n + 1));
    bool* sim_xform = calloc((size_t)n + 1, sizeof *sim_xform);
    bool* capture = calloc((size_t)n + 1, sizeof *capture); // the deformation can be evaluated at the sub-frames
    SavedState st;
    bool saved = save_state(s, &st);
    if (!mo->m || !mo->kind || !mo->co || !mo->vcount || !ref || !sim_xform || !capture || !saved) {
        if (saved) saved_free(s, &st);
        free(ref);
        free(sim_xform);
        free(capture);
        render_motion_free(mo);
        return false;
    }
    for (int i = 0; i < n; i++) ref[i] = object_matrix(&s->objects[i]);
    RenderCamera cam_ref;
    if (cam >= 0) render_camera_from_scene(s, cam, w, h, &cam_ref);

    // The animation alone at the frame: what differs from the scene as it is comes from a simulation (rigid bodies,
    // cloth...) and is left still; the rest can be evaluated at the sub-frames.
    anim_evaluate_scene(s, f);
    for (int i = 0; i < n; i++) {
        sim_xform[i] = !mat_close(object_matrix(&s->objects[i]), ref[i]);
        const Mesh* rm = rmesh ? rmesh[i] : NULL;
        if (!rm || !deforms_with_pose(s, i)) continue;
        uint32_t c = 0;
        vec3* p = pose_positions(s, i, final, &c);
        capture[i] = p && c == rm->vert_count && positions_close(p, rm->co, c);
        free(p);
        if (capture[i]) {
            mo->vcount[i] = c;
            mo->co[i] = malloc(sizeof(vec3) * (size_t)c * K);
            if (!mo->co[i]) capture[i] = false;
        }
    }
    for (int k = 0; k < K; k++) {
        anim_evaluate_scene(s, mo->frames[k]);
        for (int i = 0; i < n; i++) {
            mo->m[(size_t)i * K + k] = sim_xform[i] ? ref[i] : object_matrix(&s->objects[i]);
            if (!capture[i]) continue;
            uint32_t c = 0;
            vec3* p = pose_positions(s, i, final, &c);
            if (p && c == mo->vcount[i]) memcpy(mo->co[i] + (size_t)k * c, p, sizeof(vec3) * c);
            else capture[i] = false;
            free(p);
        }
        if (cam >= 0) render_camera_from_scene(s, cam, w, h, &mo->cam[k]);
        if (mo->hair) { // the strands on the surfaces as they are at this sub-frame (simulations stay at their frame)
            scene_evaluate(s, 0);
            if (!hair_render_begin(s, &mo->hair[k])) memset(&mo->hair[k], 0, sizeof mo->hair[k]);
        }
    }
    // Put the scene back: the saved values, the world matrices, the simulated transforms
    restore_state(s, &st);
    saved_free(s, &st);
    scene_update_world(s);
    sim_evaluate_stage(s, SIM_STAGE_TRANSFORMS);
    if (mo->hair) scene_evaluate(s, 0); // the deformed meshes of the frame again (as render_motion_scrub_end)

    for (int i = 0; i < n; i++) {
        for (int k = 0; k < K; k++)
            if (!mat_close(mo->m[(size_t)i * K + k], ref[i])) mo->kind[i] |= MOT_XFORM;
        if (capture[i]) {
            uint32_t c = mo->vcount[i];
            for (int k = 1; k < K && !(mo->kind[i] & MOT_DEFORM); k++)
                if (!positions_close(mo->co[i], mo->co[i] + (size_t)k * c, c)) mo->kind[i] |= MOT_DEFORM;
        }
        // A simulated surface with velocities (liquids): its vertices move along them (m/s, world space)
        const Mesh* rm = rmesh ? rmesh[i] : NULL;
        const MeshAttr* va = rm && !(mo->kind[i] & MOT_DEFORM) ? mesh_attr_find(rm, "velocity") : NULL;
        mat4 inv;
        if (va && va->domain == MESH_ATTR_POINT && va->comps == 3 && va->count == rm->vert_count && rm->vert_count &&
            mat4_inverse(ref[i], &inv) && s->fps > 0.0f) {
            free(mo->co[i]);
            uint32_t c = rm->vert_count;
            mo->co[i] = malloc(sizeof(vec3) * (size_t)c * K);
            if (mo->co[i]) {
                mo->vcount[i] = c;
                for (int k = 0; k < K; k++) {
                    float dt = (mo->frames[k] - f) / s->fps;
                    for (uint32_t v = 0; v < c; v++) {
                        vec3 vel = mat4_mul_dir(inv, v3(va->data[v * 3], va->data[v * 3 + 1], va->data[v * 3 + 2]));
                        mo->co[i][(size_t)k * c + v] = v3_add(rm->co[v], v3_scale(vel, dt));
                    }
                }
                mo->kind[i] |= MOT_DEFORM;
                for (int k = 0; k < K; k++) mo->m[(size_t)i * K + k] = ref[i]; // the velocities move it in the world
                mo->kind[i] &= (uint8_t)~MOT_XFORM;
            }
        }
        if (!(mo->kind[i] & MOT_DEFORM)) {
            free(mo->co[i]);
            mo->co[i] = NULL;
        }
    }
    if (cam >= 0)
        for (int k = 0; k < K; k++) mo->cam_moves = mo->cam_moves || !cam_close(&mo->cam[k], &cam_ref);
    free(ref);
    free(sim_xform);
    free(capture);
    return true;
}

// --- Sub-frames for renderers that sample the shutter frame by frame (the Real-Time engine's F12: rt_engine.c) --------

struct RenderMotionScrub {
    SavedState st;
};

RenderMotionScrub* render_motion_scrub_begin(Scene* s) {
    RenderMotionScrub* m = calloc(1, sizeof *m);
    if (!m) return NULL;
    if (!save_state(s, &m->st)) {
        saved_free(s, &m->st);
        free(m);
        return NULL;
    }
    return m;
}

void render_motion_scrub_to(RenderMotionScrub* m, Scene* s, float frame) {
    if (!m) return;
    anim_evaluate_scene(s, frame); // the animation alone: simulations stay at their frame (as render_motion_capture)
    scene_evaluate(s, 0);
}

void render_motion_scrub_end(RenderMotionScrub* m, Scene* s) {
    if (!m) return;
    restore_state(s, &m->st);
    saved_free(s, &m->st);
    free(m);
    scene_update_world(s);
    scene_evaluate(s, 0);
}

float render_motion_shutter_frame(const RenderSettings* rs, float frame, float u, const float* table) {
    float t = u;
    if (table) {
        float x = u * (float)(SHUTTER_TABLE_SIZE - 1);
        int k = (int)x;
        if (k > SHUTTER_TABLE_SIZE - 2) k = SHUTTER_TABLE_SIZE - 2;
        if (k < 0) k = 0;
        t = table[k] + (table[k + 1] - table[k]) * (x - (float)k);
    }
    float sh = rs->mb_shutter;
    float off = rs->mb_position == MB_POSITION_START ? 0.0f : rs->mb_position == MB_POSITION_END ? -sh : -0.5f * sh;
    return frame + off + sh * t;
}
