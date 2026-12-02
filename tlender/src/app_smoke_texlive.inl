// TLENDER_SMOKE=texlive in the running program: a Texture Graph output used live by a material's Image Texture node
// (texgraph.h) and the fields' typed text (ui_expr.c, ui_animprop.c). A window draws the graph's Uniform Color red and
// the light's Power through the fields' own hooks; a click enters the text, "#frame/100" is typed into the red (a driver
// on the graph's node, owner the scene) and "30+20" into the Power (the value 50). On frame 40 the material's image has
// red 0.4 (the live image made again by the driver), and undo takes the driver away. Ends "texlive: OK" or "texlive:
// FALHOU".
#include "imagelib.h"
#include "texgraph.h"
#include "texgraph_live_gpu.h"

static bool texlive_step(App* app, int step) {
    static int bad, base_pos, light;
    static float cx[2], cy[2];
    static char key[TL_IMAGE_PATH_LEN];
    static int checked_at, heavy_from;
    static double dt_sum, dt_max;
    static int dt_n;
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    if (step == 0) {
        bad = 0;
        // the CPU's background job is what this checks: the GPU's way off for the phase (TLENDER_SMOKE=texgpu has it)
        if (texgraph_live_gpu()) texgraph_live_gpu_shutdown();
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_set_frame(app, 1);
        app_add_primitive(app, PRIM_CUBE);
        int cube = s->object_count - 1;
        int mi = scene_add_material(s, "SmokeTexLive");
        if (mi >= 0) object_set_material(&s->objects[cube], mi);
        int gi = texgraph_new(s, "SmokeTex");
        TexGraph* g = texgraph_at(s, gi);
        if (g) {
            g->size = 64;
            g->tree->nodes[0].in[0][0] = 1.0f; // RGBA
            char id[64];
            texgraph_output_id(g->tree, 1, id, sizeof id);
            texgraph_image_key(g->name, id, key, sizeof key);
        }
        NodeTree* mt = mi >= 0 ? s->materials[mi].tree : NULL;
        int tn = mt ? nodetree_add_node(mt, NODE_TEX_IMAGE, -300, 0) : -1;
        if (tn >= 0) snprintf(mt->nodes[tn].image, sizeof mt->nodes[tn].image, "%s", key);
        imagelib_sync(s);
        image_cache_get(key);
        light = -1;
        for (int i = 0; i < s->object_count && light < 0; i++)
            if (s->objects[i].type == OBJ_LIGHT) light = i;
        if (light < 0) light = scene_add_light(s, v3(4, 1, 6));
        undo_push(app, "texlive: cubo e grafo");
        sm_log("texlive: cubo com material, grafo %s, imagem %s", g ? g->name : "-", key);
    }
    TexGraph* g = texgraph_at(s, texgraph_find(s, "SmokeTex")); // found again every frame (undo rebuilds the trees)
    if (step < 40 && g && light >= 0 && light < s->object_count) {
        igSetNextWindowPos(V2(320.0f, 200.0f), ImGuiCond_Always, V2(0, 0));
        igSetNextWindowFocus();
        if (igBegin("smoke texlive", NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            igSetNextItemWidth(160.0f);
            igDragFloat("red##tl", &g->tree->nodes[0].in[1][0], 0.01f, 0.0f, 1.0f, "%.3f", 0);
            ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
            cx[0] = (a.x + b.x) * 0.5f, cy[0] = (a.y + b.y) * 0.5f;
            igSetNextItemWidth(160.0f);
            igDragFloat("power##tl", &s->objects[light].light_power_w, 1.0f, 0.0f, 0.0f, "%.1f", 0);
            a = igGetItemRectMin(), b = igGetItemRectMax();
            cx[1] = (a.x + b.x) * 0.5f, cy[1] = (a.y + b.y) * 0.5f;
        }
        igEnd();
    }
    // The script: a click on a field enters its text (Blender's click to type), the text, Enter
    static const char* const texts[2] = { "#frame/100", "30+20" };
    for (int f = 0; f < 2; f++) {
        int t0 = f ? 22 : 2;
        if (step >= t0 && step <= t0 + 16) ImGuiIO_AddMousePosEvent(io, cx[f], cy[f]);
        if (step == t0 + 1) ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, true);
        if (step == t0 + 2) ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false);
        if (step == t0 + 4) {
            ImGuiIO_AddKeyEvent(io, ImGuiMod_Ctrl, true); // select all the field's text
            ImGuiIO_AddKeyEvent(io, ImGuiKey_A, true);
            ImGuiIO_AddKeyEvent(io, ImGuiKey_A, false);
            ImGuiIO_AddKeyEvent(io, ImGuiMod_Ctrl, false);
        }
        if (step == t0 + 5)
            for (const char* c = texts[f]; *c; c++) ImGuiIO_AddInputCharacter(io, (unsigned)*c);
        if (step == t0 + 7) sm_key_tap(ImGuiKey_Enter);
    }
    if (step == 18) {
        AnimPropAt at;
        char ep[TL_CURVE_PROP_LEN] = "";
        int d = -1;
        if (g && animprop_find(s, -1, &g->tree->nodes[0].in[1][0], 0, &at)) {
            animprop_elem_path(&at, 0, ep, sizeof ep);
            d = rig_driver_find(s, TL_OWNER_SCENE, "", CH_PROP, ep);
        }
        bool ok = d >= 0 && strcmp(s->rig.drivers[d].expr, "frame/100") == 0;
        if (!ok) bad++;
        sm_log("texlive: \"#frame/100\" digitado no vermelho do node fez o driver %d em %s (\"%s\")%s", d, ep,
               d >= 0 ? s->rig.drivers[d].expr : "", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 38) {
        float p = s->objects[light].light_power_w;
        bool ok = fabsf(p - 50.0f) < 1e-4f;
        if (!ok) bad++;
        sm_log("texlive: \"30+20\" digitado na potência deu %.1f%s", p, ok ? "" : "  ERRADO");
        app_set_frame(app, 40);
        app_evaluate(app);
        return true;
    }
    if (step == 0 || step == 39) checked_at = heavy_from = 0;
    if (step >= 40 && !checked_at) { // the image comes from the background job: a few frames later
        const TlImage* im = image_cache_get(key);
        const uint32_t* tx = im ? image_texels(im, IMAGE_TEXELS_ASSOCIATED) : NULL; // made on the GPU: read back
        float red = tx ? (float)(tx[0] & 0xFF) / 255.0f : -1.0f;
        float val = g ? g->tree->nodes[0].in[1][0] : -1.0f;
        bool ok = fabsf(val - 0.4f) < 1e-4f && fabsf(red - 0.4f) < 0.01f;
        if (!ok && step < 340) return true;
        if (!ok) bad++;
        checked_at = step;
        sm_log("texlive: quadro 40: o driver pôs %.3f no node e a imagem do material tem vermelho %.3f, %d quadros depois (em segundo plano)%s",
               val, red, step - 40, ok ? "" : "  ERRADO");
        return true;
    }
    // A heavy graph (the size 8192, the viewport the same) made in the background: the frames meanwhile
    if (checked_at && !heavy_from && g) {
        g->size = 8192;
        g->view_size = -1;
        g->tree->nodes[0].in[1][1] = 0.9f; // an edit: the job starts
        heavy_from = step;
        dt_sum = dt_max = 0;
        dt_n = 0;
        return true;
    }
    if (heavy_from && step < heavy_from + 3) return true; // the job takes off
    if (heavy_from && texgraph_live_busy() && step < heavy_from + 3000) {
        float dt = igGetIO_Nil()->DeltaTime;
        dt_sum += dt, dt_n++;
        if (dt > dt_max) dt_max = dt;
        return true;
    }
    if (heavy_from && dt_n >= 0 && heavy_from > 0) {
        const TlImage* im = image_cache_get(key);
        bool ok = im && im->width == 8192 && dt_n > 10 && dt_max < 0.1;
        if (!ok) bad++;
        sm_log("texlive: grafo de 8192 feito em segundo plano: %d quadros nesse tempo, média %.1f ms (%.0f FPS), o pior %.1f ms; a imagem tem %d px%s",
               dt_n, dt_n ? dt_sum / dt_n * 1000.0 : 0.0, dt_n && dt_sum > 0 ? dt_n / dt_sum : 0.0, dt_max * 1000.0, im ? im->width : 0,
               ok ? "" : "  ERRADO");
        heavy_from = -1;
        return true;
    }
    if (heavy_from != -1) return true; // until the heavy graph's frames are logged
    app_undo_goto(app, base_pos);
    app_set_frame(app, 1);
    bool gone = texgraph_find(s, "SmokeTex") < 0;
    for (int d = 0; d < s->rig.driver_count; d++)
        if (s->rig.drivers[d].object == TL_OWNER_SCENE && strstr(s->rig.drivers[d].prop, "SmokeTex")) gone = false;
    if (!gone) bad++;
    sm_log("texlive: desfazer tira o grafo e o driver%s", gone ? "" : "  ERRADO");
    sm_log(bad ? "texlive: FALHOU (%d coisa(s) fora do esperado)" : "texlive: OK (%d coisa(s) fora do esperado)", bad);
    if (app->gpu_dev_ok) texgraph_live_gpu_install(app->vk.gpu, app->vk.device, app->vk.queue, app->vk.queue_family);
    return false;
}
