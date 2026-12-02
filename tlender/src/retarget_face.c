// The face in the Retarget window (retarget_face.h, onda RG 3).
#include "retarget_face.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature.h"
#include "face_rig.h"
#include "i18n.h"
#include "retarget_job.h"
#include "rig.h"
#include "scene.h"
#include "shapekey.h"

static const char* const SRC_NAME[RTF_SRC_COUNT] = { N_("Nenhuma"), N_("Arquivo (.txt / .csv)"), N_("Rastreio da aba Mocap"),
                                                      N_("Malha com shape keys ARKit") };
const char* rtface_source_name(int k) { return k >= 0 && k < RTF_SRC_COUNT ? SRC_NAME[k] : SRC_NAME[0]; }

static const char* const GROUP_NAME[RTF_G_COUNT] = { N_("Olhos"), N_("Sobrancelhas"), N_("Boca"), N_("Mandíbula"), N_("Bochechas"), N_("Nariz"),
                                                      N_("Língua") };
const char* rtface_group_name(int g) { return g >= 0 && g < RTF_G_COUNT ? GROUP_NAME[g] : GROUP_NAME[0]; }

int rtface_expr_group(int expr) {
    if (expr >= MRT_EXPR_ARKIT) return RTF_G_COUNT;
    const char* n = expr >= 0 && expr < FACE_ARKIT_COUNT ? face_arkit_name(expr) : "";
    if (!strncmp(n, "eye", 3)) return RTF_G_EYES;
    if (!strncmp(n, "brow", 4)) return RTF_G_BROWS;
    if (!strncmp(n, "jaw", 3)) return RTF_G_JAW;
    if (!strncmp(n, "cheek", 5)) return RTF_G_CHEEKS;
    if (!strncmp(n, "nose", 4)) return RTF_G_NOSE;
    if (!strncmp(n, "tongue", 6)) return RTF_G_TONGUE;
    return RTF_G_MOUTH;
}

static const char* const STATE_NAME[RTF_EXPR_STATE_COUNT] = { N_("Sem alvo"), N_("Ligada"), N_("Sugerida") };
const char* rtface_expr_state_name(int st) { return st >= 0 && st < RTF_EXPR_STATE_COUNT ? STATE_NAME[st] : STATE_NAME[0]; }
uint32_t rtface_expr_color(int st) {
    switch (st) {
    case RTF_EXPR_OK: return rtjob_role_color(RTJ_ROLE_OK);
    case RTF_EXPR_SUGGESTED: return rtjob_role_color(RTJ_ROLE_DOUBT);
    default: return rtjob_role_color(RTJ_ROLE_UNUSED);
    }
}

// --- Life ------------------------------------------------------------------------------------------------------------
void rtface_init(RtFace* f) {
    memset(f, 0, sizeof *f);
    f->src_mesh = -1, f->dst = -1, f->fi.arm = -1;
    f->prof = calloc(1, sizeof *f->prof);
    if (f->prof) {
        mrt_profile_default(f->prof);
        f->prof->face_mode = MRT_FMODE_MAP;
    }
}

static void snap_drop(RtFace* f) {
    free(f->snap_keys);
    free(f->snap_bones);
    f->snap_keys = NULL, f->snap_bones = NULL;
    f->snap_count = f->snap_bone_count = 0;
    f->snap = false;
}

void rtface_dirty(RtFace* f) {
    if (!f) return;
    mrt_face_free(f->applier);
    f->applier = NULL;
}

void rtface_clear_source(RtFace* f) {
    if (f->has_anim) faceanim_free(&f->anim);
    memset(&f->anim, 0, sizeof f->anim);
    f->has_anim = false;
    free(f->frame_of), free(f->row_of);
    f->frame_of = f->row_of = NULL;
    f->ns = 0;
    f->src_kind = RTF_SRC_NONE, f->src_mesh = -1, f->src_label[0] = 0;
}

void rtface_free(RtFace* f) {
    if (!f) return;
    rtface_clear_source(f);
    rtface_dirty(f);
    snap_drop(f);
    free(f->prof);
    free(f->fr);
    memset(f, 0, sizeof *f);
    f->src_mesh = f->dst = f->fi.arm = -1;
}

// --- The source ------------------------------------------------------------------------------------------------------
static int cmp_pair(const void* a, const void* b) {
    const int* x = a;
    const int* y = b;
    return x[0] != y[0] ? (x[0] < y[0] ? -1 : 1) : (x[1] < y[1] ? -1 : x[1] > y[1]);
}

// The rows with values by scene frame: faceanim_apply's rule (the file's frame + 1; a CSV or another frame rate by time)
static bool index_rows(RtFace* f) {
    const FaceAnim* a = &f->anim;
    int* pairs = malloc(sizeof(int) * 2 * (size_t)(a->count > 0 ? a->count : 1));
    if (!pairs) return false;
    float fps = f->anim_fps > 0.0f ? f->anim_fps : (a->fps > 0.0f ? a->fps : 30.0f);
    bool by_time = a->live_link || (a->fps > 0.0f && fabsf(a->fps - fps) > 1e-3f);
    int n = 0;
    for (int r = 0; r < a->count; r++) {
        if (!a->has[r] && !a->reference[r]) continue;
        pairs[2 * n] = (by_time ? (int)floor(a->seconds[r] * fps + 0.5) : a->frame[r]) + 1;
        pairs[2 * n + 1] = r;
        n++;
    }
    qsort(pairs, (size_t)n, sizeof(int) * 2, cmp_pair);
    free(f->frame_of), free(f->row_of);
    f->frame_of = malloc(sizeof(int) * (size_t)(n > 0 ? n : 1));
    f->row_of = malloc(sizeof(int) * (size_t)(n > 0 ? n : 1));
    if (!f->frame_of || !f->row_of) {
        free(pairs);
        return false;
    }
    for (int k = 0; k < n; k++) f->frame_of[k] = pairs[2 * k], f->row_of[k] = pairs[2 * k + 1];
    f->ns = n;
    free(pairs);
    return n > 0;
}

static const char* base_name(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

bool rtface_set_source_file(RtFace* f, const char* path, float scene_fps, char* err, size_t cap) {
    FaceAnim a;
    memset(&a, 0, sizeof a);
    if (!path || !faceanim_load(path, &a, err, cap)) return false;
    if (!rtface_set_source_anim(f, &a, scene_fps, RTF_SRC_FILE, base_name(path))) {
        faceanim_free(&a);
        snprintf(err, cap, "%s", TR("O arquivo não tem nenhum quadro com rosto."));
        return false;
    }
    return true;
}

bool rtface_set_source_anim(RtFace* f, FaceAnim* anim, float fps, int kind, const char* label) {
    rtface_clear_source(f);
    f->anim = *anim;
    memset(anim, 0, sizeof *anim);
    f->has_anim = true;
    f->anim_fps = fps;
    f->src_kind = kind;
    snprintf(f->src_label, sizeof f->src_label, "%s", label ? label : "");
    if (!index_rows(f)) {
        rtface_clear_source(f);
        return false;
    }
    return true;
}

int rtface_mesh_arkit_keys(const Scene* s, int o) {
    if (!s || o < 0 || o >= s->object_count || s->objects[o].type != OBJ_MESH || s->objects[o].mesh < 0) return 0;
    const Mesh* m = &s->meshes[s->objects[o].mesh];
    int n = 0;
    for (int k = 1; m->sk && k < m->sk->count; k++) n += mrt_face_arkit_of_name(m->sk->keys[k].name) >= 0;
    return n;
}

bool rtface_set_source_mesh(RtFace* f, const Scene* s, int o) {
    if (rtface_mesh_arkit_keys(s, o) <= 0) return false;
    rtface_clear_source(f);
    f->src_kind = RTF_SRC_MESH, f->src_mesh = o;
    snprintf(f->src_label, sizeof f->src_label, "%s", s->objects[o].name);
    return true;
}

bool rtface_has_source(const RtFace* f) {
    return f && ((f->src_kind == RTF_SRC_MESH && f->src_mesh >= 0) || ((f->src_kind == RTF_SRC_FILE || f->src_kind == RTF_SRC_MOCAP) && f->ns > 0));
}

bool rtface_sample(const RtFace* f, const Scene* s, int frame, float out[FACEANIM_CHANNELS]) {
    memset(out, 0, sizeof(float) * FACEANIM_CHANNELS);
    if (!rtface_has_source(f)) return false;
    if (f->src_kind == RTF_SRC_MESH) {
        if (f->src_mesh >= s->object_count || s->objects[f->src_mesh].type != OBJ_MESH || s->objects[f->src_mesh].mesh < 0) return false;
        const Mesh* m = &s->meshes[s->objects[f->src_mesh].mesh];
        bool any = false;
        for (int k = 1; m->sk && k < m->sk->count; k++) {
            int a = mrt_face_arkit_of_name(m->sk->keys[k].name);
            if (a < 0 || a >= FACEANIM_CHANNELS) continue;
            out[a] = m->sk->keys[k].value;
            any = true;
        }
        return any;
    }
    // the last row at or before the frame (binary search over the sorted frames)
    int lo = 0, hi = f->ns - 1, at = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->frame_of[mid] <= frame) at = mid, lo = mid + 1;
        else hi = mid - 1;
    }
    if (at < 0) return false;
    int r = f->row_of[at];
    if (f->anim.reference[r] && !f->anim.has[r]) return true; // the rest: all zero
    for (int c = 0; c < FACEANIM_CHANNELS; c++) out[c] = f->anim.value[r][c];
    return true;
}

bool rtface_source_range(const RtFace* f, const Scene* s, int* first, int* last) {
    if (!rtface_has_source(f)) return false;
    if (f->src_kind == RTF_SRC_MESH) { // its shape keys' curves, on every layer
        if (f->src_mesh >= s->object_count) return false;
        float lo = 1e30f, hi = -1e30f;
        for (int l = 0; l < s->layer_count && l < TL_MAX_ANIM_LAYERS; l++) {
            const Action* act = scene_action_c(s, s->objects[f->src_mesh].layer_action[l]);
            for (int c = 0; act && c < act->curve_count; c++) {
                const FCurve* fc = &act->curves[c];
                if (fc->count <= 0 || fc->channel != CH_PROP) continue;
                lo = fminf(lo, fc->keys[0].frame), hi = fmaxf(hi, fc->keys[fc->count - 1].frame);
            }
        }
        if (hi < lo) return false;
        *first = (int)floorf(lo + 0.5f), *last = (int)floorf(hi + 0.5f);
        return true;
    }
    *first = f->frame_of[0], *last = f->frame_of[f->ns - 1];
    return true;
}

// --- The target ------------------------------------------------------------------------------------------------------
bool rtface_set_target(RtFace* f, Scene* s, int object, bool keep_map) {
    rtface_dirty(f);
    if (f->snap) snap_drop(f);
    f->dst = -1;
    memset(&f->fi, 0, sizeof f->fi);
    f->fi.arm = -1;
    if (!keep_map && f->prof) f->prof->map_count = 0;
    if (object < 0 || object >= s->object_count || !mrt_face_detect(s, object, &f->fi)) return false;
    f->dst = object;
    bool face = f->fi.kind != MRT_FACE_NONE || f->fi.arkit_keys + f->fi.other_keys > 0;
    if (!keep_map && face) rtface_auto_map(f, s);
    return face;
}

// An eye aimed at a target by a constraint (Auto-Rig Pro's c_eye_target, Rigify's eyes, a game rig's look-at): turning
// it does nothing, the target moves instead. Each turn of the map on that eye becomes a move of its target, as far as
// the turn would take the gaze at the target's distance (yaw about Z: along X; pitch about X: along -Z).
static const BoneConstraint* aim_constraint(const Armature* a, int b) {
    for (int c = 0; c < a->bones[b].con_count; c++) {
        const BoneConstraint* k = &a->bones[b].cons[c];
        bool aim = k->type == CON_DAMPED_TRACK || k->type == CON_TRACK_TO || k->type == CON_LOCKED_TRACK || k->type == CON_IK;
        if (k->enabled && aim && k->influence > 0.5f && k->target[0] && armature_find_bone(a, k->target) >= 0) return k;
    }
    return NULL;
}

static void eyes_by_targets(RtFace* f, Scene* s) {
    Armature* a = f->fi.arm >= 0 ? object_armature(s, &s->objects[f->fi.arm]) : NULL;
    bool aimed[MRT_MAP_MAX] = { false }; // the entries made a move of an aim target here (not a face panel's slider)
    for (int i = 0; a && i < f->prof->map_count; i++) {
        MrtMapEntry* e = &f->prof->map[i];
        if (e->kind != MRT_FT_BONE_ROT || rtface_expr_group(e->src) != RTF_G_EYES || e->axis == 1) continue;
        int b = armature_find_bone(a, e->target);
        const BoneConstraint* k = b >= 0 ? aim_constraint(a, b) : NULL;
        int t = k ? armature_find_bone(a, k->target) : -1;
        float d = t >= 0 ? v3_len(v3_sub(a->bones[t].head, a->bones[b].head)) : 0.0f;
        if (t < 0 || d < 1e-3f) continue;
        float m = d * tanf(TL_DEG2RAD(e->amount));
        snprintf(e->target, sizeof e->target, "%s", a->bones[t].name);
        e->kind = MRT_FT_BONE_LOC;
        e->amount = e->axis == 2 ? m : -m;
        e->axis = e->axis == 2 ? 0 : 2;
        e->local = false;
        aimed[i] = true;
    }
    // both eyes aimed at one target (a single look-at control): each eye's share is half the move
    for (int i = 0; a && i < f->prof->map_count; i++) {
        MrtMapEntry* e = &f->prof->map[i];
        if (!aimed[i]) continue;
        const char* nm = face_arkit_name(e->src);
        bool left = strstr(nm, "Left") != NULL, shared = false;
        for (int q = 0; q < f->prof->map_count && !shared; q++) {
            const MrtMapEntry* o = &f->prof->map[q];
            shared = aimed[q] && strcmp(o->target, e->target) == 0 &&
                     (strstr(face_arkit_name(o->src), "Left") != NULL) != left;
        }
        if (shared && strcmp(e->target, f->fi.eye_bone[0]) != 0 && strcmp(e->target, f->fi.eye_bone[1]) != 0) e->amount *= 0.5f;
    }
}

int rtface_auto_map(RtFace* f, Scene* s) {
    if (!f->prof || f->dst < 0) return 0;
    rtface_dirty(f);
    float gain = f->prof->face_gain, smooth = f->prof->face_smooth;
    int n = mrt_face_auto_map(s, &f->fi, f->prof);
    eyes_by_targets(f, s);
    f->prof->face_mode = MRT_FMODE_MAP, f->prof->face_gain = gain, f->prof->face_smooth = smooth;
    return n;
}

bool rtface_has_target(const RtFace* f) { return f && f->dst >= 0; }

int rtface_target_keys(const RtFace* f, const Scene* s, const char** names, int cap) {
    int n = 0;
    for (int i = 0; f && i < f->fi.mesh_count; i++) {
        int o = f->fi.meshes[i];
        if (o < 0 || o >= s->object_count || s->objects[o].mesh < 0) continue;
        const Mesh* m = &s->meshes[s->objects[o].mesh];
        for (int k = 1; m->sk && k < m->sk->count; k++) {
            const char* nm = m->sk->keys[k].name;
            bool dup = shapekey_find(m, nm) != k; // the same name earlier on this mesh, or on an earlier one
            for (int q = 0; q < i && !dup; q++) {
                int qo = f->fi.meshes[q];
                dup = qo >= 0 && qo < s->object_count && s->objects[qo].mesh >= 0 && shapekey_find(&s->meshes[s->objects[qo].mesh], nm) > 0;
            }
            if (dup) continue;
            if (names && n < cap) names[n] = nm;
            n++;
        }
    }
    return n;
}

bool rtface_target_has_key(const RtFace* f, const Scene* s, const char* name) {
    for (int i = 0; f && name && i < f->fi.mesh_count; i++) {
        int o = f->fi.meshes[i];
        if (o >= 0 && o < s->object_count && s->objects[o].mesh >= 0 && shapekey_find(&s->meshes[s->objects[o].mesh], name) > 0) return true;
    }
    return false;
}

static const Armature* target_arm(const RtFace* f, const Scene* s) {
    return f && f->fi.arm >= 0 && f->fi.arm < s->object_count ? object_armature_c(s, &s->objects[f->fi.arm]) : NULL;
}

bool rtface_target_has_bone(const RtFace* f, const Scene* s, const char* name) {
    const Armature* a = target_arm(f, s);
    return a && name && armature_find_bone(a, name) >= 0;
}

static bool entry_found(const RtFace* f, const Scene* s, const MrtMapEntry* e) {
    if (!mrt_entry_moves(e)) return false; // an own expression's record or a route: nothing on the character
    return e->kind == MRT_FT_KEY ? rtface_target_has_key(f, s, e->target) : rtface_target_has_bone(f, s, e->target);
}

// --- The map ---------------------------------------------------------------------------------------------------------
int rtface_expr_state(const RtFace* f, const Scene* s, int expr) {
    if (!f || !f->prof) return RTF_EXPR_NONE;
    bool any = false, sure = false;
    for (int i = 0; i < f->prof->map_count; i++) {
        const MrtMapEntry* e = &f->prof->map[i];
        if (e->src != expr || !e->on || !entry_found(f, s, e)) continue;
        any = true;
        sure |= e->sure;
    }
    return sure ? RTF_EXPR_OK : any ? RTF_EXPR_SUGGESTED : RTF_EXPR_NONE;
}

void rtface_counts(const RtFace* f, const Scene* s, int counts[RTF_EXPR_STATE_COUNT]) {
    memset(counts, 0, sizeof(int) * RTF_EXPR_STATE_COUNT);
    int n = rtface_expr_count(f);
    for (int e = 0; e < n; e++) counts[rtface_expr_state(f, s, e)]++;
}

int rtface_entries(const RtFace* f, int expr, int* out, int cap) {
    int n = 0;
    for (int i = 0; f && f->prof && i < f->prof->map_count; i++)
        if (f->prof->map[i].src == expr && mrt_entry_moves(&f->prof->map[i])) {
            if (out && n < cap) out[n] = i;
            n++;
        }
    return n;
}

static int find_entry(const RtFace* f, int expr, int kind, const char* target, int axis) {
    for (int i = 0; i < f->prof->map_count; i++) {
        const MrtMapEntry* e = &f->prof->map[i];
        if (e->src == expr && e->kind == kind && strcmp(e->target, target) == 0 && (kind == MRT_FT_KEY || e->axis == axis)) return i;
    }
    return -1;
}

static bool expr_exists(const RtFace* f, int expr);

static int add_entry(RtFace* f, int expr, int kind, const char* target, int axis, float amount) {
    if (!f->prof || !expr_exists(f, expr) || !target || !target[0]) return -1;
    int i = find_entry(f, expr, kind, target, axis);
    if (i < 0) {
        if (f->prof->map_count >= MRT_MAP_MAX) return -1;
        i = f->prof->map_count++;
        MrtMapEntry* e = &f->prof->map[i];
        memset(e, 0, sizeof *e);
        e->src = expr, e->kind = kind, e->axis = axis, e->amount = amount;
        snprintf(e->target, sizeof e->target, "%s", target);
        mrt_curve_identity(e->curve);
    }
    f->prof->map[i].on = true, f->prof->map[i].sure = true;
    rtface_dirty(f);
    return i;
}

int rtface_add_key(RtFace* f, const Scene* s, int expr, const char* key) {
    if (!rtface_target_has_key(f, s, key)) return -1;
    // a key a driver moves from a bone (a face panel's slider): the slider is what moves it (a key on the shape key
    // would be written over by the driver)
    MrtKeyDrive d;
    if (rtface_key_drive(f, (Scene*)s, key, &d)) {
        int i = add_entry(f, expr, d.kind, d.bone, d.axis, d.amount);
        if (i >= 0) {
            MrtMapEntry* e = &f->prof->map[i];
            e->amount = d.amount, e->from = 0.0f, e->local = d.local;
            memcpy(e->curve, d.curve, sizeof e->curve);
        }
        return i;
    }
    return add_entry(f, expr, MRT_FT_KEY, key, 0, 1.0f);
}

int rtface_add_bone(RtFace* f, const Scene* s, int expr, const char* bone, int kind, int axis, float amount) {
    if (!rtface_target_has_bone(f, s, bone) || (kind != MRT_FT_BONE_ROT && kind != MRT_FT_BONE_LOC) || axis < 0 || axis > 2) return -1;
    return add_entry(f, expr, kind, bone, axis, amount);
}

void rtface_remove_entry(RtFace* f, int i) {
    if (!f->prof || i < 0 || i >= f->prof->map_count) return;
    memmove(&f->prof->map[i], &f->prof->map[i + 1], sizeof f->prof->map[0] * (size_t)(f->prof->map_count - i - 1));
    f->prof->map_count--;
    rtface_dirty(f);
}

int rtface_clear_expr(RtFace* f, int expr) {
    int n = 0;
    for (int i = f->prof ? f->prof->map_count - 1 : -1; i >= 0; i--)
        if (f->prof->map[i].src == expr && mrt_entry_moves(&f->prof->map[i])) rtface_remove_entry(f, i), n++;
    return n;
}

// Every link and route removed; the character's own expressions stay (they are its channels, not links)
int rtface_clear_all(RtFace* f) {
    if (!f->prof || f->prof->map_count <= 0) return 0;
    int n = 0, kept = 0;
    for (int i = 0; i < f->prof->map_count; i++) {
        if (f->prof->map[i].kind == MRT_FT_EXPR) f->prof->map[kept++] = f->prof->map[i];
        else n++;
    }
    f->prof->map_count = kept;
    rtface_dirty(f);
    return n;
}

void rtface_confirm_expr(RtFace* f, int expr) {
    for (int i = 0; f->prof && i < f->prof->map_count; i++)
        if (f->prof->map[i].src == expr && f->prof->map[i].kind != MRT_FT_EXPR) f->prof->map[i].sure = true;
}

// The side of a name: a suffix (".l", "_R", " Left", "Left"..., and the Portuguese "_E" / "_D", "Esquerda" / "Direita"),
// else a prefix ("L_", "left_", "Left"), else a word inside it ("eyeLeftBlink", "Lid_left_top"); a numeric copy suffix
// (".001") is kept apart.
static bool mirror_name_side(const char* in, char* out, size_t cap, int* side);
bool rtface_mirror_name(const char* in, char* out, size_t cap) {
    int side;
    return mirror_name_side(in, out, cap, &side);
}

// side: 0 when the name is the left one, 1 the right
static bool mirror_name_side(const char* in, char* out, size_t cap, int* side) {
    if (!in || !in[0]) return false;
    char base[128], tail[32] = "";
    snprintf(base, sizeof base, "%s", in);
    size_t n = strlen(base);
    // ".001" / "_001": kept after the side
    size_t d = n;
    while (d > 0 && isdigit((unsigned char)base[d - 1])) d--;
    if (d < n && d > 1 && (base[d - 1] == '.' || base[d - 1] == '_') && n - d <= 4) {
        snprintf(tail, sizeof tail, "%s", base + d - 1);
        base[d - 1] = 0, n = d - 1;
    }
    static const char* const suf[][2] = { { ".l", ".r" }, { ".L", ".R" }, { "_l", "_r" }, { "_L", "_R" }, { "-l", "-r" }, { "-L", "-R" },
                                          { " l", " r" }, { " L", " R" }, { "Left", "Right" }, { "left", "right" }, { "LEFT", "RIGHT" },
                                          { "_lf", "_rt" }, { "Lf", "Rt" }, { "_E", "_D" }, { ".E", ".D" }, { "_Esq", "_Dir" },
                                          { "Esquerda", "Direita" }, { "esquerda", "direita" } }; // the Portuguese sides last
    for (size_t i = 0; i < sizeof suf / sizeof suf[0]; i++)
        for (int k = 0; k < 2; k++) {
            size_t sl = strlen(suf[i][k]);
            if (n > sl && strcmp(base + n - sl, suf[i][k]) == 0) {
                base[n - sl] = 0;
                snprintf(out, cap, "%s%s%s", base, suf[i][!k], tail);
                *side = k;
                return true;
            }
        }
    static const char* const pre[][2] = { { "L_", "R_" }, { "l_", "r_" }, { "L.", "R." }, { "Left", "Right" }, { "left", "right" }, { "LEFT", "RIGHT" } };
    for (size_t i = 0; i < sizeof pre / sizeof pre[0]; i++)
        for (int k = 0; k < 2; k++) {
            size_t pl = strlen(pre[i][k]);
            if (n > pl && strncmp(base, pre[i][k], pl) == 0) {
                snprintf(out, cap, "%s%s%s", pre[i][!k], base + pl, tail);
                *side = k;
                return true;
            }
        }
    static const char* const mid[][2] = { { "Left", "Right" }, { "_left_", "_right_" }, { "_L_", "_R_" }, { ".L.", ".R." }, { "_l_", "_r_" },
                                          { ".l.", ".r." }, { "left", "right" } };
    for (size_t i = 0; i < sizeof mid / sizeof mid[0]; i++)
        for (int k = 0; k < 2; k++) {
            const char* at = strstr(base, mid[i][k]);
            if (!at) continue;
            size_t pos = (size_t)(at - base), ml = strlen(mid[i][k]);
            snprintf(out, cap, "%.*s%s%s%s", (int)pos, base, mid[i][!k], base + pos + ml, tail);
            *side = k;
            return true;
        }
    return false;
}

int rtface_mirror_expr(int expr) {
    if (expr < 0 || expr >= FACE_ARKIT_COUNT) return -1;
    char m[64];
    if (!rtface_mirror_name(face_arkit_name(expr), m, sizeof m)) return -1;
    return face_arkit_find(m);
}

int rtface_mirror_expr_of(const RtFace* f, int expr) {
    if (expr < MRT_EXPR_ARKIT) return rtface_mirror_expr(expr);
    char m[64];
    if (!rtface_mirror_name(rtface_expr_name(f, expr), m, sizeof m)) return -1;
    int to = rtface_expr_find(f, m);
    return to >= MRT_EXPR_ARKIT ? to : -1;
}

int rtface_mirror(RtFace* f, const Scene* s, int expr) {
    int to = rtface_mirror_expr_of(f, expr);
    if (to < 0 || !f->prof) return -1;
    MrtMapEntry made[64];
    int nm = 0;
    for (int i = 0; i < f->prof->map_count && nm < 64; i++) {
        MrtMapEntry e = f->prof->map[i];
        if (e.src != expr || e.kind == MRT_FT_EXPR) continue;
        char other[64];
        if (e.kind == MRT_FT_ROUTE) { // a route from a sided value comes from the other side's
            if (rtface_mirror_name(e.target, other, sizeof other) && face_arkit_find(other) >= 0) snprintf(e.target, sizeof e.target, "%s", other);
            e.src = to;
            made[nm++] = e;
            continue;
        }
        if (rtface_mirror_name(e.target, other, sizeof other)) {
            bool there = e.kind == MRT_FT_KEY ? rtface_target_has_key(f, s, other) : rtface_target_has_bone(f, s, other);
            if (there) snprintf(e.target, sizeof e.target, "%s", other);
        }
        // the move along X and the turns about Y and Z flip (Blender's channel rule: loc x, quaternion y and z)
        bool flip = e.kind != MRT_FT_KEY && ((e.kind == MRT_FT_BONE_LOC && e.axis == 0) || (e.kind == MRT_FT_BONE_ROT && e.axis != 0));
        if (flip) e.amount = -e.amount, e.from = -e.from;
        e.src = to;
        made[nm++] = e;
    }
    rtface_clear_expr(f, to);
    rtface_routes_reset(f, to);
    for (int k = 0; k < nm && f->prof->map_count < MRT_MAP_MAX; k++) f->prof->map[f->prof->map_count++] = made[k];
    rtface_dirty(f);
    return nm;
}

int rtface_mirror_side(RtFace* f, const Scene* s, int from_side) {
    int n = 0;
    const char* want = from_side == 2 ? "Right" : "Left";
    int count = rtface_expr_count(f);
    for (int e = 0; e < count; e++) {
        const char* nm = rtface_expr_name(f, e);
        if (e < MRT_EXPR_ARKIT) {
            size_t l = strlen(nm), w = strlen(want);
            if (l <= w || strcmp(nm + l - w, want) != 0) continue;
        } else { // an own one: by the side of its name
            char m[64];
            int side = -1;
            if (!mirror_name_side(nm, m, sizeof m, &side) || side != (from_side == 2 ? 1 : 0)) continue;
        }
        if (rtface_entries(f, e, NULL, 0) == 0 && rtface_routes(f, e, NULL, 0) == 0) continue;
        int got = rtface_mirror(f, s, e);
        if (got > 0) n += got;
    }
    return n;
}

// --- The modular face: own expressions and routes --------------------------------------------------------------------
bool rtface_expr_is_own(int expr) { return expr >= MRT_EXPR_ARKIT && expr < MRT_EXPR_TOTAL; }

// The record of an own expression (its MRT_FT_EXPR entry), -1
static int own_record(const RtFace* f, int expr) {
    for (int i = 0; f && f->prof && i < f->prof->map_count; i++)
        if (f->prof->map[i].kind == MRT_FT_EXPR && f->prof->map[i].src == expr) return i;
    return -1;
}

static bool expr_exists(const RtFace* f, int expr) {
    if (expr >= 0 && expr < MRT_EXPR_ARKIT) return true;
    return rtface_expr_is_own(expr) && own_record(f, expr) >= 0;
}

int rtface_expr_count(const RtFace* f) {
    int top = MRT_EXPR_ARKIT;
    for (int i = 0; f && f->prof && i < f->prof->map_count; i++)
        if (f->prof->map[i].kind == MRT_FT_EXPR && f->prof->map[i].src + 1 > top) top = f->prof->map[i].src + 1;
    return top > MRT_EXPR_TOTAL ? MRT_EXPR_TOTAL : top;
}

// "group/name" of the record split
static const char* record_name(const MrtMapEntry* e) {
    const char* sl = strrchr(e->target, '/');
    return sl ? sl + 1 : e->target;
}

const char* rtface_expr_name(const RtFace* f, int expr) {
    if (expr >= 0 && expr < MRT_EXPR_ARKIT) return face_arkit_name(expr);
    int r = own_record(f, expr);
    return r >= 0 ? record_name(&f->prof->map[r]) : "";
}

int rtface_expr_list_group(const RtFace* f, int expr, char* custom, size_t cap) {
    if (custom && cap) custom[0] = 0;
    if (expr >= 0 && expr < MRT_EXPR_ARKIT) return rtface_expr_group(expr);
    int r = own_record(f, expr);
    if (r < 0) return -1;
    const MrtMapEntry* e = &f->prof->map[r];
    const char* sl = strrchr(e->target, '/');
    char g[64] = "";
    if (sl) snprintf(g, sizeof g, "%.*s", (int)(sl - e->target), e->target);
    for (int k = 0; k < RTF_G_COUNT && g[0]; k++)
        if (strcmp(g, rtface_group_name(k)) == 0 || strcmp(g, TR(rtface_group_name(k))) == 0) return k;
    if (custom && cap) snprintf(custom, cap, "%s", g);
    return -1;
}

int rtface_expr_find(const RtFace* f, const char* name) {
    if (!name || !name[0]) return -1;
    int a = face_arkit_find(name);
    if (a >= 0) return a;
    for (int i = 0; f && f->prof && i < f->prof->map_count; i++)
        if (f->prof->map[i].kind == MRT_FT_EXPR && strcmp(record_name(&f->prof->map[i]), name) == 0) return f->prof->map[i].src;
    return -1;
}

// A name an own expression may have: not empty, no '/' (the record's separator), not another's
static bool own_name_ok(const RtFace* f, const char* name, int self) {
    if (!name || !name[0] || strchr(name, '/') || strlen(name) >= 48) return false;
    int other = rtface_expr_find(f, name);
    return other < 0 || other == self;
}

static void record_write(MrtMapEntry* e, const char* group, const char* name) {
    if (group && group[0]) snprintf(e->target, sizeof e->target, "%.*s/%s", (int)(sizeof e->target - 2 - strlen(name)), group, name);
    else snprintf(e->target, sizeof e->target, "%s", name);
}

int rtface_expr_add(RtFace* f, const char* group, const char* name) {
    if (!f || !f->prof || !own_name_ok(f, name, -1) || (group && strchr(group, '/')) || f->prof->map_count >= MRT_MAP_MAX) return -1;
    int expr = rtface_expr_count(f);
    if (expr >= MRT_EXPR_TOTAL) return -1;
    MrtMapEntry* e = &f->prof->map[f->prof->map_count++];
    memset(e, 0, sizeof *e);
    e->src = expr, e->kind = MRT_FT_EXPR, e->on = true, e->sure = true;
    mrt_curve_identity(e->curve);
    record_write(e, group, name);
    rtface_dirty(f);
    return expr;
}

bool rtface_expr_rename(RtFace* f, int expr, const char* name) {
    int r = own_record(f, expr);
    if (r < 0 || !own_name_ok(f, name, expr)) return false;
    char g[64] = "";
    const char* sl = strrchr(f->prof->map[r].target, '/');
    if (sl) snprintf(g, sizeof g, "%.*s", (int)(sl - f->prof->map[r].target), f->prof->map[r].target);
    record_write(&f->prof->map[r], g, name);
    return true;
}

bool rtface_expr_set_group(RtFace* f, int expr, const char* group) {
    int r = own_record(f, expr);
    if (r < 0 || (group && strchr(group, '/'))) return false;
    char nm[64];
    snprintf(nm, sizeof nm, "%s", record_name(&f->prof->map[r]));
    record_write(&f->prof->map[r], group, nm);
    return true;
}

bool rtface_expr_remove(RtFace* f, int expr) {
    if (own_record(f, expr) < 0) return false;
    int n = 0;
    for (int i = 0; i < f->prof->map_count; i++) {
        MrtMapEntry e = f->prof->map[i];
        if (e.src == expr) continue; // its record, links and routes
        if (e.src > expr) e.src--;   // the own ones after it move down
        f->prof->map[n++] = e;
    }
    f->prof->map_count = n;
    rtface_dirty(f);
    return true;
}

int rtface_routes(const RtFace* f, int expr, int* out, int cap) {
    int n = 0;
    for (int i = 0; f && f->prof && i < f->prof->map_count; i++)
        if (f->prof->map[i].kind == MRT_FT_ROUTE && f->prof->map[i].src == expr) {
            if (out && n < cap) out[n] = i;
            n++;
        }
    return n;
}

bool rtface_expr_routed(const RtFace* f, int expr) { return rtface_routes(f, expr, NULL, 0) > 0; }

int rtface_routes_from(const RtFace* f, int arkit, int* out, int cap) {
    int n = 0;
    const char* nm = arkit >= 0 && arkit < MRT_EXPR_ARKIT ? face_arkit_name(arkit) : NULL;
    for (int i = 0; nm && f && f->prof && i < f->prof->map_count; i++)
        if (f->prof->map[i].kind == MRT_FT_ROUTE && strcmp(f->prof->map[i].target, nm) == 0) {
            if (out && n < cap) out[n] = i;
            n++;
        }
    return n;
}

static int route_put(RtFace* f, int expr, int arkit, float weight) {
    for (int i = 0; i < f->prof->map_count; i++) {
        MrtMapEntry* e = &f->prof->map[i];
        if (e->kind == MRT_FT_ROUTE && e->src == expr && strcmp(e->target, face_arkit_name(arkit)) == 0) return i;
    }
    if (f->prof->map_count >= MRT_MAP_MAX) return -1;
    MrtMapEntry* e = &f->prof->map[f->prof->map_count];
    memset(e, 0, sizeof *e);
    e->src = expr, e->kind = MRT_FT_ROUTE, e->amount = weight, e->on = true, e->sure = true;
    mrt_curve_identity(e->curve);
    snprintf(e->target, sizeof e->target, "%s", face_arkit_name(arkit));
    return f->prof->map_count++;
}

int rtface_route_add(RtFace* f, int expr, int arkit, float weight) {
    if (!f || !f->prof || !expr_exists(f, expr) || arkit < 0 || arkit >= MRT_EXPR_ARKIT) return -1;
    // a built-in expression's first route: what it took by itself (its own name's value) stays as a route
    if (expr < MRT_EXPR_ARKIT && !rtface_expr_routed(f, expr) && arkit != expr) route_put(f, expr, expr, 1.0f);
    int i = route_put(f, expr, arkit, weight);
    rtface_dirty(f);
    return i;
}

int rtface_routes_reset(RtFace* f, int expr) {
    int n = 0;
    for (int i = f && f->prof ? f->prof->map_count - 1 : -1; i >= 0; i--)
        if (f->prof->map[i].kind == MRT_FT_ROUTE && f->prof->map[i].src == expr) rtface_remove_entry(f, i), n++;
    return n;
}

void rtface_expr_values(const RtFace* f, const float arkit[FACEANIM_CHANNELS], float* out) {
    if (!f || !f->prof) {
        memset(out, 0, sizeof(float) * MRT_EXPR_TOTAL);
        for (int i = 0; i < MRT_EXPR_ARKIT && i < FACEANIM_CHANNELS; i++) out[i] = arkit[i];
        return;
    }
    mrt_expr_values(f->prof, arkit, out);
}

int rtface_apply_preset(RtFace* f, Scene* s, int preset) {
    if (!f || !f->prof || f->dst < 0) return 0;
    int n = mrt_face_preset_map(s, &f->fi, f->prof, preset);
    rtface_dirty(f);
    return n;
}

bool rtface_key_driven(const RtFace* f, const Scene* s, const char* key) {
    if (!f || !key) return false;
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(key, path, sizeof path);
    for (int i = 0; i < f->fi.mesh_count; i++)
        for (int k = 0; k < s->rig.driver_count; k++) {
            const Driver* d = &s->rig.drivers[k];
            if (d->object == f->fi.meshes[i] && d->enabled && d->channel == CH_PROP && strcmp(d->prop, path) == 0) return true;
        }
    return false;
}

bool rtface_key_drive(const RtFace* f, Scene* s, const char* key, MrtKeyDrive* out) {
    if (!f || f->fi.arm < 0 || !rtface_target_has_key(f, s, key)) return false;
    return mrt_face_key_drive(s, &f->fi, key, out);
}

// --- On the character ------------------------------------------------------------------------------------------------
static bool snap_take(RtFace* f, Scene* s) {
    if (f->snap) return true;
    snap_drop(f);
    int nk = 0;
    for (int i = 0; i < f->fi.mesh_count; i++) {
        int o = f->fi.meshes[i];
        if (o >= 0 && o < s->object_count && s->objects[o].mesh >= 0 && s->meshes[s->objects[o].mesh].sk) nk += s->meshes[s->objects[o].mesh].sk->count;
    }
    const Armature* a = target_arm(f, s);
    f->snap_keys = calloc((size_t)(nk > 0 ? nk : 1), sizeof *f->snap_keys);
    f->snap_bones = calloc((size_t)(f->prof && f->prof->map_count > 0 ? f->prof->map_count : 1), sizeof *f->snap_bones);
    if (!f->snap_keys || !f->snap_bones) {
        snap_drop(f);
        return false;
    }
    for (int i = 0; i < f->fi.mesh_count; i++) {
        int o = f->fi.meshes[i];
        if (o < 0 || o >= s->object_count || s->objects[o].mesh < 0) continue;
        const Mesh* m = &s->meshes[s->objects[o].mesh];
        for (int k = 1; m->sk && k < m->sk->count; k++) f->snap_keys[f->snap_count++] = (struct RtfSnapKey){ o, k, m->sk->keys[k].value };
    }
    // only the bones the map moves (the body's are the body preview's)
    for (int i = 0; a && f->prof && i < f->prof->map_count; i++) {
        const MrtMapEntry* e = &f->prof->map[i];
        if (e->kind == MRT_FT_KEY || !mrt_entry_moves(e)) continue;
        int b = armature_find_bone(a, e->target);
        bool dup = b < 0;
        for (int q = 0; q < f->snap_bone_count && !dup; q++) dup = f->snap_bones[q].bone == b;
        if (dup) continue;
        struct RtfSnapBone* sb = &f->snap_bones[f->snap_bone_count++];
        sb->bone = b, sb->loc = a->bones[b].loc, sb->scale = a->bones[b].scale;
        memcpy(sb->quat, a->bones[b].quat, sizeof sb->quat);
    }
    f->snap = true;
    return true;
}

void rtface_restore(RtFace* f, Scene* s) {
    if (!f || !f->snap) return;
    for (int i = 0; i < f->snap_count; i++) {
        const struct RtfSnapKey* k = &f->snap_keys[i];
        if (k->obj < s->object_count && s->objects[k->obj].mesh >= 0) {
            Mesh* m = &s->meshes[s->objects[k->obj].mesh];
            if (m->sk && k->key < m->sk->count) shapekey_set_value(m, k->key, k->value);
        }
    }
    Armature* a = f->fi.arm >= 0 && f->fi.arm < s->object_count ? object_armature(s, &s->objects[f->fi.arm]) : NULL;
    for (int i = 0; a && i < f->snap_bone_count; i++) {
        const struct RtfSnapBone* sb = &f->snap_bones[i];
        if (sb->bone >= a->bone_count) continue;
        a->bones[sb->bone].loc = sb->loc, a->bones[sb->bone].scale = sb->scale;
        memcpy(a->bones[sb->bone].quat, sb->quat, sizeof sb->quat);
    }
    if (a) armature_update(a);
    snap_drop(f);
    rtface_dirty(f); // the smoothing in time starts again
    scene_update_world(s);
}

static bool applier_ready(RtFace* f, Scene* s, bool test) {
    if (!f->prof || f->dst < 0) return false;
    if (f->applier && f->applier_test != test) rtface_dirty(f);
    if (!f->applier) {
        MrtProfile* p = f->prof;
        float smooth = p->face_smooth;
        p->face_mode = MRT_FMODE_MAP;
        if (test) p->face_smooth = 0.0f;
        char err[160];
        f->applier = mrt_face_new(s, &f->fi, p, err, sizeof err);
        p->face_smooth = smooth;
        f->applier_test = test;
    }
    if (!f->fr) f->fr = calloc(1, sizeof *f->fr);
    return f->applier && f->fr;
}

static bool pose_values(RtFace* f, Scene* s, const float* arkit, bool test, bool snap) {
    if (!applier_ready(f, s, test)) return false;
    if (snap && !snap_take(f, s)) return false;
    if (test) return mrt_face_frame_expr(f->applier, arkit); // the character's expressions straight (MRT_EXPR_TOTAL)
    f->fr->ok = true;
    for (int c = 0; c < FACEANIM_CHANNELS && c < MF_ARKIT; c++) f->fr->arkit[c] = arkit[c];
    return mrt_face_frame(f->applier, f->fr, NULL);
}

bool rtface_apply(RtFace* f, Scene* s, const float arkit[FACEANIM_CHANNELS]) { return f && pose_values(f, s, arkit, false, true); }

bool rtface_pose_frame(RtFace* f, Scene* s, int frame) {
    float v[FACEANIM_CHANNELS];
    if (!f || !rtface_sample(f, s, frame, v)) return false;
    return pose_values(f, s, v, false, true);
}

bool rtface_test(RtFace* f, Scene* s, int expr, float value) {
    if (!f || !expr_exists(f, expr)) return false;
    float v[MRT_EXPR_TOTAL] = { 0 };
    v[expr] = value;
    return pose_values(f, s, v, true, true);
}

bool rtface_ready(const RtFace* f, const Scene* s) {
    if (!f || !f->on || !rtface_has_source(f) || f->dst < 0 || !f->prof) return false;
    for (int i = 0; i < f->prof->map_count; i++)
        if (f->prof->map[i].on && entry_found(f, s, &f->prof->map[i])) return true;
    return false;
}

// --- The bake --------------------------------------------------------------------------------------------------------
int rtface_bake(RtFace* f, Scene* s, int first, int last, int step, int layer, bool new_actions, bool arm_has_action, const char* clip,
                RtfBakeReport* rep) {
    RtfBakeReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    if (!rtface_ready(f, s) || last < first) return 0;
    if (f->snap) rtface_restore(f, s);
    rtface_dirty(f); // a new applier: the smoothing in time starts at the first frame
    if (step < 1) step = 1;
    // the objects that get a new action: the meshes with a key of the map, the armature for its bones
    int made_obj[MF_MAX_MESHES + 1], made_had[MF_MAX_MESHES + 1], made_act[MF_MAX_MESHES + 1], nmade = 0;
    if (new_actions) {
        int objs[MF_MAX_MESHES + 1], nobj = 0;
        for (int i = 0; i < f->fi.mesh_count; i++) {
            int o = f->fi.meshes[i];
            const Mesh* m = o >= 0 && o < s->object_count && s->objects[o].mesh >= 0 ? &s->meshes[s->objects[o].mesh] : NULL;
            bool used = false;
            for (int e = 0; m && e < f->prof->map_count && !used; e++)
                used = f->prof->map[e].on && f->prof->map[e].kind == MRT_FT_KEY && shapekey_find(m, f->prof->map[e].target) > 0;
            if (used) objs[nobj++] = o;
        }
        bool bones = false;
        for (int e = 0; e < f->prof->map_count && !bones; e++) bones = f->prof->map[e].on && f->prof->map[e].kind != MRT_FT_KEY && entry_found(f, s, &f->prof->map[e]);
        if (bones && !arm_has_action && f->fi.arm >= 0) objs[nobj++] = f->fi.arm;
        for (int k = 0; k < nobj; k++) {
            char name[TL_ACTION_NAME_LEN + TL_LAYER_NAME_LEN];
            snprintf(name, sizeof name, "%s: %s", s->objects[objs[k]].name, clip && clip[0] ? clip : "Rosto");
            int act = scene_add_action(s, name);
            if (act < 0) continue;
            made_obj[nmade] = objs[k], made_had[nmade] = s->objects[objs[k]].layer_action[0], made_act[nmade] = act;
            s->objects[objs[k]].layer_action[0] = act;
            nmade++;
            if (objs[k] != f->fi.arm) rep->meshes++;
        }
        layer = 0;
    }
    if (layer < 0) layer = 0;
    rep->first = 1 << 30, rep->last = -(1 << 30);
    for (int fr = first; fr <= last; fr += step) {
        anim_evaluate_scene(s, (float)fr);
        scene_update_world(s);
        float v[FACEANIM_CHANNELS];
        if (!rtface_sample(f, s, fr, v) || !pose_values(f, s, v, false, false)) continue;
        int k = mrt_face_key(f->applier, (float)fr, layer);
        if (k > 0) rep->keys += k;
        rep->frames++;
        if (fr < rep->first) rep->first = fr;
        if (fr > rep->last) rep->last = fr;
    }
    if (!rep->frames || !rep->keys) {
        for (int k = nmade - 1; k >= 0; k--) {
            s->objects[made_obj[k]].layer_action[0] = made_had[k];
            scene_remove_action(s, made_act[k]);
        }
        rep->frames = rep->keys = rep->meshes = 0;
        rep->first = rep->last = 0;
    }
    rtface_dirty(f);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return rep->frames;
}
