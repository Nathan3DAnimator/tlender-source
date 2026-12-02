// Tips on the nodes (materials onda, 2026-11-14): what a node does and what each input and output means, taken from
// the manual's node reference (docs/nodes_<lang>.md, the "in" / "out" lines and the first paragraph), in the language
// of the interface. The Shader Editor shows them hovering a node's header or a socket's row, the Material tab hovering
// a field. No new text: a node without a manual line shows nothing.
#pragma once
#include <stdbool.h>

enum { NODE_TIP_SUMMARY = 0, NODE_TIP_IN = 1, NODE_TIP_OUT = 2 };

// The text (in the interface's language) of a node type's summary (kind NODE_TIP_SUMMARY) or of its input / output
// `index`; NULL when the manual has none.
const char* node_tip_text(int node_type, int kind, int index);
// The tooltip of the last ImGui item (a group or a field), after the usual hover delay.
void ui_node_tip_item(int node_type, int kind, int index);
// The tooltip of a rectangle hovered on the canvas (hovered: the caller's test), after the same delay: the canvas draws
// labels with the draw list, not as items.
void ui_node_tip_rect(int node_type, int kind, int index, bool hovered);
// The last tip shown: its node type and kind, the frame (tests). False when none yet.
bool ui_node_tip_last(int* node_type, int* kind, int* frame);
