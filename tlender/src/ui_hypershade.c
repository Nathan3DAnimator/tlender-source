// The Hypershade of the Maya profile (plan item MI19): in a profile with "comportamentos": { "hypershade": true }, the
// Shader Editor has a materials browser on its left: buttons that create a material of a type (op_material.c), every
// material of the scene as a swatch (a click shows its nodes when the active object has it), and the right button on
// a swatch opens a marking menu (the MI17 engine): Assign Material To Selection (N), Graph Material (E), Select
// Objects With Material (S), Duplicate (W). Creating and assigning never leave the tab. Other profiles: the Shader
// Editor as always.
#include <stdio.h>
#include <string.h>

#include "io_json.h"
#include "material.h"
#include "op_registry.h"
#include "ui.h"

static const struct {
    const char* type, *icon, *label;
} CREATE[] = {
    { "standard", "mat_standard", N_("Superfície padrão") },
    { "lambert", "mat_lambert", N_("Lambert") },
    { "blinn", "mat_blinn", N_("Blinn") },
    { "phong", "mat_phong", N_("Phong") },
};
#define CREATE_COUNT ((int)(sizeof CREATE / sizeof CREATE[0]))

static int s_selected = -1, s_drawn, s_swatches;
static JsonDoc s_menu_doc;
static bool s_menu_ready;

int ui_hypershade_drawn(void) { return s_drawn; }
int ui_hypershade_swatches(void) { return s_swatches; }
int ui_hypershade_selected(void) { return s_selected; }

// "material.new type=lambert": the new material is the one selected in the browser. Its index, or -1.
int ui_hypershade_create(App* app, const char* type) {
    int before = app->scene.material_count;
    char line[96];
    snprintf(line, sizeof line, "material.new type=%s", type);
    if (ui_op_run(app, line, 'm') != OP_DONE || app->scene.material_count != before + 1) return -1;
    s_selected = before;
    return before;
}

// One operator on a material by its name, as the marking menu's items run it
int ui_hypershade_run(App* app, const char* op, int material) {
    if (material < 0 || material >= app->scene.material_count) return OP_NOTHING;
    char line[TL_MAT_NAME_LEN + 64];
    snprintf(line, sizeof line, "%s name=\"%s\"", op, app->scene.materials[material].name);
    return ui_op_run(app, line, 'm');
}

// The marking menu of a material, as data the MI17 engine reads (rebuilt for each material: its name is in the items)
static void json_text(char* out, size_t cap, const char* s) {
    size_t n = 0;
    for (; *s && n + 3 < cap; s++) {
        if (*s == '"' || *s == '\\') out[n++] = '\\';
        out[n++] = *s;
    }
    out[n] = 0;
}

const JsonValue* ui_hypershade_menu(App* app, int material) {
    if (material < 0 || material >= app->scene.material_count) return NULL;
    char name[TL_MAT_NAME_LEN * 2 + 8], args[TL_MAT_NAME_LEN * 3 + 32], text[2048];
    json_text(name, sizeof name, app->scene.materials[material].name);
    // the arguments: name="<material>", the quotes escaped once for the arguments and once for JSON
    char quoted[TL_MAT_NAME_LEN * 2 + 8];
    snprintf(quoted, sizeof quoted, "\"%s\"", app->scene.materials[material].name);
    char arg_raw[TL_MAT_NAME_LEN * 2 + 16];
    snprintf(arg_raw, sizeof arg_raw, "name=%s", quoted);
    json_text(args, sizeof args, arg_raw);
    snprintf(text, sizeof text,
             "{ \"nome\": \"%s\", \"radial\": {"
             " \"N\": { \"op\": \"material.assign\", \"args\": \"%s\", \"nome\": \"Atribuir material à seleção\" },"
             " \"E\": { \"op\": \"material.graph\", \"args\": \"%s\", \"nome\": \"Mostrar os nodes do material\" },"
             " \"S\": { \"op\": \"material.select\", \"args\": \"%s\", \"nome\": \"Selecionar objetos com o material\" },"
             " \"W\": { \"op\": \"material.duplicate\", \"args\": \"%s\", \"nome\": \"Duplicar material\" } },"
             " \"lista\": [] }",
             name, args, args, args, args);
    if (s_menu_ready) json_free(&s_menu_doc);
    char err[160];
    s_menu_ready = json_parse(text, strlen(text), &s_menu_doc, err, sizeof err);
    return s_menu_ready ? &s_menu_doc.root : NULL;
}

// The right button on a swatch: the material's marking menu at the mouse
bool ui_hypershade_marking(App* app, int material, float x, float y) {
    s_selected = material;
    return ui_marking_menu_open(app, ui_hypershade_menu(app, material), ImGuiMouseButton_Right, x, y);
}

static void browser(App* app, float x, float y, float w, float h) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    char id[48];
    snprintf(id, sizeof id, "##hypershade%d", ui_current_area());
    igSetNextWindowPos(V2(x, y), ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(V2(w, h), ImGuiCond_Always);
    igPushStyleColor_U32(ImGuiCol_WindowBg, g_theme.region_bg);
    if (igBegin(id, NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                              ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar)) {
        s_drawn++;
        igTextDisabled("%s", TR("Navegador de materiais"));
        ui_tooltip(TR("Os materiais da cena, como no Hypershade do Maya"), -1);
        // Create: a material of each type, selected in the browser (assign it with the right button)
        igSeparatorText(TR("Criar"));
        float bs = icon_size_large() + 10.0f * sc;
        for (int i = 0; i < CREATE_COUNT; i++) {
            igPushID_Int(i);
            if (i) igSameLine(0.0f, 4.0f * sc);
            IconId icon = app->prefs.profile_icons ? icons_named(CREATE[i].icon) : ICON_NONE;
            bool pressed;
            if (icon != ICON_NONE) {
                ImVec2_c p = igGetCursorScreenPos();
                pressed = igInvisibleButton("##create", V2(bs, bs), 0);
                ImDrawList* dl = igGetWindowDrawList();
                ImDrawList_AddRectFilled(dl, p, V2(p.x + bs, p.y + bs), theme_with_alpha(g_theme.text, igIsItemHovered(0) ? 0.14f : 0.05f), 3.0f * sc, 0);
                icon_draw_centered(dl, icon, p.x, p.y, p.x + bs, p.y + bs, icon_size_large(), g_theme.text);
            } else {
                pressed = igButton(TR(CREATE[i].label), V2(0, 0));
            }
            ui_tooltip(TR(CREATE[i].label), -1);
            if (pressed) ui_hypershade_create(app, CREATE[i].type);
            igPopID();
        }
        // the scene's materials as swatches
        char title[64];
        snprintf(title, sizeof title, TR("Materiais (%d)"), s->material_count);
        igSeparatorText(title);
        float cell = 74.0f * sc, foot = igGetTextLineHeightWithSpacing() * 2.2f;
        igBeginChild_Str("##hs_swatches", V2(0, igGetContentRegionAvail().y - foot), 0, 0);
        int cols = (int)(igGetContentRegionAvail().x / cell);
        if (cols < 1) cols = 1;
        ImGuiIO* io = igGetIO_Nil();
        s_swatches = 0;
        for (int m = 0; m < s->material_count; m++) {
            igPushID_Int(m);
            if (m % cols) igSameLine(0.0f, 0.0f);
            ImVec2_c p = igGetCursorScreenPos();
            igInvisibleButton("##swatch", V2(cell, cell), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            bool hovered = igIsItemHovered(0);
            if (igIsItemClicked(ImGuiMouseButton_Left)) {
                s_selected = m;
                ui_hypershade_run(app, "material.graph", m);
            }
            if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) ui_hypershade_marking(app, m, io->MousePos.x, io->MousePos.y);
            ImDrawList* dl = igGetWindowDrawList();
            if (m == s_selected) ImDrawList_AddRectFilled(dl, p, V2(p.x + cell, p.y + cell), theme_with_alpha(g_theme.sel, 0.35f), 4.0f * sc, 0);
            else if (hovered) ImDrawList_AddRectFilled(dl, p, V2(p.x + cell, p.y + cell), theme_with_alpha(g_theme.text, 0.08f), 4.0f * sc, 0);
            float c[3];
            material_viewport_color(&s->materials[m], c);
            float r = cell * 0.3f, cx = p.x + cell * 0.5f, cy = p.y + cell * 0.4f;
            ImU32 base = COL32(fminf(c[0], 1) * 255, fminf(c[1], 1) * 255, fminf(c[2], 1) * 255, 255);
            ImDrawList_AddCircleFilled(dl, V2(cx, cy), r, base, 32);
            ImDrawList_AddCircleFilled(dl, V2(cx - r * 0.35f, cy - r * 0.35f), r * 0.35f, COL32(255, 255, 255, 70), 24); // a highlight
            ImDrawList_AddCircle(dl, V2(cx, cy), r, COL32(0, 0, 0, 160), 32, 1.0f);
            const char* name = s->materials[m].name;
            ImVec2_c ts = igCalcTextSize(name, NULL, false, -1.0f);
            float tx = ts.x > cell - 4 * sc ? p.x + 2 * sc : p.x + (cell - ts.x) * 0.5f;
            ImDrawList_PushClipRect(dl, p, V2(p.x + cell, p.y + cell), true);
            ImDrawList_AddText_Vec2(dl, V2(tx, p.y + cell - ts.y - 3 * sc), g_theme.text, name, NULL);
            ImDrawList_PopClipRect(dl);
            if (hovered) ui_tooltip(name, -1);
            s_swatches++;
            igPopID();
        }
        if (!s->material_count) igTextDisabled("%s", TR("Nenhum material: crie um acima."));
        igEndChild();
        igTextWrapped("%s", TR("Botão direito num material: atribuir à seleção, mostrar os nodes, selecionar os objetos, duplicar."));
    }
    igEnd();
    igPopStyleColor(1);
}

void ui_shader_area(App* app, float x, float y, float w, float h) {
    float sc = app->ui_scale;
    if (!app->hypershade || w < 360.0f * sc) { // the Shader Editor as always
        node_editor_draw(app, x, y, w, h);
        return;
    }
    float bw = w * 0.32f;
    if (bw < 200.0f * sc) bw = 200.0f * sc;
    if (bw > 340.0f * sc) bw = 340.0f * sc;
    browser(app, x, y, bw, h);
    float gap = 2.0f * sc;
    node_editor_draw(app, x + bw + gap, y, w - bw - gap, h);
}
