// mocap_wizard_ext.h: the motion's helpers, and the Mocap tab's cleanup and application through MC9 (mocap_clean.h:
// the filter that keeps impacts, the feet held in their contacts, balance and floor, the bridge over a span) and MC10
// (mocap_retarget.h: the ready skeleton "Mocap Tlender", the retarget onto any rig, the face onto keys / bones /
// controls). The merge of wave 3 (notas-dev/onda-mocap-3/mc11.md) put their calls in place of the provisional bodies.
#include "mocap_wizard_ext.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "charmap.h"
#include "i18n.h"
#include "joint_limits.h"
#include "livecap.h"
#include "livecap_scene.h"
#include "mocap_clean.h"
#include "mocap_retarget.h"
#include "scene.h"

// --- The motion ----------------------------------------------------------------------------------------------------------
void mw_motion_free(MwMotion* m) {
    if (!m) return;
    free(m->joints), free(m->conf), free(m->rot), free(m->contact), free(m->hands), free(m->hand_ok), free(m->hand_local);
    memset(m, 0, sizeof *m);
}

bool mw_motion_alloc(MwMotion* m, int frames, double t0, double rate, bool hands) {
    memset(m, 0, sizeof *m);
    if (frames < 1 || !(rate > 0)) return false;
    size_t F = (size_t)frames;
    m->joints = calloc(F * MBJ_COUNT * 3, sizeof(float));
    m->conf = calloc(F * MBJ_COUNT, sizeof(float));
    m->rot = calloc(F * MBJ_COUNT * 4, sizeof(float));
    m->contact = calloc(F * 2, 1);
    if (hands) {
        m->hands = calloc(F * 2, sizeof(MhPose));
        m->hand_ok = calloc(F * 2, 1);
        m->hand_local = calloc(F * 2 * MH_BONES * 4, sizeof(float));
    }
    if (!m->joints || !m->conf || !m->rot || !m->contact || (hands && (!m->hands || !m->hand_ok || !m->hand_local))) {
        mw_motion_free(m);
        return false;
    }
    for (size_t i = 0; i < F * MBJ_COUNT; i++) m->rot[i * 4] = 1.0f;
    m->frames = frames, m->t0 = t0, m->rate = rate;
    return true;
}

bool mw_motion_copy(MwMotion* dst, const MwMotion* src) {
    memset(dst, 0, sizeof *dst);
    if (!src || src->frames < 1) return src != NULL;
    if (!mw_motion_alloc(dst, src->frames, src->t0, src->rate, src->hands != NULL)) return false;
    size_t F = (size_t)src->frames;
    memcpy(dst->joints, src->joints, F * MBJ_COUNT * 3 * sizeof(float));
    memcpy(dst->conf, src->conf, F * MBJ_COUNT * sizeof(float));
    memcpy(dst->rot, src->rot, F * MBJ_COUNT * 4 * sizeof(float));
    memcpy(dst->contact, src->contact, F * 2);
    if (src->hands) {
        memcpy(dst->hands, src->hands, F * 2 * sizeof(MhPose));
        memcpy(dst->hand_ok, src->hand_ok, F * 2);
        memcpy(dst->hand_local, src->hand_local, F * 2 * MH_BONES * 4 * sizeof(float));
    }
    dst->profile = src->profile;
    return true;
}

static void nlerp(const float* a, const float* b, float t, float* out) {
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], s = d < 0 ? -1.0f : 1.0f, l = 0;
    for (int c = 0; c < 4; c++) out[c] = a[c] * (1 - t) + s * b[c] * t, l += out[c] * out[c];
    l = l > 0 ? 1.0f / sqrtf(l) : 1.0f;
    for (int c = 0; c < 4; c++) out[c] *= l;
}

bool mw_motion_at(const MwMotion* m, double t, float* joints, float* rot) {
    if (!m || m->frames < 1) return false;
    double x = (t - m->t0) * m->rate;
    if (x < -0.5 || x > m->frames - 0.5) return false;
    if (x < 0) x = 0;
    int i = (int)floor(x);
    if (i >= m->frames - 1) i = m->frames - 1;
    int k = i + 1 < m->frames ? i + 1 : i;
    float a = (float)(x - i);
    if (a > 1) a = 1;
    if (joints)
        for (int j = 0; j < MBJ_COUNT * 3; j++)
            joints[j] = m->joints[(size_t)i * MBJ_COUNT * 3 + j] * (1 - a) + m->joints[(size_t)k * MBJ_COUNT * 3 + j] * a;
    if (rot)
        for (int j = 0; j < MBJ_COUNT; j++)
            nlerp(&m->rot[((size_t)i * MBJ_COUNT + j) * 4], &m->rot[((size_t)k * MBJ_COUNT + j) * 4], a, &rot[j * 4]);
    return true;
}

void mw_face_free(MwFace* f) {
    if (!f) return;
    free(f->arkit), free(f->head), free(f->ok), free(f->fr), free(f->actor);
    memset(f, 0, sizeof *f);
    f->source = -1;
}

bool mw_face_alloc(MwFace* f, int frames, double t0, double rate) {
    memset(f, 0, sizeof *f);
    f->source = -1;
    if (frames < 1 || !(rate > 0)) return false;
    f->arkit = calloc((size_t)frames * 52, sizeof(float));
    f->head = calloc((size_t)frames * 4, sizeof(float));
    f->ok = calloc((size_t)frames, 1);
    if (!f->arkit || !f->head || !f->ok) {
        mw_face_free(f);
        return false;
    }
    f->frames = frames, f->t0 = t0, f->rate = rate;
    return true;
}

bool mw_face_copy(MwFace* dst, const MwFace* src) {
    memset(dst, 0, sizeof *dst);
    dst->source = -1;
    if (!src || src->frames < 1) return src != NULL;
    if (!mw_face_alloc(dst, src->frames, src->t0, src->rate)) return false;
    memcpy(dst->arkit, src->arkit, (size_t)src->frames * 52 * sizeof(float));
    memcpy(dst->head, src->head, (size_t)src->frames * 4 * sizeof(float));
    memcpy(dst->ok, src->ok, (size_t)src->frames);
    dst->source = src->source;
    if (src->fr && (dst->fr = malloc(sizeof(MfFrame) * (size_t)src->frames)) != NULL)
        memcpy(dst->fr, src->fr, sizeof(MfFrame) * (size_t)src->frames);
    if (src->actor && (dst->actor = malloc(sizeof(MfActor))) != NULL) *dst->actor = *src->actor;
    return true;
}

// --- Limpar (MC9: mocap_clean.h) ------------------------------------------------------------------------------------------
void mwx_clean_defaults(MwxCleanOptions* o) {
    memset(o, 0, sizeof *o);
    o->smooth = 0.35f;
    o->keep_impacts = true;
    o->lock_feet = true;
    o->lock_hands = false;
    o->physics = true;
}

const char* mwx_clean_backend(void) { return "MC9"; }

static void clean_settings(const MwxCleanOptions* o, MocapCleanSettings* cs) {
    mocap_clean_settings_default(cs);
    cs->filter = o->smooth > 0.0f;
    cs->smooth_ms = 20.0f + 115.0f * o->smooth;     // 0.35 (the tab's default): 60 ms, MC9's
    cs->rot_smooth_ms = 10.0f + 72.0f * o->smooth;  // 0.35: 35 ms
    cs->keep_impacts = o->keep_impacts;
    cs->lock_feet = o->lock_feet;
    cs->lock_hands = o->lock_hands;
    cs->physics = cs->balance = cs->floor = o->physics;
    mocap_clean_settings_parse(cs, getenv("TLENDER_CLEAN_OPTS")); // to study (as the tests): nothing when unset
}

// The motion as MC5's fitted frames (the profile's default when it has none)
static MocapSkelFrame* skel_frames(const MwMotion* m, MocapActorProfile* prof) {
    *prof = m->profile;
    if (!(prof->height > 0)) mocap_skel_profile_default(prof, 1.75f);
    MocapSkelFrame* f = calloc((size_t)m->frames, sizeof *f);
    for (int i = 0; f && i < m->frames; i++) {
        memcpy(f[i].root, &m->joints[((size_t)i * MBJ_COUNT + MBJ_HIPS) * 3], sizeof f[i].root);
        memcpy(f[i].rot, &m->rot[(size_t)i * MBJ_COUNT * 4], sizeof f[i].rot);
        memcpy(f[i].joints, &m->joints[(size_t)i * MBJ_COUNT * 3], sizeof f[i].joints);
    }
    return f;
}

static void frames_into(MwMotion* m, const MocapSkelFrame* f, int i0, int i1) {
    for (int i = i0; i <= i1; i++) {
        memcpy(&m->joints[(size_t)i * MBJ_COUNT * 3], f[i].joints, sizeof f[i].joints);
        memcpy(&m->rot[(size_t)i * MBJ_COUNT * 4], f[i].rot, sizeof f[i].rot);
    }
}

bool mwx_clean(const MwMotion* in, const MwxCleanOptions* o, double t0, double t1, MwMotion* out, char* err, size_t cap) {
    if (!in || in->frames < 2) {
        snprintf(err, cap, "%s", TR("Nada para limpar."));
        return false;
    }
    if (!mw_motion_copy(out, in)) {
        snprintf(err, cap, "%s", TR("Sem memória."));
        return false;
    }
    int F = in->frames, i0 = 0, i1 = F - 1;
    if (t1 > t0) {
        i0 = (int)floor((t0 - in->t0) * in->rate), i1 = (int)ceil((t1 - in->t0) * in->rate);
        if (i0 < 0) i0 = 0;
        if (i1 > F - 1) i1 = F - 1;
        if (i1 - i0 < 2) {
            snprintf(err, cap, "%s", TR("O trecho é curto demais."));
            mw_motion_free(out);
            return false;
        }
    }
    MocapActorProfile prof;
    MocapSkelFrame* f = skel_frames(in, &prof);
    uint8_t* contact = in->contact ? calloc((size_t)F * MCL_LIMBS, 1) : NULL;
    if (!f || (in->contact && !contact)) {
        free(f), free(contact);
        mw_motion_free(out);
        snprintf(err, cap, "%s", TR("Sem memória."));
        return false;
    }
    if (contact) mocap_clean_contacts_from_feet(in->contact, F, contact); // the hands' contacts: none in the tab yet
    MocapCleanSettings cs;
    clean_settings(o, &cs);
    MocapCleanInput ci;
    memset(&ci, 0, sizeof ci);
    ci.profile = &prof, ci.frames = F, ci.rate = (float)in->rate, ci.f = f, ci.conf = in->conf, ci.contact = contact;
    ci.floor_z = 0.0f;
    MocapCleanResult r;
    memset(&r, 0, sizeof r);
    bool ok = mocap_clean_run(&ci, &cs, &r) && r.frames == F;
    if (ok) {
        if (i0 == 0 && i1 == F - 1) frames_into(out, r.f, 0, F - 1);
        else { // only the span, eased in and out inside it (the rest is the take as it was)
            int blend = (int)(0.15 * in->rate);
            if (blend > (i1 - i0) / 3) blend = (i1 - i0) / 3;
            mocap_clean_splice(&prof, f, F, r.f + i0, i0, i1, blend);
            frames_into(out, f, i0, i1);
        }
        for (int i = 0; out->contact && r.contact && i < F; i++) {
            out->contact[i * 2] = r.contact[(size_t)i * MCL_LIMBS + MCL_L_FOOT];
            out->contact[i * 2 + 1] = r.contact[(size_t)i * MCL_LIMBS + MCL_R_FOOT];
        }
    }
    mocap_clean_result_free(&r);
    free(f), free(contact);
    if (!ok) {
        mw_motion_free(out);
        snprintf(err, cap, "%s", TR("A limpeza falhou."));
    }
    return ok;
}

bool mwx_fix_span(MwMotion* m, double t0, double t1, int how) {
    if (!m || m->frames < 3 || !(t1 > t0)) return false;
    int i0 = (int)floor((t0 - m->t0) * m->rate), i1 = (int)ceil((t1 - m->t0) * m->rate);
    if (i0 < 0) i0 = 0;
    if (i1 > m->frames - 1) i1 = m->frames - 1;
    if (i1 - i0 < 2) return false;
    if (how == MWX_FIX_BRIDGE) { // MC9's bridge: Hermite in the root and every bone's rotation, the speeds at the ends kept
        MocapActorProfile prof;
        MocapSkelFrame* f = skel_frames(m, &prof);
        if (!f) return false;
        mocap_clean_bridge(&prof, f, m->frames, i0 + 1, i1 - 1);
        frames_into(m, f, i0 + 1, i1 - 1);
        free(f);
        return true;
    }
    // a strong moving average inside the span (joints and rotations), the ends kept
    int r = (int)(0.12 * m->rate) + 1, F = i1 - i0 + 1;
    float* j = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 3);
    float* q = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 4);
    if (!j || !q) {
        free(j), free(q);
        return false;
    }
    for (int i = i0; i <= i1; i++) {
        int a = i - r < i0 ? i0 : i - r, b = i + r > i1 ? i1 : i + r;
        for (int k = 0; k < MBJ_COUNT * 3; k++) {
            double s = 0;
            for (int x = a; x <= b; x++) s += m->joints[(size_t)x * MBJ_COUNT * 3 + k];
            j[(size_t)(i - i0) * MBJ_COUNT * 3 + k] = (float)(s / (b - a + 1));
        }
        for (int k = 0; k < MBJ_COUNT; k++) {
            const float* ref = &m->rot[((size_t)i * MBJ_COUNT + k) * 4];
            float acc[4] = { 0, 0, 0, 0 };
            for (int x = a; x <= b; x++) {
                const float* v = &m->rot[((size_t)x * MBJ_COUNT + k) * 4];
                float sg = ref[0] * v[0] + ref[1] * v[1] + ref[2] * v[2] + ref[3] * v[3] < 0 ? -1.0f : 1.0f;
                for (int c = 0; c < 4; c++) acc[c] += sg * v[c];
            }
            float l = sqrtf(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2] + acc[3] * acc[3]);
            for (int c = 0; c < 4; c++) q[((size_t)(i - i0) * MBJ_COUNT + k) * 4 + c] = l > 0 ? acc[c] / l : ref[c];
        }
    }
    for (int i = i0 + 1; i < i1; i++) {
        memcpy(&m->joints[(size_t)i * MBJ_COUNT * 3], &j[(size_t)(i - i0) * MBJ_COUNT * 3], sizeof(float) * MBJ_COUNT * 3);
        memcpy(&m->rot[(size_t)i * MBJ_COUNT * 4], &q[(size_t)(i - i0) * MBJ_COUNT * 4], sizeof(float) * MBJ_COUNT * 4);
    }
    free(j), free(q);
    return true;
}

// --- Aplicar (MC10: mocap_retarget.h) ----------------------------------------------------------------------------------
const char* mwx_apply_backend(void) { return "MC10"; }

// A rig with no character definition yet (just opened, as an Auto-Rig Pro .blend): the analyzer's map, kept for the
// list (mwx_targets runs every redraw) until the armature changes
static struct {
    const Armature* a;
    int bones;
    bool ok;
    CharMap map;
    CharAnalysis rep;
} g_found[8];
static int g_found_next;

static const CharMap* found_map(const Armature* a, CharAnalysis* rep) {
    for (int i = 0; i < 8; i++)
        if (g_found[i].a == a && g_found[i].bones == a->bone_count) {
            if (rep) *rep = g_found[i].rep;
            return g_found[i].ok ? &g_found[i].map : NULL;
        }
    int i = g_found_next++ % 8;
    g_found[i].a = a, g_found[i].bones = a->bone_count;
    memset(&g_found[i].rep, 0, sizeof g_found[i].rep);
    g_found[i].ok = charmap_analyze(a, NULL, &g_found[i].map, &g_found[i].rep) && charmap_bone(a, &g_found[i].map, CR_HIPS) >= 0 &&
                    (g_found[i].rep.rig_class == CRC_HUMANOID || g_found[i].rep.rig_class == CRC_NEAR_HUMAN);
    if (rep) *rep = g_found[i].rep;
    return g_found[i].ok ? &g_found[i].map : NULL;
}

// A destination for the body: an armature with a character definition, or one the analyzer finds human (prepared when
// applied: mwx_prepare_character). *prepared: it has its definition already.
static bool is_character_ex(Scene* s, int o, bool* prepared) {
    if (o < 0 || o >= s->object_count || s->objects[o].type != OBJ_ARMATURE) return false;
    const Armature* a = object_armature(s, &s->objects[o]);
    if (!a) return false;
    LiveRig r;
    if (livecap_source_find(s, o, &r)) return false; // a capture's own skeleton is a source, not a destination
    bool has = a->charmap && charmap_bone(a, a->charmap, CR_HIPS) >= 0;
    if (prepared) *prepared = has;
    return has || found_map(a, NULL) != NULL;
}
static bool is_character(Scene* s, int o) { return is_character_ex(s, o, NULL); }

bool mwx_prepare_character(Scene* s, int o) {
    if (o < 0 || o >= s->object_count || s->objects[o].type != OBJ_ARMATURE) return false;
    Armature* a = object_armature(s, &s->objects[o]);
    if (!a) return false;
    if (a->charmap && charmap_bone(a, a->charmap, CR_HIPS) >= 0) return true;
    const CharMap* f = found_map(a, NULL);
    CharMap* m = f ? armature_charmap_ensure(a) : NULL;
    if (!m) return false;
    *m = *f;
    charlimit_preset_human(m); // as Pose > Preparar personagem: the human limits and masses
    charmass_preset_human(m);
    return true;
}

int mwx_targets(Scene* s, MwxTarget* out, int cap) {
    int n = 0;
    if (n < cap) {
        memset(&out[n], 0, sizeof out[n]);
        out[n].kind = MWX_TARGET_NEW_SKELETON, out[n].object = -1;
        snprintf(out[n].name, sizeof out[n].name, "%s", MRT_RIG_NAME);
        snprintf(out[n].detail, sizeof out[n].detail, "%s", TR("esqueleto pronto, novo na cena"));
        n++;
    }
    for (int o = 0; s && o < s->object_count && n < cap; o++) {
        bool prepared = false;
        if (!is_character_ex(s, o, &prepared)) continue;
        const Armature* a = object_armature(s, &s->objects[o]);
        const CharMap* m = prepared ? a->charmap : found_map(a, NULL);
        int roles = 0;
        for (int r = 0; r < CR_COUNT; r++) roles += charmap_bone(a, m, r) >= 0;
        memset(&out[n], 0, sizeof out[n]);
        out[n].kind = MWX_TARGET_CHARACTER, out[n].object = o;
        snprintf(out[n].name, sizeof out[n].name, "%s", s->objects[o].name);
        if (prepared) snprintf(out[n].detail, sizeof out[n].detail, TR("definição de personagem: %d papéis"), roles);
        else snprintf(out[n].detail, sizeof out[n].detail, TR("rig humano: %d papéis (preparado ao aplicar)"), roles);
        n++;
    }
    return n;
}

// The faces MC10 knows (mrt_face_detect): ARKit or other shape keys, real face bones, mixed rigs, rigs with controls.
// An armature stands for its meshes; a mesh deformed by an armature is listed through it.
int mwx_face_targets(Scene* s, MwxTarget* out, int cap) {
    int n = 0;
    for (int pass = 0; pass < 2; pass++) // armatures first, then the meshes alone
        for (int o = 0; s && o < s->object_count && n < cap; o++) {
            const Object* ob = &s->objects[o];
            if (pass == 0 ? ob->type != OBJ_ARMATURE : ob->type != OBJ_MESH) continue;
            if (pass == 1 && (object_deform_armature(s, ob) >= 0 ||
                              (ob->parent >= 0 && ob->parent < s->object_count && s->objects[ob->parent].type == OBJ_ARMATURE)))
                continue;
            LiveRig lr;
            if (pass == 0 && livecap_source_find(s, o, &lr)) continue; // a capture's skeleton
            MrtFaceInfo fi;
            if (!mrt_face_detect(s, o, &fi) || fi.kind == MRT_FACE_NONE) continue;
            memset(&out[n], 0, sizeof out[n]);
            out[n].kind = fi.kind == MRT_FACE_ARKIT || fi.kind == MRT_FACE_KEYS ? MWX_TARGET_FACE_KEYS : MWX_TARGET_FACE_BONES;
            out[n].object = o;
            snprintf(out[n].name, sizeof out[n].name, "%s", ob->name);
            mrt_face_summary(&fi, out[n].detail, sizeof out[n].detail);
            n++;
        }
    return n;
}

// The tab's take as MC10's clip: the body's grid (the face's when there is no body); the face resampled onto it
static bool make_clip(const MwMotion* body, const MwFace* face, bool fingers, MrtClip* c) {
    bool use_body = body && body->frames > 1;
    double t0 = use_body ? body->t0 : face->t0, rate = use_body ? body->rate : face->rate;
    int frames = use_body ? body->frames : face->frames;
    mrt_clip_init(c, rate, frames);
    if (use_body) {
        if (!mrt_clip_alloc_body(c)) return false;
        c->has_body = true;
        c->profile = body->profile;
        for (int i = 0; i < frames; i++) {
            memcpy(&c->root[i * 3], &body->joints[((size_t)i * MBJ_COUNT + MBJ_HIPS) * 3], 3 * sizeof(float));
            c->body_ok[i] = 1;
        }
        memcpy(c->rot, body->rot, (size_t)frames * MBJ_COUNT * 4 * sizeof(float));
        if (body->contact) {
            memcpy(c->contact, body->contact, (size_t)frames * 2);
            c->has_contact = true;
        }
        if (fingers && body->hands && body->hand_ok && body->hand_local) {
            if (!mrt_clip_alloc_hands(c)) return false;
            for (int h = 0; h < 2; h++) {
                float len = mocap_skel_bone_length(&body->profile, h ? MBJ_R_HAND_TIP : MBJ_L_HAND_TIP);
                mh_model_default(&c->hand_model[h], len > 0.05f ? len : 0.0f);
                bool any = false;
                for (int i = 0; i < frames; i++) {
                    size_t k = (size_t)i * 2 + h;
                    memcpy(&c->hand_rot[k * 4], body->hands[k].rot, 4 * sizeof(float));
                    memcpy(&c->hand_local[k * MH_BONES * 4], &body->hand_local[k * MH_BONES * 4], MH_BONES * 4 * sizeof(float));
                    c->hand_conf[k] = body->hand_ok[k] ? 1.0f : 0.0f;
                    any |= body->hand_ok[k] != 0;
                }
                c->has_hand[h] = any;
            }
        }
    }
    if (face && face->frames > 0 && face->fr) {
        MfFrame* fr = calloc((size_t)frames, sizeof *fr);
        if (!fr) return false;
        for (int i = 0; i < frames; i++) { // the face's frame nearest to this one on the take's clock
            int k = (int)floor((t0 + i / rate - face->t0) * face->rate + 0.5);
            if (k < 0 || k >= face->frames) continue;
            fr[i] = face->fr[k];
            if (face->ok && !face->ok[k]) fr[i].ok = false;
        }
        bool ok = mrt_clip_set_face(c, fr, frames, face->actor);
        free(fr);
        if (!ok) return false;
    }
    return true;
}

// A bone's quaternion keys on one side of the sphere: q and -q are the same turn, but a curve that jumps from one to the
// other goes through nothing between them (the bake writes each frame's quaternion as it comes). Blender's Quaternion
// Continuity. The four curves of a bone keyed on the same frames (the mocap's) are flipped together.
static void quat_continuity(Action* act) {
    for (int c = 0; c < act->curve_count; c++) {
        if (act->curves[c].channel != CH_ROT_W || !act->curves[c].bone[0]) continue;
        FCurve* q[4] = { &act->curves[c], NULL, NULL, NULL }; // w x y z
        for (int d = 0; d < act->curve_count; d++) {
            const FCurve* o = &act->curves[d];
            if (strcmp(o->bone, act->curves[c].bone) != 0) continue;
            if (o->channel == CH_ROT_X) q[1] = &act->curves[d];
            if (o->channel == CH_ROT_Y) q[2] = &act->curves[d];
            if (o->channel == CH_ROT_Z) q[3] = &act->curves[d];
        }
        if (!q[1] || !q[2] || !q[3]) continue;
        int n = q[0]->count;
        bool same = q[1]->count == n && q[2]->count == n && q[3]->count == n;
        for (int k = 0; same && k < n; k++)
            for (int e = 1; e < 4; e++) same = same && fabsf(q[e]->keys[k].frame - q[0]->keys[k].frame) < 1e-3f;
        if (!same) continue;
        bool flipped = false;
        for (int k = 1; k < n; k++) {
            float d = 0;
            for (int e = 0; e < 4; e++) d += q[e]->keys[k].value * q[e]->keys[k - 1].value;
            if (d >= 0) continue;
            for (int e = 0; e < 4; e++) {
                BezKey* b = &q[e]->keys[k];
                b->value = -b->value, b->ly = -b->ly, b->ry = -b->ry;
            }
            flipped = true;
        }
        if (flipped)
            for (int e = 0; e < 4; e++) fcurve_handles_recalc(q[e]);
    }
}

// The mocap's layer made easier to edit: each bone keyed only where its motion needs it (its curves share the key
// frames: a pose of the bone per key), found by splitting the take where one of its curves strays from the straight
// line between the kept keys by more than its tolerance: rotations 0.015 of a quaternion (~1.7 degree), locations and
// properties 2% of the curve's range, and never under 3 times the curve's own shake (the video mocap's frame to frame
// noise: about 2 degrees on the body, more on the face). The curves then get smooth (auto) handles. Returns the keys
// kept over all the curves (*before: the keys before).
static int cmp_f(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

static int reduce_layer(Scene* s, int obj, int layer, int* frames_before) {
    Action* act = obj >= 0 ? anim_object_action(s, obj, layer, false) : NULL;
    if (!act || act->curve_count < 1) return 0;
    quat_continuity(act);
    int f0 = 1 << 30, f1 = -(1 << 30);
    for (int c = 0; c < act->curve_count; c++)
        for (int k = 0; k < act->curves[c].count; k++) {
            int f = (int)floorf(act->curves[c].keys[k].frame + 0.5f);
            if (f < f0) f0 = f;
            if (f > f1) f1 = f;
        }
    int n = f1 - f0 + 1, C = act->curve_count;
    if (n < 3 || n > 200000) return 0;
    float* v = malloc(sizeof(float) * (size_t)n * C);
    float* tol = malloc(sizeof(float) * (size_t)C);
    int* group = malloc(sizeof(int) * (size_t)C);
    uint8_t* keep = malloc((size_t)n * C); // per group (the index of its first curve)
    int* stack = malloc(sizeof(int) * 2 * (size_t)n);
    float* tmp = malloc(sizeof(float) * (size_t)n);
    if (!v || !tol || !group || !keep || !stack || !tmp) {
        free(v), free(tol), free(group), free(keep), free(stack), free(tmp);
        return 0;
    }
    memset(keep, 0, (size_t)n * C);
    for (int c = 0; c < C; c++) {
        const FCurve* cu = &act->curves[c];
        group[c] = c;
        for (int d = 0; d < c; d++)
            if (strcmp(act->curves[d].bone, cu->bone) == 0) {
                group[c] = group[d];
                break;
            }
        float* row = &v[(size_t)c * n];
        for (int i = 0; i < n; i++) row[i] = NAN;
        float lo = 1e30f, hi = -1e30f;
        for (int k = 0; k < cu->count; k++) {
            int i = (int)floorf(cu->keys[k].frame + 0.5f) - f0;
            row[i] = cu->keys[k].value;
            lo = fminf(lo, cu->keys[k].value), hi = fmaxf(hi, cu->keys[k].value);
        }
        int m = 0; // the shake: the median distance of a key from the middle of its neighbors
        for (int i = 1; i + 1 < n; i++)
            if (!isnan(row[i - 1]) && !isnan(row[i]) && !isnan(row[i + 1])) tmp[m++] = fabsf(row[i] - 0.5f * (row[i - 1] + row[i + 1]));
        float shake = 0;
        if (m > 0) {
            qsort(tmp, (size_t)m, sizeof(float), cmp_f);
            shake = tmp[m / 2];
        }
        bool rot = cu->channel == CH_ROT_X || cu->channel == CH_ROT_Y || cu->channel == CH_ROT_Z || cu->channel == CH_ROT_W;
        float base = rot && cu->bone[0] ? 0.015f : fmaxf(1e-4f, 0.02f * (hi - lo));
        tol[c] = fmaxf(base, 3.0f * shake);
    }
    for (int g = 0; g < C; g++) {
        if (group[g] != g) continue;
        uint8_t* kg = &keep[(size_t)g * n];
        kg[0] = kg[n - 1] = 1;
        int sp = 0;
        stack[sp++] = 0, stack[sp++] = n - 1;
        while (sp > 0) {
            int b = stack[--sp], a = stack[--sp];
            if (b - a < 2) continue;
            float worst = 1.0f;
            int at = -1;
            for (int c = g; c < C; c++) {
                if (group[c] != g) continue;
                const float* row = &v[(size_t)c * n];
                if (isnan(row[a]) || isnan(row[b])) continue;
                for (int i = a + 1; i < b; i++) {
                    if (isnan(row[i])) continue;
                    float x = (float)(i - a) / (float)(b - a), e = fabsf(row[i] - (row[a] + (row[b] - row[a]) * x)) / tol[c];
                    if (e > worst) worst = e, at = i;
                }
            }
            if (at < 0) continue;
            kg[at] = 1;
            stack[sp++] = a, stack[sp++] = at;
            stack[sp++] = at, stack[sp++] = b;
        }
    }
    int kept = 0, total = 0;
    for (int c = 0; c < C; c++) {
        FCurve* cu = &act->curves[c];
        const uint8_t* kg = &keep[(size_t)group[c] * n];
        total += cu->count;
        for (int k = cu->count - 1; k >= 0; k--) {
            int i = (int)floorf(cu->keys[k].frame + 0.5f) - f0;
            if (!kg[i]) fcurve_delete_key(cu, k);
        }
        kept += cu->count;
        for (int k = 0; k < cu->count; k++) cu->keys[k].hl = cu->keys[k].hr = HANDLE_AUTO_CLAMPED;
        fcurve_handles_recalc(cu);
    }
    act->revision++;
    if (frames_before) *frames_before = total;
    free(v), free(tol), free(group), free(keep), free(stack), free(tmp);
    return kept;
}

bool mwx_apply(Scene* s, const MwMotion* body, const MwFace* face, const MwxApplyOptions* o, MwxApplyReport* rep, char* err,
               size_t cap) {
    MwxApplyReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    rep->skeleton_object = rep->layer = rep->polish_layer = -1;
    MwxTarget bt[64], ft[64];
    int nb = mwx_targets(s, bt, 64), nf = mwx_face_targets(s, ft, 64);
    bool use_body = body && body->frames > 1 && o->body_target >= 0 && o->body_target < nb;
    bool has_face = face && face->frames > 1 && face->fr;
    bool use_face = has_face && o->face_target >= 0 && o->face_target < nf;
    // the new skeleton has the 52 ARKit keys: with no face destination chosen the face goes on it too
    bool face_on_new = has_face && !use_face && use_body && bt[o->body_target].kind == MWX_TARGET_NEW_SKELETON;
    if (!use_body && !use_face) {
        snprintf(err, cap, "%s", TR("Escolha onde pôr o corpo ou o rosto."));
        return false;
    }
    if (!(s->fps > 0.0f)) s->fps = 24.0f;
    MrtClip clip;
    if (!make_clip(use_body ? body : NULL, use_face || face_on_new ? face : NULL, o->fingers, &clip)) {
        mrt_clip_free(&clip);
        snprintf(err, cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    int body_obj = -1;
    if (use_body && bt[o->body_target].kind == MWX_TARGET_NEW_SKELETON) {
        MrtRig rig;
        char rerr[160] = "";
        if (!mrt_rig_build(s, &clip.profile, clip.has_hand[0] ? &clip.hand_model[0] : NULL, MRT_RIG_ALL, v3(0, 0, 0), NULL,
                           &rig, rerr, sizeof rerr)) {
            mrt_clip_free(&clip);
            snprintf(err, cap, "%s (%s)", TR("Não deu para criar o esqueleto do mocap."), rerr);
            return false;
        }
        body_obj = rig.arm;
        rep->skeleton_object = rig.arm;
    } else if (use_body) {
        body_obj = bt[o->body_target].object;
        if (!mwx_prepare_character(s, body_obj)) { // a rig just opened: its character definition now
            mrt_clip_free(&clip);
            snprintf(err, cap, "%s", TR("Não deu para preparar o personagem (definição de personagem)."));
            return false;
        }
    }
    int face_obj = use_face ? ft[o->face_target].object : face_on_new ? body_obj : -1;
    const char* lname = o->layer_name[0] ? o->layer_name : "Mocap";
    int frames = 0;
    char why[160] = "";
    // one character for both, or the body and the face each on its own
    for (int pass = 0; pass < 2; pass++) {
        int obj = pass == 0 ? body_obj : face_obj;
        if (obj < 0 || (pass == 1 && face_obj == body_obj)) continue;
        MrtProfile prof;
        mrt_profile_for(s, obj, &prof);
        prof.hands = prof.hands && o->fingers;
        // the hands where the video's arm turns put them: reaching for the video's hand places (off in depth from one
        // camera) bent the character's spine and neck over (the feet keep their contacts by IK)
        prof.params.hands = RTH_FK;
        if (pass == 0 && face_obj != body_obj) prof.face = false;
        if (pass == 1) prof.body = false, prof.hands = false;
        MrtApplyArgs a;
        memset(&a, 0, sizeof a);
        a.character = obj;
        a.frame_start = o->frame_start;
        a.layer_name = lname;
        a.profile = &prof;
        a.source_rig = -1;
        MrtReport r;
        int got = mrt_apply(s, &clip, &a, &r);
        if (got <= 0) {
            snprintf(why, sizeof why, "%s", r.error);
            continue;
        }
        if (frames < got) frames = got;
        if (rep->layer < 0) rep->layer = r.layer;
        rep->body_keys += r.rt.bones_keyed;
        rep->face_keys += r.face_keys;
    }
    mrt_clip_free(&clip);
    if (frames <= 0) {
        snprintf(err, cap, "%s%s%s", TR("Nada foi aplicado."), why[0] ? " " : "", why);
        return false;
    }
    rep->frames = frames;
    for (int k = 0; k < 2 && rep->layer >= 0; k++) { // the quaternions continuous (editable between keys) in any case
        int ob = k ? face_obj : body_obj;
        Action* act = ob >= 0 ? anim_object_action(s, ob, rep->layer, false) : NULL;
        if (act) quat_continuity(act), act->revision++;
    }
    if (o->reduce_keys && rep->layer >= 0) { // the character's key frames: one set for the body and the face
        int objs[2] = { body_obj, face_obj != body_obj ? face_obj : -1 };
        for (int k = 0; k < 2; k++) {
            int before = 0, kept = reduce_layer(s, objs[k], rep->layer, &before);
            if (kept > 0) rep->key_frames += kept, rep->key_frames_before += before;
        }
    }
    if (o->polish_layer && rep->layer >= 0) { // the animator's layer above: empty, additive, the active one
        char nm[96];
        snprintf(nm, sizeof nm, "%s %s", s->layers[rep->layer].name, TR("ajustes"));
        int pl = anim_layer_add(s, nm, LAYER_ADDITIVE);
        if (pl >= 0) {
            int objs[2] = { body_obj, face_obj };
            for (int k = 0; k < 2; k++)
                if (objs[k] >= 0) anim_object_action(s, objs[k], pl, true); // the character is a member of it
            rep->polish_layer = pl;
        }
    }
    snprintf(rep->message, sizeof rep->message, TR("%d quadros na camada \"%s\": %s%s%s."), frames,
             rep->layer >= 0 ? s->layers[rep->layer].name : lname, body_obj >= 0 ? s->objects[body_obj].name : "",
             body_obj >= 0 && face_obj >= 0 && face_obj != body_obj ? " + " : "",
             face_obj >= 0 && face_obj != body_obj ? s->objects[face_obj].name : "");
    return true;
}
