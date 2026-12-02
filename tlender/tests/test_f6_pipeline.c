// F6 Pipeline: the round trip of FBX, USD, Alembic and glTF with Blender (notas-dev/f6-pipeline.md). Included by
// test_core.c. Two modes:
//   tlender_tests f6-dump <in> <out.json> [<export>...]   imports a file (.blend or an interchange format), writes what
//     Tlender has (the schema of tools/f6_common.py) and exports the scene to each <export> path (by its extension);
//     tools/f6_pipeline.py compares it with what Blender sees.
//   tlender_tests f6   the regression tests of the defects found that way (no Blender needed).

static const int F6_FRAMES[] = { 1, 7, 13, 19, 24 };
#define F6_NFRAMES 5

static bool f6_load(Scene* s, const char* path) {
    char err[256] = "";
    const char* dot = strrchr(path, '.');
    if (dot && strcmp(dot, ".blend") == 0) {
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        static char texdir[1100];
        snprintf(texdir, sizeof texdir, "%s_textures", path);
        opt.textures_dir = texdir;
        opt.append = false;
        BlendImport imp;
        memset(&imp, 0, sizeof imp);
        bool ok = blend_import_file(s, path, &opt, &imp, err, sizeof err);
        if (!ok) printf("%s: %s\n", path, err);
        blend_import_free(&imp);
        return ok;
    }
    const IoFormat* f = io_format_for_path(path);
    if (!f || !f->import_file) {
        printf("%s: sem importador\n", path);
        return false;
    }
    IoImportOptions opt;
    io_format_defaults(f, &opt, NULL);
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    scene_init_empty(s);
    if (!f->import_file(s, path, &opt, &rep, err, sizeof err)) {
        printf("%s: %s\n", path, err);
        return false;
    }
    if (rep.warnings[0]) printf("avisos de %s:\n%s\n", path, rep.warnings);
    return true;
}

static bool f6_save(Scene* s, const char* path) {
    char err[256] = "";
    const IoFormat* f = io_format_for_path(path);
    if (!f || !f->export_file) {
        printf("%s: sem exportador\n", path);
        return false;
    }
    IoExportOptions eo;
    io_format_defaults(f, NULL, &eo);
    // the whole test scene: what a window with everything ticked would write
    eo.cameras = eo.lights = eo.animation = eo.armatures = eo.materials = eo.uvs = eo.normals = true;
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    if (!f->export_file(s, path, &eo, &rep, err, sizeof err)) {
        printf("%s: %s\n", path, err);
        return false;
    }
    if (rep.warnings[0]) printf("avisos de %s:\n%s\n", path, rep.warnings);
    return true;
}

static void f6_mat(FILE* fp, mat4 m) { // row-major, like Blender's matrices
    fputc('[', fp);
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) fprintf(fp, "%s%.7g", r || c ? "," : "", m.m[c * 4 + r]);
    fputc(']', fp);
}

static void f6_vec(FILE* fp, vec3 p) { fprintf(fp, "[%.7g,%.7g,%.7g]", p.x, p.y, p.z); }

static void f6_eval(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_evaluate(s, -1);
}

static const char* f6_base_name(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

static void f6_tex(FILE* fp, const char* input, const IoTexture* t, bool* first) {
    if (!t->path[0]) return;
    fprintf(fp, "%s\"%s\":", *first ? "" : ",", input);
    *first = false;
    be_json_str(fp, f6_base_name(t->path));
}

static bool f6_dump(Scene* s, const char* path) {
    FILE* fp = tl_fopen(path, "w");
    if (!fp) return false;
    f6_eval(s, F6_FRAMES[0]);
    fprintf(fp, "{\"fps\":%.7g,\"range\":[%d,%d],\"objects\":{", s->fps, s->frame_start, s->frame_end);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        static const char* const types[] = { "MESH", "CAMERA", "LIGHT", "ARMATURE", "EMPTY", "CURVE", "HAIR", "VOLUME" };
        fprintf(fp, "%s\n", i ? "," : "");
        be_json_str(fp, o->name);
        fprintf(fp, ":{\"type\":\"%s\",\"parent\":", types[o->type]);
        be_json_str(fp, o->parent >= 0 ? s->objects[o->parent].name : "");
        fprintf(fp, ",\"parent_bone\":");
        be_json_str(fp, o->parent >= 0 && o->parent_type == PARENT_BONE ? o->parent_bone : "");
        if (o->type == OBJ_MESH) {
            const Mesh* m = &s->meshes[o->mesh];
            // rest: the stored vertices (the Basis) under the object's matrix at the first frame
            f6_eval(s, F6_FRAMES[0]);
            mat4 w = object_matrix(o);
            fprintf(fp, ",\"mesh\":{\"rest\":[");
            for (uint32_t v = 0; v < m->vert_count; v++) {
                if (v) fputc(',', fp);
                f6_vec(fp, mat4_mul_point(w, m->co[v]));
            }
            fprintf(fp, "],\"faces\":[");
            for (uint32_t f = 0; f < m->face_count; f++) {
                int slot = m->face_mat[f];
                int mat = slot < o->slot_count ? o->mat_slots[slot] : -1;
                fprintf(fp, "%s{\"s\":%d,\"m\":", f ? "," : "", (m->fflag[f] & MESH_FACE_SMOOTH) != 0);
                be_json_str(fp, mat >= 0 ? s->materials[mat].name : "");
                fprintf(fp, ",\"v\":[");
                for (uint32_t k = 0; k < m->face_size[f]; k++) fprintf(fp, "%s%u", k ? "," : "", m->loops[m->face_start[f] + k]);
                fprintf(fp, "],\"uv\":[");
                for (uint32_t k = 0; k < m->face_size[f]; k++) {
                    const float* uv = m->uv[m->face_start[f] + k];
                    fprintf(fp, "%s[%.6g,%.6g]", k ? "," : "", uv[0], uv[1]);
                }
                fprintf(fp, "]}");
            }
            fprintf(fp, "],\"weights\":{");
            for (int g = 0; g < m->vgroup_count; g++) {
                if (g) fputc(',', fp);
                be_json_str(fp, m->vgroups[g].name);
                fprintf(fp, ":[");
                for (uint32_t v = 0; v < m->vert_count; v++) fprintf(fp, "%s%.6g", v ? "," : "", m->vgroups[g].w[v]);
                fputc(']', fp);
            }
            fprintf(fp, "},\"shape_keys\":[");
            if (m->sk)
                for (int k = 0; k < m->sk->count; k++) {
                    if (k) fputc(',', fp);
                    be_json_str(fp, m->sk->keys[k].name);
                }
            fprintf(fp, "],\"eval\":{");
            for (int k = 0; k < F6_NFRAMES; k++) {
                f6_eval(s, F6_FRAMES[k]);
                const Mesh* e = object_eval_mesh(s, o);
                mat4 we = object_matrix(o);
                fprintf(fp, "%s\"%d\":[", k ? "," : "", F6_FRAMES[k]);
                // the evaluated mesh keeps the stored one's vertex order
                if (e && e->vert_count == m->vert_count)
                    for (uint32_t v = 0; v < e->vert_count; v++) {
                        if (v) fputc(',', fp);
                        f6_vec(fp, mat4_mul_point(we, e->co[v]));
                    }
                fputc(']', fp);
            }
            fprintf(fp, "}}");
        } else if (o->type == OBJ_CAMERA) {
            fprintf(fp, ",\"camera\":{\"lens\":%.7g}", o->cam_lens_mm);
        } else if (o->type == OBJ_LIGHT) {
            static const char* const lt[] = { "POINT", "SUN", "SPOT", "AREA" };
            fprintf(fp, ",\"light\":{\"type\":\"%s\",\"energy\":%.7g,\"color\":[%.6g,%.6g,%.6g]", lt[o->light_type & 3],
                    o->light_power_w, o->light_color[0], o->light_color[1], o->light_color[2]);
            if (o->light_type == LIGHT_SPOT) fprintf(fp, ",\"spot_size\":%.6g,\"spot_blend\":%.6g", o->light_spot_size, o->light_spot_blend);
            if (o->light_type == LIGHT_AREA) fprintf(fp, ",\"size\":%.6g", o->light_size);
            fputc('}', fp);
        } else if (o->type == OBJ_ARMATURE) {
            fprintf(fp, ",\"bones\":{");
            int nb = s->armatures[o->armature].bone_count;
            for (int b = 0; b < nb; b++) {
                const Armature* a = &s->armatures[o->armature];
                if (b) fputc(',', fp);
                be_json_str(fp, a->bones[b].name);
                fprintf(fp, ":{\"parent\":");
                be_json_str(fp, a->bones[b].parent >= 0 ? a->bones[a->bones[b].parent].name : "");
                fprintf(fp, ",\"eval\":{");
                for (int k = 0; k < F6_NFRAMES; k++) {
                    f6_eval(s, F6_FRAMES[k]);
                    a = &s->armatures[o->armature];
                    const Bone* bn = &a->bones[b];
                    mat4 w = mat4_mul(object_matrix(o), bn->pose);
                    float len = v3_len(v3_sub(bn->tail, bn->head));
                    fprintf(fp, "%s\"%d\":[", k ? "," : "", F6_FRAMES[k]);
                    f6_vec(fp, mat4_mul_point(w, v3(0, 0, 0)));
                    fputc(',', fp);
                    f6_vec(fp, mat4_mul_point(w, v3(0, len, 0)));
                    fputc(']', fp);
                }
                fprintf(fp, "}}");
            }
            fputc('}', fp);
        }
        fprintf(fp, ",\"world\":{");
        for (int k = 0; k < F6_NFRAMES; k++) {
            f6_eval(s, F6_FRAMES[k]);
            fprintf(fp, "%s\"%d\":", k ? "," : "", F6_FRAMES[k]);
            f6_mat(fp, object_matrix(o));
        }
        fprintf(fp, "}}");
    }
    fprintf(fp, "},\n\"materials\":{");
    for (int i = 0; i < s->material_count; i++) {
        IoPbr p;
        io_pbr_from_material(&s->materials[i], &p);
        if (i) fputc(',', fp);
        be_json_str(fp, s->materials[i].name);
        fprintf(fp, ":{\"base_color\":[%.6g,%.6g,%.6g],\"metallic\":%.6g,\"roughness\":%.6g,\"textures\":{", p.base_color[0],
                p.base_color[1], p.base_color[2], p.metallic, p.roughness);
        bool first = true;
        f6_tex(fp, "base_color", &p.base_color_tex, &first);
        f6_tex(fp, "metallic", &p.metallic_tex, &first);
        f6_tex(fp, "roughness", &p.roughness_tex, &first);
        f6_tex(fp, "normal", &p.normal_tex, &first);
        fprintf(fp, "}}");
    }
    fprintf(fp, "}}\n");
    f6_eval(s, F6_FRAMES[0]);
    fclose(fp);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Regressions (no Blender): the defects the round trip found
// ---------------------------------------------------------------------------------------------------------------------

// A tube with a shape key "Subir" keyed 0 (frame 1) -> 1 (frame 11) -> 0.25 (frame 21); skinned: on a bone chain too.
static int f6_morph_scene(Scene* s, bool animated, bool skinned) {
    scene_init_empty(s);
    s->frame_start = 1;
    s->frame_end = 21;
    s->fps = 24;
    int ob = add_tube(s, 12, 8, 2.0f, v3(0, 0, 0));
    snprintf(s->objects[ob].name, sizeof s->objects[ob].name, "Forma");
    if (skinned) {
        int arm = add_chain(s, 2, 2.0f, v3(0, 0, 0));
        snprintf(s->objects[arm].name, sizeof s->objects[arm].name, "Rig");
        Armature* a = object_armature(s, &s->objects[arm]);
        armature_update(a);
        armature_create_weights(a, mat4_identity(), &s->meshes[s->objects[ob].mesh], WEIGHTS_AUTO);
        scene_set_parent(s, ob, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
        s->objects[ob].deform_modifier = true;
        s->objects[ob].deform_armature = arm;
    }
    Mesh* m = &s->meshes[s->objects[ob].mesh];
    shapekey_add(m, "Basis", false);
    int k = shapekey_add(m, "Subir", false);
    vec3* p = malloc(sizeof *p * m->vert_count);
    for (uint32_t v = 0; v < m->vert_count; v++) p[v] = v3(m->co[v].x * 1.5f, m->co[v].y * 1.5f, m->co[v].z + 0.2f);
    shapekey_set_positions(m, k, p);
    free(p);
    if (animated) {
        char path[TL_CURVE_PROP_LEN];
        shapekey_value_path("Subir", path, sizeof path);
        anim_key_prop(s, ob, "", path, 0.0f, 1.0f, 0);
        anim_key_prop(s, ob, "", path, 1.0f, 11.0f, 0);
        anim_key_prop(s, ob, "", path, 0.25f, 21.0f, 0);
    } else {
        shapekey_set_value(m, k, 0.5f);
    }
    f6_eval(s, 1);
    return ob;
}

static int f6_find_mesh(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH && strncmp(s->objects[i].name, name, strlen(name)) == 0) return i;
    return -1;
}

// The farthest a vertex of one evaluated mesh is from every vertex of the other (world space; the formats may split
// vertices), over the frames.
static float f6_shape_diff(Scene* a, int oa, Scene* b, int ob) {
    float worst = 0.0f;
    const int frames[4] = { 1, 6, 11, 21 };
    for (int f = 0; f < 4; f++) {
        f6_eval(a, frames[f]);
        f6_eval(b, frames[f]);
        const Mesh* ma = object_eval_mesh(a, &a->objects[oa]);
        const Mesh* mb = object_eval_mesh(b, &b->objects[ob]);
        mat4 wa = object_matrix(&a->objects[oa]), wb = object_matrix(&b->objects[ob]);
        for (int dir = 0; dir < 2; dir++) {
            const Mesh* x = dir ? mb : ma;
            const Mesh* y = dir ? ma : mb;
            mat4 wx = dir ? wb : wa, wy = dir ? wa : wb;
            for (uint32_t i = 0; i < x->vert_count; i++) {
                vec3 p = mat4_mul_point(wx, x->co[i]);
                float best = 1e9f;
                for (uint32_t j = 0; j < y->vert_count; j++) best = fminf(best, v3_len(v3_sub(p, mat4_mul_point(wy, y->co[j]))));
                worst = fmaxf(worst, best);
            }
        }
    }
    return worst;
}

static void f6_morph_roundtrip(const char* file, bool animated, bool skinned, const char* tag) {
    Scene src, got;
    memset(&src, 0, sizeof src);
    memset(&got, 0, sizeof got);
    int so = f6_morph_scene(&src, animated, skinned);
    bool ok = f6_save(&src, file) && f6_load(&got, file);
    CHECK(ok, "%s: exportar e importar", tag);
    int go = ok ? f6_find_mesh(&got, "Forma") : -1;
    CHECK(go >= 0, "%s: a malha voltou", tag);
    if (go >= 0) {
        float d = f6_shape_diff(&src, so, &got, go);
        CHECK(d < 2e-4f, "%s: vértices nos quadros 1, 6, 11 e 21 (pior %g)", tag, d);
        const Mesh* m = &got.meshes[got.objects[go].mesh];
        CHECK(m->fflag || !m->face_count, "%s: a malha tem as marcas de sombreamento por face", tag);
        if (!animated) CHECK(m->sk && m->sk->count == 2, "%s: chaves paradas voltam como shape keys", tag);
    }
    scene_clear(&src);
    scene_clear(&got);
}

static int f6_sock(int type, const char* name, bool output) {
    const NodeDef* d = node_def(type);
    for (int i = 0; i < (output ? d->nout : d->nin); i++)
        if (strcmp(output ? d->out[i].name : d->in[i].name, name) == 0) return i;
    return -1;
}

// A material with textures under constant factors (as the glTF importer builds them): the formats that read it through
// io_pbr_from_material keep the textures.
static void f6_test_factor_textures(void) {
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "Fatores");
    snprintf(p.base_color_tex.path, sizeof p.base_color_tex.path, "cor.png");
    snprintf(p.metallic_tex.path, sizeof p.metallic_tex.path, "mr.png");
    p.metallic_tex.channel = 2;
    p.metallic_tex.non_color = true;
    int mi = io_material_from_pbr(&s, &p);
    CHECK(mi >= 0, "material com texturas");
    if (mi >= 0) {
        NodeTree* t = s.materials[mi].tree;
        int bsdf = nodetree_surface_principled(t);
        for (int pass = 0; pass < 2; pass++) {
            int in = f6_sock(NODE_BSDF_PRINCIPLED, pass ? "Base Color" : "Metallic", false);
            int l = nodetree_input_link(t, bsdf, in);
            CHECK(l >= 0, "entrada %d com textura", pass);
            if (l < 0) continue;
            NodeLink lk = t->links[l];
            int n = nodetree_add_node(t, pass ? NODE_MIX : NODE_MATH, 0, 0);
            int a = 0, b = 1, out = 0;
            if (pass) {
                t->nodes[n].prop[0] = MIX_DATA_COLOR;
                t->nodes[n].prop[1] = BLEND_MUL;
                t->nodes[n].in[f6_sock(NODE_MIX, "Factor", false)][0] = 1.0f;
                a = f6_sock(NODE_MIX, "A_Color", false);
                b = f6_sock(NODE_MIX, "B_Color", false);
                out = f6_sock(NODE_MIX, "Result_Color", true);
            } else {
                t->nodes[n].prop[0] = MATH_MULTIPLY;
            }
            for (int c = 0; c < 3; c++) t->nodes[n].in[b][c] = 0.3f;
            nodetree_unlink_input(t, bsdf, in);
            CHECK(nodetree_link(t, lk.from, lk.from_sock, n, a) && nodetree_link(t, n, out, bsdf, in), "fator %d ligado", pass);
        }
        IoPbr r;
        io_pbr_from_material(&s.materials[mi], &r);
        CHECK(strcmp(r.metallic_tex.path, "mr.png") == 0 && r.metallic_tex.channel == 2,
              "textura metálica sob um fator continua (%s, canal %d)", r.metallic_tex.path, r.metallic_tex.channel);
        CHECK(strcmp(r.base_color_tex.path, "cor.png") == 0, "textura de cor sob um fator continua (%s)", r.base_color_tex.path);
        CHECK(r.approximated, "o fator perdido é avisado (aproximado)");
    }
    scene_clear(&s);
}

static void test_f6_pipeline_all(void) {
    printf("-- F6: ida e volta (shape keys no Alembic e no glTF, texturas sob fatores)\n");
    // Alembic: shape keys without an armature were written once (the animation was lost)
    f6_morph_roundtrip("tlender_test_f6_morph.abc", true, false, "abc, shape key animada");
    f6_morph_roundtrip("tlender_test_f6_morph_parado.abc", false, false, "abc, shape key parada");
    // glTF: the weights of a skinned mesh (moved under its armature on import) were dropped
    f6_morph_roundtrip("tlender_test_f6_morph.glb", true, true, "glb, shape key animada com skin");
    f6_test_factor_textures();
}

static int test_f6_main(int argc, char** argv) {
    if (strcmp(argv[1], "f6-dump") == 0) {
        if (argc < 4) {
            printf("uso: tlender_tests f6-dump <entrada> <saida.json> [<exportar>...]\n");
            return 1;
        }
        Scene s;
        memset(&s, 0, sizeof s);
        if (!f6_load(&s, argv[2])) return 1;
        int failed = f6_dump(&s, argv[3]) ? 0 : 1;
        for (int i = 4; i < argc; i++)
            if (!f6_save(&s, argv[i])) failed++;
        scene_clear(&s);
        return failed ? 1 : 0;
    }
    test_f6_pipeline_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
