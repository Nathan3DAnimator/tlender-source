// .blend importer tests (tlender_tests blend-import). The files of every Blender version in tests/data/blend/vNNN
// (written by tools/gen_blend_import_tests.py with that Blender) are imported and compared with the JSON that Blender
// dumped: objects, hierarchy, meshes, materials and their node trees, cameras, lights, render settings, armatures,
// constraints, custom properties, drivers, actions, and the evaluated world matrices, bone poses and skinned vertices
// at a few frames. Also: appending (names, references), the options, errors, the older 5.3 files.
#include <ctype.h>

#include "blend_import.h"
#include "blend_read.h"

// ---------------------------------------------------------------------------
// A small JSON reader (the reference files)
// ---------------------------------------------------------------------------

typedef enum { JNULL, JBOOL, JNUM, JSTR, JARR, JOBJ } JType;
typedef struct JV {
    JType type;
    double num;
    char* str;
    struct JV** items; // array items / object values
    char** keys;       // object keys
    int count;
} JV;

static const char* j_ws(const char* p) {
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    return p;
}

static JV* j_parse(const char** pp);

static char* j_string(const char** pp) {
    const char* p = *pp + 1;
    size_t cap = 32, n = 0;
    char* s = malloc(cap);
    while (*p && *p != '"') {
        char ch = *p++;
        if (ch == '\\') {
            char e = *p++;
            if (e == 'n') ch = '\n';
            else if (e == 't') ch = '\t';
            else if (e == 'u') { // \uXXXX: ASCII only in these files; others kept as '?'
                unsigned code = (unsigned)strtoul((char[5]){ p[0], p[1], p[2], p[3], 0 }, NULL, 16);
                p += 4;
                if (code < 0x80) ch = (char)code;
                else if (code < 0x800) {
                    if (n + 3 >= cap) s = realloc(s, cap *= 2);
                    s[n++] = (char)(0xC0 | (code >> 6));
                    ch = (char)(0x80 | (code & 0x3F));
                } else {
                    if (n + 4 >= cap) s = realloc(s, cap *= 2);
                    s[n++] = (char)(0xE0 | (code >> 12));
                    s[n++] = (char)(0x80 | ((code >> 6) & 0x3F));
                    ch = (char)(0x80 | (code & 0x3F));
                }
            } else ch = e;
        }
        if (n + 2 >= cap) s = realloc(s, cap *= 2);
        s[n++] = ch;
    }
    s[n] = '\0';
    *pp = *p ? p + 1 : p;
    return s;
}

static JV* j_parse(const char** pp) {
    const char* p = j_ws(*pp);
    JV* v = calloc(1, sizeof *v);
    if (*p == '{' || *p == '[') {
        bool obj = *p == '{';
        v->type = obj ? JOBJ : JARR;
        p = j_ws(p + 1);
        int cap = 0;
        while (*p && *p != (obj ? '}' : ']')) {
            if (v->count >= cap) {
                cap = cap ? cap * 2 : 8;
                v->items = realloc(v->items, sizeof *v->items * (size_t)cap);
                if (obj) v->keys = realloc(v->keys, sizeof *v->keys * (size_t)cap);
            }
            if (obj) {
                v->keys[v->count] = j_string(&p);
                p = j_ws(p);
                if (*p == ':') p++;
            }
            v->items[v->count++] = j_parse(&p);
            p = j_ws(p);
            if (*p == ',') p = j_ws(p + 1);
        }
        if (*p) p++;
    } else if (*p == '"') {
        v->type = JSTR;
        v->str = j_string(&p);
    } else if (strncmp(p, "true", 4) == 0 || strncmp(p, "false", 5) == 0) {
        v->type = JBOOL;
        v->num = *p == 't';
        p += *p == 't' ? 4 : 5;
    } else if (strncmp(p, "null", 4) == 0) {
        v->type = JNULL;
        p += 4;
    } else {
        char* end = NULL;
        v->type = JNUM;
        v->num = strtod(p, &end);
        p = end && end > p ? end : p + 1;
    }
    *pp = p;
    return v;
}

static void j_free(JV* v) {
    if (!v) return;
    for (int i = 0; i < v->count; i++) {
        j_free(v->items[i]);
        if (v->keys) free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v->str);
    free(v);
}

static JV* j_load(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = malloc((size_t)n + 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = '\0';
    const char* p = buf;
    JV* v = j_parse(&p);
    free(buf);
    return v;
}

static JV* jget(const JV* o, const char* key) {
    if (!o || o->type != JOBJ) return NULL;
    for (int i = 0; i < o->count; i++)
        if (strcmp(o->keys[i], key) == 0) return o->items[i];
    return NULL;
}
static JV* jat(const JV* a, int i) { return a && a->type == JARR && i >= 0 && i < a->count ? a->items[i] : NULL; }
static int jlen(const JV* a) { return a && (a->type == JARR || a->type == JOBJ) ? a->count : 0; }
static double jnum(const JV* v, double def) { return v && (v->type == JNUM || v->type == JBOOL) ? v->num : def; }
static const char* jstr(const JV* v) { return v && v->type == JSTR ? v->str : ""; }
static bool jbool(const JV* v) { return v && v->num != 0.0; }
static float jf(const JV* o, const char* key, double def) { return (float)jnum(jget(o, key), def); }
static float jfi(const JV* o, const char* key, int i) { return (float)jnum(jat(jget(o, key), i), 0.0); }

// Index of a string among options (an RNA enum's identifiers in Blender's order), -1.
static int jenum(const char* s, const char* const* options, int n) {
    for (int i = 0; i < n; i++)
        if (strcmp(s, options[i]) == 0) return i;
    return -1;
}
#define JENUM(s, arr) jenum(s, arr, (int)(sizeof arr / sizeof arr[0]))

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static int bi_find_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int bi_find_material(const Scene* s, const char* name) {
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

// Largest difference between a matrix (column-major) and a JSON row-major one; only the 3x4 part.
static float bi_mat_diff(mat4 m, const JV* rows) {
    float worst = 0.0f;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) {
            float d = fabsf(m.m[c * 4 + r] - (float)jnum(jat(rows, r * 4 + c), 0.0));
            if (d > worst) worst = d;
        }
    return worst;
}

static bool bi_near3(vec3 a, const JV* v, float tol) {
    return fabsf(a.x - (float)jnum(jat(v, 0), 0)) < tol && fabsf(a.y - (float)jnum(jat(v, 1), 0)) < tol &&
           fabsf(a.z - (float)jnum(jat(v, 2), 0)) < tol;
}

// A BoneColor as Blender's RNA gives it ("THEME05", "CUSTOM" with color_custom, "DEFAULT") against Tlender's set.
static bool bi_bone_color(int set, const float custom[3][3], const JV* j) {
    const char* pal = jstr(jget(j, "color"));
    if (strcmp(pal, "CUSTOM") == 0) { // stored as bytes
        const JV* c = jget(j, "color_custom");
        bool ok = set == TL_BONE_COLOR_CUSTOM;
        for (int k = 0; k < 3 && ok; k++) ok = bi_near3(v3(custom[k][0], custom[k][1], custom[k][2]), jat(c, k), 0.5f / 255.0f + 1e-5f);
        return ok;
    }
    return set == (strncmp(pal, "THEME", 5) == 0 ? atoi(pal + 5) : 0);
}

static void bi_path_join(char* out, size_t cap, const char* dir, const char* name) { snprintf(out, cap, "%s/%s", dir, name); }

// Same file whatever the slashes and case (Windows)
static bool bi_same_path(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        char x = *a == '\\' ? '/' : (char)tolower((unsigned char)*a), y = *b == '\\' ? '/' : (char)tolower((unsigned char)*b);
        if (x != y) return false;
    }
    return *a == *b;
}

static bool bi_import(Scene* s, const char* path, bool append, BlendImport* imp) {
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    opt.append = append;
    opt.select_imported = append;
    // Packed images go to a temporary folder, never next to the file (test data, the user's models)
    static char texdir[600];
    snprintf(texdir, sizeof texdir, "%s/tlender_test_blend_textures", getenv("TEMP") ? getenv("TEMP") : ".");
    opt.textures_dir = texdir;
    char err[256] = "";
    bool ok = blend_import_file(s, path, &opt, imp, err, sizeof err);
    CHECK(ok, "importar %s: %s", path, err);
    return ok;
}

// ---------------------------------------------------------------------------
// scene.blend
// ---------------------------------------------------------------------------

static int bi_expected_type(const char* t) {
    if (strcmp(t, "MESH") == 0) return OBJ_MESH;
    if (strcmp(t, "CAMERA") == 0) return OBJ_CAMERA;
    if (strcmp(t, "LIGHT") == 0) return OBJ_LIGHT;
    if (strcmp(t, "ARMATURE") == 0) return OBJ_ARMATURE;
    if (strcmp(t, "CURVE") == 0) return OBJ_CURVE;
    return OBJ_EMPTY; // empties and the types Tlender doesn't have
}

// Blender version of the file being checked (4.0 and before: sharp edges shade only with Auto Smooth, so the importer
// keeps them only then).
static int g_bi_version;

static void bi_check_mesh(const char* tag, const Scene* s, const Object* o, const JV* jm, const JV* jo) {
    const Mesh* m = &s->meshes[o->mesh];
    CHECK(m->vert_count == (uint32_t)jnum(jget(jm, "verts"), -1) && m->face_count == (uint32_t)jnum(jget(jm, "faces"), -1) &&
              m->loop_count == (uint32_t)jnum(jget(jm, "corners"), -1),
          "%s %s: %u vértices, %u faces, %u cantos", tag, o->name, m->vert_count, m->face_count, m->loop_count);
    CHECK(m->tri_count == (uint32_t)jnum(jget(jm, "tris"), -1), "%s %s: %u triângulos", tag, o->name, m->tri_count);
    CHECK(m->edge_count + m->loose_count == (uint32_t)jnum(jget(jm, "edges"), -1) &&
              m->loose_count == (uint32_t)jnum(jget(jm, "loose_edges"), 0),
          "%s %s: %u arestas, %u soltas", tag, o->name, m->edge_count, m->loose_count);
    CHECK(bi_near3(m->bmin, jget(jm, "bmin"), 1e-4f) && bi_near3(m->bmax, jget(jm, "bmax"), 1e-4f), "%s %s: limites", tag, o->name);
    const JV* fv = jget(jm, "first_verts");
    bool verts_ok = true;
    for (int i = 0; i < jlen(fv) && i < (int)m->vert_count; i++) verts_ok &= bi_near3(m->co[i], jat(fv, i), 1e-5f);
    CHECK(verts_ok, "%s %s: posições dos vértices", tag, o->name);
    const JV* fs = jget(jm, "face_sizes");
    bool sizes_ok = true;
    for (int i = 0; i < jlen(fs) && i < (int)m->face_count; i++) sizes_ok &= m->face_size[i] == (uint32_t)jnum(jat(fs, i), 0);
    CHECK(sizes_ok, "%s %s: n-gons na ordem do Blender", tag, o->name);
    int smooth = (int)jnum(jget(jm, "smooth_faces"), 0);
    CHECK((int)mesh_smooth_face_count(m) == smooth, "%s %s: %u faces suaves (Blender %d de %u)", tag, o->name,
          mesh_smooth_face_count(m), smooth, m->face_count);
    int jsharp = (int)jnum(jget(jm, "sharp_edges"), -1);
    if (jsharp >= 0 && (g_bi_version >= 401 || m->auto_smooth)) CHECK((int)mesh_sharp_count(m) == jsharp, "%s %s: %u arestas vivas (Blender %d)", tag, o->name, mesh_sharp_count(m), jsharp);
    const JV* mi = jget(jm, "material_indices");
    bool mats_ok = jlen(mi) == (int)m->face_count;
    for (int i = 0; mats_ok && i < jlen(mi); i++) {
        int want = (int)jnum(jat(mi, i), 0);
        mats_ok = m->face_mat[i] == (want > TL_MAX_SLOTS - 1 ? TL_MAX_SLOTS - 1 : want);
    }
    CHECK(mats_ok, "%s %s: índice de material por face", tag, o->name);
    CHECK((int)mesh_seam_count(m) == (int)jnum(jget(jm, "seams"), -1), "%s %s: %u seams", tag, o->name, mesh_seam_count(m));
    const JV* uv = jget(jm, "first_uvs");
    bool uv_ok = true;
    for (int i = 0; i < jlen(uv) && i < (int)m->loop_count; i++)
        uv_ok &= fabsf(m->uv[i][0] - (float)jnum(jat(jat(uv, i), 0), 0)) < 1e-5f &&
                 fabsf(m->uv[i][1] - (float)jnum(jat(jat(uv, i), 1), 0)) < 1e-5f;
    CHECK(uv_ok, "%s %s: UVs do mapa de render (%s)", tag, o->name, jstr(jget(jm, "uv_render")));
    const JV* groups = jget(jm, "vertex_groups");
    CHECK(m->vgroup_count == jlen(groups), "%s %s: %d grupos de vértices", tag, o->name, m->vgroup_count);
    for (int g = 0; g < jlen(groups) && g < m->vgroup_count; g++) {
        const JV* jg = jat(groups, g);
        float sum = 0.0f;
        int count = 0;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            float w = m->vgroups[g].w[v];
            sum += w;
            count += w > 0.0f;
        }
        CHECK(strcmp(m->vgroups[g].name, jstr(jget(jg, "name"))) == 0 && count == (int)jnum(jget(jg, "count"), -1) &&
                  fabsf(sum - jf(jg, "sum", -1)) < 1e-3f,
              "%s %s: grupo %s (%d vértices, soma %.4f)", tag, o->name, m->vgroups[g].name, count, sum);
    }
    const JV* mats = jget(jo, "materials");
    int nslots = jlen(mats) > TL_MAX_SLOTS ? TL_MAX_SLOTS : jlen(mats);
    CHECK(o->slot_count == nslots, "%s %s: %d slots", tag, o->name, o->slot_count);
    for (int k = 0; k < nslots && k < o->slot_count; k++) {
        const char* want = jstr(jat(mats, k));
        int mat = o->mat_slots[k];
        CHECK(want[0] ? mat >= 0 && strcmp(s->materials[mat].name, want) == 0 : mat < 0, "%s %s: slot %d = %s", tag, o->name,
              k, want);
    }
}

static const char* const BI_MATH[] = { "ADD", "SUBTRACT", "MULTIPLY", "DIVIDE", "SINE", "COSINE", "TANGENT", "ARCSINE",
                                       "ARCCOSINE", "ARCTANGENT", "POWER", "LOGARITHM", "MINIMUM", "MAXIMUM", "ROUND",
                                       "LESS_THAN", "GREATER_THAN", "MODULO", "ABSOLUTE", "ARCTAN2", "FLOOR", "CEIL",
                                       "FRACT", "SQRT", "INVERSE_SQRT", "SIGN", "EXPONENT", "RADIANS", "DEGREES", "SINH",
                                       "COSH", "TANH", "TRUNC", "SNAP", "WRAP", "COMPARE", "MULTIPLY_ADD", "PINGPONG",
                                       "SMOOTH_MIN", "SMOOTH_MAX", "FLOORED_MODULO" };
static const char* const BI_VMATH[] = { "ADD", "SUBTRACT", "MULTIPLY", "DIVIDE", "CROSS_PRODUCT", "PROJECT", "REFLECT",
                                        "DOT_PRODUCT", "DISTANCE", "LENGTH", "SCALE", "NORMALIZE", "SNAP", "FLOOR", "CEIL",
                                        "MODULO", "FRACTION", "ABSOLUTE", "MINIMUM", "MAXIMUM", "WRAP", "SINE", "COSINE",
                                        "TANGENT", "REFRACT", "FACEFORWARD", "MULTIPLY_ADD" };
static const char* const BI_BLEND[] = { "MIX", "ADD", "MULTIPLY", "SUBTRACT", "SCREEN", "DIVIDE", "DIFFERENCE", "DARKEN",
                                        "LIGHTEN", "OVERLAY", "DODGE", "BURN", "HUE", "SATURATION", "VALUE", "COLOR",
                                        "SOFT_LIGHT", "LINEAR_LIGHT", "EXCLUSION" };
static const char* const BI_MIXTYPE[] = { "FLOAT", "VECTOR", "RGBA" };
static const char* const BI_MAPRANGE[] = { "LINEAR", "STEPPED", "SMOOTHSTEP", "SMOOTHERSTEP" };
static const char* const BI_CLAMP[] = { "MINMAX", "RANGE" };
static const char* const BI_MAPPING[] = { "POINT", "TEXTURE", "VECTOR", "NORMAL" };
static const char* const BI_GRADIENT[] = { "LINEAR", "QUADRATIC", "EASING", "DIAGONAL", "SPHERICAL", "QUADRATIC_SPHERE",
                                           "RADIAL" };
static const char* const BI_WAVE[] = { "BANDS", "RINGS" };
static const char* const BI_WDIR[] = { "X", "Y", "Z", "DIAGONAL" };
static const char* const BI_RDIR[] = { "X", "Y", "Z", "SPHERICAL" };
static const char* const BI_PROFILE[] = { "SIN", "SAW", "TRI" };
static const char* const BI_FEATURE[] = { "F1", "F2" };
static const char* const BI_METRIC[] = { "EUCLIDEAN", "MANHATTAN", "CHEBYCHEV" };
static const char* const BI_IMGINTERP[] = { "Linear", "Closest" };
static const char* const BI_EXTENSION[] = { "REPEAT", "EXTEND", "CLIP", "MIRROR" };
static const char* const BI_RAMP[] = { "LINEAR", "EASE", "CONSTANT", "B_SPLINE", "CARDINAL" };
static const char* const BI_COLORMODE[] = { "RGB", "HSV", "HSL" };

// What the importer should make of a Blender node: its Tlender type, 0 for reroutes/frames/unknown types.
static int bi_node_type(const char* idname) {
    const NodeDef* d = node_def_by_idname(idname);
    if (d) return d->type;
    if (strcmp(idname, "ShaderNodeBsdfGlossy") == 0) return NODE_BSDF_GLOSSY;
    if (strcmp(idname, "ShaderNodeMixRGB") == 0) return NODE_MIX;
    if (strcmp(idname, "ShaderNodeTexMusgrave") == 0) return NODE_TEX_NOISE;
    return 0;
}

static void bi_check_node_props(const char* tag, const char* mat, const Node* n, const JV* jn) {
    const JV* p = jget(jn, "props");
    const char* name = jstr(jget(jn, "name"));
    int want = -999, got = -999, want2 = -999, got2 = -999;
    switch (n->type) {
    case NODE_MATH:
        want = JENUM(jstr(jget(p, "operation")), BI_MATH), got = n->prop[0];
        want2 = jbool(jget(p, "use_clamp")), got2 = n->prop[1];
        break;
    case NODE_VECTOR_MATH: want = JENUM(jstr(jget(p, "operation")), BI_VMATH), got = n->prop[0]; break;
    case NODE_MIX:
        want = JENUM(jstr(jget(p, "blend_type")), BI_BLEND), got = n->prop[1];
        if (jget(p, "data_type")) want2 = JENUM(jstr(jget(p, "data_type")), BI_MIXTYPE), got2 = n->prop[0];
        else want2 = MIX_DATA_COLOR, got2 = n->prop[0];
        if (jget(p, "clamp_result")) CHECK(n->prop[3] == jbool(jget(p, "clamp_result")), "%s %s/%s: limitar resultado", tag, mat, name);
        break;
    case NODE_MAP_RANGE:
        want = JENUM(jstr(jget(p, "interpolation_type")), BI_MAPRANGE), got = n->prop[0];
        want2 = jbool(jget(p, "use_clamp")) || jbool(jget(p, "clamp")), got2 = n->prop[1];
        break;
    case NODE_CLAMP: want = JENUM(jstr(jget(p, "clamp_type")), BI_CLAMP), got = n->prop[0]; break;
    case NODE_MAPPING: want = JENUM(jstr(jget(p, "vector_type")), BI_MAPPING), got = n->prop[0]; break;
    case NODE_BUMP: want = jbool(jget(p, "invert")), got = n->prop[0]; break;
    case NODE_TEX_GRADIENT: want = JENUM(jstr(jget(p, "gradient_type")), BI_GRADIENT), got = n->prop[0]; break;
    case NODE_TEX_WAVE: {
        want = JENUM(jstr(jget(p, "wave_type")), BI_WAVE), got = n->prop[0];
        int dir = want == WAVE_RINGS ? JENUM(jstr(jget(p, "rings_direction")), BI_RDIR) : JENUM(jstr(jget(p, "bands_direction")), BI_WDIR);
        CHECK(n->prop[1] == dir && n->prop[2] == JENUM(jstr(jget(p, "wave_profile")), BI_PROFILE), "%s %s/%s: direção e perfil",
              tag, mat, name);
        break;
    }
    case NODE_TEX_VORONOI:
        want = JENUM(jstr(jget(p, "feature")), BI_FEATURE), got = n->prop[0];
        want2 = JENUM(jstr(jget(p, "distance")), BI_METRIC), got2 = n->prop[1];
        break;
    case NODE_TEX_IMAGE:
        want = JENUM(jstr(jget(p, "interpolation")), BI_IMGINTERP), got = n->prop[0];
        want2 = JENUM(jstr(jget(p, "extension")), BI_EXTENSION), got2 = n->prop[1];
        break;
    case NODE_SEPARATE_COLOR:
    case NODE_COMBINE_COLOR: want = JENUM(jstr(jget(p, "mode")), BI_COLORMODE), got = n->prop[0]; break;
    case NODE_BSDF_PRINCIPLED:
    case NODE_BSDF_GLASS:
    case NODE_BSDF_GLOSSY:
        want = strcmp(jstr(jget(p, "distribution")), "GGX") == 0 ? DIST_GGX : DIST_MULTI_GGX, got = n->prop[0];
        break;
    case NODE_COLOR_RAMP: {
        const JV* r = jget(jn, "ramp");
        want = JENUM(jstr(jget(r, "interpolation")), BI_RAMP), got = n->prop[0];
        const JV* stops = jget(r, "stops");
        bool ok = n->ramp_count == jlen(stops);
        for (int i = 0; ok && i < jlen(stops); i++)
            for (int k = 0; k < 5; k++) ok &= fabsf(n->ramp[i][k] - (float)jnum(jat(jat(stops, i), k), 0)) < 1e-5f;
        CHECK(ok, "%s %s/%s: %d paradas da rampa", tag, mat, name, n->ramp_count);
        break;
    }
    default: break;
    }
    // -1: a value Tlender doesn't have (the node is reported as approximated)
    CHECK(want == got || want == -1, "%s %s/%s: propriedade %d (esperado %d)", tag, mat, name, got, want);
    CHECK(want2 == got2 || want2 == -1, "%s %s/%s: segunda propriedade %d (esperado %d)", tag, mat, name, got2, want2);
}

static void bi_check_materials(const char* tag, const Scene* s, const BlendImport* imp, const JV* jmats) {
    for (int mi = 0; mi < jlen(jmats); mi++) {
        const JV* jm = jat(jmats, mi);
        const char* name = jstr(jget(jm, "name"));
        int tm = bi_find_material(s, name);
        CHECK(tm >= 0, "%s: material %s importado", tag, name);
        if (tm < 0) continue;
        const NodeTree* t = s->materials[tm].tree;
        const BlendMaterial* bm = NULL;
        for (int i = 0; i < imp->material_count; i++)
            if (imp->materials[i].tl_material == tm) bm = &imp->materials[i];
        CHECK(bm != NULL, "%s %s: dados do arquivo ligados ao material", tag, name);
        if (!bm) continue;
        const JV* jtree = jget(jm, "tree");
        const JV* nodes = jget(jtree, "nodes");
        bool undefined_only = jlen(nodes) > 0; // a Blender Internal node tree: Blender reads none of its nodes
        for (int k = 0; k < jlen(nodes); k++)
            if (strcmp(jstr(jget(jat(nodes, k), "idname")), "NodeUndefined") != 0) undefined_only = false;
        if (!jbool(jget(jm, "use_nodes")) || !jtree || jtree->type == JNULL || undefined_only) {
            // Without nodes (<= 4.x): a Principled with the material's color (a Blender Internal material of a 2.7x file
            // also gets its other settings: blend-legacy checks them)
            int p = nodetree_surface_principled(t);
            const NodeDef* pd = node_def(NODE_BSDF_PRINCIPLED);
            bool ok = p >= 0;
            for (int k = 0; ok && k < 3; k++) ok = fabsf(t->nodes[p].in[0][k] - jfi(jm, "diffuse_color", k)) < 1e-5f;
            CHECK(ok && pd && strcmp(pd->in[0].name, "Base Color") == 0, "%s %s: sem nodes, Principled com a cor", tag, name);
            continue;
        }
        int expected = 0;
        // Nodes Blender's versioning made (not in the file): each one is the next Tlender node of its type that no node
        // of the file became
        bool claimed[NT_MAX_NODES] = { 0 };
        for (int b = 0; b < bm->tree.node_count; b++)
            if (bm->tree.nodes[b].tl_node >= 0 && bm->tree.nodes[b].tl_node < NT_MAX_NODES) claimed[bm->tree.nodes[b].tl_node] = true;
        const char* vnames[16];
        int vtl[16], nvers = 0;
        // The Material Output Cycles renders: the active one among those not for EEVEE only, else the first of them
        const char* cycles_out = NULL;
        for (int k = 0; k < jlen(nodes); k++) {
            const JV* jn = jat(nodes, k);
            const JV* jp = jget(jn, "props");
            if (strcmp(jstr(jget(jn, "idname")), "ShaderNodeOutputMaterial") != 0 || strcmp(jstr(jget(jp, "target")), "EEVEE") == 0)
                continue;
            if (!cycles_out || jbool(jget(jp, "is_active_output"))) cycles_out = jstr(jget(jn, "name"));
        }
        for (int k = 0; k < jlen(nodes); k++) {
            const JV* jn = jat(nodes, k);
            const char* idname = jstr(jget(jn, "idname"));
            int type = bi_node_type(idname);
            if (!type) continue;
            if (type == NODE_OUTPUT_MATERIAL && (!cycles_out || strcmp(cycles_out, jstr(jget(jn, "name"))) != 0)) continue;
            expected++;
            // The Tlender node made from it (by the importer's map, by name)
            int tl = -1;
            bool in_file = false;
            for (int b = 0; b < bm->tree.node_count; b++)
                if (strcmp(bm->tree.nodes[b].name, jstr(jget(jn, "name"))) == 0) {
                    tl = bm->tree.nodes[b].tl_node;
                    in_file = true;
                }
            for (int q = 0; !in_file && q < t->node_count && nvers < 16; q++)
                if (!claimed[q] && t->nodes[q].type == type) {
                    claimed[q] = true;
                    tl = q;
                    vnames[nvers] = jstr(jget(jn, "name"));
                    vtl[nvers++] = q;
                    break;
                }
            CHECK(tl >= 0 && tl < t->node_count && t->nodes[tl].type == type, "%s %s: node %s (%s)", tag, name,
                  jstr(jget(jn, "name")), idname);
            if (tl < 0 || tl >= t->node_count) continue;
            const Node* n = &t->nodes[tl];
            const NodeDef* d = node_def(n->type);
            // Unlinked input values, by identifier
            const JV* ins = jget(jn, "inputs");
            bool vals_ok = true;
            char bad[64] = "";
            for (int i = 0; i < d->nin; i++) {
                const char* id = d->in[i].name;
                if (strcmp(idname, "ShaderNodeMix") == 0 && strcmp(id, "Factor") == 0) id = "Factor_Float";
                if (strcmp(idname, "ShaderNodeMixRGB") == 0) {
                    if (strcmp(id, "Factor") == 0) id = "Fac";
                    else if (strcmp(id, "A_Color") == 0) id = "Color1";
                    else if (strcmp(id, "B_Color") == 0) id = "Color2";
                    else continue;
                }
                const JV* v = jget(ins, id);
                if (!v || v->type == JNULL || d->in[i].type == SOCK_SHADER) continue;
                int nv = v->type == JARR ? jlen(v) : 1;
                for (int k2 = 0; k2 < nv && k2 < 4; k2++) {
                    float want = (float)(v->type == JARR ? jnum(jat(v, k2), 0) : jnum(v, 0));
                    float got = d->in[i].type == SOCK_FLOAT ? n->in[i][0] : n->in[i][k2];
                    if (d->in[i].type == SOCK_FLOAT && nv > 1) break;
                    if (fabsf(want - got) > 1e-5f) {
                        vals_ok = false;
                        snprintf(bad, sizeof bad, "%s[%d] %.4f/%.4f", id, k2, got, want);
                    }
                }
            }
            CHECK(vals_ok, "%s %s/%s: valores das entradas (%s)", tag, name, jstr(jget(jn, "name")), bad);
            if (n->type == NODE_RGB || n->type == NODE_VALUE) {
                const JV* outs = jget(jn, "outputs");
                const JV* v = jget(outs, n->type == NODE_RGB ? "Color" : "Value");
                float want = (float)(v && v->type == JARR ? jnum(jat(v, 0), 0) : jnum(v, 0));
                CHECK(fabsf(n->value[0] - want) < 1e-5f, "%s %s/%s: valor %.4f", tag, name, jstr(jget(jn, "name")), n->value[0]);
            }
            bi_check_node_props(tag, name, n, jn);
            const JV* img = jget(jn, "image");
            if (img) { // "//../textures/checker.png": next to the version folders (2.79 on Windows: backslashes)
                char want[600], stored[600];
                snprintf(want, sizeof want, "%s/tests/data/blend/textures/checker.png", TLENDER_SOURCE_DIR);
                snprintf(stored, sizeof stored, "%s", jstr(jget(img, "filepath")));
                for (char* q = stored; *q; q++)
                    if (*q == '\\') *q = '/';
                CHECK(strcmp(stored, "//../textures/checker.png") == 0 && bi_same_path(n->image, want),
                      "%s %s: imagem '%s'", tag, name, n->image);
                bool srgb = strcmp(jstr(jget(img, "colorspace")), "sRGB") == 0;
                CHECK(n->prop[2] == (srgb ? IMAGE_COLORSPACE_SRGB : IMAGE_COLORSPACE_NONCOLOR), "%s %s: espaço de cor", tag, name);
            }
        }
        CHECK(t->node_count == expected, "%s %s: %d nodes (esperados %d)", tag, name, t->node_count, expected);
        // Links: each Blender link between kept nodes, reroutes followed upstream
        const JV* links = jget(jtree, "links");
        int want_links = 0, found = 0;
        for (int l = 0; l < jlen(links); l++) {
            const JV* L = jat(links, l);
            const char* to = jstr(jget(L, "to"));
            const char* from = jstr(jget(L, "from"));
            const char* fsock = jstr(jget(L, "from_socket"));
            int to_tl = -1, from_tl = -1;
            const char* to_id = NULL;
            for (int k = 0; k < jlen(nodes); k++) {
                const JV* jn = jat(nodes, k);
                if (strcmp(jstr(jget(jn, "name")), to) == 0) to_id = jstr(jget(jn, "idname"));
            }
            if (!to_id || strcmp(to_id, "NodeReroute") == 0) continue;
            for (int guard = 0; guard < 8; guard++) { // follow the reroutes up
                const char* fid = "";
                for (int k = 0; k < jlen(nodes); k++)
                    if (strcmp(jstr(jget(jat(nodes, k), "name")), from) == 0) fid = jstr(jget(jat(nodes, k), "idname"));
                if (strcmp(fid, "NodeReroute") != 0) break;
                for (int l2 = 0; l2 < jlen(links); l2++)
                    if (strcmp(jstr(jget(jat(links, l2), "to")), from) == 0) {
                        fsock = jstr(jget(jat(links, l2), "from_socket"));
                        from = jstr(jget(jat(links, l2), "from"));
                        break;
                    }
            }
            for (int b = 0; b < bm->tree.node_count; b++) {
                if (strcmp(bm->tree.nodes[b].name, to) == 0) to_tl = bm->tree.nodes[b].tl_node;
                if (strcmp(bm->tree.nodes[b].name, from) == 0) from_tl = bm->tree.nodes[b].tl_node;
            }
            for (int q = 0; q < nvers; q++) {
                if (strcmp(vnames[q], to) == 0) to_tl = vtl[q];
                if (strcmp(vnames[q], from) == 0) from_tl = vtl[q];
            }
            if (to_tl < 0 || from_tl < 0) continue;
            const NodeDef* fd = node_def(t->nodes[from_tl].type);
            int fo = -1;
            for (int i = 0; i < fd->nout; i++)
                if (strcmp(fd->out[i].name, fsock) == 0) fo = i;
            if (strcmp(fsock, "Color") == 0 && t->nodes[from_tl].type == NODE_MIX) fo = 2; // MixRGB's output
            if (fo < 0 && t->nodes[from_tl].type != NODE_MIX) continue; // an output Tlender doesn't have
            want_links++;
            int before = found;
            for (int i = 0; i < t->link_count; i++)
                if (t->links[i].from == from_tl && t->links[i].to == to_tl && (fo < 0 || t->links[i].from_sock == fo)) found++;
            if (found == before && getenv("TLENDER_BLEND_VERBOSE"))
                printf("    %s %s: falta a ligação %s.%s -> %s.%s\n", tag, name, from, fsock, to, jstr(jget(L, "to_socket")));
        }
        CHECK(found >= want_links, "%s %s: %d de %d ligações", tag, name, found, want_links);
    }
}

// The scene checks: a test file (generic false: also what the generator put in it) or any .blend with the JSON a
// Blender dumped of it (tools/gen_blend_import_tests.py --dump).
static void bi_test_scene_file(const char* path, const char* jpath, const char* tag, bool generic) {
    JV* j = j_load(jpath);
    CHECK(j != NULL, "%s: referência %s", tag, jpath);
    if (!j) return;
    int version = (int)jnum(jget(j, "version"), 0);
    BlendFileInfo info;
    char err[256] = "";
    CHECK(blend_probe(path, &info, err, sizeof err), "%s: probe: %s", tag, err);
    char label[32];
    snprintf(label, sizeof label, "Blender %d.%d", version / 100, version % 100);
    if (!generic) {
        CHECK(info.version == version && strcmp(info.label, label) == 0 && info.supported && !info.note[0],
              "%s: versão %d '%s' (nota '%s')", tag, info.version, info.label, info.note);
        CHECK(info.objects == jlen(jget(j, "objects")) && info.scenes == 1 && strcmp(info.scene_name, jstr(jget(j, "scene"))) == 0,
              "%s: probe conta %d objetos, cena '%s'", tag, info.objects, info.scene_name);
    }

    Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    if (!bi_import(&s, path, false, &imp)) {
        j_free(j);
        return;
    }
    g_bi_version = version;
    // Render, world, timeline
    const JV* r = jget(j, "render");
    CHECK(s.render.res_x == (int)jnum(jget(r, "res_x"), 0) && s.render.res_y == (int)jnum(jget(r, "res_y"), 0) &&
              s.render.res_percent == (int)jnum(jget(r, "percent"), 0),
          "%s: resolução %dx%d %d%%", tag, s.render.res_x, s.render.res_y, s.render.res_percent);
    CHECK(fabsf(s.fps - jf(r, "fps", 0)) < 1e-4f && s.frame_start == (int)jnum(jget(r, "frame_start"), 0) &&
              s.frame_end == (int)jnum(jget(r, "frame_end"), 0) && s.frame_current == (int)jnum(jget(r, "frame_current"), 0),
          "%s: linha do tempo %d-%d (%d) a %.2f qps", tag, s.frame_start, s.frame_end, s.frame_current, s.fps);
    CHECK(s.render.samples == (int)jnum(jget(r, "samples"), 0) && s.render.max_bounces == (int)jnum(jget(r, "max_bounces"), 0) &&
              s.render.diffuse_bounces == (int)jnum(jget(r, "diffuse_bounces"), 0),
          "%s: %d amostras, %d/%d saltos", tag, s.render.samples, s.render.max_bounces, s.render.diffuse_bounces);
    CHECK(s.render.view_transform == cm_view_from_name(jstr(jget(r, "view_transform"))) &&
              fabsf(s.render.exposure - jf(r, "exposure", 0)) < 1e-5f,
          "%s: transformação de vista e exposição", tag);
    const JV* w = jget(j, "world");
    CHECK(fabsf(s.render.world_color[0] - jfi(w, "color", 0)) < 1e-5f && fabsf(s.render.world_color[2] - jfi(w, "color", 2)) < 1e-5f &&
              fabsf(s.render.world_strength - jf(w, "strength", 1)) < 1e-5f,
          "%s: mundo (%.3f %.3f %.3f) x %.2f", tag, s.render.world_color[0], s.render.world_color[1], s.render.world_color[2],
          s.render.world_strength);
    const JV* mk = jget(j, "markers");
    bool mk_ok = s.marker_count == jlen(mk);
    for (int i = 0; mk_ok && i < jlen(mk); i++)
        mk_ok = strcmp(s.markers[i].name, jstr(jget(jat(mk, i), "name"))) == 0 && s.markers[i].frame == (int)jnum(jget(jat(mk, i), "frame"), 0);
    CHECK(mk_ok, "%s: %d marcadores", tag, s.marker_count);
    int cam = imp.scene_camera;
    const char* jcam = jstr(jget(j, "camera"));
    CHECK(jcam[0] ? cam >= 0 && strcmp(s.objects[cam].name, jcam) == 0 : cam < 0, "%s: câmera da cena", tag);
    int active = s.active;
    const char* jact = jstr(jget(j, "active"));
    CHECK(jact[0] ? active >= 0 && strcmp(s.objects[active].name, jact) == 0 : active < 0, "%s: objeto ativo %s", tag,
          active >= 0 ? s.objects[active].name : "-");

    // Objects
    const JV* objs = jget(j, "objects");
    CHECK(s.object_count == jlen(objs), "%s: %d objetos (Blender %d)", tag, s.object_count, jlen(objs));
    float aspect = (float)s.render.res_x / (float)s.render.res_y;
    for (int i = 0; i < jlen(objs); i++) {
        const JV* jo = jat(objs, i);
        const char* name = jstr(jget(jo, "name"));
        int oi = bi_find_object(&s, name);
        CHECK(oi >= 0, "%s: objeto %s", tag, name);
        if (oi < 0) continue;
        const Object* o = &s.objects[oi];
        CHECK((int)o->type == bi_expected_type(jstr(jget(jo, "type"))), "%s %s: tipo %d", tag, name, o->type);
        CHECK(o->visible == jbool(jget(jo, "visible")), "%s %s: visível %d", tag, name, o->visible);
        CHECK(o->selected == jbool(jget(jo, "selected")), "%s %s: selecionado %d", tag, name, o->selected);
        const char* jic = jstr(jget(jo, "instance_collection")); // empties instancing a collection (collection.h)
        CHECK(jic[0] ? o->instance_type == OBJ_INSTANCE_COLLECTION && strcmp(scene_coll_name(&s, o->instance_collection), jic) == 0
                     : o->instance_collection < 0,
              "%s %s: instancia a coleção '%s'", tag, name, jic);
        const char* parent = jstr(jget(jo, "parent"));
        CHECK(parent[0] ? o->parent >= 0 && strcmp(s.objects[o->parent].name, parent) == 0 : o->parent < 0, "%s %s: pai '%s'", tag,
              name, parent);
        if (parent[0]) CHECK(bi_mat_diff(o->parent_inv, jget(jo, "matrix_parent_inverse")) < 1e-5f, "%s %s: inversa do pai", tag, name);
        float dm = bi_mat_diff(object_matrix(o), jget(jo, "matrix"));
        CHECK(dm < 1e-4f, "%s %s: matriz do mundo (diferença %.2e)", tag, name, dm);
        if (o->type == OBJ_MESH && o->mesh >= 0) bi_check_mesh(tag, &s, o, jget(jo, "mesh"), jo);
        if (o->type == OBJ_EMPTY && jget(jo, "empty_display_size") && !jget(jo, "mesh"))
            CHECK(fabsf(o->empty_size - jf(jo, "empty_display_size", 1)) < 1e-5f, "%s %s: tamanho do vazio", tag, name);
        const JV* jc = jget(jo, "camera");
        if (jc) {
            CameraView cv; // the lens and sensor as Blender has them (camera.h)
            camera_view_params(&o->cam, o->cam_lens_mm, s.render.res_x, s.render.res_y, &cv);
            float half_big = aspect >= 1.0f ? cv.half_w : cv.half_h;
            float want = aspect >= 1.0f ? tanf(jf(jc, "hfov", 0) * 0.5f) : tanf(jf(jc, "vfov", 0) * 0.5f);
            if (strcmp(jstr(jget(jc, "type")), "ORTHO") == 0) want = 0.5f * jf(jc, "ortho_scale", 6); // half the fitted side
            CHECK(fabsf(half_big - want) < 1e-4f, "%s %s: campo de visão (lente %.3f mm)", tag, name, o->cam_lens_mm);
        }
        const JV* jl = jget(jo, "light");
        if (jl) {
            static const char* const types[] = { "POINT", "SUN", "SPOT", "AREA" };
            static const char* const shapes[] = { "SQUARE", "RECTANGLE", "DISK", "ELLIPSE" };
            float energy = jf(jl, "energy", 0) * powf(2.0f, jf(jl, "exposure", 0));
            CHECK(o->light_type == JENUM(jstr(jget(jl, "type")), types) && fabsf(lighting_light_power(o) - energy) < 1e-3f * fmaxf(1.0f, energy),
                  "%s %s: luz tipo %d, %.3f W", tag, name, o->light_type, lighting_light_power(o));
            CHECK(fabsf(o->light_color[0] - jfi(jl, "color", 0)) < 1e-5f && fabsf(o->light_color[2] - jfi(jl, "color", 2)) < 1e-5f &&
                      fabsf(o->light_radius - jf(jl, "radius", 0)) < 1e-5f,
                  "%s %s: cor e raio", tag, name);
            if (o->light_type == LIGHT_SPOT)
                CHECK(fabsf(o->light_spot_size - jf(jl, "spot_size", 0)) < 1e-5f && fabsf(o->light_spot_blend - jf(jl, "spot_blend", 0)) < 1e-5f,
                      "%s %s: cone", tag, name);
            if (o->light_type == LIGHT_SUN) CHECK(fabsf(o->light_angle - jf(jl, "angle", 0)) < 1e-5f, "%s %s: ângulo do sol", tag, name);
            if (o->light_type == LIGHT_AREA)
                CHECK(o->light_shape == JENUM(jstr(jget(jl, "shape")), shapes) && fabsf(o->light_size - jf(jl, "size", 0)) < 1e-5f &&
                          fabsf(o->light_size_y - jf(jl, "size_y", 0)) < 1e-5f,
                      "%s %s: área forma %d %.2f x %.2f", tag, name, o->light_shape, o->light_size, o->light_size_y);
        }
    }
    bi_check_materials(tag, &s, &imp, jget(j, "materials"));
    // The Subdivision (sphere) and Bevel (monkey) modifiers enter the stack; what was left out is reported: the text
    // object (the curve is read); the Attribute node reads its attribute by name (mesh_attr.h: not approximated)
    char rep[2048];
    blend_import_report(&imp, rep, sizeof rep);
    if (generic) {
        if (rep[0]) printf("  %s: %s\n", tag, rep);
        // Every material compiles to a node program (large trees: the VM's stack)
        for (int m = 0; m < s.material_count; m++) {
            SvmCompiled c;
            svm_compile_material(s.materials[m].tree, &c, true);
            CHECK(c.ok, "%s %s: compila (%d nodes): %s", tag, s.materials[m].name, s.materials[m].tree->node_count, c.error);
            svm_compiled_free(&c);
        }
    } else {
        CHECK(imp.ignored_modifiers == 0 && s.mods.count >= 2 && imp.converted_objects == 1 && imp.curves == 1 && imp.ignored_nodes == 0 && imp.instanced_collections == 0 &&
                  !strstr(rep, "ShaderNodeAttribute"),
              "%s: relatório '%s'", tag, rep);
        CHECK(imp.missing_images == 0 && imp.images == 1, "%s: imagem encontrada", tag);
        // The collection tree (collection.h): "Subgrupo" inside "Grupo", with "NoGrupo" only there
        int g = scene_coll_find(&s, "Grupo"), sg = scene_coll_find(&s, "Subgrupo"), ng = bi_find_object(&s, "NoGrupo");
        CHECK(g > 0 && sg > 0 && s.colls.items[sg].parent == g && ng >= 0 && scene_coll_has(&s, sg, ng) &&
                  scene_object_colls(&s, ng, NULL, 0) == 1,
              "%s: coleções Grupo > Subgrupo > NoGrupo", tag);
    }
    blend_import_free(&imp);
    scene_clear(&s);
    j_free(j);
}

static void bi_test_scene(const char* dir, const char* tag) {
    char path[600], jpath[600];
    bi_path_join(path, sizeof path, dir, "scene.blend");
    bi_path_join(jpath, sizeof jpath, dir, "scene.json");
    bi_test_scene_file(path, jpath, tag, false);
}

// tlender_tests blend-compare <file.blend> <file.json>: any file against what a Blender dumped of it (older files
// opened in a newer Blender, which applies its own versioning).
static int test_blend_compare(const char* path, const char* jpath) {
    if (getenv("TLENDER_BLEND_VERBOSE")) { // the file's Principled inputs next to what Blender converted them to
        Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        JV* j = j_load(jpath);
        if (j && bi_import(&s, path, false, &imp)) {
            const JV* mats = jget(j, "materials");
            for (int m = 0; m < imp.material_count; m++) {
                const BlendNodeTree* t = &imp.materials[m].tree;
                const char* only = getenv("TLENDER_BLEND_MAT"); // the whole stored tree of one material
                if (only && strcmp(only, imp.materials[m].name) == 0) {
                    for (int l = 0; l < t->link_count; l++) {
                        const BlendLink* L = &t->links[l];
                        printf("  ligação %s.%s -> %s.%s (tl %d -> %d)\n", t->nodes[L->from_node].name, t->sockets[L->from_socket].identifier,
                               t->nodes[L->to_node].name, t->sockets[L->to_socket].identifier, t->nodes[L->from_node].tl_node,
                               t->nodes[L->to_node].tl_node);
                    }
                    const NodeTree* tt = s.materials[imp.materials[m].tl_material].tree;
                    for (int l = 0; l < tt->link_count; l++)
                        printf("  tlender %d.%d -> %d.%d\n", tt->links[l].from, tt->links[l].from_sock, tt->links[l].to, tt->links[l].to_sock);
                }
                for (int n = 0; n < t->node_count; n++) {
                    if (strcmp(t->nodes[n].idname, "ShaderNodeBsdfPrincipled") != 0) continue;
                    printf("%s/%s\n  arquivo:", imp.materials[m].name, t->nodes[n].name);
                    for (int i = 0; i < t->nodes[n].input_count; i++) {
                        const BlendSocket* so = &t->sockets[t->nodes[n].first_input + i];
                        printf(" %s=", so->identifier);
                        for (int k = 0; k < so->value_count; k++) printf("%s%.3f", k ? "," : "", so->value[k]);
                        if (so->linked) printf("(L)");
                    }
                    for (int jm = 0; jm < jlen(mats); jm++) {
                        if (strcmp(jstr(jget(jat(mats, jm), "name")), imp.materials[m].name) != 0) continue;
                        const JV* nodes = jget(jget(jat(mats, jm), "tree"), "nodes");
                        for (int k = 0; k < jlen(nodes); k++) {
                            if (strcmp(jstr(jget(jat(nodes, k), "name")), t->nodes[n].name) != 0) continue;
                            const JV* ins = jget(jat(nodes, k), "inputs");
                            printf("\n  blender:");
                            for (int i = 0; i < jlen(ins); i++) {
                                printf(" %s=", ins->keys[i]);
                                const JV* v = ins->items[i];
                                if (v->type == JARR)
                                    for (int q = 0; q < jlen(v); q++) printf("%s%.3f", q ? "," : "", jnum(jat(v, q), 0));
                                else printf("%.3f", jnum(v, 0));
                            }
                        }
                    }
                    printf("\n");
                }
            }
            blend_import_free(&imp);
        }
        j_free(j);
        scene_clear(&s);
    }
    bi_test_scene_file(path, jpath, "comparar", true);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// ---------------------------------------------------------------------------
// rig.blend
// ---------------------------------------------------------------------------

static const char* const BI_CONTYPES[] = { "", "IK", "COPY_LOCATION", "COPY_ROTATION", "COPY_SCALE", "COPY_TRANSFORMS",
                                           "DAMPED_TRACK", "LIMIT_LOCATION", "LIMIT_ROTATION", "LIMIT_SCALE", "STRETCH_TO",
                                           "CHILD_OF", "ARMATURE", "TRANSFORM", "TRACK_TO", "LOCKED_TRACK", "LIMIT_DISTANCE",
                                           "MAINTAIN_VOLUME", "ACTION", "SPLINE_IK" };
static const char* const BI_SPACES[] = { "WORLD", "POSE", "LOCAL_WITH_PARENT", "LOCAL" };
static const char* const BI_TRACK[] = { "TRACK_X", "TRACK_Y", "TRACK_Z", "TRACK_NEGATIVE_X", "TRACK_NEGATIVE_Y",
                                        "TRACK_NEGATIVE_Z" };
static const char* const BI_INTERP[] = { "BEZIER", "LINEAR", "CONSTANT", "SINE", "QUAD", "CUBIC", "QUART", "QUINT", "EXPO",
                                         "CIRC", "BACK", "BOUNCE", "ELASTIC" };
static const char* const BI_EASING[] = { "AUTO", "EASE_IN", "EASE_OUT", "EASE_IN_OUT" };
static const char* const BI_HANDLES[] = { "AUTO_CLAMPED", "AUTO", "VECTOR", "ALIGNED", "FREE" };
static const char* const BI_KEYTYPES[] = { "KEYFRAME", "BREAKDOWN", "MOVING_HOLD", "EXTREME", "JITTER", "GENERATED" };
static const char* const BI_DRVTYPES[] = { "AVERAGE", "SUM", "MIN", "MAX", "SCRIPTED" };
static const char* const BI_VARTYPES[] = { "SINGLE_PROP", "TRANSFORMS", "ROTATION_DIFF", "LOC_DIFF" };
static const char* const BI_DSPACES[] = { "WORLD_SPACE", "TRANSFORM_SPACE", "LOCAL_SPACE" };

static const FCurve* bi_curve(const Scene* s, const Object* o, const char* bone, int channel, const char* prop) {
    const Action* a = scene_action_c(s, o->layer_action[0]);
    return a ? action_find_curve_c(a, bone, channel, prop) : NULL;
}

static void bi_check_keys(const char* tag, const char* what, const FCurve* c, const JV* jfc) {
    const JV* keys = jget(jfc, "keys");
    CHECK(c && c->count == jlen(keys), "%s %s: %d keys", tag, what, c ? c->count : -1);
    if (!c) return;
    for (int k = 0; k < c->count && k < jlen(keys); k++) {
        const JV* jk = jat(keys, k);
        const BezKey* b = &c->keys[k];
        bool pos = fabsf(b->frame - jfi(jk, "co", 0)) < 1e-4f && fabsf(b->value - jfi(jk, "co", 1)) < 1e-5f &&
                   fabsf(b->lx - jfi(jk, "left", 0)) < 1e-4f && fabsf(b->ly - jfi(jk, "left", 1)) < 1e-5f &&
                   fabsf(b->rx - jfi(jk, "right", 0)) < 1e-4f && fabsf(b->ry - jfi(jk, "right", 1)) < 1e-5f;
        CHECK(pos, "%s %s: key %d e alças", tag, what, k);
        CHECK(b->interp == JENUM(jstr(jget(jk, "interp")), BI_INTERP) && b->easing == JENUM(jstr(jget(jk, "easing")), BI_EASING),
              "%s %s: key %d interpolação %d / easing %d", tag, what, k, b->interp, b->easing);
        CHECK(b->hl == JENUM(jstr(jget(jk, "hl")), BI_HANDLES) && b->hr == JENUM(jstr(jget(jk, "hr")), BI_HANDLES),
              "%s %s: key %d tipos de alça %d/%d", tag, what, k, b->hl, b->hr);
        CHECK(b->type == JENUM(jstr(jget(jk, "type")), BI_KEYTYPES), "%s %s: key %d tipo %d", tag, what, k, b->type);
        CHECK(fabsf(b->back - jf(jk, "back", 0)) < 1e-5f && fabsf(b->amplitude - jf(jk, "amplitude", 0)) < 1e-5f &&
                  fabsf(b->period - jf(jk, "period", 0)) < 1e-5f,
              "%s %s: key %d back/amplitude/período", tag, what, k);
    }
}

static const JV* bi_jfcurve(const JV* jo, const char* path, int index) {
    const JV* fcs = jget(jo, "fcurves");
    for (int i = 0; i < jlen(fcs); i++)
        if (strcmp(jstr(jget(jat(fcs, i), "path")), path) == 0 && (int)jnum(jget(jat(fcs, i), "index"), -1) == index)
            return jat(fcs, i);
    return NULL;
}

static void bi_check_constraint(const char* tag, const char* owner, const BoneConstraint* k, const JV* jc, const char* self) {
    const char* type = jstr(jget(jc, "type"));
    CHECK(k->type == JENUM(type, BI_CONTYPES), "%s %s: restrição %s tipo %d", tag, owner, type, k->type);
    CHECK(strncmp(k->name, jstr(jget(jc, "name")), sizeof k->name - 1) == 0 && fabsf(k->influence - jf(jc, "influence", 1)) < 1e-5f &&
              k->enabled == !jbool(jget(jc, "mute")),
          "%s %s: %s nome/influência/ligada", tag, owner, type);
    const JV* os = jget(jc, "owner_space");
    if (os && os->type == JSTR && k->type != CON_ARMATURE)
        CHECK(k->owner_space == JENUM(jstr(os), BI_SPACES) && k->target_space == JENUM(jstr(jget(jc, "target_space")), BI_SPACES),
              "%s %s: %s espaços %d/%d", tag, owner, type, k->owner_space, k->target_space);
    const JV* tar = jget(jc, "target");
    if (tar && k->type != CON_ARMATURE) {
        const char* want_obj = strcmp(jstr(tar), self) == 0 ? "" : jstr(tar);
        CHECK(strcmp(k->target_obj, want_obj) == 0 && strcmp(k->target, jstr(jget(jc, "subtarget"))) == 0,
              "%s %s: %s alvo '%s'/'%s'", tag, owner, type, k->target_obj, k->target);
    }
    switch (k->type) {
    case CON_IK:
        CHECK(k->chain == (int)jnum(jget(jc, "chain_count"), -1) && k->use_tail == jbool(jget(jc, "use_tail")) &&
                  strcmp(k->pole, jstr(jget(jc, "pole_subtarget"))) == 0,
              "%s %s: IK cadeia %d, polo '%s'", tag, owner, k->chain, k->pole);
        break;
    case CON_DAMPED_TRACK:
    case CON_TRACK_TO:
    case CON_LOCKED_TRACK:
        CHECK(k->track == JENUM(jstr(jget(jc, "track_axis")), BI_TRACK), "%s %s: %s eixo %d", tag, owner, type, k->track);
        break;
    case CON_COPY_LOCATION:
        CHECK(k->axis[0] == jbool(jget(jc, "use_x")) && k->axis[1] == jbool(jget(jc, "use_y")) && k->invert[0] == jbool(jget(jc, "invert_x")) &&
                  k->offset == jbool(jget(jc, "use_offset")) && fabsf(k->head_tail - jf(jc, "head_tail", 0)) < 1e-5f,
              "%s %s: Copy Location eixos/inverter/offset", tag, owner);
        break;
    case CON_LIMIT_LOCATION:
        CHECK(k->axis[2] == jbool(jget(jc, "use_min_z")) && fabsf(k->min[2] - jf(jc, "min_z", 0)) < 1e-5f &&
                  fabsf(k->max[0] - jf(jc, "max_x", 0)) < 1e-5f && k->max[2] > 1e20f,
              "%s %s: Limit Location", tag, owner);
        break;
    case CON_LIMIT_ROTATION:
        CHECK(k->axis[0] == jbool(jget(jc, "use_limit_x")) && fabsf(k->min[0] - jf(jc, "min_x", 0)) < 1e-5f &&
                  fabsf(k->max[0] - jf(jc, "max_x", 0)) < 1e-5f,
              "%s %s: Limit Rotation", tag, owner);
        break;
    case CON_LIMIT_DISTANCE: {
        static const char* const modes[] = { "LIMITDIST_INSIDE", "LIMITDIST_OUTSIDE", "LIMITDIST_ONSURFACE" };
        CHECK(k->dist.mode == JENUM(jstr(jget(jc, "limit_mode")), modes) && fabsf(k->dist.distance - jf(jc, "distance", 0)) < 1e-5f,
              "%s %s: Limit Distance", tag, owner);
        break;
    }
    case CON_MAINTAIN_VOLUME: {
        static const char* const axes[] = { "SAMEVOL_X", "SAMEVOL_Y", "SAMEVOL_Z" };
        CHECK(k->vol.free_axis == JENUM(jstr(jget(jc, "free_axis")), axes) && fabsf(k->volume - jf(jc, "volume", 1)) < 1e-5f,
              "%s %s: Maintain Volume", tag, owner);
        break;
    }
    case CON_ACTION: {
        static const char* const mixes[] = { "BEFORE_FULL", "BEFORE", "BEFORE_SPLIT", "AFTER_FULL", "AFTER", "AFTER_SPLIT" };
        static const char* const chans[] = { "LOCATION_X", "LOCATION_Y", "LOCATION_Z", "ROTATION_X", "ROTATION_Y",
                                             "ROTATION_Z", "SCALE_X", "SCALE_Y", "SCALE_Z" };
        CHECK(k->act.mix == JENUM(jstr(jget(jc, "mix_mode")), mixes) && k->act.channel == JENUM(jstr(jget(jc, "transform_channel")), chans) &&
                  strcmp(k->act.action, jstr(jget(jc, "action"))) == 0 && fabsf(k->act.min - jf(jc, "min", 0)) < 1e-5f &&
                  fabsf(k->act.max - jf(jc, "max", 0)) < 1e-5f && fabsf(k->act.frame_end - jf(jc, "frame_end", 0)) < 1e-5f,
              "%s %s: Action mistura %d canal %d '%s'", tag, owner, k->act.mix, k->act.channel, k->act.action);
        break;
    }
    case CON_ARMATURE: {
        const JV* tg = jget(jc, "targets");
        bool ok = con_list_count(k) == jlen(tg);
        for (int i = 0; ok && i < jlen(tg); i++) {
            char bn[TL_BONE_NAME_LEN];
            con_list_get(k, i, bn);
            ok = strcmp(bn, jstr(jget(jat(tg, i), "subtarget"))) == 0 && fabsf(k->list.weight[i] - jf(jat(tg, i), "weight", 0)) < 1e-5f;
        }
        CHECK(ok, "%s %s: Armature alvos e pesos", tag, owner);
        break;
    }
    case CON_CHILD_OF: CHECK(bi_mat_diff(k->childof.inverse, jget(jc, "inverse_matrix")) < 1e-5f, "%s %s: Child Of inversa", tag, owner); break;
    default: break;
    }
}

static void bi_test_rig(const char* dir, const char* tag) {
    char path[600], jpath[600];
    bi_path_join(path, sizeof path, dir, "rig.blend");
    bi_path_join(jpath, sizeof jpath, dir, "rig.json");
    JV* j = j_load(jpath);
    CHECK(j != NULL, "%s: referência %s", tag, jpath);
    if (!j) return;
    Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    if (!bi_import(&s, path, false, &imp)) {
        j_free(j);
        return;
    }
    int version = (int)jnum(jget(j, "version"), 0);
    const JV* objs = jget(j, "objects");
    CHECK(s.object_count == jlen(objs), "%s: %d objetos", tag, s.object_count);
    int rig = bi_find_object(&s, "Rig");
    CHECK(rig >= 0 && s.objects[rig].type == OBJ_ARMATURE, "%s: armature Rig", tag);
    if (rig < 0) {
        blend_import_free(&imp);
        scene_clear(&s);
        j_free(j);
        return;
    }
    const Armature* a = object_armature_c(&s, &s.objects[rig]);
    const JV* jo = NULL;
    for (int i = 0; i < jlen(objs); i++)
        if (strcmp(jstr(jget(jat(objs, i), "name")), "Rig") == 0) jo = jat(objs, i);
    const JV* ja = jget(jo, "armature");
    const JV* jbones = jget(ja, "bones");
    CHECK(a && a->bone_count == jlen(jbones), "%s: %d ossos", tag, a ? a->bone_count : -1);
    CHECK(a->display == ARM_BBONE && a->show_names && a->in_front == jbool(jget(jo, "show_in_front")), "%s: exibição da armature", tag);
    // Bone collections (4.0+)
    const JV* jcoll = jget(ja, "collections");
    CHECK(a->collection_count == jlen(jcoll), "%s: %d coleções de ossos", tag, a->collection_count);
    for (int i = 0; i < jlen(jcoll) && i < a->collection_count; i++)
        CHECK(strcmp(a->collections[i].name, jstr(jget(jat(jcoll, i), "name"))) == 0 &&
                  a->collections[i].visible == jbool(jget(jat(jcoll, i), "visible")),
              "%s: coleção %s", tag, a->collections[i].name);
    for (int i = 0; i < jlen(jbones); i++) {
        const JV* jb = jat(jbones, i);
        const char* bn = jstr(jget(jb, "name"));
        int b = armature_find_bone(a, bn);
        CHECK(b >= 0, "%s: osso %s", tag, bn);
        if (b < 0) continue;
        const Bone* bone = &a->bones[b];
        const char* par = jstr(jget(jb, "parent"));
        CHECK(par[0] ? bone->parent >= 0 && strcmp(a->bones[bone->parent].name, par) == 0 : bone->parent < 0, "%s %s: pai", tag, bn);
        CHECK(bi_near3(bone->head, jget(jb, "head"), 1e-5f) && bi_near3(bone->tail, jget(jb, "tail"), 1e-5f), "%s %s: cabeça e cauda", tag, bn);
        float rd = bi_mat_diff(bone_rest_matrix(bone->head, bone->tail, bone->roll), jget(jb, "matrix_local"));
        CHECK(rd < 1e-4f, "%s %s: matriz de repouso (rolagem %.4f, diferença %.2e)", tag, bn, bone->roll, rd);
        CHECK(bone->connected == jbool(jget(jb, "use_connect")) && bone->deform == jbool(jget(jb, "use_deform")) &&
                  bone->hide == jbool(jget(jb, "hide")),
              "%s %s: conectado/deforma/oculto", tag, bn);
        CHECK(fabsf(bone->env_dist - jf(jb, "envelope_distance", 0)) < 1e-5f && fabsf(bone->rad_head - jf(jb, "head_radius", 0)) < 1e-5f,
              "%s %s: envelope", tag, bn);
        CHECK(bone->bbone_segments == (int)jnum(jget(jb, "bbone_segments"), 1) && fabsf(bone->bbone_x - jf(jb, "bbone_x", 0)) < 1e-5f &&
                  fabsf(bone->bbone_rest.curve_in_x - jf(jb, "bbone_curveinx", 0)) < 1e-5f &&
                  fabsf(bone->bbone_rest.curve_out_z - jf(jb, "bbone_curveoutz", 0)) < 1e-5f &&
                  fabsf(bone->bbone_rest.ease_in - jf(jb, "bbone_easein", 0)) < 1e-5f &&
                  fabsf(bone->bbone_rest.roll_in - jf(jb, "bbone_rollin", 0)) < 1e-5f &&
                  bi_near3(bone->bbone_rest.scale_in, jget(jb, "bbone_scalein"), 1e-5f),
              "%s %s: B-Bone de repouso", tag, bn);
        static const char* const htypes[] = { "AUTO", "ABSOLUTE", "RELATIVE", "TANGENT" };
        CHECK(bone->bbone_handle_type[0] == JENUM(jstr(jget(jb, "bbone_handle_type_start")), htypes) &&
                  bone->bbone_handle_type[1] == JENUM(jstr(jget(jb, "bbone_handle_type_end")), htypes) &&
                  strcmp(bone->bbone_handle[0], jstr(jget(jb, "bbone_custom_handle_start"))) == 0 &&
                  strcmp(bone->bbone_handle[1], jstr(jget(jb, "bbone_custom_handle_end"))) == 0,
              "%s %s: alças do B-Bone", tag, bn);
        CHECK(bone->bbone_inherit_end_roll == jbool(jget(jb, "use_endroll_as_inroll")) &&
                  bone->bbone_scale_easing == jbool(jget(jb, "use_scale_easing")) &&
                  bone->bbone_mapping == (strcmp(jstr(jget(jb, "bbone_mapping_mode")), "CURVED") == 0 ? BBMAP_CURVED : BBMAP_STRAIGHT),
              "%s %s: opções do B-Bone", tag, bn);
        if (strcmp(bn, "Chest") == 0)
            CHECK(bone->bbone_handle_scale[0] == 5 && !bone->bbone_handle_ease[0] && bone->bbone_handle_ease[1],
                  "%s Chest: escala/ease das alças %d", tag, bone->bbone_handle_scale[0]);
        const JV* cl = jget(jb, "collections");
        uint32_t want = 0;
        for (int c = 0; c < jlen(cl); c++)
            for (int k = 0; k < a->collection_count; k++)
                if (strcmp(a->collections[k].name, jstr(jat(cl, c))) == 0) want |= 1u << k;
        CHECK(bone->collections == want, "%s %s: coleções", tag, bn);
        CHECK(bi_bone_color(bone->color, bone->color_custom, jb), "%s %s: cor %d", tag, bn, bone->color);
        CHECK(bone->shape_wireframe == jbool(jget(jb, "show_wire")), "%s %s: forma em arame", tag, bn);
    }
    // Pose: locks, B-Bone pose values (static ones; the animated ones are checked by evaluation), constraints, props
    const JV* jpose = jget(ja, "pose");
    for (int i = 0; i < jlen(jpose); i++) {
        const JV* jp = jat(jpose, i);
        const char* bn = jstr(jget(jp, "name"));
        int b = armature_find_bone(a, bn);
        if (b < 0) continue;
        const Bone* bone = &a->bones[b];
        const JV* locks = jget(jp, "lock_location");
        CHECK(bone->lock_loc[0] == jbool(jat(locks, 0)) && bone->lock_loc[2] == jbool(jat(locks, 2)), "%s %s: travas", tag, bn);
        const JV* cons = jget(jp, "constraints");
        CHECK(bone->con_count == jlen(cons), "%s %s: %d restrições", tag, bn, bone->con_count);
        for (int k = 0; k < bone->con_count && k < jlen(cons); k++) bi_check_constraint(tag, bn, &bone->cons[k], jat(cons, k), "Rig");
        // Custom shape and pose bone color
        const char* cs = jstr(jget(jp, "custom_shape"));
        CHECK(strcmp(bone->shape_object, cs) == 0 && strcmp(bone->shape_xform, jstr(jget(jp, "custom_shape_transform"))) == 0,
              "%s %s: forma '%s' em '%s'", tag, bn, bone->shape_object, bone->shape_xform);
        CHECK(bi_near3(bone->shape_offset, jget(jp, "custom_shape_translation"), 1e-5f) &&
                  bi_near3(bone->shape_rotation, jget(jp, "custom_shape_rotation_euler"), 1e-5f) &&
                  bi_near3(bone->shape_scale_xyz, jget(jp, "custom_shape_scale_xyz"), 1e-5f) &&
                  bone->shape_bone_length == jbool(jget(jp, "use_custom_shape_bone_size")) &&
                  fabsf(bone->shape_wire_width - jf(jp, "custom_shape_wire_width", 1)) < 1e-5f,
              "%s %s: transformação da forma", tag, bn);
        CHECK(bi_bone_color(bone->pose_color, bone->pose_color_custom, jp), "%s %s: cor da pose %d", tag, bn, bone->pose_color);
        const JV* props = jget(jp, "props");
        for (int k = 0; k < jlen(props); k++) {
            int pi = rig_prop_find(&s, rig, bn, props->keys[k]);
            CHECK(pi >= 0, "%s %s: propriedade %s", tag, bn, props->keys[k]);
        }
    }
    // Objects: constraints, custom properties, drivers, actions
    for (int i = 0; i < jlen(objs); i++) {
        const JV* o = jat(objs, i);
        const char* name = jstr(jget(o, "name"));
        int oi = bi_find_object(&s, name);
        if (oi < 0) {
            CHECK(false, "%s: objeto %s", tag, name);
            continue;
        }
        const JV* cons = jget(o, "constraints");
        int idx[TL_BONE_MAX_CONSTRAINTS + 1];
        int n = rig_ocons_of(&s, oi, idx, TL_BONE_MAX_CONSTRAINTS + 1);
        CHECK(n == jlen(cons), "%s %s: %d restrições de objeto", tag, name, n);
        for (int k = 0; k < n && k < jlen(cons); k++) bi_check_constraint(tag, name, &s.rig.ocons[idx[k]].c, jat(cons, k), "");
        const JV* props = jget(o, "props");
        for (int k = 0; k < jlen(props); k++) {
            const JV* p = props->items[k];
            int pi = rig_prop_find(&s, oi, "", props->keys[k]);
            if (strcmp(jstr(jget(p, "type")), "OTHER") == 0) {
                CHECK(pi >= 0 && s.rig.props[pi].type == PROP_STRING, "%s %s: propriedade %s (texto) entra como texto", tag,
                      name, props->keys[k]); // 12/11/2026: every kind of property is kept (test_blend_resto.c)
                continue;
            }
            CHECK(pi >= 0, "%s %s: propriedade %s", tag, name, props->keys[k]);
            if (pi < 0) continue;
            const CustomProp* cp = &s.rig.props[pi];
            int want_type = strcmp(jstr(jget(p, "type")), "INT") == 0 ? PROP_INT : strcmp(jstr(jget(p, "type")), "BOOL") == 0 ? PROP_BOOL : PROP_FLOAT;
            CHECK(cp->type == want_type, "%s %s.%s: tipo %d", tag, name, cp->name, cp->type);
            if (want_type == PROP_FLOAT && jget(p, "max"))
                CHECK(fabsf(cp->max - jf(p, "max", 0)) < 1e-5f && fabsf(cp->soft_max - jf(p, "soft_max", 0)) < 1e-5f &&
                          strcmp(cp->desc, jstr(jget(p, "description"))) == 0,
                      "%s %s.%s: limites e descrição", tag, name, cp->name);
        }
        const JV* drivers = jget(o, "drivers"); // in the file's order, as imported
        int count = 0;
        for (int d = 0; d < s.rig.driver_count; d++) count += s.rig.drivers[d].object == oi;
        CHECK(count == jlen(drivers), "%s %s: %d drivers", tag, name, count);
        int dn = 0;
        for (int d = 0; d < s.rig.driver_count; d++) {
            const Driver* dr = &s.rig.drivers[d];
            if (dr->object != oi) continue;
            const JV* jd = jat(drivers, dn++);
            if (!jd) continue;
            const char* type = jstr(jget(jd, "type"));
            CHECK(dr->type == JENUM(type, BI_DRVTYPES) && (dr->type != DRIVER_EXPR || strcmp(dr->expr, jstr(jget(jd, "expression"))) == 0),
                  "%s %s: driver %s tipo %d '%s'", tag, name, jstr(jget(jd, "path")), dr->type, dr->expr);
            CHECK(rig_driver_error(&s, d) == NULL, "%s %s: driver %s sem erro (%s)", tag, name, jstr(jget(jd, "path")),
                  rig_driver_error(&s, d) ? rig_driver_error(&s, d) : "");
            const JV* vars = jget(jd, "variables");
            CHECK(dr->var_count == jlen(vars), "%s %s: driver %s com %d variáveis", tag, name, jstr(jget(jd, "path")), dr->var_count);
            for (int v = 0; v < dr->var_count && v < jlen(vars); v++) {
                const JV* jv = jat(vars, v);
                const DriverVar* dv = &dr->vars[v];
                CHECK(strcmp(dv->name, jstr(jget(jv, "name"))) == 0, "%s %s: variável %s", tag, name, dv->name);
                const JV* t0 = jat(jget(jv, "targets"), 0);
                int vt = JENUM(jstr(jget(jv, "type")), BI_VARTYPES);
                static const int vmap[] = { DVAR_SINGLE_PROP, DVAR_TRANSFORM, DVAR_ROT_DIFF, DVAR_DISTANCE };
                CHECK(vt >= 0 && dv->type == vmap[vt], "%s %s: variável %s tipo %d", tag, name, dv->name, dv->type);
                if (dv->type == DVAR_TRANSFORM) {
                    CHECK(dv->t[0].space == JENUM(jstr(jget(t0, "transform_space")), BI_DSPACES) &&
                              strcmp(dv->t[0].bone, jstr(jget(t0, "bone_target"))) == 0,
                          "%s %s: variável %s espaço %d", tag, name, dv->name, dv->t[0].space);
                    if (strcmp(jstr(jget(t0, "rotation_mode")), "SWING_TWIST_Y") == 0)
                        CHECK(dv->rot_mode == DROT_SWING_TWIST_Y, "%s %s: variável %s swing-twist", tag, name, dv->name);
                }
            }
        }
        // Actions
        const char* act = jstr(jget(o, "action"));
        const Object* to = &s.objects[oi];
        if (act[0]) {
            const Action* ta = scene_action_c(&s, to->layer_action[0]);
            CHECK(ta && strcmp(ta->name, act) == 0, "%s %s: action %s", tag, name, act);
        }
    }
    // Every key option, on the Chaves cube
    int ch = bi_find_object(&s, "Chaves");
    const JV* jch = NULL;
    for (int i = 0; i < jlen(objs); i++)
        if (strcmp(jstr(jget(jat(objs, i), "name")), "Chaves") == 0) jch = jat(objs, i);
    if (ch >= 0 && jch) {
        const Object* o = &s.objects[ch];
        bi_check_keys(tag, "Chaves loc X", bi_curve(&s, o, "", CH_LOC_X, NULL), bi_jfcurve(jch, "location", 0));
        bi_check_keys(tag, "Chaves loc Y", bi_curve(&s, o, "", CH_LOC_Y, NULL), bi_jfcurve(jch, "location", 1));
        const FCurve* fy = bi_curve(&s, o, "", CH_LOC_Y, NULL);
        const FCurve* fz = bi_curve(&s, o, "", CH_LOC_Z, NULL);
        const FCurve* fr = bi_curve(&s, o, "", CH_ROT_Z, NULL);
        const FCurve* fs = bi_curve(&s, o, "", CH_SCALE_X, NULL);
        CHECK(fy && fy->pre == EXTRAP_LINEAR && fy->post == EXTRAP_LINEAR, "%s Chaves: extrapolação linear", tag);
        CHECK(fz && fz->pre == EXTRAP_CYCLE && fz->post == EXTRAP_CYCLE_OFFSET, "%s Chaves: ciclos antes/depois", tag);
        CHECK(fs && fs->pre == EXTRAP_CYCLE && fs->post == EXTRAP_PINGPONG, "%s Chaves: espelho depois", tag);
        CHECK(fr && fabsf(fr->noise_strength - 0.3f) < 1e-5f && fabsf(fr->noise_scale - 4.0f) < 1e-5f, "%s Chaves: ruído", tag);
        const Action* ta = scene_action_c(&s, o->layer_action[0]);
        CHECK(ta && ta->manual_range && ta->cyclic && fabsf(ta->range_end - 24.0f) < 1e-5f, "%s Chaves: intervalo manual cíclico", tag);
    }
    // The Action constraint's action, imported though nobody plays it
    CHECK(scene_find_action(&s, "PoseDobrar") >= 0, "%s: action da restrição Action", tag);
    CHECK(imp.resampled_curves >= 4, "%s: rotações reamostradas (%d)", tag, imp.resampled_curves);
    CHECK(imp.ignored_props == 0, "%s: nenhuma propriedade ignorada (%d)", tag, imp.ignored_props);

    // Evaluation against Blender at the sample frames. Imported IK constraints use the Standard solver (Blender's): exact.
    // Only a FABRIK IK (Tlender's own, not Blender's) would make its chain, children and followers compare by position.
    bool loose_bone[512] = { 0 };
    bool loose_obj[256] = { 0 };
    for (int b = 0; b < a->bone_count && b < 512; b++)
        for (int k = 0; k < a->bones[b].con_count; k++) {
            const BoneConstraint* ik = &a->bones[b].cons[k];
            if (ik->type != CON_IK || ik->ik_solver == IK_SOLVER_STANDARD) continue;
            int n = 0;
            for (int p = b; p >= 0 && (ik->chain <= 0 || n < ik->chain); p = a->bones[p].parent, n++) loose_bone[p] = true;
        }
    for (int pass = 0; pass < 8; pass++)
        for (int b = 0; b < a->bone_count && b < 512; b++)
            if (a->bones[b].parent >= 0 && loose_bone[a->bones[b].parent]) loose_bone[b] = true;
    for (int pass = 0; pass < 4; pass++)
        for (int i = 0; i < s.rig.ocon_count; i++) {
            const ObjConstraint* oc = &s.rig.ocons[i];
            int t = bi_find_object(&s, oc->c.target_obj);
            bool follows = t >= 0 && (loose_obj[t] || (t == rig && (armature_find_bone(a, oc->c.target) >= 0 &&
                                                                    loose_bone[armature_find_bone(a, oc->c.target)])));
            if (follows && oc->object < 256) loose_obj[oc->object] = true;
        }
    const JV* frames = jget(j, "sample_frames");
    float worst_obj = 0.0f, worst_bone = 0.0f, worst_vert = 0.0f, worst_loose = 0.0f;
    float worst_shape = 0.0f;
    int compared_shapes = 0;
    char wo_name[96] = "", wb_name[96] = "", wl_name[96] = "";
    int compared_verts = 0;
    for (int fi = 0; fi < jlen(frames); fi++) {
        float frame = (float)jnum(jat(frames, fi), 1);
        s.frame_current = (int)frame; // drivers read `frame` from it
        anim_evaluate_scene(&s, frame);
        scene_update_world(&s);
        scene_evaluate(&s, -1);
        for (int i = 0; i < jlen(objs); i++) {
            const JV* o = jat(objs, i);
            const char* name = jstr(jget(o, "name"));
            int oi = bi_find_object(&s, name);
            if (oi < 0) continue;
            const JV* sm = jat(jget(o, "samples"), fi);
            mat4 m = object_matrix(&s.objects[oi]);
            bool pos_only = strcmp(name, "Chaves") == 0 || (oi < 256 && loose_obj[oi]); // Chaves: Tlender's own noise
            float d = pos_only ? 0.0f : bi_mat_diff(m, sm);
            float dp = 0.0f;
            for (int r = 0; r < 3; r++) dp = fmaxf(dp, fabsf(m.m[12 + r] - (float)jnum(jat(sm, r * 4 + 3), 0)));
            if (pos_only && (oi >= 256 || !loose_obj[oi])) d = dp;
            if (oi < 256 && loose_obj[oi] && dp > worst_loose) {
                worst_loose = dp;
                snprintf(wl_name, sizeof wl_name, "%s quadro %g", name, frame);
            }
            if (d > worst_obj) {
                worst_obj = d;
                snprintf(wo_name, sizeof wo_name, "%s quadro %g", name, frame);
            }
            const JV* bs = jget(o, "bone_samples");
            const Armature* oa = object_armature_c(&s, &s.objects[oi]);
            if (bs && oa)
                for (int b = 0; b < jlen(bs); b++) {
                    int bi = armature_find_bone(oa, bs->keys[b]);
                    if (bi < 0) continue;
                    if (oa == a && bi < 512 && loose_bone[bi]) {
                        const JV* jm = jat(bs->items[b], fi);
                        float dl = 0.0f;
                        for (int r = 0; r < 3; r++) dl = fmaxf(dl, fabsf(oa->bones[bi].pose.m[12 + r] - (float)jnum(jat(jm, r * 4 + 3), 0)));
                        if (dl > worst_loose) {
                            worst_loose = dl;
                            snprintf(wl_name, sizeof wl_name, "%s quadro %g", bs->keys[b], frame);
                        }
                        continue;
                    }
                    float bd = bi_mat_diff(oa->bones[bi].pose, jat(bs->items[b], fi));
                    if (bd > 2e-3f && getenv("TLENDER_BLEND_VERBOSE")) {
                        const JV* jm = jat(bs->items[b], fi);
                        mat4 pm = oa->bones[bi].pose;
                        printf("    %s %s q%g: diferença %.3g\n      T", tag, bs->keys[b], frame, bd);
                        for (int r = 0; r < 3; r++) printf(" [%.3f %.3f %.3f %.3f]", pm.m[r], pm.m[4 + r], pm.m[8 + r], pm.m[12 + r]);
                        printf("\n      B");
                        for (int r = 0; r < 3; r++)
                            printf(" [%.3f %.3f %.3f %.3f]", jnum(jat(jm, r * 4), 0), jnum(jat(jm, r * 4 + 1), 0), jnum(jat(jm, r * 4 + 2), 0),
                                   jnum(jat(jm, r * 4 + 3), 0));
                        printf("\n");
                    }
                    if (bd > worst_bone) {
                        worst_bone = bd;
                        snprintf(wb_name, sizeof wb_name, "%s quadro %g", bs->keys[b], frame);
                    }
                }
            const JV* ss = jget(o, "shape_samples"); // custom shapes where Blender draws them
            for (int k = 0; ss && oa && k < jlen(ss); k++) {
                int bi = armature_find_bone(oa, ss->keys[k]);
                if (bi < 0 || (oa == a && bi < 512 && loose_bone[bi])) continue;
                float sd = bi_mat_diff(mat4_mul(object_matrix(&s.objects[oi]), bone_shape_matrix(oa, bi)), jat(ss->items[k], fi));
                worst_shape = fmaxf(worst_shape, sd);
                compared_shapes++;
            }
            const JV* vs = jat(jget(o, "vert_samples"), fi);
            if (vs) {
                const Mesh* em = object_eval_mesh(&s, &s.objects[oi]);
                const Mesh* src = &s.meshes[s.objects[oi].mesh];
                for (int v = 0; em && v < jlen(vs) && v < (int)em->vert_count; v++) {
                    bool on_ik = false; // moved by an IK chain bone: compared with the chain above
                    for (int g = 0; g < src->vgroup_count && !on_ik; g++) {
                        int gb = armature_find_bone(a, src->vgroups[g].name);
                        on_ik = gb >= 0 && gb < 512 && loose_bone[gb] && src->vgroups[g].w[v] > 0.0f;
                    }
                    if (on_ik) continue;
                    compared_verts++;
                    const JV* p = jat(vs, v);
                    float d3 = fmaxf(fabsf(em->co[v].x - (float)jnum(jat(p, 0), 0)),
                                     fmaxf(fabsf(em->co[v].y - (float)jnum(jat(p, 1), 0)), fabsf(em->co[v].z - (float)jnum(jat(p, 2), 0))));
                    if (d3 > worst_vert) worst_vert = d3;
                }
            }
        }
    }
    if (getenv("TLENDER_BLEND_VERBOSE"))
        printf("  %s: pior objeto %.1e (%s), osso %.1e (%s), vértice %.1e, IK %.3f m (%s)\n", tag, worst_obj, wo_name, worst_bone,
               wb_name, worst_vert, worst_loose, wl_name);
    CHECK(worst_obj < 1e-4f, "%s: matrizes dos objetos nos quadros de amostra (pior %.2e: %s)", tag, worst_obj, wo_name);
    CHECK(worst_bone < 1e-4f, "%s: poses dos ossos nos quadros de amostra (pior %.2e: %s)", tag, worst_bone, wb_name);
    CHECK(worst_shape < 1e-4f && compared_shapes > 0,
          "%s: %d formas customizadas nos quadros de amostra (pior %.2e)", tag, compared_shapes, worst_shape);
    CHECK(worst_vert < 1e-4f && compared_verts > 300, "%s: %d vértices deformados nos quadros de amostra (pior %.2e)", tag,
          compared_verts, worst_vert);
    CHECK(worst_loose < 0.05f, "%s: cadeia de IK e o que a segue, posições (pior %.3f m: %s)", tag, worst_loose, wl_name);
    (void)version;
    blend_import_free(&imp);
    scene_clear(&s);
    j_free(j);
}

// ---------------------------------------------------------------------------
// Appending, options, errors
// ---------------------------------------------------------------------------

static void bi_test_append(const char* dir) {
    char path[600];
    bi_path_join(path, sizeof path, dir, "rig.blend");
    Scene s;
    scene_init_default(&s);
    int before = s.object_count, mats = s.material_count;
    BlendImport a, b;
    if (!bi_import(&s, path, true, &a)) {
        scene_clear(&s);
        return;
    }
    int n = s.object_count - before;
    CHECK(a.first_object == before && n > 0, "anexar: %d objetos depois dos %d da cena", n, before);
    CHECK(bi_find_object(&s, "Camera.001") >= 0 && bi_find_object(&s, "Light.001") >= 0, "anexar: nomes repetidos com .001");
    if (!bi_import(&s, path, true, &b)) {
        blend_import_free(&a);
        scene_clear(&s);
        return;
    }
    CHECK(s.object_count == before + 2 * n && bi_find_object(&s, "Rig.001") >= 0, "anexar de novo: Rig.001");
    int fol = bi_find_object(&s, "Seguidor.001");
    int idx[TL_BONE_MAX_CONSTRAINTS];
    int nc = fol >= 0 ? rig_ocons_of(&s, fol, idx, TL_BONE_MAX_CONSTRAINTS) : 0;
    CHECK(nc == 2 && strcmp(s.rig.ocons[idx[0]].c.target_obj, "Rig.001") == 0 && strcmp(s.rig.ocons[idx[1]].c.target_obj, "Chapeu.001") == 0,
          "anexar: alvos das restrições seguem os nomes novos");
    int first_seg = bi_find_object(&s, "Seguidor");
    int idx0[TL_BONE_MAX_CONSTRAINTS];
    int nc0 = first_seg >= 0 ? rig_ocons_of(&s, first_seg, idx0, TL_BONE_MAX_CONSTRAINTS) : 0;
    CHECK(nc0 == 2 && strcmp(s.rig.ocons[idx0[0]].c.target_obj, "Rig") == 0, "anexar: os da primeira importação ficam");
    int r2 = bi_find_object(&s, "Rig.001");
    CHECK(r2 >= 0 && s.objects[r2].layer_action[0] >= 0 && strcmp(s.actions[s.objects[r2].layer_action[0]].name, "RigAcao.001") == 0,
          "anexar: action renomeada");
    int body = bi_find_object(&s, "Corpo.001");
    CHECK(body >= 0 && s.objects[body].deform_armature == r2 && s.objects[body].parent == r2, "anexar: modificador e pai remapeados");
    const Armature* arm = r2 >= 0 ? object_armature_c(&s, &s.objects[r2]) : NULL;
    int cab = arm ? armature_find_bone(arm, "C_Action") : -1;
    CHECK(cab >= 0 && strcmp(arm->bones[cab].cons[0].act.action, "PoseDobrar.001") == 0, "anexar: restrição Action segue a action");
    int selected = 0;
    for (int i = 0; i < s.object_count; i++) selected += s.objects[i].selected;
    int visible_new = 0;
    for (int i = before + n; i < s.object_count; i++) visible_new += s.objects[i].visible;
    CHECK(selected == visible_new && s.active >= before + n && s.objects[s.active].parent < 0, "anexar: os novos selecionados, raiz ativa");
    CHECK(s.material_count >= mats, "anexar: materiais");
    int drivers_of_new = 0;
    for (int d = 0; d < s.rig.driver_count; d++) drivers_of_new += s.rig.drivers[d].object >= before + n;
    CHECK(drivers_of_new > 0 && drivers_of_new * 2 == s.rig.driver_count, "anexar: drivers dos objetos novos (%d de %d)", drivers_of_new,
          s.rig.driver_count);
    // Errors leave the scene as it was
    int count = s.object_count;
    BlendImport bad;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    char err[256] = "";
    CHECK(!blend_import_file(&s, "nao_existe.blend", &opt, &bad, err, sizeof err) && err[0] && s.object_count == count,
          "arquivo inexistente: '%s'", err);
    FILE* f = tl_fopen("tlender_test_nao_blend.blend", "wb");
    if (f) {
        fputs("isto nao e um blend", f);
        fclose(f);
    }
    err[0] = '\0';
    CHECK(!blend_import_file(&s, "tlender_test_nao_blend.blend", &opt, &bad, err, sizeof err) && err[0] && s.object_count == count,
          "arquivo que não é .blend: '%s'", err);
    BlendFileInfo info;
    CHECK(!blend_probe("tlender_test_nao_blend.blend", &info, err, sizeof err), "probe recusa o arquivo");
    blend_import_free(&a);
    blend_import_free(&b);
    scene_clear(&s);
}

static void bi_test_options(const char* dir) {
    char path[600];
    bi_path_join(path, sizeof path, dir, "rig.blend");
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    CHECK(opt.append && opt.scene_index == -1 && opt.materials && opt.animation && opt.armatures && opt.select_imported,
          "opções padrão");
    opt.materials = opt.animation = opt.armatures = false;
    Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    char err[256] = "";
    CHECK(blend_import_file(&s, path, &opt, &imp, err, sizeof err), "importar sem materiais/animação/armatures: %s", err);
    int rig = bi_find_object(&s, "Rig"), body = bi_find_object(&s, "Corpo");
    int actions = 0;
    for (int i = 0; i < s.action_cap; i++) actions += s.actions[i].used;
    CHECK(rig >= 0 && s.objects[rig].type == OBJ_EMPTY && body >= 0 && !s.objects[body].deform_modifier &&
              s.meshes[s.objects[body].mesh].vgroup_count == 0,
          "sem armatures: a armature vira vazio, a malha fica sem pesos");
    CHECK(s.material_count == 0 && actions == 0 && s.rig.driver_count == 0 && s.marker_count == 0, "sem materiais nem animação");
    blend_import_free(&imp);
    scene_clear(&s);
    // A scene by index: the first is the file's only one; past the last, an error and nothing changes
    blend_import_options_default(&opt);
    opt.scene_index = 0;
    scene_init_empty(&s);
    CHECK(blend_import_file(&s, path, &opt, &imp, err, sizeof err) && strcmp(imp.scene_name, "Scene") == 0 && s.object_count > 0,
          "cena 0: %s", err);
    blend_import_free(&imp);
    int count = s.object_count;
    opt.scene_index = 3;
    err[0] = '\0';
    CHECK(!blend_import_file(&s, path, &opt, &imp, err, sizeof err) && err[0] && s.object_count == count, "cena 3 não existe: '%s'", err);
    scene_clear(&s);
    // Scene settings stay when appending
    scene_init_default(&s);
    int res = s.render.res_x, fe = s.frame_end;
    blend_import_options_default(&opt);
    bi_path_join(path, sizeof path, dir, "scene.blend");
    CHECK(blend_import_file(&s, path, &opt, &imp, err, sizeof err), "anexar scene.blend: %s", err);
    CHECK(s.render.res_x == res && s.frame_end == fe, "anexar não muda render nem linha do tempo");
    blend_import_free(&imp);
    scene_clear(&s);
}

// The older 5.3 files (the first importer's): still read
static void bi_test_old_files(void) {
    static const char* names[] = { "cube_default.blend", "cube_default_raw.blend", "cube_default_gzip.blend", "primitives.blend",
                                   "animation.blend" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char path[600];
        snprintf(path, sizeof path, "%s/tests/data/blend/%s", TLENDER_SOURCE_DIR, names[i]);
        Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        if (bi_import(&s, path, false, &imp))
            CHECK(s.object_count >= 3 && imp.meshes >= 1, "%s: %d objetos, %d malhas", names[i], s.object_count, imp.meshes);
        blend_import_free(&imp);
        scene_clear(&s);
    }
    // gzip (Blender 2.8x-2.9x "Compress") decompresses to the same bytes as the uncompressed file
    char raw_path[600], gz_path[600], err[256] = "";
    snprintf(raw_path, sizeof raw_path, "%s/tests/data/blend/cube_default_raw.blend", TLENDER_SOURCE_DIR);
    snprintf(gz_path, sizeof gz_path, "%s/tests/data/blend/cube_default_gzip.blend", TLENDER_SOURCE_DIR);
    BlendFile a, b;
    bool oa = blend_open(&a, raw_path, err, sizeof err), ob = blend_open(&b, gz_path, err, sizeof err);
    CHECK(oa && ob && b.compressed && a.size == b.size && memcmp(a.buf, b.buf, a.size) == 0 && a.block_count == b.block_count,
          "gzip: %zu bytes iguais ao arquivo sem compressão (%s)", ob ? b.size : 0, err);
    if (oa) blend_close(&a);
    if (ob) blend_close(&b);
}

// Damaged files (truncated, bytes changed) are refused or imported, never read out of bounds.
static void bi_test_corrupt(void) {
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/blend/v503/rig.blend", TLENDER_SOURCE_DIR);
    BlendFile f;
    char err[256] = "";
    if (!blend_open(&f, path, err, sizeof err)) { // the decompressed bytes, damaged below
        CHECK(false, "corrompido: abrir %s: %s", path, err);
        return;
    }
    size_t size = f.size;
    uint8_t* clean = malloc(size);
    memcpy(clean, f.buf, size);
    blend_close(&f);
    uint8_t* bytes = malloc(size);
    uint32_t seed = 12345;
    int imported = 0, refused = 0;
    for (int round = 0; round < 24; round++) {
        memcpy(bytes, clean, size);
        size_t n = size;
        if (round < 6) {
            n = size * (size_t)(round + 1) / 7; // truncated
        } else {
            for (int k = 0; k < 64 * (round - 5); k++) { // bytes changed past the header
                seed = seed * 1664525u + 1013904223u;
                size_t at = 17 + (size_t)(seed >> 8) % (size - 17);
                bytes[at] ^= (uint8_t)(1u << (seed & 7));
            }
        }
        FILE* out = tl_fopen("tlender_test_corrompido.blend", "wb");
        if (!out) break;
        fwrite(bytes, 1, n, out);
        fclose(out);
        Scene s;
        scene_init_empty(&s);
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        BlendImport imp;
        if (blend_import_file(&s, "tlender_test_corrompido.blend", &opt, &imp, err, sizeof err)) {
            imported++;
            blend_import_free(&imp);
        } else {
            refused++;
        }
        scene_clear(&s);
    }
    CHECK(imported + refused == 24, "arquivos danificados: %d importados, %d recusados, sem falha", imported, refused);
    free(bytes);
    free(clean);
}

// Links (relatório #84: "a scene built with linked assets comes without them"): tests/data/blend_links
// (tools/gen_blend_link_tests.py, Blender 5.3): cena.blend links the collection "Cadeira" of libs/moveis.blend twice;
// cena_quebrada.blend stores a path that moved. Instances, one read of the library, the render, the search by name
// under the file's folder, and the "Pasta das bibliotecas" for a copy far from its libraries.
static int bl_coll(const Scene* s, const char* name) {
    for (int i = 0; i < s->colls.count; i++)
        if (!strcmp(s->colls.items[i].name, name)) return i;
    return -1;
}

static void bi_test_links(void) {
    printf("Importar .blend: coleções linkadas de outros arquivos\n");
    char dir[600], path[700];
    snprintf(dir, sizeof dir, "%s/tests/data/blend_links", TLENDER_SOURCE_DIR);
    snprintf(path, sizeof path, "%s/cena.blend", dir);
    static Scene s;
    scene_init_empty(&s);
    BlendImportOptions o;
    blend_import_options_default(&o);
    BlendImport imp;
    char err[256] = "";
    bool ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
    CHECK(ok, "cena com links: %s", err);
    int cad = bl_coll(&s, "Cadeira"), inst = 0, chair = -1;
    for (int i = 0; ok && i < s.object_count; i++) {
        const Object* ob = &s.objects[i];
        if (!strncmp(ob->name, "CadeiraLink", 11) && ob->instance_type == OBJ_INSTANCE_COLLECTION && ob->instance_collection == cad) inst++;
        if (!strcmp(ob->name, "CadeiraObjeto")) chair = i;
    }
    CHECK(ok && cad >= 0 && inst == 2, "os dois empties instanciam a coleção Cadeira da biblioteca (%d)", inst);
    CHECK(ok && imp.linked_collections == 1 && imp.missing_libraries == 0, "a biblioteca lida uma vez (%d coleção, %d faltando)",
          imp.linked_collections, imp.missing_libraries);
    CHECK(chair >= 0 && s.meshes[s.objects[chair].mesh].vert_count == 8 && bl_coll(&s, "Mesa") < 0,
          "só a coleção linkada vem da biblioteca, com a malha dela");
    RenderScene rs;
    scene_add_camera(&s, v3(0, -10, 2), v3(1.4f, 0, 0)); // the render wants a camera
    scene_evaluate(&s, -1);
    bool built = ok && render_scene_build(&s, &rs, err, sizeof err);
    CHECK(built && rs.ntris == 2 + 2 * 12, "render: o chão e as duas cadeiras instanciadas (%u triângulos) %s", built ? rs.ntris : 0, built ? "" : err);
    if (built) render_scene_free(&rs);
    blend_import_free(&imp);
    scene_clear(&s);
    // the library moved: found by its name under the file's folder (libs/)
    snprintf(path, sizeof path, "%s/cena_quebrada.blend", dir);
    scene_init_empty(&s);
    ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
    CHECK(ok && imp.linked_collections == 1 && imp.missing_libraries == 0, "caminho que mudou: achada pelo nome na pasta do arquivo");
    blend_import_free(&imp);
    scene_clear(&s);
    // a copy far from its libraries: missing (named in the report), then found through the libraries folder
    char far[700];
    snprintf(far, sizeof far, "blend_links_longe.blend");
    FILE* src = tl_fopen(path, "rb");
    FILE* dst = tl_fopen(far, "wb");
    if (src && dst) {
        char buf[65536];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, src)) > 0) fwrite(buf, 1, n, dst);
    }
    if (src) fclose(src);
    if (dst) fclose(dst);
    scene_init_empty(&s);
    ok = blend_import_file(&s, far, &o, &imp, err, sizeof err);
    char rep[2048];
    blend_import_report(&imp, rep, sizeof rep);
    CHECK(ok && imp.missing_libraries == 1 && strstr(rep, "moveis.blend"), "longe das bibliotecas: faltando, o relatório diz qual (%s)", rep);
    blend_import_free(&imp);
    scene_clear(&s);
    o.lib_dir = dir;
    scene_init_empty(&s);
    ok = blend_import_file(&s, far, &o, &imp, err, sizeof err);
    CHECK(ok && imp.linked_collections == 1 && imp.missing_libraries == 0 && bl_coll(&s, "Cadeira") >= 0,
          "com a Pasta das bibliotecas: achada nas subpastas dela");
    blend_import_free(&imp);
    scene_clear(&s);
    tl_remove_file(far);
}

// Linked objects and library overrides (sugestão #82; tools/gen_blend_override_tests.py, Blender 5.3): the vase linked
// by itself comes with its mesh; the character's override keeps its place (3, 0, 0) and its pose (Topo bent 45 degrees
// about X) with the library's armature and mesh, the mesh skinned to the override's rig: its top ring at z 1.8485 (the
// value Blender gives: ring (y 0.2, z 2) about the Topo's head (0, 0, 1)). No library copy stays.
static void bi_test_overrides(void) {
    printf("Importar .blend: objetos linkados soltos e overrides de biblioteca\n");
    char path[700];
    snprintf(path, sizeof path, "%s/tests/data/blend_links/cena_override.blend", TLENDER_SOURCE_DIR);
    static Scene s;
    scene_init_empty(&s);
    BlendImportOptions o;
    blend_import_options_default(&o);
    BlendImport imp;
    char err[256] = "";
    bool ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
    CHECK(ok, "cena com override: %s", err);
    int vaso = -1, rig = -1, corpo = -1, rigs = 0, corpos = 0;
    for (int i = 0; ok && i < s.object_count; i++) {
        const Object* ob = &s.objects[i];
        if (!strcmp(ob->name, "Vaso")) vaso = i;
        if (!strncmp(ob->name, "Rig", 3)) rig = i, rigs++;
        if (!strncmp(ob->name, "Corpo", 5)) corpo = i, corpos++;
    }
    CHECK(vaso >= 0 && s.objects[vaso].type == OBJ_MESH && s.meshes[s.objects[vaso].mesh].vert_count == 8,
          "o vaso linkado sozinho veio da biblioteca com a malha (%d ignorados, %d faltando)", imp.linked_objects, imp.missing_libraries);
    CHECK(rigs == 1 && corpos == 1 && imp.linked_override_count == 2 && imp.linked_object_count == 1,
          "um Rig e um Corpo (sem cópias da biblioteca): %d e %d, %d overrides, %d objeto", rigs, corpos, imp.linked_override_count,
          imp.linked_object_count);
    const Armature* a = rig >= 0 ? object_armature_c(&s, &s.objects[rig]) : NULL;
    int topo = a ? armature_find_bone(a, "Topo") : -1;
    CHECK(a && a->bone_count == 2 && topo >= 0 && fabsf(s.objects[rig].loc.x - 3.0f) < 1e-5f &&
              fabsf(a->bones[topo].quat[1] - sinf(TL_PI / 8.0f)) < 1e-4f,
          "o rig: os ossos da biblioteca, o lugar e a pose do override");
    bool skinned = corpo >= 0 && s.objects[corpo].type == OBJ_MESH && s.objects[corpo].deform_armature == rig;
    CHECK(skinned, "o corpo: a malha da biblioteca, deformada pelo rig do override");
    if (skinned) {
        scene_evaluate(&s, -1);
        const Mesh* m = object_eval_mesh(&s, &s.objects[corpo]);
        mat4 w = object_matrix(&s.objects[corpo]);
        float zmax = -1e9f, xmin = 1e9f;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(w, m->co[v]);
            zmax = fmaxf(zmax, p.z), xmin = fminf(xmin, p.x);
        }
        CHECK(fabsf(zmax - 1.8485f) < 2e-3f && fabsf(xmin - 2.8f) < 1e-3f, "deformado como no Blender: topo z %.4f (1.8485), x %.3f", zmax, xmin);
    }
    blend_import_free(&imp);
    scene_clear(&s);
}

static void test_blend_import_all(void) {
    printf("Importar .blend\n");
    bi_test_overrides();
    bi_test_links();
    static const char* versions[] = { "v400", "v402", "v405", "v500", "v501", "v503" };
    int found = 0;
    for (size_t i = 0; i < sizeof versions / sizeof versions[0]; i++) {
        char dir[512], probe[600];
        snprintf(dir, sizeof dir, "%s/tests/data/blend/%s", TLENDER_SOURCE_DIR, versions[i]);
        snprintf(probe, sizeof probe, "%s/scene.blend", dir);
        FILE* f = tl_fopen(probe, "rb");
        if (!f) continue;
        fclose(f);
        found++;
        bi_test_scene(dir, versions[i]);
        bi_test_rig(dir, versions[i]);
        if (i + 1 == sizeof versions / sizeof versions[0]) {
            bi_test_append(dir);
            bi_test_options(dir);
        }
    }
    CHECK(found == (int)(sizeof versions / sizeof versions[0]), "arquivos de teste de %d versões do Blender", found);
    bi_test_old_files();
    bi_test_corrupt();
    test_blend_rigify_all();
}

// The custom shapes and colors of one imported rig against Blender's dump of it (tools/rigify_ref.py,
// tools/bone_shapes_dump.py): linked objects (hidden when hidden_widgets), offsets, flags, colors, the widgets' meshes and
// the matrices drawn (within tol of their size); bones Tlender poses apart from Blender (the rig's evaluation) are
// counted, at most max_apart (-1: any).
// Returns the number of shapes.
static int bi_check_rig_shapes(const char* tag, const Scene* s, int rig, const JV* j, bool hidden_widgets, int max_apart,
                               float tol) {
    const Armature* a = object_armature_c(s, &s->objects[rig]);
    const JV* shapes = jget(j, "shapes");
    int linked = 0, settings = 0, colors = 0, hidden = 0;
    float worst = 0.0f, worst_local = 0.0f;
    int evaluated_apart = 0;
    char wname[96] = "";
    for (int k = 0; k < jlen(shapes); k++) {
        const JV* js = jat(shapes, k);
        int b = armature_find_bone(a, jstr(jget(js, "bone")));
        if (b < 0) continue;
        const Bone* bone = &a->bones[b];
        int so = bone_shape_object(s, a, b);
        linked += so >= 0 && strcmp(bone->shape_object, jstr(jget(js, "shape"))) == 0;
        hidden += so >= 0 && !s->objects[so].visible;
        settings += strcmp(bone->shape_xform, jstr(jget(js, "transform"))) == 0 &&
                    bi_near3(bone->shape_offset, jget(js, "translation"), 1e-5f) &&
                    bi_near3(bone->shape_rotation, jget(js, "rotation"), 1e-5f) &&
                    bi_near3(bone->shape_scale_xyz, jget(js, "scale"), 1e-5f) &&
                    bone->shape_bone_length == jbool(jget(js, "bone_size")) && bone->shape_wireframe == jbool(jget(js, "wire")) &&
                    fabsf(bone->shape_wire_width - jf(js, "wire_width", 1)) < 1e-5f;
        const JV* bc = jget(js, "bone_color");
        const JV* pc = jget(js, "pose_color");
        const char* bpal = jstr(jget(bc, "palette"));
        const char* ppal = jstr(jget(pc, "palette"));
        int want_b = strcmp(bpal, "CUSTOM") == 0 ? TL_BONE_COLOR_CUSTOM : strncmp(bpal, "THEME", 5) == 0 ? atoi(bpal + 5) : 0;
        int want_p = strcmp(ppal, "CUSTOM") == 0 ? TL_BONE_COLOR_CUSTOM : strncmp(ppal, "THEME", 5) == 0 ? atoi(ppal + 5) : 0;
        colors += bone->color == want_b && bone->pose_color == want_p;
        // Drawn where Blender draws it: the shape's own transform over Blender's pose of its bone (exact), and the
        // whole matrix with the rig evaluated by Tlender (where Tlender's pose of that bone matches Blender's)
        mat4 obj = object_matrix(&s->objects[rig]);
        int x = bone->shape_xform[0] ? armature_find_bone(a, bone->shape_xform) : b;
        if (x < 0) x = b;
        const JV* jb = jget(js, "base");
        mat4 base;
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++) base.m[c * 4 + r] = (float)jnum(jat(jb, r * 4 + c), 0.0);
        float lmag = 1.0f; // relative to the matrix's size (float rounding on big rigs)
        for (int e = 0; e < 16; e++) lmag = fmaxf(lmag, fabsf((float)jnum(jat(jget(js, "matrix"), e), 0.0)));
        float dloc = bi_mat_diff(mat4_mul(base, bone_shape_local(bone)), jget(js, "matrix")) / lmag;
        if (dloc > 1e-4f && getenv("TLENDER_BLEND_VERBOSE"))
            printf("    %s: forma sobre a pose do Blender %.3g (escala %g %g %g, comprimento %g)\n", bone->name, dloc, bone->shape_scale_xyz.x,
                   bone->shape_scale_xyz.y, bone->shape_scale_xyz.z, bone->length);
        worst_local = fmaxf(worst_local, dloc);
        if (bi_mat_diff(mat4_mul(obj, a->bones[x].pose), jb) > 1e-4f) { // a difference of the rig's evaluation
            if (getenv("TLENDER_BLEND_VERBOSE")) printf("    %s: pose de %s diferente do Blender\n", bone->name, a->bones[x].name);
            evaluated_apart++;
            continue;
        }
        // relative to the matrix's size: big rigs (tens of meters) carry float rounding of that order
        float mag = 1.0f;
        for (int e = 0; e < 16; e++) mag = fmaxf(mag, fabsf((float)jnum(jat(jget(js, "matrix"), e), 0.0)));
        float d = bi_mat_diff(mat4_mul(obj, bone_shape_matrix(a, b)), jget(js, "matrix")) / mag;
        if (d > worst) {
            worst = d;
            snprintf(wname, sizeof wname, "%s", bone->name);
        }
    }
    int n = jlen(shapes);
    CHECK(linked == n && (!hidden_widgets || hidden == n), "%s: %d de %d formas ligadas aos objetos (%d ocultos)", tag, linked, n, hidden);
    CHECK(settings == n && colors == n, "%s: deslocamentos e opções (%d) e cores (%d) de %d", tag, settings,
          colors, n);
    CHECK(worst_local < tol, "%s: transformação das formas sobre a pose do Blender (pior %.2e)", tag, worst_local);
    if (evaluated_apart) printf("  %s: %d formas em ossos que o Tlender posa diferente do Blender (avaliação do rig)\n", tag, evaluated_apart);
    CHECK(worst < tol && (max_apart < 0 || evaluated_apart <= max_apart), "%s: matrizes das formas desenhadas (pior %.2e: %s; %d ossos com outra pose)",
          tag, worst, wname, evaluated_apart);
    const JV* widgets = jget(j, "widgets");
    int same_mesh = 0;
    for (int k = 0; k < jlen(widgets); k++) {
        int o = bi_find_object(s, widgets->keys[k]);
        const JV* c = widgets->items[k];
        if (o < 0 || s->objects[o].mesh < 0) continue;
        const Mesh* m = &s->meshes[s->objects[o].mesh];
        same_mesh += m->vert_count == (uint32_t)jnum(jat(c, 0), -1) && m->edge_count + m->loose_count == (uint32_t)jnum(jat(c, 1), -1) &&
                     m->face_count == (uint32_t)jnum(jat(c, 2), -1) && m->loose_count == (uint32_t)jnum(jat(c, 3), -1);
    }
    CHECK(same_mesh == jlen(widgets), "%s: %d de %d widgets com as mesmas arestas soltas e faces", tag,
          same_mesh, jlen(widgets));
    if (jget(j, "colored")) { // every bone with a color (shaped or not)
        int colored = 0;
        for (int b = 0; b < a->bone_count; b++) colored += a->bones[b].color != 0 || a->bones[b].pose_color != 0;
        CHECK(colored == (int)jnum(jget(j, "colored"), -1), "%s: %d ossos com cor (Blender: %d)", tag, colored,
              (int)jnum(jget(j, "colored"), -1));
    }
    return n;
}

// A Rigify rig (tools/rigify_ref.py: the human meta-rig generated by Blender's own Rigify): every custom shape linked to
// its widget object (edges only, hidden in an excluded collection) with Blender's offsets and colors, drawn where
// Blender draws it; appended twice, the second rig's shapes name the ".001" widgets.
static void test_blend_rigify_all(void) {
    printf("Importar .blend: formas customizadas de uma rig do Rigify\n");
    static const char* versions[] = { "v400", "v501", "v503" };
    for (size_t vi = 0; vi < sizeof versions / sizeof versions[0]; vi++) {
        char path[600], jpath[600];
        snprintf(path, sizeof path, "%s/tests/data/blend/rigify/rigify_%s.blend", TLENDER_SOURCE_DIR, versions[vi]);
        snprintf(jpath, sizeof jpath, "%s/tests/data/blend/rigify/rigify_%s.json", TLENDER_SOURCE_DIR, versions[vi]);
        JV* j = j_load(jpath);
        CHECK(j != NULL, "Rigify %s: referência", versions[vi]);
        if (!j) continue;
        static Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        if (!bi_import(&s, path, false, &imp)) {
            j_free(j);
            continue;
        }
        blend_import_free(&imp);
        int rig = bi_find_object(&s, jstr(jget(j, "rig")));
        const Armature* a = rig >= 0 ? object_armature_c(&s, &s.objects[rig]) : NULL;
        CHECK(a && a->bone_count == (int)jnum(jget(j, "bones"), 0) && a->show_shapes == jbool(jget(j, "show_bone_custom_shapes")),
              "Rigify %s: rig com %d ossos", versions[vi], a ? a->bone_count : 0);
        if (!a) {
            j_free(j);
            scene_clear(&s);
            continue;
        }
        char tag[32];
        snprintf(tag, sizeof tag, "Rigify %s", versions[vi]);
        // Tlender's own evaluation of this rig differs from Blender's on the IK toes only (outside the shapes)
        int n = bi_check_rig_shapes(tag, &s, rig, j, true, 2, 1e-4f);
        // Appended again: the copies get ".001" names and the second rig's shapes follow them
        if (vi + 1 == sizeof versions / sizeof versions[0]) {
            int before = s.object_count;
            if (bi_import(&s, path, true, &imp)) {
                blend_import_free(&imp);
                const Armature* a2 = NULL;
                for (int i = before; i < s.object_count && !a2; i++)
                    if (s.objects[i].type == OBJ_ARMATURE && strncmp(s.objects[i].name, jstr(jget(j, "rig")), strlen(jstr(jget(j, "rig")))) == 0 &&
                        strstr(s.objects[i].name, ".001"))
                        a2 = object_armature_c(&s, &s.objects[i]);
                int renamed = 0, total = 0;
                for (int b = 0; a2 && b < a2->bone_count; b++) {
                    if (!a2->bones[b].shape_object[0]) continue;
                    total++;
                    int so = bone_shape_object(&s, a2, b);
                    renamed += so >= before; // the copy (Blender-style names: ".001", or the next free number)
                }
                CHECK(a2 && total == n && renamed == total, "Rigify anexada de novo: %d de %d formas nos widgets copiados", renamed, total);
            }
        }
        j_free(j);
        scene_clear(&s);
    }
}

// Any .blend against tools/bone_shapes_dump.py's JSON of it (tlender_tests blend-shapes <blend> <json>): the custom
// shapes and colors of every armature, as Blender draws them.
static int test_blend_shapes(const char* path, const char* jpath) {
    JV* j = j_load(jpath);
    CHECK(j != NULL, "referência %s", jpath);
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    if (j && bi_import(&s, path, false, &imp)) {
        blend_import_free(&imp);
        const JV* rigs = jget(j, "rigs");
        for (int r = 0; r < jlen(rigs); r++) {
            const JV* jr = jat(rigs, r);
            const char* name = jstr(jget(jr, "rig"));
            int rig = bi_find_object(&s, name);
            const Armature* a = rig >= 0 ? object_armature_c(&s, &s.objects[rig]) : NULL;
            CHECK(a && a->bone_count == (int)jnum(jget(jr, "bones"), 0), "%s: armature com %d ossos", name, a ? a->bone_count : 0);
            if (!a) continue;
            int n = bi_check_rig_shapes(name, &s, rig, jr, false, -1, 1e-3f); // any file: stored bone lengths may be a bit off
            printf("  %s: %d ossos, %d formas customizadas\n", name, a->bone_count, n);
        }
    }
    j_free(j);
    scene_clear(&s);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// Import time of a file (a large mesh: tools/gen_blend_import_tests.py --big).
// `tlender_tests blend-audit <arquivo>`: what an import keeps and what it leaves out, item by item (BlendImport.lost)
static int blend_audit(const char* path) {
    Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    opt.append = false;
    char err[256] = "";
    if (!blend_import_file(&s, path, &opt, &imp, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    printf("arquivo: %s (Blender %d.%d)\n", path, imp.version / 100, imp.version % 100);
    printf("objetos %d, malhas %d, câmeras %d, luzes %d, armatures %d, ossos %d, materiais %d, actions %d, curvas %d, "
           "drivers %d, restrições %d, marcadores %d, hair %d (guias %d), partículas %d\n",
           imp.objects, imp.meshes, imp.cameras, imp.lights, imp.armatures, imp.bones, imp.materials_created, imp.actions,
           imp.fcurves, imp.drivers, imp.constraints, imp.markers, imp.hair_objects, imp.hair_guides, imp.particle_systems);
    for (int i = 0; i < s.marker_count; i++)
        printf("marcador %d \"%s\" câmera \"%s\"\n", s.markers[i].frame, s.markers[i].name, s.markers[i].camera);
    char rep[8192];
    blend_import_report(&imp, rep, sizeof rep);
    printf("relatório: %s\n", rep[0] ? rep : "(nada)");
    printf("itens perdidos ou aproximados: %d\n", imp.lost_lines);
    if (imp.lost) fputs(imp.lost, stdout);
    // The drivers that came in but don't run once the scene is evaluated (a channel or a variable's target missing)
    scene_update_world(&s);
    int derr = 0;
    for (int d = 0; d < s.rig.driver_count; d++) {
        const char* e = rig_driver_error(&s, d);
        if (!e) continue;
        if (derr++ < 40) {
            char label[300];
            rig_channel_label(&s, s.rig.drivers[d].object, s.rig.drivers[d].bone, s.rig.drivers[d].channel, s.rig.drivers[d].prop, label,
                              (int)sizeof label);
            printf("driver-erro\t%s\t%s\n", label, e);
        }
    }
    printf("drivers com erro ao avaliar: %d de %d\n", derr, s.rig.driver_count);
    blend_import_free(&imp);
    scene_clear(&s);
    return 0;
}

static int bench_blend_import(const char* path) {
    for (int run = 0; run < 3; run++) {
        Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = false;
        char err[256] = "";
        double t0 = tl_time_seconds();
        bool ok = blend_import_file(&s, path, &opt, &imp, err, sizeof err);
        double t = tl_time_seconds() - t0;
        if (!ok) {
            printf("erro: %s\n", err);
            return 1;
        }
        printf("%s: %.3f s (leitura %.3f s, conversão %.3f s), %d objetos, %d malhas, %llu triângulos\n", path, t, imp.t_read,
               imp.t_build, imp.objects, imp.meshes, (unsigned long long)imp.triangles);
        blend_import_free(&imp);
        scene_clear(&s);
    }
    return 0;
}
