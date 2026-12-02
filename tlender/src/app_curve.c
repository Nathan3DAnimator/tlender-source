// Curves in the app: adding them, Edit Mode (selection, the editing operators with their undo steps, Ctrl+right click,
// the Ctrl+T tilt and Alt+S radius modals) and Convert. The operations themselves are in curve_edit.c.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "curve_edit.h"

static float pick_radius(const App* app) { return 12.0f * (app->ui_scale > 0.0f ? app->ui_scale : 1.0f); }

static mat4 edit_model(App* app) { return object_matrix(&app->scene.objects[app->edit_object]); }

// After an edit: the evaluated mesh follows (scene_evaluate) and one undo step.
static void curve_done(App* app, const char* label) {
    app_evaluate(app);
    undo_push(app, label);
}

void app_add_curve(App* app, int prim) {
    Scene* s = &app->scene;
    Curve* ec = app_edit_curve(app);
    if (ec) { // Edit Mode: the primitive's splines join the edited curve at the 3D cursor, selected (Blender's)
        Curve tmp;
        curve_reset(&tmp);
        curve_build_primitive(&tmp, prim);
        mat4 inv;
        if (!mat4_inverse(edit_model(app), &inv)) inv = mat4_identity();
        mat4 xf = mat4_mul(inv, mat4_translate(s->cursor));
        curve_select_all(ec, 1);
        for (int k = 0; k < tmp.spline_count; k++) {
            CurveSpline* sp = curve_add_spline(ec, tmp.splines[k].type);
            if (!sp) break;
            CurvePoint* keep = sp->pts;
            *sp = tmp.splines[k];
            sp->pts = keep;
            sp->count = sp->cap = 0;
            for (int i = 0; i < tmp.splines[k].count; i++) {
                CurvePoint p = tmp.splines[k].pts[i];
                p.co = mat4_mul_point(xf, p.co);
                p.h1 = mat4_mul_point(xf, p.h1);
                p.h2 = mat4_mul_point(xf, p.h2);
                spline_insert_point(sp, sp->count, &p);
            }
        }
        ec->active_spline = ec->spline_count - 1;
        curve_changed(ec);
        curve_free(&tmp);
        curve_done(app, N_("Adicionar curva"));
        return;
    }
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    if (scene_add_curve(s, prim, s->cursor) < 0) {
        app_set_status(app, TR("Memória insuficiente para o objeto"));
        return;
    }
    undo_push(app, N_("Adicionar curva"));
}

bool app_curve_click(App* app, float mx, float my, bool extend) {
    Curve* cu = app_edit_curve(app);
    if (!cu) return false;
    curve_click_select(cu, edit_model(app), &app->view, app->curve_handles, mx, my, pick_radius(app), extend);
    return true;
}

bool app_curve_box(App* app, float x0, float y0, float x1, float y1, int op) {
    Curve* cu = app_edit_curve(app);
    if (!cu) return false;
    curve_box_select(cu, edit_model(app), &app->view, app->curve_handles, x0, y0, x1, y1, op);
    return true;
}

// Move / Rotate / Scale tools: dragging from a point selects it (if needed) and transforms.
bool app_curve_tool_pick(App* app, float x, float y) {
    Curve* cu = app_edit_curve(app);
    if (!cu) return false;
    int s = 0, i = 0, part = 0;
    if (!curve_pick(cu, edit_model(app), &app->view, app->curve_handles, x, y, pick_radius(app), &s, &i, &part)) return false;
    const CurvePoint* p = &cu->splines[s].pts[i];
    uint8_t bit = part == CURVE_PART_H1 ? CURVE_SEL_H1 : (part == CURVE_PART_H2 ? CURVE_SEL_H2 : CURVE_SEL_KNOT);
    if (!(p->sel & bit)) curve_click_select(cu, edit_model(app), &app->view, app->curve_handles, x, y, pick_radius(app), false);
    return true;
}

void app_curve_select_all(App* app, int action) {
    EDIT_EACH_RETURN(app, false, app_curve_select_all(app, action));
    Curve* cu = app_edit_curve(app);
    if (cu) curve_select_all(cu, action);
}

bool app_curve_selection_bounds(App* app, vec3* bmin, vec3* bmax) {
    Curve* cu = app_edit_curve(app);
    if (!cu) return false;
    mat4 model = edit_model(app);
    bool any = false;
    for (int s = 0; s < cu->spline_count; s++)
        for (int i = 0; i < cu->splines[s].count; i++) {
            const CurvePoint* p = &cu->splines[s].pts[i];
            if (!curve_point_selected(p)) continue;
            vec3 w = mat4_mul_point(model, p->co);
            *bmin = v3_min(*bmin, w);
            *bmax = v3_max(*bmax, w);
            any = true;
        }
    return any;
}

void app_curve_select_linked(App* app, bool pick, float mx, float my, bool deselect) {
    if (pick && app_edit_multi(app) && app_edit_object_at(app, mx, my) >= 0) app_edit_set_active(app, app_edit_object_at(app, mx, my));
    if (!pick) EDIT_EACH_RETURN(app, true, app_curve_select_linked(app, pick, mx, my, deselect));
    Curve* cu = app_edit_curve(app);
    if (!cu) return;
    if (pick) curve_select_linked_pick(cu, edit_model(app), &app->view, app->curve_handles, mx, my, pick_radius(app), deselect);
    else curve_select_linked(cu);
}

static void grab_after(App* app, const char* label) {
    app_evaluate(app);
    app_transform_begin(app, MODAL_GRAB, label);
    app->xform_push_on_cancel = true;
}

void app_curve_extrude(App* app) {
    if (!app_edit_curve(app) || app->view.modal != MODAL_NONE) return;
    int made = 0;
    EDIT_EACH(app, true) { // every curve in Edit Mode, then one move
        Curve* cu = app_edit_curve(app);
        if (cu) made += curve_extrude(cu);
    }
    if (made == 0) {
        app_set_status(app, TR("Selecione pontos para extrudar"));
        return;
    }
    grab_after(app, N_("Extrudar"));
}

void app_curve_duplicate(App* app) {
    if (!app_edit_curve(app) || app->view.modal != MODAL_NONE) return;
    int made = 0;
    EDIT_EACH(app, true) {
        Curve* cu = app_edit_curve(app);
        if (cu) made += curve_duplicate(cu);
    }
    if (made == 0) {
        app_set_status(app, TR("Selecione pontos para duplicar"));
        return;
    }
    grab_after(app, N_("Duplicar"));
}

// Ctrl+right click: a point under the mouse, at the depth of the selected end point (or of the 3D cursor).
void app_curve_add_vertex(App* app, float mx, float my) {
    Curve* cu = app_edit_curve(app);
    if (!cu) return;
    mat4 model = edit_model(app), inv;
    if (!mat4_inverse(model, &inv)) return;
    vec3 ref = app->scene.cursor;
    for (int s = 0; s < cu->spline_count; s++) {
        const CurveSpline* sp = &cu->splines[s];
        if (sp->count == 0 || sp->cyclic) continue;
        if (curve_point_selected(&sp->pts[sp->count - 1])) ref = mat4_mul_point(model, sp->pts[sp->count - 1].co);
        else if (curve_point_selected(&sp->pts[0])) ref = mat4_mul_point(model, sp->pts[0].co);
    }
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    vec3 f = app->view.forward;
    float den = v3_dot(rd, f);
    float t = fabsf(den) > 1e-8f ? v3_dot(v3_sub(ref, ro), f) / den : 0.0f;
    vec3 at = mat4_mul_point(inv, v3_add(ro, v3_scale(rd, t)));
    if (curve_add_vertex(cu, at)) curve_done(app, N_("Adicionar ponto"));
}

void app_curve_set_handle(App* app, int type) {
    EDIT_EACH_RETURN(app, true, app_curve_set_handle(app, type));
    Curve* cu = app_edit_curve(app);
    if (cu && curve_set_handle_type(cu, type)) curve_done(app, N_("Tipo de alça"));
}

void app_curve_toggle_cyclic(App* app) {
    EDIT_EACH_RETURN(app, true, app_curve_toggle_cyclic(app));
    Curve* cu = app_edit_curve(app);
    if (cu && curve_toggle_cyclic(cu)) curve_done(app, N_("Alternar cíclica"));
}

void app_curve_make_segment(App* app) {
    EDIT_EACH_RETURN(app, true, app_curve_make_segment(app));
    Curve* cu = app_edit_curve(app);
    if (!cu) return;
    const char* err = NULL;
    if (curve_make_segment(cu, &err)) curve_done(app, N_("Fazer segmento"));
    else if (err) app_set_status(app, "%s", TR(err));
}

void app_curve_subdivide(App* app, int cuts) {
    EDIT_EACH_RETURN(app, true, app_curve_subdivide(app, cuts));
    Curve* cu = app_edit_curve(app);
    if (!cu) return;
    if (curve_subdivide(cu, cuts)) curve_done(app, N_("Subdividir"));
    else app_set_status(app, TR("Selecione pontos vizinhos para subdividir"));
}

void app_curve_delete(App* app, int mode) {
    EDIT_EACH_RETURN(app, true, app_curve_delete(app, mode));
    Curve* cu = app_edit_curve(app);
    if (cu && curve_delete(cu, mode)) curve_done(app, mode == CURVE_DELETE_SEGMENTS ? N_("Excluir segmentos") : N_("Excluir vértices"));
}

void app_curve_switch_direction(App* app) {
    EDIT_EACH_RETURN(app, true, app_curve_switch_direction(app));
    Curve* cu = app_edit_curve(app);
    if (cu && curve_switch_direction(cu)) curve_done(app, N_("Inverter direção"));
}

void app_curve_set_type(App* app, int type) {
    EDIT_EACH_RETURN(app, true, app_curve_set_type(app, type));
    Curve* cu = app_edit_curve(app);
    if (!cu) return;
    if (curve_set_spline_type(cu, type)) curve_done(app, N_("Tipo de spline"));
    else app_set_status(app, TR("Nada para converter (NURBS para Bézier precisa de 6 pontos ou mais)"));
}

void app_curve_smooth(App* app) {
    EDIT_EACH_RETURN(app, true, app_curve_smooth(app));
    Curve* cu = app_edit_curve(app);
    if (cu && curve_smooth(cu)) curve_done(app, N_("Suavizar"));
}

// --- Ctrl+T (tilt) and Alt+S (radius): the mouse turns about / moves from the selection's center on screen -----

void app_curve_modal_begin(App* app, int kind, float mx, float my) {
    Curve* cu = app_edit_curve(app);
    if (!cu || app->view.modal != MODAL_NONE || app->curve_modal) return;
    if (curve_selected_count(cu) == 0) {
        app_set_status(app, TR("Selecione pontos"));
        return;
    }
    int n = curve_point_count(cu);
    free(app->curve_modal_saved);
    app->curve_modal_saved = malloc(sizeof(float) * (size_t)(n ? n : 1));
    if (!app->curve_modal_saved) return;
    curve_save_values(cu, kind == 2, app->curve_modal_saved);
    app->curve_modal_count = n;
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f), c;
    app_curve_selection_bounds(app, &lo, &hi);
    c = v3_scale(v3_add(lo, hi), 0.5f);
    if (!view3d_project(&app->view, c, &app->curve_modal_cx, &app->curve_modal_cy)) {
        app->curve_modal_cx = app->view.x + app->view.w * 0.5f;
        app->curve_modal_cy = app->view.y + app->view.h * 0.5f;
    }
    app->curve_modal_x = mx;
    app->curve_modal_y = my;
    app->curve_modal = kind;
}

// end: 0 running, 1 confirm, -1 cancel
void app_curve_modal_update(App* app, float mx, float my, bool snap, int end) {
    Curve* cu = app_edit_curve(app);
    if (!cu || curve_point_count(cu) != app->curve_modal_count) {
        app->curve_modal = 0;
        return;
    }
    float cx = app->curve_modal_cx, cy = app->curve_modal_cy;
    if (app->curve_modal == 1) { // tilt: the angle swept about the center (Blender's TFM_TILT)
        float a0 = atan2f(app->curve_modal_y - cy, app->curve_modal_x - cx), a1 = atan2f(my - cy, mx - cx);
        float d = a0 - a1;
        while (d > TL_PI) d -= 2.0f * TL_PI;
        while (d < -TL_PI) d += 2.0f * TL_PI;
        if (snap) d = roundf(d / TL_DEG2RAD(5.0f)) * TL_DEG2RAD(5.0f);
        curve_apply_tilt(cu, app->curve_modal_saved, end < 0 ? 0.0f : d);
        snprintf(app->view.header, sizeof app->view.header, TR("Inclinação: %.1f°"), TL_RAD2DEG(d));
    } else { // radius: the distance to the center over the starting one (Blender's shrink/fatten)
        float d0 = sqrtf((app->curve_modal_x - cx) * (app->curve_modal_x - cx) + (app->curve_modal_y - cy) * (app->curve_modal_y - cy));
        float d1 = sqrtf((mx - cx) * (mx - cx) + (my - cy) * (my - cy));
        float f = d0 > 1.0f ? d1 / d0 : 1.0f;
        if (snap) f = roundf(f * 10.0f) / 10.0f;
        curve_apply_radius(cu, app->curve_modal_saved, end < 0 ? 1.0f : f);
        snprintf(app->view.header, sizeof app->view.header, TR("Raio: %.3f"), f);
    }
    app_evaluate(app);
    if (end) {
        int kind = app->curve_modal;
        app->curve_modal = 0;
        app->view.header[0] = '\0';
        free(app->curve_modal_saved);
        app->curve_modal_saved = NULL;
        if (end > 0) undo_push(app, kind == 1 ? N_("Inclinação") : N_("Raio"));
    }
}

// --- Object > Convert ---------------------------------------------------------------------------------------------

void app_convert(App* app, bool to_mesh) {
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    int n = to_mesh ? scene_convert_curves_to_mesh(&app->scene) : scene_convert_meshes_to_curve(&app->scene);
    if (!n) {
        app_set_status(app, "%s", to_mesh ? TR("Selecione curvas para converter") :
                                            TR("Nada para converter: a malha precisa de arestas soltas ou de borda"));
        return;
    }
    app_evaluate(app);
    undo_push(app, to_mesh ? N_("Converter em malha") : N_("Converter em curva"));
}
