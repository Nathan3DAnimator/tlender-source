// The app side of the spaces and world-transform tools (anim_space.h): the control they act on (the active bone in Pose
// Mode, else the active object), the frame range of the settings, one undo step per tool, status messages, and the
// previews' cache (the trail of the result, drawn in the 3D view while the tool's button is hovered).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim_space.h"
#include "app_animtl.h"
#include "channel_set.h"

static AnimSpaceSettings g_set = { AS_RANGE_FROM_FRAME, 1, 1, AS_FRAMES_EVERY, 2, 3, 3, true, false, false };
static AsWorldClip g_clip;
static char g_clip_from[96];

AnimSpaceSettings* app_animspace_settings(void) { return &g_set; }

bool app_animspace_target(App* app, int* object, int* bone) {
    Scene* s = &app->scene;
    if (app->mode == MODE_POSE && app->edit_object >= 0) {
        Armature* a = app_pose_armature(app);
        if (!a || a->active < 0 || a->active >= a->bone_count) return false;
        *object = app->edit_object;
        *bone = a->active;
        return true;
    }
    if (s->active < 0 || s->active >= s->object_count) return false;
    *object = s->active;
    *bone = -1;
    return true;
}

const char* app_animspace_target_name(App* app) {
    int o, b;
    if (!app_animspace_target(app, &o, &b)) return "";
    if (b >= 0) return app_pose_armature(app)->bones[b].name;
    return app->scene.objects[o].name;
}

bool app_animspace_other(App* app, int* object, int* bone) {
    int o, b;
    if (!app_animspace_target(app, &o, &b)) return false;
    Scene* s = &app->scene;
    if (b >= 0) {
        Armature* a = app_pose_armature(app);
        for (int i = 0; a && i < a->bone_count; i++)
            if (a->bones[i].select && i != b) {
                *object = o;
                *bone = i;
                return true;
            }
        return false;
    }
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && i != o) {
            *object = i;
            *bone = -1;
            return true;
        }
    return false;
}

AsRange app_animspace_range(App* app) {
    const Scene* s = &app->scene;
    int a = s->use_preview ? s->preview_start : s->frame_start, b = s->use_preview ? s->preview_end : s->frame_end;
    int cur = s->frame_current;
    switch (g_set.range) {
    case AS_RANGE_FROM_FRAME: a = cur < b ? cur : b; break;
    case AS_RANGE_FRAME: a = b = cur; break;
    case AS_RANGE_CUSTOM: a = g_set.start, b = g_set.end > g_set.start ? g_set.end : g_set.start; break;
    default: break;
    }
    return as_range(a, b, g_set.frames, g_set.step, s->layer_active);
}

static void finish(App* app, const char* undo) {
    app_anim_changed(app);
    undo_push(app, undo);
}

static bool target_or_status(App* app, int* o, int* b) {
    if (app_animspace_target(app, o, b)) return true;
    app_set_status(app, "%s", TR("Selecione um controle (osso ativo no Modo Pose) ou um objeto"));
    return false;
}

void app_animspace_switch(App* app, const AsSpace* sp) {
    int o, b;
    if (!sp || !target_or_status(app, &o, &b)) return;
    AsRange r = app_animspace_range(app);
    AsReport rep;
    int n = as_space_switch(&app->scene, o, b, sp, &r, &rep);
    if (!n) {
        app_set_status(app, "%s", TR("Não foi possível trocar o espaço"));
        return;
    }
    finish(app, N_("Trocar espaço"));
    app_set_status(app, TR("%s agora segue %s nos quadros %d a %d (%d key(s), a pose no mundo não mudou)"), app_animspace_target_name(app),
                   sp->label, r.start, r.end, n);
}

void app_animspace_temp(App* app) {
    int o, b;
    if (!target_or_status(app, &o, &b)) return;
    Scene* s = &app->scene;
    AsRange r = app_animspace_range(app);
    if (r.start == r.end) { // a temporary space needs a range: the playback range
        r.start = s->use_preview ? s->preview_start : s->frame_start;
        r.end = s->use_preview ? s->preview_end : s->frame_end;
    }
    bool back = as_temp_space_on(s, o, b);
    int so = -1, sb = -1;
    if (!back && g_set.temp_in_selected && !app_animspace_other(app, &so, &sb)) {
        app_set_status(app, "%s", TR("Selecione também o controle cujo espaço o locator deve seguir"));
        return;
    }
    char name[96];
    snprintf(name, sizeof name, "%s", app_animspace_target_name(app));
    int n = as_temp_space(s, o, b, &r, so, sb, false);
    if (!n) {
        app_set_status(app, "%s", back ? TR("O alvo não segue nenhum locator") : TR("Não foi possível criar o locator"));
        return;
    }
    finish(app, back ? N_("Espaço temporário: voltar") : N_("Espaço temporário"));
    if (back) app_set_status(app, TR("%s assado de volta do locator (%d quadros)"), name, n);
    else app_set_status(app, TR("%s segue o locator %s (quadros %d a %d): mova o locator; clique de novo para assar de volta"), name,
                        s->objects[n - 1].name, r.start, r.end);
}

bool app_animspace_temp_on(App* app) {
    int o, b;
    return app_animspace_target(app, &o, &b) && as_temp_space_on(&app->scene, o, b);
}

void app_animspace_copy(App* app) {
    int o, b;
    if (!target_or_status(app, &o, &b)) return;
    AsRange r = app_animspace_range(app);
    int a = g_set.copy_range ? r.start : app->scene.frame_current, z = g_set.copy_range ? r.end : app->scene.frame_current;
    if (!as_world_copy(&app->scene, o, b, a, z, &g_clip)) return;
    snprintf(g_clip_from, sizeof g_clip_from, "%s", app_animspace_target_name(app));
    app_anim_changed(app);
    if (g_clip.count == 1) app_set_status(app, TR("Transformação no mundo de %s copiada (quadro %d)"), g_clip_from, a);
    else app_set_status(app, TR("Transformação no mundo de %s copiada (quadros %d a %d)"), g_clip_from, a, z);
}

bool app_animspace_has_clip(void) { return g_clip.count > 0; }
const AsWorldClip* app_animspace_clip(void) { return &g_clip; }

// The range a paste uses: a copied range goes from the current frame (or the range's start) over its length.
AsRange app_animspace_paste_range(App* app) {
    AsRange r = app_animspace_range(app);
    if (g_clip.count > 1) {
        if (g_set.range == AS_RANGE_FRAME) r.start = app->scene.frame_current;
        r.end = r.start + g_clip.count - 1;
    }
    return r;
}

void app_animspace_paste(App* app, bool mirror) {
    int o, b;
    if (!target_or_status(app, &o, &b)) return;
    if (!g_clip.count) {
        app_set_status(app, "%s", TR("Copie antes uma transformação no mundo"));
        return;
    }
    AsRange r = app_animspace_paste_range(app);
    int n = as_world_paste(&app->scene, o, b, &g_clip, &r, mirror, NULL);
    if (!n) return;
    finish(app, mirror ? N_("Colar no mundo espelhado") : N_("Colar no mundo"));
    app_set_status(app, TR("Transformação de %s colada em %s (%d quadro(s))"), g_clip_from, app_animspace_target_name(app), n);
}

void app_animspace_sticky(App* app) {
    int o, b;
    if (!target_or_status(app, &o, &b)) return;
    AsRange r = app_animspace_range(app);
    int n = as_sticky(&app->scene, o, b, &r, g_set.ease_in, g_set.ease_out, g_set.sticky_rotation ? AS_STICKY_ROTATION : 0, NULL);
    if (!n) return;
    finish(app, N_("Travar no mundo"));
    app_set_status(app, TR("%s travado no mundo de %d a %d (entrada %d, saída %d quadros)"), app_animspace_target_name(app), r.start, r.end,
                   g_set.ease_in, g_set.ease_out);
}

void app_animspace_smart_bake(App* app) {
    int o, b;
    if (!target_or_status(app, &o, &b)) return;
    if (!as_has_bakeable(&app->scene, o, b)) {
        app_set_status(app, "%s", TR("O controle não tem restrições para assar"));
        return;
    }
    AsRange r = app_animspace_range(app);
    if (g_set.range == AS_RANGE_FROM_FRAME || g_set.range == AS_RANGE_FRAME) { // a bake goes over the whole playback range
        const Scene* s = &app->scene;
        r.start = s->use_preview ? s->preview_start : s->frame_start;
        r.end = s->use_preview ? s->preview_end : s->frame_end;
    }
    if (r.frames == AS_FRAMES_EVERY) r.frames = AS_FRAMES_KEYS; // smart: the keys (or every N)
    int n = as_smart_bake(&app->scene, o, b, &r, NULL);
    if (!n) return;
    finish(app, N_("Smart bake"));
    app_set_status(app, TR("Smart bake de %s: %d key(s) (%s)"), app_animspace_target_name(app), n, TR(as_frames_name(r.frames)));
}

// --- Keying groups ---------------------------------------------------------------------------------------------------

int app_keying_group_new(App* app, const char* name) {
    Scene* s = &app->scene;
    int posed = app->mode == MODE_POSE ? app->edit_object : -1;
    int g = channel_set_add(s, name && name[0] ? name : TR("Grupo de keys"), CHSET_KEYING_GROUP);
    if (g < 0) return -1;
    int n = channel_set_add_selected_controls(s, g, posed);
    if (n <= 0) {
        channel_set_remove(s, g);
        app_set_status(app, "%s", TR("Selecione os controles do grupo (ossos no Modo Pose ou objetos)"));
        return -1;
    }
    undo_push(app, N_("Novo grupo de keys"));
    app_set_status(app, TR("Grupo de keys \"%s\" com %d controle(s): uma key em um deles põe key em todos"), channel_set_get(s, g)->name, n);
    return g;
}

void app_keying_group_key(App* app, int set) {
    Scene* s = &app->scene;
    int hint = app->mode == MODE_POSE ? app->edit_object : s->active;
    int n = as_keying_group_key(s, set, hint, (float)s->frame_current, s->layer_active, 0);
    if (n > 0) finish(app, N_("Inserir keyframe"));
    app_set_status(app, TR("Grupo de keys: %d curva(s) com key no quadro %d"), n, s->frame_current);
}

void app_keying_groups_after_key(App* app, int object, const char* bone, int flags) {
    Scene* s = &app->scene;
    if (!s->chsets) return;
    as_keying_groups_after_key(s, object, bone, (float)s->frame_current, s->layer_active, flags);
}

// --- Previews --------------------------------------------------------------------------------------------------------

#define PREVIEW_MAX 2048

// Changes whenever the control's keys (or its armature object's) change: the previews' cache key.
static uint32_t keys_serial(const Scene* s, int object) {
    uint32_t h = 2166136261u;
    for (int l = 0; l < s->layer_count && l < TL_MAX_ANIM_LAYERS; l++) {
        const Action* a = scene_action_c(s, s->objects[object].layer_action[l]);
        h = (h ^ (a ? a->revision + 1u : 0u)) * 16777619u;
    }
    return h;
}
static struct {
    int tool; // AS_PREVIEW_*, 0: none
    int object, bone, start, end, frames, step, ease_in, ease_out, flags, clip_count, frame;
    bool mirror;
    uint32_t serial;
    int n;
    vec3 pts[PREVIEW_MAX];
    bool shown; // asked for this UI frame
} g_prev;

void app_animspace_preview(App* app, int tool) {
    int o, b;
    if (!app_animspace_target(app, &o, &b)) return;
    g_prev.shown = true;
    AsRange r = tool == AS_PREVIEW_PASTE || tool == AS_PREVIEW_PASTE_MIRROR ? app_animspace_paste_range(app) : app_animspace_range(app);
    bool mirror = tool == AS_PREVIEW_PASTE_MIRROR;
    int flags = g_set.sticky_rotation ? AS_STICKY_ROTATION : 0;
    uint32_t serial = keys_serial(&app->scene, o);
    if (g_prev.tool == tool && g_prev.object == o && g_prev.bone == b && g_prev.start == r.start && g_prev.end == r.end &&
        g_prev.frames == r.frames && g_prev.step == r.step && g_prev.ease_in == g_set.ease_in && g_prev.ease_out == g_set.ease_out &&
        g_prev.flags == flags && g_prev.mirror == mirror && g_prev.clip_count == g_clip.count && g_prev.serial == serial &&
        g_prev.frame == app->scene.frame_current)
        return;
    g_prev.tool = tool, g_prev.object = o, g_prev.bone = b, g_prev.start = r.start, g_prev.end = r.end, g_prev.frames = r.frames;
    g_prev.step = r.step, g_prev.ease_in = g_set.ease_in, g_prev.ease_out = g_set.ease_out, g_prev.flags = flags, g_prev.mirror = mirror;
    g_prev.clip_count = g_clip.count, g_prev.serial = serial, g_prev.frame = app->scene.frame_current;
    if (tool == AS_PREVIEW_STICKY)
        g_prev.n = as_preview_sticky(&app->scene, o, b, &r, g_set.ease_in, g_set.ease_out, flags, g_prev.pts, NULL, PREVIEW_MAX);
    else g_prev.n = as_preview_paste(&app->scene, o, b, &g_clip, &r, mirror, g_prev.pts, NULL, PREVIEW_MAX);
}

const vec3* app_animspace_preview_points(int* n, int* tool) {
    if (!g_prev.shown || !g_prev.tool) {
        *n = 0;
        return NULL;
    }
    g_prev.shown = false; // the button asks again every frame it is hovered
    *n = g_prev.n;
    *tool = g_prev.tool;
    return g_prev.pts;
}
