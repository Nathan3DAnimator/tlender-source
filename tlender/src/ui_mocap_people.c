// The Mocap tab's "People" (ui_mocap_people.h, plan RG4, PC): RGB MoCap's people list and Find person on the tab.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "i18n.h"
#include "io_npy.h"
#include "math3d.h"
#include "mocap_engine_scene.h"
#include "mocap_people.h"
#include "mocap_session.h"
#include "ui.h"
#include "ui_mocap_people.h"
#include "ui_mocap_engine_body.h"
#include "viewtex.h"

static struct {
    // the boxes of each person (preview/tracking.npz), read once per group
    char boxes_root[MSP_PATH];
    int boxes_people;
    struct {
        int id;
        int frames;
        float* boxes; // frames x 4 (x1 y1 x2 y2, NaN when unseen), the group's working video pixels
    } box[MSP_MAX_PEOPLE];
    bool marking;  // SAM 3.1: clicks on the video mark people
    int selected;  // the list's row (highlighted over the video)
    char name_edit[MSP_MAX_PEOPLE][128];
    int name_edit_id[MSP_MAX_PEOPLE];
    // the armatures the people runs made, by group and person (the next take of a person replaces them)
    struct {
        char root[MSP_PATH];
        int person;
        char names[MSP_MAX_TAKES][64];
        int n;
    } made[MSP_MAX_PEOPLE];
    int nmade;
    int last[MSP_MAX_RUN]; // objects of the last run (the smoke test)
    int nlast;
} g_mp;

static uint32_t hex_color(const char* hex, int alpha) {
    unsigned v = hex && hex[0] == '#' ? (unsigned)strtoul(hex + 1, NULL, 16) : 0xb5b5b5u;
    unsigned r = (v >> 16) & 255, g = (v >> 8) & 255, b = v & 255;
    return (uint32_t)alpha << 24 | b << 16 | g << 8 | r; // ImGui's ABGR
}

static void help(const char* text) {
    if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) igSetTooltip("%s", text);
}

// --- Boxes ---------------------------------------------------------------------------------------------------------------
static void boxes_free(void) {
    for (int i = 0; i < g_mp.boxes_people; i++) free(g_mp.box[i].boxes), g_mp.box[i].boxes = NULL;
    g_mp.boxes_people = 0;
    g_mp.boxes_root[0] = 0;
}

static void boxes_load(const MsPeople* p) {
    char key[MSP_PATH];
    snprintf(key, sizeof key, "%s#%d#%s", p->root, p->count, p->count ? p->people[0].preview : "");
    if (!strcmp(key, g_mp.boxes_root)) return;
    boxes_free();
    snprintf(g_mp.boxes_root, sizeof g_mp.boxes_root, "%s", key);
    for (int i = 0; i < p->count && g_mp.boxes_people < MSP_MAX_PEOPLE; i++) {
        char path[MSP_PATH + 32], err[256];
        snprintf(path, sizeof path, "%s/tracking.npz", p->people[i].preview);
        TlNpz z;
        int at = g_mp.boxes_people++;
        g_mp.box[at].id = p->people[i].id, g_mp.box[at].frames = 0, g_mp.box[at].boxes = NULL;
        if (!npz_read_file(path, &z, err, sizeof err)) continue;
        const TlNpy* b = npz_get(&z, "boxes");
        if (b && b->ndim == 2 && b->shape[1] == 4 && b->data) {
            g_mp.box[at].frames = (int)b->shape[0];
            g_mp.box[at].boxes = (float*)malloc(sizeof(float) * b->count);
            if (g_mp.box[at].boxes) memcpy(g_mp.box[at].boxes, b->data, sizeof(float) * b->count);
        }
        npz_free(&z);
    }
}

void ui_mocap_people_overlay(App* app, MocapSession* ms, float x, float y, float w, float h, double t) {
    (void)app;
    MsPeople* p = ms->people;
    if (!p) return;
    ImDrawList* dl = igGetWindowDrawList();
    float sc = app->ui_scale;
    if (msp_active(ms) && p->width > 0 && p->height > 0) {
        boxes_load(p);
        int k = (int)floor((t - p->start) * p->fps + 1e-6);
        float sx = w / (float)p->width, sy = h / (float)p->height;
        for (int i = 0; i < g_mp.boxes_people; i++) {
            if (!g_mp.box[i].boxes || k < 0 || k >= g_mp.box[i].frames) continue;
            const float* b = g_mp.box[i].boxes + (size_t)k * 4;
            if (!(b[0] == b[0]) || !(b[2] == b[2])) continue; // NaN: not seen on this frame
            const MspPerson* q = msp_person(ms, g_mp.box[i].id);
            if (!q) continue;
            bool sel = q->id == g_mp.selected;
            uint32_t col = hex_color(q->color, q->checked ? 255 : 140);
            ImVec2_c a = V2(x + b[0] * sx, y + b[1] * sy), c = V2(x + b[2] * sx, y + b[3] * sy);
            ImDrawList_AddRect(dl, a, c, col, 0, (sel ? 3.0f : q->checked ? 2.0f : 1.0f) * sc, 0);
            ImVec2_c ts = igCalcTextSize(q->name, NULL, false, -1);
            ImDrawList_AddRectFilled(dl, V2(a.x, a.y - ts.y - 4 * sc), V2(a.x + ts.x + 8 * sc, a.y), hex_color(q->color, 200), 0, 0);
            ImDrawList_AddText_Vec2(dl, V2(a.x + 4 * sc, a.y - ts.y - 2 * sc), 0xFF000000, q->name, NULL);
        }
    }
    if (!p->sam31) return;
    // SAM 3.1's marks: the torso of each person to follow, all on one frame (sam31_prompt_ui.PromptDialog)
    if (g_mp.marking && !ms_busy(ms) && igIsWindowHovered(0)) {
        ImVec2_c m = igGetMousePos();
        bool inside = m.x >= x && m.x < x + w && m.y >= y && m.y < y + h;
        if (inside && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && p->npoints < MSP_MAX_POINTS) {
            if (p->npoints && fabs(t - p->mark_time) > 0.5 / (p->fps > 0 ? p->fps : 30.0)) p->npoints = 0; // another frame: start over
            float u = (m.x - x) / w, v = (m.y - y) / h;
            p->points[p->npoints][0] = fminf(0.999999f, fmaxf(0.0f, u));
            p->points[p->npoints][1] = fminf(0.999999f, fmaxf(0.0f, v));
            p->npoints++;
            p->mark_time = t;
        } else if (inside && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) && p->npoints > 0)
            p->npoints--;
    }
    for (int i = 0; i < p->npoints; i++) {
        ImVec2_c c = V2(x + p->points[i][0] * w, y + p->points[i][1] * h);
        ImDrawList_AddCircleFilled(dl, c, 6 * sc, 0xFF40E040, 16);
        ImDrawList_AddCircle(dl, c, 6 * sc, 0xFF000000, 16, 1.5f * sc);
        char n[8];
        snprintf(n, sizeof n, "%d", i + 1);
        ImDrawList_AddText_Vec2(dl, V2(c.x + 8 * sc, c.y - 8 * sc), 0xFF40E040, n, NULL);
    }
    if (g_mp.marking) {
        const char* tip = TR("Clique no tronco de cada pessoa (botão direito tira a última marca).");
        ImDrawList_AddText_Vec2(dl, V2(x + 6 * sc, y + h - igGetTextLineHeight() - 6 * sc), 0xFF40E040, tip, NULL);
    }
}

// --- The panel -----------------------------------------------------------------------------------------------------------
static void thumbnail(App* app, const MspPerson* q, float tw, float th, bool selected) {
    char path[MSP_PATH + 32];
    snprintf(path, sizeof path, "%s/thumbnail.png", q->preview);
    ImVec2_c p = igGetCursorScreenPos();
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, p, V2(p.x + tw, p.y + th), 0xFF202020, 0, 0);
    int w = 0, h = 0;
    VkDescriptorSet set = viewtex_imgui_image(&app->renderer.viewtex, &app->vk, path, &w, &h);
    if (set && w > 0 && h > 0) {
        float s = fminf(tw / (float)w, th / (float)h), dw = (float)w * s, dh = (float)h * s;
        float x = p.x + (tw - dw) * 0.5f, y = p.y + (th - dh) * 0.5f;
        ImTextureRef_c ref;
        ref._TexData = NULL;
        ref._TexID = (ImTextureID)(uintptr_t)set;
        ImDrawList_AddImage(dl, ref, V2(x, y), V2(x + dw, y + dh), V2(0, 1), V2(1, 0), 0xFFFFFFFF); // stored bottom up, as the video
    }
    ImDrawList_AddRect(dl, p, V2(p.x + tw, p.y + th), selected ? 0xFFFFFFFF : hex_color(q->color, 255), 0, selected ? 3.0f : 2.0f, 0);
    igDummy(V2(tw, th));
}

static void person_row(App* app, MocapSession* ms, MspPerson* q, int row, float sc, bool busy) {
    igPushID_Int(q->id);
    float tw = 40 * sc, th = 60 * sc;
    thumbnail(app, q, tw, th, g_mp.selected == q->id);
    if (igIsItemClicked(0)) g_mp.selected = q->id;
    igSameLine(0, 6 * sc);
    igBeginGroup();
    igBeginDisabled(busy);
    bool on = q->checked;
    if (igCheckbox("##on", &on)) msp_set_checked(ms, q->id, on);
    help(TR("As pessoas marcadas são reconstruídas (e exportadas)."));
    igSameLine(0, 4 * sc);
    float rgb[3];
    unsigned v = (unsigned)strtoul(q->color + 1, NULL, 16);
    rgb[0] = (float)((v >> 16) & 255) / 255.0f, rgb[1] = (float)((v >> 8) & 255) / 255.0f, rgb[2] = (float)(v & 255) / 255.0f;
    if (igColorEdit3("##color", rgb, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) {
        char hex[8];
        snprintf(hex, sizeof hex, "#%02x%02x%02x", (int)lroundf(rgb[0] * 255), (int)lroundf(rgb[1] * 255), (int)lroundf(rgb[2] * 255));
        msp_set_color(ms, q->id, hex);
    }
    help(TR("Cor da pessoa (caixa no vídeo e armature na cena)."));
    igSameLine(0, 4 * sc);
    if (g_mp.name_edit_id[row] != q->id) {
        snprintf(g_mp.name_edit[row], sizeof g_mp.name_edit[row], "%s", q->name);
        g_mp.name_edit_id[row] = q->id;
    }
    igSetNextItemWidth(-1);
    if (igInputText("##name", g_mp.name_edit[row], sizeof g_mp.name_edit[row], ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) ||
        igIsItemDeactivatedAfterEdit())
        msp_rename(ms, q->id, g_mp.name_edit[row]);
    if (!igIsItemActive() && strcmp(g_mp.name_edit[row], q->name)) snprintf(g_mp.name_edit[row], sizeof g_mp.name_edit[row], "%s", q->name);
    igEndDisabled();
    const MsPeople* p = ms->people;
    double fps = p->fps > 0 ? p->fps : 30;
    igTextDisabled(TR("%.1f–%.1f s, %d take(s)"), p->start + q->first / fps, p->start + q->last / fps, q->ntakes);
    igEndGroup();
    igPopID();
}

void ui_mocap_people_panel(App* app, MocapSession* ms, float trim0, float trim1, float sc) {
    MsPeople* p = msp_get(ms);
    if (!p) return;
    msp_poll_edits(ms);
    bool busy = ms_busy(ms);
    igSeparatorText(TR("Pessoas"));
    igBeginDisabled(busy);
    char why[256];
    bool sam_ok = msp_sam31_ready(ms, why, sizeof why);
    const char* methods[] = { TR("Padrão"), "SAM 3.1" };
    int m = p->sam31 ? 1 : 0;
    igSetNextItemWidth(-1);
    if (igCombo_Str_arr("##people_method", &m, methods, sam_ok || p->sam31 ? 2 : 1, 3)) p->sam31 = m == 1;
    help(sam_ok ? TR("Padrão: YOLO + BoT-SORT acham e seguem cada pessoa. SAM 3.1: segue quem o texto descreve ou quem você marcar no vídeo.")
                : why);
    if (p->sam31) {
        igSetNextItemWidth(-1);
        igInputTextWithHint("##sam_prompt", "person", p->prompt, sizeof p->prompt, 0, NULL, NULL);
        help(TR("O que o SAM 3.1 procura (em inglês; ex. person, dancer)."));
        igCheckbox(TR("Marcar no vídeo"), &g_mp.marking);
        help(TR("Ligado: cada clique no vídeo marca o tronco de uma pessoa a seguir (todas no mesmo quadro). Sem marcas: todas que o texto descreve."));
        if (p->npoints) {
            igSameLine(0, 8 * sc);
            if (igSmallButton(TR("Limpar marcas"))) p->npoints = 0;
            igTextDisabled(TR("%d marca(s) em %.2f s"), p->npoints, p->mark_time);
        }
    }
    if (igButton(TR("Achar pessoas"), V2(-1, 0))) {
        ms_set_video(ms, ms->video, trim0, trim1);
        g_mp.marking = false;
        msp_find(ms);
    }
    help(TR("Acha as pessoas do corte e segue cada uma (como o Find person do RGB MoCap). Depois marque quem reconstruir."));
    igEndDisabled();
    if (!msp_active(ms)) {
        igTextDisabled("%s", TR("Sem lista: Reconstruir 3D usa a pessoa principal."));
        return;
    }
    int checked = 0;
    for (int i = 0; i < p->count; i++) checked += p->people[i].checked;
    igTextDisabled(TR("%d pessoa(s), %d marcada(s)"), p->count, checked);
    float hgt = fminf((float)p->count, 4.5f) * (66 * sc) + 8 * sc;
    igBeginChild_Str("##people_list", V2(0, hgt), ImGuiChildFlags_Borders, 0);
    for (int i = 0; i < p->count; i++) person_row(app, ms, &p->people[i], i, sc, busy);
    igEndChild();
}

// --- Into the scene ------------------------------------------------------------------------------------------------------
static int object_named(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (!strcmp(s->objects[i].name, name)) return i;
    return -1;
}

// RGB MoCap's scene transform (row major, Y up) as the object's location and rotation in Tlender's axes: C T C^-1 with
// C (x, y, z) -> (x, -z, y)
static void place(Object* ob, const float T[16]) {
    static const float C[9] = { 1, 0, 0, 0, 0, -1, 0, 1, 0 };
    float R[9], CR[9], Rt[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) R[r * 3 + c] = T[r * 4 + c];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            float a = 0;
            for (int k = 0; k < 3; k++) a += C[r * 3 + k] * R[k * 3 + c];
            CR[r * 3 + c] = a;
        }
    for (int r = 0; r < 3; r++) // (C R) C^T
        for (int c = 0; c < 3; c++) {
            float a = 0;
            for (int k = 0; k < 3; k++) a += CR[r * 3 + k] * C[c * 3 + k];
            Rt[r * 3 + c] = a;
        }
    mat4 m = mat4_identity();
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) m.m[c * 4 + r] = Rt[r * 3 + c];
    float t[3] = { T[3], T[7], T[11] };
    ob->loc = v3(t[0], -t[2], t[1]);
    ob->rot = mat4_to_euler_xyz(m);
}

static int made_slot(const char* root, int person) {
    for (int i = 0; i < g_mp.nmade; i++)
        if (g_mp.made[i].person == person && !strcmp(g_mp.made[i].root, root)) return i;
    if (g_mp.nmade >= MSP_MAX_PEOPLE) return -1;
    int i = g_mp.nmade++;
    memset(&g_mp.made[i], 0, sizeof g_mp.made[i]);
    snprintf(g_mp.made[i].root, sizeof g_mp.made[i].root, "%s", root);
    g_mp.made[i].person = person;
    return i;
}

bool ui_mocap_people_result(App* app, MocapSession* ms) {
    MsPeople* p = ms->people;
    if (!p || p->finished == MSP_NONE) return false;
    MspMode done = p->finished;
    p->finished = MSP_NONE;
    if (done == MSP_FIND) {
        g_mp.selected = p->count ? p->people[0].id : 0;
        boxes_free();
        app_set_status(app, "%s", ms->status);
        return true;
    }
    Scene* s = &app->scene;
    // the previous armatures of every person this run made again give their place
    for (int t = 0; t < p->nplaced; t++) {
        int slot = made_slot(p->root, p->placed[t].person);
        if (slot < 0) continue;
        for (int k = 0; k < g_mp.made[slot].n; k++) {
            int o = object_named(s, g_mp.made[slot].names[k]);
            if (o >= 0) {
                scene_select_only(s, o);
                ui_mocap_body_select_with(app, o); // its boneco goes with it
                app_delete_selected_objects(app);
            }
        }
        g_mp.made[slot].n = 0;
    }
    int s0 = s->frame_start > 0 ? s->frame_start : 1;
    double fps = p->fps > 0 ? p->fps : 30;
    int offset = (int)lround((p->start - ms->start) * fps); // the scene's first frame is the trim's start
    int last_frame = s0, made = 0;
    float motion_fps = 0;
    char err[512] = "";
    g_mp.nlast = 0;
    for (int t = 0; t < p->nplaced; t++) {
        const MspPlaced* pl = &p->placed[t];
        MocapRigMotion mo;
        if (!mocap_rig_motion_load(pl->project, p->kind, &mo, err, sizeof err)) continue;
        int takes_of_person = 0, index = 0;
        for (int u = 0; u < p->nplaced; u++)
            if (p->placed[u].person == pl->person) {
                takes_of_person++;
                if (u < t) index++;
            }
        char name[64];
        if (takes_of_person > 1) snprintf(name, sizeof name, "%.40s (take %d)", pl->name, index + 1);
        else snprintf(name, sizeof name, "%.60s", pl->name);
        int start = s0 + offset + pl->first;
        MocapRigSceneOptions o = { name, start, true, false };
        int obj = mocap_rig_motion_to_scene(s, &mo, &o, err, sizeof err);
        if (obj >= 0) {
            Object* ob = &s->objects[obj];
            place(ob, pl->transform);
            uint32_t c = hex_color(pl->color, 255);
            ob->color[0] = (float)(c & 255) / 255.0f, ob->color[1] = (float)((c >> 8) & 255) / 255.0f, ob->color[2] = (float)((c >> 16) & 255) / 255.0f;
            int slot = made_slot(p->root, pl->person);
            if (slot >= 0 && g_mp.made[slot].n < MSP_MAX_TAKES) snprintf(g_mp.made[slot].names[g_mp.made[slot].n++], 64, "%s", ob->name);
            if (g_mp.nlast < MSP_MAX_RUN) g_mp.last[g_mp.nlast++] = obj;
            if (start + mo.frames - 1 > last_frame) last_frame = start + mo.frames - 1;
            motion_fps = mo.fps;
            made++;
            ui_mocap_body_result(app, obj, pl->project, p->kind, s->objects[obj].color, true); // each person's boneco, in its color
        }
        mocap_rig_motion_free(&mo);
    }
    if (!made) {
        app_set_status(app, TR("Mocap: nenhum take foi para a cena (%s)."), err);
        return true;
    }
    if (motion_fps > 0) s->fps = motion_fps;
    s->frame_start = s0, s->frame_end = last_frame, s->frame_current = s0;
    // the objects of this run selected (indices are stable now: nothing is deleted after they were made)
    scene_select_only(s, g_mp.last[0]);
    for (int i = 1; i < g_mp.nlast; i++) s->objects[g_mp.last[i]].selected = true;
    undo_push(app, N_("Mocap na cena"));
    app_evaluate(app);
    int unplaced = 0;
    for (int t = 0; t < p->nplaced; t++) unplaced += !p->placed[t].placed;
    if (unplaced)
        app_set_status(app, TR("Mocap: %d take(s) na cena; %d sem a posição da cena comum (%s)."), made, unplaced, p->placed[0].error);
    else app_set_status(app, TR("Mocap: %d take(s) na cena, cada pessoa onde o RGB MoCap a põe."), made);
    return true;
}

int ui_mocap_people_objects(const App* app, int* out, int cap) {
    int n = 0;
    for (int i = 0; i < g_mp.nlast && n < cap; i++)
        if (g_mp.last[i] < app->scene.object_count) out[n++] = g_mp.last[i];
    return n;
}
