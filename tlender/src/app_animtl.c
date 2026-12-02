#include "app_animtl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "animtools.h"
#include "armature_mirror.h"
#include "image.h"
#include "imageout.h"
#include "platform.h"
#include "posethumb.h"
#include "viewtex.h"

typedef struct PoseTex {
    TlImage img;              // the decoded preview (texels top row first)
    const uint8_t* png;       // what it was decoded from (the action's bytes, its size and serial)
    int png_size;
    uint32_t serial;
} PoseTex;

typedef struct KeptThumb {
    char name[TL_ACTION_NAME_LEN];
    uint8_t* png;
    int size;
} KeptThumb;

typedef struct AnimTlApp {
    AtSlider* slider;
    int slider_mode;
    float slider_factor;
    bool temp_pivot;
    int saved_pivot;
    vec3 saved_cursor;
    // previews
    PoseThumbJob* job;
    int job_action;
    int* queue;
    int queue_n, queue_cap;
    PoseTex* tex;
    int tex_cap;
    KeptThumb* keep;
    int keep_n, keep_cap;
} AnimTlApp;

static AnimTlApp* state(App* app) {
    if (!app->animtl) app->animtl = calloc(1, sizeof(AnimTlApp));
    return app->animtl;
}

static void range(const App* app, int* a, int* b) {
    const Scene* s = &app->scene;
    *a = s->use_preview ? s->preview_start : s->frame_start;
    *b = s->use_preview ? s->preview_end : s->frame_end;
}

static void done(App* app, const char* undo, int n, const char* fmt) {
    if (n > 0) {
        app_anim_changed(app);
        undo_push(app, undo);
    }
    if (fmt) app_set_status(app, TR(fmt), n);
}

// --- Blend slider ----------------------------------------------------------------------------------------------------

void app_animtl_blend_begin(App* app) {
    AnimTlApp* t = state(app);
    if (!t || t->slider) return;
    AnimFilter f = app_anim_filter(app);
    t->slider = at_slider_begin(&app->scene, &f, (float)app->scene.frame_current);
    if (!t->slider) app_set_status(app, "%s", TR("Nada animado para misturar (selecione objetos ou ossos com keys)"));
}

void app_animtl_blend_update(App* app, int mode, float factor) {
    AnimTlApp* t = state(app);
    if (!t || !t->slider) return;
    t->slider_mode = mode;
    t->slider_factor = factor;
    at_slider_apply(t->slider, mode, factor);
    app_anim_changed(app);
}

void app_animtl_blend_end(App* app, bool keep) {
    AnimTlApp* t = state(app);
    if (!t || !t->slider) return;
    int n = at_slider_count(t->slider);
    at_slider_end(t->slider, keep);
    t->slider = NULL;
    app_anim_changed(app);
    if (keep && n) undo_push(app, at_blend_name(t->slider_mode));
}

bool app_animtl_blend_active(const App* app) { return app->animtl && app->animtl->slider; }

void app_animtl_blend_step(App* app, int mode, float factor) {
    AnimFilter f = app_anim_filter(app);
    int n = at_blend(&app->scene, &f, (float)app->scene.frame_current, mode, factor);
    done(app, at_blend_name(mode), n, n ? NULL : N_("Nada animado para misturar (selecione objetos ou ossos com keys)"));
}

// --- Keys in time ------------------------------------------------------------------------------------------------------

void app_animtl_nudge(App* app, float delta) {
    AnimFilter f = app_anim_filter(app);
    int n = at_nudge(&app->scene, &f, (float)app->scene.frame_current, delta);
    done(app, N_("Empurrar keyframes"), n, N_("%d keyframe(s) movido(s)"));
}

void app_animtl_inbetween(App* app, int delta) {
    AnimFilter f = app_anim_filter(app);
    int n = at_inbetween(&app->scene, &f, (float)app->scene.frame_current, delta);
    if (n) done(app, delta > 0 ? N_("Inserir intervalo") : N_("Remover intervalo"), n, NULL);
    else app_set_status(app, "%s", delta > 0 ? TR("Nenhuma key depois do quadro atual") : TR("Não há quadro livre para remover"));
}

void app_animtl_retime(App* app, float delta, bool ripple) {
    AnimFilter f = app_anim_filter(app);
    int n = at_retime(&app->scene, &f, delta, ripple);
    if (n) done(app, N_("Retime"), n, N_("Retime: %d keyframe(s)"));
    else app_set_status(app, "%s", TR("Selecione keys em pelo menos dois quadros para o retime"));
}

void app_animtl_stagger(App* app, float step, bool wrap) {
    AnimFilter f = app_anim_filter(app);
    int n = at_stagger(&app->scene, &f, step, wrap ? AT_STAGGER_WRAP : 0);
    done(app, N_("Escalonar canais"), n, N_("%d alvo(s) escalonado(s)"));
}

void app_animtl_overlap(App* app, float step) {
    AnimFilter f = app_anim_filter(app);
    int n = at_overlap(&app->scene, &f, step);
    done(app, N_("Overlap"), n, N_("Overlap em %d osso(s)"));
}

void app_animtl_reduce(App* app, float tolerance, bool selected_only) {
    AnimFilter f = app_anim_filter(app);
    int n = at_reduce(&app->scene, &f, tolerance, selected_only);
    done(app, N_("Reduzir keys"), n, N_("%d keyframe(s) removido(s)"));
}

void app_animtl_smart_key(App* app) {
    AnimFilter f = app_anim_filter(app);
    int n = at_smart_key(&app->scene, &f, (float)app->scene.frame_current);
    done(app, N_("Smart key"), n, N_("Smart key: %d curva(s)"));
}

void app_animtl_bake_steps(App* app, int step, bool stepped) {
    AnimFilter f = app_anim_filter(app);
    int a, b;
    range(app, &a, &b);
    int n = at_bake_steps(&app->scene, &f, a, b, step, stepped);
    done(app, N_("Keys em degraus"), n, N_("%d keyframe(s) criado(s)"));
}

void app_animtl_key_type(App* app, int type) {
    AnimFilter f = app_anim_filter(app);
    int n = at_set_key_type(&app->scene, &f, (float)app->scene.frame_current, type);
    done(app, N_("Tipo de keyframe"), n, N_("%d keyframe(s)"));
}

void app_animtl_select_key_type(App* app, int type, bool extend) {
    AnimFilter f = app_anim_filter(app);
    int n = at_select_key_type(&app->scene, &f, type, extend);
    app_set_status(app, TR("%d keyframe(s) selecionado(s)"), n);
}

void app_animtl_interp(App* app, int interp) {
    AnimFilter f = app_anim_filter(app);
    int n = at_set_interp(&app->scene, &f, (float)app->scene.frame_current, interp);
    done(app, N_("Interpolação"), n, N_("Interpolação: %d keyframe(s)"));
}

void app_animtl_handles(App* app, int handle_type) {
    AnimFilter f = app_anim_filter(app);
    int n = at_set_handles(&app->scene, &f, (float)app->scene.frame_current, handle_type);
    done(app, N_("Tangentes"), n, N_("Tangentes: %d keyframe(s)"));
}

void app_animtl_smooth(App* app, float factor) {
    AnimFilter f = app_anim_filter(app);
    int n = at_smooth(&app->scene, &f, (float)app->scene.frame_current, factor);
    done(app, N_("Suavizar keyframes"), n, N_("Suavizar: %d keyframe(s)"));
}

// Each bone of the selection and its mirror take the mirrored pose of the other (a bone without a mirror, mirrored in
// place); no selection: the whole armature. As Blender's Copy Pose + Paste Pose Flipped over both sides, without
// touching the pose clipboard.
void app_pose_flip(App* app) {
    Armature* a = app_pose_armature(app);
    if (!a || !a->bone_count) {
        app_set_status(app, "%s", TR("Entre no Modo Pose para espelhar a pose"));
        return;
    }
    int n = a->bone_count;
    bool any_sel = armature_selected_count(a) > 0;
    Bone* old = malloc(sizeof *old * (size_t)n);
    bool* want = calloc((size_t)n, sizeof *want);
    if (!old || !want) {
        free(old);
        free(want);
        return;
    }
    memcpy(old, a->bones, sizeof *old * (size_t)n);
    for (int b = 0; b < n; b++) {
        if (any_sel && !a->bones[b].select) continue;
        want[b] = true;
        int m = armature_mirror_bone(a, b);
        if (m >= 0) want[m] = true;
    }
    int changed = 0;
    for (int b = 0; b < n; b++) {
        if (!want[b]) continue;
        int m = armature_mirror_bone(a, b);
        const Bone* src = &old[m >= 0 ? m : b];
        Bone* d = &a->bones[b];
        d->loc = src->loc;
        d->scale = src->scale;
        memcpy(d->quat, src->quat, sizeof d->quat);
        d->bbone_pose = src->bbone_pose;
        anim_mirror_bone_values(&d->loc, d->quat);
        bbone_curve_mirror(&d->bbone_pose);
        changed++;
    }
    free(old);
    free(want);
    if (!changed) return;
    armature_update(a);
    app_autokey_bones(app);
    scene_update_world(&app->scene);
    undo_push(app, N_("Espelhar pose"));
    app_set_status(app, TR("Pose espelhada (%d osso(s))"), changed);
}

void app_animtl_euler_filter(App* app) {
    AnimFilter f = app_anim_filter(app);
    int n = anim_keys_euler_filter(&app->scene, &f);
    done(app, N_("Filtro de Euler"), n > 0 ? n : 1, N_("Filtro de Euler: %d volta(s) corrigida(s)"));
}

// --- Locators ----------------------------------------------------------------------------------------------------------

// The target of the locator tools: the active bone in Pose Mode, else the active object.
static bool locator_target(App* app, int* object, int* bone) {
    Scene* s = &app->scene;
    if (app->mode == MODE_POSE && app->edit_object >= 0) {
        Armature* a = app_pose_armature(app);
        if (!a || a->active < 0) return false;
        *object = app->edit_object;
        *bone = a->active;
        return true;
    }
    if (s->active < 0 || s->active >= s->object_count) return false;
    *object = s->active;
    *bone = -1;
    return true;
}

void app_animtl_locator(App* app, bool aim) {
    int o, b, a0, a1;
    if (!locator_target(app, &o, &b)) {
        app_set_status(app, "%s", TR("Selecione um objeto ou osso (ativo) para o locator"));
        return;
    }
    range(app, &a0, &a1);
    float dist = 1.0f;
    if (b >= 0) {
        Armature* a = app_pose_armature(app);
        if (a) dist = fmaxf(0.2f, 2.0f * v3_len(v3_sub(a->bones[b].tail, a->bones[b].head)));
    }
    int li = at_bake_to_locator(&app->scene, o, b, a0, a1, aim, dist);
    if (li < 0) {
        app_set_status(app, "%s", TR("Não foi possível criar o locator"));
        return;
    }
    app_anim_changed(app);
    undo_push(app, aim ? N_("Locator de mira") : N_("Locator no espaço do mundo"));
    app_set_status(app, TR("%s segue o locator %s (quadros %d a %d)"), b >= 0 ? app_pose_armature(app)->bones[b].name
                                                                          : app->scene.objects[o].name,
                   app->scene.objects[li].name, a0, a1);
}

bool app_animtl_has_locator(App* app) {
    int o, b;
    return locator_target(app, &o, &b) && at_locator_of(&app->scene, o, b) >= 0;
}

void app_animtl_locator_bake(App* app) {
    int o, b, a0, a1;
    if (!locator_target(app, &o, &b)) return;
    range(app, &a0, &a1);
    int n = at_bake_from_locator(&app->scene, o, b, a0, a1);
    if (!n) {
        app_set_status(app, "%s", TR("O alvo não segue nenhum locator"));
        return;
    }
    app_anim_changed(app);
    undo_push(app, N_("Assar do locator"));
    app_set_status(app, TR("Animação assada do locator: %d quadros"), n);
}

// --- Temporary pivot ---------------------------------------------------------------------------------------------------

void app_animtl_temp_pivot(App* app) {
    AnimTlApp* t = state(app);
    Scene* s = &app->scene;
    if (!t) return;
    if (t->temp_pivot) {
        s->pivot_point = t->saved_pivot;
        t->temp_pivot = false;
        app_set_status(app, "%s", TR("Pivô temporário desligado"));
        return;
    }
    t->saved_pivot = s->pivot_point;
    t->saved_cursor = s->cursor;
    vec3 c;
    if (app_selection_center(app, &c)) s->cursor = c;
    s->pivot_point = PIVOT_CURSOR;
    t->temp_pivot = true;
    app_set_status(app, "%s", TR("Pivô temporário: o cursor 3D (Shift+clique direito o move); gire e escale em volta dele"));
}

bool app_animtl_temp_pivot_on(const App* app) {
    return app->animtl && app->animtl->temp_pivot && app->scene.pivot_point == PIVOT_CURSOR;
}

// --- Markers by character ------------------------------------------------------------------------------------------------

const char* app_animtl_character(App* app) {
    int o = app->mode != MODE_OBJECT && app->edit_object >= 0 ? app->edit_object : app->scene.active;
    return at_character_of(&app->scene, o);
}

void app_animtl_marker_add(App* app, bool character) {
    int before = app->scene.marker_count;
    app_marker_add(app);
    if (app->scene.marker_count > before && character) {
        TimeMarker* m = &app->scene.markers[app->scene.marker_count - 1];
        snprintf(m->owner, sizeof m->owner, "%s", app_animtl_character(app));
    }
}

// --- Pose library previews -----------------------------------------------------------------------------------------------

static int pose_armature_object(App* app) {
    Scene* s = &app->scene;
    if (app->mode == MODE_POSE && app->edit_object >= 0) return app->edit_object;
    if (s->active >= 0 && s->active < s->object_count) {
        if (s->objects[s->active].type == OBJ_ARMATURE) return s->active;
        int d = object_deform_armature(s, &s->objects[s->active]);
        if (d >= 0) return d;
        if (s->objects[s->active].parent >= 0 && s->objects[s->objects[s->active].parent].type == OBJ_ARMATURE)
            return s->objects[s->active].parent;
    }
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_ARMATURE) return i;
    return -1;
}

void app_pose_thumb_refresh(App* app, int action) {
    AnimTlApp* t = state(app);
    if (!t || !scene_action_c(&app->scene, action)) return;
    for (int i = 0; i < t->queue_n; i++)
        if (t->queue[i] == action) return;
    if (t->job && t->job_action == action) return;
    if (t->queue_n == t->queue_cap) {
        int cap = t->queue_cap ? t->queue_cap * 2 : 16;
        int* q = realloc(t->queue, sizeof *q * (size_t)cap);
        if (!q) return;
        t->queue = q;
        t->queue_cap = cap;
    }
    t->queue[t->queue_n++] = action;
}

bool app_pose_thumb_busy(const App* app, int action) {
    const AnimTlApp* t = app->animtl;
    if (!t) return false;
    if (t->job && t->job_action == action) return true;
    for (int i = 0; i < t->queue_n; i++)
        if (t->queue[i] == action) return true;
    return false;
}

float app_pose_thumb_progress(const App* app, int action) {
    const AnimTlApp* t = app->animtl;
    return t && t->job && t->job_action == action ? posethumb_progress(t->job) : 0.0f;
}

static void start_next(App* app, AnimTlApp* t) {
    while (!t->job && t->queue_n > 0) {
        int action = t->queue[0];
        memmove(t->queue, t->queue + 1, sizeof *t->queue * (size_t)--t->queue_n);
        const Action* act = scene_action_c(&app->scene, action);
        int arm = pose_armature_object(app);
        if (!act || arm < 0) continue;
        RenderCamera cam, *cp = NULL;
        if (render_find_camera(&app->scene) < 0) { // no camera: the 3D view as the animator sees it
            const View3D* v = &app->view;
            posethumb_camera_from_view(&cam, v->eye, v->forward, v->up, v->fov, POSETHUMB_SIZE);
            cp = &cam;
        }
        char err[160] = "";
        int threads = tl_cpu_count() > 2 ? tl_cpu_count() - 1 : 1;
        t->job = posethumb_start(&app->scene, arm, act, cp, POSETHUMB_SIZE, 32, threads, err, sizeof err);
        t->job_action = action;
        if (!t->job) app_set_status(app, TR("Miniatura da pose: %s"), err);
    }
}

void app_animtl_tick(App* app) {
    AnimTlApp* t = app->animtl;
    if (!t) return;
    if (t->job) {
        static uint8_t rgba[POSETHUMB_SIZE * POSETHUMB_SIZE * 4];
        int r = posethumb_poll(t->job, rgba);
        if (r != 0) {
            Action* act = scene_action(&app->scene, t->job_action);
            if (r > 0 && act) {
                size_t len = 0;
                uint8_t* png = png_encode(rgba, POSETHUMB_SIZE, POSETHUMB_SIZE, 4, 8, 15, &len);
                if (png) action_set_thumb(act, png, (int)len);
                free(png);
            }
            posethumb_free(t->job);
            t->job = NULL;
        }
    }
    if (!t->job && t->queue_n) start_next(app, t);
}

// The previews by pose name, kept outside the undo steps: a preview made after the step that added the pose comes
// back when an undo restores the action without it.
static void keep_store(AnimTlApp* t, const Action* act) {
    for (int i = 0; i < t->keep_n; i++)
        if (strcmp(t->keep[i].name, act->name) == 0) {
            if (t->keep[i].size == act->thumb_png_size && !memcmp(t->keep[i].png, act->thumb_png, (size_t)act->thumb_png_size))
                return;
            free(t->keep[i].png);
            t->keep[i].png = NULL;
            t->keep[i].size = 0;
            if ((t->keep[i].png = malloc((size_t)act->thumb_png_size)) != NULL) {
                memcpy(t->keep[i].png, act->thumb_png, (size_t)act->thumb_png_size);
                t->keep[i].size = act->thumb_png_size;
            }
            return;
        }
    if (t->keep_n == t->keep_cap) {
        int cap = t->keep_cap ? t->keep_cap * 2 : 16;
        KeptThumb* k = realloc(t->keep, sizeof *k * (size_t)cap);
        if (!k) return;
        t->keep = k;
        t->keep_cap = cap;
    }
    KeptThumb* k = &t->keep[t->keep_n];
    snprintf(k->name, sizeof k->name, "%s", act->name);
    k->png = malloc((size_t)act->thumb_png_size);
    if (!k->png) return;
    memcpy(k->png, act->thumb_png, (size_t)act->thumb_png_size);
    k->size = act->thumb_png_size;
    t->keep_n++;
}

static void keep_restore(AnimTlApp* t, Action* act) {
    for (int i = 0; i < t->keep_n; i++)
        if (strcmp(t->keep[i].name, act->name) == 0 && t->keep[i].png) {
            action_set_thumb(act, t->keep[i].png, t->keep[i].size);
            return;
        }
}

VkDescriptorSet app_pose_thumb_texture(App* app, int action) {
    AnimTlApp* t = state(app);
    Action* act = scene_action(&app->scene, action);
    if (!t || !act || action < 0) return VK_NULL_HANDLE;
    if (!act->thumb_png) keep_restore(t, act); // lost by an undo step from before it was made
    if (!act->thumb_png) return VK_NULL_HANDLE;
    if (action >= t->tex_cap) {
        int cap = action + 16;
        PoseTex* nt = realloc(t->tex, sizeof *nt * (size_t)cap);
        if (!nt) return VK_NULL_HANDLE;
        memset(nt + t->tex_cap, 0, sizeof *nt * (size_t)(cap - t->tex_cap));
        t->tex = nt;
        t->tex_cap = cap;
    }
    PoseTex* pt = &t->tex[action];
    if (pt->png != act->thumb_png || pt->png_size != act->thumb_png_size || pt->serial != act->thumb_serial) {
        int w = 0, h = 0;
        char err[96];
        uint8_t* px = png_decode_rgba(act->thumb_png, (size_t)act->thumb_png_size, &w, &h, err, sizeof err);
        image_data_free(&pt->img);
        int rev = pt->img.revision + 1;
        memset(&pt->img, 0, sizeof pt->img);
        snprintf(pt->img.path, sizeof pt->img.path, "posethumb:%d", action);
        pt->img.revision = rev;
        if (px) {
            pt->img.texels = (uint32_t*)px; // RGBA bytes are the texels (R in the low byte)
            pt->img.width = w;
            pt->img.height = h;
        }
        pt->png = act->thumb_png;
        pt->png_size = act->thumb_png_size;
        pt->serial = act->thumb_serial;
        keep_store(t, act);
    }
    if (!pt->img.texels) return VK_NULL_HANDLE;
    return viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &pt->img, NULL, NULL);
}

void app_animtl_free(App* app) {
    AnimTlApp* t = app->animtl;
    if (!t) return;
    if (t->slider) at_slider_end(t->slider, true);
    posethumb_free(t->job);
    for (int i = 0; i < t->tex_cap; i++) image_data_free(&t->tex[i].img);
    free(t->tex);
    free(t->queue);
    for (int i = 0; i < t->keep_n; i++) free(t->keep[i].png);
    free(t->keep);
    free(t);
    app->animtl = NULL;
}
