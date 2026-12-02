// The mocap test bench's takes (MC4): a mannequin with a known motion rendered by Tlender's own path tracer from up to
// 4 fixed cameras, a drone and a close camera on the face, each source with its own frame rate, start and clock
// drift, its sound delayed the same way; the truth written next to the movies (mocap_bench.h).
//
// The motion is ours and exact: the local rotations of a humanoid (livecap.h's bones, Tlender's axes) as functions of
// time, and the hips moved so that the foot in stance stays still on the floor (integrated at 1 kHz from t = 0), so the
// truth's own feet do not slide. The armature that deforms the render is livecap_scene.c's source skeleton posed by the
// same frame; the generator checks that its joints are where the bench's kinematics put them.
#include "mocap_bench.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "audio.h"
#include "face_rig.h"
#include "hair.h"
#include "image.h"
#include "livecap.h"
#include "livecap_scene.h"
#include "material.h"
#include "mesh.h"
#include "nodes.h"
#include "pose_ref.h"
#include "platform.h"
#include "platform_files.h"
#include "render.h"
#include "scene.h"
#include "shapekey.h"
#include "videoout.h"

// --- Small helpers -------------------------------------------------------------------------------------------------
static uint32_t mb_hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
static float mb_rand01(uint32_t a, uint32_t b) { return (float)(mb_hash(a * 0x9E3779B9U ^ mb_hash(b + 0x632BE5ABU)) >> 8) / 16777216.0f; }
static float mb_smooth(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
static void q_axis(float x, float y, float z, float angle, float q[4]) { quat_from_axis_angle(v3(x, y, z), angle, q); }
static void q_mul2(const float a[4], const float b[4], float out[4]) {
    float t[4];
    quat_mul(a, b, t);
    memcpy(out, t, sizeof t);
}
static vec3 q_apply(const float q[4], vec3 v) { return mat4_mul_dir(mat4_from_quat(q), v); }

// --- The mannequin --------------------------------------------------------------------------------------------------
// Local offsets of the humanoid bones from their parents in the T pose (Tlender's axes: the character's left at +X, its
// front at -Y, Z up; meters). The hips' entry is its rest position.
static const struct { int bone; float x, y, z; } k_rest[] = {
    { LCB_HIPS, 0, 0, 0.95f },           { LCB_SPINE, 0, 0, 0.10f },          { LCB_CHEST, 0, 0, 0.15f },
    { LCB_UPPER_CHEST, 0, 0, 0.12f },    { LCB_NECK, 0, 0, 0.13f },           { LCB_HEAD, 0, 0, 0.10f },
    { LCB_LEFT_SHOULDER, 0.03f, 0, 0.08f }, { LCB_LEFT_UPPER_ARM, 0.12f, 0, 0 }, { LCB_LEFT_LOWER_ARM, 0.27f, 0, 0 },
    { LCB_LEFT_HAND, 0.25f, 0, 0 },
    { LCB_RIGHT_SHOULDER, -0.03f, 0, 0.08f }, { LCB_RIGHT_UPPER_ARM, -0.12f, 0, 0 }, { LCB_RIGHT_LOWER_ARM, -0.27f, 0, 0 },
    { LCB_RIGHT_HAND, -0.25f, 0, 0 },
    { LCB_LEFT_UPPER_LEG, 0.09f, 0, -0.05f }, { LCB_LEFT_LOWER_LEG, 0, 0, -0.42f }, { LCB_LEFT_FOOT, 0, 0, -0.40f },
    { LCB_LEFT_TOES, 0, -0.13f, -0.06f },
    { LCB_RIGHT_UPPER_LEG, -0.09f, 0, -0.05f }, { LCB_RIGHT_LOWER_LEG, 0, 0, -0.42f }, { LCB_RIGHT_FOOT, 0, 0, -0.40f },
    { LCB_RIGHT_TOES, 0, -0.13f, -0.06f },
};
#define MB_REST_COUNT ((int)(sizeof k_rest / sizeof k_rest[0]))
#define MB_ANKLE_Z 0.08f      // the ankle's height over the floor while the foot is planted
#define MB_HEAD_CENTER 0.09f  // the face sphere's center above the head joint
#define MB_HEAD_R 0.11f

// The bench joint of each humanoid bone (heads), and the tips: bone and offset in its frame.
static const int k_joint_bone[MBJ_COUNT] = {
    LCB_HIPS, LCB_SPINE, LCB_CHEST, LCB_UPPER_CHEST, LCB_NECK, LCB_HEAD, -1,
    LCB_LEFT_SHOULDER, LCB_LEFT_UPPER_ARM, LCB_LEFT_LOWER_ARM, LCB_LEFT_HAND, -1,
    LCB_RIGHT_SHOULDER, LCB_RIGHT_UPPER_ARM, LCB_RIGHT_LOWER_ARM, LCB_RIGHT_HAND, -1,
    LCB_LEFT_UPPER_LEG, LCB_LEFT_LOWER_LEG, LCB_LEFT_FOOT, LCB_LEFT_TOES, -1,
    LCB_RIGHT_UPPER_LEG, LCB_RIGHT_LOWER_LEG, LCB_RIGHT_FOOT, LCB_RIGHT_TOES, -1,
};
static const struct { int joint, bone; float x, y, z; } k_tips[] = {
    { MBJ_HEAD_TOP, LCB_HEAD, 0, 0, 0.20f },
    { MBJ_L_HAND_TIP, LCB_LEFT_HAND, 0.18f, 0, 0 },  { MBJ_R_HAND_TIP, LCB_RIGHT_HAND, -0.18f, 0, 0 },
    { MBJ_L_TOE_TIP, LCB_LEFT_TOES, 0, -0.06f, 0 },  { MBJ_R_TOE_TIP, LCB_RIGHT_TOES, 0, -0.06f, 0 },
};

typedef struct MbPose {
    float rot[LCB_COUNT][4]; // local rotations (identity in the T pose)
    vec3 hips;               // the hips' position (world)
    bool has[LCB_COUNT];
} MbPose;

// The walk's parameters
#define MB_GAIT_HZ 0.8f
#define MB_TURN 0.30f         // rad/s
#define MB_START_X (-1.7f)
#define MB_START_Y 0.6f

// Local rotations at time t (the hips' position not set).
static void mb_rotations(double td, MbPose* p) {
    float t = (float)td;
    for (int b = 0; b < LCB_COUNT; b++) quat_identity(p->rot[b]), p->has[b] = false;
    for (int i = 0; i < MB_REST_COUNT; i++) p->has[k_rest[i].bone] = true;
    float ph = 2.0f * TL_PI * MB_GAIT_HZ * t, sp = sinf(ph), cp = cosf(ph);
    float q[4], r[4];
    // hips: heading (a slow turn to the left), a little roll and bob of the pelvis
    float heading = MB_TURN * t;
    q_axis(0, 0, 1, heading, q);
    q_axis(0, 1, 0, 0.05f * sp, r);
    q_mul2(q, r, q);
    q_axis(1, 0, 0, -0.04f, r); // leaning slightly forward
    q_mul2(q, r, p->rot[LCB_HIPS]);
    // legs: swing about X (negative = forward), the knee bends in the swing, the foot kept about flat
    for (int side = 0; side < 2; side++) {
        float s = side == 0 ? 1.0f : -1.0f; // left leg in phase, right leg opposite
        float swing = -0.35f * s * sp;
        float cs = s * cp; // > 0: this leg moves forward (swing phase)
        float knee = 0.10f + 0.65f * (cs > 0.0f ? cs * cs : 0.0f);
        int ul = side == 0 ? LCB_LEFT_UPPER_LEG : LCB_RIGHT_UPPER_LEG;
        int ll = side == 0 ? LCB_LEFT_LOWER_LEG : LCB_RIGHT_LOWER_LEG;
        int ft = side == 0 ? LCB_LEFT_FOOT : LCB_RIGHT_FOOT;
        int to = side == 0 ? LCB_LEFT_TOES : LCB_RIGHT_TOES;
        q_axis(1, 0, 0, swing, p->rot[ul]);
        q_axis(1, 0, 0, knee, p->rot[ll]);
        q_axis(1, 0, 0, -(swing + knee) * 0.85f, p->rot[ft]);
        q_axis(1, 0, 0, cs > 0.0f ? -0.2f * cs : 0.0f, p->rot[to]);
    }
    // spine and chest twist against the hips, the head nods and looks around
    q_axis(0, 0, 1, -0.10f * sp, p->rot[LCB_SPINE]);
    q_axis(0, 0, 1, -0.06f * sp, p->rot[LCB_CHEST]);
    q_axis(1, 0, 0, 0.05f, p->rot[LCB_UPPER_CHEST]);
    q_axis(0, 0, 1, 0.45f * sinf(0.9f * t + 0.4f), q);
    q_axis(1, 0, 0, 0.12f * sinf(2.0f * ph) + 0.08f * sinf(1.3f * t), r);
    q_mul2(q, r, p->rot[LCB_HEAD]);
    q_axis(1, 0, 0, -0.06f, p->rot[LCB_NECK]);
    // arms: lowered from the T pose, swinging against the legs, elbows bent; the right arm rises and waves in the
    // 1.3 s to 3.1 s of every 6 s
    float wave = mb_smooth(1.3f, 1.7f, fmodf(t, 6.0f)) * (1.0f - mb_smooth(2.6f, 3.1f, fmodf(t, 6.0f)));
    for (int side = 0; side < 2; side++) {
        float s = side == 0 ? 1.0f : -1.0f;
        int ua = side == 0 ? LCB_LEFT_UPPER_ARM : LCB_RIGHT_UPPER_ARM;
        int la = side == 0 ? LCB_LEFT_LOWER_ARM : LCB_RIGHT_LOWER_ARM;
        int hd = side == 0 ? LCB_LEFT_HAND : LCB_RIGHT_HAND;
        float swing = 0.35f * s * sp;
        float lower = 1.20f;
        float elbow = 0.35f + 0.20f * (0.5f + 0.5f * s * sp);
        if (side == 1 && wave > 0.0f) {
            lower = 1.20f + (-0.55f - 1.20f) * wave; // up to ~30 degrees above the horizontal
            swing *= 1.0f - wave;
            elbow = elbow + (1.30f - elbow) * wave;
        }
        q_axis(0, 1, 0, s * lower, q);
        q_axis(1, 0, 0, swing, r);
        q_mul2(r, q, p->rot[ua]);
        // the elbow: forward flexion about the local Z (negative for the left arm), the wave about the local X
        q_axis(0, 0, 1, -s * elbow, q);
        if (side == 1 && wave > 0.0f) {
            q_axis(0, 1, 0, -1.0f * wave, r); // forearm up
            q_mul2(r, q, q);
            q_axis(1, 0, 0, 0.45f * wave * sinf(2.0f * TL_PI * 2.2f * t), r);
            q_mul2(q, r, q);
        }
        memcpy(p->rot[la], q, sizeof q);
        q_axis(0, 1, 0, -s * 0.15f * sinf(ph + 0.6f), p->rot[hd]);
    }
}

static vec3 mb_rest_offset(int bone) {
    for (int i = 0; i < MB_REST_COUNT; i++)
        if (k_rest[i].bone == bone) return v3(k_rest[i].x, k_rest[i].y, k_rest[i].z);
    return v3(0, 0, 0);
}

// The kinematics of the sender (livecap.h's convention): head[b] = head[parent] + R(parent) * offset, global rotation
// = parent's * local. hips_at: the hips' position; out heads and global rotations of every bone present.
static void mb_fk(const MbPose* p, vec3 hips_at, vec3* head, float (*g)[4]) {
    bool done[LCB_COUNT] = { false };
    for (int pass = 0; pass < 8; pass++)
        for (int i = 0; i < MB_REST_COUNT; i++) {
            int b = k_rest[i].bone;
            if (done[b]) continue;
            int par = livecap_bone_parent(b);
            while (par >= 0 && !p->has[par]) par = livecap_bone_parent(par);
            if (par >= 0 && !done[par]) continue;
            if (par < 0) {
                head[b] = hips_at;
                memcpy(g[b], p->rot[b], sizeof g[b]);
            } else {
                head[b] = v3_add(head[par], q_apply(g[par], mb_rest_offset(b)));
                quat_mul(g[par], p->rot[b], g[b]);
            }
            done[b] = true;
        }
}

// The hips' path: integrated at 1 kHz so that the lower foot (the one in stance) stays still. Kept for the longest
// time asked so far.
#define MB_PATH_RATE 1000.0
static struct {
    int count;
    float* xyz; // count * 3
} g_path;

static bool mb_path_ensure(double t) {
    int need = (int)ceil(fmax(t, 0.0) * MB_PATH_RATE) + 2;
    if (need <= g_path.count) return true;
    int n = need + (int)(5.0 * MB_PATH_RATE);
    float* xyz = realloc(g_path.xyz, (size_t)n * 3 * sizeof(float));
    if (!xyz) return false;
    g_path.xyz = xyz;
    // recompute from zero (deterministic, whatever was asked before)
    MbPose p;
    vec3 head[LCB_COUNT];
    float g[LCB_COUNT][4];
    vec3 hips = v3(MB_START_X, MB_START_Y, 0.0f);
    vec3 prev_l = v3(0, 0, 0), prev_r = v3(0, 0, 0);
    for (int i = 0; i < n; i++) {
        mb_rotations(i / MB_PATH_RATE, &p);
        mb_fk(&p, v3(0, 0, 0), head, g);
        vec3 l = head[LCB_LEFT_FOOT], r = head[LCB_RIGHT_FOOT];
        if (i > 0) {
            // the foot that was lower at the previous step is the one in stance: the hips move against it
            bool left = prev_l.z <= prev_r.z;
            vec3 d = left ? v3_sub(l, prev_l) : v3_sub(r, prev_r);
            hips.x -= d.x;
            hips.y -= d.y;
        }
        hips.z = MB_ANKLE_Z - fminf(l.z, r.z);
        xyz[i * 3 + 0] = hips.x, xyz[i * 3 + 1] = hips.y, xyz[i * 3 + 2] = hips.z;
        prev_l = l, prev_r = r;
    }
    g_path.count = n;
    return true;
}

// The whole pose at time t.
static void mb_pose_at(double t, MbPose* p) {
    mb_rotations(t, p);
    p->hips = v3(MB_START_X, MB_START_Y, 0.95f);
    if (t <= 0.0 || !mb_path_ensure(t)) {
        if (mb_path_ensure(0.0)) p->hips = v3(g_path.xyz[0], g_path.xyz[1], g_path.xyz[2]);
        return;
    }
    double x = t * MB_PATH_RATE;
    int i = (int)floor(x);
    float f = (float)(x - i);
    const float* a = &g_path.xyz[i * 3];
    const float* b = &g_path.xyz[(i + 1) * 3];
    p->hips = v3(a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f);
}

static void mb_joints_of_pose(const MbPose* p, float* out) {
    vec3 head[LCB_COUNT];
    float g[LCB_COUNT][4];
    mb_fk(p, p->hips, head, g);
    for (int j = 0; j < MBJ_COUNT; j++) {
        int b = k_joint_bone[j];
        if (b >= 0) out[j * 3] = head[b].x, out[j * 3 + 1] = head[b].y, out[j * 3 + 2] = head[b].z;
    }
    for (size_t i = 0; i < sizeof k_tips / sizeof k_tips[0]; i++) {
        int b = k_tips[i].bone;
        vec3 w = v3_add(head[b], q_apply(g[b], v3(k_tips[i].x, k_tips[i].y, k_tips[i].z)));
        int j = k_tips[i].joint;
        out[j * 3] = w.x, out[j * 3 + 1] = w.y, out[j * 3 + 2] = w.z;
    }
}

void mb_motion_joints(double t, float* out) {
    MbPose p;
    mb_pose_at(t, &p);
    mb_joints_of_pose(&p, out);
}

// --- The face's known values ----------------------------------------------------------------------------------------
// Each shape: mostly at rest, active now and then (a slow sine shifted down and clamped), the blinks as quick pulses,
// the jaw talking in syllables (the same curve drives the voice in the sound).
static float mb_jaw(double t) {
    float syl = 0.5f + 0.5f * sinf((float)(2.0 * TL_PI * 3.1 * t));
    float phrase = mb_smooth(0.15f, 0.45f, 0.5f + 0.5f * sinf((float)(2.0 * TL_PI * 0.23 * t + 0.7)));
    return clampf(syl * phrase * 0.8f, 0.0f, 1.0f);
}

void mb_motion_face(double t, uint32_t seed, float* out) {
    for (int i = 0; i < MB_FACE_COUNT; i++) {
        float f = 0.15f + 0.6f * mb_rand01(seed + 11u, (uint32_t)i);
        float ph = 6.2832f * mb_rand01(seed + 23u, (uint32_t)i);
        float amp = 0.7f + 0.6f * mb_rand01(seed + 37u, (uint32_t)i);
        float base = -0.55f + 0.35f * mb_rand01(seed + 41u, (uint32_t)i);
        float v = base + amp * (0.5f + 0.5f * sinf((float)(2.0 * TL_PI * f * t) + ph));
        out[i] = clampf(v, 0.0f, 1.0f);
    }
    // blinks every ~1.7 s (both eyes), 0.18 s long
    double period = 1.7, b = fmod(t + 0.35, period);
    float blink = b < 0.18 ? sinf((float)(TL_PI * b / 0.18)) : 0.0f;
    int bl = face_arkit_find("eyeBlinkLeft"), br = face_arkit_find("eyeBlinkRight");
    if (bl >= 0) out[bl] = fmaxf(out[bl] * 0.3f, blink);
    if (br >= 0) out[br] = fmaxf(out[br] * 0.3f, blink);
    int jo = face_arkit_find("jawOpen"), mc = face_arkit_find("mouthClose");
    if (jo >= 0) out[jo] = mb_jaw(t);
    if (mc >= 0) out[mc] = fminf(out[mc], 0.5f * (1.0f - out[jo >= 0 ? jo : 0]));
}

// --- The sound ------------------------------------------------------------------------------------------------------
// The world's sound at take time t: claps (short noise bursts), a voice whose loudness follows the jaw. Each source
// hears it at its own time and adds its own noise (the drone its propellers).
static float mb_world_sound(double t, const MbTake* k) {
    float v = 0.0f;
    for (int c = 0; c < k->clap_count; c++) {
        double d = t - k->clap[c];
        if (d >= 0.0 && d < 0.2) {
            uint32_t n = (uint32_t)(int64_t)floor(t * MB_AUDIO_RATE * 2.0);
            float nz = mb_rand01(n, 0xC1A9u + (uint32_t)c) * 2.0f - 1.0f;
            v += 0.8f * nz * expf((float)(-d / 0.015));
        }
    }
    float jaw = mb_jaw(t);
    if (jaw > 0.01f) {
        float f0 = 140.0f + 12.0f * sinf((float)(2.0 * TL_PI * 0.7 * t));
        float ph = (float)(2.0 * TL_PI * t) * f0, s = 0.0f;
        for (int h = 1; h <= 6; h++) s += sinf(ph * (float)h) / (float)h;
        v += 0.18f * jaw * s;
    }
    return v;
}

static float mb_source_noise(const MbSource* src, int si, int64_t n, double ts) {
    float nz = (mb_rand01((uint32_t)n, 0x5EEDu + (uint32_t)si) * 2.0f - 1.0f) * 0.01f;
    if (src->kind == MB_SRC_DRONE) {
        float f = 190.0f + 6.0f * sinf((float)(2.0 * TL_PI * 0.3 * ts));
        float ph = (float)(2.0 * TL_PI * ts) * f, s = 0.0f;
        for (int h = 1; h <= 8; h++) s += sinf(ph * (float)h + (float)h) / sqrtf((float)h);
        nz += 0.12f * s + (mb_rand01((uint32_t)n, 0xD20Eu) * 2.0f - 1.0f) * 0.08f;
    }
    return nz;
}

// --- Settings -------------------------------------------------------------------------------------------------------
void mb_synth_defaults(MbSynthSettings* o, int bank, int look) {
    memset(o, 0, sizeof *o);
    static const char* const names[MB_LOOK_COUNT] = { "estudio", "externo", "interno" };
    look = look < 0 || look >= MB_LOOK_COUNT ? 0 : look;
    snprintf(o->scene, sizeof o->scene, "%s", names[look]);
    o->look = look;
    o->truth_rate = 120.0;
    o->fixed_cameras = 4;
    o->drone = o->face_cam = o->face_bones_cam = true;
    o->write_video = true;
    o->seed = 1234u + (uint32_t)look * 77u;
    if (bank == 0) { // small: seconds, low resolution
        o->duration = 2.5;
        o->width = 320, o->height = 180;
        o->face_size = 192;
        o->samples = 6, o->bounces = 1;
    } else {
        o->duration = 12.0;
        o->width = 960, o->height = 540;
        o->face_size = 480;
        o->samples = 24, o->bounces = 3;
    }
}

// The sources' timing: frame rate, start in the take, clock drift (scale), lens, the look of the sound.
static const struct { const char* name; int kind; double fps, offset, scale; float lens, gain; } k_src[] = {
    { "cam0", MB_SRC_FIXED, 30.0, 0.000, 1.0000, 28.0f, 1.0f },
    { "cam1", MB_SRC_FIXED, 25.0, 0.137, 1.0000, 32.0f, 0.7f },
    { "cam2", MB_SRC_FIXED, 24.0, 0.452, 1.0004, 35.0f, 0.5f },
    { "cam3", MB_SRC_FIXED, 60.0, 0.811, 0.9998, 30.0f, 0.8f },
    { "drone", MB_SRC_DRONE, 30000.0 / 1001.0, 0.293, 1.0010, 24.0f, 0.4f },
    { "rosto", MB_SRC_FACE, 30.0, 0.613, 1.0000, 50.0f, 1.3f },
    { "rosto_ossos", MB_SRC_FACE_BONES, 24.0, 0.377, 1.0002, 50.0f, 1.1f },
};

// Fixed camera i: around the origin, looking at the hips' height.
static void mb_fixed_camera(int i, vec3* pos, vec3* target) {
    static const float ang[4] = { -90.0f, 10.0f, 115.0f, 205.0f }, dist[4] = { 6.2f, 6.8f, 6.0f, 7.0f },
                       hgt[4] = { 1.5f, 2.3f, 1.1f, 3.2f };
    float a = TL_DEG2RAD(ang[i & 3]);
    *pos = v3(dist[i & 3] * cosf(a), dist[i & 3] * sinf(a), hgt[i & 3]);
    *target = v3(0.0f, 0.0f, 0.85f);
}

// The drone at take time t: a slow circle, height bobbing, the aim on the actor with a little wobble.
static void mb_drone_camera(double t, vec3 hips, vec3* pos, vec3* target) {
    float a = (float)(0.6 + 0.25 * t);
    float r = 4.6f + 0.3f * sinf((float)(0.5 * t));
    *pos = v3(r * cosf(a), r * sinf(a), 2.9f + 0.35f * sinf((float)(0.8 * t)));
    *target = v3(hips.x * 0.7f + 0.03f * sinf((float)(7.3 * t)), hips.y * 0.7f + 0.03f * sinf((float)(5.1 * t + 1.0)),
                 0.9f + 0.02f * sinf((float)(9.7 * t)));
}

// Camera rotation (Euler XYZ) looking from pos at target with Z up.
static vec3 mb_look_euler(vec3 pos, vec3 target) {
    vec3 f = v3_norm(v3_sub(target, pos));
    vec3 up = fabsf(f.z) > 0.999f ? v3(0, 1, 0) : v3(0, 0, 1);
    vec3 r = v3_norm(v3_cross(f, up));
    vec3 u = v3_cross(r, f);
    mat4 m = mat4_identity();
    m.m[0] = r.x, m.m[1] = r.y, m.m[2] = r.z;
    m.m[4] = u.x, m.m[5] = u.y, m.m[6] = u.z;
    m.m[8] = -f.x, m.m[9] = -f.y, m.m[10] = -f.z;
    return mat4_to_euler_xyz(m);
}

// --- Building the scene ---------------------------------------------------------------------------------------------
static int mb_material(Scene* s, const char* name, float r, float g, float b, float rough) {
    int m = scene_add_material(s, name);
    if (m < 0) return -1;
    NodeTree* t = s->materials[m].tree;
    int pn = nodetree_surface_principled(t);
    const NodeDef* pd = node_def(NODE_BSDF_PRINCIPLED);
    for (int k = 0; pn >= 0 && pd && k < pd->nin; k++) {
        if (strcmp(pd->in[k].name, "Base Color") == 0)
            t->nodes[pn].in[k][0] = r, t->nodes[pn].in[k][1] = g, t->nodes[pn].in[k][2] = b, t->nodes[pn].in[k][3] = 1.0f;
        else if (strcmp(pd->in[k].name, "Roughness") == 0)
            t->nodes[pn].in[k][0] = rough;
    }
    return m;
}

static void mb_set_material(Scene* s, int obj, int mat) {
    Object* o = &s->objects[obj];
    if (o->slot_count < 1 && !object_add_slot(o)) return;
    o->mat_slots[0] = mat;
}

// An ellipsoid from a to b (radii rx across, ry across, along the half length), parented to a bone.
static int mb_part(Scene* s, int arm, const char* bone, vec3 a, vec3 b, float rx, float ry, int mat, int seg) {
    int o = scene_add_uv_sphere(s, seg, seg / 2, 1.0f, v3(0, 0, 0));
    if (o < 0) return -1;
    Mesh* m = &s->meshes[s->objects[o].mesh];
    vec3 c = v3_scale(v3_add(a, b), 0.5f), ax = v3_sub(b, a);
    float half = fmaxf(v3_len(ax) * 0.5f, 0.01f);
    vec3 z = v3_len(ax) > 1e-6f ? v3_norm(ax) : v3(0, 0, 1);
    vec3 x = fabsf(z.z) < 0.9f ? v3_norm(v3_cross(v3(0, 0, 1), z)) : v3(1, 0, 0);
    vec3 y = v3_cross(z, x);
    for (uint32_t i = 0; i < m->vert_count; i++) {
        vec3 p = m->co[i];
        m->co[i] = v3_add(c, v3_add(v3_scale(x, p.x * rx), v3_add(v3_scale(y, p.y * ry), v3_scale(z, p.z * (half + 0.5f * fminf(rx, ry))))));
    }
    mesh_rebuild(m);
    mesh_set_smooth(m, true);
    if (mat >= 0) mb_set_material(s, o, mat);
    if (arm >= 0) scene_set_parent(s, o, arm, PARENT_BONE, bone, PARENT_SET_OBJECT);
    return o;
}

// --- The face: a sphere with eyes, brows and a mouth painted by material slots, and the 52 ARKit shapes as offsets
// of its vertices (head local: +X the face's left, -Y its front, Z up; meters) ----------------------------------------
#define FACE_EYE_X 0.036f
#define FACE_EYE_Z 0.022f
#define FACE_MOUTH_Z (-0.048f)

static float fw(float e) { return e < 1.0f ? (1.0f - e) * (1.0f - e) : 0.0f; } // compact weight of a squared distance
static float fgauss(vec3 p, float cx, float cz, float sx, float sz) {
    float dx = (p.x - cx) / sx, dz = (p.z - cz) / sz;
    return expf(-0.5f * (dx * dx + dz * dz));
}
static float ffront(vec3 p) { return mb_smooth(0.02f, -0.04f, p.y); } // 1 on the face, 0 behind

static float f_eye(vec3 p, float side, float k) {
    float dx = (p.x - side * FACE_EYE_X) / (0.022f * k), dz = (p.z - FACE_EYE_Z) / (0.015f * k);
    return fw(dx * dx + dz * dz) * ffront(p);
}
static float f_iris(vec3 p, float side) {
    float dx = (p.x - side * FACE_EYE_X) / 0.010f, dz = (p.z - FACE_EYE_Z) / 0.010f;
    return fw(dx * dx + dz * dz) * ffront(p);
}
static float f_lips(vec3 p) {
    float dx = p.x / 0.040f, dz = (p.z - FACE_MOUTH_Z) / 0.020f;
    return fw(dx * dx + dz * dz) * ffront(p);
}
static float f_upper(vec3 p) { return mb_smooth(FACE_MOUTH_Z - 0.002f, FACE_MOUTH_Z + 0.002f, p.z); }
static float f_jaw(vec3 p) {
    return mb_smooth(FACE_MOUTH_Z + 0.001f, FACE_MOUTH_Z - 0.006f, p.z) * (1.0f - mb_smooth(0.035f, 0.075f, fabsf(p.x))) *
           mb_smooth(0.06f, -0.02f, p.y);
}
static float f_corner(vec3 p, float side) { return fgauss(p, side * 0.030f, FACE_MOUTH_Z, 0.012f, 0.012f) * ffront(p); }

static vec3 mb_face_shape(int i, vec3 p) {
    const char* n = face_arkit_name(i);
    float side = strstr(n, "Left") ? 1.0f : strstr(n, "Right") ? -1.0f : 0.0f;
    vec3 d = v3(0, 0, 0);
    float w;
    if (strncmp(n, "eyeBlink", 8) == 0) {
        w = f_eye(p, side, 1.35f);
        d.z = (FACE_EYE_Z - 0.006f - p.z) * 0.9f * w;
    } else if (strncmp(n, "eyeWide", 7) == 0) {
        w = f_eye(p, side, 1.35f);
        d.z = (p.z - FACE_EYE_Z) * 0.45f * w;
    } else if (strncmp(n, "eyeSquint", 9) == 0) {
        w = f_eye(p, side, 1.35f) * (p.z < FACE_EYE_Z ? 1.0f : 0.25f);
        d.z = (FACE_EYE_Z + 0.004f - p.z) * 0.45f * w;
    } else if (strncmp(n, "eyeLookUp", 9) == 0) {
        d.z = 0.006f * f_iris(p, side);
    } else if (strncmp(n, "eyeLookDown", 11) == 0) {
        d.z = -0.006f * f_iris(p, side);
    } else if (strncmp(n, "eyeLookIn", 9) == 0) {
        d.x = -side * 0.007f * f_iris(p, side);
    } else if (strncmp(n, "eyeLookOut", 10) == 0) {
        d.x = side * 0.007f * f_iris(p, side);
    } else if (strcmp(n, "jawOpen") == 0) {
        w = f_jaw(p);
        d = v3(0, 0.004f * w, -0.026f * w);
    } else if (strcmp(n, "jawForward") == 0) {
        d.y = -0.010f * f_jaw(p);
    } else if (strcmp(n, "jawLeft") == 0 || strcmp(n, "jawRight") == 0) {
        d.x = side * 0.010f * f_jaw(p);
    } else if (strcmp(n, "mouthClose") == 0) {
        d.z = 0.010f * f_lips(p) * (1.0f - f_upper(p));
    } else if (strcmp(n, "mouthFunnel") == 0) {
        w = f_lips(p);
        d = v3(-p.x * 0.35f * w, -0.008f * w, (p.z - FACE_MOUTH_Z) * 0.35f * w);
    } else if (strcmp(n, "mouthPucker") == 0) {
        w = f_lips(p);
        d = v3(-p.x * 0.45f * w, -0.012f * w, (FACE_MOUTH_Z - p.z) * 0.3f * w);
    } else if (strcmp(n, "mouthLeft") == 0 || strcmp(n, "mouthRight") == 0) {
        d.x = side * 0.012f * f_lips(p);
    } else if (strncmp(n, "mouthSmile", 10) == 0) {
        w = f_corner(p, side);
        d = v3(side * 0.006f * w, 0.002f * w, 0.010f * w);
    } else if (strncmp(n, "mouthFrown", 10) == 0) {
        d.z = -0.009f * f_corner(p, side);
    } else if (strncmp(n, "mouthDimple", 11) == 0) {
        w = f_corner(p, side);
        d = v3(side * 0.008f * w, 0.004f * w, 0);
    } else if (strncmp(n, "mouthStretch", 12) == 0) {
        w = f_corner(p, side);
        d = v3(side * 0.011f * w, 0, -0.004f * w);
    } else if (strcmp(n, "mouthRollLower") == 0) {
        w = f_lips(p) * (1.0f - f_upper(p));
        d = v3(0, 0.006f * w, 0.004f * w);
    } else if (strcmp(n, "mouthRollUpper") == 0) {
        w = f_lips(p) * f_upper(p);
        d = v3(0, 0.006f * w, -0.004f * w);
    } else if (strcmp(n, "mouthShrugLower") == 0) {
        w = f_lips(p) * (1.0f - f_upper(p));
        d = v3(0, -0.002f * w, 0.007f * w);
    } else if (strcmp(n, "mouthShrugUpper") == 0) {
        w = f_lips(p) * f_upper(p);
        d = v3(0, -0.002f * w, 0.006f * w);
    } else if (strncmp(n, "mouthPress", 10) == 0) {
        w = f_lips(p) * mb_smooth(-0.01f, 0.01f, p.x * side);
        d.z = (FACE_MOUTH_Z - p.z) * 0.5f * w;
    } else if (strncmp(n, "mouthLowerDown", 14) == 0) {
        d.z = -0.008f * f_lips(p) * (1.0f - f_upper(p)) * mb_smooth(-0.01f, 0.01f, p.x * side);
    } else if (strncmp(n, "mouthUpperUp", 12) == 0) {
        d.z = 0.008f * f_lips(p) * f_upper(p) * mb_smooth(-0.01f, 0.01f, p.x * side);
    } else if (strncmp(n, "browDown", 8) == 0) {
        w = fgauss(p, side * FACE_EYE_X, 0.045f, 0.022f, 0.012f) * ffront(p);
        d = v3(-side * 0.002f * w, 0, -0.006f * w);
    } else if (strcmp(n, "browInnerUp") == 0) {
        w = (fgauss(p, 0.016f, 0.045f, 0.010f, 0.010f) + fgauss(p, -0.016f, 0.045f, 0.010f, 0.010f)) * ffront(p);
        d.z = 0.008f * w;
    } else if (strncmp(n, "browOuterUp", 11) == 0) {
        d.z = 0.008f * fgauss(p, side * 0.052f, 0.042f, 0.012f, 0.010f) * ffront(p);
    } else if (strcmp(n, "cheekPuff") == 0) {
        w = (fgauss(p, 0.050f, -0.030f, 0.020f, 0.020f) + fgauss(p, -0.050f, -0.030f, 0.020f, 0.020f)) * ffront(p);
        d = v3_scale(v3_norm(p), 0.012f * w);
    } else if (strncmp(n, "cheekSquint", 11) == 0) {
        d.z = 0.006f * fgauss(p, side * 0.042f, -0.002f, 0.014f, 0.012f) * ffront(p);
    } else if (strncmp(n, "noseSneer", 9) == 0) {
        w = fgauss(p, side * 0.010f, 0.0f, 0.008f, 0.010f) * ffront(p);
        d = v3(side * 0.002f * w, 0, 0.005f * w);
    } else if (strcmp(n, "tongueOut") == 0) {
        w = fgauss(p, 0.0f, FACE_MOUTH_Z, 0.018f, 0.006f) * ffront(p);
        d = v3(0, -0.010f * w, -0.003f * w);
    }
    return d;
}

enum { FMAT_SKIN = 0, FMAT_WHITE, FMAT_IRIS, FMAT_LIPS, FMAT_MOUTH, FMAT_BROW, FMAT_COUNT };

// Which paint a face of the head has (by its center at rest).
static int mb_face_paint(vec3 c) {
    if (c.y > -0.035f) return FMAT_SKIN;
    for (int s = -1; s <= 1; s += 2) {
        float dx = c.x - (float)s * FACE_EYE_X, dz = c.z - FACE_EYE_Z;
        if (dx * dx + dz * dz < 0.0068f * 0.0068f) return FMAT_IRIS;
        if ((dx / 0.017f) * (dx / 0.017f) + (dz / 0.0095f) * (dz / 0.0095f) < 1.0f) return FMAT_WHITE;
        float bz = c.z - (0.045f + 0.004f * (1.0f - (dx / 0.02f) * (dx / 0.02f)));
        if (fabsf(dx) < 0.021f && fabsf(bz) < 0.0042f) return FMAT_BROW;
    }
    float mz = c.z - FACE_MOUTH_Z;
    if (fabsf(mz) < 0.0030f && fabsf(c.x) < 0.024f) return FMAT_MOUTH;
    if ((c.x / 0.030f) * (c.x / 0.030f) + (mz / 0.0115f) * (mz / 0.0115f) < 1.0f) return FMAT_LIPS;
    return FMAT_SKIN;
}

// The bust's shape keys (its face is mixed: bones plus these).
static const char* const k_bust_shapes[] = { "cheekPuff", "mouthFunnel", "mouthPucker", "noseSneerLeft", "noseSneerRight" };
#define MB_BUST_SHAPES ((int)(sizeof k_bust_shapes / sizeof k_bust_shapes[0]))

static bool mb_face_has_shape(int i, bool all) {
    if (all) return true;
    for (int k = 0; k < MB_BUST_SHAPES; k++)
        if (strcmp(face_arkit_name(i), k_bust_shapes[k]) == 0) return true;
    return false;
}

// The face object at the head's rest place, parented to the head bone (arm -1: none). all_shapes: the 52 ARKit shape
// keys, else only the bust's few. Returns it (-1).
static int mb_face_build(Scene* s, int arm, const char* head_bone, vec3 center, const int* mats, bool all_shapes) {
    int o = scene_add_uv_sphere(s, 160, 120, MB_HEAD_R, center);
    if (o < 0) return -1;
    scene_rename_object(s, o, "Rosto");
    Mesh* m = &s->meshes[s->objects[o].mesh];
    // the shape of the head: a nose, a flatter face, a chin
    for (uint32_t i = 0; i < m->vert_count; i++) {
        vec3 p = m->co[i];
        float nose = fgauss(p, 0.0f, -0.008f, 0.010f, 0.020f) * ffront(p);
        float chin = fgauss(p, 0.0f, -0.085f, 0.030f, 0.020f) * ffront(p);
        p.y -= 0.022f * nose + 0.008f * chin;
        p.x *= 0.88f;
        m->co[i] = p;
    }
    mesh_rebuild(m);
    mesh_set_smooth(m, true);
    Object* ob = &s->objects[o];
    for (int k = 0; k < FMAT_COUNT; k++)
        if (ob->slot_count <= k && !object_add_slot(ob)) break;
    for (int k = 0; k < FMAT_COUNT && k < ob->slot_count; k++) ob->mat_slots[k] = mats[k];
    if (m->face_mat)
        for (uint32_t f = 0; f < m->face_count; f++) {
            vec3 c = v3(0, 0, 0);
            uint32_t n = m->face_size[f];
            for (uint32_t l = 0; l < n; l++) c = v3_add(c, m->co[m->loops[m->face_start[f] + l]]);
            m->face_mat[f] = (uint16_t)mb_face_paint(v3_scale(c, 1.0f / (float)(n ? n : 1)));
        }
    // the 52 shapes
    vec3* d = malloc((size_t)m->vert_count * sizeof(vec3));
    if (d && shapekey_add(m, "Basis", false) >= 0) {
        for (int i = 0; i < MB_FACE_COUNT; i++) {
            if (!mb_face_has_shape(i, all_shapes)) continue;
            int k = shapekey_add(m, face_arkit_name(i), false);
            if (k < 0) break;
            for (uint32_t v = 0; v < m->vert_count; v++) d[v] = mb_face_shape(i, m->co[v]);
            shapekey_set_offsets(m, k, d);
        }
    }
    free(d);
    if (arm >= 0) scene_set_parent(s, o, arm, PARENT_BONE, head_bone, PARENT_SET_OBJECT);
    return o;
}

// --- The second character: a bust whose face has real bones -------------------------------------------------------
// 16 bones, all children of the head; rest heads and tails in the face sphere's frame (its center, +X the face's left,
// -Y its front), the same frame as the painted features. Skinned by weights from the same regions as the shapes, plus
// the bust's few shape keys: a mixed rig.
#define MB_FB_COUNT 16
#define MB_BUST_CENTER_Z 1.62f
#define MB_BUST_NECK_Z 1.47f
static const struct { const char* name; float hx, hy, hz, tx, ty, tz; } k_fb[MB_FB_COUNT] = {
    { "Cabeca", 0, 0, MB_BUST_NECK_Z - MB_BUST_CENTER_Z, 0, 0, 0.13f },
    { "Mandibula", 0, 0.015f, -0.025f, 0, -0.085f, -0.085f },
    { "Labio_sup", 0, -0.07f, -0.040f, 0, -0.105f, -0.040f },
    { "Labio_inf", 0, -0.07f, -0.056f, 0, -0.103f, -0.056f },
    { "Canto.L", 0.022f, -0.075f, -0.048f, 0.034f, -0.088f, -0.048f },
    { "Canto.R", -0.022f, -0.075f, -0.048f, -0.034f, -0.088f, -0.048f },
    { "Palpebra_sup.L", FACE_EYE_X, -0.075f, FACE_EYE_Z, FACE_EYE_X, -0.105f, FACE_EYE_Z + 0.008f },
    { "Palpebra_sup.R", -FACE_EYE_X, -0.075f, FACE_EYE_Z, -FACE_EYE_X, -0.105f, FACE_EYE_Z + 0.008f },
    { "Palpebra_inf.L", FACE_EYE_X, -0.075f, FACE_EYE_Z, FACE_EYE_X, -0.105f, FACE_EYE_Z - 0.008f },
    { "Palpebra_inf.R", -FACE_EYE_X, -0.075f, FACE_EYE_Z, -FACE_EYE_X, -0.105f, FACE_EYE_Z - 0.008f },
    { "Sobrancelha.L", FACE_EYE_X, -0.085f, 0.045f, FACE_EYE_X, -0.105f, 0.045f },
    { "Sobrancelha.R", -FACE_EYE_X, -0.085f, 0.045f, -FACE_EYE_X, -0.105f, 0.045f },
    { "Bochecha.L", 0.045f, -0.07f, -0.022f, 0.055f, -0.09f, -0.022f },
    { "Bochecha.R", -0.045f, -0.07f, -0.022f, -0.055f, -0.09f, -0.022f },
    { "Olho.L", FACE_EYE_X, -0.075f, FACE_EYE_Z, FACE_EYE_X, -0.105f, FACE_EYE_Z },
    { "Olho.R", -FACE_EYE_X, -0.075f, FACE_EYE_Z, -FACE_EYE_X, -0.105f, FACE_EYE_Z },
};
enum { FB_HEAD = 0, FB_JAW, FB_LIP_UP, FB_LIP_DN, FB_CORNER_L, FB_CORNER_R, FB_LID_UP_L, FB_LID_UP_R, FB_LID_DN_L, FB_LID_DN_R,
       FB_BROW_L, FB_BROW_R, FB_CHEEK_L, FB_CHEEK_R, FB_EYE_L, FB_EYE_R };

// Each bone's weight at a point of the face (face frame); the head takes the rest.
static void mb_fb_weights(vec3 p, float* w) {
    for (int b = 0; b < MB_FB_COUNT; b++) w[b] = 0.0f;
    float up = f_upper(p);
    w[FB_LIP_UP] = f_lips(p) * up;
    w[FB_LIP_DN] = f_lips(p) * (1.0f - up);
    w[FB_JAW] = f_jaw(p) * (1.0f - w[FB_LIP_DN]);
    for (int s = 0; s < 2; s++) {
        float side = s == 0 ? 1.0f : -1.0f;
        float iris = f_iris(p, side), eye = f_eye(p, side, 1.35f) * (1.0f - iris);
        float above = mb_smooth(FACE_EYE_Z - 0.002f, FACE_EYE_Z + 0.002f, p.z);
        w[FB_EYE_L + s] = iris;
        w[FB_LID_UP_L + s] = eye * above;
        w[FB_LID_DN_L + s] = eye * (1.0f - above);
        w[FB_BROW_L + s] = fgauss(p, side * FACE_EYE_X, 0.045f, 0.020f, 0.010f) * ffront(p);
        w[FB_CHEEK_L + s] = fgauss(p, side * 0.045f, -0.022f, 0.016f, 0.016f) * ffront(p);
        w[FB_CORNER_L + s] = f_corner(p, side);
    }
    float sum = 0.0f;
    for (int b = 1; b < MB_FB_COUNT; b++) sum += w[b];
    if (sum > 1.0f)
        for (int b = 1; b < MB_FB_COUNT; b++) w[b] /= sum;
    w[FB_HEAD] = fmaxf(0.0f, 1.0f - fminf(sum, 1.0f));
}

static mat4 mb_about(vec3 pivot, mat4 r, vec3 d) { // T(pivot + d) * R * T(-pivot)
    return mat4_mul(mat4_translate(v3_add(pivot, d)), mat4_mul(r, mat4_translate(v3_scale(pivot, -1.0f))));
}
static mat4 mb_rx(float a) { return mat4_rot_axis(v3(1, 0, 0), a); }
static mat4 mb_rz(float a) { return mat4_rot_axis(v3(0, 0, 1), a); }

// The motion of every face bone at take time t, as a transform of its rest place in the bust's space (the head's
// applies to all: pose = M_head * M_bone * rest). From the same face values as the shape keys' face.
static void mb_fb_motion(double td, const float* v, const vec3* head_rest, mat4* M) {
    float t = (float)td;
#define FV(n) (face_arkit_find(n) >= 0 ? v[face_arkit_find(n)] : 0.0f)
    vec3 neck = head_rest[FB_HEAD];
    M[FB_HEAD] = mb_about(neck, mat4_mul(mb_rz(0.25f * sinf(0.7f * t)), mat4_mul(mb_rx(0.10f * sinf(1.1f * t + 0.5f)),
                                                                                mat4_rot_axis(v3(0, 1, 0), 0.05f * sinf(0.9f * t)))),
                          v3(0, 0, 0));
    M[FB_JAW] = mb_about(head_rest[FB_JAW], mat4_mul(mb_rz(0.08f * (FV("jawLeft") - FV("jawRight"))), mb_rx(0.30f * FV("jawOpen"))),
                         v3(0, -0.006f * FV("jawForward"), 0));
    M[FB_LIP_DN] = mat4_mul(M[FB_JAW], mat4_translate(v3(0, 0, -0.005f * 0.5f * (FV("mouthLowerDownLeft") + FV("mouthLowerDownRight")) +
                                                                0.005f * FV("mouthShrugLower") + 0.006f * FV("mouthClose"))));
    M[FB_LIP_UP] = mat4_translate(v3(0, -0.002f * FV("mouthFunnel"),
                                     0.005f * 0.5f * (FV("mouthUpperUpLeft") + FV("mouthUpperUpRight")) + 0.004f * FV("mouthShrugUpper")));
    for (int s = 0; s < 2; s++) {
        float side = s == 0 ? 1.0f : -1.0f;
        const char* L = s == 0 ? "Left" : "Right";
        char n[48];
#define FVS(base) (snprintf(n, sizeof n, "%s%s", base, L), FV(n))
        float smile = FVS("mouthSmile"), frown = FVS("mouthFrown"), stretch = FVS("mouthStretch"), blink = FVS("eyeBlink");
        float wide = FVS("eyeWide"), squint = FVS("eyeSquint"), in = FVS("eyeLookIn"), out = FVS("eyeLookOut");
        float lup = FVS("eyeLookUp"), ldn = FVS("eyeLookDown"), bdown = FVS("browDown"), bout = FVS("browOuterUp");
        float csq = FVS("cheekSquint");
#undef FVS
        M[FB_CORNER_L + s] = mat4_translate(v3(side * (0.005f * smile + 0.004f * stretch), 0, 0.007f * smile - 0.006f * frown));
        M[FB_LID_UP_L + s] = mb_about(head_rest[FB_LID_UP_L + s], mb_rx(0.55f * blink - 0.15f * wide), v3(0, 0, 0));
        M[FB_LID_DN_L + s] = mb_about(head_rest[FB_LID_DN_L + s], mb_rx(-0.25f * squint), v3(0, 0, 0));
        M[FB_EYE_L + s] = mb_about(head_rest[FB_EYE_L + s], mat4_mul(mb_rz(side * 0.30f * (out - in)), mb_rx(0.25f * (ldn - lup))), v3(0, 0, 0));
        M[FB_BROW_L + s] = mat4_translate(v3(0, 0, 0.004f * (FV("browInnerUp") + bout) - 0.005f * bdown));
        M[FB_CHEEK_L + s] = mat4_translate(v3(side * 0.002f * FV("cheekPuff"), -0.003f * FV("cheekPuff"), 0.004f * csq));
    }
#undef FV
}

typedef struct MbScene {
    Scene* s;
    LiveRig rig;
    int arm, face, sun, world_light;
    float sun_power;
    int cam[MB_MAX_SOURCES]; // camera object per source
    // the human (MB_CHAR_HUMAN): its armature, its bone per humanoid bone, the retarget from the source skeleton
    bool human;
    int harm;
    int hbone[LCB_COUNT];
    Retarget* rt;
    // the bust (its own scene)
    int fbone[MB_FB_COUNT];
    vec3 fb_head[MB_FB_COUNT]; // rest heads (bust space = world: the armature at the origin)
    mat4 fb_rest[MB_FB_COUNT];
} MbScene;

// The bust's face bones at take time t: each one's pose (world) into P; posed in the scene when ms is set.
static void mb_bust_poses(const MbScene* ms, double t, uint32_t seed, mat4* P, float* face) {
    mat4 M[MB_FB_COUNT];
    mb_motion_face(t, seed, face);
    mb_fb_motion(t, face, ms->fb_head, M);
    P[FB_HEAD] = mat4_mul(M[FB_HEAD], ms->fb_rest[FB_HEAD]);
    for (int b = 1; b < MB_FB_COUNT; b++) P[b] = mat4_mul(M[FB_HEAD], mat4_mul(M[b], ms->fb_rest[b]));
}

static void mb_fbone_record(const mat4* P, float* out) {
    for (int b = 0; b < MB_FB_COUNT; b++) {
        float* o = &out[b * MB_FBONE_FLOATS];
        o[0] = P[b].m[12], o[1] = P[b].m[13], o[2] = P[b].m[14];
        mat4 r = P[b];
        r.m[12] = r.m[13] = r.m[14] = 0.0f;
        quat_from_mat4(r, &o[3]);
        quat_normalize(&o[3]);
    }
}

static void mb_pose_frame(const MbPose* p, LiveFrame* f) {
    livecap_frame_clear(f);
    for (int i = 0; i < MB_REST_COUNT; i++) {
        int b = k_rest[i].bone;
        f->has_bone[b] = true;
        f->bone_pos[b] = b == LCB_HIPS ? p->hips : mb_rest_offset(b);
        memcpy(f->bone_rot[b], p->rot[b], sizeof f->bone_rot[b]);
    }
}

// The look of each scene: sky, sun, floor, clothes, props.
static const struct {
    float sky[3], sky_strength, sun_power, sun_elev, sun_azim, floor[3], shirt[3], pants[3], skin[3];
    float prop_hue;
} k_look[MB_LOOK_COUNT] = {
    { { 0.55f, 0.6f, 0.7f }, 0.9f, 3.0f, 55.0f, 30.0f, { 0.35f, 0.35f, 0.37f }, { 0.15f, 0.35f, 0.75f }, { 0.12f, 0.12f, 0.14f }, { 0.75f, 0.55f, 0.45f }, 0.0f },
    { { 0.45f, 0.65f, 1.0f }, 1.2f, 4.5f, 25.0f, 140.0f, { 0.25f, 0.42f, 0.18f }, { 0.8f, 0.25f, 0.15f }, { 0.25f, 0.3f, 0.5f }, { 0.55f, 0.38f, 0.28f }, 0.3f },
    { { 0.08f, 0.07f, 0.06f }, 1.0f, 1.2f, 70.0f, 250.0f, { 0.45f, 0.30f, 0.18f }, { 0.85f, 0.8f, 0.3f }, { 0.2f, 0.15f, 0.1f }, { 0.85f, 0.68f, 0.58f }, 0.6f },
};

// --- The human (MC5): the same motion on a character with a body ---------------------------------------------------
// The 2D networks (MC3) take the mannequin of ellipsoids for a person only now and then; a person's shape is what they
// were trained on. The human: its own rig (Mixamo's names, bones along the limbs: another orientation than the source's),
// whose character definition comes from the analyzer (AM1), posed every frame by the retarget of AM11 from the source
// skeleton (same proportions: the joints land where the bench's kinematics put them, checked); a body surface made from
// a smooth union of round cones (surface nets on a 1 cm grid), skinned by how near each part is; a T-shirt, trousers and
// shoes painted by region; the face of the mannequin (the 52 shapes) as its head, ears, a hair cap and hair strands.
static const char* const k_human_name[LCB_COUNT] = {
    [LCB_HIPS] = "mixamorig:Hips", [LCB_SPINE] = "mixamorig:Spine", [LCB_CHEST] = "mixamorig:Spine1",
    [LCB_UPPER_CHEST] = "mixamorig:Spine2", [LCB_NECK] = "mixamorig:Neck", [LCB_HEAD] = "mixamorig:Head",
    [LCB_LEFT_SHOULDER] = "mixamorig:LeftShoulder", [LCB_LEFT_UPPER_ARM] = "mixamorig:LeftArm",
    [LCB_LEFT_LOWER_ARM] = "mixamorig:LeftForeArm", [LCB_LEFT_HAND] = "mixamorig:LeftHand",
    [LCB_RIGHT_SHOULDER] = "mixamorig:RightShoulder", [LCB_RIGHT_UPPER_ARM] = "mixamorig:RightArm",
    [LCB_RIGHT_LOWER_ARM] = "mixamorig:RightForeArm", [LCB_RIGHT_HAND] = "mixamorig:RightHand",
    [LCB_LEFT_UPPER_LEG] = "mixamorig:LeftUpLeg", [LCB_LEFT_LOWER_LEG] = "mixamorig:LeftLeg",
    [LCB_LEFT_FOOT] = "mixamorig:LeftFoot", [LCB_LEFT_TOES] = "mixamorig:LeftToeBase",
    [LCB_RIGHT_UPPER_LEG] = "mixamorig:RightUpLeg", [LCB_RIGHT_LOWER_LEG] = "mixamorig:RightLeg",
    [LCB_RIGHT_FOOT] = "mixamorig:RightFoot", [LCB_RIGHT_TOES] = "mixamorig:RightToeBase",
};

// The bone's tail: its main child's head, or the bench's tip (head, hands, toes: the truth's tip joints).
static vec3 mb_human_tail(int b, const vec3* head) {
    switch (b) {
    case LCB_HIPS: return head[LCB_SPINE];
    case LCB_SPINE: return head[LCB_CHEST];
    case LCB_CHEST: return head[LCB_UPPER_CHEST];
    case LCB_UPPER_CHEST: return head[LCB_NECK];
    case LCB_NECK: return head[LCB_HEAD];
    case LCB_LEFT_SHOULDER: return head[LCB_LEFT_UPPER_ARM];
    case LCB_RIGHT_SHOULDER: return head[LCB_RIGHT_UPPER_ARM];
    case LCB_LEFT_UPPER_ARM: return head[LCB_LEFT_LOWER_ARM];
    case LCB_RIGHT_UPPER_ARM: return head[LCB_RIGHT_LOWER_ARM];
    case LCB_LEFT_LOWER_ARM: return head[LCB_LEFT_HAND];
    case LCB_RIGHT_LOWER_ARM: return head[LCB_RIGHT_HAND];
    case LCB_LEFT_UPPER_LEG: return head[LCB_LEFT_LOWER_LEG];
    case LCB_RIGHT_UPPER_LEG: return head[LCB_RIGHT_LOWER_LEG];
    case LCB_LEFT_LOWER_LEG: return head[LCB_LEFT_FOOT];
    case LCB_RIGHT_LOWER_LEG: return head[LCB_RIGHT_FOOT];
    case LCB_LEFT_FOOT: return head[LCB_LEFT_TOES];
    case LCB_RIGHT_FOOT: return head[LCB_RIGHT_TOES];
    default: break;
    }
    for (size_t i = 0; i < sizeof k_tips / sizeof k_tips[0]; i++)
        if (k_tips[i].bone == b) return v3_add(head[b], v3(k_tips[i].x, k_tips[i].y, k_tips[i].z)); // T pose: no rotation
    return v3_add(head[b], v3(0, 0, 0.05f));
}

// A part of the body: a round cone from a to b (radii across X and Y of the world at each end: the torso's are
// elliptic, the limbs' round), on a bone, of a cloth.
enum { MBC_SKIN = 0, MBC_SHIRT, MBC_PANTS, MBC_SHOE, MBC_COUNT };
typedef struct MbBodyPart {
    vec3 a, b;
    float rxa, rya, rxb, ryb;
    int bone; // LCB
    int cloth;
} MbBodyPart;
#define MB_BODY_MAX_PARTS 40
#define MB_BELT_Z 1.02f

static float mb_part_sdf(const MbBodyPart* p, vec3 q, float* t_out) {
    vec3 ab = v3_sub(p->b, p->a);
    float l2 = v3_dot(ab, ab);
    float t = l2 > 1e-12f ? clampf(v3_dot(v3_sub(q, p->a), ab) / l2, 0.0f, 1.0f) : 0.0f;
    vec3 d = v3_sub(q, v3_add(p->a, v3_scale(ab, t)));
    float rx = p->rxa + (p->rxb - p->rxa) * t, ry = p->rya + (p->ryb - p->rya) * t;
    if (t_out) *t_out = t;
    if (fabsf(rx - ry) < 1e-5f) return v3_len(d) - rx;
    float s = rx / ry; // the ellipse made round
    return sqrtf(d.x * d.x + d.y * d.y * s * s + d.z * d.z) - rx;
}

static float mb_smin(float a, float b, float k) {
    float h = clampf(0.5f + 0.5f * (b - a) / k, 0.0f, 1.0f);
    return b + (a - b) * h - k * h * (1.0f - h);
}

static int mb_body_parts(const vec3* hd, MbBodyPart* P) {
    int n = 0;
#define PART(A, B, RXA, RYA, RXB, RYB, BONE, CLOTH) \
    (P[n].a = (A), P[n].b = (B), P[n].rxa = (RXA), P[n].rya = (RYA), P[n].rxb = (RXB), P[n].ryb = (RYB), P[n].bone = (BONE), P[n].cloth = (CLOTH), n++)
    vec3 hips = hd[LCB_HIPS];
    PART(v3_add(hips, v3(0, 0.005f, -0.06f)), v3_add(hips, v3(0, 0.005f, 0.05f)), 0.150f, 0.105f, 0.155f, 0.105f, LCB_HIPS, MBC_PANTS);
    PART(v3_add(hd[LCB_SPINE], v3(0, 0.005f, 0)), v3_add(hd[LCB_CHEST], v3(0, 0.005f, 0)), 0.140f, 0.095f, 0.150f, 0.100f, LCB_SPINE, MBC_SHIRT);
    PART(v3_add(hd[LCB_CHEST], v3(0, 0.0f, 0)), v3_add(hd[LCB_UPPER_CHEST], v3(0, -0.005f, 0)), 0.150f, 0.100f, 0.165f, 0.108f, LCB_CHEST, MBC_SHIRT);
    PART(v3_add(hd[LCB_UPPER_CHEST], v3(0, -0.005f, 0)), v3_add(hd[LCB_NECK], v3(0, 0.005f, -0.03f)), 0.165f, 0.105f, 0.120f, 0.085f, LCB_UPPER_CHEST, MBC_SHIRT);
    PART(v3_add(hd[LCB_NECK], v3(0, 0.008f, -0.01f)), v3_add(hd[LCB_HEAD], v3(0, 0.008f, 0.04f)), 0.052f, 0.052f, 0.048f, 0.048f, LCB_NECK, MBC_SKIN);
    for (int s = 0; s < 2; s++) {
        float x = s == 0 ? 1.0f : -1.0f;
        int sh = s == 0 ? LCB_LEFT_SHOULDER : LCB_RIGHT_SHOULDER, ua = s == 0 ? LCB_LEFT_UPPER_ARM : LCB_RIGHT_UPPER_ARM;
        int la = s == 0 ? LCB_LEFT_LOWER_ARM : LCB_RIGHT_LOWER_ARM, ha = s == 0 ? LCB_LEFT_HAND : LCB_RIGHT_HAND;
        int ul = s == 0 ? LCB_LEFT_UPPER_LEG : LCB_RIGHT_UPPER_LEG, ll = s == 0 ? LCB_LEFT_LOWER_LEG : LCB_RIGHT_LOWER_LEG;
        int ft = s == 0 ? LCB_LEFT_FOOT : LCB_RIGHT_FOOT, to = s == 0 ? LCB_LEFT_TOES : LCB_RIGHT_TOES;
        PART(v3_add(hd[sh], v3(0, 0.005f, -0.01f)), hd[ua], 0.060f, 0.060f, 0.058f, 0.058f, sh, MBC_SHIRT);
        PART(hd[ua], hd[la], 0.052f, 0.052f, 0.040f, 0.040f, ua, MBC_SHIRT);
        PART(hd[la], hd[ha], 0.039f, 0.039f, 0.028f, 0.028f, la, MBC_SKIN);
        // the hand: a flat palm, four fingers together, a thumb toward the front
        vec3 tip = v3_add(hd[ha], v3(x * 0.18f, 0, 0));
        PART(v3_add(hd[ha], v3(x * 0.015f, 0, -0.002f)), v3_add(hd[ha], v3(x * 0.085f, 0, -0.004f)), 0.030f, 0.030f, 0.032f, 0.032f, ha, MBC_SKIN);
        PART(v3_add(hd[ha], v3(x * 0.090f, 0, -0.004f)), v3_sub(tip, v3(x * 0.012f, 0, 0.006f)), 0.019f, 0.019f, 0.013f, 0.013f, ha, MBC_SKIN);
        PART(v3_add(hd[ha], v3(x * 0.025f, -0.025f, -0.010f)), v3_add(hd[ha], v3(x * 0.075f, -0.055f, -0.015f)), 0.014f, 0.014f, 0.011f, 0.011f, ha, MBC_SKIN);
        // the leg: the thigh starts inside the pelvis
        PART(v3_add(hd[ul], v3(-x * 0.01f, 0.005f, 0.04f)), hd[ll], 0.088f, 0.088f, 0.056f, 0.056f, ul, MBC_PANTS);
        PART(hd[ll], v3_add(hd[ft], v3(0, 0.005f, 0.02f)), 0.054f, 0.054f, 0.040f, 0.040f, ll, MBC_PANTS);
        // the foot (a shoe): from the heel to the ball, the toes
        vec3 heel = v3_add(hd[ft], v3(0, 0.040f, -0.030f));
        PART(v3_add(hd[ft], v3(0, 0.005f, 0.0f)), heel, 0.042f, 0.042f, 0.040f, 0.040f, ft, MBC_SHOE);
        PART(heel, v3_add(hd[to], v3(0, 0.0f, 0.012f)), 0.040f, 0.040f, 0.036f, 0.036f, ft, MBC_SHOE);
        PART(v3_add(hd[to], v3(0, 0.0f, 0.010f)), v3_add(hd[to], v3(0, -0.055f, 0.012f)), 0.034f, 0.034f, 0.024f, 0.024f, to, MBC_SHOE);
    }
#undef PART
    return n;
}

static float mb_body_sdf(const MbBodyPart* P, int n, vec3 q) {
    float d = 1e9f;
    for (int i = 0; i < n; i++) d = mb_smin(d, mb_part_sdf(&P[i], q, NULL), 0.025f);
    return d;
}

// The body surface by surface nets: a vertex per cell the surface crosses (the mean of its edges' crossings), a quad
// per grid edge it crosses. Returns the mesh index (-1).
static int mb_body_mesh(Scene* s, const MbBodyPart* P, int np, float cell, int* verts_out, int* faces_out) {
    vec3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
    for (int i = 0; i < np; i++) {
        float r = fmaxf(fmaxf(P[i].rxa, P[i].rya), fmaxf(P[i].rxb, P[i].ryb)) + 0.03f;
        lo = v3(fminf(lo.x, fminf(P[i].a.x, P[i].b.x) - r), fminf(lo.y, fminf(P[i].a.y, P[i].b.y) - r), fminf(lo.z, fminf(P[i].a.z, P[i].b.z) - r));
        hi = v3(fmaxf(hi.x, fmaxf(P[i].a.x, P[i].b.x) + r), fmaxf(hi.y, fmaxf(P[i].a.y, P[i].b.y) + r), fmaxf(hi.z, fmaxf(P[i].a.z, P[i].b.z) + r));
    }
    int nx = (int)ceilf((hi.x - lo.x) / cell) + 1, ny = (int)ceilf((hi.y - lo.y) / cell) + 1, nz = (int)ceilf((hi.z - lo.z) / cell) + 1;
    size_t npt = (size_t)nx * ny * nz;
    float* f = malloc(npt * sizeof(float));
    int* vid = malloc(npt * sizeof(int)); // per cell (cells are nx-1 * ny-1 * nz-1, indexed like the points)
    int mi = scene_alloc_mesh(s);
    if (!f || !vid || mi < 0) {
        free(f), free(vid);
        return -1;
    }
#define PI3(i, j, k) (((size_t)(k) * ny + (j)) * nx + (i))
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) f[PI3(i, j, k)] = mb_body_sdf(P, np, v3(lo.x + i * cell, lo.y + j * cell, lo.z + k * cell));
    Mesh* m = &s->meshes[mi];
    static const int corner[8][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 0, 0, 1 }, { 1, 0, 1 }, { 0, 1, 1 }, { 1, 1, 1 } };
    static const int edge[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
    for (size_t i = 0; i < npt; i++) vid[i] = -1;
    for (int k = 0; k + 1 < nz; k++)
        for (int j = 0; j + 1 < ny; j++)
            for (int i = 0; i + 1 < nx; i++) {
                float v[8];
                int inside = 0;
                for (int c = 0; c < 8; c++) {
                    v[c] = f[PI3(i + corner[c][0], j + corner[c][1], k + corner[c][2])];
                    inside += v[c] < 0.0f;
                }
                if (inside == 0 || inside == 8) continue;
                vec3 sum = v3(0, 0, 0);
                int cnt = 0;
                for (int e = 0; e < 12; e++) {
                    float a = v[edge[e][0]], b = v[edge[e][1]];
                    if ((a < 0.0f) == (b < 0.0f)) continue;
                    float t = a / (a - b);
                    const int* ca = corner[edge[e][0]];
                    const int* cb = corner[edge[e][1]];
                    sum = v3_add(sum, v3(ca[0] + (cb[0] - ca[0]) * t, ca[1] + (cb[1] - ca[1]) * t, ca[2] + (cb[2] - ca[2]) * t));
                    cnt++;
                }
                sum = v3_scale(sum, 1.0f / (float)cnt);
                vid[PI3(i, j, k)] = (int)mesh_add_vert(m, v3(lo.x + (i + sum.x) * cell, lo.y + (j + sum.y) * cell, lo.z + (k + sum.z) * cell));
            }
    // a quad per crossed grid edge: the 4 cells around it, counterclockwise seen from the outside
    for (int k = 1; k + 1 < nz; k++)
        for (int j = 1; j + 1 < ny; j++)
            for (int i = 1; i + 1 < nx; i++) {
                float a = f[PI3(i, j, k)];
                for (int ax = 0; ax < 3; ax++) {
                    int di = ax == 0, dj = ax == 1, dk = ax == 2;
                    float b = f[PI3(i + di, j + dj, k + dk)];
                    if ((a < 0.0f) == (b < 0.0f)) continue;
                    // the other two axes (b, c) with (ax, b, c) right handed; cells at offsets (-1,-1) (0,-1) (0,0) (-1,0)
                    int bx = (ax + 1) % 3, cx = (ax + 2) % 3;
                    static const int off[4][2] = { { -1, -1 }, { 0, -1 }, { 0, 0 }, { -1, 0 } };
                    uint32_t q[4];
                    bool ok = true;
                    for (int c = 0; c < 4; c++) {
                        int o3[3] = { 0, 0, 0 };
                        o3[bx] = off[c][0], o3[cx] = off[c][1];
                        int id = vid[PI3(i + o3[0], j + o3[1], k + o3[2])];
                        if (id < 0) ok = false;
                        q[c] = (uint32_t)(id < 0 ? 0 : id);
                    }
                    if (!ok) continue;
                    if (a >= 0.0f) { // outside to inside along +ax: the normal points to -ax
                        uint32_t t = q[1];
                        q[1] = q[3], q[3] = t;
                    }
                    mesh_add_face(m, q, 4);
                }
            }
#undef PI3
    free(f), free(vid);
    *verts_out = (int)m->vert_count;
    *faces_out = (int)m->face_count;
    return mi;
}

// An ellipsoid (radii along the world's X Y Z) on a bone of an armature.
static int mb_ellipsoid(Scene* s, int arm, const char* bone, vec3 c, vec3 r, int mat, int seg) {
    int o = scene_add_uv_sphere(s, seg, seg / 2, 1.0f, v3(0, 0, 0));
    if (o < 0) return -1;
    Mesh* m = &s->meshes[s->objects[o].mesh];
    for (uint32_t i = 0; i < m->vert_count; i++) m->co[i] = v3(c.x + m->co[i].x * r.x, c.y + m->co[i].y * r.y, c.z + m->co[i].z * r.z);
    mesh_rebuild(m);
    mesh_set_smooth(m, true);
    if (mat >= 0) mb_set_material(s, o, mat);
    if (arm >= 0) scene_set_parent(s, o, arm, PARENT_BONE, bone, PARENT_SET_OBJECT);
    return o;
}

static void mb_human_joints(MbScene* ms, float* out);

// Builds the human on the rest joints `head` (the source skeleton's T pose). The source skeleton (ms->arm, ms->rig)
// exists already. false with the reason.
static bool mb_human_build(MbScene* ms, const MbSynthSettings* o, const vec3* head, const int* mats, const int* fm,
                           MbSynthReport* rep, char* err, size_t err_cap) {
    Scene* s = ms->s;
    int look = o->look;
    ms->harm = scene_add_armature(s, v3(0, 0, 0));
    if (ms->harm < 0) return snprintf(err, err_cap, "sem memória (humano)"), false;
    scene_rename_object(s, ms->harm, "Humano");
    Armature* a = object_armature(s, &s->objects[ms->harm]);
    if (!a) return snprintf(err, err_cap, "sem memória (humano)"), false;
    a->bone_count = 0;
    a->revision++;
    for (int b = 0; b < LCB_COUNT; b++) ms->hbone[b] = -1;
    for (int i = 0; i < MB_REST_COUNT; i++) {
        int b = k_rest[i].bone;
        ms->hbone[b] = armature_add_bone(a, k_human_name[b], head[b], mb_human_tail(b, head));
    }
    for (int i = 0; i < MB_REST_COUNT; i++) {
        int b = k_rest[i].bone, p = livecap_bone_parent(b);
        while (p >= 0 && ms->hbone[p] < 0) p = livecap_bone_parent(p);
        bool connected = p >= 0 && v3_len(v3_sub(head[b], mb_human_tail(p, head))) < 1e-5f;
        if (ms->hbone[b] >= 0 && p >= 0) armature_set_bone_parent(a, ms->hbone[b], ms->hbone[p], connected);
    }
    armature_update(a);
    // its character definition, by the analyzer (Mixamo's names)
    CharMap* map = armature_charmap_ensure(a);
    CharAnalysis an;
    memset(&an, 0, sizeof an);
    if (!map || !charmap_analyze(a, NULL, map, &an)) return snprintf(err, err_cap, "a definição de personagem do humano falhou"), false;
    charpose_update(a, map);
    if (rep) rep->char_roles = an.mapped, rep->char_main = an.main_mapped, rep->char_main_total = an.main_total;
    // the retarget from the source skeleton (the same proportions: pass 1 alone, no contact holding nor clamping)
    Armature* sa = object_armature(s, &s->objects[ms->arm]);
    ms->rt = retarget_new();
    RetargetParams rp;
    retarget_params_roles(&rp); // the MC4 bench keeps the retarget it was measured with (AM11)
    rp.ik_feet = false;
    rp.hands = RTH_FK;
    rp.foot_contact = false;
    rp.floor_clamp = false;
    rp.fingers = false;
    rp.scale = 1.0f; // the same proportions (the ratio of the hip heights over each one's floor is not exactly 1)
    if (!ms->rt || !sa || !retarget_bind(ms->rt, sa, sa->charmap, a, map, &rp))
        return snprintf(err, err_cap, "o retarget para o humano falhou"), false;
    // the retarget measures each one's floor its own way (a constant height apart): the human's object takes the gap at
    // rest once, so its joints are the source's
    retarget_pose(ms->rt, sa, sa->charmap, a, map, 0.0f, NULL);
    {
        float hj[MBJ_COUNT * 3];
        mb_human_joints(ms, hj);
        s->objects[ms->harm].loc = v3(head[LCB_HIPS].x - hj[0], head[LCB_HIPS].y - hj[1], head[LCB_HIPS].z - hj[2]);
    }
    // the body
    MbBodyPart P[MB_BODY_MAX_PARTS];
    int np = mb_body_parts(head, P);
    int nv = 0, nf = 0;
    int mi = mb_body_mesh(s, P, np, 0.01f, &nv, &nf);
    if (mi < 0) return snprintf(err, err_cap, "sem memória (corpo)"), false;
    Mesh* m = &s->meshes[mi];
    // weights: how near each part is (its own surface at 0), per bone, the 4 largest normalized
    int grp[LCB_COUNT];
    for (int b = 0; b < LCB_COUNT; b++) grp[b] = ms->hbone[b] >= 0 ? mesh_vgroup_add(m, k_human_name[b]) : -1;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float wb[LCB_COUNT] = { 0 };
        for (int i = 0; i < np; i++) {
            float d = fmaxf(mb_part_sdf(&P[i], m->co[v], NULL), 0.0f);
            wb[P[i].bone] += expf(-d / 0.012f);
        }
        float keep[4] = { 0 };
        int kb[4] = { -1, -1, -1, -1 };
        for (int b = 0; b < LCB_COUNT; b++)
            for (int k = 0; k < 4; k++)
                if (wb[b] > keep[k]) {
                    for (int q = 3; q > k; q--) keep[q] = keep[q - 1], kb[q] = kb[q - 1];
                    keep[k] = wb[b], kb[k] = b;
                    break;
                }
        float sum = keep[0] + keep[1] + keep[2] + keep[3];
        for (int k = 0; k < 4; k++)
            if (kb[k] >= 0 && grp[kb[k]] >= 0 && keep[k] > 0.01f * sum) mesh_set_weight(m, grp[kb[k]], v, keep[k] / sum);
    }
    mesh_weights_changed(m);
    mesh_rebuild(m);
    mesh_set_smooth(m, true);
    // the clothes: each face by the part it lies on (the T-shirt's sleeves to the middle of the upper arm, the trousers
    // up to the belt, the socks' bit of skin above the shoes)
    if (m->face_mat)
        for (uint32_t fc = 0; fc < m->face_count; fc++) {
            vec3 c = v3(0, 0, 0);
            uint32_t n = m->face_size[fc];
            for (uint32_t l = 0; l < n; l++) c = v3_add(c, m->co[m->loops[m->face_start[fc] + l]]);
            c = v3_scale(c, 1.0f / (float)(n ? n : 1));
            int best = 0;
            float bd = 1e9f, bt = 0.0f;
            for (int i = 0; i < np; i++) {
                float t, d = mb_part_sdf(&P[i], c, &t);
                if (d < bd) bd = d, best = i, bt = t;
            }
            int cl = P[best].cloth;
            int bone = P[best].bone;
            if (cl == MBC_PANTS && bone == LCB_HIPS && c.z > MB_BELT_Z) cl = MBC_SHIRT;
            if (cl == MBC_SHIRT && (bone == LCB_SPINE) && c.z < MB_BELT_Z) cl = MBC_PANTS;
            if ((bone == LCB_LEFT_UPPER_ARM || bone == LCB_RIGHT_UPPER_ARM) && bt > 0.55f) cl = MBC_SKIN;
            m->face_mat[fc] = (uint16_t)cl;
        }
    Object* ob = scene_new_object(s, OBJ_MESH, "Corpo", v3(0, 0, 0));
    if (!ob) return snprintf(err, err_cap, "sem memória (corpo)"), false;
    int obj = s->object_count - 1;
    ob->mesh = mi;
    for (int k = 0; k < MBC_COUNT; k++) {
        if (!object_add_slot(ob)) break;
        ob->mat_slots[k] = mats[k];
    }
    ob->deform_modifier = true;
    ob->deform_armature = ms->harm;
    scene_set_parent(s, obj, ms->harm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    if (rep) rep->body_verts = nv, rep->body_faces = nf;
    // the head: the mannequin's face (the 52 shapes), ears, a hair cap and hair
    int hb = ms->hbone[LCB_HEAD];
    const char* hname = a->bones[hb].name;
    vec3 c = v3_add(head[LCB_HEAD], v3(0, 0, MB_HEAD_CENTER));
    ms->face = mb_face_build(s, ms->harm, hname, c, fm, true);
    if (ms->face < 0) return snprintf(err, err_cap, "sem memória (rosto)"), false;
    for (int sd = -1; sd <= 1; sd += 2)
        mb_ellipsoid(s, ms->harm, hname, v3_add(c, v3((float)sd * 0.098f, 0.010f, -0.008f)), v3(0.012f, 0.020f, 0.030f), mats[MBC_SKIN], 16);
    static const float hair_rgb[MB_LOOK_COUNT][3] = { { 0.06f, 0.04f, 0.03f }, { 0.35f, 0.22f, 0.10f }, { 0.02f, 0.02f, 0.02f } };
    int hair_m = mb_material(s, "Cabelo", hair_rgb[look][0], hair_rgb[look][1], hair_rgb[look][2], 0.6f);
    int cap = mb_ellipsoid(s, ms->harm, hname, v3_add(c, v3(0, 0.030f, 0.020f)), v3(0.104f, 0.116f, 0.106f), hair_m, 32);
    if (cap >= 0 && o->hair) {
        int hobj = scene_add_hair(s, cap, HAIR_PRESET_FUR);
        Hair* h = hobj >= 0 ? object_hair(s, &s->objects[hobj]) : NULL;
        if (h) {
            h->color[0] = hair_rgb[look][0], h->color[1] = hair_rgb[look][1], h->color[2] = hair_rgb[look][2];
            h->density = 12000.0f;
            hair_changed(h);
        }
    }
    return true;
}

// The human's joints now (its bones' heads, the tips at the tails of the head, hands and toes): out[MBJ_COUNT * 3].
static void mb_human_joints(MbScene* ms, float* out) {
    Armature* a = object_armature(ms->s, &ms->s->objects[ms->harm]);
    mat4 am = object_matrix(&ms->s->objects[ms->harm]);
    for (int q = 0; a && q < MBJ_COUNT; q++) {
        int b = k_joint_bone[q];
        vec3 p = v3(0, 0, 0);
        if (b >= 0 && ms->hbone[b] >= 0) p = mat4_mul_point(am, bone_pose_head(&a->bones[ms->hbone[b]]));
        for (size_t i = 0; b < 0 && i < sizeof k_tips / sizeof k_tips[0]; i++)
            if (k_tips[i].joint == q && ms->hbone[k_tips[i].bone] >= 0) p = mat4_mul_point(am, bone_pose_tail(&a->bones[ms->hbone[k_tips[i].bone]]));
        out[q * 3] = p.x, out[q * 3 + 1] = p.y, out[q * 3 + 2] = p.z;
    }
}

static bool mb_scene_build(MbScene* ms, const MbSynthSettings* o, bool bust, MbSynthReport* rep, char* err, size_t err_cap) {
    Scene* s = ms->s;
    scene_init_empty(s);
    int look = o->look;
    s->render.world_color[0] = k_look[look].sky[0];
    s->render.world_color[1] = k_look[look].sky[1];
    s->render.world_color[2] = k_look[look].sky[2];
    s->render.world_strength = k_look[look].sky_strength;
    s->render.samples = o->samples;
    s->render.max_bounces = o->bounces;
    // floor and props (boxes scattered around: texture for the drone's own tracking)
    int floor_m = mb_material(s, "Chao", k_look[look].floor[0], k_look[look].floor[1], k_look[look].floor[2], 0.8f);
    int fl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    if (fl < 0) return snprintf(err, err_cap, "sem memória (chão)"), false;
    s->objects[fl].scale = v3(25, 25, 1);
    mb_set_material(s, fl, floor_m);
    for (int i = 0; i < 26; i++) {
        float a = 6.2832f * mb_rand01(o->seed, (uint32_t)i * 3u), r = 3.2f + 5.0f * mb_rand01(o->seed, (uint32_t)i * 3u + 1u);
        float sz = 0.12f + 0.45f * mb_rand01(o->seed, (uint32_t)i * 3u + 2u);
        float hue = fmodf(k_look[look].prop_hue + 0.37f * (float)i, 1.0f);
        float rgb[3] = { 0.5f + 0.45f * cosf(6.2832f * hue), 0.5f + 0.45f * cosf(6.2832f * (hue - 0.333f)), 0.5f + 0.45f * cosf(6.2832f * (hue - 0.667f)) };
        char nm[32];
        snprintf(nm, sizeof nm, "Caixa%d", i);
        int pm = mb_material(s, nm, rgb[0], rgb[1], rgb[2], 0.6f);
        int b = scene_add_primitive(s, i % 3 == 2 ? PRIM_CYLINDER : PRIM_CUBE, v3(r * cosf(a), r * sinf(a), sz));
        if (b < 0) continue;
        s->objects[b].scale = v3(sz, sz * (0.6f + mb_rand01(o->seed, (uint32_t)i + 99u)), sz);
        s->objects[b].rot = v3(0, 0, a * 1.7f);
        mb_set_material(s, b, pm);
    }
    // the sun
    ms->sun = scene_add_light_type(s, v3(0, 0, 10), LIGHT_SUN);
    if (ms->sun < 0) return snprintf(err, err_cap, "sem memória (luz)"), false;
    float el = TL_DEG2RAD(k_look[look].sun_elev), az = TL_DEG2RAD(k_look[look].sun_azim);
    vec3 dir = v3(cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el));
    s->objects[ms->sun].rot = mb_look_euler(dir, v3(0, 0, 0));
    s->objects[ms->sun].light_power_w = k_look[look].sun_power;
    s->objects[ms->sun].light_angle = TL_DEG2RAD(3.0f);
    ms->sun_power = k_look[look].sun_power;
    ms->world_light = -1;
    if (look == MB_LOOK_INDOOR) { // indoors: a warm lamp above as well
        int l = scene_add_light_type(s, v3(0.5f, -1.0f, 3.2f), LIGHT_POINT);
        if (l >= 0) s->objects[l].light_power_w = 900.0f, s->objects[l].light_radius = 0.3f;
    }
    int fm[FMAT_COUNT] = {
        mb_material(s, "Rosto pele", k_look[look].skin[0], k_look[look].skin[1], k_look[look].skin[2], 0.5f),
        mb_material(s, "Olho", 0.9f, 0.9f, 0.88f, 0.2f),
        mb_material(s, "Iris", 0.03f, 0.02f, 0.02f, 0.2f),
        mb_material(s, "Labios", 0.6f, 0.12f, 0.12f, 0.4f),
        mb_material(s, "Boca", 0.05f, 0.0f, 0.0f, 0.8f),
        mb_material(s, "Sobrancelha", 0.08f, 0.05f, 0.03f, 0.9f),
    };
    if (bust) {
        // the second character: a bust (shoulders and neck still) and a head with real face bones
        int shirt_m = mb_material(s, "Camisa 2", k_look[look].pants[0] + 0.3f, k_look[look].pants[1] + 0.2f, k_look[look].pants[2], 0.7f);
        int skin_m = fm[0];
        mb_part(s, -1, NULL, v3(-0.17f, 0.0f, 1.30f), v3(0.17f, 0.0f, 1.30f), 0.11f, 0.08f, shirt_m, 24);
        mb_part(s, -1, NULL, v3(0, 0, 1.12f), v3(0, 0, 1.33f), 0.16f, 0.10f, shirt_m, 24);
        mb_part(s, -1, NULL, v3(0, 0.005f, 1.38f), v3(0, 0.005f, 1.52f), 0.045f, 0.045f, skin_m, 20);
        ms->arm = scene_add_armature(s, v3(0, 0, 0));
        if (ms->arm < 0) return snprintf(err, err_cap, "sem memória (busto)"), false;
        scene_rename_object(s, ms->arm, "Busto");
        Armature* a = object_armature(s, &s->objects[ms->arm]);
        if (!a) return snprintf(err, err_cap, "sem memória (busto)"), false;
        a->bone_count = 0;
        a->revision++;
        vec3 c = v3(0, 0, MB_BUST_CENTER_Z);
        for (int b = 0; b < MB_FB_COUNT; b++) {
            vec3 h = v3_add(c, v3(k_fb[b].hx, k_fb[b].hy, k_fb[b].hz)), tl = v3_add(c, v3(k_fb[b].tx, k_fb[b].ty, k_fb[b].tz));
            ms->fbone[b] = armature_add_bone(a, k_fb[b].name, h, tl);
            ms->fb_head[b] = h;
        }
        for (int b = 1; b < MB_FB_COUNT; b++)
            if (ms->fbone[b] >= 0 && ms->fbone[0] >= 0) armature_set_bone_parent(a, ms->fbone[b], ms->fbone[0], false);
        armature_update(a);
        for (int b = 0; b < MB_FB_COUNT; b++) ms->fb_rest[b] = ms->fbone[b] >= 0 ? a->bones[ms->fbone[b]].rest : mat4_identity();
        ms->face = mb_face_build(s, -1, NULL, c, fm, false);
        if (ms->face < 0) return snprintf(err, err_cap, "sem memória (rosto do busto)"), false;
        // skinned to the face bones: a group per bone, weights from the regions (in the face frame: vertex - center)
        Mesh* m = &s->meshes[s->objects[ms->face].mesh];
        int grp[MB_FB_COUNT];
        for (int b = 0; b < MB_FB_COUNT; b++) grp[b] = mesh_vgroup_add(m, k_fb[b].name);
        float w[MB_FB_COUNT];
        for (uint32_t v = 0; v < m->vert_count; v++) {
            mb_fb_weights(m->co[v], w); // the face mesh's vertices are already in the face frame (its object sits at c)
            for (int b = 0; b < MB_FB_COUNT; b++)
                if (grp[b] >= 0 && w[b] > 1e-4f) mesh_set_weight(m, grp[b], v, w[b]);
        }
        mesh_weights_changed(m);
        scene_set_parent(s, ms->face, ms->arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
        s->objects[ms->face].deform_modifier = true;
        s->objects[ms->face].deform_armature = ms->arm;
        return true;
    }
    // the mannequin: livecap's source skeleton from the T pose, an ellipsoid per bone, the face on the head
    MbPose rest;
    for (int b = 0; b < LCB_COUNT; b++) quat_identity(rest.rot[b]), rest.has[b] = false;
    for (int i = 0; i < MB_REST_COUNT; i++) rest.has[k_rest[i].bone] = true;
    rest.hips = v3(0, 0, 0.95f);
    LiveFrame f;
    mb_pose_frame(&rest, &f);
    ms->arm = livecap_source_build(s, &f, "Ator", &ms->rig);
    if (ms->arm < 0) return snprintf(err, err_cap, "o esqueleto não foi criado"), false;
    Armature* a = object_armature(s, &s->objects[ms->arm]);
    if (!a) return snprintf(err, err_cap, "o esqueleto não foi criado"), false;
    vec3 head[LCB_COUNT];
    float g[LCB_COUNT][4];
    mb_fk(&rest, rest.hips, head, g);
    int skin_m = mb_material(s, "Pele", k_look[look].skin[0], k_look[look].skin[1], k_look[look].skin[2], 0.5f);
    int shirt_m = mb_material(s, "Camisa", k_look[look].shirt[0], k_look[look].shirt[1], k_look[look].shirt[2], 0.7f);
    int pants_m = mb_material(s, "Calca", k_look[look].pants[0], k_look[look].pants[1], k_look[look].pants[2], 0.7f);
    int shoe_m = mb_material(s, "Sapato", 0.08f, 0.06f, 0.05f, 0.4f);
    if (o->character == MB_CHAR_HUMAN) {
        ms->human = true;
        int hm[MBC_COUNT] = { skin_m, shirt_m, pants_m, shoe_m };
        return mb_human_build(ms, o, head, hm, fm, rep, err, err_cap);
    }
    static const struct { int bone, to; float tx, ty, tz, rx, ry; int mat; } parts[] = {
        // bone, to the head of bone `to` (or by the offset when to < 0), radii, material (0 skin 1 shirt 2 pants 3 shoe)
        { LCB_HIPS, LCB_SPINE, 0, 0, 0, 0.15f, 0.11f, 2 },
        { LCB_SPINE, LCB_CHEST, 0, 0, 0, 0.14f, 0.10f, 1 },
        { LCB_CHEST, LCB_UPPER_CHEST, 0, 0, 0, 0.16f, 0.105f, 1 },
        { LCB_UPPER_CHEST, LCB_NECK, 0, 0, 0, 0.17f, 0.10f, 1 },
        { LCB_NECK, LCB_HEAD, 0, 0, 0, 0.045f, 0.045f, 0 },
        { LCB_LEFT_SHOULDER, LCB_LEFT_UPPER_ARM, 0, 0, 0, 0.05f, 0.05f, 1 },
        { LCB_RIGHT_SHOULDER, LCB_RIGHT_UPPER_ARM, 0, 0, 0, 0.05f, 0.05f, 1 },
        { LCB_LEFT_UPPER_ARM, LCB_LEFT_LOWER_ARM, 0, 0, 0, 0.048f, 0.048f, 1 },
        { LCB_RIGHT_UPPER_ARM, LCB_RIGHT_LOWER_ARM, 0, 0, 0, 0.048f, 0.048f, 1 },
        { LCB_LEFT_LOWER_ARM, LCB_LEFT_HAND, 0, 0, 0, 0.038f, 0.038f, 0 },
        { LCB_RIGHT_LOWER_ARM, LCB_RIGHT_HAND, 0, 0, 0, 0.038f, 0.038f, 0 },
        { LCB_LEFT_HAND, -1, 0.17f, 0, 0, 0.045f, 0.018f, 0 },
        { LCB_RIGHT_HAND, -1, -0.17f, 0, 0, 0.045f, 0.018f, 0 },
        { LCB_LEFT_UPPER_LEG, LCB_LEFT_LOWER_LEG, 0, 0, 0, 0.075f, 0.075f, 2 },
        { LCB_RIGHT_UPPER_LEG, LCB_RIGHT_LOWER_LEG, 0, 0, 0, 0.075f, 0.075f, 2 },
        { LCB_LEFT_LOWER_LEG, LCB_LEFT_FOOT, 0, 0, 0, 0.055f, 0.055f, 2 },
        { LCB_RIGHT_LOWER_LEG, LCB_RIGHT_FOOT, 0, 0, 0, 0.055f, 0.055f, 2 },
        { LCB_LEFT_FOOT, LCB_LEFT_TOES, 0, 0, 0, 0.045f, 0.035f, 3 },
        { LCB_RIGHT_FOOT, LCB_RIGHT_TOES, 0, 0, 0, 0.045f, 0.035f, 3 },
        { LCB_LEFT_TOES, -1, 0, -0.06f, 0, 0.042f, 0.022f, 3 },
        { LCB_RIGHT_TOES, -1, 0, -0.06f, 0, 0.042f, 0.022f, 3 },
    };
    int mats[4] = { skin_m, shirt_m, pants_m, shoe_m };
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        int b = parts[i].bone, ab = ms->rig.bone[b];
        if (ab < 0) continue;
        vec3 pa = head[b];
        vec3 pb = parts[i].to >= 0 ? head[parts[i].to] : v3_add(pa, v3(parts[i].tx, parts[i].ty, parts[i].tz));
        if (b == LCB_LEFT_FOOT || b == LCB_RIGHT_FOOT) pa = v3_add(pa, v3(0, 0.03f, -0.035f)), pb.z -= 0.015f; // the heel
        mb_part(s, ms->arm, a->bones[ab].name, pa, pb, parts[i].rx, parts[i].ry, mats[parts[i].mat], 20);
    }
    int hb = ms->rig.bone[LCB_HEAD];
    ms->face = mb_face_build(s, ms->arm, hb >= 0 ? a->bones[hb].name : "", v3_add(head[LCB_HEAD], v3(0, 0, MB_HEAD_CENTER)), fm, true);
    if (ms->face < 0) return snprintf(err, err_cap, "sem memória (rosto)"), false;
    return true;
}

// Poses the scene at take time t (body, face values, the light's flash).
static void mb_scene_pose(MbScene* ms, const MbTake* k, uint32_t seed, double t, MbPose* p, float* face) {
    mb_pose_at(t, p);
    LiveFrame f;
    mb_pose_frame(p, &f);
    mb_motion_face(t, seed, face);
    for (int i = 0; i < MB_FACE_COUNT; i++) f.blend[i] = face[i], f.has_blend[i] = true;
    livecap_source_pose(ms->s, &ms->rig, &f);
    if (ms->human) { // the human takes the source skeleton's pose through the retarget
        Armature* sa = object_armature(ms->s, &ms->s->objects[ms->arm]);
        Armature* ha = object_armature(ms->s, &ms->s->objects[ms->harm]);
        if (sa && ha) retarget_pose(ms->rt, sa, sa->charmap, ha, ha->charmap, 0.0f, NULL);
    }
    livecap_face_apply(ms->s, ms->face, &f);
    float flash = 1.0f;
    for (int i = 0; i < k->flash_count; i++)
        if (t >= k->flash[i] && t < k->flash[i] + MB_FLASH_SECONDS) flash = 4.0f;
    ms->s->objects[ms->sun].light_power_w = ms->sun_power * flash;
}

// Places source si's camera for take time t (the drone flies; the face camera follows the head).
static void mb_place_camera(MbScene* ms, int si, int kind, double t, const MbPose* p) {
    Scene* s = ms->s;
    Object* c = &s->objects[ms->cam[si]];
    vec3 pos, target;
    if (kind == MB_SRC_DRONE) {
        mb_drone_camera(t, p->hips, &pos, &target);
    } else if (kind == MB_SRC_FACE) {
        // in front of the face along the body's heading, a little below the eyes: a webcam that keeps up with the actor
        float j[MBJ_COUNT * 3];
        mb_joints_of_pose(p, j);
        vec3 hd = v3(j[MBJ_HEAD * 3], j[MBJ_HEAD * 3 + 1], j[MBJ_HEAD * 3 + 2]);
        float heading = MB_TURN * (float)t;
        vec3 fwd = v3(sinf(heading), -cosf(heading), 0.0f); // the body's front
        target = v3_add(hd, v3(0, 0, MB_HEAD_CENTER - 0.01f));
        pos = v3_add(target, v3_add(v3_scale(fwd, 0.55f), v3(0.04f * sinf((float)(0.9 * t)), 0, -0.05f)));
    } else {
        return; // fixed cameras stay
    }
    c->loc = pos;
    c->rot = mb_look_euler(pos, target);
}

// Poses the bust at take time t: the face bones (root first) and its shape keys; the flash. Returns the face sphere's
// center (posed: the projection check's probe); *gap grows by the posed heads and tails against the truth's.
static vec3 mb_bust_pose_scene(MbScene* ms, const MbTake* k, uint32_t seed, double t, float* face, float* gap) {
    mat4 P[MB_FB_COUNT];
    mb_bust_poses(ms, t, seed, P, face);
    Armature* a = object_armature(ms->s, &ms->s->objects[ms->arm]);
    if (a) {
        if (ms->fbone[0] >= 0) armature_set_pose_matrix(a, ms->fbone[0], P[0]);
        armature_update(a);
        for (int b = 1; b < MB_FB_COUNT; b++)
            if (ms->fbone[b] >= 0) armature_set_pose_matrix(a, ms->fbone[b], P[b]);
        armature_update(a);
        for (int b = 0; b < MB_FB_COUNT; b++) {
            if (ms->fbone[b] < 0) continue;
            const Bone* bn = &a->bones[ms->fbone[b]];
            *gap = fmaxf(*gap, v3_len(v3_sub(bone_pose_head(bn), v3(P[b].m[12], P[b].m[13], P[b].m[14]))));
            *gap = fmaxf(*gap, v3_len(v3_sub(bone_pose_tail(bn), mat4_mul_point(P[b], v3(0, bn->length, 0)))));
        }
    }
    LiveFrame f;
    livecap_frame_clear(&f);
    for (int i = 0; i < MB_FACE_COUNT; i++) f.blend[i] = face[i], f.has_blend[i] = true;
    livecap_face_apply(ms->s, ms->face, &f);
    float flash = 1.0f;
    for (int i = 0; i < k->flash_count; i++)
        if (t >= k->flash[i] && t < k->flash[i] + MB_FLASH_SECONDS) flash = 4.0f;
    ms->s->objects[ms->sun].light_power_w = ms->sun_power * flash;
    mat4 inv;
    if (!mat4_inverse(ms->fb_rest[0], &inv)) return v3(0, 0, MB_BUST_CENTER_Z);
    return mat4_mul_point(mat4_mul(P[0], inv), v3(0, 0, MB_BUST_CENTER_Z));
}

static void mb_camera_record(const RenderCamera* rc, float* out) {
    out[0] = rc->pos.x, out[1] = rc->pos.y, out[2] = rc->pos.z;
    out[3] = rc->fwd.x, out[4] = rc->fwd.y, out[5] = rc->fwd.z;
    out[6] = rc->right.x, out[7] = rc->right.y, out[8] = rc->right.z;
    out[9] = rc->up.x, out[10] = rc->up.y, out[11] = rc->up.z;
    out[12] = rc->half_w, out[13] = rc->half_h;
}

static bool mb_render(const Scene* s, const RenderCamera* rc, uint8_t* rgba, char* err, size_t err_cap) {
    RenderJob* job = render_start_ex(s, rc, s->render.samples, 0, err, err_cap);
    if (!job) return false;
    RenderStatus st;
    for (;;) {
        render_get_status(job, &st);
        if (st.finished) break;
        double t0 = tl_time_seconds();
        while (tl_time_seconds() - t0 < 0.002) tl_yield();
    }
    ColorView cv = render_color_view(&s->render);
    render_resolve(job, &cv, rgba);
    render_free(job);
    return true;
}

// The sound of source si over its frames: the world's sound heard at its own time plus its own noise.
static float* mb_source_audio(const MbTake* k, const MbSource* src, int si, int64_t* frames) {
    double secs = src->frame_count / src->fps_nominal;
    int64_t n = (int64_t)ceil(secs * MB_AUDIO_RATE);
    float* a = malloc((size_t)(n > 0 ? n : 1) * sizeof(float));
    if (!a) return NULL;
    (void)si;
    float gain = 1.0f;
    for (size_t i = 0; i < sizeof k_src / sizeof k_src[0]; i++)
        if (strcmp(k_src[i].name, src->name) == 0) gain = k_src[i].gain;
    for (int64_t i = 0; i < n; i++) {
        double ts = (double)i / MB_AUDIO_RATE;
        double tt = src->sync_offset + src->sync_scale * ts;
        a[i] = clampf(gain * mb_world_sound(tt, k) + mb_source_noise(src, si, i, ts), -1.0f, 1.0f);
    }
    *frames = n;
    return a;
}

bool mb_synth_generate(const MbSynthSettings* o, const char* out_dir, MbTake* truth, MbSynthReport* rep,
                       void (*progress)(void* user, int done, int total), void* user, char* err, size_t err_cap) {
    MbSynthReport lrep;
    if (!rep) rep = &lrep;
    memset(rep, 0, sizeof *rep);
    snprintf(rep->video_kind, sizeof rep->video_kind, "-");
    double t_start = tl_time_seconds();
    char dir[MB_PATH_LEN];
    snprintf(dir, sizeof dir, "%s/%s", out_dir, o->scene);
    if (!tl_make_dirs(dir)) return snprintf(err, err_cap, "não criou a pasta %s", dir), false;
    MbTake k;
    memset(&k, 0, sizeof k);
    snprintf(k.scene, sizeof k.scene, "%s", o->scene);
    k.duration = o->duration;
    k.ground_z = 0.0f;
    // events: claps and flashes after every source started (the latest starts at 0.811 s)
    for (double c = 1.05; c < o->duration - 0.25 && k.clap_count < 16; c += 0.93) k.clap[k.clap_count++] = c;
    for (double c = 1.30; c < o->duration - 0.25 && k.flash_count < 16; c += 2.9) k.flash[k.flash_count++] = c;
    // the truth's grid: joints, contacts, face
    int nt = (int)floor(o->duration * o->truth_rate + 1e-9) + 1;
    k.joint_count = MBJ_COUNT;
    for (int j = 0; j < MBJ_COUNT; j++) k.joint_id[j] = j;
    k.frames = k.face_frames = nt;
    k.t = malloc((size_t)nt * sizeof(double));
    k.face_t = malloc((size_t)nt * sizeof(double));
    k.joints = malloc((size_t)nt * MBJ_COUNT * 3 * sizeof(float));
    k.contact = calloc((size_t)nt * 2, 1);
    k.face = malloc((size_t)nt * MB_FACE_COUNT * sizeof(float));
    if (!k.t || !k.face_t || !k.joints || !k.contact || !k.face) {
        mb_take_free(&k);
        return snprintf(err, err_cap, "sem memória"), false;
    }
    for (int i = 0; i < nt; i++) {
        double t = i / o->truth_rate;
        k.t[i] = k.face_t[i] = t;
        mb_motion_joints(t, &k.joints[(size_t)i * MBJ_COUNT * 3]);
        mb_motion_face(t, o->seed, &k.face[(size_t)i * MB_FACE_COUNT]);
    }
    // contacts: the ankle at the floor height (within 1 cm) and slow (< 0.15 m/s horizontally)
    for (int i = 0; i < nt; i++)
        for (int s = 0; s < 2; s++) {
            int fj = s == 0 ? MBJ_L_FOOT : MBJ_R_FOOT;
            const float* p = &k.joints[((size_t)i * MBJ_COUNT + fj) * 3];
            int i2 = i + 1 < nt ? i + 1 : i - 1;
            const float* q = &k.joints[((size_t)i2 * MBJ_COUNT + fj) * 3];
            float v = sqrtf((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1])) * (float)o->truth_rate;
            k.contact[i * 2 + s] = p[2] < MB_ANKLE_Z + 0.01f && v < 0.15f;
        }
    // the truth's own sliding: the largest horizontal step of a foot between two frames in contact
    float max_slide = 0.0f;
    for (int i = 0; i + 1 < nt; i++)
        for (int s = 0; s < 2; s++) {
            if (!k.contact[i * 2 + s] || !k.contact[(i + 1) * 2 + s]) continue;
            int fj = s == 0 ? MBJ_L_FOOT : MBJ_R_FOOT;
            const float* p = &k.joints[((size_t)i * MBJ_COUNT + fj) * 3];
            const float* q = &k.joints[((size_t)(i + 1) * MBJ_COUNT + fj) * 3];
            max_slide = fmaxf(max_slide, sqrtf((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1])));
        }
    rep->max_foot_slide_m = max_slide;
    // the sources
    int ns = 0;
    for (int i = 0; i < (int)(sizeof k_src / sizeof k_src[0]) && ns < MB_MAX_SOURCES; i++) {
        if (k_src[i].kind == MB_SRC_FIXED && i >= o->fixed_cameras) continue;
        if (k_src[i].kind == MB_SRC_DRONE && !o->drone) continue;
        if (k_src[i].kind == MB_SRC_FACE && !o->face_cam) continue;
        if (k_src[i].kind == MB_SRC_FACE_BONES && !o->face_bones_cam) continue;
        MbSource* src = &k.src[ns];
        snprintf(src->name, sizeof src->name, "%s", k_src[i].name);
        src->kind = k_src[i].kind;
        bool close = src->kind == MB_SRC_FACE || src->kind == MB_SRC_FACE_BONES;
        src->role = close ? MB_ROLE_FACE : MB_ROLE_BODY;
        src->width = close ? o->face_size : o->width;
        src->height = close ? o->face_size : o->height;
        src->fps_nominal = k_src[i].fps;
        src->sync_offset = k_src[i].offset;
        src->sync_scale = k_src[i].scale;
        src->lens_mm = k_src[i].lens;
        src->frame_count = (int)floor((o->duration - src->sync_offset) / src->sync_scale * src->fps_nominal + 1e-9) + 1;
        if (src->frame_count < 1) continue;
        src->cam = calloc((size_t)src->frame_count * MB_CAM_FLOATS, sizeof(float));
        src->uv = calloc((size_t)src->frame_count * MBJ_COUNT * 2, sizeof(float));
        if (!src->cam || !src->uv) {
            mb_take_free(&k);
            return snprintf(err, err_cap, "sem memória"), false;
        }
        ns++;
    }
    k.source_count = ns;
    int total = 0;
    for (int i = 0; i < ns; i++) total += k.src[i].frame_count;
    // the scene
    MbScene ms;
    memset(&ms, 0, sizeof ms);
    ms.s = calloc(1, sizeof(Scene));
    if (!ms.s) {
        mb_take_free(&k);
        return snprintf(err, err_cap, "sem memória"), false;
    }
    bool ok = mb_scene_build(&ms, o, false, rep, err, err_cap);
    // the second character's scene (the bust with face bones), when a source films it
    MbScene msb;
    memset(&msb, 0, sizeof msb);
    bool has_bust = false;
    for (int si = 0; si < ns; si++) has_bust |= k.src[si].kind == MB_SRC_FACE_BONES;
    if (ok && has_bust) {
        msb.s = calloc(1, sizeof(Scene));
        ok = msb.s != NULL;
        if (!ok) snprintf(err, err_cap, "sem memória");
        else ok = mb_scene_build(&msb, o, true, rep, err, err_cap);
    }
    // cameras: one object per source (index into k_src by name), in the scene it films
    for (int si = 0; ok && si < ns; si++) {
        MbSource* src = &k.src[si];
        int ki = 0;
        while (strcmp(k_src[ki].name, src->name) != 0) ki++;
        vec3 pos = v3(0, -6, 1.5f), target = v3(0, 0, 0.9f);
        if (src->kind == MB_SRC_FIXED) mb_fixed_camera(ki, &pos, &target);
        MbScene* sc = src->kind == MB_SRC_FACE_BONES ? &msb : &ms;
        if (src->kind == MB_SRC_FACE_BONES) target = v3(0, 0, MB_BUST_CENTER_Z - 0.01f), pos = v3(0.05f, -0.62f, MB_BUST_CENTER_Z - 0.03f);
        ms.cam[si] = scene_add_camera(sc->s, pos, mb_look_euler(pos, target));
        if (ms.cam[si] < 0) {
            ok = false;
            snprintf(err, err_cap, "sem memória (câmera)");
            break;
        }
        sc->s->objects[ms.cam[si]].cam_lens_mm = src->lens_mm;
        scene_rename_object(sc->s, ms.cam[si], src->name);
    }
    // the face bones' truth on the truth's grid
    if (ok && has_bust) {
        k.fbone_count = MB_FB_COUNT;
        for (int b = 0; b < MB_FB_COUNT; b++) snprintf(k.fbone_name[b], sizeof k.fbone_name[b], "%s", k_fb[b].name);
        k.fbone_frames = nt;
        k.fbone_t = malloc((size_t)nt * sizeof(double));
        k.fbone = malloc((size_t)nt * MB_FB_COUNT * MB_FBONE_FLOATS * sizeof(float));
        ok = k.fbone_t && k.fbone;
        if (!ok) snprintf(err, err_cap, "sem memória");
        float fv[MB_FACE_COUNT];
        mat4 P[MB_FB_COUNT];
        for (int i = 0; ok && i < nt; i++) {
            k.fbone_t[i] = k.t[i];
            mb_bust_poses(&msb, k.t[i], o->seed, P, fv);
            mb_fbone_record(P, &k.fbone[(size_t)i * MB_FB_COUNT * MB_FBONE_FLOATS]);
        }
    }
    // a check of the posing: the armature's joints against the bench's kinematics at a few times
    MbPose p;
    float face[MB_FACE_COUNT];
    for (int c = 0; ok && c < 4; c++) {
        double t = o->duration * (0.1 + 0.27 * c);
        mb_scene_pose(&ms, &k, o->seed, t, &p, face);
        scene_evaluate(ms.s, 0);
        float j[MBJ_COUNT * 3];
        mb_joints_of_pose(&p, j);
        if (ms.human) { // the human's joints (through the retarget) against the bench's kinematics
            float hj[MBJ_COUNT * 3];
            mb_human_joints(&ms, hj);
            for (int q = 0; q < MBJ_COUNT; q++)
                rep->pose_check_m = fmaxf(rep->pose_check_m, sqrtf((hj[q * 3] - j[q * 3]) * (hj[q * 3] - j[q * 3]) + (hj[q * 3 + 1] - j[q * 3 + 1]) * (hj[q * 3 + 1] - j[q * 3 + 1]) +
                                                               (hj[q * 3 + 2] - j[q * 3 + 2]) * (hj[q * 3 + 2] - j[q * 3 + 2])));
        }
        Armature* a = object_armature(ms.s, &ms.s->objects[ms.arm]);
        mat4 am = object_matrix(&ms.s->objects[ms.arm]);
        for (int q = 0; a && q < MBJ_COUNT; q++) {
            int b = k_joint_bone[q];
            if (b < 0 || ms.rig.bone[b] < 0) continue;
            vec3 h = mat4_mul_point(am, bone_pose_head(&a->bones[ms.rig.bone[b]]));
            float gap = v3_len(v3_sub(h, v3(j[q * 3], j[q * 3 + 1], j[q * 3 + 2])));
            rep->pose_check_m = fmaxf(rep->pose_check_m, gap);
        }
    }
    // render every source
    uint8_t* rgba = NULL;
    int done = 0;
    double render_s = 0.0, encode_s = 0.0;
    bool all_video = o->write_video;
    for (int si = 0; ok && si < ns; si++) {
        MbSource* src = &k.src[si];
        int w = src->width, h = src->height;
        free(rgba);
        rgba = malloc((size_t)w * h * 4);
        if (!rgba) {
            ok = false;
            snprintf(err, err_cap, "sem memória");
            break;
        }
        int64_t na = 0;
        float* audio = mb_source_audio(&k, src, si, &na);
        if (!audio) {
            ok = false;
            snprintf(err, err_cap, "sem memória");
            break;
        }
        char path[MB_PATH_LEN * 2], aerr[256] = "";
        snprintf(src->wav, sizeof src->wav, "%s.wav", src->name);
        snprintf(path, sizeof path, "%s/%s", dir, src->wav);
        if (!audio_write_wav(path, audio, na, 1, MB_AUDIO_RATE, AUDIO_WAV_S16, aerr, sizeof aerr)) {
            ok = false;
            snprintf(err, err_cap, "WAV de %s: %s", src->name, aerr);
            free(audio);
            break;
        }
        VideoWriter* vw = NULL;
        if (o->write_video) {
            OutputSettings os;
            output_settings_default(&os);
            os.video_quality = VQ_HIGH;
            os.audio_channels = 1;
            os.audio_mixrate = MB_AUDIO_RATE;
            os.video_gop = 30;
            VideoAudio va = { audio, na, MB_AUDIO_RATE, 1 };
            const char* why = NULL;
            if (video_backend(os.video_container, os.video_codec, &why) == VBACK_NONE) {
                os.video_container = VID_AVI;
                os.video_codec = VCODEC_MJPEG;
            }
            snprintf(src->video, sizeof src->video, "%s%s", src->name, video_extension(os.video_container));
            snprintf(path, sizeof path, "%s/%s", dir, src->video);
            vw = video_open_av(path, &os, w, h, src->fps_nominal, &va, aerr, sizeof aerr);
            if (!vw && os.video_container != VID_AVI) { // Media Foundation refused: our own AVI
                os.video_container = VID_AVI;
                os.video_codec = VCODEC_MJPEG;
                snprintf(src->video, sizeof src->video, "%s%s", src->name, video_extension(os.video_container));
                snprintf(path, sizeof path, "%s/%s", dir, src->video);
                vw = video_open_av(path, &os, w, h, src->fps_nominal, &va, aerr, sizeof aerr);
            }
            if (vw) snprintf(rep->video_kind, sizeof rep->video_kind, "%s", os.video_container == VID_AVI ? "avi" : "mp4");
            else src->video[0] = 0, all_video = false;
        }
        free(audio);
        for (int fi = 0; ok && fi < src->frame_count; fi++) {
            double ts = fi / src->fps_nominal;
            double tt = src->sync_offset + src->sync_scale * ts;
            bool bust = src->kind == MB_SRC_FACE_BONES;
            Scene* cs = bust ? msb.s : ms.s;
            vec3 bust_probe = v3(0, 0, 0);
            if (bust) bust_probe = mb_bust_pose_scene(&msb, &k, o->seed, tt, face, &rep->fbone_check_m);
            else {
                mb_scene_pose(&ms, &k, o->seed, tt, &p, face);
                mb_place_camera(&ms, si, src->kind, tt, &p);
            }
            scene_evaluate(cs, 0);
            RenderCamera rc;
            render_camera_from_scene(cs, ms.cam[si], w, h, &rc);
            float* cr = &src->cam[(size_t)fi * MB_CAM_FLOATS];
            mb_camera_record(&rc, cr);
            float j[MBJ_COUNT * 3];
            if (!bust) mb_joints_of_pose(&p, j);
            for (int q = 0; q < MBJ_COUNT; q++) {
                float u = -1.0f, v = -1.0f; // the bust's camera does not see the mannequin
                if (bust || !mb_source_project(src, fi, &j[q * 3], &u, &v)) u = v = -1.0f;
                src->uv[((size_t)fi * MBJ_COUNT + q) * 2] = u;
                src->uv[((size_t)fi * MBJ_COUNT + q) * 2 + 1] = v;
            }
            double t0 = tl_time_seconds();
            if (!(o->render ? o->render(o->render_user, cs, &rc, rgba, err, err_cap) : mb_render(cs, &rc, rgba, err, err_cap))) {
                ok = false;
                break;
            }
            double t1 = tl_time_seconds();
            render_s += t1 - t0;
            if (vw && !video_write_frame(vw, rgba, aerr, sizeof aerr)) {
                video_close(vw, aerr, sizeof aerr);
                vw = NULL;
                src->video[0] = 0;
                all_video = false;
            }
            if (fi == src->frame_count / 2) { // a still of the middle frame, to look at, and the projection's check
                snprintf(path, sizeof path, "%s/%s_meio.png", dir, src->name);
                png_write_rgba(path, rgba, w, h);
                float probe[3], u, v;
                const float* want;
                if (bust) {
                    probe[0] = bust_probe.x, probe[1] = bust_probe.y, probe[2] = bust_probe.z;
                    want = k_look[o->look].skin;
                } else if (src->kind == MB_SRC_FACE) {
                    // the head's center: the ray through it meets the face's skin (the nose)
                    for (int e = 0; e < 3; e++) probe[e] = j[MBJ_HEAD * 3 + e];
                    probe[2] += MB_HEAD_CENTER;
                    want = k_look[o->look].skin;
                } else {
                    for (int e = 0; e < 3; e++) probe[e] = j[MBJ_CHEST * 3 + e];
                    want = k_look[o->look].shirt;
                }
                if (mb_source_project(src, fi, probe, &u, &v) && u >= 1 && v >= 1 && u < w - 1 && v < h - 1) {
                    rep->proj_checks++;
                    const uint8_t* px = &rgba[((size_t)(int)v * w + (int)u) * 4];
                    int wc = want[0] >= want[1] && want[0] >= want[2] ? 0 : want[1] >= want[2] ? 1 : 2;
                    int pc = px[0] >= px[1] && px[0] >= px[2] ? 0 : px[1] >= px[2] ? 1 : 2;
                    if (wc == pc) rep->proj_hits++;
                }
            }
            encode_s += tl_time_seconds() - t1;
            done++;
            rep->frames_rendered = done;
            if (progress) progress(user, done, total);
        }
        if (vw) {
            double t1 = tl_time_seconds();
            if (!video_close(vw, aerr, sizeof aerr)) src->video[0] = 0, all_video = false;
            encode_s += tl_time_seconds() - t1;
        }
    }
    free(rgba);
    retarget_free(ms.rt);
    scene_clear(ms.s);
    free(ms.s);
    if (msb.s) scene_clear(msb.s), free(msb.s);
    rep->sources = ns;
    rep->video_ok = o->write_video && all_video;
    if (ok) ok = mb_take_write(&k, dir, "verdade.txt", err, err_cap);
    rep->seconds_render = render_s;
    rep->seconds_encode = encode_s;
    rep->seconds_total = tl_time_seconds() - t_start;
    if (ok && truth) *truth = k;
    else mb_take_free(&k);
    return ok;
}
