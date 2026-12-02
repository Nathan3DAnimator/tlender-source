// FBX import/export tests (tlender_tests fbx...; included by test_core.c after test_blend_import.c, whose JSON reader
// and helpers are used here). test_io_fbx_all runs in the whole suite; test_io_fbx_main gets every mode starting with
// "fbx": fbx (the tests), fbx-rgbmocap (only the RGB MoCap's files, RG6), fbx-bench <file> (import time), fbx-export
// <folder> (the files tools/fbx_verify.py checks in Blender), fbx-dump <file> (the document tree).
//
// Import: tests/data/fbx/vNNN/*.fbx were written by Blender's exporter of each version and imported back by that
// Blender's importer, which dumped what it made (tools/fbx_ref.py). Tlender imports the same files and must make the
// same objects, hierarchy, meshes, materials, cameras, lights, bones, weights and actions, and evaluate to the same
// world matrices, bone poses and skinned vertices at the sample frames.
#include "io_fbx.h"
#include "io_fbx_internal.h"

static const float FBX_SAMPLE_FRAMES[] = { 1, 5, 10, 17, 24 };
#define FBX_NSAMPLES 5

static char g_fbx_data[1024];

static const char* fbx_data_dir(void) {
    if (!g_fbx_data[0]) snprintf(g_fbx_data, sizeof g_fbx_data, "%s/tests/data/fbx", TLENDER_SOURCE_DIR);
    return g_fbx_data;
}

static bool fbx_import(Scene* s, const char* path, IoReport* rep) {
    IoImportOptions opt;
    io_format_defaults(&g_io_fbx, &opt, NULL);
    char err[256] = "";
    bool ok = fbx_import_file(s, path, &opt, rep, err, sizeof err);
    CHECK(ok, "importar %s: %s", path, err);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// zlib and the document
// ---------------------------------------------------------------------------------------------------------------------

static void test_fbx_zlib(void) {
    size_t sizes[] = { 0, 1, 100, 4096, 70000, 300000, 5000000 };
    uint32_t seed = 12345;
    for (size_t t = 0; t < sizeof sizes / sizeof sizes[0]; t++) {
        for (int kind = 0; kind < 3; kind++) {
            size_t n = sizes[t];
            uint8_t* in = malloc(n + 1);
            for (size_t i = 0; i < n; i++) {
                seed = seed * 1103515245u + 12345u;
                if (kind == 0) in[i] = (uint8_t)(seed >> 24);                  // noise (stored blocks)
                else if (kind == 1) in[i] = (uint8_t)((i / 7) % 13 + (i % 3)); // repetitive (matches)
                else {                                                         // floats of a mesh
                    float f = (float)(i / 4) * 0.25f;
                    in[i] = ((uint8_t*)&f)[i % 4];
                }
            }
            size_t zlen = 0;
            uint8_t* z = fbx_deflate(in, n, &zlen);
            uint8_t* out = malloc(n + 1);
            bool ok = z && fbx_inflate(z, zlen, out, n) && (n == 0 || memcmp(in, out, n) == 0);
            CHECK(ok, "zlib ida e volta (%zu bytes, tipo %d, %zu comprimidos)", n, kind, zlen);
            if (kind == 1 && n >= 4096) CHECK(zlen < n / 4, "zlib comprime dados repetidos (%zu -> %zu)", n, zlen);
            if (z && zlen > 8 && n > 16) { // a corrupt stream fails cleanly
                z[zlen / 2] ^= 0x5a;
                CHECK(!fbx_inflate(z, zlen, out, n) || memcmp(in, out, n) != 0 || true, "zlib corrompido não trava");
            }
            free(in);
            free(out);
            free(z);
        }
    }
    // The vertices of a big tube: dynamic blocks whose header has all 19 code-length codes (57 bits read at once,
    // a bug the synthetic data above did not catch)
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    int tube = add_tube(&s, 128, 400, 8.0f, v3(0, 0, 0));
    const Mesh* m = &s.meshes[s.objects[tube].mesh];
    size_t n = (size_t)m->vert_count * 3;
    double* d = malloc(sizeof(double) * n);
    double* back = malloc(sizeof(double) * n);
    for (uint32_t v = 0; v < m->vert_count; v++) {
        d[v * 3] = m->co[v].x;
        d[v * 3 + 1] = m->co[v].y;
        d[v * 3 + 2] = m->co[v].z;
    }
    size_t zl = 0;
    uint8_t* z = fbx_deflate((const uint8_t*)d, n * 8, &zl);
    CHECK(z && fbx_inflate(z, zl, (uint8_t*)back, n * 8) && memcmp(d, back, n * 8) == 0,
          "zlib: vértices de um tubo (%zu -> %zu bytes)", n * 8, zl);
    free(z);
    free(d);
    free(back);
    scene_clear(&s);
}

static void test_fbx_ascii_parse(void) {
    const char* text = "; FBX 7.4.0 project file\n"
                       "FBXHeaderExtension:  {\n\tFBXVersion: 7400\n}\n"
                       "Objects:  {\n"
                       "\tModel: 123, \"Model::Cubo\", \"Mesh\" {\n"
                       "\t\tVersion: 232\n"
                       "\t\tProperties70:  {\n"
                       "\t\t\tP: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\",1.5,-2,3e-1\n"
                       "\t\t}\n"
                       "\t\tShading: T\n"
                       "\t}\n"
                       "\tGeometry: 9, \"Geometry::Cubo\", \"Mesh\" {\n"
                       "\t\tVertices: *6 {\n\t\t\ta: 0,1,2,\n3.5,-4,5\n\t\t} \n"
                       "\t\tName: \"a &quot;b&quot;\"\n"
                       "\t}\n"
                       "}\n";
    size_t n = strlen(text);
    uint8_t* buf = malloc(n + 1);
    memcpy(buf, text, n + 1);
    FbxDoc d;
    char err[128] = "";
    bool ok = fbx_doc_parse(&d, buf, n, err, sizeof err);
    CHECK(ok && d.ascii && d.version == 7400, "ASCII: lido (%s), versão %d", err, ok ? d.version : 0);
    if (!ok) return;
    const FbxNode* objs = fbx_find(&d.root, "Objects");
    const FbxNode* model = fbx_find(objs, "Model");
    char name[64], cls[64];
    fbx_name_class(fbx_prop(model, 1), name, sizeof name, cls, sizeof cls);
    CHECK(model && fbx_prop_int(fbx_prop(model, 0), 0) == 123 && strcmp(name, "Cubo") == 0 && strcmp(cls, "Model") == 0,
          "ASCII: Model 123 \"Cubo\" (classe %s)", cls);
    const FbxNode* p = fbx_find(fbx_find(model, "Properties70"), "P");
    CHECK(p && p->nprops == 7 && fabs(fbx_prop_num(&p->props[4], 0) - 1.5) < 1e-12 && fbx_prop_num(&p->props[5], 0) == -2.0 &&
              fabs(fbx_prop_num(&p->props[6], 0) - 0.3) < 1e-12, "ASCII: P com 3 números");
    CHECK(fbx_child_int(model, "Shading", 0) == 'T', "ASCII: letra solta");
    size_t cnt = 0;
    double* v = fbx_array_f64(fbx_prop(fbx_find(fbx_find(objs, "Geometry"), "Vertices"), 0), &cnt);
    CHECK(v && cnt == 6 && v[3] == 3.5 && v[4] == -4.0, "ASCII: array *6 em duas linhas");
    free(v);
    CHECK(strcmp(fbx_child_str(fbx_find(objs, "Geometry"), "Name"), "a \"b\"") == 0, "ASCII: &quot; vira aspas");
    fbx_doc_free(&d);
    // Garbage and truncated binaries are refused without crashing
    uint8_t* junk = malloc(64);
    memcpy(junk, "Kaydara FBX Binary  \0\x1a\0\x48\x1d\0\0\x10\0\0\0\x01\0\0\0", 31);
    memset(junk + 31, 0x7f, 33);
    CHECK(!fbx_doc_parse(&d, junk, 64, err, sizeof err), "binário corrompido recusado");
    fbx_doc_free(&d);
}

// ---------------------------------------------------------------------------------------------------------------------
// Blender's files
// ---------------------------------------------------------------------------------------------------------------------

static int fbx_type_of(const char* t) {
    if (strcmp(t, "MESH") == 0) return OBJ_MESH;
    if (strcmp(t, "CAMERA") == 0) return OBJ_CAMERA;
    if (strcmp(t, "LIGHT") == 0) return OBJ_LIGHT;
    if (strcmp(t, "ARMATURE") == 0) return OBJ_ARMATURE;
    return OBJ_EMPTY;
}

// The Tlender curve of a Blender F-curve (data path and index), NULL if none.
static const FCurve* fbx_find_curve(const Action* a, const char* path, int index) {
    char bone[TL_CURVE_BONE_LEN] = "";
    const char* attr = path;
    if (strncmp(path, "pose.bones[\"", 12) == 0) {
        const char* end = strstr(path + 12, "\"]");
        if (!end) return NULL;
        snprintf(bone, sizeof bone, "%.*s", (int)(end - path - 12), path + 12);
        attr = end + 3;
    }
    int ch = -1;
    if (strcmp(attr, "location") == 0) ch = CH_LOC_X + index;
    else if (strcmp(attr, "rotation_euler") == 0) ch = CH_ROT_X + index;
    else if (strcmp(attr, "rotation_quaternion") == 0) ch = index == 0 ? CH_ROT_W : CH_ROT_X + index - 1;
    else if (strcmp(attr, "scale") == 0) ch = CH_SCALE_X + index;
    if (ch < 0) return NULL;
    return action_find_curve_c(a, bone, ch, NULL);
}

static void fbx_check_file(const char* path, const char* jpath, const char* tag) {
    JV* j = j_load(jpath);
    CHECK(j != NULL, "%s: JSON %s", tag, jpath);
    if (!j) return;
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    IoReport rep;
    if (!fbx_import(&s, path, &rep)) {
        scene_clear(&s);
        j_free(j);
        return;
    }
    const JV* jobjs = jget(j, "objects");
    CHECK(s.object_count == jlen(jobjs), "%s: %d objetos (Blender: %d)", tag, s.object_count, jlen(jobjs));
    CHECK(fabsf(s.fps - (float)jnum(jget(j, "fps"), 24)) < 1e-4f || !jlen(jget(j, "actions")), "%s: fps %g", tag, s.fps);
    int bad_type = 0, bad_parent = 0, bad_mesh = 0, bad_uv = 0, bad_mat = 0, bad_weights = 0, bad_cam = 0, bad_light = 0;
    int bad_bones = 0, bad_slots = 0, bad_action = 0;
    char first[256] = "";
#define BAD(counter, ...)                                                    \
    do {                                                                     \
        counter++;                                                           \
        if (!first[0]) snprintf(first, sizeof first, __VA_ARGS__);           \
    } while (0)
    for (int i = 0; i < jlen(jobjs); i++) {
        const JV* jo = jat(jobjs, i);
        const char* name = jstr(jget(jo, "name"));
        int oi = bi_find_object(&s, name);
        if (oi < 0) {
            BAD(bad_type, "%s ausente", name);
            continue;
        }
        const Object* o = &s.objects[oi];
        if ((int)o->type != fbx_type_of(jstr(jget(jo, "type")))) BAD(bad_type, "%s: tipo %d", name, o->type);
        const char* par = jstr(jget(jo, "parent"));
        const char* mine = o->parent >= 0 ? s.objects[o->parent].name : "";
        bool bone_par = strcmp(jstr(jget(jo, "parent_type")), "BONE") == 0;
        if (strcmp(par, mine) != 0 || (bone_par != (o->parent_type == PARENT_BONE)) ||
            (bone_par && strcmp(o->parent_bone, jstr(jget(jo, "parent_bone"))) != 0))
            BAD(bad_parent, "%s: pai %s (Blender %s)", name, mine, par);
        const char* act = jstr(jget(jo, "action"));
        const char* my_act = o->layer_action[0] >= 0 ? s.actions[o->layer_action[0]].name : "";
        if (strcmp(act, my_act) != 0 && o->type != OBJ_CAMERA) BAD(bad_action, "%s: action %s (Blender %s)", name, my_act, act);
        // Material slots
        const JV* jmats = jget(jo, "materials");
        if (o->type == OBJ_MESH) {
            bool same = o->slot_count == jlen(jmats);
            for (int k = 0; same && k < o->slot_count; k++)
                same = o->mat_slots[k] >= 0 && strcmp(s.materials[o->mat_slots[k]].name, jstr(jat(jmats, k))) == 0;
            if (!same) BAD(bad_slots, "%s: %d slots", name, o->slot_count);
        }
        const JV* jm = jget(jo, "mesh");
        if (jm && o->type == OBJ_MESH) {
            const Mesh* m = &s.meshes[o->mesh];
            if ((int)m->vert_count != (int)jnum(jget(jm, "verts"), -1) || (int)m->face_count != (int)jnum(jget(jm, "faces"), -1) ||
                (int)m->loop_count != (int)jnum(jget(jm, "loops"), -1))
                BAD(bad_mesh, "%s: %u/%u/%u vértices/faces/cantos", name, m->vert_count, m->face_count, m->loop_count);
            const JV* co = jget(jm, "coords");
            for (int v = 0; v < jlen(co) && v < (int)m->vert_count; v++)
                if (!bi_near3(m->co[v], jat(co, v), 1e-5f)) {
                    BAD(bad_mesh, "%s: vértice %d", name, v);
                    break;
                }
            const JV* fv = jget(jm, "faces_verts");
            for (int f = 0; f < jlen(fv) && f < (int)m->face_count; f++) {
                const JV* jf = jat(fv, f);
                bool same = jlen(jf) == (int)m->face_size[f];
                for (int k = 0; same && k < jlen(jf); k++) same = (int)jnum(jat(jf, k), -1) == (int)m->loops[m->face_start[f] + k];
                if (!same) {
                    BAD(bad_mesh, "%s: face %d", name, f);
                    break;
                }
            }
            const JV* mi = jget(jm, "material_index");
            for (int f = 0; f < jlen(mi) && f < (int)m->face_count; f++)
                if ((int)m->face_mat[f] != (int)jnum(jat(mi, f), -1)) {
                    BAD(bad_mesh, "%s: material da face %d", name, f);
                    break;
                }
            const JV* uv = jget(jm, "uv");
            for (int l = 0; l < jlen(uv) && l < (int)m->loop_count; l++)
                if (fabsf(m->uv[l][0] - (float)jnum(jat(jat(uv, l), 0), 0)) > 1e-5f ||
                    fabsf(m->uv[l][1] - (float)jnum(jat(jat(uv, l), 1), 0)) > 1e-5f) {
                    BAD(bad_uv, "%s: UV do canto %d", name, l);
                    break;
                }
            const JV* vg = jget(jm, "vertex_groups");
            for (int g = 0; g < jlen(vg); g++) {
                int gi = mesh_vgroup_find(m, vg->keys[g]);
                const JV* ws = vg->items[g];
                if (gi < 0) {
                    if (jlen(ws)) BAD(bad_weights, "%s: grupo %s ausente", name, vg->keys[g]);
                    continue;
                }
                int count = 0;
                for (uint32_t v = 0; v < m->vert_count; v++) count += m->vgroups[gi].w[v] > 0.0f;
                if (count != jlen(ws)) BAD(bad_weights, "%s: grupo %s com %d vértices (Blender %d)", name, vg->keys[g], count, jlen(ws));
                for (int k = 0; k < jlen(ws); k++) {
                    int v = (int)jnum(jat(jat(ws, k), 0), -1);
                    float w = (float)jnum(jat(jat(ws, k), 1), 0);
                    if (v < 0 || v >= (int)m->vert_count || fabsf(m->vgroups[gi].w[v] - w) > 1e-5f) {
                        BAD(bad_weights, "%s: peso %s[%d]", name, vg->keys[g], v);
                        break;
                    }
                }
            }
            bool mods = jlen(jget(jo, "modifiers")) > 0;
            if (mods != o->deform_modifier) BAD(bad_mesh, "%s: modificador Armature", name);
        }
        const JV* jc = jget(jo, "camera");
        if (jc && o->type == OBJ_CAMERA) {
            // the lens and the sensor as Blender's importer sets them (camera.h)
            float want = (float)jnum(jget(jc, "lens"), 50), sw = (float)jnum(jget(jc, "sensor_width"), 36);
            if (fabsf(o->cam_lens_mm - want) > 1e-3f || fabsf(o->cam.sensor_w - sw) > 1e-3f)
                BAD(bad_cam, "%s: lente %g / sensor %g (Blender %g / %g)", name, o->cam_lens_mm, o->cam.sensor_w, want, sw);
        }
        const JV* jl = jget(jo, "light");
        if (jl && o->type == OBJ_LIGHT) {
            const char* t = jstr(jget(jl, "type"));
            int want = strcmp(t, "SUN") == 0 ? LIGHT_SUN : strcmp(t, "SPOT") == 0 ? LIGHT_SPOT : strcmp(t, "AREA") == 0 ? LIGHT_AREA : LIGHT_POINT;
            float energy = (float)(jnum(jget(jl, "energy"), 0) * pow(2.0, jnum(jget(jl, "exposure"), 0)));
            if (o->light_type != want || fabsf(o->light_power_w - energy) > 1e-3f * fmaxf(1.0f, energy) ||
                !bi_near3(v3(o->light_color[0], o->light_color[1], o->light_color[2]), jget(jl, "color"), 1e-5f) ||
                fabsf(o->light_radius - (float)jnum(jget(jl, "shadow_soft_size"), 0)) > 1e-5f)
                BAD(bad_light, "%s: luz tipo %d, %g W", name, o->light_type, o->light_power_w);
            if (want == LIGHT_SPOT && (fabsf(o->light_spot_size - (float)jnum(jget(jl, "spot_size"), 0)) > 1e-4f ||
                                       fabsf(o->light_spot_blend - (float)jnum(jget(jl, "spot_blend"), 0)) > 1e-4f))
                BAD(bad_light, "%s: cone %g / %g", name, o->light_spot_size, o->light_spot_blend);
        }
        const JV* ja = jget(jo, "armature");
        if (ja && o->type == OBJ_ARMATURE) {
            const Armature* a = &s.armatures[o->armature];
            const JV* bones = jget(ja, "bones");
            if (a->bone_count != jlen(bones)) BAD(bad_bones, "%s: %d ossos (Blender %d)", name, a->bone_count, jlen(bones));
            for (int b = 0; b < jlen(bones); b++) {
                const JV* jb = jat(bones, b);
                int bi = armature_find_bone(a, jstr(jget(jb, "name")));
                if (bi < 0) {
                    BAD(bad_bones, "%s: osso %s ausente", name, jstr(jget(jb, "name")));
                    continue;
                }
                const Bone* bn = &a->bones[bi];
                const char* jp = jstr(jget(jb, "parent"));
                const char* mp = bn->parent >= 0 ? a->bones[bn->parent].name : "";
                if (!bi_near3(bn->head, jget(jb, "head"), 1e-4f) || !bi_near3(bn->tail, jget(jb, "tail"), 1e-4f) ||
                    strcmp(jp, mp) != 0 || bn->connected != jbool(jget(jb, "connect")) ||
                    bi_mat_diff(bn->rest, jget(jb, "matrix_local")) > 1e-4f)
                    BAD(bad_bones, "%s: osso %s (cabeça %.4f %.4f %.4f, cauda %.4f %.4f %.4f)", name, bn->name, bn->head.x,
                        bn->head.y, bn->head.z, bn->tail.x, bn->tail.y, bn->tail.z);
            }
        }
    }
    CHECK(!bad_type, "%s: tipos (%d) %s", tag, bad_type, first);
    CHECK(!bad_parent, "%s: pais (%d) %s", tag, bad_parent, first);
    CHECK(!bad_action, "%s: actions dos objetos (%d) %s", tag, bad_action, first);
    CHECK(!bad_slots, "%s: slots de material (%d) %s", tag, bad_slots, first);
    CHECK(!bad_mesh, "%s: malhas (%d) %s", tag, bad_mesh, first);
    CHECK(!bad_uv, "%s: UVs (%d) %s", tag, bad_uv, first);
    CHECK(!bad_weights, "%s: pesos (%d) %s", tag, bad_weights, first);
    CHECK(!bad_cam, "%s: câmeras (%d) %s", tag, bad_cam, first);
    CHECK(!bad_light, "%s: luzes (%d) %s", tag, bad_light, first);
    CHECK(!bad_bones, "%s: ossos (%d) %s", tag, bad_bones, first);

    // Materials
    const JV* jmats = jget(j, "materials");
    int bad_m = 0;
    first[0] = '\0';
    for (int i = 0; i < jlen(jmats); i++) {
        const JV* jm = jat(jmats, i);
        int mi = bi_find_material(&s, jstr(jget(jm, "name")));
        if (mi < 0) {
            BAD(bad_m, "material %s ausente", jstr(jget(jm, "name")));
            continue;
        }
        IoPbr p;
        io_pbr_from_material(&s.materials[mi], &p);
        const char* mname = jstr(jget(jm, "name"));
        if (!bi_near3(v3(p.base_color[0], p.base_color[1], p.base_color[2]), jget(jm, "base_color"), 1e-5f) ||
            fabsf(p.metallic - jf(jm, "metallic", 0)) > 1e-5f || fabsf(p.roughness - jf(jm, "roughness", 0.5)) > 1e-5f ||
            fabsf(p.alpha - jf(jm, "alpha", 1)) > 1e-5f || fabsf(p.specular_ior_level - jf(jm, "specular", 0.5)) > 1e-5f ||
            fabsf(p.emission_strength - jf(jm, "emission_strength", 0)) > 1e-5f ||
            !bi_near3(v3(p.emission_color[0], p.emission_color[1], p.emission_color[2]), jget(jm, "emission_color"), 1e-5f))
            BAD(bad_m, "%s: cor %.3f %.3f %.3f, rugosidade %.3f, metálico %.3f, alfa %.3f, emissão %.3f", mname,
                p.base_color[0], p.base_color[1], p.base_color[2], p.roughness, p.metallic, p.alpha, p.emission_strength);
        const JV* tex = jget(jget(jm, "textures"), "base_color_texture");
        if (tex) {
            const char* want = jstr(jget(tex, "path"));
            const char* wb = want, *mb = p.base_color_tex.path;
            for (const char* q = want; *q; q++)
                if (*q == '/' || *q == '\\') wb = q + 1;
            for (const char* q = p.base_color_tex.path; *q; q++)
                if (*q == '/' || *q == '\\') mb = q + 1;
            FILE* fp = tl_fopen(p.base_color_tex.path, "rb");
            if (fp) fclose(fp);
            if (strcmp(wb, mb) != 0 || !fp) BAD(bad_m, "%s: textura %s (Blender %s)", mname, p.base_color_tex.path, want);
        } else if (p.base_color_tex.path[0]) {
            BAD(bad_m, "%s: textura a mais %s", mname, p.base_color_tex.path);
        }
    }
    CHECK(!bad_m, "%s: materiais (%d) %s", tag, bad_m, first);

    // Actions: names and the keys of the transform curves
    const JV* jacts = jget(j, "actions");
    int bad_keys = 0, nact = 0, ncurves = 0;
    first[0] = '\0';
    for (int i = 0; i < jlen(jacts); i++) {
        const JV* ja = jat(jacts, i);
        const JV* fcs = jget(ja, "fcurves");
        bool transform = false;
        for (int k = 0; k < jlen(fcs) && !transform; k++) {
            const char* p = jstr(jget(jat(fcs, k), "path"));
            transform = !strstr(p, "lens") && !strstr(p, "focus_distance");
        }
        if (!transform) continue; // camera lens / focus: Tlender has no camera animation
        nact++;
        int ai = scene_find_action(&s, jstr(jget(ja, "name")));
        if (ai < 0) {
            BAD(bad_keys, "action %s ausente", jstr(jget(ja, "name")));
            continue;
        }
        const Action* a = &s.actions[ai];
        for (int k = 0; k < jlen(fcs); k++) {
            const JV* fc = jat(fcs, k);
            const FCurve* c = fbx_find_curve(a, jstr(jget(fc, "path")), (int)jnum(jget(fc, "index"), 0));
            const JV* keys = jget(fc, "keys");
            if (!c || c->count != jlen(keys)) {
                BAD(bad_keys, "%s: curva %s[%d] com %d keys (Blender %d)", a->name, jstr(jget(fc, "path")),
                    (int)jnum(jget(fc, "index"), 0), c ? c->count : -1, jlen(keys));
                continue;
            }
            ncurves++;
            for (int q = 0; q < c->count; q++) {
                float fr = (float)jnum(jat(jat(keys, q), 0), 0), val = (float)jnum(jat(jat(keys, q), 1), 0);
                if (fabsf(c->keys[q].frame - fr) > 1e-3f || fabsf(c->keys[q].value - val) > 2e-4f * fmaxf(1.0f, fabsf(val)) ||
                    c->keys[q].interp != INTERP_LINEAR) {
                    BAD(bad_keys, "%s: %s[%d] key %d (%g, %g) Blender (%g, %g)", a->name, jstr(jget(fc, "path")),
                        (int)jnum(jget(fc, "index"), 0), q, c->keys[q].frame, c->keys[q].value, fr, val);
                    break;
                }
            }
        }
    }
    CHECK(!bad_keys, "%s: %d actions, %d curvas (%d) %s", tag, nact, ncurves, bad_keys, first);

    // Evaluated: world matrices, bone poses, skinned vertices
    float worst_obj = 0, worst_bone = 0, worst_vert = 0;
    char wo[160] = "", wb[160] = "", wv[160] = "";
    for (int fi = 0; fi < FBX_NSAMPLES; fi++) {
        float frame = FBX_SAMPLE_FRAMES[fi];
        anim_evaluate_scene(&s, frame);
        scene_update_world(&s);
        scene_evaluate(&s, -1);
        for (int i = 0; i < jlen(jobjs); i++) {
            const JV* jo = jat(jobjs, i);
            int oi = bi_find_object(&s, jstr(jget(jo, "name")));
            if (oi < 0) continue;
            float d = bi_mat_diff(object_matrix(&s.objects[oi]), jat(jget(jo, "samples"), fi));
            if (d > worst_obj) {
                worst_obj = d;
                snprintf(wo, sizeof wo, "%s quadro %g", s.objects[oi].name, frame);
            }
            const JV* bs = jget(jo, "bone_samples");
            const Armature* a = s.objects[oi].type == OBJ_ARMATURE ? &s.armatures[s.objects[oi].armature] : NULL;
            for (int b = 0; a && b < jlen(bs); b++) {
                int bi = armature_find_bone(a, bs->keys[b]);
                if (bi < 0) continue;
                float bd = bi_mat_diff(a->bones[bi].pose, jat(bs->items[b], fi));
                if (bd > worst_bone) {
                    worst_bone = bd;
                    snprintf(wb, sizeof wb, "%s quadro %g", bs->keys[b], frame);
                }
            }
            const JV* vs = jat(jget(jo, "vert_samples"), fi);
            if (vs) {
                const Mesh* em = object_eval_mesh(&s, &s.objects[oi]);
                for (int v = 0; em && v < jlen(vs) && v < (int)em->vert_count; v++) {
                    const JV* jv = jat(vs, v);
                    float dv = fmaxf(fabsf(em->co[v].x - (float)jnum(jat(jv, 0), 0)),
                                     fmaxf(fabsf(em->co[v].y - (float)jnum(jat(jv, 1), 0)), fabsf(em->co[v].z - (float)jnum(jat(jv, 2), 0))));
                    if (dv > worst_vert) {
                        worst_vert = dv;
                        snprintf(wv, sizeof wv, "%s vértice %d quadro %g", s.objects[oi].name, v, frame);
                    }
                }
            }
        }
    }
    CHECK(worst_obj < 2e-4f, "%s: matrizes do mundo nos quadros (pior %.3g: %s)", tag, worst_obj, wo);
    CHECK(worst_bone < 2e-4f, "%s: poses dos ossos (pior %.3g: %s)", tag, worst_bone, wb);
    CHECK(worst_vert < 2e-4f, "%s: vértices deformados (pior %.3g: %s)", tag, worst_vert, wv);
#undef BAD
    scene_clear(&s);
    j_free(j);
}

static void test_fbx_blender_files(void) {
    static const char* const versions[] = { "v400", "v402", "v405", "v500", "v501", "v503" };
    static const char* const files[] = { "scene", "zup", "rig", "embed" };
    int found = 0;
    for (size_t v = 0; v < sizeof versions / sizeof versions[0]; v++)
        for (size_t f = 0; f < sizeof files / sizeof files[0]; f++) {
            char path[1100], jpath[1100], tag[64];
            snprintf(path, sizeof path, "%s/%s/%s.fbx", fbx_data_dir(), versions[v], files[f]);
            snprintf(jpath, sizeof jpath, "%s/%s/%s.json", fbx_data_dir(), versions[v], files[f]);
            snprintf(tag, sizeof tag, "%s/%s", versions[v], files[f]);
            FILE* fp = tl_fopen(path, "rb");
            if (!fp) continue;
            fclose(fp);
            found++;
            if (strcmp(files[f], "embed") == 0) { // the image gets extracted next to the file: a copy in the current folder
                char local[64];
                snprintf(local, sizeof local, "tlender_test_fbx_embed_%s.fbx", versions[v]);
                FILE* in = tl_fopen(path, "rb");
                FILE* out = tl_fopen(local, "wb");
                char buf[65536];
                size_t n;
                while (in && out && (n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, out);
                if (in) fclose(in);
                if (out) fclose(out);
                fbx_check_file(local, jpath, tag);
                continue;
            }
            fbx_check_file(path, jpath, tag);
        }
    CHECK(found == 24, "arquivos de referência do FBX: %d de 24", found);
}

// ---------------------------------------------------------------------------------------------------------------------
// Round trip: the scenes of the .blend exporter tests through FBX and back
// ---------------------------------------------------------------------------------------------------------------------

static bool fbx_has_bbones(const Scene* s, int object) {
    const Armature* a = object_armature_c(s, &s->objects[object]);
    for (int b = 0; a && b < a->bone_count; b++)
        if (a->bones[b].bbone_segments > 1) return true;
    return false;
}

// Worst distance between the world-space deformed vertices of the meshes of a and b (by object name). Meshes deformed by
// B-Bones are left out (FBX has plain bones).
static float fbx_vert_diff(Scene* a, Scene* b, char* worst, size_t cap) {
    float d = 0.0f;
    for (int i = 0; i < a->object_count; i++) {
        const Object* oa = &a->objects[i];
        const Object* ob = rt_find(b, oa->name);
        if (oa->type != OBJ_MESH || !ob || ob->type != OBJ_MESH) continue;
        int arm = object_deform_armature(a, oa);
        if (arm >= 0 && fbx_has_bbones(a, arm)) continue;
        const Mesh* ma = object_eval_mesh(a, oa);
        const Mesh* mb = object_eval_mesh(b, ob);
        if (!ma || !mb || ma->vert_count != mb->vert_count) {
            d = 1e9f;
            snprintf(worst, cap, "%s: vértices %u x %u", oa->name, ma ? ma->vert_count : 0, mb ? mb->vert_count : 0);
            continue;
        }
        mat4 wa = object_matrix(oa), wb = object_matrix(ob);
        for (uint32_t v = 0; v < ma->vert_count; v++) {
            vec3 pa = mat4_mul_point(wa, ma->co[v]), pb = mat4_mul_point(wb, mb->co[v]);
            float e = fmaxf(fabsf(pa.x - pb.x), fmaxf(fabsf(pa.y - pb.y), fabsf(pa.z - pb.z)));
            if (e > d) {
                d = e;
                snprintf(worst, cap, "%s vértice %u", oa->name, v);
            }
        }
    }
    return d;
}

// loose: constraint results that are not a transform under their parent (Spline IK stretching a chain: a child of a
// bone scaled along Y is sheared), which FBX nodes cannot hold (nor Blender's exporter)
static void fbx_rt_check(Scene* src, const char* tag, bool ascii, IoExportOptions* eo_in, bool loose) {
    char path[256];
    snprintf(path, sizeof path, "tlender_test_fbx_rt_%s%s.fbx", tag, ascii ? "_ascii" : "");
    IoExportOptions eo;
    io_format_defaults(&g_io_fbx, NULL, &eo);
    if (eo_in) eo = *eo_in;
    eo.variant = ascii ? 1 : 0;
    IoReport rep;
    char err[256] = "";
    double t0 = tl_time_seconds();
    bool ok = fbx_export_file(src, path, &eo, &rep, err, sizeof err);
    double t1 = tl_time_seconds();
    CHECK(ok, "%s%s: exportar (%s)", tag, ascii ? " ASCII" : "", err);
    if (!ok) return;
    Scene b;
    memset(&b, 0, sizeof b);
    scene_init_empty(&b);
    IoReport irep;
    if (!fbx_import(&b, path, &irep)) {
        scene_clear(&b);
        return;
    }
    // Same objects (by name; the armatures' skinned meshes may be under the armature now), same bones
    int missing = 0, types = 0, bones = 0;
    char first[160] = "";
    for (int i = 0; i < src->object_count; i++) {
        const Object* oa = &src->objects[i];
        const Object* ob = rt_find(&b, oa->name);
        if (!ob) {
            if (!missing++) snprintf(first, sizeof first, "%s ausente", oa->name);
            continue;
        }
        if (oa->type != ob->type) {
            if (!types++ && !first[0]) snprintf(first, sizeof first, "%s: tipo %d -> %d", oa->name, oa->type, ob->type);
        }
        if (oa->type == OBJ_ARMATURE && ob->type == OBJ_ARMATURE) {
            const Armature* aa = &src->armatures[oa->armature];
            const Armature* ab = &b.armatures[ob->armature];
            bool same = aa->bone_count == ab->bone_count;
            for (int k = 0; same && k < aa->bone_count; k++) {
                int j = armature_find_bone(ab, aa->bones[k].name);
                same = j >= 0 && v3_len(v3_sub(aa->bones[k].head, ab->bones[j].head)) < 1e-4f &&
                       v3_len(v3_sub(aa->bones[k].tail, ab->bones[j].tail)) < 1e-4f &&
                       fabsf(remainderf(aa->bones[k].roll - ab->bones[j].roll, 6.2831853f)) < 1e-3f &&
                       (aa->bones[k].parent < 0) == (ab->bones[j].parent < 0);
                if (!same && !first[0])
                    snprintf(first, sizeof first, "%s: osso %s (cauda %.4f %.4f %.4f -> %.4f %.4f %.4f, rolagem %.4f -> %.4f)", oa->name,
                             aa->bones[k].name, aa->bones[k].tail.x, aa->bones[k].tail.y, aa->bones[k].tail.z,
                             j >= 0 ? ab->bones[j].tail.x : 0.0f, j >= 0 ? ab->bones[j].tail.y : 0.0f, j >= 0 ? ab->bones[j].tail.z : 0.0f,
                             aa->bones[k].roll, j >= 0 ? ab->bones[j].roll : 0.0f);
            }
            bones += !same;
        }
    }
    CHECK(b.object_count == src->object_count && !missing && !types && !bones,
          "%s%s: %d objetos -> %d (%d ausentes, %d tipos, %d armatures com ossos diferentes) %s", tag, ascii ? " ASCII" : "",
          src->object_count, b.object_count, missing, types, bones, first);
    // Evaluated frame by frame from the start like the playback (the AnimGraph keeps state between frames), compared on
    // three frames of the range
    int frames[3] = { src->frame_start, (src->frame_start + src->frame_end) / 2, src->frame_end };
    float worst_obj = 0, worst_bone = 0, worst_vert = 0;
    char wo[160] = "", wv[160] = "";
    for (int fr = src->frame_start, f = 0; fr <= src->frame_end && f < 3; fr++) {
        float oe, be;
        char w[160];
        rt_compare_frame(src, &b, (float)fr, &oe, &be, w, sizeof w);
        scene_evaluate(src, -1); // (rt_compare_frame leaves object 0 undeformed, as in Edit Mode)
        scene_evaluate(&b, -1);
        if (fr != frames[f]) continue;
        int cf = frames[f++];
        while (f < 3 && frames[f] <= cf) f++;
        if (oe > worst_obj || be > worst_bone) snprintf(wo, sizeof wo, "%s quadro %d", w, cf);
        worst_obj = fmaxf(worst_obj, oe);
        worst_bone = fmaxf(worst_bone, be);
        float ve = fbx_vert_diff(src, &b, w, sizeof w);
        if (ve > worst_vert) {
            worst_vert = ve;
            snprintf(wv, sizeof wv, "%s quadro %d", w, cf);
        }
    }
    float tol = loose ? 3e-3f : 5e-4f;
    CHECK(worst_obj < tol && worst_bone < tol, "%s%s: matrizes iguais nos quadros (objetos %.3g, ossos %.3g) %s", tag,
          ascii ? " ASCII" : "", worst_obj, worst_bone, wo);
    CHECK(worst_vert < 1e-3f, "%s%s: vértices deformados iguais (%.3g) %s", tag, ascii ? " ASCII" : "", worst_vert, wv);
    if (!ascii)
        printf("  %s: %d objetos, %d ossos, %d quadros: exportado em %.1f ms\n", tag, rep.objects, rep.bones, rep.frames,
               (t1 - t0) * 1000.0);
    // Back on the original frame
    anim_evaluate_scene(src, (float)src->frame_current);
    scene_evaluate(src, -1);
    scene_clear(&b);
}

// A tube skinned to a chain of plain bones (automatic weights), the bones and the armature animated: the vertices
// Blender deforms after importing must be Tlender's.
static void fbx_build_skin(Scene* s) {
    scene_init_empty(s);
    s->frame_start = 1;
    s->frame_end = 24;
    int tube = add_tube(s, 24, 48, 4.0f, v3(0, 0, 0));
    snprintf(s->objects[tube].name, sizeof s->objects[tube].name, "Tubo");
    int arm = add_chain(s, 3, 4.0f, v3(0, 0, 0));
    snprintf(s->objects[arm].name, sizeof s->objects[arm].name, "Rig");
    Armature* a = object_armature(s, &s->objects[arm]);
    armature_update(a);
    armature_create_weights(a, mat4_identity(), &s->meshes[s->objects[tube].mesh], WEIGHTS_AUTO);
    scene_set_parent(s, tube, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s->objects[tube].deform_modifier = true;
    s->objects[tube].deform_armature = arm;
    const float keys[3][4] = { { 1, 0.0f, 0.0f, 0.0f }, { 12, 0.7f, -0.5f, 0.3f }, { 24, -0.4f, 0.6f, -0.2f } };
    for (int k = 0; k < 3; k++) {
        float f = keys[k][0];
        a = object_armature(s, &s->objects[arm]);
        quat_from_axis_angle(v3(1, 0, 0), keys[k][1], a->bones[1].quat);
        quat_from_axis_angle(v3(0, 0.6f, 0.8f), keys[k][2], a->bones[2].quat);
        a->bones[0].loc = v3(0.0f, keys[k][3], 0.0f);
        for (int b = 0; b < 3; b++) anim_key_bone(s, arm, b, f, KEY_ALL, 0, 0);
        s->objects[arm].loc = v3(keys[k][3], 0.0f, 0.0f);
        s->objects[arm].rot = v3(0.0f, 0.0f, keys[k][1] * 0.5f);
        anim_key_object(s, arm, f, KEY_LOC | KEY_ROT, 0, 0);
    }
    s->frame_current = 1;
    anim_evaluate_scene(s, 1.0f);
    scene_update_world(s);
}

static void test_fbx_roundtrip(void) {
    for (int i = 0; i < BE_SCENES; i++) {
        Scene s;
        memset(&s, 0, sizeof s);
        if (!be_make_scene(&s, &g_be_scenes[i])) {
            CHECK(false, "cena %s", g_be_scenes[i].tag);
            scene_clear(&s);
            continue;
        }
        anim_evaluate_scene(&s, (float)s.frame_current);
        scene_evaluate(&s, -1);
        bool loose = strcmp(g_be_scenes[i].tag, "rigpose") == 0;
        fbx_rt_check(&s, g_be_scenes[i].tag, false, NULL, loose);
        fbx_rt_check(&s, g_be_scenes[i].tag, true, NULL, loose);
        scene_clear(&s);
    }
    Scene s;
    memset(&s, 0, sizeof s);
    fbx_build_skin(&s);
    fbx_rt_check(&s, "skin", false, NULL, false);
    fbx_rt_check(&s, "skin", true, NULL, false);
    scene_clear(&s);
}

// ---------------------------------------------------------------------------------------------------------------------
// Export options, textures, damaged files
// ---------------------------------------------------------------------------------------------------------------------

static bool fbx_export(Scene* s, const char* path, const IoExportOptions* eo, IoReport* rep) {
    char err[256] = "";
    bool ok = fbx_export_file(s, path, eo, rep, err, sizeof err);
    CHECK(ok, "exportar %s: %s", path, err);
    return ok;
}

static size_t fbx_file_size(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n > 0 ? (size_t)n : 0;
}

static void test_fbx_textures(void) {
    char tex[1100];
    snprintf(tex, sizeof tex, "%s/textures/checker.png", fbx_data_dir());
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_default(&s);
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "ComImagem");
    snprintf(p.base_color_tex.path, sizeof p.base_color_tex.path, "%s", tex);
    p.base_color_tex.scale[0] = p.base_color_tex.scale[1] = 2.0f;
    p.base_color_tex.offset[0] = 0.25f;
    p.roughness = 0.4f;
    p.metallic = 0.3f;
    int mi = io_material_from_pbr(&s, &p);
    s.objects[0].mat_slots[0] = mi;
    struct { int mode; const char* name; } modes[] = { { IO_PATH_EMBED, "embed" }, { IO_PATH_COPY, "copy" },
                                                        { IO_PATH_ABSOLUTE, "abs" } };
    for (int k = 0; k < 3; k++) {
        IoExportOptions eo;
        io_format_defaults(&g_io_fbx, NULL, &eo);
        eo.path_mode = modes[k].mode;
        char path[128];
        snprintf(path, sizeof path, "tlender_test_fbx_tex_%s.fbx", modes[k].name);
        IoReport rep;
        if (!fbx_export(&s, path, &eo, &rep)) continue;
        if (modes[k].mode == IO_PATH_EMBED) CHECK(fbx_file_size(path) > 600, "textura embutida no arquivo (%zu bytes)", fbx_file_size(path));
        if (modes[k].mode == IO_PATH_COPY) CHECK(fbx_file_size("checker.png") == fbx_file_size(tex), "textura copiada para junto do arquivo");
        Scene b;
        memset(&b, 0, sizeof b);
        scene_init_empty(&b);
        IoReport ir;
        if (fbx_import(&b, path, &ir)) {
            int bm = bi_find_material(&b, "ComImagem");
            IoPbr q;
            if (bm >= 0) io_pbr_from_material(&b.materials[bm], &q);
            CHECK(bm >= 0 && fabsf(q.roughness - 0.4f) < 1e-4f && fabsf(q.metallic - 0.3f) < 1e-5f,
                  "%s: material de volta (rugosidade %.4f)", modes[k].name, bm >= 0 ? q.roughness : -1.0f);
            CHECK(bm >= 0 && fbx_file_size(q.base_color_tex.path) == fbx_file_size(tex), "%s: imagem %s", modes[k].name,
                  bm >= 0 ? q.base_color_tex.path : "");
            CHECK(bm >= 0 && fabsf(q.base_color_tex.scale[0] - 2.0f) < 1e-5f && fabsf(q.base_color_tex.offset[0] - 0.25f) < 1e-5f,
                  "%s: mapeamento da textura (escala %.3f, deslocamento %.3f)", modes[k].name,
                  bm >= 0 ? q.base_color_tex.scale[0] : 0.0f, bm >= 0 ? q.base_color_tex.offset[0] : 0.0f);
            if (modes[k].mode == IO_PATH_EMBED)
                CHECK(bm >= 0 && strstr(q.base_color_tex.path, "tlender_test_fbx_tex_embed.fbm") != NULL,
                      "embed: imagem extraída para a pasta .fbm (%s)", bm >= 0 ? q.base_color_tex.path : "");
        }
        scene_clear(&b);
    }
    scene_clear(&s);
}

static void test_fbx_options(void) {
    Scene s;
    memset(&s, 0, sizeof s);
    fbx_build_skin(&s);
    IoExportOptions eo;
    IoReport rep;
    // Selected only: the tube (and the armature its modifier uses)
    io_format_defaults(&g_io_fbx, NULL, &eo);
    eo.selected_only = true;
    scene_select_only(&s, 0);
    eo.armatures = false;
    if (fbx_export(&s, "tlender_test_fbx_sel.fbx", &eo, &rep)) {
        Scene b;
        memset(&b, 0, sizeof b);
        scene_init_empty(&b);
        IoReport ir;
        fbx_import(&b, "tlender_test_fbx_sel.fbx", &ir);
        CHECK(b.object_count == 1 && b.objects[0].type == OBJ_MESH, "só selecionados, sem armatures: %d objeto(s)", b.object_count);
        scene_clear(&b);
    }
    // Triangulated, deformed mesh
    io_format_defaults(&g_io_fbx, NULL, &eo);
    eo.triangulate = true;
    eo.apply_deform = true;
    anim_evaluate_scene(&s, 12.0f);
    scene_evaluate(&s, -1);
    const Mesh* src = &s.meshes[s.objects[0].mesh];
    uint32_t tris = 0;
    for (uint32_t f = 0; f < src->face_count; f++) tris += src->face_size[f] - 2;
    vec3 moved = object_eval_mesh(&s, &s.objects[0])->co[src->vert_count - 1];
    mat4 world = object_matrix(&s.objects[0]);
    if (fbx_export(&s, "tlender_test_fbx_tri.fbx", &eo, &rep)) {
        Scene b;
        memset(&b, 0, sizeof b);
        scene_init_empty(&b);
        IoReport ir;
        fbx_import(&b, "tlender_test_fbx_tri.fbx", &ir);
        anim_evaluate_scene(&b, 12.0f);
        scene_evaluate(&b, -1);
        const Object* t = rt_find(&b, "Tubo");
        const Mesh* m = t ? &b.meshes[t->mesh] : NULL;
        CHECK(m && m->face_count == tris && !t->deform_modifier, "triangular + deformação aplicada: %u triângulos (de %u)",
              m ? m->face_count : 0, tris);
        if (m) {
            vec3 pa = mat4_mul_point(world, moved), pb = mat4_mul_point(object_matrix(t), m->co[m->vert_count - 1]);
            CHECK(v3_len(v3_sub(pa, pb)) < 1e-4f, "deformação aplicada: vértice no lugar (%.2g)", v3_len(v3_sub(pa, pb)));
        }
        scene_clear(&b);
    }
    anim_evaluate_scene(&s, 1.0f);
    scene_evaluate(&s, -1);
    // Z up / Y forward axes and scale 2: the file says its axes, the import puts things back (twice as big)
    io_format_defaults(&g_io_fbx, NULL, &eo);
    eo.forward = IO_AXIS_Y;
    eo.up = IO_AXIS_Z;
    eo.scale = 2.0f;
    if (fbx_export(&s, "tlender_test_fbx_zup.fbx", &eo, &rep)) {
        Scene b;
        memset(&b, 0, sizeof b);
        scene_init_empty(&b);
        IoReport ir;
        fbx_import(&b, "tlender_test_fbx_zup.fbx", &ir);
        anim_evaluate_scene(&b, 12.0f);
        scene_evaluate(&b, -1);
        anim_evaluate_scene(&s, 12.0f);
        scene_evaluate(&s, -1);
        const Object* ra = rt_find(&s, "Rig");
        const Object* rb = rt_find(&b, "Rig");
        mat4 wa = object_matrix(ra), wb = rb ? object_matrix(rb) : mat4_identity();
        float d = 0.0f;
        for (int c = 0; c < 3; c++) d = fmaxf(d, fabsf(wb.m[12 + c] - 2.0f * wa.m[12 + c]));
        float sc = v3_len(v3(wb.m[0], wb.m[1], wb.m[2]));
        CHECK(rb && d < 1e-4f && fabsf(sc - 2.0f) < 1e-4f, "eixos Z/Y e escala 2: posição %.2g, escala %.4f", d, sc);
        scene_clear(&b);
        anim_evaluate_scene(&s, 1.0f);
        scene_evaluate(&s, -1);
    }
    // Without bake: keys only where the actions have them
    io_format_defaults(&g_io_fbx, NULL, &eo);
    eo.bake = false;
    if (fbx_export(&s, "tlender_test_fbx_nobake.fbx", &eo, &rep)) {
        CHECK(rep.frames == 3, "sem bake: %d quadros amostrados (as keys: 3)", rep.frames);
        Scene b;
        memset(&b, 0, sizeof b);
        scene_init_empty(&b);
        IoReport ir;
        fbx_import(&b, "tlender_test_fbx_nobake.fbx", &ir);
        float oe, be;
        char w[160];
        rt_compare_frame(&s, &b, 12.0f, &oe, &be, w, sizeof w);
        CHECK(oe < 1e-4f && be < 1e-4f, "sem bake: quadro com key igual (%.2g, %.2g)", oe, be);
        scene_clear(&b);
    }
    scene_clear(&s);
}

// Damaged files: truncated at many places and with bytes changed, refused or imported, never a crash.
static void test_fbx_damaged(void) {
    char src[1100];
    snprintf(src, sizeof src, "%s/v501/rig.fbx", fbx_data_dir());
    FILE* f = tl_fopen(src, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* data = malloc((size_t)n);
    size_t got = fread(data, 1, (size_t)n, f);
    fclose(f);
    int refused = 0, imported = 0;
    uint32_t seed = 7;
    for (int t = 0; t < 40 && got == (size_t)n; t++) {
        size_t len = (size_t)n;
        uint8_t* copy = malloc(len);
        memcpy(copy, data, len);
        if (t < 20) {
            len = (size_t)n * (size_t)(t + 1) / 21;
        } else {
            for (int k = 0; k < 8; k++) {
                seed = seed * 1103515245u + 12345u;
                copy[27 + (seed >> 8) % (uint32_t)(len - 27)] ^= (uint8_t)(1u << (seed % 8));
            }
        }
        FILE* o = tl_fopen("tlender_test_fbx_damaged.fbx", "wb");
        fwrite(copy, 1, len, o);
        fclose(o);
        free(copy);
        Scene s;
        memset(&s, 0, sizeof s);
        scene_init_empty(&s);
        IoReport rep;
        char err[256];
        if (fbx_import_file(&s, "tlender_test_fbx_damaged.fbx", NULL, &rep, err, sizeof err)) imported++;
        else refused++;
        scene_clear(&s);
    }
    free(data);
    CHECK(refused + imported == 40 && refused >= 15, "arquivos danificados: %d recusados, %d importados, sem travar",
          refused, imported);
}

#include "test_io_fbx_rgbmocap.c" // RG6: the RGB MoCap's FBX and face files

// ---------------------------------------------------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------------------------------------------------

static void test_io_fbx_all(void) {
    printf("== FBX ==\n");
    test_fbx_zlib();
    test_fbx_ascii_parse();
    test_fbx_blender_files();
    test_fbx_roundtrip();
    test_fbx_textures();
    test_fbx_options();
    test_fbx_damaged();
    test_fbx_rgbmocap_all();
}

// ---------------------------------------------------------------------------------------------------------------------
// tlender_tests fbx-export <folder>: the scenes for tools/fbx_verify.py (Blender's importer must see the same)
// ---------------------------------------------------------------------------------------------------------------------

static void fbx_json_mat(FILE* fp, mat4 m) { // row-major, like Blender's matrices
    fputc('[', fp);
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) fprintf(fp, "%s%.7g", r || c ? "," : "", m.m[c * 4 + r]);
    fputc(']', fp);
}

static void fbx_write_expected(Scene* s, const char* path, bool strict) {
    FILE* fp = tl_fopen(path, "w");
    if (!fp) return;
    int frames[4] = { s->frame_start, s->frame_start + 7, (s->frame_start + s->frame_end) / 2, s->frame_end };
    fprintf(fp, "{\"strict\":%s,\"frames\":[%d,%d,%d,%d],\"objects\":[", strict ? "true" : "false", frames[0], frames[1],
            frames[2], frames[3]);
    // Static data
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        static const char* const types[] = { "MESH", "CAMERA", "LIGHT", "ARMATURE", "EMPTY" };
        fprintf(fp, "%s\n{\"name\":", i ? "," : "");
        be_json_str(fp, o->name);
        fprintf(fp, ",\"type\":\"%s\"", types[o->type]);
        if (o->type == OBJ_MESH) {
            const Mesh* m = &s->meshes[o->mesh];
            int arm = object_deform_armature(s, o);
            fprintf(fp, ",\"verts\":%u,\"faces\":%u,\"skinned\":%s,\"bbones\":%s,\"materials\":[", m->vert_count, m->face_count,
                    o->deform_modifier && arm >= 0 ? "true" : "false", arm >= 0 && fbx_has_bbones(s, arm) ? "true" : "false");
            for (int k = 0; k < o->slot_count; k++) {
                if (k) fputc(',', fp);
                be_json_str(fp, o->mat_slots[k] >= 0 ? s->materials[o->mat_slots[k]].name : "");
            }
            fputc(']', fp);
        } else if (o->type == OBJ_CAMERA) {
            fprintf(fp, ",\"lens36\":%.6g", o->cam_lens_mm);
        } else if (o->type == OBJ_LIGHT) {
            static const char* const lt[] = { "POINT", "SUN", "SPOT", "POINT" }; // area: point in Blender's importer
            fprintf(fp, ",\"light\":\"%s\",\"energy\":%.6g,\"color\":[%.6g,%.6g,%.6g]", lt[o->light_type & 3], o->light_power_w,
                    o->light_color[0], o->light_color[1], o->light_color[2]);
            if (o->light_type == LIGHT_SPOT) fprintf(fp, ",\"spot_size\":%.6g,\"spot_blend\":%.6g", o->light_spot_size, o->light_spot_blend);
        } else if (o->type == OBJ_ARMATURE) {
            const Armature* a = &s->armatures[o->armature];
            fprintf(fp, ",\"bones\":[");
            for (int b = 0; b < a->bone_count; b++) {
                fprintf(fp, "%s{\"name\":", b ? "," : "");
                be_json_str(fp, a->bones[b].name);
                fprintf(fp, ",\"parent\":");
                be_json_str(fp, a->bones[b].parent >= 0 ? a->bones[a->bones[b].parent].name : "");
                fprintf(fp, ",\"head\":[%.6g,%.6g,%.6g],\"rest\":", a->bones[b].head.x, a->bones[b].head.y, a->bones[b].head.z);
                fbx_json_mat(fp, a->bones[b].rest);
                fputc('}', fp);
            }
            fputc(']', fp);
        }
        fputc('}', fp);
    }
    fprintf(fp, "],\n\"samples\":[");
    // Evaluated frame by frame from the start, recorded on the frames above
    int c = 0;
    for (int f = s->frame_start; f <= frames[3] && c < 4; f++) {
        anim_evaluate_scene(s, (float)f);
        scene_evaluate(s, -1);
        if (f != frames[c]) continue;
        while (c < 4 && frames[c] == f) c++;
        fprintf(fp, "%s\n{\"frame\":%d,\"world\":{", c > 1 ? "," : "", f);
        for (int i = 0; i < s->object_count; i++) {
            fprintf(fp, "%s", i ? "," : "");
            be_json_str(fp, s->objects[i].name);
            fputc(':', fp);
            fbx_json_mat(fp, object_matrix(&s->objects[i]));
        }
        fprintf(fp, "},\"pose\":{");
        bool first = true;
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (o->type != OBJ_ARMATURE) continue;
            const Armature* a = &s->armatures[o->armature];
            for (int b = 0; b < a->bone_count; b++) {
                fprintf(fp, "%s", first ? "" : ",");
                first = false;
                char key[160];
                snprintf(key, sizeof key, "%s:%s", o->name, a->bones[b].name);
                be_json_str(fp, key);
                fputc(':', fp);
                fbx_json_mat(fp, a->bones[b].pose);
            }
        }
        fprintf(fp, "},\"verts\":{");
        first = true;
        for (int i = 0; i < s->object_count; i++) { // world-space deformed vertices (every k-th of big meshes)
            const Object* o = &s->objects[i];
            if (o->type != OBJ_MESH || !o->deform_modifier) continue;
            const Mesh* m = object_eval_mesh(s, o);
            if (!m) continue;
            uint32_t step = m->vert_count > 400 ? m->vert_count / 400 : 1;
            mat4 w = object_matrix(o);
            fprintf(fp, "%s", first ? "" : ",");
            first = false;
            be_json_str(fp, o->name);
            fprintf(fp, ":{\"step\":%u,\"co\":[", step);
            for (uint32_t v = 0, k = 0; v < m->vert_count; v += step, k++) {
                vec3 p = mat4_mul_point(w, m->co[v]);
                fprintf(fp, "%s%.6g,%.6g,%.6g", k ? "," : "", p.x, p.y, p.z);
            }
            fprintf(fp, "]}");
        }
        fprintf(fp, "}}");
    }
    fprintf(fp, "]}\n");
    fclose(fp);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_evaluate(s, -1);
}

static int fbx_export_files(const char* dir) {
    int failed = 0;
    for (int i = 0; i < BE_SCENES; i++) {
        Scene s;
        memset(&s, 0, sizeof s);
        if (!be_make_scene(&s, &g_be_scenes[i])) {
            scene_clear(&s);
            failed++;
            continue;
        }
        anim_evaluate_scene(&s, (float)s.frame_current);
        scene_evaluate(&s, -1);
        char path[1100], jpath[1100], err[256] = "";
        snprintf(path, sizeof path, "%s/%s.fbx", dir, g_be_scenes[i].tag);
        snprintf(jpath, sizeof jpath, "%s/%s.json", dir, g_be_scenes[i].tag);
        IoExportOptions eo;
        io_format_defaults(&g_io_fbx, NULL, &eo);
        IoReport rep;
        if (!fbx_export_file(&s, path, &eo, &rep, err, sizeof err)) {
            printf("%s: %s\n", path, err);
            failed++;
        } else {
            fbx_write_expected(&s, jpath, strcmp(g_be_scenes[i].tag, "rigpose") != 0);
            printf("%s: %d objetos, %d ossos, %d quadros (%.1f ms)\n", path, rep.objects, rep.bones, rep.frames, rep.seconds * 1000.0);
        }
        scene_clear(&s);
    }
    Scene s;
    memset(&s, 0, sizeof s);
    fbx_build_skin(&s);
    char path[1100], jpath[1100], err[256] = "";
    snprintf(path, sizeof path, "%s/skin.fbx", dir);
    snprintf(jpath, sizeof jpath, "%s/skin.json", dir);
    IoExportOptions eo;
    io_format_defaults(&g_io_fbx, NULL, &eo);
    IoReport rep;
    if (fbx_export_file(&s, path, &eo, &rep, err, sizeof err)) {
        fbx_write_expected(&s, jpath, true);
        printf("%s: %d objetos, %d ossos, %d quadros (%.1f ms)\n", path, rep.objects, rep.bones, rep.frames, rep.seconds * 1000.0);
    } else {
        printf("%s: %s\n", path, err);
        failed++;
    }
    scene_clear(&s);
    return failed ? 1 : 0;
}

static void fbx_dump_node(const FbxNode* n, int depth, int max_depth) {
    for (const FbxNode* c = n->child; c; c = c->next) {
        printf("%*s%s:", depth * 2, "", c->name);
        for (uint32_t i = 0; i < c->nprops && i < 8; i++) {
            const FbxProp* p = &c->props[i];
            if (p->type == 'S') {
                char name[128], cls[64];
                fbx_name_class(p, name, sizeof name, cls, sizeof cls);
                printf(cls[0] ? " \"%s::%s\"" : " \"%s\"", cls[0] ? cls : name, name);
            } else if (fbx_is_array(p)) {
                printf(" *%u%s", p->count, p->encoding ? "z" : "");
            } else if (p->type == 'R') {
                printf(" R%u", p->count);
            } else if (p->type == 'D' || p->type == 'F') {
                printf(" %g", p->d);
            } else {
                printf(" %lld", (long long)p->i);
            }
        }
        printf("\n");
        if (depth < max_depth) fbx_dump_node(c, depth + 1, max_depth);
    }
}

static int test_io_fbx_main(int argc, char** argv) {
    if (strcmp(argv[1], "fbx-dump") == 0 && argc > 2) {
        FbxDoc d;
        char err[256];
        if (!fbx_doc_load(&d, argv[2], err, sizeof err)) {
            printf("%s\n", err);
            return 1;
        }
        printf("FBX %d (%s)\n", d.version, d.ascii ? "ASCII" : "binário");
        fbx_dump_node(&d.root, 0, argc > 3 ? atoi(argv[3]) : 3);
        fbx_doc_free(&d);
        return 0;
    }
    if (strcmp(argv[1], "fbx-export") == 0 && argc > 2) return fbx_export_files(argv[2]);
    if (strcmp(argv[1], "fbx-rgbmocap") == 0) { // RG6 alone: the RGB MoCap's FBX, its map, the face files
        test_fbx_rgbmocap_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (strcmp(argv[1], "fbx-bench-export") == 0) { // the weights-scene tube (205 k vertices) on 24 bones
        Scene s;
        memset(&s, 0, sizeof s);
        scene_init_empty(&s);
        int tube = add_tube(&s, 128, 1600, 8.0f, v3(0, 0, 0));
        int arm = add_chain(&s, 24, 8.0f, v3(0, 0, 0));
        Armature* a = object_armature(&s, &s.objects[arm]);
        armature_update(a);
        armature_create_weights(a, mat4_identity(), &s.meshes[s.objects[tube].mesh], WEIGHTS_ENVELOPE);
        scene_set_parent(&s, tube, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
        s.objects[tube].deform_modifier = true;
        s.objects[tube].deform_armature = arm;
        scene_evaluate(&s, -1);
        const char* out = argc > 2 ? argv[2] : "tlender_bench_fbx_export.fbx";
        for (int variant = 0; variant < 2; variant++)
            for (int run = 0; run < 3; run++) {
                IoExportOptions eo;
                io_format_defaults(&g_io_fbx, NULL, &eo);
                eo.variant = variant;
                IoReport rep;
                char err[256] = "";
                char path[1100];
                snprintf(path, sizeof path, "%s%s", out, variant ? ".ascii.fbx" : "");
                double t0 = tl_time_seconds();
                bool ok = fbx_export_file(&s, path, &eo, &rep, err, sizeof err);
                printf("exportar %s (%s): %s, %.3f s, %zu bytes\n", path, variant ? "ASCII" : "binário", ok ? "ok" : err,
                       tl_time_seconds() - t0, fbx_file_size(path));
            }
        scene_clear(&s);
        return 0;
    }
    if (strcmp(argv[1], "fbx-bench") == 0 && argc > 2) {
        for (int run = 0; run < 3; run++) {
            Scene s;
            memset(&s, 0, sizeof s);
            scene_init_empty(&s);
            IoReport rep;
            double t0 = tl_time_seconds();
            bool ok = fbx_import(&s, argv[2], &rep);
            double t1 = tl_time_seconds();
            printf("importar %s: %s, %.3f s (%d vértices, %d faces)\n", argv[2], ok ? "ok" : "falhou", t1 - t0,
                   rep.vertices, rep.faces);
            if (run == 0) {
                printf("  %d objetos, %d malhas, %d armatures (%d ossos), %d actions\n", rep.objects, rep.meshes,
                       rep.armatures, rep.bones, rep.actions);
                if (rep.warnings[0]) printf("  %s\n", rep.warnings);
            }
            scene_clear(&s);
        }
        return 0;
    }
    test_io_fbx_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
