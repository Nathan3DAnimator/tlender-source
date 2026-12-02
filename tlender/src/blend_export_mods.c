// .blend exporter: the modifiers of Tlender's stack as Blender's DNA structs (the inverse of blend_import_mods.c,
// same flag bits). The templates have no instance of them: each struct is new (zeroed), with every member Blender
// reads set from the settings or to the DNA default (DNA_modifier_defaults.h), and the ModifierData header copied
// from the template's Armature modifier (mode, flag, ui_expand_flag).
#include <string.h>

#include "blend_export_internal.h"
#include "modifier.h"
#include "modifier_types.h"

static uint64_t ob_ref(const Exp* e, int object) {
    if (object < 0 || object >= e->s->object_count || !e->export_ob[object]) return 0;
    return e->ob_addr[object];
}

// A new modifier struct of that DNA type with its header filled: Blender's type id, name, the Tlender toggles
// (eModifierMode) and the panel open or closed.
BwRef exp_modifier_new(Exp* e, const char* struct_name, int btype, const char* name, uint32_t flags, int uid) {
    BwRef md = exp_proto(e, struct_name, NULL);
    if (!bw_ok(md)) return md;
    BwRef h = bw_member(md, "modifier");
    BwRef ah = bw_member(exp_proto(e, "ArmatureModifierData", NULL), "modifier");
    static const char* const copy[] = { "mode", "flag", "ui_expand_flag" };
    for (int k = 0; k < 3 && bw_ok(ah); k++)
        if (bw_has(h, copy[k])) bw_set_i(h, copy[k], (long long)bw_get_num(ah, copy[k], 0, k == 0 ? 7 : 0));
    bw_set_i(h, "type", btype);
    bw_set_str(h, "name", name);
    bw_set_i(h, "mode", (flags & MODF_VIEWPORT ? 1 : 0) | (flags & MODF_RENDER ? 2 : 0) | (flags & MODF_EDITMODE ? 4 : 0) |
                            (flags & MODF_CAGE ? 8 : 0));
    if (bw_has(h, "ui_expand_flag")) bw_set_i(h, "ui_expand_flag", flags & MODF_EXPANDED ? 1 : 0);
    if (bw_has(h, "persistent_uid")) bw_set_i(h, "persistent_uid", uid);
    return md;
}

static void set_v2(BwRef r, const char* member, float a, float b) {
    float v[2] = { a, b };
    bw_set_fv(r, member, v, 2);
}

// --- Cloth and Soft Body (the inverse of blend_import_mods.c's): every member Blender reads, from the settings or
// its DNA default (DNA_cloth_defaults.h, sbNew, BKE_ptcache_add, BKE_effector_add_weights) ---

// Blender's 1-based vertex group index of a group name of the object (0: none)
static int group_index(const Exp* e, int object, const char* name) {
    if (!name || !name[0] || object < 0) return 0;
    const Object* o = &e->s->objects[object];
    if (o->mesh < 0) return 0;
    int g = mesh_vgroup_find(&e->s->meshes[o->mesh], name);
    return g >= 0 ? g + 1 : 0;
}

static uint64_t new_weights(Exp* e, const PhysWeights* pw) {
    BwRef w = bw_new(&e->w, "EffectorWeights", 1);
    if (!bw_ok(w)) return 0;
    bw_set_f(w, "global_gravity", pw->gravity);
    float wt[14];
    wt[0] = pw->all;
    for (int k = 1; k < 14; k++) wt[k] = k < FIELD_TYPE_MAX ? pw->type[k] : 1.0f;
    bw_set_fv(w, "weight", wt, 14);
    bw_set_i(w, "flag", 1); // EFF_WEIGHT_DO_HAIR
    return w.addr;
}

// A point cache in the owner's list (Blender reads the cache through it)
static uint64_t new_pointcache(Exp* e, BwRef owner, const char* listbase, int start, int end) {
    BwRef pc = bw_new(&e->w, "PointCache", 1);
    if (!bw_ok(pc)) return 0;
    bw_set_i(pc, "startframe", start);
    bw_set_i(pc, "endframe", end);
    bw_set_i(pc, "step", 1);
    bw_set_i(pc, "index", -1);
    bw_list_append(owner, listbase, pc);
    return pc.addr;
}

static bool write_cloth(Exp* e, BwRef md, const Modifier* m) {
    const ClothSettings* c = &m->cloth;
    BwRef sp = bw_new(&e->w, "ClothSimSettings", 1);
    BwRef cp = bw_new(&e->w, "ClothCollSettings", 1);
    if (!bw_ok(sp) || !bw_ok(cp)) return false;
    float grav[3] = { 0.0f, 0.0f, -9.81f };
    bw_set_fv(sp, "gravity", grav, 3);
    bw_set_f(sp, "Cvi", c->air_damping);
    bw_set_f(sp, "mass", c->mass);
    bw_set_f(sp, "structural", c->tension_stiffness);
    bw_set_f(sp, "tension", c->tension_stiffness);
    bw_set_f(sp, "compression", c->compression_stiffness);
    bw_set_f(sp, "shear", c->shear_stiffness);
    bw_set_f(sp, "bending", c->bending_stiffness);
    bw_set_f(sp, "max_struct", c->tension_stiffness_max);
    bw_set_f(sp, "max_tension", c->tension_stiffness_max);
    bw_set_f(sp, "max_compression", c->compression_stiffness_max);
    bw_set_f(sp, "max_shear", c->shear_stiffness_max);
    bw_set_f(sp, "max_bend", c->bending_stiffness_max);
    bw_set_f(sp, "max_sewing", c->sewing_force_max);
    bw_set_f(sp, "timescale", 1.0f);
    bw_set_f(sp, "time_scale", c->time_scale);
    bw_set_f(sp, "maxgoal", 1.0f);
    bw_set_f(sp, "eff_force_scale", 1000.0f);
    bw_set_f(sp, "eff_wind_scale", 250.0f);
    bw_set_f(sp, "goalspring", c->pin_stiffness);
    bw_set_f(sp, "shrink_min", c->shrink_min);
    bw_set_f(sp, "shrink_max", c->shrink_max);
    bw_set_f(sp, "bending_damping", c->bending_damping);
    bw_set_f(sp, "tension_damp", c->tension_damping);
    bw_set_f(sp, "compression_damp", c->compression_damping);
    bw_set_f(sp, "shear_damp", c->shear_damping);
    bw_set_f(sp, "voxel_cell_size", 0.1f);
    bw_set_i(sp, "stepsPerFrame", c->quality);
    bw_set_i(sp, "maxspringlen", 10);
    bw_set_i(sp, "presets", 2);
    bw_set_i(sp, "bending_model", 1); // angular
    bw_set_f(sp, "internal_spring_max_diversion", 0.785398f);
    bw_set_f(sp, "internal_tension", 15.0f);
    bw_set_f(sp, "internal_compression", 15.0f);
    bw_set_f(sp, "max_internal_tension", 15.0f);
    bw_set_f(sp, "max_internal_compression", 15.0f);
    bw_set_f(sp, "uniform_pressure_force", c->uniform_pressure_force);
    bw_set_f(sp, "target_volume", c->target_volume);
    bw_set_f(sp, "pressure_factor", c->pressure_factor);
    bw_set_f(sp, "fluid_density", c->fluid_density);
    int fl = 1 << 9; // the internal springs' default
    if (c->use_sewing_springs) fl |= 1 << 14;
    if (c->use_dynamic_mesh) fl |= 1 << 11;
    if (c->use_pressure) fl |= 1 << 5;
    if (c->use_pressure_volume) fl |= 1 << 6;
    bw_set_i(sp, "flags", fl);
    bw_set_i(sp, "vgroup_mass", group_index(e, m->object, c->vertex_group_mass));
    bw_set_i(sp, "vgroup_struct", group_index(e, m->object, c->vertex_group_structural_stiffness));
    bw_set_i(sp, "vgroup_shear", group_index(e, m->object, c->vertex_group_shear_stiffness));
    bw_set_i(sp, "vgroup_bend", group_index(e, m->object, c->vertex_group_bending));
    bw_set_i(sp, "vgroup_shrink", group_index(e, m->object, c->vertex_group_shrink));
    bw_set_i(sp, "vgroup_pressure", group_index(e, m->object, c->vertex_group_pressure));
    bw_set_ptr(sp, "effector_weights", 0, new_weights(e, &c->weights));
    bw_set_f(cp, "epsilon", c->distance_min);
    bw_set_f(cp, "self_friction", c->self_friction);
    bw_set_f(cp, "friction", c->friction);
    bw_set_f(cp, "damping", c->collision_damping);
    bw_set_f(cp, "selfepsilon", c->self_distance_min);
    bw_set_f(cp, "repel_force", 1.0f);
    bw_set_f(cp, "distance_repel", 0.005f);
    bw_set_i(cp, "flags", (c->use_collision ? 1 << 1 : 0) | (c->use_self_collision ? 1 << 2 : 0));
    bw_set_i(cp, "self_loop_count", 1);
    bw_set_i(cp, "loop_count", c->collision_quality);
    bw_set_f(cp, "clamp", c->impulse_clamp);
    bw_set_f(cp, "self_clamp", c->self_impulse_clamp);
    bw_set_i(cp, "vgroup_selfcol", group_index(e, m->object, c->vertex_group_self_collisions));
    bw_set_i(cp, "vgroup_objcol", group_index(e, m->object, c->vertex_group_object_collisions));
    bw_set_ptr(md, "sim_parms", 0, sp.addr);
    bw_set_ptr(md, "coll_parms", 0, cp.addr);
    bw_set_ptr(md, "point_cache", 0, new_pointcache(e, md, "ptcaches", c->frame_start, c->frame_end));
    return true;
}

static bool write_softbody(Exp* e, BwRef ob, const Modifier* m) {
    const SoftBodySettings* s = &m->softbody;
    BwRef sb = bw_new(&e->w, "SoftBody", 1);
    BwRef sh = bw_new(&e->w, "SoftBody_Shared", 1);
    if (!bw_ok(sb) || !bw_ok(sh)) return false;
    bw_set_f(sb, "mediafrict", s->friction);
    bw_set_f(sb, "nodemass", s->mass);
    bw_set_f(sb, "grav", 9.8f);
    bw_set_f(sb, "physics_speed", s->speed);
    bw_set_f(sb, "rklimit", 0.1f);
    bw_set_f(sb, "goalspring", s->goal_spring);
    bw_set_f(sb, "goalfrict", s->goal_friction);
    bw_set_f(sb, "mingoal", s->goal_min);
    bw_set_f(sb, "maxgoal", s->goal_max);
    bw_set_f(sb, "defgoal", s->goal_default);
    bw_set_i(sb, "vertgroup", group_index(e, m->object, s->vertex_group_goal));
    bw_set_str(sb, "namedVG_Mass", s->vertex_group_mass);
    bw_set_str(sb, "namedVG_Spring_K", s->vertex_group_spring);
    bw_set_i(sb, "fuzzyness", 1);
    bw_set_f(sb, "inspring", s->pull);
    bw_set_f(sb, "inpush", s->push);
    bw_set_f(sb, "infrict", s->damping);
    bw_set_f(sb, "secondspring", s->bend);
    bw_set_f(sb, "shearstiff", s->shear);
    bw_set_f(sb, "colball", s->ball_size);
    bw_set_f(sb, "balldamp", 0.5f);
    bw_set_f(sb, "ballstiff", 1.0f);
    bw_set_i(sb, "sbc_mode", 1);
    bw_set_i(sb, "minloops", 10);
    bw_set_i(sb, "maxloops", 300);
    bw_set_i(sb, "choke", 3);
    bw_set_i(sb, "aeroedge", 0);
    bw_set_ptr(sb, "effector_weights", 0, new_weights(e, &s->weights));
    bw_set_ptr(sh, "pointcache", 0, new_pointcache(e, sh, "ptcaches", s->frame_start, s->frame_end));
    bw_set_ptr(sb, "shared", 0, sh.addr);
    bw_set_ptr(ob, "soft", 0, sb.addr);
    bw_set_i(ob, "softflag", (s->use_goal ? 2 : 0) | (s->use_edges ? 4 : 0) | (s->use_self_collision ? 512 : 0));
    return true;
}

bool exp_write_modifier(Exp* e, BwRef ob, const Modifier* m, int uid) {
    static const char* const structs[] = {
        [MOD_MIRROR] = "MirrorModifierData", [MOD_BEVEL] = "BevelModifierData", [MOD_BOOLEAN] = "BooleanModifierData",
        [MOD_SOLIDIFY] = "SolidifyModifierData", [MOD_ARRAY] = "ArrayModifierData", [MOD_SUBSURF] = "SubsurfModifierData",
        [MOD_WELD] = "WeldModifierData", [MOD_TRIANGULATE] = "TriangulateModifierData", [MOD_SCREW] = "ScrewModifierData",
        [MOD_DISPLACE] = "DisplaceModifierData", [MOD_CLOTH] = "ClothModifierData", [MOD_SOFTBODY] = "SoftbodyModifierData",
        [MOD_MASK] = "MaskModifierData", [MOD_SURFACE_DEFORM] = "SurfaceDeformModifierData", [MOD_MESH_DEFORM] = "MeshDeformModifierData",
        [MOD_DECIMATE] = "DecimateModifierData", [MOD_REMESH] = "RemeshModifierData", [MOD_SHRINKWRAP] = "ShrinkwrapModifierData",
        [MOD_LATTICE] = "LatticeModifierData", [MOD_GEOMETRY_NODES] = "NodesModifierData",
        [MOD_EDGE_SPLIT] = "EdgeSplitModifierData",
    };
    // eModifierType
    static const int btypes[] = {
        [MOD_MIRROR] = 5, [MOD_BEVEL] = 24, [MOD_BOOLEAN] = 11, [MOD_SOLIDIFY] = 33, [MOD_ARRAY] = 12, [MOD_SUBSURF] = 1,
        [MOD_WELD] = 55, [MOD_TRIANGULATE] = 44, [MOD_SCREW] = 34, [MOD_DISPLACE] = 14, [MOD_CLOTH] = 22, [MOD_SOFTBODY] = 10,
        [MOD_MASK] = 27, [MOD_SURFACE_DEFORM] = 53, [MOD_MESH_DEFORM] = 18,
        [MOD_DECIMATE] = 6, [MOD_REMESH] = 41, [MOD_SHRINKWRAP] = 25, [MOD_LATTICE] = 2, [MOD_GEOMETRY_NODES] = 57,
        [MOD_EDGE_SPLIT] = 13,
    };
    if (m->type < 0 || m->type >= (int)(sizeof structs / sizeof structs[0]) || !structs[m->type]) return false;
    int btype = btypes[m->type];
    BwRef md = exp_modifier_new(e, structs[m->type], btype, m->name, m->flags, uid);
    if (!bw_ok(md)) return false;
    switch (m->type) {
    case MOD_MIRROR: {
        const MirrorSettings* s = &m->mirror;
        int f = (s->clip ? 1 : 0) | (s->mirror_u ? 2 : 0) | (s->mirror_v ? 4 : 0) | ((s->axis & 7) << 3) |
                (s->vgroups ? 1 << 6 : 0) | (s->merge ? 0 : 1 << 7) | ((s->bisect & 7) << 8) | ((s->flip & 7) << 11);
        bw_set_i(md, "flag", f);
        bw_set_f(md, "tolerance", s->merge_dist);
        bw_set_f(md, "bisect_threshold", s->bisect_dist);
        set_v2(md, "uv_offset", s->mirror_offset_u, s->mirror_offset_v);
        set_v2(md, "uv_offset_copy", s->offset_u, s->offset_v);
        bw_set_ptr(md, "mirror_ob", 0, ob_ref(e, s->object));
        break;
    }
    case MOD_BEVEL: {
        const BevelSettings* s = &m->bevel;
        bw_set_f(md, "value", s->width);
        bw_set_i(md, "res", s->segments);
        bw_set_i(md, "flags", (s->clamp ? 0 : 1 << 13) | (s->loop_slide ? 0 : 1 << 14) | (s->harden ? 1 << 15 : 0));
        bw_set_i(md, "val_flags", s->offset_type);
        bw_set_i(md, "lim_flags", s->limit == BEVEL_LIMIT_ANGLE ? 1 << 3 : (s->limit == BEVEL_LIMIT_WEIGHT ? 1 << 4 : 0));
        bw_set_i(md, "mat", s->material);
        bw_set_i(md, "edge_flags", (s->mark_seam ? 1 : 0) | (s->mark_sharp ? 2 : 0));
        bw_set_i(md, "affect_type", 1); // edges
        bw_set_f(md, "profile", s->profile);
        bw_set_f(md, "bevel_angle", s->angle);
        bw_set_f(md, "spread", 0.1f);
        bw_set_str(md, "edge_weight_name", "bevel_weight_edge"); // 4.3+: the attributes the weights limit reads
        bw_set_str(md, "vertex_weight_name", "bevel_weight_vert");
        break;
    }
    case MOD_BOOLEAN: {
        const BooleanSettings* s = &m->boolean;
        bw_set_ptr(md, "object", 0, ob_ref(e, s->object));
        bw_set_f(md, "double_threshold", s->double_threshold);
        bw_set_i(md, "operation", s->op);
        bw_set_i(md, "solver", s->solver == BOOL_FAST ? 0 : 1);
        bw_set_i(md, "flag", (s->self_intersection ? 1 : 0) | 1 << 1 | (s->hole_tolerant ? 1 << 3 : 0)); // + operand: object
        bw_set_i(md, "bm_flag", 0);
        break;
    }
    case MOD_SOLIDIFY: {
        const SolidifySettings* s = &m->solidify;
        bw_set_f(md, "offset", s->thickness);
        bw_set_f(md, "offset_fac", s->offset);
        bw_set_i(md, "flag", (s->rim ? 1 : 0) | (s->even ? 2 : 0) | (s->quality_normals ? 4 : 0) | (s->flip ? 1 << 5 : 0) |
                                 (s->rim_only ? 1 << 6 : 0));
        bw_set_i(md, "mat_ofs", s->material_offset);
        bw_set_i(md, "mat_ofs_rim", s->material_offset_rim);
        bw_set_i(md, "nonmanifold_offset_mode", 2); // Constraints
        bw_set_f(md, "merge_tolerance", 0.0001f);
        break;
    }
    case MOD_ARRAY: {
        const ArraySettings* s = &m->array;
        bw_set_ptr(md, "start_cap", 0, ob_ref(e, s->start_cap));
        bw_set_ptr(md, "end_cap", 0, ob_ref(e, s->end_cap));
        bw_set_ptr(md, "offset_ob", 0, ob_ref(e, s->offset_object));
        bw_set_fv(md, "offset", &s->constant.x, 3);
        bw_set_fv(md, "scale", &s->relative.x, 3);
        bw_set_f(md, "length", s->length);
        bw_set_f(md, "merge_dist", s->merge_dist);
        bw_set_i(md, "fit_type", s->fit == ARRAY_FIT_LENGTH ? 1 : s->fit == ARRAY_FIT_CURVE ? 2 : 0);
        bw_set_ptr(md, "curve_ob", 0, ob_ref(e, s->curve));
        bw_set_i(md, "offset_type", (s->use_constant ? 1 : 0) | (s->use_relative ? 2 : 0) | (s->use_object ? 4 : 0));
        bw_set_i(md, "flags", (s->merge ? 1 : 0) | (s->merge_first_last ? 2 : 0));
        bw_set_i(md, "count", s->count);
        set_v2(md, "uv_offset", s->offset_u, s->offset_v);
        break;
    }
    case MOD_SUBSURF: {
        const SubsurfSettings* s = &m->subsurf;
        static const int uvs[] = { [SUBSURF_UV_NONE] = 0, [SUBSURF_UV_KEEP_CORNERS] = 1, [SUBSURF_UV_KEEP_BOUNDARIES] = 4,
                                   [SUBSURF_UV_ALL] = 5 };
        bw_set_i(md, "subdivType", s->simple ? 1 : 0);
        bw_set_i(md, "levels", s->levels);
        bw_set_i(md, "renderLevels", s->render_levels);
        bw_set_i(md, "flags", (1 << 2) | (s->creases ? 1 << 4 : 0) | (s->limit_surface ? 0 : 1 << 6)); // + control edges
        bw_set_i(md, "uv_smooth", uvs[s->uv_smooth & 3]);
        bw_set_i(md, "quality", s->quality);
        bw_set_i(md, "boundary_smooth", s->boundary == SUBSURF_BOUNDARY_KEEP_CORNERS ? 1 : 0);
        bw_set_f(md, "adaptive_pixel_size", 1.0f); // 5.0+
        bw_set_f(md, "adaptive_object_edge_length", 0.01f);
        break;
    }
    case MOD_WELD:
        bw_set_f(md, "merge_dist", m->weld.distance);
        bw_set_i(md, "mode", m->weld.mode == WELD_CONNECTED ? 1 : 0);
        bw_set_i(md, "flag", m->weld.loose_edges ? 2 : 0);
        break;
    case MOD_EDGE_SPLIT:
        bw_set_f(md, "split_angle", m->esplit.angle);
        bw_set_i(md, "flags", (m->esplit.use_angle ? 2 : 0) | (m->esplit.use_sharp ? 4 : 0));
        break;
    case MOD_TRIANGULATE:
        bw_set_i(md, "quad_method", m->tri.quad_method);
        bw_set_i(md, "ngon_method", m->tri.ngon_method == TRI_NGON_CLIP ? 1 : 0);
        bw_set_i(md, "min_vertices", m->tri.min_vertices);
        break;
    case MOD_SCREW: {
        const ScrewSettings* s = &m->screw;
        bw_set_ptr(md, "ob_axis", 0, ob_ref(e, s->object));
        bw_set_i(md, "steps", s->steps);
        bw_set_i(md, "render_steps", s->render_steps);
        bw_set_i(md, "iter", s->iterations);
        bw_set_f(md, "screw_ofs", s->screw_offset);
        bw_set_f(md, "angle", s->angle);
        bw_set_f(md, "merge_dist", s->merge_dist);
        bw_set_i(md, "flag", (s->flip ? 1 : 0) | (s->calc_normals ? 2 : 0) | (s->object_offset ? 4 : 0) |
                                 (s->smooth ? 1 << 5 : 0) | (s->merge ? 1 << 8 : 0));
        bw_set_i(md, "axis", s->axis);
        break;
    }
    case MOD_DISPLACE: {
        const DisplaceSettings* s = &m->displace;
        bw_set_f(md, "strength", s->strength);
        bw_set_i(md, "direction", s->direction);
        bw_set_str(md, "defgrp_name", s->vgroup);
        bw_set_f(md, "midlevel", s->mid_level);
        bw_set_i(md, "space", s->global ? 1 : 0);
        bw_set_i(md, "flag", s->invert_vgroup ? 1 : 0);
        break;
    }
    case MOD_MASK: {
        const MaskSettings* s = &m->mask;
        bw_set_str(md, "vgroup", s->vgroup);
        bw_set_ptr(md, "ob_arm", 0, ob_ref(e, s->armature));
        bw_set_f(md, "threshold", s->threshold);
        bw_set_i(md, "flag", s->invert ? 1 : 0);
        bw_set_i(md, "mode", s->mode == MASK_ARMATURE ? 1 : 0);
        break;
    }
    case MOD_SURFACE_DEFORM: { // unbound: Blender binds again with its Bind button (its binding data is its own)
        const SurfaceDeformSettings* s = &m->sdef;
        bw_set_ptr(md, "target", 0, ob_ref(e, s->target));
        bw_set_f(md, "falloff", s->falloff);
        bw_set_f(md, "strength", s->strength);
        bw_set_str(md, "defgrp_name", s->vgroup);
        bw_set_i(md, "flags", s->invert_vgroup ? 2 : 0);
        break;
    }
    case MOD_DECIMATE: {
        const DecimateSettings* s = &m->decimate;
        bw_set_i(md, "mode", s->mode);
        bw_set_f(md, "percent", s->ratio);
        bw_set_i(md, "iter", s->iterations);
        bw_set_f(md, "angle", s->angle_limit);
        bw_set_f(md, "defgrp_factor", 1.0f);
        bw_set_i(md, "flag", (s->triangulate ? 2 : 0) | (s->dissolve_boundaries ? 4 : 0));
        break;
    }
    case MOD_REMESH: {
        const RemeshSettings* s = &m->remesh;
        bw_set_i(md, "mode", s->mode);
        bw_set_i(md, "depth", s->octree_depth);
        bw_set_f(md, "scale", s->scale);
        bw_set_f(md, "voxel_size", s->voxel_size);
        bw_set_f(md, "threshold", s->threshold);
        bw_set_i(md, "hermite_num", 1);
        bw_set_i(md, "flag", (s->remove_disconnected ? 1 : 0) | (s->smooth_shade ? 2 : 0));
        break;
    }
    case MOD_SHRINKWRAP: {
        const ShrinkwrapSettings* s = &m->shrinkwrap;
        bw_set_ptr(md, "target", 0, ob_ref(e, s->target));
        bw_set_i(md, "shrinkType", s->method);
        bw_set_i(md, "shrinkMode", s->mode);
        bw_set_f(md, "keepDist", s->offset);
        bw_set_f(md, "projLimit", s->project_limit);
        bw_set_i(md, "projAxis", s->project_axis & 7);
        bw_set_str(md, "vgroup_name", s->vgroup);
        bw_set_i(md, "shrinkOpts", (s->positive ? 1 : 0) | (s->negative ? 2 : 0) | (s->cull == SHRINK_CULL_FRONT ? 8 : 0) |
                                       (s->cull == SHRINK_CULL_BACK ? 16 : 0) | (s->invert_vgroup ? 64 : 0));
        break;
    }
    case MOD_LATTICE: {
        const LatticeSettings* s = &m->lattice;
        bw_set_ptr(md, "object", 0, ob_ref(e, s->object));
        bw_set_f(md, "strength", s->strength);
        bw_set_str(md, "name", s->vgroup);
        bw_set_i(md, "flag", s->invert_vgroup ? 1 : 0);
        break;
    }
    case MOD_MESH_DEFORM: { // unbound, as Surface Deform
        const MeshDeformSettings* s = &m->mdef;
        bw_set_ptr(md, "object", 0, ob_ref(e, s->object));
        bw_set_str(md, "defgrp_name", s->vgroup);
        bw_set_i(md, "gridsize", s->precision);
        bw_set_i(md, "flag", (s->invert_vgroup ? 1 : 0) | (s->dynamic ? 2 : 0));
        break;
    }
    case MOD_CLOTH:
        if (!write_cloth(e, md, m)) return false;
        break;
    case MOD_GEOMETRY_NODES: { // M2e: its group (written once); no bakes or panels of the template's modifier
        static const char* const clear[] = { "bakes", "bakes_num", "panels", "panels_num", "bake_directory" };
        for (int k = 0; k < 5; k++)
            if (bw_has(md, clear[k])) bw_zero(md, clear[k]);
        uint64_t g = exp_geo_group(e, m->nodes.group);
        bw_set_ptr(md, "node_group", 0, g);
        if (!g && m->nodes.group[0]) return false;
        break;
    }
    case MOD_SOFTBODY:
        if (!write_softbody(e, ob, m)) return false;
        break;
    default: return false;
    }
    bw_list_append(ob, "modifiers", md);
    return true;
}
