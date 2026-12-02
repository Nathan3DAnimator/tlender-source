// The Attribute Editor (plan item MI13; attr_editor.h): in the Maya profile the Properties editor shows the active
// object as tabs per node (transform, shape, inputs, materials), each tab drawn with the Properties' own panels. A
// button at the bottom shows the Tlender tabs in that area (Render, Scene, World...), and one at the top of those
// comes back. Each Properties area keeps its own node and choice.
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "attr_editor.h"

typedef struct AeArea {
    int area;
    int kind, index; // the node shown
    bool classic;    // the Tlender tabs instead
} AeArea;
static AeArea s_ae[16];
static int s_ae_count, s_drawn[AE_KIND_COUNT];

static AeArea* ae_of(int area) {
    for (int i = 0; i < s_ae_count; i++)
        if (s_ae[i].area == area) return &s_ae[i];
    for (int i = 0; i < s_ae_count && area >= 0; i++) // one prepared by ui_attr_editor_pick before any area was drawn
        if (s_ae[i].area < 0) return s_ae[i].area = area, &s_ae[i];
    AeArea* a = &s_ae[s_ae_count < 16 ? s_ae_count++ : 15];
    memset(a, 0, sizeof *a);
    a->area = area;
    a->index = -1;
    return a;
}

int ui_attr_editor_drawn(int kind) { return kind >= 0 && kind < AE_KIND_COUNT ? s_drawn[kind] : 0; }

int ui_attr_editor_nodes(App* app, AeNode* out, int cap) { return ae_nodes(&app->scene, app->scene.active, out, cap); }

// What a click on a node's tab does: every Attribute Editor shows it (area -1) or one area. A material's tab makes its
// slot the active one (the material panels show the active slot's material).
bool ui_attr_editor_pick(App* app, int area, int kind, int index) {
    AeNode nodes[AE_NODES_MAX];
    int n = ui_attr_editor_nodes(app, nodes, AE_NODES_MAX), at = -1;
    for (int i = 0; i < n && at < 0; i++)
        if (nodes[i].kind == kind && (nodes[i].index == index || index < 0)) at = i;
    if (at < 0) return false;
    if (area < 0) {
        for (int i = 0; i < s_ae_count; i++) s_ae[i].kind = nodes[at].kind, s_ae[i].index = nodes[at].index, s_ae[i].classic = false;
        if (!s_ae_count) {
            AeArea* a = ae_of(-1); // the next Properties area drawn starts there
            a->kind = nodes[at].kind, a->index = nodes[at].index;
        }
    } else {
        AeArea* a = ae_of(area);
        a->kind = nodes[at].kind, a->index = nodes[at].index;
        a->classic = false;
    }
    if (nodes[at].kind == AE_MATERIAL) {
        Object* o = &app->scene.objects[app->scene.active];
        o->active_slot = nodes[at].index;
    }
    return true;
}

void ui_attr_editor_classic(int area, bool on) {
    if (area < 0) {
        for (int i = 0; i < s_ae_count; i++) s_ae[i].classic = on;
        return;
    }
    ae_of(area)->classic = on;
}

bool ui_attr_editor_is_classic(int area) { return ae_of(area)->classic; }

// In the Tlender tabs of a Properties area of the Maya profile: the way back.
void ui_attr_editor_back_button(App* app, int area) {
    igSameLine(0.0f, 12.0f * app->ui_scale);
    if (igSmallButton(TR("Voltar ao Attribute Editor"))) ae_of(area)->classic = false;
}

bool ui_attr_editor_draw(App* app, int area) {
    AeArea* st = ae_of(area);
    if (st->classic) return false;
    float sc = app->ui_scale;
    AeNode nodes[AE_NODES_MAX];
    int n = ui_attr_editor_nodes(app, nodes, AE_NODES_MAX);
    float foot = igGetFrameHeightWithSpacing() + 4.0f * sc;
    if (!n) {
        igTextDisabled("%s", TR("Nada selecionado: o Attribute Editor mostra o objeto ativo."));
    } else {
        int cur = ae_find(nodes, n, st->kind, st->index);
        st->kind = nodes[cur].kind, st->index = nodes[cur].index;
        // the nodes' tabs, in a row that scrolls sideways
        igBeginChild_Str("##ae_tabs", V2(0.0f, igGetFrameHeight() + 8.0f * sc), 0, ImGuiWindowFlags_HorizontalScrollbar);
        for (int i = 0; i < n; i++) {
            igPushID_Int(i);
            if (i) igSameLine(0.0f, 2.0f * sc);
            const char* name = nodes[i].name;
            bool on = i == cur;
            if (on) igPushStyleColor_U32(ImGuiCol_Button, g_theme.region_bg);
            if (igButton(name, V2(0, 0))) ui_attr_editor_pick(app, area, nodes[i].kind, nodes[i].index);
            if (on) igPopStyleColor(1);
            ui_tooltip(TR(ae_kind_label(nodes[i].kind)), -1);
            igPopID();
        }
        igEndChild();
        // "transform: pCube1"
        igTextDisabled("%s:", TR(ae_kind_label(nodes[cur].kind)));
        igSameLine(0.0f, 6.0f * sc);
        igText("%s", nodes[cur].name);
        igSeparator();
        igBeginChild_Str("##ae_body", V2(0.0f, igGetContentRegionAvail().y - foot), 0, 0);
        s_drawn[nodes[cur].kind]++;
        switch (nodes[cur].kind) {
        case AE_TRANSFORM: ui_properties_body(app, "object"); break;
        case AE_SHAPE: ui_properties_body(app, "data"); break;
        case AE_INPUT: ui_modifier_one(app, nodes[cur].index); break;
        case AE_MATERIAL: ui_properties_body(app, "material"); break;
        default: break;
        }
        igEndChild();
    }
    // the foot: what Maya's has, as far as the program has it
    igSeparator();
    if (igButton(TR("Abas do Tlender"), V2(0, 0))) st->classic = true;
    ui_tooltip(TR("Mostra neste painel as abas das Propriedades do Tlender (Render, Cena, Mundo...)"), -1);
    return true;
}
