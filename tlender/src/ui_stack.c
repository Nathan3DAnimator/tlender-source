// The panel of one item of a stack (Properties > Modifiers, Bone / Object Constraints), Blender's: a header with the
// open arrow, the type's icon, the name, the toggles, the menu, remove and the grip that drags it to another place in
// the stack; the item's settings under it when open. See ui.h.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"

typedef struct StackDrag {
    char type[24];
    int from;
} StackDrag;

void ui_stack_panel_begin(UiStackPanel* p, UiStackEvent* e) {
    memset(e, 0, sizeof *e);
    e->toggled = -1;
    e->move_from = e->move_to = -1;
    float s = ui_s();
    igPushID_Int(p->index);
    p->p0 = igGetCursorScreenPos();
    igBeginGroup();
    float bh = igGetFrameHeight();
    ImDrawList* dl = igGetWindowDrawList();
    float w = igGetContentRegionAvail().x;
    ImU32 head = igGetColorU32_Col(ImGuiCol_FrameBg, 1.0f);
    if (p->error) head = COL32(120, 40, 40, 255); // Blender's red header: the item can't work (no target...)
    // the open panel's body is lighter than the gap between panels; the header a rounded bar on top of it
    p->w = w;
    ImDrawList_AddRectFilled(dl, p->p0, V2(p->p0.x + w, p->p0.y + bh + 4 * s), head, 4 * s,
                             p->expanded ? ImDrawFlags_RoundCornersTop : ImDrawFlags_RoundCornersAll);
    igSetCursorScreenPos(V2(p->p0.x + 2 * s, p->p0.y + 2 * s));
    if (ui_icon_button_ex("##open", p->expanded ? ICON_DISCLOSURE_DOWN : ICON_DISCLOSURE_RIGHT, false, NULL, bh, bh, icon_size(), 0, 0))
        e->expand = true;
    igSameLine(0, 2 * s);
    ui_icon(p->icon, p->active ? p->icon_active_color : igGetColorU32_Col(ImGuiCol_Text, 1.0f));
    igSameLine(0, 4 * s);
    // the buttons on the right: toggles, menu, remove, grip
    float buttons = (bh + 2 * s) * (float)(p->toggle_count + 3) + 8 * s;
    char name[64];
    snprintf(name, sizeof name, "%s", p->name);
    igSetNextItemWidth(fmaxf(w - buttons - (igGetCursorScreenPos().x - p->p0.x), 40 * s));
    if (igInputText("##name", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && name[0]) {
        snprintf(e->name, sizeof e->name, "%s", name);
        e->renamed = true;
    }
    if (igIsItemActivated()) e->clicked = true;
    for (int k = 0; k < p->toggle_count; k++) {
        const UiStackToggle* t = &p->toggles[k];
        igSameLine(0, 2 * s);
        char id[16];
        snprintf(id, sizeof id, "##t%d", k);
        IconId icon = t->on || !t->icon_off ? t->icon : t->icon_off;
        ImU32 anim_bg = t->anim ? ui_ap_color(t->anim, t->anim_mask, false) : 0; // keyed / animated / driven (ui_animprop.c)
        if (t->anim) {
            ui_ap_no_colors_next();
            ui_ap_pre(t->anim, t->anim_mask);
        }
        bool hit = ui_icon_button_ex(id, icon, t->on, NULL, bh, bh, icon_size(), anim_bg,
                                     anim_bg ? anim_bg : igGetColorU32_Col(ImGuiCol_ButtonActive, 1.0f));
        if (t->anim) ui_ap_post(t->anim, t->anim_mask, 1, false);
        if (hit) e->toggled = k;
        ui_tooltip(t->tip, -1);
    }
    igSameLine(0, 2 * s);
    if (ui_icon_button_ex("##menu", ICON_DROPDOWN, false, NULL, bh, bh, icon_size(), 0, 0)) igOpenPopup_Str(UI_STACK_MENU, 0);
    igSameLine(0, 2 * s);
    if (ui_icon_button_ex("##del", ICON_CLOSE, false, NULL, bh, bh, icon_size(), 0, 0)) e->remove = true;
    ui_tooltip(TR("Remover"), p->remove_action);
    // the grip (Blender's ::::): drag it to put the panel elsewhere in the stack
    igSameLine(0, 2 * s);
    ImVec2_c g = igGetCursorScreenPos();
    igInvisibleButton("##grip", V2(bh * 0.8f, bh), 0);
    bool grip_hot = igIsItemHovered(0) || igIsItemActive();
    ImU32 dots = theme_with_alpha(g_theme.text, grip_hot ? 0.9f : 0.45f);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 2; c++)
            ImDrawList_AddCircleFilled(dl, V2(g.x + bh * 0.25f + c * 4 * s, g.y + bh * 0.3f + r * 4 * s), 1.2f * s, dots, 6);
    if (grip_hot) igSetMouseCursor(ImGuiMouseCursor_ResizeNS);
    ui_tooltip(TR("Arraste para mudar a ordem na pilha"), -1);
    if (p->dnd_type && igBeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
        StackDrag d;
        memset(&d, 0, sizeof d);
        snprintf(d.type, sizeof d.type, "%s", p->dnd_type);
        d.from = p->index;
        igSetDragDropPayload("TL_STACK", &d, sizeof d, ImGuiCond_Always);
        igEndDragDropSource();
    }
    igSetCursorScreenPos(V2(p->p0.x, p->p0.y + bh + 6 * s));
    if (p->expanded) igIndent(6 * s);
}

void ui_stack_panel_end(UiStackPanel* p, UiStackEvent* e) {
    float s = ui_s();
    if (p->expanded) {
        igUnindent(6 * s);
        igDummy(V2(0, 4 * s));
    } else {
        // the cursor was set under the header without an item after it: ImGui asserts if a group ends that way
        igDummy(V2(0, 0));
    }
    igEndGroup();
    ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
    ImDrawList* dl = igGetWindowDrawList();
    if (p->expanded) // the body's outline, so the open panel reads as one block
        ImDrawList_AddRect(dl, V2(p->p0.x, p->p0.y), V2(p->p0.x + p->w, mx.y), igGetColorU32_Col(ImGuiCol_FrameBg, 1.0f), 4 * s, 1.0f,
                           0);
    if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) e->hovered = true;
    if (igIsItemClicked(ImGuiMouseButton_Left)) e->clicked = true;
    // dropping a dragged panel of the same stack on this one moves it here
    if (p->dnd_type && igBeginDragDropTarget()) {
        const ImGuiPayload* pl = igAcceptDragDropPayload("TL_STACK", ImGuiDragDropFlags_AcceptNoDrawDefaultRect |
                                                                         ImGuiDragDropFlags_AcceptBeforeDelivery);
        if (pl && pl->DataSize == (int)sizeof(StackDrag)) {
            const StackDrag* d = (const StackDrag*)pl->Data;
            if (strcmp(d->type, p->dnd_type) == 0 && d->from != p->index) {
                // the line where it goes: above this panel when it comes from below, under it when from above
                float y = d->from > p->index ? mn.y - 2 * s : mx.y + 2 * s;
                ImDrawList_AddLine(dl, V2(mn.x, y), V2(mn.x + p->w, y), g_theme.sel, 2.0f * s);
                if (ImGuiPayload_IsDelivery((ImGuiPayload*)pl)) {
                    e->move_from = d->from;
                    e->move_to = p->index;
                }
            }
        }
        igEndDragDropTarget();
    }
    igPopID();
}
