// Sculpt Mode in the app: the session, the strokes, the gestures, the modals and the operations (app_sculpt.h).
#include "app_sculpt.h"
#include "sculpt_layers.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "mesh_undo.h"
#include "platform.h"
#include "tasks.h"

SculptApp* app_sculpt(App* app) {
    if (!app->sculpt) {
        app->sculpt = calloc(1, sizeof *app->sculpt);
        if (app->sculpt) {
            app->sculpt->object = -1;
            app->sculpt->filter = SFILTER_INFLATE;
        }
    }
    return app->sculpt;
}

SculptSettings* app_sculpt_settings(App* app) { return sculpt_settings_get(&app->scene); }

static Mesh* sculpt_mesh(App* app) {
    Object* o = app_mode_object(app);
    if (!o || app->mode != MODE_SCULPT || o->type != OBJ_MESH || o->mesh < 0) return NULL;
    return &app->scene.meshes[o->mesh];
}

SculptSession* app_sculpt_session(App* app) {
    SculptApp* sa = app->sculpt;
    Mesh* m = sculpt_mesh(app);
    if (!sa || !sa->ss || !m || sa->object != app->edit_object) return NULL;
    sa->ss->m = m; // the scene's mesh array may have moved (the mesh's own arrays did not)
    return sa->ss;
}

int app_sculpt_mesh_index(App* app) {
    SculptApp* sa = app->sculpt;
    if (!sa || !sa->ss || sa->object < 0 || sa->object >= app->scene.object_count) return -1;
    return app->scene.objects[sa->object].mesh;
}

static float object_scale(const Object* o) {
    mat4 m = object_matrix(o);
    float d = fabsf(mat4_det3(m));
    return d > 1e-12f ? cbrtf(d) : 1.0f;
}

static bool sculpt_view_of(App* app, SculptView* sv) {
    Object* o = app_mode_object(app);
    if (!o) return false;
    const View3D* v = &app->view;
    sv->obj = object_matrix(o);
    if (!mat4_inverse(sv->obj, &sv->obj_inv)) sv->obj_inv = mat4_identity();
    sv->viewproj = v->viewproj;
    sv->eye = v->eye;
    sv->view_dir = v3_norm(v->forward);
    sv->ortho = v->ortho;
    sv->vx = v->x;
    sv->vy = v->y;
    sv->vw = v->w;
    sv->vh = v->h;
    return v->w > 0.0f && v->h > 0.0f;
}

// The mesh-space ray under a pixel and the visible surface it hits
static bool pick(SculptSession* ss, const SculptView* sv, float x, float y, vec3* loc, vec3* nrm, uint32_t* tri) {
    vec3 ro, rd;
    sculpt_view_ray(sv, x, y, &ro, &rd);
    vec3 rom = mat4_mul_point(sv->obj_inv, ro), rdm = v3_norm(mat4_mul_dir(sv->obj_inv, rd));
    uint32_t t = 0;
    return sculpt_raycast(ss, rom, rdm, loc, nrm, tri ? tri : &t, false) >= 0.0f;
}

// The mesh-space point under a pixel on the plane through p facing the view (drag brushes)
static vec3 plane_point(const SculptView* sv, float x, float y, vec3 p) {
    vec3 ro, rd;
    sculpt_view_ray(sv, x, y, &ro, &rd);
    vec3 rom = mat4_mul_point(sv->obj_inv, ro), rdm = v3_norm(mat4_mul_dir(sv->obj_inv, rd));
    vec3 n = v3_norm(mat4_mul_dir(sv->obj_inv, sv->view_dir));
    float den = v3_dot(rdm, n);
    if (fabsf(den) < 1e-8f) return p;
    float t = v3_dot(v3_sub(p, rom), n) / den;
    return v3_add(rom, v3_scale(rdm, t));
}

static vec3 view_dir_at(const SculptView* sv, vec3 p_mesh) {
    if (sv->ortho) return v3_norm(mat4_mul_dir(sv->obj_inv, sv->view_dir));
    vec3 eye = mat4_mul_point(sv->obj_inv, sv->eye);
    vec3 d = v3_sub(p_mesh, eye);
    return v3_len(d) > 1e-12f ? v3_norm(d) : v3_norm(mat4_mul_dir(sv->obj_inv, sv->view_dir));
}

// The brush radius in mesh units at a mesh-space point
static float brush_radius(App* app, const SculptBrush* b, const SculptView* sv, vec3 p) {
    Object* o = app_mode_object(app);
    if (b->size_scene) return b->unprojected / (o ? object_scale(o) : 1.0f);
    return b->radius * app->ui_scale * sculpt_view_pixel_size(sv, p);
}

static float brush_radius_px(App* app, const SculptBrush* b, const SculptView* sv, vec3 p) {
    if (!b->size_scene) return b->radius * app->ui_scale;
    float ps = sculpt_view_pixel_size(sv, p);
    return ps > 1e-12f ? brush_radius(app, b, sv, p) / ps : b->radius * app->ui_scale;
}

static bool brush_drag(int t) {
    return t == SB_GRAB || t == SB_SNAKE_HOOK || t == SB_THUMB || t == SB_NUDGE || t == SB_ELASTIC_DEFORM || t == SB_POSE ||
           t == SB_BOUNDARY || t == SB_ROTATE || t == SB_TOPOLOGY || t == SB_CLOTH;
}

// --- The session ---

void app_sculpt_enter(App* app) {
    SculptApp* sa = app_sculpt(app);
    Mesh* m = sculpt_mesh(app);
    if (!sa || !m) return;
    if (sa->ss) app_sculpt_exit(app);
    double t0 = tl_time_seconds();
    sculpt_data_get(m);
    // the mesh's order follows the tree (coherent memory); not with shape keys or levels (their data follow the order)
    bool reorder = !m->sk && !(m->sd && m->sd->mr);
    sa->ss = sculpt_session_create(m, app->edit_object, reorder);
    sa->object = app->edit_object;
    sa->phase = SCP_NONE;
    sa->hover_hit = false;
    SculptSettings* set = app_sculpt_settings(app);
    if (sa->ss && set && set->dyntopo) {
        char err[256];
        if (!sculpt_dyntopo_enable(sa->ss, err, sizeof err)) {
            set->dyntopo = false;
            app_set_status(app, "%s", err);
        }
    }
    sa->enter_ms = (tl_time_seconds() - t0) * 1000.0;
    if (!sa->ss) app_set_status(app, "%s", TR("Memória insuficiente para o Modo Sculpt"));
}

static void end_phase(App* app, bool confirm);

void app_sculpt_exit(App* app) {
    SculptApp* sa = app->sculpt;
    if (!sa) return;
    if (sa->phase != SCP_NONE) end_phase(app, true);
    if (sa->ss) {
        if (sa->object >= 0 && sa->object < app->scene.object_count && app->scene.objects[sa->object].mesh >= 0)
            sa->ss->m = &app->scene.meshes[app->scene.objects[sa->object].mesh];
        sculpt_session_sync_mesh(sa->ss);
        sculpt_session_free(sa->ss);
    }
    sa->ss = NULL;
    sa->object = -1;
    sa->hover_hit = false;
}

// A new topology (remesh, multires, a trim): the session again from the mesh
static void rebuild_session(App* app) {
    SculptApp* sa = app->sculpt;
    Mesh* m = sculpt_mesh(app);
    if (!sa || !m) return;
    if (sa->ss) sculpt_session_free(sa->ss);
    sa->ss = sculpt_session_create(m, app->edit_object, false);
    sa->object = app->edit_object;
    sa->hover_hit = false;
}

void app_sculpt_after_undo(App* app, int bits, const uint8_t* co_chunks, uint32_t chunk_verts) {
    SculptApp* sa = app->sculpt;
    if (!sa) return;
    if (sa->phase != SCP_NONE) {
        if (sa->st.active && sa->ss) sculpt_stroke_end(sa->ss, &sa->st);
        if (sa->expand_on && sa->ss) sculpt_expand_end(sa->ss, &sa->expand, false);
        sa->expand_on = false;
        sa->phase = SCP_NONE;
    }
    Mesh* m = sculpt_mesh(app);
    if (!m) { // the step is out of Sculpt Mode
        if (sa->ss) sculpt_session_free(sa->ss);
        sa->ss = NULL;
        sa->object = -1;
        return;
    }
    if (!sa->ss || sa->object != app->edit_object) {
        if (sa->ss) sculpt_session_free(sa->ss);
        sa->ss = sculpt_session_create(m, app->edit_object, false);
        sa->object = app->edit_object;
        return;
    }
    if (bits <= 0) return;
    SculptSession* ss = sa->ss;
    ss->m = m;
    SculptSettings* set = app_sculpt_settings(app);
    bool tris = true;
    for (uint32_t f = 0; f < m->face_count && tris; f++) tris = m->face_size[f] == 3;
    if (ss->dyntopo && !tris) { // the step from before dyntopo: back to the faces it had
        if (set) set->dyntopo = false;
        rebuild_session(app);
        return;
    }
    // positions only: the leaves of the changed blocks; mask, face sets, hiding or topology: everything
    bool only_co = (bits & ~(MESH_SNAP_POSITIONS | MESH_SNAP_SHADING)) == 0;
    sculpt_session_restored(ss, only_co ? co_chunks : NULL, chunk_verts ? chunk_verts : 1);
    ss->serial++;
}

// --- Strokes ---

static void begin_stroke(App* app, SculptApp* sa, const SculptView* sv, vec3 loc, vec3 nrm, float x, float y) {
    SculptSettings* set = app_sculpt_settings(app);
    sculpt_stroke_begin(sa->ss, &sa->st, set, sa->type == SB_SMOOTH && sa->smooth ? set->tool : sa->type, sa->invert,
                        sa->smooth);
    sa->phase = SCP_STROKE;
    sa->sx = sa->last_x = x;
    sa->sy = sa->last_y = y;
    sa->dist = 0.0f;
    sa->last_loc = sa->anchor_loc = loc;
    sa->last_nrm = sa->anchor_nrm = nrm;
    sa->last_time = tl_time_seconds();
    sa->stroke_ms = 0.0;
    sa->stroke_dabs = 0;
    (void)sv;
}

// One dab at a mesh-space point, with the brush radius at that point (or a given one)
static void dab(App* app, SculptApp* sa, const SculptView* sv, vec3 loc, vec3 nrm, vec3 delta, float angle, float radius) {
    SculptSettings* set = app_sculpt_settings(app);
    SculptSession* ss = sa->ss;
    const SculptBrush* b = &sa->st.b;
    SculptDab d;
    memset(&d, 0, sizeof d);
    d.location = loc;
    d.normal = v3_len(nrm) > 1e-12f ? v3_norm(nrm) : v3(0, 0, 1);
    d.radius = radius > 0.0f ? radius : brush_radius(app, b, sv, loc);
    if (b->pressure_size) d.radius *= fmaxf(sa->pressure, 0.05f);
    d.pressure = sa->pressure;
    d.delta = delta;
    d.view_dir = view_dir_at(sv, loc);
    d.pixel_size = sculpt_view_pixel_size(sv, loc);
    d.angle = angle;
    Object* o = app_mode_object(app);
    d.detail = set->dyntopo && ss->dyntopo ? sculpt_detail_size(set, &d, o ? object_scale(o) : 1.0f) : 0.0f;
    double t0 = tl_time_seconds();
    sculpt_stroke_dab(ss, &sa->st, set, &d);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    sa->dab_ms = ms;
    sa->stroke_ms += ms;
    sa->stroke_dabs++;
    sa->last_loc = loc;
    sa->last_nrm = d.normal;
    sa->last_radius = d.radius;
}

// Anchored and Drag Dot strokes: the stroke's originals back before the next dab
static void restore_originals(SculptSession* ss, const SculptStrokeState* st) {
    if (ss->dyntopo || !ss->orig_co) return;
    float* mask = sculpt_mask(ss->m);
    for (int i = 0; i < ss->node_count; i++) {
        SculptNode* n = &ss->nodes[i];
        if (n->child >= 0 || n->stroke != st->id) continue;
        for (uint32_t k = 0; k < n->vert_count; k++) {
            uint32_t v = n->verts[k];
            ss->m->co[v] = ss->orig_co[v];
            if (mask && ss->orig_mask) mask[v] = ss->orig_mask[v];
            if (ss->layer) ss->layer[v] = 0.0f;
        }
        n->flags |= SNF_REDRAW | SNF_NORMALS | SNF_BOUNDS;
    }
    sculpt_update(ss);
}

static void stroke_step(App* app, SculptApp* sa, const SculptView* sv, float mx, float my) {
    SculptSession* ss = sa->ss;
    const SculptBrush* b = &sa->st.b;
    // the stabilizer: the stroke lags behind the mouse by its radius, smoothed by its factor
    float x = mx, y = my;
    if (b->stabilize) {
        float dx = mx - sa->sx, dy = my - sa->sy, l = sqrtf(dx * dx + dy * dy), r = b->stab_radius * app->ui_scale;
        if (l > r) {
            float k = (l - r) / l * (1.0f - 0.9f * b->stab_factor);
            sa->sx += dx * k;
            sa->sy += dy * k;
        }
        x = sa->sx;
        y = sa->sy;
    } else {
        sa->sx = x;
        sa->sy = y;
    }
    int stroke = b->stroke;
    if (brush_drag(sa->st.type)) { // the grabbed point follows the mouse at its depth
        float dx = x - sa->last_x, dy = y - sa->last_y;
        if (dx * dx + dy * dy < 0.25f) return;
        vec3 p = plane_point(sv, x, y, sa->last_loc);
        float angle = 0.0f;
        if (sa->st.type == SB_ROTATE) {
            float cx = sa->press_x, cy = sa->press_y; // the angle about the start point on the screen
            sculpt_view_project(sv, mat4_mul_point(sv->obj, sa->anchor_loc), &cx, &cy);
            float a0 = atan2f(sa->press_y - cy, sa->press_x - cx), a1 = atan2f(y - cy, x - cx);
            angle = (fabsf(sa->press_x - cx) + fabsf(sa->press_y - cy) < 4.0f) ? (x - sa->press_x) * 0.01f : a1 - a0;
            p = sa->anchor_loc;
        }
        dab(app, sa, sv, p, sa->last_nrm, v3_sub(p, sa->last_loc), angle, sa->st.dabs ? sa->last_radius : 0.0f);
        sa->last_x = x;
        sa->last_y = y;
        return;
    }
    if (stroke == SSTROKE_ANCHORED) { // the first point, sized by the distance to it
        float dx = x - sa->press_x, dy = y - sa->press_y, l = sqrtf(dx * dx + dy * dy);
        if (fabsf(l - sa->dist) < 0.5f) return;
        sa->dist = l;
        restore_originals(ss, &sa->st);
        float ps = sculpt_view_pixel_size(sv, sa->anchor_loc);
        if (l > 1.0f) dab(app, sa, sv, sa->anchor_loc, sa->anchor_nrm, v3(0, 0, 0), 0.0f, l * ps);
        return;
    }
    if (stroke == SSTROKE_LINE) return; // the dabs go on release
    vec3 loc, nrm;
    if (stroke == SSTROKE_DRAG_DOT) { // one dab that follows the mouse
        if (fabsf(x - sa->last_x) + fabsf(y - sa->last_y) < 0.5f) return;
        restore_originals(ss, &sa->st);
        if (pick(ss, sv, x, y, &loc, &nrm, NULL)) dab(app, sa, sv, loc, nrm, v3(0, 0, 0), 0.0f, 0.0f);
        sa->last_x = x;
        sa->last_y = y;
        return;
    }
    if (stroke == SSTROKE_DOTS || stroke == SSTROKE_AIRBRUSH) {
        double now = tl_time_seconds();
        bool moved = fabsf(x - sa->last_x) + fabsf(y - sa->last_y) >= 0.5f;
        bool timed = stroke == SSTROKE_AIRBRUSH && now - sa->last_time >= fmaxf(b->rate, 0.0001f);
        if (!moved && !timed) return;
        if (pick(ss, sv, x, y, &loc, &nrm, NULL)) dab(app, sa, sv, loc, nrm, v3(0, 0, 0), 0.0f, 0.0f);
        sa->last_time = now;
        sa->last_x = x;
        sa->last_y = y;
        return;
    }
    // Space: a dab every spacing% of the diameter along the path
    float dx = x - sa->last_x, dy = y - sa->last_y, l = sqrtf(dx * dx + dy * dy);
    if (l < 1e-3f) return;
    float rpx = brush_radius_px(app, b, sv, sa->last_loc);
    if (b->pressure_size) rpx *= fmaxf(sa->pressure, 0.05f);
    float step = fmaxf(b->spacing / 100.0f * 2.0f * rpx, 1.0f);
    float t = 0.0f;
    int guard = 0;
    while (l - t >= step - sa->dist && guard++ < 4096) {
        t += step - sa->dist;
        sa->dist = 0.0f;
        float px = sa->last_x + dx * (t / l), py = sa->last_y + dy * (t / l);
        if (pick(ss, sv, px, py, &loc, &nrm, NULL)) dab(app, sa, sv, loc, nrm, v3(0, 0, 0), 0.0f, 0.0f);
    }
    sa->dist += l - t;
    sa->last_x = x;
    sa->last_y = y;
}

static const char* gesture_label(int g) {
    static const char* names[SGT_COUNT] = { N_("Máscara em caixa"),   N_("Máscara em laço"), N_("Ocultar em caixa"),
                                            N_("Ocultar em laço"),    N_("Face set em caixa"), N_("Face set em laço"),
                                            N_("Recorte em caixa"),   N_("Recorte em laço"), N_("Projeção em linha") };
    return g >= 0 && g < SGT_COUNT ? names[g] : "";
}

static void finish_gesture(App* app, SculptApp* sa, bool ctrl) {
    SculptView sv;
    if (!sculpt_view_of(app, &sv) || !sa->ss) return;
    SculptSettings* set = app_sculpt_settings(app);
    uint32_t changed = 0;
    int g = sa->gesture;
    if (g == SGT_LINE_PROJECT) {
        if (sa->npts >= 2) changed = sculpt_line_project(sa->ss, &sv, sa->pts[0][0], sa->pts[0][1], sa->pts[sa->npts - 1][0], sa->pts[sa->npts - 1][1]);
    } else {
        bool box = g == SGT_BOX_MASK || g == SGT_BOX_HIDE || g == SGT_BOX_FSET || g == SGT_BOX_TRIM;
        float poly[4][2];
        const float(*pts)[2] = (const float(*)[2])sa->pts;
        int n = sa->npts;
        if (box) {
            if (sa->npts < 2) return;
            float x0 = sa->pts[0][0], y0 = sa->pts[0][1], x1 = sa->pts[sa->npts - 1][0], y1 = sa->pts[sa->npts - 1][1];
            if (fabsf(x1 - x0) < 2.0f || fabsf(y1 - y0) < 2.0f) return;
            poly[0][0] = x0, poly[0][1] = y0, poly[1][0] = x1, poly[1][1] = y0;
            poly[2][0] = x1, poly[2][1] = y1, poly[3][0] = x0, poly[3][1] = y1;
            pts = (const float(*)[2])poly;
            n = 4;
        }
        int op = SGEST_MASK;
        if (g == SGT_BOX_MASK || g == SGT_LASSO_MASK) op = ctrl ? SGEST_UNMASK : SGEST_MASK;
        else if (g == SGT_BOX_HIDE || g == SGT_LASSO_HIDE) op = ctrl ? SGEST_SHOW : SGEST_HIDE;
        else if (g == SGT_BOX_FSET || g == SGT_LASSO_FSET) op = SGEST_FSET;
        else op = SGEST_TRIM;
        changed = sculpt_gesture_apply(sa->ss, &sv, pts, n, op, set, false);
    }
    if (changed) {
        sa->ss->serial++;
        undo_push(app, gesture_label(g));
    }
}

static void end_phase(App* app, bool confirm) {
    SculptApp* sa = app->sculpt;
    SculptSettings* set = app_sculpt_settings(app);
    SculptSession* ss = app_sculpt_session(app);
    int phase = sa->phase;
    sa->phase = SCP_NONE;
    switch (phase) {
    case SCP_STROKE:
        if (ss && sa->st.b.stroke == SSTROKE_LINE && confirm && !brush_drag(sa->st.type)) { // the line's dabs
            SculptView sv;
            if (sculpt_view_of(app, &sv)) {
                float dx = sa->sx - sa->press_x, dy = sa->sy - sa->press_y, l = sqrtf(dx * dx + dy * dy);
                float step = fmaxf(sa->st.b.spacing / 100.0f * 2.0f * brush_radius_px(app, &sa->st.b, &sv, sa->anchor_loc), 1.0f);
                for (float t = 0.0f; t <= l + 1e-3f; t += step) {
                    vec3 loc, nrm;
                    float px = sa->press_x + (l > 0 ? dx * t / l : 0), py = sa->press_y + (l > 0 ? dy * t / l : 0);
                    if (pick(ss, &sv, px, py, &loc, &nrm, NULL)) dab(app, sa, &sv, loc, nrm, v3(0, 0, 0), 0.0f, 0.0f);
                }
            }
        }
        if (ss) {
            int dabs = sa->st.dabs;
            int type = sa->st.type;
            sculpt_stroke_end(ss, &sa->st);
            if (dabs) undo_push(app, sculpt_brush_name(type));
        }
        break;
    case SCP_GESTURE:
        if (confirm) finish_gesture(app, sa, igGetIO_Nil()->KeyCtrl);
        sa->npts = 0;
        break;
    case SCP_RADIUS:
    case SCP_STRENGTH:
        if (!confirm && set) {
            SculptBrush* b = &set->brush[set->tool];
            if (phase == SCP_RADIUS) b->radius = sa->modal_start;
            else b->strength = sa->modal_start;
        }
        break;
    case SCP_VOXEL:
        if (!confirm) {
            Mesh* m = sculpt_mesh(app);
            if (m && m->sd) m->sd->voxel_size = sa->modal_start;
        }
        break;
    case SCP_DETAIL:
        if (!confirm && set) {
            if (set->detail_type == SDET_RELATIVE) set->detail_px = sa->modal_start;
            else if (set->detail_type == SDET_BRUSH) set->detail_percent = sa->modal_start;
            else set->detail_resolution = sa->modal_start;
        }
        break;
    case SCP_FILTER:
        if (ss) {
            if (!confirm) {
                Object* o = app_mode_object(app);
                sculpt_filter_apply(ss, &sa->st, sa->filter, 0.0f, set->filter_axes, set->filter_space,
                                    o ? object_matrix(o) : mat4_identity(), 1);
            }
            sculpt_stroke_end(ss, &sa->st);
            if (confirm) undo_push(app, sculpt_filter_name(sa->filter));
        }
        break;
    case SCP_EXPAND:
        if (ss && sa->expand_on) {
            sculpt_expand_end(ss, &sa->expand, confirm);
            sa->expand_on = false;
            ss->serial++;
            if (confirm) undo_push(app, sa->expand.target == SEXPAND_FSET ? N_("Expandir face set") : N_("Expandir máscara"));
        }
        break;
    default: break;
    }
}

bool app_sculpt_busy(App* app) { return app->sculpt && app->sculpt->phase != SCP_NONE; }

bool app_sculpt_reshaping(App* app) {
    int p = app->sculpt ? app->sculpt->phase : SCP_NONE;
    return p == SCP_STROKE || p == SCP_FILTER || p == SCP_EXPAND;
}

void app_sculpt_press(App* app, float mx, float my) {
    SculptApp* sa = app_sculpt(app);
    SculptSession* ss = app_sculpt_session(app);
    SculptSettings* set = app_sculpt_settings(app);
    if (!sa || !ss || !set) return;
    ImGuiIO* io = igGetIO_Nil();
    sa->press_x = mx;
    sa->press_y = my;
    if (sa->tool_kind == STK_GESTURE) {
        sa->phase = SCP_GESTURE;
        sa->npts = 0;
        if (sa->pts_cap < 2) {
            float(*p)[2] = realloc(sa->pts, sizeof *p * 256);
            if (!p) return;
            sa->pts = p;
            sa->pts_cap = 256;
        }
        sa->pts[0][0] = sa->pts[1][0] = mx;
        sa->pts[0][1] = sa->pts[1][1] = my;
        sa->npts = 2;
        return;
    }
    if (sa->tool_kind == STK_FILTER) {
        app_sculpt_filter_begin(app, sa->filter, mx, my);
        return;
    }
    sa->type = set->tool;
    sa->invert = io->KeyCtrl;
    sa->smooth = io->KeyShift && set->tool != SB_SMOOTH && set->tool != SB_MASK;
    if (sa->smooth) sa->type = SB_SMOOTH;
    float p = platform_pen_pressure();
    sa->pressure = p >= 0.0f ? p : 1.0f;
    sa->phase = SCP_WAIT;
    app_sculpt_update(app, mx, my); // the first dab right away when over the mesh
}

void app_sculpt_update(App* app, float mx, float my) {
    SculptApp* sa = app->sculpt;
    if (!sa || sa->phase == SCP_NONE) return;
    SculptSession* ss = app_sculpt_session(app);
    SculptSettings* set = app_sculpt_settings(app);
    ImGuiIO* io = igGetIO_Nil();
    bool down = igIsMouseDown_Nil(ImGuiMouseButton_Left);
    if (!ss || !set) {
        sa->phase = SCP_NONE;
        return;
    }
    SculptView sv;
    if (!sculpt_view_of(app, &sv)) return;
    float sc = app->ui_scale > 0.0f ? app->ui_scale : 1.0f;
    switch (sa->phase) {
    case SCP_WAIT:
    case SCP_STROKE: {
        float p = platform_pen_pressure();
        sa->pressure = p >= 0.0f ? p : 1.0f;
        if (sa->phase == SCP_WAIT) {
            vec3 loc, nrm;
            if (down && pick(ss, &sv, mx, my, &loc, &nrm, NULL)) {
                begin_stroke(app, sa, &sv, loc, nrm, mx, my);
                bool later = !brush_drag(sa->st.type) && (sa->st.b.stroke == SSTROKE_ANCHORED || sa->st.b.stroke == SSTROKE_LINE);
                if (!later) dab(app, sa, &sv, loc, nrm, v3(0, 0, 0), 0.0f, 0.0f);
                sa->press_x = mx;
                sa->press_y = my;
            } else if (!down) {
                sa->phase = SCP_NONE;
            }
            return;
        }
        if (!down) {
            end_phase(app, true);
            return;
        }
        stroke_step(app, sa, &sv, mx, my);
        return;
    }
    case SCP_GESTURE: {
        bool box = sa->gesture == SGT_BOX_MASK || sa->gesture == SGT_BOX_HIDE || sa->gesture == SGT_BOX_FSET ||
                   sa->gesture == SGT_BOX_TRIM || sa->gesture == SGT_LINE_PROJECT;
        if (box) {
            sa->pts[1][0] = mx;
            sa->pts[1][1] = my;
        } else {
            float dx = mx - sa->pts[sa->npts - 1][0], dy = my - sa->pts[sa->npts - 1][1];
            if (dx * dx + dy * dy > 9.0f * sc * sc) {
                if (sa->npts + 1 > sa->pts_cap) {
                    float(*np)[2] = realloc(sa->pts, sizeof *np * (size_t)sa->pts_cap * 2);
                    if (np) {
                        sa->pts = np;
                        sa->pts_cap *= 2;
                    }
                }
                if (sa->npts < sa->pts_cap) {
                    sa->pts[sa->npts][0] = mx;
                    sa->pts[sa->npts][1] = my;
                    sa->npts++;
                }
            }
        }
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) end_phase(app, false);
        else if (!down) end_phase(app, true);
        return;
    }
    case SCP_RADIUS:
    case SCP_STRENGTH:
    case SCP_VOXEL:
    case SCP_DETAIL: {
        float dx = mx - sa->modal_cx, dy = my - sa->modal_cy, l = sqrtf(dx * dx + dy * dy);
        SculptBrush* b = &set->brush[set->tool];
        if (sa->phase == SCP_RADIUS) {
            b->radius = fminf(fmaxf(l / sc, 1.0f), 2000.0f);
        } else if (sa->phase == SCP_STRENGTH) {
            float r = b->radius * sc;
            b->strength = fminf(fmaxf(l / (r > 1.0f ? r : 1.0f), 0.0f), 1.0f);
        } else if (sa->phase == SCP_VOXEL) {
            Mesh* m = sculpt_mesh(app);
            if (m && m->sd) m->sd->voxel_size = fmaxf(sa->modal_start * expf((mx - sa->modal_x) * 0.01f / sc), 1e-4f);
        } else {
            float k = expf((mx - sa->modal_x) * 0.01f / sc);
            if (set->detail_type == SDET_RELATIVE) set->detail_px = fminf(fmaxf(sa->modal_start * k, 0.5f), 40.0f);
            else if (set->detail_type == SDET_BRUSH) set->detail_percent = fminf(fmaxf(sa->modal_start * k, 0.5f), 100.0f);
            else set->detail_resolution = fminf(fmaxf(sa->modal_start * k, 0.01f), 10000.0f);
        }
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsKeyPressed_Bool(ImGuiKey_Enter, false) ||
            igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false))
            end_phase(app, true);
        else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false))
            end_phase(app, false);
        return;
    }
    case SCP_FILTER: {
        float strength = (mx - sa->modal_x) / (100.0f * sc) * set->filter_strength;
        if (fabsf(strength - sa->filter_strength) > 1e-5f) {
            sa->filter_strength = strength;
            Object* o = app_mode_object(app);
            sculpt_filter_apply(ss, &sa->st, sa->filter, strength, set->filter_axes, set->filter_space,
                                o ? object_matrix(o) : mat4_identity(), 1);
            sculpt_update(ss);
        }
        bool tool = sa->filter_drag; // the toolbar's filter runs while the button is down
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false))
            end_phase(app, false);
        else if ((tool && !down) || (!tool && (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) ||
                                                igIsKeyPressed_Bool(ImGuiKey_Enter, false))))
            end_phase(app, true);
        return;
    }
    case SCP_EXPAND: {
        float amount = fminf(fmaxf(fabsf(mx - sa->modal_x) / (300.0f * sc), 0.0f), 1.0f);
        if (io->KeyCtrl != sa->expand.invert || fabsf(amount - sa->modal_start) > 1e-4f) {
            sa->modal_start = amount;
            sculpt_expand_update(ss, &sa->expand, amount, io->KeyCtrl);
            sculpt_update(ss);
        }
        if (igIsKeyPressed_Bool(ImGuiKey_F, false)) { // F: the next falloff, as Blender's Expand
            int fall = (sa->expand.falloff + 1) % 4, target = sa->expand.target;
            uint32_t origin = sa->expand.origin;
            sculpt_expand_end(ss, &sa->expand, false);
            sa->expand_on = sculpt_expand_begin(ss, &sa->expand, origin, target, fall);
            if (sa->expand_on) sculpt_expand_update(ss, &sa->expand, amount, io->KeyCtrl);
            sculpt_update(ss);
            if (!sa->expand_on) sa->phase = SCP_NONE;
        }
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsKeyPressed_Bool(ImGuiKey_Enter, false))
            end_phase(app, true);
        else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false))
            end_phase(app, false);
        return;
    }
    default: sa->phase = SCP_NONE; return;
    }
}

void app_sculpt_hover(App* app, float mx, float my) {
    SculptApp* sa = app->sculpt;
    SculptSession* ss = app_sculpt_session(app);
    SculptSettings* set = app_sculpt_settings(app);
    if (!sa || !ss || !set) return;
    SculptView sv;
    if (!sculpt_view_of(app, &sv)) return;
    // the view and the surface count too: framing (Numpad .) or orbiting by keys left the circle where it was
    uint64_t key = 1469598103934665603ull;
    const unsigned char* bytes[3] = { (const unsigned char*)sv.viewproj.m, (const unsigned char*)sv.obj.m,
                                      (const unsigned char*)&sv.vx };
    size_t sizes[3] = { sizeof sv.viewproj.m, sizeof sv.obj.m, sizeof(float) * 4 };
    for (int k = 0; k < 3; k++)
        for (size_t i = 0; i < sizes[k]; i++) key = (key ^ bytes[k][i]) * 1099511628211ull;
    key = (key ^ ss->serial) * 1099511628211ull;
    if (sa->hover_hit && fabsf(mx - sa->hover_x) < 0.25f && fabsf(my - sa->hover_y) < 0.25f && sa->hover_key == key &&
        sa->phase != SCP_STROKE)
        return;
    sa->hover_key = key;
    sa->hover_x = mx;
    sa->hover_y = my;
    vec3 loc, nrm;
    if (sa->phase == SCP_STROKE) { // the cursor stays on the stroke
        loc = sa->last_loc;
        nrm = sa->last_nrm;
        sa->hover_hit = true;
    } else {
        sa->hover_hit = pick(ss, &sv, mx, my, &loc, &nrm, NULL);
    }
    if (!sa->hover_hit) return;
    sa->hover_loc = loc;
    sa->hover_nrm = nrm;
    sa->hover_radius = brush_radius(app, &set->brush[set->tool], &sv, loc);
}

// --- Operations ---

void app_sculpt_set_tool(App* app, int type) {
    SculptApp* sa = app_sculpt(app);
    SculptSettings* set = app_sculpt_settings(app);
    if (!sa || !set || type < 0 || type >= SB_COUNT) return;
    set->tool = type;
    sa->tool_kind = STK_BRUSH;
    if (type == SB_PAINT) set->show_color = true; // I31: the paint shows while it is painted
}

void app_sculpt_set_gesture(App* app, int gesture) {
    SculptApp* sa = app_sculpt(app);
    if (!sa || gesture < 0 || gesture >= SGT_COUNT) return;
    sa->gesture = gesture;
    sa->tool_kind = STK_GESTURE;
}

void app_sculpt_set_filter_tool(App* app, int filter) {
    SculptApp* sa = app_sculpt(app);
    if (!sa || filter < 0 || filter >= SFILTER_COUNT) return;
    sa->filter = filter;
    sa->tool_kind = STK_FILTER;
}

const char* app_sculpt_tool_label(App* app) {
    SculptApp* sa = app_sculpt(app);
    SculptSettings* set = app_sculpt_settings(app);
    if (!sa || !set) return "";
    if (sa->tool_kind == STK_GESTURE) return gesture_label(sa->gesture);
    if (sa->tool_kind == STK_FILTER) return sculpt_filter_name(sa->filter);
    return sculpt_brush_name(set->tool);
}

static void op_done(App* app, uint32_t changed, const char* label) {
    SculptSession* ss = app_sculpt_session(app);
    if (!changed) return;
    if (ss) {
        sculpt_update(ss);
        sculpt_session_sync_mesh(ss);
        ss->serial++;
    }
    undo_push(app, label);
}

void app_sculpt_mask_op(App* app, int op) {
    SculptSession* ss = app_sculpt_session(app);
    if (!ss) return;
    static const char* names[] = { N_("Limpar máscara"), N_("Preencher máscara"), N_("Inverter máscara"), N_("Suavizar máscara"),
                                   N_("Aguçar máscara"), N_("Expandir a máscara"), N_("Contrair a máscara"),
                                   N_("Aumentar o contraste da máscara"), N_("Diminuir o contraste da máscara"),
                                   N_("Máscara pela cavidade"), N_("Máscara pelo face set"), N_("Máscara aleatória por face set") };
    int fset = 1;
    SculptApp* sa = app->sculpt;
    if (op == SMASK_FROM_FSET && sa && sa->hover_hit) {
        uint32_t tri = 0;
        vec3 loc, nrm;
        SculptView sv;
        if (sculpt_view_of(app, &sv) && pick(ss, &sv, sa->hover_x, sa->hover_y, &loc, &nrm, &tri))
            fset = sculpt_vert_fset(ss, sculpt_tri_nearest_vert(ss, tri, loc));
    }
    uint32_t n = sculpt_mask_op(ss, op, fset);
    op_done(app, n, op >= 0 && op < (int)(sizeof names / sizeof names[0]) ? names[op] : N_("Máscara"));
}

// The face set under the mouse (1 when nothing is there)
static int fset_under_mouse(App* app, SculptSession* ss) {
    SculptApp* sa = app->sculpt;
    SculptView sv;
    uint32_t tri = 0;
    vec3 loc, nrm;
    if (!sa || !sculpt_view_of(app, &sv)) return 1;
    ImGuiIO* io = igGetIO_Nil();
    if (!pick(ss, &sv, io->MousePos.x, io->MousePos.y, &loc, &nrm, &tri)) return -1;
    return sculpt_vert_fset(ss, sculpt_tri_nearest_vert(ss, tri, loc));
}

void app_sculpt_fset_create(App* app, int mode) {
    SculptSession* ss = app_sculpt_session(app);
    if (!ss) return;
    static const char* names[] = { N_("Face set pela máscara"), N_("Face set pelos visíveis"), N_("Face set pela seleção"),
                                   N_("Face sets por partes soltas"), N_("Face sets pelas normais"), N_("Face sets pelos materiais"),
                                   N_("Face sets pelas seams"), N_("Face sets pelas arestas vivas") };
    uint32_t n = sculpt_fset_create(ss, mode, 45.0f);
    op_done(app, n, mode >= 0 && mode < (int)(sizeof names / sizeof names[0]) ? names[mode] : N_("Face sets"));
}

void app_sculpt_fset_op(App* app, int op) {
    SculptSession* ss = app_sculpt_session(app);
    if (!ss) return;
    uint32_t n = 0;
    if (op == 0) n = sculpt_fset_init_all(ss);
    else if (op == 1) n = sculpt_fset_randomize_colors(ss);
    else {
        int fs = fset_under_mouse(app, ss);
        if (fs >= 0) n = sculpt_fset_grow(ss, fs, op == 2);
    }
    static const char* names[] = { N_("Reiniciar face sets"), N_("Cores aleatórias dos face sets"), N_("Expandir face set"),
                                   N_("Contrair face set") };
    op_done(app, n, names[op & 3]);
}

void app_sculpt_hide_op(App* app, int op, bool under_mouse) {
    SculptSession* ss = app_sculpt_session(app);
    if (!ss) return;
    int fs = 1;
    if (under_mouse && (op == SHIDE_FSET || op == SHIDE_ISOLATE_FSET)) {
        fs = fset_under_mouse(app, ss);
        if (fs < 0) return;
    }
    static const char* names[] = { N_("Ocultar face set"), N_("Isolar face set"), N_("Mostrar tudo"), N_("Inverter visibilidade"),
                                   N_("Ocultar mascarados"), N_("Ocultar não mascarados") };
    uint32_t n = sculpt_hide_op(ss, op, fs);
    op_done(app, n, op >= 0 && op < 6 ? names[op] : N_("Visibilidade"));
}

void app_sculpt_expand_begin(App* app, int target, float mx, float my) {
    SculptApp* sa = app_sculpt(app);
    SculptSession* ss = app_sculpt_session(app);
    SculptSettings* set = app_sculpt_settings(app);
    SculptView sv;
    if (!sa || !ss || sa->phase != SCP_NONE || !sculpt_view_of(app, &sv)) return;
    uint32_t tri = 0;
    vec3 loc, nrm;
    if (!pick(ss, &sv, mx, my, &loc, &nrm, &tri)) {
        app_set_status(app, "%s", TR("Expandir: ponha o mouse sobre a malha"));
        return;
    }
    uint32_t v = sculpt_tri_nearest_vert(ss, tri, loc);
    sa->expand_on = sculpt_expand_begin(ss, &sa->expand, v, target, set ? (int)set->expand_falloff : SEXPAND_GEODESIC);
    if (!sa->expand_on) return;
    sa->phase = SCP_EXPAND;
    sa->modal_x = mx;
    sa->modal_y = my;
    sa->modal_start = -1.0f;
}

void app_sculpt_filter_begin(App* app, int type, float mx, float my) {
    SculptApp* sa = app_sculpt(app);
    SculptSession* ss = app_sculpt_session(app);
    if (!sa || !ss || sa->phase != SCP_NONE) return;
    sa->filter = type;
    sculpt_filter_begin(ss, &sa->st);
    sa->phase = SCP_FILTER;
    sa->filter_drag = igIsMouseDown_Nil(ImGuiMouseButton_Left) && !igIsAnyItemHovered();
    sa->modal_x = mx;
    sa->modal_y = my;
    sa->filter_strength = 0.0f;
}

static void modal_begin(App* app, int phase, float mx, float my) {
    SculptApp* sa = app_sculpt(app);
    SculptSettings* set = app_sculpt_settings(app);
    if (!sa || !set || sa->phase != SCP_NONE) return;
    SculptBrush* b = &set->brush[set->tool];
    float sc = app->ui_scale > 0.0f ? app->ui_scale : 1.0f;
    sa->phase = phase;
    sa->modal_x = mx;
    sa->modal_y = my;
    sa->modal_cx = mx;
    sa->modal_cy = my;
    if (phase == SCP_RADIUS) {
        sa->modal_start = b->radius;
        sa->modal_cx = mx - b->radius * sc; // the mouse on the circle, as Blender
    } else if (phase == SCP_STRENGTH) {
        sa->modal_start = b->strength;
        sa->modal_cx = mx - b->strength * b->radius * sc;
    } else if (phase == SCP_VOXEL) {
        Mesh* m = sculpt_mesh(app);
        MeshSculptData* sd = m ? sculpt_data_get(m) : NULL;
        if (!sd) {
            sa->phase = SCP_NONE;
            return;
        }
        sa->modal_start = sd->voxel_size;
    } else {
        sa->modal_start = set->detail_type == SDET_RELATIVE ? set->detail_px
                        : set->detail_type == SDET_BRUSH  ? set->detail_percent
                                                          : set->detail_resolution;
    }
}

void app_sculpt_dyntopo_toggle(App* app) {
    SculptSession* ss = app_sculpt_session(app);
    SculptSettings* set = app_sculpt_settings(app);
    if (!ss || !set) return;
    if (ss->dyntopo) {
        sculpt_dyntopo_disable(ss);
        set->dyntopo = false;
        ss->serial++;
        undo_push(app, N_("Desligar a topologia dinâmica"));
        return;
    }
    char err[256];
    if (!sculpt_dyntopo_enable(ss, err, sizeof err)) {
        app_set_status(app, "%s", err);
        return;
    }
    set->dyntopo = true;
    ss->serial++;
    undo_push(app, N_("Ligar a topologia dinâmica"));
}

void app_sculpt_detail_flood(App* app) {
    SculptSession* ss = app_sculpt_session(app);
    SculptSettings* set = app_sculpt_settings(app);
    Object* o = app_mode_object(app);
    if (!ss || !set || !o) return;
    if (!ss->dyntopo) {
        app_set_status(app, "%s", TR("Ligue a topologia dinâmica para preencher o detalhe"));
        return;
    }
    float res = set->detail_resolution > 1e-3f ? set->detail_resolution : 1e-3f;
    float detail = 1.0f / (res * object_scale(o));
    if (set->detail_type == SDET_RELATIVE || set->detail_type == SDET_BRUSH) {
        // relative and brush detail have no size of their own: the constant one, as Blender asks
        detail = 1.0f / (res * object_scale(o));
    }
    uint32_t n = sculpt_dyntopo_flood(ss, detail, set->refine);
    op_done(app, n ? n : 1, N_("Preencher detalhe"));
}

static void run_remesh(App* app, void* user) {
    (void)user;
    Mesh* m = sculpt_mesh(app);
    if (!m) return;
    MeshSculptData* sd = sculpt_data_get(m);
    if (!sd) return;
    SculptApp* sa = app->sculpt;
    if (sa && sa->ss) {
        sculpt_session_sync_mesh(sa->ss);
        sculpt_session_free(sa->ss);
        sa->ss = NULL;
    }
    double t0 = tl_time_seconds();
    char err[256] = "";
    uint32_t before = m->face_count;
    bool ok = sculpt_voxel_remesh(m, sd->voxel_size, sd->remesh_preserve_volume, sd->remesh_preserve_mask,
                                  sd->remesh_preserve_fsets, err, sizeof err);
    SculptSettings* set = app_sculpt_settings(app);
    if (set) set->dyntopo = false; // the new mesh is quads
    rebuild_session(app);
    if (!ok) {
        app_set_status(app, "%s", err[0] ? err : TR("Remesh falhou"));
        return;
    }
    app_set_status(app, TR("Remesh por voxels: %u -> %u faces em %.2f s"), before, m->face_count, tl_time_seconds() - t0);
    undo_push(app, N_("Remesh por voxels"));
}

static void deferred_remesh(App* app, void* user) {
    app_busy_run(app, N_("Remesh por voxels"), NULL, 0, run_remesh, user);
}

void app_sculpt_remesh(App* app) {
    Mesh* m = sculpt_mesh(app);
    if (!m || !sculpt_data_get(m)) return;
    if (multires_levels(m) > 0) {
        app_set_status(app, "%s", TR("O remesh não roda numa malha com níveis de multires (aplique ou apague os níveis)"));
        return;
    }
    if (sculpt_voxel_estimate(m, m->sd->voxel_size) > 2.0e9) {
        app_set_status(app, "%s", TR("Tamanho do voxel pequeno demais para esta malha"));
        return;
    }
    if (app_in_frame()) app_defer(app, deferred_remesh, NULL);
    else deferred_remesh(app, NULL);
}

typedef struct MultiresJob {
    int op;
} MultiresJob;

static MultiresJob s_mr_job;

static void run_multires(App* app, void* user) {
    MultiresJob* j = user;
    Mesh* m = sculpt_mesh(app);
    SculptApp* sa = app->sculpt;
    if (!m) return;
    if (sa && sa->ss) {
        if (sa->ss->dyntopo) {
            app_set_status(app, "%s", TR("Desligue a topologia dinâmica para usar o multires"));
            return;
        }
        sculpt_session_sync_mesh(sa->ss);
    }
    char err[256] = "";
    bool ok = false;
    int lv = multires_level(m);
    static const char* names[] = { N_("Subdividir (multires)"), N_("Subdividir simples (multires)"), N_("Subdividir linear (multires)"),
                                   N_("Subir de nível"), N_("Descer de nível"), N_("Reconstruir subdivisões"), N_("Aplicar à base"),
                                   N_("Apagar níveis acima"), N_("Apagar níveis abaixo"), N_("Aplicar multires") };
    switch (j->op) {
    case 0: ok = multires_subdivide(m, MULTIRES_CATMULL_CLARK, err, sizeof err); break;
    case 1: ok = multires_subdivide(m, MULTIRES_SIMPLE, err, sizeof err); break;
    case 2: ok = multires_subdivide(m, MULTIRES_LINEAR, err, sizeof err); break;
    case 3: ok = lv + 1 < multires_levels(m) && multires_set_level(m, lv + 1, err, sizeof err); break;
    case 4: ok = lv > 0 && multires_set_level(m, lv - 1, err, sizeof err); break;
    case 5: ok = multires_rebuild(m, err, sizeof err); break;
    case 6: ok = multires_apply_base(m); break;
    case 7: ok = multires_delete_higher(m); break;
    case 8: ok = multires_delete_lower(m); break;
    case 9: ok = multires_apply(m); break;
    default: break;
    }
    rebuild_session(app);
    if (!ok) {
        if (err[0]) app_set_status(app, "%s", err);
        return;
    }
    app_set_status(app, TR("Multires: nível %d de %d, %u faces"), multires_level(m), multires_levels(m) - 1, m->face_count);
    undo_push(app, names[j->op]);
}

static void deferred_multires(App* app, void* user) {
    app_busy_run(app, N_("Multires"), NULL, 0, run_multires, user);
}

void app_sculpt_multires(App* app, int op) {
    if (!sculpt_mesh(app) || op < 0 || op > 9) return;
    s_mr_job.op = op;
    if (app_in_frame()) app_defer(app, deferred_multires, &s_mr_job);
    else deferred_multires(app, &s_mr_job);
}

bool app_sculpt_layer_op(App* app, int op, int layer, float value, bool done) {
    SculptApp* sa = app->sculpt;
    Mesh* m = sculpt_mesh(app);
    if (!m) return false;
    if (sa && sa->phase != SCP_NONE) return false; // not in the middle of a stroke
    bool ok = false;
    const char* undo = NULL;
    switch (op) {
    case SLOP_ADD: ok = sculpt_layers_add(m, NULL) >= 0, undo = N_("Nova camada de escultura"); break;
    case SLOP_REMOVE: ok = sculpt_layers_remove(m, layer), undo = N_("Apagar camada de escultura"); break;
    case SLOP_BAKE: ok = sculpt_layers_bake(m, layer), undo = N_("Juntar camada à malha"); break;
    case SLOP_ACTIVE: ok = sculpt_layers_set_active(m, layer, value != 0.0f), undo = N_("Camada de escultura ativa"); break;
    case SLOP_WEIGHT: ok = sculpt_layers_set_weight(m, layer, value), undo = done ? N_("Peso da camada de escultura") : NULL; break;
    case SLOP_ENABLE: ok = sculpt_layers_set_enabled(m, layer, value != 0.0f), undo = N_("Ligar camada de escultura"); break;
    default: return false;
    }
    if (!ok) return false;
    if (sa && sa->ss) { // the session's leaves, normals and drawing follow the new positions
        sa->ss->m = m;
        sculpt_session_restored(sa->ss, NULL, 1);
        sa->ss->serial++;
    }
    if (undo) undo_push(app, undo);
    return true;
}

bool app_sculpt_selset_op(App* app, int op, const char* name) {
    SculptApp* sa = app->sculpt;
    Mesh* m = sculpt_mesh(app);
    if (!m || (sa && sa->phase != SCP_NONE)) return false;
    bool ok = false;
    const char* undo = NULL;
    switch (op) {
    case 0: ok = sculpt_selset_save(m, name), undo = N_("Guardar conjunto de seleção"); break;
    case 1: ok = sculpt_selset_show(m, name), undo = N_("Mostrar conjunto de seleção"); break;
    case 2: ok = sculpt_selset_mask(m, name), undo = N_("Mascarar fora do conjunto"); break;
    case 3: ok = sculpt_selset_remove(m, name), undo = N_("Apagar conjunto de seleção"); break;
    default: return false;
    }
    if (!ok) {
        app_set_status(app, "%s", TR("Conjunto de seleção inválido"));
        return false;
    }
    if (sa && sa->ss && (op == 1 || op == 2)) { // visibility or mask: every leaf again
        sa->ss->m = m;
        sculpt_session_restored(sa->ss, NULL, 1);
        sa->ss->serial++;
    }
    undo_push(app, undo);
    return true;
}

void app_sculpt_symmetrize_toggle(App* app, int axis) {
    SculptSettings* set = app_sculpt_settings(app);
    if (!set || axis < 0 || axis > 2) return;
    set->symmetry ^= (uint8_t)(1u << axis);
}

// --- Keys ---

void app_sculpt_keys(App* app, float mx, float my) {
    SculptApp* sa = app_sculpt(app);
    SculptSettings* set = app_sculpt_settings(app);
    if (!sa || !set || sa->phase != SCP_NONE) return;
    static const struct { int action, brush; } brushes[] = {
        { KM_SCULPT_DRAW, SB_DRAW },       { KM_SCULPT_CLAY_STRIPS, SB_CLAY_STRIPS }, { KM_SCULPT_CREASE, SB_CREASE },
        { KM_SCULPT_LAYER, SB_LAYER },     { KM_SCULPT_INFLATE, SB_INFLATE },         { KM_SCULPT_PINCH, SB_PINCH },
        { KM_SCULPT_GRAB, SB_GRAB },       { KM_SCULPT_SNAKE_HOOK, SB_SNAKE_HOOK },   { KM_SCULPT_SMOOTH, SB_SMOOTH },
        { KM_SCULPT_MASK, SB_MASK },       { KM_SCULPT_FLATTEN, SB_FLATTEN },         { KM_SCULPT_FACE_SETS, SB_DRAW_FACE_SETS },
    };
    for (size_t k = 0; k < sizeof brushes / sizeof brushes[0]; k++)
        if (input_action(app, brushes[k].action)) app_sculpt_set_tool(app, brushes[k].brush);
    if (input_action(app, KM_SCULPT_RADIUS)) modal_begin(app, SCP_RADIUS, mx, my);
    if (input_action(app, KM_SCULPT_STRENGTH)) modal_begin(app, SCP_STRENGTH, mx, my);
    if (input_action(app, KM_SCULPT_VOXEL_SIZE)) modal_begin(app, SCP_VOXEL, mx, my);
    if (input_action(app, KM_SCULPT_DETAIL_SIZE)) modal_begin(app, SCP_DETAIL, mx, my);
    if (input_action(app, KM_SCULPT_REMESH)) app_sculpt_remesh(app);
    if (input_action(app, KM_SCULPT_DYNTOPO)) app_sculpt_dyntopo_toggle(app);
    if (input_action(app, KM_SCULPT_MASK_INVERT)) app_sculpt_mask_op(app, SMASK_INVERT);
    if (input_action(app, KM_SCULPT_MASK_CLEAR)) app_sculpt_mask_op(app, SMASK_CLEAR);
    if (input_action(app, KM_SCULPT_MASK_MENU)) sa->open_mask_menu = true;
    if (input_action(app, KM_SCULPT_FSET_MENU)) sa->open_fset_menu = true;
    if (input_action(app, KM_SCULPT_MASK_EXPAND)) app_sculpt_expand_begin(app, SEXPAND_MASK, mx, my);
    if (input_action(app, KM_SCULPT_FSET_EXPAND)) app_sculpt_expand_begin(app, SEXPAND_FSET, mx, my);
    if (input_action(app, KM_SCULPT_FSET_FROM_MASK)) app_sculpt_fset_create(app, SFSET_FROM_MASK);
    if (input_action(app, KM_SCULPT_HIDE_FSET)) app_sculpt_hide_op(app, SHIDE_FSET, true);
    if (input_action(app, KM_SCULPT_ISOLATE_FSET)) app_sculpt_hide_op(app, SHIDE_ISOLATE_FSET, true);
    if (input_action(app, KM_SCULPT_SHOW_ALL)) app_sculpt_hide_op(app, SHIDE_SHOW_ALL, false);
    if (input_action(app, KM_SCULPT_MULTIRES_UP)) app_sculpt_multires(app, 3);
    if (input_action(app, KM_SCULPT_MULTIRES_DOWN)) app_sculpt_multires(app, 4);
    if (input_action(app, KM_SCULPT_BOX_MASK)) app_sculpt_set_gesture(app, SGT_BOX_MASK);
    if (input_action(app, KM_SCULPT_FILTER_MENU)) sa->open_filter_menu = true;
}
