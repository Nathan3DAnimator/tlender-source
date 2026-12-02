// The Edit Mode tools of a mesh with their gizmos (see app_meshtool.h). Gizmo sizes follow Blender's gizmo groups:
// the normal handle is a circle of 100 / 12 px drawn 100 px out along the normal, the free handle a ring of 36 px,
// the extrude "+" buttons 0.15 gizmo units wide one gizmo unit out, the spin dial 2.3 gizmo units with its buttons at
// +-45 degrees around the gap (Preferences > Viewport > Gizmo Size is the gizmo unit).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "app_hs.h"
#include "app_meshtool.h"
#include "edit_toolbar.h"
#include "i18n.h"
#include "icons.h"
#include "app_mrcut.h"
#include "mesh_ops.h"
#include "xform.h"

#define MT_COL(r, g, b, a) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))

MeshToolState* app_mts(App* app) {
    if (!app->mts) {
        MeshToolState* s = calloc(1, sizeof *s);
        if (!s) return NULL;
        s->spin_steps = 12;
        s->spin_axes = 4; // Z, as Blender
        s->smooth_repeat = 1;
        s->polybuild_quads = true;
        s->pb_kind = POLYBUILD_NONE;
        app->mts = s;
    }
    return app->mts;
}

void app_mts_free(App* app) {
    app_mrcut_free(app);
    free(app->mts);
    app->mts = NULL;
}

bool app_mesh_tool_active(App* app) { return app->mesh_tool > MTOOL_NONE && app->mesh_tool < MTOOL_COUNT && app_edit_mesh(app); }

void app_mesh_tool_set(App* app, int tool) {
    MeshToolState* s = app_mts(app);
    app->mesh_tool = tool > MTOOL_NONE && tool < MTOOL_COUNT ? tool : MTOOL_NONE;
    int e = app->mesh_tool ? edit_toolbar_find_tool(app->mesh_tool) : -1; // its toolbar slot shows it from now on
    if (s && e >= 0) s->slot_pick[edit_toolbar_entry(e)->slot] = e + 1;
    if (s) s->pb_kind = POLYBUILD_NONE, s->bisect_drag = false;
    app_hs_hover_clear(app);
    app_mrcut_reset(app);
}

// ---------------------------------------------------------------------------
// Gizmo layout
// ---------------------------------------------------------------------------

static mat4 obj_mat(App* app) {
    Object* o = app_mode_object(app);
    return o ? object_matrix(o) : mat4_identity();
}
static mat4 obj_inv(App* app) {
    mat4 inv = mat4_identity();
    mat4_inverse(obj_mat(app), &inv);
    return inv;
}

static const uint32_t AXIS_COL[3] = { MT_COL(255, 51, 82, 255), MT_COL(139, 220, 0, 255), MT_COL(40, 144, 255, 255) };
#define GIZMO_PRIMARY MT_COL(245, 241, 77, 255) // Blender's default theme: Gizmo Primary

// A world direction from the center as a screen offset of `px` pixels (zero when it points at the viewer).
static void screen_dir(App* app, vec3 c, vec3 dir, float cx, float cy, float px, float* x, float* y) {
    float ex, ey;
    vec3 tip = v3_add(c, v3_scale(dir, view3d_pixel_size(&app->view, c) * 50.0f));
    *x = cx;
    *y = cy;
    if (!view3d_project(&app->view, tip, &ex, &ey)) return;
    float dx = ex - cx, dy = ey - cy, l = hypotf(dx, dy);
    if (l < 1e-3f) return;
    *x = cx + dx / l * px * fminf(1.0f, l / 50.0f);
    *y = cy + dy / l * px * fminf(1.0f, l / 50.0f);
}

bool app_mtool_layout(App* app, MeshToolLayout* L, float mx, float my) {
    memset(L, 0, sizeof *L);
    L->hot = MTP_NONE;
    if (!app_mesh_tool_active(app)) return false;
    const MeshToolInfo* ti = mesh_tool_info(app->mesh_tool);
    MeshToolState* s = app_mts(app);
    View3D* v = &app->view;
    float sc = app->ui_scale, gz = app->prefs.gizmo_size * sc;
    L->kind = ti->gizmo;
    if (ti->gizmo == MTG_NONE || ti->gizmo == MTG_EDGERING || ti->gizmo == MTG_ELEMENT || !s) return false;
    if (ti->gizmo == MTG_SPIN) {
        L->center = app->scene.cursor;
    } else if (!app_transform_pivot(app, &L->center)) {
        return false; // nothing selected: no gizmo (as Blender)
    }
    if (!view3d_project(v, L->center, &L->cx, &L->cy)) return false;
    XformCtx c = app_xform_ctx(app);
    vec3 nax[3];
    xform_axes(&c, ORIENT_NORMAL, nax);
    switch (ti->gizmo) {
    case MTG_HANDLE_NORMAL:
        L->on[MTP_HANDLE] = true;
        screen_dir(app, L->center, nax[2], L->cx, L->cy, 100.0f * sc, &L->x[MTP_HANDLE], &L->y[MTP_HANDLE]);
        L->r[MTP_HANDLE] = 100.0f / 12.0f * sc;
        L->col[MTP_HANDLE] = GIZMO_PRIMARY;
        break;
    case MTG_HANDLE_FREE:
        L->on[MTP_HANDLE] = true;
        L->x[MTP_HANDLE] = L->cx;
        L->y[MTP_HANDLE] = L->cy;
        L->r[MTP_HANDLE] = 36.0f * sc;
        L->col[MTP_HANDLE] = GIZMO_PRIMARY;
        break;
    case MTG_EXTRUDE: {
        vec3 oax[3];
        xform_axes(&c, app->scene.orientation, oax);
        for (int i = 0; i < 4; i++) {
            int p = MTP_PLUS + i;
            L->on[p] = s->extrude_axis == 1 ? i < 3 : i == 3;
            if (!L->on[p]) continue;
            screen_dir(app, L->center, i == 3 ? nax[2] : oax[i], L->cx, L->cy, gz, &L->x[p], &L->y[p]);
            L->r[p] = 0.15f * gz;
            L->col[p] = i == 3 ? GIZMO_PRIMARY : AXIS_COL[i];
        }
        break;
    }
    case MTG_SPIN: {
        vec3 oax[3];
        xform_axes(&c, app->scene.orientation, oax);
        L->spin_r = 2.3f * gz * view3d_pixel_size(v, L->center);
        for (int i = 0; i < 3; i++) {
            if (!(s->spin_axes & (1 << i))) continue;
            vec3 axis = v3_norm(oax[i]), u = v3_norm(oax[(i + 2) % 3]); // the gap faces the axis after next
            vec3 w = v3_cross(axis, u);
            L->spin_axis[i] = axis;
            L->spin_u[i] = u;
            L->spin_v[i] = w;
            for (int j = 0; j < 2; j++) { // the buttons at +-45 degrees from u, on the ring
                float a = (j ? -0.5f : 0.5f) * (TL_PI * 0.5f);
                vec3 pt = v3_add(L->center, v3_scale(v3_add(v3_scale(u, cosf(a)), v3_scale(w, sinf(a))), L->spin_r));
                int p = MTP_SPIN + i * 2 + j;
                if (!view3d_project(v, pt, &L->x[p], &L->y[p])) continue;
                L->on[p] = true;
                L->r[p] = 0.15f * gz;
                L->col[p] = AXIS_COL[i];
            }
        }
        break;
    }
    case MTG_SHEAR: {
        float d = 1.1f * gz;
        static const float ox[4] = { 1, 0, -1, 0 }, oy[4] = { 0, -1, 0, 1 };
        for (int k = 0; k < 4; k++) {
            int p = MTP_SHEAR + k;
            L->on[p] = true;
            L->x[p] = L->cx + ox[k] * d;
            L->y[p] = L->cy + oy[k] * d;
            L->r[p] = 0.24f * gz; // half length of the bar
            L->col[p] = MT_COL(255, 255, 255, 140);
            L->bar_dx[k] = fabsf(oy[k]); // right / left bars are vertical, top / bottom horizontal
            L->bar_dy[k] = fabsf(ox[k]);
        }
        break;
    }
    default: break;
    }
    // the part under the mouse: buttons by their circle (the free ring by its outline band too), bars by distance
    float best = 1e30f;
    for (int p = 0; p < MTP_COUNT; p++) {
        if (!L->on[p]) continue;
        float dx = mx - L->x[p], dy = my - L->y[p], d;
        if (p >= MTP_SHEAR) {
            int k = p - MTP_SHEAR;
            float along = dx * L->bar_dx[k] + dy * L->bar_dy[k], across = dx * L->bar_dy[k] - dy * L->bar_dx[k];
            d = fabsf(along) <= L->r[p] + 4.0f * sc && fabsf(across) <= 7.0f * sc ? fabsf(across) : 1e30f;
        } else {
            float dist = hypotf(dx, dy);
            d = dist <= L->r[p] + 3.0f * sc ? dist : 1e30f;
        }
        if (d < best) best = d, L->hot = p;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Running the tools
// ---------------------------------------------------------------------------

static bool vxf_begin(App* app, int op, float slide_dx, float slide_dy) {
    Mesh* m = app_edit_mesh(app);
    MeshToolState* s = app_mts(app);
    vec3 pivot;
    if (!m || !s || !app_transform_pivot(app, &pivot)) {
        app_set_status(app, "%s", TR("Selecione algo para a operação"));
        return false;
    }
    mat4 inv = obj_inv(app);
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = op;
    static const int kinds[] = { [HSOP_SMOOTH] = VXF_SMOOTH, [HSOP_RANDOMIZE] = VXF_RANDOMIZE,
                                 [HSOP_PUSH_PULL] = VXF_PUSH_PULL, [HSOP_TO_SPHERE] = VXF_TO_SPHERE, [HSOP_SHEAR] = VXF_SHEAR };
    vert_xform_params_default(&c.p.vxf, kinds[op]);
    c.p.vxf.value = 0.0f;
    c.p.vxf.repeat = s->smooth_repeat;
    c.p.vxf.uniform = s->rand_uniform;
    c.p.vxf.normal = s->rand_normal;
    c.p.vxf.seed = (uint32_t)s->rand_seed;
    c.p.vxf.center = mat4_mul_point(inv, pivot);
    if (!app_hs_modal_begin_with(app, HSM_VXF, &c, true)) return false;
    HsState* h = app->hs;
    h->slide_dx = slide_dx;
    h->slide_dy = slide_dy;
    return true;
}

// Shear bar k (right, top, left, bottom): the bar follows the mouse along its length; the points at its distance from
// the center move by the same amount (value = move / distance).
static bool shear_begin(App* app, const MeshToolLayout* L, int k) {
    View3D* v = &app->view;
    mat4 inv = obj_inv(app);
    vec3 dir_move = (k == 0 || k == 2) ? v->up : v->right;   // along the bar
    vec3 dir_dist = (k == 0 || k == 2) ? v->right : v->up;   // across: where the bar is
    float dpx = hypotf(L->x[MTP_SHEAR + k] - L->cx, L->y[MTP_SHEAR + k] - L->cy);
    if (dpx < 1.0f) return false;
    float sdx = 0.0f, sdy = 0.0f; // value per pixel of mouse move
    if (k == 0) sdy = -1.0f / dpx;      // right bar: up on screen (y down) moves the right side up
    else if (k == 2) sdy = 1.0f / dpx;  // left bar
    else if (k == 1) sdx = 1.0f / dpx;  // top bar: right moves the top right
    else sdx = -1.0f / dpx;             // bottom bar
    if (!vxf_begin(app, HSOP_SHEAR, sdx, sdy)) return false;
    HsState* h = app->hs;
    // the distance along the view direction, measured in the mesh: scaled so a world unit stays a world unit
    vec3 yl = mat4_mul_dir(inv, dir_dist);
    float l2 = v3_dot(yl, yl);
    h->call.p.vxf.shear_y = l2 > 0.0f ? v3_scale(yl, 1.0f / l2) : yl;
    vec3 xl = mat4_mul_dir(inv, dir_move);
    h->call.p.vxf.shear_x = xl;
    return true;
}

static bool spin_begin(App* app, const MeshToolLayout* L, int part) {
    MeshToolState* s = app_mts(app);
    int i = (part - MTP_SPIN) / 2, j = (part - MTP_SPIN) % 2;
    mat4 inv = obj_inv(app);
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_SPIN;
    c.p.spin.steps = s->spin_steps;
    c.p.spin.angle = 0.0f;
    c.p.spin.center = mat4_mul_point(inv, app->scene.cursor);
    vec3 axis = j == 0 ? v3_scale(L->spin_axis[i], -1.0f) : L->spin_axis[i]; // Blender: the first button negated
    c.p.spin.axis = v3_norm(mat4_mul_dir(inv, axis));
    return app_hs_modal_begin_with(app, HSM_SPIN, &c, true);
}

static void grab_release(App* app, const char* label, bool keep_on_cancel) {
    app_transform_begin(app, MODAL_GRAB, label);
    if (app->view.modal == MODAL_NONE) return;
    app->xform_push_on_cancel = keep_on_cancel;
    app->xform_release_confirm = true;
}

void app_mtool_rip_edge(App* app, float mx, float my, bool release_confirm) {
    Mesh* m = app_edit_mesh(app);
    if (!m || app->view.modal != MODAL_NONE) return;
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    mat4 inv = obj_inv(app);
    if (!mesh_rip_edge(m, mat4_mul_point(inv, ro), mat4_mul_dir(inv, rd))) {
        app_set_status(app, "%s", TR("Selecione vértices com arestas para estender"));
        return;
    }
    app_transform_begin(app, MODAL_GRAB, N_("Estender vértices"));
    app->xform_push_on_cancel = true;
    app->xform_release_confirm = release_confirm;
}

// The point under the mouse at the depth of `ref` (world), on the plane facing the view.
static vec3 mouse_point(App* app, float mx, float my, vec3 ref) {
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    vec3 n = app->view.forward;
    float den = v3_dot(rd, n);
    if (fabsf(den) < 1e-8f) return ref;
    float t = v3_dot(v3_sub(ref, ro), n) / den;
    return v3_add(ro, v3_scale(rd, t));
}

void app_mtool_extrude_to_cursor(App* app, float mx, float my) {
    Mesh* m = app_edit_mesh(app);
    if (!m || app->view.modal != MODAL_NONE) return;
    mat4 inv = obj_inv(app);
    vec3 med;
    if (!app_edit_median(app, &med)) { // nothing selected: a vertex at the mouse (at the 3D cursor's depth)
        vec3 p = mat4_mul_point(inv, mouse_point(app, mx, my, app->scene.cursor));
        uint32_t nv = mesh_add_vert(m, p);
        for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = i == nv;
        mesh_rebuild(m);
        undo_push(app, N_("Extrudar até o cursor"));
        return;
    }
    vec3 target = mat4_mul_point(inv, mouse_point(app, mx, my, mat4_mul_point(obj_mat(app), med)));
    vec3 n;
    if (mesh_extrude_mode(m, app->select_mode, &n) == EXTRUDE_NONE) {
        app_set_status(app, "%s", TR("Selecione vértices, arestas ou faces para extrudar"));
        return;
    }
    vec3 d = v3_sub(target, med);
    for (uint32_t i = 0; i < m->vert_count; i++)
        if (m->vsel[i]) m->co[i] = v3_add(m->co[i], d);
    mesh_rebuild(m);
    undo_push(app, N_("Extrudar até o cursor"));
}

// Poly Build press: Shift deletes what is under the mouse, Ctrl makes a face / vertex there (then moves the new
// vertex), else the vertex moves, the edge is extruded and moved, the face moves.
static void polybuild_press(App* app, float mx, float my) {
    Mesh* m = app_edit_mesh(app);
    MeshToolState* s = app_mts(app);
    ImGuiIO* io = igGetIO_Nil();
    if (!m || !s) return;
    uint32_t idx = 0;
    int kind = app_hs_pick_element(app, mx, my, &idx);
    mat4 M = obj_mat(app), inv = obj_inv(app);
    if (io->KeyShift) {
        if (kind == POLYBUILD_VERT || kind == POLYBUILD_FACE) {
            if (mesh_polybuild_delete_at(m, kind, idx)) undo_push(app, N_("Poly Build: apagar"));
        }
        return;
    }
    if (io->KeyCtrl) {
        vec3 ref = app->scene.cursor;
        if (kind == POLYBUILD_VERT) ref = mat4_mul_point(M, m->co[idx]);
        else if (kind == POLYBUILD_EDGE) {
            const uint32_t* e = idx < m->edge_count ? m->edges[idx] : m->loose[idx - m->edge_count];
            ref = mat4_mul_point(M, v3_scale(v3_add(m->co[e[0]], m->co[e[1]]), 0.5f));
        }
        vec3 p = mat4_mul_point(inv, mouse_point(app, mx, my, ref));
        mesh_polybuild_face_at(m, kind == POLYBUILD_FACE ? POLYBUILD_NONE : kind, idx, p, s->polybuild_quads);
        grab_release(app, N_("Poly Build: face no cursor"), true);
        return;
    }
    if (kind == POLYBUILD_NONE) return;
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = false;
    if (kind == POLYBUILD_VERT) {
        m->vsel[idx] = true;
        m->overlay_dirty = true;
        grab_release(app, N_("Mover"), false);
    } else if (kind == POLYBUILD_EDGE) {
        const uint32_t* e = idx < m->edge_count ? m->edges[idx] : m->loose[idx - m->edge_count];
        m->vsel[e[0]] = m->vsel[e[1]] = true;
        vec3 n;
        mesh_extrude_mode(m, SELECT_EDGE, &n);
        grab_release(app, N_("Poly Build: extrudar"), true);
    } else {
        for (uint32_t i = 0; i < m->face_size[idx]; i++) m->vsel[m->loops[m->face_start[idx] + i]] = true;
        m->overlay_dirty = true;
        grab_release(app, N_("Mover"), false);
    }
}

// A press on the active tool's gizmo part.
static bool gizmo_press(App* app, const MeshToolLayout* L, int part, float mx, float my) {
    HsState* h = app_hs(app);
    if (!h) return false;
    switch (app->mesh_tool) {
    case MTOOL_EXTRUDE: app_extrude_axis(app, part - MTP_PLUS); app->xform_release_confirm = app->view.modal != MODAL_NONE; break;
    case MTOOL_EXTRUDE_NORMALS:
    case MTOOL_EXTRUDE_INDIV:
        app_hs_simple(app, app->mesh_tool == MTOOL_EXTRUDE_NORMALS ? HSOP_EXTRUDE_NORMALS : HSOP_EXTRUDE_INDIV);
        h->release_confirm = h->modal != HSM_NONE;
        break;
    case MTOOL_INSET:
        app_hs_modal_begin(app, HSM_INSET);
        h->release_confirm = h->modal != HSM_NONE;
        break;
    case MTOOL_BEVEL:
        h->bevel.vertices = false;
        app_hs_modal_begin(app, HSM_BEVEL);
        h->release_confirm = h->modal != HSM_NONE;
        break;
    case MTOOL_SHRINK:
        app_hs_modal_begin(app, HSM_SHRINK);
        h->release_confirm = h->modal != HSM_NONE;
        break;
    case MTOOL_EDGE_SLIDE:
    case MTOOL_VERT_SLIDE:
        if (app_hs_slide_begin(app, mx, my, app->mesh_tool == MTOOL_VERT_SLIDE)) h->release_confirm = true;
        break;
    case MTOOL_SMOOTH: vxf_begin(app, HSOP_SMOOTH, 0.0f, 0.0f); break;
    case MTOOL_RANDOMIZE: vxf_begin(app, HSOP_RANDOMIZE, 0.0f, 0.0f); break;
    case MTOOL_PUSH_PULL: vxf_begin(app, HSOP_PUSH_PULL, 0.0f, 0.0f); break;
    case MTOOL_SHEAR: shear_begin(app, L, part - MTP_SHEAR); break;
    case MTOOL_SPIN: spin_begin(app, L, part); break;
    case MTOOL_RIP_REGION:
        app_hs_rip(app, mx, my);
        if (app->view.modal != MODAL_NONE) app->xform_release_confirm = true;
        break;
    case MTOOL_RIP_EDGE: app_mtool_rip_edge(app, mx, my, true); break;
    case MTOOL_CONNECT:
    case MTOOL_SMART_EXTRUDE: return app_mrcut_gizmo_press(app, app->mesh_tool, mx, my);
    case MTOOL_PRESS_PULL: app_hs_press_pull(app, true); break;
    case MTOOL_REBEVEL: app_hs_rebevel_begin(app, true); break;
    case MTOOL_TWIST:
    case MTOOL_TAPER: app_mtool_deform_begin(app, app->mesh_tool == MTOOL_TWIST, true); break;
    default: return false;
    }
    return true;
}

bool app_mtool_input(App* app, float mx, float my, bool hover, bool pressed) {
    MeshToolState* s = app_mts(app);
    if (!s) return false;
    if (s->fo_drag) { // the linear falloff: drawn from its start to its end until the button is released
        s->fo_x1 = mx;
        s->fo_y1 = my;
        if (igIsMouseDown_Nil(ImGuiMouseButton_Left)) return true;
        s->fo_drag = false;
        vec3 pivot;
        if (hypotf(s->fo_x1 - s->fo_x0, s->fo_y1 - s->fo_y0) < 4.0f || !app_transform_pivot(app, &pivot)) return true;
        s->falloff.start = mouse_point(app, s->fo_x0, s->fo_y0, pivot);
        s->falloff.end = mouse_point(app, s->fo_x1, s->fo_y1, pivot);
        s->falloff.type = FALLOFF_LINEAR;
        app_set_status(app, "%s", TR("Falloff linear pronto: Mover (G), Rotacionar (R) e Escalar (S) agem em degradê"));
        return true;
    }
    if (s->bisect_drag) { // the Bisect line: drawn until the button is released
        s->bx1 = mx;
        s->by1 = my;
        if (igIsMouseDown_Nil(ImGuiMouseButton_Left)) return true;
        s->bisect_drag = false;
        Mesh* m = app_edit_mesh(app);
        vec3 pivot;
        if (!m || hypotf(s->bx1 - s->bx0, s->by1 - s->by0) < 4.0f || !app_transform_pivot(app, &pivot)) return true;
        mat4 inv = obj_inv(app);
        vec3 p0 = mat4_mul_point(inv, mouse_point(app, s->bx0, s->by0, pivot));
        vec3 p1 = mat4_mul_point(inv, mouse_point(app, s->bx1, s->by1, pivot));
        vec3 view = v3_norm(mat4_mul_dir(inv, app->view.forward));
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_BISECT;
        c.p.bisect.co = p0;
        c.p.bisect.no = v3_norm(v3_cross(v3_sub(p1, p0), view));
        c.p.bisect.threshold = 0.0001f;
        app_hs_run(app, &c);
        return true;
    }
    if (!app_mesh_tool_active(app)) return false;
    int tool = app->mesh_tool;
    // MR-C: Multi-Cut, Close Hole, Stitch and Target Weld take their clicks themselves (pressed: already handled)
    if (tool == MTOOL_MULTICUT || tool == MTOOL_CLOSE_HOLE || tool == MTOOL_STITCH || tool == MTOOL_TARGET_WELD)
        return pressed ? false : app_mrcut_input(app, mx, my, hover);
    // hover: the ring of the Loop Cut, the element of Poly Build
    if (hover && !pressed) {
        if (tool == MTOOL_LOOPCUT) app_hs_loopcut_hover(app, mx, my);
        if (tool == MTOOL_POLYBUILD && (mx != s->pb_mx || my != s->pb_my)) {
            s->pb_kind = app_hs_pick_element(app, mx, my, &s->pb_idx);
            s->pb_mx = mx;
            s->pb_my = my;
        }
    }
    if (!pressed || !hover) return false;
    switch (tool) {
    case MTOOL_LOOPCUT: return app_hs_tool_press(app, HSM_LOOPCUT, mx, my, true);
    case MTOOL_KNIFE: return app_hs_tool_press(app, HSM_KNIFE, mx, my, false);
    case MTOOL_EXTRUDE_CURSOR: app_mtool_extrude_to_cursor(app, mx, my); return true;
    case MTOOL_POLYBUILD: polybuild_press(app, mx, my); return true;
    default: break;
    }
    if (!app_mtool_layout(app, &s->lay, mx, my) || s->lay.hot == MTP_NONE) return false;
    return gizmo_press(app, &s->lay, s->lay.hot, mx, my);
}

bool app_mtool_drag(App* app, float x0, float y0) {
    MeshToolState* s = app_mts(app);
    if (!s || !app_mesh_tool_active(app)) return false;
    switch (app->mesh_tool) {
    case MTOOL_TO_SPHERE: return vxf_begin(app, HSOP_TO_SPHERE, 0.0f, 0.0f);
    case MTOOL_FALLOFF_LINEAR:
        s->fo_drag = true;
        s->fo_x0 = s->fo_x1 = x0;
        s->fo_y0 = s->fo_y1 = y0;
        return true;
    case MTOOL_BISECT:
        s->bisect_drag = true;
        s->bx0 = s->bx1 = x0;
        s->by0 = s->by1 = y0;
        return true;
    case MTOOL_OFFSET_LOOP: {
        Mesh* m = app_edit_mesh(app);
        if (!m || !mesh_selected_edge_count(m)) {
            app_set_status(app, "%s", TR("Selecione arestas"));
            return true;
        }
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_OFFSET_LOOP;
        c.p.offset.factor = 0.01f;
        c.p.offset.cap = s->offset_cap;
        // a rail's length on screen: an edge leaving a selected edge's end that is not selected
        float rail = 100.0f * app->ui_scale;
        mat4 M = obj_mat(app);
        for (uint32_t e = 0; e < m->edge_count; e++) {
            uint32_t a = m->edges[e][0], b = m->edges[e][1];
            if (m->vsel[a] == m->vsel[b]) continue;
            float ax, ay, bx, by;
            if (view3d_project(&app->view, mat4_mul_point(M, m->co[a]), &ax, &ay) &&
                view3d_project(&app->view, mat4_mul_point(M, m->co[b]), &bx, &by)) {
                rail = fmaxf(hypotf(bx - ax, by - ay), 4.0f);
                break;
            }
        }
        if (!app_hs_modal_begin_with(app, HSM_OFFSET_LOOP, &c, true)) return true;
        app->hs->rail_px = rail;
        app->hs->start_mx = x0;
        app->hs->start_my = y0;
        return true;
    }
    default: return false;
    }
}

// ---------------------------------------------------------------------------
// MR-D: falloffs (radial, linear; Twist and Taper) and the click action center
// ---------------------------------------------------------------------------

const XformFalloff* app_mtool_falloff(App* app) {
    MeshToolState* s = app->mts;
    if (!s || app->mode != MODE_EDIT || !app_edit_mesh(app)) return NULL;
    s->fo_eff = s->falloff;
    if (app->mesh_tool == MTOOL_TWIST || app->mesh_tool == MTOOL_TAPER) s->fo_eff.type = FALLOFF_LINEAR;
    return s->fo_eff.type != FALLOFF_NONE ? &s->fo_eff : NULL;
}

bool app_mtool_click_center(App* app, vec3* co, vec3 axes[3]) {
    MeshToolState* s = app->mts;
    if (!s || !s->click_ok || app->mode != MODE_EDIT || s->click_object != app->edit_object) return false;
    *co = s->click_co;
    for (int i = 0; i < 3; i++) axes[i] = s->click_axes[i];
    return true;
}

void app_mtool_toggle_falloff(App* app) {
    MeshToolState* s = app_mts(app);
    if (!s) return;
    if (s->falloff.radius <= 0.0f) s->falloff.radius = 1.0f; // Blender's proportional size
    s->falloff.type = s->falloff.type == FALLOFF_RADIAL ? FALLOFF_NONE : FALLOFF_RADIAL;
    app_set_status(app, "%s", s->falloff.type == FALLOFF_RADIAL ? TR("Falloff radial ligado (a roda muda o tamanho durante a transformação)")
                                                               : TR("Falloff desligado"));
}

bool app_mtool_falloff_wheel(App* app, float wheel) {
    MeshToolState* s = app->mts;
    const XformFalloff* f = app_mtool_falloff(app);
    if (!s || !f || f->type != FALLOFF_RADIAL || app->view.modal == MODAL_NONE || wheel == 0.0f) return false;
    s->falloff.radius = clampf(s->falloff.radius * powf(1.1f, wheel > 0.0f ? 1.0f : -1.0f), 1e-4f, 1e5f);
    // the weights again: back to the start, then begin over with the new size (the update applies the move again)
    XformCtx c = app_xform_ctx(app);
    ModalMode mode = app->xform.mode;
    xform_restore(&app->xform, &c);
    xform_begin(&app->xform, &c, mode);
    return true;
}

bool app_mtool_falloff_fit(App* app) {
    MeshToolState* s = app_mts(app);
    Mesh* m = app_edit_mesh(app);
    Object* o = app_mode_object(app);
    if (!s || !m || !o) return false;
    mat4 M = object_matrix(o);
    vec3 mn = v3(1e30f, 1e30f, 1e30f), mx = v3(-1e30f, -1e30f, -1e30f);
    bool any = false;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (!m->vsel[v]) continue;
        vec3 p = mat4_mul_point(M, m->co[v]);
        mn = v3(fminf(mn.x, p.x), fminf(mn.y, p.y), fminf(mn.z, p.z));
        mx = v3(fmaxf(mx.x, p.x), fmaxf(mx.y, p.y), fmaxf(mx.z, p.z));
        any = true;
    }
    if (!any) return false;
    vec3 size = v3_sub(mx, mn), c = v3_scale(v3_add(mn, mx), 0.5f);
    int k = size.x >= size.y && size.x >= size.z ? 0 : (size.y >= size.z ? 1 : 2);
    if (v3_get(size, k) < 1e-6f) return false;
    s->falloff.start = c;
    s->falloff.end = c;
    v3_set(&s->falloff.start, k, v3_get(mn, k));
    v3_set(&s->falloff.end, k, v3_get(mx, k));
    return true;
}

bool app_mtool_deform_begin(App* app, bool twist, bool release_confirm) {
    MeshToolState* s = app_mts(app);
    if (!s || !app_edit_mesh(app)) return false;
    vec3 d = v3_sub(s->falloff.end, s->falloff.start);
    if (v3_dot(d, d) < 1e-12f && !app_mtool_falloff_fit(app)) {
        app_set_status(app, "%s", TR("Selecione algo para a operação"));
        return false;
    }
    int tool = app->mesh_tool;
    app->mesh_tool = twist ? MTOOL_TWIST : MTOOL_TAPER; // the transform takes the linear falloff
    app_transform_begin(app, twist ? MODAL_ROTATE : MODAL_SCALE, twist ? N_("Twist (torcer)") : N_("Taper (afunilar)"));
    View3D* v = &app->view;
    if (v->modal == MODAL_NONE) {
        app->mesh_tool = tool;
        return false;
    }
    vec3 ax = v3_norm(v3_sub(s->falloff.end, s->falloff.start));
    if (twist) { // about the falloff's axis
        v->custom_axis = ax;
        v->custom_axis_name = N_("falloff");
        v->axis = AXIS_CUSTOM;
    } else { // across it: the plane of the two other axes of the one nearest the falloff
        int k = fabsf(ax.x) >= fabsf(ax.y) && fabsf(ax.x) >= fabsf(ax.z) ? 0 : (fabsf(ax.y) >= fabsf(ax.z) ? 1 : 2);
        view3d_modal_toggle_plane(v, k);
    }
    if (tool != MTOOL_TWIST && tool != MTOOL_TAPER) app->mesh_tool = tool; // from a menu: the falloff only now
    app->xform_release_confirm = release_confirm;
    ImGuiIO* io = igGetIO_Nil();
    app_transform_update(app, io->MousePos.x, io->MousePos.y, false);
    return true;
}

bool app_mtool_click_input(App* app, float mx, float my) {
    if (app->scene.pivot_point != PIVOT_CLICK || app->mode != MODE_EDIT) return false;
    ImGuiIO* io = igGetIO_Nil();
    if (!io->KeyCtrl || !io->KeyShift || !igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) return false;
    MeshToolState* s = app_mts(app);
    Mesh* m = app_edit_mesh(app);
    Object* o = app_mode_object(app);
    if (!s || !m || !o) return false;
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    if (!xform_click_center(m, object_matrix(o), ro, rd, &s->click_co, s->click_axes)) {
        app_set_status(app, "%s", TR("Clique em cima da malha para pôr o centro da ação"));
        return true;
    }
    s->click_ok = true;
    s->click_object = app->edit_object;
    app_set_status(app, "%s", TR("Centro da ação: a próxima transformação gira e escala em torno deste ponto, nos eixos dele"));
    return true;
}
