// Vertex Paint, color attributes and the Mask / Surface Deform / Mesh Deform modifiers (included by test_core.c after
// test_blend_import.c and test_modifiers.c; `tlender_tests vpaint`):
// - the brush (vpaint.h): the "Color" attribute made white, Draw without Accumulate, the blend modes, Blur, Set Color,
//   Sample, the face mask, the undo snapshot;
// - the color attributes through the modifiers (Mirror + Subdivision) and in the Material Preview's resolver;
// - Mask, Surface Deform and Mesh Deform on their own (exact cases: rigid motions, the cage's linear motions);
// - a .blend from Blender 5.3 (tools/gen_vcol_mods_test.py -> tests/data/vcol_mods): the colors (sRGB bytes made
//   linear, the default first), the colors under Mirror + Subdivision, the Masks' counts and the Surface / Mesh Deform
//   results against Blender's with the rig posed.
#include "mesh_attr.h"
#include "mesh_undo.h"
#include "matpreview.h"
#include "vpaint.h"

static void vp_grid(Mesh* m, int n, float size, float z) {
    memset(m, 0, sizeof *m);
    mesh_reset(m);
    for (int y = 0; y <= n; y++)
        for (int x = 0; x <= n; x++)
            mesh_add_vert(m, v3(((float)x / (float)n - 0.5f) * size, ((float)y / (float)n - 0.5f) * size, z));
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            uint32_t a = (uint32_t)(y * (n + 1) + x);
            uint32_t q[4] = { a, a + 1, a + (uint32_t)n + 2, a + (uint32_t)n + 1 };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

static void vp_cube(Mesh* m, float h) {
    memset(m, 0, sizeof *m);
    mesh_reset(m);
    for (int i = 0; i < 8; i++) mesh_add_vert(m, v3(i & 1 ? h : -h, i & 2 ? h : -h, i & 4 ? h : -h));
    static const uint32_t f[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
    for (int i = 0; i < 6; i++) mesh_add_face(m, f[i], 4);
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

static void test_vpaint_brush(void) {
    printf("vertex paint: pincel, misturas, preencher, amostrar\n");
    Mesh m;
    vp_grid(&m, 8, 2.0f, 0.0f);
    const char* name = vpaint_ensure_attribute(&m);
    const MeshAttr* a = mesh_attr_first_color(&m);
    CHECK(name && strcmp(name, "Color") == 0 && a && a->domain == MESH_ATTR_CORNER && a->comps == 4 && a->data[0] == 1.0f,
          "sem atributo de cor: 'Color' branco nos cantos (o do Blender)");
    VPaintBrush b;
    vpaint_brush_default(&b);
    b.color[0] = 1.0f, b.color[1] = b.color[2] = 0.0f; // red
    VPaintStroke st;
    memset(&st, 0, sizeof st);
    CHECK(vpaint_stroke_begin(&st, &m), "traço começa");
    mat4 id = mat4_identity();
    int n = vpaint_dab(&st, &m, &m, id, v3(0, 0, 0), 0.5f, v3(0, 0, -1), &b);
    a = mesh_attr_first_color(&m);
    // the center vertex (index 40) is red at full strength; far corners stay white
    float c[4];
    uint32_t center_loop = UINT32_MAX, far_loop = UINT32_MAX;
    for (uint32_t l = 0; l < m.loop_count; l++) {
        if (m.loops[l] == 40 && center_loop == UINT32_MAX) center_loop = l;
        if (m.loops[l] == 0 && far_loop == UINT32_MAX) far_loop = l;
    }
    mesh_attr_corner_value(&m, a, 0, center_loop, c);
    float far[4];
    mesh_attr_corner_value(&m, a, 0, far_loop, far);
    CHECK(n > 0 && fabsf(c[0] - 1.0f) < 1e-5f && c[1] < 1e-5f && far[1] == 1.0f, "centro vermelho, canto longe branco (%d pintados)", n);
    // without Accumulate a weaker dab changes nothing; another color with the same strength replaces from the start
    b.strength = 0.3f;
    b.color[0] = 0.0f, b.color[2] = 1.0f;
    vpaint_dab(&st, &m, &m, id, v3(0, 0, 0), 0.5f, v3(0, 0, -1), &b);
    mesh_attr_corner_value(&m, a, 0, center_loop, c);
    CHECK(fabsf(c[0] - 1.0f) < 1e-5f && c[2] < 1e-5f, "sem Acumular: um toque mais fraco não muda nada");
    vpaint_stroke_end(&st);
    // Multiply by mid gray halves (linear), Add adds, Lighten / Darken
    vpaint_fill(&m, (float[3]){ 1, 1, 1 }, false);
    b.strength = 1.0f;
    b.blend = VPB_MULTIPLY;
    b.color[0] = b.color[1] = b.color[2] = 0.5f; // sRGB 0.5 = linear 0.214
    vpaint_stroke_begin(&st, &m);
    vpaint_dab(&st, &m, &m, id, v3(0, 0, 0), 0.5f, v3(0, 0, -1), &b);
    vpaint_stroke_end(&st);
    mesh_attr_corner_value(&m, a, 0, center_loop, c);
    CHECK(fabsf(c[0] - vpaint_srgb_to_linear(0.5f)) < 1e-4f, "Multiplicar pela cor (linear %.4f)", c[0]);
    // the sRGB conversions are each other's inverse
    CHECK(fabsf(vpaint_linear_to_srgb(vpaint_srgb_to_linear(0.37f)) - 0.37f) < 1e-5f, "sRGB <-> linear");
    // Blur evens out a sharp edge
    vpaint_fill(&m, (float[3]){ 0, 0, 0 }, false);
    float* d = (float*)a->data;
    for (uint32_t l = 0; l < m.loop_count; l++)
        if (m.co[m.loops[l]].x > 0.01f) d[l * 4] = 1.0f;
    b.tool = VP_TOOL_BLUR;
    vpaint_stroke_begin(&st, &m);
    vpaint_dab(&st, &m, &m, id, v3(0, 0, 0), 0.8f, v3(0, 0, -1), &b);
    vpaint_stroke_end(&st);
    mesh_attr_corner_value(&m, a, 0, center_loop, c);
    CHECK(c[0] > 0.05f && c[0] < 0.95f, "Desfocar: a borda fica entre os dois (%.3f)", c[0]);
    // Set Color with the face mask: only the selected face's corners
    vpaint_fill(&m, (float[3]){ 0, 0, 0 }, false);
    for (uint32_t k = 0; k < m.face_size[0]; k++) m.vsel[m.loops[m.face_start[0] + k]] = true;
    vpaint_fill(&m, (float[3]){ 0, 1, 0 }, true);
    int green = 0;
    for (uint32_t l = 0; l < m.loop_count; l++) green += d[l * 4 + 1] > 0.5f;
    CHECK(green == 4, "Preencher com a máscara de faces: só a face selecionada (%d cantos)", green);
    // Sample: the face's nearest corner, as sRGB
    float s[3];
    CHECK(vpaint_sample(&m, &m, id, 0, m.co[m.loops[m.face_start[0]]], s) && fabsf(s[1] - 1.0f) < 1e-4f && s[0] < 1e-4f,
          "Amostrar a cor da face");
    // the undo snapshot keeps the painted colors
    MeshSnap* snap = mesh_snap_capture(&m, NULL);
    vpaint_fill(&m, (float[3]){ 1, 0, 0 }, false);
    mesh_snap_restore(&m, snap);
    a = mesh_attr_first_color(&m);
    CHECK(a && a->data[1] > 0.5f && a->data[0] < 0.5f, "desfazer volta as cores pintadas");
    mesh_snap_free(snap);
    mesh_free(&m);
}

static void test_vpaint_modifiers(void) {
    printf("atributos de cor nos modificadores; Mask, Surface Deform, Mesh Deform\n");
    // Mirror + Subdivision carry a corner color: same mean, every output corner has a value
    Scene s;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[o].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v].x += 1.5f; // away from the mirror plane
    mesh_update_positions(m);
    float* c = mesh_attr_ensure(m, "Col", MESH_ATTR_CORNER, 4, true);
    double mean_in = 0.0;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) {
            c[l * 4] = (float)f / 5.0f, c[l * 4 + 1] = 0.5f, c[l * 4 + 2] = 0.0f, c[l * 4 + 3] = 1.0f;
            mean_in += c[l * 4];
        }
    mean_in /= m->loop_count;
    mesh_attr_changed(m, "Col");
    int mi = mods_add(&s, o, MOD_MIRROR);
    int si = mods_add(&s, o, MOD_SUBSURF);
    s.mods.items[mi].mirror.axis = 1;
    s.mods.items[si].subsurf.levels = 2;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* e = object_eval_mesh(&s, &s.objects[o]);
    const MeshAttr* ea = mesh_attr_find(e, "Col");
    double mean_out = 0.0, g = 0.0;
    for (uint32_t l = 0; ea && l < e->loop_count; l++) mean_out += ea->data[l * 4], g += ea->data[l * 4 + 1];
    if (ea) mean_out /= e->loop_count, g /= e->loop_count;
    CHECK(ea && ea->domain == MESH_ATTR_CORNER && e->face_count == 6 * 2 * 16 && fabs(mean_out - mean_in) < 1e-4 && fabs(g - 0.5) < 1e-5,
          "Mirror + Subdivision levam a cor (média %.4f -> %.4f, %u faces)", mean_in, mean_out, e->face_count);
    // painting the base mesh evaluates the stack again (the stage keys follow the colors)
    for (uint32_t l = 0; l < m->loop_count; l++) c[l * 4 + 1] = 1.0f;
    mesh_attr_changed(m, "Col");
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[o]);
    ea = mesh_attr_find(e, "Col");
    CHECK(ea && fabsf(ea->data[1] - 1.0f) < 1e-5f, "pintar a malha refaz a pilha com as cores novas");
    scene_clear(&s);

    // Mask: the vertex group above the threshold, inverted
    Mesh g4;
    vp_grid(&g4, 4, 2.0f, 0.0f);
    int gi = mesh_vgroup_add(&g4, "keep");
    for (uint32_t v = 0; v < g4.vert_count; v++) mesh_set_weight(&g4, gi, v, g4.co[v].x > 0.1f ? 1.0f : 0.0f);
    MaskSettings ms;
    memset(&ms, 0, sizeof ms);
    snprintf(ms.vgroup, sizeof ms.vgroup, "keep");
    Mesh out;
    bool ok = mod_mask(&g4, &out, &ms, NULL, false);
    CHECK(ok && out.vert_count == 10 && out.face_count == 4, "Mask: 10 vértices, 4 faces (%u, %u)", out.vert_count, out.face_count);
    mesh_free(&out);
    ms.invert = true;
    ok = mod_mask(&g4, &out, &ms, NULL, false);
    CHECK(ok && out.vert_count == 15 && out.face_count == 8, "Mask invertido: 15 vértices, 8 faces (%u, %u)", out.vert_count, out.face_count);
    mesh_free(&out);
    mesh_free(&g4);

    // Surface Deform: a plane above a target that moves rigidly follows it exactly
    Mesh tgt, src, moved;
    vp_grid(&tgt, 6, 2.0f, 0.0f);
    vp_grid(&src, 4, 1.2f, 0.2f);
    ModBind* b = mod_sdef_bind(&src, &tgt, mat4_identity(), 4.0f);
    memset(&moved, 0, sizeof moved);
    mesh_copy(&moved, &tgt);
    mat4 rig = mat4_mul(mat4_translate(v3(0.3f, -0.2f, 0.5f)), mat4_rot_x(0.35f));
    for (uint32_t v = 0; v < moved.vert_count; v++) moved.co[v] = mat4_mul_point(rig, tgt.co[v]);
    mesh_update_positions(&moved);
    SurfaceDeformSettings ss = { 0 };
    ss.target = 0, ss.falloff = 4.0f, ss.strength = 1.0f, ss.bound = true;
    ok = b && mod_sdef_apply(b, &src, &moved, mat4_identity(), &ss, &out, false);
    float err = 0.0f;
    for (uint32_t v = 0; ok && v < src.vert_count; v++) err = fmaxf(err, v3_len(v3_sub(out.co[v], mat4_mul_point(rig, src.co[v]))));
    CHECK(ok && err < 1e-4f, "Surface Deform segue um alvo rígido (erro %.2g)", err);
    if (ok) mesh_free(&out);
    mod_bind_free(b);
    mesh_free(&moved);
    mesh_free(&tgt);
    mesh_free(&src);

    // Mesh Deform: inside a cage, the cage's linear motions are reproduced exactly (mean value coordinates)
    Mesh cage, sph, cmoved;
    vp_cube(&cage, 1.0f);
    vp_grid(&sph, 3, 1.0f, 0.1f);
    b = mod_mdef_bind(&sph, &cage, mat4_identity());
    memset(&cmoved, 0, sizeof cmoved);
    mesh_copy(&cmoved, &cage);
    mat4 lin = mat4_mul(mat4_translate(v3(0.5f, 0, 0)), mat4_scale(v3(2.0f, 1.0f, 0.5f)));
    for (uint32_t v = 0; v < cmoved.vert_count; v++) cmoved.co[v] = mat4_mul_point(lin, cage.co[v]);
    mesh_update_positions(&cmoved);
    MeshDeformSettings mds = { 0 };
    mds.object = 0, mds.bound = true;
    ok = b && mod_mdef_apply(b, &sph, &cmoved, mat4_identity(), &mds, &out, false);
    err = 0.0f;
    for (uint32_t v = 0; ok && v < sph.vert_count; v++) err = fmaxf(err, v3_len(v3_sub(out.co[v], mat4_mul_point(lin, sph.co[v]))));
    CHECK(ok && err < 1e-3f, "Mesh Deform reproduz o movimento linear da gaiola (erro %.2g)", err);
    if (ok) mesh_free(&out);
    mod_bind_free(b);
    mesh_free(&cmoved);
    mesh_free(&cage);
    mesh_free(&sph);

    // a Surface Deform whose target has its own Surface Deform (einar_release_v1): the target's binding is made inside
    // the source's (it used to wait for its own lock forever); a cycle of targets stops instead of recursing
    scene_init_empty(&s);
    int chain[3];
    for (int k = 0; k < 3; k++) chain[k] = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0.5f * (float)k));
    for (int k = 0; k < 2; k++) {
        int q = mods_add(&s, chain[k], MOD_SURFACE_DEFORM);
        s.mods.items[q].sdef.target = chain[k + 1], s.mods.items[q].sdef.bound = true;
        s.mods.items[q].sdef.falloff = 4.0f, s.mods.items[q].sdef.strength = 1.0f;
    }
    mods_touch(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[chain[0]]);
    CHECK(e && e->vert_count == 8, "Surface Deform em cadeia (o alvo também tem Surface Deform) avalia");
    int q = mods_add(&s, chain[2], MOD_SURFACE_DEFORM); // C -> A closes the cycle
    s.mods.items[q].sdef.target = chain[0], s.mods.items[q].sdef.bound = true;
    s.mods.items[q].sdef.falloff = 4.0f, s.mods.items[q].sdef.strength = 1.0f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[chain[0]]);
    CHECK(e && e->vert_count == 8, "Surface Deform em ciclo (A -> B -> C -> A) termina");
    scene_clear(&s);

    // the settings by name (the .tlend lines)
    Modifier md;
    modifier_defaults(&md, MOD_SURFACE_DEFORM);
    CHECK(modifier_set_params(&md, "target=3;falloff=2.5;strength=0.5;vertex_group=G;is_bound=1") && md.sdef.target == 3 &&
          md.sdef.falloff == 2.5f && md.sdef.strength == 0.5f && strcmp(md.sdef.vgroup, "G") == 0 && md.sdef.bound,
          "Surface Deform: ajustes pelo nome");
    char buf[512];
    modifier_defaults(&md, MOD_MASK);
    md.mask.threshold = 0.25f;
    modifier_params(&md, buf, sizeof buf);
    Modifier md2;
    modifier_defaults(&md2, MOD_MASK);
    modifier_set_params(&md2, buf);
    CHECK(md2.mask.threshold == 0.25f && md2.mask.armature == -1, "Mask: ida e volta dos ajustes (%s)", buf);
}

// The positions of an evaluated mesh against Blender's (both in the object's space): the largest error and the largest
// motion from the rest
static float vp_compare(const Mesh* e, const JV* ref, const JV* rest, float* moved) {
    float err = 0.0f;
    *moved = 0.0f;
    if (!e || (int)e->vert_count != jlen(ref)) return 1e9f;
    for (uint32_t v = 0; v < e->vert_count; v++) {
        const JV* p = jat(ref, (int)v);
        const JV* q = jat(rest, (int)v);
        vec3 r = v3((float)jnum(jat(p, 0), 0), (float)jnum(jat(p, 1), 0), (float)jnum(jat(p, 2), 0));
        vec3 r0 = v3((float)jnum(jat(q, 0), 0), (float)jnum(jat(q, 1), 0), (float)jnum(jat(q, 2), 0));
        err = fmaxf(err, v3_len(v3_sub(e->co[v], r)));
        *moved = fmaxf(*moved, v3_len(v3_sub(r, r0)));
    }
    return err;
}

static void test_vpaint_blend(void) {
    printf("vertex paint e modificadores novos: .blend do Blender 5.3\n");
    char path[600], jpath[600];
    snprintf(path, sizeof path, "%s/tests/data/vcol_mods/vcol_mods.blend", TLENDER_SOURCE_DIR);
    snprintf(jpath, sizeof jpath, "%s/tests/data/vcol_mods/vcol_mods.json", TLENDER_SOURCE_DIR);
    JV* j = j_load(jpath);
    CHECK(j != NULL, "referência %s", jpath);
    if (!j) return;
    Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    char err[256] = "";
    bool ok = blend_import_file(&s, path, &opt, &imp, err, sizeof err);
    CHECK(ok, "importar: %s", err);
    if (!ok) {
        j_free(j);
        return;
    }
    char rep[1024];
    blend_import_report(&imp, rep, sizeof rep);
    CHECK(imp.ignored_modifiers == 0, "nenhum modificador ignorado (relatório '%s')", rep);
    scene_evaluate(&s, -1);
    // the plane's colors: the default one ("Col") first, bytes made linear as Blender's, the float point color exact
    int pl = bi_find_object(&s, "VCPlane");
    const Mesh* m = pl >= 0 ? &s.meshes[s.objects[pl].mesh] : NULL;
    const MeshAttr* first = m ? mesh_attr_first_color(m) : NULL;
    const MeshAttr* col = m ? mesh_attr_find(m, "Col") : NULL;
    const MeshAttr* pt = m ? mesh_attr_find(m, "Pt") : NULL;
    CHECK(first && strcmp(first->name, jstr(jget(j, "plane_default"))) == 0 && col && pt && col->domain == MESH_ATTR_CORNER &&
          pt->domain == MESH_ATTR_POINT, "atributos de cor: %s primeiro, Col nos cantos, Pt nos pontos", first ? first->name : "-");
    float ec = 0.0f, ep = 0.0f;
    const JV* rc = jget(j, "plane_col");
    const JV* rp = jget(j, "plane_pt");
    for (int l = 0; col && l < jlen(rc) && l < (int)col->count; l++)
        for (int k = 0; k < 4; k++) ec = fmaxf(ec, fabsf(col->data[l * 4 + k] - (float)jnum(jat(jat(rc, l), k), 0)));
    for (int v = 0; pt && v < jlen(rp) && v < (int)pt->count; v++)
        for (int k = 0; k < 4; k++) ep = fmaxf(ep, fabsf(pt->data[v * 4 + k] - (float)jnum(jat(jat(rp, v), k), 0)));
    CHECK(col && pt && jlen(rc) == (int)col->count && ec < 2e-3f && ep < 1e-6f, "cores iguais às do Blender (bytes %.2g, float %.2g)", ec, ep);
    // colors under Mirror + Subdivision: Blender's counts and mean
    int mo = bi_find_object(&s, "VCMirror");
    const Mesh* me = mo >= 0 ? object_eval_mesh(&s, &s.objects[mo]) : NULL;
    const MeshAttr* ma = me ? mesh_attr_find(me, "Col") : NULL;
    const JV* mc = jget(j, "mirror_counts");
    double mean[4] = { 0, 0, 0, 0 };
    for (uint32_t l = 0; ma && l < ma->count; l++)
        for (int k = 0; k < 4; k++) mean[k] += ma->data[l * 4 + k] / ma->count;
    float dm = 0.0f;
    for (int k = 0; k < 4; k++) dm = fmaxf(dm, fabsf((float)mean[k] - (float)jnum(jat(jget(j, "mirror_mean"), k), 0)));
    CHECK(me && ma && (int)me->vert_count == (int)jnum(jat(mc, 0), 0) && (int)me->face_count == (int)jnum(jat(mc, 1), 0) && dm < 5e-3f,
          "Mirror + Subdivision: %u vértices, %u faces, média da cor %.4f (Blender %.4f)", me ? me->vert_count : 0,
          me ? me->face_count : 0, mean[0], jnum(jat(jget(j, "mirror_mean"), 0), 0));
    // Masks
    static const char* const masks[2] = { "MaskObj", "MaskInv" };
    for (int i = 0; i < 2; i++) {
        int k = bi_find_object(&s, masks[i]);
        const Mesh* e = k >= 0 ? object_eval_mesh(&s, &s.objects[k]) : NULL;
        const JV* r = jget(j, masks[i]);
        CHECK(e && (int)e->vert_count == (int)jnum(jat(r, 0), 0) && (int)e->face_count == (int)jnum(jat(r, 1), 0),
              "%s: %u vértices, %u faces (Blender %d, %d)", masks[i], e ? e->vert_count : 0, e ? e->face_count : 0,
              (int)jnum(jat(r, 0), 0), (int)jnum(jat(r, 1), 0));
    }
    // the deformed target and cage first (the Armature), then what follows them
    static const char* const objs[4] = { "SDTarget", "Cage", "SDSource", "MDSource" };
    static const float tol[4] = { 1e-4f, 1e-4f, 0.01f, 0.05f }; // Blender's own binding (polygons; harmonic weights) differs
    for (int i = 0; i < 4; i++) {
        int k = bi_find_object(&s, objs[i]);
        const Mesh* e = k >= 0 ? object_eval_mesh(&s, &s.objects[k]) : NULL;
        char rest[64];
        snprintf(rest, sizeof rest, "%s_rest", objs[i]);
        float moved, er = vp_compare(e, jget(j, objs[i]), jget(j, rest), &moved);
        if (getenv("TLENDER_VP_VERBOSE")) printf("  %s: erro %.4f do Blender (movimento %.3f)\n", objs[i], er, moved);
        CHECK(er < tol[i] && moved > 0.2f, "%s: erro %.4f do Blender (movimento %.3f)", objs[i], er, moved);
    }
    // the modifiers' settings came in
    int sd = bi_find_object(&s, "SDSource"), mdo = bi_find_object(&s, "MDSource");
    int si = sd >= 0 ? mods_find(&s, sd, MOD_SURFACE_DEFORM) : -1, mi = mdo >= 0 ? mods_find(&s, mdo, MOD_MESH_DEFORM) : -1;
    CHECK(si >= 0 && s.mods.items[si].sdef.bound && s.mods.items[si].sdef.target == bi_find_object(&s, "SDTarget") &&
          fabsf(s.mods.items[si].sdef.falloff - 4.0f) < 1e-6f, "Surface Deform: alvo, vinculado, decaimento");
    CHECK(mi >= 0 && s.mods.items[mi].mdef.bound && s.mods.items[mi].mdef.object == bi_find_object(&s, "Cage") &&
          s.mods.items[mi].mdef.precision == 5, "Mesh Deform: gaiola, vinculado, precisão");
    // the Material Preview's resolver: a Color Attribute node reads its id
    MatPreviewBlock mb;
    int mat = scene_add_material(&s, "VCol");
    if (mat >= 0) {
        NodeTree* t = s.materials[mat].tree;
        int ca = t ? nodetree_add_node(t, NODE_COLOR_ATTRIBUTE, -300, 0) : -1;
        int bsdf = -1;
        for (int n = 0; t && n < t->node_count; n++)
            if (t->nodes[n].type == NODE_BSDF_PRINCIPLED) bsdf = n;
        if (ca >= 0 && bsdf >= 0) nodetree_link(t, ca, 0, bsdf, 0);
    }
    ok = matpreview_build(&s, &mb);
    CHECK(ok && mb.nattr == 1 && mb.attr_color[0] && mb.attr_name[0][0] == '\0', "Prévia do material: o Atributo de cor ganha um id");
    if (ok) matpreview_free(&mb);
    scene_clear(&s);
    j_free(j);
}

static void test_vpaint_all(void) {
    test_vpaint_brush();
    test_vpaint_modifiers();
    test_vpaint_blend();
}

// tlender_tests vpaint-scene <file.blend> <out.tlend>: a .blend imported and saved as a scene (the UI tests open it)
static int vpaint_scene(const char* blend, const char* out) {
    Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    opt.append = false;
    char err[256] = "";
    if (!blend_import_file(&s, blend, &opt, &imp, err, sizeof err)) {
        printf("importar: %s\n", err);
        return 1;
    }
    scene_evaluate(&s, -1);
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, out, err, sizeof err);
    printf("%s: %s\n", out, ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
