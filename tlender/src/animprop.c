// Animatable properties: the tables of Blender paths of the values Tlender keeps, the resolution of a path to its value,
// the address of a value back to its path (the interface's fields), keys and the scene's own action. animprop.h.
#include "animprop.h"

#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "collection.h"
#include "i18n.h"
#include "material.h"
#include "modifier.h"
#include "modifier_types.h"
#include "nodes.h"
#include "rig.h"
#include "scene.h"
#include "texgraph.h"
#include "world.h"

// ---------------------------------------------------------------------------
// Tables
// ---------------------------------------------------------------------------

typedef struct PDef {
    const char* path;   // relative to the table's owner (and prefix)
    const char* label;  // msgid
    uint32_t off;       // offsetof in the table's struct
    uint8_t store, kind, count;
    uint32_t mask;      // bit stores: the bit of element 0 (element k: mask << k)
    float lo, hi;       // lo > hi: no range
    const int* enum_bl; // Blender's value of each Tlender value
    uint8_t enum_count;
} PDef;

#define NR 1.0f, 0.0f // no range
// the range (lo, hi) goes last, as two numbers or NR
#define PD_F(p, l, st, f, ...) { p, l, (uint32_t)offsetof(st, f), APS_F32, APK_FLOAT, 1, 0, __VA_ARGS__, NULL, 0 }
#define PD_FV(p, l, st, f, n, ...) { p, l, (uint32_t)offsetof(st, f), APS_F32, APK_FLOAT, n, 0, __VA_ARGS__, NULL, 0 }
#define PD_I(p, l, st, f, ...) { p, l, (uint32_t)offsetof(st, f), APS_I32, APK_INT, 1, 0, __VA_ARGS__, NULL, 0 }
#define PD_B(p, l, st, f) { p, l, (uint32_t)offsetof(st, f), APS_BOOL, APK_BOOL, 1, 0, 0.0f, 1.0f, NULL, 0 }
#define PD_BI(p, l, st, f) { p, l, (uint32_t)offsetof(st, f), APS_I32, APK_BOOL, 1, 0, 0.0f, 1.0f, NULL, 0 }
#define PD_E32(p, l, st, f, map, n) { p, l, (uint32_t)offsetof(st, f), APS_I32, APK_ENUM, 1, 0, 0.0f, (float)((n) - 1), map, n }
#define PD_E8(p, l, st, f, map, n) { p, l, (uint32_t)offsetof(st, f), APS_U8, APK_ENUM, 1, 0, 0.0f, (float)((n) - 1), map, n }
#define PD_EB(p, l, st, f) { p, l, (uint32_t)offsetof(st, f), APS_BOOL, APK_ENUM, 1, 0, 0.0f, 1.0f, NULL, 2 }
#define PD_BIT32(p, l, st, f, m) { p, l, (uint32_t)offsetof(st, f), APS_U32BIT, APK_BOOL, 1, m, 0.0f, 1.0f, NULL, 0 }
#define PD_BIT8(p, l, st, f, m, n) { p, l, (uint32_t)offsetof(st, f), APS_U8BIT, APK_BOOL, n, m, 0.0f, 1.0f, NULL, 0 }
#define COUNT_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))

// Blender's enum values (RNA) of Tlender's
static const int EN_DISPLAY[] = { 3, 2, 1 };          // Solid, Wire, Bounds -> SOLID 3, WIRE 2, BOUNDS 1
static const int EN_LIGHT_TYPE[] = { 0, 1, 2, 4 };    // Point, Sun, Spot, Area
static const int EN_AREA_SHAPE[] = { 0, 1, 4, 5 };    // Square, Rectangle, Disk, Ellipse
static const int EN_SUBSURF_UV[] = { 0, 1, 4, 5 };    // None, Keep Corners, Keep Boundaries, All
static const int EN_BEVEL_LIMIT[] = { 0, 2, 4 };      // None, Angle, Weight

// --- Objects (owner: the object) ---
static const PDef T_OBJECT[] = {
    PD_B("hide_render", N_("Desabilitar nos renders"), Object, hide_render),
    PD_B("hide_viewport", N_("Ocultar na viewport"), Object, hide),
    PD_E8("display_type", N_("Exibir como"), Object, display_type, EN_DISPLAY, 3),
    PD_FV("color", N_("Cor"), Object, color, 3, 0.0f, 1.0f),
    PD_B("is_shadow_catcher", N_("Captador de sombras"), Object, is_shadow_catcher),
    PD_B("is_holdout", N_("Holdout"), Object, is_holdout),
};
static const PDef T_EMPTY[] = {
    PD_F("empty_display_size", N_("Tamanho"), Object, empty_size, 0.0001f, 1000.0f),
};
static const PDef T_CAMERA[] = {
    PD_E32("data.type", N_("Tipo"), Object, cam.type, NULL, 3),
    PD_F("data.lens", N_("Distância focal"), Object, cam_lens_mm, 1.0f, 5000.0f),
    PD_E32("data.lens_unit", N_("Unidade da lente"), Object, cam.lens_unit, NULL, 2),
    PD_E32("data.sensor_fit", N_("Ajuste do sensor"), Object, cam.sensor_fit, NULL, 3),
    PD_F("data.sensor_width", N_("Largura do sensor"), Object, cam.sensor_w, 1.0f, 1e30f),
    PD_F("data.sensor_height", N_("Altura do sensor"), Object, cam.sensor_h, 1.0f, 1e30f),
    PD_F("data.shift_x", N_("Deslocamento X"), Object, cam.shift_x, NR),
    PD_F("data.shift_y", N_("Deslocamento Y"), Object, cam.shift_y, NR),
    PD_F("data.clip_start", N_("Início do recorte"), Object, cam.clip_start, 1e-6f, 1e30f),
    PD_F("data.clip_end", N_("Fim do recorte"), Object, cam.clip_end, 1e-6f, 1e30f),
    PD_F("data.ortho_scale", N_("Escala ortográfica"), Object, cam.ortho_scale, 1e-6f, 1e30f),
    PD_F("data.fisheye_fov", N_("Campo de visão"), Object, cam.fisheye_fov, NR),
    PD_F("data.fisheye_lens", N_("Lente olho de peixe"), Object, cam.fisheye_lens, NR),
    PD_F("data.latitude_min", N_("Latitude mínima"), Object, cam.lat_min, NR),
    PD_F("data.latitude_max", N_("Latitude máxima"), Object, cam.lat_max, NR),
    PD_F("data.longitude_min", N_("Longitude mínima"), Object, cam.lon_min, NR),
    PD_F("data.longitude_max", N_("Longitude máxima"), Object, cam.lon_max, NR),
    PD_B("data.dof.use_dof", N_("Profundidade de campo"), Object, cam.use_dof),
    PD_F("data.dof.focus_distance", N_("Distância de foco"), Object, cam.focus_distance, 0.0f, 1e30f),
    PD_F("data.dof.aperture_fstop", N_("F-stop"), Object, cam.fstop, 0.0f, 1e30f),
    PD_I("data.dof.aperture_blades", N_("Lâminas"), Object, cam.blades, 0.0f, 16.0f),
    PD_F("data.dof.aperture_rotation", N_("Rotação das lâminas"), Object, cam.blade_rotation, NR),
    PD_F("data.dof.aperture_ratio", N_("Proporção"), Object, cam.aperture_ratio, 0.01f, 1e30f),
    PD_F("data.display_size", N_("Tamanho de exibição"), Object, cam.display_size, 0.01f, 1e30f),
    PD_BIT32("data.show_passepartout", N_("Passepartout"), Object, cam.flags, 4 /* CAM_SHOW_PASSEPARTOUT */),
    PD_F("data.passepartout_alpha", N_("Opacidade do passepartout"), Object, cam.passepartout_alpha, 0.0f, 1.0f),
};
static const PDef T_LIGHT[] = {
    PD_E32("data.type", N_("Tipo"), Object, light_type, EN_LIGHT_TYPE, 4),
    PD_F("data.energy", N_("Potência"), Object, light_power_w, 0.0f, 1e30f),
    PD_FV("data.color", N_("Cor"), Object, light_color, 3, 0.0f, 1e30f),
    PD_F("data.shadow_soft_size", N_("Raio"), Object, light_radius, 0.0f, 1e30f),
    PD_F("data.spot_size", N_("Tamanho do spot"), Object, light_spot_size, 0.0174533f, 3.14159265f),
    PD_F("data.spot_blend", N_("Suavidade"), Object, light_spot_blend, 0.0f, 1.0f),
    PD_F("data.angle", N_("Ângulo"), Object, light_angle, 0.0f, 3.14159265f),
    PD_E32("data.shape", N_("Forma"), Object, light_shape, EN_AREA_SHAPE, 4),
    PD_F("data.size", N_("Tamanho"), Object, light_size, 0.0f, 1e30f),
    PD_F("data.size_y", N_("Tamanho Y"), Object, light_size_y, 0.0f, 1e30f),
    PD_F("data.exposure", N_("Exposição"), Object, lx.exposure, NR),
    PD_F("data.temperature", N_("Temperatura"), Object, lx.temperature, 800.0f, 20000.0f),
    PD_B("data.use_temperature", N_("Usar temperatura"), Object, lx.use_temperature),
    PD_B("data.normalize", N_("Normalizar"), Object, lx.normalize),
    PD_B("data.use_shadow", N_("Sombra"), Object, lx.cast_shadow),
    PD_F("data.spread", N_("Abertura"), Object, lx.spread, 0.0f, 3.14159265f),
    PD_B("data.cycles.is_portal", N_("Portal"), Object, lx.portal),
    PD_F("data.tl_volume_scatter", N_("Espalhamento volumétrico"), Object, lx.vol.scatter, 0.0f, 1e30f),
};
typedef struct ObjTable {
    uint32_t types; // bits of ObjectType, 0: every type
    const PDef* t;
    int n;
} ObjTable;
static const ObjTable OBJ_TABLES[] = {
    { 0, T_OBJECT, COUNT_OF(T_OBJECT) },
    { 1u << OBJ_EMPTY, T_EMPTY, COUNT_OF(T_EMPTY) },
    { 1u << OBJ_CAMERA, T_CAMERA, COUNT_OF(T_CAMERA) },
    { 1u << OBJ_LIGHT, T_LIGHT, COUNT_OF(T_LIGHT) },
};

// --- Modifiers (owner: the modifier's object; path after modifiers["name"].) ---
static const PDef T_MOD_COMMON[] = {
    PD_BIT32("show_viewport", N_("Na viewport"), Modifier, flags, MODF_VIEWPORT),
    PD_BIT32("show_render", N_("No render"), Modifier, flags, MODF_RENDER),
    PD_BIT32("show_in_editmode", N_("No modo de edição"), Modifier, flags, MODF_EDITMODE),
    PD_BIT32("show_on_cage", N_("Na gaiola"), Modifier, flags, MODF_CAGE),
};
static const PDef T_MOD_SUBSURF[] = {
    PD_I("levels", N_("Níveis na viewport"), Modifier, subsurf.levels, 0.0f, SUBSURF_MAX_LEVELS),
    PD_I("render_levels", N_("Níveis no render"), Modifier, subsurf.render_levels, 0.0f, SUBSURF_MAX_LEVELS),
    PD_I("quality", N_("Qualidade"), Modifier, subsurf.quality, 1.0f, 10.0f),
    PD_E8("uv_smooth", N_("Suavizar UV"), Modifier, subsurf.uv_smooth, EN_SUBSURF_UV, 4),
    PD_E8("boundary_smooth", N_("Bordas"), Modifier, subsurf.boundary, NULL, 2),
    PD_B("use_creases", N_("Usar vincos"), Modifier, subsurf.creases),
    PD_B("use_limit_surface", N_("Superfície limite"), Modifier, subsurf.limit_surface),
    PD_EB("subdivision_type", N_("Simples"), Modifier, subsurf.simple),
};
static const PDef T_MOD_MIRROR[] = {
    PD_BIT8("use_axis", N_("Eixo"), Modifier, mirror.axis, 1, 3),
    PD_BIT8("use_bisect_axis", N_("Bissecar"), Modifier, mirror.bisect, 1, 3),
    PD_BIT8("use_bisect_flip_axis", N_("Inverter"), Modifier, mirror.flip, 1, 3),
    PD_B("use_clip", N_("Recortar"), Modifier, mirror.clip),
    PD_B("use_mirror_merge", N_("Mesclar"), Modifier, mirror.merge),
    PD_B("use_mirror_vertex_groups", N_("Grupos de vértices"), Modifier, mirror.vgroups),
    PD_B("use_mirror_u", N_("Espelhar U"), Modifier, mirror.mirror_u),
    PD_B("use_mirror_v", N_("Espelhar V"), Modifier, mirror.mirror_v),
    PD_F("merge_threshold", N_("Distância de mesclagem"), Modifier, mirror.merge_dist, 0.0f, 1e30f),
    PD_F("bisect_threshold", N_("Distância da bissecção"), Modifier, mirror.bisect_dist, 0.0f, 1e30f),
    PD_F("mirror_offset_u", N_("Deslocamento do espelho U"), Modifier, mirror.mirror_offset_u, -1.0f, 1.0f),
    PD_F("mirror_offset_v", N_("Deslocamento do espelho V"), Modifier, mirror.mirror_offset_v, -1.0f, 1.0f),
    PD_F("offset_u", N_("Deslocamento U"), Modifier, mirror.offset_u, NR),
    PD_F("offset_v", N_("Deslocamento V"), Modifier, mirror.offset_v, NR),
};
static const PDef T_MOD_BEVEL[] = {
    PD_F("width", N_("Quantidade"), Modifier, bevel.width, 0.0f, 1e30f),
    PD_I("segments", N_("Segmentos"), Modifier, bevel.segments, 1.0f, 100.0f),
    PD_E8("limit_method", N_("Limite"), Modifier, bevel.limit, EN_BEVEL_LIMIT, 3),
    PD_E8("offset_type", N_("Tipo de largura"), Modifier, bevel.offset_type, NULL, 5),
    PD_F("angle_limit", N_("Ângulo"), Modifier, bevel.angle, 0.0f, 3.14159265f),
    PD_F("profile", N_("Perfil"), Modifier, bevel.profile, 0.0f, 1.0f),
    PD_B("use_clamp_overlap", N_("Limitar sobreposição"), Modifier, bevel.clamp),
    PD_B("harden_normals", N_("Endurecer normais"), Modifier, bevel.harden),
    PD_B("loop_slide", N_("Deslizar no loop"), Modifier, bevel.loop_slide),
    PD_B("mark_seam", N_("Marcar costura"), Modifier, bevel.mark_seam),
    PD_B("mark_sharp", N_("Marcar quina"), Modifier, bevel.mark_sharp),
};
static const PDef T_MOD_BOOLEAN[] = {
    PD_E8("operation", N_("Operação"), Modifier, boolean.op, NULL, 3),
    PD_E8("solver", N_("Solucionador"), Modifier, boolean.solver, NULL, 2),
    PD_B("use_self", N_("Autointerseção"), Modifier, boolean.self_intersection),
    PD_B("use_hole_tolerant", N_("Tolerante a furos"), Modifier, boolean.hole_tolerant),
    PD_F("double_threshold", N_("Limiar de sobreposição"), Modifier, boolean.double_threshold, 0.0f, 1.0f),
};
static const PDef T_MOD_SOLIDIFY[] = {
    PD_F("thickness", N_("Espessura"), Modifier, solidify.thickness, NR),
    PD_F("offset", N_("Deslocamento"), Modifier, solidify.offset, -1.0f, 1.0f),
    PD_B("use_even_offset", N_("Espessura uniforme"), Modifier, solidify.even),
    PD_B("use_quality_normals", N_("Normais de qualidade"), Modifier, solidify.quality_normals),
    PD_B("use_rim", N_("Preencher a borda"), Modifier, solidify.rim),
    PD_B("use_rim_only", N_("Só a borda"), Modifier, solidify.rim_only),
    PD_B("use_flip_normals", N_("Inverter normais"), Modifier, solidify.flip),
    PD_I("material_offset", N_("Deslocamento do material"), Modifier, solidify.material_offset, NR),
    PD_I("material_offset_rim", N_("Deslocamento do material da borda"), Modifier, solidify.material_offset_rim, NR),
};
static const PDef T_MOD_ARRAY[] = {
    PD_E8("fit_type", N_("Tipo de ajuste"), Modifier, array.fit, NULL, 2),
    PD_I("count", N_("Contagem"), Modifier, array.count, 1.0f, 100000.0f),
    PD_F("fit_length", N_("Comprimento"), Modifier, array.length, 0.0f, 1e30f),
    PD_B("use_relative_offset", N_("Deslocamento relativo"), Modifier, array.use_relative),
    PD_B("use_constant_offset", N_("Deslocamento constante"), Modifier, array.use_constant),
    PD_B("use_object_offset", N_("Deslocamento por objeto"), Modifier, array.use_object),
    PD_FV("relative_offset_displace", N_("Fator"), Modifier, array.relative, 3, NR),
    PD_FV("constant_offset_displace", N_("Distância"), Modifier, array.constant, 3, NR),
    PD_B("use_merge_vertices", N_("Mesclar"), Modifier, array.merge),
    PD_B("use_merge_vertices_cap", N_("Primeiro e último"), Modifier, array.merge_first_last),
    PD_F("merge_threshold", N_("Distância de mesclagem"), Modifier, array.merge_dist, 0.0f, 1e30f),
    PD_F("offset_u", N_("Deslocamento U"), Modifier, array.offset_u, -1.0f, 1.0f),
    PD_F("offset_v", N_("Deslocamento V"), Modifier, array.offset_v, -1.0f, 1.0f),
};
static const PDef T_MOD_WELD[] = {
    PD_E8("mode", N_("Modo"), Modifier, weld.mode, NULL, 2),
    PD_F("merge_threshold", N_("Distância"), Modifier, weld.distance, 0.0f, 1e30f),
    PD_B("loose_edges", N_("Arestas soltas"), Modifier, weld.loose_edges),
};
static const PDef T_MOD_EDGE_SPLIT[] = {
    PD_F("split_angle", N_("Ângulo"), Modifier, esplit.angle, 0.0f, 3.14159265f),
};
static const PDef T_MOD_TRIANGULATE[] = {
    PD_E8("quad_method", N_("Método dos quads"), Modifier, tri.quad_method, NULL, 5),
    PD_E8("ngon_method", N_("Método dos n-gons"), Modifier, tri.ngon_method, NULL, 2),
    PD_I("min_vertices", N_("Mínimo de vértices"), Modifier, tri.min_vertices, 4.0f, 10000.0f),
};
static const PDef T_MOD_SCREW[] = {
    PD_E8("axis", N_("Eixo"), Modifier, screw.axis, NULL, 3),
    PD_F("angle", N_("Ângulo"), Modifier, screw.angle, NR),
    PD_I("steps", N_("Passos na viewport"), Modifier, screw.steps, 1.0f, 10000.0f),
    PD_I("render_steps", N_("Passos no render"), Modifier, screw.render_steps, 1.0f, 10000.0f),
    PD_F("screw_offset", N_("Parafuso"), Modifier, screw.screw_offset, NR),
    PD_I("iterations", N_("Iterações"), Modifier, screw.iterations, 1.0f, 10000.0f),
    PD_B("use_merge_vertices", N_("Mesclar"), Modifier, screw.merge),
    PD_B("use_normal_calculate", N_("Calcular a ordem"), Modifier, screw.calc_normals),
    PD_B("use_normal_flip", N_("Inverter"), Modifier, screw.flip),
    PD_B("use_smooth_shade", N_("Suavizar o sombreamento"), Modifier, screw.smooth),
    PD_B("use_object_screw_offset", N_("Parafuso pelo objeto"), Modifier, screw.object_offset),
    PD_F("merge_threshold", N_("Distância de mesclagem"), Modifier, screw.merge_dist, 0.0f, 1e30f),
};
static const PDef T_MOD_DISPLACE[] = {
    PD_E8("direction", N_("Direção"), Modifier, displace.direction, NULL, 4),
    PD_EB("space", N_("Espaço"), Modifier, displace.global),
    PD_F("strength", N_("Intensidade"), Modifier, displace.strength, NR),
    PD_F("mid_level", N_("Nível médio"), Modifier, displace.mid_level, NR),
    PD_B("invert_vertex_group", N_("Inverter o grupo"), Modifier, displace.invert_vgroup),
};
static const PDef T_MOD_MASK[] = {
    PD_E8("mode", N_("Modo"), Modifier, mask.mode, NULL, 2),
    PD_F("threshold", N_("Limiar"), Modifier, mask.threshold, 0.0f, 1.0f),
    PD_B("invert_vertex_group", N_("Inverter o grupo"), Modifier, mask.invert),
};
static const PDef T_MOD_SDEF[] = {
    PD_F("falloff", N_("Queda"), Modifier, sdef.falloff, 2.0f, 16.0f),
    PD_F("strength", N_("Intensidade"), Modifier, sdef.strength, NR),
    PD_B("invert_vertex_group", N_("Inverter o grupo"), Modifier, sdef.invert_vgroup),
};
static const PDef T_MOD_DECIMATE[] = {
    PD_E8("decimate_type", N_("Tipo"), Modifier, decimate.mode, NULL, 3),
    PD_F("ratio", N_("Proporção"), Modifier, decimate.ratio, 0.0f, 1.0f),
    PD_I("iterations", N_("Iterações"), Modifier, decimate.iterations, 0.0f, 32767.0f),
    PD_F("angle_limit", N_("Limite do ângulo"), Modifier, decimate.angle_limit, 0.0f, 3.14159265f),
    PD_B("use_collapse_triangulate", N_("Triangular"), Modifier, decimate.triangulate),
    PD_B("use_dissolve_boundaries", N_("Todas as bordas"), Modifier, decimate.dissolve_boundaries),
};
static const PDef T_MOD_REMESH[] = {
    PD_E8("mode", N_("Modo"), Modifier, remesh.mode, NULL, 4),
    PD_I("octree_depth", N_("Profundidade da octree"), Modifier, remesh.octree_depth, 1.0f, 24.0f),
    PD_F("scale", N_("Escala"), Modifier, remesh.scale, 0.0f, 0.99f),
    PD_F("voxel_size", N_("Tamanho do voxel"), Modifier, remesh.voxel_size, 0.0001f, 1e30f),
    PD_F("threshold", N_("Limiar"), Modifier, remesh.threshold, 0.0f, 1.0f),
    PD_B("use_remove_disconnected", N_("Remover desconectados"), Modifier, remesh.remove_disconnected),
    PD_B("use_smooth_shade", N_("Sombreamento suave"), Modifier, remesh.smooth_shade),
};
static const PDef T_MOD_SHRINKWRAP[] = {
    PD_E8("wrap_method", N_("Método"), Modifier, shrinkwrap.method, NULL, 3),
    PD_E8("wrap_mode", N_("Modo de encaixe"), Modifier, shrinkwrap.mode, NULL, 5),
    PD_E8("cull_face", N_("Descartar faces"), Modifier, shrinkwrap.cull, NULL, 3),
    PD_BIT8("use_project_x", N_("Projetar em X"), Modifier, shrinkwrap.project_axis, 1, 1),
    PD_BIT8("use_project_y", N_("Projetar em Y"), Modifier, shrinkwrap.project_axis, 2, 1),
    PD_BIT8("use_project_z", N_("Projetar em Z"), Modifier, shrinkwrap.project_axis, 4, 1),
    PD_B("use_negative_direction", N_("Negativo"), Modifier, shrinkwrap.negative),
    PD_B("use_positive_direction", N_("Positivo"), Modifier, shrinkwrap.positive),
    PD_F("offset", N_("Deslocamento"), Modifier, shrinkwrap.offset, NR),
    PD_F("project_limit", N_("Limite"), Modifier, shrinkwrap.project_limit, 0.0f, 1e30f),
    PD_B("invert_vertex_group", N_("Inverter o grupo"), Modifier, shrinkwrap.invert_vgroup),
};
static const PDef T_MOD_LATTICE[] = {
    PD_F("strength", N_("Intensidade"), Modifier, lattice.strength, NR),
    PD_B("invert_vertex_group", N_("Inverter o grupo"), Modifier, lattice.invert_vgroup),
};
// Tlender's own deformers (no Blender modifier: the names are Tlender's)
static const PDef T_MOD_NONLINEAR[] = {
    PD_E8("mode", N_("Modo"), Modifier, nonlinear.mode, NULL, 6),
    PD_E8("axis", N_("Eixo"), Modifier, nonlinear.axis, NULL, 3),
    PD_F("low", N_("Limite inferior"), Modifier, nonlinear.low, NR),
    PD_F("high", N_("Limite superior"), Modifier, nonlinear.high, NR),
    PD_F("envelope", N_("Envelope"), Modifier, nonlinear.envelope, NR),
    PD_F("curvature", N_("Curvatura"), Modifier, nonlinear.curvature, NR),
    PD_F("start_angle", N_("Ângulo inicial"), Modifier, nonlinear.start_angle, NR),
    PD_F("end_angle", N_("Ângulo final"), Modifier, nonlinear.end_angle, NR),
    PD_F("curve", N_("Curva"), Modifier, nonlinear.curve, NR),
    PD_F("factor", N_("Fator"), Modifier, nonlinear.factor, NR),
    PD_F("expand", N_("Expansão"), Modifier, nonlinear.expand, NR),
    PD_F("amplitude", N_("Amplitude"), Modifier, nonlinear.amplitude, NR),
    PD_F("wavelength", N_("Comprimento de onda"), Modifier, nonlinear.wavelength, NR),
    PD_F("offset", N_("Deslocamento"), Modifier, nonlinear.offset, NR),
    PD_F("dropoff", N_("Atenuação"), Modifier, nonlinear.dropoff, NR),
};
static const PDef T_MOD_CLUSTER[] = { PD_F("envelope", N_("Envelope"), Modifier, cluster.envelope, NR) };
static const PDef T_MOD_SOFTMOD[] = {
    PD_F("envelope", N_("Envelope"), Modifier, softmod.envelope, NR),
    PD_F("radius", N_("Raio"), Modifier, softmod.radius, 0.0f, 1e30f),
};
static const PDef T_MOD_DELTAMUSH[] = {
    PD_I("iterations", N_("Iterações"), Modifier, deltamush.iterations, 0.0f, 1000.0f),
    PD_F("smooth", N_("Suavização"), Modifier, deltamush.smooth, 0.0f, 1.0f),
    PD_F("displacement", N_("Deslocamento"), Modifier, deltamush.displacement, NR),
    PD_F("envelope", N_("Envelope"), Modifier, deltamush.envelope, NR),
    PD_B("pin_border", N_("Fixar a borda"), Modifier, deltamush.pin_border),
};
static const PDef T_MOD_WIRE[] = {
    PD_F("dropoff", N_("Atenuação"), Modifier, wire.dropoff, 0.0f, 1e30f),
    PD_F("envelope", N_("Envelope"), Modifier, wire.envelope, NR),
    PD_F("scale", N_("Escala"), Modifier, wire.scale, NR),
    PD_F("rotation", N_("Rotação"), Modifier, wire.rotation, 0.0f, 1.0f),
};
static const PDef T_MOD_PROXWRAP[] = {
    PD_F("falloff", N_("Queda"), Modifier, proxwrap.falloff, 0.0f, 1e30f),
    PD_F("envelope", N_("Envelope"), Modifier, proxwrap.envelope, NR),
};
static const PDef T_MOD_SPLINEWRAP[] = {
    PD_F("offset", N_("Deslocamento"), Modifier, splinewrap.offset, NR),
    PD_F("from", N_("De"), Modifier, splinewrap.from, 0.0f, 1.0f),
    PD_F("to", N_("Até"), Modifier, splinewrap.to, 0.0f, 1.0f),
    PD_F("envelope", N_("Envelope"), Modifier, splinewrap.envelope, NR),
};
typedef struct ModTable {
    int type;
    const PDef* t;
    int n;
} ModTable;
static const ModTable MOD_TABLES[] = {
    { MOD_SUBSURF, T_MOD_SUBSURF, COUNT_OF(T_MOD_SUBSURF) },
    { MOD_MIRROR, T_MOD_MIRROR, COUNT_OF(T_MOD_MIRROR) },
    { MOD_BEVEL, T_MOD_BEVEL, COUNT_OF(T_MOD_BEVEL) },
    { MOD_BOOLEAN, T_MOD_BOOLEAN, COUNT_OF(T_MOD_BOOLEAN) },
    { MOD_SOLIDIFY, T_MOD_SOLIDIFY, COUNT_OF(T_MOD_SOLIDIFY) },
    { MOD_ARRAY, T_MOD_ARRAY, COUNT_OF(T_MOD_ARRAY) },
    { MOD_WELD, T_MOD_WELD, COUNT_OF(T_MOD_WELD) },
    { MOD_TRIANGULATE, T_MOD_TRIANGULATE, COUNT_OF(T_MOD_TRIANGULATE) },
    { MOD_EDGE_SPLIT, T_MOD_EDGE_SPLIT, COUNT_OF(T_MOD_EDGE_SPLIT) },
    { MOD_SCREW, T_MOD_SCREW, COUNT_OF(T_MOD_SCREW) },
    { MOD_DISPLACE, T_MOD_DISPLACE, COUNT_OF(T_MOD_DISPLACE) },
    { MOD_MASK, T_MOD_MASK, COUNT_OF(T_MOD_MASK) },
    { MOD_SURFACE_DEFORM, T_MOD_SDEF, COUNT_OF(T_MOD_SDEF) },
    { MOD_DECIMATE, T_MOD_DECIMATE, COUNT_OF(T_MOD_DECIMATE) },
    { MOD_REMESH, T_MOD_REMESH, COUNT_OF(T_MOD_REMESH) },
    { MOD_SHRINKWRAP, T_MOD_SHRINKWRAP, COUNT_OF(T_MOD_SHRINKWRAP) },
    { MOD_LATTICE, T_MOD_LATTICE, COUNT_OF(T_MOD_LATTICE) },
    { MOD_NONLINEAR, T_MOD_NONLINEAR, COUNT_OF(T_MOD_NONLINEAR) },
    { MOD_CLUSTER, T_MOD_CLUSTER, COUNT_OF(T_MOD_CLUSTER) },
    { MOD_SOFT_MOD, T_MOD_SOFTMOD, COUNT_OF(T_MOD_SOFTMOD) },
    { MOD_DELTA_MUSH, T_MOD_DELTAMUSH, COUNT_OF(T_MOD_DELTAMUSH) },
    { MOD_WIRE, T_MOD_WIRE, COUNT_OF(T_MOD_WIRE) },
    { MOD_PROXIMITY_WRAP, T_MOD_PROXWRAP, COUNT_OF(T_MOD_PROXWRAP) },
    { MOD_SPLINE_WRAP, T_MOD_SPLINEWRAP, COUNT_OF(T_MOD_SPLINEWRAP) },
};

// --- The scene (owner TL_OWNER_SCENE) ---
static const PDef T_SCENE[] = {
    PD_I("render.resolution_x", N_("Resolução X"), Scene, render.res_x, 4.0f, 65536.0f),
    PD_I("render.resolution_y", N_("Resolução Y"), Scene, render.res_y, 4.0f, 65536.0f),
    PD_I("render.resolution_percentage", N_("Porcentagem"), Scene, render.res_percent, 1.0f, 32767.0f),
    PD_B("render.film_transparent", N_("Transparente"), Scene, render.film_transparent),
    PD_B("render.use_motion_blur", N_("Desfoque de movimento"), Scene, render.motion_blur),
    PD_F("render.motion_blur_shutter", N_("Obturador"), Scene, render.mb_shutter, 0.0f, 1e30f),
    PD_I("cycles.samples", N_("Amostras"), Scene, render.samples, 1.0f, 16777216.0f),
    PD_I("cycles.max_bounces", N_("Total"), Scene, render.max_bounces, 0.0f, 1024.0f),
    PD_I("cycles.diffuse_bounces", N_("Difuso"), Scene, render.diffuse_bounces, 0.0f, 1024.0f),
    PD_I("cycles.glossy_bounces", N_("Brilho"), Scene, render.glossy_bounces, 0.0f, 1024.0f),
    PD_I("cycles.transmission_bounces", N_("Transmissão"), Scene, render.transmission_bounces, 0.0f, 1024.0f),
    PD_I("cycles.volume_bounces", N_("Volume"), Scene, render.volume_bounces, 0.0f, 1024.0f),
    PD_I("cycles.transparent_max_bounces", N_("Transparente"), Scene, render.transparent_bounces, 0.0f, 1024.0f),
    PD_BI("cycles.use_denoising", N_("Remover ruído"), Scene, render.denoise),
    PD_F("cycles.filter_width", N_("Largura do filtro"), Scene, render.filter_width, 0.01f, 10.0f),
    PD_F("view_settings.exposure", N_("Exposição"), Scene, render.exposure, -32.0f, 32.0f),
    PD_F("view_settings.gamma", N_("Gama"), Scene, render.gamma, 0.0f, 5.0f),
    PD_FV("gravity", N_("Gravidade"), Scene, gravity, 3, NR),
    PD_B("use_gravity", N_("Gravidade"), Scene, use_gravity),
};

// ---------------------------------------------------------------------------
// Path parsing
// ---------------------------------------------------------------------------

// A quoted name with Blender's escapes at p (just after the quote); returns the char after the closing quote, NULL.
static const char* read_quoted(const char* p, char* out, size_t cap) {
    size_t n = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) p++;
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    return *p == '"' ? p + 1 : NULL;
}

// name with " and \ escaped (Blender's BLI_str_escape)
static void escape_name(const char* name, char* out, size_t cap);
void animprop_escape_name(const char* name, char* out, int cap) { escape_name(name, out, (size_t)cap); }

static void escape_name(const char* name, char* out, size_t cap) {
    size_t n = 0;
    for (const char* c = name; *c && n + 2 < cap; c++) {
        if (*c == '"' || *c == '\\') out[n++] = '\\';
        out[n++] = *c;
    }
    out[n] = '\0';
}

int animprop_path_elem(const char* path, int* base_len) {
    size_t n = strlen(path);
    if (base_len) *base_len = (int)n;
    if (n < 3 || path[n - 1] != ']') return -1;
    size_t i = n - 1;
    while (i > 0 && isdigit((unsigned char)path[i - 1])) i--;
    if (i == n - 1 || i == 0 || path[i - 1] != '[') return -1;
    if (i < 2) return -1;
    if (base_len) *base_len = (int)(i - 1);
    return atoi(path + i);
}

// Copies the first len chars of path into out
static void path_head(const char* path, int len, char* out, size_t cap) {
    if (len < 0) len = 0;
    if ((size_t)len >= cap) len = (int)cap - 1;
    memcpy(out, path, (size_t)len);
    out[len] = '\0';
}

static const PDef* table_find(const PDef* t, int n, const char* base) {
    for (int i = 0; i < n; i++)
        if (strcmp(t[i].path, base) == 0) return &t[i];
    return NULL;
}

static bool fill_ref(void* base_ptr, const PDef* d, int elem, uint8_t dirty, AnimPropRef* out) {
    if (elem < 0) elem = 0;
    if (elem >= d->count) return false;
    memset(out, 0, sizeof *out);
    char* p = (char*)base_ptr + d->off;
    out->store = d->store;
    out->kind = d->kind;
    out->mask = d->mask;
    switch (d->store) {
    case APS_F32: p += sizeof(float) * (size_t)elem; break;
    case APS_I32: p += sizeof(int) * (size_t)elem; break;
    case APS_U8BIT:
    case APS_U32BIT: out->mask = d->mask << elem; break;
    default: p += (size_t)elem; break;
    }
    out->ptr = p;
    out->lo = d->lo;
    out->hi = d->hi;
    out->enum_bl = d->enum_bl;
    out->enum_count = d->enum_count;
    out->label = d->label;
    out->dirty = dirty;
    return true;
}

// The table entry of a path inside a table (with or without a trailing element)
static const PDef* lookup(const PDef* t, int n, const char* rel, int* elem) {
    const PDef* d = table_find(t, n, rel);
    if (d) {
        *elem = -1;
        return d->count == 1 ? d : NULL; // an array needs its element
    }
    int bl;
    int e = animprop_path_elem(rel, &bl);
    if (e < 0) return NULL;
    char base[TL_CURVE_PROP_LEN];
    path_head(rel, bl, base, sizeof base);
    d = table_find(t, n, base);
    if (!d || d->count == 1) return NULL;
    *elem = e;
    return d;
}

// --- Node trees ---------------------------------------------------------------

typedef struct NodeName {
    const char* idname;
    const char* name;
} NodeName;
// Blender's default node names (bNodeType.ui_name, the names a new node gets), the ones the exporter writes
static const NodeName NODE_NAMES[] = {
    { "ShaderNodeTexCoord", "Texture Coordinate" }, { "ShaderNodeNewGeometry", "Geometry" },
    { "ShaderNodeObjectInfo", "Object Info" }, { "ShaderNodeLightPath", "Light Path" },
    { "ShaderNodeFresnel", "Fresnel" }, { "ShaderNodeLayerWeight", "Layer Weight" }, { "ShaderNodeRGB", "RGB" },
    { "ShaderNodeValue", "Value" }, { "ShaderNodeBsdfPrincipled", "Principled BSDF" },
    { "ShaderNodeBsdfDiffuse", "Diffuse BSDF" }, { "ShaderNodeBsdfAnisotropic", "Glossy BSDF" },
    { "ShaderNodeBsdfGlass", "Glass BSDF" }, { "ShaderNodeBsdfTranslucent", "Translucent BSDF" },
    { "ShaderNodeBsdfTransparent", "Transparent BSDF" }, { "ShaderNodeBsdfSheen", "Sheen BSDF" },
    { "ShaderNodeEmission", "Emission" }, { "ShaderNodeMixShader", "Mix Shader" },
    { "ShaderNodeAddShader", "Add Shader" }, { "ShaderNodeVolumePrincipled", "Principled Volume" },
    { "ShaderNodeVolumeAbsorption", "Volume Absorption" }, { "ShaderNodeVolumeScatter", "Volume Scatter" },
    { "ShaderNodeTexImage", "Image Texture" }, { "ShaderNodeTexNoise", "Noise Texture" },
    { "ShaderNodeTexVoronoi", "Voronoi Texture" }, { "ShaderNodeTexChecker", "Checker Texture" },
    { "ShaderNodeTexGradient", "Gradient Texture" }, { "ShaderNodeTexWave", "Wave Texture" },
    { "ShaderNodeTexWhiteNoise", "White Noise Texture" }, { "ShaderNodeMix", "Mix" },
    { "ShaderNodeInvert", "Invert Color" }, { "ShaderNodeHueSaturation", "Hue/Saturation/Value" },
    { "ShaderNodeBrightContrast", "Brightness/Contrast" }, { "ShaderNodeGamma", "Gamma" },
    { "ShaderNodeMapping", "Mapping" }, { "ShaderNodeBump", "Bump" }, { "ShaderNodeValToRGB", "Color Ramp" },
    { "ShaderNodeMath", "Math" }, { "ShaderNodeVectorMath", "Vector Math" }, { "ShaderNodeMapRange", "Map Range" },
    { "ShaderNodeClamp", "Clamp" }, { "ShaderNodeSeparateXYZ", "Separate XYZ" },
    { "ShaderNodeCombineXYZ", "Combine XYZ" }, { "ShaderNodeSeparateColor", "Separate Color" },
    { "ShaderNodeCombineColor", "Combine Color" }, { "ShaderNodeRGBToBW", "RGB to BW" },
    { "ShaderNodeBlackbody", "Blackbody" }, { "ShaderNodeOutputMaterial", "Material Output" },
    { "ShaderNodeNormalMap", "Normal Map" }, { "ShaderNodeDisplacement", "Displacement" },
    { "ShaderNodeVectorDisplacement", "Vector Displacement" }, { "ShaderNodeNormal", "Normal" },
    { "ShaderNodeVectorRotate", "Vector Rotate" }, { "ShaderNodeRGBCurve", "RGB Curves" },
    { "ShaderNodeVectorCurve", "Vector Curves" }, { "ShaderNodeFloatCurve", "Float Curve" }, { "ShaderNodeUVMap", "UV Map" },
    { "ShaderNodeAttribute", "Attribute" }, { "ShaderNodeVertexColor", "Color Attribute" },
    { "ShaderNodeAmbientOcclusion", "Ambient Occlusion" }, { "ShaderNodeBevel", "Bevel" }, { "ShaderNodeWireframe", "Wireframe" },
    { "ShaderNodeSubsurfaceScattering", "Subsurface Scattering" },
    { "ShaderNodeBackground", "Background" }, { "ShaderNodeOutputWorld", "World Output" },
    { "ShaderNodeTexEnvironment", "Environment Texture" }, { "ShaderNodeTexSky", "Sky Texture" },
};

const char* node_blender_default_name(const char* idname) {
    for (int i = 0; i < COUNT_OF(NODE_NAMES); i++)
        if (strcmp(NODE_NAMES[i].idname, idname) == 0) return NODE_NAMES[i].name;
    return idname;
}

void nodetree_node_name(const NodeTree* t, int index, char* out, int cap) {
    out[0] = '\0';
    if (!t || index < 0 || index >= t->node_count) return;
    const NodeDef* d = node_def(t->nodes[index].type);
    if (!d) return;
    int k = 0;
    for (int i = 0; i < index; i++) k += t->nodes[i].type == t->nodes[index].type && node_def(t->nodes[i].type) != NULL;
    const char* base = node_blender_default_name(d->idname);
    if (k) snprintf(out, (size_t)cap, "%s.%03d", base, k);
    else snprintf(out, (size_t)cap, "%s", base);
}

int nodetree_node_by_name(const NodeTree* t, const char* name) {
    if (!t) return -1;
    char buf[96];
    for (int i = 0; i < t->node_count; i++) {
        nodetree_node_name(t, i, buf, sizeof buf);
        if (strcmp(buf, name) == 0) return i;
    }
    return -1;
}

// Elements of a socket's value: floats 1, vectors 3 (2D: 2), colors 4
static int socket_count(const SocketDef* sd) {
    if (sd->type == SOCK_COLOR) return 4;
    if (sd->type == SOCK_VECTOR) return (sd->flags & SOCKF_VEC2) ? 2 : 3;
    return 1;
}

static int socket_kind(const SocketDef* sd) {
    if (sd->flags & SOCKF_BOOL) return APK_BOOL;
    if (sd->flags & SOCKF_MENU) return APK_ENUM;
    if (sd->flags & SOCKF_INT) return APK_INT;
    return APK_FLOAT;
}

static bool socket_animatable(const SocketDef* sd) {
    return sd->type != SOCK_SHADER && !(sd->flags & SOCKF_HIDE_VALUE);
}

static int socket_by_ident(const NodeDef* d, const char* ident) {
    for (int s = 0; s < d->nin; s++)
        if (strcmp(socket_ident(&d->in[s]), ident) == 0) return s;
    return -1;
}

// nodes["Name"].inputs["ident"].default_value[i] of a tree
static bool resolve_node(NodeTree* t, const char* rel, uint8_t dirty, AnimPropRef* out, int* node_out, int* sock_out) {
    if (!t || strncmp(rel, "nodes[\"", 7) != 0) return false;
    char name[96], ident[96];
    const char* p = read_quoted(rel + 7, name, sizeof name);
    if (!p || strncmp(p, "].inputs[\"", 10) != 0) return false;
    p = read_quoted(p + 10, ident, sizeof ident);
    if (!p || strncmp(p, "].default_value", 15) != 0) return false;
    p += 15;
    int elem = -1;
    if (*p == '[') {
        elem = atoi(p + 1);
        const char* q = strchr(p, ']');
        if (!q || q[1]) return false;
    } else if (*p) {
        return false;
    }
    int ni = nodetree_node_by_name(t, name);
    if (ni < 0) return false;
    Node* n = &t->nodes[ni];
    const NodeDef* d = node_def(n->type);
    int si = d ? socket_by_ident(d, ident) : -1;
    if (si < 0 || si >= NODE_MAX_IN || !socket_animatable(&d->in[si])) return false;
    const SocketDef* sd = &d->in[si];
    int cnt = socket_count(sd);
    if ((cnt == 1) != (elem < 0) || elem >= cnt) return false;
    memset(out, 0, sizeof *out);
    out->ptr = &n->in[si][elem < 0 ? 0 : elem];
    out->store = APS_F32; // the socket values are floats (bools and menus hold 0 / 1 and the item's value)
    out->kind = (uint8_t)socket_kind(sd);
    out->lo = sd->min < sd->max ? sd->min : 1.0f;
    out->hi = sd->min < sd->max ? sd->max : 0.0f;
    if (sd->type == SOCK_COLOR) { // colors: not below 0 (Blender's soft range 0..1, hard 0..inf)
        out->lo = 0.0f;
        out->hi = elem == 3 ? 1.0f : 1e30f;
    }
    if (out->kind == APK_BOOL) {
        out->lo = 0.0f;
        out->hi = 1.0f;
    }
    out->label = sd->label;
    out->dirty = dirty;
    if (node_out) *node_out = ni;
    if (sock_out) *sock_out = si;
    return true;
}

// ---------------------------------------------------------------------------
// Resolution
// ---------------------------------------------------------------------------

static bool resolve_modifier(Scene* s, int object, const char* path, AnimPropRef* out) {
    if (strncmp(path, "modifiers[\"", 11) != 0) return false;
    char name[TL_MOD_NAME_LEN + 8];
    const char* p = read_quoted(path + 11, name, sizeof name);
    if (!p || p[0] != ']' || p[1] != '.') return false;
    const char* rel = p + 2;
    for (int i = 0; i < s->mods.count; i++) {
        Modifier* md = &s->mods.items[i];
        if (md->object != object || strcmp(md->name, name) != 0) continue;
        int elem = -1;
        const PDef* d = lookup(T_MOD_COMMON, COUNT_OF(T_MOD_COMMON), rel, &elem);
        if (!d)
            for (int k = 0; k < COUNT_OF(MOD_TABLES) && !d; k++)
                if (MOD_TABLES[k].type == md->type) d = lookup(MOD_TABLES[k].t, MOD_TABLES[k].n, rel, &elem);
        return d && fill_ref(md, d, elem, APD_MODS, out);
    }
    return false;
}

static NodeTree* slot_tree(Scene* s, int object, int slot) {
    if (object < 0 || object >= s->object_count) return NULL;
    const Object* o = &s->objects[object];
    if (slot < 0 || slot >= o->slot_count || slot >= TL_MAX_SLOTS) return NULL;
    int mi = o->mat_slots[slot];
    return mi >= 0 && mi < s->material_count ? s->materials[mi].tree : NULL;
}

#define MAT_PREFIX "material_slots["
#define MAT_TREE ".material.node_tree."
#define WORLD_TREE "world.node_tree."
#define TEXG_PREFIX "tex_graphs[\""
#define TEXG_TREE ".node_tree."

bool animprop_resolve(Scene* s, int owner, const char* path, AnimPropRef* out) {
    if (!s || !path || !path[0]) return false;
    if (owner == TL_OWNER_SCENE) {
        if (strncmp(path, WORLD_TREE, strlen(WORLD_TREE)) == 0)
            return resolve_node(s->world.tree, path + strlen(WORLD_TREE), APD_WORLD, out, NULL, NULL);
        if (strncmp(path, TEXG_PREFIX, strlen(TEXG_PREFIX)) == 0) { // a Texture Graph's node (Tlender's own)
            char name[TEXG_NAME_LEN + 8];
            const char* p = read_quoted(path + strlen(TEXG_PREFIX), name, sizeof name);
            if (!p || strncmp(p, "]" TEXG_TREE, strlen("]" TEXG_TREE)) != 0) return false;
            TexGraph* g = texgraph_at(s, texgraph_find(s, name));
            return g && resolve_node(g->tree, p + strlen("]" TEXG_TREE), APD_NONE, out, NULL, NULL);
        }
        int elem = -1;
        const PDef* d = lookup(T_SCENE, COUNT_OF(T_SCENE), path, &elem);
        return d && fill_ref(s, d, elem, APD_NONE, out);
    }
    if (owner < 0 || owner >= s->object_count) return false;
    Object* o = &s->objects[owner];
    if (strncmp(path, MAT_PREFIX, strlen(MAT_PREFIX)) == 0) {
        char* end = NULL;
        long slot = strtol(path + strlen(MAT_PREFIX), &end, 10);
        if (!end || *end != ']' || strncmp(end + 1, MAT_TREE, strlen(MAT_TREE)) != 0) return false;
        return resolve_node(slot_tree(s, owner, (int)slot), end + 1 + strlen(MAT_TREE), APD_MATERIAL, out, NULL, NULL);
    }
    if (strncmp(path, "modifiers[", 10) == 0) return resolve_modifier(s, owner, path, out);
    // A bone collection's visibility (Blender 4.1+ collections_all, 4.0 collections): the Nightmare Chica's "Cupcake" and
    // the Nightmare Foxy's "Tongue" show their controls by a switch bone
    const char* cp = strncmp(path, "data.collections_all[\"", 22) == 0 ? path + 22 : strncmp(path, "data.collections[\"", 18) == 0 ? path + 18 : NULL;
    if (cp && o->type == OBJ_ARMATURE) {
        char name[TL_BONE_NAME_LEN];
        size_t n = 0;
        while (*cp && *cp != '"') {
            if (*cp == '\\' && cp[1]) cp++;
            if (n + 1 < sizeof name) name[n++] = *cp;
            cp++;
        }
        name[n] = '\0';
        Armature* a = object_armature(s, o);
        if (!a || strcmp(cp, "\"].is_visible") != 0) return false;
        for (int k = 0; k < a->collection_count; k++)
            if (strcmp(a->collections[k].name, name) == 0) {
                memset(out, 0, sizeof *out);
                out->ptr = &a->collections[k].visible;
                out->store = APS_BOOL;
                out->kind = APK_BOOL;
                out->lo = 0.0f;
                out->hi = 1.0f;
                return true;
            }
        return false;
    }
    for (int t = 0; t < COUNT_OF(OBJ_TABLES); t++) {
        if (OBJ_TABLES[t].types && !(OBJ_TABLES[t].types & (1u << o->type))) continue;
        int elem = -1;
        const PDef* d = lookup(OBJ_TABLES[t].t, OBJ_TABLES[t].n, path, &elem);
        if (d) {
            uint8_t dirty = d->off == offsetof(Object, hide) ? APD_VISIBILITY : (o->type == OBJ_CAMERA ? APD_CAMERA : APD_NONE);
            return fill_ref(o, d, elem, dirty, out);
        }
    }
    return false;
}

float animprop_get(const AnimPropRef* r) {
    switch (r->store) {
    case APS_F32: return *(const float*)r->ptr;
    case APS_I32: return (float)*(const int*)r->ptr;
    case APS_U8: return (float)*(const uint8_t*)r->ptr;
    case APS_I8: return (float)*(const int8_t*)r->ptr;
    case APS_BOOL: return *(const bool*)r->ptr ? 1.0f : 0.0f;
    case APS_U32BIT: return (*(const uint32_t*)r->ptr & r->mask) ? 1.0f : 0.0f;
    case APS_U8BIT: return (*(const uint8_t*)r->ptr & (uint8_t)r->mask) ? 1.0f : 0.0f;
    case APS_BOOL_INV: return *(const bool*)r->ptr ? 0.0f : 1.0f;
    case APS_BONE_EULER: return bone_euler_get((const Bone*)r->ptr, (int)r->mask);
    default: return 0.0f;
    }
}

float animprop_quantize(const AnimPropRef* r, float v) {
    if (!isfinite(v)) v = 0.0f;
    if (r->kind == APK_BOOL) return v > 0.5f ? 1.0f : 0.0f; // Blender: a discrete curve's value rounded
    if (r->kind == APK_INT || r->kind == APK_ENUM) v = floorf(v + 0.5f);
    if (r->lo <= r->hi) v = v < r->lo ? r->lo : (v > r->hi ? r->hi : v);
    if (r->kind == APK_ENUM && r->enum_count > 0 && v >= (float)r->enum_count) v = (float)(r->enum_count - 1);
    return v;
}

float animprop_quantize_driven(const AnimPropRef* r, float v) {
    if (!isfinite(v)) v = 0.0f;
    if (r->kind == APK_BOOL) return v > 1.0f - FLT_EPSILON ? 1.0f : 0.0f;
    if (r->kind == APK_INT || r->kind == APK_ENUM) v = truncf(v);
    return animprop_quantize(r, v);
}

bool animprop_set(Scene* s, const AnimPropRef* r, float v) {
    if (!r->ptr) return false;
    v = animprop_quantize(r, v);
    if (animprop_get(r) == v) return false;
    switch (r->store) {
    case APS_F32: *(float*)r->ptr = v; break;
    case APS_I32: *(int*)r->ptr = (int)v; break;
    case APS_U8: *(uint8_t*)r->ptr = (uint8_t)(v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v)); break;
    case APS_I8: *(int8_t*)r->ptr = (int8_t)(v < -128.0f ? -128.0f : (v > 127.0f ? 127.0f : v)); break;
    case APS_BOOL: *(bool*)r->ptr = v != 0.0f; break;
    case APS_U32BIT:
        if (v != 0.0f) *(uint32_t*)r->ptr |= r->mask;
        else *(uint32_t*)r->ptr &= ~r->mask;
        break;
    case APS_U8BIT:
        if (v != 0.0f) *(uint8_t*)r->ptr |= (uint8_t)r->mask;
        else *(uint8_t*)r->ptr &= (uint8_t)~r->mask;
        break;
    case APS_BOOL_INV: *(bool*)r->ptr = v == 0.0f; break;
    case APS_BONE_EULER: bone_euler_set((Bone*)r->ptr, (int)r->mask, v); break;
    default: return false;
    }
    if (s) s->animprop_dirty |= r->dirty;
    return true;
}

void animprop_flush(Scene* s) {
    uint8_t d = s->animprop_dirty;
    s->animprop_dirty = 0;
    if (d & APD_MODS) mods_touch(s);
    if (d & APD_VISIBILITY) scene_colls_update(s);
}

float animprop_enum_to_blender(const AnimPropRef* r, float v) {
    if (r->kind != APK_ENUM || !r->enum_bl) return v;
    int i = (int)floorf(v + 0.5f);
    return i >= 0 && i < r->enum_count ? (float)r->enum_bl[i] : v;
}

float animprop_enum_from_blender(const AnimPropRef* r, float v) {
    if (r->kind != APK_ENUM || !r->enum_bl) return v;
    int b = (int)floorf(v + 0.5f);
    for (int i = 0; i < r->enum_count; i++)
        if (r->enum_bl[i] == b) return (float)i;
    return 0.0f; // a value Tlender doesn't have: the first item
}

// ---------------------------------------------------------------------------
// The property at an address
// ---------------------------------------------------------------------------

// The entry of a table whose value covers byte offset off of the struct (mask: the bit asked for, 0 any)
static const PDef* table_at(const PDef* t, int n, size_t off, uint32_t mask, int* elem) {
    for (int i = 0; i < n; i++) {
        const PDef* d = &t[i];
        size_t sz;
        switch (d->store) {
        case APS_F32: sz = sizeof(float); break;
        case APS_I32: sz = sizeof(int); break;
        case APS_U32BIT: sz = 4; break;
        default: sz = 1; break;
        }
        if (d->store == APS_U32BIT || d->store == APS_U8BIT) {
            if (off != d->off) continue;
            for (int k = 0; k < d->count; k++)
                if (mask == (d->mask << k)) {
                    *elem = k;
                    return d;
                }
            continue;
        }
        if (mask) continue;
        size_t span = sz * (size_t)d->count;
        if (off >= d->off && off < d->off + span && (off - d->off) % sz == 0) {
            *elem = (int)((off - d->off) / sz);
            return d;
        }
    }
    return NULL;
}

static bool set_at(AnimPropAt* out, int owner, const char* prefix, const PDef* d, int elem) {
    out->owner = owner;
    snprintf(out->path, sizeof out->path, "%s%s", prefix, d->path);
    out->count = d->store == APS_U32BIT || d->store == APS_U8BIT ? (d->count > 1 ? d->count : 1) : d->count;
    out->first = elem;
    out->kind = d->kind;
    if ((d->store == APS_U32BIT || d->store == APS_U8BIT) && d->count == 1) out->first = 0;
    return true;
}

// An object using material mi: active first, else the first (and its slot)
static int material_user(const Scene* s, int mi, int active, int* slot) {
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < s->object_count; i++) {
            if (pass == 0 && i != active) continue;
            const Object* o = &s->objects[i];
            for (int k = 0; k < o->slot_count && k < TL_MAX_SLOTS; k++)
                if (o->mat_slots[k] == mi) {
                    *slot = k;
                    return i;
                }
        }
    return -1;
}

static bool node_at(NodeTree* t, const void* ptr, const char* prefix, int owner, AnimPropAt* out) {
    if (!t) return false;
    const char* p = (const char*)ptr;
    const char* b = (const char*)t->nodes;
    if (p < b || p >= b + sizeof(Node) * (size_t)t->node_count) return false;
    int ni = (int)((size_t)(p - b) / sizeof(Node));
    size_t off = (size_t)(p - b) % sizeof(Node);
    size_t in0 = offsetof(Node, in);
    if (off < in0 || off >= in0 + sizeof(((Node*)0)->in)) return false;
    int si = (int)((off - in0) / sizeof(float[4]));
    int c = (int)(((off - in0) % sizeof(float[4])) / sizeof(float));
    const NodeDef* d = node_def(t->nodes[ni].type);
    if (!d || si >= d->nin || !socket_animatable(&d->in[si])) return false;
    int cnt = socket_count(&d->in[si]);
    if (c >= cnt) return false;
    char name[96], en[200], ei[200];
    nodetree_node_name(t, ni, name, sizeof name);
    escape_name(name, en, sizeof en);
    escape_name(socket_ident(&d->in[si]), ei, sizeof ei);
    out->owner = owner;
    snprintf(out->path, sizeof out->path, "%snodes[\"%s\"].inputs[\"%s\"].default_value", prefix, en, ei);
    out->count = cnt;
    out->first = c;
    out->kind = (uint8_t)socket_kind(&d->in[si]);
    return strlen(out->path) + 4 < sizeof out->path;
}

bool animprop_find(Scene* s, int active, const void* ptr, uint32_t mask, AnimPropAt* out) {
    if (!s || !ptr) return false;
    const char* p = (const char*)ptr;
    int elem = 0;
    // Objects
    const char* ob = (const char*)s->objects;
    if (ob && p >= ob && p < ob + sizeof(Object) * (size_t)s->object_count) {
        int oi = (int)((size_t)(p - ob) / sizeof(Object));
        size_t off = (size_t)(p - ob) % sizeof(Object);
        const Object* o = &s->objects[oi];
        for (int t = 0; t < COUNT_OF(OBJ_TABLES); t++) {
            if (OBJ_TABLES[t].types && !(OBJ_TABLES[t].types & (1u << o->type))) continue;
            const PDef* d = table_at(OBJ_TABLES[t].t, OBJ_TABLES[t].n, off, mask, &elem);
            if (d) return set_at(out, oi, "", d, elem);
        }
        return false;
    }
    // Modifiers
    const char* mb = (const char*)s->mods.items;
    if (mb && p >= mb && p < mb + sizeof(Modifier) * (size_t)s->mods.count) {
        const Modifier* md = &s->mods.items[(size_t)(p - mb) / sizeof(Modifier)];
        size_t off = (size_t)(p - mb) % sizeof(Modifier);
        const PDef* d = table_at(T_MOD_COMMON, COUNT_OF(T_MOD_COMMON), off, mask, &elem);
        for (int k = 0; k < COUNT_OF(MOD_TABLES) && !d; k++)
            if (MOD_TABLES[k].type == md->type) d = table_at(MOD_TABLES[k].t, MOD_TABLES[k].n, off, mask, &elem);
        if (!d || md->object < 0 || md->object >= s->object_count) return false;
        char name[TL_MOD_NAME_LEN * 2], prefix[TL_MOD_NAME_LEN * 2 + 16];
        escape_name(md->name, name, sizeof name);
        snprintf(prefix, sizeof prefix, "modifiers[\"%s\"].", name);
        return set_at(out, md->object, prefix, d, elem);
    }
    // The scene's own values
    const char* sb = (const char*)s;
    if (p >= sb && p < sb + sizeof *s) {
        const PDef* d = table_at(T_SCENE, COUNT_OF(T_SCENE), (size_t)(p - sb), mask, &elem);
        return d && set_at(out, TL_OWNER_SCENE, "", d, elem);
    }
    if (mask) return false;
    // Node trees: the World's, the materials'
    if (node_at(s->world.tree, ptr, WORLD_TREE, TL_OWNER_SCENE, out)) return true;
    for (int gi = 0; gi < texgraph_count(s); gi++) { // the Texture Graphs' nodes: animated textures
        TexGraph* g = texgraph_at(s, gi);
        char en[TEXG_NAME_LEN * 2], prefix[TEXG_NAME_LEN * 2 + 32];
        escape_name(g->name, en, sizeof en);
        snprintf(prefix, sizeof prefix, TEXG_PREFIX "%s\"]" TEXG_TREE, en);
        if (node_at(g->tree, ptr, prefix, TL_OWNER_SCENE, out)) return true;
    }
    for (int mi = 0; mi < s->material_count; mi++) {
        NodeTree* t = s->materials[mi].tree;
        if (!t) continue;
        const char* tb = (const char*)t->nodes;
        if (p < tb || p >= tb + sizeof(Node) * (size_t)t->node_count) continue;
        int slot = 0, user = material_user(s, mi, active, &slot);
        if (user < 0) return false;
        char prefix[64];
        snprintf(prefix, sizeof prefix, MAT_PREFIX "%d]" MAT_TREE, slot);
        return node_at(t, ptr, prefix, user, out);
    }
    return false;
}

void animprop_elem_path(const AnimPropAt* a, int k, char* out, int cap) {
    if (a->count > 1) snprintf(out, (size_t)cap, "%s[%d]", a->path, k);
    else snprintf(out, (size_t)cap, "%s", a->path);
}

// ---------------------------------------------------------------------------
// Labels
// ---------------------------------------------------------------------------

bool animprop_label(const Scene* s, int owner, const char* path, char* out, int cap) {
    Scene* ms = (Scene*)s;
    AnimPropRef r;
    if (!animprop_resolve(ms, owner, path, &r)) return false;
    int bl;
    int elem = animprop_path_elem(path, &bl);
    char what[160];
    static const char XYZW[] = "XYZW";
    static const char RGBA[] = "RGBA";
    const char* name = r.label ? TR(r.label) : path;
    bool is_color = strstr(path, "color") || strstr(path, "Color");
    if (elem >= 0 && elem < 4) snprintf(what, sizeof what, "%s %c", name, is_color ? RGBA[elem] : XYZW[elem]);
    else snprintf(what, sizeof what, "%s", name);
    const char* owner_name = owner == TL_OWNER_SCENE ? TR("Cena") : s->objects[owner].name;
    // The part of the path between the owner and the value: modifier, material, node
    char mid[160] = "";
    if (strncmp(path, "modifiers[\"", 11) == 0) {
        char mn[TL_MOD_NAME_LEN];
        if (read_quoted(path + 11, mn, sizeof mn)) snprintf(mid, sizeof mid, "%s > ", mn);
    } else if (strncmp(path, MAT_PREFIX, strlen(MAT_PREFIX)) == 0 || strncmp(path, WORLD_TREE, strlen(WORLD_TREE)) == 0) {
        const char* n = strstr(path, "nodes[\"");
        char nn[96] = "";
        if (n) read_quoted(n + 7, nn, sizeof nn);
        if (strncmp(path, MAT_PREFIX, strlen(MAT_PREFIX)) == 0) {
            int slot = atoi(path + strlen(MAT_PREFIX));
            const Object* o = &s->objects[owner];
            int mi = slot >= 0 && slot < o->slot_count && slot < TL_MAX_SLOTS ? o->mat_slots[slot] : -1;
            snprintf(mid, sizeof mid, "%s > %s > ", mi >= 0 && mi < s->material_count ? s->materials[mi].name : "?", nn);
        } else {
            snprintf(mid, sizeof mid, "%s > %s > ", s->world.name[0] ? s->world.name : "World", nn);
        }
    }
    snprintf(out, (size_t)cap, "%s > %s%s", owner_name, mid, what);
    return true;
}

// ---------------------------------------------------------------------------
// The scene's action
// ---------------------------------------------------------------------------

Action* animprop_scene_action(Scene* s, bool create) {
    Action* a = scene_action(s, s->scene_anim_action);
    if (a || !create) return a;
    int ai = scene_add_action(s, "SceneAction");
    if (ai < 0) return NULL;
    s->scene_anim_action = ai;
    return scene_action(s, ai);
}

void animprop_evaluate_scene(Scene* s, float frame) {
    const Action* a = scene_action_c(s, s->scene_anim_action);
    if (!a) return;
    for (int c = 0; c < a->curve_count; c++) {
        const FCurve* cu = &a->curves[c];
        if (cu->channel != CH_PROP || cu->mute || cu->count == 0) continue;
        AnimPropRef r;
        if (!animprop_resolve(s, TL_OWNER_SCENE, cu->prop, &r)) continue;
        animprop_set(s, &r, s->anim_stepped ? fcurve_eval_stepped(cu, frame) : fcurve_eval(cu, frame));
    }
}

// ---------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------

FCurve* animprop_curve(Scene* s, int owner, const char* path, int layer, bool create) {
    Action* a;
    if (owner == TL_OWNER_SCENE) a = animprop_scene_action(s, create);
    else if (owner >= 0 && owner < s->object_count) a = anim_object_action(s, owner, layer, create);
    else return NULL;
    if (!a) return NULL;
    return create ? action_ensure_curve(a, "", CH_PROP, path) : action_find_curve(a, "", CH_PROP, path);
}

static Action* owner_action(Scene* s, int owner, int layer) {
    if (owner == TL_OWNER_SCENE) return animprop_scene_action(s, false);
    if (owner < 0 || owner >= s->object_count) return NULL;
    return anim_object_action(s, owner, layer, false);
}

int animprop_key(Scene* s, int owner, const char* path, int count, int elem, float frame, int layer) {
    if (owner != TL_OWNER_SCENE && (layer < 0 || layer >= s->layer_count || s->layers[layer].lock)) return -1;
    int n = 0;
    for (int k = 0; k < (count > 1 ? count : 1); k++) {
        if (elem >= 0 && k != elem) continue;
        char ep[TL_CURVE_PROP_LEN];
        if (count > 1) snprintf(ep, sizeof ep, "%s[%d]", path, k);
        else snprintf(ep, sizeof ep, "%s", path);
        AnimPropRef r;
        if (!animprop_resolve(s, owner, ep, &r)) continue;
        FCurve* c = animprop_curve(s, owner, ep, layer, true);
        if (!c || c->lock) continue;
        float v = animprop_get(&r);
        int ki = fcurve_insert_ex(c, frame, v, animprop_discrete(&r) ? INTERP_CONSTANT : INTERP_BEZIER, KEYTYPE_KEYFRAME);
        if (ki >= 0 && animprop_discrete(&r)) c->keys[ki].interp = INTERP_CONSTANT;
        if (ki >= 0) n++;
    }
    Action* a = owner_action(s, owner, layer);
    if (a) action_touch(a);
    return n;
}

int animprop_unkey(Scene* s, int owner, const char* path, int count, int elem, float frame, int layer) {
    Action* a = owner_action(s, owner, layer);
    if (!a) return 0;
    int n = 0;
    for (int k = 0; k < (count > 1 ? count : 1); k++) {
        if (elem >= 0 && k != elem) continue;
        char ep[TL_CURVE_PROP_LEN];
        if (count > 1) snprintf(ep, sizeof ep, "%s[%d]", path, k);
        else snprintf(ep, sizeof ep, "%s", path);
        FCurve* c = action_find_curve(a, "", CH_PROP, ep);
        if (!c || c->lock) continue;
        int ki = fcurve_find_key(c, frame);
        if (ki < 0) continue;
        fcurve_delete_key(c, ki);
        n++;
    }
    action_remove_empty_curves(a);
    action_touch(a);
    return n;
}

int animprop_clear(Scene* s, int owner, const char* path, int count, int elem, int layer) {
    Action* a = owner_action(s, owner, layer);
    if (!a) return 0;
    int n = 0;
    for (int k = 0; k < (count > 1 ? count : 1); k++) {
        if (elem >= 0 && k != elem) continue;
        char ep[TL_CURVE_PROP_LEN];
        if (count > 1) snprintf(ep, sizeof ep, "%s[%d]", path, k);
        else snprintf(ep, sizeof ep, "%s", path);
        int ci = action_curve_index(a, "", CH_PROP, ep);
        if (ci < 0 || a->curves[ci].lock) continue;
        action_remove_curve(a, ci);
        n++;
    }
    action_touch(a);
    return n;
}

int animprop_state(const Scene* s, int owner, const char* path, int count, int elem, float frame, int layer) {
    int st = 0;
    const Action* a;
    if (owner == TL_OWNER_SCENE) a = scene_action_c(s, s->scene_anim_action);
    else if (owner >= 0 && owner < s->object_count && layer >= 0 && layer < s->layer_count)
        a = scene_action_c(s, s->objects[owner].layer_action[layer]);
    else return 0;
    for (int k = 0; k < (count > 1 ? count : 1); k++) {
        if (elem >= 0 && k != elem) continue;
        char ep[TL_CURVE_PROP_LEN];
        if (count > 1) snprintf(ep, sizeof ep, "%s[%d]", path, k);
        else snprintf(ep, sizeof ep, "%s", path);
        const FCurve* c = a ? action_find_curve_c(a, "", CH_PROP, ep) : NULL;
        if (c && c->count) {
            st |= APS_ANIMATED;
            if (fcurve_find_key(c, frame) >= 0) st |= APS_KEYED;
        }
        if (rig_driver_find(s, owner, "", CH_PROP, ep) >= 0) st |= APS_DRIVEN;
    }
    return st;
}

static bool swap_prefix(char* path, size_t cap, const char* from, const char* to) {
    size_t fl = strlen(from);
    if (strncmp(path, from, fl) != 0) return false;
    char tmp[TL_CURVE_PROP_LEN * 2];
    snprintf(tmp, sizeof tmp, "%s%s", to, path + fl);
    if (strlen(tmp) >= cap) return false;
    snprintf(path, cap, "%s", tmp);
    return true;
}

void animprop_rename_prefix(Scene* s, int owner, const char* from, const char* to) {
    if (!from[0] || strcmp(from, to) == 0) return;
    bool any = false;
    if (owner >= 0 && owner < s->object_count)
        for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) {
            Action* a = scene_action(s, s->objects[owner].layer_action[l]);
            for (int c = 0; a && c < a->curve_count; c++)
                if (a->curves[c].channel == CH_PROP && !a->curves[c].bone[0] && swap_prefix(a->curves[c].prop, sizeof a->curves[c].prop, from, to))
                    any = true;
            if (a) action_touch(a);
        }
    if (owner == TL_OWNER_SCENE) { // the scene's own curves (World, Texture Graphs, render settings)
        Action* a = animprop_scene_action(s, false);
        for (int c = 0; a && c < a->curve_count; c++)
            if (a->curves[c].channel == CH_PROP && swap_prefix(a->curves[c].prop, sizeof a->curves[c].prop, from, to)) any = true;
        if (a) action_touch(a);
    }
    for (int d = 0; d < s->rig.driver_count; d++) {
        Driver* dr = &s->rig.drivers[d];
        if (dr->object == owner && dr->channel == CH_PROP && !dr->bone[0] && swap_prefix(dr->prop, sizeof dr->prop, from, to)) any = true;
        for (int v = 0; v < dr->var_count; v++)
            for (int t = 0; t < 2; t++) {
                DriverTarget* tg = &dr->vars[v].t[t];
                if (tg->object == owner && tg->channel == CH_PROP && !tg->bone[0] && swap_prefix(tg->prop, sizeof tg->prop, from, to))
                    any = true;
            }
    }
    if (any) rig_touch(s);
}

// ---------------------------------------------------------------------------
// .blend
// ---------------------------------------------------------------------------

int animprop_id_of(int owner, const char* path, int* slot, const char** rel) {
    *slot = -1;
    *rel = path;
    if (owner == TL_OWNER_SCENE) {
        if (strncmp(path, WORLD_TREE, strlen(WORLD_TREE)) == 0) {
            *rel = path + strlen(WORLD_TREE);
            return AID_WORLD;
        }
        return AID_SCENE;
    }
    if (strncmp(path, "data.", 5) == 0) {
        *rel = path + 5;
        return AID_DATA;
    }
    if (strncmp(path, MAT_PREFIX, strlen(MAT_PREFIX)) == 0) {
        char* end = NULL;
        long k = strtol(path + strlen(MAT_PREFIX), &end, 10);
        if (end && *end == ']' && strncmp(end + 1, MAT_TREE, strlen(MAT_TREE)) == 0) {
            *slot = (int)k;
            *rel = end + 1 + strlen(MAT_TREE);
            return AID_MATERIAL;
        }
    }
    return AID_OBJECT;
}
