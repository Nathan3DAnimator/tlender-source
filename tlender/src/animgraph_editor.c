// AnimGraph editor: the pose graph of the active armature (or a chosen graph) on a canvas like the Shader Editor, the
// state machine view (Tab on a state machine node: states, transitions and their conditions), a side panel with the
// parameters (values, keys, live controls) and the details of the selection, and live debugging: node weights, clip
// progress, the active state and the transitions as they run.
//
// Mouse: left drag on a node moves it, on a socket makes or moves a link, on the empty canvas draws a box; middle
// drag pans, wheel zooms. In the state machine view, drag from a state's right edge (or Shift+drag) to another state
// makes a transition; right click adds states.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clipboard.h"
#include "animgraph.h"
#include "ui.h"

#define ROW 22.0f
#define HEADER 24.0f
#define SOCK_R 5.0f
#define STATE_W 150.0f
#define STATE_H 44.0f

typedef struct AgGeom {
    float x0, y0, x1, y1;
    ImVec2_c out, in[AG_MAX_IN];
} AgGeom;

static AgGeom s_geom[AG_MAX_NODES];

typedef enum AgDrag { AGD_NONE, AGD_NODES, AGD_GRAB, AGD_LINK, AGD_BOX, AGD_PAN, AGD_STATE, AGD_TRANS } AgDrag;

static struct {
    int mode;
    int owner;
    float start_x, start_y;
    bool moved;
    int from, to, to_sock;  // link drag: from a node's output, or picked up from an input
    bool relinking;
    float grab_ox[AG_MAX_NODES], grab_oy[AG_MAX_NODES];
    float add_x, add_y;
    bool open_add;
    int sm_node;            // state machine being edited (node index), -1: the pose graph
    int sm_graph;           // the graph that node belongs to
    int drag_state;         // state drag / transition start
    float state_ox, state_oy;
    int capture_param, capture_dir; // parameter key binding capture (dir 0 up, 1 down)
    int details_tab;        // 0 parameters, 1 details
} s_ag = { AGD_NONE, -1, 0, 0, false, -1, -1, -1, false, { 0 }, { 0 }, 0, 0, false, -1, -1, -1, 0, 0, -1, 0, 0 };

static float s_zp, s_ox, s_oy;  // pixels per unit, canvas origin
static float s_vx, s_vy;        // view (editor units at the canvas' top-left)

static float sxp(float x) { return s_ox + (x - s_vx) * s_zp; }
static float syp(float y) { return s_oy + (y - s_vy) * s_zp; }
static float exu(float x) { return s_vx + (x - s_ox) / s_zp; }
static float eyu(float y) { return s_vy + (y - s_oy) / s_zp; }

// The colors of the categories and sockets (animgraph.c).
static ImU32 category_color(int c) { return ag_category_color(c); }

static ImU32 socket_color(int type) { return ag_socket_color(type); }

// The graph the editor shows: the active object's (an armature with one), else the last chosen.
static int editor_graph(App* app, int* object) {
    Scene* s = &app->scene;
    *object = -1;
    int o = app->mode == MODE_POSE ? app->edit_object : s->active;
    if (o >= 0 && o < s->object_count && s->objects[o].type == OBJ_ARMATURE) {
        *object = o;
        if (scene_graph(s, s->objects[o].anim_graph)) return s->objects[o].anim_graph;
    }
    return scene_graph(s, app->ag_editor_graph) ? app->ag_editor_graph : -1;
}

static const Armature* graph_armature(App* app, int object) {
    return object >= 0 ? anim_object_armature(&app->scene, object) : NULL;
}

static void changed(App* app, AnimGraph* g, const char* label, bool structural) {
    if (structural) animgraph_touch(g);
    undo_push(app, label);
}

// --- Node widgets -------------------------------------------------------------------------------------------------

static bool action_combo(App* app, const char* id, int* action, float w) {
    Scene* s = &app->scene;
    const Action* a = scene_action_c(s, *action);
    bool ch = false;
    igSetNextItemWidth(w);
    if (igBeginCombo(id, a ? a->name : TR("(clipe)"), 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), *action < 0, 0, V2(0, 0))) {
            *action = -1;
            ch = true;
        }
        for (int i = 0; i < s->action_cap; i++) {
            if (!s->actions[i].used || s->actions[i].is_pose) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->actions[i].name, *action == i, 0, V2(0, 0))) {
                *action = i;
                ch = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    return ch;
}

static bool bone_combo(const Armature* a, const char* id, char* name, float w, const char* none) {
    bool ch = false;
    igSetNextItemWidth(w);
    if (igBeginCombo(id, name[0] ? name : none, 0)) {
        if (igSelectable_Bool(none, !name[0], 0, V2(0, 0))) {
            name[0] = '\0';
            ch = true;
        }
        for (int b = 0; a && b < a->bone_count; b++) {
            igPushID_Int(b);
            if (igSelectable_Bool(a->bones[b].name, strcmp(name, a->bones[b].name) == 0, 0, V2(0, 0))) {
                snprintf(name, TL_BONE_NAME_LEN, "%s", a->bones[b].name);
                ch = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    return ch;
}

static const char* math_ops[13] = { N_("Somar"),   N_("Subtrair"), N_("Multiplicar"), N_("Dividir"), N_("Mínimo"),
                                    N_("Máximo"),  N_("Potência"), N_("Absoluto"),    N_("Seno"),    N_("Cosseno"),
                                    N_("Limitar 0-1"), N_("Módulo"), N_("Arredondar") };
static const char* cmp_ops[AGCMP_COUNT] = { ">", "<", "=", "!=", ">=", "<=", N_("verdadeiro"), N_("falso") };
static const char* logic_ops[4] = { N_("E"), N_("OU"), N_("NÃO"), N_("OU exclusivo") };
static const char* axes6[6] = { "+X", "+Y", "+Z", "-X", "-Y", "-Z" };

static int prop_rows(const AgNode* n) {
    switch (n->type) {
    case AGN_CLIP: return 3;
    case AGN_CLIP_TIME: return 2;
    case AGN_BLEND_SPACE_1D: return 3;
    case AGN_BLEND_SPACE_2D: return 5;
    case AGN_RANDOM: return 1;
    case AGN_BLEND_BOOL: return 1;
    case AGN_BLEND_INT: return 2;
    case AGN_LAYERED: return 2;
    case AGN_STATE_MACHINE: return 2;
    case AGN_TWO_BONE_IK: return 3;
    case AGN_LOOK_AT: return 3;
    case AGN_TRANSFORM_BONE: return 2;
    case AGN_SPRING: return 5;
    case AGN_PARAM: case AGN_VALUE: case AGN_MATH: case AGN_COMPARE: case AGN_LOGIC: case AGN_MAP_RANGE: case AGN_TIME:
    case AGN_OSCILLATOR: return 1;
    default: return 0;
    }
}

static float node_height(const AnimGraph* g, int n) {
    return HEADER + 6.0f + ROW * (float)(prop_rows(&g->nodes[n]) + g->nodes[n].nin) + 8.0f;
}

static void param_combo(App* app, AnimGraph* g, AgNode* nd, float w) {
    igSetNextItemWidth(w);
    const char* cur = nd->ival[0] >= 0 && nd->ival[0] < g->param_count ? g->params[nd->ival[0]].name : TR("(parâmetro)");
    if (igBeginCombo("##param", cur, 0)) {
        for (int p = 0; p < g->param_count; p++) {
            igPushID_Int(p);
            if (igSelectable_Bool(g->params[p].name, nd->ival[0] == p, 0, V2(0, 0))) {
                nd->ival[0] = p;
                changed(app, g, N_("Parâmetro do node"), false);
            }
            igPopID();
        }
        igEndCombo();
    }
}

// The compact widgets inside a node's body (the details panel has every setting).
static void node_props(App* app, AnimGraph* g, int n, const Armature* arm, float x, float y, float w, float row,
                       const AgDebug* dbg) {
    AgNode* nd = &g->nodes[n];
    float sc = s_zp;
#define AT(r) igSetCursorScreenPos(V2(x, y + (r) * row + 1))
    switch (nd->type) {
    case AGN_CLIP:
        AT(0);
        if (action_combo(app, "##act", &nd->action, w)) changed(app, g, N_("Clipe do node"), false);
        AT(1);
        igSetNextItemWidth(w);
        igDragFloat("##rate", &nd->fval[0], 0.01f, -10.0f, 10.0f, TR("Velocidade %.2f"), 0);
        if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Velocidade do clipe"), false);
        AT(2);
        {
            bool loop = nd->ival[0] != 0, mir = nd->ival[1] != 0;
            if (igCheckbox(TR("Repetir"), &loop)) {
                nd->ival[0] = loop;
                changed(app, g, N_("Repetir clipe"), false);
            }
            igSameLine(0, 6 * sc);
            if (igCheckbox(TR("Espelhar"), &mir)) {
                nd->ival[1] = mir;
                changed(app, g, N_("Espelhar clipe"), false);
            }
        }
        break;
    case AGN_CLIP_TIME:
        AT(0);
        if (action_combo(app, "##act", &nd->action, w)) changed(app, g, N_("Clipe do node"), false);
        AT(1);
        {
            bool norm = nd->ival[0] != 0;
            if (igCheckbox(TR("Tempo normalizado (0-1)"), &norm)) {
                nd->ival[0] = norm;
                changed(app, g, N_("Clipe do node"), false);
            }
        }
        break;
    case AGN_BLEND_SPACE_1D:
    case AGN_BLEND_SPACE_2D: {
        AT(0);
        igText(TR("%d clipe(s) — detalhes à esquerda"), nd->sample_count);
        // A small plot: samples as dots, the current position as a cross.
        bool two = nd->type == AGN_BLEND_SPACE_2D;
        float px0 = x, py0 = y + row + 2, pw = w, ph = row * (two ? 4.0f : 2.0f) - 4;
        ImDrawList* dl = igGetWindowDrawList();
        ImDrawList_AddRectFilled(dl, V2(px0, py0), V2(px0 + pw, py0 + ph), COL32(25, 25, 28, 255), 3, 0);
        float xa = 1e9f, xb = -1e9f, ya = 1e9f, yb = -1e9f;
        for (int i = 0; i < nd->sample_count; i++) {
            xa = fminf(xa, nd->sample_pos[i][0]);
            xb = fmaxf(xb, nd->sample_pos[i][0]);
            ya = fminf(ya, nd->sample_pos[i][1]);
            yb = fmaxf(yb, nd->sample_pos[i][1]);
        }
        if (nd->sample_count == 0) xa = ya = 0, xb = yb = 1;
        if (xb - xa < 1e-3f) xb = xa + 1;
        if (yb - ya < 1e-3f) yb = ya + 1;
#define BX(v) (px0 + 6 + ((v) - xa) / (xb - xa) * (pw - 12))
#define BY(v) (two ? py0 + ph - 6 - ((v) - ya) / (yb - ya) * (ph - 12) : py0 + ph * 0.5f)
        for (int i = 0; i < nd->sample_count; i++)
            ImDrawList_AddCircleFilled(dl, V2(BX(nd->sample_pos[i][0]), BY(nd->sample_pos[i][1])), 3.5f * sc / 1.0f,
                                       COL32(120, 200, 255, 255), 8);
        if (dbg) {
            float cx = BX(dbg->blend_pos[n][0]), cy = BY(dbg->blend_pos[n][1]);
            ImDrawList_AddLine(dl, V2(cx - 5, cy), V2(cx + 5, cy), COL32(255, 200, 60, 255), 2);
            ImDrawList_AddLine(dl, V2(cx, cy - 5), V2(cx, cy + 5), COL32(255, 200, 60, 255), 2);
        }
#undef BX
#undef BY
        break;
    }
    case AGN_RANDOM:
        AT(0);
        igText(TR("%d clipe(s) — detalhes à esquerda"), nd->sample_count);
        break;
    case AGN_BLEND_BOOL:
    case AGN_BLEND_INT:
        AT(0);
        igSetNextItemWidth(w);
        igDragFloat("##bt", &nd->fval[0], 0.01f, 0.0f, 10.0f, TR("Mistura %.2f s"), 0);
        if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Tempo de mistura"), false);
        if (nd->type == AGN_BLEND_INT) {
            AT(1);
            if (igSmallButton(TR("+ entrada")) && animgraph_add_input(g, n)) changed(app, g, N_("Entradas do node"), true);
            igSameLine(0, 4 * sc);
            if (igSmallButton(TR("- entrada")) && animgraph_remove_input(g, n)) changed(app, g, N_("Entradas do node"), true);
        }
        break;
    case AGN_LAYERED:
        AT(0);
        if (bone_combo(arm, "##branch", nd->bone, w, TR("(todos os ossos)"))) changed(app, g, N_("Ramo da mistura"), false);
        AT(1);
        {
            const char* modes[2] = { TR("Substituir"), TR("Aditivo") };
            igSetNextItemWidth(w);
            if (igCombo_Str_arr("##lmode", &nd->ival[0], modes, 2, -1)) changed(app, g, N_("Modo da mistura"), false);
        }
        break;
    case AGN_STATE_MACHINE: {
        AgStateMachine* m = animgraph_node_sm(g, n);
        AT(0);
        int st = dbg && nd->ival[0] >= 0 && nd->ival[0] < AG_MAX_SM ? dbg->state[nd->ival[0]] : -1;
        if (m && st >= 0 && st < m->state_count) igTextColored(V4(0.5f, 1, 0.6f, 1), "> %s", m->states[st].name);
        else igTextDisabled(TR("%d estado(s)"), m ? m->state_count : 0);
        AT(1);
        if (igSmallButton(TR("Abrir (Tab)"))) {
            s_ag.sm_node = n;
            s_ag.sm_graph = -2; // set by the caller
        }
        break;
    }
    case AGN_TWO_BONE_IK:
        AT(0);
        if (bone_combo(arm, "##eff", nd->bone, w, TR("(osso de baixo)"))) changed(app, g, N_("IK do node"), false);
        AT(1);
        if (bone_combo(arm, "##tgt", nd->bone2, w, TR("(alvo: X/Y/Z)"))) changed(app, g, N_("IK do node"), false);
        AT(2);
        if (bone_combo(arm, "##pole", nd->bone3, w, TR("(sem polo)"))) changed(app, g, N_("IK do node"), false);
        break;
    case AGN_LOOK_AT:
        AT(0);
        if (bone_combo(arm, "##bone", nd->bone, w, TR("(osso)"))) changed(app, g, N_("Olhar para"), false);
        AT(1);
        if (bone_combo(arm, "##tgt", nd->bone2, w, TR("(alvo: X/Y/Z)"))) changed(app, g, N_("Olhar para"), false);
        AT(2);
        igSetNextItemWidth(w * 0.45f);
        if (igCombo_Str_arr("##axis", &nd->ival[0], axes6, 6, -1)) changed(app, g, N_("Olhar para"), false);
        igSameLine(0, 4 * sc);
        igSetNextItemWidth(w * 0.55f - 4 * sc);
        igDragFloat("##lim", &nd->fval[0], 0.5f, 0.0f, 180.0f, TR("limite %.0f°"), 0);
        if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Olhar para"), false);
        break;
    case AGN_TRANSFORM_BONE:
        AT(0);
        if (bone_combo(arm, "##bone", nd->bone, w, TR("(osso)"))) changed(app, g, N_("Transformar osso"), false);
        AT(1);
        {
            const char* modes[2] = { TR("Somar"), TR("Substituir") };
            igSetNextItemWidth(w);
            if (igCombo_Str_arr("##tmode", &nd->ival[0], modes, 2, -1)) changed(app, g, N_("Transformar osso"), false);
        }
        break;
    case AGN_SPRING:
        AT(0);
        if (bone_combo(arm, "##bone", nd->bone, w, TR("(primeiro osso)"))) changed(app, g, N_("Mola"), true);
        AT(1);
        igSetNextItemWidth(w);
        ui_next_limits(UI_HARD_RANGE); // the spring's bones (32)
        if (igDragInt("##chain", &nd->ival[0], 0.1f, 1, 32, TR("Cadeia %d osso(s)"), 0)) animgraph_touch(g);
        AT(2);
        igSetNextItemWidth(w);
        igDragFloat("##k", &nd->fval[0], 0.5f, 0.0f, 2000.0f, TR("Rigidez %.0f"), 0);
        AT(3);
        igSetNextItemWidth(w);
        igDragFloat("##c", &nd->fval[1], 0.05f, 0.0f, 100.0f, TR("Amortecimento %.1f"), 0);
        AT(4);
        igSetNextItemWidth(w);
        igDragFloat("##gr", &nd->fval[2], 0.05f, -100.0f, 100.0f, TR("Gravidade %.1f"), 0);
        if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Mola"), false);
        break;
    case AGN_PARAM:
        AT(0);
        param_combo(app, g, nd, w);
        break;
    case AGN_VALUE:
        AT(0);
        igSetNextItemWidth(w);
        igDragFloat("##v", &nd->fval[0], 0.01f, 0.0f, 0.0f, "%.3f", 0);
        if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Valor"), false);
        break;
    case AGN_MATH:
    case AGN_COMPARE:
    case AGN_LOGIC:
    case AGN_TIME:
    case AGN_OSCILLATOR: {
        const char* items[13];
        int count = 0;
        const char* const* src = nd->type == AGN_MATH ? math_ops : nd->type == AGN_COMPARE ? cmp_ops : logic_ops;
        static const char* time_units[2] = { N_("Segundos"), N_("Quadros") };
        static const char* waves[3] = { N_("Seno"), N_("Triângulo"), N_("Quadrada") };
        if (nd->type == AGN_TIME) src = time_units;
        if (nd->type == AGN_OSCILLATOR) src = waves;
        count = nd->type == AGN_MATH ? 13 : nd->type == AGN_COMPARE ? AGCMP_COUNT : nd->type == AGN_LOGIC ? 4
                : nd->type == AGN_TIME ? 2 : 3;
        for (int i = 0; i < count; i++) items[i] = TR(src[i]);
        AT(0);
        igSetNextItemWidth(w);
        if (igCombo_Str_arr("##op", &nd->ival[0], items, count, -1)) changed(app, g, N_("Operação"), false);
        break;
    }
    case AGN_MAP_RANGE:
        AT(0);
        {
            bool cl = nd->ival[0] != 0;
            if (igCheckbox(TR("Limitar"), &cl)) {
                nd->ival[0] = cl;
                changed(app, g, N_("Mapear intervalo"), false);
            }
        }
        break;
    default: break;
    }
#undef AT
}

static void draw_node(App* app, AnimGraph* g, int n, ImDrawList* dl, const Armature* arm, const AgDebug* dbg, bool has_dbg) {
    AgNode* nd = &g->nodes[n];
    const AgNodeDef* d = ag_node_def(nd->type);
    float zp = s_zp, w = d->width * zp, h = node_height(g, n) * zp;
    float x0 = sxp(nd->x), y0 = syp(nd->y);
    AgGeom* geo = &s_geom[n];
    geo->x0 = x0;
    geo->y0 = y0;
    geo->x1 = x0 + w;
    geo->y1 = y0 + h;
    float r = 5.0f * zp;
    float weight = has_dbg ? dbg->node_weight[n] : 0.0f;
    if (has_dbg && weight > 0.01f) // live: a glow by how much the node counted
        ImDrawList_AddRect(dl, V2(x0 - 3 * zp, y0 - 3 * zp), V2(x0 + w + 3 * zp, y0 + h + 3 * zp),
                           igColorConvertFloat4ToU32(V4(0.3f, 1.0f, 0.5f, 0.25f + 0.6f * weight)), r + 2, 2.5f * zp, 0);
    ImDrawList_AddRectFilled(dl, V2(x0 + 3 * zp, y0 + 4 * zp), V2(x0 + w + 3 * zp, y0 + h + 4 * zp), g_theme.node_shadow, r, 0);
    ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x0 + w, y0 + h), g_theme.node_body, r, 0);
    ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x0 + w, y0 + HEADER * zp), category_color(d->category), r,
                             ImDrawFlags_RoundCornersTop);
    const char* title = nd->label[0] ? nd->label : TR(d->label);
    ImDrawList_AddText_Vec2(dl, V2(x0 + 8 * zp, y0 + (HEADER * zp - igGetFontSize()) * 0.5f), COL32(235, 235, 235, 255), title, NULL);
    ImU32 border = g->active == n && nd->selected ? COL32(255, 255, 255, 255)
                                                  : (nd->selected ? COL32(237, 135, 37, 255) : g_theme.node_border);
    ImDrawList_AddRect(dl, V2(x0, y0), V2(x0 + w, y0 + h), border, r, nd->selected ? 2.0f : 1.0f, 0);
    // Live: clip progress under the header, value nodes show their value.
    if (has_dbg && (nd->type == AGN_CLIP || nd->type == AGN_CLIP_TIME || nd->type == AGN_RANDOM ||
                    nd->type == AGN_BLEND_SPACE_1D || nd->type == AGN_BLEND_SPACE_2D)) {
        float ph = clampf(dbg->clip_phase[n], 0.0f, 1.0f);
        ImDrawList_AddRectFilled(dl, V2(x0 + 2, y0 + HEADER * zp), V2(x0 + 2 + (w - 4) * ph, y0 + HEADER * zp + 3 * zp),
                                 COL32(255, 200, 60, 220), 0, 0);
    }
    if (has_dbg && d->out == AGS_VALUE) {
        char v[32];
        snprintf(v, sizeof v, "%.3g", dbg->value[n]);
        ImVec2_c ts = igCalcTextSize(v, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2(x0 + w - ts.x - 18 * zp, y0 + (HEADER * zp - ts.y) * 0.5f), COL32(255, 230, 140, 255), v, NULL);
    }
    float pad = 8.0f * zp, cw = w - 2 * pad, row = ROW * zp, y = y0 + (HEADER + 4.0f) * zp;
    igPushID_Int(n);
    int pr = prop_rows(nd);
    node_props(app, g, n, arm, x0 + pad, y, cw, row, has_dbg ? dbg : NULL);
    if (s_ag.sm_graph == -2) s_ag.sm_graph = -3; // opened from the node's button: the caller sets the graph
    y += pr * row;
    float text_dy = (row - igGetFontSize()) * 0.5f;
    for (int i = 0; i < nd->nin; i++) {
        geo->in[i] = V2(x0, y + row * 0.5f);
        int type = animgraph_socket_type(g, n, i);
        char label[64];
        animgraph_socket_label(g, n, i, label, sizeof label);
        bool linked = animgraph_input_link(g, n, i) >= 0;
        if (type == AGS_VALUE && !linked) {
            igSetCursorScreenPos(V2(x0 + pad, y + 1));
            igPushID_Int(100 + i);
            igSetNextItemWidth(cw);
            const AgSocketDef* sd = i < d->nin ? &d->in[i] : NULL;
            char fmt[80];
            snprintf(fmt, sizeof fmt, "%s %%.3f", label);
            igDragFloat("##in", &nd->in[i], 0.01f, sd ? sd->min : 0.0f, sd ? sd->max : 0.0f, fmt, 0);
            if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Valor do node"), false);
            igPopID();
        } else {
            ImDrawList_AddText_Vec2(dl, V2(x0 + pad, y + text_dy), g_theme.node_text, label, NULL);
        }
        y += row;
    }
    igPopID();
    geo->out = V2(x0 + w, y0 + HEADER * zp * 0.5f);
    if (d->out >= 0) {
        ImDrawList_AddCircleFilled(dl, geo->out, SOCK_R * zp, socket_color(d->out), 12);
        ImDrawList_AddCircle(dl, geo->out, SOCK_R * zp, COL32(0, 0, 0, 255), 12, 1.0f);
    }
    for (int i = 0; i < nd->nin; i++) {
        ImDrawList_AddCircleFilled(dl, geo->in[i], SOCK_R * zp, socket_color(animgraph_socket_type(g, n, i)), 12);
        ImDrawList_AddCircle(dl, geo->in[i], SOCK_R * zp, COL32(0, 0, 0, 255), 12, 1.0f);
    }
}

static void draw_link(ImDrawList* dl, ImVec2_c a, ImVec2_c b, ImU32 col, float zp, float thick) {
    float dx = fmaxf(fabsf(b.x - a.x) * 0.5f, 30.0f * zp);
    ImDrawList_AddBezierCubic(dl, a, V2(a.x + dx, a.y), V2(b.x - dx, b.y), b, g_theme.node_shadow, (thick + 2.0f) * zp, 0);
    ImDrawList_AddBezierCubic(dl, a, V2(a.x + dx, a.y), V2(b.x - dx, b.y), b, col, thick * zp, 0);
}

static bool hit_output(const AnimGraph* g, float mx, float my, int* node) {
    float best = (SOCK_R + 5.0f) * s_zp;
    best *= best;
    bool found = false;
    for (int n = 0; n < g->node_count; n++) {
        if (ag_node_def(g->nodes[n].type)->out < 0) continue;
        float dx = s_geom[n].out.x - mx, dy = s_geom[n].out.y - my, d2 = dx * dx + dy * dy;
        if (d2 < best) {
            best = d2;
            *node = n;
            found = true;
        }
    }
    return found;
}

static bool hit_input(const AnimGraph* g, float mx, float my, int* node, int* sock) {
    float best = (SOCK_R + 5.0f) * s_zp;
    best *= best;
    bool found = false;
    for (int n = 0; n < g->node_count; n++)
        for (int i = 0; i < g->nodes[n].nin; i++) {
            float dx = s_geom[n].in[i].x - mx, dy = s_geom[n].in[i].y - my, d2 = dx * dx + dy * dy;
            if (d2 < best) {
                best = d2;
                *node = n;
                *sock = i;
                found = true;
            }
        }
    return found;
}

static int hit_node(const AnimGraph* g, float mx, float my) {
    for (int n = g->node_count - 1; n >= 0; n--)
        if (mx >= s_geom[n].x0 && mx <= s_geom[n].x1 && my >= s_geom[n].y0 && my <= s_geom[n].y1) return n;
    return -1;
}

static void select_only(AnimGraph* g, int n) {
    for (int i = 0; i < g->node_count; i++) g->nodes[i].selected = i == n;
    g->active = n;
}

// Fits the rectangle (editor units) in a w×h canvas.
static void frame_rect(float x0, float y0, float x1, float y1, float w, float h, float ui, float* vx, float* vy, float* zoom) {
    float z = fminf((w - 40.0f) / (fmaxf(x1 - x0, 1.0f) * ui), (h - 40.0f) / (fmaxf(y1 - y0, 1.0f) * ui));
    *zoom = clampf(z, 0.25f, 1.5f);
    *vx = (x0 + x1) * 0.5f - w / (ui * *zoom) * 0.5f;
    *vy = (y0 + y1) * 0.5f - h / (ui * *zoom) * 0.5f;
}

static void frame_all(AnimGraph* g, float w, float h, float ui) {
    if (g->node_count == 0) return;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < g->node_count; i++) {
        x0 = fminf(x0, g->nodes[i].x);
        y0 = fminf(y0, g->nodes[i].y);
        x1 = fmaxf(x1, g->nodes[i].x + ag_node_def(g->nodes[i].type)->width);
        y1 = fmaxf(y1, g->nodes[i].y + node_height(g, i));
    }
    frame_rect(x0, y0, x1, y1, w, h, ui, &g->view_x, &g->view_y, &g->zoom);
}

// The states and the "any state" box (drawn at -200, -60).
static void frame_sm(AgStateMachine* m, float w, float h, float ui) {
    float x0 = -200.0f, y0 = -60.0f, x1 = -200.0f + STATE_W, y1 = -60.0f + STATE_H;
    for (int i = 0; i < m->state_count; i++) {
        x0 = fminf(x0, m->states[i].x);
        y0 = fminf(y0, m->states[i].y);
        x1 = fmaxf(x1, m->states[i].x + STATE_W);
        y1 = fmaxf(y1, m->states[i].y + STATE_H);
    }
    frame_rect(x0, y0, x1, y1, w, h, ui, &m->view_x, &m->view_y, &m->zoom);
}

// Each area frames a graph (or state machine) the first time it shows it in the session.
static bool first_view(int area, int key) {
    static struct { int area, key; } seen[16];
    static int count, next;
    for (int i = 0; i < count; i++)
        if (seen[i].area == area) {
            if (seen[i].key == key) return false;
            seen[i].key = key;
            return true;
        }
    int slot = count < 16 ? count++ : next++ % 16;
    seen[slot].area = area;
    seen[slot].key = key;
    return true;
}

static void delete_selected(App* app, AnimGraph* g) {
    bool any = false;
    for (int i = g->node_count - 1; i >= 0; i--)
        if (g->nodes[i].selected && g->nodes[i].type != AGN_OUTPUT) {
            animgraph_remove_node(g, i);
            any = true;
        }
    if (any) changed(app, g, N_("Excluir nodes"), true);
}

static void duplicate_selected(App* app, AnimGraph* g) {
    int count = g->node_count, map[AG_MAX_NODES];
    for (int i = 0; i < count; i++) {
        map[i] = -1;
        if (!g->nodes[i].selected || g->nodes[i].type == AGN_OUTPUT) continue;
        int ni;
        if (g->nodes[i].type == AGN_STATE_MACHINE) { // a new machine with a copy of the states
            ni = animgraph_add_node(g, AGN_STATE_MACHINE, g->nodes[i].x + 20, g->nodes[i].y + 20);
            if (ni < 0) continue;
            int sm_new = g->nodes[ni].ival[0];
            g->sms[sm_new] = g->sms[g->nodes[i].ival[0]];
            g->nodes[ni].nin = g->sms[sm_new].state_count;
        } else {
            if (g->node_count >= AG_MAX_NODES) continue;
            ni = g->node_count++;
            g->nodes[ni] = g->nodes[i];
            g->nodes[ni].x += 20;
            g->nodes[ni].y += 20;
        }
        map[i] = ni;
        g->nodes[i].selected = false;
        g->nodes[ni].selected = true;
        g->active = ni;
    }
    int nl = g->link_count;
    for (int l = 0; l < nl; l++) {
        AgLink k = g->links[l];
        if (k.from < count && k.to < count && map[k.from] >= 0 && map[k.to] >= 0) animgraph_link(g, map[k.from], map[k.to], k.to_sock);
    }
    changed(app, g, N_("Duplicar nodes"), true);
}

static void begin_grab(AnimGraph* g, float mx, float my) {
    s_ag.mode = AGD_GRAB;
    s_ag.start_x = mx;
    s_ag.start_y = my;
    s_ag.moved = false;
    for (int i = 0; i < g->node_count; i++) {
        s_ag.grab_ox[i] = g->nodes[i].x;
        s_ag.grab_oy[i] = g->nodes[i].y;
    }
}

static UiSearch s_search;

static void add_menu(App* app, AnimGraph* g) {
    bool searching = ui_search_begin(&s_search, TR("Buscar..."));
    for (int c = 0; c < AGC_COUNT; c++) {
        if (c == AGC_OUTPUT) continue;
        if (!searching) igSeparatorText(TR(ag_category_label(c)));
        for (int t = 0; t < AGN_TYPE_COUNT; t++) {
            const AgNodeDef* d = ag_node_def(t);
            if (d->category != c) continue;
            bool pick;
            if (searching) {
                char text[160];
                snprintf(text, sizeof text, "%s %s", TR(d->label), TR(ag_category_label(c)));
                if (!ui_search_match(text, s_search.query)) continue;
                pick = ui_search_item(&s_search, ICON_NONE, TR(d->label), TR(ag_category_label(c)));
            } else {
                pick = igMenuItem_Bool(TR(d->label), NULL, false, true);
            }
            if (!pick) continue;
            int ni = animgraph_add_node(g, t, s_ag.add_x, s_ag.add_y);
            if (ni < 0) {
                app_set_status(app, TR("Limite de nodes (ou de máquinas de estados) do AnimGraph"));
            } else {
                select_only(g, ni);
                changed(app, g, N_("Adicionar node"), true);
            }
            igCloseCurrentPopup();
        }
    }
    ui_search_end(&s_search);
}

// --- State machine view ----------------------------------------------------------------------------------------------

static ImVec2_c state_center(const AgStateMachine* m, int st) {
    if (st < 0) return V2(sxp(-200.0f + STATE_W * 0.5f), syp(-60.0f + STATE_H * 0.5f)); // "any state"
    return V2(sxp(m->states[st].x + STATE_W * 0.5f), syp(m->states[st].y + STATE_H * 0.5f));
}

// Point on the border of a state's box toward a direction from its center.
static ImVec2_c box_edge(ImVec2_c c, float dx, float dy) {
    float hw = STATE_W * 0.5f * s_zp, hh = STATE_H * 0.5f * s_zp;
    float tx = fabsf(dx) > 1e-6f ? hw / fabsf(dx) : 1e9f, ty = fabsf(dy) > 1e-6f ? hh / fabsf(dy) : 1e9f;
    float t = fminf(tx, ty);
    return V2(c.x + dx * t, c.y + dy * t);
}

static int hit_state(const AgStateMachine* m, float mx, float my) {
    for (int i = m->state_count - 1; i >= 0; i--) {
        float x0 = sxp(m->states[i].x), y0 = syp(m->states[i].y);
        if (mx >= x0 && mx <= x0 + STATE_W * s_zp && my >= y0 && my <= y0 + STATE_H * s_zp) return i;
    }
    float ax = sxp(-200.0f), ay = syp(-60.0f);
    if (mx >= ax && mx <= ax + STATE_W * s_zp && my >= ay && my <= ay + STATE_H * s_zp) return -2; // any state box
    return -1;
}

// The segment of a transition (offset sideways when the opposite one exists, so both show).
static void trans_segment(const AgStateMachine* m, const AgTransition* t, ImVec2_c* a, ImVec2_c* b) {
    ImVec2_c ca = state_center(m, t->from), cb = state_center(m, t->to);
    float dx = cb.x - ca.x, dy = cb.y - ca.y, len = sqrtf(dx * dx + dy * dy);
    if (len < 1e-3f) len = 1.0f;
    dx /= len;
    dy /= len;
    float off = 7.0f * s_zp;
    ImVec2_c o = V2(-dy * off, dx * off);
    *a = box_edge(ca, dx, dy);
    *b = box_edge(cb, -dx, -dy);
    a->x += o.x, a->y += o.y, b->x += o.x, b->y += o.y;
}

static float seg_dist(ImVec2_c p, ImVec2_c a, ImVec2_c b) {
    float vx = b.x - a.x, vy = b.y - a.y, wx = p.x - a.x, wy = p.y - a.y;
    float t = clampf((vx * wx + vy * wy) / fmaxf(vx * vx + vy * vy, 1e-6f), 0.0f, 1.0f);
    float dx = a.x + vx * t - p.x, dy = a.y + vy * t - p.y;
    return sqrtf(dx * dx + dy * dy);
}

// What feeds a state (for its subtitle): the node plugged into the machine's input.
static void state_source(App* app, const AnimGraph* g, int node, int st, char* out, size_t cap) {
    int l = animgraph_input_link(g, node, st);
    if (l < 0) {
        snprintf(out, cap, "%s", TR("(sem pose)"));
        return;
    }
    const AgNode* src = &g->nodes[g->links[l].from];
    const Action* a = scene_action_c(&app->scene, src->action);
    if ((src->type == AGN_CLIP || src->type == AGN_CLIP_TIME) && a) snprintf(out, cap, "%s", a->name);
    else snprintf(out, cap, "%s", src->label[0] ? src->label : TR(ag_node_def(src->type)->label));
}

static void draw_state_machine(App* app, AnimGraph* g, int node, ImDrawList* dl, bool hovered, const AgDebug* dbg,
                               bool has_dbg, float cx1, float cy1) {
    AgStateMachine* m = animgraph_node_sm(g, node);
    if (!m) {
        s_ag.sm_node = -1;
        return;
    }
    ImGuiIO* io = igGetIO_Nil();
    float mx = io->MousePos.x, my = io->MousePos.y, zp = s_zp;
    int smi = g->nodes[node].ival[0];
    int live_state = has_dbg ? dbg->state[smi] : -1, live_from = has_dbg ? dbg->from_state[smi] : -1;
    float live_t = has_dbg ? dbg->trans_progress[smi] : 0.0f;
    // Transitions first
    int hit_t = -1;
    float best = 6.0f * zp;
    for (int t = 0; t < m->trans_count; t++) {
        const AgTransition* tr = &m->trans[t];
        ImVec2_c a, b;
        trans_segment(m, tr, &a, &b);
        bool sel = m->active_trans == t;
        bool running = has_dbg && live_from == (tr->from < 0 ? live_from : tr->from) && live_state == tr->to && live_from >= 0;
        ImU32 col = sel ? COL32(255, 170, 60, 255) : running ? COL32(120, 255, 140, 255) : COL32(200, 200, 200, 200);
        ImDrawList_AddLine(dl, a, b, col, (sel ? 2.5f : 1.6f) * zp);
        float dx = b.x - a.x, dy = b.y - a.y, len = sqrtf(dx * dx + dy * dy);
        if (len > 1) { // arrow head in the middle
            dx /= len;
            dy /= len;
            ImVec2_c mid = V2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
            float s = 7.0f * zp;
            ImDrawList_AddTriangleFilled(dl, V2(mid.x + dx * s, mid.y + dy * s), V2(mid.x - dx * s - dy * s * 0.7f, mid.y - dy * s + dx * s * 0.7f),
                                         V2(mid.x - dx * s + dy * s * 0.7f, mid.y - dy * s - dx * s * 0.7f), col);
            if (running) { // progress along the arrow
                ImVec2_c p = V2(a.x + (b.x - a.x) * live_t, a.y + (b.y - a.y) * live_t);
                ImDrawList_AddCircleFilled(dl, p, 4.0f * zp, COL32(120, 255, 140, 255), 10);
            }
        }
        float d = seg_dist(V2(mx, my), a, b);
        if (d < best) {
            best = d;
            hit_t = t;
        }
    }
    // Any State box
    {
        float x0 = sxp(-200.0f), y0 = syp(-60.0f);
        ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x0 + STATE_W * zp, y0 + STATE_H * zp), COL32(70, 50, 90, 230), 6 * zp, 0);
        ImDrawList_AddText_Vec2(dl, V2(x0 + 10 * zp, y0 + 6 * zp), COL32(230, 210, 255, 255), TR("Qualquer estado"), NULL);
    }
    // States
    for (int st = 0; st < m->state_count; st++) {
        const AgState* S = &m->states[st];
        float x0 = sxp(S->x), y0 = syp(S->y), x1 = x0 + STATE_W * zp, y1 = y0 + STATE_H * zp;
        bool active_live = st == live_state, from_live = st == live_from;
        ImU32 bg = active_live ? COL32(40, 110, 60, 240) : from_live ? COL32(60, 80, 50, 240) : COL32(55, 58, 66, 240);
        ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x1, y1), bg, 6 * zp, 0);
        ImU32 border = m->active_state == st ? COL32(255, 170, 60, 255) : st == m->entry ? COL32(120, 220, 120, 255)
                                                                                          : COL32(20, 20, 20, 255);
        ImDrawList_AddRect(dl, V2(x0, y0), V2(x1, y1), border, 6 * zp, (m->active_state == st || st == m->entry ? 2.0f : 1.0f) * zp, 0);
        ImDrawList_AddText_Vec2(dl, V2(x0 + 10 * zp, y0 + 5 * zp), COL32(240, 240, 240, 255), S->name, NULL);
        char src[96];
        state_source(app, g, node, st, src, sizeof src);
        ImDrawList_AddText_Vec2(dl, V2(x0 + 10 * zp, y0 + 5 * zp + igGetFontSize()), COL32(170, 190, 200, 255), src, NULL);
        if (active_live && has_dbg) { // time in the state
            char tt[32];
            snprintf(tt, sizeof tt, "%.2fs", dbg->state_time[smi]);
            ImVec2_c ts = igCalcTextSize(tt, NULL, false, -1);
            ImDrawList_AddText_Vec2(dl, V2(x1 - ts.x - 6 * zp, y0 + 5 * zp), COL32(200, 255, 200, 255), tt, NULL);
        }
        // Link handle on the right edge
        ImDrawList_AddCircleFilled(dl, V2(x1, (y0 + y1) * 0.5f), 4.5f * zp, COL32(200, 200, 200, 255), 10);
    }
    if (!hovered) return;
    // Interaction
    int hs = hit_state(m, mx, my);
    if (s_ag.mode == AGD_NONE && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !igIsAnyItemHovered()) {
        s_ag.start_x = mx;
        s_ag.start_y = my;
        s_ag.moved = false;
        if (hs >= 0 || hs == -2) {
            int st = hs == -2 ? -1 : hs;
            bool on_handle = st >= 0 && fabsf(mx - (sxp(m->states[st].x) + STATE_W * zp)) < 8 * zp;
            if (io->KeyShift || on_handle || st < 0) {
                s_ag.mode = AGD_TRANS;
                s_ag.drag_state = st;
            } else {
                m->active_state = st;
                m->active_trans = -1;
                s_ag.mode = AGD_STATE;
                s_ag.drag_state = st;
                s_ag.state_ox = m->states[st].x;
                s_ag.state_oy = m->states[st].y;
            }
        } else if (hit_t >= 0) {
            m->active_trans = hit_t;
            m->active_state = -1;
        } else {
            m->active_state = m->active_trans = -1;
        }
        s_ag.details_tab = 1;
    }
    if (s_ag.mode == AGD_STATE) {
        float dx = (mx - s_ag.start_x) / zp, dy = (my - s_ag.start_y) / zp;
        if (fabsf(dx) + fabsf(dy) > 2.0f) s_ag.moved = true;
        if (s_ag.drag_state >= 0 && s_ag.drag_state < m->state_count) {
            m->states[s_ag.drag_state].x = s_ag.state_ox + dx;
            m->states[s_ag.drag_state].y = s_ag.state_oy + dy;
        }
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            if (s_ag.moved) changed(app, g, N_("Mover estado"), false);
            s_ag.mode = AGD_NONE;
        }
    } else if (s_ag.mode == AGD_TRANS) {
        ImVec2_c a = state_center(m, s_ag.drag_state);
        ImDrawList_AddLine(dl, a, V2(mx, my), COL32(255, 200, 100, 255), 2.0f * zp);
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            int to = hit_state(m, mx, my);
            if (to >= 0 && to != s_ag.drag_state) {
                int t = animgraph_add_transition(g, node, s_ag.drag_state, to);
                if (t >= 0) {
                    m->active_trans = t;
                    m->active_state = -1;
                    s_ag.details_tab = 1;
                    changed(app, g, N_("Nova transição"), true);
                }
            }
            s_ag.mode = AGD_NONE;
        }
    }
    if (igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left) && hs >= 0) {
        ImGuiID key = igGetID_Str("##state_rename");
        ui_rename_start(key, m->states[hs].name, sxp(m->states[hs].x), syp(m->states[hs].y), STATE_W * zp);
    }
    ImGuiID key = igGetID_Str("##state_rename");
    char name[AG_NAME_LEN];
    if (m->active_state >= 0 && ui_rename_field(key, name, sizeof name) && name[0]) {
        snprintf(m->states[m->active_state].name, sizeof m->states[0].name, "%s", name);
        changed(app, g, N_("Renomear estado"), false);
    }
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
        s_ag.add_x = exu(mx);
        s_ag.add_y = eyu(my);
        igOpenPopup_Str("##sm_menu", 0);
    }
    if (igBeginPopup("##sm_menu", 0)) {
        igSeparatorText(TR("Máquina de estados"));
        if (igMenuItem_Bool(TR("Adicionar estado"), NULL, false, m->state_count < AG_MAX_STATES)) {
            int st = animgraph_add_state(g, node, "State", s_ag.add_x, s_ag.add_y);
            if (st >= 0) changed(app, g, N_("Adicionar estado"), true);
        }
        if (igMenuItem_Bool(TR("Adicionar estado com novo clipe"), NULL, false, m->state_count < AG_MAX_STATES)) {
            int st = animgraph_add_state(g, node, "State", s_ag.add_x, s_ag.add_y);
            AgNode* smn = &g->nodes[node];
            int clip = st >= 0 ? animgraph_add_node(g, AGN_CLIP, smn->x - 260.0f, smn->y + 40.0f * st) : -1;
            if (clip >= 0) animgraph_link(g, clip, node, st);
            if (st >= 0) changed(app, g, N_("Adicionar estado"), true);
        }
        if (m->active_state >= 0 && igMenuItem_Bool(TR("Definir como entrada"), NULL, false, true)) {
            m->entry = m->active_state;
            changed(app, g, N_("Estado de entrada"), true);
        }
        if (m->active_state >= 0 && igMenuItem_Bool(TR("Excluir estado"), "X", false, true)) {
            animgraph_remove_state(g, node, m->active_state);
            changed(app, g, N_("Excluir estado"), true);
        }
        if (m->active_trans >= 0 && igMenuItem_Bool(TR("Excluir transição"), "X", false, true)) {
            animgraph_remove_transition(g, node, m->active_trans);
            changed(app, g, N_("Excluir transição"), true);
        }
        igSeparator();
        if (igMenuItem_Bool(TR("Voltar ao grafo"), "Tab", false, true)) s_ag.sm_node = -1;
        igEndPopup();
    }
    if (input_action(app, KM_AGE_DELETE) && !io->WantTextInput) {
        if (m->active_state >= 0) {
            animgraph_remove_state(g, node, m->active_state);
            changed(app, g, N_("Excluir estado"), true);
        } else if (m->active_trans >= 0) {
            animgraph_remove_transition(g, node, m->active_trans);
            changed(app, g, N_("Excluir transição"), true);
        }
    }
    (void)cx1;
    (void)cy1;
}

// --- Side panel: parameters and details ----------------------------------------------------------------------------------

static const char* param_types[AGP_TYPE_COUNT] = { N_("Decimal"), N_("Inteiro"), N_("Booleano"), N_("Gatilho") };

static void key_name(int key, char* out, size_t cap) {
    if (!key) {
        snprintf(out, cap, "—");
        return;
    }
    KmChord c = { key, 0 };
    keymap_display_chord(c, out, cap);
}

static void params_panel(App* app, AnimGraph* g, int object) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    bool live = object >= 0 && animgraph_is_live(s, object);
    for (int p = 0; p < g->param_count; p++) {
        AgParam* par = &g->params[p];
        igPushID_Int(p);
        char name[AG_NAME_LEN];
        snprintf(name, sizeof name, "%s", par->name);
        igSetNextItemWidth(igGetContentRegionAvail().x * 0.5f);
        if (igInputText("##pname", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && name[0] &&
            animgraph_find_param(g, name) < 0) {
            snprintf(par->name, sizeof par->name, "%s", name);
            changed(app, g, N_("Renomear parâmetro"), false);
        }
        igSameLine(0, 4 * sc);
        const char* types[AGP_TYPE_COUNT];
        for (int i = 0; i < AGP_TYPE_COUNT; i++) types[i] = TR(param_types[i]);
        igSetNextItemWidth(igGetContentRegionAvail().x - igGetFrameHeight() - 4 * sc);
        if (igCombo_Str_arr("##ptype", &par->type, types, AGP_TYPE_COUNT, -1)) changed(app, g, N_("Tipo do parâmetro"), true);
        igSameLine(0, 4 * sc);
        if (ui_icon_button("##pdel", ICON_CLOSE, false, NULL)) {
            animgraph_remove_param(g, p);
            changed(app, g, N_("Excluir parâmetro"), true);
            igPopID();
            break;
        }
        // Value: the live one while previewing, else the animated one (green, editing keys it), else the default.
        float anim_v = object >= 0 ? anim_prop_value(s, object, "", par->name, (float)s->frame_current, NAN) : NAN;
        bool animated = !live && !isnan(anim_v) && par->type != AGP_TRIGGER;
        float v = live ? animgraph_param_value(s, object, p) : animated ? anim_v : par->value;
        bool vch = false;
        float w = igGetContentRegionAvail().x - igGetFrameHeight() - 4 * sc;
        igSetNextItemWidth(w);
        if (animated) igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.27f, 0.46f, 0.22f, 1.0f));
        switch (par->type) {
        case AGP_FLOAT: vch = ui_slider_float("##pv", &v, par->min, par->max > par->min ? par->max : par->min + 1, "%.3f"); break;
        case AGP_INT: {
            int iv = (int)lroundf(v);
            vch = igDragInt("##pv", &iv, 0.1f, (int)par->min, (int)par->max, "%d", 0);
            v = (float)iv;
            break;
        }
        case AGP_BOOL: {
            bool bv = v > 0.5f;
            vch = igCheckbox(TR("Ligado"), &bv);
            v = bv ? 1.0f : 0.0f;
            break;
        }
        default:
            if (igButton(TR("Disparar"), V2(w, 0))) {
                if (object >= 0) animgraph_fire_trigger(s, object, p);
                if (app->ag_record && object >= 0)
                    anim_key_prop(s, object, "", par->name, 1.0f, (float)s->frame_current, s->layer_active);
            }
            break;
        }
        if (animated) igPopStyleColor(1);
        if (vch) {
            if (live) {
                animgraph_set_param_value(s, object, p, v);
            } else if (animated) {
                anim_key_prop(s, object, "", par->name, v, (float)s->frame_current, s->layer_active);
                app_anim_changed(app);
            } else {
                par->value = v;
                if (object >= 0) app_anim_changed(app);
            }
        }
        if (!live && igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Valor do parâmetro"), false);
        igSameLine(0, 4 * sc);
        if (ui_icon_button("##pkey", ICON_KEYFRAME, false, NULL) && object >= 0) {
            anim_key_prop(s, object, "", par->name, v, (float)s->frame_current, s->layer_active);
            app_anim_changed(app);
            undo_push(app, N_("Keyframe do parâmetro"));
        }
        ui_tooltip(TR("Keyframe do parâmetro neste quadro (o grafo segue a timeline)"), -1);
        if (igTreeNode_Str(TR("Ajustes"))) {
            if (par->type == AGP_FLOAT || par->type == AGP_INT) {
                igSetNextItemWidth(igGetContentRegionAvail().x);
                if (igDragFloat2("##range", &par->min, 0.05f, -1e6f, 1e6f, "%.2f", 0)) changed(app, g, N_("Faixa do parâmetro"), false);
            }
            // Live keys: the key raises the value (or turns it on / fires it), the other lowers it.
            char kup[32], kdn[32];
            key_name(par->key_up, kup, sizeof kup);
            key_name(par->key_down, kdn, sizeof kdn);
            char b1[64], b2[64];
            snprintf(b1, sizeof b1, "%s: %s###kup", TR("Tecla +"), s_ag.capture_param == p && s_ag.capture_dir == 0 ? "..." : kup);
            snprintf(b2, sizeof b2, "%s: %s###kdn", TR("Tecla -"), s_ag.capture_param == p && s_ag.capture_dir == 1 ? "..." : kdn);
            if (igButton(b1, V2(0, 0))) {
                s_ag.capture_param = p;
                s_ag.capture_dir = 0;
            }
            igSameLine(0, 4 * sc);
            if (igButton(b2, V2(0, 0))) {
                s_ag.capture_param = p;
                s_ag.capture_dir = 1;
            }
            if (par->type == AGP_FLOAT || par->type == AGP_INT) {
                igSetNextItemWidth(120 * sc);
                if (igDragFloat("##rate", &par->rate, 0.05f, 0.0f, 1000.0f, TR("Taxa %.2f/s"), 0)) changed(app, g, N_("Taxa do parâmetro"), false);
            }
            igTreePop();
        }
        igSeparator();
        igPopID();
    }
    for (int t = 0; t < AGP_TYPE_COUNT; t++) {
        if (t) igSameLine(0, 2 * sc);
        char lbl[48];
        snprintf(lbl, sizeof lbl, "+ %s", TR(param_types[t]));
        if (igSmallButton(lbl) && animgraph_add_param(g, t == AGP_TRIGGER ? "Trigger" : t == AGP_BOOL ? "Flag" : "Speed", t) >= 0)
            changed(app, g, N_("Novo parâmetro"), true);
    }
    // A key binding being captured: the next key pressed (Esc clears).
    if (s_ag.capture_param >= 0 && s_ag.capture_param < g->param_count) {
        for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; k++) {
            if (keymap_is_modifier_key(k) || (k >= ImGuiKey_MouseLeft && k <= ImGuiKey_MouseWheelY)) continue;
            if (!igIsKeyPressed_Bool((ImGuiKey)k, false)) continue;
            AgParam* par = &g->params[s_ag.capture_param];
            int* dst = s_ag.capture_dir == 0 ? &par->key_up : &par->key_down;
            *dst = k == ImGuiKey_Escape ? 0 : k;
            s_ag.capture_param = -1;
            changed(app, g, N_("Tecla do parâmetro"), false);
            break;
        }
    }
}

static void details_panel(App* app, AnimGraph* g, const Armature* arm, int object) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    if (s_ag.sm_node >= 0) {
        AgStateMachine* m = animgraph_node_sm(g, s_ag.sm_node);
        if (!m) return;
        if (m->active_state >= 0 && m->active_state < m->state_count) {
            AgState* S = &m->states[m->active_state];
            igSeparatorText(TR("Estado"));
            char name[AG_NAME_LEN];
            snprintf(name, sizeof name, "%s", S->name);
            if (igInputText(TR("Nome"), name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && name[0]) {
                snprintf(S->name, sizeof S->name, "%s", name);
                changed(app, g, N_("Renomear estado"), false);
            }
            igDragFloat(TR("Velocidade"), &S->speed, 0.01f, -10.0f, 10.0f, "%.2f", 0);
            if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Velocidade do estado"), false);
            bool entry = m->entry == m->active_state;
            if (igCheckbox(TR("Estado de entrada"), &entry) && entry) {
                m->entry = m->active_state;
                changed(app, g, N_("Estado de entrada"), true);
            }
            igTextDisabled(TR("A pose do estado vem da entrada de mesmo nome do node."));
        } else if (m->active_trans >= 0 && m->active_trans < m->trans_count) {
            AgTransition* t = &m->trans[m->active_trans];
            igSeparatorText(TR("Transição"));
            igText("%s  ->  %s", t->from < 0 ? TR("Qualquer estado") : m->states[t->from].name, m->states[t->to].name);
            bool ch = false;
            ch |= igDragFloat(TR("Duração (s)"), &t->duration, 0.01f, 0.0f, 10.0f, "%.2f", 0);
            static const char* curves[AGB_COUNT] = { N_("Linear"), N_("Suave"), N_("Inercialização") };
            const char* items[AGB_COUNT];
            for (int i = 0; i < AGB_COUNT; i++) items[i] = TR(curves[i]);
            ch |= igCombo_Str_arr(TR("Mistura"), &t->blend, items, AGB_COUNT, -1);
            igSetItemTooltip(TR("Inercialização: só o novo estado é avaliado e a diferença decai (mais barato e sem 'pés deslizando')"));
            ch |= igCheckbox(TR("Tempo de saída"), &t->use_exit_time);
            if (t->use_exit_time) ch |= igDragFloat(TR("Saída em"), &t->exit_time, 0.01f, 0.0f, 100.0f, TR("%.2f (do clipe)"), 0);
            ch |= igCheckbox(TR("Pode ser interrompida"), &t->interruptible);
            igSeparatorText(TR("Condições (todas)"));
            int remove = -1;
            for (int c = 0; c < t->cond_count; c++) {
                AgCondition* cd = &t->conds[c];
                igPushID_Int(c);
                igSetNextItemWidth(100 * sc);
                if (igBeginCombo("##cp", cd->param >= 0 && cd->param < g->param_count ? g->params[cd->param].name : "?", 0)) {
                    for (int p = 0; p < g->param_count; p++) {
                        igPushID_Int(p);
                        if (igSelectable_Bool(g->params[p].name, cd->param == p, 0, V2(0, 0))) {
                            cd->param = p;
                            if (g->params[p].type == AGP_BOOL || g->params[p].type == AGP_TRIGGER) cd->op = AGCMP_TRUE;
                            ch = true;
                        }
                        igPopID();
                    }
                    igEndCombo();
                }
                igSameLine(0, 4 * sc);
                const char* ops[AGCMP_COUNT];
                for (int i = 0; i < AGCMP_COUNT; i++) ops[i] = TR(cmp_ops[i]);
                igSetNextItemWidth(70 * sc);
                ch |= igCombo_Str_arr("##co", &cd->op, ops, AGCMP_COUNT, -1);
                if (cd->op != AGCMP_TRUE && cd->op != AGCMP_FALSE) {
                    igSameLine(0, 4 * sc);
                    igSetNextItemWidth(60 * sc);
                    ch |= igDragFloat("##cv", &cd->value, 0.01f, 0.0f, 0.0f, "%.2f", 0);
                }
                igSameLine(0, 4 * sc);
                if (ui_icon_button("##cdel", ICON_CLOSE, false, NULL)) remove = c;
                igPopID();
            }
            if (remove >= 0) {
                memmove(&t->conds[remove], &t->conds[remove + 1], sizeof t->conds[0] * (size_t)(t->cond_count - remove - 1));
                t->cond_count--;
                ch = true;
            }
            if (t->cond_count < AG_MAX_CONDS && igSmallButton(TR("+ condição"))) {
                AgCondition* cd = &t->conds[t->cond_count++];
                cd->param = g->param_count ? 0 : -1;
                cd->op = g->param_count && (g->params[0].type == AGP_BOOL || g->params[0].type == AGP_TRIGGER) ? AGCMP_TRUE
                                                                                                           : AGCMP_GREATER;
                cd->value = 0.5f;
                ch = true;
            }
            if (!t->use_exit_time && t->cond_count == 0)
                igTextColored(V4(1, 0.7f, 0.3f, 1), TR("Sem condições nem tempo de saída: nunca dispara"));
            if (ch && !igIsAnyItemActive()) changed(app, g, N_("Transição"), false);
            if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Transição"), false);
        } else {
            igTextDisabled(TR("Clique num estado ou numa transição."));
            igTextWrapped(TR("Arraste da borda direita de um estado (ou Shift+arrastar) até outro para criar uma transição. "
                             "Botão direito: adicionar estados."));
        }
        return;
    }
    if (g->active < 0 || g->active >= g->node_count) {
        igTextDisabled(TR("Nenhum node ativo."));
        return;
    }
    AgNode* nd = &g->nodes[g->active];
    const AgNodeDef* d = ag_node_def(nd->type);
    igSeparatorText(TR(d->label));
    char label[AG_NAME_LEN];
    snprintf(label, sizeof label, "%s", nd->label);
    if (igInputTextWithHint(TR("Rótulo"), TR(d->label), label, sizeof label, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL)) {
        snprintf(nd->label, sizeof nd->label, "%s", label);
        changed(app, g, N_("Renomear node"), false);
    }
    if (nd->type == AGN_CLIP) {
        bool ip = nd->ival[2] != 0;
        if (igCheckbox(TR("No lugar (sem deslocamento da raiz)"), &ip)) {
            nd->ival[2] = ip;
            changed(app, g, N_("Clipe no lugar"), false);
        }
        igDragFloat(TR("Início (quadros)"), &nd->fval[1], 0.1f, -1e5f, 1e5f, "%.1f", 0);
        if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Início do clipe"), false);
        const Action* a = scene_action_c(s, nd->action);
        if (a) {
            float s0, s1;
            action_clip_range(a, &s0, &s1);
            igTextDisabled(TR("Faixa %.0f-%.0f (%.2f s)"), s0, s1, (s1 - s0) / (s->fps > 0 ? s->fps : 24));
        }
    }
    if (nd->type == AGN_BLEND_SPACE_1D || nd->type == AGN_BLEND_SPACE_2D || nd->type == AGN_RANDOM) {
        bool two = nd->type == AGN_BLEND_SPACE_2D, rnd = nd->type == AGN_RANDOM;
        igSeparatorText(rnd ? TR("Clipes (peso)") : TR("Clipes (posição)"));
        int remove = -1;
        for (int i = 0; i < nd->sample_count; i++) {
            igPushID_Int(i);
            if (action_combo(app, "##sa", &nd->sample_action[i], 110 * sc)) changed(app, g, N_("Clipe do blend space"), false);
            igSameLine(0, 4 * sc);
            igSetNextItemWidth(two ? 50 * sc : 70 * sc);
            igDragFloat("##sx", &nd->sample_pos[i][0], 0.01f, -1e4f, 1e4f, rnd ? TR("p %.2f") : "x %.2f", 0);
            if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Posição do clipe"), false);
            if (two) {
                igSameLine(0, 2 * sc);
                igSetNextItemWidth(50 * sc);
                igDragFloat("##sy", &nd->sample_pos[i][1], 0.01f, -1e4f, 1e4f, "y %.2f", 0);
                if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Posição do clipe"), false);
            }
            igSameLine(0, 2 * sc);
            if (ui_icon_button("##sdel", ICON_CLOSE, false, NULL)) remove = i;
            igPopID();
        }
        if (remove >= 0) {
            for (int i = remove; i + 1 < nd->sample_count; i++) {
                nd->sample_action[i] = nd->sample_action[i + 1];
                nd->sample_pos[i][0] = nd->sample_pos[i + 1][0];
                nd->sample_pos[i][1] = nd->sample_pos[i + 1][1];
            }
            nd->sample_count--;
            changed(app, g, N_("Remover clipe"), false);
        }
        if (nd->sample_count < AG_MAX_SAMPLES && igSmallButton(TR("+ clipe"))) {
            int i = nd->sample_count++;
            nd->sample_action[i] = -1;
            nd->sample_pos[i][0] = rnd ? 1.0f : (float)i;
            nd->sample_pos[i][1] = 0.0f;
            changed(app, g, N_("Adicionar clipe"), false);
        }
        if (!rnd) {
            igDragFloat(TR("Velocidade"), &nd->fval[0], 0.01f, -10.0f, 10.0f, "%.2f", 0);
            if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Velocidade"), false);
            bool loop = nd->ival[0] != 0;
            if (igCheckbox(TR("Repetir"), &loop)) {
                nd->ival[0] = loop;
                changed(app, g, N_("Repetir"), false);
            }
            igTextDisabled(TR("Os clipes andam sincronizados pela fase (passos alinhados)."));
        } else {
            igDragInt(TR("Semente"), &nd->ival[0], 0.2f, 0, 100000, "%d", 0);
            if (igIsItemDeactivatedAfterEdit()) changed(app, g, N_("Semente"), true);
        }
    }
    if (nd->type == AGN_STATE_MACHINE && igButton(TR("Abrir máquina de estados (Tab)"), V2(-1, 0))) s_ag.sm_node = g->active;
    if (nd->type == AGN_TWO_BONE_IK || nd->type == AGN_LOOK_AT)
        igTextWrapped(TR("Sem osso alvo, o alvo é o ponto X/Y/Z (espaço da armature): ligue parâmetros a ele."));
    if (nd->type == AGN_SPRING)
        igTextWrapped(TR("Simulada no espaço do mundo: mover o objeto faz a cadeia balançar. Determinística na timeline."));
    (void)arm;
    (void)object;
}

// --- The editor ----------------------------------------------------------------------------------------------------

void animgraph_editor_draw(App* app, float x, float y, float w, float h) {
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale;
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                          ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoTitleBar;
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("AnimGraph"), "animgraph", x, y, w, h, wf)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    int object;
    int gi = editor_graph(app, &object);
    AnimGraph* g = scene_graph(s, gi);
    const Armature* arm = graph_armature(app, object);
    if (s_ag.sm_node >= 0 && s_ag.sm_graph != gi) s_ag.sm_node = -1; // the graph changed under the state machine view

    // Header
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    igSetNextItemWidth(170 * sc);
    if (igBeginCombo("##graph", g ? g->name : TR("(nenhum AnimGraph)"), 0)) {
        for (int i = 0; i < s->graph_cap; i++) {
            if (!s->graphs[i].used) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->graphs[i].name, gi == i, 0, V2(0, 0))) {
                app->ag_editor_graph = i;
                if (object >= 0) {
                    s->objects[object].anim_graph = i;
                    s->objects[object].anim_graph_on = true;
                    app_anim_changed(app);
                }
                undo_push(app, N_("AnimGraph do objeto"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Novo"), ICON_ADD, 0)) app_graph_new(app);
    if (g) {
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Duplicar"), ICON_DUPLICATE, 0)) {
            int c = scene_copy_graph(s, gi);
            if (c >= 0) {
                app->ag_editor_graph = c;
                if (object >= 0) s->objects[object].anim_graph = c;
                undo_push(app, N_("Duplicar AnimGraph"));
            }
        }
        igSameLine(0, 4 * sc);
        char name[AG_GRAPH_NAME_LEN];
        snprintf(name, sizeof name, "%s", g->name);
        igSetNextItemWidth(120 * sc);
        if (igInputText("##gname", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && name[0]) {
            snprintf(g->name, sizeof g->name, "%s", name);
            undo_push(app, N_("Renomear AnimGraph"));
        }
        if (object >= 0) {
            igSameLine(0, 10 * sc);
            bool on = s->objects[object].anim_graph_on && s->objects[object].anim_graph == gi;
            if (igCheckbox(TR("Ativo"), &on)) {
                s->objects[object].anim_graph = gi;
                s->objects[object].anim_graph_on = on;
                app_anim_changed(app);
                undo_push(app, N_("AnimGraph do objeto"));
            }
            igSameLine(0, 8 * sc);
            bool live = app->ag_live_object == object;
            float fh = igGetFrameHeight();
            if (ui_icon_button_ex("##live", live ? ICON_PAUSE : ICON_PLAY, live, NULL, fh * 1.25f, fh, icon_size(), g_theme.widget,
                                  COL32(40, 120, 60, 255)))
                app_graph_live(app, !live);
            ui_tooltip(TR("Prévia ao vivo: o grafo roda em tempo real e os parâmetros mudam pelos controles e teclas"), -1);
            igSameLine(0, 2 * sc);
            if (ui_icon_button_ex("##rec", ICON_REC, app->ag_record, NULL, fh * 1.25f, fh, icon_size(), g_theme.widget,
                                  COL32(115, 31, 31, 255)))
                app->ag_record = !app->ag_record;
            ui_tooltip(TR("Gravar: com a timeline tocando, os valores ao vivo dos parâmetros viram keyframes"), -1);
        }
        if (s_ag.sm_node >= 0 && s_ag.sm_node < g->node_count) {
            igSameLine(0, 12 * sc);
            if (ui_button(TR("Voltar ao grafo"), ICON_DISCLOSURE_RIGHT, 0)) s_ag.sm_node = -1;
            igSameLine(0, 6 * sc);
            AgStateMachine* m = animgraph_node_sm(g, s_ag.sm_node);
            igAlignTextToFramePadding();
            igText("%s > %s", g->name, m ? (g->nodes[s_ag.sm_node].label[0] ? g->nodes[s_ag.sm_node].label : m->name) : "?");
        }
    }
    if (!g) {
        igSpacing();
        igTextWrapped(TR("Nenhum AnimGraph. Selecione uma armature e clique em Novo: o grafo calcula a pose dela a cada "
                         "quadro (clipes, blend spaces, máquinas de estados, IK, molas...)."));
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    AgDebug dbg;
    bool has_dbg = object >= 0 && s->objects[object].anim_graph == gi && s->objects[object].anim_graph_on &&
                   animgraph_debug(s, object, &dbg);

    // Side panel
    ImVec2_c c0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    float panel_w = fminf(300.0f * sc, avail.x * 0.42f);
    igBeginChild_Str("##agpanel", V2(panel_w, avail.y), ImGuiChildFlags_Borders, 0);
    if (igBeginTabBar("##agtabs", 0)) {
        if (igBeginTabItem(TR("Parâmetros"), NULL, 0)) {
            params_panel(app, g, object);
            igEndTabItem();
        }
        // A click on a node, state or transition brings the Details tab forward (once).
        ImGuiTabItemFlags df = s_ag.details_tab == 1 ? ImGuiTabItemFlags_SetSelected : 0;
        s_ag.details_tab = 0;
        if (igBeginTabItem(TR("Detalhes"), NULL, df)) {
            details_panel(app, g, arm, object);
            igEndTabItem();
        }
        igEndTabBar();
    }
    igEndChild();
    igSameLine(0, 4 * sc);
    // Live parameter keys while the mouse is over the editor
    bool area_hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    if (object >= 0 && app->ag_live_object == object && area_hovered && !io->WantTextInput && s_ag.capture_param < 0) {
        for (int p = 0; p < g->param_count; p++) {
            AgParam* par = &g->params[p];
            float v = animgraph_param_value(s, object, p);
            bool up = par->key_up && igIsKeyDown_Nil((ImGuiKey)par->key_up);
            bool dn = par->key_down && igIsKeyDown_Nil((ImGuiKey)par->key_down);
            if (par->type == AGP_TRIGGER) {
                if (par->key_up && igIsKeyPressed_Bool((ImGuiKey)par->key_up, false)) animgraph_fire_trigger(s, object, p);
                continue;
            }
            if (par->type == AGP_BOOL) {
                if (par->key_up) animgraph_set_param_value(s, object, p, up ? 1.0f : 0.0f);
                continue;
            }
            if (!par->key_up && !par->key_down) continue;
            float target = up ? par->max : dn ? par->min : par->value; // released: back to the default
            float step = par->rate * io->DeltaTime * fmaxf(par->max - par->min, 1e-3f);
            if (v < target) v = fminf(target, v + step);
            else v = fmaxf(target, v - step);
            animgraph_set_param_value(s, object, p, v);
        }
    }

    // Canvas
    ImVec2_c cc0 = igGetCursorScreenPos(), cav = igGetContentRegionAvail();
    if (cav.x < 20 || cav.y < 20) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    (void)c0;
    igBeginChild_Str("##agcanvas", cav, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImDrawList* dl = igGetWindowDrawList();
    float cx0 = cc0.x, cy0 = cc0.y, cx1 = cc0.x + cav.x, cy1 = cc0.y + cav.y;
    ImDrawList_AddRectFilled(dl, V2(cx0, cy0), V2(cx1, cy1), g_theme.node_bg, 0, 0);
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                   io->MousePos.x >= cx0 && io->MousePos.x < cx1 && io->MousePos.y >= cy0 && io->MousePos.y < cy1;
    app->animgraph_hovered |= hovered;
    bool in_sm = s_ag.sm_node >= 0 && s_ag.sm_node < g->node_count && animgraph_node_sm(g, s_ag.sm_node);
    AgStateMachine* sm = in_sm ? animgraph_node_sm(g, s_ag.sm_node) : NULL;
    float* vx = in_sm ? &sm->view_x : &g->view_x;
    float* vy = in_sm ? &sm->view_y : &g->view_y;
    float* zoom = in_sm ? &sm->zoom : &g->zoom;
    if (*zoom <= 0.0f) *zoom = 1.0f;
    if (first_view(ui_current_area(), gi * (AG_MAX_NODES + 1) + (in_sm ? s_ag.sm_node + 1 : 0))) {
        if (in_sm) frame_sm(sm, cav.x, cav.y, sc);
        else frame_all(g, cav.x, cav.y, sc);
    }
    s_ox = cx0;
    s_oy = cy0;
    s_vx = *vx;
    s_vy = *vy;
    s_zp = *zoom * sc;
    float mx = io->MousePos.x, my = io->MousePos.y;
    float step = 40.0f * s_zp;
    if (step > 6.0f) {
        float gx = fmodf(*vx * s_zp, step), gyv = fmodf(*vy * s_zp, step);
        for (float xx = cx0 - gx; xx < cx1; xx += step) ImDrawList_AddLine(dl, V2(xx, cy0), V2(xx, cy1), g_theme.node_grid, 1.0f);
        for (float yy = cy0 - gyv; yy < cy1; yy += step) ImDrawList_AddLine(dl, V2(cx0, yy), V2(cx1, yy), g_theme.node_grid, 1.0f);
    }
    // Navigation (both views)
    if (hovered && s_ag.mode == AGD_NONE) {
        if (io->MouseWheel != 0.0f) {
            float bx = exu(mx), by = eyu(my);
            *zoom = clampf(*zoom * powf(1.15f, io->MouseWheel), 0.25f, 3.0f);
            s_zp = *zoom * sc;
            *vx = bx - (mx - s_ox) / s_zp;
            *vy = by - (my - s_oy) / s_zp;
            s_vx = *vx;
            s_vy = *vy;
        }
    }
    // The middle button (Alt+left with Emulate 3 Button Mouse) pans, Ctrl+middle zooms (ui_nav2d)
    static UiNav2D s_nav;
    float ndx, ndy, nzoom, nax, nay;
    int nav = ui_nav2d(&s_nav, hovered && (s_ag.mode == AGD_NONE || s_ag.mode == AGD_PAN), true, &ndx, &ndy, &nzoom,
                       &nax, &nay);
    if (nav != UI_NAV_NONE) {
        s_ag.mode = AGD_PAN;
        s_ag.owner = ui_current_area();
        if (nav == UI_NAV_PAN) {
            *vx -= ndx / s_zp;
            *vy -= ndy / s_zp;
        } else {
            float bx = exu(nax), by = eyu(nay);
            *zoom = clampf(*zoom * nzoom, 0.25f, 3.0f);
            s_zp = *zoom * sc;
            *vx = bx - (nax - s_ox) / s_zp;
            *vy = by - (nay - s_oy) / s_zp;
        }
        s_vx = *vx;
        s_vy = *vy;
    } else if (s_ag.mode == AGD_PAN && s_ag.owner == ui_current_area()) {
        s_ag.mode = AGD_NONE;
    }
    igPushFont(NULL, ui_font_px(15.0f * s_zp)); // the text with the boxes (s_zp already has the UI scale)
    if (in_sm) {
        s_ag.sm_graph = gi;
        draw_state_machine(app, g, s_ag.sm_node, dl, hovered, &dbg, has_dbg, cx1, cy1);
        if (hovered && input_action(app, KM_AGE_ENTER)) s_ag.sm_node = -1;
        if (hovered && !io->WantTextInput && input_action(app, KM_AGE_FRAME_ALL)) frame_sm(sm, cav.x, cav.y, sc);
        igPopFont();
        igEndChild();
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    // Pose graph: nodes over links
    igPushStyleVar_Vec2(ImGuiStyleVar_FramePadding, V2(5.0f * s_zp, fmaxf((ROW * s_zp - igGetFontSize()) * 0.5f - 2.0f, 0.0f)));
    igPushStyleVar_Vec2(ImGuiStyleVar_ItemSpacing, V2(4.0f * s_zp, 2.0f * s_zp));
    igPushStyleVar_Float(ImGuiStyleVar_FrameRounding, 3.0f * s_zp);
    ImDrawList_ChannelsSplit(dl, 2);
    ImDrawList_ChannelsSetCurrent(dl, 1);
    for (int n = 0; n < g->node_count; n++)
        if (n != g->active) draw_node(app, g, n, dl, arm, &dbg, has_dbg);
    if (g->active >= 0 && g->active < g->node_count) draw_node(app, g, g->active, dl, arm, &dbg, has_dbg);
    if (hovered && !in_sm) { // F1 over a node opens its entry in the manual's node reference
        int hn = hit_node(g, mx, my);
        if (hn >= 0) {
            char key[96];
            snprintf(key, sizeof key, "AnimGraph.%s", ag_node_def(g->nodes[hn].type)->idname);
            ui_docs_hover_node(key);
        }
    }
    if (s_ag.sm_graph == -3) { // a node's "Open" button
        s_ag.sm_graph = gi;
    }
    ImDrawList_ChannelsSetCurrent(dl, 0);
    for (int l = 0; l < g->link_count; l++) {
        const AgLink* k = &g->links[l];
        if (s_ag.mode == AGD_LINK && s_ag.relinking && k->to == s_ag.to && k->to_sock == s_ag.to_sock) continue;
        int type = ag_node_def(g->nodes[k->from].type)->out;
        float wgt = has_dbg ? dbg.node_weight[k->from] : 0.0f;
        float thick = type == AGS_POSE ? 2.0f + 2.0f * wgt : 1.5f;
        draw_link(dl, s_geom[k->from].out, s_geom[k->to].in[k->to_sock], socket_color(type), s_zp, thick);
    }
    if (s_ag.mode == AGD_LINK && s_ag.owner == ui_current_area()) {
        ImVec2_c a = s_ag.from >= 0 ? s_geom[s_ag.from].out : V2(mx, my);
        ImVec2_c b = s_ag.from >= 0 ? V2(mx, my) : s_geom[s_ag.to].in[s_ag.to_sock];
        draw_link(dl, a, b, g_theme.node_drag_link, s_zp, 2.0f);
    }
    ImDrawList_ChannelsMerge(dl);
    igPopStyleVar(3);
    igPopFont();

    // Interaction
    bool widget = igIsAnyItemActive() || igIsAnyItemHovered();
    bool mine = s_ag.mode == AGD_NONE || s_ag.owner == ui_current_area();
    if (hovered && s_ag.mode == AGD_NONE) {
        s_ag.owner = ui_current_area();
        int node, sock;
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !widget) {
            s_ag.start_x = mx;
            s_ag.start_y = my;
            s_ag.moved = false;
            s_ag.relinking = false;
            if (hit_output(g, mx, my, &node)) {
                s_ag.mode = AGD_LINK;
                s_ag.from = node;
                s_ag.to = -1;
            } else if (hit_input(g, mx, my, &node, &sock)) {
                int l = animgraph_input_link(g, node, sock);
                s_ag.mode = AGD_LINK;
                s_ag.to = node;
                s_ag.to_sock = sock;
                if (l >= 0) {
                    s_ag.from = g->links[l].from;
                    s_ag.relinking = true;
                } else {
                    s_ag.from = -1;
                }
            } else {
                int hn = hit_node(g, mx, my);
                if (hn >= 0) {
                    if (io->KeyShift) {
                        g->nodes[hn].selected = !g->nodes[hn].selected;
                        if (g->nodes[hn].selected) g->active = hn;
                    } else if (!g->nodes[hn].selected) {
                        select_only(g, hn);
                    } else {
                        g->active = hn;
                    }
                    s_ag.details_tab = 1;
                    begin_grab(g, mx, my);
                    s_ag.mode = AGD_NODES;
                } else {
                    s_ag.mode = AGD_BOX;
                }
            }
        }
        if (igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left)) {
            int hn = hit_node(g, mx, my);
            if (hn >= 0 && g->nodes[hn].type == AGN_STATE_MACHINE) {
                s_ag.sm_node = hn;
                s_ag.sm_graph = gi;
                s_ag.mode = AGD_NONE;
            }
        }
        if (!io->WantTextInput && !igIsAnyItemActive()) {
            if (input_action(app, KM_AGE_ADD)) {
                s_ag.add_x = exu(mx);
                s_ag.add_y = eyu(my);
                s_ag.open_add = true;
            }
            if (input_action(app, KM_AGE_SELECT_ALL)) {
                bool all = true;
                for (int i = 0; i < g->node_count; i++) all = all && g->nodes[i].selected;
                for (int i = 0; i < g->node_count; i++) g->nodes[i].selected = !all;
            }
            if (input_action(app, KM_AGE_DELETE)) delete_selected(app, g);
            if (input_action(app, KM_AGE_DUPLICATE)) {
                duplicate_selected(app, g);
                begin_grab(g, mx, my);
            }
            if (input_action(app, KM_AGE_COPY)) {
                int n = clipboard_graph_copy(g);
                if (n) app_set_status(app, TR("%d node(s) copiado(s)"), n);
            }
            if (input_action(app, KM_AGE_PASTE)) {
                int n = clipboard_graph_paste(g, exu(mx), eyu(my));
                if (n) {
                    changed(app, g, N_("Colar nodes"), true);
                    app_set_status(app, TR("%d node(s) colado(s)"), n);
                } else {
                    app_set_status(app, "%s", clipboard_graph_empty() ? TR("Nada copiado") : TR("O grafo está cheio"));
                }
            }
            if (input_action(app, KM_AGE_FRAME_ALL)) frame_all(g, cav.x, cav.y, sc);
            if (input_action(app, KM_AGE_ENTER) && g->active >= 0 && g->nodes[g->active].type == AGN_STATE_MACHINE) {
                s_ag.sm_node = g->active;
                s_ag.sm_graph = gi;
            }
        }
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) && !widget) {
            s_ag.add_x = exu(mx);
            s_ag.add_y = eyu(my);
            s_ag.open_add = true;
        }
    }
    switch (mine ? s_ag.mode : AGD_NONE) {
    case AGD_NODES:
    case AGD_GRAB: {
        if (s_ag.mode == AGD_GRAB) ui_precision_modal();
        ui_wrap_request_window(); // continuous grab
        float dx = (mx - s_ag.start_x) / s_zp, dy = (my - s_ag.start_y) / s_zp;
        if (fabsf(mx - s_ag.start_x) + fabsf(my - s_ag.start_y) > 3.0f) s_ag.moved = true;
        if (s_ag.moved || s_ag.mode == AGD_GRAB)
            for (int i = 0; i < g->node_count; i++)
                if (g->nodes[i].selected) {
                    g->nodes[i].x = s_ag.grab_ox[i] + dx;
                    g->nodes[i].y = s_ag.grab_oy[i] + dy;
                }
        bool done = s_ag.mode == AGD_NODES ? !igIsMouseDown_Nil(ImGuiMouseButton_Left)
                                           : (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsKeyPressed_Bool(ImGuiKey_Enter, false));
        bool cancel = s_ag.mode == AGD_GRAB && (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false));
        if (cancel) {
            for (int i = 0; i < g->node_count; i++) {
                g->nodes[i].x = s_ag.grab_ox[i];
                g->nodes[i].y = s_ag.grab_oy[i];
            }
            s_ag.mode = AGD_NONE;
        } else if (done) {
            if (s_ag.moved) undo_push(app, N_("Mover nodes"));
            s_ag.mode = AGD_NONE;
        }
        break;
    }
    case AGD_LINK:
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            int node, sock;
            bool ok = false;
            if (s_ag.from >= 0 && hit_input(g, mx, my, &node, &sock)) {
                if (s_ag.relinking) animgraph_unlink(g, s_ag.to, s_ag.to_sock);
                ok = animgraph_link(g, s_ag.from, node, sock) || s_ag.relinking;
                if (!ok) app_set_status(app, "%s", TR("Ligação inválida (tipos diferentes ou ciclo)"));
            } else if (s_ag.from < 0 && hit_output(g, mx, my, &node)) {
                ok = animgraph_link(g, node, s_ag.to, s_ag.to_sock);
                if (!ok) app_set_status(app, "%s", TR("Ligação inválida (tipos diferentes ou ciclo)"));
            } else if (s_ag.relinking) {
                animgraph_unlink(g, s_ag.to, s_ag.to_sock);
                ok = true;
            }
            if (ok) changed(app, g, N_("Ligar nodes"), true);
            s_ag.mode = AGD_NONE;
        }
        break;
    case AGD_BOX: {
        float bx0 = fminf(s_ag.start_x, mx), by0 = fminf(s_ag.start_y, my), bx1 = fmaxf(s_ag.start_x, mx), by1 = fmaxf(s_ag.start_y, my);
        ui_select_box(dl, V2(bx0, by0), V2(bx1, by1));
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            bool click = bx1 - bx0 < 4.0f && by1 - by0 < 4.0f;
            if (!io->KeyShift)
                for (int i = 0; i < g->node_count; i++) g->nodes[i].selected = false;
            if (click) g->active = -1;
            else
                for (int i = 0; i < g->node_count; i++)
                    if (s_geom[i].x1 >= bx0 && s_geom[i].x0 <= bx1 && s_geom[i].y1 >= by0 && s_geom[i].y0 <= by1) {
                        g->nodes[i].selected = true;
                        g->active = i;
                    }
            s_ag.mode = AGD_NONE;
        }
        break;
    }
    default: break;
    }
    if (s_ag.open_add && s_ag.owner == ui_current_area()) {
        igOpenPopup_Str("##ag_add", 0);
        s_ag.open_add = false;
    }
    if (igBeginPopup("##ag_add", 0)) {
        igSeparatorText(TR("Adicionar node"));
        add_menu(app, g);
        igEndPopup();
    }
    if (g->node_count <= 1) { // a hint on an empty graph
        const char* hint = TR("Shift+A ou botão direito: adicionar nodes. Ligue uma pose à Pose de saída.");
        ImVec2_c ts = igCalcTextSize(hint, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2((cx0 + cx1 - ts.x) * 0.5f, cy1 - ts.y - 12 * sc), g_theme.text_dim, hint, NULL);
    }
    igEndChild();
    ui_area_end();
    igPopStyleVar(1);
}
