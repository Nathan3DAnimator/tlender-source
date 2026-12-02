#include "mesh_attr.h"

// The .blend "one to one" items (12/11/2026, notas-dev/importar-blend.md): custom properties of every kind (texts,
// arrays, groups, lists, references, Blender 5's system properties), Edge Split and what comes next, against the JSON
// of tools/blend_resto.py (tests/data/blend_resto/vNNN/resto.{blend,json}, one per Blender version).
//
//   tlender_tests blend-resto [pasta]              the checks (import, .tlend and .blend round trips)
//   tlender_tests blend-resto-rt <in> <out.blend>  imports a file and exports it for the same Blender version
//                                                  (tools/blend_resto_all.ps1 compares the two in Blender)

// The JSON's value of a property (tools/blend_resto.py prop_value) against Tlender's; recursive for groups and lists.
static int br_check_props(const Scene* s, int object, const char* bone, const char* group, const JV* props,
                          const char* tag, bool system);

static const char* br_owner(const Scene* s, int object) {
    return object >= 0 && object < s->object_count ? s->objects[object].name : "Scene";
}

static bool br_number_of(const JV* v, double* out) {
    if (!v) return false;
    if (v->type == JNUM || v->type == JBOOL) {
        *out = v->num;
        return true;
    }
    const JV* f = jget(v, "_f");
    if (f) {
        *out = jnum(f, 0);
        return true;
    }
    return false;
}

static int br_check_one(const Scene* s, int object, const char* bone, const char* group, const char* name, const JV* v,
                        const char* tag) {
    int pi = rig_prop_find_in(s, object, bone, group, name);
    CHECK(pi >= 0, "%s: propriedade %s%s em %s/%s", tag, group, name, br_owner(s, object), bone);
    if (pi < 0) return 1;
    const CustomProp* p = &s->rig.props[pi];
    double num;
    int bad = 0;
    if (v && v->type == JSTR) {
        uint32_t len = 0;
        const uint8_t* d = rig_prop_data(s, p, &len);
        bool ok = p->type == PROP_STRING && strlen(v->str) == len && (!len || memcmp(d, v->str, len) == 0);
        CHECK(ok, "%s: texto %s = \"%s\"", tag, name, v->str);
        bad += !ok;
    } else if (v && v->type == JBOOL) {
        bool ok = p->type == PROP_BOOL && (p->value != 0.0f) == (v->num != 0.0);
        CHECK(ok, "%s: booleano %s", tag, name);
        bad += !ok;
    } else if (br_number_of(v, &num)) {
        double got = (p->pflags & PROPF_EXACT) ? p->exact : p->value;
        bool ok = prop_type_is_number(p->type) && fabs(got - num) <= 1e-5 * fmax(1.0, fabs(num));
        CHECK(ok, "%s: número %s = %g (Tlender %g)", tag, name, num, got);
        bad += !ok;
    } else if (jget(v, "_array")) {
        const JV* a = jget(v, "_array");
        int n = 0;
        const double* d = rig_prop_array(s, p, &n);
        bool ok = p->type == PROP_ARRAY && n == jlen(a);
        for (int k = 0; ok && k < n; k++) ok = fabs(d[k] - jnum(jat(a, k), 0)) <= 1e-5 * fmax(1.0, fabs(d[k]));
        const char* tc = jstr(jget(v, "_tc"));
        int want = tc[0] == 'i' ? PROP_INT : tc[0] == 'b' ? PROP_BOOL : PROP_FLOAT;
        ok = ok && p->sub == want && ((tc[0] == 'f') == ((p->pflags & PROPF_SINGLE) != 0));
        CHECK(ok, "%s: array %s (%d valores, tipo %s)", tag, name, jlen(a), tc);
        bad += !ok;
    } else if (jget(v, "_bytes")) {
        const char* hex = jstr(jget(v, "_bytes"));
        uint32_t len = 0;
        const uint8_t* d = rig_prop_data(s, p, &len);
        bool ok = p->type == PROP_STRING && (p->pflags & PROPF_BYTES) && len * 2 == strlen(hex);
        for (uint32_t k = 0; ok && k < len; k++) {
            unsigned x = 0;
            sscanf(hex + 2 * k, "%2x", &x);
            ok = d[k] == x;
        }
        CHECK(ok, "%s: bytes %s", tag, name);
        bad += !ok;
    } else if (jget(v, "_id")) {
        const char* id = jstr(jget(v, "_id")); // "Object:Target"
        const char* colon = strchr(id, ':');
        uint32_t len = 0;
        const uint8_t* d = rig_prop_data(s, p, &len);
        bool ok = p->type == PROP_ID && colon && d && strcmp((const char*)d, colon + 1) == 0;
        CHECK(ok, "%s: referência %s = %s", tag, name, id);
        bad += !ok;
    } else if (jget(v, "_group")) {
        bool ok = p->type == PROP_GROUP;
        CHECK(ok, "%s: grupo %s", tag, name);
        char path[TL_CURVE_PROP_LEN];
        if (ok && rig_prop_path(p, path, sizeof path))
            bad += br_check_props(s, object, bone, path, jget(v, "_group"), tag, false);
        bad += !ok;
    } else if (jget(v, "_list")) {
        const JV* l = jget(v, "_list");
        bool ok = p->type == PROP_LIST && p->list_len == jlen(l);
        CHECK(ok, "%s: lista %s (%d itens, Tlender %d)", tag, name, jlen(l), p->list_len);
        char path[TL_CURVE_PROP_LEN];
        if (ok && rig_prop_path(p, path, sizeof path))
            for (int k = 0; k < jlen(l); k++) {
                char el[TL_CURVE_PROP_LEN + 16];
                snprintf(el, sizeof el, "%s[%d]", path, k);
                bad += br_check_props(s, object, bone, el, jget(jat(l, k), "_group"), tag, false);
            }
        bad += !ok;
    }
    return bad;
}

static int br_check_props(const Scene* s, int object, const char* bone, const char* group, const JV* props,
                          const char* tag, bool system) {
    int bad = 0, want = 0;
    for (int i = 0; props && props->type == JOBJ && i < props->count; i++) {
        const char* k = props->keys[i];
        size_t kl = strlen(k);
        if (kl > 3 && strcmp(k + kl - 3, "@ui") == 0) continue;
        bool sys = strncmp(k, "sys:", 4) == 0;
        if (sys != system && !group[0]) continue;
        want++;
        bad += br_check_one(s, object, bone, group, sys ? k + 4 : k, props->items[i], tag);
    }
    // nothing more than the file had (at this level)
    int have = 0;
    for (int i = 0; i < s->rig.prop_count; i++) {
        const CustomProp* p = &s->rig.props[i];
        if (object == TL_OWNER_SCENE && !group[0] && strcmp(p->name, "cycles") == 0) continue; // the render settings
        if (p->object == object && strcmp(p->bone, bone) == 0 && strcmp(p->group, group) == 0 &&
            (group[0] || ((p->pflags & PROPF_SYSTEM) != 0) == system))
            have++;
    }
    CHECK(have == want, "%s: %s/%s %s: %d propriedades (o Blender tem %d)", tag, br_owner(s, object), bone, group,
          have, want);
    return bad + (have != want);
}

// Every object's and pose bone's properties of the JSON
static int br_check_all_props(const Scene* s, const JV* j, const char* tag) {
    const JV* obs = jget(j, "objects");
    int bad = 0;
    for (int i = 0; i < jlen(obs); i++) {
        int oi = bi_find_object(s, obs->keys[i]);
        if (oi < 0) continue;
        const JV* o = obs->items[i];
        bad += br_check_props(s, oi, "", "", jget(o, "props"), tag, false);
        bad += br_check_props(s, oi, "", "", jget(o, "props"), tag, true);
        const JV* pbs = jget(o, "pose_bones");
        for (int b = 0; b < jlen(pbs); b++) {
            bad += br_check_props(s, oi, pbs->keys[b], "", jget(pbs->items[b], "props"), tag, false);
            bad += br_check_props(s, oi, pbs->keys[b], "", jget(pbs->items[b], "props"), tag, true);
        }
    }
    const JV* scs = jget(j, "scenes"); // the scene's (without Cycles' group: the render settings)
    for (int i = 0; i < jlen(scs) && i < 1; i++) {
        JV* props = jget(scs->items[i], "props");
        for (int k = 0; props && k < props->count; k++)
            if (strcmp(props->keys[k], "cycles") == 0 || strcmp(props->keys[k], "sys:cycles") == 0 ||
                strcmp(props->keys[k], "cycles@ui") == 0)
                strcpy(props->keys[k], "c@ui"); // skipped like the UI data
        bad += br_check_props(s, TL_OWNER_SCENE, "", "", props, tag, false);
        bad += br_check_props(s, TL_OWNER_SCENE, "", "", props, tag, true);
    }
    return bad;
}

static bool br_import(Scene* s, const char* path, BlendImport* imp) {
    scene_init_empty(s);
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    opt.append = false;
    char err[256] = "";
    bool ok = blend_import_file(s, path, &opt, imp, err, sizeof err);
    if (!ok) printf("  erro ao importar %s: %s\n", path, err);
    return ok;
}

// Edge Split: the modifier's settings, and the evaluated mesh as Blender's (vertices, faces)
static void br_check_mods(Scene* s, const JV* j, const char* tag) {
    const JV* obs = jget(j, "objects");
    scene_evaluate(s, -1);
    for (int i = 0; i < jlen(obs); i++) {
        int oi = bi_find_object(s, obs->keys[i]);
        const JV* o = obs->items[i];
        const JV* mods = jget(o, "modifiers");
        for (int k = 0; oi >= 0 && k < jlen(mods); k++) {
            const JV* m = jat(mods, k);
            if (strcmp(jstr(jget(m, "type")), "EDGE_SPLIT") != 0) continue;
            int mi = mods_find(s, oi, MOD_EDGE_SPLIT);
            CHECK(mi >= 0, "%s: %s tem Edge Split", tag, obs->keys[i]);
            if (mi < 0) continue;
            const EdgeSplitSettings* es = &s->mods.items[mi].esplit;
            CHECK(fabsf(es->angle - jf(m, "split_angle", 0)) < 1e-5f && es->use_angle == jbool(jget(m, "use_edge_angle")) &&
                      es->use_sharp == jbool(jget(m, "use_edge_sharp")),
                  "%s: Edge Split de %s (ângulo, opções)", tag, obs->keys[i]);
        }
        const JV* ev = jget(o, "eval");
        if (oi < 0 || !ev) continue;
        const Mesh* em = object_eval_mesh(s, &s->objects[oi]);
        CHECK(em && (int)em->vert_count == (int)jf(ev, "verts", -1) && (int)em->face_count == (int)jf(ev, "faces", -1),
              "%s: %s avaliado: %d vértices, %d faces (o Blender: %d, %d)", tag, obs->keys[i], em ? (int)em->vert_count : -1,
              em ? (int)em->face_count : -1, (int)jf(ev, "verts", -1), (int)jf(ev, "faces", -1));
    }
}

// The mesh data of the JSON's meshes: UV maps (names, order, render one), attributes (domain, type, sums), color
// attributes, custom normals (each corner's normal after the evaluation), loose edges
static const char* br_type_of(const MeshAttr* a) {
    static const char* const names[] = { "FLOAT", "BOOLEAN", "INT8", "INT16_2D", "INT", "INT32_2D", "FLOAT", "FLOAT2",
                                         "FLOAT_VECTOR", "FLOAT4X4", "BYTE_COLOR", "FLOAT_COLOR", "QUATERNION" };
    return a->btype < sizeof names / sizeof names[0] ? names[a->btype] : "?";
}

static void br_check_mesh(Scene* s, const JV* j, const char* tag) {
    static const char* const doms[] = { "POINT", "CORNER", "FACE", "EDGE" };
    const JV* obs = jget(j, "objects");
    scene_evaluate(s, -1);
    for (int i = 0; i < jlen(obs); i++) {
        const JV* me = jget(obs->items[i], "mesh");
        int oi = bi_find_object(s, obs->keys[i]);
        if (!me || oi < 0 || s->objects[oi].mesh < 0) continue;
        Mesh* m = &s->meshes[s->objects[oi].mesh];
        const char* on = obs->keys[i];
        // UV maps: the main one (Mesh.uv) and the others in the file's order
        const JV* uvs = jget(me, "uv_layers");
        char got[512] = "";
        int nuv = 0;
        for (int pass = 0; pass < 3; pass++)
            for (int k = (pass == 1 ? -1 : 0); k < (m->attrs ? m->attrs->count : 0); k++) {
                if (pass == 1) {
                    if (mesh_has_uv(m)) snprintf(got + strlen(got), sizeof got - strlen(got), "%s;", mesh_uv_name(m)), nuv++;
                    break;
                }
                const MeshAttr* a = &m->attrs->items[k];
                if (a->domain != MESH_ATTR_CORNER || a->btype != MATTR_B_FLOAT2) continue;
                if ((pass == 0) != ((a->flags & MATTR_UV_BEFORE_MAIN) != 0)) continue;
                snprintf(got + strlen(got), sizeof got - strlen(got), "%s;", a->name), nuv++;
            }
        char want[512] = "";
        for (int k = 0; k < jlen(uvs); k++) snprintf(want + strlen(want), sizeof want - strlen(want), "%s;", jstr(jat(uvs, k)));
        CHECK(strcmp(got, want) == 0, "%s: %s mapas UV \"%s\" (o Blender: \"%s\")", tag, on, got, want);
        const char* rnd = jstr(jget(me, "uv_active_render"));
        CHECK(!rnd[0] || strcmp(rnd, mesh_uv_name(m)) == 0, "%s: %s UV de render %s", tag, on, rnd);
        // attributes
        const JV* at = jget(me, "attributes");
        const JV* sums = jget(me, "attribute_sums");
        for (int k = 0; k < jlen(at); k++) {
            const char* name = at->keys[k];
            const char* dt = jstr(at->items[k]);
            if (strcmp(name, "material_index") == 0 || strncmp(name, "sharp_", 6) == 0) continue;
            if (strcmp(name, "crease_edge") == 0 || strcmp(name, "bevel_weight_edge") == 0) { // Tlender's own arrays
                bool cr = name[0] == 'c';
                double sum = 0;
                for (uint32_t e = 0; e < m->edge_count; e++) sum += cr ? mesh_edge_crease(m, e) : mesh_edge_bweight(m, e);
                double want_s = jnum(jget(sums, name), 0);
                CHECK(fabs(sum - want_s) < 1e-4, "%s: %s %s soma %g (o Blender: %g)", tag, on, name, sum, want_s);
                continue;
            }
            const MeshAttr* a = mesh_attr_find(m, name);
            bool is_uv = strncmp(dt, "CORNER:FLOAT2", 13) == 0 && (strcmp(name, mesh_uv_name(m)) == 0);
            if (is_uv) continue;
            char have[64] = "-";
            if (a) snprintf(have, sizeof have, "%s:%s", doms[a->domain], br_type_of(a));
            CHECK(a && strcmp(have, dt) == 0, "%s: %s atributo %s %s (Tlender %s)", tag, on, name, dt, have);
            const JV* sv = jget(sums, name);
            if (!a || !sv) continue;
            int nc = sv->type == JARR ? jlen(sv) : 1;
            for (int c = 0; c < nc && c < a->comps; c++) {
                double want_s = sv->type == JARR ? jnum(jat(sv, c), 0) : jnum(sv, 0), sum = 0;
                for (uint32_t e = 0; e < a->count; e++) {
                    float v = a->data[(size_t)e * a->comps + c];
                    sum += v;
                }
                CHECK(fabs(sum - want_s) < 1e-3 * fmax(1.0, fabs(want_s)), "%s: %s atributo %s soma[%d] %g (o Blender: %g)", tag, on,
                      name, c, sum, want_s);
            }
        }
        // color attributes: names, order
        const JV* cols = jget(me, "color_attributes");
        char cg[512] = "", cw[512] = "";
        for (int k = 0; m->attrs && k < m->attrs->count; k++)
            if (m->attrs->items[k].is_color && mesh_attr_find(m, m->attrs->items[k].name))
                snprintf(cg + strlen(cg), sizeof cg - strlen(cg), "%s;", m->attrs->items[k].name);
        for (int k = 0; k < jlen(cols); k++) snprintf(cw + strlen(cw), sizeof cw - strlen(cw), "%s;", jstr(jat(cols, k)));
        CHECK(strcmp(cg, cw) == 0, "%s: %s atributos de cor \"%s\" (o Blender: \"%s\")", tag, on, cg, cw);
        // custom normals
        bool cn = jbool(jget(me, "custom_normals"));
        CHECK(cn == mesh_has_custom_normals(m), "%s: %s normais customizadas %d", tag, on, cn);
        const JV* cns = jget(me, "corner_normals");
        const Mesh* em = object_eval_mesh(s, &s->objects[oi]);
        if (cn && cns && em && em->rvert_count == em->loop_count && (int)em->loop_count == jlen(cns)) {
            float worst = 0.0f;
            for (int l = 0; l < jlen(cns); l++) {
                const JV* n = jat(cns, l);
                for (int c = 0; c < 3; c++) worst = fmaxf(worst, fabsf(em->rverts[l].nrm[c] - (float)jnum(jat(n, c), 0)));
            }
            CHECK(worst < 2e-3f, "%s: %s normais dos cantos como no Blender (diferença %g)", tag, on, worst);
        }
        CHECK((int)m->loose_count == (int)jf(me, "loose_edges", 0), "%s: %s %d arestas soltas (o Blender: %d)", tag, on,
              (int)m->loose_count, (int)jf(me, "loose_edges", 0));
    }
}

// The evaluated pose of the small rigs (constraints in every space, the Custom one too) against Blender's
static void br_check_pose(Scene* s, const JV* j, const char* tag) {
    const JV* obs = jget(j, "objects");
    scene_evaluate(s, -1);
    for (int i = 0; i < jlen(obs); i++) {
        const JV* pbs = jget(obs->items[i], "pose_bones");
        int oi = bi_find_object(s, obs->keys[i]);
        if (!pbs || oi < 0 || s->objects[oi].armature < 0) continue;
        const Armature* a = &s->armatures[s->objects[oi].armature];
        for (int k = 0; k < jlen(pbs); k++) {
            const JV* pm = jget(pbs->items[k], "pose_matrix");
            int bi = armature_find_bone(a, pbs->keys[k]);
            if (!pm || bi < 0) continue;
            float worst = 0.0f;
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++)
                    worst = fmaxf(worst, fabsf(a->bones[bi].pose.m[c * 4 + r] - (float)jnum(jat(pm, r * 4 + c), 0)));
            CHECK(worst < 1e-4f, "%s: %s/%s pose como no Blender (diferença %g)", tag, obs->keys[i], pbs->keys[k], worst);
        }
    }
}

static void br_test_version(const char* dir, const char* ver) {
    char path[700], jpath[700], tag[64];
    snprintf(path, sizeof path, "%s/v%s/resto.blend", dir, ver);
    snprintf(jpath, sizeof jpath, "%s/v%s/resto.json", dir, ver);
    snprintf(tag, sizeof tag, "resto v%s", ver);
    JV* j = j_load(jpath);
    if (!j) {
        printf("  (sem %s)\n", jpath);
        return;
    }
    Scene s;
    BlendImport imp;
    if (!br_import(&s, path, &imp)) {
        CHECK(false, "%s: importa", tag);
        j_free(j);
        return;
    }
    CHECK(imp.ignored_props == 0, "%s: nenhuma propriedade ignorada (%d)", tag, imp.ignored_props);
    br_check_all_props(&s, j, tag);
    br_check_mods(&s, j, tag);
    br_check_mesh(&s, j, tag);
    br_check_pose(&s, j, tag);

    // .tlend: the same properties after saving and reading
    char tpath[700];
    snprintf(tpath, sizeof tpath, "blend_resto_%s.tlend", ver);
    char err[256] = "";
    View3D view;
    view3d_init(&view);
    CHECK(scene_save_file(&s, &view, tpath, err, sizeof err), "%s: grava o .tlend (%s)", tag, err);
    Scene t;
    scene_init_empty(&t);
    if (scene_load_file(&t, NULL, tpath, err, sizeof err)) {
        char t2[80];
        snprintf(t2, sizeof t2, "%s .tlend", tag);
        br_check_all_props(&t, j, t2);
        br_check_mods(&t, j, t2);
        br_check_mesh(&t, j, t2);
        br_check_pose(&t, j, t2);
    } else {
        CHECK(false, "%s: lê o .tlend (%s)", tag, err);
    }
    scene_clear(&t);

    // .blend exported for the same version, read again: the same
    char bpath[700];
    snprintf(bpath, sizeof bpath, "blend_resto_%s.blend", ver);
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    eo.target_version = imp.version >= 503 ? 503 : imp.version;
    BlendExportReport rep;
    bool exported = blend_export_file(&s, bpath, &eo, &rep, err, sizeof err);
    CHECK(exported, "%s: exporta (%s)", tag, err);
    if (exported) {
        Scene r;
        BlendImport imp2;
        if (br_import(&r, bpath, &imp2)) {
            char t2[80];
            snprintf(t2, sizeof t2, "%s exportado", tag);
            br_check_all_props(&r, j, t2);
            br_check_mods(&r, j, t2);
            br_check_mesh(&r, j, t2);
            br_check_pose(&r, j, t2);
            blend_import_free(&imp2);
        }
        scene_clear(&r);
    }
    blend_import_free(&imp);
    scene_clear(&s);
    j_free(j);
}

static void test_blend_resto(const char* dir) {
    char def[600];
    if (!dir) {
        snprintf(def, sizeof def, "%s/tests/data/blend_resto", TLENDER_SOURCE_DIR);
        dir = def;
    }
    static const char* const versions[] = { "400", "402", "405", "500", "501", "503" };
    for (int i = 0; i < 6; i++) br_test_version(dir, versions[i]);
}

// Import, then export for the version the file was written by (the newest target for newer files)
static int blend_resto_rt(const char* in, const char* out) {
    Scene s;
    BlendImport imp;
    if (!br_import(&s, in, &imp)) return 1;
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    int best = -1;
    for (int i = 0; i < blend_export_target_count(); i++) { // the newest target not newer than the file
        int v = blend_export_target(i)->version;
        if (v <= imp.version && (best < 0 || v > blend_export_target(best)->version)) best = i;
    }
    if (best < 0) best = blend_export_default_target();
    eo.target_version = blend_export_target(best)->version;
    BlendExportReport rep;
    char err[256] = "";
    bool ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
    printf("BLEND_RESTO_RT %s -> %s (Blender %d): %s\n", in, out, eo.target_version, ok ? "ok" : err);
    if (ok && rep.warnings[0]) printf("avisos: %s\n", rep.warnings);
    blend_import_free(&imp);
    scene_clear(&s);
    return ok ? 0 : 1;
}
