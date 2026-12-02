// The Lighting workspace's UI (app_lighting.h, light.h): the Light Editor (a table of every light, edited one by one
// or all the selected at once, light groups and the mixer, light linking), the light's extra properties, the 3D view's
// lighting tools, previews and HUD, the Add menu's presets and rigs, and the final render's Light Mixer.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#include "image_read.h"
#include "app.h"
#include "app_lighting.h"
#include "collection.h"
#include "colormgmt.h"
#include "i18n.h"
#include "light.h"
#include "platform.h"
#include "ui.h"

static void undo_after(App* app, const char* label) {
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, label);
}

static const char* const k_types[4] = { N_("Pontual"), N_("Sol"), N_("Holofote"), N_("Área") };
static const IconId k_type_icons[4] = { ICON_LIGHT_POINT, ICON_LIGHT_SUN, ICON_LIGHT_SPOT, ICON_LIGHT_AREA };

static ImU32 col32(float r, float g, float b, float a) {
    return igColorConvertFloat4ToU32(V4(r, g, b, a));
}

// --- Pieces shared by the editor and Properties ---------------------------------------------------------------------------

// A combo of the scene's collections (+ 1, 0: everything). True when changed.
static bool coll_combo(App* app, const char* id, int* coll_plus_one) {
    Scene* s = &app->scene;
    const char* cur = *coll_plus_one > 0 ? scene_coll_name(s, *coll_plus_one - 1) : TR("Todos os objetos");
    bool changed = false;
    if (igBeginCombo(id, cur, 0)) {
        if (igSelectable_Bool(TR("Todos os objetos"), *coll_plus_one == 0, 0, V2(0, 0))) {
            *coll_plus_one = 0;
            changed = true;
        }
        for (int c = 0; c < s->colls.count; c++) {
            igPushID_Int(c);
            if (igSelectable_Bool(scene_coll_name(s, c), *coll_plus_one == c + 1, 0, V2(0, 0))) {
                *coll_plus_one = c + 1;
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    return changed;
}

// A combo of the light groups (+ 1, 0: none), with "New group". True when changed.
static bool group_combo(App* app, const char* id, int* group_plus_one) {
    SceneLighting* L = &app->scene.lighting;
    const char* cur = *group_plus_one > 0 && *group_plus_one <= L->group_count ? L->groups[*group_plus_one - 1].name : "—";
    bool changed = false;
    if (igBeginCombo(id, cur, 0)) {
        if (igSelectable_Bool("—", *group_plus_one == 0, 0, V2(0, 0))) {
            *group_plus_one = 0;
            changed = true;
        }
        for (int g = 0; g < L->group_count; g++) {
            igPushID_Int(g);
            if (igSelectable_Bool(L->groups[g].name, *group_plus_one == g + 1, 0, V2(0, 0))) {
                *group_plus_one = g + 1;
                changed = true;
            }
            igPopID();
        }
        igSeparator();
        if (igSelectable_Bool(TR("Novo grupo"), false, 0, V2(0, 0))) {
            int g = lighting_group_add(L, "Lightgroup");
            if (g >= 0) {
                *group_plus_one = g + 1;
                changed = true;
            }
        }
        igEndCombo();
    }
    return changed;
}

// The gobo picker: none, a generated pattern, or a file.
static bool gobo_picker(App* app, LightSettings* lx) {
    Scene* s = &app->scene;
    const char* path = lighting_file_path(s, lx->gobo);
    int pattern = -1, count = 4;
    float soft = 0.05f;
    char label[96] = "—";
    if (path && lighting_gobo_is_key(path)) {
        sscanf(path + 5, "%d:%d:%f", &pattern, &count, &soft);
        snprintf(label, sizeof label, "%s", TR(lighting_gobo_pattern_name(pattern)));
    } else if (path) {
        const char* slash = strrchr(path, '/');
        const char* bs = strrchr(path, '\\');
        if (bs && (!slash || bs > slash)) slash = bs;
        snprintf(label, sizeof label, "%s", slash ? slash + 1 : path);
    }
    bool changed = false;
    if (igBeginCombo("##gobo", label, 0)) {
        if (igSelectable_Bool("—", lx->gobo == 0, 0, V2(0, 0))) {
            lx->gobo = 0;
            changed = true;
        }
        for (int p = 0; p < GOBO_PATTERN_COUNT; p++) {
            igPushID_Int(p);
            if (igSelectable_Bool(TR(lighting_gobo_pattern_name(p)), p == pattern, 0, V2(0, 0))) {
                char key[64];
                lighting_gobo_key(key, sizeof key, p, p == GOBO_RING ? 4 : p == GOBO_LEAVES ? 3 : 4, p == GOBO_SOFTBOX ? 0.2f : 0.05f);
                int f = lighting_file_add(&s->lighting, key, LIGHT_FILE_GOBO);
                if (f >= 0) lx->gobo = f + 1;
                changed = true;
            }
            igPopID();
        }
        igSeparator();
        if (igSelectable_Bool(TR("Imagem..."), false, 0, V2(0, 0))) {
            char file[1024] = "";
            if (platform_file_dialog_ext(app->window, false, TR("Imagens"), image_extensions_filter(), file, sizeof file)) {
                int f = lighting_file_add(&s->lighting, file, LIGHT_FILE_GOBO);
                if (f >= 0) lx->gobo = f + 1;
                changed = true;
            }
        }
        igEndCombo();
    }
    if (pattern >= 0) { // the pattern's count and softness
        int c2 = count;
        float s2 = soft;
        igSetNextItemWidth(igGetContentRegionAvail().x * 0.5f);
        bool a = igDragInt("##gcount", &c2, 0.1f, 1, 32, TR("%d divisões"), 0);
        igSameLine(0, 4 * ui_s());
        igSetNextItemWidth(-1);
        bool b = ui_slider_float("##gsoft", &s2, 0.0f, 1.0f, TR("suavidade %.2f"));
        if (a || b) {
            char key[64];
            lighting_gobo_key(key, sizeof key, pattern, c2, s2);
            int f = lighting_file_add(&s->lighting, key, LIGHT_FILE_GOBO);
            if (f >= 0) lx->gobo = f + 1;
            changed = true;
        }
    }
    return changed;
}

// An IES profile's polar plot (the planes of 0 and 90 degrees around the light), the light pointing down.
static void ies_plot(const IesProfile* p, float size) {
    ImVec2_c o = igGetCursorScreenPos();
    ImDrawList* dl = igGetWindowDrawList();
    float r = size * 0.5f - 4.0f;
    ImVec2_c c = V2(o.x + size * 0.5f, o.y + 6.0f);
    ImDrawList_AddRectFilled(dl, o, V2(o.x + size, o.y + size * 0.62f), col32(0.08f, 0.08f, 0.09f, 1), 4.0f, 0);
    for (int k = 1; k <= 3; k++) ImDrawList_AddCircle(dl, c, r * k / 3.0f, col32(1, 1, 1, 0.08f), 48, 1.0f);
    ImU32 cols[2] = { col32(1.0f, 0.75f, 0.3f, 1), col32(0.4f, 0.75f, 1.0f, 0.9f) };
    for (int plane = 0; plane < 2; plane++) {
        ImVec2_c pts[73];
        for (int i = 0; i <= 72; i++) {
            float a = (i / 72.0f - 0.5f) * TL_PI * 2.0f; // -180..180 degrees from straight down
            float sa = sinf(a), ca = cosf(a);
            vec3 d = plane == 0 ? v3(sa, 0.0f, -ca) : v3(0.0f, sa, -ca);
            float v = p->peak > 0.0f ? ies_eval(p, d) / p->peak : 0.0f;
            pts[i] = V2(c.x + sa * v * r, c.y + ca * v * r);
        }
        ImDrawList_AddPolyline(dl, pts, 73, cols[plane], 1.5f, 0);
    }
    igDummy(V2(size, size * 0.62f));
}

static void ies_picker(App* app, LightSettings* lx) {
    Scene* s = &app->scene;
    const char* path = lighting_file_path(s, lx->ies);
    char label[96] = "—";
    if (path) {
        const char* slash = strrchr(path, '/');
        const char* bs = strrchr(path, '\\');
        if (bs && (!slash || bs > slash)) slash = bs;
        snprintf(label, sizeof label, "%s", slash ? slash + 1 : path);
    }
    float w = igGetContentRegionAvail().x;
    igSetNextItemWidth(w - igGetFrameHeight() * 2.0f - 8 * ui_s());
    if (igBeginCombo("##ies", label, 0)) {
        if (igSelectable_Bool("—", lx->ies == 0, 0, V2(0, 0))) {
            lx->ies = 0;
            undo_push(app, N_("Perfil IES"));
        }
        for (int i = 0; i < s->lighting.file_count; i++) {
            if (s->lighting.files[i].kind != LIGHT_FILE_IES) continue;
            igPushID_Int(i);
            const char* p = s->lighting.files[i].path;
            const char* sl = strrchr(p, '/');
            const char* b = strrchr(p, '\\');
            if (b && (!sl || b > sl)) sl = b;
            if (igSelectable_Bool(sl ? sl + 1 : p, lx->ies == i + 1, 0, V2(0, 0))) {
                lx->ies = i + 1;
                undo_push(app, N_("Perfil IES"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSameLine(0, 4 * ui_s());
    if (ui_icon_button("##iesopen", ICON_FILE_OPEN, false, TR("Abrir um perfil IES (.ies)"))) {
        char file[1024] = "";
        if (platform_file_dialog_ext(app->window, false, TR("Perfis IES (.ies)"), "ies", file, sizeof file)) {
            char err[256] = "";
            IesProfile p;
            if (!ies_load(file, &p, err, sizeof err)) {
                app_set_status(app, TR("IES: %s"), TR(err));
            } else {
                ies_free(&p);
                lighting_ies_reload(file);
                int f = lighting_file_add(&s->lighting, file, LIGHT_FILE_IES);
                if (f >= 0) lx->ies = f + 1;
                undo_push(app, N_("Perfil IES"));
            }
        }
    }
    igSameLine(0, 2 * ui_s());
    if (ui_icon_button("##iesreload", ICON_UNDO, false, TR("Recarregar o arquivo"))) lighting_ies_reload(path);
    const IesProfile* p = path ? lighting_ies_get(path) : NULL;
    if (path && !p) igTextColored(V4(1, 0.4f, 0.3f, 1), "%s", TR("Não foi possível ler o perfil."));
    if (p) {
        ies_plot(p, fminf(igGetContentRegionAvail().x, 200 * ui_s()));
        if (igCheckbox(TR("Normalizar (pico = a intensidade da luz)"), &lx->ies_normalize)) undo_push(app, N_("Perfil IES"));
    }
}

// --- Properties > Light: the extras ---------------------------------------------------------------------------------------

void ui_light_extra_panel(App* app, Object* o) {
    Scene* s = &app->scene;
    LightSettings* lx = &o->lx;
    int type = o->light_type >= LIGHT_POINT && o->light_type <= LIGHT_AREA ? o->light_type : LIGHT_POINT;
    float lw = igGetFontSize() * 7.5f;
#define ROW(label) (igAlignTextToFramePadding(), igTextUnformatted(label, NULL), igSameLine(lw, -1.0f), igSetNextItemWidth(-1.0f))
    if (ui_panel_begin("lt_color", TR("Temperatura e exposição"), true, NULL)) {
        if (igCheckbox(TR("Temperatura"), &lx->use_temperature)) {
            if (lx->temperature <= 0.0f) lx->temperature = 6500.0f;
            undo_push(app, N_("Temperatura da luz"));
        }
        igSameLine(lw, -1.0f);
        float bb[3];
        lighting_blackbody(lx->temperature, bb);
        float m = fmaxf(bb[0], fmaxf(bb[1], bb[2]));
        ImVec4_c sw = V4(bb[0] / m, bb[1] / m, bb[2] / m, 1);
        igColorButton("##bb", sw, ImGuiColorEditFlags_NoTooltip, V2(igGetFrameHeight(), igGetFrameHeight()));
        igSameLine(0, 4 * ui_s());
        igSetNextItemWidth(-1);
        igBeginDisabled(!lx->use_temperature);
        igDragFloat("##temp", &lx->temperature, 10.0f, 800.0f, 20000.0f, "%.0f K", ImGuiSliderFlags_AlwaysClamp);
        undo_after(app, N_("Temperatura da luz"));
        igEndDisabled();
        ROW(TR("Exposição"));
        igDragFloat("##exposure", &lx->exposure, 0.01f, -32.0f, 32.0f, "%.2f EV", 0);
        undo_after(app, N_("Exposição da luz"));
        double area = lighting_light_area(o);
        double eff = lighting_light_power(o);
        if (type != LIGHT_SUN)
            igTextDisabled(TR("Efetiva: %.1f W  |  %.0f lm  |  %.1f %s"), eff, lighting_watts_to_unit(eff, LUNIT_LUMEN, type, area),
                           lighting_watts_to_unit(eff, LUNIT_CANDELA, type, area), lighting_unit_name(LUNIT_CANDELA, type));
        else
            igTextDisabled(TR("Efetiva: %.2f W/m²  |  %.0f lux  |  EV100 %.1f"), eff, lighting_watts_to_unit(eff, LUNIT_LUMEN, type, area),
                           lighting_watts_to_unit(eff, LUNIT_EV, type, area));
        if (type != LIGHT_SUN && igCheckbox(TR("Normalizar"), &lx->normalize)) undo_push(app, N_("Normalizar luz"));
        if (type != LIGHT_SUN && igIsItemHovered(0))
            ui_tooltip(TR("Desligado: o tamanho muda o brilho (a área emite a potência por m²)"), -1);
        if (igCheckbox(TR("Sombras"), &lx->cast_shadow)) undo_push(app, N_("Sombras da luz"));
        if (type == LIGHT_AREA) {
            ROW(TR("Spread"));
            float deg = TL_RAD2DEG(lx->spread);
            if (igDragFloat("##spread", &deg, 0.5f, 1.0f, 180.0f, "%.1f°", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE)) lx->spread = TL_DEG2RAD(deg);
            undo_after(app, N_("Spread da luz"));
            if (igCheckbox(TR("Portal do mundo"), &lx->portal)) undo_push(app, N_("Portal"));
            if (igIsItemHovered(0)) ui_tooltip(TR("Ponha em janelas e portas: o céu entra por ela com muito menos ruído"), -1);
        }
    }
    ui_panel_end();
    if (type != LIGHT_SUN && ui_panel_begin("lt_ies", TR("Perfil IES"), lx->ies > 0, NULL)) ies_picker(app, lx);
    else if (type == LIGHT_SUN && ui_panel_begin("lt_ies", TR("Perfil IES"), false, NULL)) igTextDisabled("%s", TR("Sóis não têm perfil IES."));
    ui_panel_end();
    if (ui_panel_begin("lt_gobo", TR("Gobo"), lx->gobo > 0, NULL)) {
        igSetNextItemWidth(-1);
        if (gobo_picker(app, lx)) undo_push(app, N_("Gobo"));
        if (lx->gobo > 0) {
            ROW(type == LIGHT_SUN ? TR("Tamanho (m)") : TR("Escala"));
            igDragFloat("##gscale", &lx->gobo_scale, 0.01f, 0.01f, 1000.0f, "%.2f", 0);
            undo_after(app, N_("Gobo"));
            ROW(TR("Rotação"));
            float deg = TL_RAD2DEG(lx->gobo_rotation);
            if (igDragFloat("##grot", &deg, 0.5f, -360.0f, 360.0f, "%.1f°", 0)) lx->gobo_rotation = TL_DEG2RAD(deg);
            undo_after(app, N_("Gobo"));
        }
    }
    ui_panel_end();
    if (ui_panel_begin("lt_link", TR("Grupo e linking"), lx->group > 0 || lx->receivers > 0 || lx->blockers > 0, NULL)) {
        ROW(TR("Grupo de luz"));
        if (group_combo(app, "##lgroup", &lx->group)) undo_push(app, N_("Grupo de luz"));
        ROW(TR("Ilumina"));
        if (coll_combo(app, "##recv", &lx->receivers)) undo_push(app, N_("Receptores da luz"));
        if (lx->receivers > 0) {
            igSetCursorPosX(igGetCursorPosX() + lw);
            if (igCheckbox(TR("Todos menos a coleção##rx"), &lx->receivers_exclude)) undo_push(app, N_("Receptores da luz"));
        }
        ROW(TR("Sombras de"));
        if (coll_combo(app, "##block", &lx->blockers)) undo_push(app, N_("Bloqueadores da luz"));
        if (lx->blockers > 0) {
            igSetCursorPosX(igGetCursorPosX() + lw);
            if (igCheckbox(TR("Todos menos a coleção##bx"), &lx->blockers_exclude)) undo_push(app, N_("Bloqueadores da luz"));
        }
        if (igButton(TR("Iluminar só a seleção"), V2(igGetContentRegionAvail().x * 0.5f - 2, 0))) app_lighting_link_selected(app, false);
        igSameLine(0, 4);
        if (igButton(TR("Sombras só da seleção"), V2(-1, 0))) app_lighting_link_selected(app, true);
    }
    ui_panel_end();
    if (ui_panel_begin("lt_aim", TR("Mirar"), false, NULL)) {
        if (lx->has_target) igText(TR("Alvo: %.2f, %.2f, %.2f"), lx->target.x, lx->target.y, lx->target.z);
        else igTextDisabled("%s", TR("Sem alvo"));
        if (igButton(TR("Mirar no objeto ativo / cursor"), V2(-1, 0))) app_lighting_aim_selected(app);
        if (igButton(TR("Luz da vista"), V2(igGetContentRegionAvail().x * 0.5f - 2, 0))) app_lighting_light_from_view(app);
        igSameLine(0, 4);
        igBeginDisabled(!lx->has_target);
        if (igButton(TR("Esquecer o alvo"), V2(-1, 0))) {
            lx->has_target = false;
            undo_push(app, N_("Mirar luz"));
        }
        igEndDisabled();
    }
    ui_panel_end();
    (void)s;
#undef ROW
}

// The Object tab of any emitter (a mesh with an emissive material): its light group and linking.
void ui_object_lighting_panel(App* app, Object* o) {
    if (o->type == OBJ_LIGHT || !object_has_mesh(o)) return;
    if (!ui_panel_begin("obj_lighting", TR("Iluminação"), o->lx.group > 0 || o->lx.receivers > 0, NULL)) {
        ui_panel_end();
        return;
    }
    float lw = igGetFontSize() * 7.5f;
    igAlignTextToFramePadding();
    igTextUnformatted(TR("Grupo de luz"), NULL);
    igSameLine(lw, -1);
    igSetNextItemWidth(-1);
    if (group_combo(app, "##ogroup", &o->lx.group)) undo_push(app, N_("Grupo de luz"));
    igAlignTextToFramePadding();
    igTextUnformatted(TR("Ilumina"), NULL);
    igSameLine(lw, -1);
    igSetNextItemWidth(-1);
    if (coll_combo(app, "##orecv", &o->lx.receivers)) undo_push(app, N_("Receptores da luz"));
    igTextDisabled("%s", TR("Vale quando o material emite luz."));
    ui_panel_end();
}

// --- Light Editor ----------------------------------------------------------------------------------------------------------

static bool name_match(const char* name, const char* filter) { return !filter[0] || ui_search_match(name, filter); }

// What an edit of light `src` does to the other selected lights (Maya's Light Editor: the selection moves together).
typedef enum BatchField {
    BF_ON, BF_SOLO, BF_COLOR, BF_TEMP, BF_POWER, BF_EXPOSURE, BF_SIZE, BF_SPREAD, BF_SHADOW, BF_GROUP, BF_TYPE
} BatchField;

static void batch(App* app, int src, int field, float old_value) {
    Scene* s = &app->scene;
    Object* a = &s->objects[src];
    if (!a->selected) return;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (i == src || !o->selected || o->type != OBJ_LIGHT) continue;
        switch (field) {
        case BF_ON: o->hide_render = a->hide_render; break;
        case BF_SOLO: o->lx.solo = a->lx.solo; break;
        case BF_COLOR: memcpy(o->light_color, a->light_color, sizeof o->light_color); break;
        case BF_TEMP:
            o->lx.use_temperature = a->lx.use_temperature;
            o->lx.temperature = a->lx.temperature;
            break;
        case BF_POWER: // relative: every light keeps its share
            if (old_value > 0.0f) o->light_power_w *= a->light_power_w / old_value;
            break;
        case BF_EXPOSURE: o->lx.exposure += a->lx.exposure - old_value; break;
        case BF_SIZE:
            if (old_value > 0.0f) {
                float k = (o->light_type == a->light_type ? 1.0f : 1.0f);
                float r = (a->light_type == LIGHT_AREA ? a->light_size : a->light_type == LIGHT_SUN ? a->light_angle : a->light_radius) / old_value * k;
                if (o->light_type == LIGHT_AREA) {
                    o->light_size *= r;
                    o->light_size_y *= r;
                } else if (o->light_type == LIGHT_SUN) {
                    o->light_angle *= r;
                } else {
                    o->light_radius *= r;
                }
            }
            break;
        case BF_SPREAD:
            if (o->light_type == LIGHT_AREA && a->light_type == LIGHT_AREA) o->lx.spread = a->lx.spread;
            if (o->light_type == LIGHT_SPOT && a->light_type == LIGHT_SPOT) o->light_spot_size = a->light_spot_size;
            break;
        case BF_SHADOW: o->lx.cast_shadow = a->lx.cast_shadow; break;
        case BF_GROUP: o->lx.group = a->lx.group; break;
        case BF_TYPE: o->light_type = a->light_type; break;
        }
    }
}

static void select_row(App* app, int i) {
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    LightingApp* L = app_lighting(app);
    if (io->KeyShift && L && L->anchor >= 0 && L->anchor < s->object_count) {
        int a = L->anchor < i ? L->anchor : i, b = L->anchor < i ? i : L->anchor;
        for (int k = a; k <= b; k++)
            if (s->objects[k].type == OBJ_LIGHT) s->objects[k].selected = true;
    } else if (io->KeyCtrl) {
        s->objects[i].selected = !s->objects[i].selected;
    } else {
        scene_select_only(s, i);
    }
    s->active = i;
    if (L) L->anchor = i;
}

static void unit_combo(App* app) {
    SceneLighting* L = &app->scene.lighting;
    static const char* const names[LUNIT_COUNT] = { N_("Watts"), N_("Lúmens / lux"), N_("Candela / nit / lux"), N_("EV") };
    const char* items[LUNIT_COUNT];
    for (int i = 0; i < LUNIT_COUNT; i++) items[i] = TR(names[i]);
    igSetNextItemWidth(130 * ui_s());
    igCombo_Str_arr("##unit", &L->unit, items, LUNIT_COUNT, -1);
    if (igIsItemHovered(0)) ui_tooltip(TR("Unidade da intensidade (683 lm/W, como o glTF do Blender)"), -1);
}

static void add_menu(App* app) {
    if (ui_begin_menu(ICON_LIGHT, TR("Luz"), true)) {
        for (int t = LIGHT_POINT; t <= LIGHT_AREA; t++)
            if (ui_menu_item(k_type_icons[t], TR(k_types[t]), -1, false, true)) app_add_light(app, t);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_LT_SOFTBOX, TR("Predefinições"), true)) {
        for (int p = 0; p < LPRESET_COUNT; p++)
            if (ui_menu_item(p >= LPRESET_SUN_GOLDEN && p <= LPRESET_SUN_NOON ? ICON_LIGHT_SUN : p == LPRESET_SKY_PORTAL ? ICON_LT_PORTAL : ICON_LT_SOFTBOX,
                             TR(lighting_preset_name(p)), -1, false, true))
                app_lighting_add_preset(app, p);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_LT_RIG, TR("Rigs de luz"), true)) {
        for (int r = 0; r < LRIG_COUNT; r++) {
            if (ui_menu_item(ICON_LT_RIG, TR(lighting_rig_name(r)), -1, false, true)) app_lighting_add_rig(app, r);
            if (igIsItemHovered(0)) ui_tooltip(TR(lighting_rig_description(r)), -1);
        }
        ui_end_menu();
    }
}

static void lights_tab(App* app) {
    Scene* s = &app->scene;
    SceneLighting* SL = &s->lighting;
    LightingApp* LA = app_lighting(app);
    float sc = ui_s();
    int unit = SL->unit;
    ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
                         ImGuiTableFlags_SizingFixedFit;
    if (!igBeginTable("##lights", 12, tf, V2(0, 0), 0)) return;
    igTableSetupScrollFreeze(3, 1);
    igTableSetupColumn(TR("Lig."), ImGuiTableColumnFlags_WidthFixed, 26 * sc, 0);
    igTableSetupColumn("S", ImGuiTableColumnFlags_WidthFixed, 22 * sc, 0);
    igTableSetupColumn(TR("Nome"), ImGuiTableColumnFlags_WidthFixed, 150 * sc, 0);
    igTableSetupColumn(TR("Tipo"), ImGuiTableColumnFlags_WidthFixed, 34 * sc, 0);
    igTableSetupColumn(TR("Cor"), ImGuiTableColumnFlags_WidthFixed, 28 * sc, 0);
    igTableSetupColumn(TR("Temperatura"), ImGuiTableColumnFlags_WidthFixed, 110 * sc, 0);
    igTableSetupColumn(TR("Intensidade"), ImGuiTableColumnFlags_WidthFixed, 120 * sc, 0);
    igTableSetupColumn(TR("Exposição"), ImGuiTableColumnFlags_WidthFixed, 80 * sc, 0);
    igTableSetupColumn(TR("Tamanho"), ImGuiTableColumnFlags_WidthFixed, 80 * sc, 0);
    igTableSetupColumn(TR("Spread / cone"), ImGuiTableColumnFlags_WidthFixed, 90 * sc, 0);
    igTableSetupColumn(TR("Sombra"), ImGuiTableColumnFlags_WidthFixed, 46 * sc, 0);
    igTableSetupColumn(TR("Grupo"), ImGuiTableColumnFlags_WidthStretch, 1.0f, 0);
    igTableHeadersRow();
    LightAovMap plan;
    lighting_aov_plan(s, SL->live_viewport, &plan);
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (o->type != OBJ_LIGHT || !name_match(o->name, LA ? LA->filter : "")) continue;
        int type = o->light_type >= LIGHT_POINT && o->light_type <= LIGHT_AREA ? o->light_type : LIGHT_POINT;
        igPushID_Int(i);
        igTableNextRow(0, 0);
        if (o->selected) igTableSetBgColor(ImGuiTableBgTarget_RowBg1, i == s->active ? theme_with_alpha(g_theme.sel, 0.55f) : theme_with_alpha(g_theme.sel, 0.28f), -1);
        // on / solo
        igTableNextColumn();
        bool on = !o->hide_render;
        if (ui_icon_button("##on", on ? ICON_RENDER_ON : ICON_RENDER_OFF, false, TR("Ligada no render (desligar não apaga a luz)"))) {
            o->hide_render = on;
            batch(app, i, BF_ON, 0);
            undo_push(app, N_("Ligar luz"));
        }
        igTableNextColumn();
        if (ui_icon_button("##solo", ICON_LT_SOLO, o->lx.solo, TR("Solo: só as luzes com solo"))) {
            o->lx.solo = !o->lx.solo;
            batch(app, i, BF_SOLO, 0);
            undo_push(app, N_("Solo da luz"));
        }
        // name (selects)
        igTableNextColumn();
        bool live = false;
        for (int c = 0; plan.mode == LMIX_LIGHTS && c < plan.count; c++) live |= plan.object[c] == i;
        char label[TL_NAME_LEN + 8];
        snprintf(label, sizeof label, "%s%s", o->name, live ? "" : "");
        if (igSelectable_Bool(label, o->selected, ImGuiSelectableFlags_AllowDoubleClick, V2(0, 0))) select_row(app, i);
        if (igIsItemHovered(0))
            ui_tooltip(live ? TR("Remixada ao vivo: potência, cor e liga/desliga sem renderizar de novo") : TR("Clique seleciona; Ctrl alterna; Shift seleciona um intervalo"), -1);
        // type
        igTableNextColumn();
        if (ui_icon_button("##type", k_type_icons[type], false, TR(k_types[type]))) igOpenPopup_Str("##typemenu", 0);
        if (igBeginPopup("##typemenu", 0)) {
            for (int t = LIGHT_POINT; t <= LIGHT_AREA; t++)
                if (ui_menu_item(k_type_icons[t], TR(k_types[t]), -1, t == type, true)) {
                    o->light_type = t;
                    batch(app, i, BF_TYPE, 0);
                    undo_push(app, N_("Tipo de luz"));
                }
            igEndPopup();
        }
        // color
        igTableNextColumn();
        if (igColorEdit3("##col", o->light_color, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) batch(app, i, BF_COLOR, 0);
        undo_after(app, N_("Cor da luz"));
        // temperature
        igTableNextColumn();
        if (igCheckbox("##ut", &o->lx.use_temperature)) {
            if (o->lx.temperature <= 0.0f) o->lx.temperature = 6500.0f;
            batch(app, i, BF_TEMP, 0);
            undo_push(app, N_("Temperatura da luz"));
        }
        igSameLine(0, 2 * sc);
        igSetNextItemWidth(-1);
        igBeginDisabled(!o->lx.use_temperature);
        if (igDragFloat("##t", &o->lx.temperature, 10.0f, 800.0f, 20000.0f, "%.0f K", ImGuiSliderFlags_AlwaysClamp)) batch(app, i, BF_TEMP, 0);
        undo_after(app, N_("Temperatura da luz"));
        igEndDisabled();
        // intensity in the unit
        igTableNextColumn();
        double area = lighting_light_area(o);
        double v = lighting_watts_to_unit(o->light_power_w, unit, type, area);
        float fv = (float)v, old = o->light_power_w;
        char fmt[32];
        snprintf(fmt, sizeof fmt, "%%.%df %s", unit == LUNIT_EV ? 2 : (fabs(v) < 10.0 ? 2 : 0), lighting_unit_name(unit, type));
        igSetNextItemWidth(-1);
        float speed = unit == LUNIT_EV ? 0.02f : fmaxf(fabsf(fv) * 0.005f, 0.01f);
        if (igDragFloat("##pw", &fv, speed, unit == LUNIT_EV ? -50.0f : 0.0f, 1e9f, fmt, 0)) {
            o->light_power_w = (float)fmax(lighting_unit_to_watts(fv, unit, type, area), 0.0);
            batch(app, i, BF_POWER, old);
        }
        undo_after(app, N_("Potência da luz"));
        // exposure
        igTableNextColumn();
        float oe = o->lx.exposure;
        igSetNextItemWidth(-1);
        if (igDragFloat("##ex", &o->lx.exposure, 0.01f, -32.0f, 32.0f, "%.2f EV", 0)) batch(app, i, BF_EXPOSURE, oe);
        undo_after(app, N_("Exposição da luz"));
        // size
        igTableNextColumn();
        igSetNextItemWidth(-1);
        if (type == LIGHT_AREA) {
            float os = o->light_size;
            if (igDragFloat("##sz", &o->light_size, 0.01f, 0.0f, 1000.0f, "%.2f m", 0)) batch(app, i, BF_SIZE, os);
        } else if (type == LIGHT_SUN) {
            float os = o->light_angle, deg = TL_RAD2DEG(o->light_angle);
            if (igDragFloat("##sz", &deg, 0.05f, 0.0f, 180.0f, "%.2f°", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE)) {
                o->light_angle = TL_DEG2RAD(deg);
                batch(app, i, BF_SIZE, os);
            }
        } else {
            float os = o->light_radius;
            if (igDragFloat("##sz", &o->light_radius, 0.005f, 0.0f, 100.0f, "%.3f m", 0)) batch(app, i, BF_SIZE, os);
        }
        undo_after(app, N_("Tamanho da luz"));
        // spread / cone
        igTableNextColumn();
        igSetNextItemWidth(-1);
        if (type == LIGHT_AREA) {
            float deg = TL_RAD2DEG(o->lx.spread);
            if (igDragFloat("##sp", &deg, 0.5f, 1.0f, 180.0f, "%.0f°", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE)) {
                o->lx.spread = TL_DEG2RAD(deg);
                batch(app, i, BF_SPREAD, 0);
            }
            undo_after(app, N_("Spread da luz"));
        } else if (type == LIGHT_SPOT) {
            float deg = TL_RAD2DEG(o->light_spot_size);
            if (igDragFloat("##sp", &deg, 0.5f, 1.0f, 180.0f, "%.0f°", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE)) {
                o->light_spot_size = TL_DEG2RAD(deg);
                batch(app, i, BF_SPREAD, 0);
            }
            undo_after(app, N_("Tamanho do holofote"));
        } else {
            igTextDisabled("—");
        }
        // shadow
        igTableNextColumn();
        if (igCheckbox("##sh", &o->lx.cast_shadow)) {
            batch(app, i, BF_SHADOW, 0);
            undo_push(app, N_("Sombras da luz"));
        }
        // group
        igTableNextColumn();
        igSetNextItemWidth(-1);
        if (group_combo(app, "##grp", &o->lx.group)) {
            batch(app, i, BF_GROUP, 0);
            undo_push(app, N_("Grupo de luz"));
        }
        igPopID();
    }
    // The World: its color, strength and light group
    igTableNextRow(0, 0);
    igTableNextColumn();
    igTableNextColumn();
    igTableNextColumn();
    igTextColored(V4(0.6f, 0.8f, 1.0f, 1), "%s", TR("Mundo"));
    igTableNextColumn();
    ui_icon(ICON_WORLD, g_theme.icon);
    igTableNextColumn();
    RenderSettings* rs = &s->render;
    igColorEdit3("##wcol", rs->world_color, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
    undo_after(app, N_("Cor do mundo"));
    igTableNextColumn();
    igTableNextColumn();
    igSetNextItemWidth(-1);
    igDragFloat("##wstr", &rs->world_strength, 0.01f, 0.0f, 1e6f, TR("%.2f força"), 0);
    undo_after(app, N_("Força do mundo"));
    for (int c = 0; c < 4; c++) igTableNextColumn();
    igTableNextColumn();
    igSetNextItemWidth(-1);
    if (group_combo(app, "##wgrp", &SL->world_group)) undo_push(app, N_("Grupo de luz"));
    igEndTable();
}

static void groups_tab(App* app) {
    Scene* s = &app->scene;
    SceneLighting* L = &s->lighting;
    float sc = ui_s();
    static const char* const modes[3] = { N_("Desligado"), N_("Um canal por grupo"), N_("Um canal por luz") };
    const char* items[3] = { TR(modes[0]), TR(modes[1]), TR(modes[2]) };
    igAlignTextToFramePadding();
    igTextUnformatted(TR("Canais do render (F12)"), NULL);
    igSameLine(0, 6 * sc);
    igSetNextItemWidth(180 * sc);
    if (igCombo_Str_arr("##mixmode", &L->mix_mode, items, 3, -1)) undo_push(app, N_("Mixer de luz"));
    if (igIsItemHovered(0)) ui_tooltip(TR("O render guarda a luz de cada canal: o mixer muda a imagem depois, sem renderizar de novo"), -1);
    igSameLine(0, 12 * sc);
    if (igCheckbox(TR("Viewport ao vivo (um canal por luz)"), &L->live_viewport)) undo_push(app, N_("Mixer de luz"));
    if (igButton(TR("Novo grupo"), V2(0, 0))) {
        lighting_group_add(L, "Lightgroup");
        undo_push(app, N_("Grupo de luz"));
    }
    igSameLine(0, 4 * sc);
    if (igButton(TR("Grupo por luz selecionada"), V2(0, 0))) { // one group named after each selected light
        for (int i = 0; i < s->object_count; i++) {
            Object* o = &s->objects[i];
            if (!o->selected || o->type != OBJ_LIGHT) continue;
            int g = lighting_group_find(L, o->name);
            if (g < 0) g = lighting_group_add(L, o->name);
            if (g >= 0) o->lx.group = g + 1;
        }
        undo_push(app, N_("Grupo de luz"));
    }
    igSameLine(0, 4 * sc);
    if (igButton(TR("Aplicar o mixer às luzes"), V2(0, 0))) {
        lighting_mix_bake(s);
        undo_push(app, N_("Aplicar mixer"));
    }
    if (igIsItemHovered(0)) ui_tooltip(TR("A exposição e a cor de cada grupo passam para as luzes dele"), -1);
    ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY;
    if (!igBeginTable("##groups", 7, tf, V2(0, 0), 0)) return;
    igTableSetupColumn(TR("Nome"), ImGuiTableColumnFlags_WidthFixed, 150 * sc, 0);
    igTableSetupColumn("M", ImGuiTableColumnFlags_WidthFixed, 24 * sc, 0);
    igTableSetupColumn("S", ImGuiTableColumnFlags_WidthFixed, 24 * sc, 0);
    igTableSetupColumn(TR("Exposição"), ImGuiTableColumnFlags_WidthFixed, 160 * sc, 0);
    igTableSetupColumn(TR("Cor"), ImGuiTableColumnFlags_WidthFixed, 30 * sc, 0);
    igTableSetupColumn(TR("Emissores"), ImGuiTableColumnFlags_WidthFixed, 70 * sc, 0);
    igTableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.0f, 0);
    igTableHeadersRow();
    int remove = -1;
    for (int g = 0; g < L->group_count; g++) {
        LightGroup* lg = &L->groups[g];
        igPushID_Int(g);
        igTableNextRow(0, 0);
        igTableNextColumn();
        igSetNextItemWidth(-1);
        igInputText("##name", lg->name, sizeof lg->name, 0, NULL, NULL);
        undo_after(app, N_("Grupo de luz"));
        igTableNextColumn();
        if (ui_icon_button("##mute", lg->mute ? ICON_RENDER_OFF : ICON_RENDER_ON, false, TR("Mudo"))) {
            lg->mute = !lg->mute;
            L->revision++;
        }
        igTableNextColumn();
        if (ui_icon_button("##solo", ICON_LT_SOLO, lg->solo, TR("Solo"))) {
            lg->solo = !lg->solo;
            L->revision++;
        }
        igTableNextColumn();
        igSetNextItemWidth(-1);
        if (ui_slider_float("##exp", &lg->exposure, -6.0f, 6.0f, "%+.2f EV")) L->revision++;
        igTableNextColumn();
        if (igColorEdit3("##tint", lg->tint, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) L->revision++;
        igTableNextColumn();
        int n = 0;
        for (int i = 0; i < s->object_count; i++) n += s->objects[i].lx.group == g + 1;
        if (L->world_group == g + 1) n++;
        igText("%d", n);
        igTableNextColumn();
        if (igSmallButton(TR("Atribuir"))) app_lighting_set_group(app, g + 1);
        igSameLine(0, 2 * sc);
        if (igSmallButton(TR("Selecionar"))) {
            for (int i = 0; i < s->object_count; i++) s->objects[i].selected = s->objects[i].lx.group == g + 1;
        }
        igSameLine(0, 2 * sc);
        if (ui_icon_button("##del", ICON_TRASH, false, TR("Excluir o grupo"))) remove = g;
        igPopID();
    }
    igEndTable();
    if (remove >= 0) {
        lighting_group_remove(s, remove);
        undo_push(app, N_("Grupo de luz"));
    }
}

static void linking_tab(App* app) {
    Scene* s = &app->scene;
    float sc = ui_s();
    igTextDisabled("%s", TR("Light linking: cada emissor ilumina uma coleção (ou todos menos ela) e recebe sombras de outra."));
    ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY;
    if (!igBeginTable("##linking", 5, tf, V2(0, 0), 0)) return;
    igTableSetupColumn(TR("Emissor"), ImGuiTableColumnFlags_WidthFixed, 150 * sc, 0);
    igTableSetupColumn(TR("Ilumina"), ImGuiTableColumnFlags_WidthFixed, 170 * sc, 0);
    igTableSetupColumn(TR("Exceto"), ImGuiTableColumnFlags_WidthFixed, 50 * sc, 0);
    igTableSetupColumn(TR("Sombras de"), ImGuiTableColumnFlags_WidthFixed, 170 * sc, 0);
    igTableSetupColumn(TR("Exceto"), ImGuiTableColumnFlags_WidthStretch, 1.0f, 0);
    igTableHeadersRow();
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (o->type != OBJ_LIGHT && !(object_has_mesh(o) && (o->lx.receivers > 0 || o->lx.blockers > 0))) continue;
        igPushID_Int(i);
        igTableNextRow(0, 0);
        igTableNextColumn();
        if (igSelectable_Bool(o->name, o->selected, 0, V2(0, 0))) select_row(app, i);
        igTableNextColumn();
        igSetNextItemWidth(-1);
        if (coll_combo(app, "##r", &o->lx.receivers)) undo_push(app, N_("Receptores da luz"));
        igTableNextColumn();
        igBeginDisabled(o->lx.receivers == 0);
        if (igCheckbox("##rx", &o->lx.receivers_exclude)) undo_push(app, N_("Receptores da luz"));
        igEndDisabled();
        igTableNextColumn();
        igSetNextItemWidth(-1);
        if (coll_combo(app, "##b", &o->lx.blockers)) undo_push(app, N_("Bloqueadores da luz"));
        igTableNextColumn();
        igBeginDisabled(o->lx.blockers == 0);
        if (igCheckbox("##bx", &o->lx.blockers_exclude)) undo_push(app, N_("Bloqueadores da luz"));
        igEndDisabled();
        igPopID();
    }
    igEndTable();
}

void ui_draw_lights_editor(App* app, float x, float y, float w, float h) {
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoTitleBar;
    if (!ui_area_begin(TR("Editor de luzes"), "lights_editor", x, y, w, h, wf)) {
        ui_area_end();
        return;
    }
    LightingApp* L = app_lighting(app);
    float sc = ui_s();
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    static const char* const tabs[3] = { N_("Luzes"), N_("Grupos e mixer"), N_("Linking") };
    for (int t = 0; t < 3 && L; t++) {
        if (t) igSameLine(0, 2 * sc);
        if (igSelectable_Bool(TR(tabs[t]), L->tab == t, 0, V2(igCalcTextSize(TR(tabs[t]), NULL, false, -1).x + 10 * sc, 0))) L->tab = t;
    }
    igSameLine(0, 14 * sc);
    if (ui_icon_button("##addl", ICON_ADD, false, TR("Adicionar luz, predefinição ou rig"))) igOpenPopup_Str("##lt_add", 0);
    if (igBeginPopup("##lt_add", 0)) {
        add_menu(app);
        igEndPopup();
    }
    igSameLine(0, 4 * sc);
    if (ui_icon_button("##aim", ICON_LT_AIM, false, TR("Mirar as luzes selecionadas no objeto ativo"))) app_lighting_aim_selected(app);
    igSameLine(0, 4 * sc);
    bool fc = app->scene.render.view_transform == VIEW_FALSE_COLOR;
    if (ui_icon_button("##fc", ICON_LT_FALSECOLOR, fc, TR("Cor falsa: a exposição em faixas de cor"))) app_lighting_toggle_false_color(app);
    igSameLine(0, 10 * sc);
    unit_combo(app);
    igSameLine(0, 6 * sc);
    if (L) {
        igSetNextItemWidth(fminf(160 * sc, igGetContentRegionAvail().x));
        igInputTextWithHint("##filter", TR("Filtrar..."), L->filter, sizeof L->filter, 0, NULL, NULL);
    }
    if (L && L->tab == 1) groups_tab(app);
    else if (L && L->tab == 2) linking_tab(app);
    else lights_tab(app);
    ui_area_end();
}

// --- The 3D view: tools, previews, HUD ------------------------------------------------------------------------------------

static const IconId k_tool_icons[LTOOL_COUNT] = { ICON_NONE, ICON_LT_HIGHLIGHT, ICON_LT_DIFFUSE, ICON_LT_AIM, ICON_LT_ORBIT };
static const char* const k_tool_names[LTOOL_COUNT] = { "", N_("Posicionar realce"), N_("Posicionar pela normal"), N_("Mirar"), N_("Orbitar luz") };
static const char* const k_tool_tips[LTOOL_COUNT] = {
    "", N_("Arraste sobre a superfície: a luz vai para onde o reflexo dela cai sob o mouse (a roda muda a distância)"),
    N_("Arraste sobre a superfície: a luz fica de frente para ela, ao longo da normal"),
    N_("Clique ou arraste: a luz aponta para o ponto"), N_("Arraste: a luz gira em volta do alvo; Ctrl ou a roda: distância"),
};

static void project(App* app, vec3 p, float* x, float* y, bool* ok) { *ok = view3d_project(&app->view, p, x, y); }

void ui_lighting_draw_viewport(App* app, ImDrawList* dl, float top, bool active) {
    (void)active;
    if (app->workspace != WS_LIGHTING || app->mode != MODE_OBJECT) return;
    LightingApp* L = app_lighting(app);
    if (!L) return;
    float sc = ui_s();
    if (!app->hide_toolbar && ui_toolbar_begin("lt_tools", 1)) {
        for (int t = LTOOL_HIGHLIGHT; t < LTOOL_COUNT; t++) {
            igPushID_Int(t);
            if (ui_toolbar_button("##lt", k_tool_icons[t], L->tool == t, TR(k_tool_names[t]), TR(k_tool_tips[t]), -1, false))
                L->tool = L->tool == t ? LTOOL_NONE : t;
            igPopID();
        }
        ui_toolbar_group();
        if (ui_toolbar_button("##ltview", ICON_CAMERA, false, TR("Luz da vista"), TR("A luz ativa vai para o olho da vista, olhando para onde ela olha"), -1, false))
            app_lighting_light_from_view(app);
        if (ui_toolbar_button("##ltaimsel", ICON_LT_LINK, false, TR("Mirar seleção"), TR("As luzes selecionadas apontam para o objeto ativo (ou o cursor 3D)"), -1, false))
            app_lighting_aim_selected(app);
        bool fc = app->scene.render.view_transform == VIEW_FALSE_COLOR;
        if (ui_toolbar_button("##ltfc", ICON_LT_FALSECOLOR, fc, TR("Cor falsa"), TR("Mostra a exposição em faixas de cor (o Blender: False Color)"), -1, false))
            app_lighting_toggle_false_color(app);
    }
    ui_toolbar_end();
    Scene* s = &app->scene;
    int li = app_lighting_active_light(app);
    // the tool's preview: the point under the mouse, where the light would go, the line between
    if (L->tool != LTOOL_NONE && L->hover_ok && li >= 0) {
        float hx, hy, lx, ly;
        bool okh, okl;
        project(app, L->hover_point, &hx, &hy, &okh);
        project(app, L->tool == LTOOL_AIM ? object_world_pos(&s->objects[li]) : L->hover_light, &lx, &ly, &okl);
        ImU32 c = col32(1.0f, 0.85f, 0.3f, 0.95f);
        if (okh) {
            ImDrawList_AddCircleFilled(dl, V2(hx, hy), 4 * sc, c, 12);
            ImDrawList_AddCircle(dl, V2(hx, hy), 9 * sc, c, 24, 1.5f);
        }
        if (okh && okl) {
            ImDrawList_AddLine(dl, V2(hx, hy), V2(lx, ly), theme_with_alpha(c, 0.7f), 1.5f);
            ImDrawList_AddCircle(dl, V2(lx, ly), 7 * sc, c, 16, 2.0f);
        }
    }
    // the active light's target
    if (li >= 0 && s->objects[li].lx.has_target) {
        float tx, ty;
        bool ok;
        project(app, s->objects[li].lx.target, &tx, &ty, &ok);
        if (ok) {
            ImU32 c = col32(0.5f, 0.85f, 1.0f, 0.9f);
            ImDrawList_AddLine(dl, V2(tx - 7 * sc, ty), V2(tx + 7 * sc, ty), c, 1.5f);
            ImDrawList_AddLine(dl, V2(tx, ty - 7 * sc), V2(tx, ty + 7 * sc), c, 1.5f);
        }
    }
    // HUD: the active light, its intensity and the exposure; the false color's legend
    View3D* v = &app->view;
    float bx = v->x + 12 * sc, by = v->y + v->h - 30 * sc;
    if (li >= 0) {
        const Object* o = &s->objects[li];
        int type = o->light_type;
        double area = lighting_light_area(o), eff = lighting_light_power(o);
        int unit = s->lighting.unit;
        char text[256];
        float d = o->lx.has_target ? v3_len(v3_sub(object_world_pos(o), o->lx.target)) : 0.0f;
        snprintf(text, sizeof text, "%s  |  %.4g %s%s", o->name, lighting_watts_to_unit(eff, unit, type, area), lighting_unit_name(unit, type),
                 o->lx.exposure != 0.0f ? TR(" (com exposição)") : "");
        if (d > 0.0f) {
            size_t n = strlen(text);
            snprintf(text + n, sizeof text - n, TR("  |  %.2f m do alvo"), d);
        }
        ImDrawList_AddText_Vec2(dl, V2(bx, by), g_theme.viewport_text, text, NULL);
    }
    if (s->render.view_transform == VIEW_FALSE_COLOR) { // Blender's False Color bands, in stops around middle gray
        static const float bands[][3] = { { 0.0f, 0.0f, 0.0f }, { 0.2f, 0.0f, 0.4f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.6f, 1.0f },
                                          { 0.0f, 0.75f, 0.0f }, { 0.5f, 0.5f, 0.5f }, { 0.8f, 0.8f, 0.0f }, { 1.0f, 0.5f, 0.0f },
                                          { 1.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } };
        static const char* const stops[] = { "-10", "-7", "-4", "-2", "-1", "0", "+1", "+2", "+4", "+6" };
        float bw = 26 * sc, bh = 10 * sc, x0 = v->x + v->w - 10 * bw - 14 * sc, y0 = v->y + v->h - 34 * sc;
        for (int i = 0; i < 10; i++) {
            ImDrawList_AddRectFilled(dl, V2(x0 + i * bw, y0), V2(x0 + (i + 1) * bw, y0 + bh), col32(bands[i][0], bands[i][1], bands[i][2], 1), 0, 0);
            ImDrawList_AddText_Vec2(dl, V2(x0 + i * bw + 3 * sc, y0 + bh + 1 * sc), g_theme.viewport_text, stops[i], NULL);
        }
    }
    (void)top;
}

// The 3D view's side panel (N), tab Lighting: the active light at a glance and the view's settings.
void ui_lighting_sidebar_body(App* app) {
    Scene* s = &app->scene;
    int li = app_lighting_active_light(app);
    igCheckbox(TR("Mix ao vivo na viewport"), &s->lighting.live_viewport);
    if (igIsItemHovered(0)) ui_tooltip(TR("Cada luz num canal: potência, cor, exposição, temperatura e liga/desliga sem renderizar de novo"), -1);
    float lw = igGetFontSize() * 6.0f;
    igAlignTextToFramePadding();
    igTextUnformatted(TR("Exposição"), NULL);
    igSameLine(lw, -1);
    igSetNextItemWidth(-1);
    igDragFloat("##vexp", &s->render.exposure, 0.01f, -32.0f, 32.0f, "%.2f EV", 0);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Exposição"));
    bool fc = s->render.view_transform == VIEW_FALSE_COLOR;
    if (igCheckbox(TR("Cor falsa"), &fc)) app_lighting_toggle_false_color(app);
    igSeparator();
    if (li < 0) {
        igTextDisabled("%s", TR("Selecione uma luz."));
        return;
    }
    Object* o = &s->objects[li];
    igText("%s", o->name);
    ui_light_extra_panel(app, o);
}

// --- Add menu: presets and rigs (after the light types) ------------------------------------------------------------------

void ui_lighting_add_menu_items(App* app) {
    if (ui_begin_menu(ICON_LT_SOFTBOX, TR("Predefinições de luz"), true)) {
        for (int p = 0; p < LPRESET_COUNT; p++)
            if (ui_menu_item(p >= LPRESET_SUN_GOLDEN && p <= LPRESET_SUN_NOON ? ICON_LIGHT_SUN : p == LPRESET_SKY_PORTAL ? ICON_LT_PORTAL : ICON_LT_SOFTBOX,
                             TR(lighting_preset_name(p)), -1, false, true))
                app_lighting_add_preset(app, p);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_LT_RIG, TR("Rigs de luz"), true)) {
        for (int r = 0; r < LRIG_COUNT; r++) {
            if (ui_menu_item(ICON_LT_RIG, TR(lighting_rig_name(r)), -1, false, true)) app_lighting_add_rig(app, r);
            if (igIsItemHovered(0)) ui_tooltip(TR(lighting_rig_description(r)), -1);
        }
        ui_end_menu();
    }
}

// --- The final render's Light Mixer ---------------------------------------------------------------------------------------

void ui_lighting_render_mixer(App* app) {
    LightingApp* L = app->lighting;
    if (!L || L->render_nch <= 0) return;
    Scene* s = &app->scene;
    SceneLighting* SL = &s->lighting;
    float sc = ui_s();
    if (!igCollapsingHeader_TreeNodeFlags(TR("Mixer de luz"), ImGuiTreeNodeFlags_DefaultOpen)) return;
    igTextDisabled("%s", TR("Muda a imagem sem renderizar de novo; o denoiser roda outra vez ao soltar."));
    const LightAovMap* m = &L->render_aov;
    for (int c = 0; c < m->count; c++) {
        igPushID_Int(c);
        if (m->mode == LMIX_GROUPS) {
            int g = m->group[c];
            if (g < 0 || g >= SL->group_count) {
                igPopID();
                continue;
            }
            LightGroup* lg = &SL->groups[g];
            if (ui_icon_button("##m", lg->mute ? ICON_RENDER_OFF : ICON_RENDER_ON, false, TR("Mudo"))) lg->mute = !lg->mute;
            igSameLine(0, 2 * sc);
            if (ui_icon_button("##s", ICON_LT_SOLO, lg->solo, TR("Solo"))) lg->solo = !lg->solo;
            igSameLine(0, 4 * sc);
            igColorEdit3("##t", lg->tint, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
            igSameLine(0, 4 * sc);
            igSetNextItemWidth(220 * sc);
            ui_slider_float("##e", &lg->exposure, -6.0f, 6.0f, "%+.2f EV");
            igSameLine(0, 6 * sc);
            igTextUnformatted(lg->name, NULL);
        } else {
            int i = m->object[c];
            if (i < 0 || i >= s->object_count) {
                igPopID();
                continue;
            }
            Object* o = &s->objects[i];
            bool on = !o->hide_render;
            if (ui_icon_button("##m", on ? ICON_RENDER_ON : ICON_RENDER_OFF, false, TR("Ligada"))) o->hide_render = on;
            igSameLine(0, 2 * sc);
            if (ui_icon_button("##s", ICON_LT_SOLO, o->lx.solo, TR("Solo"))) o->lx.solo = !o->lx.solo;
            igSameLine(0, 4 * sc);
            igColorEdit3("##t", o->light_color, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
            igSameLine(0, 4 * sc);
            igSetNextItemWidth(220 * sc);
            ui_slider_float("##e", &o->lx.exposure, -6.0f, 6.0f, "%+.2f EV");
            igSameLine(0, 6 * sc);
            igTextUnformatted(o->name, NULL);
        }
        igPopID();
    }
    if (m->mode == LMIX_GROUPS && igButton(TR("Aplicar o mixer às luzes"), V2(0, 0))) {
        lighting_mix_bake(s);
        undo_push(app, N_("Aplicar mixer"));
    }
}
