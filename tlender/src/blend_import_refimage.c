// Reference images of a .blend (refimage.h): an image empty (empty_drawtype OB_EMPTY_IMAGE: the Image in ob->data, the
// ImageUser in ob->iuser, ima_ofs, the depth / visibility / alpha flags and color[3]) and a camera's background images
// (Camera.bg_images: CameraBGImage with its Image and ImageUser, offset, scale, rotation, alpha, flags); a Movie Clip
// background shows the clip's footage (blend_import_clip.c read the clips first).
#include <stdio.h>
#include <string.h>

#include "blend_import_internal.h"
#include "imagelib.h"
#include "refimage.h"
#include "movieclip.h"
#include "video_in.h"

enum { OB_EMPTY_IMAGE = 8 };
// Object.empty_image_visibility_flag, empty_image_flag
enum { OB_EMPTY_IMAGE_HIDE_PERSPECTIVE = 1 << 0, OB_EMPTY_IMAGE_HIDE_ORTHOGRAPHIC = 1 << 1, OB_EMPTY_IMAGE_HIDE_BACK = 1 << 2,
       OB_EMPTY_IMAGE_HIDE_FRONT = 1 << 3, OB_EMPTY_IMAGE_HIDE_NON_AXIS_ALIGNED = 1 << 4 };
enum { OB_EMPTY_IMAGE_USE_ALPHA_BLEND = 1 << 0 };
// Camera.flag, CameraBGImage.flag / source
enum { CAM_SHOW_BG_IMAGE = 1 << 10 };
enum { CAM_BGIMG_FLAG_EXPANDED = 1 << 1, CAM_BGIMG_FLAG_CAMERACLIP = 1 << 2, CAM_BGIMG_FLAG_DISABLED = 1 << 3, CAM_BGIMG_FLAG_FOREGROUND = 1 << 4,
       CAM_BGIMG_FLAG_CAMERA_ASPECT = 1 << 5, CAM_BGIMG_FLAG_CAMERA_CROP = 1 << 6, CAM_BGIMG_FLAG_FLIP_X = 1 << 7,
       CAM_BGIMG_FLAG_FLIP_Y = 1 << 8 };

// The reference's image: its file, and the image of the list made a movie / sequence like the file's.
static void ref_image(Ctx* c, BlendRef ima, BlendRef iuser, RefImage* r) {
    if (!blend_is(ima, "Image")) return;
    const char* path = bi_image_file(c, ima);
    snprintf(r->path, sizeof r->path, "%s", path);
    if (!path[0]) return;
    if (bi_image_animation(c, ima, path, (BlendRef){ 0 }) < 0 && imagelib_find(c->s, path) < 0) {
        char name[128];
        bi_id_name(ima, name, sizeof name);
        imagelib_add(c->s, path, name, 0);
    }
    bi_image_user(iuser, &r->user);
}

void bi_object_refs(Ctx* c, BlendRef ob, BlendRef data, Object* t) {
    if (t->type == OBJ_EMPTY && blend_int(ob, "empty_drawtype", 0) == OB_EMPTY_IMAGE) {
        RefImage* r = &t->ref[0];
        refimage_default_empty(r, false);
        t->empty_display = EMPTY_DISPLAY_IMAGE;
        float ofs[2] = { -0.5f, -0.5f };
        blend_floats(ob, "ima_ofs", ofs, 2);
        r->offset[0] = ofs[0];
        r->offset[1] = ofs[1];
        int depth = blend_int(ob, "empty_image_depth", 0);
        r->depth = (uint8_t)(depth >= 0 && depth <= 2 ? depth : 0);
        int vis = blend_int(ob, "empty_image_visibility_flag", 0);
        r->side = (vis & OB_EMPTY_IMAGE_HIDE_BACK) ? REF_SIDE_FRONT : (vis & OB_EMPTY_IMAGE_HIDE_FRONT) ? REF_SIDE_BACK : REF_SIDE_DOUBLE;
        r->flags = 0;
        if (vis & OB_EMPTY_IMAGE_HIDE_PERSPECTIVE) r->flags |= REF_HIDE_PERSP;
        if (vis & OB_EMPTY_IMAGE_HIDE_ORTHOGRAPHIC) r->flags |= REF_HIDE_ORTHO;
        if (vis & OB_EMPTY_IMAGE_HIDE_NON_AXIS_ALIGNED) r->flags |= REF_AXIS_ALIGNED;
        if (blend_int(ob, "empty_image_flag", 0) & OB_EMPTY_IMAGE_USE_ALPHA_BLEND) r->flags |= REF_USE_ALPHA;
        float col[4] = { 1, 1, 1, 1 };
        blend_floats(ob, "col|color", col, 4);
        r->alpha = col[3];
        ref_image(c, data, blend_deref(ob, "iuser"), r);
        return;
    }
    if (t->type != OBJ_CAMERA || !blend_is(data, "Camera")) return;
    t->show_ref_images = (blend_int(data, "flag", 0) & CAM_SHOW_BG_IMAGE) != 0;
    int k = 0;
    for (BlendRef bg = blend_list_first(data, "bg_images"); blend_ok(bg); bg = blend_list_next(bg)) {
        bool from_clip = blend_int(bg, "source", 0) != 0; // CAM_BGIMG_SOURCE_MOVIE: a movie clip's footage
        int fl = blend_int(bg, "flag", 0);
        const MovieClip* mc = NULL;
        if (from_clip) { // the clip of the background, or the scene's active one (Camera Clip)
            const TrackingData* td = c->s->tracking;
            int ci = (fl & CAM_BGIMG_FLAG_CAMERACLIP) ? (td ? td->active_clip : -1) : bi_clip_index(c, blend_deref(bg, "clip"));
            mc = td && ci >= 0 && ci < td->clip_count ? &td->clips[ci] : NULL;
            if (!mc || !mc->path[0]) {
                c->imp->approx_cameras++;
                bi_lost(c->imp, "camera", t->name, "fundo de Movie Clip sem clip");
                continue;
            }
        }
        if (k == TL_REF_IMAGES) {
            c->imp->approx_cameras++;
            bi_lost(c->imp, "camera", t->name, "mais de %d imagens de fundo", TL_REF_IMAGES);
            break;
        }
        RefImage* r = &t->ref[k++];
        refimage_default_camera(r);
        r->flags = REF_USED;
        if (!(fl & CAM_BGIMG_FLAG_DISABLED)) r->flags |= REF_SHOW;
        if (fl & CAM_BGIMG_FLAG_EXPANDED) r->flags |= REF_EXPANDED;
        if (fl & CAM_BGIMG_FLAG_FLIP_X) r->flags |= REF_FLIP_X;
        if (fl & CAM_BGIMG_FLAG_FLIP_Y) r->flags |= REF_FLIP_Y;
        r->depth = (fl & CAM_BGIMG_FLAG_FOREGROUND) ? 1 : 0;
        r->frame_method = (fl & CAM_BGIMG_FLAG_CAMERA_CROP) ? REF_FRAME_CROP : (fl & CAM_BGIMG_FLAG_CAMERA_ASPECT) ? REF_FRAME_FIT : REF_FRAME_STRETCH;
        r->alpha = blend_float(bg, "alpha", 0.5f);
        blend_floats(bg, "offset", r->offset, 2);
        r->rotation = blend_float(bg, "rotation", 0.0f);
        r->scale = blend_float(bg, "scale", 1.0f);
        if (mc) { // the clip's movie / sequence from its start frame (as track_setup_scene puts it)
            snprintf(r->path, sizeof r->path, "%s", mc->path);
            const VideoInfo* in = video_info(mc->path, mc->source);
            if (in) image_user_for_video(&r->user, in);
            r->user.start = mc->frame_start - mc->frame_offset;
            if (blend_int(blend_member(bg, "cuser"), "render_flag", 0) & 1) r->flags |= REF_UNDISTORT; // Render Undistorted
            if (imagelib_find(c->s, mc->path) < 0) imagelib_open_media(c->s, mc->path, 0);
            continue;
        }
        ref_image(c, blend_deref(bg, "ima"), blend_member(bg, "iuser"), r);
    }
}
