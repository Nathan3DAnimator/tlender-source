// Smooth shading tests (tlender_tests smooth; included by test_core.c after the shading and .blend tests, whose
// render and JSON helpers it uses): per-face smooth flags kept by the mesh operations, the corner normals Blender
// computes (vertex normals, fans split by flat faces, sharp edges and Auto Smooth), Shade Smooth by Angle, .tlend v18
// and older files, and the render of a smooth sphere at its shadow terminator against Cycles 5.3
// (tests/data/smooth/cycles_sphere.json, from tools/cycles_smooth_sphere.py). `tlender_tests smooth-png` writes the
// renders as PNGs.

static vec3 sm_corner_n(const Mesh* m, uint32_t loop) {
    vec3* n = malloc(sizeof *n * m->loop_count);
    mesh_corner_normals(m, n);
    vec3 r = n[loop];
    free(n);
    return r;
}

// Largest angle (degrees) between each corner normal and want(corner).
static float sm_worst_deg(const Mesh* m, vec3 (*want)(const Mesh* m, uint32_t f, uint32_t loop)) {
    vec3* n = malloc(sizeof *n * m->loop_count);
    mesh_corner_normals(m, n);
    float worst = 0.0f;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            uint32_t l = m->face_start[f] + k;
            float d = v3_dot(v3_norm(n[l]), v3_norm(want(m, f, l)));
            float deg = acosf(d > 1.0f ? 1.0f : d < -1.0f ? -1.0f : d) * 180.0f / TL_PI;
            worst = deg > worst ? deg : worst;
        }
    free(n);
    return worst;
}

static vec3 sm_want_face(const Mesh* m, uint32_t f, uint32_t l) { (void)l; return mesh_face_normal(m, f); }
static vec3 sm_want_radial(const Mesh* m, uint32_t f, uint32_t l) { (void)f; return m->co[m->loops[l]]; }
// A cylinder around Z: the sides' corners point out horizontally, the caps' along Z.
static vec3 sm_want_cylinder(const Mesh* m, uint32_t f, uint32_t l) {
    vec3 fn = mesh_face_normal(m, f);
    if (fabsf(fn.z) > 0.9f) return fn;
    vec3 p = m->co[m->loops[l]];
    return v3(p.x, p.y, 0);
}

static Mesh* sm_primitive(Scene* s, PrimitiveType t) {
    int o = scene_add_primitive(s, t, v3(0, 0, 0));
    return &s->meshes[s->objects[o].mesh];
}

static void test_smooth_normals(void) {
    printf("sombreamento suave: normais por canto (vértices, fans, arestas vivas, automático)\n");
    static Scene s;
    scene_init_empty(&s);
    Mesh* sp = sm_primitive(&s, PRIM_UV_SPHERE);
    CHECK(mesh_smooth_face_count(sp) == 0 && mesh_normals_domain(sp) == MESH_NORMALS_FACE && sm_worst_deg(sp, sm_want_face) < 0.05f,
          "esfera nova: facetada (normal da face em cada canto), como no Blender");
    mesh_set_smooth(sp, true);
    float rad = sm_worst_deg(sp, sm_want_radial);
    CHECK(mesh_smooth_face_count(sp) == sp->face_count && mesh_normals_domain(sp) == MESH_NORMALS_POINT && rad < 0.5f,
          "Shade Smooth: normais dos vértices (radiais, desvio %.4f graus)", rad);
    // a face made flat: its corners take its normal, the smooth corners around it leave it out of their fans
    uint32_t f0 = sp->face_count / 2;
    sp->fflag[f0] = 0;
    mesh_shading_changed(sp);
    uint32_t l0 = sp->face_start[f0];
    vec3 fn = mesh_face_normal(sp, f0), cn = sm_corner_n(sp, l0);
    CHECK(mesh_normals_domain(sp) == MESH_NORMALS_CORNER && v3_dot(cn, fn) > 0.99999f, "face plana no meio: os cantos dela com a normal da face");
    uint32_t v = sp->loops[l0];
    vec3 sum = v3(0, 0, 0); // the corner normal of a smooth neighbor: the other faces at v, by corner angle
    uint32_t other = UINT32_MAX;
    for (uint32_t f = 0; f < sp->face_count; f++) {
        if (f == f0) continue;
        uint32_t s0 = sp->face_start[f], n = sp->face_size[f];
        for (uint32_t k = 0; k < n; k++) {
            if (sp->loops[s0 + k] != v) continue;
            vec3 p = sp->co[v];
            vec3 e1 = v3_norm(v3_sub(sp->co[sp->loops[s0 + (k + n - 1) % n]], p)), e2 = v3_norm(v3_sub(sp->co[sp->loops[s0 + (k + 1) % n]], p));
            sum = v3_add(sum, v3_scale(mesh_face_normal(sp, f), acosf(v3_dot(e1, e2))));
            other = s0 + k;
        }
    }
    float dn = other != UINT32_MAX ? 1.0f - v3_dot(sm_corner_n(sp, other), v3_norm(sum)) : 1.0f;
    CHECK(dn < 1e-5f, "o canto suave vizinho: média das outras faces pelo ângulo (desvio %.2e)", dn);
    // sharp edges split the fans: one edge alone does not (the fan goes around its ends, as in Blender), the four
    // edges of a face leave it on its own (its corners take its normal while it stays smooth)
    mesh_set_smooth(sp, true);
    uint32_t a = sp->loops[l0], b = sp->loops[l0 + 1];
    mesh_select_all(sp, false);
    sp->vsel[a] = sp->vsel[b] = true;
    CHECK(mesh_mark_sharp(sp, true) == 1 && mesh_sharp_count(sp) == 1 && mesh_normals_domain(sp) == MESH_NORMALS_CORNER,
          "Marcar aresta viva na aresta selecionada");
    float lone = sm_worst_deg(sp, sm_want_radial);
    CHECK(lone < rad + 1e-3f, "uma aresta viva sozinha não muda as normais (%.4f graus)", lone);
    for (uint32_t k = 0; k < sp->face_size[f0]; k++) sp->vsel[sp->loops[l0 + k]] = true;
    uint32_t marked = mesh_mark_sharp(sp, true);
    CHECK(marked == sp->face_size[f0] - 1 && mesh_face_smooth(sp, f0) && v3_dot(sm_corner_n(sp, l0), fn) > 0.99999f &&
              v3_dot(sm_corner_n(sp, l0 + 2), fn) > 0.99999f,
          "as arestas de uma face vivas: os cantos dela com a normal da face");
    CHECK(mesh_mark_sharp(sp, false) == sp->face_size[f0] && mesh_sharp_count(sp) == 0 && mesh_normals_domain(sp) == MESH_NORMALS_POINT,
          "Limpar aresta viva: de volta às normais dos vértices");

    Mesh* cube = sm_primitive(&s, PRIM_CUBE);
    mesh_set_smooth(cube, true);
    float cube_dev = 0.0f;
    for (uint32_t l = 0; l < cube->loop_count; l++) {
        vec3 d = v3_norm(cube->co[cube->loops[l]]);
        cube_dev = fmaxf(cube_dev, 1.0f - v3_dot(sm_corner_n(cube, l), d));
    }
    CHECK(cube_dev < 1e-5f, "cubo suave: normais na diagonal dos vértices (desvio %.2e)", cube_dev);
    mesh_set_auto_smooth(cube, true, 30.0f * TL_PI / 180.0f);
    CHECK(cube->auto_smooth && mesh_normals_domain(cube) == MESH_NORMALS_CORNER && sm_worst_deg(cube, sm_want_face) < 1e-3f &&
              mesh_sharp_count(cube) == 0,
          "suave automático 30 graus: o cubo parece facetado sem marcar arestas");
    mesh_set_auto_smooth(cube, false, 30.0f * TL_PI / 180.0f);
    mesh_smooth_by_angle(cube, 30.0f * TL_PI / 180.0f, true);
    CHECK(mesh_sharp_count(cube) == 12 && mesh_smooth_face_count(cube) == 6 && sm_worst_deg(cube, sm_want_face) < 1e-3f,
          "suave por ângulo: as 12 arestas do cubo vivas, faces suaves");
    Mesh* cyl = sm_primitive(&s, PRIM_CYLINDER);
    mesh_set_auto_smooth(cyl, true, 30.0f * TL_PI / 180.0f);
    float cyl_dev = sm_worst_deg(cyl, sm_want_cylinder);
    CHECK(cyl_dev < 0.05f, "cilindro com suave automático: lados suaves, tampas planas (desvio %.4f graus)", cyl_dev);

    // auto smooth follows the vertices: two quads folded little (one fan) or much (two)
    int pi = scene_alloc_mesh(&s);
    Mesh* fold = &s.meshes[pi];
    vec3 pts[6] = { { -1, 0, 0 }, { 0, 0, 0 }, { 0, 1, 0 }, { -1, 1, 0 }, { 1, 0, 0 }, { 1, 1, 0 } };
    for (int i = 0; i < 6; i++) mesh_add_vert(fold, pts[i]);
    uint32_t q0[4] = { 0, 1, 2, 3 }, q1[4] = { 1, 4, 5, 2 };
    mesh_add_face(fold, q0, 4);
    mesh_add_face(fold, q1, 4);
    mesh_rebuild(fold);
    mesh_set_auto_smooth(fold, true, 30.0f * TL_PI / 180.0f);
    fold->co[4].z = fold->co[5].z = tanf(10.0f * TL_PI / 180.0f);
    mesh_update_positions(fold);
    float shared = v3_dot(sm_corner_n(fold, 1), sm_corner_n(fold, 4)); // vertex 1 in both quads
    fold->co[4].z = fold->co[5].z = tanf(60.0f * TL_PI / 180.0f);
    mesh_update_positions(fold);
    float split = v3_dot(sm_corner_n(fold, 1), sm_corner_n(fold, 4));
    CHECK(shared > 0.99999f && split < 0.9f, "suave automático ao mover vértices: 10 graus junta (%.5f), 60 separa (%.3f)", shared, split);
    scene_clear(&s);
}

// The smooth flags through the mesh operations (as Blender's sharp_face attribute).
static void test_smooth_ops(void) {
    printf("sombreamento suave: faces mantidas em cópia, extrusão, exclusão, juntar e rebuild\n");
    static Scene s;
    scene_init_empty(&s);
    Mesh* m = sm_primitive(&s, PRIM_UV_SPHERE);
    for (uint32_t f = 0; f < m->face_count; f++) m->fflag[f] = f % 3 ? MESH_FACE_SMOOTH : 0;
    mesh_shading_changed(m);
    uint32_t smooth = mesh_smooth_face_count(m);
    Mesh c;
    mesh_copy(&c, m);
    CHECK(memcmp(c.fflag, m->fflag, m->face_count) == 0 && c.normals_domain == m->normals_domain &&
              memcmp(c.rverts, m->rverts, sizeof *c.rverts * c.rvert_count) == 0,
          "cópia: mesmas faces suaves e as mesmas normais");
    mesh_free(&c);
    // delete a face: the others keep theirs
    uint8_t* before = malloc(m->face_count);
    memcpy(before, m->fflag, m->face_count);
    uint32_t nf = m->face_count;
    mesh_select_all(m, false);
    for (uint32_t k = 0; k < m->face_size[1]; k++) m->vsel[m->loops[m->face_start[1] + k]] = true; // a smooth face
    uint32_t removed = mesh_delete(m, SELECT_FACE);
    CHECK(removed == 1 && m->face_count == nf - 1 && memcmp(m->fflag, before, 1) == 0 && memcmp(m->fflag + 1, before + 2, nf - 2) == 0,
          "excluir uma face: as outras com o sombreamento delas");
    free(before);
    // extrude a smooth face: each side face takes the shading of the face across its edge (the region's neighbor
    // outside; Blender's bm_extrude_copy_face_loop_attributes, measured in 5.1), the region's when there is none
    mesh_select_all(m, false);
    uint32_t fs = 4; // f % 3 != 0 before the deletion of face 1: face 5 then, smooth
    for (uint32_t k = 0; k < m->face_size[fs]; k++) m->vsel[m->loops[m->face_start[fs] + k]] = true;
    bool fs_smooth = mesh_face_smooth(m, fs);
    uint32_t base = m->face_count;
    vec3 nrm;
    CHECK(mesh_extrude(m, &nrm) == EXTRUDE_REGION && m->face_count == base + m->face_size[fs], "extrudar uma face");
    bool sides = true;
    for (uint32_t f = base; f < m->face_count; f++) {
        uint32_t a = m->loops[m->face_start[f]], b = m->loops[m->face_start[f] + 1], across = UINT32_MAX;
        for (uint32_t g = 0; g < base && across == UINT32_MAX; g++)
            for (uint32_t k = 0; k < m->face_size[g]; k++) {
                uint32_t p = m->loops[m->face_start[g] + k], q = m->loops[m->face_start[g] + (k + 1) % m->face_size[g]];
                if ((p == a && q == b) || (p == b && q == a)) across = g;
            }
        bool want = across == UINT32_MAX ? fs_smooth : mesh_face_smooth(m, across);
        sides = sides && mesh_face_smooth(m, f) == want;
    }
    CHECK(fs_smooth && sides, "as faces laterais da extrusão com o sombreamento da vizinha de fora, como no Blender");
    // append (Shift+A in Edit Mode) keeps the source's flags; rebuild keeps sharp edges
    Mesh* cube = sm_primitive(&s, PRIM_CUBE);
    mesh_set_smooth(cube, true);
    uint32_t before_faces = m->face_count, before_smooth = mesh_smooth_face_count(m);
    mesh_append(m, cube, mat4_identity(), 0);
    CHECK(mesh_smooth_face_count(m) == before_smooth + 6 && m->face_count == before_faces + 6, "juntar uma malha suave");
    mesh_select_all(m, false);
    m->vsel[m->edges[0][0]] = m->vsel[m->edges[0][1]] = true;
    mesh_mark_sharp(m, true);
    uint32_t e0a = m->edges[0][0], e0b = m->edges[0][1];
    mesh_rebuild(m);
    bool kept = false;
    for (uint32_t e = 0; e < m->edge_count; e++)
        if (m->edges[e][0] == e0a && m->edges[e][1] == e0b) kept = mesh_edge_sharp(m, e);
    CHECK(kept && mesh_sharp_count(m) == 1, "a aresta viva sobrevive ao rebuild");
    (void)smooth;
    // the deformed copy (Armature modifier) keeps the flags and gets moved normals
    Mesh moved;
    mesh_copy(&moved, cube);
    for (uint32_t i = 0; i < moved.vert_count; i++) moved.co[i] = v3(-moved.co[i].y, moved.co[i].x, moved.co[i].z); // 90 degrees
    mesh_update_positions(&moved);
    vec3 n0 = sm_corner_n(cube, 0), n1 = sm_corner_n(&moved, 0);
    CHECK(mesh_smooth_face_count(&moved) == 6 && fabsf(n1.x + n0.y) < 1e-5f && fabsf(n1.y - n0.x) < 1e-5f && fabsf(n1.z - n0.z) < 1e-5f,
          "malha movida: as normais suaves giram junto");
    mesh_free(&moved);
    scene_clear(&s);
}

// Replaces the first occurrence of what in a text file (the file shrinks or grows).
static bool sm_edit_file(const char* path, const char* what, const char* with, bool drop_shade_lines) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = malloc((size_t)n + 1);
    size_t got = fread(text, 1, (size_t)n, f);
    fclose(f);
    text[got] = 0;
    f = fopen(path, "wb");
    if (!f) {
        free(text);
        return false;
    }
    char* at = strstr(text, what);
    bool done = false;
    for (char* line = text; *line;) {
        char* end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) + 1 : strlen(line);
        bool shade = strncmp(line, "shade ", 6) == 0 || strncmp(line, "sf ", 3) == 0 || (line[0] == 'h' && (line[1] == ' ' || line[1] == '\n'));
        if (at && !done && at >= line && at < line + len) {
            fwrite(line, 1, (size_t)(at - line), f);
            fputs(with, f);
            fwrite(at + strlen(what), 1, len - (size_t)(at - line) - strlen(what), f);
            done = true;
        } else if (!(drop_shade_lines && shade)) {
            fwrite(line, 1, len, f);
        }
        line += len;
    }
    fclose(f);
    free(text);
    return done;
}

static void test_smooth_file(void) {
    printf("sombreamento suave: .tlend v18 e arquivos antigos\n");
    static Scene a, b;
    scene_init_empty(&a);
    int so = scene_add_primitive(&a, PRIM_UV_SPHERE, v3(0, 0, 0));
    Mesh* m = &a.meshes[a.objects[so].mesh];
    for (uint32_t f = 0; f < m->face_count; f++) m->fflag[f] = f % 2 ? MESH_FACE_SMOOTH : 0;
    mesh_select_all(m, false);
    m->vsel[m->edges[3][0]] = m->vsel[m->edges[3][1]] = true;
    mesh_mark_sharp(m, true);
    m->auto_smooth = true;
    m->auto_smooth_angle = 42.5f * TL_PI / 180.0f;
    mesh_shading_changed(m);
    int co = scene_add_primitive(&a, PRIM_CUBE, v3(3, 0, 0));
    mesh_set_smooth(&a.meshes[a.objects[co].mesh], true);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_smooth.tlend";
    CHECK(scene_save_file(&a, &v, path, err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir: %s", err);
    if (b.object_count == a.object_count) {
        const Mesh* bm = &b.meshes[b.objects[so].mesh];
        const Mesh* bc = &b.meshes[b.objects[co].mesh];
        CHECK(bm->face_count == m->face_count && memcmp(bm->fflag, m->fflag, m->face_count) == 0, "v18: faces suaves e planas");
        CHECK(mesh_sharp_count(bm) == 1 && bm->auto_smooth && fabsf(bm->auto_smooth_angle - m->auto_smooth_angle) < 1e-6f,
              "v18: aresta viva e suave automático (42,5 graus)");
        CHECK(memcmp(bm->rverts, m->rverts, sizeof *bm->rverts * bm->rvert_count) == 0, "v18: as mesmas normais por canto");
        CHECK(mesh_smooth_face_count(bc) == bc->face_count && !bc->auto_smooth, "v18: cubo todo suave");
    }
    scene_clear(&b);
    // v17: the object's smooth flag (the "slots" line) makes every face of its mesh smooth
    char head[32] = ""; // the current header ("TLENDER <TLEND_VERSION>")
    FILE* hf = fopen(path, "rb");
    if (hf) {
        if (!fgets(head, sizeof head, hf)) head[0] = '\0';
        fclose(hf);
    }
    head[strcspn(head, "\r\n")] = '\0';
    CHECK(head[0] && sm_edit_file(path, head, "TLENDER 17", true), "arquivo reescrito como v17");
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir v17: %s", err);
    if (b.object_count == a.object_count) {
        const Mesh* bm = &b.meshes[b.objects[so].mesh];
        const Mesh* bc = &b.meshes[b.objects[co].mesh];
        // the sphere (half smooth) was saved with the majority (flat); the cube with Shade Smooth
        CHECK(mesh_smooth_face_count(bm) == 0 && mesh_sharp_count(bm) == 0 && !bm->auto_smooth, "v17: esfera do objeto facetado");
        CHECK(mesh_smooth_face_count(bc) == bc->face_count && mesh_normals_domain(bc) == MESH_NORMALS_POINT, "v17: cubo do objeto suave");
    }
    tl_remove_file(path);
    scene_clear(&a);
    scene_clear(&b);
}


// Auto Smooth in .blend files: 4.0 keeps it on the mesh (with the angle), 4.1+ in a Smooth by Angle modifier
// (tests/data/smooth, from tools/smooth_ref_blend.py: a cylinder at 42 degrees with one marked sharp edge).
static void test_smooth_blend(void) {
    printf("sombreamento suave: Auto Smooth do .blend (4.0 na malha, 4.1+ no modificador Smooth by Angle)\n");
    const char* files[2] = { "auto_smooth_400.blend", "auto_smooth_501.blend" };
    for (int i = 0; i < 2; i++) {
        static Scene s;
        scene_init_empty(&s);
        char path[600];
        snprintf(path, sizeof path, "%s/tests/data/smooth/%s", TLENDER_SOURCE_DIR, files[i]);
        BlendImport imp;
        if (!bi_import(&s, path, false, &imp)) continue;
        int o = -1;
        for (int k = 0; k < s.object_count; k++)
            if (s.objects[k].type == OBJ_MESH) o = k;
        const Mesh* m = o >= 0 ? &s.meshes[s.objects[o].mesh] : NULL;
        CHECK(m && m->auto_smooth && fabsf(m->auto_smooth_angle - 42.0f * TL_PI / 180.0f) < 1e-4f && mesh_sharp_count(m) == 1 &&
                  mesh_smooth_face_count(m) == m->face_count && mesh_normals_domain(m) == MESH_NORMALS_CORNER,
              "%s: suave automático a 42 graus, 1 aresta viva, faces suaves", files[i]);
        CHECK(!strstr(imp.ignored_types, "Geometry Nodes"), "%s: o modificador não é relatado como ignorado", files[i]);
        blend_import_free(&imp);
        scene_clear(&s);
    }
}
// --- Render: the smooth sphere at its shadow terminator ----------------------------------------------------------------

#define SM_RES 96

static void sm_sphere_scene(Scene* s) {
    scene_init_empty(s);
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.0f; // black: nothing hides the terminator
    s->render.world_strength = 1.0f;
    int sp = scene_add_uv_sphere(s, 32, 16, 1.0f, v3(0, 0, 0));
    mesh_set_smooth(&s->meshes[s->objects[sp].mesh], true);
    object_set_material(&s->objects[sp], scene_add_material(s, "Gray")); // Principled: base 0.8, roughness 0.5
    int sun = scene_add_light_type(s, v3(0, 0, 5), LIGHT_SUN);
    s->objects[sun].rot = v3(0.0f, TL_DEG2RAD(75.0f), TL_DEG2RAD(20.0f));
    s->objects[sun].light_power_w = 3.0f;
    s->objects[sun].light_angle = TL_DEG2RAD(1.0f);
}

static vec3 sm_sun_dir(void) { // towards the sun: the object's +Z rotated (the light shines along -Z)
    mat4 r = mat4_mul(mat4_rot_z(TL_DEG2RAD(20.0f)), mat4_rot_y(TL_DEG2RAD(75.0f)));
    return v3_norm(mat4_mul_dir(r, v3(0, 0, 1)));
}

typedef struct SmStats {
    int lit, black;   // pixels of the sphere with the smooth N.L in [0.02, 0.35], and of them the ones under 35% of Lambert
    double band;      // their mean luminance
} SmStats;

static SmStats sm_stats(const float* lum) {
    SmStats st = { 0, 0, 0 };
    vec3 L = sm_sun_dir();
    for (int y = 0; y < SM_RES; y++)
        for (int x = 0; x < SM_RES; x++) {
            float px = ((float)x + 0.5f) / SM_RES * 2.4f - 1.2f, py = 1.2f - ((float)y + 0.5f) / SM_RES * 2.4f;
            float r2 = px * px + py * py;
            if (r2 > 0.9f * 0.9f) continue;
            vec3 n = v3(px, py, sqrtf(1.0f - r2));
            float nl = v3_dot(n, L);
            if (nl < 0.02f || nl > 0.35f) continue;
            float lambert = 0.8f / TL_PI * 3.0f * nl;
            float l = lum[y * SM_RES + x];
            st.lit++;
            st.band += l;
            st.black += l < 0.35f * lambert;
        }
    if (st.lit) st.band /= st.lit;
    return st;
}

static float* sm_luminance(const float* rgb) {
    float* lum = malloc(sizeof(float) * SM_RES * SM_RES);
    for (int i = 0; i < SM_RES * SM_RES; i++) lum[i] = 0.2126f * rgb[3 * i] + 0.7152f * rgb[3 * i + 1] + 0.0722f * rgb[3 * i + 2];
    return lum;
}

static void sm_write_png(const char* path, const float* rgb) {
    uint8_t* rgba = malloc(4 * SM_RES * SM_RES);
    render_tonemap_image(rgb, SM_RES, SM_RES, 0.0f, VIEW_STANDARD, rgba);
    png_write_rgba(path, rgba, SM_RES, SM_RES);
    free(rgba);
}

static void test_smooth_render(bool write_png) {
    printf("sombreamento suave: esfera no terminador da sombra (CPU, GPU, Cycles 5.3)\n");
    static Scene s;
    sm_sphere_scene(&s);
    RenderCamera cam = cam_down(v3(0, 0, 6), 1.2f, SM_RES, SM_RES);
    float* a = cpu_image(&s, &cam, 256);
    float* b = gpu_image(&s, &cam, 256, NULL);
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/smooth/cycles_sphere.json", TLENDER_SOURCE_DIR);
    JV* j = j_load(path);
    CHECK(j && (int)jnum(jget(j, "w"), 0) == SM_RES && jlen(jget(j, "lum")) == SM_RES * SM_RES, "referência do Cycles %s", path);
    float* ref = NULL;
    if (j && jlen(jget(j, "lum")) == SM_RES * SM_RES) {
        ref = malloc(sizeof(float) * SM_RES * SM_RES);
        for (int i = 0; i < SM_RES * SM_RES; i++) ref[i] = (float)jnum(jat(jget(j, "lum"), i), 0.0);
    }
    SmStats rs = ref ? sm_stats(ref) : (SmStats){ 0, 0, 0 };
    if (ref) printf("  Cycles: %d pixels na faixa do terminador, %d escuros, média %.4f\n", rs.lit, rs.black, rs.band);
    const float* imgs[2] = { a, b };
    const char* names[2] = { "CPU", "GPU" };
    for (int k = 0; k < 2; k++) {
        if (!imgs[k]) continue;
        float* lum = sm_luminance(imgs[k]);
        SmStats st = sm_stats(lum);
        double diff = 0, total = 0;
        for (int i = 0; ref && i < SM_RES * SM_RES; i++) {
            diff += fabs(lum[i] - ref[i]);
            total += ref[i];
        }
        printf("  %s: %d pixels na faixa, %d escuros, média %.4f; diferença média do Cycles %.2f%%\n", names[k], st.lit,
               st.black, st.band, total > 0 ? 100.0 * diff / total : 0.0);
        CHECK(st.lit > 300 && st.black * 100 <= st.lit + rs.black * 100, "%s: sem pixels pretos no terminador (%d de %d, Cycles %d)",
              names[k], st.black, st.lit, rs.black);
        if (ref) {
            CHECK(fabs(st.band - rs.band) <= 0.05 * rs.band, "%s: brilho no terminador %.4f, Cycles %.4f", names[k], st.band, rs.band);
            CHECK(diff <= 0.05 * total, "%s: imagem dentro de 5%% do Cycles (%.2f%%)", names[k], 100.0 * diff / total);
        }
        if (write_png) {
            char out[64];
            snprintf(out, sizeof out, "smooth_sphere_%s.png", k ? "gpu" : "cpu");
            sm_write_png(out, imgs[k]);
        }
        free(lum);
    }
    if (a && b) {
        float ma = image_mean(a, SM_RES, SM_RES), mb = image_mean(b, SM_RES, SM_RES);
        CHECK(fabsf(ma - mb) <= 0.01f * ma, "brilho médio CPU %.5f x GPU %.5f", ma, mb);
    }
    if (write_png && ref) {
        float* rgb = malloc(sizeof(float) * 3 * SM_RES * SM_RES);
        for (int i = 0; i < SM_RES * SM_RES; i++) rgb[3 * i] = rgb[3 * i + 1] = rgb[3 * i + 2] = ref[i];
        sm_write_png("smooth_sphere_cycles.png", rgb);
        free(rgb);
    }
    free(ref);
    j_free(j);
    free(a);
    free(b);
    scene_clear(&s);
}

static void test_smooth_all(void) {
    test_smooth_normals();
    test_smooth_ops();
    test_smooth_file();
    test_smooth_blend();
    test_smooth_render(false);
}

// `tlender_tests smooth-png`: the sphere of the test at 384 px under a black world (the terminator's shape), CPU and GPU.
static void sm_hires_pngs(void) {
    static Scene s;
    sm_sphere_scene(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    RenderCamera cam = cam_down(v3(0, 0, 6), 1.2f, 384, 384);
    float* imgs[2] = { cpu_image(&s, &cam, 256), gpu_image(&s, &cam, 256, NULL) };
    for (int k = 0; k < 2; k++) {
        if (!imgs[k]) continue;
        uint8_t* rgba = malloc(4 * 384 * 384);
        render_tonemap_image(imgs[k], 384, 384, 0.0f, VIEW_STANDARD, rgba);
        png_write_rgba(k ? "smooth_sphere_hi_gpu.png" : "smooth_sphere_hi_cpu.png", rgba, 384, 384);
        free(rgba);
        free(imgs[k]);
    }
    scene_clear(&s);
}

// `tlender_tests smooth-scene <file>`: a scene to try the smooth shading in the app: a flat UV sphere, a cylinder and a
// cube in a row, the test's grazing sun, a camera looking at them.
static int make_smooth_scene(const char* path) {
    static Scene s;
    sm_sphere_scene(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.05f;
    mesh_set_smooth(&s.meshes[s.objects[0].mesh], false);
    s.objects[0].loc = v3(0, 0, 1);
    int cyl = scene_add_primitive(&s, PRIM_CYLINDER, v3(3, 0, 1));
    object_set_material(&s.objects[cyl], 0);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(-3, 0, 1));
    object_set_material(&s.objects[cube], 0);
    int cam = scene_add_camera(&s, v3(0, -11, 4), v3(TL_DEG2RAD(75.0f), 0, 0));
    (void)cam;
    s.render.res_x = 960;
    s.render.res_y = 540;
    s.render.samples = 64;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena gravada em %s\n" : "erro: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// `tlender_tests smooth-blend-info <file.blend>`: imports a .blend (read only) and prints each mesh's smooth faces, sharp
// edges and auto smooth, to compare with what Blender shows (Mesh > Normals).
static int smooth_blend_info(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    BlendImport imp;
    char err[256] = "";
    if (!blend_import_file(&s, path, &opt, &imp, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    printf("Blender %d.%d\n", imp.version / 100, imp.version % 100);
    for (int i = 0; i < s.object_count; i++) {
        const Object* o = &s.objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0) continue;
        const Mesh* m = &s.meshes[o->mesh];
        printf("%s: %u faces, %u suaves, %u arestas vivas, automático %s %.1f\n", o->name, m->face_count,
               mesh_smooth_face_count(m), mesh_sharp_count(m), m->auto_smooth ? "sim" : "não",
               m->auto_smooth_angle * 180.0f / TL_PI);
    }
    blend_import_free(&imp);
    scene_clear(&s);
    return 0;
}
