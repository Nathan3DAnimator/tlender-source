// Shared code of the interchange formats (io_common.h): axes, options, report, appending an import scene, export
// helpers, paths and the material <-> PBR conversion.
#include "nla.h"
#include "io_common.h"
#include "shgroup.h"
#include "sequencer.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "imagelib.h"
#include "modifier_eval.h"
#include "armature.h"
#include "i18n.h"
#include "tasks.h"
#include "platform.h"
#include "rig.h"
#include "animprop.h"
#include "volume_object.h"
#include "particles.h"
#include "shots.h"
#include "movieclip.h"
#include "geonodes.h"
#include "modifier_types.h"

#ifdef _WIN32
#include <direct.h>
#include <wchar.h>
#endif

// --- Axes ------------------------------------------------------------------------------------

const char* io_axis_name(IoAxis a) {
    static const char* const names[IO_AXIS_COUNT] = { "X", "Y", "Z", "-X", "-Y", "-Z" };
    return a >= 0 && a < IO_AXIS_COUNT ? names[a] : "?";
}

vec3 io_axis_vec(IoAxis a) {
    float s = a >= IO_AXIS_NEG_X ? -1.0f : 1.0f;
    int k = (int)a % 3;
    return v3(k == 0 ? s : 0.0f, k == 1 ? s : 0.0f, k == 2 ? s : 0.0f);
}

mat4 io_axis_to_tlender(IoAxis forward, IoAxis up) {
    mat4 m = mat4_identity();
    if (forward < 0 || forward >= IO_AXIS_COUNT || up < 0 || up >= IO_AXIS_COUNT || forward % 3 == up % 3) return m;
    vec3 f = io_axis_vec(forward), u = io_axis_vec(up), r = v3_cross(f, u);
    // Rows r, f, u: the file's right/forward/up go to Tlender's X/Y/Z (column-major storage)
    vec3 rows[3] = { r, f, u };
    for (int i = 0; i < 3; i++) {
        m.m[0 * 4 + i] = rows[i].x;
        m.m[1 * 4 + i] = rows[i].y;
        m.m[2 * 4 + i] = rows[i].z;
    }
    return m;
}

mat4 io_axis_from_tlender(IoAxis forward, IoAxis up) {
    mat4 m = io_axis_to_tlender(forward, up), t = m;
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++) t.m[c * 4 + r] = m.m[r * 4 + c]; // a rotation: the inverse is the transpose
    return t;
}

// --- Options ---------------------------------------------------------------------------------

const char* io_path_mode_name(IoPathMode m) {
    switch (m) {
    case IO_PATH_ABSOLUTE: return N_("Absoluto");
    case IO_PATH_RELATIVE: return N_("Relativo");
    case IO_PATH_COPY: return N_("Copiar");
    case IO_PATH_EMBED: return N_("Embutir");
    default: return N_("Auto");
    }
}

void io_import_options_default(IoImportOptions* o) {
    memset(o, 0, sizeof *o);
    o->scale = 1.0f;
    o->forward = IO_AXIS_Y;
    o->up = IO_AXIS_Z;
    o->use_file_axes = true;
    o->materials = o->animation = o->armatures = o->cameras = o->lights = true;
    o->smooth_from_normals = true;
    o->merge_vertices = true;
    o->select_imported = true;
}

void io_export_options_default(IoExportOptions* o) {
    memset(o, 0, sizeof *o);
    o->scale = 1.0f;
    o->forward = IO_AXIS_Y;
    o->up = IO_AXIS_Z;
    o->normals = o->uvs = o->materials = true;
    o->armatures = o->animation = true;
    o->cameras = o->lights = true;
    o->frame_start = 1;
    o->frame_end = 0; // the scene's range
    o->frame_step = 1;
    o->path_mode = IO_PATH_AUTO;
    o->apply_modifiers = true;
}

const Mesh* io_export_mesh(const Scene* s, const Object* o, const IoExportOptions* opt) {
    if (!object_has_mesh(o) || o->mesh < 0 || o->mesh >= s->mesh_cap) return NULL;
    const Mesh* raw = &s->meshes[o->mesh]; // a curve's slot holds its evaluated mesh
    if (opt->apply_deform) {
        const Mesh* m = object_eval_mesh(s, o);
        return m ? m : raw;
    }
    // Apply Modifiers: the stack's result only when a modifier besides Armature / Cache makes geometry; otherwise the
    // mesh itself, so a skinned mesh keeps its rest shape and shape keys are written once (as morph targets)
    if (opt->apply_modifiers && o->type == OBJ_MESH && !o->deform_modifier && mods_object_uses_stack(s, (int)(o - s->objects), false)) {
        const Mesh* m = object_eval_mesh(s, o);
        return m ? m : raw;
    }
    return raw;
}

// --- Report ----------------------------------------------------------------------------------

void io_report_warn(IoReport* r, const char* fmt, ...) {
    if (!r) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    size_t n = strlen(r->warnings);
    if (n + strlen(line) + 2 > sizeof r->warnings) return;
    snprintf(r->warnings + n, sizeof r->warnings - n, "%s%s", n ? "\n" : "", line);
}

void io_report_summary(const IoReport* r, char* out, size_t cap) {
    if (!out || !cap) return;
    int n = snprintf(out, cap, TR("%d objetos, %d malhas, %d materiais, %d câmeras, %d luzes (%.1f ms)"), r->objects,
                     r->meshes, r->materials, r->cameras, r->lights, r->seconds * 1000.0);
    if (n > 0 && (size_t)n + 1 < cap && (r->armatures || r->actions)) {
        out[n++] = '\n';
        n += snprintf(out + n, cap - (size_t)n, TR("%d armatures (%d ossos), %d actions"), r->armatures, r->bones,
                      r->actions);
    }
    if (n > 0 && (size_t)n + 1 < cap && r->vertices) {
        out[n++] = '\n';
        n += snprintf(out + n, cap - (size_t)n, TR("%d vértices, %d faces"), r->vertices, r->faces);
    }
    if (n > 0 && (size_t)n + 1 < cap && r->frames) {
        out[n++] = '\n';
        snprintf(out + n, cap - (size_t)n, TR("%d quadros"), r->frames);
    }
}

// --- Import into the scene -------------------------------------------------------------------

typedef struct NameMap {
    char (*from)[TL_NAME_LEN];
    char (*to)[TL_NAME_LEN];
    int count;
} NameMap;

static const char* name_map(const NameMap* m, const char* name) {
    for (int i = 0; i < m->count; i++)
        if (strcmp(m->from[i], name) == 0) return m->to[i];
    return name;
}

static void rename_refs(BoneConstraint* k, const NameMap* objs, const NameMap* acts) {
    if (k->target_obj[0]) snprintf(k->target_obj, sizeof k->target_obj, "%s", name_map(objs, k->target_obj));
    if (k->type == CON_ACTION && k->act.action[0])
        snprintf(k->act.action, sizeof k->act.action, "%s", name_map(acts, k->act.action));
}

static bool name_taken(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return true;
    return false;
}

// "name", else "name.NNN" with the lowest free number among the scene's materials (like scene_add_material).
static void unique_material(const Scene* s, const char* base, char* out) {
    char stem[TL_MAT_NAME_LEN];
    snprintf(stem, sizeof stem, "%s", base && base[0] ? base : "Material");
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9' && stem[len - 2] >= '0' &&
        stem[len - 2] <= '9' && stem[len - 1] >= '0' && stem[len - 1] <= '9')
        stem[len - 4] = '\0';
    snprintf(out, TL_MAT_NAME_LEN, "%s", base && base[0] ? base : "Material");
    for (int n = 1; n <= s->material_count + 1; n++) {
        bool taken = false;
        for (int i = 0; i < s->material_count && !taken; i++) taken = strcmp(s->materials[i].name, out) == 0;
        if (!taken) return;
        snprintf(out, TL_MAT_NAME_LEN, "%.55s.%03d", stem, n);
    }
}

static bool grow_to(void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    void* q = realloc(*p, (size_t)need * elem);
    if (!q) return false;
    *p = q;
    *cap = need;
    return true;
}

// The animation layers above the base that objects of tmp use, on dst: the layer of the same name there, else a new
// one with tmp's settings (mode, weight and its keys, mute). layer_of[l]: the layer of dst for tmp's layer l (0 for the
// base), -1 when unused or dst's stack is full (those actions stay out, as before).
static void merge_layers(Scene* dst, const Scene* tmp, const int* act_of, int* layer_of) {
    for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) layer_of[l] = l == 0 ? 0 : -1;
    for (int l = 1; l < tmp->layer_count && l < TL_MAX_ANIM_LAYERS; l++) {
        bool used = false;
        for (int i = 0; i < tmp->object_count && !used; i++) { // the actions already moved to dst: act_of says which exist
            int a = tmp->objects[i].layer_action[l];
            used = a >= 0 && a < tmp->action_cap && act_of[a] >= 0;
        }
        if (!used) continue;
        const AnimLayer* L = &tmp->layers[l];
        for (int k = 1; k < dst->layer_count && layer_of[l] < 0; k++)
            if (strcmp(dst->layers[k].name, L->name) == 0) layer_of[l] = k;
        if (layer_of[l] >= 0) continue;
        int active = dst->layer_active;
        int k = anim_layer_add(dst, L->name, L->mode);
        dst->layer_active = active; // a link doesn't change where the keys go
        if (k < 0) continue;
        AnimLayer* D = &dst->layers[k];
        D->weight = L->weight;
        D->rot_mode = L->rot_mode;
        D->scale_mode = L->scale_mode;
        D->mute = L->mute;
        memcpy(D->color, L->color, sizeof D->color);
        fcurve_free(&D->weight_curve);
        fcurve_copy(&D->weight_curve, &L->weight_curve);
        layer_of[l] = k;
    }
}

bool io_scene_merge(Scene* dst, Scene* tmp, IoMergeMap* map) {
    if (map) memset(map, 0, sizeof *map);
    int base = dst->object_count;
    int nmesh = 0, narm = 0, nact = 0, ncurve = 0;
    for (int i = 0; i < tmp->curve_cap; i++) ncurve += tmp->curves[i].used;
    int nhair = 0;
    for (int i = 0; i < tmp->hair_cap; i++) nhair += tmp->hairs[i].used;
    int nvol = 0;
    for (int i = 0; i < tmp->volume_cap; i++) nvol += tmp->volumes[i].used;
    int ngp = 0;
    for (int i = 0; i < tmp->gpencil_cap; i++) ngp += tmp->gpencils[i].used;
    for (int i = 0; i < tmp->mesh_cap; i++) nmesh += tmp->meshes[i].used;
    for (int i = 0; i < tmp->armature_cap; i++) narm += tmp->armatures[i].used;
    for (int i = 0; i < tmp->action_cap; i++) nact += tmp->actions[i].used;
    RigData* r = &dst->rig;
    RigData* t = &tmp->rig;
    if (!scene_reserve_objects(dst, base + tmp->object_count) ||
        !scene_reserve_materials(dst, dst->material_count + tmp->material_count) ||
        !scene_reserve_meshes(dst, dst->mesh_cap + nmesh) || !scene_reserve_armatures(dst, dst->armature_cap + narm) ||
        !scene_reserve_curves(dst, dst->curve_cap + ncurve) ||
        !scene_reserve_hairs(dst, dst->hair_cap + nhair) ||
        !scene_reserve_volumes(dst, dst->volume_cap + nvol) ||
        !scene_reserve_gpencils(dst, dst->gpencil_cap + ngp) ||
        !grow_to((void**)&r->props, &r->prop_cap, r->prop_count + t->prop_count, sizeof *r->props) ||
        rig_pdata_append(r, t) == UINT32_MAX ||
        !grow_to((void**)&r->drivers, &r->driver_cap, r->driver_count + t->driver_count, sizeof *r->drivers) ||
        !grow_to((void**)&r->ocons, &r->ocon_cap, r->ocon_count + t->ocon_count, sizeof *r->ocons) ||
        !grow_to((void**)&dst->mods.items, &dst->mods.cap, dst->mods.count + tmp->mods.count, sizeof *dst->mods.items) ||
        !grow_to((void**)&dst->markers, &dst->marker_cap, dst->marker_count + tmp->marker_count, sizeof *dst->markers) ||
        !shgroups_reserve(dst, shgroup_count(tmp)))
        return false;
    int* mesh_of = calloc((size_t)tmp->mesh_cap + 1, sizeof(int));
    int* arm_of = calloc((size_t)tmp->armature_cap + 1, sizeof(int));
    int* curve_of = calloc((size_t)tmp->curve_cap + 1, sizeof(int));
    int* hair_of = calloc((size_t)tmp->hair_cap + 1, sizeof(int));
    int* vol_of = calloc((size_t)tmp->volume_cap + 1, sizeof(int));
    int* gp_of = calloc((size_t)tmp->gpencil_cap + 1, sizeof(int));
    int* act_of = calloc((size_t)tmp->action_cap + 1, sizeof(int));
    int* mat_of = calloc((size_t)tmp->material_count + 1, sizeof(int));
    NameMap objs = { calloc((size_t)tmp->object_count + 1, TL_NAME_LEN), calloc((size_t)tmp->object_count + 1, TL_NAME_LEN), 0 };
    NameMap acts = { calloc((size_t)nact + 1, TL_NAME_LEN), calloc((size_t)nact + 1, TL_NAME_LEN), 0 };
    bool ok = mesh_of && arm_of && act_of && mat_of && curve_of && hair_of && vol_of && gp_of && objs.from && objs.to && acts.from && acts.to;
    // Action slots (scene_add_action may grow the array): taken first, given back on failure
    if (ok) {
        for (int i = 0; i < tmp->action_cap; i++) act_of[i] = -1;
        for (int i = 0; i < tmp->action_cap; i++) {
            if (!tmp->actions[i].used) continue;
            act_of[i] = scene_add_action(dst, tmp->actions[i].name);
            if (act_of[i] < 0) {
                ok = false;
                break;
            }
        }
        if (!ok)
            for (int i = 0; i < tmp->action_cap; i++)
                if (act_of[i] >= 0) scene_remove_action(dst, act_of[i]);
    }
    if (ok) {
        for (int i = 0; i < tmp->action_cap; i++) {
            if (act_of[i] < 0) continue;
            Action* da = &dst->actions[act_of[i]];
            char name[TL_ACTION_NAME_LEN];
            memcpy(name, da->name, sizeof name);
            if (strcmp(name, tmp->actions[i].name) != 0) {
                snprintf(acts.from[acts.count], TL_NAME_LEN, "%s", tmp->actions[i].name);
                snprintf(acts.to[acts.count++], TL_NAME_LEN, "%s", name);
            }
            action_free(da);
            *da = tmp->actions[i];
            memcpy(da->name, name, sizeof name);
            memset(&tmp->actions[i], 0, sizeof tmp->actions[i]);
        }
        for (int i = 0; i < tmp->mesh_cap; i++) {
            mesh_of[i] = -1;
            if (!tmp->meshes[i].used) continue;
            int slot = scene_alloc_mesh(dst); // a free slot exists: reserved above
            dst->meshes[slot] = tmp->meshes[i];
            memset(&tmp->meshes[i], 0, sizeof tmp->meshes[i]);
            mesh_of[i] = slot;
        }
        for (int i = 0; i < tmp->armature_cap; i++) {
            arm_of[i] = -1;
            if (!tmp->armatures[i].used) continue;
            int slot = scene_alloc_armature(dst);
            armature_free(&dst->armatures[slot]);
            armature_rig_free(&tmp->armatures[i]); // the evaluation plan names objects of the import scene
            dst->armatures[slot] = tmp->armatures[i];
            memset(&tmp->armatures[i], 0, sizeof tmp->armatures[i]);
            arm_of[i] = slot;
        }
        for (int i = 0; i < tmp->curve_cap; i++) { // curves move whole (their objects' evaluations come with the meshes)
            curve_of[i] = -1;
            if (!tmp->curves[i].used) continue;
            int slot = scene_alloc_curve(dst);
            curve_free(&dst->curves[slot]);
            dst->curves[slot] = tmp->curves[i];
            memset(&tmp->curves[i], 0, sizeof tmp->curves[i]);
            curve_of[i] = slot;
        }
        for (int i = 0; i < tmp->hair_cap; i++) { // hair moves whole too (its runtime is made again)
            hair_of[i] = -1;
            if (!tmp->hairs[i].used) continue;
            int slot = scene_alloc_hair(dst);
            hair_free(&dst->hairs[slot]);
            dst->hairs[slot] = tmp->hairs[i];
            memset(&tmp->hairs[i], 0, sizeof tmp->hairs[i]);
            hair_of[i] = slot;
        }
        for (int i = 0; i < tmp->gpencil_cap; i++) { // Grease Pencil data moves whole, with a new uid (its GPU caches)
            gp_of[i] = -1;
            if (!tmp->gpencils[i].used) continue;
            int slot = 0; // a free slot exists: reserved above (not scene_alloc_gpencil, which allocates a layer)
            while (slot < dst->gpencil_cap && dst->gpencils[slot].used) slot++;
            dst->gpencils[slot] = tmp->gpencils[i];
            dst->gpencils[slot].uid = gp_new_uid();
            memset(&tmp->gpencils[i], 0, sizeof tmp->gpencils[i]);
            gp_of[i] = slot;
        }
        for (int i = 0; i < tmp->volume_cap; i++) { // volume data (POD; the uid keeps its caches)
            vol_of[i] = -1;
            if (!tmp->volumes[i].used) continue;
            int slot = scene_alloc_volume(dst);
            dst->volumes[slot] = tmp->volumes[i];
            dst->volumes[slot].refcount = 0;
            for (int k = 0; k < dst->volume_cap; k++) // a paste into the scene it came from: its own caches
                if (k != slot && dst->volumes[k].used && dst->volumes[k].uid == dst->volumes[slot].uid) dst->volumes[slot].uid = volume_new_uid();
            vol_of[i] = slot;
        }
        for (int i = 0; i < tmp->material_count; i++) {
            char name[TL_MAT_NAME_LEN];
            unique_material(dst, tmp->materials[i].name, name);
            int mi = dst->material_count++;
            dst->materials[mi] = tmp->materials[i];
            memcpy(dst->materials[mi].name, name, sizeof name);
            mat_of[i] = mi;
        }
        tmp->material_count = 0;
        shgroups_move(dst, tmp); // the shader node groups: the same groups, so the moved trees need no change
        int layer_of[TL_MAX_ANIM_LAYERS];
        merge_layers(dst, tmp, act_of, layer_of);
        for (int i = 0; i < tmp->object_count; i++) {
            Object src = tmp->objects[i];
            Object* o = scene_new_object(dst, src.type, name_taken(dst, src.name) ? src.name : NULL, v3(0, 0, 0));
            char name[TL_NAME_LEN];
            memcpy(name, o->name[0] ? o->name : src.name, sizeof name);
            if (strcmp(name, src.name) != 0) {
                snprintf(objs.from[objs.count], TL_NAME_LEN, "%s", src.name);
                snprintf(objs.to[objs.count++], TL_NAME_LEN, "%s", name);
            }
            *o = src;
            memcpy(o->name, name, sizeof name);
            if (o->parent >= 0) o->parent += base;
            if (o->deform_armature >= 0) o->deform_armature += base;
            if (o->mesh >= 0) o->mesh = mesh_of[o->mesh];
            if (o->type == OBJ_ARMATURE && o->armature >= 0) o->armature = arm_of[o->armature];
            if (o->type == OBJ_CURVE && o->curve >= 0) o->curve = curve_of[o->curve];
            if (o->type == OBJ_HAIR) o->hair = o->hair >= 0 && o->hair < tmp->hair_cap ? hair_of[o->hair] : -1;
            if (o->type == OBJ_GPENCIL) o->gpencil = o->gpencil >= 0 && o->gpencil < tmp->gpencil_cap ? gp_of[o->gpencil] : -1;
            if (o->type == OBJ_VOLUME) {
                o->volume = o->volume >= 0 && o->volume < tmp->volume_cap ? vol_of[o->volume] : -1;
                if (o->volume >= 0) dst->volumes[o->volume].refcount++;
            }
            for (int k = 0; k < TL_MAX_SLOTS; k++)
                if (o->mat_slots[k] >= 0) o->mat_slots[k] = mat_of[o->mat_slots[k]];
            // The actions of its animation layers: the base, and each layer above it on the destination's layer of
            // the same name (made when missing: merge_layers)
            for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) o->layer_action[l] = -1;
            for (int l = 0; l < tmp->layer_count && l < TL_MAX_ANIM_LAYERS; l++) {
                int a = src.layer_action[l], dl = layer_of[l];
                if (a >= 0 && a < tmp->action_cap && act_of[a] >= 0 && dl >= 0) o->layer_action[dl] = act_of[a];
            }
            o->anim_graph = -1;
            o->anim_graph_on = false;
        }
        for (int i = base; i < dst->object_count; i++) { // the imported cameras' focus objects (renamed too)
            CameraSettings* c = &dst->objects[i].cam;
            if (c->focus_object[0]) {
                char to[TL_NAME_LEN];
                snprintf(to, sizeof to, "%s", name_map(&objs, c->focus_object));
                snprintf(c->focus_object, sizeof c->focus_object, "%s", to);
            }
        }
        nla_merge(dst, tmp, base, act_of, tmp->action_cap); // the imported NLA tracks (nla.h)
        scene_colls_merge(dst, tmp, base); // the imported collections under the active one
        rigid_world_merge(dst, tmp, base); // the rigid body world and constraints (rigidbody.c)
        // Names the imported constraints refer to
        for (int i = 0; i < tmp->armature_cap; i++) {
            if (arm_of[i] < 0) continue;
            Armature* a = &dst->armatures[arm_of[i]];
            for (int b = 0; b < a->bone_count; b++) {
                for (int k = 0; k < a->bones[b].con_count; k++) rename_refs(&a->bones[b].cons[k], &objs, &acts);
                Bone* bn = &a->bones[b]; // and the custom shape objects
                char to[TL_BONE_NAME_LEN];
                snprintf(to, sizeof to, "%s", name_map(&objs, bn->shape_object));
                memcpy(bn->shape_object, to, sizeof to);
            }
        }
        for (int i = 0; i < tmp->curve_cap; i++) { // bevel and taper objects by name
            if (curve_of[i] < 0) continue;
            Curve* cu = &dst->curves[curve_of[i]];
            char to[TL_CURVE_NAME_LEN];
            snprintf(to, sizeof to, "%s", name_map(&objs, cu->bevel_object));
            memcpy(cu->bevel_object, to, sizeof to);
            snprintf(to, sizeof to, "%s", name_map(&objs, cu->taper_object));
            memcpy(cu->taper_object, to, sizeof to);
        }
        for (int i = 0; i < tmp->hair_cap; i++) { // the surface and the instanced objects by name
            if (hair_of[i] < 0) continue;
            Hair* h = &dst->hairs[hair_of[i]];
            char to[TL_HAIR_NAME_LEN];
            snprintf(to, sizeof to, "%s", name_map(&objs, h->surface));
            memcpy(h->surface, to, sizeof to);
            for (int k = 0; k < h->inst_count; k++) {
                snprintf(to, sizeof to, "%s", name_map(&objs, h->inst_objects[k]));
                memcpy(h->inst_objects[k], to, sizeof to);
            }
        }
        // Rig data: object indices shift by base
        // the texts and arrays were appended at the end of dst's (rig_pdata_append above)
        uint32_t pdata_base = t->pdata_len ? r->pdata_len - t->pdata_len : 0;
        for (int i = 0; i < t->prop_count; i++) {
            CustomProp p = t->props[i];
            if (p.object == TL_OWNER_SCENE && strcmp(p.bone, TL_PROP_TEXT) == 0) { // a Text datablock comes too
                if (p.data_len) p.data_off += pdata_base;
                r->props[r->prop_count++] = p;
                continue;
            }
            if (p.object == TL_OWNER_SCENE && p.bone[0] == TL_PROP_MATERIAL) { // a material's: by its name here
                int mi = -1;
                for (int k = 0; k < tmp->material_count && mi < 0; k++)
                    if (strcmp(tmp->materials[k].name, p.bone + 1) == 0) mi = k;
                int di = mi >= 0 && map ? map->material_of[mi] : -1;
                if (di < 0 || di >= dst->material_count) continue;
                snprintf(p.bone, sizeof p.bone, "%c%s", TL_PROP_MATERIAL, dst->materials[di].name);
                if (p.data_len) p.data_off += pdata_base;
                r->props[r->prop_count++] = p;
                continue;
            }
            if (p.object == TL_OWNER_SCENE) continue; // the appended file's scene settings stay out (as its drivers)
            p.object += base;
            if (p.data_len) p.data_off += pdata_base;
            r->props[r->prop_count++] = p;
        }
        for (int i = 0; i < t->driver_count; i++) {
            Driver d = t->drivers[i];
            if (d.object == TL_OWNER_SCENE) { // the appended file's scene settings stay out: so do their drivers
                fcurve_free(&d.curve);
                continue;
            }
            d.object += base;
            for (int v = 0; v < d.var_count; v++)
                for (int k = 0; k < 2; k++)
                    if (d.vars[v].t[k].object >= 0) d.vars[v].t[k].object += base;
            r->drivers[r->driver_count++] = d;
        }
        t->driver_count = 0; // their curves moved
        for (int i = 0; i < t->ocon_count; i++) {
            ObjConstraint oc = t->ocons[i];
            oc.object += base;
            rename_refs(&oc.c, &objs, &acts);
            r->ocons[r->ocon_count++] = oc;
        }
        int first_mod = dst->mods.count;
        // Modifier stacks: owners and referenced objects shift by base
        for (int i = 0; i < tmp->mods.count; i++) {
            Modifier md = tmp->mods.items[i];
            mods_shift_objects(&md, base);
            dst->mods.items[dst->mods.count++] = md;
        }
        particles_merge(dst, tmp, base, first_mod); // the particle systems (their stack items follow the new uids)
        // M2e: the Geometry Nodes groups (named again when the target has the name: the merged modifiers follow)
        for (int i = 0; tmp->geo_groups && i < tmp->geo_groups->count; i++) {
            GeoGroup* g = &tmp->geo_groups->items[i];
            char nm[GEO_GROUP_NAME_LEN];
            snprintf(nm, sizeof nm, "%s", g->name);
            for (int k = 1; geogroup_find(dst, nm) >= 0 && k < 1000; k++) snprintf(nm, sizeof nm, "%.*s.%03d", GEO_GROUP_NAME_LEN - 6, g->name, k);
            if (!geogroup_append_loaded(dst, nm, g->tree)) break;
            g->tree = NULL; // taken over
            for (int m = first_mod; strcmp(nm, g->name) != 0 && m < dst->mods.count; m++)
                if (dst->mods.items[m].type == MOD_GEOMETRY_NODES && strcmp(dst->mods.items[m].nodes.group, g->name) == 0)
                    snprintf(dst->mods.items[m].nodes.group, sizeof dst->mods.items[m].nodes.group, "%s", nm);
        }
        mods_touch(dst);
        rig_touch(dst);
        for (int i = 0; i < tmp->marker_count; i++) {
            char cam[TL_NAME_LEN] = ""; // the camera it is bound to, renamed with the objects
            if (tmp->markers[i].camera[0]) snprintf(cam, sizeof cam, "%s", name_map(&objs, tmp->markers[i].camera));
            // The same marker (name and frame) is not added twice; one the target has without a camera takes the
            // camera (a cut is never lost). With another camera it is another cut: added.
            bool dup = false;
            for (int k = 0; k < dst->marker_count && !dup; k++) {
                TimeMarker* d = &dst->markers[k];
                if (d->frame != tmp->markers[i].frame || strcmp(d->name, tmp->markers[i].name) != 0) continue;
                if (!cam[0] || strcmp(d->camera, cam) == 0) dup = true;
                else if (!d->camera[0]) snprintf(d->camera, sizeof d->camera, "%s", cam), dup = true;
            }
            if (dup) continue;
            TimeMarker* mk = &dst->markers[dst->marker_count++];
            *mk = tmp->markers[i];
            snprintf(mk->camera, sizeof mk->camera, "%s", cam);
        }
        if (tmp->lock_markers) dst->lock_markers = true;
        // The shots (the cuts of a sequencer's Scene strips): added, their cameras renamed with the objects
        if (tmp->shots && tmp->shots->count) {
            bool had = dst->shots && dst->shots->count;
            ShotList* l = shots_ensure(dst);
            for (int i = 0; l && i < tmp->shots->count && l->count < TL_MAX_SHOTS; i++) {
                const Shot* sh = &tmp->shots->shots[i];
                int k = shot_add(dst, sh->name, sh->start, sh->end, -1);
                if (k < 0) break;
                Shot* d = &l->shots[k];
                if (sh->camera[0]) snprintf(d->camera, sizeof d->camera, "%s", name_map(&objs, sh->camera));
                snprintf(d->take, sizeof d->take, "%s", sh->take);
                d->enabled = sh->enabled;
            }
            if (l && !had) l->use = tmp->shots->use;
        }
        // The movie clips with their tracking (named again when the target has the name: the Camera Solvers follow)
        for (int i = 0; tmp->tracking && i < tmp->tracking->clip_count; i++) {
            TrackingData* td = tracking_ensure(dst);
            if (!td) break;
            if (td->clip_count == td->clip_cap) {
                int nc = td->clip_cap ? td->clip_cap * 2 : 4;
                MovieClip* n = realloc(td->clips, sizeof *n * (size_t)nc);
                if (!n) break;
                td->clips = n;
                td->clip_cap = nc;
            }
            MovieClip* mc = &td->clips[td->clip_count];
            *mc = tmp->tracking->clips[i]; // moved: the import scene's copy is left empty
            memset(&tmp->tracking->clips[i], 0, sizeof tmp->tracking->clips[i]);
            char nm[TL_CLIP_NAME_LEN];
            snprintf(nm, sizeof nm, "%s", mc->name);
            for (int k = 1; k < 1000 && clip_find(dst, nm) >= 0; k++) snprintf(nm, sizeof nm, "%.*s.%03d", TL_CLIP_NAME_LEN - 6, mc->name, k);
            for (int k = 0; strcmp(nm, mc->name) != 0 && k < r->ocon_count; k++) {
                BoneConstraint* kc = &r->ocons[k].c;
                if (r->ocons[k].object >= base && kc->type == CON_CAMERA_SOLVER && strcmp(kc->solver.clip, mc->name) == 0)
                    snprintf(kc->solver.clip, sizeof kc->solver.clip, "%s", nm);
            }
            snprintf(mc->name, sizeof mc->name, "%s", nm);
            if (td->active_clip < 0 && tmp->tracking->active_clip == i) td->active_clip = td->clip_count;
            td->clip_count++;
        }
        // The tile lists of the UDIM images the importer read (the other images come back from the nodes in imagelib_sync)
        for (int i = 0; i < tmp->image_count; i++) {
            const SceneImage* si = &tmp->images[i];
            bool animated = imagelib_video_kind(si) != VIDEO_NONE; // and the movies / sequences with their frames
            if ((!si->tile_count && !animated) || imagelib_find(dst, si->path) >= 0) continue;
            int k = imagelib_add(dst, si->path, si->name, si->colorspace);
            if (k >= 0 && si->tile_count) imagelib_set_tiles(dst, k, si->tiles, si->tile_count, si->active_tile);
            if (k >= 0 && animated) {
                dst->images[k].source = si->source;
                dst->images[k].user = si->user;
            }
        }
    }
    if (ok && map) {
        map->mesh_of = mesh_of;
        map->material_of = mat_of;
        mesh_of = mat_of = NULL;
    }
    free(mesh_of);
    free(arm_of);
    free(hair_of);
    free(curve_of);
    free(vol_of);
    free(gp_of);
    free(act_of);
    free(mat_of);
    free(objs.from);
    free(objs.to);
    free(acts.from);
    free(acts.to);
    if (ok && !dst->comp_tree && tmp->comp_tree) { // the compositing tree when the scene has none (Blender: per scene)
        dst->comp_tree = tmp->comp_tree;
        dst->use_compositing = tmp->use_compositing;
        tmp->comp_tree = NULL;
    }
    if (ok && !dst->sim_tree && tmp->sim_tree) { // the simulation nodes too (their objects came with the scene)
        dst->sim_tree = tmp->sim_tree;
        tmp->sim_tree = NULL;
    }
    if (ok && tmp->seq && tmp->seq->strip_count) ok = seq_append(scene_sequencer(dst), tmp->seq); // the sound strips
    return ok;
}

bool io_import_finish(Scene* s, Scene* tmp, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    IoReport local;
    if (!rep) {
        memset(&local, 0, sizeof local);
        rep = &local;
    }
    task_step(0.9f); // into the scene, then evaluated
    if (task_cancelled()) { // M6d: the cancel button while the file was read: the target stays as it was
        scene_clear(tmp);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Importação cancelada."));
        return false;
    }
    int first = s->object_count;
    rep->objects = tmp->object_count;
    rep->cameras = rep->lights = rep->meshes = rep->armatures = rep->actions = 0;
    for (int i = 0; i < tmp->object_count; i++) {
        rep->cameras += tmp->objects[i].type == OBJ_CAMERA;
        rep->lights += tmp->objects[i].type == OBJ_LIGHT;
    }
    for (int i = 0; i < tmp->mesh_cap; i++) rep->meshes += tmp->meshes[i].used;
    for (int i = 0; i < tmp->armature_cap; i++) rep->armatures += tmp->armatures[i].used;
    for (int i = 0; i < tmp->action_cap; i++) rep->actions += tmp->actions[i].used;
    rep->materials = tmp->material_count;
    if (!io_scene_merge(s, tmp, NULL)) { // nothing moved: s is as it was
        scene_clear(tmp);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    scene_clear(tmp);
    if (!opt || opt->select_imported) {
        for (int i = 0; i < first; i++) s->objects[i].selected = false;
        int root = -1;
        for (int i = first; i < s->object_count; i++) {
            s->objects[i].selected = s->objects[i].visible;
            if (root < 0 && s->objects[i].parent < 0 && s->objects[i].visible) root = i;
        }
        if (root < 0 && s->object_count > first) root = first;
        if (root >= 0) s->active = root;
    } else {
        for (int i = first; i < s->object_count; i++) s->objects[i].selected = false;
    }
    task_step(0.95f); // merged; the evaluation next
    rig_invalidate(s);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    scene_evaluate(s, -1);
    return true;
}

// --- Export helpers ----------------------------------------------------------------------------

bool* io_export_object_mask(const Scene* s, const IoExportOptions* opt) {
    bool* m = calloc((size_t)s->object_count + 1, sizeof(bool));
    if (!m) return NULL;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        m[i] = (!opt->selected_only || o->selected) && (!opt->visible_only || o->visible);
        if (o->type == OBJ_CAMERA && !opt->cameras) m[i] = false;
        if (o->type == OBJ_LIGHT && !opt->lights) m[i] = false;
        if (o->type == OBJ_ARMATURE && !opt->armatures) m[i] = false;
        if (o->type == OBJ_GPENCIL) m[i] = false; // Grease Pencil is not exported (the core, plan F7)
    }
    if (opt->armatures && !opt->apply_deform) // the skeletons the written meshes are skinned to
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (m[i] && o->type == OBJ_MESH && o->deform_modifier && o->deform_armature >= 0 &&
                o->deform_armature < s->object_count)
                m[o->deform_armature] = true;
        }
    return m;
}

void io_export_frames(const Scene* s, const IoExportOptions* opt, int* start, int* end, int* step) {
    int a = opt->frame_start, b = opt->frame_end;
    if (b < a) {
        a = s->frame_start;
        b = s->frame_end;
    }
    if (b < a) b = a;
    *start = a;
    *end = b;
    *step = opt->frame_step >= 1 ? opt->frame_step : 1;
}

// --- Paths -----------------------------------------------------------------------------------

static bool is_sep(char c) { return c == '/' || c == '\\'; }

static bool is_absolute(const char* p) {
    return is_sep(p[0]) || (isalpha((unsigned char)p[0]) && p[1] == ':');
}

void io_dirname(const char* path, char* out, size_t cap) {
    snprintf(out, cap, "%s", path ? path : "");
    char* slash = NULL;
    for (char* p = out; *p; p++)
        if (is_sep(*p)) slash = p;
    if (slash) *slash = '\0';
    else snprintf(out, cap, ".");
}

void io_resolve_path(const char* file_dir, const char* stored, char* out, size_t cap) {
    if (!stored || !stored[0]) {
        snprintf(out, cap, "%s", "");
        return;
    }
    const char* p = stored;
    if (p[0] == '/' && p[1] == '/') p += 2; // Blender's "//relative"
    else if (is_absolute(p)) {
        snprintf(out, cap, "%s", p);
        return;
    }
    while (p[0] == '.' && is_sep(p[1])) p += 2;
    snprintf(out, cap, "%s/%s", file_dir && file_dir[0] ? file_dir : ".", p);
}

static _Thread_local IoPathBase t_base;

static int path_char(int c) {
#ifdef _WIN32
    if (c == '\\') return '/';
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
#else
    return c;
#endif
}

const char* io_path_under(const char* dir, const char* path) {
    if (!dir || !dir[0] || !path || !path[0]) return NULL;
    size_t n = strlen(dir);
    while (n > 1 && is_sep(dir[n - 1])) n--;
    for (size_t i = 0; i < n; i++)
        if (path_char((unsigned char)dir[i]) != path_char((unsigned char)path[i])) return NULL;
    if (!is_sep(path[n])) return NULL;
    const char* rest = path + n;
    while (is_sep(*rest)) rest++;
    return *rest ? rest : NULL;
}

IoPathBase io_path_base_push(const char* tlend_path, bool relative) {
    IoPathBase prev = t_base;
    t_base.dir[0] = '\0';
    t_base.relative = relative;
    if (tlend_path && tlend_path[0]) {
        io_dirname(tlend_path, t_base.dir, sizeof t_base.dir);
        if (strcmp(t_base.dir, ".") == 0 || !is_absolute(t_base.dir)) t_base.dir[0] = '\0'; // a bare name: no folder
    }
    return prev;
}

void io_path_base_pop(const IoPathBase* prev) { t_base = *prev; }

void io_path_store(const char* path, char* out, size_t cap) {
    const char* rest = t_base.relative && t_base.dir[0] && path && !(path[0] == '/' && path[1] == '/')
                           ? io_path_under(t_base.dir, path) : NULL;
    if (!rest) {
        snprintf(out, cap, "%s", path ? path : "");
        return;
    }
    size_t n = (size_t)snprintf(out, cap, "//%s", rest);
    for (size_t i = 2; i < n && i < cap; i++)
        if (out[i] == '\\') out[i] = '/';
}

void io_path_load(const char* stored, char* out, size_t cap) {
    if (stored && stored[0] == '/' && stored[1] == '/' && t_base.dir[0]) {
        const char* rest = stored + 2;
        while (rest[0] == '.' && is_sep(rest[1])) rest += 2;
#ifdef _WIN32
        size_t n = (size_t)snprintf(out, cap, "%s\\%s", t_base.dir, rest);
        for (size_t i = 0; i < n && i < cap; i++)
            if (out[i] == '/') out[i] = '\\';
#else
        snprintf(out, cap, "%s/%s", t_base.dir, rest);
#endif
        return;
    }
    snprintf(out, cap, "%s", stored ? stored : "");
}

bool io_make_dir(const char* path) {
#ifdef _WIN32
    wchar_t w[1024];
    size_t n = 0;
    for (const unsigned char* p = (const unsigned char*)path; *p && n + 2 < 1024;) { // UTF-8 -> UTF-16
        uint32_t cp = *p++;
        int extra = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
        if (extra) cp &= 0x3Fu >> extra;
        for (int k = 0; k < extra && (*p & 0xC0) == 0x80; k++) cp = cp << 6 | (*p++ & 0x3Fu);
        if (cp >= 0x10000) {
            cp -= 0x10000;
            w[n++] = (wchar_t)(0xD800 + (cp >> 10));
            w[n++] = (wchar_t)(0xDC00 + (cp & 0x3FF));
        } else {
            w[n++] = (wchar_t)cp;
        }
    }
    w[n] = 0;
    return _wmkdir(w) == 0 || errno == EEXIST;
#else
    (void)path;
    return false;
#endif
}

void io_embedded_dir(const char* file_path, char* out, size_t cap) {
    char dir[1024], stem[256];
    io_dirname(file_path, dir, sizeof dir);
    const char* base = file_path;
    for (const char* p = file_path; *p; p++)
        if (is_sep(*p)) base = p + 1;
    snprintf(stem, sizeof stem, "%s", base[0] ? base : "import");
    char* dot = strrchr(stem, '.');
    if (dot && dot != stem) *dot = '\0';
    snprintf(out, cap, "%s/%s_textures", dir, stem);
    if (io_make_dir(out)) return;
    char cfg[900];
    out[0] = '\0';
    if (!tl_config_dir(cfg, sizeof cfg)) return;
    char tex[1000];
    snprintf(tex, sizeof tex, "%s/textures", cfg);
    io_make_dir(tex);
    snprintf(out, cap, "%s/%s", tex, stem);
    if (!io_make_dir(out)) out[0] = '\0';
}

static bool same_file_bytes(const char* path, const uint8_t* data, size_t len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    // another size: not the same file, without reading it (A8: a folder of extracted images on a network drive)
    if (_fseeki64(f, 0, SEEK_END) == 0 && _ftelli64(f) != (long long)len) {
        fclose(f);
        return false;
    }
    _fseeki64(f, 0, SEEK_SET);
    bool same = true;
    uint8_t buf[65536];
    size_t at = 0, n;
    while (same && (n = fread(buf, 1, sizeof buf, f)) > 0) {
        if (at + n > len || memcmp(buf, data + at, n) != 0) same = false;
        at += n;
    }
    fclose(f);
    return same && at == len;
}

bool io_extract_file(const char* dir, const char* name, const char* ext, const void* data, size_t len, char* out,
                     size_t cap) {
    char nm[128];
    snprintf(nm, sizeof nm, "%.100s", name && name[0] ? name : "image");
    // A long name is cut to fit the path (dir / name.NNN.ext)
    long room = (long)cap - (long)strlen(dir) - (long)strlen(ext) - 7;
    if (room < 8) {
        if (cap) out[0] = '\0';
        return false;
    }
    if ((long)strlen(nm) > room) nm[room] = '\0';
    for (char* p = nm; *p; p++)
        if (strchr("<>:\"/\\|?*", *p) || (unsigned char)*p < 32) *p = '_';
    for (int n = 0; n < 1000; n++) {
        int w = n ? snprintf(out, cap, "%s/%s.%03d.%s", dir, nm, n, ext) : snprintf(out, cap, "%s/%s.%s", dir, nm, ext);
        if (w < 0 || (size_t)w >= cap) break;
        FILE* f = tl_fopen(out, "rb");
        if (f) {
            fclose(f);
            if (same_file_bytes(out, data, len)) return true; // written before (the same file imported again)
            continue;
        }
        char tmp[2100];
        snprintf(tmp, sizeof tmp, "%s.tmp", out);
        f = tl_fopen(tmp, "wb");
        if (!f) break;
        bool ok = fwrite(data, 1, len, f) == len;
        if (fclose(f) != 0) ok = false;
        if (ok) ok = tl_replace_file(tmp, out);
        if (!ok) tl_remove_file(tmp);
        if (ok) return true;
        break;
    }
    if (cap) out[0] = '\0';
    return false;
}

const char* io_image_ext_of(const void* data, size_t len) {
    const uint8_t* p = data;
    if (len >= 8 && memcmp(p, "\x89PNG", 4) == 0) return "png";
    if (len >= 3 && p[0] == 0xFF && p[1] == 0xD8) return "jpg";
    if (len >= 4 && memcmp(p, "\x76\x2F\x31\x01", 4) == 0) return "exr";
    if (len >= 10 && (memcmp(p, "#?RADIANCE", 10) == 0 || memcmp(p, "#?RGBE", 6) == 0)) return "hdr";
    if (len >= 2 && p[0] == 'B' && p[1] == 'M') return "bmp";
    if (len >= 4 && (memcmp(p, "II*\0", 4) == 0 || memcmp(p, "MM\0*", 4) == 0)) return "tif";
    if (len >= 12 && memcmp(p, "RIFF", 4) == 0 && memcmp(p + 8, "WEBP", 4) == 0) return "webp";
    if (len >= 18 && (p[2] == 2 || p[2] == 10 || p[2] == 3 || p[2] == 11) && p[1] <= 1) return "tga"; // weak: last
    return NULL;
}

// Case-insensitive prefix match of a folder (Windows paths), with either separator.
static size_t dir_prefix(const char* dir, const char* path) {
    size_t i = 0;
    for (; dir[i]; i++) {
        char a = dir[i], b = path[i];
        if (is_sep(a) && is_sep(b)) continue;
        if (tolower((unsigned char)a) != tolower((unsigned char)b)) return 0;
    }
    return is_sep(path[i]) ? i + 1 : 0;
}

static void relative_path(const char* from_dir, const char* to, char* out, size_t cap) {
    // Common leading folders (case-insensitive, either separator), then ".." for each folder of from_dir left
    size_t i = 0, last = 0, flen = strlen(from_dir);
    for (;;) {
        char a = from_dir[i], b = to[i];
        if (a == '\0') {
            if (is_sep(b)) last = i + 1;
            break;
        }
        if (is_sep(a) && is_sep(b)) {
            last = ++i;
            continue;
        }
        if (tolower((unsigned char)a) != tolower((unsigned char)b)) break;
        i++;
    }
    if (last == 0) { // another drive
        snprintf(out, cap, "%s", to);
        return;
    }
    size_t n = 0;
    out[0] = '\0';
    if (last <= flen && from_dir[last]) {
        n += (size_t)snprintf(out + n, n < cap ? cap - n : 0, "../");
        for (const char* c = from_dir + last; *c; c++)
            if (is_sep(*c) && c[1]) n += (size_t)snprintf(out + n, n < cap ? cap - n : 0, "../");
    }
    if (n < cap) snprintf(out + n, cap - n, "%s", to + last);
}

static bool copy_file(const char* src, const char* dst) {
    FILE* in = tl_fopen(src, "rb");
    if (!in) return false;
    FILE* out = tl_fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char buf[65536];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
    fclose(in);
    if (fclose(out) != 0) ok = false;
    return ok;
}

bool io_image_path_for_export(const char* image, const char* out_file, int path_mode, char* out, size_t cap) {
    char dir[TL_IMAGE_PATH_LEN];
    io_dirname(out_file, dir, sizeof dir);
    const char* base = image;
    for (const char* p = image; *p; p++)
        if (is_sep(*p)) base = p + 1;
    switch (path_mode) {
    case IO_PATH_ABSOLUTE: snprintf(out, cap, "%s", image); return true;
    case IO_PATH_RELATIVE: relative_path(dir, image, out, cap); return true;
    case IO_PATH_COPY: {
        char dst[TL_IMAGE_PATH_LEN * 2];
        snprintf(dst, sizeof dst, "%s/%s", dir, base);
        snprintf(out, cap, "%s", base);
        size_t pre = dir_prefix(dir, image);
        if (pre && strcmp(image + pre, base) == 0) return true; // already there
        if (image_key_is_tiled(image)) { // UDIM: every tile's file next to the output
            const TlImage* ti = image_cache_get(image);
            bool ok = ti && ti->tile_count > 0;
            for (int k = 0; ti && k < ti->tile_count; k++) {
                char src[TL_IMAGE_PATH_LEN], to[TL_IMAGE_PATH_LEN * 2];
                image_tile_key(image, ti->tile_number[k], src, sizeof src);
                const char* tb = src;
                for (const char* p = src; *p; p++)
                    if (is_sep(*p)) tb = p + 1;
                snprintf(to, sizeof to, "%s/%s", dir, tb);
                if (!copy_file(src, to)) ok = false;
            }
            return ok;
        }
        return copy_file(image, dst);
    }
    default: {
        size_t pre = dir_prefix(dir, image);
        snprintf(out, cap, "%s", pre ? image + pre : image);
        return true;
    }
    }
}

// --- Materials <-> PBR -------------------------------------------------------------------------

void io_texture_default(IoTexture* t) {
    memset(t, 0, sizeof *t);
    t->channel = -1;
    t->extension = IMAGE_EXT_REPEAT;
    t->scale[0] = t->scale[1] = 1.0f;
}

void io_pbr_default(IoPbr* p) {
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "Material");
    p->base_color[0] = p->base_color[1] = p->base_color[2] = 0.8f;
    p->base_color[3] = 1.0f;
    p->metallic = 0.0f;
    p->roughness = 0.5f;
    p->ior = 1.5f;
    p->alpha = 1.0f;
    p->emission_color[0] = p->emission_color[1] = p->emission_color[2] = 1.0f;
    p->emission_strength = 0.0f;
    p->specular_ior_level = 0.5f;
    p->specular_tint[0] = p->specular_tint[1] = p->specular_tint[2] = 1.0f;
    p->coat_roughness = 0.03f;
    p->coat_ior = 1.5f;
    p->sheen_roughness = 0.5f;
    p->sheen_tint[0] = p->sheen_tint[1] = p->sheen_tint[2] = 1.0f;
    p->normal_strength = 1.0f;
    p->double_sided = true;
    IoTexture* texs[] = { &p->base_color_tex, &p->metallic_tex, &p->roughness_tex, &p->alpha_tex, &p->emission_tex,
                          &p->transmission_tex, &p->normal_tex };
    for (size_t i = 0; i < sizeof texs / sizeof texs[0]; i++) io_texture_default(texs[i]);
    p->normal_tex.non_color = true;
}

static int sock_in(int type, const char* name) {
    const NodeDef* d = node_def(type);
    if (d)
        for (int i = 0; i < d->nin; i++)
            if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

static int sock_out(int type, const char* name) {
    const NodeDef* d = node_def(type);
    if (d)
        for (int i = 0; i < d->nout; i++)
            if (strcmp(d->out[i].name, name) == 0) return i;
    return -1;
}

static bool tex_identity(const IoTexture* t) {
    return t->offset[0] == 0.0f && t->offset[1] == 0.0f && t->scale[0] == 1.0f && t->scale[1] == 1.0f &&
           t->rotation == 0.0f;
}

typedef struct TexNodes {
    int count;
    const IoTexture* key[16];
    int image[16], separate[16];
} TexNodes;

static bool same_image(const IoTexture* a, const IoTexture* b) {
    return strcmp(a->path, b->path) == 0 && a->non_color == b->non_color && a->closest == b->closest &&
           a->extension == b->extension && memcmp(a->offset, b->offset, sizeof a->offset) == 0 &&
           memcmp(a->scale, b->scale, sizeof a->scale) == 0 && a->rotation == b->rotation;
}

// The Image Texture node of a texture (shared with the other inputs using the same image), -1 if the tree is full.
static int image_node(NodeTree* t, TexNodes* tn, const IoTexture* tex, float x, float* y) {
    for (int i = 0; i < tn->count; i++)
        if (same_image(tn->key[i], tex)) return i;
    if (tn->count >= 16) return -1;
    int img = nodetree_add_node(t, NODE_TEX_IMAGE, x, *y);
    if (img < 0) return -1;
    Node* n = &t->nodes[img];
    snprintf(n->image, sizeof n->image, "%s", tex->path);
    n->prop[0] = tex->closest ? IMAGE_INTERP_CLOSEST : IMAGE_INTERP_LINEAR;
    n->prop[1] = tex->extension;
    n->prop[2] = tex->non_color ? IMAGE_COLORSPACE_NONCOLOR : IMAGE_COLORSPACE_SRGB;
    if (!tex_identity(tex)) {
        int map = nodetree_add_node(t, NODE_MAPPING, x - 200.0f, *y);
        int tc = nodetree_add_node(t, NODE_TEX_COORD, x - 400.0f, *y);
        if (map >= 0 && tc >= 0) {
            Node* m = &t->nodes[map];
            m->in[sock_in(NODE_MAPPING, "Location")][0] = tex->offset[0];
            m->in[sock_in(NODE_MAPPING, "Location")][1] = tex->offset[1];
            m->in[sock_in(NODE_MAPPING, "Rotation")][2] = tex->rotation;
            m->in[sock_in(NODE_MAPPING, "Scale")][0] = tex->scale[0];
            m->in[sock_in(NODE_MAPPING, "Scale")][1] = tex->scale[1];
            nodetree_link(t, tc, sock_out(NODE_TEX_COORD, "UV"), map, sock_in(NODE_MAPPING, "Vector"));
            nodetree_link(t, map, 0, img, sock_in(NODE_TEX_IMAGE, "Vector"));
        }
    }
    *y += 300.0f;
    int k = tn->count++;
    tn->key[k] = tex;
    tn->image[k] = img;
    tn->separate[k] = -1;
    return k;
}

// Links a texture into the input `in` of node `to`; false if the tree is full.
static bool link_texture(NodeTree* t, TexNodes* tn, const IoTexture* tex, int to, int in, float x, float* y) {
    if (!tex->path[0] || in < 0) return false;
    int k = image_node(t, tn, tex, x, y);
    if (k < 0) return false;
    int img = tn->image[k];
    if (tex->channel < 0) return nodetree_link(t, img, 0, to, in);
    if (tex->channel == 3) return nodetree_link(t, img, 1, to, in);
    if (tn->separate[k] < 0) {
        Node* im = &t->nodes[img];
        int sep = nodetree_add_node(t, NODE_SEPARATE_COLOR, im->x + 260.0f, im->y);
        if (sep < 0) return false;
        nodetree_link(t, img, 0, sep, 0);
        tn->separate[k] = sep;
    }
    return nodetree_link(t, tn->separate[k], tex->channel > 2 ? 2 : tex->channel, to, in);
}

int io_material_from_pbr(Scene* s, const IoPbr* p) {
    int mi = scene_add_material(s, p->name[0] ? p->name : "Material");
    if (mi < 0) return -1;
    NodeTree* t = s->materials[mi].tree;
    int bsdf = nodetree_surface_principled(t);
    if (bsdf < 0) return mi;
    Node* n = &t->nodes[bsdf];
    float c[4] = { p->base_color[0], p->base_color[1], p->base_color[2], 1.0f };
    memcpy(n->in[sock_in(NODE_BSDF_PRINCIPLED, "Base Color")], c, sizeof c);
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Metallic")][0] = p->metallic;
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Roughness")][0] = p->roughness;
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "IOR")][0] = p->ior;
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Alpha")][0] = p->alpha;
    float e[4] = { p->emission_color[0], p->emission_color[1], p->emission_color[2], 1.0f };
    memcpy(n->in[sock_in(NODE_BSDF_PRINCIPLED, "Emission Color")], e, sizeof e);
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Emission Strength")][0] = p->emission_strength;
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Transmission Weight")][0] = p->transmission;
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Specular IOR Level")][0] = p->specular_ior_level;
    float st[4] = { p->specular_tint[0], p->specular_tint[1], p->specular_tint[2], 1.0f };
    memcpy(n->in[sock_in(NODE_BSDF_PRINCIPLED, "Specular Tint")], st, sizeof st);
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Coat Weight")][0] = p->coat;
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Coat Roughness")][0] = p->coat_roughness;
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Coat IOR")][0] = p->coat_ior;
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Sheen Weight")][0] = p->sheen;
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Sheen Roughness")][0] = p->sheen_roughness;
    float sh[4] = { p->sheen_tint[0], p->sheen_tint[1], p->sheen_tint[2], 1.0f };
    memcpy(n->in[sock_in(NODE_BSDF_PRINCIPLED, "Sheen Tint")], sh, sizeof sh);
    n->in[sock_in(NODE_BSDF_PRINCIPLED, "Subsurface Weight")][0] = p->subsurface;

    TexNodes tn;
    memset(&tn, 0, sizeof tn);
    float x = n->x - 560.0f, y = n->y - 200.0f;
    link_texture(t, &tn, &p->base_color_tex, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Base Color"), x, &y);
    link_texture(t, &tn, &p->metallic_tex, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Metallic"), x, &y);
    link_texture(t, &tn, &p->roughness_tex, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Roughness"), x, &y);
    link_texture(t, &tn, &p->alpha_tex, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Alpha"), x, &y);
    link_texture(t, &tn, &p->transmission_tex, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Transmission Weight"), x, &y);
    link_texture(t, &tn, &p->emission_tex, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Emission Color"), x, &y);
    if (p->normal_tex.path[0]) { // Image Texture (Non-Color) -> Normal Map (tangent space, the strength) -> Normal
        IoTexture nt = p->normal_tex;
        nt.non_color = true;
        nt.channel = -1;
        int nm = nodetree_add_node(t, NODE_NORMAL_MAP, x + 260.0f, y);
        if (nm >= 0) {
            t->nodes[nm].in[sock_in(NODE_NORMAL_MAP, "Strength")][0] = p->normal_strength;
            link_texture(t, &tn, &nt, nm, sock_in(NODE_NORMAL_MAP, "Color"), x, &y);
            nodetree_link(t, nm, 0, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Normal"));
        }
    }
    return mi;
}

// The texture feeding input `in` of node `to`: Image Texture (Color/Alpha), through Separate Color, with an optional
// Mapping fed by Tex Coord UV. False (approximated) for anything else.
static bool trace_texture(const NodeTree* t, int to, int in, IoTexture* tex) {
    int l = nodetree_input_link(t, to, in);
    if (l < 0) return true;
    const NodeLink* lk = &t->links[l];
    const Node* from = &t->nodes[lk->from];
    // A constant factor over the texture (a Math or Mix Multiply, what the glTF importer makes of the file's factors):
    // the texture goes along, the factor can't (false: approximated). Without this the other formats lost the texture.
    bool exact = true;
    bool math = from->type == NODE_MATH && from->prop[0] == MATH_MULTIPLY;
    if (math || (from->type == NODE_MIX && from->prop[0] == MIX_DATA_COLOR && from->prop[1] == BLEND_MUL)) {
        int a = math ? 0 : sock_in(NODE_MIX, "A_Color"), b = math ? 1 : sock_in(NODE_MIX, "B_Color");
        int la = nodetree_input_link(t, lk->from, a), lb = nodetree_input_link(t, lk->from, b);
        if ((la >= 0) == (lb >= 0)) return false;
        const float* k = from->in[la >= 0 ? b : a];
        for (int i = 0; i < (math ? 1 : 3); i++) exact = exact && k[i] == 1.0f;
        lk = &t->links[la >= 0 ? la : lb];
        from = &t->nodes[lk->from];
    }
    int channel = -1;
    if (from->type == NODE_SEPARATE_COLOR) {
        if (from->prop[0] != COLOR_MODE_RGB) return false;
        channel = lk->from_sock;
        int l2 = nodetree_input_link(t, lk->from, 0);
        if (l2 < 0) return false;
        from = &t->nodes[t->links[l2].from];
        if (from->type != NODE_TEX_IMAGE || t->links[l2].from_sock != 0) return false;
        lk = &t->links[l2];
    } else if (from->type == NODE_TEX_IMAGE) {
        channel = lk->from_sock == 1 ? 3 : -1;
    } else {
        return false;
    }
    io_texture_default(tex);
    snprintf(tex->path, sizeof tex->path, "%s", from->image);
    if (image_key_is_tiled(from->image)) { // UDIM: the formats without tiles get the first tile's file
        snprintf(tex->udim, sizeof tex->udim, "%s", from->image);
        const TlImage* first = image_first_tile(image_cache_get(from->image));
        if (first) snprintf(tex->path, sizeof tex->path, "%s", first->path);
        else image_tile_key(from->image, IMAGE_UDIM_FIRST, tex->path, sizeof tex->path);
    }
    tex->channel = channel;
    tex->closest = from->prop[0] == IMAGE_INTERP_CLOSEST;
    tex->extension = from->prop[1];
    tex->non_color = from->prop[2] == IMAGE_COLORSPACE_NONCOLOR;
    int lv = nodetree_input_link(t, lk->from, sock_in(NODE_TEX_IMAGE, "Vector"));
    if (lv < 0) return exact;
    const Node* map = &t->nodes[t->links[lv].from];
    if (map->type == NODE_TEX_COORD) return exact && t->links[lv].from_sock == sock_out(NODE_TEX_COORD, "UV");
    if (map->type != NODE_MAPPING || map->prop[0] != MAPPING_POINT) return false;
    tex->offset[0] = map->in[sock_in(NODE_MAPPING, "Location")][0];
    tex->offset[1] = map->in[sock_in(NODE_MAPPING, "Location")][1];
    tex->rotation = map->in[sock_in(NODE_MAPPING, "Rotation")][2];
    tex->scale[0] = map->in[sock_in(NODE_MAPPING, "Scale")][0];
    tex->scale[1] = map->in[sock_in(NODE_MAPPING, "Scale")][1];
    int lc = nodetree_input_link(t, t->links[lv].from, sock_in(NODE_MAPPING, "Vector"));
    if (lc < 0) return false; // Generated coordinates
    return exact && t->nodes[t->links[lc].from].type == NODE_TEX_COORD &&
           t->links[lc].from_sock == sock_out(NODE_TEX_COORD, "UV");
}

static void pbr_from_tree(const Material* m, IoPbr* p);

void io_pbr_from_material(const Material* m, IoPbr* p) {
    NodeTree* flat = NULL; // the formats have no node groups
    Material seen = *m;
    seen.tree = m->tree ? (NodeTree*)shgroup_view(m->tree, &flat) : NULL;
    pbr_from_tree(&seen, p);
    free(flat);
}

static void pbr_from_tree(const Material* m, IoPbr* p) {
    io_pbr_default(p);
    snprintf(p->name, sizeof p->name, "%s", m->name);
    const NodeTree* t = m->tree;
    int bsdf = t ? nodetree_surface_principled(t) : -1;
    if (bsdf < 0) {
        material_viewport_color(m, p->base_color);
        p->approximated = true;
        return;
    }
    const Node* n = &t->nodes[bsdf];
#define IN(name) n->in[sock_in(NODE_BSDF_PRINCIPLED, name)]
    memcpy(p->base_color, IN("Base Color"), 3 * sizeof(float));
    p->metallic = IN("Metallic")[0];
    p->roughness = IN("Roughness")[0];
    p->ior = IN("IOR")[0];
    p->alpha = IN("Alpha")[0];
    p->base_color[3] = p->alpha;
    memcpy(p->emission_color, IN("Emission Color"), 3 * sizeof(float));
    p->emission_strength = IN("Emission Strength")[0];
    p->transmission = IN("Transmission Weight")[0];
    p->specular_ior_level = IN("Specular IOR Level")[0];
    memcpy(p->specular_tint, IN("Specular Tint"), 3 * sizeof(float));
    p->coat = IN("Coat Weight")[0];
    p->coat_roughness = IN("Coat Roughness")[0];
    p->coat_ior = IN("Coat IOR")[0];
    p->sheen = IN("Sheen Weight")[0];
    p->sheen_roughness = IN("Sheen Roughness")[0];
    memcpy(p->sheen_tint, IN("Sheen Tint"), 3 * sizeof(float));
    p->subsurface = IN("Subsurface Weight")[0];
#undef IN
    struct { const char* in; IoTexture* tex; } texs[] = {
        { "Base Color", &p->base_color_tex }, { "Metallic", &p->metallic_tex },   { "Roughness", &p->roughness_tex },
        { "Alpha", &p->alpha_tex },           { "Emission Color", &p->emission_tex },
        { "Transmission Weight", &p->transmission_tex },
    };
    bool ok = true;
    for (size_t i = 0; i < sizeof texs / sizeof texs[0]; i++)
        ok &= trace_texture(t, bsdf, sock_in(NODE_BSDF_PRINCIPLED, texs[i].in), texs[i].tex);
    // The normal map: Image Texture -> Normal Map (tangent space) -> Normal
    int ln = nodetree_input_link(t, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Normal"));
    if (ln >= 0) {
        int nm = t->links[ln].from;
        const Node* nn = &t->nodes[nm];
        if (nn->type == NODE_NORMAL_MAP && nn->prop[0] == NMAP_TANGENT) {
            p->normal_strength = nn->in[sock_in(NODE_NORMAL_MAP, "Strength")][0];
            ok &= trace_texture(t, nm, sock_in(NODE_NORMAL_MAP, "Color"), &p->normal_tex);
            ok &= p->normal_tex.channel == -1;
        } else {
            ok = false;
        }
    }
    // Inputs a PBR description cannot hold
    static const char* const other[] = { "IOR", "Specular IOR Level", "Specular Tint", "Coat Weight", "Coat Roughness",
                                         "Sheen Weight", "Sheen Tint", "Emission Strength", "Subsurface Weight" };
    for (size_t i = 0; i < sizeof other / sizeof other[0]; i++)
        if (nodetree_input_link(t, bsdf, sock_in(NODE_BSDF_PRINCIPLED, other[i])) >= 0) ok = false;
    // Tlender before the Normal Map node kept the texture unconnected, labeled "Normal Map"
    for (int i = 0; i < t->node_count && !p->normal_tex.path[0]; i++)
        if (t->nodes[i].type == NODE_TEX_IMAGE && strcmp(t->nodes[i].label, "Normal Map") == 0) {
            io_texture_default(&p->normal_tex);
            snprintf(p->normal_tex.path, sizeof p->normal_tex.path, "%s", t->nodes[i].image);
            p->normal_tex.non_color = true;
        }
    p->alpha_blend = p->alpha < 1.0f || p->alpha_tex.path[0];
    p->approximated = !ok;
}
