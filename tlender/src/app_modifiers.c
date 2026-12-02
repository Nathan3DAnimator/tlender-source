// The modifier stack from the app (Properties > Modifiers and the shortcuts over a panel: Ctrl+A apply, Shift+D
// duplicate, Ctrl+X / Delete remove, Ctrl+C / Ctrl+V copy and paste, Copy to Selected), the Bool Tool operators
// (Ctrl+Shift+Numpad -, +, *, / non-destructive with the selected objects as cutters; Ctrl+Numpad applied) and the
// drawn cut (BoxCutter: a box, circle or polygon drawn on the surface, its depth set by the mouse, kept as an editable
// cutter object).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>
#include "mesh_topo.h"
#include "app.h"
#include "i18n.h"
#include "modifier_eval.h"
#include "modifier_types.h"

static int active_mesh_object(const App* app) {
    const Scene* s = &app->scene;
    return s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_MESH ? s->active : -1;
}

int app_mod_add(App* app, int type) {
    Scene* s = &app->scene;
    int o = active_mesh_object(app);
    if (o < 0) return -1;
    int idx = mods_add(s, o, type);
    if (idx < 0) return -1;
    Modifier* md = &s->mods.items[idx];
    // Boolean: the other selected mesh (if one) is the operand, as Blender's add with a selection doesn't, but handy
    if (type == MOD_BOOLEAN)
        for (int i = 0; i < s->object_count; i++)
            if (i != o && s->objects[i].selected && s->objects[i].type == OBJ_MESH) md->boolean.object = i;
    app_evaluate(app);
    undo_push(app, N_("Adicionar modificador"));
    return idx;
}

// Applies one modifier (Blender's Ctrl+A over the panel), leaving Edit Mode first
static void apply_one(App* app, int index) {
    Scene* s = &app->scene;
    char err[160] = "";
    if (index < 0 || index >= s->mods.count) return;
    int ob = s->mods.items[index].object;
    if (app->mode != MODE_OBJECT && app->edit_object == ob) app_set_mode(app, MODE_OBJECT);
    if (!mods_apply(s, index, err, sizeof err)) {
        app_set_status(app, "%s", err[0] ? err : TR("Não foi possível aplicar o modificador"));
        return;
    }
    if (err[0]) app_set_status(app, "%s", err);
    app_evaluate(app);
    undo_push(app, N_("Aplicar modificador"));
}

void app_mod_op(App* app, int index, int op) {
    Scene* s = &app->scene;
    if (op != MODOP_PASTE && (index < 0 || index >= s->mods.count)) return;
    switch (op) {
    case MODOP_APPLY: apply_one(app, index); return;
    case MODOP_DUPLICATE:
        if (mods_duplicate(s, index) < 0) app_set_status(app, "%s", TR("Este modificador não pode ser duplicado"));
        else undo_push(app, N_("Duplicar modificador"));
        break;
    case MODOP_DELETE:
        mods_remove(s, index);
        undo_push(app, N_("Remover modificador"));
        break;
    case MODOP_COPY:
        app->mod_clipboard = s->mods.items[index];
        app->mod_clip_valid = true;
        app_set_status(app, TR("Modificador copiado: %s"), s->mods.items[index].name);
        return;
    case MODOP_PASTE: {
        int o = active_mesh_object(app);
        if (!app->mod_clip_valid || o < 0) return;
        const ModifierTypeInfo* ti = modifier_type_info(app->mod_clipboard.type);
        if (!ti || ti->only_one) {
            app_set_status(app, "%s", TR("Este modificador não pode ser colado"));
            return;
        }
        int at = mods_add(s, o, app->mod_clipboard.type);
        if (at < 0) return;
        char name[TL_MOD_NAME_LEN];
        memcpy(name, s->mods.items[at].name, sizeof name);
        Modifier md = app->mod_clipboard;
        md.object = o;
        memcpy(md.name, name, sizeof name);
        md.flags |= MODF_ACTIVE;
        md.instance = 0; // a copy (I26)
        md.inst_hash = 0;
        if (md.type == MOD_BOOLEAN && md.boolean.object == o) md.boolean.object = -1; // not itself
        s->mods.items[at] = md;
        mods_set_active(s, at);
        mods_rename(s, at, app->mod_clipboard.name);
        undo_push(app, N_("Colar modificador"));
        break;
    }
    case MODOP_COPY_TO_SELECTED: {
        Modifier src = s->mods.items[index];
        const ModifierTypeInfo* ti = modifier_type_info(src.type);
        if (!ti || ti->only_one) return;
        int n = 0;
        for (int i = 0; i < s->object_count; i++) {
            if (i == src.object || !s->objects[i].selected || s->objects[i].type != OBJ_MESH) continue;
            int at = mods_add(s, i, src.type);
            if (at < 0) continue;
            char name[TL_MOD_NAME_LEN];
            memcpy(name, s->mods.items[at].name, sizeof name);
            Modifier md = src;
            md.object = i;
            memcpy(md.name, name, sizeof name);
            if (md.type == MOD_BOOLEAN && md.boolean.object == i) md.boolean.object = -1;
            md.instance = 0; // copies (I26: Copy as Instance shares)
            md.inst_hash = 0;
            s->mods.items[at] = md;
            n++;
        }
        mods_touch(s);
        app_set_status(app, TR("Copiado para %d objeto(s)"), n);
        if (n) undo_push(app, N_("Copiar modificador para os selecionados"));
        break;
    }
    case MODOP_INSTANCE_TO_SELECTED: { // I26: 3ds Max's instanced modifier
        int objs[256], n = 0, src = s->mods.items[index].object;
        for (int i = 0; i < s->object_count && n < 256; i++)
            if (i != src && s->objects[i].selected && s->objects[i].type == OBJ_MESH) objs[n++] = i;
        int made = mods_instance_to(s, index, objs, n);
        app_set_status(app, TR("Instância em %d objeto(s)"), made);
        if (made) undo_push(app, N_("Copiar como instância para os selecionados"));
        break;
    }
    case MODOP_MAKE_UNIQUE:
        mods_make_unique(s, index);
        undo_push(app, N_("Tornar único"));
        break;
    case MODOP_SEL_FROM_EDIT: {
        int n = mods_sel_from_mesh(s, index);
        if (n < 0) {
            app_set_status(app, "%s", TR("Este modificador não age só numa seleção"));
            return;
        }
        app_set_status(app, TR("Seleção do modificador: %d vértice(s)"), n);
        undo_push(app, N_("Seleção do modificador"));
        break;
    }
    case MODOP_MOVE_UP:
    case MODOP_MOVE_DOWN:
        if (mods_move(s, index, op == MODOP_MOVE_UP ? -1 : 1)) undo_push(app, N_("Mover modificador"));
        break;
    case MODOP_MOVE_FIRST:
    case MODOP_MOVE_LAST:
        if (mods_move_to(s, index, op == MODOP_MOVE_FIRST)) undo_push(app, N_("Mover modificador"));
        break;
    default: return;
    }
    app_evaluate(app);
}

void app_mods_apply_all(App* app, bool booleans_only) {
    Scene* s = &app->scene;
    int o = active_mesh_object(app);
    if (o < 0) return;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    bool any = false;
    for (;;) {
        int idx[TL_MOD_MAX_PER_OBJECT];
        int n = mods_of_object(s, o, idx, TL_MOD_MAX_PER_OBJECT), pick = -1;
        for (int k = 0; k < n && pick < 0; k++) {
            int t = s->mods.items[idx[k]].type;
            if (t == MOD_ARMATURE || (booleans_only && t != MOD_BOOLEAN)) continue;
            pick = idx[k];
        }
        if (pick < 0) break;
        char err[160];
        if (!mods_apply(s, pick, err, sizeof err)) break;
        any = true;
    }
    if (!any) return;
    app_evaluate(app);
    undo_push(app, booleans_only ? N_("Aplicar booleanos") : N_("Aplicar modificadores"));
}

// ---------------------------------------------------------------------------
// Bool Tool
// ---------------------------------------------------------------------------

// A cutter as Bool Tool leaves it: wire display, out of the render
static void make_cutter(Object* c) {
    c->display_type = DISPLAY_WIRE;
    c->hide_render = true;
}

void app_bool_tool(App* app, int op, bool brush) {
    Scene* s = &app->scene;
    int target = active_mesh_object(app);
    if (target < 0) {
        app_set_status(app, "%s", TR("Selecione os cortadores e, por último, o objeto a cortar (ativo)"));
        return;
    }
    int cutters[256], nc = 0;
    for (int i = 0; i < s->object_count && nc < 256; i++)
        if (i != target && s->objects[i].selected && s->objects[i].type == OBJ_MESH) cutters[nc++] = i;
    if (!nc) {
        app_set_status(app, "%s", TR("Selecione os cortadores e, por último, o objeto a cortar (ativo)"));
        return;
    }
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    if (op == BOOLTOOL_SLICE) {
        // Slice: a copy of the target keeps the parts inside the cutters (Intersect), the target loses them
        scene_select_only(s, target);
        if (scene_duplicate_selected(s) <= 0) return;
        int copy = s->active;
        for (int k = 0; k < nc; k++) {
            int a = mods_add(s, target, MOD_BOOLEAN), b = mods_add(s, copy, MOD_BOOLEAN);
            if (a >= 0) s->mods.items[a].boolean.object = cutters[k], s->mods.items[a].boolean.op = BOOL_DIFFERENCE;
            if (b >= 0) s->mods.items[b].boolean.object = cutters[k], s->mods.items[b].boolean.op = BOOL_INTERSECT;
            make_cutter(&s->objects[cutters[k]]);
        }
        s->active = target;
        if (!brush) {
            app_evaluate(app);
            mods_apply_all(s, target, true, NULL, 0);
            mods_apply_all(s, copy, true, NULL, 0);
        }
    } else {
        int bop = op == BOOLTOOL_UNION ? BOOL_UNION : (op == BOOLTOOL_INTERSECT ? BOOL_INTERSECT : BOOL_DIFFERENCE);
        for (int k = 0; k < nc; k++) {
            int a = mods_add(s, target, MOD_BOOLEAN);
            if (a < 0) continue;
            s->mods.items[a].boolean.object = cutters[k];
            s->mods.items[a].boolean.op = (uint8_t)bop;
            make_cutter(&s->objects[cutters[k]]);
        }
        if (!brush) {
            app_evaluate(app);
            mods_apply_all(s, target, true, NULL, 0);
        }
    }
    if (!brush) { // Auto Boolean: the cutters are gone
        scene_deselect_all(s);
        for (int k = 0; k < nc; k++) s->objects[cutters[k]].selected = true;
        app_delete_selected_objects(app);
        for (int i = 0; i < s->object_count; i++)
            if (strcmp(s->objects[i].name, "") != 0 && s->objects[i].type == OBJ_MESH && s->objects[i].display_type == DISPLAY_SOLID &&
                i == s->active)
                s->objects[i].selected = true;
    } else {
        scene_select_only(s, target);
    }
    app_evaluate(app);
    static const char* const names[4] = { N_("Booleano: diferença"), N_("Booleano: união"), N_("Booleano: interseção"),
                                          N_("Booleano: fatiar") };
    undo_push(app, names[op >= 0 && op < 4 ? op : 0]);
}

// ---------------------------------------------------------------------------
// The drawn cut (BoxCutter)
// ---------------------------------------------------------------------------

#define BOXCUT_MAX_POINTS 128

typedef struct BoxCut {
    int phase;          // 1 waiting for the first click, 2 drawing, 3 depth
    int shape;          // BoxCutShape
    int mode;           // BoxCutMode
    int target;         // the object cut
    vec3 origin, n, u, w; // the drawing plane (world): origin, normal (out of the surface), in-plane axes
    float a[2], b[2];   // the drag (plane coordinates): start and current
    float pts[BOXCUT_MAX_POINTS][2];
    int npts;
    float depth;        // into the surface
    float size;         // the target's size (defaults, snapping)
    int cutter;         // the cutter object while it exists (from the depth phase on)
    int copy;           // Slice: the copy of the target
    int mods[2];        // the modifiers made
    float depth_y0, depth0;
} BoxCut;

bool app_boxcut_active(const App* app) { return app->boxcut && app->boxcut->phase; }
int app_boxcut_shape(const App* app) { return app->boxcut ? app->boxcut->shape : 0; }
int app_boxcut_mode(const App* app) { return app->boxcut ? app->boxcut->mode : 0; }

void app_boxcut_begin(App* app) {
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    if (!app->boxcut) {
        app->boxcut = calloc(1, sizeof *app->boxcut);
        if (!app->boxcut) return;
        app->boxcut->shape = BOXCUT_BOX;
        app->boxcut->mode = BOXCUT_DIFFERENCE;
    }
    BoxCut* b = app->boxcut;
    b->phase = 1;
    b->npts = 0;
    b->cutter = b->copy = -1;
    b->mods[0] = b->mods[1] = -1;
    app_set_status(app, "%s", TR("Corte desenhado: clique e arraste na superfície (Tab: modo, 1/2/3: forma)"));
}

static bool plane_point(const App* app, const BoxCut* b, float mx, float my, float out[2]) {
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    float den = v3_dot(rd, b->n);
    if (fabsf(den) < 1e-6f) return false;
    float t = v3_dot(v3_sub(b->origin, ro), b->n) / den;
    vec3 p = v3_add(ro, v3_scale(rd, t));
    vec3 d = v3_sub(p, b->origin);
    out[0] = v3_dot(d, b->u);
    out[1] = v3_dot(d, b->w);
    if (igGetIO_Nil()->KeyCtrl) { // snapping to a grid of a tenth of the target's size
        float g = b->size > 0 ? b->size * 0.05f : 0.1f;
        out[0] = roundf(out[0] / g) * g;
        out[1] = roundf(out[1] / g) * g;
    }
    return true;
}

static vec3 plane_to_world(const BoxCut* b, float x, float y, float h) {
    return v3_add(v3_add(b->origin, v3_add(v3_scale(b->u, x), v3_scale(b->w, y))), v3_scale(b->n, h));
}

// The outline drawn (plane coordinates, counter-clockwise around the normal); returns the count
static int outline(const BoxCut* b, float (*o)[2], int cap) {
    int n = 0;
    if (b->shape == BOXCUT_BOX) {
        float x0 = fminf(b->a[0], b->b[0]), x1 = fmaxf(b->a[0], b->b[0]);
        float y0 = fminf(b->a[1], b->b[1]), y1 = fmaxf(b->a[1], b->b[1]);
        float q[4][2] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } };
        memcpy(o, q, sizeof q);
        n = 4;
    } else if (b->shape == BOXCUT_CIRCLE) {
        float dx = b->b[0] - b->a[0], dy = b->b[1] - b->a[1], r = sqrtf(dx * dx + dy * dy);
        n = 32 < cap ? 32 : cap;
        for (int i = 0; i < n; i++) {
            float t = 2.0f * TL_PI * (float)i / (float)n;
            o[i][0] = b->a[0] + r * cosf(t);
            o[i][1] = b->a[1] + r * sinf(t);
        }
    } else {
        n = b->npts < cap ? b->npts : cap;
        memcpy(o, b->pts, sizeof *o * (size_t)n);
        float area = 0;
        for (int i = 0; i < n; i++) area += o[i][0] * o[(i + 1) % n][1] - o[(i + 1) % n][0] * o[i][1];
        if (area < 0)
            for (int i = 0; i < n / 2; i++) {
                float t0 = o[i][0], t1 = o[i][1];
                o[i][0] = o[n - 1 - i][0], o[i][1] = o[n - 1 - i][1];
                o[n - 1 - i][0] = t0, o[n - 1 - i][1] = t1;
            }
    }
    return n;
}

// The cutter's mesh: the outline as a prism from a little above the surface down to the depth (in the cutter's space:
// it sits at the plane's origin, axes u, w, n)
static void build_cutter_mesh(const BoxCut* b, Mesh* dst) {
    float o[BOXCUT_MAX_POINTS][2];
    int n = outline(b, o, BOXCUT_MAX_POINTS);
    Mesh tmp;
    Mesh* m = &tmp;
    mesh_reset(m);
    float top = b->size * 0.02f + 1e-4f, bottom = -fmaxf(b->depth, 1e-4f);
    for (int i = 0; i < n; i++) mesh_add_vert(m, v3(o[i][0], o[i][1], top));
    for (int i = 0; i < n; i++) mesh_add_vert(m, v3(o[i][0], o[i][1], bottom));
    uint32_t cap[BOXCUT_MAX_POINTS];
    for (int i = 0; i < n; i++) cap[i] = (uint32_t)i;
    mesh_add_face(m, cap, (uint32_t)n);
    for (int i = 0; i < n; i++) cap[i] = (uint32_t)(2 * n - 1 - i);
    mesh_add_face(m, cap, (uint32_t)n);
    for (int i = 0; i < n; i++) {
        uint32_t j = (uint32_t)((i + 1) % n);
        uint32_t q[4] = { (uint32_t)i, (uint32_t)(n + i), (uint32_t)n + j, j };
        mesh_add_face(m, q, 4);
    }
    mesh_rebuild(m);
    mesh_select_all(m, false);
    mesh_replace_geometry(dst, m); // the GPU buffers stay (the renderer replaces them)
}

static void cutter_update(App* app, BoxCut* b) {
    Scene* s = &app->scene;
    if (b->cutter < 0 || b->cutter >= s->object_count) return;
    Object* c = &s->objects[b->cutter];
    if (c->mesh < 0) return;
    Mesh* m = &s->meshes[c->mesh];
    build_cutter_mesh(b, m);
    // the cutter is a child of the target: it moves with it and stays editable
    app_evaluate(app);
}

static void make_cutter_object(App* app, BoxCut* b) {
    Scene* s = &app->scene;
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return;
    Object* c = scene_new_object(s, OBJ_MESH, "Cutter", b->origin);
    if (!c) return;
    c->mesh = mi;
    s->meshes[mi].refcount = 1;
    mat4 r = mat4_identity();
    vec3 ax[3] = { b->u, b->w, b->n };
    for (int k = 0; k < 3; k++) {
        r.m[k * 4] = ax[k].x;
        r.m[k * 4 + 1] = ax[k].y;
        r.m[k * 4 + 2] = ax[k].z;
    }
    c->rot = mat4_to_euler_xyz(r);
    make_cutter(c);
    b->cutter = s->object_count - 1;
    build_cutter_mesh(b, &s->meshes[mi]);
    scene_update_world(s);
    scene_set_parent(s, b->cutter, b->target, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    int op = b->mode == BOXCUT_UNION ? BOOL_UNION : BOOL_DIFFERENCE;
    b->mods[0] = mods_add(s, b->target, MOD_BOOLEAN);
    if (b->mods[0] >= 0) {
        Modifier* md = &s->mods.items[b->mods[0]];
        md->boolean.object = b->cutter;
        md->boolean.op = (uint8_t)op;
        md->boolean.solver = BOOL_FAST; // live while dragging; exact on confirm
    }
    if (b->mode == BOXCUT_INSET) { // a groove along the outline: the cutter as a thin shell
        int sm = mods_add(s, b->cutter, MOD_SOLIDIFY);
        if (sm >= 0) {
            s->mods.items[sm].solidify.thickness = fmaxf(b->size * 0.01f, 1e-3f);
            s->mods.items[sm].solidify.offset = -1.0f;
        }
    }
    if (b->mode == BOXCUT_SLICE) {
        scene_select_only(s, b->target);
        int before = s->object_count;
        if (scene_duplicate_selected(s) > 0) {
            b->copy = before;
            int k2 = mods_find(s, b->copy, MOD_BOOLEAN);
            // the copy's own copies of the target's modifiers: its last Boolean (the new one) intersects
            for (int i = 0; i < s->mods.count; i++)
                if (s->mods.items[i].object == b->copy && s->mods.items[i].type == MOD_BOOLEAN &&
                    s->mods.items[i].boolean.object == b->cutter)
                    k2 = i;
            if (k2 >= 0) s->mods.items[k2].boolean.op = BOOL_INTERSECT;
            b->mods[1] = k2;
        }
        s->active = b->target;
    }
    scene_select_only(s, b->target);
    app_evaluate(app);
}

void app_boxcut_cancel(App* app) {
    BoxCut* b = app->boxcut;
    if (!b || !b->phase) return;
    Scene* s = &app->scene;
    if (b->cutter >= 0) { // remove what the cut made
        scene_deselect_all(s);
        s->objects[b->cutter].selected = true;
        if (b->copy >= 0 && b->copy < s->object_count) s->objects[b->copy].selected = true;
        app_delete_selected_objects(app);
        for (int i = s->mods.count - 1; i >= 0; i--)
            if (s->mods.items[i].object == b->target && s->mods.items[i].type == MOD_BOOLEAN && s->mods.items[i].boolean.object < 0)
                mods_remove(s, i);
        if (b->target >= 0 && b->target < s->object_count) scene_select_only(s, b->target);
        app_evaluate(app);
    }
    b->phase = 0;
    b->cutter = b->copy = -1;
    app_set_status(app, "%s", TR("Corte cancelado"));
}

static void finish(App* app, BoxCut* b) {
    Scene* s = &app->scene;
    for (int k = 0; k < 2; k++) {
        int i = b->mods[k];
        if (i >= 0 && i < s->mods.count && s->mods.items[i].type == MOD_BOOLEAN) s->mods.items[i].boolean.solver = BOOL_EXACT;
    }
    mods_touch(s);
    app_evaluate(app);
    b->phase = 0;
    undo_push(app, N_("Corte desenhado"));
    app_set_status(app, "%s", TR("Corte feito: o cortador ficou como objeto (aramado); Ctrl+A no modificador aplica"));
}

// One frame of the tool (input.c calls it while active): true when it used the mouse
bool app_boxcut_update(App* app, float mx, float my) {
    BoxCut* b = app->boxcut;
    if (!b || !b->phase) return false;
    Scene* s = &app->scene;
    if (igIsKeyPressed_Bool(ImGuiKey_Tab, false)) b->mode = (b->mode + 1) % BOXCUT_MODE_COUNT;
    if (b->phase <= 2) {
        if (igIsKeyPressed_Bool(ImGuiKey_1, false)) b->shape = BOXCUT_BOX;
        if (igIsKeyPressed_Bool(ImGuiKey_2, false)) b->shape = BOXCUT_CIRCLE;
        if (igIsKeyPressed_Bool(ImGuiKey_3, false)) b->shape = BOXCUT_POLYGON;
    }
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
        app_boxcut_cancel(app);
        return true;
    }
    if (b->phase == 1) {
        if (!igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) return true;
        // the surface under the mouse: its object is the target, its face the plane
        vec3 ro, rd;
        view3d_ray(&app->view, mx, my, &ro, &rd);
        float best = -1.0f;
        uint32_t bface = 0;
        int bo = -1;
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (!o->visible || o->type != OBJ_MESH || o->display_type != DISPLAY_SOLID) continue;
            uint32_t face = 0;
            float t = object_ray_hit(s, o, ro, rd, &face);
            if (t >= 0.0f && (best < 0.0f || t < best)) best = t, bface = face, bo = i;
        }
        if (bo < 0) bo = active_mesh_object(app);
        if (bo < 0) {
            app_set_status(app, "%s", TR("Clique sobre um objeto para cortar"));
            return true;
        }
        b->target = bo;
        const Object* o = &s->objects[bo];
        mat4 w = object_matrix(o);
        vec3 lo, hi;
        object_world_bounds(s, o, &lo, &hi);
        b->size = v3_len(v3_sub(hi, lo));
        if (best >= 0.0f) {
            const Mesh* em = object_eval_mesh(s, o);
            vec3 fn = bface < em->face_count ? mesh_face_normal(em, bface) : v3(0, 0, 1);
            mat4 inv;
            mat4_inverse(w, &inv);
            // normals go through the inverse transpose
            vec3 nw = v3(inv.m[0] * fn.x + inv.m[1] * fn.y + inv.m[2] * fn.z, inv.m[4] * fn.x + inv.m[5] * fn.y + inv.m[6] * fn.z,
                         inv.m[8] * fn.x + inv.m[9] * fn.y + inv.m[10] * fn.z);
            b->n = v3_norm(nw);
            b->origin = v3_add(ro, v3_scale(rd, best));
        } else { // no surface: the view plane through the object's origin
            b->n = v3_scale(app->view.forward, -1.0f);
            b->origin = object_world_pos(o);
        }
        vec3 up = fabsf(b->n.z) < 0.9f ? v3(0, 0, 1) : v3(0, 1, 0);
        vec3 r = app->view.right;
        b->u = v3_sub(r, v3_scale(b->n, v3_dot(r, b->n)));
        if (v3_len(b->u) < 1e-4f) b->u = v3_cross(up, b->n);
        b->u = v3_norm(b->u);
        b->w = v3_cross(b->n, b->u);
        b->depth = b->size;
        float p[2] = { 0, 0 };
        plane_point(app, b, mx, my, p);
        b->a[0] = b->b[0] = p[0];
        b->a[1] = b->b[1] = p[1];
        if (b->shape == BOXCUT_POLYGON) {
            b->npts = 1;
            b->pts[0][0] = p[0];
            b->pts[0][1] = p[1];
        }
        b->phase = 2;
        return true;
    }
    if (b->phase == 2) {
        float p[2];
        if (plane_point(app, b, mx, my, p)) b->b[0] = p[0], b->b[1] = p[1];
        bool done = false;
        if (b->shape == BOXCUT_POLYGON) {
            if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
                float dx = p[0] - b->pts[0][0], dy = p[1] - b->pts[0][1];
                if (b->npts >= 3 && sqrtf(dx * dx + dy * dy) < b->size * 0.02f) done = true;
                else if (b->npts < BOXCUT_MAX_POINTS) {
                    b->pts[b->npts][0] = p[0];
                    b->pts[b->npts][1] = p[1];
                    b->npts++;
                }
            }
            if ((igIsKeyPressed_Bool(ImGuiKey_Enter, false) || igIsKeyPressed_Bool(ImGuiKey_Space, false)) && b->npts >= 3)
                done = true;
        } else if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            float dx = b->b[0] - b->a[0], dy = b->b[1] - b->a[1];
            if (sqrtf(dx * dx + dy * dy) < b->size * 1e-3f) { // a click without a drag: nothing drawn
                b->phase = 1;
                return true;
            }
            done = true;
        }
        if (done) {
            b->phase = 3;
            b->depth_y0 = my;
            b->depth0 = b->depth;
            make_cutter_object(app, b);
        }
        return true;
    }
    // depth: the mouse along the normal line through the outline's center
    {
        float o[BOXCUT_MAX_POINTS][2];
        int n = outline(b, o, BOXCUT_MAX_POINTS);
        float cx = 0, cy = 0;
        for (int i = 0; i < n; i++) cx += o[i][0], cy += o[i][1];
        cx /= (float)(n ? n : 1), cy /= (float)(n ? n : 1);
        vec3 c0 = plane_to_world(b, cx, cy, 0.0f);
        vec3 ro, rd;
        view3d_ray(&app->view, mx, my, &ro, &rd);
        // closest point of the line c0 - t n to the mouse ray
        vec3 dn = v3_scale(b->n, -1.0f), w0 = v3_sub(c0, ro);
        float aa = v3_dot(dn, dn), bb = v3_dot(dn, rd), cc = v3_dot(rd, rd), dd = v3_dot(dn, w0), ee = v3_dot(rd, w0);
        float den = aa * cc - bb * bb;
        if (fabsf(den) > 1e-8f) {
            float t = (bb * ee - cc * dd) / den;
            if (igGetIO_Nil()->KeyCtrl) {
                float g = b->size * 0.05f;
                t = roundf(t / g) * g;
            }
            b->depth = fmaxf(t, b->size * 1e-3f);
        } else {
            float dy = (my - b->depth_y0) / (app->view.h > 1 ? app->view.h : 1.0f);
            b->depth = fmaxf(b->depth0 + dy * b->size * 2.0f, b->size * 1e-3f);
        }
        cutter_update(app, b);
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsKeyPressed_Bool(ImGuiKey_Enter, false) ||
            igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false))
            finish(app, b);
    }
    return true;
}

// The outline being drawn (screen), for the overlay
int app_boxcut_outline(const App* app, float (*xy)[2], int cap) {
    const BoxCut* b = app->boxcut;
    if (!b || b->phase < 2) return 0;
    float o[BOXCUT_MAX_POINTS][2];
    int n = b->shape == BOXCUT_POLYGON && b->phase == 2 ? b->npts : outline(b, o, BOXCUT_MAX_POINTS);
    if (b->shape == BOXCUT_POLYGON && b->phase == 2) {
        memcpy(o, b->pts, sizeof *o * (size_t)n);
        if (n < BOXCUT_MAX_POINTS) o[n][0] = b->b[0], o[n][1] = b->b[1], n++;
    }
    int k = 0;
    for (int i = 0; i < n && k < cap; i++) {
        float sx, sy;
        if (view3d_project(&app->view, plane_to_world(b, o[i][0], o[i][1], 0.0f), &sx, &sy)) xy[k][0] = sx, xy[k][1] = sy, k++;
    }
    return k;
}

// Edit Mode, Ctrl+E: the selected edges' crease (Subdivision Surface) or bevel weight (Bevel's Weight limit)
void app_mark_edge_value(App* app, bool bweight, float v) {
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    uint32_t n = bweight ? mesh_mark_bweight(m, v) : mesh_mark_crease(m, v);
    app_set_status(app, bweight ? TR("Peso do bevel %.2f em %u arestas") : TR("Vinco %.2f em %u arestas"), v, n);
    if (!n) return;
    m->overlay_dirty = true;
    app_evaluate(app);
    undo_push(app, bweight ? N_("Peso do bevel") : N_("Vinco"));
}
