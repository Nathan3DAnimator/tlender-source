// glTF import/export tests (tlender_tests gltf...; included by test_core.c). test_io_gltf_all runs in the whole suite;
// test_io_gltf_main gets every mode starting with the format's prefix (see test_core.c), for benches and file dumps.
//
// The references in tests/data/gltf are written by tools/gltf_ref.py in each Blender: vNNN/scene.glb is a scene
// exported by that Blender, scene.json what Blender's own importer makes of it; jpeg/ holds JPEG variants and what
// libjpeg decodes from them.
#include <stdarg.h>

#include "io_gltf.h"
#include "io_gltf_internal.h"
#include "io_json.h"
#include "shapekey.h"

static bool g_gltf_verbose;

// --- JSON ------------------------------------------------------------------------------------

static void test_gltf_json(void) {
    const char* text = "\xEF\xBB\xBF { \"a\": [1, -2.5, 3e2, 0.000125, 1.7976931348623157e308, -0],"
                       " \"s\": \"x\\\"y\\\\z\\n\\u00e9\\ud83d\\ude00\", \"t\": true, \"f\": false, \"n\": null,"
                       " \"o\": {\"k\": {}}, \"e\": [] } ";
    JsonDoc d;
    char err[128] = "";
    bool ok = json_parse(text, strlen(text), &d, err, sizeof err);
    CHECK(ok, "JSON: lido (%s)", err);
    if (ok) {
        const JsonValue* a = json_get(&d.root, "a");
        CHECK(json_len(a) == 6, "JSON: 6 números");
        CHECK(json_num(json_at(a, 0), 0) == 1.0 && json_num(json_at(a, 1), 0) == -2.5 && json_num(json_at(a, 2), 0) == 300.0,
              "JSON: inteiros, frações e expoentes");
        CHECK(json_num(json_at(a, 3), 0) == 0.000125 && json_num(json_at(a, 4), 0) == 1.7976931348623157e308,
              "JSON: números no limite do double");
        CHECK(strcmp(json_get_str(&d.root, "s", ""), "x\"y\\z\n\xC3\xA9\xF0\x9F\x98\x80") == 0, "JSON: escapes e UTF-16");
        CHECK(json_get_bool(&d.root, "t", false) && !json_get_bool(&d.root, "f", true) &&
                  json_get(&d.root, "n")->type == JSON_NULL,
              "JSON: literais");
        CHECK(json_get(json_get(&d.root, "o"), "k")->type == JSON_OBJECT && json_len(json_get(&d.root, "e")) == 0,
              "JSON: objetos e arrays vazios");
        json_free(&d);
    }
    const char* bad[] = { "{\"a\":}", "[1,]", "{\"a\" 1}", "\"abc", "[1] x", "{\"a\":01}", "[tru]" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(!json_parse(bad[i], strlen(bad[i]), &d, err, sizeof err), "JSON inválido recusado: %s", bad[i]);
    }
    // Writer: what it writes reads back the same
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "name", "a\"b\\c\n");
    float fs[3] = { 0.1f, -1e-20f, 3.0f };
    jw_kfloats(&w, "v", fs, 3);
    jw_key(&w, "list");
    jw_arr_begin(&w);
    jw_obj_begin(&w);
    jw_kint(&w, "i", 7);
    jw_obj_end(&w);
    jw_obj_begin(&w);
    jw_obj_end(&w);
    jw_arr_end(&w);
    jw_kbool(&w, "b", true);
    jw_obj_end(&w);
    ok = !w.fail && json_parse(w.buf, w.len, &d, err, sizeof err);
    CHECK(ok, "JSON escrito é válido: %s", w.buf ? w.buf : "");
    if (ok) {
        const JsonValue* v = json_get(&d.root, "v");
        CHECK(strcmp(json_get_str(&d.root, "name", ""), "a\"b\\c\n") == 0, "JSON escrito: texto");
        CHECK((float)json_num(json_at(v, 0), 0) == 0.1f && (float)json_num(json_at(v, 1), 0) == -1e-20f &&
                  json_num(json_at(v, 2), 0) == 3.0,
              "JSON escrito: floats exatos");
        CHECK(json_get_int(json_at(json_get(&d.root, "list"), 0), "i", 0) == 7 && json_get_bool(&d.root, "b", false),
              "JSON escrito: aninhado");
        json_free(&d);
    }
    jw_free(&w);
    // base64
    const uint8_t raw[] = { 0, 1, 2, 250, 251, 252, 253 };
    for (size_t n = 0; n <= sizeof raw; n++) {
        char* e = gltf_base64_encode(raw, n);
        size_t back_len = 0;
        uint8_t* back = gltf_base64_decode(e, strlen(e), &back_len);
        CHECK(back && back_len == n && memcmp(back, raw, n) == 0, "base64 ida e volta (%d bytes)", (int)n);
        free(e);
        free(back);
    }
}

// --- JPEG ------------------------------------------------------------------------------------

static void test_gltf_jpeg(void) {
    static const char* const names[] = { "baseline_420", "baseline_444", "baseline_422", "gray",
                                         "progressive_420", "progressive_444", "progressive_gray" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char jp[512], rp[512], err[160] = "";
        snprintf(jp, sizeof jp, "%s/tests/data/gltf/jpeg/%s.jpg", TLENDER_SOURCE_DIR, names[i]);
        snprintf(rp, sizeof rp, "%s/tests/data/gltf/jpeg/%s_ref.png", TLENDER_SOURCE_DIR, names[i]);
        int w = 0, h = 0, rw = 0, rh = 0;
        double t0 = tl_time_seconds();
        uint8_t* a = png_read_rgba(jp, &w, &h, err, sizeof err);
        double t1 = tl_time_seconds();
        uint8_t* b = png_read_rgba(rp, &rw, &rh, NULL, 0);
        CHECK(a && b && w == rw && h == rh, "JPEG %s: lido (%s) %dx%d", names[i], err, w, h);
        if (a && b && w == rw && h == rh) {
            int maxd = 0, diffs = 0;
            for (int p = 0; p < w * h * 4; p++) {
                int d = abs((int)a[p] - (int)b[p]);
                if (d > maxd) maxd = d;
                diffs += d != 0;
            }
            CHECK(maxd == 0, "JPEG %s: pixels iguais aos do libjpeg (diferença máxima %d, %d valores diferentes)",
                  names[i], maxd, diffs);
            if (g_gltf_verbose) printf("  JPEG %s: %dx%d, %.2f ms, max %d\n", names[i], w, h, (t1 - t0) * 1000.0, maxd);
        }
        free(a);
        free(b);
    }
    // Garbage and truncation: refused or decoded, never a crash
    char jp[512];
    snprintf(jp, sizeof jp, "%s/tests/data/gltf/jpeg/progressive_420.jpg", TLENDER_SOURCE_DIR);
    FILE* f = tl_fopen(jp, "rb");
    uint8_t buf[8192];
    size_t n = f ? fread(buf, 1, sizeof buf, f) : 0;
    if (f) fclose(f);
    int bad = 0;
    for (size_t cut = 2; cut < n; cut += n / 23 + 1) {
        int w, h;
        uint8_t* p = jpeg_decode_rgba(buf, cut, &w, &h, NULL, 0);
        free(p);
        bad++;
    }
    uint32_t seed = 12345;
    for (int k = 0; k < 40 && n > 200; k++) {
        uint8_t cp[8192];
        memcpy(cp, buf, n);
        for (int j = 0; j < 6; j++) {
            seed = seed * 1664525u + 1013904223u;
            cp[100 + seed % (uint32_t)(n - 100)] ^= (uint8_t)(seed >> 24);
        }
        int w, h;
        uint8_t* p = jpeg_decode_rgba(cp, n, &w, &h, NULL, 0);
        free(p);
        bad++;
    }
    CHECK(bad > 0, "JPEG danificado: sem falhas");
    char err[160] = "";
    uint8_t notjpeg[16] = { 0xFF, 0xD8, 0xFF, 0xC3, 0, 11, 8, 0, 1, 0, 1, 1, 1, 0x11, 0 };
    int w, h;
    CHECK(!jpeg_decode_rgba(notjpeg, sizeof notjpeg, &w, &h, err, sizeof err) && err[0], "JPEG sem perdas recusado");
}

// --- Reference scenes ------------------------------------------------------------------------

static const JsonValue* gj_find(const JsonValue* arr, const char* key, const char* val) {
    for (size_t i = 0; i < json_len(arr); i++)
        if (strcmp(json_get_str(json_at(arr, i), key, ""), val) == 0) return json_at(arr, i);
    return NULL;
}

static mat4 gj_mat(const JsonValue* rows) { // [[row0], [row1]...] -> column-major
    mat4 m = mat4_identity();
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) m.m[c * 4 + r] = (float)json_num(json_at(json_at(rows, (size_t)r), (size_t)c), m.m[c * 4 + r]);
    return m;
}

static float gj_matdiff(mat4 a, mat4 b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b.m[i]));
    return d;
}

static Object* gt_object(Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return &s->objects[i];
    return NULL;
}

static void gt_eval(Scene* s, float frame) {
    anim_evaluate_scene(s, frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// A node tree input as text: its value, or what feeds it (node type, operation, constant inputs) down to the images.
static const char* math_op_name(int op) {
    switch (op) {
    case MATH_MULTIPLY: return "MULTIPLY";
    case MATH_SUBTRACT: return "SUBTRACT";
    case MATH_LESS_THAN: return "LESS_THAN";
    default: return "?";
    }
}

static void tl_signature(const NodeTree* t, int node, int depth, char* out, size_t cap) {
    const Node* n = &t->nodes[node];
    const NodeDef* d = node_def(n->type);
    size_t len = strlen(out);
    snprintf(out + len, cap - len, "%s", d ? d->idname : "?");
    len = strlen(out);
    if (n->type == NODE_TEX_IMAGE) {
        const char* base = n->image;
        for (const char* p = n->image; *p; p++)
            if (*p == '/' || *p == '\\') base = p + 1;
        char stem[128];
        snprintf(stem, sizeof stem, "%s", base);
        char* dot = strrchr(stem, '.');
        if (dot) *dot = '\0';
        snprintf(out + len, cap - len, "[%s,%s]", stem, n->prop[2] == IMAGE_COLORSPACE_NONCOLOR ? "Non-Color" : "sRGB");
        return;
    }
    if (n->type == NODE_MATH) snprintf(out + len, cap - len, "[%s]", math_op_name(n->prop[0]));
    if (n->type == NODE_MIX) snprintf(out + len, cap - len, "[%s]", n->prop[1] == BLEND_MUL ? "MULTIPLY" : "?");
    len = strlen(out);
    snprintf(out + len, cap - len, "(");
    for (int i = 0; d && i < d->nin && depth < 8; i++) {
        if (n->type == NODE_MIX && strstr(d->in[i].name, "_") && !strstr(d->in[i].name, "_Color")) continue;
        int l = nodetree_input_link(t, node, i);
        len = strlen(out);
        if (l >= 0) {
            snprintf(out + len, cap - len, "%s<", d->in[i].name);
            tl_signature(t, t->links[l].from, depth + 1, out, cap);
            len = strlen(out);
            snprintf(out + len, cap - len, ">");
        } else if (n->type == NODE_MATH || n->type == NODE_MIX) {
            if (n->type == NODE_MATH && i > 1) continue;
            if (n->type == NODE_MIX && strcmp(d->in[i].name, "Factor") == 0) continue;
            snprintf(out + len, cap - len, "%s=%.3f,", d->in[i].name, n->in[i][0]);
        }
    }
    len = strlen(out);
    snprintf(out + len, cap - len, ")");
}

static void bl_signature(const JsonValue* mat, const char* node, int depth, char* out, size_t cap) {
    const JsonValue* n = gj_find(json_get(mat, "nodes"), "name", node);
    const char* type = json_get_str(n, "type", "?");
    size_t len = strlen(out);
    snprintf(out + len, cap - len, "%s", type);
    len = strlen(out);
    if (strcmp(type, "ShaderNodeTexImage") == 0) {
        snprintf(out + len, cap - len, "[%s,%s]", json_get_str(n, "image_name", ""), json_get_str(n, "colorspace", ""));
        return;
    }
    if (strcmp(type, "ShaderNodeMath") == 0) snprintf(out + len, cap - len, "[%s]", json_get_str(n, "operation", ""));
    if (strcmp(type, "ShaderNodeMix") == 0) snprintf(out + len, cap - len, "[%s]", json_get_str(n, "blend_type", ""));
    len = strlen(out);
    snprintf(out + len, cap - len, "(");
    const NodeDef* d = node_def_by_idname(type);
    for (int i = 0; d && i < d->nin && depth < 8; i++) {
        const char* id = d->in[i].name;
        bool is_mix = strcmp(type, "ShaderNodeMix") == 0, is_math = strcmp(type, "ShaderNodeMath") == 0;
        if (is_mix && strstr(id, "_") && !strstr(id, "_Color")) continue;
        const JsonValue* lk = NULL;
        const JsonValue* links = json_get(mat, "links");
        for (size_t k = 0; k < json_len(links); k++) {
            const JsonValue* L = json_at(links, k);
            if (strcmp(json_str(json_at(L, 2), ""), node) == 0 && strcmp(json_str(json_at(L, 3), ""), id) == 0) lk = L;
        }
        len = strlen(out);
        if (lk) {
            snprintf(out + len, cap - len, "%s<", id);
            bl_signature(mat, json_str(json_at(lk, 0), ""), depth + 1, out, cap);
            len = strlen(out);
            snprintf(out + len, cap - len, ">");
        } else if (is_math || is_mix) {
            if (is_math && i > 1) continue;
            if (is_mix && strcmp(id, "Factor") == 0) continue;
            const JsonValue* v = json_get(json_get(n, "inputs"), id);
            float x = (float)(v && v->type == JSON_ARRAY ? json_num(json_at(v, 0), 0) : json_num(v, 0));
            snprintf(out + len, cap - len, "%s=%.3f,", id, x);
        }
    }
    len = strlen(out);
    snprintf(out + len, cap - len, ")");
}

static int sock_in_gt(int type, const char* name) {
    const NodeDef* d = node_def(type);
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

static void gt_compare_material(const Scene* s, const JsonValue* bm, const char* tag) {
    const char* name = json_get_str(bm, "name", "");
    const Material* m = NULL;
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) m = &s->materials[i];
    CHECK(m != NULL, "%s: material %s", tag, name);
    if (!m || !m->tree) return;
    const NodeTree* t = m->tree;
    int bsdf = nodetree_surface_principled(t);
    const JsonValue* bp = NULL;
    for (size_t i = 0; i < json_len(json_get(bm, "nodes")); i++)
        if (strcmp(json_get_str(json_at(json_get(bm, "nodes"), i), "type", ""), "ShaderNodeBsdfPrincipled") == 0)
            bp = json_at(json_get(bm, "nodes"), i);
    CHECK(bsdf >= 0 && bp, "%s: %s tem Principled", tag, name);
    if (bsdf < 0 || !bp) return;
    static const char* const inputs[] = { "Base Color", "Metallic", "Roughness", "IOR", "Alpha", "Normal", "Emission Color",
                                          "Emission Strength", "Transmission Weight", "Coat Weight", "Coat Roughness",
                                          "Sheen Weight", "Sheen Roughness", "Sheen Tint", "Specular IOR Level",
                                          "Specular Tint" };
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    for (size_t k = 0; k < sizeof inputs / sizeof inputs[0]; k++) {
        int in = -1;
        for (int i = 0; i < d->nin; i++)
            if (strcmp(d->in[i].name, inputs[k]) == 0) in = i;
        if (in < 0) continue;
        char a[1024] = "", b[1024] = "";
        int l = nodetree_input_link(t, bsdf, in);
        const JsonValue* links = json_get(bm, "links");
        const JsonValue* lk = NULL;
        for (size_t q = 0; q < json_len(links); q++) {
            const JsonValue* L = json_at(links, q);
            if (strcmp(json_str(json_at(L, 2), ""), json_get_str(bp, "name", "")) == 0 && strcmp(json_str(json_at(L, 3), ""), inputs[k]) == 0)
                lk = L;
        }
        if (l >= 0 || lk) {
            if (l >= 0) tl_signature(t, t->links[l].from, 0, a, sizeof a);
            if (lk) bl_signature(bm, json_str(json_at(lk, 0), ""), 0, b, sizeof b);
            CHECK(strcmp(a, b) == 0, "%s: %s.%s: Tlender %s, Blender %s", tag, name, inputs[k], a, b);
            continue;
        }
        const JsonValue* v = json_get(json_get(bp, "inputs"), inputs[k]);
        float want[4] = { 0 };
        int nw = 1;
        if (v && v->type == JSON_ARRAY) {
            nw = (int)json_len(v) > 3 ? 3 : (int)json_len(v);
            for (int q = 0; q < nw; q++) want[q] = (float)json_num(json_at(v, (size_t)q), 0);
        } else want[0] = (float)json_num(v, 0);
        float diff = 0.0f;
        for (int q = 0; q < nw; q++) diff = fmaxf(diff, fabsf(t->nodes[bsdf].in[in][q] - want[q]));
        CHECK(diff < 1e-4f, "%s: %s.%s = %g (Blender %g)", tag, name, inputs[k], t->nodes[bsdf].in[in][0], want[0]);
    }
}

static void gt_compare_frame(Scene* s, const JsonValue* fr, const char* tag, const char* only_object) {
    float f = (float)json_get_num(fr, "frame", 1);
    gt_eval(s, f);
    float worst = 0.0f, worst_bone = 0.0f, worst_def = 0.0f;
    char wname[160] = "", bname[160] = "", dname[160] = "";
    const JsonValue* world = json_get(fr, "world");
    for (uint32_t i = 0; world && world->type == JSON_OBJECT && i < world->count; i++) {
        const char* on = world->members[i].key;
        if (only_object && strcmp(on, only_object) != 0) continue;
        Object* o = gt_object(s, on);
        if (!o) continue;
        float d = gj_matdiff(object_matrix(o), gj_mat(&world->members[i].value));
        if (d > worst) worst = d, snprintf(wname, sizeof wname, "%s", on);
    }
    if (json_get(fr, "pose") && json_get(fr, "pose")->type == JSON_OBJECT) {
        const JsonValue* pose = json_get(fr, "pose");
        for (uint32_t i = 0; i < pose->count; i++) {
            if (only_object && strcmp(pose->members[i].key, only_object) != 0) continue;
            Object* o = gt_object(s, pose->members[i].key);
            const Armature* a = o ? object_armature_c(s, o) : NULL;
            const JsonValue* bones = &pose->members[i].value;
            for (uint32_t b = 0; a && b < bones->count; b++) {
                int bi = armature_find_bone(a, bones->members[b].key);
                if (bi < 0) continue;
                float d = gj_matdiff(a->bones[bi].pose, gj_mat(&bones->members[b].value));
                if (d > worst_bone) worst_bone = d, snprintf(bname, sizeof bname, "%s", bones->members[b].key);
            }
        }
    }
    const JsonValue* def = json_get(fr, "deformed");
    for (uint32_t i = 0; def && def->type == JSON_OBJECT && i < def->count; i++) {
        Object* o = gt_object(s, def->members[i].key);
        const Mesh* m = o ? object_eval_mesh(s, o) : NULL;
        const JsonValue* vs = &def->members[i].value;
        CHECK(m && m->vert_count == json_len(vs), "%s: %s deformado com %d vértices (Blender %d)", tag, def->members[i].key,
              m ? (int)m->vert_count : -1, (int)json_len(vs));
        if (!m || m->vert_count != json_len(vs)) continue;
        mat4 w = object_matrix(o);
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(w, m->co[v]);
            const JsonValue* q = json_at(vs, v);
            float d = fmaxf(fabsf(p.x - (float)json_num(json_at(q, 0), 0)),
                            fmaxf(fabsf(p.y - (float)json_num(json_at(q, 1), 0)), fabsf(p.z - (float)json_num(json_at(q, 2), 0))));
            if (d > worst_def) worst_def = d, snprintf(dname, sizeof dname, "%s:%u", def->members[i].key, v);
        }
    }
    CHECK(worst < 1e-4f, "%s: quadro %g: matriz do mundo de %s difere %g", tag, f, wname, worst);
    CHECK(worst_bone < 1e-4f, "%s: quadro %g: pose do osso %s difere %g", tag, f, bname, worst_bone);
    CHECK(worst_def < 1e-4f, "%s: quadro %g: vértice deformado %s difere %g", tag, f, dname, worst_def);
    if (g_gltf_verbose) printf("  %s quadro %g: mundo %.2g, ossos %.2g, deformação %.2g\n", tag, f, worst, worst_bone, worst_def);
}

static int gt_find_action(const Scene* s, const char* name, const char* object) {
    int ai = scene_find_action(s, name);
    if (ai >= 0) return ai;
    char want[160];
    snprintf(want, sizeof want, "%s", name);
    size_t n = strlen(want), on = strlen(object); // Blender 4.0 names them "Anim_Object"
    if (n > on + 1 && strcmp(want + n - on, object) == 0 && want[n - on - 1] == '_') {
        want[n - on - 1] = '\0';
        return scene_find_action(s, want);
    }
    return -1;
}

static void gt_compare(Scene* s, const JsonValue* ref, const char* tag) {
    const JsonValue* objs = json_get(ref, "objects");
    CHECK(json_len(objs) > 0, "%s: referência com objetos", tag);
    int armatures = 0;
    for (size_t i = 0; i < json_len(objs); i++) {
        const JsonValue* bo = json_at(objs, i);
        const char* name = json_get_str(bo, "name", "");
        const char* type = json_get_str(bo, "type", "");
        Object* o = gt_object(s, name);
        CHECK(o != NULL, "%s: objeto %s importado", tag, name);
        if (!o) continue;
        int want = strcmp(type, "MESH") == 0 ? OBJ_MESH : strcmp(type, "CAMERA") == 0 ? OBJ_CAMERA
                 : strcmp(type, "LIGHT") == 0 ? OBJ_LIGHT : strcmp(type, "ARMATURE") == 0 ? OBJ_ARMATURE : OBJ_EMPTY;
        CHECK((int)o->type == want, "%s: %s é %s", tag, name, type);
        const char* parent = json_get_str(bo, "parent", "");
        const char* tp = o->parent >= 0 ? s->objects[o->parent].name : "";
        CHECK(strcmp(parent, tp) == 0, "%s: pai de %s: %s (Blender %s)", tag, name, tp, parent);
        bool bone_parent = strcmp(json_get_str(bo, "parent_type", ""), "BONE") == 0;
        CHECK(!parent[0] || bone_parent == (o->parent_type == PARENT_BONE), "%s: tipo de pai de %s", tag, name);
        if (bone_parent) CHECK(strcmp(o->parent_bone, json_get_str(bo, "parent_bone", "")) == 0, "%s: osso pai de %s", tag, name);
        if (o->type == OBJ_EMPTY && json_get(bo, "empty_display_size"))
            CHECK(fabsf(o->empty_size - (float)json_get_num(bo, "empty_display_size", 1)) < 1e-4f, "%s: tamanho do empty %s",
                  tag, name);
        if (o->type == OBJ_MESH && o->mesh >= 0) {
            const Mesh* m = &s->meshes[o->mesh];
            const JsonValue* vs = json_get(bo, "vertices");
            CHECK(m->vert_count == json_len(vs), "%s: %s com %d vértices (Blender %d)", tag, name, (int)m->vert_count, (int)json_len(vs));
            float dv = 0.0f;
            for (uint32_t v = 0; v < m->vert_count && v < json_len(vs); v++) {
                const JsonValue* q = json_at(vs, v);
                dv = fmaxf(dv, fmaxf(fabsf(m->co[v].x - (float)json_num(json_at(q, 0), 0)),
                                     fmaxf(fabsf(m->co[v].y - (float)json_num(json_at(q, 1), 0)), fabsf(m->co[v].z - (float)json_num(json_at(q, 2), 0)))));
            }
            CHECK(dv < 1e-5f, "%s: vértices de %s diferem %g", tag, name, dv);
            const JsonValue* polys = json_get(bo, "polygons");
            CHECK(m->face_count == json_len(polys), "%s: %s com %d faces (Blender %d)", tag, name, (int)m->face_count, (int)json_len(polys));
            int bad_faces = 0, smooth = 0, bad_shade = 0;
            for (uint32_t fi = 0; fi < m->face_count && fi < json_len(polys); fi++) {
                const JsonValue* p = json_at(polys, fi);
                const JsonValue* fv = json_at(p, 0);
                bool same = json_len(fv) == m->face_size[fi] && json_int(json_at(p, 1), -1) == m->face_mat[fi];
                for (uint32_t k = 0; same && k < m->face_size[fi]; k++) same = json_int(json_at(fv, k), -1) == (int)m->loops[m->face_start[fi] + k];
                bad_faces += !same;
                bool js = json_at(p, 2)->type == JSON_TRUE;
                smooth += js;
                bad_shade += mesh_face_smooth(m, fi) != js;
            }
            CHECK(bad_faces == 0, "%s: %d faces de %s diferem (vértices ou material)", tag, bad_faces, name);
            // Flat faces are told by corner normals equal to the face's within 1e-7: a skinned mesh's normals pass
            // through the bind pose, and that rounding alone decides its flat faces (Blender's own count changes
            // between versions), so there only the majority is compared
            if (m->vgroup_count)
                CHECK((int)mesh_smooth_face_count(m) * 2 > (int)m->face_count == smooth * 2 > (int)json_len(polys),
                      "%s: sombreamento de %s (%u suaves, Blender %d)", tag, name, mesh_smooth_face_count(m), smooth);
            else
                CHECK(bad_shade == 0, "%s: %d faces de %s com outro sombreamento (Blender %d suaves)", tag, bad_shade, name, smooth);
            const JsonValue* uvs = json_get(bo, "uvs");
            float du = 0.0f;
            for (uint32_t l = 0; l < m->loop_count && l < json_len(uvs); l++)
                du = fmaxf(du, fmaxf(fabsf(m->uv[l][0] - (float)json_num(json_at(json_at(uvs, l), 0), 0)),
                                     fabsf(m->uv[l][1] - (float)json_num(json_at(json_at(uvs, l), 1), 0))));
            CHECK(json_len(uvs) == m->loop_count && du < 1e-5f, "%s: UVs de %s diferem %g", tag, name, du);
            const JsonValue* mats = json_get(bo, "materials");
            CHECK((int)json_len(mats) == o->slot_count, "%s: %s com %d slots (Blender %d)", tag, name, o->slot_count, (int)json_len(mats));
            for (int k = 0; k < o->slot_count && k < (int)json_len(mats); k++) {
                int mi = o->mat_slots[k];
                const char* tn = mi >= 0 ? s->materials[mi].name : "";
                CHECK(strcmp(tn, json_str(json_at(mats, (size_t)k), "")) == 0, "%s: slot %d de %s: %s", tag, k, name, tn);
            }
            const JsonValue* ws = json_get(bo, "weights");
            int bad_w = 0, total = 0;
            for (uint32_t v = 0; v < m->vert_count && v < json_len(ws); v++) {
                const JsonValue* list = json_at(ws, v);
                int nz = 0;
                for (int g = 0; g < m->vgroup_count; g++) nz += mesh_weight(m, g, v) > 0.0f;
                if (nz != (int)json_len(list)) bad_w++;
                for (size_t k = 0; k < json_len(list); k++) {
                    int g = mesh_vgroup_find(m, json_str(json_at(json_at(list, k), 0), ""));
                    float wb = (float)json_num(json_at(json_at(list, k), 1), 0);
                    if (g < 0 || fabsf(mesh_weight(m, g, v) - wb) > 1e-5f) bad_w++;
                    total++;
                }
            }
            CHECK(bad_w == 0, "%s: %d pesos de %s diferem (de %d)", tag, bad_w, name, total);
            CHECK((int)json_len(json_get(bo, "vertex_groups")) == m->vgroup_count, "%s: grupos de %s", tag, name);
            const JsonValue* mods = json_get(bo, "modifiers");
            bool arm_mod = json_len(mods) > 0;
            CHECK(arm_mod == o->deform_modifier, "%s: modificador Armature de %s", tag, name);
            if (arm_mod && o->deform_armature >= 0)
                CHECK(strcmp(s->objects[o->deform_armature].name, json_str(json_at(json_at(mods, 0), 1), "")) == 0,
                      "%s: objeto do modificador de %s", tag, name);
        }
        if (o->type == OBJ_CAMERA) {
            const JsonValue* c = json_get(bo, "camera");
            const JsonValue* res = json_get(c, "res");
            float aspect = (float)(json_num(json_at(res, 0), 1920) / json_num(json_at(res, 1), 1080));
            double half = 18.0 / o->cam_lens_mm; // the larger side
            double ay = aspect >= 1.0f ? 2.0 * atan(half / aspect) : 2.0 * atan(half);
            CHECK(fabs(ay - json_get_num(c, "angle_y", 0)) < 1e-5, "%s: campo de visão vertical de %s %g (Blender %g)", tag, name, ay,
                  json_get_num(c, "angle_y", 0));
        }
        if (o->type == OBJ_LIGHT) {
            const JsonValue* l = json_get(bo, "light");
            const char* lt = json_get_str(l, "type", "");
            int want_t = strcmp(lt, "SUN") == 0 ? LIGHT_SUN : strcmp(lt, "SPOT") == 0 ? LIGHT_SPOT : strcmp(lt, "AREA") == 0 ? LIGHT_AREA : LIGHT_POINT;
            CHECK(o->light_type == want_t, "%s: tipo da luz %s", tag, name);
            float e = (float)json_get_num(l, "energy", 0);
            CHECK(fabsf(o->light_power_w - e) <= 1e-4f * fmaxf(1.0f, e), "%s: potência de %s %g (Blender %g)", tag, name, o->light_power_w, e);
            float col[3] = { 0 };
            json_get_floats(l, "color", col, 3);
            CHECK(fabsf(o->light_color[0] - col[0]) + fabsf(o->light_color[1] - col[1]) + fabsf(o->light_color[2] - col[2]) < 1e-5f,
                  "%s: cor de %s", tag, name);
            CHECK(fabsf(o->light_radius - (float)json_get_num(l, "radius", 0)) < 1e-5f, "%s: raio de %s", tag, name);
            if (want_t == LIGHT_SPOT)
                CHECK(fabsf(o->light_spot_size - (float)json_get_num(l, "spot_size", 0)) < 1e-5f &&
                          fabsf(o->light_spot_blend - (float)json_get_num(l, "spot_blend", 0)) < 1e-5f,
                      "%s: cone de %s", tag, name);
        }
        if (o->type == OBJ_ARMATURE) {
            armatures++;
            Armature* a = object_armature(s, o);
            armature_update(a);
            const JsonValue* bones = json_get(bo, "bones");
            CHECK(a && a->bone_count == (int)json_len(bones), "%s: %s com %d ossos (Blender %d)", tag, name, a ? a->bone_count : -1,
                  (int)json_len(bones));
            for (size_t k = 0; a && k < json_len(bones); k++) {
                const JsonValue* bb = json_at(bones, k);
                int bi = armature_find_bone(a, json_get_str(bb, "name", ""));
                CHECK(bi >= 0, "%s: osso %s", tag, json_get_str(bb, "name", ""));
                if (bi < 0) continue;
                const Bone* b = &a->bones[bi];
                const char* bp = b->parent >= 0 ? a->bones[b->parent].name : "";
                CHECK(strcmp(bp, json_get_str(bb, "parent", "")) == 0, "%s: pai do osso %s", tag, b->name);
                float head[3], tail[3];
                json_get_floats(bb, "head", head, 3);
                json_get_floats(bb, "tail", tail, 3);
                float d = fmaxf(v3_len(v3_sub(b->head, v3(head[0], head[1], head[2]))), v3_len(v3_sub(b->tail, v3(tail[0], tail[1], tail[2]))));
                CHECK(d < 1e-4f, "%s: cabeça/cauda do osso %s diferem %g", tag, b->name, d);
                float dr = gj_matdiff(b->rest, gj_mat(json_get(bb, "matrix_local")));
                CHECK(dr < 1e-4f, "%s: matriz de repouso do osso %s difere %g", tag, b->name, dr);
            }
            CHECK(a && a->in_front == json_get_bool(bo, "show_in_front", false), "%s: %s na frente", tag, name);
        }
        // The action the object plays
        // Blender plays the first animation and stashes the others in the NLA; Tlender (no NLA) also plays, on the
        // objects the first one leaves out, the first animation that moves them. The frames below are compared with
        // Blender's assignment.
        const char* act = json_get_str(bo, "action", "");
        int ai = o->layer_action[0];
        if (act[0]) CHECK(ai >= 0 && ai == gt_find_action(s, act, name), "%s: %s toca a action %s", tag, name, act);
        else if (ai >= 0) {
            bool stashed = false;
            const JsonValue* aev = json_get(ref, "action_eval");
            for (size_t k = 0; k < json_len(aev); k++)
                stashed |= strcmp(json_get_str(json_at(aev, k), "object", ""), name) == 0 &&
                           gt_find_action(s, json_get_str(json_at(aev, k), "action", ""), name) == ai;
            CHECK(stashed, "%s: %s toca uma action que o Blender guarda no NLA", tag, name);
            o->layer_action[0] = -1;
        }
    }
    CHECK(armatures > 0, "%s: com armature", tag);
    // Materials
    const JsonValue* mats = json_get(ref, "materials");
    for (size_t i = 0; i < json_len(mats); i++) gt_compare_material(s, json_at(mats, i), tag);
    CHECK(s->material_count == (int)json_len(mats), "%s: %d materiais (Blender %d)", tag, s->material_count, (int)json_len(mats));
    // Images: the pixels Blender reads from the same files
    const JsonValue* imgs = json_get(ref, "images");
    for (size_t i = 0; i < json_len(imgs); i++) {
        const JsonValue* bi = json_at(imgs, i);
        const char* iname = json_get_str(bi, "name", "");
        const char* path = NULL;
        for (int mi = 0; mi < s->material_count && !path; mi++) {
            const NodeTree* t = s->materials[mi].tree;
            for (int n = 0; t && n < t->node_count && !path; n++) {
                if (t->nodes[n].type != NODE_TEX_IMAGE) continue;
                const char* base = t->nodes[n].image;
                for (const char* p = t->nodes[n].image; *p; p++)
                    if (*p == '/' || *p == '\\') base = p + 1;
                size_t ln = strlen(iname);
                if (strncmp(base, iname, ln) == 0 && base[ln] == '.') path = t->nodes[n].image;
            }
        }
        CHECK(path != NULL, "%s: imagem %s usada", tag, iname);
        if (!path) continue;
        int w = 0, h = 0;
        char err[160] = "";
        uint8_t* px = png_read_rgba(path, &w, &h, err, sizeof err);
        CHECK(px && w == json_int(json_at(json_get(bi, "size"), 0), -1) && h == json_int(json_at(json_get(bi, "size"), 1), -1),
              "%s: imagem %s lida (%s)", tag, iname, err);
        const JsonValue* smp = json_get(bi, "samples");
        int maxd = 0;
        for (size_t k = 0; px && k < json_len(smp); k++) {
            const JsonValue* q = json_at(smp, k);
            int x = json_int(json_at(q, 0), 0), y = json_int(json_at(q, 1), 0);
            const uint8_t* p = px + ((size_t)(h - 1 - y) * (size_t)w + (size_t)x) * 4; // Blender's rows start at the bottom
            for (int c = 0; c < 4; c++) {
                int want = (int)lround(json_num(json_at(q, (size_t)(2 + c)), 0) * 255.0);
                maxd = abs(p[c] - want) > maxd ? abs(p[c] - want) : maxd;
            }
        }
        CHECK(px && maxd == 0, "%s: pixels da imagem %s diferem %d", tag, iname, maxd);
        free(px);
    }
    // Animation: the frames with the active actions, then every action on its own
    const JsonValue* ev = json_get(ref, "eval");
    for (size_t i = 0; i < json_len(ev); i++) gt_compare_frame(s, json_at(ev, i), tag, NULL);
    const JsonValue* aev = json_get(ref, "action_eval");
    CHECK(json_len(aev) >= 3, "%s: referência com as actions", tag);
    for (size_t i = 0; i < json_len(aev); i++) {
        const JsonValue* e = json_at(aev, i);
        const char* on = json_get_str(e, "object", "");
        Object* o = gt_object(s, on);
        int ai = o ? gt_find_action(s, json_get_str(e, "action", ""), on) : -1;
        CHECK(ai >= 0, "%s: action %s de %s", tag, json_get_str(e, "action", ""), on);
        if (ai < 0) continue;
        int keep = o->layer_action[0];
        o->layer_action[0] = ai;
        char t2[160];
        snprintf(t2, sizeof t2, "%s/%s", tag, json_get_str(e, "action", ""));
        const JsonValue* frames = json_get(e, "frames");
        for (size_t k = 0; k < json_len(frames); k++) {
            const JsonValue* fr = json_at(frames, k);
            JsonValue world_obj, pose_obj;
            JsonMember wm = { on, *json_get(fr, "world") };
            world_obj.type = JSON_OBJECT;
            world_obj.count = 1;
            world_obj.members = &wm;
            JsonMember pm = { on, { 0 } };
            if (json_get(fr, "pose")) pm.value = *json_get(fr, "pose");
            pose_obj.type = JSON_OBJECT;
            pose_obj.count = json_get(fr, "pose") ? 1 : 0;
            pose_obj.members = &pm;
            JsonMember mem[3] = { { "frame", *json_get(fr, "frame") }, { "world", world_obj }, { "pose", pose_obj } };
            JsonValue fake;
            fake.type = JSON_OBJECT;
            fake.count = 3;
            fake.members = mem;
            gt_compare_frame(s, &fake, t2, on);
        }
        o = gt_object(s, on);
        o->layer_action[0] = keep;
    }
    gt_eval(s, 1.0f);
}

static bool gt_read_json(const char* path, JsonDoc* d) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = malloc((size_t)n + 1);
    bool ok = buf && fread(buf, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    char err[160];
    ok = ok && json_parse(buf, (size_t)n, d, err, sizeof err);
    free(buf);
    return ok;
}

static const char* gt_tmp_dir(void) {
    static char dir[512];
    if (!dir[0]) {
        snprintf(dir, sizeof dir, "tlender_test_gltf_images");
        gltf_make_dir(dir);
    }
    return dir;
}

static bool gt_import_in(Scene* s, const char* path, IoImportOptions* opt, IoReport* rep, const char* sub, char* err, size_t cap) {
    scene_init_empty(s);
    s->render.res_x = 1920;
    s->render.res_y = 1080;
    IoImportOptions o;
    if (!opt) {
        io_format_defaults(&g_io_gltf, &o, NULL);
        opt = &o;
    }
    char dir[600];
    snprintf(dir, sizeof dir, "%s/%s", gt_tmp_dir(), sub);
    gltf_make_dir(dir);
    return gltf_import_file_ex(s, path, opt, rep, dir, err, cap);
}

static bool gt_import(Scene* s, const char* path, IoImportOptions* opt, IoReport* rep, char* err, size_t cap) {
    return gt_import_in(s, path, opt, rep, "misc", err, cap);
}

static void test_gltf_reference(const char* ver) {
    char path[512], jpath[512], tag[64];
    snprintf(path, sizeof path, "%s/tests/data/gltf/%s/scene.glb", TLENDER_SOURCE_DIR, ver);
    snprintf(jpath, sizeof jpath, "%s/tests/data/gltf/%s/scene.json", TLENDER_SOURCE_DIR, ver);
    snprintf(tag, sizeof tag, "glTF %s", ver);
    JsonDoc ref;
    if (!gt_read_json(jpath, &ref)) {
        CHECK(false, "%s: referência %s", tag, jpath);
        return;
    }
    static Scene s;
    IoReport rep;
    char err[256] = "";
    double t0 = tl_time_seconds();
    bool ok = gt_import_in(&s, path, NULL, &rep, ver, err, sizeof err);
    double t1 = tl_time_seconds();
    CHECK(ok, "%s: importado (%s)", tag, err);
    if (ok) {
        if (g_gltf_verbose) printf("  %s: %.1f ms, avisos: %s\n", tag, (t1 - t0) * 1000.0, rep.warnings);
        gt_compare(&s, &ref.root, tag);
    }
    scene_clear(&s);
    json_free(&ref);
}

// The .gltf variants (separate .bin and textures, embedded data URIs) import like the GLB.
static void test_gltf_variants(void) {
    static const char* const files[] = { "scene_sep.gltf", "scene_emb.gltf" };
    char jpath[512];
    snprintf(jpath, sizeof jpath, "%s/tests/data/gltf/v501/scene.json", TLENDER_SOURCE_DIR);
    JsonDoc ref;
    if (!gt_read_json(jpath, &ref)) return;
    for (size_t i = 0; i < 2; i++) {
        char path[512], tag[64], err[256] = "";
        snprintf(path, sizeof path, "%s/tests/data/gltf/v501/%s", TLENDER_SOURCE_DIR, files[i]);
        snprintf(tag, sizeof tag, "glTF %s", files[i]);
        static Scene s;
        IoReport rep;
        bool ok = gt_import_in(&s, path, NULL, &rep, files[i], err, sizeof err);
        CHECK(ok, "%s: importado (%s)", tag, err);
        if (ok) gt_compare(&s, &ref.root, tag);
        scene_clear(&s);
    }
    json_free(&ref);
}

// --- Spec checks ------------------------------------------------------------------------------
// The rules of the glTF 2.0 spec an exporter must keep (and the validator of Khronos checks): GLB layout and padding,
// views inside their buffer and 4-byte aligned, accessors inside their view and aligned to their component size,
// min/max of POSITION and of animation inputs present and exact, attribute and index types, unit normals and
// quaternions, weights summing to 1, a node tree without cycles, valid references everywhere, extensions declared.

typedef struct GtCheck {
    char why[512];
    int fails;
} GtCheck;

static void gc_fail(GtCheck* g, const char* fmt, ...) {
    if (!g->fails++) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(g->why, sizeof g->why, fmt, ap);
        va_end(ap);
    }
}

static int gc_csize(int ct) {
    return ct == GLTF_FLOAT || ct == GLTF_UNSIGNED_INT ? 4 : ct == GLTF_SHORT || ct == GLTF_UNSIGNED_SHORT ? 2 : ct == GLTF_BYTE || ct == GLTF_UNSIGNED_BYTE ? 1 : 0;
}

static void gc_accessor_type(GtCheck* g, const GltfDoc* d, int acc, const char* what, const char* type, const int* ctypes, int nct) {
    const JsonValue* a = gltf_item(d->accessors, acc);
    if (!a) {
        gc_fail(g, "%s: accessor %d inexistente", what, acc);
        return;
    }
    if (type && strcmp(json_get_str(a, "type", ""), type) != 0) gc_fail(g, "%s: tipo %s (esperado %s)", what, json_get_str(a, "type", ""), type);
    int ct = json_get_int(a, "componentType", 0);
    bool okc = false;
    for (int i = 0; i < nct; i++) okc |= ct == ctypes[i];
    if (!okc) gc_fail(g, "%s: componentType %d", what, ct);
}

static bool gt_validate(const char* path, GtCheck* g) {
    memset(g, 0, sizeof *g);
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        gc_fail(g, "arquivo não existe");
        return false;
    }
    fseek(f, 0, SEEK_END);
    long fl = ftell(f);
    fclose(f);
    GltfDoc d;
    char err[256] = "";
    if (!gltf_doc_load(&d, path, err, sizeof err)) {
        gc_fail(g, "não lido: %s", err);
        return false;
    }
    if (d.glb) { // header length, chunk order, padding
        const uint8_t* p = d.file;
        uint32_t total, jl, jt;
        memcpy(&total, p + 8, 4);
        memcpy(&jl, p + 12, 4);
        memcpy(&jt, p + 16, 4);
        if (total != (uint32_t)fl) gc_fail(g, "GLB: tamanho %u no cabeçalho, arquivo %ld", total, fl);
        if (jt != GLB_CHUNK_JSON || jl % 4) gc_fail(g, "GLB: bloco JSON");
        for (uint32_t i = 0; i < jl && 20 + i < total; i++)
            if (p[20 + i] == 0) gc_fail(g, "GLB: JSON com zeros (o enchimento é com espaços)");
        if (20 + jl < total) {
            uint32_t bl, bt;
            memcpy(&bl, p + 20 + jl, 4);
            memcpy(&bt, p + 24 + jl, 4);
            if (bt != GLB_CHUNK_BIN || bl % 4 || 28 + jl + bl != total) gc_fail(g, "GLB: bloco BIN");
        }
    }
    const JsonValue* root = d.root;
    if (strcmp(json_get_str(json_get(root, "asset"), "version", ""), "2.0") != 0) gc_fail(g, "asset.version");
    const JsonValue* bufs = json_get(root, "buffers");
    for (int i = 0; i < (int)json_len(bufs); i++) {
        double bl = json_get_num(json_at(bufs, (size_t)i), "byteLength", -1);
        if (bl < 1 || i >= d.buffer_count || !d.buffers[i].data || (double)d.buffers[i].len < bl)
            gc_fail(g, "buffer %d: byteLength %g, dados %d", i, bl, i < d.buffer_count ? (int)d.buffers[i].len : -1);
    }
    for (size_t i = 0; i < json_len(d.views); i++) {
        const JsonValue* v = json_at(d.views, i);
        int b = json_get_int(v, "buffer", -1);
        double off = json_get_num(v, "byteOffset", 0), n = json_get_num(v, "byteLength", -1);
        if (b < 0 || b >= (int)json_len(bufs) || off + n > json_get_num(json_at(bufs, (size_t)b), "byteLength", 0) || n < 1)
            gc_fail(g, "bufferView %d fora do buffer", (int)i);
        if ((int64_t)off % 4) gc_fail(g, "bufferView %d desalinhado (%g)", (int)i, off);
        int t = json_get_int(v, "target", 0);
        if (t && t != GLTF_ARRAY_BUFFER && t != GLTF_ELEMENT_ARRAY_BUFFER) gc_fail(g, "bufferView %d: target %d", (int)i, t);
    }
    for (size_t i = 0; i < json_len(d.accessors); i++) {
        const JsonValue* a = json_at(d.accessors, i);
        GltfAccessorInfo info;
        if (!gltf_accessor_info(&d, (int)i, &info) || info.count < 1) {
            gc_fail(g, "accessor %d: tipo, componente ou contagem", (int)i);
            continue;
        }
        int cs = gc_csize(info.ctype);
        const JsonValue* v = gltf_item(d.views, json_get_int(a, "bufferView", -1));
        double off = json_get_num(a, "byteOffset", 0);
        if (v) {
            double voff = json_get_num(v, "byteOffset", 0), vl = json_get_num(v, "byteLength", 0);
            int stride = json_get_int(v, "byteStride", 0);
            int elem = cs * info.comps;
            if (stride && (stride < elem || stride % 4 || stride > 252)) gc_fail(g, "accessor %d: byteStride %d", (int)i, stride);
            if (off + (double)(stride ? stride : elem) * (info.count - 1) + elem > vl) gc_fail(g, "accessor %d fora da view", (int)i);
            if ((int64_t)(voff + off) % cs) gc_fail(g, "accessor %d desalinhado", (int)i);
        }
        if (info.normalized && (info.ctype == GLTF_FLOAT || info.ctype == GLTF_UNSIGNED_INT)) gc_fail(g, "accessor %d normalizado", (int)i);
        if (info.has_min != info.has_max) gc_fail(g, "accessor %d: min sem max", (int)i);
        if (info.has_min) { // exact bounds
            int count, comps;
            float* data = gltf_read_floats(&d, (int)i, &count, &comps);
            for (int c = 0; data && c < comps; c++) {
                float mn = 1e30f, mx = -1e30f;
                for (int k = 0; k < count; k++) {
                    mn = fminf(mn, data[(size_t)k * (size_t)comps + (size_t)c]);
                    mx = fmaxf(mx, data[(size_t)k * (size_t)comps + (size_t)c]);
                }
                if ((float)info.min[c] != mn || (float)info.max[c] != mx)
                    gc_fail(g, "accessor %d: min/max %g..%g, dados %g..%g", (int)i, info.min[c], info.max[c], mn, mx);
            }
            free(data);
        }
    }
    // Meshes
    static const int FLT[] = { GLTF_FLOAT };
    static const int IDX[] = { GLTF_UNSIGNED_BYTE, GLTF_UNSIGNED_SHORT, GLTF_UNSIGNED_INT };
    static const int JNT[] = { GLTF_UNSIGNED_BYTE, GLTF_UNSIGNED_SHORT };
    for (size_t mi = 0; mi < json_len(d.meshes); mi++) {
        const JsonValue* prims = json_get(json_at(d.meshes, mi), "primitives");
        if (!json_len(prims)) gc_fail(g, "malha %d sem primitivas", (int)mi);
        for (size_t pi = 0; pi < json_len(prims); pi++) {
            const JsonValue* pr = json_at(prims, pi);
            const JsonValue* at = json_get(pr, "attributes");
            int pos = json_get_int(at, "POSITION", -1);
            GltfAccessorInfo pinfo;
            if (!gltf_accessor_info(&d, pos, &pinfo)) {
                gc_fail(g, "malha %d: sem POSITION", (int)mi);
                continue;
            }
            gc_accessor_type(g, &d, pos, "POSITION", "VEC3", FLT, 1);
            if (!pinfo.has_min) gc_fail(g, "malha %d: POSITION sem min/max", (int)mi);
            for (uint32_t k = 0; at && k < at->count; k++) {
                const char* name = at->members[k].key;
                int acc = json_int(&at->members[k].value, -1);
                GltfAccessorInfo ai;
                if (!gltf_accessor_info(&d, acc, &ai) || ai.count != pinfo.count) gc_fail(g, "malha %d: %s com outra contagem", (int)mi, name);
                if (strcmp(name, "NORMAL") == 0) {
                    gc_accessor_type(g, &d, acc, name, "VEC3", FLT, 1);
                    int c, n;
                    float* nv = gltf_read_floats(&d, acc, &c, &n);
                    for (int q = 0; nv && q < c; q++) {
                        float l = sqrtf(nv[3 * q] * nv[3 * q] + nv[3 * q + 1] * nv[3 * q + 1] + nv[3 * q + 2] * nv[3 * q + 2]);
                        if (fabsf(l - 1.0f) > 1e-3f) {
                            gc_fail(g, "malha %d: normal de comprimento %g", (int)mi, l);
                            break;
                        }
                    }
                    free(nv);
                }
                if (strncmp(name, "TEXCOORD_", 9) == 0) gc_accessor_type(g, &d, acc, name, "VEC2", FLT, 1);
                if (strncmp(name, "JOINTS_", 7) == 0) gc_accessor_type(g, &d, acc, name, "VEC4", JNT, 2);
                if (strncmp(name, "WEIGHTS_", 8) == 0) {
                    gc_accessor_type(g, &d, acc, name, "VEC4", FLT, 1);
                    int c, n;
                    float* w = gltf_read_floats(&d, acc, &c, &n);
                    for (int q = 0; w && q < c; q++) {
                        float sum = w[4 * q] + w[4 * q + 1] + w[4 * q + 2] + w[4 * q + 3];
                        if (fabsf(sum - 1.0f) > 2e-3f) {
                            gc_fail(g, "malha %d: pesos somam %g", (int)mi, sum);
                            break;
                        }
                    }
                    free(w);
                }
            }
            int ia = json_get_int(pr, "indices", -1);
            if (ia >= 0) {
                gc_accessor_type(g, &d, ia, "indices", "SCALAR", IDX, 3);
                int c, n;
                uint32_t* iv = gltf_read_uints(&d, ia, &c, &n);
                for (int q = 0; iv && q < c; q++)
                    if (iv[q] >= (uint32_t)pinfo.count) {
                        gc_fail(g, "malha %d: índice %u >= %d", (int)mi, iv[q], pinfo.count);
                        break;
                    }
                if (c % 3) gc_fail(g, "malha %d: índices não formam triângulos", (int)mi);
                free(iv);
                const JsonValue* v = gltf_item(d.views, json_get_int(gltf_item(d.accessors, ia), "bufferView", -1));
                if (json_get_int(v, "target", GLTF_ELEMENT_ARRAY_BUFFER) != GLTF_ELEMENT_ARRAY_BUFFER) gc_fail(g, "índices: target");
            }
            int mat = json_get_int(pr, "material", -1);
            if (json_get(pr, "material") && !gltf_item(d.materials, mat)) gc_fail(g, "malha %d: material %d", (int)mi, mat);
        }
    }
    // Nodes: one parent each, no cycles, valid references, unit quaternions
    int nn = (int)json_len(d.nodes);
    int* parent = malloc(sizeof(int) * ((size_t)nn + 1));
    for (int i = 0; parent && i < nn; i++) parent[i] = -1;
    for (int i = 0; parent && i < nn; i++) {
        const JsonValue* n = json_at(d.nodes, (size_t)i);
        const JsonValue* kids = json_get(n, "children");
        for (size_t k = 0; k < json_len(kids); k++) {
            int c = json_int(json_at(kids, k), -1);
            if (c < 0 || c >= nn || parent[c] >= 0 || c == i) gc_fail(g, "nó %d: filho %d inválido ou com dois pais", i, c);
            else parent[c] = i;
        }
        if (json_get(n, "matrix") && (json_get(n, "translation") || json_get(n, "rotation") || json_get(n, "scale")))
            gc_fail(g, "nó %d: matriz e TRS", i);
        float r[4] = { 0, 0, 0, 1 };
        if (json_get_floats(n, "rotation", r, 4) == 4 && fabsf(sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2] + r[3] * r[3]) - 1.0f) > 1e-5f)
            gc_fail(g, "nó %d: quatérnio não unitário", i);
        if (json_get(n, "mesh") && !gltf_item(d.meshes, json_get_int(n, "mesh", -1))) gc_fail(g, "nó %d: malha", i);
        if (json_get(n, "skin") && !gltf_item(d.skins, json_get_int(n, "skin", -1))) gc_fail(g, "nó %d: skin", i);
        if (json_get(n, "camera") && !gltf_item(d.cameras, json_get_int(n, "camera", -1))) gc_fail(g, "nó %d: câmera", i);
        const JsonValue* le = json_get(json_get(n, "extensions"), "KHR_lights_punctual");
        if (le && !gltf_item(d.lights, json_get_int(le, "light", -1))) gc_fail(g, "nó %d: luz", i);
    }
    for (int i = 0; parent && i < nn; i++) {
        int steps = 0;
        for (int x = parent[i]; x >= 0 && steps <= nn; x = parent[x]) steps++;
        if (steps > nn) gc_fail(g, "ciclo nos nós");
    }
    const JsonValue* sc = gltf_item(d.scenes, json_get_int(root, "scene", 0));
    for (size_t k = 0; k < json_len(json_get(sc, "nodes")); k++) {
        int r = json_int(json_at(json_get(sc, "nodes"), k), -1);
        if (r < 0 || r >= nn || (parent && parent[r] >= 0)) gc_fail(g, "cena: raiz %d inválida", r);
    }
    free(parent);
    // Skins
    for (size_t si = 0; si < json_len(d.skins); si++) {
        const JsonValue* sk = json_at(d.skins, si);
        const JsonValue* j = json_get(sk, "joints");
        for (size_t k = 0; k < json_len(j); k++)
            if (!gltf_item(d.nodes, json_int(json_at(j, k), -1))) gc_fail(g, "skin %d: junta inválida", (int)si);
        GltfAccessorInfo ib;
        if (gltf_accessor_info(&d, json_get_int(sk, "inverseBindMatrices", -1), &ib) &&
            (ib.count != (int)json_len(j) || ib.comps != 16 || ib.ctype != GLTF_FLOAT))
            gc_fail(g, "skin %d: inverseBindMatrices", (int)si);
    }
    // Animations
    for (size_t ai = 0; ai < json_len(d.animations); ai++) {
        const JsonValue* an = json_at(d.animations, ai);
        const JsonValue* smp = json_get(an, "samplers");
        for (size_t k = 0; k < json_len(smp); k++) {
            const JsonValue* s = json_at(smp, k);
            GltfAccessorInfo in, out;
            int ia = json_get_int(s, "input", -1), oa = json_get_int(s, "output", -1);
            const char* ip = json_get_str(s, "interpolation", "LINEAR");
            if (!gltf_accessor_info(&d, ia, &in) || !gltf_accessor_info(&d, oa, &out) || in.comps != 1 || in.ctype != GLTF_FLOAT ||
                !in.has_min) {
                gc_fail(g, "animação %d: sampler %d (entrada sem min/max?)", (int)ai, (int)k);
                continue;
            }
            int mul = strcmp(ip, "CUBICSPLINE") == 0 ? 3 : 1;
            if (out.count != in.count * mul) gc_fail(g, "animação %d: saída com %d valores para %d tempos", (int)ai, out.count, in.count);
            int c, n;
            float* t = gltf_read_floats(&d, ia, &c, &n);
            for (int q = 1; t && q < c; q++)
                if (t[q] <= t[q - 1]) {
                    gc_fail(g, "animação %d: tempos não crescem", (int)ai);
                    break;
                }
            free(t);
        }
        const JsonValue* ch = json_get(an, "channels");
        for (size_t k = 0; k < json_len(ch); k++) {
            const JsonValue* c = json_at(ch, k);
            const JsonValue* tg = json_get(c, "target");
            const char* p = json_get_str(tg, "path", "");
            const JsonValue* s = gltf_item(smp, json_get_int(c, "sampler", -1));
            if (!s || !gltf_item(d.nodes, json_get_int(tg, "node", -1))) gc_fail(g, "animação %d: canal %d", (int)ai, (int)k);
            GltfAccessorInfo out;
            if (s && gltf_accessor_info(&d, json_get_int(s, "output", -1), &out)) {
                int want = strcmp(p, "rotation") == 0 ? 4 : strcmp(p, "weights") == 0 ? 1 : 3;
                if (out.comps != want) gc_fail(g, "animação %d: %s com %d componentes", (int)ai, p, out.comps);
            }
        }
    }
    // Materials, textures, images
    for (size_t mi = 0; mi < json_len(d.materials); mi++) {
        const JsonValue* m = json_at(d.materials, mi);
        const JsonValue* pbr = json_get(m, "pbrMetallicRoughness");
        const JsonValue* infos[] = { json_get(pbr, "baseColorTexture"), json_get(pbr, "metallicRoughnessTexture"),
                                     json_get(m, "normalTexture"), json_get(m, "emissiveTexture") };
        for (size_t k = 0; k < 4; k++)
            if (infos[k] && !gltf_item(d.textures, json_get_int(infos[k], "index", -1))) gc_fail(g, "material %d: textura", (int)mi);
        const char* am = json_get_str(m, "alphaMode", "OPAQUE");
        if (strcmp(am, "OPAQUE") && strcmp(am, "MASK") && strcmp(am, "BLEND")) gc_fail(g, "material %d: alphaMode", (int)mi);
    }
    for (size_t ti = 0; ti < json_len(d.textures); ti++) {
        const JsonValue* t = json_at(d.textures, ti);
        if (!gltf_item(d.images, json_get_int(t, "source", -1))) gc_fail(g, "textura %d: imagem", (int)ti);
        if (json_get(t, "sampler") && !gltf_item(d.samplers, json_get_int(t, "sampler", -1))) gc_fail(g, "textura %d: sampler", (int)ti);
    }
    for (size_t ii = 0; ii < json_len(d.images); ii++) {
        const JsonValue* im = json_at(d.images, ii);
        bool uri = json_get(im, "uri") != NULL, view = json_get(im, "bufferView") != NULL;
        if (uri == view || (view && !json_get(im, "mimeType"))) gc_fail(g, "imagem %d: uri ou bufferView + mimeType", (int)ii);
    }
    // Extensions used are declared
    const JsonValue* used = json_get(root, "extensionsUsed");
    bool lights = false;
    for (int i = 0; i < nn; i++) lights |= json_get(json_get(json_at(d.nodes, (size_t)i), "extensions"), "KHR_lights_punctual") != NULL;
    bool declared = false;
    for (size_t k = 0; k < json_len(used); k++) declared |= strcmp(json_str(json_at(used, k), ""), "KHR_lights_punctual") == 0;
    if (lights && !declared) gc_fail(g, "KHR_lights_punctual usada sem extensionsUsed");
    for (size_t ci = 0; ci < json_len(d.cameras); ci++) {
        const JsonValue* cam = json_get(json_at(d.cameras, ci), "perspective");
        if (cam && (json_get_num(cam, "yfov", 0) <= 0 || json_get_num(cam, "znear", 0) <= 0)) gc_fail(g, "câmera %d", (int)ci);
    }
    gltf_doc_free(&d);
    return g->fails == 0;
}

// --- Round trip ---------------------------------------------------------------------------------

typedef struct GtPoints {
    vec3* p;
    int n, cap;
} GtPoints;

static void gp_add(GtPoints* g, vec3 p) {
    if (g->n == g->cap) {
        g->cap = g->cap ? g->cap * 2 : 1024;
        g->p = realloc(g->p, sizeof(vec3) * (size_t)g->cap);
    }
    g->p[g->n++] = p;
}

// The world positions of every deformed mesh vertex of the scene's meshes (by object name).
static void gt_mesh_points(Scene* s, const char* name, GtPoints* out) {
    Object* o = gt_object(s, name);
    const Mesh* m = o ? object_eval_mesh(s, o) : NULL;
    if (!m) return;
    mat4 w = object_matrix(o);
    for (uint32_t v = 0; v < m->vert_count; v++) gp_add(out, mat4_mul_point(w, m->co[v]));
}

// Largest distance from a point of a to the nearest point of b (a grid of cells of `cell`).
static float gt_points_dist(const GtPoints* a, const GtPoints* b, float cell) {
    if (!a->n) return 0.0f;
    if (!b->n) return 1e30f;
    int hcap = 1;
    while (hcap < b->n * 2) hcap <<= 1;
    int* head = malloc(sizeof(int) * (size_t)hcap);
    int* next = malloc(sizeof(int) * (size_t)b->n);
    for (int i = 0; i < hcap; i++) head[i] = -1;
#define GT_CELL(p, dx, dy, dz)                                                                                    \
    ((uint32_t)(((int64_t)floorf((p).x / cell) + (dx)) * 73856093 ^ ((int64_t)floorf((p).y / cell) + (dy)) * 19349663 ^ \
                ((int64_t)floorf((p).z / cell) + (dz)) * 83492791) & (uint32_t)(hcap - 1))
    for (int i = 0; i < b->n; i++) {
        uint32_t h = GT_CELL(b->p[i], 0, 0, 0);
        next[i] = head[h];
        head[h] = i;
    }
    float worst = 0.0f;
    for (int i = 0; i < a->n; i++) {
        float best = 1e30f;
        for (int dx = -1; dx <= 1; dx++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dz = -1; dz <= 1; dz++)
                    for (int k = head[GT_CELL(a->p[i], dx, dy, dz)]; k >= 0; k = next[k]) {
                        float d = v3_len(v3_sub(a->p[i], b->p[k]));
                        if (d < best) best = d;
                    }
        if (best > worst) worst = best;
    }
#undef GT_CELL
    free(head);
    free(next);
    return worst;
}

// Area lights are left out (as by Blender's export) and so are meshes of edges only (custom bone shapes): glTF keeps
// triangles, they become empty nodes (Blender's export too, without Loose Edges).
static bool gt_compared_object(const Scene* s, const Object* o) {
    if (o->type == OBJ_MESH && o->mesh >= 0 && s->meshes[o->mesh].face_count == 0) return false;
    return !(o->type == OBJ_LIGHT && o->light_type == LIGHT_AREA);
}

// The frames compared: the start of the scene's range, a few inside it and its end.
static int gt_frames(const Scene* s, float* out) {
    int n = 0, a = s->frame_start, b = s->frame_end > s->frame_start ? s->frame_end : s->frame_start;
    float f[4] = { (float)a, (float)(a + 5), (float)(a + (b - a) / 2), (float)(a + 11) };
    for (int i = 0; i < 4; i++)
        if (f[i] <= b) out[n++] = f[i];
    return n;
}

static bool gt_sheared(const Armature* a, int bone) {
    for (int p = a->bones[bone].parent; p >= 0; p = a->bones[p].parent) {
        float s[3];
        for (int c = 0; c < 3; c++) s[c] = v3_len(v3(a->bones[p].pose.m[c * 4], a->bones[p].pose.m[c * 4 + 1], a->bones[p].pose.m[c * 4 + 2]));
        if (fmaxf(s[0], fmaxf(s[1], s[2])) - fminf(s[0], fminf(s[1], s[2])) > 1e-3f) return true;
    }
    return false;
}

static bool gt_bbone_deformed(const Scene* s, const Object* o) {
    const Armature* a = o->deform_modifier && o->deform_armature >= 0 ? object_armature_c(s, &s->objects[o->deform_armature]) : NULL;
    for (int b = 0; a && b < a->bone_count; b++)
        if (a->bones[b].bbone_segments > 1 && a->bones[b].deform) return true;
    return false;
}

static void gt_roundtrip_compare(Scene* a, Scene* b, const char* tag, bool check_materials) {
    int compared = 0;
    for (int i = 0; i < a->object_count; i++) {
        const Object* oa = &a->objects[i];
        if (!gt_compared_object(a, oa)) continue;
        const Object* ob = gt_object(b, oa->name);
        CHECK(ob != NULL, "%s: %s voltou", tag, oa->name);
        if (!ob) continue;
        compared++;
        CHECK(oa->type == ob->type, "%s: tipo de %s", tag, oa->name);
        if (oa->type == OBJ_CAMERA)
            CHECK(fabsf(oa->cam_lens_mm - ob->cam_lens_mm) < 1e-3f * oa->cam_lens_mm, "%s: lente de %s %g (era %g)", tag, oa->name,
                  ob->cam_lens_mm, oa->cam_lens_mm);
        if (oa->type == OBJ_LIGHT) {
            CHECK(oa->light_type == ob->light_type && fabsf(oa->light_power_w - ob->light_power_w) < 1e-3f * fmaxf(1, oa->light_power_w),
                  "%s: luz %s %g W (era %g)", tag, oa->name, ob->light_power_w, oa->light_power_w);
            if (oa->light_type == LIGHT_SPOT)
                CHECK(fabsf(oa->light_spot_size - ob->light_spot_size) < 1e-5f && fabsf(oa->light_spot_blend - ob->light_spot_blend) < 1e-4f,
                      "%s: cone de %s", tag, oa->name);
        }
        if (oa->type == OBJ_MESH && check_materials) {
            for (int k = 0; k < oa->slot_count; k++) {
                int ma = object_material(oa, k);
                if (ma < 0) continue;
                IoPbr pa, pb;
                io_pbr_from_material(&a->materials[ma], &pa);
                if (pa.approximated) continue;
                // the re-imported slot with the same material name
                const Material* mb = NULL;
                for (int q = 0; q < ob->slot_count; q++) {
                    int x = object_material(ob, q);
                    if (x >= 0 && strcmp(b->materials[x].name, a->materials[ma].name) == 0) mb = &b->materials[x];
                }
                CHECK(mb != NULL, "%s: material %s de %s voltou", tag, a->materials[ma].name, oa->name);
                if (!mb) continue;
                io_pbr_from_material(mb, &pb);
                float d = 0.0f;
                if (!pa.base_color_tex.path[0])
                    for (int c = 0; c < 3; c++) d = fmaxf(d, fabsf(pa.base_color[c] - pb.base_color[c]));
                if (!pa.metallic_tex.path[0]) d = fmaxf(d, fabsf(pa.metallic - pb.metallic));
                if (!pa.roughness_tex.path[0]) d = fmaxf(d, fabsf(pa.roughness - pb.roughness));
                d = fmaxf(d, fabsf(pa.ior - pb.ior));
                d = fmaxf(d, fabsf(pa.transmission - pb.transmission));
                for (int c = 0; c < 3 && !pa.emission_tex.path[0]; c++)
                    d = fmaxf(d, fabsf(pa.emission_color[c] * pa.emission_strength - pb.emission_color[c] * pb.emission_strength));
                CHECK(d < 1e-4f, "%s: valores do material %s diferem %g", tag, a->materials[ma].name, d);
                CHECK(!pa.base_color_tex.path[0] == !pb.base_color_tex.path[0], "%s: textura de cor de %s", tag, a->materials[ma].name);
            }
        }
    }
    CHECK(compared > 0, "%s: objetos comparados", tag);
    float frames[4];
    int nf = gt_frames(a, frames);
    for (int i = 1; i < nf; i++) // ascending: the original plays up to each frame (simulations keep state)
        for (int k = i; k > 0 && frames[k] < frames[k - 1]; k--) {
            float t = frames[k];
            frames[k] = frames[k - 1];
            frames[k - 1] = t;
        }
    float played = (float)a->frame_start - 1.0f;
    for (int fi = 0; fi < nf; fi++) {
        for (float f = played + 1.0f; f < frames[fi]; f += 1.0f) gt_eval(a, f);
        played = frames[fi];
        gt_eval(a, frames[fi]);
        gt_eval(b, frames[fi]);
        float worst = 0.0f, wbone = 0.0f, wdef = 0.0f;
        char wn[160] = "", bn[160] = "", dn[160] = "";
        for (int i = 0; i < a->object_count; i++) {
            const Object* oa = &a->objects[i];
            Object* ob = gt_object(b, oa->name);
            if (!ob || !gt_compared_object(a, oa)) continue;
            float d = gj_matdiff(object_matrix(oa), object_matrix(ob));
            if (d > worst) worst = d, snprintf(wn, sizeof wn, "%s", oa->name);
            if (oa->type == OBJ_ARMATURE) {
                const Armature* aa = object_armature_c(a, oa);
                const Armature* ab = object_armature_c(b, ob);
                for (int k = 0; aa && ab && k < aa->bone_count; k++) {
                    int j = armature_find_bone(ab, aa->bones[k].name);
                    if (j < 0) {
                        wbone = 1e9f;
                        snprintf(bn, sizeof bn, "%s (faltando)", aa->bones[k].name);
                        continue;
                    }
                    // The bones' frames (head and axes): the lengths come from the glTF heuristic
                    mat4 pa = mat4_mul(object_matrix(oa), aa->bones[k].pose), pb = mat4_mul(object_matrix(ob), ab->bones[j].pose);
                    float e = gj_matdiff(pa, pb);
                    // A parent scaled unevenly shears its children, which TRS (glTF, also Blender's export) can't hold
                    if (gt_sheared(aa, k)) e *= 0.02f;
                    if (e > wbone) wbone = e, snprintf(bn, sizeof bn, "%s", aa->bones[k].name);
                }
            }
            if (oa->type == OBJ_MESH && !gt_bbone_deformed(a, oa)) { // glTF has no B-Bones: plain bones (Blender too)
                GtPoints pa = { 0 }, pb = { 0 };
                gt_mesh_points(a, oa->name, &pa);
                gt_mesh_points(b, oa->name, &pb);
                float e = fmaxf(gt_points_dist(&pa, &pb, 1e-3f), gt_points_dist(&pb, &pa, 1e-3f));
                if (g_gltf_verbose && e > 1e-3f) printf("    %s: %d pontos no original, %d de volta\n", oa->name, pa.n, pb.n);
                if (e > wdef) wdef = e, snprintf(dn, sizeof dn, "%s", oa->name);
                free(pa.p);
                free(pb.p);
            }
        }
        CHECK(worst < 2e-4f, "%s: quadro %g: mundo de %s difere %g", tag, frames[fi], wn, worst);
        CHECK(wbone < 2e-4f, "%s: quadro %g: pose de %s difere %g", tag, frames[fi], bn, wbone);
        CHECK(wdef < 2e-4f, "%s: quadro %g: vértices de %s diferem %g", tag, frames[fi], dn, wdef);
        if (g_gltf_verbose) printf("  %s quadro %g: mundo %.2g, ossos %.2g, malhas %.2g\n", tag, frames[fi], worst, wbone, wdef);
    }
    gt_eval(a, (float)a->frame_current);
}

static const char* const GT_VARIANT_EXT[3] = { "glb", "gltf", "gltf" };

static void gt_roundtrip(Scene* src, const char* tag, int variant, bool check_materials) {
    char path[256], t[96];
    snprintf(path, sizeof path, "tlender_test_gltf_%s_%d.%s", tag, variant, GT_VARIANT_EXT[variant]);
    snprintf(t, sizeof t, "glTF ida e volta %s/%d", tag, variant);
    IoExportOptions eo;
    io_format_defaults(&g_io_gltf, NULL, &eo);
    eo.cameras = eo.lights = true;
    eo.variant = variant;
    IoReport rep;
    char err[256] = "";
    // The scene must come back unchanged by the export (it samples the animation)
    gt_eval(src, (float)src->frame_current);
    mat4 before = src->object_count ? object_matrix(&src->objects[src->object_count - 1]) : mat4_identity();
    double t0 = tl_time_seconds();
    bool ok = gltf_export_file(src, path, &eo, &rep, err, sizeof err);
    double t1 = tl_time_seconds();
    CHECK(ok, "%s: exportado (%s)", t, err);
    if (!ok) return;
    if (src->object_count) {
        gt_eval(src, (float)src->frame_current);
        CHECK(gj_matdiff(before, object_matrix(&src->objects[src->object_count - 1])) < 1e-6f, "%s: cena intacta", t);
    }
    GtCheck g;
    CHECK(gt_validate(path, &g), "%s: válido pela especificação: %s (%d problemas)", t, g.why, g.fails);
    static Scene back;
    IoReport irep;
    scene_init_empty(&back);
    back.render = src->render;
    back.fps = src->fps;
    back.frame_start = src->frame_start;
    back.frame_end = src->frame_end;
    back.frame_current = src->frame_current;
    char sub[128];
    snprintf(sub, sizeof sub, "rt_%s_%d", tag, variant);
    char dir[600];
    snprintf(dir, sizeof dir, "%s/%s", gt_tmp_dir(), sub);
    gltf_make_dir(dir);
    ok = gltf_import_file_ex(&back, path, NULL, &irep, dir, err, sizeof err);
    CHECK(ok, "%s: importado de volta (%s)", t, err);
    if (ok) gt_roundtrip_compare(src, &back, t, check_materials);
    if (g_gltf_verbose)
        printf("  %s: %.1f ms, %d nós/objetos, %d malhas, %d actions, %d quadros\n    avisos: %s\n", t, (t1 - t0) * 1000.0,
               rep.objects, rep.meshes, rep.actions, rep.frames, rep.warnings);
    scene_clear(&back);
    if (getenv("TLENDER_GLTF_KEEP")) return;
    tl_remove_file(path);
    if (variant == 1) {
        char bin[300];
        snprintf(bin, sizeof bin, "tlender_test_gltf_%s_%d.bin", tag, variant);
        tl_remove_file(bin);
    }
}

static void test_gltf_export(void) {
    for (int i = 0; i < BE_SCENES; i++) {
        static Scene s;
        if (!be_make_scene(&s, &g_be_scenes[i])) {
            CHECK(false, "glTF: cena %s", g_be_scenes[i].tag);
            continue;
        }
        for (int v = 0; v < 3; v++) gt_roundtrip(&s, g_be_scenes[i].tag, v, true);
        scene_clear(&s);
    }
    // A scene imported from Blender's glTF (textures, two actions on a rig, a bone child) goes out and back too
    static Scene s;
    char path[512], err[256] = "";
    IoReport rep;
    snprintf(path, sizeof path, "%s/tests/data/gltf/v501/scene.glb", TLENDER_SOURCE_DIR);
    if (gt_import_in(&s, path, NULL, &rep, "ref_src", err, sizeof err)) {
        for (int v = 0; v < 3; v++) gt_roundtrip(&s, "ref", v, true);
    }
    scene_clear(&s);
}

// --- Synthetic files ------------------------------------------------------------------------------
// What Blender never writes: CUBICSPLINE and STEP samplers, sparse and quantized accessors, strips and fans, a node
// matrix, images as data URIs and buffer views, KHR_texture_transform, alpha MASK, several scenes, morph targets,
// lines, orthographic cameras, skins without inverse bind matrices, merged vertices and damaged files.

typedef struct GtBuild {
    uint8_t bin[16384];
    size_t len;
    char views[4096], accs[4096];
    int nviews, naccs;
} GtBuild;

static int gb_view(GtBuild* b, const void* data, size_t n, int stride) {
    while (b->len % 4) b->bin[b->len++] = 0;
    memcpy(b->bin + b->len, data, n);
    size_t vl = strlen(b->views);
    snprintf(b->views + vl, sizeof b->views - vl, "%s{\"buffer\":0,\"byteOffset\":%d,\"byteLength\":%d%s%s}", b->nviews ? "," : "",
             (int)b->len, (int)n, stride ? ",\"byteStride\":" : "", "");
    if (stride) {
        vl = strlen(b->views) - 1;
        snprintf(b->views + vl, sizeof b->views - vl, "%d}", stride);
    }
    b->len += n;
    return b->nviews++;
}

static int gb_acc(GtBuild* b, int view, int ctype, int count, const char* type, bool normalized, const char* extra) {
    size_t al = strlen(b->accs);
    snprintf(b->accs + al, sizeof b->accs - al, "%s{%s%s\"componentType\":%d,\"count\":%d,\"type\":\"%s\"%s%s}",
             b->naccs ? "," : "", view >= 0 ? "\"bufferView\":" : "", "", ctype, count, type, normalized ? ",\"normalized\":true" : "",
             extra ? extra : "");
    if (view >= 0) { // insert the view index after the key
        char tmp[4096];
        char* at = strstr(b->accs + al, "\"bufferView\":");
        snprintf(tmp, sizeof tmp, "%d,%s", view, at + 13);
        snprintf(at + 13, sizeof b->accs - (size_t)(at + 13 - b->accs), "%s", tmp);
    }
    return b->naccs++;
}

// The document: the parts after "asset" (nodes, meshes...) and the buffer as a data URI.
static bool gb_write_gltf(const GtBuild* b, const char* path, const char* body) {
    char* b64 = gltf_base64_encode(b->bin, b->len);
    size_t n = strlen(b64) + strlen(body) + strlen(b->views) + strlen(b->accs) + 512;
    char* text = malloc(n);
    snprintf(text, n,
             "{\"asset\":{\"version\":\"2.0\"},%s,\"bufferViews\":[%s],\"accessors\":[%s],"
             "\"buffers\":[{\"byteLength\":%d,\"uri\":\"data:application/octet-stream;base64,%s\"}]}",
             body, b->views, b->accs, (int)b->len, b64);
    bool ok = gltf_write_file(path, text, strlen(text), NULL, 0);
    free(text);
    free(b64);
    return ok;
}

static void test_gltf_synthetic_geometry(void) {
    GtBuild b;
    memset(&b, 0, sizeof b);
    // A strip quad with one vertex replaced by a sparse accessor; quantized UVs and normals (KHR_mesh_quantization)
    float pos[4][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 0, -1 }, { 9, 9, 9 } };
    uint16_t uv[4][2] = { { 0, 0 }, { 65535, 0 }, { 0, 65535 }, { 65535, 65535 } };
    int8_t nrm[4][4] = { { 0, 127, 0, 0 }, { 0, 127, 0, 0 }, { 0, 127, 0, 0 }, { 0, 127, 0, 0 } };
    uint8_t sp_idx[4] = { 3, 0, 0, 0 };
    float sp_val[3] = { 1, 0, -1 };
    int vp = gb_view(&b, pos, sizeof pos, 0), vu = gb_view(&b, uv, sizeof uv, 0), vn = gb_view(&b, nrm, sizeof nrm, 4);
    int vsi = gb_view(&b, sp_idx, 1, 0), vsv = gb_view(&b, sp_val, sizeof sp_val, 0);
    char sparse[256];
    snprintf(sparse, sizeof sparse,
             ",\"min\":[0,0,-1],\"max\":[9,9,9],\"sparse\":{\"count\":1,\"indices\":{\"bufferView\":%d,\"componentType\":5121},"
             "\"values\":{\"bufferView\":%d}}", vsi, vsv);
    int ap = gb_acc(&b, vp, GLTF_FLOAT, 4, "VEC3", false, sparse);
    int au = gb_acc(&b, vu, GLTF_UNSIGNED_SHORT, 4, "VEC2", true, NULL);
    int an = gb_acc(&b, vn, GLTF_BYTE, 4, "VEC3", true, NULL);
    // A fan of 5 vertices without indices
    float fan[5][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, -1 }, { 0, 0, -1 }, { -1, 0, -1 } };
    int af = gb_acc(&b, gb_view(&b, fan, sizeof fan, 0), GLTF_FLOAT, 5, "VEC3", false, ",\"min\":[-1,0,-1],\"max\":[1,0,0]");
    // Animation: CUBICSPLINE translation of node 1, STEP rotation of node 2
    float times[2] = { 0, 1 }, times_step[2] = { 0, 0.5f };
    float cubic[6][3] = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 3, 0 }, { 0, 0, 0 }, { 0, 1, 0 }, { 0, 0, 0 } };
    float rot[2][4] = { { 0, 0, 0, 1 }, { 0, 0.70710678f, 0, 0.70710678f } };
    int at = gb_acc(&b, gb_view(&b, times, sizeof times, 0), GLTF_FLOAT, 2, "SCALAR", false, ",\"min\":[0],\"max\":[1]");
    int ats = gb_acc(&b, gb_view(&b, times_step, sizeof times_step, 0), GLTF_FLOAT, 2, "SCALAR", false, ",\"min\":[0],\"max\":[0.5]");
    int ac = gb_acc(&b, gb_view(&b, cubic, sizeof cubic, 0), GLTF_FLOAT, 6, "VEC3", false, NULL);
    int ar = gb_acc(&b, gb_view(&b, rot, sizeof rot, 0), GLTF_FLOAT, 2, "VEC4", false, NULL);
    char body[4096];
    snprintf(body, sizeof body,
             "\"scene\":0,\"scenes\":[{\"nodes\":[0,1,2]}],"
             "\"nodes\":[{\"name\":\"Quad\",\"mesh\":0,\"matrix\":[1,0,0,0, 0,1,0,0, 0,0,1,0, 1,2,3,1]},"
             "{\"name\":\"Bounce\",\"mesh\":1},{\"name\":\"Turn\"}],"
             "\"meshes\":[{\"name\":\"QuadMesh\",\"primitives\":[{\"attributes\":{\"POSITION\":%d,\"TEXCOORD_0\":%d,\"NORMAL\":%d},\"mode\":5}]},"
             "{\"name\":\"Fan\",\"primitives\":[{\"attributes\":{\"POSITION\":%d},\"mode\":6}]}],"
             "\"animations\":[{\"name\":\"Move\",\"channels\":[{\"sampler\":0,\"target\":{\"node\":1,\"path\":\"translation\"}},"
             "{\"sampler\":1,\"target\":{\"node\":2,\"path\":\"rotation\"}}],"
             "\"samplers\":[{\"input\":%d,\"output\":%d,\"interpolation\":\"CUBICSPLINE\"},{\"input\":%d,\"output\":%d,\"interpolation\":\"STEP\"}]}]",
             ap, au, an, af, at, ac, ats, ar);
    const char* path = "tlender_test_gltf_synth_geo.gltf";
    CHECK(gb_write_gltf(&b, path, body), "glTF sintético: gravado");
    static Scene s;
    IoReport rep;
    char err[256] = "";
    bool ok = gt_import(&s, path, NULL, &rep, err, sizeof err);
    CHECK(ok, "glTF sintético: importado (%s)", err);
    if (ok) {
        Object* q = gt_object(&s, "Quad");
        const Mesh* m = q && q->mesh >= 0 ? &s.meshes[q->mesh] : NULL;
        CHECK(m && m->vert_count == 4 && m->face_count == 2, "strip: 4 vértices, 2 triângulos");
        if (m) {
            CHECK(fabsf(m->co[3].x - 1) < 1e-6f && fabsf(m->co[3].y - 1) < 1e-6f && fabsf(m->co[3].z) < 1e-6f,
                  "accessor esparso substitui o vértice 3 (%g %g %g)", m->co[3].x, m->co[3].y, m->co[3].z);
            CHECK(fabsf(m->uv[m->face_start[0] + 1][0] - 1.0f) < 1e-6f, "UV normalizado (unsigned short)");
            // strip winding: the second triangle is (1, 3, 2)
            CHECK(m->loops[3] == 1 && m->loops[4] == 3 && m->loops[5] == 2, "strip: ordem do segundo triângulo");
        }
        CHECK(q && fabsf(object_matrix(q).m[12] - 1) < 1e-6f && fabsf(object_matrix(q).m[13] + 3) < 1e-6f && fabsf(object_matrix(q).m[14] - 2) < 1e-6f,
              "matriz do nó (Y para cima vira Z)");
        Object* f = gt_object(&s, "Bounce");
        const Mesh* fm = f && f->mesh >= 0 ? &s.meshes[f->mesh] : NULL;
        CHECK(fm && fm->vert_count == 5 && fm->face_count == 3 && fm->loops[0] == 0 && fm->loops[1] == 1 && fm->loops[2] == 2,
              "fan: 3 triângulos em volta do vértice 0");
        // Cubic Hermite at t = 0.5 s (frame 12): 0.875 m up
        gt_eval(&s, 12.0f);
        f = gt_object(&s, "Bounce");
        CHECK(f && fabsf(f->loc.z - 0.875f) < 1e-4f, "CUBICSPLINE com as tangentes: %g (esperado 0.875)", f ? f->loc.z : -1);
        gt_eval(&s, 18.0f); // t = 0.75: 1.5*0.421875 - ... (h00 p0 + h10 m0 + h01 p1)
        float u = 0.75f, want = (u * u * u - 2 * u * u + u) * 3.0f + (-2 * u * u * u + 3 * u * u);
        f = gt_object(&s, "Bounce");
        CHECK(f && fabsf(f->loc.z - want) < 1e-4f, "CUBICSPLINE em t = 0.75: %g (esperado %g)", f ? f->loc.z : -1, want);
        gt_eval(&s, 6.0f);
        Object* t = gt_object(&s, "Turn");
        CHECK(t && fabsf(t->rot.z) < 1e-4f, "STEP: antes da 2ª key fica parado");
        gt_eval(&s, 13.0f);
        t = gt_object(&s, "Turn");
        CHECK(t && fabsf(fabsf(t->rot.z) - TL_PI / 2) < 1e-3f, "STEP: depois gira 90° (Y do glTF = Z) %g", t ? t->rot.z : 0);
    }
    scene_clear(&s);
    // Merge Vertices: two triangles with their own copies of the shared corners
    memset(&b, 0, sizeof b);
    float two[6][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, -1 }, { 0, 0, 0 }, { 1, 0, -1 }, { 0, 0, -1 } };
    int a2 = gb_acc(&b, gb_view(&b, two, sizeof two, 0), GLTF_FLOAT, 6, "VEC3", false, ",\"min\":[0,0,-1],\"max\":[1,0,0]");
    snprintf(body, sizeof body,
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":%d}}]}]", a2);
    CHECK(gb_write_gltf(&b, path, body), "glTF sintético 2: gravado");
    IoImportOptions o;
    io_format_defaults(&g_io_gltf, &o, NULL);
    ok = gt_import(&s, path, &o, &rep, err, sizeof err);
    CHECK(ok && s.object_count == 1 && s.meshes[s.objects[0].mesh].vert_count == 6, "sem juntar: 6 vértices");
    CHECK(ok && strcmp(s.objects[0].name, "Mesh_0") == 0, "nome da malha sem nome: %s", ok ? s.objects[0].name : "");
    scene_clear(&s);
    o.merge_vertices = true;
    ok = gt_import(&s, path, &o, &rep, err, sizeof err);
    CHECK(ok && s.meshes[s.objects[0].mesh].vert_count == 4 && s.meshes[s.objects[0].mesh].face_count == 2,
          "Juntar vértices: 4 vértices");
    scene_clear(&s);
    tl_remove_file(path);
}

static void test_gltf_synthetic_materials(void) {
    // A 2x2 PNG as a data URI (image 0) and in a buffer view (image 1)
    uint8_t px[16] = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 128, 255, 255, 255, 0 };
    const char* png = "tlender_test_gltf_px.png";
    png_write_rgba(png, px, 2, 2);
    size_t plen = 0;
    FILE* f = tl_fopen(png, "rb");
    uint8_t pbytes[4096];
    if (f) {
        plen = fread(pbytes, 1, sizeof pbytes, f);
        fclose(f);
    }
    tl_remove_file(png);
    char* b64 = gltf_base64_encode(pbytes, plen);
    GtBuild b;
    memset(&b, 0, sizeof b);
    float tri[3][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
    float tuv[3][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 } };
    int ap = gb_acc(&b, gb_view(&b, tri, sizeof tri, 0), GLTF_FLOAT, 3, "VEC3", false, ",\"min\":[0,0,0],\"max\":[1,1,0]");
    int au = gb_acc(&b, gb_view(&b, tuv, sizeof tuv, 0), GLTF_FLOAT, 3, "VEC2", false, NULL);
    int vimg = gb_view(&b, pbytes, plen, 0);
    char* body = malloc(plen * 2 + 8192);
    snprintf(body, plen * 2 + 8192,
             "\"scenes\":[{\"nodes\":[0,1,2,3]}],"
             "\"nodes\":[{\"name\":\"A\",\"mesh\":0},{\"name\":\"B\",\"mesh\":1},{\"name\":\"OrthoCam\",\"camera\":0},"
             "{\"name\":\"PerspCam\",\"camera\":1}],"
             "\"cameras\":[{\"type\":\"orthographic\",\"orthographic\":{\"xmag\":2,\"ymag\":1,\"znear\":0.1,\"zfar\":10}},"
             "{\"type\":\"perspective\",\"perspective\":{\"yfov\":0.6,\"znear\":0.1}}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":%d,\"TEXCOORD_0\":%d},\"material\":0}]},"
             "{\"primitives\":[{\"attributes\":{\"POSITION\":%d},\"material\":1}]}],"
             "\"materials\":[{\"name\":\"Masked\",\"alphaMode\":\"MASK\",\"alphaCutoff\":0.3,"
             "\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.5,0.25,1,0.8],\"baseColorTexture\":{\"index\":0,"
             "\"extensions\":{\"KHR_texture_transform\":{\"offset\":[0.1,0.2],\"scale\":[2,3],\"rotation\":0.5}}},"
             "\"metallicFactor\":0.3,\"roughnessFactor\":0.7,\"metallicRoughnessTexture\":{\"index\":1}}},"
             "{\"name\":\"Glow\",\"emissiveFactor\":[1,1,1],\"extensions\":{\"KHR_materials_emissive_strength\":{\"emissiveStrength\":5},"
             "\"KHR_materials_unlit\":{}}}],"
             "\"textures\":[{\"source\":0,\"sampler\":0},{\"source\":1}],"
             "\"samplers\":[{\"magFilter\":9728,\"wrapS\":33071,\"wrapT\":33071}],"
             "\"images\":[{\"name\":\"pixels\",\"uri\":\"data:image/png;base64,%s\"},{\"name\":\"mr\",\"bufferView\":%d,\"mimeType\":\"image/png\"}]",
             ap, au, ap, b64, vimg);
    const char* path = "tlender_test_gltf_synth_mat.gltf";
    CHECK(gb_write_gltf(&b, path, body), "glTF materiais: gravado");
    free(body);
    free(b64);
    static Scene s;
    IoReport rep;
    char err[256] = "";
    bool ok = gt_import_in(&s, path, NULL, &rep, "synth_mat", err, sizeof err);
    CHECK(ok, "glTF materiais: importado (%s)", err);
    int mi = -1;
    for (int i = 0; ok && i < s.material_count; i++)
        if (strcmp(s.materials[i].name, "Masked") == 0) mi = i;
    CHECK(mi >= 0, "material Masked");
    if (mi >= 0) {
        const NodeTree* t = s.materials[mi].tree;
        char sig[1024] = "";
        int bsdf = nodetree_surface_principled(t);
        int l = nodetree_input_link(t, bsdf, sock_in_gt(NODE_BSDF_PRINCIPLED, "Alpha"));
        if (l >= 0) tl_signature(t, t->links[l].from, 0, sig, sizeof sig);
        CHECK(strstr(sig, "SUBTRACT") && strstr(sig, "LESS_THAN") && strstr(sig, "Value_001=0.300") && strstr(sig, "MULTIPLY"),
              "MASK: 1 - (alfa * fator < 0.3): %s", sig);
        sig[0] = '\0';
        l = nodetree_input_link(t, bsdf, sock_in_gt(NODE_BSDF_PRINCIPLED, "Base Color"));
        if (l >= 0) tl_signature(t, t->links[l].from, 0, sig, sizeof sig);
        CHECK(strstr(sig, "ShaderNodeMix[MULTIPLY]") && strstr(sig, "pixels"), "fator da cor sobre a textura: %s", sig);
        // Sampler and transform on the image node
        const Node* img = NULL;
        const Node* map = NULL;
        for (int i = 0; i < t->node_count; i++) {
            if (t->nodes[i].type == NODE_TEX_IMAGE && strstr(t->nodes[i].image, "pixels")) img = &t->nodes[i];
            if (t->nodes[i].type == NODE_MAPPING) map = &t->nodes[i];
        }
        CHECK(img && img->prop[0] == IMAGE_INTERP_CLOSEST && img->prop[1] == IMAGE_EXT_EXTEND, "sampler NEAREST + CLAMP");
        float wx = 0.1f + 3.0f * sinf(0.5f), wy = 1.0f - 0.2f - 3.0f * cosf(0.5f);
        CHECK(map && fabsf(map->in[1][0] - wx) < 1e-5f && fabsf(map->in[1][1] - wy) < 1e-5f && fabsf(map->in[2][2] - 0.5f) < 1e-6f &&
                  fabsf(map->in[3][0] - 2) < 1e-6f && fabsf(map->in[3][1] - 3) < 1e-6f,
              "KHR_texture_transform no Mapping (como o Blender)");
        int w = 0, h = 0;
        uint8_t* back = img ? png_read_rgba(img->image, &w, &h, NULL, 0) : NULL;
        CHECK(back && w == 2 && h == 2 && memcmp(back, px, 16) == 0, "imagem em data URI extraída igual");
        free(back);
        // Out again: MASK, the cutoff, the factor and the transform survive
        const char* out = "tlender_test_gltf_synth_mat_out.gltf";
        IoExportOptions eo;
        io_format_defaults(&g_io_gltf, NULL, &eo);
        eo.variant = 2;
        IoReport erep;
        ok = gltf_export_file(&s, out, &eo, &erep, err, sizeof err);
        GltfDoc d;
        if (ok && gltf_doc_load(&d, out, err, sizeof err)) {
            const JsonValue* m = gj_find(d.materials, "name", "Masked");
            const JsonValue* pbr = json_get(m, "pbrMetallicRoughness");
            float bc[4] = { 0 };
            json_get_floats(pbr, "baseColorFactor", bc, 4);
            CHECK(strcmp(json_get_str(m, "alphaMode", ""), "MASK") == 0 && fabsf((float)json_get_num(m, "alphaCutoff", 0) - 0.3f) < 1e-6f,
                  "exportado: MASK 0.3");
            CHECK(fabsf(bc[0] - 0.5f) + fabsf(bc[1] - 0.25f) + fabsf(bc[2] - 1) + fabsf(bc[3] - 0.8f) < 1e-5f, "exportado: fator da cor");
            CHECK(fabsf((float)json_get_num(pbr, "metallicFactor", 0) - 0.3f) < 1e-6f &&
                      fabsf((float)json_get_num(pbr, "roughnessFactor", 0) - 0.7f) < 1e-6f,
                  "exportado: fatores metálico/rugosidade");
            const JsonValue* tt = json_get(json_get(json_get(pbr, "baseColorTexture"), "extensions"), "KHR_texture_transform");
            float off[2] = { 0 }, sc[2] = { 0 };
            json_get_floats(tt, "offset", off, 2);
            json_get_floats(tt, "scale", sc, 2);
            CHECK(fabsf(off[0] - 0.1f) < 1e-5f && fabsf(off[1] - 0.2f) < 1e-5f && fabsf(sc[0] - 2) < 1e-6f &&
                      fabsf((float)json_get_num(tt, "rotation", 0) - 0.5f) < 1e-6f,
                  "exportado: KHR_texture_transform igual");
            const JsonValue* smp = gltf_item(d.samplers, json_get_int(gltf_item(d.textures, json_get_int(json_get(pbr, "baseColorTexture"), "index", -1)), "sampler", -1));
            CHECK(json_get_int(smp, "magFilter", 0) == GLTF_NEAREST && json_get_int(smp, "wrapS", 0) == GLTF_CLAMP_TO_EDGE,
                  "exportado: sampler");
            const char* uri = json_get_str(gltf_item(d.images, 0), "uri", "");
            CHECK(strncmp(uri, "data:image/png;base64,", 22) == 0, "embutido: imagem em data URI");
            const JsonValue* g = gj_find(d.materials, "name", "Glow");
            CHECK(fabsf((float)json_get_num(json_get(json_get(g, "extensions"), "KHR_materials_emissive_strength"), "emissiveStrength", 0) - 5.0f) < 1e-5f,
                  "exportado: força da emissão 5");
            GtCheck gc;
            CHECK(gt_validate(out, &gc), "exportado válido: %s", gc.why);
            gltf_doc_free(&d);
        }
        CHECK(ok, "materiais exportados (%s)", err);
        tl_remove_file(out);
        // Separate files with absolute image paths ("file:///" URIs) and with copies next to the file
        for (int mode = 0; mode < 2; mode++) {
            const char* sep = "tlender_test_gltf_synth_sep.gltf";
            eo.variant = 1;
            eo.path_mode = mode == 0 ? IO_PATH_ABSOLUTE : IO_PATH_COPY;
            ok = gltf_export_file(&s, sep, &eo, &erep, err, sizeof err);
            static Scene s2;
            IoReport r2;
            bool ok2 = ok && gt_import_in(&s2, sep, NULL, &r2, "synth_sep", err, sizeof err);
            CHECK(ok2 && !strstr(r2.warnings, "não encontradas") && r2.images >= 1, "caminhos %s: imagens encontradas de volta (%s)",
                  mode == 0 ? "absolutos" : "copiados", r2.warnings);
            scene_clear(&s2);
            tl_remove_file(sep);
            tl_remove_file("tlender_test_gltf_synth_sep.bin");
            if (mode == 1) tl_remove_file("pixels.png"), tl_remove_file("mr.png"); // the copies
        }
    }
    Object* oc = gt_object(&s, "OrthoCam");
    CHECK(oc && oc->cam.type == CAM_ORTHO && fabsf(oc->cam.ortho_scale - 4.0f) < 1e-5f && fabsf(oc->cam.clip_start - 0.1f) < 1e-6f &&
              fabsf(oc->cam.clip_end - 10.0f) < 1e-5f,
          "câmera ortográfica: escala 2 x xmag e o recorte (%s)", oc ? "" : "sem objeto");
    Object* pc = gt_object(&s, "PerspCam");
    float aspect = 1920.0f / 1080.0f;
    CHECK(pc && fabsf(2.0f * atanf(18.0f / pc->cam_lens_mm / aspect) - 0.6f) < 1e-4f, "yfov 0.6 vertical");
    CHECK(strstr(rep.warnings, "KHR_materials_unlit") != NULL, "unlit relatado");
    scene_clear(&s);
    tl_remove_file(path);
}

static void test_gltf_synthetic_misc(void) {
    GtBuild b;
    memset(&b, 0, sizeof b);
    float tri[3][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
    float dpos[3][3] = { { 0, 0, 0.5f }, { 0, 0, 0.5f }, { 0, 0, 0.5f } };
    uint8_t lines[2] = { 0, 1 };
    int ap = gb_acc(&b, gb_view(&b, tri, sizeof tri, 0), GLTF_FLOAT, 3, "VEC3", false, ",\"min\":[0,0,0],\"max\":[1,1,0]");
    int am = gb_acc(&b, gb_view(&b, dpos, sizeof dpos, 0), GLTF_FLOAT, 3, "VEC3", false, ",\"min\":[0,0,0.5],\"max\":[0,0,0.5]");
    int al = gb_acc(&b, gb_view(&b, lines, sizeof lines, 0), GLTF_UNSIGNED_BYTE, 2, "SCALAR", false, NULL);
    // Two scenes (the second is the default), morph targets, a line primitive; a skin without inverse bind matrices
    float jw[3][4] = { { 1, 0, 0, 0 }, { 1, 0, 0, 0 }, { 0, 1, 0, 0 } };
    uint8_t jj[3][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 1, 0, 0 } };
    int aw = gb_acc(&b, gb_view(&b, jw, sizeof jw, 0), GLTF_FLOAT, 3, "VEC4", false, NULL);
    int aj = gb_acc(&b, gb_view(&b, jj, sizeof jj, 0), GLTF_UNSIGNED_BYTE, 3, "VEC4", false, NULL);
    char body[4096];
    snprintf(body, sizeof body,
             "\"scene\":1,\"scenes\":[{\"nodes\":[0]},{\"nodes\":[1,2,4]}],"
             "\"nodes\":[{\"name\":\"Other\"},{\"name\":\"Morph\",\"mesh\":0},{\"name\":\"Body\",\"mesh\":1,\"skin\":0},"
             "{\"name\":\"J1\",\"translation\":[0,1,0]},{\"name\":\"J0\",\"children\":[3]}],"
             "\"skins\":[{\"joints\":[4,3]}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":%d},\"targets\":[{\"POSITION\":%d}]},"
             "{\"attributes\":{\"POSITION\":%d},\"indices\":%d,\"mode\":1}],\"weights\":[0.5]},"
             "{\"primitives\":[{\"attributes\":{\"POSITION\":%d,\"JOINTS_0\":%d,\"WEIGHTS_0\":%d}}]}]",
             ap, am, ap, al, ap, aj, aw);
    const char* path = "tlender_test_gltf_synth_misc.gltf";
    CHECK(gb_write_gltf(&b, path, body), "glTF variado: gravado");
    static Scene s;
    IoReport rep;
    char err[256] = "";
    bool ok = gt_import(&s, path, NULL, &rep, err, sizeof err);
    CHECK(ok, "glTF variado: importado (%s)", err);
    CHECK(ok && !gt_object(&s, "Other") && strstr(rep.warnings, "outras cenas"), "nós de outra cena ficam de fora (relatado)");
    Object* morph_o = ok ? gt_object(&s, "Morph") : NULL;
    const ShapeKeys* msk = morph_o && morph_o->mesh >= 0 ? s.meshes[morph_o->mesh].sk : NULL;
    CHECK(msk && msk->count == 2 && strcmp(msk->keys[1].name, "target_0") == 0 && fabsf(msk->keys[1].value - 0.5f) < 1e-6f,
          "morph target vira a shape key target_0 com o peso 0,5");
    CHECK(ok && strstr(rep.warnings, "primitivas ignoradas"), "linhas relatadas");
    Object* body_o = ok ? gt_object(&s, "Body") : NULL;
    CHECK(body_o && body_o->deform_modifier && body_o->deform_armature >= 0, "skin sem inverseBindMatrices: modificador");
    const Armature* a = body_o && body_o->deform_armature >= 0 ? object_armature_c(&s, &s.objects[body_o->deform_armature]) : NULL;
    CHECK(a && a->bone_count == 2 && armature_find_bone(a, "J0") >= 0 && armature_find_bone(a, "J1") >= 0, "ossos J0 e J1");
    if (a) {
        const Bone* j1 = &a->bones[armature_find_bone(a, "J1")];
        CHECK(fabsf(j1->head.z - 1.0f) < 1e-6f, "J1 1 m acima de J0 (Y do glTF): %g", j1->head.z);
    }
    scene_clear(&s);
    // Required extensions Tlender can't read
    snprintf(body, sizeof body, "\"extensionsRequired\":[\"KHR_draco_mesh_compression\"],\"extensionsUsed\":[\"KHR_draco_mesh_compression\"],"
                                "\"scenes\":[{\"nodes\":[]}]");
    gb_write_gltf(&b, path, body);
    scene_init_empty(&s);
    int before = s.object_count;
    ok = gltf_import_file_ex(&s, path, NULL, &rep, gt_tmp_dir(), err, sizeof err);
    CHECK(!ok && strstr(err, "KHR_draco_mesh_compression") && s.object_count == before, "extensão exigida recusada: %s", err);
    scene_clear(&s);
    tl_remove_file(path);
    // Damaged files: the reference GLB truncated and with bytes changed; refused or imported, never a crash, and a
    // refused file leaves the scene as it was
    char ref[512];
    snprintf(ref, sizeof ref, "%s/tests/data/gltf/v501/scene.glb", TLENDER_SOURCE_DIR);
    FILE* f = tl_fopen(ref, "rb");
    uint8_t* data = NULL;
    long n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        data = malloc((size_t)n);
        if (data && fread(data, 1, (size_t)n, f) != (size_t)n) n = 0;
        fclose(f);
    }
    int tried = 0, refused = 0, unchanged = 0;
    const char* bad = "tlender_test_gltf_bad.glb";
    uint32_t seed = 777;
    for (int k = 0; data && k < 60; k++) {
        size_t len = (size_t)n;
        uint8_t* cp = malloc(len);
        memcpy(cp, data, len);
        if (k < 20) len = (size_t)(n * (k + 1) / 21);
        else
            for (int j = 0; j < 1 + k / 10; j++) {
                seed = seed * 1664525u + 1013904223u;
                cp[seed % (uint32_t)len] = (uint8_t)(seed >> 24);
            }
        gltf_write_file(bad, cp, len, NULL, 0);
        free(cp);
        scene_init_empty(&s);
        scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
        char e2[256] = "";
        ok = gltf_import_file_ex(&s, bad, NULL, &rep, gt_tmp_dir(), e2, sizeof e2);
        tried++;
        if (!ok) {
            refused++;
            unchanged += s.object_count == 1 && e2[0];
        }
        scene_clear(&s);
    }
    CHECK(tried == 60 && refused == unchanged, "arquivos danificados: %d tentados, %d recusados (cena intacta em %d)", tried, refused, unchanged);
    free(data);
    tl_remove_file(bad);
}

// --- Files for Blender ------------------------------------------------------------------------------
// tlender_tests gltf-export <folder>: every test scene exported (GLB; the scene with textures also as .gltf + .bin and
// embedded) with a JSON of what it must look like: frames, world matrices, bone matrices in world space, deformed
// vertices, cameras and lights. tools/gltf_verify_all.ps1 opens each file with Blender's importer and compares.

static void gx_mat(FILE* fp, mat4 m) {
    fputc('[', fp);
    for (int r = 0; r < 4; r++) {
        fprintf(fp, "%s[", r ? "," : "");
        for (int c = 0; c < 4; c++) fprintf(fp, "%s%.7g", c ? "," : "", m.m[c * 4 + r]);
        fputc(']', fp);
    }
    fputc(']', fp);
}

static void gx_str(FILE* fp, const char* s) {
    fputc('"', fp);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fputc('\\', fp);
        fputc(*s, fp);
    }
    fputc('"', fp);
}

static bool gltf_write_expected(Scene* s, const char* json_path) {
    FILE* fp = tl_fopen(json_path, "wb");
    if (!fp) return false;
    float frames[4];
    int nf = gt_frames(s, frames);
    for (int i = 1; i < nf; i++)
        for (int k = i; k > 0 && frames[k] < frames[k - 1]; k--) {
            float t = frames[k];
            frames[k] = frames[k - 1];
            frames[k - 1] = t;
        }
    const RenderSettings* r = &s->render;
    fprintf(fp, "{\"fps\":%g,\"res\":[%d,%d],\"objects\":[", s->fps, r->res_x, r->res_y);
    bool first = true;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!gt_compared_object(s, o)) continue;
        fprintf(fp, "%s{\"name\":", first ? "" : ",");
        first = false;
        gx_str(fp, o->name);
        static const char* const types[] = { "MESH", "CAMERA", "LIGHT", "ARMATURE", "EMPTY" };
        fprintf(fp, ",\"type\":\"%s\"", types[o->type]);
        if (o->type == OBJ_CAMERA) {
            float aspect = r->res_y > 0 ? (float)r->res_x / (float)r->res_y : 1.0f;
            double half = 18.0 / o->cam_lens_mm;
            fprintf(fp, ",\"angle_y\":%.7g", aspect >= 1.0f ? 2.0 * atan(half / aspect) : 2.0 * atan(half));
        }
        if (o->type == OBJ_LIGHT) {
            static const char* const lt[] = { "POINT", "SUN", "SPOT", "AREA" };
            fprintf(fp, ",\"light\":{\"type\":\"%s\",\"energy\":%.7g,\"color\":[%g,%g,%g],\"spot_size\":%.7g,\"spot_blend\":%.7g}",
                    lt[o->light_type], o->light_power_w, o->light_color[0], o->light_color[1], o->light_color[2],
                    o->light_spot_size, o->light_spot_blend);
        }
        fprintf(fp, ",\"bbone_deformed\":%s}", o->type == OBJ_MESH && gt_bbone_deformed(s, o) ? "true" : "false");
    }
    fprintf(fp, "],\"frames\":[");
    float played = (float)s->frame_start - 1.0f;
    for (int fi = 0; fi < nf; fi++) {
        for (float f = played + 1.0f; f < frames[fi]; f += 1.0f) gt_eval(s, f);
        played = frames[fi];
        gt_eval(s, frames[fi]);
        fprintf(fp, "%s{\"frame\":%g,\"world\":{", fi ? "," : "", frames[fi]);
        bool fo = true;
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (!gt_compared_object(s, o)) continue;
            fprintf(fp, "%s", fo ? "" : ",");
            fo = false;
            gx_str(fp, o->name);
            fputc(':', fp);
            gx_mat(fp, object_matrix(o));
        }
        fprintf(fp, "},\"bones\":{");
        bool fb = true;
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            const Armature* a = o->type == OBJ_ARMATURE ? object_armature_c(s, o) : NULL;
            if (!a) continue;
            fprintf(fp, "%s", fb ? "" : ",");
            fb = false;
            gx_str(fp, o->name);
            fputs(":{", fp);
            for (int b = 0; b < a->bone_count; b++) {
                fprintf(fp, "%s", b ? "," : "");
                gx_str(fp, a->bones[b].name);
                fprintf(fp, ":{\"sheared\":%s,\"m\":", gt_sheared(a, b) ? "true" : "false");
                gx_mat(fp, mat4_mul(object_matrix(o), a->bones[b].pose));
                fputc('}', fp);
            }
            fputc('}', fp);
        }
        fprintf(fp, "},\"deformed\":{");
        bool fd = true;
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (o->type != OBJ_MESH || gt_bbone_deformed(s, o)) continue;
            GtPoints p = { 0 };
            gt_mesh_points(s, o->name, &p);
            fprintf(fp, "%s", fd ? "" : ",");
            fd = false;
            gx_str(fp, o->name);
            fputs(":[", fp);
            for (int k = 0; k < p.n; k++) fprintf(fp, "%s[%.6g,%.6g,%.6g]", k ? "," : "", p.p[k].x, p.p[k].y, p.p[k].z);
            fputc(']', fp);
            free(p.p);
        }
        fprintf(fp, "}}");
    }
    fprintf(fp, "]}\n");
    gt_eval(s, (float)s->frame_current);
    return fclose(fp) == 0;
}

static int gltf_export_files(const char* dir) {
    gltf_make_dir(dir);
    int n = 0;
    for (int i = 0; i <= BE_SCENES; i++) {
        static Scene s;
        const char* tag = i < BE_SCENES ? g_be_scenes[i].tag : "ref";
        bool ok;
        if (i < BE_SCENES) ok = be_make_scene(&s, &g_be_scenes[i]);
        else {
            char path[512], err[256];
            IoReport rep;
            snprintf(path, sizeof path, "%s/tests/data/gltf/v501/scene.glb", TLENDER_SOURCE_DIR);
            ok = gt_import_in(&s, path, NULL, &rep, "ref_src", err, sizeof err);
        }
        if (!ok) continue;
        for (int v = 0; v < 3; v++) {
            if (v > 0 && i < BE_SCENES) break; // the variants once: the scene with textures
            char path[1024], json[1024], err[256] = "";
            snprintf(path, sizeof path, "%s/%s%s.%s", dir, tag, v == 0 ? "" : v == 1 ? "_sep" : "_emb", GT_VARIANT_EXT[v]);
            snprintf(json, sizeof json, "%s/%s%s.json", dir, tag, v == 0 ? "" : v == 1 ? "_sep" : "_emb");
            IoExportOptions eo;
            io_format_defaults(&g_io_gltf, NULL, &eo);
            eo.cameras = eo.lights = true;
            eo.variant = v;
            IoReport rep;
            if (!gltf_export_file(&s, path, &eo, &rep, err, sizeof err) || !gltf_write_expected(&s, json)) {
                printf("%s: %s\n", path, err);
                continue;
            }
            printf("%s (%d objetos, %d actions)\n", path, rep.objects, rep.actions);
            n++;
        }
        scene_clear(&s);
    }
    printf("%d arquivos\n", n);
    return n > 0 ? 0 : 1;
}

// --- Bench -----------------------------------------------------------------------------------
// tlender_tests gltf-bench [file]: export and import of the rig bench scene (the 300-bone rig of bench-rig with its
// animation and drivers, the 205 k-vertex tube skinned to it) plus a 960 k-triangle grid; or the import of a file.
// tools/gltf_bench.py times Blender on the same file.

static int gltf_bench(int argc, char** argv) {
    const char* file = argc > 2 ? argv[2] : NULL;
    static Scene s;
    char err[256] = "";
    char path[512];
    if (!file) {
        scene_init_empty(&s);
        int mo;
        rp_heavy_scene(&s, 128, 1600, 4, &mo);
        int gi = scene_alloc_mesh(&s);
        Mesh* g = &s.meshes[gi];
        int nx = 600, ny = 800;
        for (int y = 0; y <= ny; y++)
            for (int x = 0; x <= nx; x++) mesh_add_vert(g, v3(x * 0.01f - 3.0f, y * 0.01f - 4.0f, 0.05f * sinf(x * 0.1f) * cosf(y * 0.07f)));
        for (int y = 0; y < ny; y++)
            for (int x = 0; x < nx; x++) {
                uint32_t a = (uint32_t)(y * (nx + 1) + x), q[4] = { a, a + 1, a + (uint32_t)nx + 2, a + (uint32_t)nx + 1 };
                float uv[4][2] = { { (float)x / nx, (float)y / ny }, { (float)(x + 1) / nx, (float)y / ny },
                                   { (float)(x + 1) / nx, (float)(y + 1) / ny }, { (float)x / nx, (float)(y + 1) / ny } };
                mesh_add_face_uv(g, q, (const float(*)[2])uv, 4);
            }
        mesh_rebuild(g);
        g->refcount = 1;
        Object* o = scene_new_object(&s, OBJ_MESH, "Grade", v3(8, 0, 0));
        o->mesh = gi;
        mesh_set_smooth(&s.meshes[gi], true);
        scene_update_world(&s);
        snprintf(path, sizeof path, "gltf_bench.glb");
        IoExportOptions eo;
        io_format_defaults(&g_io_gltf, NULL, &eo);
        for (int run = 0; run < 3; run++) {
            IoReport rep;
            double t0 = tl_time_seconds();
            bool ok = gltf_export_file(&s, path, &eo, &rep, err, sizeof err);
            double t1 = tl_time_seconds();
            FILE* f = tl_fopen(path, "rb");
            long n = 0;
            if (f) {
                fseek(f, 0, SEEK_END);
                n = ftell(f);
                fclose(f);
            }
            printf("exportar: %.0f ms (%s), %.1f MB, %d vértices, %d triângulos, %d ossos, %d quadros\n", (t1 - t0) * 1000.0,
                   ok ? "ok" : err, n / 1048576.0, rep.vertices, rep.faces, rep.bones, rep.frames);
        }
        scene_clear(&s);
        file = path;
    }
    for (int run = 0; run < 3; run++) {
        IoReport rep;
        double t0 = tl_time_seconds();
        bool ok = gt_import_in(&s, file, NULL, &rep, "bench", err, sizeof err);
        double t1 = tl_time_seconds();
        printf("importar: %.0f ms (%s), %d objetos, %d vértices, %d faces, %d ossos, %d actions\n", (t1 - t0) * 1000.0,
               ok ? "ok" : err, rep.objects, rep.vertices, rep.faces, rep.bones, rep.actions);
        scene_clear(&s);
    }
    return 0;
}

static void test_io_gltf_all(void) {
    printf("== glTF ==\n");
    g_gltf_verbose = getenv("TLENDER_GLTF_VERBOSE") != NULL;
    test_gltf_json();
    test_gltf_jpeg();
    static const char* const versions[] = { "v400", "v402", "v405", "v500", "v501" };
    for (size_t i = 0; i < sizeof versions / sizeof versions[0]; i++) test_gltf_reference(versions[i]);
    test_gltf_variants();
    test_gltf_synthetic_geometry();
    test_gltf_synthetic_materials();
    test_gltf_synthetic_misc();
    test_gltf_export();
}

static int test_io_gltf_main(int argc, char** argv) {
    if (argc > 2 && strcmp(argv[1], "gltf-export") == 0) return gltf_export_files(argv[2]);
    if (argc > 1 && strcmp(argv[1], "gltf-bench") == 0) return gltf_bench(argc, argv);
    test_io_gltf_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
