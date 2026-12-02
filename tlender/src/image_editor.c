// Image Editor (Blender's Image Editor in View mode): shows any image of the scene's list, chosen with the image
// selector in the header (or New / Open). The wheel zooms at the mouse, the middle button pans, Home frames the image
// and Numpad 1 shows it 1:1; the channels menu shows color and alpha (over a checkerboard), color, alpha or one
// channel; the footer gives the size and the pixel under the mouse. N shows the sidebar with the image's settings
// (name, file, color space, users).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "extdata.h"
#include "image_read.h"
#include "imagelib.h"
#include "packfile.h"
#include "platform.h"
#include "ui.h"
#include "viewtex.h"

typedef enum ImgChannels {
    IMV_COLOR_ALPHA = 0, IMV_COLOR, IMV_ALPHA, IMV_RED, IMV_GREEN, IMV_BLUE, IMV_COUNT
} ImgChannels;

typedef struct ImgView {
    int area;
    char path[TL_IMAGE_PATH_LEN]; // the image shown ("" none)
    float cx, cy;                 // image pixel at the canvas center (y up from the bottom)
    float zoom;                   // screen pixels per image pixel; 0: frame on the next draw
    int channels;                 // ImgChannels
    bool viewer;                  // shows the compositor's Viewer (Blender's "Viewer Node" image), not v->path
    SidePanelState side; // the side panel (N)
} ImgView;

#define IMG_MAX_VIEWS 32
static ImgView s_views[IMG_MAX_VIEWS];
static int s_view_count;

// Channel views: an opaque copy of the image per channel mode (the GPU texture is made from it by viewtex).
typedef struct ChannelImage {
    char src[TL_IMAGE_PATH_LEN];
    int src_revision, mode;
    uint64_t used;
    TlImage img;
} ChannelImage;
#define IMG_CHANNEL_CACHE 16 // channel views kept (a UDIM image needs one per tile)
static ChannelImage s_channels[IMG_CHANNEL_CACHE];
static uint64_t s_frame;

static float s_ox, s_oy, s_w, s_h; // canvas of the area being drawn
static int s_open_new_area;         // Image > New was chosen in this area: its dialog opens

static char s_show_path[TL_IMAGE_PATH_LEN]; // image_editor_show_path: what a new editor opens with

static ImgView* view_for(App* app, int area) {
    for (int i = 0; i < s_view_count; i++)
        if (s_views[i].area == area) return &s_views[i];
    int i = s_view_count < IMG_MAX_VIEWS ? s_view_count++ : IMG_MAX_VIEWS - 1;
    ImgView* v = &s_views[i];
    memset(v, 0, sizeof *v);
    v->area = area;
    v->viewer = app->workspace == WS_COMPOSITING; // the Compositing tab's Image Editor shows the Viewer
    // A new editor shows the active object's material image, else the first image of the list (as Blender's opens
    // with the last image used)
    Scene* s = &app->scene;
    const char* p = ui_image_object_image(app, s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL);
    if (!p && s->image_count) p = s->images[0].path;
    if (p) snprintf(v->path, sizeof v->path, "%s", p);
    if (s_show_path[0]) { // opened to show it
        snprintf(v->path, sizeof v->path, "%s", s_show_path);
        v->viewer = false;
        s_show_path[0] = 0;
    }
    return v;
}

void image_editor_show_path(App* app, const char* path) {
    if (!path || !path[0]) return;
    bool shown = false;
    // the Image Editors on screen: this tab's areas and the floating windows
    const Screen* sc = app_screen(app);
    for (int k = 0; sc && k < SCREEN_MAX_NODES; k++) {
        const ScreenNode* n = &sc->n[k];
        if (!n->used || n->split != SPLIT_NONE || n->editor != ED_IMAGE) continue;
        ImgView* v = view_for(app, n->area_id);
        snprintf(v->path, sizeof v->path, "%s", path);
        v->viewer = false;
        shown = true;
    }
    for (int i = 0; i < TL_MAX_FLOATS; i++) {
        if (!app->floats[i].used || app->floats[i].editor != ED_IMAGE) continue;
        ImgView* v = view_for(app, app->floats[i].area_id);
        snprintf(v->path, sizeof v->path, "%s", path);
        v->viewer = false;
        shown = true;
    }
    if (shown) return;
    snprintf(s_show_path, sizeof s_show_path, "%s", path);
    if (app_float_open(app, ED_IMAGE, NULL, NULL) < 0) s_show_path[0] = 0;
}

static const TlImage* shown_image(Scene* s, const ImgView* v) {
    if (v->viewer) return image_cache_get(COMP_VIEWER_IMAGE_KEY);
    return v->path[0] ? imagelib_cache_get(s, imagelib_find(s, v->path)) : NULL;
}

static float to_x(const ImgView* v, float u) { return s_ox + s_w * 0.5f + (u - v->cx) * v->zoom; }
static float to_y(const ImgView* v, float t) { return s_oy + s_h * 0.5f - (t - v->cy) * v->zoom; }
static float to_u(const ImgView* v, float x) { return v->cx + (x - s_ox - s_w * 0.5f) / v->zoom; }
static float to_v(const ImgView* v, float y) { return v->cy - (y - s_oy - s_h * 0.5f) / v->zoom; }

// The canvas extent of an image in image pixels (y up): the image, or a UDIM image's tiles laid out like their UVs,
// each one at the size of the first readable tile (tw x th, as Blender lays them out). False with nothing to show.
static bool image_extent(const TlImage* im, float* tw, float* th, float r[4]) {
    const TlImage* first = image_first_tile(im);
    if (!first || first->width <= 0 || first->height <= 0) return false;
    *tw = (float)first->width;
    *th = (float)first->height;
    r[0] = r[1] = 0.0f;
    r[2] = *tw;
    r[3] = *th;
    for (int i = 0; i < im->tile_count; i++) {
        float x = (float)((im->tile_number[i] - IMAGE_UDIM_FIRST) % 10) * *tw;
        float y = (float)((im->tile_number[i] - IMAGE_UDIM_FIRST) / 10) * *th;
        if (i == 0 || x < r[0]) r[0] = x;
        if (i == 0 || y < r[1]) r[1] = y;
        if (i == 0 || x + *tw > r[2]) r[2] = x + *tw;
        if (i == 0 || y + *th > r[3]) r[3] = y + *th;
    }
    return true;
}

static void frame_image(ImgView* v, const TlImage* im) {
    float tw, th, r[4];
    if (!im || !image_extent(im, &tw, &th, r)) {
        v->cx = v->cy = 0.0f;
        v->zoom = 1.0f;
        return;
    }
    v->cx = 0.5f * (r[0] + r[2]);
    v->cy = 0.5f * (r[1] + r[3]);
    v->zoom = fminf((s_w - 20.0f) / (r[2] - r[0]), (s_h - 20.0f) / (r[3] - r[1]));
    if (v->zoom > 1.0f) v->zoom = floorf(v->zoom); // whole steps, like Blender's View All with Fit
    if (v->zoom <= 0.0f) v->zoom = 1.0f / 64.0f;
}

static void zoom_at(ImgView* v, float factor, float mx, float my) {
    float u = to_u(v, mx), t = to_v(v, my);
    v->zoom = clampf(v->zoom * factor, 1.0f / 64.0f, 256.0f);
    v->cx += u - to_u(v, mx);
    v->cy += t - to_v(v, my);
}

// Opaque image of one channel mode (IMV_COLOR..IMV_BLUE) of src, kept while it is used.
static const TlImage* channel_image(const TlImage* src, int mode) {
    s_frame++;
    ChannelImage* e = NULL;
    for (int i = 0; i < IMG_CHANNEL_CACHE && !e; i++)
        if (s_channels[i].img.texels && s_channels[i].mode == mode && strcmp(s_channels[i].src, src->path) == 0)
            e = &s_channels[i];
    if (e && e->src_revision == src->revision) {
        e->used = s_frame;
        return &e->img;
    }
    if (!e) {
        e = &s_channels[0];
        for (int i = 1; i < IMG_CHANNEL_CACHE; i++)
            if (s_channels[i].used < e->used) e = &s_channels[i];
    }
    size_t n = (size_t)src->width * src->height;
    uint32_t* t = malloc(sizeof *t * n);
    if (!t) return NULL;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = src->texels[i], a = c >> 24, rgb[3];
        for (int k = 0; k < 3; k++) { // straight color
            uint32_t v = (c >> (8 * k)) & 0xFF;
            rgb[k] = a == 255 ? v : (a ? (v * 255 + a / 2) / a : 0);
            if (rgb[k] > 255) rgb[k] = 255;
        }
        uint32_t g = mode == IMV_ALPHA ? a : (mode == IMV_RED ? rgb[0] : (mode == IMV_GREEN ? rgb[1] : rgb[2]));
        t[i] = mode == IMV_COLOR ? (rgb[0] | rgb[1] << 8 | rgb[2] << 16 | 0xFF000000u) : (g | g << 8 | g << 16 | 0xFF000000u);
    }
    int rev = e->img.revision + 1; // a new texture even when the slot changes image
    free(e->img.texels);
    memset(&e->img, 0, sizeof e->img);
    snprintf(e->src, sizeof e->src, "%s", src->path);
    snprintf(e->img.path, sizeof e->img.path, "%.240s#channel%d", src->path, mode);
    e->img.texels = t;
    e->img.width = src->width;
    e->img.height = src->height;
    e->img.revision = rev;
    e->src_revision = src->revision;
    e->mode = mode;
    e->used = s_frame;
    return &e->img;
}

// Header button that opens a popup menu below it (as the UV Editor's).
static bool header_menu(const char* label, const char* popup) {
    igAlignTextToFramePadding();
    bool open = igIsPopupOpen_Str(popup, 0);
    if (igSelectable_Bool(label, open, ImGuiSelectableFlags_NoAutoClosePopups, V2(igCalcTextSize(label, NULL, true, -1).x, 0)))
        igOpenPopup_Str(popup, ImGuiPopupFlags_None);
    ImVec2_c mn = igGetItemRectMin();
    igSetNextWindowPos(V2(mn.x, igGetItemRectMax().y + 2), ImGuiCond_Appearing, V2(0, 0));
    igSameLine(0, 10 * ui_s());
    return igBeginPopup(popup, 0);
}

static void show_index(ImgView* v, App* app, int index) {
    if (index < 0 || index >= app->scene.image_count) return;
    snprintf(v->path, sizeof v->path, "%s", app->scene.images[index].path);
    v->zoom = 0.0f; // frame the new image
}

static void open_image(App* app, ImgView* v) {
    int k = ui_image_open_dialog(app, v->path);
    if (k < 0) return;
    show_index(v, app, k);
    undo_push(app, N_("Abrir imagem"));
}

static void save_as(App* app, ImgView* v) {
    int cur = imagelib_find(&app->scene, v->path);
    if (cur < 0) return;
    char path[TL_IMAGE_PATH_LEN];
    bool tiled = imagelib_is_tiled(&app->scene.images[cur]);
    if (imagelib_is_generated(v->path)) snprintf(path, sizeof path, "%s%s.png", app->scene.images[cur].name, tiled ? ".1001" : "");
    else image_tile_key(v->path, IMAGE_UDIM_FIRST, path, sizeof path); // a UDIM image: its first file
    if (!platform_file_dialog(app->window, true, FILE_KIND_PNG, path, sizeof path)) return;
    char err[160];
    if (tiled) { // every tile, at the chosen name with its number ("pele.1001.png", or "pele.png" -> pele.<UDIM>.png)
        if (!imagelib_save_tiles(&app->scene, cur, path, err, sizeof err)) {
            app_set_status(app, "%s", err);
            return;
        }
        snprintf(v->path, sizeof v->path, "%s", app->scene.images[cur].path);
        undo_push(app, N_("Salvar imagem como"));
        app_set_status(app, TR("Tiles salvos em %s"), v->path);
        return;
    }
    if (!imagelib_save_png(v->path, path, err, sizeof err)) {
        app_set_status(app, "%s", err);
        return;
    }
    // As in Blender, the image now comes from the saved file (a generated one stops being generated).
    image_cache_reload(path);
    if (imagelib_replace(&app->scene, cur, path)) {
        snprintf(v->path, sizeof v->path, "%s", path);
        undo_push(app, N_("Salvar imagem como"));
    }
    app_set_status(app, TR("Imagem salva em %s"), path);
}

static void replace_file(App* app, ImgView* v) {
    int cur = imagelib_find(&app->scene, v->path);
    if (cur < 0) return;
    char path[TL_IMAGE_PATH_LEN];
    snprintf(path, sizeof path, "%s", imagelib_is_generated(v->path) ? "" : v->path);
    if (!platform_file_dialog_ext(app->window, false, TR("Imagens"), image_extensions_filter(), path, sizeof path)) return;
    if (!imagelib_replace(&app->scene, cur, path)) {
        app_set_status(app, TR("Outra imagem da cena já usa esse arquivo"));
        return;
    }
    image_cache_reload(path);
    snprintf(v->path, sizeof v->path, "%s", path);
    undo_push(app, N_("Substituir imagem"));
}

static void image_menu(App* app, ImgView* v, Object* o) {
    Scene* s = &app->scene;
    int cur = imagelib_find(s, v->path);
    if (ui_menu_item(ICON_ADD, TR("Nova..."), KM_IME_NEW, false, true)) {
        ui_image_new_begin();
        s_open_new_area = v->area;
    }
    if (ui_menu_item(ICON_FILE_OPEN, TR("Abrir..."), KM_IME_OPEN, false, true)) open_image(app, v);
    if (ui_menu_item(ICON_LOOP, TR("Recarregar"), KM_IME_RELOAD, false, cur >= 0)) image_cache_reload(v->path);
    if (ui_menu_item(ICON_FILE_OPEN, TR("Substituir..."), -1, false, cur >= 0)) replace_file(app, v);
    if (ui_menu_item(ICON_FILE_SAVE, TR("Salvar como PNG..."), -1, false, cur >= 0)) save_as(app, v);
    { // #159: Blender's Image > Pack / Unpack (the image's file, its tiles for a UDIM image)
        bool packed = cur >= 0 && packfile_is_packed(v->path);
        if (cur >= 0 && !packed && imagelib_is_tiled(&s->images[cur]) && s->images[cur].tile_count) { // its first tile's file
            char tile[TL_IMAGE_PATH_LEN];
            imagelib_tile_source(&s->images[cur], &s->images[cur].tiles[0], tile, sizeof tile);
            packed = tile[0] && packfile_is_packed(tile);
        }
        bool generated = cur >= 0 && s->images[cur].source == IMAGE_SOURCE_GENERATED;
        if (!packed && ui_menu_item(ICON_IMPORT, TR("Empacotar"), -1, false, cur >= 0 && !generated)) {
            if (extdata_pack_one(s, v->path)) {
                app->modified = true;
                app_set_status(app, TR("Imagem empacotada no .tlend (salve para gravá-la)."));
            } else {
                app_set_status(app, "%s", TR("Não foi possível empacotar: o arquivo não existe."));
            }
        }
        if (packed && ui_begin_menu(ICON_EXPORT, TR("Desempacotar"), true)) {
            for (int m = 0; m < UNPACK_MODE_COUNT; m++) {
                bool local = m == UNPACK_USE_LOCAL || m == UNPACK_WRITE_LOCAL;
                if (ui_menu_item(ICON_NONE, TR(extdata_unpack_mode_name((UnpackMode)m)), -1, false, !local || app->filepath[0])) {
                    char err[160] = "", before[TL_IMAGE_PATH_LEN];
                    snprintf(before, sizeof before, "%s", v->path);
                    if (!extdata_unpack_one(s, before, (UnpackMode)m, app->filepath, err, sizeof err))
                        app_set_status(app, "%s", TR(err));
                    int k = imagelib_find(s, before);
                    if (k < 0 && cur < s->image_count) snprintf(v->path, sizeof v->path, "%s", s->images[cur].path); // moved
                    app->modified = true;
                }
            }
            ui_end_menu();
        }
    }
    igSeparator();
    if (ui_menu_item(ICON_MATERIAL, TR("Usar no material do objeto ativo"), -1, false, cur >= 0 && o))
        ui_image_assign_to_object(app, o, cur);
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Excluir imagem"), -1, false, cur >= 0)) {
        imagelib_remove(s, cur);
        v->path[0] = '\0';
        undo_push(app, N_("Excluir imagem"));
    }
    if (ui_menu_item(ICON_TRASH, TR("Excluir imagens sem uso"), -1, false, s->image_count > 0)) {
        int n = imagelib_purge(s);
        app_set_status(app, TR("%d imagens sem uso excluídas"), n);
        if (n) undo_push(app, N_("Excluir imagens sem uso"));
    }
}

// The Add Tile / Fill Tile settings (Blender's image.tile_add / tile_fill): number, count and label to add, and how to
// fill (generated type, color, size).
static struct {
    int number, count;
    char label[IMAGE_TILE_LABEL_LEN];
    bool fill;
    ImageGen gen;
} s_tile;

static void tile_gen_fields(void) {
    ui_prop_label(TR("Tipo gerado"));
    const char* types[IMAGE_GEN_COUNT];
    for (int i = 0; i < IMAGE_GEN_COUNT; i++) types[i] = TR(imagegen_type_name(i));
    igCombo_Str_arr("##ttype", &s_tile.gen.type, types, IMAGE_GEN_COUNT, IMAGE_GEN_COUNT);
    ui_prop_label(TR("Cor"));
    igColorEdit4("##tcolor", s_tile.gen.color, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar);
    ui_prop_label(TR("Largura"));
    igDragInt("##tw", &s_tile.gen.width, 4.0f, 1, IMAGE_GEN_MAX_SIZE, "%d px", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE);
    ui_prop_label(TR("Altura"));
    igDragInt("##th", &s_tile.gen.height, 4.0f, 1, IMAGE_GEN_MAX_SIZE, "%d px", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE);
}

// Defaults of the dialogs from the image: the next free number, the size of the active tile (Blender's tile_fill_init).
static void tile_dialog_init(const SceneImage* si) {
    imagegen_default(&s_tile.gen);
    s_tile.number = imagelib_tile_next_free(si);
    s_tile.count = 1;
    s_tile.label[0] = '\0';
    s_tile.fill = true;
    if (si->active_tile >= 0 && si->active_tile < si->tile_count) {
        const SceneImageTile* t = &si->tiles[si->active_tile];
        char key[TL_IMAGE_PATH_LEN];
        imagelib_tile_source(si, t, key, sizeof key);
        const TlImage* ti = key[0] ? image_cache_get(key) : NULL;
        if (t->generated) s_tile.gen = t->gen;
        if (ti && ti->texels) {
            s_tile.gen.width = ti->width;
            s_tile.gen.height = ti->height;
        }
    }
}

// Blender's UDIM Tiles panel: the tiles (the active one highlighted; a click makes it active), Add / Remove / Fill and
// the active tile's label.
static void udim_panel(App* app, int cur) {
    Scene* s = &app->scene;
    SceneImage* si = &s->images[cur];
    float sc = ui_s(), rowh = igGetFrameHeight();
    float list_h = fminf((float)(si->tile_count ? si->tile_count : 1), 8.0f) * rowh + 4 * sc;
    igBeginChild_Str("##udimtiles", V2(igGetContentRegionAvail().x - rowh - 4 * sc, list_h), ImGuiChildFlags_Borders, 0);
    for (int i = 0; i < si->tile_count; i++) {
        char label[IMAGE_TILE_LABEL_LEN], row[96];
        imagelib_tile_label(&si->tiles[i], label, sizeof label);
        if (si->tiles[i].label[0]) snprintf(row, sizeof row, "%d  %s##t%d", si->tiles[i].number, label, i);
        else snprintf(row, sizeof row, "%s##t%d", label, i);
        if (igSelectable_Bool(row, si->active_tile == i, 0, V2(0, 0))) si->active_tile = i;
        if (si->tiles[i].generated && igIsItemHovered(0)) igSetTooltip("%s", TR("Tile gerado (ainda não salvo)"));
    }
    igEndChild();
    igSameLine(0, 4 * sc);
    igBeginGroup();
    if (ui_icon_button("##tileadd", ICON_ADD, false, TR("Adicionar tile"))) {
        tile_dialog_init(si);
        igOpenPopup_Str("##tileaddpop", ImGuiPopupFlags_None);
    }
    bool can_remove = si->tile_count > 1;
    if (!can_remove) igBeginDisabled(true);
    if (ui_icon_button("##tilerem", ICON_TRASH, false, TR("Remover tile")) &&
        imagelib_tile_remove(s, cur, si->active_tile))
        undo_push(app, N_("Remover tile"));
    if (!can_remove) igEndDisabled();
    igEndGroup();
    si = &s->images[cur];
    if (ui_button(TR("Preencher tile..."), ICON_NONE, igGetContentRegionAvail().x)) {
        tile_dialog_init(si);
        igOpenPopup_Str("##tilefillpop", ImGuiPopupFlags_None);
    }
    if (si->active_tile >= 0 && si->active_tile < si->tile_count) {
        SceneImageTile* t = &si->tiles[si->active_tile];
        ui_prop_label(TR("Número"));
        igText("%d", t->number);
        char label[IMAGE_TILE_LABEL_LEN];
        snprintf(label, sizeof label, "%s", t->label);
        if (ui_prop_text(TR("Rótulo"), label, sizeof label) && strcmp(label, t->label) != 0) {
            imagelib_tile_set_label(s, cur, si->active_tile, label);
            undo_push(app, N_("Rótulo do tile"));
        }
    }
    igSetNextWindowSize(V2(igGetFontSize() * 22.0f, 0.0f), ImGuiCond_Always);
    if (igBeginPopup("##tileaddpop", 0)) {
        igSeparatorText(TR("Adicionar tile"));
        ui_prop_label(TR("Número"));
        igDragInt("##tnum", &s_tile.number, 0.2f, IMAGE_UDIM_FIRST, IMAGE_UDIM_MAX, "%d", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE);
        ui_prop_label(TR("Quantidade"));
        igDragInt("##tcount", &s_tile.count, 0.2f, 1, IMAGE_UDIM_MAX - IMAGE_UDIM_FIRST + 1, "%d", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE);
        ui_prop_label(TR("Rótulo"));
        igInputText("##tlabel", s_tile.label, sizeof s_tile.label, 0, NULL, NULL);
        ui_prop_label(TR("Preencher"));
        igCheckbox("##tfill", &s_tile.fill);
        if (s_tile.fill) tile_gen_fields();
        igSpacing();
        if (ui_button(TR("OK"), ICON_NONE, igGetContentRegionAvail().x)) {
            int made = imagelib_tile_add(s, cur, s_tile.number, s_tile.count, s_tile.label, s_tile.fill, &s_tile.gen);
            if (made > 0) undo_push(app, N_("Adicionar tile"));
            else app_set_status(app, TR("Nenhum tile UDIM foi criado"));
            igCloseCurrentPopup();
        }
        igEndPopup();
    }
    igSetNextWindowSize(V2(igGetFontSize() * 22.0f, 0.0f), ImGuiCond_Always);
    if (igBeginPopup("##tilefillpop", 0)) {
        igSeparatorText(TR("Preencher tile"));
        tile_gen_fields();
        igSpacing();
        if (ui_button(TR("OK"), ICON_NONE, igGetContentRegionAvail().x)) {
            imagelib_tile_fill(s, cur, s->images[cur].active_tile, &s_tile.gen);
            undo_push(app, N_("Preencher tile"));
            igCloseCurrentPopup();
        }
        igEndPopup();
    }
    ui_panel_end();
}

// The side panel's Image tab (ui_sidebar.c draws the panel)
static void sidebar(App* app, ImgView* v, const TlImage* im) {
    Scene* s = &app->scene;
    int cur = imagelib_find(s, v->path);
    if (cur < 0) {
        igTextDisabled("%s", TR("Nenhuma imagem"));
        return;
    }
    SceneImage* si = &s->images[cur];
    if (ui_panel_begin("image", TR("Imagem"), true, NULL)) {
        char name[TL_NAME_LEN];
        snprintf(name, sizeof name, "%s", si->name);
        if (ui_prop_text(TR("Nome"), name, sizeof name) && name[0] && strcmp(name, si->name) != 0) {
            imagelib_rename(s, cur, name);
            undo_push(app, N_("Renomear imagem"));
            si = &s->images[cur];
        }
        ImageGen g;
        bool gen = imagelib_generated_params(si->path, &g), tiled = imagelib_is_tiled(si);
        // Blender's Source: Single Image / Image Sequence / Movie / UDIM Tiles
        if (ui_image_source_combo(app, cur)) {
            snprintf(v->path, sizeof v->path, "%s", s->images[cur].path);
            v->zoom = 0.0f;
            si = &s->images[cur];
            tiled = imagelib_is_tiled(si);
            gen = imagelib_generated_params(si->path, &g);
        }
        ui_prop_label(TR("Conteúdo"));
        igTextUnformatted(gen ? TR("Gerada") : TR("Arquivo"), NULL);
        if (gen && !tiled) {
            ui_prop_label(TR("Tipo gerado"));
            igTextUnformatted(TR(imagegen_type_name(g.type)), NULL);
            ui_prop_label(TR("Tamanho"));
            igText("%d x %d px", g.width, g.height);
            if (g.type == IMAGE_GEN_BLANK) {
                ui_prop_label(TR("Cor"));
                igColorButton("##gencolor", (ImVec4_c){ g.color[0], g.color[1], g.color[2], g.color[3] },
                              ImGuiColorEditFlags_AlphaPreviewHalf, V2(igGetContentRegionAvail().x, 0));
            }
        } else if (!gen) {
            ui_prop_label(TR("Arquivo"));
            igPushTextWrapPos(0.0f);
            igTextUnformatted(si->path, NULL);
            igPopTextWrapPos();
            ui_prop_label("");
            if (ui_button(TR("Substituir..."), ICON_FILE_OPEN, 0.0f)) replace_file(app, v);
            igSameLine(0, 4 * ui_s());
            if (ui_button(TR("Recarregar"), ICON_LOOP, 0.0f)) image_cache_reload(si->path);
        }
        int cs = si->colorspace;
        static const char* const spaces[2] = { "sRGB", "Non-Color" };
        if (ui_prop_combo(TR("Espaço de cor"), &cs, spaces, 2) && cs != si->colorspace) {
            imagelib_set_colorspace(s, cur, cs);
            undo_push(app, N_("Espaço de cor da imagem"));
        }
        ui_prop_label(TR("Usuários"));
        igText("%d", si->users);
        if (im && im->texels) {
            ui_prop_label(TR("Resolução"));
            igText("%d x %d px%s", im->width, im->height, im->has_alpha ? TR(", com alfa") : "");
        } else if (im && !tiled) {
            ui_prop_label(TR("Erro"));
            igPushTextWrapPos(0.0f);
            igTextColored((ImVec4_c){ 1.0f, 0.45f, 0.35f, 1.0f }, "%s", TR(im->error));
            igPopTextWrapPos();
        }
        ui_panel_end();
    }
    if (imagelib_video_kind(&s->images[cur]) != VIDEO_NONE) { // a movie or sequence: the frames its nodes show
        if (ui_panel_begin("frames", TR("Quadros"), true, NULL)) ui_image_frames(app, cur);
        ui_panel_end();
    }
    if (imagelib_is_tiled(&s->images[cur]) && ui_panel_begin("udim", TR("Tiles UDIM"), true, NULL)) udim_panel(app, cur);
}

void image_editor_draw(App* app, float x, float y, float w, float h) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
    float sc = ui_s();
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Editor de imagem"), "image_editor", x, y, w, h, wf | ImGuiWindowFlags_NoTitleBar)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    Scene* s = &app->scene;
    int area = ui_current_area();
    ImgView* v = view_for(app, area);
    if (v->path[0] && imagelib_find(s, v->path) < 0) v->path[0] = '\0'; // deleted (or undone)
    Object* o = app_mode_object(app);
    if (!o && s->active >= 0 && s->active < s->object_count) o = &s->objects[s->active];
    const TlImage* im = shown_image(s, v); // UDIM: the list's tiles

    // Header: menus, the image selector, channels
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    if (header_menu(TR("Exibir"), "img_view_menu")) {
        if (ui_menu_item(ICON_NONE, TR("Enquadrar tudo"), KM_IME_FRAME_ALL, false, im != NULL)) v->zoom = 0.0f;
        static const float zooms[5] = { 8.0f, 4.0f, 2.0f, 1.0f, 0.5f };
        static const char* const zlabels[5] = { "8:1", "4:1", "2:1", "1:1", "1:2" };
        for (int i = 0; i < 5; i++) {
            bool sel = fabsf(v->zoom - zooms[i]) < 1e-4f;
            if (i == 3 ? ui_menu_item(ICON_NONE, zlabels[i], KM_IME_ZOOM_1_1, sel, im != NULL)
                       : ui_menu_item_text(ICON_NONE, zlabels[i], NULL, sel, im != NULL))
                v->zoom = zooms[i];
        }
        igSeparator();
        if (ui_menu_item(ICON_NONE, TR("Painel lateral"), KM_IME_SIDEBAR, v->side.open, true)) v->side.open = !v->side.open;
        igEndPopup();
    }
    if (header_menu(TR("Imagem"), "img_image_menu")) {
        if (ui_menu_item_text(ICON_COMPOSITOR, TR("Visualizador da composição"), NULL, v->viewer, true)) v->viewer = !v->viewer;
        igSeparator();
        image_menu(app, v, o);
        igEndPopup();
    }
    float chan_w = 150 * sc;
    float tpl_w = fmaxf(fminf(igGetContentRegionAvail().x - chan_w - 12 * sc, 360 * sc), 120 * sc);
    int index = -1;
    int ev = UIIMG_NONE;
    if (v->viewer) { // the Viewer: a button back to the images
        if (ui_button(TR("Visualizador"), ICON_COMPOSITOR, tpl_w)) v->viewer = false;
        igSetItemTooltip("%s", TR("O node Visualizador da composição (clique para voltar às imagens)"));
    } else {
        ev = ui_image_template(app, "imgtpl", v->path, tpl_w, true, &index);
    }
    if (ev == UIIMG_CLEARED) {
        v->path[0] = '\0';
    } else if (ev != UIIMG_NONE) {
        show_index(v, app, index);
        if (ev != UIIMG_PICKED) undo_push(app, ui_image_event_label(ev));
    }
    igSameLine(0, 12 * sc);
    static const char* const chans[IMV_COUNT] = { N_("Cor e alfa"), N_("Cor"), N_("Alfa"), N_("Vermelho"), N_("Verde"),
                                                  N_("Azul") };
    igSetNextItemWidth(chan_w);
    if (igBeginCombo("##channels", TR(chans[v->channels]), 0)) {
        for (int i = 0; i < IMV_COUNT; i++)
            if (igSelectable_Bool(TR(chans[i]), v->channels == i, 0, V2(0, 0))) v->channels = i;
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Canais exibidos"));
    if (s_open_new_area == area) { // Image > New (or Alt+N), opened outside the menu's popup
        s_open_new_area = 0;
        igOpenPopup_Str("##imenew", ImGuiPopupFlags_None);
    }
    int made = ui_image_new_popup(app, "##imenew");
    if (made >= 0) {
        show_index(v, app, made);
        undo_push(app, N_("Nova imagem"));
    }
    im = shown_image(s, v);

    ImVec2_c c0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 10 || avail.y < 10) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    float footer = igGetFrameHeight();
    ImVec2_c canvas = V2(avail.x, avail.y - footer); // the side panel (N) floats over it
    igBeginChild_Str("##imgcanvas", canvas, ImGuiChildFlags_None,
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImDrawList* dl = igGetWindowDrawList();
    s_ox = c0.x;
    s_oy = c0.y;
    s_w = canvas.x;
    s_h = canvas.y;
    float tw = 0.0f, th = 0.0f, ext[4];
    bool ok = im && image_extent(im, &tw, &th, ext);
    bool tiled = im && image_key_is_tiled(im->path);
    if (v->zoom <= 0.0f) frame_image(v, ok ? im : NULL);
    float x1 = s_ox + s_w, y1 = s_oy + s_h, mx = io->MousePos.x, my = io->MousePos.y;
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                   mx >= s_ox && mx < x1 && my >= s_oy && my < y1;
    ImDrawList_AddRectFilled(dl, V2(s_ox, s_oy), V2(x1, y1), g_theme.node_bg, 0, 0);
    int px = -1, py = -1;
    const TlImage* under = NULL; // the image (or UDIM tile) under the mouse
    int under_tile = 0;
    if (ok) {
        // One image, or each tile of a UDIM image at its place (u, v in tiles), all at the first tile's size
        int cur = imagelib_find(s, v->path);
        const SceneImage* si = cur >= 0 ? &s->images[cur] : NULL;
        int n = tiled ? im->tile_count : 1;
        for (int i = 0; i < n; i++) {
            const TlImage* t = tiled ? im->tile[i] : im;
            int number = tiled ? im->tile_number[i] : IMAGE_UDIM_FIRST;
            float bx = (float)((number - IMAGE_UDIM_FIRST) % 10) * tw, by = (float)((number - IMAGE_UDIM_FIRST) / 10) * th;
            float ix0 = to_x(v, bx), iy0 = to_y(v, by + th), ix1 = to_x(v, bx + tw), iy1 = to_y(v, by);
            bool readable = t && t->texels && t->width > 0 && t->height > 0;
            if (readable && v->channels == IMV_COLOR_ALPHA) { // checkerboard behind the alpha (screen space, like Blender's)
                float cell = 12.0f * sc;
                float cx0 = fmaxf(ix0, s_ox), cy0 = fmaxf(iy0, s_oy), cx1 = fminf(ix1, x1), cy1 = fminf(iy1, y1);
                if (cx0 < cx1 && cy0 < cy1) {
                    ImDrawList_AddRectFilled(dl, V2(cx0, cy0), V2(cx1, cy1), COL32(102, 102, 102, 255), 0, 0);
                    for (float yy = cy0; yy < cy1; yy += cell)
                        for (float xx = cx0; xx < cx1; xx += cell) {
                            int ci = (int)floorf((xx - ix0) / cell) + (int)floorf((yy - iy0) / cell);
                            if (ci & 1)
                                ImDrawList_AddRectFilled(dl, V2(xx, yy), V2(fminf(xx + cell, cx1), fminf(yy + cell, cy1)),
                                                         COL32(153, 153, 153, 255), 0, 0);
                        }
                }
            }
            const TlImage* shown = !readable ? NULL : (v->channels == IMV_COLOR_ALPHA ? t : channel_image(t, v->channels));
            VkDescriptorSet set = shown ? viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, shown, NULL, NULL) : VK_NULL_HANDLE;
            if (set) {
                ImTextureRef_c ref;
                ref._TexData = NULL;
                ref._TexID = (ImTextureID)(uintptr_t)set;
                // Row 0 of the texture is the image's bottom: flipped on screen.
                ImDrawList_AddImage(dl, ref, V2(ix0, iy0), V2(ix1, iy1), V2(0, 1), V2(1, 0), COL32(255, 255, 255, 255));
            } else if (tiled) { // a tile without pixels (missing file, unfilled tile)
                ImDrawList_AddRectFilled(dl, V2(ix0, iy0), V2(ix1, iy1), COL32(60, 40, 60, 255), 0, 0);
            }
            bool active = tiled && si && si->active_tile == i && si->tile_count == im->tile_count;
            ImDrawList_AddRect(dl, V2(ix0 - 1, iy0 - 1), V2(ix1 + 1, iy1 + 1), active ? COL32(255, 255, 255, 220) : COL32(0, 0, 0, 160),
                               0.0f, active ? 2.0f : 1.0f, 0);
            if (tiled) { // the tile's label (its number when it has none), as Blender draws it
                char label[IMAGE_TILE_LABEL_LEN];
                int k = si ? imagelib_tile_find(si, number) : -1;
                if (k >= 0) imagelib_tile_label(&si->tiles[k], label, sizeof label);
                else snprintf(label, sizeof label, "%d", number);
                ImDrawList_AddText_Vec2(dl, V2(ix0 + 5 * sc, iy0 + 3 * sc), COL32(0, 0, 0, 200), label, NULL);
                ImDrawList_AddText_Vec2(dl, V2(ix0 + 4 * sc, iy0 + 2 * sc), COL32(255, 255, 255, 230), label, NULL);
            }
            if (hovered && readable) {
                float u = (to_u(v, mx) - bx) / tw, t2 = (to_v(v, my) - by) / th; // 0..1 inside the tile
                if (u >= 0 && t2 >= 0 && u < 1 && t2 < 1) {
                    under = t;
                    under_tile = number;
                    px = (int)(u * (float)t->width);
                    py = (int)(t2 * (float)t->height);
                }
            }
        }
    } else {
        const char* msg = v->viewer ? TR("O Visualizador está vazio: ligue um node a ele e renderize (F12)")
                          : !v->path[0] ? TR("Nenhuma imagem: escolha uma na lista do cabeçalho, ou Nova / Abrir.")
                                      : (im ? TR(im->error) : TR("Arquivo não encontrado"));
        ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2(s_ox + (s_w - ts.x) * 0.5f, s_oy + s_h * 0.5f - ts.y), g_theme.text_dim, msg, NULL);
    }

    // Input
    static UiNav2D s_nav;
    float ndx, ndy, nzoom, nax, nay;
    int nav = ui_nav2d(&s_nav, hovered, true, &ndx, &ndy, &nzoom, &nax, &nay);
    if (nav == UI_NAV_PAN) {
        v->cx -= ndx / v->zoom;
        v->cy += ndy / v->zoom;
    } else if (nav == UI_NAV_ZOOM) {
        zoom_at(v, nzoom, nax, nay);
    }
    if (hovered) {
        if (io->MouseWheel != 0.0f) zoom_at(v, powf(1.25f, io->MouseWheel), mx, my);
        bool keys = !io->WantTextInput && !ui_menu_open() && !app->keymap_capturing;
        if (keys) {
            if (input_action(app, KM_IME_FRAME_ALL)) v->zoom = 0.0f;
            if (input_action(app, KM_IME_ZOOM_1_1)) zoom_at(v, 1.0f / v->zoom, s_ox + s_w * 0.5f, s_oy + s_h * 0.5f);
            if (input_action(app, KM_IME_SIDEBAR)) v->side.open = !v->side.open;
            if (input_action(app, KM_IME_RELOAD) && v->path[0]) image_cache_reload(v->path);
            if (input_action(app, KM_IME_OPEN)) open_image(app, v);
            if (input_action(app, KM_IME_NEW)) {
                ui_image_new_begin();
                s_open_new_area = v->area;
            }
        }
    }
    igEndChild();
    {
        const UiSidebarTab tabs[1] = { { 0, TR("Imagem") } };
        if (ui_sidebar_begin("img_side", &v->side, c0.x, c0.y, c0.x + canvas.x, c0.y + canvas.y, tabs, 1, KM_IME_SIDEBAR))
            sidebar(app, v, im);
        ui_sidebar_end();
    }

    // Footer: size, zoom and the pixel under the mouse (x from the left, y from the bottom, as in Blender)
    igSetCursorScreenPos(V2(c0.x, c0.y + canvas.y));
    igAlignTextToFramePadding();
    if (ok) {
        char info[256];
        int n = tiled ? snprintf(info, sizeof info, TR("UDIM: %d tiles   %.0f%%"), im->tile_count, v->zoom * 100.0f)
                      : snprintf(info, sizeof info, "%d x %d   %.0f%%", im->width, im->height, v->zoom * 100.0f);
        if (tiled && under && n > 0 && n < (int)sizeof info) // the tile under the mouse and its size
            n += snprintf(info + n, sizeof info - (size_t)n, TR("   Tile %d: %d x %d"), under_tile, under->width, under->height);
        if (px >= 0 && under && n > 0 && n < (int)sizeof info) {
            uint32_t c = under->texels[(size_t)py * under->width + px], a = c >> 24, rgb[3];
            for (int k = 0; k < 3; k++) {
                uint32_t vv = (c >> (8 * k)) & 0xFF;
                rgb[k] = a == 255 ? vv : (a ? (vv * 255 + a / 2) / a : 0);
                if (rgb[k] > 255) rgb[k] = 255;
            }
            snprintf(info + n, sizeof info - (size_t)n, "   X: %d  Y: %d   R: %.3f  G: %.3f  B: %.3f  A: %.3f", px, py,
                     rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f, a / 255.0f);
            igTextUnformatted(info, NULL);
            igSameLine(0, 8 * sc);
            igColorButton("##pix", (ImVec4_c){ rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f, a / 255.0f },
                          ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_NoTooltip,
                          V2(igGetFrameHeight() * 1.5f, igGetFrameHeight() * 0.8f));
        } else {
            igTextUnformatted(info, NULL);
        }
    }
    ui_area_end();
    igPopStyleVar(1);
}
