// Movies, image sequences and reference images in the UI: the image's Source and frames (Blender's Image Texture
// panel: Frames, Start Frame, Offset, Cyclic, Auto Refresh), Add > Image > Reference / Background, the image empty's
// panel and the camera's Background Images.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_video.h"
#include "imagelib.h"
#include "refimage.h"
#include "ui.h"
#include "video_in.h"

// --- Add > Image ---

static void add_image(App* app, bool background) {
    char path[TL_IMAGE_PATH_LEN];
    if (!app_video_open_dialog(app, path, sizeof path)) return;
    app_add_image_empty(app, path, background);
}

void ui_video_add_menu(App* app) {
    if (ui_menu_item(ICON_EDITOR_IMAGE, TR("Referência..."), -1, false, true)) add_image(app, false);
    ui_tooltip(TR("Um plano com uma imagem ou vídeo no mundo, alinhado à vista: referência para modelar e animar"), -1);
    if (ui_menu_item(ICON_EDITOR_IMAGE, TR("Fundo..."), -1, false, true)) add_image(app, true);
    ui_tooltip(TR("Uma imagem ou vídeo atrás de tudo, visto nas vistas ortográficas alinhadas a ela"), -1);
}

void ui_video_add_search(App* app, UiSearch* sr) {
    char text[160];
    snprintf(text, sizeof text, "%s %s %s", TR("Referência"), TR("Imagem"), TR("Vídeo"));
    if (ui_search_match(text, sr->query) && ui_search_item(sr, ICON_EDITOR_IMAGE, TR("Referência..."), TR("Imagem"))) {
        igCloseCurrentPopup();
        add_image(app, false);
    }
    snprintf(text, sizeof text, "%s %s %s", TR("Fundo"), TR("Imagem"), TR("Vídeo"));
    if (ui_search_match(text, sr->query) && ui_search_item(sr, ICON_EDITOR_IMAGE, TR("Fundo..."), TR("Imagem"))) {
        igCloseCurrentPopup();
        add_image(app, true);
    }
}

// --- The frames of a movie or sequence (an ImageUser) ---

static void video_info_line(const VideoInfo* in) {
    if (!in) return;
    ui_prop_label("");
    if (in->kind == VIDEO_NONE) {
        igPushTextWrapPos(0.0f);
        igTextColored((ImVec4_c){ 1.0f, 0.45f, 0.35f, 1.0f }, "%s", in->error[0] ? in->error : TR("Não foi possível abrir."));
        igPopTextWrapPos();
    } else if (in->kind == VIDEO_MOVIE) {
        igTextDisabled(TR("%d x %d, %.3g qps, %d quadros (%s, %s)"), in->width, in->height, in->fps, in->frame_count,
                       in->codec[0] ? in->codec : "?", in->backend);
    } else {
        igTextDisabled(TR("%d x %d, arquivos %d a %d (%d encontrados)"), in->width, in->height, in->first, in->last,
                       in->file_count);
    }
}

// Blender's Frames / Start Frame / Offset / Cyclic / Auto Refresh. True when something changed (the caller's undo
// follows ui_prop_edited through *edited).
bool ui_image_user(App* app, ImageUser* u, const char* path, int kind, bool* edited) {
    bool changed = false;
    *edited = false;
    const VideoInfo* in = kind != VIDEO_NONE ? video_info(path, kind) : NULL;
    video_info_line(in);
    changed |= ui_prop_int(TR("Quadros"), &u->frames, 0.2f, 0, 1048574, "%d");
    *edited |= ui_prop_edited();
    if (in && in->kind != VIDEO_NONE) {
        ui_prop_label("");
        if (ui_button(kind == VIDEO_MOVIE ? TR("Igualar ao vídeo") : TR("Igualar à sequência"), ICON_LOOP, 0.0f)) {
            ImageUser d;
            image_user_for_video(&d, in);
            u->frames = d.frames;
            if (kind == VIDEO_SEQUENCE) u->offset = d.offset;
            changed = *edited = true;
        }
        ui_tooltip(TR("Os quadros do arquivo (o Match Movie Length do Blender)"), -1);
    }
    changed |= ui_prop_int(TR("Quadro inicial"), &u->start, 0.2f, -1048574, 1048574, "%d");
    *edited |= ui_prop_edited();
    changed |= ui_prop_int(TR("Deslocamento"), &u->offset, 0.2f, -1048574, 1048574, "%d");
    *edited |= ui_prop_edited();
    changed |= ui_prop_check(TR("Ciclar"), &u->cyclic);
    *edited |= ui_prop_edited();
    changed |= ui_prop_check(TR("Atualizar sozinho"), &u->auto_refresh);
    *edited |= ui_prop_edited();
    ui_tooltip(TR("Segue a linha do tempo (o Auto Refresh do Blender)"), -1);
    int n = image_user_frame(u, app->scene.frame_current);
    ui_prop_label(TR("Quadro mostrado"));
    igText("%d", n);
    (void)app;
    return changed;
}

// Source of an image of the list (Blender's: Single Image, Image Sequence, Movie, UDIM Tiles). True when it changed
// (the path may have changed: a UDIM's token).
bool ui_image_source_combo(App* app, int index) {
    Scene* s = &app->scene;
    if (index < 0 || index >= s->image_count) return false;
    SceneImage* si = &s->images[index];
    if (imagelib_source(si) == IMAGE_SOURCE_GENERATED) return false;
    static const int ORDER[4] = { IMAGE_SOURCE_FILE, IMAGE_SOURCE_SEQUENCE, IMAGE_SOURCE_MOVIE, IMAGE_SOURCE_TILED };
    const char* items[4];
    int cur = 0;
    for (int i = 0; i < 4; i++) {
        items[i] = TR(imagelib_source_name(ORDER[i]));
        if (ORDER[i] == imagelib_source(si)) cur = i;
    }
    int pick = cur;
    if (!ui_prop_combo(TR("Origem"), &pick, items, 4) || pick == cur) return false;
    if (!imagelib_set_source(s, index, ORDER[pick])) {
        app_set_status(app, ORDER[pick] == IMAGE_SOURCE_TILED ? TR("O nome do arquivo não tem número de tile (ex.: nome.1001.png)")
                                                              : TR("O arquivo não pode ter essa origem (uma sequência precisa de um número no nome)"));
        return false;
    }
    undo_push(app, N_("Origem da imagem"));
    return true;
}

// The frames panel of an animated image of the list (the Image Texture nodes using it).
void ui_image_frames(App* app, int index) {
    Scene* s = &app->scene;
    if (index < 0 || index >= s->image_count) return;
    SceneImage* si = &s->images[index];
    int kind = imagelib_video_kind(si);
    if (kind == VIDEO_NONE) return;
    bool edited;
    if (ui_image_user(app, &si->user, si->path, kind, &edited) && edited) undo_push(app, N_("Quadros da imagem"));
}

// --- References ---

static const char* const DEPTH_EMPTY[3] = { N_("Padrão"), N_("Na frente"), N_("Atrás") };
static const char* const SIDE_EMPTY[3] = { N_("Dos dois lados"), N_("Frente"), N_("Verso") };
static const char* const FRAME_METHODS[3] = { N_("Esticar"), N_("Encaixar"), N_("Cortar") };

static bool flag_check(const char* label, RefImage* r, int flag, bool invert) {
    bool v = ((r->flags & flag) != 0) != invert;
    if (!ui_prop_check(label, &v)) return false;
    if (v != invert) r->flags |= (uint16_t)flag;
    else r->flags &= (uint16_t)~flag;
    return true;
}

// The image of a reference: the selector of the image list (Open takes movies and sequences).
static bool ref_image_row(App* app, Object* o, int slot) {
    RefImage* r = &o->ref[slot];
    int index = -1;
    ui_prop_label(TR("Imagem"));
    int ev = ui_image_template(app, "refimg", r->path, -1.0f, true, &index);
    if (ev == UIIMG_NONE) return false;
    if (ev == UIIMG_CLEARED || index < 0) scene_ref_set_image(&app->scene, o, slot, "");
    else scene_ref_set_image(&app->scene, o, slot, app->scene.images[index].path);
    imagelib_sync(&app->scene);
    undo_push(app, ui_image_event_label(ev));
    return true;
}

static void ref_frames(App* app, Object* o, int slot) {
    RefImage* r = &o->ref[slot];
    int kind = scene_ref_kind(&app->scene, r->path);
    if (kind == VIDEO_NONE) return;
    bool edited;
    if (ui_image_user(app, &r->user, r->path, kind, &edited) && edited) undo_push(app, N_("Quadros da referência"));
}

void ui_image_empty_panel(App* app, Object* o) {
    if (o->type != OBJ_EMPTY) return;
    int disp = o->empty_display == EMPTY_DISPLAY_IMAGE ? 1 : 0;
    const char* modes[2] = { TR("Eixos simples"), TR("Imagem") };
    if (ui_prop_combo(TR("Exibir como"), &disp, modes, 2)) {
        o->empty_display = (uint8_t)(disp ? EMPTY_DISPLAY_IMAGE : EMPTY_DISPLAY_AXES);
        if (disp && o->ref[0].scale <= 0.0f) refimage_default_empty(&o->ref[0], false);
        undo_push(app, N_("Exibição do empty"));
    }
    if (!object_is_image_empty(o)) return;
    RefImage* r = &o->ref[0];
    ref_image_row(app, o, 0);
    bool e = false;
    ui_prop_float(TR("Deslocamento X"), &r->offset[0], 0.01f, -1e4f, 1e4f, "%.3f");
    e |= ui_prop_edited();
    ui_prop_float(TR("Y"), &r->offset[1], 0.01f, -1e4f, 1e4f, "%.3f");
    e |= ui_prop_edited();
    int depth = r->depth < 3 ? r->depth : 0;
    const char* depths[3] = { TR(DEPTH_EMPTY[0]), TR(DEPTH_EMPTY[1]), TR(DEPTH_EMPTY[2]) };
    if (ui_prop_combo(TR("Profundidade"), &depth, depths, 3)) r->depth = (uint8_t)depth, e = true;
    int side = r->side < 3 ? r->side : 0;
    const char* sides[3] = { TR(SIDE_EMPTY[0]), TR(SIDE_EMPTY[1]), TR(SIDE_EMPTY[2]) };
    if (ui_prop_combo(TR("Lado"), &side, sides, 3)) r->side = (uint8_t)side, e = true;
    e |= flag_check(TR("Ortográfica"), r, REF_HIDE_ORTHO, true);
    e |= flag_check(TR("Perspectiva"), r, REF_HIDE_PERSP, true);
    e |= flag_check(TR("Só alinhada ao eixo"), r, REF_AXIS_ALIGNED, false);
    e |= flag_check(TR("Usar opacidade"), r, REF_USE_ALPHA, false);
    if (r->flags & REF_USE_ALPHA) {
        ui_prop_slider_float(TR("Opacidade"), &r->alpha, 0.0f, 1.0f, "%.3f");
        e |= ui_prop_edited();
    }
    if (e) undo_push(app, N_("Imagem de referência"));
    ref_frames(app, o, 0);
}

void ui_camera_bg_panel(App* app, Object* o) {
    if (o->type != OBJ_CAMERA) return;
    bool show = o->show_ref_images;
    if (!ui_panel_begin("cambg", TR("Imagens de fundo"), false, &show)) {
        if (show != o->show_ref_images) o->show_ref_images = show, undo_push(app, N_("Imagens de fundo"));
        ui_panel_end();
        return;
    }
    if (show != o->show_ref_images) o->show_ref_images = show, undo_push(app, N_("Imagens de fundo"));
    if (ui_button(TR("Adicionar imagem"), ICON_ADD, -1.0f)) app_camera_bg_add(app, (int)(o - app->scene.objects), NULL);
    ui_tooltip(TR("Uma imagem ou vídeo vista por trás (ou na frente) da cena pela câmera (Numpad 0)"), -1);
    for (int k = 0; k < TL_REF_IMAGES; k++) {
        RefImage* r = &o->ref[k];
        if (!(r->flags & REF_USED)) continue;
        igPushID_Int(k);
        char label[64];
        snprintf(label, sizeof label, "%s %d", TR("Fundo"), k + 1);
        bool on = (r->flags & REF_SHOW) != 0;
        if (ui_panel_begin("bg", r->path[0] ? imagelib_display_name(&app->scene, r->path) : label, true, &on)) {
            ref_image_row(app, o, k);
            bool e = false;
            ui_prop_slider_float(TR("Opacidade"), &r->alpha, 0.0f, 1.0f, "%.3f");
            e |= ui_prop_edited();
            int depth = r->depth == 1 ? 1 : 0;
            const char* depths[2] = { TR("Atrás"), TR("Na frente") };
            if (ui_prop_combo(TR("Profundidade"), &depth, depths, 2)) r->depth = (uint8_t)depth, e = true;
            bool und = (r->flags & REF_UNDISTORT) != 0, rnd = (r->flags & REF_RENDERED) != 0;
            if (ui_prop_check(TR("Sem distorção"), &und))
                r->flags = (uint16_t)(und ? r->flags | REF_UNDISTORT : r->flags & ~REF_UNDISTORT), e = true;
            ui_tooltip(TR("Mostra o vídeo sem a distorção da lente do clipe de mesmo arquivo (a lente do motion tracking), "
                          "como a câmera da cena o vê"),
                       -1);
            if (ui_prop_check(TR("No renderizado"), &rnd))
                r->flags = (uint16_t)(rnd ? r->flags | REF_RENDERED : r->flags & ~REF_RENDERED), e = true;
            ui_tooltip(TR("Também na vista Renderizada pela câmera, atrás do render onde só há shadow catchers ou nada, "
                          "nítido na resolução da vista"),
                       -1);
            int fm = r->frame_method < 3 ? r->frame_method : 0;
            const char* methods[3] = { TR(FRAME_METHODS[0]), TR(FRAME_METHODS[1]), TR(FRAME_METHODS[2]) };
            if (ui_prop_combo(TR("Ajuste ao quadro"), &fm, methods, 3)) r->frame_method = (uint8_t)fm, e = true;
            ui_prop_float(TR("Deslocamento X"), &r->offset[0], 0.005f, -100.0f, 100.0f, "%.3f");
            e |= ui_prop_edited();
            ui_prop_float(TR("Y"), &r->offset[1], 0.005f, -100.0f, 100.0f, "%.3f");
            e |= ui_prop_edited();
            float deg = r->rotation * 57.2957795f;
            if (ui_prop_float(TR("Rotação"), &deg, 0.5f, -36000.0f, 36000.0f, "%.1f°")) r->rotation = deg / 57.2957795f;
            e |= ui_prop_edited();
            ui_prop_float(TR("Escala"), &r->scale, 0.005f, 0.0f, 100.0f, "%.3f");
            e |= ui_prop_edited();
            e |= flag_check(TR("Espelhar X"), r, REF_FLIP_X, false);
            e |= flag_check(TR("Espelhar Y"), r, REF_FLIP_Y, false);
            if (e) undo_push(app, N_("Imagem de fundo"));
            ref_frames(app, o, k);
            ui_prop_label("");
            if (ui_button(TR("Remover"), ICON_CLOSE, 0.0f)) {
                camera_ref_remove(o, k);
                undo_push(app, N_("Remover imagem de fundo"));
                ui_panel_end();
                igPopID();
                break;
            }
        }
        if (on != ((r->flags & REF_SHOW) != 0)) {
            r->flags ^= REF_SHOW;
            undo_push(app, N_("Imagem de fundo"));
        }
        ui_panel_end();
        igPopID();
    }
    if (o->show_ref_images && !app->view.camera_view) igTextDisabled("%s", TR("Vistas pela câmera (Numpad 0)."));
    ui_panel_end();
}
