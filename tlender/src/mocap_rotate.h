// Turning the video on the Mocap tab (PC): a phone sometimes records on its side or upside down. Per video, 90, 180 or
// 270 degrees clockwise on top of the rotation the file keeps (a phone's portrait video: video_in and RGB MoCap's
// FFmpeg already apply that one, so the preview shows it upright and `prepare` gets it right).
//   - The preview shows the original turned (no copy needed to look at it).
//   - The engine gets a turned copy: <home>/cache/rotated/<key>/<stem>_r<deg>.mp4, made by _tlender/tlender_rotate.py
//     with the installation's FFmpeg (the pixels turned, H.264 CRF 14, the same frames and times), reused when it
//     exists. The copy is a file of its own, so RGB MoCap's project for it is another one (its key is the path): the same
//     video turned differently is another project; turning back to 0 is the original's project again.
//   - "@rotate" is a job of the session's queue (before `prepare`), with progress, cancel and its step in the bar.
//   - Looking for a person on its side: Tlender's networks (mocap_nn.h: YOLOX-m + RTMW-x) on a few frames in the 4
//     rotations; the one where the torso stands up (shoulders over hips, head over shoulders) with the best confidence
//     wins, and when it is not the current one the tab asks "parece estar de lado: girar?".
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct MocapSession;
struct MsJob;
struct TlImage;

// The turned copy of `original` (its path, size and date make the key: a changed file gets a new copy).
void mrot_copy_path(const char* home, const char* original, int rotation, char* out, size_t cap);
// The session's video turned (0 = the original): ms->video becomes the copy (another project) or the original again.
// The trim (ms->start, ms->end) stays: turning does not change the time.
void ms_set_rotation(struct MocapSession* ms, const char* original, int rotation);
// What the preview reads: the original (the tab turns its frames by ms->rotation).
const char* ms_preview_video(const struct MocapSession* ms);
// ms_start_queue's hook: a queue that prepares the turned video gets "@rotate" first when the copy is not there yet.
void ms_rotate_prepend(struct MocapSession* ms);
// start_next's hook for "@rotate" (args: original, degrees, copy). False with ms->status.
bool ms_rotate_start(struct MocapSession* ms, struct MsJob* j);

// 32-bit pixels turned clockwise by rotation (0, 90, 180, 270): rows top first, or bottom first (TlImage's texels).
// dst holds w * h pixels; at 90 and 270 it is h wide and w high.
void mrot_pixels(const uint32_t* src, int w, int h, int rotation, bool bottom_first, uint32_t* dst);
// A TlImage's texels turned in place (width and height swap at 90 and 270).
void mrot_image(struct TlImage* im, int rotation);
// A frame size after turning.
void mrot_size(int w, int h, int rotation, int* ow, int* oh);
int mrot_normalize(int degrees); // to 0, 90, 180 or 270

// How much a body stands up in the picture: its 17 COCO points (pixels, y down) and their confidence (0..1). About the
// mean confidence when the torso points up (shoulders over the hips, the head over the shoulders), 0 when it points
// down or sideways or the torso is not seen.
float mrot_upright_score(const float (*kp)[2], const float* conf);
// The rotation the 4 candidates' scores (0, 90, 180, 270 clockwise) ask for: 0 when the video already stands up or
// nothing is sure.
int mrot_suggest(const float score[4]);

// Looking at the video for a person on its side or upside down, on a thread of its own (a few frames, ~2-5 s with the
// models' loading). frames: the video's (video_info, main thread).
typedef struct MrotGuess MrotGuess;
MrotGuess* mrot_guess_start(const char* video, int frames);
// true when it ended: the suggestion (0 none) and the scores; note says why nothing was found (no networks, no person).
bool mrot_guess_done(MrotGuess* g, int* suggestion, float score[4], char* note, size_t cap);
void mrot_guess_free(MrotGuess* g); // stops it and waits for the thread
