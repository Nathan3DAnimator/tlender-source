// The material operators (plan item MI19: the Maya profile's Hypershade tab and its marking menus; usable anywhere
// by name, like every operator of the registry):
//   material.new type=standard|lambert|blinn|phong assign=false   a new material (the Principled BSDF set for the type)
//   material.assign name=<material>          the material on the selected objects (their active slot; a slot when none)
//   material.select name=<material>          selects the objects that use it
//   material.duplicate name=<material>       a copy of it
//   material.graph name=<material>           the active object's slot with it becomes the active one (the Shader Editor
//                                            shows the active slot's material)
// The types are starting points on the Principled BSDF, named after Maya's shading nodes (generic shading models):
// Standard Surface = the Principled as it comes; Lambert = fully rough, no specular; Blinn and Phong = shinier.
#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "nodes.h"
#include "op_registry.h"
#include "scene.h"

typedef struct MatType {
    const char* code, *base;
    float roughness, specular, gray;
} MatType;
static const MatType TYPES[] = {
    { "standard", "standardSurface", 0.5f, 0.5f, 0.8f },
    { "lambert", "lambert", 1.0f, 0.0f, 0.5f },
    { "blinn", "blinn", 0.3f, 0.5f, 0.5f },
    { "phong", "phong", 0.15f, 0.5f, 0.5f },
};

static int input_of(const NodeDef* d, const char* ident) {
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(socket_ident(&d->in[i]), ident) == 0) return i;
    return -1;
}

static int find_material(const Scene* s, const char* name) {
    for (int i = 0; name && i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

static int not_found(OpContext* c, const char* name) {
    snprintf(c->message, sizeof c->message, TR("não há material chamado \"%s\""), name ? name : "");
    return OP_NOTHING;
}

static bool has_scene(const OpContext* c, const OpDef* def) {
    (void)def;
    return c->scene != NULL && (!c->data_ok || c->data_ok(c->app));
}

static bool has_selection(const OpContext* c, const OpDef* def) { return has_scene(c, def) && scene_selected_count(c->scene) > 0; }

// The selected objects that take materials get it in their active slot (one is made when they have none).
static int assign(Scene* s, int mat) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || !object_has_material_slots(o)) continue;
        object_set_material(o, mat);
        n++;
    }
    return n;
}

static int op_new(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    const char* code = op_arg_text(a, "type", "standard");
    const MatType* t = NULL;
    for (size_t i = 0; i < sizeof TYPES / sizeof TYPES[0] && !t; i++)
        if (strcmp(TYPES[i].code, code) == 0) t = &TYPES[i];
    if (!t) {
        snprintf(c->message, sizeof c->message, TR("tipo de material desconhecido \"%s\" (standard, lambert, blinn, phong)"), code);
        return OP_REFUSED;
    }
    int m = scene_add_material(s, t->base);
    if (m < 0) return OP_NOTHING;
    NodeTree* tree = s->materials[m].tree;
    int p = tree ? nodetree_surface_principled(tree) : -1;
    if (p >= 0) {
        Node* n = &tree->nodes[p];
        const NodeDef* d = node_def(n->type);
        int rough = input_of(d, "Roughness"), spec = input_of(d, "Specular IOR Level"), base = input_of(d, "Base Color");
        if (rough >= 0) n->in[rough][0] = t->roughness;
        if (spec >= 0) n->in[spec][0] = t->specular;
        if (base >= 0) n->in[base][0] = n->in[base][1] = n->in[base][2] = t->gray;
    }
    if (op_arg_bool(a, "assign", false)) assign(s, m);
    snprintf(c->message, sizeof c->message, "%s", s->materials[m].name);
    return OP_DONE;
}

static int op_assign(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    int m = find_material(c->scene, op_arg_text(a, "name", ""));
    if (m < 0) return not_found(c, op_arg_text(a, "name", ""));
    int n = assign(c->scene, m);
    snprintf(c->message, sizeof c->message, TR("%s em %d objeto(s)"), c->scene->materials[m].name, n);
    return n ? OP_DONE : OP_NOTHING;
}

static int op_select(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    int m = find_material(s, op_arg_text(a, "name", ""));
    if (m < 0) return not_found(c, op_arg_text(a, "name", ""));
    int n = 0, first = -1;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        bool uses = false;
        for (int k = 0; object_has_material_slots(o) && k < o->slot_count && !uses; k++) uses = o->mat_slots[k] == m;
        o->selected = uses && o->visible;
        if (o->selected) {
            n++;
            if (first < 0) first = i;
        }
    }
    if (first >= 0) s->active = first;
    snprintf(c->message, sizeof c->message, TR("%d objeto(s) com %s"), n, s->materials[m].name);
    return OP_DONE;
}

static int op_duplicate(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    int m = find_material(c->scene, op_arg_text(a, "name", ""));
    if (m < 0) return not_found(c, op_arg_text(a, "name", ""));
    int copy = scene_copy_material(c->scene, m);
    if (copy < 0) return OP_NOTHING;
    snprintf(c->message, sizeof c->message, "%s", c->scene->materials[copy].name);
    return OP_DONE;
}

static int op_graph(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    int m = find_material(s, op_arg_text(a, "name", ""));
    if (m < 0) return not_found(c, op_arg_text(a, "name", ""));
    Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
    for (int k = 0; o && object_has_material_slots(o) && k < o->slot_count; k++)
        if (o->mat_slots[k] == m) {
            o->active_slot = k;
            return OP_DONE;
        }
    snprintf(c->message, sizeof c->message, TR("%s não está no objeto ativo: atribua para ver os nodes dele"), s->materials[m].name);
    return OP_NOTHING;
}

static const OpArgDef ARGS_NEW[] = { { "type", 's', "standard" }, { "assign", 'b', "false" } };
static const OpArgDef ARGS_NAME[] = { { "name", 's', NULL } };

bool op_material_is(const char* id) { return id && strncmp(id, "material.", 9) == 0; }

void op_material_register(void) {
    static const OpDef ops[] = {
        { "material.new", N_("Novo material"), op_new, has_scene, ARGS_NEW, 2, N_("Novo material"), -1 },
        { "material.assign", N_("Atribuir material à seleção"), op_assign, has_selection, ARGS_NAME, 1, N_("Atribuir material"), -1 },
        { "material.select", N_("Selecionar objetos com o material"), op_select, has_scene, ARGS_NAME, 1, N_("Selecionar"), -1 },
        { "material.duplicate", N_("Duplicar material"), op_duplicate, has_scene, ARGS_NAME, 1, N_("Duplicar material"), -1 },
        { "material.graph", N_("Mostrar os nodes do material"), op_graph, has_scene, ARGS_NAME, 1, NULL, -1 },
    };
    for (size_t i = 0; i < sizeof ops / sizeof ops[0]; i++) op_register(&ops[i]);
}
