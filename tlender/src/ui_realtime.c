// Render properties of the Real-Time engine (rt_engine.h): lighting, the viewport's resolution, the final render's
// frames, post processing, and what the last Rendered viewport measured.
#include <stdio.h>
#include <string.h>

#include "rt_engine.h"
#include "ui.h"

static void prop_label(const char* text) {
    igAlignTextToFramePadding();
    igTextUnformatted(text, NULL);
    igSameLine(igGetFontSize() * 7.5f, -1.0f);
    igSetNextItemWidth(-1.0f);
}

static void undo_after_edit(App* app, const char* label) {
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, label);
}

static void check(App* app, const char* label, int* v, const char* tip) {
    bool b = *v != 0;
    if (igCheckbox(TR(label), &b)) {
        *v = b;
        undo_push(app, label);
    }
    if (tip) igSetItemTooltip("%s", TR(tip));
}

void ui_realtime_panel(App* app) {
    RtSettings* t = &app->scene.render.rt;
    igSeparatorText(TR("Tempo real"));
    if (!app->gpu_dev_ok)
        igTextColored(V4(1.0f, 0.6f, 0.3f, 1.0f), "%s", TR("Precisa de uma GPU com ray tracing (VK_KHR_ray_query)."));
    else igTextDisabled("%s", app->gpu_dev.name);
    RtStats st;
    if (app_realtime_stats(app, &st)) {
        if (st.compiling)
            igTextColored(V4(0.95f, 0.75f, 0.35f, 1.0f), "%s",
                          TR(st.fallback ? "Compilando o shader com nodes: os materiais aparecem simplificados" : "Compilando o shader..."));
        igTextDisabled(TR("Viewport: %.1f ms de GPU, %d x %d, %u triângulos em %u clusters"), st.gpu_ms, st.internal_w,
                       st.internal_h, st.triangles, st.clusters);
        igTextDisabled(TR("Cena dinâmica: %d objetos com nível próprio, %d luzes; última mudança: %s (%.2f ms)"), st.levels,
                       st.active_lamps,
                       st.sync.rebuilt ? TR("convertida de novo")
                       : st.sync.deformed ? TR("deformações na GPU")
                       : st.sync.moved ? TR("objetos movidos")
                       : st.sync.lights ? TR("luzes")
                       : st.sync.added || st.sync.removed ? TR("objetos adicionados ou removidos")
                                                         : TR("nada"),
                       st.sync.ms);
        if (st.megalights) igTextDisabled("%s", TR("MegaLights: luz direta por ReSTIR"));
        if (st.lod_objects > 0)
            igTextDisabled(TR("Nanite: %d objetos com níveis (+%u triângulos, %.0f ms); %u triângulos desenhados"), st.lod_objects,
                           st.lod_triangles, st.lod_ms, st.drawn_triangles);
        else
            igTextDisabled(TR("Triângulos desenhados: %u em %u clusters"), st.drawn_triangles, st.drawn_clusters);
        if (st.vt.images > 0)
            igTextDisabled(TR("Texturas virtuais: %d imagens, %u de %u tiles na GPU (%.0f MB de %.0f MB), %u faltando"),
                           st.vt.images, st.vt.resident, st.vt.tiles, (double)st.vt.pool_bytes / 1048576.0,
                           (double)st.vt.full_bytes / 1048576.0, st.vt.missing);
    }

    igSeparatorText(TR("Iluminação"));
    check(app, N_("Iluminação global"), &t->gi,
          N_("Luz indireta: um salto traçado por pixel e o cache de radiância no espaço do mundo (como o Lumen). Desligada: o mundo como luz ambiente."));
    check(app, N_("Sombras por ray tracing"), &t->shadows, N_("Sombras de todas as luzes com raios (desligado: luzes sem sombra)"));
    check(app, N_("Denoiser em tempo real"), &t->denoise, N_("Acúmulo temporal e filtro espacial (à-trous) dos sinais com ruído"));
    prop_label(TR("Saltos especulares"));
    ui_slider_int("##rtspec", &t->spec_bounces, 1, 16, "%d");
    undo_after_edit(app, N_("Saltos especulares"));
    igSetItemTooltip("%s", TR("Quantos vidros e espelhos um caminho atravessa antes de usar o cache"));
    prop_label(TR("Rugosidade dos reflexos"));
    ui_slider_float("##rtrough", &t->trace_roughness, 0.0f, 1.0f, "%.2f");
    undo_after_edit(app, N_("Rugosidade dos reflexos"));
    igSetItemTooltip("%s", TR("Lobos até esta rugosidade continuam o caminho (reflexos nítidos); acima, o cache responde"));
    prop_label(TR("Célula do cache"));
    igDragFloat("##rtcell", &t->cache_cell, 0.25f, 2.0f, 128.0f, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
    undo_after_edit(app, N_("Célula do cache"));
    igSetItemTooltip("%s", TR("Tamanho das células do cache de radiância na tela"));
    check(app, N_("Traços por tela"), &t->screen_traces,
          N_("O primeiro salto difuso usa a imagem do quadro anterior onde acerta algo visível nela (como os screen traces do Lumen): luz de todos os saltos, mais barata"));
    prop_label(TR("MegaLights"));
    {
        const char* modes[3] = { TR("Desligado"), TR("Automático"), TR("Sempre") };
        int m = t->megalights < 0 || t->megalights > 2 ? 1 : t->megalights;
        if (igCombo_Str_arr("##rtml", &m, modes, 3, -1)) {
            t->megalights = m;
            undo_push(app, N_("MegaLights"));
        }
        igSetItemTooltip("%s", TR("Luz direta por ReSTIR: candidatas pela potência e pela grade de luzes, reuso no tempo e entre vizinhos, uma sombra por pixel. Automático: a partir de 9 luzes."));
    }
    if (t->megalights) {
        prop_label(TR("Candidatas"));
        ui_slider_int("##rtmlc", &t->ml_candidates, 1, 32, "%d");
        undo_after_edit(app, N_("Candidatas do MegaLights"));
        igSetItemTooltip("%s", TR("Luzes sorteadas por pixel e quadro antes do reuso"));
    }
    check(app, N_("Texturas virtuais"), &t->vt,
          N_("Imagens grandes ficam na RAM e só os tiles que a câmera vê vão para um pool na GPU"));
    if (t->vt) {
        prop_label(TR("Pool"));
        igDragInt("##rtvtpool", &t->vt_pool_mb, 4.0f, 4, 8192, "%d MB", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE);
        undo_after_edit(app, N_("Pool das texturas virtuais"));
        igSetItemTooltip("%s", TR("Memória da GPU para os tiles das texturas virtuais"));
    }

    igSeparatorText(TR("Resolução e amostras"));
    prop_label(TR("Resolução da viewport"));
    ui_slider_int("##rtpct", &t->screen_percentage, 0, 100, t->screen_percentage > 0 ? "%d%%" : TR("Automática"));
    undo_after_edit(app, N_("Resolução da viewport"));
    igSetItemTooltip("%s", TR("Resolução interna de shading; o TSR reconstrói a da tela. 0: automática (mantém ~60 FPS)."));
    // A fixed resolution that the GPU can't keep up with (relatório #88: 100% and the camera close to a character, whose
    // pixels each trace their light): the way out, with a button
    RtStats rs;
    if (t->screen_percentage > 0 && app_realtime_stats(app, &rs) && rs.gpu_ms > 16.7) {
        igTextColored(V4(0.95f, 0.75f, 0.35f, 1.0f), TR("A GPU leva %.0f ms por quadro nesta resolução fixa."), rs.gpu_ms);
        igSameLine(0, -1);
        if (ui_button(TR("Usar Automática"), ICON_NONE, 0)) {
            t->screen_percentage = 0;
            undo_push(app, N_("Resolução da viewport"));
        }
        igSetItemTooltip("%s", TR("A Automática baixa a resolução interna quando a cena pesa (perto de um personagem, por exemplo) e volta a subir depois"));
    }
    check(app, N_("Indireta em todo pixel"), &t->indirect_full,
          N_("Na viewport, um caminho indireto por pixel (padrão: um por bloco de 2x2, que se alterna)"));
    prop_label(TR("Quadros do render final"));
    igDragInt("##rtframes", &t->final_frames, 1.0f, 1, 4096, "%d", ImGuiSliderFlags_AlwaysClamp);
    undo_after_edit(app, N_("Quadros do render final"));
    igSetItemTooltip("%s", TR("Quadros acumulados pelo F12 e por quadro do Ctrl+F12 (mais: menos ruído e melhor antialiasing)"));
    prop_label(TR("Tempo do render final"));
    ui_slider_float("##rtftime", &t->final_time, 0.0f, 30.0f, t->final_time > 0.0f ? "%.1f s" : TR("Sem limite"));
    undo_after_edit(app, N_("Tempo do render final"));
    igSetItemTooltip("%s", TR("O F12 e cada quadro do Ctrl+F12 param de acumular neste tempo (pelo menos 8 quadros, a luz indireta por blocos de 2x2 como na viewport). 0: todos os quadros."));
    prop_label(TR("Resolução do render final"));
    ui_slider_int("##rtfpct", &t->final_percent, 25, 100, "%d%%");
    undo_after_edit(app, N_("Resolução do render final"));
    igSetItemTooltip("%s", TR("O F12 sombreia nesta porcentagem e o TSR reconstrói a resolução inteira dos quadros com jitter (menos: mais rápido)"));
    igTextDisabled("%s", TR("O render final usa sempre a malha inteira e as imagens inteiras (sem níveis de detalhe nem texturas virtuais)."));

    igSeparatorText(TR("Geometria (Nanite)"));
    check(app, N_("Níveis de detalhe dos clusters"), &t->nanite,
          N_("Malhas grandes ganham versões simplificadas por grupos de clusters: longe da câmera a vista desenha menos triângulos, sem buracos entre os níveis (o Nanite da Unreal). Vale também para malhas com armature."));
    if (t->nanite) {
        prop_label(TR("Erro na tela"));
        ui_slider_float("##rtnerr", &t->nanite_error, 0.1f, 8.0f, "%.2f px");
        undo_after_edit(app, N_("Erro na tela"));
        igSetItemTooltip("%s", TR("Quanto a superfície simplificada pode se afastar da original, em pixels da resolução interna (menos: mais detalhe e mais triângulos)"));
    }

    ui_realtime_volumetrics(app); // volumes, fog froxels, depth of field, motion blur (ui_volumetrics.c)

    igSeparatorText(TR("Pós-processamento"));
    check(app, N_("Bloom"), &t->bloom, NULL);
    if (t->bloom) {
        prop_label(TR("Intensidade"));
        ui_next_limits(UI_SOFT_MAX); // past 1 too (Unreal's goes to 8)
        ui_slider_float("##rtbloom", &t->bloom_intensity, 0.0f, 1.0f, "%.3f");
        undo_after_edit(app, N_("Intensidade do bloom"));
    }
    check(app, N_("Exposição automática"), &t->auto_exposure, N_("Adapta a exposição ao brilho médio da imagem"));
    if (t->auto_exposure) {
        prop_label(TR("Velocidade"));
        ui_slider_float("##rtexps", &t->exposure_speed, 0.0f, 1.0f, "%.2f");
        undo_after_edit(app, N_("Velocidade da exposição"));
    }
    if (igButton(TR("Restaurar padrões"), V2(-1, 0))) {
        rt_settings_default(t);
        undo_push(app, N_("Restaurar padrões do tempo real"));
    }
}
