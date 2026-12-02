// Crowds: the pose caches of the agent types (every frame of every clip skinned once, in place, with the clips' root
// motion) and the crowd anim graphs (an AnimGraph of the scene run for many agents at once over those caches).
#include "crowd_internal.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "animgraph.h"
#include "armature.h"
#include "material.h"
#include "mesh.h"
#include "platform.h"
#include "scene.h"

float crowd_fps(const Scene* s) { return s->fps > 0.0f ? s->fps : 24.0f; }

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static vec3 axis_vec(int a) {
    switch (a) {
    case CROWD_AXIS_NX: return v3(-1, 0, 0);
    case CROWD_AXIS_PY: return v3(0, 1, 0);
    case CROWD_AXIS_NY: return v3(0, -1, 0);
    case CROWD_AXIS_PZ: return v3(0, 0, 1);
    case CROWD_AXIS_NZ: return v3(0, 0, -1);
    default: return v3(1, 0, 0);
    }
}

void crowd_axis_basis(int forward, int up, vec3* f, vec3* l, vec3* u) {
    *f = axis_vec(forward);
    *u = axis_vec(up);
    if (fabsf(v3_dot(*f, *u)) > 0.5f) *u = fabsf(f->z) > 0.5f ? v3(0, 1, 0) : v3(0, 0, 1);
    *l = v3_cross(*u, *f); // X x Y = Z: left = up x forward
}

void crowd_agent_tint(const CrowdTypeDesc* ty, uint32_t seed, float out[2]) {
    out[0] = 1.0f + ty->color_var * (crowd_rand01(seed, 11) * 2.0f - 1.0f); // value
    out[1] = ty->hue_var * (crowd_rand01(seed, 12) * 2.0f - 1.0f);          // hue turn (fraction of the circle)
}

void crowd_tint_color(const float tint[2], const float base[3], float out[3]) {
    // the hue turned about the gray axis (keeps the luminance roughly), then the value
    float a = tint[1] * 2.0f * TL_PI, c = cosf(a), sn = sinf(a), k = (1.0f - c) / 3.0f, q = sqrtf(1.0f / 3.0f) * sn;
    float m[3][3] = { { c + k, k - q, k + q }, { k + q, c + k, k - q }, { k - q, k + q, c + k } };
    for (int i = 0; i < 3; i++) out[i] = fmaxf((m[i][0] * base[0] + m[i][1] * base[1] + m[i][2] * base[2]) * tint[0], 0.0f);
}

uint32_t crowd_pack_color(const float c[3]) {
    uint32_t p = 0;
    for (int k = 0; k < 3; k++) p |= (uint32_t)lroundf(clampf(c[k] * 0.5f, 0.0f, 1.0f) * 1023.0f) << (10 * k);
    return p;
}

void crowd_unpack_color(uint32_t p, float out[3]) {
    for (int k = 0; k < 3; k++) out[k] = (float)((p >> (10 * k)) & 1023u) / 1023.0f * 2.0f;
}

void crowd_type_tints(const Scene* s, CrowdTypeCache* c) {
    (void)s;
    c->tint_count = 0;
    for (int k = 0; k < c->part_count; k++) {
        CrowdPart* p = &c->parts[k];
        for (int sl = 0; sl < CROWD_MAX_SLOTS; sl++) p->slot_tint[sl] = 255;
        for (int sl = 0; sl < p->slots; sl++) {
            int key = p->slot_mat[sl] >= 0 ? p->slot_mat[sl] : -2 - k; // a slot without material: its part's color
            int t = -1;
            for (int i = 0; i < c->tint_count && t < 0; i++)
                if (c->tint_mat[i] == key) t = i;
            if (t < 0 && c->tint_count < CROWD_MAX_TINTS) {
                t = c->tint_count++;
                c->tint_mat[t] = key;
                memcpy(c->tint_base[t], p->slot_color[sl], sizeof c->tint_base[t]);
            }
            if (t >= 0) p->slot_tint[sl] = (uint8_t)t;
        }
    }
    for (int i = 0; i < c->tint_count; i++)
        if (c->tint_mat[i] < -1) c->tint_mat[i] = -1; // stored as "no material"
}

static float srgb_to_lin(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }
static float lin_to_srgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(fmaxf(v, 0.0f), 1.0f / 2.4f) - 0.055f; }

static void rgb_to_hsv(const float c[3], float* h, float* s, float* v) {
    float mx = fmaxf(c[0], fmaxf(c[1], c[2])), mn = fminf(c[0], fminf(c[1], c[2])), d = mx - mn;
    *v = mx;
    *s = mx > 1e-6f ? d / mx : 0.0f;
    if (d < 1e-6f) *h = 0.0f;
    else if (mx == c[0]) *h = fmodf((c[1] - c[2]) / d / 6.0f + 1.0f, 1.0f);
    else if (mx == c[1]) *h = ((c[2] - c[0]) / d + 2.0f) / 6.0f;
    else *h = ((c[0] - c[1]) / d + 4.0f) / 6.0f;
}

static void hsv_to_rgb(float h, float s, float v, float c[3]) {
    h = (h - floorf(h)) * 6.0f;
    int i = (int)h;
    float f = h - (float)i, p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
    switch (i % 6) {
    case 0: c[0] = v, c[1] = t, c[2] = p; break;
    case 1: c[0] = q, c[1] = v, c[2] = p; break;
    case 2: c[0] = p, c[1] = v, c[2] = t; break;
    case 3: c[0] = p, c[1] = q, c[2] = v; break;
    case 4: c[0] = t, c[1] = p, c[2] = v; break;
    default: c[0] = v, c[1] = p, c[2] = q; break;
    }
}

// Skin tones and hair colors (sRGB, light to dark): an agent picks a point along the list.
static const uint8_t SKIN[][3] = { { 255, 224, 199 }, { 243, 204, 176 }, { 230, 184, 150 }, { 210, 160, 120 }, { 186, 130, 96 },
                                   { 152, 100, 70 },  { 118, 76, 52 },   { 88, 56, 40 },    { 62, 40, 30 } };
static const uint8_t HAIR[][3] = { { 22, 18, 16 },  { 40, 28, 22 },  { 62, 42, 30 },    { 96, 64, 42 },   { 132, 92, 58 },
                                   { 176, 136, 86 }, { 214, 182, 128 }, { 140, 62, 32 }, { 150, 146, 140 } };

static void palette_pick(const uint8_t (*pal)[3], int n, float r, float out[3]) {
    float x = r * (float)(n - 1);
    int i = (int)floorf(x);
    if (i >= n - 1) i = n - 2;
    float u = x - (float)i;
    for (int k = 0; k < 3; k++) out[k] = srgb_to_lin(((float)pal[i][k] * (1.0f - u) + (float)pal[i + 1][k] * u) / 255.0f);
}

// A material variation applied to a color (linear in, linear out): the spread in HSV over the display colors.
static void matvar_apply(const CrowdMatVarDesc* v, uint32_t seed, int salt, const float base[3], float out[3]) {
    uint32_t sd = crowd_hash(seed ^ v->seed ^ ((uint32_t)salt * 0x27d4eb2du));
    float r1 = crowd_rand01(sd, 31), r2 = crowd_rand01(sd, 32), r3 = crowd_rand01(sd, 33), r4 = crowd_rand01(sd, 34);
    float c[3];
    memcpy(c, base, sizeof c);
    if (v->mode != CROWD_MV_HSV) {
        float pick[3];
        if (v->mode == CROWD_MV_SKIN) palette_pick(SKIN, (int)(sizeof SKIN / sizeof SKIN[0]), r1, pick);
        else if (v->mode == CROWD_MV_HAIR) palette_pick(HAIR, (int)(sizeof HAIR / sizeof HAIR[0]), r1 * r1 * 0.85f + (r4 > 0.9f ? 0.15f : 0.0f), pick);
        else {
            int i = (int)floorf(r1 * (float)v->ncolors);
            if (i >= v->ncolors) i = v->ncolors - 1;
            memcpy(pick, v->colors[i], sizeof pick);
        }
        for (int k = 0; k < 3; k++) c[k] = base[k] + (pick[k] - base[k]) * v->mix;
    }
    float s3[3] = { lin_to_srgb(c[0]), lin_to_srgb(c[1]), lin_to_srgb(c[2]) }, h, s, val;
    rgb_to_hsv(s3, &h, &s, &val);
    float sp = v->mode == CROWD_MV_HSV || v->mode == CROWD_MV_PALETTE ? 1.0f : 0.35f; // the palettes: a little spread
    h += v->hue * sp * (r2 * 2.0f - 1.0f);
    s = clampf(s * (1.0f + v->sat * sp * (r3 * 2.0f - 1.0f)), 0.0f, 1.0f);
    val = fmaxf(val * (1.0f + v->val * sp * (crowd_rand01(sd, 35) * 2.0f - 1.0f)), 0.0f);
    hsv_to_rgb(h, s, val, s3);
    for (int k = 0; k < 3; k++) out[k] = srgb_to_lin(s3[k]);
}

void crowd_tint_of(const CrowdTypeDesc* ty, const CrowdTypeCache* c, int tint, uint32_t seed, float out[3]) {
    const float* base = c->tint_base[tint];
    int mat = c->tint_mat[tint];
    const CrowdMatVarDesc* v = NULL;
    for (int i = 0; i < ty->mv_count && !v; i++)
        if (ty->mv[i].material >= 0 && ty->mv[i].material == mat) v = &ty->mv[i];
    for (int i = 0; i < ty->mv_count && !v; i++) // a variation without material: every slot without its own
        if (ty->mv[i].material < 0) v = &ty->mv[i];
    float col[3];
    if (v) matvar_apply(v, seed, mat >= 0 ? mat : 1000 + tint, base, col);
    else memcpy(col, base, sizeof col);
    float t[2];
    crowd_agent_tint(ty, seed, t);
    crowd_tint_color(t, col, out);
}

// ======================================================================================================================
// The character: its parts and the agent space
// ======================================================================================================================

typedef struct Rig {
    const Scene* s;
    int object;          // the agent type's object
    const Armature* arm; // NULL: a prop
    mat4 A;              // its world matrix
    mat4 to_agent;       // world -> agent space (rotation and the axes; the scale stays: the character's real size)
    int parts[CROWD_MAX_PARTS];
    int kind[CROWD_MAX_PARTS]; // 0 rigid with the object, 1 skinned, 2 on a bone
    int bone[CROWD_MAX_PARTS];
    mat4 pw_now_inv[CROWD_MAX_PARTS]; // bone parts: (parent bone's world now)^-1
    int part_count;
    int root;            // the root bone (root motion), -1
} Rig;

static bool rig_setup(const Scene* s, const CrowdTypeDesc* ty, Rig* r) {
    memset(r, 0, sizeof *r);
    r->s = s;
    r->object = ty->object;
    r->root = -1;
    if (ty->object < 0 || ty->object >= s->object_count) return false;
    const Object* ao = &s->objects[ty->object];
    r->A = object_matrix(ao);
    vec3 loc, sc;
    mat4 rot;
    mat4_decompose(r->A, &loc, &rot, &sc);
    vec3 f, l, u;
    crowd_axis_basis(ty->forward, ty->up, &f, &l, &u);
    mat4 rinv = rot; // rotation: its transpose
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) rinv.m[i * 4 + j] = rot.m[j * 4 + i];
    rinv.m[12] = rinv.m[13] = rinv.m[14] = 0.0f;
    mat4 axes = mat4_identity(); // rows f, l, u
    axes.m[0] = f.x, axes.m[4] = f.y, axes.m[8] = f.z;
    axes.m[1] = l.x, axes.m[5] = l.y, axes.m[9] = l.z;
    axes.m[2] = u.x, axes.m[6] = u.y, axes.m[10] = u.z;
    r->to_agent = mat4_mul(axes, mat4_mul(rinv, mat4_translate(v3_scale(loc, -1.0f))));
    r->arm = ao->type == OBJ_ARMATURE ? object_armature_c(s, ao) : NULL;
    if (ao->type == OBJ_MESH && ao->mesh >= 0) {
        r->parts[0] = ty->object;
        r->kind[0] = 0;
        r->bone[0] = -1;
        r->part_count = 1;
    }
    for (int i = 0; i < s->object_count && r->part_count < CROWD_MAX_PARTS; i++) {
        const Object* o = &s->objects[i];
        if (i == ty->object || o->type != OBJ_MESH || o->mesh < 0) continue;
        bool skinned = r->arm && object_deform_armature(s, o) == ty->object && s->meshes[o->mesh].vgroup_count > 0;
        if (!skinned && o->parent != ty->object) continue;
        int k = r->part_count++;
        r->parts[k] = i;
        r->bone[k] = -1;
        r->kind[k] = skinned ? 1 : 0;
        if (!skinned && r->arm && o->parent_type == PARENT_BONE) {
            r->bone[k] = armature_find_bone(r->arm, o->parent_bone);
            if (r->bone[k] >= 0) {
                r->kind[k] = 2;
                if (!mat4_inverse(scene_parent_world(s, o), &r->pw_now_inv[k])) r->pw_now_inv[k] = mat4_identity();
            }
        }
    }
    return r->part_count > 0;
}

// The pose channels of the bones from an action at frame t, over the rest pose (an AnimGraph clip's sample).
static void pose_from_action(Armature* a, const Action* act, float t) {
    for (int b = 0; b < a->bone_count; b++) {
        a->bones[b].loc = v3(0, 0, 0);
        quat_identity(a->bones[b].quat);
        a->bones[b].scale = v3(1, 1, 1);
    }
    if (!act) return;
    for (int c = 0; c < act->curve_count; c++) {
        const FCurve* cu = &act->curves[c];
        if (!cu->bone[0] || cu->mute || cu->count == 0 || cu->channel >= CH_PROP) continue;
        int b = armature_find_bone(a, cu->bone);
        if (b < 0) continue;
        float v = fcurve_eval(cu, t);
        Bone* bone = &a->bones[b];
        switch (cu->channel) {
        case CH_LOC_X: bone->loc.x = v; break;
        case CH_LOC_Y: bone->loc.y = v; break;
        case CH_LOC_Z: bone->loc.z = v; break;
        case CH_ROT_X: bone->quat[1] = v; break;
        case CH_ROT_Y: bone->quat[2] = v; break;
        case CH_ROT_Z: bone->quat[3] = v; break;
        case CH_ROT_W: bone->quat[0] = v; break;
        case CH_SCALE_X: bone->scale.x = v; break;
        case CH_SCALE_Y: bone->scale.y = v; break;
        case CH_SCALE_Z: bone->scale.z = v; break;
        default: break;
        }
    }
    for (int b = 0; b < a->bone_count; b++) quat_normalize(a->bones[b].quat);
}

// The root bone of an action: the parentless bone whose head moves farthest across the ground over the clip.
static int find_root(const Rig* r, Armature* tmp, const Action* act, float s0, float s1) {
    if (!r->arm || !act) return -1;
    int best = -1;
    float best_d = 0.01f; // 1 cm: less is noise (an in-place clip)
    for (int b = 0; b < tmp->bone_count; b++) {
        if (tmp->bones[b].parent >= 0) continue;
        bool keyed = false;
        for (int c = 0; c < act->curve_count && !keyed; c++)
            keyed = act->curves[c].channel <= CH_LOC_Z && strcmp(act->curves[c].bone, tmp->bones[b].name) == 0;
        if (!keyed) continue;
        vec3 p[2];
        for (int k = 0; k < 2; k++) {
            pose_from_action(tmp, act, k ? s1 : s0);
            armature_update(tmp);
            p[k] = mat4_mul_point(r->to_agent, mat4_mul_point(r->A, bone_pose_head(&tmp->bones[b])));
        }
        float d = hypotf(p[1].x - p[0].x, p[1].y - p[0].y);
        if (d > best_d) {
            best_d = d;
            best = b;
        }
    }
    return best;
}

// ======================================================================================================================
// Pose caches
// ======================================================================================================================

uint64_t crowd_type_key(const Scene* s, const CrowdTypeDesc* ty, const int* actions, int nact) {
    uint64_t h = 1469598103934665603ull;
    if (ty->object < 0 || ty->object >= s->object_count) return h;
    Rig r;
    if (!rig_setup(s, ty, &r)) return h;
    h = fnv(h, &ty->object, sizeof ty->object);
    h = fnv(h, &ty->forward, sizeof ty->forward);
    h = fnv(h, &ty->up, sizeof ty->up);
    float fps = crowd_fps(s);
    h = fnv(h, &fps, sizeof fps);
    if (r.arm) {
        h = fnv(h, &r.arm->revision, sizeof r.arm->revision);
        h = fnv(h, &r.arm->bone_count, sizeof r.arm->bone_count);
        for (int b = 0; b < r.arm->bone_count; b++) h = fnv(h, &r.arm->bones[b].con_count, sizeof(int));
    }
    for (int k = 0; k < r.part_count; k++) {
        const Object* o = &s->objects[r.parts[k]];
        const Mesh* m = &s->meshes[o->mesh];
        h = fnv(h, &r.parts[k], sizeof r.parts[k]);
        h = fnv(h, &m->revision, sizeof m->revision);
        h = fnv(h, &m->weight_revision, sizeof m->weight_revision);
        h = fnv(h, &o->slot_count, sizeof o->slot_count);
        // where it sits on the character (a part on a bone: on its bone, whatever the pose shown now)
        mat4 rel = r.kind[k] == 2 ? mat4_mul(r.pw_now_inv[k], object_matrix(o)) : mat4_mul(r.to_agent, object_matrix(o));
        for (int i = 0; i < 16; i++) {
            int32_t q = (int32_t)lroundf(rel.m[i] * 1e4f);
            h = fnv(h, &q, sizeof q);
        }
        for (int sl = 0; sl < (o->slot_count > 1 ? o->slot_count : 1) && sl < CROWD_MAX_SLOTS; sl++) {
            int mat = object_material(o, sl);
            h = fnv(h, &mat, sizeof mat);
            if (mat >= 0 && mat < s->material_count) {
                float c[3];
                material_viewport_color(&s->materials[mat], c);
                h = fnv(h, c, sizeof c);
            } else {
                h = fnv(h, o->color, sizeof o->color);
            }
        }
    }
    for (int i = 0; i < nact; i++) {
        const Action* a = scene_action_c(s, actions[i]);
        h = fnv(h, &actions[i], sizeof actions[i]);
        if (a) h = fnv(h, &a->revision, sizeof a->revision);
    }
    return h;
}

void crowd_type_free(CrowdTypeCache* c) {
    for (int k = 0; k < c->part_count; k++) {
        free(c->parts[k].indices);
        free(c->parts[k].vat);
        free(c->parts[k].leg_seg);
        free(c->parts[k].leg_w);
        for (int l = 0; l < CROWD_LODS; l++) free(c->parts[k].lod_indices[l]);
    }
    for (int i = 0; i < c->clip_count; i++) free(c->clips[i].root);
    free(c->joints);
    crowd_impostor_free(c->imp);
    uint32_t rev = c->revision;
    memset(c, 0, sizeof *c);
    c->revision = rev;
}

// Corner normals of a mesh at positions co (per vertex): the face normals, summed over each smooth fan.
static void corner_normals(const Mesh* m, const vec3* co, vec3* fn, float* out, size_t stride) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t fs = m->face_start[f], n = m->face_size[f];
        vec3 nn = v3(0, 0, 0);
        for (uint32_t i = 0; i < n; i++) { // Newell
            vec3 a = co[m->loops[fs + i]], b = co[m->loops[fs + (i + 1) % n]];
            nn.x += (a.y - b.y) * (a.z + b.z);
            nn.y += (a.z - b.z) * (a.x + b.x);
            nn.z += (a.x - b.x) * (a.y + b.y);
        }
        fn[f] = nn; // area weighted
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t fs = m->face_start[f], n = m->face_size[f];
        vec3 flat = v3_norm(fn[f]);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t l = fs + i;
            vec3 nn = flat;
            uint32_t fan = m->corner_fan && m->corner_face ? m->corner_fan[l] : UINT32_MAX;
            if (fan != UINT32_MAX && fan < m->fan_count) {
                vec3 sum = v3(0, 0, 0);
                for (uint32_t k = m->fan_start[fan]; k < m->fan_start[fan + 1]; k++) sum = v3_add(sum, fn[m->corner_face[m->fan_corners[k]]]);
                if (v3_dot(sum, sum) > 1e-20f) nn = v3_norm(sum);
            }
            float* o = out + (size_t)l * stride;
            o[3] = nn.x, o[4] = nn.y, o[5] = nn.z;
        }
    }
}

// One sample of every part: the rig posed by tmp (NULL: at rest / a prop), into the cache's sample `smp`, the root's
// horizontal offset `root_off` taken out (in place).
static void sample_parts(const Rig* r, const Armature* tmp, CrowdTypeCache* c, int smp, vec3 root_off, vec3** scratch,
                         uint32_t* scratch_cap, vec3** fn, uint32_t* fn_cap) {
    const Scene* s = r->s;
    for (int k = 0; k < c->part_count; k++) {
        CrowdPart* p = &c->parts[k];
        const Object* o = &s->objects[p->object];
        Mesh* m = &((Scene*)s)->meshes[o->mesh];
        if (m->vert_count > *scratch_cap) {
            vec3* ns = realloc(*scratch, sizeof *ns * m->vert_count);
            if (!ns) continue;
            *scratch = ns;
            *scratch_cap = m->vert_count;
        }
        if (m->face_count > *fn_cap) {
            vec3* nf = realloc(*fn, sizeof *nf * m->face_count);
            if (!nf) continue;
            *fn = nf;
            *fn_cap = m->face_count;
        }
        vec3* co = *scratch;
        mat4 W = object_matrix(o);
        int kind = 0, bone = -1;
        for (int q = 0; q < r->part_count; q++)
            if (r->parts[q] == p->object) kind = r->kind[q], bone = r->bone[q];
        mat4 world = W;
        if (tmp && kind == 1) {
            mat4 inv;
            if (!mat4_inverse(W, &inv)) inv = mat4_identity();
            armature_deform(tmp, mat4_mul(inv, r->A), m, co);
        } else {
            memcpy(co, m->co, sizeof *co * m->vert_count);
            if (tmp && kind == 2 && bone >= 0) {
                int q = 0;
                while (q < r->part_count && r->parts[q] != p->object) q++;
                const Bone* b = &tmp->bones[bone];
                mat4 pw = mat4_mul(r->A, mat4_mul(b->pose, mat4_translate(v3(0, b->length, 0))));
                world = mat4_mul(pw, mat4_mul(r->pw_now_inv[q], W));
            }
        }
        mat4 to = mat4_mul(r->to_agent, world);
        to.m[12] -= root_off.x;
        to.m[13] -= root_off.y;
        for (uint32_t v = 0; v < m->vert_count; v++) co[v] = mat4_mul_point(to, co[v]);
        float* dst = p->vat + (size_t)smp * p->corners * 6;
        for (uint32_t l = 0; l < m->loop_count; l++) {
            vec3 q = co[m->loops[l]];
            dst[l * 6 + 0] = q.x, dst[l * 6 + 1] = q.y, dst[l * 6 + 2] = q.z;
            c->bmin = v3_min(c->bmin, q);
            c->bmax = v3_max(c->bmax, q);
        }
        corner_normals(m, co, *fn, dst, 6);
    }
}

// --- Legs (foot IK) ---

static vec3 agent_point(const Rig* r, vec3 arm_space) { return mat4_mul_point(r->to_agent, mat4_mul_point(r->A, arm_space)); }

static bool name_has_any(const char* name, const char* const* words) {
    char low[TL_BONE_NAME_LEN];
    size_t n = 0;
    for (; name[n] && n + 1 < sizeof low; n++) low[n] = (char)tolower((unsigned char)name[n]);
    low[n] = 0;
    for (int i = 0; words[i]; i++)
        if (strstr(low, words[i])) return true;
    return false;
}

// The thigh, shin and foot of each leg: chains of three bones ending low (the lowest ankle on each side of the agent's
// forward axis), the bones named like feet first.
static void find_legs(const Rig* r, CrowdTypeCache* c) {
    static const char* const FOOT[] = { "foot", "pé", "pe_", "pe.", "pie", "ankle", "tornozelo", NULL };
    const Armature* a = r->arm;
    c->legs = false;
    if (!a || a->bone_count < 3) return;
    float top = -1e30f, bottom = 1e30f;
    for (int b = 0; b < a->bone_count; b++) {
        vec3 h = agent_point(r, a->bones[b].head), t = agent_point(r, a->bones[b].tail);
        top = fmaxf(top, fmaxf(h.z, t.z));
        bottom = fminf(bottom, fminf(h.z, t.z));
    }
    float H = top - bottom;
    if (H < 1e-3f) return;
    float best[2] = { 1e30f, 1e30f };
    for (int b = 0; b < a->bone_count; b++) {
        int p = a->bones[b].parent, g = p >= 0 ? a->bones[p].parent : -1;
        if (g < 0) continue;
        vec3 ankle = agent_point(r, a->bones[b].head), knee = agent_point(r, a->bones[p].head), hip = agent_point(r, a->bones[g].head);
        if (ankle.z - bottom > 0.3f * H || !(hip.z > knee.z && knee.z > ankle.z)) continue;
        if (hip.z - ankle.z < 0.25f * H) continue; // too short for a leg
        if (v3_len(v3_sub(agent_point(r, a->bones[p].tail), ankle)) > 0.06f * H) continue; // not a chain
        float score = ankle.z + (name_has_any(a->bones[b].name, FOOT) ? -0.5f * H : 0.0f);
        int side = ankle.y >= 0.0f ? 0 : 1; // +Y: the agent's left
        if (score < best[side]) {
            best[side] = score;
            c->leg_bone[side][0] = g, c->leg_bone[side][1] = p, c->leg_bone[side][2] = b;
        }
    }
    c->legs = best[0] < 1e29f && best[1] < 1e29f && c->leg_bone[0][2] != c->leg_bone[1][2];
}

// The leg segment a bone moves with (its leg bone, or the foot for the toes under it), CROWD_SEG_BODY else.
static int bone_segment(const Armature* a, const CrowdTypeCache* c, int bone) {
    for (int b = bone, depth = 0; b >= 0 && depth < 64; b = a->bones[b].parent, depth++)
        for (int leg = 0; leg < 2; leg++)
            for (int k = 2; k >= 0; k--)
                if (c->leg_bone[leg][k] == b) return 1 + leg * 3 + k;
    return CROWD_SEG_BODY;
}

// Per corner of a part, its two strongest leg segments and their shares of the weights.
static void part_leg_weights(const Rig* r, CrowdTypeCache* c, CrowdPart* p, int kind, int bone) {
    const Scene* s = r->s;
    const Mesh* m = &s->meshes[s->objects[p->object].mesh];
    if (!c->legs || (kind != 1 && kind != 2)) return;
    uint8_t* seg = calloc((size_t)p->corners * 2, 1);
    uint8_t* w = calloc((size_t)p->corners * 2, 1);
    float* vw = malloc(sizeof(float) * CROWD_SEGS * (m->vert_count ? m->vert_count : 1));
    int* gseg = malloc(sizeof(int) * (size_t)(m->vgroup_count + 1));
    if (!seg || !w || !vw || !gseg) {
        free(seg), free(w), free(vw), free(gseg);
        return;
    }
    memset(vw, 0, sizeof(float) * CROWD_SEGS * m->vert_count);
    if (kind == 2) { // on a bone: all of it moves with the bone's segment
        int sg = bone >= 0 ? bone_segment(r->arm, c, bone) : CROWD_SEG_BODY;
        for (uint32_t v = 0; v < m->vert_count; v++) vw[v * CROWD_SEGS + sg] = 1.0f;
    } else {
        for (int g = 0; g < m->vgroup_count; g++) {
            int b = armature_find_bone(r->arm, m->vgroups[g].name);
            gseg[g] = b >= 0 && r->arm->bones[b].deform ? bone_segment(r->arm, c, b) : -1;
        }
        for (int g = 0; g < m->vgroup_count; g++) {
            if (gseg[g] < 0 || !m->vgroups[g].w) continue;
            for (uint32_t v = 0; v < m->vert_count; v++) vw[v * CROWD_SEGS + gseg[g]] += fmaxf(m->vgroups[g].w[v], 0.0f);
        }
    }
    bool any = false;
    for (uint32_t l = 0; l < p->corners; l++) {
        const float* x = vw + (size_t)m->loops[l] * CROWD_SEGS;
        float total = 0.0f;
        for (int k = 0; k < CROWD_SEGS; k++) total += x[k];
        if (total <= 1e-6f) continue;
        int a = 0, b = 0;
        float wa = 0.0f, wb = 0.0f;
        for (int k = 1; k < CROWD_SEGS; k++) {
            if (x[k] > wa) b = a, wb = wa, a = k, wa = x[k];
            else if (x[k] > wb) b = k, wb = x[k];
        }
        if (wa <= 0.0f) continue;
        seg[l * 2] = (uint8_t)a, seg[l * 2 + 1] = (uint8_t)b;
        w[l * 2] = (uint8_t)lroundf(clampf(wa / total, 0.0f, 1.0f) * 255.0f);
        w[l * 2 + 1] = (uint8_t)lroundf(clampf(wb / total, 0.0f, 1.0f) * 255.0f);
        if (w[l * 2] + w[l * 2 + 1] > 255) w[l * 2 + 1] = (uint8_t)(255 - w[l * 2]);
        any = true;
    }
    free(vw), free(gseg);
    if (!any) {
        free(seg), free(w);
        return;
    }
    p->leg_seg = seg;
    p->leg_w = w;
    c->memory += (size_t)p->corners * 4;
}

static void sample_joints(const Rig* r, const Armature* tmp, CrowdTypeCache* c, int smp, vec3 root_off) {
    if (!c->legs || !c->joints) return;
    float* out = c->joints + (size_t)smp * 24;
    for (int leg = 0; leg < 2; leg++) {
        const Bone* bb[3] = { &tmp->bones[c->leg_bone[leg][0]], &tmp->bones[c->leg_bone[leg][1]], &tmp->bones[c->leg_bone[leg][2]] };
        vec3 pts[4] = { bone_pose_head(bb[0]), bone_pose_head(bb[1]), bone_pose_head(bb[2]), bone_pose_tail(bb[2]) };
        for (int k = 0; k < 4; k++) {
            vec3 q = agent_point(r, pts[k]);
            q.x -= root_off.x, q.y -= root_off.y;
            out[leg * 12 + k * 3 + 0] = q.x, out[leg * 12 + k * 3 + 1] = q.y, out[leg * 12 + k * 3 + 2] = q.z;
        }
    }
}

// --- LOD: the corners clustered on a grid at rest (per dominant vertex group: limbs never weld), the triangles over the
// clusters' first corners, the degenerate ones gone ---

static int dominant_group(const Mesh* m, uint32_t v) {
    int best = -1;
    float bw = 0.0f;
    for (int g = 0; g < m->vgroup_count; g++)
        if (m->vgroups[g].w && m->vgroups[g].w[v] > bw) bw = m->vgroups[g].w[v], best = g;
    return best;
}

static void part_lods(const Scene* s, CrowdTypeCache* c, CrowdPart* p) {
    const Mesh* m = &s->meshes[s->objects[p->object].mesh];
    float diag = v3_len(v3_sub(c->bmax, c->bmin));
    if (diag < 1e-4f || p->corners < 64) return;
    uint32_t cap = 1;
    while (cap < p->corners * 2) cap *= 2;
    uint64_t* keys = malloc(sizeof *keys * cap);
    uint32_t* rep_of_slot = malloc(sizeof *rep_of_slot * cap);
    uint32_t* rep = malloc(sizeof *rep * p->corners);
    int* dom = malloc(sizeof *dom * (m->vert_count ? m->vert_count : 1));
    if (!keys || !rep_of_slot || !rep || !dom) {
        free(keys), free(rep_of_slot), free(rep), free(dom);
        return;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) dom[v] = dominant_group(m, v);
    static const float DIV[CROWD_LODS] = { 45.0f, 18.0f };
    for (int lv = 0; lv < CROWD_LODS; lv++) {
        float cell = diag / DIV[lv];
        memset(keys, 0xff, sizeof *keys * cap);
        for (uint32_t l = 0; l < p->corners; l++) {
            const float* q = p->vat + (size_t)l * 6; // sample 0: at rest
            int64_t ix = (int64_t)floorf(q[0] / cell), iy = (int64_t)floorf(q[1] / cell), iz = (int64_t)floorf(q[2] / cell);
            uint64_t k = ((uint64_t)(ix & 0xFFFF)) | ((uint64_t)(iy & 0xFFFF) << 16) | ((uint64_t)(iz & 0xFFFF) << 32) |
                         ((uint64_t)((dom[m->loops[l]] + 1) & 0xFFFF) << 48);
            uint32_t h = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 40) & (cap - 1);
            while (keys[h] != UINT64_MAX && keys[h] != k) h = (h + 1) & (cap - 1);
            if (keys[h] == UINT64_MAX) keys[h] = k, rep_of_slot[h] = l;
            rep[l] = rep_of_slot[h];
        }
        uint32_t* out = malloc(sizeof *out * (p->index_count ? p->index_count : 1));
        if (!out) break;
        uint32_t at = 0;
        for (int sl = 0; sl < p->slots; sl++) {
            p->lod_slot_first[lv][sl] = at;
            for (uint32_t i = p->slot_first[sl]; i + 2 < p->slot_first[sl] + p->slot_count[sl]; i += 3) {
                uint32_t a = rep[p->indices[i]], b = rep[p->indices[i + 1]], d = rep[p->indices[i + 2]];
                if (a == b || b == d || a == d) continue;
                out[at++] = a, out[at++] = b, out[at++] = d;
            }
            p->lod_slot_count[lv][sl] = at - p->lod_slot_first[lv][sl];
        }
        p->lod_indices[lv] = out;
        p->lod_count[lv] = at;
        c->memory += sizeof *out * at;
    }
    free(keys), free(rep_of_slot), free(rep), free(dom);
}

bool crowd_type_build(const Scene* s, const CrowdTypeDesc* ty, const int* actions, int nact, CrowdTypeCache* c) {
    double t0 = tl_time_seconds();
    crowd_type_free(c);
    Rig r;
    if (!rig_setup(s, ty, &r)) return false;
    float fps = crowd_fps(s);
    // the clips (only for a character)
    Armature tmp;
    memset(&tmp, 0, sizeof tmp);
    bool have_tmp = r.arm && armature_copy(&tmp, r.arm);
    int samples = 1;
    for (int i = 0; have_tmp && i < nact && c->clip_count < CROWD_MAX_CLIPS; i++) {
        const Action* a = scene_action_c(s, actions[i]);
        if (!a) continue;
        CrowdClip* cl = &c->clips[c->clip_count++];
        memset(cl, 0, sizeof *cl);
        cl->action = actions[i];
        action_clip_range(a, &cl->start, &cl->end);
        if (cl->end < cl->start + 1e-3f) cl->end = cl->start + 1.0f; // a pose: one frame
        cl->cyclic = true; // crowd clips loop (a clip node's Loop decides how it plays)
        cl->count = (int)ceilf(cl->end - cl->start - 1e-3f) + 1;
        if (cl->count < 2) cl->count = 2;
        cl->first = samples;
        samples += cl->count;
    }
    c->samples = samples;
    find_legs(&r, c); // the legs of the foot IK (a character), their joints at every sample
    if (c->legs && have_tmp && (c->joints = malloc(sizeof(float) * 24 * (size_t)samples))) c->memory += sizeof(float) * 24 * (size_t)samples;
    else c->legs = false;
    // the parts and their tables
    for (int k = 0; k < r.part_count; k++) {
        const Object* o = &s->objects[r.parts[k]];
        const Mesh* m = &s->meshes[o->mesh];
        if (!m->vert_count || m->rvert_count != m->loop_count || !m->rindex_count) continue;
        CrowdPart* p = &c->parts[c->part_count];
        memset(p, 0, sizeof *p);
        p->object = r.parts[k];
        p->corners = m->loop_count;
        p->index_count = m->rindex_count;
        p->indices = malloc(sizeof *p->indices * p->index_count);
        p->vat = malloc(sizeof(float) * 6 * (size_t)p->corners * (size_t)samples);
        if (!p->indices || !p->vat) {
            free(p->indices);
            free(p->vat);
            continue;
        }
        // the triangles grouped by material slot (a slot past the last group joins it)
        uint32_t ntri = p->index_count / 3, at = 0;
        int nslots = o->slot_count > 1 ? o->slot_count : 1;
        if (nslots > CROWD_MAX_SLOTS) nslots = CROWD_MAX_SLOTS;
        for (int sl = 0; sl < nslots; sl++) {
            p->slot_first[sl] = at;
            for (uint32_t tr = 0; tr < ntri; tr++) {
                uint32_t f = m->tri_face && tr < m->tri_count ? m->tri_face[tr] : 0;
                int fs = m->face_mat && f < m->face_count ? m->face_mat[f] : 0;
                if (fs >= nslots) fs = nslots - 1;
                if (fs != sl) continue;
                memcpy(p->indices + at, m->rindices + tr * 3, sizeof(uint32_t) * 3);
                at += 3;
            }
            p->slot_count[sl] = at - p->slot_first[sl];
            int mat = object_material(o, sl);
            if (mat >= 0 && mat < s->material_count) material_viewport_color(&s->materials[mat], p->slot_color[sl]);
            else memcpy(p->slot_color[sl], o->color, sizeof p->slot_color[sl]);
            p->slot_mat[sl] = mat >= 0 && mat < s->material_count ? mat : -1;
        }
        p->slots = nslots;
        p->index_count = at;
        memcpy(p->color, p->slot_color[0], sizeof p->color);
        c->memory += sizeof(float) * 6 * (size_t)p->corners * (size_t)samples + sizeof *p->indices * p->index_count;
        part_leg_weights(&r, c, p, r.kind[k], r.bone[k]);
        c->part_count++;
    }
    if (!c->part_count) {
        if (have_tmp) armature_free(&tmp);
        crowd_type_free(c);
        return false;
    }
    c->bmin = v3(1e30f, 1e30f, 1e30f);
    c->bmax = v3(-1e30f, -1e30f, -1e30f);
    vec3* scratch = NULL;
    vec3* fn = NULL;
    uint32_t scap = 0, fcap = 0;
    // sample 0: the rest pose (the character as it stands without animation; a prop as it is)
    if (have_tmp) {
        pose_from_action(&tmp, NULL, 0.0f);
        armature_update(&tmp);
    }
    sample_parts(&r, have_tmp ? &tmp : NULL, c, 0, v3(0, 0, 0), &scratch, &scap, &fn, &fcap);
    if (have_tmp) sample_joints(&r, &tmp, c, 0, v3(0, 0, 0));
    for (int i = 0; i < c->clip_count; i++) {
        CrowdClip* cl = &c->clips[i];
        const Action* a = scene_action_c(s, cl->action);
        int root = find_root(&r, &tmp, a, cl->start, cl->end);
        if (root >= 0 && (cl->root = malloc(sizeof *cl->root * (size_t)cl->count))) cl->root_motion = true;
        for (int k = 0; k < cl->count; k++) {
            float t = cl->start + (cl->end - cl->start) * (float)k / (float)(cl->count - 1);
            pose_from_action(&tmp, a, t);
            armature_update(&tmp);
            vec3 off = v3(0, 0, 0);
            if (cl->root_motion) {
                vec3 h = mat4_mul_point(r.to_agent, mat4_mul_point(r.A, bone_pose_head(&tmp.bones[root])));
                vec3 h0 = mat4_mul_point(r.to_agent, mat4_mul_point(r.A, tmp.bones[root].head)); // at rest
                off = v3(h.x - h0.x, h.y - h0.y, 0.0f);
                cl->root[k] = off;
            }
            sample_parts(&r, &tmp, c, cl->first + k, off, &scratch, &scap, &fn, &fcap);
            sample_joints(&r, &tmp, c, cl->first + k, off);
        }
        if (cl->root_motion) {
            float secs = (cl->end - cl->start) / fps;
            cl->speed = secs > 1e-6f ? (cl->root[cl->count - 1].x - cl->root[0].x) / secs : 0.0f;
            c->memory += sizeof *cl->root * (size_t)cl->count;
        }
    }
    free(scratch);
    free(fn);
    if (have_tmp) armature_free(&tmp);
    float rr = 0.0f;
    vec3 corners[2] = { c->bmin, c->bmax };
    for (int k = 0; k < 8; k++) {
        vec3 p = v3(corners[k & 1].x, corners[(k >> 1) & 1].y, corners[(k >> 2) & 1].z);
        rr = fmaxf(rr, v3_len(p));
    }
    c->radius = rr;
    for (int k = 0; k < c->part_count; k++) part_lods(s, c, &c->parts[k]);
    if (c->legs) c->ankle_rest[0] = c->joints[2 * 3 + 2], c->ankle_rest[1] = c->joints[12 + 2 * 3 + 2];
    crowd_type_tints(s, c);
    c->valid = true;
    c->revision++;
    c->key = crowd_type_key(s, ty, actions, nact);
    c->build_ms = (tl_time_seconds() - t0) * 1e3;
    return true;
}

int crowd_type_clip(const CrowdTypeCache* c, int action) {
    for (int i = 0; c && i < c->clip_count; i++)
        if (c->clips[i].action == action) return i;
    return -1;
}

void crowd_clip_sample(const CrowdTypeCache* c, int clip, float time, int* s0, int* s1, float* t) {
    if (!c || clip < 0 || clip >= c->clip_count) {
        *s0 = *s1 = 0;
        *t = 0.0f;
        return;
    }
    const CrowdClip* cl = &c->clips[clip];
    float len = cl->end - cl->start;
    float u = len > 1e-6f ? (time - cl->start) / len : 0.0f;
    u -= floorf(u);
    float x = u * (float)(cl->count - 1);
    int i = (int)floorf(x);
    if (i < 0) i = 0;
    if (i > cl->count - 2) i = cl->count - 2;
    *s0 = cl->first + i;
    *s1 = cl->first + i + 1;
    *t = clampf(x - (float)i, 0.0f, 1.0f);
}

vec3 crowd_clip_root(const CrowdTypeCache* c, int clip, float time) {
    if (!c || clip < 0 || clip >= c->clip_count || !c->clips[clip].root_motion) return v3(0, 0, 0);
    const CrowdClip* cl = &c->clips[clip];
    float len = cl->end - cl->start;
    float u = len > 1e-6f ? (time - cl->start) / len : 0.0f;
    float cyc = floorf(u);
    u -= cyc;
    float x = u * (float)(cl->count - 1);
    int i = (int)floorf(x);
    if (i < 0) i = 0;
    if (i > cl->count - 2) i = cl->count - 2;
    float t = clampf(x - (float)i, 0.0f, 1.0f);
    vec3 a = cl->root[i], b = cl->root[i + 1];
    vec3 p = v3_add(a, v3_scale(v3_sub(b, a), t));
    vec3 per = v3_sub(cl->root[cl->count - 1], cl->root[0]); // one whole cycle: the unwrapped offset
    return v3_add(p, v3_scale(per, cyc));
}

void crowd_part_pose(const CrowdTypeCache* c, int part, const CrowdPose* pose, float* pos, float* nrm) {
    const CrowdPart* p = &c->parts[part];
    size_t n = p->corners;
    memset(pos, 0, sizeof(float) * 3 * n);
    memset(nrm, 0, sizeof(float) * 3 * n);
    int cnt = pose && pose->n > 0 ? pose->n : 0;
    if (!cnt) { // the rest pose
        for (size_t v = 0; v < n; v++) {
            memcpy(pos + v * 3, p->vat + v * 6, sizeof(float) * 3);
            memcpy(nrm + v * 3, p->vat + v * 6 + 3, sizeof(float) * 3);
        }
        return;
    }
    for (int k = 0; k < cnt; k++) {
        int s0 = 0, s1 = 0;
        float t = 0.0f;
        if (pose->clip[k] >= 0) crowd_clip_sample(c, pose->clip[k], pose->time[k], &s0, &s1, &t);
        float w0 = pose->w[k] * (1.0f - t), w1 = pose->w[k] * t;
        const float* a = p->vat + (size_t)s0 * n * 6;
        const float* b = p->vat + (size_t)s1 * n * 6;
        for (size_t v = 0; v < n; v++)
            for (int j = 0; j < 3; j++) {
                pos[v * 3 + j] += a[v * 6 + j] * w0 + b[v * 6 + j] * w1;
                nrm[v * 3 + j] += a[v * 6 + 3 + j] * w0 + b[v * 6 + 3 + j] * w1;
            }
    }
    for (size_t v = 0; v < n; v++) {
        float* q = nrm + v * 3;
        float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
        if (l > 1e-12f) q[0] /= l, q[1] /= l, q[2] /= l;
    }
}

// ======================================================================================================================
// Crowd anim graphs
// ======================================================================================================================

struct CrowdGraphPlan {
    int graph;
    uint64_t ghash, cache_key;
    uint32_t cache_rev;
    AnimGraph g;          // a copy: the graph as it was when planned
    float fps;
    int root;             // the node feeding the Output, -1
    int8_t clock[AG_MAX_NODES];
    int8_t sm[AG_MAX_NODES];
    int16_t node_clip[AG_MAX_NODES];
    int16_t sample_clip[AG_MAX_NODES][AG_MAX_SAMPLES];
    bool locomotion[AG_MAX_NODES]; // clips that move (root motion) or blend spaces: their playback follows the speed
    int p_speed, p_moving, p_turn, p_random;
    int bs_speed;         // the blend space driven by speed, -1
    int clip_speed;       // else a clip node with root motion, -1
};

static uint64_t graph_hash(const AnimGraph* g) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, g->nodes, sizeof g->nodes[0] * (size_t)g->node_count);
    h = fnv(h, g->links, sizeof g->links[0] * (size_t)g->link_count);
    h = fnv(h, g->params, sizeof g->params[0] * (size_t)g->param_count);
    for (int i = 0; i < AG_MAX_SM; i++)
        if (g->sms[i].used) {
            h = fnv(h, g->sms[i].states, sizeof g->sms[i].states[0] * (size_t)g->sms[i].state_count);
            h = fnv(h, g->sms[i].trans, sizeof g->sms[i].trans[0] * (size_t)g->sms[i].trans_count);
            h = fnv(h, &g->sms[i].entry, sizeof g->sms[i].entry);
        }
    return h;
}

static int ag_link(const AnimGraph* g, int to, int sock) {
    for (int i = 0; i < g->link_count; i++)
        if (g->links[i].to == to && g->links[i].to_sock == sock) return g->links[i].from;
    return -1;
}

int crowd_graph_actions(const Scene* s, int graph, int* out, int cap) {
    const AnimGraph* g = graph >= 0 && graph < s->graph_cap && s->graphs[graph].used ? &s->graphs[graph] : NULL;
    int n = 0;
    for (int i = 0; g && i < g->node_count; i++) {
        const AgNode* nd = &g->nodes[i];
        int list[AG_MAX_SAMPLES + 1], k = 0;
        if (nd->type == AGN_CLIP || nd->type == AGN_CLIP_TIME) list[k++] = nd->action;
        if (nd->type == AGN_BLEND_SPACE_1D || nd->type == AGN_BLEND_SPACE_2D || nd->type == AGN_RANDOM)
            for (int j = 0; j < nd->sample_count; j++) list[k++] = nd->sample_action[j];
        for (int j = 0; j < k; j++) {
            if (!scene_action_c(s, list[j])) continue;
            bool seen = false;
            for (int q = 0; q < n && !seen; q++) seen = out[q] == list[j];
            if (!seen && n < cap) out[n++] = list[j];
        }
    }
    return n;
}

bool crowd_graph_plan_valid(const CrowdGraphPlan* p, const Scene* s, int graph, const CrowdTypeCache* cache) {
    if (!p || p->graph != graph || !cache || p->cache_rev != cache->revision || p->cache_key != cache->key) return false;
    const AnimGraph* g = graph >= 0 && graph < s->graph_cap && s->graphs[graph].used ? &s->graphs[graph] : NULL;
    return g && graph_hash(g) == p->ghash && p->fps == crowd_fps(s);
}

static int clip_speed_param(const CrowdGraphPlan* p, int node) { // the BS's X is the speed parameter
    int src = ag_link(&p->g, node, 0);
    return src >= 0 && p->g.nodes[src].type == AGN_PARAM && p->g.nodes[src].ival[0] == p->p_speed && p->p_speed >= 0;
}

CrowdGraphPlan* crowd_graph_plan(const Scene* s, int graph, const CrowdTypeCache* cache) {
    const AnimGraph* g = graph >= 0 && graph < s->graph_cap && s->graphs[graph].used ? &s->graphs[graph] : NULL;
    if (!g || !cache) return NULL;
    CrowdGraphPlan* p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->graph = graph;
    p->g = *g;
    p->ghash = graph_hash(g);
    p->cache_key = cache->key;
    p->cache_rev = cache->revision;
    p->fps = crowd_fps(s);
    int out = animgraph_output_node(g);
    p->root = out >= 0 ? ag_link(g, out, 0) : -1;
    p->p_speed = animgraph_find_param(g, CROWD_PARAM_SPEED);
    p->p_moving = animgraph_find_param(g, CROWD_PARAM_MOVING);
    p->p_turn = animgraph_find_param(g, CROWD_PARAM_TURN);
    p->p_random = animgraph_find_param(g, CROWD_PARAM_RANDOM);
    p->bs_speed = p->clip_speed = -1;
    int clocks = 0, sms = 0;
    for (int i = 0; i < g->node_count; i++) {
        const AgNode* nd = &g->nodes[i];
        p->clock[i] = p->sm[i] = -1;
        p->node_clip[i] = (int16_t)crowd_type_clip(cache, nd->action);
        for (int j = 0; j < AG_MAX_SAMPLES; j++)
            p->sample_clip[i][j] = (int16_t)(j < nd->sample_count ? crowd_type_clip(cache, nd->sample_action[j]) : -1);
        bool stateful = nd->type == AGN_CLIP || nd->type == AGN_BLEND_SPACE_1D || nd->type == AGN_BLEND_SPACE_2D ||
                        nd->type == AGN_RANDOM || nd->type == AGN_STATE_MACHINE || nd->type == AGN_BLEND_BOOL;
        if (stateful && clocks < CROWD_AG_CLOCKS) p->clock[i] = (int8_t)clocks++;
        if (nd->type == AGN_STATE_MACHINE && sms < CROWD_AG_SM && nd->ival[0] >= 0 && nd->ival[0] < AG_MAX_SM)
            p->sm[i] = (int8_t)sms++;
        if (nd->type == AGN_CLIP)
            p->locomotion[i] = p->node_clip[i] >= 0 && cache->clips[p->node_clip[i]].root_motion &&
                               fabsf(cache->clips[p->node_clip[i]].speed) > 0.05f;
        if (nd->type == AGN_BLEND_SPACE_1D || nd->type == AGN_BLEND_SPACE_2D) p->locomotion[i] = true;
    }
    for (int i = 0; i < g->node_count; i++) {
        const AgNode* nd = &g->nodes[i];
        if (nd->type == AGN_BLEND_SPACE_1D && p->bs_speed < 0 && clip_speed_param(p, i)) p->bs_speed = i;
        if (nd->type == AGN_CLIP && p->clip_speed < 0 && p->locomotion[i]) p->clip_speed = i;
    }
    return p;
}

void crowd_graph_plan_free(CrowdGraphPlan* p) { free(p); }

static float bs_weights(const AgNode* nd, float x, float y, bool two_d, float* w) {
    int n = nd->sample_count;
    for (int i = 0; i < n; i++) w[i] = 0.0f;
    if (n == 0) return 0.0f;
    if (!two_d) {
        int lo = -1, hi = -1;
        for (int i = 0; i < n; i++) {
            float px = nd->sample_pos[i][0];
            if (px <= x && (lo < 0 || px > nd->sample_pos[lo][0])) lo = i;
            if (px >= x && (hi < 0 || px < nd->sample_pos[hi][0])) hi = i;
        }
        if (lo < 0) lo = hi;
        if (hi < 0) hi = lo;
        float a = nd->sample_pos[lo][0], b = nd->sample_pos[hi][0];
        if (lo == hi || b - a < 1e-6f) {
            w[lo] = 1.0f;
        } else {
            float t = (x - a) / (b - a);
            w[lo] += 1.0f - t;
            w[hi] += t;
        }
        return 1.0f;
    }
    float total = 0.0f;
    for (int i = 0; i < n; i++) { // gradient band interpolation, as the AnimGraph
        float pix = nd->sample_pos[i][0], piy = nd->sample_pos[i][1], wi = 1.0f;
        for (int j = 0; j < n && wi > 0.0f; j++) {
            if (j == i) continue;
            float dx = nd->sample_pos[j][0] - pix, dy = nd->sample_pos[j][1] - piy, len2 = dx * dx + dy * dy;
            if (len2 < 1e-12f) continue;
            wi = fminf(wi, clampf(1.0f - ((x - pix) * dx + (y - piy) * dy) / len2, 0.0f, 1.0f));
        }
        w[i] = wi;
        total += wi;
    }
    if (total < 1e-6f) {
        int best = 0;
        float bd = INFINITY;
        for (int i = 0; i < n; i++) {
            float dx = nd->sample_pos[i][0] - x, dy = nd->sample_pos[i][1] - y, d = dx * dx + dy * dy;
            if (d < bd) bd = d, best = i;
        }
        w[best] = 1.0f;
        total = 1.0f;
    }
    for (int i = 0; i < n; i++) w[i] /= total;
    return 1.0f;
}

static float sample_speed(const CrowdGraphPlan* p, const CrowdTypeCache* c, int node, int j) {
    int ci = p->sample_clip[node][j];
    if (ci >= 0 && c->clips[ci].root_motion && fabsf(c->clips[ci].speed) > 0.05f) return fabsf(c->clips[ci].speed);
    return p->g.nodes[node].sample_pos[j][0];
}

float crowd_graph_natural_speed(const CrowdGraphPlan* p, const CrowdTypeCache* c, float speed) {
    if (!p || !c) return 0.0f;
    if (p->bs_speed >= 0) {
        const AgNode* nd = &p->g.nodes[p->bs_speed];
        float w[AG_MAX_SAMPLES];
        bs_weights(nd, speed, 0.0f, false, w);
        float v = 0.0f;
        for (int j = 0; j < nd->sample_count; j++) v += w[j] * sample_speed(p, c, p->bs_speed, j);
        return v;
    }
    if (p->clip_speed >= 0) return fabsf(c->clips[p->node_clip[p->clip_speed]].speed);
    return 0.0f;
}

// --- One update of an agent's graph ---

#define MAX_ACC 8
typedef struct Ctx {
    const CrowdGraphPlan* p;
    const CrowdTypeCache* c;
    CrowdAnimState* st;
    float params[AG_MAX_PARAMS];
    float rate;
    int n;
    int16_t clip[MAX_ACC];
    float time[MAX_ACC], w[MAX_ACC];
    vec3 root;
    int depth;
} Ctx;

static void add_sample(Ctx* x, int clip, float time, float w) {
    if (w < 1e-5f) return;
    for (int i = 0; i < x->n; i++)
        if (x->clip[i] == clip && (clip < 0 || fabsf(x->time[i] - time) < 1e-3f)) {
            x->w[i] += w;
            return;
        }
    if (x->n < MAX_ACC) {
        x->clip[x->n] = (int16_t)clip;
        x->time[x->n] = time;
        x->w[x->n] = w;
        x->n++;
        return;
    }
    int lo = 0; // full: the lightest gives way when this one weighs more
    for (int i = 1; i < x->n; i++)
        if (x->w[i] < x->w[lo]) lo = i;
    if (x->w[lo] < w) {
        x->clip[lo] = (int16_t)clip;
        x->time[lo] = time;
        x->w[lo] = w;
    }
}

static float math_op(int op, float a, float b) {
    switch (op) {
    case 0: return a + b;
    case 1: return a - b;
    case 2: return a * b;
    case 3: return fabsf(b) > 1e-12f ? a / b : 0.0f;
    case 4: return fminf(a, b);
    case 5: return fmaxf(a, b);
    case 6: return a >= 0.0f ? powf(a, b) : 0.0f;
    case 7: return fabsf(a);
    case 8: return sinf(a);
    case 9: return cosf(a);
    case 10: return clampf(a, 0.0f, 1.0f);
    case 11: return fabsf(b) > 1e-12f ? fmodf(a, b) : 0.0f;
    case 12: return roundf(a);
    default: return a;
    }
}

static bool compare(int op, float v, float ref) {
    switch (op) {
    case AGCMP_GREATER: return v > ref;
    case AGCMP_LESS: return v < ref;
    case AGCMP_EQUAL: return fabsf(v - ref) < 1e-4f;
    case AGCMP_NOT_EQUAL: return fabsf(v - ref) >= 1e-4f;
    case AGCMP_GREATER_EQ: return v >= ref;
    case AGCMP_LESS_EQ: return v <= ref;
    case AGCMP_TRUE: return v > 0.5f;
    case AGCMP_FALSE: return v <= 0.5f;
    default: return false;
    }
}

static float node_value(Ctx* x, int node);
static float input_value(Ctx* x, int node, int sock) {
    int src = ag_link(&x->p->g, node, sock);
    if (src >= 0 && x->depth < 64) {
        x->depth++;
        float v = node_value(x, src);
        x->depth--;
        return v;
    }
    return x->p->g.nodes[node].in[sock];
}

static float node_value(Ctx* x, int node) {
    const AgNode* nd = &x->p->g.nodes[node];
    switch (nd->type) {
    case AGN_PARAM: return nd->ival[0] >= 0 && nd->ival[0] < x->p->g.param_count ? x->params[nd->ival[0]] : 0.0f;
    case AGN_VALUE: return nd->fval[0];
    case AGN_MATH: return math_op(nd->ival[0], input_value(x, node, 0), input_value(x, node, 1));
    case AGN_MAP_RANGE: {
        float v = input_value(x, node, 0), a = input_value(x, node, 1), b = input_value(x, node, 2);
        float c = input_value(x, node, 3), d = input_value(x, node, 4);
        float t = fabsf(b - a) > 1e-12f ? (v - a) / (b - a) : 0.0f;
        if (nd->ival[0]) t = clampf(t, 0.0f, 1.0f);
        return c + (d - c) * t;
    }
    case AGN_COMPARE: return compare(nd->ival[0], input_value(x, node, 0), input_value(x, node, 1)) ? 1.0f : 0.0f;
    case AGN_LOGIC: {
        bool a = input_value(x, node, 0) > 0.5f, b = input_value(x, node, 1) > 0.5f;
        return (float)(nd->ival[0] == 0 ? (a && b) : nd->ival[0] == 1 ? (a || b) : nd->ival[0] == 2 ? !a : (a != b));
    }
    case AGN_TIME: return nd->ival[0] ? (float)(x->st->time * x->p->fps) : (float)x->st->time;
    case AGN_SMOOTH: return input_value(x, node, 0); // no state per agent: the value itself
    case AGN_OSCILLATOR: {
        float f = input_value(x, node, 0), amp = input_value(x, node, 1), ph = input_value(x, node, 2);
        float t = (float)x->st->time * f + ph;
        if (nd->ival[0] == 1) return amp * (4.0f * fabsf(t - floorf(t + 0.5f)) - 1.0f);
        if (nd->ival[0] == 2) return amp * (t - floorf(t) < 0.5f ? 1.0f : -1.0f);
        return amp * sinf(2.0f * TL_PI * t);
    }
    default: return 0.0f;
    }
}

// Whether the node starts over in this update (not evaluated in the previous one), and marks it evaluated.
static bool fresh(Ctx* x, int node) {
    int k = x->p->clock[node];
    if (k < 0) return false;
    uint32_t seen = x->st->seen_node[k];
    x->st->seen_node[k] = x->st->seen;
    return seen == 0 || (seen + 1 != x->st->seen && seen != x->st->seen);
}

static float clip_len(const CrowdTypeCache* c, int ci) { return ci >= 0 ? c->clips[ci].end - c->clips[ci].start : 0.0f; }

static float wrap(float t, float s0, float len) {
    if (len <= 1e-6f) return s0;
    float u = fmodf(t - s0, len);
    if (u < 0.0f) u += len;
    return s0 + u;
}

static void eval_pose(Ctx* x, int node, float dt, float weight);

static void input_pose(Ctx* x, int node, int sock, float dt, float weight) {
    int src = ag_link(&x->p->g, node, sock);
    if (src < 0 || x->depth >= 64) {
        add_sample(x, -1, 0.0f, weight);
        return;
    }
    x->depth++;
    eval_pose(x, src, dt, weight);
    x->depth--;
}

static void eval_clip(Ctx* x, int node, float dt, float weight) {
    const AgNode* nd = &x->p->g.nodes[node];
    int ci = x->p->node_clip[node], k = x->p->clock[node];
    bool fr = fresh(x, node);
    if (ci < 0) {
        add_sample(x, -1, 0.0f, weight);
        return;
    }
    const CrowdClip* cl = &x->c->clips[ci];
    float len = cl->end - cl->start;
    float t0 = k >= 0 ? x->st->clock[k] : cl->start;
    if (fr || k < 0) t0 = wrap(cl->start + nd->fval[1] + x->st->offset, cl->start, len);
    float rate = nd->fval[0] * input_value(x, node, 0) * (x->p->locomotion[node] ? x->rate : 1.0f);
    float t1 = t0 + (fr ? 0.0f : dt * x->p->fps * rate);
    bool loop = nd->ival[0] || cl->cyclic;
    if (cl->root_motion && weight > 0.0f) {
        float te = loop ? t1 : clampf(t1, cl->start, cl->end);
        x->root = v3_add(x->root, v3_scale(v3_sub(crowd_clip_root(x->c, ci, te), crowd_clip_root(x->c, ci, t0)), weight));
    }
    float t = loop ? wrap(t1, cl->start, len) : clampf(t1, cl->start, cl->end);
    if (k >= 0) x->st->clock[k] = t;
    add_sample(x, ci, t, weight);
}

static void eval_blend_space(Ctx* x, int node, float dt, float weight, bool two_d) {
    const AgNode* nd = &x->p->g.nodes[node];
    int k = x->p->clock[node];
    bool fr = fresh(x, node);
    float bx = input_value(x, node, 0), by = two_d ? input_value(x, node, 1) : 0.0f;
    float w[AG_MAX_SAMPLES];
    bs_weights(nd, bx, by, two_d, w);
    float dur = 0.0f;
    for (int i = 0; i < nd->sample_count; i++) dur += w[i] * clip_len(x->c, x->p->sample_clip[node][i]) / x->p->fps;
    float p0 = k >= 0 ? x->st->clock[k] : 0.0f;
    if (fr || k < 0) {
        int c0 = nd->sample_count > 0 ? x->p->sample_clip[node][0] : -1;
        float l0 = clip_len(x->c, c0);
        p0 = l0 > 1e-6f ? x->st->offset / l0 : 0.0f;
        p0 -= floorf(p0);
    }
    float p1 = p0 + (fr || dur <= 1e-6f ? 0.0f : dt * nd->fval[0] * x->rate / dur);
    bool loop = nd->ival[0] != 0;
    if (!loop) p1 = clampf(p1, 0.0f, 1.0f);
    for (int i = 0; i < nd->sample_count; i++) {
        int ci = x->p->sample_clip[node][i];
        if (w[i] < 1e-4f) continue;
        if (ci < 0) {
            add_sample(x, -1, 0.0f, weight * w[i]);
            continue;
        }
        const CrowdClip* cl = &x->c->clips[ci];
        float len = cl->end - cl->start;
        float t0 = cl->start + p0 * len, t1 = cl->start + p1 * len;
        if (cl->root_motion)
            x->root = v3_add(x->root, v3_scale(v3_sub(crowd_clip_root(x->c, ci, t1), crowd_clip_root(x->c, ci, t0)), weight * w[i]));
        add_sample(x, ci, wrap(t1, cl->start, len), weight * w[i]);
    }
    if (k >= 0) x->st->clock[k] = loop ? p1 - floorf(p1) : p1;
}

static void eval_random(Ctx* x, int node, float dt, float weight) {
    const AgNode* nd = &x->p->g.nodes[node];
    int k = x->p->clock[node];
    if (nd->sample_count == 0 || k < 0) {
        add_sample(x, -1, 0.0f, weight);
        return;
    }
    bool fr = fresh(x, node);
    CrowdAnimState* st = x->st;
    if (fr) {
        st->choice[k] = 0.0f; // the loops so far
        st->cur[k] = (int8_t)(crowd_hash((uint32_t)(st->random * 16777216.0f) + (uint32_t)node * 7919u) % (uint32_t)nd->sample_count);
        int ci = x->p->sample_clip[node][st->cur[k]];
        st->clock[k] = ci >= 0 ? x->c->clips[ci].start : 0.0f;
    } else {
        st->clock[k] += dt * x->p->fps * nd->fval[0];
    }
    int ci = x->p->sample_clip[node][st->cur[k]];
    if (ci >= 0 && st->clock[k] > x->c->clips[ci].end) { // the clip ended: another one (deterministic per agent)
        float over = st->clock[k] - x->c->clips[ci].end;
        st->choice[k] += 1.0f;
        uint32_t h = crowd_hash((uint32_t)(st->random * 16777216.0f) + (uint32_t)node * 7919u + (uint32_t)st->choice[k] * 104729u);
        int next = (int)(h % (uint32_t)nd->sample_count);
        if (next == st->cur[k] && nd->sample_count > 1) next = (next + 1) % nd->sample_count;
        st->cur[k] = (int8_t)next;
        ci = x->p->sample_clip[node][next];
        st->clock[k] = ci >= 0 ? x->c->clips[ci].start + fminf(over, clip_len(x->c, ci)) : 0.0f;
    }
    add_sample(x, ci, st->clock[k], weight);
}

static float state_length(Ctx* x, int node, int state, float speed) {
    int src = ag_link(&x->p->g, node, state);
    if (src < 0) return 0.0f;
    const AgNode* nd = &x->p->g.nodes[src];
    float len = 0.0f;
    if (nd->type == AGN_CLIP) len = clip_len(x->c, x->p->node_clip[src]) / x->p->fps / fmaxf(fabsf(nd->fval[0]), 1e-3f);
    else if ((nd->type == AGN_BLEND_SPACE_1D || nd->type == AGN_BLEND_SPACE_2D || nd->type == AGN_RANDOM) && nd->sample_count > 0)
        len = clip_len(x->c, x->p->sample_clip[src][0]) / x->p->fps;
    return len / fmaxf(fabsf(speed), 1e-3f);
}

static bool transition_ready(Ctx* x, int node, const AgStateMachine* m, int smi, const AgTransition* t) {
    for (int c = 0; c < t->cond_count; c++) {
        const AgCondition* cd = &t->conds[c];
        if (cd->param < 0 || cd->param >= x->p->g.param_count) return false;
        if (!compare(cd->op, x->params[cd->param], cd->value)) return false;
    }
    if (t->use_exit_time) {
        int state = x->st->state[smi];
        float len = state_length(x, node, state, m->states[state].speed);
        float prog = len > 1e-6f ? x->st->state_time[smi] / len : x->st->state_time[smi];
        if (prog < t->exit_time) return false;
    } else if (t->cond_count == 0) {
        return false;
    }
    return true;
}

static void eval_state_machine(Ctx* x, int node, float dt, float weight) {
    const AgNode* nd = &x->p->g.nodes[node];
    int smi = x->p->sm[node];
    bool fr = fresh(x, node);
    if (smi < 0 || nd->ival[0] < 0 || nd->ival[0] >= AG_MAX_SM || !x->p->g.sms[nd->ival[0]].used ||
        x->p->g.sms[nd->ival[0]].state_count == 0) {
        add_sample(x, -1, 0.0f, weight);
        return;
    }
    const AgStateMachine* m = &x->p->g.sms[nd->ival[0]];
    CrowdAnimState* st = x->st;
    if (fr || st->state[smi] < 0 || st->state[smi] >= m->state_count) {
        st->state[smi] = (int8_t)(m->entry >= 0 && m->entry < m->state_count ? m->entry : 0);
        st->from[smi] = -1;
        st->trans[smi] = -1;
        st->state_time[smi] = st->trans_time[smi] = 0.0f;
    }
    bool can_switch = st->trans[smi] < 0 || m->trans[st->trans[smi]].interruptible;
    for (int t = 0; can_switch && t < m->trans_count; t++) {
        const AgTransition* tr = &m->trans[t];
        if (tr->to == st->state[smi] || tr->to < 0 || tr->to >= m->state_count) continue;
        if (tr->from >= 0 && tr->from != st->state[smi]) continue;
        if (!transition_ready(x, node, m, smi, tr)) continue;
        st->from[smi] = st->state[smi];
        st->state[smi] = (int8_t)tr->to;
        st->trans[smi] = tr->duration > 1e-4f ? (int16_t)t : -1;
        st->state_time[smi] = st->trans_time[smi] = 0.0f;
        break;
    }
    int state = st->state[smi];
    float speed = m->states[state].speed;
    if (st->trans[smi] >= 0 && st->from[smi] >= 0) {
        const AgTransition* tr = &m->trans[st->trans[smi]];
        float a = clampf(st->trans_time[smi] / tr->duration, 0.0f, 1.0f);
        a = tr->blend == AGB_LINEAR ? a : a * a * (3.0f - 2.0f * a); // inertialization: a smooth crossfade here
        input_pose(x, node, st->from[smi], dt * m->states[st->from[smi]].speed, weight * (1.0f - a));
        input_pose(x, node, state, dt * speed, weight * a);
        st->trans_time[smi] += dt;
        if (st->trans_time[smi] >= tr->duration) {
            st->trans[smi] = -1;
            st->from[smi] = -1;
        }
    } else {
        st->trans[smi] = -1;
        input_pose(x, node, state, dt * speed, weight);
    }
    st->state_time[smi] += dt * speed;
}

static void eval_pose(Ctx* x, int node, float dt, float weight) {
    const AgNode* nd = &x->p->g.nodes[node];
    switch (nd->type) {
    case AGN_CLIP: eval_clip(x, node, dt, weight); break;
    case AGN_CLIP_TIME: {
        int ci = x->p->node_clip[node];
        float v = input_value(x, node, 0);
        float t = ci >= 0 ? (nd->ival[0] ? x->c->clips[ci].start + v * clip_len(x->c, ci) : v) : 0.0f;
        add_sample(x, ci, t, weight);
        break;
    }
    case AGN_BLEND_SPACE_1D: eval_blend_space(x, node, dt, weight, false); break;
    case AGN_BLEND_SPACE_2D: eval_blend_space(x, node, dt, weight, true); break;
    case AGN_RANDOM: eval_random(x, node, dt, weight); break;
    case AGN_STATE_MACHINE: eval_state_machine(x, node, dt, weight); break;
    case AGN_BLEND: {
        float a = clampf(input_value(x, node, 2), 0.0f, 1.0f);
        if (a < 1.0f - 1e-4f) input_pose(x, node, 0, dt, weight * (1.0f - a));
        if (a > 1e-4f) input_pose(x, node, 1, dt, weight * a);
        break;
    }
    case AGN_BLEND_BOOL: {
        int k = x->p->clock[node];
        bool fr = fresh(x, node);
        bool on = input_value(x, node, 0) > 0.5f;
        float a = on ? 1.0f : 0.0f; // the weight of the true pose, crossfaded over fval[0] seconds
        if (k >= 0) {
            float step = nd->fval[0] > 1e-4f ? dt / nd->fval[0] : 1.0f;
            a = fr ? a : (on ? fminf(1.0f, x->st->choice[k] + step) : fmaxf(0.0f, x->st->choice[k] - step));
            x->st->choice[k] = a;
        }
        if (a > 1e-4f) input_pose(x, node, 1, dt, weight * a);
        if (a < 1.0f - 1e-4f) input_pose(x, node, 2, dt, weight * (1.0f - a));
        break;
    }
    case AGN_BLEND_INT: {
        int count = nd->nin - 1, idx = (int)floorf(input_value(x, node, 0) + 0.5f);
        if (count <= 0) {
            add_sample(x, -1, 0.0f, weight);
            break;
        }
        idx = idx < 0 ? 0 : (idx >= count ? count - 1 : idx);
        input_pose(x, node, 1 + idx, dt, weight);
        break;
    }
    case AGN_SPEED: input_pose(x, node, 0, dt * fmaxf(input_value(x, node, 1), 0.0f), weight); break;
    case AGN_REST:
    case AGN_KEYED: add_sample(x, -1, 0.0f, weight); break;
    default: { // the procedural and layered nodes: their base pose (the crowd plays clips only)
        const AgNodeDef* d = ag_node_def(nd->type);
        int sock = -1;
        for (int i = 0; d && i < d->nin && sock < 0; i++)
            if (d->in[i].type == AGS_POSE) sock = i;
        if (sock >= 0) input_pose(x, node, sock, dt, weight);
        else add_sample(x, -1, 0.0f, weight);
        break;
    }
    }
}

void crowd_anim_init(const CrowdGraphPlan* p, CrowdAnimState* st, float random, float offset_frames) {
    (void)p;
    memset(st, 0, sizeof *st);
    for (int i = 0; i < CROWD_AG_SM; i++) st->state[i] = st->from[i] = -1, st->trans[i] = -1;
    st->random = random;
    st->offset = offset_frames;
    st->init = true;
}

void crowd_anim_step(const CrowdGraphPlan* p, const Scene* s, const CrowdTypeCache* c, CrowdAnimState* st,
                     const CrowdAnimIn* in, CrowdPose* out, vec3* root_delta) {
    (void)s;
    memset(out, 0, sizeof *out);
    *root_delta = v3(0, 0, 0);
    if (!p || !c || p->root < 0) {
        out->n = 0; // the rest pose
        return;
    }
    Ctx x;
    memset(&x, 0, sizeof x);
    x.p = p;
    x.c = c;
    x.st = st;
    x.rate = in->rate > 0.0f ? in->rate : 1.0f;
    for (int i = 0; i < p->g.param_count; i++) x.params[i] = p->g.params[i].value;
    if (p->p_speed >= 0) x.params[p->p_speed] = in->speed;
    if (p->p_moving >= 0) x.params[p->p_moving] = in->speed > 0.1f ? 1.0f : 0.0f;
    if (p->p_turn >= 0) x.params[p->p_turn] = in->turn;
    if (p->p_random >= 0) x.params[p->p_random] = st->random;
    st->seen++;
    if (st->seen == 0) st->seen = 1;
    eval_pose(&x, p->root, in->dt, 1.0f);
    st->time += in->dt;
    // the heaviest CROWD_POSE_SAMPLES, weights summing to 1
    for (int i = 0; i < x.n; i++)
        for (int j = i + 1; j < x.n; j++)
            if (x.w[j] > x.w[i]) {
                float tw = x.w[i], tt = x.time[i];
                int16_t tc = x.clip[i];
                x.w[i] = x.w[j], x.time[i] = x.time[j], x.clip[i] = x.clip[j];
                x.w[j] = tw, x.time[j] = tt, x.clip[j] = tc;
            }
    int n = x.n < CROWD_POSE_SAMPLES ? x.n : CROWD_POSE_SAMPLES;
    float total = 0.0f;
    for (int i = 0; i < n; i++) total += x.w[i];
    if (n == 0 || total < 1e-6f) {
        out->n = 0;
    } else {
        out->n = n;
        for (int i = 0; i < n; i++) {
            out->clip[i] = x.clip[i];
            out->time[i] = x.time[i];
            out->w[i] = x.w[i] / total;
        }
    }
    *root_delta = x.root;
}

// ======================================================================================================================
// The locomotion template
// ======================================================================================================================

static bool name_has(const char* name, const char* const* words) {
    char low[TL_ACTION_NAME_LEN];
    size_t n = strlen(name);
    if (n >= sizeof low) n = sizeof low - 1;
    for (size_t i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)name[i]);
    low[n] = 0;
    for (int i = 0; words[i]; i++)
        if (strstr(low, words[i])) return true;
    return false;
}

// The action animates bones of this armature.
static bool action_fits(const Scene* s, const Armature* a, const Action* act) {
    (void)s;
    for (int c = 0; a && c < act->curve_count; c++)
        if (act->curves[c].bone[0] && armature_find_bone(a, act->curves[c].bone) >= 0) return true;
    return false;
}

int crowd_find_action(const Scene* s, int object, int kind) {
    static const char* const IDLE[] = { "idle", "parad", "repous", "stand", "breath", "quiet", NULL };
    static const char* const WALK[] = { "walk", "andar", "anda", "caminh", NULL };
    static const char* const RUN[] = { "run", "corr", "jog", "sprint", NULL };
    const char* const* words = kind == 0 ? IDLE : kind == 1 ? WALK : RUN;
    const Armature* a = object >= 0 && object < s->object_count ? object_armature_c(s, &s->objects[object]) : NULL;
    if (!a) return -1;
    char own[TL_NAME_LEN];
    size_t on = strlen(s->objects[object].name);
    for (size_t i = 0; i <= on && i < sizeof own; i++) own[i] = (char)tolower((unsigned char)s->objects[object].name[i]);
    own[sizeof own - 1] = 0;
    const char* const mine[2] = { own, NULL };
    for (int pass = 0; pass < 2; pass++) // first the actions named after the character ("Rig Walk"), then any
        for (int i = 0; i < s->action_cap; i++) {
            const Action* act = &s->actions[i];
            if (!act->used || act->is_pose || !name_has(act->name, words) || !action_fits(s, a, act)) continue;
            if (kind == 1 && name_has(act->name, RUN)) continue; // "walk_run"...: a run
            if (pass == 0 && !name_has(act->name, mine)) continue;
            return i;
        }
    return -1;
}

float crowd_action_root_speed(const Scene* s, int object, int action, int forward, int up) {
    CrowdTypeDesc ty;
    memset(&ty, 0, sizeof ty);
    ty.object = object;
    ty.forward = forward;
    ty.up = up;
    Rig r;
    const Action* act = scene_action_c(s, action);
    if (!act || !rig_setup(s, &ty, &r) || !r.arm) return 0.0f;
    Armature tmp;
    memset(&tmp, 0, sizeof tmp);
    if (!armature_copy(&tmp, r.arm)) return 0.0f;
    float s0, s1;
    action_clip_range(act, &s0, &s1);
    float v = 0.0f;
    int root = find_root(&r, &tmp, act, s0, s1);
    if (root >= 0 && s1 > s0) {
        vec3 p[2];
        for (int k = 0; k < 2; k++) {
            pose_from_action(&tmp, act, k ? s1 : s0);
            armature_update(&tmp);
            p[k] = mat4_mul_point(r.to_agent, mat4_mul_point(r.A, bone_pose_head(&tmp.bones[root])));
        }
        v = (p[1].x - p[0].x) / ((s1 - s0) / crowd_fps(s));
    }
    armature_free(&tmp);
    return v;
}

int crowd_graph_template(Scene* s, int object, const char* name) {
    if (object < 0 || object >= s->object_count) return -1;
    char nm[AG_GRAPH_NAME_LEN];
    snprintf(nm, sizeof nm, "%s", name ? name : "");
    if (!name) snprintf(nm, sizeof nm, "Crowd %.50s", s->objects[object].name);
    int gi = scene_add_graph(s, nm);
    AnimGraph* g = scene_graph(s, gi);
    if (!g) return -1;
    int idle = crowd_find_action(s, object, 0), walk = crowd_find_action(s, object, 1), run = crowd_find_action(s, object, 2);
    int fwd = CROWD_AXIS_PX, up = CROWD_AXIS_PZ;
    // the agent nodes using this object say its axes
    if (s->crowd_tree)
        for (int i = 0; i < s->crowd_tree->node_count; i++) {
            const Node* n = &s->crowd_tree->nodes[i];
            if (n->type == CROWD_NODE_AGENT && strcmp(n->image, s->objects[object].name) == 0) {
                fwd = (int)crowdnode_value(n, "forward", fwd);
                up = (int)crowdnode_value(n, "up", up);
                break;
            }
        }
    float vw = walk >= 0 ? fabsf(crowd_action_root_speed(s, object, walk, fwd, up)) : 0.0f;
    float vr = run >= 0 ? fabsf(crowd_action_root_speed(s, object, run, fwd, up)) : 0.0f;
    if (vw < 0.05f) vw = 1.4f; // in place: a walk's usual speed
    if (vr < 0.05f) vr = fmaxf(3.5f, vw * 2.2f);
    int p_speed = animgraph_add_param(g, CROWD_PARAM_SPEED, AGP_FLOAT);
    if (p_speed >= 0) g->params[p_speed].min = 0.0f, g->params[p_speed].max = 10.0f;
    animgraph_add_param(g, CROWD_PARAM_MOVING, AGP_BOOL);
    int p_random = animgraph_add_param(g, CROWD_PARAM_RANDOM, AGP_FLOAT);
    if (p_random >= 0) g->params[p_random].min = 0.0f, g->params[p_random].max = 1.0f;
    int out = animgraph_output_node(g);
    int sm = animgraph_add_node(g, AGN_STATE_MACHINE, 160.0f, 60.0f);
    if (sm < 0 || out < 0) return gi;
    snprintf(g->nodes[sm].label, sizeof g->nodes[sm].label, "Locomotion");
    AgStateMachine* m = animgraph_node_sm(g, sm);
    snprintf(m->states[0].name, sizeof m->states[0].name, "Idle");
    int st_loco = animgraph_add_state(g, sm, "Locomotion", 220.0f, 60.0f);
    animgraph_link(g, sm, out, 0);
    // Idle: the idle clip (or the rest pose)
    int ni;
    if (idle >= 0) {
        ni = animgraph_add_node(g, AGN_CLIP, -140.0f, 0.0f);
        g->nodes[ni].action = idle;
    } else {
        ni = animgraph_add_node(g, AGN_REST, -140.0f, 0.0f);
    }
    if (ni >= 0) animgraph_link(g, ni, sm, 0);
    // Locomotion: a blend space by speed, walk and run at their root speeds
    int bs = animgraph_add_node(g, AGN_BLEND_SPACE_1D, -140.0f, 160.0f);
    int pn = animgraph_add_node(g, AGN_PARAM, -380.0f, 180.0f);
    if (bs >= 0) {
        AgNode* b = &g->nodes[bs];
        if (walk >= 0) {
            b->sample_action[b->sample_count] = walk;
            b->sample_pos[b->sample_count][0] = vw;
            b->sample_count++;
        }
        if (run >= 0) {
            b->sample_action[b->sample_count] = run;
            b->sample_pos[b->sample_count][0] = vr;
            b->sample_count++;
        }
        if (st_loco >= 0) animgraph_link(g, bs, sm, st_loco);
        if (pn >= 0) {
            g->nodes[pn].ival[0] = p_speed;
            animgraph_link(g, pn, bs, 0);
        }
    }
    // Idle <-> Locomotion by speed (a gap between the two thresholds: no flicker around one)
    m = animgraph_node_sm(g, sm);
    if (st_loco >= 0 && p_speed >= 0) {
        int t = animgraph_add_transition(g, sm, 0, st_loco);
        if (t >= 0) {
            AgTransition* tr = &m->trans[t];
            tr->duration = 0.3f;
            tr->cond_count = 1;
            tr->conds[0] = (AgCondition){ p_speed, AGCMP_GREATER, 0.3f };
        }
        t = animgraph_add_transition(g, sm, st_loco, 0);
        if (t >= 0) {
            AgTransition* tr = &m->trans[t];
            tr->duration = 0.4f;
            tr->cond_count = 1;
            tr->conds[0] = (AgCondition){ p_speed, AGCMP_LESS, 0.15f };
        }
    }
    g->active = -1;
    animgraph_touch(g);
    return gi;
}
