// Output properties (Blender's Output tab: format, frame range, output path, file format and its options, video),
// Color Management (view transform, look, exposure, gamma) and the render window's Save As dialog.
#include <stdio.h>
#include <string.h>

#include "cryptomatte.h"
#include "render_layers.h"
#include "colormgmt.h"
#include "imageout.h"
#include "platform.h"
#include "render.h"
#include "ui.h"
#include "videoout.h"
#include "app_audio.h"

static void prop_label(const char* text) {
    igAlignTextToFramePadding();
    igTextUnformatted(text, NULL);
    igSameLine(igGetFontSize() * 7.5f, -1.0f);
    igSetNextItemWidth(-1.0f);
}

static void undo_after_edit(App* app, const char* label) {
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, label);
}

static const char* const VIEW_LABELS[VIEW_COUNT] = { N_("Padrão"), "Filmic", "AgX", "Khronos PBR Neutral", N_("Bruto"),
                                                     "Filmic Log", N_("Cor falsa"), "ACES 1.3", "ACES 2.0" };

// View transform, look (the ones of the view), exposure and gamma. compact: one row (the render window).
void ui_color_management(App* app, RenderSettings* r, bool compact) {
    float sc = app->ui_scale;
    if (!compact) prop_label(TR("Transformação"));
    else igSetNextItemWidth(150 * sc);
    if (igBeginCombo(compact ? "##vt_window" : "##vt", TR(VIEW_LABELS[r->view_transform >= 0 && r->view_transform < VIEW_COUNT ? r->view_transform : 0]), 0)) {
        for (int i = 0; i < VIEW_COUNT; i++)
            if (igSelectable_Bool(TR(VIEW_LABELS[i]), r->view_transform == i, 0, V2(0, 0))) {
                r->view_transform = i;
                if (!cm_view_has_look(i, r->look)) r->look = LOOK_NONE;
                undo_push(app, N_("Transformação de vista"));
            }
        igEndCombo();
    }
    if (!compact) ui_tooltip(TR("A transformação da imagem renderizada para a tela (o AgX é o padrão do Blender 4+)"), -1);
    if (compact) igSameLine(0.0f, -1.0f);
    if (!compact) prop_label(TR("Look"));
    else igSetNextItemWidth(170 * sc);
    if (igBeginCombo(compact ? "##look_window" : "##look", TR(cm_look_label(r->view_transform, r->look)), 0)) {
        for (int i = 0; i < LOOK_COUNT; i++) {
            if (!cm_view_has_look(r->view_transform, i)) continue;
            if (igSelectable_Bool(TR(cm_look_label(r->view_transform, i)), r->look == i, 0, V2(0, 0))) {
                r->look = i;
                undo_push(app, N_("Look"));
            }
        }
        igEndCombo();
    }
    if (compact) {
        igSameLine(0.0f, -1.0f);
        igSetNextItemWidth(160 * sc);
        ui_slider_float(TR("Exposição##window"), &r->exposure, -10.0f, 10.0f, "%.2f");
        undo_after_edit(app, N_("Exposição"));
        igSameLine(0.0f, -1.0f);
        igSetNextItemWidth(120 * sc);
        ui_slider_float(TR("Gama##window"), &r->gamma, 0.0f, 5.0f, "%.2f");
        undo_after_edit(app, N_("Gama"));
        return;
    }
    prop_label(TR("Exposição"));
    ui_slider_float("##exposure", &r->exposure, -10.0f, 10.0f, "%.2f");
    undo_after_edit(app, N_("Exposição"));
    prop_label(TR("Gama"));
    ui_slider_float("##gamma", &r->gamma, 0.0f, 5.0f, "%.2f");
    undo_after_edit(app, N_("Gama"));
}

// Buttons in a row, one per choice (Blender's expanded enums: BW / RGB / RGBA, 8 / 16).
static bool choice_row(const char* id, int* v, const int* values, const char* const* labels, int n) {
    bool changed = false;
    igPushID_Str(id);
    float w = (igGetContentRegionAvail().x - 2.0f * (n - 1)) / (float)n;
    for (int i = 0; i < n; i++) {
        if (i) igSameLine(0.0f, 2.0f);
        bool on = *v == values[i];
        if (on) igPushStyleColor_U32(ImGuiCol_Button, g_theme.sel);
        if (igButton(labels[i], V2(w, 0))) {
            changed = *v != values[i];
            *v = values[i];
        }
        if (on) igPopStyleColor(1);
    }
    igPopID();
    return changed;
}

// The label of the button that switches to the video this system records (render_set_video picks MP4 or AVI)
static const char* video_button_label(const OutputSettings* o, bool unavailable) {
    OutputSettings t = *o;
    render_set_video(&t, video_platform(), video_ffmpeg_path()[0] != 0);
    if (t.video_container == VID_AVI) return unavailable ? TR("Usar AVI") : TR("Gravar um vídeo AVI");
    return unavailable ? TR("Usar MP4") : TR("Gravar um vídeo MP4");
}

// File format and its options (the Output tab and the Save As dialog). True when something changed.
bool ui_image_format_settings(App* app, OutputSettings* o, bool allow_video) {
    bool changed = false;
    prop_label(TR("Formato do arquivo"));
    if (igBeginCombo("##imf", TR(imf_label(o->file_format)), 0)) {
        for (int f = 0; f < IMF_COUNT; f++) {
            if (imf_is_video(f) && !allow_video) continue;
            if (imf_is_video(f)) igSeparatorText(TR("Filme"));
            if (igSelectable_Bool(TR(imf_label(f)), o->file_format == f, 0, V2(0, 0)) && o->file_format != f) {
                o->file_format = f;
                if (imf_has_color_mode(f, IMC_RGBA) && !imf_has_color_mode(f, o->color_mode)) o->color_mode = IMC_RGBA;
                o->color_depth = imf_default_depth(f);
                output_settings_validate(o);
                changed = true;
            }
        }
        igEndCombo();
    }
    int f = o->file_format;
    if (!imf_is_video(f)) {
        static const int MODES[3] = { IMC_BW, IMC_RGB, IMC_RGBA };
        const char* mlab[3] = { TR("BW"), TR("RGB"), TR("RGBA") };
        int mv[3], n = 0;
        const char* ml[3];
        for (int i = 0; i < 3; i++)
            if (imf_has_color_mode(f, MODES[i])) {
                mv[n] = MODES[i];
                ml[n++] = mlab[i];
            }
        prop_label(TR("Cor"));
        changed |= choice_row("##cmode", &o->color_mode, mv, ml, n);
        static const int DEPTHS[5] = { 8, 10, 12, 16, 32 };
        int dv[5], dn = 0;
        const char* dl[5];
        bool exr = f == IMF_OPEN_EXR || f == IMF_OPEN_EXR_MULTILAYER;
        for (int i = 0; i < 5; i++)
            if (imf_has_depth(f, DEPTHS[i])) {
                dv[dn] = DEPTHS[i];
                dl[dn++] = exr ? (DEPTHS[i] == 16 ? TR("Float (meia)") : TR("Float (completa)"))
                               : DEPTHS[i] == 8 ? "8" : DEPTHS[i] == 10 ? "10" : DEPTHS[i] == 12 ? "12"
                                 : DEPTHS[i] == 16 ? "16" : "32";
            }
        if (dn > 1) {
            prop_label(TR("Profundidade de cor"));
            changed |= choice_row("##cdepth", &o->color_depth, dv, dl, dn);
        }
    }
    switch (f) {
    case IMF_PNG:
        prop_label(TR("Compressão"));
        ui_next_limits(UI_HARD_RANGE); // a percentage
        changed |= ui_slider_int("##pngc", &o->compression, 0, 100, "%d%%");
        break;
    case IMF_JPEG:
    case IMF_WEBP:
    case IMF_JPEG2000:
        prop_label(TR("Qualidade"));
        ui_next_limits(UI_HARD_RANGE); // a percentage
        changed |= ui_slider_int("##qual", &o->quality, 0, 100, "%d%%");
        if (f == IMF_WEBP) ui_tooltip(TR("Qualidade 100: sem perdas (WebP lossless)"), -1);
        if (f == IMF_JPEG2000) {
            static const int CV[2] = { JP2_JP2, JP2_J2K };
            const char* cl[2] = { "JP2", "J2K" };
            prop_label(TR("Codec"));
            changed |= choice_row("##jp2c", &o->jpeg2k_codec, CV, cl, 2);
        }
        break;
    case IMF_OPEN_EXR:
    case IMF_OPEN_EXR_MULTILAYER: {
        const char* codecs[EXR_CODEC_COUNT] = { TR("Nenhum"), "RLE", "ZIPS", "ZIP", "PIZ" };
        prop_label(TR("Codec"));
        changed |= igCombo_Str_arr("##exrc", &o->exr_codec, codecs, EXR_CODEC_COUNT, -1);
        break;
    }
    case IMF_TIFF: {
        const char* codecs[TIFF_CODEC_COUNT] = { TR("Nenhuma"), "Deflate", "LZW", "Pack Bits" };
        prop_label(TR("Compressão"));
        changed |= igCombo_Str_arr("##tiffc", &o->tiff_codec, codecs, TIFF_CODEC_COUNT, -1);
        break;
    }
    case IMF_DPX:
    case IMF_CINEON:
        if (f == IMF_DPX) {
            prop_label("");
            changed |= igCheckbox(TR("Log"), &o->cineon_log);
        }
        if (f == IMF_CINEON || o->cineon_log) {
            prop_label(TR("Preto"));
            changed |= igDragInt("##cinb", &o->cineon_black, 1.0f, 0, 1024, "%d", 0);
            prop_label(TR("Branco"));
            changed |= igDragInt("##cinw", &o->cineon_white, 1.0f, 0, 1024, "%d", 0);
            prop_label(TR("Gama"));
            changed |= igDragFloat("##cing", &o->cineon_gamma, 0.01f, 0.0f, 10.0f, "%.3f", 0);
        }
        break;
    case IMF_FFMPEG: {
        prop_label(TR("Contêiner"));
        if (igBeginCombo("##vcont", TR(video_container_label(o->video_container)), 0)) {
            for (int c = 0; c < VID_CONTAINER_COUNT; c++)
                if (igSelectable_Bool(TR(video_container_label(c)), o->video_container == c, 0, V2(0, 0))) {
                    o->video_container = c;
                    if (!video_codec_in_container(c, o->video_codec))
                        for (int k = 0; k < VCODEC_COUNT; k++)
                            if (video_codec_in_container(c, k)) {
                                o->video_codec = k;
                                break;
                            }
                    changed = true;
                }
            igEndCombo();
        }
        prop_label(TR("Codec de vídeo"));
        if (igBeginCombo("##vcodec", TR(video_codec_label(o->video_codec)), 0)) {
            for (int k = 0; k < VCODEC_COUNT; k++) {
                if (!video_codec_in_container(o->video_container, k)) continue;
                const char* why = NULL;
                VideoBackend be = video_backend(o->video_container, k, &why);
                char label[128];
                const char* missing = video_platform() == VPLAT_ANDROID ? TR(" (não grava no Android)") : TR(" (precisa do ffmpeg)");
                snprintf(label, sizeof label, "%s%s", TR(video_codec_label(k)), be == VBACK_NONE ? missing : "");
                if (igSelectable_Bool(label, o->video_codec == k, 0, V2(0, 0))) {
                    o->video_codec = k;
                    changed = true;
                }
            }
            igEndCombo();
        }
        bool lossless_codec = o->video_codec == VCODEC_PNG || o->video_codec == VCODEC_FFV1 ||
                              o->video_codec == VCODEC_HUFFYUV || o->video_codec == VCODEC_QTRLE ||
                              o->video_codec == VCODEC_RAW;
        if (!lossless_codec) {
            const char* q[VQ_COUNT];
            for (int i = 0; i < VQ_COUNT; i++) q[i] = TR(video_quality_label(i));
            prop_label(TR("Qualidade"));
            changed |= igCombo_Str_arr("##vq", &o->video_quality, q, VQ_COUNT, -1);
            if (o->video_quality == VQ_NONE) {
                prop_label(TR("Taxa de bits"));
                changed |= igDragInt("##vbr", &o->video_bitrate, 50.0f, 100, 200000, "%d kb/s", 0);
            }
            const char* sp[3] = { TR("Melhor"), TR("Bom"), TR("Tempo real") };
            prop_label(TR("Velocidade"));
            changed |= igCombo_Str_arr("##vspeed", &o->video_speed, sp, 3, -1);
            prop_label(TR("Intervalo de keyframes"));
            changed |= igDragInt("##vgop", &o->video_gop, 0.2f, 1, 500, "%d", 0);
        }
        const char* why = NULL;
        VideoBackend be = video_backend(o->video_container, o->video_codec, &why);
        if (be == VBACK_NONE) {
            igPushStyleColor_Vec4(ImGuiCol_Text, V4(0.95f, 0.55f, 0.35f, 1.0f));
            igTextWrapped("%s", TR(why));
            igPopStyleColor(1);
            if (igButton(video_button_label(o, true), V2(0, 0))) {
                render_set_video(o, video_platform(), video_ffmpeg_path()[0] != 0);
                changed = true;
            }
        } else if (be == VBACK_MF) igTextDisabled(TR("Gravado pelo Media Foundation do Windows"));
        else if (be == VBACK_AVI) igTextDisabled(TR("Gravado pelo próprio Tlender (AVI)"));
        else igTextDisabled(TR("Gravado pelo ffmpeg: %s"), video_ffmpeg_path());
        // Blender's Encoding > Audio: the sequencer's sound as the movie's track
        igSeparatorText(TR("Áudio"));
        prop_label(TR("Codec de áudio"));
        if (igBeginCombo("##acodec", TR(audio_codec_label(o->audio_codec)), 0)) {
            for (int k = 0; k < ACODEC_COUNT; k++)
                if (igSelectable_Bool(TR(audio_codec_label(k)), o->audio_codec == k, 0, V2(0, 0))) {
                    o->audio_codec = k;
                    changed = true;
                }
            igEndCombo();
        }
        if (o->audio_codec != ACODEC_NONE) {
            prop_label(TR("Canais"));
            int ch = o->audio_channels == 1 ? 0 : 1;
            const char* chs[2] = { TR("Mono"), TR("Estéreo") };
            if (igCombo_Str_arr("##ach", &ch, chs, 2, -1)) {
                o->audio_channels = ch ? 2 : 1;
                changed = true;
            }
            prop_label(TR("Taxa de amostragem"));
            changed |= igDragInt("##arate", &o->audio_mixrate, 100.0f, 8000, 192000, "%d Hz", 0);
            if (o->audio_codec != ACODEC_PCM && o->audio_codec != ACODEC_FLAC) {
                prop_label(TR("Taxa de bits"));
                changed |= igDragInt("##abr", &o->audio_bitrate, 1.0f, 32, 384, "%d kb/s", 0);
            }
            int used = video_audio_codec_used(o);
            if (used == ACODEC_NONE) igTextColored(V4(0.95f, 0.55f, 0.35f, 1.0f), "%s", TR("Esse formato não leva áudio aqui"));
            else if (used != o->audio_codec || video_audio_rate_used(o) != o->audio_mixrate)
                igTextDisabled(TR("Gravado como %s a %d Hz (o que esse contêiner e o gravador aceitam)"), TR(audio_codec_label(used)),
                               video_audio_rate_used(o));
            igTextDisabled("%s", app_audio_has_sound(app) ? TR("O som das strips do sequenciador vai junto")
                                                         : TR("A cena não tem sons: o vídeo sai sem áudio"));
        }
        break;
    }
    default: break;
    }
    if (imf_is_float(f)) igTextDisabled(TR("Valores lineares da cena (sem a transformação de vista)"));
    (void)app;
    return changed;
}

void ui_render_plan(App* app) {
    OutputSettings* o = &app->scene.render.out;
    char dir[TL_PATH_MAX], text[EASY_PATH_MAX + 256];
    app_output_base_dir(app, dir, sizeof dir);
    RenderPlan plan;
    render_plan(&app->scene, dir, &plan);
    render_plan_text(&app->scene, &plan, text, sizeof text);
    igTextWrapped("%s", text);
#ifdef __ANDROID__
    igTextWrapped("%s", TR("Fica na pasta interna do app. Ao terminar um vídeo, use Salvar uma cópia na janela de renderização."));
#endif
    const char* why = NULL;
    bool unavailable = plan.video && video_backend(o->video_container, o->video_codec, &why) == VBACK_NONE;
    if (unavailable) {
        igPushStyleColor_Vec4(ImGuiCol_Text, V4(0.95f, 0.55f, 0.35f, 1.0f));
        igTextWrapped("%s", TR(why));
        igPopStyleColor(1);
    }
    if ((!plan.video || unavailable) && igButton(video_button_label(o, unavailable), V2(0, 0))) {
        render_set_video(o, video_platform(), video_ffmpeg_path()[0] != 0);
        undo_push(app, N_("Saída"));
    }
}

void ui_output_tab(App* app) {
    Scene* s = &app->scene;
    RenderSettings* r = &s->render;
    igSeparatorText(TR("Formato"));
    prop_label(TR("Resolução X"));
    igDragInt("##oresx", &r->res_x, 4.0f, 4, 16384, "%d px", 0);
    undo_after_edit(app, N_("Resolução"));
    prop_label(TR("Resolução Y"));
    igDragInt("##oresy", &r->res_y, 4.0f, 4, 16384, "%d px", 0);
    undo_after_edit(app, N_("Resolução"));
    prop_label("%");
    ui_slider_int("##opct", &r->res_percent, 1, 100, "%d%%");
    undo_after_edit(app, N_("Resolução"));
    prop_label(TR("Taxa de quadros"));
    igDragFloat("##ofps", &s->fps, 0.1f, 1.0f, 240.0f, "%.3g fps", 0);
    undo_after_edit(app, N_("Taxa de quadros"));

    igSeparatorText(TR("Intervalo de quadros"));
    prop_label(TR("Início"));
    igDragInt("##ofs", &s->frame_start, 1.0f, -100000, s->frame_end, "%d", 0);
    undo_after_edit(app, N_("Intervalo de quadros"));
    prop_label(TR("Fim"));
    igDragInt("##ofe", &s->frame_end, 1.0f, s->frame_start, 1000000, "%d", 0);
    undo_after_edit(app, N_("Intervalo de quadros"));

    // Blender's Post Processing: the render (F12, Ctrl+F12) goes through the compositing nodes (the Compositing tab)
    igSeparatorText(TR("Pós-processamento"));
    prop_label("");
    if (igCheckbox(TR("Composição"), &s->use_compositing)) undo_push(app, N_("Usar composição"));
    ui_tooltip(TR("O render (F12 e Ctrl+F12) passa pelos nodes de composição"), -1);
    if (s->use_compositing && !s->comp_tree) {
        prop_label("");
        if (ui_button(TR("Usar nodes"), ICON_COMPOSITOR, 0)) app_comp_new_tree(app);
        ui_tooltip(TR("Criar a árvore de composição (aba Compositing)"), -1);
    }
    prop_label("");
    if (igCheckbox(TR("Sequenciador"), &s->use_sequencer)) undo_push(app, N_("Usar o sequenciador"));
    ui_tooltip(TR("Com strips de imagem no Sequenciador, o render (F12 e Ctrl+F12) é o da edição de vídeo"), -1);
    ui_shots_panel(app); // P4: the cut list and the episode's render queue (ui_shots.c)
    ui_takes_panel(app); // I37: the takes (ui_takes.c)

    igSeparatorText(TR("Saída"));
    OutputSettings* o = &r->out;
    prop_label(TR("Caminho"));
    float bw = igGetFrameHeight() * 1.6f;
    igSetNextItemWidth(igGetContentRegionAvail().x - bw - 4.0f);
    igInputText("##opath", o->filepath, sizeof o->filepath, 0, NULL, NULL);
    undo_after_edit(app, N_("Caminho de saída"));
    ui_tooltip(TR("// = a pasta do arquivo .tlend; cada # é um dígito do número do quadro"), -1);
    igSameLine(0.0f, 4.0f);
    if (igButton("...##obrowse", V2(bw, 0))) {
        // Blender's output path browser picks the folder (the frames are written in it); the file prefix stays. The
        // dialog starts in the nearest folder that exists ("//render/" only exists after the first render).
        char dir[TL_PATH_MAX], path[TL_PATH_MAX];
        app_output_base_dir(app, dir, sizeof dir);
        output_frame_path(o, dir, s->frame_start, path, sizeof path);
        if (platform_folder_dialog(app->window, TR("Pasta de saída"), path, sizeof path)) {
            char np[sizeof o->filepath];
            output_path_with_folder(o->filepath, path, app->filepath[0] ? dir : NULL, np, sizeof np);
            snprintf(o->filepath, sizeof o->filepath, "%s", np);
            undo_push(app, N_("Caminho de saída"));
            app_set_status(app, TR("Caminho de saída: %s"), o->filepath);
        }
    }
    ui_tooltip(TR("Escolher a pasta onde os quadros e vídeos são gravados"), -1);
    prop_label("");
    if (igCheckbox(TR("Extensões de arquivo"), &o->use_file_extension)) undo_push(app, N_("Saída"));
    prop_label("");
    if (igCheckbox(TR("Sobrescrever"), &o->use_overwrite)) undo_push(app, N_("Saída"));
    ui_tooltip(TR("Desligado: quadros cujo arquivo já existe são pulados na animação"), -1);
    if (ui_image_format_settings(app, o, true)) undo_push(app, N_("Formato de saída"));
    { // the Volume pass (S36): for the compositor's Render Layers and the multilayer EXR
        ViewLayers* pvl = s->view_layers;
        bool vol = pvl && pvl->pass_volume;
        prop_label("");
        if (igCheckbox(TR("Passe de volume"), &vol) && (pvl = view_layers_ensure(s)) != NULL) {
            pvl->pass_volume = vol;
            undo_push(app, N_("Passe de volume"));
        }
        ui_tooltip(TR("Guarda à parte o que a fumaça, o fogo e a névoa emitem e espalham, vistos da câmera: sai na saída Volume do node Camadas de render e no EXR multicamada, para refazer a cor ou a força do efeito na composição sem renderizar de novo"), -1);
    }
    if (o->file_format == IMF_OPEN_EXR || o->file_format == IMF_OPEN_EXR_MULTILAYER) { // Deep EXR (P5): a file beside each EXR
        ViewLayers* dvl = s->view_layers;
        bool deep = dvl && dvl->deep_exr;
        prop_label("");
        if (igCheckbox(TR("Deep EXR"), &deep) && (dvl = view_layers_ensure(s)) != NULL) {
            dvl->deep_exr = deep;
            undo_push(app, N_("Deep EXR"));
        }
        ui_tooltip(TR("Grava ao lado de cada EXR um arquivo _deep.exr com várias amostras de profundidade por pixel, para juntar renders por profundidade na composição"), -1);
    }
    if (o->file_format == IMF_OPEN_EXR_MULTILAYER) { // Cryptomatte (M5b): the ID passes of the multilayer EXR
        ViewLayers* vl = s->view_layers;
        int bits = vl ? vl->crypto : 0;
        igSeparatorText("Cryptomatte");
        bool changed = false;
        for (int k = 0; k < CRYPTO_KIND_COUNT; k++) {
            bool on = (bits >> k) & 1;
            if (k) igSameLine(0, -1);
            igPushID_Int(700 + k);
            if (igCheckbox(TR(crypto_kind_label(k)), &on)) {
                bits = on ? bits | (1 << k) : bits & ~(1 << k);
                changed = true;
            }
            igPopID();
        }
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Grava no EXR multicamada os passes de ID por objeto, material e asset (o objeto pai de todos), para separar mattes na composição"));
        if (changed && (vl = view_layers_ensure(s)) != NULL) {
            vl->crypto = (uint8_t)bits;
            if (vl->crypto_levels < 2) vl->crypto_levels = 6;
            undo_push(app, N_("Cryptomatte"));
        }
        if (bits && vl) {
            prop_label(TR("Níveis"));
            igSetNextItemWidth(-1);
            igSliderInt("##cryptolv", &vl->crypto_levels, 2, 10, "%d", 0);
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Cryptomatte"));
            ui_tooltip(TR("Quantos objetos diferentes cada pixel guarda (6 basta para quase toda cena)"), -1);
        }
    }
    char dir[TL_PATH_MAX], first[TL_PATH_MAX];
    app_output_base_dir(app, dir, sizeof dir);
    if (imf_is_video(o->file_format))
        output_movie_path(o, dir, s->frame_start, s->frame_end, video_extension(o->video_container), first, sizeof first);
    else
        output_frame_path(o, dir, s->frame_start, first, sizeof first);
    igSpacing();
    igTextDisabled(TR("Ctrl+F12 grava em:"));
    igTextWrapped("%s", first);
}

// --- Image > Save As ---------------------------------------------------------------------------------------------------
static struct {
    bool init;
    OutputSettings fmt;
    char path[TL_PATH_MAX];
    char err[256];
} s_save;

static void save_path_extension(void) {
    const char* ext = imf_extension(s_save.fmt.file_format, &s_save.fmt);
    char* dot = strrchr(s_save.path, '.');
    char* sep = strrchr(s_save.path, '\\');
    char* sep2 = strrchr(s_save.path, '/');
    if (sep2 > sep) sep = sep2;
    if (dot && (!sep || dot > sep)) *dot = '\0';
    size_t n = strlen(s_save.path);
    snprintf(s_save.path + n, sizeof s_save.path - n, "%s", ext);
}

void ui_render_save_window(App* app) {
    if (!app->render_save_open) {
        s_save.init = false;
        return;
    }
    if (!s_save.init) {
        s_save.init = true;
        s_save.fmt = app->scene.render.out;
        if (imf_is_video(s_save.fmt.file_format)) output_settings_default(&s_save.fmt);
        if (app->render_path[0]) {
            snprintf(s_save.path, sizeof s_save.path, "%s", app->render_path);
        } else {
            char dir[TL_PATH_MAX];
            app_output_base_dir(app, dir, sizeof dir);
            snprintf(s_save.path, sizeof s_save.path, "%s\\render", dir);
        }
        save_path_extension();
        s_save.err[0] = '\0';
        igOpenPopup_Str(TR_ID("Salvar imagem"), 0);
    }
    float sc = app->ui_scale;
    igSetNextWindowSize(V2(460 * sc, 0), ImGuiCond_Appearing);
    bool open = true;
    if (igBeginPopupModal(TR_ID("Salvar imagem"), &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ui_image_format_settings(app, &s_save.fmt, false)) save_path_extension();
        igSpacing();
        prop_label(TR("Arquivo"));
        float bw = igGetFrameHeight() * 1.6f;
        igSetNextItemWidth(igGetContentRegionAvail().x - bw - 4.0f);
        igInputText("##savepath", s_save.path, sizeof s_save.path, 0, NULL, NULL);
        igSameLine(0.0f, 4.0f);
        if (igButton("...##savebrowse", V2(bw, 0))) {
            const char* ext = imf_extension(s_save.fmt.file_format, &s_save.fmt);
            platform_file_dialog_ext(app->window, true, TR(imf_label(s_save.fmt.file_format)), ext + 1, s_save.path,
                                     sizeof s_save.path);
        }
        if (s_save.err[0]) igTextColored(V4(0.95f, 0.45f, 0.35f, 1.0f), "%s", s_save.err);
        igSpacing();
        if (ui_button(TR("Salvar"), ICON_FILE_SAVE, 120 * sc)) {
            if (app_render_save_to(app, s_save.path, &s_save.fmt)) {
                app->render_save_open = false;
                igCloseCurrentPopup();
            } else {
                snprintf(s_save.err, sizeof s_save.err, "%s", app->status);
            }
        }
        igSameLine(0.0f, -1.0f);
        if (ui_button(TR("Cancelar"), ICON_NONE, 120 * sc) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
            app->render_save_open = false;
            igCloseCurrentPopup();
        }
        igEndPopup();
    }
    if (!open) app->render_save_open = false;
}
