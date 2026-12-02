// The Lighting workspace's operations (app_lighting.h).
#include "app_lighting.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h" // cimgui with its structs

#include "app.h"
#include "collection.h"
#include "colormgmt.h"
#include "gpu_render.h"
#include "i18n.h"
#include "mesh_topo.h"
#include "platform.h"
#include "render.h"

LightingApp* app_lighting(App* app) {
    if (!app->lighting) {
        app->lighting = calloc(1, sizeof *app->lighting);
        if (app->lighting) app->lighting->light = -1;
    }
    return app->lighting;
}

void app_lighting_free(App* app) {
    LightingApp* L = app->lighting;
    if (!L) return;
    free(L->render_base);
    free(L->render_channels);
    free(L);
    app->lighting = NULL;
}

int app_lighting_active_light(App* app) {
    const Scene* s = &app->scene;
    return s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_LIGHT ? s->active : -1;
}

// --- Surface under the mouse ---------------------------------------------------------------------------------------------

bool app_lighting_surface(App* app, float mx, float my, vec3* hit, vec3* normal) {
    Scene* s = &app->scene;
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    float best = FLT_MAX;
    int bo = -1;
    uint32_t bf = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible || !object_has_mesh(o) || o->display_type == DISPLAY_WIRE) continue;
        uint32_t f = 0;
        float t = object_ray_hit(s, o, ro, rd, &f);
        if (t >= 0.0f && t < best) {
            best = t;
            bo = i;
            bf = f;
        }
    }
    if (bo < 0) return false;
    const Object* o = &s->objects[bo];
    const Mesh* m = object_eval_mesh(s, o);
    vec3 P = v3_add(ro, v3_scale(rd, best));
    mat4 M = object_matrix(o), inv;
    if (!mat4_inverse(M, &inv)) return false;
    vec3 lp = mat4_mul_point(inv, P);
    // the shading normal: the corners' normals by the point's mean value weights over the face
    vec3 ln = mesh_face_normal(m, bf);
    if (m->rverts && m->face_size[bf] <= 64) {
        float w[64];
        mesh_face_interp_weights(m, bf, lp, w);
        vec3 sum = v3(0, 0, 0);
        for (uint32_t k = 0; k < m->face_size[bf]; k++) {
            const float* nr = m->rverts[m->face_start[bf] + k].nrm;
            sum = v3_add(sum, v3_scale(v3(nr[0], nr[1], nr[2]), w[k]));
        }
        if (v3_len(sum) > 1e-6f) ln = v3_norm(sum);
    }
    mat4 nt = mat4_identity(); // the inverse transpose carries normals
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) nt.m[c * 4 + r] = inv.m[r * 4 + c];
    vec3 n = v3_norm(mat4_mul_dir(nt, ln));
    if (v3_dot(n, rd) > 0.0f) n = v3_scale(n, -1.0f); // the side the view sees
    *hit = P;
    *normal = n;
    return true;
}

// --- 3D view tools --------------------------------------------------------------------------------------------------------

static void restore(App* app, LightingApp* L) {
    if (L->light < 0 || L->light >= app->scene.object_count) return;
    Object* o = &app->scene.objects[L->light];
    o->loc = L->start_loc;
    o->rot = L->start_rot;
    o->lx.target = L->start_target;
    o->lx.has_target = L->start_has_target;
}

// Puts light i at world position p (its parent undone), aimed at its target.
static void move_light(App* app, int i, vec3 p) {
    Scene* s = &app->scene;
    Object* o = &s->objects[i];
    vec3 local = p;
    if (o->parent >= 0) {
        mat4 inv;
        if (mat4_inverse(o->parent_mat, &inv)) local = mat4_mul_point(inv, p);
    }
    o->loc = local;
    scene_update_world(s);
    lighting_aim(s, i, NULL);
}

bool app_lighting_input(App* app, float mx, float my, bool hover, bool keys_ok) {
    LightingApp* L = app->lighting;
    if (!L || L->tool == LTOOL_NONE || app->workspace != WS_LIGHTING || app->mode != MODE_OBJECT) {
        if (L) L->pressed = false;
        return false;
    }
    ImGuiIO* io = igGetIO_Nil();
    if (app->view.modal != MODAL_NONE) return false;
    Scene* s = &app->scene;
    if (!L->pressed) {
        if (keys_ok && hover && igIsKeyPressed_Bool(ImGuiKey_Escape, false)) { // Esc leaves the tool
            L->tool = LTOOL_NONE;
            return true;
        }
        L->hover_ok = hover && L->tool != LTOOL_ORBIT && app_lighting_surface(app, mx, my, &L->hover_point, &L->hover_normal);
        int li = app_lighting_active_light(app);
        if (L->hover_ok && li >= 0) {
            vec3 lp = object_world_pos(&s->objects[li]);
            float d = v3_len(v3_sub(lp, L->hover_point));
            L->hover_light = L->tool == LTOOL_AIM ? lp
                                                  : lighting_place_position(app->view.eye, L->hover_point, L->hover_normal,
                                                                            d > 0.05f ? d : 2.0f, L->tool == LTOOL_HIGHLIGHT);
        }
        bool nav = io->KeyAlt && app->prefs.emulate_3button;
        if (!hover || nav || !igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) return false;
        if (li < 0) {
            app_set_status(app, TR("Selecione uma luz (o objeto ativo)"));
            return true;
        }
        Object* o = &s->objects[li];
        L->pressed = true;
        L->light = li;
        L->start_loc = o->loc;
        L->start_rot = o->rot;
        L->start_target = o->lx.target;
        L->start_has_target = o->lx.has_target;
        L->press_x = L->last_x = mx;
        L->press_y = L->last_y = my;
        vec3 lp = object_world_pos(o);
        if (L->tool == LTOOL_ORBIT && !o->lx.has_target) { // no target yet: the surface under the press, or the cursor
            vec3 h, n;
            o->lx.target = app_lighting_surface(app, mx, my, &h, &n) ? h : s->cursor;
            o->lx.has_target = true;
        }
        L->dist = o->lx.has_target ? v3_len(v3_sub(lp, o->lx.target)) : 0.0f;
        if (L->tool != LTOOL_ORBIT && L->hover_ok) L->dist = v3_len(v3_sub(lp, L->hover_point));
        if (!(L->dist > 0.05f)) L->dist = 2.0f;
    }
    Object* o = L->light >= 0 && L->light < s->object_count ? &s->objects[L->light] : NULL;
    if (!o) {
        L->pressed = false;
        return false;
    }
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
        restore(app, L);
        L->pressed = false;
        app_set_status(app, TR("Cancelado"));
        return true;
    }
    if (io->MouseWheel != 0.0f) L->dist *= io->MouseWheel > 0.0f ? 1.0f / 1.1f : 1.1f; // nearer / farther
    float dx = mx - L->last_x, dy = my - L->last_y;
    L->last_x = mx;
    L->last_y = my;
    if (L->tool == LTOOL_ORBIT) {
        vec3 lp = object_world_pos(o);
        if (io->KeyCtrl) L->dist *= expf(dy * 0.01f);
        else lp = lighting_orbit(lp, o->lx.target, -dx * 0.01f, dy * 0.01f);
        vec3 dir = v3_sub(lp, o->lx.target);
        float len = v3_len(dir);
        if (len > 1e-6f) move_light(app, L->light, v3_add(o->lx.target, v3_scale(dir, L->dist / len)));
        app_set_status(app, TR("Orbitar a luz: arraste; Ctrl ou a roda: distância %.2f m; Esc cancela"), L->dist);
    } else {
        vec3 h, n;
        if (app_lighting_surface(app, mx, my, &h, &n)) {
            L->hover_ok = true;
            L->hover_point = h;
            L->hover_normal = n;
            o->lx.target = h;
            o->lx.has_target = true;
            if (L->tool == LTOOL_AIM) {
                scene_update_world(s);
                lighting_aim(s, L->light, &h);
            } else {
                vec3 p = lighting_place_position(app->view.eye, h, n, L->dist, L->tool == LTOOL_HIGHLIGHT);
                L->hover_light = p;
                move_light(app, L->light, p);
            }
        }
        if (L->tool == LTOOL_AIM) app_set_status(app, TR("Mirar: a luz aponta para o ponto sob o mouse"));
        else app_set_status(app, TR("%s: arraste sobre a superfície; a roda muda a distância (%.2f m); Esc cancela"),
                            L->tool == LTOOL_HIGHLIGHT ? TR("Posicionar realce") : TR("Posicionar pela normal"), L->dist);
    }
    if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
        L->pressed = false;
        bool moved = memcmp(&o->loc, &L->start_loc, sizeof o->loc) != 0 || memcmp(&o->rot, &L->start_rot, sizeof o->rot) != 0;
        if (moved) undo_push(app, L->tool == LTOOL_AIM ? N_("Mirar luz") : L->tool == LTOOL_ORBIT ? N_("Orbitar luz") : N_("Posicionar luz"));
    }
    return true;
}

// --- Presets, rigs and aiming ------------------------------------------------------------------------------------------

// The selection's bounds (lights and cameras left out), or the active object's; false without any.
static bool selection_bounds(App* app, vec3* c, float* r) {
    Scene* s = &app->scene;
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    bool any = false;
    for (int pass = 0; pass < 2 && !any; pass++)
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (o->type == OBJ_LIGHT || o->type == OBJ_CAMERA || !o->visible) continue;
            if (pass == 0 ? !o->selected : i != s->active) continue;
            vec3 a, b;
            object_world_bounds(s, o, &a, &b);
            lo = v3(fminf(lo.x, a.x), fminf(lo.y, a.y), fminf(lo.z, a.z));
            hi = v3(fmaxf(hi.x, b.x), fmaxf(hi.y, b.y), fmaxf(hi.z, b.z));
            any = true;
        }
    if (!any) return false;
    *c = v3_scale(v3_add(lo, hi), 0.5f);
    *r = fmaxf(0.5f * v3_len(v3_sub(hi, lo)), 0.1f);
    return true;
}

// From the subject towards the viewer: the scene camera, else the view.
static vec3 viewer_dir(App* app, vec3 c) {
    int cam = render_find_camera(&app->scene);
    vec3 eye = cam >= 0 ? object_world_pos(&app->scene.objects[cam]) : app->view.eye;
    vec3 d = v3_sub(eye, c);
    return v3_len(d) > 1e-6f ? v3_norm(d) : v3(0, -1, 0);
}

void app_lighting_add_preset(App* app, int preset) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    vec3 c;
    float r;
    bool subject = selection_bounds(app, &c, &r);
    if (!subject) {
        c = s->cursor;
        r = 1.0f;
    }
    // a key-light place: 45 degrees to the side of the viewer, 30 up, 3 radii away (at least 1.5 m)
    vec3 f = viewer_dir(app, c);
    f = v3_len(v3(f.x, f.y, 0)) > 1e-6f ? v3_norm(v3(f.x, f.y, 0)) : v3(0, -1, 0);
    vec3 side = v3_norm(v3_cross(f, v3(0, 0, 1))); // the viewer's left
    float az = TL_DEG2RAD(45.0f), el = TL_DEG2RAD(30.0f), d = fmaxf(3.0f * r, 1.5f);
    vec3 dir = v3_add(v3_scale(v3_add(v3_scale(f, cosf(az)), v3_scale(side, sinf(az))), cosf(el)), v3(0, 0, sinf(el)));
    if (preset == LPRESET_SKY_PORTAL) { // a portal belongs in an opening: at the cursor, facing down -Z
        int i = lighting_add_preset(s, preset, s->cursor, NULL);
        if (i >= 0) undo_push(app, N_("Adicionar luz"));
        return;
    }
    bool sun = preset == LPRESET_SUN_GOLDEN || preset == LPRESET_SUN_NOON;
    int i = lighting_add_preset(s, preset, v3_add(c, v3_scale(dir, d)), sun ? NULL : &c);
    if (i < 0) return;
    scene_select_only(s, i);
    undo_push(app, N_("Adicionar luz"));
    app_set_status(app, TR("%s adicionada"), TR(lighting_preset_name(preset)));
}

void app_lighting_add_rig(App* app, int rig) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    vec3 c;
    float r;
    if (!selection_bounds(app, &c, &r)) {
        c = s->cursor;
        r = 1.0f;
    }
    int out[8];
    int n = lighting_add_rig(s, rig, c, r, viewer_dir(app, c), out, 8);
    if (!n) return;
    scene_select_only(s, out[0]);
    for (int k = 1; k < n && k < 8; k++) s->objects[out[k]].selected = true;
    undo_push(app, N_("Adicionar rig de luz"));
    app_set_status(app, TR("Rig %s: %d luzes"), TR(lighting_rig_name(rig)), n);
}

void app_lighting_aim_selected(App* app) {
    Scene* s = &app->scene;
    vec3 t = s->cursor;
    int a = s->active;
    if (a >= 0 && a < s->object_count && s->objects[a].type != OBJ_LIGHT) {
        vec3 lo, hi;
        object_world_bounds(s, &s->objects[a], &lo, &hi);
        t = v3_scale(v3_add(lo, hi), 0.5f);
    }
    int n = 0;
    scene_update_world(s);
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && s->objects[i].type == OBJ_LIGHT) {
            lighting_aim(s, i, &t);
            n++;
        }
    if (!n) {
        app_set_status(app, TR("Selecione luzes"));
        return;
    }
    undo_push(app, N_("Mirar luz"));
    app_set_status(app, TR("%d luz(es) apontada(s) para o alvo"), n);
}

void app_lighting_light_from_view(App* app) {
    int li = app_lighting_active_light(app);
    if (li < 0) {
        app_set_status(app, TR("Selecione uma luz (o objeto ativo)"));
        return;
    }
    Scene* s = &app->scene;
    vec3 target = v3_add(app->view.eye, app->view.forward);
    move_light(app, li, app->view.eye);
    lighting_aim(s, li, &target);
    s->objects[li].lx.has_target = false;
    undo_push(app, N_("Luz da vista"));
}

void app_lighting_toggle_false_color(App* app) {
    LightingApp* L = app_lighting(app);
    if (!L) return;
    RenderSettings* rs = &app->scene.render;
    if (rs->view_transform == VIEW_FALSE_COLOR) {
        rs->view_transform = L->view_before != VIEW_FALSE_COLOR ? L->view_before : VIEW_AGX;
        L->false_color = false;
    } else {
        L->view_before = rs->view_transform;
        rs->view_transform = VIEW_FALSE_COLOR;
        L->false_color = true;
    }
}

void app_lighting_link_selected(App* app, bool blockers) {
    Scene* s = &app->scene;
    int li = s->active;
    if (li < 0 || li >= s->object_count) {
        app_set_status(app, TR("Selecione o emissor (objeto ativo) e os objetos"));
        return;
    }
    int c = scene_coll_new(s, 0, blockers ? "Blockers" : "Receivers");
    if (c < 0) return;
    int n = 0;
    for (int i = 0; i < s->object_count; i++)
        if (i != li && s->objects[i].selected) {
            scene_coll_link(s, c, i);
            n++;
        }
    // a collection only for linking: excluded from the view layer would hide the objects; it stays included
    LightSettings* lx = &s->objects[li].lx;
    if (blockers) {
        lx->blockers = c + 1;
        lx->blockers_exclude = false;
    } else {
        lx->receivers = c + 1;
        lx->receivers_exclude = false;
    }
    undo_push(app, blockers ? N_("Bloqueadores da luz") : N_("Receptores da luz"));
    app_set_status(app, TR("%d objeto(s) em %s"), n, scene_coll_name(s, c));
}

void app_lighting_set_group(App* app, int g) {
    Scene* s = &app->scene;
    int n = 0;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && (s->objects[i].type == OBJ_LIGHT || object_has_mesh(&s->objects[i]))) {
            s->objects[i].lx.group = g;
            n++;
        }
    if (n) undo_push(app, N_("Grupo de luz"));
}

// --- The light mixes ---------------------------------------------------------------------------------------------------

static bool grow(float** p, size_t* cap, size_t n) {
    if (n <= *cap) return true;
    float* q = realloc(*p, sizeof(float) * n);
    if (!q) return false;
    *p = q;
    *cap = n;
    return true;
}

void app_lighting_viewport_read(App* app, ViewportRender* r, bool finished) {
    int n = r->gpu ? gpu_render_channel_count(r->gpu) : r->cpu ? render_channel_count(r->cpu) : 0;
    size_t px = (size_t)r->w * r->h;
    if (n <= 0 || !px) {
        r->nch = 0;
        return;
    }
    if (!grow(&r->base, &r->base_cap, px * 3) || !grow(&r->channels, &r->channel_cap, px * 3 * (size_t)n)) {
        r->nch = 0;
        return;
    }
    memcpy(r->base, r->color, sizeof(float) * px * 3);
    double now = tl_time_seconds();
    // the channels are as big as n images: read with the first image of a pass, then every 0.25 s and at the end
    bool fresh = r->nch != n || r->shown_samples == 0 || finished || now - r->last_channels > 0.25;
    if (fresh) {
        if (r->gpu) {
            gpu_render_channel_map(r->gpu, &r->aov);
            gpu_render_read_channels(r->gpu, r->channels);
        } else {
            render_channel_map(r->cpu, &r->aov);
            render_read_channels(r->cpu, r->channels);
        }
        r->last_channels = now;
        r->nch = n;
    }
    lighting_mix_factors(&app->scene, &r->aov, r->mix_k, &r->mix_rest);
    lighting_mix_apply(r->color, r->channels, px, r->nch, r->mix_k, r->mix_rest);
}

bool app_lighting_viewport_remix(App* app, ViewportRender* r) {
    if (r->nch <= 0 || !r->base || !r->channels) return false;
    float k[TL_MAX_LIGHT_GROUPS][3], rest = 1.0f;
    lighting_mix_factors(&app->scene, &r->aov, k, &rest);
    if (rest == r->mix_rest && memcmp(k, r->mix_k, sizeof(float) * 3 * (size_t)r->nch) == 0) return false;
    size_t px = (size_t)r->w * r->h;
    memcpy(r->color, r->base, sizeof(float) * px * 3);
    memcpy(r->mix_k, k, sizeof k);
    r->mix_rest = rest;
    lighting_mix_apply(r->color, r->channels, px, r->nch, r->mix_k, r->mix_rest);
    return true;
}

bool app_lighting_render_has_channels(App* app) { return app->lighting && app->lighting->render_nch > 0; }

const float* app_lighting_render_volume(App* app) {
    LightingApp* L = app->lighting;
    if (!L || !L->render_has_vol || !L->render_base) return NULL;
    size_t px = (size_t)app->render_status.width * app->render_status.height;
    return L->render_base + px * 3 * (size_t)(1 + L->render_vol);
}

void app_lighting_render_read(App* app) {
    int n = app->gpu_job ? gpu_render_channel_count(app->gpu_job) : app->render_job ? render_channel_count(app->render_job) : 0;
    LightingApp* L = n > 0 ? app_lighting(app) : app->lighting;
    if (!L) return;
    size_t px = (size_t)app->render_status.width * app->render_status.height;
    L->render_has_vol = false;
    if (n <= 0 || !px || !app->render_color) {
        L->render_nch = 0;
        return;
    }
    if (!grow(&L->render_base, &L->render_cap, px * 3 * (size_t)(1 + n))) {
        L->render_nch = 0;
        return;
    }
    free(L->render_channels); // the channels live after the base in render_base
    L->render_channels = NULL;
    float* ch = L->render_base + px * 3;
    memcpy(L->render_base, app->render_color, sizeof(float) * px * 3);
    if (app->gpu_job) {
        gpu_render_channel_map(app->gpu_job, &L->render_aov);
        gpu_render_read_channels(app->gpu_job, ch);
    } else {
        render_channel_map(app->render_job, &L->render_aov);
        render_read_channels(app->render_job, ch);
    }
    // the mixer's channels come first; the volume AOV (S36), when the render has it, is one more after them
    int vc = app->gpu_job ? gpu_render_volume_channel(app->gpu_job) : render_volume_channel(app->render_job);
    L->render_has_vol = vc >= 0 && vc < n;
    L->render_vol = vc;
    if (L->render_aov.count < n) n = L->render_aov.count;
    L->render_nch = n;
    lighting_mix_factors(&app->scene, &L->render_aov, L->render_k, &L->render_rest);
    lighting_mix_apply(app->render_color, ch, px, n, L->render_k, L->render_rest);
}

bool app_lighting_render_remix(App* app) {
    LightingApp* L = app->lighting;
    if (!L || L->render_nch <= 0 || !app->render_color) return false;
    float k[TL_MAX_LIGHT_GROUPS][3], rest = 1.0f;
    lighting_mix_factors(&app->scene, &L->render_aov, k, &rest);
    if (rest == L->render_rest && memcmp(k, L->render_k, sizeof(float) * 3 * (size_t)L->render_nch) == 0) return false;
    size_t px = (size_t)app->render_status.width * app->render_status.height;
    memcpy(app->render_color, L->render_base, sizeof(float) * px * 3);
    memcpy(L->render_k, k, sizeof k);
    L->render_rest = rest;
    lighting_mix_apply(app->render_color, L->render_base + px * 3, px, L->render_nch, L->render_k, L->render_rest);
    return true;
}
