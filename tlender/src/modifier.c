// The modifier stack data (modifier.h): defaults, add / remove / move / duplicate / apply, names, and the upkeep when
// objects are removed or duplicated. The evaluation is in modifier_eval.c.
#include "mesh_topo.h"
#include "modifier.h"
#include "animprop.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "burn.h"
#include "granular.h"
#include "i18n.h"
#include "io_abc.h"
#include "liquid.h"
#include "voxel_fluid.h"
#include "modifier_eval.h"
#include "modifier_types.h"
#include "scene.h"
#include "scene_eval.h"
#include "shapekey.h"

static bool grow(ModStack* m, int need) {
    if (need <= m->cap) return true;
    int n = m->cap ? m->cap * 2 : 8;
    while (n < need) n *= 2;
    Modifier* p = realloc(m->items, sizeof *p * (size_t)n);
    if (!p) return false;
    m->items = p;
    m->cap = n;
    return true;
}

void modstack_free(ModStack* m) {
    free(m->items);
    memset(m, 0, sizeof *m);
}

bool modstack_copy(ModStack* dst, const ModStack* src) {
    memset(dst, 0, sizeof *dst);
    dst->revision = src->revision;
    if (!src->count) return true;
    dst->items = malloc(sizeof *dst->items * (size_t)src->count);
    if (!dst->items) return false;
    memcpy(dst->items, src->items, sizeof *dst->items * (size_t)src->count);
    dst->count = dst->cap = src->count;
    return true;
}

void mods_touch(Scene* s) {
    s->mods.revision++;
    mods_sync_instances(s);
}

// --- I26: instanced modifiers ---
#define MOD_SETTINGS_OFF offsetof(Modifier, mirror)

static uint64_t settings_hash(const Modifier* md) {
    uint64_t h = 1469598103934665603ull;
    const unsigned char* p = (const unsigned char*)md + MOD_SETTINGS_OFF;
    for (size_t i = 0; i < sizeof *md - MOD_SETTINGS_OFF; i++) h = (h ^ p[i]) * 1099511628211ull;
    h ^= (uint64_t)(uint32_t)md->type << 32;
    return h ? h : 1;
}

int mods_sync_instances(Scene* s) {
    int changed = 0;
    for (int i = 0; i < s->mods.count; i++) {
        Modifier* a = &s->mods.items[i];
        if (!a->instance) continue;
        bool first = true; // the first item of its group decides for the group
        for (int k = 0; k < i && first; k++) first = s->mods.items[k].instance != a->instance;
        if (!first) continue;
        int src = -1;
        for (int k = i; k < s->mods.count && src < 0; k++) {
            const Modifier* b = &s->mods.items[k];
            if (b->instance == a->instance && settings_hash(b) != b->inst_hash) src = k;
        }
        if (src < 0) continue;
        const Modifier* from = &s->mods.items[src];
        uint64_t h = settings_hash(from);
        for (int k = i; k < s->mods.count; k++) {
            Modifier* b = &s->mods.items[k];
            if (b->instance != a->instance || b->type != from->type) continue;
            if (k != src) {
                memcpy((unsigned char*)b + MOD_SETTINGS_OFF, (const unsigned char*)from + MOD_SETTINGS_OFF,
                       sizeof *b - MOD_SETTINGS_OFF);
                // a Boolean never cuts with its own object
                if (b->type == MOD_BOOLEAN && b->boolean.object == b->object) b->boolean.object = -1;
                changed++;
            }
            b->inst_hash = h;
        }
    }
    if (changed) s->mods.revision++;
    return changed;
}

int mods_instance_users(const Scene* s, int index) {
    if (index < 0 || index >= s->mods.count) return 0;
    uint32_t id = s->mods.items[index].instance;
    if (!id) return 1;
    int n = 0;
    for (int k = 0; k < s->mods.count; k++) n += s->mods.items[k].instance == id;
    return n;
}

void mods_make_unique(Scene* s, int index) {
    if (index < 0 || index >= s->mods.count || !s->mods.items[index].instance) return;
    uint32_t id = s->mods.items[index].instance;
    s->mods.items[index].instance = 0;
    s->mods.items[index].inst_hash = 0;
    int left = -1, n = 0; // a group of one is no group
    for (int k = 0; k < s->mods.count; k++)
        if (s->mods.items[k].instance == id) left = k, n++;
    if (n == 1) s->mods.items[left].instance = 0, s->mods.items[left].inst_hash = 0;
    s->mods.revision++;
}

int mods_instance_to(Scene* s, int index, const int* objects, int n) {
    if (index < 0 || index >= s->mods.count || !modifier_type_instanceable(s->mods.items[index].type)) return 0;
    if (!s->mods.items[index].instance) {
        uint32_t id = 0;
        for (int k = 0; k < s->mods.count; k++)
            if (s->mods.items[k].instance > id) id = s->mods.items[k].instance;
        s->mods.items[index].instance = id + 1;
    }
    s->mods.items[index].inst_hash = settings_hash(&s->mods.items[index]);
    int made = 0;
    for (int j = 0; j < n; j++) {
        int o = objects[j];
        Modifier src = s->mods.items[index]; // the array moves as items are added
        if (o < 0 || o >= s->object_count || o == src.object || s->objects[o].type != OBJ_MESH) continue;
        if (src.type == MOD_BOOLEAN && src.boolean.object == o) continue; // the cutter itself
        int at = mods_add(s, o, src.type);
        if (at < 0) continue;
        if (at <= index) index++;
        Modifier md = src;
        md.object = o;
        memcpy(md.name, s->mods.items[at].name, sizeof md.name);
        md.flags = s->mods.items[at].flags;
        md.sel_group[0] = 0; // the selection is each object's
        md.sel_invert = false;
        s->mods.items[at] = md;
        made++;
    }
    mods_touch(s);
    return made;
}

int mods_sel_from_mesh(Scene* s, int index) {
    if (index < 0 || index >= s->mods.count || !modifier_type_selectable(s->mods.items[index].type)) return -1;
    Modifier* md = &s->mods.items[index];
    const Object* o = &s->objects[md->object];
    if (o->type != OBJ_MESH || o->mesh < 0) return -1;
    Mesh* m = &s->meshes[o->mesh];
    if (!md->sel_group[0]) snprintf(md->sel_group, sizeof md->sel_group, "%.*s Sel", TL_MOD_NAME_LEN - 5, md->name);
    int g = mesh_vgroup_find(m, md->sel_group);
    if (g < 0) {
        int keep = m->vgroup_active;
        g = mesh_vgroup_add(m, md->sel_group);
        if (g < 0) return -1;
        m->vgroup_active = keep >= 0 ? keep : g; // the panel's active group stays
    }
    mesh_vgroup_unassign(m, g, true);
    int n = (int)mesh_vgroup_assign(m, g, 1.0f);
    mesh_weights_changed(m);
    mods_touch(s);
    return n;
}

bool modifier_sel_weights(const Modifier* md, const Mesh* in, float* w, bool* none) {
    *none = false;
    if (!md->sel_group[0] || !modifier_type_selectable(md->type)) return false;
    int g = mesh_vgroup_find(in, md->sel_group);
    if (g < 0) {
        *none = !md->sel_invert; // no group: nothing selected (inverted: everything)
        return false;
    }
    for (uint32_t v = 0; v < in->vert_count; v++) {
        float x = mesh_weight(in, g, v);
        x = x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
        w[v] = md->sel_invert ? 1.0f - x : x;
    }
    return true;
}

void modifier_defaults(Modifier* md, int type) {
    memset(md, 0, sizeof *md);
    md->object = -1;
    md->type = type;
    const ModifierTypeInfo* ti = modifier_type_info(type);
    snprintf(md->name, sizeof md->name, "%s", ti ? ti->default_name : "Modifier");
    // Blender's modes: viewport and render; Edit Mode for the types that support it (not Boolean, Displace, Armature)
    md->flags = MODF_VIEWPORT | MODF_RENDER | MODF_EXPANDED;
    if (type != MOD_BOOLEAN && type != MOD_DISPLACE && type != MOD_ARMATURE && type != MOD_MESH_SEQUENCE_CACHE &&
        type != MOD_CLOTH && type != MOD_SOFTBODY && type != MOD_ROPE && type != MOD_DECIMATE && type != MOD_REMESH)
        md->flags |= MODF_EDITMODE;
    switch (type) {
    case MOD_CLOTH: cloth_settings_defaults(&md->cloth); break;
    case MOD_SOFTBODY: softbody_settings_defaults(&md->softbody); break;
    case MOD_ROPE: rope_settings_defaults(&md->rope); break;
    case MOD_MIRROR:
        md->mirror.axis = 1;
        md->mirror.merge = true;
        md->mirror.vgroups = true;
        md->mirror.merge_dist = 0.001f;
        md->mirror.bisect_dist = 0.001f;
        md->mirror.object = -1;
        break;
    case MOD_BEVEL:
        md->bevel.width = 0.1f;
        md->bevel.segments = 1;
        md->bevel.limit = BEVEL_LIMIT_ANGLE;
        md->bevel.offset_type = BEVEL_OFFSET;
        md->bevel.angle = 30.0f * TL_PI / 180.0f;
        md->bevel.profile = 0.5f;
        md->bevel.clamp = true;
        md->bevel.loop_slide = true;
        md->bevel.material = -1;
        break;
    case MOD_BOOLEAN:
        md->boolean.op = BOOL_DIFFERENCE;
        md->boolean.solver = BOOL_EXACT;
        md->boolean.double_threshold = 1e-6f;
        md->boolean.object = -1;
        md->boolean.bevel_segments = 3; // I27 (the Smart Bevel starts off: width 0)
        md->boolean.bevel_profile = 0.5f;
        break;
    case MOD_SOLIDIFY:
        md->solidify.thickness = 0.01f;
        md->solidify.offset = -1.0f;
        md->solidify.rim = true;
        break;
    case MOD_ARRAY:
        md->array.fit = ARRAY_FIT_COUNT;
        md->array.count = 2;
        md->array.use_relative = true;
        md->array.relative = v3(1, 0, 0);
        md->array.constant = v3(1, 0, 0);
        md->array.merge_dist = 0.01f;
        md->array.offset_object = md->array.start_cap = md->array.end_cap = md->array.curve = -1;
        break;
    case MOD_SUBSURF:
        md->subsurf.levels = 1;
        md->subsurf.render_levels = 2;
        md->subsurf.quality = 3;
        md->subsurf.uv_smooth = SUBSURF_UV_KEEP_BOUNDARIES;
        md->subsurf.boundary = SUBSURF_BOUNDARY_ALL;
        md->subsurf.creases = true;
        md->subsurf.limit_surface = true;
        break;
    case MOD_WELD:
        md->weld.mode = WELD_ALL;
        md->weld.distance = 0.001f;
        break;
    case MOD_EDGE_SPLIT:
        md->esplit.angle = 30.0f * TL_PI / 180.0f;
        md->esplit.use_angle = md->esplit.use_sharp = true;
        break;
    case MOD_TRIANGULATE:
        md->tri.quad_method = TRI_QUAD_SHORTEST;
        md->tri.ngon_method = TRI_NGON_BEAUTY;
        md->tri.min_vertices = 4;
        break;
    case MOD_SCREW:
        md->screw.axis = 2;
        md->screw.angle = 2.0f * TL_PI;
        md->screw.steps = md->screw.render_steps = 16;
        md->screw.iterations = 1;
        md->screw.smooth = true;
        md->screw.merge_dist = 0.01f;
        md->screw.object = -1;
        break;
    case MOD_DISPLACE:
        md->displace.direction = DISP_NORMAL;
        md->displace.strength = 1.0f;
        md->displace.mid_level = 0.5f;
        break;
    case MOD_MASK: md->mask.armature = -1; break;
    case MOD_DECIMATE:
        md->decimate.ratio = 1.0f;
        md->decimate.angle_limit = 5.0f * TL_PI / 180.0f;
        break;
    case MOD_REMESH:
        md->remesh.mode = REMESH_VOXEL;
        md->remesh.octree_depth = 4;
        md->remesh.scale = 0.9f;
        md->remesh.voxel_size = 0.1f;
        md->remesh.threshold = 1.0f;
        md->remesh.remove_disconnected = true;
        break;
    case MOD_SHRINKWRAP:
        md->shrinkwrap.target = -1;
        md->shrinkwrap.positive = true;
        break;
    case MOD_LATTICE:
        md->lattice.object = -1;
        md->lattice.strength = 1.0f;
        break;
    case MOD_CLUSTER:
        md->cluster.object = -1;
        md->cluster.envelope = 1.0f;
        md->cluster.bind = mat4_identity();
        break;
    case MOD_SOFT_MOD:
        md->softmod.object = -1;
        md->softmod.envelope = 1.0f;
        md->softmod.bind = mat4_identity();
        md->softmod.radius = 1.0f;
        break;
    case MOD_DELTA_MUSH:
        md->deltamush.iterations = 10;
        md->deltamush.smooth = 0.5f;
        md->deltamush.displacement = 1.0f;
        md->deltamush.envelope = 1.0f;
        md->deltamush.pin_border = true;
        break;
    case MOD_TENSION:
        md->tension.strength = 1.0f;
        break;
    case MOD_SPLINE_WRAP:
        md->splinewrap.object = -1;
        md->splinewrap.to = 1.0f;
        md->splinewrap.envelope = 1.0f;
        break;
    case MOD_WIRE:
        md->wire.object = md->wire.base = -1;
        md->wire.dropoff = 1.0f;
        md->wire.envelope = 1.0f;
        md->wire.scale = 1.0f;
        md->wire.rotation = 1.0f;
        break;
    case MOD_PROXIMITY_WRAP:
        md->proxwrap.target = -1;
        md->proxwrap.envelope = 1.0f;
        md->proxwrap.bind = mat4_identity();
        break;
    case MOD_NONLINEAR:
        md->nonlinear.axis = 2;
        md->nonlinear.object = -1;
        md->nonlinear.low = -1.0f;
        md->nonlinear.high = 1.0f;
        md->nonlinear.envelope = 1.0f;
        md->nonlinear.start_flare_b = md->nonlinear.start_flare_c = md->nonlinear.end_flare_b = md->nonlinear.end_flare_c = 1.0f;
        md->nonlinear.expand = 1.0f;
        md->nonlinear.max_expand_pos = 0.5f;
        md->nonlinear.wavelength = 2.0f;
        break;
    case MOD_SURFACE_DEFORM:
        md->sdef.target = -1;
        md->sdef.falloff = 4.0f;
        md->sdef.strength = 1.0f;
        break;
    case MOD_MESH_DEFORM:
        md->mdef.object = -1;
        md->mdef.precision = 5;
        break;
    case MOD_LIQUID: liquid_settings_defaults(&md->liquid, LIQ_DOMAIN); break;
    case MOD_VOXEL_FLUID:
        vox_settings_defaults(&md->voxel, VOX_DOMAIN);
        md->flags &= ~(uint32_t)MODF_EDITMODE;
        break;
    case MOD_GRANULAR_TERRAIN:
        granular_settings_defaults(&md->granular, GRAN_SAND);
        md->granular.uid = granular_new_uid();
        md->flags &= ~(uint32_t)MODF_EDITMODE;
        break;
    case MOD_GRASS:
        grass_settings_defaults(&md->grass);
        md->grass.uid = grass_new_uid();
        md->flags &= ~(uint32_t)MODF_EDITMODE;
        break;
    case MOD_TISSUE:
        tissue_settings_defaults(&md->tissue);
        break;
    case MOD_BURN:
        burn_settings_defaults(&md->burn);
        md->flags &= ~(uint32_t)MODF_EDITMODE;
        break;
    case MOD_WET_LAYER:
        wetlayer_settings_defaults(&md->wet);
        md->flags &= ~(uint32_t)MODF_EDITMODE;
        break;
    default: break;
    }
}

int mods_of_object(const Scene* s, int object, int* out, int cap) {
    int n = 0;
    const int* ix = scene_eval_mods_of(s, object, &n); // the evaluation's index (scene_eval.h), else the scan
    if (ix) {
        if (n > cap) n = cap;
        memcpy(out, ix, sizeof *out * (size_t)(n > 0 ? n : 0));
        return n;
    }
    n = 0;
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].object == object) {
            if (n < cap) out[n] = i;
            n++;
        }
    return n < cap ? n : cap;
}

int mods_count_of(const Scene* s, int object) {
    int n = 0;
    if (scene_eval_mods_of(s, object, &n)) return n;
    n = 0;
    for (int i = 0; i < s->mods.count; i++) n += s->mods.items[i].object == object;
    return n;
}

int mods_find(const Scene* s, int object, int type) {
    int n;
    const int* ix = scene_eval_mods_of(s, object, &n);
    if (ix) {
        for (int k = 0; k < n; k++)
            if (s->mods.items[ix[k]].type == type) return ix[k];
        return -1;
    }
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].object == object && s->mods.items[i].type == type) return i;
    return -1;
}

static bool name_taken(const Scene* s, int object, const char* name, int except) {
    for (int i = 0; i < s->mods.count; i++)
        if (i != except && s->mods.items[i].object == object && strcmp(s->mods.items[i].name, name) == 0) return true;
    return false;
}

// "Mirror", then "Mirror.001"... unique on the object (Blender's BKE_modifier_unique_name)
static void unique_mod_name(const Scene* s, int object, const char* base, int except, char* out) {
    char stem[TL_MOD_NAME_LEN];
    snprintf(stem, sizeof stem, "%.55s", base && base[0] ? base : "Modifier");
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && strspn(stem + len - 3, "0123456789") == 3) stem[len - 4] = '\0';
    snprintf(out, TL_MOD_NAME_LEN, "%s", base && base[0] ? base : stem);
    for (int k = 1; k < 1000 && name_taken(s, object, out, except); k++) snprintf(out, TL_MOD_NAME_LEN, "%s.%03d", stem, k);
}

void mods_set_active(Scene* s, int index) {
    if (index < 0 || index >= s->mods.count) return;
    int ob = s->mods.items[index].object;
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].object == ob) s->mods.items[i].flags &= ~(uint32_t)MODF_ACTIVE;
    s->mods.items[index].flags |= MODF_ACTIVE;
}

int mods_active(const Scene* s, int object) {
    int last = -1;
    for (int i = 0; i < s->mods.count; i++) {
        if (s->mods.items[i].object != object) continue;
        if (s->mods.items[i].flags & MODF_ACTIVE) return i;
        last = i;
    }
    return last;
}

void mods_rename(Scene* s, int index, const char* name) {
    if (index < 0 || index >= s->mods.count || !name || !name[0]) return;
    Modifier* md = &s->mods.items[index];
    char out[TL_MOD_NAME_LEN];
    if (name_taken(s, md->object, name, index)) unique_mod_name(s, md->object, name, index, out);
    else snprintf(out, sizeof out, "%s", name);
    char old_prefix[TL_MOD_NAME_LEN * 2 + 16], new_prefix[TL_MOD_NAME_LEN * 2 + 16], esc[TL_MOD_NAME_LEN * 2];
    animprop_escape_name(md->name, esc, (int)sizeof esc);
    snprintf(old_prefix, sizeof old_prefix, "modifiers[\"%s\"].", esc);
    snprintf(md->name, sizeof md->name, "%s", out);
    animprop_escape_name(md->name, esc, (int)sizeof esc);
    snprintf(new_prefix, sizeof new_prefix, "modifiers[\"%s\"].", esc);
    animprop_rename_prefix(s, md->object, old_prefix, new_prefix); // its animated settings and drivers follow
    Object* o = md->object >= 0 && md->object < s->object_count ? &s->objects[md->object] : NULL;
    if (o && md->type == MOD_ARMATURE) snprintf(o->deform_name, sizeof o->deform_name, "%s", out);
    if (o && md->type == MOD_MESH_SEQUENCE_CACHE) snprintf(o->cache_name, sizeof o->cache_name, "%s", out);
    mods_touch(s);
}

// Inserts md at position `at` of the array (the object's items stay grouped: callers pass a place next to them).
static int insert_at(Scene* s, int at, const Modifier* md) {
    if (!grow(&s->mods, s->mods.count + 1)) return -1;
    if (at < 0 || at > s->mods.count) at = s->mods.count;
    memmove(&s->mods.items[at + 1], &s->mods.items[at], sizeof *s->mods.items * (size_t)(s->mods.count - at));
    s->mods.items[at] = *md;
    s->mods.count++;
    mods_touch(s);
    return at;
}

static int last_of(const Scene* s, int object) {
    int last = -1;
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].object == object) last = i;
    return last;
}

int mods_add(Scene* s, int object, int type) {
    if (object < 0 || object >= s->object_count) return -1;
    Object* o = &s->objects[object];
    if (!modifier_type_allowed(type, o) || type == MOD_WEIGHTED_NORMAL) return -1;
    const ModifierTypeInfo* ti = modifier_type_info(type);
    if (ti->only_one && mods_find(s, object, type) >= 0) return -1;
    Modifier md;
    modifier_defaults(&md, type);
    md.object = object;
    if (type == MOD_ARMATURE) {
        o->deform_modifier = true;
        if (o->deform_armature < 0 && o->parent >= 0 && o->parent < s->object_count && s->objects[o->parent].type == OBJ_ARMATURE)
            o->deform_armature = o->parent;
        if (o->deform_name[0]) snprintf(md.name, sizeof md.name, "%s", o->deform_name);
    }
    if (type == MOD_MESH_SEQUENCE_CACHE) {
        if (!o->cache_modifier) abc_cache_modifier_init(o, "", "");
        if (o->cache_name[0]) snprintf(md.name, sizeof md.name, "%s", o->cache_name);
    }
    if (type == MOD_COLLISION) o->collision.use = true;
    char name[TL_MOD_NAME_LEN];
    unique_mod_name(s, object, md.name, -1, name);
    memcpy(md.name, name, sizeof name);
    int last = last_of(s, object);
    int at = insert_at(s, last < 0 ? s->mods.count : last + 1, &md);
    if (at >= 0) mods_set_active(s, at);
    return at;
}

void mods_remove(Scene* s, int index) {
    if (index < 0 || index >= s->mods.count) return;
    Modifier md = s->mods.items[index];
    Object* o = md.object >= 0 && md.object < s->object_count ? &s->objects[md.object] : NULL;
    if (o && md.type == MOD_ARMATURE) {
        o->deform_modifier = false;
        o->deform_armature = -1;
    }
    if (o && md.type == MOD_MESH_SEQUENCE_CACHE) o->cache_modifier = false;
    if (o && md.type == MOD_COLLISION) o->collision.use = false;
    if (md.type == MOD_PARTICLE_SYSTEM) particles_forget_uid(s, md.psys.uid);
    memmove(&s->mods.items[index], &s->mods.items[index + 1], sizeof *s->mods.items * (size_t)(s->mods.count - index - 1));
    s->mods.count--;
    if (md.flags & MODF_ACTIVE) { // the one before it (or the new first) becomes active, as in Blender
        int a = -1;
        for (int i = 0; i < s->mods.count; i++)
            if (s->mods.items[i].object == md.object && (i < index || a < 0)) a = i;
        if (a >= 0) mods_set_active(s, a);
    }
    mods_touch(s);
}

bool mods_move(Scene* s, int index, int delta) {
    if (index < 0 || index >= s->mods.count || (delta != -1 && delta != 1)) return false;
    int ob = s->mods.items[index].object;
    for (int j = index + delta; j >= 0 && j < s->mods.count; j += delta) {
        if (s->mods.items[j].object != ob) continue;
        Modifier t = s->mods.items[j];
        s->mods.items[j] = s->mods.items[index];
        s->mods.items[index] = t;
        mods_touch(s);
        return true;
    }
    return false;
}

bool mods_move_to(Scene* s, int index, bool first) {
    bool moved = false;
    while (mods_move(s, index, first ? -1 : 1)) {
        int ob = s->mods.items[index].object;
        // follow the item: it went to the previous / next one of the same object
        int j = index + (first ? -1 : 1);
        while (s->mods.items[j].object != ob) j += first ? -1 : 1;
        index = j;
        moved = true;
    }
    return moved;
}

int mods_duplicate(Scene* s, int index) {
    if (index < 0 || index >= s->mods.count) return -1;
    Modifier md = s->mods.items[index];
    const ModifierTypeInfo* ti = modifier_type_info(md.type);
    if (!ti || ti->only_one || s->mods.items[index].type == MOD_PARTICLE_SYSTEM) return -1;
    char name[TL_MOD_NAME_LEN];
    unique_mod_name(s, md.object, md.name, -1, name);
    memcpy(md.name, name, sizeof name);
    md.flags &= ~(uint32_t)MODF_ACTIVE;
    md.instance = 0; // a copy (I26: Copy as Instance makes the shared ones)
    md.inst_hash = 0;
    int at = insert_at(s, index + 1, &md);
    if (at >= 0) mods_set_active(s, at);
    return at;
}

// The object's mesh made its own (a mesh shared with other objects is copied first); NULL without memory.
static Mesh* own_mesh(Scene* s, Object* o) {
    if (o->mesh < 0) return NULL;
    Mesh* m = &s->meshes[o->mesh];
    if (m->refcount <= 1) return m;
    int nm = scene_alloc_mesh(s);
    if (nm < 0) return NULL;
    m = &s->meshes[o->mesh]; // the array may have moved
    mesh_copy(&s->meshes[nm], m);
    m->refcount--;
    s->meshes[nm].refcount = 1;
    o->mesh = nm;
    return &s->meshes[nm];
}

// The result replaces the mesh's geometry; the GPU buffers stay (the renderer sees gpu_dirty) and the vertex groups
// are the result's.
// A mesh with shape keys: the modifier is evaluated once on the Basis and once on each key's shape, and the keys are
// rebuilt on the new mesh from the differences (Blender refuses these; Maya keeps the blend shapes). It needs the same
// vertices from every shape: when a key gives another count (a Boolean, a Weld by distance), nothing is applied.
// Returns 1 applied, 0 the modifier did nothing on the Basis (the caller's plain path removes it), -1 refused (err).
static int apply_keeping_shapekeys(Scene* s, const Modifier* md, Mesh* m, char* err, int err_cap) {
    ShapeKeys* keys = NULL;
    uint32_t nv = m->vert_count;
    vec3* base = malloc(sizeof *base * (nv ? nv : 1));
    if (!base || !shapekeys_copy(&keys, m->sk) || !keys) {
        free(base);
        shapekeys_free(keys);
        if (err) snprintf(err, (size_t)err_cap, "%s", TR("Memória insuficiente"));
        return -1;
    }
    memcpy(base, m->co, sizeof *base * nv);
    Mesh res0;
    memset(&res0, 0, sizeof res0);
    if (!mod_eval_single(s, md->object, md, m, &res0, false)) {
        mesh_free(&res0);
        free(base);
        shapekeys_free(keys);
        return 0;
    }
    uint32_t nr = res0.vert_count;
    vec3** shape = calloc((size_t)keys->count, sizeof *shape); // shape[k]: key k on the new vertices (NULL: the Basis)
    bool ok = shape != NULL;
    for (int k = 1; ok && k < keys->count; k++) {
        const ShapeKey* key = &keys->keys[k];
        for (uint32_t i = 0; i < key->n; i++)
            if (key->vi[i] < nv) m->co[key->vi[i]] = v3_add(base[key->vi[i]], key->d[i]);
        mesh_update_positions(m);
        Mesh res;
        memset(&res, 0, sizeof res);
        bool got = mod_eval_single(s, md->object, md, m, &res, false);
        memcpy(m->co, base, sizeof *base * nv);
        if (got && res.vert_count == nr && (shape[k] = malloc(sizeof **shape * (nr ? nr : 1))) != NULL)
            for (uint32_t v = 0; v < nr; v++) shape[k][v] = v3_sub(res.co[v], res0.co[v]);
        else ok = false;
        mesh_free(&res);
    }
    mesh_update_positions(m);
    if (!ok) {
        for (int k = 0; shape && k < keys->count; k++) free(shape[k]);
        free(shape);
        mesh_free(&res0);
        free(base);
        shapekeys_free(keys);
        if (err) snprintf(err, (size_t)err_cap, "%s", TR("O modificador muda os vértices de uma shape key para outra: não dá para aplicar mantendo as shape keys"));
        return -1;
    }
    mesh_replace_geometry(m, &res0); // the old keys go with the old geometry; they are rebuilt below
    for (int k = 0; k < keys->count; k++) {
        const ShapeKey* old = &keys->keys[k];
        int at = shapekey_add(m, old->name, false);
        if (at < 0) break;
        ShapeKey* key = &m->sk->keys[at];
        key->value = old->value;
        key->slider_min = old->slider_min;
        key->slider_max = old->slider_max;
        snprintf(key->vgroup, sizeof key->vgroup, "%s", old->vgroup);
        key->relative = old->relative;
        key->mute = old->mute;
        key->lock_shape = old->lock_shape;
        key->interp = old->interp;
        key->pos = old->pos;
        if (k > 0 && shape[k]) shapekey_set_offsets(m, at, shape[k]);
    }
    if (m->sk) {
        snprintf(m->sk->name, sizeof m->sk->name, "%s", keys->name);
        m->sk->active = keys->active < m->sk->count ? keys->active : 0;
        m->sk->use_relative = keys->use_relative;
        m->sk->eval_time = keys->eval_time;
        m->sk->show_only = keys->show_only;
        shapekeys_touch(m);
    }
    for (int k = 0; k < keys->count; k++) free(shape[k]);
    free(shape);
    free(base);
    shapekeys_free(keys);
    return 1;
}

bool mods_apply(Scene* s, int index, char* err, int err_cap) {
    if (err && err_cap) err[0] = '\0';
    if (index < 0 || index >= s->mods.count) return false;
    Modifier md = s->mods.items[index];
    Object* o = md.object >= 0 && md.object < s->object_count ? &s->objects[md.object] : NULL;
    if (!o || o->type != OBJ_MESH || o->mesh < 0) return false;
    if (modifier_type_physics(md.type)) { // nothing of the mesh to apply (Blender's Convert is apart)
        if (err) snprintf(err, (size_t)err_cap, "%s", TR("Modificadores de física não se aplicam à malha"));
        return false;
    }
    scene_update_world(s);
    Mesh* m = own_mesh(s, o);
    if (!m) {
        if (err) snprintf(err, (size_t)err_cap, "%s", TR("Memória insuficiente"));
        return false;
    }
    if (m->sk && m->sk->count > 1 && m->sk->edit_key < 0) { // shape keys: applied key by key, so they are kept
        int r = apply_keeping_shapekeys(s, &md, m, err, err_cap);
        if (r < 0) return false;
        if (r > 0) {
            mods_remove(s, mods_find_same(s, &md, index));
            return true;
        }
    }
    Mesh res;
    memset(&res, 0, sizeof res);
    // Blender applies the modifier alone to the object's mesh (the ones before it are not applied)
    if (!mod_eval_single(s, md.object, &md, m, &res, false)) {
        if (err) snprintf(err, (size_t)err_cap, "%s", TR("O modificador não mudou a malha"));
        mesh_free(&res);
        mods_remove(s, index);
        return true; // removed, as Blender does with a modifier that does nothing ("Modifier is disabled, skipping")
    }
    mesh_replace_geometry(m, &res);
    mods_remove(s, mods_find_same(s, &md, index));
    return true;
}

int mods_find_same(const Scene* s, const Modifier* md, int hint) {
    if (hint >= 0 && hint < s->mods.count && s->mods.items[hint].object == md->object &&
        strcmp(s->mods.items[hint].name, md->name) == 0)
        return hint;
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].object == md->object && strcmp(s->mods.items[i].name, md->name) == 0) return i;
    return -1;
}

bool mods_apply_all(Scene* s, int object, bool keep_armature, char* err, int err_cap) {
    if (err && err_cap) err[0] = '\0';
    bool any = false;
    for (;;) {
        int idx[TL_MOD_MAX_PER_OBJECT];
        int n = mods_of_object(s, object, idx, TL_MOD_MAX_PER_OBJECT), pick = -1;
        for (int k = 0; k < n && pick < 0; k++)
            if (!(keep_armature && s->mods.items[idx[k]].type == MOD_ARMATURE) && !modifier_type_physics(s->mods.items[idx[k]].type))
                pick = idx[k];
        if (pick < 0) break;
        if (!(s->mods.items[pick].flags & MODF_VIEWPORT)) { // disabled ones are dropped, as Blender's Apply All skips them
            mods_remove(s, pick);
            continue;
        }
        if (!mods_apply(s, pick, err, err_cap) && (!err || err[0])) return any;
        any = true;
    }
    return any;
}

int mods_delete_history(Scene* s, int object, bool keep_deformers, char* err, int err_cap) {
    if (err && err_cap) err[0] = '\0';
    int gone = 0;
    for (;;) {
        int idx[TL_MOD_MAX_PER_OBJECT];
        int n = mods_of_object(s, object, idx, TL_MOD_MAX_PER_OBJECT), pick = -1;
        for (int k = 0; k < n && pick < 0; k++) {
            int type = s->mods.items[idx[k]].type;
            if (modifier_type_physics(type)) continue;
            if (keep_deformers && (type == MOD_ARMATURE || modifier_type_deform_only(type))) continue;
            pick = idx[k];
        }
        if (pick < 0) break;
        if (!(s->mods.items[pick].flags & MODF_VIEWPORT)) {
            mods_remove(s, pick);
            gone++;
            continue;
        }
        if (!mods_apply(s, pick, err, err_cap) && (!err || err[0])) break;
        gone++;
    }
    return gone;
}

void mods_objects_removed(Scene* s, const int* remap, int old_count) {
#define MAP(i) ((i) >= 0 && (i) < old_count ? remap[(i)] : -1)
    int w = 0;
    for (int i = 0; i < s->mods.count; i++) {
        Modifier md = s->mods.items[i];
        md.object = MAP(md.object);
        if (md.object < 0) continue;
        switch (md.type) {
        case MOD_MIRROR: md.mirror.object = MAP(md.mirror.object); break;
        case MOD_BOOLEAN: md.boolean.object = MAP(md.boolean.object); break;
        case MOD_ARRAY:
            md.array.offset_object = MAP(md.array.offset_object);
            md.array.start_cap = MAP(md.array.start_cap);
            md.array.end_cap = MAP(md.array.end_cap);
            md.array.curve = MAP(md.array.curve);
            break;
        case MOD_SCREW: md.screw.object = MAP(md.screw.object); break;
        case MOD_MASK: md.mask.armature = MAP(md.mask.armature); break;
        case MOD_SURFACE_DEFORM: md.sdef.target = MAP(md.sdef.target); break;
        case MOD_MESH_DEFORM: md.mdef.object = MAP(md.mdef.object); break;
        case MOD_SHRINKWRAP: md.shrinkwrap.target = MAP(md.shrinkwrap.target); break;
        case MOD_LATTICE: md.lattice.object = MAP(md.lattice.object); break;
        case MOD_NONLINEAR: md.nonlinear.object = MAP(md.nonlinear.object); break;
        case MOD_CLUSTER: md.cluster.object = MAP(md.cluster.object); break;
        case MOD_SOFT_MOD: md.softmod.object = MAP(md.softmod.object); break;
        case MOD_SPLINE_WRAP: md.splinewrap.object = MAP(md.splinewrap.object); break;
        case MOD_WIRE:
            md.wire.object = MAP(md.wire.object);
            md.wire.base = MAP(md.wire.base);
            break;
        case MOD_PROXIMITY_WRAP: md.proxwrap.target = MAP(md.proxwrap.target); break;
        default: break;
        }
        s->mods.items[w++] = md;
    }
    s->mods.count = w;
#undef MAP
    mods_touch(s);
}

static void remap_refs(Modifier* md, const int* copy_of, int count) {
#define CP(i) ((i) >= 0 && (i) < count && copy_of[(i)] >= 0 ? copy_of[(i)] : (i))
    switch (md->type) {
    case MOD_MIRROR: md->mirror.object = CP(md->mirror.object); break;
    case MOD_BOOLEAN: md->boolean.object = CP(md->boolean.object); break;
    case MOD_ARRAY:
        md->array.offset_object = CP(md->array.offset_object);
        md->array.start_cap = CP(md->array.start_cap);
        md->array.end_cap = CP(md->array.end_cap);
        md->array.curve = CP(md->array.curve);
        break;
    case MOD_SCREW: md->screw.object = CP(md->screw.object); break;
    case MOD_MASK: md->mask.armature = CP(md->mask.armature); break;
    case MOD_SURFACE_DEFORM: md->sdef.target = CP(md->sdef.target); break;
    case MOD_MESH_DEFORM: md->mdef.object = CP(md->mdef.object); break;
    case MOD_SHRINKWRAP: md->shrinkwrap.target = CP(md->shrinkwrap.target); break;
    case MOD_LATTICE: md->lattice.object = CP(md->lattice.object); break;
    case MOD_NONLINEAR: md->nonlinear.object = CP(md->nonlinear.object); break;
    case MOD_CLUSTER: md->cluster.object = CP(md->cluster.object); break;
    case MOD_SOFT_MOD: md->softmod.object = CP(md->softmod.object); break;
    case MOD_SPLINE_WRAP: md->splinewrap.object = CP(md->splinewrap.object); break;
    case MOD_WIRE:
        md->wire.object = CP(md->wire.object);
        md->wire.base = CP(md->wire.base);
        break;
    case MOD_PROXIMITY_WRAP: md->proxwrap.target = CP(md->proxwrap.target); break;
    default: break;
    }
#undef CP
}

void mods_objects_duplicated(Scene* s, const int* copy_of, int count) {
    int n = s->mods.count;
    for (int i = 0; i < n; i++) {
        int o = s->mods.items[i].object;
        if (o < 0 || o >= count || copy_of[o] < 0) continue;
        if (!grow(&s->mods, s->mods.count + 1)) break;
        Modifier md = s->mods.items[i];
        md.object = copy_of[o];
        md.instance = 0; // the duplicate's modifiers are its own (I26)
        md.inst_hash = 0;
        // A duplicated cutter with its target: the copy cuts with the copy (Blender relinks inside the duplicated set)
        remap_refs(&md, copy_of, count);
        s->mods.items[s->mods.count++] = md;
    }
    mods_touch(s);
}

void mods_sync(Scene* s) {
    // Items whose object field is gone (or the object isn't a mesh) leave the stack
    for (int i = 0; i < s->mods.count;) {
        const Modifier* md = &s->mods.items[i];
        const Object* o = md->object >= 0 && md->object < s->object_count ? &s->objects[md->object] : NULL;
        bool keep = o && o->type == OBJ_MESH && md->type >= 0 && md->type < MOD_TYPE_COUNT && md->type != MOD_WEIGHTED_NORMAL;
        if (keep && md->type == MOD_ARMATURE) keep = o->deform_modifier;
        if (keep && md->type == MOD_MESH_SEQUENCE_CACHE) keep = o->cache_modifier;
        if (keep && md->type == MOD_COLLISION) keep = o->collision.use;
        if (keep && md->type == MOD_PARTICLE_SYSTEM) {
            int ps = particles_find_uid(s, md->psys.uid);
            keep = ps >= 0 && s->particles.systems[ps].object == md->object;
        }
        if (keep) {
            i++;
            continue;
        }
        memmove(&s->mods.items[i], &s->mods.items[i + 1], sizeof *s->mods.items * (size_t)(s->mods.count - i - 1));
        s->mods.count--;
        mods_touch(s);
    }
    // Objects with the fields but no item: the cache first, then the Armature (how they were always evaluated)
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (o->type != OBJ_MESH) continue;
        if (o->cache_modifier && mods_find(s, i, MOD_MESH_SEQUENCE_CACHE) < 0) {
            Modifier md;
            modifier_defaults(&md, MOD_MESH_SEQUENCE_CACHE);
            md.object = i;
            if (o->cache_name[0]) snprintf(md.name, sizeof md.name, "%s", o->cache_name);
            int first = -1;
            for (int k = 0; k < s->mods.count && first < 0; k++)
                if (s->mods.items[k].object == i) first = k;
            insert_at(s, first < 0 ? s->mods.count : first, &md);
        }
        if (o->deform_modifier && mods_find(s, i, MOD_ARMATURE) < 0) {
            Modifier md;
            modifier_defaults(&md, MOD_ARMATURE);
            md.object = i;
            if (o->deform_name[0]) snprintf(md.name, sizeof md.name, "%s", o->deform_name);
            int last = last_of(s, i);
            insert_at(s, last < 0 ? s->mods.count : last + 1, &md);
        }
        if (o->collision.use && mods_find(s, i, MOD_COLLISION) < 0) {
            Modifier md;
            modifier_defaults(&md, MOD_COLLISION);
            md.object = i;
            int last = last_of(s, i);
            insert_at(s, last < 0 ? s->mods.count : last + 1, &md);
        }
    }
    // Particle systems without their item (files, undo, new systems): at the end of their emitter's stack
    for (int k = 0; k < s->particles.count; k++) {
        const ParticleSystem* sys = &s->particles.systems[k];
        bool found = false;
        for (int i = 0; i < s->mods.count && !found; i++)
            found = s->mods.items[i].type == MOD_PARTICLE_SYSTEM && s->mods.items[i].psys.uid == sys->uid;
        if (found || sys->object < 0 || sys->object >= s->object_count || s->objects[sys->object].type != OBJ_MESH) continue;
        Modifier md;
        modifier_defaults(&md, MOD_PARTICLE_SYSTEM);
        md.object = sys->object;
        md.psys.uid = sys->uid;
        snprintf(md.name, sizeof md.name, "%s", sys->name);
        int last = last_of(s, sys->object);
        insert_at(s, last < 0 ? s->mods.count : last + 1, &md);
    }
}

int modifier_refs(const Modifier* md, int* out) {
    int n = 0;
    switch (md->type) {
    case MOD_MIRROR: if (md->mirror.object >= 0) out[n++] = md->mirror.object; break;
    case MOD_BOOLEAN: if (md->boolean.object >= 0) out[n++] = md->boolean.object; break;
    case MOD_ARRAY:
        if (md->array.use_object && md->array.offset_object >= 0) out[n++] = md->array.offset_object;
        if (md->array.start_cap >= 0) out[n++] = md->array.start_cap;
        if (md->array.end_cap >= 0) out[n++] = md->array.end_cap;
        if (md->array.fit == ARRAY_FIT_CURVE && md->array.curve >= 0) out[n++] = md->array.curve;
        break;
    case MOD_SCREW: if (md->screw.object >= 0) out[n++] = md->screw.object; break;
    case MOD_MASK: if (md->mask.mode == MASK_ARMATURE && md->mask.armature >= 0) out[n++] = md->mask.armature; break;
    case MOD_SURFACE_DEFORM: if (md->sdef.target >= 0) out[n++] = md->sdef.target; break;
    case MOD_MESH_DEFORM: if (md->mdef.object >= 0) out[n++] = md->mdef.object; break;
    case MOD_SHRINKWRAP: if (md->shrinkwrap.target >= 0) out[n++] = md->shrinkwrap.target; break;
    case MOD_LATTICE: if (md->lattice.object >= 0) out[n++] = md->lattice.object; break;
    case MOD_NONLINEAR: if (md->nonlinear.object >= 0) out[n++] = md->nonlinear.object; break;
    case MOD_CLUSTER: if (md->cluster.object >= 0) out[n++] = md->cluster.object; break;
    case MOD_SOFT_MOD: if (md->softmod.object >= 0) out[n++] = md->softmod.object; break;
    case MOD_SPLINE_WRAP: if (md->splinewrap.object >= 0) out[n++] = md->splinewrap.object; break;
    case MOD_WIRE:
        if (md->wire.object >= 0) out[n++] = md->wire.object;
        if (md->wire.base >= 0) out[n++] = md->wire.base;
        break;
    case MOD_PROXIMITY_WRAP: if (md->proxwrap.target >= 0) out[n++] = md->proxwrap.target; break;
    default: break;
    }
    return n;
}

bool mods_object_is_operand(const Scene* s, int object) {
    for (int i = 0; i < s->mods.count; i++) {
        int refs[4];
        int n = modifier_refs(&s->mods.items[i], refs);
        for (int k = 0; k < n; k++)
            if (refs[k] == object && s->mods.items[i].type == MOD_BOOLEAN) return true;
    }
    return false;
}

bool mods_object_generates(const Scene* s, int object, bool editmode) {
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->object != object || md->type == MOD_ARMATURE || md->type == MOD_MESH_SEQUENCE_CACHE || md->type == MOD_TISSUE ||
            modifier_type_physics(md->type))
            continue;
        if (!(md->flags & MODF_VIEWPORT)) continue;
        if (editmode && !(md->flags & MODF_EDITMODE)) continue;
        return true;
    }
    return false;
}

void mods_shift_objects(Modifier* md, int base) {
#define SH(i) ((i) = (i) >= 0 ? (i) + base : (i))
    SH(md->object);
    switch (md->type) {
    case MOD_MIRROR: SH(md->mirror.object); break;
    case MOD_BOOLEAN: SH(md->boolean.object); break;
    case MOD_ARRAY:
        SH(md->array.offset_object);
        SH(md->array.start_cap);
        SH(md->array.end_cap);
        SH(md->array.curve);
        break;
    case MOD_SCREW: SH(md->screw.object); break;
    case MOD_MASK: SH(md->mask.armature); break;
    case MOD_SURFACE_DEFORM: SH(md->sdef.target); break;
    case MOD_MESH_DEFORM: SH(md->mdef.object); break;
    case MOD_SHRINKWRAP: SH(md->shrinkwrap.target); break;
    case MOD_LATTICE: SH(md->lattice.object); break;
    case MOD_NONLINEAR: SH(md->nonlinear.object); break;
    case MOD_CLUSTER: SH(md->cluster.object); break;
    case MOD_SOFT_MOD: SH(md->softmod.object); break;
    case MOD_SPLINE_WRAP: SH(md->splinewrap.object); break;
    case MOD_WIRE:
        SH(md->wire.object);
        SH(md->wire.base);
        break;
    case MOD_PROXIMITY_WRAP: SH(md->proxwrap.target); break;
    default: break;
    }
#undef SH
}

bool mods_append_loaded(Scene* s, const Modifier* md) {
    if (!grow(&s->mods, s->mods.count + 1)) return false;
    s->mods.items[s->mods.count++] = *md;
    mods_touch(s);
    return true;
}
