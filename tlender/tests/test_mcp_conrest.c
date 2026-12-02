// MCP tests of the other constraints (tlender_tests mcp-rig): Transformation, Armature, Action (with a named action of
// set_keys), Spline IK, the custom space and the fields of the common types. Positions are exact. Included by test_core.c
// after test_mcp_rigctl.c (mcp_t_ctl, mcp_t_has, mcp_t_view_refused, mcp_t_bone, mcp_t_dist).

static vec3 mcp_t_tail(const Scene* s, const char* armature, const char* bone) {
    int o = mcp_t_find(s, armature);
    const Armature* a = o >= 0 ? object_armature_c(s, &s->objects[o]) : NULL;
    const Bone* b = a ? mcp_t_bone(a, bone) : NULL;
    return b ? bone_pose_tail(b) : v3(1e9f, 0, 0);
}

static vec3 mcp_t_head(const Scene* s, const char* armature, const char* bone) {
    int o = mcp_t_find(s, armature);
    const Armature* a = o >= 0 ? object_armature_c(s, &s->objects[o]) : NULL;
    const Bone* b = a ? mcp_t_bone(a, bone) : NULL;
    return b ? bone_pose_head(b) : v3(1e9f, 0, 0);
}

#define MCP_T_AT(what, got, px, py, pz)                                                                                 \
    do {                                                                                                               \
        vec3 g_ = (got);                                                                                               \
        CHECK(mcp_t_dist(g_, v3((float)(px), (float)(py), (float)(pz))) < 2e-4f, "%s: [%g, %g, %g]", what, g_.x, g_.y, g_.z); \
    } while (0)

// A refused constraints call: the words, no undo step and the stack of the bone as it was.
static void mcp_t_con_refused(McpHost* h, const char* bone, const char* body, const char* words) {
    Scene* s = h->scene;
    int o = mcp_t_find(s, "R");
    const Armature* a = o >= 0 ? object_armature_c(s, &s->objects[o]) : NULL;
    const Bone* b = a ? mcp_t_bone(a, bone) : NULL;
    if (!b) {
        CHECK(false, "o osso %s", bone);
        return;
    }
    static Bone was;
    was = *b;
    int steps = g_mcp_undos;
    char args[1024];
    snprintf(args, sizeof args, "{\"object\":\"R\",\"bone\":\"%s\",%s}", bone, body);
    mcp_t_view_refused(h, "constraints", args, words);
    a = object_armature_c(s, &s->objects[o]);
    b = mcp_t_bone(a, bone);
    CHECK(g_mcp_undos == steps && b->con_count == was.con_count &&
              !memcmp(b->cons, was.cons, sizeof was.cons[0] * (size_t)was.con_count),
          "recusada não muda nada: %s", args);
}

static void test_mcp_con_rest(void) {
    printf("MCP: restrições restantes (Transformation, Armature, Action, Spline IK, espaço Custom; posições exatas)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    // every bone points up (Z), roll 0: local X = armature X, local Y = Z, local Z = -Y
    mcp_t_ctl(&h, "create_bones",
              "{\"armature\":\"R\",\"create\":true,\"bones\":["
              "{\"name\":\"ctrl\",\"head\":[0,0,0],\"tail\":[0,0,1]},"
              "{\"name\":\"pe\",\"head\":[1,0,0],\"tail\":[1,0,1]},"
              "{\"name\":\"a\",\"head\":[2,0,0],\"tail\":[2,0,1]},"
              "{\"name\":\"b\",\"head\":[4,0,0],\"tail\":[4,0,1]},"
              "{\"name\":\"mao\",\"head\":[3,0,0],\"tail\":[3,0,1]},"
              "{\"name\":\"filho\",\"head\":[3,0,1],\"tail\":[3,0,2],\"parent\":\"mao\"},"
              "{\"name\":\"porta\",\"head\":[5,0,0],\"tail\":[5,0,1]},"
              "{\"name\":\"s1\",\"head\":[0,5,0],\"tail\":[0,5,1]},"
              "{\"name\":\"s2\",\"head\":[0,5,1],\"tail\":[0,5,2],\"parent\":\"s1\",\"connected\":true},"
              "{\"name\":\"s3\",\"head\":[0,5,2],\"tail\":[0,5,3],\"parent\":\"s2\",\"connected\":true},"
              "{\"name\":\"c0\",\"head\":[0,5,0],\"tail\":[0,5,0.5]},"
              "{\"name\":\"c1\",\"head\":[0,5,3],\"tail\":[0,5,3.5]},"
              "{\"name\":\"preso\",\"head\":[6,0,9],\"tail\":[6,0,10]}]}");
    mcp_t_ctl(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Ref\",\"location\":[0,0,5]}");
    int arm = mcp_t_find(&s, "R");
    CHECK(arm >= 0, "o armature");
    if (arm < 0) {
        scene_clear(&s);
        return;
    }
    int ai = s.objects[arm].armature;
    Armature before;
    CHECK(armature_copy(&before, &s.armatures[ai]), "cópia do desfazer");

    // Transformation: 0..0.1 m of ctrl turns pe 0..90 degrees about its local X
    g_mcp_undos = 0;
    mcp_t_has(&h, "Transformation", "constraints",
              "{\"object\":\"R\",\"bone\":\"pe\",\"add\":[{\"type\":\"TRANSFORMATION\",\"target_bone\":\"ctrl\","
              "\"from_max\":[0.1,0,0],\"to_max\":[90,0,0],\"from\":\"LOCATION\",\"to\":\"ROTATION\","
              "\"owner_space\":\"LOCAL\",\"target_space\":\"LOCAL\"}]}",
              (const char* const[]){ "\"type\":\"TRANSFORMATION\"", "\"from\":\"LOCATION\"", "\"to\":\"ROTATION\"",
                                     "\"to_max\":[90,0,0]", "\"from_max\":[0.1,0,0]", "\"mix\":\"ADD\"", "\"map\":\"XYZ\"", NULL });
    CHECK(g_mcp_undos == 1, "1 passo (%d)", g_mcp_undos);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"bones\":{\"ctrl\":{\"location\":[0.05,0,0]}}}");
    MCP_T_AT("meio caminho: 45 graus", mcp_t_tail(&s, "R", "pe"), 1, -0.70710678, 0.70710678);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"bones\":{\"ctrl\":{\"location\":[0.2,0,0]}}}");
    MCP_T_AT("além da faixa: para em 90", mcp_t_tail(&s, "R", "pe"), 1, -1, 0);
    mcp_t_ctl(&h, "constraints", "{\"object\":\"R\",\"bone\":\"pe\",\"set\":{\"Transformation\":{\"extrapolate\":true}}}");
    MCP_T_AT("extrapola: 180", mcp_t_tail(&s, "R", "pe"), 1, 0, -1);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"reset\":\"all\"}");
    mcp_t_con_refused(&h, "pe", "\"set\":{\"Transformation\":{\"to\":\"SCALE\",\"mix\":\"BEFORE\"}}", "MULTIPLY");
    mcp_t_con_refused(&h, "pe", "\"set\":{\"Transformation\":{\"map\":\"XW\"}}", "map");
    mcp_t_con_refused(&h, "pe", "\"set\":{\"Transformation\":{\"from\":\"POSITION\"}}", "LOCATION");

    // Armature: mao between a and b, then 3 to 1
    mcp_t_has(&h, "Armature 50/50", "constraints",
              "{\"object\":\"R\",\"bone\":\"mao\",\"add\":[{\"type\":\"ARMATURE\",\"targets\":[{\"bone\":\"a\",\"weight\":0.5},"
              "{\"bone\":\"b\",\"weight\":0.5}]}]}",
              (const char* const[]){ "\"type\":\"ARMATURE\"", "\"targets\":[{\"bone\":\"a\",\"weight\":0.5},{\"bone\":\"b\",\"weight\":0.5}]",
                                     NULL });
    MCP_T_AT("no repouso não anda", mcp_t_head(&s, "R", "mao"), 3, 0, 0);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"bones\":{\"a\":{\"location\":[2,0,0]}}}");
    MCP_T_AT("fica no meio dos dois alvos", mcp_t_head(&s, "R", "mao"), 4, 0, 0);
    mcp_t_ctl(&h, "constraints",
              "{\"object\":\"R\",\"bone\":\"mao\",\"set\":{\"Armature\":{\"targets\":[{\"bone\":\"a\",\"weight\":0.75},"
              "{\"bone\":\"b\",\"weight\":0.25}]}}}");
    MCP_T_AT("3 para 1", mcp_t_head(&s, "R", "mao"), 4.5, 0, 0);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"reset\":\"all\"}");
    mcp_t_con_refused(&h, "mao", "\"add\":[{\"type\":\"ARMATURE\"}]", "targets");
    mcp_t_con_refused(&h, "mao", "\"set\":{\"Armature\":{\"targets\":[{\"bone\":\"nada\",\"weight\":1}]}}", "get_bones");
    mcp_t_con_refused(&h, "mao", "\"set\":{\"Armature\":{\"targets\":[{\"bone\":\"mao\",\"weight\":1}]}}", "itself");
    mcp_t_con_refused(&h, "mao", "\"set\":{\"Armature\":{\"targets\":[{\"bone\":\"filho\",\"weight\":1}]}}", "cycle");
    mcp_t_con_refused(&h, "mao", "\"set\":{\"Armature\":{\"target_bone\":\"a\"}}", "targets");

    // a named action, not on any layer: the bones stay at rest
    mcp_t_con_refused(&h, "porta", "\"add\":[{\"type\":\"ACTION\",\"action\":\"Abrir\",\"target_bone\":\"ctrl\"}]", "set_keys");
    int actions_before = s.objects[arm].layer_action[0];
    mcp_t_has(&h, "ação com nome", "set_keys",
              "{\"object\":\"R\",\"bone\":\"porta\",\"channel\":\"location\",\"action\":\"Abrir\",\"interpolation\":\"LINEAR\","
              "\"keys\":[[1,0,0,0],[11,0,0,2]]}",
              (const char* const[]){ "\"action\":\"Abrir\"", "\"written\":", NULL });
    CHECK(scene_find_action(&s, "Abrir") >= 0 && s.objects[arm].layer_action[0] == actions_before, "a ação não vai para a camada");
    mcp_t_has(&h, "ler a ação", "get_keys", "{\"object\":\"R\",\"bone\":\"porta\",\"action\":\"Abrir\"}",
              (const char* const[]){ "\"action\":\"Abrir\"", "location.z", NULL });
    MCP_T_AT("a porta parada", mcp_t_head(&s, "R", "porta"), 5, 0, 0);
    mcp_t_has(&h, "Action", "constraints",
              "{\"object\":\"R\",\"bone\":\"porta\",\"add\":[{\"type\":\"ACTION\",\"action\":\"Abrir\",\"target_bone\":\"ctrl\","
              "\"min\":0,\"max\":1,\"channel\":\"location.x\",\"frame_start\":1,\"frame_end\":11,\"target_space\":\"LOCAL\"}]}",
              (const char* const[]){ "\"action\":\"Abrir\"", "\"channel\":\"location.x\"", "\"frame_end\":11", "\"mix\":\"BEFORE_SPLIT\"",
                                     NULL });
    MCP_T_AT("controle em 0: quadro 1", mcp_t_head(&s, "R", "porta"), 5, 0, 0);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"bones\":{\"ctrl\":{\"location\":[0.5,0,0]}}}");
    MCP_T_AT("controle em 0,5: quadro 6, local z 1", mcp_t_head(&s, "R", "porta"), 5, -1, 0);
    mcp_t_ctl(&h, "set_keys",
              "{\"object\":\"R\",\"bone\":\"porta\",\"channel\":\"location\",\"action\":\"Abrir\",\"interpolation\":\"LINEAR\","
              "\"keys\":[[11,0,0,4]]}");
    MCP_T_AT("mudar a ação muda a pose", mcp_t_head(&s, "R", "porta"), 5, -2, 0);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"reset\":\"all\"}");
    mcp_t_con_refused(&h, "porta", "\"set\":{\"Action\":{\"channel\":\"location\"}}", "location.x");
    mcp_t_view_refused(&h, "set_keys",
                       "{\"object\":\"R\",\"bone\":\"porta\",\"channel\":\"location\",\"action\":\"Abrir\",\"layer\":0,\"keys\":[[1,0,0,0]]}",
                       "not both");
    mcp_t_view_refused(&h, "get_keys", "{\"object\":\"R\",\"bone\":\"porta\",\"action\":\"Nada\"}", "Abrir");

    // Spline IK: three bones along a straight curve from c0 to c1
    mcp_t_con_refused(&h, "s3", "\"add\":[{\"type\":\"SPLINE_IK\",\"controls\":[\"c0\"],\"chain\":3}]", "2 to 8");
    mcp_t_con_refused(&h, "s3", "\"add\":[{\"type\":\"SPLINE_IK\",\"controls\":[\"c0\",\"s2\"],\"chain\":3}]", "outside the chain");
    mcp_t_has(&h, "Spline IK", "constraints",
              "{\"object\":\"R\",\"bone\":\"s3\",\"add\":[{\"type\":\"SPLINE_IK\",\"controls\":[\"c0\",\"c1\"],\"chain\":3,"
              "\"use_control_rotation\":false}]}",
              (const char* const[]){ "\"type\":\"SPLINE_IK\"", "\"controls\":[\"c0\",\"c1\"]", "\"y_scale\":\"FIT_CURVE\"",
                                     "\"xz_scale\":\"NONE\"", "\"chain\":3", NULL });
    MCP_T_AT("reta no repouso", mcp_t_tail(&s, "R", "s3"), 0, 5, 3);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"bones\":{\"c1\":{\"location\":[3,0,0]}}}");
    MCP_T_AT("segue a curva (s1)", mcp_t_tail(&s, "R", "s1"), 1, 5, 1);
    MCP_T_AT("segue a curva (s2)", mcp_t_tail(&s, "R", "s2"), 2, 5, 2);
    MCP_T_AT("a ponta no último controle", mcp_t_tail(&s, "R", "s3"), 3, 5, 3);
    mcp_t_ctl(&h, "constraints", "{\"object\":\"R\",\"bone\":\"s3\",\"set\":{\"Spline IK\":{\"y_scale\":\"NONE\"}}}");
    MCP_T_AT("sem escala: cada osso mantém 1 m", mcp_t_tail(&s, "R", "s1"), 0.70710678, 5, 0.70710678);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"reset\":\"all\"}");

    // custom space: preso's height limited to -1..0 in Ref's space (Ref at z 5): world z 4..5
    mcp_t_con_refused(&h, "preso",
                      "\"add\":[{\"type\":\"LIMIT_LOCATION\",\"axes\":\"Z\",\"owner_space\":\"CUSTOM\"}]", "space_object");
    mcp_t_con_refused(&h, "preso",
                      "\"add\":[{\"type\":\"LIMIT_LOCATION\",\"axes\":\"Z\",\"owner_space\":\"CUSTOM\",\"space_object\":\"Nada\"}]",
                      "list_objects");
    mcp_t_has(&h, "espaço Custom", "constraints",
              "{\"object\":\"R\",\"bone\":\"preso\",\"add\":[{\"type\":\"LIMIT_LOCATION\",\"axes\":\"Z\",\"min\":[0,0,-1],"
              "\"max\":[0,0,0],\"owner_space\":\"CUSTOM\",\"space_object\":\"Ref\"}]}",
              (const char* const[]){ "\"owner_space\":\"CUSTOM\"", "\"space_object\":\"Ref\"", NULL });
    MCP_T_AT("preso no teto do espaço do Ref", mcp_t_head(&s, "R", "preso"), 6, 0, 5);
    // the space of a bone of the armature: c1 (head z 3, local Y = world Z)
    mcp_t_ctl(&h, "constraints",
              "{\"object\":\"R\",\"bone\":\"preso\",\"set\":{\"Limit Location\":{\"space_object\":\"R\",\"space_bone\":\"c1\","
              "\"axes\":\"Y\",\"min\":[0,0,0],\"max\":[0,2,0]}}}");
    MCP_T_AT("preso no espaço do osso c1", mcp_t_head(&s, "R", "preso"), 6, 0, 5);
    mcp_t_con_refused(&h, "preso", "\"set\":{\"Limit Location\":{\"space_bone\":\"preso\"}}", "itself");

    // the new fields of the common types: written and read back, and Copy Scale's power exact
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"bones\":{\"ctrl\":{\"scale\":2}}}");
    mcp_t_has(&h, "Copy Scale ao quadrado", "constraints",
              "{\"object\":\"R\",\"bone\":\"b\",\"add\":[{\"type\":\"COPY_SCALE\",\"target_bone\":\"ctrl\",\"power\":2,"
              "\"uniform\":false,\"add_scales\":false,\"owner_space\":\"LOCAL\",\"target_space\":\"LOCAL\"}]}",
              (const char* const[]){ "\"power\":2", "\"uniform\":false", "\"add_scales\":false", NULL });
    MCP_T_AT("escala 2 ao quadrado: 4 m", mcp_t_tail(&s, "R", "b"), 4, 0, 4);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"reset\":\"all\"}");
    mcp_t_has(&h, "Child Of, Copy Rotation, Copy Transforms", "constraints",
              "{\"object\":\"R\",\"bone\":\"a\",\"add\":["
              "{\"type\":\"CHILD_OF\",\"target_bone\":\"ctrl\",\"channels\":{\"location\":\"X\",\"rotation\":\"\",\"scale\":\"\"}},"
              "{\"type\":\"COPY_ROTATION\",\"target_bone\":\"ctrl\",\"mix\":\"BEFORE\",\"euler_order\":\"ZYX\",\"influence\":0},"
              "{\"type\":\"COPY_TRANSFORMS\",\"target_bone\":\"ctrl\",\"mix\":\"AFTER_SPLIT\",\"remove_shear\":true,\"influence\":0}]}",
              (const char* const[]){ "\"channels\":{\"location\":\"X\",\"rotation\":\"\",\"scale\":\"\"}", "\"mix\":\"BEFORE\"",
                                     "\"euler_order\":\"ZYX\"", "\"mix\":\"AFTER_SPLIT\"", "\"remove_shear\":true", NULL });
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"bones\":{\"ctrl\":{\"location\":[1,0,1]}}}");
    MCP_T_AT("Child Of só em X", mcp_t_head(&s, "R", "a"), 3, 0, 0);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"reset\":\"all\"}");
    mcp_t_has(&h, "IK, limites e Stretch To", "constraints",
              "{\"object\":\"R\",\"bone\":\"filho\",\"add\":["
              "{\"type\":\"IK\",\"target_bone\":\"ctrl\",\"chain\":1,\"weight\":0.5,\"orient_weight\":0.25,\"use_rotation\":true,"
              "\"use_location\":true,\"solver\":\"STANDARD\",\"influence\":0},"
              "{\"type\":\"LIMIT_ROTATION\",\"axes\":\"X\",\"min\":[-10,0,0],\"max\":[10,0,0],\"affect_transform\":false,"
              "\"legacy\":true,\"euler_order\":\"YXZ\"},"
              "{\"type\":\"STRETCH_TO\",\"target_bone\":\"pe\",\"keep_axis\":\"X\",\"volume_axes\":\"X\",\"bulge_max\":1.5,"
              "\"bulge_min\":0.5,\"bulge_smooth\":0.2,\"influence\":0}]}",
              (const char* const[]){ "\"weight\":0.5", "\"orient_weight\":0.25", "\"use_rotation\":true", "\"solver\":\"STANDARD\"",
                                     "\"affect_transform\":false", "\"legacy\":true", "\"euler_order\":\"YXZ\"", "\"keep_axis\":\"X\"",
                                     "\"volume_axes\":\"X\"", "\"bulge_max\":1.5", "\"bulge_min\":0.5", NULL });
    const Bone* f = mcp_t_bone(&s.armatures[ai], "filho");
    CHECK(f && !f->cons[1].wrap_limit && !f->cons[1].limit_transform && f->cons[2].stretch_keep == 1 && f->cons[2].volume_mode == 1 &&
              f->cons[2].bulge_max_on && f->cons[2].bulge_min_on,
          "os campos no osso");
    mcp_t_con_refused(&h, "filho", "\"set\":{\"IK\":{\"mix\":\"ADD\"}}", "belongs to");
    mcp_t_con_refused(&h, "filho", "\"set\":{\"Limit Rotation\":{\"euler_order\":\"XXX\"}}", "AUTO");

    // undo: what the app keeps (a copy of each armature) brings everything back
    armature_free(&s.armatures[ai]);
    CHECK(armature_copy(&s.armatures[ai], &before), "desfeito");
    armature_free(&before);
    rig_touch(&s);
    armature_update(&s.armatures[ai]);
    rig_evaluate(&s);
    MCP_T_AT("desfazer", mcp_t_head(&s, "R", "preso"), 6, 0, 9);
    scene_clear(&s);
}

static void test_mcp_conrest_all(void) { test_mcp_con_rest(); }
