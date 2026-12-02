// Tlender: a Blender-inspired 3D editor (C + Vulkan + cimgui).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>
#include <cimgui_impl.h>

#include "cli.h"
#include "app.h"
#include "anim.h"
#include "node_preview.h"
#include "app_sculpt.h"
#include "app_sim.h"
#include "app_simnodes.h"
#include "app_geonodes.h"
#include "app_crowd.h"
#include "app_tracking.h"
#include "app_video.h"
#include "app_retopo.h"
#include "app_texpaint.h"
#include "clipboard.h"
#include "texlib.h"
#include "texgraph.h"
#include "texpaint.h"
#include "ui.h"
#include "app_merge.h"
#include "app_assets.h"
#include "rt_engine.h"
#include "app_audio.h"
#include "audio.h"
#include "icons.h"
#include "gpencil_timeline.h"
#include "i18n.h"
#include "platform.h"
#include "platform_files.h"
#include "app_report.h"
#include "crashlog.h"
#include "app_animtl.h"
#include "app_playcache.h"
#include "app_update.h"
#include "app_mcp.h"
#include "intro.h"
#include "render_tables.h"
#include "tasks.h"
#include "io_realscan.h"
#include "material_instance.h"
#include "scene_eval.h"
#include "modifier_eval.h"

static void glfw_error(int code, const char* message) {
    fprintf(stderr, "[GLFW] erro %d: %s\n", code, message);
}

static void check_vk_result(VkResult r) {
    vk_check(r, "ImGui Vulkan backend");
}

// The window's close button goes through the "save changes?" prompt.
static void on_window_close(GLFWwindow* window) {
    App* app = glfwGetWindowUserPointer(window);
    glfwSetWindowShouldClose(window, GLFW_FALSE);
    if (app) app_request(app, PENDING_QUIT);
}

// Files dropped from Windows (Explorer): the Asset Browser under the mouse imports them, a 3D viewport applies them.
static void on_file_drop(GLFWwindow* window, int count, const char** paths) {
    App* app = glfwGetWindowUserPointer(window);
    double mx = 0, my = 0;
    glfwGetCursorPos(window, &mx, &my);
    if (!app) return;
    if (ui_bugreport_drop(app, count, paths)) return; // images for an open bug report
    if (ui_bvh_drop(app, count, paths)) return;       // .bvh clips, only with the optional pose tools on
#ifndef __ANDROID__
    if (ui_mocap_engine_drop(app, count, paths)) return; // a video on the Mocap tab (RG4: RGB MoCap's engine)
#endif
#ifdef __ANDROID__
    if (ui_mocap_drop(app, count, paths)) return;     // videos on the Mocap tab (MC11)
#endif
    // sound files go into the sequencer at the playhead (the strips after one another); the rest to the assets
    const char* other[64];
    int n_other = 0;
    double at = app->scene.frame_current;
    for (int i = 0; i < count; i++) {
        if (app_audio_is_sound_file(paths[i])) {
            audio_sound_release(audio_sound_load_now(paths[i])); // its length known: the next one goes after it
            int k = app_audio_add_sound(app, paths[i], 1, at);
            if (k >= 0) at = seq_strip_right(&app->scene.seq->strips[k]);
        } else if (n_other < 64) {
            other[n_other++] = paths[i];
        }
    }
    if (n_other) app_assets_os_drop(app, n_other, other, (float)mx, (float)my);
}

static bool file_exists(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

// One frame on screen from ImGui's draw data: the skinning, the 3D viewports, then the UI. The main loop and the busy
// pump (app_busy.c) draw through here.
static double g_pp_ms[8]; // app_frame_present's parts (TLENDER_FRAME_LOG)
// The main loop's ticks (TLENDER_FRAME_LOG): the time of each one, the ones that take time listed once a second
#define TICK_MAX 48
static double g_tick_ms[TICK_MAX];
static const char* g_tick_name[TICK_MAX];
static int g_tick_i;
#define TICK_TIMED(name, call) { double tk_t_ = tl_time_seconds(); call if (g_tick_i < TICK_MAX) { g_tick_name[g_tick_i] = name; g_tick_ms[g_tick_i++] += (tl_time_seconds() - tk_t_) * 1000.0; } }
#define PP_MARK(i) do { double pp_now_ = tl_time_seconds(); g_pp_ms[i] += (pp_now_ - pp_t) * 1000.0; pp_t = pp_now_; } while (0)
void app_frame_present(App* app) {
    double pp_t = tl_time_seconds();
    ImDrawData* draw_data = igGetDrawData();
    VkCommandBuffer cmd = vkctx_begin_frame(&app->vk);
    PP_MARK(0);
    if (cmd) {
        renderer_collect_garbage(&app->renderer, &app->vk);
        EditOverlay edit = app_edit_overlay(app);
        // What the views need this frame: CPU copies for textured views, edge lines of the selected meshes (their
        // edges shown) or of all (X-ray, wireframes)
        bool textured = false;
        int lines = 0;
        bool editing = app->mode == MODE_EDIT && app->edit_object >= 0;
        for (int i = 0; i < TL_MAX_VIEW3D; i++) {
            if (!app->area3d[i].used) continue;
            const View3D* v = app_area_view(app, i);
            textured |= (v->shading == VP_SOLID && solid_color_textured(v->solid_color)) || v->shading == VP_MATERIAL;
            OverlayVis vis = overlay_visibility(&v->ov, &v->shade, v->show_grid, v->show_bones, v->shading, v->xray, editing);
            if (shading_xray(&v->shade, v->shading, v->xray) || vis.wireframe) lines |= RENDERER_LINES_ALL;
            if (vis.sel_wire) lines |= RENDERER_LINES_SELECTED;
        }
        // The deformed meshes skinned on the GPU before the views draw them
        bool painting = app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_VERTEX_PAINT; // the painted mesh: on the CPU
        renderer_skin(&app->renderer, &app->vk, cmd, &app->scene, painting ? app->edit_object : -1, textured, lines);
        PP_MARK(1);
        // Particles: their GPU steps (or the upload of CPU states), before the render pass
        part_render_prepare(app->renderer.particles, &app->vk, cmd, &app->scene);
        PP_MARK(7); // the particles' part (TLENDER_FRAME_LOG)
        // Mesh uploads (only what changed) into device memory, before the render pass
        renderer_prepare(&app->renderer, &app->vk, cmd, &app->scene, &edit, lines);
        PP_MARK(2);
        // Each shown view's passes (selection outline, Solid's effects, shadow map), floating ones too
        for (int i = 0; i < TL_MAX_VIEW3D; i++) {
            float ax, ay, aw, ah;
            if (!app->area3d[i].used || !app_area_rect(app, app->area3d[i].area_id, &ax, &ay, &aw, &ah)) continue;
            renderer_view_prepass(&app->renderer, &app->vk, cmd, &app->scene, app_area_view(app, i), i, &edit);
        }
        app_playblast_record(app, cmd); // the playblast's offscreen view of this frame (playblast.c)
        PP_MARK(3);
        vkctx_begin_pass(&app->vk);
        // Every 3D viewport area of the workspace (each clips to its rectangle). Floating ones draw in ImGui's
        // order, from a callback in their window (ui_screen.c).
        for (int i = 0; i < TL_MAX_VIEW3D; i++) {
            if (!app->area3d[i].used || app_area_is_float(app, app->area3d[i].area_id)) continue;
            const View3D* v = app_area_view(app, i);
            float ax, ay, aw, ah;
            if (!app_area_rect(app, app->area3d[i].area_id, &ax, &ay, &aw, &ah)) continue;
            ViewImage img = app_view_image(app, i);
            renderer_draw(&app->renderer, &app->vk, cmd, &app->scene, v, &edit, i, &img);
        }
        PP_MARK(4);
        ImGui_ImplVulkan_RenderDrawData(draw_data, cmd, VK_NULL_HANDLE);
        PP_MARK(5);
        vkctx_end_frame(&app->vk);
        PP_MARK(6);
    }
}

static int g_startup_frames; // the first frames presented, for startup_mark (TLENDER_STARTUP_PROFILE)

int main(int argc, char** argv) {
    // A window app (no console; the log goes to logs/tlender.log next to crashes/). The command line: the file to open
    // (a double click on a .tlend passes it) and --console, a console showing the log (or TLENDER_CONSOLE=1).
    argv = tl_utf8_argv(argc, argv);
    const char* open_file = NULL;
    bool console = getenv("TLENDER_CONSOLE") && strcmp(getenv("TLENDER_CONSOLE"), "0") != 0;
    // --realscan <tracking.json> [--save <file.tlend>]: a RealScan camera tracking (io_realscan.h); with --save it is
    // converted without a window and the program exits (the RealScan's "Exportar para o Tlender" calls this).
    const char* realscan_json = NULL;
    const char* realscan_save = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--console")) console = true;
        else if (!strcmp(argv[i], "--realscan") && i + 1 < argc) realscan_json = argv[++i];
        else if (!strcmp(argv[i], "--save") && i + 1 < argc) realscan_save = argv[++i];
        else if (!open_file && strncmp(argv[i], "--", 2) != 0) open_file = argv[i];
    }
    if (realscan_json && realscan_save) {
        if (console) tl_console_open();
        return realscan_convert_cli(realscan_json, realscan_save);
    }
    // --render, --queue, --export (cli.h): the work is done without a window and the program exits. The progress goes
    // to where the output was sent; started from a terminal with nothing redirected, to that terminal.
    if (cli_wanted(argc, argv)) {
#ifdef _WIN32 // a GUI program on Windows has no console of its own (Android has no command line: cli_wanted is false)
        if (console || _fileno(stdout) < 0) {
            if (tl_console_open()) {
                freopen("CONOUT$", "w", stdout);
                freopen("CONOUT$", "w", stderr);
            }
        }
#endif
        return cli_main(argc, argv);
    }
    if (realscan_json && !open_file) open_file = realscan_json;
    if (console) tl_console_open();
    app_report_install(); // crash reports and the log first: whatever goes wrong from here is reported
    startup_mark(NULL);
    intro_start(); // the mark forming on the desktop (its own thread) while the program loads
    render_tables_prefetch(); // the renderers' lookup tables while the GPU device is made (the first frame used them)
    static App app; // large (scene arrays): keep it off the stack
    memset(&app, 0, sizeof app);
    app.edit_object = -1;
    wpaint_brush_default(&app.brush);
    vpaint_brush_default(&app.vbrush);
    app.preview_samples = 1024;                      // Blender's viewport samples
    app.vgroup_weight = 1.0f;
    app.shade_angle = 30.0f;                         // Blender's Smooth by Angle
    app.curve_handles = 1;                           // Blender's overlay: handles of the selected points
    app.curve_normal_size = 0.1f;
    app.walk_speed = 2.5f;                           // Blender's Walk speed (m/s)
    app.walk_camera = -1;
    playblast_settings_default(&app.playblast);
    // Animation: playback, AnimGraph preview, onion skin and motion paths (Blender's defaults where it has them)
    app.play_speed = 1.0f;
    app.play_dir = 1;
    app.ag_live_object = -1;
    app.driver_active = -1;
    app.mod_hover = -1;
    app.weights_limit = 4;
    app.ag_editor_graph = -1;
    app.onion_before = app.onion_after = 2;
    app.onion_step = 2;
    app.onion_opacity = 0.6f;
    app.paths_before = app.paths_after = 0;
    app.mesh_pick_on = true; // the rig decides (Armature.mesh_pick); the animator can switch it off
    app.pick_hover_bone = -1;
    app_uv_defaults(&app);

    glfwSetErrorCallback(glfw_error);
    if (!glfwInit()) {
        fprintf(stderr, "[Tlender] Falha ao iniciar o GLFW.\n");
        intro_shutdown();
        return 1;
    }
    if (!glfwVulkanSupported()) {
        fprintf(stderr, "[Tlender] Vulkan não está disponível neste sistema.\n");
        glfwTerminate();
        intro_shutdown();
        return 1;
    }
    startup_mark("glfwInit");
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_MAXIMIZED, GLFW_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE); // shown with its first frame drawn (after the opening animation)
    app.window = glfwCreateWindow(1600, 900, "Tlender", NULL, NULL);
    if (!app.window) {
        glfwTerminate();
        intro_shutdown();
        return 1;
    }
    glfwSetWindowUserPointer(app.window, &app);
    startup_mark("janela");
    glfwSetWindowCloseCallback(app.window, on_window_close);
    glfwSetDropCallback(app.window, on_file_drop);

#ifdef NDEBUG
    bool validation = getenv("TLENDER_VALIDATION") != NULL;
#else
    bool validation = true;
#endif
    { // the window's anti-aliasing (Preferences > Viewport > Quality): its render pass takes the samples
        char pp[TL_PATH_MAX];
        int aa = prefs_default_path(pp, sizeof pp) ? prefs_peek_int(pp, "viewport_aa", 4) : 4;
        const char* env = getenv("TLENDER_MSAA"); // tests and comparisons: 1 turns it off
        if (env && *env) aa = atoi(env);
        vkctx_request_samples(aa);
    }
    if (!vkctx_init(&app.vk, app.window, validation)) {
        glfwDestroyWindow(app.window);
        glfwTerminate();
        intro_shutdown();
        return 1;
    }
    startup_mark("vkctx_init");
    startup_set_pump(true); // Mobile: touches answered while the rest starts (bug #138)
    renderer_init(&app.renderer, &app.vk);
    app_scenes_init(&app); // the embedded scenes' views release their GPU buffers through the renderer
    startup_mark("renderer_init");
    texpaint_image_provider_install(); // the texture sets' images ("texset:..." keys) come from the scene's projects
    texpaint_set_provider_scene(&app.scene);
    texgraph_live_install(&app.scene); // Texture Graph outputs used by Image Texture nodes ("texgraph:..." keys)
    texgraph_live_set_async(true);     // evaluated on a thread of their own: the viewport never waits for a graph
    app_render_init(&app);
    startup_mark("app_render_init");
    scene_init_default(&app.scene);
    world_ensure_tree(&app.scene.world, &app.scene.render); // Blender's default World tree
    startup_mark("cena padrao");
    app_report_attach(&app); // the GPU, the state and the emergency save in a crash report
    view3d_init(&app.view);
    app_prefs_init(&app); // userpref.ini: scale, theme, keymap, navigation, autosave
    startup_mark("preferencias");
    // Safe start (0.36): a mark written now and removed after the first seconds on screen. Found at start, the last run
    // closed while opening (0.35 closed on its first frame with a Retarget area in the saved interface): this one opens
    // with the factory tabs and checks for an update at once, so the fix can come. The smokes leave it alone.
    char start_mark[TL_PATH_MAX] = "";
    const char* smoke_env = getenv("TLENDER_SMOKE");
    if (!(smoke_env && smoke_env[0]) && prefs_dir(start_mark, sizeof start_mark)) {
        size_t l = strlen(start_mark);
        snprintf(start_mark + l, sizeof start_mark - l, "/abrindo.marca");
        FILE* mf = tl_fopen(start_mark, "rb");
        if (mf) {
            fclose(mf);
            app.safe_start = true;
            tl_log(TL_LOG_WARN, "a última abertura fechou nos primeiros segundos: abrindo com a interface de fábrica");
        }
        mf = tl_fopen(start_mark, "wb");
        if (mf) fclose(mf);
        else start_mark[0] = 0;
    } else start_mark[0] = 0;
    app_audio_init(&app);  // the sound output (WASAPI) and its mixer thread
    startup_mark("audio");
    app_update_init(&app); // app_state.ini, the update check (thread), the outbox of the reports
    app_mcp_init(&app);    // the MCP server for AI clients, when Preferences > AI turned it on (app_mcp.h)
    startup_mark("atualizador");
    app.vk.vsync = app.prefs.vsync;
    app_apply_skinning_prefs(&app);
    if (!app.vk.vsync) app.vk.swapchain_dirty = true; // V-Sync off: rebuilt with another present mode

    // Dear ImGui (through cimgui). Fonts scale with the style (FontScaleDpi), so one font serves every UI scale.
    float xscale = 1.0f, yscale = 1.0f;
    glfwGetWindowContentScale(app.window, &xscale, &yscale);
    app.dpi_scale = xscale > 0.5f ? xscale : 1.0f;
    app.ui_scale = app.dpi_scale * app.prefs.resolution_scale;
    igCreateContext(NULL);
    ImGuiIO* io = igGetIO_Nil();
    io->IniFilename = NULL;
    // Ctrl+Tab is Blender's mode switch (Pose / Weight Paint), not ImGui's window switcher.
    igGetCurrentContext()->ConfigNavWindowingKeyNext = 0;
    igGetCurrentContext()->ConfigNavWindowingKeyPrev = 0;
    // Number fields like Blender's: one click types a value; pressing and dragging past a few pixels changes it
    // (a click with a little hand shake still types). ImGui's drags start at half this threshold.
    io->ConfigDragClickToInputText = true;
    io->MouseDragThreshold = 10.0f;
    io->ConfigWindowsMoveFromTitleBarOnly = true; // windows (the floating editors) move by their title bar
#ifdef __ANDROID__
    const char* font = "/system/fonts/Roboto-Regular.ttf"; // every Android has it (Latin, accents)
#else
    const char* font = "C:\\Windows\\Fonts\\segoeui.ttf";
#endif
    if (platform_touch_screen()) {
        // a finger lands a few pixels apart on a double tap; a drag starts past the shim's own slop (glfw_android.c)
        io->MouseDoubleClickMaxDist = 24.0f * app.dpi_scale;
        io->MouseDoubleClickTime = 0.35f;
    }
    if (file_exists(font)) ImFontAtlas_AddFontFromFileTTF(io->Fonts, font, 15.0f, NULL, NULL);
    else ImFontAtlas_AddFontDefault(io->Fonts, NULL);
    startup_mark("imgui + fonte");
    ui_init(&app);
    if (app.safe_start) app_set_status(&app, "%s", TR("A última abertura fechou ao abrir: abri com as abas de fábrica (a sua interface continua salva)."));
    startup_mark("ui_init");

    ImGui_ImplGlfw_InitForVulkan(app.window, true);
    platform_input_hook(app.window); // after ImGui's own hook: touchpad, pinch and touch gestures
    ImGui_ImplVulkan_InitInfo init;
    memset(&init, 0, sizeof init);
    init.ApiVersion = VK_API_VERSION_1_2;
    init.Instance = app.vk.instance;
    init.PhysicalDevice = app.vk.gpu;
    init.Device = app.vk.device;
    init.QueueFamily = app.vk.queue_family;
    init.Queue = app.vk.queue;
    init.DescriptorPoolSize = 64; // fonts, icons, render images and the UV Editor backgrounds (viewtex)
    init.MinImageCount = 2;
    init.ImageCount = app.vk.image_count >= 2 ? app.vk.image_count : 2;
    init.PipelineInfoMain.RenderPass = app.vk.render_pass;
    init.PipelineInfoMain.Subpass = 0;
    init.PipelineInfoMain.MSAASamples = app.vk.samples > VK_SAMPLE_COUNT_1_BIT ? app.vk.samples : VK_SAMPLE_COUNT_1_BIT;
    init.CheckVkResultFn = check_vk_result;
    ImGui_ImplVulkan_Init(&init);
    startup_mark("imgui vulkan");

    undo_reset(&app);
    app_update_title(&app);
    if (open_file) {
        if (realscan_is_file(open_file)) app_import_format(&app, IO_FMT_REALSCAN, open_file, NULL, NULL, NULL, 0);
        else app_open_path(&app, open_file);
    }
    else if (app_state()->show_splash) ui_splash_open(&app); // Blender skips the splash when a file is opened
    startup_set_pump(false); // the main loop reads the events from here on
    printf("[Tlender] %s pronto.\n", TLENDER_VERSION);
    fflush(stdout);

    double frame_start = tl_time_seconds();
    // TLENDER_FRAME_LOG=<file>: once a second, the mean and worst frame times (ms) and the CPU part of the frame (up to
    // igRender), to measure the viewport with synthetic input.
    FILE* frame_log = getenv("TLENDER_FRAME_LOG") ? fopen(getenv("TLENDER_FRAME_LOG"), "w") : NULL;
    double log_t0 = frame_start, log_prev = frame_start, log_worst = 0.0, log_cpu = 0.0, log_eval = 0.0, log_present = 0.0;
    int log_frames = 0;
    double log_stage[SCENE_STAGE_COUNT] = { 0 };
    // Measuring a user's file without synthetic input (relatório #107): TLENDER_AUTOPLAY=<ws> switches to that
    // workspace kind (WS_*; -1 keeps it), enters Pose Mode when the active object is an armature and plays;
    // TLENDER_AUTOQUIT=<s> closes the app after that many seconds.
    double autoquit = getenv("TLENDER_AUTOQUIT") ? atof(getenv("TLENDER_AUTOQUIT")) : 0.0;
    if (getenv("TLENDER_AUTOPLAY")) {
        int ws = atoi(getenv("TLENDER_AUTOPLAY"));
        if (ws >= 0) app_set_workspace(&app, ws);
        int a = app.scene.active;
        if (!(getenv("TLENDER_AUTOPOSE") && atoi(getenv("TLENDER_AUTOPOSE")) == 0) && a >= 0 && a < app.scene.object_count &&
            app.scene.objects[a].type == OBJ_ARMATURE && app.mode == MODE_OBJECT)
            app_toggle_pose_mode(&app);
        app_toggle_play(&app);
    }
    // TLENDER_AUTOPLAYBLAST=<folder>: a playblast of the 3D view as it is shown, PNG frames into that folder (what a
    // viewport draws, checked without a screen capture), started on the third frame (the view has its size by then).
    // TLENDER_AUTOUNDO=<n> (relatórios #96/#97): n steps of a small edit (the active object moved, or the active bone
    // turned in Pose Mode), then n undos and n redos, each one's time in the log.
    if (getenv("TLENDER_AUTOUNDO")) {
        int n = atoi(getenv("TLENDER_AUTOUNDO"));
        Scene* s = &app.scene;
        double t0 = tl_time_seconds(), worst_push = 0.0, worst_undo = 0.0, worst_redo = 0.0;
        for (int k = 0; k < n; k++) {
            Armature* arm = app.mode == MODE_POSE && s->active >= 0 ? anim_object_armature(s, s->active) : NULL;
            if (arm && arm->active >= 0) arm->bones[arm->active].quat[1] += 0.01f;
            else if (s->active >= 0) s->objects[s->active].loc.x += 0.01f;
            app_evaluate(&app);
            double t = tl_time_seconds();
            undo_push(&app, "teste de desfazer");
            worst_push = fmax(worst_push, tl_time_seconds() - t);
        }
        double t1 = tl_time_seconds();
        for (int k = 0; k < n; k++) {
            double t = tl_time_seconds();
            app_undo(&app);
            worst_undo = fmax(worst_undo, tl_time_seconds() - t);
        }
        double t2 = tl_time_seconds();
        for (int k = 0; k < n; k++) {
            double t = tl_time_seconds();
            app_redo(&app);
            worst_redo = fmax(worst_redo, tl_time_seconds() - t);
        }
        double t3 = tl_time_seconds();
        tl_log(TL_LOG_INFO, "desfazer (%d passos): guardar %.1f ms (pior %.1f), desfazer %.1f ms (pior %.1f; restaurar %.1f, avaliar %.1f), refazer %.1f ms (pior %.1f)",
               n, (t1 - t0) * 1000.0 / n, worst_push * 1000.0, (t2 - t1) * 1000.0 / n, worst_undo * 1000.0, app.undo_ms_restore,
               app.undo_ms_eval, (t3 - t2) * 1000.0 / n, worst_redo * 1000.0);
    }
    const char* autoblast = getenv("TLENDER_AUTOPLAYBLAST");
    int autoblast_frames = 0;
    const double frame_start_log0 = frame_start;
    while (!app.quit_requested) {
        double cpu_start = tl_time_seconds();
        g_tick_i = 0;
        glfwPollEvents();
        int fbw = 0, fbh = 0;
        glfwGetFramebufferSize(app.window, &fbw, &fbh);
        if (fbw == 0 || fbh == 0 || glfwGetWindowAttrib(app.window, GLFW_ICONIFIED)) {
            glfwWaitEvents();
            continue;
        }
        if (app.scale_changed) app_apply_scale(&app); // new UI scale or theme from Preferences, between frames

        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        app_smoke_input(&app); // TLENDER_SMOKE: the mouse place a phase holds wins over the system cursor's
        igNewFrame();
        ui_input_new_frame(&app); // mouse delta after a number-drag warp, popups closed by any button

        float vx, vy, vw, vh;
        TICK_TIMED("ui_layout", ui_layout(&app, &vx, &vy, &vw, &vh);)
        view3d_set_rect(&app.view, vx, vy, vw, vh, io->DisplayFramebufferScale.x, io->DisplayFramebufferScale.y);
        if (app.view.camera_view) app_view_camera(&app); // follow camera edits (properties, G/R, lens)
        view3d_update(&app.view);
        TICK_TIMED("input_handle", input_handle(&app);)
        TICK_TIMED("app_playblast_tick", app_playblast_tick(&app);) // saves the frame drawn last time and moves to the next (playblast.c)
        TICK_TIMED("app_smoke_tick", app_smoke_tick(&app);) // TLENDER_SMOKE=1: the smoke test drives the app (app_smoke.c)
        TICK_TIMED("app_render_tick", app_render_tick(&app);) // GPU render batches run between UI frames on the same queue
        TICK_TIMED("app_seq_render_tick", app_seq_render_tick(&app);) // the sequencer's render (Ctrl+F12 of the edit): a frame per UI frame
        TICK_TIMED("app_render_refresh", app_render_refresh(&app);) // collects finished renders even with the render window hidden
        TICK_TIMED("app_comp_tick", app_comp_tick(&app);) // the compositing tree evaluated on its thread when it or the render changed
        TICK_TIMED("app_audio_tick", app_audio_tick(&app);) // the mixer follows the sequencer; playback, seeks and scrubbing with the timeline
        TICK_TIMED("app_anim_tick", app_anim_tick(&app);)
        TICK_TIMED("app_vcam_tick", app_vcam_tick(&app);) // the phone moves the camera filming (ui_vcam.c), on the frame just set
        TICK_TIMED("app_playcache_tick", app_playcache_tick(&app);) // I9: the rig's memo while playing; the play range filled while idle
        TICK_TIMED("app_animtl_tick", app_animtl_tick(&app);) // the pose library's previews rendered in the background (app_animtl.c)
        TICK_TIMED("app_weight_tasks_tick", app_weight_tasks_tick(&app);) // automatic weights finished in the background
        TICK_TIMED("app_track_bg_tick", app_track_bg_tick(&app);)     // motion tracking finished in the background (app_tracking.c)
        TICK_TIMED("app_tasks_tick", app_tasks_tick(&app);)        // progress of the background work (kernels, Render X prepass, denoiser)
        TICK_TIMED("app_kernels_prefetch_tick", app_kernels_prefetch_tick(&app);) // the open scene's GPU kernels asked for ahead of F12
        TICK_TIMED("app_scenes_tick", app_scenes_tick(&app);)           // the embedded scenes at this frame (scene_embed.h)
        TICK_TIMED("app_report_tick", app_report_tick(&app);)       // crash reports: the exception filter kept, TLENDER_CRASH_TEST
        TICK_TIMED("app_update_tick", app_update_tick(&app);)       // the update check and download, the uploads in the background
        TICK_TIMED("scene_sync_material_instances", scene_sync_material_instances(&app.scene);) // material instances follow their parents (material_instance.h)
        TICK_TIMED("app_mcp_tick", app_mcp_tick(&app);)          // an AI client's request answered (mcp.h), or a capture going on
        TICK_TIMED("app_assets_tick", app_assets_tick(&app);)       // asset thumbnails in the background, the project library, the packs written
        TICK_TIMED("app_texpaint_tick", app_texpaint_tick(&app);)     // the texset images catch up with the painting when a render needs them
        TICK_TIMED("app_rigperf_tick", app_rigperf_tick(&app);) // deformation frozen while dragging (when the animator asks)
        TICK_TIMED("app_video_tick", app_video_tick(&app);) // movies and image sequences follow the timeline (textures, camera backgrounds, image empties)
        TICK_TIMED("app_pipeline_tick", app_pipeline_tick(&app);) // the linked files watched (pipeline.h)
        TICK_TIMED("app_simnodes_tick", app_simnodes_tick(&app);) // simulation nodes: the tree and the objects in step (the live preview)
        TICK_TIMED("app_geonodes_tick", app_geonodes_tick(&app);) // geometry nodes: a group edited evaluates its modifiers again (M2f)
        TICK_TIMED("app_crowd_tick", app_crowd_tick(&app);)    // crowds: a change of the tree or of what they read shows at once (crowd.h)
        TICK_TIMED("app_sim_tick", app_sim_tick(&app);)   // simulations: held while objects move, the missing frames simulated a slice at a time
        TICK_TIMED("app_edit_each_frame", app_edit_each_frame(&app);) // a loop over the objects in Edit Mode left open (a return in its body) closes here
        double ev0 = tl_time_seconds();
        app_evaluate(&app);   // parents, poses and Armature modifiers, after this frame's edits
        log_eval += tl_time_seconds() - ev0;
        if (frame_log) {
            SceneEvalStats es = scene_eval_stats(&app.scene);
            for (int k = 0; k < SCENE_STAGE_COUNT; k++) log_stage[k] += es.stage_ms[k];
        }
        // the camera view follows the frame shown now (playback moved it in app_anim_tick, the camera markers may cut
        // to another camera, an animated camera moved): without this the view drew the previous frame's camera
        if (app.view.camera_view) app_view_camera(&app);
        view3d_update(&app.view);
        for (int i = 0; i < TL_MAX_VIEW3D; i++) { // the other views through the camera, as Blender's (each draws it)
            if (!app.area3d[i].used || i == app.active_view || !app.area3d[i].view.camera_view) continue;
            if (app_view_camera_into(&app, &app.area3d[i].view)) view3d_update(&app.area3d[i].view);
        }
        app_viewport_render_tick(&app); // after the view is final for this frame
        TICK_TIMED("ui_draw", ui_draw(&app);)
        if (app.eval_pending) { // the timeline was scrubbed during ui_draw: every mesh at the frame shown (app.h)
            double ev1 = tl_time_seconds();
            app_evaluate(&app);
            log_eval += tl_time_seconds() - ev1;
        }
        ui_touchbar_draw(&app); // the keys a touch screen lacks (Tab, G/R/S, undo, Shift held...), ui_touchbar.c
        input_touch_leftover(&app); // a two-finger drag over the panels scrolls them
        platform_text_input(io->WantTextInput); // Android's on-screen keyboard while a field is typed in
        ui_input_end_frame(&app); // number-drag cursor, OS cursor shapes, popups far from the mouse
        app_prefs_tick(&app);
        app.fps = io->Framerate;

        igRender();
        if (frame_log) log_cpu += tl_time_seconds() - cpu_start;
        double pr0 = tl_time_seconds();
        app_frame_present(&app);
        log_present += tl_time_seconds() - pr0;
        if (g_startup_frames < 3) { g_startup_frames++; startup_mark(g_startup_frames == 1 ? "1o quadro na tela" : "quadro seguinte"); }
        { // the safe start's mark goes once the program has been on screen for a while
            static int shown;
            if (start_mark[0] && ++shown == 180) {
                tl_remove_file(start_mark);
                start_mark[0] = 0;
            }
        }
        if (!glfwGetWindowAttrib(app.window, GLFW_VISIBLE)) {
            // Hidden until the opening animation has formed the mark (or was skipped): the frames go on meanwhile, so
            // the loading behind it (kernels, the file from the command line, the update check) never waits for it
            static double hidden_since = -1;
            if (hidden_since < 0) hidden_since = tl_time_seconds();
            if (intro_formed() || tl_time_seconds() - hidden_since > 12.0) { // then it fades out over the window
                glfwShowWindow(app.window);
                if (!glfwGetWindowAttrib(app.window, GLFW_MAXIMIZED)) glfwMaximizeWindow(app.window);
                glfwFocusWindow(app.window);
                startup_mark("janela visível (abertura terminada)");
            } else {
                tl_sleep_seconds(0.010); // no busy frames behind the animation
            }
        }
#ifdef __ANDROID__
        else intro_formed(); // the window is always visible: the animation over it fades once formed and the app runs
#endif
        ui_bugreport_after_present(&app); // the bug report's window capture, once the frame is on screen
        app_run_deferred(&app); // what a button asked to run between frames (with a progress bar)
        // Preferences > Viewport > Frame Rate: sleep out the rest of the frame (1 to 5000 FPS).
        if (app.prefs.fps_limit_on && app.prefs.fps_limit > 0) {
            double target = 1.0 / (double)app.prefs.fps_limit, now = tl_time_seconds();
            if (now - frame_start < target) tl_sleep_seconds(target - (now - frame_start));
            frame_start += target;
            now = tl_time_seconds();
            if (frame_start < now - target) frame_start = now; // fell behind: no burst to catch up
        }
        if (frame_log) {
            double now = tl_time_seconds();
            if (now - log_prev > log_worst) log_worst = now - log_prev;
            log_prev = now;
            log_frames++;
            if (now - log_t0 >= 1.0) {
                fprintf(frame_log, "%.1f s: %d quadros, média %.2f ms, pior %.2f ms, CPU %.2f ms\n", now - frame_start_log0,
                        log_frames, (now - log_t0) * 1000.0 / log_frames, log_worst * 1000.0, log_cpu * 1000.0 / log_frames);
                for (int e = 0; e < 8; e++) {
                    if (g_ui_dbg_ms[e] > 0.0) fprintf(frame_log, "    trecho %d: %.2f ms\n", e, g_ui_dbg_ms[e] / log_frames);
                    g_ui_dbg_ms[e] = 0.0;
                }
                for (int e = 0; e < ED_COUNT; e++) { // the editors that take time (per frame)
                    if (g_ui_area_ms[e] / log_frames >= 0.3)
                        fprintf(frame_log, "    %s: %.2f ms\n", editor_type_code(e), g_ui_area_ms[e] / log_frames);
                    g_ui_area_ms[e] = 0.0;
                }
                fprintf(frame_log, "    avaliar o quadro (tocar): %.2f ms, app_evaluate: %.2f ms, desenhar e apresentar: %.2f ms\n",
                        app.eval_ms_acc / log_frames, log_eval * 1000.0 / log_frames, log_present * 1000.0 / log_frames);
                app.eval_ms_acc = log_eval = log_present = 0.0;
                fprintf(frame_log, "    apresentar: esperar a GPU %.2f, skinning %.2f, enviar malhas %.2f, pré-passes %.2f, vistas %.2f, "
                                   "ImGui %.2f, enviar o quadro %.2f ms (das malhas, partículas %.2f); %u desenhos fora da vista pulados\n",
                        g_pp_ms[0] / log_frames, g_pp_ms[1] / log_frames, g_pp_ms[2] / log_frames + g_pp_ms[7] / log_frames,
                        g_pp_ms[3] / log_frames, g_pp_ms[4] / log_frames, g_pp_ms[5] / log_frames, g_pp_ms[6] / log_frames,
                        g_pp_ms[7] / log_frames, app.renderer.culled / (unsigned)log_frames);
                app.renderer.culled = 0;
                memset(g_pp_ms, 0, sizeof g_pp_ms);
                for (int k = 0; k < SCENE_STAGE_COUNT; k++) { // app_evaluate's stages (scene_eval.h)
                    if (log_stage[k] / log_frames >= 0.3) fprintf(frame_log, "    etapa %s: %.2f ms\n", scene_stage_name(k), log_stage[k] / log_frames);
                    log_stage[k] = 0.0;
                }
                { // the objects that cost the most (scene_eval.h's profiler) and the stack's fast paths
                    SceneProfItem items[24];
                    static uint32_t runs_before[2][1024];
                    int ni = scene_eval_profile_items(&app.scene, items, 24);
                    for (int k = 0; k < ni; k++) {
                        int ob = items[k].object, kind = items[k].kind ? 1 : 0;
                        if (ob < 0 || ob >= app.scene.object_count || ob >= 1024) continue;
                        uint32_t runs = items[k].runs - runs_before[kind][ob];
                        runs_before[kind][ob] = items[k].runs;
                        if (runs && items[k].last_ms >= 0.3f) // ran in this second
                            fprintf(frame_log, "    objeto %s (%s): %u vezes, último %.2f ms\n", app.scene.objects[ob].name,
                                    kind == SCENE_NODE_DEFORM ? "deformar" : "modificadores", runs, items[k].last_ms);
                    }
                    uint32_t sh, sb, sf;
                    mods_stencil_stats(&sh, &sb, &sf);
                    fprintf(frame_log, "    pilhas: stencil %u (feitos %u, falharam %u), solidify rápido %u\n", sh, sb, sf, mods_solidify_fast_hits());
                }
                for (int k = 0; k < TICK_MAX; k++) { // the main loop's ticks that take time
                    if (g_tick_name[k] && g_tick_ms[k] / log_frames >= 0.3) fprintf(frame_log, "    %s: %.2f ms\n", g_tick_name[k], g_tick_ms[k] / log_frames);
                    g_tick_ms[k] = 0.0;
                }
                fflush(frame_log);
                log_t0 = now;
                log_worst = log_cpu = 0.0;
                log_frames = 0;
            }
        }
        if (autoblast && ++autoblast_frames == 3) {
            snprintf(app.scene.render.out.filepath, sizeof app.scene.render.out.filepath, "%s\\blast_####", autoblast);
            app.playblast.format = PB_FORMAT_IMAGES;
            app.playblast.camera = false;
            app.playblast.open_after = false;
            app_playblast_start(&app);
        }
        if (autoquit > 0.0 && tl_time_seconds() - frame_start_log0 >= autoquit) app.quit_requested = true;
    }
    if (frame_log) fclose(frame_log);
    tl_watchdog_stop(); // the shutdown draws no frames: not a hang
#ifndef __ANDROID__
    glfwHideWindow(app.window); // the window goes at once: nothing of the shutdown below shows as a frozen window
#endif
    app_update_on_exit(&app); // app_state.ini; an update ready to install starts its installer (it waits for us)

    vkDeviceWaitIdle(app.vk.device);
    app_weight_tasks_cancel(&app);
    app_track_bg_cancel(&app);
    if (app.prefs_dirty && app.prefs_path[0]) prefs_save(&app.prefs, app.prefs_path);
    // A GPU kernel still compiling (the path tracers' or the Real-Time engine's shading modules, minutes in the driver
    // after an update) cannot be interrupted, and the device cannot be destroyed under it: leave without waiting. What
    // is worth keeping is written first (the modules already compiled are on disk since each one finished); the OS
    // frees the rest. Both are asked, so neither starts another kernel meanwhile.
    if (app.gpu_dev_ok) {
        bool pt_busy = gpu_device_pipelines_cancel(&app.gpu_dev);
        bool rt_busy = rt_device_pipelines_cancel(&app.gpu_dev);
        if (pt_busy || rt_busy) {
            tl_log(TL_LOG_INFO, "fechar: kernel compilando (%s%s), saída sem esperar o driver", pt_busy ? "path tracer " : "",
                   rt_busy ? "tempo real" : "");
            app_assets_flush(&app);
            tl_terminate_process(0);
        }
    }
    app_assets_shutdown(&app); // the asset packs written, the thumbnail jobs stopped
    app_comp_shutdown(&app);   // its thread and its texture
    app_audio_shutdown(&app);  // the sound thread and the decoded sounds
    app_render_shutdown(&app); // stops render threads; its texture needs the ImGui backend
    ui_seq_preview_free(&app); // the Sequencer's Preview texture
    node_preview_clear(); // the Shader Editors' preview jobs
    ui_bugreport_shutdown(&app); // its thumbnails (viewtex images)
    ui_update_shutdown(&app);    // the splash and the release notes images
    viewtex_release_imgui(&app.renderer.viewtex); // the UV Editor backgrounds are ImGui textures too
    ui_texpaint_release_imgui(&app); // and the shelf's thumbnails and the 2D view
    renderer_overlay_release_imgui(&app.renderer); // and the shading popovers' previews
    ImGui_ImplVulkan_Shutdown();
    icons_shutdown();
    ImGui_ImplGlfw_Shutdown();
    ui_input_shutdown();
    clipboard_free(); // the copy buffer file being written finishes
    app_video_shutdown(); // the decoder threads stop
    app_update_shutdown();
    app_mcp_shutdown(&app); // the AI's server stops listening
    texlib_shutdown(); // the shelf's thumbnails (a render may be running)
    igDestroyContext(NULL);
    for (int i = 0; i < app.scene.mesh_cap; i++)
        if (app.scene.meshes[i].used) renderer_release_mesh(&app.renderer, &app.vk, &app.scene.meshes[i]);
    app_mesh_pick_free(&app);
    gp_anim_clipboard_clear(); // the copied Grease Pencil keys' drawings
    scene_clear(&app.scene);
    app_playblast_shutdown(&app);
    app_animtl_free(&app);
    renderer_shutdown(&app.renderer, &app.vk); // frees every deferred buffer
    vkctx_shutdown(&app.vk);
    intro_shutdown();
    glfwDestroyWindow(app.window);
    glfwTerminate();
    return 0;
}
