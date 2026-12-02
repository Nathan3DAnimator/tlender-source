// The scenes of the file in the app (scene_set.h, scene_embed.h): switching (the GPU data of the scene going out
// released, the history of each scene kept apart), the operations of the selector, the embedded scenes every UI
// frame and the layers of a final render.
#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_audio.h"
#include "crashlog.h"
#include "i18n.h"
#include "platform.h"
#include "render_layers.h"
#include "rt_engine.h"
#include "scene_embed.h"
#include "scene_layers.h"
#include "scene_set.h"

// --- The history of each scene --------------------------------------------------------------------------------------
// The undo steps are states of the live scene: a parked scene keeps its own, given back when it is live again. Between
// a scene and its Linked Copies (the same objects) the history starts over.
typedef struct ParkedUndo {
    uint32_t uid;
    UndoState* states[TL_UNDO_MAX];
    int count, pos;
} ParkedUndo;
static ParkedUndo g_undo[TL_MAX_SCENES];
static int g_undo_count;

static void undo_drop(int i) {
    app_undo_states_free(g_undo[i].states, g_undo[i].count);
    g_undo[i] = g_undo[--g_undo_count];
}

static int undo_find(uint32_t uid) {
    for (int i = 0; i < g_undo_count; i++)
        if (g_undo[i].uid == uid) return i;
    return -1;
}

static void undo_park(App* app, uint32_t uid) {
    int k = undo_find(uid);
    if (k >= 0) undo_drop(k);
    if (g_undo_count >= TL_MAX_SCENES) undo_drop(0);
    ParkedUndo* p = &g_undo[g_undo_count++];
    p->uid = uid;
    memcpy(p->states, app->undo, sizeof app->undo[0] * (size_t)app->undo_count);
    p->count = app->undo_count;
    p->pos = app->undo_pos;
    app->undo_count = 0;
    app->undo_pos = 0;
}

static bool undo_unpark(App* app, uint32_t uid) {
    int k = undo_find(uid);
    if (k < 0) return false;
    app_undo_states_free(app->undo, app->undo_count);
    memcpy(app->undo, g_undo[k].states, sizeof app->undo[0] * (size_t)g_undo[k].count);
    app->undo_count = g_undo[k].count;
    app->undo_pos = g_undo[k].pos;
    g_undo[k] = g_undo[--g_undo_count];
    return true;
}

// --- Layers of the final render ---------------------------------------------------------------------------------------
typedef struct LayerCache {
    bool valid;
    int w, h, n;
    float* rgba[TL_MAX_EMBEDS];
    uint8_t mode[TL_MAX_EMBEDS];
    float opacity[TL_MAX_EMBEDS];
    float* alpha0;      // the live scene's own alpha, before the layers (they are put again over each new read)
    size_t alpha_px;
    double ms;          // what the layers took to render
} LayerCache;
static LayerCache g_layers;

static void layers_free(void) {
    for (int i = 0; i < g_layers.n; i++) free(g_layers.rgba[i]);
    free(g_layers.alpha0);
    memset(&g_layers, 0, sizeof g_layers);
}

void app_scenes_file_changed(App* app) {
    (void)app;
    while (g_undo_count) undo_drop(0);
    layers_free();
}

bool app_scenes_render_wants_alpha(App* app) { return scene_layers_wanted_alpha(&app->scene); }

void app_scenes_render_prepare(App* app) {
    layers_free();
    Scene* s = &app->scene;
    int idx[TL_MAX_EMBEDS];
    int n = scene_embed_layers(s, idx, TL_MAX_EMBEDS);
    if (!n) return;
    const RenderSettings* rs = &s->render;
    int w = rs->res_x * rs->res_percent / 100, h = rs->res_y * rs->res_percent / 100;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    double t0 = tl_time_seconds();
    GpuDevice* d = app->gpu_dev_ok ? &app->gpu_dev : NULL;
    for (int pass = 0; pass < 2; pass++) // the Backgrounds first, then the Overlays (scene_layers_apply's order)
        for (int i = 0; i < n; i++) {
            const SceneEmbed* e = &s->embeds->items[idx[i]];
            if ((pass == 0) != (e->mode == EMBED_BACKGROUND)) continue;
            float* rgba = malloc((size_t)w * (size_t)h * 16);
            char err[192] = "";
            if (!rgba || !scene_layer_render(s, idx[i], d, w, h, 0, rgba, err, sizeof err)) {
                free(rgba);
                if (err[0]) app_set_status(app, TR("Cena incorporada %s: %s"), e->name, err);
                continue;
            }
            g_layers.rgba[g_layers.n] = rgba;
            g_layers.mode[g_layers.n] = e->mode;
            g_layers.opacity[g_layers.n] = e->opacity;
            g_layers.n++;
        }
    g_layers.w = w;
    g_layers.h = h;
    g_layers.valid = g_layers.n > 0;
    g_layers.ms = (tl_time_seconds() - t0) * 1000.0;
    if (g_layers.valid) tl_log(TL_LOG_INFO, "cenas incorporadas: %d camada(s) em %.0f ms", g_layers.n, g_layers.ms);
}

void app_scenes_render_composite(App* app) {
    if (!g_layers.valid || !app->render_color) return;
    int w = app->render_status.width, h = app->render_status.height;
    if (w != g_layers.w || h != g_layers.h) return;
    size_t px = (size_t)w * (size_t)h;
    if (app->render_pixels < px) return;
    if (app->render_alpha) { // the scene's own alpha: kept from the first composite, given back before each one
        if (g_layers.alpha_px != px) {
            free(g_layers.alpha0);
            g_layers.alpha0 = malloc(px * sizeof(float));
            g_layers.alpha_px = g_layers.alpha0 ? px : 0;
            if (g_layers.alpha0) memcpy(g_layers.alpha0, app->render_alpha, px * sizeof(float));
        } else {
            memcpy(app->render_alpha, g_layers.alpha0, px * sizeof(float));
        }
    }
    for (int i = 0; i < g_layers.n; i++)
        scene_embed_composite(g_layers.mode[i], g_layers.opacity[i], app->render_color, app->render_alpha, g_layers.rgba[i], w, h);
}

void app_scenes_render_read_alpha(App* app) { // a new read of the alpha: the kept one is of the last render
    free(g_layers.alpha0);
    g_layers.alpha0 = NULL;
    g_layers.alpha_px = 0;
    (void)app;
}

// --- Switching ---------------------------------------------------------------------------------------------------------

static void release_embed_mesh(void* user, Mesh* m) {
    App* app = user;
    renderer_release_mesh(&app->renderer, &app->vk, m);
}

void app_scenes_init(App* app) { scene_embed_set_release(release_embed_mesh, app); }

// Everything of the live scene on the GPU goes (deferred to when no frame uses it): its meshes' buffers, the embeds'
// views, the Rendered views and the Real-Time scene kept for final renders.
static void release_live_gpu(App* app) {
    app_viewport_render_stop(app);
    if (app->rt_keep) {
        rt_view_free(app->rt_keep);
        app->rt_keep = NULL;
    }
    Scene* s = &app->scene;
    for (int i = 0; i < s->mesh_cap; i++)
        if (s->meshes[i].used) renderer_release_mesh(&app->renderer, &app->vk, &s->meshes[i]);
    scene_embed_runtime_free(s);
}

bool app_scene_switch(App* app, int slot) {
    Scene* s = &app->scene;
    SceneSet* set = s->scenes;
    if (!set || slot < 0 || slot >= set->count || slot == set->active) return false;
    if (app->view.modal != MODAL_NONE) app_transform_end(app, false);
    double t0 = tl_time_seconds();
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    app->mode_return = MODE_OBJECT;
    app->edit_object = -1;
    app->edit_count = 0;
    app->playing = false;
    if (app_render_running(app)) app_render_stop(app); // a render of the scene going out
    app_weight_tasks_cancel(app);
    int a = set->active;
    uint32_t ua = set->slots[a].uid, ub = set->slots[slot].uid;
    bool same = scene_set_same_content(set, a, slot);
    release_live_gpu(app);
    double t_release = tl_time_seconds();
    if (!scene_set_switch(s, slot)) {
        app_set_status(app, TR("Não foi possível trocar de cena (memória insuficiente)."));
        return false;
    }
    double t_move = tl_time_seconds();
    // the histories: each scene keeps its own; between Linked Copies (the same objects) a new one
    if (same) {
        for (int i = 0; i < set->count; i++)
            if (scene_set_same_content(set, i, slot)) {
                int k = undo_find(set->slots[i].uid);
                if (k >= 0) undo_drop(k);
            }
        undo_reset(app);
    } else {
        undo_park(app, ua);
        if (!undo_unpark(app, ub)) undo_reset(app);
    }
    world_ensure_tree(&s->world, &s->render);
    app_evaluate(app);
    app_audio_file_loaded(app);
    app->kernel_prefetch = true; // its GPU kernels asked for ahead of F12
    app->modified = true;
    app->edit_serial++;
    app_update_title(app);
    double t1 = tl_time_seconds();
    tl_log_action("cena: %s", set->slots[slot].name);
    tl_log(TL_LOG_INFO, "trocar de cena: %.1f ms (liberar a GPU %.1f, mover %.2f, avaliar e o resto %.1f), %d objetos",
           (t1 - t0) * 1000.0, (t_release - t0) * 1000.0, (t_move - t_release) * 1000.0, (t1 - t_move) * 1000.0,
           s->object_count);
    app_set_status(app, TR("Cena: %s (%.0f ms)"), set->slots[slot].name, (t1 - t0) * 1000.0);
    app->scene_switch_ms = (t1 - t0) * 1000.0;
    return true;
}

int app_scene_new(App* app, int kind) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT); // a Full Copy saves the scene as it is
    int k = scene_set_new(s, kind, NULL);
    if (k < 0) {
        app_set_status(app, TR("Não foi possível criar a cena."));
        return -1;
    }
    app_scene_switch(app, k);
    static const char* const what[SCENE_NEW_COUNT] = { N_("Nova cena"), N_("Nova cena (copiar configurações)"),
                                                       N_("Nova cena (cópia ligada)"), N_("Nova cena (cópia inteira)") };
    app_set_status(app, "%s: %s", TR(what[kind >= 0 && kind < SCENE_NEW_COUNT ? kind : 0]), s->scenes->slots[k].name);
    return k;
}

bool app_scene_delete(App* app, int slot) {
    Scene* s = &app->scene;
    SceneSet* set = s->scenes;
    if (!set || set->count <= 1 || slot < 0 || slot >= set->count) return false;
    if (slot == set->active) { // the one shown: the next one (or the one before) takes its place first
        int to = slot + 1 < set->count ? slot + 1 : slot - 1;
        if (!app_scene_switch(app, to)) return false;
    }
    uint32_t uid = set->slots[slot].uid;
    char name[TL_SCENE_NAME_LEN];
    snprintf(name, sizeof name, "%s", set->slots[slot].name);
    if (!scene_set_remove(s, slot)) return false;
    int k = undo_find(uid);
    if (k >= 0) undo_drop(k);
    app->modified = true;
    app_update_title(app);
    app_set_status(app, TR("Cena excluída: %s"), name);
    return true;
}

void app_scene_rename(App* app, int slot, const char* name) {
    if (!scene_set_ensure(&app->scene)) return;
    scene_set_rename(&app->scene, slot, name);
    app->modified = true;
    app_update_title(app);
}

void app_scenes_tick(App* app) {
    if (!app->scene.embeds || !app->scene.embeds->count) {
        if (app->scene.embed_rt) scene_embed_runtime_free(&app->scene);
        return;
    }
    scene_embed_update(&app->scene);
}

void app_view_layer_activate(App* app, int index) {
    ViewLayers* v = app->scene.view_layers;
    if (!v || index < 0 || index >= v->count || index == v->active) return;
    view_layer_set_active(&app->scene, index);
    undo_push(app, N_("Trocar a camada de visualização"));
}

// --- Measures (the smoke test, the panel) -------------------------------------------------------------------------------

double app_gpu_memory_used_mb(App* app) {
    // VK_EXT_memory_budget's usage of the device-local heaps (0 when the driver doesn't report it)
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget;
    memset(&budget, 0, sizeof budget);
    budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
    VkPhysicalDeviceMemoryProperties2 props;
    memset(&props, 0, sizeof props);
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
    props.pNext = &budget;
    if (!app->vk.gpu) return 0.0;
    vkGetPhysicalDeviceMemoryProperties2(app->vk.gpu, &props);
    double used = 0.0;
    for (uint32_t h = 0; h < props.memoryProperties.memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; h++)
        if (props.memoryProperties.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) used += (double)budget.heapUsage[h];
    return used / (1024.0 * 1024.0);
}

double app_scene_mesh_gpu_mb(const Scene* s) {
    double b = 0.0;
    for (int i = 0; s && i < s->mesh_cap; i++) {
        const Mesh* m = &s->meshes[i];
        if (!m->used) continue;
        b += (double)m->vbo.size + (double)m->ibo.size + (double)m->ebo.size;
        if (m->deformed) b += (double)m->deformed->vbo.size + (double)m->deformed->ibo.size;
    }
    return b / (1024.0 * 1024.0);
}
