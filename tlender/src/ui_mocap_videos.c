// The Mocap tab's video list (ui_mocap_videos.h, PC).
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "i18n.h"
#include "image.h"
#include "mocap_engine_scene.h"
#include "mocap_fuse.h"
#include "mocap_people.h"
#include "mocap_session.h"
#include "mocap_take.h"
#include "mocap_videos.h"
#include "platform.h"
#include "platform_files.h"
#include "ui.h"
#include "ui_mocap_videos.h"
#include "video_in.h"
#include "viewtex.h"

#define MVU_MAX_MADE 64

static struct {
    bool ready, loaded;
    MvList list;
    MvRun run;
    TlImage thumb[MV_MAX];   // by item id slot (thumb_id[i] says whose)
    int thumb_id[MV_MAX];
    int thumb_tries[MV_MAX];
    char made[MVU_MAX_MADE][64]; // the armatures the list put in the scene (replaced by the next compose)
    int nmade;
    char msg[512];
    char saved_home[1024];
    char file[1024]; // the .tlend the list belongs to ("": a file never saved, the list stays in memory)
} g_mv;

static void ensure(void) {
    if (g_mv.ready) return;
    mv_init(&g_mv.list);
    g_mv.ready = true;
}

// --- Saved next to the engine's projects, one list per .tlend -------------------------------------------------------------
// The file's key: FNV-1a of its path (separators and case as Windows sees them), so each scene has its videos and a new
// file starts with none.
static bool list_path(const MocapSession* ms, char* out, size_t cap) {
    if (!g_mv.file[0] || !ms->eng.home[0]) return false;
    uint64_t h = 1469598103934665603ull;
    for (const char* c = g_mv.file; *c; c++) {
        unsigned char ch = (unsigned char)(*c == '\\' ? '/' : *c);
        if (ch >= 'A' && ch <= 'Z') ch = (unsigned char)(ch - 'A' + 'a');
        h = (h ^ ch) * 1099511628211ull;
    }
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/tlender_videos", ms->eng.home);
    tl_make_dirs(dir);
    snprintf(out, cap, "%s/%016llx.json", dir, (unsigned long long)h);
    return true;
}
static void save(const MocapSession* ms) {
    if (!ms->engine_ok) return;
    char p[1100], err[256];
    if (list_path(ms, p, sizeof p)) mv_save(&g_mv.list, p, err, sizeof err);
}
static MvSessionHooks hooks(App* app);
static void load_once(App* app, MocapSession* ms) {
    if (g_mv.loaded || !ms->engine_ok || !ms->eng.home[0]) return;
    g_mv.loaded = true;
    if (g_mv.list.count) return; // something was opened before the engine was ready
    char p[1100], err[256];
    if (!list_path(ms, p, sizeof p)) return;
    int64_t sz, mt;
    if (!tl_file_info(p, &sz, &mt)) return;
    MvList l;
    if (!mv_load(&l, p, err, sizeof err) || l.count <= 0) return;
    // the videos still on disk
    for (int i = l.count - 1; i >= 0; i--)
        if (!tl_file_info(l.items[i].path, &sz, &mt)) mv_remove(&l, i);
    g_mv.list = l;
    // the file's video shown again, as it was when saved
    int a = g_mv.list.active;
    if (app && a >= 0 && a < g_mv.list.count && !ms_busy(ms)) {
        g_mv.list.active = -1;
        MvSessionHooks h = hooks(app);
        mv_activate(&g_mv.list, ms, a, &h);
    }
}

// --- The session's hooks ---------------------------------------------------------------------------------------------
static void hook_open(void* user, const char* path) { ui_mocap_engine_open_video((App*)user, path); }
static void hook_trim(void* user, float s, float e) {
    (void)user;
    ui_mocap_engine_set_trim(s, e);
}
static MvSessionHooks hooks(App* app) {
    MvSessionHooks h = { hook_open, hook_trim, app };
    return h;
}

void ui_mocap_videos_opened(App* app, const char* path, double duration, double fps, int width, int height) {
    ensure();
    int i = mv_add(&g_mv.list, path, duration, fps, width, height);
    if (i < 0) {
        snprintf(g_mv.msg, sizeof g_mv.msg, TR("A lista aceita até %d vídeos."), MV_MAX);
        return;
    }
    g_mv.list.active = i;
    MocapSession* ms = ui_mocap_engine_session();
    save(ms);
    (void)app;
}

void ui_mocap_videos_activate(App* app, MocapSession* ms, int index) {
    ensure();
    if (index == g_mv.list.active || ms_busy(ms) || index < 0 || index >= g_mv.list.count) return;
    float t0, t1;
    ui_mocap_engine_get_trim(&t0, &t1);
    mv_store_active(&g_mv.list, ms, t0, t1);
    MvSessionHooks h = hooks(app);
    mv_activate(&g_mv.list, ms, index, &h);
    save(ms);
}

// --- Thumbnails -------------------------------------------------------------------------------------------------------
static TlImage* thumb_of(const MvItem* it) {
    int slot = -1;
    for (int i = 0; i < MV_MAX; i++)
        if (g_mv.thumb_id[i] == it->id) slot = i;
    if (slot < 0) // a free slot (or the one of a video no longer in the list)
        for (int i = 0; i < MV_MAX && slot < 0; i++) {
            bool used = g_mv.thumb_id[i] && mv_find_id(&g_mv.list, g_mv.thumb_id[i]) >= 0;
            if (!used) {
                slot = i;
                free(g_mv.thumb[i].texels);
                memset(&g_mv.thumb[i], 0, sizeof g_mv.thumb[i]);
                g_mv.thumb_id[i] = it->id, g_mv.thumb_tries[i] = 0;
            }
        }
    if (slot < 0) return NULL;
    TlImage* t = &g_mv.thumb[slot];
    if (!t->texels && g_mv.thumb_tries[slot] < 8) {
        g_mv.thumb_tries[slot]++;
        TlImage big;
        memset(&big, 0, sizeof big);
        snprintf(big.path, sizeof big.path, "mocap-videos://grab");
        int frame = it->fps > 0 ? (int)(it->trim0 * it->fps) + 1 : 1;
        if (video_in_show_within(it->path, VIDEO_MOVIE, frame, 0.3, &big) && big.texels && big.width > 0) {
            int tw = 160, th = (int)lround(160.0 * big.height / big.width);
            if (th < 1) th = 1;
            if (th > 320) th = 320;
            t->texels = malloc(sizeof(uint32_t) * (size_t)tw * th);
            if (t->texels) {
                for (int y = 0; y < th; y++)
                    for (int x = 0; x < tw; x++)
                        t->texels[(size_t)y * tw + x] = big.texels[(size_t)(y * big.height / th) * big.width + (size_t)(x * big.width / tw)];
                t->width = tw, t->height = th;
                snprintf(t->path, sizeof t->path, "mocap-videos://thumb/%d", it->id);
                t->revision++;
            }
        }
        free(big.texels), free(big.raw), free(big.opaque);
    }
    return t->texels ? t : NULL;
}

static void draw_thumb(App* app, const MvItem* it, float w, float h, bool active, bool angle) {
    ImVec2_c p = igGetCursorScreenPos();
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), 0xFF202020, 0, 0);
    TlImage* t = thumb_of(it);
    int tw = 0, th = 0;
    VkDescriptorSet set = t ? viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, t, &tw, &th) : NULL;
    if (set && tw > 0 && th > 0) {
        float s = fminf(w / (float)tw, h / (float)th), dw = (float)tw * s, dh = (float)th * s;
        float x = p.x + (w - dw) * 0.5f, y = p.y + (h - dh) * 0.5f;
        ImTextureRef_c ref;
        ref._TexData = NULL;
        ref._TexID = (ImTextureID)(uintptr_t)set;
        ImDrawList_AddImage(dl, ref, V2(x, y), V2(x + dw, y + dh), V2(0, 1), V2(1, 0), 0xFFFFFFFF);
    }
    ImU32 col = active ? 0xFFFFFFFF : angle ? 0xFF40B0FF : 0xFF808080;
    ImDrawList_AddRect(dl, p, V2(p.x + w, p.y + h), col, 0, active ? 3.0f : 1.0f, 0);
    igDummy(V2(w, h));
}

// --- The panel --------------------------------------------------------------------------------------------------------
static void help(const char* text) {
    if (igIsItemHovered(0)) igSetTooltip("%s", text);
}

static const char* method_name(int m) {
    switch (m) {
    case MOCAP_SYNC_AUDIO: return TR("pelo som");
    case MOCAP_SYNC_IMAGE: return TR("pelo brilho");
    case MOCAP_SYNC_MOTION: return TR("pelo movimento");
    case MOCAP_SYNC_MANUAL: return TR("à mão");
    default: return TR("ainda não medido");
    }
}

static void add_videos(App* app, MocapSession* ms) {
    char paths[MV_MAX][1024];
    int n = platform_file_dialog_multi(app->window, TR("Vídeos"), "mp4;mov;avi;mkv;webm;m4v;mts;m2ts", paths, MV_MAX);
    const char* ptr[MV_MAX];
    for (int i = 0; i < n; i++) ptr[i] = paths[i];
    if (n > 0) ui_mocap_videos_drop(app, ms, n, ptr);
}

static void role_combo(App* app, MocapSession* ms, int i, bool busy) {
    MvList* l = &g_mv.list;
    MvItem* it = &l->items[i];
    char cur[300];
    mv_role_label(l, i, cur, sizeof cur);
    igSetNextItemWidth(-(igGetFrameHeight() + igGetStyle()->ItemSpacing.x)); // the trash button beside it
    igBeginDisabled(busy);
    if (igBeginCombo("##role", cur, 0)) {
        if (igSelectable_Bool(TR("Pessoa nova"), it->role == MV_ROLE_PERSON, 0, V2(0, 0))) {
            mv_set_role(l, i, MV_ROLE_PERSON, -1);
            save(ms);
        }
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Reconstruído sozinho: vira a armature dele, lado a lado com os outros vídeos."));
        for (int j = 0; j < l->count; j++) {
            if (j == i || mv_reference(l, j) == i) continue;
            char name[256], lab[320];
            mv_file_name(l->items[j].path, name, sizeof name);
            if (it->content == MV_CONTENT_FACE) snprintf(lab, sizeof lab, TR("Rosto de: %s"), name);
            else snprintf(lab, sizeof lab, TR("Outro ângulo de: %s"), name);
            igPushID_Int(j);
            bool sel = it->role == MV_ROLE_ANGLE && mv_reference(l, i) == mv_reference(l, j);
            if (igSelectable_Bool(lab, sel, 0, V2(0, 0))) {
                mv_set_role(l, i, MV_ROLE_ANGLE, j);
                save(ms);
            }
            if (igIsItemHovered(0))
                igSetTooltip("%s", it->content == MV_CONTENT_FACE ? TR("O rosto deste vídeo vai para o corpo dele, sincronizado pelo som (ou pelo atraso à mão).")
                                                                  : TR("A mesma cena filmada de outra câmera: sincronizado e fundido com ele (a melhor vista de cada parte do corpo)."));
            igPopID();
        }
        igEndCombo();
    }
    igEndDisabled();
    (void)app;
}

// What the video is for: "Corpo e rosto", "Só corpo", "Só rosto"
static void content_combo(App* app, MocapSession* ms, int i, bool busy) {
    MvItem* it = &g_mv.list.items[i];
    static const char* const tips[MV_CONTENT_COUNT] = {
        N_("O corpo e o rosto deste vídeo."),
        N_("Só o corpo: o rosto deste vídeo não é usado (o rosto vem de outro vídeo do grupo, se houver)."),
        N_("Só o rosto (uma câmera perto do rosto): não reconstrói o corpo; o rosto vai para o corpo do vídeo do grupo, "
           "sincronizado pelo som."),
    };
    igSetNextItemWidth(-1);
    igBeginDisabled(busy);
    if (igBeginCombo("##content", TR(mv_content_name(it->content)), 0)) {
        for (int c = 0; c < MV_CONTENT_COUNT; c++) {
            if (igSelectable_Bool(TR(mv_content_name(c)), it->content == c, 0, V2(0, 0))) ui_mocap_videos_set_content(app, ms, i, c);
            if (igIsItemHovered(0)) igSetTooltip("%s", TR(tips[c]));
        }
        igEndCombo();
    }
    if (igIsItemHovered(0)) igSetTooltip("%s", TR(tips[it->content]));
    igEndDisabled();
}

static void delay_row(MocapSession* ms, MvItem* it, bool busy, float sc) {
    float off = (float)it->offset;
    igBeginDisabled(busy);
    igSetNextItemWidth(-60 * sc);
    if (igDragFloat("##delay", &off, 0.002f, -600.0f, 600.0f, TR("Atraso %+.3f s"), 0)) {
        it->offset = off, it->offset_manual = true, it->synced = true, it->sync_method = MOCAP_SYNC_MANUAL;
        save(ms);
    }
    char tip[300];
    snprintf(tip, sizeof tip, "%s (%s)",
             TR("Quanto este vídeo começa depois da referência, em segundos (negativo: antes). Achado sozinho pelo som, pelo movimento ou pelo brilho; arraste para ajustar à mão."),
             method_name(it->sync_method));
    help(tip);
    igSameLine(0, 4 * sc);
    igBeginDisabled(!it->offset_manual);
    if (igButton(TR("Auto"), V2(-1, 0))) {
        it->offset_manual = false, it->synced = false;
        save(ms);
    }
    help(TR("Volta a achar o atraso sozinho na próxima fusão."));
    igEndDisabled();
    igEndDisabled();
}

void ui_mocap_videos_panel(App* app, MocapSession* ms, float sc) {
    ensure();
    load_once(app, ms);
    MvList* l = &g_mv.list;
    bool busy = ms_busy(ms) || mv_run_active(&g_mv.run);
    igSeparatorText(TR("Vídeos"));
    igBeginDisabled(busy);
    if (igButton(TR("Adicionar vídeos..."), V2(-1, 0))) add_videos(app, ms);
    help(TR("Vários vídeos: de pessoas diferentes (lado a lado na cena) ou outros ângulos da mesma cena (fundidos). Também dá para soltar vários na janela."));
    igEndDisabled();
    int remove = -1;
    for (int i = 0; i < l->count; i++) {
        MvItem* it = &l->items[i];
        igPushID_Int(it->id);
        bool active = i == l->active;
        float tw = 64 * sc, th = 40 * sc;
        if (it->height > it->width) tw = 30 * sc;
        ImVec2_c start = igGetCursorScreenPos();
        igBeginGroup();
        draw_thumb(app, it, tw, th, active, it->role == MV_ROLE_ANGLE);
        igEndGroup();
        if (igIsItemClicked(0)) ui_mocap_videos_activate(app, ms, i);
        igSameLine(0, 6 * sc);
        igBeginGroup();
        char name[256];
        mv_file_name(it->path, name, sizeof name);
        int secs = (int)lround(it->duration);
        if (active) igTextColored((ImVec4_c){ 1, 1, 1, 1 }, "%.40s", name);
        else igText("%.40s", name);
        igSameLine(0, 6 * sc);
        igTextDisabled("%d:%02d", secs / 60, secs % 60);
        if (it->ntakes > 0) {
            igSameLine(0, 6 * sc);
            igTextColored((ImVec4_c){ 0.6f, 0.9f, 0.6f, 1 }, it->ntakes == 1 ? "%s" : "%s (%d)", TR("reconstruído"), it->ntakes);
        }
        role_combo(app, ms, i, busy);
        igSameLine(0, -1);
        igBeginDisabled(busy);
        if (ui_icon_button("##mv_remove", ICON_TRASH, false, TR("Remover o vídeo da lista (os resultados ficam no disco)."))) remove = i;
        igEndDisabled();
        content_combo(app, ms, i, busy);
        if (it->role == MV_ROLE_ANGLE) delay_row(ms, it, busy, sc);
        igEndGroup();
        (void)start;
        // a right click on the row: the same, from a menu
        if (igBeginPopupContextItem("##mv_row", ImGuiPopupFlags_MouseButtonRight)) {
            if (igMenuItem_Bool(TR("Mostrar este vídeo"), NULL, false, !busy && !active)) ui_mocap_videos_activate(app, ms, i);
            if (igMenuItem_Bool(TR("Remover da lista"), NULL, false, !busy)) remove = i;
            igEndPopup();
        }
        igPopID();
        igSpacing();
    }
    if (remove >= 0) ui_mocap_videos_remove(app, ms, remove);
    if (l->count >= 1) {
        igBeginDisabled(busy);
        if (ui_button(TR("Limpar a lista"), ICON_TRASH, -1)) ui_mocap_videos_clear(app, ms);
        help(TR("Tira todos os vídeos da lista e o vídeo da aba (os resultados ficam no disco; as armatures na cena ficam)."));
        igEndDisabled();
    }
    if (l->count >= 2) {
        int refs[MV_MAX], ng = mv_groups(l, refs, MV_MAX);
        igTextDisabled(ng == 1 ? TR("%d vídeos: 1 grupo") : TR("%d vídeos: %d grupos (lado a lado na cena)"), l->count, ng);
        bool any = false;
        for (int i = 0; i < l->count; i++) any |= l->items[i].ntakes > 0;
        igBeginDisabled(busy || !any);
        if (igButton(TR("Pôr na cena de novo"), V2(-1, 0))) ui_mocap_videos_compose(app, ms);
        help(TR("Refaz a fusão e a cena com os atrasos de agora, sem rodar a IA de novo."));
        igEndDisabled();
    }
    if (mv_run_active(&g_mv.run)) igTextWrapped("%s", g_mv.run.message);
    if (g_mv.msg[0]) igTextColored((ImVec4_c){ 1, 0.75f, 0.45f, 1 }, "%s", g_mv.msg);
}

float ui_mocap_videos_strip_height(float sc) {
    ensure();
    return g_mv.list.count >= 2 ? 52 * sc : 0;
}

void ui_mocap_videos_strip(App* app, MocapSession* ms, float w, float sc) {
    ensure();
    MvList* l = &g_mv.list;
    if (l->count < 2) return;
    float h = 44 * sc;
    igBeginChild_Str("##mv_strip", V2(w, h + 8 * sc), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    for (int i = 0; i < l->count; i++) {
        MvItem* it = &l->items[i];
        igPushID_Int(it->id);
        float tw = it->height > it->width ? h * 0.5625f : h * 1.7778f;
        draw_thumb(app, it, tw, h, i == l->active, it->role == MV_ROLE_ANGLE);
        if (igIsItemClicked(0)) ui_mocap_videos_activate(app, ms, i);
        if (igIsItemHovered(0)) {
            char name[256], role[300];
            mv_file_name(it->path, name, sizeof name);
            mv_role_label(l, i, role, sizeof role);
            igSetTooltip("%s\n%s", name, role);
        }
        igSameLine(0, 4 * sc);
        igPopID();
    }
    igEndChild();
}

int ui_mocap_videos_count(void) {
    ensure();
    return g_mv.list.count;
}

bool ui_mocap_videos_set_role(App* app, int index, bool angle, int of) {
    ensure();
    bool ok = mv_set_role(&g_mv.list, index, angle ? MV_ROLE_ANGLE : MV_ROLE_PERSON, of);
    save(ui_mocap_engine_session());
    (void)app;
    return ok;
}

bool ui_mocap_videos_face_source(const MocapSession* ms, char* project, size_t cap, double* delay, char* name, size_t ncap) {
    (void)ms;
    project[0] = 0, *delay = 0;
    if (name && ncap) name[0] = 0;
    if (!g_mv.ready) return false;
    MvList* l = &g_mv.list;
    if (l->count < 2 || l->active < 0) {
        // one video "Só corpo": no face
        if (l->count == 1 && l->items[0].content == MV_CONTENT_BODY) return true;
        return false;
    }
    int src = mv_face_source(l, l->active);
    if (src < 0) return true; // the group has no face
    MvItem* it = &l->items[src];
    if (src == l->active && it->content == MV_CONTENT_BOTH) return false;
    if (it->ntakes <= 0) return true; // not run yet
    snprintf(project, cap, "%s", it->takes[0].project);
    int ref = mv_reference(l, src);
    const MvItem* r = &l->items[ref];
    *delay = src == ref ? 0.0 : it->offset - (r->ntakes > 0 ? r->takes[0].start : 0.0);
    if (name && ncap) mv_file_name(it->path, name, ncap);
    return true;
}

bool ui_mocap_videos_set_content(App* app, MocapSession* ms, int index, int content) {
    (void)app;
    ensure();
    if (index < 0 || index >= g_mv.list.count) return false;
    MvItem* it = &g_mv.list.items[index];
    bool face_before = it->content == MV_CONTENT_FACE;
    if (!mv_set_content(&g_mv.list, index, (MvContent)content)) return false;
    if (face_before != (it->content == MV_CONTENT_FACE)) {
        it->ntakes = 0; // a body run and a face run are not the same result: run it again
        if (!it->offset_manual) it->synced = false;
    }
    save(ms);
    return true;
}

void ui_mocap_videos_set_offset(int index, double offset) {
    ensure();
    if (index < 0 || index >= g_mv.list.count) return;
    MvItem* it = &g_mv.list.items[index];
    it->offset = offset, it->offset_manual = it->synced = true, it->sync_method = MOCAP_SYNC_MANUAL;
}

void ui_mocap_videos_remove(App* app, MocapSession* ms, int index) {
    ensure();
    if (ms_busy(ms) || index < 0 || index >= g_mv.list.count) return;
    bool was_active = index == g_mv.list.active;
    mv_remove(&g_mv.list, index);
    if (was_active && g_mv.list.active >= 0) {
        int a = g_mv.list.active;
        g_mv.list.active = -1;
        MvSessionHooks h = hooks(app);
        mv_activate(&g_mv.list, ms, a, &h);
    } else if (!g_mv.list.count) ui_mocap_engine_close_video(app); // the last one out: the tab shows no video
    save(ms);
}

static void drop_thumbs(void) {
    for (int i = 0; i < MV_MAX; i++) {
        free(g_mv.thumb[i].texels);
        memset(&g_mv.thumb[i], 0, sizeof g_mv.thumb[i]);
        g_mv.thumb_id[i] = 0, g_mv.thumb_tries[i] = 0;
    }
}

void ui_mocap_videos_clear(App* app, MocapSession* ms) {
    ensure();
    if (ms_busy(ms) || mv_run_active(&g_mv.run)) return;
    mv_init(&g_mv.list);
    drop_thumbs();
    g_mv.msg[0] = 0;
    ui_mocap_engine_close_video(app);
    save(ms);
}

void ui_mocap_videos_file_changed(App* app, MocapSession* ms, const char* path) {
    ensure();
    if (mv_run_active(&g_mv.run)) mv_run_cancel(&g_mv.run, ms);
    mv_init(&g_mv.list);
    drop_thumbs();
    g_mv.nmade = 0; // the armatures it made were in the scene that left
    g_mv.msg[0] = 0;
    snprintf(g_mv.file, sizeof g_mv.file, "%s", path ? path : "");
    g_mv.loaded = false; // that file's list is read when the engine is ready (load_once)
    load_once(app, ms);
}

void ui_mocap_videos_file_saved(App* app, MocapSession* ms, const char* path) {
    ensure();
    (void)app;
    snprintf(g_mv.file, sizeof g_mv.file, "%s", path ? path : "");
    g_mv.loaded = true; // the list in memory is this file's now
    save(ms);
}

bool ui_mocap_videos_drop(App* app, MocapSession* ms, int count, const char** paths) {
    ensure();
    if (ms_busy(ms) || mv_run_active(&g_mv.run)) return false;
    int first = -1, added = 0;
    for (int i = 0; i < count; i++) {
        if (!video_path_is_movie(paths[i])) continue;
        const VideoInfo* vi = video_info(paths[i], VIDEO_MOVIE);
        if (!vi || vi->error[0] || vi->frame_count <= 0) continue;
        double fps = vi->fps > 0 ? vi->fps : 30.0;
        int k = mv_add(&g_mv.list, paths[i], vi->frame_count / fps, fps, vi->width, vi->height);
        if (k < 0) break;
        if (first < 0) first = k;
        added++;
    }
    if (first < 0) return false;
    // the first one dropped is shown (the tab opens it: the session's video, its duration)
    g_mv.list.active = -1;
    MvSessionHooks h = hooks(app);
    mv_activate(&g_mv.list, ms, first, &h);
    save(ms);
    if (added > 1) app_set_status(app, TR("%d vídeos na lista do Mocap: marque em cada um se é uma pessoa nova ou outro ângulo."), added);
    return true;
}

// --- The run --------------------------------------------------------------------------------------------------------
bool ui_mocap_videos_busy(void) { return g_mv.ready && mv_run_active(&g_mv.run); }

bool ui_mocap_videos_reconstruct(App* app, MocapSession* ms) {
    ensure();
    if (g_mv.list.count < 2) return false;
    float t0, t1;
    ui_mocap_engine_get_trim(&t0, &t1);
    mv_store_active(&g_mv.list, ms, t0, t1);
    MvSessionHooks h = hooks(app);
    g_mv.msg[0] = 0;
    if (!mv_run_start(&g_mv.list, ms, &g_mv.run, &h)) snprintf(g_mv.msg, sizeof g_mv.msg, "%s", g_mv.run.message);
    return true;
}

void ui_mocap_videos_cancel(MocapSession* ms) {
    ensure();
    mv_run_cancel(&g_mv.run, ms);
}

bool ui_mocap_videos_tick(App* app, MocapSession* ms) {
    if (!g_mv.ready || !mv_run_active(&g_mv.run)) return false;
    MvSessionHooks h = hooks(app);
    int r = mv_run_poll(&g_mv.list, ms, &g_mv.run, &h);
    if (r == 0) {
        save(ms);
        ui_mocap_videos_compose(app, ms);
    } else if (r < 0) {
        snprintf(g_mv.msg, sizeof g_mv.msg, "%s", g_mv.run.message);
        save(ms);
    }
    return true; // while the list runs, its results are the list's
}

// --- The scene --------------------------------------------------------------------------------------------------------
static int object_named(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (!strcmp(s->objects[i].name, name)) return i;
    return -1;
}

static void stem_of(const char* path, char* out, size_t cap) {
    mv_file_name(path, out, cap);
    char* dot = strrchr(out, '.');
    if (dot) *dot = 0;
}

typedef struct MvuTake {
    MocapRigMotion m;
    bool loaded;
    float* obs;
    int w, h;
} MvuTake;

static bool load_take(MocapSession* ms, const MvItem* it, int t, MvuTake* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    const MvTake* k = &it->takes[t];
    if (!mocap_rig_motion_load(k->project, it->kind, &out->m, err, cap)) return false;
    out->loaded = true;
    if (k->placed) { // RGB MoCap's shared scene of the video's people
        float R[9] = { k->transform[0], k->transform[1], k->transform[2], k->transform[4], k->transform[5],
                       k->transform[6], k->transform[8], k->transform[9], k->transform[10] };
        float tt[3] = { k->transform[3], k->transform[7], k->transform[11] };
        mfu_motion_transform(&out->m, R, tt);
    }
    if (ms->set.fit_image) {
        char e2[256];
        mfu_apply_fit(k->project, it->kind, &out->m, ms->set.fit_hfov, !k->placed, e2, sizeof e2);
    }
    out->obs = mfu_view_load_2d(k->project, out->m.frames, &out->w, &out->h, err, cap);
    return true;
}
static void free_take(MvuTake* t) {
    if (t->loaded) mocap_rig_motion_free(&t->m);
    free(t->obs);
    memset(t, 0, sizeof *t);
}

// The angle's delay against the reference (seconds of their clips): measured when not given
static void sync_angle(MvItem* ref, const MvuTake* rt, int rk, MvItem* it, const MvuTake* at, int ak) {
    if (it->synced || it->offset_manual || !rt->obs || !at->obs) return;
    char luma0[1100], luma1[1100], msg[256];
    snprintf(luma0, sizeof luma0, "%s/input.mp4", ref->takes[rk].project);
    snprintf(luma1, sizeof luma1, "%s/input.mp4", it->takes[ak].project);
    MfuSyncView sv[2] = { { rt->obs, rt->m.frames, rt->m.fps, ref->path, ref->trim0 + ref->takes[rk].start, luma0 },
                          { at->obs, at->m.frames, at->m.fps, it->path, it->trim0 + it->takes[ak].start, luma1 } };
    double off[2];
    float conf[2];
    int meth[2];
    if (mfu_sync(sv, 2, off, conf, meth, msg, sizeof msg)) {
        it->offset = off[1] - it->takes[ak].start + ref->takes[rk].start; // between the videos' clips
        it->synced = true, it->sync_conf = conf[1], it->sync_method = meth[1];
    }
}

// A face-only video's delay against its group's reference: by the sound (it has no body 2D), else the brightness
static void sync_face(MvItem* ref, const MvuTake* rt, MvItem* it) {
    if (it->synced || it->offset_manual || it->ntakes <= 0 || ref->ntakes <= 0 || !rt->loaded) return;
    char luma0[1100], luma1[1100], msg[256];
    snprintf(luma0, sizeof luma0, "%s/input.mp4", ref->takes[0].project);
    snprintf(luma1, sizeof luma1, "%s/input.mp4", it->takes[0].project);
    double fps = it->fps > 1 ? it->fps : 30.0;
    float t1 = it->trim1 > it->trim0 ? it->trim1 : (float)it->duration;
    int frames = (int)lround((t1 - it->trim0) * fps);
    if (frames < 2) return;
    MfuSyncView sv[2] = { { rt->obs, rt->m.frames, rt->m.fps, ref->path, ref->trim0 + ref->takes[0].start, luma0 },
                          { NULL, frames, fps, it->path, it->trim0, luma1 } };
    double off[2];
    float conf[2];
    int meth[2];
    if (mfu_sync(sv, 2, off, conf, meth, msg, sizeof msg)) {
        it->offset = off[1] + ref->takes[0].start; // between the videos' clips
        it->synced = true, it->sync_conf = conf[1], it->sync_method = meth[1];
    }
}

static int add_to_scene(App* app, MocapRigMotion* m, const char* name, int frame_start, bool first, int* end_frame) {
    Scene* s = &app->scene;
    MocapRigSceneOptions o = { name, frame_start, first, first };
    char err[512];
    int obj = mocap_rig_motion_to_scene(s, m, &o, err, sizeof err);
    if (obj < 0) {
        snprintf(g_mv.msg, sizeof g_mv.msg, "%s", err);
        return -1;
    }
    if (g_mv.nmade < MVU_MAX_MADE) snprintf(g_mv.made[g_mv.nmade++], sizeof g_mv.made[0], "%s", s->objects[obj].name);
    int e = frame_start + m->frames - 1;
    if (e > *end_frame) *end_frame = e;
    return obj;
}

// The group's slot in the scene: its first motion's root at (slot * 1.5 m, its height, 0)
static void shift_for_slot(MocapRigMotion* m, int slot, float shift[3], bool have) {
    if (!have) {
        const float* W = m->world; // frame 0, bone 0
        shift[0] = slot * 1.5f - W[3], shift[1] = 0, shift[2] = -W[11];
    }
    float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    mfu_motion_transform(m, I, shift);
}

bool ui_mocap_videos_compose(App* app, MocapSession* ms) {
    ensure();
    MvList* l = &g_mv.list;
    Scene* s = &app->scene;
    // the list's earlier armatures give their place
    for (int i = 0; i < g_mv.nmade; i++) {
        int o = object_named(s, g_mv.made[i]);
        if (o >= 0) {
            scene_select_only(s, o);
            app_delete_selected_objects(app);
        }
    }
    g_mv.nmade = 0;
    g_mv.msg[0] = 0;
    int refs[MV_MAX], ng = mv_groups(l, refs, MV_MAX);
    int s0 = s->frame_start > 0 ? s->frame_start : 1, end_frame = s0, slot = 0, made = 0, fused = 0;
    bool first = true;
    char err[512] = "", note[512] = "";
    for (int g = 0; g < ng; g++) {
        int mem[MV_MAX], nm = mv_group(l, refs[g], mem, MV_MAX);
        MvItem* ref = &l->items[refs[g]];
        if (ref->ntakes <= 0 || ref->content == MV_CONTENT_FACE) continue; // a face alone puts no body in the scene
        char stem[256];
        stem_of(ref->path, stem, sizeof stem);
        MvuTake rt[MV_MAX_TAKES];
        memset(rt, 0, sizeof rt);
        for (int t = 0; t < ref->ntakes; t++) load_take(ms, ref, t, &rt[t], err, sizeof err);
        // the angles with a result: their takes
        int na = 0, aidx[MV_MAX];
        static MvuTake at[MV_MAX][MV_MAX_TAKES];
        for (int k = 1; k < nm; k++) {
            MvItem* it = &l->items[mem[k]];
            if (it->ntakes <= 0) continue;
            if (it->content == MV_CONTENT_FACE) { // the face's camera: only its clock (no body to fuse)
                sync_face(ref, &rt[0], it);
                continue;
            }
            aidx[na] = mem[k];
            memset(at[na], 0, sizeof at[na]);
            for (int t = 0; t < it->ntakes; t++) load_take(ms, it, t, &at[na][t], err, sizeof err);
            // the delay: the pair of takes that syncs (the first person of each, unless it was given)
            sync_angle(ref, &rt[0], 0, it, &at[na][0], 0);
            na++;
        }
        float shift[3];
        bool have_shift = false;
        MocapCamCalib cams[MFU_MAX_VIEWS];
        bool have_cams = false;
        for (int t = 0; t < ref->ntakes; t++) {
            if (!rt[t].loaded) continue;
            const MvTake* rk = &ref->takes[t];
            MocapRigMotion out;
            bool have = false;
            int nviews = 1;
            if (na > 0 && rt[t].obs) {
                // the same person in each angle: the take whose pose matches best (view-invariant joint rotations)
                MfuView v[MFU_MAX_VIEWS];
                memset(v, 0, sizeof v);
                v[0].m = &rt[t].m, v[0].obs = rt[t].obs, v[0].width = rt[t].w, v[0].height = rt[t].h;
                int pick[MV_MAX];
                bool manual = false; // a delay the user gave stays as given (no refinement by the geometry)
                for (int a = 0; a < na && nviews < MFU_MAX_VIEWS; a++) {
                    MvItem* it = &l->items[aidx[a]];
                    float best = 1e9f;
                    pick[a] = -1;
                    for (int u = 0; u < it->ntakes; u++) {
                        if (!at[a][u].loaded || !at[a][u].obs) continue;
                        double off = it->offset + it->takes[u].start - rk->start;
                        float d = it->ntakes == 1 && ref->ntakes == 1 ? 0 : mfu_pose_distance(&rt[t].m, &at[a][u].m, off);
                        if (d < best) best = d, pick[a] = u;
                    }
                    if (pick[a] < 0 || best > 30) continue; // nobody in that angle moves like this person
                    const MvuTake* x = &at[a][pick[a]];
                    v[nviews].m = &x->m, v[nviews].obs = x->obs, v[nviews].width = x->w, v[nviews].height = x->h;
                    v[nviews].offset = it->offset + it->takes[pick[a]].start - rk->start;
                    manual |= it->offset_manual;
                    nviews++;
                }
                if (nviews >= 2) {
                    MfuOptions o;
                    mfu_default_options(&o);
                    if (have_cams) o.cams = cams; // the group's other people: the same cameras, the same world
                    o.refine_sync = !manual;
                    MfuReport rep;
                    MocapCamCalib got[MFU_MAX_VIEWS];
                    have = mfu_fuse(v, nviews, &o, &out, &rep, have_cams ? NULL : got);
                    if (have) {
                        fused++;
                        if (!have_cams) memcpy(cams, got, sizeof cams), have_cams = true;
                        snprintf(note, sizeof note, "%s", rep.message);
                        // the geometry's refined delay back into the first angle (when it was not the user's)
                        int a0 = -1;
                        for (int a = 0; a < na && a0 < 0; a++)
                            if (pick[a] >= 0) a0 = a;
                        MvItem* it = a0 >= 0 ? &l->items[aidx[a0]] : NULL;
                        if (it && !it->offset_manual && t == 0)
                            it->offset = rep.offset[1] - it->takes[pick[a0]].start + rk->start;
                    } else snprintf(note, sizeof note, "%s", rep.message);
                }
            }
            if (!have) have = mfu_motion_copy(&out, &rt[t].m), nviews = 1;
            if (!have) continue;
            shift_for_slot(&out, slot, shift, have_shift);
            have_shift = true;
            char name[64];
            if (rk->person >= 0 && rk->name[0])
                snprintf(name, sizeof name, nviews > 1 ? "%.24s (%d %s)" : "%.40s", rk->name, nviews, TR("ângulos"));
            else snprintf(name, sizeof name, nviews > 1 ? "Mocap %.24s (%d %s)" : "Mocap %.40s", stem, nviews, TR("ângulos"));
            int frame = s0 + (int)lround(rk->start * out.fps);
            if (add_to_scene(app, &out, name, frame, first, &end_frame) >= 0) made++, first = false;
            mocap_rig_motion_free(&out);
        }
        if (have_cams)
            for (int i = 0; i < MFU_MAX_VIEWS; i++) mocap_cam_calib_free(&cams[i]);
        for (int t = 0; t < ref->ntakes; t++) free_take(&rt[t]);
        for (int a = 0; a < na; a++)
            for (int t = 0; t < MV_MAX_TAKES; t++) free_take(&at[a][t]);
        slot++;
    }
    if (made) {
        s->frame_end = end_frame;
        undo_push(app, N_("Mocap na cena"));
        app_evaluate(app);
        if (fused) app_set_status(app, TR("Mocap na cena: %d armature(s), %d fundida(s) de vários ângulos. %s"), made, fused, note);
        else app_set_status(app, TR("Mocap na cena: %d armature(s) lado a lado."), made);
        if (note[0] && !fused) snprintf(g_mv.msg, sizeof g_mv.msg, TR("Sem a fusão: %s"), note);
    } else snprintf(g_mv.msg, sizeof g_mv.msg, TR("Nada para pôr na cena: %s"), err[0] ? err : TR("reconstrua primeiro."));
    save(ms);
    return made > 0;
}

int ui_mocap_videos_objects(const App* app, int* out, int cap) {
    ensure();
    int n = 0;
    for (int i = 0; i < g_mv.nmade && n < cap; i++) {
        int o = object_named(&app->scene, g_mv.made[i]);
        if (o >= 0) out[n++] = o;
    }
    return n;
}

void ui_mocap_videos_describe(char* out, size_t cap) {
    ensure();
    size_t l = 0;
    l += (size_t)snprintf(out + l, cap - l, "%d vídeo(s)", g_mv.list.count);
    for (int i = 0; i < g_mv.list.count && l < cap; i++) {
        char role[300], name[256];
        mv_role_label(&g_mv.list, i, role, sizeof role);
        mv_file_name(g_mv.list.items[i].path, name, sizeof name);
        l += (size_t)snprintf(out + l, cap - l, "; %s: %s, atraso %+.3f, %d take(s)", name, role, g_mv.list.items[i].offset, g_mv.list.items[i].ntakes);
    }
    if (l < cap) l += (size_t)snprintf(out + l, cap - l, "; na cena: %d armature(s)", g_mv.nmade);
    for (int i = 0; i < g_mv.nmade && l < cap; i++) l += (size_t)snprintf(out + l, cap - l, "%s %s", i ? "," : ":", g_mv.made[i]);
}
