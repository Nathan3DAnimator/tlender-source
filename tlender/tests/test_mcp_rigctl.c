// MCP tests of the rig controls: custom properties, drivers and custom bone shapes (tlender_tests mcp-rig). Included by
// test_core.c after test_mcp_rig.c (mcp_t_has, mcp_t_view_refused, mcp_t_bone, mcp_t_dist).
#include "bone_shape.h"
#include "rig.h"

#define MCP_T_CTL_BONES                                                                                                \
    "{\"armature\":\"Rig\",\"create\":true,\"bones\":["                                                                \
    "{\"name\":\"raiz\",\"head\":[0,0,0],\"tail\":[0,0.3,0],\"deform\":false},"                                        \
    "{\"name\":\"ctrl\",\"head\":[1,0,0],\"tail\":[1,0,0.3],\"deform\":false}]}"

// The call is refused with `words` and nothing of the rig data changed (bytes of the properties, drivers, steps).
static void mcp_t_ctl_refused(McpHost* h, const char* tool, const char* args, const char* words) {
    Scene* s = h->scene;
    int props = s->rig.prop_count, drivers = s->rig.driver_count, steps = g_mcp_undos;
    size_t bytes = sizeof(CustomProp) * (size_t)props, dbytes = sizeof(Driver) * (size_t)drivers;
    void* before = malloc(bytes + dbytes + 1);
    if (!before) return;
    if (bytes) memcpy(before, s->rig.props, bytes);
    if (dbytes) memcpy((char*)before + bytes, s->rig.drivers, dbytes);
    mcp_t_view_refused(h, tool, args, words);
    bool same = s->rig.prop_count == props && s->rig.driver_count == drivers && g_mcp_undos == steps &&
                (!bytes || !memcmp(before, s->rig.props, bytes));
    for (int i = 0; same && i < drivers; i++) { // `invalid` is the evaluation's own flag
        const Driver* was = (const Driver*)((char*)before + bytes) + i;
        const Driver* now = &s->rig.drivers[i];
        same = was->object == now->object && was->channel == now->channel && !strcmp(was->prop, now->prop) &&
               !strcmp(was->bone, now->bone) && !strcmp(was->expr, now->expr) && was->var_count == now->var_count &&
               was->enabled == now->enabled && !memcmp(was->vars, now->vars, sizeof was->vars[0] * (size_t)was->var_count);
    }
    CHECK(same, "recusada não muda nada nem faz passo: %.200s", args);
    free(before);
}

static void test_mcp_custom_props(void) {
    printf("MCP: S9 propriedades personalizadas (criar, mudar, ler, remover em lote; recusas; desfazer)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    free(mcp_t_tool(&h, "create_bones", MCP_T_CTL_BONES, &e));
    int arm = mcp_t_find(&s, "Rig");
    CHECK(!e && arm >= 0, "o armature");
    if (arm < 0) {
        scene_clear(&s);
        return;
    }
    RigData before;
    CHECK(rig_data_copy(&before, &s.rig), "cópia do desfazer");
    g_mcp_undos = 0;
    mcp_t_has(&h, "interruptor e outras no osso", "custom_props",
              "{\"object\":\"Rig\",\"bone\":\"ctrl\",\"add\":["
              "{\"name\":\"ik_fk\",\"value\":0,\"min\":0,\"max\":1,\"description\":\"0 FK, 1 IK\"},"
              "{\"name\":\"dedos\",\"type\":\"int\",\"value\":3,\"min\":0,\"max\":5},"
              "{\"name\":\"visivel\",\"type\":\"bool\",\"value\":false}]}",
              (const char* const[]){ "\"bone\":\"ctrl\"", "\"name\":\"ik_fk\"", "\"type\":\"float\"", "\"value\":0,", "\"max\":1,",
                                     "\"description\":\"0 FK, 1 IK\"", "\"type\":\"int\"", "\"type\":\"bool\"", NULL });
    int p = rig_prop_find(&s, arm, "ctrl", "ik_fk");
    CHECK(g_mcp_undos == 1 && s.rig.prop_count == 3 && p >= 0 && s.rig.props[p].value == 0.0f && s.rig.props[p].min == 0.0f &&
              s.rig.props[p].max == 1.0f && s.rig.props[p].soft_max == 1.0f,
          "as três, 1 passo (%d)", g_mcp_undos);
    // the same name on the object itself is another property
    mcp_t_has(&h, "no objeto", "custom_props", "{\"object\":\"Rig\",\"add\":[{\"name\":\"ik_fk\",\"value\":2.5}]}",
              (const char* const[]){ "\"value\":2.5", NULL });
    CHECK(s.rig.prop_count == 4, "quatro");
    // set many: value, limits and a new name
    g_mcp_undos = 0;
    mcp_t_has(&h, "mudar em lote", "custom_props",
              "{\"object\":\"Rig\",\"bone\":\"ctrl\",\"set\":{\"ik_fk\":{\"value\":0.5},\"dedos\":{\"max\":10,\"value\":8,"
              "\"name\":\"quantos\"}},\"remove\":[\"visivel\"]}",
              (const char* const[]){ "\"value\":0.5", "\"name\":\"quantos\"", "\"value\":8,", NULL });
    p = rig_prop_find(&s, arm, "ctrl", "quantos");
    CHECK(g_mcp_undos == 1 && p >= 0 && s.rig.props[p].value == 8.0f && rig_prop_find(&s, arm, "ctrl", "dedos") < 0 &&
              rig_prop_find(&s, arm, "ctrl", "visivel") < 0,
          "renomeada, removida, 1 passo");

    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\",\"bone\":\"ctrl\",\"set\":{\"ik_fk\":{\"value\":2}}}", "0 to 1");
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\",\"bone\":\"ctrl\",\"set\":{\"nada\":{\"value\":1}}}", "\"ik_fk\"");
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\",\"bone\":\"ctrl\",\"add\":[{\"name\":\"ik_fk\"}]}", "already");
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\",\"add\":[{\"name\":\"a\"},{\"name\":\"con1\"}]}", "reserved");
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\",\"add\":[{\"name\":\"a\",\"min\":2,\"max\":1}]}", "min");
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\",\"add\":[{\"name\":\"a\",\"type\":\"text\"}]}", "float, int or bool");
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\",\"add\":[{\"name\":\"a\",\"type\":\"int\",\"value\":1.5}]}", "whole");
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\",\"add\":[{\"name\":\"a\",\"maximum\":3}]}", "maximum");
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\",\"bone\":\"nada\",\"add\":[{\"name\":\"a\"}]}", "get_bones");
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\"}", "add, set or remove");
    h.access = MCP_ACCESS_READ;
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Rig\",\"remove\":[\"ik_fk\"]}", "read only");
    mcp_t_has(&h, "ler tudo", "get_custom_props", "{\"object\":\"Rig\"}",
              (const char* const[]){ "\"properties\":[{\"name\":\"ik_fk\"", "\"bones\":{\"ctrl\":[", NULL });
    h.access = MCP_ACCESS_EDIT;

    // undo: the rig data of before the first call comes back whole
    uint32_t revision = s.rig.revision;
    rig_data_free(&s.rig);
    CHECK(rig_data_copy(&s.rig, &before), "desfeito");
    rig_data_free(&before);
    s.rig.revision = revision;
    rig_touch(&s);
    CHECK(s.rig.prop_count == 0, "desfazer tira as propriedades");
    scene_clear(&s);
}

// A call that must succeed.
static void mcp_t_ctl(McpHost* h, const char* tool, const char* args) {
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    CHECK(!e, "%s %.160s: %s", tool, args, t);
    free(t);
}

// Vertex v of the mesh as it is drawn (shape keys, modifiers, armature), object space.
static vec3 mcp_t_drawn(const Scene* s, const char* name, uint32_t v) {
    int o = mcp_t_find(s, name);
    const Mesh* m = o >= 0 ? object_eval_mesh(s, &s->objects[o]) : NULL;
    return m && v < m->vert_count ? m->co[v] : v3(1e9f, 0, 0);
}

static float mcp_t_prop(const Scene* s, const char* object, const char* bone, const char* name) {
    int p = rig_prop_find(s, mcp_t_find(s, object), bone, name);
    return p >= 0 ? s->rig.props[p].value : -1e9f;
}

// A leg with an IK whose influence is the "ik_fk" switch, as an AI would build it with the tools alone.
static void test_mcp_ikfk_switch(void) {
    printf("MCP: S9 interruptor IK/FK de ponta a ponta (o valor move o vértice)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    mcp_t_ctl(&h, "create_bones", MCP_T_LEG);
    // vertex 0 sits on the ankle and follows the shin
    mcp_t_ctl(&h, "create_mesh", "{\"name\":\"Pe\",\"verts\":[0,0,0,0.1,0,0,0,0.1,0],\"faces\":[[0,1,2]]}");
    mcp_t_ctl(&h, "bind_mesh", "{\"mesh\":\"Pe\",\"armature\":\"Perna\",\"weights\":\"empty\"}");
    mcp_t_ctl(&h, "set_weights", "{\"object\":\"Pe\",\"group\":\"canela\",\"create\":true,\"all\":true,\"value\":1}");
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"Perna\",\"bones\":{\"alvo\":{\"location\":[0,0.3,0.4]}}}");
    mcp_t_ctl(&h, "custom_props",
              "{\"object\":\"Perna\",\"bone\":\"alvo\",\"add\":[{\"name\":\"ik_fk\",\"value\":0,\"min\":0,\"max\":1}]}");
    mcp_t_ctl(&h, "constraints",
              "{\"object\":\"Perna\",\"bone\":\"canela\",\"add\":[{\"type\":\"IK\",\"target_bone\":\"alvo\",\"chain\":2,"
              "\"iterations\":500}]}");
    int arm = mcp_t_find(&s, "Perna");
    if (arm < 0) {
        scene_clear(&s);
        return;
    }
    vec3 target = mcp_t_posed_head(&s, arm, "alvo");
    CHECK(mcp_t_dist(mcp_t_drawn(&s, "Pe", 0), target) < 2e-3f, "sem driver o IK vale inteiro");

    RigData before;
    CHECK(rig_data_copy(&before, &s.rig), "cópia do desfazer");
    g_mcp_undos = 0;
    mcp_t_has(&h, "o driver da influência", "drivers",
              "{\"object\":\"Perna\",\"add\":[{\"bone\":\"canela\",\"path\":\"constraint:IK.influence\",\"expr\":\"chave\","
              "\"vars\":[{\"name\":\"chave\",\"bone\":\"alvo\",\"path\":\"prop:ik_fk\"}]}]}",
              (const char* const[]){ "\"path\":\"constraint:IK.influence\"", "\"expr\":\"chave\"", "\"value\":0", NULL });
    CHECK(g_mcp_undos == 1 && s.rig.driver_count == 1, "1 passo (%d)", g_mcp_undos);
    vec3 fk = mcp_t_drawn(&s, "Pe", 0);
    CHECK(mcp_t_dist(fk, v3(0, 0, 0)) < 1e-5f, "chave em 0: o pé fica no FK (%g %g %g)", fk.x, fk.y, fk.z);
    mcp_t_ctl(&h, "custom_props", "{\"object\":\"Perna\",\"bone\":\"alvo\",\"set\":{\"ik_fk\":{\"value\":1}}}");
    vec3 ik = mcp_t_drawn(&s, "Pe", 0);
    printf("  vértice do pé: FK (%.4f %.4f %.4f), IK (%.4f %.4f %.4f), alvo (%.4f %.4f %.4f)\n", fk.x, fk.y, fk.z, ik.x, ik.y, ik.z,
           target.x, target.y, target.z);
    CHECK(mcp_t_dist(ik, target) < 2e-3f && mcp_t_dist(ik, fk) > 0.3f, "chave em 1: o vértice vai ao alvo");
    mcp_t_ctl(&h, "custom_props", "{\"object\":\"Perna\",\"bone\":\"alvo\",\"set\":{\"ik_fk\":{\"value\":0.5}}}");
    vec3 mid = mcp_t_drawn(&s, "Pe", 0);
    CHECK(mcp_t_dist(mid, fk) > 0.05f && mcp_t_dist(mid, ik) > 0.05f, "em 0,5 fica no meio");
    mcp_t_ctl(&h, "custom_props", "{\"object\":\"Perna\",\"bone\":\"alvo\",\"set\":{\"ik_fk\":{\"value\":0}}}");
    CHECK(mcp_t_dist(mcp_t_drawn(&s, "Pe", 0), fk) < 1e-5f, "e volta ao FK");
    // a property a driver reads stays
    mcp_t_ctl_refused(&h, "custom_props", "{\"object\":\"Perna\",\"bone\":\"alvo\",\"remove\":[\"ik_fk\"]}", "driver uses");

    // a second constraint in front, then removed: the driver stays on the IK
    mcp_t_ctl(&h, "constraints",
              "{\"object\":\"Perna\",\"bone\":\"livre\",\"add\":[{\"type\":\"LIMIT_ROTATION\",\"axes\":\"X\"},"
              "{\"type\":\"COPY_ROTATION\",\"name\":\"Segue\",\"target_bone\":\"guia\"}]}");
    mcp_t_ctl(&h, "drivers",
              "{\"object\":\"Perna\",\"add\":[{\"bone\":\"livre\",\"path\":\"constraint:Segue.influence\",\"expr\":\"k\","
              "\"vars\":[{\"name\":\"k\",\"bone\":\"alvo\",\"path\":\"prop:ik_fk\"}]}]}");
    mcp_t_ctl(&h, "constraints", "{\"object\":\"Perna\",\"bone\":\"livre\",\"remove\":[\"Limit Rotation\"]}");
    mcp_t_has(&h, "o driver seguiu a restrição", "get_drivers", "{\"object\":\"Perna\",\"bone\":\"livre\"}",
              (const char* const[]){ "\"path\":\"constraint:Segue.influence\"", "\"data_path\":\"con0\"", "\"total\":1", NULL });
    const Bone* free_bone = mcp_t_bone(&s.armatures[s.objects[arm].armature], "livre");
    CHECK(free_bone && free_bone->con_count == 1 && free_bone->cons[0].influence == 0.0f, "e continua mandando nela");
    mcp_t_ctl(&h, "constraints", "{\"object\":\"Perna\",\"bone\":\"livre\",\"remove\":[\"Segue\"]}");
    CHECK(s.rig.driver_count == 1, "remover a restrição remove o driver dela (%d)", s.rig.driver_count);

    // undo: the whole rig data back (drivers gone), the IK at full influence again
    uint32_t revision = s.rig.revision;
    float influence = 1.0f;
    rig_data_free(&s.rig);
    CHECK(rig_data_copy(&s.rig, &before), "desfeito");
    rig_data_free(&before);
    s.rig.revision = revision;
    mcp_t_bone(&s.armatures[s.objects[arm].armature], "canela");
    ((Bone*)mcp_t_bone(&s.armatures[s.objects[arm].armature], "canela"))->cons[0].influence = influence;
    rig_touch(&s);
    mcp_scene_refresh(&s);
    CHECK(s.rig.driver_count == 0 && mcp_t_dist(mcp_t_drawn(&s, "Pe", 0), target) < 2e-3f, "sem o driver o IK volta a valer");
    scene_clear(&s);
}

// Drivers on the other kinds of properties, the variable types, the refusals and the cycles.
static void test_mcp_drivers_kinds(void) {
    printf("MCP: S9 drivers em qualquer propriedade, tipos de variável, recusas e ciclos\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    mcp_t_ctl(&h, "create_bones", MCP_T_LEG);
    mcp_t_ctl(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Cubo\",\"location\":[5,0,0]}");
    mcp_t_ctl(&h, "create_object", "{\"type\":\"empty\",\"name\":\"A\",\"location\":[0,0,0]}");
    mcp_t_ctl(&h, "create_object", "{\"type\":\"empty\",\"name\":\"B\",\"location\":[3,4,0]}");
    mcp_t_ctl(&h, "create_object", "{\"type\":\"empty\",\"name\":\"C\"}");
    mcp_t_ctl(&h, "create_object", "{\"type\":\"light\",\"name\":\"Luz\"}");
    mcp_t_ctl(&h, "create_material", "{\"name\":\"Tinta\",\"assign_to\":[\"Cubo\"]}");
    mcp_t_ctl(&h, "add_modifier", "{\"object\":\"Cubo\",\"type\":\"ARRAY\"}");
    mcp_t_ctl(&h, "shape_keys", "{\"object\":\"Cubo\",\"add\":[{\"name\":\"Cotovelo\",\"offsets\":{\"verts\":[0],\"d\":[0,0,1]}}]}");
    mcp_t_ctl(&h, "custom_props", "{\"object\":\"C\",\"add\":[{\"name\":\"a\",\"value\":2},{\"name\":\"b\",\"value\":0}]}");
    int arm = mcp_t_find(&s, "Perna"), cube = mcp_t_find(&s, "Cubo"), co = mcp_t_find(&s, "C"), light = mcp_t_find(&s, "Luz");
    if (arm < 0 || cube < 0 || co < 0 || light < 0) {
        CHECK(false, "a cena do teste");
        scene_clear(&s);
        return;
    }
    vec3 rest = s.meshes[s.objects[cube].mesh].co[0]; // the shape without the key

    g_mcp_undos = 0;
    mcp_t_has(&h, "um lote em muitas propriedades", "drivers",
              "{\"add\":["
              "{\"object\":\"Cubo\",\"path\":\"shape_key:Cotovelo\",\"expr\":\"clamp(ang / radians(90), 0, 1)\",\"vars\":["
              "{\"name\":\"ang\",\"type\":\"transform\",\"object\":\"Perna\",\"bone\":\"livre\",\"transform\":\"rotation.x\","
              "\"space\":\"local\"}]},"
              "{\"object\":\"C\",\"path\":\"location.z\",\"expr\":\"d\",\"vars\":[{\"name\":\"d\",\"type\":\"distance\","
              "\"targets\":[{\"object\":\"A\"},{\"object\":\"B\"}]}]},"
              "{\"object\":\"C\",\"path\":\"rotation.z\",\"expr\":\"radians(30)\",\"vars\":[]},"
              "{\"object\":\"Perna\",\"bone\":\"polo\",\"path\":\"location.x\",\"type\":\"sum\",\"vars\":["
              "{\"object\":\"C\",\"path\":\"prop:a\"},{\"name\":\"outra\",\"object\":\"C\",\"path\":\"prop:a\"}]},"
              "{\"object\":\"Cubo\",\"path\":\"modifier:Array.count\",\"expr\":\"var + 1\",\"vars\":[{\"object\":\"C\",\"path\":\"prop:a\"}]},"
              "{\"object\":\"Luz\",\"path\":\"data.energy\",\"expr\":\"var * 100\",\"vars\":[{\"object\":\"C\",\"path\":\"prop:a\"}]},"
              "{\"object\":\"Cubo\",\"path\":\"material_slots[0].material.node_tree.nodes[\\\"Principled BSDF\\\"].inputs[\\\"Roughness\\\"]"
              ".default_value\",\"expr\":\"var / 8\",\"vars\":[{\"object\":\"C\",\"path\":\"prop:a\"}]},"
              "{\"scene\":true,\"path\":\"view_settings.exposure\",\"expr\":\"var / 4\",\"vars\":[{\"object\":\"C\",\"path\":\"prop:a\"}]},"
              "{\"object\":\"Cubo\",\"path\":\"location.y\",\"expr\":\"x\",\"vars\":[{\"name\":\"x\",\"object\":\"Cubo\",\"path\":\"location.x\"}]}"
              "]}",
              (const char* const[]){ "\"path\":\"shape_key:Cotovelo\"", "\"path\":\"modifier:Array.count\"", "\"scene\":true", NULL });
    CHECK(g_mcp_undos == 1 && s.rig.driver_count == 9, "1 passo, nove drivers (%d, %d)", g_mcp_undos, s.rig.driver_count);
    for (int i = 0; i < s.rig.driver_count; i++)
        CHECK(!rig_driver_error(&s, i), "driver %d sem erro: %s", i, rig_driver_error(&s, i) ? rig_driver_error(&s, i) : "");
    CHECK(fabsf(s.objects[co].loc.z - 5.0f) < 1e-5f && fabsf(s.objects[co].rot.z - TL_PI / 6.0f) < 1e-5f, "distância 5 e 30 graus");
    int ai = s.objects[arm].armature;
    CHECK(mcp_t_bone(&s.armatures[ai], "polo")->loc.x == 4.0f, "soma no osso");
    CHECK(fabsf(s.objects[light].light_power_w - 200.0f) < 1e-3f, "a luz");
    CHECK(fabsf(s.render.exposure - 0.5f) < 1e-5f, "a exposição da cena %g", s.render.exposure);
    CHECK(fabsf(s.objects[cube].loc.y - 5.0f) < 1e-5f, "objeto lê o próprio x");
    CHECK(mcp_t_dist(mcp_t_drawn(&s, "Cubo", 0), rest) < 1e-5f, "braço reto: shape key em 0");
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"Perna\",\"bones\":{\"livre\":{\"rotation_euler\":[90,0,0]}}}");
    vec3 bent = mcp_t_drawn(&s, "Cubo", 0);
    CHECK(fabsf((bent.z - rest.z) - 1.0f) < 1e-4f, "osso a 90 graus: o vértice sobe 1 (%g)", bent.z - rest.z);
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"Perna\",\"bones\":{\"livre\":{\"rotation_euler\":[45,0,0]}}}");
    CHECK(fabsf((mcp_t_drawn(&s, "Cubo", 0).z - rest.z) - 0.5f) < 1e-4f, "a 45 graus, metade");

    // read
    h.access = MCP_ACCESS_READ;
    mcp_t_has(&h, "ler todos", "get_drivers", "{}",
              (const char* const[]){ "\"total\":9", "\"transform\":\"rotation.x\"", "\"space\":\"local\"", "\"type\":\"distance\"",
                                     "\"path\":\"prop:a\"", NULL });
    mcp_t_has(&h, "uma página", "get_drivers", "{\"count\":2}", (const char* const[]){ "\"next\":2", NULL });
    mcp_t_ctl_refused(&h, "drivers", "{\"remove\":[{\"object\":\"C\",\"path\":\"location.z\"}]}", "read only");
    h.access = MCP_ACCESS_EDIT;

    // errors that teach, nothing changed
#define MCP_T_ADD(body) "{\"object\":\"C\",\"add\":[" body "]}"
#define MCP_T_VA "\"vars\":[{\"object\":\"C\",\"path\":\"prop:a\"}]"
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"scale.x\",\"expr\":\"var +\"," MCP_T_VA "}"), "add[0].expr");
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"scale.x\",\"expr\":\"nada * 2\"," MCP_T_VA "}"), "nada");
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"scale\",\"expr\":\"1\"}"), "scale.x");
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"prop:z\",\"expr\":\"1\"}"), "custom_props");
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"energia\",\"expr\":\"1\"}"), "shape_key:");
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"constraint:Nada.influence\",\"expr\":\"1\"}"), "constraints");
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"scale.x\",\"type\":\"sum\",\"vars\":[]}"), "vars");
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"scale.x\",\"vars\":[{\"name\":\"max\",\"path\":\"prop:a\"}],\"expr\":\"max\"}"),
                      "reserved");
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"location.z\",\"expr\":\"1\"}"), "set");
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"scale.x\",\"expr\":\"1\"},{\"path\":\"scale.x\",\"expr\":\"2\"}"), "twice");
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"scale.x\",\"expr\":\"1\"},{\"path\":\"scale.y\",\"expresion\":\"2\"}"),
                      "expresion");
    mcp_t_ctl_refused(&h, "drivers", "{\"set\":[{\"object\":\"C\",\"path\":\"scale.x\",\"expr\":\"1\"}]}", "no driver");
    mcp_t_ctl_refused(&h, "drivers",
                      "{\"add\":[{\"object\":\"Perna\",\"bone\":\"livre\",\"path\":\"rotation_euler.x\",\"expr\":\"1\"}]}", "quaternion");
    mcp_t_ctl_refused(&h, "drivers",
                      MCP_T_ADD("{\"path\":\"scale.x\",\"expr\":\"v\",\"vars\":[{\"name\":\"v\",\"type\":\"transform\","
                                "\"object\":\"Perna\",\"bone\":\"nada\",\"transform\":\"rotation.x\"}]}"),
                      "get_bones");
    // cycles: a property reading itself, two reading each other, a target of an IK following the chain
    mcp_t_ctl_refused(&h, "drivers", MCP_T_ADD("{\"path\":\"prop:a\",\"expr\":\"var + 1\"," MCP_T_VA "}"), "itself");
    mcp_t_ctl_refused(&h, "drivers",
                      MCP_T_ADD("{\"path\":\"prop:a\",\"expr\":\"var\",\"vars\":[{\"object\":\"C\",\"path\":\"prop:b\"}]},"
                                "{\"path\":\"prop:b\",\"expr\":\"var\"," MCP_T_VA "}"),
                      "cycle");
    CHECK(mcp_t_prop(&s, "C", "", "a") == 2.0f && mcp_t_prop(&s, "C", "", "b") == 0.0f && rig_cycle_count(&s) == 0,
          "o ciclo recusado devolve os valores (%g %g)", mcp_t_prop(&s, "C", "", "a"), mcp_t_prop(&s, "C", "", "b"));
    mcp_t_ctl(&h, "constraints",
              "{\"object\":\"Perna\",\"bone\":\"canela\",\"add\":[{\"type\":\"IK\",\"target_bone\":\"alvo\",\"chain\":2}]}");
    mcp_t_ctl_refused(&h, "drivers",
                      "{\"add\":[{\"object\":\"Perna\",\"bone\":\"alvo\",\"path\":\"location.x\",\"expr\":\"v\",\"vars\":["
                      "{\"name\":\"v\",\"type\":\"transform\",\"object\":\"Perna\",\"bone\":\"canela\",\"transform\":\"location.x\","
                      "\"space\":\"world\"}]}]}",
                      "cycle");
    CHECK(rig_cycle_count(&s) == 0 && mcp_t_bone(&s.armatures[ai], "alvo")->loc.x == 0.0f, "sem ciclo e o alvo no lugar");

    // set: only what is given changes; bool property of a constraint; enabled; remove in a batch
    g_mcp_undos = 0;
    mcp_t_has(&h, "mudar e remover em lote", "drivers",
              "{\"set\":[{\"object\":\"C\",\"path\":\"location.z\",\"expr\":\"d * 2\"},"
              "{\"object\":\"C\",\"path\":\"rotation.z\",\"enabled\":false}],"
              "\"remove\":[{\"object\":\"Cubo\",\"path\":\"location.y\"},{\"object\":\"Luz\",\"path\":\"data.energy\"}],"
              "\"add\":[{\"object\":\"Perna\",\"bone\":\"canela\",\"path\":\"constraint:IK.enabled\",\"expr\":\"var > 1\"," MCP_T_VA "}]}",
              (const char* const[]){ "\"removed\":2", "\"expr\":\"d * 2\"", "\"enabled\":false", NULL });
    CHECK(g_mcp_undos == 1 && s.rig.driver_count == 8 && fabsf(s.objects[co].loc.z - 10.0f) < 1e-5f, "1 passo, 8 drivers, %g",
          s.objects[co].loc.z);
    mcp_t_ctl(&h, "custom_props", "{\"object\":\"C\",\"set\":{\"a\":{\"value\":0.5}}}");
    CHECK(!mcp_t_bone(&s.armatures[ai], "canela")->cons[0].enabled, "o driver desliga a restrição");
#undef MCP_T_ADD
#undef MCP_T_VA
    scene_clear(&s);
}

static float mcp_t_axis_len(mat4 m, int col) { return v3_len(v3(m.m[4 * col], m.m[4 * col + 1], m.m[4 * col + 2])); }

static void test_mcp_bone_shapes(void) {
    printf("MCP: formas dos ossos (embutidas, objeto, transformações, cores; em lote; recusas; desfazer)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    mcp_t_ctl(&h, "create_bones", MCP_T_CTL_BONES);
    mcp_t_ctl(&h, "create_object", "{\"type\":\"torus\",\"name\":\"WGT_roda\"}");
    mcp_t_ctl(&h, "create_object", "{\"type\":\"camera\",\"name\":\"Cam\"}");
    int arm = mcp_t_find(&s, "Rig"), wgt = mcp_t_find(&s, "WGT_roda");
    CHECK(arm >= 0 && wgt >= 0, "o armature e o widget");
    if (arm < 0 || wgt < 0) {
        scene_clear(&s);
        return;
    }
    int ai = s.objects[arm].armature;
    Armature before;
    CHECK(armature_copy(&before, &s.armatures[ai]), "cópia do desfazer");
    s.armatures[ai].show_shapes = false;
    g_mcp_undos = 0;
    mcp_t_has(&h, "em lote", "bone_shapes",
              "{\"armature\":\"Rig\",\"set\":["
              "{\"bones\":[\"raiz\",\"ctrl\"],\"shape\":\"circle\",\"shape_scale\":2,\"hide_bone\":true,\"color\":\"THEME04\"},"
              "{\"bone\":\"ctrl\",\"object\":\"WGT_roda\",\"transform_bone\":\"raiz\",\"offset\":[0,0.1,0],\"rotation\":[90,0,0],"
              "\"scale\":[1,2,3],\"scale_to_bone_length\":false,\"wireframe\":true,\"wire_width\":3,"
              "\"pose_color\":{\"normal\":[1,0,0],\"select\":[0,1,0],\"active\":[0,0,1]}}]}",
              (const char* const[]){ "\"name\":\"ctrl\"", "\"object\":\"WGT_roda\"", "\"transform_bone\":\"raiz\"", "\"shape\":\"circle\"",
                                     "\"color\":\"THEME04\"", "\"rotation\":[90,0,0]", "\"wire_width\":3", "\"show_shapes\":true", NULL });
    const Armature* a = &s.armatures[ai];
    const Bone* c = mcp_t_bone(a, "ctrl");
    const Bone* r = mcp_t_bone(a, "raiz");
    CHECK(g_mcp_undos == 1 && a->show_shapes && r->shape == BSHAPE_CIRCLE && r->shape_scale == 2.0f && r->shape_wire && r->color == 4 &&
              c->shape == BSHAPE_CIRCLE && !strcmp(c->shape_object, "WGT_roda") && !strcmp(c->shape_xform, "raiz") &&
              !c->shape_bone_length && c->shape_wireframe && c->shape_wire_width == 3.0f && c->pose_color == TL_BONE_COLOR_CUSTOM &&
              c->pose_color_custom[1][1] == 1.0f && fabsf(c->shape_rotation.x - TL_PI * 0.5f) < 1e-6f && c->shape_scale_xyz.z == 3.0f,
          "os campos, 1 passo (%d)", g_mcp_undos);
    CHECK(bone_shape_object(&s, a, (int)(c - a->bones)) == wgt, "o programa acha o objeto");
    // drawn at the pose of the transform bone (raiz, along Y from the origin), moved by the offset, sizes 2 * [1,2,3]
    mat4 m = bone_shape_matrix(a, (int)(c - a->bones));
    CHECK(mcp_t_dist(v3(m.m[12], m.m[13], m.m[14]), v3(0, 0.1f, 0)) < 1e-5f && fabsf(mcp_t_axis_len(m, 0) - 2.0f) < 1e-5f &&
              fabsf(mcp_t_axis_len(m, 2) - 6.0f) < 1e-5f,
          "a matriz da forma: %g %g %g, x %g z %g", m.m[12], m.m[13], m.m[14], mcp_t_axis_len(m, 0), mcp_t_axis_len(m, 2));
    mcp_t_ctl(&h, "set_pose", "{\"armature\":\"Rig\",\"bones\":{\"raiz\":{\"location\":[0,0.5,0]}}}");
    m = bone_shape_matrix(&s.armatures[ai], (int)(c - a->bones));
    CHECK(fabsf(m.m[13] - 0.6f) < 1e-5f, "segue o osso de transformação: %g", m.m[13]);

#define MCP_T_SET(body) "{\"armature\":\"Rig\",\"set\":[" body "]}"
    static const char* const refused[][2] = {
        { MCP_T_SET("{\"bone\":\"raiz\",\"shape\":\"cube\"},{\"bone\":\"nada\",\"shape\":\"cube\"}"), "get_bones" },
        { MCP_T_SET("{\"bone\":\"raiz\",\"shape\":\"estrela\"}"), "diamond" },
        { MCP_T_SET("{\"bone\":\"raiz\",\"object\":\"Cam\"}"), "mesh or an empty" },
        { MCP_T_SET("{\"bone\":\"raiz\",\"object\":\"Nada\"}"), "create_object" },
        { MCP_T_SET("{\"bone\":\"raiz\",\"transform_bone\":\"nada\"}"), "transform_bone" },
        { MCP_T_SET("{\"bone\":\"raiz\",\"wire_width\":20}"), "1 to 16" },
        { MCP_T_SET("{\"bone\":\"raiz\",\"color\":\"AZUL\"}"), "THEME" },
        { MCP_T_SET("{\"bone\":\"raiz\",\"widht\":2}"), "widht" },
        { MCP_T_SET("{\"shape\":\"cube\"}"), "bone" },
        { "{\"armature\":\"Rig\"}", "set" },
        { "{\"armature\":\"Cam\",\"show_shapes\":true}", "armature" },
    };
    for (int i = 0; i < (int)(sizeof refused / sizeof refused[0]); i++) {
        int steps = g_mcp_undos;
        a = &s.armatures[ai];
        Bone first = a->bones[0];
        mcp_t_view_refused(&h, "bone_shapes", refused[i][0], refused[i][1]);
        CHECK(g_mcp_undos == steps && !memcmp(&first, &s.armatures[ai].bones[0], sizeof first), "recusada não muda nada: %s",
              refused[i][0]);
    }
#undef MCP_T_SET
    h.access = MCP_ACCESS_READ;
    mcp_t_view_refused(&h, "bone_shapes", "{\"armature\":\"Rig\",\"show_shapes\":false}", "read only");
    mcp_t_has(&h, "ler", "get_bone_shapes", "{\"armature\":\"Rig\"}",
              (const char* const[]){ "\"name\":\"raiz\"", "\"hide_bone\":true", "\"pose_color\":{\"normal\":[1,0,0]", "\"total\":2", NULL });
    mcp_t_has(&h, "ler um", "get_bone_shapes", "{\"armature\":\"Rig\",\"bones\":[\"ctrl\"]}",
              (const char* const[]){ "\"total\":1", "\"object_found\":true", NULL });
    h.access = MCP_ACCESS_EDIT;

    mcp_t_has(&h, "voltar ao osso comum", "bone_shapes",
              "{\"armature\":\"Rig\",\"set\":[{\"bone\":\"ctrl\",\"reset\":true,\"color\":\"DEFAULT\",\"pose_color\":\"DEFAULT\"}]}",
              (const char* const[]){ "\"name\":\"ctrl\"", NULL });
    c = mcp_t_bone(&s.armatures[ai], "ctrl");
    CHECK(!c->shape && !c->shape_object[0] && !c->shape_xform[0] && c->shape_bone_length && c->shape_wire_width == 1.0f && !c->color &&
              !c->pose_color && c->shape_scale_xyz.x == 1.0f && c->shape_offset.y == 0.0f,
          "como um osso novo");

    // undo (app.c keeps armature_copy of each armature: the shapes are fields of the bones)
    armature_free(&s.armatures[ai]);
    CHECK(armature_copy(&s.armatures[ai], &before), "desfeito");
    armature_free(&before);
    r = mcp_t_bone(&s.armatures[ai], "raiz");
    CHECK(!r->shape && !r->color && !r->shape_wire, "desfazer volta as formas");
    scene_clear(&s);
}

static void test_mcp_rigctl_all(void) {
    test_mcp_custom_props();
    test_mcp_ikfk_switch();
    test_mcp_drivers_kinds();
    test_mcp_bone_shapes();
}
