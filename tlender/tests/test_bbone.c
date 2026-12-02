// Bendy Bones (B-Bones): joint matrices, vertex mapping and the deformation against Blender's values
// (tests/bbone_ref.inc, made by tools/bbone_ref.py), plain bones unchanged, keys, .tlend v15 and the bench
// (included by test_core.c after test_usability.c).

typedef struct BBRefBone {
    const char* name;
    int parent, connected, deform;
    float head[3], tail[3], roll;
    int segments, mapping;
    float rest[TL_BBONE_PROPS], pose[TL_BBONE_PROPS]; // the BBoneCurve floats, in order
    int htype[2];
    const char* hname[2];
    int hscale[2], hease[2];
    int endroll, scale_easing;
    float loc[3], quat[4], scale[3];
} BBRefBone;

typedef struct BBRefCase {
    const char* name;
    const BBRefBone* bones;
    int bone_count;
    const float* mats;   // per B-Bone: segments + 1 rest joints, then segments + 1 pose joints (column-major)
    const float* points; // x, y, z, bone, index, blend
    int point_count;
    const float* verts;  // co, deformed co, weight per bone
    int vert_count;
} BBRefCase;

#include "bbone_ref.inc"

static void bbref_build(const BBRefCase* c, Armature* a) {
    armature_init(a);
    for (int i = 0; i < c->bone_count; i++) {
        const BBRefBone* r = &c->bones[i];
        int b = armature_add_bone(a, r->name, v3(r->head[0], r->head[1], r->head[2]), v3(r->tail[0], r->tail[1], r->tail[2]));
        Bone* bone = &a->bones[b];
        bone->roll = r->roll;
        bone->deform = r->deform != 0;
        bone->parent = r->parent;
        bone->connected = r->connected != 0;
        bone->bbone_segments = r->segments;
        bone->bbone_mapping = r->mapping;
        for (int k = 0; k < TL_BBONE_PROPS; k++) {
            *bbone_curve_value(&bone->bbone_rest, k) = r->rest[k];
            *bbone_curve_value(&bone->bbone_pose, k) = r->pose[k];
        }
        for (int s = 0; s < 2; s++) {
            bone->bbone_handle_type[s] = r->htype[s];
            snprintf(bone->bbone_handle[s], TL_BONE_NAME_LEN, "%s", r->hname[s]);
            bone->bbone_handle_scale[s] = (uint8_t)r->hscale[s];
            bone->bbone_handle_ease[s] = r->hease[s] != 0;
        }
        bone->bbone_inherit_end_roll = r->endroll != 0;
        bone->bbone_scale_easing = r->scale_easing != 0;
        bone->loc = v3(r->loc[0], r->loc[1], r->loc[2]);
        memcpy(bone->quat, r->quat, sizeof bone->quat);
        bone->scale = v3(r->scale[0], r->scale[1], r->scale[2]);
    }
    armature_update(a);
}

static float bbone_mat_diff(mat4 a, const float* b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b[i]));
    return d;
}

static void test_bbone_reference(void) {
    printf("B-Bones contra o Blender (%d casos)\n", (int)(sizeof bbref_cases / sizeof *bbref_cases));
    for (size_t ci = 0; ci < sizeof bbref_cases / sizeof *bbref_cases; ci++) {
        const BBRefCase* c = &bbref_cases[ci];
        Armature a;
        bbref_build(c, &a);
        // Joint matrices
        const float* mp = c->mats;
        float worst_rest = 0.0f, worst_pose = 0.0f;
        int worst_bone = -1, worst_k = -1;
        for (int b = 0; b < a.bone_count; b++) {
            int n = a.bones[b].bbone_segments;
            if (n <= 1) continue;
            const mat4* rj = armature_bbone_joints(&a, b, true);
            const mat4* pj = armature_bbone_joints(&a, b, false);
            CHECK(rj && pj, "%s: %s tem juntas", c->name, a.bones[b].name);
            if (!rj || !pj) return;
            for (int k = 0; k <= n; k++, mp += 16) worst_rest = fmaxf(worst_rest, bbone_mat_diff(rj[k], mp));
            for (int k = 0; k <= n; k++, mp += 16) {
                float d = bbone_mat_diff(pj[k], mp);
                if (d > worst_pose) {
                    worst_pose = d;
                    worst_bone = b;
                    worst_k = k;
                }
            }
        }
        if (getenv("BBONE_DEBUG"))
            for (int b = 0; b < a.bone_count; b++) {
                if (a.bones[b].bbone_segments <= 1) continue;
                for (int r = 1; r >= 0; r--) {
                    vec3 h1, h2;
                    float r1, r2;
                    armature_bbone_handles(&a, b, r, &h1, &r1, &h2, &r2);
                    printf("    %s %s h1 (%.5f %.5f %.5f) %.5f h2 (%.5f %.5f %.5f) %.5f\n", a.bones[b].name, r ? "rest" : "pose", h1.x, h1.y, h1.z, r1, h2.x, h2.y, h2.z, r2);
                }
            }
        CHECK(worst_rest < 2e-4f, "%s: juntas em repouso iguais às do Blender (erro %.2g)", c->name, worst_rest);
        CHECK(worst_pose < 2e-4f, "%s: juntas na pose iguais às do Blender (erro %.2g, osso %d junta %d)", c->name, worst_pose,
              worst_bone, worst_k);
        // Vertex mapping (segment index and blend)
        int wrong = 0;
        float worst_blend = 0.0f;
        for (int i = 0; i < c->point_count; i++) {
            const float* p = c->points + i * 6;
            int index;
            float blend;
            armature_bbone_segment_index(&a, (int)p[3], v3(p[0], p[1], p[2]), &index, &blend);
            // At a boundary the same place is (i, 1) or (i + 1, 0)
            float pos = (float)index + blend, ref = p[4] + p[5];
            float d = fabsf(pos - ref);
            if (d > worst_blend) worst_blend = d;
            if (d > 1e-3f) {
                if (wrong < 3) printf("    ponto %d: %d %.5f, Blender %d %.5f\n", i, index, blend, (int)p[4], p[5]);
                wrong++;
            }
        }
        CHECK(wrong == 0, "%s: posição dos pontos no osso igual à do Blender (%d de %d diferentes, erro %.2g)", c->name,
              wrong, c->point_count, worst_blend);
        // Deformation: the Armature modifier on a weighted point cloud
        Mesh m;
        mesh_reset(&m);
        int stride = 6 + c->bone_count;
        for (int i = 0; i < c->vert_count; i++) {
            const float* v = c->verts + i * stride;
            mesh_add_vert(&m, v3(v[0], v[1], v[2]));
        }
        for (int b = 0; b < c->bone_count; b++) {
            int g = mesh_vgroup_add(&m, c->bones[b].name);
            for (int i = 0; i < c->vert_count; i++) {
                float w = c->verts[i * stride + 6 + b];
                if (w > 0.0f) mesh_set_weight(&m, g, (uint32_t)i, w);
            }
        }
        mesh_weights_changed(&m);
        vec3* out = malloc(sizeof *out * (size_t)c->vert_count);
        armature_deform(&a, mat4_identity(), &m, out);
        float worst = 0.0f;
        for (int i = 0; i < c->vert_count; i++) {
            const float* v = c->verts + i * stride;
            worst = fmaxf(worst, v3_len(v3_sub(out[i], v3(v[3], v[4], v[5]))));
        }
        CHECK(worst < 5e-4f, "%s: %d vértices deformados como no Blender (erro %.2g)", c->name, c->vert_count, worst);
        // Twice: the mapping comes from the cache, same result
        vec3* again = malloc(sizeof *again * (size_t)c->vert_count);
        armature_deform(&a, mat4_identity(), &m, again);
        CHECK(memcmp(out, again, sizeof *out * (size_t)c->vert_count) == 0, "%s: com o mapeamento em cache, o mesmo resultado", c->name);
        free(out);
        free(again);
        mesh_free(&m);
        armature_free(&a);
    }
}

// A bone of 1 segment deforms exactly as before (its plain matrix), and B-Bones get no matrices then.
static void test_bbone_plain(void) {
    printf("B-Bones: osso de 1 segmento igual ao de antes\n");
    Armature a;
    armature_init(&a);
    int b0 = armature_add_bone(&a, "A", v3(0, 0, 0), v3(0, 0, 1));
    int b1 = armature_add_bone(&a, "B", v3(0, 0, 1), v3(0.3f, 0, 2));
    armature_set_bone_parent(&a, b1, b0, true);
    CHECK(a.bones[b0].bbone_segments == 1 && a.bones[b0].bbone_rest.ease_in == 1.0f && a.bones[b0].bbone_pose.ease_in == 0.0f &&
          a.bones[b0].bbone_rest.scale_out.y == 1.0f && a.bones[b0].bbone_pose.scale_in.z == 1.0f &&
          fabsf(a.bones[b0].bbone_x - 0.1f) < 1e-7f, "valores padrão do Blender");
    quat_from_axis_angle(v3(1, 0, 0), 0.6f, a.bones[b0].quat);
    quat_from_axis_angle(v3(0, 1, 0), -0.4f, a.bones[b1].quat);
    a.bones[b1].scale = v3(1.2f, 0.9f, 1.1f);
    armature_update(&a);
    CHECK(a.bbone_mat_count == 0 && !armature_bbone_joints(&a, b0, false), "sem B-Bones, sem matrizes");
    Mesh m;
    mesh_reset(&m);
    for (int i = 0; i < 40; i++) mesh_add_vert(&m, v3(0.3f * sinf((float)i), 0.2f * cosf((float)i * 1.3f), 2.0f * (float)i / 39.0f));
    int g0 = mesh_vgroup_add(&m, "A"), g1 = mesh_vgroup_add(&m, "B");
    for (uint32_t i = 0; i < 40; i++) {
        float t = (float)i / 39.0f;
        mesh_set_weight(&m, g0, i, 1.0f - t);
        if (t > 0.2f) mesh_set_weight(&m, g1, i, t);
    }
    mesh_weights_changed(&m);
    vec3 out[40];
    mat4 rel = mat4_mul(mat4_translate(v3(1, 2, 3)), mat4_rot_z(0.3f));
    armature_deform(&a, rel, &m, out);
    // The old formula: the weighted mean of skin = pose * rest^-1 in object space
    float worst = 0.0f;
    mat4 rel_inv;
    mat4_inverse(rel, &rel_inv);
    for (uint32_t i = 0; i < 40; i++) {
        vec3 s = v3(0, 0, 0);
        float sum = 0.0f;
        for (int g = 0; g < 2; g++) {
            float w = mesh_weight(&m, g, i);
            if (w <= 0.0f) continue;
            mat4 inv;
            mat4_inverse(a.bones[g].rest, &inv);
            mat4 skin = mat4_mul(rel, mat4_mul(mat4_mul(a.bones[g].pose, inv), rel_inv));
            s = v3_add(s, v3_scale(mat4_mul_point(skin, m.co[i]), w));
            sum += w;
        }
        worst = fmaxf(worst, v3_len(v3_sub(out[i], v3_scale(s, 1.0f / sum))));
    }
    CHECK(worst < 1e-5f, "deformação igual à fórmula de antes (erro %.2g)", worst);
    // A B-Bone with a neutral shape and no handles is a straight bone: it deforms like the plain one.
    a.bones[b0].bbone_segments = 6;
    a.bones[b1].connected = false; // no auto handle at its tail
    a.bones[b1].bbone_segments = 4;
    armature_update(&a);
    // b0 still has b1 as... no: b1 is not connected, so neither bone has handles.
    vec3 out2[40];
    armature_deform(&a, rel, &m, out2);
    worst = 0.0f;
    for (int i = 0; i < 40; i++) worst = fmaxf(worst, v3_len(v3_sub(out[i], out2[i])));
    CHECK(worst < 1e-4f, "B-Bone reto sem alças deforma como o osso normal (erro %.2g)", worst);
    // B-Bone joint 0 and the last are the head and the tail of the posed bone
    const mat4* pj = armature_bbone_joints(&a, b0, false);
    vec3 tail = mat4_mul_point(a.bones[b0].pose, v3(pj[6].m[12], pj[6].m[13], pj[6].m[14]));
    CHECK(pj && near3(tail, bone_pose_tail(&a.bones[b0]), 1e-5f), "a última junta fica na cauda");
    mesh_free(&m);
    armature_free(&a);
}

static void test_bbone_display(void) {
    printf("B-Bones: exibição e forma curvada\n");
    Armature a;
    armature_init(&a);
    int b = armature_add_bone(&a, "C", v3(0, 0, 0), v3(0, 0, 2));
    a.bones[b].bbone_segments = 8;
    a.bones[b].bbone_rest.curve_in_x = 0.8f;
    a.bones[b].bbone_rest.curve_out_x = 0.8f;
    armature_update(&a);
    const mat4* d = armature_bbone_display(&a, b, true);
    CHECK(d != NULL, "matrizes de exibição");
    // The boxes chain: the end of segment i (y = 1) is the start of i + 1
    bool chained = true;
    for (int i = 0; d && i + 1 < 8; i++)
        chained &= near3(mat4_mul_point(d[i], v3(0, 1, 0)), v3(d[i + 1].m[12], d[i + 1].m[13], d[i + 1].m[14]), 1e-5f);
    CHECK(chained, "as caixas dos segmentos se encadeiam");
    vec3 mid = armature_bbone_bend_point(&a, b, v3(0, 1, 0), true); // bone space
    CHECK(mid.x > 0.3f && fabsf(mid.y - 1.0f) < 0.1f, "o meio do osso curvado sai para +X: (%.3f, %.3f, %.3f)", mid.x, mid.y, mid.z);
    vec3 end = armature_bbone_bend_point(&a, b, v3(0, 2, 0), true);
    CHECK(near3(end, v3(0, 2, 0), 1e-4f), "a cauda fica na cauda");
    // The pose shape follows the pose values; the rest shape doesn't
    a.bones[b].bbone_pose.curve_in_x = -1.6f;
    a.bones[b].bbone_pose.curve_out_x = -1.6f;
    armature_update(&a);
    vec3 pm = armature_bbone_bend_point(&a, b, v3(0, 1, 0), false);
    vec3 rm = armature_bbone_bend_point(&a, b, v3(0, 1, 0), true);
    CHECK(pm.x < -0.2f && near3(rm, mid, 1e-5f), "pose curva para -X, repouso igual");
    // Rest Position: the pose shape is the rest shape
    a.rest_position = true;
    armature_update(&a);
    CHECK(near3(armature_bbone_bend_point(&a, b, v3(0, 1, 0), false), mid, 1e-5f), "posição de repouso mostra o repouso");
    a.rest_position = false;
    // The block's layout changes (a bone before it gets segments, then loses them): the cached rest shape follows
    int b0 = armature_add_bone(&a, "D", v3(1, 0, 0), v3(1, 0, 1));
    Bone moved = a.bones[b]; // a copy of the bone after it, like a duplicate
    int b2 = armature_add_bone(&a, "C2", moved.head, moved.tail);
    bone_bbone_copy_settings(&a.bones[b2], &moved);
    armature_update(&a);
    a.bones[b0].bbone_segments = 5;
    armature_update(&a);
    a.bones[b0].bbone_segments = 1;
    armature_update(&a);
    CHECK(near3(armature_bbone_bend_point(&a, b2, v3(0, 1, 0), true), mid, 1e-5f) &&
          near3(armature_bbone_bend_point(&a, b, v3(0, 1, 0), true), mid, 1e-5f), "o cache de repouso segue o layout do bloco");
    armature_free(&a);
}

// Keys on the pose values, copy of the settings, undo copies and the file (v15).
static void test_bbone_keys_file(void) {
    printf("B-Bones: keys, cópia e .tlend v15\n");
    Scene s;
    scene_init_empty(&s);
    int arm = add_chain(&s, 3, 3.0f, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    Bone* b = &a->bones[1];
    b->bbone_segments = 5;
    b->bbone_mapping = BBMAP_CURVED;
    b->bbone_x = 0.2f;
    b->bbone_z = 0.05f;
    b->bbone_rest.curve_in_x = 0.25f;
    b->bbone_rest.scale_out = v3(1.5f, 0.75f, 2.0f);
    b->bbone_rest.ease_in = 1.7f;
    b->bbone_handle_type[0] = BBHANDLE_TANGENT;
    snprintf(b->bbone_handle[0], TL_BONE_NAME_LEN, "%s", "Bone.002");
    b->bbone_handle_type[1] = BBHANDLE_RELATIVE;
    snprintf(b->bbone_handle[1], TL_BONE_NAME_LEN, "%s", "Bone");
    b->bbone_handle_scale[0] = 5;
    b->bbone_handle_ease[1] = true;
    b->bbone_inherit_end_roll = true;
    b->bbone_scale_easing = true;
    // Keys on the pose values (bone properties named like Blender's)
    CHECK(bbone_prop_index("bbone_curveinx") == 0 && bbone_prop_index("bbone_scaleout[2]") == 13 && bbone_prop_index("x") < 0,
          "nomes das propriedades");
    anim_key_prop(&s, arm, b->name, "bbone_curveinx", 0.0f, 1.0f, 0);
    anim_key_prop(&s, arm, b->name, "bbone_curveinx", 1.0f, 11.0f, 0);
    anim_key_prop(&s, arm, b->name, "bbone_scalein[1]", 2.0f, 1.0f, 0);
    anim_evaluate_scene(&s, 11.0f);
    CHECK(fabsf(a->bones[1].bbone_pose.curve_in_x - 1.0f) < 1e-5f && fabsf(a->bones[1].bbone_pose.scale_in.y - 2.0f) < 1e-5f,
          "keys animam os valores de pose (%.3f, %.3f)", a->bones[1].bbone_pose.curve_in_x, a->bones[1].bbone_pose.scale_in.y);
    anim_evaluate_scene(&s, 6.0f);
    CHECK(a->bones[1].bbone_pose.curve_in_x > 0.1f && a->bones[1].bbone_pose.curve_in_x < 0.9f, "interpolado no quadro 6");
    // Copy of the settings (Symmetrize and friends) and of the armature (undo)
    Bone c;
    memset(&c, 0, sizeof c);
    bone_bbone_defaults(&c);
    bone_bbone_copy_settings(&c, &a->bones[1]);
    CHECK(c.bbone_segments == 5 && c.bbone_rest.ease_in == 1.7f && c.bbone_handle_type[1] == BBHANDLE_RELATIVE &&
          strcmp(c.bbone_handle[0], "Bone.002") == 0 && c.bbone_handle_scale[0] == 5 && c.bbone_scale_easing &&
          c.bbone_pose.curve_in_x == 0.0f, "copiar os ajustes (sem a pose)");
    Armature cp;
    CHECK(armature_copy(&cp, a) && cp.bbone_mats != a->bbone_mats, "cópia da armature não divide o bloco de matrizes");
    armature_update(&cp);
    const mat4* j1 = armature_bbone_joints(a, 1, false);
    const mat4* j2 = armature_bbone_joints(&cp, 1, false);
    CHECK(j1 && j2 && near_mat(j1[2], j2[2], 1e-6f), "a cópia avalia igual");
    armature_free(&cp);
    // File
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_v15.tlend";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar: %s", err);
    FILE* f = fopen(path, "rb");
    char head[32] = "";
    if (f) {
        if (!fgets(head, sizeof head, f)) head[0] = '\0';
        fclose(f);
    }
    CHECK(atoi(head + 8) >= 15, "versão do arquivo: %s", head);
    Scene l;
    CHECK(scene_load_file(&l, NULL, path, err, sizeof err), "abrir: %s", err);
    anim_evaluate_scene(&l, 6.0f); // the same frame as the saved scene
    Armature* la = object_armature(&l, &l.objects[arm]);
    const Bone* lb = la ? &la->bones[1] : NULL;
    CHECK(lb && lb->bbone_segments == 5 && lb->bbone_mapping == BBMAP_CURVED && lb->bbone_x == 0.2f && lb->bbone_z == 0.05f &&
          lb->bbone_rest.curve_in_x == 0.25f && lb->bbone_rest.scale_out.z == 2.0f && lb->bbone_rest.ease_in == 1.7f &&
          lb->bbone_handle_type[0] == BBHANDLE_TANGENT && strcmp(lb->bbone_handle[0], "Bone.002") == 0 &&
          lb->bbone_handle_type[1] == BBHANDLE_RELATIVE && strcmp(lb->bbone_handle[1], "Bone") == 0 &&
          lb->bbone_handle_scale[0] == 5 && lb->bbone_handle_ease[1] && lb->bbone_inherit_end_roll && lb->bbone_scale_easing,
          "ajustes do B-Bone preservados");
    CHECK(lb && fabsf(lb->bbone_pose.curve_in_x - a->bones[1].bbone_pose.curve_in_x) < 1e-6f, "valor de pose preservado");
    CHECK(la && la->bones[0].bbone_segments == 1 && la->bones[0].bbone_rest.ease_out == 1.0f, "osso normal continua normal");
    const mat4* lj = la ? armature_bbone_joints(la, 1, false) : NULL;
    j1 = armature_bbone_joints(a, 1, false);
    CHECK(lj && j1 && near_mat(lj[3], j1[3], 1e-5f), "o arquivo aberto avalia igual");
    scene_clear(&l);
    scene_clear(&s);
}

// tlender_tests bench-bbone: the Armature modifier on a 64 x 800 tube (51 k vertices), 24 bones plain vs B-Bones.
static int bench_bbone(void) {
    static Scene s;
    scene_init_empty(&s);
    int tube = add_tube(&s, 64, 800, 8.0f, v3(0, 0, 0));
    int arm = add_chain(&s, 24, 8.0f, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    Mesh* m = &s.meshes[s.objects[tube].mesh];
    armature_create_weights(a, mat4_identity(), m, WEIGHTS_AUTO);
    vec3* out = malloc(sizeof *out * m->vert_count);
    printf("deformação: %u vértices, %d ossos\n", m->vert_count, a->bone_count);
    for (int mode = 0; mode < 3; mode++) {
        for (int b = 0; b < a->bone_count; b++) {
            a->bones[b].bbone_segments = mode ? 8 : 1;
            a->bones[b].bbone_mapping = mode == 2 ? BBMAP_CURVED : BBMAP_STRAIGHT;
        }
        double t_update = 0.0, t_deform = 0.0, t_first = 0.0;
        const int runs = 40;
        for (int r = 0; r <= runs; r++) {
            for (int b = 0; b < a->bone_count; b++) {
                quat_from_axis_angle(v3(1, 0, 0), 0.05f * sinf((float)(r + b)), a->bones[b].quat);
                a->bones[b].bbone_pose.curve_in_x = 0.1f * cosf((float)r);
            }
            double t0 = tl_time_seconds();
            armature_update(a);
            double t1 = tl_time_seconds();
            armature_deform(a, mat4_identity(), m, out);
            double t2 = tl_time_seconds();
            if (r == 0) t_first = t2 - t1; // includes the vertex mapping (cached afterwards)
            else {
                t_update += t1 - t0;
                t_deform += t2 - t1;
            }
        }
        printf("  %-22s armature_update %.3f ms, deformação %.3f ms (1ª, com o mapeamento: %.3f ms)\n",
               mode == 0 ? "ossos normais" : (mode == 1 ? "B-Bones 8 seg. retos" : "B-Bones 8 seg. curvos"),
               1e3 * t_update / runs, 1e3 * t_deform / runs, 1e3 * t_first);
    }
    free(out);
    scene_clear(&s);
    return 0;
}

static void test_bbone_all(void) {
    test_bbone_reference();
    test_bbone_plain();
    test_bbone_display();
    test_bbone_keys_file();
}

// tlender_tests bbone-demo <file>: a tube on a chain of three B-Bones (6 segments, Automatic handles, B-Bone display),
// automatic weights, the middle bone posed and the top one curved by its pose values, to look at in the app.
static int make_bbone_demo(const char* path) {
    static Scene s;
    scene_init_default(&s);
    scene_select_only(&s, 0);
    int fm[8];
    scene_delete_selected(&s, fm, 8); // no default cube
    int tube = add_tube(&s, 32, 120, 4.0f, v3(0, 0, 0));
    snprintf(s.objects[tube].name, sizeof s.objects[tube].name, "Tubo");
    int arm = add_chain(&s, 3, 4.0f, v3(0, 0, 0));
    snprintf(s.objects[arm].name, sizeof s.objects[arm].name, "Rig");
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->display = ARM_BBONE;
    for (int b = 0; b < a->bone_count; b++) {
        a->bones[b].bbone_segments = 6;
        a->bones[b].bbone_x = a->bones[b].bbone_z = 0.12f;
    }
    Mesh* m = &s.meshes[s.objects[tube].mesh];
    armature_create_weights(a, mat4_identity(), m, WEIGHTS_AUTO);
    scene_set_parent(&s, tube, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s.objects[tube].deform_modifier = true;
    s.objects[tube].deform_armature = arm;
    quat_from_axis_angle(v3(1, 0, 0), 0.6f, a->bones[1].quat);
    a->bones[2].bbone_pose.curve_in_x = 0.5f;
    a->bones[2].bbone_pose.curve_out_x = -0.4f;
    a->bones[2].bbone_pose.scale_out = v3(1.6f, 1.0f, 1.6f);
    armature_update(a);
    scene_select_only(&s, arm);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena de B-Bones gravada em %s\n" : "falhou: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
