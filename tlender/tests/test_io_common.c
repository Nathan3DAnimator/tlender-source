// Shared code of the interchange formats (tlender_tests io; included by test_core.c): axis conversion, the format
// table, appending an import scene (names, references, nothing changed on failure), materials <-> PBR and paths.
#include "io_common.h"
#include "io_formats.h"

static vec3 io_t_apply(mat4 m, vec3 v) {
    return v3(m.m[0] * v.x + m.m[4] * v.y + m.m[8] * v.z, m.m[1] * v.x + m.m[5] * v.y + m.m[9] * v.z,
              m.m[2] * v.x + m.m[6] * v.y + m.m[10] * v.z);
}

static bool io_t_near3(vec3 a, vec3 b) { return fabsf(a.x - b.x) < 1e-6f && fabsf(a.y - b.y) < 1e-6f && fabsf(a.z - b.z) < 1e-6f; }

static void test_io_axes(void) {
    // OBJ/glTF/FBX (-Z forward, Y up): the file's up goes to +Z, its forward (-Z) to +Y, X stays
    mat4 m = io_axis_to_tlender(IO_AXIS_NEG_Z, IO_AXIS_Y);
    CHECK(io_t_near3(io_t_apply(m, v3(0, 1, 0)), v3(0, 0, 1)), "Y para cima vira Z");
    CHECK(io_t_near3(io_t_apply(m, v3(0, 0, -1)), v3(0, 1, 0)), "-Z para frente vira Y");
    CHECK(io_t_near3(io_t_apply(m, v3(1, 0, 0)), v3(1, 0, 0)), "X fica");
    mat4 back = io_axis_from_tlender(IO_AXIS_NEG_Z, IO_AXIS_Y);
    CHECK(io_t_near3(io_t_apply(back, io_t_apply(m, v3(0.3f, -2, 5))), v3(0.3f, -2, 5)), "ida e volta");
    mat4 id = io_axis_to_tlender(IO_AXIS_Y, IO_AXIS_Z);
    CHECK(io_t_near3(io_t_apply(id, v3(1, 2, 3)), v3(1, 2, 3)), "Y/Z = identidade");
    mat4 bad = io_axis_to_tlender(IO_AXIS_Z, IO_AXIS_NEG_Z);
    CHECK(io_t_near3(io_t_apply(bad, v3(1, 2, 3)), v3(1, 2, 3)), "par inválido = identidade");
    // Every valid pair is a rotation (determinant 1)
    int rotations = 0, pairs = 0;
    for (int f = 0; f < IO_AXIS_COUNT; f++)
        for (int u = 0; u < IO_AXIS_COUNT; u++) {
            if (f % 3 == u % 3) continue;
            pairs++;
            mat4 r = io_axis_to_tlender((IoAxis)f, (IoAxis)u);
            vec3 x = io_t_apply(r, v3(1, 0, 0)), y = io_t_apply(r, v3(0, 1, 0)), z = io_t_apply(r, v3(0, 0, 1));
            rotations += fabsf(v3_dot(v3_cross(x, y), z) - 1.0f) < 1e-6f;
        }
    CHECK(rotations == pairs && pairs == 24, "24 pares, todos rotações (%d/%d)", rotations, pairs);
}

static void test_io_format_table(void) {
    int n = io_format_count(IO_CAT_DEFAULT) + io_format_count(IO_CAT_SPECIAL);
    CHECK(n == IO_FMT_COUNT, "tabela com todos os formatos (%d)", n);
    for (int i = 0; i < IO_FMT_COUNT; i++) {
        const IoFormat* f = io_format((IoFormatId)i);
        CHECK(f && f->id == i, "formato %d no lugar", i);
        if (!f) continue;
        CHECK(!f->can_import || f->import_file || i == IO_FMT_BLEND, "%s importa com função", f->name);
        CHECK(!f->can_export || f->export_file || i == IO_FMT_BLEND, "%s exporta com função", f->name);
        IoImportOptions io;
        IoExportOptions eo;
        io_format_defaults(f, &io, &eo);
        CHECK(io.forward % 3 != io.up % 3 && eo.forward % 3 != eo.up % 3, "%s: eixos padrão válidos", f->name);
    }
    CHECK(io_format_for_path("C:/a/b.GLTF") == io_format(IO_FMT_GLTF), "extensão .gltf");
    CHECK(io_format_for_path("x.glb") == io_format(IO_FMT_GLTF), "extensão .glb");
    CHECK(io_format_for_path("x.usdz") == io_format(IO_FMT_USD), "extensão .usdz");
    CHECK(io_format_for_path("x.fbx") == io_format(IO_FMT_FBX), "extensão .fbx");
    CHECK(io_format_for_path("x.abc") == io_format(IO_FMT_ABC), "extensão .abc");
    CHECK(io_format_for_path("x.stl") == io_format(IO_FMT_STL), "extensão .stl");
    CHECK(io_format_for_path("pasta.obj/arquivo") == NULL, "ponto na pasta não conta");
}

static void test_io_merge(void) {
    Scene s;
    scene_init_default(&s);
    int objects = s.object_count, materials = s.material_count;
    Scene tmp;
    scene_init_empty(&tmp);
    // Two objects, one named like the default cube, a material named like the default one and a parent link
    int a = scene_add_primitive(&tmp, PRIM_CUBE, v3(0, 0, 0));
    int b = scene_add_primitive(&tmp, PRIM_CUBE, v3(2, 0, 0));
    scene_rename_object(&tmp, a, "Cube");
    scene_rename_object(&tmp, b, "Filho");
    tmp.objects[b].parent = a;
    IoPbr pbr;
    io_pbr_default(&pbr);
    snprintf(pbr.name, sizeof pbr.name, "%s", s.material_count ? s.materials[0].name : "Material");
    int mi = io_material_from_pbr(&tmp, &pbr);
    CHECK(mi == 0, "material no tmp");
    object_set_material(&tmp.objects[a], mi);
    IoImportOptions opt;
    io_import_options_default(&opt);
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    char err[256] = "";
    bool ok = io_import_finish(&s, &tmp, &opt, &rep, err, sizeof err);
    CHECK(ok, "anexar: %s", err);
    CHECK(s.object_count == objects + 2, "2 objetos novos (%d)", s.object_count - objects);
    CHECK(rep.objects == 2 && rep.meshes == 2 && rep.materials == 1, "relatório %d/%d/%d", rep.objects, rep.meshes,
          rep.materials);
    const Object* cube = &s.objects[objects];
    const Object* child = &s.objects[objects + 1];
    CHECK(strcmp(cube->name, "Cube.001") == 0, "nome repetido ganha .001 (%s)", cube->name);
    CHECK(child->parent == objects, "pai remapeado (%d)", child->parent);
    CHECK(s.material_count == materials + 1, "material anexado");
    if (materials > 0) CHECK(strcmp(s.materials[materials].name, s.materials[0].name) != 0, "material com nome novo");
    CHECK(cube->mat_slots[0] == materials, "slot remapeado (%d)", cube->mat_slots[0]);
    CHECK(cube->selected && child->selected && s.active == objects, "importados selecionados, raiz ativa");
    int selected_old = 0;
    for (int i = 0; i < objects; i++) selected_old += s.objects[i].selected;
    CHECK(selected_old == 0, "os de antes desmarcados");
    CHECK(tmp.object_count == 0 && tmp.material_count == 0, "tmp vazio");
    scene_clear(&s);
}

static void test_io_pbr(void) {
    Scene s;
    scene_init_empty(&s);
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "Pbr");
    p.base_color[0] = 0.2f;
    p.metallic = 0.7f;
    p.roughness = 0.3f;
    p.emission_strength = 2.0f;
    snprintf(p.base_color_tex.path, sizeof p.base_color_tex.path, "C:/tex/base.png");
    p.base_color_tex.scale[0] = 2.0f;
    p.base_color_tex.offset[1] = 0.5f;
    // glTF-style: roughness in G and metallic in B of one image
    snprintf(p.roughness_tex.path, sizeof p.roughness_tex.path, "C:/tex/orm.png");
    p.roughness_tex.channel = 1;
    p.roughness_tex.non_color = true;
    p.metallic_tex = p.roughness_tex;
    p.metallic_tex.channel = 2;
    snprintf(p.alpha_tex.path, sizeof p.alpha_tex.path, "C:/tex/base.png");
    p.alpha_tex.channel = 3;
    p.alpha_tex.scale[0] = 2.0f;
    p.alpha_tex.offset[1] = 0.5f;
    snprintf(p.normal_tex.path, sizeof p.normal_tex.path, "C:/tex/normal.png");
    p.normal_strength = 0.7f;
    int mi = io_material_from_pbr(&s, &p);
    CHECK(mi >= 0, "material criado");
    if (mi < 0) return;
    const NodeTree* t = s.materials[mi].tree;
    int images = 0, separates = 0, mappings = 0, nmaps = 0;
    for (int i = 0; i < t->node_count; i++) {
        images += t->nodes[i].type == NODE_TEX_IMAGE;
        separates += t->nodes[i].type == NODE_SEPARATE_COLOR;
        mappings += t->nodes[i].type == NODE_MAPPING;
        nmaps += t->nodes[i].type == NODE_NORMAL_MAP;
    }
    CHECK(images == 3, "3 imagens (base compartilhada com o alfa, ORM, normal): %d", images);
    CHECK(separates == 1 && mappings == 1 && nmaps == 1, "1 Separar cor, 1 Mapeamento, 1 Mapa normal (%d, %d, %d)",
          separates, mappings, nmaps);
    int pb = nodetree_surface_principled(t), ln = nodetree_input_link(t, pb, 5); // Normal
    CHECK(ln >= 0 && t->nodes[t->links[ln].from].type == NODE_NORMAL_MAP, "Mapa normal ligado à normal do Principled");
    IoPbr q;
    io_pbr_from_material(&s.materials[mi], &q);
    CHECK(!q.approximated, "sem aproximação");
    CHECK(fabsf(q.base_color[0] - 0.2f) < 1e-6f && fabsf(q.metallic - 0.7f) < 1e-6f && fabsf(q.roughness - 0.3f) < 1e-6f,
          "valores voltam");
    CHECK(fabsf(q.emission_strength - 2.0f) < 1e-6f, "emissão volta");
    CHECK(strcmp(q.base_color_tex.path, "C:/tex/base.png") == 0 && q.base_color_tex.channel == -1, "cor base");
    CHECK(q.base_color_tex.scale[0] == 2.0f && q.base_color_tex.offset[1] == 0.5f, "transformação da UV volta");
    CHECK(strcmp(q.roughness_tex.path, "C:/tex/orm.png") == 0 && q.roughness_tex.channel == 1 && q.roughness_tex.non_color,
          "rugosidade no G");
    CHECK(q.metallic_tex.channel == 2, "metálico no B");
    CHECK(q.alpha_tex.channel == 3 && strcmp(q.alpha_tex.path, "C:/tex/base.png") == 0, "alfa da imagem");
    CHECK(strcmp(q.normal_tex.path, "C:/tex/normal.png") == 0 && q.normal_tex.non_color && fabsf(q.normal_strength - 0.7f) < 1e-6f,
          "mapa normal volta com a força");
    // A tree a PBR description cannot say
    NodeTree* w = s.materials[mi].tree;
    int noise = nodetree_add_node(w, NODE_TEX_NOISE, -900, 0);
    nodetree_link(w, noise, 0, nodetree_surface_principled(w), 2); // Roughness <- Noise Fac
    io_pbr_from_material(&s.materials[mi], &q);
    CHECK(q.approximated, "árvore com ruído é aproximada");
    scene_clear(&s);
}

static void test_io_paths(void) {
    char out[512];
    io_dirname("C:/a/b/c.fbx", out, sizeof out);
    CHECK(strcmp(out, "C:/a/b") == 0, "dirname (%s)", out);
    io_dirname("c.fbx", out, sizeof out);
    CHECK(strcmp(out, ".") == 0, "dirname sem pasta (%s)", out);
    io_resolve_path("C:/a", "tex/x.png", out, sizeof out);
    CHECK(strcmp(out, "C:/a/tex/x.png") == 0, "relativo (%s)", out);
    io_resolve_path("C:/a", "./x.png", out, sizeof out);
    CHECK(strcmp(out, "C:/a/x.png") == 0, "./ (%s)", out);
    io_resolve_path("C:/a", "//x.png", out, sizeof out);
    CHECK(strcmp(out, "C:/a/x.png") == 0, "// do Blender (%s)", out);
    io_resolve_path("C:/a", "D:\\y.png", out, sizeof out);
    CHECK(strcmp(out, "D:\\y.png") == 0, "absoluto (%s)", out);
    io_image_path_for_export("C:\\proj\\tex\\a.png", "C:/proj/out.fbx", IO_PATH_AUTO, out, sizeof out);
    CHECK(strcmp(out, "tex\\a.png") == 0, "automático dentro da pasta (%s)", out);
    io_image_path_for_export("C:/other/a.png", "C:/proj/out.fbx", IO_PATH_AUTO, out, sizeof out);
    CHECK(strcmp(out, "C:/other/a.png") == 0, "automático fora da pasta (%s)", out);
    io_image_path_for_export("C:/other/a.png", "C:/proj/sub/out.fbx", IO_PATH_RELATIVE, out, sizeof out);
    CHECK(strcmp(out, "../../other/a.png") == 0, "relativo com .. (%s)", out);
    io_image_path_for_export("C:/proj/a.png", "C:/proj/out.fbx", IO_PATH_RELATIVE, out, sizeof out);
    CHECK(strcmp(out, "a.png") == 0, "relativo na mesma pasta (%s)", out);
    io_image_path_for_export("D:/a.png", "C:/proj/out.fbx", IO_PATH_RELATIVE, out, sizeof out);
    CHECK(strcmp(out, "D:/a.png") == 0, "outro disco fica absoluto (%s)", out);
}

static void test_io_common_all(void) {
    printf("== Formatos de troca (comum) ==\n");
    test_io_axes();
    test_io_format_table();
    test_io_merge();
    test_io_pbr();
    test_io_paths();
}
