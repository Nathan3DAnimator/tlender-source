// Which two-tone icon each modeling and topology operation shows (modeling_icons.h).
#include "modeling_icons.h"

#include "app_hs.h"

static const IconId OPS[HSOP_COUNT] = {
    [HSOP_BEVEL] = ICON_HS_BEVEL,
    [HSOP_INSET] = ICON_HS_INSET,
    [HSOP_LOOPCUT] = ICON_HS_LOOPCUT,
    [HSOP_RING_CONNECT] = ICON_MT_RING_CONNECT,
    [HSOP_BRIDGE] = ICON_HS_BRIDGE,
    [HSOP_FILL] = ICON_MT_FILL,
    [HSOP_GRID_FILL] = ICON_HS_GRIDFILL,
    [HSOP_DISSOLVE_VERTS] = ICON_MT_DISSOLVE_VERTS,
    [HSOP_DISSOLVE_EDGES] = ICON_MT_DISSOLVE_EDGES,
    [HSOP_DISSOLVE_FACES] = ICON_MT_DISSOLVE_FACES,
    [HSOP_DISSOLVE_LIMITED] = ICON_HS_DISSOLVE,
    [HSOP_CONNECT] = ICON_MT_VERT_CONNECT,
    [HSOP_SPLIT] = ICON_MT_SPLIT,
    [HSOP_DUPLICATE] = ICON_DUPLICATE,
    [HSOP_EXTRUDE_NORMALS] = ICON_MT_EXTRUDE_NORMALS,
    [HSOP_EXTRUDE_INDIV] = ICON_MT_EXTRUDE_INDIV,
    [HSOP_SHRINK_FATTEN] = ICON_HS_SHRINK,
    [HSOP_SPIN] = ICON_HS_SPIN,
    [HSOP_POKE] = ICON_HS_POKE,
    [HSOP_TRIANGULATE] = ICON_MT_TRIANGULATE,
    [HSOP_TRIS_TO_QUADS] = ICON_MT_TRIS_TO_QUADS,
    [HSOP_SUBDIVIDE] = ICON_HS_SUBDIV,
    [HSOP_CREASE] = ICON_HS_CREASE,
    [HSOP_BWEIGHT] = ICON_MT_BEVEL_WEIGHT,
    [HSOP_LT_CIRCLE] = ICON_HS_CIRCLE,
    [HSOP_LT_RELAX] = ICON_MT_LT_RELAX,
    [HSOP_LT_SPACE] = ICON_MT_LT_SPACE,
    [HSOP_LT_FLATTEN] = ICON_MT_LT_FLATTEN,
    [HSOP_EDGE_FLOW] = ICON_MT_EDGE_FLOW,
    [HSOP_EDGE_SLIDE] = ICON_HS_SLIDE,
    [HSOP_VERT_SLIDE] = ICON_MT_VERT_SLIDE,
    [HSOP_KNIFE] = ICON_HS_KNIFE,
    [HSOP_BISECT] = ICON_HS_BISECT,
    [HSOP_NORMALS] = ICON_MT_RECALC_OUT,
    [HSOP_FLIP] = ICON_MT_FLIP_NORMALS,
    [HSOP_RIP] = ICON_HS_RIP,
    [HSOP_OFFSET_LOOP] = ICON_MT_OFFSET_LOOP,
    [HSOP_SMOOTH] = ICON_MT_SMOOTH,
    [HSOP_RANDOMIZE] = ICON_MT_RANDOMIZE,
    [HSOP_PUSH_PULL] = ICON_MT_PUSH_PULL,
    [HSOP_TO_SPHERE] = ICON_MT_TO_SPHERE,
    [HSOP_SHEAR] = ICON_MT_SHEAR,
    // the new tools of the modeling review (MR-C cuts and topology, MR-D chamfers)
    [HSOP_MULTICUT] = ICON_MT_MULTICUT,
    [HSOP_INSERT_LOOP] = ICON_HS_LOOPCUT,
    [HSOP_CLOSE_HOLE] = ICON_MT_CLOSE_HOLE,
    [HSOP_STITCH] = ICON_MT_STITCH,
    [HSOP_MT_CONNECT] = ICON_MT_CONNECT,
    [HSOP_SMART_EXTRUDE] = ICON_MT_SMART_EXTRUDE,
    [HSOP_UNBEVEL] = ICON_MT_UNBEVEL,
    [HSOP_REBEVEL] = ICON_MT_FILLET,
};

IconId icon_hs_op(int op) { return op > HSOP_NONE && op < HSOP_COUNT ? OPS[op] : ICON_NONE; }

IconId icon_hs_modal(int modal) {
    switch (modal) {
    case HSM_BEVEL: return ICON_HS_BEVEL;
    case HSM_REBEVEL: return ICON_MT_FILLET;
    case HSM_PRESS_PULL: return ICON_MT_PRESS_PULL;
    case HSM_INSET: return ICON_HS_INSET;
    case HSM_LOOPCUT: case HSM_LOOPSLIDE: return ICON_HS_LOOPCUT;
    case HSM_KNIFE: return ICON_HS_KNIFE;
    case HSM_EDGE_SLIDE: return ICON_HS_SLIDE;
    case HSM_VERT_SLIDE: return ICON_MT_VERT_SLIDE;
    case HSM_CREASE: return ICON_HS_CREASE;
    case HSM_BWEIGHT: return ICON_MT_BEVEL_WEIGHT;
    case HSM_SHRINK: return ICON_HS_SHRINK;
    case HSM_OFFSET_LOOP: return ICON_MT_OFFSET_LOOP;
    case HSM_SPIN: return ICON_HS_SPIN;
    default: return ICON_NONE;
    }
}

static const ModelingIcon LIST[] = {
    { ICON_VERTEX_SEL, "Vértices" }, { ICON_EDGE_SEL, "Arestas" }, { ICON_FACE_SEL, "Faces" },
    // extrude, inset, bevel, crease
    { ICON_TOOL_EXTRUDE, "Extrudar região" }, { ICON_MT_EXTRUDE_NORMALS, "Extrudar normais" },
    { ICON_MT_EXTRUDE_INDIV, "Extrudar individual" }, { ICON_MT_EXTRUDE_CURSOR, "Extrudar até o cursor" },
    { ICON_MT_EXTRUDE_VERTS, "Extrudar vértices" }, { ICON_HS_INSET, "Inset" }, { ICON_HS_BEVEL, "Bevel" },
    { ICON_MT_BEVEL_VERTS, "Bevel dos vértices" }, { ICON_MT_BEVEL_WEIGHT, "Peso de bevel" }, { ICON_HS_CREASE, "Crease" },
    // loops, cuts, faces
    { ICON_HS_LOOPCUT, "Loop Cut" }, { ICON_MT_OFFSET_LOOP, "Loop deslocado" }, { ICON_MT_RING_CONNECT, "Subdividir anel" },
    { ICON_MT_VERT_CONNECT, "Conectar vértices (J)" }, { ICON_HS_KNIFE, "Faca" }, { ICON_HS_BISECT, "Bisseção" },
    { ICON_MT_POLYBUILD, "Poly Build" }, { ICON_HS_SPIN, "Spin" }, { ICON_HS_BRIDGE, "Bridge" }, { ICON_HS_GRIDFILL, "Grid Fill" },
    { ICON_MT_FILL, "Preencher (F)" }, { ICON_HS_POKE, "Poke" }, { ICON_MT_TRIANGULATE, "Triangular" },
    { ICON_MT_TRIS_TO_QUADS, "Tris em quads" }, { ICON_HS_SUBDIV, "Subdividir" }, { ICON_MT_SPLIT, "Split (Y)" },
    { ICON_MT_DISSOLVE_VERTS, "Dissolver vértices" }, { ICON_MT_DISSOLVE_EDGES, "Dissolver arestas" },
    { ICON_MT_DISSOLVE_FACES, "Dissolver faces" }, { ICON_HS_DISSOLVE, "Dissolver limitado" },
    // LoopTools, smoothing, moving vertices
    { ICON_HS_CIRCLE, "LT: círculo" }, { ICON_MT_LT_RELAX, "LT: relaxar" }, { ICON_MT_LT_SPACE, "LT: espaçar" },
    { ICON_MT_LT_FLATTEN, "LT: achatar" }, { ICON_MT_EDGE_FLOW, "Fluxo das arestas" }, { ICON_MT_SMOOTH, "Suavizar" },
    { ICON_MT_RANDOMIZE, "Aleatorizar" }, { ICON_HS_SLIDE, "Deslizar arestas" }, { ICON_MT_VERT_SLIDE, "Deslizar vértice" },
    { ICON_HS_SHRINK, "Encolher / inflar" }, { ICON_MT_PUSH_PULL, "Empurrar / puxar" }, { ICON_MT_SHEAR, "Cisalhar" },
    { ICON_MT_TO_SPHERE, "Para esfera" }, { ICON_HS_RIP, "Rasgar região" }, { ICON_MT_RIP_EDGE, "Rasgar aresta" },
    // normals, shading, marks, separate
    { ICON_MT_NORMALS, "Normais" }, { ICON_MT_FLIP_NORMALS, "Inverter normais" }, { ICON_MT_RECALC_OUT, "Normais p/ fora" },
    { ICON_MT_RECALC_IN, "Normais p/ dentro" }, { ICON_MT_FACE_STRENGTH, "Força da face" },
    { ICON_MT_SHADE_SMOOTH, "Sombra suave" }, { ICON_MT_SHADE_FLAT, "Sombra plana" }, { ICON_MT_SEAM, "Marcar seam" },
    { ICON_MT_SEAM_CLEAR, "Limpar seam" }, { ICON_MT_SHARP, "Marcar viva" }, { ICON_MT_SHARP_CLEAR, "Limpar viva" },
    { ICON_MT_SEP_SELECTED, "Separar seleção" }, { ICON_MT_SEP_MATERIAL, "Separar material" },
    { ICON_MT_SEP_LOOSE, "Separar soltas" },
    // selecting
    { ICON_MT_SEL_MORE, "Aumentar seleção" }, { ICON_MT_SEL_LESS, "Diminuir seleção" }, { ICON_MT_SEL_LINKED, "Ligados" },
    { ICON_MT_SEL_SHARP, "Arestas vivas" }, { ICON_MT_SEL_FLAT, "Faces planas" }, { ICON_MT_SEL_CHECKER, "Alternados" },
    { ICON_MT_SEL_SIMILAR, "Semelhantes" }, { ICON_MT_SEL_LOOP, "Edge loop" }, { ICON_MT_SEL_RING, "Edge ring" },
    { ICON_MT_SEL_REGION, "Região do loop" }, { ICON_MT_SEL_BOUNDARY, "Loop da borda" },
    // merge and join
    { ICON_MERGE, "Mesclar (menu)" }, { ICON_MT_MERGE_CENTER, "No centro" }, { ICON_MT_MERGE_CURSOR, "No cursor" },
    { ICON_MT_MERGE_COLLAPSE, "Colapsar" }, { ICON_MT_MERGE_FIRST, "No primeiro" }, { ICON_MT_MERGE_LAST, "No último" },
    { ICON_MT_MERGE_DISTANCE, "Por distância" }, { ICON_MT_MERGE_DIST_LIVE, "Distância interativa" },
    { ICON_MT_TARGET_WELD, "Solda no alvo" }, { ICON_AUTOMERGE, "Auto Merge" }, { ICON_MT_JOIN, "Unir objetos" },
    { ICON_MT_MERGE_MESHES, "Mesclar malhas" }, { ICON_HS_SNAP, "Encaixe" },
    // booleans and quick modifiers
    { ICON_MT_BOOL_DIFF, "Bool: diferença" }, { ICON_MT_BOOL_UNION, "Bool: união" }, { ICON_MT_BOOL_INTERSECT, "Bool: interseção" },
    { ICON_MT_BOOL_SLICE, "Bool: fatiar" }, { ICON_MT_BOXCUT, "Corte desenhado" }, { ICON_MT_MOD_MIRROR, "Mod. Mirror" },
    { ICON_MT_MOD_BEVEL, "Mod. Bevel" }, { ICON_MT_MOD_SOLIDIFY, "Mod. Solidify" }, { ICON_MT_MOD_ARRAY, "Mod. Array" },
    { ICON_MT_MOD_SUBSURF, "Mod. Subsurf" }, { ICON_MT_MOD_WNORMAL, "Mod. Weighted Normal" },
    // retopology
    { ICON_RT_DRAW, "Desenhar quads" }, { ICON_RT_STRIPS, "Faixas" }, { ICON_RT_CONTOURS, "Contornos" }, { ICON_RT_STROKES, "Traços" },
    { ICON_RT_TWEAK, "Ajustar" }, { ICON_RT_RELAX, "Relaxar (pincel)" }, { ICON_RT_GUIDE, "Guias" }, { ICON_RT_PATCH, "Remendo" },
    { ICON_RT_AUTO, "Retopo automática" }, { ICON_RT_PROJECT, "Projetar" }, { ICON_RT_RELAX_SEL, "Relaxar a seleção" },
    { ICON_RT_MIRROR, "Espelho X (retopo)" },
    // primitives
    { ICON_PRIM_PLANE, "Plano" }, { ICON_PRIM_CUBE, "Cubo" }, { ICON_PRIM_UVSPHERE, "Esfera UV" }, { ICON_PRIM_ICOSPHERE, "Icosfera" },
    { ICON_PRIM_CYLINDER, "Cilindro" }, { ICON_PRIM_CONE, "Cone" }, { ICON_PRIM_TORUS, "Toro" },
    // the new tools of the modeling review (MR-C, MR-D)
    { ICON_MT_MULTICUT, "Multi-Cut" }, { ICON_MT_CLOSE_HOLE, "Fechar furo" }, { ICON_MT_STITCH, "Costurar bordas" },
    { ICON_MT_CONNECT, "Connect" }, { ICON_MT_SMART_EXTRUDE, "Smart Extrude" }, { ICON_MT_QUAD_CHAMFER, "Quad Chamfer" },
    { ICON_MT_UNBEVEL, "Desfazer bevel" }, { ICON_MT_FILLET, "Chanfro ↔ filete" }, { ICON_MT_PRESS_PULL, "Press Pull" },
    { ICON_MT_FALLOFF_LINEAR, "Falloff linear" }, { ICON_MT_FALLOFF_RADIAL, "Falloff radial" }, { ICON_MT_TWIST, "Twist" },
    { ICON_MT_TAPER, "Taper" }, { ICON_MT_ACTION_CENTER, "Centro da ação" }, { ICON_MT_PIE, "Menu de pizza" },
};

int modeling_icons(const ModelingIcon** list) {
    *list = LIST;
    return (int)(sizeof LIST / sizeof LIST[0]);
}
