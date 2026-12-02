// MCP tests of the node data edit_material / edit_world write and get_material reads (tlender_tests mcp): the RGB, Value
// and Normal nodes' value, the Color Ramp's stops, the curves' points, the Attribute nodes' name, the Sky node's sun
// object, and edit_material all or nothing. Included by test_core.c after test_mcp_paint.c (mcp_t_view, mcp_t_cover,
// mcp_t_paint_host, mcp_t_graph, mcp_t_image_refused, McpWorldStep).
#include "extdata.h"
#include "image_hdr.h"

static const Node* mcp_t_node(const NodeTree* t, const char* label) {
    for (int i = 0; t && i < t->node_count; i++)
        if (!strcmp(t->nodes[i].label, label)) return &t->nodes[i];
    return NULL;
}

// The share of the top view's pixels that are red (green) on the plane.
static double mcp_t_plane_color(McpHost* h, bool green) {
    int w = 0, hh = 0;
    char text[2048];
    double cx = 0, cy = 0;
    uint8_t* img = mcp_t_view(h, "{\"views\":[\"top\"],\"object\":\"Plano\",\"max_size\":96,\"samples\":4}", &w, &hh, text, sizeof text);
    double cover = img && w == 96 && hh == 96 ? mcp_t_cover(img, w, 96, 0, 0, green, &cx, &cy) : -1;
    free(img);
    return cover;
}

// One edit_material that must work, with one undo step.
static void mcp_t_node_ok(McpHost* h, const char* tool, const char* args) {
    int undos = g_mcp_undos;
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    CHECK(!e && g_mcp_undos == undos + 1, "%s %.200s: um passo: %s", tool, args, t);
    free(t);
}

// Refused as a whole: the tree, byte for byte, and the undo count stay.
static void mcp_t_node_refused(McpHost* h, int material, const char* args, const char* words) {
    NodeTree* t = h->scene->materials[material].tree;
    NodeTree* before = malloc(sizeof *before);
    memcpy(before, t, sizeof *before);
    int undos = g_mcp_undos;
    bool e = false;
    char* r = mcp_t_tool(h, "edit_material", args, &e);
    CHECK(e && strstr(r, words) && memcmp(before, t, sizeof *before) == 0 && g_mcp_undos == undos,
          "recusada por inteiro (%s), nada muda: %.300s -> %s", words, args, r);
    memcpy(t, before, sizeof *before); // the next case starts clean even when this one failed
    free(r);
    free(before);
}

static void test_mcp_node_values(const char* tmp) {
    printf("MCP: valores de nó (RGB, Value, rampa, curvas, atributo) em edit_material e get_material\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    bool e = false;
    free(mcp_t_tool(&h, "create_material", "{\"name\":\"N\",\"base_color\":[0,0,1],\"assign_to\":[\"Plano\"]}", &e));
    free(mcp_t_tool(&h, "set_world", "{\"color\":[1,1,1],\"strength\":1}", &e));
    int mi = mcp_find_material(&s, "N");
    CHECK(!e && mi >= 0, "o material");
    if (mi < 0) {
        mcp_t_paint_end(&s);
        return;
    }
    NodeTree* t = s.materials[mi].tree;
    g_mcp_undos = 0;
    mcp_t_node_ok(&h, "edit_material",
                  "{\"material\":\"N\",\"add_nodes\":[{\"type\":\"ShaderNodeRGB\",\"name\":\"Cor\",\"value\":[0.8,0,0]}],"
                  "\"links\":[[\"Cor.Color\",\"Principled BSDF.Base Color\"]]}");
    const Node* rgb = mcp_t_node(t, "Cor");
    CHECK(rgb && rgb->value[0] == 0.8f && rgb->value[1] == 0.0f && rgb->value[3] == 1.0f, "o nó RGB nasce com o valor");
    double red = mcp_t_plane_color(&h, false);
    CHECK(red > 0.3, "render_view vermelho: %.3f", red);
    mcp_t_node_ok(&h, "edit_material", "{\"material\":\"N\",\"value\":{\"Cor\":[0,0.8,0,1]}}");
    double green = mcp_t_plane_color(&h, true), red2 = mcp_t_plane_color(&h, false);
    CHECK(green > 0.3 && red2 < 0.05, "o valor novo muda o render_view: verde %.3f, vermelho %.3f", green, red2);
    char* r = mcp_t_tool(&h, "get_material", "{\"name\":\"N\"}", &e);
    CHECK(!e && strstr(r, "\"value\":[0,0.8,0,1]"), "get_material lê o RGB: %s", r);
    free(r);

    // Value and Normal
    mcp_t_node_ok(&h, "edit_material",
                  "{\"material\":\"N\",\"add_nodes\":[{\"type\":\"ShaderNodeValue\",\"name\":\"Rug\"},"
                  "{\"type\":\"ShaderNodeNormal\",\"name\":\"Dir\",\"value\":[1,0,0]}],\"value\":{\"Rug\":0.35}}");
    const Node* val = mcp_t_node(t, "Rug");
    const Node* dir = mcp_t_node(t, "Dir");
    CHECK(val && val->value[0] == 0.35f && dir && dir->value[0] == 1.0f && dir->value[2] == 0.0f, "Value e Normal");
    r = mcp_t_tool(&h, "get_material", "{\"name\":\"N\"}", &e);
    CHECK(strstr(r, "\"value\":0.35") && strstr(r, "\"value\":[1,0,0]"), "lidos de volta: %s", r);
    free(r);

    // Color Ramp: unsorted stops come out sorted; 4 numbers per stop: alpha 1
    mcp_t_node_ok(&h, "edit_material",
                  "{\"material\":\"N\",\"add_nodes\":[{\"type\":\"ShaderNodeValToRGB\",\"name\":\"Rampa\",\"props\":{\"Interpolation\":\"Constant\"},"
                  "\"ramp\":[[0.75,0,1,0,0.5],[0.25,1,0,0]]}],\"inputs\":{\"Rampa.Fac\":0.9},"
                  "\"links\":[[\"Rampa.Color\",\"Principled BSDF.Base Color\"]]}");
    const Node* ramp = mcp_t_node(t, "Rampa");
    CHECK(ramp && ramp->ramp_count == 2 && ramp->ramp[0][0] == 0.25f && ramp->ramp[0][1] == 1.0f && ramp->ramp[0][4] == 1.0f &&
              ramp->ramp[1][0] == 0.75f && ramp->ramp[1][2] == 1.0f && ramp->ramp[1][4] == 0.5f,
          "a rampa de 2 paradas, em ordem");
    green = mcp_t_plane_color(&h, true);
    CHECK(green > 0.3, "render_view: a parada verde: %.3f", green);
    mcp_t_node_ok(&h, "edit_material", "{\"material\":\"N\",\"ramp\":{\"Rampa\":[[0,0.8,0,0,1],[1,0,0,0.5,1]]},\"inputs\":{\"Rampa.Fac\":0}}");
    red = mcp_t_plane_color(&h, false);
    CHECK(red > 0.3, "trocar as paradas muda o render_view: %.3f", red);
    r = mcp_t_tool(&h, "get_material", "{\"name\":\"N\"}", &e);
    CHECK(strstr(r, "\"ramp\":[[0,0.8,0,0,1],[1,0,0,0.5,1]]"), "get_material lê a rampa: %s", r);
    free(r);

    // Curves: only the curves named are replaced, the others keep their points
    mcp_t_node_ok(&h, "edit_material",
                  "{\"material\":\"N\",\"add_nodes\":[{\"type\":\"ShaderNodeRGBCurve\",\"name\":\"Curvas\"},"
                  "{\"type\":\"ShaderNodeFloatCurve\",\"name\":\"Curva\",\"curves\":[[0,0,0.1],[0,0.5,0.9,\"vector\"],[0,1,0.2,\"auto_clamped\"]]}],"
                  "\"curves\":{\"Curvas\":[[3,1,1],[3,0,0],[3,0.5,0.8,\"vector\"]]}}");
    const Node* cur = mcp_t_node(t, "Curvas");
    const Node* one = mcp_t_node(t, "Curva");
    CHECK(cur && cur->ramp_count == 9 && fabsf(node_curve_eval_channel(cur, 3, 0.5f) - 0.8f) < 0.01f &&
              fabsf(node_curve_eval_channel(cur, 0, 0.5f) - 0.5f) < 0.01f,
          "a curva C mudou, R ficou: %d pontos, C %.3f", cur ? cur->ramp_count : -1, cur ? node_curve_eval_channel(cur, 3, 0.5f) : 0);
    CHECK(one && one->ramp_count == 3 && fabsf(node_curve_eval(one, 0, 0.5f) - 0.9f) < 0.01f && one->ramp[1][3] == CURVE_HANDLE_VECTOR &&
              one->ramp[2][3] == CURVE_HANDLE_AUTO_ANIM,
          "a curva de valor");
    r = mcp_t_tool(&h, "get_material", "{\"name\":\"N\"}", &e);
    CHECK(strstr(r, "\"curves\":[[0,0,0.1,\"auto\"],[0,0.5,0.9,\"vector\"],[0,1,0.2,\"auto_clamped\"]]") && strstr(r, "[3,0.5,0.8,\"vector\"]"),
          "get_material lê as curvas: %s", r);
    free(r);

    // Attribute / Color Attribute names, and the Sky node's sun object
    mcp_t_node_ok(&h, "edit_material",
                  "{\"material\":\"N\",\"add_nodes\":[{\"type\":\"ShaderNodeAttribute\",\"name\":\"Attr\",\"attribute\":\"sujeira\"},"
                  "{\"type\":\"ShaderNodeVertexColor\",\"name\":\"CorV\"}],\"attribute\":{\"CorV\":\"Col\"}}");
    const Node* at = mcp_t_node(t, "Attr");
    const Node* vc = mcp_t_node(t, "CorV");
    CHECK(at && !strcmp(at->image, "sujeira") && vc && !strcmp(vc->image, "Col"), "os nomes dos atributos");
    r = mcp_t_tool(&h, "get_material", "{\"name\":\"N\"}", &e);
    CHECK(strstr(r, "\"attribute\":\"sujeira\"") && strstr(r, "\"attribute\":\"Col\""), "lidos de volta: %s", r);

    // the round trip: a second material from only what get_material said
    char *nodes = NULL, *links = NULL;
    bool cut = mcp_t_graph(r, &nodes, &links);
    size_t cap = cut ? strlen(nodes) + strlen(links) + 200 : 0;
    char* args = cut ? malloc(cap) : NULL;
    if (args) {
        free(mcp_t_tool(&h, "create_material", "{\"name\":\"Copia\"}", &e));
        snprintf(args, cap,
                 "{\"material\":\"Copia\",\"remove_nodes\":[\"Principled BSDF\",\"Material Output\"],\"add_nodes\":%s,\"links\":%s}", nodes,
                 links);
        char* out = mcp_t_tool_big(&h, "edit_material", args, &e);
        CHECK(!e, "edit_material aceita o que get_material disse: %s", out);
        free(out);
        char* again = mcp_t_tool(&h, "get_material", "{\"name\":\"Copia\"}", &e);
        const char *g1 = strstr(r, "\"nodes\":"), *g2 = strstr(again, "\"nodes\":");
        CHECK(g1 && g2 && strcmp(g1, g2) == 0, "o grafo refeito é igual:\n    %s\n    %s", g1 ? g1 : "-", g2 ? g2 : "-");
        free(again);
    } else CHECK(false, "get_material tem nodes e links: %s", r);
    free(args);
    free(nodes);
    free(links);
    free(r);

    // saved and opened: the node data stays
    char path[1300], err[256] = "";
    snprintf(path, sizeof path, "%s/mcp_nodes.tlend", tmp);
    View3D vw;
    view3d_init(&vw);
    static Scene s2;
    CHECK(scene_save_file(&s, &vw, path, err, sizeof err) && scene_load_file(&s2, &vw, path, err, sizeof err), "gravar e abrir (%s)", err);
    int m2 = mcp_find_material(&s2, "N");
    const NodeTree* t2 = m2 >= 0 ? s2.materials[m2].tree : NULL;
    static const char* const labels[] = { "Cor", "Rug", "Dir", "Rampa", "Curvas", "Curva", "Attr", "CorV" };
    for (int i = 0; i < 8; i++) {
        const Node *a = mcp_t_node(t, labels[i]), *b = mcp_t_node(t2, labels[i]);
        bool same = a && b && memcmp(a->value, b->value, sizeof a->value) == 0 && a->ramp_count == b->ramp_count &&
                    !strcmp(a->image, b->image);
        for (int k = 0; same && k < a->ramp_count * 5; k++) same = fabsf(a->ramp[k / 5][k % 5] - b->ramp[k / 5][k % 5]) < 1e-5f;
        CHECK(same, "%s volta igual do .tlend", labels[i]);
    }
    scene_clear(&s2);

    // all or nothing: every refusal comes with a good edit in the same call
#define BAD(tail, words) mcp_t_node_refused(&h, mi, "{\"material\":\"N\",\"inputs\":{\"Principled BSDF.Roughness\":0.123}," tail "}", words)
    BAD("\"links\":[[\"Nada.Color\",\"Principled BSDF.Base Color\"]]", "Nada.Color");
    BAD("\"unlinks\":[\"Principled BSDF.Nada\"]", "Principled BSDF.Nada");
    BAD("\"remove_nodes\":[\"Nada\"]", "Nada");
    BAD("\"props\":{\"Rampa.Nada\":1}", "Nada");
    BAD("\"props\":{\"Rampa.Interpolation\":\"Torta\"}", "items");
    BAD("\"add_nodes\":[{\"type\":\"ShaderNodeNada\"}]", "unknown node type");
    BAD("\"add_nodes\":[{\"type\":\"ShaderNodeRGB\",\"colour\":[1,0,0]}]", "colour");
    BAD("\"add_nodes\":[{\"type\":\"ShaderNodeRGB\",\"value\":[1,0]}]", "value");
    BAD("\"add_nodes\":[{\"type\":\"ShaderNodeRGB\",\"inputs\":[1]}]", "inputs");
    BAD("\"add_nodes\":{\"type\":\"ShaderNodeRGB\"}", "list");
    BAD("\"colour\":1", "colour");
    BAD("\"value\":{\"Nada\":1}", "Nada");
    BAD("\"value\":[1]", "value");
    BAD("\"value\":{\"Principled BSDF\":1}", "RGB");
    BAD("\"value\":{\"Cor\":0.5}", "[r,g,b]");
    BAD("\"value\":{\"Cor\":[1,\"a\",0]}", "[r,g,b]");
    BAD("\"value\":{\"Rug\":[1,0,0]}", "number");
    BAD("\"value\":{\"Rug\":1e300}", "number");
    BAD("\"ramp\":{\"Cor\":[[0,0,0,0,1]]}", "Color Ramp");
    BAD("\"ramp\":{\"Rampa\":[]}", "stops");
    BAD("\"ramp\":{\"Rampa\":[[0,1,0]]}", "stops");
    BAD("\"ramp\":{\"Rampa\":[[2,1,0,0]]}", "stops");
    BAD("\"ramp\":{\"Rampa\":[[0,1,\"x\",0]]}", "stops");
    BAD("\"ramp\":{\"Rampa\":[[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0],"
        "[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0],[0,1,0,0]]}", "stops");
    BAD("\"curves\":{\"Rampa\":[[0,0,0],[0,1,1]]}", "curves node");
    BAD("\"curves\":{\"Curvas\":[[4,0,0],[4,1,1]]}", "curve");
    BAD("\"curves\":{\"Curva\":[[1,0,0],[1,1,1]]}", "curve");
    BAD("\"curves\":{\"Curva\":[[0,0,0]]}", "two points");
    BAD("\"curves\":{\"Curva\":[[0,0,0],[0,1,1,\"torta\"]]}", "handle");
    BAD("\"curves\":{\"Curvas\":[[0,0,0],[0,0.1,0],[0,0.2,0],[0,0.3,0],[0,0.4,0],[0,0.5,0],[0,0.6,0],[0,0.7,0],[0,0.8,0],[0,0.9,0],[0,1,1]]}",
        "16");
    BAD("\"attribute\":{\"Cor\":\"x\"}", "Attribute");
    BAD("\"attribute\":{\"Attr\":\"a\\nb\"}", "name");
    BAD("\"attribute\":{\"Attr\":\"0123456789012345678901234567890123456789012345678901234567890123456789\"}", "name");
    BAD("\"attribute\":{\"Attr\":7}", "name");
    BAD("\"sun_object\":{\"Cor\":\"Plano\"}", "Sky");
    mcp_t_node_refused(&h, mi, "{\"material\":\"N\",\"inputs\":{\"Principled BSDF.Roughness\":0.123,\"Nada.X\":1}}", "nothing was changed");
    mcp_t_node_refused(&h, mi, "{\"material\":\"N\",\"inputs\":{\"Principled BSDF.Base Color\":[\"a\",0,0]}}", "nothing was changed");
    mcp_t_node_refused(&h, mi, "{\"material\":\"N\",\"inputs\":{\"Principled BSDF.Roughness\":\"a\"}}", "nothing was changed");
    mcp_t_node_refused(&h, mi, "{\"material\":\"N\",\"inputs\":{\"Principled BSDF.Roughness\":1e300}}", "finite");
    mcp_t_node_refused(&h, mi, "{\"material\":\"N\"}", "nothing to change");
#undef BAD

    // the World: the same node data, read by get_material world:true
    mcp_t_node_ok(&h, "edit_world",
                  "{\"add_nodes\":[{\"type\":\"ShaderNodeRGB\",\"name\":\"CorCeu\",\"value\":[0,0,0.7]}],\"links\":[[\"CorCeu.Color\",\"Background.Color\"]]}");
    r = mcp_t_tool(&h, "get_material", "{\"world\":true}", &e);
    CHECK(!e && strstr(r, "\"CorCeu\"") && strstr(r, "\"value\":[0,0,0.7,1]") && strstr(r, "\"Background\""), "get_material lê o World: %s", r);
    free(r);
    mcp_t_call_refused(&h, "get_material", "{\"world\":true,\"name\":\"N\"}", "not both");
    mcp_t_call_refused(&h, "get_material", "{}", "no material");
    mcp_t_paint_end(&s);
}

// --- HDRI: an image sent inline (image_create hdr_base64 / png_base64) lights the World ------------------------------

// A Radiance file in memory (written through a file of the tests' folder). w x h, black but the top row's `at` texel.
static uint8_t* mcp_t_radiance(const char* tmp, int w, int h, int at, const float rgb[3], size_t* len) {
    float* px = calloc((size_t)w * h * 4, sizeof *px);
    for (int k = 0; px && k < 3; k++) px[4 * at + k] = rgb[k];
    char path[1300];
    snprintf(path, sizeof path, "%s/ceu.hdr", tmp);
    bool ok = px && hdr_write_radiance(path, px, w, h);
    free(px);
    FILE* f = ok ? tl_fopen(path, "rb") : NULL;
    uint8_t* out = f ? malloc(1 << 20) : NULL;
    *len = out ? fread(out, 1, 1 << 20, f) : 0;
    if (f) fclose(f);
    tl_remove_file(path);
    return out;
}

static void mcp_t_exr_u32(uint8_t* b, size_t* at, uint32_t v) {
    for (int k = 0; k < 4; k++) b[(*at)++] = (uint8_t)(v >> (8 * k));
}

static void mcp_t_exr_attr(uint8_t* b, size_t* at, const char* name, const char* type, const void* data, uint32_t n) {
    memcpy(b + *at, name, strlen(name) + 1);
    *at += strlen(name) + 1;
    memcpy(b + *at, type, strlen(type) + 1);
    *at += strlen(type) + 1;
    mcp_t_exr_u32(b, at, n);
    memcpy(b + *at, data, n);
    *at += n;
}

// A scanline OpenEXR without compression, float B, G, R, every texel `rgb`. dw: the data window's last x and y written
// in the header (w - 1, h - 1 for a good file).
static size_t mcp_t_exr(uint8_t* b, int w, int h, const float rgb[3], int dw_x, int dw_y, uint32_t version) {
    size_t at = 0;
    mcp_t_exr_u32(b, &at, 20000630u);
    mcp_t_exr_u32(b, &at, version);
    uint8_t ch[3 * 18 + 1];
    memset(ch, 0, sizeof ch);
    for (int c = 0; c < 3; c++) {
        uint8_t* q = ch + 18 * c;
        q[0] = (uint8_t)"BGR"[c];
        q[2] = 2;  // float
        q[10] = 1; // x sampling
        q[14] = 1; // y sampling
    }
    mcp_t_exr_attr(b, &at, "channels", "chlist", ch, sizeof ch);
    uint8_t none = 0;
    mcp_t_exr_attr(b, &at, "compression", "compression", &none, 1);
    int32_t win[4] = { 0, 0, dw_x, dw_y };
    mcp_t_exr_attr(b, &at, "dataWindow", "box2i", win, sizeof win);
    mcp_t_exr_attr(b, &at, "displayWindow", "box2i", win, sizeof win);
    b[at++] = 0;
    size_t line = (size_t)w * 12, table = at;
    at += (size_t)h * 8;
    for (int y = 0; y < h; y++) {
        uint64_t off = at;
        memcpy(b + table + 8 * (size_t)y, &off, 8);
        mcp_t_exr_u32(b, &at, (uint32_t)y);
        mcp_t_exr_u32(b, &at, (uint32_t)line);
        for (int c = 0; c < 3; c++)
            for (int x = 0; x < w; x++) {
                memcpy(b + at, &rgb[2 - c], 4);
                at += 4;
            }
    }
    return at;
}

// {"name":name, "<key>":the bytes} (malloc'd).
static char* mcp_t_bytes_args(const char* name, const char* key, const uint8_t* data, size_t len, const char* extra) {
    char* b64 = gltf_base64_encode(data, len);
    size_t cap = (b64 ? strlen(b64) : 0) + strlen(extra) + strlen(name) + strlen(key) + 100;
    char* a = malloc(cap);
    snprintf(a, cap, "{\"name\":\"%s\",\"%s\":\"%s\"%s}", name, key, b64 ? b64 : "", extra);
    free(b64);
    return a;
}

static void mcp_t_hdr_refused(McpHost* h, const uint8_t* data, size_t len, const char* words) {
    char* a = mcp_t_bytes_args("Ruim", "hdr_base64", data, len, "");
    mcp_t_image_refused(h, a, words);
    free(a);
}

// image_create; the image's key in `key`.
static void mcp_t_image_made(McpHost* h, const char* args, char* key, size_t cap, const char* words) {
    int undos = g_mcp_undos, images = h->scene->image_count;
    bool e = false;
    char* t = mcp_t_tool(h, "image_create", args, &e);
    CHECK(!e && g_mcp_undos == undos + 1 && h->scene->image_count == images + 1 && strstr(t, words), "image_create: %s", t);
    free(t);
    key[0] = '\0';
    if (h->scene->image_count == images + 1) snprintf(key, cap, "%s", h->scene->images[images].path);
}

// The mean R, G, B of the top view of the plane (what it receives from the World).
static void mcp_t_plane_light(McpHost* h, double out[3]) {
    int w = 0, hh = 0;
    char text[2048];
    out[0] = out[1] = out[2] = -1;
    uint8_t* img = mcp_t_view(h, "{\"views\":[\"top\"],\"object\":\"Plano\",\"max_size\":64,\"samples\":32}", &w, &hh, text, sizeof text);
    if (img && w == 64 && hh == 64) {
        double sum[3] = { 0 };
        for (int y = 24; y < 40; y++)
            for (int x = 24; x < 40; x++)
                for (int k = 0; k < 3; k++) sum[k] += img[4 * (64 * y + x) + k];
        for (int k = 0; k < 3; k++) out[k] = sum[k] / 256.0;
    } else CHECK(false, "render_view do plano: %s", text);
    free(img);
}

static void test_mcp_hdri(const char* tmp) {
    printf("MCP: HDRI próprio (.hdr / .exr por base64) no World, sem caminho\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    bool e = false;
    free(mcp_t_tool(&h, "create_material", "{\"name\":\"Gesso\",\"base_color\":[0.8,0.8,0.8],\"roughness\":1,\"assign_to\":[\"Plano\"]}", &e));
    g_mcp_undos = 0;

    // refused before anything is allocated or stored
    const float bright[3] = { 0, 50, 0 };
    size_t len = 0;
    uint8_t* hdr = mcp_t_radiance(tmp, 4, 2, 1, bright, &len);
    CHECK(hdr && len > 40, "o .hdr de teste (%zu bytes)", len);
    static uint8_t exr[4096];
    const float amber[3] = { 4.0f, 1.0f, 0.0f };
    mcp_t_image_refused(&h, "{\"name\":\"A\",\"hdr_base64\":\"C:/Users/x.hdr\"}", "base64");
    mcp_t_image_refused(&h, "{\"name\":\"A\",\"hdr_base64\":7}", "base64");
    mcp_t_image_refused(&h, "{\"name\":\"A\",\"hdr_base64\":\"x\",\"png_base64\":\"x\"}", "png_base64 or fill");
    mcp_t_hdr_refused(&h, (const uint8_t*)"nem hdr nem exr", 15, "neither");
    static const char huge_hdr[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 60000 +X 60000\n";
    mcp_t_hdr_refused(&h, (const uint8_t*)huge_hdr, sizeof huge_hdr - 1, "pixels");
    static const char wide_hdr[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 8000\n";
    mcp_t_hdr_refused(&h, (const uint8_t*)wide_hdr, sizeof wide_hdr - 1, "4096");
    static const char no_size[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n";
    mcp_t_hdr_refused(&h, (const uint8_t*)no_size, sizeof no_size - 1, "header");
    if (hdr) mcp_t_hdr_refused(&h, hdr, len - 6, "damaged");
    size_t n = mcp_t_exr(exr, 4, 2, amber, 59999, 59999, 2);
    mcp_t_hdr_refused(&h, exr, n, "pixels");
    n = mcp_t_exr(exr, 4, 2, amber, 3, 1, 2 | 0x200);
    mcp_t_hdr_refused(&h, exr, n, "scanline");
    n = mcp_t_exr(exr, 4, 2, amber, 3, 1, 2 | 0x1000);
    mcp_t_hdr_refused(&h, exr, n, "scanline");
    n = mcp_t_exr(exr, 4, 2, amber, 3, 1, 2);
    mcp_t_hdr_refused(&h, exr, 40, "header");
    mcp_t_hdr_refused(&h, exr, n - 20, "damaged");
    const float nan_rgb[3] = { NAN, 1.0f, 0.0f };
    n = mcp_t_exr(exr, 4, 2, nan_rgb, 3, 1, 2);
    mcp_t_hdr_refused(&h, exr, n, "finite");
    {
        size_t big = (size_t)12 << 20; // more base64 than 8 MB of file
        char* a = malloc(big + 100);
        int at = snprintf(a, 100, "{\"name\":\"G\",\"hdr_base64\":\"");
        memset(a + at, 'A', big);
        snprintf(a + at + big, 8, "\"}");
        mcp_t_image_refused(&h, a, "8 MB");
        free(a);
    }
    if (hdr) {
        char* a = mcp_t_bytes_args("A", "hdr_base64", hdr, len, ",\"colorspace\":\"sRGB\"");
        mcp_t_image_refused(&h, a, "linear");
        free(a);
    }
    CHECK(g_mcp_undos == 0, "recusas sem passo");

    // the same sky as an 8-bit PNG (texel 1.0) and as an HDR (texel 50.0)
    uint8_t px[4 * 2 * 4];
    memset(px, 0, sizeof px);
    for (int i = 0; i < 8; i++) px[4 * i + 3] = 255;
    px[4 * 1 + 1] = 255;
    size_t plen = 0;
    uint8_t* png = png_encode(px, 4, 2, 4, 8, 6, &plen);
    char png_key[TL_IMAGE_PATH_LEN] = "", hdr_key[TL_IMAGE_PATH_LEN] = "", exr_key[TL_IMAGE_PATH_LEN] = "";
    char* a = mcp_t_bytes_args("CeuPng", "png_base64", png, plen, "");
    mcp_t_image_made(&h, a, png_key, sizeof png_key, "\"size\":[4,2]");
    free(a);
    a = mcp_t_bytes_args("CeuHdr", "hdr_base64", hdr, len, "");
    mcp_t_image_made(&h, a, hdr_key, sizeof hdr_key, "\"max\":50");
    CHECK(strstr(hdr_key, ".hdr") && packfile_is_packed(hdr_key), "empacotado como .hdr: %s", hdr_key);
    {
        int undos = g_mcp_undos, images = s.image_count;
        char* t = mcp_t_tool(&h, "image_create", a, &e);
        CHECK(!e && g_mcp_undos == undos && s.image_count == images && strstr(t, hdr_key), "o mesmo de novo, sem passo: %s", t);
        free(t);
    }
    free(a);
    const TlImage* ti = image_cache_get(hdr_key);
    CHECK(ti && ti->hdr && ti->width == 4 && ti->height == 2, "o app lê o HDR em float");
    n = mcp_t_exr(exr, 4, 2, amber, 3, 1, 2);
    a = mcp_t_bytes_args("CeuExr", "hdr_base64", exr, n, "");
    mcp_t_image_made(&h, a, exr_key, sizeof exr_key, "\"max\":4");
    free(a);
    CHECK(strstr(exr_key, ".exr") && packfile_is_packed(exr_key), "empacotado como .exr: %s", exr_key);

    // edit_world takes an image the AI sent, used by no node yet; a path stays refused, also one only in the image list
    CHECK(imagelib_add(&s, "C:/segredo/lista.hdr", "lista", IMAGE_COLORSPACE_SRGB) >= 0, "um caminho só na lista de imagens");
    mcp_t_world_refused(&h, "edit_world", "{\"add_nodes\":[{\"type\":\"ShaderNodeTexEnvironment\",\"image\":\"C:/segredo/lista.hdr\"}]}", "image");
    mcp_t_world_refused(&h, "edit_world", "{\"add_nodes\":[{\"type\":\"ShaderNodeTexEnvironment\",\"image\":\"tlmcp:/00_1x1/nada.hdr\"}]}",
                        "image");
    char edit[1200];
    snprintf(edit, sizeof edit,
             "{\"add_nodes\":[{\"type\":\"ShaderNodeTexEnvironment\",\"name\":\"Ceu\",\"image\":\"%s\"}],"
             "\"links\":[[\"Ceu.Color\",\"Background.Color\"]],\"inputs\":{\"Background.Strength\":0.1}}",
             png_key);
    mcp_t_world_ok(&h, "edit_world", edit, 1, "3 change");
    double with_png[3], with_hdr[3], with_exr[3];
    mcp_t_plane_light(&h, with_png);
    McpWorldStep before;
    mcp_t_world_step(&before, &s);
    snprintf(edit, sizeof edit,
             "{\"remove_nodes\":[\"Ceu\"],\"add_nodes\":[{\"type\":\"ShaderNodeTexEnvironment\",\"name\":\"Ceu\",\"image\":\"%s\"}],"
             "\"links\":[[\"Ceu.Color\",\"Background.Color\"]]}",
             hdr_key);
    mcp_t_world_ok(&h, "edit_world", edit, 1, "3 change");
    mcp_t_plane_light(&h, with_hdr);
    CHECK(with_hdr[1] > with_png[1] * 2.0 + 20.0 && with_hdr[1] > with_hdr[0] + 40.0,
          "o texel 50 do HDR ilumina muito mais que o 1.0 do PNG: verde %.1f contra %.1f", with_hdr[1], with_png[1]);
    char* r = mcp_t_tool(&h, "get_material", "{\"world\":true}", &e);
    CHECK(!e && strstr(r, hdr_key), "get_material mostra o HDRI do World: %s", r);
    free(r);

    // undo: the World of before, and render_view as before
    McpWorldStep after;
    mcp_t_world_step(&after, &s);
    mcp_t_world_step_apply(&s, &before);
    double undone[3];
    mcp_t_plane_light(&h, undone);
    CHECK(fabs(undone[1] - with_png[1]) < 6.0, "desfeito: %.1f, antes %.1f", undone[1], with_png[1]);
    mcp_t_world_step_apply(&s, &after);
    world_free(&before.world);
    world_free(&after.world);

    // saved, then opened as on another computer: no cache copy, nothing registered
    char path[1300], err[256] = "";
    snprintf(path, sizeof path, "%s/mcp_hdri.tlend", tmp);
    View3D vw;
    view3d_init(&vw);
    CHECK(scene_save_file(&s, &vw, path, err, sizeof err), "gravar (%s)", err);
    const char* keys[3] = { png_key, hdr_key, exr_key };
    for (int i = 0; i < 3; i++) {
        PackedInfo pi;
        if (!packfile_find(keys[i], &pi)) continue;
        packfile_remove(keys[i]);
        tl_remove_file(pi.cache);
        image_cache_reload(keys[i]);
    }
    static Scene s2;
    CHECK(scene_load_file(&s2, &vw, path, err, sizeof err), "abrir (%s)", err);
    for (int i = 0; i < 3; i++) {
        image_cache_reload(keys[i]);
        ti = image_cache_get(keys[i]);
        CHECK(imagelib_find(&s2, keys[i]) >= 0 && packfile_is_packed(keys[i]) && ti && ti->texels, "volta do .tlend: %s", keys[i]);
    }
    McpHost h2 = mcp_t_host(&s2, MCP_ACCESS_EDIT);
    texpaint_set_provider_scene(&s2);
    double reopened[3];
    mcp_t_plane_light(&h2, reopened);
    CHECK(fabs(reopened[1] - with_hdr[1]) < 6.0, "aberto: o HDRI ilumina como antes: %.1f / %.1f", reopened[1], with_hdr[1]);
    snprintf(edit, sizeof edit,
             "{\"remove_nodes\":[\"Ceu\"],\"add_nodes\":[{\"type\":\"ShaderNodeTexEnvironment\",\"name\":\"Ceu\",\"image\":\"%s\"}],"
             "\"links\":[[\"Ceu.Color\",\"Background.Color\"]]}",
             exr_key);
    mcp_t_world_ok(&h2, "edit_world", edit, 1, "3 change");
    mcp_t_plane_light(&h2, with_exr);
    CHECK(with_exr[0] > with_exr[1] + 15.0 && with_exr[1] > with_exr[2] + 15.0, "o EXR âmbar: %.1f %.1f %.1f", with_exr[0], with_exr[1],
          with_exr[2]);
    scene_clear(&s2);
    free(hdr);
    free(png);
    mcp_t_paint_end(&s);
}

// --- The app's Unpack never throws away a picture that exists only in the .tlend ------------------------------------

// The file at `path` (through the packed copy, when packed) has exactly these bytes.
static bool mcp_t_has_bytes(const char* path, const uint8_t* want, size_t len) {
    FILE* f = tl_fopen(path, "rb");
    uint8_t* got = f ? malloc(len + 1) : NULL;
    bool ok = got && fread(got, 1, len + 1, f) == len && memcmp(got, want, len) == 0;
    if (f) fclose(f);
    free(got);
    return ok;
}

static void test_mcp_image_unpack(const char* tmp) {
    printf("MCP: 'Descartar as cópias empacotadas' não apaga as imagens enviadas pela IA\n");
    static Scene s;
    McpHost h = mcp_t_paint_host(&s);
    uint8_t px[16] = { 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255 };
    size_t red_len = 0, blue_len = 0, hdr_len = 0;
    uint8_t* red = png_encode(px, 2, 2, 4, 8, 6, &red_len);
    for (int i = 0; i < 4; i++) px[4 * i] = 0, px[4 * i + 2] = 255;
    uint8_t* blue = png_encode(px, 2, 2, 4, 8, 6, &blue_len);
    const float rgb[3] = { 9, 0, 0 };
    uint8_t* hdr = mcp_t_radiance(tmp, 4, 2, 0, rgb, &hdr_len);
    // two pictures with the same name (the same file name in a local folder) and an HDR
    char keys[3][TL_IMAGE_PATH_LEN];
    const uint8_t* bytes[3] = { red, blue, hdr };
    const size_t lens[3] = { red_len, blue_len, hdr_len };
    for (int i = 0; i < 3; i++) {
        char* a = mcp_t_bytes_args(i < 2 ? "Rotulo" : "Ceu", i < 2 ? "png_base64" : "hdr_base64", bytes[i], lens[i], "");
        mcp_t_image_made(&h, a, keys[i], sizeof keys[i], "\"image\"");
        free(a);
    }
    CHECK(strcmp(keys[0], keys[1]) != 0 && !strcmp(strrchr(keys[0], '/'), strrchr(keys[1], '/')), "o mesmo nome de arquivo, duas imagens");

    char file[1300], err[256] = "";
    snprintf(file, sizeof file, "%s/mcp_unpack.tlend", tmp);
    // every mode that has nowhere to write them keeps them
    int failed = 0;
    int done = extdata_unpack_all(&s, UNPACK_REMOVE, file, &failed);
    bool kept = true;
    for (int i = 0; i < 3; i++) kept &= packfile_is_packed(keys[i]) && mcp_t_has_bytes(keys[i], bytes[i], lens[i]);
    CHECK(done == 0 && failed == 0 && kept, "descartar todas: as da IA ficam (%d descartadas, %d falhas)", done, failed);
    static const UnpackMode modes[] = { UNPACK_REMOVE, UNPACK_USE_ORIGINAL, UNPACK_WRITE_ORIGINAL, UNPACK_USE_LOCAL, UNPACK_WRITE_LOCAL };
    for (int m = 0; m < 5; m++) {
        err[0] = '\0';
        // the local modes without a saved file go to the "original location", which these never had
        bool ok = extdata_unpack_one(&s, keys[0], modes[m], m >= 3 ? "" : file, err, sizeof err);
        CHECK(!ok && strstr(err, ".tlend") && packfile_is_packed(keys[0]) && mcp_t_has_bytes(keys[0], red, red_len),
              "modo %d: recusado, a imagem fica: %s", (int)modes[m], err);
    }
    // saved: the bytes are still inside
    View3D vw;
    view3d_init(&vw);
    CHECK(scene_save_file(&s, &vw, file, err, sizeof err), "gravar (%s)", err);

    // beside a saved file: each one to a file of its own, and the scene follows
    done = extdata_unpack_all(&s, UNPACK_USE_LOCAL, file, &failed);
    CHECK(done == 3 && failed == 0, "na pasta do arquivo: %d gravadas, %d falhas", done, failed);
    for (int i = 0; i < 3 && i < s.image_count; i++) {
        const char* now = s.images[i].path;
        CHECK(strncmp(now, "tlmcp:/", 7) != 0 && !packfile_is_packed(keys[i]) && mcp_t_has_bytes(now, bytes[i], lens[i]),
              "a imagem %d está no disco, com os bytes dela: %s", i, now);
    }
    for (int i = 0; i < 3; i++) packfile_remove(keys[i]);
    free(red);
    free(blue);
    free(hdr);
    mcp_t_paint_end(&s);
}

static void test_mcp_hdri_all(void) {
    char tmp[1100];
    test_temp_folder("tlender_mcp_hdri", tmp, sizeof tmp);
    test_mcp_hdri(tmp);
    test_mcp_image_unpack(tmp);
    test_remove_tree(tmp);
}

static void test_mcp_nodes_all(void) {
    char tmp[1100];
    test_temp_folder("tlender_mcp_nodes", tmp, sizeof tmp);
    test_mcp_node_values(tmp);
    test_remove_tree(tmp);
}
