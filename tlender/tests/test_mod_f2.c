// Plan item M7b (`tlender_tests modf2`): the Decimate, Remesh, Shrinkwrap and Lattice modifiers.
// - against Blender 5.3 (tools/gen_mod_f2_test.py -> tests/data/mod_f2: a .blend with the modifiers and a .json with what
//   Blender evaluates): the .blend is imported and evaluated here; counts, area, volume, the distance to the input and
//   the deformed positions are compared within the limits written at each check;
// - the round trip of the settings and of the Lattice objects through the .tlend and the .blend;
// - the stack's rules (deform types, On Cage, Edit Mode) and the Lattice object.
// Included by test_core.c after test_blend_import.c (its JSON reader and bi_find_object) and test_vpaint.c.
#include "lattice_object.h"
#include "retopo.h"

typedef struct F2Stats {
    uint32_t nv, nf, tris, quads;
    double area, volume;
    float dev, dev_back; // the result's vertices to the input's surface, and the input's vertices to the result's
} F2Stats;

static float f2_dev(const Mesh* from, const Mesh* to) {
    RetopoSurface surf;
    memset(&surf, 0, sizeof surf);
    if (!to->face_count || !retopo_surface_build(&surf, to, mat4_identity())) return -1.0f;
    float d = 0.0f;
    for (uint32_t v = 0; v < from->vert_count; v++) {
        vec3 hit, n;
        uint32_t tri;
        if (retopo_surface_nearest(&surf, from->co[v], FLT_MAX, &hit, &n, &tri)) d = fmaxf(d, v3_len(v3_sub(hit, from->co[v])));
    }
    retopo_surface_free(&surf);
    return d;
}

static F2Stats f2_stats(const Mesh* e, const Mesh* base) {
    F2Stats st;
    memset(&st, 0, sizeof st);
    st.nv = e->vert_count;
    st.nf = e->face_count;
    for (uint32_t f = 0; f < e->face_count; f++) {
        uint32_t s = e->face_start[f], n = e->face_size[f];
        st.tris += n - 2;
        st.quads += n == 4;
        vec3 a = e->co[e->loops[s]], nsum = v3(0, 0, 0); // the polygon's area by its summed cross products (a concave face too)
        for (uint32_t k = 1; k + 1 < n; k++) {
            vec3 b = e->co[e->loops[s + k]], c = e->co[e->loops[s + k + 1]];
            nsum = v3_add(nsum, v3_cross(v3_sub(b, a), v3_sub(c, a)));
            st.volume += v3_dot(a, v3_cross(b, c)) / 6.0;
        }
        st.area += 0.5 * v3_len(nsum);
    }
    if (base) {
        st.dev = f2_dev(e, base);
        st.dev_back = f2_dev(base, e);
    }
    return st;
}

static float f2_pos_error(const Mesh* e, const JV* ref) {
    if (!e || (int)e->vert_count != jlen(ref)) return 1e9f;
    float err = 0.0f;
    for (uint32_t v = 0; v < e->vert_count; v++) {
        const JV* p = jat(ref, (int)v);
        vec3 r = v3((float)jnum(jat(p, 0), 0), (float)jnum(jat(p, 1), 0), (float)jnum(jat(p, 2), 0));
        err = fmaxf(err, v3_len(v3_sub(e->co[v], r)));
    }
    return err;
}

static float f2_moved(const JV* ref, const JV* rest) {
    float m = 0.0f;
    for (int v = 0; v < jlen(ref) && v < jlen(rest); v++) {
        const JV* p = jat(ref, v);
        const JV* q = jat(rest, v);
        vec3 a = v3((float)jnum(jat(p, 0), 0), (float)jnum(jat(p, 1), 0), (float)jnum(jat(p, 2), 0));
        vec3 b = v3((float)jnum(jat(q, 0), 0), (float)jnum(jat(q, 1), 0), (float)jnum(jat(q, 2), 0));
        m = fmaxf(m, v3_len(v3_sub(a, b)));
    }
    return m;
}

static bool f2_verbose(void) { return getenv("TLENDER_F2_VERBOSE") != NULL; }

// One generating modifier against Blender: the counts within count_tol (a share of Blender's), area and volume within
// shape_tol, and no farther from the input than dev_factor * Blender's own distance + dev_abs.
static void f2_check_generated(Scene* s, const JV* j, const char* name, double count_tol, double shape_tol, float dev_factor,
                               float dev_abs) {
    int k = bi_find_object(s, name);
    const Mesh* e = k >= 0 ? object_eval_mesh(s, &s->objects[k]) : NULL;
    const Mesh* base = k >= 0 && s->objects[k].mesh >= 0 ? &s->meshes[s->objects[k].mesh] : NULL;
    const JV* r = jget(j, name);
    CHECK(e && base && r && e != base, "%s: avaliado", name);
    if (!e || !base || !r || e == base) return;
    F2Stats st = f2_stats(e, base);
    double bt = jnum(jget(r, "tris"), 0), bf = jnum(jget(r, "nf"), 0), ba = jnum(jget(r, "area"), 0), bv = jnum(jget(r, "volume"), 0);
    float bdev = jf(r, "dev", 0), bback = jf(r, "dev_back", 0);
    if (f2_verbose())
        printf("  %s: %u v, %u f (%u tri, %u quads) [Blender %d v, %d f, %d tri, %d quads]; area %.3f [%.3f], volume %.3f [%.3f], "
               "desvio %.4f / %.4f [%.4f / %.4f]\n", name, st.nv, st.nf, st.tris, st.quads, (int)jnum(jget(r, "nv"), 0), (int)bf, (int)bt,
               (int)jnum(jget(r, "quads"), 0), st.area, ba, st.volume, bv, st.dev, st.dev_back, bdev, bback);
    bool collapse = strncmp(name, "Dec", 3) == 0; // Collapse: the triangle count is the ratio's, not a matter of limit
    double tri_tol = collapse ? 0.0 : count_tol;
    CHECK(fabs((double)st.tris - bt) <= tri_tol * bt + 2.0, "%s: %u triângulos (Blender %d, limite %.0f%% + 2)", name, st.tris, (int)bt,
          tri_tol * 100.0);
    CHECK(fabs((double)st.nf - bf) <= count_tol * bf + 2.0, "%s: %u faces (Blender %d, limite %.0f%% + 2)", name, st.nf, (int)bf,
          count_tol * 100.0);
    CHECK(fabs(st.area - ba) <= shape_tol * ba && fabs(st.volume - bv) <= shape_tol * fabs(bv) + 1e-4,
          "%s: área %.3f e volume %.3f (Blender %.3f e %.3f, limite %.0f%%)", name, st.area, st.volume, ba, bv, shape_tol * 100.0);
    CHECK(st.dev >= 0.0f && st.dev <= dev_factor * bdev + dev_abs && st.dev_back <= dev_factor * bback + dev_abs,
          "%s: distância à malha de entrada %.4f / %.4f (Blender %.4f / %.4f, limite %.1fx + %.3f)", name, st.dev, st.dev_back, bdev,
          bback, dev_factor, dev_abs);
}

static void f2_check_deformed(Scene* s, const JV* j, const char* name, float tol) {
    int k = bi_find_object(s, name);
    const Mesh* e = k >= 0 ? object_eval_mesh(s, &s->objects[k]) : NULL;
    const JV* r = jget(j, name);
    float moved = f2_moved(jget(r, "co"), jget(r, "rest"));
    float err = f2_pos_error(e, jget(r, "co"));
    if (f2_verbose()) printf("  %s: erro %.5f do Blender (o Blender move até %.3f)\n", name, err, moved);
    bool still = strcmp(name, "SwProjectCull") == 0; // the culled face stops the projection: Blender moves nothing, nor do we
    CHECK(e && err <= tol && (still ? moved == 0.0f : moved > 0.05f), "%s: erro %.5f do Blender (limite %.4f; o Blender move até %.3f)",
          name, err, tol, moved);
}

static bool f2_import(Scene* s, const char* path) {
    scene_init_empty(s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    char err[256] = "";
    bool ok = blend_import_file(s, path, &opt, &imp, err, sizeof err);
    CHECK(ok, "importar %s: %s", path, err);
    if (!ok) return false;
    char rep[1024];
    blend_import_report(&imp, rep, sizeof rep);
    CHECK(imp.ignored_modifiers == 0, "nenhum modificador ignorado (relatório '%s')", rep);
    scene_evaluate(s, -1);
    return true;
}

static const char* const F2_COLLAPSE[] = { "DecSphere", "DecSphereTri", "DecTorus", "DecIco" };
static const char* const F2_SHRINK[] = { "SwNearest", "SwNearestOff", "SwAbove", "SwOutside", "SwInside", "SwOutsideSurf", "SwProjectZ",
                                         "SwProjectLimit", "SwProjectCull", "SwProjectCullBack", "SwProjectAbove", "SwProjectNormal", "SwVertex", "SwVertexOff",
                                         "SwTorusNearest", "SwGroup", "SwGroupInv" };
static const char* const F2_LATTICE[] = { "LatLinear", "LatBspline", "LatCardinal", "LatOutside", "LatGroup" };

// Everything the .json has, against a scene that came from the .blend (straight, or after a round trip).
static void f2_check_scene(Scene* s, const JV* j, const char* what) {
    printf("  %s\n", what);
    // Collapse: Blender's triangle count (ratio * the input's, within one collapse); the faces within 12% (which pairs of
    // triangles are quads again depends on the edges each one collapsed)
    for (int i = 0; i < 4; i++) f2_check_generated(s, j, F2_COLLAPSE[i], 0.12, 0.03, 3.0f, 0.01f);
    // Un-Subdivide and Planar on the closed cube: Blender's counts exactly; the open grid and the sphere within a limit
    static const char* const exact[] = { "UnsubCube2", "UnsubCube4", "PlanarCube" };
    for (int i = 0; i < 3; i++) {
        int k = bi_find_object(s, exact[i]);
        const Mesh* e = k >= 0 ? object_eval_mesh(s, &s->objects[k]) : NULL;
        const JV* r = jget(j, exact[i]);
        F2Stats st;
        memset(&st, 0, sizeof st);
        if (e) st = f2_stats(e, NULL);
        CHECK(e && (int)st.nv == (int)jnum(jget(r, "nv"), -1) && (int)st.nf == (int)jnum(jget(r, "nf"), -1) &&
                  fabs(st.area - jnum(jget(r, "area"), 0)) < 1e-3 && fabs(st.volume - jnum(jget(r, "volume"), 0)) < 1e-3,
              "%s: %u vértices e %u faces, área %.3f, volume %.3f (Blender %d, %d, %.3f, %.3f)", exact[i], st.nv, st.nf, st.area, st.volume,
              (int)jnum(jget(r, "nv"), -1), (int)jnum(jget(r, "nf"), -1), jnum(jget(r, "area"), 0), jnum(jget(r, "volume"), 0));
    }
    f2_check_generated(s, j, "UnsubGrid", 0.35, 0.02, 1.0f, 1e-4f);
    // Planar on a curved surface: Limited Dissolve here joins by each region's first face, Blender by the merged
    // face's own normal, so the regions differ (fewer and larger here); the limits say how much
    f2_check_generated(s, j, "PlanarSphere", 0.45, 0.06, 2.5f, 0.01f);
    // Remesh: the voxel and grid surfaces are not Blender's cell for cell; counts within 20%, area and volume within 6%
    // (Blocks: within 12%, its stairs depend on where the grid falls), the surface within a cell of the input
    f2_check_generated(s, j, "RemVoxelTorus", 0.20, 0.06, 2.0f, 0.02f);
    f2_check_generated(s, j, "RemVoxelSphere", 0.20, 0.06, 2.0f, 0.02f);
    f2_check_generated(s, j, "RemSmoothTorus", 0.20, 0.06, 2.0f, 0.02f);
    f2_check_generated(s, j, "RemSmoothSphere", 0.20, 0.06, 2.0f, 0.02f);
    f2_check_generated(s, j, "RemParams", 0.20, 0.06, 2.0f, 0.02f);
    f2_check_generated(s, j, "RemBlocksTorus", 0.20, 0.12, 1.5f, 0.02f);
    f2_check_generated(s, j, "RemBlocksSphere", 0.20, 0.12, 1.5f, 0.02f);
    for (size_t i = 0; i < sizeof F2_SHRINK / sizeof F2_SHRINK[0]; i++) f2_check_deformed(s, j, F2_SHRINK[i], 1e-3f);
    for (size_t i = 0; i < sizeof F2_LATTICE / sizeof F2_LATTICE[0]; i++) f2_check_deformed(s, j, F2_LATTICE[i], 1e-4f);
}

// The settings as Blender wrote them (the import), and again after each round trip.
static void f2_check_settings(Scene* s, const char* what) {
    int o, mi;
    o = bi_find_object(s, "DecSphereTri");
    mi = o >= 0 ? mods_find(s, o, MOD_DECIMATE) : -1;
    CHECK(mi >= 0 && s->mods.items[mi].decimate.mode == DECIM_COLLAPSE && fabsf(s->mods.items[mi].decimate.ratio - 0.25f) < 1e-6f &&
              s->mods.items[mi].decimate.triangulate, "%s: Decimate (colapso 0,25, triangular)", what);
    o = bi_find_object(s, "UnsubCube4");
    mi = o >= 0 ? mods_find(s, o, MOD_DECIMATE) : -1;
    CHECK(mi >= 0 && s->mods.items[mi].decimate.mode == DECIM_UNSUBDIV && s->mods.items[mi].decimate.iterations == 4,
          "%s: Decimate (desfazer subdivisão, 4 iterações)", what);
    o = bi_find_object(s, "PlanarSphere");
    mi = o >= 0 ? mods_find(s, o, MOD_DECIMATE) : -1;
    CHECK(mi >= 0 && s->mods.items[mi].decimate.mode == DECIM_DISSOLVE &&
              fabsf(s->mods.items[mi].decimate.angle_limit - 15.0f * TL_PI / 180.0f) < 1e-5f, "%s: Decimate (planar, 15 graus)", what);
    o = bi_find_object(s, "RemParams");
    mi = o >= 0 ? mods_find(s, o, MOD_REMESH) : -1;
    const RemeshSettings* rs = mi >= 0 ? &s->mods.items[mi].remesh : NULL;
    CHECK(rs && rs->mode == REMESH_SMOOTH && rs->octree_depth == 6 && fabsf(rs->scale - 0.75f) < 1e-6f && fabsf(rs->threshold - 0.5f) < 1e-6f &&
              !rs->remove_disconnected && rs->smooth_shade, "%s: Remesh (suave, profundidade 6, escala 0,75, limiar 0,5, opções)", what);
    o = bi_find_object(s, "RemVoxelTorus");
    mi = o >= 0 ? mods_find(s, o, MOD_REMESH) : -1;
    CHECK(mi >= 0 && s->mods.items[mi].remesh.mode == REMESH_VOXEL && fabsf(s->mods.items[mi].remesh.voxel_size - 0.08f) < 1e-6f,
          "%s: Remesh (voxel 0,08)", what);
    o = bi_find_object(s, "SwProjectLimit");
    mi = o >= 0 ? mods_find(s, o, MOD_SHRINKWRAP) : -1;
    const ShrinkwrapSettings* ss = mi >= 0 ? &s->mods.items[mi].shrinkwrap : NULL;
    CHECK(ss && ss->target == bi_find_object(s, "SwTarget") && ss->method == SHRINK_PROJECT && ss->project_axis == 4 && ss->negative &&
              !ss->positive && fabsf(ss->project_limit - 1.3f) < 1e-6f && fabsf(ss->offset - 0.02f) < 1e-6f,
          "%s: Shrinkwrap (projetar em Z negativo, limite 1,3, deslocamento 0,02, alvo)", what);
    o = bi_find_object(s, "SwGroupInv");
    mi = o >= 0 ? mods_find(s, o, MOD_SHRINKWRAP) : -1;
    ss = mi >= 0 ? &s->mods.items[mi].shrinkwrap : NULL;
    CHECK(ss && strcmp(ss->vgroup, "Half") == 0 && ss->invert_vgroup && ss->method == SHRINK_NEAREST_SURFACE,
          "%s: Shrinkwrap (grupo Half invertido)", what);
    o = bi_find_object(s, "SwProjectCull");
    mi = o >= 0 ? mods_find(s, o, MOD_SHRINKWRAP) : -1;
    CHECK(mi >= 0 && s->mods.items[mi].shrinkwrap.cull == SHRINK_CULL_FRONT, "%s: Shrinkwrap (descartar a frente)", what);
    o = bi_find_object(s, "SwOutsideSurf");
    mi = o >= 0 ? mods_find(s, o, MOD_SHRINKWRAP) : -1;
    CHECK(mi >= 0 && s->mods.items[mi].shrinkwrap.mode == SHRINK_MODE_OUTSIDE_SURFACE, "%s: Shrinkwrap (fora da superfície)", what);
    o = bi_find_object(s, "LatOutside");
    mi = o >= 0 ? mods_find(s, o, MOD_LATTICE) : -1;
    int lo = bi_find_object(s, "LatD");
    CHECK(mi >= 0 && lo >= 0 && s->mods.items[mi].lattice.object == lo && fabsf(s->mods.items[mi].lattice.strength - 0.5f) < 1e-6f,
          "%s: Lattice (objeto LatD, força 0,5)", what);
    const Object* l = lo >= 0 ? &s->objects[lo] : NULL;
    CHECK(l && object_is_lattice(l) && l->lattice_u == 3 && l->lattice_v == 2 && l->lattice_w == 2 &&
              (l->lattice_interp & 3) == LATTICE_BSPLINE && lattice_object_valid(s, l), "%s: objeto Lattice LatD 3 x 2 x 2, B-Spline", what);
    int lc = bi_find_object(s, "LatC");
    l = lc >= 0 ? &s->objects[lc] : NULL;
    CHECK(l && object_is_lattice(l) && l->lattice_u == 4 && l->lattice_v == 2 && l->lattice_w == 3 &&
              (l->lattice_interp & 3) == LATTICE_CARDINAL, "%s: objeto Lattice LatC 4 x 2 x 3, Cardinal", what);
    o = bi_find_object(s, "LatGroup");
    mi = o >= 0 ? mods_find(s, o, MOD_LATTICE) : -1;
    CHECK(mi >= 0 && strcmp(s->mods.items[mi].lattice.vgroup, "Top") == 0, "%s: Lattice (grupo Top)", what);
}

static void test_mod_f2_blender(void) {
    printf("M7b: Decimate, Remesh, Shrinkwrap e Lattice contra o Blender 5.3 (.blend e .json)\n");
    char path[600], jpath[600];
    snprintf(path, sizeof path, "%s/tests/data/mod_f2/mod_f2.blend", TLENDER_SOURCE_DIR);
    snprintf(jpath, sizeof jpath, "%s/tests/data/mod_f2/mod_f2.json", TLENDER_SOURCE_DIR);
    JV* j = j_load(jpath);
    CHECK(j != NULL, "referência %s", jpath);
    if (!j) return;
    CHECK(strcmp(jstr(jget(j, "lattice_default_interp")), "KEY_BSPLINE") == 0, "o lattice novo do Blender é B-Spline (o nosso também)");
    static Scene s;
    if (!f2_import(&s, path)) {
        j_free(j);
        return;
    }
    f2_check_settings(&s, "importado do .blend");
    f2_check_scene(&s, j, "importado do .blend");

    // .tlend: saved, loaded, the same settings and the same evaluation
    char err[256] = "";
    static Scene t;
    scene_init_empty(&t);
    static View3D view, view2;
    view3d_init(&view);
    view3d_init(&view2);
    bool saved = scene_save_file(&s, &view, "mod_f2_roundtrip.tlend", err, sizeof err);
    bool loaded = saved && scene_load_file(&t, &view2, "mod_f2_roundtrip.tlend", err, sizeof err);
    CHECK(saved && loaded, ".tlend: gravar e abrir (%s)", err);
    if (loaded) {
        scene_evaluate(&t, -1);
        f2_check_settings(&t, "depois do .tlend");
        f2_check_scene(&t, j, "depois do .tlend");
    }
    scene_clear(&t);
    remove("mod_f2_roundtrip.tlend");

    // .blend: exported, imported again
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    BlendExportReport rep;
    bool exported = blend_export_file(&s, "mod_f2_roundtrip.blend", &eo, &rep, err, sizeof err);
    CHECK(exported, ".blend: exportar (%s)", err);
    static Scene b;
    if (exported && f2_import(&b, "mod_f2_roundtrip.blend")) {
        f2_check_settings(&b, "depois do .blend");
        f2_check_scene(&b, j, "depois do .blend");
        scene_clear(&b);
    }
    if (!getenv("TLENDER_F2_KEEP")) remove("mod_f2_roundtrip.blend"); // kept for tools/mod_f2_verify.py (Blender reads it back)
    scene_clear(&s);
    j_free(j);
}

// The stack's rules and the Lattice object, without Blender.
static void test_mod_f2_stack(void) {
    printf("M7b: regras da pilha e o objeto Lattice\n");
    CHECK(modifier_type_deform_only(MOD_SHRINKWRAP) && modifier_type_deform_only(MOD_LATTICE) && !modifier_type_deform_only(MOD_DECIMATE) &&
              !modifier_type_deform_only(MOD_REMESH), "Shrinkwrap e Lattice só deformam; Decimate e Remesh geram");
    CHECK(modifier_type_cage(MOD_SHRINKWRAP) && modifier_type_cage(MOD_LATTICE) && !modifier_type_cage(MOD_DECIMATE) &&
              !modifier_type_cage(MOD_REMESH), "On Cage: Shrinkwrap e Lattice aceitam; Decimate e Remesh não (como no Blender)");
    Modifier md;
    modifier_defaults(&md, MOD_SHRINKWRAP);
    bool sw_edit = (md.flags & MODF_EDITMODE) != 0;
    modifier_defaults(&md, MOD_DECIMATE);
    bool dec_edit = (md.flags & MODF_EDITMODE) != 0;
    CHECK(sw_edit && !dec_edit && md.decimate.ratio == 1.0f && fabsf(md.decimate.angle_limit - 5.0f * TL_PI / 180.0f) < 1e-6f,
          "padrões do Blender: Decimate proporção 1, 5 graus, fora do Modo Edição; Shrinkwrap dentro");
    modifier_defaults(&md, MOD_REMESH);
    CHECK(md.remesh.mode == REMESH_VOXEL && md.remesh.octree_depth == 4 && md.remesh.scale == 0.9f && md.remesh.voxel_size == 0.1f &&
              md.remesh.remove_disconnected && md.remesh.threshold == 1.0f, "padrões do Blender: Remesh voxel 0,1, profundidade 4, escala 0,9");
    int types[16];
    int ng = modifier_group_types(MODG_GENERATE, types, 16), nd = modifier_group_types(MODG_DEFORM, types, 16);
    bool has_dec = false, has_rem = false, has_sw = false, has_lat = false;
    ng = modifier_group_types(MODG_GENERATE, types, 16);
    for (int i = 0; i < ng; i++) has_dec |= types[i] == MOD_DECIMATE, has_rem |= types[i] == MOD_REMESH;
    nd = modifier_group_types(MODG_DEFORM, types, 16);
    for (int i = 0; i < nd; i++) has_sw |= types[i] == MOD_SHRINKWRAP, has_lat |= types[i] == MOD_LATTICE;
    CHECK(has_dec && has_rem && has_sw && has_lat, "menu Adicionar modificador: Decimate e Remesh em Gerar, Shrinkwrap e Lattice em Deformar");

    static Scene s;
    scene_init_empty(&s);
    int sph = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    uint32_t base_faces = s.meshes[s.objects[sph].mesh].face_count, base_verts = s.meshes[s.objects[sph].mesh].vert_count;
    // Decimate: ratio 1 changes nothing; lower ratios go down in steps; the stack evaluates and undoing the setting comes back
    int mi = mods_add(&s, sph, MOD_DECIMATE);
    scene_evaluate(&s, -1);
    CHECK(object_eval_mesh(&s, &s.objects[sph])->face_count == base_faces, "Decimate com proporção 1: a malha passa como está");
    uint32_t last = UINT32_MAX;
    bool down = true;
    for (int k = 0; k < 4; k++) {
        static const float ratios[4] = { 0.8f, 0.5f, 0.2f, 0.05f };
        s.mods.items[mi].decimate.ratio = ratios[k];
        s.mods.items[mi].decimate.triangulate = true;
        mods_touch(&s);
        scene_evaluate(&s, -1);
        const Mesh* e = object_eval_mesh(&s, &s.objects[sph]);
        uint32_t tris = 0, in_tris = 0;
        const Mesh* bm = &s.meshes[s.objects[sph].mesh];
        for (uint32_t f = 0; f < bm->face_count; f++) in_tris += bm->face_size[f] - 2;
        for (uint32_t f = 0; f < e->face_count; f++) tris += e->face_size[f] - 2;
        uint32_t want = (uint32_t)((double)in_tris * ratios[k]);
        down = down && tris < last && tris <= want && tris + 2 > want;
        if (f2_verbose()) printf("  proporção %.2f: %u triângulos (alvo %u de %u)\n", ratios[k], tris, want, in_tris);
        last = tris;
    }
    CHECK(down, "Decimate: a contagem de triângulos é proporção x entrada (dentro de um colapso)");
    s.mods.items[mi].decimate.ratio = 1.0f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    CHECK(object_eval_mesh(&s, &s.objects[sph])->vert_count == base_verts, "Decimate de volta a 1: a malha de entrada de novo");
    // the UVs and a vertex group go through the collapse
    Mesh* bm = &s.meshes[s.objects[sph].mesh];
    int g = mesh_vgroup_add(bm, "Topo");
    for (uint32_t v = 0; g >= 0 && bm->vgroups[g].w && v < bm->vert_count; v++) bm->vgroups[g].w[v] = bm->co[v].z > 0.0f ? 1.0f : 0.0f;
    bm->weight_revision++;
    mesh_rebuild(bm);
    s.mods.items[mi].decimate.ratio = 0.5f;
    s.mods.items[mi].decimate.triangulate = false;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* e = object_eval_mesh(&s, &s.objects[sph]);
    bool uv_ok = e->uv != NULL;
    float uv_span = 0.0f;
    for (uint32_t l = 0; uv_ok && l < e->loop_count; l++) {
        uv_ok = e->uv[l][0] >= -1e-4f && e->uv[l][0] <= 1.0001f && e->uv[l][1] >= -1e-4f && e->uv[l][1] <= 1.0001f;
        uv_span = fmaxf(uv_span, e->uv[l][1]);
    }
    CHECK(uv_ok && uv_span > 0.9f, "Decimate: os UVs seguem a malha reduzida (V até %.2f)", uv_span);
    // the vertex groups go through the operation when the stack asks for them (an Armature after it)
    Mesh direct;
    DecimateSettings dset = s.mods.items[mi].decimate;
    bool dok = mod_decimate(bm, &direct, &dset, true);
    bool w_ok = dok && direct.vgroup_count == 1 && direct.vgroups[0].w;
    for (uint32_t v = 0; w_ok && v < direct.vert_count; v++)
        if (fabsf(direct.co[v].z) > 0.25f) w_ok = (direct.vgroups[0].w[v] > 0.5f) == (direct.co[v].z > 0.0f);
    CHECK(w_ok, "Decimate: o grupo de vértices segue a malha reduzida");
    mesh_free(&direct);
    mods_remove(&s, mi);

    // Lattice: an untouched cage moves nothing; a moved point moves the mesh; a deleted point stops the modifier
    int lat = lattice_object_add(&s, v3(0, 0, 0));
    const Object* lo = &s.objects[lat];
    CHECK(lat >= 0 && object_is_lattice(lo) && lattice_object_valid(&s, lo) && s.meshes[lo->mesh].vert_count == 8 &&
              s.meshes[lo->mesh].face_count == 0 && s.meshes[lo->mesh].loose_count == 12 && (lo->lattice_interp & 3) == LATTICE_BSPLINE,
          "Adicionar > Lattice: 2 x 2 x 2 pontos, 12 arestas, sem faces, B-Spline");
    s.objects[lat].scale = v3(2.5f, 2.5f, 2.5f);
    scene_update_world(&s);
    int li = mods_add(&s, sph, MOD_LATTICE);
    s.mods.items[li].lattice.object = lat;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[sph]);
    bm = &s.meshes[s.objects[sph].mesh];
    float d0 = 0.0f;
    for (uint32_t v = 0; v < bm->vert_count && e->vert_count == bm->vert_count; v++) d0 = fmaxf(d0, v3_len(v3_sub(e->co[v], bm->co[v])));
    CHECK(d0 == 0.0f, "Lattice em repouso: nada se move (%g)", d0);
    Mesh* lm = &s.meshes[s.objects[lat].mesh];
    lm->co[7] = v3(lm->co[7].x + 0.4f, lm->co[7].y, lm->co[7].z + 0.3f);
    mesh_update_positions(lm);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[sph]);
    float d1 = 0.0f, far_side = 0.0f;
    for (uint32_t v = 0; v < bm->vert_count && e->vert_count == bm->vert_count; v++) {
        float d = v3_len(v3_sub(e->co[v], bm->co[v]));
        d1 = fmaxf(d1, d);
        if (bm->co[v].x < -0.5f && bm->co[v].y < -0.5f && bm->co[v].z < -0.5f) far_side = fmaxf(far_side, d);
    }
    CHECK(d1 > 0.2f && far_side < d1 * 0.25f, "Lattice: mover um ponto da gaiola move a malha perto dele (%.3f) e pouco do outro lado (%.3f)", d1, far_side);
    CHECK(lattice_object_resize(&s, lat, 3, 4, 2) && s.meshes[s.objects[lat].mesh].vert_count == 24 && s.objects[lat].lattice_v == 4 &&
              lattice_object_valid(&s, &s.objects[lat]), "Lattice: mudar a resolução refaz a gaiola (3 x 4 x 2 = 24 pontos)");
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[sph]);
    float d2 = 0.0f;
    for (uint32_t v = 0; v < bm->vert_count && e->vert_count == bm->vert_count; v++) d2 = fmaxf(d2, v3_len(v3_sub(e->co[v], bm->co[v])));
    CHECK(d2 == 0.0f, "Lattice: a gaiola refeita está em repouso (%g)", d2);
    int around = lattice_object_add_around(&s, sph);
    CHECK(around >= 0 && fabsf(s.objects[around].scale.x - 2.2f) < 1e-3f && v3_len(s.objects[around].loc) < 1e-4f,
          "Lattice em volta do objeto: no centro, 10%% maior que a caixa (escala %.3f)", around >= 0 ? s.objects[around].scale.x : 0.0f);

    // Shrinkwrap follows its target when the target's mesh changes; removing the target object clears the reference
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    s.objects[cube].scale = v3(0.4f, 0.4f, 0.4f);
    scene_update_world(&s);
    int si = mods_add(&s, sph, MOD_SHRINKWRAP);
    s.mods.items[si].shrinkwrap.target = cube;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[sph]);
    float out = 0.0f;
    for (uint32_t v = 0; v < e->vert_count; v++) out = fmaxf(out, fmaxf(fabsf(e->co[v].x), fmaxf(fabsf(e->co[v].y), fabsf(e->co[v].z))));
    CHECK(fabsf(out - 0.4f) < 1e-4f, "Shrinkwrap: a esfera encosta no cubo (maior coordenada %.4f, cubo 0,4)", out);
    s.objects[cube].scale = v3(0.25f, 0.25f, 0.25f);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[sph]);
    out = 0.0f;
    for (uint32_t v = 0; v < e->vert_count; v++) out = fmaxf(out, fmaxf(fabsf(e->co[v].x), fmaxf(fabsf(e->co[v].y), fabsf(e->co[v].z))));
    CHECK(fabsf(out - 0.25f) < 1e-4f, "Shrinkwrap: o alvo muda de tamanho e a malha acompanha (%.4f)", out);
    int refs[4];
    CHECK(modifier_refs(&s.mods.items[si], refs) == 1 && refs[0] == cube && modifier_refs(&s.mods.items[li], refs) == 1 && refs[0] == lat,
          "as referências de Shrinkwrap e Lattice são conhecidas da pilha (remover, duplicar, anexar)");
    // Remesh: Blocks, Smooth and Voxel give closed quad meshes around the sphere
    mods_remove(&s, mods_find(&s, sph, MOD_SHRINKWRAP));
    mods_remove(&s, mods_find(&s, sph, MOD_LATTICE));
    int ri = mods_add(&s, sph, MOD_REMESH);
    static const uint8_t rmodes[3] = { REMESH_BLOCKS, REMESH_SMOOTH, REMESH_VOXEL };
    static const char* const rnames[3] = { "Blocos", "Suave", "Voxel" };
    for (int k = 0; k < 3; k++) {
        s.mods.items[ri].remesh.mode = rmodes[k];
        s.mods.items[ri].remesh.octree_depth = 5;
        mods_touch(&s);
        scene_evaluate(&s, -1);
        e = object_eval_mesh(&s, &s.objects[sph]);
        F2Stats st = f2_stats(e, NULL);
        bool closed = true; // every edge between exactly two faces
        EdgeFaces ef;
        if (mod_edge_faces(e, &ef)) {
            for (uint32_t ed = 0; ed < e->edge_count; ed++) closed = closed && ef.uses[ed] == 2;
            mod_edge_faces_free(&ef);
        } else {
            closed = false;
        }
        double sphere_vol = 4.0 / 3.0 * 3.14159265 * 1.0;
        CHECK(st.nf > 100 && st.quads == st.nf && closed && st.volume > 0.75 * sphere_vol && st.volume < 1.1 * sphere_vol,
              "Remesh %s: %u quads, fechado, volume %.3f (esfera %.3f)", rnames[k], st.nf, st.volume, sphere_vol);
    }
    scene_clear(&s);
}

static void test_mod_f2_all(void) {
    test_mod_f2_stack();
    test_mod_f2_blender();
}
