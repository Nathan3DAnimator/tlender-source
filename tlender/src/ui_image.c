// The image selector (Blender's template_ID for images) used by the Image Texture node, the Image Editor and the UV
// Editor: a button with a down arrow that lists the scene's images (search, thumbnails, size, users), the image's
// name (editable: renames the image), New (Blender's New Image dialog), Open (file dialog) and X (unlink).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "image_read.h"
#include "packfile.h"
#include "imagelib.h"
#include "platform.h"
#include "texgraph.h"
#include "ui.h"
#include "viewtex.h"

static char s_query[64];
static ImGuiID s_edit_id;           // the name field being edited
static char s_edit[TL_NAME_LEN];
static ImageGen s_new;              // New Image dialog
static char s_new_name[TL_NAME_LEN];
static bool s_new_alpha = true;
static bool s_new_tiled;            // New Image > Tiled (a UDIM image)

const char* ui_image_event_label(int ev) {
    switch (ev) {
    case UIIMG_PICKED: return N_("Escolher imagem");
    case UIIMG_NEW: return N_("Nova imagem");
    case UIIMG_OPENED: return N_("Abrir imagem");
    case UIIMG_CLEARED: return N_("Desligar imagem");
    default: return "";
    }
}

int ui_image_open_dialog(App* app, const char* start) {
    char path[TL_IMAGE_PATH_LEN];
    snprintf(path, sizeof path, "%s", start && !imagelib_is_generated(start) ? start : "");
    if (!platform_file_dialog_ext(app->window, false, TR("Imagens e vídeos"), image_video_extensions_filter(), path, sizeof path))
        return -1;
    int i = imagelib_open_media(&app->scene, path, IMAGE_COLORSPACE_SRGB); // UDIM tiles, a movie, a numbered sequence
    if (i >= 0 && imagelib_video_kind(&app->scene.images[i]) == VIDEO_NONE) image_cache_reload(app->scene.images[i].path); // read again
    return i;
}

// Thumbnail of an image fitted in a square (dark background, the image's aspect kept).
static void thumbnail(App* app, ImDrawList* dl, const char* path, float x, float y, float size) {
    ImDrawList_AddRectFilled(dl, V2(x, y), V2(x + size, y + size), COL32(30, 30, 30, 255), 2.0f, 0);
    if (!igIsRectVisible_Vec2(V2(x, y), V2(x + size, y + size))) return; // only the rows on screen load their image
    int w = 0, h = 0; // a UDIM image shows its first tile
    const TlImage* shown = image_first_tile(image_cache_get(path));
    VkDescriptorSet set = shown ? viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, shown, &w, &h) : VK_NULL_HANDLE;
    if (!set || w <= 0 || h <= 0) {
        icon_draw_centered(dl, ICON_WARNING, x, y, x + size, y + size, icon_size(), COL32(230, 90, 70, 255));
        return;
    }
    float sw = size, sh = size;
    if (w > h) sh = size * (float)h / (float)w;
    else sw = size * (float)w / (float)h;
    float ox = x + (size - sw) * 0.5f, oy = y + (size - sh) * 0.5f;
    ImTextureRef_c ref;
    ref._TexData = NULL;
    ref._TexID = (ImTextureID)(uintptr_t)set;
    ImDrawList_AddImage(dl, ref, V2(ox, oy), V2(ox + sw, oy + sh), V2(0, 1), V2(1, 0), COL32(255, 255, 255, 255));
}

int ui_image_browse(App* app, const char* current) {
    Scene* s = &app->scene;
    imagelib_sync(s);
    float sc = ui_s();
    if (igIsWindowAppearing()) {
        s_query[0] = '\0';
        igSetKeyboardFocusHere(0);
    }
    igSetNextItemWidth(fmaxf(igGetFontSize() * 18.0f, igGetContentRegionAvail().x));
    bool enter = igInputTextWithHint("##imgsearch", TR("Buscar imagens"), s_query, sizeof s_query,
                                     ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL);
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) igCloseCurrentPopup();
    int picked = -1, first = -1, shown = 0;
    float row = igGetFrameHeight() * 2.0f, thumb = row - 4.0f * sc;
    for (int i = 0; i < s->image_count; i++)
        if (ui_search_match(s->images[i].name, s_query)) shown++;
    // The Texture Graphs' outputs not in the list yet: picking one adds its live image (texgraph.h), no export needed
    int graph_rows = 0;
    for (int g = 0; g < texgraph_count(s); g++) {
        const TexGraph* tg = &s->tex_graphs->items[g];
        for (int n = 0; tg->tree && n < tg->tree->node_count; n++) {
            if (tg->tree->nodes[n].type != TEXG_NODE_OUTPUT) continue;
            char id[128], key[TL_IMAGE_PATH_LEN], label[TL_NAME_LEN];
            texgraph_output_id(tg->tree, n, id, sizeof id);
            texgraph_image_key(tg->name, id, key, sizeof key);
            snprintf(label, sizeof label, "%s / %s", tg->name, id);
            if (imagelib_find(s, key) >= 0 || !ui_search_match(label, s_query)) continue;
            if (!graph_rows++) {
                igSeparatorText(TR("Grafos de texturas"));
            }
            igPushID_Str(key);
            if (igSelectable_Bool(label, false, 0, V2(0, 0))) {
                int usage = (int)(tg->tree->nodes[n].in[1][0] + 0.5f);
                picked = imagelib_add(s, key, label, texgraph_usage_is_color(usage) ? IMAGE_COLORSPACE_SRGB : IMAGE_COLORSPACE_NONCOLOR);
            }
            igSetItemTooltip("%s", TR("Usa esta Saída do grafo direto no material, sem exportar: muda junto com o grafo e com a animação dele"));
            igPopID();
        }
    }
    if (graph_rows) igSeparator();
    if (picked >= 0) {
        igCloseCurrentPopup();
        return picked;
    }
    if (!s->image_count) {
        igTextDisabled("%s", TR("Nenhuma imagem na cena: use Nova ou Abrir."));
        return -1;
    }
    float list_h = fminf((float)(shown ? shown : 1) * (row + igGetStyle()->ItemSpacing.y), 12.0f * row);
    igBeginChild_Str("##imglist", V2(fmaxf(igGetFontSize() * 18.0f, igGetContentRegionAvail().x), list_h),
                     ImGuiChildFlags_None, 0);
    ImDrawList* dl = igGetWindowDrawList();
    for (int i = 0; i < s->image_count; i++) {
        const SceneImage* im = &s->images[i];
        if (!ui_search_match(im->name, s_query)) continue;
        if (first < 0) first = i;
        igPushID_Int(i);
        ImVec2_c p = igGetCursorScreenPos();
        bool cur = current && strcmp(current, im->path) == 0;
        if (igSelectable_Bool("##row", cur, 0, V2(0, row))) picked = i;
        if (igIsItemHovered(0))
            igSetTooltip("%s", imagelib_is_generated(im->path) ? TR("Imagem gerada")
                               : texgraph_is_key(im->path)    ? TR("Saída de um grafo de texturas (ao vivo)")
                                                              : im->path);
        thumbnail(app, dl, im->path, p.x + 2 * sc, p.y + 2 * sc, thumb);
        float tx = p.x + thumb + 10 * sc;
        ImDrawList_AddText_Vec2(dl, V2(tx, p.y + 2 * sc), g_theme.text, im->name, NULL);
        const TlImage* ti = image_first_tile(image_cache_get(im->path));
        char info[160];
        if (ti && ti->texels && im->tile_count)
            snprintf(info, sizeof info, TR("UDIM: %d tiles, %d x %d   "), im->tile_count, ti->width, ti->height);
        else if (ti && ti->texels) snprintf(info, sizeof info, "%d x %d   ", ti->width, ti->height);
        else snprintf(info, sizeof info, "%s   ", TR("Arquivo não encontrado"));
        size_t len = strlen(info);
        if (packfile_is_packed(im->path)) { // #159: kept inside the .tlend
            snprintf(info + len, sizeof info - len, "%s   ", TR("Empacotada"));
            len = strlen(info);
        }
        snprintf(info + len, sizeof info - len, im->users == 1 ? TR("%d usuário") : TR("%d usuários"), im->users);
        ImU32 dim = cur ? theme_with_alpha(g_theme.text_on_sel, 0.8f) : g_theme.text_dim;
        ImDrawList_AddText_Vec2(dl, V2(tx, p.y + row * 0.5f + 1 * sc), dim, info, NULL);
        igPopID();
    }
    igEndChild();
    if (enter && first >= 0) picked = first;
    if (picked >= 0) igCloseCurrentPopup();
    return picked;
}

void ui_image_new_begin(void) {
    imagegen_default(&s_new);
    snprintf(s_new_name, sizeof s_new_name, "Untitled");
    s_new_alpha = true;
    s_new_tiled = false;
}

int ui_image_new_popup(App* app, const char* popup) {
    int made = -1;
    igSetNextWindowSize(V2(igGetFontSize() * 24.0f, 0.0f), ImGuiCond_Always);
    if (!igBeginPopup(popup, 0)) return -1;
    igSeparatorText(TR("Nova imagem"));
    ui_prop_label(TR("Nome"));
    igInputText("##name", s_new_name, sizeof s_new_name, 0, NULL, NULL);
    ui_prop_label(TR("Largura"));
    igDragInt("##w", &s_new.width, 4.0f, 1, IMAGE_GEN_MAX_SIZE, "%d px", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE);
    ui_prop_label(TR("Altura"));
    igDragInt("##h", &s_new.height, 4.0f, 1, IMAGE_GEN_MAX_SIZE, "%d px", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE);
    ui_prop_label(TR("Cor"));
    igColorEdit4("##color", s_new.color, ImGuiColorEditFlags_Float | (s_new_alpha ? ImGuiColorEditFlags_AlphaBar : ImGuiColorEditFlags_NoAlpha));
    ui_prop_label(TR("Alfa"));
    igCheckbox("##alpha", &s_new_alpha);
    ui_prop_label(TR("Tipo gerado"));
    const char* types[IMAGE_GEN_COUNT];
    for (int i = 0; i < IMAGE_GEN_COUNT; i++) types[i] = TR(imagegen_type_name(i));
    igCombo_Str_arr("##type", &s_new.type, types, IMAGE_GEN_COUNT, IMAGE_GEN_COUNT);
    ui_prop_label(TR("Em tiles (UDIM)"));
    igCheckbox("##tiled", &s_new_tiled);
    igSpacing();
    if (ui_button(TR("OK"), ICON_NONE, igGetContentRegionAvail().x) || igIsKeyPressed_Bool(ImGuiKey_Enter, false)) {
        float color[4] = { s_new.color[0], s_new.color[1], s_new.color[2], s_new_alpha ? s_new.color[3] : 1.0f };
        made = s_new_tiled ? imagelib_new_generated_tiled(&app->scene, s_new_name, s_new.type, s_new.width, s_new.height, color)
                           : imagelib_new_generated(&app->scene, s_new_name, s_new.type, s_new.width, s_new.height, color);
        igCloseCurrentPopup();
    }
    igEndPopup();
    return made;
}

int ui_image_template(App* app, const char* id, const char* path, float width, bool unlink, int* index) {
    Scene* s = &app->scene;
    int ev = UIIMG_NONE;
    *index = -1;
    igPushID_Str(id);
    if (width < 0.0f) width = igGetContentRegionAvail().x;
    float h = igGetFrameHeight(), gap = igGetStyle()->ItemInnerSpacing.x, sc = ui_s();
    int cur = imagelib_find(s, path);
    const TlImage* im = path && path[0] ? image_cache_get(path) : NULL;
    // Browse: the list of images
    float bw = h * 1.7f;
    if (ui_dropdown_button("##browse", ICON_EDITOR_IMAGE, "", bw)) igOpenPopup_Str("##imgbrowse", ImGuiPopupFlags_None);
    igSetItemTooltip("%s", TR("Navegar pelas imagens a ligar"));
    ImVec2_c bmin = igGetItemRectMin();
    igSetNextWindowPos(V2(bmin.x, igGetItemRectMax().y + 2 * sc), ImGuiCond_Appearing, V2(0, 0));
    if (igBeginPopup("##imgbrowse", 0)) {
        int k = ui_image_browse(app, path);
        if (k >= 0) {
            ev = UIIMG_PICKED;
            *index = k;
        }
        igEndPopup();
    }
    igSameLine(0, gap);
    bool open_new = false;
    if (path && path[0]) {
        // Name (renames the image), New, Open, X
        int buttons = unlink ? 3 : 2;
        float fw = fmaxf(width - bw - gap - (h * 1.15f + gap) * (float)buttons, 20.0f * sc);
        const char* name = imagelib_display_name(s, path);
        ImGuiID wid = igGetID_Str("##imgname");
        bool editing = s_edit_id == wid;
        char local[TL_NAME_LEN];
        snprintf(local, sizeof local, "%s", name);
        bool failed = im && !image_first_tile(im);
        if (failed) igPushStyleColor_Vec4(ImGuiCol_Text, (ImVec4_c){ 1.0f, 0.45f, 0.35f, 1.0f });
        igSetNextItemWidth(fw);
        igInputText("##imgname", editing ? s_edit : local, TL_NAME_LEN, ImGuiInputTextFlags_AutoSelectAll, NULL, NULL);
        if (failed) igPopStyleColor(1);
        if (igIsItemActivated()) {
            memcpy(s_edit, local, sizeof s_edit);
            s_edit_id = wid;
        }
        if (igIsItemDeactivated() && editing) {
            if (igIsItemDeactivatedAfterEdit() && cur >= 0 && s_edit[0] && strcmp(s_edit, s->images[cur].name) != 0) {
                imagelib_rename(s, cur, s_edit);
                undo_push(app, N_("Renomear imagem"));
            }
            s_edit_id = 0;
        }
        if (!igIsItemActive()) {
            const TlImage* first = image_first_tile(im); // a UDIM image: its first tile's size
            if (first)
                igSetItemTooltip("%s\n%d x %d px", imagelib_is_generated(path) ? TR("Imagem gerada") : path, first->width,
                                 first->height);
            else if (failed) igSetItemTooltip("%s\n%s", path, TR(im->error));
        }
        igSameLine(0, gap);
        if (ui_icon_button("##new", ICON_DUPLICATE, false, TR("Nova imagem"))) open_new = true;
        igSameLine(0, gap);
        if (ui_icon_button("##open", ICON_FILE_OPEN, false, TR("Abrir imagem"))) {
            int k = ui_image_open_dialog(app, path);
            if (k >= 0) {
                ev = UIIMG_OPENED;
                *index = k;
            }
        }
        if (unlink) {
            igSameLine(0, gap);
            if (ui_icon_button("##unlink", ICON_CLOSE, false, TR("Desligar a imagem"))) ev = UIIMG_CLEARED;
        }
    } else {
        float bw2 = fmaxf((width - bw - gap * 2.0f) * 0.5f, 20.0f * sc);
        if (ui_button(TR("Nova"), ICON_ADD, bw2)) open_new = true;
        igSetItemTooltip("%s", TR("Nova imagem"));
        igSameLine(0, gap);
        if (ui_button(TR("Abrir"), ICON_FILE_OPEN, bw2)) {
            int k = ui_image_open_dialog(app, NULL);
            if (k >= 0) {
                ev = UIIMG_OPENED;
                *index = k;
            }
        }
        igSetItemTooltip("%s", TR("Abrir imagem"));
    }
    if (open_new) {
        ui_image_new_begin();
        igOpenPopup_Str("##imgnew", ImGuiPopupFlags_None);
    }
    int made = ui_image_new_popup(app, "##imgnew");
    if (made >= 0) {
        ev = UIIMG_NEW;
        *index = made;
    }
    igPopID();
    return ev;
}

static int material_image_node(const NodeTree* t) {
    if (t->active >= 0 && t->active < t->node_count && t->nodes[t->active].type == NODE_TEX_IMAGE) return t->active;
    for (int n = 0; n < t->node_count; n++)
        if (t->nodes[n].type == NODE_TEX_IMAGE) return n;
    return -1;
}

const char* ui_image_object_image(App* app, const Object* o) {
    if (!o) return NULL;
    int mi = object_active_material(&app->scene, o);
    return mi >= 0 ? viewtex_material_image(&app->scene.materials[mi]) : NULL;
}

bool ui_image_assign_to_object(App* app, const Object* o, int index) {
    Scene* s = &app->scene;
    int mi = o ? object_active_material(s, o) : -1;
    NodeTree* t = mi >= 0 ? s->materials[mi].tree : NULL;
    int n = t ? material_image_node(t) : -1;
    if (n < 0 || index < 0 || index >= s->image_count) {
        app_set_status(app, TR("O material ativo não tem um node Textura de imagem"));
        return false;
    }
    imagelib_assign(s, &t->nodes[n], index);
    imagelib_sync(s);
    undo_push(app, N_("Atribuir imagem"));
    return true;
}
