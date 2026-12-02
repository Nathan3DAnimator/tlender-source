// Movies, image sequences and reference images into a .blend (the reverse of blend_import_refimage.c): an Image's
// source, the ImageUser of an Image Texture node, an image empty (empty_drawtype 8, ob->data, ob->iuser, ima_ofs and
// its flags) and a camera's background images (Camera.bg_images of CameraBGImage with their Image and ImageUser).
#include <stdio.h>
#include <string.h>

#include "blend_export_internal.h"
#include "imagelib.h"
#include "refimage.h"
#include "movieclip.h"

enum { IMA_SRC_SEQUENCE = 2, IMA_SRC_MOVIE = 3 };
enum { CAM_SHOW_BG_IMAGE = 1 << 10 };
enum { CAM_BGIMG_FLAG_EXPANDED = 1 << 1, CAM_BGIMG_FLAG_DISABLED = 1 << 3, CAM_BGIMG_FLAG_FOREGROUND = 1 << 4,
       CAM_BGIMG_FLAG_CAMERA_ASPECT = 1 << 5, CAM_BGIMG_FLAG_CAMERA_CROP = 1 << 6, CAM_BGIMG_FLAG_FLIP_X = 1 << 7,
       CAM_BGIMG_FLAG_FLIP_Y = 1 << 8 };

void exp_image_source(Exp* e, BwRef im, const char* path) {
    int li = imagelib_find(e->s, path);
    int kind = li >= 0 ? imagelib_video_kind(&e->s->images[li]) : video_path_is_movie(path) ? VIDEO_MOVIE : VIDEO_NONE;
    if (kind == VIDEO_MOVIE) bw_set_i(im, "source", IMA_SRC_MOVIE);
    else if (kind == VIDEO_SEQUENCE) bw_set_i(im, "source", IMA_SRC_SEQUENCE);
}

// Blender's ImageUser from ours (IMA_ANIM_ALWAYS = Auto Refresh).
static void write_user(BwRef iu, const ImageUser* u) {
    if (!bw_ok(iu)) return;
    bw_set_i(iu, "frames", u->frames);
    bw_set_i(iu, "sfra", u->start);
    bw_set_i(iu, "offset", u->offset);
    bw_set_i(iu, "cycl", u->cyclic ? 1 : 0);
    bw_set_flag(iu, "flag", 1, u->auto_refresh);
    bw_set_i(iu, "framenr", 1);
}

void exp_node_image_user(Exp* e, BwRef node, const char* path) {
    int li = imagelib_find(e->s, path);
    if (li < 0 || imagelib_video_kind(&e->s->images[li]) == VIDEO_NONE) return;
    BwRef st = bw_deref(node, "storage", NULL);
    if (bw_ok(st)) write_user(bw_member(st, "iuser"), &e->s->images[li].user);
}

static int colorspace_of(const Exp* e, const char* path) {
    int li = imagelib_find(e->s, path);
    return li >= 0 ? e->s->images[li].colorspace : IMAGE_COLORSPACE_SRGB;
}

void exp_empty_refs(Exp* e, const Object* o, BwRef ob) {
    if (!object_is_image_empty(o)) return;
    const RefImage* r = &o->ref[0];
    bw_set_i(ob, "empty_drawtype", 8); // OB_EMPTY_IMAGE
    bw_set_ptr(ob, "data", 0, r->path[0] ? exp_write_image(e, r->path, colorspace_of(e, r->path), IMAGE_ALPHA_STRAIGHT) : 0);
    bw_set_fv(ob, "ima_ofs", r->offset, 2);
    bw_set_i(ob, "empty_image_depth", r->depth);
    int vis = 0;
    if (r->flags & REF_HIDE_PERSP) vis |= 1 << 0;
    if (r->flags & REF_HIDE_ORTHO) vis |= 1 << 1;
    if (r->side == REF_SIDE_FRONT) vis |= 1 << 2; // hide the back
    if (r->side == REF_SIDE_BACK) vis |= 1 << 3;
    if (r->flags & REF_AXIS_ALIGNED) vis |= 1 << 4;
    bw_set_i(ob, "empty_image_visibility_flag", vis);
    bw_set_i(ob, "empty_image_flag", (r->flags & REF_USE_ALPHA) ? 1 : 0);
    float col[4] = { o->color[0], o->color[1], o->color[2], r->alpha };
    bw_set_fv(ob, "col|color", col, 4);
    BwRef iu = exp_proto(e, "ImageUser", NULL);
    write_user(iu, &r->user);
    bw_set_ptr(ob, "iuser", 0, bw_ok(iu) ? iu.addr : 0);
}

void exp_camera_refs(Exp* e, const Object* o, BwRef ca) {
    bw_set_flag(ca, "flag", CAM_SHOW_BG_IMAGE, o->show_ref_images);
    bw_list_clear(ca, "bg_images");
    for (int k = 0; k < TL_REF_IMAGES; k++) {
        const RefImage* r = &o->ref[k];
        if (!(r->flags & REF_USED)) continue;
        BwRef bg = exp_proto(e, "CameraBGImage", "CameraBGImage.ima CameraBGImage.clip");
        if (!bw_ok(bg)) return;
        int fl = 0;
        if (r->flags & REF_EXPANDED) fl |= CAM_BGIMG_FLAG_EXPANDED;
        if (!(r->flags & REF_SHOW)) fl |= CAM_BGIMG_FLAG_DISABLED;
        if (r->depth == 1) fl |= CAM_BGIMG_FLAG_FOREGROUND;
        if (r->frame_method == REF_FRAME_FIT) fl |= CAM_BGIMG_FLAG_CAMERA_ASPECT;
        if (r->frame_method == REF_FRAME_CROP) fl |= CAM_BGIMG_FLAG_CAMERA_ASPECT | CAM_BGIMG_FLAG_CAMERA_CROP; // Blender's Crop is both
        if (r->flags & REF_FLIP_X) fl |= CAM_BGIMG_FLAG_FLIP_X;
        if (r->flags & REF_FLIP_Y) fl |= CAM_BGIMG_FLAG_FLIP_Y;
        bw_set_i(bg, "flag", fl);
        // the footage of a movie clip of the scene (Setup Tracking Scene, a .blend's clip background): a Movie Clip
        // background, undistorted when REF_UNDISTORT (Render Undistorted)
        uint64_t clip = 0;
        const TrackingData* td = e->s->tracking;
        for (int i = 0; td && r->path[0] && i < td->clip_count && i < EXP_MAX_CLIPS && !clip; i++)
            if (strcmp(td->clips[i].path, r->path) == 0) clip = e->clip_addr[i];
        bw_set_i(bg, "source", clip ? 1 : 0); // CAM_BGIMG_SOURCE_MOVIE / IMAGE
        bw_set_f(bg, "alpha", r->alpha);
        bw_set_fv(bg, "offset", r->offset, 2);
        bw_set_f(bg, "rotation", r->rotation);
        bw_set_f(bg, "scale", r->scale);
        bw_set_ptr(bg, "ima", 0, r->path[0] && !clip ? exp_write_image(e, r->path, colorspace_of(e, r->path), IMAGE_ALPHA_STRAIGHT) : 0);
        bw_set_ptr(bg, "clip", 0, clip);
        if (clip) bw_set_i(bw_member(bg, "cuser"), "render_flag", (r->flags & REF_UNDISTORT) ? 1 : 0);
        write_user(bw_member(bg, "iuser"), &r->user);
        bw_list_append(ca, "bg_images", bg);
    }
}
