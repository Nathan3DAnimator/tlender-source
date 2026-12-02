// Plan item M2 (`tlender_tests geonodes`): Geometry Nodes. M2a: the GEOMETRY node groups of the scene and the Geometry
// Nodes modifier (geonodes.h): a new group (Group Input -> Group Output) gives the mesh back as it was; nothing linked
// to the output gives an empty mesh; geometry sockets only take geometry; the groups go through the .tlend and the undo
// snapshots and back; renaming a group carries its modifiers along. Included by test_core.c after test_text3d.c.
#include "geonodes.h"
#include "geometry.h"
#include "spreadsheet.h"
#include "mod_mesh.h"

// The two meshes have the same vertices (exactly), faces and corners.
static bool gn_same_mesh(const Mesh* a, const Mesh* b) {
    if (!a || !b || a->vert_count != b->vert_count || a->face_count != b->face_count || a->loop_count != b->loop_count) return false;
    for (uint32_t v = 0; v < a->vert_count; v++)
        if (a->co[v].x != b->co[v].x || a->co[v].y != b->co[v].y || a->co[v].z != b->co[v].z) return false;
    for (uint32_t l = 0; l < a->loop_count; l++)
        if (a->loops[l] != b->loops[l]) return false;
    for (uint32_t f = 0; f < a->face_count; f++)
        if (a->face_start[f] != b->face_start[f] || a->face_size[f] != b->face_size[f]) return false;
    return true;
}

static int gn_find_node(const NodeTree* t, int type) {
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}

static void test_geonodes_m2a(void) {
    printf("M2a: árvore GEOMETRY e modificador Geometry Nodes\n");
    static Scene s, back;
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* base = &s.meshes[s.objects[cube].mesh];
    // the types: Group Input / Group Output with a geometry socket each, Blender's idnames
    const NodeDef* gi = geonode_def(GEO_NODE_GROUP_INPUT);
    const NodeDef* go = geonode_def(GEO_NODE_GROUP_OUTPUT);
    CHECK(gi && go && gi->nout == 1 && go->nin == 1 && gi->out[0].kind == GEOF_GEOMETRY && go->in[0].kind == GEOF_GEOMETRY &&
              strcmp(gi->idname, "NodeGroupInput") == 0 && strcmp(go->idname, "NodeGroupOutput") == 0,
          "Entrada e Saída do grupo com um socket de geometria (idnames do Blender)");
    CHECK(node_def(GEO_NODE_GROUP_INPUT) == gi && geonode_type_supported(GEO_NODE_GROUP_OUTPUT) && !geonode_type_supported(NODE_BSDF_PRINCIPLED),
          "node_def responde pelos tipos de geometria; o Principled não entra na árvore de geometria");
    // a group: Blender's "New" (Group Input -> Group Output)
    int g = geogroup_new(&s, "Geometry Nodes");
    int g2 = geogroup_new(&s, "Geometry Nodes");
    CHECK(g == 0 && g2 == 1 && strcmp(s.geo_groups->items[1].name, "Geometry Nodes.001") == 0, "nomes únicos: \"%s\"",
          g2 >= 0 ? s.geo_groups->items[g2].name : "?");
    NodeTree* t = s.geo_groups->items[g].tree;
    int in_node = gn_find_node(t, GEO_NODE_GROUP_INPUT), out_node = gn_find_node(t, GEO_NODE_GROUP_OUTPUT);
    CHECK(t->node_count == 2 && t->link_count == 1 && nodetree_input_link(t, out_node, 0) >= 0, "árvore nova: Entrada do grupo ligada à Saída");
    // the modifier with that group: the evaluated mesh is the mesh as it was
    int mi = mods_add(&s, cube, MOD_GEOMETRY_NODES);
    snprintf(s.mods.items[mi].nodes.group, sizeof s.mods.items[mi].nodes.group, "%s", s.geo_groups->items[g].name);
    mods_touch(&s);
    Mesh in_copy;
    memset(&in_copy, 0, sizeof in_copy);
    mesh_copy(&in_copy, base);
    scene_evaluate(&s, -1);
    const Mesh* d = object_eval_mesh(&s, &s.objects[cube]);
    CHECK(gn_same_mesh(d, &in_copy), "árvore vazia (entrada ligada à saída) devolve a malha igual (%u vértices, %u faces)", d ? d->vert_count : 0,
          d ? d->face_count : 0);
    Mesh out;
    memset(&out, 0, sizeof out);
    bool changed = geonodes_run(&s, cube, &s.mods.items[mi], base, &out, false, NULL, 0);
    CHECK(!changed, "o estágio diz que nada mudou (a entrada passa como veio)");
    // a geometry socket takes only geometry: Group Input's geometry into a Math node's value is refused
    int math = nodetree_add_node(t, NODE_MATH, 0, 200);
    CHECK(math >= 0 && !nodetree_link(t, in_node, 0, math, 0), "geometria não liga numa entrada de valor");
    nodetree_remove_node(t, math);
    // nothing reaches the output: an empty mesh (as Blender's)
    nodetree_unlink_input(t, out_node, 0);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    CHECK(d && d->vert_count == 0 && d->face_count == 0, "nada ligado à saída: malha vazia (%u vértices)", d ? d->vert_count : 99);
    nodetree_link(t, in_node, 0, out_node, 0);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    CHECK(gn_same_mesh(d, &in_copy), "ligado de novo: a malha volta");
    // a missing group: the input passes through and the panel says why
    snprintf(s.mods.items[mi].nodes.group, sizeof s.mods.items[mi].nodes.group, "Nao existe");
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    CHECK(gn_same_mesh(d, &in_copy) && geonodes_last_error(&s, cube, s.mods.items[mi].name)[0] != 0, "grupo que não existe: a malha passa e o painel avisa");
    snprintf(s.mods.items[mi].nodes.group, sizeof s.mods.items[mi].nodes.group, "%s", s.geo_groups->items[g].name);
    // renaming the group: the modifier follows
    geogroup_rename(&s, g, "Meu grupo");
    CHECK(strcmp(s.mods.items[mi].nodes.group, "Meu grupo") == 0 && geogroup_users(&s, g) == 1, "renomear o grupo leva o modificador junto");
    // the undo snapshots: packed and back
    t = s.geo_groups->items[g].tree;
    t->nodes[out_node].x = 123.0f;
    uint64_t h0 = geotree_hash(t);
    void* pk = geogroups_pack(&s);
    geogroup_remove(&s, g2);
    t->nodes[0].x = 999.0f;
    nodetree_unlink_input(t, out_node, 0);
    geogroups_unpack(&s, pk);
    geogroups_pack_free(pk);
    CHECK(geogroup_count(&s) == 2 && geotree_hash(s.geo_groups->items[0].tree) == h0 && s.geo_groups->items[0].tree->nodes[out_node].x == 123.0f &&
              strcmp(s.geo_groups->items[1].name, "Geometry Nodes.001") == 0,
          "desfazer: os grupos voltam como estavam");
    // the .tlend: save and open keeps the tree and the modifier
    View3D v;
    view3d_init(&v);
    char err[160] = "";
    const char* path = "test_geonodes_m2a.tlend";
    bool saved = scene_save_file(&s, &v, path, err, sizeof err), loaded = saved && scene_load_file(&back, NULL, path, err, sizeof err);
    int bg = loaded ? geogroup_find(&back, "Meu grupo") : -1;
    int bm = loaded ? mods_find(&back, cube, MOD_GEOMETRY_NODES) : -1;
    CHECK(bg >= 0 && geogroup_count(&back) == 2 && geotree_hash(back.geo_groups->items[bg].tree) == h0 &&
              back.geo_groups->items[bg].tree->nodes[gn_find_node(back.geo_groups->items[bg].tree, GEO_NODE_GROUP_INPUT)].type == GEO_NODE_GROUP_INPUT,
          "salvar e abrir mantém a árvore (Entrada do grupo continua de geometria, não do compositor)%s%s", err[0] ? ": " : "", err);
    CHECK(bm >= 0 && strcmp(back.mods.items[bm].nodes.group, "Meu grupo") == 0, "o modificador volta com o grupo");
    if (loaded) {
        scene_evaluate(&back, -1);
        const Mesh* bd = object_eval_mesh(&back, &back.objects[cube]);
        CHECK(gn_same_mesh(bd, &in_copy), "aberto de novo: a malha avaliada é a mesma");
        scene_clear(&back);
    }
    remove(path);
    // removing the group leaves the modifier empty
    geogroup_remove(&s, geogroup_find(&s, "Meu grupo"));
    CHECK(s.mods.items[mi].nodes.group[0] == 0, "apagar o grupo deixa o modificador sem grupo");
    mesh_free(&in_copy);
    scene_clear(&s);
}

// --- M2b: the geometry container ---------------------------------------------------------------------------------

// The text form of a geometry (geometry_write) in a malloc'd string: two geometries are equal when their texts are.
static char* gn_geo_text(const Geometry* g) {
    const char* path = "test_geonodes_geo.txt";
    FILE* f = fopen(path, "wb");
    if (!f) return NULL;
    geometry_write(f, g);
    fclose(f);
    f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* t = malloc((size_t)n + 1);
    if (t) t[fread(t, 1, (size_t)n, f)] = 0;
    fclose(f);
    remove(path);
    return t;
}

typedef struct GnLines {
    const char* p;
} GnLines;
static bool gn_next_line(void* user, char* out, size_t cap) {
    GnLines* r = user;
    if (!*r->p) return false;
    const char* e = strchr(r->p, '\n');
    size_t n = e ? (size_t)(e - r->p) : strlen(r->p);
    if (n >= cap) n = cap - 1;
    memcpy(out, r->p, n);
    out[n] = 0;
    r->p = e ? e + 1 : r->p + strlen(r->p);
    return true;
}

// A geometry with every component and attributes on every domain: a cube mesh, two curves, a point cloud, two
// instances of a triangle and a volume grid.
static Geometry* gn_full_geometry(void) {
    Geometry* g = geometry_new();
    Mesh* m = calloc(1, sizeof *m);
    mesh_reset(m);
    mesh_build_primitive(m, PRIM_CUBE);
    geometry_set_mesh(g, m);
    float* pv = geometry_attr_ensure(g, GEO_COMP_MESH, "idx", GEO_DOMAIN_POINT, GEO_ATTR_FLOAT);
    for (uint32_t v = 0; pv && v < m->vert_count; v++) pv[v] = (float)v;
    int32_t* ev = geometry_attr_ensure(g, GEO_COMP_MESH, "eid", GEO_DOMAIN_EDGE, GEO_ATTR_INT);
    for (uint32_t e = 0; ev && e < m->edge_count; e++) ev[e] = (int32_t)e * 10;
    vec3* fv = geometry_attr_ensure(g, GEO_COMP_MESH, "fn", GEO_DOMAIN_FACE, GEO_ATTR_VEC3);
    for (uint32_t f = 0; fv && f < m->face_count; f++) fv[f] = mesh_face_normal(m, f);
    float* cv = geometry_attr_ensure(g, GEO_COMP_MESH, "cor", GEO_DOMAIN_CORNER, GEO_ATTR_COLOR);
    for (uint32_t l = 0; cv && l < m->loop_count; l++) cv[l * 4] = 1.0f, cv[l * 4 + 1] = 0.5f, cv[l * 4 + 2] = (float)l / 24.0f, cv[l * 4 + 3] = 1.0f;
    uint8_t* bv = geometry_attr_ensure(g, GEO_COMP_MESH, "sel", GEO_DOMAIN_POINT, GEO_ATTR_BOOL);
    if (bv) bv[0] = 1;
    GeoCurves* c = geometry_curves_ensure(g);
    geo_curves_resize(c, 2, 7);
    c->offsets[0] = 0, c->offsets[1] = 3, c->offsets[2] = 7;
    c->cyclic[1] = 1;
    for (uint32_t p = 0; p < 7; p++) c->co[p] = v3((float)p, 0.0f, 1.0f);
    float* tilt = geometry_attr_ensure(g, GEO_COMP_CURVES, "tilt", GEO_DOMAIN_POINT, GEO_ATTR_FLOAT);
    for (uint32_t p = 0; tilt && p < 7; p++) tilt[p] = (float)p;
    int32_t* cid = geometry_attr_ensure(g, GEO_COMP_CURVES, "cid", GEO_DOMAIN_CURVE, GEO_ATTR_INT);
    if (cid) cid[0] = 5, cid[1] = 9;
    GeoPoints* pts = geometry_points_ensure(g);
    geo_points_resize(pts, 4);
    for (uint32_t p = 0; p < 4; p++) pts->co[p] = v3(0.0f, (float)p, 0.0f);
    float* rad = geometry_attr_ensure(g, GEO_COMP_POINTS, "radius", GEO_DOMAIN_POINT, GEO_ATTR_FLOAT);
    for (uint32_t p = 0; rad && p < 4; p++) rad[p] = 0.1f * (float)(p + 1);
    Geometry* tri = geometry_new();
    Mesh* tm = calloc(1, sizeof *tm);
    mesh_reset(tm);
    uint32_t tv[3] = { mesh_add_vert(tm, v3(0, 0, 0)), mesh_add_vert(tm, v3(1, 0, 0)), mesh_add_vert(tm, v3(0, 1, 0)) };
    mesh_add_face(tm, tv, 3);
    mesh_rebuild(tm);
    geometry_set_mesh(tri, tm);
    GeoInstances* in = geometry_instances_ensure(g);
    int r = geo_instances_add_ref(in, tri);
    geo_instances_add(in, r, mat4_translate(v3(10, 0, 0)));
    geo_instances_add(in, r, mat4_translate(v3(0, 10, 0)));
    geometry_unref(tri);
    float* iv = geometry_attr_ensure(g, GEO_COMP_INSTANCES, "peso", GEO_DOMAIN_INSTANCE, GEO_ATTR_FLOAT);
    if (iv) iv[0] = 0.25f, iv[1] = 0.75f;
    GeoVolume* vol = geometry_volume_ensure(g);
    int res[3] = { 2, 3, 4 };
    geo_volume_add_grid(vol, "density", res, v3(-1, -1, -1), v3(1, 1, 1));
    for (int k = 0; k < 24; k++) vol->grids[0].data[k] = (float)k * 0.125f;
    return g;
}

static void test_geonodes_m2b(void) {
    printf("M2b: geometria com atributos por domínio\n");
    Geometry* g = gn_full_geometry();
    const Mesh* m = g->mesh;
    CHECK(geometry_domain_size(g, GEO_COMP_MESH, GEO_DOMAIN_POINT) == 8 && geometry_domain_size(g, GEO_COMP_MESH, GEO_DOMAIN_EDGE) == 12 &&
              geometry_domain_size(g, GEO_COMP_MESH, GEO_DOMAIN_FACE) == 6 && geometry_domain_size(g, GEO_COMP_MESH, GEO_DOMAIN_CORNER) == 24 &&
              geometry_domain_size(g, GEO_COMP_CURVES, GEO_DOMAIN_POINT) == 7 && geometry_domain_size(g, GEO_COMP_CURVES, GEO_DOMAIN_CURVE) == 2 &&
              geometry_domain_size(g, GEO_COMP_POINTS, GEO_DOMAIN_POINT) == 4 && geometry_domain_size(g, GEO_COMP_INSTANCES, GEO_DOMAIN_INSTANCE) == 2 &&
              geometry_domain_size(g, GEO_COMP_MESH, GEO_DOMAIN_CURVE) == 0,
          "tamanhos dos domínios: malha 8/12/6/24, curvas 7/2, pontos 4, instâncias 2");
    // point -> face: the average of the face's corners; face -> point: the average of the 3 faces around a cube corner
    float face[6], fpt[8];
    bool ok = geometry_attr_read(g, GEO_COMP_MESH, "idx", GEO_DOMAIN_FACE, GEO_ATTR_FLOAT, face);
    float worst = 0.0f;
    for (uint32_t f = 0; ok && f < 6; f++) {
        float want = 0.0f;
        for (uint32_t k = 0; k < 4; k++) want += (float)m->loops[m->face_start[f] + k];
        worst = fmaxf(worst, fabsf(face[f] - want * 0.25f));
    }
    CHECK(ok && worst < 1e-5f, "ponto -> face: média dos cantos (erro %.2g)", worst);
    ok = geometry_domain_adapt(g, GEO_COMP_MESH, GEO_DOMAIN_FACE, GEO_DOMAIN_POINT, GEO_ATTR_FLOAT, face, fpt);
    worst = 0.0f;
    for (uint32_t v = 0; ok && v < 8; v++) {
        float want = 0.0f;
        int n = 0;
        for (uint32_t f = 0; f < 6; f++)
            for (uint32_t k = 0; k < 4; k++)
                if (m->loops[m->face_start[f] + k] == v) want += face[f], n++;
        worst = fmaxf(worst, fabsf(fpt[v] - want / (float)(n ? n : 1)));
        if (n != 3) worst = 99.0f;
    }
    CHECK(ok && worst < 1e-5f, "face -> ponto: média das 3 faces do canto do cubo (erro %.2g)", worst);
    // point <-> edge
    float edge[12], pe[8];
    ok = geometry_attr_read(g, GEO_COMP_MESH, "idx", GEO_DOMAIN_EDGE, GEO_ATTR_FLOAT, edge);
    worst = 0.0f;
    for (uint32_t e = 0; ok && e < 12; e++) worst = fmaxf(worst, fabsf(edge[e] - 0.5f * (float)(m->edges[e][0] + m->edges[e][1])));
    CHECK(ok && worst < 1e-5f, "ponto -> aresta: média das duas pontas");
    ok = geometry_attr_read(g, GEO_COMP_MESH, "eid", GEO_DOMAIN_POINT, GEO_ATTR_FLOAT, pe);
    worst = 0.0f;
    for (uint32_t v = 0; ok && v < 8; v++) {
        float want = 0.0f;
        int n = 0;
        for (uint32_t e = 0; e < 12; e++)
            if (m->edges[e][0] == v || m->edges[e][1] == v) want += (float)e * 10.0f, n++;
        worst = fmaxf(worst, fabsf(pe[v] - want / (float)(n ? n : 1)));
    }
    CHECK(ok && worst < 1e-4f, "aresta (inteiro) -> ponto (float): média das 3 arestas");
    // corner <- point is a copy; corner -> face the average
    float corner[24], cf[6];
    ok = geometry_attr_read(g, GEO_COMP_MESH, "idx", GEO_DOMAIN_CORNER, GEO_ATTR_FLOAT, corner);
    bool copy = ok;
    for (uint32_t l = 0; ok && l < 24; l++) copy &= corner[l] == (float)m->loops[l];
    CHECK(copy, "ponto -> canto: o valor do vértice");
    ok = geometry_domain_adapt(g, GEO_COMP_MESH, GEO_DOMAIN_CORNER, GEO_DOMAIN_FACE, GEO_ATTR_FLOAT, corner, cf);
    worst = 0.0f;
    for (uint32_t f = 0; ok && f < 6; f++) worst = fmaxf(worst, fabsf(cf[f] - face[f]));
    CHECK(ok && worst < 1e-5f, "canto -> face: a média, igual a ponto -> face");
    // booleans: a face is selected only when all its points are; a point when any of its faces is
    uint8_t bf[6], bp[8];
    ok = geometry_attr_read(g, GEO_COMP_MESH, "sel", GEO_DOMAIN_FACE, GEO_ATTR_BOOL, bf);
    int on = 0;
    for (int f = 0; ok && f < 6; f++) on += bf[f];
    CHECK(ok && on == 0, "booleano ponto -> face: todos os pontos (um vértice só não liga face nenhuma)");
    uint8_t one_face[6] = { 1, 0, 0, 0, 0, 0 };
    ok = geometry_domain_adapt(g, GEO_COMP_MESH, GEO_DOMAIN_FACE, GEO_DOMAIN_POINT, GEO_ATTR_BOOL, one_face, bp);
    on = 0;
    for (int v = 0; ok && v < 8; v++) on += bp[v];
    CHECK(ok && on == 4, "booleano face -> ponto: qualquer face (4 vértices da face ligada)");
    // types: a vector to a float is the average of its components, a color its luminance
    float fn[6], lum[24];
    ok = geometry_attr_read(g, GEO_COMP_MESH, "fn", GEO_DOMAIN_FACE, GEO_ATTR_FLOAT, fn) &&
         geometry_attr_read(g, GEO_COMP_MESH, "cor", GEO_DOMAIN_CORNER, GEO_ATTR_FLOAT, lum);
    vec3 n0 = mesh_face_normal(m, 0);
    CHECK(ok && fabsf(fn[0] - (n0.x + n0.y + n0.z) / 3.0f) < 1e-6f && fabsf(lum[0] - (0.2126f + 0.7152f * 0.5f)) < 1e-6f,
          "conversões: vetor -> float é a média, cor -> float a luminância");
    // curves: point <-> curve
    float ct[2], tp[7];
    ok = geometry_attr_read(g, GEO_COMP_CURVES, "tilt", GEO_DOMAIN_CURVE, GEO_ATTR_FLOAT, ct) &&
         geometry_attr_read(g, GEO_COMP_CURVES, "cid", GEO_DOMAIN_POINT, GEO_ATTR_FLOAT, tp);
    CHECK(ok && ct[0] == 1.0f && ct[1] == 4.5f && tp[0] == 5.0f && tp[2] == 5.0f && tp[3] == 9.0f && tp[6] == 9.0f,
          "curvas: ponto -> spline (média) e spline -> ponto (o valor da spline)");
    // instances: their attribute and their positions (the translations)
    vec3 ip[2];
    float iw[2];
    ok = geometry_attr_read(g, GEO_COMP_INSTANCES, "position", GEO_DOMAIN_INSTANCE, GEO_ATTR_VEC3, ip) &&
         geometry_attr_read(g, GEO_COMP_INSTANCES, "peso", GEO_DOMAIN_INSTANCE, GEO_ATTR_FLOAT, iw);
    CHECK(ok && ip[0].x == 10.0f && ip[1].y == 10.0f && iw[1] == 0.75f, "instâncias: posição e atributo");
    CHECK(!geometry_attr_read(g, GEO_COMP_POINTS, "idx", GEO_DOMAIN_POINT, GEO_ATTR_FLOAT, tp) &&
              !geometry_attr_ensure(g, GEO_COMP_POINTS, "x", GEO_DOMAIN_FACE, GEO_ATTR_FLOAT) &&
              !geometry_attr_ensure(g, GEO_COMP_MESH, "position", GEO_DOMAIN_POINT, GEO_ATTR_VEC3),
          "recusas: atributo de outro componente, domínio que o componente não tem, \"position\" na lista");
    // transfer: the point cloud's radius onto the mesh, by index and by the nearest point
    Geometry* dst = geometry_new();
    Mesh* dm = calloc(1, sizeof *dm);
    mesh_reset(dm);
    mesh_build_primitive(dm, PRIM_CUBE);
    for (uint32_t v = 0; v < dm->vert_count; v++) dm->co[v] = v3(0.0f, (float)(v % 4) + 0.2f, 5.0f);
    mesh_update_positions(dm);
    geometry_set_mesh(dst, dm);
    ok = geometry_attr_transfer(dst, GEO_COMP_MESH, g, GEO_COMP_POINTS, "radius", GEO_DOMAIN_POINT, false);
    const GeoAttr* tr_ = geometry_attr_find(dst, GEO_COMP_MESH, "radius");
    const float* trv = tr_ ? tr_->data : NULL;
    CHECK(ok && trv && fabsf(trv[3] - 0.4f) < 1e-6f && trv[4] == 0.0f, "transferir por índice (os que passam do fim ficam zero)");
    ok = geometry_attr_transfer(dst, GEO_COMP_MESH, g, GEO_COMP_POINTS, "radius", GEO_DOMAIN_POINT, true);
    tr_ = geometry_attr_find(dst, GEO_COMP_MESH, "radius");
    trv = tr_ ? tr_->data : NULL;
    bool near_ok = ok && trv;
    for (uint32_t v = 0; near_ok && v < 8; v++) near_ok = fabsf(trv[v] - 0.1f * (float)(v % 4 + 1)) < 1e-6f;
    CHECK(near_ok, "transferir pelo ponto mais perto");
    ok = geometry_attr_transfer(dst, GEO_COMP_MESH, g, GEO_COMP_MESH, "eid", GEO_DOMAIN_EDGE, true);
    CHECK(ok && geometry_attr_find(dst, GEO_COMP_MESH, "eid") && geometry_attr_find(dst, GEO_COMP_MESH, "eid")->domain == GEO_DOMAIN_EDGE,
          "transferir no domínio aresta (pelos meios das arestas)");
    geometry_unref(dst);
    // the mesh that leaves the tree: everything realized, the attributes on the mesh
    Mesh out;
    ok = geometry_to_mesh(g, &out);
    const MeshAttr* oa = ok ? mesh_attr_find(&out, "idx") : NULL;
    const MeshAttr* oc = ok ? mesh_attr_find(&out, "cor") : NULL;
    uint32_t want_v = 8 + 7 + 4 + 3 * 2;
    CHECK(ok && out.vert_count == want_v && out.face_count == 6 + 2 && out.loose_count == 2 + 4 && oa && oa->domain == MESH_ATTR_POINT &&
              oa->data[7] == 7.0f && oa->data[8] == 0.0f && oc && oc->comps == 4 && oc->is_color,
          "malha de saída: %u vértices (cubo, curvas e pontos soltos, instâncias realizadas), atributos na malha", ok ? out.vert_count : 0);
    if (ok) mesh_free(&out);
    // copy on write: a shared geometry is copied before a change; the copy is the same
    Geometry* sh = geometry_ref(g);
    Geometry* w = geometry_mutable(sh);
    char* ta = gn_geo_text(g);
    char* tb = gn_geo_text(w);
    CHECK(w != g && g->refs == 1 && ta && tb && strcmp(ta, tb) == 0, "copiar ao mudar: a cópia de uma geometria compartilhada é igual");
    free(tb);
    geometry_unref(w);
    // the text form: written, read back, written again: the same text
    GnLines rd = { ta };
    Geometry* back_g = ta ? geometry_read(gn_next_line, &rd) : NULL;
    tb = back_g ? gn_geo_text(back_g) : NULL;
    CHECK(back_g && tb && strcmp(ta, tb) == 0, "texto da geometria: ida e volta exata (%zu bytes)", ta ? strlen(ta) : (size_t)0);
    free(tb);
    geometry_unref(back_g);
    // the .tlend: a modifier baked with that geometry goes through the file and back, every domain
    static Scene s, back;
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int gi = geogroup_new(&s, "GN");
    int mi = mods_add(&s, cube, MOD_GEOMETRY_NODES);
    snprintf(s.mods.items[mi].nodes.group, sizeof s.mods.items[mi].nodes.group, "%s", s.geo_groups->items[gi].name);
    char err[160] = "";
    // bake the real result first (Group Input -> Output: the cube itself, as a copy of its own)
    ok = geonodes_bake(&s, mi, err, sizeof err);
    const Geometry* bk = geobake_get(&s, s.mods.items[mi].nodes.bake);
    CHECK(ok && bk && bk->mesh && !bk->mesh_borrowed && bk->mesh->vert_count == 8, "Assar: a geometria do grupo guardada (cópia própria)%s%s",
          err[0] ? ": " : "", err);
    // then the full geometry as the modifier's bake
    int id = geobake_store(&s, g, 0);
    geonodes_bake_clear(&s, mi);
    s.mods.items[mi].nodes.bake = id;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* d = object_eval_mesh(&s, &s.objects[cube]);
    CHECK(d && d->vert_count == want_v, "o modificador assado dá a geometria guardada (%u vértices)", d ? d->vert_count : 0);
    View3D v;
    view3d_init(&v);
    const char* path = "test_geonodes_m2b.tlend";
    bool saved = scene_save_file(&s, &v, path, err, sizeof err), loaded = saved && scene_load_file(&back, NULL, path, err, sizeof err);
    int bm = loaded ? mods_find(&back, cube, MOD_GEOMETRY_NODES) : -1;
    const Geometry* lg = bm >= 0 ? geobake_get(&back, back.mods.items[bm].nodes.bake) : NULL;
    tb = lg ? gn_geo_text(lg) : NULL;
    CHECK(lg && tb && ta && strcmp(ta, tb) == 0 && back.geo_groups->bake_count == 1,
          "salvar e abrir: a geometria assada volta igual (malha, curvas, pontos, instâncias, volume, atributos em todos os domínios)%s%s",
          err[0] ? ": " : "", err);
    free(tb);
    if (loaded) {
        scene_evaluate(&back, -1);
        const Mesh* bd = object_eval_mesh(&back, &back.objects[cube]);
        CHECK(bd && bd->vert_count == want_v, "aberto de novo: a malha avaliada vem do bake");
        scene_clear(&back);
    }
    remove(path);
    // undo keeps the bakes
    void* pk = geogroups_pack(&s);
    geonodes_bake_clear(&s, mi);
    CHECK(geobake_get(&s, id) == NULL, "apagar o bake");
    geogroups_unpack(&s, pk);
    geogroups_pack_free(pk);
    CHECK(geobake_get(&s, id) == g, "desfazer: o bake volta (a mesma geometria, compartilhada)");
    free(ta);
    geometry_unref(g);
    scene_clear(&s);
}

// --- M2f: the Spreadsheet and the Viewer --------------------------------------------------------------------------

static float gn_min_z(const Mesh* m) {
    float z = 1e30f;
    for (uint32_t v = 0; m && v < m->vert_count; v++) z = fminf(z, m->co[v].z);
    return z;
}

static void test_geonodes_m2f(void) {
    printf("M2f: Planilha e prévia por node (Visualizador)\n");
    static Scene s;
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* base = &s.meshes[s.objects[cube].mesh];
    float* wet = mesh_attr_ensure(base, "wetness", MESH_ATTR_POINT, 1, false);
    for (uint32_t v = 0; wet && v < base->vert_count; v++) wet[v] = 0.1f * (float)v;
    mesh_attr_changed(base, "wetness");
    int gi = geogroup_new(&s, "GN");
    NodeTree* t = s.geo_groups->items[gi].tree;
    int in = gn_find_node(t, GEO_NODE_GROUP_INPUT), out = gn_find_node(t, GEO_NODE_GROUP_OUTPUT);
    int tr = nodetree_add_node(t, GEO_NODE_TRANSFORM, -60, 0);
    int jn = nodetree_add_node(t, GEO_NODE_JOIN, -60, 200);
    t->nodes[tr].in[1][2] = 2.0f; // Translation z
    nodetree_link(t, in, 0, tr, 0);
    nodetree_link(t, tr, 0, out, 0);
    nodetree_link(t, in, 0, jn, 0);
    nodetree_link(t, tr, 0, jn, 0);
    int mi = mods_add(&s, cube, MOD_GEOMETRY_NODES);
    snprintf(s.mods.items[mi].nodes.group, sizeof s.mods.items[mi].nodes.group, "GN");
    mods_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* d = object_eval_mesh(&s, &s.objects[cube]);
    CHECK(d && d->vert_count == 8 && fabsf(gn_min_z(d) - 1.0f) < 1e-5f, "Transformar geometria: o cubo sobe 2 (z mín. %.3f)", gn_min_z(d));
    bool viewer = true;
    Geometry* shown = geonodes_shown(&s, cube, s.mods.items[mi].name, &viewer);
    Sheet* sh = shown ? sheet_build(shown, GEO_COMP_MESH, GEO_DOMAIN_POINT) : NULL;
    // the sheet's values are the ones the geometry gives (position and the attribute), and the evaluated mesh's
    bool same = sh && !viewer && sh->rows == 8 && sh->ncols == 2 && strcmp(sh->cols[1].name, "wetness") == 0;
    vec3 pos[8];
    float w8[8];
    same = same && geometry_attr_read(shown, GEO_COMP_MESH, "position", GEO_DOMAIN_POINT, GEO_ATTR_VEC3, pos) &&
           geometry_attr_read(shown, GEO_COMP_MESH, "wetness", GEO_DOMAIN_POINT, GEO_ATTR_FLOAT, w8);
    for (uint32_t v = 0; same && v < 8; v++)
        same = sheet_value(sh, 0, v, 0) == pos[v].x && sheet_value(sh, 0, v, 1) == pos[v].y && sheet_value(sh, 0, v, 2) == pos[v].z &&
               sheet_value(sh, 1, v, 0) == w8[v] && pos[v].z == d->co[v].z && w8[v] == 0.1f * (float)v;
    char cell[96] = "";
    if (sh) sheet_cell_text(sh, 1, 3, cell, sizeof cell);
    CHECK(same && strcmp(cell, "0.300") == 0, "a planilha mostra os mesmos valores que o teste lê (posição e \"wetness\"; célula \"%s\")", cell);
    sheet_free(sh);
    Sheet* fs = shown ? sheet_build(shown, GEO_COMP_MESH, GEO_DOMAIN_FACE) : NULL;
    Sheet* es = shown ? sheet_build(shown, GEO_COMP_MESH, GEO_DOMAIN_EDGE) : NULL;
    CHECK(fs && es && fs->rows == 6 && es->rows == 12 && fs->ncols == 0 && !sheet_build(shown, GEO_COMP_MESH, GEO_DOMAIN_INSTANCE),
          "outros domínios: faces 6, arestas 12 (sem posição), instância recusada na malha");
    sheet_free(fs);
    sheet_free(es);
    // the Viewer: Ctrl+Shift+click on Join shows the join (16 vertices); on Transform, the moved cube; the render ignores it
    CHECK(geonodes_link_viewer(t, jn), "Ctrl+Shift+clique no Juntar: Visualizador criado e ligado");
    int vw = gn_find_node(t, GEO_NODE_VIEWER);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    shown = geonodes_shown(&s, cube, s.mods.items[mi].name, &viewer);
    const GeoAttr* jw = shown ? geometry_attr_find(shown, GEO_COMP_MESH, "wetness") : NULL;
    CHECK(vw >= 0 && geonodes_active_viewer(t) == vw && d && d->vert_count == 16 && viewer && shown && jw && jw->count == 16 &&
              ((const float*)jw->data)[8 + 3] == 0.3f,
          "a viewport e a planilha mostram o Visualizador: o Juntar (%u vértices, o atributo nas duas partes)", d ? d->vert_count : 0);
    geonodes_link_viewer(t, tr);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    CHECK(d && d->vert_count == 8 && fabsf(gn_min_z(d) - 1.0f) < 1e-5f && nodetree_input_link(t, vw, 0) >= 0 &&
              t->links[nodetree_input_link(t, vw, 0)].from == tr,
          "trocar de node troca a prévia: Transformar (%u vértices)", d ? d->vert_count : 0);
    Mesh rm;
    memset(&rm, 0, sizeof rm);
    geonodes_link_viewer(t, jn);
    bool rch = geonodes_run(&s, cube, &s.mods.items[mi], base, &rm, true, NULL, 0);
    CHECK(rch && rm.vert_count == 8, "o render não mostra o Visualizador (%u vértices: a Saída do grupo)", rm.vert_count);
    mesh_free(&rm);
    geonodes_link_viewer(t, vw); // clicking the Viewer turns it off
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    shown = geonodes_shown(&s, cube, s.mods.items[mi].name, &viewer);
    CHECK(geonodes_active_viewer(t) < 0 && d && d->vert_count == 8 && !viewer, "Visualizador desligado: volta o resultado");
    // Transform: rotation (Z 90 degrees) and scale, Blender's order (scale, rotate, translate)
    t->nodes[tr].in[1][2] = 0.0f;
    t->nodes[tr].in[2][2] = 1.5707963f;
    t->nodes[tr].in[3][0] = 2.0f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    float worst = 0.0f;
    for (uint32_t v = 0; d && v < 8; v++) { // (x, y, z) -> scale x2 in X -> rotate Z 90: (-y, 2x, z)
        vec3 a = base->co[v], b = d->co[v];
        worst = fmaxf(worst, v3_len(v3_sub(b, v3(-a.y, 2.0f * a.x, a.z))));
    }
    CHECK(d && worst < 1e-5f, "Transformar: escala e depois rotação (erro %.2g)", worst);
    // a Transform with nothing to do passes its geometry on as it came (shared, no copy)
    t->nodes[tr].in[2][2] = 0.0f;
    t->nodes[tr].in[3][0] = 1.0f;
    Mesh pm;
    memset(&pm, 0, sizeof pm);
    CHECK(!geonodes_run(&s, cube, &s.mods.items[mi], base, &pm, false, NULL, 0), "Transformar parado: a entrada passa como veio");
    scene_clear(&s);
}

// --- M2c: fields and lazy evaluation ----------------------------------------------------------------------------

// An n x n grid of quads in XY (side 2, centered), as a scene object; its index.
static int gn_grid_object(Scene* s, int n) {
    int o = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[o].mesh];
    mesh_reset(m);
    for (int y = 0; y <= n; y++)
        for (int x = 0; x <= n; x++) mesh_add_vert(m, v3(-1.0f + 2.0f * (float)x / (float)n, -1.0f + 2.0f * (float)y / (float)n, 0.0f));
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            uint32_t a = (uint32_t)(y * (n + 1) + x), q[4] = { a, a + 1, a + 1 + (uint32_t)(n + 1), a + (uint32_t)(n + 1) };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    return o;
}

// A modifier on the object with a new group; the group's tree (Group Input / Output linked).
static NodeTree* gn_modifier(Scene* s, int object, const char* group, int* mod) {
    int gi = geogroup_new(s, group);
    int mi = mods_add(s, object, MOD_GEOMETRY_NODES);
    snprintf(s->mods.items[mi].nodes.group, sizeof s->mods.items[mi].nodes.group, "%s", s->geo_groups->items[gi].name);
    if (mod) *mod = mi;
    mods_touch(s);
    return s->geo_groups->items[gi].tree;
}

static void test_geonodes_m2c(void) {
    printf("M2c: campos e avaliação preguiçosa\n");
    static Scene s;
    scene_init_empty(&s);
    // 1. Set Position by a field: each cube vertex along its normal (Vector Math Scale of the Normal field by 0.5)
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int mi;
    NodeTree* t = gn_modifier(&s, cube, "Campos", &mi);
    int in = gn_find_node(t, GEO_NODE_GROUP_INPUT), out = gn_find_node(t, GEO_NODE_GROUP_OUTPUT);
    int sp = nodetree_add_node(t, GEO_NODE_SET_POSITION, -100, 0);
    int nrm = nodetree_add_node(t, GEO_NODE_NORMAL, -400, 100);
    int vm = nodetree_add_node(t, NODE_VECTOR_MATH, -250, 100);
    t->nodes[vm].prop[0] = VMATH_SCALE;
    t->nodes[vm].in[3][0] = 0.5f;
    bool linked = nodetree_link(t, in, 0, sp, 0) && nodetree_link(t, sp, 0, out, 0) && nodetree_link(t, nrm, 0, vm, 0) && nodetree_link(t, vm, 0, sp, 3);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* base = &s.meshes[s.objects[cube].mesh];
    const Mesh* d = object_eval_mesh(&s, &s.objects[cube]);
    vec3* vn = mod_vertex_normals(base);
    float worst = 0.0f;
    for (uint32_t v = 0; d && vn && v < 8; v++) worst = fmaxf(worst, v3_len(v3_sub(d->co[v], v3_add(base->co[v], v3_scale(vn[v], 0.5f)))));
    free(vn);
    CHECK(linked && d && d->vert_count == 8 && worst < 1e-5f, "Definir posição: cada vértice anda 0,5 na sua normal (campo Normal x Escala; erro %.2g)", worst);
    // 2. Index -> Math (x 0.1) -> Combine XYZ (z) as the offset; only where Position.z > 0 (Selection: Separate XYZ, Greater Than)
    nodetree_unlink_input(t, sp, 3);
    int idx = nodetree_add_node(t, GEO_NODE_INDEX, -500, 300);
    int mul = nodetree_add_node(t, NODE_MATH, -350, 300);
    t->nodes[mul].prop[0] = MATH_MULTIPLY;
    t->nodes[mul].in[1][0] = 0.1f;
    int comb = nodetree_add_node(t, NODE_COMBINE_XYZ, -200, 300);
    int pos = nodetree_add_node(t, GEO_NODE_POSITION, -500, 500);
    int sep = nodetree_add_node(t, NODE_SEPARATE_XYZ, -350, 500);
    int gt = nodetree_add_node(t, NODE_MATH, -200, 500);
    t->nodes[gt].prop[0] = MATH_GREATER_THAN;
    t->nodes[gt].in[1][0] = 0.0f;
    linked = nodetree_link(t, idx, 0, mul, 0) && nodetree_link(t, mul, 0, comb, 2) && nodetree_link(t, comb, 0, sp, 3) && nodetree_link(t, pos, 0, sep, 0) &&
             nodetree_link(t, sep, 2, gt, 0) && nodetree_link(t, gt, 0, sp, 1);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    bool ok = linked && d && d->vert_count == 8;
    int moved = 0;
    for (uint32_t v = 0; ok && v < 8; v++) {
        bool sel = base->co[v].z > 0.0f;
        float want = base->co[v].z + (sel ? 0.1f * (float)v : 0.0f);
        ok = fabsf(d->co[v].z - want) < 1e-6f && d->co[v].x == base->co[v].x;
        moved += sel && v > 0;
    }
    CHECK(ok && moved >= 3, "Índice x 0,1 em Z só nos vértices com Z > 0 (Seleção pelo campo Separar XYZ > 0)");
    // 3. Store Named Attribute (Index on the points; Position.z on the faces: the face centers) and Named Attribute
    int st = nodetree_add_node(t, GEO_NODE_STORE_ATTRIBUTE, -50, -200);
    snprintf(t->nodes[st].image, sizeof t->nodes[st].image, "peso");
    int st2 = nodetree_add_node(t, GEO_NODE_STORE_ATTRIBUTE, 50, -200);
    snprintf(t->nodes[st2].image, sizeof t->nodes[st2].image, "altura");
    t->nodes[st2].prop[1] = GEO_DOMAIN_FACE;
    nodetree_unlink_input(t, sp, 0);
    nodetree_unlink_input(t, sp, 1);
    nodetree_unlink_input(t, sp, 3);
    linked = nodetree_link(t, in, 0, st, 0) && nodetree_link(t, idx, 0, st, 2) && nodetree_link(t, st, 0, st2, 0) && nodetree_link(t, sep, 2, st2, 2) &&
             nodetree_link(t, st2, 0, sp, 0);
    int na = nodetree_add_node(t, GEO_NODE_NAMED_ATTRIBUTE, -300, 700);
    snprintf(t->nodes[na].image, sizeof t->nodes[na].image, "peso");
    int comb2 = nodetree_add_node(t, NODE_COMBINE_XYZ, -150, 700);
    linked = linked && nodetree_link(t, na, 0, comb2, 0) && nodetree_link(t, comb2, 0, sp, 3);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    bool viewer;
    Geometry* sh = geonodes_shown(&s, cube, s.mods.items[mi].name, &viewer);
    const GeoAttr* pa = sh ? geometry_attr_find(sh, GEO_COMP_MESH, "peso") : NULL;
    const GeoAttr* ha = sh ? geometry_attr_find(sh, GEO_COMP_MESH, "altura") : NULL;
    ok = linked && d && pa && ha && pa->domain == GEO_DOMAIN_POINT && ha->domain == GEO_DOMAIN_FACE;
    for (uint32_t v = 0; ok && v < 8; v++) ok = ((const float*)pa->data)[v] == (float)v && d->co[v].x == base->co[v].x + (float)v;
    for (uint32_t f = 0; ok && f < 6; f++) {
        float cz = 0.0f;
        for (uint32_t k = 0; k < 4; k++) cz += base->co[base->loops[base->face_start[f] + k]].z;
        ok = fabsf(((const float*)ha->data)[f] - cz * 0.25f) < 1e-6f;
    }
    const MeshAttr* ma = d ? mesh_attr_find(d, "peso") : NULL;
    CHECK(ok && ma && ma->domain == MESH_ATTR_POINT, "Guardar atributo (ponto: Índice; face: Z dos centros) e Atributo com nome lido de volta em X; o atributo chega à malha");
    // 4. A single value through the field nodes (no field input: computed once) equals the same node as a field
    int nz = nodetree_add_node(t, NODE_TEX_NOISE, -300, 900);
    int cv = nodetree_add_node(t, NODE_COMBINE_XYZ, -450, 900);
    t->nodes[cv].in[0][0] = 0.3f, t->nodes[cv].in[1][0] = -0.7f, t->nodes[cv].in[2][0] = 0.2f;
    nodetree_link(t, cv, 0, nz, 0);
    int comb3 = nodetree_add_node(t, NODE_COMBINE_XYZ, -150, 900);
    nodetree_link(t, nz, 0, comb3, 2);
    nodetree_link(t, comb3, 0, sp, 3); // every vertex: the same z offset (the noise at (0.3, -0.7, 0.2))
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    float off = d ? d->co[0].z - base->co[0].z : -1.0f;
    ok = d && off > 0.0f && off < 1.0f;
    for (uint32_t v = 1; ok && v < 8; v++) ok = fabsf(d->co[v].z - base->co[v].z - off) < 1e-6f;
    // the same noise as a field on a grid vertex placed at that point
    int grid = gn_grid_object(&s, 7); // 7: off the noise lattice (at its integer points Perlin noise is 0.5 exactly)
    int mg;
    NodeTree* tg = gn_modifier(&s, grid, "Ruido", &mg);
    int gin = gn_find_node(tg, GEO_NODE_GROUP_INPUT), gout = gn_find_node(tg, GEO_NODE_GROUP_OUTPUT);
    int gsp = nodetree_add_node(tg, GEO_NODE_SET_POSITION, 0, 0);
    int gnz = nodetree_add_node(tg, NODE_TEX_NOISE, -300, 200);
    int gc = nodetree_add_node(tg, NODE_COMBINE_XYZ, -150, 200);
    nodetree_link(tg, gin, 0, gsp, 0);
    nodetree_link(tg, gsp, 0, gout, 0);
    nodetree_link(tg, gnz, 0, gc, 2);
    nodetree_link(tg, gc, 0, gsp, 3); // Noise's Vector unlinked: the position field
    Mesh* gm = &s.meshes[s.objects[grid].mesh];
    gm->co[0] = v3(0.3f, -0.7f, 0.2f);
    mesh_update_positions(gm);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* gd = object_eval_mesh(&s, &s.objects[grid]);
    float goff = gd ? gd->co[0].z - 0.2f : -2.0f;
    float spread = 0.0f;
    for (uint32_t v = 1; gd && v < gd->vert_count; v++) spread = fmaxf(spread, fabsf(gd->co[v].z - gd->co[1].z));
    CHECK(ok && fabsf(goff - off) < 1e-6f && spread > 0.05f,
          "Ruído: o valor único (%.6f) é o mesmo do campo no vértice daquele ponto (%.6f); o campo varia pela grade (%.3f)", off, goff, spread);
    // 5. Laziness and the per-node cache, measured: a 300 x 300 grid (90601 points, 23 blocks of the thread pool)
    int big = gn_grid_object(&s, 300);
    int mb;
    NodeTree* tb = gn_modifier(&s, big, "Cache", &mb);
    int bin = gn_find_node(tb, GEO_NODE_GROUP_INPUT), bout = gn_find_node(tb, GEO_NODE_GROUP_OUTPUT);
    int bsp = nodetree_add_node(tb, GEO_NODE_SET_POSITION, 0, 0);
    int bnz = nodetree_add_node(tb, NODE_TEX_NOISE, -300, 200);
    tb->nodes[bnz].in[3][0] = 6.0f; // Detail 6: a heavy field
    int bc = nodetree_add_node(tb, NODE_COMBINE_XYZ, -150, 200);
    int btr = nodetree_add_node(tb, GEO_NODE_TRANSFORM, 200, 0);
    int unused = nodetree_add_node(tb, GEO_NODE_SET_POSITION, 0, 400); // linked to nothing downstream: never run
    nodetree_link(tb, bin, 0, bsp, 0);
    nodetree_link(tb, bnz, 0, bc, 2);
    nodetree_link(tb, bc, 0, bsp, 3);
    nodetree_link(tb, bsp, 0, btr, 0);
    nodetree_link(tb, btr, 0, bout, 0);
    nodetree_link(tb, bin, 0, unused, 0);
    tb->nodes[btr].in[1][0] = 1.0f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    GeoNodesStats s1 = { 0 }, s2 = { 0 }, s3 = { 0 };
    geonodes_last_stats(&s, big, s.mods.items[mb].name, &s1);
    const Mesh* bd = object_eval_mesh(&s, &s.objects[big]);
    float z1 = bd ? bd->co[1234].z : 0.0f;
    tb->nodes[btr].in[1][0] = 2.0f; // only the Transform changes
    mods_touch(&s);
    scene_evaluate(&s, -1);
    geonodes_last_stats(&s, big, s.mods.items[mb].name, &s2);
    bd = object_eval_mesh(&s, &s.objects[big]);
    float z2 = bd ? bd->co[1234].z : 0.0f;
    float x2 = bd ? bd->co[1234].x - s.meshes[s.objects[big].mesh].co[1234].x : 0.0f;
    tb->nodes[bnz].in[2][0] = 3.0f; // the noise's Scale: the Set Position and what follows it
    mods_touch(&s);
    scene_evaluate(&s, -1);
    geonodes_last_stats(&s, big, s.mods.items[mb].name, &s3);
    printf("  medida: grade de 90601 pontos, ruído com detalhe 6: tudo %.1f ms (%d nodes de geometria rodaram); só o Transformar mudou %.1f ms "
           "(%d rodou, %d do cache); a escala do ruído mudou %.1f ms (%d rodaram, %d do cache); %d threads\n",
           s1.ms, s1.ran, s2.ms, s2.ran, s2.reused, s3.ms, s3.ran, s3.reused, tl_pool_threads());
    CHECK(s1.ran == 2 && s2.ran == 1 && s2.reused == 1 && s3.ran == 2 && s3.reused == 0,
          "mudar só o Transformar recalcula só ele (o Definir posição vem do cache); o node solto nunca roda");
    CHECK(z1 == z2 && fabsf(x2 - 2.0f) < 1e-5f && s2.ms < s1.ms, "o resultado do cache é o mesmo (z %.6f = %.6f) e mais rápido (%.1f < %.1f ms)", z1, z2,
          s2.ms, s1.ms);
    // without the cache the same tree gives the same mesh
    geonodes_set_cache(false);
    tb->nodes[btr].in[1][0] = 2.5f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    bd = object_eval_mesh(&s, &s.objects[big]);
    float z4 = bd ? bd->co[1234].z : 1.0f;
    tb->nodes[btr].in[1][0] = 2.0f;
    mods_touch(&s);
    geonodes_set_cache(true);
    scene_evaluate(&s, -1);
    bd = object_eval_mesh(&s, &s.objects[big]);
    CHECK(bd && z4 == bd->co[1234].z, "sem o cache o resultado é o mesmo");
    scene_clear(&s);
}

static void test_geonodes_p2(void); // test_geonodes2.c
static void test_geonodes_m2d(void);
static void test_geonodes_m2e(void);

static void test_geonodes_all(void) {
    test_geonodes_m2a();
    test_geonodes_m2b();
    test_geonodes_m2f();
    test_geonodes_m2c();
    test_geonodes_p2();
    test_geonodes_m2d();
    test_geonodes_m2e();
}
