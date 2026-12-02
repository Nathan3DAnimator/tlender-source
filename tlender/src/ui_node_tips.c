// Tips on the nodes from the manual's node reference (ui_node_tips.h).
#include "ui_node_tips.h"

#include <stdio.h>
#include <string.h>

#include "docs_nodes.h"
#include "i18n.h"
#include "nodes.h"
#include "ui.h"

// The last node looked up: its view (building one walks the node families) and its entry, per language
static struct {
    int type, lang, entry;
    bool ok;
    DocNodeView view;
} s_cache = { -1, -1, -1, false };

const char* node_tip_text(int node_type, int kind, int index) {
    const NodeDef* d = node_def(node_type);
    if (!d || !d->idname) return NULL;
    int lang = i18n_language();
    const DocNodes* docs = docs_nodes_get(lang);
    if (s_cache.type != node_type || s_cache.lang != lang) {
        s_cache.type = node_type;
        s_cache.lang = lang;
        s_cache.ok = docs_node_view(d->idname, &s_cache.view);
        s_cache.entry = docs_nodes_find(docs, d->idname);
    }
    if (!s_cache.ok || s_cache.entry < 0) return NULL;
    if (kind == NODE_TIP_SUMMARY) {
        const char* s = docs_node_summary(docs, s_cache.entry);
        return s && s[0] ? s : NULL;
    }
    int n = kind == NODE_TIP_IN ? s_cache.view.nin : s_cache.view.nout;
    if (index < 0 || index >= n) return NULL;
    const char* s = docs_node_socket_text(docs, s_cache.entry, &s_cache.view, kind == NODE_TIP_IN ? DNL_IN : DNL_OUT, index);
    return s && s[0] ? s : NULL;
}

static int s_last_type = -1, s_last_kind, s_last_frame;

bool ui_node_tip_last(int* node_type, int* kind, int* frame) {
    *node_type = s_last_type;
    *kind = s_last_kind;
    *frame = s_last_frame;
    return s_last_type >= 0;
}

static void show(int node_type, int kind, int index) {
    const char* text = node_tip_text(node_type, kind, index);
    if (!text) return;
    s_last_type = node_type;
    s_last_kind = kind;
    s_last_frame = igGetFrameCount();
    const NodeDef* d = node_def(node_type);
    const char* title = NULL;
    if (kind == NODE_TIP_SUMMARY) title = TR(d->label);
    else if (kind == NODE_TIP_IN && index < d->nin) title = TR(d->in[index].label);
    else if (kind == NODE_TIP_OUT && index < d->nout) title = TR(d->out[index].label);
    if (!igBeginTooltip()) return;
    igPushTextWrapPos(igGetFontSize() * 28.0f);
    if (title) {
        igTextUnformatted(title, NULL);
        igSeparator();
    }
    igTextUnformatted(text, NULL);
    igPopTextWrapPos();
    igEndTooltip();
}

void ui_node_tip_item(int node_type, int kind, int index) {
    if (igIsAnyItemActive() || !igIsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenOverlappedByItem)) return;
    show(node_type, kind, index);
}

// The canvas: the same rectangle hovered for a while (ImGui's DelayNormal is 0.40 s)
static struct {
    int type, kind, index, frame;
    double since;
} s_rect = { -1, 0, 0, -10, 0 };

void ui_node_tip_rect(int node_type, int kind, int index, bool hovered) {
    if (!hovered || igIsAnyItemActive() || igIsAnyItemHovered()) return; // a field under the mouse shows its own
    int frame = igGetFrameCount();
    double now = igGetTime();
    if (s_rect.type != node_type || s_rect.kind != kind || s_rect.index != index || s_rect.frame < frame - 1) {
        s_rect.type = node_type;
        s_rect.kind = kind;
        s_rect.index = index;
        s_rect.since = now;
    }
    s_rect.frame = frame;
    if (now - s_rect.since >= 0.45) show(node_type, kind, index);
}
