// The Attribute Editor of the Maya profile (plan item MI13): the Properties editor shown as tabs per node of the active
// object, like Maya's: its transform, its shape (the object's data), its inputs (the modifiers, in the order they run)
// and its materials (one tab per material slot that has one). Pure data here (no ImGui); ui_attr_editor.c draws it with
// the program's own panels, so every field is the same one the Properties editor has. The profile turns it on with
// "comportamentos": { "attribute_editor": true }; the other profiles keep the Properties editor as always.
#pragma once
#include <stdbool.h>

struct Scene;

typedef enum AeNodeKind { AE_TRANSFORM = 0, AE_SHAPE, AE_INPUT, AE_MATERIAL, AE_KIND_COUNT } AeNodeKind;

typedef struct AeNode {
    int kind;      // AeNodeKind
    int index;     // AE_INPUT: the modifier (Scene.mods); AE_MATERIAL: the slot; else -1
    char name[72]; // the node's name: "pCube1", "pCube1Shape", the modifier's name, the material's name
} AeNode;

#define AE_NODES_MAX 48
// The nodes of an object (its transform first, then its shape, its inputs from the last to run to the first, as
// Maya lists the history, and its materials). Returns the count; 0 for no object.
int ae_nodes(const struct Scene* s, int object, AeNode* out, int cap);
const char* ae_kind_label(int kind); // "transform", "shape", "input", "material" (msgids)
// The tab that shows the same node after the list changed (the same kind and index; else the same kind; else 0).
int ae_find(const AeNode* nodes, int n, int kind, int index);
