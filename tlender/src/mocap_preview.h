// The Mocap tab's video preview in real time (PC). The tab shows the video's frame at the scene's frame; before, it asked
// video_in for that one frame only when it was needed (video_in_show_within, 20 ms at most) and showed the last frame it
// had meanwhile: playing, every frame waited for its own decode (a 4K phone video: ~55 ms a frame, more than a frame at
// 30 a second), and a drag along the timeline left dozens of stale frames queued that the decoder went on decoding.
// Now, as RGB MoCap's own window does (mocap/video.py ensure_preview: a 1280x720 "preview.mp4" with a short GOP that
// decodes fast, the analysis video unchanged):
//   - a preview copy of a video larger than 1280x720: <home>/cache/preview/<key>/<stem>.mp4, made in the background with
//     the installation's FFmpeg (scaled, GOP 12, -tune fastdecode, the same frames and times), used once it is there and
//     its frame count matches; until then the original;
//   - playing (the frame moves forward by a little): the next frames asked ahead (video_in_prefetch), so they are
//     decoded before they are shown; a jump (a drag, a click on the timeline): only that frame is asked for (the stale
//     ones are dropped);
//   - the frame actually shown is known (mpv_shown), so the bones and boxes over the video use the same frame.
#pragma once
#include <stdbool.h>
#include <stddef.h>

struct TlImage;
struct MocapJob;

typedef struct MocapPreview {
    char video[1024];  // the original
    char proxy[1200];  // the preview copy ("" none)
    bool proxy_ready;
    struct MocapJob* job; // making the copy
    char partial[1220];
    int frames;        // the video's frames
    double fps;
    int last_k;        // the last frame asked (0-based), -1 none
    double last_t;
    int ahead;         // frames asked ahead while playing (12)
    double wait;       // seconds show waits for a missing frame (0.02)
} MocapPreview;

void mpv_init(MocapPreview* p);
void mpv_free(MocapPreview* p);
// A video opened (frames and fps from video_info). home: the engine's folder for the preview copy (NULL or "": none;
// TLENDER_MOCAP_PREVIEW_PROXY=0 turns the copy off). width/height: the video's, as shown.
void mpv_open(MocapPreview* p, const char* video, int frames, double fps, int width, int height, const char* home);
// The copy's job (main thread, every frame): true when the copy became ready now.
bool mpv_poll(MocapPreview* p);
// The file the frames come from (the copy when ready).
const char* mpv_path(const MocapPreview* p);
// Shows the video's frame k (0-based) into dst: true when dst changed. now: seconds (the playing detection).
// legacy: the old way (one frame asked when needed), for the measure.
bool mpv_show(MocapPreview* p, int k, double now, struct TlImage* dst, bool legacy);
// The frame dst holds (0-based; -1 none).
int mpv_shown(const struct TlImage* dst);
