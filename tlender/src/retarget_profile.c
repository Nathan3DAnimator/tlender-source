// Retarget profiles (retarget_profile.h, onda RG 3).
#include "retarget_profile.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "charmap.h"
#include "i18n.h"
#include "platform.h"
#include "platform_files.h"
#include "pose_ref.h"
#include "retarget_face.h"
#include "retarget_job.h"
#include "scene.h"
#include "shapekey.h"

void rtprof_init(RtProfile* p) {
    memset(p, 0, sizeof *p);
    retarget_params_default(&p->params);
    poserig_setup_init(&p->rig);
    p->face_gain = 1.0f;
}

void rtprof_free(RtProfile* p) {
    if (!p) return;
    free(p->bones);
    free(p->keys);
    charmap_free(p->map);
    free(p->face_map);
    memset(p, 0, sizeof *p);
}

// --- The signature -----------------------------------------------------------------------------------------------------
typedef struct NameList {
    int n, cap;
    char (*v)[64];
} NameList;

static void names_add(NameList* l, const char* s) {
    if (!s || !s[0]) return;
    if (l->n == l->cap) {
        int c = l->cap ? l->cap * 2 : 64;
        void* nv = realloc(l->v, sizeof l->v[0] * (size_t)c);
        if (!nv) return;
        l->v = nv, l->cap = c;
    }
    snprintf(l->v[l->n++], 64, "%s", s);
}

static int cmp_name(const void* a, const void* b) { return strcmp((const char*)a, (const char*)b); }

static void names_sort(NameList* l) {
    if (l->n > 1) qsort(l->v, (size_t)l->n, sizeof l->v[0], cmp_name);
    int w = 0; // unique
    for (int i = 0; i < l->n; i++)
        if (w == 0 || strcmp(l->v[w - 1], l->v[i]) != 0) {
            if (w != i) memcpy(l->v[w], l->v[i], 64);
            w++;
        }
    l->n = w;
}

static bool names_has(const NameList* l, const char* s) {
    return l->n > 0 && bsearch(s, l->v, (size_t)l->n, sizeof l->v[0], cmp_name) != NULL;
}

// The armature of an object (itself, or the one a mesh is skinned / parented to): -1.
static int arm_object(const Scene* s, int o) {
    if (o < 0 || o >= s->object_count) return -1;
    const Object* ob = &s->objects[o];
    if (ob->type == OBJ_ARMATURE) return o;
    if (ob->type == OBJ_MESH && ob->deform_modifier && ob->deform_armature >= 0) return ob->deform_armature;
    if (ob->parent >= 0 && ob->parent < s->object_count && s->objects[ob->parent].type == OBJ_ARMATURE) return ob->parent;
    return -1;
}

// The bone names of the object's rig and the shape key names of its meshes (the armature's skinned or child meshes;
// a mesh alone: its own), sorted and unique.
static void signature(const Scene* s, int object, NameList* bones, NameList* keys) {
    memset(bones, 0, sizeof *bones);
    memset(keys, 0, sizeof *keys);
    int arm = arm_object(s, object);
    const Armature* a = arm >= 0 ? object_armature_c(s, &s->objects[arm]) : NULL;
    for (int b = 0; a && b < a->bone_count; b++) names_add(bones, a->bones[b].name);
    for (int o = 0; o < s->object_count; o++) {
        const Object* ob = &s->objects[o];
        if (ob->type != OBJ_MESH || ob->mesh < 0) continue;
        bool mine = arm >= 0 ? ((ob->deform_modifier && ob->deform_armature == arm) || ob->parent == arm) : o == object;
        const Mesh* m = &s->meshes[ob->mesh];
        for (int k = 1; mine && m->sk && k < m->sk->count; k++) names_add(keys, m->sk->keys[k].name);
    }
    names_sort(bones);
    names_sort(keys);
}

// --- Capture -------------------------------------------------------------------------------------------------------------
bool rtprof_capture(RtProfile* p, const char* name, const Scene* s, const RetargetJob* j, const RtFace* face) {
    rtprof_free(p);
    rtprof_init(p);
    int target = j && j->dst >= 0 ? j->dst : (face ? face->dst : -1);
    if (!s || target < 0 || target >= s->object_count) return false;
    snprintf(p->name, sizeof p->name, "%s", name && name[0] ? name : s->objects[target].name);
    NameList b, k;
    signature(s, target, &b, &k);
    p->bones = (char (*)[TL_BONE_NAME_LEN])b.v, p->bone_count = b.n;
    p->keys = k.v, p->key_count = k.n;
    int arm = arm_object(s, target);
    const Armature* a = arm >= 0 ? object_armature_c(s, &s->objects[arm]) : NULL;
    if (a && a->charmap) p->map = charmap_copy(a->charmap);
    if (j) p->params = j->params, p->rig_to_fk = j->rig_to_fk, p->bake_to = j->bake_to, p->rig = j->rig;
    if (face && face->prof && face->dst >= 0) {
        p->has_face = true;
        p->face_on = face->on;
        p->face_gain = face->prof->face_gain, p->face_smooth = face->prof->face_smooth;
        p->face_count = face->prof->map_count;
        if (p->face_count > 0) {
            p->face_map = malloc(sizeof *p->face_map * (size_t)p->face_count);
            if (!p->face_map) p->face_count = 0;
            else memcpy(p->face_map, face->prof->map, sizeof *p->face_map * (size_t)p->face_count);
        }
    }
    return true;
}

// --- The file ------------------------------------------------------------------------------------------------------------
// The options a profile keeps, by name (a reader of another version skips the names it does not know)
#define PARAM_INT(nm, field) { nm, 0, offsetof(RetargetParams, field) }
#define PARAM_BOOL(nm, field) { nm, 1, offsetof(RetargetParams, field) }
#define PARAM_FLT(nm, field) { nm, 2, offsetof(RetargetParams, field) }
static const struct { const char* name; int type; size_t off; } k_params[] = {
    PARAM_INT("mode", mode),
    PARAM_BOOL("ik_feet", ik_feet),
    PARAM_INT("hands", hands),
    PARAM_BOOL("foot_contact", foot_contact),
    PARAM_BOOL("floor_clamp", floor_clamp),
    PARAM_BOOL("fingers", fingers),
    PARAM_BOOL("limits", limits),
    PARAM_FLT("scale", scale),
    PARAM_FLT("contact_height", contact_height),
    PARAM_FLT("contact_speed", contact_speed),
    PARAM_INT("release_frames", release_frames),
    PARAM_BOOL("in_place", in_place),
};
#define NPARAMS ((int)(sizeof k_params / sizeof k_params[0]))

bool rtprof_save(const RtProfile* p, const char* path, char* err, size_t cap) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return snprintf(err, cap, TR("Não foi possível gravar %s"), path), false;
    fprintf(f, "tlrtp 1\n");
    fprintf(f, "name\t%s\n", p->name);
    for (int i = 0; i < p->bone_count; i++) fprintf(f, "bone\t%s\n", p->bones[i]);
    for (int i = 0; i < p->key_count; i++) fprintf(f, "key\t%s\n", p->keys[i]);
    if (p->map) charmap_write_lines(f, p->map);
    const unsigned char* base = (const unsigned char*)&p->params;
    for (int i = 0; i < NPARAMS; i++) {
        const void* v = base + k_params[i].off;
        if (k_params[i].type == 0) fprintf(f, "param %s %d\n", k_params[i].name, *(const int*)v);
        else if (k_params[i].type == 1) fprintf(f, "param %s %d\n", k_params[i].name, *(const bool*)v ? 1 : 0);
        else fprintf(f, "param %s %g\n", k_params[i].name, (double)*(const float*)v);
    }
    fprintf(f, "param rig_to_fk %d\n", p->rig_to_fk ? 1 : 0);
    fprintf(f, "param bake_to %d\n", p->bake_to);
    for (int l = 0; l < POSERIG_LIMBS; l++) {
        const PoseRigLimb* k = &p->rig.limb[l];
        const char* c = poserig_limb_code(l);
        if (k->mode != PRL_AUTO) fprintf(f, "rig %s mode %d\n", c, k->mode);
        if (k->ik[0]) fprintf(f, "rig %s ik\t%s\n", c, k->ik);
        if (k->pole[0]) fprintf(f, "rig %s pole\t%s\n", c, k->pole);
        if (k->switch_prop[0]) fprintf(f, "rig %s switch\t%s\t%s\t%g\t%g\n", c, k->switch_bone, k->switch_prop, (double)k->switch_fk, (double)k->switch_ik);
    }
    if (p->rig.body[0]) fprintf(f, "rig body\t%s\n", p->rig.body);
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        const float* o = p->params.role_offset[r];
        if (o[0] != 0.0f || o[1] != 0.0f || o[2] != 0.0f) fprintf(f, "offset %s %g %g %g\n", charrole_code(r), (double)o[0], (double)o[1], (double)o[2]);
    }
    if (p->has_face) {
        fprintf(f, "face %d %g %g\n", p->face_on ? 1 : 0, (double)p->face_gain, (double)p->face_smooth);
        for (int i = 0; i < p->face_count; i++) mrt_map_write_line(f, &p->face_map[i]);
    }
    bool ok = fclose(f) == 0;
    if (!ok || !tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        return snprintf(err, cap, TR("Não foi possível gravar %s"), path), false;
    }
    return true;
}

static char* read_line(FILE* f, char* buf, size_t cap) {
    if (!fgets(buf, (int)cap, f)) return NULL;
    buf[strcspn(buf, "\r\n")] = 0;
    return buf;
}

// "Configurar rig": one line after "rig " (the names are between tabs: a bone may have spaces)
static void read_rig_line(PoseRigSetup* st, char* line) {
    if (!strncmp(line, "body\t", 5)) {
        snprintf(st->body, sizeof st->body, "%s", line + 5);
        return;
    }
    char code[16], what[16];
    if (sscanf(line, "%15s %15[a-z]", code, what) != 2) return;
    int l = poserig_limb_from_code(code);
    if (l < 0) return;
    PoseRigLimb* k = &st->limb[l];
    if (!strcmp(what, "mode")) {
        int mode = 0;
        if (sscanf(line + strlen(code) + 1, "mode %d", &mode) == 1) k->mode = mode >= 0 && mode < PRL_COUNT ? mode : PRL_AUTO;
        return;
    }
    char* tab = strchr(line, '\t');
    if (!tab) return;
    char* v = tab + 1;
    if (!strcmp(what, "ik")) snprintf(k->ik, sizeof k->ik, "%s", v);
    else if (!strcmp(what, "pole")) snprintf(k->pole, sizeof k->pole, "%s", v);
    else if (!strcmp(what, "switch")) {
        char* f[4] = { v, NULL, NULL, NULL };
        for (int i = 1; i < 4 && f[i - 1]; i++) {
            char* t = strchr(f[i - 1], '\t');
            if (t) *t = 0, f[i] = t + 1;
        }
        if (!f[1]) return;
        snprintf(k->switch_bone, sizeof k->switch_bone, "%s", f[0]);
        snprintf(k->switch_prop, sizeof k->switch_prop, "%s", f[1]);
        k->switch_fk = f[2] ? (float)atof(f[2]) : 1.0f, k->switch_ik = f[3] ? (float)atof(f[3]) : 0.0f;
    }
}

bool rtprof_load(RtProfile* p, const char* path, char* err, size_t cap) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return snprintf(err, cap, TR("Não foi possível abrir %s"), path), false;
    char line[1024];
    if (!read_line(f, line, sizeof line) || strncmp(line, "tlrtp ", 6) != 0) {
        fclose(f);
        return snprintf(err, cap, TR("%s não é um perfil de retarget"), path), false;
    }
    rtprof_free(p);
    rtprof_init(p);
    NameList b = { 0 }, k = { 0 };
    int fcap = 0;
    while (read_line(f, line, sizeof line)) {
        if (!strncmp(line, "name\t", 5)) snprintf(p->name, sizeof p->name, "%s", line + 5);
        else if (!strncmp(line, "bone\t", 5)) names_add(&b, line + 5);
        else if (!strncmp(line, "key\t", 4)) names_add(&k, line + 4);
        else if (!strncmp(line, "charmap ", 8)) {
            int lines = 0;
            CharMap* m = charmap_new();
            bool ok = m && charmap_parse_header(m, line, &lines) && lines >= 0 && lines < 100000;
            for (int i = 0; ok && i < lines; i++) ok = read_line(f, line, sizeof line) && charmap_parse_line(m, line);
            if (ok) charmap_free(p->map), p->map = m;
            else charmap_free(m);
        } else if (!strncmp(line, "param ", 6)) {
            char nm[64];
            double v;
            if (sscanf(line + 6, "%63s %lf", nm, &v) != 2) continue;
            if (!strcmp(nm, "rig_to_fk")) p->rig_to_fk = v != 0.0;
            else if (!strcmp(nm, "bake_to")) p->bake_to = (int)v >= 0 && (int)v < RTJ_BAKE_COUNT ? (int)v : 0;
            for (int i = 0; i < NPARAMS; i++) {
                if (strcmp(nm, k_params[i].name)) continue;
                void* dst = (unsigned char*)&p->params + k_params[i].off;
                if (k_params[i].type == 0) *(int*)dst = (int)v;
                else if (k_params[i].type == 1) *(bool*)dst = v != 0.0;
                else *(float*)dst = (float)v;
            }
        } else if (!strncmp(line, "rig ", 4)) {
            read_rig_line(&p->rig, line + 4);
        } else if (!strncmp(line, "offset ", 7)) {
            char code[64];
            float x, y, z;
            int r = sscanf(line + 7, "%63s %f %f %f", code, &x, &y, &z) == 4 ? charrole_from_code(code) : CR_NONE;
            if (r > CR_NONE && r < CR_COUNT) p->params.role_offset[r][0] = x, p->params.role_offset[r][1] = y, p->params.role_offset[r][2] = z;
        } else if (!strncmp(line, "face ", 5)) {
            int on = 0;
            float g = 1.0f, sm = 0.0f;
            if (sscanf(line + 5, "%d %f %f", &on, &g, &sm) >= 1) p->has_face = true, p->face_on = on != 0, p->face_gain = g, p->face_smooth = sm;
        } else if (!strncmp(line, "map ", 4)) {
            MrtMapEntry e;
            if (!mrt_map_parse_line(line, &e)) continue;
            if (p->face_count == fcap) {
                int c = fcap ? fcap * 2 : 32;
                void* nv = realloc(p->face_map, sizeof *p->face_map * (size_t)c);
                if (!nv) continue;
                p->face_map = nv, fcap = c;
            }
            p->face_map[p->face_count++] = e;
            p->has_face = true;
        }
    }
    fclose(f);
    names_sort(&b);
    names_sort(&k);
    p->bones = (char (*)[TL_BONE_NAME_LEN])b.v, p->bone_count = b.n;
    p->keys = k.v, p->key_count = k.n;
    if (p->params.mode < 0 || p->params.mode >= RETARGET_MODE_COUNT) p->params.mode = RETARGET_MODE_RGBMOCAP;
    if (p->params.hands < 0 || p->params.hands >= RTH_COUNT) p->params.hands = RTH_FK;
    if (!p->name[0]) snprintf(p->name, sizeof p->name, "%s", "?");
    return true;
}

// --- Matching ------------------------------------------------------------------------------------------------------------
static float jaccard(char (*a)[64], int na, const NameList* b) {
    if (na == 0 && b->n == 0) return 1.0f;
    int both = 0;
    for (int i = 0; i < na; i++) both += names_has(b, a[i]);
    int uni = na + b->n - both;
    return uni > 0 ? (float)both / (float)uni : 0.0f;
}

float rtprof_match(const RtProfile* p, const Scene* s, int object) {
    if (!p || !s || object < 0 || object >= s->object_count) return 0.0f;
    NameList b, k;
    signature(s, object, &b, &k);
    float score = 0.0f;
    if (p->bone_count > 0) {
        float jb = jaccard((char (*)[64])p->bones, p->bone_count, &b);
        // the bones the profile itself names (the roles, their controls, the chains, the face's bone targets): all there
        int refs = 0, found = 0;
        for (int r = CR_NONE + 1; p->map && r < CR_COUNT; r++) {
            const CharRoleMap* rm = &p->map->roles[r];
            if (rm->bone[0]) refs++, found += names_has(&b, rm->bone);
            if (rm->control[0]) refs++, found += names_has(&b, rm->control);
        }
        for (int i = 0; i < p->face_count; i++) {
            const MrtMapEntry* e = &p->face_map[i];
            if (!mrt_entry_moves(e)) continue; // an own expression's record or a route (the modular face): no target
            if (e->kind == MRT_FT_KEY) refs++, found += names_has(&k, e->target);
            else refs++, found += names_has(&b, e->target);
        }
        float fr = refs > 0 ? (float)found / (float)refs : 1.0f;
        // a profile made on a rig with a face's keys: the keys count a little (the same rig with other meshes still fits)
        float jk = p->key_count > 0 ? jaccard(p->keys, p->key_count, &k) : 1.0f;
        if (b.n > 0 && jb >= 0.6f && fr >= 0.9f) score = 0.6f * jb + 0.3f * fr + 0.1f * jk;
    } else if (p->key_count > 0) {
        float jk = jaccard(p->keys, p->key_count, &k);
        score = b.n == 0 && jk >= 0.6f ? jk : 0.0f; // a face alone: the same mesh's keys
    }
    free(b.v);
    free(k.v);
    return score;
}

int rtprof_apply(const RtProfile* p, Scene* s, int object, RetargetJob* j, RtFace* face) {
    if (!p || !s || object < 0 || object >= s->object_count) return -1;
    int arm = arm_object(s, object);
    Armature* a = arm >= 0 ? object_armature(s, &s->objects[arm]) : NULL;
    int roles = 0;
    bool any = false;
    if (a && p->map) {
        CharMap* m = armature_charmap_ensure(a);
        CharMap* c = charmap_copy(p->map);
        if (m && c) {
            charmap_validate(c, a);
            *m = *c;
            charpose_update(a, m);
            roles = charmap_mapped_count(m);
            any = true;
        }
        charmap_free(c);
    }
    if (j) {
        bool neutral = j->params.source_rest_neutral; // the source's, not the rig's
        j->params = p->params;
        j->params.source_rest_neutral = neutral;
        j->rig_to_fk = p->rig_to_fk;
        j->rig = p->rig;
        j->bake_to = p->bake_to >= 0 && p->bake_to < RTJ_BAKE_COUNT ? p->bake_to : RTJ_BAKE_NEW_ACTION;
        any = true;
    }
    if (face && face->prof && p->has_face) {
        rtface_set_target(face, s, object, true);
        int n = p->face_count < MRT_MAP_MAX ? p->face_count : MRT_MAP_MAX;
        if (n > 0) memcpy(face->prof->map, p->face_map, sizeof face->prof->map[0] * (size_t)n);
        face->prof->map_count = n;
        face->prof->face_gain = p->face_gain > 0.0f ? p->face_gain : 1.0f;
        face->prof->face_smooth = p->face_smooth;
        face->on = p->face_on;
        rtface_dirty(face);
        any = true;
    }
    return any ? roles : -1;
}

// --- The library ---------------------------------------------------------------------------------------------------------
bool rtprof_library_dir(char* out, size_t cap) {
    char dir[1024];
    if (!tl_config_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/retarget/perfis", dir);
    return tl_make_dirs(out);
}

void rtprof_path(const char* dir, const char* name, char* out, size_t cap) {
    char safe[96];
    size_t n = 0;
    for (const unsigned char* c = (const unsigned char*)(name && name[0] ? name : "perfil"); *c && n + 1 < sizeof safe; c++)
        safe[n++] = (*c >= 128 || (*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || *c == '-' || *c == '_' || *c == ' ')
                        ? (char)*c
                        : '_';
    safe[n] = 0;
    snprintf(out, cap, "%s/%s.%s", dir, safe, RTPROF_EXT);
}

typedef struct ListCtx {
    const char* dir;
    const Scene* s;
    int object;
    RtProfInfo* out;
    int cap, n;
} ListCtx;

static void list_one(void* user, const char* file) {
    ListCtx* c = user;
    size_t l = strlen(file), e = strlen(RTPROF_EXT);
    if (l <= e + 1 || file[l - e - 1] != '.' || strcmp(file + l - e, RTPROF_EXT) != 0) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", c->dir, file);
    RtProfile p;
    rtprof_init(&p);
    char err[256];
    if (rtprof_load(&p, path, err, sizeof err)) {
        if (c->n < c->cap) {
            RtProfInfo* i = &c->out[c->n];
            snprintf(i->name, sizeof i->name, "%s", p.name);
            snprintf(i->path, sizeof i->path, "%s", path);
            i->score = c->object >= 0 ? rtprof_match(&p, c->s, c->object) : 0.0f;
        }
        c->n++;
    }
    rtprof_free(&p);
}

static int cmp_info(const void* a, const void* b) { return strcmp(((const RtProfInfo*)a)->name, ((const RtProfInfo*)b)->name); }

int rtprof_list(const char* dir, const Scene* s, int object, RtProfInfo* out, int cap) {
    ListCtx c = { dir, s, object, out, cap, 0 };
    if (!dir || !tl_list_dir(dir, list_one, &c)) return 0;
    int n = c.n < cap ? c.n : cap;
    if (n > 1) qsort(out, (size_t)n, sizeof *out, cmp_info);
    return n;
}

bool rtprof_find(const char* dir, const Scene* s, int object, RtProfInfo* out) {
    RtProfInfo list[128];
    int n = rtprof_list(dir, s, object, list, 128);
    int best = -1;
    for (int i = 0; i < n; i++)
        if (list[i].score >= RTPROF_MATCH && (best < 0 || list[i].score > list[best].score)) best = i;
    if (best < 0) return false;
    *out = list[best];
    return true;
}

bool rtprof_delete(const char* path) {
    FILE* f = path ? tl_fopen(path, "rb") : NULL;
    if (!f) return false;
    fclose(f);
    tl_remove_file(path);
    return true;
}
