// The Retopology workspace's UI (app_retopo.h): the tools' bar, the Retopology panel (target, overlay, projection,
// symmetry, brush sizes, the automatic retopology with its guides and report) and the previews on the viewport.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "app_retopo.h"
#include "i18n.h"
#include "icons.h"
#include "ui.h"

typedef struct RtTool {
    IconId icon;
    const char* label; // msgid
    const char* tip;   // msgid
    int tool;          // RetopoTool, or -1 for an operator
    int op;            // RetopoOp when tool < 0
} RtTool;

static const RtTool g_rt_tools[] = {
    { ICON_RT_DRAW, N_("Desenhar quads"),
      N_("Quad Draw / Poly Build: clique na superfície adiciona um ponto (ligado ao anterior); perto de uma borda, "
         "estende um quad até o mouse; Shift+clique preenche o quad dos pontos em volta; Ctrl+clique insere um loop; "
         "Ctrl+Shift+clique apaga; arraste um vértice para movê-lo (solta sobre outro e solda); Shift+arrastar relaxa"),
      RT_TOOL_DRAW, 0 },
    { ICON_RT_STRIPS, N_("Faixas (PolyStrips)"),
      N_("Arraste sobre a superfície: uma faixa de quads segue o traço, da largura do pincel; começando ou terminando "
         "numa borda, solda nela"),
      RT_TOOL_STRIPS, 0 },
    { ICON_RT_CONTOURS, N_("Contornos"),
      N_("Arraste atravessando uma parte cilíndrica (braço, perna, dedo, pescoço): um anel em volta dela; o anel seguinte "
         "se liga ao selecionado com quads. Ctrl+roda muda o número de vértices"),
      RT_TOOL_CONTOURS, 0 },
    { ICON_RT_STROKES, N_("Traços"),
      N_("Sem nada selecionado, o traço vira uma corrente de vértices; com uma corrente ou borda selecionada, o traço "
         "faz a grade de quads até ele"),
      RT_TOOL_STROKES, 0 },
    { ICON_RT_TWEAK, N_("Ajustar"), N_("Pincel: arrasta os vértices sob ele, que continuam na superfície"), RT_TOOL_TWEAK, 0 },
    { ICON_RT_RELAX, N_("Relaxar"), N_("Pincel: espaça os vértices por igual, na superfície"), RT_TOOL_RELAX, 0 },
    { ICON_NONE, NULL, NULL, 0, 0 },
    { ICON_RT_PATCH, N_("Remendo"),
      N_("Fecha o loop de borda selecionado com quads (grade quando tem 4 lados opostos iguais; senão anéis e uma escada)"),
      -1, RT_OP_PATCH },
    { ICON_RT_PROJECT, N_("Projetar na superfície"), N_("Leva os vértices selecionados (ou todos) para a superfície do alvo"),
      -1, RT_OP_PROJECT },
    { ICON_RT_RELAX_SEL, N_("Relaxar a seleção"), N_("Relaxa os vértices selecionados (ou todos) sobre a superfície, a borda fica"),
      -1, RT_OP_RELAX },
    { ICON_RT_MIRROR, N_("Espelho X"),
      N_("Simetria em X: os vértices perto de X = 0 ficam nele e a malha ganha um modificador Mirror com recorte"), -1,
      RT_OP_MIRROR },
    { ICON_NONE, NULL, NULL, 0, 0 },
    { ICON_RT_GUIDE, N_("Guias"),
      N_("Desenhe curvas sobre o alvo: a retopologia automática faz o fluxo das arestas segui-las (como as guias do "
         "ZRemesher). Funciona também no Modo Objeto"),
      RT_TOOL_GUIDES, 0 },
    { ICON_RT_AUTO, N_("Retopologia automática"),
      N_("Uma malha de quads nova sobre o alvo, com os ajustes do painel Retopologia (em segundo plano)"), -1, RT_OP_AUTO },
};

static void draw_toolbar(App* app) {
    RetopoState* r = app_retopo(app);
    if (ui_toolbar_begin("rt_toolbar", 1)) { // right of the main shelf and of the modeling one in Edit Mode
        for (size_t i = 0; i < sizeof g_rt_tools / sizeof g_rt_tools[0]; i++) {
            const RtTool* t = &g_rt_tools[i];
            if (!t->label) {
                ui_toolbar_group();
                continue;
            }
            igPushID_Int((int)i);
            bool on = t->tool > 0 ? (r && r->tool == t->tool)
                                  : (t->op == RT_OP_MIRROR ? app->scene.retopo.mirror_x
                                                           : (t->op == RT_OP_AUTO && app_retopo_running(app)));
            if (ui_toolbar_button("##rtt", t->icon, on, TR(t->label), TR(t->tip), -1, false)) {
                if (t->tool > 0) app_retopo_set_tool(app, t->tool);
                else app_retopo_op(app, t->op);
            }
            igPopID();
        }
    }
    ui_toolbar_end();
}

// ---------------------------------------------------------------------------
// The Retopology panel
// ---------------------------------------------------------------------------

static void target_combo(App* app) {
    Scene* s = &app->scene;
    int t = app_retopo_target(app);
    const char* cur = t >= 0 ? s->objects[t].name : TR("(nenhum)");
    igSetNextItemWidth(-1);
    if (igBeginCombo("##rttarget", cur, 0)) {
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (!object_has_mesh(o) || (app->mode != MODE_OBJECT && i == app->edit_object)) continue;
            char label[160];
            const Mesh* m = &s->meshes[o->mesh];
            snprintf(label, sizeof label, "%s  (%u %s)##%d", o->name, m->tri_count, TR("triângulos"), i);
            if (igSelectable_Bool(label, i == t, 0, V2(0, 0))) app_retopo_set_target(app, i);
        }
        igEndCombo();
    }
    ui_tooltip(TR("O objeto retopologizado (o high poly): as ferramentas desenham na superfície dele"), -1);
}

// The retopo mesh (drawn over the target): its name and a button to edit it, or what to do without one.
static void retopo_mesh_row(App* app) {
    Scene* s = &app->scene;
    int rm = app_retopo_mesh_object(app);
    igTextUnformatted(TR("Malha de retopo"), NULL);
    if (rm < 0) {
        igTextDisabled("%s", TR("(nenhuma: crie com Nova malha de retopo)"));
        return;
    }
    bool editing = app->mode == MODE_EDIT && app->edit_object == rm;
    igText("%s%s", s->objects[rm].name, editing ? TR("  (Modo Edição)") : "");
    if (!editing && app_retopo_target(app) >= 0 && ui_button(TR("Editar a malha de retopo"), ICON_EDIT_MODE, -1))
        app_retopo_op(app, RT_OP_EDIT_RETOPO);
}

// The Retopo tab of the 3D view's side panel (N): target, overlay, the tools' sizes, the automatic retopology
void ui_retopo_sidebar_body(App* app) {
    float sc = app->ui_scale;
    Scene* s = &app->scene;
    SceneRetopo* sr = &s->retopo;
    RetopoState* r = app_retopo(app);
    if (!r) return;
    (void)sc;
    (void)sr;
    {
            igTextUnformatted(TR("Alvo (high poly)"), NULL);
            target_combo(app);
            ui_tooltip(TR("No espaço de trabalho Retopology, selecionar uma malha no Modo Objeto a torna o alvo; "
                          "selecionar a malha de retopo entra no Modo Edição nela"),
                       -1);
            if (ui_button(TR("Usar o objeto ativo"), ICON_OBJECT, -1)) app_retopo_op(app, RT_OP_TARGET_ACTIVE);
            retopo_mesh_row(app);
            if (ui_button(TR("Nova malha de retopo"), ICON_ADD, -1)) app_retopo_op(app, RT_OP_NEW_MESH);
            ui_tooltip(TR("Um objeto de malha vazio sobre o alvo, já no Modo Edição, para desenhar a retopo"), -1);

            igSeparatorText(TR("Exibição e encaixe"));
            igCheckbox(TR("Overlay de retopologia"), &sr->overlay);
            ui_tooltip(TR("A malha editada aparece por cima do alvo, translúcida (o overlay Retopology do Blender)"), -1);
            if (sr->overlay) {
                igSetNextItemWidth(130.0f * sc);
                ui_slider_float(TR("Deslocamento"), &sr->offset, 0.0f, 0.5f, "%.3f m");
                igSetNextItemWidth(130.0f * sc);
                ui_slider_float(TR("Opacidade"), &sr->alpha, 0.0f, 1.0f, "%.2f");
            }
            igCheckbox(TR("Desenhar em todos os objetos visíveis"), &sr->all_visible);
            ui_tooltip(TR("As ferramentas desenham sobre qualquer malha visível (como as fontes do RetopoFlow); desligado, só "
                          "sobre o alvo"),
                       -1);
            igCheckbox(TR("Projetar na superfície"), &sr->project);
            ui_tooltip(TR("Vértices novos e movidos (também com G/R/S) caem na superfície do alvo"), -1);
            bool mx = sr->mirror_x;
            if (igCheckbox(TR("Espelho X"), &mx)) app_retopo_op(app, RT_OP_MIRROR);

            igSeparatorText(TR("Ferramentas"));
            igSetNextItemWidth(130.0f * sc);
            ui_slider_float(TR("Raio do pincel"), &r->brush_px, 10.0f, 300.0f, "%.0f px");
            igSetNextItemWidth(130.0f * sc);
            ui_slider_float(TR("Força"), &r->strength, 0.05f, 1.0f, "%.2f");
            igSetNextItemWidth(130.0f * sc);
            ui_slider_float(TR("Largura da faixa"), &r->strip_px, 8.0f, 200.0f, "%.0f px");
            igSetNextItemWidth(130.0f * sc);
            ui_slider_float(TR("Espaçamento do traço"), &r->stroke_px, 6.0f, 200.0f, "%.0f px");
            igSetNextItemWidth(130.0f * sc);
            ui_next_hard_range(3, 256); // retopo_tools.c draws up to 256
            ui_slider_int(TR("Vértices do contorno"), &r->contour_count, 3, 128, "%d");
            igSetNextItemWidth(130.0f * sc);
            ui_slider_float(TR("Solda"), &r->weld_px, 2.0f, 40.0f, "%.0f px");
            ui_tooltip(TR("Pontos novos a menos disso (na tela) de um vértice se juntam a ele (o Auto-weld do Quad Draw)"), -1);

            igSeparatorText(TR("Retopologia automática"));
            igSetNextItemWidth(130.0f * sc);
            igDragInt(TR("Faces alvo"), &sr->auto_faces, 20.0f, 50, 2000000, "%d", 0);
            if (sr->auto_faces < 50) sr->auto_faces = 50;
            igSetNextItemWidth(130.0f * sc);
            ui_slider_float(TR("Densidade adaptativa"), &sr->auto_adaptive, 0.0f, 1.0f, "%.2f");
            ui_tooltip(TR("0: quads do mesmo tamanho; mais: quads menores onde a superfície curva (o Adaptive Size do "
                          "ZRemesher / Quad Remesher)"),
                       -1);
            igCheckbox(TR("Só quads"), &sr->auto_pure_quads);
            ui_tooltip(TR("Ligado: 100% quads. Desligado: quad dominante (alguns triângulos e pentágonos)"), -1);
            igCheckbox(TR("Detectar arestas vivas"), &sr->auto_detect_sharp);
            if (sr->auto_detect_sharp) {
                float deg = sr->auto_sharp_angle * 180.0f / TL_PI;
                igSetNextItemWidth(130.0f * sc);
                if (ui_slider_float(TR("Ângulo"), &deg, 5.0f, 90.0f, "%.0f°")) sr->auto_sharp_angle = deg * TL_PI / 180.0f;
            }
            igCheckbox(TR("Manter as bordas"), &sr->auto_keep_boundary);
            igCheckbox(TR("Respeitar seams"), &sr->auto_use_seams);
            igCheckbox(TR("Respeitar materiais"), &sr->auto_use_materials);
            ui_tooltip(TR("As divisas entre materiais (ou grupos de faces) viram loops de arestas (o KeepGroups do ZRemesher)"),
                       -1);
            igTextUnformatted(TR("Simetria"), NULL);
            igSameLine(0, 6 * sc);
            static const char* ax[3] = { "X", "Y", "Z" };
            for (int a = 0; a < 3; a++) {
                bool on = sr->auto_symmetry & (1 << a);
                char id[16];
                snprintf(id, sizeof id, "%s##rtsym%d", ax[a], a);
                if (igCheckbox(id, &on)) sr->auto_symmetry = (uint8_t)(on ? sr->auto_symmetry | (1 << a) : sr->auto_symmetry & ~(1 << a));
                if (a < 2) igSameLine(0, 6 * sc);
            }
            igSetNextItemWidth(130.0f * sc);
            ui_slider_float(TR("Seguir a curvatura"), &sr->auto_curvature, 0.0f, 1.0f, "%.2f");
            igSetNextItemWidth(130.0f * sc);
            ui_slider_float(TR("Força das guias"), &sr->auto_guide_strength, 0.0f, 1.0f, "%.2f");
            igSetNextItemWidth(130.0f * sc);
            ui_slider_int(TR("Suavização"), &sr->auto_smooth, 0, 40, "%d");
            igText(TR("Guias: %u"), sr->guide_count);
            if (sr->guide_count) {
                igSameLine(0, 8 * sc);
                if (igSmallButton(TR("Desfazer guia"))) app_retopo_op(app, RT_OP_UNDO_GUIDE);
                igSameLine(0, 4 * sc);
                if (igSmallButton(TR("Limpar"))) app_retopo_op(app, RT_OP_CLEAR_GUIDES);
            }
            bool running = app_retopo_running(app);
            if (running) igBeginDisabled(true);
            if (ui_button(running ? TR("Retopologizando...") : TR("Retopologizar"), ICON_RT_AUTO, -1))
                app_retopo_op(app, RT_OP_AUTO);
            if (running) igEndDisabled();
            if (r->have_report) {
                igSeparatorText(TR("Resultado"));
                igText("%s", r->report_name);
                igText(TR("%u faces, %.1f%% quads"), r->report.faces, r->report.quad_pct);
                igText(TR("%u vértices irregulares (%.1f%%)"), r->report.irregular, r->report.irregular_pct);
                igText(TR("Desvio médio do ângulo reto: %.1f°"), r->report.angle_dev);
                igText(TR("Distância ao alvo: %.4f%% (máx. %.3f%%)"), 100.0f * r->report.dist_mean,
                       100.0f * r->report.dist_max);
                igText(TR("Tempo: %.2f s"), r->report_stats.t_total);
            }
    }
}

// ---------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------

static bool proj(App* app, vec3 w, float* x, float* y) { return view3d_project(&app->view, w, x, y); }

static void draw_guides(App* app, ImDrawList* dl) {
    Scene* s = &app->scene;
    SceneRetopo* sr = &s->retopo;
    int t = app_retopo_target(app);
    if (t < 0 || !sr->guide_count) return;
    mat4 w = object_matrix(&s->objects[t]);
    float sc = app->ui_scale;
    ImU32 col = COL32(255, 170, 40, 230);
    for (uint32_t g = 0; g < sr->guide_count; g++) {
        float lx = 0, ly = 0;
        bool have = false;
        for (uint32_t i = sr->guide_start[g]; i < sr->guide_start[g + 1]; i++) {
            float x, y;
            if (!proj(app, mat4_mul_point(w, sr->guide_pts[i]), &x, &y)) {
                have = false;
                continue;
            }
            if (have) ImDrawList_AddLine(dl, V2(lx, ly), V2(x, y), col, 2.5f * sc);
            lx = x;
            ly = y;
            have = true;
        }
        if (have) ImDrawList_AddCircleFilled(dl, V2(lx, ly), 3.5f * sc, col, 10);
    }
}

static void draw_previews(App* app, ImDrawList* dl) {
    RetopoState* r = app->retopo;
    if (!r) return;
    float sc = app->ui_scale;
    ImGuiIO* io = igGetIO_Nil();
    float mx = io->MousePos.x, my = io->MousePos.y;
    View3D* v = &app->view;
    bool inside = view3d_contains(v, mx, my);
    draw_guides(app, dl);
    // the stroke being drawn
    if (r->pressed && r->stroke_n > 1) {
        ImU32 col = r->tool == RT_TOOL_GUIDES ? COL32(255, 170, 40, 255) : COL32(90, 220, 255, 255);
        for (int i = 1; i < r->stroke_n; i++)
            ImDrawList_AddLine(dl, V2(r->stroke_px_pts[i - 1][0], r->stroke_px_pts[i - 1][1]),
                               V2(r->stroke_px_pts[i][0], r->stroke_px_pts[i][1]), col, 2.0f * sc);
        if (r->tool == RT_TOOL_STRIPS) // the strip's width
            for (int i = 0; i < r->stroke_n; i += 4)
                ImDrawList_AddCircle(dl, V2(r->stroke_px_pts[i][0], r->stroke_px_pts[i][1]), r->strip_px * sc * 0.5f,
                                     COL32(90, 220, 255, 60), 16, 1.0f);
    }
    if (r->pressed && r->tool == RT_TOOL_CONTOURS)
        ImDrawList_AddLine(dl, V2(r->press_x, r->press_y), V2(mx, my), COL32(90, 255, 140, 255), 2.0f * sc);
    if (!inside) return;
    // brushes
    if (r->tool == RT_TOOL_TWEAK || r->tool == RT_TOOL_RELAX || (r->tool == RT_TOOL_DRAW && io->KeyShift && r->pressed))
        ImDrawList_AddCircle(dl, V2(mx, my), r->brush_px * sc, COL32(255, 255, 255, 170), 48, 1.5f * sc);
    if (r->tool == RT_TOOL_STRIPS && !r->pressed)
        ImDrawList_AddCircle(dl, V2(mx, my), r->strip_px * sc * 0.5f, COL32(90, 220, 255, 140), 32, 1.2f * sc);
    if (r->tool != RT_TOOL_DRAW || r->pressed) return;
    // Draw: the vertex under the mouse, the extension quad, the fill
    Object* o = app_mode_object(app);
    Mesh* m = app_edit_mesh(app);
    if (!o || !m || !retopo_hover_valid(r, m)) return; // the hover indices are of the mesh as it is now
    mat4 w = object_matrix(o);
    if (io->KeyShift && r->fill_n >= 3 && r->fill_n <= 4) {
        ImVec2_c pts[4];
        for (int i = 0; i < r->fill_n; i++) {
            float x, y;
            proj(app, mat4_mul_point(w, m->co[r->fill[i]]), &x, &y);
            pts[i] = V2(x, y);
        }
        ImDrawList_AddConvexPolyFilled(dl, pts, r->fill_n, COL32(90, 220, 255, 60));
        ImDrawList_AddPolyline(dl, pts, r->fill_n, COL32(90, 220, 255, 230), 2.0f * sc, ImDrawFlags_Closed);
        return;
    }
    if (io->KeyCtrl && r->hover_edge != UINT32_MAX && r->hover_edge < m->edge_count && !io->KeyShift) {
        float ax, ay, bx, by;
        if (proj(app, mat4_mul_point(w, m->co[m->edges[r->hover_edge][0]]), &ax, &ay) &&
            proj(app, mat4_mul_point(w, m->co[m->edges[r->hover_edge][1]]), &bx, &by))
            ImDrawList_AddLine(dl, V2(ax, ay), V2(bx, by), COL32(255, 220, 40, 255), 3.0f * sc);
        return;
    }
    if (r->hover_vert != UINT32_MAX && r->hover_vert < m->vert_count) {
        float x, y;
        if (proj(app, mat4_mul_point(w, m->co[r->hover_vert]), &x, &y)) {
            ImU32 c = io->KeyCtrl && io->KeyShift ? COL32(255, 80, 80, 255) : COL32(90, 255, 140, 255);
            ImDrawList_AddCircle(dl, V2(x, y), 7.0f * sc, c, 16, 2.0f * sc);
        }
        return;
    }
    if (r->extend_ok) {
        ImVec2_c pts[4];
        bool ok = true;
        for (int i = 0; i < 4 && ok; i++) {
            float x, y;
            ok = proj(app, r->extend[i], &x, &y);
            pts[i] = V2(x, y);
        }
        if (ok) {
            ImDrawList_AddConvexPolyFilled(dl, pts, 4, COL32(90, 220, 255, 50));
            ImDrawList_AddPolyline(dl, pts, 4, COL32(90, 220, 255, 230), 1.5f * sc, ImDrawFlags_Closed);
            ImDrawList_AddCircleFilled(dl, pts[2], 3.5f * sc, COL32(255, 255, 255, 255), 10);
            ImDrawList_AddCircleFilled(dl, pts[3], 3.5f * sc, COL32(255, 255, 255, 255), 10);
        }
        return;
    }
    if (r->hover_ok) {
        float x, y;
        if (proj(app, r->hover_point, &x, &y)) ImDrawList_AddCircleFilled(dl, V2(x, y), 3.5f * sc, COL32(255, 255, 255, 220), 10);
    }
}

// The tool's keys on the viewport, under the header.
static void draw_hint(App* app, ImDrawList* dl, float top) {
    RetopoState* r = app->retopo;
    if (!r || r->tool == RT_TOOL_NONE) return;
    if (r->tool != RT_TOOL_GUIDES && (!app_edit_mesh(app) || app->edit_object == app_retopo_target(app))) return;
    static const char* hints[RT_TOOL_COUNT] = {
        "",
        N_("Desenhar: clique = ponto / estender borda · Shift+clique = preencher · Ctrl+clique = loop · Ctrl+Shift+clique = "
           "apagar · arrastar vértice = mover/soldar · Shift+arrastar = relaxar · Esc sai"),
        N_("Faixas: arraste sobre a superfície · a largura é a do círculo · Esc sai"),
        N_("Contornos: arraste atravessando a parte · com um anel selecionado, o novo se liga a ele · Ctrl+roda = vértices · "
           "Esc sai"),
        N_("Traços: arraste · com uma corrente selecionada faz a grade até o traço · Esc sai"),
        N_("Ajustar: arraste para mover os vértices sob o pincel · Esc sai"),
        N_("Relaxar: arraste para espaçar os vértices por igual · Esc sai"),
        N_("Guias: desenhe curvas sobre o alvo para orientar a retopologia automática · Esc sai"),
    };
    const char* t = TR(hints[r->tool]);
    View3D* v = &app->view;
    ImVec2_c sz;
    sz = igCalcTextSize(t, NULL, false, 0);
    float x = v->x + (v->w - sz.x) * 0.5f, y = v->y + v->h - sz.y - 30.0f * app->ui_scale;
    ImDrawList_AddRectFilled(dl, V2(x - 8, y - 4), V2(x + sz.x + 8, y + sz.y + 4), COL32(0, 0, 0, 150), 4.0f, 0);
    ImDrawList_AddText_Vec2(dl, V2(x, y), COL32(235, 235, 235, 255), t, NULL);
    (void)top;
}


void ui_retopo_draw_viewport(App* app, ImDrawList* dl, float top, bool active) {
    if (app->workspace != WS_RETOPO) return;
    draw_toolbar(app);
    draw_previews(app, dl);
    draw_hint(app, dl, top);
    (void)active; // the Retopo panel is a tab of the side panel (N): ui_retopo_sidebar_body
}
