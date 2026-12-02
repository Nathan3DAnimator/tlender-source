// easy_flow.h: the decisions behind the F2 beginner fixes.
#include "easy_flow.h"

#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

// The folder of a file's path; "." for a bare name. A drive's root keeps its separator ("C:\").
static void folder_of(const char* path, char* out, size_t cap) {
    if (!cap) return;
    const char* last = NULL;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') last = p;
    if (!last) {
        snprintf(out, cap, ".");
        return;
    }
    size_t n = (size_t)(last - path);
    if (n == 0 || path[n - 1] == ':') n++;
    snprintf(out, cap, "%.*s", (int)n, path);
}

void render_plan(const Scene* s, const char* base_dir, RenderPlan* p) {
    memset(p, 0, sizeof *p);
    OutputSettings o = s->render.out; // a copy: validating must not change the scene
    output_settings_validate(&o);
    p->first = s->frame_start;
    p->last = s->frame_end;
    p->frames = p->last >= p->first ? p->last - p->first + 1 : 0;
    p->video = imf_is_video(o.file_format);
    if (p->video) {
        output_movie_path(&o, base_dir, p->first, p->last, video_extension(o.video_container), p->path, sizeof p->path);
    } else {
        char frame[EASY_PATH_MAX];
        output_frame_path(&o, base_dir, p->first, frame, sizeof frame);
        folder_of(frame, p->path, sizeof p->path);
    }
}

void render_plan_text(const Scene* s, const RenderPlan* p, char* out, size_t cap) {
    if (!cap) return;
    if (p->video) {
        snprintf(out, cap, TR("Um vídeo com %d quadros (%d a %d): %s"), p->frames, p->first, p->last, p->path);
        return;
    }
    snprintf(out, cap, TR("%d imagens %s (quadros %d a %d) na pasta %s"), p->frames, TR(imf_label(s->render.out.file_format)),
             p->first, p->last, p->path);
    if (!s->render.out.use_overwrite) {
        size_t n = strlen(out);
        snprintf(out + n, cap - n, " %s", TR("(os quadros que já existem são pulados)"));
    }
}

void render_set_video(OutputSettings* o, VideoPlatform platform, bool have_ffmpeg) {
    bool mp4 = video_backend_on(platform, have_ffmpeg, VID_MPEG4, VCODEC_H264, NULL) != VBACK_NONE;
    o->file_format = IMF_FFMPEG;
    o->video_container = mp4 ? VID_MPEG4 : VID_AVI;
    o->video_codec = mp4 ? VCODEC_H264 : VCODEC_MJPEG;
    output_settings_validate(o);
}

ParentArmMenu parent_arm_menu(const Scene* s) {
    if (s->active < 0 || s->active >= s->object_count) return PARENT_ARM_HIDDEN;
    if (object_armature_c(s, &s->objects[s->active])) return PARENT_ARM_ENABLED;
    for (int i = 0; i < s->object_count; i++)
        if (i != s->active && s->objects[i].selected && object_armature_c(s, &s->objects[i])) return PARENT_ARM_WRONG_ORDER;
    return PARENT_ARM_HIDDEN;
}

const KeyMenuKind* timeline_key_submenus(int* count) {
    static const KeyMenuKind kinds[] = { KEYMENU_INTERP, KEYMENU_EASING, KEYMENU_TYPE, KEYMENU_EXTRAP };
    *count = (int)(sizeof kinds / sizeof *kinds);
    return kinds;
}

void render_done_set(RenderDone* d, const char* path, int frames, bool video) {
    memset(d, 0, sizeof *d);
    if (frames <= 0 || !path || !path[0]) return;
    d->valid = true;
    d->video = video;
    d->frames = frames;
    snprintf(d->path, sizeof d->path, "%s", path);
}

void render_done_folder(const RenderDone* d, char* out, size_t cap) { folder_of(d->path, out, cap); }

const char* render_done_name(const RenderDone* d) {
    const char* name = d->path;
    for (const char* p = d->path; *p; p++)
        if (*p == '/' || *p == '\\') name = p + 1;
    return name;
}

bool render_done_copy(const RenderDone* d, const char* dst) {
    if (!d->valid || !dst || !dst[0] || !strcmp(d->path, dst)) return false;
    FILE* in = tl_fopen(d->path, "rb");
    if (!in) return false;
    FILE* out = tl_fopen(dst, "wb");
    bool ok = out != NULL;
    char buf[16384];
    size_t n;
    while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0) ok = fwrite(buf, 1, n, out) == n;
    ok = ok && !ferror(in);
    fclose(in);
    if (out && fclose(out) != 0) ok = false;
    return ok;
}
