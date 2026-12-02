// Viewport shading, overlays and gizmos in the 3D view's header, like Blender's: the gizmo and overlay toggles with
// their popovers (Viewport Gizmos, Viewport Overlays), X-ray, the four shading buttons with the Viewport Shading
// popover (lighting with the studio light / MatCap / HDRI previews, color, background, options), the Z pie, and the
// overlays ImGui draws (statistics, origins) and the gizmos of the active light and camera. The options live in the
// view (View3D.shade / ov / gz, overlay.h); the renderer draws what they say.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "anim_ui.h"
#include "app_animtl.h"
#include "matchannel.h"
#include "rt_engine.h"
#include "studiolight.h"
#include "ui.h"

// --- Header ---

static float s_header_w[64]; // the last width of each area's header group (it is right-aligned)

static void joined_toggle(const char* id, IconId icon, bool* on, const char* tip, int action, const char* pop_id) {
    float sc = ui_s();
    ui_set_next_corners(ImDrawFlags_RoundCornersLeft);
    if (ui_icon_button(id, icon, *on, NULL)) *on = !*on;
    ui_tooltip(tip, action);
    igSameLine(0.0f, 1.0f * sc);
    char dd[48];
    snprintf(dd, sizeof dd, "%s_dd", id);
    if (ui_dropdown_button(dd, 0, "", 0.0f)) igOpenPopup_Str(pop_id, 0);
}

float ui_viewport_shading_header(App* app, float y, ImGuiWindowFlags flags) {
    View3D* v = &app->view;
    float sc = app->ui_scale;
    int key = ui_current_area() & 63;
    // Right-aligned left of the navigation gizmo (to the view's edge without it)
    float clear = gizmo_visibility(&v->gz, 0).navigate ? 150.0f : 8.0f;
    float w = s_header_w[key] > 0.0f ? s_header_w[key] : 360.0f * sc;
    float x = v->x + v->w - clear * sc - w, left = x;
    igSetNextWindowBgAlpha(0.88f);
    if (ui_overlay_begin("vp_shading", x, y, flags)) {
        left = igGetWindowPos().x;
        joined_toggle("##gizmos", ICON_GIZMO, &v->gz.show, TR("Mostrar gizmos: navegação, manipuladores, gizmos de luz e câmera"),
                      -1, "##gizmo_pop");
        if (igBeginPopup("##gizmo_pop", 0)) {
            ui_gizmos_popover(app);
            igEndPopup();
        }
        igSameLine(0.0f, 6.0f * sc);
        joined_toggle("##overlays", ICON_OVERLAY, &v->ov.show, TR("Mostrar sobreposições: grade, contorno, extras, ossos..."),
                      KM_OVERLAYS_TOGGLE, "##overlay_pop");
        if (igBeginPopup("##overlay_pop", 0)) {
            ui_overlays_popover(app);
            igEndPopup();
        }
        igSameLine(0.0f, 6.0f * sc);
        // Animation overlays: onion skin (ghosts) and motion paths, with their settings.
        if (ui_icon_button("##animov", ICON_ONION, app->onion_on || app->paths_on, NULL)) igOpenPopup_Str("##anim_pop", 0);
        ui_tooltip(TR("Sobreposições de animação: onion skin e caminhos de movimento"), -1);
        if (igBeginPopup("##anim_pop", 0)) {
            ui_viewport_anim_popover(app);
            igEndPopup();
        }
        igSameLine(0.0f, 8.0f * sc);
        bool* xray = v->shading == VP_WIREFRAME ? &v->shade.xray_wire : &v->xray;
        igBeginDisabled(v->shading == VP_RENDERED || v->shading == VP_MATERIAL);
        if (ui_icon_button("##xray", ICON_XRAY, *xray && (v->shading == VP_SOLID || v->shading == VP_WIREFRAME), NULL))
            *xray = !*xray;
        igEndDisabled();
        ui_tooltip(TR("Raio X: malhas transparentes, elementos ocultos selecionáveis"), KM_XRAY);
        igSameLine(0.0f, 8.0f * sc);
        static const IconId icons[VP_COUNT] = { ICON_SHADING_SOLID, ICON_SHADING_RENDERED, ICON_SHADING_WIRE,
                                                ICON_SHADING_MATERIAL };
        static const char* tips[VP_COUNT] = { N_("Sólido: iluminação de estúdio, MatCap ou plana, sem materiais"),
                                              N_("Renderizado: path tracing progressivo da vista"),
                                              N_("Aramado: só as arestas"),
                                              N_("Prévia do material: os materiais com a luz de um HDRI, rasterizado") };
        for (int k = 0; k < VP_COUNT; k++) {
            int i = VP_HEADER_ORDER[k];
            if (k) igSameLine(0.0f, 0.0f);
            igPushID_Int(i);
            ui_set_next_corners(k == 0 ? ImDrawFlags_RoundCornersLeft : k == VP_COUNT - 1 ? ImDrawFlags_RoundCornersRight
                                                                                         : ImDrawFlags_RoundCornersNone);
            if (ui_icon_button("##shading", icons[i], v->shading == i, NULL) && v->shading != i) {
                v->shading_prev = v->shading;
                v->shading = i;
            }
            ui_tooltip(TR(tips[i]), i == VP_WIREFRAME ? KM_SHADING_WIRE_TOGGLE : KM_SHADING_PIE);
            igPopID();
        }
        igSameLine(0.0f, 1.0f * sc);
        if (ui_dropdown_button("##shading_opts", 0, "", 0.0f)) igOpenPopup_Str("##shading_pop", 0);
        ui_tooltip(TR("Opções de sombreamento da viewport"), -1);
        if (igBeginPopup("##shading_pop", 0)) {
            ui_shading_popover(app);
            igEndPopup();
        }
        s_header_w[key] = igGetWindowSize().x;
    }
    ui_overlay_end();
    return left;
}

// --- Popovers ---

static void slider_row(const char* id, float* v, float lo, float hi, const char* fmt) {
    igSetNextItemWidth(220.0f * ui_s());
    ui_slider_float(id, v, lo, hi, fmt);
}

void ui_overlays_popover(App* app) {
    View3D* v = &app->view;
    ViewOverlays* o = &v->ov;
    float sc = app->ui_scale;
    igSeparatorText(TR("Sobreposições da viewport"));
    igCheckbox(TR("Mostrar sobreposições"), &o->show);
    ui_tooltip(TR("Tudo que é desenhado por cima da cena: grade, contorno, extras, ossos, Modo Edição"), KM_OVERLAYS_TOGGLE);
    igBeginDisabled(!o->show);

    igSeparatorText(TR("Guias"));
    igCheckbox(TR("Piso"), &v->show_grid);
    ui_tooltip(TR("A grade do piso"), -1);
    igSameLine(0.0f, 14.0f * sc);
    igTextUnformatted(TR("Eixos"), NULL);
    igSameLine(0.0f, 6.0f * sc);
    igCheckbox("X##ax", &o->axis_x);
    igSameLine(0.0f, 4.0f * sc);
    igCheckbox("Y##ay", &o->axis_y);
    igSameLine(0.0f, 4.0f * sc);
    igCheckbox("Z##az", &o->axis_z);
    igCheckbox(TR("Informações de texto"), &o->text_info);
    ui_tooltip(TR("O nome da vista, o quadro e o objeto ativo no canto"), -1);
    igCheckbox(TR("Estatísticas"), &o->stats);
    ui_tooltip(TR("Objetos, vértices, arestas, faces e triângulos da cena (da malha no Modo Edição)"), -1);
    igCheckbox(TR("Cursor 3D"), &o->cursor);

    igSeparatorText(TR("Objetos"));
    igCheckbox(TR("Extras"), &o->extras);
    ui_tooltip(TR("Câmeras, luzes e empties"), -1);
    igCheckbox(TR("Linhas de relação"), &o->relations);
    ui_tooltip(TR("As linhas tracejadas de cada filho até o pai"), -1);
    igCheckbox(TR("Contorno da seleção"), &o->outline);
    ui_tooltip(TR("Como os objetos selecionados aparecem: o contorno em volta da silhueta, as arestas ou os dois"), -1);
    igBeginDisabled(!o->outline);
    static const char* styles[SEL_STYLE_COUNT] = { N_("Só contorno"), N_("Arestas"), N_("Contorno e arestas") };
    igSetNextItemWidth(220.0f * sc);
    if (igBeginCombo("##selstyle", TR(styles[o->sel_style >= 0 && o->sel_style < SEL_STYLE_COUNT ? o->sel_style : 0]), 0)) {
        for (int i = 0; i < SEL_STYLE_COUNT; i++)
            if (igSelectable_Bool(TR(styles[i]), o->sel_style == i, 0, V2(0, 0))) o->sel_style = i;
        igEndCombo();
    }
    igEndDisabled();
    igCheckbox(TR("Origens"), &o->origins);
    ui_tooltip(TR("O ponto de origem dos objetos selecionados"), -1);
    igSameLine(0.0f, 14.0f * sc);
    igCheckbox(TR("Origens (todas)"), &o->origins_all);
    ui_tooltip(TR("A origem de todos os objetos"), -1);
    igCheckbox(TR("Onion skin do Grease Pencil"), &v->show_gp_onion);
    ui_tooltip(TR("Os quadros vizinhos dos desenhos aparecem por cima da vista (nunca no render); somem durante o play"), -1);

    igSeparatorText(TR("Câmera"));
    ui_camera_overlay_rows(app, v);

    igSeparatorText(TR("Geometria"));
    igCheckbox(TR("Aramado"), &o->wireframe);
    ui_tooltip(TR("As arestas de todas as malhas por cima do sombreamento"), -1);
    slider_row("##wthr", &o->wire_threshold, 0.0f, 1.0f, TR("Aramado %.3f"));
    ui_tooltip(TR("Limiar do aramado: abaixo de 1 esconde as arestas entre faces quase planas (também no sombreamento Aramado)"), -1);
    igBeginDisabled(!o->wireframe);
    slider_row("##wop", &o->wire_opacity, 0.0f, 1.0f, TR("Opacidade %.3f"));
    igEndDisabled();
    igCheckbox(TR("Esmaecer geometria inativa"), &o->fade_inactive);
    ui_tooltip(TR("No Modo Edição, os outros objetos ficam apagados em direção ao fundo"), -1);
    igBeginDisabled(!o->fade_inactive);
    slider_row("##fadea", &o->fade_inactive_alpha, 0.0f, 1.0f, TR("Esmaecer %.2f"));
    igEndDisabled();
    igCheckbox(TR("Orientação das faces"), &o->face_orientation);
    ui_tooltip(TR("As faces vistas por trás em vermelho (normais invertidas)"), -1);

    ui_bone_overlays_popover(app); // Bones and Pose Mode

    if (app_edit_mesh(app)) {
        igSeparatorText(TR("Modo Edição da malha"));
        igCheckbox(TR("Faces"), &o->edit_faces);
        ui_tooltip(TR("O tom das faces selecionadas"), -1);
        igSameLine(0.0f, 14.0f * sc);
        igCheckbox(TR("Centros"), &o->edit_centers);
        ui_tooltip(TR("Os pontos no centro das faces (seleção de faces)"), -1);
        igTextDisabled("%s", TR("Marcas das arestas"));
        igCheckbox(TR("Seams"), &o->edit_seams);
        igSameLine(0.0f, 14.0f * sc);
        igCheckbox(TR("Vivas"), &o->edit_sharp);
        igSameLine(0.0f, 14.0f * sc);
        igCheckbox(TR("Vinco"), &o->edit_crease);
        igSameLine(0.0f, 14.0f * sc);
        igCheckbox(TR("Bevel"), &o->edit_bevel);
        ui_tooltip(TR("O peso do bevel"), -1);
        igTextDisabled("%s", TR("Normais"));
        igCheckbox(TR("Vértices##vn"), &o->edit_vnormals);
        igSameLine(0.0f, 14.0f * sc);
        igCheckbox(TR("Cantos##ln"), &o->edit_lnormals);
        ui_tooltip(TR("As normais de cada canto de face (as divididas pelas arestas vivas)"), -1);
        igSameLine(0.0f, 14.0f * sc);
        igCheckbox(TR("Faces##fn"), &o->edit_fnormals);
        igBeginDisabled(!o->edit_vnormals && !o->edit_lnormals && !o->edit_fnormals);
        slider_row("##nsize", &o->normal_size, 0.001f, 2.0f, TR("Tamanho %.3f"));
        igEndDisabled();
    }
    igEndDisabled();
}

void ui_gizmos_popover(App* app) {
    ViewGizmos* g = &app->view.gz;
    float sc = app->ui_scale;
    igSeparatorText(TR("Gizmos da viewport"));
    igCheckbox(TR("Mostrar gizmos"), &g->show);
    igBeginDisabled(!g->show);
    igCheckbox(TR("Navegar"), &g->navigate);
    ui_tooltip(TR("O gizmo de navegação (eixos) e os botões de zoom, deslocar, câmera e perspectiva"), -1);
    igCheckbox(TR("Ferramentas ativas"), &g->tool);
    ui_tooltip(TR("O manipulador da ferramenta Mover / Rotacionar / Escalar / Transformar"), -1);
    igCheckbox(TR("Objeto ativo"), &g->context);
    ui_tooltip(TR("Os gizmos da luz e da câmera ativas"), -1);
    igSeparatorText(TR("Gizmos de objeto"));
    igTextDisabled("%s", TR("O manipulador mesmo com a ferramenta Selecionar:"));
    igCheckbox(TR("Mover"), &g->obj_move);
    igSameLine(0.0f, 14.0f * sc);
    igCheckbox(TR("Rotacionar"), &g->obj_rotate);
    igSameLine(0.0f, 14.0f * sc);
    igCheckbox(TR("Escalar"), &g->obj_scale);
    igBeginDisabled(!g->context);
    igSeparatorText(TR("Luz"));
    igCheckbox(TR("Tamanho"), &g->light_size);
    ui_tooltip(TR("Arraste o anel em volta da luz ativa: o raio (pontual, holofote) ou o tamanho (área)"), -1);
    igSeparatorText(TR("Câmera"));
    igCheckbox(TR("Lente"), &g->camera_lens);
    ui_tooltip(TR("Arraste o losango no quadro da câmera ativa: a distância focal"), -1);
    ui_camera_gizmo_rows(app, &app->view);
    igEndDisabled();
    igEndDisabled();
}

// A grid of preview spheres (studio lights, MatCaps, HDRIs); true when one was picked.
static bool preview_grid(App* app, int kind, int count, int* current) {
    float sc = app->ui_scale, cell = 46.0f * sc;
    int cols = 6;
    bool picked = false;
    ImDrawList* dl = igGetWindowDrawList();
    for (int i = 0; i < count; i++) {
        if (i % cols) igSameLine(0.0f, 3.0f * sc);
        igPushID_Int(kind * 100 + i);
        ImVec2_c p = igGetCursorScreenPos();
        if (igInvisibleButton("##pv", V2(cell, cell), 0)) {
            *current = i;
            picked = true;
        }
        bool hot = igIsItemHovered(0);
        float uv[4];
        VkDescriptorSet set = renderer_preview_texture(&app->renderer, kind, i, uv);
        ImU32 bg = *current == i ? theme_with_alpha(g_theme.sel, 0.9f) : COL32(255, 255, 255, hot ? 40 : 14);
        ImDrawList_AddRectFilled(dl, p, V2(p.x + cell, p.y + cell), bg, 4.0f * sc, 0);
        if (set) {
            ImTextureRef_c ref;
            ref._TexData = NULL;
            ref._TexID = (ImTextureID)(uintptr_t)set;
            float m = 3.0f * sc;
            ImDrawList_AddImage(dl, ref, V2(p.x + m, p.y + m), V2(p.x + cell - m, p.y + cell - m), V2(uv[0], uv[1]),
                                V2(uv[2], uv[3]), COL32(255, 255, 255, 255));
        }
        const char* name = kind == 0 ? matcap_name(i) : kind == 1 ? studio_light_get(i)->name : studio_hdri_get(i)->name;
        if (hot) igSetTooltip("%s", TR(name));
        igPopID();
    }
    return picked;
}

// The view modes of the Real-Time engine (rt_engine.h RT_VIEW_*, Unreal's view modes): the image, the light alone, or
// what the engine draws and lights. From the Solid popover too: picking one switches the view to Rendered with that engine.
static bool rt_view_modes(App* app, bool from_solid) {
    static const struct { int mode; const char* name; const char* tip; const char* group; } MODES[] = {
        { RT_VIEW_LIT, N_("Iluminado"), N_("A imagem do motor"), N_("Iluminação") },
        { RT_VIEW_LIGHTING_ONLY, N_("Só iluminação"), N_("A luz sozinha em superfícies cinza: sem texturas nem reflexos (o Lighting Only da Unreal)"), NULL },
        { RT_VIEW_DETAIL_LIGHTING, N_("Iluminação de detalhe"), N_("A luz num material neutro (cinza com um pouco de brilho), com os mapas normais"), NULL },
        { RT_VIEW_NANITE_CLUSTERS, N_("Clusters"), N_("Cada cluster desenhado com uma cor (Nanite)"), N_("Nanite") },
        { RT_VIEW_NANITE_TRIANGLES, N_("Triângulos"), N_("Cada triângulo desenhado com uma cor"), NULL },
        { RT_VIEW_NANITE_LEVELS, N_("Níveis de detalhe"), N_("O nível de LOD de cada cluster: azul a malha inteira, mais quente mais simplificado"), NULL },
        { RT_VIEW_OVERDRAW, N_("Sobreposição"), N_("Quantas vezes o raster sombreou cada pixel (overdraw)"), NULL },
        { RT_VIEW_LUMEN, N_("Cache de radiância"), N_("A luz do cache em espaço do mundo no ponto visível, numa superfície branca (Lumen); magenta: célula ainda vazia"), N_("Lumen e luzes") },
        { RT_VIEW_LIGHT_COMPLEXITY, N_("Complexidade das luzes"), N_("Quantas luzes alcançam cada ponto: preto nenhuma, azul, verde, amarelo, vermelho, branco 16 ou mais"), NULL },
        { RT_VIEW_MEGALIGHTS, N_("MegaLights"), N_("A luz que o reservatório de cada pixel escolheu (cinza: MegaLights desligado)"), NULL },
        { RT_VIEW_VT, N_("Texturas virtuais"), N_("Verde: tiles na GPU; vermelho: a versão reduzida enquanto o tile não chegou; cinza: sem texturas virtuais"), N_("Outros") },
        { RT_VIEW_NORMALS, N_("Normais"), N_("As normais de shading no espaço do mundo"), NULL },
        { RT_VIEW_ALBEDO, N_("Albedo"), N_("A cor das superfícies, sem luz"), NULL },
    };
    View3D* v = &app->view;
    bool picked = false;
    for (size_t i = 0; i < sizeof MODES / sizeof MODES[0]; i++) {
        if (MODES[i].group) igSeparatorText(TR(MODES[i].group));
        bool on = v->shading == VP_RENDERED && v->shade.rt_view == MODES[i].mode;
        if (igRadioButton_Bool(TR(MODES[i].name), on)) {
            v->shade.rt_view = MODES[i].mode;
            picked = true;
        }
        ui_tooltip(TR(MODES[i].tip), -1);
    }
    if (picked && from_solid) {
        v->shading = VP_RENDERED;
        if (app->scene.render.engine != RENDER_ENGINE_REALTIME) {
            app->scene.render.engine = RENDER_ENGINE_REALTIME;
            app_set_status(app, TR("Motor de render: Tempo real (os modos de visualização são dele)"));
        }
    }
    return picked;
}

void ui_shading_popover(App* app) {
    View3D* v = &app->view;
    ViewShading* sh = &v->shade;
    float sc = app->ui_scale;
    if (v->shading == VP_RENDERED) {
        igSeparatorText(TR("Renderizado"));
        igTextWrapped("%s", TR("A vista usa o motor, as amostras e a gestão de cor da aba Render."));
        if (app->scene.render.engine == RENDER_ENGINE_REALTIME) rt_view_modes(app, false);
        return;
    }
    if (v->shading == VP_MATERIAL) {
        igSeparatorText(TR("Iluminação"));
        igCheckbox(TR("Mundo da cena"), &sh->scene_world);
        ui_tooltip(TR("Ilumina com o mundo da cena (aba Mundo) em vez do HDRI"), -1);
        if (!sh->scene_world) {
            const char* name = studio_hdri_get(sh->hdri)->name;
            igTextUnformatted(TR(name), NULL);
            preview_grid(app, 2, studio_hdri_count(), &sh->hdri);
            float rot = TL_RAD2DEG(sh->hdri_rotation);
            if (ui_prop_slider_float(TR("Rotação"), &rot, -180.0f, 180.0f, "%.0f°")) sh->hdri_rotation = TL_DEG2RAD(rot);
            ui_prop_slider_float(TR("Força"), &sh->hdri_strength, 0.0f, 4.0f, "%.2f");
            ui_prop_slider_float(TR("Opacidade do mundo"), &sh->hdri_opacity, 0.0f, 1.0f, "%.2f");
            ui_tooltip(TR("O HDRI atrás dos objetos (0: o fundo do tema)"), -1);
            ui_prop_slider_float(TR("Desfoque"), &sh->hdri_blur, 0.0f, 1.0f, "%.2f");
            ui_tooltip(TR("Desfoque do HDRI atrás dos objetos"), -1);
        }
        igSeparatorText(TR("Opções"));
        igCheckbox(TR("Culling de faces de trás"), &sh->backface_culling);
        igTextDisabled("%s", TR("A profundidade de campo da câmera aparece olhando por ela."));
        return;
    }
    if (v->shading == VP_WIREFRAME) {
        igSeparatorText(TR("Cor do aramado"));
        static const char* wire[WIRE_COLOR_COUNT] = { N_("Tema"), N_("Objeto"), N_("Aleatória") };
        for (int i = 0; i < WIRE_COLOR_COUNT; i++) {
            if (i) igSameLine(0.0f, 10.0f * sc);
            if (igRadioButton_Bool(TR(wire[i]), sh->wire_color == i)) sh->wire_color = i;
        }
    } else {
        igSeparatorText(TR("Iluminação"));
        static const char* lights[SHADING_LIGHT_COUNT] = { N_("Estúdio"), N_("MatCap"), N_("Plana") };
        for (int i = 0; i < SHADING_LIGHT_COUNT; i++) {
            if (i) igSameLine(0.0f, 0.0f);
            igPushID_Int(i);
            ui_set_next_corners(i == 0 ? ImDrawFlags_RoundCornersLeft
                                       : i == SHADING_LIGHT_COUNT - 1 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone);
            if (ui_button(TR(lights[i]), 0, 86.0f * sc)) sh->light = i;
            if (sh->light == i) {
                ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
                ImDrawList_AddRect(igGetWindowDrawList(), a, b, g_theme.sel, 3.0f * sc, 1.5f * sc, 0);
            }
            igPopID();
        }
        if (sh->light == SHADING_LIGHT_STUDIO) {
            igTextUnformatted(TR(studio_light_get(sh->studio)->name), NULL);
            preview_grid(app, 1, studio_light_count(), &sh->studio);
        } else if (sh->light == SHADING_LIGHT_MATCAP) {
            igTextUnformatted(TR(matcap_name(sh->matcap)), NULL);
            preview_grid(app, 0, matcap_count(), &sh->matcap);
            igCheckbox(TR("Inverter MatCap"), &sh->matcap_flip);
            ui_tooltip(TR("Espelha o MatCap da esquerda para a direita (a luz vem do outro lado)"), -1);
        }

        igSeparatorText(TR("Cor"));
        for (int k = 0; k < SOLID_COLOR_COUNT; k++) {
            int i = SOLID_COLOR_ORDER[k];
            if (k % 3) igSameLine(108.0f * sc * (float)(k % 3) + igGetStyle()->WindowPadding.x, 0.0f);
            if (igRadioButton_Bool(TR(solid_color_name(i)), v->solid_color == i)) v->solid_color = i;
            if (i == SOLID_COLOR_ATTRIBUTE) ui_tooltip(TR("O primeiro atributo de cor da malha (branco sem nenhum)"), -1);
            else if (i == SOLID_COLOR_TEXTURE) ui_tooltip(TR("Imagem do nó Textura de imagem de cada material (sem imagem: a cor do material)"), -1);
            else if (i == SOLID_COLOR_UV_GRID) ui_tooltip(TR("Grade colorida gerada: mostra o esticamento e as ilhas giradas ou espelhadas"), -1);
            else if (i == SOLID_COLOR_RANDOM) ui_tooltip(TR("Uma cor por objeto, do nome"), -1);
            else if (i == SOLID_COLOR_MATERIAL) ui_tooltip(TR("A cor base de cada material (também o metálico e a rugosidade no realce)"), -1);
        }
        if (v->solid_color == SOLID_COLOR_SINGLE) ui_prop_color(TR("Cor única"), sh->single_color);
        if (v->solid_color == SOLID_COLOR_TEXTURE) {
            // The material channel shown in place of the image (the texturing's channel view, any node tree)
            if (igBeginCombo(TR("Canal"), TR(mat_channel_name(sh->tex_channel)), 0)) {
                for (int c = 0; c < MCH_COUNT; c++) {
                    if (igSelectable_Bool(TR(mat_channel_name(c)), sh->tex_channel == c, 0, V2(0, 0))) sh->tex_channel = c;
                    if (c == MCH_IMAGE) igSeparator();
                }
                igEndCombo();
            }
            ui_tooltip(TR("O que as faces mostram: a imagem do material, ou o valor que chega a uma entrada do shader (cor base, metálico, rugosidade...), lido da árvore de nodes"), -1);
            igBeginDisabled(sh->tex_channel != MCH_IMAGE);
            static const char* alphas[TEX_ALPHA_COUNT] = { N_("Recorte"), N_("Pontilhado"), N_("Nenhum") };
            igTextUnformatted(TR("Alfa da imagem"), NULL);
            for (int i = 0; i < TEX_ALPHA_COUNT; i++) {
                if (i) igSameLine(0.0f, 10.0f * sc);
                if (igRadioButton_Bool(TR(alphas[i]), sh->tex_alpha == i)) sh->tex_alpha = i;
                if (i == TEX_ALPHA_CLIP) ui_tooltip(TR("Não desenha onde o alfa fica abaixo do limiar (o Blender: 0,1)"), -1);
                else if (i == TEX_ALPHA_DITHER) ui_tooltip(TR("O alfa como cobertura pontilhada, como na Prévia do material"), -1);
                else ui_tooltip(TR("A imagem opaca"), -1);
            }
            if (sh->tex_alpha == TEX_ALPHA_CLIP) slider_row("##tacut", &sh->tex_alpha_cutoff, 0.0f, 1.0f, TR("Limiar %.2f"));
            igEndDisabled();
        }
    }

    igSeparatorText(TR("Fundo"));
    static const char* bgs[SHADING_BG_COUNT] = { N_("Tema"), N_("Mundo"), N_("Viewport") };
    for (int i = 0; i < SHADING_BG_COUNT; i++) {
        if (i) igSameLine(0.0f, 10.0f * sc);
        if (igRadioButton_Bool(TR(bgs[i]), sh->background == i)) sh->background = i;
    }
    if (sh->background == SHADING_BG_VIEWPORT) ui_prop_color(TR("Cor do fundo"), sh->background_color);

    igSeparatorText(TR("Opções"));
    if (v->shading == VP_WIREFRAME) {
        igCheckbox(TR("Raio X"), &sh->xray_wire);
        ui_tooltip(TR("As faces não escondem as arestas de trás"), KM_XRAY);
        igBeginDisabled(!sh->xray_wire);
        slider_row("##xaw", &sh->xray_alpha_wire, 0.0f, 1.0f, TR("Opacidade das faces %.2f"));
        igEndDisabled();
        return;
    }
    igCheckbox(TR("Culling de faces de trás"), &sh->backface_culling);
    ui_tooltip(TR("Esconde as faces vistas por trás"), -1);
    igCheckbox(TR("Raio X"), &v->xray);
    ui_tooltip(TR("Raio X: malhas transparentes, elementos ocultos selecionáveis"), KM_XRAY);
    igBeginDisabled(!v->xray);
    slider_row("##xa", &sh->xray_alpha, 0.0f, 1.0f, TR("Opacidade %.2f"));
    igEndDisabled();
    igBeginDisabled(v->xray);
    igCheckbox(TR("Sombra"), &sh->shadow);
    ui_tooltip(TR("Sombras de uma luz direcional (a mesma direção para todas as vistas)"), -1);
    igBeginDisabled(!sh->shadow);
    slider_row("##shadowi", &sh->shadow_intensity, 0.0f, 1.0f, TR("Intensidade %.2f"));
    igEndDisabled();
    igCheckbox(TR("Cavidade"), &sh->cavity);
    ui_tooltip(TR("Escurece os vãos e clareia as quinas, em espaço de tela"), -1);
    if (sh->cavity) {
        static const char* ctypes[CAVITY_COUNT] = { N_("Mundo"), N_("Tela"), N_("Os dois") };
        for (int i = 0; i < CAVITY_COUNT; i++) {
            if (i) igSameLine(0.0f, 10.0f * sc);
            if (igRadioButton_Bool(TR(ctypes[i]), sh->cavity_type == i)) sh->cavity_type = i;
        }
        if (sh->cavity_type != CAVITY_SCREEN) {
            slider_row("##cr", &sh->cavity_ridge, 0.0f, 2.5f, TR("Cristas %.2f"));
            slider_row("##cv", &sh->cavity_valley, 0.0f, 2.5f, TR("Vales %.2f"));
        }
        if (sh->cavity_type != CAVITY_WORLD) {
            slider_row("##kr", &sh->curvature_ridge, 0.0f, 2.0f, TR("Cristas (curvatura) %.2f"));
            slider_row("##kv", &sh->curvature_valley, 0.0f, 2.0f, TR("Vales (curvatura) %.2f"));
        }
    }
    igCheckbox(TR("Profundidade de campo"), &sh->dof);
    ui_tooltip(TR("Mostra a profundidade de campo da câmera olhando por ela (a mesma do render final)"), -1);
    igCheckbox(TR("Contorno"), &sh->outline);
    ui_tooltip(TR("Um contorno em volta de cada objeto"), -1);
    if (sh->outline) {
        igSameLine(0.0f, 10.0f * sc);
        igColorEdit3("##outcol", sh->outline_color, ImGuiColorEditFlags_NoInputs);
    }
    igEndDisabled();
    igBeginDisabled(sh->light != SHADING_LIGHT_STUDIO);
    igCheckbox(TR("Realce especular"), &sh->specular);
    ui_tooltip(TR("O brilho das luzes de estúdio (pelo metálico e a rugosidade dos materiais)"), -1);
    igEndDisabled();
    if (app->gpu_dev_ok && igCollapsingHeader_TreeNodeFlags(TR("Modos de visualização do Tempo real"), 0)) {
        igTextWrapped("%s", TR("Escolher um passa a vista para Renderizado com o motor Tempo real."));
        rt_view_modes(app, true);
    }
}

// --- Pie menus: Z (shading) and Ctrl+Tab (the active object's modes) ---

#define PIE_SLOTS ui_pie_slots
static bool s_pie_tap; // the key was let go at once: the pie waits for a click
static int s_pie_frame = -1; // the frame it opened (the click that opened it is not a pick)

typedef struct PieEntry {
    const char* label; // msgid
    IconId icon;
    bool on;           // the current state (outlined)
    bool off;          // not available now (dimmed, not picked)
} PieEntry;

static void pie_open(App* app, int kind, float x, float y) {
    app->pie_open = true;
    app->pie_kind = kind;
    app->pie_x = x;
    app->pie_y = y;
    app->pie_t0 = igGetTime();
    s_pie_tap = false;
    s_pie_frame = igGetFrameCount();
}

void ui_shading_pie_open(App* app, float x, float y) { pie_open(app, PIE_SHADING, x, y); }

// Draws the pie and returns the item picked this frame, -2 when cancelled (Esc, right click), -1 while it stays open.
// A click on an item or toward it picks; holding the key that opened it and letting go picks the item pointed at
// (Blender's drag); a quick tap keeps the pie open for a click.
static int pie_run(App* app, const PieEntry* e, int n, ImGuiKey hold) {
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale, mx = io->MousePos.x, my = io->MousePos.y;
    // A window over everything that takes the mouse (the view below ignores it while the pie is open)
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(vp->Pos, ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(vp->Size, ImGuiCond_Always);
    igBegin("##pie_menu", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                    ImGuiWindowFlags_NoNav);
    igInvisibleButton("##pie_catch", vp->Size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    ImDrawList* dl = igGetForegroundDrawList_ViewportPtr(vp);
    int hot = ui_pie_hover(app->pie_x, app->pie_y, mx, my, 12.0f * sc, n);
    float radius = 110.0f * sc, h = igGetFrameHeight() + 4.0f * sc, isz = icon_size();
    // the center: a ring that points toward the item under the mouse
    ImDrawList_AddCircleFilled(dl, V2(app->pie_x, app->pie_y), 18.0f * sc, COL32(20, 20, 20, 170), 32);
    ImDrawList_AddCircle(dl, V2(app->pie_x, app->pie_y), 18.0f * sc, COL32(200, 200, 200, 200), 32, 1.5f * sc);
    if (hot >= 0) {
        float a = atan2f(PIE_SLOTS[hot][1], PIE_SLOTS[hot][0]);
        ImDrawList_PathArcTo(dl, V2(app->pie_x, app->pie_y), 18.0f * sc, a - 0.6f, a + 0.6f, 12);
        ImDrawList_PathStroke(dl, g_theme.sel, 4.0f * sc, 0);
    }
    int clicked = -1;
    for (int i = 0; i < n && i < 8; i++) {
        const char* text = TR(e[i].label);
        ImVec2_c ts = igCalcTextSize(text, NULL, false, -1.0f);
        float w = ts.x + isz + 22.0f * sc;
        float cx = app->pie_x + PIE_SLOTS[i][0] * radius, cy = app->pie_y + PIE_SLOTS[i][1] * radius * 0.8f;
        // left items grow to the left, right ones to the right, the middle ones centered
        float x0 = PIE_SLOTS[i][0] < -0.1f ? cx - w : PIE_SLOTS[i][0] > 0.1f ? cx : cx - w * 0.5f, y0 = cy - h * 0.5f;
        bool inside = mx >= x0 && mx <= x0 + w && my >= y0 && my <= y0 + h;
        bool lit = (hot == i || inside) && !e[i].off;
        ImU32 bg = lit ? theme_with_alpha(g_theme.sel, 0.95f) : COL32(38, 38, 38, e[i].off ? 150 : 235);
        ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x0 + w, y0 + h), bg, 5.0f * sc, 0);
        ImDrawList_AddRect(dl, V2(x0, y0), V2(x0 + w, y0 + h), e[i].on ? COL32(255, 255, 255, 200) : COL32(0, 0, 0, 160),
                           5.0f * sc, e[i].on ? 1.6f * sc : 1.0f, 0);
        ImU32 fg = e[i].off ? COL32(130, 130, 130, 200) : COL32(240, 240, 240, 255);
        icon_draw(dl, e[i].icon, x0 + 6.0f * sc, y0 + (h - isz) * 0.5f, isz, e[i].off ? fg : COL32(230, 230, 230, 255));
        ImDrawList_AddText_Vec2(dl, V2(x0 + isz + 14.0f * sc, y0 + (h - ts.y) * 0.5f), fg, text, NULL);
        if (inside && !e[i].off && igIsMouseReleased_Nil(ImGuiMouseButton_Left)) clicked = i;
    }
    igEnd();
    if (igGetFrameCount() == s_pie_frame) return -1; // opened this frame: its own click or key is not a pick
    int pick = -1;
    if (clicked >= 0) pick = clicked;
    else if (igIsMouseReleased_Nil(ImGuiMouseButton_Left) && hot >= 0) pick = hot;
    bool held = hold != ImGuiKey_None && igIsKeyDown_Nil(hold);
    if (!held && igGetTime() - app->pie_t0 < 0.25) s_pie_tap = true;
    else if (pick < 0 && !held && !s_pie_tap && hot >= 0) pick = hot;
    if (pick >= 0 && pick < n && e[pick].off) { // a dimmed item: the pie stays for another pick
        s_pie_tap = true;
        pick = -1;
    }
    if (pick >= 0) return pick;
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false) || igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) return -2;
    return -1;
}

// The key that opened a pie (its first binding), held to pick by letting go
static ImGuiKey action_key(App* app, int action) { return (ImGuiKey)app->prefs.keymap.chord[action][0].key; }

typedef enum ShadingPieItem { SPIE_WIRE = 0, SPIE_SOLID, SPIE_MATERIAL, SPIE_RENDERED, SPIE_XRAY, SPIE_OVERLAYS, SPIE_COUNT } ShadingPieItem;

static void shading_pie(App* app) {
    View3D* v = &app->view;
    PieEntry e[SPIE_COUNT] = {
        { N_("Aramado"), ICON_SHADING_WIRE, v->shading == VP_WIREFRAME },
        { N_("Sólido"), ICON_SHADING_SOLID, v->shading == VP_SOLID },
        { N_("Prévia do material"), ICON_SHADING_MATERIAL, v->shading == VP_MATERIAL },
        { N_("Renderizado"), ICON_SHADING_RENDERED, v->shading == VP_RENDERED },
        { N_("Alternar raio X"), ICON_XRAY, shading_xray(&v->shade, v->shading, v->xray) },
        { N_("Alternar sobreposições"), ICON_OVERLAY, v->ov.show },
    };
    int item = pie_run(app, e, SPIE_COUNT, action_key(app, KM_SHADING_PIE));
    if (item == -1) return;
    app->pie_open = false;
    if (item >= SPIE_WIRE && item <= SPIE_RENDERED) {
        static const int type[4] = { VP_WIREFRAME, VP_SOLID, VP_MATERIAL, VP_RENDERED };
        if (v->shading != type[item]) {
            v->shading_prev = v->shading;
            v->shading = type[item];
        }
    } else if (item == SPIE_XRAY) {
        if (v->shading == VP_WIREFRAME) v->shade.xray_wire = !v->shade.xray_wire;
        else v->xray = !v->xray;
    } else if (item == SPIE_OVERLAYS) {
        v->ov.show = !v->ov.show;
    }
}

int ui_mode_pie_modes(App* app, int* modes, int cap) {
    // Blender's object.mode_set enum order, only the modes the active object has
    static const int order[] = { MODE_OBJECT, MODE_EDIT, MODE_EDIT_GPENCIL, MODE_POSE, MODE_SCULPT, MODE_SCULPT_CURVES, MODE_VERTEX_PAINT,
                                 MODE_WEIGHT_PAINT, MODE_TEXTURE_PAINT, MODE_PAINT_GPENCIL };
    int n = 0;
    for (int i = 0; i < (int)(sizeof order / sizeof order[0]); i++)
        if (app_mode_allowed(app, order[i]) && n < cap) modes[n++] = order[i];
    return n;
}

bool ui_mode_pie_open(App* app, float x, float y) {
    // the active object is the one in the mode (it may be a different selection's active)
    if (app->mode != MODE_OBJECT && app->edit_object >= 0) app->scene.active = app->edit_object;
    int modes[8];
    if (ui_mode_pie_modes(app, modes, 8) < 2) return false; // only Object Mode: nothing to choose
    pie_open(app, PIE_MODES, x, y);
    return true;
}

static void mode_pie(App* app) {
    static const char* names[MODE_COUNT] = { N_("Modo Objeto"), N_("Modo Edição"), N_("Modo Pose"), N_("Modo Pintura de pesos"),
                                             N_("Modo Sculpt"), N_("Modo Sculpt"), N_("Modo Pintura de textura"),
                                             N_("Modo Pintura de vértices"), N_("Modo Desenho"), N_("Modo Edição") };
    static const IconId icons[MODE_COUNT] = { ICON_OBJECT, ICON_EDIT_MODE, ICON_POSE, ICON_BRUSH, ICON_SC_SCULPT, ICON_SC_SCULPT,
                                              ICON_TP_TEXTURING, ICON_TP_PAINT, ICON_BRUSH, ICON_EDIT_MODE };
    int modes[8], n = ui_mode_pie_modes(app, modes, 8);
    PieEntry e[8];
    for (int i = 0; i < n; i++) e[i] = (PieEntry){ names[modes[i]], icons[modes[i]], app->mode == modes[i] };
    int item = pie_run(app, e, n, action_key(app, KM_MODE_POSE_TOGGLE));
    if (item == -1) return;
    app->pie_open = false;
    if (item < 0 || item >= n || app->mode == modes[item]) return;
    if (app->mode != MODE_OBJECT && app->edit_object >= 0) app->scene.active = app->edit_object;
    if (modes[item] == MODE_EDIT) app_toggle_edit_mode(app);
    else app_set_mode(app, modes[item]);
}

// --- The animator's pie (subchat AN-B; Alt+K by default, free in Blender's keymap) ---------------------------------------
// Around the mouse in the 3D view and the animation editors: key type, interpolation and tangents (each opens a second
// pie at the same place), insert key, copy / paste / flip the pose and select the other side. The key tools act as the
// Animation Timeline's: the selected keys, or (none) the keys at the current frame of what is selected.

bool ui_anim_pie_open(App* app, float x, float y) {
    ImGuiViewport* vp = igGetMainViewport();
    float sc = app->ui_scale, mx = 250.0f * sc, my = 130.0f * sc; // room for the items around the center
    if (vp->Size.x > 2.0f * mx) x = fminf(fmaxf(x, vp->Pos.x + mx), vp->Pos.x + vp->Size.x - mx);
    if (vp->Size.y > 2.0f * my) y = fminf(fmaxf(y, vp->Pos.y + my), vp->Pos.y + vp->Size.y - my);
    pie_open(app, PIE_ANIM, x, y);
    return true;
}

static void anim_pie_sub(App* app, int kind) {
    pie_open(app, kind, app->pie_x, app->pie_y);
    s_pie_tap = true; // the key may still be held: the second pie waits for a click
}

typedef enum AnimPieItem {
    APIE_KEYTYPE = 0, APIE_INTERP, APIE_INSERT, APIE_FLIP, APIE_COPY, APIE_PASTE, APIE_MIRROR_SEL, APIE_HANDLES, APIE_COUNT
} AnimPieItem;

static void anim_pie(App* app) {
    bool pose = app->mode == MODE_POSE;
    bool sel_ok = pose || app->mode == MODE_OBJECT;
    PieEntry e[APIE_COUNT] = {
        { N_("Tipo de key..."), ICON_KEYFRAME, false, false },
        { N_("Interpolação..."), ICON_CURVE_BEZIER, false, false },
        { N_("Inserir key"), ICON_KEYFRAME_FILLED, false, false },
        { N_("Espelhar pose"), ICON_MIRROR_X, false, !pose },
        { N_("Copiar pose"), ICON_DUPLICATE, false, !pose },
        { N_("Colar pose"), ICON_POSE_PASTE, false, !pose },
        { N_("Selecionar o lado oposto"), ICON_SELECT_ON, false, !sel_ok },
        { N_("Tangentes..."), ICON_CURVE, false, false },
    };
    static const char* const ids[APIE_COUNT] = { "block.key_keyframe", "spline.interp", "pie.insert_key", "pie.flip_pose",
                                                 "block.pose_copy", "block.pose_paste", "pie.select_mirror", "spline.handles" };
    for (int i = 0; i < APIE_COUNT; i++) anim_ui_drawn(ids[i], ABAR_PIE);
    int item = pie_run(app, e, APIE_COUNT, action_key(app, KM_ANIM_PIE));
    if (item == -1) return;
    app->pie_open = false;
    if (item < 0) return;
    anim_ui_used(ids[item]);
    switch (item) {
    case APIE_KEYTYPE: anim_pie_sub(app, PIE_ANIM_KEYTYPE); break;
    case APIE_INTERP: anim_pie_sub(app, PIE_ANIM_INTERP); break;
    case APIE_HANDLES: anim_pie_sub(app, PIE_ANIM_HANDLES); break;
    case APIE_INSERT: app_insert_keyframe(app); break;
    case APIE_FLIP: app_pose_flip(app); break;
    case APIE_COPY: app_pose_copy(app); break;
    case APIE_PASTE: app_pose_paste(app, false); break;
    case APIE_MIRROR_SEL:
        if (pose) app_select_mirror(app, false);
        else app_object_select_mirror(app, false);
        break;
    default: break;
    }
}

static void anim_pie_choice(App* app) {
    PieEntry e[8];
    int n = 0, values[8];
    if (app->pie_kind == PIE_ANIM_KEYTYPE) {
        static const char* names[5] = { N_("Keyframe"), N_("Breakdown"), N_("Hold em movimento"), N_("Extremo"), N_("Tremor (jitter)") };
        static const int types[5] = { KEYTYPE_KEYFRAME, KEYTYPE_BREAKDOWN, KEYTYPE_MOVING_HOLD, KEYTYPE_EXTREME, KEYTYPE_JITTER };
        for (int i = 0; i < 5; i++) {
            e[n] = (PieEntry){ names[i], i == 0 ? ICON_KEYFRAME_FILLED : ICON_KEYFRAME, false, false };
            values[n++] = types[i];
        }
    } else if (app->pie_kind == PIE_ANIM_INTERP) {
        static const char* names[3] = { N_("Constante"), N_("Linear"), N_("Bézier") };
        static const int interps[3] = { INTERP_CONSTANT, INTERP_LINEAR, INTERP_BEZIER };
        for (int i = 0; i < 3; i++) {
            e[n] = (PieEntry){ names[i], ICON_CURVE_BEZIER, false, false };
            values[n++] = interps[i];
        }
    } else {
        static const char* names[HANDLE_COUNT] = { N_("Automática travada"), N_("Automática"), N_("Vetor"), N_("Alinhada"),
                                                   N_("Livre"), N_("Plateau") };
        for (int i = 0; i < HANDLE_COUNT && n < 8; i++) {
            e[n] = (PieEntry){ names[i], ICON_CURVE, false, false };
            values[n++] = i;
        }
    }
    int item = pie_run(app, e, n, ImGuiKey_None);
    if (item == -1) return;
    int kind = app->pie_kind;
    app->pie_open = false;
    if (item < 0 || item >= n) return;
    if (kind == PIE_ANIM_KEYTYPE) app_animtl_key_type(app, values[item]);
    else if (kind == PIE_ANIM_INTERP) app_animtl_interp(app, values[item]);
    else app_animtl_handles(app, values[item]);
}

void ui_shading_pie(App* app) {
    if (!app->pie_open) return;
    if (app->pie_kind == PIE_MODES) mode_pie(app);
    else if (app->pie_kind == PIE_ANIM) anim_pie(app);
    else if (app->pie_kind >= PIE_ANIM_KEYTYPE) anim_pie_choice(app);
    else shading_pie(app);
}

// --- Overlays drawn by ImGui ---

int ui_viewport_stats(App* app, ImDrawList* dl, float x, float top, int line, ImU32 col) {
    float lh = igGetTextLineHeight() + 2.0f * app->ui_scale;
    char buf[5][96];
    EditCounts ec;
    if (app_edit_counts(app, &ec)) { // Edit Mode: the edited meshes' selection over their totals, as Blender
        snprintf(buf[0], sizeof buf[0], TR("Vértices    %u / %u"), ec.sel_verts, ec.verts);
        snprintf(buf[1], sizeof buf[1], TR("Arestas     %u / %u"), ec.sel_edges, ec.edges);
        snprintf(buf[2], sizeof buf[2], TR("Faces       %u / %u"), ec.sel_faces, ec.faces);
        snprintf(buf[3], sizeof buf[3], TR("Triângulos  %u"), ec.tris);
        for (int i = 0; i < 4; i++) ImDrawList_AddText_Vec2(dl, V2(x, top + (float)line++ * lh), col, buf[i], NULL);
        return line;
    }
    SceneStats st = scene_stats(&app->scene);
    snprintf(buf[0], sizeof buf[0], TR("Objetos     %d / %d"), st.selected, st.objects);
    snprintf(buf[1], sizeof buf[1], TR("Vértices    %u"), st.verts);
    snprintf(buf[2], sizeof buf[2], TR("Arestas     %u"), st.edges);
    snprintf(buf[3], sizeof buf[3], TR("Faces       %u"), st.faces);
    snprintf(buf[4], sizeof buf[4], TR("Triângulos  %u"), st.tris);
    for (int i = 0; i < 5; i++) ImDrawList_AddText_Vec2(dl, V2(x, top + (float)line++ * lh), col, buf[i], NULL);
    return line;
}

void ui_viewport_origins(App* app, ImDrawList* dl, const OverlayVis* vis) {
    if (!vis->origins && !vis->origins_all) return;
    View3D* v = &app->view;
    Scene* s = &app->scene;
    float sc = app->ui_scale, r = 3.2f * sc;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible) continue;
        if (!(o->selected ? vis->origins : vis->origins_all)) continue;
        if (app->mode == MODE_EDIT && i == app->edit_object) continue;
        float x, y;
        if (!view3d_project(v, object_world_pos(o), &x, &y) || !view3d_contains(v, x, y)) continue;
        ImU32 fill = !o->selected ? COL32(230, 230, 230, 255) : i == s->active ? COL32(255, 170, 64, 255) : COL32(241, 88, 0, 255);
        ImDrawList_AddCircleFilled(dl, V2(x, y), r, fill, 12);
        ImDrawList_AddCircle(dl, V2(x, y), r, COL32(0, 0, 0, 220), 12, 1.0f * sc);
    }
}

// --- The active light's and camera's gizmos ---

typedef struct ObjGizmo {
    int kind;      // 1 light size, 3 camera lens
    float cx, cy;  // the object's center on screen
    float hx, hy;  // the handle (the lens) or the ring's radius in r (the light)
    float r;
    float value;
} ObjGizmo;

static bool light_has_size(const Object* o) { return o->light_type == LIGHT_POINT || o->light_type == LIGHT_SPOT || o->light_type == LIGHT_AREA; }

static bool active_gizmo(App* app, ObjGizmo* g) {
    View3D* v = &app->view;
    Scene* s = &app->scene;
    memset(g, 0, sizeof *g);
    if (app->mode != MODE_OBJECT || s->active < 0 || s->active >= s->object_count || v->modal != MODAL_NONE) return false;
    Object* o = &s->objects[s->active];
    if (!o->visible || !o->selected) return false;
    GizmoVis gv = gizmo_visibility(&v->gz, 0);
    vec3 c = object_world_pos(o);
    if (!view3d_project(v, c, &g->cx, &g->cy)) return false;
    if (o->type == OBJ_LIGHT && gv.light_size && light_has_size(o)) {
        g->kind = 1;
        g->value = o->light_type == LIGHT_AREA ? o->light_size : o->light_radius;
        float world = o->light_type == LIGHT_AREA ? 0.5f * o->light_size : o->light_radius;
        float px = world / fmaxf(view3d_pixel_size(v, c), 1e-9f);
        g->r = fmaxf(px, 14.0f * app->ui_scale); // grabbable even when tiny
        return true;
    }
    if (o->type == OBJ_CAMERA && gv.camera_lens) {
        // the handle: above the camera's frame (the triangle on top of Blender's camera shape)
        mat4 m = object_matrix(o);
        vec3 tip = mat4_mul_point(m, v3(0.0f, 0.85f, -1.0f));
        if (!view3d_project(v, tip, &g->hx, &g->hy)) return false;
        g->kind = 3;
        g->value = o->cam_lens_mm;
        return true;
    }
    return false;
}

static bool gizmo_hot(App* app, const ObjGizmo* g, float mx, float my) {
    float sc = app->ui_scale;
    if (g->kind == 1) {
        float d = sqrtf((mx - g->cx) * (mx - g->cx) + (my - g->cy) * (my - g->cy));
        return fabsf(d - g->r) < 6.0f * sc;
    }
    if (g->kind == 3) return fabsf(mx - g->hx) < 8.0f * sc && fabsf(my - g->hy) < 8.0f * sc;
    return false;
}

bool ui_object_gizmo_click(App* app, float mx, float my) {
    ObjGizmo g;
    if (!active_gizmo(app, &g) || !gizmo_hot(app, &g, mx, my)) return false;
    app->obj_gizmo_drag = g.kind;
    app->obj_gizmo_value0 = g.value;
    app->obj_gizmo_d0 = fmaxf(sqrtf((mx - g.cx) * (mx - g.cx) + (my - g.cy) * (my - g.cy)), 1.0f);
    return true;
}

void ui_object_gizmos(App* app, ImDrawList* dl, bool active) {
    ObjGizmo g;
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale, mx = io->MousePos.x, my = io->MousePos.y;
    Scene* s = &app->scene;
    if (!active_gizmo(app, &g)) {
        app->obj_gizmo_drag = 0;
        return;
    }
    Object* o = &s->objects[s->active];
    if (active && app->obj_gizmo_drag) { // the drag: the value scales with the mouse's distance from the center
        float d = sqrtf((mx - g.cx) * (mx - g.cx) + (my - g.cy) * (my - g.cy));
        float k = d / app->obj_gizmo_d0, value = app->obj_gizmo_value0 * k;
        if (io->KeyCtrl) value = roundf(value * (app->obj_gizmo_drag == 3 ? 1.0f : 10.0f)) / (app->obj_gizmo_drag == 3 ? 1.0f : 10.0f);
        if (app->obj_gizmo_drag == 1) {
            value = fmaxf(value, 0.0f);
            if (o->light_type == LIGHT_AREA) o->light_size = fmaxf(value, 1e-3f);
            else o->light_radius = value;
            snprintf(app->view.header, sizeof app->view.header, TR("Tamanho da luz: %.3f m"), value);
        } else {
            o->cam_lens_mm = fminf(fmaxf(value, 1.0f), 5000.0f);
            snprintf(app->view.header, sizeof app->view.header, TR("Lente: %.1f mm"), o->cam_lens_mm);
        }
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            undo_push(app, app->obj_gizmo_drag == 1 ? N_("Tamanho da luz") : N_("Lente da câmera"));
            app->obj_gizmo_drag = 0;
            app->view.header[0] = '\0';
        } else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
            if (app->obj_gizmo_drag == 1) {
                if (o->light_type == LIGHT_AREA) o->light_size = app->obj_gizmo_value0;
                else o->light_radius = app->obj_gizmo_value0;
            } else {
                o->cam_lens_mm = app->obj_gizmo_value0;
            }
            app->obj_gizmo_drag = 0;
            app->view.header[0] = '\0';
        }
        active_gizmo(app, &g);
    }
    bool hot = app->obj_gizmo_drag || (active && app_view_mouse_free(app) && gizmo_hot(app, &g, mx, my));
    ImU32 col = hot ? COL32(255, 230, 120, 255) : COL32(255, 210, 60, 200);
    if (g.kind == 1) {
        ImDrawList_AddCircle(dl, V2(g.cx, g.cy), g.r, col, 64, (hot ? 2.6f : 1.6f) * sc);
    } else if (g.kind == 3) {
        float r = (hot ? 7.0f : 5.5f) * sc;
        ImVec2_c p[4] = { V2(g.hx, g.hy - r), V2(g.hx + r, g.hy), V2(g.hx, g.hy + r), V2(g.hx - r, g.hy) };
        ImDrawList_AddConvexPolyFilled(dl, p, 4, col);
        ImDrawList_AddLine(dl, V2(g.cx, g.cy), V2(g.hx, g.hy), COL32(255, 210, 60, 90), 1.0f * sc);
    }
    if (hot && active) igSetMouseCursor(ImGuiMouseCursor_ResizeAll);
}
