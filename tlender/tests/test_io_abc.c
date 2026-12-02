// Alembic import/export tests (tlender_tests abc...; included by test_core.c). test_io_abc_all runs in the whole suite;
// test_io_abc_main gets every mode starting with the format's prefix (see test_core.c), for benches and file dumps.
#include "io_abc.h"
#include "io_abc_internal.h"

static const char* abc_t_pod_name(int pod) {
    static const char* n[] = { "bool", "u8", "i8", "u16", "i16", "u32", "i32", "u64", "i64", "f16", "f32", "f64", "str", "wstr" };
    return pod >= 0 && pod < ABC_POD_COUNT ? n[pod] : "?";
}

static void abc_t_dump_prop(const AbcArchive* a, const AbcProp* p, int depth) {
    printf("%*s%s %s", depth * 2, "", p->ptype == ABC_COMPOUND ? "{}" : p->ptype == ABC_SCALAR ? "S" : "A", p->name);
    if (p->ptype != ABC_COMPOUND) {
        printf(" %s[%d] n=%u first=%u last=%u ts=%u%s%s", abc_t_pod_name(p->pod), p->extent, p->nsamples, p->first,
               p->last, p->ts, p->homogenous ? " homog" : "", p->scalar_like ? " slike" : "");
        uint64_t count;
        const uint8_t* d = abc_sample(a, p, 0, &count, NULL);
        printf(" count=%llu:", (unsigned long long)count);
        if (d && p->pod == ABC_STRING) printf(" \"%.60s\"", (const char*)d);
        else if (d)
            for (uint64_t k = 0; k < count * p->extent && k < 18; k++) printf(" %g", abc_pod_value(p->pod, d, k));
    }
    if (p->meta[0]) printf("  [%s]", p->meta);
    printf("\n");
    for (int i = 0; i < p->nprops; i++) abc_t_dump_prop(a, &p->props[i], depth + 1);
}

static void abc_t_dump_object(const AbcArchive* a, const AbcObject* o, int depth) {
    printf("%*s%s (%s)  [%s]\n", depth * 2, "", o->name, o->full, o->meta);
    for (int i = 0; i < o->top.nprops; i++) abc_t_dump_prop(a, &o->top.props[i], depth + 1);
    for (int i = 0; i < o->nchildren; i++) abc_t_dump_object(a, &o->children[i], depth + 1);
}

static int abc_t_dump(const char* path) {
    AbcArchive a;
    char err[256];
    if (!abc_open(&a, path, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    printf("ogawa %d, library %d, %d objects\narchive meta: %s\n", a.ogawa_version, a.library_version, a.object_count, a.meta);
    for (int i = 0; i < a.nts; i++) {
        printf("ts %d: tpc %g max %u times", i, a.ts[i].tpc, a.ts[i].max_samples);
        for (uint32_t k = 0; k < a.ts[i].ntimes && k < 8; k++) printf(" %g", a.ts[i].times[k]);
        printf("%s\n", a.ts[i].acyclic ? " acyclic" : "");
    }
    abc_t_dump_object(&a, &a.root, 0);
    abc_close(&a);
    return 0;
}

// ---------------------------------------------------------------------------
// Import: the files of tools/abc_ref.py against what Blender sees (tests/data/abc/vNNN)
// ---------------------------------------------------------------------------

static bool abc_t_verbose(void) { return getenv("TLENDER_ABC_VERBOSE") != NULL; }

static int abc_t_find(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static void abc_t_set_frame(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_evaluate(s, -1);
}

// Compares the import of one reference file with Blender's; returns the number of mismatches.
static int abc_t_compare(const char* tag, const char* abc, const char* json) {
    JV* ref = j_load(json);
    if (!ref) return 0;
    int bad = 0;
    Scene s;
    scene_init_empty(&s);
    s.fps = 24;
    IoImportOptions opt;
    io_format_defaults(&g_io_abc, &opt, NULL);
    IoReport rep;
    char err[256] = "";
    bool ok = abc_import_file(&s, abc, &opt, &rep, err, sizeof err);
    CHECK(ok, "%s: importa (%s)", tag, err);
    if (!ok) {
        j_free(ref);
        scene_clear(&s);
        return 1;
    }
    JV* objs = jget(ref, "objects");
    CHECK(s.object_count == jlen(objs), "%s: %d objetos (Blender %d)", tag, s.object_count, jlen(objs));
    for (int i = 0; i < jlen(objs); i++) {
        const char* name = objs->keys[i];
        JV* jo = objs->items[i];
        int oi = abc_t_find(&s, name);
        if (oi < 0) {
            CHECK(false, "%s: objeto %s", tag, name);
            bad++;
            continue;
        }
        const Object* o = &s.objects[oi];
        const char* type = jstr(jget(jo, "type"));
        ObjectType want = strcmp(type, "MESH") == 0 ? OBJ_MESH : strcmp(type, "CAMERA") == 0 ? OBJ_CAMERA : OBJ_EMPTY;
        if (o->type != want) {
            bad++;
            CHECK(false, "%s: tipo de %s", tag, name);
        }
        const char* par = jstr(jget(jo, "parent"));
        const char* mine = o->parent >= 0 ? s.objects[o->parent].name : "";
        if (strcmp(par, mine) != 0) {
            bad++;
            CHECK(false, "%s: pai de %s (%s, Blender %s)", tag, name, mine, par);
        }
        if (o->type == OBJ_CAMERA) {
            float lens = jf(jo, "lens", 50) * 36.0f / jf(jo, "sensor_width", 36);
            if (fabsf(o->cam_lens_mm - lens) > 1e-3f) {
            bad++;
            CHECK(false, "%s: lente de %s (%g, Blender %g)", tag, name, o->cam_lens_mm, lens);
        }
        }
        if (o->type != OBJ_MESH || o->mesh < 0) continue;
        const Mesh* m = &s.meshes[o->mesh];
        JV* faces = jget(jo, "faces");
        bool same = (int)m->face_count == jlen(faces);
        for (int f = 0; same && f < jlen(faces); f++) {
            JV* fv = jat(faces, f);
            same = (int)m->face_size[f] == jlen(fv);
            for (int k = 0; same && k < jlen(fv); k++) same = (int)m->loops[m->face_start[f] + k] == (int)jnum(jat(fv, k), -1);
        }
        if (!same) {
            bad++;
            CHECK(false, "%s: faces de %s (%u, Blender %d)", tag, name, m->face_count, jlen(faces));
        }
        JV* uv = jget(jo, "uv");
        if (jlen(uv)) {
            bool uv_ok = jlen(uv) == (int)m->loop_count;
            for (int l = 0; uv_ok && l < jlen(uv); l++)
                uv_ok = fabsf(m->uv[l][0] - (float)jnum(jat(jat(uv, l), 0), 0)) < 1e-5f &&
                        fabsf(m->uv[l][1] - (float)jnum(jat(jat(uv, l), 1), 0)) < 1e-5f;
            if (!uv_ok) {
            bad++;
            CHECK(false, "%s: UVs de %s", tag, name);
        }
        }
        JV* mats = jget(jo, "materials");
        bool mats_ok = jlen(mats) == o->slot_count;
        for (int k = 0; mats_ok && k < jlen(mats); k++) {
            int mi = object_material(o, k);
            mats_ok = mi >= 0 && strcmp(s.materials[mi].name, jstr(jat(mats, k))) == 0;
        }
        if (!mats_ok) {
            bad++;
            CHECK(false, "%s: slots de %s (%d, Blender %d)", tag, name, o->slot_count, jlen(mats));
        }
        JV* fm = jget(jo, "face_mat");
        bool fm_ok = jlen(fm) == (int)m->face_count;
        for (int f = 0; fm_ok && f < jlen(fm); f++) fm_ok = m->face_mat[f] == (int)jnum(jat(fm, f), 0);
        if (!fm_ok) {
            bad++;
            CHECK(false, "%s: material das faces de %s", tag, name);
        }
        bool cache = jlen(jget(jo, "modifiers")) > 0;
        if (cache != o->cache_modifier)
            {
            bad++;
            CHECK(false, "%s: Mesh Sequence Cache em %s (%d, Blender %d)", tag, name, o->cache_modifier, cache);
        }
    }
    int fs = (int)jnum(jget(ref, "frame_start"), 1), fe = (int)jnum(jget(ref, "frame_end"), 250);
    if (s.frame_start != fs || s.frame_end != fe)
        {
            bad++;
            CHECK(false, "%s: intervalo %d-%d (Blender %d-%d)", tag, s.frame_start, s.frame_end, fs, fe);
        }
    JV* frames = jget(ref, "frames");
    double worst_m = 0, worst_v = 0;
    for (int fi = 0; fi < jlen(frames); fi++) {
        JV* fr = jat(frames, fi);
        int f = (int)jnum(jget(fr, "frame"), 1);
        abc_t_set_frame(&s, f);
        JV* fo = jget(fr, "objects");
        for (int i = 0; i < jlen(fo); i++) {
            int oi = abc_t_find(&s, fo->keys[i]);
            if (oi < 0) continue;
            const Object* o = &s.objects[oi];
            mat4 w = object_matrix(o);
            JV* jw = jget(fo->items[i], "world");
            double d = 0;
            for (int k = 0; k < 16; k++) d = fmax(d, fabs(w.m[k] - jnum(jat(jw, k), 0)));
            if (d > worst_m) worst_m = d;
            if (d > 1e-4 && abc_t_verbose()) printf("   %s quadro %d %s: matriz %g\n", tag, f, o->name, d);
            if (o->type != OBJ_MESH) continue;
            const Mesh* m = object_eval_mesh(&s, o);
            JV* jv = jget(fo->items[i], "verts");
            int fc = (int)jnum(jget(fo->items[i], "face_count"), -1), lc = (int)jnum(jget(fo->items[i], "loop_count"), -1);
            if (!m || (int)m->vert_count * 3 != jlen(jv) || (int)m->face_count != fc || (int)m->loop_count != lc) {
                bad++;
                CHECK(false, "%s quadro %d: malha de %s (%u vértices, %u faces; Blender %d, %d)", tag, f, o->name,
                      m ? m->vert_count : 0, m ? m->face_count : 0, jlen(jv) / 3, fc);
                continue;
            }
            double dv = 0;
            for (uint32_t v = 0; v < m->vert_count; v++)
                for (int k = 0; k < 3; k++) dv = fmax(dv, fabs(v3_get(m->co[v], k) - jnum(jat(jv, 3 * (int)v + k), 0)));
            if (dv > worst_v) worst_v = dv;
            if (dv > 1e-4 && abc_t_verbose()) printf("   %s quadro %d %s: vértices %g\n", tag, f, o->name, dv);
        }
    }
    CHECK(worst_m < 1e-4, "%s: matrizes do mundo em %d quadros (máx. %.2g)", tag, jlen(frames), worst_m);
    CHECK(worst_v < 1e-4, "%s: vértices avaliados em %d quadros (máx. %.2g)", tag, jlen(frames), worst_v);
    bad += worst_m >= 1e-4;
    bad += worst_v >= 1e-4;
    j_free(ref);
    scene_clear(&s);
    abc_cache_close(NULL);
    return bad;
}

static void test_abc_blender_refs(void) {
    static const char* versions[] = { "v400", "v402", "v405", "v500", "v501", "v503" };
    static const char* scenes[] = { "static", "anim", "character", "topo" };
    int files = 0;
    for (int v = 0; v < 6; v++)
        for (int k = 0; k < 4; k++) {
            char abc[512], json[512], tag[64];
            snprintf(abc, sizeof abc, "%s/tests/data/abc/%s/%s.abc", TLENDER_SOURCE_DIR, versions[v], scenes[k]);
            snprintf(json, sizeof json, "%s/tests/data/abc/%s/%s.json", TLENDER_SOURCE_DIR, versions[v], scenes[k]);
            snprintf(tag, sizeof tag, "%s/%s", versions[v], scenes[k]);
            FILE* f = tl_fopen(abc, "rb");
            if (!f) continue;
            fclose(f);
            files++;
            abc_t_compare(tag, abc, json);
        }
    CHECK(files > 0, "arquivos de referência do Blender (%d)", files);
}

// ---------------------------------------------------------------------------
// Round trip: the scenes of test_blend_export.c to Alembic and back, the evaluated scenes compared frame by frame
// ---------------------------------------------------------------------------

static void abc_t_valid_name(char* out, size_t cap, const char* name) {
    snprintf(out, cap, "%s", name);
    for (char* p = out; *p; p++)
        if (*p == ' ' || *p == '.' || *p == ':' || *p == '/') *p = '_';
}

// World-space distance between the evaluated meshes of two objects (-1: different counts).
static double abc_t_mesh_diff(const Scene* a, const Object* oa, const Scene* b, const Object* ob) {
    const Mesh* ma = object_eval_mesh(a, oa);
    const Mesh* mb = object_eval_mesh(b, ob);
    if (!ma || !mb || ma->vert_count != mb->vert_count || ma->face_count != mb->face_count) return -1;
    mat4 wa = object_matrix(oa), wb = object_matrix(ob);
    double d = 0;
    for (uint32_t v = 0; v < ma->vert_count; v++) {
        vec3 pa = mat4_mul_point(wa, ma->co[v]), pb = mat4_mul_point(wb, mb->co[v]);
        d = fmax(d, v3_len(v3_sub(pa, pb)));
    }
    return d;
}

static double abc_t_matrix_diff(mat4 a, mat4 b) {
    double d = 0;
    for (int k = 0; k < 16; k++) d = fmax(d, fabs(a.m[k] - b.m[k]));
    return d;
}

// Exports s (frames f0..f1), imports the file into a new scene and compares objects, worlds and meshes at frames.
static void abc_t_roundtrip_scene(Scene* s, const char* tag, int f0, int f1, const int* frames, int nframes) {
    char path[256];
    snprintf(path, sizeof path, "tlender_test_abc_%s.abc", tag);
    IoExportOptions eo;
    io_format_defaults(&g_io_abc, NULL, &eo);
    eo.frame_start = f0;
    eo.frame_end = f1;
    IoReport rep;
    char err[256] = "";
    bool ok = abc_export_file(s, path, &eo, &rep, err, sizeof err);
    CHECK(ok, "%s: exporta (%s)", tag, err);
    if (!ok) return;
    static Scene r;
    scene_init_empty(&r);
    r.fps = s->fps;
    IoImportOptions io;
    io_format_defaults(&g_io_abc, &io, NULL);
    ok = abc_import_file(&r, path, &io, &rep, err, sizeof err);
    CHECK(ok, "%s: importa de volta (%s)", tag, err);
    if (!ok) {
        scene_clear(&r);
        return;
    }
    int found = 0, wanted = 0, caches = 0, deformed = 0;
    double* sums = calloc((size_t)s->object_count + 1, sizeof *sums); // the first frame's vertices (which deform)
    double worst_w = 0, worst_v = 0;
    for (int fi = 0; fi < nframes; fi++) {
        abc_t_set_frame(s, frames[fi]);
        abc_t_set_frame(&r, frames[fi]);
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            char name[TL_NAME_LEN];
            abc_t_valid_name(name, sizeof name, o->name);
            int j = abc_t_find(&r, name);
            if (fi == 0) {
                wanted++;
                found += j >= 0;
                if (j >= 0) caches += r.objects[j].cache_modifier;
            }
            if (j < 0) continue;
            const Object* q = &r.objects[j];
            double dw = abc_t_matrix_diff(object_matrix(o), object_matrix(q));
            if (dw > worst_w) worst_w = dw;
            if (dw > 1e-4 && abc_t_verbose()) printf("   %s quadro %d %s: matriz %g\n", tag, frames[fi], o->name, dw);
            if (o->type != OBJ_MESH) continue;
            const Mesh* em = object_eval_mesh(s, o);
            double sum = 0;
            for (uint32_t v = 0; em && v < em->vert_count; v++) sum += em->co[v].x + 3 * em->co[v].y + 7 * em->co[v].z;
            if (fi == 0 && sums) sums[i] = sum;
            else if (fi == nframes - 1 && sums && fabs(sum - sums[i]) > 1e-6 * (1 + fabs(sum))) deformed++;
            double dv = abc_t_mesh_diff(s, o, &r, q);
            if (dv < 0) dv = 1e9;
            if (dv > worst_v) worst_v = dv;
            if (dv > 1e-4 && abc_t_verbose()) printf("   %s quadro %d %s: vértices %g\n", tag, frames[fi], o->name, dv);
        }
    }
    free(sums);
    if (abc_t_verbose()) printf("   %s: %d objetos, %d caches, %d deformadas, mundo %.2g, vértices %.2g\n", tag, found, caches, deformed, worst_w, worst_v);
    CHECK(found == wanted, "%s: os %d objetos voltam (%d)", tag, wanted, found);
    CHECK(caches == deformed, "%s: malhas deformadas voltam com o Mesh Sequence Cache (%d de %d)", tag, caches, deformed);
    CHECK(worst_w < 2e-4, "%s: matrizes do mundo iguais em %d quadros (máx. %.2g)", tag, nframes, worst_w);
    CHECK(worst_v < 2e-4, "%s: vértices avaliados iguais em %d quadros (máx. %.2g)", tag, nframes, worst_v);
    scene_clear(&r);
    abc_cache_close(path);
    tl_remove_file(path);
}

// The generated human of test_blend_export.c with its controls keyed (frames 1-24): the body deforms every frame.
static void abc_t_build_autorig_anim(Scene* s) {
    be_build_autorig(s);
    int rig = -1;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_ARMATURE && strncmp(s->objects[i].name, "RIG-", 4) == 0) rig = i;
    Armature* a = rig >= 0 ? object_armature(s, &s->objects[rig]) : NULL;
    if (!a) return;
    static const struct { const char* bone; float l0[3], l1[3]; } keys[] = {
        { "hand_ik.L", { 0.05f, 0.1f, 0.15f }, { 0.3f, -0.25f, 0.45f } },
        { "hand_ik.R", { 0, 0, 0 }, { -0.2f, 0.3f, -0.1f } },
        { "foot_ik.L", { 0, 0, 0 }, { 0.1f, 0.35f, 0.2f } },
        { "torso", { 0, 0, 0 }, { 0.05f, 0, -0.08f } },
    };
    for (int f = 0; f < 2; f++)
        for (int k = 0; k < (int)(sizeof keys / sizeof keys[0]); k++) {
            int b = armature_find_bone(a, keys[k].bone);
            if (b < 0) continue;
            const float* l = f ? keys[k].l1 : keys[k].l0;
            a->bones[b].loc = v3(l[0], l[1], l[2]);
            anim_key_bone(s, rig, b, f ? 24.0f : 1.0f, KEY_LOC, 0, 0);
            a = object_armature(s, &s->objects[rig]);
        }
    s->frame_start = 1;
    s->frame_end = 24;
    abc_t_set_frame(s, 1);
}

static void test_abc_roundtrip(void) {
    static const int frames[] = { 1, 6, 13, 24 };
    {
        static Scene s;
        abc_t_build_autorig_anim(&s);
        abc_t_roundtrip_scene(&s, "ida e volta autorig animado", 1, 24, frames, 4);
        scene_clear(&s);
    }
    for (int k = 0; k < BE_SCENES; k++) {
        static Scene s;
        if (!be_make_scene(&s, &g_be_scenes[k])) {
            CHECK(false, "cena %s", g_be_scenes[k].tag);
            continue;
        }
        if (s.fps <= 0) s.fps = 24;
        char tag[64];
        snprintf(tag, sizeof tag, "ida e volta %s", g_be_scenes[k].tag);
        abc_t_roundtrip_scene(&s, tag, 1, 24, frames, 4);
        scene_clear(&s);
    }
}

// ---------------------------------------------------------------------------
// The modifier in .tlend v17, interpolation, options, damaged files
// ---------------------------------------------------------------------------

static bool abc_t_ref(const char* name, char* out, size_t cap) {
    snprintf(out, cap, "%s/tests/data/abc/v501/%s.abc", TLENDER_SOURCE_DIR, name);
    FILE* f = tl_fopen(out, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static void test_abc_tlend(void) {
    char path[512];
    View3D v;
    view3d_init(&v);
    if (!abc_t_ref("character", path, sizeof path)) return;
    static Scene s, r;
    scene_init_empty(&s);
    s.fps = 24;
    char err[256] = "";
    bool ok = abc_import_file(&s, path, NULL, NULL, err, sizeof err);
    int body = abc_t_find(&s, "Body");
    CHECK(ok && body >= 0 && s.objects[body].cache_modifier, "personagem com o Mesh Sequence Cache");
    if (body < 0) {
        scene_clear(&s);
        return;
    }
    s.objects[body].cache_interpolate = false;
    snprintf(s.objects[body].cache_name, sizeof s.objects[body].cache_name, "Meu cache");
    ok = scene_save_file(&s, &v, "tlender_test_abc.tlend", err, sizeof err);
    scene_init_empty(&r);
    ok = ok && scene_load_file(&r, &v, "tlender_test_abc.tlend", err, sizeof err);
    CHECK(ok, ".tlend v17 com o modificador grava e abre (%s)", err);
    int rb = abc_t_find(&r, "Body");
    if (ok && rb >= 0) {
        const Object *a = &s.objects[body], *b = &r.objects[rb];
        CHECK(b->cache_modifier && b->cache_on && !b->cache_interpolate && b->cache_forward == a->cache_forward &&
                  b->cache_up == a->cache_up && strcmp(b->cache_name, "Meu cache") == 0 &&
                  strcmp(b->cache_path, a->cache_path) == 0 && strcmp(b->cache_object, a->cache_object) == 0,
              "campos do modificador voltam iguais");
        abc_t_set_frame(&s, 13);
        abc_t_set_frame(&r, 13);
        CHECK(abc_t_mesh_diff(&s, a, &r, b) == 0, "a cena aberta lê o mesmo cache no quadro 13");
        r.objects[rb].cache_on = false;
        abc_t_set_frame(&r, 13);
        const Mesh* m = object_eval_mesh(&r, b);
        CHECK(m == &r.meshes[b->mesh], "modificador desligado: a malha guardada");
    }
    scene_clear(&r);
    // An older file (no "meshcache" lines) still opens
    scene_clear(&s);
    scene_init_default(&s);
    ok = scene_save_file(&s, &v, "tlender_test_abc.tlend", err, sizeof err);
    FILE* f = tl_fopen("tlender_test_abc.tlend", "rb+");
    if (f) { // TLENDER 17 -> TLENDER 16
        char head[16] = "";
        if (fread(head, 1, 10, f) == 10 && strncmp(head, "TLENDER 17", 10) == 0) {
            fseek(f, 8, SEEK_SET);
            fputs("16", f);
        }
        fclose(f);
    }
    scene_init_empty(&r);
    CHECK(ok && scene_load_file(&r, &v, "tlender_test_abc.tlend", err, sizeof err) && r.object_count == s.object_count,
          ".tlend v16 abre (%s)", err);
    scene_clear(&r);
    scene_clear(&s);
    tl_remove_file("tlender_test_abc.tlend");
    abc_cache_close(NULL);
}

// Between samples the cache blends the vertices (Blender's default); off, it holds the earlier sample.
static void test_abc_interpolation(void) {
    static Scene s;
    abc_t_build_autorig_anim(&s);
    IoExportOptions eo;
    io_format_defaults(&g_io_abc, NULL, &eo);
    eo.frame_start = 1;
    eo.frame_end = 24;
    eo.frame_step = 4; // samples at 1, 5, 9...
    char err[256] = "";
    bool ok = abc_export_file(&s, "tlender_test_abc_step.abc", &eo, NULL, err, sizeof err);
    static Scene r;
    scene_init_empty(&r);
    r.fps = s.fps;
    ok = ok && abc_import_file(&r, "tlender_test_abc_step.abc", NULL, NULL, err, sizeof err);
    int body = abc_t_find(&r, "Corpo"), ob = abc_t_find(&s, "Corpo");
    CHECK(ok && body >= 0 && r.objects[body].cache_modifier, "passo 4: importa com o cache (%s)", err);
    if (ok && body >= 0 && ob >= 0) {
        abc_t_set_frame(&s, 1);
        const Mesh* m1 = object_eval_mesh(&s, &s.objects[ob]);
        vec3* a = malloc(sizeof *a * m1->vert_count);
        memcpy(a, m1->co, sizeof *a * m1->vert_count);
        abc_t_set_frame(&s, 5);
        const Mesh* m5 = object_eval_mesh(&s, &s.objects[ob]);
        abc_t_set_frame(&r, 3);
        const Mesh* q = object_eval_mesh(&r, &r.objects[body]);
        double d = 0;
        for (uint32_t v = 0; v < q->vert_count && v < m5->vert_count; v++) {
            vec3 mid = v3_scale(v3_add(a[v], m5->co[v]), 0.5f);
            d = fmax(d, v3_len(v3_sub(mid, q->co[v])));
        }
        CHECK(d < 1e-5, "quadro 3 = metade entre as amostras 1 e 5 (%.2g)", d);
        r.objects[body].cache_interpolate = false;
        abc_t_set_frame(&r, 3);
        q = object_eval_mesh(&r, &r.objects[body]);
        d = 0;
        for (uint32_t v = 0; v < q->vert_count; v++) d = fmax(d, v3_len(v3_sub(a[v], q->co[v])));
        CHECK(d < 1e-5, "sem interpolar: o quadro 3 fica na amostra do quadro 1 (%.2g)", d);
        free(a);
    }
    scene_clear(&r);
    scene_clear(&s);
    abc_cache_close(NULL);
    tl_remove_file("tlender_test_abc_step.abc");
}

static void test_abc_options(void) {
    static Scene s, r;
    scene_init_default(&s); // cube (selected), camera, light
    char err[256] = "";
    IoExportOptions eo;
    io_format_defaults(&g_io_abc, NULL, &eo);
    // Selected only + triangulated + scale 2 + no UVs
    eo.selected_only = true;
    eo.triangulate = true;
    eo.scale = 2.0f;
    eo.uvs = false;
    bool ok = abc_export_file(&s, "tlender_test_abc_opt.abc", &eo, NULL, err, sizeof err);
    AbcArchive a;
    ok = ok && abc_open(&a, "tlender_test_abc_opt.abc", err, sizeof err);
    CHECK(ok, "opções: exporta e abre (%s)", err);
    if (ok) {
        CHECK(a.root.nchildren == 1 && strcmp(a.root.children[0].name, "Cube") == 0, "só o selecionado (o cubo)");
        const AbcObject* m = abc_object_find(&a, "/Cube/Cube");
        const AbcProp* geom = m ? abc_geom(m) : NULL;
        uint64_t n = 0;
        abc_sample(&a, abc_prop_find(geom, ".faceCounts"), 0, &n, NULL);
        CHECK(m && n == 12, "triangulado: 12 triângulos (%llu)", (unsigned long long)n);
        CHECK(geom && !abc_prop_find(geom, "uv"), "sem UVs");
        CHECK(geom && abc_prop_find(geom, "N"), "cubo facetado: normais por canto");
        abc_close(&a);
    }
    scene_init_empty(&r);
    r.fps = 24;
    IoImportOptions io;
    io_format_defaults(&g_io_abc, &io, NULL);
    io.scale = 0.5f;
    ok = abc_import_file(&r, "tlender_test_abc_opt.abc", &io, NULL, err, sizeof err);
    int c = abc_t_find(&r, "Cube");
    CHECK(ok && c >= 0 && r.meshes[r.objects[c].mesh].face_count == 12 && !mesh_smooth_face_count(&r.meshes[r.objects[c].mesh]),
          "volta triangulado e facetado");
    if (c >= 0) CHECK(abc_t_matrix_diff(object_matrix(&r.objects[c]), object_matrix(&s.objects[0])) < 1e-5,
                      "escala 2 na exportação e 0,5 na importação: o mesmo lugar");
    scene_clear(&r);
    // Other axes: Z up, Y forward is Tlender's own (no conversion), both ways
    eo.selected_only = false;
    eo.triangulate = false;
    eo.scale = 1;
    eo.forward = IO_AXIS_Y;
    eo.up = IO_AXIS_Z;
    io.scale = 1;
    io.forward = IO_AXIS_Y;
    io.up = IO_AXIS_Z;
    ok = abc_export_file(&s, "tlender_test_abc_opt.abc", &eo, NULL, err, sizeof err);
    scene_init_empty(&r);
    ok = ok && abc_import_file(&r, "tlender_test_abc_opt.abc", &io, NULL, err, sizeof err);
    double worst = 0;
    for (int i = 0; ok && i < s.object_count; i++) {
        int j = abc_t_find(&r, s.objects[i].name);
        worst = j < 0 ? 1e9 : fmax(worst, abc_t_matrix_diff(object_matrix(&s.objects[i]), object_matrix(&r.objects[j])));
    }
    CHECK(ok && worst < 1e-5, "eixos Y/Z: a cena volta igual (%.2g)", worst);
    scene_clear(&r);
    scene_clear(&s);
    abc_cache_close(NULL);
    tl_remove_file("tlender_test_abc_opt.abc");
}

// Truncated files, bytes changed, HDF5 and other files: refused or read, never a crash, the scene unchanged on error.
static void test_abc_damaged(void) {
    char path[512];
    if (!abc_t_ref("character", path, sizeof path)) return;
    FILE* f = tl_fopen(path, "rb");
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = malloc((size_t)n);
    size_t got = fread(d, 1, (size_t)n, f);
    fclose(f);
    uint8_t* w = malloc((size_t)n);
    int refused = 0, read = 0;
    uint32_t seed = 12345;
    for (int t = 0; t < 120 && got == (size_t)n; t++) {
        memcpy(w, d, (size_t)n);
        long len = n;
        if (t < 40) len = 16 + (long)((double)t / 40 * (n - 16)); // truncated
        else
            for (int k = 0; k < 1 + t % 7; k++) { // bytes flipped
                seed = seed * 1103515245u + 12345u;
                w[16 + seed % (uint32_t)(n - 16)] ^= (uint8_t)(1 + (seed >> 16) % 255);
            }
        AbcArchive a;
        char err[256];
        if (!abc_open_memory(&a, w, (uint64_t)len, err, sizeof err)) {
            refused++;
            continue;
        }
        // read every sample of every property, and build every mesh
        const AbcObject* stack[256];
        int sp = 0;
        stack[sp++] = &a.root;
        while (sp) {
            const AbcObject* o = stack[--sp];
            for (int i = 0; i < o->nchildren && sp < 256; i++) stack[sp++] = &o->children[i];
            if (abc_is_mesh(o)) {
                Mesh m;
                mesh_reset(&m);
                float R[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
                AbcFaceSets sets;
                bool sm;
                abc_mesh_build(&a, o, 0.0, R, &m, &sets, &sm);
                mesh_free(&m);
            }
        }
        read++;
        abc_close(&a);
    }
    CHECK(refused + read == 120, "120 arquivos danificados sem falha (%d recusados, %d lidos)", refused, read);
    // Whole importer on a damaged copy: an error leaves the scene as it was
    static Scene s;
    scene_init_default(&s);
    int before = s.object_count;
    FILE* o = tl_fopen("tlender_test_abc_bad.abc", "wb");
    memcpy(w, d, (size_t)n);
    if (o) {
        fwrite(w, 1, (size_t)n / 3, o);
        fclose(o);
    }
    char err[256] = "";
    bool ok = abc_import_file(&s, "tlender_test_abc_bad.abc", NULL, NULL, err, sizeof err);
    CHECK(!ok && err[0] && s.object_count == before, "arquivo cortado: recusado com mensagem (%s)", err);
    static const uint8_t hdf5[16] = { 0x89, 'H', 'D', 'F', '\r', '\n', 0x1a, '\n' };
    o = tl_fopen("tlender_test_abc_bad.abc", "wb");
    if (o) {
        fwrite(hdf5, 1, 16, o);
        fwrite(d, 1, 512, o);
        fclose(o);
    }
    ok = abc_import_file(&s, "tlender_test_abc_bad.abc", NULL, NULL, err, sizeof err);
    CHECK(!ok && strstr(err, "HDF5") && s.object_count == before, "Alembic HDF5: recusado com mensagem (%s)", err);
    scene_clear(&s);
    tl_remove_file("tlender_test_abc_bad.abc");
    free(w);
    free(d);
}

// ---------------------------------------------------------------------------
// abc-export <folder>: the scenes written for tools/abc_verify.py (what Blender must see in each file)
// ---------------------------------------------------------------------------

static void abc_t_write_expected(Scene* s, const char* path, const int* frames, int nframes) {
    FILE* fp = tl_fopen(path, "wb");
    if (!fp) return;
    fprintf(fp, "{\"fps\":%.6g,\"frames\":[", s->fps);
    for (int i = 0; i < nframes; i++) fprintf(fp, "%s%d", i ? "," : "", frames[i]);
    fprintf(fp, "],\"objects\":{");
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        char name[TL_NAME_LEN];
        abc_t_valid_name(name, sizeof name, o->name);
        char parent[TL_NAME_LEN] = "";
        if (o->parent >= 0) abc_t_valid_name(parent, sizeof parent, s->objects[o->parent].name);
        fprintf(fp, "%s", i ? "," : "");
        be_json_str(fp, name);
        fprintf(fp, ":{\"type\":\"%s\",\"parent\":", o->type == OBJ_MESH ? "MESH" : o->type == OBJ_CAMERA ? "CAMERA" : "EMPTY");
        be_json_str(fp, parent);
        if (o->type == OBJ_CAMERA) fprintf(fp, ",\"lens\":%.7g", o->cam_lens_mm);
        if (o->type == OBJ_MESH && o->mesh >= 0) {
            const Mesh* m = &s->meshes[o->mesh];
            fprintf(fp, ",\"faces\":%u,\"smooth\":%s", m->face_count, mesh_smooth_face_count(m) * 2 > m->face_count ? "true" : "false");
        }
        fprintf(fp, "}");
    }
    fprintf(fp, "},\"frame_data\":[");
    for (int fi = 0; fi < nframes; fi++) {
        abc_t_set_frame(s, frames[fi]);
        fprintf(fp, "%s{\"frame\":%d,\"objects\":{", fi ? "," : "", frames[fi]);
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            char name[TL_NAME_LEN];
            abc_t_valid_name(name, sizeof name, o->name);
            mat4 w = object_matrix(o);
            fprintf(fp, "%s", i ? "," : "");
            be_json_str(fp, name);
            fprintf(fp, ":{\"world\":");
            be_json_floats(fp, w.m, 16);
            const Mesh* m = o->type == OBJ_MESH ? object_eval_mesh(s, o) : NULL;
            if (m) {
                fprintf(fp, ",\"verts\":[");
                for (uint32_t v = 0; v < m->vert_count; v++) {
                    vec3 p = mat4_mul_point(w, m->co[v]);
                    fprintf(fp, "%s%.6g,%.6g,%.6g", v ? "," : "", p.x, p.y, p.z);
                }
                fprintf(fp, "]");
            }
            fprintf(fp, "}");
        }
        fprintf(fp, "}}");
    }
    fprintf(fp, "]}\n");
    fclose(fp);
}

static int abc_export_files(const char* dir) {
    static const int frames[] = { 1, 6, 13, 24 };
    int written = 0;
    for (int k = -1; k < BE_SCENES; k++) {
        static Scene s;
        const char* tag = k < 0 ? "autorig_anim" : g_be_scenes[k].tag;
        if (k < 0) abc_t_build_autorig_anim(&s);
        else if (!be_make_scene(&s, &g_be_scenes[k])) continue;
        if (s.fps <= 0) s.fps = 24;
        char abc[512], json[512], err[256] = "";
        snprintf(abc, sizeof abc, "%s/%s.abc", dir, tag);
        snprintf(json, sizeof json, "%s/%s.json", dir, tag);
        IoExportOptions eo;
        io_format_defaults(&g_io_abc, NULL, &eo);
        eo.frame_start = 1;
        eo.frame_end = 24;
        IoReport rep;
        if (abc_export_file(&s, abc, &eo, &rep, err, sizeof err)) {
            abc_t_write_expected(&s, json, frames, 4);
            printf("%-14s %3d objetos, %6d vértices, %3d quadros, %.1f ms\n", tag, rep.objects, rep.vertices, rep.frames,
                   rep.seconds * 1000);
            written++;
        } else {
            printf("%-14s erro: %s\n", tag, err);
        }
        scene_clear(&s);
    }
    return written ? 0 : 1;
}

// ---------------------------------------------------------------------------
// abc-bench: a heavy cache (the 205 k-vertex tube of weights-scene bent by its 24-bone chain over 48 frames)
// ---------------------------------------------------------------------------

static void abc_t_build_heavy(Scene* s, int frames) {
    scene_init_empty(s);
    s->fps = 24;
    add_tube(s, 128, 1600, 8.0f, v3(0, 0, 0));
    add_chain(s, 24, 8.0f, v3(0, 0, 0));
    int mesh_ob = -1, arm_ob = -1;
    for (int i = 0; i < s->object_count; i++) {
        if (s->objects[i].type == OBJ_MESH) mesh_ob = i;
        if (s->objects[i].type == OBJ_ARMATURE) arm_ob = i;
    }
    Armature* a = object_armature(s, &s->objects[arm_ob]);
    // weights by height: each vertex between the two nearest bones of the chain
    Mesh* m = &s->meshes[s->objects[mesh_ob].mesh];
    float len = 8.0f / (float)a->bone_count;
    for (int b = 0; b < a->bone_count; b++) mesh_vgroup_add(m, a->bones[b].name);
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float x = m->co[v].z / len - 0.5f;
        int b0 = (int)floorf(x);
        float t = x - (float)b0;
        if (b0 < 0) b0 = 0, t = 0;
        if (b0 >= a->bone_count - 1) b0 = a->bone_count - 1, t = 0;
        mesh_set_weight(m, b0, v, 1.0f - t);
        if (t > 0) mesh_set_weight(m, b0 + 1, v, t);
    }
    mesh_weights_changed(m);
    s->objects[mesh_ob].deform_modifier = true;
    s->objects[mesh_ob].deform_armature = arm_ob;
    mesh_set_smooth(&s->meshes[s->objects[mesh_ob].mesh], true); // a character: no per-corner normals (as Blender writes it)
    for (int f = 0; f < 3; f++)
        for (int b = 1; b < a->bone_count; b++) {
            float ang = (f == 1 ? 0.12f : f == 2 ? -0.08f : 0.0f) * (b % 2 ? 1.0f : 0.6f);
            float q[4];
            quat_from_axis_angle(v3(1, 0, 0), ang, q);
            memcpy(a->bones[b].quat, q, sizeof q);
            anim_key_bone(s, arm_ob, b, f == 0 ? 1.0f : f == 1 ? frames / 2.0f : (float)frames, KEY_ROT, 0, 0);
            a = object_armature(s, &s->objects[arm_ob]);
        }
    s->frame_start = 1;
    s->frame_end = frames;
    abc_t_set_frame(s, 1);
}

static long abc_t_file_size(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n;
}

static int abc_bench(void) {
    const int frames = 48;
    static Scene s, r;
    abc_t_build_heavy(&s, frames);
    uint32_t verts = 0;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) verts += s.meshes[s.objects[i].mesh].vert_count;
    printf("Cache pesado: %u vértices, %d quadros (%d threads)\n", verts, frames, tl_pool_threads());
    IoExportOptions eo;
    io_format_defaults(&g_io_abc, NULL, &eo);
    eo.frame_start = 1;
    eo.frame_end = frames;
    IoReport rep;
    char err[256] = "";
    double best = 1e9;
    for (int k = 0; k < 2; k++) {
        if (!abc_export_file(&s, "tlender_bench.abc", &eo, &rep, err, sizeof err)) {
            printf("erro: %s\n", err);
            return 1;
        }
        if (rep.seconds < best) best = rep.seconds;
    }
    // the deformation itself (what the export waits for each frame)
    double t0 = tl_time_seconds();
    for (int f = 1; f <= frames; f++) abc_t_set_frame(&s, f);
    double deform = tl_time_seconds() - t0;
    printf("Exportar: %.0f ms (%.1f ms/quadro; a deformação na CPU é %.1f ms/quadro), %.1f MB\n", best * 1000,
           best * 1000 / frames, deform * 1000 / frames, abc_t_file_size("tlender_bench.abc") / 1048576.0);
    best = 1e9;
    for (int k = 0; k < 3; k++) {
        scene_init_empty(&r);
        r.fps = 24;
        abc_cache_close(NULL);
        if (!abc_import_file(&r, "tlender_bench.abc", NULL, &rep, err, sizeof err)) {
            printf("erro: %s\n", err);
            return 1;
        }
        if (rep.seconds < best) best = rep.seconds;
        if (k < 2) scene_clear(&r);
    }
    printf("Importar: %.1f ms (%d vértices)\n", best * 1000, rep.vertices);
    // Playback: every frame read from the mapped file (vertices converted + normals), then the interpolated frames
    int body = -1;
    for (int i = 0; i < r.object_count; i++)
        if (r.objects[i].cache_modifier) body = i;
    if (body < 0) {
        printf("sem cache\n");
        return 1;
    }
    for (int pass = 0; pass < 2; pass++) {
        double total = 0, worst = 0;
        int n = 0;
        for (int loop = 0; loop < 3; loop++)
            for (int f = 1; f <= frames; f++) {
                r.frame_current = f;
                double a = tl_time_seconds();
                scene_evaluate(&r, -1);
                double dt = tl_time_seconds() - a;
                total += dt;
                if (dt > worst) worst = dt;
                n++;
            }
        printf("Reprodução%s: %.2f ms/quadro (pior %.2f ms)\n", pass ? " parada no mesmo quadro" : "", total * 1000 / n,
               worst * 1000);
        if (!pass) { // the same frame again: nothing read
            total = 0;
            n = 0;
            for (int k = 0; k < 100; k++) {
                double a = tl_time_seconds();
                scene_evaluate(&r, -1);
                total += tl_time_seconds() - a;
                n++;
            }
            printf("Mesmo quadro de novo: %.3f ms\n", total * 1000 / n);
            break;
        }
    }
    // Interpolated: the file at every 2nd frame, played at every frame
    eo.frame_step = 2;
    abc_export_file(&s, "tlender_bench2.abc", &eo, &rep, err, sizeof err);
    scene_clear(&r);
    scene_init_empty(&r);
    r.fps = 24;
    abc_import_file(&r, "tlender_bench2.abc", NULL, &rep, err, sizeof err);
    double total = 0;
    for (int f = 1; f <= frames; f++) {
        r.frame_current = f;
        double a = tl_time_seconds();
        scene_evaluate(&r, -1);
        total += tl_time_seconds() - a;
    }
    printf("Reprodução com interpolação (amostras a cada 2 quadros): %.2f ms/quadro\n", total * 1000 / frames);
    scene_clear(&r);
    scene_clear(&s);
    abc_cache_close(NULL);
    tl_remove_file("tlender_bench2.abc");
    return 0;
}

static void test_io_abc_all(void) {
    printf("== Alembic ==\n");
    test_abc_blender_refs();
    test_abc_roundtrip();
    test_abc_tlend();
    test_abc_interpolation();
    test_abc_options();
    test_abc_damaged();
}

static int test_io_abc_main(int argc, char** argv) {
    if (strcmp(argv[1], "abc-dump") == 0 && argc > 2) return abc_t_dump(argv[2]);
    if (strcmp(argv[1], "abc-export") == 0 && argc > 2) return abc_export_files(argv[2]);
    if (strcmp(argv[1], "abc-bench") == 0) return abc_bench();
    test_io_abc_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
