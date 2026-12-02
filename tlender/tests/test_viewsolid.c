// The Solid view of session V1 (wave 0.08): the depth of field of the 3D view against the render's thin lens
// (camera_blur_mm) and when a view shows it, the material channels Solid > Texture reads (matchannel.h) and their
// node programs (matpreview_build_channels), the view options of the texture's alpha / channel / DOF in the .tlend
// text. Included by test_core.c.
#include "dof_view.h"
#include "matchannel.h"
#include "matpreview.h"

static int vs_in(int type, const char* ident) {
    const NodeDef* d = node_def(type);
    for (int i = 0; d && i < d->nin; i++)
        if (!strcmp(socket_ident(&d->in[i]), ident)) return i;
    return -1;
}

static void test_viewsolid_dof(void) {
    printf("\n[vista Sólido: profundidade de campo da vista]\n");
    static Scene s;
    scene_init_default(&s);
    int ci = render_find_camera(&s);
    CHECK(ci >= 0, "a cena padrão tem câmera");
    if (ci < 0) return;
    Object* o = &s.objects[ci];
    o->cam.use_dof = true;
    o->cam.fstop = 1.4f;
    o->cam.focus_distance = 5.0f;
    o->cam.focus_object[0] = 0;
    o->cam_lens_mm = 50.0f;
    View3D v;
    view3d_init(&v);
    v.camera_view = true;
    v.shading = VP_MATERIAL;
    v.proj = mat4_identity();
    float sensor = camera_sensor_size(&o->cam);
    v.proj.m[0] = 2.0f * o->cam_lens_mm / sensor; // 1 / tan(half the horizontal field of view)
    const int pw = 1000;
    DofViewParams p;
    CHECK(dof_view_params(&s, &v, pw, &p) && p.camera == ci, "Prévia do material pela câmera mostra o DOF");
    float worst = 0;
    const float ds[] = { 0.7f, 1.0f, 2.0f, 4.0f, 5.0f, 6.0f, 10.0f, 40.0f, 400.0f };
    for (int i = 0; i < 9; i++) {
        float want = camera_blur_mm(&o->cam, o->cam_lens_mm, 5.0f, ds[i]) / sensor * pw;
        float got = dof_view_coc(&p, ds[i]);
        float e = fabsf(fabsf(got) - want) / fmaxf(want, 0.01f);
        worst = fmaxf(worst, e);
        if (ds[i] < 4.9f) CHECK(got < 0, "na frente do foco o círculo tem sinal negativo (d %.1f: %.3f)", ds[i], got);
    }
    CHECK(worst < 1e-3f, "perspectiva: o círculo da vista = o do render em pixels (erro relativo %.2g)", worst);
    // orthographic
    o->cam.type = CAM_ORTHO;
    o->cam.ortho_scale = 6.0f;
    v.proj.m[0] = 2.0f / o->cam.ortho_scale;
    CHECK(dof_view_params(&s, &v, pw, &p), "ortográfica também");
    worst = 0;
    for (int i = 0; i < 9; i++) {
        float want = camera_blur_mm(&o->cam, o->cam_lens_mm, 5.0f, ds[i]) / sensor * pw;
        worst = fmaxf(worst, fabsf(fabsf(dof_view_coc(&p, ds[i])) - want) / fmaxf(want, 0.01f));
    }
    CHECK(worst < 1e-3f, "ortográfica: o mesmo círculo do render (erro relativo %.2g)", worst);
    o->cam.type = CAM_PERSP;
    // which views show it
    v.shading = VP_SOLID;
    v.shade.dof = false;
    CHECK(!dof_view_params(&s, &v, pw, &p), "Sólido sem a opção: sem DOF");
    v.shade.dof = true;
    CHECK(dof_view_params(&s, &v, pw, &p), "Sólido com Profundidade de campo: com DOF");
    v.xray = true;
    CHECK(!dof_view_params(&s, &v, pw, &p), "raio X: sem DOF (como o Blender)");
    v.xray = false;
    v.camera_view = false;
    CHECK(!dof_view_params(&s, &v, pw, &p), "fora da vista da câmera: sem DOF");
    v.camera_view = true;
    o->cam.use_dof = false;
    CHECK(!dof_view_params(&s, &v, pw, &p), "câmera sem DOF: nada");
    o->cam.use_dof = true;
    o->cam.type = CAM_PANO;
    CHECK(!dof_view_params(&s, &v, pw, &p), "panorâmica: nada (o render tem)");
    scene_clear(&s);
}

static void test_viewsolid_channels(void) {
    printf("\n[vista Sólido: canais do material]\n");
    for (int c = 0; c < MCH_COUNT; c++)
        CHECK(mat_channel_name(c) && mat_channel_name(c)[0], "nome do canal %d", c);
    static Scene s;
    scene_init_empty(&s);
    int mi = scene_add_material(&s, "Canais");
    NodeTree* t = s.materials[mi].tree;
    int bsdf = mat_channel_shader(t);
    CHECK(bsdf >= 0 && t->nodes[bsdf].type == NODE_BSDF_PRINCIPLED, "o shader principal do material novo");
    if (bsdf < 0) return;
    int ib = vs_in(NODE_BSDF_PRINCIPLED, "Base Color"), im = vs_in(NODE_BSDF_PRINCIPLED, "Metallic");
    int ir = vs_in(NODE_BSDF_PRINCIPLED, "Roughness"), in = vs_in(NODE_BSDF_PRINCIPLED, "Normal");
    int ies = vs_in(NODE_BSDF_PRINCIPLED, "Emission Strength"), iec = vs_in(NODE_BSDF_PRINCIPLED, "Emission Color");
    t->nodes[bsdf].in[ib][0] = 0.2f, t->nodes[bsdf].in[ib][1] = 0.4f, t->nodes[bsdf].in[ib][2] = 0.6f;
    t->nodes[bsdf].in[im][0] = 0.75f;
    MatChannelSource src;
    mat_channel_source(t, MCH_BASE_COLOR, &src);
    CHECK(src.node < 0 && fabsf(src.value[1] - 0.4f) < 1e-6f && src.display == MCH_SHOW_COLOR,
          "Cor base constante: o valor, mostrado como cor");
    mat_channel_source(t, MCH_METALLIC, &src);
    CHECK(src.node < 0 && fabsf(src.value[0] - 0.75f) < 1e-6f && src.display == MCH_SHOW_DATA,
          "Metálico constante: o valor como dado");
    float shown[3];
    mat_channel_display_value(&src, src.value, shown);
    CHECK(fabsf(shown[0] - 0.75f) < 1e-3f, "dado: sem a curva de cor (%.3f)", shown[0]);
    // an image in the roughness, a normal map, the emission strength
    int tex = nodetree_add_node(t, NODE_TEX_IMAGE, -600, 0);
    nodetree_link(t, tex, 0, bsdf, ir);
    mat_channel_source(t, MCH_ROUGHNESS, &src);
    CHECK(src.node == tex, "Rugosidade de uma imagem: a saída da imagem (%d)", src.node);
    int nimg = nodetree_add_node(t, NODE_TEX_IMAGE, -900, -300), nm = nodetree_add_node(t, NODE_NORMAL_MAP, -600, -300);
    nodetree_link(t, nimg, 0, nm, vs_in(NODE_NORMAL_MAP, "Color"));
    nodetree_link(t, nm, 0, bsdf, in);
    mat_channel_source(t, MCH_NORMAL, &src);
    CHECK(src.node == nimg && src.display == MCH_SHOW_DATA, "Normal por um Mapa normal: a imagem dele, como dado");
    t->nodes[bsdf].in[ies][0] = 3.0f;
    t->nodes[bsdf].in[iec][0] = 1.0f;
    mat_channel_source(t, MCH_EMISSION, &src);
    CHECK(fabsf(src.scale - 3.0f) < 1e-6f, "Emissão vezes a força (%.2f)", src.scale);
    mat_channel_source(t, MCH_AO, &src);
    CHECK(src.node < 0 && src.value[0] == 1.0f, "sem imagem de AO: 1");
    // through a Mix Shader
    int mix = nodetree_add_node(t, NODE_MIX_SHADER, 200, 0);
    int out = -1;
    for (int k = 0; k < t->node_count; k++)
        if (t->nodes[k].type == NODE_OUTPUT_MATERIAL) out = k;
    nodetree_link(t, bsdf, 0, mix, 1);
    nodetree_link(t, mix, 0, out, 0);
    CHECK(mat_channel_shader(t) == bsdf, "atrás de um Misturar shader, o primeiro shader");
    // the programs: one record per material and channel
    int sp = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    object_set_material(&s.objects[sp], mi);
    MatPreviewBlock b;
    bool built = matpreview_build_channels(&s, &b, false);
    CHECK(built && b.per_mat == MCH_COUNT, "programas dos canais (%d por material)", built ? b.per_mat : -1);
    if (built) {
        int base = mi * MCH_COUNT;
        CHECK(b.ch_display[base + MCH_METALLIC] == MCH_SHOW_DATA && b.ch_display[base + MCH_BASE_COLOR] == MCH_SHOW_COLOR,
              "como cada canal aparece");
        matpreview_free(&b);
    }
    scene_clear(&s);
}

static void test_viewsolid_options(void) {
    printf("\n[vista Sólido: opções da vista]\n");
    View3D v;
    view3d_init(&v);
    CHECK(v.shade.tex_alpha == TEX_ALPHA_CLIP && fabsf(v.shade.tex_alpha_cutoff - 0.1f) < 1e-6f && v.shade.tex_channel == 0 &&
              !v.shade.dof,
          "padrões: recorte em 0,1 (o do Blender), imagem, sem DOF");
    v.shade.tex_alpha = TEX_ALPHA_DITHER;
    v.shade.tex_alpha_cutoff = 0.35f;
    v.shade.tex_channel = MCH_ROUGHNESS;
    v.shade.dof = true;
    char text[2048];
    view_options_write(&v, text, sizeof text);
    View3D w;
    view3d_init(&w);
    view_options_parse(&w, text);
    CHECK(w.shade.tex_alpha == TEX_ALPHA_DITHER && fabsf(w.shade.tex_alpha_cutoff - 0.35f) < 1e-4f &&
              w.shade.tex_channel == MCH_ROUGHNESS && w.shade.dof,
          "alfa, limiar, canal e DOF no texto do .tlend");
    view3d_init(&w);
    view_options_parse(&w, "talpha=9 tchan=99 tacut=7");
    CHECK(w.shade.tex_alpha == TEX_ALPHA_CLIP && w.shade.tex_channel == 0, "valores fora da faixa voltam ao padrão");
}

static void test_viewsolid_all(void) {
    test_viewsolid_dof();
    test_viewsolid_channels();
    test_viewsolid_options();
}

// A scene for the UI test: a cube with a JPEG 2000 base color and a noise roughness, a plane with a WebP image whose
// alpha clips, spheres at several depths and a camera with f/1.2 focused on the cube.
static int viewsolid_scene(const char* path) {
    static Scene s;
    scene_init_default(&s);
    int cube = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) cube = i;
    int mc = scene_add_material(&s, "Tijolo JP2");
    NodeTree* t = s.materials[mc].tree;
    int bsdf = mat_channel_shader(t);
    int img = nodetree_add_node(t, NODE_TEX_IMAGE, -500, 200), noise = nodetree_add_node(t, NODE_TEX_NOISE, -500, -200);
    snprintf(t->nodes[img].image, sizeof t->nodes[img].image, "%s/tests/data/imgfmt/jp2_q90.jp2", TLENDER_SOURCE_DIR);
    nodetree_link(t, img, 0, bsdf, vs_in(NODE_BSDF_PRINCIPLED, "Base Color"));
    nodetree_link(t, noise, 0, bsdf, vs_in(NODE_BSDF_PRINCIPLED, "Roughness"));
    if (cube >= 0) object_set_material(&s.objects[cube], mc);
    int plane = scene_add_primitive(&s, PRIM_PLANE, v3(0, 3, 1));
    s.objects[plane].rot.x = 1.5708f;
    s.objects[plane].scale = v3(2, 2, 2);
    int mp = scene_add_material(&s, "Folha WebP");
    NodeTree* tp = s.materials[mp].tree;
    int bp = mat_channel_shader(tp);
    int ip = nodetree_add_node(tp, NODE_TEX_IMAGE, -500, 0);
    snprintf(tp->nodes[ip].image, sizeof tp->nodes[ip].image, "%s/tests/data/imgfmt/webp_q90_rgba.webp", TLENDER_SOURCE_DIR);
    nodetree_link(tp, ip, 0, bp, vs_in(NODE_BSDF_PRINCIPLED, "Base Color"));
    nodetree_link(tp, ip, 1, bp, vs_in(NODE_BSDF_PRINCIPLED, "Alpha"));
    object_set_material(&s.objects[plane], mp);
    int ci = render_find_camera(&s);
    if (ci >= 0) { // spheres along the view: 3 and 6 m from the camera, then 20 and 35 m (beside the axis)
        vec3 cp = s.objects[ci].loc;
        float len = sqrtf(cp.x * cp.x + cp.y * cp.y + cp.z * cp.z);
        const float at[4] = { 3.5f, 6.5f, 20.0f, 35.0f }, side[4] = { -1.2f, 1.6f, -4.0f, 7.0f };
        for (int k = 0; k < 4; k++) {
            float u = at[k] / len;
            vec3 p = v3(cp.x * (1 - u) + side[k] * 0.7f, cp.y * (1 - u) + side[k] * 0.7f, cp.z * (1 - u) - 0.3f * k);
            scene_add_primitive(&s, PRIM_UV_SPHERE, p);
        }
        s.objects[ci].cam.use_dof = true;
        s.objects[ci].cam.fstop = 0.8f;
        s.objects[ci].cam.focus_distance = sqrtf(cp.x * cp.x + cp.y * cp.y + cp.z * cp.z);
    }
    scene_evaluate(&s, -1);
    static View3D view;
    view3d_init(&view);
    view.shading = VP_SOLID;
    view.solid_color = SOLID_COLOR_TEXTURE;
    view.shade.dof = true;
    char err[256] = "";
    bool ok = scene_save_file(&s, &view, path, err, sizeof err);
    printf("%s %s %s\n", ok ? "gravado" : "falhou", path, err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
