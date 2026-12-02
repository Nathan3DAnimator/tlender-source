#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <GLFW/glfw3.h>

#include "assetfind.h"
#include "packfile.h"
#include "crashlog.h"

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "anim.h"
#include "charmap.h"
#include "rig.h"
#include "animgraph.h"
#include "channel_set.h"
#include "nla.h"
#include "history.h"
#include "usd_layers.h"
#include "app.h"
#include "gpencil_timeline.h"
#include "gpencil_undo.h"
#include "gpencil_render.h"
#include "gpencil_draw.h"
#include "gpencil_ux.h"
#include "examples.h"
#include "app_skin.h"
#include "skin_layers.h"
#include "lattice_object.h"
#include "sky.h"
#include "camera_view.h"
#include "hair_dynamics.h"
#include "hair_render.h"
#include "volume_object.h"
#include "app_retopo.h"
#include "app_tracking.h"
#include "app_update.h"
#include "interface_preset.h"
#include "app_lighting.h"
#include "app_assets.h"
#include "app_merge.h"
#include "app_hs.h"
#include "app_sculpt.h"
#include "app_texpaint.h"
#include "app_meshtool.h"
#include "viewport_hash.h"
#include "app_sim.h"
#include "denoise_temporal.h"
#include "sim.h"
#include "rt_engine.h"
#include "armature_mirror.h"
#include "destruction.h"
#include "pipeline.h"
#include "sequencer.h"
#include "geonodes.h"
#include "shgroup.h"
#include "app_geonodes.h"
#include "texgraph.h"
#include "texgraph_live_gpu.h"
#include "movieclip.h"
#include "render_layers.h"
#include "app_audio.h"
#include "foliage.h"
#include "denoise.h"
#include "dlss_view.h"
#include "dlss_rt.h"
#include "edit.h"
#include "modifier_eval.h"
#include "fileio.h"
#include "granular.h"
#include "icons.h"
#include "image.h"
#include "imageout.h"
#include "imagelib.h"
#include "manip.h"
#include "mesh_hide.h"
#include "mesh_select.h"
#include "mesh_undo.h"
#include "undo_guard.h"
#include "material_presets.h"
#include "platform.h"
#include "tasks.h"
#include "shapekey.h"
#include "shots.h"
#include "takes.h"
#include "drawover.h"
#include "mocap_take.h"
#include "mask.h"
#include "scene_embed.h"
#include "scene_set.h"

void app_set_status(App* app, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(app->status, sizeof app->status, fmt, args);
    va_end(args);
    static char logged[sizeof app->status]; // the same message again (a status refreshed while it shows): once
    if (strcmp(logged, app->status)) {
        tl_log(TL_LOG_INFO, "status: %s", app->status);
        memcpy(logged, app->status, sizeof logged);
    }
    app->status_until = glfwGetTime() + 3.0;
}

static void release_all_meshes(App* app) {
    for (int i = 0; i < app->scene.mesh_cap; i++)
        if (app->scene.meshes[i].used) renderer_release_mesh(&app->renderer, &app->vk, &app->scene.meshes[i]);
}

// ---------------------------------------------------------------------------
// Object mode operations
// ---------------------------------------------------------------------------

static void leave_edit_mode(App* app) {
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
}

void app_add_primitive(App* app, PrimitiveType type) {
    Scene* s = &app->scene;
    Mesh* em = app_edit_mesh(app);
    if (em) {
        // Edit Mode: the primitive joins the edited mesh at the 3D cursor (in the object's space), selected.
        Object* o = &s->objects[app->edit_object];
        mat4 inv;
        if (!mat4_inverse(object_matrix(o), &inv)) return;
        Mesh prim;
        mesh_reset(&prim);
        mesh_build_primitive(&prim, type);
        bool ok = mesh_append(em, &prim, mat4_mul(inv, mat4_translate(s->cursor)),
                              (uint16_t)(o->active_slot >= 0 ? o->active_slot : 0));
        mesh_free(&prim);
        if (!ok) {
            app_set_status(app, TR("Memória insuficiente para o objeto"));
            return;
        }
        undo_push(app, N_("Adicionar malha"));
        return;
    }
    leave_edit_mode(app);
    if (scene_add_primitive(s, type, s->cursor) < 0) {
        app_set_status(app, TR("Memória insuficiente para o objeto"));
        return;
    }
    app_history_primitive_added(app, type); // MI29: with Construction History on, the generator node
    undo_push(app, N_("Adicionar malha"));
}

void app_add_camera(App* app) {
    leave_edit_mode(app);
    if (scene_add_camera(&app->scene, app->scene.cursor, v3(0, 0, 0)) >= 0) undo_push(app, N_("Adicionar câmera"));
}

void app_add_light(App* app, int type) {
    leave_edit_mode(app);
    if (scene_add_light_type(&app->scene, app->scene.cursor, type) >= 0) undo_push(app, N_("Adicionar luz"));
}

void app_add_armature(App* app) {
    leave_edit_mode(app);
    if (scene_add_armature(&app->scene, app->scene.cursor) >= 0) undo_push(app, N_("Adicionar armature"));
}

void app_add_empty(App* app) {
    leave_edit_mode(app);
    if (scene_add_empty(&app->scene, app->scene.cursor) >= 0) undo_push(app, N_("Adicionar empty"));
}

void app_add_gpencil(App* app) { // Add > Grease Pencil > Blank
    leave_edit_mode(app);
    if (scene_add_gpencil(&app->scene, app->scene.cursor) < 0) return;
    undo_push(app, N_("Adicionar Grease Pencil"));
    // Blender stays in Object Mode: the way to draw is said here and offered by a button over the view
    app_set_status(app, "%s", TR("Grease Pencil criado. Para desenhar: botão Entrar no Modo Desenho na vista, ou Ctrl+Tab"));
}

void app_add_lattice(App* app) { // the Lattice modifier's cage (lattice_object.h)
    leave_edit_mode(app);
    if (lattice_object_add(&app->scene, app->scene.cursor) >= 0) undo_push(app, N_("Adicionar lattice"));
}

// ---------------------------------------------------------------------------
// 3D cursor
// ---------------------------------------------------------------------------
static bool object_moves(const Scene* s, int i);
static bool snap_center(App* app, vec3* out);

void app_cursor_place(App* app, float mx, float my) {
    Scene* s = &app->scene;
    View3D* v = &app->view;
    vec3 ro, rd;
    view3d_ray(v, mx, my, &ro, &rd);
    // Blender's Surface Project: on the nearest visible surface under the mouse, else at the cursor's depth.
    float best = -1.0f;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible || o->type != OBJ_MESH) continue;
        float t = object_ray_hit(s, o, ro, rd, NULL);
        if (t >= 0.0f && (best < 0.0f || t < best)) best = t;
    }
    if (best < 0.0f) {
        float den = v3_dot(rd, v->forward);
        best = fabsf(den) > 1e-6f ? v3_dot(v3_sub(s->cursor, ro), v->forward) / den : 0.0f;
        if (best < 0.0f) best = 0.0f;
    }
    s->cursor = v3_add(ro, v3_scale(rd, best));
    // Its rotation follows the view (the cursor tool's default Orientation: View): X right, Y up, Z to the viewer.
    mat4 r = mat4_identity();
    vec3 axes[3] = { v->right, v->up, v3_scale(v->forward, -1.0f) };
    for (int i = 0; i < 3; i++) {
        r.m[i * 4] = axes[i].x;
        r.m[i * 4 + 1] = axes[i].y;
        r.m[i * 4 + 2] = axes[i].z;
    }
    s->cursor_rot = mat4_to_euler_xyz(r);
}

void app_cursor_snap(App* app, int op) {
    Scene* s = &app->scene;
    vec3 c = s->cursor;
    switch (op) {
    case CURSOR_TO_SELECTED: {
        vec3 p;
        if (snap_center(app, &p)) s->cursor = p; // the bounding box with that pivot, else the median
        else app_set_status(app, TR("Nada selecionado"));
        return;
    }
    case CURSOR_TO_ACTIVE:
        if (s->active >= 0 && s->active < s->object_count) s->cursor = object_world_pos(&s->objects[s->active]);
        return;
    case CURSOR_TO_ORIGIN:
        s->cursor = v3(0, 0, 0);
        s->cursor_rot = v3(0, 0, 0);
        return;
    case SELECTION_TO_CURSOR:
    case SELECTION_TO_CURSOR_OFFSET: break;
    default: return;
    }
    bool offset = op == SELECTION_TO_CURSOR_OFFSET;
    if (app_edit_mesh(app)) {
        vec3 pivot = c; // with Offset the selections keep their places relative to their common pivot
        if (offset && !snap_center(app, &pivot)) return;
        EDIT_EACH(app, true) { // every mesh in Edit Mode
            Mesh* m = app_edit_mesh(app);
            Object* o = &s->objects[app->edit_object];
            mat4 inv;
            if (!m || !mat4_inverse(object_matrix(o), &inv)) continue;
            vec3 local = mat4_mul_point(inv, c);
            if (offset) app_edit_translate_selected(app, v3_sub(local, mat4_mul_point(inv, pivot)));
            else {
                for (uint32_t i = 0; i < m->vert_count; i++)
                    if (m->vsel[i]) m->co[i] = local;
                mesh_update_positions(m);
                m->overlay_dirty = true;
            }
            undo_push(app, N_("Seleção para o cursor"));
        }
        return;
    }
    if (app->mode != MODE_OBJECT) {
        app_set_status(app, TR("Seleção para o cursor: só no Modo Objeto ou na edição de malha"));
        return;
    }
    vec3 pivot;
    if (!snap_center(app, &pivot)) return;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || !object_moves(s, i)) continue; // children of a moved parent come along
        vec3 world = offset ? v3_add(object_world_pos(o), v3_sub(c, pivot)) : c;
        mat4 pinv;
        // Under a parent the location is in its space: world = parent_mat * loc.
        o->loc = o->parent >= 0 && mat4_inverse(o->parent_mat, &pinv) ? mat4_mul_point(pinv, world) : world;
        app_autokey(app, i);
        n++;
    }
    if (!n) return;
    scene_update_world(s);
    undo_push(app, N_("Seleção para o cursor"));
}

void app_delete_selected(App* app) {
    if (app->mode == MODE_EDIT_GPENCIL) { // the strokes' Delete menu, never the objects
        app_gpencil_menu(app, GP_MENU_DELETE);
        return;
    }
    EDIT_EACH_RETURN(app, true, app_delete_selected(app));
    Mesh* m = app_edit_mesh(app);
    if (m) {
        uint32_t before_v = m->vert_count;
        uint32_t removed = mesh_delete(m, app->select_mode);
        if (removed == 0 && before_v == m->vert_count) return;
        app_set_status(app, TR("%u face(s) excluída(s)"), removed);
        undo_push(app, N_("Excluir"));
        return;
    }
    if (app_edit_curve(app)) { // X: Blender's Delete menu (vertices, segments)
        app->open_curve_delete_menu = true;
        return;
    }
    Armature* ea = app_edit_armature(app);
    if (ea) {
        if (ea->use_mirror_x) armature_select_mirrored(ea, true); // Blender deletes the pairs together
        int removed = armature_delete_selected(ea);
        if (!removed) return;
        for (int i = 0; i < app->scene.object_count; i++) // their properties and drivers go with them
            if (object_armature(&app->scene, &app->scene.objects[i]) == ea) rig_bones_removed(&app->scene, i);
        armature_update(ea);
        app_set_status(app, TR("%d osso(s) excluído(s)"), removed);
        undo_push(app, N_("Excluir ossos"));
        return;
    }
    if (app->mode != MODE_OBJECT) return; // Pose Mode and Weight Paint delete nothing
    int count = scene_selected_count(&app->scene);
    if (count == 0) return;
    int* freed = malloc(sizeof *freed * (size_t)(count > 0 ? count : 1)); // at most one mesh per deleted object
    if (!freed) return;
    int n = scene_delete_selected(&app->scene, freed, count);
    for (int i = 0; i < n; i++) {
        Mesh* fm = &app->scene.meshes[freed[i]];
        renderer_release_mesh(&app->renderer, &app->vk, fm); // destroyed once frames in flight finish
        mesh_free(fm);
    }
    free(freed);
    app_set_status(app, TR("%d objeto(s) excluído(s)"), count);
    undo_push(app, N_("Excluir"));
}

// Outliner: X / Delete remove the selected objects, even from Edit Mode (which it leaves first).
void app_delete_selected_objects(App* app) {
    if (app->view.modal != MODAL_NONE || scene_selected_count(&app->scene) == 0) return;
    leave_edit_mode(app);
    app_delete_selected(app);
}

void app_duplicate_selected(App* app, bool start_grab) {
    if (app->mode == MODE_EDIT_GPENCIL) { // the strokes, which always follow the pointer (Blender's duplicate_move)
        app_gpencil_edit_duplicate(app);
        return;
    }
    if (app->mode != MODE_OBJECT) return;
    if (scene_duplicate_selected(&app->scene) == 0) return;
    if (start_grab) {
        app_transform_begin(app, MODAL_GRAB, N_("Duplicar"));
        app->xform_push_on_cancel = true;
    } else {
        undo_push(app, N_("Duplicar"));
    }
}

static void grow_bounds(vec3* bmin, vec3* bmax, vec3 p) {
    *bmin = v3_min(*bmin, p);
    *bmax = v3_max(*bmax, p);
}

static bool selection_bounds(App* app, bool only_selected, vec3* bmin, vec3* bmax) {
    bool any = false;
    *bmin = v3(1e30f, 1e30f, 1e30f);
    *bmax = v3(-1e30f, -1e30f, -1e30f);
    if (only_selected && app_edit_each_wanted(app)) { // every object in Edit Mode
        EDIT_EACH(app, true) {
            vec3 mn, mx;
            if (!selection_bounds(app, true, &mn, &mx)) continue;
            grow_bounds(bmin, bmax, mn);
            grow_bounds(bmin, bmax, mx);
            any = true;
        }
        return any;
    }
    Mesh* em = app_edit_mesh(app);
    if (em && only_selected) { // where Edit Mode shows them: on the cage of a deforming modifier (an Armature) too
        mat4 model = object_matrix(&app->scene.objects[app->edit_object]);
        const vec3* co = mesh_edit_co(em);
        for (uint32_t i = 0; i < em->vert_count; i++) {
            if (!em->vsel[i]) continue;
            grow_bounds(bmin, bmax, mat4_mul_point(model, co[i]));
            any = true;
        }
        return any;
    }
    if (app_edit_curve(app) && only_selected) return app_curve_selection_bounds(app, bmin, bmax);
    Armature* a = app_edit_armature(app);
    bool edit = a != NULL;
    if (!a) a = app_pose_armature(app);
    if (a && only_selected) { // the selected bones (joints in Edit Mode)
        mat4 model = object_matrix(&app->scene.objects[app->edit_object]);
        for (int b = 0; b < a->bone_count; b++) {
            const Bone* bone = &a->bones[b];
            if (!armature_bone_visible(a, b)) continue;
            bool h = bone->select || (edit && bone->select_head), t = bone->select || (edit && bone->select_tail);
            vec3 head = edit ? bone->head : bone_pose_head(bone), tail = edit ? bone->tail : bone_pose_tail(bone);
            if (h) grow_bounds(bmin, bmax, mat4_mul_point(model, head));
            if (t) grow_bounds(bmin, bmax, mat4_mul_point(model, tail));
            any |= h || t;
        }
        return any;
    }
    for (int i = 0; i < app->scene.object_count; i++) {
        Object* o = &app->scene.objects[i];
        if (!o->visible || (only_selected && !o->selected)) continue;
        vec3 lo, hi;
        object_world_bounds(&app->scene, o, &lo, &hi);
        *bmin = v3_min(*bmin, lo);
        *bmax = v3_max(*bmax, hi);
        any = true;
    }
    return any;
}

void app_frame_selected(App* app) {
    vec3 lo, hi;
    if (selection_bounds(app, true, &lo, &hi)) view3d_frame_bounds(&app->view, lo, hi);
}

void app_frame_all(App* app) {
    if (app->view.camera_view) { // through the camera: the frame fits the view again (Blender's View Camera Center)
        view3d_camera_view_reset(&app->view);
        return;
    }
    vec3 lo, hi;
    if (selection_bounds(app, false, &lo, &hi)) view3d_frame_bounds(&app->view, lo, hi);
}

bool app_selection_center(App* app, vec3* center) {
    vec3 lo, hi;
    if (!selection_bounds(app, true, &lo, &hi)) return false;
    *center = v3_scale(v3_add(lo, hi), 0.5f);
    return true;
}

void app_select_all(App* app, int action) {
    if (app->mode == MODE_EDIT_GPENCIL) { // the Grease Pencil's strokes, never the objects
        app_gpencil_edit_select_all(app, action);
        return;
    }
    EDIT_EACH_RETURN(app, false, app_select_all(app, action));
    Mesh* m = app_edit_mesh(app);
    if (m) {
        if (action == 2) mesh_select_invert(m);
        else mesh_select_all(m, action == 0);
        mesh_hide_deselect(m); // hidden elements stay unselected
        return;
    }
    if (app_edit_curve(app)) {
        app_curve_select_all(app, action);
        return;
    }
    Armature* ea = app_edit_armature(app);
    Armature* pa = ea ? ea : app_pose_armature(app);
    if (pa) {
        armature_select_all(pa, action, ea != NULL);
        return;
    }
    if (app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_VERTEX_PAINT || app->mode == MODE_SCULPT_CURVES) return;
    Scene* s = &app->scene;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->visible) { o->selected = false; continue; }
        o->selected = action == 0 ? true : (action == 1 ? false : !o->selected);
    }
}

void app_set_object_selection(App* app, int index, bool extend) {
    Scene* s = &app->scene;
    if (index >= 0 && app_edit_multi(app) && app_in_edit(app, index)) { // another object in Edit Mode becomes the active one (Outliner)
        app_edit_set_active(app, index);
        return;
    }
    if (index >= 0 && app->mode != MODE_OBJECT && index != app->edit_object) leave_edit_mode(app);
    if (extend) {
        if (index < 0) return;
        Object* o = &s->objects[index];
        if (o->selected && s->active == index) o->selected = false;
        else {
            o->selected = true;
            s->active = index;
        }
    } else if (index >= 0) {
        scene_select_only(s, index);
    } else {
        scene_deselect_all(s);
    }
}

// ---------------------------------------------------------------------------
// Modes
// ---------------------------------------------------------------------------

Object* app_mode_object(App* app) {
    Scene* s = &app->scene;
    if (app->mode == MODE_OBJECT || app->edit_object < 0 || app->edit_object >= s->object_count) return NULL;
    return &s->objects[app->edit_object];
}

Mesh* app_edit_mesh(App* app) {
    Object* o = app_mode_object(app);
    if (!o || app->mode != MODE_EDIT || o->type != OBJ_MESH || o->mesh < 0) return NULL;
    return &app->scene.meshes[o->mesh];
}

Armature* app_edit_armature(App* app) {
    Object* o = app_mode_object(app);
    return o && app->mode == MODE_EDIT ? object_armature(&app->scene, o) : NULL;
}

Curve* app_edit_curve(App* app) {
    Object* o = app_mode_object(app);
    return o && app->mode == MODE_EDIT ? object_curve(&app->scene, o) : NULL;
}

Armature* app_pose_armature(App* app) {
    Object* o = app_mode_object(app);
    return o && app->mode == MODE_POSE ? object_armature(&app->scene, o) : NULL;
}

Mesh* app_paint_mesh(App* app) {
    Object* o = app_mode_object(app);
    if (!o || app->mode != MODE_WEIGHT_PAINT || o->type != OBJ_MESH || o->mesh < 0) return NULL;
    return &app->scene.meshes[o->mesh];
}

int app_paint_armature(App* app) {
    Object* o = app_mode_object(app);
    return o && app->mode == MODE_WEIGHT_PAINT ? object_deform_armature(&app->scene, o) : -1;
}

bool app_mode_allowed(const App* app, int mode) {
    const Scene* s = &app->scene;
    if (mode == MODE_OBJECT) return true;
    if (s->active < 0 || s->active >= s->object_count) return false;
    const Object* o = &s->objects[s->active];
    if (!o->visible) return false;
    bool mesh = o->type == OBJ_MESH && o->mesh >= 0, arm = object_armature_c(s, o) != NULL;
    switch (mode) {
    case MODE_EDIT: return mesh || arm || object_curve_c(s, o) != NULL;
    case MODE_POSE: return arm;
    case MODE_WEIGHT_PAINT: return mesh;
    case MODE_SCULPT: return mesh;
    case MODE_SCULPT_CURVES: return object_hair_c(s, o) != NULL; // grooming a hair object's guides
    case MODE_TEXTURE_PAINT: return mesh;
    case MODE_VERTEX_PAINT: return mesh;
    case MODE_PAINT_GPENCIL:
    case MODE_EDIT_GPENCIL: return object_gpencil_c(s, o) != NULL;
    default: return false;
    }
}

bool app_set_mode(App* app, int mode) {
    Scene* s = &app->scene;
    if (app->view.modal != MODAL_NONE || mode < 0 || mode >= MODE_COUNT) return false;
    if (mode == app->mode && (mode == MODE_OBJECT || app->edit_object == s->active)) return true;
    if (mode != MODE_OBJECT && !app_pipeline_mode_allowed(app, s->active, mode)) return false; // linked data
    if (!app_mode_allowed(app, mode)) {
        app_set_status(app, "%s", mode == MODE_POSE ? TR("Selecione uma armature para o Modo Pose")
                                  : mode == MODE_WEIGHT_PAINT ? TR("Selecione uma malha para pintar pesos")
                                  : mode == MODE_SCULPT       ? TR("Selecione uma malha para esculpir")
                                  : mode == MODE_SCULPT_CURVES ? TR("Selecione um objeto hair para o Modo Sculpt")
                                  : mode == MODE_TEXTURE_PAINT ? TR("Selecione uma malha para texturizar")
                                  : mode == MODE_VERTEX_PAINT ? TR("Selecione uma malha para pintar vértices")
                                  : mode == MODE_PAINT_GPENCIL ? TR("Selecione um objeto Grease Pencil para o Modo Desenho")
                                  : mode == MODE_EDIT_GPENCIL  ? TR("Selecione um objeto Grease Pencil para o Modo Edição")
                                                              : TR("Selecione uma malha ou armature visível para editar"));
        return false;
    }
    if (app->stroke.active || app->vstroke.active) app_paint_stroke_end(app);
    if (app->hair_stroke) app_hair_stroke_end(app);
    if (app->mode == MODE_PAINT_GPENCIL || app->mode == MODE_EDIT_GPENCIL) app_gpencil_exit(app);
    if (app->mode == MODE_SCULPT) app_sculpt_exit(app); // the mesh follows the session, which goes
    if (app->mode == MODE_TEXTURE_PAINT) app_texpaint_exit(app); // the stroke ends, the images catch up
    if (app->mode == MODE_EDIT) {
        for (int k = 0; k < app->edit_count; k++) { // every object in Edit Mode leaves it
            int i = app->edit_objects[k];
            if (i < 0 || i >= s->object_count) continue;
            Object* old = &s->objects[i];
            Armature* a = object_armature(s, old);
            if (a) armature_update(a); // the new rest pose
            // Shape keys: the edited key takes the edits, the keys relative to it follow, the mesh is the Basis again
            if (old->type == OBJ_MESH && old->mesh >= 0) shapekeys_edit_end(&s->meshes[old->mesh]);
        }
    }
    static const char* labels[MODE_COUNT] = { N_("Modo Objeto"), N_("Modo Edição"), N_("Modo Pose"),
                                              N_("Modo Pintura de pesos"), N_("Modo Sculpt"),
                                              N_("Modo Sculpt"), // a hair object's (Blender's Sculpt Mode of curves)
                                              N_("Modo Pintura de textura"), N_("Modo Pintura de vértices"), N_("Modo Desenho"),
                                              N_("Modo Edição") }; // a Grease Pencil's
    app->mode = mode;
    tl_log_action("modo: %s", labels[mode]);
    app->edit_object = mode == MODE_OBJECT ? -1 : s->active;
    if (mode == MODE_OBJECT || mode == MODE_EDIT_GPENCIL) app->mode_return = MODE_OBJECT; // Tab sets where it came from
    // Edit Mode takes every selected visible object of the active one's kind along (Blender's multi-object editing)
    int list[TL_MAX_EDIT_OBJECTS], n = 0;
    if (app->edit_object >= 0) list[n++] = app->edit_object;
    if (mode == MODE_EDIT && app->edit_object >= 0) {
        const Object* ao = &s->objects[app->edit_object];
        for (int i = 0; i < s->object_count && n < TL_MAX_EDIT_OBJECTS; i++) {
            const Object* oi = &s->objects[i];
            if (i == app->edit_object || !oi->selected || !oi->visible || oi->type != ao->type) continue;
            if (oi->type == OBJ_MESH ? oi->mesh < 0 : (object_curve_c(s, oi) == NULL && object_armature_c(s, oi) == NULL)) continue;
            list[n++] = i;
        }
    }
    app_edit_set_list(app, list, n);
    for (int k = 0; k < app->edit_count; k++) {
        Object* o = &s->objects[app->edit_objects[k]];
        o->selected = true;
        if (o->mesh >= 0) s->meshes[o->mesh].overlay_dirty = true;
        if (mode == MODE_EDIT && o->type == OBJ_MESH && o->mesh >= 0) shapekeys_edit_begin(&s->meshes[o->mesh]); // edits the active key
    }
    if (mode == MODE_SCULPT) app_sculpt_enter(app);
    if (mode == MODE_PAINT_GPENCIL) app_gpencil_enter(app);
    if (mode == MODE_TEXTURE_PAINT) app_texpaint_enter(app); // a project for the mesh (made on the first entry)
    if (mode == MODE_VERTEX_PAINT && app_vpaint_mesh(app)) vpaint_ensure_attribute(app_vpaint_mesh(app)); // Blender's "Color"
    app_evaluate(app);
    undo_push(app, labels[mode]);
    return true;
}

// Tab / Ctrl+Tab on a hair object: in and out of its Sculpt Mode (grooming). False for the other objects.
static bool hair_mode_toggle(App* app) {
    if (app->mode == MODE_SCULPT_CURVES) {
        app_set_mode(app, MODE_OBJECT);
        return true;
    }
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT || s->active < 0 || s->active >= s->object_count || s->objects[s->active].type != OBJ_HAIR)
        return false;
    app_set_mode(app, MODE_SCULPT_CURVES);
    return true;
}

// Whether Tab / Ctrl+Tab act on a Grease Pencil object: the one drawn on, or the active one in Object Mode
static bool gpencil_target(const App* app) {
    if (app->mode == MODE_PAINT_GPENCIL || app->mode == MODE_EDIT_GPENCIL) return true;
    const Scene* s = &app->scene;
    return app->mode == MODE_OBJECT && s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_GPENCIL;
}

void app_toggle_edit_mode(App* app) {
    if (app->view.modal != MODAL_NONE) return;
    if (hair_mode_toggle(app)) return; // a hair object has no Edit Mode: Tab grooms it (Sculpt Mode)
    if (gpencil_target(app)) { // Blender's Tab: Edit Mode and back to where it came from (Object or Draw Mode)
        int from = app->mode;
        if (from != MODE_OBJECT && app->edit_object >= 0) app->scene.active = app->edit_object;
        if (app_set_mode(app, gpx_toggle_edit_mode(from, app->mode_return)) && app->mode == MODE_EDIT_GPENCIL)
            app->mode_return = from == MODE_PAINT_GPENCIL ? MODE_PAINT_GPENCIL : MODE_OBJECT;
        return;
    }
    if (app->mode == MODE_EDIT) {
        app_set_mode(app, app->mode_return == MODE_POSE && app_edit_armature(app) ? MODE_POSE : MODE_OBJECT);
        return;
    }
    // From Pose Mode, Tab edits the same armature and comes back to Pose Mode, as in Blender.
    int back = app->mode == MODE_POSE ? MODE_POSE : MODE_OBJECT;
    if (app->mode != MODE_OBJECT && app->edit_object >= 0) app->scene.active = app->edit_object;
    if (app_set_mode(app, MODE_EDIT)) app->mode_return = back;
}

void app_toggle_pose_mode(App* app) {
    if (app->view.modal != MODAL_NONE) return;
    if (hair_mode_toggle(app)) return;
    if (gpencil_target(app)) {
        if (app->mode != MODE_OBJECT && app->edit_object >= 0) app->scene.active = app->edit_object;
        app_set_mode(app, gpx_toggle_draw_mode(app->mode));
        return;
    }
    if (app->mode == MODE_POSE || app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_SCULPT || app->mode == MODE_TEXTURE_PAINT ||
        app->mode == MODE_VERTEX_PAINT) {
        app_set_mode(app, MODE_OBJECT);
        return;
    }
    Scene* s = &app->scene;
    if (app->mode == MODE_EDIT && app->edit_object >= 0) s->active = app->edit_object;
    bool arm = s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_ARMATURE;
    app_set_mode(app, arm ? MODE_POSE : MODE_WEIGHT_PAINT);
}

void app_evaluate(App* app) {
    app->eval_pending = false;
    rig_set_lag(&app->scene, app->playing); // the wires of a rig drag behind while it plays (rig.h)
    Object* o = app_mode_object(app);
    // The edited mesh shows without its Armature modifier, as Blender's default (no "On Cage").
    scene_evaluate(&app->scene, app->mode == MODE_EDIT && o && o->type == OBJ_MESH ? app->edit_object : -1);
    texgraph_live_refresh(&app->scene); // Texture Graph outputs used by materials: edited or animated, made again
}

// ---------------------------------------------------------------------------
// Edit mode
// ---------------------------------------------------------------------------

void app_set_select_mode(App* app, SelectMode mode) {
    app->select_mode = mode;
    Mesh* m = app_edit_mesh(app);
    if (m) m->overlay_dirty = true;
}

void app_extrude(App* app) { app_extrude_axis(app, -1); }

// axis: -1 as E (a region moves along its normal, the rest freely), 0..2 along the scene orientation's axis, 3 along
// the normal orientation's Z (the Extrude Region tool's "+" buttons).
void app_extrude_axis(App* app, int axis) {
    if (app->view.modal != MODAL_NONE) return;
    if (app_edit_armature(app)) {
        bool any = false;
        EDIT_EACH(app, true) { // every armature in Edit Mode
            Armature* a = app_edit_armature(app);
            if (a && (a->use_mirror_x ? armature_extrude_mirrored(a, false) : armature_extrude(a))) {
                armature_update(a);
                any = true;
            }
        }
        if (!any) {
            app_set_status(app, TR("Selecione pontas de ossos para extrudar"));
            return;
        }
        app_transform_begin(app, MODAL_GRAB, N_("Extrudar"));
        app->xform_push_on_cancel = true;
        return;
    }
    if (!app_edit_mesh(app)) return;
    vec3 normal = v3(0, 0, 1), axes[3];
    if (axis >= 0) { // the axes of the selection before it changes
        XformCtx c = app_xform_ctx(app);
        xform_axes(&c, axis == 3 ? ORIENT_NORMAL : app->scene.orientation, axes);
    }
    // every mesh in Edit Mode extrudes; the move is constrained by the active one's result (else the first one's)
    ExtrudeResult r = EXTRUDE_NONE;
    int normal_object = -1;
    EDIT_EACH(app, true) {
        Mesh* m = app_edit_mesh(app);
        vec3 n;
        ExtrudeResult ri = m ? mesh_extrude_mode(m, app->select_mode, &n) : EXTRUDE_NONE;
        if (ri == EXTRUDE_NONE) continue;
        if (r == EXTRUDE_NONE || app->edit_object == _ee.active) {
            r = ri;
            normal = n;
            normal_object = app->edit_object;
        }
    }
    if (r == EXTRUDE_NONE) {
        app_set_status(app, TR("Selecione vértices, arestas ou faces para extrudar"));
        return;
    }
    app_transform_begin(app, MODAL_GRAB, N_("Extrudar"));
    app->xform_push_on_cancel = true;
    if (axis >= 0) {
        app->view.custom_axis = v3_norm(axes[axis == 3 ? 2 : axis]);
        static const char* names[4] = { N_("X"), N_("Y"), N_("Z"), N_("normal") };
        app->view.custom_axis_name = names[axis];
        app->view.axis = AXIS_CUSTOM;
    } else if (r == EXTRUDE_REGION && normal_object >= 0) {
        // Constrain the move to the region normal (in world space), like Blender's Extrude Region.
        Object* o = &app->scene.objects[normal_object];
        mat4 inv;
        if (mat4_inverse(object_matrix(o), &inv)) {
            vec3 n = v3(inv.m[0] * normal.x + inv.m[1] * normal.y + inv.m[2] * normal.z,
                        inv.m[4] * normal.x + inv.m[5] * normal.y + inv.m[6] * normal.z,
                        inv.m[8] * normal.x + inv.m[9] * normal.y + inv.m[10] * normal.z);
            app->view.custom_axis = v3_norm(n);
            app->view.custom_axis_name = N_("normal");
            app->view.axis = AXIS_CUSTOM;
        }
    }
}

bool app_edit_median(App* app, vec3* median_local) {
    Mesh* m = app_edit_mesh(app);
    if (!m) return false;
    vec3 sum = v3(0, 0, 0);
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->vert_count; i++)
        if (m->vsel[i]) { sum = v3_add(sum, m->co[i]); n++; }
    if (!n) return false;
    *median_local = v3_scale(sum, 1.0f / (float)n);
    return true;
}

void app_edit_translate_selected(App* app, vec3 delta_local) {
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    for (uint32_t i = 0; i < m->vert_count; i++)
        if (m->vsel[i]) m->co[i] = v3_add(m->co[i], delta_local);
    mesh_rebuild(m);
}

// ---------------------------------------------------------------------------
// Modal transform (the pivot points, orientations and the work itself are in xform.c)
// ---------------------------------------------------------------------------

XformCtx app_xform_ctx(App* app) {
    XformCtx c;
    c.s = &app->scene;
    c.mode = app->mode;
    c.object = app->edit_object;
    c.select_mode = app->select_mode;
    c.view = &app->view;
    c.active_kind = app->edit_active_kind;
    c.active_index = app->edit_active;
    c.objects = app->edit_objects;
    c.object_count = app->mode == MODE_EDIT ? app->edit_count : 0;
    // MR-D: the Edit Mode falloff and the click action center (app_meshtool.c)
    c.falloff = app_mtool_falloff(app);
    c.click_ok = app_mtool_click_center(app, &c.click_co, c.click_axes);
    return c;
}

bool app_transform_pivot(App* app, vec3* pivot) {
    XformCtx c = app_xform_ctx(app);
    return xform_center(&c, app->scene.pivot_point, pivot);
}

// Snapping to the selection uses its bounding box with that pivot, else the median (Blender's snap_curs_to_sel).
static bool snap_center(App* app, vec3* out) {
    XformCtx c = app_xform_ctx(app);
    return xform_center(&c, app->scene.pivot_point == PIVOT_BOUNDS ? PIVOT_BOUNDS : PIVOT_MEDIAN, out);
}

static bool object_moves(const Scene* s, int i) {
    const Object* o = &s->objects[i];
    if (!o->selected) return false;
    for (int p = o->parent, guard = 0; p >= 0 && p < s->object_count && guard <= s->object_count;
         p = s->objects[p].parent, guard++)
        if (s->objects[p].selected) return false;
    return true;
}

// G / R / S of Grease Pencil strokes (Edit Mode): the viewport's modal with the median point as the pivot; the strokes
// are changed by gpencil_edit.c, never the object behind them
static void gp_transform_begin(App* app, ModalMode mode, const char* undo_label) {
    vec3 pivot;
    if (!app_gpencil_transform_begin(app, &pivot)) return;
    ImGuiIO* io = igGetIO_Nil();
    float mx = io->MousePos.x, my = io->MousePos.y;
    snprintf(app->xform_label, sizeof app->xform_label, "%s", undo_label);
    app->xform_push_on_cancel = false;
    app->xform_cam = -1;
    view3d_modal_begin(&app->view, mode, pivot, mx, my);
    XformCtx c = app_xform_ctx(app);
    int types[2];
    vec3 axes[2][3];
    xform_orientation_slots(&c, types, axes);
    view3d_modal_set_orientations(&app->view, types, axes);
    app_transform_update(app, mx, my, false);
}

void app_transform_begin(App* app, ModalMode mode, const char* undo_label) {
    if (app->view.modal != MODAL_NONE || app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_VERTEX_PAINT) return;
    if (app->mode == MODE_EDIT_GPENCIL) {
        gp_transform_begin(app, mode, undo_label);
        return;
    }
    Mesh* em = app_edit_mesh(app);
    if (em && shapekeys_edit_locked(em)) { // Blender 4.1+: a locked shape key can't be edited
        app_set_status(app, TR("A shape key ativa está travada"));
        return;
    }
    ImGuiIO* io = igGetIO_Nil();
    float mx = io->MousePos.x, my = io->MousePos.y;
    XformCtx c = app_xform_ctx(app);
    if (!xform_begin(&app->xform, &c, mode)) return;
    app_origin_edit_begin(app); // Affect Only Origins: where the objects are now
    app_pivot_edit_begin(app);  // Affect Only Pivots (MI31)
    if (app->mode == MODE_EDIT || app->mode == MODE_POSE) app_mirror_transform_begin(app);
    snprintf(app->xform_label, sizeof app->xform_label, "%s", undo_label);
    app->xform_push_on_cancel = false;
    // Through the camera, the camera itself moved or turned (Blender's CTX_CAMERA, transform.cc calculateCenter): its
    // center is where the eye is, so the screen center and the grab's depth come from a point 6 units in front of it
    // (before, the move's pixel size was taken 1 cm from the eye, G barely moved, and R had no center on screen)
    app->xform_cam = -1;
    vec3 screen_pivot = app->xform.center;
    if (app->view.camera_view && app->mode == MODE_OBJECT) {
        int ci = render_find_camera(&app->scene);
        if (ci >= 0 && object_moves(&app->scene, ci)) {
            app->xform_cam = ci;
            app->xform_cam_start = app->scene.objects[ci];
            screen_pivot = v3_add(app->view.eye, v3_scale(app->view.forward, 6.0f));
        }
    }
    view3d_modal_begin(&app->view, mode, screen_pivot, mx, my);
    int types[2];
    vec3 axes[2][3];
    xform_orientation_slots(&c, types, axes);
    view3d_modal_set_orientations(&app->view, types, axes);
    app_transform_update(app, mx, my, false);
}

void app_orientation_axes(App* app, vec3 axes[3]) {
    XformCtx c = app_xform_ctx(app);
    xform_axes(&c, app->scene.orientation, axes);
}

bool app_manip(App* app, Manip* g) {
    static const int kinds[TOOL_COUNT] = { 0, MANIP_MOVE, MANIP_ROTATE, MANIP_SCALE, MANIP_ALL };
    View3D* v = &app->view;
    if (app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_VERTEX_PAINT || app->mode == MODE_PAINT_GPENCIL ||
        app->mode == MODE_EDIT_GPENCIL)
        return false;
    if (app_mesh_tool_active(app)) return false; // an Edit Mode tool shows its own gizmo (app_meshtool.c)
    // The Gizmos popover: the active tool's manipulator, and the object gizmos whatever the tool
    int tool = app->tool > TOOL_SELECT && app->tool < TOOL_COUNT ? kinds[app->tool] : 0;
    int kind = gizmo_visibility(&v->gz, tool).manip_kinds;
    if (!kind) return false;
    if (v->modal != MODAL_NONE && v->manip.part < 0) return false; // G / R / S from the keyboard
    vec3 pivot, axes[3];
    if (!app_transform_pivot(app, &pivot)) return false;
    app_orientation_axes(app, axes);
    float sc = app->ui_scale;
    return manip_setup(g, v, kind, pivot, axes, app->prefs.gizmo_size * sc, 9.0f * sc);
}

void app_manip_begin(App* app, const Manip* g, int part, float mx, float my) {
    static const char* labels[4] = { "", N_("Mover"), N_("Rotacionar"), N_("Escalar") };
    ModalMode mode = manip_part_mode((ManipPart)part);
    if (mode == MODAL_NONE) return;
    app_transform_begin(app, mode, labels[mode]);
    if (app->view.modal == MODAL_NONE) return;
    manip_drag_begin(&app->view, g, (ManipPart)part, mx, my);
    app_transform_update(app, mx, my, false);
}

void app_transform_update(App* app, float mx, float my, bool snap) {
    View3D* v = &app->view;
    if (v->modal == MODAL_NONE) return;
    // snapping (app_hs.c): the increment steps, then the element under the mouse for moves
    bool inc = app_hs_snap_increment(app, snap);
    // the camera seen through: the mouse is measured in the view of the start (the camera as it was), else each frame
    // measured it in the view the motion had already moved (the move ran away, the turn spun)
    int cam = app->xform_cam >= 0 && app->xform_cam < app->scene.object_count && v->camera_view ? app->xform_cam : -1;
    Object cam_now;
    if (cam >= 0) {
        cam_now = app->scene.objects[cam];
        app->scene.objects[cam] = app->xform_cam_start;
        app_view_camera_into(app, v);
    }
    if (v->manip.part >= 0) manip_drag_update(v, mx, my, inc);
    else view3d_modal_compute(v, mx, my, inc);
    // typed values (Blender's NumInput) replace the mouse and the snapping
    if (!view3d_modal_numinput(v)) app_hs_snap_transform(app, mx, my, snap);
    if (app_gpencil_transforming(app)) {
        app_gpencil_transform_update(app);
        return;
    }
    if (cam >= 0) app->scene.objects[cam] = cam_now;
    XformCtx c = app_xform_ctx(app);
    xform_apply(&app->xform, &c, v);
    if (c.falloff && c.falloff->type == FALLOFF_RADIAL) { // MR-D: the radial falloff's size in the header
        size_t n = strlen(v->header);
        if (n + 1 < sizeof v->header)
            snprintf(v->header + n, sizeof v->header - n, TR("   Falloff radial %.3f m (roda)"), c.falloff->radius);
    }
    app_hs_snap_align(app);
    if (cam >= 0) app_view_camera_into(app, v); // the view through the camera where it is now
    app_retopo_after_transform(app); // Retopology: the moving vertices stay on the target
    if (!app_edit_mesh(app) && (app->mode == MODE_EDIT || app->mode == MODE_POSE)) {
        app_mirror_transform_apply(app); // X mirror: the pairs of the moved bones follow
        scene_update_world(&app->scene); // objects parented to the bones follow
    }
}

void app_transform_switch(App* app, ModalMode mode) {
    View3D* v = &app->view;
    if (v->modal == MODAL_NONE) return;
    ImGuiIO* io = igGetIO_Nil();
    static const char* labels[4] = { "", N_("Mover"), N_("Rotacionar"), N_("Escalar") };
    bool duplicating = app_gpencil_transforming(app) && app->xform_push_on_cancel; // its one step stays "Duplicar"
    if (mode != v->modal && !duplicating) snprintf(app->xform_label, sizeof app->xform_label, "%s", labels[mode]);
    view3d_modal_switch(v, mode, io->MousePos.x, io->MousePos.y);
    app->xform.mode = mode;
    app_transform_update(app, io->MousePos.x, io->MousePos.y, io->KeyCtrl);
}

void app_transform_end(App* app, bool confirm) {
    if (app->view.modal == MODAL_NONE) return;
    app_hs_transform_end(app);
    if (app_gpencil_transforming(app)) { // the strokes alone: one step on confirm, none on cancel
        app_gpencil_transform_end(app, confirm);
        view3d_modal_finish(&app->view);
        if (confirm || app->xform_push_on_cancel) undo_push(app, app->xform_label);
        app->xform_push_on_cancel = false;
        return;
    }
    XformCtx c = app_xform_ctx(app);
    if (!confirm) xform_restore(&app->xform, &c);
    view3d_modal_finish(&app->view);
    app->xform_cam = -1;
    app_origin_edit_end(app, confirm); // Affect Only Origins: the meshes stay where they were (same undo step)
    app_pivot_edit_end(app, confirm);  // Affect Only Pivots (MI31): the objects go back, the pivots stay moved
    if (confirm && app->autokey && app->mode == MODE_OBJECT)
        for (int i = 0; i < app->scene.object_count; i++)
            if (app->scene.objects[i].selected) app_autokey(app, i);
    if (confirm) app_autokey_bones(app);
    if (confirm) app_merge_after_transform(app); // Auto Merge Vertices (in the same undo step)
    if (confirm || app->xform_push_on_cancel) undo_push(app, app->xform_label);
    app->xform_push_on_cancel = false;
}

// ---------------------------------------------------------------------------
// Undo / redo: full snapshots of objects, meshes and the mode.
// ---------------------------------------------------------------------------

struct UndoState {
    char label[48];
    size_t bytes;        // what this state holds besides the shared mesh blocks and keys (the memory limit, undo_guard.h)
    Object* objects;
    int object_count;
    int active;
    int mesh_cap;
    MeshSnap** meshes;   // per mesh slot (NULL: unused), sharing equal blocks with the step before (mesh_undo.h)
    int armature_count;
    int* armature_slots;
    Armature* armatures; // deep copies (bones and their keys)
    int curve_count;
    int* curve_slots;
    Curve* curves;       // deep copies (splines and points)
    int hair_count;
    int* hair_slots;
    Hair* hairs;         // deep copies (guides, settings; no runtime)
    VolumeData* volumes; // the volume objects' slots (POD: settings; the caches are runtime, kept by uid)
    int volume_cap;
    GpUndo gpencil;      // the Grease Pencil slots (gpencil_undo.h): layers and frames, the drawings shared
    Material* materials; // names only (tree NULL): the trees are in material_trees
    void** material_trees; // nodetree_pack of each tree (only the used nodes and links)
    World world;         // the World's settings (tree NULL): its tree packed in world_tree (NULL: none)
    void* world_tree;
    void* comp_tree;      // nodetree_pack of the compositing tree (NULL: none)
    void* sim_tree;       // nodetree_pack of the simulation nodes (NULL: none)
    void* crowd_tree;     // nodetree_pack of the crowd nodes (NULL: none)
    void* geo_groups;     // geogroups_pack of the geometry node groups (NULL: none)
    void* sh_groups;      // shgroups_pack of the shader node groups (NULL: none)
    void* tex_graphs;     // texgraphs_pack of the texture graphs (NULL: none)
    bool use_compositing, use_sequencer;
    int material_count;
    Action* actions;     // deep copies, by slot (action_cap of them; unused slots stay unused)
    int action_cap;
    AnimLayer layers[TL_MAX_ANIM_LAYERS]; // deep (weight curves)
    int layer_count, layer_active;
    int scene_anim_action; // the scene's own curves (animprop.h)
    AnimGraph* graphs;   // plain data
    int graph_cap;
    TimeMarker* markers;
    int marker_count;
    struct ChannelSets* chsets; // deep copy (channel_set.h)
    struct NlaData* nla;        // deep copy (nla.h)
    struct HistorySet* history; // deep copy (history.h, MI29)
    struct UsdLink* usd_link;   // deep copy (usd_layers.h, P6): undoing an import drops its link too
    WorldRenderState world_render; // the World's render settings (exposure, transparent, color: world.h)
    SceneViewState view_state;     // the scene camera, the view transform and the look (scene.h)
    SceneTimeState time;           // the timeline's range, fps and preview range (anim.h)
    RigData rig;         // deep copy (driver curves)
    ModStack mods;       // the modifier stacks
    ParticleData particles; // particle settings and systems (their state is runtime: kept by uid, outdated by the keys)
    SceneCollections colls; // the collection tree and the object links (plain data)
    RigidWorld rigid;       // the rigid body world and its constraints (the solver runtime stays in the scene)
    SceneLighting lighting; // light groups, the mixer, the lights' files (plain data)
    RainSettings rain;      // the rain's settings (plain data; its maps are runtime)
    struct TexPaintData* tex; // the texturing projects (texpaint_data_copy: the texel blocks are shared, copy on write)
    struct DestructionData* destruction; // fractured objects (the simulation state is not undone)
    struct PipelineData* pipe;           // the pipeline: linked files and the linked objects (a copy, NULL: none)
    struct FoliageData* foliage;         // plants (the simulation state is not undone)
    struct Sequencer* seq;               // the sequencer (sounds, strips), a copy (NULL: none)
    struct TrackingData* tracking;       // the movie clips and their tracking (a copy; NULL: none)
    struct ViewLayers* view_layers;      // the render layers (a copy; NULL: none)
    struct SceneEmbeds* embeds;          // the embedded scenes (a copy; NULL: none)
    struct ShotList* shots;              // the cut list (a copy; NULL: none)
    struct TakeList* takes;              // the takes (a copy; NULL: none)
    struct MocapTakeRefs* mocap_takes;   // MC1: the scene's mocap takes (a copy; NULL: none)
    struct Drawover* drawover;           // the 2D drawings over the view (a deep copy; NULL: none)
    struct MaskSet* masks;               // the rotoscoping masks, a copy (NULL: none; mattes shared)
    SceneImage* images;  // the image list (plain data)
    int image_count;
    int mode;
    int edit_object;
    int edit_objects[TL_MAX_EDIT_OBJECTS]; // multi-object Edit Mode
    int edit_count;
    int mode_return;
    SelectMode select_mode;
};

// --- The actions in the undo states: key arrays shared between states -------------------------------------------
// A baked or mocap animation has millions of keys and an edit changes a few curves: each state copied every key (50 MB
// and ~20 ms a step in a scene of 1,3 million keys, 300 ms and gigabytes over the 32 steps in a longer session). A
// state's curve now holds the key array of the state before when the keys are the same bytes (a count of the states
// that hold it, in a header before the keys); only the curves that changed are copied. Only the undo states share
// these arrays: restoring copies them into the scene, which owns its own.
typedef struct UndoKeys {
    int64_t refs; // the states holding this array (the main thread only)
    BezKey keys[];
} UndoKeys;

static UndoKeys* undo_keys_head(BezKey* k) { return (UndoKeys*)((char*)k - offsetof(UndoKeys, keys)); }

static BezKey* undo_keys_new(const BezKey* src, int count) {
    UndoKeys* h = malloc(sizeof *h + sizeof *src * (size_t)count);
    if (!h) return NULL;
    h->refs = 1;
    memcpy(h->keys, src, sizeof *src * (size_t)count);
    return h->keys;
}

static void undo_keys_release(BezKey* k) {
    if (!k) return;
    UndoKeys* h = undo_keys_head(k);
    if (--h->refs <= 0) free(h);
}

static void undo_action_free(Action* a) {
    for (int c = 0; a->curves && c < a->curve_count; c++) undo_keys_release(a->curves[c].keys);
    free(a->curves);
    free(a->thumb_png);
    memset(a, 0, sizeof *a);
}

// dst: the state's copy of src (the scene's action); before: the same slot in the state before (NULL: none).
static bool undo_action_capture(Action* dst, const Action* src, const Action* before, size_t* bytes) {
    *dst = *src;
    dst->curves = NULL;
    dst->curve_count = dst->curve_cap = 0;
    dst->thumb_png = NULL;
    dst->thumb_png_size = 0;
    if (src->thumb_png && src->thumb_png_size > 0 && (dst->thumb_png = malloc((size_t)src->thumb_png_size)) != NULL) {
        memcpy(dst->thumb_png, src->thumb_png, (size_t)src->thumb_png_size);
        dst->thumb_png_size = src->thumb_png_size;
    }
    if (!src->curve_count) return true;
    dst->curves = undo_guard_calloc((size_t)src->curve_count, sizeof *dst->curves);
    if (!dst->curves) return false;
    *bytes += sizeof *dst->curves * (size_t)src->curve_count;
    if (before && !before->used) before = NULL;
    for (int c = 0; c < src->curve_count; c++) {
        const FCurve* sc = &src->curves[c];
        FCurve* d = &dst->curves[c];
        *d = *sc;
        d->keys = NULL;
        d->cap = d->count = 0;
        if (sc->count <= 0 || !sc->keys) {
            dst->curve_count++;
            continue;
        }
        const FCurve* bc = before && c < before->curve_count && before->curves ? &before->curves[c] : NULL;
        if (bc && bc->keys && bc->count == sc->count && memcmp(bc->keys, sc->keys, sizeof *sc->keys * (size_t)sc->count) == 0) {
            undo_keys_head(bc->keys)->refs++;
            d->keys = bc->keys; // the same keys as the state before
        } else if (!(d->keys = undo_keys_new(sc->keys, sc->count))) {
            undo_action_free(dst);
            return false;
        } else *bytes += sizeof *sc->keys * (size_t)sc->count; // the new keys (the shared ones: the state that made them)
        d->count = d->cap = sc->count;
        dst->curve_count++;
    }
    dst->curve_cap = dst->curve_count;
    return true;
}

// The scene's action dst as the state's src: the curves whose keys are already the same stay (a Select undone no
// longer frees and copies every key of the scene); the others are copied.
static void undo_action_restore(Action* dst, const Action* src) {
    if (!dst->used || dst->curve_count != src->curve_count || (src->curve_count && !dst->curves)) {
        if (dst->used) action_free(dst);
        if (!action_copy(dst, src)) memset(dst, 0, sizeof *dst);
        return;
    }
    bool changed = false;
    for (int c = 0; c < src->curve_count; c++) {
        FCurve* d = &dst->curves[c];
        const FCurve* sc = &src->curves[c];
        BezKey* keys = d->keys;
        int cap = d->cap;
        bool same = d->count == sc->count && (!sc->count || memcmp(keys, sc->keys, sizeof *keys * (size_t)sc->count) == 0);
        if (!same) {
            BezKey* nk = sc->count ? malloc(sizeof *nk * (size_t)sc->count) : NULL;
            if (sc->count && !nk) { // without memory: the whole action as before
                action_free(dst);
                if (!action_copy(dst, src)) memset(dst, 0, sizeof *dst);
                return;
            }
            if (nk) memcpy(nk, sc->keys, sizeof *nk * (size_t)sc->count);
            free(keys);
            keys = nk;
            cap = sc->count;
            changed = true;
        }
        float nf = d->norm_factor, no = d->norm_offset; // runtime of the Graph Editor
        *d = *sc;
        d->keys = keys;
        d->cap = cap;
        d->norm_factor = nf, d->norm_offset = no;
    }
    changed = changed || dst->manual_range != src->manual_range || dst->range_start != src->range_start ||
              dst->range_end != src->range_end || dst->cyclic != src->cyclic || dst->is_pose != src->is_pose ||
              strcmp(dst->name, src->name) != 0;
    FCurve* curves = dst->curves;
    int count = dst->curve_count, ccap = dst->curve_cap;
    uint32_t rev = dst->revision;
    free(dst->thumb_png);
    *dst = *src;
    dst->curves = curves;
    dst->curve_count = count;
    dst->curve_cap = ccap;
    dst->thumb_png = NULL;
    dst->thumb_png_size = 0;
    if (src->thumb_png && src->thumb_png_size > 0 && (dst->thumb_png = malloc((size_t)src->thumb_png_size)) != NULL) {
        memcpy(dst->thumb_png, src->thumb_png, (size_t)src->thumb_png_size);
        dst->thumb_png_size = src->thumb_png_size;
    }
    // the caches that compare the revision see a change only when there was one (a new number, never an old one)
    dst->revision = changed ? (rev > src->revision ? rev : src->revision) + 1u : rev;
}

// Where a slow undo step's capture went (the slow step's warning lists the parts over 5 ms)
#define UNDO_PARTS 9
static const char* const k_undo_part[UNDO_PARTS] = { "malhas", "armatures", "curvas e hair", "árvores", "actions", "nla/histórico", "rig/mods/partículas", "imagens/texturas/pipeline/seq", "tracking/camadas/tomadas/máscaras" };
static double g_undo_part_ms[UNDO_PARTS];
#define UNDO_MARK(i) do { double um_ = tl_time_seconds(); g_undo_part_ms[i] = (um_ - ut_) * 1000.0; ut_ = um_; } while (0)
static void undo_free(UndoState* u);
// What a state must hold: a part that could not be copied drops the whole state (undo_guard.h). The first part that
// failed goes to the log.
#define UNDO_NEED(cond, part) do { if (!(cond) && ok) { ok = false; failed = (part); } } while (0)
static UndoState* undo_capture(App* app, const char* label, const UndoState* prev) {
    double ut_ = tl_time_seconds();
    Scene* s = &app->scene;
    UndoState* u = undo_guard_calloc(1, sizeof *u);
    if (!u) {
        tl_log(TL_LOG_WARN, "desfazer sem memória: o passo (%s) não foi guardado", label ? label : "?");
        return NULL;
    }
    bool ok = true;
    const char* failed = NULL;
    snprintf(u->label, sizeof u->label, "%s", label ? label : "");
    u->objects = undo_guard_malloc(sizeof *u->objects * (s->object_count ? s->object_count : 1));
    UNDO_NEED(u->objects, "objetos");
    if (u->objects) {
        u->object_count = s->object_count;
        memcpy(u->objects, s->objects, sizeof *u->objects * s->object_count);
    }
    u->bytes = sizeof *u + sizeof *u->objects * (size_t)s->object_count;
    u->active = s->active;
    u->meshes = ok ? undo_guard_calloc(s->mesh_cap ? (size_t)s->mesh_cap : 1, sizeof *u->meshes) : NULL;
    UNDO_NEED(u->meshes, "malhas");
    if (u->meshes) {
        u->mesh_cap = s->mesh_cap;
        u->bytes += sizeof *u->meshes * (size_t)s->mesh_cap;
        // every used mesh or none: a missing one made undo free a mesh the objects still pointed at
        UNDO_NEED(undo_meshes_capture(u->meshes, s->meshes, s->mesh_cap, prev ? prev->meshes : NULL, prev ? prev->mesh_cap : 0), "malhas");
    }
    UNDO_MARK(0);
    int k = 0, narm = 0;
    for (int i = 0; ok && i < s->armature_cap; i++) narm += s->armatures[i].used ? 1 : 0;
    u->armature_slots = ok ? undo_guard_malloc(sizeof *u->armature_slots * (narm ? narm : 1)) : NULL;
    u->armatures = ok ? undo_guard_calloc(narm ? narm : 1, sizeof *u->armatures) : NULL;
    UNDO_NEED(u->armature_slots && u->armatures, "armatures");
    for (int i = 0; ok && i < s->armature_cap; i++) {
        if (!s->armatures[i].used) continue;
        u->armature_slots[k] = i;
        UNDO_NEED(armature_copy(&u->armatures[k], &s->armatures[i]), "armatures");
        u->armature_count = ++k; // freed with the state, the one that failed too (its copy is left freeable)
        u->bytes += sizeof(int) + undo_bytes_armature(&s->armatures[i]);
    }
    UNDO_MARK(1);
    int ncurve = 0, nhair = 0;
    for (int i = 0; ok && i < s->curve_cap; i++) ncurve += s->curves[i].used ? 1 : 0;
    u->curve_slots = ok ? undo_guard_malloc(sizeof *u->curve_slots * (ncurve ? ncurve : 1)) : NULL;
    u->curves = ok ? undo_guard_calloc(ncurve ? ncurve : 1, sizeof *u->curves) : NULL;
    UNDO_NEED(u->curve_slots && u->curves, "curvas");
    k = 0;
    for (int i = 0; ok && i < s->curve_cap; i++) {
        if (!s->curves[i].used) continue;
        u->curve_slots[k] = i;
        UNDO_NEED(curve_copy(&u->curves[k], &s->curves[i]), "curvas");
        u->curve_count = ++k;
        u->bytes += sizeof(int) + undo_bytes_curve(&s->curves[i]);
    }
    for (int i = 0; ok && i < s->hair_cap; i++) nhair += s->hairs[i].used ? 1 : 0;
    u->hair_slots = ok ? undo_guard_malloc(sizeof *u->hair_slots * (nhair ? nhair : 1)) : NULL;
    u->hairs = ok ? undo_guard_calloc(nhair ? nhair : 1, sizeof *u->hairs) : NULL;
    UNDO_NEED(u->hair_slots && u->hairs, "hair");
    k = 0;
    for (int i = 0; ok && i < s->hair_cap; i++) {
        if (!s->hairs[i].used) continue;
        u->hair_slots[k] = i;
        UNDO_NEED(hair_copy(&u->hairs[k], &s->hairs[i]), "hair");
        u->hair_count = ++k;
        u->bytes += sizeof(int) + undo_bytes_hair(&s->hairs[i]);
    }
    UNDO_MARK(2);
    if (ok && s->volume_cap) {
        u->volumes = undo_guard_malloc(sizeof *u->volumes * (size_t)s->volume_cap);
        UNDO_NEED(u->volumes, "volumes");
        if (u->volumes) {
            u->volume_cap = s->volume_cap;
            memcpy(u->volumes, s->volumes, sizeof *u->volumes * (size_t)s->volume_cap);
            u->bytes += sizeof *u->volumes * (size_t)s->volume_cap;
        }
    }
    if (ok && s->comp_tree) {
        UNDO_NEED((u->comp_tree = nodetree_pack(s->comp_tree)) != NULL, "árvores");
        u->bytes += undo_bytes_nodetree(s->comp_tree);
    }
    if (ok && s->sim_tree) {
        UNDO_NEED((u->sim_tree = nodetree_pack(s->sim_tree)) != NULL, "árvores");
        u->bytes += undo_bytes_nodetree(s->sim_tree);
    }
    if (ok && s->crowd_tree) {
        UNDO_NEED((u->crowd_tree = nodetree_pack(s->crowd_tree)) != NULL, "árvores");
        u->bytes += undo_bytes_nodetree(s->crowd_tree);
    }
    if (ok) {
        u->geo_groups = geogroups_pack(s); // (NULL also means none)
        u->tex_graphs = texgraphs_pack(s);
    }
    if (ok && shgroup_count(s)) {
        bool packed = false;
        u->sh_groups = shgroups_pack(s, &packed);
        UNDO_NEED(packed, "árvores");
        u->bytes += shgroups_pack_bytes(u->sh_groups);
    }
    if (ok) { // the Grease Pencil slots (their drawing blocks are shared: gp_undo_bytes counts them once)
        UNDO_NEED(gp_undo_capture(&u->gpencil, s), "grease pencil");
        u->bytes += (sizeof(GpData) + sizeof(int)) * (size_t)u->gpencil.count;
    }
    u->use_compositing = s->use_compositing;
    u->use_sequencer = s->use_sequencer;
    u->materials = ok ? undo_guard_calloc(s->material_count ? s->material_count : 1, sizeof *u->materials) : NULL;
    u->material_trees = ok ? undo_guard_calloc(s->material_count ? s->material_count : 1, sizeof *u->material_trees) : NULL;
    UNDO_NEED(u->materials && u->material_trees, "materiais");
    if (ok) {
        u->material_count = s->material_count;
        u->bytes += (sizeof *u->materials + sizeof *u->material_trees) * (size_t)s->material_count;
    }
    for (int i = 0; ok && i < s->material_count; i++) {
        u->materials[i] = s->materials[i]; // the name and the instance fields (material_instance.h)
        u->materials[i].tree = NULL;
        if (s->materials[i].tree) {
            UNDO_NEED((u->material_trees[i] = nodetree_pack(s->materials[i].tree)) != NULL, "árvores");
            u->bytes += undo_bytes_nodetree(s->materials[i].tree);
        }
    }
    UNDO_MARK(3);
    u->world = s->world;
    u->world.tree = NULL;
    if (ok && s->world.tree) {
        UNDO_NEED((u->world_tree = nodetree_pack(s->world.tree)) != NULL, "árvores");
        u->bytes += undo_bytes_nodetree(s->world.tree);
    }
    u->actions = ok ? undo_guard_calloc(s->action_cap ? s->action_cap : 1, sizeof *u->actions) : NULL;
    UNDO_NEED(u->actions, "actions");
    if (u->actions) {
        u->action_cap = s->action_cap;
        u->bytes += sizeof *u->actions * (size_t)s->action_cap;
    }
    for (int i = 0; ok && i < s->action_cap; i++)
        if (s->actions[i].used)
            UNDO_NEED(undo_action_capture(&u->actions[i], &s->actions[i], prev && i < prev->action_cap && prev->actions ? &prev->actions[i] : NULL, &u->bytes),
                      "actions");
    UNDO_MARK(4);
    if (ok) {
        u->layer_count = s->layer_count;
        UNDO_NEED(anim_layers_copy(u->layers, s->layers, s->layer_count), "camadas de animação");
    }
    u->layer_active = s->layer_active;
    u->scene_anim_action = s->scene_anim_action;
    u->graphs = ok ? undo_guard_malloc(sizeof *u->graphs * (size_t)(s->graph_cap ? s->graph_cap : 1)) : NULL;
    UNDO_NEED(u->graphs, "animgraphs");
    if (u->graphs) {
        u->graph_cap = s->graph_cap;
        if (s->graph_cap) memcpy(u->graphs, s->graphs, sizeof *u->graphs * (size_t)s->graph_cap);
        u->bytes += sizeof *u->graphs * (size_t)s->graph_cap;
    }
    u->markers = ok ? undo_guard_malloc(sizeof *u->markers * (size_t)(s->marker_count ? s->marker_count : 1)) : NULL;
    UNDO_NEED(u->markers, "marcadores");
    if (u->markers) {
        u->marker_count = s->marker_count;
        if (s->marker_count) memcpy(u->markers, s->markers, sizeof *u->markers * (size_t)s->marker_count);
        u->bytes += sizeof *u->markers * (size_t)s->marker_count;
    }
    if (ok) {
        UNDO_NEED(!s->chsets || (u->chsets = channel_sets_copy(s->chsets)) != NULL, "conjuntos de canais");
        u->nla = nla_copy(s->nla);                 // (NULL also for no tracks)
        u->history = history_set_copy(s->history); // (NULL also for empty)
        UNDO_NEED(!s->usd_link || (u->usd_link = usd_link_copy(s->usd_link)) != NULL, "usd");
    }
    UNDO_MARK(5);
    if (ok) {
        UNDO_NEED(rig_data_copy(&u->rig, &s->rig), "rig");
        UNDO_NEED(modstack_copy(&u->mods, &s->mods), "modificadores");
        UNDO_NEED(particle_data_copy(&u->particles, &s->particles), "partículas");
        UNDO_NEED(colls_copy(&u->colls, &s->colls), "coleções");
        UNDO_NEED(rigid_world_copy(&u->rigid, &s->rigid), "corpos rígidos");
    }
    u->lighting = s->lighting;
    u->rain = s->rain;
    UNDO_MARK(6);
    if (ok) {
        UNDO_NEED(imagelib_copy(&u->images, &u->image_count, s->images, s->image_count), "imagens");
        u->bytes += sizeof *u->images * (size_t)u->image_count;
        UNDO_NEED(!s->tex || (u->tex = texpaint_data_copy(s->tex)) != NULL, "texturas");
        UNDO_NEED(!s->destruction || (u->destruction = destruction_data_copy(s->destruction)) != NULL, "destruição");
        UNDO_NEED(!s->pipe || (u->pipe = pipeline_copy(s->pipe)) != NULL, "pipeline");
        UNDO_NEED(!s->foliage || (u->foliage = foliage_data_copy(s->foliage)) != NULL, "vegetação");
    }
    if (ok && s->seq) {
        if ((u->seq = undo_guard_malloc(sizeof *u->seq)) != NULL && !seq_copy(u->seq, s->seq)) {
            free(u->seq);
            u->seq = NULL;
        }
        UNDO_NEED(u->seq, "sequenciador");
    }
    UNDO_MARK(7);
    if (ok) UNDO_NEED(!s->tracking || (u->tracking = tracking_copy(s->tracking)) != NULL, "tracking");
#define UNDO_POD(f, part)                                                                                              \
    if (ok && s->f) {                                                                                                 \
        UNDO_NEED((u->f = undo_guard_malloc(sizeof *u->f)) != NULL, part);                                            \
        if (u->f) {                                                                                                   \
            *u->f = *s->f;                                                                                            \
            u->bytes += sizeof *u->f;                                                                                 \
        }                                                                                                             \
    }
    UNDO_POD(view_layers, "camadas de render")
    UNDO_POD(embeds, "cenas embutidas")
    UNDO_POD(shots, "cortes")
    UNDO_POD(takes, "takes")
    UNDO_POD(mocap_takes, "takes de mocap") // MC1
#undef UNDO_POD
    if (ok && s->drawover) {
        if ((u->drawover = undo_guard_malloc(sizeof *u->drawover)) != NULL && !drawover_copy(u->drawover, s->drawover)) {
            free(u->drawover);
            u->drawover = NULL;
        }
        UNDO_NEED(u->drawover, "desenho sobre a vista");
    }
    if (ok && s->masks) {
        if ((u->masks = undo_guard_malloc(sizeof *u->masks)) != NULL && !mask_set_copy(u->masks, s->masks)) {
            free(u->masks);
            u->masks = NULL;
        }
        UNDO_NEED(u->masks, "máscaras");
    }
    UNDO_MARK(8);
    if (!ok) { // never a partial state: undoing to it would drop from the scene what it lacks
        tl_log(TL_LOG_WARN, "desfazer sem memória: o passo (%s) não foi guardado (falhou: %s)", label ? label : "?", failed ? failed : "?");
        undo_free(u);
        return NULL;
    }
    world_render_capture(&u->world_render, &s->render);
    scene_view_capture(&u->view_state, s);
    scene_time_capture(&u->time, s);
    u->mode = app->mode;
    u->edit_object = app->edit_object;
    memcpy(u->edit_objects, app->edit_objects, sizeof u->edit_objects);
    u->edit_count = app->edit_count;
    u->mode_return = app->mode_return;
    u->select_mode = app->select_mode;
    return u;
}
#undef UNDO_NEED

static void undo_free(UndoState* u) {
    if (!u) return;
    for (int i = 0; u->meshes && i < u->mesh_cap; i++) mesh_snap_free(u->meshes[i]);
    free(u->meshes);
    for (int i = 0; i < u->armature_count; i++) armature_free(&u->armatures[i]);
    free(u->armatures);
    free(u->armature_slots);
    for (int i = 0; i < u->curve_count && u->curves; i++) curve_free(&u->curves[i]);
    free(u->curves);
    free(u->curve_slots);
    for (int i = 0; i < u->hair_count && u->hairs; i++) hair_free(&u->hairs[i]);
    free(u->hairs);
    free(u->hair_slots);
    free(u->volumes);
    gp_undo_free(&u->gpencil);
    for (int i = 0; i < u->material_count && u->material_trees; i++) free(u->material_trees[i]);
    free(u->material_trees);
    free(u->world_tree);
    free(u->comp_tree);
    free(u->sim_tree);
    free(u->crowd_tree);
    geogroups_pack_free(u->geo_groups);
    shgroups_pack_free(u->sh_groups);
    texgraphs_pack_free(u->tex_graphs);
    free(u->materials);
    for (int i = 0; i < u->action_cap && u->actions; i++)
        if (u->actions[i].used) undo_action_free(&u->actions[i]);
    free(u->actions);
    for (int l = 0; l < u->layer_count; l++) fcurve_free(&u->layers[l].weight_curve);
    free(u->graphs);
    rig_data_free(&u->rig);
    modstack_free(&u->mods);
    particle_data_free(&u->particles);
    colls_free(&u->colls);
    free(u->rigid.constraints); // (the copy has no runtime)
    texpaint_data_free(u->tex);
    destruction_data_free(u->destruction);
    pipeline_free(u->pipe);
    foliage_data_free(u->foliage);
    tracking_free(u->tracking);
    free(u->view_layers);
    free(u->embeds);
    free(u->shots);
    free(u->takes);
    free(u->mocap_takes);
    drawover_free(u->drawover);
    free(u->drawover);
    if (u->seq) {
        seq_free(u->seq);
        free(u->seq);
    }
    if (u->masks) {
        mask_set_free(u->masks);
        free(u->masks);
    }
    imagelib_free_tiles(u->images, u->image_count);
    free(u->images);
    free(u->markers);
    channel_sets_free(u->chsets);
    nla_free(u->nla);
    history_set_free(u->history);
    usd_link_free(u->usd_link);
    free(u->objects);
    free(u);
}

// False without memory: the scene is left as it was (the step is refused).
static bool undo_apply(App* app, const UndoState* u) {
    Scene* s = &app->scene;
    double t_apply = tl_time_seconds();
    int slots = 0, arm_slots = 0, curve_slots = 0;
    for (int i = 0; i < u->curve_count; i++)
        if (u->curve_slots[i] + 1 > curve_slots) curve_slots = u->curve_slots[i] + 1;
    for (int i = 0; u->meshes && i < u->mesh_cap; i++)
        if (u->meshes[i]) slots = i + 1;
    for (int i = 0; i < u->armature_count; i++)
        if (u->armature_slots[i] + 1 > arm_slots) arm_slots = u->armature_slots[i] + 1;
    // The arrays first, before anything is freed: without memory the scene stays whole and the step is refused
    if (!u->meshes || !scene_reserve_objects(s, u->object_count) || !scene_reserve_meshes(s, slots) ||
        !scene_reserve_materials(s, u->material_count) || !scene_reserve_armatures(s, arm_slots) ||
        !scene_reserve_curves(s, curve_slots) ||
        !shgroups_unpack(s, u->sh_groups)) { // the shader node groups: last, all or nothing (before the materials' trees)
        app_set_status(app, TR("Memória insuficiente para desfazer"));
        tl_log(TL_LOG_WARN, "desfazer sem memória: o passo (%s) foi recusado, a cena ficou como estava", u->label);
        return false;
    }
    app_gpencil_cancel(app); // the stroke being drawn is not in the scene
    if (app_gpencil_transforming(app)) { // nor is a transform of strokes still running
        app->xform_push_on_cancel = false;
        app_transform_end(app, false);
    }
    app_weight_tasks_cancel(app); // their meshes are replaced
    if (app->stroke.active) wpaint_stroke_end(&app->stroke);
    if (app->vstroke.active) vpaint_stroke_end(&app->vstroke);
    // Meshes the step doesn't have go; the others are restored in place below (their GPU buffers stay). A mesh an
    // object of the step still points at is never freed (it would be left dangling).
    for (int i = 0; i < s->mesh_cap; i++) {
        if (!s->meshes[i].used || (i < u->mesh_cap && u->meshes[i])) continue;
        bool pointed = false;
        for (int o = 0; o < u->object_count && !pointed; o++) pointed = object_has_mesh(&u->objects[o]) && u->objects[o].mesh == i;
        if (pointed) continue;
        renderer_release_mesh(&app->renderer, &app->vk, &s->meshes[i]);
        mesh_free(&s->meshes[i]);
    }
    for (int i = 0; i < s->armature_cap; i++)
        if (s->armatures[i].used) armature_free(&s->armatures[i]);
    for (int i = 0; i < s->curve_cap; i++)
        if (s->curves[i].used) curve_free(&s->curves[i]);
    memcpy(s->objects, u->objects, sizeof *u->objects * u->object_count);
    s->object_count = u->object_count;
    s->active = u->active;
    // The sculpted mesh tells which position blocks changed (only those leaves of the session are refreshed)
    int sculpt_mesh = app_sculpt_mesh_index(app), sculpt_bits = -1;
    uint8_t* sculpt_chunks = NULL;
    uint32_t sculpt_chunk_verts = 0;
    for (int i = 0; i < u->mesh_cap; i++) {
        if (!u->meshes[i]) continue;
        Mesh* m = &s->meshes[i];
        if (!m->used) mesh_reset(m);
        int bits = i == sculpt_mesh ? mesh_snap_restore_ex(m, u->meshes[i], &sculpt_chunks, &sculpt_chunk_verts)
                                    : mesh_snap_restore(m, u->meshes[i]);
        if (i == sculpt_mesh) sculpt_bits = bits;
        if (bits < 0) app_set_status(app, TR("Memória insuficiente para desfazer"));
    }
    for (int i = 0; i < u->armature_count; i++) armature_copy(&s->armatures[u->armature_slots[i]], &u->armatures[i]);
    for (int i = 0; i < u->curve_count; i++) curve_copy(&s->curves[u->curve_slots[i]], &u->curves[i]);
    for (int i = 0; i < s->object_count; i++) s->objects[i].curve_key = 0; // the evaluations follow the restored curves
    // Hair: a slot that stays keeps its runtime (the children's table, millions of roots, is made again only when its
    // inputs differ) and its GPU state
    int hair_slots = 0;
    for (int i = 0; i < u->hair_count; i++)
        if (u->hair_slots[i] + 1 > hair_slots) hair_slots = u->hair_slots[i] + 1;
    if (scene_reserve_hairs(s, hair_slots)) {
        bool* kept = calloc((size_t)(s->hair_cap ? s->hair_cap : 1), sizeof *kept);
        for (int i = 0; i < u->hair_count && kept; i++) {
            Hair* h = &s->hairs[u->hair_slots[i]];
            struct HairRuntime* rt = h->used ? h->rt : NULL;
            uint32_t uid = h->used ? h->gpu_uid : 0, uid_rt = h->used ? h->gpu_uid_rt : 0;
            if (h->used) {
                h->rt = NULL;
                hair_free(h);
            }
            if (hair_copy(h, &u->hairs[i])) {
                h->rt = rt;
                h->gpu_uid = uid;
                h->gpu_uid_rt = uid_rt;
                hair_shapes_changed(h); // the guide table is made again from the restored guides
            } else if (rt) {
                Hair tmp;
                memset(&tmp, 0, sizeof tmp);
                tmp.rt = rt;
                hair_free(&tmp);
            }
            kept[u->hair_slots[i]] = true;
        }
        for (int i = 0; i < s->hair_cap && kept; i++)
            if (s->hairs[i].used && !kept[i]) hair_free(&s->hairs[i]);
        free(kept);
    }
    if (scene_reserve_volumes(s, u->volume_cap)) {
        for (int i = 0; i < s->volume_cap; i++) s->volumes[i].used = false;
        if (u->volumes) memcpy(s->volumes, u->volumes, sizeof *s->volumes * (size_t)u->volume_cap);
    }
    if (!gp_undo_restore(&u->gpencil, s)) app_set_status(app, TR("Memória insuficiente para desfazer"));
    for (int i = 0; i < s->material_count; i++) material_free(&s->materials[i]);
    for (int i = 0; i < u->material_count; i++) {
        material_copy(&s->materials[i], &u->materials[i]); // the name and a default tree
        if (s->materials[i].tree && u->material_trees[i]) nodetree_unpack(u->material_trees[i], s->materials[i].tree);
    }
    {
        NodeTree* wt = s->world.tree; // the World: settings, and its tree (made or dropped as it was)
        s->world = u->world;
        if (u->world_tree) {
            if (!wt) wt = malloc(sizeof *wt);
            if (wt) nodetree_unpack(u->world_tree, wt);
            s->world.tree = wt;
        } else {
            free(wt);
            s->world.tree = NULL;
        }
    }
    s->material_count = u->material_count;
    // the compositing tree
    if (u->comp_tree) {
        if (!s->comp_tree) s->comp_tree = malloc(sizeof *s->comp_tree);
        if (s->comp_tree) nodetree_unpack(u->comp_tree, s->comp_tree);
    } else {
        free(s->comp_tree);
        s->comp_tree = NULL;
    }
    if (u->sim_tree) { // the simulation nodes (the sync then brings the objects in step)
        if (!s->sim_tree) s->sim_tree = malloc(sizeof *s->sim_tree);
        if (s->sim_tree) nodetree_unpack(u->sim_tree, s->sim_tree);
    } else {
        free(s->sim_tree);
        s->sim_tree = NULL;
    }
    if (u->crowd_tree) { // the crowd nodes (the crowds follow at the next evaluation)
        if (!s->crowd_tree) s->crowd_tree = malloc(sizeof *s->crowd_tree);
        if (s->crowd_tree) nodetree_unpack(u->crowd_tree, s->crowd_tree);
    } else {
        free(s->crowd_tree);
        s->crowd_tree = NULL;
    }
    geogroups_unpack(s, u->geo_groups); // the geometry node groups (the modifiers follow by their hash)
    texgraphs_unpack(s, u->tex_graphs); // the texture graphs (I33)
    s->use_compositing = u->use_compositing;
    s->use_sequencer = u->use_sequencer;
    rig_data_free(&s->rig);
    rig_data_copy(&s->rig, &u->rig);
    modstack_free(&s->mods);
    modstack_copy(&s->mods, &u->mods);
    particle_data_free(&s->particles);
    particle_data_copy(&s->particles, &u->particles);
    colls_free(&s->colls);
    colls_copy(&s->colls, &u->colls);
    {
        void* rt = s->rigid.rt; // the solver's runtime stays (its cache resets when the bodies differ)
        RigidWorld w;
        if (rigid_world_copy(&w, &u->rigid)) {
            free(s->rigid.constraints);
            s->rigid = w;
            s->rigid.rt = rt;
        }
    }
    s->lighting = u->lighting;
    s->rain = u->rain;
    scene_colls_update(s);
    world_render_restore(&s->render, &u->world_render);
    scene_view_restore(s, &u->view_state);
    scene_time_restore(s, &u->time); // app_evaluate (below) evaluates the current frame
    imagelib_free_tiles(s->images, s->image_count);
    free(s->images); // the image list as it was (images the nodes use come back with the next imagelib_sync)
    s->images = NULL;
    s->image_count = s->image_cap = 0;
    if (imagelib_copy(&s->images, &s->image_count, u->images, u->image_count)) s->image_cap = s->image_count;
    // Texturing: the projects as they were (blocks shared with the step; the composite caches stay and follow the
    // revisions), then the texset images catch up
    if (u->tex || s->tex) {
        app_texpaint_after_undo(app); // the stroke goes back while its set is still alive (it is freed below)
        TexPaintData* tc = u->tex ? texpaint_data_copy(u->tex) : calloc(1, sizeof *tc);
        if (tc) texpaint_data_restore(s, tc);
        texpaint_images_stale(s);
    }
    // Destruction: the records as they were (the simulation starts again from them)
    destruction_data_free(s->destruction);
    s->destruction = destruction_data_copy(u->destruction);
    pipeline_free(s->pipe); // the pipeline as it was (its libraries are not read again)
    s->pipe = pipeline_copy(u->pipe);
    foliage_data_free(s->foliage);
    s->foliage = foliage_data_copy(u->foliage);
    // The tracking as it was (the clips' cached frames move to the copy)
    tracking_restore(s, u->tracking);
    free(s->view_layers);
    s->view_layers = NULL;
    if (u->view_layers && (s->view_layers = malloc(sizeof *s->view_layers)) != NULL) *s->view_layers = *u->view_layers;
    free(s->embeds); // the embedded scenes as they were (their views follow: scene_embed_update)
    s->embeds = NULL;
    if (u->embeds && (s->embeds = malloc(sizeof *s->embeds)) != NULL) *s->embeds = *u->embeds;
    free(s->shots);
    s->shots = NULL;
    if (u->shots && (s->shots = malloc(sizeof *s->shots)) != NULL) *s->shots = *u->shots;
    free(s->takes);
    s->takes = NULL;
    if (u->takes && (s->takes = malloc(sizeof *s->takes)) != NULL) *s->takes = *u->takes;
    free(s->mocap_takes); // MC1
    s->mocap_takes = NULL;
    if (u->mocap_takes && (s->mocap_takes = malloc(sizeof *s->mocap_takes)) != NULL) *s->mocap_takes = *u->mocap_takes;
    drawover_free(s->drawover);
    free(s->drawover);
    s->drawover = NULL;
    if (u->drawover && (s->drawover = malloc(sizeof *s->drawover)) != NULL && !drawover_copy(s->drawover, u->drawover)) {
        free(s->drawover);
        s->drawover = NULL;
    }
    // The sequencer as it was (the mixer's plan follows it: app_audio_tick)
    scene_sequencer_free(s);
    if (u->seq && (s->seq = malloc(sizeof *s->seq)) != NULL && !seq_copy(s->seq, u->seq)) {
        free(s->seq);
        s->seq = NULL;
    }
    // The rotoscoping masks as they were
    scene_masks_free(s);
    if (u->masks && (s->masks = malloc(sizeof *s->masks)) != NULL && !mask_set_copy(s->masks, u->masks)) {
        free(s->masks);
        s->masks = NULL;
    }
    // Animation: actions by slot, the layer stack, the graphs and markers
    if (u->action_cap > s->action_cap) {
        Action* na = realloc(s->actions, sizeof *na * (size_t)u->action_cap);
        if (na) {
            memset(na + s->action_cap, 0, sizeof *na * (size_t)(u->action_cap - s->action_cap));
            s->actions = na;
            s->action_cap = u->action_cap;
        }
    }
    for (int i = 0; i < s->action_cap; i++) { // the curves already as in the state stay (undo_action_restore)
        const Action* src = u->actions && i < u->action_cap ? &u->actions[i] : NULL;
        if (src && src->used) undo_action_restore(&s->actions[i], src);
        else if (s->actions[i].used) action_free(&s->actions[i]);
        else memset(&s->actions[i], 0, sizeof s->actions[i]);
    }
    anim_layers_free(s);
    memset(s->layers, 0, sizeof s->layers);
    anim_layers_copy(s->layers, u->layers, u->layer_count);
    s->layer_count = u->layer_count;
    s->layer_active = u->layer_active;
    s->scene_anim_action = u->scene_anim_action;
    if (u->graph_cap > s->graph_cap) {
        AnimGraph* ng = realloc(s->graphs, sizeof *ng * (size_t)u->graph_cap);
        if (ng) {
            s->graphs = ng;
            s->graph_cap = u->graph_cap;
        }
    }
    if (s->graphs) memset(s->graphs, 0, sizeof *s->graphs * (size_t)s->graph_cap);
    if (u->graphs && u->graph_cap <= s->graph_cap) memcpy(s->graphs, u->graphs, sizeof *s->graphs * (size_t)u->graph_cap);
    if (u->marker_count > s->marker_cap) {
        TimeMarker* nm = realloc(s->markers, sizeof *nm * (size_t)u->marker_count);
        if (nm) {
            s->markers = nm;
            s->marker_cap = u->marker_count;
        }
    }
    s->marker_count = u->marker_count <= s->marker_cap ? u->marker_count : 0;
    if (s->marker_count) memcpy(s->markers, u->markers, sizeof *s->markers * (size_t)s->marker_count);
    channel_sets_free(s->chsets);
    s->chsets = channel_sets_copy(u->chsets);
    nla_free(s->nla);
    s->nla = nla_copy(u->nla);
    history_set_free(s->history);
    s->history = history_set_copy(u->history);
    usd_link_free(s->usd_link);
    s->usd_link = usd_link_copy(u->usd_link);
    animgraph_runtime_reset(s);
    app->mode = u->mode;
    app->edit_object = u->edit_object;
    app->mode_return = u->mode_return;
    app_edit_set_list(app, u->edit_objects, u->edit_count);
    // The vertex/edge/face select mode is a tool setting: undo leaves the user's choice alone.
    if (app->mode != MODE_OBJECT) {
        Object* o = app_mode_object(app);
        bool gp = gpx_mode_holds(s, app->mode, app->edit_object); // Ctrl+Z stays in Draw and Edit Mode
        bool ok = gp || (o && (app->mode == MODE_EDIT ? (app_edit_mesh(app) || app_edit_armature(app) || app_edit_curve(app))
                        : app->mode == MODE_POSE ? app_pose_armature(app) != NULL
                        : app->mode == MODE_SCULPT || app->mode == MODE_TEXTURE_PAINT || app->mode == MODE_VERTEX_PAINT
                            ? o && o->type == OBJ_MESH && o->mesh >= 0
                                                 : app_paint_mesh(app) != NULL));
        if (!ok) {
            app->mode = MODE_OBJECT;
            app->edit_object = -1;
            app->mode_return = MODE_OBJECT;
            app->edit_count = 0;
            app_edit_sync_flags(app);
        }
    }
    // Sculpt Mode's session follows the step (refreshed, rebuilt, made or freed)
    if (app->sculpt) app_sculpt_after_undo(app, sculpt_mesh >= 0 ? sculpt_bits : MESH_SNAP_TOPOLOGY, sculpt_chunks, sculpt_chunk_verts);
    free(sculpt_chunks);
    double te = tl_time_seconds();
    app->undo_ms_restore = (te - t_apply) * 1000.0;
    app_evaluate(app);
    app->undo_ms_eval = (tl_time_seconds() - te) * 1000.0;
    return true;
}

// The oldest state goes (its blocks shared with the next ones stay).
static void undo_drop_oldest(App* app) {
    undo_free(app->undo[0]);
    memmove(app->undo, app->undo + 1, sizeof app->undo[0] * (size_t)(app->undo_count - 1));
    app->undo_count--;
    if (app->undo_pos > 0) app->undo_pos--;
}

void app_undo_states_free(UndoState** states, int count) {
    for (int i = 0; i < count; i++) undo_free(states[i]);
}

size_t app_undo_memory(const App* app) {
    size_t b = mesh_snap_memory(); // the mesh blocks, attributes and shape keys of every state (shared once)
    b += gp_undo_bytes(&app->scene); // the Grease Pencil drawing blocks only the states hold (shared once)
    for (int i = 0; i < app->undo_count; i++)
        if (app->undo[i]) b += app->undo[i]->bytes;
    return b;
}

size_t app_undo_memory_limit(const App* app) { return undo_memory_limit_bytes(app->prefs.undo_memory_mb, undo_physical_ram()); }

void undo_reset(App* app) {
    app_weight_tasks_cancel(app);
    app_track_bg_cancel(app); // a new or opened file: the tracking of the old one is dropped
    for (int i = 0; i < app->undo_count; i++) undo_free(app->undo[i]);
    app->undo_count = 0;
    UndoState* u = undo_capture(app, N_("Original"), NULL);
    if (u) app->undo[app->undo_count++] = u; // without memory: no history (the next step starts it)
    else app_set_status(app, TR("Memória insuficiente para desfazer"));
    app->undo_pos = 0;
}

void undo_push(App* app, const char* label) {
    if (app_undo_gesture_holds(app)) return;          // inside one gesture: its end pushes the one step (app_gesture.c)
    if (app_edit_each_defer_undo(app, label)) return; // EDIT_EACH: one step for every object, pushed when the loop ends
    tl_log_action("passo: %s", label ? label : "?");
    // Drop the redo branch, then the oldest state when full.
    for (int i = app->undo_pos + 1; i < app->undo_count; i++) undo_free(app->undo[i]);
    app->undo_count = app->undo_pos + 1;
    // Preferences > Save & Load > Undo: steps (the states are one more: the original) and memory
    int steps = app->prefs.undo_steps < 1 ? 1 : (app->prefs.undo_steps > TL_UNDO_MAX - 1 ? TL_UNDO_MAX - 1 : app->prefs.undo_steps);
    double t0 = tl_time_seconds();
    while (app->undo_count > steps) undo_drop_oldest(app);
    double t1 = tl_time_seconds();
    UndoState* u = undo_capture(app, label, app->undo_count ? app->undo[app->undo_count - 1] : NULL);
    if (!u && app->undo_count > 1) { // without memory: the oldest state goes and the step is tried once more
        undo_drop_oldest(app);
        u = undo_capture(app, label, app->undo[app->undo_count - 1]);
    }
    if (!u) { // the step is not kept (never a partial one); the scene stays as it is
        app_set_status(app, TR("Memória insuficiente: este passo não poderá ser desfeito"));
        app->undo_pos = app->undo_count ? app->undo_count - 1 : 0;
        app->modified = true;
        app->edit_serial++;
        app_update_title(app);
        return;
    }
    app->undo[app->undo_count++] = u;
    app->undo_pos = app->undo_count - 1;
    double t2 = tl_time_seconds();
    // Preferences > Undo > Memory: everything the states hold (automatic: a quarter of the RAM, up to 4 GB), always
    // keeping a few steps
    size_t limit = app_undo_memory_limit(app);
    while (undo_over_limit(app_undo_memory(app), limit, app->undo_count)) undo_drop_oldest(app);
    double t3 = tl_time_seconds();
    if ((t3 - t0) * 1000.0 >= 50.0) // a slow step (relatórios #96/#97)
    {
        char parts[256] = "";
        for (int i = 0; i < UNDO_PARTS; i++)
            if (g_undo_part_ms[i] >= 5.0) {
                size_t at = strlen(parts);
                snprintf(parts + at, sizeof parts - at, "%s%s %.0f", at ? ", " : "", k_undo_part[i], g_undo_part_ms[i]);
            }
        tl_log(TL_LOG_WARN, "passo de desfazer lento (%s): %.0f ms (soltar o mais antigo %.0f, guardar %.0f [%s], limite de memória %.0f), %d passos",
               label ? label : "?", (t3 - t0) * 1000.0, (t1 - t0) * 1000.0, (t2 - t1) * 1000.0, parts, (t3 - t2) * 1000.0, app->undo_count);
    }
    app->modified = true;
    app->edit_serial++;
    app_update_title(app);
}

void undo_amend(App* app) {
    // Adjust Last Operation: the newest step is captured again with the same label (no new step)
    if (app->undo_pos <= 0 || app->undo_pos != app->undo_count - 1) return;
    char label[48];
    snprintf(label, sizeof label, "%s", app->undo[app->undo_pos]->label);
    UndoState* u = undo_capture(app, label, app->undo_pos > 0 ? app->undo[app->undo_pos - 1] : NULL);
    if (!u) return;
    undo_free(app->undo[app->undo_pos]);
    app->undo[app->undo_pos] = u;
    app->modified = true;
}

void app_undo(App* app) {
    if (app->view.modal != MODAL_NONE) return;
    if (app->undo_pos <= 0) {
        app_set_status(app, TR("Nada para desfazer"));
        return;
    }
    const char* label = app->undo[app->undo_pos]->label;
    double t0 = tl_time_seconds();
    app->undo_pos--;
    if (!undo_apply(app, app->undo[app->undo_pos])) { // without memory: refused, the scene as it was
        app->undo_pos++;
        return;
    }
    app_set_status(app, TR("Desfeito: %s"), TR(label));
    tl_log_action("desfazer: %s", label);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    static double s_slow = -1.0; // TLENDER_UNDO_LOG_MS: another threshold (0: every undo)
    if (s_slow < 0.0) s_slow = getenv("TLENDER_UNDO_LOG_MS") ? atof(getenv("TLENDER_UNDO_LOG_MS")) : 50.0;
    if (ms >= s_slow) // a slow Ctrl+Z (relatórios #96/#97) tells where its time went
        tl_log(TL_LOG_WARN, "desfazer lento: %.0f ms (restaurar %.0f, avaliar %.0f)", ms, app->undo_ms_restore, app->undo_ms_eval);
    app->modified = true;
    app->edit_serial++;
    app_update_title(app);
}

void app_redo(App* app) {
    if (app->view.modal != MODAL_NONE) return;
    if (app->undo_pos + 1 >= app->undo_count) {
        app_set_status(app, TR("Nada para refazer"));
        return;
    }
    app->undo_pos++;
    if (!undo_apply(app, app->undo[app->undo_pos])) { // without memory: refused
        app->undo_pos--;
        return;
    }
    tl_log_action("refazer: %s", app->undo[app->undo_pos]->label);
    app_set_status(app, TR("Refeito: %s"), TR(app->undo[app->undo_pos]->label));
    app->modified = true;
    app->edit_serial++;
    app_update_title(app);
}

const char* undo_step_label(const App* app, int i) { return i >= 0 && i < app->undo_count ? app->undo[i]->label : NULL; }

bool app_undo_goto(App* app, int i) {
    if (app->view.modal != MODAL_NONE || i < 0 || i >= app->undo_count || i == app->undo_pos) return false;
    bool back = i < app->undo_pos;
    int was = app->undo_pos;
    app->undo_pos = i;
    if (!undo_apply(app, app->undo[i])) { // without memory: refused
        app->undo_pos = was;
        return false;
    }
    tl_log_action("histórico do desfazer: %s", app->undo[i]->label);
    app_set_status(app, back ? TR("Voltou para: %s") : TR("Avançou para: %s"), TR(app->undo[i]->label));
    app->modified = true;
    app->edit_serial++;
    app_update_title(app);
    return true;
}

const char* undo_label(const App* app, int offset) {
    int i = app->undo_pos + offset;
    if (offset == 0) return app->undo_pos > 0 ? app->undo[app->undo_pos]->label : NULL;
    return (i >= 0 && i < app->undo_count) ? app->undo[i]->label : NULL;
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------

void app_update_title(App* app) {
    const char* name = TR("sem título");
    if (app->filepath[0]) {
        const char* slash = strrchr(app->filepath, '\\');
        const char* fslash = strrchr(app->filepath, '/');
        if (fslash > slash) slash = fslash;
        name = slash ? slash + 1 : app->filepath;
    }
    char title[sizeof app->window_title];
    snprintf(title, sizeof title, "Tlender - %s%s", name, app->modified ? " *" : "");
    if (strcmp(title, app->window_title) != 0) {
        snprintf(app->window_title, sizeof app->window_title, "%s", title);
        glfwSetWindowTitle(app->window, app->window_title);
    }
}

static void new_scene_now(App* app, bool animation_2d) {
    leave_edit_mode(app);
    app_scenes_file_changed(app);
    app->playing = false;
    release_all_meshes(app);
    gp_anim_clipboard_clear(); // its material slots mean nothing in another file
    scene_clear(&app->scene);
    if (!animation_2d) {
        scene_init_default(&app->scene);
    } else if (gpx_scene_init_2d(&app->scene) < 0) { // without memory: the startup scene
        scene_clear(&app->scene);
        scene_init_default(&app->scene);
        animation_2d = false;
    }
    ui_extdata_file_new(app); // the packed files and fingerprints of the file before (packfile.h, assetfind.h)
    world_ensure_tree(&app->scene.world, &app->scene.render); // Blender's default World tree
    app->filepath[0] = '\0';
    particles_set_file_path("");
    hair_sim_set_file_path("");
    granular_set_file_path("");
    sim_set_scene_file("");
    app->mode = app->mode_return = MODE_OBJECT;
    wpaint_stroke_end(&app->stroke);
    vpaint_stroke_end(&app->vstroke);
    app->edit_object = -1;
    app->edit_count = 0;
    undo_reset(app);
    app_audio_file_loaded(app);
    app_ui_restore_saved(app); // as Blender's File > New: the interface last saved in the preferences
#ifndef __ANDROID__
    ui_mocap_engine_file_changed(app, ""); // the Mocap tab starts empty: no video, no list, no result
#endif
    app->autokey = animation_2d; // per new file, as Blender's tool settings: on only in the 2D Animation
    if (animation_2d) { // Blender's 2D Animation: through the camera, drawing right away, Auto Keying on
        app_evaluate(app);
        app_view_camera_into(app, &app->view);
        gpx_view_2d(&app->view);
        app_set_mode(app, MODE_PAINT_GPENCIL);
        undo_reset(app);
    }
    app->modified = false;
    app_update_title(app);
    app->kernel_prefetch = true;
    app_set_status(app, "%s", animation_2d ? TR("Animação 2D: é só desenhar. I abre o menu de chaves; U, o de cores")
                                           : TR("Nova cena"));
}

typedef struct OpenCall {
    Scene* loaded;
    View3D* view;
    const char* path;
    char* err;
    bool ok;
} OpenCall;

static void open_busy(App* app, void* user) {
    (void)app;
    OpenCall* c = user;
    c->ok = scene_load_file(c->loaded, c->view, c->path, c->err, 256);
}

bool app_open_path(App* app, const char* path) {
    Scene* loaded = malloc(sizeof *loaded);
    View3D view = app->view;
    char err[256] = "";
    // Read into its own scene as a busy task (a big file shows its progress when opened between frames).
    const char* a = strrchr(path, '\\');
    const char* b = strrchr(path, '/');
    const char* name = a > b ? a + 1 : (b ? b + 1 : path);
    OpenCall call = { loaded, &view, path, err, false };
    assetfind_clear_notes(); // the fingerprints the file records come with it (fileio.c "tlassets")
    if (loaded) app_busy_run(app, N_("Abrindo"), name, TASK_CANCELLABLE, open_busy, &call); // M6d: cancel keeps the open scene
    if (!loaded || !call.ok) {
        app_set_status(app, TR("Erro ao abrir: %s"), err);
        free(loaded);
        return false;
    }
    leave_edit_mode(app); // the modes end on the old scene (a texture paint stroke, the sculpt session)
    app_scenes_file_changed(app);
    app->mode = app->mode_return = MODE_OBJECT;
    wpaint_stroke_end(&app->stroke);
    vpaint_stroke_end(&app->vstroke);
    app->edit_object = -1;
    app->edit_count = 0;
    app->playing = false;
    release_all_meshes(app);
    gp_anim_clipboard_clear();
    scene_clear(&app->scene);
    app->scene = *loaded; // takes ownership of the loaded mesh data
    free(loaded);
    world_ensure_tree(&app->scene.world, &app->scene.render); // an old file's constant world becomes its default tree
    app->view = view;
    char examples[1100]; // an example project opens untitled: saving asks for a name, the installed one is never written
    bool example = examples_dir(examples, sizeof examples) && examples_inside(examples, path);
    snprintf(app->filepath, sizeof app->filepath, "%s", example ? "" : path);
    tl_log_action("abrir: %s", path);
    particles_set_file_path(app->filepath); // disk caches go next to the file
    hair_sim_set_file_path(app->filepath);
    granular_set_file_path(app->filepath);
    sim_set_scene_file(app->filepath); // the .tlsim bakes (simcache.h)
    undo_reset(app);
    app_audio_file_loaded(app);
#ifndef __ANDROID__
    ui_mocap_engine_file_changed(app, app->filepath); // the Mocap tab: this file's video list (none: empty)
#endif
    app->modified = false;
    app_update_title(app);
    app->kernel_prefetch = true; // its GPU kernels start compiling now (app_kernels_prefetch_tick)
    if (err[0]) app_set_status(app, TR("Aberto com aviso: %s"), err); // a warning of the load (the 0.27 portals removed)
    else if (example) app_set_status(app, "%s", TR("Projeto de exemplo aberto: use Salvar como para guardar a sua cópia"));
    else app_set_status(app, TR("Aberto: %s"), path);
    if (!example && strcmp(path, app->autosave_path) != 0) app_recent_add(path); // File > Open Recent, the splash
    app_script_event(app, "load_post");
    app_rt_prewarm_start(app, path); // a heavy scene of the Real-Time engine: its render conversion starts in the background
    packfile_keep_stamp(packfile_last_stamp()); // only this file's packed files stand for their paths (#159)
    ui_extdata_after_open(app); // files this computer does not have: the External Data window searches them
    return true;
}

static char s_open_path[TL_PATH_MAX]; // a file picked inside a frame, opened between frames (with its progress)

static void open_deferred(App* app, void* user) {
    (void)user;
    if (s_open_path[0]) app_open_path(app, s_open_path);
    s_open_path[0] = '\0';
}

static void open_dialog_now(App* app) {
    char path[TL_PATH_MAX];
    snprintf(path, sizeof path, "%s", app->filepath);
    if (!platform_file_dialog(app->window, false, FILE_KIND_SCENE, path, sizeof path)) return;
    if (app_in_frame() && !s_open_path[0]) {
        snprintf(s_open_path, sizeof s_open_path, "%s", path);
        if (app_defer(app, open_deferred, NULL)) return;
        s_open_path[0] = '\0';
    }
    app_open_path(app, path);
}

static bool save_to(App* app, const char* path);

bool app_save(App* app, bool save_as) {
    if (app->view.modal != MODAL_NONE) return false;
    if (app_gpencil_interpolating(app)) { // the in-between is not confirmed yet: it would go into the file
        app_set_status(app, "%s", TR("Confirme ou cancele a interpolação antes de salvar"));
        return false;
    }
    char path[TL_PATH_MAX];
    snprintf(path, sizeof path, "%s", app->filepath);
    if (save_as || !path[0]) {
        if (!path[0]) snprintf(path, sizeof path, "cena.tlend");
        if (!platform_file_dialog(app->window, true, FILE_KIND_SCENE, path, sizeof path)) return false;
    }
    return save_to(app, path);
}

bool app_save_incremental(App* app) {
    if (app->view.modal != MODAL_NONE) return false;
    if (!app->filepath[0]) return app_save(app, true); // never saved: there is no name to count from
    char path[TL_PATH_MAX], next[TL_PATH_MAX];
    snprintf(path, sizeof path, "%s", app->filepath);
    for (int tries = 0; tries < 10000; tries++) { // the first free name: an existing file is never written over
        path_increment(path, next, sizeof next);
        FILE* f = tl_fopen(next, "rb");
        if (!f) return save_to(app, next);
        fclose(f);
        snprintf(path, sizeof path, "%s", next);
    }
    return false;
}

static bool save_to(App* app, const char* path) {
    char err[256] = "";
    if (!scene_save_file(&app->scene, &app->view, path, err, sizeof err)) {
        app_set_status(app, TR("Erro ao salvar: %s"), err);
        snprintf(app->save_toast, sizeof app->save_toast, TR("Não foi possível salvar: %s"), err);
        app->save_toast_error = true;
        app->save_toast_at = glfwGetTime();
        return false;
    }
    {
        const char* base = path;
        for (const char* p = path; *p; p++)
            if (*p == '/' || *p == '\\') base = p + 1;
        snprintf(app->save_toast, sizeof app->save_toast, TR("Salvo: %s"), base);
        app->save_toast_error = false;
        app->save_toast_at = glfwGetTime();
    }
    snprintf(app->filepath, sizeof app->filepath, "%s", path);
    tl_log_action("salvar: %s", path);
    particles_set_file_path(app->filepath); // disk caches go next to the file
    hair_sim_set_file_path(app->filepath);
    granular_set_file_path(app->filepath);
    sim_set_scene_file(app->filepath); // the .tlsim bakes (simcache.h)
#ifndef __ANDROID__
    ui_mocap_engine_file_saved(app, app->filepath); // the Mocap tab's video list goes with the file (Save As: the new one)
#endif
    app->modified = false;
    app_update_title(app);
    app_set_status(app, TR("Salvo: %s"), path);
    app_script_event(app, "save_post");
    app_recent_add(path);
    return true;
}

void app_run_pending(App* app) {
    PendingAction action = app->pending;
    app->pending = PENDING_NONE;
    switch (action) {
    case PENDING_NEW: new_scene_now(app, false); break;
    case PENDING_NEW_2D: new_scene_now(app, true); break;
    case PENDING_OPEN: open_dialog_now(app); break;
    case PENDING_QUIT:
        if (!app_smoke_holds_quit()) app->quit_requested = true; // the smoke fuzz pressed Ctrl+Q: ignored
        break;
    case PENDING_RECOVER: app_recover_autosave(app); break;
    case PENDING_OPEN_PATH:
        if (s_open_path[0] && !(app_in_frame() && app_defer(app, open_deferred, NULL))) open_deferred(app, NULL);
        break;
    default: break;
    }
}

void app_open_path_request(App* app, const char* path) {
    snprintf(s_open_path, sizeof s_open_path, "%s", path);
    app_request(app, PENDING_OPEN_PATH);
}

void app_request(App* app, PendingAction action) {
    if (app->view.modal != MODAL_NONE) app_transform_end(app, false);
    app->pending = action;
    if (app->modified) app->open_unsaved_prompt = true; // the UI asks Save / Don't save / Cancel
    else app_run_pending(app);
}

// ---------------------------------------------------------------------------
// Rendering (F12) and the scene camera
// ---------------------------------------------------------------------------

void app_render_init(App* app) {
    { // Material Preview's pipelines (its materials' node programs): compiled on threads, kept on disk
        char d[TL_PATH_MAX], p[TL_PATH_MAX + 32];
        if (prefs_dir(d, sizeof d)) {
            snprintf(p, sizeof p, "%s/matpreview_pipelines.bin", d);
            renderer_matpreview_cache(&app->renderer, p);
        }
    }
    startup_mark("  render: cache da previa");
    // The GPU renderer shares the UI's device and queue (created with the ray tracing extensions).
    app->gpu_dev_ok = app->vk.ray_query && gpu_device_init(&app->gpu_dev, app->vk.instance, app->vk.gpu, app->vk.device,
                                                           app->vk.queue, app->vk.queue_family);
    startup_mark("  render: gpu_device_init");
    // The Texture Graph's live outputs on the GPU (compute only: the same device and queue)
    if (app->gpu_dev_ok) texgraph_live_gpu_install(app->vk.gpu, app->vk.device, app->vk.queue, app->vk.queue_family);
    if (!app->gpu_dev_ok) return;
    // The driver needs up to minutes for a kernel with node programs and volumes: compile threads build the
    // pipelines (the usual ones right away) and keep them on disk, so the UI never waits and later runs start at once.
    char dir[TL_PATH_MAX], path[TL_PATH_MAX + 32];
    if (prefs_dir(dir, sizeof dir)) {
        snprintf(path, sizeof path, "%s/gpu_pipelines.bin", dir);
        gpu_device_set_pipeline_cache(&app->gpu_dev, path);
        snprintf(path, sizeof path, "%s/rt_pipelines.bin", dir); // the Real-Time engine's shading modules
        rt_device_set_pipeline_cache(&app->gpu_dev, path);
    }
    startup_mark("  render: caches dos kernels");
    app->gpu_dev.async_pipelines = true;
    // The warm-up starts in app_kernels_prefetch_tick once the start-up scene (a file on the command line, the recovery)
    // asked for its own kernels: before, six of the warm-up's were already in the driver beside the scene's (23 s instead
    // of 16 s for the scene's kernel, cold).
    app->kernels_warm_pending = true;
    app->kernel_prefetch_engine = app->kernel_prefetch_device = -1; // the start-up scene's kernels too
    // DLSS (dlss.h): NGX on the UI's device; it logs into the preferences folder. Unavailable: the renderers keep OIDN/TSR.
    snprintf(path, sizeof path, "%s/ngx", prefs_dir(dir, sizeof dir) ? dir : ".");
    dlss_init_async(app->vk.instance, app->vk.gpu, app->vk.device, path); // ~1.5 s in NGX: on a thread, the app opens
    startup_mark("  render: DLSS");
}

// The open scene's GPU kernels asked for ahead of F12 (gpu_device_prefetch_scene): the driver takes seconds for a
// kernel with node programs, and someone who opens a file to render it presses F12 within those seconds. Between
// frames (the scene is built once, as F12 does).
static void kernels_prefetch_now(App* app, void* user) {
    (void)user;
    double t0 = tl_time_seconds();
    int variant = 0;
    uint32_t groups = 0;
    // a scene whose node programs were seen before: its kernel is asked for now, before the scene is converted
    if (gpu_device_prefetch_known(&app->gpu_dev, &app->scene, &variant, &groups)) {
        // nothing more on the UI thread: converting the scene (seconds for a heavy one) only confirmed it; a scene changed
        // since (a sun for a point light) asks for its own kernel when it renders
        printf("[Tlender] Kernels conhecidos pelo hash dos programas (variante %d, grupos 0x%05x) em %.3f s\n", variant, groups,
               tl_time_seconds() - t0);
        return;
    }
    if (gpu_device_prefetch_scene(&app->gpu_dev, &app->scene, &variant, &groups))
        printf("[Tlender] Kernels da cena pedidos (variante %d, grupos 0x%05x) em %.2f s\n", variant, groups,
               tl_time_seconds() - t0);
}

void app_kernels_prefetch_tick(App* app) {
    app_rt_prewarm_tick(app);
    if (app->kernels_warm_pending && !app->kernel_prefetch && app->gpu_dev_ok) { // after the scene's kernels were asked for
        app->kernels_warm_pending = false;
        gpu_device_warm_pipelines(&app->gpu_dev);
        rt_device_warm(&app->gpu_dev); // compiled in the background: the first Rendered view never waits
    }
    const RenderSettings* rs = &app->scene.render;
    if (rs->engine != app->kernel_prefetch_engine || rs->device != app->kernel_prefetch_device) {
        app->kernel_prefetch_engine = rs->engine;
        app->kernel_prefetch_device = rs->device;
        app->kernel_prefetch = true;
    }
    if (!app->kernel_prefetch || !app->gpu_dev_ok) return;
    app->kernel_prefetch = false;
    if (app_has_render(app)) return; // a render of the scene already asks for its own
    if (rs->engine == RENDER_ENGINE_REALTIME) { // the Tempo real's shading module of the scene's materials
        double t0 = tl_time_seconds();
        if (rt_device_prefetch_scene(&app->gpu_dev, &app->scene))
            printf("[Tlender] Módulo do Tempo real da cena pedido em %.2f s\n", tl_time_seconds() - t0);
        return;
    }
    if (rs->device != RENDER_GPU) return; // the GPU path tracers
    if (!(app_in_frame() && app_defer(app, kernels_prefetch_now, NULL))) kernels_prefetch_now(app, NULL);
}

static bool dlss_rt_wanted(int setting, DlssMode* mode);

static void free_render_jobs(App* app);
void app_render_clear(App* app) { free_render_jobs(app); }

static void free_render_jobs(App* app) {
    if (app->rt_job_dlss) { // no frame in flight before its NGX feature goes
        rt_view_idle(rt_job_view(app->rt_job));
        dlss_rt_free(app->rt_job_dlss, app->gpu_dev.device);
        app->rt_job_dlss = NULL;
    }
    render_free(app->render_job);
    app->render_job = NULL;
    gpu_render_free(app->gpu_job);
    app->gpu_job = NULL;
    rt_job_free(app->rt_job);
    app->rt_job = NULL;
}

bool app_render_running(const App* app) {
    return app_has_render(app) && !app->render_status.finished;
}

// F12 with Denoiser on and DLSS chosen as the final denoiser of a path tracer, where Ray Reconstruction runs: the GPU job
// keeps the guides and the finished image goes through DLSS on the GPU (render_dlss_final). Else Open Image Denoise.
static bool dlss_passthrough_forced(void);
static bool final_dlss_wanted(const App* app) {
    const RenderSettings* rs = &app->scene.render;
    return rs->denoise && app->gpu_dev_ok && rs->device == RENDER_GPU && rs->engine != RENDER_ENGINE_REALTIME &&
           rs->engine >= 0 && rs->engine < DLSS_ENGINES && rs->dlss[rs->engine].final == DLSS_DENOISER_DLSS &&
           (dlss_available(DLSS_MODE_RR) || dlss_passthrough_forced());
}

// The Real-Time final render's scene: the view the app keeps for final renders (made empty the first time: the job's
// scene stays in it for the next F12 / Ctrl+F12). It converts at full quality (rt_view_set_plain): every image whole,
// no virtual textures, every triangle, no cluster LOD. The Rendered viewport's scene (virtual textures, LOD) is not
// borrowed any more: a render is always made at the best quality (asked by the user, 22/11/2026)
static RtView* rt_final_lender(App* app, char* err) {
    if (!app->rt_keep) app->rt_keep = rt_view_create(&app->gpu_dev, err, 192);
    rt_view_set_plain(app->rt_keep, true);
    return app->rt_keep;
}

// The render's scene build and acceleration structure, as a busy task (the bar shows; app_busy.c).
static void render_create_jobs_now(App* app, char* err);
static void render_create_jobs(App* app, void* user) {
    // the embedded scenes (scene_embed.h): Instance and Shadow join the scene for the build; a Background layer needs
    // this render with a transparent film (the layer goes under it: app_scenes.c)
    app_scenes_render_prepare(app); // the Background and Overlay layers, rendered now (put over every read of the image)
    bool film = app->scene.render.film_transparent;
    if (app_scenes_render_wants_alpha(app)) app->scene.render.film_transparent = true;
    bool emb = scene_embed_begin_render(&app->scene, true);
    render_create_jobs_now(app, user);
    if (emb) scene_embed_end_render(&app->scene);
    app->scene.render.film_transparent = film;
}

// Ctrl+F12 with a path tracer, its denoiser and Render > Denoise temporal na animação: the frames go through
// denoise_temporal.c (the Vector pass made for it)
static bool path_temporal_wanted(const App* app) {
    const RenderSettings* r = &app->scene.render;
    return app->anim_render && r->denoise_temporal && r->denoise && r->engine != RENDER_ENGINE_REALTIME;
}

static void render_create_jobs_now(App* app, char* err) {
    if (app->rt_keep && app->scene.render.engine != RENDER_ENGINE_REALTIME) { // another engine: no scene kept for this one
        rt_view_free(app->rt_keep);
        app->rt_keep = NULL;
    }
    bool gpu = app->scene.render.device == RENDER_GPU && app->gpu_dev_ok;
    if (app->scene.render.engine == RENDER_ENGINE_REALTIME && app->gpu_dev_ok) { // the Real-Time engine (GPU only)
        RtView* lender = rt_final_lender(app, err); // (the prewarmed scene stays for the viewport: it has virtual textures)
        app->rt_job = rt_job_start_lent(&app->gpu_dev, &app->scene, NULL, lender, err, 192);
        rt_job_set_scene_motion(app->rt_job, &app->scene); // motion blur: the shutter sampled frame by frame (R2)
        rt_job_set_time_budget(app->rt_job, app->scene.render.rt.final_time); // Render > Final Render Time (0.11)
        if (app->anim_render) rt_job_keep_scene(app->rt_job, true); // the next frames restart it (render_start_now)
        const DlssSettings* ds = &app->scene.render.dlss[RENDER_ENGINE_REALTIME];
        DlssMode dm = DLSS_MODE_RR;
        if (app->rt_job && dlss_rt_wanted(ds->final, &dm)) { // Render > DLSS > Final render: in place of its TSR (and denoiser)
            app->rt_job_dlss = dlss_rt_create(dm, (DlssQuality)ds->final_quality);
            app->rt_job_dlss_quality = ds->final_quality;
            if (app->rt_job_dlss) {
                RenderStatus st;
                rt_job_status(app->rt_job, &st);
                int iw = 0, ih = 0;
                dlss_render_size(dm, (DlssQuality)ds->final_quality, st.width, st.height, &iw, &ih);
                rt_view_set_upscaler(rt_job_view(app->rt_job), dlss_rt_engine_hook, app->rt_job_dlss, dm == DLSS_MODE_RR);
                rt_job_set_internal(app->rt_job, iw, ih);
            }
        }
    } else if (gpu) {
        bool vec = app->scene.render.pass_vector; // the temporal denoise reprojects by the Vector pass (not saved)
        if (path_temporal_wanted(app)) app->scene.render.pass_vector = true;
        app->gpu_job = gpu_render_start(&app->gpu_dev, &app->scene, err, 192);
        app->scene.render.pass_vector = vec;
        if (app->gpu_job && final_dlss_wanted(app)) gpu_render_set_guides(app->gpu_job, true); // DLSS reads them at the end
    } else {
        // Leave one core for the interface so it stays responsive while rendering.
        int threads = tl_cpu_count() > 2 ? tl_cpu_count() - 1 : 1;
        bool vec = app->scene.render.pass_vector;
        if (path_temporal_wanted(app)) app->scene.render.pass_vector = true;
        app->render_job = render_start(&app->scene, threads, err, 192);
        app->scene.render.pass_vector = vec;
    }
}

static void gp_render_drop(App* app) {
    gp_render_task_free(app->gp_task); // cancels and joins
    app->gp_task = NULL;
    app->gp_composed = false;
}

// The strokes of the frame being rendered, with its camera, taken as the job starts (the scene may change meanwhile).
static void gp_render_take(App* app, int w, int h) {
    gp_render_drop(app);
    bool oom = false;
    int cam = render_find_camera(&app->scene);
    if (cam < 0) return;
    GpRenderSnap* snap = gp_render_snapshot(&app->scene, app->scene.frame_current, &oom);
    if (snap) { // the strokes' layer is made on a thread of its own while the engine renders
        RenderCamera rc;
        memset(&rc, 0, sizeof rc);
        render_camera_from_scene(&app->scene, cam, w, h, &rc);
        app->gp_task = gp_render_task_start(snap, &rc, w, h);
        if (!app->gp_task) gp_render_snapshot_free(snap), oom = true;
    }
    if (oom) app_set_status(app, TR("Memória insuficiente: o render saiu sem o Grease Pencil"));
}

const float* app_render_beauty(App* app, const float* shown, int w, int h, bool wait) {
    app->gp_composed = false;
    size_t px = (size_t)w * h;
    if (!app->gp_task || !shown || !app->render_alpha || px != app->render_pixels) return shown;
    bool failed = false;
    const GpRenderLayer* layer = gp_render_task_layer(app->gp_task, wait, &failed);
    if (failed) {
        gp_render_drop(app);
        app_set_status(app, TR("Memória insuficiente: o render saiu sem o Grease Pencil"));
        return shown;
    }
    if (!layer || layer->strokes <= 0 || layer->w != w || layer->h != h) return shown; // not done yet, or nothing
    if (app->gp_pixels != px) {
        float* rgb = realloc(app->gp_rgb, px * 12);
        if (rgb) app->gp_rgb = rgb;
        float* alpha = realloc(app->gp_alpha, px * 4);
        if (alpha) app->gp_alpha = alpha;
        app->gp_pixels = rgb && alpha ? px : 0;
        if (!app->gp_pixels) return shown;
    }
    gp_render_layer_over_planes(layer, shown, app->render_alpha, app->gp_rgb, app->gp_alpha);
    app->gp_composed = true;
    return app->gp_rgb;
}

static void render_start_now(App* app, void* user) {
    (void)user;
    app->render_start_queued = false;
    sky_set_time_mode(SKY_TIME_EXACT); // the final render's clouds: baked at every frame's own time (sky.h)
    if (app->view.modal != MODAL_NONE) {
        app_anim_render_start_failed(app);
        return;
    }
    char err[192] = "";
    bool gpu = app->scene.render.device == RENDER_GPU && app->gpu_dev_ok;
    // The next frame of a Real-Time animation render, or a new F12 after the last one finished: the same job and view
    // (its scene synced to this frame, the images kept, DLSS's feature kept and its history started over after the
    // warm-up; rt_job_restart), else a new job. A new F12 keeps the job while DLSS is as the job has it: on or off,
    // the same mode and quality (another setting makes a new job and a new feature).
    bool reused = false;
    const DlssSettings* rds = &app->scene.render.dlss[RENDER_ENGINE_REALTIME];
    DlssMode rdm;
    bool dlss_now = dlss_rt_wanted(rds->final, &rdm);
    bool dlss_same = app->rt_job_dlss ? dlss_now && dlss_rt_mode(app->rt_job_dlss) == rdm && app->rt_job_dlss_quality == rds->final_quality
                                      : !dlss_now;
    if (app->rt_job_dlss && getenv("TLENDER_RT_DLSS_NEW_JOB")) dlss_same = false; // as before (to compare): a new job and feature
    if (app->rt_job && app->scene.render.engine == RENDER_ENGINE_REALTIME && app->gpu_dev_ok && (app->anim_render || dlss_same)) {
        app_evaluate(app);
        texpaint_images_refresh(&app->scene);
        texgraph_live_sync(&app->scene); // the frame's Texture Graph images at full size
        app_scenes_render_prepare(app);
        bool film = app->scene.render.film_transparent;
        if (app_scenes_render_wants_alpha(app)) app->scene.render.film_transparent = true;
        bool emb = scene_embed_begin_render(&app->scene, true);
        reused = rt_job_restart(app->rt_job, &app->scene, app->anim_render ? NULL : rt_final_lender(app, err), err, sizeof err);
        if (emb) scene_embed_end_render(&app->scene);
        app->scene.render.film_transparent = film;
        if (reused) rt_job_set_scene_motion(app->rt_job, &app->scene);
        if (reused) rt_job_set_time_budget(app->rt_job, app->scene.render.rt.final_time);
        // the temporal denoise: the frame right after the last one goes on from its histories (a skipped frame starts over)
        if (reused && rt_job_set_temporal(app->rt_job, app->anim_render && app->scene.render.denoise_temporal &&
                                                            app->anim_last_frame == app->scene.frame_current - 1))
            app->tden_frames++;
    }
    if (!reused) {
        free_render_jobs(app); // stops any render in progress
        app_evaluate(app);     // parents, poses and deformations of this frame
        texpaint_images_refresh(&app->scene); // the texture sets' images with the painting (Texture Paint draws from the GPU)
        texgraph_live_sync(&app->scene);      // the frame's Texture Graph images at full size
        app_busy_run(app, N_("Preparando a cena do render"), NULL, 0, render_create_jobs, err);
    }
    app->seq_out.active = false; // a 3D render: its image is the result again
    app->show_render = true;
    app->render_final_shown = false;
    app->render_is_denoised = app->render_denoise_dlss = false;
    app->render_final_read = app->render_denoise_done = false;
    if (app->denoise_job) { // the previous render's denoiser: its result is not wanted any more
        denoise_job_finish(app->denoise_job, NULL, NULL, 0);
        app->denoise_job = NULL;
    }
    // The denoiser's device starts while this render runs (a CUDA device takes seconds the first time).
    if (app->scene.render.denoise && !app->denoise_warm && strcmp(denoise_device_name(), "-") == 0)
        app->denoise_warm = denoise_job_start(NULL, NULL, NULL, 0, 0);
    app->render_engine = app->scene.render.engine;
    app->render_serial++; // a new render: the compositor takes its passes when it finishes
    app->render_last_upload = 0.0;
    memset(&app->render_status, 0, sizeof app->render_status);
    gp_render_drop(app);
    if (!app_has_render(app)) {
        app_set_status(app, "%s", TR(err));
        app_anim_render_start_failed(app); // the animation render ends here (its status shows)
        if (err[0]) app_set_status(app, "%s", TR(err));
        return;
    }
    if (app->rt_job) rt_job_status(app->rt_job, &app->render_status);
    else if (app->gpu_job) gpu_render_get_status(app->gpu_job, &app->render_status);
    else render_get_status(app->render_job, &app->render_status);
    gp_render_take(app, app->render_status.width, app->render_status.height);
    if (app->rt_job)
        app_set_status(app, TR("Renderizando %dx%d em tempo real na GPU (%s)"), app->render_status.width,
                       app->render_status.height, app->gpu_dev.name);
    else if (gpu)
        app_set_status(app, TR("Renderizando %dx%d na GPU (%s)"), app->render_status.width, app->render_status.height,
                       app->gpu_dev.name);
    else
        app_set_status(app, TR("Renderizando %dx%d com %d threads%s"), app->render_status.width, app->render_status.height,
                       app->render_status.threads,
                       app->scene.render.device == RENDER_GPU ? TR(" (GPU sem ray tracing: usando a CPU)") : "");
}

// F12 and the animation render's frames: the job starts between frames, where its scene build can show a progress
// bar (from inside the UI frame the start waits for the end of the frame).
void app_render_start(App* app) {
    if (app->view.modal != MODAL_NONE) {
        app_anim_render_start_failed(app);
        return;
    }
    if (!app->anim_render) app->render_done.valid = false; // a single image: the animation's line goes away
    if (!app->anim_render && app_seq_render_begin(app, false)) return; // the edit's frame (Post Processing > Sequencer)
    tl_log_action("renderizar imagem (F12)");
    if (!app_in_frame()) {
        render_start_now(app, NULL);
        return;
    }
    if (!app->render_start_queued && app_defer(app, render_start_now, NULL)) app->render_start_queued = true;
    if (!app->render_start_queued) app_anim_render_start_failed(app);
}

void app_render_stop(App* app) {
    app_seq_render_stop(app);
    if (app->render_job) render_cancel(app->render_job);
    if (app->gpu_job) gpu_render_cancel(app->gpu_job);
    if (app->rt_job) rt_job_cancel(app->rt_job);
}

void app_render_tick(App* app) {
    if (app->gpu_job) gpu_render_step(app->gpu_job);
    if (app->rt_job) { // motion blur evaluates the scene at each time of the shutter: with its embedded scenes
        bool emb = scene_embed_begin_render(&app->scene, true);
        rt_job_step(app->rt_job);
        if (emb) scene_embed_end_render(&app->scene);
    }
}

static bool ensure_render_buffers(App* app, int w, int h) {
    size_t px = (size_t)w * h;
    if (app->render_pixels == px && app->render_color) return true;
    free(app->render_color);
    free(app->render_albedo);
    free(app->render_normal);
    free(app->render_denoised);
    free(app->render_alpha);
    free(app->render_rgba);
    app->render_color = malloc(px * 12);
    app->render_albedo = malloc(px * 12);
    app->render_normal = malloc(px * 12);
    app->render_denoised = malloc(px * 12);
    app->render_alpha = malloc(px * 4);
    app->render_rgba = malloc(px * 4);
    app->render_pixels = px;
    if (!app->render_color || !app->render_albedo || !app->render_normal || !app->render_denoised || !app->render_alpha ||
        !app->render_rgba) {
        app->render_pixels = 0;
        return false;
    }
    for (size_t i = 0; i < px; i++) app->render_alpha[i] = 1.0f;
    return true;
}

static void read_render(App* app) {
    if (app->rt_job) rt_job_read(app->rt_job, app->render_color, app->render_albedo, app->render_normal);
    else if (app->gpu_job) gpu_render_read(app->gpu_job, app->render_color, app->render_albedo, app->render_normal);
    else render_read(app->render_job, app->render_color, app->render_albedo, app->render_normal);
    size_t px = app->render_pixels;
    if (!app->scene.render.film_transparent) {
        for (size_t i = 0; i < px; i++) app->render_alpha[i] = 1.0f;
    } else if (app->rt_job) {
        rt_job_read_alpha(app->rt_job, app->render_alpha);
    } else if (app->gpu_job) {
        gpu_render_read_alpha(app->gpu_job, app->render_alpha);
    } else {
        render_read_alpha(app->render_job, app->render_alpha);
    }
}

const float* app_render_shown_alpha(const App* app) {
    const float* ca = NULL;
    if (app_comp_render_active(app) && app_comp_render_alpha(app, &ca)) return ca; // the composite is what shows (M5a)
    const float* alpha = app->gp_composed ? app->gp_alpha : app->render_alpha; // with the strokes' coverage
    if (!app->render_alpha || !app->scene.render.film_transparent) return NULL;
    for (size_t i = 0; i < app->render_pixels; i++)
        if (alpha[i] < 1.0f) return alpha;
    return NULL;
}

bool app_render_film_alpha(const App* app) { return app_render_shown_alpha(app) != NULL; }

float* app_render_straight(const App* app, const float* shown) {
    size_t px = app->render_pixels;
    const float* alpha = app_render_shown_alpha(app);
    float* s = alpha ? malloc(px * 12) : NULL;
    if (!s) return NULL;
    for (size_t i = 0; i < px; i++) {
        float a = alpha[i], inv = a > 1e-5f ? 1.0f / a : 0.0f;
        for (int k = 0; k < 3; k++) s[i * 3 + k] = shown[i * 3 + k] * inv;
    }
    return s;
}

// The render window's image with Film > Transparent: the straight color through the view, over a checkerboard by alpha
// (Blender's image editor shows the alpha so). The movie's frame of Ctrl+F12 keeps the image over black.
static void film_display_checker(App* app, const float* shown, const ColorView* view, int w, int h, bool fast) {
    const float* alpha = app_render_shown_alpha(app);
    float* straight = app_render_straight(app, shown);
    if (!straight) return;
    render_tonemap_view(straight, w, h, view, app->render_rgba, w, fast);
    free(straight);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            float a = alpha[i];
            if (a >= 1.0f) continue;
            float bg = ((x >> 4) ^ (y >> 4)) & 1 ? 102.0f : 153.0f; // 16 px squares, Blender's greys
            uint8_t* d = app->render_rgba + i * 4;
            for (int k = 0; k < 3; k++) d[k] = (uint8_t)(d[k] * a + bg * (1.0f - a) + 0.5f);
        }
}

// The denoiser of the final image, on a thread: true once it is done (or was not asked for). The noisy image stays on
// screen meanwhile and the task shows its progress.
// DLSS Ray Reconstruction on the finished GPU job (final_dlss_wanted): a few evaluations of the same image (the first one
// without history) at the output size (DLAA), read back as the denoised image. False: OIDN instead.
static bool render_dlss_final(App* app, const RenderStatus* st) {
    // (light channels: the Light Mixer remixes on the CPU, which OIDN denoises; DLSS would see the image as rendered)
    if (!app->gpu_job || !final_dlss_wanted(app) || gpu_render_channel_count(app->gpu_job) > 0) return false;
    double t0 = tl_time_seconds();
    char err[192] = "";
    DlssView* v = dlss_view_create(&app->gpu_dev, err, sizeof err);
    if (!v) return false;
    DlssViewFrame f;
    memset(&f, 0, sizeof f);
    f.job = app->gpu_job;
    render_camera_from_scene(&app->scene, render_find_camera(&app->scene), st->width, st->height, &f.cam);
    f.out_w = st->width;
    f.out_h = st->height;
    f.view = render_color_view(&app->scene.render);
    f.quality = DLSS_QUALITY_DLAA;
    f.dlss = dlss_available(DLSS_MODE_RR);
    bool ok = true;
    for (int i = 0; i < 4 && ok; i++) { // the history settles on the still image
        f.reset = i == 0;
        ok = dlss_view_frame(v, &f);
    }
    ok = ok && (dlss_view_used_dlss(v) || dlss_passthrough_forced()) && dlss_view_read_hdr(v, app->render_denoised);
    if (!ok) app_set_status(app, TR("Denoiser: %s"), dlss_view_error(v)[0] ? dlss_view_error(v) : TR(dlss_status()));
    bool used = dlss_view_used_dlss(v);
    dlss_view_free(v);
    if (!ok) return false;
    app->render_is_denoised = app->render_denoise_dlss = used; // passthrough: the image as rendered
    app->render_denoise_time = tl_time_seconds() - t0;
    app->render_denoise_done = true;
    return true;
}

// The denoised frame of an animation with the temporal denoise, stabilized with the last frames' (carried by the Vector
// pass, denoise_temporal.c: what blinks from frame to frame is averaged, what really changed is not held back). A frame
// that doesn't follow the last one starts over.
static void path_temporal_after(App* app, int w, int h) {
    if (!app->render_is_denoised || !path_temporal_wanted(app) || (!app->gpu_job && !app->render_job)) return;
    size_t px = (size_t)w * h;
    if (!app->tden) app->tden = calloc(1, sizeof *app->tden);
    float* out = realloc(app->tden_in, px * 12);
    float* vec = malloc(px * 16);
    if (out) app->tden_in = out;
    if (!app->tden || !out || !vec) {
        free(vec);
        return;
    }
    int cam = render_find_camera(&app->scene);
    if (app->anim_last_frame != app->scene.frame_current - 1 || cam != app->tden_camera) tden_reset(app->tden); // a cut
    app->tden_camera = cam;
    if (app->gpu_job) gpu_render_read_vectors(app->gpu_job, vec);
    else render_read_vectors(app->render_job, vec);
    long reused = tden_stabilize(app->tden, app->render_denoised, app->render_albedo, app->render_normal, vec, w, h, out);
    free(vec);
    if (reused >= 0) memcpy(app->render_denoised, out, px * 12);
    if (reused > 0) app->tden_frames++;
    tl_log(TL_LOG_INFO, "denoise temporal: quadro %d, %ld de %zu pixels com histórico", app->scene.frame_current, reused, px);
}

static bool render_denoise_poll(App* app, const RenderStatus* st) {
    if (app->render_denoise_done) return true;
    if (!app->denoise_job && render_dlss_final(app, st)) { // DLSS Ray Reconstruction: its image, stabilized the same way
        path_temporal_after(app, st->width, st->height);
        return true;
    }
    if (!app->denoise_job) {
        app->render_denoise_t0 = tl_time_seconds();
        app->denoise_job = denoise_job_start_ex(app->render_color, app->render_albedo, app->render_normal, st->width,
                                                st->height, app->scene.render.denoise_prefilter);
        if (!app->denoise_job) { // no memory or no thread: here, as before
            char err[192] = "";
            app->render_is_denoised = denoise_image_ex(app->render_color, app->render_albedo, app->render_normal,
                                                       app->render_denoised, st->width, st->height,
                                                       app->scene.render.denoise_prefilter, err, sizeof err);
            if (!app->render_is_denoised) app_set_status(app, TR("Denoiser: %s"), TR(err));
            path_temporal_after(app, st->width, st->height);
            app->render_denoise_time = tl_time_seconds() - app->render_denoise_t0;
            app->render_denoise_done = true;
            return true;
        }
    }
    if (!denoise_job_done(app->denoise_job)) return false;
    char err[192] = "";
    app->render_is_denoised = denoise_job_finish(app->denoise_job, app->render_denoised, err, sizeof err);
    app->denoise_job = NULL;
    path_temporal_after(app, st->width, st->height);
    app->render_denoise_time = tl_time_seconds() - app->render_denoise_t0;
    app->render_denoise_done = true;
    if (!app->render_is_denoised) app_set_status(app, TR("Denoiser: %s"), TR(err));
    return true;
}

void app_render_refresh(App* app) {
    if (!app_has_render(app)) return;
    if (app->rt_job) rt_job_status(app->rt_job, &app->render_status);
    else if (app->gpu_job) gpu_render_get_status(app->gpu_job, &app->render_status);
    else render_get_status(app->render_job, &app->render_status);
    const RenderStatus* st = &app->render_status;
    const RenderSettings* rs = &app->scene.render;
    double now = tl_time_seconds();
    ColorView view = render_color_view(rs);
    bool look_changed = !cm_view_equal(&view, &app->render_shown_view);
    // The Light Mixer changed (app_lighting.c): the image is mixed again from its channels, denoised and shown again
    if (st->finished && app->render_final_read && !app->anim_render && app_lighting_render_remix(app)) {
        app_scenes_render_composite(app); // the mix rewrote the image: the layers again
        app->render_final_shown = false;
        app->render_denoise_done = false;
        app->render_is_denoised = app->render_denoise_dlss = false;
        look_changed = true;
    }
    // the image so far every 0.35 s; not during a Real-Time animation render (each read waits for the GPU's frames:
    // a frame of it is about a second, only its end is shown)
    bool due = !st->finished && now - app->render_last_upload > 0.35 && !(app->anim_render && app->rt_job);
    bool final = st->finished && !app->render_final_shown;
    bool comp_update = app_comp_take_render_update(app); // the compositing tree changed: a new composite
    if (!due && !final && !look_changed && !comp_update) return;
    if (!ensure_render_buffers(app, st->width, st->height)) return;

    bool first_final = final && !app->render_final_read; // the last read: the image doesn't change any more
    if (due || first_final) read_render(app);
    if (due || first_final) app_scenes_render_read_alpha(app); // a new alpha: the layers keep this one
    if (due || first_final) app_lighting_render_read(app); // its light channels, mixed into the image
    if (due || first_final) app_scenes_render_composite(app); // the embedded scenes' layers (Background, Overlay)
    if (first_final) app->render_final_read = true;
    bool waiting = false; // the denoiser is still running: the noisy image shows meanwhile
    if (final && rs->denoise && st->samples_done > 0 && !app->rt_job) waiting = !render_denoise_poll(app, st); // Real-Time: its own
    const float* shown = app->render_is_denoised ? app->render_denoised : app->render_color;
    // Grease Pencil over the engine's image: the finished one waits for the strokes' layer, the previews don't
    shown = app_render_beauty(app, shown, st->width, st->height, st->finished && !waiting);
    // Compositing (Render > Post Processing): the finished render goes through the scene's compositing tree and the
    // composite is the render result (shown, saved, written by Ctrl+F12). Meanwhile the render itself shows.
    if (st->finished && !waiting && app_comp_render_active(app)) {
        bool comp_wait = false;
        const float* comp = app_comp_render_result(app, shown, app->render_color, app->render_albedo, app->render_normal,
                                                   st->width, st->height, &comp_wait);
        if (comp) shown = comp;
        else if (comp_wait) waiting = true;
    }
    if (waiting && !first_final && !look_changed && !comp_update) return;
    // the exact transform for the finished image (a movie's frame is this image); tables for the previews and the frames
    // of an animation saved as images (their files are written exactly, app_output.c)
    bool fast = !st->finished || (app->anim_render && !imf_is_video(rs->out.file_format));
    if (app_render_film_alpha(app) && !(app->anim_render && imf_is_video(rs->out.file_format)))
        film_display_checker(app, shown, &view, st->width, st->height, fast);
    else
        render_tonemap_view(shown, st->width, st->height, &view, app->render_rgba, st->width, fast);
    app->render_tex.mipmaps = true; // the render window shrinks it filtered (render_view.h)
    render_texture_upload(&app->vk, &app->render_tex, app->render_rgba, (uint32_t)st->width, (uint32_t)st->height);
    app->render_last_upload = now;
    app->render_shown_view = view;
    if (waiting) return;
    if (final && app->anim_render) {
        app->render_final_shown = true;
        app_anim_render_frame_done(app, shown); // app_output.c: saves the frame, starts the next one or finishes
        return;
    }
    if (final) {
        if (st->cancelled)
            app_set_status(app, TR("Renderização interrompida (%.2f s)"), st->elapsed);
        else if (app->render_is_denoised)
            app_set_status(app, TR("Renderização concluída em %.2f s + denoiser %.2f s (%s)"), st->elapsed,
                           app->render_denoise_time, app->render_denoise_dlss ? "DLSS Ray Reconstruction" : denoise_device_name());
        else
            app_set_status(app, TR("Renderização concluída em %.2f s"), st->elapsed);
        app->render_final_shown = true;
    }
}

void app_render_shutdown(App* app) {
    for (int i = 0; i < TL_MAX_VIEW3D; i++)
        if (app->area3d[i].used) app_viewport_render_free(app, &app->area3d[i].vpr);
    app_seq_render_free(app);
    free_render_jobs(app);
    rt_view_free(app->rt_keep);
    app->rt_keep = NULL;
    dlss_shutdown(app->vk.device); // its features are gone with the views
    texgraph_live_gpu_shutdown(); // its buffers, before the device goes
    if (app->gpu_dev_ok) rt_device_release(&app->gpu_dev);
    if (app->gpu_dev_ok) gpu_device_destroy(&app->gpu_dev); // only its command pool: the device belongs to the UI
    app->gpu_dev_ok = false;
    if (app->denoise_job) denoise_job_finish(app->denoise_job, NULL, NULL, 0);
    if (app->denoise_warm) denoise_job_finish(app->denoise_warm, NULL, NULL, 0);
    app->denoise_job = app->denoise_warm = NULL;
    denoise_shutdown();
    render_texture_destroy(&app->vk, &app->render_tex);
    free(app->render_color);
    free(app->render_albedo);
    free(app->render_normal);
    free(app->render_denoised);
    free(app->render_alpha);
    app->render_alpha = NULL;
    tden_free(app->tden);
    free(app->tden);
    app->tden = NULL;
    free(app->tden_in);
    app->tden_in = NULL;
    free(app->render_rgba);
    gp_render_drop(app);
    free(app->gp_rgb);
    free(app->gp_alpha);
    app->gp_rgb = app->gp_alpha = NULL;
    app->gp_pixels = 0;
    app->render_color = app->render_albedo = app->render_normal = app->render_denoised = NULL;
    app->render_rgba = NULL;
    app->render_pixels = 0;
}

// The camera as the viewport shows it: its frame for the render's size (a panoramic camera shows its lens' frame).
static void camera_frame_view(const App* app, const Object* cam, CameraView* cv) {
    const RenderSettings* rs = &app->scene.render;
    int rw = rs->res_x * rs->res_percent / 100, rh = rs->res_y * rs->res_percent / 100;
    CameraSettings c = cam->cam;
    if (c.type == CAM_PANO) c.type = CAM_PERSP;
    camera_view_params(&c, cam->cam_lens_mm, rw > 0 ? rw : 1, rh > 0 ? rh : 1, cv);
}

bool app_view_camera_into(App* app, View3D* v) { return app_view_camera_object_into(app, v, -1); }

bool app_view_camera_object_into(App* app, View3D* v, int ci) {
    if (ci < 0 || ci >= app->scene.object_count || app->scene.objects[ci].type != OBJ_CAMERA) ci = render_find_camera(&app->scene);
    if (ci < 0) return false;
    const Object* cam = &app->scene.objects[ci];
    vec3 pos, right, up, fwd;
    camera_world_frame(cam, &pos, &right, &up, &fwd);
    CameraView cv;
    camera_frame_view(app, cam, &cv);
    view3d_enter_camera_ex(v, pos, fwd, up, cv.half_w, cv.half_h, cv.off_x, cv.off_y, cv.type == CAM_ORTHO,
                           cam->cam.clip_start, cam->cam.clip_end);
    return true;
}

void app_view_camera(App* app) {
    if (!app_view_camera_into(app, &app->view)) app_set_status(app, TR("A cena não tem câmera"));
}

// Numpad 0 (and the menus' "Active Camera"): a selected camera becomes the scene's camera first, so the view stays on it
// whatever is selected or added afterwards (#166: adding a plane swapped the view to the first camera). Not an undo
// step: the scene camera is view state, undo leaves it (else Ctrl+Z of an edit made after it swapped the view back)
void app_view_camera_key(App* app) {
    Scene* s = &app->scene;
    if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_CAMERA &&
        s->objects[s->active].selected && !s->objects[s->active].hide_render)
        scene_set_camera(s, s->active);
    app_view_camera(app);
}

// Ctrl+Numpad 0 (Blender's Set Active Object as Camera)
void app_set_active_as_camera(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count || s->objects[s->active].type != OBJ_CAMERA) {
        app_set_status(app, TR("O objeto ativo não é uma câmera"));
        return;
    }
    scene_set_camera(s, s->active);
    app_view_camera(app);
    app_set_status(app, TR("Câmera da cena: %s"), s->objects[s->active].name);
}

void app_camera_place_at_view(App* app, int ci) {
    Object* cam = &app->scene.objects[ci];
    mat4 r = view3d_camera_matrix(&app->view);
    if (cam->parent >= 0) { // the world placement goes through the parent's matrix (the scale stays)
        vec3 sc = cam->scale;
        object_set_world_matrix(cam, r);
        cam->scale = sc;
    } else {
        cam->loc = v3(r.m[12], r.m[13], r.m[14]);
        cam->rot = mat4_to_euler_xyz(r);
    }
}

void app_camera_to_view(App* app) {
    int ci = render_find_camera(&app->scene);
    if (ci < 0) {
        app_set_status(app, TR("A cena não tem câmera"));
        return;
    }
    app_camera_place_at_view(app, ci);
    app_autokey(app, ci);
    undo_push(app, N_("Alinhar câmera à vista"));
    app_view_camera(app);
}

// ---------------------------------------------------------------------------
// Materials of the active object
// ---------------------------------------------------------------------------

static Object* active_mesh_object(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return NULL;
    Object* o = &s->objects[s->active];
    return object_has_material_slots(o) ? o : NULL; // meshes, curves, hair, volumes
}

void app_material_new(App* app) {
    Object* o = active_mesh_object(app);
    if (!o) return;
    int cur = object_active_material(&app->scene, o);
    int m = cur >= 0 ? scene_copy_material(&app->scene, cur)
            : o->type == OBJ_GPENCIL ? scene_add_gp_material(&app->scene, "Material", NULL, NULL)
                                     : scene_add_material(&app->scene, "Material");
    if (m < 0) {
        app_set_status(app, TR("Memória insuficiente para o material"));
        return;
    }
    object_set_material(o, m);
    undo_push(app, N_("Novo material"));
}

// A new material from a preset (material_presets.h) in the active slot (one is added when the object has none).
void app_material_preset(App* app, int preset) {
    Object* o = active_mesh_object(app);
    if (!o) return;
    int m = scene_add_material_preset(&app->scene, preset);
    if (m < 0) {
        app_set_status(app, TR("Memória insuficiente para o material"));
        return;
    }
    if (o->slot_count == 0) object_add_slot(o);
    object_set_material(o, m);
    imagelib_sync(&app->scene);
    undo_push(app, N_("Adicionar predefinição de material"));
    app_set_status(app, TR("Material: %s"), app->scene.materials[m].name);
}

void app_material_assign(App* app, int material) {
    Object* o = active_mesh_object(app);
    if (!o || material < 0 || material >= app->scene.material_count) return;
    object_set_material(o, material);
    undo_push(app, N_("Atribuir material"));
}

void app_slot_add(App* app) {
    Object* o = active_mesh_object(app);
    if (o && object_add_slot(o)) undo_push(app, N_("Adicionar slot de material"));
}

void app_slot_remove(App* app) {
    Object* o = active_mesh_object(app);
    if (!o || o->slot_count == 0) return;
    object_remove_slot(o, o->mesh >= 0 ? &app->scene.meshes[o->mesh] : NULL);
    undo_push(app, N_("Remover slot de material"));
}

// The meshes of the selected objects, once each (a mesh shared by two objects changes once); visits each with arg.
static int shade_selected_meshes(App* app, void (*fn)(Mesh* m, void* arg), void* arg) {
    Scene* s = &app->scene;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->selected || o->type != OBJ_MESH || o->mesh < 0) continue;
        bool seen = false;
        for (int j = 0; j < i && !seen; j++)
            seen = s->objects[j].selected && s->objects[j].type == OBJ_MESH && s->objects[j].mesh == o->mesh;
        if (seen) continue;
        fn(&s->meshes[o->mesh], arg);
        n++;
    }
    return n;
}

static void shade_set(Mesh* m, void* arg) {
    bool smooth = *(const bool*)arg;
    m->auto_smooth = false; // Shade Smooth / Flat replace Shade Auto Smooth
    mesh_set_smooth(m, smooth);
}

void app_set_shade_smooth(App* app, bool smooth) {
    if (app_edit_mesh(app)) EDIT_EACH_RETURN(app, true, app_set_shade_smooth(app, smooth));
    Mesh* em = app_edit_mesh(app);
    if (em) { // Edit Mode: Face > Shade Smooth / Flat on the selected faces
        uint32_t n = mesh_set_smooth_selected(em, smooth);
        if (!n && !mesh_selected_face_count(em)) {
            app_set_status(app, TR("Selecione faces"));
            return;
        }
        if (n) undo_push(app, smooth ? N_("Sombreamento suave") : N_("Sombreamento plano"));
        return;
    }
    if (shade_selected_meshes(app, shade_set, &smooth))
        undo_push(app, smooth ? N_("Sombreamento suave") : N_("Sombreamento plano"));
}

static void shade_auto(Mesh* m, void* arg) { mesh_set_auto_smooth(m, true, *(const float*)arg); }
static void shade_by_angle(Mesh* m, void* arg) {
    m->auto_smooth = false;
    mesh_smooth_by_angle(m, *(const float*)arg, true);
}

void app_shade_auto_smooth(App* app, float angle) {
    if (shade_selected_meshes(app, shade_auto, &angle)) undo_push(app, N_("Sombreamento suave automático"));
}

void app_shade_smooth_by_angle(App* app, float angle) {
    if (app_edit_mesh(app)) EDIT_EACH_RETURN(app, false, app_shade_smooth_by_angle(app, angle));
    Mesh* em = app_edit_mesh(app);
    if (em) {
        shade_by_angle(em, &angle);
        undo_push(app, N_("Sombreamento suave por ângulo"));
        return;
    }
    if (shade_selected_meshes(app, shade_by_angle, &angle)) undo_push(app, N_("Sombreamento suave por ângulo"));
}

void app_mark_sharp(App* app, bool sharp) {
    EDIT_EACH_RETURN(app, true, app_mark_sharp(app, sharp));
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    uint32_t n = mesh_mark_sharp(m, sharp);
    if (!n) {
        app_set_status(app, TR("Selecione arestas"));
        return;
    }
    undo_push(app, sharp ? N_("Marcar aresta viva") : N_("Limpar aresta viva"));
    app_set_status(app, sharp ? TR("%u aresta(s) viva(s) marcada(s)") : TR("%u aresta(s) viva(s) removida(s)"), n);
}

Screen* app_screen(App* app) { return &app->ws.tabs[app->ws_active].screen; }

void app_set_workspace(App* app, int kind) {
    if (kind < 0 || kind >= WS_COUNT) return;
    if (app->ws_active >= 0 && app->ws_active < app->ws.count && app->ws.tabs[app->ws_active].kind == kind) {
        app_set_workspace_tab(app, app->ws_active);
        return;
    }
    int i = workspace_find_kind(&app->ws, kind);
    if (i < 0) { // none left (removed): a new tab of that kind
        i = workspace_add(&app->ws, kind, NULL, -1);
        if (i >= 0) ui_layout_changed(app);
    }
    if (i >= 0) app_set_workspace_tab(app, i);
}

void app_set_workspace_tab(App* app, int tab) {
    if (tab < 0 || tab >= app->ws.count) return;
    bool changed = tab != app->ws_active;
    if (changed) tl_log_action("aba: %s", app->ws.tabs[tab].name);
    app->ws_active = tab;
    int workspace = app->ws.tabs[tab].kind;
    app->workspace = workspace;
    if (changed && app->prefs.tab_active != tab) {
        app->prefs.tab_active = tab;
        app_prefs_changed(app);
    }
    // UV Editing and Hard Surface work in Edit Mode, as Blender's UV Editing / Modeling: a mesh in Object Mode enters it.
    const Scene* s = &app->scene;
    if ((workspace == WS_UV || workspace == WS_HARDSURFACE) && app->mode == MODE_OBJECT && s->active >= 0 &&
        s->active < s->object_count &&
        s->objects[s->active].type == OBJ_MESH)
        app_set_mode(app, MODE_EDIT);
    // Sculpting works in Sculpt Mode, as Blender's: the active mesh enters it (from Object or Edit Mode)
    if (workspace == WS_SCULPT && (app->mode == MODE_OBJECT || app->mode == MODE_EDIT)) {
        if (app->mode == MODE_EDIT && app->edit_object >= 0) app->scene.active = app->edit_object;
        if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_MESH)
            app_set_mode(app, MODE_SCULPT);
    }
    // Texturing works in Texture Paint mode (Substance Painter has no other): the active mesh enters it
    if (workspace == WS_TEXTURING && app->mode != MODE_TEXTURE_PAINT && app->mode != MODE_SCULPT_CURVES) {
        if (app->mode != MODE_OBJECT && app->edit_object >= 0) app->scene.active = app->edit_object;
        if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_MESH)
            app_set_mode(app, MODE_TEXTURE_PAINT);
    }
    // 2D Animation draws, as Blender's template: the active Grease Pencil enters Draw Mode (without one the view offers
    // "Criar projeto 2D", ui_gpencil.c)
    if (workspace == WS_ANIM2D && changed && app->mode == MODE_OBJECT && s->active >= 0 && s->active < s->object_count &&
        s->objects[s->active].type == OBJ_GPENCIL)
        app_set_mode(app, MODE_PAINT_GPENCIL);
    // Retopology: the selected mesh becomes the target, or the retopo mesh enters Edit Mode (app_retopo_tick, from
    // the next frame on and whenever the selection changes)
}

// app_gpencil_project_2d: app_gesture.c (one undo step, tested in tlender_tests)

// ---------------------------------------------------------------------------
// Rendered viewport
// ---------------------------------------------------------------------------

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// Everything in the scene that changes the rendered image: objects (not their selection), meshes, materials and
// render settings (not exposure and view transform: those only change how the image is shown).
// The live mix (a channel per light, remixed without rendering again: light.h) is on in the Lighting workspace only: other
// viewports render the plain kernel (no channels, no lighting extras unless the scene uses them).
static bool viewport_live_mix(const App* app) { return app->scene.lighting.live_viewport && app->workspace == WS_LIGHTING; }

// The Rendered view's ribbon triangles per hair (hair.h: its first strands, an even sample): fewer while the timeline
// plays, where every frame builds the scene again (a million strands of 8 segments are 16 M triangles).
#define VIEWPORT_HAIR_TRIS 4000000
#define VIEWPORT_HAIR_TRIS_PLAYING 1000000
static uint32_t viewport_hair_tris(const App* app) { return app->playing ? VIEWPORT_HAIR_TRIS_PLAYING : VIEWPORT_HAIR_TRIS; }

// mesh_xforms false: without the transforms of the objects whose triangles a move only carries (meshes, curves; the
// Real-Time engine refits them instead of converting the scene again) and without the frame unless particles need it.
// (viewport_hash.c: the parts let TLENDER_VIEWPORT_LOG say what changed)
static uint64_t viewport_scene_hash_ex(App* app, bool mesh_xforms) {
    return vp_scene_hash(&app->scene, viewport_live_mix(app), mesh_xforms, NULL) ^ scene_embed_hash(&app->scene);
}


static void viewport_camera(const App* app, const View3D* v, RenderCamera* cam) {
    memset(cam, 0, sizeof *cam);
    int w = (int)(v->w * v->fb_scale_x), h = (int)(v->h * v->fb_scale_y);
    cam->width = w > 1 ? w : 1;
    cam->height = h > 1 ? h : 1;
    int ci = v->camera_view ? render_find_camera(&app->scene) : -1;
    if (ci >= 0 && v->cam_half_w > 0.0f && v->cam_half_h > 0.0f) {
        // Through the camera: its own projection, depth of field and clipping (as Cycles' viewport), the viewport
        // being a window around its frame (the frame's normalized coordinates the view's edges reach).
        const RenderSettings* rs = &app->scene.render;
        int rw = rs->res_x * rs->res_percent / 100, rh = rs->res_y * rs->res_percent / 100;
        render_camera_from_scene(&app->scene, ci, rw > 0 ? rw : 1, rh > 0 ? rh : 1, cam);
        CameraView cv;
        camera_view_params(&app->scene.objects[ci].cam, app->scene.objects[ci].cam_lens_mm, rw > 0 ? rw : 1, rh > 0 ? rh : 1, &cv);
        float kx = v->cam_view_hw / v->cam_half_w, ky = v->cam_view_hh / v->cam_half_h;
        float px = v->cam_view_cx / v->cam_half_w, py = v->cam_view_cy / v->cam_half_h; // the camera view's pan
        camera_view_window(&cv, px - kx, py - ky, px + kx, py + ky);
        render_camera_apply_view(cam, &cv);
        cam->width = w > 1 ? w : 1;
        cam->height = h > 1 ? h : 1;
        return;
    }
    vp_camera_from_view(v, cam);
}

// The DLSS mode a Real-Time setting asks for, or false (off, or DLSS cannot run on this GPU).
static bool dlss_rt_wanted(int setting, DlssMode* mode) {
    if (setting != DLSS_RT_RR && setting != DLSS_RT_SR) return false;
    *mode = setting == DLSS_RT_RR ? DLSS_MODE_RR : DLSS_MODE_SR;
    return dlss_available(*mode);
}

static void viewport_stop_rt(ViewportRender* r) {
    if (!r->rt) return;
    rt_view_wait(r->rt);
    rt_view_idle(r->rt); // the UI may still sample its display image
    if (r->dlss_rt) dlss_rt_free(r->dlss_rt, r->dlss_rt_dev); // no frame in flight: its NGX feature goes
    r->dlss_rt = NULL;
    render_view_texture_remove(r->rt_set);
    rt_view_free(r->rt);
    r->rt = NULL;
    r->rt_set = VK_NULL_HANDLE;
    r->rt_serial = 0;
    memset(&r->rt_sync, 0, sizeof r->rt_sync);
}

static void viewport_stop_dlss(ViewportRender* r) {
    if (!r->dlss) return;
    dlss_view_free(r->dlss); // waits for the queue: the UI may still sample its image
    render_view_texture_remove(r->dlss_set);
    r->dlss = NULL;
    r->dlss_set = VK_NULL_HANDLE;
    r->dlss_serial = 0;
}

static void viewport_stop(ViewportRender* r) {
    r->nch = 0; // the next job brings its own channels
    GpuRenderJob* g = r->gpu;
    RenderJob* c = r->cpu;
    r->gpu = NULL; // first: nothing reads a freed job through the fields
    r->cpu = NULL;
    if (g) gpu_render_free(g);
    if (c) render_free(c);
    viewport_stop_rt(r);
    viewport_stop_dlss(r);
    r->scene_hash = r->view_hash = 0;
    r->shown = false;
}

void app_viewport_render_stop(App* app) {
    for (int i = 0; i < TL_MAX_VIEW3D; i++)
        if (app->area3d[i].used) viewport_stop(&app->area3d[i].vpr);
}

void app_viewport_render_free(App* app, ViewportRender* r) {
    viewport_stop(r);
    viewport_denoise_free(&r->vden);
    free(r->den_albedo);
    free(r->den_normal);
    render_texture_destroy(&app->vk, &r->tex);
    free(r->color);
    free(r->base);
    free(r->channels);
    free(r->rgba);
    vp_hash_free(&r->log_hash);
    memset(r, 0, sizeof *r);
}

// Image buffers for the job's full resolution, plus the repeated edge column and row (viewport_upload).
static bool viewport_buffers(ViewportRender* r) {
    size_t px = (size_t)(r->cam.width + 1) * (size_t)(r->cam.height + 1);
    if (px <= r->pixels) return true;
    free(r->color);
    free(r->rgba);
    r->color = malloc(sizeof(float) * 3 * px);
    r->rgba = malloc(4 * px);
    r->pixels = r->color && r->rgba ? px : 0;
    return r->pixels != 0;
}

// Film > Transparent in the Rendered viewport: the transparent parts over a dark grey (as the Real-Time engine draws
// them, rt_post.comp); the image is premultiplied, so the grey is added where the alpha is below 1.
static void viewport_film_background(ViewportRender* r, const RenderSettings* rs, int pitch) {
    if (!rs->film_transparent || (!r->gpu && !r->cpu)) return;
    RenderStatus st;
    if (r->gpu) gpu_render_get_status(r->gpu, &st);
    else render_get_status(r->cpu, &st);
    if (st.width != r->w || st.height != r->h) return; // a denoised image of an earlier size is shown
    float* a = malloc((size_t)r->w * r->h * sizeof(float));
    if (!a) return;
    if (r->gpu) gpu_render_read_alpha(r->gpu, a);
    else render_read_alpha(r->cpu, a);
    for (int y = 0; y < r->h; y++)
        for (int x = 0; x < r->w; x++) {
            float t = 1.0f - a[(size_t)y * r->w + x];
            if (t <= 0.0f) continue;
            uint8_t* d = &r->rgba[((size_t)y * pitch + x) * 4];
            for (int k = 0; k < 3; k++) {
                float v = d[k] + 48.0f * t;
                d[k] = (uint8_t)(v > 255.0f ? 255.0f : v);
            }
        }
    free(a);
}

// Tonemaps r->color (r->w x r->h) into the top-left corner of a texture sized for the full-resolution pass. One
// column and row past the image repeat its edge, so the stretched image of a coarse pass filters cleanly.
static void viewport_upload(App* app, ViewportRender* r) {
    const RenderSettings* rs = &app->scene.render;
    int tw = r->cam.width, th = r->cam.height;
    int pw = r->w < tw ? r->w + 1 : r->w, ph = r->h < th ? r->h + 1 : r->h;
    ColorView view = render_color_view(rs);
    render_tonemap_view(r->color, r->w, r->h, &view, r->rgba, pw, true);
    viewport_film_background(r, rs, pw);
    if (pw > r->w)
        for (int y = 0; y < r->h; y++) memcpy(&r->rgba[((size_t)y * pw + r->w) * 4], &r->rgba[((size_t)y * pw + r->w - 1) * 4], 4);
    if (ph > r->h) memcpy(&r->rgba[(size_t)r->h * pw * 4], &r->rgba[(size_t)(r->h - 1) * pw * 4], (size_t)pw * 4);
    render_texture_upload_region(&app->vk, &r->tex, r->rgba, (uint32_t)pw, (uint32_t)ph, (uint32_t)tw, (uint32_t)th);
    r->shown_view = view;
    r->shown = true;
}

// The viewport of a path tracer denoised by Open Image Denoise while it renders: asked for, or DLSS asked for where it
// cannot run (the DLSS path has its own denoiser at every sample: viewport_tick_dlss).
static bool dlss_passthrough_forced(void);
static bool viewport_oidn_wanted(const App* app) {
    const RenderSettings* rs = &app->scene.render;
    if (rs->engine == RENDER_ENGINE_REALTIME || rs->engine < 0 || rs->engine >= DLSS_ENGINES) return false;
    int v = rs->dlss[rs->engine].viewport;
    return v == DLSS_DENOISER_OIDN ||
           (v == DLSS_DENOISER_DLSS && !(app->gpu_dev_ok && (dlss_available(DLSS_MODE_RR) || dlss_passthrough_forced())));
}

static int viewport_start_sample(const App* app) {
    const RenderSettings* rs = &app->scene.render;
    int s = rs->engine >= 0 && rs->engine < DLSS_ENGINES ? rs->dlss[rs->engine].start_sample : 1;
    return s > 1 ? s : 1;
}

// The finished denoise job's image on screen (it also goes into r->color: a change of the view transform re-tonemaps it).
static void viewport_show_denoised(App* app, ViewportRender* r) {
    const ViewportDenoise* d = &r->vden;
    if ((size_t)(d->w + 1) * (size_t)(d->h + 1) > r->pixels || d->w > r->cam.width || d->h > r->cam.height) return;
    memcpy(r->color, d->out, (size_t)d->w * d->h * 12);
    r->w = d->w;
    r->h = d->h;
    viewport_upload(app, r);
    r->den_shown = true;
    r->image_samples = d->samples;
}

// Shows the running pass when it has new samples, only with no GPU batch in flight (reading it then never
// waits). Coarse passes show at once, the full-resolution one every 0.1 s. Also learns what a pixel costs.
static void viewport_show(App* app, ViewportRender* r) {
    if (!r->gpu && !r->cpu) return;
    if (r->gpu && !gpu_render_collect(r->gpu)) return;
    RenderStatus st;
    if (r->gpu) gpu_render_get_status(r->gpu, &st);
    else render_get_status(r->cpu, &st);
    double t0 = tl_time_seconds();
    if (st.samples_done <= r->shown_samples) return;
    if (r->shown_samples > 0 && !st.finished && t0 - r->last_upload < 0.1) return;
    size_t px = (size_t)st.width * st.height;
    if (!r->color || px > r->pixels) return;
    // Open Image Denoise while it renders: one job at a time; the next read waits for it, so the denoised image follows
    // the samples (every pass from the start sample on, coarse ones included)
    bool oidn = viewport_oidn_wanted(app) && st.samples_done >= viewport_start_sample(app);
    if (oidn && viewport_denoise_busy(&r->vden)) return;
    if (oidn && px > r->den_px) {
        free(r->den_albedo);
        free(r->den_normal);
        r->den_albedo = malloc(px * 12);
        r->den_normal = malloc(px * 12);
        r->den_px = r->den_albedo && r->den_normal ? px : 0;
        if (!r->den_px) oidn = false;
    }
    if (r->gpu) gpu_render_read(r->gpu, r->color, oidn ? r->den_albedo : NULL, oidn ? r->den_normal : NULL);
    else render_read(r->cpu, r->color, oidn ? r->den_albedo : NULL, oidn ? r->den_normal : NULL);
    int shown_w = r->w, shown_h = r->h;
    r->w = st.width;
    r->h = st.height;
    app_lighting_viewport_read(app, r, st.finished); // the light channels: the live mix (app_lighting.c)
    if (oidn && viewport_denoise_submit(&r->vden, r->color, r->den_albedo, r->den_normal, r->w, r->h, st.samples_done)) {
        if (!r->den_shown) viewport_upload(app, r); // no denoised image yet: the noisy one until it comes
        else { // the denoised image stays (its size), and so does its copy in r->color
            r->w = shown_w;
            r->h = shown_h;
            memcpy(r->color, r->vden.out, (size_t)shown_w * shown_h * 12);
        }
    } else {
        viewport_upload(app, r);
        r->den_shown = false;
    }
    r->shown_samples = st.samples_done;
    if (!oidn || !r->den_shown) r->image_samples = st.samples_done;
    r->last_upload = tl_time_seconds();
    if (px >= 16384) { // tiny images are all fixed costs
        double show = (r->last_upload - t0) / (double)px;
        double gpu = r->gpu ? gpu_render_sample_seconds(r->gpu) / (double)px : 0.0;
        r->show_cost = r->show_cost > 0.0 ? 0.5 * (r->show_cost + show) : show;
        if (gpu > 0.0) r->sample_cost = r->sample_cost > 0.0 ? 0.5 * (r->sample_cost + gpu) : gpu;
    }
}

// Coarsest pixel size worth starting at: one sample and its display must fit a frame while the view moves
// (Cycles' viewport does the same with its start resolution). Halved after each pass down to 1.
static int viewport_divider(const ViewportRender* r) {
    return vp_divider(r->sample_cost, r->show_cost, r->cam.width, r->cam.height, 0.010);
}

static void viewport_pass(ViewportRender* r, int divider, int samples) {
    RenderCamera c = r->cam;
    c.width = c.width / divider > 1 ? c.width / divider : 1;
    c.height = c.height / divider > 1 ? c.height / divider : 1;
    r->divider = divider;
    r->shown_samples = 0;
    r->last_upload = 0.0;
    r->log_pass_t = tl_time_seconds();
    gpu_render_restart(r->gpu, &c, divider > 1 ? 1 : samples); // one sample per coarse pass
    vp_log("view %p: pass %dx%d (pixels of %d), %d samples", (void*)r, c.width, c.height, divider, divider > 1 ? 1 : samples);
}

// TLENDER_VIEWPORT_LOG: why a job (re)started, and every 2 s the state of one that hasn't finished.
static VpHash g_vp_now; // the scene's parts this frame (with the log on)

static void viewport_log_restart(App* app, ViewportRender* r, bool scene, const RenderCamera* cam, int samples) {
    if (!vp_log_file()) return;
    char why[512] = "";
    if (scene) {
        if (r->log_hash.total) vp_hash_diff(&app->scene, &r->log_hash, &g_vp_now, why, sizeof why);
        else snprintf(why, sizeof why, "first job");
        vp_hash_copy(&r->log_hash, &g_vp_now);
    } else {
        snprintf(why, sizeof why, "%s%s", cam->width != r->cam.width || cam->height != r->cam.height ? "size " : "",
                 memcmp(cam, &r->cam, sizeof *cam) ? "camera" : "samples");
    }
    r->log_restarts++;
    r->log_t = tl_time_seconds();
    vp_log("view %p: %s restart #%d (%s): %s, %dx%d, %d samples, frame %d", (void*)r, scene ? "scene" : "view",
           r->log_restarts, app->gpu_dev_ok ? "GPU" : "CPU", why, cam->width, cam->height, samples, app->scene.frame_current);
}

static void viewport_log_state(App* app, ViewportRender* r) {
    if (!vp_log_file() || (!r->gpu && !r->cpu)) return;
    RenderStatus st;
    if (r->gpu) gpu_render_get_status(r->gpu, &st);
    else render_get_status(r->cpu, &st);
    double now = tl_time_seconds();
    if (st.finished) {
        if (r->log_t >= 0.0) {
            vp_log("view %p: finished %d/%d samples at %dx%d (pixels of %d), %.2f s after its pass started", (void*)r,
                   st.samples_done, st.samples_total, st.width, st.height, r->divider, now - r->log_pass_t);
            r->log_t = -1.0; // until the next restart
        }
        return;
    }
    if (r->log_t < 0.0 || now - r->log_t < 2.0) return;
    r->log_t = now;
    vp_log("view %p: running %d/%d samples at %dx%d (pixels of %d), shown %d, pass %.2f s%s%s%s, prepass %d/%d, cost %.3g/%.3g s/px",
           (void*)r, st.samples_done, st.samples_total, st.width, st.height, r->divider, r->shown_samples,
           now - r->log_pass_t, st.compiling ? ", compiling" : "", st.fallback ? ", generic kernel" : "",
           st.cancelled ? ", cancelled" : "", st.prepass_done, st.prepass_total, r->sample_cost, r->show_cost);
    (void)app;
}

// One Rendered viewport: a change of the view only restarts the GPU job with the new camera (scene, acceleration
// structures and buffers stay); a change of the scene (hs) rebuilds it. Either way the pass starts coarse and
// refines, and the last image stays on screen until the new pass has one, so navigating never blanks the view.
// The Real-Time engine in a Rendered viewport: its own view (images, histories, radiance cache) renders every frame on
// the UI's queue and the viewport shows its display image directly (no readback). A change of the scene converts it
// again; a change of the meshes' transforms alone only moves their triangles on the GPU and refits the BVH.
static bool viewport_try_patch(App* app, ViewportRender* r, uint64_t hs);
static bool viewport_interacting(const App* app);
static void realtime_tick(App* app, const View3D* v, ViewportRender* r, uint64_t hs) {
    if (r->gpu || r->cpu) { // the path tracer's job of another engine
        if (r->gpu) gpu_render_free(r->gpu);
        if (r->cpu) render_free(r->cpu);
        r->gpu = NULL;
        r->cpu = NULL;
        r->scene_hash = 0;
    }
    RenderCamera cam;
    viewport_camera(app, v, &cam);
    if (!r->rt) {
        r->error[0] = 0;
        r->rt = rt_view_create(&app->gpu_dev, r->error, sizeof r->error);
        if (!r->rt) return;
        r->scene_hash = 0;
    }
    if (rt_view_lent(r->rt)) return; // a final render has its scene: the last image stays
    // A material, the World or a render setting converts the scene again: while the user drags a slider of one, the
    // conversion waits as the path tracers' new builds do (vp_hold_rebuild; moves and lights stay in place, every frame)
    if (hs != r->scene_hash && r->scene_hash && r->build_cost > 0.0 &&
        (r->parts[VPH_MATERIALS] != g_vp_now.part[VPH_MATERIALS] || r->parts[VPH_WORLD] != g_vp_now.part[VPH_WORLD] ||
         r->parts[VPH_SETTINGS_KD] != g_vp_now.part[VPH_SETTINGS_KD]) &&
        vp_hold_rebuild(viewport_interacting(app), r->build_cost, tl_time_seconds() - r->build_end))
        hs = r->scene_hash;
    if (hs != r->scene_hash) { // moves, deformations, lights, hidden and new objects update in place (rt_dynamic.c)
        RtSyncInfo si;
        bool emb = scene_embed_begin_render(&app->scene, false);
        bool synced = rt_view_sync(r->rt, &app->scene, &cam, &si, r->error, sizeof r->error);
        if (emb) scene_embed_end_render(&app->scene);
        if (!synced) {
            r->scene_hash = hs; // the error shows; nothing new until the scene changes
            return;
        }
        r->error[0] = 0;
        r->scene_hash = hs;
        r->rt_sync = si;
        memcpy(r->parts, g_vp_now.part, sizeof r->parts);
        if (si.rebuilt) { // what a conversion costs (the hold above)
            r->build_cost = si.ms * 0.001;
            r->build_end = tl_time_seconds();
        }
    }
    const RenderSettings* rs = &app->scene.render;
    RtFrameParams fp;
    memset(&fp, 0, sizeof fp);
    fp.cam = cam;
    fp.set = rs->rt;
    fp.view = render_color_view(rs);
    fp.scene = &app->scene; // the fog and the lamps' volumetric lights (rt_vol.c)
    // Motion blur: the velocities over one frame of the animation, times the shutter; they hold while it plays and the
    // view repeats a frame, and go when it stops (navigating doesn't smear the view)
    if (rs->motion_blur && rs->mb_shutter > 1e-4f) {
        int fr = app->scene.frame_current, adv = r->rt_mb_init ? fr - r->rt_mb_frame : 0;
        if (adv > 0 && adv <= 4) {
            fp.mb_update = 1;
            fp.mb_scale = rs->mb_shutter / (float)adv;
        } else {
            fp.mb_update = app->playing && adv == 0 ? 0 : 2;
            fp.mb_scale = fp.mb_update == 0 ? rs->mb_shutter : 0.0f; // stopped: no blur
        }
        fp.mb_camera = v->camera_view;
        r->rt_mb_frame = fr;
        r->rt_mb_init = true;
    }
    int pct = rs->rt.screen_percentage;
    fp.view_mode = v->shade.rt_view; // Nanite, Lumen, light complexity... (the shading popover)
    fp.internal_w = pct > 0 ? (cam.width * pct + 50) / 100 : -1; // -1: automatic (keeps the frame rate)
    fp.internal_h = pct > 0 ? (cam.height * pct + 50) / 100 : -1;
    // DLSS (Render > DLSS > Viewport): its preset fixes the shading resolution; changing the mode or the quality makes it anew
    const DlssSettings* ds = &rs->dlss[RENDER_ENGINE_REALTIME];
    DlssMode dmode = DLSS_MODE_RR;
    bool don = dlss_rt_wanted(ds->viewport, &dmode);
    if (r->dlss_rt && (!don || r->dlss_rt_mode != ds->viewport || r->dlss_rt_q != ds->quality)) {
        rt_view_wait(r->rt);
        rt_view_idle(r->rt);
        rt_view_set_upscaler(r->rt, NULL, NULL, false);
        dlss_rt_free(r->dlss_rt, r->dlss_rt_dev);
        r->dlss_rt = NULL;
    }
    if (don && !r->dlss_rt) {
        r->dlss_rt = dlss_rt_create(dmode, (DlssQuality)ds->quality);
        r->dlss_rt_mode = ds->viewport;
        r->dlss_rt_q = ds->quality;
        r->dlss_rt_dev = app->gpu_dev.device;
        if (r->dlss_rt) rt_view_set_upscaler(r->rt, dlss_rt_engine_hook, r->dlss_rt, dmode == DLSS_MODE_RR);
    }
    if (r->dlss_rt) dlss_render_size(dmode, (DlssQuality)ds->quality, cam.width, cam.height, &fp.internal_w, &fp.internal_h);
    rt_view_frame(r->rt, &fp);
    int w = 0, h = 0;
    uint32_t serial = 0;
    VkImageView view = rt_view_output(r->rt, &w, &h, &serial);
    if (view && serial != r->rt_serial) {
        render_view_texture_remove(r->rt_set);
        r->rt_set = render_view_texture_add(view);
        r->rt_serial = serial;
    }
    r->w = w;
    r->h = h;
    r->shown = view && r->rt_set;
}

// DLSS on the path tracers' viewport (Render > DLSS > Viewport): asked for, and Ray Reconstruction runs here (or
// TLENDER_DLSS_PASSTHROUGH=1, the same path without DLSS: the plumbing on any GPU). Else the usual viewport.
static bool dlss_passthrough_forced(void) {
    const char* e = getenv("TLENDER_DLSS_PASSTHROUGH");
    return e && e[0] == '1';
}

static bool viewport_dlss_wanted(const App* app) {
    const RenderSettings* rs = &app->scene.render;
    if (!app->gpu_dev_ok || rs->engine == RENDER_ENGINE_REALTIME || rs->engine < 0 || rs->engine >= DLSS_ENGINES) return false;
    if (rs->dlss[rs->engine].viewport != DLSS_DENOISER_DLSS) return false;
    return dlss_available(DLSS_MODE_RR) || dlss_passthrough_forced();
}

// The path tracer renders at DLSS's input size for the viewport's size, every pass at full resolution (no coarse
// pixels: DLSS's history carries the image while the view moves; the motion vectors come from the previous camera).
// Each new sample count runs the GPU passes of dlss_view.c and the viewport shows their display image: no readback.
static void viewport_tick_dlss(App* app, const View3D* v, ViewportRender* r, uint64_t hs) {
    const RenderSettings* rs = &app->scene.render;
    const DlssSettings* ds = &rs->dlss[rs->engine];
    RenderCamera out, cam;
    viewport_camera(app, v, &out);
    cam = out;
    bool dlss = dlss_available(DLSS_MODE_RR);
    if (dlss) dlss_render_size(DLSS_MODE_RR, (DlssQuality)ds->quality, out.width, out.height, &cam.width, &cam.height);
    else { // passthrough: the scale of the preset, stretched
        cam.width = (int)((float)out.width * dlss_render_scale((DlssQuality)ds->quality) + 0.5f);
        cam.height = (int)((float)out.height * dlss_render_scale((DlssQuality)ds->quality) + 0.5f);
        if (cam.width < 1) cam.width = 1;
        if (cam.height < 1) cam.height = 1;
    }
    if (!r->dlss) {
        r->error[0] = 0;
        r->dlss = dlss_view_create(&app->gpu_dev, r->error, sizeof r->error);
        if (!r->dlss) return;
        r->dlss_reset = true;
    }
    int samples = app->preview_samples > 0 ? app->preview_samples : 1024;
    uint64_t hv = fnv(fnv(fnv(1469598103934665603ull, &cam, sizeof cam), &samples, sizeof samples), &ds->quality, sizeof ds->quality);
    // as the usual viewport: lights and materials patch the job, a new build waits while the user drags
    bool patched = viewport_try_patch(app, r, hs);
    if (!patched && hs != r->scene_hash && r->gpu &&
        vp_hold_rebuild(viewport_interacting(app), r->build_cost, tl_time_seconds() - r->build_end))
        hs = r->scene_hash;
    if (patched || hs != r->scene_hash || hv != r->view_hash) {
        bool rebuild = (!patched && hs != r->scene_hash) || !r->gpu;
        bool resized = cam.width != r->cam.width || cam.height != r->cam.height;
        if (!rebuild && (cam.width > r->cam.width || cam.height > r->cam.height)) { // the area grew: bigger buffers
            rebuild = !gpu_render_resize(r->gpu, cam.width, cam.height);
            if (!rebuild) r->cam = cam;
        }
        if (hs != r->scene_hash) r->dlss_reset = true; // another scene: DLSS's history is of no use
        r->scene_hash = hs;
        r->view_hash = hv;
        r->error[0] = '\0';
        if (rebuild) {
            r->cam = cam;
            double t0 = tl_time_seconds();
            hair_render_viewport = true;
            render_next_build_patchable(true);
            hair_viewport_tri_budget = viewport_hair_tris(app);
            bool emb = scene_embed_begin_render(&app->scene, false);
            // the build pumps the UI (busy_pump), which reads r->gpu: never the freed job
            gpu_render_replace(&r->gpu, &app->gpu_dev, &app->scene, &cam, samples, r->error, sizeof r->error);
            if (emb) scene_embed_end_render(&app->scene);
            render_next_build_patchable(false);
            hair_render_viewport = false;
            r->build_end = tl_time_seconds();
            r->build_cost = r->build_end - t0;
            r->rebuilds++;
            memcpy(r->parts, g_vp_now.part, sizeof r->parts);
            hair_viewport_tri_budget = 0;
            if (r->gpu && !gpu_render_set_guides(r->gpu, true)) {
                gpu_render_free(r->gpu);
                r->gpu = NULL;
                snprintf(r->error, sizeof r->error, "%s", TR("Memória insuficiente."));
            }
            gpu_render_set_batch_target(r->gpu, 0.008); // short submissions: the UI shares the queue
        }
        if (r->gpu) {
            r->divider = 1;
            r->shown_samples = 0;
            gpu_render_restart(r->gpu, &cam, samples);
        }
        r->dlss_cam = cam;
    }
    // The pass has new samples (or the display changed) and no batch is in flight: DLSS on the GPU, then the next batch.
    ColorView view = render_color_view(rs);
    if (r->gpu && gpu_render_collect(r->gpu)) {
        RenderStatus st;
        gpu_render_get_status(r->gpu, &st);
        bool redisplay = r->shown && !cm_view_equal(&view, &r->dlss_view);
        if (st.samples_done > 0 && (st.samples_done > r->shown_samples || redisplay || out.width != r->dlss_out_w ||
                                    out.height != r->dlss_out_h)) {
            double now = tl_time_seconds();
            DlssViewFrame f;
            memset(&f, 0, sizeof f);
            f.job = r->gpu;
            f.cam = r->dlss_cam;
            f.out_w = out.width;
            f.out_h = out.height;
            f.view = view;
            f.quality = (DlssQuality)ds->quality;
            f.dlss = dlss;
            f.reset = r->dlss_reset;
            f.frame_ms = r->dlss_last > 0.0 ? (float)((now - r->dlss_last) * 1000.0) : 0.0f;
            if (dlss_view_frame(r->dlss, &f)) {
                r->dlss_reset = false;
                r->dlss_last = now;
                r->dlss_view = view;
                r->dlss_out_w = out.width;
                r->dlss_out_h = out.height;
                r->shown_samples = r->image_samples = st.samples_done;
                int w = 0, h = 0;
                uint32_t serial = 0;
                VkImageView iv = dlss_view_output(r->dlss, &w, &h, &serial);
                if (iv && serial != r->dlss_serial) {
                    render_view_texture_remove(r->dlss_set);
                    r->dlss_set = render_view_texture_add(iv);
                    r->dlss_serial = serial;
                }
                r->w = w;
                r->h = h;
                r->shown = iv && r->dlss_set;
            } else if (dlss_view_error(r->dlss)[0]) {
                snprintf(r->error, sizeof r->error, "%s", dlss_view_error(r->dlss));
            }
        }
    }
    if (r->gpu) gpu_render_step(r->gpu);
}

// TLENDER_FLUIDEZ_OFF=1: the viewport as before U2 (every change of the scene and of the size builds a new job at once):
// the A/B of the same build (CLAUDE.md, "Fluidez").
static bool fluidez_off(void) {
    static int v = -1;
    if (v < 0) {
        const char* e = getenv("TLENDER_FLUIDEZ_OFF");
        v = e && e[0] == '1';
    }
    return v != 0;
}

// The user is dragging something that changes the scene: a widget (sliders, color wheels, fields) or a transform.
static bool viewport_interacting(const App* app) { return !fluidez_off() && (igIsAnyItemActive() || app->view.modal != MODAL_NONE); }

// A long new build of the Rendered viewports (the last one took more than this): between frames, with a progress bar
#define VP_BUILD_DEFER_SECONDS 0.25
static bool g_vp_build_now;    // app_viewport_render_tick runs between frames for the builds (viewport_defer_build)
static bool g_vp_build_queued; // asked for

static void viewport_build_busy(App* app, void* user) {
    (void)user;
    g_vp_build_now = true;
    app_viewport_render_tick(app);
    g_vp_build_now = false;
}

static void viewport_build_deferred(App* app, void* user) {
    (void)user;
    g_vp_build_queued = false;
    app_busy_run(app, N_("Atualizando a viewport renderizada"), NULL, 0, viewport_build_busy, NULL);
}

// What a first build will take, before there is one to measure: ~1 s per million triangles of the meshes that render
// (the scene conversion and the acceleration structures; measured on the bench scene, 1.59 M in 0.65-2.4 s)
static double viewport_build_estimate(const App* app) {
    const Scene* s = &app->scene;
    double tris = 0.0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->mesh >= 0 && o->mesh < s->mesh_cap && object_renders(o)) tris += s->meshes[o->mesh].tri_count;
    }
    return tris * 1e-6;
}

static void viewport_defer_build(App* app) {
    if (!g_vp_build_queued && app_defer(app, viewport_build_deferred, NULL)) g_vp_build_queued = true;
}

// The scene changed only in what the job's kernel data holds (vp_update_kind): rewritten in place, no new build. True
// when patched (the caller restarts the pass); false: a new job (or nothing changed).
static bool viewport_try_patch(App* app, ViewportRender* r, uint64_t hs) {
    if (fluidez_off() || hs == r->scene_hash || !r->gpu || !r->scene_hash || !gpu_render_patchable(r->gpu)) return false;
    unsigned what = vp_update_kind(r->parts, g_vp_now.part);
    if (!what || (what & VP_UPDATE_REBUILD)) return false;
    double t0 = tl_time_seconds();
    bool emb = scene_embed_begin_render(&app->scene, false);
    bool patched = gpu_render_patch(r->gpu, &app->scene, what);
    if (emb) scene_embed_end_render(&app->scene);
    if (!patched) {
        vp_log("view %p: patch of 0x%x refused: a new build", (void*)r, what);
        return false;
    }
    memcpy(r->parts, g_vp_now.part, sizeof r->parts);
    r->patches++;
    vp_log("view %p: patched 0x%x in %.2f ms (patch #%d)", (void*)r, what, (tl_time_seconds() - t0) * 1000.0, r->patches);
    return true;
}

static void viewport_tick(App* app, const View3D* v, ViewportRender* r, uint64_t hs) {
    if (app->scene.render.engine == RENDER_ENGINE_REALTIME && app->gpu_dev_ok) {
        if (r->dlss) viewport_stop_dlss(r);
        realtime_tick(app, v, r, hs);
        return;
    }
    if (r->rt) {
        viewport_stop_rt(r);
        r->scene_hash = 0;
    }
    if (viewport_dlss_wanted(app)) {
        viewport_tick_dlss(app, v, r, hs);
        return;
    }
    if (r->dlss) { // DLSS turned off: the usual job at the usual size
        viewport_stop_dlss(r);
        if (r->gpu) gpu_render_free(r->gpu);
        r->gpu = NULL;
        r->scene_hash = r->view_hash = 0;
        r->shown = false;
    }
    // Open Image Denoise while it renders: a finished job shows; turning it on or off reads the image again.
    bool oidn = viewport_oidn_wanted(app);
    if (oidn != r->den_wanted) {
        r->den_wanted = oidn;
        r->shown_samples = 0;
        if (!oidn) r->den_shown = false;
    }
    if (viewport_denoise_poll(&r->vden) && oidn) viewport_show_denoised(app, r);
    // First show what the running pass has: while the view keeps moving, every frame shows the pass started
    // the frame before.
    viewport_show(app, r);
    const RenderSettings* rs = &app->scene.render;
    ColorView view = render_color_view(rs);
    if (r->shown && r->shown_samples > 0 && !cm_view_equal(&view, &r->shown_view)) viewport_upload(app, r);
    if (r->shown && r->shown_samples > 0 && app_lighting_viewport_remix(app, r)) { // the mix changed
        viewport_upload(app, r);
        r->den_shown = false;
        r->shown_samples = 0; // denoised again
    }

    RenderCamera cam;
    viewport_camera(app, v, &cam);
    vp_job_resolution(&cam, vp_pixel_size(app->prefs.pixel_size, app->dpi_scale, app->gpu_dev_ok)); // Preferences > Viewport > Pixel Size
    int samples = app->preview_samples > 0 ? app->preview_samples : 1024;
    uint64_t hv = fnv(fnv(1469598103934665603ull, &cam, sizeof cam), &samples, sizeof samples);
    if (hs != r->scene_hash && r->scene_hash && (r->gpu || r->cpu) &&
        vp_hold_scene_restart(app_sim_busy(), tl_time_seconds() - r->scene_t))
        hs = r->scene_hash; // simulations catching up in the background: their in-between frames at most once a second
    // A change of the lights, the materials' values, a World of one color or the bounces only rewrites the job's kernel
    // data (gpu_render_patch); a change that needs a new job waits while the user drags a slider or a transform
    // (vp_hold_rebuild), when building takes long enough to stutter.
    bool patched = viewport_try_patch(app, r, hs);
    if (!patched && hs != r->scene_hash && r->gpu && vp_hold_rebuild(viewport_interacting(app), r->build_cost,
                                                                    tl_time_seconds() - r->build_end))
        hs = r->scene_hash; // the image shown stays until the drag pauses or ends
    // A new build that took long last time runs between frames with a progress bar (app_busy_run), not inside this frame
    // with the window frozen: the job keeps rendering meanwhile, and the build runs once the frame is presented.
    // (the first build of a view: its cost estimated by the triangles, so opening a heavy scene in Rendered shows it too)
    if (!patched && (hs != r->scene_hash || (!r->gpu && !r->scene_hash)) && app->gpu_dev_ok && !g_vp_build_now && !fluidez_off() &&
        (r->gpu ? r->build_cost : viewport_build_estimate(app)) > VP_BUILD_DEFER_SECONDS && app_in_frame()) {
        viewport_defer_build(app);
        if (r->gpu) gpu_render_step(r->gpu);
        return;
    }
    if (hs != r->scene_hash) r->scene_t = tl_time_seconds();
    if (patched || hs != r->scene_hash || hv != r->view_hash) {
        // a size change keeps the scene: bigger buffers when the area grew (gpu_render_resize), the same ones when it shrank
        bool rebuild = (!patched && hs != r->scene_hash) || !r->gpu;
        bool resized = cam.width != r->cam.width || cam.height != r->cam.height;
        if (!patched) viewport_log_restart(app, r, hs != r->scene_hash, &cam, samples);
        r->scene_hash = hs;
        r->view_hash = hv;
        r->cam = cam;
        r->error[0] = '\0';
        viewport_denoise_reset(&r->vden); // a job still running is of the old view
        if (app->gpu_dev_ok) {
            if (!rebuild && fluidez_off() && resized) rebuild = true;
            if (!rebuild && (!viewport_buffers(r) || !gpu_render_resize(r->gpu, cam.width, cam.height))) rebuild = true;
            if (rebuild) {
                // the build pumps the UI (busy_pump), which reads r->gpu: never the freed job (gpu_render_replace)
                bool bufs = viewport_buffers(r);
                if (!bufs) {
                    gpu_render_free(r->gpu);
                    r->gpu = NULL;
                }
                double t0 = tl_time_seconds();
                hair_render_viewport = true; // the viewport's hair (hair_render.h)
                hair_viewport_tri_budget = viewport_hair_tris(app);
                render_next_build_live(viewport_live_mix(app)); // a channel per light: the live mix (light.h)
                render_next_build_patchable(true);             // later changes of lights and materials: viewport_try_patch
                bool emb = scene_embed_begin_render(&app->scene, false);
                if (bufs)
                    gpu_render_replace(&r->gpu, &app->gpu_dev, &app->scene, &cam, samples, r->error, sizeof r->error);
                if (emb) scene_embed_end_render(&app->scene);
                render_next_build_live(false); // (when nothing was built)
                render_next_build_patchable(false);
                hair_render_viewport = false;
                hair_viewport_tri_budget = 0;
                gpu_render_set_batch_target(r->gpu, 0.008); // short submissions: the UI shares the queue
                r->build_end = tl_time_seconds();
                r->build_cost = r->build_end - t0;
                r->rebuilds++;
                memcpy(r->parts, g_vp_now.part, sizeof r->parts);
            }
            if (r->gpu) viewport_pass(r, viewport_divider(r), samples);
        } else {
            if (r->cpu) render_free(r->cpu);
            r->cpu = NULL; // render_start_ex builds with task_step too: no freed job in the field meanwhile
            int threads = tl_cpu_count() > 2 ? tl_cpu_count() - 1 : 1;
            hair_render_viewport = true;
            hair_viewport_tri_budget = viewport_hair_tris(app);
            render_next_build_live(viewport_live_mix(app));
            bool emb = scene_embed_begin_render(&app->scene, false);
            r->cpu = viewport_buffers(r) ? render_start_ex(&app->scene, &cam, samples, threads, r->error, sizeof r->error)
                                         : NULL;
            if (emb) scene_embed_end_render(&app->scene);
            render_next_build_live(false);
            hair_render_viewport = false;
            hair_viewport_tri_budget = 0;
            r->divider = 1;
            r->shown_samples = 0;
            r->last_upload = 0.0;
        }
    } else if (r->gpu && r->divider > 1 && r->shown_samples > 0) {
        viewport_pass(r, r->divider / 2, samples); // the coarse pass is on screen: refine
    }
    if (r->gpu) gpu_render_step(r->gpu);
    if (r->gpu && !r->error[0]) { // a kernel that failed to compile or a submission that failed cancels the job: say so
        RenderStatus st;          // (the view stayed on its last pass, "Preview" or "Sample 1", with no reason given)
        gpu_render_get_status(r->gpu, &st);
        if (st.cancelled) {
            snprintf(r->error, sizeof r->error, "%s", N_("a GPU não terminou esta vista (o kernel ou o envio falhou)"));
            vp_log("view %p: job cancelled at %d/%d samples", (void*)r, st.samples_done, st.samples_total);
        }
    }
    viewport_log_state(app, r);
}

// Every 3D viewport of the workspace in Rendered shading keeps its own job; hidden ones (another workspace, or
// under a maximized area) stop.
void app_viewport_render_tick(App* app) {
    bool running = app_render_running(app); // the final render has the GPU
    // the viewports bake moving clouds at a time bucket and the kernel moves them (sky.h); a final render: every frame exact
    sky_set_time_mode(running ? SKY_TIME_EXACT : SKY_TIME_VIEW);
    sky_view_tick(&app->scene); // the next time bucket of moving clouds baked ahead, on a thread
    uint64_t hs = 0;
    for (int i = 0; i < TL_MAX_VIEW3D; i++) {
        Area3D* a = &app->area3d[i];
        if (!a->used) continue;
        const View3D* v = app_area_view(app, i);
        float ax, ay, aw, ah; // docked in the workspace, or floating
        bool shown = app_area_rect(app, a->area_id, &ax, &ay, &aw, &ah) && aw >= 2.0f && ah >= 2.0f;
        if (!shown || v->shading != VP_RENDERED) {
            if (a->vpr.gpu || a->vpr.cpu || a->vpr.rt || a->vpr.dlss) viewport_stop(&a->vpr);
            continue;
        }
        if (running) continue;
        if (!hs) {
            g_vp_now.detail = vp_log_file() != NULL; // the parts per object and material only for the log
            hs = vp_scene_hash(&app->scene, viewport_live_mix(app), true, &g_vp_now) ^ scene_embed_hash(&app->scene);
            for (int k = 0; k < app->scene.object_count; k++) // the hair budget (fewer strands while playing): another scene
                if (app->scene.objects[k].type == OBJ_HAIR) {
                    hs = (hs ^ viewport_hair_tris(app)) * 1099511628211ull;
                    break;
                }
        }
        viewport_tick(app, v, &a->vpr, hs);
    }
}

// ---------------------------------------------------------------------------
// Parenting
// ---------------------------------------------------------------------------

void app_parent_set(App* app, int op) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    int parent = s->active;
    if (parent < 0 || parent >= s->object_count || !s->objects[parent].selected) {
        app_set_status(app, TR("Selecione os filhos e por último o pai (objeto ativo)"));
        return;
    }
    Object* po = &s->objects[parent];
    const Armature* a = object_armature_c(s, po);
    bool to_bone = op == PARENT_OP_BONE, deform = op >= PARENT_OP_ARM_NAME && op <= PARENT_OP_ARM_VOXEL;
    if ((to_bone || deform) && !a) {
        app_set_status(app, TR("O objeto ativo precisa ser uma armature"));
        return;
    }
    const char* bone = NULL;
    if (to_bone) {
        if (a->active < 0 || a->active >= a->bone_count) {
            app_set_status(app, TR("A armature não tem osso ativo"));
            return;
        }
        bone = a->bones[a->active].name;
    }
    int mode = op == PARENT_OP_KEEP ? PARENT_SET_KEEP : op == PARENT_OP_NO_INVERSE ? PARENT_SET_NO_INVERSE : PARENT_SET_OBJECT;
    int done = 0, cycles = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (i == parent || !s->objects[i].selected) continue;
        if (!scene_set_parent(s, i, parent, to_bone ? PARENT_BONE : PARENT_OBJECT, bone, mode)) {
            cycles++;
            continue;
        }
        done++;
        Object* c = &s->objects[i];
        if (!deform || c->type != OBJ_MESH || c->mesh < 0) continue;
        // Armature Deform: the modifier, then the weights (computed in the rest pose of the bones).
        c->deform_modifier = true;
        c->deform_armature = parent;
        mat4 inv;
        if (!mat4_inverse(object_matrix(c), &inv)) continue;
        mat4 rel = mat4_mul(inv, object_matrix(po));
        WeightMethod wm = op == PARENT_OP_ARM_AUTO ? WEIGHTS_AUTO : op == PARENT_OP_ARM_ENVELOPE ? WEIGHTS_ENVELOPE : WEIGHTS_EMPTY;
        if (wm == WEIGHTS_AUTO) {
            // The groups exist right away (empty); the weights follow, now or from the background.
            armature_create_weights(a, rel, &s->meshes[c->mesh], WEIGHTS_EMPTY);
            app_weights_auto(app, i, a, rel);
        } else if (op == PARENT_OP_ARM_VOXEL) { // I19: the groups, then the Geodesic Voxel Bind (app_skin.h)
            armature_create_weights(a, rel, &s->meshes[c->mesh], WEIGHTS_EMPTY);
            app_skin_voxel_bind(app, i, a, rel);
        } else {
            SkinLockGuard guard;
            skin_tool_begin(&s->meshes[c->mesh], &guard);
            armature_create_weights(a, rel, &s->meshes[c->mesh], wm);
            skin_tool_end(&s->meshes[c->mesh], &guard, false);
        }
    }
    if (cycles && !done) {
        app_set_status(app, TR("Não é possível: criaria um ciclo de parentesco"));
        return;
    }
    if (!done) {
        app_set_status(app, TR("Selecione os filhos e por último o pai (objeto ativo)"));
        return;
    }
    app_evaluate(app);
    static const char* labels[PARENT_OP_COUNT] = { N_("Definir pai"), N_("Definir pai (manter transformação)"),
                                                   N_("Definir pai (sem inverso)"), N_("Definir pai: osso"),
                                                   N_("Deformar com grupos vazios"), N_("Deformar com envelopes"),
                                                   N_("Deformar com pesos automáticos"), N_("Deformar com voxel bind") };
    undo_push(app, labels[op >= 0 && op < PARENT_OP_COUNT ? op : 0]);
}

// ---------------------------------------------------------------------------
// Automatic weights in the background
// ---------------------------------------------------------------------------

#define WEIGHTS_WAIT_SECONDS 0.25 // a quicker job is applied at once, as if it never left the UI thread

static void weight_task_free(WeightTask* t) {
    task_end(t->task);
    weight_job_free(t->job);
    memset(t, 0, sizeof *t);
}

bool app_weights_auto(App* app, int object, const Armature* a, mat4 rel) {
    Scene* s = &app->scene;
    Object* o = &s->objects[object];
    Mesh* m = &s->meshes[o->mesh];
    for (int k = 0; k < TL_MAX_WEIGHT_TASKS; k++) // a newer request replaces one still running on this mesh
        if (app->weight_tasks[k].job && app->weight_tasks[k].mesh == o->mesh) weight_task_free(&app->weight_tasks[k]);
    double t0 = tl_time_seconds();
    WeightJob* j = weight_job_start(a, rel, m);
    if (!j) {
        app_set_status(app, TR("Memória insuficiente para os pesos automáticos"));
        return false;
    }
    int slot = -1;
    for (int k = 0; k < TL_MAX_WEIGHT_TASKS && slot < 0; k++)
        if (!app->weight_tasks[k].job) slot = k;
    while (slot >= 0 && !weight_job_done(j) && tl_time_seconds() - t0 < WEIGHTS_WAIT_SECONDS) tl_sleep_seconds(0.002);
    if (slot < 0 || weight_job_done(j)) { // quick (or no free slot: wait for it)
        SkinLockGuard guard; // into the active skin layer, locked groups aside
        skin_tool_begin(m, &guard);
        int filled = weight_job_apply(j, m);
        skin_tool_end(m, &guard, false);
        const char* failed = weight_outcome_msg(weight_job_outcome(j, filled, false));
        weight_job_free(j);
        if (failed) app_set_status(app, TR(failed), o->name);
        else app_set_status(app, TR("Pesos automáticos em %.2f s"), tl_time_seconds() - t0);
        return true;
    }
    WeightTask* t = &app->weight_tasks[slot];
    t->job = j;
    t->mesh = o->mesh;
    t->mesh_rev = m->revision;
    t->start = t0;
    snprintf(t->name, sizeof t->name, "%s", o->name);
    t->task = task_begin(N_("Pesos automáticos"), TASK_CANCELLABLE);
    task_set_detail(t->task, o->name);
    task_set_progress(t->task, 0.0f);
    app_set_status(app, TR("Calculando os pesos automáticos de %s em segundo plano..."), o->name);
    return true;
}

void app_weight_tasks_tick(App* app) {
    Scene* s = &app->scene;
    for (int k = 0; k < TL_MAX_WEIGHT_TASKS; k++) {
        WeightTask* t = &app->weight_tasks[k];
        if (!t->job) continue;
        if (task_cancel_requested(t->task)) { // the notice's cancel button
            app_weight_task_cancel(app, k);
            continue;
        }
        if (!weight_job_done(t->job)) {
            task_set_progress(t->task, weight_job_progress(t->job));
            continue;
        }
        Mesh* m = t->mesh >= 0 && t->mesh < s->mesh_cap && s->meshes[t->mesh].used ? &s->meshes[t->mesh] : NULL;
        // Painting or editing that mesh meanwhile would mix with the result: it waits for the stroke, and edited
        // geometry discards it.
        if (m && app->stroke.active && app_paint_mesh(app) == m) continue;
        SkinLockGuard guard;
        bool fits = m && m->revision == t->mesh_rev;
        if (fits) skin_tool_begin(m, &guard);
        int filled = fits ? weight_job_apply(t->job, m) : 0;
        if (fits) skin_tool_end(m, &guard, false);
        const char* failed = weight_outcome_msg(weight_job_outcome(t->job, filled, !fits));
        if (!failed) {
            app_evaluate(app);
            undo_push(app, N_("Pesos automáticos"));
            app_set_status(app, TR("Pesos automáticos de %s em %.1f s"), t->name, tl_time_seconds() - t->start);
        } else {
            app_set_status(app, TR(failed), t->name);
        }
        weight_task_free(t);
    }
}

void app_weight_task_cancel(App* app, int slot) {
    if (slot < 0 || slot >= TL_MAX_WEIGHT_TASKS || !app->weight_tasks[slot].job) return;
    app_set_status(app, TR("Pesos automáticos de %s cancelados"), app->weight_tasks[slot].name);
    weight_task_free(&app->weight_tasks[slot]);
}

void app_weight_tasks_cancel(App* app) {
    for (int k = 0; k < TL_MAX_WEIGHT_TASKS; k++)
        if (app->weight_tasks[k].job) app_weight_task_cancel(app, k);
}

int app_weight_tasks_running(const App* app) {
    int n = 0;
    for (int k = 0; k < TL_MAX_WEIGHT_TASKS; k++) n += app->weight_tasks[k].job ? 1 : 0;
    return n;
}

void app_parent_clear(App* app, int op) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || o->parent < 0) continue;
        if (op == PARENT_CLEAR_INVERSE) scene_clear_parent_inverse(s, i);
        else scene_clear_parent(s, i, op == PARENT_CLEAR_KEEP);
        n++;
    }
    if (!n) return;
    app_evaluate(app);
    undo_push(app, op == PARENT_CLEAR_INVERSE ? N_("Limpar inverso do pai")
                   : op == PARENT_CLEAR_KEEP  ? N_("Limpar pai (manter transformação)")
                                              : N_("Limpar pai"));
}

void app_clear_transform(App* app, int channels) {
    Scene* s = &app->scene;
    if (app->view.modal != MODAL_NONE) return;
    const char* label = channels == KEY_ALL ? N_("Limpar todas as transformações")
                        : channels == KEY_LOC ? N_("Limpar localização") : channels == KEY_ROT ? N_("Limpar rotação") : N_("Limpar escala");
    Armature* pa = app_pose_armature(app);
    if (pa) {
        if (!armature_selected_count(pa)) return;
        armature_pose_reset(pa, true, channels);
        app_pose_clear_mirrored(app, pa, channels);
        app_autokey_bones(app);
        scene_update_world(s);
        undo_push(app, label);
        return;
    }
    if (app->mode != MODE_OBJECT) return;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected) continue;
        if (channels & KEY_LOC) o->loc = v3(0, 0, 0);
        if (channels & KEY_ROT) o->rot = v3(0, 0, 0);
        if (channels & KEY_SCALE) o->scale = v3(1, 1, 1);
        app_autokey(app, i);
        n++;
    }
    if (!n) return;
    scene_update_world(s);
    undo_push(app, label);
}

// ---------------------------------------------------------------------------
// Armature Edit Mode
// ---------------------------------------------------------------------------

void app_bone_add(App* app) {
    Armature* a = app_edit_armature(app);
    if (!a) return;
    mat4 inv;
    if (!mat4_inverse(object_matrix(&app->scene.objects[app->edit_object]), &inv)) return;
    // Blender's Add Bone: head at the 3D cursor, 1 m along the object's Z.
    vec3 head = mat4_mul_point(inv, app->scene.cursor);
    int b;
    if (a->use_mirror_x && fabsf(head.x) > 1e-4f) {
        // X-Axis Mirror off the axis: a named pair ("Bone.L" on +X, "Bone.R" on -X), mirror images of each other.
        char name[TL_BONE_NAME_LEN], mname[TL_BONE_NAME_LEN];
        armature_pair_names(a, head.x > 0.0f ? "Bone.L" : "Bone.R", name, mname);
        b = armature_add_bone(a, name, head, v3_add(head, v3(0, 0, 1)));
        if (b < 0) return;
        vec3 mh = v3(-head.x, head.y, head.z);
        if (armature_add_bone(a, mname, mh, v3_add(mh, v3(0, 0, 1))) < 0) return;
    } else {
        b = armature_add_bone(a, "Bone", head, v3_add(head, v3(0, 0, 1)));
        if (b < 0) return;
    }
    armature_select_all(a, 1, true);
    a->bones[b].select = a->bones[b].select_head = a->bones[b].select_tail = true;
    a->active = b;
    armature_update(a);
    undo_push(app, N_("Adicionar osso"));
}

void app_bone_parent_set(App* app, bool connected) {
    Armature* a = app_edit_armature(app);
    if (!a || a->active < 0 || a->active >= a->bone_count) {
        app_set_status(app, TR("Selecione os ossos filhos e por último o pai (osso ativo)"));
        return;
    }
    int n = 0;
    for (int b = 0; b < a->bone_count; b++)
        if (b != a->active && a->bones[b].select && armature_set_bone_parent(a, b, a->active, connected)) n++;
    if (!n) {
        app_set_status(app, TR("Selecione os ossos filhos e por último o pai (osso ativo)"));
        return;
    }
    if (a->use_mirror_x) { // the mirrors of the children go under the parent's mirror (the parent itself if central)
        int mp = armature_mirror_bone(a, a->active);
        if (mp < 0) mp = a->active;
        for (int b = 0; b < a->bone_count; b++) {
            int m = b != a->active && a->bones[b].select ? armature_mirror_bone(a, b) : -1;
            if (m >= 0 && m != mp && !a->bones[m].select) armature_set_bone_parent(a, m, mp, connected);
        }
    }
    armature_update(a);
    undo_push(app, connected ? N_("Definir osso pai (conectado)") : N_("Definir osso pai (manter deslocamento)"));
}

void app_bone_parent_clear(App* app, bool disconnect_only) {
    Armature* a = app_edit_armature(app);
    if (!a) return;
    if (a->use_mirror_x) armature_select_mirrored(a, true); // the pairs too
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bone = &a->bones[b];
        if (!bone->select || bone->parent < 0) continue;
        if (disconnect_only) {
            if (!bone->connected) continue;
            bone->connected = false;
        } else {
            armature_set_bone_parent(a, b, -1, false);
        }
        n++;
    }
    if (!n) return;
    a->revision++;
    armature_update(a);
    undo_push(app, disconnect_only ? N_("Desconectar ossos") : N_("Limpar osso pai"));
}

// ---------------------------------------------------------------------------
// Vertex groups and Weight Paint
// ---------------------------------------------------------------------------

static Mesh* active_object_mesh(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return NULL;
    Object* o = &s->objects[s->active];
    return o->type == OBJ_MESH && o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
}

void app_vgroup_add(App* app) {
    Mesh* m = active_object_mesh(app);
    if (m && mesh_vgroup_add(m, "Group") >= 0) undo_push(app, N_("Adicionar grupo de vértices"));
}

// ---------------------------------------------------------------------------
// Renaming (F2, double-click in the lists, the name fields)
// ---------------------------------------------------------------------------

void app_rename_object(App* app, int index, const char* name) {
    Scene* s = &app->scene;
    if (index < 0 || index >= s->object_count || !name[0] || strcmp(s->objects[index].name, name) == 0) return;
    scene_rename_object(s, index, name);
    undo_push(app, N_("Renomear objeto"));
}

void app_rename_bone(App* app, Armature* a, int bone, const char* name) {
    Scene* s = &app->scene;
    if (!a || bone < 0 || bone >= a->bone_count || !name[0] || strcmp(a->bones[bone].name, name) == 0) return;
    // Blender renames the vertex groups, bone parents and curves that use the old name along with it.
    int mirror = a == app_edit_armature(app) && a->use_mirror_x ? armature_mirror_bone(a, bone) : -1;
    scene_bone_rename(s, a, bone, name);
    if (mirror >= 0) { // X-Axis Mirror: the pair takes the mirrored name (when the new one has a side)
        char mname[TL_BONE_NAME_LEN];
        bone_mirror_name(a->bones[bone].name, mname, sizeof mname);
        if (strcmp(mname, a->bones[bone].name) != 0) scene_bone_rename(s, a, mirror, mname);
    }
    undo_push(app, N_("Renomear osso"));
}

void app_rename_vgroup(App* app, Mesh* m, int group, const char* name) {
    if (!m || group < 0 || group >= m->vgroup_count || !name[0] || strcmp(m->vgroups[group].name, name) == 0) return;
    mesh_vgroup_rename(m, group, name);
    app_evaluate(app); // the Armature modifier matches groups to bones by name
    undo_push(app, N_("Renomear grupo"));
}

// What F2 renames: the active node (mouse over the Shader Editor), the active bone (armature in Edit or Pose Mode,
// or the deforming one in Weight Paint), else the active object. Writes its current name; false when nothing.
bool app_rename_target(App* app, RenameTarget* t) {
    Scene* s = &app->scene;
    memset(t, 0, sizeof *t);
    t->kind = RENAME_NONE;
    if (app->hover_editor == ED_ASSETS) return false; // the Asset Browser renames its own items
    NodeTree* st = s->sim_tree;
    if (app->hover_editor == ED_SIMNODES && st && st->active >= 0 && st->active < st->node_count) {
        const Node* n = &st->nodes[st->active];
        t->kind = RENAME_NODE;
        t->material = RENAME_SIM_TREE;
        t->index = st->active;
        snprintf(t->name, sizeof t->name, "%s", n->label[0] ? n->label : tr(node_def(n->type)->label));
        return true;
    }
    TexGraph* tg = texgraph_active(s);
    if (app->hover_editor == ED_TEXGRAPH && tg && tg->tree->active >= 0 && tg->tree->active < tg->tree->node_count) {
        const Node* n = &tg->tree->nodes[tg->tree->active];
        t->kind = RENAME_NODE;
        t->material = RENAME_TEX_TREE;
        t->index = tg->tree->active;
        snprintf(t->name, sizeof t->name, "%s", n->label[0] ? n->label : tr(node_def(n->type)->label));
        return true;
    }
    NodeTree* gt = app_geonodes_tree(app, NULL);
    if (app->hover_editor == ED_GEONODES && gt && gt->active >= 0 && gt->active < gt->node_count) {
        const Node* n = &gt->nodes[gt->active];
        t->kind = RENAME_NODE;
        t->material = RENAME_GEO_TREE;
        t->index = gt->active;
        snprintf(t->name, sizeof t->name, "%s", n->label[0] ? n->label : tr(node_def(n->type)->label));
        return true;
    }
    NodeTree* cw = s->crowd_tree;
    if (app->hover_editor == ED_CROWDNODES && cw && cw->active >= 0 && cw->active < cw->node_count) {
        const Node* n = &cw->nodes[cw->active];
        t->kind = RENAME_NODE;
        t->material = RENAME_CROWD_TREE;
        t->index = cw->active;
        snprintf(t->name, sizeof t->name, "%s", n->label[0] ? n->label : tr(node_def(n->type)->label));
        return true;
    }
    NodeTree* ct = s->comp_tree;
    if (app->hover_editor == ED_COMPOSITOR && ct && ct->active >= 0 && ct->active < ct->node_count) {
        const Node* n = &ct->nodes[ct->active];
        t->kind = RENAME_NODE;
        t->material = RENAME_COMP_TREE;
        t->index = ct->active;
        snprintf(t->name, sizeof t->name, "%s", n->label[0] ? n->label : tr(node_def(n->type)->label));
        return true;
    }
    if (app->hover_editor == ED_OUTLINER && app->outliner_coll_focus && s->colls.active > 0 && s->colls.active < s->colls.count) {
        t->kind = RENAME_COLLECTION; // the Outliner's active collection
        t->index = s->colls.active;
        snprintf(t->name, sizeof t->name, "%s", s->colls.items[s->colls.active].name);
        return true;
    }
    if (app->node_editor_hovered) {
        int mi;
        NodeTree* tree = node_editor_hovered_tree(app, &mi);
        if (tree && tree->active >= 0 && tree->active < tree->node_count) {
            const Node* n = &tree->nodes[tree->active];
            t->kind = RENAME_NODE;
            t->material = mi;
            t->index = tree->active;
            snprintf(t->name, sizeof t->name, "%s", n->label[0] ? n->label : tr(node_def(n->type)->label));
            return true;
        }
    }
    Armature* a = app_edit_armature(app);
    if (!a) a = app_pose_armature(app);
    if (!a && app->mode == MODE_WEIGHT_PAINT && app_paint_armature(app) >= 0)
        a = object_armature(s, &s->objects[app_paint_armature(app)]);
    if (a && a->active >= 0 && a->active < a->bone_count) {
        t->kind = RENAME_BONE;
        t->armature = a;
        t->index = a->active;
        snprintf(t->name, sizeof t->name, "%s", a->bones[a->active].name);
        return true;
    }
    if (s->active >= 0 && s->active < s->object_count) {
        t->kind = RENAME_OBJECT;
        t->index = s->active;
        snprintf(t->name, sizeof t->name, "%s", s->objects[s->active].name);
        return true;
    }
    return false;
}

void app_rename_apply(App* app, const RenameTarget* t, const char* name) {
    Scene* s = &app->scene;
    if (!name[0]) return;
    switch (t->kind) {
    case RENAME_OBJECT: app_rename_object(app, t->index, name); break;
    case RENAME_BONE: app_rename_bone(app, t->armature, t->index, name); break;
    case RENAME_COLLECTION:
        if (t->index > 0 && t->index < s->colls.count && strcmp(s->colls.items[t->index].name, name) != 0) {
            scene_coll_rename(s, t->index, name);
            undo_push(app, N_("Renomear coleção"));
        }
        break;
    case RENAME_NODE: {
        NodeTree* tree = t->material == RENAME_WORLD_TREE ? s->world.tree
                         : t->material == RENAME_COMP_TREE ? s->comp_tree
                         : t->material == RENAME_SIM_TREE ? s->sim_tree
                         : t->material == RENAME_CROWD_TREE ? s->crowd_tree
                         : t->material == RENAME_GEO_TREE ? app_geonodes_tree(app, NULL)
                         : t->material == RENAME_TEX_TREE ? (texgraph_active(s) ? texgraph_active(s)->tree : NULL)
                         : t->material >= 0 && t->material < s->material_count ? s->materials[t->material].tree : NULL;
        if (tree && t->index >= 0 && t->index < tree->node_count) {
            Node* n = &tree->nodes[t->index];
            // The type's own name clears the label, as in Blender.
            snprintf(n->label, sizeof n->label, "%s", strcmp(name, tr(node_def(n->type)->label)) == 0 ? "" : name);
            undo_push(app, N_("Renomear node"));
        }
        break;
    }
    default: break;
    }
}

// Edit Mode buttons of the Vertex Groups panel (Blender's Assign / Remove / Select / Deselect), and the active group's
// Clear (every vertex leaves it, in any mode).
void app_vgroup_assign(App* app, bool assign) {
    Mesh* m = app_edit_mesh(app);
    if (!m || m->vgroup_count == 0) return;
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = assign ? mesh_vgroup_assign(m, m->vgroup_active, app->vgroup_weight)
                        : mesh_vgroup_unassign(m, m->vgroup_active, false);
    skin_tool_end(m, &guard, false);
    if (!n) {
        app_set_status(app, TR("Nenhum vértice selecionado mudou"));
        return;
    }
    app_set_status(app, assign ? TR("%u vértice(s) atribuído(s) a %s") : TR("%u vértice(s) removido(s) de %s"), n,
                   m->vgroups[m->vgroup_active].name);
    undo_push(app, assign ? N_("Atribuir ao grupo") : N_("Remover do grupo"));
}

void app_vgroup_remove_from_all(App* app) {
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = mesh_vgroup_unassign(m, -1, false);
    skin_tool_end(m, &guard, false);
    if (!n) return;
    undo_push(app, N_("Remover de todos os grupos"));
}

void app_vgroup_select(App* app, bool select) {
    Mesh* m = app_edit_mesh(app);
    if (!m || m->vgroup_count == 0) return;
    mesh_vgroup_select(m, m->vgroup_active, select);
}

void app_vgroup_clear(App* app) {
    Mesh* m = active_object_mesh(app);
    if (!m || m->vgroup_count == 0) return;
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = mesh_vgroup_unassign(m, m->vgroup_active, true);
    skin_tool_end(m, &guard, false);
    if (!n) return;
    app_evaluate(app);
    undo_push(app, N_("Limpar grupo de vértices"));
}

void app_vgroup_remove_all(App* app) {
    Mesh* m = active_object_mesh(app);
    if (!m || m->vgroup_count == 0) return;
    while (m->vgroup_count) mesh_vgroup_remove(m, m->vgroup_count - 1);
    skin_layers_compose(m); // the layers lose the groups too
    app_evaluate(app);
    undo_push(app, N_("Remover todos os grupos"));
}

void app_vgroup_remove(App* app) {
    Mesh* m = active_object_mesh(app);
    if (!m || m->vgroup_count == 0) return;
    mesh_vgroup_remove(m, m->vgroup_active);
    skin_layers_compose(m); // the layers lose the group too (skin_layers.h)
    app_evaluate(app);
    undo_push(app, N_("Remover grupo de vértices"));
}

// The surface under the mouse (as shown), in world space.
static bool paint_hit(App* app, float mx, float my, vec3* hit, vec3* dir, uint32_t* face) {
    Object* o = app_mode_object(app);
    if (!o) return false;
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    float t = object_ray_hit(&app->scene, o, ro, rd, face);
    if (t < 0.0f) return false;
    *hit = v3_add(ro, v3_scale(rd, t));
    *dir = rd;
    return true;
}

bool app_select_bone_at(App* app, float mx, float my, bool extend) {
    Scene* s = &app->scene;
    float tol = 10.0f * app->ui_scale;
    Armature* pa = app_pose_armature(app);
    if (pa) return bone_click_select(&app->scene, &app->view, &s->objects[app->edit_object], pa, false, mx, my, extend, tol);
    int ai = app_paint_armature(app);
    Mesh* m = app_paint_mesh(app);
    if (ai < 0 || !m) return false;
    Armature* a = object_armature(s, &s->objects[ai]);
    int b = bone_pick(&app->scene, &app->view, &s->objects[ai], a, false, mx, my, tol, NULL);
    if (b < 0) return false;
    // Weight Paint: the bone becomes active and so does its group (Blender's bone selection in Weight Paint).
    armature_select_all(a, 1, false);
    a->bones[b].select = true;
    a->active = b;
    int g = mesh_vgroup_find(m, a->bones[b].name);
    if (g >= 0) m->vgroup_active = g;
    return true;
}

// Groups the Auto Normalize keeps summing to 1: those of the deform bones (all groups without an armature).
static bool* deform_groups(App* app, Mesh* m) {
    int ai = app_paint_armature(app);
    if (ai < 0 || m->vgroup_count == 0) return NULL;
    const Armature* a = object_armature(&app->scene, &app->scene.objects[ai]);
    bool* f = calloc((size_t)m->vgroup_count, sizeof *f);
    if (!f) return NULL;
    for (int g = 0; g < m->vgroup_count; g++) {
        int b = armature_find_bone(a, m->vgroups[g].name);
        f[g] = b >= 0 && a->bones[b].deform;
    }
    return f;
}

// The drawn mesh the brush works on: the deformed copy when it has the mesh's topology (a Mesh Sequence Cache whose
// topology changes draws another mesh: the stored one is painted then).
static const Mesh* paint_drawn(App* app, Object* o, const Mesh* m) {
    const Mesh* d = object_eval_mesh(&app->scene, o);
    return d && d->vert_count == m->vert_count && d->face_count == m->face_count ? d : m;
}

static void paint_dab_at(App* app, float mx, float my) {
    Mesh* m = app_paint_mesh(app);
    vec3 hit, dir;
    if (!m || !paint_hit(app, mx, my, &hit, &dir, NULL)) return;
    Object* o = app_mode_object(app);
    float radius = app->brush.radius * app->ui_scale * view3d_pixel_size(&app->view, hit);
    bool* deform = app->brush.auto_normalize ? deform_groups(app, m) : NULL;
    wpaint_dab(&app->stroke, m, paint_drawn(app, o, m), object_matrix(o), hit, radius, dir, &app->brush, deform);
    free(deform);
    app->stroke.last_x = mx;
    app->stroke.last_y = my;
}

// --- Vertex Paint (vpaint.h): the same strokes on the active color attribute ---

Mesh* app_vpaint_mesh(App* app) {
    Object* o = app_mode_object(app);
    if (!o || app->mode != MODE_VERTEX_PAINT || o->type != OBJ_MESH || o->mesh < 0) return NULL;
    return &app->scene.meshes[o->mesh];
}

static void vpaint_dab_at(App* app, float mx, float my) {
    Mesh* m = app_vpaint_mesh(app);
    vec3 hit, dir;
    if (!m || !paint_hit(app, mx, my, &hit, &dir, NULL)) return;
    Object* o = app_mode_object(app);
    float radius = app->vbrush.radius * app->ui_scale * view3d_pixel_size(&app->view, hit);
    if (vpaint_dab(&app->vstroke, m, paint_drawn(app, o, m), object_matrix(o), hit, radius, dir, &app->vbrush) > 0 &&
        mods_object_uses_stack(&app->scene, app->edit_object, false))
        app_evaluate(app); // the modifiers carry the colors (a Subdivision shows them smoothed)
    app->vstroke.last_x = mx;
    app->vstroke.last_y = my;
}

bool app_vpaint_fill(App* app) {
    Mesh* m = app_vpaint_mesh(app);
    if (!m || !vpaint_fill(m, app->vbrush.color, app->vbrush.face_mask)) return false;
    app_evaluate(app);
    undo_push(app, N_("Definir cor dos vértices"));
    return true;
}

void app_paint_stroke_begin(App* app, float mx, float my) {
    if (app->mode == MODE_VERTEX_PAINT) {
        Mesh* vm = app_vpaint_mesh(app);
        if (vm && vpaint_stroke_begin(&app->vstroke, vm)) vpaint_dab_at(app, mx, my);
        return;
    }
    Mesh* m = app_paint_mesh(app);
    if (!m) return;
    if (m->vgroup_count == 0) { // painting without a group creates one, named after the active bone if any
        int ai = app_paint_armature(app);
        const Armature* a = ai >= 0 ? object_armature(&app->scene, &app->scene.objects[ai]) : NULL;
        const char* name = a && a->active >= 0 && a->active < a->bone_count ? a->bones[a->active].name : "Group";
        if (mesh_vgroup_add(m, name) < 0) return;
    }
    // With skin layers the brush paints the active layer: its weights are in the groups while the dabs run, then the
    // groups get the result of all layers again; locked groups come back as they were (skin_layers.h).
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    if (wpaint_stroke_begin(&app->stroke, m)) paint_dab_at(app, mx, my);
    skin_tool_end(m, &guard, app->brush.auto_normalize);
}

void app_paint_stroke_update(App* app, float mx, float my) {
    if (app->vstroke.active) { // Vertex Paint: the same spacing
        VPaintStroke* vs = &app->vstroke;
        float sp = fmaxf(app->vbrush.radius * app->ui_scale * 0.2f, 1.0f);
        float dx = mx - vs->last_x, dy = my - vs->last_y, len = sqrtf(dx * dx + dy * dy);
        if (len < sp) return;
        int steps = (int)(len / sp);
        if (steps > 64) steps = 64;
        float x0 = vs->last_x, y0 = vs->last_y;
        for (int k = 1; k <= steps; k++) vpaint_dab_at(app, x0 + dx * (float)k / (float)steps, y0 + dy * (float)k / (float)steps);
        return;
    }
    WPaintStroke* st = &app->stroke;
    if (!st->active) return;
    // Dabs every tenth of the brush diameter along the mouse path (Blender's Spacing 10%).
    float spacing = fmaxf(app->brush.radius * app->ui_scale * 0.2f, 1.0f);
    float dx = mx - st->last_x, dy = my - st->last_y, len = sqrtf(dx * dx + dy * dy);
    if (len < spacing) return;
    int steps = (int)(len / spacing);
    if (steps > 64) steps = 64;
    float x0 = st->last_x, y0 = st->last_y;
    Mesh* pm = app_paint_mesh(app);
    SkinLockGuard guard;
    if (pm) skin_tool_begin(pm, &guard);
    for (int k = 1; k <= steps; k++) paint_dab_at(app, x0 + dx * (float)k / (float)steps, y0 + dy * (float)k / (float)steps);
    if (pm) skin_tool_end(pm, &guard, app->brush.auto_normalize);
}

void app_paint_stroke_end(App* app) {
    if (app->vstroke.active) {
        bool vpainted = app->vstroke.painted > 0;
        vpaint_stroke_end(&app->vstroke);
        if (vpainted) undo_push(app, N_("Pintar vértices"));
    }
    if (!app->stroke.active) return;
    bool painted = app->stroke.painted > 0;
    wpaint_stroke_end(&app->stroke);
    if (painted) undo_push(app, N_("Pintar pesos"));
}

bool app_paint_sample(App* app, float mx, float my) {
    vec3 hit, dir;
    uint32_t face = 0;
    Mesh* vm = app_vpaint_mesh(app);
    if (vm) { // Vertex Paint: the brush color from the surface (Blender's Sample Color)
        if (!paint_hit(app, mx, my, &hit, &dir, &face)) return false;
        Object* vo = app_mode_object(app);
        if (!vpaint_sample(vm, paint_drawn(app, vo, vm), object_matrix(vo), face, hit, app->vbrush.color)) return false;
        app_set_status(app, TR("Cor amostrada: %.3f %.3f %.3f"), app->vbrush.color[0], app->vbrush.color[1], app->vbrush.color[2]);
        return true;
    }
    Mesh* m = app_paint_mesh(app);
    if (!m || m->vgroup_count == 0 || !paint_hit(app, mx, my, &hit, &dir, &face)) return false;
    Object* o = app_mode_object(app);
    const Mesh* drawn = paint_drawn(app, o, m);
    if (!drawn || face >= drawn->face_count) return false;
    // Sample Weight: the weight of the face's corner closest to the hit.
    mat4 model = object_matrix(o);
    uint32_t best = drawn->loops[drawn->face_start[face]];
    float best_d = 1e30f;
    for (uint32_t k = 0; k < drawn->face_size[face]; k++) {
        uint32_t v = drawn->loops[drawn->face_start[face] + k];
        float d = v3_len(v3_sub(mat4_mul_point(model, drawn->co[v]), hit));
        if (d < best_d) { best_d = d; best = v; }
    }
    app->brush.weight = mesh_weight(m, m->vgroup_active, best);
    app_set_status(app, TR("Peso amostrado: %.3f"), app->brush.weight);
    return true;
}

void app_brush_modal_begin(App* app, int what) {
    if (app->mode == MODE_PAINT_GPENCIL) { // the pencil's or the eraser's radius, or the strength
        const GpToolSettings* t = scene_gp_tool(&app->scene);
        // (a shape waiting takes them too: Blender's primitive modal map)
        if (!t || app->view.modal != MODAL_NONE || (app_gpencil_busy(app) && app->gp_draw->phase != GPP_SHAPE)) return;
        app->brush_modal = what;
        app->brush_modal_x = igGetIO_Nil()->MousePos.x;
        GpToolSettings now = *t;
        app->brush_modal_start = what != 1 ? t->strength : *gpx_tool_radius(&now);
        return;
    }
    bool hair = app->mode == MODE_SCULPT_CURVES; // the grooming brush
    bool vp = app_vpaint_mesh(app) != NULL;
    if ((!app_paint_mesh(app) && !hair && !vp) || app->view.modal != MODAL_NONE) return;
    ImGuiIO* io = igGetIO_Nil();
    app->brush_modal = what;
    app->brush_modal_x = io->MousePos.x;
    if (hair) app->brush_modal_start = what == 1 ? app_hair_brush(app)->radius : app_hair_brush(app)->strength;
    else if (vp) app->brush_modal_start = what == 1 ? app->vbrush.radius : app->vbrush.strength;
    else app->brush_modal_start = what == 1 ? app->brush.radius : app->brush.strength;
}

// ---------------------------------------------------------------------------
// Preferences and autosave
// ---------------------------------------------------------------------------

void app_prefs_init(App* app) {
    prefs_default(&app->prefs);
    if (prefs_default_path(app->prefs_path, sizeof app->prefs_path)) prefs_load(&app->prefs, app->prefs_path);
    posemotion_set_enabled(app->prefs.pose_tools);
    i18n_set_language(app->prefs.language);
    interface_preset_convert_ini(); // the user's interface presets of Tlender up to 0.22 (.ini) become profiles
    interface_preset_glossary(app->prefs.ui_preset, app->prefs.profile_terms);
    app_profile_behavior(app);
    char dir[TL_PATH_MAX];
    // the watched in-app test keeps its own recovery file: the user's (a Tlender may be open beside it) is not touched
    const char* smoke = getenv("TLENDER_SMOKE");
    if (prefs_dir(dir, sizeof dir))
        snprintf(app->autosave_path, sizeof app->autosave_path, "%s/%s", dir, smoke && smoke[0] ? "autosave_teste.tlend" : "autosave.tlend");
    app->view.show_grid = app->prefs.show_grid;
    app->last_autosave = glfwGetTime();
}

void app_prefs_changed(App* app) {
    posemotion_set_enabled(app->prefs.pose_tools);
    app->prefs_dirty = true;
    app->prefs_unsaved = true;
    app->prefs_dirty_time = glfwGetTime();
}

bool app_prefs_save_now(App* app) {
    ui_tabs_to_prefs(app); // the interface as it is now becomes the saved one
    if (!app_prefs_write(app)) return false;
    app->layout_unsaved = false;
    return true;
}

// The preferences written with app->prefs' tabs: the interface last saved, not the one on screen (a layout change
// never reaches userpref.ini by itself; Blender's auto-save of the preferences doesn't save the startup file either).
bool app_prefs_write(App* app) {
    app->prefs_dirty = false;
    if (!app->prefs_path[0] || !prefs_save(&app->prefs, app->prefs_path)) {
        app_set_status(app, TR("Erro ao salvar as preferências em %s"), app->prefs_path);
        return false;
    }
    app->prefs_unsaved = false;
    app->prefs_factory = false;
    return true;
}

// The preferences in p become the app's: language, scale and theme (next frame), the tabs, navigation, the viewport.
void app_prefs_apply(App* app, const Prefs* p) {
    char path[TL_PATH_MAX];
    snprintf(path, sizeof path, "%s", app->prefs_path);
    app->prefs = *p;
    posemotion_set_enabled(app->prefs.pose_tools);
    i18n_set_language(app->prefs.language);
    interface_preset_glossary(app->prefs.ui_preset, app->prefs.profile_terms);
    app_profile_behavior(app);
    app_update_title(app);
    app->view.show_grid = app->prefs.show_grid;
    if (app->vk.vsync != app->prefs.vsync) {
        app->vk.vsync = app->prefs.vsync;
        app->vk.swapchain_dirty = true;
    }
    app_apply_skinning_prefs(app);
    app->scale_changed = true; // restyles (scale, theme) before the next frame
    if (app->view.modal != MODAL_NONE) app_transform_end(app, false);
    ui_tabs_from_prefs(app);
    app_set_workspace_tab(app, app->ws_active);
    app->layout_unsaved = false;
    app_assets_reload(app);
}

void app_ui_restore_saved(App* app) {
    if (app->view.modal != MODAL_NONE) app_transform_end(app, false);
    for (int i = 0; i < TL_MAX_FLOATS; i++) app->floats[i].used = false; // the floating windows are the layout's too
    ui_tabs_from_prefs(app); // the tabs of userpref.ini (none saved: the factory ones)
    app_set_workspace_tab(app, app->ws_active);
    app->layout_unsaved = false;
}

bool app_prefs_revert(App* app) {
    Prefs* p = malloc(sizeof *p);
    if (!p) return false;
    prefs_default(p);
    bool ok = app->prefs_path[0] && prefs_load(p, app->prefs_path);
    if (ok) {
        app_prefs_apply(app, p);
        app->prefs_dirty = app->prefs_unsaved = app->prefs_factory = false;
        app_set_status(app, "%s", TR("Preferências salvas restauradas"));
    } else app_set_status(app, "%s", TR("Nenhuma preferência salva para restaurar"));
    free(p);
    return ok;
}

bool app_prefs_save_user_default(App* app) {
    ui_tabs_to_prefs(app);
    char path[TL_PATH_MAX];
    if (!prefs_startup_path(path, sizeof path) || !prefs_save(&app->prefs, path)) {
        app_set_status(app, "%s", TR("Erro ao salvar o padrão do usuário"));
        return false;
    }
    app_set_status(app, TR("Interface atual salva como padrão do usuário (%s)"), path);
    return true;
}

bool app_prefs_load_user_default(App* app) {
    char path[TL_PATH_MAX];
    Prefs* p = malloc(sizeof *p);
    if (!p) return false;
    prefs_default(p);
    bool ok = prefs_startup_path(path, sizeof path) && prefs_load(p, path);
    if (ok) {
        app_prefs_apply(app, p);
        app_prefs_changed(app); // the current preferences now are the user's defaults (saved if auto-save is on)
        app_set_status(app, "%s", TR("Padrão do usuário carregado"));
    } else app_set_status(app, "%s", TR("Nenhum padrão do usuário salvo: use Salvar padrão do usuário"));
    free(p);
    return ok;
}

void app_prefs_load_factory(App* app) {
    Prefs* p = malloc(sizeof *p);
    if (!p) return;
    prefs_default(p);
    app_prefs_apply(app, p);
    free(p);
    // As Blender: the factory settings stay in memory; userpref.ini keeps the old ones until Save Preferences.
    app->prefs_factory = true;
    app->prefs_unsaved = true;
    app->prefs_dirty = false;
    app_set_status(app, "%s", TR("Padrão de fábrica carregado: salve as preferências para mantê-lo"));
}

void app_prefs_tick(App* app) {
    double now = glfwGetTime();
    // Saved half a second after the last change, so dragging a slider doesn't rewrite the file every frame.
    // Only with Auto-Save Preferences on (Blender's), and not after loading the factory settings until they are saved.
    if (app->prefs_dirty && !app->keymap_capturing && now - app->prefs_dirty_time > 0.5) {
        app->prefs_dirty = false;
        if (app->prefs.autosave_prefs && !app->prefs_factory) app_prefs_write(app);
    }
    // Autosave (Blender's Save & Load > Auto Save): only when something changed since the last one.
    if (!app->prefs.autosave || !app->autosave_path[0]) {
        app->last_autosave = now;
        return;
    }
    // The user busy (playing, a button or key held, the mouse moving, a drag in a field): the save waits for a second
    // of rest, so its pause (a scene of millions of keys takes a while to write) never lands in the middle of a gesture
    static double busy_at;
    ImGuiIO* io = igGetIO_Nil();
    bool busy = app->playing || app->view.modal != MODAL_NONE || igIsAnyItemActive();
    for (int b = 0; io && b < 5 && !busy; b++) busy = io->MouseDown[b];
    if (io && !busy) busy = io->MouseDelta.x != 0.0f || io->MouseDelta.y != 0.0f || io->InputQueueCharacters.Size > 0 ||
                            io->KeyCtrl || io->KeyShift || io->KeyAlt;
    if (busy) busy_at = now;
    if (now - app->last_autosave < app->prefs.autosave_minutes * 60.0) return;
    if (app->view.modal != MODAL_NONE || app->playing || app_gpencil_interpolating(app)) return; // retried next frame
    if (now - busy_at < 1.0 && now - app->last_autosave < app->prefs.autosave_minutes * 60.0 + 120.0) return; // at most 2 min late
    app->last_autosave = now;
    if (app->edit_serial != app->autosave_serial) app_autosave_now(app);
}

bool app_autosave_now(App* app) {
    char err[256] = "";
    if (!app->autosave_path[0] || !scene_save_file(&app->scene, &app->view, app->autosave_path, err, sizeof err)) {
        app_set_status(app, TR("Autossalvamento falhou: %s"), err[0] ? err : TR("pasta de configuração indisponível"));
        return false;
    }
    app->autosave_serial = app->edit_serial;
    return true;
}

void app_apply_scale(App* app) {
    app->ui_scale = app->dpi_scale * app->prefs.resolution_scale;
    ui_setup_style(app);
    icons_set_scale(app->ui_scale);
    app->scale_changed = false;
}

void app_recover_autosave(App* app) {
    FILE* f = app->autosave_path[0] ? tl_fopen(app->autosave_path, "rb") : NULL;
    if (!f) {
        app_set_status(app, TR("Nenhum autossalvamento encontrado"));
        return;
    }
    fclose(f);
    if (app_recover_file(app, app->autosave_path)) app_set_status(app, TR("Autossalvamento recuperado"));
}

bool app_recover_file(App* app, const char* path) {
    if (!app_open_path(app, path)) return false;
    // Like Blender's Recover > Auto Save: the scene comes back untitled and unsaved.
    app->filepath[0] = '\0';
    app->modified = true;
    app_update_title(app);
    app_set_status(app, TR("Cena recuperada: salve com um nome"));
    return true;
}

void app_select_linked(App* app, bool pick, bool deselect) {
    if (pick && app_edit_multi(app)) { // L: the object under the mouse
        ImGuiIO* io = igGetIO_Nil();
        int at = app_edit_object_at(app, io->MousePos.x, io->MousePos.y);
        if (at >= 0) app_edit_set_active(app, at);
    }
    if (!pick) EDIT_EACH_RETURN(app, true, app_select_linked(app, pick, deselect));
    Mesh* m = app_edit_mesh(app);
    if (!m || app->edit_object < 0) return;
    uint32_t n;
    if (pick) {
        ImGuiIO* io = igGetIO_Nil();
        int e = edit_pick(&app->view, &app->scene.objects[app->edit_object], m, app->select_mode, io->MousePos.x, io->MousePos.y);
        if (e < 0) return;
        n = mesh_select_linked_pick(m, app->select_mode, (uint32_t)e, deselect, true);
    } else {
        n = mesh_select_linked(m, true);
    }
    mesh_hide_deselect(m);
    if (n) undo_push(app, deselect ? N_("Desmarcar ligados") : N_("Selecionar ligados"));
}

bool app_realtime_stats(App* app, struct RtStats* st) {
    for (int i = 0; i < TL_MAX_VIEW3D; i++)
        if (app->area3d[i].used && app->area3d[i].vpr.rt) {
            rt_view_stats(app->area3d[i].vpr.rt, st);
            return true;
        }
    return false;
}

void app_realtime_vol_stats(App* app, int* volumes, int* froxels, bool* fog, bool* dof, bool* mb) {
    for (int i = 0; i < TL_MAX_VIEW3D; i++)
        if (app->area3d[i].used && app->area3d[i].vpr.rt) {
            rt_view_vol_stats(app->area3d[i].vpr.rt, volumes, froxels, fog, dof, mb);
            return;
        }
    rt_view_vol_stats(NULL, volumes, froxels, fog, dof, mb);
}
