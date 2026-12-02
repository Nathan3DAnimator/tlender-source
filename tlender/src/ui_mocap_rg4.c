// The Mocap tab's contacts timeline, face and export (plan RG4, PC), as RGB MoCap's window has them:
// - the timeline under the video (mocap/timeline_editor.py + footlock_editor.py): the ruler with the scene's frame
//   (click: go to the frame), the video's trim, and four contact tracks (left/right foot, left/right hand) with the
//   locks the correction found; drag an edge or the middle, drag in an empty place for a new one, double click adds,
//   right click: add, delete, undo/redo, back to automatic. Each edit is saved as its window saves it
//   (mocap_contacts.h); "Aplicar correção" redoes the motion with them.
// - "Rosto" (face_ui.py): Track Face runs `face_track` now or after the reconstruction; the result keys the ARKit shape
//   keys of a chosen mesh (mocap_face_capture.h + io_face_anim.h), One Euro optional; Set Neutral / Reset.
// - "Arquivo > Exportar..." (source_export_dialog.py): FBX/BVH with its options, the face beside (mocap_export.h).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "i18n.h"
#include "io_face_anim.h"
#include "mocap_contacts.h"
#include "mocap_engine_scene.h"
#include "mocap_export.h"
#include "ui_mocap_videos.h"
#include "mocap_face_capture.h"
#include "mocap_session.h"
#include "platform.h"
#include "platform_files.h"
#include "ui.h"
#include "ui_mocap_rg4.h"

typedef enum Drag { DR_NONE = 0, DR_LEFT, DR_RIGHT, DR_MOVE, DR_NEW, DR_TRIM0, DR_TRIM1, DR_SEEK } Drag;

static struct {
    bool ready;
    MocapContacts c;
    char loaded_key[2400];  // project|kind|serial|face project|face delay the contacts and the face were read for
    int seen_serial;
    char note[400];         // the contacts' last message (a save that failed, the warning)
    bool edited;            // edits saved since the motion was corrected
    // dragging
    Drag drag;
    int dtrack, dindex;     // the range edited (dindex: insertion index for a new one)
    bool dexisting;
    McRange original, draft;
    bool has_draft;
    int dframe, dlow, dhigh;
    float dpixel;
    int menu_track, menu_frame;
    int add_track;
    // face
    bool track_face, smooth_face;
    char face_mesh[64];     // the mesh object's name
    MocapFaceCapture fc;
    bool fc_loaded;
    char fc_root[1100];
    char face_msg[400];
    // jobs
    MocapTask task;
    int task_seen;
    char task_kind[16];     // "face" | "export"
    char export_request[1300], export_target[1100], last_export[1100];
    // the export window
    bool export_open;
    MocapExportOptions ex;
    char status[512];
} g_r4;

static void ensure(void) {
    if (g_r4.ready) return;
    mct_init(&g_r4.c);
    mex_defaults(&g_r4.ex);
    g_r4.smooth_face = true;
    g_r4.ready = true;
}

static void help(const char* text) {
    if (igIsItemHovered(0)) igSetTooltip("%s", text);
}

bool ui_mocap_rg4_busy(void) { return g_r4.ready && mtask_busy(&g_r4.task); }
const char* ui_mocap_rg4_status(void) { return g_r4.ready ? g_r4.status : ""; }
struct MocapContacts* ui_mocap_rg4_contacts(void) {
    ensure();
    return &g_r4.c;
}
const char* ui_mocap_rg4_last_export(void) { return g_r4.ready ? g_r4.last_export : ""; }

// --- Contacts ------------------------------------------------------------------------------------------------------------
static void contacts_reload(MocapSession* ms) {
    char err[400] = "";
    mct_load(&g_r4.c, ms->project, ms->kind, err, sizeof err);
    snprintf(g_r4.note, sizeof g_r4.note, "%s", err[0] ? err : g_r4.c.warning);
    g_r4.drag = DR_NONE;
    g_r4.edited = false;
}

static bool save_contacts(bool manual) {
    char err[400];
    if (!mct_save(&g_r4.c, manual, err, sizeof err)) {
        snprintf(g_r4.note, sizeof g_r4.note, TR("Não deu para salvar os contatos: %s"), err);
        return false;
    }
    g_r4.note[0] = 0;
    g_r4.edited = true;
    return true;
}

bool ui_mocap_rg4_save_contacts(App* app) {
    (void)app;
    ensure();
    return save_contacts(true);
}

static bool contacts_editable(const MocapSession* ms) {
    return g_r4.c.available && !ms_busy(ms) && !mtask_busy(&g_r4.task) && ms->set.correction;
}

static bool track_enabled(const MocapSession* ms, int t) { return t < 2 ? ms->set.foot_lock : ms->set.hand_lock; }

static const char* track_label(int t) {
    switch (t) {
    case 0: return TR("Pé E");
    case 1: return TR("Pé D");
    case 2: return TR("Mão E");
    default: return TR("Mão D");
    }
}

static const unsigned k_track_color[MCT_TRACKS] = { 0xFFA7B656, 0xFF5F8FC7, 0xFFDBA979, 0xFFCF8DBF }; // its CONTACT_COLORS

// The scene frame the motion's frame 0 is on (the result's keys start there)
static int motion_first_frame(const App* app) { return app->scene.frame_start > 0 ? app->scene.frame_start : 1; }
static double scene_fps(const App* app) { return app->scene.fps > 0 ? app->scene.fps : 30.0; }

// The face's project: the video the list gives the face to the active video's group ("Só rosto" / "Corpo e rosto"),
// else the session's own; delay: its clip second + delay = the scene motion's (seconds). "" when the group has no face.
static void face_project(MocapSession* ms, char* proj, size_t cap, double* delay) {
    *delay = 0;
    if (ui_mocap_videos_face_source(ms, proj, cap, delay, NULL, 0)) return;
    snprintf(proj, cap, "%s", ms->project);
}
// The scene frame of the face project's first frame
static int face_first_frame(const App* app, double delay) { return motion_first_frame(app) + (int)lround(delay * scene_fps(app)); }

static void contacts_section(App* app, MocapSession* ms, float sc) {
    MocapContacts* c = &g_r4.c;
    bool edit = contacts_editable(ms);
    if (!c->available) {
        igTextDisabled("%s", ms->project[0] && ms->set.correction ? TR("Aplique a correção para gerar os contatos.")
                                                                   : TR("Reconstrua com a correção ligada para ver os contatos."));
        if (g_r4.note[0]) igTextColored((ImVec4_c){ 1, 0.7f, 0.4f, 1 }, "%s", g_r4.note);
        return;
    }
    igTextDisabled("%s", c->manual ? TR("Trilhas editadas à mão") : TR("Trilhas automáticas"));
    igBeginDisabled(!edit);
    float half = (igGetContentRegionAvail().x - 6 * sc) * 0.5f;
    igBeginDisabled(!c->nundo);
    if (igButton(TR("Desfazer##contatos"), V2(half, 0)) && mct_undo(c)) save_contacts(true);
    igEndDisabled();
    igSameLine(0, 6 * sc);
    igBeginDisabled(!c->nredo);
    if (igButton(TR("Refazer##contatos"), V2(half, 0)) && mct_redo(c)) save_contacts(true);
    igEndDisabled();
    const char* names[MCT_TRACKS] = { track_label(0), track_label(1), track_label(2), track_label(3) };
    igSetNextItemWidth(half);
    igCombo_Str_arr("##add_track", &g_r4.add_track, names, MCT_TRACKS, 4);
    igSameLine(0, 6 * sc);
    igBeginDisabled(!track_enabled(ms, g_r4.add_track));
    if (igButton(TR("Adicionar no quadro"), V2(half, 0)) &&
        mct_add(c, g_r4.add_track, app->scene.frame_current - motion_first_frame(app)))
        save_contacts(true);
    igEndDisabled();
    help(TR("Uma trava de 0,3 s no quadro atual da cena, na trilha escolhida."));
    igBeginDisabled(c->sel_index < 0);
    if (igButton(TR("Apagar o selecionado"), V2(-1, 0)) && mct_delete_selected(c)) save_contacts(true);
    igEndDisabled();
    if (igButton(TR("Trilha ao automático"), V2(half, 0))) {
        mct_reset_track(c, g_r4.add_track);
        save_contacts(true);
    }
    help(TR("Volta a trilha escolhida aos contatos que a correção achou."));
    igSameLine(0, 6 * sc);
    if (igButton(TR("Todas ao automático"), V2(half, 0))) save_contacts(false);
    igEndDisabled();
    if (g_r4.edited) igTextColored((ImVec4_c){ 0.95f, 0.85f, 0.45f, 1 }, "%s", TR("Contatos mudaram: clique em Aplicar correção para refazer o movimento."));
    if (g_r4.note[0]) igTextColored((ImVec4_c){ 1, 0.7f, 0.4f, 1 }, "%s", g_r4.note);
}

// --- Timeline ------------------------------------------------------------------------------------------------------------
float ui_mocap_rg4_timeline_height(float sc) { return 6 * 20 * sc + 8 * sc; }

typedef struct TlView {
    float left, right, top, row; // pixels
    double t0, t1;               // seconds of the source shown
    double trim0;                // the scene's first frame is this second (video_time)
    double fps;                  // the scene's
    int first;                   // the motion's first scene frame
} TlView;

static float tx(const TlView* v, double t) { return v->left + (float)((t - v->t0) / (v->t1 - v->t0)) * (v->right - v->left); }
static double xt(const TlView* v, float x) { return v->t0 + (double)(x - v->left) / (double)(v->right - v->left) * (v->t1 - v->t0); }
static double frame_t(const TlView* v, double motion_frame) { return v->trim0 + motion_frame / v->fps; }
// The motion frame at x, rounded and kept in [0, frames] (footlock_editor._edge_position)
static int edge_frame(const TlView* v, float x, int frames) {
    int f = (int)floor((xt(v, x) - v->trim0) * v->fps + 0.5);
    return f < 0 ? 0 : f > frames ? frames : f;
}

static void range_rect(const TlView* v, int t, McRange r, ImVec2_c* a, ImVec2_c* b) {
    float l = tx(v, frame_t(v, r.start)), rr = tx(v, frame_t(v, r.end - 1));
    if (l < v->left) l = v->left;
    if (rr > v->right) rr = v->right;
    if (rr - l < 2) rr = l + 2;
    float y = v->top + (float)(t + 2) * v->row;
    *a = V2(l, y + 2), *b = V2(rr, y + v->row - 3);
}

// Which part of a range is under the mouse (footlock_editor._contact_hit): an edge within 6 px, the middle, or new
static Drag contact_hit(const TlView* v, int t, float x, int frame, int* index) {
    const MocapContacts* c = &g_r4.c;
    int at = mct_insertion(c, t, frame) - 1;
    float best = 1e9f;
    Drag mode = DR_NONE;
    for (int i = at - 1; i <= at + 1; i++) {
        if (i < 0 || i >= c->ranges[t].n) continue;
        McRange r = c->ranges[t].r[i];
        float dl = fabsf(x - tx(v, frame_t(v, r.start))), dr = fabsf(x - tx(v, frame_t(v, r.end - 1)));
        bool sel = g_r4.c.sel_track == t && g_r4.c.sel_index == i;
        if (dl <= 6 && dl - (sel ? 0.5f : 0) < best) best = dl - (sel ? 0.5f : 0), mode = DR_LEFT, *index = i;
        if (dr <= 6 && dr - (sel ? 0.5f : 0) < best) best = dr - (sel ? 0.5f : 0), mode = DR_RIGHT, *index = i;
    }
    if (mode != DR_NONE) return mode;
    if (at >= 0 && c->ranges[t].r[at].start <= frame && frame < c->ranges[t].r[at].end) {
        *index = at;
        return DR_MOVE;
    }
    *index = -1;
    return DR_NEW;
}

static void drag_update(const TlView* v, float x) {
    const MocapContacts* c = &g_r4.c;
    int frame = edge_frame(v, x, c->frames);
    int low = g_r4.dlow, high = g_r4.dhigh, s, e;
    if (g_r4.drag == DR_NEW) {
        s = g_r4.dframe < frame ? g_r4.dframe : frame;
        if (s < low) s = low;
        e = (g_r4.dframe > frame ? g_r4.dframe : frame) + 1;
        if (e > high) e = high;
    } else {
        s = g_r4.original.start, e = g_r4.original.end;
        if (g_r4.drag == DR_LEFT) {
            s = frame < e - 1 ? frame : e - 1;
            if (s < low) s = low;
        } else if (g_r4.drag == DR_RIGHT) {
            e = frame + 1 > s + 1 ? frame + 1 : s + 1;
            if (e > high) e = high;
        } else {
            int delta = frame - g_r4.dframe;
            if (delta < low - s) delta = low - s;
            if (delta > high - e) delta = high - e;
            s += delta, e += delta;
        }
    }
    g_r4.has_draft = e > s;
    g_r4.draft = (McRange){ s, e };
}

static void set_scene_frame(App* app, const TlView* v, double t) {
    int f = v->first + (int)floor((t - v->trim0) * v->fps + 0.5);
    app_set_frame(app, f);
}

static void context_menu(App* app, MocapSession* ms) {
    MocapContacts* c = &g_r4.c;
    if (!igBeginPopup("##contact_menu", 0)) return;
    int t = g_r4.menu_track;
    if (igMenuItem_Bool(TR("Adicionar trava aqui"), NULL, false, true) && mct_add(c, t, g_r4.menu_frame)) save_contacts(true);
    if (igMenuItem_Bool(TR("Apagar a trava selecionada"), NULL, false, c->sel_index >= 0) && mct_delete_selected(c)) save_contacts(true);
    igSeparator();
    if (igMenuItem_Bool(TR("Desfazer##menu"), NULL, false, c->nundo > 0) && mct_undo(c)) save_contacts(true);
    if (igMenuItem_Bool(TR("Refazer##menu"), NULL, false, c->nredo > 0) && mct_redo(c)) save_contacts(true);
    igSeparator();
    if (igMenuItem_Bool(TR("Voltar esta trilha ao automático"), NULL, false, true)) {
        mct_reset_track(c, t);
        save_contacts(true);
    }
    if (igMenuItem_Bool(TR("Voltar todas as travas ao automático"), NULL, false, true)) save_contacts(false);
    igEndPopup();
    (void)app, (void)ms;
}

void ui_mocap_rg4_timeline(App* app, MocapSession* ms, float w, float sc, float* trim0, float* trim1, double duration) {
    ensure();
    MocapContacts* c = &g_r4.c;
    if (!ms->video[0] || duration <= 0) return;
    float h = ui_mocap_rg4_timeline_height(sc);
    ImVec2_c p = igGetCursorScreenPos();
    ImDrawList* dl = igGetWindowDrawList();
    TlView v;
    v.left = p.x + 64 * sc, v.right = p.x + w - 12 * sc, v.top = p.y + 2 * sc, v.row = 20 * sc;
    v.trim0 = *trim0, v.fps = scene_fps(app), v.first = motion_first_frame(app);
    bool motion = c->available && c->frames > 1;
    if (motion) v.t0 = frame_t(&v, 0), v.t1 = frame_t(&v, c->frames - 1);
    else v.t0 = 0, v.t1 = duration;
    if (v.t1 - v.t0 < 1e-6) v.t1 = v.t0 + 1;
    if (v.right - v.left < 20) return;
    igInvisibleButton("##rg4_timeline", V2(w, h), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool hovered = igIsItemHovered(0), active = igIsItemActive();
    ImVec2_c m = igGetMousePos();
    int row = (int)floorf((m.y - v.top) / v.row);
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), 0xFF202020, 3 * sc, 0);
    // rows: ruler, video, 4 tracks
    for (int r = 0; r < 6; r++) {
        float y = v.top + (float)r * v.row;
        if (r & 1) ImDrawList_AddRectFilled(dl, V2(v.left, y), V2(v.right, y + v.row), 0x10FFFFFF, 0, 0);
        const char* lab = r == 0 ? TR("Quadro") : r == 1 ? TR("Vídeo") : track_label(r - 2);
        ImDrawList_AddText_Vec2(dl, V2(p.x + 6 * sc, y + 3 * sc), 0xFFAAAAAA, lab, NULL);
    }
    // the ruler: scene frames
    {
        double px_per_frame = (v.right - v.left) / ((v.t1 - v.t0) * v.fps);
        static const int steps[] = { 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000 };
        int step = 5000;
        for (int i = 0; i < 12; i++)
            if (steps[i] * px_per_frame >= 48 * sc) {
                step = steps[i];
                break;
            }
        int fa = v.first + (int)floor((v.t0 - v.trim0) * v.fps), fb = v.first + (int)ceil((v.t1 - v.trim0) * v.fps);
        for (int f = fa - ((fa % step) + step) % step; f <= fb; f += step) {
            float x = tx(&v, v.trim0 + (f - v.first) / v.fps);
            if (x < v.left - 1 || x > v.right + 1) continue;
            ImDrawList_AddLine(dl, V2(x, v.top + v.row - 6 * sc), V2(x, v.top + v.row), 0xFF808080, 1);
            char n[16];
            snprintf(n, sizeof n, "%d", f);
            ImDrawList_AddText_Vec2(dl, V2(x + 2, v.top + 1), 0xFF909090, n, NULL);
        }
    }
    // the video's trim
    {
        float y = v.top + v.row;
        float a = tx(&v, *trim0), b = tx(&v, *trim1);
        float ca = a < v.left ? v.left : a, cb = b > v.right ? v.right : b;
        if (cb > ca) ImDrawList_AddRectFilled(dl, V2(ca, y + 3), V2(cb, y + v.row - 3), 0x806E5A3C, 2, 0);
        if (!motion) {
            ImDrawList_AddRectFilled(dl, V2(a - 2, y + 1), V2(a + 2, y + v.row - 1), 0xFFE0C080, 0, 0);
            ImDrawList_AddRectFilled(dl, V2(b - 2, y + 1), V2(b + 2, y + v.row - 1), 0xFFE0C080, 0, 0);
        }
        char lab[64];
        snprintf(lab, sizeof lab, "%.2f – %.2f s", (double)*trim0, (double)*trim1);
        ImDrawList_AddText_Vec2(dl, V2(ca + 4, y + 3 * sc), 0xFFDDDDDD, lab, NULL);
    }
    // the tracks
    bool edit = contacts_editable(ms);
    for (int t = 0; t < MCT_TRACKS; t++) {
        float y = v.top + (float)(t + 2) * v.row;
        if (!track_enabled(ms, t)) {
            ImDrawList_AddText_Vec2(dl, V2(v.left + 8, y + 3 * sc), 0xFF777777, TR("Desligado"), NULL);
            continue;
        }
        if (!c->available) {
            ImDrawList_AddText_Vec2(dl, V2(v.left + 8, y + 3 * sc), 0xFF777777, TR("Aplique a correção para gerar as travas"), NULL);
            continue;
        }
        ImDrawList_PushClipRect(dl, V2(v.left, y), V2(v.right, y + v.row), true);
        unsigned col = k_track_color[t], tint = (col & 0x00FFFFFF) | (edit ? 0x5A000000u : 0x28000000u);
        for (int i = 0; i < c->ranges[t].n; i++) {
            if (g_r4.drag >= DR_LEFT && g_r4.drag <= DR_MOVE && g_r4.dtrack == t && g_r4.dindex == i) continue;
            ImVec2_c a, b;
            range_rect(&v, t, c->ranges[t].r[i], &a, &b);
            if (b.x < v.left || a.x > v.right) continue;
            ImDrawList_AddRectFilled(dl, a, b, tint, 0, 0);
            ImDrawList_AddRect(dl, a, b, col, 0, 1, 0);
            if (b.x - a.x > 42 * sc) {
                char lab[32];
                bool sel = c->sel_track == t && c->sel_index == i;
                if (sel) snprintf(lab, sizeof lab, "%d–%d", c->ranges[t].r[i].start + 1, c->ranges[t].r[i].end);
                else snprintf(lab, sizeof lab, "%s", TR("Trava"));
                ImVec2_c ts = igCalcTextSize(lab, NULL, false, -1);
                ImDrawList_AddText_Vec2(dl, V2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), col, lab, NULL);
            }
        }
        ImDrawList_PopClipRect(dl);
    }
    // the selection or the draft
    {
        int t = -1;
        McRange r = { 0, 0 };
        bool draft = false;
        if (g_r4.drag >= DR_LEFT && g_r4.drag <= DR_NEW && g_r4.has_draft) t = g_r4.dtrack, r = g_r4.draft, draft = true;
        else if (c->sel_track >= 0 && c->sel_index >= 0 && c->sel_index < c->ranges[c->sel_track].n) t = c->sel_track, r = c->ranges[t].r[c->sel_index];
        if (t >= 0 && c->available) {
            ImVec2_c a, b;
            range_rect(&v, t, r, &a, &b);
            if (draft) ImDrawList_AddRectFilled(dl, a, b, 0x50D0A57E, 0, 0);
            ImDrawList_AddRect(dl, a, b, 0xFFFAE8D9, 0, 1.5f, 0);
            if (draft && b.x - a.x > 42 * sc) {
                char lab[32];
                snprintf(lab, sizeof lab, "%d–%d", r.start + 1, r.end);
                ImVec2_c ts = igCalcTextSize(lab, NULL, false, -1);
                ImDrawList_AddText_Vec2(dl, V2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), 0xFFFAE8D9, lab, NULL);
            }
        }
    }
    // the scene's frame
    {
        double t = v.trim0 + (app->scene.frame_current - v.first) / v.fps;
        float x = tx(&v, t);
        if (x >= v.left - 1 && x <= v.right + 1) {
            ImDrawList_AddLine(dl, V2(x, v.top), V2(x, v.top + 6 * v.row), 0xFF4A90E8, 1.5f * sc);
            char n[16];
            snprintf(n, sizeof n, "%d", app->scene.frame_current);
            ImVec2_c ts = igCalcTextSize(n, NULL, false, -1);
            ImDrawList_AddRectFilled(dl, V2(x - ts.x * 0.5f - 4, v.top), V2(x + ts.x * 0.5f + 4, v.top + v.row - 2), 0xFF4A90E8, 3, 0);
            ImDrawList_AddText_Vec2(dl, V2(x - ts.x * 0.5f, v.top + 1), 0xFFFFFFFF, n, NULL);
        }
    }
    // the mouse
    bool trim_ok = !motion && !ms_busy(ms);
    if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && g_r4.drag == DR_NONE) {
        if (row == 1 && trim_ok && fabsf(m.x - tx(&v, *trim0)) <= 8 * sc) g_r4.drag = DR_TRIM0;
        else if (row == 1 && trim_ok && fabsf(m.x - tx(&v, *trim1)) <= 8 * sc) g_r4.drag = DR_TRIM1;
        else if (row <= 1 && m.x >= v.left) g_r4.drag = DR_SEEK;
        else if (row >= 2 && row < 6 && m.x >= v.left && edit && track_enabled(ms, row - 2)) {
            int t = row - 2, index;
            int frame = edge_frame(&v, m.x, c->frames);
            if (frame > c->frames - 1) frame = c->frames - 1;
            Drag mode = contact_hit(&v, t, m.x, frame, &index);
            g_r4.drag = mode, g_r4.dtrack = t, g_r4.dexisting = index >= 0;
            g_r4.dindex = index >= 0 ? index : mct_insertion(c, t, frame);
            mct_limits(c, t, g_r4.dindex, g_r4.dexisting, &g_r4.dlow, &g_r4.dhigh);
            g_r4.original = index >= 0 ? c->ranges[t].r[index] : (McRange){ 0, 0 };
            g_r4.draft = g_r4.original, g_r4.has_draft = index >= 0;
            g_r4.dframe = frame, g_r4.dpixel = m.x;
            c->sel_track = index >= 0 ? t : -1, c->sel_index = index;
        }
    }
    if (g_r4.drag != DR_NONE && (active || igIsMouseDown_Nil(ImGuiMouseButton_Left))) {
        if (g_r4.drag == DR_SEEK) set_scene_frame(app, &v, xt(&v, m.x < v.left ? v.left : m.x > v.right ? v.right : m.x));
        else if (g_r4.drag == DR_TRIM0) {
            float t = (float)xt(&v, m.x);
            *trim0 = t < 0 ? 0 : t > *trim1 - 0.1f ? *trim1 - 0.1f : t;
        } else if (g_r4.drag == DR_TRIM1) {
            float t = (float)xt(&v, m.x);
            *trim1 = t > (float)duration ? (float)duration : t < *trim0 + 0.1f ? *trim0 + 0.1f : t;
        } else if (g_r4.drag != DR_NONE) {
            drag_update(&v, m.x);
            igSetMouseCursor(g_r4.drag == DR_LEFT || g_r4.drag == DR_RIGHT ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Hand);
        }
    } else if (g_r4.drag != DR_NONE) { // released
        if (g_r4.drag >= DR_LEFT && g_r4.drag <= DR_NEW && edit) {
            drag_update(&v, m.x);
            bool click = g_r4.drag == DR_NEW && fabsf(m.x - g_r4.dpixel) < 3;
            if (!click && g_r4.has_draft &&
                (!g_r4.dexisting || g_r4.draft.start != g_r4.original.start || g_r4.draft.end != g_r4.original.end)) {
                if (mct_change(c, g_r4.dtrack, g_r4.dindex, g_r4.dexisting ? &g_r4.original : NULL, &g_r4.draft)) save_contacts(true);
            }
        }
        g_r4.drag = DR_NONE, g_r4.has_draft = false;
    }
    if (hovered && edit && row >= 2 && row < 6 && m.x >= v.left && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left) &&
        track_enabled(ms, row - 2)) {
        g_r4.drag = DR_NONE, g_r4.has_draft = false;
        int f = edge_frame(&v, m.x, c->frames);
        if (mct_add(c, row - 2, f > c->frames - 1 ? c->frames - 1 : f)) save_contacts(true);
    }
    if (hovered && edit && row >= 2 && row < 6 && m.x >= v.left && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) &&
        track_enabled(ms, row - 2)) {
        int t = row - 2, index;
        int frame = edge_frame(&v, m.x, c->frames);
        if (frame > c->frames - 1) frame = c->frames - 1;
        contact_hit(&v, t, m.x, frame, &index);
        c->sel_track = index >= 0 ? t : -1, c->sel_index = index;
        g_r4.menu_track = t, g_r4.menu_frame = frame;
        igOpenPopup_Str("##contact_menu", 0);
    }
    if (hovered && edit && c->sel_index >= 0 && (igIsKeyPressed_Bool(ImGuiKey_Delete, false) || igIsKeyPressed_Bool(ImGuiKey_Backspace, false)) &&
        mct_delete_selected(c))
        save_contacts(true);
    if (hovered && g_r4.drag == DR_NONE && row >= 2 && row < 6 && c->available && edit) {
        int index;
        int frame = edge_frame(&v, m.x, c->frames);
        Drag d = contact_hit(&v, row - 2, m.x, frame > c->frames - 1 ? c->frames - 1 : frame, &index);
        if (d == DR_LEFT || d == DR_RIGHT) igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
        igSetTooltip("%s", TR("Arraste as bordas ou o meio; arraste num espaço vazio para uma trava nova; clique duplo adiciona; botão direito: menu."));
    }
    context_menu(app, ms);
}

// --- Face ----------------------------------------------------------------------------------------------------------------
static int find_object(const App* app, const char* name) {
    for (int i = 0; name[0] && i < app->scene.object_count; i++)
        if (!strcmp(app->scene.objects[i].name, name)) return i;
    return -1;
}

static bool mesh_with_keys(const App* app, int o) {
    const Scene* s = &app->scene;
    if (o < 0 || o >= s->object_count || s->objects[o].type != OBJ_MESH || s->objects[o].mesh < 0) return false;
    const Mesh* m = &s->meshes[s->objects[o].mesh];
    return m->sk && m->sk->count >= 2;
}

static void face_reload(MocapSession* ms) {
    char root[1100], err[400] = "";
    mfc_free(&g_r4.fc);
    g_r4.fc_loaded = false;
    g_r4.fc_root[0] = 0;
    char proj[1100];
    double delay;
    face_project(ms, proj, sizeof proj, &delay);
    if (!proj[0] || !mfc_root_for(proj, root, sizeof root, err, sizeof err)) return;
    snprintf(g_r4.fc_root, sizeof g_r4.fc_root, "%s", root);
    g_r4.fc_loaded = mfc_load(root, &g_r4.fc, err, sizeof err);
    if (err[0]) snprintf(g_r4.face_msg, sizeof g_r4.face_msg, "%s", err);
}

int ui_mocap_rg4_face_frames(int* tracked) {
    *tracked = 0;
    if (!g_r4.ready || !g_r4.fc_loaded) return 0;
    for (int i = 0; i < g_r4.fc.frames; i++) *tracked += g_r4.fc.valid[i] ? 1 : 0;
    return g_r4.fc.frames;
}

static void stage_env(MocapSession* ms, char envs[][256], const char** env, int* ne) {
    *ne = ms_stage_env(&ms->set, envs, 16);
    for (int i = 0; i < *ne; i++) env[i] = envs[i];
}

bool ui_mocap_rg4_track_face(App* app, MocapSession* ms) {
    (void)app;
    ensure();
    char root[1100], err[400];
    char proj[1100];
    double delay;
    face_project(ms, proj, sizeof proj, &delay);
    if (!proj[0] || !ms->engine_ok || ms_busy(ms) || mtask_busy(&g_r4.task)) return false;
    if (!mfc_root_for(proj, root, sizeof root, err, sizeof err)) {
        snprintf(g_r4.face_msg, sizeof g_r4.face_msg, "%s", err);
        return false;
    }
    char envs[16][256];
    const char* env[16];
    int ne;
    stage_env(ms, envs, env, &ne);
    const char* args[] = { "--project", root };
    snprintf(g_r4.task_kind, sizeof g_r4.task_kind, "face");
    g_r4.face_msg[0] = 0;
    bool ok = mtask_start(&g_r4.task, &ms->eng, env, ne, "face_track", args, 2);
    if (!ok) snprintf(g_r4.face_msg, sizeof g_r4.face_msg, "%s", g_r4.task.status);
    return ok;
}

bool ui_mocap_rg4_apply_face(App* app, MocapSession* ms, char* err, size_t cap) {
    ensure();
    if (!g_r4.fc_loaded) face_reload(ms);
    if (!g_r4.fc_loaded) {
        snprintf(err, cap, "%s", TR("Rastreie o rosto primeiro."));
        return false;
    }
    int o = find_object(app, g_r4.face_mesh);
    if (!mesh_with_keys(app, o)) {
        snprintf(err, cap, "%s", TR("Escolha uma malha com shape keys para receber o rosto."));
        return false;
    }
    FaceAnim fa;
    char proj[1100];
    double delay;
    face_project(ms, proj, sizeof proj, &delay);
    if (!mfc_to_faceanim(&g_r4.fc, proj, g_r4.smooth_face, face_first_frame(app, delay), &fa, err, cap)) return false;
    FaceAnimReport rep;
    bool ok = faceanim_apply(&app->scene, o, &fa, fa.fps, &rep, err, cap);
    faceanim_free(&fa);
    if (!ok) return false;
    undo_push(app, N_("Rosto do mocap"));
    app_evaluate(app);
    snprintf(g_r4.face_msg, sizeof g_r4.face_msg, TR("Rosto em %s: %d shape keys, %d quadros (%d sem rosto)."), app->scene.objects[o].name,
             rep.matched, rep.frames, rep.missing);
    app_set_status(app, "%s", g_r4.face_msg);
    return true;
}

bool ui_mocap_rg4_face_to_retarget(App* app, MocapSession* ms) {
    ensure();
    if (!g_r4.fc_loaded) face_reload(ms);
    if (!g_r4.fc_loaded) return false;
    FaceAnim fa;
    char err[256];
    char proj[1100];
    double delay;
    face_project(ms, proj, sizeof proj, &delay);
    if (!mfc_to_faceanim(&g_r4.fc, proj, g_r4.smooth_face, face_first_frame(app, delay), &fa, err, sizeof err)) return false;
    bool ok = ui_retarget_face_set_source_anim(app, &fa, proj);
    faceanim_free(&fa);
    return ok;
}

static void set_face_mesh(App* app, int o) {
    snprintf(g_r4.face_mesh, sizeof g_r4.face_mesh, "%s", o >= 0 && o < app->scene.object_count ? app->scene.objects[o].name : "");
}

void ui_mocap_rg4_set_face(App* app, bool track, bool smooth, int mesh_object) {
    ensure();
    g_r4.track_face = track, g_r4.smooth_face = smooth;
    set_face_mesh(app, mesh_object);
}

// the neutral at the scene's frame (face_ui.set_current_neutral_face)
static void set_neutral(App* app, MocapSession* ms) {
    char err[400] = "";
    if (!g_r4.fc_loaded) face_reload(ms);
    if (!g_r4.fc_loaded) {
        snprintf(g_r4.face_msg, sizeof g_r4.face_msg, "%s", TR("Rastreie o rosto primeiro."));
        return;
    }
    char proj[1100];
    double delay;
    face_project(ms, proj, sizeof proj, &delay);
    int person = mfc_project_person(proj), slot = mfc_slot(&g_r4.fc, person), sample;
    double start, fps;
    mfc_project_time(proj, &start, &fps);
    int frame = app->scene.frame_current - face_first_frame(app, delay);
    int index = mfc_resolve(&g_r4.fc, slot, start, fps, frame, &sample);
    if (sample < 0 || sample != index) {
        snprintf(g_r4.face_msg, sizeof g_r4.face_msg, "%s", TR("Escolha um quadro em que o rosto desta pessoa foi rastreado (não um mantido)."));
        return;
    }
    if (!mfc_set_neutral(&g_r4.fc, person, index, err, sizeof err)) {
        snprintf(g_r4.face_msg, sizeof g_r4.face_msg, TR("Não deu para definir o neutro: %s"), err);
        return;
    }
    snprintf(g_r4.face_msg, sizeof g_r4.face_msg, TR("Rosto neutro no quadro %d da captura."), index + 1);
    if (mesh_with_keys(app, find_object(app, g_r4.face_mesh))) ui_mocap_rg4_apply_face(app, ms, err, sizeof err);
}

static void face_section(App* app, MocapSession* ms, float sc) {
    bool busy = ms_busy(ms) || mtask_busy(&g_r4.task);
    char fproj[1100], fname[256];
    double fdelay = 0;
    bool listed = ui_mocap_videos_face_source(ms, fproj, sizeof fproj, &fdelay, fname, sizeof fname);
    if (!listed) snprintf(fproj, sizeof fproj, "%s", ms->project);
    // where the face comes from (the video list: "Só rosto" / "Corpo e rosto" / "Só corpo")
    if (listed && fname[0]) igTextDisabled(TR("Rosto do vídeo %.60s (atraso %+.3f s)"), fname, fdelay);
    else if (listed && !fproj[0]) igTextDisabled("%s", TR("Este grupo não tem rosto (os vídeos estão em \"Só corpo\") ou o vídeo do rosto ainda não rodou."));
    igBeginDisabled(ms_busy(ms) && !g_r4.track_face);
    if (igCheckbox(TR("Rastrear rosto"), &g_r4.track_face) && g_r4.track_face && !busy && fproj[0]) ui_mocap_rg4_track_face(app, ms);
    igEndDisabled();
    help(TR("Rastreia o rosto (MediaPipe na CPU, 52 formas ARKit) depois da reconstrução, ou agora se ela já existe."));
    int tracked = 0, frames = ui_mocap_rg4_face_frames(&tracked);
    if (frames) {
        int person = mfc_project_person(fproj), neutral = mfc_neutral_frame(&g_r4.fc, person);
        if (neutral >= 0) igTextDisabled(TR("Rosto em %d de %d quadros; neutro: quadro %d"), tracked, frames, neutral + 1);
        else igTextDisabled(TR("Rosto em %d de %d quadros; neutro: padrão"), tracked, frames);
    }
    // the mesh that takes the face
    const Scene* s = &app->scene;
    int cur = find_object(app, g_r4.face_mesh);
    if (cur < 0 && mesh_with_keys(app, s->active)) set_face_mesh(app, s->active), cur = s->active;
    igSetNextItemWidth(-1);
    if (igBeginCombo("##face_mesh", cur >= 0 ? s->objects[cur].name : TR("(escolha a malha do rosto)"), 0)) {
        for (int i = 0; i < s->object_count; i++) {
            if (!mesh_with_keys(app, i)) continue;
            if (igSelectable_Bool(s->objects[i].name, i == cur, 0, V2(0, 0))) set_face_mesh(app, i);
        }
        igEndCombo();
    }
    help(TR("A malha com shape keys ARKit (ou nomes do VRM/CC) que recebe a animação do rosto."));
    igCheckbox(TR("Suavizar (One Euro)"), &g_r4.smooth_face);
    help(TR("O filtro One Euro do RGB MoCap: piscadas e olhos rápidos, boca média, o resto mais suave."));
    igBeginDisabled(busy || !frames || cur < 0);
    if (igButton(TR("Aplicar no rosto"), V2(-1, 0))) {
        char err[400];
        if (!ui_mocap_rg4_apply_face(app, ms, err, sizeof err)) snprintf(g_r4.face_msg, sizeof g_r4.face_msg, "%s", err);
    }
    igEndDisabled();
    float half = (igGetContentRegionAvail().x - 6 * sc) * 0.5f;
    igBeginDisabled(busy || !frames);
    if (igButton(TR("Definir neutro"), V2(half, 0))) set_neutral(app, ms);
    help(TR("O quadro atual vira o rosto neutro desta pessoa: as formas passam a contar a partir dele."));
    igSameLine(0, 6 * sc);
    if (igButton(TR("Redefinir##neutro"), V2(half, 0))) {
        char err[400] = "";
        char rp[1100];
        double rd;
        face_project(ms, rp, sizeof rp, &rd);
        if (mfc_reset_neutral(g_r4.fc_root, mfc_project_person(rp), err, sizeof err)) {
            snprintf(g_r4.face_msg, sizeof g_r4.face_msg, "%s", TR("Rosto neutro de volta ao padrão."));
            if (mesh_with_keys(app, find_object(app, g_r4.face_mesh))) ui_mocap_rg4_apply_face(app, ms, err, sizeof err);
        } else
            snprintf(g_r4.face_msg, sizeof g_r4.face_msg, "%s", err);
    }
    igEndDisabled();
    if (g_r4.face_msg[0]) igTextWrapped("%s", g_r4.face_msg);
}

void ui_mocap_rg4_sidebar(App* app, MocapSession* ms, float sc) {
    ensure();
    igSeparatorText(TR("Contatos"));
    contacts_section(app, ms, sc);
    igSeparatorText(TR("Rosto"));
    face_section(app, ms, sc);
    if (mtask_busy(&g_r4.task)) {
        float f = g_r4.task.total > 0 ? (float)(g_r4.task.current / g_r4.task.total) : -1.0f * (float)igGetTime();
        char over[300];
        snprintf(over, sizeof over, "%s: %s", g_r4.task.stage, g_r4.task.status);
        igProgressBar(f, V2(-1, 0), over);
        if (igButton(TR("Cancelar##rg4"), V2(-1, 0))) mtask_cancel(&g_r4.task);
    }
}

// --- Export --------------------------------------------------------------------------------------------------------------
static void stem_of(const char* path, char* out, size_t cap) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    snprintf(out, cap, "%s", b);
    char* dot = strrchr(out, '.');
    if (dot) *dot = 0;
}

bool ui_mocap_rg4_export(App* app, MocapSession* ms, const MocapExportOptions* o, const char* target) {
    (void)app;
    ensure();
    char err[600];
    if (!ms->project[0] || !ms->engine_ok || ms_busy(ms) || mtask_busy(&g_r4.task)) return false;
    if (!mex_write_request(ms->project, ms->kind, target, o, g_r4.export_request, sizeof g_r4.export_request, err, sizeof err)) {
        snprintf(g_r4.status, sizeof g_r4.status, "%s", err);
        return false;
    }
    snprintf(g_r4.export_target, sizeof g_r4.export_target, "%s", target);
    char envs[16][256];
    const char* env[16];
    int ne;
    stage_env(ms, envs, env, &ne);
    // Root motion "in place" (the tab's choice): the export takes the travel out as the scene does (tlender_inplace.py);
    // the UE5 profile has its own In Place
    if (mocap_rig_root_mode() == MOCAP_ROOT_IN_PLACE && !o->ue5 && ne < 16) env[ne++] = "RGB_MOCAP_TLENDER_INPLACE=1";
    const char* args[] = { "--project", ms->project, "--output", g_r4.export_request };
    snprintf(g_r4.task_kind, sizeof g_r4.task_kind, "export");
    g_r4.last_export[0] = 0;
    if (!mtask_start(&g_r4.task, &ms->eng, env, ne, mex_stage(o), args, 4)) {
        snprintf(g_r4.status, sizeof g_r4.status, "%s", g_r4.task.status);
        mex_cleanup(g_r4.export_request, target);
        return false;
    }
    snprintf(g_r4.status, sizeof g_r4.status, TR("Exportando %s..."), target);
    return true;
}

static void export_window(App* app, MocapSession* ms) {
    if (g_r4.export_open) igOpenPopup_Str("##rg4_export", 0), g_r4.export_open = false;
    igSetNextWindowSize(V2(420 * app->ui_scale, 0), ImGuiCond_Appearing);
    if (!igBeginPopupModal("##rg4_export", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize)) return;
    MocapExportOptions* o = &g_r4.ex;
    igTextUnformatted(TR("Exportar o movimento"), NULL);
    igSeparator();
    const char* fmts[] = { "FBX", "BVH" };
    int fmt = o->bvh ? 1 : 0;
    igSetNextItemWidth(-1);
    if (igCombo_Str_arr("##fmt", &fmt, fmts, 2, 2)) o->bvh = fmt == 1;
    bool ue5_ok = mex_ue5_available(ms->eng.home);
    if (!ue5_ok) o->ue5 = false;
    if (!o->bvh) {
        const char* profiles[] = { TR("Genérico (Humanoid52)"), TR("Manequim UE5 (Manny/Quinn)") };
        int pr = o->ue5 ? 1 : 0;
        igSetNextItemWidth(-1);
        if (igCombo_Str_arr("##fbx_profile", &pr, profiles, ue5_ok ? 2 : 1, 2)) o->ue5 = pr == 1;
        if (!ue5_ok) help(TR("O perfil da UE5 aparece quando a instalação tem third_party/ue5_mannequin."));
        if (o->ue5) {
            const char* who[] = { "Manny", "Quinn" };
            int q = o->ue5_quinn ? 1 : 0;
            igSetNextItemWidth(-1);
            if (igCombo_Str_arr("##ue5_target", &q, who, 2, 2)) o->ue5_quinn = q == 1;
            const char* root[] = { TR("Movimento na raiz"), TR("No lugar") };
            int ip = o->ue5_in_place ? 1 : 0;
            igSetNextItemWidth(-1);
            if (igCombo_Str_arr("##ue5_root", &ip, root, 2, 2)) o->ue5_in_place = ip == 1;
            help(TR("Movimento na raiz mantém o deslocamento no osso root; No lugar tira esse deslocamento."));
            igCheckbox(TR("Incluir a malha do manequim"), &o->ue5_mesh);
            igTextDisabled("%s", TR("O manequim usa o repouso e os eixos dele; é escrito pelo Blender do RGB MoCap."));
        } else {
            const char* rests[] = { TR("Repouso T"), TR("Repouso A") };
            int ra = o->rest_a ? 1 : 0;
            igSetNextItemWidth(-1);
            if (igCombo_Str_arr("##rest", &ra, rests, 2, 2)) o->rest_a = ra == 1;
            help(TR("A pose de referência do FBX. A abaixa os braços 54° da horizontal; as keys do movimento não mudam."));
        }
    } else {
        const char* profiles[] = { TR("Genérico"), TR("Biped do 3ds Max") };
        int pr = o->biped ? 1 : 0;
        igSetNextItemWidth(-1);
        if (igCombo_Str_arr("##bvh_profile", &pr, profiles, 2, 2)) o->biped = pr == 1;
    }
    bool ue5 = !o->bvh && o->ue5;
    igBeginDisabled(ue5);
    igCheckbox(!o->bvh && o->rest_a ? TR("Pose A antes do movimento") : TR("Pose T antes do movimento"), &o->prepend_tpose);
    help(TR("Um quadro de referência (o repouso) no início, antes do movimento."));
    igCheckbox(TR("Colocar na origem"), &o->place_at_origin);
    help(TR("Centraliza o primeiro quadro em X/Z do mundo; a altura e o deslocamento ficam."));
    igCheckbox(TR("Repouso simétrico"), &o->symmetric_rest);
    help(TR("Ossos de repouso espelhados E/D (comprimentos médios) e coluna reta; as rotações não mudam."));
    igEndDisabled();
    igSetNextItemWidth(-1);
    igInputTextWithHint("##rig_name", TR("Nome do rig (SourceAnimation)"), o->rig_name, sizeof o->rig_name, 0, NULL, NULL);
    igSeparator();
    igCheckbox(TR("Exportar o rosto junto"), &o->export_face);
    help(TR("O rosto rastreado vai ao lado do arquivo (<nome>_face.txt ou .csv). Rode Rastrear rosto antes."));
    igBeginDisabled(!o->export_face);
    const char* faces[] = { TR("Texto ARKit (.txt)"), TR("CSV do Live Link Face") };
    int fc = o->face_csv ? 1 : 0;
    igSetNextItemWidth(-1);
    if (igCombo_Str_arr("##face_fmt", &fc, faces, 2, 2)) o->face_csv = fc == 1;
    igCheckbox(TR("Suavizar o rosto"), &o->smooth_face);
    igEndDisabled();
    igSeparator();
    if (igButton(TR("Salvar..."), V2(120 * app->ui_scale, 0))) {
        char path[1100], stem[256];
        stem_of(ms->video, stem, sizeof stem);
        snprintf(path, sizeof path, "%s.%s", stem[0] ? stem : "mocap", mex_extension(o));
        if (platform_file_dialog_ext(app->window, true, o->bvh ? "BVH" : "FBX", mex_extension(o), path, sizeof path)) {
            ui_mocap_rg4_export(app, ms, o, path);
            igCloseCurrentPopup();
        }
    }
    igSameLine(0, 8);
    if (igButton(TR("Cancelar##export"), V2(120 * app->ui_scale, 0))) igCloseCurrentPopup();
    igEndPopup();
}

void ui_mocap_rg4_file_menu(App* app, MocapSession* ms) {
    ensure();
    if (igButton(TR("Arquivo"), V2(0, 0))) igOpenPopup_Str("##rg4_file", 0);
    if (igBeginPopup("##rg4_file", 0)) {
        char p[1300];
        snprintf(p, sizeof p, "%s/%s_mixamo.json", ms->project, ms->kind);
        int64_t sz, mt;
        bool ready = ms->project[0] && tl_file_info(p, &sz, &mt) && !ms_busy(ms) && !mtask_busy(&g_r4.task) && ms->engine_ok;
        if (igMenuItem_Bool(TR("Exportar..."), NULL, false, ready)) g_r4.export_open = true;
        if (!ready && igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) igSetTooltip("%s", TR("Reconstrua um vídeo primeiro."));
        igEndPopup();
    }
    export_window(app, ms);
    if (g_r4.status[0] && !mtask_busy(&g_r4.task)) {
        igSameLine(0, 10);
        igTextDisabled("%s", g_r4.status);
    }
}

// --- Every redraw --------------------------------------------------------------------------------------------------------
void ui_mocap_rg4_tick(App* app, MocapSession* ms) {
    ensure();
    // a new result (or another project): the contacts and the face again
    char key[sizeof g_r4.loaded_key];
    char fpk[1100];
    double fdk;
    face_project(ms, fpk, sizeof fpk, &fdk);
    snprintf(key, sizeof key, "%s|%s|%d|%s|%.3f", ms->project, ms->kind, ms->result_serial, fpk, fdk);
    if (!ms_busy(ms) && strcmp(key, g_r4.loaded_key)) {
        bool new_result = ms->result_serial != g_r4.seen_serial && ms->state == MS_DONE;
        snprintf(g_r4.loaded_key, sizeof g_r4.loaded_key, "%s", key);
        g_r4.seen_serial = ms->result_serial;
        contacts_reload(ms);
        face_reload(ms);
        // queue_face_after_reconstruction: Track Face checked runs it after the motion
        if (new_result && g_r4.track_face && !mtask_busy(&g_r4.task)) ui_mocap_rg4_track_face(app, ms); // cached when nothing changed
    }
    if (mtask_poll(&g_r4.task) && !mtask_busy(&g_r4.task) && g_r4.task.serial != g_r4.task_seen) {
        g_r4.task_seen = g_r4.task.serial;
        if (!strcmp(g_r4.task_kind, "face")) {
            if (g_r4.task.state == MT_DONE) {
                face_reload(ms);
                int tracked = 0, frames = ui_mocap_rg4_face_frames(&tracked);
                snprintf(g_r4.face_msg, sizeof g_r4.face_msg, TR("Rosto rastreado: %d de %d quadros."), tracked, frames);
                char err[400];
                if (mesh_with_keys(app, find_object(app, g_r4.face_mesh)) && !ui_mocap_rg4_apply_face(app, ms, err, sizeof err))
                    snprintf(g_r4.face_msg, sizeof g_r4.face_msg, "%s", err);
            } else
                snprintf(g_r4.face_msg, sizeof g_r4.face_msg, TR("Rastrear rosto: %s"), g_r4.task.status);
        } else if (!strcmp(g_r4.task_kind, "export")) {
            mex_cleanup(g_r4.export_request, g_r4.export_target);
            g_r4.export_request[0] = 0;
            if (g_r4.task.state == MT_DONE) {
                snprintf(g_r4.last_export, sizeof g_r4.last_export, "%s", g_r4.export_target);
                snprintf(g_r4.status, sizeof g_r4.status, TR("Exportado: %s"), g_r4.export_target);
                app_set_status(app, "%s", g_r4.status);
            } else
                snprintf(g_r4.status, sizeof g_r4.status, TR("Exportar falhou: %s"), g_r4.task.status);
        }
    }
}
