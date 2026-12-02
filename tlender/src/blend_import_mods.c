// .blend importer: the modifiers Tlender's stack has (Mirror, Bevel, Boolean, Solidify, Array, Subdivision Surface,
// Weld, Triangulate, Screw, Displace), from their DNA structs (DNA_modifier_types.h: the flag bits below; checked
// against files Blender 4.0 and 5.1 write, tools/mod_blend_ref.py).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blend_import_internal.h"
#include "modifier.h"
#include "modifier_types.h"

// BevelModifierData.flags (MOD_BEVEL_OVERLAP_OK, MOD_BEVEL_EVEN_WIDTHS, MOD_BEVEL_HARDEN_NORMALS)
enum { BI_BEVEL_OVERLAP_OK = 1 << 13, BI_BEVEL_EVEN_WIDTHS = 1 << 14, BI_BEVEL_HARDEN = 1 << 15 };

enum {
    BMOD_SUBSURF = 1, BMOD_MIRROR = 5, BMOD_BOOLEAN = 11, BMOD_ARRAY = 12, BMOD_DISPLACE = 14, BMOD_BEVEL = 24,
    BMOD_SOLIDIFY = 33, BMOD_SCREW = 34, BMOD_TRIANGULATE = 44, BMOD_WELD = 55, BMOD_SOFTBODY = 10, BMOD_CLOTH = 22,
    BMOD_MESH_DEFORM = 18, BMOD_MASK = 27, BMOD_SURFACE_DEFORM = 53,
    BMOD_LATTICE = 2, BMOD_DECIMATE = 6, BMOD_SHRINKWRAP = 25, BMOD_REMESH = 41, // plan item M7b
    BMOD_EDGE_SPLIT = 13,
};
// EdgeSplitModifierData.flags
enum { BI_ESPLIT_FROMANGLE = 1 << 1, BI_ESPLIT_FROMFLAG = 1 << 2 };

// The imported object of an Object* member (-1)
static int ob_ref(Ctx* c, BlendRef r, const char* member) {
    BlendRef t = blend_deref(r, member);
    if (!blend_ok(t)) return -1;
    int i = ptrmap_get(&c->ob_map, t.p);
    return i >= 0 ? c->obs[i].tl : -1;
}

static BlendRef as(Ctx* c, BlendRef m, const char* st) {
    const BlendStruct* s = blend_struct_by_name(c->f, st);
    BlendRef r = { c->f, s, m.p, m.block };
    if (!s) r.p = NULL;
    return r;
}

void bi_subsurf_settings(Ctx* c, BlendRef m, SubsurfSettings* s) {
    BlendRef r = as(c, m, "SubsurfModifierData");
    int f = blend_int(r, "flags", 1 << 4), uvs = blend_int(r, "uv_smooth", 4);
    s->simple = blend_int(r, "subdivType", 0) == 1;
    s->levels = blend_int(r, "levels", 1);
    s->render_levels = blend_int(r, "renderLevels", 2);
    s->quality = blend_int(r, "quality", 3);
    s->creases = (f >> 4) & 1;
    s->limit_surface = !((f >> 6) & 1);
    // Blender: none, corners, corners + junctions, + concave, boundaries, all
    s->uv_smooth = uvs == 0 ? SUBSURF_UV_NONE : (uvs <= 3 ? SUBSURF_UV_KEEP_CORNERS : (uvs == 4 ? SUBSURF_UV_KEEP_BOUNDARIES : SUBSURF_UV_ALL));
    s->boundary = blend_int(r, "boundary_smooth", 0) == 1 ? SUBSURF_BOUNDARY_KEEP_CORNERS : SUBSURF_BOUNDARY_ALL;
}

int bi_modifier_type(int btype) {
    switch (btype) {
    case BMOD_SUBSURF: return MOD_SUBSURF;
    case BMOD_MIRROR: return MOD_MIRROR;
    case BMOD_BOOLEAN: return MOD_BOOLEAN;
    case BMOD_ARRAY: return MOD_ARRAY;
    case BMOD_DISPLACE: return MOD_DISPLACE;
    case BMOD_BEVEL: return MOD_BEVEL;
    case BMOD_SOLIDIFY: return MOD_SOLIDIFY;
    case BMOD_SCREW: return MOD_SCREW;
    case BMOD_TRIANGULATE: return MOD_TRIANGULATE;
    case BMOD_WELD: return MOD_WELD;
    case BMOD_CLOTH: return MOD_CLOTH;
    case BMOD_SOFTBODY: return MOD_SOFTBODY;
    case BMOD_MASK: return MOD_MASK;
    case BMOD_SURFACE_DEFORM: return MOD_SURFACE_DEFORM;
    case BMOD_MESH_DEFORM: return MOD_MESH_DEFORM;
    case BMOD_LATTICE: return MOD_LATTICE;
    case BMOD_DECIMATE: return MOD_DECIMATE;
    case BMOD_SHRINKWRAP: return MOD_SHRINKWRAP;
    case BMOD_REMESH: return MOD_REMESH;
    case BMOD_EDGE_SPLIT: return MOD_EDGE_SPLIT;
    default: return -1;
    }
}

int bi_modifier_btype(int type) {
    for (int b = 0; b < 64; b++)
        if (bi_modifier_type(b) == type) return b;
    return -1;
}

// A vertex group of the imported object by Blender's 1-based index (the cloth's and soft body's groups are indices)
static void vgroup_name(Ctx* c, int object, int index, char* out, int cap) {
    out[0] = 0;
    if (object < 0 || index <= 0) return;
    const Object* o = &c->s->objects[object];
    if (o->mesh < 0) return;
    const Mesh* me = &c->s->meshes[o->mesh];
    if (index <= me->vgroup_count) snprintf(out, (size_t)cap, "%s", me->vgroups[index - 1].name);
}

// The object's own Blender ref (the soft body's settings live on the object: Object.soft)
static BlendRef object_ref(Ctx* c, int object) {
    for (int i = 0; i < c->ob_count; i++)
        if (c->obs[i].tl == object) return c->obs[i].ob;
    return blend_null();
}

// ClothSimSettings.flags and ClothCollSettings.flags (DNA_cloth_types.h)
enum { BI_CLOTH_PINNING = 1 << 3, BI_CLOTH_SEW = 1 << 14, BI_CLOTH_DYNAMIC_MESH = 1 << 11, BI_CLOTH_PRESSURE = 1 << 5,
       BI_CLOTH_PRESSURE_VOL = 1 << 6, BI_COLL_ENABLED = 1 << 1, BI_COLL_SELF = 1 << 2 }; // (measured in 4.0 and 5.1 files)
// Object.softflag (DNA_object_force_types.h)
enum { BI_SB_GOAL = 2, BI_SB_EDGES = 4, BI_SB_SELF = 512 };

static void import_weights(BlendRef ew, PhysWeights* w) {
    if (!blend_ok(ew)) return;
    w->gravity = blend_float(ew, "global_gravity", 1.0f);
    float wt[14];
    int nw = blend_floats(ew, "weight", wt, 14);
    if (nw > 0) w->all = wt[0];
    for (int k = 1; k < nw && k < FIELD_TYPE_MAX; k++) w->type[k] = wt[k];
}

static void import_cloth(Ctx* c, int object, BlendRef m, Modifier* x) {
    BlendRef r = as(c, m, "ClothModifierData");
    BlendRef sp = blend_deref(r, "sim_parms"), cp = blend_deref(r, "coll_parms"), pc = blend_deref(r, "point_cache");
    ClothSettings* s = &x->cloth;
    if (blend_ok(sp)) {
        s->quality = blend_int(sp, "stepsPerFrame", s->quality);
        s->mass = blend_float(sp, "mass", s->mass);
        s->air_damping = blend_float(sp, "Cvi", s->air_damping);
        s->time_scale = blend_float(sp, "time_scale", s->time_scale);
        s->tension_stiffness = blend_float(sp, "tension", s->tension_stiffness);
        s->compression_stiffness = blend_float(sp, "compression", s->compression_stiffness);
        s->shear_stiffness = blend_float(sp, "shear", s->shear_stiffness);
        s->bending_stiffness = blend_float(sp, "bending", s->bending_stiffness);
        s->tension_stiffness_max = blend_float(sp, "max_tension", s->tension_stiffness_max);
        s->compression_stiffness_max = blend_float(sp, "max_compression", s->compression_stiffness_max);
        s->shear_stiffness_max = blend_float(sp, "max_shear", s->shear_stiffness_max);
        s->bending_stiffness_max = blend_float(sp, "max_bend", s->bending_stiffness_max);
        s->tension_damping = blend_float(sp, "tension_damp", s->tension_damping);
        s->compression_damping = blend_float(sp, "compression_damp", s->compression_damping);
        s->shear_damping = blend_float(sp, "shear_damp", s->shear_damping);
        s->bending_damping = blend_float(sp, "bending_damping", s->bending_damping);
        s->pin_stiffness = blend_float(sp, "goalspring", s->pin_stiffness);
        s->sewing_force_max = blend_float(sp, "max_sewing", s->sewing_force_max);
        s->shrink_min = blend_float(sp, "shrink_min", s->shrink_min);
        s->shrink_max = blend_float(sp, "shrink_max", s->shrink_max);
        s->uniform_pressure_force = blend_float(sp, "uniform_pressure_force", s->uniform_pressure_force);
        s->target_volume = blend_float(sp, "target_volume", s->target_volume);
        s->pressure_factor = blend_float(sp, "pressure_factor", s->pressure_factor);
        s->fluid_density = blend_float(sp, "fluid_density", s->fluid_density);
        int fl = blend_int(sp, "flags", 0);
        s->use_sewing_springs = (fl & BI_CLOTH_SEW) != 0;
        s->use_dynamic_mesh = (fl & BI_CLOTH_DYNAMIC_MESH) != 0;
        s->use_pressure = (fl & BI_CLOTH_PRESSURE) != 0;
        s->use_pressure_volume = (fl & BI_CLOTH_PRESSURE_VOL) != 0;
        vgroup_name(c, object, blend_int(sp, "vgroup_mass", 0), s->vertex_group_mass, TL_CLOTH_GROUP_LEN);
        vgroup_name(c, object, blend_int(sp, "vgroup_struct", 0), s->vertex_group_structural_stiffness, TL_CLOTH_GROUP_LEN);
        vgroup_name(c, object, blend_int(sp, "vgroup_shear", 0), s->vertex_group_shear_stiffness, TL_CLOTH_GROUP_LEN);
        vgroup_name(c, object, blend_int(sp, "vgroup_bend", 0), s->vertex_group_bending, TL_CLOTH_GROUP_LEN);
        vgroup_name(c, object, blend_int(sp, "vgroup_shrink", 0), s->vertex_group_shrink, TL_CLOTH_GROUP_LEN);
        vgroup_name(c, object, blend_int(sp, "vgroup_pressure", 0), s->vertex_group_pressure, TL_CLOTH_GROUP_LEN);
        import_weights(blend_deref(sp, "effector_weights"), &s->weights);
    }
    if (blend_ok(cp)) {
        s->distance_min = blend_float(cp, "epsilon", s->distance_min);
        s->friction = blend_float(cp, "friction", s->friction);
        s->collision_damping = blend_float(cp, "damping", s->collision_damping);
        s->self_distance_min = blend_float(cp, "selfepsilon", s->self_distance_min);
        s->self_friction = blend_float(cp, "self_friction", s->self_friction);
        s->collision_quality = blend_int(cp, "loop_count", s->collision_quality);
        s->impulse_clamp = blend_float(cp, "clamp", s->impulse_clamp);
        s->self_impulse_clamp = blend_float(cp, "self_clamp", s->self_impulse_clamp);
        int fl = blend_int(cp, "flags", BI_COLL_ENABLED);
        s->use_collision = (fl & BI_COLL_ENABLED) != 0;
        s->use_self_collision = (fl & BI_COLL_SELF) != 0;
        vgroup_name(c, object, blend_int(cp, "vgroup_selfcol", 0), s->vertex_group_self_collisions, TL_CLOTH_GROUP_LEN);
        vgroup_name(c, object, blend_int(cp, "vgroup_objcol", 0), s->vertex_group_object_collisions, TL_CLOTH_GROUP_LEN);
    }
    if (blend_ok(pc)) {
        s->frame_start = blend_int(pc, "startframe", s->frame_start);
        s->frame_end = blend_int(pc, "endframe", s->frame_end);
    }
}

static void import_softbody(Ctx* c, int object, Modifier* x) {
    BlendRef ob = object_ref(c, object);
    BlendRef sb = blend_deref(ob, "soft");
    SoftBodySettings* s = &x->softbody;
    if (!blend_ok(sb)) return;
    s->mass = blend_float(sb, "nodemass", s->mass);
    s->friction = blend_float(sb, "mediafrict", s->friction);
    s->speed = blend_float(sb, "physics_speed", s->speed);
    s->goal_default = blend_float(sb, "defgoal", s->goal_default);
    s->goal_min = blend_float(sb, "mingoal", s->goal_min);
    s->goal_max = blend_float(sb, "maxgoal", s->goal_max);
    s->goal_spring = blend_float(sb, "goalspring", s->goal_spring);
    s->goal_friction = blend_float(sb, "goalfrict", s->goal_friction);
    s->pull = blend_float(sb, "inspring", s->pull);
    s->push = blend_float(sb, "inpush", s->push);
    s->damping = blend_float(sb, "infrict", s->damping);
    s->bend = blend_float(sb, "secondspring", s->bend);
    s->shear = blend_float(sb, "shearstiff", s->shear);
    s->ball_size = blend_float(sb, "colball", s->ball_size);
    int fl = blend_int(ob, "softflag", BI_SB_GOAL | BI_SB_EDGES);
    s->use_goal = (fl & BI_SB_GOAL) != 0;
    s->use_edges = (fl & BI_SB_EDGES) != 0;
    s->use_self_collision = (fl & BI_SB_SELF) != 0;
    vgroup_name(c, object, blend_int(sb, "vertgroup", 0), s->vertex_group_goal, TL_CLOTH_GROUP_LEN);
    blend_str(sb, "namedVG_Mass", s->vertex_group_mass, sizeof s->vertex_group_mass);
    blend_str(sb, "namedVG_Spring_K", s->vertex_group_spring, sizeof s->vertex_group_spring);
    import_weights(blend_deref(sb, "effector_weights"), &s->weights);
    BlendRef shared = blend_deref(sb, "shared");
    BlendRef pc = blend_ok(shared) ? blend_deref(shared, "pointcache") : blend_deref(sb, "pointcache");
    if (blend_ok(pc)) {
        s->frame_start = blend_int(pc, "startframe", s->frame_start);
        s->frame_end = blend_int(pc, "endframe", s->frame_end);
    }
}

bool bi_import_modifier(Ctx* c, int object, BlendRef m, BlendRef md, int btype, bool* approx) {
    int type = bi_modifier_type(btype);
    if (type < 0) return false;
    Modifier x;
    modifier_defaults(&x, type);
    x.object = object;
    blend_str(md, "name", x.name, sizeof x.name);
    int mode = blend_int(md, "mode", 3);
    x.flags = (mode & 1 ? MODF_VIEWPORT : 0) | (mode & 2 ? MODF_RENDER : 0) | (mode & 4 ? MODF_EDITMODE : 0) |
              (mode & 8 ? MODF_CAGE : 0) | MODF_EXPANDED;
    switch (type) {
    case MOD_MIRROR: {
        BlendRef r = as(c, m, "MirrorModifierData");
        MirrorSettings* s = &x.mirror;
        int f = blend_int(r, "flag", 1 << 3);
        s->axis = (uint8_t)((f >> 3) & 7);
        s->bisect = (uint8_t)((f >> 8) & 7);
        s->flip = (uint8_t)((f >> 11) & 7);
        s->clip = f & 1;
        s->mirror_u = (f >> 1) & 1;
        s->mirror_v = (f >> 2) & 1;
        s->vgroups = (f >> 6) & 1;
        s->merge = !((f >> 7) & 1);
        s->merge_dist = blend_float(r, "tolerance", 0.001f);
        s->bisect_dist = blend_float(r, "bisect_threshold", 0.001f);
        float uv[2] = { 0, 0 }, uvc[2] = { 0, 0 };
        blend_floats(r, "uv_offset", uv, 2);
        blend_floats(r, "uv_offset_copy", uvc, 2);
        s->mirror_offset_u = uv[0], s->mirror_offset_v = uv[1];
        s->offset_u = uvc[0], s->offset_v = uvc[1];
        s->object = ob_ref(c, r, "mirror_ob");
        break;
    }
    case MOD_BEVEL: {
        BlendRef r = as(c, m, "BevelModifierData");
        BevelSettings* s = &x.bevel;
        s->width = blend_float(r, "value", 0.1f);
        s->segments = blend_int(r, "res", 1);
        int vf = blend_int(r, "val_flags", 0), lf = blend_int(r, "lim_flags", 1 << 3), fl = blend_int(r, "flags", 0);
        s->offset_type = (uint8_t)(vf >= 0 && vf <= 4 ? vf : 0);
        if (s->offset_type == BEVEL_PERCENT) s->width = blend_float(r, "value", 10.0f);
        s->limit = (lf & (1 << 3)) ? BEVEL_LIMIT_ANGLE : ((lf & (1 << 4)) ? BEVEL_LIMIT_WEIGHT : BEVEL_LIMIT_NONE);
        if (lf & (1 << 5)) *approx = true; // vertex group limit
        s->angle = blend_float(r, "bevel_angle", 0.5235988f);
        s->profile = blend_float(r, "profile", 0.5f);
        s->clamp = !(fl & BI_BEVEL_OVERLAP_OK);
        s->harden = (fl & BI_BEVEL_HARDEN) != 0;
        s->mark_seam = (blend_int(r, "edge_flags", 0) & 1) != 0;
        s->mark_sharp = (blend_int(r, "edge_flags", 0) & 2) != 0;
        s->loop_slide = !(fl & BI_BEVEL_EVEN_WIDTHS);
        s->material = blend_int(r, "mat", -1);
        if (blend_int(r, "affect_type", 1) != 1 || blend_int(r, "profile_type", 0) != 0) *approx = true; // vertices, custom
        break;
    }
    case MOD_BOOLEAN: {
        BlendRef r = as(c, m, "BooleanModifierData");
        BooleanSettings* s = &x.boolean;
        int op = blend_int(r, "operation", 2), sol = blend_int(r, "solver", 1), f = blend_int(r, "flag", 0);
        s->op = (uint8_t)(op >= 0 && op <= 2 ? op : 2);
        s->solver = sol == 0 ? BOOL_FAST : BOOL_EXACT; // Manifold (4.5+) runs as Exact
        if (sol > 1) *approx = true;
        s->self_intersection = f & 1;
        s->hole_tolerant = (f >> 3) & 1;
        s->double_threshold = blend_float(r, "double_threshold", 1e-6f);
        s->object = ob_ref(c, r, "object");
        if (f & (1 << 2)) *approx = true; // a collection operand
        break;
    }
    case MOD_SOLIDIFY: {
        BlendRef r = as(c, m, "SolidifyModifierData");
        SolidifySettings* s = &x.solidify;
        int f = blend_int(r, "flag", 1);
        s->thickness = blend_float(r, "offset", 0.01f);
        s->offset = blend_float(r, "offset_fac", -1.0f);
        s->rim = f & 1;
        s->even = (f >> 1) & 1;
        s->quality_normals = (f >> 2) & 1;
        s->flip = (f >> 5) & 1;
        s->rim_only = (f >> 6) & 1;
        s->material_offset = blend_int(r, "mat_ofs", 0);
        s->material_offset_rim = blend_int(r, "mat_ofs_rim", 0);
        if (blend_int(r, "mode", 0) != 0) *approx = true; // Complex mode runs as Simple
        break;
    }
    case MOD_ARRAY: {
        BlendRef r = as(c, m, "ArrayModifierData");
        ArraySettings* s = &x.array;
        int fit = blend_int(r, "fit_type", 0), ot = blend_int(r, "offset_type", 2), fl = blend_int(r, "flags", 0);
        s->fit = fit == 1 ? ARRAY_FIT_LENGTH : fit == 2 ? ARRAY_FIT_CURVE : ARRAY_FIT_COUNT;
        s->curve = ob_ref(c, r, "curve_ob");
        s->count = blend_int(r, "count", 2);
        s->length = blend_float(r, "length", 0.0f);
        s->use_constant = ot & 1;
        s->use_relative = (ot >> 1) & 1;
        s->use_object = (ot >> 2) & 1;
        blend_floats(r, "offset", &s->constant.x, 3);
        blend_floats(r, "scale", &s->relative.x, 3);
        s->merge = fl & 1;
        s->merge_first_last = (fl >> 1) & 1;
        s->merge_dist = blend_float(r, "merge_dist", 0.01f);
        s->offset_object = ob_ref(c, r, "offset_ob");
        s->start_cap = ob_ref(c, r, "start_cap");
        s->end_cap = ob_ref(c, r, "end_cap");
        float uv[2] = { 0, 0 };
        blend_floats(r, "uv_offset", uv, 2);
        s->offset_u = uv[0], s->offset_v = uv[1];
        break;
    }
    case MOD_SUBSURF: bi_subsurf_settings(c, m, &x.subsurf); break;
    case MOD_WELD: {
        BlendRef r = as(c, m, "WeldModifierData");
        x.weld.distance = blend_float(r, "merge_dist", 0.001f);
        x.weld.mode = blend_int(r, "mode", 0) == 1 ? WELD_CONNECTED : WELD_ALL;
        x.weld.loose_edges = (blend_int(r, "flag", 0) >> 1) & 1;
        break;
    }
    case MOD_EDGE_SPLIT: {
        BlendRef r = as(c, m, "EdgeSplitModifierData");
        int f = blend_int(r, "flags", BI_ESPLIT_FROMANGLE | BI_ESPLIT_FROMFLAG);
        x.esplit.angle = blend_float(r, "split_angle", 0.5235988f);
        x.esplit.use_angle = (f & BI_ESPLIT_FROMANGLE) != 0;
        x.esplit.use_sharp = (f & BI_ESPLIT_FROMFLAG) != 0;
        break;
    }
    case MOD_TRIANGULATE: {
        BlendRef r = as(c, m, "TriangulateModifierData");
        int q = blend_int(r, "quad_method", 3), n = blend_int(r, "ngon_method", 0);
        x.tri.quad_method = (uint8_t)(q >= 0 && q <= 4 ? q : 3);
        x.tri.ngon_method = n == 1 ? TRI_NGON_CLIP : TRI_NGON_BEAUTY;
        x.tri.min_vertices = blend_int(r, "min_vertices", 4);
        break;
    }
    case MOD_SCREW: {
        BlendRef r = as(c, m, "ScrewModifierData");
        ScrewSettings* s = &x.screw;
        int f = blend_int(r, "flag", 1 << 5);
        s->steps = blend_int(r, "steps", 16);
        s->render_steps = blend_int(r, "render_steps", 16);
        s->iterations = blend_int(r, "iter", 1);
        s->screw_offset = blend_float(r, "screw_ofs", 0.0f);
        s->angle = blend_float(r, "angle", 6.2831853f);
        s->merge_dist = blend_float(r, "merge_dist", 0.01f);
        s->axis = (uint8_t)(blend_int(r, "axis", 2) % 3);
        s->flip = f & 1;
        s->calc_normals = (f >> 1) & 1;
        s->object_offset = (f >> 2) & 1;
        s->smooth = (f >> 5) & 1;
        s->merge = (f >> 8) & 1;
        s->object = ob_ref(c, r, "ob_axis");
        break;
    }
    case MOD_DISPLACE: {
        BlendRef r = as(c, m, "DisplaceModifierData");
        DisplaceSettings* s = &x.displace;
        int dir = blend_int(r, "direction", 3);
        s->direction = (uint8_t)(dir >= 0 && dir <= 3 ? dir : DISP_NORMAL);
        if (dir > 3) *approx = true;
        s->global = blend_int(r, "space", 0) == 1;
        s->strength = blend_float(r, "strength", 1.0f);
        s->mid_level = blend_float(r, "midlevel", 0.5f);
        blend_str(r, "defgrp_name", s->vgroup, sizeof s->vgroup);
        s->invert_vgroup = blend_int(r, "flag", 0) & 1;
        if (blend_ok(blend_deref(r, "texture"))) *approx = true; // textures are not read
        break;
    }
    case MOD_MASK: { // MaskModifierData: flag MOD_MASK_INV 1, MOD_MASK_SMOOTH 2 (Smooth is not done: cut at the vertices)
        BlendRef r = as(c, m, "MaskModifierData");
        MaskSettings* s = &x.mask;
        blend_str(r, "vgroup", s->vgroup, sizeof s->vgroup);
        s->armature = ob_ref(c, r, "ob_arm");
        s->threshold = blend_float(r, "threshold", 0.0f);
        int fl = blend_int(r, "flag", 0);
        s->invert = fl & 1;
        s->mode = blend_int(r, "mode", 0) == 1 ? MASK_ARMATURE : MASK_VGROUP;
        if (fl & 2) *approx = true;
        break;
    }
    case MOD_SURFACE_DEFORM: { // flags: MOD_SDEF_INVERT_VGROUP 2; bound when it has its binding (verts)
        BlendRef r = as(c, m, "SurfaceDeformModifierData");
        SurfaceDeformSettings* s = &x.sdef;
        s->target = ob_ref(c, r, "target");
        s->falloff = blend_float(r, "falloff", 4.0f);
        s->strength = blend_float(r, "strength", 1.0f);
        blend_str(r, "defgrp_name", s->vgroup, sizeof s->vgroup);
        s->invert_vgroup = (blend_int(r, "flags", 0) & 2) != 0;
        s->bound = blend_ptr(r, "verts", 0) != 0; // bound again here: in the target's rest (no deformation)
        break;
    }
    case MOD_MESH_DEFORM: { // flag: MOD_MDEF_INVERT_VGROUP 1, MOD_MDEF_DYNAMIC_BIND 2; bound with its cage positions
        BlendRef r = as(c, m, "MeshDeformModifierData");
        MeshDeformSettings* s = &x.mdef;
        s->object = ob_ref(c, r, "object");
        blend_str(r, "defgrp_name", s->vgroup, sizeof s->vgroup);
        int fl = blend_int(r, "flag", 0);
        s->invert_vgroup = fl & 1;
        s->dynamic = (fl & 2) != 0;
        s->precision = blend_int(r, "gridsize", 5);
        s->bound = blend_ptr(r, "bindcagecos", 0) != 0 || blend_ptr(r, "bindweights", 0) != 0;
        *approx = true; // mean value weights instead of Blender's harmonic ones
        break;
    }
    case MOD_DECIMATE: { // DecimateModifierData: flag 1 invert group, 2 triangulate, 4 all boundaries, 8 symmetry
        BlendRef r = as(c, m, "DecimateModifierData");
        DecimateSettings* s = &x.decimate;
        int mode = blend_int(r, "mode", 0), fl = blend_int(r, "flag", 0);
        s->mode = (uint8_t)(mode >= 0 && mode <= 2 ? mode : DECIM_COLLAPSE);
        s->ratio = blend_float(r, "percent", 1.0f);
        s->iterations = blend_int(r, "iter", 0);
        s->angle_limit = blend_float(r, "angle", 0.0872665f);
        s->triangulate = (fl & 2) != 0;
        s->dissolve_boundaries = (fl & 4) != 0;
        char vg[64] = "";
        blend_str(r, "defgrp_name", vg, sizeof vg);
        if (vg[0] || (fl & 8) || blend_int(r, "delimit", 0)) *approx = true; // the group, Symmetry and Delimit are not done
        break;
    }
    case MOD_REMESH: { // RemeshModifierData: flag 1 remove disconnected, 2 smooth shading; mode 0 Blocks .. 3 Voxel
        BlendRef r = as(c, m, "RemeshModifierData");
        RemeshSettings* s = &x.remesh;
        int mode = blend_int(r, "mode", 3), fl = blend_int(r, "flag", 1);
        s->mode = (uint8_t)(mode >= 0 && mode <= 3 ? mode : REMESH_VOXEL);
        s->octree_depth = blend_int(r, "depth", 4);
        s->scale = blend_float(r, "scale", 0.9f);
        s->voxel_size = blend_float(r, "voxel_size", 0.1f);
        s->threshold = blend_float(r, "threshold", 1.0f);
        s->remove_disconnected = (fl & 1) != 0;
        s->smooth_shade = (fl & 2) != 0;
        // Sharp is evaluated as Smooth; the voxel mode's adaptivity is not done
        if (s->mode == REMESH_SHARP || (s->mode == REMESH_VOXEL && blend_float(r, "adaptivity", 0.0f) > 0.0f)) *approx = true;
        break;
    }
    case MOD_SHRINKWRAP: { // shrinkOpts: 1 positive, 2 negative, 8 cull front, 16 cull back, 64 invert group, 128 invert cull
        BlendRef r = as(c, m, "ShrinkwrapModifierData");
        ShrinkwrapSettings* s = &x.shrinkwrap;
        int type = blend_int(r, "shrinkType", 0), opts = blend_int(r, "shrinkOpts", 1), mode = blend_int(r, "shrinkMode", 0);
        s->target = ob_ref(c, r, "target");
        s->method = (uint8_t)(type >= 0 && type <= 2 ? type : SHRINK_NEAREST_SURFACE);
        if (type == 3) *approx = true; // Target Normal Project: read as the nearest surface point
        s->mode = (uint8_t)(mode >= 0 && mode <= 4 ? mode : SHRINK_MODE_ON_SURFACE);
        s->offset = blend_float(r, "keepDist", 0.0f);
        s->project_limit = blend_float(r, "projLimit", 0.0f);
        s->project_axis = (uint8_t)(blend_int(r, "projAxis", 0) & 7);
        s->positive = (opts & 1) != 0;
        s->negative = (opts & 2) != 0;
        s->cull = (opts & 8) ? SHRINK_CULL_FRONT : (opts & 16) ? SHRINK_CULL_BACK : SHRINK_CULL_OFF;
        blend_str(r, "vgroup_name", s->vgroup, sizeof s->vgroup);
        s->invert_vgroup = (opts & 64) != 0;
        if ((opts & 128) || blend_int(r, "subsurfLevels", 0) > 0 || blend_ok(blend_deref(r, "auxTarget"))) *approx = true;
        break;
    }
    case MOD_LATTICE: { // LatticeModifierData: flag 1 invert group
        BlendRef r = as(c, m, "LatticeModifierData");
        LatticeSettings* s = &x.lattice;
        s->object = ob_ref(c, r, "object");
        s->strength = blend_float(r, "strength", 1.0f);
        blend_str(r, "name", s->vgroup, sizeof s->vgroup);
        s->invert_vgroup = (blend_int(r, "flag", 0) & 1) != 0;
        break;
    }
    case MOD_CLOTH: import_cloth(c, object, m, &x); break;
    case MOD_SOFTBODY: import_softbody(c, object, &x); break;
    default: return false;
    }
    if (!mods_append_loaded(c->s, &x)) return false;
    return true;
}
