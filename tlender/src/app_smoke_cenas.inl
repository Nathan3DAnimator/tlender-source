// TLENDER_SMOKE=cenas: several scenes in the running program (scene_set.h, app_scenes.c). A heavy scene (48 spheres of
// 33 thousand vertices) drawn in Solid; a new empty scene is made and shown: the heavy one's meshes leave the GPU (its
// buffers released, the GPU memory goes down) and the switch is timed; back to it: the buffers come back. Then the
// heavy scene is embedded in the empty one as an instance: its view draws (only while shown), and removing the embed
// frees it. The scene made is deleted at the end. Ends "cenas: OK" or "cenas: FALHOU".
#include "scene_embed.h"
#include "scene_set.h"

static struct {
    int bad, slot0, slot_new, nobj;
    double gpu0, gpu_heavy, gpu_light, gpu_back, gpu_embed, gpu_unembed;
    double mesh_heavy, mesh_parked;
    double ms_out, ms_in;
} g_cn;

static double cn_parked_mesh_mb(App* app, int slot) {
    const SceneSet* set = app->scene.scenes;
    return set && slot >= 0 && slot < set->count ? app_scene_mesh_gpu_mb(set->slots[slot].parked) : -1.0;
}

static bool cenas_step(App* app, int step) {
    Scene* s = &app->scene;
    switch (step) {
    case 0: // the heavy scene, shown in Solid
        g_cn.gpu0 = app_gpu_memory_used_mb(app);
        for (int i = 0; i < 48; i++) scene_add_uv_sphere(s, 256, 128, 0.45f, v3((float)(i % 8) - 3.5f, (float)(i / 8) - 2.5f, 0.5f));
        g_cn.nobj = s->object_count;
        app->view.shading = VP_SOLID;
        app_evaluate(app);
        sm_log("cenas: cena pesada com %d objetos", s->object_count);
        return true;
    case 1:
    case 2:
        return true; // drawn (its meshes uploaded)
    case 3:
        g_cn.gpu_heavy = app_gpu_memory_used_mb(app);
        g_cn.mesh_heavy = app_scene_mesh_gpu_mb(s);
        g_cn.slot0 = s->scenes ? s->scenes->active : 0;
        sm_log("cenas: GPU %.0f MB (antes da cena pesada %.0f MB), malhas na GPU %.1f MB", g_cn.gpu_heavy, g_cn.gpu0, g_cn.mesh_heavy);
        if (g_cn.mesh_heavy < 50.0) g_cn.bad++;
        g_cn.slot_new = app_scene_new(app, SCENE_NEW_EMPTY); // made and shown
        g_cn.ms_out = app->scene_switch_ms;
        if (g_cn.slot_new < 0 || s->object_count != 0) g_cn.bad++;
        return true;
    case 4:
    case 5:
    case 6:
        return true; // the released buffers go once no frame uses them
    case 7: {
        g_cn.gpu_light = app_gpu_memory_used_mb(app);
        g_cn.mesh_parked = cn_parked_mesh_mb(app, g_cn.slot0);
        bool ok = g_cn.mesh_parked == 0.0 && s->object_count == 0 && (g_cn.gpu_heavy <= 0.0 || g_cn.gpu_light < g_cn.gpu_heavy - 0.6 * g_cn.mesh_heavy);
        if (!ok) g_cn.bad++;
        sm_log("cenas: na cena vazia: a pesada estacionada tem %.1f MB na GPU (era %.1f); GPU %.0f MB (era %.0f); troca em %.1f ms%s",
               g_cn.mesh_parked, g_cn.mesh_heavy, g_cn.gpu_light, g_cn.gpu_heavy, g_cn.ms_out, ok ? "" : "  ERRADO");
        app_scene_switch(app, g_cn.slot0);
        g_cn.ms_in = app->scene_switch_ms;
        return true;
    }
    case 8:
    case 9:
        return true;
    case 10: {
        g_cn.gpu_back = app_gpu_memory_used_mb(app);
        double mb = app_scene_mesh_gpu_mb(s);
        bool ok = s->object_count == g_cn.nobj && mb > 0.9 * g_cn.mesh_heavy;
        if (!ok) g_cn.bad++;
        sm_log("cenas: de volta à pesada em %.1f ms: %d objetos, malhas %.1f MB na GPU, GPU %.0f MB%s", g_cn.ms_in, s->object_count, mb,
               g_cn.gpu_back, ok ? "" : "  ERRADO");
        // the heavy scene inside the empty one: an instance
        app_scene_switch(app, g_cn.slot_new);
        int k = scene_embed_add(s, g_cn.slot0, EMBED_INSTANCE);
        if (k < 0) g_cn.bad++;
        if (k >= 0) s->embeds->items[k].loc = v3(0, 0, 1);
        ui_properties_show_tab("scene"); // the scenes' and the embeds' panels drawn
        return true;
    }
    case 11:
    case 12:
        return true;
    case 13: {
        g_cn.gpu_embed = app_gpu_memory_used_mb(app);
        EmbedStats st;
        scene_embed_stats(s, &st);
        Scene* xs[4];
        int nx = scene_embed_view_scenes(s, xs, 4);
        double vmb = nx ? app_scene_mesh_gpu_mb(xs[0]) : 0.0;
        // (the startup cube and light are in the heavy scene too and show; its camera doesn't)
        bool ok = nx == 1 && vmb > 0.5 * g_cn.mesh_heavy && cn_parked_mesh_mb(app, g_cn.slot0) == 0.0;
        if (!ok) g_cn.bad++;
        sm_log("cenas: a pesada incorporada como instância: %d objetos à vista, a vista dela com %.1f MB na GPU (a cena estacionada: %.1f); GPU %.0f MB%s",
               st.objects, vmb, cn_parked_mesh_mb(app, g_cn.slot0), g_cn.gpu_embed, ok ? "" : "  ERRADO");
        scene_embed_remove(s, 0);
        ui_properties_show_tab("view_layer"); // the view layers' tab drawn
        return true;
    }
    case 14:
    case 15:
    case 16:
        return true;
    case 17: {
        g_cn.gpu_unembed = app_gpu_memory_used_mb(app);
        EmbedStats st;
        scene_embed_stats(s, &st);
        bool ok = st.objects == 0 && !s->embed_rt;
        if (!ok) g_cn.bad++;
        sm_log("cenas: sem a cena incorporada: nada dela na GPU (GPU %.0f MB, era %.0f com ela)%s", g_cn.gpu_unembed, g_cn.gpu_embed, ok ? "" : "  ERRADO");
        app_scene_delete(app, g_cn.slot_new); // shown: the heavy one comes back first
        ui_properties_show_tab("object");
        return true;
    }
    default: {
        bool ok = scene_set_count(s) == 1 && s->object_count == g_cn.nobj;
        if (!ok) g_cn.bad++;
        sm_log("cenas: a cena criada foi excluída (%d cena(s), %d objetos)%s", scene_set_count(s), s->object_count, ok ? "" : "  ERRADO");
        sm_log(g_cn.bad ? "cenas: FALHOU (%d coisa(s) fora do esperado)" : "cenas: OK (%d coisa(s) fora do esperado)", g_cn.bad);
        return false;
    }
    }
}
