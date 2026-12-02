// The Retarget window's work without the window (retarget_job.h, plan RG item RG7).
#include "retarget_job.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "pose_ref.h"
#include "retarget_face.h"
#include "pose_rigout.h"
#include "rig.h"
#include "skeleton_lib.h"

static const char* const BAKE_TO_NAME[RTJ_BAKE_COUNT] = { N_("Ação nova"), N_("Camada nova") };
const char* rtjob_bake_to_name(int b) { return b >= 0 && b < RTJ_BAKE_COUNT ? BAKE_TO_NAME[b] : BAKE_TO_NAME[0]; }

static const char* const STATE_NAME[RTJ_ROLE_STATE_COUNT] = { N_("Sem osso (não precisa)"), N_("Mapeado"), N_("Em dúvida"), N_("Faltando") };
const char* rtjob_role_state_name(int st) { return st >= 0 && st < RTJ_ROLE_STATE_COUNT ? STATE_NAME[st] : STATE_NAME[0]; }

#define RTJ_COL(r, g, b) ((uint32_t)(r) | (uint32_t)(g) << 8 | (uint32_t)(b) << 16 | 0xFF000000u)
uint32_t rtjob_role_color(int st) {
    switch (st) {
    case RTJ_ROLE_OK: return RTJ_COL(90, 200, 110);      // the correspondence screen's green
    case RTJ_ROLE_DOUBT: return RTJ_COL(235, 195, 70);   // yellow
    case RTJ_ROLE_MISSING: return RTJ_COL(225, 80, 80);  // red
    default: return RTJ_COL(110, 110, 118);              // grey
    }
}

void rtjob_init(RetargetJob* j) {
    memset(j, 0, sizeof *j);
    j->src = j->dst = -1;
    retarget_params_default(&j->params);
    j->frame_start = 1, j->frame_end = 1, j->step = 1;
    j->bake_to = RTJ_BAKE_NEW_ACTION;
    poserig_setup_init(&j->rig);
}

static Armature* arm_of(Scene* s, int o) { return s && o >= 0 && o < s->object_count ? object_armature(s, &s->objects[o]) : NULL; }
static const Armature* arm_of_c(const Scene* s, int o) { return s && o >= 0 && o < s->object_count ? object_armature_c(s, &s->objects[o]) : NULL; }
static bool has_hips(const Armature* a) { return a && a->charmap && charmap_bone(a, a->charmap, CR_HIPS) >= 0; }

bool rtjob_skin_bones_ex(const Scene* s, int object, unsigned char* out, bool hung) {
    const Armature* a = arm_of_c(s, object);
    if (!a || !out) return false;
    memset(out, 0, (size_t)a->bone_count);
    int used = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        // a mesh hung from a bone (Bone parenting: an animatronic's rigid parts, the user's FNAF Withereds have 282 of
        // them and weights only on the wires) is that bone's skin too: without it the map saw only the wires, no hips
        if (hung && o->parent == object && o->parent_type == PARENT_BONE && o->parent_bone[0]) {
            int b = armature_find_bone(a, o->parent_bone);
            if (b >= 0 && !out[b]) out[b] = 2, used++; // 2: hung parts (their bones' parents join below)
        }
        if (o->type != OBJ_MESH || o->mesh < 0 || !(o->deform_armature == object || (o->parent == object && o->deform_modifier))) continue;
        const Mesh* me = &s->meshes[o->mesh];
        for (int g = 0; g < me->vgroup_count; g++) {
            int b = armature_find_bone(a, me->vgroups[g].name);
            if (b < 0 || out[b] || !me->vgroups[g].w) continue;
            for (uint32_t v = 0; v < me->vert_count; v++)
                if (me->vgroups[g].w[v] > 1e-4f) {
                    out[b] = 1, used++;
                    break;
                }
        }
    }
    // the bones above hung parts carry them (a spine bone with no part of its own between the pelvis and the chest):
    // the deforming ancestors of a bone with hung parts are skin too
    for (int b = 0; b < a->bone_count; b++) {
        if (out[b] != 2) continue;
        for (int p = a->bones[b].parent, guard = 0; p >= 0 && guard < a->bone_count; p = a->bones[p].parent, guard++)
            if (!out[p] && a->bones[p].deform) out[p] = 1, used++;
    }
    // and by symmetry: a .R bone with parts and its .L partner without (the user's Withered Freddy: a part on the right
    // shin only, the left leg read as a shin alone)
    if (hung)
        for (int b = 0; b < a->bone_count; b++) {
            if (!out[b]) continue;
            char other[TL_BONE_NAME_LEN];
            bone_mirror_name(a->bones[b].name, other, sizeof other);
            int m = strcmp(other, a->bones[b].name) ? armature_find_bone(a, other) : -1;
            if (m >= 0 && !out[m] && a->bones[m].deform) out[m] = 1, used++;
        }
    for (int b = 0; b < a->bone_count; b++) out[b] = out[b] ? 1 : 0;
    // the file's own flags say more when they already tell the skin apart, or when nothing (or everything) is skinned
    int flagged = 0;
    for (int b = 0; b < a->bone_count; b++) flagged += a->bones[b].deform;
    return used >= 5 && used < a->bone_count && flagged == a->bone_count;
}

bool rtjob_skin_bones(const Scene* s, int object, unsigned char* out) { return rtjob_skin_bones_ex(s, object, out, false); }

// How good a map is: hips, then fewer main roles missing (more roles alone do not count: a reading of every bone finds
// controls too, c_spine_01.x of an Auto-Rig Pro FBX in place of its spine_01.x)
static int map_score(const Armature* a, const CharMap* m) {
    if (!m || charmap_bone(a, m, CR_HIPS) < 0) return -1000000;
    return -charmap_missing_main(m, NULL, 0);
}

// A Y-up file imported without its axes turned (Woody, from Maya: the object turned 90 degrees about X stands the
// character up): the analyzer reads the rest pose with Z up and X to the side, so it gets a copy of the bones in the
// object's orientation. NULL when the object's Z is up already (most rigs: they are read as they are).
static Armature* upright_copy(const Scene* s, int object, const Armature* a) {
    mat4 w = object_matrix(&s->objects[object]);
    vec3 ax[3];
    for (int k = 0; k < 3; k++) ax[k] = v3_norm(v3(w.m[4 * k], w.m[4 * k + 1], w.m[4 * k + 2]));
    if (fabsf(ax[1].z) < 0.9f) return NULL; // only when the object's Y is the world's vertical
    Armature* c = malloc(sizeof *c);
    Bone* bones = c ? malloc((size_t)a->bone_count * sizeof *bones) : NULL;
    if (!bones) {
        free(c);
        return NULL;
    }
    *c = *a;
    memcpy(bones, a->bones, (size_t)a->bone_count * sizeof *bones);
    for (int b = 0; b < a->bone_count; b++) {
        vec3 h = bones[b].head, t = bones[b].tail;
        bones[b].head = v3_add(v3_add(v3_scale(ax[0], h.x), v3_scale(ax[1], h.y)), v3_scale(ax[2], h.z));
        bones[b].tail = v3_add(v3_add(v3_scale(ax[0], t.x), v3_scale(ax[1], t.y)), v3_scale(ax[2], t.z));
    }
    c->bones = bones;
    return c;
}

bool rtjob_analyze(Scene* s, int object, const CharMap* hints, CharMap* out, CharAnalysis* rep) {
    Armature* a = arm_of(s, object);
    if (!a || !out) return false;
    Armature* up = upright_copy(s, object, a);
    const Armature* look = up ? up : a;
    // three readings of the skin: the weights with the parts hung from bones (an animatronic of rigid parts), the
    // weights alone, none (every bone): the best map of them (the user's FNAF rigs: the Withereds map only with the hung
    // parts, the Puppet only without)
    unsigned char* skin[2] = { malloc((size_t)a->bone_count + 1), malloc((size_t)a->bone_count + 1) };
    bool use[2] = { skin[0] && rtjob_skin_bones_ex(s, object, skin[0], true), skin[1] && rtjob_skin_bones_ex(s, object, skin[1], false) };
    CharMap* cand = charmap_new();
    int best = -1000001;
    bool any = false;
    // in this order, a later one only when it is better: the weights alone (the reading the map always had), the hung
    // parts, every bone
    static const int order[3] = { 1, 0, 2 };
    for (int q = 0; q < 3 && cand; q++) {
        int k = order[q];
        if (k < 2 && !use[k]) continue;
        if (k == 0 && use[1] && memcmp(skin[0], skin[1], (size_t)a->bone_count) == 0) continue; // the same reading
        CharAnalysis r;
        memset(&r, 0, sizeof r);
        charmap_clear(cand);
        if (!charmap_analyze_ex(look, hints, k < 2 ? skin[k] : NULL, cand, &r)) continue;
        int sc = map_score(a, cand);
        if (sc > best) {
            best = sc;
            *out = *cand;
            if (rep) *rep = r;
            any = true;
        }
    }
    charmap_free(cand);
    free(skin[0]), free(skin[1]);
    if (up) free(up->bones), free(up);
    return any;
}

bool rtjob_map_armature(Scene* s, int object, int* how) {
    int local;
    if (!how) how = &local;
    *how = -1;
    Armature* a = arm_of(s, object);
    if (!a || a->bone_count <= 0) return false;
    if (has_hips(a) && charmap_missing_main(a->charmap, NULL, 0) == 0) {
        *how = 0;
        return true;
    }
    // a map with main roles missing (one an older analyzer made and the file kept): analyzed again, the roles picked by
    // hand kept, and taken when it finds more
    if (has_hips(a)) {
        armature_update(a);
        CharMap* again = charmap_new();
        CharAnalysis rep;
        if (again && rtjob_analyze(s, object, a->charmap, again, &rep) && charmap_bone(a, again, CR_HIPS) >= 0 &&
            charmap_missing_main(again, NULL, 0) < charmap_missing_main(a->charmap, NULL, 0)) {
            charpose_update(a, again);
            *a->charmap = *again;
            *how = 2;
        } else *how = 0;
        charmap_free(again);
        return true;
    }
    armature_update(a);
    CharMap* found = charmap_new();
    if (!found) return false;
    int known = skellib_detect(a);
    if (known >= 0 && skellib_map(known, a, found) > 0) *how = 1;
    else {
        CharAnalysis rep;
        if (rtjob_analyze(s, object, a->charmap, found, &rep)) {
            charpose_update(a, found);
            *how = 2;
        }
    }
    CharMap* m = *how > 0 ? armature_charmap_ensure(a) : NULL;
    if (m) *m = *found;
    charmap_free(found);
    return has_hips(a);
}

// Each FCurve of the object's actions on every layer (action -1), or of one action.
static bool range_of_action(const Action* act, float* lo, float* hi) {
    bool any = false;
    for (int c = 0; act && c < act->curve_count; c++) {
        const FCurve* fc = &act->curves[c];
        if (fc->count <= 0 || fc->channel == CH_PROP) continue; // the contacts' curves and other properties say nothing of the clip
        *lo = fminf(*lo, fc->keys[0].frame), *hi = fmaxf(*hi, fc->keys[fc->count - 1].frame);
        any = true;
    }
    return any;
}

bool rtjob_clip_range(const Scene* s, int object, int action, int* first, int* last) {
    if (!s || object < 0 || object >= s->object_count) return false;
    float lo = 1e30f, hi = -1e30f;
    bool any = false;
    if (action >= 0) any = range_of_action(scene_action_c(s, action), &lo, &hi);
    else
        for (int l = 0; l < s->layer_count && l < TL_MAX_ANIM_LAYERS; l++) {
            int ai = s->objects[object].layer_action[l];
            if (ai >= 0) any |= range_of_action(scene_action_c(s, ai), &lo, &hi);
        }
    if (!any) return false;
    if (first) *first = (int)floorf(lo + 0.5f);
    if (last) *last = (int)floorf(hi + 0.5f);
    return true;
}

static bool prop_number(const Scene* s, int object, const char* name, float* v) {
    int p = rig_prop_find(s, object, "", name);
    if (p < 0) return false;
    if (v) *v = s->rig.props[p].value;
    return true;
}

static void rest_name(const Armature* a, char* out, size_t cap) {
    const CharMap* m = a ? a->charmap : NULL;
    const char* r = !m ? "" : m->rest_pose == CRP_T ? "T" : m->rest_pose == CRP_A ? "A" : m->rest_pose == CRP_OTHER ? "other" : "";
    snprintf(out, cap, "%s", r);
}

bool rtjob_set_source(RetargetJob* j, Scene* s, int object) {
    if (object < 0) {
        j->src = -1;
        j->rgbmocap = j->reference_frame = false;
        j->params.source_rest_neutral = false;
        j->rest_src[0] = 0;
        return true;
    }
    if (!arm_of(s, object) || !rtjob_map_armature(s, object, NULL)) return false;
    j->src = object;
    if (j->dst == object) j->dst = -1;
    // an RGB MoCap FBX (RG6): its rest is the neutral of the person, its first key may be that rest
    float ref = 0.0f;
    j->rgbmocap = rig_prop_find(s, object, "", "rgbmocap_skeleton") >= 0;
    j->reference_frame = j->rgbmocap && prop_number(s, object, "rgbmocap_reference_frame", &ref) && ref > 0.5f;
    j->params.source_rest_neutral = j->rgbmocap;
    int first, last;
    if (rtjob_clip_range(s, object, -1, &first, &last)) {
        if (j->reference_frame && last > first) first++;
        j->frame_start = first, j->frame_end = last;
    } else j->frame_start = s->frame_start, j->frame_end = s->frame_end;
    if (j->step < 1) j->step = 1;
    rest_name(arm_of(s, object), j->rest_src, sizeof j->rest_src);
    return true;
}

int rtjob_driver(const Scene* s, int object) {
    const Armature* a = arm_of_c(s, object);
    if (!a || a->bone_count <= 0) return -1;
    // the other armature most of the bones copy themselves from (Copy Transforms / Rotation / Location, Child Of)
    int best = -1, best_count = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (i == object || !arm_of_c(s, i)) continue;
        int count = 0;
        for (int b = 0; b < a->bone_count; b++) {
            bool driven = false;
            for (int k = 0; k < a->bones[b].con_count && !driven; k++) {
                const BoneConstraint* c = &a->bones[b].cons[k];
                bool copy = c->type == CON_COPY_TRANSFORMS || c->type == CON_COPY_ROTATION || c->type == CON_COPY_LOCATION || c->type == CON_CHILD_OF;
                driven = copy && c->enabled && c->influence > 0.5f && c->target_obj[0] && strcmp(c->target_obj, s->objects[i].name) == 0;
            }
            count += driven;
        }
        if (count > best_count) best_count = count, best = i;
    }
    return best_count * 2 >= a->bone_count && best_count >= 3 ? best : -1;
}

bool rtjob_set_target(RetargetJob* j, Scene* s, int object) {
    if (object < 0) {
        j->dst = -1;
        j->rest_dst[0] = 0;
        return true;
    }
    // an armature that copies itself from another (a game rig's skin skeleton following the animator's rig): the motion
    // goes to the one that drives it, else nothing would move
    int driver = rtjob_driver(s, object);
    if (driver >= 0 && driver != j->src) object = driver;
    if (!arm_of(s, object) || !rtjob_map_armature(s, object, NULL)) return false;
    if (j->dst != object) poserig_setup_init(&j->rig); // "Configurar rig" is a rig's (a profile that fits brings it back)
    j->dst = object;
    if (j->src == object) j->src = -1;
    // The rig's IK off by default (the user's choice, 20/11/2026): the bake (and the preview) switch the limbs in IK to FK,
    // so every joint takes the motion and no pole flips the knee; "Usar o IK do rig" turns it back on (a profile keeps it)
    j->rig_to_fk = true;
    rest_name(arm_of(s, object), j->rest_dst, sizeof j->rest_dst);
    return true;
}

bool rtjob_ready(const RetargetJob* j, const Scene* s) {
    return j && j->src >= 0 && j->dst >= 0 && j->src != j->dst && has_hips(arm_of_c(s, j->src)) && has_hips(arm_of_c(s, j->dst));
}

static bool skinned(const Scene* s, int object) {
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type == OBJ_MESH && (o->deform_armature == object || (o->parent == object && o->deform_modifier))) return true;
    }
    return false;
}

static bool bone_keys(const Scene* s, int object) {
    for (int l = 0; l < s->layer_count && l < TL_MAX_ANIM_LAYERS; l++) {
        const Action* act = scene_action_c(s, s->objects[object].layer_action[l]);
        for (int c = 0; act && c < act->curve_count; c++)
            if (act->curves[c].bone[0] && act->curves[c].count > 1) return true;
    }
    return false;
}

static bool capture_skeleton(int lib) {
    return lib == SKL_SOMA30 || lib == SKL_SMPL || lib == SKL_SMPLX || lib == SKL_CMU || lib == SKL_RGBMOCAP52 || lib == SKL_SOMA77;
}

bool rtjob_is_mocap_clip(const Scene* s, int object) {
    const Armature* a = arm_of_c(s, object);
    if (!a) return false;
    if (rig_prop_find(s, object, "", "rgbmocap_skeleton") >= 0) return true;
    return bone_keys(s, object) && !skinned(s, object);
}

int rtjob_suggest_target(const Scene* s, int src) {
    int best = -1;
    float best_score = -1.0f;
    for (int i = 0; i < s->object_count; i++) {
        const Armature* a = i != src ? arm_of_c(s, i) : NULL;
        if (!a || a->bone_count < 3) continue;
        float score = 0.0f;
        if (skinned(s, i)) score += 4.0f;
        if (rig_prop_find(s, i, "", "rgbmocap_skeleton") < 0 && !capture_skeleton(skellib_detect(a))) score += 2.0f;
        if (has_hips(a)) score += 1.0f;
        if (i == s->active) score += 0.5f;
        if (score > best_score) best_score = score, best = i;
    }
    int driver = best >= 0 ? rtjob_driver(s, best) : -1; // the animator's rig that the skin skeleton follows
    return driver >= 0 && driver != src ? driver : best;
}

int rtjob_role_state(const Scene* s, int object, int other, int role) {
    if (role <= CR_NONE || role >= CR_COUNT) return RTJ_ROLE_UNUSED;
    const Armature* a = arm_of_c(s, object);
    const Armature* b = arm_of_c(s, other);
    bool has = a && a->charmap && charmap_bone(a, a->charmap, role) >= 0;
    bool other_has = b && b->charmap && charmap_bone(b, b->charmap, role) >= 0;
    if (has) return charmap_confidence_level(a->charmap, role) >= 2 ? RTJ_ROLE_OK : RTJ_ROLE_DOUBT;
    // the root and the twist bones are never needed: the retarget does without them
    if (role == CR_ROOT || charrole_is_twist(role)) return RTJ_ROLE_UNUSED;
    return charrole_main(role) || other_has ? RTJ_ROLE_MISSING : RTJ_ROLE_UNUSED;
}

void rtjob_role_counts(const Scene* s, int object, int other, int* counts) {
    memset(counts, 0, sizeof(int) * RTJ_ROLE_STATE_COUNT);
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) counts[rtjob_role_state(s, object, other, r)]++;
}

int rtjob_source_actions(const Scene* s, int object, int* out, int cap) {
    const Armature* a = arm_of_c(s, object);
    if (!a) return 0;
    int n = 0;
    for (int i = 0; i < s->action_cap; i++) {
        const Action* act = scene_action_c(s, i);
        if (!act) continue;
        int bone = 0, ours = 0;
        for (int c = 0; c < act->curve_count; c++) {
            if (!act->curves[c].bone[0]) continue;
            bone++;
            if (armature_find_bone(a, act->curves[c].bone) >= 0) ours++;
        }
        if (bone == 0 || ours * 2 < bone) continue;
        if (out && n < cap) out[n] = i;
        n++;
    }
    return n;
}

void rtjob_set_offset(RetargetJob* j, int role, float x, float y, float z) {
    if (role <= CR_NONE || role >= CR_COUNT) return;
    j->params.role_offset[role][0] = x, j->params.role_offset[role][1] = y, j->params.role_offset[role][2] = z;
}
bool rtjob_has_offset(const RetargetJob* j, int role) {
    if (role <= CR_NONE || role >= CR_COUNT) return false;
    const float* e = j->params.role_offset[role];
    return fabsf(e[0]) > 1e-4f || fabsf(e[1]) > 1e-4f || fabsf(e[2]) > 1e-4f;
}
void rtjob_clear_offsets(RetargetJob* j) { memset(j->params.role_offset, 0, sizeof j->params.role_offset); }

// The name of the source's clip: its base action's, else the object's.
static void clip_name(const Scene* s, int object, int action, char* out, size_t cap) {
    const Action* act = scene_action_c(s, action >= 0 ? action : s->objects[object].layer_action[0]);
    snprintf(out, cap, "%s", act && act->name[0] ? act->name : s->objects[object].name);
}

static RtfBakeReport g_face_bake;
const RtfBakeReport* rtjob_last_face_bake(void) { return &g_face_bake; }

// A face alone (no body ready): its keys on a new layer, or into new actions of the face's objects
static int bake_face_only(const RetargetJob* j, Scene* s, int bake_to, int first, int last, const char* clip, RetargetReport* rep, int* out_layer) {
    if (rep) memset(rep, 0, sizeof *rep);
    int layer = -1;
    if (bake_to == RTJ_BAKE_NEW_LAYER) {
        char lname[TL_LAYER_NAME_LEN];
        snprintf(lname, sizeof lname, "Retarget: %s", clip && clip[0] ? clip : "Rosto");
        layer = anim_layer_add(s, lname, LAYER_OVERRIDE);
        if (layer < 0) return 0;
    }
    int frames = rtface_bake(j->face, s, first, last, j->step, layer, bake_to != RTJ_BAKE_NEW_LAYER, false, clip, &g_face_bake);
    if (!frames && layer >= 0) anim_layer_remove(s, layer);
    if (out_layer) *out_layer = frames && layer >= 0 ? layer : -1;
    if (rep) rep->frames = frames;
    return frames;
}

static int bake_one(const RetargetJob* j, Scene* s, int bake_to, int first, int last, const char* clip, const unsigned char* contacts, int contact_first,
                    int contact_count, RetargetReport* rep, int* out_layer, int* out_action) {
    if (out_layer) *out_layer = -1;
    if (out_action) *out_action = -1;
    memset(&g_face_bake, 0, sizeof g_face_bake);
    bool face = j && j->face && rtface_ready(j->face, s);
    if (!rtjob_ready(j, s)) return face && last >= first ? bake_face_only(j, s, bake_to, first, last, clip, rep, out_layer) : 0;
    if (last < first) return 0;
    Object* dobj = &s->objects[j->dst];
    int layer = -1, action = -1, had = dobj->layer_action[0];
    char name[TL_ACTION_NAME_LEN + TL_LAYER_NAME_LEN];
    if (bake_to == RTJ_BAKE_NEW_LAYER) {
        char lname[TL_LAYER_NAME_LEN];
        snprintf(lname, sizeof lname, "Retarget: %s", s->objects[j->src].name);
        layer = anim_layer_add(s, lname, LAYER_OVERRIDE);
        if (layer < 0) return 0;
    } else {
        snprintf(name, sizeof name, "%s: %s", dobj->name, clip);
        action = scene_add_action(s, name);
        if (action < 0) return 0;
        dobj = &s->objects[j->dst];
        dobj->layer_action[0] = action;
        layer = 0;
    }
    RetargetBakeArgs args;
    memset(&args, 0, sizeof args);
    args.src_object = j->src, args.dst_object = j->dst;
    args.frame_start = first, args.frame_end = last, args.step = j->step < 1 ? 1 : j->step;
    args.layer = layer;
    args.params = j->params;
    args.rig_to_fk = j->rig_to_fk;
    args.rig_setup = &j->rig;
    args.contacts = contacts, args.contact_first = contact_first, args.contact_count = contact_count;
    int frames = retarget_bake(s, &args, rep);
    if (!frames) {
        if (bake_to == RTJ_BAKE_NEW_LAYER) anim_layer_remove(s, layer);
        else {
            s->objects[j->dst].layer_action[0] = had;
            scene_remove_action(s, action);
        }
        return 0;
    }
    // the face on the same layer / action as the body (its meshes into new actions of their own)
    if (face) rtface_bake(j->face, s, first, last, j->step, layer, bake_to == RTJ_BAKE_NEW_ACTION, j->face->fi.arm == j->dst, clip, &g_face_bake);
    if (out_layer) *out_layer = bake_to == RTJ_BAKE_NEW_LAYER ? layer : -1;
    if (out_action) *out_action = bake_to == RTJ_BAKE_NEW_ACTION ? action : -1;
    return frames;
}

int rtjob_bake(const RetargetJob* j, Scene* s, const unsigned char* contacts, int contact_first, int contact_count, RetargetReport* rep,
               int* out_layer, int* out_action) {
    if (!j || !s) return 0;
    bool face = j->face && rtface_ready(j->face, s);
    if (!rtjob_ready(j, s) && !face) return 0;
    char clip[TL_ACTION_NAME_LEN];
    if (j->src >= 0 && j->src < s->object_count) clip_name(s, j->src, -1, clip, sizeof clip);
    else snprintf(clip, sizeof clip, "%s", j->face->src_label[0] ? j->face->src_label : "Rosto");
    return bake_one(j, s, j->bake_to, j->frame_start, j->frame_end, clip, contacts, contact_first, contact_count, rep, out_layer, out_action);
}

int rtjob_bake_batch(const RetargetJob* job, Scene* s, const int* actions, int count, int* out_actions, RetargetReport* last) {
    if (!job || !s || !rtjob_ready(job, s)) return 0;
    RetargetJob body = *job; // the face is one take: not put on every clip
    body.face = NULL;
    const RetargetJob* j = &body;
    int had = s->objects[j->src].layer_action[0], done = 0;
    for (int k = 0; k < count; k++) {
        if (out_actions) out_actions[k] = -1;
        int a = actions[k], lo, hi;
        if (!scene_action_c(s, a) || !rtjob_clip_range(s, j->src, a, &lo, &hi)) continue;
        if (j->reference_frame && hi > lo) lo++;
        s->objects[j->src].layer_action[0] = a;
        char clip[TL_ACTION_NAME_LEN];
        clip_name(s, j->src, a, clip, sizeof clip);
        RetargetReport rep;
        int out = -1;
        if (bake_one(j, s, RTJ_BAKE_NEW_ACTION, lo, hi, clip, NULL, 0, 0, &rep, NULL, &out)) {
            done++;
            if (out_actions) out_actions[k] = out;
            if (last) *last = rep;
        }
    }
    s->objects[j->src].layer_action[0] = had;
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return done;
}
