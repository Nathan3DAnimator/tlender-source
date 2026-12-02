// Drivers of a .blend against Blender (tlender_tests blend-drivers [pasta]): tests/data/blend_drivers/drivers_<NNN>.blend,
// made by tools/gen_blend_drivers.py in each Blender version with the values that version evaluates (drivers_<NNN>.txt).
// Each file is imported and evaluated at the reference's frames: every driven value and every bone and object matrix
// as in Blender. Then the scene goes out as a .blend of every target version, is read back, and the same values come
// out again; with a folder, the exported files and the references stay there for tools/blend_drivers_verify.py (in
// Blender: the exported drivers valid and giving the same values).

static int bdr_path(char* out, size_t cap, const char* name) {
    return snprintf(out, cap, "%s/tests/data/blend_drivers/%s", TLENDER_SOURCE_DIR, name);
}

// pose.bones["name"].rest -> name and rest
static const char* bdr_bone(const char* path, const char* prefix, char* bone, size_t cap) {
    size_t n = strlen(prefix);
    if (strncmp(path, prefix, n) != 0) return NULL;
    const char* p = path + n;
    size_t k = 0;
    while (*p && *p != '"') {
        if (k + 1 < cap) bone[k++] = *p;
        p++;
    }
    bone[k] = '\0';
    if (p[0] != '"' || p[1] != ']') return NULL;
    return p[2] == '.' ? p + 3 : p + 2;
}

static const BoneConstraint* bdr_con(const Bone* b, const char* rest, const char** prop) {
    char name[64];
    const char* q = bdr_bone(rest, "constraints[\"", name, sizeof name);
    if (!q) return NULL;
    *prop = q;
    for (int k = 0; k < b->con_count; k++)
        if (strcmp(b->cons[k].name, name) == 0) return &b->cons[k];
    return NULL;
}

// Tlender's value of a driven property of the reference; false when Tlender has no such value.
static bool bdr_value(Scene* s, const char* kind, const char* obname, const char* path, int index, float* out) {
    int o = bi_find_object(s, obname);
    if (o < 0) return false;
    Object* ob = &s->objects[o];
    char bone[64], tp[300];
    const char* rest;
    if (strcmp(kind, "OB") == 0 && (rest = bdr_bone(path, "pose.bones[\"", bone, sizeof bone)) != NULL) {
        Armature* a = object_armature(s, ob);
        int bi = a ? armature_find_bone(a, bone) : -1;
        if (bi < 0) return false;
        Bone* b = &a->bones[bi];
        if (strcmp(rest, "location") == 0) return *out = v3_get(b->loc, index), true;
        if (strcmp(rest, "scale") == 0) return *out = v3_get(b->scale, index), true;
        if (strcmp(rest, "hide") == 0) return *out = b->hide ? 1.0f : 0.0f, true;
        if (strcmp(rest, "bbone_curveinx") == 0) return *out = b->bbone_pose.curve_in_x, true;
        if (strcmp(rest, "rotation_euler") == 0) return false; // the bone matrices check it
        const char* prop = NULL;
        const BoneConstraint* c = bdr_con(b, rest, &prop);
        if (!c) return false;
        if (strcmp(prop, "mute") == 0) return *out = c->enabled ? 0.0f : 1.0f, true;
        if (strcmp(prop, "influence") == 0) return *out = c->influence, true;
        if (strcmp(prop, "head_tail") == 0) return *out = c->head_tail, true;
        if (strcmp(prop, "use_y") == 0) return *out = c->axis[1] ? 1.0f : 0.0f, true;
        if (strcmp(prop, "use_tail") == 0) return *out = c->use_tail ? 1.0f : 0.0f, true;
        if (strcmp(prop, "use_stretch") == 0) return *out = c->stretch ? 1.0f : 0.0f, true;
        if (strcmp(prop, "distance") == 0) return *out = c->dist.distance, true;
        if (strcmp(prop, "rest_length") == 0) return *out = c->rest_length, true;
        if (strcmp(prop, "bulge") == 0) return *out = c->volume, true;
        int t = -1;
        if (sscanf(prop, "targets[%d].weight", &t) == 1 && t >= 0 && t < TL_CON_LIST_MAX) return *out = c->list.weight[t], true;
        return false;
    }
    if (strcmp(kind, "AR") == 0 && (rest = bdr_bone(path, "bones[\"", bone, sizeof bone)) != NULL) {
        Armature* a = object_armature(s, ob);
        int bi = a ? armature_find_bone(a, bone) : -1;
        if (bi < 0) return false;
        Bone* b = &a->bones[bi];
        if (strcmp(rest, "bbone_easein") == 0) return *out = b->bbone_rest.ease_in, true;
        if (strcmp(rest, "bbone_easeout") == 0) return *out = b->bbone_rest.ease_out, true;
        if (strcmp(rest, "hide") == 0) return *out = b->hide ? 1.0f : 0.0f, true;
        return false;
    }
    if (strcmp(kind, "KE") == 0 && (rest = bdr_bone(path, "key_blocks[\"", bone, sizeof bone)) != NULL) {
        ShapeKeys* sk = ob->mesh >= 0 ? s->meshes[ob->mesh].sk : NULL;
        for (int k = 0; sk && k < sk->count; k++) {
            if (strcmp(sk->keys[k].name, bone) != 0) continue;
            if (strcmp(rest, "value") == 0) return *out = sk->keys[k].value, true;
            if (strcmp(rest, "slider_min") == 0) return *out = sk->keys[k].slider_min, true;
            if (strcmp(rest, "slider_max") == 0) return *out = sk->keys[k].slider_max, true;
        }
        return false;
    }
    if (strcmp(kind, "OB") == 0) {
        if (strcmp(path, "location") == 0) return *out = v3_get(ob->loc, index), true;
        if (strcmp(path, "rotation_euler") == 0) return *out = v3_get(ob->rot, index), true;
        if (strcmp(path, "scale") == 0) return *out = v3_get(ob->scale, index), true;
        if (path[0] == '[' && path[1] == '"') {
            char name[64];
            snprintf(name, sizeof name, "%.*s", (int)strlen(path) - 4, path + 2);
            int p = rig_prop_find(s, o, "", name);
            return p >= 0 ? (*out = s->rig.props[p].value, true) : false;
        }
        snprintf(tp, sizeof tp, "%s", path);
    } else if (strcmp(kind, "CA") == 0 || strcmp(kind, "LA") == 0) {
        snprintf(tp, sizeof tp, "data.%s", path);
    } else if (strcmp(kind, "NT") == 0) { // Principled BSDF: inputs[0] Base Color, inputs[2] Roughness
        int k = -1;
        if (sscanf(path, "nodes[\"Principled BSDF\"].inputs[%d]", &k) != 1) return false;
        snprintf(tp, sizeof tp, "material_slots[0].material.node_tree.nodes[\"Principled BSDF\"].inputs[\"%s\"].default_value",
                 k == 0 ? "Base Color" : "Roughness");
    } else {
        return false;
    }
    AnimPropRef r;
    char full[340];
    snprintf(full, sizeof full, "%s[%d]", tp, index);
    if (animprop_resolve(s, o, full, &r) || animprop_resolve(s, o, tp, &r)) return *out = animprop_get(&r), true;
    // a hair particle system's switches: the hair object made from it (on this surface)
    const char* sw = strstr(tp, "\"].show_");
    if (strncmp(tp, "modifiers[\"", 11) == 0 && sw)
        for (int h = 0; h < s->object_count; h++)
            if (s->objects[h].type == OBJ_HAIR && s->objects[h].hair >= 0 && strcmp(s->hairs[s->objects[h].hair].surface, obname) == 0 &&
                rig_prop_resolve(s, h, "", sw + 3, &r))
                return *out = animprop_get(&r), true;
    return false;
}

static void bdr_eval(Scene* s, int f) {
    s->frame_current = f;
    for (int k = 0; k < 2; k++) { // drivers reading drivers settle (as in Blender's one depsgraph pass)
        anim_evaluate_scene(s, (float)f);
        scene_update_world(s);
    }
}

// The reference against a scene; returns the number of values that differ. tag: what is checked (printed).
// Hair objects of a scene (the .blend export does not write hair yet: their particle switches stay out)
static int bdr_hair_count(const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) n += s->objects[i].type == OBJ_HAIR;
    return n;
}

static int bdr_compare(Scene* s, const char* txt, const char* tag, bool quiet) {
    bool no_hair = bdr_hair_count(s) == 0;
    FILE* f = fopen(txt, "rb");
    CHECK(f != NULL, "blend-drivers: referência %s", txt);
    if (!f) return 1;
    static char line[2048];
    int frame = -1, bad = 0, vals = 0, missing = 0, bones = 0;
    float worst_v = 0.0f, worst_m = 0.0f;
    char worst_vw[300] = "", worst_mw[160] = "";
    while (fgets(line, sizeof line, f)) {
        char cmd[16] = "", a[64] = "", b[128] = "", path[256] = "";
        if (sscanf(line, "%15s", cmd) != 1) continue;
        if (strcmp(cmd, "frame") == 0) {
            frame = atoi(line + 6);
            bdr_eval(s, frame);
        } else if (strcmp(cmd, "val") == 0) {
            int index = 0;
            float ref = 0.0f, v = 0.0f;
            // val <kind> <object> <path, may have spaces> <index> <value>
            int pa = 0;
            if (sscanf(line, "%*s %63s %127s %n", a, b, &pa) != 2 || !pa) continue;
            char* end = line + strlen(line);
            while (end > line && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ')) *--end = '\0';
            char* sp2 = strrchr(line, ' ');
            if (!sp2) continue;
            ref = strtof(sp2 + 1, NULL);
            *sp2 = '\0';
            char* sp1 = strrchr(line, ' ');
            if (!sp1 || sp1 < line + pa) continue;
            index = atoi(sp1 + 1);
            *sp1 = '\0';
            snprintf(path, sizeof path, "%s", line + pa);
            if (!bdr_value(s, a, b, path, index, &v)) {
                bool hair = strstr(path, "modifiers[\"ParticleSystem\"]") != NULL;
                if (hair && no_hair) continue; // checked where the hair exists (the import, the .tlend)
                if (strcmp(path + strlen(path) - 14, "rotation_euler") != 0 || strcmp(a, "OB") != 0 || !strstr(path, "pose.bones")) {
                    missing++;
                    if (!quiet && missing <= 12) printf("    %s: sem valor %s %s %s[%d]\n", tag, a, b, path, index);
                }
                continue;
            }
            vals++;
            float d = fabsf(v - ref) / fmaxf(1.0f, fabsf(ref));
            if (d > 2e-4f) {
                bad++;
                if (!quiet && bad <= 20)
                    printf("    %s quadro %d: %s %s %s[%d] = %.6g (Blender %.6g)\n", tag, frame, a, b, path, index, v, ref);
            }
            if (d > worst_v) worst_v = d, snprintf(worst_vw, sizeof worst_vw, "%s[%d] q%d", path, index, frame);
        } else if (strcmp(cmd, "bone") == 0 || strcmp(cmd, "obj") == 0) {
            float m[16];
            const char* p = line + strlen(cmd) + 1;
            if (sscanf(p, "%63s", a) != 1) continue;
            p += strlen(a) + 1;
            int n = 0;
            char* e = NULL;
            for (; n < 16; n++, p = e) {
                m[n] = strtof(p, &e);
                if (e == p) break;
            }
            if (n < 16) continue;
            mat4 tm;
            if (strcmp(cmd, "bone") == 0) {
                int o = bi_find_object(s, "DrvRig");
                Armature* am = o >= 0 ? object_armature(s, &s->objects[o]) : NULL;
                int bi = am ? armature_find_bone(am, a) : -1;
                if (bi < 0) {
                    missing++;
                    continue;
                }
                tm = am->bones[bi].pose;
                bones++;
            } else {
                int o = bi_find_object(s, a);
                if (o < 0) {
                    missing++;
                    continue;
                }
                tm = object_matrix(&s->objects[o]);
            }
            float d = 0.0f;
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++) d = fmaxf(d, fabsf(tm.m[c * 4 + r] - m[r * 4 + c]));
            if (d > 2e-4f) {
                bad++;
                if (!quiet && bad <= 20) printf("    %s quadro %d: matriz de %s %s difere %.4g\n", tag, frame, cmd, a, d);
                if (getenv("TLENDER_DRV_MAT") && strcmp(getenv("TLENDER_DRV_MAT"), a) == 0)
                    for (int r = 0; r < 4; r++)
                        printf("      %8.4f %8.4f %8.4f %8.4f | %8.4f %8.4f %8.4f %8.4f\n", tm.m[r], tm.m[4 + r], tm.m[8 + r], tm.m[12 + r],
                               m[r * 4], m[r * 4 + 1], m[r * 4 + 2], m[r * 4 + 3]);
            }
            if (d > worst_m) worst_m = d, snprintf(worst_mw, sizeof worst_mw, "%s q%d", a, frame);
        }
    }
    fclose(f);
    if (bad && getenv("TLENDER_DRV_VERBOSE"))
        for (int d = 0; d < s->rig.driver_count; d++) {
            const char* e = rig_driver_error(s, d);
            char label[300];
            rig_channel_label(s, s->rig.drivers[d].object, s->rig.drivers[d].bone, s->rig.drivers[d].channel, s->rig.drivers[d].prop, label,
                              (int)sizeof label);
            if (e) printf("    driver %s: %s\n", label, e);
            if (getenv("TLENDER_DRV_ALL"))
                printf("    driver %s (%s): bruto %g, var0 %g, ativo %d\n", label, s->rig.drivers[d].prop, rig_driver_last_value(s, d),
                       rig_driver_var_value(s, d, 0), s->rig.drivers[d].enabled);
        }
    printf("  %s: %d valores e %d matrizes de ossos, pior valor %.3g (%s), pior matriz %.3g (%s), %d sem valor\n", tag, vals,
           bones, worst_v, worst_vw, worst_m, worst_mw, missing);
    CHECK(bad == 0, "blend-drivers %s: %d valores diferentes do Blender", tag, bad);
    CHECK(missing == 0, "blend-drivers %s: %d valores sem equivalente", tag, missing);
    return bad + missing;
}

// What the import says it left out of the drivers (BlendImport.lost), but for the invalid one of the file
static int bdr_lost(const BlendImport* imp, const char* tag) {
    int n = 0;
    for (const char* p = imp->lost; p && *p;) {
        const char* e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (strncmp(p, "driver", 6) == 0 && !strstr(p, "inválida também no Blender")) {
            n++;
            printf("    %s perdido: %.*s\n", tag, (int)len, p);
        }
        p = e ? e + 1 : NULL;
    }
    return n;
}

static void bdr_copy(const char* from, const char* to) {
    FILE* a = fopen(from, "rb");
    FILE* b = a ? fopen(to, "wb") : NULL;
    char buf[8192];
    size_t n;
    while (b && (n = fread(buf, 1, sizeof buf, a)) > 0) fwrite(buf, 1, n, b);
    if (a) fclose(a);
    if (b) fclose(b);
}

static void test_blend_drivers_all(const char* keep_dir) {
    static const int vers[] = { 400, 402, 405, 500, 501, 503 };
    printf("Drivers do .blend contra o Blender (tests/data/blend_drivers: tools/gen_blend_drivers.py)\n");
    for (size_t vi = 0; vi < sizeof vers / sizeof vers[0]; vi++) {
        char blend[1024], txt[1024], name[64], tag[64];
        snprintf(name, sizeof name, "drivers_%d.blend", vers[vi]);
        bdr_path(blend, sizeof blend, name);
        snprintf(name, sizeof name, "drivers_%d.txt", vers[vi]);
        bdr_path(txt, sizeof txt, name);
        static Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        if (!bi_import(&s, blend, false, &imp)) continue;
        snprintf(tag, sizeof tag, "Blender %d", vers[vi]);
        printf("  %s: %d drivers importados, %d ignorados, %d aproximados, %d expressões não suportadas\n", tag, imp.drivers,
               imp.ignored_drivers, imp.approx_drivers, imp.bad_expressions);
        int lost = bdr_lost(&imp, tag);
        CHECK(lost == 0, "blend-drivers %s: %d drivers perdidos", tag, lost);
        CHECK(imp.drivers == 61, "blend-drivers %s: 61 drivers (%d)", tag, imp.drivers);
        int imported = imp.drivers, hair_drivers = 0;
        for (int d = 0; d < s.rig.driver_count; d++)
            hair_drivers += s.rig.drivers[d].object >= 0 && s.objects[s.rig.drivers[d].object].type == OBJ_HAIR;
        blend_import_free(&imp);
        bdr_compare(&s, txt, tag, false);
        { // through a .tlend: the same values
            char tpath[1100], err[256] = "";
            const char* tdir = getenv("TEMP");
            snprintf(tpath, sizeof tpath, "%s/tlender_drivers_%d.tlend", tdir && tdir[0] ? tdir : ".", vers[vi]);
            View3D v;
            view3d_init(&v);
            static Scene t;
            bool ok = scene_save_file(&s, &v, tpath, err, sizeof err);
            scene_init_empty(&t);
            ok = ok && scene_load_file(&t, &v, tpath, err, sizeof err);
            CHECK(ok, "blend-drivers %s: .tlend gravado e lido (%s)", tag, err);
            if (ok) {
                char tag2[64];
                snprintf(tag2, sizeof tag2, "%d -> .tlend", vers[vi]);
                CHECK(t.rig.driver_count == s.rig.driver_count, "blend-drivers %s: %d drivers (%d)", tag2, t.rig.driver_count, s.rig.driver_count);
                bdr_compare(&t, txt, tag2, false);
            }
            scene_clear(&t);
            tl_remove_file(tpath);
        }
        // out to every target version and back
        for (int ti = 0; ti < blend_export_target_count() && !getenv("TLENDER_DRV_NOEXPORT"); ti++) {
            const BlendTarget* bt = blend_export_target(ti);
            char path[1100], err[256] = "";
            const char* tdir = keep_dir ? keep_dir : getenv("TEMP");
            snprintf(path, sizeof path, "%s/tlender_drivers_%d_to_%d.blend", tdir && tdir[0] ? tdir : ".", vers[vi], bt->version);
            BlendExportOptions eo;
            blend_export_options_default(&eo);
            eo.target_version = bt->version;
            BlendExportReport rep;
            bool ok = blend_export_file(&s, path, &eo, &rep, err, sizeof err);
            CHECK(ok, "blend-drivers: exportar %d -> %d (%s)", vers[vi], bt->version, err);
            if (!ok) continue;
            static Scene t;
            scene_init_empty(&t);
            BlendImport imp2;
            char tag2[64];
            snprintf(tag2, sizeof tag2, "%d -> %d -> Tlender", vers[vi], bt->version);
            if (bi_import(&t, path, false, &imp2)) {
                int lost2 = bdr_lost(&imp2, tag2);
                CHECK(lost2 == 0, "blend-drivers %s: %d drivers perdidos", tag2, lost2);
                int expect = imported - (bdr_hair_count(&t) ? 0 : hair_drivers);
                CHECK(imp2.drivers == expect, "blend-drivers %s: %d drivers (%d)", tag2, imp2.drivers, expect);
                blend_import_free(&imp2);
                bdr_compare(&t, txt, tag2, false);
            }
            scene_clear(&t);
            if (keep_dir && vers[vi] == bt->version) { // for tools/blend_drivers_verify.py: the export and its reference
                char dst[1100];
                snprintf(dst, sizeof dst, "%s/drivers_%d.txt", keep_dir, bt->version);
                bdr_copy(txt, dst);
            } else if (!keep_dir) {
                tl_remove_file(path);
            }
        }
        scene_clear(&s);
    }
}
