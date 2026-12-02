#include "posethumb.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "animtools.h"
#include "i18n.h"
#include "platform.h"

struct PoseThumbJob {
    RenderJob* render;
    Scene* scene; // for the color view at the end (the app's scene outlives the job)
    int size;
    bool failed;
};

void posethumb_camera_from_view(RenderCamera* out, vec3 eye, vec3 forward, vec3 up, float fov, int size) {
    memset(out, 0, sizeof *out);
    out->pos = eye;
    out->fwd = v3_norm(forward);
    out->right = v3_norm(v3_cross(out->fwd, up));
    out->up = v3_norm(v3_cross(out->right, out->fwd));
    out->half_w = out->half_h = tanf(0.5f * fov);
    out->width = out->height = size;
}

// The world bounds of the character: the meshes the armature deforms or parents (posed), else the armature.
static void character_bounds(const Scene* s, int arm, vec3* out_lo, vec3* out_hi) {
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    bool any = false;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible || !object_has_mesh(o)) continue;
        if (object_deform_armature(s, o) != arm && o->parent != arm) continue;
        vec3 a, b;
        object_world_bounds(s, o, &a, &b);
        lo = v3(fminf(lo.x, a.x), fminf(lo.y, a.y), fminf(lo.z, a.z));
        hi = v3(fmaxf(hi.x, b.x), fmaxf(hi.y, b.y), fmaxf(hi.z, b.z));
        any = true;
    }
    if (!any) {
        vec3 a, b;
        object_world_bounds(s, &s->objects[arm], &a, &b);
        lo = a, hi = b;
        if (!(hi.x >= lo.x)) lo = v3(-1, -1, -1), hi = v3(1, 1, 1);
    }
    *out_lo = lo;
    *out_hi = hi;
}

// Keeps the camera's direction (the scene camera, the view or a front view) and moves it so the character fills the
// square: the scene camera frames the whole shot and the pose would be a few pixels in a 160 px thumbnail.
void posethumb_frame(RenderCamera* cam, vec3 lo, vec3 hi) {
    vec3 c = v3_scale(v3_add(lo, hi), 0.5f);
    float t = fminf(cam->half_w, cam->half_h);
    if (cam->pano || !(t > 1e-3f)) t = tanf(0.5f * 2.0f * atanf(18.0f / 50.0f)), cam->ortho = false;
    float ext = 0.0f, depth = 0.0f, dist = 0.0f;
    for (int i = 0; i < 8; i++) {
        vec3 p = v3_sub(v3((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z), c);
        float x = fabsf(v3_dot(p, cam->right)), y = fabsf(v3_dot(p, cam->up)), z = v3_dot(p, cam->fwd);
        ext = fmaxf(ext, fmaxf(x, y));
        depth = fmaxf(depth, fabsf(z));
        dist = fmaxf(dist, fmaxf(x, y) / t - z); // the corner fits in the field of view
    }
    ext = fmaxf(ext, 0.02f);
    const float margin = 1.1f;
    if (cam->ortho) {
        cam->half_w = cam->half_h = ext * margin;
        dist = depth * 2.0f + 1.0f;
    } else {
        cam->half_w = cam->half_h = t;
        dist *= margin;
    }
    cam->pos = v3_sub(c, v3_scale(cam->fwd, dist));
    cam->off_x = cam->off_y = 0.0f;
    cam->aperture = 0.0f; // no depth of field: the character is the subject
    cam->clip_start = 0.0f;
    cam->clip_end = 0.0f;
    cam->pano = 0;
}

typedef struct SavedBone {
    vec3 loc, scale;
    float quat[4];
    BBoneCurve bbone;
} SavedBone;

PoseThumbJob* posethumb_start(Scene* s, int armature_object, const Action* pose, const RenderCamera* cam, int size,
                              int samples, int threads, char* err, size_t err_cap) {
    if (armature_object < 0 || armature_object >= s->object_count || !pose) {
        snprintf(err, err_cap, "%s", TR("Nenhuma armature para a pose"));
        return NULL;
    }
    Armature* a = anim_object_armature(s, armature_object);
    if (!a) {
        snprintf(err, err_cap, "%s", TR("Nenhuma armature para a pose"));
        return NULL;
    }
    if (size < 16) size = 16;
    SavedBone* saved = malloc(sizeof *saved * (size_t)(a->bone_count ? a->bone_count : 1));
    PoseThumbJob* j = calloc(1, sizeof *j);
    if (!saved || !j) {
        free(saved);
        free(j);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return NULL;
    }
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bo = &a->bones[b];
        saved[b] = (SavedBone){ bo->loc, bo->scale, { bo->quat[0], bo->quat[1], bo->quat[2], bo->quat[3] }, bo->bbone_pose };
    }
    at_pose_apply(a, pose, 1.0f, false, false);
    scene_update_world(s);
    scene_evaluate(s, 0);
    RenderCamera c;
    int ci = render_find_camera(s);
    if (cam) {
        c = *cam;
        c.width = c.height = size;
    } else if (ci >= 0) {
        render_camera_from_scene(s, ci, size, size, &c);
    } else { // a front view (Blender's Numpad 1: looking along +Y)
        posethumb_camera_from_view(&c, v3(0, 0, 0), v3(0, 1, 0), v3(0, 0, 1), 2.0f * atanf(18.0f / 50.0f), size);
    }
    vec3 lo, hi;
    character_bounds(s, armature_object, &lo, &hi);
    posethumb_frame(&c, lo, hi);
    j->size = size;
    j->scene = s;
    j->render = render_start_ex(s, &c, samples > 0 ? samples : 32, threads > 0 ? threads : 1, err, err_cap);
    for (int b = 0; b < a->bone_count; b++) { // the pose the animator had
        Bone* bo = &a->bones[b];
        bo->loc = saved[b].loc;
        bo->scale = saved[b].scale;
        memcpy(bo->quat, saved[b].quat, sizeof bo->quat);
        bo->bbone_pose = saved[b].bbone;
    }
    free(saved);
    armature_update(a);
    scene_update_world(s);
    scene_evaluate(s, 0);
    if (!j->render) {
        free(j);
        return NULL;
    }
    return j;
}

float posethumb_progress(PoseThumbJob* j) {
    if (!j || !j->render) return 1.0f;
    RenderStatus st;
    render_get_status(j->render, &st);
    return st.samples_total > 0 ? (float)st.samples_done / (float)st.samples_total : 0.0f;
}

int posethumb_poll(PoseThumbJob* j, uint8_t* rgba) {
    if (!j || j->failed) return -1;
    RenderStatus st;
    render_get_status(j->render, &st);
    if (!st.finished) return 0;
    if (st.cancelled || st.width != j->size || st.height != j->size) {
        j->failed = true;
        return -1;
    }
    if (rgba) {
        ColorView v = render_color_view(&j->scene->render);
        render_resolve(j->render, &v, rgba);
        for (int i = 0; i < j->size * j->size; i++) rgba[i * 4 + 3] = 255;
    }
    return 1;
}

void posethumb_free(PoseThumbJob* j) {
    if (!j) return;
    if (j->render) render_free(j->render);
    free(j);
}

bool posethumb_make(Scene* s, int armature_object, const Action* pose, const RenderCamera* cam, int size, int samples,
                    uint8_t* rgba, char* err, size_t err_cap) {
    PoseThumbJob* j = posethumb_start(s, armature_object, pose, cam, size, samples, tl_cpu_count(), err, err_cap);
    if (!j) return false;
    int r;
    while ((r = posethumb_poll(j, rgba)) == 0) tl_sleep_seconds(0.002);
    posethumb_free(j);
    if (r < 0) snprintf(err, err_cap, "%s", TR("Não foi possível fazer a miniatura"));
    return r > 0;
}
