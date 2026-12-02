#include "modifier_types.h"

#include <string.h>

#include "i18n.h"
#include "modifier.h"

static const ModifierTypeInfo MODIFIER_TYPES[MOD_TYPE_COUNT] = {
    [MOD_MESH_SEQUENCE_CACHE] = { "MESH_SEQUENCE_CACHE", N_("Mesh Sequence Cache"), MODG_EDIT, ICON_FILM,
                                  N_("Lê a malha de um cache Alembic a cada quadro"), "MeshSequenceCache", true },
    [MOD_ARRAY] = { "ARRAY", N_("Array"), MODG_GENERATE, ICON_MT_MOD_ARRAY,
                    N_("Repete a malha em cópias deslocadas (contagem ou comprimento)"), "Array", false },
    [MOD_BEVEL] = { "BEVEL", N_("Bevel"), MODG_GENERATE, ICON_MT_MOD_BEVEL,
                    N_("Chanfra as arestas vivas sem mudar a malha (largura, segmentos, perfil)"), "Bevel", false },
    [MOD_BOOLEAN] = { "BOOLEAN", N_("Boolean"), MODG_GENERATE, ICON_MODIFIER,
                      N_("Corta, une ou intersecta a malha com outro objeto"), "Boolean", false },
    [MOD_MIRROR] = { "MIRROR", N_("Mirror"), MODG_GENERATE, ICON_MT_MOD_MIRROR,
                     N_("Espelha a malha nos eixos do objeto (ou de outro objeto)"), "Mirror", false },
    [MOD_SCREW] = { "SCREW", N_("Screw"), MODG_GENERATE, ICON_MODIFIER,
                    N_("Gira o perfil em volta de um eixo (torno, molas)"), "Screw", false },
    [MOD_SOLIDIFY] = { "SOLIDIFY", N_("Solidify"), MODG_GENERATE, ICON_MT_MOD_SOLIDIFY,
                       N_("Dá espessura à superfície"), "Solidify", false },
    [MOD_SUBSURF] = { "SUBSURF", N_("Subdivision Surface"), MODG_GENERATE, ICON_MT_MOD_SUBSURF,
                      N_("Subdivide e suaviza a malha (Catmull-Clark, com vincos)"), "Subdivision", false },
    [MOD_TRIANGULATE] = { "TRIANGULATE", N_("Triangulate"), MODG_GENERATE, ICON_MODIFIER,
                          N_("Divide as faces em triângulos"), "Triangulate", false },
    [MOD_WELD] = { "WELD", N_("Weld"), MODG_GENERATE, ICON_MODIFIER,
                   N_("Junta os vértices mais próximos que a distância"), "Weld", false },
    [MOD_ARMATURE] = { "ARMATURE", N_("Armature"), MODG_DEFORM, ICON_ARMATURE,
                       N_("Deforma a malha pelos ossos de uma armature (grupos de vértices)"), "Armature", true },
    [MOD_DISPLACE] = { "DISPLACE", N_("Displace"), MODG_DEFORM, ICON_MODIFIER,
                       N_("Desloca os vértices (na normal ou num eixo)"), "Displace", false },
    [MOD_WEIGHTED_NORMAL] = { "WEIGHTED_NORMAL", N_("Weighted Normal"), MODG_NORMALS, ICON_MT_MOD_WNORMAL,
                              N_("Normais ponderadas pela área das faces e pelos ângulos (modelagem hard surface)"),
                              "WeightedNormal", true },
    [MOD_PARTICLE_SYSTEM] = { "PARTICLE_SYSTEM", N_("Particle System"), MODG_PHYSICS, ICON_PARTICLES,
                              N_("Emite partículas da malha (aba Partículas)"), "ParticleSystem", false },
    [MOD_COLLISION] = { "COLLISION", N_("Collision"), MODG_PHYSICS, ICON_MODIFIER,
                        N_("As partículas colidem com a malha (aba Física)"), "Collision", true },
    [MOD_GRANULAR_TERRAIN] = { "GRANULAR_TERRAIN", N_("Deformable Terrain"), MODG_PHYSICS, ICON_MODIFIER,
                               N_("Areia, terra, lama ou neve que afunda e se espalha onde algo toca (aba Física)"),
                               "DeformableTerrain", true },
    [MOD_LIQUID] = { "LIQUID", N_("Liquid"), MODG_PHYSICS, ICON_LIQUID,
                     N_("Domínio, emissor ou colisor de uma simulação de líquido (aba Física)"), "Liquid", true },
    [MOD_CLOTH] = { "CLOTH", N_("Cloth"), MODG_PHYSICS, ICON_CLOTH, N_("Simula a malha como tecido (aba Física)"), "Cloth", false },
    [MOD_SOFTBODY] = { "SOFT_BODY", N_("Soft Body"), MODG_PHYSICS, ICON_SOFTBODY,
                       N_("Simula a malha como corpo macio: gelatina, borracha, carne (aba Física)"), "Softbody", false },
    [MOD_ROPE] = { "ROPE", N_("Rope"), MODG_PHYSICS, ICON_ROPE,
                   N_("Simula as arestas soltas como cordas, cabos ou mangueiras (aba Física)"), "Rope", false },
    [MOD_GRASS] = { "GRASS", N_("Grass Field"), MODG_PHYSICS, ICON_GRASS_FIELD,
                    N_("Grama densa feita na GPU sobre a malha: vento, objetos que passam, LOD (aba Física)"), "GrassField", true },
    [MOD_TISSUE] = { "TL_TISSUE", N_("Muscles & Fat"), MODG_DEFORM, ICON_ARMATURE,
                     N_("Músculos que incham ao flexionar e gordura que balança, pelos ossos da armature (depois do Armature)"),
                     "MusclesFat", true },
    [MOD_BURN] = { "BURN", N_("Burn"), MODG_PHYSICS, ICON_BURN,
                   N_("Uma frente de fogo percorre a superfície: carboniza ou consome como papel (aba Física)"), "Burn", true },
    [MOD_WET_LAYER] = { "WET_LAYER", N_("Wet Layer"), MODG_PHYSICS, ICON_WET_LAYER,
                        N_("Um material de molhado por cima dos materiais onde a superfície está molhada, secando com o tempo"),
                        "WetLayer", true },
    [MOD_MASK] = { "MASK", N_("Mask"), MODG_GENERATE, ICON_MODIFIER,
                   N_("Mostra só os vértices de um grupo de vértices (ou dos ossos selecionados)"), "Mask", false },
    [MOD_SURFACE_DEFORM] = { "SURFACE_DEFORM", N_("Surface Deform"), MODG_DEFORM, ICON_MODIFIER,
                             N_("A malha segue a superfície de outro objeto (roupas sobre o corpo)"), "SurfaceDeform", false },
    [MOD_MESH_DEFORM] = { "MESH_DEFORM", N_("Mesh Deform"), MODG_DEFORM, ICON_MODIFIER,
                          N_("Uma gaiola fechada deforma a malha que está dentro dela"), "MeshDeform", false },
    [MOD_VOXEL_FLUID] = { "TL_VOXEL_FLUID", N_("Voxel Fluid"), MODG_PHYSICS, ICON_VOX_LIQUID,
                          N_("Líquidos e gases em blocos, como no Minecraft: domínio, fonte ou obstáculo (aba Física)"),
                          "VoxelFluid", true },
    [MOD_DECIMATE] = { "DECIMATE", N_("Decimate"), MODG_GENERATE, ICON_MODIFIER,
                       N_("Reduz o número de faces mantendo a forma (colapso, desfazer subdivisão ou planar)"), "Decimate", false },
    [MOD_REMESH] = { "REMESH", N_("Remesh"), MODG_GENERATE, ICON_MODIFIER,
                     N_("Refaz a malha em quads sobre o volume (voxel, blocos ou suave)"), "Remesh", false },
    [MOD_SHRINKWRAP] = { "SHRINKWRAP", N_("Shrinkwrap"), MODG_DEFORM, ICON_MODIFIER,
                         N_("Encosta os vértices na superfície de outro objeto"), "Shrinkwrap", false },
    [MOD_LATTICE] = { "LATTICE", N_("Lattice"), MODG_DEFORM, ICON_MODIFIER,
                      N_("Deforma a malha por uma gaiola de pontos de controle (objeto Lattice)"), "Lattice", false },
    // Plan item I21: the studio deformers (ids of our own, "TL_": Blender has no modifier of the same behavior)
    [MOD_NONLINEAR] = { "TL_NONLINEAR", N_("Nonlinear"), MODG_DEFORM, ICON_MODIFIER,
                        N_("Curva, torce, afunila, esmaga e estica ou ondula a malha ao longo de um eixo"), "Nonlinear", false },
    [MOD_CLUSTER] = { "TL_CLUSTER", N_("Cluster"), MODG_DEFORM, ICON_MODIFIER,
                      N_("Os vértices de um grupo seguem uma alça (outro objeto) pelo peso de cada um"), "Cluster", false },
    [MOD_SOFT_MOD] = { "TL_SOFT_MOD", N_("Soft Mod"), MODG_DEFORM, ICON_MODIFIER,
                       N_("Uma alça puxa a malha em volta de um centro, com a força caindo até o raio"), "SoftMod", false },
    [MOD_DELTA_MUSH] = { "TL_DELTA_MUSH", N_("Delta Mush"), MODG_DEFORM, ICON_MODIFIER,
                         N_("Suaviza a deformação dos modificadores de cima e devolve o detalhe da malha em repouso"), "DeltaMush", false },
    [MOD_WIRE] = { "TL_WIRE", N_("Wire"), MODG_DEFORM, ICON_MODIFIER,
                   N_("Uma curva puxa a malha perto dela (sobrancelhas, lábios, pregas)"), "Wire", false },
    [MOD_SPLINE_WRAP] = { "TL_SPLINE_WRAP", N_("Spline Wrap"), MODG_DEFORM, ICON_MODIFIER,
                          N_("Dobra o objeto ao longo de uma curva: um eixo dele segue a curva"), "SplineWrap", false },
    [MOD_GEOMETRY_NODES] = { "NODES", N_("Geometry Nodes"), MODG_GENERATE, ICON_MODIFIER,
                             N_("Uma árvore de nodes de geometria cria ou muda a malha (grupos de nodes do tipo Geometria)"), "GeometryNodes", false },
    [MOD_TENSION] = { "TL_TENSION", N_("Tension"), MODG_EDIT, ICON_MODIFIER,
                      N_("Grava como atributos o quanto a malha encolhe ou estica em relação ao repouso (rugas e desgaste pelo shader)"), "Tension", false },
    [MOD_EDGE_SPLIT] = { "EDGE_SPLIT", N_("Edge Split"), MODG_GENERATE, ICON_MODIFIER,
                         N_("Separa a malha nas arestas vivas (pelo ângulo e pelas marcadas como afiadas)"), "EdgeSplit", false },
    [MOD_PROXIMITY_WRAP] = { "TL_PROXIMITY_WRAP", N_("Proximity Wrap"), MODG_DEFORM, ICON_MODIFIER,
                             N_("A malha segue a superfície de outra malha pela proximidade, sem pesos"), "ProximityWrap", false },
};

const ModifierTypeInfo* modifier_type_info(int type) {
    return type >= 0 && type < MOD_TYPE_COUNT ? &MODIFIER_TYPES[type] : NULL;
}

int modifier_type_from_id(const char* id) {
    for (int t = 0; id && t < MOD_TYPE_COUNT; t++)
        if (strcmp(MODIFIER_TYPES[t].id, id) == 0) return t;
    return -1;
}

const char* modifier_group_name(int group) {
    static const char* const names[MODG_COUNT] = { N_("Editar"), N_("Gerar"), N_("Deformar"), N_("Normais"), N_("Física") };
    return group >= 0 && group < MODG_COUNT ? names[group] : "?";
}

int modifier_group_types(int group, int* out, int cap) {
    // Table order inside a group: the alphabetical order of Blender's menu
    static const int order[MOD_TYPE_COUNT] = { MOD_MESH_SEQUENCE_CACHE, MOD_TENSION, MOD_ARRAY, MOD_BEVEL, MOD_BOOLEAN, MOD_DECIMATE, MOD_EDGE_SPLIT, MOD_GEOMETRY_NODES, MOD_MIRROR,
                                               MOD_MASK, MOD_REMESH, MOD_SCREW, MOD_SOLIDIFY, MOD_SUBSURF, MOD_TRIANGULATE, MOD_WELD,
                                               MOD_ARMATURE, MOD_CLUSTER, MOD_DELTA_MUSH, MOD_DISPLACE, MOD_LATTICE, MOD_MESH_DEFORM, MOD_NONLINEAR, MOD_PROXIMITY_WRAP, MOD_SHRINKWRAP, MOD_SOFT_MOD, MOD_SPLINE_WRAP, MOD_SURFACE_DEFORM, MOD_TISSUE, MOD_WIRE,
                                               MOD_WEIGHTED_NORMAL,
                                               MOD_CLOTH, MOD_COLLISION, MOD_GRANULAR_TERRAIN, MOD_GRASS, MOD_LIQUID, MOD_PARTICLE_SYSTEM,
                                               MOD_ROPE, MOD_SOFTBODY, MOD_VOXEL_FLUID, MOD_BURN, MOD_WET_LAYER };
    int n = 0;
    for (int k = 0; k < MOD_TYPE_COUNT; k++)
        if (MODIFIER_TYPES[order[k]].group == group && n < cap) out[n++] = order[k];
    return n;
}

bool modifier_type_allowed(int type, const Object* o) { return o && o->type == OBJ_MESH && type >= 0 && type < MOD_TYPE_COUNT; }

// The studio deformers of plan item I21: they only move vertices
static bool studio_deformer(int type) {
    return type == MOD_NONLINEAR || type == MOD_CLUSTER || type == MOD_SOFT_MOD || type == MOD_DELTA_MUSH || type == MOD_WIRE ||
           type == MOD_PROXIMITY_WRAP || type == MOD_SPLINE_WRAP;
}

bool modifier_type_deform_only(int type) {
    return type == MOD_ARMATURE || type == MOD_DISPLACE || type == MOD_TISSUE || type == MOD_SURFACE_DEFORM || type == MOD_MESH_DEFORM ||
           type == MOD_SHRINKWRAP || type == MOD_LATTICE || studio_deformer(type);
}

bool modifier_type_cage(int type) {
    return type == MOD_SUBSURF || type == MOD_MIRROR || type == MOD_ARRAY || type == MOD_SOLIDIFY || type == MOD_DISPLACE ||
           type == MOD_TRIANGULATE || type == MOD_ARMATURE || type == MOD_SURFACE_DEFORM || type == MOD_MESH_DEFORM ||
           type == MOD_SHRINKWRAP || type == MOD_LATTICE || studio_deformer(type);
}

bool modifier_type_selectable(int type) {
    return type == MOD_BEVEL || (modifier_type_deform_only(type) && type != MOD_ARMATURE && type != MOD_TISSUE);
}

bool modifier_type_instanceable(int type) {
    switch (type) {
    case MOD_ARRAY: case MOD_BEVEL: case MOD_BOOLEAN: case MOD_MIRROR: case MOD_SCREW: case MOD_SOLIDIFY: case MOD_SUBSURF:
    case MOD_TRIANGULATE: case MOD_WELD: case MOD_DISPLACE: case MOD_MASK: case MOD_DECIMATE: case MOD_REMESH: case MOD_EDGE_SPLIT:
    case MOD_SHRINKWRAP: case MOD_LATTICE: case MOD_NONLINEAR: case MOD_DELTA_MUSH: case MOD_WIRE: case MOD_SPLINE_WRAP:
    case MOD_GEOMETRY_NODES: case MOD_TENSION:
        return true;
    default: // simulated or bound per object (their state or bind frame is the owner's), or kept in the object
        return false;
    }
}

bool modifier_type_physics(int type) {
    return type == MOD_PARTICLE_SYSTEM || type == MOD_COLLISION || type == MOD_GRANULAR_TERRAIN || type == MOD_LIQUID ||
           type == MOD_GRASS || type == MOD_VOXEL_FLUID;
}

bool modifier_present(int type, const Object* o) {
    if (!o) return false;
    switch (type) {
    case MOD_MESH_SEQUENCE_CACHE: return o->cache_modifier;
    case MOD_ARMATURE: return o->deform_modifier;
    case MOD_COLLISION: return o->collision.use;
    default: return false;
    }
}

bool modifier_present_in(const Scene* s, int type, const Object* o) {
    if (type == MOD_WEIGHTED_NORMAL)
        return o && s && o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].used && s->meshes[o->mesh].wn.on;
    if (s && o && (!MODIFIER_TYPES[type].only_one || type == MOD_GRANULAR_TERRAIN || type == MOD_LIQUID || type == MOD_GRASS || type == MOD_TISSUE ||
                   type == MOD_BURN || type == MOD_WET_LAYER || type == MOD_VOXEL_FLUID))
        return mods_find(s, (int)(o - s->objects), type) >= 0;
    return modifier_present(type, o);
}
