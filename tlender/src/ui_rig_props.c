// Rig primitives in the UI: custom properties panels (Properties > Object / Bone and the 3D viewport's sidebar), the
// purple fields of driven channels with their right-click menu (Add / Remove Driver, Copy As New Driver, Paste
// Driver), and the driver editor, a mode of the Graph Editor (drivers, variables, expression, the mapping curve).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animprop.h"
#include "shapekey.h"
#include "ui.h"

// Blender's driven color (purple), keyed (yellow) and animated (green).
static const ImVec4_c COL_DRIVEN = { 0.46f, 0.24f, 0.66f, 1.0f };
static const ImVec4_c COL_DRIVEN_HOVER = { 0.53f, 0.30f, 0.74f, 1.0f };

// ---------------------------------------------------------------------------
// Driven fields and their menu
// ---------------------------------------------------------------------------

// Channel of component k of a field: ch0 + k, except a bone's quaternion field (ch0 CH_ROT_W, 4 components: w x y z).
static int comp_channel(int ch0, int n, int k) {
    if (ch0 == CH_ROT_W && n == 4) return k == 0 ? CH_ROT_W : CH_ROT_X + k - 1;
    return ch0 + k;
}

static bool channel_driven(const Scene* s, int object, const char* bone, int ch0, int n, const char* prop) {
    for (int k = 0; k < n; k++)
        if (rig_driver_find(s, object, bone, comp_channel(ch0, n, k), prop) >= 0) return true;
    return false;
}

int ui_driven_push(App* app, int object, const char* bone, int ch0, int n, const char* prop) {
    if (!channel_driven(&app->scene, object, bone, ch0, n, prop)) return 0;
    igPushStyleColor_Vec4(ImGuiCol_FrameBg, COL_DRIVEN);
    igPushStyleColor_Vec4(ImGuiCol_FrameBgHovered, COL_DRIVEN_HOVER);
    return 2;
}

void ui_open_driver_editor(App* app, int driver) {
    app->driver_active = driver;
    app->driver_editor_request = true;
    // A Graph Editor already in this workspace or floating shows it; else a floating one opens.
    const Screen* sc = app_screen(app);
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (sc->n[i].used && sc->n[i].split == SPLIT_NONE && sc->n[i].editor == ED_GRAPH) return;
    for (int i = 0; i < TL_MAX_FLOATS; i++)
        if (app->floats[i].used && app->floats[i].editor == ED_GRAPH) {
            app->floats[i].raise = true;
            return;
        }
    ImGuiViewport* vp = igGetMainViewport();
    float r[4] = { 0, 0, vp->Size.x * 0.6f, vp->Size.y * 0.6f };
    r[0] = vp->Pos.x + (vp->Size.x - r[2]) * 0.5f;
    r[1] = vp->Pos.y + (vp->Size.y - r[3]) * 0.4f;
    app_float_open(app, ED_GRAPH, NULL, r);
}

// The component of a multi-field widget under the mouse when the menu opened.
static int s_menu_comp;

void ui_channel_menu(App* app, const char* id, int object, const char* bone, int ch0, int n, const char* prop) {
    Scene* s = &app->scene;
    ui_expr_channel(app, object, bone, ch0, n, prop); // "#expr" typed in the field: a quick driver (ui_expr.c)
    if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup) && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
        ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
        float w = (mx.x - mn.x) / (float)(n > 0 ? n : 1);
        s_menu_comp = w > 0.0f ? (int)((igGetIO_Nil()->MousePos.x - mn.x) / w) : 0;
        if (s_menu_comp < 0) s_menu_comp = 0;
        if (s_menu_comp >= n) s_menu_comp = n - 1;
        igOpenPopup_Str(id, 0);
    }
    if (!igBeginPopup(id, 0)) return;
    int ch = comp_channel(ch0, n, s_menu_comp);
    static const char axes[] = "XYZW";
    char one[96];
    if (n > 1) snprintf(one, sizeof one, TR("Só %c"), ch == CH_ROT_W ? 'W' : axes[ch % 3]);
    igSeparatorText(TR("Drivers"));
    int existing = rig_driver_find(s, object, bone, ch, prop);
    if (n > 1) {
        if (ui_menu_item(ICON_ADD, TR("Adicionar drivers (todos)"), -1, false, true)) {
            int first = -1;
            for (int k = 0; k < n; k++) {
                int d = rig_driver_add(s, object, bone, comp_channel(ch0, n, k), prop);
                if (first < 0) first = d;
            }
            undo_push(app, N_("Adicionar driver"));
            if (first >= 0) ui_open_driver_editor(app, first);
        }
        char lbl[128];
        snprintf(lbl, sizeof lbl, "%s (%s)", TR("Adicionar driver"), one);
        if (ui_menu_item(ICON_ADD, lbl, -1, false, existing < 0)) {
            int d = rig_driver_add(s, object, bone, ch, prop);
            undo_push(app, N_("Adicionar driver"));
            if (d >= 0) ui_open_driver_editor(app, d);
        }
    } else if (ui_menu_item(ICON_ADD, TR("Adicionar driver"), -1, false, existing < 0)) {
        int d = rig_driver_add(s, object, bone, ch, prop);
        undo_push(app, N_("Adicionar driver"));
        if (d >= 0) ui_open_driver_editor(app, d);
    }
    bool any = channel_driven(s, object, bone, ch0, n, prop);
    if (ui_menu_item(ICON_NONE, TR("Abrir no editor de drivers"), -1, false, existing >= 0)) ui_open_driver_editor(app, existing);
    if (ui_menu_item(ICON_TRASH, n > 1 ? TR("Remover drivers") : TR("Remover driver"), -1, false, any)) {
        for (int k = 0; k < n; k++) {
            int d = rig_driver_find(s, object, bone, comp_channel(ch0, n, k), prop);
            if (d >= 0) rig_driver_remove(s, d);
        }
        app_anim_changed(app);
        undo_push(app, N_("Remover driver"));
    }
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Copiar como novo driver"), -1, false, true)) {
        rig_driver_copy_as_new(object, bone, ch, prop);
        char lbl[160];
        rig_channel_label(s, object, bone, ch, prop, lbl, sizeof lbl);
        app_set_status(app, TR("Copiado: um driver que lê %s"), lbl);
    }
    if (ui_menu_item(ICON_NONE, TR("Colar driver"), -1, false, rig_driver_clipboard_ready())) {
        int d = rig_driver_paste(s, object, bone, ch, prop);
        if (d >= 0) {
            scene_update_world(s);
            undo_push(app, N_("Colar driver"));
        } else {
            app_set_status(app, TR("Não dá para colar o driver neste campo"));
        }
    }
    igEndPopup();
}

// ---------------------------------------------------------------------------
// Custom properties
// ---------------------------------------------------------------------------

static void prop_key_colors(const Scene* s, int object, const char* bone, const char* name, bool* keyed, bool* animated) {
    *keyed = *animated = false;
    const Action* act = scene_action_c(s, s->objects[object].layer_action[s->layer_active]);
    const FCurve* cu = act ? action_find_curve_c(act, bone, CH_PROP, name) : NULL;
    if (!cu || !cu->count) return;
    *animated = true;
    *keyed = fcurve_find_key(cu, (float)s->frame_current) >= 0;
}

// The value widget of a property, colored like Blender's (driven, keyed, animated), with its menu.
static bool prop_value_widget(App* app, int index, float width) {
    Scene* s = &app->scene;
    CustomProp* p = &s->rig.props[index];
    bool keyed = false, animated = false, nested = p->group[0] != 0;
    if (!nested) prop_key_colors(s, p->object, p->bone, p->name, &keyed, &animated);
    int colors = nested ? 0 : ui_driven_push(app, p->object, p->bone, CH_PROP, 1, p->name);
    if (!colors && keyed) {
        igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.62f, 0.55f, 0.17f, 1.0f));
        colors = 1;
    } else if (!colors && animated) {
        igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.27f, 0.46f, 0.22f, 1.0f));
        colors = 1;
    }
    bool changed = false;
    igSetNextItemWidth(width);
    if (p->type == PROP_BOOL) {
        bool on = p->value >= 0.5f;
        if (igCheckbox("##v", &on)) {
            p->value = on ? 1.0f : 0.0f;
            changed = true;
        }
    } else if (p->type == PROP_INT) {
        int v = (int)lroundf(p->value);
        int lo = (int)lroundf(p->soft_min), hi = (int)lroundf(p->soft_max);
        if (hi <= lo) hi = lo + 1;
        ui_next_hard_range(p->min, p->max > p->min ? p->max : p->min); // typed: the property's own limits
        if (ui_slider_int("##v", &v, lo, hi, "%d")) {
            p->value = rig_prop_clamp(p, (float)v);
            changed = true;
        }
    } else {
        float v = p->value, lo = p->soft_min, hi = p->soft_max > p->soft_min ? p->soft_max : p->soft_min + 1.0f;
        ui_next_hard_range(p->min, p->max > p->min ? p->max : p->min); // typed: the property's own limits
        if (ui_slider_float("##v", &v, lo, hi, "%.3f")) {
            p->value = rig_prop_clamp(p, v);
            changed = true;
        }
    }
    if (colors) igPopStyleColor(colors);
    if (p->desc[0]) ui_tooltip(p->desc, -1);
    char mid[64];
    snprintf(mid, sizeof mid, "##pmenu%d", index);
    if (!nested) ui_channel_menu(app, mid, p->object, p->bone, CH_PROP, 1, p->name);
    if (changed) {
        if (app->autokey && !nested) anim_key_prop(s, p->object, p->bone, p->name, p->value, (float)s->frame_current, s->layer_active);
        scene_update_world(s);
    }
    if (igIsItemDeactivatedAfterEdit() || (changed && p->type == PROP_BOOL)) undo_push(app, N_("Propriedade"));
    return changed;
}

static void prop_settings_popup(App* app, int index) {
    Scene* s = &app->scene;
    CustomProp* p = &s->rig.props[index];
    static const char* types[PROP_NUMBER_TYPES] = { N_("Decimal (float)"), N_("Inteiro"), N_("Booleano") };
    const char* tnames[PROP_NUMBER_TYPES];
    for (int i = 0; i < PROP_NUMBER_TYPES; i++) tnames[i] = TR(types[i]);
    char name[TL_CURVE_PROP_LEN];
    snprintf(name, sizeof name, "%s", p->name);
    ui_prop_label(TR("Nome"));
    if (igInputText("##pname", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL)) {
        if (rig_prop_rename(s, index, name)) undo_push(app, N_("Renomear propriedade"));
        else app_set_status(app, TR("Nome em uso ou reservado (con<n> é das restrições)"));
    }
    if (!prop_type_is_number(p->type)) { // a .blend's text, array, group, list or reference: its name and description
        ui_prop_label(TR("Descrição"));
        igInputText("##pdesc", p->desc, sizeof p->desc, 0, NULL, NULL);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Propriedade"));
        return;
    }
    int type = p->type;
    if (ui_prop_combo(TR("Tipo"), &type, tnames, PROP_NUMBER_TYPES)) {
        p->type = type;
        if (type == PROP_BOOL) p->min = 0, p->max = 1, p->soft_min = 0, p->soft_max = 1;
        p->value = rig_prop_clamp(p, p->value);
        p->def = rig_prop_clamp(p, p->def);
        rig_touch(s);
        undo_push(app, N_("Tipo da propriedade"));
    }
    if (p->type != PROP_BOOL) {
        bool e = false;
        e |= ui_prop_float(TR("Padrão"), &p->def, 0.01f, 0.0f, 0.0f, "%.3f");
        e |= ui_prop_float(TR("Mín."), &p->min, 0.01f, 0.0f, 0.0f, "%.3f");
        e |= ui_prop_float(TR("Máx."), &p->max, 0.01f, 0.0f, 0.0f, "%.3f");
        e |= ui_prop_float(TR("Mín. suave"), &p->soft_min, 0.01f, 0.0f, 0.0f, "%.3f");
        e |= ui_prop_float(TR("Máx. suave"), &p->soft_max, 0.01f, 0.0f, 0.0f, "%.3f");
        if (e) {
            if (p->max < p->min) p->max = p->min;
            p->soft_min = clampf(p->soft_min, p->min, p->max);
            p->soft_max = clampf(p->soft_max, p->soft_min, p->max);
            p->value = rig_prop_clamp(p, p->value);
        }
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Propriedade"));
    } else {
        bool def = p->def >= 0.5f;
        if (ui_prop_check(TR("Padrão"), &def)) {
            p->def = def ? 1.0f : 0.0f;
            undo_push(app, N_("Propriedade"));
        }
    }
    ui_prop_label(TR("Descrição"));
    if (igInputText("##pdesc", p->desc, sizeof p->desc, 0, NULL, NULL)) {
    }
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Propriedade"));
    if (ui_button(TR("Voltar ao padrão"), ICON_NONE, 0)) {
        p->value = rig_prop_clamp(p, p->def);
        scene_update_world(s);
        undo_push(app, N_("Propriedade"));
    }
}

// The kind of a datablock reference ("Objeto"), by Blender's two letters
static const char* id_kind_label(uint16_t code) {
    char c0 = (char)(code & 0xff), c1 = (char)(code >> 8);
    if (c0 == 'O' && c1 == 'B') return TR("Objeto");
    if (c0 == 'M' && c1 == 'A') return TR("Material");
    if (c0 == 'G' && c1 == 'R') return TR("Coleção");
    if (c0 == 'S' && c1 == 'C') return TR("Cena");
    if (c0 == 'T' && c1 == 'X') return TR("Texto");
    if (c0 == 'M' && c1 == 'E') return TR("Malha");
    if (c0 == 'I' && c1 == 'M') return TR("Imagem");
    return TR("Dado");
}

static void prop_row(App* app, int pi, bool compact, int depth, int* remove);

// A text, an array, a reference, or a group / list with what is inside it (the .blend's kinds of properties)
static void prop_other_widget(App* app, int index, float width, bool compact, int depth, int* remove) {
    Scene* s = &app->scene;
    CustomProp* p = &s->rig.props[index];
    float sc = app->ui_scale;
    switch (p->type) {
    case PROP_STRING: {
        uint32_t len = 0;
        const uint8_t* d = rig_prop_data(s, p, &len);
        if (p->pflags & PROPF_BYTES) {
            igTextDisabled(TR("%u bytes"), len);
            break;
        }
        size_t cap = (size_t)len + 512;
        char* buf = malloc(cap);
        if (!buf) break;
        snprintf(buf, cap, "%s", d ? (const char*)d : "");
        igSetNextItemWidth(width);
        igInputText("##txt", buf, cap, 0, NULL, NULL);
        if (igIsItemDeactivatedAfterEdit() && rig_prop_set_text(s, index, buf)) undo_push(app, N_("Propriedade"));
        free(buf);
        break;
    }
    case PROP_ARRAY: {
        int n = 0;
        const double* v = rig_prop_array(s, p, &n);
        if (n > 16 || !v) {
            igTextDisabled(TR("%d valores"), n);
            break;
        }
        double vals[16];
        memcpy(vals, v, sizeof *vals * (size_t)n);
        bool changed = false;
        float w = fmaxf(24.0f * sc, (width - (float)(n - 1) * 2.0f * sc) / (float)(n > 0 ? n : 1));
        for (int k = 0; k < n; k++) {
            if (k) igSameLine(0, 2 * sc);
            igPushID_Int(k);
            igSetNextItemWidth(w);
            if (p->sub == PROP_BOOL) {
                bool on = vals[k] != 0.0;
                if (igCheckbox("##e", &on)) vals[k] = on, changed = true;
            } else if (p->sub == PROP_INT) {
                int x = (int)vals[k];
                if (igDragInt("##e", &x, 0.2f, 0, 0, "%d", 0)) vals[k] = x, changed = true;
            } else {
                float x = (float)vals[k];
                if (igDragFloat("##e", &x, 0.01f, 0, 0, "%.3f", 0)) vals[k] = x, changed = true;
            }
            if (igIsItemDeactivatedAfterEdit() || (changed && p->sub == PROP_BOOL)) undo_push(app, N_("Propriedade"));
            igPopID();
        }
        if (changed) rig_prop_set_array(s, index, vals, n);
        break;
    }
    case PROP_ID: {
        uint32_t len = 0;
        const uint8_t* d = rig_prop_data(s, p, &len);
        igText("%s: %s", id_kind_label(p->idcode), d ? (const char*)d : TR("(nenhum)"));
        break;
    }
    case PROP_GROUP:
    case PROP_LIST: {
        int kids[512];
        int nk = rig_prop_children(s, index, kids, 512);
        char label[96];
        if (p->type == PROP_LIST) snprintf(label, sizeof label, TR("%d itens"), p->list_len);
        else snprintf(label, sizeof label, TR("%d propriedades"), nk);
        if (!igTreeNodeEx_Str(label, ImGuiTreeNodeFlags_SpanAvailWidth)) break;
        if (p->type == PROP_GROUP)
            for (int k = 0; k < nk; k++) prop_row(app, kids[k], compact, depth + 1, remove);
        else
            for (int e = 0; e < p->list_len; e++) { // the elements: groups, by their index
                char lbl[32];
                snprintf(lbl, sizeof lbl, "[%d]", e);
                if (!igTreeNodeEx_Str(lbl, ImGuiTreeNodeFlags_SpanAvailWidth)) continue;
                char path[TL_CURVE_PROP_LEN], el[TL_CURVE_PROP_LEN + 16];
                if (rig_prop_path(p, path, sizeof path)) {
                    snprintf(el, sizeof el, "%s[%d]", path, e);
                    for (int i = 0; i < s->rig.prop_count; i++) {
                        const CustomProp* c = &s->rig.props[i];
                        if (c->object == p->object && strcmp(c->bone, p->bone) == 0 && strcmp(c->group, el) == 0)
                            prop_row(app, i, compact, depth + 1, remove);
                    }
                }
                igTreePop();
            }
        igTreePop();
        break;
    }
    default: break;
    }
    if (p->desc[0]) ui_tooltip(p->desc, -1);
}

// One property: its name, its value, its settings and remove buttons
static void prop_row(App* app, int pi, bool compact, int depth, int* remove) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    if (depth > 16) return;
    CustomProp* p = &s->rig.props[pi];
    igPushID_Int(pi);
    ui_prop_label(p->name);
    float avail = igGetContentRegionAvail().x;
    float btn = compact || depth ? 0.0f : 2.0f * (igGetFrameHeight() + 2.0f * sc);
    if (prop_type_is_number(p->type)) prop_value_widget(app, pi, fmaxf(40.0f * sc, avail - btn));
    else prop_other_widget(app, pi, fmaxf(40.0f * sc, avail - btn), compact, depth, remove);
    p = &s->rig.props[pi];
    if (!compact && !depth) {
        igSameLine(0, 2 * sc);
        if (ui_icon_button("##pset", ICON_PREFERENCES, false, TR("Editar a propriedade"))) igOpenPopup_Str("##pset_pop", 0);
        igSameLine(0, 2 * sc);
        if (ui_icon_button("##prm", ICON_CLOSE, false, TR("Remover a propriedade"))) *remove = pi;
        if (igBeginPopup("##pset_pop", 0)) {
            igSetNextItemWidth(260 * sc);
            igDummy(V2(260 * sc, 0));
            prop_settings_popup(app, pi);
            igEndPopup();
        }
    }
    igPopID();
}

void ui_custom_props_panel(App* app, int object, const char* bone, bool compact) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count) return;
    int idx[1024];
    int n = rig_props_of(s, object, bone, idx, 1024);
    int remove = -1;
    for (int i = 0; i < n; i++) {
        int pi = idx[i];
        if (compact && !prop_type_is_number(s->rig.props[pi].type)) continue; // the sidebar: what the animator moves
        prop_row(app, pi, compact, 0, &remove);
    }
    if (remove >= 0) {
        rig_prop_remove(s, remove);
        undo_push(app, N_("Remover propriedade"));
    }
    if (compact) return;
    if (ui_button(TR("Nova propriedade"), ICON_ADD, 0)) {
        int pi = rig_prop_add(s, object, bone, "prop", PROP_FLOAT);
        if (pi >= 0) undo_push(app, N_("Nova propriedade"));
    }
    ui_tooltip(TR("Propriedade customizada (decimal, inteira ou booleana): animável, pode dirigir restrições e "
                  "drivers, como a troca IK/FK"),
               -1);
}

// ---------------------------------------------------------------------------
// The 3D viewport's sidebar (N): the rig's properties for the animator
// ---------------------------------------------------------------------------

void ui_rig_sidebar_body(App* app) {
    Scene* s = &app->scene;
    {
        int obj = app->mode == MODE_POSE ? app->edit_object : s->active;
        igTextUnformatted(TR("Propriedades do rig"), NULL);
        igSeparator();
        if (obj < 0 || obj >= s->object_count) {
            igTextDisabled(TR("Nenhum objeto ativo."));
        } else {
            Armature* a = app->mode == MODE_POSE ? object_armature(s, &s->objects[obj]) : NULL;
            int shown = 0, idx[1];
            if (a && ui_autorig_sidebar(app, obj, a)) { // a generated rig: its modules' tools instead of the raw list
                shown++;
                a = NULL;
            }
            if (a) { // Pose Mode: the properties of the active and selected bones (Rigify's rig UI)
                for (int b = 0; b < a->bone_count; b++) {
                    const Bone* bone = &a->bones[b];
                    if (!(bone->select || b == a->active) || rig_props_of(s, obj, bone->name, idx, 1) == 0) continue;
                    igPushID_Int(b);
                    igSeparatorText(bone->name);
                    ui_custom_props_panel(app, obj, bone->name, true);
                    igPopID();
                    shown++;
                }
            }
            if (rig_props_of(s, obj, "", idx, 1)) {
                igSeparatorText(s->objects[obj].name);
                ui_custom_props_panel(app, obj, "", true);
                shown++;
            }
            if (!shown)
                igTextWrapped("%s", a ? TR("Os ossos selecionados não têm propriedades. Crie em Propriedades > Osso > Propriedades customizadas.") : TR("O objeto não tem propriedades. Crie em Propriedades > Objeto > Propriedades customizadas."));
        }
        if (rig_cycle_count(s)) {
            igSeparator();
            igPushStyleColor_Vec4(ImGuiCol_Text, V4(1.0f, 0.45f, 0.4f, 1.0f));
            igTextWrapped(TR("Dependência circular: %s"), rig_cycle_text(s));
            igPopStyleColor(1);
        }
    }
}

// ---------------------------------------------------------------------------
// Driver editor (Graph Editor > Drivers)
// ---------------------------------------------------------------------------

static bool object_combo_ex(const char* id, const Scene* s, int* obj, bool scene);
static bool object_combo(const char* id, const Scene* s, int* obj) { return object_combo_ex(id, s, obj, false); }

// scene: the scene itself is a choice too (a Single Property reading the render settings or the World, animprop.h)
static bool object_combo_ex(const char* id, const Scene* s, int* obj, bool scene) {
    bool changed = false;
    const char* cur = *obj >= 0 && *obj < s->object_count ? s->objects[*obj].name
                    : *obj == TL_OWNER_SCENE ? TR("Cena") : TR("(nenhum)");
    if (igBeginCombo(id, cur, 0)) {
        if (scene && igSelectable_Bool(TR("Cena"), *obj == TL_OWNER_SCENE, 0, V2(0, 0))) {
            *obj = TL_OWNER_SCENE;
            changed = true;
        }
        for (int i = 0; i < s->object_count; i++) {
            igPushID_Int(i);
            if (igSelectable_Bool(s->objects[i].name, *obj == i, 0, V2(0, 0))) {
                *obj = i;
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    return changed;
}

static bool bone_name_combo(const char* id, const Scene* s, int obj, char* bone) {
    const Armature* a = obj >= 0 && obj < s->object_count ? object_armature_c(s, &s->objects[obj]) : NULL;
    if (!a) {
        bone[0] = '\0';
        return false;
    }
    bool changed = false;
    if (igBeginCombo(id, bone[0] ? bone : TR("(o objeto)"), 0)) {
        if (igSelectable_Bool(TR("(o objeto)"), !bone[0], 0, V2(0, 0))) {
            bone[0] = '\0';
            changed = true;
        }
        for (int b = 0; b < a->bone_count; b++) {
            igPushID_Int(b);
            if (igSelectable_Bool(a->bones[b].name, strcmp(bone, a->bones[b].name) == 0, 0, V2(0, 0))) {
                snprintf(bone, TL_BONE_NAME_LEN, "%s", a->bones[b].name);
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    return changed;
}

static const char* CHANNEL_NAMES[CH_PROP] = { N_("Localização X"), N_("Localização Y"), N_("Localização Z"),
                                              N_("Rotação X"),     N_("Rotação Y"),     N_("Rotação Z"),
                                              N_("Escala X"),      N_("Escala Y"),      N_("Escala Z"),
                                              N_("Rotação W") };

// Single Property: a transform channel, a custom property or a constraint's influence of the target.
static bool path_combo(const char* id, Scene* s, DriverTarget* t) {
    char cur[128];
    rig_channel_label(s, t->object, t->bone, t->channel, t->prop, cur, sizeof cur);
    const char* shown = strrchr(cur, '>');
    bool changed = false;
    if (igBeginCombo(id, shown ? shown + 2 : cur, 0)) {
        int nch = t->bone[0] ? CH_PROP : CH_ROT_W;
        for (int ch = 0; ch < nch; ch++)
            if (igSelectable_Bool(TR(CHANNEL_NAMES[ch]), t->channel == ch, 0, V2(0, 0))) {
                t->channel = ch;
                t->prop[0] = '\0';
                changed = true;
            }
        int idx[64];
        int n = rig_props_of(s, t->object, t->bone, idx, 64);
        if (n) igSeparatorText(TR("Propriedades"));
        for (int i = 0; i < n; i++) {
            const CustomProp* p = &s->rig.props[idx[i]];
            igPushID_Int(idx[i]);
            if (igSelectable_Bool(p->name, t->channel == CH_PROP && strcmp(t->prop, p->name) == 0, 0, V2(0, 0))) {
                t->channel = CH_PROP;
                snprintf(t->prop, sizeof t->prop, "%s", p->name);
                changed = true;
            }
            igPopID();
        }
        // constraint influences
        int ncon = 0;
        const BoneConstraint* cons[TL_BONE_MAX_CONSTRAINTS];
        if (t->bone[0]) {
            const Armature* a = t->object >= 0 ? object_armature_c(s, &s->objects[t->object]) : NULL;
            int b = a ? armature_find_bone(a, t->bone) : -1;
            for (int k = 0; b >= 0 && k < a->bones[b].con_count; k++) cons[ncon++] = &a->bones[b].cons[k];
        } else {
            int oi[TL_BONE_MAX_CONSTRAINTS];
            int no = rig_ocons_of(s, t->object, oi, TL_BONE_MAX_CONSTRAINTS);
            for (int k = 0; k < no; k++) cons[ncon++] = &s->rig.ocons[oi[k]].c;
        }
        if (ncon) igSeparatorText(TR("Influência das restrições"));
        for (int k = 0; k < ncon; k++) {
            char path[16];
            snprintf(path, sizeof path, "con%d", k);
            igPushID_Int(1000 + k);
            if (igSelectable_Bool(cons[k]->name, t->channel == CH_PROP && strcmp(t->prop, path) == 0, 0, V2(0, 0))) {
                t->channel = CH_PROP;
                snprintf(t->prop, sizeof t->prop, "%s", path);
                changed = true;
            }
            igPopID();
        }
        // shape key values of a mesh object (key_blocks["name"].value)
        const Object* to = !t->bone[0] && t->object >= 0 && t->object < s->object_count ? &s->objects[t->object] : NULL;
        const Mesh* tm = to && to->type == OBJ_MESH && to->mesh >= 0 ? &s->meshes[to->mesh] : NULL;
        if (tm && tm->sk && tm->sk->count > 1) igSeparatorText(TR("Shape keys"));
        for (int k = 1; tm && tm->sk && k < tm->sk->count; k++) {
            char path[TL_CURVE_PROP_LEN];
            shapekey_value_path(tm->sk->keys[k].name, path, sizeof path);
            igPushID_Int(2000 + k);
            if (igSelectable_Bool(tm->sk->keys[k].name, t->channel == CH_PROP && strcmp(t->prop, path) == 0, 0, V2(0, 0))) {
                t->channel = CH_PROP;
                snprintf(t->prop, sizeof t->prop, "%s", path);
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    return changed;
}

static bool target_ui(App* app, DriverVar* v, int t, bool with_channel) {
    Scene* s = &app->scene;
    DriverTarget* tg = &v->t[t];
    bool changed = false;
    igPushID_Int(t);
    bool context = v->type == DVAR_CONTEXT; // Blender's Context Property: a property of the active scene, no object
    if (context && (tg->object != TL_OWNER_SCENE || tg->channel != CH_PROP || tg->bone[0])) {
        if (tg->channel != CH_PROP) tg->prop[0] = '\0';
        tg->object = TL_OWNER_SCENE, tg->channel = CH_PROP, tg->bone[0] = '\0';
        changed = true;
    }
    if (!context) {
        ui_prop_label(TR("Objeto"));
        changed |= object_combo_ex("##obj", s, &tg->object, v->type == DVAR_SINGLE_PROP);
    }
    if (tg->object == TL_OWNER_SCENE && tg->channel != CH_PROP) {
        tg->channel = CH_PROP;
        tg->prop[0] = '\0';
    }
    if (tg->object >= 0 && object_armature_c(s, &s->objects[tg->object])) {
        ui_prop_label(TR("Osso"));
        changed |= bone_name_combo("##bone", s, tg->object, tg->bone);
    } else if (tg->bone[0]) {
        tg->bone[0] = '\0';
        changed = true;
    }
    if (with_channel && (v->type == DVAR_SINGLE_PROP || context)) {
        if (tg->object != TL_OWNER_SCENE) {
            ui_prop_label(TR("Propriedade"));
            changed |= path_combo("##path", s, tg);
        }
        // Blender's Path: any animatable property by its data path (animprop.h), e.g. data.energy, hide_render,
        // modifiers["Subdivision"].levels; "Copiar caminho de dados" in a field's menu gives it
        if (!tg->bone[0]) {
            char buf[TL_CURVE_PROP_LEN];
            snprintf(buf, sizeof buf, "%s", tg->channel == CH_PROP ? tg->prop : "");
            AnimPropRef r;
            bool bad = buf[0] && !rig_channel_ptr(s, tg->object, "", CH_PROP, buf) && !animprop_resolve(s, tg->object, buf, &r);
            ui_prop_label(TR("Caminho"));
            if (bad) igPushStyleColor_Vec4(ImGuiCol_Text, V4(1.0f, 0.45f, 0.4f, 1.0f));
            if (igInputText("##dpath", buf, sizeof buf, 0, NULL, NULL)) {
                tg->channel = CH_PROP;
                snprintf(tg->prop, sizeof tg->prop, "%s", buf);
                changed = true;
            }
            if (bad) igPopStyleColor(1);
            ui_tooltip(TR("O caminho de dados do Blender da propriedade lida (ex.: data.energy, hide_render, "
                          "modifiers[\"Subdivision\"].levels); o menu do botão direito de um campo copia o dele"),
                       -1);
        }
    }
    if (with_channel && v->type == DVAR_TRANSFORM) {
        static const char* tchan[DT_COUNT] = { N_("Localização X"), N_("Localização Y"), N_("Localização Z"), N_("Rotação X"),
                                            N_("Rotação Y"),     N_("Rotação Z"),     N_("Rotação W"),     N_("Escala X"),
                                            N_("Escala Y"),      N_("Escala Z"),      N_("Escala média") };
        const char* trn[DT_COUNT];
        for (int i = 0; i < DT_COUNT; i++) trn[i] = TR(tchan[i]);
        changed |= ui_prop_combo(TR("Canal"), &tg->transform, trn, DT_COUNT);
        if (tg->transform >= DT_ROT_X && tg->transform <= DT_ROT_W) {
            static const char* rm[DROT_COUNT] = { N_("Euler automático"), N_("Quatérnio"), N_("Swing e twist Y"), N_("Euler XYZ"),
                                                  N_("Euler XZY"), N_("Euler YXZ"), N_("Euler YZX"), N_("Euler ZXY"), N_("Euler ZYX"),
                                                  N_("Swing e twist X"), N_("Swing e twist Z") };
            const char* rmn[DROT_COUNT];
            for (int i = 0; i < DROT_COUNT; i++) rmn[i] = TR(rm[i]);
            changed |= ui_prop_combo(TR("Modo de rotação"), &v->rot_mode, rmn, DROT_COUNT);
        }
    }
    if (v->type == DVAR_TRANSFORM || v->type == DVAR_DISTANCE) {
        static const char* sp[DSPACE_COUNT] = { N_("Mundo"), N_("Transformação (canais)"), N_("Local"), N_("Pose (armature)") };
        const char* spn[DSPACE_COUNT];
        for (int i = 0; i < DSPACE_COUNT; i++) spn[i] = TR(sp[i]);
        changed |= ui_prop_combo(TR("Espaço"), &tg->space, spn, DSPACE_COUNT);
    }
    igPopID();
    return changed;
}

static void driver_curve_view(App* app, Driver* d, int di) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    FCurve* c = &d->curve;
    float raw = rig_driver_last_value(s, di);
    float x0 = -1.0f, x1 = 1.0f, y0 = -1.0f, y1 = 1.0f;
    for (int k = 0; k < c->count; k++) {
        x0 = fminf(x0, c->keys[k].frame);
        x1 = fmaxf(x1, c->keys[k].frame);
        y0 = fminf(y0, c->keys[k].value);
        y1 = fmaxf(y1, c->keys[k].value);
    }
    x0 = fminf(x0, raw);
    x1 = fmaxf(x1, raw);
    float mx = (x1 - x0) * 0.1f + 0.01f, my = (y1 - y0) * 0.1f + 0.01f;
    x0 -= mx, x1 += mx, y0 -= my, y1 += my;
    ImVec2_c p = igGetCursorScreenPos();
    float w = igGetContentRegionAvail().x, h = 150.0f * sc;
    igInvisibleButton("##dcurve", V2(w, h), ImGuiButtonFlags_MouseButtonLeft);
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), g_theme.region_bg, 3 * sc, 0);
#define CX(v) (p.x + ((v) - x0) / (x1 - x0) * w)
#define CY(v) (p.y + h - ((v) - y0) / (y1 - y0) * h)
    ImDrawList_AddLine(dl, V2(CX(0), p.y), V2(CX(0), p.y + h), COL32(255, 255, 255, 30), 1);
    ImDrawList_AddLine(dl, V2(p.x, CY(0)), V2(p.x + w, CY(0)), COL32(255, 255, 255, 30), 1);
    float prevx = 0, prevy = 0;
    for (int i = 0; i <= 64; i++) {
        float x = x0 + (x1 - x0) * (float)i / 64.0f, y = c->count ? fcurve_eval(c, x) : x;
        float px = CX(x), py = CY(y);
        if (i) ImDrawList_AddLine(dl, V2(prevx, prevy), V2(px, py), COL32(200, 120, 255, 255), 1.8f * sc);
        prevx = px, prevy = py;
    }
    for (int k = 0; k < c->count; k++)
        ImDrawList_AddCircleFilled(dl, V2(CX(c->keys[k].frame), CY(c->keys[k].value)), 4 * sc, COL32(255, 255, 255, 230), 10);
    ImDrawList_AddLine(dl, V2(CX(raw), p.y), V2(CX(raw), p.y + h), COL32(80, 160, 255, 200), 1.5f * sc);
    ImGuiIO* io = igGetIO_Nil();
    if (igIsItemHovered(0) && io->KeyCtrl && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
        float fx = x0 + (io->MousePos.x - p.x) / w * (x1 - x0), fy = y0 + (p.y + h - io->MousePos.y) / h * (y1 - y0);
        fcurve_insert_ex(c, fx, fy, INTERP_LINEAR, KEYTYPE_KEYFRAME);
        scene_update_world(s);
        undo_push(app, N_("Ponto da curva do driver"));
    }
#undef CX
#undef CY
    ui_tooltip(TR("Curva do driver: x = valor das variáveis, y = resultado. Ctrl+clique adiciona um ponto; a linha azul é o valor atual"), -1);
    if (ui_button(TR("Ponto no valor atual"), ICON_ADD, 0)) {
        float out = c->count ? fcurve_eval(c, raw) : raw;
        fcurve_insert_ex(c, raw, out, INTERP_LINEAR, KEYTYPE_KEYFRAME);
        undo_push(app, N_("Ponto da curva do driver"));
    }
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Limpar curva"), ICON_TRASH, 0) && c->count) {
        fcurve_free(c);
        scene_update_world(s);
        undo_push(app, N_("Limpar curva do driver"));
    }
    // the points as fields
    for (int k = 0; k < c->count; k++) {
        igPushID_Int(k);
        float xy[2] = { c->keys[k].frame, c->keys[k].value };
        igSetNextItemWidth(igGetContentRegionAvail().x - igGetFrameHeight() - 4 * sc);
        if (igDragFloat2("##pt", xy, 0.01f, 0.0f, 0.0f, "%.3f", 0)) {
            c->keys[k].frame = xy[0];
            c->keys[k].value = xy[1];
            fcurve_sort(c);
            scene_update_world(s);
        }
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Ponto da curva do driver"));
        igSameLine(0, 4 * sc);
        if (ui_icon_button("##ptrm", ICON_CLOSE, false, NULL)) {
            fcurve_delete_key(c, k);
            scene_update_world(s);
            undo_push(app, N_("Ponto da curva do driver"));
            igPopID();
            break;
        }
        igPopID();
    }
}

static void driver_settings(App* app, int di) {
    Scene* s = &app->scene;
    Driver* d = &s->rig.drivers[di];
    float sc = app->ui_scale;
    char lbl[160];
    rig_channel_label(s, d->object, d->bone, d->channel, d->prop, lbl, sizeof lbl);
    igTextUnformatted(lbl, NULL);
    igSeparator();
    if (ui_prop_check(TR("Ligado"), &d->enabled)) {
        rig_touch(s);
        undo_push(app, N_("Driver"));
    }
    static const char* types[DRIVER_TYPE_COUNT] = { N_("Média"), N_("Soma"), N_("Mínimo"), N_("Máximo"), N_("Expressão") };
    const char* tn[DRIVER_TYPE_COUNT];
    for (int i = 0; i < DRIVER_TYPE_COUNT; i++) tn[i] = TR(types[i]);
    if (ui_prop_combo(TR("Tipo"), &d->type, tn, DRIVER_TYPE_COUNT)) {
        rig_touch(s);
        undo_push(app, N_("Tipo do driver"));
    }
    if (d->type == DRIVER_EXPR) {
        ui_prop_label(TR("Expressão"));
        if (igInputText("##expr", d->expr, sizeof d->expr, 0, NULL, NULL)) rig_touch(s);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Expressão do driver"));
        ui_tooltip(TR("Como no Blender (sem Python): + - * / // % **, comparações, and / or / not, a if c else b, "
                      "min max abs clamp lerp smoothstep sin cos tan sqrt pow exp log floor ceil round radians degrees, "
                      "pi, frame e os nomes das variáveis"),
                   -1);
    }
    scene_update_world(s);
    const char* err = rig_driver_error(s, di);
    if (err) {
        igPushStyleColor_Vec4(ImGuiCol_Text, V4(1.0f, 0.45f, 0.4f, 1.0f));
        igTextWrapped("%s", err);
        igPopStyleColor(1);
    } else {
        float* out = rig_channel_ptr(s, d->object, d->bone, d->channel, d->prop);
        AnimPropRef ar; // any animatable property (animprop.h): its value in its own type
        float cv = out ? *out : (d->channel == CH_PROP && !d->bone[0] && animprop_resolve(s, d->object, d->prop, &ar) ? animprop_get(&ar) : 0.0f);
        igTextDisabled(TR("Valor: %.4f  →  canal: %.4f"), rig_driver_last_value(s, di), cv);
    }
    igSeparatorText(TR("Variáveis"));
    if (ui_dropdown_button("##addvar", ICON_ADD, TR("Adicionar variável"), igGetContentRegionAvail().x))
        igOpenPopup_Str("##addvar_pop", 0);
    static const char* const vtypes[] = { N_("Propriedade única"), N_("Canal de transformação"),
                                                   N_("Diferença de rotação"), N_("Distância"),
                                                   N_("Propriedade de contexto") };
    _Static_assert(sizeof vtypes / sizeof vtypes[0] == DVAR_TYPE_COUNT, "one name per driver variable type (#177)");
    if (igBeginPopup("##addvar_pop", 0)) {
        for (int t = 0; t < DVAR_TYPE_COUNT; t++)
            if (igMenuItem_Bool(TR(vtypes[t]), NULL, false, d->var_count < TL_DRIVER_VARS)) {
                rig_driver_var_add(s, di, t);
                undo_push(app, N_("Variável do driver"));
            }
        igEndPopup();
    }
    int remove = -1;
    for (int v = 0; v < d->var_count; v++) {
        DriverVar* var = &d->vars[v];
        igPushID_Int(v);
        char pid[32];
        snprintf(pid, sizeof pid, "##dvar%d", v);
        if (ui_panel_begin(pid, var->name, true, NULL)) {
            bool changed = false;
            ui_prop_label(TR("Nome"));
            igSetNextItemWidth(igGetContentRegionAvail().x - igGetFrameHeight() - 4 * sc);
            if (igInputText("##vname", var->name, sizeof var->name, 0, NULL, NULL)) changed = true;
            igSameLine(0, 4 * sc);
            if (ui_icon_button("##vrm", ICON_CLOSE, false, TR("Remover a variável"))) remove = v;
            const char* vt[DVAR_TYPE_COUNT];
            for (int i = 0; i < DVAR_TYPE_COUNT; i++) vt[i] = TR(vtypes[i]);
            int type = var->type;
            if (ui_prop_combo(TR("Tipo"), &type, vt, DVAR_TYPE_COUNT)) {
                var->type = type;
                if (type == DVAR_SINGLE_PROP && var->t[0].channel == CH_PROP && !var->t[0].prop[0]) var->t[0].channel = CH_LOC_X;
                for (int t = 1; t < 2; t++)
                    if (var->t[t].object < 0) var->t[t].object = var->t[0].object;
                changed = true;
            }
            int nt = var->type == DVAR_ROT_DIFF || var->type == DVAR_DISTANCE ? 2 : 1;
            for (int t = 0; t < nt; t++) {
                if (nt == 2) igSeparatorText(t ? TR("Alvo 2") : TR("Alvo 1"));
                changed |= target_ui(app, var, t, true);
            }
            igTextDisabled(TR("Valor: %.4f"), rig_driver_var_value(s, di, v));
            if (changed) rig_touch(s);
            if (igIsItemDeactivatedAfterEdit() || (changed && !igIsAnyItemActive())) undo_push(app, N_("Variável do driver"));
        }
        ui_panel_end();
        igPopID();
    }
    if (remove >= 0) {
        rig_driver_var_remove(s, di, remove);
        undo_push(app, N_("Remover variável"));
    }
    igSeparatorText(TR("Curva"));
    if (ui_prop_check(TR("Mapear pela curva"), &d->use_curve)) {
        rig_touch(s);
        undo_push(app, N_("Curva do driver"));
    }
    if (d->use_curve) driver_curve_view(app, d, di);
}

void ui_draw_driver_editor(App* app, bool only_selected) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    ImVec2_c avail = igGetContentRegionAvail();
    float list_w = fminf(280.0f * sc, avail.x * 0.4f);
    if (app->driver_active >= s->rig.driver_count) app->driver_active = -1;
    igBeginChild_Str("##drvlist", V2(list_w, avail.y), ImGuiChildFlags_Borders, 0);
    int shown = 0;
    for (int d = 0; d < s->rig.driver_count; d++) {
        const Driver* dr = &s->rig.drivers[d];
        if (only_selected && (dr->object < 0 || dr->object >= s->object_count || !s->objects[dr->object].selected) &&
            d != app->driver_active)
            continue;
        char lbl[160];
        rig_channel_label(s, dr->object, dr->bone, dr->channel, dr->prop, lbl, sizeof lbl);
        igPushID_Int(d);
        bool err = rig_driver_error(s, d) != NULL;
        if (err) igPushStyleColor_Vec4(ImGuiCol_Text, V4(1.0f, 0.45f, 0.4f, 1.0f));
        else if (!dr->enabled) igPushStyleColor_Vec4(ImGuiCol_Text, igGetStyle()->Colors[ImGuiCol_TextDisabled]);
        if (igSelectable_Bool(lbl, app->driver_active == d, 0, V2(0, 0))) app->driver_active = d;
        if (err || !dr->enabled) igPopStyleColor(1);
        igPopID();
        shown++;
    }
    if (!shown) igTextWrapped(TR("Nenhum driver. Clique com o botão direito num campo (propriedade, influência, "
                                 "localização...) > Adicionar driver."));
    igEndChild();
    igSameLine(0, 4 * sc);
    igBeginChild_Str("##drvset", V2(0, avail.y), ImGuiChildFlags_None, 0);
    if (app->driver_active >= 0 && app->driver_active < s->rig.driver_count) {
        driver_settings(app, app->driver_active);
        igSpacing();
        if (ui_button(TR("Remover este driver"), ICON_TRASH, 0)) {
            rig_driver_remove(s, app->driver_active);
            app->driver_active = -1;
            undo_push(app, N_("Remover driver"));
        }
    } else {
        igTextDisabled(TR("Escolha um driver na lista."));
    }
    if (rig_cycle_count(s)) {
        igSpacing();
        igPushStyleColor_Vec4(ImGuiCol_Text, V4(1.0f, 0.45f, 0.4f, 1.0f));
        igTextWrapped(TR("Dependência circular: %s"), rig_cycle_text(s));
        igPopStyleColor(1);
    }
    igEndChild();
}
