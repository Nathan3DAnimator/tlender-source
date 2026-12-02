// The Mocap tab on the PC (plan RG4): RGB MoCap's workflow on its own engine (mocap_session.h). The left column has
// the controls of its sidebar (AI motion model and its options, Motion Correction, Processing Resources, Reconstruct 3D,
// Apply Correction, Cancel); the right shows the video at the scene's frame with the trim (start and end), the job's
// progress and the console. The result goes into the scene as the "Humanoid52" armature RGB MoCap's FBX has
// (mocap_engine_scene.h): the 3D view beside the tab shows it. The Android build keeps the ONNX tab (ui_mocap.c).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "i18n.h"
#include "image.h"
#include "mocap_engine_scene.h"
#include "mocap_session.h"
#include "ui_mocap_people.h"
#include "platform.h"
#include "platform_files.h"
#include "ui.h"
#include "ui_mocap_rg4.h" // contacts timeline, face, export
#include "ui_mocap_engine_body.h" // "Boneco 3D"
#include "ui_mocap_engine_view.h"
#include "ui_mocap_progress.h" // the progress bar, turning the video
#include "mocap_rotate.h"
#include "ui_mocap_videos.h" // several videos: the list, the angles fused
#include "imagelib.h"
#include "kernel/kernel_svm_types.h"
#include "video_in.h"
#include "viewtex.h"

static const ImGuiWindowFlags AREA_WIN = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus;

static struct {
    bool ready;
    MocapSession ms;
    char source_tried[1100]; // "installation|home" the engine was opened from (reopened when Preferences change)
    double duration, fps;   // the video's
    int vw, vh;
    float trim0, trim1;     // seconds
    TlImage frame;
    int frame_k;
    int want_k, shown_k;    // the video's frame the scene asks for and the one shown (the smoke test's measure)
    unsigned img_rev;
    int applied_serial;
    int object;             // the armature the last result made (replaced by the next one)
    char object_name[64];
    bool console_open;
    char msg[512];
} g_me;

static void ensure(void) {
    if (g_me.ready) return;
    ms_init(&g_me.ms);
    g_me.frame_k = -1;
    g_me.object = -1;
    g_me.ready = true;
}

// The engine follows Preferences > AI > Mocap (the RGB MoCap installation and the engine folder): opened again when they
// change
static void engine_follow_prefs(App* app) {
    const char* src = app->prefs.mocap_source_dir;
    char key[sizeof g_me.source_tried];
    snprintf(key, sizeof key, "%s|%s", src, app->prefs.mocap_home_dir);
    if (!strcmp(key, g_me.source_tried) || ms_busy(&g_me.ms) || ui_mocap_engine_opening()) return;
    snprintf(g_me.source_tried, sizeof g_me.source_tried, "%s", key);
    if (!src[0] || !mocap_engine_is_install(src)) {
        g_me.ms.engine_ok = false;
        snprintf(g_me.ms.status, sizeof g_me.ms.status, "%s",
                 TR("Indique a instalação do RGB MoCap em Preferências > IA (a pasta com runtime\\python.exe e worker_boot.py)."));
        return;
    }
    // on a thread: mounting and checking run Python for seconds (ui_mocap_progress.c)
    ui_mocap_engine_open_async(&g_me.ms, src, app->prefs.mocap_home_dir[0] ? app->prefs.mocap_home_dir : NULL);
}

static void open_video(App* app, const char* path) {
    const VideoInfo* vi = video_info(path, VIDEO_MOVIE);
    if (!vi || vi->error[0] || vi->frame_count <= 0) {
        snprintf(g_me.msg, sizeof g_me.msg, TR("Não deu para abrir o vídeo: %s"), vi && vi->error[0] ? vi->error : path);
        return;
    }
    g_me.fps = vi->fps > 0 ? vi->fps : 30.0;
    g_me.duration = (double)vi->frame_count / g_me.fps;
    g_me.vw = vi->width, g_me.vh = vi->height;
    g_me.trim0 = 0, g_me.trim1 = (float)g_me.duration;
    g_me.frame_k = -1;
    g_me.msg[0] = 0;
    g_me.ms.start = 0, g_me.ms.end = g_me.duration;
    ms_set_rotation(&g_me.ms, path, 0); // a new video starts as the file shows it (mocap_rotate.h)
    ui_mocap_rotate_opened(app, &g_me.ms, vi);
    ui_mocap_videos_opened(app, path, g_me.duration, g_me.fps, g_me.vw, g_me.vh); // the video list
}

static void choose_video(App* app) {
    char paths[1][1024];
    int n = platform_file_dialog_multi(app->window, TR("Vídeos"), "mp4;mov;avi;mkv;webm;m4v;mts;m2ts", paths, 1);
    if (n > 0) open_video(app, paths[0]);
}

// --- The result in the scene --------------------------------------------------------------------------------------------
static void stem_of(const char* path, char* out, size_t cap) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    snprintf(out, cap, "%s", b);
    char* dot = strrchr(out, '.');
    if (dot) *dot = 0;
}

static const char* model_label(const char* key) {
    return !strcmp(key, "flowhmr") ? "FlowHMR" : !strcmp(key, "gvhmr") ? "GVHMR" : "ExMR";
}

// The tab's video as a movie of the scene's images (the Image Editor shows it beside the animation): the scene's first
// frame shows the trim's start, one video frame per scene frame (the result has the video's fps). Its index, -1.
static int video_image(App* app, bool open_editor) {
    MocapSession* ms = &g_me.ms;
    const char* path = ms_preview_video(ms);
    if (!path || !path[0]) return -1;
    Scene* s = &app->scene;
    int i = imagelib_open_media(s, path, IMAGE_COLORSPACE_SRGB);
    if (i < 0) {
        app_set_status(app, TR("Não deu para pôr o vídeo na lista de imagens: %s"), path);
        return -1;
    }
    if (imagelib_video_kind(&s->images[i]) == VIDEO_NONE) imagelib_set_source(s, i, IMAGE_SOURCE_MOVIE);
    SceneImage* im = &s->images[i];
    double fps = g_me.fps > 0 ? g_me.fps : 30.0;
    int n = (int)lround((double)(g_me.trim1 - g_me.trim0) * fps);
    im->user.start = s->frame_start > 0 ? s->frame_start : 1;
    im->user.offset = (int)lround((double)g_me.trim0 * fps);
    if (n > 0) im->user.frames = n;
    im->user.cyclic = false;
    im->user.auto_refresh = true;
    if (open_editor) {
        image_editor_show_path(app, im->path);
        app_set_status(app, TR("Vídeo do mocap no Image Editor: %s"), im->name);
    }
    return i;
}

static void result_to_scene(App* app) {
    MocapSession* ms = &g_me.ms;
    MocapRigMotion m;
    char err[512];
    if (!mocap_rig_motion_load(ms->project, ms->kind, &m, err, sizeof err)) {
        snprintf(g_me.msg, sizeof g_me.msg, "%s", err);
        return;
    }
    ui_mev_prepare(app, ms, &m); // "Ajustar à imagem" moves it; the camera preview keeps it
    Scene* s = &app->scene;
    // the previous result of this tab gives its place to the new one
    if (g_me.object >= 0 && g_me.object < s->object_count && !strcmp(s->objects[g_me.object].name, g_me.object_name)) {
        scene_select_only(s, g_me.object);
        ui_mocap_body_select_with(app, g_me.object); // its boneco goes with it
        app_delete_selected_objects(app);
    }
    char stem[256], name[64];
    stem_of(ms_preview_video(ms), stem, sizeof stem);
    snprintf(name, sizeof name, "Mocap %s %.24s", model_label(ms->set.model), stem);
    MocapRigSceneOptions o = { name, s->frame_start > 0 ? s->frame_start : 1, true, true };
    int obj = mocap_rig_motion_to_scene(s, &m, &o, err, sizeof err);
    mocap_rig_motion_free(&m);
    if (obj < 0) {
        snprintf(g_me.msg, sizeof g_me.msg, "%s", err);
        return;
    }
    g_me.object = obj;
    snprintf(g_me.object_name, sizeof g_me.object_name, "%s", s->objects[obj].name);
    ui_mocap_body_result(app, obj, ms->project, ms->kind, NULL, false); // the "Boneco 3D" child
    scene_select_only(s, obj);
    undo_push(app, N_("Mocap na cena"));
    app_evaluate(app);
    ui_mev_scene(app); // "Câmera na cena"
    video_image(app, false); // the video in the images' list, ready for the Image Editor
    app_set_status(app, TR("Mocap na cena: %s (%s)."), s->objects[obj].name, ms->kind);
}

// --- Video ---------------------------------------------------------------------------------------------------------------
static bool draw_tex(App* app, TlImage* img, float x, float y, float w, float h) {
    if (!img->texels || img->width <= 0) return false;
    int tw = 0, th = 0;
    VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, img, &tw, &th);
    if (!set) return false;
    ImTextureRef_c ref;
    ref._TexData = NULL;
    ref._TexID = (ImTextureID)(uintptr_t)set;
    ImDrawList_AddImage(igGetWindowDrawList(), ref, V2(x, y), V2(x + w, y + h), V2(0, 1), V2(1, 0), 0xFFFFFFFF);
    return true;
}

// The video's second at the scene's frame: the scene's first frame is the trim's start (as the result's keys)
static double video_time(const App* app) {
    const Scene* s = &app->scene;
    double fps = s->fps > 0 ? s->fps : 30.0;
    return g_me.trim0 + (double)(s->frame_current - (s->frame_start > 0 ? s->frame_start : 1)) / fps;
}

static void video_view(App* app, float w, float h) {
    MocapSession* ms = &g_me.ms;
    ImVec2_c p = igGetCursorScreenPos();
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), 0xFF1A1A1A, 0, 0);
    if (!ms->video[0] || g_me.vw <= 0) {
        const char* t = TR("Abra um vídeo (ou solte o arquivo aqui).");
        ImVec2_c ts = igCalcTextSize(t, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2(p.x + (w - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f), 0xFFAAAAAA, t, NULL);
        igDummy(V2(w, h));
        return;
    }
    double t = video_time(app);
    if (t < 0) t = 0;
    if (t > g_me.duration) t = g_me.duration;
    int k = (int)floor(t * g_me.fps + 1e-6);
    if (k != g_me.frame_k) {
        snprintf(g_me.frame.path, sizeof g_me.frame.path, "mocap-engine://frame");
        // the frames asked ahead while playing, a 720p preview copy of a large video (ui_mocap_progress.c)
        ui_mocap_preview_show(ms, k, &g_me.frame);
        if (ui_mocap_preview_shown(&g_me.frame) == k) g_me.frame_k = k;
    }
    // the overlays at the frame of the video shown (not ahead of it while a frame is still decoding)
    int shown = ui_mocap_preview_shown(&g_me.frame);
    g_me.want_k = k, g_me.shown_k = shown;
    double ts = shown >= 0 && shown != k ? (shown + 0.5) / g_me.fps : t;
    int fw, fh; // turned (mocap_rotate.h): the boxes and bones over it are in the turned video's pixels
    mrot_size(g_me.vw, g_me.vh, ms->rotation, &fw, &fh);
    float aspect = (float)fw / (float)fh, vw = w, vh = w / aspect;
    if (vh > h) vh = h, vw = h * aspect;
    float x = p.x + (w - vw) * 0.5f, y = p.y + (h - vh) * 0.5f;
    draw_tex(app, ui_mocap_rotate_frame(ms, &g_me.frame), x, y, vw, vh);
    ui_mocap_people_overlay(app, ms, x, y, vw, vh, ts); // the people's boxes, SAM 3.1's marks
    { // the bones and the tracking box (camera preview), at the shown frame
        const Scene* sc = &app->scene;
        int rf = sc->frame_current - (sc->frame_start > 0 ? sc->frame_start : 1);
        if (ts != t) rf = (int)floor((ts - g_me.trim0) * (sc->fps > 0 ? sc->fps : 30.0) + 1e-6);
        ui_mev_overlay_at(app, x, y, vw, vh, rf);
    }
    char lab[96];
    snprintf(lab, sizeof lab, "%.2f s", t);
    ImDrawList_AddText_Vec2(dl, V2(x + 6, y + 4), 0xFFFFFFFF, lab, NULL);
    igDummy(V2(w, h));
}

// --- The controls --------------------------------------------------------------------------------------------------------
static void help(const char* text) {
    if (igIsItemHovered(0)) igSetTooltip("%s", text);
}

static void model_options(MsSettings* s, bool busy) {
    igBeginDisabled(busy);
    static const char* models[] = { "ExMR", "FlowHMR", "GVHMR" };
    static const char* keys[] = { "exmr", "flowhmr", "gvhmr" };
    int cur = 0;
    for (int i = 0; i < 3; i++)
        if (!strcmp(s->model, keys[i])) cur = i;
    igSetNextItemWidth(-1);
    if (igCombo_Str_arr("##model", &cur, models, 3, 6)) snprintf(s->model, sizeof s->model, "%s", keys[cur]);
    help(TR("Modelo de IA que reconstrói o movimento. ExMR é o padrão do RGB MoCap: SMPL-X com dedos, câmera parada ou em movimento."));
    if (cur == 0) {
        int cam = s->exmr_moving ? 1 : 0;
        const char* cams[] = { TR("Câmera parada"), TR("Câmera em movimento") };
        igSetNextItemWidth(-1);
        if (igCombo_Str_arr("##exmr_cam", &cam, cams, 2, 4)) s->exmr_moving = cam == 1;
        igCheckbox(TR("Suavizar o movimento"), &s->exmr_smooth);
    } else if (cur == 1) {
        static const int ints[] = { 0, -1, 1, 2, 5, 10, 30 };
        const char* labels[] = { TR("Em movimento / não sei (automático)"), TR("Câmera parada"), TR("Todo quadro"), TR("A cada 2 quadros"),
                                 TR("A cada 5 quadros"), TR("A cada 10 quadros"), TR("A cada 30 quadros") };
        int at = 0;
        for (int i = 0; i < 7; i++)
            if (ints[i] == s->flow_interval) at = i;
        igSetNextItemWidth(-1);
        if (igCombo_Str_arr("##flow_cam", &at, labels, 7, 8)) s->flow_interval = ints[at];
        help(TR("Escolha câmera parada só se a câmera não se mexe nem dá zoom; os intervalos valem para a análise da câmera."));
        igCheckbox("Fast SAM", &s->flow_fast_sam);
        igCheckbox(TR("Refinar os dedos com o HaMeR"), &s->flow_hamer);
        help(TR("Dedos mais precisos com o HaMeR a cada quadro; mais lento e usa mais memória de vídeo."));
    }
    igEndDisabled();
}

static void correction_options(MsSettings* s, bool busy) {
    igBeginDisabled(busy);
    igCheckbox(TR("Corrigir contatos"), &s->correction);
    help(TR("Correção de contatos do RGB MoCap: tira o deslize dos pés (e das mãos). Desligada mostra o resultado sem correção."));
    igBeginDisabled(!s->correction);
    static const char* modes_k[] = { "flat", "multi_level" };
    const char* modes[] = { TR("Chão plano"), TR("Vários níveis") };
    int mode = s->multi_level ? 1 : 0;
    igSetNextItemWidth(-1);
    if (igCombo_Str_arr("##mode", &mode, modes, 2, 4)) s->multi_level = mode == 1;
    (void)modes_k;
    igCheckbox(TR("Pé"), &s->foot_lock);
    igSameLine(0, 12);
    igCheckbox(TR("Mão"), &s->hand_lock);
    static const char* presets_k[] = { "weak", "normal", "strong" };
    const char* presets[] = { TR("Fraca"), TR("Normal"), TR("Forte") };
    int pr = 1;
    for (int i = 0; i < 3; i++)
        if (!strcmp(s->preset, presets_k[i])) pr = i;
    igSetNextItemWidth(-1);
    if (igCombo_Str_arr("##preset", &pr, presets, 3, 4)) snprintf(s->preset, sizeof s->preset, "%s", presets_k[pr]);
    igCheckbox(TR("Altura do chão automática"), &s->auto_floor);
    igBeginDisabled(s->auto_floor);
    igSetNextItemWidth(-1);
    igDragFloat("##floor", &s->floor, 0.01f, -100.0f, 100.0f, TR("Chão %.3f m"), 0);
    igEndDisabled();
    igSetNextItemWidth(-1);
    igDragFloat("##pelvis", &s->pelvis_offset, 0.005f, -0.25f, 0.25f, TR("Altura da pelve %+.3f m"), 0);
    igEndDisabled();
    igEndDisabled();
}

static void resources(MsSettings* s, bool busy) {
    igBeginDisabled(busy);
    const char* modes[] = { TR("Memória: automático"), TR("Pouca memória") };
    int m = s->low_memory ? 1 : 0;
    igSetNextItemWidth(-1);
    if (igCombo_Str_arr("##res", &m, modes, 2, 4)) s->low_memory = m == 1;
    help(TR("Automático usa o caminho rápido quando a memória deixa e cai para o de pouca memória quando falta."));
    igCheckbox(TR("Segurança de recursos"), &s->resource_safety);
    help(TR("Para o trabalho antes de faltar RAM e limita a memória de vídeo do PyTorch."));
    igEndDisabled();
}

static void sidebar(App* app, float sc) {
    MocapSession* ms = &g_me.ms;
    bool busy = ms_busy(ms) || ui_mocap_videos_busy();
    if (!ms->engine_ok) {
        igTextWrapped("%s", ms->status[0] ? ms->status : TR("O motor de mocap não está pronto."));
        if (igButton(TR("Preferências > IA..."), V2(-1, 0))) ui_prefs_open_ai(app);
        igSeparator();
    }
    igBeginDisabled(busy);
    if (igButton(TR("Abrir vídeo..."), V2(-1, 0))) choose_video(app);
    igEndDisabled();
    igBeginDisabled(!ms->video[0]);
    if (igButton(TR("Ver o vídeo no Image Editor"), V2(-1, 0))) video_image(app, true);
    igEndDisabled();
    help(TR("Mostra o vídeo num Image Editor, seguindo a timeline (o primeiro quadro da cena é o início do corte): para comparar no polimento."));
    // the result onto a character: the Retarget editor with the result as the source (RG7)
    if (g_me.object >= 0 && g_me.object < app->scene.object_count && !strcmp(app->scene.objects[g_me.object].name, g_me.object_name)) {
        if (igButton(TR("Passar para um personagem (Retarget)..."), V2(-1, 0))) {
            ui_retarget_window_open(app, g_me.object, -1);
            ui_mocap_rg4_face_to_retarget(app, &g_me.ms); // the tracked face goes along (the window's Face part)
        }
        help(TR("Abre o Retarget com este resultado como origem: escolha o personagem de destino, confira a prévia e asse."));
    }
    // Root motion: on (the body travels as in the video) or in place (the travel on the floor out); the results in
    // the scene are put again at once (mocap_engine_scene.h)
    {
        const char* modes[] = { TR("Root motion: ligado"), TR("Root motion: no lugar") };
        int rm = mocap_rig_root_mode() == MOCAP_ROOT_IN_PLACE ? 1 : 0;
        igBeginDisabled(busy);
        igSetNextItemWidth(-1);
        if (igCombo_Str_arr("##root_motion", &rm, modes, 2, 4)) {
            mocap_rig_set_root_mode(rm ? MOCAP_ROOT_IN_PLACE : MOCAP_ROOT_ON);
            bool group = ui_mocap_videos_count() >= 2 && ui_mocap_videos_compose(app, ms);
            if (!group && g_me.object >= 0 && g_me.object < app->scene.object_count &&
                !strcmp(app->scene.objects[g_me.object].name, g_me.object_name) && ms->project[0] && ms->result_ready)
                result_to_scene(app);
        }
        igEndDisabled();
        help(TR("Ligado: o corpo anda pelo mundo como no vídeo. No lugar: tira o deslocamento no chão (fica o balanço, os "
                "giros, a altura e os pulos), para ciclos de jogo. Vale para a armature, o boneco 3D e o Exportar da aba "
                "(FBX e BVH)."));
    }
    ui_mocap_videos_panel(app, ms, sc); // several videos: new person / another angle
    igSeparatorText(TR("Modelo de movimento"));
    model_options(&ms->set, busy);
    ui_mocap_people_panel(app, ms, g_me.trim0, g_me.trim1, sc); // Find person and the list (ui_mocap_people.c)
    igSeparatorText(TR("Correção de movimento"));
    correction_options(&ms->set, busy);
    igBeginDisabled(busy || !ms->project[0] || !ms->set.correction || !ms->engine_ok);
    if (igButton(TR("Aplicar correção"), V2(-1, 0))) ms_apply_correction(ms);
    igEndDisabled();
    help(TR("Refaz só a correção de contatos com os ajustes de agora (sem rodar a IA de novo)."));
    ui_mocap_rg4_sidebar(app, ms, sc); // Contatos, Rosto
    ui_mev_sidebar(app, ms, busy); // "Ajustar à imagem" and the camera preview
    ui_mocap_body_sidebar(app, ms, busy); // "Boneco 3D"
    igSeparatorText(TR("Recursos"));
    resources(&ms->set, busy);
    igSpacing();
    if (busy) {
        if (igButton(TR("Cancelar"), V2(-1, 28 * sc))) ms_cancel(ms), ui_mocap_videos_cancel(ms);
    } else {
        igBeginDisabled(!ms->engine_ok || !ms->video[0] || ui_mocap_rg4_busy());
        if (igButton(TR("Reconstruir 3D"), V2(-1, 28 * sc)) && !ui_mocap_videos_reconstruct(app, ms)) { // 2+ videos: the list
            ms_set_video(ms, ms->video, g_me.trim0, g_me.trim1);
            ms_reconstruct(ms);
        }
        igEndDisabled();
    }
}

static void trim_bar(App* app, float sc) {
    MocapSession* ms = &g_me.ms;
    if (!ms->video[0]) return;
    bool busy = ms_busy(ms);
    igBeginDisabled(busy);
    float half = (igGetContentRegionAvail().x - 8 * sc) * 0.5f;
    igSetNextItemWidth(half);
    if (igDragFloat("##t0", &g_me.trim0, 0.02f, 0.0f, g_me.trim1 - 0.1f, TR("Início %.2f s"), 0)) g_me.frame_k = -1;
    igSameLine(0, 8 * sc);
    igSetNextItemWidth(half);
    igDragFloat("##t1", &g_me.trim1, 0.02f, g_me.trim0 + 0.1f, (float)g_me.duration, TR("Fim %.2f s"), 0);
    igEndDisabled();
    (void)app;
}

static void job_status(float sc) {
    MocapSession* ms = &g_me.ms;
    if (ms_busy(ms)) {
        // the progress is drawn above the video
    } else if (ms->status[0]) {
        ImVec4_c col = ms->state == MS_FAILED ? (ImVec4_c){ 1, 0.45f, 0.4f, 1 } : (ImVec4_c){ 0.7f, 0.9f, 0.7f, 1 };
        igTextColored(col, "%s", ms->status);
    }
    if (g_me.msg[0]) igTextColored((ImVec4_c){ 1, 0.7f, 0.4f, 1 }, "%s", g_me.msg);
    if (ms->console[0] && igCollapsingHeader_TreeNodeFlags(TR("Console"), 0)) {
        igBeginChild_Str("##console", V2(0, 140 * sc), ImGuiChildFlags_Borders, 0);
        igTextUnformatted(ms->console, NULL);
        if (ms_busy(ms)) igSetScrollHereY(1.0f);
        igEndChild();
    }
}

void ui_draw_mocap_engine(App* app, float x, float y, float w, float h) {
    ensure();
    engine_follow_prefs(app);
    if (!ui_area_begin(TR("Mocap"), "mocap_engine", x, y, w, h, AREA_WIN)) {
        ui_area_end();
        return;
    }
    float sc = app->ui_scale;
    ui_area_header(app, TR("Mocap"));
    igSameLine(0, 12 * sc);
    igTextDisabled("%s", TR("motor: RGB MoCap"));
    igSameLine(0, 12 * sc);
    ui_mocap_rg4_file_menu(app, &g_me.ms); // Arquivo > Exportar...
    igSeparator();
    float side = 300 * sc;
    if (side > w * 0.45f) side = w * 0.45f;
    igBeginChild_Str("##me_side", V2(side, 0), ImGuiChildFlags_None, 0);
    sidebar(app, sc);
    igEndChild();
    igSameLine(0, 8 * sc);
    igBeginChild_Str("##me_main", V2(0, 0), ImGuiChildFlags_None, 0);
    float avail = igGetContentRegionAvail().x;
    // while it works, the progress first: always in sight, right from the click (ui_mocap_progress.c)
    if (ms_busy(&g_me.ms)) ui_mocap_progress_draw(app, &g_me.ms, sc);
    float vh = igGetContentRegionAvail().y - 100 * sc - ui_mocap_rg4_timeline_height(sc) - ui_mocap_rotate_height(sc) - ui_mocap_videos_strip_height(sc);
    if (vh < 120 * sc) vh = 120 * sc;
    ui_mocap_videos_strip(app, &g_me.ms, avail, sc); // the videos' thumbnails (two or more)
    video_view(app, avail, vh);
    trim_bar(app, sc);
    ui_mocap_rotate_bar(app, &g_me.ms, sc); // turning the video
    ui_mocap_rg4_timeline(app, &g_me.ms, avail, sc, &g_me.trim0, &g_me.trim1, g_me.duration);
    job_status(sc);
    igEndChild();
    ui_area_end();
}

// Every redraw: the queue moves on; a new result goes into the scene.
void ui_mocap_engine_tick(App* app) {
    if (!g_me.ready) return;
    ui_mocap_engine_open_poll(&g_me.ms, false); // the engine opened on its thread
    ms_poll(&g_me.ms);
    if (ui_mocap_videos_tick(app, &g_me.ms)) g_me.applied_serial = g_me.ms.result_serial; // the list's run puts its own
    else if (g_me.ms.result_ready && g_me.ms.result_serial != g_me.applied_serial) {
        g_me.applied_serial = g_me.ms.result_serial;
        if (!ui_mocap_people_result(app, &g_me.ms)) result_to_scene(app); // several people: one armature per take
    }
    ui_mocap_rg4_tick(app, &g_me.ms);
    ui_mocap_progress_tick(app, &g_me.ms); // the same bar as a background task (status bar)
    ui_mocap_rotate_tick(app, &g_me.ms);
}

// Videos dropped on the window while the tab is shown
bool ui_mocap_engine_drop(App* app, int count, const char** paths) {
    if (app->workspace != WS_MOCAP || count <= 0) return false;
    ensure();
    return ui_mocap_videos_drop(app, &g_me.ms, count, paths); // every video joins the list, the first is shown
}

// The tab's state in words (the smoke test's log)
void ui_mocap_engine_describe(char* out, size_t cap) {
    ensure();
    static const char* const st[] = { "parado", "rodando", "pronto", "falhou", "cancelado" };
    snprintf(out, cap, "motor %s, modelo %s, vídeo %s, girado %d, estado %s, projeto %s", g_me.ms.engine_ok ? "ok" : "não", g_me.ms.set.model,
             g_me.ms.video[0] ? "sim" : "não", g_me.ms.rotation, st[g_me.ms.state], g_me.ms.project[0] ? g_me.ms.project : "-");
}

// No video: the session forgets it with its project, people and result (the files on disk stay); the tab is as new
void ui_mocap_engine_close_video(App* app) {
    ensure();
    MocapSession* ms = &g_me.ms;
    if (ms_busy(ms)) ms_cancel(ms);
    ms_set_video(ms, "", 0, 0); // the project, the result and the people go with it
    ms->original[0] = 0, ms->rotation = 0;
    ms->state = MS_IDLE;
    ms->status[0] = ms->console[0] = ms->stage[0] = 0;
    ms->current = ms->total = 0;
    ms->fit_state = 0, ms->fit_note[0] = 0;
    g_me.duration = g_me.fps = 0;
    g_me.vw = g_me.vh = 0;
    g_me.trim0 = g_me.trim1 = 0;
    g_me.frame_k = g_me.want_k = g_me.shown_k = -1;
    g_me.applied_serial = ms->result_serial;
    g_me.msg[0] = 0;
    (void)app;
}

int ui_mocap_engine_video_to_image_editor(App* app) {
    ensure();
    return video_image(app, true);
}

void ui_mocap_engine_file_changed(App* app, const char* path) {
    ensure();
    ui_mocap_engine_close_video(app);
    ui_mocap_videos_file_changed(app, &g_me.ms, path); // that file's list (a new one: empty), its video shown
    g_me.object = -1, g_me.object_name[0] = 0; // the armature was in the scene that left
}

void ui_mocap_engine_file_saved(App* app, const char* path) {
    ensure();
    ui_mocap_videos_file_saved(app, &g_me.ms, path);
}

// The smoke test and the tests drive it as a user would
void ui_mocap_engine_open_video(App* app, const char* path) {
    ensure();
    open_video(app, path);
}
struct MocapSession* ui_mocap_engine_session(void) {
    ensure();
    ui_mocap_engine_open_poll(&g_me.ms, true); // the smoke tests: the engine as it ends opening
    return &g_me.ms;
}
void ui_mocap_engine_get_trim(float* start, float* end) {
    ensure();
    *start = g_me.trim0, *end = g_me.trim1;
}
void ui_mocap_engine_set_trim(float start, float end) {
    ensure();
    g_me.trim0 = start < 0 ? 0 : start;
    g_me.trim1 = end > 0 && end <= (float)g_me.duration ? end : (float)g_me.duration;
}
bool ui_mocap_engine_reconstruct(void) {
    ensure();
    ms_set_video(&g_me.ms, g_me.ms.video, g_me.trim0, g_me.trim1);
    return ms_reconstruct(&g_me.ms);
}
int ui_mocap_engine_object(void) { return g_me.ready ? g_me.object : -1; }
// The preview's frame the scene asks for and the one shown, as the last drawing left them (the smoke test)
void ui_mocap_engine_preview_frames(int* wanted, int* shown) {
    *wanted = g_me.ready ? g_me.want_k : -1;
    *shown = g_me.ready ? g_me.shown_k : -1;
}
