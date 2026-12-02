// Cryptomatte (M5b): the hash, the passes against masks computed another way, the lists of names, the EXR channels and
// metadata. Included by test_core.c (shares CHECK, add_camera, rt_principled, rt_slot).
#include "app_crypto.h"
#include "cryptomatte.h"
#include "comp_nodes.h"
#include "compositor.h"
#include "fileio.h"
#include "image_read.h"
#include "imageout.h"
#include "retopo.h"

// A cube, a sphere in front of part of it (child of an empty: the asset), a floor; two materials.
static void cm_scene(Scene* s, int w, int h, int* cube, int* sphere, int* floor_o, int* root) {
    scene_init_empty(s);
    *floor_o = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[*floor_o].scale = v3(6, 6, 1);
    snprintf(s->objects[*floor_o].name, sizeof s->objects[*floor_o].name, "Chao");
    *cube = scene_add_primitive(s, PRIM_CUBE, v3(-0.6f, 0.6f, 0.75f));
    s->objects[*cube].scale = v3(0.75f, 0.75f, 0.75f);
    s->objects[*cube].rot = v3(0, 0, 0.4f);
    snprintf(s->objects[*cube].name, sizeof s->objects[*cube].name, "Cubo");
    *sphere = scene_add_uv_sphere(s, 48, 24, 0.7f, v3(0.5f, -0.6f, 0.7f));
    snprintf(s->objects[*sphere].name, sizeof s->objects[*sphere].name, "Esfera");
    *root = scene_add_empty(s, v3(0, 0, 0));
    snprintf(s->objects[*root].name, sizeof s->objects[*root].name, "Personagem");
    s->objects[*sphere].parent = *root;
    s->objects[*sphere].parent_inv = mat4_identity();
    s->objects[*cube].parent = *root;
    s->objects[*cube].parent_inv = mat4_identity();
    int red = rt_principled(s, "Vermelho", 0.8f, 0.1f, 0.1f, 0.0f, 0.5f, 0.0f);
    int grey = rt_principled(s, "Cinza", 0.5f, 0.5f, 0.5f, 0.0f, 0.5f, 0.0f);
    rt_slot(s, *cube, red);
    rt_slot(s, *sphere, red);
    rt_slot(s, *floor_o, grey);
    add_camera(s, v3(0, -6.5f, 3.0f), v3(TL_DEG2RAD(70.0f), 0, 0), 35.0f);
    s->render.res_x = w, s->render.res_y = h, s->render.res_percent = 100;
}

// The coverage of some objects by 8 x 8 rays in every pixel, deciding "it is one of them" by comparing the distance of
// the scene's first hit with the first hit of those objects alone (no triangle ids: another way than cryptomatte.c).
static float* cm_reference(const Scene* s, const RenderCamera* cam, const int* objs, int n) {
    const Mesh* all_m[16];
    mat4 all_w[16];
    const Mesh* own_m[16];
    mat4 own_w[16];
    int na = 0, no = 0;
    for (int i = 0; i < s->object_count && na < 16; i++) {
        const Object* o = &s->objects[i];
        if (!object_has_mesh(o)) continue;
        all_m[na] = object_eval_mesh(s, o);
        all_w[na++] = object_matrix(o);
        for (int k = 0; k < n; k++)
            if (objs[k] == i) {
                own_m[no] = all_m[na - 1];
                own_w[no++] = all_w[na - 1];
            }
    }
    RetopoSurface sa, so;
    memset(&sa, 0, sizeof sa);
    memset(&so, 0, sizeof so);
    float* out = calloc((size_t)cam->width * cam->height, sizeof(float));
    if (!out || !retopo_surface_build_many(&sa, all_m, all_w, na) || !retopo_surface_build_many(&so, own_m, own_w, no)) {
        free(out);
        return NULL;
    }
    const int A = 8;
    for (int y = 0; y < cam->height; y++)
        for (int x = 0; x < cam->width; x++) {
            int hits = 0;
            for (int sy = 0; sy < A; sy++)
                for (int sx = 0; sx < A; sx++) {
                    float px = x + (sx + 0.5f) / A, py = y + (sy + 0.5f) / A;
                    float fx = (2.0f * px / (float)cam->width - 1.0f) * cam->half_w, fy = (1.0f - 2.0f * py / (float)cam->height) * cam->half_h;
                    vec3 d = v3_norm(v3_add(cam->fwd, v3_add(v3_scale(cam->right, fx), v3_scale(cam->up, fy))));
                    vec3 hit, hn;
                    uint32_t tri;
                    float ta = retopo_surface_ray(&sa, cam->pos, d, &hit, &hn, &tri);
                    float to = retopo_surface_ray(&so, cam->pos, d, &hit, &hn, &tri);
                    if (ta >= 0 && to >= 0 && fabsf(ta - to) < 1e-4f * (1.0f + ta)) hits++;
                }
            out[(size_t)y * cam->width + x] = (float)hits / (float)(A * A);
        }
    retopo_surface_free(&sa);
    retopo_surface_free(&so);
    return out;
}

static void cm_compare(const char* what, const float* a, const float* b, size_t n) {
    double sum = 0.0, worst = 0.0, cov = 0.0;
    for (size_t i = 0; i < n; i++) {
        double d = fabs((double)a[i] - b[i]);
        sum += d;
        cov += b[i];
        if (d > worst) worst = d;
    }
    printf("  %s: cobertura %.1f px, diferença média %.5f, pior pixel %.3f\n", what, cov, sum / (double)n, worst);
    CHECK(cov > 50.0, "cryptomatte: %s: a máscara de referência cobre alguma coisa (%.1f px)", what, cov);
    CHECK(sum / (double)n < 0.002 && worst <= 0.25, "cryptomatte: %s: matte igual à máscara de referência (média %.5f, pior %.3f)", what,
          sum / (double)n, worst);
}

static uint8_t* crm_read_file(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = n > 0 ? malloc((size_t)n) : NULL;
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *len = d ? (size_t)n : 0;
    return d;
}

static bool crm_bytes_have(const uint8_t* data, size_t len, const char* needle) {
    size_t nl = strlen(needle);
    for (size_t i = 0; i + nl <= len; i++)
        if (data[i] == (uint8_t)needle[0] && memcmp(data + i, needle, nl) == 0) return true;
    return false;
}

static const struct CryptoPass* cm_job_crypto(void* user, int kind) {
    const CryptoPass* p = user;
    return kind == p->kind ? p : NULL;
}

// The compositor's Cryptomatte node: Render Layers > Cryptomatte > output, a white render; the node's names come and go
// through a .tlend.
static void cm_node_test(Scene* s, const CryptoPass* obj) {
    int W = obj->w, H = obj->h;
    size_t np = (size_t)W * H;
    NodeTree* t = malloc(sizeof *t);
    float* white = malloc(np * 3 * sizeof(float));
    float* ref = malloc(np * sizeof(float));
    if (!t || !white || !ref) {
        free(t), free(white), free(ref);
        return;
    }
    for (size_t i = 0; i < np * 3; i++) white[i] = 1.0f;
    comp_tree_default(t);
    int rl = -1, go = -1;
    for (int i = 0; i < t->node_count; i++) {
        if (t->nodes[i].type == CMP_NODE_RLAYERS) rl = i;
        if (t->nodes[i].type == CMP_NODE_GROUP_OUTPUT) go = i;
    }
    int cr = nodetree_add_node(t, CMP_NODE_CRYPTOMATTE, -100.0f, -80.0f);
    CHECK(rl >= 0 && go >= 0 && cr >= 0, "cryptomatte: node na árvore");
    snprintf(t->nodes[cr].image, sizeof t->nodes[cr].image, "Esfera, Cubo");
    nodetree_link(t, rl, CMP_RL_IMAGE, cr, 0);
    nodetree_link(t, cr, 0, go, 0);
    CompPasses passes;
    memset(&passes, 0, sizeof passes);
    passes.width = W, passes.height = H, passes.combined = white, passes.revision = 1;
    CompInput in;
    memset(&in, 0, sizeof in);
    in.passes = &passes;
    in.render_w = W, in.render_h = H;
    in.crypto = cm_job_crypto, in.crypto_user = (void*)obj;
    Compositor* comp = comp_create();
    CompImage res = { 0 };
    char err[160] = "";
    bool ok = comp && comp_evaluate(comp, t, &in, &res, NULL, err, sizeof err) && res.rgba && res.width == W && res.height == H;
    float ids[2] = { crypto_name_id("Esfera"), crypto_name_id("Cubo") };
    crypto_matte(obj, ids, 2, ref);
    double worst = 0.0, cover = 0.0;
    for (int y = 0; ok && y < H; y++)
        for (int x = 0; x < W; x++) {
            const float* c = res.rgba + ((size_t)(H - 1 - y) * W + x) * 4; // the composite has row 0 at the bottom
            float m = ref[(size_t)y * W + x];
            cover += m;
            for (int k = 0; k < 4; k++) worst = fmax(worst, fabs((double)c[k] - m));
        }
    CHECK(ok && cover > 100.0 && worst < 1e-5, "cryptomatte: o node recorta a imagem pelo matte dos dois nomes (%s; cobertura %.1f px, diferença %.6f)",
          ok ? "ok" : err, cover, worst);
    // the Matte output alone, with one name; a name that is not there gives nothing
    snprintf(t->nodes[cr].image, sizeof t->nodes[cr].image, "Esfera");
    nodetree_link(t, cr, 1, go, 0);
    passes.revision = 2;
    ok = comp && comp_evaluate(comp, t, &in, &res, NULL, err, sizeof err) && res.rgba;
    crypto_matte(obj, ids, 1, ref);
    worst = 0.0;
    for (int y = 0; ok && y < H; y++)
        for (int x = 0; x < W; x++) worst = fmax(worst, fabs((double)res.rgba[((size_t)(H - 1 - y) * W + x) * 4] - ref[(size_t)y * W + x]));
    CHECK(ok && worst < 1e-5, "cryptomatte: a saída Matte de um nome (diferença %.6f)", worst);
    snprintf(t->nodes[cr].image, sizeof t->nodes[cr].image, "NaoExiste");
    ok = comp && comp_evaluate(comp, t, &in, &res, NULL, err, sizeof err) && res.rgba;
    worst = 0.0;
    for (size_t i = 0; ok && i < np; i++) worst = fmax(worst, fabs((double)res.rgba[i * 4]));
    CHECK(ok && worst == 0.0, "cryptomatte: nome que não existe dá matte vazio (%.6f)", worst);
    if (comp) comp_free(comp);
    // the names and the layer go to the .tlend and come back; the settings of Output > Cryptomatte too
    snprintf(t->nodes[cr].image, sizeof t->nodes[cr].image, "Esfera,Cubo");
    t->nodes[cr].in[1][0] = (float)CRYPTO_MATERIAL;
    free(s->comp_tree);
    s->comp_tree = t;
    s->use_compositing = true;
    ViewLayers* vl = view_layers_ensure(s);
    vl->crypto = 5;
    vl->crypto_levels = 8;
    static Scene back;
    char ferr[256] = "";
    const char* path = "test_cryptomatte.tlend";
    View3D v3d;
    view3d_init(&v3d);
    bool saved = scene_save_file(s, &v3d, path, ferr, sizeof ferr), loaded = saved && scene_load_file(&back, NULL, path, ferr, sizeof ferr);
    int found = -1;
    for (int i = 0; loaded && back.comp_tree && i < back.comp_tree->node_count; i++)
        if (back.comp_tree->nodes[i].type == CMP_NODE_CRYPTOMATTE) found = i;
    CHECK(loaded && found >= 0 && strcmp(back.comp_tree->nodes[found].image, "Esfera,Cubo") == 0 &&
              (int)back.comp_tree->nodes[found].in[1][0] == CRYPTO_MATERIAL && back.view_layers && back.view_layers->crypto == 5 &&
              back.view_layers->crypto_levels == 8,
          "cryptomatte: ida e volta no .tlend (%s)", loaded ? (found >= 0 ? back.comp_tree->nodes[found].image : "sem o node") : ferr);
    if (loaded) scene_clear(&back);
    remove(path);
    free(white);
    free(ref);
}

static void test_cryptomatte_all(void) {
    printf("== Cryptomatte (M5b) ==\n");
    // the hash: MurmurHash3_32 (the known value of "hello") and the float conversion (never denormal, inf or NaN)
    CHECK(crypto_hash("hello") == 0x248bfa47u, "cryptomatte: MurmurHash3_32(\"hello\") = %08x", crypto_hash("hello"));
    CHECK(crypto_hash("") == 0u, "cryptomatte: hash do nome vazio = %08x", crypto_hash(""));
    bool finite = true;
    for (uint32_t i = 0; i < 4096; i++) {
        float f = crypto_hash_float(i * 2654435761u);
        uint32_t u;
        memcpy(&u, &f, 4);
        uint32_t e = (u >> 23) & 255u;
        finite = finite && e != 0 && e != 255;
    }
    CHECK(finite, "cryptomatte: o id em float nunca é denormal, infinito ou NaN");
    CHECK(crypto_hash_float(0x00000001u) != 0.0f && crypto_name_id("Cubo") != crypto_name_id("Esfera"), "cryptomatte: ids diferentes por nome");
    // lists of names
    char list[128] = "";
    CHECK(crypto_list_add(list, sizeof list, "Cubo") && crypto_list_add(list, sizeof list, "Esfera") && !crypto_list_add(list, sizeof list, "Cubo") &&
              strcmp(list, "Cubo,Esfera") == 0,
          "cryptomatte: lista de nomes: \"%s\"", list);
    float ids[8];
    int n = crypto_parse_ids(" Cubo , Esfera,<1.5>", ids, 8);
    CHECK(n == 3 && ids[0] == crypto_name_id("Cubo") && ids[1] == crypto_name_id("Esfera") && ids[2] == 1.5f, "cryptomatte: lista lida (%d ids)", n);
    CHECK(crypto_list_remove(list, sizeof list, "Cubo") && strcmp(list, "Esfera") == 0 && crypto_list_remove(list, sizeof list, "Esfera") && !list[0],
          "cryptomatte: tirar da lista: \"%s\"", list);

    static Scene s;
    int cube, sphere, floor_o, root, W = 160, H = 90;
    cm_scene(&s, W, H, &cube, &sphere, &floor_o, &root);
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), W, H, &cam);
    size_t np = (size_t)W * H;
    float* matte = malloc(np * sizeof(float));
    CryptoPass obj, mat, asset;
    bool ok = crypto_render(&s, &cam, CRYPTO_OBJECT, 6, 4, NULL, &obj) && crypto_render(&s, &cam, CRYPTO_MATERIAL, 6, 4, NULL, &mat) &&
              crypto_render(&s, &cam, CRYPTO_ASSET, 6, 4, NULL, &asset);
    CHECK(ok && matte, "cryptomatte: os três passes");
    if (ok && matte) {
        CHECK(obj.name_count == 3 && mat.name_count == 2 && asset.name_count == 2, "cryptomatte: manifestos (%d objetos, %d materiais, %d assets)",
              obj.name_count, mat.name_count, asset.name_count);
        // the coverages of a pixel never pass 1, and inside an object they are 1
        double worst_sum = 0.0;
        for (size_t i = 0; i < np; i++) {
            double sum = 0.0;
            for (int l = 0; l < obj.levels; l++) sum += obj.ranks[(i * obj.levels + l) * 2 + 1];
            if (sum > worst_sum) worst_sum = sum;
        }
        CHECK(worst_sum <= 1.0 + 1e-5, "cryptomatte: a soma das coberturas de um pixel não passa de 1 (%.4f)", worst_sum);
        // one object, by its name
        float id = crypto_name_id("Esfera");
        crypto_matte(&obj, &id, 1, matte);
        float* ref = cm_reference(&s, &cam, &sphere, 1);
        if (ref) cm_compare("objeto Esfera", matte, ref, np);
        free(ref);
        // the object behind it (partly hidden by the sphere)
        id = crypto_name_id("Cubo");
        crypto_matte(&obj, &id, 1, matte);
        ref = cm_reference(&s, &cam, &cube, 1);
        if (ref) cm_compare("objeto Cubo (atrás da esfera)", matte, ref, np);
        free(ref);
        // a material: the two objects that wear it
        id = crypto_name_id("Vermelho");
        crypto_matte(&mat, &id, 1, matte);
        int both[2] = { cube, sphere };
        ref = cm_reference(&s, &cam, both, 2);
        if (ref) cm_compare("material Vermelho", matte, ref, np);
        // the asset: the children of "Personagem" under its name (the same two objects)
        id = crypto_name_id("Personagem");
        crypto_matte(&asset, &id, 1, matte);
        if (ref) cm_compare("asset Personagem", matte, ref, np);
        free(ref);
        // picking: the pixel in the middle of the sphere gives its id and name
        vec3 c = mat4_mul_point(object_matrix(&s.objects[sphere]), v3(0, 0, 0)), rel = v3_sub(c, cam.pos);
        float z = v3_dot(rel, cam.fwd);
        int px = (int)((v3_dot(rel, cam.right) / z / cam.half_w * 0.5f + 0.5f) * W), py = (int)((0.5f - v3_dot(rel, cam.up) / z / cam.half_h * 0.5f) * H);
        float pid = crypto_pick(&obj, px, py);
        const char* pname = crypto_name_of(&obj, pid);
        CHECK(pname && strcmp(pname, "Esfera") == 0, "cryptomatte: o pixel (%d, %d) é da %s", px, py, pname ? pname : "(nada)");
        // a holdout has no id (it still hides what is behind it)
        s.objects[sphere].rl_holdout = true;
        CryptoPass ho;
        if (crypto_render(&s, &cam, CRYPTO_OBJECT, 6, 4, NULL, &ho)) {
            CHECK(ho.name_count == 2 && crypto_pick(&ho, px, py) == 0.0f, "cryptomatte: holdout sem id (%d nomes)", ho.name_count);
            crypto_pass_free(&ho);
        }
        s.objects[sphere].rl_holdout = false;
        cm_node_test(&s, &obj);
    }
    // the EXR: the channels as 32-bit floats and the metadata; the image still reads back
    ViewLayers* vl = view_layers_ensure(&s);
    vl->crypto = 7;
    vl->crypto_levels = 6;
    CryptoOut* co = crypto_out_new(&s, W, H, "ViewLayer", 0);
    CHECK(co && co->nch == 36 && co->nattr == 12, "cryptomatte: 3 tipos x 3 camadas x 4 canais e 12 atributos (%d, %d)", co ? co->nch : 0,
          co ? co->nattr : 0);
    if (co) {
        float* lin = malloc(np * 3 * sizeof(float));
        for (size_t i = 0; i < np * 3; i++) lin[i] = (float)(i % 7) * 0.1f;
        OutImage im = { W, H, lin, lin, NULL, "ViewLayer" };
        crypto_out_attach(co, &im);
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = IMF_OPEN_EXR_MULTILAYER;
        o.color_mode = IMC_RGBA;
        o.color_depth = 16;
        const char* path = "test_cryptomatte.exr";
        for (int codec = 0; codec < EXR_CODEC_COUNT; codec++) {
            o.exr_codec = codec;
            char err[160] = "";
            bool wrote = image_write(path, &im, &o, err, sizeof err);
            size_t len = 0;
            uint8_t* data = wrote ? crm_read_file(path, &len) : NULL;
            char key[8], attr[64];
            crypto_layer_key("ViewLayer.CryptoObject", key);
            snprintf(attr, sizeof attr, "cryptomatte/%s/manifest", key);
            bool header = data && crm_bytes_have(data, len, "ViewLayer.CryptoObject00.r") && crm_bytes_have(data, len, "ViewLayer.CryptoAsset02.a") &&
                          crm_bytes_have(data, len, attr) && crm_bytes_have(data, len, "MurmurHash3_32") && crm_bytes_have(data, len, "uint32_to_float32") &&
                          crm_bytes_have(data, len, "\"Esfera\":\"") && crm_bytes_have(data, len, "ViewLayer.CryptoMaterial");
            ImageDecoded d;
            memset(&d, 0, sizeof d);
            bool read = wrote && image_read_file(path, &d, err, sizeof err) && d.w == W && d.h == H && d.rgbaf;
            double worst = 0.0;
            for (size_t i = 0; read && i < np; i++)
                for (int k = 0; k < 3; k++) worst = fmax(worst, fabs((double)d.rgbaf[i * 4 + k] - lin[i * 3 + k]));
            CHECK(wrote && header && read && worst < 1e-3, "cryptomatte: EXR multicamada (codec %d): canais, metadados e a imagem de volta (%s; diferença %.5f)",
                  codec, wrote ? (header ? (read ? "ok" : "não leu") : "sem cabeçalho") : err, worst);
            image_decoded_free(&d);
            free(data);
        }
        remove(path);
        free(lin);
        crypto_out_free(co);
    }
    if (ok) {
        crypto_pass_free(&obj);
        crypto_pass_free(&mat);
        crypto_pass_free(&asset);
    }
    free(matte);
    scene_clear(&s);
}

// `tlender_tests cryptomatte-exr <out.exr> <matte.raw>`: the test scene's EXR with the three passes and the matte of
// "Esfera" as raw 32-bit floats (W x H, top row first), for tools/cycles_cryptomatte.py (Blender reads the EXR).
static int cryptomatte_exr(const char* exr_path, const char* raw_path) {
    static Scene s;
    int cube, sphere, floor_o, root, W = 160, H = 90;
    cm_scene(&s, W, H, &cube, &sphere, &floor_o, &root);
    ViewLayers* vl = view_layers_ensure(&s);
    vl->crypto = 7;
    CryptoOut* co = crypto_out_new(&s, W, H, "ViewLayer", 0);
    if (!co) return 1;
    size_t np = (size_t)W * H;
    float* lin = calloc(np * 3, sizeof(float));
    float* matte = malloc(np * sizeof(float));
    float id = crypto_name_id("Esfera");
    crypto_matte(&co->pass[CRYPTO_OBJECT], &id, 1, matte);
    for (size_t i = 0; i < np; i++) lin[i * 3] = lin[i * 3 + 1] = lin[i * 3 + 2] = 0.5f;
    OutImage im = { W, H, lin, lin, NULL, "ViewLayer" };
    crypto_out_attach(co, &im);
    OutputSettings o;
    output_settings_default(&o);
    o.file_format = IMF_OPEN_EXR_MULTILAYER;
    o.color_mode = IMC_RGBA;
    o.color_depth = 16;
    char err[160] = "";
    bool ok = image_write(exr_path, &im, &o, err, sizeof err);
    FILE* f = ok ? tl_fopen(raw_path, "wb") : NULL;
    if (f) {
        fwrite(matte, sizeof(float), np, f);
        fclose(f);
    }
    printf("cryptomatte-exr: %s (%s), matte da Esfera em %s (%d x %d)\n", exr_path, ok ? "ok" : err, raw_path, W, H);
    crypto_out_free(co);
    free(lin);
    free(matte);
    scene_clear(&s);
    return ok && f ? 0 : 1;
}
