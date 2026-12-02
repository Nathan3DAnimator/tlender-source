// Modifier settings by Blender's RNA names (modifier.h): one table, read by the .tlend reader / writer and the tests.
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "liquid.h"
#include "voxel_fluid.h"
#include "modifier.h"
#include "modifier_types.h"

typedef enum ParamKind { PK_BOOL, PK_INT, PK_FLOAT, PK_VEC3, PK_BITS3, PK_ENUM, PK_BOOLENUM, PK_OBJ, PK_STR, PK_MAT4 } ParamKind;
typedef struct ParamDef {
    int type;
    const char* name;
    ParamKind kind;
    size_t off;
    const char* enums; // PK_ENUM / PK_BOOLENUM: names separated by ',' in value order
} ParamDef;

#define MO(f) offsetof(Modifier, f)
static const ParamDef PARAMS[] = {
    { MOD_PARTICLE_SYSTEM, "psys_uid", PK_INT, MO(psys.uid), NULL },
    { MOD_TISSUE, "muscle_factor", PK_FLOAT, MO(tissue.muscle), NULL },
    { MOD_TISSUE, "fat_factor", PK_FLOAT, MO(tissue.fat), NULL },
    { MOD_TISSUE, "slide_factor", PK_FLOAT, MO(tissue.slide), NULL },
    { MOD_TISSUE, "time_scale", PK_FLOAT, MO(tissue.time_scale), NULL },
    { MOD_TISSUE, "substeps", PK_INT, MO(tissue.substeps), NULL },
    { MOD_TISSUE, "show_regions", PK_BOOL, MO(tissue.show_regions), NULL },
    // MOD_BURN, MOD_WET_LAYER (surface_fx_settings.h)
    { MOD_BURN, "uid", PK_INT, MO(burn.uid), NULL },
    { MOD_BURN, "mode", PK_ENUM, MO(burn.mode), "CHAR,CONSUME" },
    { MOD_BURN, "sources", PK_ENUM, MO(burn.sources), "0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15" },
    { MOD_BURN, "emit_fire", PK_BOOL, MO(burn.emit_fire), NULL },
    { MOD_BURN, "layer", PK_BOOL, MO(burn.layer), NULL },
    { MOD_BURN, "remove_faces", PK_BOOL, MO(burn.remove_faces), NULL },
    { MOD_BURN, "ignite_object", PK_STR, MO(burn.ignite_object), NULL },
    { MOD_BURN, "ignite_group", PK_STR, MO(burn.ignite_group), NULL },
    { MOD_BURN, "fuel_group", PK_STR, MO(burn.fuel_group), NULL },
    { MOD_BURN, "ignite_radius", PK_FLOAT, MO(burn.ignite_radius), NULL },
    { MOD_BURN, "speed", PK_FLOAT, MO(burn.speed), NULL },
    { MOD_BURN, "upward", PK_FLOAT, MO(burn.upward), NULL },
    { MOD_BURN, "fuel", PK_FLOAT, MO(burn.fuel), NULL },
    { MOD_BURN, "ember_width", PK_FLOAT, MO(burn.ember_width), NULL },
    { MOD_BURN, "noise", PK_FLOAT, MO(burn.noise), NULL },
    { MOD_BURN, "noise_scale", PK_FLOAT, MO(burn.noise_scale), NULL },
    { MOD_BURN, "char_color", PK_VEC3, MO(burn.char_color), NULL },
    { MOD_BURN, "scorch_color", PK_VEC3, MO(burn.scorch_color), NULL },
    { MOD_BURN, "ember_temperature", PK_FLOAT, MO(burn.ember_temperature), NULL },
    { MOD_BURN, "ember_strength", PK_FLOAT, MO(burn.ember_strength), NULL },
    { MOD_BURN, "consume_delay", PK_FLOAT, MO(burn.consume_delay), NULL },
    { MOD_BURN, "curl", PK_FLOAT, MO(burn.curl), NULL },
    { MOD_BURN, "fire_amount", PK_FLOAT, MO(burn.fire_amount), NULL },
    { MOD_BURN, "catch_distance", PK_FLOAT, MO(burn.catch_distance), NULL },
    { MOD_BURN, "fire_threshold", PK_FLOAT, MO(burn.fire_threshold), NULL },
    { MOD_BURN, "wet_resist", PK_FLOAT, MO(burn.wet_resist), NULL },
    { MOD_BURN, "edge_noise", PK_FLOAT, MO(burn.edge_noise), NULL },
    { MOD_BURN, "frame_start", PK_INT, MO(burn.frame_start), NULL },
    { MOD_BURN, "frame_end", PK_INT, MO(burn.frame_end), NULL },
    { MOD_WET_LAYER, "uid", PK_INT, MO(wet.uid), NULL },
    { MOD_WET_LAYER, "material", PK_STR, MO(wet.material), NULL },
    { MOD_WET_LAYER, "attribute", PK_STR, MO(wet.attribute), NULL },
    { MOD_WET_LAYER, "strength", PK_FLOAT, MO(wet.strength), NULL },
    { MOD_WET_LAYER, "amount", PK_FLOAT, MO(wet.amount), NULL },
    { MOD_WET_LAYER, "dry_time", PK_FLOAT, MO(wet.dry_time), NULL },
    { MOD_WET_LAYER, "darken", PK_FLOAT, MO(wet.darken), NULL },
    { MOD_WET_LAYER, "roughness", PK_FLOAT, MO(wet.roughness), NULL },
    { MOD_WET_LAYER, "tint", PK_VEC3, MO(wet.tint), NULL },
    { MOD_WET_LAYER, "edge", PK_FLOAT, MO(wet.edge), NULL },
    { MOD_WET_LAYER, "noise", PK_FLOAT, MO(wet.noise), NULL },
    { MOD_WET_LAYER, "noise_scale", PK_FLOAT, MO(wet.noise_scale), NULL },
    { MOD_GRASS, "uid", PK_INT, MO(grass.uid), NULL },
    { MOD_GRASS, "seed", PK_INT, MO(grass.seed), NULL },
    { MOD_GRASS, "density", PK_FLOAT, MO(grass.density), NULL },
    { MOD_GRASS, "height", PK_FLOAT, MO(grass.height), NULL },
    { MOD_GRASS, "height_random", PK_FLOAT, MO(grass.height_random), NULL },
    { MOD_GRASS, "width", PK_FLOAT, MO(grass.width), NULL },
    { MOD_GRASS, "tip_width", PK_FLOAT, MO(grass.tip_width), NULL },
    { MOD_GRASS, "bend", PK_FLOAT, MO(grass.bend), NULL },
    { MOD_GRASS, "bend_random", PK_FLOAT, MO(grass.bend_random), NULL },
    { MOD_GRASS, "color_root", PK_VEC3, MO(grass.color_root), NULL },
    { MOD_GRASS, "color_tip", PK_VEC3, MO(grass.color_tip), NULL },
    { MOD_GRASS, "color_random", PK_FLOAT, MO(grass.color_random), NULL },
    { MOD_GRASS, "dry", PK_FLOAT, MO(grass.dry), NULL },
    { MOD_GRASS, "dry_color", PK_VEC3, MO(grass.dry_color), NULL },
    { MOD_GRASS, "patch_scale", PK_FLOAT, MO(grass.patch_scale), NULL },
    { MOD_GRASS, "clumping", PK_FLOAT, MO(grass.clumping), NULL },
    { MOD_GRASS, "vertex_group", PK_STR, MO(grass.vgroup), NULL },
    { MOD_GRASS, "image", PK_STR, MO(grass.image), NULL },
    { MOD_GRASS, "invert_mask", PK_BOOL, MO(grass.invert_mask), NULL },
    { MOD_GRASS, "wind_speed", PK_FLOAT, MO(grass.wind_speed), NULL },
    { MOD_GRASS, "wind_direction", PK_FLOAT, MO(grass.wind_direction), NULL },
    { MOD_GRASS, "wind_response", PK_FLOAT, MO(grass.wind_response), NULL },
    { MOD_GRASS, "gust", PK_FLOAT, MO(grass.gust), NULL },
    { MOD_GRASS, "gust_scale", PK_FLOAT, MO(grass.gust_scale), NULL },
    { MOD_GRASS, "sway", PK_FLOAT, MO(grass.sway), NULL },
    { MOD_GRASS, "interact", PK_ENUM, MO(grass.interact), "ALL,COLLIDERS,NONE" },
    { MOD_GRASS, "recover", PK_FLOAT, MO(grass.recover), NULL },
    { MOD_GRASS, "push_margin", PK_FLOAT, MO(grass.push_margin), NULL },
    { MOD_GRASS, "lod_distance", PK_FLOAT, MO(grass.lod_distance), NULL },
    { MOD_GRASS, "lod_falloff", PK_FLOAT, MO(grass.lod_falloff), NULL },
    { MOD_GRASS, "max_distance", PK_FLOAT, MO(grass.max_distance), NULL },
    { MOD_GRASS, "segments", PK_INT, MO(grass.segments), NULL },
    { MOD_GRASS, "max_blades", PK_FLOAT, MO(grass.max_blades), NULL },
    { MOD_GRASS, "render_budget", PK_FLOAT, MO(grass.render_budget), NULL },
    { MOD_GRASS, "render_lod", PK_FLOAT, MO(grass.render_lod), NULL },
    { MOD_GRASS, "roughness", PK_FLOAT, MO(grass.roughness), NULL },
    { MOD_GRASS, "translucency", PK_FLOAT, MO(grass.translucency), NULL },
    { MOD_GRASS, "material", PK_STR, MO(grass.material), NULL },
    { MOD_GRASS, "shadows", PK_BOOL, MO(grass.shadows), NULL },
    { MOD_GRASS, "show_viewport", PK_BOOL, MO(grass.show_viewport), NULL },
    { MOD_GRANULAR_TERRAIN, "uid", PK_INT, MO(granular.uid), NULL },
    { MOD_GRANULAR_TERRAIN, "material", PK_ENUM, MO(granular.material), "SAND,SAND_WET,EARTH,MUD,SNOW,GRAVEL" },
    { MOD_GRANULAR_TERRAIN, "mode", PK_ENUM, MO(granular.mode), "PARTICLES,TRAILS" },
    { MOD_GRANULAR_TERRAIN, "show_grains", PK_ENUM, MO(granular.show), "LOOSE,ALL,NONE" },
    { MOD_GRANULAR_TERRAIN, "device", PK_ENUM, MO(granular.device), "AUTO,CPU" },
    { MOD_GRANULAR_TERRAIN, "cell_size", PK_FLOAT, MO(granular.cell), NULL },
    { MOD_GRANULAR_TERRAIN, "friction_angle", PK_FLOAT, MO(granular.friction), NULL },
    { MOD_GRANULAR_TERRAIN, "cohesion", PK_FLOAT, MO(granular.cohesion), NULL },
    { MOD_GRANULAR_TERRAIN, "wetness", PK_FLOAT, MO(granular.wetness), NULL },
    { MOD_GRANULAR_TERRAIN, "stiffness", PK_FLOAT, MO(granular.stiffness), NULL },
    { MOD_GRANULAR_TERRAIN, "density", PK_FLOAT, MO(granular.density), NULL },
    { MOD_GRANULAR_TERRAIN, "active_depth", PK_FLOAT, MO(granular.depth), NULL },
    { MOD_GRANULAR_TERRAIN, "max_depth", PK_FLOAT, MO(granular.max_depth), NULL },
    { MOD_GRANULAR_TERRAIN, "elasticity", PK_FLOAT, MO(granular.elasticity), NULL },
    { MOD_GRANULAR_TERRAIN, "compaction", PK_FLOAT, MO(granular.compaction), NULL },
    { MOD_GRANULAR_TERRAIN, "settle_speed", PK_FLOAT, MO(granular.settle_speed), NULL },
    { MOD_GRANULAR_TERRAIN, "margin", PK_FLOAT, MO(granular.margin), NULL },
    { MOD_GRANULAR_TERRAIN, "grain_scale", PK_FLOAT, MO(granular.grain_scale), NULL },
    { MOD_GRANULAR_TERRAIN, "damping", PK_FLOAT, MO(granular.damping), NULL },
    { MOD_GRANULAR_TERRAIN, "frame_start", PK_INT, MO(granular.frame_start), NULL },
    { MOD_GRANULAR_TERRAIN, "frame_end", PK_INT, MO(granular.frame_end), NULL },
    { MOD_GRANULAR_TERRAIN, "cache_mb", PK_FLOAT, MO(granular.cache_mb), NULL },
    { MOD_GRANULAR_TERRAIN, "quality", PK_FLOAT, MO(granular.quality), NULL },
    { MOD_GRANULAR_TERRAIN, "color", PK_VEC3, MO(granular.color), NULL },
    { MOD_GRANULAR_TERRAIN, "trail_range", PK_FLOAT, MO(granular.trail_range), NULL },
    { MOD_GRANULAR_TERRAIN, "adhesion", PK_FLOAT, MO(granular.adhesion), NULL },
    { MOD_GRANULAR_TERRAIN, "splash", PK_FLOAT, MO(granular.splash), NULL },
    { MOD_GRANULAR_TERRAIN, "splash_speed", PK_FLOAT, MO(granular.splash_speed), NULL },
    { MOD_GRANULAR_TERRAIN, "spike_limit", PK_FLOAT, MO(granular.spike_limit), NULL },
    { MOD_MIRROR, "use_axis", PK_BITS3, MO(mirror.axis), NULL },
    { MOD_MIRROR, "use_bisect_axis", PK_BITS3, MO(mirror.bisect), NULL },
    { MOD_MIRROR, "use_bisect_flip_axis", PK_BITS3, MO(mirror.flip), NULL },
    { MOD_MIRROR, "use_clip", PK_BOOL, MO(mirror.clip), NULL },
    { MOD_MIRROR, "use_mirror_merge", PK_BOOL, MO(mirror.merge), NULL },
    { MOD_MIRROR, "use_mirror_vertex_groups", PK_BOOL, MO(mirror.vgroups), NULL },
    { MOD_MIRROR, "use_mirror_u", PK_BOOL, MO(mirror.mirror_u), NULL },
    { MOD_MIRROR, "use_mirror_v", PK_BOOL, MO(mirror.mirror_v), NULL },
    { MOD_MIRROR, "merge_threshold", PK_FLOAT, MO(mirror.merge_dist), NULL },
    { MOD_MIRROR, "bisect_threshold", PK_FLOAT, MO(mirror.bisect_dist), NULL },
    { MOD_MIRROR, "mirror_offset_u", PK_FLOAT, MO(mirror.mirror_offset_u), NULL },
    { MOD_MIRROR, "mirror_offset_v", PK_FLOAT, MO(mirror.mirror_offset_v), NULL },
    { MOD_MIRROR, "offset_u", PK_FLOAT, MO(mirror.offset_u), NULL },
    { MOD_MIRROR, "offset_v", PK_FLOAT, MO(mirror.offset_v), NULL },
    { MOD_MIRROR, "mirror_object", PK_OBJ, MO(mirror.object), NULL },
    { MOD_BEVEL, "width", PK_FLOAT, MO(bevel.width), NULL },
    { MOD_BEVEL, "width_pct", PK_FLOAT, MO(bevel.width), NULL },
    { MOD_BEVEL, "segments", PK_INT, MO(bevel.segments), NULL },
    { MOD_BEVEL, "limit_method", PK_ENUM, MO(bevel.limit), "NONE,ANGLE,WEIGHT" },
    { MOD_BEVEL, "offset_type", PK_ENUM, MO(bevel.offset_type), "OFFSET,WIDTH,DEPTH,PERCENT,ABSOLUTE" },
    { MOD_BEVEL, "angle_limit", PK_FLOAT, MO(bevel.angle), NULL },
    { MOD_BEVEL, "profile", PK_FLOAT, MO(bevel.profile), NULL },
    { MOD_BEVEL, "use_clamp_overlap", PK_BOOL, MO(bevel.clamp), NULL },
    { MOD_BEVEL, "harden_normals", PK_BOOL, MO(bevel.harden), NULL },
    { MOD_BEVEL, "loop_slide", PK_BOOL, MO(bevel.loop_slide), NULL },
    { MOD_BEVEL, "mark_seam", PK_BOOL, MO(bevel.mark_seam), NULL },
    { MOD_BEVEL, "mark_sharp", PK_BOOL, MO(bevel.mark_sharp), NULL },
    { MOD_BEVEL, "material", PK_INT, MO(bevel.material), NULL },
    { MOD_BEVEL, "quad_chamfer", PK_BOOL, MO(bevel.quad), NULL }, // MR-D (Tlender's own names)
    { MOD_BEVEL, "chamfer_flat", PK_FLOAT, MO(bevel.flat), NULL },
    { MOD_BOOLEAN, "operation", PK_ENUM, MO(boolean.op), "INTERSECT,UNION,DIFFERENCE" },
    { MOD_BOOLEAN, "solver", PK_ENUM, MO(boolean.solver), "FLOAT,EXACT" },
    { MOD_BOOLEAN, "use_self", PK_BOOL, MO(boolean.self_intersection), NULL },
    { MOD_BOOLEAN, "use_hole_tolerant", PK_BOOL, MO(boolean.hole_tolerant), NULL },
    { MOD_BOOLEAN, "double_threshold", PK_FLOAT, MO(boolean.double_threshold), NULL },
    { MOD_BOOLEAN, "object", PK_OBJ, MO(boolean.object), NULL },
    { MOD_BOOLEAN, "smart_bevel_width", PK_FLOAT, MO(boolean.bevel_width), NULL }, // I27 (Tlender's own names)
    { MOD_BOOLEAN, "smart_bevel_segments", PK_INT, MO(boolean.bevel_segments), NULL },
    { MOD_BOOLEAN, "smart_bevel_profile", PK_FLOAT, MO(boolean.bevel_profile), NULL },
    { MOD_BOOLEAN, "smart_bevel_harden", PK_BOOL, MO(boolean.bevel_harden), NULL },
    { MOD_SOLIDIFY, "thickness", PK_FLOAT, MO(solidify.thickness), NULL },
    { MOD_SOLIDIFY, "offset", PK_FLOAT, MO(solidify.offset), NULL },
    { MOD_SOLIDIFY, "use_even_offset", PK_BOOL, MO(solidify.even), NULL },
    { MOD_SOLIDIFY, "use_quality_normals", PK_BOOL, MO(solidify.quality_normals), NULL },
    { MOD_SOLIDIFY, "use_rim", PK_BOOL, MO(solidify.rim), NULL },
    { MOD_SOLIDIFY, "use_rim_only", PK_BOOL, MO(solidify.rim_only), NULL },
    { MOD_SOLIDIFY, "use_flip_normals", PK_BOOL, MO(solidify.flip), NULL },
    { MOD_SOLIDIFY, "material_offset", PK_INT, MO(solidify.material_offset), NULL },
    { MOD_SOLIDIFY, "material_offset_rim", PK_INT, MO(solidify.material_offset_rim), NULL },
    { MOD_ARRAY, "fit_type", PK_ENUM, MO(array.fit), "FIXED_COUNT,FIT_LENGTH,FIT_CURVE" },
    { MOD_ARRAY, "curve", PK_OBJ, MO(array.curve), NULL },
    { MOD_ARRAY, "count", PK_INT, MO(array.count), NULL },
    { MOD_ARRAY, "fit_length", PK_FLOAT, MO(array.length), NULL },
    { MOD_ARRAY, "use_relative_offset", PK_BOOL, MO(array.use_relative), NULL },
    { MOD_ARRAY, "use_constant_offset", PK_BOOL, MO(array.use_constant), NULL },
    { MOD_ARRAY, "use_object_offset", PK_BOOL, MO(array.use_object), NULL },
    { MOD_ARRAY, "relative_offset_displace", PK_VEC3, MO(array.relative), NULL },
    { MOD_ARRAY, "constant_offset_displace", PK_VEC3, MO(array.constant), NULL },
    { MOD_ARRAY, "use_merge_vertices", PK_BOOL, MO(array.merge), NULL },
    { MOD_ARRAY, "use_merge_vertices_cap", PK_BOOL, MO(array.merge_first_last), NULL },
    { MOD_ARRAY, "merge_threshold", PK_FLOAT, MO(array.merge_dist), NULL },
    { MOD_ARRAY, "offset_object", PK_OBJ, MO(array.offset_object), NULL },
    { MOD_ARRAY, "start_cap", PK_OBJ, MO(array.start_cap), NULL },
    { MOD_ARRAY, "end_cap", PK_OBJ, MO(array.end_cap), NULL },
    { MOD_ARRAY, "offset_u", PK_FLOAT, MO(array.offset_u), NULL },
    { MOD_ARRAY, "offset_v", PK_FLOAT, MO(array.offset_v), NULL },
    { MOD_SUBSURF, "levels", PK_INT, MO(subsurf.levels), NULL },
    { MOD_SUBSURF, "render_levels", PK_INT, MO(subsurf.render_levels), NULL },
    { MOD_SUBSURF, "quality", PK_INT, MO(subsurf.quality), NULL },
    { MOD_SUBSURF, "uv_smooth", PK_ENUM, MO(subsurf.uv_smooth), "NONE,PRESERVE_CORNERS,PRESERVE_BOUNDARIES,SMOOTH_ALL" },
    { MOD_SUBSURF, "boundary_smooth", PK_ENUM, MO(subsurf.boundary), "ALL,PRESERVE_CORNERS" },
    { MOD_SUBSURF, "use_creases", PK_BOOL, MO(subsurf.creases), NULL },
    { MOD_SUBSURF, "use_limit_surface", PK_BOOL, MO(subsurf.limit_surface), NULL },
    { MOD_SUBSURF, "subdivision_type", PK_BOOLENUM, MO(subsurf.simple), "CATMULL_CLARK,SIMPLE" },
    { MOD_WELD, "mode", PK_ENUM, MO(weld.mode), "ALL,CONNECTED" },
    { MOD_WELD, "merge_threshold", PK_FLOAT, MO(weld.distance), NULL },
    { MOD_WELD, "loose_edges", PK_BOOL, MO(weld.loose_edges), NULL },
    { MOD_EDGE_SPLIT, "split_angle", PK_FLOAT, MO(esplit.angle), NULL },
    { MOD_EDGE_SPLIT, "use_edge_angle", PK_BOOL, MO(esplit.use_angle), NULL },
    { MOD_EDGE_SPLIT, "use_edge_sharp", PK_BOOL, MO(esplit.use_sharp), NULL },
    { MOD_TRIANGULATE, "quad_method", PK_ENUM, MO(tri.quad_method), "BEAUTY,FIXED,FIXED_ALTERNATE,SHORTEST_DIAGONAL,LONGEST_DIAGONAL" },
    { MOD_TRIANGULATE, "ngon_method", PK_ENUM, MO(tri.ngon_method), "BEAUTY,CLIP" },
    { MOD_TRIANGULATE, "min_vertices", PK_INT, MO(tri.min_vertices), NULL },
    { MOD_SCREW, "axis", PK_ENUM, MO(screw.axis), "X,Y,Z" },
    { MOD_SCREW, "angle", PK_FLOAT, MO(screw.angle), NULL },
    { MOD_SCREW, "steps", PK_INT, MO(screw.steps), NULL },
    { MOD_SCREW, "render_steps", PK_INT, MO(screw.render_steps), NULL },
    { MOD_SCREW, "screw_offset", PK_FLOAT, MO(screw.screw_offset), NULL },
    { MOD_SCREW, "iterations", PK_INT, MO(screw.iterations), NULL },
    { MOD_SCREW, "use_merge_vertices", PK_BOOL, MO(screw.merge), NULL },
    { MOD_SCREW, "use_normal_calculate", PK_BOOL, MO(screw.calc_normals), NULL },
    { MOD_SCREW, "use_normal_flip", PK_BOOL, MO(screw.flip), NULL },
    { MOD_SCREW, "use_smooth_shade", PK_BOOL, MO(screw.smooth), NULL },
    { MOD_SCREW, "use_object_screw_offset", PK_BOOL, MO(screw.object_offset), NULL },
    { MOD_SCREW, "merge_threshold", PK_FLOAT, MO(screw.merge_dist), NULL },
    { MOD_SCREW, "object", PK_OBJ, MO(screw.object), NULL },
    { MOD_DISPLACE, "direction", PK_ENUM, MO(displace.direction), "X,Y,Z,NORMAL" },
    { MOD_DISPLACE, "space", PK_BOOLENUM, MO(displace.global), "LOCAL,GLOBAL" },
    { MOD_DISPLACE, "strength", PK_FLOAT, MO(displace.strength), NULL },
    { MOD_DISPLACE, "mid_level", PK_FLOAT, MO(displace.mid_level), NULL },
    { MOD_DISPLACE, "vertex_group", PK_STR, MO(displace.vgroup), NULL },
    { MOD_DISPLACE, "invert_vertex_group", PK_BOOL, MO(displace.invert_vgroup), NULL },
    { MOD_MASK, "mode", PK_ENUM, MO(mask.mode), "VERTEX_GROUP,ARMATURE" },
    { MOD_MASK, "vertex_group", PK_STR, MO(mask.vgroup), NULL },
    { MOD_MASK, "armature", PK_OBJ, MO(mask.armature), NULL },
    { MOD_MASK, "threshold", PK_FLOAT, MO(mask.threshold), NULL },
    { MOD_MASK, "invert_vertex_group", PK_BOOL, MO(mask.invert), NULL },
    { MOD_SURFACE_DEFORM, "target", PK_OBJ, MO(sdef.target), NULL },
    { MOD_SURFACE_DEFORM, "falloff", PK_FLOAT, MO(sdef.falloff), NULL },
    { MOD_SURFACE_DEFORM, "strength", PK_FLOAT, MO(sdef.strength), NULL },
    { MOD_SURFACE_DEFORM, "vertex_group", PK_STR, MO(sdef.vgroup), NULL },
    { MOD_SURFACE_DEFORM, "invert_vertex_group", PK_BOOL, MO(sdef.invert_vgroup), NULL },
    { MOD_SURFACE_DEFORM, "is_bound", PK_BOOL, MO(sdef.bound), NULL },
    { MOD_MESH_DEFORM, "object", PK_OBJ, MO(mdef.object), NULL },
    { MOD_MESH_DEFORM, "precision", PK_INT, MO(mdef.precision), NULL },
    { MOD_MESH_DEFORM, "vertex_group", PK_STR, MO(mdef.vgroup), NULL },
    { MOD_MESH_DEFORM, "invert_vertex_group", PK_BOOL, MO(mdef.invert_vgroup), NULL },
    { MOD_MESH_DEFORM, "use_dynamic_bind", PK_BOOL, MO(mdef.dynamic), NULL },
    { MOD_MESH_DEFORM, "is_bound", PK_BOOL, MO(mdef.bound), NULL },
    // M7b: Decimate, Remesh, Shrinkwrap, Lattice
    { MOD_DECIMATE, "decimate_type", PK_ENUM, MO(decimate.mode), "COLLAPSE,UNSUBDIV,DISSOLVE" },
    { MOD_DECIMATE, "ratio", PK_FLOAT, MO(decimate.ratio), NULL },
    { MOD_DECIMATE, "iterations", PK_INT, MO(decimate.iterations), NULL },
    { MOD_DECIMATE, "angle_limit", PK_FLOAT, MO(decimate.angle_limit), NULL },
    { MOD_DECIMATE, "use_collapse_triangulate", PK_BOOL, MO(decimate.triangulate), NULL },
    { MOD_DECIMATE, "use_dissolve_boundaries", PK_BOOL, MO(decimate.dissolve_boundaries), NULL },
    { MOD_REMESH, "mode", PK_ENUM, MO(remesh.mode), "BLOCKS,SMOOTH,SHARP,VOXEL" },
    { MOD_REMESH, "octree_depth", PK_INT, MO(remesh.octree_depth), NULL },
    { MOD_REMESH, "scale", PK_FLOAT, MO(remesh.scale), NULL },
    { MOD_REMESH, "voxel_size", PK_FLOAT, MO(remesh.voxel_size), NULL },
    { MOD_REMESH, "threshold", PK_FLOAT, MO(remesh.threshold), NULL },
    { MOD_REMESH, "use_remove_disconnected", PK_BOOL, MO(remesh.remove_disconnected), NULL },
    { MOD_REMESH, "use_smooth_shade", PK_BOOL, MO(remesh.smooth_shade), NULL },
    { MOD_SHRINKWRAP, "target", PK_OBJ, MO(shrinkwrap.target), NULL },
    { MOD_SHRINKWRAP, "wrap_method", PK_ENUM, MO(shrinkwrap.method), "NEAREST_SURFACEPOINT,PROJECT,NEAREST_VERTEX" },
    { MOD_SHRINKWRAP, "wrap_mode", PK_ENUM, MO(shrinkwrap.mode), "ON_SURFACE,INSIDE,OUTSIDE,OUTSIDE_SURFACE,ABOVE_SURFACE" },
    { MOD_SHRINKWRAP, "cull_face", PK_ENUM, MO(shrinkwrap.cull), "OFF,FRONT,BACK" },
    { MOD_SHRINKWRAP, "use_project_axis", PK_BITS3, MO(shrinkwrap.project_axis), NULL },
    { MOD_SHRINKWRAP, "use_positive_direction", PK_BOOL, MO(shrinkwrap.positive), NULL },
    { MOD_SHRINKWRAP, "use_negative_direction", PK_BOOL, MO(shrinkwrap.negative), NULL },
    { MOD_SHRINKWRAP, "offset", PK_FLOAT, MO(shrinkwrap.offset), NULL },
    { MOD_SHRINKWRAP, "project_limit", PK_FLOAT, MO(shrinkwrap.project_limit), NULL },
    { MOD_SHRINKWRAP, "vertex_group", PK_STR, MO(shrinkwrap.vgroup), NULL },
    { MOD_SHRINKWRAP, "invert_vertex_group", PK_BOOL, MO(shrinkwrap.invert_vgroup), NULL },
    { MOD_LATTICE, "object", PK_OBJ, MO(lattice.object), NULL },
    { MOD_LATTICE, "strength", PK_FLOAT, MO(lattice.strength), NULL },
    { MOD_LATTICE, "vertex_group", PK_STR, MO(lattice.vgroup), NULL },
    { MOD_LATTICE, "invert_vertex_group", PK_BOOL, MO(lattice.invert_vgroup), NULL },
    // I21: the studio deformers (names of our own)
    { MOD_NONLINEAR, "mode", PK_ENUM, MO(nonlinear.mode), "BEND,TWIST,FLARE,SQUASH,SINE,WAVE" },
    { MOD_NONLINEAR, "deform_axis", PK_ENUM, MO(nonlinear.axis), "X,Y,Z" },
    { MOD_NONLINEAR, "origin", PK_OBJ, MO(nonlinear.object), NULL },
    { MOD_NONLINEAR, "low_bound", PK_FLOAT, MO(nonlinear.low), NULL },
    { MOD_NONLINEAR, "high_bound", PK_FLOAT, MO(nonlinear.high), NULL },
    { MOD_NONLINEAR, "envelope", PK_FLOAT, MO(nonlinear.envelope), NULL },
    { MOD_NONLINEAR, "curvature", PK_FLOAT, MO(nonlinear.curvature), NULL },
    { MOD_NONLINEAR, "start_angle", PK_FLOAT, MO(nonlinear.start_angle), NULL },
    { MOD_NONLINEAR, "end_angle", PK_FLOAT, MO(nonlinear.end_angle), NULL },
    { MOD_NONLINEAR, "start_flare_b", PK_FLOAT, MO(nonlinear.start_flare_b), NULL },
    { MOD_NONLINEAR, "start_flare_c", PK_FLOAT, MO(nonlinear.start_flare_c), NULL },
    { MOD_NONLINEAR, "end_flare_b", PK_FLOAT, MO(nonlinear.end_flare_b), NULL },
    { MOD_NONLINEAR, "end_flare_c", PK_FLOAT, MO(nonlinear.end_flare_c), NULL },
    { MOD_NONLINEAR, "curve", PK_FLOAT, MO(nonlinear.curve), NULL },
    { MOD_NONLINEAR, "factor", PK_FLOAT, MO(nonlinear.factor), NULL },
    { MOD_NONLINEAR, "expand", PK_FLOAT, MO(nonlinear.expand), NULL },
    { MOD_NONLINEAR, "max_expand_position", PK_FLOAT, MO(nonlinear.max_expand_pos), NULL },
    { MOD_NONLINEAR, "amplitude", PK_FLOAT, MO(nonlinear.amplitude), NULL },
    { MOD_NONLINEAR, "wavelength", PK_FLOAT, MO(nonlinear.wavelength), NULL },
    { MOD_NONLINEAR, "offset", PK_FLOAT, MO(nonlinear.offset), NULL },
    { MOD_NONLINEAR, "dropoff", PK_FLOAT, MO(nonlinear.dropoff), NULL },
    { MOD_NONLINEAR, "vertex_group", PK_STR, MO(nonlinear.vgroup), NULL },
    { MOD_NONLINEAR, "invert_vertex_group", PK_BOOL, MO(nonlinear.invert_vgroup), NULL },
    { MOD_CLUSTER, "handle", PK_OBJ, MO(cluster.object), NULL },
    { MOD_CLUSTER, "envelope", PK_FLOAT, MO(cluster.envelope), NULL },
    { MOD_CLUSTER, "is_bound", PK_BOOL, MO(cluster.bound), NULL },
    { MOD_CLUSTER, "bind_matrix", PK_MAT4, MO(cluster.bind), NULL },
    { MOD_CLUSTER, "vertex_group", PK_STR, MO(cluster.vgroup), NULL },
    { MOD_CLUSTER, "invert_vertex_group", PK_BOOL, MO(cluster.invert_vgroup), NULL },
    { MOD_SOFT_MOD, "handle", PK_OBJ, MO(softmod.object), NULL },
    { MOD_SOFT_MOD, "envelope", PK_FLOAT, MO(softmod.envelope), NULL },
    { MOD_SOFT_MOD, "is_bound", PK_BOOL, MO(softmod.bound), NULL },
    { MOD_SOFT_MOD, "bind_matrix", PK_MAT4, MO(softmod.bind), NULL },
    { MOD_SOFT_MOD, "falloff_center", PK_VEC3, MO(softmod.center), NULL },
    { MOD_SOFT_MOD, "falloff_radius", PK_FLOAT, MO(softmod.radius), NULL },
    { MOD_SOFT_MOD, "falloff_type", PK_ENUM, MO(softmod.falloff), "SMOOTH,LINEAR,SPHERE,ROOT,SHARP,CONSTANT" },
    { MOD_SOFT_MOD, "vertex_group", PK_STR, MO(softmod.vgroup), NULL },
    { MOD_SOFT_MOD, "invert_vertex_group", PK_BOOL, MO(softmod.invert_vgroup), NULL },
    { MOD_DELTA_MUSH, "smoothing_iterations", PK_INT, MO(deltamush.iterations), NULL },
    { MOD_DELTA_MUSH, "smoothing_step", PK_FLOAT, MO(deltamush.smooth), NULL },
    { MOD_DELTA_MUSH, "displacement", PK_FLOAT, MO(deltamush.displacement), NULL },
    { MOD_DELTA_MUSH, "envelope", PK_FLOAT, MO(deltamush.envelope), NULL },
    { MOD_DELTA_MUSH, "pin_border_vertices", PK_BOOL, MO(deltamush.pin_border), NULL },
    { MOD_DELTA_MUSH, "vertex_group", PK_STR, MO(deltamush.vgroup), NULL },
    { MOD_DELTA_MUSH, "invert_vertex_group", PK_BOOL, MO(deltamush.invert_vgroup), NULL },
    { MOD_TENSION, "strength", PK_FLOAT, MO(tension.strength), NULL }, // I44
    { MOD_TENSION, "smooth", PK_INT, MO(tension.smooth), NULL },
    { MOD_TENSION, "vertex_group", PK_STR, MO(tension.vgroup), NULL },
    { MOD_TENSION, "invert_vertex_group", PK_BOOL, MO(tension.invert_vgroup), NULL },
    { MOD_SPLINE_WRAP, "curve", PK_OBJ, MO(splinewrap.object), NULL },
    { MOD_SPLINE_WRAP, "axis", PK_ENUM, MO(splinewrap.axis), "X,Y,Z" },
    { MOD_SPLINE_WRAP, "keep_length", PK_BOOL, MO(splinewrap.keep_length), NULL },
    { MOD_SPLINE_WRAP, "offset", PK_FLOAT, MO(splinewrap.offset), NULL },
    { MOD_SPLINE_WRAP, "from", PK_FLOAT, MO(splinewrap.from), NULL },
    { MOD_SPLINE_WRAP, "to", PK_FLOAT, MO(splinewrap.to), NULL },
    { MOD_SPLINE_WRAP, "envelope", PK_FLOAT, MO(splinewrap.envelope), NULL },
    { MOD_SPLINE_WRAP, "vertex_group", PK_STR, MO(splinewrap.vgroup), NULL },
    { MOD_SPLINE_WRAP, "invert_vertex_group", PK_BOOL, MO(splinewrap.invert_vgroup), NULL },
    { MOD_GEOMETRY_NODES, "node_group", PK_STR, MO(nodes.group), NULL },
    { MOD_GEOMETRY_NODES, "bake_id", PK_INT, MO(nodes.bake), NULL },
    { MOD_WIRE, "wire", PK_OBJ, MO(wire.object), NULL },
    { MOD_WIRE, "base_wire", PK_OBJ, MO(wire.base), NULL },
    { MOD_WIRE, "dropoff_distance", PK_FLOAT, MO(wire.dropoff), NULL },
    { MOD_WIRE, "envelope", PK_FLOAT, MO(wire.envelope), NULL },
    { MOD_WIRE, "scale", PK_FLOAT, MO(wire.scale), NULL },
    { MOD_WIRE, "rotation", PK_FLOAT, MO(wire.rotation), NULL },
    { MOD_WIRE, "falloff_type", PK_ENUM, MO(wire.falloff), "SMOOTH,LINEAR,SPHERE,ROOT,SHARP,CONSTANT" },
    { MOD_WIRE, "vertex_group", PK_STR, MO(wire.vgroup), NULL },
    { MOD_WIRE, "invert_vertex_group", PK_BOOL, MO(wire.invert_vgroup), NULL },
    { MOD_PROXIMITY_WRAP, "driver", PK_OBJ, MO(proxwrap.target), NULL },
    { MOD_PROXIMITY_WRAP, "wrap_mode", PK_ENUM, MO(proxwrap.mode), "OFFSET,SNAP,RIGID" },
    { MOD_PROXIMITY_WRAP, "falloff_distance", PK_FLOAT, MO(proxwrap.falloff), NULL },
    { MOD_PROXIMITY_WRAP, "falloff_type", PK_ENUM, MO(proxwrap.falloff_curve), "SMOOTH,LINEAR,SPHERE,ROOT,SHARP,CONSTANT" },
    { MOD_PROXIMITY_WRAP, "smooth_iterations", PK_INT, MO(proxwrap.smooth), NULL },
    { MOD_PROXIMITY_WRAP, "envelope", PK_FLOAT, MO(proxwrap.envelope), NULL },
    { MOD_PROXIMITY_WRAP, "is_bound", PK_BOOL, MO(proxwrap.bound), NULL },
    { MOD_PROXIMITY_WRAP, "bind_matrix", PK_MAT4, MO(proxwrap.bind), NULL },
    { MOD_PROXIMITY_WRAP, "vertex_group", PK_STR, MO(proxwrap.vgroup), NULL },
    { MOD_PROXIMITY_WRAP, "invert_vertex_group", PK_BOOL, MO(proxwrap.invert_vgroup), NULL },
};
#undef MO

static int enum_index(const char* list, const char* v) {
    int i = 0;
    size_t n = strlen(v);
    for (const char* p = list; *p;) {
        const char* e = strchr(p, ',');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == n && strncmp(p, v, n) == 0) return i;
        if (!e) break;
        p = e + 1;
        i++;
    }
    return -1;
}

static void enum_name(const char* list, int idx, char* out, size_t cap) {
    const char* p = list;
    for (int i = 0; i < idx && p; i++) {
        p = strchr(p, ',');
        if (p) p++;
    }
    if (!p) p = "";
    const char* e = strchr(p, ',');
    size_t len = e ? (size_t)(e - p) : strlen(p);
    snprintf(out, cap, "%.*s", (int)len, p);
}

bool modifier_set_param(Modifier* md, const char* name, const char* value) {
    if (md->type == MOD_LIQUID) return liquid_set_param(&md->liquid, name, value);
    if (md->type == MOD_VOXEL_FLUID) return vox_set_param(&md->voxel, name, value);
    if (md->type == MOD_CLOTH) return cloth_settings_set_param(&md->cloth, name, value); // cloth_settings.c
    if (md->type == MOD_SOFTBODY) return softbody_settings_set_param(&md->softbody, name, value);
    if (md->type == MOD_ROPE) return rope_settings_set_param(&md->rope, name, value);
    for (size_t i = 0; i < sizeof PARAMS / sizeof PARAMS[0]; i++) {
        const ParamDef* d = &PARAMS[i];
        if (d->type != md->type || strcmp(d->name, name) != 0) continue;
        char* p = (char*)md + d->off;
        switch (d->kind) {
        case PK_BOOL: *(bool*)p = atoi(value) != 0; return true;
        case PK_INT:
        case PK_OBJ: *(int*)p = atoi(value); return true;
        case PK_FLOAT:
            *(float*)p = (float)atof(value);
            if (md->type == MOD_BEVEL && strcmp(name, "width_pct") == 0) md->bevel.offset_type = BEVEL_PERCENT;
            return true;
        case PK_VEC3: {
            vec3 v = { 0, 0, 0 };
            if (sscanf(value, "%f,%f,%f", &v.x, &v.y, &v.z) != 3) return false;
            *(vec3*)p = v;
            return true;
        }
        case PK_BITS3: {
            int a = 0, b = 0, c = 0;
            if (sscanf(value, "%d,%d,%d", &a, &b, &c) != 3) return false;
            *(uint8_t*)p = (uint8_t)((a ? 1 : 0) | (b ? 2 : 0) | (c ? 4 : 0));
            return true;
        }
        case PK_ENUM:
        case PK_BOOLENUM: {
            int k = enum_index(d->enums, value);
            if (k < 0 && strcmp(value, "FAST") == 0) k = 0; // Blender 4.0's name of the Float solver
            if (k < 0) k = atoi(value); // a number also works
            if (d->kind == PK_BOOLENUM) *(bool*)p = k != 0;
            else *(uint8_t*)p = (uint8_t)k;
            return true;
        }
        case PK_STR: snprintf(p, TL_MOD_NAME_LEN, "%s", value); return true;
        case PK_MAT4: { // 16 numbers, in the matrix's own order
            mat4 m;
            const char* c = value;
            for (int k = 0; k < 16; k++) {
                char* end = NULL;
                m.m[k] = strtof(c, &end);
                if (end == c) return false;
                c = *end == ',' ? end + 1 : end;
            }
            *(mat4*)p = m;
            return true;
        }
        }
    }
    return false;
}

bool modifier_set_params(Modifier* md, const char* list) {
    bool ok = true;
    char buf[4096];
    snprintf(buf, sizeof buf, "%s", list ? list : "");
    for (char* tok = buf; tok && *tok;) {
        char* end = strchr(tok, ';');
        if (end) *end = '\0';
        char* eq = strchr(tok, '=');
        if (eq) {
            *eq = '\0';
            if (!modifier_set_param(md, tok, eq + 1)) ok = false;
        }
        tok = end ? end + 1 : NULL;
    }
    return ok;
}

int modifier_params(const Modifier* md, char* out, int cap) {
    if (md->type == MOD_LIQUID) return liquid_params(&md->liquid, out, cap);
    if (md->type == MOD_VOXEL_FLUID) return vox_params(&md->voxel, out, cap);
    if (md->type == MOD_CLOTH) return cloth_settings_params(&md->cloth, out, cap);
    if (md->type == MOD_SOFTBODY) return softbody_settings_params(&md->softbody, out, cap);
    if (md->type == MOD_ROPE) return rope_settings_params(&md->rope, out, cap);
    int n = 0;
    if (cap > 0) out[0] = '\0';
    for (size_t i = 0; i < sizeof PARAMS / sizeof PARAMS[0]; i++) {
        const ParamDef* d = &PARAMS[i];
        if (d->type != md->type) continue;
        if (md->type == MOD_BEVEL && strcmp(d->name, "width_pct") == 0) continue; // width carries it
        const char* p = (const char*)md + d->off;
        char v[400];
        switch (d->kind) {
        case PK_BOOL: snprintf(v, sizeof v, "%d", *(const bool*)p ? 1 : 0); break;
        case PK_INT:
        case PK_OBJ: snprintf(v, sizeof v, "%d", *(const int*)p); break;
        case PK_FLOAT: snprintf(v, sizeof v, "%.9g", *(const float*)p); break;
        case PK_VEC3: {
            const vec3* q = (const vec3*)p;
            snprintf(v, sizeof v, "%.9g,%.9g,%.9g", q->x, q->y, q->z);
            break;
        }
        case PK_BITS3: {
            uint8_t b = *(const uint8_t*)p;
            snprintf(v, sizeof v, "%d,%d,%d", b & 1 ? 1 : 0, b & 2 ? 1 : 0, b & 4 ? 1 : 0);
            break;
        }
        case PK_ENUM: enum_name(d->enums, *(const uint8_t*)p, v, sizeof v); break;
        case PK_BOOLENUM: enum_name(d->enums, *(const bool*)p ? 1 : 0, v, sizeof v); break;
        case PK_STR: { // no ';' or line breaks in the file
            size_t k = 0;
            for (const char* c = p; *c && k + 1 < sizeof v; c++) v[k++] = (*c == ';' || *c == '\n' || *c == '\r') ? '_' : *c;
            v[k] = '\0';
            break;
        }
        case PK_MAT4: {
            const mat4* q = (const mat4*)p;
            int k = 0;
            for (int i = 0; i < 16; i++) k += snprintf(v + k, sizeof v - (size_t)k, "%s%.9g", i ? "," : "", q->m[i]);
            break;
        }
        }
        int room = n < cap ? cap - n : 0;
        n += snprintf(out + (n < cap ? n : cap - (cap > 0)), (size_t)room, "%s%s=%s", n ? ";" : "", d->name, v);
    }
    return n;
}
