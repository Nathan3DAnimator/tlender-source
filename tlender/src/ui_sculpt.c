// Sculpt Mode's UI: the toolbar of brushes and tools, the header (radius, strength, direction, symmetry, dyntopo,
// remesh), the brush panel (N), the brush cursor on the surface, the gestures, the menus (A mask, W face sets, Ctrl+Tab
// modes) and the main menu's Sculpt / Mask / Face Sets.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "image_read.h"
#include "app_sculpt.h"
#include "sculpt_layers.h"
#include "icons.h"
#include "platform.h"
#include "ui.h"

// --- The tools ---

static const IconId BRUSH_ICONS[SB_COUNT] = {
    ICON_SC_DRAW,      ICON_SC_DRAW_SHARP, ICON_SC_CLAY,        ICON_SC_CLAY_STRIPS, ICON_SC_CLAY_THUMB, ICON_SC_LAYER,
    ICON_SC_INFLATE,   ICON_SC_BLOB,       ICON_SC_CREASE,      ICON_SC_SMOOTH,      ICON_SC_FLATTEN,    ICON_SC_FILL,
    ICON_SC_SCRAPE,    ICON_SC_MULTIPLANE, ICON_SC_PINCH,       ICON_HAND,           ICON_SC_ELASTIC,    ICON_SC_SNAKE_HOOK,
    ICON_SC_THUMB,     ICON_POSE,          ICON_SC_NUDGE,       ICON_TOOL_ROTATE,    ICON_SC_SLIDE_RELAX, ICON_SC_BOUNDARY,
    ICON_SC_CLOTH,     ICON_SC_SIMPLIFY,   ICON_SC_MASK,        ICON_SC_FACE_SETS,   ICON_SC_DISP_ERASER, ICON_SC_DISP_SMEAR,
    ICON_SC_TOPOLOGY,  ICON_TP_PAINT,
};

static const char* const BRUSH_TIPS[SB_COUNT] = {
    N_("Levanta a superfície (Ctrl afunda)"),
    N_("Desenha com borda nítida: dobras e cortes finos"),
    N_("Acrescenta argila em camadas planas"),
    N_("Tiras de argila quadradas: o pincel mais usado para dar volume"),
    N_("Argila amassada pelo dedo, que acumula na direção do traço"),
    N_("Uma camada de altura fixa (não passa da altura no mesmo traço)"),
    N_("Infla ao longo das normais (Ctrl desinfla)"),
    N_("Bolhas esféricas e arredondadas"),
    N_("Vinco: afunda e belisca ao mesmo tempo (dobras de pele e roupa)"),
    N_("Suaviza a superfície (Shift com qualquer pincel)"),
    N_("Achata até o plano médio"),
    N_("Preenche os vales até o plano"),
    N_("Raspa os picos até o plano"),
    N_("Raspa com dois planos em ângulo: arestas duras"),
    N_("Belisca: puxa os vértices para o centro (arestas vivas)"),
    N_("Agarra e arrasta uma região"),
    N_("Deformação elástica: arrasta preservando o volume"),
    N_("Puxa a superfície como um gancho (chifres, tentáculos)"),
    N_("Empurra a superfície na direção do traço, como um polegar"),
    N_("Posa a parte da malha a partir do ponto clicado, como um osso"),
    N_("Empurra a superfície ao longo dela mesma"),
    N_("Gira a região em torno do ponto clicado"),
    N_("Desliza os vértices na superfície ou relaxa a topologia"),
    N_("Deforma as bordas abertas da malha (dobra, expande, infla)"),
    N_("Simula tecido: dobras e arrastos"),
    N_("Simplifica a topologia dinâmica sob o pincel"),
    N_("Pinta a máscara (Ctrl apaga): o mascarado não é esculpido"),
    N_("Pinta um face set novo (Ctrl continua o de baixo)"),
    N_("Apaga o deslocamento dos níveis de multires"),
    N_("Espalha o deslocamento dos níveis de multires"),
    N_("Arrasta só a parte ligada sob o pincel (Move topológico)"),
    N_("Pinta a cor dos vértices sobre a escultura (Polypaint; Ctrl volta ao branco)"),
};

static const IconId GESTURE_ICONS[SGT_COUNT] = { ICON_SC_BOX,  ICON_SC_LASSO, ICON_SC_HIDE,  ICON_SC_HIDE, ICON_SC_FACE_SETS,
                                                 ICON_SC_FACE_SETS, ICON_SC_TRIM, ICON_SC_TRIM, ICON_SC_LINE };
static const char* const GESTURE_NAMES[SGT_COUNT] = { N_("Máscara em caixa"),   N_("Máscara em laço"), N_("Ocultar em caixa"),
                                                      N_("Ocultar em laço"),    N_("Face set em caixa"), N_("Face set em laço"),
                                                      N_("Recorte em caixa"),   N_("Recorte em laço"), N_("Projeção em linha") };
static const char* const GESTURE_TIPS[SGT_COUNT] = {
    N_("Mascara o que fica dentro da caixa (Ctrl ao soltar: desmascara)"),
    N_("Mascara o que fica dentro do laço (Ctrl ao soltar: desmascara)"),
    N_("Oculta as faces dentro da caixa (Ctrl ao soltar: mostra)"),
    N_("Oculta as faces dentro do laço (Ctrl ao soltar: mostra)"),
    N_("Um face set novo com as faces dentro da caixa"),
    N_("Um face set novo com as faces dentro do laço"),
    N_("Recorta (ou soma) um prisma da caixa: booleano exato"),
    N_("Recorta (ou soma) um prisma do laço: booleano exato"),
    N_("Achata o lado da linha até ela (cortes retos)"),
};

// The toolbar's groups (Blender 5.x's essentials order)
static const int TOOL_ORDER[] = {
    SB_DRAW, SB_DRAW_SHARP, SB_CLAY, SB_CLAY_STRIPS, SB_CLAY_THUMB, SB_LAYER, SB_INFLATE, SB_BLOB, SB_CREASE, -1,
    SB_SMOOTH, SB_FLATTEN, SB_FILL, SB_SCRAPE, SB_MULTIPLANE_SCRAPE, SB_PINCH, -1,
    SB_GRAB, SB_ELASTIC_DEFORM, SB_SNAKE_HOOK, SB_THUMB, SB_POSE, SB_NUDGE, SB_ROTATE, SB_SLIDE_RELAX, SB_BOUNDARY, SB_TOPOLOGY, -1,
    SB_CLOTH, SB_SIMPLIFY, SB_MASK, SB_DRAW_FACE_SETS, SB_DISPLACEMENT_ERASER, SB_DISPLACEMENT_SMEAR, -1,
};

static int brush_action(int type) {
    switch (type) {
    case SB_DRAW: return KM_SCULPT_DRAW;
    case SB_CLAY_STRIPS: return KM_SCULPT_CLAY_STRIPS;
    case SB_CREASE: return KM_SCULPT_CREASE;
    case SB_LAYER: return KM_SCULPT_LAYER;
    case SB_INFLATE: return KM_SCULPT_INFLATE;
    case SB_PINCH: return KM_SCULPT_PINCH;
    case SB_GRAB: return KM_SCULPT_GRAB;
    case SB_SNAKE_HOOK: return KM_SCULPT_SNAKE_HOOK;
    case SB_SMOOTH: return KM_SCULPT_SMOOTH;
    case SB_MASK: return KM_SCULPT_MASK;
    case SB_FLATTEN: return KM_SCULPT_FLATTEN;
    case SB_DRAW_FACE_SETS: return KM_SCULPT_FACE_SETS;
    default: return -1;
    }
}

// Two columns of icons, the groups separated (Blender's toolbar when it is wide)
void ui_sculpt_toolbar(App* app) {
    SculptApp* sa = app_sculpt(app);
    SculptSettings* set = app_sculpt_settings(app);
    if (!sa || !set) return;
    if (ui_toolbar_begin("sculpt_toolbar", 2)) {
        for (size_t i = 0; i < sizeof TOOL_ORDER / sizeof TOOL_ORDER[0]; i++) {
            int t = TOOL_ORDER[i];
            if (t < 0) {
                ui_toolbar_group();
                continue;
            }
            igPushID_Int(t);
            bool on = sa->tool_kind == STK_BRUSH && set->tool == t;
            if (ui_toolbar_button("##brush", BRUSH_ICONS[t], on, TR(sculpt_brush_name(t)), TR(BRUSH_TIPS[t]), brush_action(t), false))
                app_sculpt_set_tool(app, t);
            igPopID();
        }
        for (int g = 0; g < SGT_COUNT; g++) {
            igPushID_Int(100 + g);
            bool on = sa->tool_kind == STK_GESTURE && sa->gesture == g;
            if (ui_toolbar_button("##gest", GESTURE_ICONS[g], on, TR(GESTURE_NAMES[g]), TR(GESTURE_TIPS[g]),
                                  g == SGT_BOX_MASK ? KM_SCULPT_BOX_MASK : -1, false))
                app_sculpt_set_gesture(app, g);
            igPopID();
        }
        bool on = sa->tool_kind == STK_FILTER;
        char label[160];
        snprintf(label, sizeof label, "%s (%s)", TR("Filtro de malha"), TR(sculpt_filter_name(sa->filter)));
        if (ui_toolbar_button("##filter", ICON_SC_FILTER, on, label,
                              TR("Arraste para a direita ou esquerda: o filtro na malha inteira (a máscara protege)"),
                              KM_SCULPT_FILTER_MENU, false))
            app_sculpt_set_filter_tool(app, sa->filter);
    }
    ui_toolbar_end();
}

// --- Header ---

static bool brush_has_direction(int t) {
    return t == SB_DRAW || t == SB_DRAW_SHARP || t == SB_CLAY || t == SB_CLAY_STRIPS || t == SB_CLAY_THUMB || t == SB_LAYER ||
           t == SB_INFLATE || t == SB_BLOB || t == SB_CREASE || t == SB_FLATTEN || t == SB_FILL || t == SB_SCRAPE ||
           t == SB_MULTIPLANE_SCRAPE || t == SB_PINCH || t == SB_MASK || t == SB_SMOOTH;
}

void ui_sculpt_header(App* app) {
    SculptApp* sa = app_sculpt(app);
    SculptSettings* set = app_sculpt_settings(app);
    SculptSession* ss = app_sculpt_session(app);
    if (!sa || !set) return;
    float sc = app->ui_scale;
    SculptBrush* b = &set->brush[set->tool];
    igSameLine(0.0f, 10.0f * sc);
    ui_icon(sa->tool_kind == STK_BRUSH ? BRUSH_ICONS[set->tool] : sa->tool_kind == STK_GESTURE ? GESTURE_ICONS[sa->gesture] : ICON_SC_FILTER,
            g_theme.icon);
    igSameLine(0.0f, 4.0f * sc);
    igTextUnformatted(TR(app_sculpt_tool_label(app)), NULL);
    if (sa->tool_kind == STK_BRUSH) {
        igSameLine(0.0f, 8.0f * sc);
        igSetNextItemWidth(96.0f * sc);
        if (b->size_scene) igDragFloat("##sradius", &b->unprojected, 0.002f, 0.0001f, 100.0f, TR("Raio %.3f m"), ImGuiSliderFlags_AlwaysClamp);
        else igDragFloat("##sradius", &b->radius, 0.5f, 1.0f, 2000.0f, TR("Raio %.0f px"), ImGuiSliderFlags_AlwaysClamp);
        ui_tooltip(TR("Raio do pincel (F)"), KM_SCULPT_RADIUS);
        igSameLine(0.0f, 2.0f * sc);
        if (ui_icon_button("##spress", ICON_BRUSH, b->pressure_size, NULL)) b->pressure_size = !b->pressure_size;
        ui_tooltip(TR("O raio segue a pressão da caneta"), -1);
        igSameLine(0.0f, 6.0f * sc);
        igSetNextItemWidth(96.0f * sc);
        ui_slider_float("##sstrength", &b->strength, 0.0f, set->tool == SB_DRAW_FACE_SETS ? 1.0f : 1.0f, TR("Força %.3f"));
        ui_tooltip(TR("Força do pincel (Shift+F)"), KM_SCULPT_STRENGTH);
        igSameLine(0.0f, 2.0f * sc);
        if (ui_icon_button("##spress2", ICON_BRUSH, b->pressure_strength, NULL)) b->pressure_strength = !b->pressure_strength;
        ui_tooltip(TR("A força segue a pressão da caneta"), -1);
        if (brush_has_direction(set->tool)) {
            igSameLine(0.0f, 6.0f * sc);
            static const char* dirs[2] = { "+", "-" };
            for (int i = 0; i < 2; i++) {
                if (i) igSameLine(0.0f, 0.0f);
                igPushID_Int(i);
                ui_set_next_corners(i == 0 ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersRight);
                bool on = b->invert == (i == 1);
                if (on) igPushStyleColor_U32(ImGuiCol_Button, g_theme.sel);
                if (igButton(dirs[i], V2(igGetFrameHeight(), 0))) b->invert = i == 1;
                if (on) igPopStyleColor(1);
                ui_tooltip(i == 0 ? TR("Somar (levanta, infla, mascara)") : TR("Subtrair (afunda; Ctrl inverte durante o traço)"), -1);
                igPopID();
            }
        }
    }
    // Symmetry X Y Z
    igSameLine(0.0f, 10.0f * sc);
    ui_icon(ICON_MIRROR_X, g_theme.icon);
    static const char* axes[3] = { "X", "Y", "Z" };
    for (int a = 0; a < 3; a++) {
        igSameLine(0.0f, a == 0 ? 3.0f * sc : 0.0f);
        igPushID_Int(200 + a);
        ui_set_next_corners(a == 0 ? ImDrawFlags_RoundCornersLeft : (a == 2 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone));
        bool on = (set->symmetry >> a) & 1;
        if (on) igPushStyleColor_U32(ImGuiCol_Button, g_theme.sel);
        if (igButton(axes[a], V2(igGetFrameHeight(), 0))) app_sculpt_symmetrize_toggle(app, a);
        if (on) igPopStyleColor(1);
        ui_tooltip(TR("Simetria do pincel neste eixo (espelho do objeto)"), -1);
        igPopID();
    }
    // Dyntopo and Remesh
    igSameLine(0.0f, 10.0f * sc);
    bool dyn = ss && ss->dyntopo;
    if (ui_icon_button("##dyntopo", ICON_SC_DYNTOPO, dyn, NULL)) app_sculpt_dyntopo_toggle(app);
    ui_tooltip(TR("Topologia dinâmica: o pincel cria e junta triângulos para manter o detalhe (Ctrl+D)"), KM_SCULPT_DYNTOPO);
    if (dyn) {
        igSameLine(0.0f, 2.0f * sc);
        igSetNextItemWidth(88.0f * sc);
        if (set->detail_type == SDET_RELATIVE) igDragFloat("##sdetail", &set->detail_px, 0.1f, 0.5f, 40.0f, TR("%.1f px"), ImGuiSliderFlags_AlwaysClamp);
        else if (set->detail_type == SDET_BRUSH) igDragFloat("##sdetail", &set->detail_percent, 0.5f, 0.5f, 100.0f, TR("%.1f %%"), ImGuiSliderFlags_AlwaysClamp);
        else igDragFloat("##sdetail", &set->detail_resolution, 0.1f, 0.01f, 10000.0f, TR("%.2f /m"), ImGuiSliderFlags_AlwaysClamp);
        ui_tooltip(TR("Tamanho do detalhe (Shift+R)"), KM_SCULPT_DETAIL_SIZE);
    }
    igSameLine(0.0f, 6.0f * sc);
    Object* o = app_mode_object(app);
    Mesh* m = o && o->mesh >= 0 ? &app->scene.meshes[o->mesh] : NULL;
    if (m && m->sd) {
        igSetNextItemWidth(88.0f * sc);
        igDragFloat("##svoxel", &m->sd->voxel_size, 0.0005f, 0.0001f, 100.0f, TR("Voxel %.4f"), ImGuiSliderFlags_AlwaysClamp);
        ui_tooltip(TR("Tamanho do voxel do remesh (R ajusta com o mouse)"), KM_SCULPT_VOXEL_SIZE);
        igSameLine(0.0f, 2.0f * sc);
    }
    if (ui_button(TR("Remesh"), ICON_SC_REMESH, 0)) app_sculpt_remesh(app);
    ui_tooltip(TR("Remesh por voxels: refaz a malha com quads uniformes, como o DynaMesh do ZBrush (Ctrl+R)"), KM_SCULPT_REMESH);
}

// --- The brush panel (N) ---

static void curve_editor(App* app, SculptBrush* b) {
    float sc = app->ui_scale, w = igGetContentRegionAvail().x, h = 70.0f * sc;
    ImVec2_c p = igGetCursorScreenPos();
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), COL32(30, 30, 30, 255), 3.0f * sc, 0);
    ImDrawList_AddLine(dl, V2(p.x, p.y + h * 0.5f), V2(p.x + w, p.y + h * 0.5f), COL32(60, 60, 60, 255), 1.0f);
    ImVec2_c prev = V2(0, 0);
    for (int i = 0; i <= 48; i++) {
        float x = (float)i / 48.0f;
        float y = sculpt_curve_strength(b, x, 1.0f);
        ImVec2_c q = V2(p.x + x * w, p.y + h - fminf(fmaxf(y, 0.0f), 1.0f) * (h - 4 * sc) - 2 * sc);
        if (i) ImDrawList_AddLine(dl, prev, q, COL32(230, 230, 230, 255), 1.5f * sc);
        prev = q;
    }
    igInvisibleButton("##curve", V2(w, h), 0);
    if (b->curve == SCURVE_CUSTOM) { // the points: drag them
        static int drag = -1;
        ImGuiIO* io = igGetIO_Nil();
        for (int i = 0; i < b->curve_n; i++) {
            ImVec2_c q = V2(p.x + b->curve_pts[i][0] * w, p.y + h - b->curve_pts[i][1] * (h - 4 * sc) - 2 * sc);
            ImDrawList_AddCircleFilled(dl, q, 3.5f * sc, drag == i ? g_theme.sel : COL32(255, 255, 255, 255), 12);
            if (igIsItemActivated() && fabsf(io->MousePos.x - q.x) < 7 * sc && fabsf(io->MousePos.y - q.y) < 7 * sc) drag = i;
        }
        if (drag >= 0 && igIsItemActive()) {
            float x = fminf(fmaxf((io->MousePos.x - p.x) / w, 0.0f), 1.0f);
            float y = fminf(fmaxf((p.y + h - 2 * sc - io->MousePos.y) / (h - 4 * sc), 0.0f), 1.0f);
            if (drag > 0) x = fmaxf(x, b->curve_pts[drag - 1][0]);
            if (drag + 1 < b->curve_n) x = fminf(x, b->curve_pts[drag + 1][0]);
            if (drag == 0) x = 0.0f;
            if (drag == b->curve_n - 1) x = 1.0f;
            b->curve_pts[drag][0] = x;
            b->curve_pts[drag][1] = y;
        } else if (!igIsItemActive()) {
            drag = -1;
        }
    }
}

static void texture_panel(App* app, SculptBrush* b) {
    static const char* procs[4] = { N_("Nenhuma / imagem"), N_("Ruído"), N_("Anéis"), N_("Pontos") };
    const char* items[4];
    for (int i = 0; i < 4; i++) items[i] = TR(procs[i]);
    ui_prop_combo(TR("Textura"), &b->tex_proc, items, 4);
    if (b->tex_proc == 0) {
        ui_prop_label(TR("Imagem"));
        const char* name = strrchr(b->tex_path, '\\');
        if (!name) name = strrchr(b->tex_path, '/');
        name = name ? name + 1 : b->tex_path;
        if (ui_button(b->tex_path[0] ? name : TR("Abrir..."), ICON_FILE_OPEN, -1)) {
            char path[1024];
            if (platform_file_dialog_ext(app->window, false, TR("Imagens"), image_extensions_filter(), path, sizeof path))
                snprintf(b->tex_path, sizeof b->tex_path, "%s", path);
        }
        if (b->tex_path[0]) {
            ui_prop_label("");
            if (ui_button(TR("Remover a imagem"), ICON_CLOSE, -1)) b->tex_path[0] = '\0';
        }
    }
    if (b->tex_proc > 0 || b->tex_path[0]) {
        static const char* maps[STEX_COUNT] = { N_("Plano da vista"), N_("Plano da área"), N_("Repetida"), N_("Aleatória") };
        const char* mi[STEX_COUNT];
        for (int i = 0; i < STEX_COUNT; i++) mi[i] = TR(maps[i]);
        int map = b->tex_map;
        if (ui_prop_combo(TR("Mapeamento"), &map, mi, STEX_COUNT)) b->tex_map = (uint8_t)map;
        ui_prop_float(TR("Escala"), &b->tex_scale, 0.01f, 0.01f, 100.0f, "%.2f");
        ui_prop_float(TR("Ângulo"), &b->tex_angle, 0.5f, -360.0f, 360.0f, "%.1f°");
    }
}

static void enum_combo(const char* label, uint8_t* v, const char* const* names, int n) {
    const char* items[16];
    for (int i = 0; i < n && i < 16; i++) items[i] = TR(names[i]);
    int x = *v;
    if (ui_prop_combo(label, &x, items, n)) *v = (uint8_t)x;
}

static void brush_specific(SculptBrush* b, int t) {
    switch (t) {
    case SB_PAINT: break; // I31: the color is the settings' (ui_sculpt_sidebar_body)
    case SB_CLAY_STRIPS:
        ui_prop_slider_float(TR("Arredondamento da ponta"), &b->tip_roundness, 0.0f, 1.0f, "%.3f");
        ui_prop_slider_float(TR("Largura da ponta"), &b->tip_scale_x, 0.0f, 1.0f, "%.3f");
        break;
    case SB_CREASE: ui_prop_slider_float(TR("Beliscar"), &b->crease_pinch, 0.0f, 1.0f, "%.3f"); break;
    case SB_MULTIPLANE_SCRAPE: ui_prop_float(TR("Ângulo dos planos"), &b->multiplane_angle, 0.5f, 0.0f, 160.0f, "%.1f°"); break;
    case SB_POSE: {
        static const char* d[3] = { N_("Girar / torcer"), N_("Escalar / transladar"), N_("Esmagar / esticar") };
        enum_combo(TR("Deformação"), &b->pose_deform, d, 3);
        ui_prop_float(TR("Deslocamento da origem"), &b->pose_offset, 0.01f, 0.0f, 2.0f, "%.2f");
        ui_prop_int(TR("Suavizar pesos"), &b->pose_smooth, 0.1f, 0, 10, "%d");
        ui_prop_int(TR("Segmentos de IK"), &b->pose_segments, 0.1f, 1, 20, "%d");
        break;
    }
    case SB_ELASTIC_DEFORM: {
        static const char* d[5] = { N_("Agarrar"), N_("Escala bi"), N_("Escala tri"), N_("Escalar"), N_("Torcer") };
        enum_combo(TR("Deformação"), &b->elastic_deform, d, 5);
        ui_prop_slider_float(TR("Preservar volume"), &b->elastic_volume, 0.0f, 0.9f, "%.3f");
        break;
    }
    case SB_SNAKE_HOOK: ui_prop_slider_float(TR("Rake"), &b->snake_rake, 0.0f, 10.0f, "%.2f"); break;
    case SB_BOUNDARY: {
        static const char* d[6] = { N_("Dobrar"), N_("Expandir"), N_("Inflar"), N_("Agarrar"), N_("Torcer"), N_("Suavizar") };
        enum_combo(TR("Deformação"), &b->boundary_deform, d, 6);
        ui_prop_slider_float(TR("Deslocamento da queda"), &b->boundary_offset, 0.0f, 1.0f, "%.3f");
        break;
    }
    case SB_CLOTH: {
        static const char* d[8] = { N_("Arrastar"), N_("Empurrar"), N_("Beliscar no ponto"), N_("Beliscar perpendicular"),
                                    N_("Inflar"), N_("Agarrar"), N_("Expandir"), N_("Gancho de cobra") };
        enum_combo(TR("Deformação"), &b->cloth_deform, d, 8);
        ui_prop_float(TR("Massa"), &b->cloth_mass, 0.01f, 0.01f, 10.0f, "%.2f");
        ui_prop_slider_float(TR("Amortecimento"), &b->cloth_damping, 0.0f, 1.0f, "%.3f");
        ui_prop_float(TR("Gravidade"), &b->cloth_gravity, 0.01f, -10.0f, 10.0f, "%.2f");
        ui_prop_float(TR("Área simulada"), &b->cloth_sim_limit, 0.01f, 1.0f, 10.0f, "%.2f");
        break;
    }
    case SB_SLIDE_RELAX: {
        static const char* d[3] = { N_("Arrastar"), N_("Beliscar"), N_("Expandir") };
        enum_combo(TR("Deformação"), &b->slide_deform, d, 3);
        break;
    }
    case SB_DISPLACEMENT_SMEAR: {
        static const char* d[3] = { N_("Arrastar"), N_("Beliscar"), N_("Expandir") };
        const char* items[3] = { TR(d[0]), TR(d[1]), TR(d[2]) };
        ui_prop_combo(TR("Modo"), &b->smear_mode, items, 3);
        break;
    }
    case SB_MASK: {
        const char* items[2] = { TR("Desenhar"), TR("Suavizar") };
        ui_prop_combo(TR("Ferramenta"), &b->mask_tool, items, 2);
        break;
    }
    default: break;
    }
}

static void automask_toggles(uint32_t* bits) {
    static const struct { uint32_t bit; const char* name; } list[] = {
        { SAM_TOPOLOGY, N_("Topologia (só a parte ligada)") }, { SAM_FACE_SETS, N_("Face set do início") },
        { SAM_BOUNDARY, N_("Bordas da malha") },              { SAM_FSET_BOUNDARY, N_("Bordas dos face sets") },
        { SAM_CAVITY, N_("Cavidade") },                       { SAM_CAVITY_INVERT, N_("Cavidade invertida") },
        { SAM_VIEW_NORMAL, N_("Normal da vista") },           { SAM_AREA_NORMAL, N_("Normal da área") },
    };
    for (size_t i = 0; i < sizeof list / sizeof list[0]; i++) {
        bool on = (*bits & list[i].bit) != 0;
        if (ui_prop_check(TR(list[i].name), &on)) *bits = on ? *bits | list[i].bit : *bits & ~list[i].bit;
    }
}

static void multires_panel(App* app, Mesh* m) {
    int levels = multires_levels(m), level = multires_level(m);
    if (levels > 0) igText(TR("Nível %d de %d (%u faces)"), level, levels - 1, m->face_count);
    else igTextDisabled(TR("Sem níveis (subdivida para começar)"));
    if (ui_button(TR("Subdividir"), ICON_HS_SUBDIV, 0)) app_sculpt_multires(app, 0);
    ui_tooltip(TR("Um nível Catmull-Clark acima do mais alto: o detalhe de cada nível fica guardado"), -1);
    igSameLine(0.0f, 4.0f * app->ui_scale);
    if (ui_button(TR("Simples"), ICON_NONE, 0)) app_sculpt_multires(app, 1);
    igSameLine(0.0f, 4.0f * app->ui_scale);
    if (ui_button(TR("Linear"), ICON_NONE, 0)) app_sculpt_multires(app, 2);
    if (levels > 0) {
        if (ui_button(TR("Nível abaixo"), ICON_TRIA_DOWN, 0)) app_sculpt_multires(app, 4);
        ui_tooltip(TR("Vai ao nível de baixo (o detalhe acima fica guardado)"), KM_SCULPT_MULTIRES_DOWN);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR("Nível acima"), ICON_TRIA_UP, 0)) app_sculpt_multires(app, 3);
        ui_tooltip(TR("Vai ao nível de cima com o detalhe guardado"), KM_SCULPT_MULTIRES_UP);
        if (ui_button(TR("Aplicar à base"), ICON_NONE, 0)) app_sculpt_multires(app, 6);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR("Apagar acima"), ICON_TRASH, 0)) app_sculpt_multires(app, 7);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR("Apagar abaixo"), ICON_TRASH, 0)) app_sculpt_multires(app, 8);
        if (ui_button(TR("Aplicar o nível atual"), ICON_CHECK, 0)) app_sculpt_multires(app, 9);
    } else {
        if (ui_button(TR("Reconstruir subdivisões"), ICON_NONE, 0)) app_sculpt_multires(app, 5);
        ui_tooltip(TR("Acha os níveis de baixo de uma malha que já foi subdividida (ZBrush: Reconstruct Subdiv)"), -1);
    }
}

// I31: the Selection Sets (the visible faces kept by name: show them again, or mask the rest)
static void selsets_panel(App* app, Mesh* m) {
    static char name[48] = "Conjunto";
    igSetNextItemWidth(-1);
    igInputText("##selsetname", name, sizeof name, 0, NULL, NULL);
    if (ui_button(TR("Guardar os visíveis"), ICON_ADD, 0)) app_sculpt_selset_op(app, 0, name);
    ui_tooltip(TR("Guarda as faces visíveis (oculte o resto antes) com este nome"), -1);
    char names[32][64];
    int n = sculpt_selset_list(m, names, 32);
    if (!n) igTextDisabled("%s", TR("Nenhum conjunto guardado"));
    for (int i = 0; i < n; i++) {
        igPushID_Int(i);
        igTextUnformatted(names[i], NULL);
        igSameLine(0.0f, 8.0f * app->ui_scale);
        if (igSmallButton(TR("Mostrar"))) app_sculpt_selset_op(app, 1, names[i]);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (igSmallButton(TR("Mascarar o resto"))) app_sculpt_selset_op(app, 2, names[i]);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (igSmallButton("x")) app_sculpt_selset_op(app, 3, names[i]);
        igPopID();
    }
}

// I30: the sculpt layers (ZBrush's 3D Layers): a row per layer (on/off, record, name, weight), add, remove, bake
static void layers_panel(App* app, Mesh* m) {
    const SculptLayers* l = sculpt_layers_get(m);
    if (!l || !l->count) igTextDisabled("%s", TR("Sem camadas: o pincel esculpe a malha"));
    for (int i = 0; l && i < l->count; i++) {
        const SculptLayer* it = &l->items[i];
        igPushID_Int(i);
        bool on = it->enabled;
        if (igCheckbox("##on", &on)) app_sculpt_layer_op(app, SLOP_ENABLE, i, on ? 1.0f : 0.0f, true);
        ui_tooltip(TR("Ligar ou desligar a camada (desligada, a forma volta a ser a de antes dela)"), -1);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        bool rec = l->active == i && l->recording;
        if (rec) igPushStyleColor_U32(ImGuiCol_Button, igGetColorU32_Col(ImGuiCol_ButtonActive, 1.0f));
        if (igButton("REC", V2(0, 0))) app_sculpt_layer_op(app, SLOP_ACTIVE, rec ? -1 : i, rec ? 0.0f : 1.0f, true);
        if (rec) igPopStyleColor(1);
        ui_tooltip(TR("Gravar: os traços vão para esta camada"), -1);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        float w = it->weight;
        igSetNextItemWidth(-1);
        char label[96];
        snprintf(label, sizeof label, "%s %%.2f", it->name);
        if (igSliderFloat("##w", &w, 0.0f, 1.0f, label, 0)) app_sculpt_layer_op(app, SLOP_WEIGHT, i, w, false);
        if (igIsItemDeactivatedAfterEdit()) app_sculpt_layer_op(app, SLOP_WEIGHT, i, w, true);
        igPopID();
        l = sculpt_layers_get(m); // an operation may have copied them
    }
    if (ui_button(TR("Nova camada"), ICON_ADD, 0)) app_sculpt_layer_op(app, SLOP_ADD, -1, 0.0f, true);
    int act = l ? l->active : -1;
    if (act >= 0) {
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR("Juntar à malha"), ICON_CHECK, 0)) app_sculpt_layer_op(app, SLOP_BAKE, act, 0.0f, true);
        ui_tooltip(TR("A forma da camada fica na malha e a camada sai da lista"), -1);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR("Apagar"), ICON_TRASH, 0)) app_sculpt_layer_op(app, SLOP_REMOVE, act, 0.0f, true);
        ui_tooltip(TR("A camada e a forma dela saem da malha"), -1);
    }
}

// The Sculpt tab of the 3D view's side panel (N): the brush, falloff, stroke, texture... (ui_sidebar.c draws the panel)
void ui_sculpt_sidebar_body(App* app) {
    SculptApp* sa = app_sculpt(app);
    SculptSettings* set = app_sculpt_settings(app);
    SculptSession* ss = app_sculpt_session(app);
    if (!sa || !set) return;
    {
        SculptBrush* b = &set->brush[set->tool];
        if (sa->tool_kind == STK_BRUSH) {
            if (ui_panel_begin("sc_brush", TR(sculpt_brush_name(set->tool)), true, NULL)) {
                bool scene = b->size_scene;
                if (ui_prop_check(TR("Raio na cena"), &scene)) {
                    if (scene && sa->hover_hit) b->unprojected = sa->hover_radius; // the size it has now
                    b->size_scene = scene;
                }
                if (b->size_scene) ui_prop_float(TR("Raio"), &b->unprojected, 0.002f, 0.0001f, 100.0f, "%.4f m");
                else ui_prop_float(TR("Raio"), &b->radius, 0.5f, 1.0f, 2000.0f, "%.0f px");
                ui_next_hard_range(0, 10); // Blender: the slider to 1, typed to 10
                ui_prop_slider_float(TR("Força"), &b->strength, 0.0f, 1.0f, "%.3f");
                ui_prop_check(TR("Pressão no raio"), &b->pressure_size);
                ui_prop_check(TR("Pressão na força"), &b->pressure_strength);
                if (brush_has_direction(set->tool)) {
                    const char* d[2] = { TR("Somar"), TR("Subtrair") };
                    int inv = b->invert;
                    if (ui_prop_combo(TR("Direção"), &inv, d, 2)) b->invert = inv != 0;
                }
                if (set->tool == SB_PAINT) { // I31 Polypaint
                    ui_prop_label(TR("Cor"));
                    igSetNextItemWidth(-1);
                    igColorEdit3("##ppcolor", set->paint_color, ImGuiColorEditFlags_Float);
                }
                ui_prop_slider_float(TR("Dureza"), &b->hardness, 0.0f, 1.0f, "%.3f");
                ui_prop_slider_float(TR("Suavização automática"), &b->autosmooth, 0.0f, 1.0f, "%.3f");
                if (set->tool == SB_CLAY || set->tool == SB_CLAY_STRIPS || set->tool == SB_FLATTEN || set->tool == SB_FILL ||
                    set->tool == SB_SCRAPE || set->tool == SB_MULTIPLANE_SCRAPE || set->tool == SB_CLAY_THUMB) {
                    ui_prop_slider_float(TR("Deslocamento do plano"), &b->plane_offset, -2.0f, 2.0f, "%.3f");
                    ui_prop_check(TR("Cortar no plano"), &b->plane_trim_on);
                    if (b->plane_trim_on) ui_prop_slider_float(TR("Distância do corte"), &b->plane_trim, 0.0f, 1.0f, "%.3f");
                    ui_prop_check(TR("Plano original"), &b->original_plane);
                }
                ui_prop_slider_float(TR("Raio da normal"), &b->normal_radius, 0.0f, 2.0f, "%.3f");
                ui_prop_check(TR("Normal original"), &b->original_normal);
                brush_specific(b, set->tool);
            }
            ui_panel_end();
            if (ui_panel_begin("sc_falloff", TR("Queda"), false, NULL)) {
                static const char* curves[SCURVE_COUNT] = { N_("Suave"), N_("Mais suave"), N_("Esfera"), N_("Raiz"), N_("Aguda"),
                                                            N_("Linear"), N_("Mais aguda"), N_("Quadrado inverso"),
                                                            N_("Constante"), N_("Personalizada") };
                enum_combo(TR("Curva"), &b->curve, curves, SCURVE_COUNT);
                curve_editor(app, b);
                static const char* shapes[2] = { N_("Esfera"), N_("Projetada") };
                enum_combo(TR("Forma"), &b->falloff_shape, shapes, 2);
                ui_prop_check(TR("Só faces da frente"), &b->frontface);
            }
            ui_panel_end();
            if (ui_panel_begin("sc_stroke", TR("Traço"), false, NULL)) {
                static const char* strokes[SSTROKE_COUNT] = { N_("Espaçado"), N_("Pontos"), N_("Arrastar ponto"),
                                                              N_("Aerógrafo"), N_("Ancorado"), N_("Linha") };
                enum_combo(TR("Método"), &b->stroke, strokes, SSTROKE_COUNT);
                if (b->stroke == SSTROKE_SPACE || b->stroke == SSTROKE_LINE)
                    ui_prop_float(TR("Espaçamento"), &b->spacing, 0.2f, 1.0f, 500.0f, "%.0f %%");
                if (b->stroke == SSTROKE_AIRBRUSH) ui_prop_float(TR("Intervalo"), &b->rate, 0.001f, 0.0001f, 10.0f, "%.3f s");
                ui_prop_check(TR("Ajustar a força ao espaçamento"), &b->space_atten);
                ui_prop_check(TR("Estabilizar o traço"), &b->stabilize);
                if (b->stabilize) {
                    ui_prop_float(TR("Raio do estabilizador"), &b->stab_radius, 0.5f, 1.0f, 500.0f, "%.0f px");
                    ui_prop_slider_float(TR("Fator"), &b->stab_factor, 0.0f, 1.0f, "%.3f");
                }
            }
            ui_panel_end();
            if (ui_panel_begin("sc_texture", TR("Textura (alfa)"), false, NULL)) texture_panel(app, b);
            ui_panel_end();
            if (ui_panel_begin("sc_automask", TR("Máscara automática"), false, NULL)) {
                igTextDisabled(TR("Do pincel:"));
                automask_toggles(&b->automask);
                igTextDisabled(TR("De todos os pincéis:"));
                automask_toggles(&set->automask);
                ui_prop_slider_float(TR("Fator da cavidade"), &set->cavity_factor, 0.0f, 5.0f, "%.2f");
            }
            ui_panel_end();
        } else if (sa->tool_kind == STK_GESTURE) {
            if (ui_panel_begin("sc_gesture", TR(GESTURE_NAMES[sa->gesture]), true, NULL)) {
                igTextWrapped("%s", TR(GESTURE_TIPS[sa->gesture]));
                if (sa->gesture == SGT_BOX_TRIM || sa->gesture == SGT_LASSO_TRIM) {
                    const char* modes[3] = { TR("Diferença"), TR("União"), TR("Juntar à malha") };
                    ui_prop_combo(TR("Modo"), &set->trim_mode, modes, 3);
                    const char* orient[2] = { TR("Vista"), TR("Superfície") };
                    ui_prop_combo(TR("Orientação"), &set->trim_orient, orient, 2);
                    ui_prop_float(TR("Profundidade"), &set->trim_depth, 0.01f, 0.0f, 100.0f, "%.3f m");
                }
            }
            ui_panel_end();
        } else {
            if (ui_panel_begin("sc_filter", TR("Filtro de malha"), true, NULL)) {
                const char* names[SFILTER_COUNT];
                for (int i = 0; i < SFILTER_COUNT; i++) names[i] = TR(sculpt_filter_name(i));
                ui_prop_combo(TR("Filtro"), &sa->filter, names, SFILTER_COUNT);
                ui_prop_float(TR("Força"), &set->filter_strength, 0.01f, 0.0f, 10.0f, "%.2f");
                bool ax[3] = { (set->filter_axes & 1) != 0, (set->filter_axes & 2) != 0, (set->filter_axes & 4) != 0 };
                for (int a = 0; a < 3; a++) {
                    const char* l[3] = { TR("Eixo X"), TR("Eixo Y"), TR("Eixo Z") };
                    if (ui_prop_check(l[a], &ax[a])) set->filter_axes = (ax[0] ? 1 : 0) | (ax[1] ? 2 : 0) | (ax[2] ? 4 : 0);
                }
                const char* sp[3] = { TR("Local"), TR("Mundo"), TR("Vista") };
                ui_prop_combo(TR("Espaço"), &set->filter_space, sp, 3);
            }
            ui_panel_end();
        }
        if (ui_panel_begin("sc_symmetry", TR("Simetria"), false, NULL)) {
            const char* axes[3] = { TR("Espelho X"), TR("Espelho Y"), TR("Espelho Z") };
            for (int a = 0; a < 3; a++) {
                bool on = (set->symmetry >> a) & 1;
                if (ui_prop_check(axes[a], &on)) app_sculpt_symmetrize_toggle(app, a);
            }
            ui_prop_check(TR("Suavizar no plano"), &set->sym_feather);
            const char* rad[3] = { TR("Radial X"), TR("Radial Y"), TR("Radial Z") };
            for (int a = 0; a < 3; a++) {
                ui_next_limits(UI_HARD_RANGE); // the symmetry's arrays
                ui_prop_int(rad[a], &set->radial[a], 0.1f, 1, SCULPT_RADIAL_MAX, "%d");
            }
        }
        ui_panel_end();
        Object* o = app_mode_object(app);
        Mesh* m = o && o->mesh >= 0 ? &app->scene.meshes[o->mesh] : NULL;
        bool dyn = ss && ss->dyntopo;
        if (ui_panel_begin("sc_dyntopo", TR("Topologia dinâmica"), false, NULL)) {
            if (ui_prop_check(TR("Ligada"), &dyn)) app_sculpt_dyntopo_toggle(app);
            static const char* types[4] = { N_("Relativo (pixels)"), N_("Constante"), N_("Pelo pincel"), N_("Manual") };
            enum_combo(TR("Detalhe"), &set->detail_type, types, 4);
            if (set->detail_type == SDET_RELATIVE) ui_prop_float(TR("Tamanho"), &set->detail_px, 0.1f, 0.5f, 40.0f, "%.1f px");
            else if (set->detail_type == SDET_BRUSH) {
                ui_next_limits(UI_HARD_RANGE); // a percentage
                ui_prop_float(TR("Porcentagem"), &set->detail_percent, 0.5f, 0.5f, 100.0f, "%.1f %%");
            }
            else ui_prop_float(TR("Resolução"), &set->detail_resolution, 0.1f, 0.01f, 10000.0f, "%.2f");
            static const char* refine[3] = { N_("Subdividir"), N_("Colapsar"), N_("Subdividir e colapsar") };
            enum_combo(TR("Refinar"), &set->refine, refine, 3);
            if (ui_button(TR("Preencher detalhe"), ICON_SC_DYNTOPO, -1)) app_sculpt_detail_flood(app);
            ui_tooltip(TR("A malha inteira no detalhe constante"), -1);
        }
        ui_panel_end();
        if (m && m->sd && ui_panel_begin("sc_remesh", TR("Remesh"), false, NULL)) {
            MeshSculptData* sd = m->sd;
            ui_prop_float(TR("Tamanho do voxel"), &sd->voxel_size, 0.0005f, 0.0001f, 100.0f, "%.4f m");
            ui_prop_check(TR("Manter o volume"), &sd->remesh_preserve_volume);
            ui_prop_check(TR("Manter a máscara"), &sd->remesh_preserve_mask);
            ui_prop_check(TR("Manter os face sets"), &sd->remesh_preserve_fsets);
            double est = sculpt_voxel_estimate(m, sd->voxel_size);
            igTextDisabled(TR("~%.1f milhões de voxels na faixa"), est / 1e6);
            if (ui_button(TR("Remesh por voxels"), ICON_SC_REMESH, -1)) app_sculpt_remesh(app);
            ui_tooltip(TR("Refaz a malha (Ctrl+R)"), KM_SCULPT_REMESH);
        }
        if (m && m->sd) ui_panel_end();
        if (m && ui_panel_begin("sc_multires", TR("Multires"), false, NULL)) multires_panel(app, m);
        if (m) ui_panel_end();
        if (m && ui_panel_begin("sc_layers", TR("Camadas de escultura"), false, NULL)) layers_panel(app, m); // I30
        if (m) ui_panel_end();
        if (m && ui_panel_begin("sc_selsets", TR("Conjuntos de seleção"), false, NULL)) selsets_panel(app, m); // I31
        if (m) ui_panel_end();
        if (ui_panel_begin("sc_overlays", TR("Sobreposições"), false, NULL)) {
            ui_prop_check(TR("Mostrar a máscara"), &set->show_mask);
            ui_prop_slider_float(TR("Opacidade da máscara"), &set->mask_opacity, 0.0f, 1.0f, "%.2f");
            ui_prop_check(TR("Mostrar os face sets"), &set->show_fsets);
            ui_prop_slider_float(TR("Opacidade dos face sets"), &set->fset_opacity, 0.0f, 1.0f, "%.2f");
            ui_prop_check(TR("Mostrar a cor (Polypaint)"), &set->show_color); // I31
        }
        ui_panel_end();
        if (ss) {
            igSeparator();
            igTextDisabled(TR("%u triângulos, %d folhas, entrar %.0f ms"), sculpt_visible_tris(ss), ss->node_count, sa->enter_ms);
            if (sa->stroke_dabs) igTextDisabled(TR("Último traço: %d pinceladas, %.2f ms cada"), sa->stroke_dabs, sa->stroke_ms / sa->stroke_dabs);
        }
    }
}

// --- The viewport: cursor, gestures, modals ---

void ui_sculpt_viewport(App* app, ImDrawList* dl, bool active) {
    if (app->mode != MODE_SCULPT || !active) return;
    SculptApp* sa = app_sculpt(app);
    SculptSettings* set = app_sculpt_settings(app);
    View3D* v = &app->view;
    if (!sa || !set) return;
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale;
    ImU32 white = COL32(255, 255, 255, 220), faint = COL32(255, 255, 255, 90);
    Object* o = app_mode_object(app);
    // modals: the circle at its center
    if (sa->phase == SCP_RADIUS || sa->phase == SCP_STRENGTH) {
        SculptBrush* b = &set->brush[set->tool];
        ImVec2_c c = V2(sa->modal_cx, sa->modal_cy);
        float r = b->radius * sc;
        ImDrawList_AddCircle(dl, c, r, white, 96, 1.5f * sc);
        ImDrawList_AddCircleFilled(dl, c, r * fminf(b->strength, 1.0f), COL32(255, 255, 255, 40), 96);
        char t[64];
        snprintf(t, sizeof t, sa->phase == SCP_RADIUS ? TR("Raio %.0f px") : TR("Força %.3f"), sa->phase == SCP_RADIUS ? b->radius : b->strength);
        ImDrawList_AddText_Vec2(dl, V2(c.x - 30 * sc, c.y - 8 * sc), white, t, NULL);
        return;
    }
    if (sa->phase == SCP_VOXEL || sa->phase == SCP_DETAIL || sa->phase == SCP_FILTER || sa->phase == SCP_EXPAND) {
        char t[160];
        Mesh* m = o && o->mesh >= 0 ? &app->scene.meshes[o->mesh] : NULL;
        if (sa->phase == SCP_VOXEL) snprintf(t, sizeof t, TR("Tamanho do voxel: %.4f (clique confirma, botão direito cancela)"), m && m->sd ? m->sd->voxel_size : 0.0f);
        else if (sa->phase == SCP_DETAIL)
            snprintf(t, sizeof t, TR("Detalhe: %.2f (clique confirma, botão direito cancela)"),
                     set->detail_type == SDET_RELATIVE ? set->detail_px : set->detail_type == SDET_BRUSH ? set->detail_percent : set->detail_resolution);
        else if (sa->phase == SCP_FILTER) snprintf(t, sizeof t, TR("%s: %.3f (arraste; Esc cancela)"), TR(sculpt_filter_name(sa->filter)), sa->filter_strength);
        else snprintf(t, sizeof t, "%s", TR("Expandir: mova o mouse, F troca a queda, Ctrl inverte, clique confirma"));
        ImVec2_c ts = igCalcTextSize(t, NULL, false, -1.0f);
        float x = v->x + (v->w - ts.x) * 0.5f, y = v->y + 10 * sc;
        ImDrawList_AddRectFilled(dl, V2(x - 10 * sc, y - 5 * sc), V2(x + ts.x + 10 * sc, y + ts.y + 5 * sc), COL32(20, 20, 20, 210), 5.0f * sc, 0);
        ImDrawList_AddText_Vec2(dl, V2(x, y), white, t, NULL);
        // the voxel size as a grid at the cursor
        if (sa->phase == SCP_VOXEL && m && m->sd && sa->hover_hit && o) {
            mat4 om = object_matrix(o);
            vec3 n = v3_norm(sa->hover_nrm), t1 = v3_norm(v3_cross(n, fabsf(n.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0))), t2 = v3_cross(n, t1);
            float h = m->sd->voxel_size;
            for (int i = -6; i <= 6; i++) {
                vec3 a0 = v3_add(sa->hover_loc, v3_add(v3_scale(t1, h * i), v3_scale(t2, -6 * h)));
                vec3 a1 = v3_add(sa->hover_loc, v3_add(v3_scale(t1, h * i), v3_scale(t2, 6 * h)));
                vec3 b0 = v3_add(sa->hover_loc, v3_add(v3_scale(t2, h * i), v3_scale(t1, -6 * h)));
                vec3 b1 = v3_add(sa->hover_loc, v3_add(v3_scale(t2, h * i), v3_scale(t1, 6 * h)));
                float x0, y0, x1, y1;
                if (view3d_project(v, mat4_mul_point(om, a0), &x0, &y0) && view3d_project(v, mat4_mul_point(om, a1), &x1, &y1))
                    ImDrawList_AddLine(dl, V2(x0, y0), V2(x1, y1), faint, 1.0f);
                if (view3d_project(v, mat4_mul_point(om, b0), &x0, &y0) && view3d_project(v, mat4_mul_point(om, b1), &x1, &y1))
                    ImDrawList_AddLine(dl, V2(x0, y0), V2(x1, y1), faint, 1.0f);
            }
        }
        return;
    }
    // gestures
    if (sa->phase == SCP_GESTURE && sa->npts >= 2) {
        int g = sa->gesture;
        bool box = g == SGT_BOX_MASK || g == SGT_BOX_HIDE || g == SGT_BOX_FSET || g == SGT_BOX_TRIM;
        if (g == SGT_LINE_PROJECT) {
            ImVec2_c a = V2(sa->pts[0][0], sa->pts[0][1]), b = V2(sa->pts[1][0], sa->pts[1][1]);
            ImDrawList_AddLine(dl, a, b, white, 2.0f * sc);
            float dx = b.x - a.x, dy = b.y - a.y, l = sqrtf(dx * dx + dy * dy);
            if (l > 1.0f) { // the side that is flattened
                float nx = -dy / l * 14 * sc, ny = dx / l * 14 * sc;
                ImDrawList_AddLine(dl, V2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), V2((a.x + b.x) * 0.5f + nx, (a.y + b.y) * 0.5f + ny), faint, 2.0f * sc);
            }
        } else if (box) {
            ImVec2_c a = V2(fminf(sa->pts[0][0], sa->pts[1][0]), fminf(sa->pts[0][1], sa->pts[1][1]));
            ImVec2_c b = V2(fmaxf(sa->pts[0][0], sa->pts[1][0]), fmaxf(sa->pts[0][1], sa->pts[1][1]));
            ImDrawList_AddRectFilled(dl, a, b, COL32(255, 255, 255, 25), 0.0f, 0);
            ImDrawList_AddRect(dl, a, b, white, 0.0f, 1.0f, 0);
        } else {
            for (int i = 0; i + 1 < sa->npts; i++)
                ImDrawList_AddLine(dl, V2(sa->pts[i][0], sa->pts[i][1]), V2(sa->pts[i + 1][0], sa->pts[i + 1][1]), white, 1.5f * sc);
            ImDrawList_AddLine(dl, V2(sa->pts[sa->npts - 1][0], sa->pts[sa->npts - 1][1]), V2(sa->pts[0][0], sa->pts[0][1]), faint, 1.0f * sc);
        }
        return;
    }
    // the brush cursor: a circle on the surface (along its normal) or, off the mesh, on the screen
    float mx = io->MousePos.x, my = io->MousePos.y;
    if (!view3d_contains(v, mx, my) || (!app_view_mouse_free(app) && sa->phase == SCP_NONE)) return;
    if (sa->tool_kind != STK_BRUSH) return;
    SculptBrush* b = &set->brush[set->tool];
    ImU32 col = set->tool == SB_MASK ? COL32(255, 255, 255, 220) : (b->invert != io->KeyCtrl ? COL32(120, 180, 255, 230) : white);
    if (io->KeyShift) col = COL32(170, 255, 170, 230); // Shift smooths
    if (sa->hover_hit && o) {
        mat4 om = object_matrix(o);
        vec3 n = v3_norm(sa->hover_nrm), t1 = v3_norm(v3_cross(n, fabsf(n.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0))), t2 = v3_cross(n, t1);
        float r = sa->hover_radius;
        ImVec2_c pts[64];
        int k = 0;
        for (int i = 0; i < 64; i++) {
            float a = (float)i / 64.0f * 2.0f * TL_PI;
            vec3 p = v3_add(sa->hover_loc, v3_add(v3_scale(t1, cosf(a) * r), v3_scale(t2, sinf(a) * r)));
            float x, y;
            if (view3d_project(v, mat4_mul_point(om, p), &x, &y)) pts[k++] = V2(x, y);
        }
        if (k > 2) {
            ImDrawList_AddPolyline(dl, pts, k, col, 1.5f * sc, ImDrawFlags_Closed);
            // the strength as an inner ring, the normal as a short line
            ImVec2_c inner[64];
            for (int i = 0; i < k; i++) {
                float x, y;
                view3d_project(v, mat4_mul_point(om, sa->hover_loc), &x, &y);
                float s = fminf(b->strength, 1.0f);
                inner[i] = V2(x + (pts[i].x - x) * s, y + (pts[i].y - y) * s);
            }
            ImDrawList_AddPolyline(dl, inner, k, COL32(255, 255, 255, 60), 1.0f * sc, ImDrawFlags_Closed);
            float cx, cy, nx, ny;
            if (view3d_project(v, mat4_mul_point(om, sa->hover_loc), &cx, &cy) &&
                view3d_project(v, mat4_mul_point(om, v3_add(sa->hover_loc, v3_scale(n, r * 0.4f))), &nx, &ny))
                ImDrawList_AddLine(dl, V2(cx, cy), V2(nx, ny), faint, 1.0f * sc);
        }
    } else {
        ImDrawList_AddCircle(dl, V2(mx, my), b->radius * sc, faint, 64, 1.0f * sc);
    }
    // symmetry: the mirrored cursors
    if (sa->hover_hit && o && set->symmetry) {
        mat4 om = object_matrix(o);
        for (int f = 1; f < 8; f++) {
            if ((f & set->symmetry) != f) continue;
            vec3 p = sa->hover_loc;
            if (f & 1) p.x = -p.x;
            if (f & 2) p.y = -p.y;
            if (f & 4) p.z = -p.z;
            float x, y;
            if (view3d_project(v, mat4_mul_point(om, p), &x, &y)) ImDrawList_AddCircle(dl, V2(x, y), 3.0f * sc, faint, 12, 1.0f * sc);
        }
    }
}

// --- Menus ---

static void mask_items(App* app) {
    if (ui_menu_item(ICON_SC_MASK, TR("Inverter máscara"), KM_SCULPT_MASK_INVERT, false, true)) app_sculpt_mask_op(app, SMASK_INVERT);
    if (ui_menu_item(ICON_NONE, TR("Preencher máscara"), -1, false, true)) app_sculpt_mask_op(app, SMASK_FILL);
    if (ui_menu_item(ICON_CLOSE, TR("Limpar máscara"), KM_SCULPT_MASK_CLEAR, false, true)) app_sculpt_mask_op(app, SMASK_CLEAR);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Suavizar máscara"), -1, false, true)) app_sculpt_mask_op(app, SMASK_SMOOTH);
    if (ui_menu_item(ICON_NONE, TR("Aguçar máscara"), -1, false, true)) app_sculpt_mask_op(app, SMASK_SHARPEN);
    if (ui_menu_item(ICON_NONE, TR("Expandir a máscara"), -1, false, true)) app_sculpt_mask_op(app, SMASK_GROW);
    if (ui_menu_item(ICON_NONE, TR("Contrair a máscara"), -1, false, true)) app_sculpt_mask_op(app, SMASK_SHRINK);
    if (ui_menu_item(ICON_NONE, TR("Aumentar o contraste"), -1, false, true)) app_sculpt_mask_op(app, SMASK_CONTRAST_UP);
    if (ui_menu_item(ICON_NONE, TR("Diminuir o contraste"), -1, false, true)) app_sculpt_mask_op(app, SMASK_CONTRAST_DOWN);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Máscara pela cavidade"), -1, false, true)) app_sculpt_mask_op(app, SMASK_FROM_CAVITY);
    if (ui_menu_item(ICON_SC_FACE_SETS, TR("Máscara pelo face set sob o mouse"), -1, false, true)) app_sculpt_mask_op(app, SMASK_FROM_FSET);
    if (ui_menu_item(ICON_NONE, TR("Máscara aleatória por face set"), -1, false, true)) app_sculpt_mask_op(app, SMASK_RANDOM_PER_FSET);
    igSeparator();
    ImGuiIO* io = igGetIO_Nil();
    if (ui_menu_item(ICON_NONE, TR("Expandir máscara (pela superfície)"), KM_SCULPT_MASK_EXPAND, false, true))
        app_sculpt_expand_begin(app, SEXPAND_MASK, io->MousePos.x, io->MousePos.y);
    if (ui_menu_item(ICON_SC_BOX, TR("Máscara em caixa"), KM_SCULPT_BOX_MASK, false, true)) app_sculpt_set_gesture(app, SGT_BOX_MASK);
    if (ui_menu_item(ICON_SC_LASSO, TR("Máscara em laço"), -1, false, true)) app_sculpt_set_gesture(app, SGT_LASSO_MASK);
    if (ui_menu_item(ICON_SC_HIDE, TR("Ocultar os mascarados"), -1, false, true)) app_sculpt_hide_op(app, SHIDE_MASKED, false);
}

static void fset_items(App* app) {
    if (ui_menu_item(ICON_SC_FACE_SETS, TR("Face set pela máscara"), KM_SCULPT_FSET_FROM_MASK, false, true)) app_sculpt_fset_create(app, SFSET_FROM_MASK);
    if (ui_menu_item(ICON_NONE, TR("Face set pelos visíveis"), -1, false, true)) app_sculpt_fset_create(app, SFSET_FROM_VISIBLE);
    if (ui_menu_item(ICON_NONE, TR("Face set pela seleção do Modo Edição"), -1, false, true)) app_sculpt_fset_create(app, SFSET_FROM_SELECTION);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Face sets por partes soltas"), -1, false, true)) app_sculpt_fset_create(app, SFSET_BY_LOOSE);
    if (ui_menu_item(ICON_NONE, TR("Face sets pelas normais"), -1, false, true)) app_sculpt_fset_create(app, SFSET_BY_NORMALS);
    if (ui_menu_item(ICON_MATERIAL, TR("Face sets pelos materiais"), -1, false, true)) app_sculpt_fset_create(app, SFSET_BY_MATERIAL);
    if (ui_menu_item(ICON_EDGE_SEL, TR("Face sets pelas seams"), -1, false, true)) app_sculpt_fset_create(app, SFSET_BY_UV_SEAMS);
    if (ui_menu_item(ICON_EDGE_SEL, TR("Face sets pelas arestas vivas"), -1, false, true)) app_sculpt_fset_create(app, SFSET_BY_SHARP);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Expandir o face set sob o mouse"), -1, false, true)) app_sculpt_fset_op(app, 2);
    if (ui_menu_item(ICON_NONE, TR("Contrair o face set sob o mouse"), -1, false, true)) app_sculpt_fset_op(app, 3);
    ImGuiIO* io = igGetIO_Nil();
    if (ui_menu_item(ICON_NONE, TR("Expandir face set (pela superfície)"), KM_SCULPT_FSET_EXPAND, false, true))
        app_sculpt_expand_begin(app, SEXPAND_FSET, io->MousePos.x, io->MousePos.y);
    if (ui_menu_item(ICON_PALETTE, TR("Cores aleatórias"), -1, false, true)) app_sculpt_fset_op(app, 1);
    if (ui_menu_item(ICON_NONE, TR("Reiniciar face sets"), -1, false, true)) app_sculpt_fset_op(app, 0);
    igSeparator();
    if (ui_menu_item(ICON_EYE_CLOSED, TR("Ocultar o face set sob o mouse"), KM_SCULPT_HIDE_FSET, false, true)) app_sculpt_hide_op(app, SHIDE_FSET, true);
    if (ui_menu_item(ICON_EYE_OPEN, TR("Isolar o face set sob o mouse"), KM_SCULPT_ISOLATE_FSET, false, true)) app_sculpt_hide_op(app, SHIDE_ISOLATE_FSET, true);
    if (ui_menu_item(ICON_EYE_OPEN, TR("Mostrar tudo"), KM_SCULPT_SHOW_ALL, false, true)) app_sculpt_hide_op(app, SHIDE_SHOW_ALL, false);
    if (ui_menu_item(ICON_NONE, TR("Inverter visibilidade"), -1, false, true)) app_sculpt_hide_op(app, SHIDE_INVERT, false);
}

static void filter_items(App* app) {
    ImGuiIO* io = igGetIO_Nil();
    for (int f = 0; f < SFILTER_COUNT; f++)
        if (ui_menu_item(ICON_SC_FILTER, TR(sculpt_filter_name(f)), -1, false, true)) {
            app_sculpt_set_filter_tool(app, f);
            app_sculpt_filter_begin(app, f, io->MousePos.x, io->MousePos.y);
        }
}

static void sculpt_items(App* app) {
    SculptSession* ss = app_sculpt_session(app);
    if (ui_menu_item(ICON_SC_REMESH, TR("Remesh por voxels"), KM_SCULPT_REMESH, false, true)) app_sculpt_remesh(app);
    if (ui_menu_item(ICON_SC_DYNTOPO, TR("Topologia dinâmica"), KM_SCULPT_DYNTOPO, ss && ss->dyntopo, ss != NULL)) app_sculpt_dyntopo_toggle(app);
    if (ui_menu_item(ICON_NONE, TR("Preencher detalhe"), -1, false, ss && ss->dyntopo)) app_sculpt_detail_flood(app);
    igSeparator();
    if (ui_menu_item(ICON_SC_MULTIRES, TR("Subdividir (multires)"), -1, false, true)) app_sculpt_multires(app, 0);
    if (ui_menu_item(ICON_TRIA_UP, TR("Subir de nível"), KM_SCULPT_MULTIRES_UP, false, true)) app_sculpt_multires(app, 3);
    if (ui_menu_item(ICON_TRIA_DOWN, TR("Descer de nível"), KM_SCULPT_MULTIRES_DOWN, false, true)) app_sculpt_multires(app, 4);
    if (ui_menu_item(ICON_NONE, TR("Reconstruir subdivisões"), -1, false, true)) app_sculpt_multires(app, 5);
    igSeparator();
    if (ui_begin_menu(ICON_SC_FILTER, TR("Filtro de malha"), true)) {
        filter_items(app);
        igEndMenu();
    }
    if (ui_menu_item(ICON_SC_LINE, TR("Projeção em linha"), -1, false, true)) app_sculpt_set_gesture(app, SGT_LINE_PROJECT);
    if (ui_menu_item(ICON_SC_TRIM, TR("Recorte em caixa"), -1, false, true)) app_sculpt_set_gesture(app, SGT_BOX_TRIM);
    if (ui_menu_item(ICON_SC_TRIM, TR("Recorte em laço"), -1, false, true)) app_sculpt_set_gesture(app, SGT_LASSO_TRIM);
    igSeparator();
    if (ui_menu_item(ICON_OBJECT, TR("Sair do Modo Sculpt"), -1, false, true)) app_set_mode(app, MODE_OBJECT);
}

void ui_sculpt_main_menus(App* app) {
    if (app->mode != MODE_SCULPT) return;
    if (ui_vp_menu_begin(TR("Sculpt"), "vpm_sculpt")) {
        sculpt_items(app);
        ui_vp_menu_end();
    }
    if (ui_vp_menu_begin(TR("Máscara"), "vpm_mask")) {
        mask_items(app);
        ui_vp_menu_end();
    }
    if (ui_vp_menu_begin(TR("Face sets"), "vpm_fsets")) {
        fset_items(app);
        ui_vp_menu_end();
    }
}

void ui_sculpt_context_menu(App* app) {
    igSeparatorText(TR("Sculpt"));
    if (ui_begin_menu(ICON_SC_MASK, TR("Máscara"), true)) {
        mask_items(app);
        igEndMenu();
    }
    if (ui_begin_menu(ICON_SC_FACE_SETS, TR("Face sets"), true)) {
        fset_items(app);
        igEndMenu();
    }
    if (ui_begin_menu(ICON_SC_FILTER, TR("Filtro de malha"), true)) {
        filter_items(app);
        igEndMenu();
    }
    sculpt_items(app);
}

static void mode_items(App* app) {
    static const int modes[8] = { MODE_OBJECT, MODE_EDIT, MODE_SCULPT, MODE_VERTEX_PAINT, MODE_WEIGHT_PAINT, MODE_TEXTURE_PAINT,
                                  MODE_PAINT_GPENCIL, MODE_EDIT_GPENCIL };
    static const char* names[8] = { N_("Modo Objeto"), N_("Modo Edição"), N_("Modo Sculpt"), N_("Modo Pintura de vértices"),
                                    N_("Modo Pintura de pesos"), N_("Modo Pintura de textura"), N_("Modo Desenho"),
                                    N_("Modo Edição") };
    static const IconId icons[8] = { ICON_OBJECT, ICON_EDIT_MODE, ICON_SC_SCULPT, ICON_TP_PAINT, ICON_BRUSH, ICON_TP_TEXTURING,
                                     ICON_BRUSH, ICON_EDIT_MODE };
    for (int i = 0; i < 8; i++) {
        if (!app_mode_allowed(app, modes[i])) continue;
        if (ui_menu_item(icons[i], TR(names[i]), -1, app->mode == modes[i], true) && app->mode != modes[i]) {
            if (app->mode != MODE_OBJECT && app->edit_object >= 0) app->scene.active = app->edit_object;
            if (modes[i] == MODE_EDIT) app_toggle_edit_mode(app);
            else app_set_mode(app, modes[i]);
        }
    }
}

void ui_sculpt_popups(App* app) {
    SculptApp* sa = app->sculpt;
    if (app->open_mode_menu) {
        igOpenPopup_Str("mode_menu", ImGuiPopupFlags_None);
        app->open_mode_menu = false;
    }
    if (igBeginPopup("mode_menu", 0)) {
        igSeparatorText(TR("Modo"));
        // the active object's own modes (Blender's Ctrl+Tab pie)
        if (app->mode != MODE_OBJECT && app->edit_object >= 0) app->scene.active = app->edit_object;
        mode_items(app);
        igEndPopup();
    }
    if (!sa) return;
    if (sa->open_mask_menu) {
        igOpenPopup_Str("sculpt_mask_menu", ImGuiPopupFlags_None);
        sa->open_mask_menu = false;
    }
    if (igBeginPopup("sculpt_mask_menu", 0)) {
        igSeparatorText(TR("Máscara"));
        mask_items(app);
        igEndPopup();
    }
    if (sa->open_fset_menu) {
        igOpenPopup_Str("sculpt_fset_menu", ImGuiPopupFlags_None);
        sa->open_fset_menu = false;
    }
    if (igBeginPopup("sculpt_fset_menu", 0)) {
        igSeparatorText(TR("Face sets"));
        fset_items(app);
        igEndPopup();
    }
    if (sa->open_filter_menu) {
        igOpenPopup_Str("sculpt_filter_menu", ImGuiPopupFlags_None);
        sa->open_filter_menu = false;
    }
    if (igBeginPopup("sculpt_filter_menu", 0)) {
        igSeparatorText(TR("Filtro de malha"));
        filter_items(app);
        igEndPopup();
    }
}
