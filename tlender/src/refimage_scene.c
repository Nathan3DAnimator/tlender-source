// The scene side of the reference images (refimage.h): image empties, camera backgrounds and their frames.
#include "refimage.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "imagelib.h"
#include "platform.h"
#include "scene.h"

int scene_ref_kind(const Scene* s, const char* path) {
    if (!path || !path[0]) return VIDEO_NONE;
    int i = imagelib_find(s, path);
    if (i >= 0) return imagelib_video_kind(&s->images[i]);
    return video_path_is_movie(path) ? VIDEO_MOVIE : VIDEO_NONE;
}

bool object_is_image_empty(const Object* o) {
    return o->type == OBJ_EMPTY && o->empty_display == EMPTY_DISPLAY_IMAGE;
}

int scene_ref_slots(const Object* o) {
    if (object_is_image_empty(o)) return 1;
    if (o->type == OBJ_CAMERA) return TL_REF_IMAGES;
    return 0;
}

bool scene_ref_active(const Object* o, int slot) {
    if (slot < 0 || slot >= scene_ref_slots(o) || !o->ref[slot].path[0]) return false;
    if (o->type == OBJ_CAMERA) return o->show_ref_images && (o->ref[slot].flags & REF_SHOW);
    return true;
}

const TlImage* scene_ref_texture(const Scene* s, const Object* o, int slot) {
    (void)s;
    return scene_ref_active(o, slot) ? refimage_texture(o->name, slot, o->ref[slot].path) : NULL;
}

bool scene_ref_lens(const Scene* s, const Object* o, int slot, RefLens* out) {
    if (o->type != OBJ_CAMERA || slot < 0 || slot >= TL_REF_IMAGES || !(o->ref[slot].flags & REF_UNDISTORT)) return false;
    const TrackingData* td = s->tracking;
    for (int i = 0; td && i < td->clip_count; i++) {
        const MovieClip* c = &td->clips[i];
        if (strcmp(c->path, o->ref[slot].path) != 0 || c->width <= 0 || c->height <= 0) continue;
        memset(out, 0, sizeof *out); // hashed whole (refimage.c): the padding zeroed
        out->cam = c->camera;
        out->f = clip_focal_px(c);
        clip_principal(c, &out->cx, &out->cy);
        out->w = c->width, out->h = c->height;
        return out->f > 0;
    }
    return false;
}

// budget (with wait): the seconds the whole update may wait for decodes, shared by the references; < 0: no limit.
static bool refimages_update(const Scene* s, int frame, bool wait, double budget, int prefetch, bool cameras) {
    bool changed = false;
    double until = budget >= 0 ? tl_time_seconds() + budget : 0.0;
    refimage_begin_update();
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type == OBJ_CAMERA && !cameras) continue;
        for (int k = 0; k < scene_ref_slots(o); k++) {
            if (!scene_ref_active(o, k)) continue;
            int kind = scene_ref_kind(s, o->ref[k].path);
            if (kind == VIDEO_NONE) continue;
            RefLens lens;
            bool undist = scene_ref_lens(s, o, k, &lens);
            double left = -1.0;
            if (budget >= 0) {
                left = until - tl_time_seconds();
                if (left < 0) left = 0;
            }
            changed |= refimage_update_one(o->name, k, o->ref[k].path, kind, &o->ref[k].user, frame, wait, left, prefetch,
                                           undist ? &lens : NULL);
        }
    }
    refimage_end_update();
    return changed;
}

bool scene_refimages_update(const Scene* s, int frame, bool wait, int prefetch) {
    return refimages_update(s, frame, wait, -1.0, prefetch, true);
}

bool scene_refimages_follow(const Scene* s, int frame, bool playing, int* late) {
    return scene_refimages_follow_ex(s, frame, playing, true, late);
}

bool scene_refimages_follow_ex(const Scene* s, int frame, bool playing, bool cameras, int* late) {
    // Waits for the frame (the decoder threads read ahead, so while playing it is almost always cached): without the
    // wait the background kept the frame it had while the camera (and everything animated) was already on the new
    // one, a frame or more behind while playing and scrubbing, the footage sliding under the tracked camera. The wait
    // is at most one scene frame for all the references together: a decoder slower than that (a phone's 4K HEVC, a
    // seek far from a key frame) must not hold the interface, the references keep the last frame they had (counted
    // in *late, the app says so) and take the right one as soon as it is decoded.
    float fps = s->fps > 1.0f ? s->fps : 24.0f;
    int ahead = playing ? (int)(fps + 0.5f) : 3;
    bool changed = refimages_update(s, frame, true, 1.0 / (double)fps, ahead, cameras);
    if (late) *late = refimage_late_count();
    return changed;
}

// The image of the list a reference uses (opened as a movie or sequence when it is one) and the reference's frames.
static void ref_set_image(Scene* s, RefImage* r, const char* path) {
    int i = imagelib_open_media(s, path, 0);
    snprintf(r->path, sizeof r->path, "%s", i >= 0 ? s->images[i].path : path);
    if (i >= 0 && imagelib_video_kind(&s->images[i]) != VIDEO_NONE) r->user = s->images[i].user;
}

void scene_ref_set_image(Scene* s, Object* o, int slot, const char* path) {
    if (slot < 0 || slot >= TL_REF_IMAGES) return;
    if (!path || !path[0]) {
        o->ref[slot].path[0] = '\0';
        return;
    }
    ref_set_image(s, &o->ref[slot], path);
}

int scene_add_image_empty(Scene* s, const char* path, vec3 at, vec3 rot, bool background) {
    Object* o = scene_new_object(s, OBJ_EMPTY, background ? "Background" : "Reference", at);
    if (!o) return -1;
    int index = (int)(o - s->objects);
    o->rot = rot;
    o->empty_size = 5.0f; // Blender's Add > Image size
    o->empty_display = EMPTY_DISPLAY_IMAGE;
    refimage_default_empty(&o->ref[0], background);
    if (path && path[0]) ref_set_image(s, &o->ref[0], path);
    return index;
}

int camera_ref_add(Object* cam) {
    if (cam->type != OBJ_CAMERA) return -1;
    for (int k = 0; k < TL_REF_IMAGES; k++) {
        if (cam->ref[k].flags & REF_USED) continue;
        refimage_default_camera(&cam->ref[k]);
        cam->show_ref_images = true;
        return k;
    }
    return -1;
}

void camera_ref_remove(Object* cam, int slot) {
    if (slot < 0 || slot >= TL_REF_IMAGES) return;
    memmove(&cam->ref[slot], &cam->ref[slot + 1], sizeof *cam->ref * (size_t)(TL_REF_IMAGES - slot - 1));
    memset(&cam->ref[TL_REF_IMAGES - 1], 0, sizeof cam->ref[0]);
}

int camera_ref_count(const Object* cam) {
    int n = 0;
    for (int k = 0; k < TL_REF_IMAGES; k++) n += (cam->ref[k].flags & REF_USED) != 0;
    return n;
}

void scene_image_empty_corners(const Scene* s, const Object* o, vec3 out[4]) {
    const TlImage* tex = scene_ref_texture(s, o, 0);
    float size = o->empty_size > 0.0f ? o->empty_size : 1.0f;
    vec3 q[4];
    refimage_empty_quad(size, refimage_aspect(tex), o->ref[0].offset, q);
    mat4 m = object_matrix(o);
    for (int i = 0; i < 4; i++) out[i] = mat4_mul_point(m, q[i]);
}
