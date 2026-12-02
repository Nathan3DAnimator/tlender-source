// Crash reports in the app (app_report.h): the handler, the app's state and the emergency save.
#include "app_report.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <GLFW/glfw3.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "crashlog.h"
#include "fileio.h"
#include "i18n.h"
#include "mesh_undo.h"

#ifdef _WIN32
// glfw3native.h needs windows.h, which clashes with the app's headers: the one function, with the window as a pointer
void* glfwGetWin32Window(GLFWwindow* window);
#endif

static bool g_has_budget; // VK_EXT_memory_budget on this GPU (the VRAM in the reports)

void app_report_install(void) {
    tl_log_capture_std();
    // TLENDER_CRASH_NO_DIALOG: no message box after a crash (automated tests of the app)
    CrashConfig cfg = { NULL, getenv("TLENDER_CRASH_NO_DIALOG") == NULL, true };
    crash_install(&cfg);
    tl_log_open_file(); // logs/tlender.log in the reports folder (the app has no console)
    tl_log(TL_LOG_INFO, "Tlender %s iniciado", TLENDER_VERSION);
}

static const char* object_type_name(int t) {
    static const char* const names[] = { "malha", "câmera", "luz", "armature", "empty", "curva", "hair", "volume", "grease pencil" };
    return t >= 0 && t < (int)(sizeof names / sizeof names[0]) ? names[t] : "?";
}

static const char* mode_name(int m) {
    static const char* const names[MODE_COUNT] = { "Objeto", "Edição", "Pose", "Pintura de pesos", "Sculpt",
                                                   "Sculpt do hair", "Pintura de textura", "Pintura de vértices", "Desenho (Grease Pencil)",
                                                   "Edição (Grease Pencil)" };
    return m >= 0 && m < MODE_COUNT ? names[m] : "?";
}

// The state for the report: read from memory that may be broken (the report guards this call).
static void report_state(char* out, size_t cap, void* user) {
    App* app = user;
    const Scene* s = &app->scene;
    size_t n = 0;
#define ADD(...)                                                                    \
    do {                                                                            \
        if (n < cap) {                                                              \
            int w_ = snprintf(out + n, cap - n, __VA_ARGS__);                       \
            if (w_ > 0) n += (size_t)w_ < cap - n ? (size_t)w_ : cap - n - 1;       \
        }                                                                           \
    } while (0)
    ADD("- **Arquivo**: %s%s\n", app->filepath[0] ? app->filepath : "(cena nova, sem nome)",
        app->modified ? " (com mudanças não salvas)" : "");
    const char* tab = app->ws_active >= 0 && app->ws_active < app->ws.count ? app->ws.tabs[app->ws_active].name : "?";
    ADD("- **Aba**: %s (tipo %d)\n", tab, app->workspace);
    ADD("- **Modo**: %s", mode_name(app->mode));
    if (app->mode != MODE_OBJECT && app->edit_object >= 0 && app->edit_object < s->object_count)
        ADD(" (objeto \"%s\")", s->objects[app->edit_object].name);
    ADD("\n");
    if (s->active >= 0 && s->active < s->object_count) {
        const Object* o = &s->objects[s->active];
        ADD("- **Objeto ativo**: \"%s\" (%s)", o->name, object_type_name(o->type));
        if (o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].used) {
            const Mesh* m = &s->meshes[o->mesh];
            ADD(", %u vértices, %u faces, %u triângulos", m->vert_count, m->face_count, m->tri_count);
        }
        ADD("\n");
    } else {
        ADD("- **Objeto ativo**: nenhum\n");
    }
    uint64_t tris = 0, verts = 0;
    int meshes = 0, selected = 0;
    for (int i = 0; i < s->mesh_cap; i++)
        if (s->meshes[i].used) {
            meshes++;
            tris += s->meshes[i].tri_count;
            verts += s->meshes[i].vert_count;
        }
    for (int i = 0; i < s->object_count; i++) selected += s->objects[i].selected;
    ADD("- **Cena**: %d objetos (%d selecionados), %d malhas, %llu vértices, %llu triângulos, %d materiais\n",
        s->object_count, selected, meshes, (unsigned long long)verts, (unsigned long long)tris, s->material_count);
    ADD("- **Linha do tempo**: quadro %d de %d..%d, %.3g qps%s\n", s->frame_current, s->frame_start, s->frame_end, s->fps,
        app->playing ? ", tocando" : "");
    static const char* const engines[] = { "Ray Tracing", "Render X", "Tempo real" };
    int engine = s->render.engine;
    ADD("- **Render**: motor %s%s%s\n", engine >= 0 && engine < 3 ? engines[engine] : "?",
        app_render_running(app) ? ", renderizando agora" : "", app->anim_render ? ", animação (Ctrl+F12)" : "");
    const char* shading = viewport_shading_name(app->view.shading);
    ADD("- **Vista 3D**: %s%s\n", shading, app->view.modal != MODAL_NONE ? ", transformação em curso (G/R/S)" : "");
    const char* last = undo_label(app, 0);
    ADD("- **Desfazer**: passo %d de %d%s%s\n", app->undo_pos, app->undo_count - 1, last ? ", último: " : "", last ? last : "");
    int ww = 0, wh = 0;
    if (app->window) glfwGetWindowSize(app->window, &ww, &wh);
    ADD("- **Interface**: idioma %s, escala %.2f, janela %d x %d, %.0f FPS\n", i18n_language_code(app->prefs.language),
        app->ui_scale, ww, wh, app->fps);
#undef ADD
}

static bool report_save(const char* path, void* user) {
    App* app = user;
    char err[256] = "";
    return scene_save_file(&app->scene, &app->view, path, err, sizeof err);
}

void app_report_attach(App* app) {
    const VkPhysicalDeviceProperties* p = &app->vk.gpu_props;
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(app->vk.gpu, &mp);
    uint64_t vram = 0;
    for (uint32_t i = 0; i < mp.memoryHeapCount; i++)
        if (mp.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT && mp.memoryHeaps[i].size > vram)
            vram = mp.memoryHeaps[i].size;
    crash_set_gpu(p->deviceName, p->vendorID, p->driverVersion, p->apiVersion, vram);
    CrashHooks hooks = { report_state, report_save, app };
    crash_set_hooks(&hooks);
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(app->vk.gpu, NULL, &n, NULL);
    VkExtensionProperties* ext = n ? malloc(sizeof *ext * n) : NULL;
    if (ext && vkEnumerateDeviceExtensionProperties(app->vk.gpu, NULL, &n, ext) == VK_SUCCESS)
        for (uint32_t i = 0; i < n; i++)
            if (!strcmp(ext[i].extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)) g_has_budget = true;
    free(ext);
    // The main thread's watchdog (crashlog.h): a hang of 4 s goes to the log with the stack, one of 15 s to a report
    // kept on the computer (travadas/). TLENDER_WATCHDOG=0 turns it off.
    const char* wd = getenv("TLENDER_WATCHDOG");
    if (!wd || strcmp(wd, "0") != 0) {
        TlWatchdogConfig wc = { 0 };
#ifdef _WIN32
        wc.window = app->window ? glfwGetWin32Window(app->window) : NULL;
#endif
        if (tl_watchdog_start(&wc)) tl_log(TL_LOG_INFO, "vigia da thread principal ligado (4 s no log, 15 s em relatório)");
    }
}

// The VRAM (device-local heaps, VK_EXT_memory_budget) and the undo's size for the reports.
static void report_memory(App* app) {
    uint64_t used = 0, budget = 0;
    if (g_has_budget && app->vk.gpu) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT b;
        memset(&b, 0, sizeof b);
        b.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
        VkPhysicalDeviceMemoryProperties2 p;
        memset(&p, 0, sizeof p);
        p.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
        p.pNext = &b;
        vkGetPhysicalDeviceMemoryProperties2(app->vk.gpu, &p);
        for (uint32_t h = 0; h < p.memoryProperties.memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; h++)
            if (p.memoryProperties.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                used += b.heapUsage[h];
                budget += b.heapBudget[h];
            }
    }
    crash_set_app_memory(used, budget, app->undo_count, (uint64_t)app_undo_memory(app));
}

void app_report_tick(App* app) {
    tl_watchdog_beat(); // a frame: the main thread is alive
    static double next, next_log = 60.0;
    double now = glfwGetTime();
    if (now >= next) {
        crash_tick();
        report_memory(app);
        next = now + 1.0;
    }
    if (now >= next_log) { // the memory in the log: a minute after the start, then every 5 minutes
        char line[512];
        crash_memory_line(line, sizeof line);
        tl_log(TL_LOG_INFO, "memória: %s", line);
        next_log = now + 300.0;
    }
    // TLENDER_CRASH_TEST=<kind>: crashes after 2 s (tests of the reports in the app and the package). "imgui" breaks
    // ImGui for real (an End without a Begin).
    static int armed = -1;
    static const char* kind;
    if (armed < 0) {
        kind = getenv("TLENDER_CRASH_TEST");
        armed = kind && kind[0] ? 1 : 0;
    }
    if (armed == 1 && now > 2.0) {
        armed = 0;
        if (!strcmp(kind, "imgui")) igEnd();
        else crash_test(kind);
    }
}
