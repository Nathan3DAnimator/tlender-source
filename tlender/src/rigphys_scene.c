// The rig physics in the scene (rigphys.h): the runtime of each scene (one per simulated armature object and one per
// Muscles & Fat object), the simulation of the registry (sim.h), presets over the bones and the file lines.
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "modifier.h"
#include "modifier_types.h"
#include "rig.h"
#include "rigphys_internal.h"
#include "sim.h"
#include "tasks.h"

// --- Runtime per scene ----------------------------------------------------------------------------------------------------

#define RP_MAX_SCENES 16
static RigPhysRt* g_rt[RP_MAX_SCENES];

RigPhysRt* rp_runtime(const Scene* s, bool create) {
    int free_slot = -1;
    for (int i = 0; i < RP_MAX_SCENES; i++) {
        if (g_rt[i] && g_rt[i]->scene == s) return g_rt[i];
        if (!g_rt[i] && free_slot < 0) free_slot = i;
    }
    if (!create || free_slot < 0) return NULL;
    RigPhysRt* rt = calloc(1, sizeof *rt);
    if (!rt) return NULL;
    rt->scene = (Scene*)s;
    g_rt[free_slot] = rt;
    return rt;
}

DynRt* rp_dyn_find(const RigPhysRt* rt, int object) {
    for (int i = 0; rt && i < rt->ndyn; i++)
        if (rt->dyn[i]->object == object) return rt->dyn[i];
    return NULL;
}

TisRt* rp_tis_find(const RigPhysRt* rt, int object) {
    for (int i = 0; rt && i < rt->ntis; i++)
        if (rt->tis[i]->object == object) return rt->tis[i];
    return NULL;
}

static void rt_free(RigPhysRt* rt) {
    for (int i = 0; i < rt->ndyn; i++) dyn_free(rt->dyn[i]);
    for (int i = 0; i < rt->ntis; i++) tis_free(rt->tis[i]);
    free(rt->dyn);
    free(rt->tis);
    free(rt);
}

static void scene_freed(Scene* s) {
    for (int i = 0; i < RP_MAX_SCENES; i++)
        if (g_rt[i] && g_rt[i]->scene == s) {
            rt_free(g_rt[i]);
            g_rt[i] = NULL;
        }
}

bool rigphys_armature_active(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return false;
    const Armature* a = object_armature_c(s, &s->objects[object]);
    if (!a || !a->dyn.enabled || a->dyn.baked_keys) return false; // baked into keys: the layer plays it
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].dyn.enabled) return true;
    return false;
}

// The runtimes follow the scene: objects found again by name when the indices moved, new ones made, gone ones freed.
static void sync_runtimes(Scene* s, RigPhysRt* rt) {
    for (int i = 0; i < rt->ndyn;) {
        DynRt* d = rt->dyn[i];
        int obj = d->object;
        if (obj < 0 || obj >= s->object_count || strcmp(s->objects[obj].name, d->name) != 0) {
            obj = -1;
            for (int k = 0; k < s->object_count && obj < 0; k++)
                if (strcmp(s->objects[k].name, d->name) == 0) obj = k;
            if (obj >= 0) d->object = obj, d->setup_key = 0;
        }
        if (obj < 0 || !rigphys_armature_active(s, obj)) {
            if (obj >= 0) dyn_restore_animated(s, d);
            dyn_free(d);
            rt->dyn[i] = rt->dyn[--rt->ndyn];
            continue;
        }
        i++;
    }
    for (int i = 0; i < rt->ntis;) {
        TisRt* t = rt->tis[i];
        int obj = t->object;
        if (obj < 0 || obj >= s->object_count || strcmp(s->objects[obj].name, t->name) != 0) {
            obj = -1;
            for (int k = 0; k < s->object_count && obj < 0; k++)
                if (strcmp(s->objects[k].name, t->name) == 0) obj = k;
            if (obj >= 0) t->object = obj, t->table_key = 0;
        }
        if (obj < 0 || !rigphys_tissue_object(s, obj)) {
            tis_free(t);
            rt->tis[i] = rt->tis[--rt->ntis];
            continue;
        }
        i++;
    }
    for (int i = 0; i < s->object_count; i++) {
        if (s->objects[i].type == OBJ_ARMATURE && rigphys_armature_active(s, i) && !rp_dyn_find(rt, i)) {
            if (rt->ndyn == rt->dyn_cap) {
                int cap = rt->dyn_cap ? rt->dyn_cap * 2 : 4;
                DynRt** nd = realloc(rt->dyn, sizeof *nd * (size_t)cap);
                if (!nd) continue;
                rt->dyn = nd;
                rt->dyn_cap = cap;
            }
            DynRt* d = calloc(1, sizeof *d);
            if (!d) continue;
            snprintf(d->name, sizeof d->name, "%s", s->objects[i].name);
            d->object = i;
            d->live = INT_MIN;
            rt->dyn[rt->ndyn++] = d;
        }
        if (s->objects[i].type == OBJ_MESH && rigphys_tissue_object(s, i) && !rp_tis_find(rt, i)) {
            if (rt->ntis == rt->tis_cap) {
                int cap = rt->tis_cap ? rt->tis_cap * 2 : 4;
                TisRt** nt = realloc(rt->tis, sizeof *nt * (size_t)cap);
                if (!nt) continue;
                rt->tis = nt;
                rt->tis_cap = cap;
            }
            TisRt* t = calloc(1, sizeof *t);
            if (!t) continue;
            snprintf(t->name, sizeof t->name, "%s", s->objects[i].name);
            t->object = i;
            t->live = INT_MIN;
            rt->tis[rt->ntis++] = t;
        }
    }
}

static bool scene_has_any(const Scene* s) {
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type == OBJ_ARMATURE && rigphys_armature_active(s, i)) return true;
        if (o->type == OBJ_MESH && rigphys_tissue_object(s, i)) return true;
    }
    return false;
}

// The physics' poses are pinned in the rig (rig_pin_set): what depends on a simulated bone (a deform bone copying a
// control, a child, a driver) is evaluated again on them, in the same frame. An armature not simulated any more (off,
// baked, removed) lets its pins go.
static bool release_stale_pins(Scene* s, const RigPhysRt* rt) {
    bool changed = false;
    for (int i = 0; i < s->object_count; i++) {
        Armature* a = s->objects[i].type == OBJ_ARMATURE ? object_armature(s, &s->objects[i]) : NULL;
        if (!a || !rig_pin_count(a)) continue;
        bool live = false;
        for (int k = 0; rt && k < rt->ndyn && !live; k++) live = rt->dyn[k]->object == i && dyn_setup_valid(s, rt->dyn[k]);
        if (!live || !rigphys_armature_active(s, i)) rig_pin_clear(a);
    }
    for (int i = 0; i < s->object_count; i++) {
        Armature* a = s->objects[i].type == OBJ_ARMATURE ? object_armature(s, &s->objects[i]) : NULL;
        if (a && rig_pins_changed(a)) changed = true;
    }
    return changed;
}

static void st_evaluate(Scene* s) {
    RigPhysRt* rt = rp_runtime(s, false);
    if (!rt && !scene_has_any(s)) {
        if (release_stale_pins(s, NULL)) rig_evaluate(s);
        return; // nothing to do: costs one pass over the objects
    }
    if (!rt) rt = rp_runtime(s, true);
    if (!rt) return;
    sync_runtimes(s, rt);
    for (int i = 0; i < rt->ndyn; i++)
        if (dyn_setup_valid(s, rt->dyn[i])) dyn_evaluate(s, rt->dyn[i]);
    if (release_stale_pins(s, rt)) rig_evaluate(s); // the rig again on the physics' poses
    for (int i = 0; i < rt->ntis; i++) tis_evaluate(s, rt->tis[i]); // after the bones: the fat follows the dynamics
}

void rigphys_reset(Scene* s, int object) {
    RigPhysRt* rt = rp_runtime(s, false);
    for (int i = 0; rt && i < rt->ndyn; i++)
        if (object < 0 || rt->dyn[i]->object == object) {
            rt->dyn[i]->cache.baked = false;
            rpc_init(&rt->dyn[i]->cache, s->frame_start, rt->dyn[i]->nstate);
        }
    for (int i = 0; rt && i < rt->ntis; i++)
        if (object < 0 || rt->tis[i]->object == object) {
            rt->tis[i]->cache.baked = false;
            rt->tis[i]->sim_key = 0;
        }
}

// --- Instances (the cache bar, Bake all): the simulated armatures, then the objects with fat ---------------------------------

static int st_count(const Scene* s) {
    RigPhysRt* rt = rp_runtime(s, false);
    if (!rt) return 0;
    int n = rt->ndyn;
    for (int i = 0; i < rt->ntis; i++) n += rt->tis[i]->any_fat;
    return n;
}

static bool instance_at(const Scene* s, int i, DynRt** d, TisRt** t) {
    RigPhysRt* rt = rp_runtime(s, false);
    *d = NULL, *t = NULL;
    if (!rt || i < 0) return false;
    if (i < rt->ndyn) {
        *d = rt->dyn[i];
        return true;
    }
    i -= rt->ndyn;
    for (int k = 0; k < rt->ntis; k++)
        if (rt->tis[k]->any_fat && i-- == 0) {
            *t = rt->tis[k];
            return true;
        }
    return false;
}

static void st_instance(const Scene* s, int i, char* name, int cap, int* object) {
    DynRt* d;
    TisRt* t;
    if (!instance_at(s, i, &d, &t)) {
        snprintf(name, (size_t)cap, "?");
        if (object) *object = -1;
        return;
    }
    if (d) snprintf(name, (size_t)cap, "%s (%s)", d->name, TR("física dos ossos"));
    else snprintf(name, (size_t)cap, "%s (%s)", t->name, TR("gordura"));
    if (object) *object = d ? d->object : t->object;
}

static RpCache* instance_cache(const Scene* s, int i) {
    DynRt* d;
    TisRt* t;
    if (!instance_at(s, i, &d, &t)) return NULL;
    return d ? &d->cache : &t->cache;
}

static void st_reset(Scene* s, int i) {
    if (i < 0) {
        rigphys_reset(s, -1);
        return;
    }
    DynRt* d;
    TisRt* t;
    if (!instance_at(s, i, &d, &t)) return;
    if (d) d->cache.baked = false, rpc_init(&d->cache, s->frame_start, d->nstate);
    else t->cache.baked = false, t->sim_key = 0;
}

static int st_frame_states(const Scene* s, int i, int start, int count, uint8_t* out) {
    RpCache* c = instance_cache(s, i);
    for (int k = 0; k < count; k++) {
        const RpFrame* f = c ? rpc_at_c(c, start + k) : NULL;
        out[k] = !f ? SIM_FRAME_NONE : (f->baked ? SIM_FRAME_BAKED : SIM_FRAME_CACHED);
    }
    return count;
}

static int pending_frame(Scene* s, int frame) {
    RigPhysRt* rt = rp_runtime(s, false);
    int from = INT_MAX;
    for (int i = 0; rt && i < rt->ndyn; i++) {
        if (!dyn_setup_valid(s, rt->dyn[i])) continue;
        int f = dyn_first_missing(s, rt->dyn[i], frame);
        if (f < from) from = f;
    }
    for (int i = 0; rt && i < rt->ntis; i++) {
        int f = tis_first_missing(s, rt->tis[i], frame);
        if (f < from) from = f;
    }
    return from;
}

static int st_pending(Scene* s, int frame) { return pending_frame(s, frame); }

static void eval_at(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// A jump: the frames between the last cached one and this one evaluated in order, as by playing.
static int st_catch_up(Scene* s, int frame) {
    RigPhysRt* rt = rp_runtime(s, false);
    if (!rt || rt->busy) return 0;
    int from = pending_frame(s, frame);
    if (from == INT_MAX || from >= frame) return 0;
    if (from < s->frame_start) from = s->frame_start;
    int count = 0;
    rt->busy = true;
    for (int k = from; k < frame; k++, count++) eval_at(s, k);
    rt->busy = false;
    s->frame_current = frame;
    return count;
}

static bool st_bake(Scene* s, int i, int task, char* err, int cap) {
    RpCache* c = instance_cache(s, i);
    if (err && cap > 0) err[0] = 0;
    if (!c) {
        if (err) snprintf(err, (size_t)cap, "%s", TR("Nada para assar"));
        return false;
    }
    RigPhysRt* rt = rp_runtime(s, false);
    int saved = s->frame_current, start = s->frame_start, end = s->frame_end > start ? s->frame_end : start;
    c->baked = false;
    rpc_truncate(c, start);
    rt->busy = true;
    bool ok = true;
    for (int f = start; f <= end; f++) {
        eval_at(s, f);
        if (task) task_set_progress(task, (float)(f - start + 1) / (float)(end - start + 1));
        if (task && task_cancel_requested(task)) {
            ok = false;
            if (err) snprintf(err, (size_t)cap, "%s", TR("Cancelado"));
            break;
        }
    }
    rt->busy = false;
    c = instance_cache(s, i); // the runtimes may have moved
    if (ok && c) {
        c->baked = true;
        for (int k = 0; k < c->count; k++) c->f[k].baked = c->f[k].st != NULL;
    }
    eval_at(s, saved);
    return ok;
}

static void st_free_bake(Scene* s, int i) {
    RpCache* c = instance_cache(s, i);
    if (!c) return;
    c->baked = false;
    for (int k = 0; k < c->count; k++) c->f[k].baked = 0;
}

void rigphys_info(const Scene* s, int object, RigPhysInfo* out) {
    memset(out, 0, sizeof *out);
    RigPhysRt* rt = rp_runtime(s, false);
    for (int i = 0; rt && i < rt->ndyn; i++) {
        DynRt* d = rt->dyn[i];
        if (object >= 0 && d->object != object) continue;
        out->dyn_bones += d->ndyn;
        out->chains += d->nroot;
        out->obstacles += d->ndyn ? d->obst_start[d->ndyn] : 0;
        for (int c = 0; c < d->ncol; c++) out->collider_tris += (int)d->col[c].nt;
        out->collider_meshes += d->ncol;
        out->frames_cached += rpc_frames(&d->cache);
        out->baked |= d->cache.baked;
        out->ms_step += d->ms;
        out->memory += rpc_memory(&d->cache);
        for (int c = 0; c < d->ncol; c++)
            out->memory += (size_t)d->col[c].nv * 2 * sizeof(vec3) + (size_t)d->col[c].nt * 20 + (size_t)d->col[c].nnode * sizeof(RpNode);
    }
    for (int i = 0; rt && i < rt->ntis; i++) {
        TisRt* t = rt->tis[i];
        if (object >= 0 && t->object != object) continue;
        out->regions += t->nreg;
        out->tissue_verts += (int)t->nent;
        out->frames_cached += rpc_frames(&t->cache);
        out->baked |= t->cache.baked;
        out->ms_step += t->ms;
        out->memory += rpc_memory(&t->cache) + (size_t)t->nent * sizeof(SkinTissueEnt);
    }
}

static void st_stats(const Scene* s, int i, SimStats* out) {
    DynRt* d;
    TisRt* t;
    memset(out, 0, sizeof *out);
    if (!instance_at(s, i, &d, &t)) return;
    RigPhysInfo info;
    rigphys_info(s, d ? d->object : t->object, &info);
    out->frames_cached = d ? rpc_frames(&d->cache) : rpc_frames(&t->cache);
    out->memory = info.memory;
    out->ms_step = d ? d->ms : t->ms;
    out->baked = d ? d->cache.baked : t->cache.baked;
    if (d) {
        out->elements = d->ndyn;
        snprintf(out->info, sizeof out->info, TR("%d ossos simulados em %d cadeias, %d triângulos de colisão"), d->ndyn, d->nroot,
                 info.collider_tris);
    } else {
        out->elements = t->nreg;
        snprintf(out->info, sizeof out->info, TR("%d regiões de músculo e gordura"), t->nreg);
    }
}

void rigphys_tissue_register_stage(void); // rigphys_tissue.c

void rigphys_sim_register(void) {
    SimType t;
    memset(&t, 0, sizeof t);
    t.id = "RIGPHYS";
    t.name = N_("Física do rig");
    t.icon = 0;
    t.stage = SIM_STAGE_TRANSFORMS;
    t.order = 50; // after the rigid bodies and the destruction (they move objects the bones may follow)
    t.count = st_count;
    t.instance = st_instance;
    t.evaluate = st_evaluate;
    t.catch_up = st_catch_up;
    t.reset = st_reset;
    t.bake = st_bake;
    t.free_bake = st_free_bake;
    t.frame_states = st_frame_states;
    t.stats = st_stats;
    t.scene_freed = scene_freed;
    t.pending = st_pending;
    sim_type_register(&t);
    rigphys_tissue_register_stage();
}

// --- Presets over the bones -----------------------------------------------------------------------------------------------

static bool any_selected(const Armature* a) {
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].select) return true;
    return false;
}

int rigphys_apply_tissue_preset(Armature* a, int preset, bool selected_only) {
    bool sel = selected_only && any_selected(a);
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bo = &a->bones[b];
        if (sel ? !bo->select : !bo->deform) continue;
        bone_tissue_preset(&bo->tissue, preset);
        n++;
    }
    return n;
}

int rigphys_apply_dyn_preset(Armature* a, int preset, bool selected_only) {
    bool sel = selected_only && any_selected(a);
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bo = &a->bones[b];
        if (sel && !bo->select) continue;
        if (!sel && !bo->dyn.enabled) continue;
        bool on = sel ? true : bo->dyn.enabled;
        bone_dynamics_preset(&bo->dyn, preset, v3_len(v3_sub(bo->tail, bo->head)));
        bo->dyn.enabled = on;
        n++;
    }
    return n;
}

// --- Files ------------------------------------------------------------------------------------------------------------------

void rigphys_write_bone(FILE* f, const Bone* b) {
    BoneDynamics dd;
    BoneTissue td;
    bone_dynamics_defaults(&dd);
    bone_tissue_defaults(&td);
    const BoneDynamics* d = &b->dyn;
    if (memcmp(&dd, d, offsetof(BoneDynamics, mode)) != 0)
        fprintf(f, "bonedyn %d %d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", d->enabled ? 1 : 0, d->collide_bones ? 1 : 0,
                d->collide_mesh ? 1 : 0, d->collider ? 1 : 0, d->stiffness, d->damping, d->gravity, d->inertia, d->drag,
                d->angle_limit, d->radius, d->wind);
    if (d->mode != dd.mode || d->jiggle_freq != dd.jiggle_freq || d->jiggle_damping != dd.jiggle_damping ||
        d->jiggle_range != dd.jiggle_range || d->jiggle_gravity != dd.jiggle_gravity || d->influence != dd.influence) // v86
        fprintf(f, "bonesim %d %.9g %.9g %.9g %.9g %.9g\n", d->mode, d->jiggle_freq, d->jiggle_damping, d->jiggle_range,
                d->jiggle_gravity, d->influence);
    if (memcmp(&td, &b->tissue, sizeof td) != 0) {
        const BoneTissue* t = &b->tissue;
        fprintf(f, "bonetis %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", t->muscle,
                t->flex, t->activation, t->volume, t->slide, t->center, t->length, t->side, t->spread, t->fat, t->fat_center,
                t->fat_radius, t->fat_offset, t->fat_freq, t->fat_damping, t->fat_gravity, t->fat_max);
    }
}

void rigphys_write_armature(FILE* f, const Armature* a) {
    ArmDynamics def;
    arm_dynamics_defaults(&def);
    const ArmDynamics* d = &a->dyn;
    if (memcmp(&def, d, offsetof(ArmDynamics, influence)) != 0)
        fprintf(f, "armdyn %d %d %d %d %d %d %.9g %.9g %.9g %.9g %.9g\n", d->enabled ? 1 : 0, d->collide_own ? 1 : 0,
                d->collide_others ? 1 : 0, d->show_capsules ? 1 : 0, d->substeps, d->iterations, d->gravity, d->wind, d->margin,
                d->exclude_weight, d->time_scale);
    if (d->influence != def.influence || d->show_animated || d->baked_keys) { // v86: the layers over the simulation
        char name[64];
        int n = 0;
        for (const char* p = d->bake_layer; *p && n < 63; p++) name[n++] = *p == '\n' || *p == '\r' ? ' ' : *p;
        name[n] = 0;
        fprintf(f, "armsim %.9g %d %d %s\n", d->influence, d->show_animated ? 1 : 0, d->baked_keys ? 1 : 0, name);
    }
}

bool rigphys_read_line(const char* line, Armature* a, Bone* b) {
    int e[6];
    float v[17];
    if (strncmp(line, "bonedyn ", 8) == 0 && b) {
        if (sscanf(line + 8, "%d %d %d %d %f %f %f %f %f %f %f %f", &e[0], &e[1], &e[2], &e[3], &v[0], &v[1], &v[2], &v[3], &v[4],
                   &v[5], &v[6], &v[7]) != 12)
            return false;
        BoneDynamics* d = &b->dyn;
        d->enabled = e[0] != 0, d->collide_bones = e[1] != 0, d->collide_mesh = e[2] != 0, d->collider = e[3] != 0;
        d->stiffness = v[0], d->damping = v[1], d->gravity = v[2], d->inertia = v[3], d->drag = v[4];
        d->angle_limit = v[5], d->radius = v[6], d->wind = v[7];
        return true;
    }
    if (strncmp(line, "bonetis ", 8) == 0 && b) {
        if (sscanf(line + 8, "%f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
                   &v[7], &v[8], &v[9], &v[10], &v[11], &v[12], &v[13], &v[14], &v[15], &v[16]) != 17)
            return false;
        BoneTissue* t = &b->tissue;
        t->muscle = v[0], t->flex = v[1], t->activation = v[2], t->volume = v[3], t->slide = v[4], t->center = v[5];
        t->length = v[6], t->side = v[7], t->spread = v[8], t->fat = v[9], t->fat_center = v[10], t->fat_radius = v[11];
        t->fat_offset = v[12], t->fat_freq = v[13], t->fat_damping = v[14], t->fat_gravity = v[15], t->fat_max = v[16];
        return true;
    }
    if (strncmp(line, "bonesim ", 8) == 0 && b) { // v86
        if (sscanf(line + 8, "%d %f %f %f %f %f", &e[0], &v[0], &v[1], &v[2], &v[3], &v[4]) != 6) return false;
        BoneDynamics* d = &b->dyn;
        d->mode = e[0] >= 0 && e[0] < BSIM_MODE_COUNT ? e[0] : BSIM_CHAIN;
        d->jiggle_freq = v[0], d->jiggle_damping = v[1], d->jiggle_range = v[2], d->jiggle_gravity = v[3], d->influence = v[4];
        return true;
    }
    if (strncmp(line, "armsim ", 7) == 0 && a) { // v86
        int used = 0;
        if (sscanf(line + 7, "%f %d %d %n", &v[0], &e[0], &e[1], &used) < 3) return false;
        ArmDynamics* d = &a->dyn;
        d->influence = v[0], d->show_animated = e[0] != 0, d->baked_keys = e[1] != 0;
        snprintf(d->bake_layer, sizeof d->bake_layer, "%s", used ? line + 7 + used : "");
        return true;
    }
    if (strncmp(line, "armdyn ", 7) == 0 && a) {
        if (sscanf(line + 7, "%d %d %d %d %d %d %f %f %f %f %f", &e[0], &e[1], &e[2], &e[3], &e[4], &e[5], &v[0], &v[1], &v[2],
                   &v[3], &v[4]) != 11)
            return false;
        ArmDynamics* d = &a->dyn;
        d->enabled = e[0] != 0, d->collide_own = e[1] != 0, d->collide_others = e[2] != 0, d->show_capsules = e[3] != 0;
        d->substeps = e[4], d->iterations = e[5];
        d->gravity = v[0], d->wind = v[1], d->margin = v[2], d->exclude_weight = v[3], d->time_scale = v[4];
        return true;
    }
    return false;
}
