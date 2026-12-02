// The video mocap on characters (mocap_retarget.h, plan item MC10): the clip (what the tracking gave, on the take's
// clock), its tracks in the take (.tlmocap), and the ready skeleton "Mocap Tlender" with the clip's pose on it.
#include "mocap_retarget.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "charmap.h"
#include "face_rig.h"
#include "mesh.h"
#include "mocap_mono.h"
#include "mocap_take.h"
#include "pose_ref.h"
#include "scene.h"
#include "shapekey.h"

// --- The clip ------------------------------------------------------------------------------------------------------------
void mrt_clip_init(MrtClip* c, double fps, int frames) {
    memset(c, 0, sizeof *c);
    c->fps = fps > 0.0 ? fps : 30.0;
    c->frames = frames > 0 ? frames : 0;
    mocap_skel_profile_default(&c->profile, 0.0f);
    for (int h = 0; h < 2; h++) mh_model_default(&c->hand_model[h], 0.0f);
    mf_actor_init(&c->actor);
}

void mrt_clip_free(MrtClip* c) {
    if (!c) return;
    free(c->root), free(c->rot), free(c->body_ok), free(c->contact);
    free(c->hand_rot), free(c->hand_local), free(c->hand_conf);
    free(c->face);
    c->root = c->rot = c->hand_rot = c->hand_local = c->hand_conf = NULL;
    c->body_ok = c->contact = NULL;
    c->face = NULL;
    c->has_body = c->has_contact = c->has_face = c->has_actor = false;
    c->has_hand[0] = c->has_hand[1] = false;
}

static void quat_fill_identity(float* q, size_t n) {
    for (size_t i = 0; i < n; i++) q[i * 4] = 1.0f, q[i * 4 + 1] = q[i * 4 + 2] = q[i * 4 + 3] = 0.0f;
}

bool mrt_clip_alloc_body(MrtClip* c) {
    size_t n = (size_t)(c->frames > 0 ? c->frames : 1);
    if (!c->root) c->root = calloc(n * 3, sizeof(float));
    if (!c->rot) {
        c->rot = malloc(n * MBJ_COUNT * 4 * sizeof(float));
        if (c->rot) quat_fill_identity(c->rot, n * MBJ_COUNT);
    }
    if (!c->body_ok) c->body_ok = calloc(n, 1);
    if (!c->contact) c->contact = calloc(n * 2, 1);
    return c->root && c->rot && c->body_ok && c->contact;
}

bool mrt_clip_alloc_hands(MrtClip* c) {
    size_t n = (size_t)(c->frames > 0 ? c->frames : 1);
    if (!c->hand_rot) {
        c->hand_rot = malloc(n * 2 * 4 * sizeof(float));
        if (c->hand_rot) quat_fill_identity(c->hand_rot, n * 2);
    }
    if (!c->hand_local) {
        c->hand_local = malloc(n * 2 * MH_BONES * 4 * sizeof(float));
        if (c->hand_local) quat_fill_identity(c->hand_local, n * 2 * MH_BONES);
    }
    if (!c->hand_conf) c->hand_conf = calloc(n * 2, sizeof(float));
    return c->hand_rot && c->hand_local && c->hand_conf;
}

bool mrt_clip_alloc_face(MrtClip* c) {
    size_t n = (size_t)(c->frames > 0 ? c->frames : 1);
    if (!c->face) c->face = calloc(n, sizeof(MfFrame));
    return c->face != NULL;
}

bool mrt_clip_set_skel(MrtClip* c, const MocapSkelResult* r, const MocapActorProfile* p, const uint8_t* contacts) {
    if (!r || r->frames < 1 || !r->f) return false;
    if (c->frames == 0) c->frames = r->frames;
    if (!mrt_clip_alloc_body(c)) return false;
    if (p) c->profile = *p;
    int n = r->frames < c->frames ? r->frames : c->frames;
    for (int i = 0; i < n; i++) {
        memcpy(&c->root[i * 3], r->f[i].root, 3 * sizeof(float));
        memcpy(&c->rot[(size_t)i * MBJ_COUNT * 4], r->f[i].rot, MBJ_COUNT * 4 * sizeof(float));
        c->body_ok[i] = r->f[i].used > 0 ? 1 : 0;
    }
    if (contacts) {
        memcpy(c->contact, contacts, (size_t)n * 2);
        c->has_contact = true;
    }
    c->has_body = true;
    return true;
}

bool mrt_clip_set_mono(MrtClip* c, const MocapMonoResult* r, const MocapActorProfile* p) {
    if (!r || r->frames < 1 || !r->rot || !r->joints) return false;
    if (c->frames == 0) c->frames = r->frames;
    if (!mrt_clip_alloc_body(c)) return false;
    if (p) c->profile = *p;
    int n = r->frames < c->frames ? r->frames : c->frames;
    for (int i = 0; i < n; i++) {
        memcpy(&c->root[i * 3], &r->joints[(size_t)i * MBJ_COUNT * 3 + MBJ_HIPS * 3], 3 * sizeof(float));
        memcpy(&c->rot[(size_t)i * MBJ_COUNT * 4], &r->rot[(size_t)i * MBJ_COUNT * 4], MBJ_COUNT * 4 * sizeof(float));
        c->body_ok[i] = 1;
    }
    if (r->contact) {
        memcpy(c->contact, r->contact, (size_t)n * 2);
        c->has_contact = true;
    }
    c->has_body = true;
    return true;
}

bool mrt_clip_set_hand(MrtClip* c, int hand, const MhHandResult* res, int n, const MhHandModel* model) {
    if (hand < 0 || hand > 1 || !res || n < 1) return false;
    if (c->frames == 0) c->frames = n;
    if (!mrt_clip_alloc_hands(c)) return false;
    if (model) c->hand_model[hand] = *model;
    else {
        float len = c->has_body ? mocap_skel_bone_length(&c->profile, hand ? MBJ_R_HAND_TIP : MBJ_L_HAND_TIP) : 0.0f;
        mh_model_default(&c->hand_model[hand], len > 0.05f ? len : 0.0f);
    }
    int m = n < c->frames ? n : c->frames;
    for (int i = 0; i < m; i++) {
        memcpy(&c->hand_rot[((size_t)i * 2 + hand) * 4], res[i].pose.rot, 4 * sizeof(float));
        memcpy(&c->hand_local[((size_t)i * 2 + hand) * MH_BONES * 4], res[i].local, MH_BONES * 4 * sizeof(float));
        c->hand_conf[i * 2 + hand] = res[i].conf;
    }
    c->has_hand[hand] = true;
    return true;
}

bool mrt_clip_set_face(MrtClip* c, const MfFrame* fr, int n, const MfActor* actor) {
    if (!fr || n < 1) return false;
    if (c->frames == 0) c->frames = n;
    if (!mrt_clip_alloc_face(c)) return false;
    int m = n < c->frames ? n : c->frames;
    memcpy(c->face, fr, (size_t)m * sizeof(MfFrame));
    if (actor) c->actor = *actor, c->has_actor = true;
    c->has_face = true;
    return true;
}

static void clip_span(const MrtClip* c, double t, int* i0, int* i1, float* u) {
    double x = t * c->fps;
    if (x <= 0.0 || c->frames < 2) {
        *i0 = *i1 = 0, *u = 0.0f;
        return;
    }
    int i = (int)floor(x);
    if (i >= c->frames - 1) {
        *i0 = *i1 = c->frames - 1, *u = 0.0f;
        return;
    }
    *i0 = i, *i1 = i + 1, *u = (float)(x - i);
}

void mrt_clip_sample_body(const MrtClip* c, double t, float root[3], float (*rot)[4], bool* ok) {
    int i0, i1;
    float u;
    clip_span(c, t, &i0, &i1, &u);
    // a frame nothing tracked: the nearest one that was
    if (c->body_ok && !c->body_ok[i0] && c->body_ok[i1]) i0 = i1, u = 0.0f;
    if (c->body_ok && !c->body_ok[i1] && c->body_ok[i0]) i1 = i0, u = 0.0f;
    if (ok) *ok = c->has_body && c->body_ok && (c->body_ok[i0] || c->body_ok[i1]);
    for (int k = 0; k < 3; k++) root[k] = c->root[i0 * 3 + k] * (1.0f - u) + c->root[i1 * 3 + k] * u;
    for (int j = 0; j < MBJ_COUNT; j++)
        quat_slerp(&c->rot[((size_t)i0 * MBJ_COUNT + j) * 4], &c->rot[((size_t)i1 * MBJ_COUNT + j) * 4], u, rot[j]);
}

// --- The tracks of the take ------------------------------------------------------------------------------------------------
#define MRT_FACE_CH 21 // R 9, T 3, gaze 4, aperture 2, fit_px, conf, ok
#define MRT_HAND_MODEL_FLOATS 35

static int actor_pack(const MfActor* a, float* out) {
    int n = 0;
#define PUT(x) (out ? (out[n] = (float)(x)) : 0), n++
    PUT(a->has_neutral), PUT(a->has_rom), PUT(a->neutral_frames), PUT(a->rom_frames), PUT(a->eye_span_m);
    for (int i = 0; i < MF_LM; i++)
        for (int k = 0; k < 3; k++) PUT(a->neutral[i][k]);
    for (int i = 0; i < MF_ARKIT; i++) PUT(a->shapes0[i]);
    for (int i = 0; i < MF_ARKIT; i++) PUT(a->rom_max[i]);
    for (int e = 0; e < 2; e++)
        for (int k = 0; k < 3; k++) PUT(a->eye_center[e][k]);
    PUT(a->eye_radius);
    for (int e = 0; e < 2; e++) PUT(a->aperture0[e]), PUT(a->aperture_min[e]), PUT(a->aperture_max[e]);
    for (int e = 0; e < 2; e++)
        for (int k = 0; k < 4; k++) PUT(a->gaze_rom[e][k]);
#undef PUT
    return n;
}

static void actor_unpack(MfActor* a, const float* in) {
    int n = 0;
#define GET() in[n++]
    a->has_neutral = GET() != 0.0f, a->has_rom = GET() != 0.0f;
    a->neutral_frames = (int)GET(), a->rom_frames = (int)GET();
    a->eye_span_m = GET();
    for (int i = 0; i < MF_LM; i++)
        for (int k = 0; k < 3; k++) a->neutral[i][k] = GET();
    for (int i = 0; i < MF_ARKIT; i++) a->shapes0[i] = GET();
    for (int i = 0; i < MF_ARKIT; i++) a->rom_max[i] = GET();
    for (int e = 0; e < 2; e++)
        for (int k = 0; k < 3; k++) a->eye_center[e][k] = GET();
    a->eye_radius = GET();
    for (int e = 0; e < 2; e++) a->aperture0[e] = GET(), a->aperture_min[e] = GET(), a->aperture_max[e] = GET();
    for (int e = 0; e < 2; e++)
        for (int k = 0; k < 4; k++) a->gaze_rom[e][k] = GET();
#undef GET
}

static void hand_model_pack(const MhHandModel* m, float* out) {
    int n = 0;
    for (int f = 0; f < 5; f++)
        for (int k = 0; k < 3; k++) out[n++] = m->base[f][k];
    for (int f = 0; f < 5; f++)
        for (int k = 0; k < 3; k++) out[n++] = m->len[f][k];
    for (int k = 0; k < 3; k++) out[n++] = m->thumb_rest[k];
    out[n++] = m->tip_radius, out[n++] = m->hand_length;
}

static void hand_model_unpack(MhHandModel* m, const float* in) {
    int n = 0;
    for (int f = 0; f < 5; f++)
        for (int k = 0; k < 3; k++) m->base[f][k] = in[n++];
    for (int f = 0; f < 5; f++)
        for (int k = 0; k < 3; k++) m->len[f][k] = in[n++];
    for (int k = 0; k < 3; k++) m->thumb_rest[k] = in[n++];
    m->tip_radius = in[n++], m->hand_length = in[n++];
}

static float* add_track(MocapTake* k, const char* name, int kind, int frames, int points, int ch) {
    int t = mocap_take_add_track(k, name, kind, -1, frames, points, ch);
    return t >= 0 ? k->tracks[t].data : NULL;
}

static const MocapTrack* find_track(const MocapTake* k, const char* name, int points, int ch) {
    int t = mocap_take_find_track(k, name, -1);
    if (t < 0) return NULL;
    const MocapTrack* tr = &k->tracks[t];
    if (tr->point_count != points || tr->channels != ch || !tr->data || tr->frame_count < 1) return NULL;
    return tr;
}

bool mrt_clip_to_take(const MrtClip* c, MocapTake* k) {
    if (!c || !k || c->frames < 1) return false;
    int n = c->frames;
    k->fps = c->fps;
    if (c->has_body) {
        float* d = add_track(k, "mrt_body", MOCAP_TRACK_3D, n, MBJ_COUNT + 1, 4);
        float* p = add_track(k, "mrt_profile", MOCAP_TRACK_CURVES, 1, MBJ_COUNT + 1, 3);
        if (!d || !p) return false;
        for (int i = 0; i < n; i++) {
            float* f = &d[(size_t)i * (MBJ_COUNT + 1) * 4];
            memcpy(f, &c->root[i * 3], 3 * sizeof(float));
            f[3] = c->body_ok[i] ? 1.0f : 0.0f;
            memcpy(f + 4, &c->rot[(size_t)i * MBJ_COUNT * 4], MBJ_COUNT * 4 * sizeof(float));
        }
        for (int j = 0; j < MBJ_COUNT; j++) memcpy(&p[j * 3], c->profile.offset[j], 3 * sizeof(float));
        p[MBJ_COUNT * 3] = c->profile.height, p[MBJ_COUNT * 3 + 1] = (float)c->profile.frames_used, p[MBJ_COUNT * 3 + 2] = 0.0f;
        if (c->has_contact) {
            float* q = add_track(k, "mrt_contact", MOCAP_TRACK_CURVES, n, 2, 1);
            if (!q) return false;
            for (int i = 0; i < n * 2; i++) q[i] = c->contact[i] ? 1.0f : 0.0f;
        }
    }
    if (c->has_hand[0] || c->has_hand[1]) {
        float* d = add_track(k, "mrt_hands", MOCAP_TRACK_3D, n, 2 * (MH_BONES + 1), 4);
        float* w = add_track(k, "mrt_hand_conf", MOCAP_TRACK_CURVES, n, 2, 1);
        float* m = add_track(k, "mrt_hand_model", MOCAP_TRACK_CURVES, 1, 2, MRT_HAND_MODEL_FLOATS);
        if (!d || !w || !m) return false;
        for (int i = 0; i < n; i++)
            for (int h = 0; h < 2; h++) {
                float* f = &d[((size_t)i * 2 + h) * (MH_BONES + 1) * 4];
                memcpy(f, &c->hand_rot[((size_t)i * 2 + h) * 4], 4 * sizeof(float));
                memcpy(f + 4, &c->hand_local[((size_t)i * 2 + h) * MH_BONES * 4], MH_BONES * 4 * sizeof(float));
                w[i * 2 + h] = c->has_hand[h] ? c->hand_conf[i * 2 + h] : -1.0f; // -1: the hand was never tracked
            }
        for (int h = 0; h < 2; h++) hand_model_pack(&c->hand_model[h], &m[h * MRT_HAND_MODEL_FLOATS]);
    }
    if (c->has_face) {
        float* d = add_track(k, "mrt_face", MOCAP_TRACK_CURVES, n, 1, MRT_FACE_CH);
        float* a = add_track(k, "arkit52", MOCAP_TRACK_CURVES, n, MF_ARKIT, 2); // calibrated, the network's raw
        float* p = add_track(k, "mrt_face_pts", MOCAP_TRACK_3D, n, MF_LM, 3);
        if (!d || !a || !p) return false;
        for (int i = 0; i < n; i++) {
            const MfFrame* fr = &c->face[i];
            float* f = &d[(size_t)i * MRT_FACE_CH];
            memcpy(f, fr->R, 9 * sizeof(float));
            memcpy(f + 9, fr->T, 3 * sizeof(float));
            memcpy(f + 12, fr->gaze, 4 * sizeof(float));
            f[16] = fr->aperture[0], f[17] = fr->aperture[1], f[18] = fr->fit_px, f[19] = fr->conf, f[20] = fr->ok ? 1.0f : 0.0f;
            for (int s = 0; s < MF_ARKIT; s++) a[((size_t)i * MF_ARKIT + s) * 2] = fr->arkit[s], a[((size_t)i * MF_ARKIT + s) * 2 + 1] = fr->raw[s];
            memcpy(&p[(size_t)i * MF_LM * 3], fr->lm, MF_LM * 3 * sizeof(float));
        }
        if (c->has_actor) {
            int na = actor_pack(&c->actor, NULL);
            float* q = add_track(k, "mrt_actor", MOCAP_TRACK_CURVES, 1, 1, na);
            if (!q) return false;
            actor_pack(&c->actor, q);
        }
    }
    return true;
}

bool mrt_clip_from_take(MrtClip* c, const MocapTake* k) {
    const MocapTrack* body = find_track(k, "mrt_body", MBJ_COUNT + 1, 4);
    const MocapTrack* hands = find_track(k, "mrt_hands", 2 * (MH_BONES + 1), 4);
    const MocapTrack* face = find_track(k, "mrt_face", 1, MRT_FACE_CH);
    int n = body ? body->frame_count : (hands ? hands->frame_count : (face ? face->frame_count : 0));
    mrt_clip_init(c, k->fps, n);
    if (n < 1) return false;
    if (body) {
        if (!mrt_clip_alloc_body(c)) return false;
        for (int i = 0; i < n && i < body->frame_count; i++) {
            const float* f = &body->data[(size_t)i * (MBJ_COUNT + 1) * 4];
            memcpy(&c->root[i * 3], f, 3 * sizeof(float));
            c->body_ok[i] = f[3] > 0.5f;
            memcpy(&c->rot[(size_t)i * MBJ_COUNT * 4], f + 4, MBJ_COUNT * 4 * sizeof(float));
        }
        const MocapTrack* p = find_track(k, "mrt_profile", MBJ_COUNT + 1, 3);
        if (p) {
            for (int j = 0; j < MBJ_COUNT; j++) memcpy(c->profile.offset[j], &p->data[j * 3], 3 * sizeof(float));
            c->profile.height = p->data[MBJ_COUNT * 3];
            c->profile.frames_used = (int)p->data[MBJ_COUNT * 3 + 1];
        }
        const MocapTrack* q = find_track(k, "mrt_contact", 2, 1);
        if (q) {
            for (int i = 0; i < n * 2 && i < q->frame_count * 2; i++) c->contact[i] = q->data[i] > 0.5f;
            c->has_contact = true;
        }
        c->has_body = true;
    }
    if (hands) {
        if (!mrt_clip_alloc_hands(c)) return false;
        const MocapTrack* w = find_track(k, "mrt_hand_conf", 2, 1);
        const MocapTrack* m = find_track(k, "mrt_hand_model", 2, MRT_HAND_MODEL_FLOATS);
        for (int i = 0; i < n && i < hands->frame_count; i++)
            for (int h = 0; h < 2; h++) {
                const float* f = &hands->data[((size_t)i * 2 + h) * (MH_BONES + 1) * 4];
                memcpy(&c->hand_rot[((size_t)i * 2 + h) * 4], f, 4 * sizeof(float));
                memcpy(&c->hand_local[((size_t)i * 2 + h) * MH_BONES * 4], f + 4, MH_BONES * 4 * sizeof(float));
                float conf = w && i < w->frame_count ? w->data[i * 2 + h] : 1.0f;
                if (conf >= 0.0f) c->has_hand[h] = true;
                c->hand_conf[i * 2 + h] = conf > 0.0f ? conf : 0.0f;
            }
        if (m)
            for (int h = 0; h < 2; h++) hand_model_unpack(&c->hand_model[h], &m->data[h * MRT_HAND_MODEL_FLOATS]);
    }
    if (face) {
        if (!mrt_clip_alloc_face(c)) return false;
        const MocapTrack* a = find_track(k, "arkit52", MF_ARKIT, 2);
        const MocapTrack* p = find_track(k, "mrt_face_pts", MF_LM, 3);
        for (int i = 0; i < n && i < face->frame_count; i++) {
            MfFrame* fr = &c->face[i];
            const float* f = &face->data[(size_t)i * MRT_FACE_CH];
            fr->t = (double)i / c->fps;
            memcpy(fr->R, f, 9 * sizeof(float));
            memcpy(fr->T, f + 9, 3 * sizeof(float));
            memcpy(fr->gaze, f + 12, 4 * sizeof(float));
            fr->aperture[0] = f[16], fr->aperture[1] = f[17], fr->fit_px = f[18], fr->conf = f[19], fr->ok = f[20] > 0.5f;
            if (a && i < a->frame_count)
                for (int s = 0; s < MF_ARKIT; s++)
                    fr->arkit[s] = a->data[((size_t)i * MF_ARKIT + s) * 2], fr->raw[s] = a->data[((size_t)i * MF_ARKIT + s) * 2 + 1];
            if (p && i < p->frame_count) memcpy(fr->lm, &p->data[(size_t)i * MF_LM * 3], MF_LM * 3 * sizeof(float));
        }
        int na = actor_pack(&c->actor, NULL);
        const MocapTrack* q = find_track(k, "mrt_actor", 1, na);
        if (q) {
            actor_unpack(&c->actor, q->data);
            c->has_actor = true;
        }
        c->has_face = true;
    }
    return true;
}

// --- MbJoint and LcBone --------------------------------------------------------------------------------------------------
static int mbj_to_lcb(int j) {
    static const int map[MBJ_COUNT] = {
        LCB_HIPS, LCB_SPINE, LCB_CHEST, LCB_UPPER_CHEST, LCB_NECK, LCB_HEAD, -1,
        LCB_LEFT_SHOULDER, LCB_LEFT_UPPER_ARM, LCB_LEFT_LOWER_ARM, LCB_LEFT_HAND, -1,
        LCB_RIGHT_SHOULDER, LCB_RIGHT_UPPER_ARM, LCB_RIGHT_LOWER_ARM, LCB_RIGHT_HAND, -1,
        LCB_LEFT_UPPER_LEG, LCB_LEFT_LOWER_LEG, LCB_LEFT_FOOT, LCB_LEFT_TOES, -1,
        LCB_RIGHT_UPPER_LEG, LCB_RIGHT_LOWER_LEG, LCB_RIGHT_FOOT, LCB_RIGHT_TOES, -1,
    };
    return j >= 0 && j < MBJ_COUNT ? map[j] : -1;
}

// The hand's frame in the T pose (mocap_hands.h: X along the hand, Z out of the palm, the palms down): the left hand a
// half turn about X, the right one about Y.
static void hand_rest_frame(int hand, float q[4]) {
    if (hand == MH_LEFT) q[0] = 0, q[1] = 1, q[2] = 0, q[3] = 0;
    else q[0] = 0, q[1] = 0, q[2] = 1, q[3] = 0;
}

// The thumb's rest frame relative to the hand's (the bones of a rest pose with the hand at the identity).
static void thumb_rest(const MhHandModel* m, int hand, float q[4]) {
    MhPose p;
    float pts[MH_POINTS][3], bones[MH_BONES][4];
    mh_pose_rest(&p, NULL, NULL);
    mh_pose_points(m, hand, &p, pts, bones);
    memcpy(q, bones[0], 4 * sizeof(float));
}

static void q_conj_mul3(const float a[4], const float b[4], const float c[4], float out[4]) { // a * b * c
    float t[4];
    quat_mul(a, b, t);
    quat_mul(t, c, out);
    quat_normalize(out);
}

static void euler_deg_quat(const float e[3], float q[4]) { // X, then Y, then Z (armature axes)
    float qx[4], qy[4], qz[4], t[4];
    quat_from_axis_angle(v3(1, 0, 0), e[0] * TL_PI / 180.0f, qx);
    quat_from_axis_angle(v3(0, 1, 0), e[1] * TL_PI / 180.0f, qy);
    quat_from_axis_angle(v3(0, 0, 1), e[2] * TL_PI / 180.0f, qz);
    quat_mul(qy, qx, t);
    quat_mul(qz, t, q);
}

void mrt_clip_live_frame(const MrtClip* c, double t, const float (*offset_deg)[3], const float* root_offset, LiveFrame* out) {
    livecap_frame_clear(out);
    int i0, i1;
    float u;
    clip_span(c, t, &i0, &i1, &u);
    float G[MBJ_COUNT][4]; // world rotations of the body's joints (for the hands)
    for (int j = 0; j < MBJ_COUNT; j++) quat_identity(G[j]);
    if (c->has_body && c->root && c->rot) {
        float root[3], rot[MBJ_COUNT][4];
        bool ok = false;
        mrt_clip_sample_body(c, t, root, rot, &ok);
        if (ok) {
            for (int j = 0; j < MBJ_COUNT; j++) {
                int b = mbj_to_lcb(j);
                if (offset_deg && (offset_deg[j][0] != 0.0f || offset_deg[j][1] != 0.0f || offset_deg[j][2] != 0.0f)) {
                    float q[4], r[4];
                    euler_deg_quat(offset_deg[j], q);
                    quat_mul(rot[j], q, r);
                    memcpy(rot[j], r, sizeof r);
                }
                int p = mocap_skel_parent(j);
                if (p >= 0) quat_mul(G[p], rot[j], G[j]);
                else memcpy(G[j], rot[j], sizeof G[j]);
                if (b < 0) continue;
                out->has_bone[b] = true;
                memcpy(out->bone_rot[b], rot[j], 4 * sizeof(float));
                // positions: the local offsets (the hips its place in the world)
                if (j == MBJ_HIPS) {
                    out->bone_pos[b] = v3(root[0], root[1], root[2]);
                    if (root_offset) out->bone_pos[b] = v3_add(out->bone_pos[b], v3(root_offset[0], root_offset[1], root_offset[2]));
                } else {
                    out->bone_pos[b] = v3(c->profile.offset[j][0], c->profile.offset[j][1], c->profile.offset[j][2]);
                }
            }
        }
    }
    // the hands: the fingers' rotations turned from the hand's frames to the T pose's (mocap_hands.h; the identity at
    // rest both ways), the hand itself from its tracked frame on the body's forearm
    for (int h = 0; h < 2 && c->hand_local; h++) {
        if (!c->has_hand[h]) continue;
        float conf = c->hand_conf[i0 * 2 + h] * (1.0f - u) + c->hand_conf[i1 * 2 + h] * u;
        float CH[4], TR[4], QT[4], CHi[4], QTi[4];
        hand_rest_frame(h, CH);
        thumb_rest(&c->hand_model[h], h, TR);
        quat_mul(CH, TR, QT);
        quat_conjugate(CH, CHi);
        quat_conjugate(QT, QTi);
        for (int k = 0; k < MH_BONES; k++) {
            float loc[4], L[4], id[4];
            quat_slerp(&c->hand_local[(((size_t)i0 * 2 + h) * MH_BONES + k) * 4], &c->hand_local[(((size_t)i1 * 2 + h) * MH_BONES + k) * 4], u, loc);
            // a hand not seen: the fingers ease toward rest by its confidence (the tracker already held them)
            quat_identity(id);
            if (conf < 1.0f) {
                float tmp[4];
                quat_slerp(id, loc, conf > 0.0f ? 1.0f : 0.0f, tmp);
                memcpy(loc, tmp, sizeof tmp);
            }
            if (k < 3) q_conj_mul3(QT, loc, QTi, L);
            else q_conj_mul3(CH, loc, CHi, L);
            int b = mh_bone_lcb(h, k);
            if (b < 0) continue;
            out->has_bone[b] = true;
            memcpy(out->bone_rot[b], L, sizeof L);
        }
        // the hand: G_hand = H * CH^-1, local to the forearm's world rotation
        if (conf > 0.0f && c->has_body) {
            float H[4], Gh[4], Gfi[4], L[4];
            quat_slerp(&c->hand_rot[((size_t)i0 * 2 + h) * 4], &c->hand_rot[((size_t)i1 * 2 + h) * 4], u, H);
            quat_mul(H, CHi, Gh);
            int fore = h ? MBJ_R_LOWER_ARM : MBJ_L_LOWER_ARM;
            quat_conjugate(G[fore], Gfi);
            quat_mul(Gfi, Gh, L);
            quat_normalize(L);
            int b = h ? LCB_RIGHT_HAND : LCB_LEFT_HAND;
            if (out->has_bone[b]) {
                float body[4];
                memcpy(body, out->bone_rot[b], sizeof body);
                quat_slerp(body, L, conf < 1.0f ? conf : 1.0f, out->bone_rot[b]);
            }
        }
    }
    // the face's values (calibrated)
    if (c->has_face && c->face) {
        const MfFrame* a = &c->face[i0];
        const MfFrame* b = &c->face[i1];
        if (!a->ok && b->ok) a = b;
        if (!b->ok && a->ok) b = a;
        if (a->ok)
            for (int s = 0; s < MF_ARKIT && s < LC_ARKIT_COUNT; s++) {
                out->blend[s] = a->arkit[s] * (1.0f - u) + b->arkit[s] * u;
                out->has_blend[s] = true;
            }
    }
}

// --- The ready skeleton ------------------------------------------------------------------------------------------------
// The 52 ARKit shapes of the head as smooth fields over its front (the head's own frame, normalized: u = x / rx, w =
// (z - cz) / rz; the face looks to -Y). Each shape moves a region; "Left" is the actor's left (+X).
typedef struct HeadShape {
    const char* name;
    float cu, cw, s;      // the region's center and size (normalized)
    float dx, dy, dz;     // the move at the center (normalized by the head's front radius)
    int mode;             // 0 a bump, 1 the lower face (below cw) turning down, 2 toward the region's center in x
} HeadShape;
static const HeadShape k_head_shapes[] = {
    { "eyeBlinkLeft", 0.40f, 0.20f, 0.13f, 0, 0.02f, -0.09f, 0 },    { "eyeLookDownLeft", 0.40f, 0.20f, 0.14f, 0, 0, -0.025f, 0 },
    { "eyeLookInLeft", 0.40f, 0.20f, 0.14f, -0.025f, 0, 0, 0 },      { "eyeLookOutLeft", 0.40f, 0.20f, 0.14f, 0.025f, 0, 0, 0 },
    { "eyeLookUpLeft", 0.40f, 0.20f, 0.14f, 0, 0, 0.025f, 0 },       { "eyeSquintLeft", 0.40f, 0.08f, 0.12f, 0, -0.01f, 0.04f, 0 },
    { "eyeWideLeft", 0.40f, 0.30f, 0.12f, 0, -0.01f, 0.05f, 0 },     { "eyeBlinkRight", -0.40f, 0.20f, 0.13f, 0, 0.02f, -0.09f, 0 },
    { "eyeLookDownRight", -0.40f, 0.20f, 0.14f, 0, 0, -0.025f, 0 },  { "eyeLookInRight", -0.40f, 0.20f, 0.14f, 0.025f, 0, 0, 0 },
    { "eyeLookOutRight", -0.40f, 0.20f, 0.14f, -0.025f, 0, 0, 0 },   { "eyeLookUpRight", -0.40f, 0.20f, 0.14f, 0, 0, 0.025f, 0 },
    { "eyeSquintRight", -0.40f, 0.08f, 0.12f, 0, -0.01f, 0.04f, 0 }, { "eyeWideRight", -0.40f, 0.30f, 0.12f, 0, -0.01f, 0.05f, 0 },
    { "jawForward", 0.0f, -0.62f, 0.40f, 0, -0.06f, 0, 1 },           { "jawLeft", 0.0f, -0.62f, 0.40f, 0.06f, 0, 0, 1 },
    { "jawRight", 0.0f, -0.62f, 0.40f, -0.06f, 0, 0, 1 },             { "jawOpen", 0.0f, -0.45f, 0.40f, 0, 0.04f, -0.22f, 1 },
    { "mouthClose", 0.0f, -0.52f, 0.14f, 0, 0, 0.06f, 0 },           { "mouthFunnel", 0.0f, -0.45f, 0.22f, -0.25f, -0.05f, 0, 2 },
    { "mouthPucker", 0.0f, -0.45f, 0.20f, -0.30f, -0.07f, 0, 2 },     { "mouthLeft", 0.0f, -0.45f, 0.24f, 0.07f, 0, 0, 0 },
    { "mouthRight", 0.0f, -0.45f, 0.24f, -0.07f, 0, 0, 0 },           { "mouthSmileLeft", 0.33f, -0.43f, 0.14f, 0.04f, 0.01f, 0.06f, 0 },
    { "mouthSmileRight", -0.33f, -0.43f, 0.14f, -0.04f, 0.01f, 0.06f, 0 }, { "mouthFrownLeft", 0.33f, -0.48f, 0.14f, 0, 0, -0.05f, 0 },
    { "mouthFrownRight", -0.33f, -0.48f, 0.14f, 0, 0, -0.05f, 0 },    { "mouthDimpleLeft", 0.36f, -0.45f, 0.12f, 0.02f, 0.02f, 0, 0 },
    { "mouthDimpleRight", -0.36f, -0.45f, 0.12f, -0.02f, 0.02f, 0, 0 }, { "mouthStretchLeft", 0.34f, -0.47f, 0.14f, 0.05f, 0, -0.02f, 0 },
    { "mouthStretchRight", -0.34f, -0.47f, 0.14f, -0.05f, 0, -0.02f, 0 }, { "mouthRollLower", 0.0f, -0.52f, 0.14f, 0, 0.03f, 0.01f, 0 },
    { "mouthRollUpper", 0.0f, -0.38f, 0.14f, 0, 0.03f, -0.01f, 0 },   { "mouthShrugLower", 0.0f, -0.55f, 0.16f, 0, -0.01f, 0.035f, 0 },
    { "mouthShrugUpper", 0.0f, -0.38f, 0.14f, 0, -0.01f, 0.03f, 0 },  { "mouthPressLeft", 0.15f, -0.45f, 0.12f, 0, 0.015f, 0, 0 },
    { "mouthPressRight", -0.15f, -0.45f, 0.12f, 0, 0.015f, 0, 0 },    { "mouthLowerDownLeft", 0.15f, -0.53f, 0.12f, 0, 0, -0.05f, 0 },
    { "mouthLowerDownRight", -0.15f, -0.53f, 0.12f, 0, 0, -0.05f, 0 }, { "mouthUpperUpLeft", 0.15f, -0.37f, 0.12f, 0, 0, 0.045f, 0 },
    { "mouthUpperUpRight", -0.15f, -0.37f, 0.12f, 0, 0, 0.045f, 0 },  { "browDownLeft", 0.36f, 0.45f, 0.16f, 0, 0.01f, -0.05f, 0 },
    { "browDownRight", -0.36f, 0.45f, 0.16f, 0, 0.01f, -0.05f, 0 },   { "browInnerUp", 0.0f, 0.45f, 0.20f, 0, 0, 0.06f, 0 },
    { "browOuterUpLeft", 0.55f, 0.42f, 0.14f, 0, 0, 0.05f, 0 },       { "browOuterUpRight", -0.55f, 0.42f, 0.14f, 0, 0, 0.05f, 0 },
    { "cheekPuff", 0.0f, -0.32f, 0.38f, 0, -0.06f, 0, 2 },            { "cheekSquintLeft", 0.48f, -0.05f, 0.14f, 0, -0.01f, 0.04f, 0 },
    { "cheekSquintRight", -0.48f, -0.05f, 0.14f, 0, -0.01f, 0.04f, 0 }, { "noseSneerLeft", 0.14f, -0.05f, 0.10f, 0, -0.01f, 0.035f, 0 },
    { "noseSneerRight", -0.14f, -0.05f, 0.10f, 0, -0.01f, 0.035f, 0 }, { "tongueOut", 0.0f, -0.47f, 0.12f, 0, -0.05f, -0.01f, 0 },
};

static float smooth01(float x) {
    x = clampf(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// The displacement of a head point (normalized; front = -y) for shape sh, in normalized units.
static vec3 head_shape_disp(const HeadShape* sh, float u, float y, float w) {
    float front = smooth01(-y * 2.5f); // only the front of the head moves
    if (front <= 0.0f) return v3(0, 0, 0);
    float du = u - sh->cu, dw = w - sh->cw;
    if (sh->mode == 1) { // the lower face: everything under the line, fading above it
        float below = smooth01((sh->cw + sh->s * 0.25f - w) / (sh->s * 0.5f));
        float side = smooth01(1.0f - fabsf(u) / 0.85f);
        float k = below * side * front;
        // the chin goes further than the cheeks: grows with the distance below the line
        float deep = clampf((sh->cw + 0.1f - w) / 0.6f, 0.3f, 1.0f);
        return v3(sh->dx * k, sh->dy * k, sh->dz * k * deep);
    }
    float g = expf(-(du * du + dw * dw) / (2.0f * sh->s * sh->s)) * front;
    if (sh->mode == 2) return v3(sh->dx * du * g * 3.0f, sh->dy * g, sh->dz * g); // gathered toward the middle
    return v3(sh->dx * g, sh->dy * g, sh->dz * g);
}

// An ellipsoid of rings x segments around center c: semi-axis a along d, r1 along e1, r2 along e2; its vertices in
// vertex group `group` (weight 1).
static void add_ellipsoid(Mesh* m, vec3 c, vec3 d, vec3 e1, vec3 e2, float a, float r1, float r2, int group, int seg, int rings) {
    uint32_t base = m->vert_count;
    uint32_t top = mesh_add_vert(m, v3_add(c, v3_scale(d, a)));
    for (int i = 1; i < rings; i++) {
        float th = TL_PI * (float)i / (float)rings, ct = cosf(th), st = sinf(th);
        for (int j = 0; j < seg; j++) {
            float ph = 2.0f * TL_PI * (float)j / (float)seg;
            vec3 p = v3_add(c, v3_scale(d, a * ct));
            p = v3_add(p, v3_scale(e1, r1 * st * cosf(ph)));
            p = v3_add(p, v3_scale(e2, r2 * st * sinf(ph)));
            mesh_add_vert(m, p);
        }
    }
    uint32_t bottom = mesh_add_vert(m, v3_sub(c, v3_scale(d, a)));
#define RV(i, j) (top + 1 + (uint32_t)((i) - 1) * (uint32_t)seg + (uint32_t)((j) % seg))
    for (int j = 0; j < seg; j++) {
        uint32_t f[3] = { top, RV(1, j + 1), RV(1, j) };
        mesh_add_face(m, f, 3);
    }
    for (int i = 1; i + 1 < rings; i++)
        for (int j = 0; j < seg; j++) {
            uint32_t f[4] = { RV(i, j), RV(i, j + 1), RV(i + 1, j + 1), RV(i + 1, j) };
            mesh_add_face(m, f, 4);
        }
    for (int j = 0; j < seg; j++) {
        uint32_t f[3] = { bottom, RV(rings - 1, j), RV(rings - 1, j + 1) };
        mesh_add_face(m, f, 3);
    }
#undef RV
    if (group >= 0)
        for (uint32_t v = base; v < m->vert_count; v++) mesh_set_weight(m, group, v, 1.0f);
}

// Two axes across a direction: the world's X (or Y when d runs along X) made square to d, and their cross.
static void across(vec3 d, vec3* e1, vec3* e2) {
    vec3 ref = fabsf(d.x) > 0.8f ? v3(0, 1, 0) : v3(1, 0, 0);
    *e1 = v3_norm(v3_sub(ref, v3_scale(d, v3_dot(ref, d))));
    *e2 = v3_norm(v3_cross(d, *e1));
}

static int new_mesh_object(Scene* s, const char* name, Mesh** out) {
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return -1;
    Object* ob = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
    if (!ob) return -1;
    ob->mesh = mi;
    *out = &s->meshes[mi];
    return s->object_count - 1;
}

static void skin_to(Scene* s, int o, int arm) {
    s->objects[o].deform_modifier = true;
    s->objects[o].deform_armature = arm;
    scene_set_parent(s, o, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
}

// The head's ellipsoid in the head joint's frame (k: the head's size over the template's 0.20 m).
#define MRT_HEAD_RX 0.078f
#define MRT_HEAD_RY 0.100f
#define MRT_HEAD_RZ 0.118f
static vec3 head_center(vec3 head_joint, float k) { return v3_add(head_joint, v3(0, -0.01f * k, 0.075f * k)); }

bool mrt_rig_build(Scene* s, const MocapActorProfile* prof, const MhHandModel* hand_model, int flags, vec3 at, const char* name,
                   MrtRig* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    out->arm = out->body = out->head = out->eye[0] = out->eye[1] = -1;
    MocapActorProfile p;
    if (prof) p = *prof;
    else mocap_skel_profile_default(&p, 0.0f);
    // the joints in the T pose (the floor at z = 0 under the hips)
    vec3 J[MBJ_COUNT];
    for (int j = 0; j < MBJ_COUNT; j++) {
        vec3 o = v3(p.offset[j][0], p.offset[j][1], p.offset[j][2]);
        int pa = mocap_skel_parent(j);
        J[j] = pa >= 0 ? v3_add(J[pa], o) : v3(0, 0, o.z);
    }
    float height = J[MBJ_HEAD_TOP].z;
    out->height = height;
    float hk = mocap_skel_bone_length(&p, MBJ_HEAD_TOP) / 0.20f;
    if (!(hk > 0.2f && hk < 5.0f)) hk = height / 1.75f;
    // the fingers: the hand model's rest at each wrist, palms down
    vec3 F[2][MH_POINTS];
    MhHandModel hm[2];
    for (int h = 0; h < 2; h++) {
        if (hand_model) hm[h] = *hand_model;
        else mh_model_default(&hm[h], mocap_skel_bone_length(&p, h ? MBJ_R_HAND_TIP : MBJ_L_HAND_TIP));
        float CH[4], pts[MH_POINTS][3];
        hand_rest_frame(h, CH);
        vec3 w = J[h ? MBJ_R_HAND : MBJ_L_HAND];
        float wr[3] = { w.x, w.y, w.z };
        MhPose rp;
        mh_pose_rest(&rp, wr, CH);
        mh_pose_points(&hm[h], h, &rp, pts, NULL);
        for (int i = 0; i < MH_POINTS; i++) F[h][i] = v3(pts[i][0], pts[i][1], pts[i][2]);
    }
    bool fingers = (flags & MRT_RIG_FINGERS) != 0, face = (flags & MRT_RIG_FACE) != 0;
    int object = scene_add_armature(s, v3(0, 0, 0));
    if (object < 0) return snprintf(err, cap, "sem memória (armature)"), false;
    scene_rename_object(s, object, name && name[0] ? name : MRT_RIG_NAME);
    Armature* a = object_armature(s, &s->objects[object]);
    a->bone_count = 0;
    a->revision++;
    int bone[LCB_COUNT];
    for (int b = 0; b < LCB_COUNT; b++) bone[b] = -1;
    // the body: each joint's bone runs to the next joint of its chain (the hand to the middle finger's base)
    for (int j = 0; j < MBJ_COUNT; j++) {
        int b = mbj_to_lcb(j);
        if (b < 0) continue;
        vec3 tail = J[j + 1];
        if (fingers && (j == MBJ_L_HAND || j == MBJ_R_HAND)) tail = F[j == MBJ_R_HAND][9];
        bone[b] = armature_add_bone(a, livecap_bone_name(b), J[j], tail);
    }
    if (fingers)
        for (int h = 0; h < 2; h++)
            for (int k = 0; k < MH_BONES; k++) {
                int f = k / 3, sg = k % 3, b = mh_bone_lcb(h, k);
                if (b >= 0) bone[b] = armature_add_bone(a, livecap_bone_name(b), F[h][1 + 4 * f + sg], F[h][2 + 4 * f + sg]);
            }
    vec3 hc = head_center(J[MBJ_HEAD], hk);
    if (face) {
        bone[LCB_JAW] = armature_add_bone(a, livecap_bone_name(LCB_JAW), v3_add(hc, v3(0, 0, -0.035f * hk)), v3_add(hc, v3(0, -0.085f * hk, -0.10f * hk)));
        for (int e = 0; e < 2; e++) {
            vec3 ec = v3_add(hc, v3((e ? -0.032f : 0.032f) * hk, -0.080f * hk, 0.025f * hk));
            int b = e ? LCB_RIGHT_EYE : LCB_LEFT_EYE;
            bone[b] = armature_add_bone(a, livecap_bone_name(b), ec, v3_add(ec, v3(0, -0.025f * hk, 0)));
        }
    }
    for (int b = 0; b < LCB_COUNT; b++) {
        if (bone[b] < 0) continue;
        int pa = livecap_bone_parent(b);
        while (pa >= 0 && bone[pa] < 0) pa = livecap_bone_parent(pa);
        if (pa >= 0) armature_set_bone_parent(a, bone[b], bone[pa], false);
    }
    a->active = 0;
    armature_update(a);
    CharMap* m = armature_charmap_ensure(a);
    if (m) {
        charmap_clear(m);
        for (int b = 0; b < LCB_COUNT; b++) {
            if (bone[b] < 0) continue;
            char vrm[48];
            livecap_bone_vrm_name(b, vrm, sizeof vrm);
            int role = charmap_role_from_vrm(vrm);
            if (role > CR_NONE) charmap_set_role(m, role, livecap_bone_name(b), NULL, 1.0f, CSRC_VRM);
        }
        // Unity's thumb (VRM 0.x) is Proximal / Intermediate / Distal from the base: the analyzer's VRM table reads
        // Proximal as VRM 1.0's second bone, so the three are set here
        for (int h = 0; h < 2 && fingers; h++)
            for (int k = 0; k < 3; k++) {
                int b = (h ? LCB_RIGHT_THUMB_PROXIMAL : LCB_LEFT_THUMB_PROXIMAL) + k;
                int role = CR_THUMB1_L + k + (h ? CR_SIDE_COUNT : 0);
                if (bone[b] >= 0) charmap_set_role(m, role, livecap_bone_name(b), NULL, 1.0f, CSRC_VRM);
            }
        m->source = CSRC_VRM;
        snprintf(m->convention, sizeof m->convention, "vmc");
        charmap_update_class(m);
        charpose_update(a, m);
    }
    out->arm = object;
    // the body: an ellipsoid per bone (a mannequin), each on its bone
    if (flags & MRT_RIG_BODY) {
        Mesh* bm = NULL;
        int bo = new_mesh_object(s, "Mocap Tlender: corpo", &bm);
        if (bo < 0) return snprintf(err, cap, "sem memória (corpo)"), false;
        static const float radii[MBJ_COUNT][2] = {
            { 0.15f, 0.10f }, { 0.13f, 0.09f }, { 0.14f, 0.095f }, { 0.155f, 0.10f }, { 0.05f, 0.05f }, { 0, 0 }, { 0, 0 },
            { 0.05f, 0.05f }, { 0.05f, 0.05f }, { 0.04f, 0.04f }, { 0.045f, 0.018f }, { 0, 0 },
            { 0.05f, 0.05f }, { 0.05f, 0.05f }, { 0.04f, 0.04f }, { 0.045f, 0.018f }, { 0, 0 },
            { 0.075f, 0.075f }, { 0.055f, 0.055f }, { 0.045f, 0.035f }, { 0.045f, 0.022f }, { 0, 0 },
            { 0.075f, 0.075f }, { 0.055f, 0.055f }, { 0.045f, 0.035f }, { 0.045f, 0.022f }, { 0, 0 },
        };
        float bk = height / 1.75f;
        for (int j = 0; j < MBJ_COUNT; j++) {
            int b = mbj_to_lcb(j);
            if (b < 0 || bone[b] < 0 || radii[j][0] <= 0.0f) continue;
            const Bone* bn = &a->bones[bone[b]];
            vec3 d = v3_sub(bn->tail, bn->head);
            float len = v3_len(d);
            if (len < 1e-4f) continue;
            d = v3_scale(d, 1.0f / len);
            vec3 e1, e2;
            across(d, &e1, &e2);
            int g = mesh_vgroup_add(bm, livecap_bone_name(b));
            add_ellipsoid(bm, v3_scale(v3_add(bn->head, bn->tail), 0.5f), d, e1, e2, 0.5f * len * 1.15f, radii[j][0] * bk, radii[j][1] * bk, g, 12, 8);
        }
        if (fingers)
            for (int h = 0; h < 2; h++) {
                float fk = hm[h].hand_length / 0.185f;
                for (int k = 0; k < MH_BONES; k++) {
                    int b = mh_bone_lcb(h, k);
                    if (b < 0 || bone[b] < 0) continue;
                    const Bone* bn = &a->bones[bone[b]];
                    vec3 d = v3_sub(bn->tail, bn->head);
                    float len = v3_len(d);
                    if (len < 1e-4f) continue;
                    d = v3_scale(d, 1.0f / len);
                    vec3 e1, e2;
                    across(d, &e1, &e2);
                    int g = mesh_vgroup_add(bm, livecap_bone_name(b));
                    add_ellipsoid(bm, v3_scale(v3_add(bn->head, bn->tail), 0.5f), d, e1, e2, 0.5f * len * 1.1f, 0.0095f * fk, 0.0085f * fk, g, 8, 5);
                }
            }
        mesh_weights_changed(bm);
        mesh_rebuild(bm);
        mesh_set_smooth(bm, true);
        skin_to(s, bo, object);
        out->body = bo;
    }
    // the head: an ellipsoid with the 52 ARKit shape keys, and the eyes on their bones
    if (face) {
        Mesh* hmesh = NULL;
        int ho = new_mesh_object(s, "Mocap Tlender: cabeça", &hmesh);
        if (ho < 0) return snprintf(err, cap, "sem memória (cabeça)"), false;
        int g = mesh_vgroup_add(hmesh, livecap_bone_name(LCB_HEAD));
        add_ellipsoid(hmesh, hc, v3(0, 0, 1), v3(1, 0, 0), v3(0, 1, 0), MRT_HEAD_RZ * hk, MRT_HEAD_RX * hk, MRT_HEAD_RY * hk, g, 40, 28);
        mesh_weights_changed(hmesh);
        mesh_rebuild(hmesh);
        mesh_set_smooth(hmesh, true);
        uint32_t nv = hmesh->vert_count;
        vec3* d = malloc(sizeof *d * (nv ? nv : 1));
        if (!d) return snprintf(err, cap, "sem memória (cabeça)"), false;
        shapekey_add(hmesh, "Basis", false);
        for (int i = 0; i < FACE_ARKIT_COUNT; i++) {
            const char* nm = face_arkit_name(i);
            const HeadShape* sh = NULL;
            for (size_t q = 0; q < sizeof k_head_shapes / sizeof k_head_shapes[0]; q++)
                if (strcmp(k_head_shapes[q].name, nm) == 0) sh = &k_head_shapes[q];
            for (uint32_t v = 0; v < nv; v++) {
                vec3 r = v3_sub(hmesh->co[v], hc);
                float u = r.x / (MRT_HEAD_RX * hk), y = r.y / (MRT_HEAD_RY * hk), w = r.z / (MRT_HEAD_RZ * hk);
                vec3 dd = sh ? head_shape_disp(sh, u, y, w) : v3(0, 0, 0);
                d[v] = v3_scale(dd, MRT_HEAD_RY * hk);
            }
            int key = shapekey_add(hmesh, nm, false);
            if (key >= 0) shapekey_set_offsets(hmesh, key, d);
        }
        free(d);
        skin_to(s, ho, object);
        out->head = ho;
        for (int e = 0; e < 2; e++) {
            int b = e ? LCB_RIGHT_EYE : LCB_LEFT_EYE;
            Mesh* em = NULL;
            int eo = new_mesh_object(s, e ? "Mocap Tlender: olho.R" : "Mocap Tlender: olho.L", &em);
            if (eo < 0) return snprintf(err, cap, "sem memória (olhos)"), false;
            int eg = mesh_vgroup_add(em, livecap_bone_name(b));
            add_ellipsoid(em, a->bones[bone[b]].head, v3(0, -1, 0), v3(1, 0, 0), v3(0, 0, 1), 0.0125f * hk, 0.0125f * hk, 0.0125f * hk, eg, 16, 10);
            mesh_weights_changed(em);
            mesh_rebuild(em);
            mesh_set_smooth(em, true);
            skin_to(s, eo, object);
            out->eye[e] = eo;
        }
    }
    // the whole rig moved to its place
    s->objects[object].loc = v3_add(s->objects[object].loc, at);
    scene_update_world(s);
    if (!livecap_source_find(s, object, &out->lr)) return snprintf(err, cap, "esqueleto sem quadril, coluna ou cabeça"), false;
    return true;
}

bool mrt_rig_find(Scene* s, int arm_obj, MrtRig* out) {
    memset(out, 0, sizeof *out);
    out->arm = out->body = out->head = out->eye[0] = out->eye[1] = -1;
    if (!livecap_source_find(s, arm_obj, &out->lr)) return false;
    out->arm = arm_obj;
    Armature* a = object_armature(s, &s->objects[arm_obj]);
    float top = 0.0f;
    for (int i = 0; a && i < a->bone_count; i++) top = fmaxf(top, fmaxf(a->bones[i].head.z, a->bones[i].tail.z));
    out->height = top;
    for (int o = 0; o < s->object_count; o++) {
        const Object* ob = &s->objects[o];
        if (!object_has_mesh(ob) || !ob->deform_modifier || ob->deform_armature != arm_obj) continue;
        const Mesh* m = &s->meshes[ob->mesh];
        if (m->sk && m->sk->count > 1) out->head = o;
        else if (mesh_vgroup_find(m, livecap_bone_name(LCB_LEFT_EYE)) >= 0 && m->vgroup_count == 1) out->eye[0] = o;
        else if (mesh_vgroup_find(m, livecap_bone_name(LCB_RIGHT_EYE)) >= 0 && m->vgroup_count == 1) out->eye[1] = o;
        else out->body = o;
    }
    return true;
}

// A bone of the ready skeleton turned by an armature-space rotation from its rest (relative to its parent's frame,
// which is the armature's axes in the T pose): the channel rest^-1 * R * rest.
static void rig_turn(Armature* a, const MrtRig* rig, int b, const float R[4]) {
    int ab = rig->lr.bone[b];
    if (ab < 0 || ab >= a->bone_count) return;
    float inv[4], t[4];
    quat_conjugate(rig->lr.rest_q[b], inv);
    quat_mul(inv, R, t);
    quat_mul(t, rig->lr.rest_q[b], a->bones[ab].quat);
    quat_normalize(a->bones[ab].quat);
}

bool mrt_rig_pose_face(Scene* s, const MrtRig* rig, const float arkit[MF_ARKIT]) {
    if (!rig || rig->arm < 0 || !arkit) return false;
    if (rig->head >= 0) {
        Mesh* m = &s->meshes[s->objects[rig->head].mesh];
        for (int i = 0; i < MF_ARKIT; i++) {
            int k = shapekey_find(m, face_arkit_name(i));
            if (k > 0) shapekey_set_value(m, k, arkit[i]);
        }
    }
    Armature* a = object_armature(s, &s->objects[rig->arm]);
    if (!a) return false;
    float R[4];
    quat_from_axis_angle(v3(1, 0, 0), arkit[face_arkit_find("jawOpen")] * TL_DEG2RAD(25.0f), R);
    rig_turn(a, rig, LCB_JAW, R);
    for (int e = 0; e < 2; e++) { // 0 the left eye (+X)
        const char* sd = e ? "Right" : "Left";
        char nm[32];
#define AK(x) (snprintf(nm, sizeof nm, "%s%s", x, sd), arkit[face_arkit_find(nm)])
        float out_ = AK("eyeLookOut"), in_ = AK("eyeLookIn"), up = AK("eyeLookUp"), dn = AK("eyeLookDown");
#undef AK
        float yaw = (e ? (in_ - out_) : (out_ - in_)) * TL_DEG2RAD(30.0f), pitch = (up - dn) * TL_DEG2RAD(25.0f);
        float qy[4], qp[4];
        quat_from_axis_angle(v3(0, 0, 1), yaw, qy);
        quat_from_axis_angle(v3(1, 0, 0), -pitch, qp);
        quat_mul(qy, qp, R);
        rig_turn(a, rig, e ? LCB_RIGHT_EYE : LCB_LEFT_EYE, R);
    }
    armature_update(a);
    scene_update_world(s);
    return true;
}
