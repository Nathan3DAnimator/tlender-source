// The Cryptomatte node's own controls (M5b; cryptomatte.h): the names of its matte (Node.image holds the list, as
// Blender's matte_id), chosen from the names of the render's pass, typed, or picked with the eyedropper on the
// Compositor's backdrop.
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "comp_nodes.h"
#include "cryptomatte.h"
#include "i18n.h"
#include "ui.h"

static int s_pick_node = -1; // the node the eyedropper fills (index in the scene's compositing tree), -1: off

static int crypto_node_kind(const Node* n) {
    int k = (int)(n->in[1][0] + 0.5f);
    return k < 0 || k >= CRYPTO_KIND_COUNT ? CRYPTO_OBJECT : k;
}

bool ui_crypto_pick_armed(const App* app) {
    const NodeTree* t = app->scene.comp_tree;
    return s_pick_node >= 0 && t && s_pick_node < t->node_count && t->nodes[s_pick_node].type == CMP_NODE_CRYPTOMATTE;
}

void ui_crypto_pick_cancel(void) { s_pick_node = -1; }
void node_crypto_pick_arm(int node_index) { s_pick_node = node_index; }

// The eyedropper's click at (u, v) of the frame (0..1, v down): the name under it joins the node's list (Ctrl: leaves it).
bool ui_crypto_pick_at(App* app, float u, float v, bool remove) {
    if (!ui_crypto_pick_armed(app)) return false;
    Node* n = &app->scene.comp_tree->nodes[s_pick_node];
    const CryptoPass* p = app_comp_crypto(app, crypto_node_kind(n));
    if (!p) {
        app_set_status(app, "%s", TR("Cryptomatte: renderize (F12) para ter os passes"));
        return false;
    }
    float id = crypto_pick(p, (int)(u * (float)p->w), (int)(v * (float)p->h));
    if (id == 0.0f) {
        app_set_status(app, "%s", TR("Cryptomatte: nada nesse ponto"));
        return false;
    }
    const char* name = crypto_name_of(p, id);
    char raw[48];
    if (!name) { // not in the manifest: the id itself
        snprintf(raw, sizeof raw, "<%.9g>", id);
        name = raw;
    }
    bool ch = remove ? crypto_list_remove(n->image, sizeof n->image, name) : crypto_list_add(n->image, sizeof n->image, name);
    if (ch) undo_push(app, N_("Cryptomatte"));
    app_set_status(app, remove ? TR("Cryptomatte: %s saiu do matte") : TR("Cryptomatte: %s entrou no matte"), name);
    return ch;
}

bool node_crypto_widget(App* app, Node* node, int node_index, float width) {
    bool ch = false;
    float bw = igGetFrameHeight();
    float cw = (width > 0 ? width : igGetContentRegionAvail().x) - bw - 4.0f;
    igPushID_Int(9100 + node_index);
    igSetNextItemWidth(cw);
    const char* preview = node->image[0] ? node->image : TR("(nenhum nome)");
    if (igBeginCombo("##cryptonames", preview, ImGuiComboFlags_HeightLarge)) {
        igSetNextItemWidth(-1);
        igInputText("##cryptolist", node->image, sizeof node->image, 0, NULL, NULL);
        if (igIsItemDeactivatedAfterEdit()) {
            undo_push(app, N_("Cryptomatte"));
            ch = true;
        }
        ui_tooltip(TR("Os nomes do matte, separados por vírgula"), -1);
        const CryptoPass* p = app_comp_crypto(app, crypto_node_kind(node));
        if (!p) igTextDisabled("%s", TR("Renderize (F12) para listar os nomes"));
        for (int i = 0; p && i < p->name_count; i++) {
            float id = crypto_hash_float(p->hashes[i]), ids[64];
            int n = crypto_parse_ids(node->image, ids, 64);
            bool on = false;
            for (int k = 0; k < n && !on; k++) on = ids[k] == id;
            igPushID_Int(i);
            if (igCheckbox(p->names[i], &on)) {
                if (on ? crypto_list_add(node->image, sizeof node->image, p->names[i]) : crypto_list_remove(node->image, sizeof node->image, p->names[i])) {
                    undo_push(app, N_("Cryptomatte"));
                    ch = true;
                }
            }
            igPopID();
        }
        igEndCombo();
    }
    igSameLine(0, 4.0f);
    bool armed = s_pick_node == node_index;
    if (ui_icon_button("##cryptopick", ICON_CAM_EYEDROPPER, armed,
                       TR("Conta-gotas: clique num objeto no fundo do Compositor para pôr no matte (Ctrl + clique tira; Esc sai)")))
        s_pick_node = armed ? -1 : node_index;
    igPopID();
    return ch;
}
