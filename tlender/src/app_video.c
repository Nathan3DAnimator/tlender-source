// Movies, image sequences and reference images in the app (app_video.h): the frames follow the timeline every UI
// frame (the decoder threads catch up and read ahead while playing; the camera backgrounds and image empties wait for
// their frame, so the footage is always the scene frame's), Add > Image, camera backgrounds.
#include "app_video.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "i18n.h"
#include "image_read.h"
#include "imagelib.h"
#include "overlay.h"
#include "platform.h"
#include "refimage.h"
#include "video_in.h"

void app_video_tick(App* app) {
    Scene* s = &app->scene;
    // the movies and sequences follow the timeline only while seen: a textured 3D view shows the materials' images,
    // an editor marks the one it shows (imagelib_cache_get)
    bool textured = false;
    for (int i = 0; i < TL_MAX_VIEW3D && !textured; i++) {
        if (!app->area3d[i].used) continue;
        const View3D* v = app_area_view(app, i);
        textured = v->shading == VP_MATERIAL || v->shading == VP_RENDERED || (v->shading == VP_SOLID && solid_color_textured(v->solid_color));
    }
    imagelib_tick(textured);
    // while playing, a second of frames ahead; while scrubbing, a few
    int ahead = app->playing ? (int)(s->fps > 1.0f ? s->fps : 24.0f) : 3;
    imagelib_update_frames(s, s->frame_current, false, ahead);
    // the references wait for the exact frame: a camera background a frame behind the tracked camera slides
    int late = 0;
    // a camera's movie only while a view shows that camera's backgrounds (a hidden one held every frame of the
    // playback waiting for its decoder)
    scene_refimages_follow_ex(s, s->frame_current, app->playing, refimage_camera_shown(0.5), &late);
    // a decoder that cannot keep up: the interface goes on with the last frame it gave, and says so (once a second)
    static double said;
    double now = tl_time_seconds();
    if (late > 0 && now - said > 1.0) {
        said = now;
        app_set_status(app, TR("Vídeo atrasado: mostrando o último quadro pronto."));
    }
}

void app_video_shutdown(void) {
    refimage_free_all();
    video_in_shutdown();
}

bool app_video_open_dialog(App* app, char* path, size_t cap) {
    path[0] = '\0';
    return platform_file_dialog_ext(app->window, false, TR("Imagens e vídeos"), image_video_extensions_filter(), path, cap);
}

int app_add_image_empty(App* app, const char* path, bool background) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    // aligned to the view (Blender's: its Z toward the viewer)
    const View3D* v = &app->view;
    vec3 z = v3_scale(v3_norm(v->forward), -1.0f), x = v3_norm(v->right), y = v3_cross(z, x);
    mat4 m = mat4_identity();
    m.m[0] = x.x, m.m[1] = x.y, m.m[2] = x.z;
    m.m[4] = y.x, m.m[5] = y.y, m.m[6] = y.z;
    m.m[8] = z.x, m.m[9] = z.y, m.m[10] = z.z;
    int i = scene_add_image_empty(s, path, s->cursor, mat4_to_euler_xyz(m), background);
    if (i < 0) return -1;
    scene_select_only(s, i);
    s->active = i;
    imagelib_sync(s);
    app_evaluate(app);
    undo_push(app, background ? N_("Adicionar imagem de fundo") : N_("Adicionar imagem de referência"));
    return i;
}

int app_camera_bg_add(App* app, int camera, const char* path) {
    Scene* s = &app->scene;
    if (camera < 0 || camera >= s->object_count || s->objects[camera].type != OBJ_CAMERA) return -1;
    Object* cam = &s->objects[camera];
    int k = camera_ref_add(cam);
    if (k < 0) {
        app_set_status(app, TR("A câmera já tem todas as imagens de fundo"));
        return -1;
    }
    if (path && path[0]) scene_ref_set_image(s, cam, k, path);
    imagelib_sync(s);
    undo_push(app, N_("Adicionar imagem de fundo"));
    return k;
}
