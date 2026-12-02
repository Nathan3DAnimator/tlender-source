// MCP tests of the bone settings (tlender_tests mcp-rig): locks, the bone's IK, what it takes from its parent, B-Bones,
// envelope, rotation order and the armature's display. Included by test_core.c after test_mcp_conrest.c (mcp_t_tail,
// mcp_t_head, MCP_T_AT).

static void mcp_t_cfg_refused(McpHost* h, const char* args, const char* words) {
    Scene* s = h->scene;
    int o = mcp_t_find(s, "R");
    const Armature* a = o >= 0 ? object_armature_c(s, &s->objects[o]) : NULL;
    if (!a || !a->bone_count) {
        CHECK(false, "o armature");
        return;
    }
    size_t bytes = sizeof(Bone) * (size_t)a->bone_count;
    void* was = malloc(bytes);
    if (!was) return;
    memcpy(was, a->bones, bytes);
    int steps = g_mcp_undos, display = a->display;
    mcp_t_view_refused(h, "bone_settings", args, words);
    a = object_armature_c(s, &s->objects[o]);
    CHECK(g_mcp_undos == steps && a->display == display && !memcmp(was, a->bones, bytes), "recusada não muda nada: %s", args);
    free(was);
}

static void test_mcp_bone_settings(void) {
    printf("MCP: ajustes de osso (travas, IK por osso, herança, B-Bones, envelope; posições exatas)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    mcp_t_ctl(&h, "create_bones",
              "{\"armature\":\"R\",\"create\":true,\"bones\":["
              "{\"name\":\"pai\",\"head\":[0,0,0],\"tail\":[0,0,1]},"
              "{\"name\":\"filho\",\"head\":[0,0,1],\"tail\":[0,0,2],\"parent\":\"pai\",\"connected\":true},"
              "{\"name\":\"solto\",\"head\":[2,0,0],\"tail\":[2,0,1]},"
              "{\"name\":\"coxa\",\"head\":[4,0,2],\"tail\":[4,0.01,1]},"
              "{\"name\":\"canela\",\"head\":[4,0.01,1],\"tail\":[4,0,0],\"parent\":\"coxa\",\"connected\":true},"
              "{\"name\":\"alvo\",\"head\":[4,0,0.6],\"tail\":[4,0.3,0.6]},"
              "{\"name\":\"fita\",\"head\":[6,0,0],\"tail\":[6,0,2]}]}");
    int arm = mcp_t_find(&s, "R");
    CHECK(arm >= 0, "o armature");
    if (arm < 0) {
        scene_clear(&s);
        return;
    }
    int ai = s.objects[arm].armature;
    Armature before;
    CHECK(armature_copy(&before, &s.armatures[ai]), "cópia do desfazer");

    // inheritance: the parent turned 90 degrees about X, then scaled by 2
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"bones\":{\"pai\":{\"rotation_euler\":[90,0,0]}}}");
    MCP_T_AT("herda a rotação", mcp_t_tail(&s, "R", "filho"), 0, -2, 0);
    g_mcp_undos = 0;
    mcp_t_has(&h, "sem herdar a rotação", "bone_settings",
              "{\"armature\":\"R\",\"set\":[{\"bone\":\"filho\",\"inherit_rotation\":false}]}",
              (const char* const[]){ "\"name\":\"filho\"", "\"inherit_rotation\":false", NULL });
    CHECK(g_mcp_undos == 1, "1 passo (%d)", g_mcp_undos);
    MCP_T_AT("o filho fica em pé na cabeça do pai", mcp_t_tail(&s, "R", "filho"), 0, -1, 1);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"reset\":\"all\",\"bones\":{\"pai\":{\"scale\":2}}}");
    MCP_T_AT("herda a escala", mcp_t_tail(&s, "R", "filho"), 0, 0, 4);
    mcp_t_ctl(&h, "bone_settings", "{\"armature\":\"R\",\"set\":[{\"bone\":\"filho\",\"inherit_scale\":\"NONE\"}]}");
    MCP_T_AT("sem herdar a escala", mcp_t_tail(&s, "R", "filho"), 0, 0, 3);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"reset\":\"all\",\"bones\":{\"solto\":{\"location\":[0,0,1]}}}");
    MCP_T_AT("localização no eixo do osso", mcp_t_head(&s, "R", "solto"), 2, -1, 0);
    mcp_t_ctl(&h, "bone_settings", "{\"armature\":\"R\",\"set\":[{\"bone\":\"solto\",\"local_location\":false}]}");
    MCP_T_AT("localização nos eixos do armature", mcp_t_head(&s, "R", "solto"), 2, 0, 1);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"R\",\"reset\":\"all\"}");

    // IK of the bone: the knee bends to reach; locked, the leg stays straight (its two ends 2 m apart)
    mcp_t_ctl(&h, "constraints",
              "{\"object\":\"R\",\"bone\":\"canela\",\"add\":[{\"type\":\"IK\",\"target_bone\":\"alvo\",\"chain\":2}]}");
    float bent = mcp_t_dist(mcp_t_head(&s, "R", "coxa"), mcp_t_tail(&s, "R", "canela"));
    CHECK(bent < 1.6f, "o joelho dobra: %g", bent);
    mcp_t_has(&h, "IK por osso", "bone_settings",
              "{\"armature\":\"R\",\"set\":[{\"bone\":\"canela\",\"ik\":{\"lock\":\"XYZ\",\"limit\":\"X\",\"min\":[-10,0,0],"
              "\"max\":[20,0,0],\"stiffness\":[0.5,0,0],\"stretch\":0}}]}",
              (const char* const[]){ "\"lock\":\"XYZ\"", "\"limit\":\"X\"", "\"min\":[-10,", "\"max\":[20,", "\"stiffness\":[0.5,0,0]",
                                     NULL });
    float straight = mcp_t_dist(mcp_t_head(&s, "R", "coxa"), mcp_t_tail(&s, "R", "canela"));
    CHECK(straight > 1.999f, "joelho travado: reta (%g)", straight);

    // locks, flags, rotation order, envelope: written on many bones and read back
    mcp_t_has(&h, "travas e marcas em lote", "bone_settings",
              "{\"armature\":\"R\",\"display\":\"BBONE\",\"in_front\":true,\"set\":[{\"bones\":[\"pai\",\"solto\"],"
              "\"lock_location\":\"XYZ\",\"lock_rotation\":\"Y\",\"lock_scale\":\"XZ\",\"hide_select\":true,\"hide\":false,"
              "\"rotation_order\":\"ZXY\",\"relative_parent\":true,"
              "\"envelope\":{\"distance\":0.3,\"head_radius\":0.2,\"tail_radius\":0.1,\"weight\":2}}]}",
              (const char* const[]){ "\"display\":\"BBONE\"", "\"lock_rotation\":\"Y\"", "\"rotation_order\":\"ZXY\"", NULL });
    const Armature* a = &s.armatures[ai];
    const Bone* p = mcp_t_bone(a, "solto");
    CHECK(a->display == ARM_BBONE && a->in_front && p && p->lock_loc[0] && p->lock_loc[2] && p->lock_rot[1] && !p->lock_rot[0] &&
              p->lock_scale[0] && !p->lock_scale[1] && p->lock_scale[2] && p->hide_select && p->rot_order == ROT_ORDER_ZXY &&
              p->relative_parent && p->env_dist == 0.3f && p->rad_head == 0.2f && p->rad_tail == 0.1f && p->env_weight == 2.0f,
          "os campos no osso");

    // B-Bone: 4 segments bent by the curve at the head end; the pose values add to the rest ones
    mcp_t_has(&h, "B-Bone", "bone_settings",
              "{\"armature\":\"R\",\"set\":[{\"bone\":\"fita\",\"bbone\":{\"segments\":4,\"curve_in\":[0.5,0],\"ease_in\":1,"
              "\"ease_out\":1,\"roll_out\":30,\"scale_out\":[1,1,1],\"mapping\":\"CURVED\",\"display_size\":[0.05,0.06],"
              "\"handle_start\":\"solto\",\"handle_type_start\":\"ABSOLUTE\",\"pose\":{\"curve_out\":[0,0.25]}}}]}",
              (const char* const[]){ "\"segments\":4", "\"curve_in\":[0.5,0]", "\"roll_out\":30", "\"handle_start\":\"solto\"",
                                     "\"mapping\":\"CURVED\"", "\"curve_out\":[0,0.25]", NULL });
    a = &s.armatures[ai];
    int fita = armature_find_bone(a, "fita");
    const mat4* rest = armature_bbone_joints(a, fita, true);
    const mat4* posed = armature_bbone_joints(a, fita, false);
    CHECK(rest && posed && fabsf(rest[2].m[12]) > 0.05f && fabsf(posed[2].m[14] - rest[2].m[14]) > 0.02f,
          "o meio curva: x %g, z da pose %g (repouso %g)", rest ? rest[2].m[12] : 0, posed ? posed[2].m[14] : 0,
          rest ? rest[2].m[14] : 0);
    mcp_t_has(&h, "ler", "get_bone_settings", "{\"armature\":\"R\",\"bones\":[\"canela\"]}",
              (const char* const[]){ "\"total\":1", "\"lock\":\"XYZ\"", "\"inherit_scale\":\"FULL\"", "\"segments\":1", NULL });

#define MCP_T_CFG(body) "{\"armature\":\"R\",\"set\":[" body "]}"
    mcp_t_cfg_refused(&h, MCP_T_CFG("{\"bone\":\"pai\",\"hide\":true},{\"bone\":\"nada\",\"hide\":true}"), "get_bones");
    mcp_t_cfg_refused(&h, MCP_T_CFG("{\"bone\":\"pai\",\"inherit_scale\":\"HALF\"}"), "FIX_SHEAR");
    mcp_t_cfg_refused(&h, MCP_T_CFG("{\"bone\":\"pai\",\"lock_rotation\":\"W\"}"), "XYZ");
    mcp_t_cfg_refused(&h, MCP_T_CFG("{\"bone\":\"pai\",\"ik\":{\"min\":[10,0,0]}}"), "-180 to 0");
    mcp_t_cfg_refused(&h, MCP_T_CFG("{\"bone\":\"pai\",\"ik\":{\"stifness\":[0,0,0]}}"), "stifness");
    mcp_t_cfg_refused(&h, MCP_T_CFG("{\"bone\":\"fita\",\"bbone\":{\"segments\":33}}"), "1 to 32");
    mcp_t_cfg_refused(&h, MCP_T_CFG("{\"bone\":\"fita\",\"bbone\":{\"handle_end\":\"fita\"}}"), "itself");
    mcp_t_cfg_refused(&h, MCP_T_CFG("{\"bone\":\"fita\",\"bbone\":{\"handle_end\":\"nada\"}}"), "get_bones");
    mcp_t_cfg_refused(&h, MCP_T_CFG("{\"bone\":\"pai\",\"lock\":true}"), "\"lock\"");
    mcp_t_cfg_refused(&h, "{\"armature\":\"R\",\"display\":\"WIRE\"}", "OCTAHEDRAL");
    mcp_t_cfg_refused(&h, "{\"armature\":\"R\"}", "set");
#undef MCP_T_CFG
    h.access = MCP_ACCESS_READ;
    mcp_t_cfg_refused(&h, "{\"armature\":\"R\",\"in_front\":false}", "read only");
    h.access = MCP_ACCESS_EDIT;

    // undo: the armature as the app keeps it
    armature_free(&s.armatures[ai]);
    CHECK(armature_copy(&s.armatures[ai], &before), "desfeito");
    armature_free(&before);
    a = &s.armatures[ai];
    p = mcp_t_bone(a, "solto");
    CHECK(a->display != ARM_BBONE && p && !p->hide_select && !p->no_local_location && !p->lock_rot[1] &&
              mcp_t_bone(a, "fita")->bbone_segments == 1,
          "desfazer volta os ajustes");
    scene_clear(&s);
}
