#include "attr_editor.h"

#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "modifier.h"
#include "scene.h"

const char* ae_kind_label(int kind) {
    static const char* const LABELS[AE_KIND_COUNT] = { N_("transform"), N_("shape"), N_("input"), N_("material") };
    return kind >= 0 && kind < AE_KIND_COUNT ? LABELS[kind] : "";
}

int ae_nodes(const Scene* s, int object, AeNode* out, int cap) {
    if (!s || object < 0 || object >= s->object_count || cap <= 0) return 0;
    const Object* o = &s->objects[object];
    int n = 0;
    AeNode* t = &out[n++];
    t->kind = AE_TRANSFORM;
    t->index = -1;
    snprintf(t->name, sizeof t->name, "%s", o->name);
    if (n < cap) { // every object has data the Properties' Data tab shows (a locator too, in Maya)
        AeNode* sh = &out[n++];
        sh->kind = AE_SHAPE;
        sh->index = -1;
        snprintf(sh->name, sizeof sh->name, "%sShape", o->name);
    }
    if (o->type == OBJ_MESH) { // the inputs: the modifiers, the last one to run first (Maya's history goes upstream)
        int idx[TL_MOD_MAX_PER_OBJECT];
        int m = mods_of_object(s, object, idx, TL_MOD_MAX_PER_OBJECT);
        for (int k = m - 1; k >= 0 && n < cap; k--) {
            AeNode* in = &out[n++];
            in->kind = AE_INPUT;
            in->index = idx[k];
            snprintf(in->name, sizeof in->name, "%s", s->mods.items[idx[k]].name);
        }
    }
    if (object_has_material_slots(o))
        for (int k = 0; k < o->slot_count && n < cap; k++) {
            int mat = o->mat_slots[k];
            if (mat < 0 || mat >= s->material_count) continue;
            bool twice = false; // a material in two slots is one node
            for (int j = 0; j < n; j++) twice |= out[j].kind == AE_MATERIAL && o->mat_slots[out[j].index] == mat;
            if (twice) continue;
            AeNode* ma = &out[n++];
            ma->kind = AE_MATERIAL;
            ma->index = k;
            snprintf(ma->name, sizeof ma->name, "%s", s->materials[mat].name);
        }
    return n;
}

int ae_find(const AeNode* nodes, int n, int kind, int index) {
    for (int i = 0; i < n; i++)
        if (nodes[i].kind == kind && nodes[i].index == index) return i;
    for (int i = 0; i < n; i++)
        if (nodes[i].kind == kind) return i;
    return 0;
}
