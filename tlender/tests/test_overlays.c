// Viewport shading, overlays and gizmos (overlay.h, studiolight.h): Blender's defaults, what a view draws in each
// shading and mode, Shift+Z, the selection outline's detection, the wireframe threshold, the Solid colors, the
// MatCaps / studio lights / HDRIs, the view options in the .tlend (v38) and the outline width in userpref.ini
// (included by test_core.c; `tlender_tests overlays`).
#include "overlay.h"
#include "studiolight.h"

static void test_overlays_defaults(void) {
    printf("sobreposições: padrões do Blender\n");
    View3D v;
    view3d_init(&v);
    CHECK(v.shading == VP_SOLID && v.solid_color == SOLID_COLOR_MATERIAL && !v.xray, "Sólido, cor Material, sem raio X");
    CHECK(v.shade.light == SHADING_LIGHT_STUDIO && v.shade.outline && v.shade.specular && !v.shade.cavity &&
              !v.shade.shadow && !v.shade.backface_culling,
          "Estúdio, contorno e especular ligados; cavidade, sombra e culling desligados");
    CHECK(fabsf(v.shade.single_color[0] - 0.8f) < 1e-6f && fabsf(v.shade.xray_alpha - 0.5f) < 1e-6f &&
              v.shade.xray_wire && v.shade.xray_alpha_wire == 0.0f,
          "cor única 0,8, raio X 0,5, aramado com raio X");
    CHECK(fabsf(v.shade.hdri_strength - 1.0f) < 1e-6f && fabsf(v.shade.hdri_blur - 0.5f) < 1e-6f && v.shade.hdri_opacity == 0.0f,
          "Prévia do material: força 1, desfoque 0,5, mundo invisível");
    CHECK(v.ov.show && v.show_grid && v.ov.axis_x && v.ov.axis_y && !v.ov.axis_z && v.ov.text_info && !v.ov.stats &&
              v.ov.cursor && v.ov.extras && v.ov.relations && v.ov.outline && v.ov.origins && !v.ov.origins_all &&
              !v.ov.wireframe && v.ov.wire_threshold == 1.0f && !v.ov.face_orientation && v.ov.sel_style == SEL_STYLE_OUTLINE,
          "overlays como os do Blender");
    CHECK(v.ov.edit_faces && v.ov.edit_centers && v.ov.edit_seams && v.ov.edit_sharp && v.ov.edit_crease && v.ov.edit_bevel &&
              !v.ov.edit_vnormals && !v.ov.edit_lnormals && !v.ov.edit_fnormals && fabsf(v.ov.normal_size - 0.1f) < 1e-6f,
          "overlays do Modo Edição");
    CHECK(v.gz.show && v.gz.navigate && v.gz.tool && v.gz.context && !v.gz.obj_move && !v.gz.obj_rotate && !v.gz.obj_scale &&
              v.gz.light_size && v.gz.camera_lens,
          "gizmos como os do Blender");
    CHECK(VP_HEADER_ORDER[0] == VP_WIREFRAME && VP_HEADER_ORDER[1] == VP_SOLID && VP_HEADER_ORDER[2] == VP_MATERIAL &&
              VP_HEADER_ORDER[3] == VP_RENDERED && VP_SOLID == 0 && VP_RENDERED == 1,
          "a ordem do cabeçalho e os valores antigos (Sólido 0, Renderizado 1)");
    CHECK(SOLID_COLOR_OBJECT == 0 && SOLID_COLOR_TEXTURE == 1 && SOLID_COLOR_UV_GRID == 2 && solid_color_textured(SOLID_COLOR_TEXTURE) &&
              solid_color_textured(SOLID_COLOR_UV_GRID) && !solid_color_textured(SOLID_COLOR_MATERIAL),
          "as cores antigas mantêm os valores");
}

static void test_overlays_visibility(void) {
    printf("sobreposições: o que cada vista desenha\n");
    View3D v;
    view3d_init(&v);
    OverlayVis a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_SOLID, false, false);
    CHECK(a.floor && a.axis[0] && a.axis[1] && !a.axis[2] && a.outline && !a.sel_wire && a.extras && a.relations && a.bones &&
              a.cursor && a.text_info && a.origins && !a.wireframe && a.shade_outline && !a.cavity && !a.shadow &&
              !a.depth_only_meshes && !a.edit_mesh,
          "Sólido padrão: guias, contorno da seleção, extras, contorno dos objetos");
    v.ov.show = false;
    v.shade.cavity = v.shade.shadow = true;
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_SOLID, false, true);
    CHECK(!a.floor && !a.outline && !a.extras && !a.bones && !a.cursor && !a.edit_mesh && !a.text_info && a.shade_outline &&
              a.cavity && a.shadow,
          "sobreposições desligadas: nada por cima, mas o sombreamento (contorno, cavidade, sombra) fica");
    v.ov.show = true;
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_SOLID, true, false);
    CHECK(!a.shade_outline && !a.cavity && !a.shadow && a.outline && shading_xray(&v.shade, VP_SOLID, true),
          "raio X: sem os efeitos de tela, com o contorno da seleção");
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_WIREFRAME, false, false);
    CHECK(a.wireframe && a.wire_opacity == 1.0f && !a.outline && !a.shade_outline && !a.depth_only_meshes &&
              shading_xray(&v.shade, VP_WIREFRAME, false),
          "Aramado: as arestas de tudo, raio X ligado, sem contorno (as selecionadas ficam na cor da seleção)");
    v.shade.xray_wire = false;
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_WIREFRAME, false, false);
    CHECK(a.depth_only_meshes && !shading_xray(&v.shade, VP_WIREFRAME, false), "Aramado sem raio X: as faces escondem arestas");
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_RENDERED, false, false);
    CHECK(a.depth_only_meshes && a.outline && a.floor && a.extras && !a.shade_outline && !a.cavity,
          "Renderizado: overlays por cima da imagem, ocultos pela profundidade das malhas");
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_MATERIAL, false, false);
    CHECK(a.outline && !a.shade_outline && !a.depth_only_meshes, "Prévia do material: sem os efeitos do Sólido");
    v.ov.sel_style = SEL_STYLE_WIRE;
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_SOLID, false, false);
    CHECK(!a.outline && a.sel_wire, "seleção por arestas (o jeito antigo)");
    v.ov.sel_style = SEL_STYLE_BOTH;
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_SOLID, false, false);
    CHECK(a.outline && a.sel_wire, "contorno e arestas");
    v.ov.outline = false;
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_SOLID, false, false);
    CHECK(!a.outline && !a.sel_wire, "sem destaque da seleção");
    v.ov.wireframe = true;
    v.ov.wire_opacity = 0.4f;
    v.ov.wire_threshold = 0.7f;
    v.ov.fade_inactive = true;
    v.ov.face_orientation = true;
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_SOLID, false, false);
    CHECK(a.wireframe && fabsf(a.wire_opacity - 0.4f) < 1e-6f && fabsf(a.wire_threshold - 0.7f) < 1e-6f && !a.fade_inactive &&
              a.face_orientation,
          "aramado por cima com opacidade e limiar; esmaecer só no Modo Edição");
    a = overlay_visibility(&v.ov, &v.shade, v.show_grid, v.show_bones, VP_SOLID, false, true);
    CHECK(a.fade_inactive && a.edit_mesh && a.edit_faces && a.edit_seams, "Modo Edição: esmaecer e os overlays da malha");
    a = overlay_visibility(&v.ov, &v.shade, false, false, VP_WIREFRAME, false, false);
    CHECK(!a.floor && !a.bones && !a.face_orientation, "sem piso, sem ossos; orientação das faces fora do Aramado");
}

static void test_overlays_gizmos(void) {
    printf("sobreposições: gizmos\n");
    ViewGizmos g;
    gizmos_defaults(&g);
    GizmoVis v = gizmo_visibility(&g, MANIP_ROTATE);
    CHECK(v.navigate && v.manip_kinds == MANIP_ROTATE && v.light_size && v.camera_lens, "a ferramenta Rotacionar");
    v = gizmo_visibility(&g, 0);
    CHECK(v.manip_kinds == 0, "ferramenta Selecionar: sem manipulador");
    g.obj_move = g.obj_scale = true;
    v = gizmo_visibility(&g, 0);
    CHECK(v.manip_kinds == (MANIP_MOVE | MANIP_SCALE), "gizmos de objeto sem ferramenta (Mover + Escalar)");
    g.tool = false;
    v = gizmo_visibility(&g, MANIP_ROTATE);
    CHECK(v.manip_kinds == (MANIP_MOVE | MANIP_SCALE), "Ferramentas ativas desligado: só os de objeto");
    g.context = false;
    v = gizmo_visibility(&g, 0);
    CHECK(!v.light_size && !v.camera_lens && v.navigate, "Objeto ativo desligado: sem os de luz e câmera");
    g.show = false;
    v = gizmo_visibility(&g, MANIP_ALL);
    CHECK(!v.navigate && v.manip_kinds == 0 && !v.light_size, "gizmos desligados: nenhum");
}

static void test_overlays_toggle(void) {
    printf("sobreposições: Shift+Z\n");
    int shading = VP_MATERIAL, prev = VP_SOLID;
    shading_toggle(&shading, &prev, VP_WIREFRAME);
    CHECK(shading == VP_WIREFRAME && prev == VP_MATERIAL, "para o aramado, lembrando a Prévia do material");
    shading_toggle(&shading, &prev, VP_WIREFRAME);
    CHECK(shading == VP_MATERIAL && prev == VP_WIREFRAME, "de volta");
    shading = VP_WIREFRAME;
    prev = VP_WIREFRAME;
    shading_toggle(&shading, &prev, VP_WIREFRAME);
    CHECK(shading == VP_SOLID, "sem anterior válido: Sólido");
}

static void test_overlays_colors(void) {
    printf("sobreposições: cores do Sólido\n");
    float a[3], b[3], c[3];
    overlay_random_color("Cube", a);
    overlay_random_color("Cube", b);
    overlay_random_color("Cube.001", c);
    CHECK(a[0] == b[0] && a[1] == b[1] && a[2] == b[2], "aleatória: a mesma para o mesmo nome");
    CHECK(fabsf(a[0] - c[0]) + fabsf(a[1] - c[1]) + fabsf(a[2] - c[2]) > 0.05f, "nomes parecidos, cores diferentes");
    float mx = fmaxf(a[0], fmaxf(a[1], a[2])), mn = fminf(a[0], fminf(a[1], a[2]));
    CHECK(fabsf(mx - 0.9f) < 1e-4f && fabsf((mx - mn) / mx - 0.5f) < 1e-3f, "saturação 0,5 e valor 0,9");

    static Scene s;
    scene_init_default(&s);
    int cube = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) cube = i;
    CHECK(cube >= 0, "cubo da cena padrão");
    if (cube < 0) return;
    Object* o = &s.objects[cube];
    ViewShading sh;
    shading_defaults(&sh);
    float rgb[3], met, rough;
    int mi = object_material(o, 0);
    CHECK(mi >= 0, "o cubo tem material");
    if (mi >= 0) {
        NodeTree* t = s.materials[mi].tree;
        int p = nodetree_surface_principled(t);
        t->nodes[p].in[0][0] = 0.2f;
        t->nodes[p].in[0][1] = 0.4f;
        t->nodes[p].in[0][2] = 0.6f;
        t->nodes[p].in[1][0] = 0.7f;
        t->nodes[p].in[2][0] = 0.25f;
    }
    overlay_object_color(&s, o, 0, SOLID_COLOR_MATERIAL, &sh, rgb, &met, &rough);
    CHECK(fabsf(rgb[0] - 0.2f) < 1e-6f && fabsf(rgb[2] - 0.6f) < 1e-6f && fabsf(met - 0.7f) < 1e-6f && fabsf(rough - 0.25f) < 1e-6f,
          "Material: cor base, metálico e rugosidade do Principled");
    o->color[0] = 0.1f;
    overlay_object_color(&s, o, 0, SOLID_COLOR_OBJECT, &sh, rgb, &met, &rough);
    CHECK(rgb[0] == 0.1f && met == 0.0f && rough == 0.5f, "Objeto: a cor do objeto");
    sh.single_color[1] = 0.3f;
    overlay_object_color(&s, o, 0, SOLID_COLOR_SINGLE, &sh, rgb, &met, &rough);
    CHECK(rgb[1] == 0.3f, "Única");
    overlay_object_color(&s, o, 0, SOLID_COLOR_ATTRIBUTE, &sh, rgb, &met, &rough);
    CHECK(rgb[0] == 1.0f && rgb[1] == 1.0f, "Atributo: branco (sem atributos de cor)");
    overlay_object_color(&s, o, 0, SOLID_COLOR_RANDOM, &sh, rgb, &met, &rough);
    overlay_random_color(o->name, a);
    CHECK(rgb[0] == a[0] && rgb[2] == a[2], "Aleatória pelo nome");
    CHECK(!overlay_object_per_slot(o, SOLID_COLOR_MATERIAL, VP_SOLID), "um slot: um draw");
    o->slot_count = 2;
    o->mat_slots[1] = -1;
    CHECK(overlay_object_per_slot(o, SOLID_COLOR_MATERIAL, VP_SOLID) && overlay_object_per_slot(o, SOLID_COLOR_OBJECT, VP_MATERIAL) &&
              !overlay_object_per_slot(o, SOLID_COLOR_OBJECT, VP_SOLID),
          "dois slots: por slot no Material e na Prévia do material");
    overlay_object_color(&s, o, 1, SOLID_COLOR_MATERIAL, &sh, rgb, &met, &rough);
    CHECK(rgb[0] == 0.1f, "slot vazio: a cor do objeto");
    CHECK(!overlay_object_has_image(&s, o), "sem imagem: a Prévia do material desenha sem textura");
    scene_clear(&s);
}

static void test_overlays_outline(void) {
    printf("sobreposições: contorno da seleção\n");
    enum { W = 24, H = 16 };
    static uint32_t ids[W * H], out[W * H];
    memset(ids, 0, sizeof ids);
    uint32_t sel = overlay_outline_id(3, false), act = overlay_outline_id(5, true);
    CHECK(sel == 8 && act == 13 && (act & 1) && !(sel & 1), "ids: (índice + 1) * 2, ímpar no ativo");
    for (int y = 4; y < 12; y++)
        for (int x = 3; x < 10; x++) ids[y * W + x] = sel; // a selected object
    for (int y = 4; y < 12; y++)
        for (int x = 10; x < 18; x++) ids[y * W + x] = act; // the active one touching it
    overlay_outline_detect(ids, W, H, 1, out);
    CHECK(out[8 * W + 3] == sel && out[8 * W + 2] == sel, "a borda do selecionado: um pixel de cada lado");
    CHECK(out[8 * W + 5] == 0 && out[0] == 0 && out[8 * W + 1] == 0, "dentro e longe: sem contorno");
    CHECK(out[8 * W + 9] == act && out[8 * W + 10] == act, "entre os dois, o ativo ganha");
    CHECK(out[4 * W + 12] == act && out[3 * W + 12] == act && out[2 * W + 12] == 0, "em cima do ativo");
    int count1 = 0, count2 = 0;
    for (int i = 0; i < W * H; i++) count1 += out[i] != 0;
    overlay_outline_detect(ids, W, H, 2, out);
    for (int i = 0; i < W * H; i++) count2 += out[i] != 0;
    CHECK(out[8 * W + 1] == sel && out[8 * W + 4] == sel && out[8 * W + 6] == 0 && count2 > count1,
          "largura 2: dois pixels de cada lado");
    memset(ids, 0, sizeof ids);
    overlay_outline_detect(ids, W, H, 1, out);
    int any = 0;
    for (int i = 0; i < W * H; i++) any |= out[i] != 0;
    CHECK(!any, "nada selecionado: nada");
}

static void test_overlays_wire(void) {
    printf("sobreposições: limiar do aramado\n");
    Mesh m;
    memset(&m, 0, sizeof m);
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_CUBE);
    uint32_t* keep = malloc(sizeof(uint32_t) * (m.edge_count + 1));
    uint32_t all = overlay_wire_edges(&m, 1.0f, keep), zero = overlay_wire_edges(&m, 0.0f, keep);
    CHECK(all == m.edge_count && m.edge_count == 12 && zero == 12, "cubo: as 12 arestas (90 graus) mesmo com limiar 0");
    free(keep);
    mesh_free(&m);
    // A 4 x 4 grid, flat: only the border stays below 1
    memset(&m, 0, sizeof m);
    mesh_reset(&m);
    for (int y = 0; y <= 4; y++)
        for (int x = 0; x <= 4; x++) mesh_add_vert(&m, v3((float)x, (float)y, 0.0f));
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            uint32_t f[4] = { (uint32_t)(y * 5 + x), (uint32_t)(y * 5 + x + 1), (uint32_t)((y + 1) * 5 + x + 1), (uint32_t)((y + 1) * 5 + x) };
            mesh_add_face(&m, f, 4);
        }
    mesh_rebuild(&m);
    keep = malloc(sizeof(uint32_t) * (m.edge_count + 1));
    uint32_t n1 = overlay_wire_edges(&m, 1.0f, keep), n9 = overlay_wire_edges(&m, 0.9f, keep);
    CHECK(n1 == 40 && n9 == 16, "grade plana: 40 arestas, com limiar 0,9 só as 16 da borda (%u, %u)", n1, n9);
    // Bend one row up by 45 degrees: its fold shows from threshold 0.5
    for (int x = 0; x <= 4; x++) m.co[4 * 5 + x] = v3((float)x, 3.0f + 0.7071f, 0.7071f);
    mesh_rebuild(&m);
    uint32_t n6 = overlay_wire_edges(&m, 0.6f, keep), n4 = overlay_wire_edges(&m, 0.4f, keep);
    CHECK(n6 == 16 + 4 && n4 == 16, "dobra de 45 graus: aparece com limiar 0,6, some com 0,4 (%u, %u)", n6, n4);
    free(keep);
    mesh_free(&m);
}

static void test_overlays_file(void) {
    printf("sobreposições: opções da vista no .tlend (v38)\n");
    View3D v, w;
    view3d_init(&v);
    v.shading = VP_MATERIAL;
    v.shading_prev = VP_WIREFRAME;
    v.solid_color = SOLID_COLOR_RANDOM;
    v.shade.light = SHADING_LIGHT_MATCAP;
    v.shade.matcap = 5;
    v.shade.matcap_flip = true;
    v.shade.single_color[2] = 0.25f;
    v.shade.cavity = true;
    v.shade.cavity_type = CAVITY_BOTH;
    v.shade.hdri = 3;
    v.shade.hdri_rotation = 1.25f;
    v.ov.stats = true;
    v.ov.sel_style = SEL_STYLE_BOTH;
    v.ov.wire_threshold = 0.375f;
    v.ov.edit_lnormals = true;
    v.gz.obj_rotate = true;
    v.gz.navigate = false;
    v.show_grid = false;
    char text[4096];
    size_t len = view_options_write(&v, text, sizeof text);
    CHECK(len > 100 && len < sizeof text - 1, "texto (%zu bytes)", len);
    view3d_init(&w);
    view_options_parse(&w, text);
    CHECK(w.shading == VP_MATERIAL && w.shading_prev == VP_WIREFRAME && w.solid_color == SOLID_COLOR_RANDOM &&
              w.shade.light == SHADING_LIGHT_MATCAP && w.shade.matcap == 5 && w.shade.matcap_flip &&
              w.shade.single_color[2] == 0.25f && w.shade.cavity && w.shade.cavity_type == CAVITY_BOTH && w.shade.hdri == 3 &&
              fabsf(w.shade.hdri_rotation - 1.25f) < 1e-6f && w.ov.stats && w.ov.sel_style == SEL_STYLE_BOTH &&
              w.ov.wire_threshold == 0.375f && w.ov.edit_lnormals && w.gz.obj_rotate && !w.gz.navigate && !w.show_grid,
          "ida e volta do texto");
    view3d_init(&w);
    view_options_parse(&w, "futuro=7 shading=9 color=-3 light=2 selstyle=8 lixo cull=1");
    CHECK(w.shading == VP_SOLID && w.solid_color == SOLID_COLOR_MATERIAL && w.shade.light == SHADING_LIGHT_FLAT &&
              w.ov.sel_style == SEL_STYLE_OUTLINE && w.shade.backface_culling,
          "chaves desconhecidas e valores fora da faixa");

    static Scene s, r;
    scene_init_default(&s);
    char err[256] = "";
    const char* path = "tlender_test_overlays.tlend";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    scene_init_empty(&r);
    view3d_init(&w);
    ok = ok && scene_load_file(&r, &w, path, err, sizeof err);
    CHECK(ok && w.shading == VP_MATERIAL && w.shade.matcap == 5 && w.ov.sel_style == SEL_STYLE_BOTH && !w.gz.navigate,
          "o arquivo guarda as opções da vista (%s)", err);
    scene_clear(&r);
    // Without the line (an older file): the view keeps what it had
    FILE* f = fopen(path, "rb");
    char* data = NULL;
    long n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        data = malloc((size_t)n + 1);
        n = (long)fread(data, 1, (size_t)n, f);
        data[n] = 0;
        fclose(f);
    }
    f = data ? fopen(path, "wb") : NULL;
    if (f) {
        for (char* line = data; *line;) {
            char* end = strchr(line, '\n');
            size_t l = end ? (size_t)(end - line) + 1 : strlen(line);
            if (line == data) fputs("TLENDER 33\n", f);
            else if (strncmp(line, "viewopts ", 9) != 0) fwrite(line, 1, l, f);
            line += l;
        }
        fclose(f);
    }
    free(data);
    scene_init_empty(&r);
    view3d_init(&w);
    ok = scene_load_file(&r, &w, path, err, sizeof err);
    CHECK(ok && w.shading == VP_SOLID && w.solid_color == SOLID_COLOR_MATERIAL && w.gz.navigate, "v33 abre (%s)", err);
    scene_clear(&r);
    scene_clear(&s);
    tl_remove_file(path);

    // The outline width in userpref.ini (Blender's theme Outline Width), 1..5
    Prefs a, b;
    prefs_default(&a);
    CHECK(a.outline_width == 1, "largura do contorno: 1 px");
    a.outline_width = 3;
    const char* pp = "tlender_test_overlays.ini";
    CHECK(prefs_save(&a, pp), "salvar userpref");
    prefs_default(&b);
    CHECK(prefs_load(&b, pp) && b.outline_width == 3, "ler userpref");
    f = fopen(pp, "w");
    if (f) {
        fputs("[viewport]\noutline_width = 40\n", f);
        fclose(f);
    }
    prefs_default(&b);
    prefs_load(&b, pp);
    CHECK(b.outline_width == 5, "presa em 5");
    tl_remove_file(pp);
}

static void test_overlays_studio(void) {
    printf("sobreposições: MatCaps, luzes de estúdio e HDRIs\n");
    CHECK(matcap_count() >= 12 && studio_light_count() >= 4 && studio_hdri_count() >= 6, "o conjunto (%d, %d, %d)",
          matcap_count(), studio_light_count(), studio_hdri_count());
    enum { S = 32 };
    static uint32_t a[S * S], b[S * S];
    matcap_render(0, S, a);
    matcap_render(0, S, b);
    CHECK(memcmp(a, b, sizeof a) == 0, "MatCap determinístico");
    bool opaque = true;
    for (int i = 0; i < S * S; i++) opaque &= (a[i] >> 24) == 255;
    CHECK(opaque, "MatCap opaco (a borda estendida)");
    float c[3];
    int normal = -1;
    for (int i = 0; i < matcap_count(); i++)
        if (strcmp(matcap_name(i), "Verificar normais") == 0) normal = i;
    CHECK(normal >= 0, "MatCap de normais");
    if (normal >= 0) {
        matcap_shade(normal, v3(0, 0, 1), c);
        CHECK(fabsf(c[0] - 0.5f) < 1e-6f && fabsf(c[1] - 0.5f) < 1e-6f && c[2] == 1.0f, "normais: o centro é (0,5, 0,5, 1)");
        matcap_shade(normal, v3(0, 1, 0), c);
        CHECK(c[1] == 1.0f, "normais: o topo é verde");
    }
    float top[3], bottom[3];
    matcap_shade(0, v3_norm(v3(-0.45f, 0.55f, 0.7f)), top);
    matcap_shade(0, v3_norm(v3(0.3f, -0.8f, 0.5f)), bottom);
    CHECK(top[0] > bottom[0] + 0.1f, "argila: clara sob a luz de cima à esquerda");
    // Studio: lit side brighter than the shadow side
    const StudioLight* sl = studio_light_get(0);
    float gray[3] = { 0.8f, 0.8f, 0.8f }, spec[3] = { 0.05f, 0.05f, 0.05f }, lit[3], dark[3];
    vec3 key = v3_norm(v3(sl->dir[0][0], sl->dir[0][1], sl->dir[0][2]));
    studio_light_shade(sl, key, gray, spec, 0.5f, lit);
    studio_light_shade(sl, v3_scale(key, -1.0f), gray, spec, 0.5f, dark);
    CHECK(lit[0] > dark[0] + 0.2f && dark[0] > 0.0f, "estúdio: o lado da luz mais claro, a sombra com luz ambiente");
    CHECK(studio_light_get(-5) == studio_light_get(0) && studio_light_get(999) == studio_light_get(studio_light_count() - 1),
          "índices presos");
    // HDRI: the blurred world approaches its irradiance-like average; rotation turns the lobes about Z
    const StudioHdri* h = studio_hdri_get(0);
    float e_up[3], e_down[3];
    studio_hdri_irradiance(h, v3(0, 0, 1), e_up);
    studio_hdri_irradiance(h, v3(0, 0, -1), e_down);
    CHECK(e_up[2] > e_down[2] && e_down[0] > 0.0f, "irradiância: mais clara para cima, positiva embaixo");
    vec3 sun = v3_norm(v3(h->lobe_dir[0][0], h->lobe_dir[0][1], h->lobe_dir[0][2]));
    float sharp[3], soft[3];
    studio_hdri_eval(h, sun, 0.0f, sharp);
    studio_hdri_eval(h, sun, 1.0f, soft);
    CHECK(sharp[0] > soft[0] * 5.0f, "o sol: brilhante nítido, espalhado desfocado (%.1f, %.2f)", sharp[0], soft[0]);
    StudioHdri rot;
    studio_hdri_rotate(h, TL_PI * 0.5f, &rot);
    CHECK(rot.lobe_count == h->lobe_count && fabsf(rot.lobe_dir[0][0] + h->lobe_dir[0][1]) < 1e-5f &&
              fabsf(rot.lobe_dir[0][1] - h->lobe_dir[0][0]) < 1e-5f && rot.lobe_dir[0][2] == h->lobe_dir[0][2],
          "girar 90 graus em Z");
    float rs[3];
    studio_hdri_eval(&rot, v3(-sun.y, sun.x, sun.z), 0.0f, rs);
    CHECK(fabsf(rs[0] - sharp[0]) < 1e-3f * sharp[0], "o sol girado está no lugar girado");
    // Previews: transparent outside the disk, opaque in the middle
    studio_preview_render(2, 1, S, a);
    CHECK((a[0] >> 24) == 0 && (a[(S / 2) * S + S / 2] >> 24) == 255, "miniatura: um disco");
}

static void test_overlays_keymap(void) {
    printf("sobreposições: atalhos\n");
    Keymap km;
    keymap_default(&km);
    char t[64];
    keymap_format_chord(km.chord[KM_SHADING_PIE][0], t, sizeof t);
    CHECK(strcmp(t, "Z") == 0, "Z: o pie de sombreamento (%s)", t);
    keymap_format_chord(km.chord[KM_SHADING_WIRE_TOGGLE][0], t, sizeof t);
    CHECK(strcmp(t, "Shift+Z") == 0, "Shift+Z: alternar aramado (%s)", t);
    keymap_format_chord(km.chord[KM_OVERLAYS_TOGGLE][0], t, sizeof t);
    CHECK(strcmp(t, "Shift+Alt+Z") == 0, "Shift+Alt+Z: alternar sobreposições (%s)", t);
    int other = -1;
    CHECK(keymap_conflict(&km, KM_SHADING_PIE, 0, &other) < 0 && keymap_conflict(&km, KM_SHADING_WIRE_TOGGLE, 0, &other) < 0 &&
              keymap_conflict(&km, KM_OVERLAYS_TOGGLE, 0, &other) < 0,
          "sem conflitos");
}

static void test_overlays_all(void) {
    test_overlays_defaults();
    test_overlays_visibility();
    test_overlays_gizmos();
    test_overlays_toggle();
    test_overlays_colors();
    test_overlays_outline();
    test_overlays_wire();
    test_overlays_file();
    test_overlays_studio();
    test_overlays_keymap();
}
