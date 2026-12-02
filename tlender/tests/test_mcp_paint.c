// MCP tests of the paint tools (tlender_tests mcp-paint). Included by test_core.c after test_mcp.c, test_mcp_mesh.c
// (mcp_t_json, mcp_t_call_refused) and test_mcp_view.c (mcp_t_has, mcp_t_picture, mcp_t_view, mcp_t_cover).
#include "imageout.h"
#include "io_gltf_internal.h"
#include "mcp_paint.h"
#include "packfile.h"
#include "texcomp.h"
#include "texpaint.h"

// A host with a plane "Plano" (2 x 2 m, its UVs over the whole 0..1 square) and the program's image provider.
static McpHost mcp_t_paint_host(Scene* s) {
    scene_init_empty(s);
    texpaint_image_provider_install();
    texpaint_set_provider_scene(s);
    McpHost h = mcp_t_host(s, MCP_ACCESS_EDIT);
    bool e = false;
    char* t = mcp_t_tool(&h, "create_object", "{\"type\":\"plane\",\"name\":\"Plano\"}", &e);
    CHECK(!e, "o plano: %s", t);
    free(t);
    return h;
}

static void mcp_t_paint_end(Scene* s) {
    texpaint_set_provider_scene(NULL);
    scene_clear(s);
}

// The texel (x, y from the bottom) of a channel's composite of the object's first set.
static bool mcp_t_texel(Scene* s, const char* object, int ch, int x, int y, float out[4]) {
    TexProject* p = texproject_find(s, object);
    const TexPlane* pl = p && p->set_count ? texcomp_channel(s, p, &p->sets[0], ch) : NULL;
    if (pl) texplane_fetch(pl, 0, x, y, out);
    return pl != NULL;
}

static bool mcp_t_rgb(Scene* s, const char* object, int ch, int x, int y, float r, float g, float b) {
    float v[4] = { -1, -1, -1, -1 };
    bool ok = mcp_t_texel(s, object, ch, x, y, v) && fabsf(v[0] - r) < 0.006f && fabsf(v[1] - g) < 0.006f && fabsf(v[2] - b) < 0.006f;
    if (!ok) printf("    texel %d,%d = %.3f %.3f %.3f (esperado %.3f %.3f %.3f)\n", x, y, v[0], v[1], v[2], r, g, b);
    return ok;
}

// The app's undo of the paint data (app.c: undo_capture and the restore of an UndoState).
static TexPaintData* mcp_t_tex_state(const Scene* s) { return s->tex ? texpaint_data_copy(s->tex) : NULL; }

static void mcp_t_tex_undo(Scene* s, TexPaintData* before) {
    if (!before) before = calloc(1, sizeof *before);
    texpaint_data_restore(s, before);
    texpaint_images_stale(s);
}

static void mcp_t_paint_refused(McpHost* h, const char* tool, const char* args, const char* words) {
    TexPaintData* d = h->scene->tex;
    uint32_t uid = d ? d->next_uid : 0;
    int materials = h->scene->material_count, projects = d ? d->count : 0;
    mcp_t_call_refused(h, tool, args, words);
    d = h->scene->tex;
    CHECK(h->scene->material_count == materials && (d ? d->count : 0) == projects && (!uid || (d && d->next_uid == uid)),
          "%s %.120s: nada criado", tool, args);
}

static int mcp_t_link_image(Scene* s, int material, const char* socket, char* key, size_t cap) {
    NodeTree* t = s->materials[material].tree;
    int b = nodetree_surface_principled(t);
    const NodeDef* d = b >= 0 ? node_def(t->nodes[b].type) : NULL;
    for (int i = 0; d && i < d->nin; i++) {
        if (strcmp(d->in[i].name, socket) != 0) continue;
        int l = nodetree_input_link(t, b, i);
        if (l < 0) return 0;
        snprintf(key, cap, "%s", t->nodes[t->links[l].from].image);
        return 1;
    }
    return 0;
}

static void test_mcp_texture_create(const char* tmp) {
    printf("MCP: texture_create (projeto sem arquivo, ligado ao material), get_texture\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    int obj = mcp_t_find(&s, "Plano");
    if (obj < 0) {
        mcp_t_paint_end(&s);
        return;
    }
    g_mcp_undos = 0;
    // a mesh without UVs says what to call
    bool e = false;
    free(mcp_t_tool(&h, "create_mesh", "{\"name\":\"SemUV\",\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1,2]]}", &e));
    CHECK(!e, "a malha sem UV");
    g_mcp_undos = 0;
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"SemUV\"}", "uv_unwrap");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Nada\"}", "list_objects");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Plano\",\"resolution\":1000}", "power of two");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Plano\",\"resolution\":8192}", "4096");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Plano\",\"resolution\":64}", "128");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Plano\",\"template\":\"x\"}", "pbr_metal_rough");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Plano\",\"channels\":[\"cor\"]}", "basecolor");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Plano\",\"base_color\":[2,0,0]}", "base_color");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Plano\",\"roughness\":\"a\"}", "roughness");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Plano\",\"channels\":[\"basecolor\"],\"metallic\":1}", "metallic");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Plano\",\"path\":\"C:/x.png\"}", "no \"path\"");
    mcp_t_paint_refused(&h, "get_texture", "{\"object\":\"Plano\"}", "texture_create");
    CHECK(g_mcp_undos == 0, "recusas sem passo");

    TexPaintData* before = mcp_t_tex_state(&s);
    double t0 = tl_time_seconds();
    char* t = mcp_t_tool(&h, "texture_create", "{\"object\":\"Plano\",\"base_color\":[0,0,1],\"roughness\":0.8}", &e);
    double dt = tl_time_seconds() - t0;
    printf("    (texture_create 1024: %.3f s)\n", dt);
    CHECK(!e && strstr(t, "\"size\":[1024,1024]") && strstr(t, "\"basecolor\":\"texset:") && g_mcp_undos == 1 && dt < 0.5, "criado: %s", t);
    free(t);
    TexProject* p = texproject_find(&s, "Plano");
    CHECK(p && p->set_count == 1 && p->bound && p->sets[0].width == 1024 && p->sets[0].layer_count == 1, "o projeto");
    int mat = object_material(&s.objects[obj], 0);
    char key[TL_IMAGE_PATH_LEN] = "", want[TL_IMAGE_PATH_LEN] = "x";
    if (p) texpaint_image_key(p, &p->sets[0], TCH_BASE_COLOR, want, sizeof want);
    CHECK(mat >= 0 && mcp_t_link_image(&s, mat, "Base Color", key, sizeof key) && strcmp(key, want) == 0, "ligado ao material: %s", key);
    CHECK(mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 512, 512, 0, 0, 1) && mcp_t_rgb(&s, "Plano", TCH_ROUGHNESS, 5, 5, 0.8f, 0.8f, 0.8f), "o preenchimento");
    mcp_t_paint_refused(&h, "texture_create", "{\"object\":\"Plano\"}", "replace");

    // get_texture: a picture and numbers, in the read only access
    h.access = MCP_ACCESS_READ;
    int w = 0, hh = 0;
    char text[4096];
    uint8_t* img = mcp_t_picture(&h, "get_texture", "{\"object\":\"Plano\",\"max_size\":256}", &w, &hh, text, sizeof text);
    CHECK(img && w == 256 && hh == 256 && img[4 * (128 * 256 + 128) + 2] > 250 && img[4 * (128 * 256 + 128)] < 5 &&
              strstr(text, "\"mean\":[0,0,1") && strstr(text, "\"covered\":1"),
          "get_texture azul: %s", text);
    free(img);
    mcp_t_call_refused(&h, "get_texture", "{\"object\":\"Plano\",\"channel\":\"emissive\"}", "has no \"emissive\"");
    mcp_t_call_refused(&h, "get_texture", "{\"object\":\"Plano\",\"max_size\":4096}", "1024");
    mcp_t_call_refused(&h, "get_texture", "{\"object\":\"Plano\",\"set\":\"nada\"}", "set");
    h.access = MCP_ACCESS_EDIT;

    // render_view shows the texture
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Plano\",\"resolution\":256,\"base_color\":[0.9,0.05,0.05],\"replace\":true}", &e));
    CHECK(!e && s.tex->count == 1, "replace");
    free(mcp_t_tool(&h, "set_world", "{\"color\":[1,1,1],\"strength\":1}", &e));
    double cx = 9, cy = 9;
    img = mcp_t_view(&h, "{\"views\":[\"top\"],\"object\":\"Plano\",\"max_size\":128,\"samples\":4}", &w, &hh, text, sizeof text);
    double cover = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy) : 0;
    CHECK(cover > 0.3, "render_view mostra o vermelho da textura: cobre %.3f; %s", cover, text);
    free(img);

    // the .tlend keeps the project and its texels
    char path[1300], err[256] = "";
    snprintf(path, sizeof path, "%s/mcp_paint.tlend", tmp);
    View3D vw;
    view3d_init(&vw);
    CHECK(scene_save_file(&s, &vw, path, err, sizeof err), "gravar (%s)", err);
    static Scene s2;
    CHECK(scene_load_file(&s2, &vw, path, err, sizeof err), "abrir (%s)", err);
    texpaint_set_provider_scene(&s2);
    CHECK(mcp_t_rgb(&s2, "Plano", TCH_BASE_COLOR, 128, 128, 0.9f, 0.05f, 0.05f), "a cor volta do arquivo");
    scene_clear(&s2);
    texpaint_set_provider_scene(&s);

    // undo: back to no project
    mcp_t_tex_undo(&s, before);
    CHECK(!texproject_find(&s, "Plano"), "desfazer tira o projeto");
    mcp_t_paint_end(&s);
}

static void test_mcp_texture_layer(void) {
    printf("MCP: texture_layer\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    bool e = false;
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Plano\",\"resolution\":256,\"base_color\":[1,0,0]}", &e));
    CHECK(!e, "o projeto");
    g_mcp_undos = 0;
    mcp_t_paint_refused(&h, "texture_layer", "{\"object\":\"Plano\"}", "add, active, visible or remove");
    mcp_t_paint_refused(&h, "texture_layer", "{\"object\":\"Plano\",\"add\":{\"type\":\"folder\"}}", "paint or fill");
    mcp_t_paint_refused(&h, "texture_layer", "{\"object\":\"Plano\",\"add\":{\"type\":\"fill\",\"fill\":{\"emissive\":[1,0,0]}}}", "has no \"emissive\"");
    mcp_t_paint_refused(&h, "texture_layer", "{\"object\":\"Plano\",\"add\":{\"type\":\"paint\",\"fill\":{\"roughness\":1}}}", "fill layer");
    mcp_t_paint_refused(&h, "texture_layer", "{\"object\":\"Plano\",\"add\":{\"type\":\"fill\",\"blend\":\"x\"}}", "blend");
    mcp_t_paint_refused(&h, "texture_layer", "{\"object\":\"Plano\",\"add\":{\"type\":\"fill\"},\"remove\":\"nada\"}", "no layer");
    mcp_t_paint_refused(&h, "texture_layer", "{\"object\":\"Plano\",\"active\":7}", "no layer");
    mcp_t_paint_refused(&h, "texture_layer", "{\"object\":\"Plano\",\"visible\":{\"nada\":false}}", "no layer");
    CHECK(g_mcp_undos == 0, "recusas sem passo");
    char* t = mcp_t_tool(&h, "texture_layer", "{\"object\":\"Plano\",\"add\":{\"type\":\"fill\",\"name\":\"Verde\",\"fill\":{\"basecolor\":[0,1,0]}}}", &e);
    CHECK(!e && strstr(t, "\"name\":\"Verde\"") && g_mcp_undos == 1, "camada verde: %s", t);
    free(t);
    CHECK(mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 100, 100, 0, 1, 0), "o verde por cima");
    t = mcp_t_tool(&h, "texture_layer", "{\"object\":\"Plano\",\"visible\":{\"Verde\":false}}", &e);
    CHECK(!e && g_mcp_undos == 2 && mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 100, 100, 1, 0, 0), "escondida: %s", t);
    free(t);
    TexPaintData* before = mcp_t_tex_state(&s);
    t = mcp_t_tool(&h, "texture_layer", "{\"object\":\"Plano\",\"visible\":{\"Verde\":true},\"remove\":1}", &e);
    TexProject* p = texproject_find(&s, "Plano");
    CHECK(!e && g_mcp_undos == 3 && p && p->sets[0].layer_count == 1 && mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 100, 100, 0, 1, 0),
          "um passo para mostrar e remover a de baixo: %s", t);
    free(t);
    mcp_t_tex_undo(&s, before);
    p = texproject_find(&s, "Plano");
    CHECK(p && p->sets[0].layer_count == 2 && mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 100, 100, 1, 0, 0), "desfeito");
    // the same value again: no step
    t = mcp_t_tool(&h, "texture_layer", "{\"object\":\"Plano\",\"visible\":{\"Verde\":false}}", &e);
    CHECK(!e && g_mcp_undos == 3, "nada mudou, sem passo: %s", t);
    free(t);
    t = mcp_t_tool(&h, "texture_layer", "{\"object\":\"Plano\",\"add\":{\"type\":\"paint\",\"opacity\":0.5,\"blend\":\"multiply\"}}", &e);
    p = texproject_find(&s, "Plano");
    CHECK(!e && p->sets[0].layer_count == 3 && p->sets[0].layers[p->sets[0].active].type == TLT_PAINT &&
              p->sets[0].layers[p->sets[0].active].blend[TCH_BASE_COLOR] == TBM_MULTIPLY,
          "camada de pintura ativa: %s", t);
    free(t);
    mcp_t_paint_end(&s);
}

// The composite of a channel of the object's first set, as one number (every texel).
static uint64_t mcp_t_tex_hash(Scene* s, const char* object, int ch) {
    TexProject* p = texproject_find(s, object);
    int w = 0, h = 0;
    uint8_t* rgba = p && p->set_count ? texcomp_channel_rgba8(s, p, &p->sets[0], ch, 0, &w, &h) : NULL;
    uint64_t v = 1469598103934665603ull;
    for (size_t i = 0; rgba && i < (size_t)w * h * 4; i++) v = (v ^ rgba[i]) * 1099511628211ull;
    free(rgba);
    return rgba ? v : 0;
}

#define MCP_T_UV "{\"object\":\"Plano\",\"mode\":\"uv\",\"values\":{\"basecolor\":[1,0,0]},"

// A paint call of n copies of the same dab (radius 1: the whole square).
static void mcp_t_paint_many(McpHost* h, int n, const char* words) {
    size_t cap = (size_t)n * 8 + 200;
    char* a = malloc(cap);
    size_t len = (size_t)snprintf(a, cap, MCP_T_UV "\"radius\":1,\"points\":[0.5,0.5");
    for (int i = 1; i < n; i++) len += (size_t)snprintf(a + len, cap - len, ",0.5,0.5");
    snprintf(a + len, cap - len, "]}");
    mcp_t_paint_refused(h, "paint", a, words);
    free(a);
}

static void test_mcp_paint_uv(const char* tmp) {
    printf("MCP: paint por UV (texels exatos, render_view, desfazer, .tlend)\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    bool e = false;
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5,0.5],\"radius\":0.1}", "texture_create");
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Plano\",\"base_color\":[0,0,1]}", &e));
    CHECK(!e, "o projeto");
    free(mcp_t_tool(&h, "set_world", "{\"color\":[1,1,1],\"strength\":1}", &e));
    g_mcp_undos = 0;
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5],\"radius\":0.1}", "2 numbers");
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[],\"radius\":0.1}", "2 numbers");
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5,1.5],\"radius\":0.1}", "points[1]");
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5,0.5]}", "\"radius\"");
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5,0.5],\"radius\":0}", "\"radius\"");
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5,0.5],\"radius\":0.1,\"opacity\":2}", "\"opacity\"");
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5,0.5],\"radius\":0.1,\"hardness\":-1}", "\"hardness\"");
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5,0.5],\"radius\":0.1,\"layer\":\"nada\"}", "no layer");
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5,0.5],\"radius\":0.1,\"path\":\"a.png\"}", "no \"path\"");
    mcp_t_paint_refused(&h, "paint", "{\"object\":\"Plano\",\"mode\":\"tela\",\"points\":[0.5,0.5],\"radius\":0.1,\"values\":{\"basecolor\":[1,0,0]}}",
                        "uv or surface");
    mcp_t_paint_refused(&h, "paint", "{\"object\":\"Plano\",\"mode\":\"uv\",\"points\":[0.5,0.5],\"radius\":0.1}", "\"values\"");
    mcp_t_paint_refused(&h, "paint", "{\"object\":\"Plano\",\"mode\":\"uv\",\"points\":[0.5,0.5],\"radius\":0.1,\"values\":{\"emissive\":[1,0,0]}}",
                        "has no \"emissive\"");
    mcp_t_paint_refused(&h, "paint", "{\"object\":\"Plano\",\"mode\":\"uv\",\"points\":[0.5,0.5],\"radius\":0.1,\"values\":{\"roughness\":[1,0,0]}}",
                        "values.roughness");
    mcp_t_paint_many(&h, 20001, "at most 20000");
    mcp_t_paint_many(&h, 4000, "too much for one call");
    CHECK(g_mcp_undos == 0, "recusas sem passo");
    uint64_t clean = mcp_t_tex_hash(&s, "Plano", TCH_BASE_COLOR);
    TexPaintData* before = mcp_t_tex_state(&s);
    char* t = mcp_t_tool(&h, "paint", MCP_T_UV "\"points\":[0.5,0.5],\"radius\":0.1,\"hardness\":1}", &e);
    JsonDoc d;
    double texels = 0;
    if (!e && mcp_t_json(t, &d)) {
        texels = json_get_num(&d.root, "texels", 0);
        json_free(&d);
    }
    // a circle of 102.4 texels of radius: pi r^2 = 32942
    CHECK(!e && fabs(texels - 32942) < 200 && g_mcp_undos == 1, "pintado: %s", t);
    free(t);
    CHECK(mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 512, 512, 1, 0, 0) && mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 613, 512, 1, 0, 0) &&
              mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 616, 512, 0, 0, 1) && mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 590, 590, 0, 0, 1),
          "o círculo vermelho no centro, o resto azul");
    int w = 0, hh = 0;
    char text[4096];
    uint8_t* img = mcp_t_picture(&h, "get_texture", "{\"object\":\"Plano\",\"max_size\":256}", &w, &hh, text, sizeof text);
    CHECK(img && w == 256 && img[4 * (128 * 256 + 128)] > 250 && img[4 * (128 * 256 + 128) + 2] < 5 && img[4 * (20 * 256 + 20) + 2] > 250,
          "get_texture: centro vermelho, canto azul");
    free(img);
    double cx = 9, cy = 9;
    img = mcp_t_view(&h, "{\"views\":[\"top\"],\"object\":\"Plano\",\"max_size\":128,\"samples\":4}", &w, &hh, text, sizeof text);
    double cover = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy) : 0;
    CHECK(cover > 0.003 && cover < 0.1 && fabs(cx) < 0.05 && fabs(cy) < 0.05, "render_view: vermelho no centro (cobre %.3f em %.2f %.2f)", cover,
          cx, cy);
    free(img);
    // save and open
    char path[1300], err[256] = "";
    snprintf(path, sizeof path, "%s/mcp_paint_uv.tlend", tmp);
    View3D vw;
    view3d_init(&vw);
    uint64_t painted = mcp_t_tex_hash(&s, "Plano", TCH_BASE_COLOR);
    CHECK(scene_save_file(&s, &vw, path, err, sizeof err), "gravar (%s)", err);
    static Scene s2;
    CHECK(scene_load_file(&s2, &vw, path, err, sizeof err), "abrir (%s)", err);
    texpaint_set_provider_scene(&s2);
    CHECK(painted != clean && mcp_t_tex_hash(&s2, "Plano", TCH_BASE_COLOR) == painted, "a pintura volta do .tlend");
    scene_clear(&s2);
    texpaint_set_provider_scene(&s);
    // undo gives back every texel, redo the paint
    TexPaintData* after = mcp_t_tex_state(&s);
    mcp_t_tex_undo(&s, before);
    CHECK(mcp_t_tex_hash(&s, "Plano", TCH_BASE_COLOR) == clean, "desfeito: os texels de antes");
    mcp_t_tex_undo(&s, after);
    CHECK(mcp_t_tex_hash(&s, "Plano", TCH_BASE_COLOR) == painted, "refeito");
    // direction: u to the right, v up (seen from the top); two dabs over each other do not build past the opacity
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Plano\",\"base_color\":[0,0,1],\"replace\":true}", &e));
    t = mcp_t_tool(&h, "paint", MCP_T_UV "\"points\":[0.25,0.75,0.25,0.75],\"radius\":0.1,\"hardness\":1,\"opacity\":0.5}", &e);
    CHECK(!e && mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 256, 768, 0.5f, 0, 0.5f), "opacidade 0.5, sem acumular: %s", t);
    free(t);
    free(mcp_t_tool(&h, "paint", MCP_T_UV "\"points\":[0.25,0.75],\"radius\":0.15,\"hardness\":1}", &e));
    img = mcp_t_view(&h, "{\"views\":[\"top\"],\"object\":\"Plano\",\"max_size\":128,\"samples\":4}", &w, &hh, text, sizeof text);
    cover = img && w == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy) : 0;
    CHECK(cover > 0.005 && cx < -0.1 && cy > 0.1, "u para a direita, v para cima: %.2f %.2f", cx, cy);
    free(img);
    // a soft brush: half way from the center to the edge of a hardness 0 dab is half of it; two channels at once
    t = mcp_t_tool(&h, "paint",
                   "{\"object\":\"Plano\",\"mode\":\"uv\",\"points\":[0.75,0.25],\"radius\":0.125,\"hardness\":0,"
                   "\"values\":{\"basecolor\":[1,0,0],\"roughness\":1}}",
                   &e);
    CHECK(!e && mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 768 + 64, 256, 0.5f, 0, 0.5f) && mcp_t_rgb(&s, "Plano", TCH_ROUGHNESS, 768, 256, 1, 1, 1),
          "pincel macio e dois canais: %s", t);
    free(t);
    // a layer's mask: black when new, the paint reveals
    free(mcp_t_tool(&h, "texture_layer", "{\"object\":\"Plano\",\"add\":{\"type\":\"fill\",\"name\":\"Verde\",\"fill\":{\"basecolor\":[0,1,0]}}}",
                    &e));
    g_mcp_undos = 0;
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5,0.5],\"radius\":0.1,\"mask\":true}", "{\"mask\"");
    t = mcp_t_tool(&h, "paint",
                   "{\"object\":\"Plano\",\"mode\":\"uv\",\"points\":[0.5,0.5],\"radius\":0.1,\"hardness\":1,\"mask\":true,\"values\":{\"mask\":1}}",
                   &e);
    CHECK(!e && g_mcp_undos == 1 && mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 512, 512, 0, 1, 0) &&
              mcp_t_rgb(&s, "Plano", TCH_BASE_COLOR, 900, 900, 0, 0, 1),
          "máscara: %s", t);
    free(t);
    // a folder takes no paint
    TexProject* p = texproject_find(&s, "Plano");
    texset_add_layer(texpaint_data(&s), &p->sets[0], TLT_FOLDER, "Pasta");
    mcp_t_paint_refused(&h, "paint", MCP_T_UV "\"points\":[0.5,0.5],\"radius\":0.1,\"layer\":\"Pasta\"}", "folder");
    // the time of 1000 dabs on 2048
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Plano\",\"resolution\":2048,\"replace\":true}", &e));
    size_t cap = 1000 * 40 + 200;
    char* a = malloc(cap);
    size_t n = (size_t)snprintf(a, cap, MCP_T_UV "\"radius\":0.02,\"points\":[");
    for (int i = 0; i < 1000; i++)
        n += (size_t)snprintf(a + n, cap - n, "%s%.4f,%.4f", i ? "," : "", 0.05 + 0.9 * (i % 40) / 39.0, 0.05 + 0.9 * (i / 40) / 24.0);
    snprintf(a + n, cap - n, "]}");
    double t0 = tl_time_seconds();
    t = mcp_t_tool_big(&h, "paint", a, &e);
    double dt = tl_time_seconds() - t0;
    printf("    (paint: 1000 toques em 2048 em %.3f s)\n", dt);
    CHECK(!e && dt < 1.0, "1000 toques: %.3f s: %.300s", dt, t);
    free(t);
    free(a);
    mcp_t_paint_end(&s);
}

// The texel of the first set whose surface point is nearest to `at` (mesh space).
static bool mcp_t_texel_near(Scene* s, const char* object, vec3 at, int* x, int* y) {
    TexProject* p = texproject_find(s, object);
    const Mesh* m = p ? texcomp_mesh(s, p, NULL) : NULL;
    if (!m) return false;
    const TexSet* ts = &p->sets[0];
    TexPosMap* pm = texposmap_build(m, ts->slot, ts->width, ts->height, ts->tiles, 1, 0);
    float best = 1e30f;
    for (int ty = 0; pm && ty < ts->height; ty++)
        for (int tx = 0; tx < ts->width; tx++) {
            vec3 pos;
            if (!texposmap_point(pm, 0, tx, ty, &pos, NULL)) continue;
            float dist = v3_len(v3_sub(pos, at));
            if (dist < best) best = dist, *x = tx, *y = ty;
        }
    texposmap_free(pm);
    return best < 0.1f;
}

#define MCP_T_SF "{\"object\":\"Esfera\",\"mode\":\"surface\",\"hardness\":1,\"values\":{\"basecolor\":[1,0,0]},"

static void test_mcp_paint_surface(void) {
    printf("MCP: paint por ponto 3D (só o lado de fora; backface; mundo e malha)\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    bool e = false;
    char* t = mcp_t_tool(&h, "create_object", "{\"type\":\"sphere\",\"name\":\"Esfera\",\"location\":[10,0,0]}", &e);
    CHECK(!e, "a esfera: %s", t);
    free(t);
    t = mcp_t_tool(&h, "texture_create", "{\"object\":\"Esfera\",\"resolution\":256,\"base_color\":[0,0,1]}", &e);
    CHECK(!e, "a textura da esfera: %s", t);
    free(t);
    int fx = 0, fy = 0, bx = 0, by = 0;
    CHECK(mcp_t_texel_near(&s, "Esfera", v3(0, -1, 0), &fx, &fy) && mcp_t_texel_near(&s, "Esfera", v3(0, 1, 0), &bx, &by),
          "os texels da frente e de trás");
    g_mcp_undos = 0;
    mcp_t_paint_refused(&h, "paint", MCP_T_SF "\"points\":[10,-1],\"radius\":0.5}", "3 numbers");
    mcp_t_paint_refused(&h, "paint", MCP_T_SF "\"points\":[10,-9,0],\"radius\":0.5}", "from the surface");
    mcp_t_paint_refused(&h, "paint", MCP_T_SF "\"points\":[10,-1,0],\"radius\":0.5,\"space\":\"tela\"}", "world");
    CHECK(g_mcp_undos == 0, "recusas sem passo");
    uint64_t clean = mcp_t_tex_hash(&s, "Esfera", TCH_BASE_COLOR);
    TexPaintData* before = mcp_t_tex_state(&s);
    // a dab that holds the whole ball: only the side that faces the dab's normal
    t = mcp_t_tool(&h, "paint", MCP_T_SF "\"points\":[10,-1,0],\"radius\":2.5}", &e);
    CHECK(!e && g_mcp_undos == 1 && mcp_t_rgb(&s, "Esfera", TCH_BASE_COLOR, fx, fy, 1, 0, 0) &&
              mcp_t_rgb(&s, "Esfera", TCH_BASE_COLOR, bx, by, 0, 0, 1),
          "só o lado de fora: %s", t);
    free(t);
    int w = 0, hh = 0;
    char text[4096];
    free(mcp_t_tool(&h, "set_world", "{\"color\":[1,1,1],\"strength\":1}", &e));
    uint8_t* img = mcp_t_view(&h, "{\"views\":[\"front\"],\"object\":\"Esfera\",\"max_size\":128,\"samples\":4}", &w, &hh, text, sizeof text);
    double front = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, NULL, NULL) : 0;
    free(img);
    img = mcp_t_view(&h, "{\"views\":[\"back\"],\"object\":\"Esfera\",\"max_size\":128,\"samples\":4}", &w, &hh, text, sizeof text);
    double back = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, NULL, NULL) : 1;
    free(img);
    CHECK(front > 0.1 && back < 0.01, "render_view: vermelho na frente (%.3f), não atrás (%.3f)", front, back);
    mcp_t_tex_undo(&s, before);
    CHECK(mcp_t_tex_hash(&s, "Esfera", TCH_BASE_COLOR) == clean, "desfeito");
    t = mcp_t_tool(&h, "paint", MCP_T_SF "\"points\":[10,-1,0],\"radius\":2.5,\"backface\":true}", &e);
    CHECK(!e && mcp_t_rgb(&s, "Esfera", TCH_BASE_COLOR, bx, by, 1, 0, 0), "com backface, também atrás: %s", t);
    free(t);
    // a small dab, in the mesh's own space
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Esfera\",\"resolution\":256,\"base_color\":[0,0,1],\"replace\":true}", &e));
    t = mcp_t_tool(&h, "paint", MCP_T_SF "\"points\":[0,1.05,0],\"radius\":0.3,\"space\":\"local\"}", &e);
    CHECK(!e && mcp_t_texel_near(&s, "Esfera", v3(0, 1, 0), &bx, &by) && mcp_t_rgb(&s, "Esfera", TCH_BASE_COLOR, bx, by, 1, 0, 0) &&
              mcp_t_rgb(&s, "Esfera", TCH_BASE_COLOR, fx, fy, 0, 0, 1) && strstr(t, "\"missed\":0"),
          "um toque pequeno no espaço da malha: %s", t);
    free(t);
    mcp_t_paint_end(&s);
}

// --- decal ------------------------------------------------------------------------------------------------------------

// {"object":object, "png_base64":the bytes, extra} (malloc'd).
static char* mcp_t_decal_args(const char* object, const uint8_t* png, size_t len, const char* extra) {
    char* b64 = gltf_base64_encode(png, len);
    size_t cap = (b64 ? strlen(b64) : 0) + strlen(extra) + 200;
    char* a = malloc(cap);
    snprintf(a, cap, "{\"object\":\"%s\",\"png_base64\":\"%s\",%s}", object, b64 ? b64 : "", extra);
    free(b64);
    return a;
}

static void mcp_t_png_refused(McpHost* h, const uint8_t* png, size_t len, const char* words) {
    char* a = mcp_t_decal_args("Plano", png, len, "\"center\":[0,0,0],\"width\":1");
    mcp_t_paint_refused(h, "decal", a, words);
    free(a);
}

static void mcp_t_put_u32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
}

// 2 x 2: red, green / white, yellow (top row first)
static const uint8_t k_t_sticker[16] = { 255, 0, 0, 255, 0, 255, 0, 255, 255, 255, 255, 255, 255, 255, 0, 255 };

static bool mcp_t_color_at(Scene* s, const char* object, vec3 at, float r, float g, float b) {
    int x = 0, y = 0;
    return mcp_t_texel_near(s, object, at, &x, &y) && mcp_t_rgb(s, object, TCH_BASE_COLOR, x, y, r, g, b);
}

static void test_mcp_decal_png(const char* tmp) {
    printf("MCP: decal com PNG inline (lugar, sem espelhar, só a face da frente, desfazer, .tlend)\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    bool e = false;
    char* t = mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Caixa\",\"location\":[5,0,0]}", &e);
    CHECK(!e, "a caixa: %s", t);
    free(t);
    size_t len = 0;
    uint8_t* png = png_encode(k_t_sticker, 2, 2, 4, 8, 6, &len);
    CHECK(png && len > 40, "o PNG de teste");
    if (!png) {
        mcp_t_paint_end(&s);
        return;
    }
    char* a = mcp_t_decal_args("Caixa", png, len, "\"center\":[5,-1,0],\"width\":2");
    mcp_t_paint_refused(&h, "decal", a, "texture_create");
    t = mcp_t_tool(&h, "texture_create", "{\"object\":\"Caixa\",\"resolution\":512,\"base_color\":[0,0,1],\"roughness\":0.8}", &e);
    CHECK(!e, "a textura: %s", t);
    free(t);
    free(mcp_t_tool(&h, "set_world", "{\"color\":[1,1,1],\"strength\":1}", &e));
    uint64_t clean = mcp_t_tex_hash(&s, "Caixa", TCH_BASE_COLOR);
    TexPaintData* before = mcp_t_tex_state(&s);
    g_mcp_undos = 0;
    t = mcp_t_tool_big(&h, "decal", a, &e);
    CHECK(!e && g_mcp_undos == 1 && strstr(t, "\"missed\":0") && strstr(t, "\"image\":[2,2]") && strstr(t, "\"size\":[2,2]"),
          "o adesivo: %s", t);
    free(t);
    free(a);
    // seen from the front: red top left, green top right, white bottom left, yellow bottom right
    CHECK(mcp_t_color_at(&s, "Caixa", v3(-0.7f, -1, 0.7f), 1, 0, 0) && mcp_t_color_at(&s, "Caixa", v3(0.7f, -1, 0.7f), 0, 1, 0) &&
              mcp_t_color_at(&s, "Caixa", v3(-0.7f, -1, -0.7f), 1, 1, 1) && mcp_t_color_at(&s, "Caixa", v3(0.7f, -1, -0.7f), 1, 1, 0),
          "cada canto da imagem no seu lugar, sem espelhar");
    CHECK(mcp_t_color_at(&s, "Caixa", v3(0.7f, 1, 0.7f), 0, 0, 1) && mcp_t_color_at(&s, "Caixa", v3(1, -0.7f, 0.7f), 0, 0, 1) &&
              mcp_t_color_at(&s, "Caixa", v3(-1, -0.7f, 0.7f), 0, 0, 1) && mcp_t_color_at(&s, "Caixa", v3(0.7f, -0.7f, 1), 0, 0, 1),
          "só a face da frente: atrás, lados e topo continuam azuis");
    int w = 0, hh = 0;
    char text[4096];
    double rx = 0, ry = 0, gx = 0, gy = 0;
    uint8_t* img = mcp_t_view(&h, "{\"views\":[\"front\"],\"object\":\"Caixa\",\"max_size\":128,\"samples\":4}", &w, &hh, text, sizeof text);
    double red = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &rx, &ry) : 0;
    double green = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, true, &gx, &gy) : 0;
    CHECK(red > 0.02 && green > 0.02 && rx < -0.1 && ry > 0.1 && gx > 0.1 && gy > 0.1,
          "render_view: vermelho em cima à esquerda (%.3f em %.2f %.2f), verde à direita (%.3f em %.2f %.2f)", red, rx, ry, green, gx, gy);
    free(img);
    // saved and opened again, undone and redone
    char path[1300], err[256] = "";
    snprintf(path, sizeof path, "%s/mcp_decal.tlend", tmp);
    View3D vw;
    view3d_init(&vw);
    uint64_t painted = mcp_t_tex_hash(&s, "Caixa", TCH_BASE_COLOR);
    CHECK(scene_save_file(&s, &vw, path, err, sizeof err), "gravar (%s)", err);
    static Scene s2;
    CHECK(scene_load_file(&s2, &vw, path, err, sizeof err), "abrir (%s)", err);
    texpaint_set_provider_scene(&s2);
    CHECK(painted != clean && mcp_t_tex_hash(&s2, "Caixa", TCH_BASE_COLOR) == painted, "o adesivo volta do .tlend");
    scene_clear(&s2);
    texpaint_set_provider_scene(&s);
    TexPaintData* after = mcp_t_tex_state(&s);
    mcp_t_tex_undo(&s, before);
    CHECK(mcp_t_tex_hash(&s, "Caixa", TCH_BASE_COLOR) == clean, "desfeito: os texels de antes");
    mcp_t_tex_undo(&s, after);
    CHECK(mcp_t_tex_hash(&s, "Caixa", TCH_BASE_COLOR) == painted, "refeito");

    // opacity, the other channels under the image's alpha, clear pixels, only height given, no normal, local space
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Caixa\",\"resolution\":256,\"base_color\":[0,0,1],\"roughness\":0.8,\"replace\":true}",
                    &e));
    uint8_t half[8] = { 255, 0, 0, 255, 0, 255, 0, 0 }; // red | clear
    size_t hl = 0;
    uint8_t* hp = png_encode(half, 2, 1, 4, 8, 6, &hl);
    a = mcp_t_decal_args("Caixa", hp, hl, "\"center\":[0,-1,0],\"space\":\"local\",\"height\":1,\"opacity\":0.5,\"values\":{\"roughness\":0.2}");
    t = mcp_t_tool_big(&h, "decal", a, &e);
    int x = 0, y = 0;
    CHECK(!e && strstr(t, "\"size\":[2,1]") && mcp_t_color_at(&s, "Caixa", v3(-0.7f, -1, 0), 0.5f, 0, 0.5f) &&
              mcp_t_color_at(&s, "Caixa", v3(0.7f, -1, 0), 0, 0, 1) && mcp_t_color_at(&s, "Caixa", v3(-0.7f, -1, 0.7f), 0, 0, 1) &&
              mcp_t_texel_near(&s, "Caixa", v3(-0.7f, -1, 0), &x, &y) && mcp_t_rgb(&s, "Caixa", TCH_ROUGHNESS, x, y, 0.5f, 0.5f, 0.5f) &&
              mcp_t_texel_near(&s, "Caixa", v3(0.7f, -1, 0), &x, &y) && mcp_t_rgb(&s, "Caixa", TCH_ROUGHNESS, x, y, 0.8f, 0.8f, 0.8f),
          "meia opacidade, rugosidade sob o alfa, o transparente não pinta: %s", t);
    free(t);
    free(a);
    free(hp);
    // nothing reached: no step
    g_mcp_undos = 0;
    a = mcp_t_decal_args("Caixa", png, len, "\"center\":[5,-4,0],\"normal\":[0,-1,0],\"width\":1");
    uint64_t same = mcp_t_tex_hash(&s, "Caixa", TCH_BASE_COLOR);
    t = mcp_t_tool_big(&h, "decal", a, &e);
    CHECK(!e && g_mcp_undos == 0 && strstr(t, "\"texels\":0") && strstr(t, "warnings") && mcp_t_tex_hash(&s, "Caixa", TCH_BASE_COLOR) == same,
          "longe da superfície: nada, sem passo: %s", t);
    free(t);
    free(a);
    // the time of a 2048 x 2048 sticker on a 2048 texture
    uint8_t* big = malloc((size_t)2048 * 2048); // gray: the encoder stores, 4 MB
    for (size_t i = 0; big && i < (size_t)2048 * 2048; i++) big[i] = (uint8_t)(i >> 9);
    size_t bl = 0;
    uint8_t* bp = big ? png_encode(big, 2048, 2048, 1, 8, 6, &bl) : NULL;
    free(big);
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Caixa\",\"resolution\":2048,\"replace\":true}", &e));
    if (bp) {
        a = mcp_t_decal_args("Caixa", bp, bl, "\"center\":[5,-1,0],\"width\":2");
        double t0 = tl_time_seconds();
        t = mcp_t_tool_big(&h, "decal", a, &e);
        double dt = tl_time_seconds() - t0;
        printf("    (decal: PNG 2048 (%.1f MB) numa textura 2048 em %.3f s)\n", bl / 1048576.0, dt);
        CHECK(!e && dt < 3.0, "2048: %.3f s: %.300s", dt, t);
        free(t);
        free(a);
    }
    free(bp);
    free(png);
    mcp_t_paint_end(&s);
}

static void test_mcp_decal_refused(void) {
    printf("MCP: decal recusa PNG ruim ou gigante e argumentos errados, sem mudar nada\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    bool e = false;
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Plano\",\"resolution\":256,\"base_color\":[0,0,1]}", &e));
    CHECK(!e, "o projeto");
    uint64_t clean = mcp_t_tex_hash(&s, "Plano", TCH_BASE_COLOR);
    g_mcp_undos = 0;
#define MCP_T_D "{\"object\":\"Plano\",\"center\":[0,0,0],\"width\":1,"
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"png_base64\":\"C:/segredo.png\"}", "not a PNG");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"png_base64\":\"../a\"}", "never read");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"png_base64\":\"https://x.org/a.png\"}", "not a PNG");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"png_base64\":\"aGVsbG8gd29ybGQsIG5vdCBhIHBuZw==\"}", "not a PNG");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"png_base64\":\"iVBORw0KGgo=\"}", "damaged");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"png_base64\":12}", "base64");
    size_t huge = (size_t)12 << 20;
    char* a = malloc(huge + 200);
    size_t n = (size_t)snprintf(a, 200, MCP_T_D "\"png_base64\":\"");
    memset(a + n, 'A', huge);
    memcpy(a + n + huge, "\"}", 3);
    mcp_t_paint_refused(&h, "decal", a, "too long");
    free(a);
    size_t len = 0;
    uint8_t* png = png_encode(k_t_sticker, 2, 2, 4, 8, 6, &len);
    uint8_t* bad = malloc(len + 25);
    CHECK(png && bad && memcmp(png + 37, "IDAT", 4) == 0, "o PNG de teste: IHDR e IDAT");
    if (png && bad) {
        memcpy(bad, png, len);
        mcp_t_put_u32(bad + 16, 100000);
        mcp_t_put_u32(bad + 20, 100000);
        mcp_t_png_refused(&h, bad, len, "100000 x 100000");
        mcp_t_put_u32(bad + 16, 2049);
        mcp_t_put_u32(bad + 20, 2048);
        mcp_t_png_refused(&h, bad, len, "2049 x 2048");
        mcp_t_put_u32(bad + 16, 0xffffffffu);
        mcp_t_put_u32(bad + 20, 0xffffffffu);
        mcp_t_png_refused(&h, bad, len, "pixels");
        mcp_t_put_u32(bad + 16, 0);
        mcp_t_png_refused(&h, bad, len, "damaged");
        // a second IHDR (the decoder would take its size) after a small first one
        memcpy(bad, png, 33);
        memcpy(bad + 33, png + 8, 25);
        mcp_t_put_u32(bad + 33 + 8, 30000);
        mcp_t_put_u32(bad + 33 + 12, 30000);
        memcpy(bad + 58, png + 33, len - 33);
        mcp_t_png_refused(&h, bad, len + 25, "repeated");
        mcp_t_png_refused(&h, png, len / 2, "could not be decoded");
        memcpy(bad, png, len);
        mcp_t_put_u32(bad + 16, 64); // the data holds 2 x 2
        mcp_t_png_refused(&h, bad, len, "could not be decoded");
        memcpy(bad, png, len);
        bad[41] ^= 0xff; // the zlib header of the IDAT
        mcp_t_png_refused(&h, bad, len, "could not be decoded");
        char* x = mcp_t_decal_args("Plano", png, len, "\"center\":[0,0,0]");
        mcp_t_paint_refused(&h, "decal", x, "width");
        free(x);
        static const char* const args[][2] = {
            { "\"width\":1", "\"center\"" },
            { "\"center\":[0,0,0],\"width\":0", "\"width\"" },
            { "\"center\":[0,0,0],\"height\":-1", "\"height\"" },
            { "\"center\":[0,0,0],\"width\":1,\"depth\":0", "\"depth\"" },
            { "\"center\":[0,0,0],\"width\":1,\"opacity\":2", "\"opacity\"" },
            { "\"center\":[0,0,0],\"width\":1,\"normal\":[0,0,0]", "\"normal\"" },
            { "\"center\":[0,0,0],\"width\":1,\"normal\":[0,0,1],\"up\":[0,0,2]", "along the normal" },
            { "\"center\":[0,0,0],\"width\":1,\"space\":\"tela\"", "world" },
            { "\"center\":[0,0,9],\"width\":1", "from the surface" },
            { "\"center\":[0,0,0],\"width\":1,\"values\":{\"basecolor\":[1,0,0]}", "the image" },
            { "\"center\":[0,0,0],\"width\":1,\"values\":{\"emissive\":[1,0,0]}", "has no \"emissive\"" },
            { "\"center\":[0,0,0],\"width\":1,\"layer\":\"nada\"", "no layer" },
            { "\"center\":[0,0,0],\"width\":1,\"path\":\"a.png\"", "no \"path\"" },
            { "\"center\":[0,0,0],\"width\":1,\"text\":{\"string\":\"a\",\"height_px\":32,\"color\":[1,0,0]}", "not both" },
        };
        for (size_t i = 0; i < sizeof args / sizeof args[0]; i++) {
            x = mcp_t_decal_args("Plano", png, len, args[i][0]);
            mcp_t_paint_refused(&h, "decal", x, args[i][1]);
            free(x);
        }
    }
    free(bad);
    free(png);
    mcp_t_paint_refused(&h, "decal", "{\"object\":\"Plano\",\"center\":[0,0,0],\"width\":1}", "png_base64 or text");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"text\":\"OK\"}", "string");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"text\":{\"height_px\":32,\"color\":[1,0,0]}}", "string");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"text\":{\"string\":\"a\",\"color\":[1,0,0]}}", "height_px");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"text\":{\"string\":\"a\",\"height_px\":4000,\"color\":[1,0,0]}}", "height_px");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"text\":{\"string\":\"a\",\"height_px\":32}}", "color");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"text\":{\"string\":\"a\",\"height_px\":32,\"color\":[2,0,0]}}", "color");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"text\":{\"string\":\"a\",\"height_px\":32,\"color\":[1,0,0],\"pad\":-1}}", "pad");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"text\":{\"string\":\"a\",\"height_px\":32,\"color\":[1,0,0],\"font\":\"C:/a.ttf\"}}",
                        "font");
    mcp_t_paint_refused(&h, "decal", MCP_T_D "\"text\":{\"string\":\"   \",\"height_px\":32,\"color\":[1,0,0]}}", "nothing to draw");
    char longer[1200];
    n = (size_t)snprintf(longer, sizeof longer, MCP_T_D "\"text\":{\"height_px\":32,\"color\":[1,0,0],\"string\":\"");
    memset(longer + n, 'a', 513);
    memcpy(longer + n + 513, "\"}}", 4);
    mcp_t_paint_refused(&h, "decal", longer, "512");
    n = (size_t)snprintf(longer, sizeof longer, MCP_T_D "\"text\":{\"height_px\":999,\"color\":[1,0,0],\"string\":\"");
    memset(longer + n, 'W', 400);
    memcpy(longer + n + 400, "\"}}", 4);
    mcp_t_paint_refused(&h, "decal", longer, "would be");
    CHECK(g_mcp_undos == 0 && mcp_t_tex_hash(&s, "Plano", TCH_BASE_COLOR) == clean, "recusas sem passo e sem texel mudado");
#undef MCP_T_D
    mcp_t_paint_end(&s);
}

// The share of ink (alpha above half) in the box x0..x1, y0..y1 (fractions of the ink's bounds, top first).
static double mcp_t_ink(const McpRaster* r, double x0, double y0, double x1, double y1) {
    int bx0 = r->w, by0 = r->h, bx1 = 0, by1 = 0;
    for (int y = 0; y < r->h; y++)
        for (int x = 0; x < r->w; x++)
            if (r->rgba[4 * ((size_t)y * r->w + x) + 3] > 127) {
                if (x < bx0) bx0 = x;
                if (x + 1 > bx1) bx1 = x + 1;
                if (y < by0) by0 = y;
                if (y + 1 > by1) by1 = y + 1;
            }
    int ax = bx0 + (int)(x0 * (bx1 - bx0)), cx = bx0 + (int)(x1 * (bx1 - bx0)), ay = by0 + (int)(y0 * (by1 - by0)),
        cy = by0 + (int)(y1 * (by1 - by0));
    int on = 0, all = 0;
    for (int y = ay; y < cy; y++)
        for (int x = ax; x < cx; x++, all++) on += r->rgba[4 * ((size_t)y * r->w + x) + 3] > 127;
    return all ? (double)on / all : 0.0;
}

static void test_mcp_decal_text(void) {
    printf("MCP: decal com texto (fonte do sistema, legível no render_view)\n");
    const float red[4] = { 1, 0, 0, 1 }, clear[4] = { 0, 0, 0, 0 }, white[4] = { 1, 1, 1, 1 };
    McpRaster r;
    char err[200] = "";
    // the letters the right way round: an L has its stem on the left and its foot below, an O a hole
    bool ok = mcp_text_raster("L", 200, red, clear, 0, &r, err, sizeof err);
    CHECK(ok && r.h >= 200 && r.h < 240 && r.w > 40 && r.w < 200, "L: %d x %d %s", r.w, r.h, err);
    if (!ok) return;
    CHECK(mcp_t_ink(&r, 0, 0, 0.15, 1) > 0.9 && mcp_t_ink(&r, 0, 0.92, 1, 1) > 0.9 && mcp_t_ink(&r, 0.4, 0, 1, 0.7) < 0.01 &&
              r.rgba[3] == 0,
          "L: haste %.2f, pé %.2f, resto %.2f", mcp_t_ink(&r, 0, 0, 0.15, 1), mcp_t_ink(&r, 0, 0.92, 1, 1), mcp_t_ink(&r, 0.4, 0, 1, 0.7));
    mcp_raster_free(&r);
    ok = mcp_text_raster("O", 200, red, white, 10, &r, err, sizeof err);
    const uint8_t* mid = ok ? r.rgba + 4 * ((size_t)(r.h / 2) * r.w + r.w / 2) : NULL;
    CHECK(ok && mid[0] == 255 && mid[1] == 255 && mid[3] == 255 && r.rgba[1] == 255 && r.rgba[3] == 255, "O: o furo e a margem são o fundo");
    mcp_raster_free(&r);
    McpRaster two;
    memset(&two, 0, sizeof two);
    ok = mcp_text_raster("OK", 100, red, clear, 0, &r, err, sizeof err) && mcp_text_raster("OK\nOK", 100, red, clear, 0, &two, err, sizeof err);
    CHECK(ok && two.w == r.w && two.h >= r.h + 98 && two.h <= r.h + 102, "uma linha a mais soma height_px: %d -> %d", r.h, two.h);
    mcp_raster_free(&two);
    mcp_raster_free(&r);

    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    bool e = false;
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Plano\",\"resolution\":512,\"base_color\":[0,0,1]}", &e));
    free(mcp_t_tool(&h, "set_world", "{\"color\":[1,1,1],\"strength\":1}", &e));
    uint64_t clean = mcp_t_tex_hash(&s, "Plano", TCH_BASE_COLOR);
    TexPaintData* before = mcp_t_tex_state(&s);
    g_mcp_undos = 0;
    char* t = mcp_t_tool(&h, "decal",
                         "{\"object\":\"Plano\",\"center\":[0,0,0],\"width\":1.8,\"text\":{\"string\":\"OK\",\"height_px\":200,"
                         "\"color\":[1,0,0],\"pad\":0}}",
                         &e);
    CHECK(!e && g_mcp_undos == 1 && strstr(t, "\"missed\":0"), "o texto: %s", t);
    free(t);
    // the render against the rasterized text, pixel by pixel (a top view of exactly the plane), and against it mirrored
    ok = mcp_text_raster("OK", 200, red, clear, 0, &r, err, sizeof err);
    int w = 0, hh = 0;
    char text[4096];
    uint8_t* img = mcp_t_view(&h, "{\"views\":[\"top\"],\"object\":\"Plano\",\"ortho_size\":2,\"max_size\":256,\"samples\":4}", &w, &hh, text,
                              sizeof text);
    double both[3] = { 0 }, any[3] = { 0 }; // as it is, mirrored, upside down
    for (int py = 0; ok && img && w == 256 && hh == 256 && py < 256; py++)
        for (int px = 0; px < 256; px++) {
            const uint8_t* p = img + 4 * ((size_t)py * 256 + px);
            bool seen = p[0] > 60 && p[0] > p[2] + 20;
            double x = -1 + 2 * (px + 0.5) / 256, y = 1 - 2 * (py + 0.5) / 256;
            double u = x / 1.8 + 0.5, v = 0.5 - y / (1.8 * r.h / r.w);
            for (int k = 0; k < 3; k++) {
                double uu = k == 1 ? 1 - u : u, vv = k == 2 ? 1 - v : v;
                bool want = uu >= 0 && uu < 1 && vv >= 0 && vv < 1 &&
                            r.rgba[4 * ((size_t)(int)(vv * r.h) * r.w + (int)(uu * r.w)) + 3] > 127;
                both[k] += want && seen;
                any[k] += want || seen;
            }
        }
    double iou = any[0] ? both[0] / any[0] : 0, mirrored = any[1] ? both[1] / any[1] : 0, flipped = any[2] ? both[2] / any[2] : 0;
    CHECK(iou > 0.8 && mirrored < iou - 0.2, "OK legível no render_view: coincide %.3f (espelhado %.3f, de ponta-cabeça %.3f)", iou, mirrored,
          flipped);
    free(img);
    mcp_raster_free(&r);
    mcp_t_tex_undo(&s, before);
    CHECK(mcp_t_tex_hash(&s, "Plano", TCH_BASE_COLOR) == clean, "o texto desfeito");
    // an L on a mirrored object still reads: stem on the left, foot below, seen from the top
    int obj = mcp_t_find(&s, "Plano");
    s.objects[obj].scale = v3(-1, 1, 1);
    t = mcp_t_tool(&h, "decal",
                   "{\"object\":\"Plano\",\"center\":[0,0,0],\"normal\":[0,0,1],\"up\":[0,1,0],\"height\":1.6,\"text\":{\"string\":\"L\","
                   "\"height_px\":200,\"color\":[1,0,0]}}",
                   &e);
    CHECK(!e, "L no objeto espelhado: %s", t);
    free(t);
    double cx = 0, cy = 0;
    img = mcp_t_view(&h, "{\"views\":[\"top\"],\"object\":\"Plano\",\"ortho_size\":2,\"max_size\":128,\"samples\":4}", &w, &hh, text,
                     sizeof text);
    double cover = img && w == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy) : 0;
    CHECK(cover > 0.02 && cx < -0.05 && cy < -0.05, "o L no espelhado: cobre %.3f, peso em %.2f %.2f", cover, cx, cy);
    free(img);
    mcp_t_paint_end(&s);
}

// --- image_create (S7) ------------------------------------------------------------------------------------------------

// {"name":name, "png_base64":the bytes, extra} (malloc'd).
static char* mcp_t_image_args(const char* name, const uint8_t* png, size_t len, const char* extra) {
    char* b64 = gltf_base64_encode(png, len);
    size_t cap = (b64 ? strlen(b64) : 0) + strlen(extra) + strlen(name) + 100;
    char* a = malloc(cap);
    snprintf(a, cap, "{\"name\":\"%s\",\"png_base64\":\"%s\"%s}", name, b64 ? b64 : "", extra);
    free(b64);
    return a;
}

static void mcp_t_image_refused(McpHost* h, const char* args, const char* words) {
    int images = h->scene->image_count;
    mcp_t_call_refused(h, "image_create", args, words);
    CHECK(h->scene->image_count == images, "%.100s: nenhuma imagem criada", args);
}

static void test_mcp_image_create(const char* tmp) {
    printf("MCP: image_create (PNG inline no .tlend, no material e no render_view; sem caminho)\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    bool e = false;
    uint8_t red[16] = { 230, 10, 10, 255, 230, 10, 10, 255, 230, 10, 10, 255, 230, 10, 10, 255 };
    size_t len = 0;
    uint8_t* png = png_encode(red, 2, 2, 4, 8, 6, &len);
    CHECK(png && len > 40, "o PNG de teste");
    if (!png) {
        mcp_t_paint_end(&s);
        return;
    }
    g_mcp_undos = 0;
    mcp_t_image_refused(&h, "{\"png_base64\":\"x\"}", "name");
    mcp_t_image_refused(&h, "{\"name\":\"A\"}", "png_base64 or fill");
    mcp_t_image_refused(&h, "{\"name\":\"A\",\"png_base64\":\"x\",\"fill\":{}}", "png_base64 or fill");
    mcp_t_image_refused(&h, "{\"name\":\"A\",\"png_base64\":\"C:/Users/x.png\"}", "not a PNG");
    mcp_t_image_refused(&h, "{\"name\":\"A\",\"path\":\"C:/x.png\"}", "no \"path\"");
    mcp_t_image_refused(&h, "{\"name\":\"A\",\"fill\":{\"width\":8192}}", "4096");
    mcp_t_image_refused(&h, "{\"name\":\"A\",\"fill\":{\"type\":\"noise\"}}", "uv_grid");
    mcp_t_image_refused(&h, "{\"name\":\"A\",\"fill\":{\"color\":[2,0,0]}}", "color");
    mcp_t_image_refused(&h, "{\"name\":\"A\",\"fill\":{\"file\":\"a.png\"}}", "no \"file\"");
    char* a = mcp_t_image_args("A", png, len, ",\"colorspace\":\"linear\"");
    mcp_t_image_refused(&h, a, "Non-Color");
    free(a);
    a = mcp_t_image_args("A", png, len / 2, "");
    mcp_t_image_refused(&h, a, "damaged");
    free(a);
    mcp_t_put_u32(png + 16, 60000); // a header that asks for gigabytes: refused before the decoder
    mcp_t_put_u32(png + 20, 60000);
    a = mcp_t_image_args("A", png, len, "");
    mcp_t_image_refused(&h, a, "2048");
    free(a);
    mcp_t_put_u32(png + 16, 2);
    mcp_t_put_u32(png + 20, 2);
    a = mcp_t_image_args("Rotulo", png, len, "");
    h.access = MCP_ACCESS_READ;
    mcp_t_image_refused(&h, a, "read");
    h.access = MCP_ACCESS_EDIT;
    CHECK(g_mcp_undos == 0, "recusas sem passo");

    SceneImage* before = NULL;
    int before_n = 0;
    CHECK(imagelib_copy(&before, &before_n, s.images, s.image_count), "a lista antes");
    char* t = mcp_t_tool(&h, "image_create", a, &e);
    CHECK(!e && g_mcp_undos == 1 && s.image_count == before_n + 1 && strstr(t, "\"image\":\"tlmcp:/") && strstr(t, "\"size\":[2,2]"),
          "criada: %s", t);
    free(t);
    char key[TL_IMAGE_PATH_LEN] = "";
    if (s.image_count > before_n) snprintf(key, sizeof key, "%s", s.images[s.image_count - 1].path);
    PackedInfo pi;
    memset(&pi, 0, sizeof pi);
    CHECK(packfile_find(key, &pi) && pi.size == len, "empacotada: %s (%llu bytes)", key, (unsigned long long)pi.size);
    t = mcp_t_tool(&h, "image_create", a, &e);
    CHECK(!e && g_mcp_undos == 1 && s.image_count == before_n + 1 && key[0] && strstr(t, key), "a mesma de novo, sem passo: %s", t);
    free(t);
    free(a);

    // the key goes into a material by edit_material, and render_view shows it
    free(mcp_t_tool(&h, "create_material", "{\"name\":\"Rotulado\",\"base_color\":[0,0,1],\"assign_to\":[\"Plano\"]}", &e));
    char edit[900];
    snprintf(edit, sizeof edit,
             "{\"material\":\"Rotulado\",\"add_nodes\":[{\"type\":\"ShaderNodeTexImage\",\"name\":\"Logo\",\"image\":\"%s\"}],"
             "\"links\":[[\"Logo.Color\",\"Principled BSDF.Base Color\"]]}",
             key);
    t = mcp_t_tool(&h, "edit_material", edit, &e);
    CHECK(!e, "no material: %s", t);
    free(t);
    free(mcp_t_tool(&h, "set_world", "{\"color\":[1,1,1],\"strength\":1}", &e));
    int w = 0, hh = 0;
    char text[4096];
    double cx = 9, cy = 9;
    uint8_t* img = mcp_t_view(&h, "{\"views\":[\"top\"],\"object\":\"Plano\",\"max_size\":128,\"samples\":4}", &w, &hh, text, sizeof text);
    double cover = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy) : 0;
    CHECK(cover > 0.3, "render_view mostra o vermelho da imagem: cobre %.3f; %s", cover, text);
    free(img);

    // saved, then opened as on another computer: no cache copy, nothing registered
    char path[1300], err[256] = "";
    snprintf(path, sizeof path, "%s/mcp_image.tlend", tmp);
    View3D vw;
    view3d_init(&vw);
    CHECK(scene_save_file(&s, &vw, path, err, sizeof err), "gravar (%s)", err);
    packfile_remove(key);
    if (pi.cache[0]) tl_remove_file(pi.cache);
    image_cache_reload(key);
    const TlImage* ti = image_cache_get(key);
    CHECK(ti && !ti->texels, "sem o pacote a imagem não existe em lugar nenhum");
    static Scene s2;
    CHECK(scene_load_file(&s2, &vw, path, err, sizeof err), "abrir (%s)", err);
    image_cache_reload(key);
    ti = image_cache_get(key);
    CHECK(imagelib_find(&s2, key) >= 0 && packfile_is_packed(key) && ti && ti->texels && ti->width == 2 &&
              (ti->texels[0] & 0xffffff) == 0x0a0ae6,
          "a imagem volta de dentro do .tlend");
    scene_clear(&s2);

    // undo: the list as it was
    imagelib_free_tiles(s.images, s.image_count);
    free(s.images);
    s.images = before;
    s.image_count = s.image_cap = before_n;
    CHECK(imagelib_find(&s, key) < 0, "desfeito");

    // generated images, color space, the memory budget
    g_mcp_undos = 0;
    t = mcp_t_tool(&h, "image_create", "{\"name\":\"Verde\",\"fill\":{\"color\":[0,1,0],\"width\":64,\"height\":32},\"colorspace\":\"Non-Color\"}", &e);
    int gi = imagelib_find_name(&s, "Verde");
    CHECK(!e && g_mcp_undos == 1 && gi >= 0 && imagelib_is_generated(s.images[gi].path) && s.images[gi].colorspace == IMAGE_COLORSPACE_NONCOLOR &&
              strstr(t, s.images[gi].path),
          "gerada lisa: %s", t);
    free(t);
    if (gi >= 0) {
        const TlImage* g = image_cache_get(s.images[gi].path);
        CHECK(g && g->texels && g->width == 64 && g->height == 32 && g->texels[0] == 0xff00ff00u, "os pixels verdes");
        snprintf(edit, sizeof edit, "{\"material\":\"Rotulado\",\"add_nodes\":[{\"type\":\"ShaderNodeTexImage\",\"name\":\"Dados\",\"image\":\"%s\"}]}",
                 s.images[gi].path);
        free(mcp_t_tool(&h, "edit_material", edit, &e));
        int mi = mcp_find_material(&s, "Rotulado");
        const NodeTree* tree = mi >= 0 ? s.materials[mi].tree : NULL;
        const Node* node = NULL;
        for (int i = 0; tree && i < tree->node_count; i++)
            if (strcmp(tree->nodes[i].image, s.images[gi].path) == 0) node = &tree->nodes[i];
        CHECK(node && node->prop[2] == IMAGE_COLORSPACE_NONCOLOR, "o node segue o espaço de cor da imagem");
    }
    t = mcp_t_tool(&h, "image_create", "{\"name\":\"Grade\",\"fill\":{\"type\":\"uv_grid\",\"width\":4096,\"height\":4096}}", &e);
    CHECK(!e && g_mcp_undos == 3, "grade UV 4096: %s", t);
    free(t);
    mcp_t_image_refused(&h, "{\"name\":\"Mais\",\"fill\":{\"type\":\"color_grid\",\"width\":4096,\"height\":4096}}", "megapixels");
    free(png);
    mcp_t_paint_end(&s);
}

// Outlines that overlap (a combining stroke over a letter: two glyphs on the same place) fill as their union: the
// non-zero rule. With even-odd the crossing came out as a hole in the letter.
static void test_mcp_text_overlap(void) {
    printf("MCP: contornos sobrepostos do texto não furam as letras (non-zero)\n");
    const float red[4] = { 1, 0, 0, 1 }, clear[4] = { 0, 0, 0, 0 };
    static const char* const marks[] = { "\xCC\xB5", "\xCC\xB6", "\xCC\xB7", "\xCC\xB8" }; // U+0335..U+0338
    char err[200] = "";
    McpRaster base;
    bool ok = mcp_text_raster("H", 400, red, clear, 0, &base, err, sizeof err);
    CHECK(ok, "H: %s", err);
    if (!ok) return;
    int overlapped = 0;
    for (int m = 0; m < 4; m++) {
        char text[8];
        snprintf(text, sizeof text, "H%s", marks[m]);
        McpRaster both;
        if (!mcp_text_raster(text, 400, red, clear, 0, &both, err, sizeof err)) continue;
        // the mark may widen or raise the picture: the H is looked for at every offset, the best one counts
        size_t ink = 0, lost = (size_t)-1, ink_both = 0;
        for (size_t i = 0; i < (size_t)base.w * base.h; i++) ink += base.rgba[4 * i + 3] == 255;
        for (int dy = -120; dy <= 120 && lost; dy++)
            for (int dx = -160; dx <= 160 && lost; dx++) {
                size_t miss = 0;
                for (int y = 0; y < base.h && miss < lost; y++)
                    for (int x = 0; x < base.w && miss < lost; x++) {
                        if (base.rgba[4 * ((size_t)y * base.w + x) + 3] < 255) continue;
                        int bx = x + dx, by = y + dy;
                        // a pixel of slack: the two pictures may sit half a pixel apart
                        bool there = false;
                        for (int j = -1; j <= 1 && !there; j++)
                            for (int i = -1; i <= 1 && !there; i++)
                                there = bx + i >= 0 && by + j >= 0 && bx + i < both.w && by + j < both.h &&
                                        both.rgba[4 * ((size_t)(by + j) * both.w + bx + i) + 3] > 127;
                        miss += !there;
                    }
                if (miss < lost) lost = miss;
            }
        for (size_t i = 0; i < (size_t)both.w * both.h; i++) ink_both += both.rgba[4 * i + 3] > 127;
        printf("    (H + U+033%d: tinta do H %zu, perdida %zu, com a marca %zu)\n", 5 + m, ink, lost, ink_both);
        overlapped += ink_both != ink;
        CHECK(ink > 1000 && lost == 0, "H + U+033%d: a marca não fura a letra (%zu de %zu pixels sumiram)", 5 + m, lost, ink);
        mcp_raster_free(&both);
    }
    CHECK(overlapped > 0, "a fonte do sistema tem alguma marca sobreposta");
    mcp_raster_free(&base);
}

// --- bake_maps (S8, F9d) ----------------------------------------------------------------------------------------------

// The mesh maps of the object's first set (NULL: never baked), and one map's value at texel x, y (from the bottom).
static const TexMaps* mcp_t_maps(Scene* s, const char* object) {
    TexProject* p = texproject_find(s, object);
    return p && p->set_count ? p->sets[0].maps : NULL;
}

static float mcp_t_map_at(const TexMaps* m, int map, int x, int y, int k) {
    const TexImage* im = m && m->tile_count ? &m->tiles[0].map[map] : NULL;
    return im && im->data && x < im->width && y < im->height ? im->data[((size_t)y * im->width + x) * im->channels + k] : -1.0f;
}

static void test_mcp_bake_maps(const char* tmp) {
    printf("MCP: bake_maps (AO da caixa no plano, curvatura do cubo, os mapas no set, desfazer, .tlend)\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s); // "Plano": 2 x 2 at z = 0, its UVs over the whole square
    bool e = false;
    char* t = mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Caixa\",\"size\":0.8,\"location\":[0,0,0.5]}", &e);
    CHECK(!e, "a caixa: %s", t);
    free(t);
    mcp_t_paint_refused(&h, "bake_maps", "{\"object\":\"Plano\",\"maps\":[\"ao\"]}", "texture_create");
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Plano\",\"resolution\":1024}", &e));
    CHECK(!e, "a textura");
    g_mcp_undos = 0;
#define MCP_T_BK "{\"object\":\"Plano\","
    mcp_t_paint_refused(&h, "bake_maps", "{\"object\":\"Plano\"}", "\"maps\"");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[]}", "\"maps\"");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"cor\"]}", "world_normal");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\"],\"high\":[\"Nada\"]}", "no object named");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\"],\"high\":[\"Plano\"]}", "itself");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\"],\"ao_rays\":257}", "256");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\"],\"antialiasing\":3}", "1, 2 or 4");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\"],\"preview\":\"curvature\"}", "preview");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\"],\"path\":\"a.png\"}", "no \"path\"");
    h.access = MCP_ACCESS_READ;
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\"]}", "read");
    h.access = MCP_ACCESS_EDIT;
    CHECK(g_mcp_undos == 0 && !mcp_t_maps(&s, "Plano"), "recusas sem passo e sem mapas");

    TexPaintData* clean = mcp_t_tex_state(&s);
    int w = 0, hh = 0;
    char text[4096];
    double t0 = tl_time_seconds();
    uint8_t* img = mcp_t_picture(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\"],\"high\":[\"Caixa\"],\"ao_rays\":32,\"preview\":\"ao\",\"max_size\":256}",
                                 &w, &hh, text, sizeof text);
    double dt = tl_time_seconds() - t0;
    printf("    (bake_maps AO 1024, 32 raios: %.3f s)\n    %s\n", dt, text);
    CHECK(img && w == 256 && hh == 256 && g_mcp_undos == 1 && dt < 10.0 && strstr(text, "\"ao\"") && strstr(text, "\"covered\":1"),
          "o bake: %s", text);
    const TexMaps* m = mcp_t_maps(&s, "Plano");
    float under = mcp_t_map_at(m, MESHMAP_AO, 512, 512, 0), corner = mcp_t_map_at(m, MESHMAP_AO, 24, 24, 0);
    CHECK(m && under >= 0.0f && under < 0.4f && corner > 0.85f, "AO: embaixo da caixa %.3f, no canto livre %.3f", under, corner);
    CHECK(img && img[4 * (128 * 256 + 128)] + 100 < img[4 * (250 * 256 + 6)], "a foto do AO: meio %d, canto %d",
          img ? img[4 * (128 * 256 + 128)] : -1, img ? img[4 * (250 * 256 + 6)] : -1);
    free(img);
    CHECK(m && !m->tiles[0].map[MESHMAP_CURVATURE].data, "só o mapa pedido");

    // a second bake adds its map and keeps the AO; undo brings the maps of before back
    TexPaintData* with_ao = mcp_t_tex_state(&s);
    t = mcp_t_tool(&h, "bake_maps", MCP_T_BK "\"maps\":[\"position\"]}", &e);
    m = mcp_t_maps(&s, "Plano");
    CHECK(!e && g_mcp_undos == 2 && fabsf(mcp_t_map_at(m, MESHMAP_AO, 512, 512, 0) - under) < 1e-6f &&
              fabsf(mcp_t_map_at(m, MESHMAP_POSITION, 1000, 20, 0) - (1000.5f / 1024.0f)) < 0.01f &&
              fabsf(mcp_t_map_at(m, MESHMAP_POSITION, 1000, 20, 1) - (20.5f / 1024.0f)) < 0.01f,
          "a posição somada, o AO fica: %s", t);
    free(t);

    // saved and opened again
    char path[1300], err[256] = "";
    snprintf(path, sizeof path, "%s/mcp_bake.tlend", tmp);
    View3D vw;
    view3d_init(&vw);
    CHECK(scene_save_file(&s, &vw, path, err, sizeof err), "gravar (%s)", err);
    static Scene s2;
    CHECK(scene_load_file(&s2, &vw, path, err, sizeof err), "abrir (%s)", err);
    CHECK(fabsf(mcp_t_map_at(mcp_t_maps(&s2, "Plano"), MESHMAP_AO, 512, 512, 0) - under) < 0.002f, "o AO volta do .tlend");
    scene_clear(&s2);
    texpaint_set_provider_scene(&s);

    mcp_t_tex_undo(&s, with_ao);
    m = mcp_t_maps(&s, "Plano");
    CHECK(m && fabsf(mcp_t_map_at(m, MESHMAP_AO, 512, 512, 0) - under) < 1e-6f && !m->tiles[0].map[MESHMAP_POSITION].data,
          "desfazer: os mapas anteriores");
    mcp_t_tex_undo(&s, clean);
    CHECK(!mcp_t_maps(&s, "Plano"), "desfazer o primeiro: sem mapas");

    // curvature of a cube: convex at the edges, flat in the middle of a face; without a high poly the normal map is flat
    free(mcp_t_tool(&h, "uv_unwrap", "{\"object\":\"Caixa\",\"method\":\"smart\"}", &e));
    CHECK(!e, "UV da caixa");
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Caixa\",\"resolution\":512}", &e));
    CHECK(!e, "textura da caixa");
    g_mcp_undos = 0;
    t = mcp_t_tool(&h, "bake_maps", "{\"object\":\"Caixa\",\"maps\":[\"curvature\",\"normal\",\"id\",\"world_normal\",\"thickness\",\"height\"]}", &e);
    CHECK(!e && g_mcp_undos == 1 && strstr(t, "\"curvature\"") && strstr(t, "\"warnings\"") && strstr(t, "high"), "a caixa: %s", t);
    free(t);
    m = mcp_t_maps(&s, "Caixa");
    float high = 0.0f;
    int flat = 0, covered = 0;
    for (int y = 0; m && y < 512; y++)
        for (int x = 0; x < 512; x++) {
            if (!(mcp_t_map_at(m, MESHMAP_OPACITY, x, y, 0) > 0.99f)) continue;
            float v = mcp_t_map_at(m, MESHMAP_CURVATURE, x, y, 0);
            covered++;
            flat += fabsf(v - 0.5f) < 0.02f;
            if (v > high) high = v;
        }
    CHECK(covered > 10000 && high > 0.6f && flat > covered / 2, "curvatura: máximo %.3f, planos %d de %d", high, flat, covered);

    // too much work for one call: refused with what to lower, nothing changed
    free(mcp_t_tool(&h, "texture_create", "{\"object\":\"Plano\",\"resolution\":4096,\"replace\":true}", &e));
    CHECK(!e, "textura 4096");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\"],\"ao_rays\":256}", "ao_rays");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\"],\"antialiasing\":4}", "antialiasing");
    mcp_t_paint_refused(&h, "bake_maps", MCP_T_BK "\"maps\":[\"ao\",\"normal\",\"curvature\",\"thickness\",\"position\",\"world_normal\",\"id\",\"height\"],\"ao_rays\":8}",
                        "memory");
#undef MCP_T_BK
    mcp_t_paint_end(&s);
}

static void test_mcp_paint_all(void) {
    char tmp[1100];
    test_temp_folder("tlender_mcp_paint", tmp, sizeof tmp);
    test_mcp_texture_create(tmp);
    test_mcp_texture_layer();
    test_mcp_paint_uv(tmp);
    test_mcp_paint_surface();
    test_mcp_decal_png(tmp);
    test_mcp_decal_refused();
    test_mcp_decal_text();
    test_mcp_text_overlap();
    test_mcp_image_create(tmp);
    test_mcp_bake_maps(tmp);
    test_remove_tree(tmp);
}
