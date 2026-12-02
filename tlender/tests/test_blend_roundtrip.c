// Round trip Tlender -> .blend -> Tlender (tlender_tests blend-roundtrip): every scene of test_blend_export.c is
// exported for every target version and imported back; the imported scene must hold the same objects, meshes, bones
// and materials, and evaluate to the same world and bone matrices on a few frames (animation, rig, drivers).
// Included by test_core.c after test_blend_import.c and test_blend_export.c.

static const Object* rt_find(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return &s->objects[i];
    return NULL;
}

static float rt_mat_diff(mat4 a, mat4 b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b.m[i]));
    return d;
}

static int rt_material_nodes(const Scene* s, int material) {
    const Material* m = material >= 0 && material < s->material_count ? &s->materials[material] : NULL;
    return m && m->tree ? m->tree->node_count * 1000 + m->tree->link_count : -1;
}

// The two scenes after evaluating `frame`: the worst world-matrix and bone-pose differences of the original objects.
static void rt_compare_frame(Scene* a, Scene* b, float frame, float* obj_err, float* bone_err, char* worst, size_t cap) {
    anim_evaluate_scene(a, frame);
    scene_evaluate(a, 0);
    anim_evaluate_scene(b, frame);
    scene_evaluate(b, 0);
    *obj_err = *bone_err = 0.0f;
    for (int i = 0; i < a->object_count; i++) {
        const Object* oa = &a->objects[i];
        const Object* ob = rt_find(b, oa->name);
        if (!ob) continue;
        float d = rt_mat_diff(object_matrix(oa), object_matrix(ob));
        if (d > *obj_err) {
            *obj_err = d;
            snprintf(worst, cap, "%s", oa->name);
        }
        if (oa->type != OBJ_ARMATURE || ob->type != OBJ_ARMATURE) continue;
        const Armature* aa = &a->armatures[oa->armature];
        const Armature* ab = &b->armatures[ob->armature];
        for (int k = 0; k < aa->bone_count; k++) {
            int j = armature_find_bone(ab, aa->bones[k].name);
            if (j < 0) continue;
            float e = rt_mat_diff(aa->bones[k].pose, ab->bones[j].pose);
            if (e > *bone_err) {
                *bone_err = e;
                snprintf(worst, cap, "%s:%s", oa->name, aa->bones[k].name);
            }
        }
    }
}

// The custom shape and the colors of a bone after the trip (the colors as bytes in the file).
static bool rt_same_display(const Bone* a, const Bone* b) {
    // A built-in shape comes back as the widget object the export wrote for it
    bool builtin = a->shape > BSHAPE_BONE && a->shape < BSHAPE_COUNT && !a->shape_object[0];
    bool same = (builtin ? b->shape_object[0] != 0 : strcmp(a->shape_object, b->shape_object) == 0) &&
                strcmp(a->shape_xform, b->shape_xform) == 0 &&
                a->shape_bone_length == b->shape_bone_length && a->shape_wireframe == b->shape_wireframe &&
                a->color == b->color && a->pose_color == b->pose_color;
    if (a->shape_object[0] || builtin) {
        float k = a->shape_scale > 0.0f ? a->shape_scale : 1.0f; // the built-in shapes'"'"' size goes into the scale
        same = same && v3_len(v3_sub(a->shape_offset, b->shape_offset)) < 1e-5f &&
               v3_len(v3_sub(a->shape_rotation, b->shape_rotation)) < 1e-5f &&
               v3_len(v3_sub(v3_scale(a->shape_scale_xyz, k), v3_scale(b->shape_scale_xyz, b->shape_scale))) < 1e-5f;
    }
    for (int c = 0; c < 9; c++) {
        if (a->color == TL_BONE_COLOR_CUSTOM) same = same && fabsf(a->color_custom[c / 3][c % 3] - b->color_custom[c / 3][c % 3]) < 0.5f / 255.0f;
        if (a->pose_color == TL_BONE_COLOR_CUSTOM)
            same = same && fabsf(a->pose_color_custom[c / 3][c % 3] - b->pose_color_custom[c / 3][c % 3]) < 0.5f / 255.0f;
    }
    return same;
}

static void rt_check(Scene* src, const char* tag, int version) {
    char path[256];
    snprintf(path, sizeof path, "tlender_test_rt_%s_%d.blend", tag, version);
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    eo.target_version = version;
    BlendExportReport rep;
    char err[256] = "";
    bool ok = blend_export_file(src, path, &eo, &rep, err, sizeof err);
    CHECK(ok, "ida e volta %s %d: exportar: %s", tag, version, err);
    if (!ok) return;
    static Scene dst;
    scene_init_empty(&dst);
    BlendImportOptions io;
    blend_import_options_default(&io);
    io.append = false;
    BlendImport imp;
    ok = blend_import_file(&dst, path, &io, &imp, err, sizeof err);
    CHECK(ok, "ida e volta %s %d: importar: %s", tag, version, err);
    tl_remove_file(path);
    if (!ok) {
        scene_clear(&dst);
        return;
    }
    blend_import_free(&imp);

    // Objects (the export may add the bone shape objects), types, parents, meshes, materials, bones and constraints
    int missing = 0, wrong_type = 0, wrong_parent = 0, wrong_mesh = 0, wrong_nodes = 0, wrong_bones = 0;
    int wrong_shapes = 0;
    for (int i = 0; i < src->object_count; i++) {
        const Object* a = &src->objects[i];
        const Object* b = rt_find(&dst, a->name);
        if (!b) {
            missing++;
            continue;
        }
        wrong_type += a->type != b->type;
        const char* pa = a->parent >= 0 ? src->objects[a->parent].name : "";
        const char* pb = b->parent >= 0 ? dst.objects[b->parent].name : "";
        wrong_parent += strcmp(pa, pb) != 0 || a->parent_type != b->parent_type;
        if (a->type == OBJ_MESH && b->type == OBJ_MESH) {
            const Mesh* ma = &src->meshes[a->mesh];
            const Mesh* mb = &dst.meshes[b->mesh];
            bool same = ma->vert_count == mb->vert_count && ma->face_count == mb->face_count &&
                        ma->loop_count == mb->loop_count && ma->loose_count == mb->loose_count;
            for (uint32_t v = 0; same && v < ma->vert_count; v++) same = v3_len(v3_sub(ma->co[v], mb->co[v])) < 1e-5f;
            wrong_mesh += !same;
            wrong_nodes += a->slot_count != b->slot_count;
            for (int k = 0; k < a->slot_count && k < b->slot_count; k++)
                wrong_nodes += rt_material_nodes(src, object_material(a, k)) != rt_material_nodes(&dst, object_material(b, k));
        }
        if (a->type == OBJ_ARMATURE && b->type == OBJ_ARMATURE) {
            const Armature* aa = &src->armatures[a->armature];
            const Armature* ab = &dst.armatures[b->armature];
            wrong_bones += aa->bone_count != ab->bone_count;
            for (int k = 0; k < aa->bone_count; k++) { // by name: the file may hold the bones in another order
                int j = armature_find_bone(ab, aa->bones[k].name);
                wrong_bones += j < 0 || aa->bones[k].con_count != ab->bones[j].con_count;
                if (j >= 0) wrong_shapes += !rt_same_display(&aa->bones[k], &ab->bones[j]);
            }
        }
    }
    CHECK(missing == 0 && wrong_type == 0 && wrong_parent == 0,
          "ida e volta %s %d: objetos (%d faltando, %d com outro tipo, %d com outro pai)", tag, version, missing,
          wrong_type, wrong_parent);
    CHECK(wrong_mesh == 0 && wrong_nodes == 0 && wrong_bones == 0,
          "ida e volta %s %d: %d malhas, %d materiais e %d armatures diferentes", tag, version, wrong_mesh, wrong_nodes,
          wrong_bones);
    CHECK(wrong_shapes == 0, "ida e volta %s %d: %d ossos com outra forma ou cor", tag, version, wrong_shapes);
    int helpers = 0; // the curves the export makes for Spline IK are not objects of the imported scene
    for (int i = 0; i < dst.object_count; i++) helpers += strstr(dst.objects[i].name, "_spline") != NULL;
    CHECK(helpers == 0, "ida e volta %s %d: %d curvas de Spline IK importadas como objetos", tag, version, helpers);

    // The evaluated scene (animation, constraints, drivers), frame by frame from the start like the playback (the
    // AnimGraph keeps state between frames: springs, state machines), compared on three frames
    int checks[3] = { src->frame_start, src->frame_start + 7, (src->frame_start + src->frame_end) / 2 };
    int f_end = checks[2] > checks[1] ? checks[2] : checks[1];
    for (int f = src->frame_start, c = 0; f <= f_end && c < 3; f++) {
        float oe, be;
        char worst[160] = "";
        rt_compare_frame(src, &dst, (float)f, &oe, &be, worst, sizeof worst);
        if (f != checks[c]) continue;
        c++;
        CHECK(oe < 1e-3f && be < 1e-3f, "ida e volta %s %d, quadro %d: objetos %.2g, ossos %.2g (pior: %s)", tag, version,
              f, oe, be, worst);
    }
    scene_clear(&dst);
}

static void test_blend_roundtrip_all(void) {
    printf("Ida e volta .blend (Tlender -> Blender -> Tlender)\n");
    static Scene s;
    for (int k = 0; k < BE_SCENES; k++) {
        bool ok = be_make_scene(&s, &g_be_scenes[k]);
        CHECK(ok, "cena %s", g_be_scenes[k].tag);
        if (!ok) continue;
        for (int t = 0; t < blend_export_target_count(); t++)
            rt_check(&s, g_be_scenes[k].tag, blend_export_target(t)->version);
        scene_clear(&s);
    }
}
