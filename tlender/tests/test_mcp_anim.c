// MCP tests of the animation tools (tlender_tests mcp-anim). Included by test_core.c after test_mcp.c, test_mcp_mesh.c
// (mcp_t_cube_object) and test_mcp_view.c (mcp_t_view, mcp_t_cover, mcp_t_view_refused).
#include "anim.h"
#include "mcp_anim.h"
#include "mesh_undo.h"
#include "rig.h"
#include "shapekey.h"

// The call fails, says `words`, and changes neither the timeline nor the undo history.
static void mcp_t_time_refused(McpHost* h, const char* args, const char* words) {
    SceneTimeState before, after;
    memset(&before, 0, sizeof before);
    memset(&after, 0, sizeof after);
    scene_time_capture(&before, h->scene);
    int frame = h->scene->frame_current, steps = g_mcp_undos;
    mcp_t_view_refused(h, "set_frame", args, words);
    scene_time_capture(&after, h->scene);
    CHECK(memcmp(&before, &after, sizeof before) == 0 && h->scene->frame_current == frame && g_mcp_undos == steps,
          "set_frame %s recusada não muda nada", args);
}

static bool mcp_t_time_is(const Scene* s, int start, int end, float fps, bool preview, int p0, int p1) {
    return s->frame_start == start && s->frame_end == end && s->fps == fps && s->use_preview == preview && s->preview_start == p0 &&
           s->preview_end == p1;
}

static void test_mcp_set_frame(void) {
    printf("MCP: set_frame (ordem, fps, prévia) e o desfazer do tempo\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    s.frame_start = 1;
    s.frame_end = 250;
    s.frame_current = 1;
    s.fps = 24;
    s.use_preview = false;
    s.preview_start = 1;
    s.preview_end = 250;
    g_mcp_undos = 0;
    // the new range first, then the frame: 300 is inside 1..400, not cut at the old end
    mcp_t_has(&h, "frame fora do intervalo antigo", "set_frame", "{\"frame\":300,\"start\":1,\"end\":400}",
              (const char* const[]){ "frame 300 (1-400) fps 24", NULL });
    CHECK(s.frame_current == 300 && s.frame_end == 400 && g_mcp_undos == 1, "frame %d (%d-%d), %d passo(s)", s.frame_current, s.frame_start,
          s.frame_end, g_mcp_undos);
    mcp_t_has(&h, "só o frame", "set_frame", "{\"frame\":12}", (const char* const[]){ "frame 12 (1-400)", NULL });
    CHECK(g_mcp_undos == 1, "andar no tempo não é passo: %d", g_mcp_undos);

    // Ctrl+Z (app.c's UndoState keeps a SceneTimeState, captured and restored by these same calls)
    s.frame_end = 250;
    SceneTimeState first, second;
    scene_time_capture(&first, &s);
    mcp_t_has(&h, "intervalo, fps e prévia", "set_frame",
              "{\"frame\":30,\"start\":10,\"end\":50,\"fps\":30,\"preview\":{\"start\":12,\"end\":20}}",
              (const char* const[]){ "frame 30 (10-50) fps 30 preview 12-20", NULL });
    CHECK(mcp_t_time_is(&s, 10, 50, 30, true, 12, 20) && g_mcp_undos == 2, "aplicado, 1 passo (%d)", g_mcp_undos);
    scene_time_capture(&second, &s);
    s.object_count = 0;
    scene_time_restore(&s, &first);
    CHECK(mcp_t_time_is(&s, 1, 250, 24, false, 1, 250), "desfeito: %d-%d fps %g prévia %d %d-%d", s.frame_start, s.frame_end, s.fps,
          s.use_preview, s.preview_start, s.preview_end);
    CHECK(s.frame_current == 30, "o quadro atual não é do desfazer: %d", s.frame_current);
    scene_time_restore(&s, &second);
    CHECK(mcp_t_time_is(&s, 10, 50, 30, true, 12, 20), "refeito: %d-%d fps %g", s.frame_start, s.frame_end, s.fps);
    mcp_t_has(&h, "prévia desligada", "set_frame", "{\"frame\":30,\"preview\":false}", (const char* const[]){ "(10-50) fps 30", NULL });
    CHECK(!s.use_preview && g_mcp_undos == 3, "sem prévia, 1 passo (%d)", g_mcp_undos);
    mcp_t_has(&h, "os mesmos valores", "set_frame", "{\"frame\":30,\"start\":10,\"end\":50,\"fps\":30,\"preview\":false}",
              (const char* const[]){ "(10-50)", NULL });
    CHECK(g_mcp_undos == 3, "nada mudou, nenhum passo: %d", g_mcp_undos);

    mcp_t_time_refused(&h, "{\"frame\":20,\"start\":60}", "after");
    mcp_t_time_refused(&h, "{\"frame\":20,\"start\":30,\"end\":29}", "after");
    mcp_t_time_refused(&h, "{\"frame\":20,\"end\":1e30}", "\"end\"");
    mcp_t_time_refused(&h, "{\"frame\":1e30}", "\"frame\"");
    mcp_t_time_refused(&h, "{\"frame\":\"dez\"}", "\"frame\"");
    mcp_t_time_refused(&h, "{\"frame\":20,\"fps\":0}", "\"fps\"");
    mcp_t_time_refused(&h, "{\"frame\":20,\"end\":40,\"fps\":241}", "\"fps\"");
    mcp_t_time_refused(&h, "{\"frame\":20,\"preview\":true}", "preview");
    mcp_t_time_refused(&h, "{\"frame\":20,\"preview\":{\"start\":5}}", "preview");
    mcp_t_time_refused(&h, "{\"frame\":20,\"end\":40,\"preview\":{\"start\":9,\"end\":8}}", "preview");
    scene_clear(&s);
}

static void test_mcp_pose_save(void) {
    printf("MCP: guardar e devolver a pose (objetos, ossos, shape keys)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    int obj = mcp_t_cube_object(&h);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    CHECK(obj >= 0 && arm >= 0, "o cubo e o armature");
    if (obj < 0 || arm < 0) {
        scene_clear(&s);
        return;
    }
    Mesh* m = &s.meshes[s.objects[obj].mesh];
    Armature* a = &s.armatures[s.objects[arm].armature];
    CHECK(shapekey_add(m, "", false) == 0 && shapekey_add(m, "Sorriso", false) == 1 && a->bone_count > 0, "shape keys e um osso");
    if (!m->sk || a->bone_count < 1) {
        scene_clear(&s);
        return;
    }
    s.objects[obj].loc = v3(1.5f, -2, 3);
    s.objects[obj].rot = v3(0.1f, 0.2f, 0.3f);
    s.objects[obj].scale = v3(2, 3, 4);
    a->bones[0].loc = v3(0.25f, 0.5f, 0.75f);
    a->bones[0].quat[0] = 0.5f, a->bones[0].quat[1] = 0.5f, a->bones[0].quat[2] = 0.5f, a->bones[0].quat[3] = 0.5f;
    a->bones[0].scale = v3(1.5f, 1.5f, 1.5f);
    m->sk->keys[1].value = 0.375f;
    McpPoseSave p;
    CHECK(mcp_pose_save(&s, &p), "guardada");
    s.objects[obj].loc = s.objects[obj].rot = s.objects[obj].scale = v3(9, 9, 9);
    a->bones[0].loc = a->bones[0].scale = v3(9, 9, 9);
    a->bones[0].quat[0] = a->bones[0].quat[1] = a->bones[0].quat[2] = a->bones[0].quat[3] = 9;
    m->sk->keys[1].value = 0.9f;
    mcp_pose_restore(&s, &p);
    const Object* o = &s.objects[obj];
    const Bone* b = &a->bones[0];
    CHECK(o->loc.x == 1.5f && o->loc.y == -2 && o->loc.z == 3 && o->rot.x == 0.1f && o->rot.z == 0.3f && o->scale.y == 3, "o objeto voltou");
    CHECK(b->loc.z == 0.75f && b->quat[0] == 0.5f && b->quat[3] == 0.5f && b->scale.x == 1.5f, "o osso voltou");
    CHECK(m->sk->keys[1].value == 0.375f, "a shape key voltou: %g", m->sk->keys[1].value);
    // other counts than at the save: nothing is written
    CHECK(shapekey_add(m, "Outra", false) == 2, "mais uma chave");
    s.objects[obj].loc = v3(7, 7, 7);
    mcp_pose_restore(&s, &p);
    CHECK(s.objects[obj].loc.x == 7, "contagens diferentes: nada escrito");
    mcp_pose_free(&p);
    mcp_pose_free(&p); // twice is fine
    scene_clear(&s);
}

static void test_mcp_render_frame(void) {
    printf("MCP: render_view num quadro (a pose do quadro; a cena volta igual)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    int obj = mcp_t_cube_object(&h);
    bool e = false, e2 = false;
    free(mcp_t_tool(&h, "create_material",
                    "{\"name\":\"Vermelho\",\"base_color\":[0,0,0],\"emission_color\":[1,0,0],\"emission_strength\":1,\"assign_to\":[\"Cubo\"]}", &e));
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_strength\":0}}", &e2));
    CHECK(obj >= 0 && !e && !e2, "o cubo vermelho no escuro");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    s.frame_current = 1;
    s.objects[obj].loc = v3(0, 0, 0);
    CHECK(anim_key_object(&s, obj, 1, KEY_LOC, s.layer_active, 0) > 0, "chave no quadro 1");
    s.objects[obj].loc = v3(5, 0, 0);
    CHECK(anim_key_object(&s, obj, 20, KEY_LOC, s.layer_active, 0) > 0, "chave no quadro 20");
    anim_evaluate_scene(&s, 1);
    // changes not keyed yet: on a keyed channel (loc) and on one without keys (rot)
    s.objects[obj].loc = v3(0.5f, 0, 0.25f);
    s.objects[obj].rot = v3(0, 0, 0.3f);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    g_mcp_undos = 0;
    h.access = MCP_ACCESS_READ;
    char text[2048];
    int w = 0, hh = 0;
    double cx = 0, cy = 0;
    uint8_t* img = mcp_t_view(&h, "{\"eye\":[0,-20,0],\"target\":[0,0,0],\"frame\":20,\"max_size\":128,\"samples\":1}", &w, &hh, text, sizeof text);
    double cover = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy) : 0;
    CHECK(cover > 0.005 && cx > 0.5, "no quadro 20 o cubo está à direita: cobre %.3f, x %.2f; %s", cover, cx, text);
    CHECK(strstr(text, "\"frame\":20"), "a resposta diz o quadro: %s", text);
    free(img);
    const Object* o = &s.objects[obj];
    mat4 xf = object_matrix(o);
    CHECK(o->loc.x == 0.5f && o->loc.y == 0 && o->loc.z == 0.25f && o->rot.z == 0.3f && s.frame_current == 1 && fabsf(xf.m[12] - 0.5f) < 1e-5f,
          "a cena voltou igual: loc %g %g %g, rot %g, quadro %d", o->loc.x, o->loc.y, o->loc.z, o->rot.z, s.frame_current);
    img = mcp_t_view(&h, "{\"eye\":[0,-20,0],\"target\":[0,0,0],\"max_size\":128,\"samples\":1}", &w, &hh, text, sizeof text);
    cover = img && w == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy) : 0;
    CHECK(cover > 0.005 && cx < 0.3 && !strstr(text, "\"frame\""), "sem frame: o cubo de agora, x %.2f", cx);
    free(img);
    // named views over several calls' frames: every one framed and drawn at the asked frame
    img = mcp_t_view(&h, "{\"views\":[\"front\",\"top\"],\"object\":\"Cubo\",\"frame\":20,\"max_size\":128,\"samples\":1}", &w, &hh, text, sizeof text);
    double cover2 = img && w == 128 && hh == 64 ? mcp_t_cover(img, w, 64, 1, 0, false, &cx, NULL) : 0;
    CHECK(cover2 > 0.1 && fabs(cx) < 0.1 && strstr(text, "\"target\":[5,"), "enquadrado no quadro 20: cobre %.2f, x %.2f; %s", cover2, cx, text);
    CHECK(o->loc.x == 0.5f && o->rot.z == 0.3f && s.frame_current == 1, "de novo igual: %g", o->loc.x);
    free(img);
    mcp_t_view_refused(&h, "render_view", "{\"frame\":1e30}", "\"frame\"");
    mcp_t_view_refused(&h, "render_view", "{\"frame\":\"vinte\"}", "\"frame\"");
    // a refusal after the scene was seen at the frame gives it back too
    mcp_t_view_refused(&h, "render_view", "{\"frame\":20,\"views\":[\"lado\"]}", "not a view");
    CHECK(o->loc.x == 0.5f && o->rot.z == 0.3f && !g_mcp_undos, "recusas: cena igual (%g), %d passos", o->loc.x, g_mcp_undos);
    scene_clear(&s);
}

// --- F6b: set_keys, get_keys ------------------------------------------------------------------------------------------
// The tool's answer as JSON (the caller frees d when true).
static bool mcp_t_keys(McpHost* h, const char* tool, const char* args, JsonDoc* d) {
    bool e = false;
    char* t = mcp_t_tool_big(h, tool, args, &e);
    bool ok = !e && mcp_t_json(t, d);
    CHECK(ok, "%s %.200s: %.400s", tool, args, t);
    free(t);
    return ok;
}

static double mcp_t_n(const JsonValue* v, size_t i) { return json_num(json_at(v, i), -12345.0); }

// Row `row` of "keys": curve index (its channel name), frame, value, interpolation.
static bool mcp_t_row(const JsonDoc* d, size_t row, const char* channel, double frame, double value, const char* interp) {
    const JsonValue* r = json_at(json_get(&d->root, "keys"), row);
    if (!r) return false;
    const JsonValue* c = json_at(json_get(&d->root, "curves"), (size_t)mcp_t_n(r, 0));
    return strcmp(json_get_str(c, "channel", "?"), channel) == 0 && fabs(mcp_t_n(r, 1) - frame) < 1e-3 &&
           fabs(mcp_t_n(r, 2) - value) < 1e-3 && strcmp(json_str(json_at(r, 3), "?"), interp) == 0;
}

// values[i].key[k]
static double mcp_t_value(const JsonDoc* d, size_t i, const char* key, size_t k) {
    return mcp_t_n(json_get(json_at(json_get(&d->root, "values"), i), key), k);
}

// How many keys and which revision every action has: equal before and after a refused call.
static uint64_t mcp_t_actions(const Scene* s) {
    uint64_t h = 1;
    for (int i = 0; i < s->action_cap; i++)
        if (s->actions[i].used)
            h = h * 1000003u + (uint64_t)action_key_count(&s->actions[i]) * 8191u + s->actions[i].revision + (uint64_t)i;
    for (int i = 0; i < s->object_count; i++) h = h * 31u + (uint64_t)(s->objects[i].layer_action[0] + 2);
    return h;
}

static void mcp_t_keys_refused(McpHost* h, const char* tool, const char* args, const char* words) {
    uint64_t before = mcp_t_actions(h->scene);
    int steps = g_mcp_undos;
    mcp_t_view_refused(h, tool, args, words);
    CHECK(mcp_t_actions(h->scene) == before && g_mcp_undos == steps, "%s %.120s recusada não muda nada", tool, args);
}

static bool mcp_t_keys_scene(Scene* s, McpHost* h, int* cube) {
    scene_init_empty(s);
    *h = mcp_t_host(s, MCP_ACCESS_EDIT);
    *cube = mcp_t_cube_object(h);
    s->frame_start = 1;
    s->frame_end = 250;
    s->frame_current = 1;
    g_mcp_undos = 0;
    CHECK(*cube >= 0, "o cubo");
    if (*cube < 0) scene_clear(s);
    return *cube >= 0;
}

static void test_mcp_keys_object(void) {
    printf("MCP: set_keys e get_keys de um objeto\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_keys_scene(&s, &h, &cube)) return;
    JsonDoc d;
    // out of order on purpose
    if (mcp_t_keys(&h, "set_keys",
                   "{\"object\":\"Cubo\",\"channel\":\"location\",\"interpolation\":\"LINEAR\","
                   "\"keys\":[[11,10,0,0],[1,0,0,0],[21,10,20,0]]}", &d)) {
        CHECK(json_get_int(&d.root, "written", -1) == 9 && json_get_int(&d.root, "replaced", -1) == 0 &&
                  json_get_int(&d.root, "removed", -1) == 0 && json_get_int(&d.root, "curves_made", -1) == 3 &&
                  json_get_bool(&d.root, "action_made", false) && mcp_t_n(json_get(&d.root, "range"), 0) == 1 &&
                  mcp_t_n(json_get(&d.root, "range"), 1) == 21,
              "9 chaves em 3 curvas novas, numa ação nova, de 1 a 21");
        json_free(&d);
    }
    CHECK(g_mcp_undos == 1, "um passo de desfazer: %d", g_mcp_undos);
    h.access = MCP_ACCESS_READ;
    if (mcp_t_keys(&h, "get_keys", "{\"object\":\"Cubo\",\"values_at\":[6,16,30]}", &d)) {
        CHECK(json_get_int(&d.root, "total", -1) == 9 && json_len(json_get(&d.root, "keys")) == 9 &&
                  json_len(json_get(&d.root, "curves")) == 3 && json_get(&d.root, "next") &&
                  json_get(&d.root, "next")->type == JSON_NULL,
              "9 chaves em 3 curvas");
        CHECK(mcp_t_row(&d, 0, "location.x", 1, 0, "LINEAR") && mcp_t_row(&d, 1, "location.x", 11, 10, "LINEAR") &&
                  mcp_t_row(&d, 5, "location.y", 21, 20, "LINEAR") && mcp_t_row(&d, 8, "location.z", 21, 0, "LINEAR"),
              "as chaves como foram escritas");
        CHECK(fabs(mcp_t_value(&d, 0, "location", 0) - 5) < 1e-4 && fabs(mcp_t_value(&d, 0, "location", 1)) < 1e-4,
              "quadro 6: x %g", mcp_t_value(&d, 0, "location", 0));
        CHECK(fabs(mcp_t_value(&d, 1, "location", 0) - 10) < 1e-4 && fabs(mcp_t_value(&d, 1, "location", 1) - 10) < 1e-4,
              "quadro 16: %g %g", mcp_t_value(&d, 1, "location", 0), mcp_t_value(&d, 1, "location", 1));
        CHECK(fabs(mcp_t_value(&d, 2, "location", 1) - 20) < 1e-4 && s.frame_current == 1, "depois da última: parado; o quadro não mudou");
        json_free(&d);
    }
    h.access = MCP_ACCESS_EDIT;
    mcp_t_has(&h, "quadro 6", "set_frame", "{\"frame\":6}", (const char* const[]){ "frame 6", NULL });
    CHECK(fabsf(s.objects[cube].loc.x - 5) < 1e-4f, "a cena no quadro 6: x %g", s.objects[cube].loc.x);
    // rotation in degrees, one axis; the scene is re-evaluated at the current frame by the call
    if (mcp_t_keys(&h, "set_keys",
                   "{\"object\":\"Cubo\",\"channel\":\"rotation.z\",\"interpolation\":\"LINEAR\",\"keys\":[[1,0],[11,90]]}", &d)) {
        CHECK(json_get_int(&d.root, "written", -1) == 2 && json_get_int(&d.root, "curves_made", -1) == 1 &&
                  !json_get_bool(&d.root, "action_made", true),
              "um eixo, na ação que já havia");
        json_free(&d);
    }
    CHECK(fabsf(s.objects[cube].rot.z - TL_DEG2RAD(45.0f)) < 1e-4f, "guardado em radianos, avaliado no quadro 6: %g", s.objects[cube].rot.z);
    if (mcp_t_keys(&h, "get_keys", "{\"object\":\"Cubo\",\"channel\":\"rotation\",\"values_at\":[6]}", &d)) {
        CHECK(json_get_int(&d.root, "total", -1) == 2 && mcp_t_row(&d, 1, "rotation.z", 11, 90, "LINEAR") &&
                  fabs(mcp_t_value(&d, 0, "rotation", 2) - 45) < 1e-3,
              "graus na leitura");
        json_free(&d);
    }
    // a key on a frame that has one replaces it; "replace" takes out the others inside the range given
    if (mcp_t_keys(&h, "set_keys",
                   "{\"object\":\"Cubo\",\"channel\":\"location\",\"replace\":true,\"keys\":["
                   "{\"frame\":1,\"value\":[1,1,1],\"interpolation\":\"CONSTANT\"},"
                   "{\"frame\":21,\"value\":[3,3,3],\"handles\":\"VECTOR\",\"type\":\"EXTREME\",\"easing\":\"EASE_IN\"}]}", &d)) {
        CHECK(json_get_int(&d.root, "written", -1) == 6 && json_get_int(&d.root, "replaced", -1) == 6 &&
                  json_get_int(&d.root, "removed", -1) == 3 && json_get_int(&d.root, "curves_made", -1) == 0,
              "trocadas as pontas e tirada a do meio");
        json_free(&d);
    }
    if (mcp_t_keys(&h, "get_keys", "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"handles\":true,\"values_at\":[11]}", &d)) {
        const JsonValue* r = json_at(json_get(&d.root, "keys"), 1);
        CHECK(json_get_int(&d.root, "total", -1) == 2 && mcp_t_row(&d, 0, "location.x", 1, 1, "CONSTANT") &&
                  mcp_t_row(&d, 1, "location.x", 21, 3, "BEZIER") && strcmp(json_str(json_at(r, 4), "?"), "EASE_IN") == 0 &&
                  strcmp(json_str(json_at(r, 5), "?"), "VECTOR") == 0 && strcmp(json_str(json_at(r, 6), "?"), "EXTREME") == 0 &&
                  fabs(mcp_t_value(&d, 0, "location", 0) - 1) < 1e-4,
              "interpolação por chave, easing, alças e tipo; constante no meio");
        json_free(&d);
    }
    // pages
    if (mcp_t_keys(&h, "get_keys", "{\"object\":\"Cubo\",\"start\":2,\"count\":3}", &d)) {
        CHECK(json_get_int(&d.root, "total", -1) == 8 && json_len(json_get(&d.root, "keys")) == 3 && json_get_int(&d.root, "next", -1) == 5,
              "página de 3 a partir da 2");
        json_free(&d);
    }
    scene_clear(&s);
}

static void test_mcp_keys_bone(void) {
    printf("MCP: set_keys de osso (quaternion contínuo, graus)\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_keys_scene(&s, &h, &cube)) return;
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    CHECK(arm >= 0, "o armature");
    if (arm < 0) {
        scene_clear(&s);
        return;
    }
    snprintf(s.objects[arm].name, sizeof s.objects[arm].name, "Rig");
    Armature* a = &s.armatures[s.objects[arm].armature];
    char args[600], bone[TL_BONE_NAME_LEN];
    snprintf(bone, sizeof bone, "%s", a->bones[0].name);
    JsonDoc d;
    // the second quaternion comes inverted (the same rotation, 90 degrees about Z)
    snprintf(args, sizeof args,
             "{\"object\":\"Rig\",\"bone\":\"%s\",\"channel\":\"rotation\",\"interpolation\":\"LINEAR\","
             "\"keys\":[[1,1,0,0,0],[11,-0.7071068,0,0,-0.7071068]]}", bone);
    if (mcp_t_keys(&h, "set_keys", args, &d)) {
        CHECK(json_get_int(&d.root, "written", -1) == 8 && json_get_int(&d.root, "curves_made", -1) == 4, "4 curvas");
        json_free(&d);
    }
    // ...and one more in a later call, inverted too: continuous with the key before it
    snprintf(args, sizeof args,
             "{\"object\":\"Rig\",\"bone\":\"%s\",\"channel\":\"rotation\",\"interpolation\":\"LINEAR\",\"keys\":[[21,0,0,0,-2]]}", bone);
    if (mcp_t_keys(&h, "set_keys", args, &d)) json_free(&d);
    snprintf(args, sizeof args, "{\"object\":\"Rig\",\"bone\":\"%s\",\"channel\":\"rotation\",\"values_at\":[6]}", bone);
    if (mcp_t_keys(&h, "get_keys", args, &d)) {
        CHECK(mcp_t_row(&d, 9, "rotation.w", 1, 1, "LINEAR") && mcp_t_row(&d, 10, "rotation.w", 11, 0.707107, "LINEAR") &&
                  mcp_t_row(&d, 11, "rotation.w", 21, 0, "LINEAR") && mcp_t_row(&d, 7, "rotation.z", 11, 0.707107, "LINEAR") &&
                  mcp_t_row(&d, 8, "rotation.z", 21, 1, "LINEAR"),
              "contínuo e normalizado");
        double w = mcp_t_value(&d, 0, "rotation", 0), z = mcp_t_value(&d, 0, "rotation", 3);
        CHECK(w > 0.7 && fabs(z / w - 0.414214) < 1e-3, "no meio, 45 graus: w %g z %g", w, z);
        json_free(&d);
    }
    // degrees in, quaternion curves written
    snprintf(args, sizeof args, "{\"object\":\"Rig\",\"bone\":\"%s\",\"channel\":\"rotation_euler\",\"keys\":[[31,90,0,0]]}", bone);
    if (mcp_t_keys(&h, "set_keys", args, &d)) json_free(&d);
    snprintf(args, sizeof args, "{\"object\":\"Rig\",\"bone\":\"%s\",\"values_at\":[31]}", bone);
    if (mcp_t_keys(&h, "get_keys", args, &d)) {
        double w = mcp_t_value(&d, 0, "rotation", 0), x = mcp_t_value(&d, 0, "rotation", 1);
        CHECK(fabs(fabs(w) - 0.707107) < 1e-4 && fabs(x - w) < 1e-4, "90 graus em X: w %g x %g", w, x);
        json_free(&d);
    }
    snprintf(args, sizeof args,
             "{\"object\":\"Rig\",\"bone\":\"%s\",\"channel\":\"location.y\",\"keys\":[[1,0],[11,2]],\"interpolation\":\"LINEAR\"}", bone);
    if (mcp_t_keys(&h, "set_keys", args, &d)) json_free(&d);
    mcp_t_has(&h, "quadro 6", "set_frame", "{\"frame\":6}", (const char* const[]){ "frame 6", NULL });
    CHECK(fabsf(a->bones[0].loc.y - 1) < 1e-4f, "o osso no quadro 6: loc y %g", a->bones[0].loc.y);

    mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Rig\",\"bone\":\"hand.L\",\"channel\":\"location\",\"keys\":[[1,0,0,0]]}", "get_bones");
    mcp_t_keys_refused(&h, "get_keys", "{\"object\":\"Rig\",\"bone\":\"hand.L\"}", "no bone");
    mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Cubo\",\"bone\":\"Bone\",\"channel\":\"location\",\"keys\":[[1,0,0,0]]}", "armature");
    snprintf(args, sizeof args, "{\"object\":\"Rig\",\"bone\":\"%s\",\"channel\":\"rotation\",\"keys\":[[1,0,0,0,0]]}", bone);
    mcp_t_keys_refused(&h, "set_keys", args, "zero quaternion");
    snprintf(args, sizeof args, "{\"object\":\"Rig\",\"bone\":\"%s\",\"channel\":\"rotation\",\"keys\":[[1,0,0,90]]}", bone);
    mcp_t_keys_refused(&h, "set_keys", args, "rotation_euler");
    snprintf(args, sizeof args, "{\"object\":\"Rig\",\"bone\":\"%s\",\"channel\":\"rotation_euler.x\",\"keys\":[[1,0]]}", bone);
    mcp_t_keys_refused(&h, "set_keys", args, "rotation_euler");
    scene_clear(&s);
}

static void test_mcp_keys_shape_prop(void) {
    printf("MCP: set_keys de shape key e de propriedade; camadas\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_keys_scene(&s, &h, &cube)) return;
    Mesh* m = &s.meshes[s.objects[cube].mesh];
    CHECK(shapekey_add(m, "", false) == 0 && shapekey_add(m, "Sorriso", false) == 1, "Basis e Sorriso");
    JsonDoc d;
    if (mcp_t_keys(&h, "set_keys",
                   "{\"object\":\"Cubo\",\"channel\":\"shape_key:Sorriso\",\"interpolation\":\"LINEAR\",\"keys\":[[1,0],[11,1]]}", &d))
        json_free(&d);
    if (mcp_t_keys(&h, "get_keys", "{\"object\":\"Cubo\",\"channel\":\"shape_key:Sorriso\",\"values_at\":[6]}", &d)) {
        const JsonValue* sk = json_get(json_at(json_get(&d.root, "values"), 0), "shape_keys");
        CHECK(mcp_t_row(&d, 1, "shape_key:Sorriso", 11, 1, "LINEAR") && fabs(json_get_num(sk, "Sorriso", -1) - 0.5) < 1e-4,
              "no quadro 6 vale 0,5: %g", json_get_num(sk, "Sorriso", -1));
        json_free(&d);
    }
    mcp_t_has(&h, "quadro 6", "set_frame", "{\"frame\":6}", (const char* const[]){ "frame 6", NULL });
    CHECK(m->sk && fabsf(m->sk->keys[1].value - 0.5f) < 1e-4f, "a shape key da cena no quadro 6: %g", m->sk ? m->sk->keys[1].value : -1.0f);
    // a value outside the slider's range is written, with a warning
    mcp_t_has(&h, "fora do slider", "set_keys", "{\"object\":\"Cubo\",\"channel\":\"shape_key:Sorriso\",\"keys\":[[40,3]]}",
              (const char* const[]){ "warnings", "slider", NULL });
    if (mcp_t_keys(&h, "set_keys", "{\"object\":\"Cubo\",\"channel\":\"prop:speed\",\"interpolation\":\"LINEAR\",\"keys\":[[1,2],[11,4]]}", &d))
        json_free(&d);
    if (mcp_t_keys(&h, "get_keys", "{\"object\":\"Cubo\",\"channel\":\"prop:speed\",\"values_at\":[6]}", &d)) {
        CHECK(mcp_t_row(&d, 1, "prop:speed", 11, 4, "LINEAR") &&
                  fabs(json_get_num(json_at(json_get(&d.root, "values"), 0), "value", -1) - 3) < 1e-4,
              "a propriedade no quadro 6");
        json_free(&d);
    }
    mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Cubo\",\"channel\":\"shape_key:Basis\",\"keys\":[[1,1]]}", "Basis");
    mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Cubo\",\"channel\":\"shape_key:Choro\",\"keys\":[[1,1]]}", "shape_keys");
    mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Cubo\",\"channel\":\"prop:key_blocks[\\\"Basis\\\"].value\",\"keys\":[[1,1]]}",
                       "shape_key:");

    // layers: the key written is the curve's own value (not solved against the layers below); values_at is the stack
    CHECK(anim_layer_add(&s, "Soma", LAYER_ADDITIVE) == 1, "camada aditiva");
    s.layer_active = 0;
    if (mcp_t_keys(&h, "set_keys", "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"keys\":[[1,2]]}", &d)) json_free(&d);
    if (mcp_t_keys(&h, "set_keys", "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"layer\":\"Soma\",\"keys\":[[1,3]]}", &d)) json_free(&d);
    if (mcp_t_keys(&h, "get_keys", "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"layer\":1,\"values_at\":[1]}", &d)) {
        CHECK(json_get_int(&d.root, "total", -1) == 1 && mcp_t_row(&d, 0, "location.x", 1, 3, "BEZIER") &&
                  fabs(mcp_t_value(&d, 0, "location", 0) - 5) < 1e-4,
              "na camada 3, avaliado 5: %g", mcp_t_value(&d, 0, "location", 0));
        json_free(&d);
    }
    mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"layer\":\"Nada\",\"keys\":[[1,1]]}", "Soma");
    mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"layer\":7,\"keys\":[[1,1]]}", "layer");
    s.layers[1].lock = true;
    mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"layer\":1,\"keys\":[[5,1]]}", "locked");
    s.layers[1].lock = false;
    Action* base = anim_object_action(&s, cube, 0, false);
    FCurve* x = base ? action_find_curve(base, "", CH_LOC_X, "") : NULL;
    CHECK(x != NULL, "a curva x");
    if (x) {
        x->lock = true;
        mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Cubo\",\"channel\":\"location\",\"layer\":0,\"keys\":[[5,1,1,1]]}", "locked");
        x->lock = false;
    }
    scene_clear(&s);
}

static void test_mcp_keys_refusals(void) {
    printf("MCP: set_keys e get_keys recusam sem mudar nada\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_keys_scene(&s, &h, &cube)) return;
#define BAD(extra, words) mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Cubo\"," extra "}", words)
    BAD("\"channel\":\"location\",\"keys\":[[12,0,0,0],[1,0,0,0],[12.004,1,1,1]]", "both at frame 12");
    BAD("\"channel\":\"location\",\"keys\":[[1,0,0,0],[2,0,0]]", "keys[1] has 2 values");
    BAD("\"channel\":\"location\",\"keys\":[[1,0,null,0]]", "keys[0]");
    BAD("\"channel\":\"location\",\"keys\":[[1,0,\"NaN\",0]]", "keys[0]");
    BAD("\"channel\":\"location\",\"keys\":[[1,0,1e30,0]]", "keys[0]");
    BAD("\"channel\":\"location\",\"keys\":[[1e30,0,0,0]]", "keys[0] frame");
    BAD("\"channel\":\"location\",\"keys\":[]", "keys");
    BAD("\"channel\":\"location\"", "keys");
    BAD("\"keys\":[[1,0,0,0]]", "channel");
    BAD("\"channel\":\"rot\",\"keys\":[[1,0,0,0]]", "location");
    BAD("\"channel\":\"rotation.w\",\"keys\":[[1,0]]", "Euler");
    BAD("\"channel\":\"location\",\"interpolation\":\"SMOOTH\",\"keys\":[[1,0,0,0]]", "LINEAR");
    BAD("\"channel\":\"location\",\"handles\":\"MOLE\",\"keys\":[[1,0,0,0]]", "AUTO_CLAMPED");
    BAD("\"channel\":\"location\",\"keys\":[{\"frame\":1,\"value\":[0,0,0],\"easing\":\"X\"}]", "EASE_IN");
    BAD("\"channel\":\"location\",\"keys\":[{\"frame\":1,\"value\":[0,0,0],\"interp\":\"LINEAR\"}]", "interp");
    BAD("\"channel\":\"location\",\"keys\":[{\"value\":[0,0,0]}]", "frame");
#undef BAD
    mcp_t_keys_refused(&h, "set_keys", "{\"object\":\"Bolo\",\"channel\":\"location\",\"keys\":[[1,0,0,0]]}", "list_objects");
    mcp_t_keys_refused(&h, "get_keys", "{\"object\":\"Cubo\",\"count\":50001}", "count");
    mcp_t_keys_refused(&h, "get_keys", "{\"object\":\"Cubo\",\"start\":-1}", "start");
    mcp_t_keys_refused(&h, "get_keys", "{\"object\":\"Cubo\",\"values_at\":[1,\"a\"]}", "values_at");
    CHECK(s.objects[cube].layer_action[0] < 0, "nenhuma ação foi criada");
    scene_clear(&s);
}

static void test_mcp_keys_view_and_drivers(void) {
    printf("MCP: set_keys visto por render_view num quadro; aviso de driver com frame\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_keys_scene(&s, &h, &cube)) return;
    bool e = false, e2 = false;
    free(mcp_t_tool(&h, "create_material",
                    "{\"name\":\"Vermelho\",\"base_color\":[0,0,0],\"emission_color\":[1,0,0],\"emission_strength\":1,\"assign_to\":[\"Cubo\"]}", &e));
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_strength\":0}}", &e2));
    CHECK(!e && !e2, "o cubo vermelho no escuro");
    mcp_t_has(&h, "chaves", "set_keys",
              "{\"object\":\"Cubo\",\"channel\":\"location\",\"interpolation\":\"LINEAR\",\"keys\":[[1,0,0,0],[21,5,0,0]]}",
              (const char* const[]){ "\"written\":6", NULL });
    char text[2048];
    int w = 0, hh = 0;
    double cx = 0, cy = 0;
    uint8_t* img = mcp_t_view(&h, "{\"eye\":[0,-20,0],\"target\":[0,0,0],\"frame\":11,\"max_size\":128,\"samples\":1}", &w, &hh, text, sizeof text);
    double cover = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy) : 0;
    CHECK(cover > 0.005 && cx > 0.25 && cx < 0.45, "no quadro 11 o cubo está em x = 2,5: cobre %.3f, x %.2f; %s", cover, cx, text);
    CHECK(!strstr(text, "drivers that use") && s.frame_current == 1 && s.objects[cube].loc.x == 0, "sem aviso de driver; a cena não mudou: %s",
          text);
    free(img);
    int drv = rig_driver_add(&s, cube, "", CH_LOC_Z, "");
    CHECK(drv >= 0, "o driver");
    if (drv >= 0) {
        Driver* dr = &s.rig.drivers[drv];
        dr->var_count = 0;
        dr->type = DRIVER_EXPR;
        static const struct { const char* expr; bool warns; } cases[] = {
            { "frames_x * 0", false }, { "self[\"frame\"]", false }, { "sin(frame / 10)", true } };
        for (int i = 0; i < 3; i++) {
            snprintf(s.rig.drivers[drv].expr, sizeof dr->expr, "%s", cases[i].expr);
            s.rig.revision++;
            img = mcp_t_view(&h, "{\"eye\":[0,-20,0],\"target\":[0,0,0],\"frame\":11,\"max_size\":64,\"samples\":1}", &w, &hh, text,
                             sizeof text);
            CHECK((strstr(text, "drivers that use `frame`") != NULL) == cases[i].warns, "driver \"%s\": %s", cases[i].expr, text);
            free(img);
        }
        img = mcp_t_view(&h, "{\"eye\":[0,-20,0],\"target\":[0,0,0],\"max_size\":64,\"samples\":1}", &w, &hh, text, sizeof text);
        CHECK(!strstr(text, "drivers that use"), "sem \"frame\" não há aviso: %s", text);
        free(img);
    }
    scene_clear(&s);
}

static void test_mcp_keys_cost(void) {
    printf("MCP: set_keys em lote (custo)\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_keys_scene(&s, &h, &cube)) return;
    const int n = 33334; // 100002 keys over the 3 location curves
    size_t cap = (size_t)n * 48 + 200, len = 0;
    char* args = malloc(cap);
    CHECK(args != NULL, "memória");
    if (args) {
        len += (size_t)snprintf(args, cap, "{\"object\":\"Cubo\",\"channel\":\"location\",\"keys\":[");
        for (int i = 0; i < n; i++) len += (size_t)snprintf(args + len, cap - len, "%s[%d,%d,0,1]", i ? "," : "", i, i % 7);
        snprintf(args + len, cap - len, "]}");
        for (int pass = 0; pass < 2; pass++) { // new keys, then the same ones replaced
            JsonDoc d;
            double t0 = tl_time_seconds();
            bool ok = mcp_t_keys(&h, "set_keys", args, &d);
            double dt = tl_time_seconds() - t0;
            if (ok) {
                CHECK(json_get_int(&d.root, "written", -1) == 3 * n && json_get_int(&d.root, "replaced", -1) == (pass ? 3 * n : 0),
                      "escritas %d chaves", (int)json_get_int(&d.root, "written", -1));
                json_free(&d);
            }
            printf("  medida: set_keys %d chaves (%s) em %.3f s\n", 3 * n, pass ? "trocadas" : "novas", dt);
            CHECK(ok && dt < 1.0, "100 mil chaves em menos de 1 s: %.3f", dt);
        }
        JsonDoc d;
        double t0 = tl_time_seconds();
        if (mcp_t_keys(&h, "get_keys", "{\"object\":\"Cubo\",\"count\":50000,\"start\":50002}", &d)) {
            CHECK(json_get_int(&d.root, "total", -1) == 3 * n && json_len(json_get(&d.root, "keys")) == 50000 &&
                      json_get(&d.root, "next")->type == JSON_NULL,
                  "a última página");
            json_free(&d);
        }
        printf("  medida: get_keys 50000 chaves em %.3f s\n", tl_time_seconds() - t0);
    }
    free(args);
    scene_clear(&s);
}

// --- shape_keys (F6c) ---------------------------------------------------------------------------------------------------

// Every vertex evaluated is base[v] + d (exact: whole and half numbers).
static bool mcp_t_shape_is(const Mesh* m, const vec3* base, vec3 d) {
    vec3 out[8];
    if (m->vert_count != 8) return false;
    shapekeys_evaluate(m, out);
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (out[v].x != base[v].x + d.x || out[v].y != base[v].y + d.y || out[v].z != base[v].z + d.z) return false;
    return true;
}

// A refused call: the words, no undo step, the keys as they were.
static void mcp_t_shape_refused(McpHost* h, const Mesh* m, const char* args, const char* words) {
    uint32_t rev = m->sk ? m->sk->revision : 0;
    int steps = g_mcp_undos, count = m->sk ? m->sk->count : 0;
    float value = count > 1 ? m->sk->keys[1].value : 0.0f;
    char name[TL_SHAPEKEY_NAME_LEN] = "";
    if (count > 1) memcpy(name, m->sk->keys[1].name, sizeof name);
    mcp_t_view_refused(h, "shape_keys", args, words);
    CHECK(g_mcp_undos == steps && (m->sk ? m->sk->count : 0) == count && (m->sk ? m->sk->revision : 0) == rev &&
              (count < 2 || (m->sk->keys[1].value == value && strcmp(m->sk->keys[1].name, name) == 0)),
          "shape_keys %.150s recusada não muda nada", args);
}

static void test_mcp_shape_keys(void) {
    printf("MCP: shape_keys e get_mesh das shape keys\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_keys_scene(&s, &h, &cube)) return;
    Mesh* m = &s.meshes[s.objects[cube].mesh];
    CHECK(m->vert_count == 8 && !m->sk, "o cubo sem chaves");
    vec3 base[8];
    memcpy(base, m->co, sizeof base);
    char co[600], args[1600];
    size_t len = 0;
    for (int v = 0; v < 8; v++)
        len += (size_t)snprintf(co + len, sizeof co - len, "%s%g,%g,%g", v ? "," : "", base[v].x + 5.0f, base[v].y, base[v].z);

    McpTState none = mcp_t_state(&s);
    // a new key by "co": the Basis is made by itself, one step; a new key starts at 1
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"add\":[{\"name\":\"Ir\",\"co\":[%s]}]}", co);
    mcp_t_has(&h, "chave nova", "shape_keys", args,
              (const char* const[]){ "\"keys\":[{\"name\":\"Basis\",\"index\":0,\"value\":1},{\"name\":\"Ir\",\"index\":1,\"value\":1}]", NULL });
    CHECK(g_mcp_undos == 1 && m->sk && m->sk->count == 2, "1 passo (%d)", g_mcp_undos);
    if (!m->sk || m->sk->count != 2) {
        mcp_t_state_free(&none);
        scene_clear(&s);
        return;
    }
    CHECK(mcp_t_shape_is(m, base, v3(5, 0, 0)) && memcmp(base, m->co, sizeof base) == 0, "valor 1: x + 5; a base fica");
    McpTState at_one = mcp_t_state(&s);
    mcp_t_has(&h, "valor 0", "shape_keys", "{\"object\":\"Cubo\",\"set\":{\"Ir\":0}}", (const char* const[]){ "\"value\":0}]", NULL });
    CHECK(mcp_t_shape_is(m, base, v3(0, 0, 0)), "valor 0: a base");
    McpTState at_zero = mcp_t_state(&s);
    mcp_t_has(&h, "valor 0,5", "shape_keys", "{\"object\":\"Cubo\",\"set\":{\"Ir\":0.5}}", (const char* const[]){ "\"value\":0.5}]", NULL });
    CHECK(mcp_t_shape_is(m, base, v3(2.5f, 0, 0)) && g_mcp_undos == 3, "valor 0,5: metade; 3 passos (%d)", g_mcp_undos);
    mcp_t_has(&h, "o mesmo valor", "shape_keys", "{\"object\":\"Cubo\",\"set\":{\"Ir\":0.5}}", (const char* const[]){ "keys", NULL });
    CHECK(g_mcp_undos == 3, "nada mudou, nenhum passo: %d", g_mcp_undos);

    // undo, as the program's (the MeshSnap of each mesh): the value, then the key itself
    mcp_t_state_restore(&s, &at_zero);
    CHECK(m->sk && m->sk->keys[1].value == 0.0f && mcp_t_shape_is(m, base, v3(0, 0, 0)), "desfeito: volta o valor 0");
    mcp_t_state_restore(&s, &at_one);
    CHECK(m->sk && m->sk->keys[1].value == 1.0f && mcp_t_shape_is(m, base, v3(5, 0, 0)), "desfeito: volta o valor 1");
    mcp_t_state_restore(&s, &none);
    CHECK(!m->sk, "desfeito: sem chaves");
    mcp_t_state_restore(&s, &at_one);
    mcp_t_state_free(&none);
    mcp_t_state_free(&at_one);
    mcp_t_state_free(&at_zero);
    if (!m->sk || m->sk->count != 2) {
        scene_clear(&s);
        return;
    }

    // get_mesh
    mcp_t_has(&h, "lista", "get_mesh", "{\"object\":\"Cubo\",\"what\":\"shape_keys\"}",
              (const char* const[]){ "\"total\":2", "\"relative\":true", "\"name\":\"Basis\"",
                                     "\"name\":\"Ir\",\"index\":1,\"value\":1,\"min\":0,\"max\":1,\"relative_to\":\"Basis\"", "\"moved\":8", NULL });
    mcp_t_has(&h, "página", "get_mesh", "{\"object\":\"Cubo\",\"what\":\"shape_keys\",\"count\":1}", (const char* const[]){ "\"next\":1", NULL });
    char want[64];
    snprintf(want, sizeof want, "\"co\":[%g,%g,%g,", base[0].x + 5.0f, base[0].y, base[0].z);
    mcp_t_has(&h, "vértices da chave", "get_mesh", "{\"object\":\"Cubo\",\"what\":\"verts\",\"shape_key\":\"Ir\"}",
              (const char* const[]){ want, "\"shape_key\":\"Ir\"", NULL });
    snprintf(want, sizeof want, "\"co\":[%g,%g,%g,", base[0].x, base[0].y, base[0].z);
    mcp_t_has(&h, "vértices da base", "get_mesh", "{\"object\":\"Cubo\",\"what\":\"verts\",\"shape_key\":\"Basis\"}",
              (const char* const[]){ want, NULL });
    mcp_t_view_refused(&h, "get_mesh", "{\"object\":\"Cubo\",\"what\":\"verts\",\"shape_key\":\"Nada\"}", "Ir");
    mcp_t_view_refused(&h, "get_mesh", "{\"object\":\"Cubo\",\"what\":\"faces\",\"shape_key\":\"Ir\"}", "verts");
    mcp_t_view_refused(&h, "get_mesh", "{\"object\":\"Cubo\",\"what\":\"verts\",\"fields\":[\"normal\"],\"shape_key\":\"Ir\"}", "normal");

    // keys on the value; render_view at a frame sees the shape
    bool e = false, e2 = false;
    free(mcp_t_tool(&h, "create_material",
                    "{\"name\":\"Vermelho\",\"base_color\":[0,0,0],\"emission_color\":[1,0,0],\"emission_strength\":1,\"assign_to\":[\"Cubo\"]}", &e));
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_strength\":0}}", &e2));
    CHECK(!e && !e2, "o cubo vermelho no escuro");
    mcp_t_has(&h, "chaves no valor", "set_keys",
              "{\"object\":\"Cubo\",\"channel\":\"shape_key:Ir\",\"interpolation\":\"LINEAR\",\"keys\":[[1,0],[21,1]]}",
              (const char* const[]){ "\"written\":2", NULL });
    char text[2048];
    int w = 0, hh = 0;
    double cx = 0, cy = 0;
    uint8_t* img = mcp_t_view(&h, "{\"eye\":[0,-20,0],\"target\":[0,0,0],\"frame\":11,\"max_size\":128,\"samples\":1}", &w, &hh, text, sizeof text);
    double cover = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy) : 0;
    CHECK(cover > 0.005 && cx > 0.25 && cx < 0.45, "no quadro 11 a forma está em x = 2,5: cobre %.3f, x %.2f; %s", cover, cx, text);
    CHECK(s.frame_current == 1 && m->sk && m->sk->keys[1].value == 0.0f, "a cena continua no quadro 1");
    free(img);
    // a keyed value does not stay: said
    mcp_t_has(&h, "valor animado", "shape_keys", "{\"object\":\"Cubo\",\"set\":{\"Ir\":0.5}}",
              (const char* const[]){ "warnings", "set_keys", NULL });
    CHECK(m->sk->keys[1].value == 0.0f, "a animação manda no quadro 1: %g", m->sk->keys[1].value);

    // rename: the curve follows
    mcp_t_has(&h, "renomear", "shape_keys", "{\"object\":\"Cubo\",\"rename\":{\"Ir\":\"Voar\"}}", (const char* const[]){ "\"name\":\"Voar\"", NULL });
    JsonDoc d;
    if (mcp_t_keys(&h, "get_keys", "{\"object\":\"Cubo\",\"channel\":\"shape_key:Voar\",\"values_at\":[11]}", &d)) {
        const JsonValue* sk = json_get(json_at(json_get(&d.root, "values"), 0), "shape_keys");
        CHECK(mcp_t_row(&d, 1, "shape_key:Voar", 21, 1, "LINEAR") && fabs(json_get_num(sk, "Voar", -1) - 0.5) < 1e-4,
              "a curva segue o nome: %g", json_get_num(sk, "Voar", -1));
        json_free(&d);
    }

    // offsets over another key, range, from_mix, and add + set in one call
    s.frame_current = 21;
    mcp_scene_refresh(&s);
    CHECK(mcp_t_shape_is(m, base, v3(5, 0, 0)), "quadro 21: valor 1");
    int steps = g_mcp_undos;
    mcp_t_has(&h, "offsets, mistura e valor", "shape_keys",
              "{\"object\":\"Cubo\",\"add\":[{\"name\":\"Mistura\",\"from_mix\":true},"
              "{\"name\":\"Sobe\",\"relative_to\":\"Voar\",\"offsets\":{\"verts\":[0],\"d\":[0,0,2]},\"min\":-1,\"max\":2}],"
              "\"set\":{\"Mistura\":0,\"Sobe\":2}}",
              (const char* const[]){ "\"name\":\"Sobe\",\"index\":3,\"value\":2", NULL });
    CHECK(g_mcp_undos == steps + 1 && m->sk->count == 4, "1 passo");
    if (m->sk->count == 4) {
        vec3 p[8];
        shapekey_positions(m, 2, p);
        CHECK(p[0].x == base[0].x + 5 && p[7].x == base[7].x + 5, "a mistura é a forma de agora");
        shapekey_positions(m, 3, p);
        CHECK(p[0].x == base[0].x + 5 && p[0].z == base[0].z + 2 && p[1].z == base[1].z && p[1].x == base[1].x + 5, "offsets sobre Voar");
        shapekeys_evaluate(m, p);
        CHECK(p[0].z == base[0].z + 4 && p[1].z == base[1].z && p[1].x == base[1].x + 5 && m->sk->keys[3].relative == 1,
              "valor 2 de Sobe: z + 4 no vértice 0");
    }
    mcp_t_has(&h, "fora do slider", "shape_keys", "{\"object\":\"Cubo\",\"set\":{\"Sobe\":9}}",
              (const char* const[]){ "\"value\":2", "warnings", "slider", NULL });

    // remove: the others stay; an animated key's curves are said
    mcp_t_has(&h, "remover", "shape_keys", "{\"object\":\"Cubo\",\"remove\":[\"Voar\",\"Mistura\"]}",
              (const char* const[]){ "\"keys\":[{\"name\":\"Basis\"", "\"name\":\"Sobe\",\"index\":1", "warnings", "Voar", NULL });
    CHECK(m->sk && m->sk->count == 2 && m->sk->keys[1].relative == 0, "ficam Basis e Sobe");

    // refused: nothing changes
    uint32_t topo = m->topo_stamp;
#define BAD(extra, words) mcp_t_shape_refused(&h, m, "{\"object\":\"Cubo\"," extra "}", words)
    BAD("\"add\":[{\"name\":\"Sobe\"}]", "already");
    BAD("\"add\":[{\"name\":\"A\"},{\"name\":\"A\"}]", "already");
    BAD("\"add\":[{\"name\":\"A\",\"co\":[0,0,0]}]", "8 vertices");
    BAD("\"add\":[{\"name\":\"A\",\"co\":[0,0,0],\"from_mix\":true}]", "one of");
    BAD("\"add\":[{\"name\":\"A\",\"offsets\":{\"verts\":[8],\"d\":[0,0,1]}}]", "0..7");
    BAD("\"add\":[{\"name\":\"A\",\"offsets\":{\"verts\":[0,1],\"d\":[0,0,1]}}]", "one triple per vertex");
    BAD("\"add\":[{\"name\":\"A\",\"offsets\":{\"verts\":[0],\"d\":[0,0,1e30]}}]", "offsets.d");
    BAD("\"add\":[{\"name\":\"A\",\"relative_to\":\"Nada\"}]", "Sobe");
    BAD("\"add\":[{\"name\":\"A\",\"vgroup\":\"Nada\"}]", "vertex group");
    BAD("\"add\":[{\"name\":\"A\",\"min\":1,\"max\":0}]", "min");
    BAD("\"add\":[{\"name\":\"A\",\"max\":20}]", "max");
    BAD("\"add\":[{\"name\":\"A\",\"valor\":1}]", "valor");
    BAD("\"add\":[{\"co\":[]}]", "name");
    BAD("\"add\":[{\"name\":\"\"}]", "name");
    BAD("\"add\":{\"name\":\"A\"}", "add");
    BAD("\"set\":{\"Nada\":1}", "Sobe");
    BAD("\"set\":{\"Basis\":1}", "Basis");
    BAD("\"set\":{\"Sobe\":\"um\"}", "number");
    BAD("\"set\":{\"Sobe\":1},\"remove\":[\"Sobe\"]", "no shape key");
    BAD("\"rename\":{\"Nada\":\"X\"}", "Sobe");
    BAD("\"rename\":{\"Sobe\":\"Basis\"}", "already");
    BAD("\"rename\":{\"Sobe\":\"\"}", "name");
    BAD("\"remove\":[\"Nada\"]", "Sobe");
    BAD("\"remove\":[\"Basis\"]", "every other");
    BAD("\"add\":[{\"name\":\"Ok\"}],\"set\":{\"Nada\":1}", "Nada");
    BAD("\"adicionar\":[]", "add, set");
    BAD("\"topo\":1,\"set\":{\"Sobe\":1}", "topo");
#undef BAD
    CHECK(topo == m->topo_stamp, "a topologia não muda");
    mcp_t_has(&h, "tudo fora", "shape_keys", "{\"object\":\"Cubo\",\"remove\":[\"Basis\",\"Sobe\"]}", (const char* const[]){ "\"keys\":[]", NULL });
    CHECK(!m->sk && memcmp(base, m->co, sizeof base) == 0, "sem chaves, a malha é a base");
    scene_clear(&s);
}

// --- edit_keys (F6d) ----------------------------------------------------------------------------------------------------

// location.x/y/z of the cube at 1, 10, 15 and 20, LINEAR: x is 0, 9, 14, 19. Some keys selected as the person left them.
static bool mcp_t_edit_scene(Scene* s, McpHost* h, int* cube) {
    if (!mcp_t_keys_scene(s, h, cube)) return false;
    mcp_t_has(h, "chaves", "set_keys",
              "{\"object\":\"Cubo\",\"channel\":\"location\",\"interpolation\":\"LINEAR\","
              "\"keys\":[[1,0,0,0],[10,9,1,0],[15,14,2,0],[20,19,3,0]]}",
              (const char* const[]){ "\"written\":12", NULL });
    Action* a = anim_object_action(s, *cube, 0, false);
    CHECK(a && a->curve_count == 3, "as três curvas");
    if (!a || a->curve_count != 3) {
        scene_clear(s);
        return false;
    }
    a->curves[0].keys[1].select = KEY_SEL | KEY_SEL_RIGHT;
    a->curves[1].keys[2].select = KEY_SEL_LEFT;
    g_mcp_undos = 0;
    return true;
}

static float mcp_t_loc(const Scene* s, int obj, int channel, float frame) {
    float v[10] = { 0 };
    anim_target_values(s, obj, -1, frame, v);
    return v[channel];
}

// Refused: the words, no step, every key byte for byte as it was.
static void mcp_t_edit_refused(McpHost* h, int obj, const char* args, const char* words) {
    Action before;
    memset(&before, 0, sizeof before);
    const Action* a = anim_object_action(h->scene, obj, 0, false);
    CHECK(a && action_copy(&before, a), "cópia");
    mcp_t_keys_refused(h, "edit_keys", args, words);
    a = anim_object_action(h->scene, obj, 0, false);
    bool same = a && a->curve_count == before.curve_count;
    for (int i = 0; same && i < a->curve_count; i++)
        same = a->curves[i].count == before.curves[i].count && a->curves[i].pre == before.curves[i].pre &&
               a->curves[i].post == before.curves[i].post &&
               memcmp(a->curves[i].keys, before.curves[i].keys, sizeof(BezKey) * (size_t)a->curves[i].count) == 0;
    CHECK(same, "edit_keys %.150s: as chaves intactas byte a byte", args);
    action_free(&before);
}

// The call worked, says it matched `curves` curves and `keys` keys, and made one undo step.
static void mcp_t_edit(McpHost* h, const char* args, int curves, int keys) {
    int steps = g_mcp_undos;
    JsonDoc d;
    if (!mcp_t_keys(h, "edit_keys", args, &d)) return;
    CHECK(json_get_int(&d.root, "curves", -1) == curves && json_get_int(&d.root, "keys", -1) == keys && g_mcp_undos == steps + 1,
          "edit_keys %.150s: %d curvas, %d chaves, %d passo(s)", args, (int)json_get_int(&d.root, "curves", -1),
          (int)json_get_int(&d.root, "keys", -1), g_mcp_undos - steps);
    json_free(&d);
}

static void test_mcp_edit_keys_shape(void) {
    printf("MCP: edit_keys (interpolação, easing, alças, tipo, extrapolação: só o pedido)\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_edit_scene(&s, &h, &cube)) return;
    Action* a = anim_object_action(&s, cube, 0, false);
    FCurve* x = &a->curves[0];
    BezKey was[3][4];
    for (int c = 0; c < 3; c++) memcpy(was[c], a->curves[c].keys, sizeof was[c]);
    uint32_t rev = a->revision;
    CHECK(mcp_t_loc(&s, cube, 0, 12.5f) == 11.5f, "antes: reta de 10 a 15: %g", mcp_t_loc(&s, cube, 0, 12.5f));
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"range\":[10,15],\"interpolation\":\"CONSTANT\"}", 1, 2);
    CHECK(mcp_t_loc(&s, cube, 0, 12.5f) == 9.0f && mcp_t_loc(&s, cube, 0, 17.5f) == 14.0f && mcp_t_loc(&s, cube, 0, 5.5f) == 4.5f,
          "constante depois de 10 e de 15; antes, reta: %g %g %g", mcp_t_loc(&s, cube, 0, 12.5f), mcp_t_loc(&s, cube, 0, 17.5f),
          mcp_t_loc(&s, cube, 0, 5.5f));
    CHECK(a->revision > rev, "a revisão sobe");
    bool only = memcmp(was[1], a->curves[1].keys, sizeof was[1]) == 0 && memcmp(was[2], a->curves[2].keys, sizeof was[2]) == 0;
    for (int i = 0; i < 4; i++) {
        BezKey want = was[0][i];
        if (i == 1 || i == 2) want.interp = INTERP_CONSTANT;
        only = only && x->keys[i].interp == want.interp && x->keys[i].value == want.value && x->keys[i].frame == want.frame &&
               x->keys[i].easing == want.easing && x->keys[i].type == want.type && x->keys[i].hl == want.hl &&
               x->keys[i].hr == want.hr && x->keys[i].select == want.select;
    }
    CHECK(only, "só a interpolação das duas chaves pedidas mudou (seleção intacta)");

    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location\",\"frames\":[20,1],\"easing\":\"EASE_IN\",\"type\":\"extreme\"}", 3, 6);
    only = true;
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 4; i++) {
            const BezKey* k = &a->curves[c].keys[i];
            bool end = i == 0 || i == 3;
            only = only && k->easing == (end ? EASE_IN : was[c][i].easing) && k->type == (end ? KEYTYPE_EXTREME : was[c][i].type) &&
                   k->value == was[c][i].value && k->frame == was[c][i].frame && k->select == was[c][i].select && k->hl == was[c][i].hl;
        }
    CHECK(only, "easing e tipo nas chaves 1 e 20");
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location.y\",\"frames\":[10],\"handles\":\"VECTOR\"}", 1, 1);
    CHECK(a->curves[1].keys[1].hl == HANDLE_VECTOR && a->curves[1].keys[1].hr == HANDLE_VECTOR &&
              a->curves[1].keys[0].hl == HANDLE_AUTO_CLAMPED && x->keys[1].hl == HANDLE_AUTO_CLAMPED &&
              a->curves[1].keys[1].interp == INTERP_LINEAR && fabsf(a->curves[1].keys[1].lx - 7.0f) < 1e-4f,
          "alças vetor só na chave pedida, calculadas: lx %g", a->curves[1].keys[1].lx);

    // extrapolation is the curve's: no key changes
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location.y\",\"extrapolation\":{\"post\":\"linear\"}}", 1, 4);
    CHECK(a->curves[1].post == EXTRAP_LINEAR && a->curves[1].pre == EXTRAP_CONSTANT && x->post == EXTRAP_CONSTANT &&
              mcp_t_loc(&s, cube, 1, 30) > 3.5f && mcp_t_loc(&s, cube, 1, -9) == 0.0f,
          "depois da última segue: %g", mcp_t_loc(&s, cube, 1, 30));
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location.y\",\"extrapolation\":\"CONSTANT\"}", 1, 4);
    CHECK(a->curves[1].post == EXTRAP_CONSTANT && mcp_t_loc(&s, cube, 1, 30) == 3.0f, "os dois lados");
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"cyclic\":true}", 3, 12);
    CHECK(x->pre == EXTRAP_CYCLE && x->post == EXTRAP_CYCLE && a->curves[2].post == EXTRAP_CYCLE &&
              mcp_t_loc(&s, cube, 0, 24.5f) == mcp_t_loc(&s, cube, 0, 5.5f) && mcp_t_loc(&s, cube, 0, 24.5f) == 4.5f,
          "cíclica: 24,5 vale o de 5,5: %g", mcp_t_loc(&s, cube, 0, 24.5f));
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"cyclic\":false}", 3, 12);
    CHECK(x->post == EXTRAP_CONSTANT && mcp_t_loc(&s, cube, 0, 24.5f) == 19.0f, "sem ciclo");
    scene_clear(&s);
}

static void test_mcp_edit_keys_move(void) {
    printf("MCP: edit_keys (mover, escalar, somar; colisão recusada; desfazer)\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_edit_scene(&s, &h, &cube)) return;
#define BAD(extra, words) mcp_t_edit_refused(&h, cube, "{\"object\":\"Cubo\"," extra "}", words)
    BAD("\"channel\":\"location\",\"frames\":[10],\"move\":5", "moving by 5 puts frame 10 on the key at 15");
    BAD("\"channel\":\"location\",\"range\":[1,10],\"move\":14", "puts frame 1 on the key at 15");
    BAD("\"channel\":\"location.x\",\"range\":[10,15],\"scale\":0.0001,\"pivot\":10", "frame 15");
    BAD("\"move\":2000000", "1048574");
    BAD("\"scale\":0", "scale");
    BAD("\"scale\":-1", "scale");
    BAD("\"move\":\"5\"", "move");
    BAD("\"channel\":\"location\"", "nothing to edit");
    BAD("\"channel\":\"location\",\"move\":0", "nothing to edit");
    BAD("\"pivot\":3,\"move\":1", "pivot");
    BAD("\"channel\":\"location\",\"range\":[30,40],\"move\":1", "location in 30..40 (get_keys");
    BAD("\"channel\":\"scale\",\"delete\":true", "get_keys");
    BAD("\"channel\":\"location\",\"frames\":[10,12],\"move\":1", "no key at frame 12");
    BAD("\"frames\":[],\"delete\":true", "frames");
    BAD("\"frames\":[10],\"range\":[1,2],\"delete\":true", "not both");
    BAD("\"range\":[20,1],\"delete\":true", "range");
    BAD("\"rnage\":[1,2],\"delete\":true", "rnage");
    BAD("\"delete\":true,\"move\":1", "delete");
    BAD("\"delete\":true,\"cyclic\":true", "delete");
    BAD("\"delete\":1", "delete");
    BAD("\"cyclic\":true,\"extrapolation\":\"LINEAR\"", "not both");
    BAD("\"extrapolation\":\"LOOP\"", "CYCLE_OFFSET");
    BAD("\"extrapolation\":{\"after\":\"LINEAR\"}", "pre");
    BAD("\"interpolation\":\"SMOOTH\"", "LINEAR");
    BAD("\"type\":\"X\"", "BREAKDOWN");
    BAD("\"value_add\":1", "channel");
    BAD("\"channel\":\"location\",\"value_add\":1e8", "value_add");
    BAD("\"channel\":\"location\",\"layer\":\"Nada\",\"move\":1", "layer");
#undef BAD
    mcp_t_keys_refused(&h, "edit_keys", "{\"object\":\"Bolo\",\"delete\":true}", "list_objects");
    Action* a = anim_object_action(&s, cube, 0, false);
    a->curves[2].lock = true;
    mcp_t_edit_refused(&h, cube, "{\"object\":\"Cubo\",\"channel\":\"location\",\"move\":1}", "location.z");
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"value_add\":0.5}", 1, 4); // the locked one is not touched
    CHECK(mcp_t_loc(&s, cube, 0, 10) == 9.5f && mcp_t_loc(&s, cube, 1, 10) == 1.0f, "somado só em x");
    a->curves[2].lock = false;
    s.layers[0].lock = true;
    mcp_t_edit_refused(&h, cube, "{\"object\":\"Cubo\",\"move\":1}", "locked");
    s.layers[0].lock = false;
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"value_add\":-0.5}", 1, 4);

    // the keys before, as the undo history keeps them
    Action before;
    memset(&before, 0, sizeof before);
    CHECK(action_copy(&before, a), "cópia");
    // 10 and 15 together by 5 would land 15 on the key at 20; with 20 too, nothing collides
    mcp_t_edit_refused(&h, cube, "{\"object\":\"Cubo\",\"range\":[10,15],\"move\":5}", "puts frame 15 on the key at 20");
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"range\":[10,20],\"move\":5}", 3, 9);
    CHECK(mcp_t_loc(&s, cube, 0, 15) == 9.0f && mcp_t_loc(&s, cube, 0, 20) == 14.0f && mcp_t_loc(&s, cube, 0, 25) == 19.0f &&
              mcp_t_loc(&s, cube, 0, 8) == 4.5f,
          "movidas: %g %g %g %g", mcp_t_loc(&s, cube, 0, 15), mcp_t_loc(&s, cube, 0, 20), mcp_t_loc(&s, cube, 0, 25),
          mcp_t_loc(&s, cube, 0, 8));
    CHECK(a->curves[0].keys[1].select == (KEY_SEL | KEY_SEL_RIGHT) && a->curves[1].keys[2].select == KEY_SEL_LEFT &&
              a->curves[0].keys[0].select == 0 && a->curves[0].keys[2].select == 0,
          "a seleção segue as chaves e não muda");
    // a key passes over the ones that stay
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"frames\":[1],\"move\":16.5}", 1, 1);
    CHECK(a->curves[0].count == 4 && a->curves[0].keys[0].frame == 15 && a->curves[0].keys[1].frame == 17.5f &&
              a->curves[0].keys[1].value == 0 && mcp_t_loc(&s, cube, 0, 17.5f) == 0.0f,
          "passou por cima, em ordem, sem juntar");
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"frames\":[17.5],\"move\":-16.5}", 1, 1);
    // scale about 15: 15,20,25 -> 15,25,35
    float lx = a->curves[1].keys[2].lx, rx = a->curves[1].keys[2].rx;
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"range\":[15,25],\"scale\":2,\"pivot\":15}", 3, 9);
    CHECK(mcp_t_loc(&s, cube, 0, 25) == 14.0f && mcp_t_loc(&s, cube, 0, 35) == 19.0f && mcp_t_loc(&s, cube, 0, 30) == 16.5f &&
              mcp_t_loc(&s, cube, 0, 1) == 0.0f,
          "escaladas: %g %g %g", mcp_t_loc(&s, cube, 0, 25), mcp_t_loc(&s, cube, 0, 35), mcp_t_loc(&s, cube, 0, 30));
    CHECK(a->curves[1].keys[2].rx - a->curves[1].keys[2].lx > (rx - lx) * 1.2f, "as alças acompanham a escala");
    // the pivot left out is the current frame
    s.frame_current = 5;
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location.x\",\"frames\":[35],\"scale\":0.5}", 1, 1);
    CHECK(a->curves[0].keys[2].frame == 20 && a->curves[0].keys[2].value == 19, "pivô no quadro atual: %g", a->curves[0].keys[2].frame);

    // value_add: object rotation in degrees, stored in radians
    mcp_t_has(&h, "giro", "set_keys",
              "{\"object\":\"Cubo\",\"channel\":\"rotation.z\",\"interpolation\":\"LINEAR\",\"keys\":[[1,0],[11,90]]}",
              (const char* const[]){ "\"written\":2", NULL });
    a = anim_object_action(&s, cube, 0, false);
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"rotation\",\"frames\":[11],\"value_add\":-30}", 1, 1);
    CHECK(fabsf(mcp_t_loc(&s, cube, 5, 11) - (float)TL_DEG2RAD(60.0)) < 1e-5f && mcp_t_loc(&s, cube, 5, 1) == 0.0f, "60 graus em 11: %g",
          mcp_t_loc(&s, cube, 5, 11));

    // undo (app.c puts back the actions it copied): the evaluated values return exactly
    action_free(a);
    *a = before;
    CHECK(mcp_t_loc(&s, cube, 0, 10) == 9.0f && mcp_t_loc(&s, cube, 0, 15) == 14.0f && mcp_t_loc(&s, cube, 0, 20) == 19.0f &&
              mcp_t_loc(&s, cube, 1, 15) == 2.0f,
          "desfeito");
    scene_clear(&s);
}

static void test_mcp_edit_keys_delete(void) {
    printf("MCP: edit_keys (apagar; curva vazia sai; shape key e osso)\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_edit_scene(&s, &h, &cube)) return;
    Action* a = anim_object_action(&s, cube, 0, false);
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location\",\"frames\":[10],\"delete\":true}", 3, 3);
    CHECK(a->curve_count == 3 && a->curves[0].count == 3 && mcp_t_loc(&s, cube, 0, 8) == 7.0f, "sem a de 10, reta de 1 a 15: %g",
          mcp_t_loc(&s, cube, 0, 8));
    CHECK(a->curves[1].keys[1].select == KEY_SEL_LEFT && a->curves[0].keys[1].select == 0, "a seleção das que ficam não muda");
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location.y\",\"delete\":true}", 1, 3);
    CHECK(a->curve_count == 2 && !action_find_curve(a, "", CH_LOC_Y, "") && action_find_curve(a, "", CH_LOC_X, ""),
          "a curva vazia saiu: %d", a->curve_count);

    // a shape key's curve, then every curve of the object (no channel)
    mcp_t_has(&h, "shape key", "shape_keys", "{\"object\":\"Cubo\",\"add\":[{\"name\":\"Sorriso\"}]}",
              (const char* const[]){ "Sorriso", NULL });
    mcp_t_has(&h, "chaves da shape key", "set_keys",
              "{\"object\":\"Cubo\",\"channel\":\"shape_key:Sorriso\",\"interpolation\":\"LINEAR\",\"keys\":[[1,0],[11,1]]}",
              (const char* const[]){ "\"written\":2", NULL });
    a = anim_object_action(&s, cube, 0, false);
    const Mesh* m = &s.meshes[s.objects[cube].mesh];
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"shape_key:Sorriso\",\"frames\":[11],\"move\":10}", 1, 1);
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path("Sorriso", path, sizeof path);
    CHECK(anim_prop_value(&s, cube, "", path, 11, -1) == 0.5f, "a shape key a meio em 11: %g",
          anim_prop_value(&s, cube, "", path, 11, -1));
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"shape_key:Sorriso\",\"delete\":true}", 1, 2);
    CHECK(a->curve_count == 2 && m->sk && m->sk->count == 2, "só a curva saiu; a shape key fica");
    mcp_t_edit(&h, "{\"object\":\"Cubo\",\"delete\":true}", 2, 6);
    CHECK(a->curve_count == 0, "tudo apagado: %d curvas", a->curve_count);
    mcp_t_keys_refused(&h, "edit_keys", "{\"object\":\"Cubo\",\"delete\":true}", "no keys of");

    // a bone's curves only
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    CHECK(arm >= 0, "o armature");
    if (arm >= 0) {
        char args[400];
        const char* obj = s.objects[arm].name;
        const char* bone = s.armatures[s.objects[arm].armature].bones[0].name;
        bool e = false;
        snprintf(args, sizeof args, "{\"object\":\"%s\",\"bone\":\"%s\",\"channel\":\"rotation_euler\",\"keys\":[[1,0,0,0],[11,0,0,90]]}",
                 obj, bone);
        free(mcp_t_tool(&h, "set_keys", args, &e));
        CHECK(!e, "chaves do osso");
        snprintf(args, sizeof args, "{\"object\":\"%s\",\"bone\":\"%s\",\"channel\":\"rotation_euler\",\"value_add\":10}", obj, bone);
        mcp_t_keys_refused(&h, "edit_keys", args, "quaternion");
        snprintf(args, sizeof args, "{\"object\":\"%s\",\"bone\":\"%s\",\"frames\":[11],\"interpolation\":\"SINE\"}", obj, bone);
        mcp_t_edit(&h, args, 4, 4);
        snprintf(args, sizeof args, "{\"object\":\"%s\",\"delete\":true}", obj);
        mcp_t_keys_refused(&h, "edit_keys", args, "no keys of");
        snprintf(args, sizeof args, "{\"object\":\"%s\",\"bone\":\"%s\",\"delete\":true}", obj, bone);
        mcp_t_edit(&h, args, 4, 8);
    }
    scene_clear(&s);
}

static void test_mcp_edit_keys_cost(void) {
    printf("MCP: edit_keys em lote (custo)\n");
    static Scene s;
    McpHost h;
    int cube;
    if (!mcp_t_keys_scene(&s, &h, &cube)) return;
    const int n = 33334;
    size_t cap = (size_t)n * 48 + 200, len = 0;
    char* args = malloc(cap);
    CHECK(args != NULL, "memória");
    if (args) {
        len += (size_t)snprintf(args, cap, "{\"object\":\"Cubo\",\"channel\":\"location\",\"keys\":[");
        for (int i = 0; i < n; i++) len += (size_t)snprintf(args + len, cap - len, "%s[%d,%d,0,1]", i ? "," : "", i, i % 7);
        snprintf(args + len, cap - len, "]}");
        bool e = false;
        free(mcp_t_tool_big(&h, "set_keys", args, &e));
        CHECK(!e, "100 mil chaves escritas");
        double t0 = tl_time_seconds();
        mcp_t_edit(&h, "{\"object\":\"Cubo\",\"channel\":\"location\",\"move\":100,\"value_add\":1}", 3, 3 * n);
        double dt = tl_time_seconds() - t0;
        printf("  medida: edit_keys movendo %d chaves em %.3f s\n", 3 * n, dt);
        CHECK(dt < 1.0, "100 mil chaves em menos de 1 s: %.3f", dt);
    }
    free(args);
    scene_clear(&s);
}

static void test_mcp_anim_all(void) {
    test_mcp_set_frame();
    test_mcp_pose_save();
    test_mcp_render_frame();
    test_mcp_keys_object();
    test_mcp_keys_bone();
    test_mcp_keys_shape_prop();
    test_mcp_keys_refusals();
    test_mcp_keys_view_and_drivers();
    test_mcp_keys_cost();
    test_mcp_shape_keys();
    test_mcp_edit_keys_shape();
    test_mcp_edit_keys_move();
    test_mcp_edit_keys_delete();
    test_mcp_edit_keys_cost();
}
