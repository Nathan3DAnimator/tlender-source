// The NLA editor (ED_NLA, plan items M4a and I13; nla.h): the tracks of each object as rows, their strips as boxes over
// the frames. A strip is selected with a click, moved by dragging it (to another track of the same object by dropping
// it on that row) and edited in the panel on the right: action, scale, repeat, blend, extend, the blend in and out
// ramps, a keyed influence and the studio clip options (inertialization, Time Warp, matching a bone with the clip
// before, a sound). Push Down sends the action of the active layer to a new track.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature.h"
#include "audio.h"
#include "nla.h"
#include "platform.h"
#include "anim_ui.h"
#include "ui.h"

static const ImGuiWindowFlags AREA_WINDOW = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus;

enum { ROW_OBJECT = 0, ROW_BASE, ROW_TRACK };

typedef struct NlaRow {
    int kind, object, track;
} NlaRow;

static struct {
    float f0, f1;       // frames shown
    bool init;
    float scroll;
    bool only_selected;
    int track, strip;   // the active strip (-1: none)
    // Dragging a strip
    bool dragging, moved;
    int drag_track, drag_strip;
    float drag_offset;  // frames from the strip's start to the mouse when it was grabbed
    float time_value;   // the Time Warp field: the action frame to key
    float last_jump;    // what Match Bone last measured (-1: nothing yet)
    NlaRow* rows;
    int row_count, row_cap;
    int drawn_rows, drawn_strips; // what the last draw showed (ui_nla_stats)
    bool drawn_panel;
} g = { .track = -1, .strip = -1, .last_jump = -1.0f };

void ui_nla_set_active(int track, int strip) {
    g.track = track;
    g.strip = strip;
}

void ui_nla_stats(int* rows, int* strips, bool* panel) {
    *rows = g.drawn_rows;
    *strips = g.drawn_strips;
    *panel = g.drawn_panel;
}

static float fx(float x0, float x1, float frame) { return x0 + (frame - g.f0) / (g.f1 - g.f0) * (x1 - x0); }
static float xf(float x0, float x1, float x) { return g.f0 + (x - x0) / (x1 - x0) * (g.f1 - g.f0); }

static void row_add(int kind, int object, int track) {
    if (g.row_count >= g.row_cap) {
        int cap = g.row_cap ? g.row_cap * 2 : 64;
        NlaRow* r = realloc(g.rows, sizeof *r * (size_t)cap);
        if (!r) return;
        g.rows = r;
        g.row_cap = cap;
    }
    g.rows[g.row_count++] = (NlaRow){ kind, object, track };
}

// The objects with something to show (tracks or an action on some layer), each with its base action and its tracks,
// the top of the stack first.
static void build_rows(const Scene* s) {
    g.row_count = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (g.only_selected && !o->selected && i != s->active) continue;
        int nt = nla_object_track_count(s, i);
        bool action = false;
        for (int l = 0; l < s->layer_count && !action; l++) action = scene_action_c(s, o->layer_action[l]) != NULL;
        if (!nt && !action) continue;
        row_add(ROW_OBJECT, i, -1);
        row_add(ROW_BASE, i, -1);
        for (int k = nt - 1; k >= 0; k--) row_add(ROW_TRACK, i, nla_object_track(s, i, k));
    }
}

static NlaStrip* active_strip(Scene* s) {
    NlaTrack* t = nla_track(s, g.track);
    if (!t || g.strip < 0 || g.strip >= t->count) {
        g.track = g.strip = -1;
        return NULL;
    }
    return &t->strips[g.strip];
}

static void changed(App* app, const char* label) {
    app_anim_changed(app);
    undo_push(app, label);
}

// The object the header's buttons act on.
static int target_object(const App* app) {
    const Scene* s = &app->scene;
    if (app->mode == MODE_POSE && app->edit_object >= 0) return app->edit_object;
    return s->active >= 0 && s->active < s->object_count ? s->active : -1;
}

static void push_down(App* app) {
    Scene* s = &app->scene;
    int o = target_object(app);
    if (o < 0) return;
    int layer = scene_action_c(s, s->objects[o].layer_action[s->layer_active]) ? s->layer_active : 0;
    int t = nla_push_down(s, o, layer);
    if (t < 0) {
        app_set_status(app, "%s", TR("O objeto não tem ação na camada para empurrar"));
        return;
    }
    nla_select_all(s, -1, false);
    g.track = t;
    g.strip = 0;
    s->nla->tracks[t].strips[0].select = true;
    changed(app, N_("Empurrar ação para o NLA"));
}

// A strip of the action at the current frame: on the active strip's track when there is room, else on a new track.
static void add_strip(App* app, int action) {
    Scene* s = &app->scene;
    int o = target_object(app);
    if (o < 0) return;
    float start = (float)s->frame_current;
    const NlaTrack* at = nla_track_c(s, g.track);
    int t = at && at->object == o && !at->lock ? g.track : -1;
    int si = t >= 0 ? nla_strip_add(s, t, action, start) : -1;
    if (si < 0) {
        t = nla_track_add(s, o, NULL);
        si = t >= 0 ? nla_strip_add(s, t, action, start) : -1;
        if (si < 0 && t >= 0) nla_track_remove(s, t);
    }
    if (si < 0) return;
    nla_select_all(s, -1, false);
    g.track = t;
    g.strip = si;
    s->nla->tracks[t].strips[si].select = true;
    changed(app, N_("Nova strip NLA"));
}

// The view over every strip (the scene's range when there is none), with a margin.
static void frame_all(const Scene* s) {
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < nla_track_total(s); i++) {
        const NlaTrack* t = nla_track_c(s, i);
        for (int k = 0; k < t->count; k++) {
            lo = fminf(lo, t->strips[k].start);
            hi = fmaxf(hi, t->strips[k].end);
        }
    }
    if (lo > hi) {
        lo = (float)s->frame_start;
        hi = (float)s->frame_end;
    }
    float pad = fmaxf((hi - lo) * 0.15f, 5.0f);
    g.f0 = lo - pad;
    g.f1 = hi + pad;
}

static void header(App* app) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    if (ui_dropdown_button("##nla_marker_menu", 0, TR("Marcador"), 0.0f)) igOpenPopup_Str("##nla_marker_pop", 0);
    if (igBeginPopup("##nla_marker_pop", 0)) {
        ui_marker_menu(app, -1);
        igEndPopup();
    }
    igSameLine(0, 8 * sc);
    int o = target_object(app);
    igBeginDisabled(o < 0);
    if (ui_button(TR("Empurrar para baixo"), ICON_TRIA_DOWN, 0)) push_down(app);
    ui_anim_tooltip(app, "nla.push_down", NULL);
    anim_ui_drawn("nla.push_down", ABAR_NLA);
    igSameLine(0, 6 * sc);
    if (ui_button(TR("Faixa"), ICON_ADD, 0)) {
        int t = nla_track_add(s, o, NULL);
        if (t >= 0) changed(app, N_("Nova faixa NLA"));
    }
    ui_anim_tooltip(app, "nla.track_add", NULL);
    anim_ui_drawn("nla.track_add", ABAR_NLA);
    igSameLine(0, 6 * sc);
    if (ui_button(TR("Strip"), ICON_ADD, 0)) igOpenPopup_Str("##nla_add_strip", 0);
    ui_anim_tooltip(app, "nla.strip_add", NULL);
    anim_ui_drawn("nla.strip_add", ABAR_NLA);
    igEndDisabled();
    if (igBeginPopup("##nla_add_strip", 0)) {
        int n = 0;
        for (int i = 0; i < s->action_cap; i++) {
            const Action* a = &s->actions[i];
            if (!a->used || a->is_pose) continue;
            igPushID_Int(i);
            if (igMenuItem_Bool(a->name, NULL, false, true)) add_strip(app, i);
            igPopID();
            n++;
        }
        if (!n) igTextDisabled(TR("A cena não tem ações"));
        igEndPopup();
    }
    igSameLine(0, 12 * sc);
    igCheckbox(TR("Só selecionados"), &g.only_selected);
    ui_anim_tooltip(app, "nla.only_sel", NULL);
    anim_ui_drawn("nla.only_sel", ABAR_NLA);
    igSameLine(0, 12 * sc);
    if (ui_icon_button("##nla_frame_all", ICON_VIEW_SELECTED, false, NULL)) frame_all(s);
    ui_anim_tooltip(app, "nla.frame_all", NULL);
    anim_ui_drawn("nla.frame_all", ABAR_NLA);
}

// --- The panel of the active strip ----------------------------------------------------------------------------------

static bool field_done(void) { return igIsItemDeactivatedAfterEdit(); }

static void strip_panel(App* app, float w) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    NlaStrip* st = active_strip(s);
    if (!st) {
        igTextDisabled(TR("Nenhuma strip selecionada"));
        return;
    }
    int track = g.track, strip = g.strip, object = s->nla->tracks[track].object;
    bool live = false, done = false;
    igPushItemWidth(w - 110 * sc);
    igInputText(TR("Nome"), st->name, sizeof st->name, 0, NULL, NULL);
    done |= field_done();
    const Action* act = scene_action_c(s, st->action);
    if (igBeginCombo(TR("Ação"), act ? act->name : TR("(sem ação)"), 0)) {
        for (int i = 0; i < s->action_cap; i++) {
            const Action* a = &s->actions[i];
            if (!a->used || a->is_pose) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(a->name, i == st->action, 0, V2(0, 0))) {
                st->action = i;
                action_clip_range(a, &st->act_start, &st->act_end);
                nla_strip_set_repeat(s, track, strip, st->repeat); // the length again, stopping at the next strip
                done = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    float start = st->start;
    if (igDragFloat(TR("Início"), &start, 0.25f, -1e6f, 1e6f, "%.2f", 0)) {
        nla_strip_move(s, track, strip, start);
        live = true;
    }
    done |= field_done();
    igBeginDisabled(true);
    float end = st->end;
    igDragFloat(TR("Fim"), &end, 0, 0, 0, "%.2f", 0);
    igEndDisabled();
    float range[2] = { st->act_start, st->act_end };
    if (igDragFloat2(TR("Trecho da ação"), range, 0.25f, -1e6f, 1e6f, "%.2f", 0) && range[1] > range[0]) {
        st->act_start = range[0];
        st->act_end = range[1];
        nla_strip_set_repeat(s, track, strip, st->repeat);
        live = true;
    }
    done |= field_done();
    float scale = st->scale, repeat = st->repeat;
    if (igDragFloat(TR("Escala"), &scale, 0.01f, 0.0001f, 1000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
        nla_strip_set_scale(s, track, strip, scale);
        live = true;
    }
    done |= field_done();
    if (igDragFloat(TR("Repetir"), &repeat, 0.02f, 0.01f, 1000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
        nla_strip_set_repeat(s, track, strip, repeat);
        live = true;
    }
    done |= field_done();
    const char* blends[NLA_BLEND_COUNT];
    for (int i = 0; i < NLA_BLEND_COUNT; i++) blends[i] = TR(nla_blend_name(i));
    if (igCombo_Str_arr(TR("Mistura"), &st->blend, blends, NLA_BLEND_COUNT, -1)) done = true;
    const char* extends[NLA_EXTEND_COUNT];
    for (int i = 0; i < NLA_EXTEND_COUNT; i++) extends[i] = TR(nla_extend_name(i));
    if (igCombo_Str_arr(TR("Extrapolação"), &st->extend, extends, NLA_EXTEND_COUNT, -1)) done = true;
    igSetItemTooltip(TR("Fora da strip: segura o primeiro e o último quadro, só o último, ou não vale nada"));
    float len = st->end - st->start;
    live |= igDragFloat(TR("Entrada da mistura"), &st->blend_in, 0.1f, 0.0f, len, TR("%.1f quadros"), ImGuiSliderFlags_AlwaysClamp);
    done |= field_done();
    live |= igDragFloat(TR("Saída da mistura"), &st->blend_out, 0.1f, 0.0f, len, TR("%.1f quadros"), ImGuiSliderFlags_AlwaysClamp);
    done |= field_done();
    const char* enters[NLA_ENTER_COUNT] = { TR("Mistura gradual"), TR("Inercialização") };
    if (igCombo_Str_arr(TR("Tipo de entrada"), &st->enter, enters, NLA_ENTER_COUNT, -1)) done = true;
    igSetItemTooltip(TR("Inercialização: a strip entra inteira e a diferença para a pose anterior some ao longo da Entrada da mistura"));
    if (igCheckbox(TR("Invertida"), &st->reversed)) done = true;
    igSameLine(0, 12 * sc);
    if (igCheckbox(TR("Muda"), &st->mute)) done = true;

    igSeparatorText(TR("Influência"));
    if (igCheckbox(TR("Influência animada"), &st->use_influence)) done = true;
    igSetItemTooltip(TR("A influência é o valor abaixo (ou as suas keys) em vez das rampas de entrada e saída"));
    if (st->use_influence) {
        float frame = (float)s->frame_current;
        float inf = st->influence_curve.count ? fcurve_eval(&st->influence_curve, frame) : st->influence;
        if (igSliderFloat("##nla_inf", &inf, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
            st->influence = inf;
            if (fcurve_find_key(&st->influence_curve, frame) >= 0) fcurve_insert(&st->influence_curve, frame, inf);
            live = true;
        }
        done |= field_done();
        igSameLine(0, 4 * sc);
        if (ui_icon_button("##nla_inf_key", ICON_KEYFRAME, fcurve_find_key(&st->influence_curve, frame) >= 0, TR("Inserir key da influência"))) {
            fcurve_insert(&st->influence_curve, frame, inf);
            done = true;
        }
        if (st->influence_curve.count) {
            igSameLine(0, 4 * sc);
            if (ui_icon_button("##nla_inf_clear", ICON_TRASH, false, TR("Remover as keys da influência"))) {
                fcurve_free(&st->influence_curve);
                fcurve_init(&st->influence_curve, "", CH_PROP, "influence");
                done = true;
            }
            igTextDisabled(TR("%d keys"), st->influence_curve.count);
        }
    }

    igSeparatorText(TR("Clipe de estúdio"));
    if (igCheckbox(TR("Time Warp"), &st->use_time)) {
        if (st->use_time) nla_strip_time_warp_init(st);
        done = true;
    }
    igSetItemTooltip(TR("O quadro da ação vem de uma curva sobre os quadros da cena: acelera, freia, congela ou volta no tempo"));
    if (st->use_time) {
        float frame = (float)s->frame_current;
        if (igIsWindowAppearing() || !igIsAnyItemActive()) g.time_value = nla_strip_time(st, frame);
        igDragFloat(TR("Quadro da ação"), &g.time_value, 0.1f, -1e6f, 1e6f, "%.2f", 0);
        igSameLine(0, 4 * sc);
        if (ui_icon_button("##nla_time_key", ICON_KEYFRAME, fcurve_find_key(&st->time_curve, frame) >= 0,
                           TR("Key do quadro da ação no quadro atual"))) {
            fcurve_insert(&st->time_curve, frame, g.time_value);
            done = true;
        }
        if (igCheckbox(TR("Cíclico"), &st->time_cyclic)) done = true;
        igTextDisabled(TR("%d keys"), st->time_curve.count);
    }
    Armature* arm = anim_object_armature(s, object);
    if (arm) {
        if (igBeginCombo(TR("Casar osso"), st->match_bone[0] ? st->match_bone : TR("(nenhum)"), 0)) {
            if (igSelectable_Bool(TR("(nenhum)"), !st->match_bone[0], 0, V2(0, 0))) {
                nla_strip_match_bone(s, track, strip, "");
                g.last_jump = -1.0f;
                done = true;
            }
            for (int b = 0; b < arm->bone_count; b++) {
                igPushID_Int(b);
                if (igSelectable_Bool(arm->bones[b].name, strcmp(arm->bones[b].name, st->match_bone) == 0, 0, V2(0, 0))) {
                    g.last_jump = nla_strip_match_bone(s, track, strip, arm->bones[b].name);
                    done = true;
                }
                igPopID();
            }
            igEndCombo();
        }
        igSetItemTooltip(TR("O clipe ganha o deslocamento que deixa este osso, no primeiro quadro, onde o clipe anterior o deixou"));
        if (st->match_bone[0]) {
            if (ui_button(TR("Casar de novo"), ICON_REFRESH, 0)) {
                char bone[TL_CURVE_BONE_LEN];
                snprintf(bone, sizeof bone, "%s", st->match_bone);
                g.last_jump = nla_strip_match_bone(s, track, strip, bone);
                done = true;
            }
            if (g.last_jump >= 0.0f) {
                igSameLine(0, 6 * sc);
                igTextDisabled(TR("salto corrigido: %.3f m"), g.last_jump);
            }
        }
    }
    igInputText(TR("Som"), st->sound, sizeof st->sound, 0, NULL, NULL);
    done |= field_done();
    igSameLine(0, 4 * sc);
    if (ui_icon_button("##nla_sound_pick", ICON_FILE_OPEN, false, TR("Escolher o arquivo de som do clipe"))) {
        char path[TL_NLA_SOUND_LEN];
        if (platform_file_dialog_ext(app->window, false, TR("Arquivos de som"), audio_file_extensions(), path, sizeof path)) {
            snprintf(st->sound, sizeof st->sound, "%s", path);
            done = true;
        }
    }
    if (st->sound[0]) {
        live |= igSliderFloat(TR("Volume"), &st->sound_volume, 0.0f, 2.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        done |= field_done();
    }
    igPopItemWidth();
    if (live) app_anim_changed(app);
    if (done) changed(app, N_("Editar strip"));
}

// --- The list of tracks -------------------------------------------------------------------------------------------------

static void track_row(App* app, const NlaRow* r, float x, float y, float w, float h) {
    Scene* s = &app->scene;
    float sc = app->ui_scale, bw = h; // square icon buttons
    NlaTrack* t = nla_track(s, r->track);
    igPushID_Int(r->track);
    igSetCursorScreenPos(V2(x + 14 * sc, y));
    igSetNextItemWidth(w - 14 * sc - bw * 6 - 8 * sc);
    igInputText("##tname", t->name, sizeof t->name, 0, NULL, NULL);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Faixa NLA"));
    float bx = x + w - bw * 6 - 4 * sc;
    igSetCursorScreenPos(V2(bx, y));
    if (ui_icon_button_ex("##mute", t->mute ? ICON_SPEAKER_OFF : ICON_SPEAKER, t->mute, TR("Faixa muda"), bw, h, icon_size(), 0, g_theme.sel)) {
        t->mute = !t->mute;
        changed(app, N_("Faixa NLA"));
    }
    igSetCursorScreenPos(V2(bx + bw, y));
    if (ui_icon_button_ex("##solo", ICON_SOLO, t->solo, TR("Solo: só esta faixa do objeto vale"), bw, h, icon_size(), 0, g_theme.sel)) {
        t->solo = !t->solo;
        changed(app, N_("Faixa NLA"));
    }
    igSetCursorScreenPos(V2(bx + bw * 2, y));
    if (ui_icon_button_ex("##lock", t->lock ? ICON_LOCKED : ICON_UNLOCKED, t->lock, TR("Travar a faixa"), bw, h, icon_size(), 0, g_theme.sel)) {
        t->lock = !t->lock;
        undo_push(app, N_("Faixa NLA"));
    }
    igSetCursorScreenPos(V2(bx + bw * 3, y));
    int move = 0;
    if (ui_icon_button_ex("##up", ICON_TRIA_UP, false, TR("Subir a faixa na pilha"), bw, h, icon_size(), 0, g_theme.sel)) move = 1;
    igSetCursorScreenPos(V2(bx + bw * 4, y));
    if (ui_icon_button_ex("##down", ICON_TRIA_DOWN, false, TR("Descer a faixa na pilha"), bw, h, icon_size(), 0, g_theme.sel)) move = -1;
    igSetCursorScreenPos(V2(bx + bw * 5, y));
    bool remove = ui_icon_button_ex("##del", ICON_TRASH, false, TR("Excluir a faixa e as suas strips"), bw, h, icon_size(), 0, g_theme.sel);
    igPopID();
    if (move && nla_track_move(s, r->track, move) >= 0) {
        g.track = g.strip = -1;
        changed(app, N_("Mover faixa NLA"));
    }
    if (remove) {
        nla_track_remove(s, r->track);
        g.track = g.strip = -1;
        changed(app, N_("Excluir faixa NLA"));
    }
}

// --- Strips -------------------------------------------------------------------------------------------------------------

static void draw_strip(ImDrawList* dl, const Scene* s, const NlaTrack* t, int k, float x0, float x1, float y, float h, float sc,
                       bool active) {
    const NlaStrip* st = &t->strips[k];
    float a = fx(x0, x1, st->start), b = fx(x0, x1, st->end);
    if (b < x0 || a > x1) return;
    bool off = st->mute || t->mute || !scene_action_c(s, st->action);
    ImU32 fill = st->select ? COL32(226, 150, 60, off ? 110 : 230) : COL32(70, 130, 150, off ? 90 : 220);
    ImU32 line = active ? COL32(255, 255, 255, 255) : COL32(20, 20, 20, 255);
    ImDrawList_AddRectFilled(dl, V2(a, y + 2 * sc), V2(b, y + h - 2 * sc), fill, 3 * sc, 0);
    // The ramps of the influence, the repeats
    if (!st->use_influence) {
        ImU32 ramp = COL32(255, 255, 255, 90);
        if (st->blend_in > 0.0f)
            ImDrawList_AddTriangleFilled(dl, V2(a, y + 2 * sc), V2(fx(x0, x1, st->start + st->blend_in), y + 2 * sc), V2(a, y + h - 2 * sc),
                                         st->enter == NLA_ENTER_INERTIAL ? COL32(120, 220, 255, 110) : ramp);
        if (st->blend_out > 0.0f)
            ImDrawList_AddTriangleFilled(dl, V2(b, y + 2 * sc), V2(fx(x0, x1, st->end - st->blend_out), y + 2 * sc), V2(b, y + h - 2 * sc), ramp);
    }
    float unit = (st->end - st->start) / st->repeat;
    for (int r = 1; r < (int)ceilf(st->repeat) && unit > 0.0f; r++) {
        float rx = fx(x0, x1, st->start + unit * (float)r);
        ImDrawList_AddLine(dl, V2(rx, y + 4 * sc), V2(rx, y + h - 4 * sc), COL32(0, 0, 0, 120), 1.0f);
    }
    ImDrawList_AddRect(dl, V2(a, y + 2 * sc), V2(b, y + h - 2 * sc), line, 3 * sc, active ? 2.0f : 1.0f, 0);
    if (b - a > 24 * sc) {
        ImDrawList_PushClipRect(dl, V2(a < x0 ? x0 : a, y), V2(b > x1 ? x1 : b, y + h), true);
        float tx = (a < x0 ? x0 : a) + 5 * sc;
        ImDrawList_AddText_Vec2(dl, V2(tx, y + (h - igGetTextLineHeight()) * 0.5f), COL32(255, 255, 255, off ? 140 : 255), st->name, NULL);
        ImDrawList_PopClipRect(dl);
    }
}

// The part of a row a held strip fills (what plays there when no strip is over the frame).
static void draw_holds(ImDrawList* dl, const NlaTrack* t, float x0, float x1, float y, float h, float sc) {
    ImU32 col = COL32(70, 130, 150, 50);
    for (int k = 0; k < t->count; k++) {
        const NlaStrip* st = &t->strips[k];
        if (st->extend == NLA_EXTEND_NOTHING) continue;
        float to = k + 1 < t->count ? fx(x0, x1, t->strips[k + 1].start) : x1;
        float from = fx(x0, x1, st->end);
        if (to > from) ImDrawList_AddRectFilled(dl, V2(from, y + 5 * sc), V2(to, y + h - 5 * sc), col, 0, 0);
        if (k == 0 && st->extend == NLA_EXTEND_HOLD) ImDrawList_AddRectFilled(dl, V2(x0, y + 5 * sc), V2(fx(x0, x1, st->start), y + h - 5 * sc), col, 0, 0);
    }
}

static void strip_menu(App* app) {
    Scene* s = &app->scene;
    if (!igBeginPopup("##nla_strip_menu", 0)) return;
    NlaStrip* st = active_strip(s);
    if (!st) {
        igCloseCurrentPopup();
        igEndPopup();
        return;
    }
    if (ui_menu_item_text(ICON_DUPLICATE, TR("Duplicar"), NULL, false, true)) {
        int t = nla_strip_duplicate(s, g.track, g.strip);
        if (t >= 0) {
            nla_select_all(s, -1, false);
            g.track = t;
            g.strip = 0;
            s->nla->tracks[t].strips[0].select = true;
            changed(app, N_("Duplicar strip"));
        }
    }
    float frame = (float)s->frame_current;
    bool inside = frame > st->start && frame < st->end;
    if (ui_menu_item_text(ICON_SEQ_CUT, TR("Dividir no quadro atual"), NULL, false, inside) &&
        nla_strip_split(s, g.track, g.strip, frame))
        changed(app, N_("Dividir strip"));
    if (ui_menu_item_text(ICON_EDIT_MODE, TR("Editar na camada base"), NULL, false, true)) {
        if (nla_strip_to_base(s, g.track, g.strip)) {
            g.track = g.strip = -1;
            changed(app, N_("Strip para a camada base"));
        } else {
            app_set_status(app, "%s", TR("A camada base do objeto já tem uma ação: empurre-a para baixo antes"));
        }
    }
    igSeparator();
    if (ui_menu_item_text(ICON_TRASH, TR("Excluir"), NULL, false, true)) {
        nla_strip_remove(s, g.track, g.strip);
        g.track = g.strip = -1;
        changed(app, N_("Excluir strip"));
    }
    igEndPopup();
}

void ui_draw_nla(App* app, float x, float y, float w, float h) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("NLA"), "nla", x, y, w, h, AREA_WINDOW)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    if (!g.init) {
        frame_all(s);
        g.init = true;
    }
    header(app);
    build_rows(s);
    active_strip(s); // drops an active strip that is gone

    ImVec2_c p0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 120 * sc || avail.y < 40 * sc) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    float panel_w = avail.x > 760 * sc ? 290.0f * sc : 0.0f;
    float list_w = fminf(250.0f * sc, (avail.x - panel_w) * 0.45f), row_h = igGetFrameHeight();
    float lh = igGetTextLineHeight(), ruler_h = lh + 4 * sc;
    float kx0 = p0.x + list_w, kx1 = p0.x + avail.x - panel_w, ky0 = p0.y, ky1 = p0.y + avail.y;
    float rows_y0 = ky0 + ruler_h;
    ImGuiIO* io = igGetIO_Nil();
    ImDrawList* dl = igGetWindowDrawList();

    // The frames: an invisible button takes the mouse over the strips
    igSetCursorScreenPos(V2(kx0, ky0));
    igInvisibleButton("##nla_frames", V2(kx1 - kx0, ky1 - ky0),
                      ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = igIsItemHovered(0), active = igIsItemActive();
    float mouse_frame = xf(kx0, kx1, io->MousePos.x);
    if (hovered && !io->WantTextInput && input_action(app, KM_AE_MARKER_CAMERA)) app_marker_camera_bind(app); // Ctrl+B, as Blender's NLA
    if (hovered && io->MouseWheel != 0.0f) { // zoom about the mouse
        float k = io->MouseWheel > 0 ? 0.85f : 1.0f / 0.85f;
        float span = (g.f1 - g.f0) * k;
        if (span > 2.0f && span < 1e6f) {
            g.f0 = mouse_frame - (mouse_frame - g.f0) * k;
            g.f1 = g.f0 + span;
        }
    }
    if (active && igIsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) { // pan
        float df = -io->MouseDelta.x / (kx1 - kx0) * (g.f1 - g.f0);
        g.f0 += df;
        g.f1 += df;
        g.scroll -= io->MouseDelta.y;
    }
    float content_h = (float)g.row_count * row_h, view_h = ky1 - rows_y0;
    if (g.scroll > content_h - view_h) g.scroll = content_h - view_h;
    if (g.scroll < 0.0f) g.scroll = 0.0f;

    // Ruler and grid
    ImDrawList_AddRectFilled(dl, V2(kx0, ky0), V2(kx1, ky1), COL32(0, 0, 0, 40), 0, 0);
    float ppf = (kx1 - kx0) / (g.f1 - g.f0);
    float step = 1.0f;
    static const float steps[] = { 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000 };
    for (int i = 0; i < (int)(sizeof steps / sizeof steps[0]); i++) {
        step = steps[i];
        if (step * ppf >= 60.0f * sc) break;
    }
    ImDrawList_PushClipRect(dl, V2(kx0, ky0), V2(kx1, ky1), true);
    for (float f = floorf(g.f0 / step) * step; f <= g.f1; f += step) {
        float gx = fx(kx0, kx1, f);
        ImDrawList_AddLine(dl, V2(gx, ky0), V2(gx, ky1), COL32(255, 255, 255, 22), 1.0f);
        char lab[24];
        snprintf(lab, sizeof lab, "%d", (int)f);
        ImDrawList_AddText_Vec2(dl, V2(gx + 3 * sc, ky0 + 2 * sc), COL32(200, 200, 200, 200), lab, NULL);
    }
    // The scene range a little lighter
    ImDrawList_AddRectFilled(dl, V2(fx(kx0, kx1, (float)s->frame_start), rows_y0), V2(fx(kx0, kx1, (float)s->frame_end), ky1),
                             COL32(255, 255, 255, 8), 0, 0);
    ImDrawList_PopClipRect(dl);

    // Rows: strips on the right, names and buttons on the left
    int hit_track = -1, hit_strip = -1, hover_row = -1;
    g.drawn_rows = g.drawn_strips = 0;
    g.drawn_panel = false;
    ImDrawList_PushClipRect(dl, V2(p0.x, rows_y0), V2(kx1, ky1), true);
    for (int i = 0; i < g.row_count; i++) {
        const NlaRow* r = &g.rows[i];
        float ry = rows_y0 + (float)i * row_h - g.scroll;
        if (ry + row_h < rows_y0 || ry > ky1) continue;
        if (io->MousePos.y >= ry && io->MousePos.y < ry + row_h) hover_row = i;
        g.drawn_rows++;
        if (r->kind == ROW_OBJECT) {
            ImDrawList_AddRectFilled(dl, V2(p0.x, ry), V2(kx1, ry + row_h), COL32(70, 100, 150, 60), 0, 0);
            ImDrawList_AddText_Vec2(dl, V2(p0.x + 4 * sc, ry + (row_h - lh) * 0.5f), COL32(255, 255, 255, 255), s->objects[r->object].name, NULL);
        } else if (r->kind == ROW_BASE) {
            // The action the layers play over the stack (Blender's active action)
            const Action* a = scene_action_c(s, s->objects[r->object].layer_action[0]);
            char lab[160];
            snprintf(lab, sizeof lab, "%s: %s", TR("Ação ativa"), a ? a->name : TR("(sem ação)"));
            ImDrawList_AddText_Vec2(dl, V2(p0.x + 14 * sc, ry + (row_h - lh) * 0.5f), COL32(240, 170, 80, 255), lab, NULL);
            float a0 = 0, a1 = 0;
            if (a && action_key_range(a, &a0, &a1)) {
                float ax = fx(kx0, kx1, a0), bx = fx(kx0, kx1, a1 > a0 ? a1 : a0 + 1.0f);
                ImDrawList_PushClipRect(dl, V2(kx0, ry), V2(kx1, ry + row_h), true);
                ImDrawList_AddRectFilled(dl, V2(ax, ry + 5 * sc), V2(bx, ry + row_h - 5 * sc), COL32(240, 170, 80, 90), 2 * sc, 0);
                ImDrawList_PopClipRect(dl);
            }
        } else {
            const NlaTrack* t = nla_track_c(s, r->track);
            if (i & 1) ImDrawList_AddRectFilled(dl, V2(kx0, ry), V2(kx1, ry + row_h), COL32(255, 255, 255, 6), 0, 0);
            ImDrawList_PushClipRect(dl, V2(kx0, ry), V2(kx1, ry + row_h), true);
            draw_holds(dl, t, kx0, kx1, ry, row_h, sc);
            for (int k = 0; k < t->count; k++) {
                draw_strip(dl, s, t, k, kx0, kx1, ry, row_h, sc, r->track == g.track && k == g.strip);
                g.drawn_strips++;
                if (hovered && hover_row == i && mouse_frame >= t->strips[k].start && mouse_frame <= t->strips[k].end) {
                    hit_track = r->track;
                    hit_strip = k;
                }
            }
            ImDrawList_PopClipRect(dl);
        }
    }
    ImDrawList_PopClipRect(dl);

    // The mouse on the frames: scrub on the ruler, select and drag strips
    bool on_ruler = io->MousePos.y < rows_y0;
    if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
        if (on_ruler) {
            app_set_frame(app, (int)floorf(mouse_frame + 0.5f));
        } else if (hit_track >= 0) {
            NlaTrack* t = nla_track(s, hit_track);
            if (!io->KeyShift) nla_select_all(s, -1, false);
            t->strips[hit_strip].select = io->KeyShift ? !t->strips[hit_strip].select : true;
            g.track = hit_track;
            g.strip = hit_strip;
            g.last_jump = -1.0f;
            if (!t->lock) {
                g.dragging = true;
                g.moved = false;
                g.drag_track = hit_track;
                g.drag_strip = hit_strip;
                g.drag_offset = mouse_frame - t->strips[hit_strip].start;
            }
        } else {
            nla_select_all(s, -1, false);
            g.track = g.strip = -1;
        }
    }
    if (active && on_ruler && !g.dragging && igIsMouseDragging(ImGuiMouseButton_Left, 0.0f))
        app_set_frame(app, (int)floorf(mouse_frame + 0.5f));
    if (g.dragging) {
        NlaTrack* t = nla_track(s, g.drag_track);
        if (!t || g.drag_strip >= t->count || !igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            // Dropped: on another track of the same object it changes tracks
            if (t && g.drag_strip < t->count && hover_row >= 0 && g.rows[hover_row].kind == ROW_TRACK &&
                g.rows[hover_row].track != g.drag_track) {
                int at = nla_strip_to_track(s, g.drag_track, g.drag_strip, g.rows[hover_row].track);
                if (at >= 0) {
                    g.track = g.rows[hover_row].track;
                    g.strip = at;
                    g.moved = true;
                }
            }
            if (g.moved) changed(app, N_("Mover strip"));
            g.dragging = false;
        } else if (igIsMouseDragging(ImGuiMouseButton_Left, 3.0f * sc)) {
            float want = floorf(mouse_frame - g.drag_offset + 0.5f);
            if (want != t->strips[g.drag_strip].start) {
                float got = nla_strip_move(s, g.drag_track, g.drag_strip, want);
                (void)got;
                g.moved = true;
                app_anim_changed(app);
            }
        }
    }
    if (hovered && hit_track >= 0 && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
        nla_select_all(s, -1, false);
        g.track = hit_track;
        g.strip = hit_strip;
        s->nla->tracks[hit_track].strips[hit_strip].select = true;
        igOpenPopup_Str("##nla_strip_menu", 0);
    }
    strip_menu(app);

    // Playhead
    float px = fx(kx0, kx1, (float)s->frame_current);
    if (px >= kx0 && px <= kx1) {
        ImDrawList_AddLine(dl, V2(px, ky0), V2(px, ky1), g_theme.playhead, 2.0f * sc);
        char cur[24];
        snprintf(cur, sizeof cur, "%d", s->frame_current);
        ImVec2_c ts = igCalcTextSize(cur, NULL, false, -1.0f);
        ImDrawList_AddRectFilled(dl, V2(px - ts.x * 0.5f - 5 * sc, ky0), V2(px + ts.x * 0.5f + 5 * sc, ky0 + lh + 4 * sc), g_theme.playhead, 4 * sc, 0);
        ImDrawList_AddText_Vec2(dl, V2(px - ts.x * 0.5f, ky0 + 2 * sc), COL32(255, 255, 255, 255), cur, NULL);
    }

    // The widgets of the track rows (after the drawing, so they sit over it)
    for (int i = 0; i < g.row_count; i++) {
        const NlaRow* r = &g.rows[i];
        float ry = rows_y0 + (float)i * row_h - g.scroll;
        if (ry < rows_y0 - 1.0f || ry + row_h > ky1) continue;
        if (r->kind == ROW_TRACK) {
            int before = nla_track_total(s);
            track_row(app, r, p0.x, ry, list_w - 4 * sc, row_h);
            if (nla_track_total(s) != before) break; // a track was removed: the rows are stale until the next frame
        } else if (r->kind == ROW_BASE && scene_action_c(s, s->objects[r->object].layer_action[0])) {
            igPushID_Int(1000000 + r->object);
            igSetCursorScreenPos(V2(p0.x + list_w - row_h - 8 * sc, ry));
            if (ui_icon_button_ex("##push", ICON_TRIA_DOWN, false, TR("Empurrar a ação ativa para uma faixa nova"), row_h, row_h, icon_size(), 0, g_theme.sel)) {
                int t = nla_push_down(s, r->object, 0);
                if (t >= 0) changed(app, N_("Empurrar ação para o NLA"));
                igPopID();
                break;
            }
            igPopID();
        }
    }
    if (!g.row_count) {
        igSetCursorScreenPos(V2(p0.x + 6 * sc, rows_y0 + 6 * sc));
        igTextDisabled(TR("Nenhum objeto com ações. Anime um objeto e use Empurrar para baixo."));
    }

    if (panel_w > 0.0f) {
        igSetCursorScreenPos(V2(kx1 + 6 * sc, ky0));
        igBeginChild_Str("##nla_panel", V2(panel_w - 6 * sc, ky1 - ky0), 0, 0);
        strip_panel(app, panel_w - 12 * sc);
        g.drawn_panel = active_strip(s) != NULL;
        igEndChild();
    }
    ui_area_end();
    igPopStyleVar(1);
}
