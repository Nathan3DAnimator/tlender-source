// Video input: movies and image sequences as frames (Blender's image sources Movie and Image Sequence).
//   - Movies: Windows' Media Foundation Source Reader (MP4, MOV, AVI, MKV... whatever the system opens: H.264, H.265,
//     MJPEG, VP9 with its extension...), converted to RGB32 by its video processor; frame-exact seeking (a seek to the
//     key frame before, then decoding forward until the frame's timestamp). The AVI files Tlender writes (Motion JPEG,
//     PNG, uncompressed: videoout.c) are read by our own RIFF reader first (exact and fast), MF for the rest.
//   - Sequences: the files of a numbered name ("shot_0001.png", "shot_####.exr"), read by the program's readers (PNG,
//     JPEG, Radiance HDR, OpenEXR); a gap (a missing number) shows the nearest earlier file.
// Each source decodes on a thread of its own into a cache of frames shared by every source, with a memory budget
// (least recently used frames go first). The main thread asks for a frame without waiting (it gets it when it is in
// the cache and asks the thread for it and the next ones otherwise) or waits for it (the renders).
//
// The frames are TlImage texels (image.h), so an image of the scene shows one by copying it into its cache entry
// (video_in_show): the renderers, the viewport and the editors that read the image's key see the frame.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "image.h"

typedef enum VideoKind { VIDEO_NONE = 0, VIDEO_MOVIE = 1, VIDEO_SEQUENCE = 2 } VideoKind;

typedef struct VideoInfo {
    int kind;            // VideoKind; VIDEO_NONE with error set when the file cannot be read
    int width, height;   // the first frame's
    double fps;          // movies: the file's frame rate (0 for sequences)
    int frame_count;     // movies: frames; sequences: last - first + 1 (the gaps count)
    int first, last;     // sequences: the first and last file numbers found; movies: 1 and frame_count
    int file_count;      // sequences: files found
    int digits;          // sequences: the number's digits ("0001": 4)
    char codec[16];      // movies: "H264", "HEVC", "MJPG"... (the file's, as far as known)
    bool timed;          // movies: frames numbered by the file's sample table (MP4/MOV: each frame's own time), not by
                         // timestamp x fps; exact with a variable frame rate (phones drop and stretch frames)
    bool variable_rate;  // movies: the frames are not evenly spaced (a frame dropped somewhere, a wandering rate)
    int rotation;        // movies: the turn the file keeps, already applied to the frames (degrees clockwise: a
                         // phone's portrait video is stored on its side; 0, 90, 180, 270)
    char backend[24];    // "Media Foundation", "AVI", "sequência"
    char error[160];
} VideoInfo;

// Blender's ImageUser: which frame of a movie or sequence a user (a node, a camera's background, an image empty) shows
// at a scene frame.
typedef struct ImageUser {
    int frames;        // frames used (Blender's Frames)
    int start;         // scene frame that shows frame 1 (Start Frame)
    int offset;        // added to the frame number (Offset)
    bool cyclic;       // the frames repeat (Cyclic)
    bool auto_refresh; // follows the timeline (Auto Refresh; off: keeps the frame it shows)
} ImageUser;
void image_user_default(ImageUser* u); // Blender's: 100 frames from frame 1, offset 0, auto refresh
// Blender's BKE_image_user_frame_get: the frame number (movies: 1..; sequences: the file number) at a scene frame.
int image_user_frame(const ImageUser* u, int scene_frame);
// What Blender's Open sets: a movie's every frame from scene frame 1; a sequence's files, the first one at frame 1
// (offset = first - 1).
void image_user_for_video(ImageUser* u, const VideoInfo* info);

// Movie files by their extension (.mp4 .mov .avi .mkv .webm .m4v .wmv .mpg .mpeg .mts .m2ts .ogv .flv).
bool video_path_is_movie(const char* path);
// Blender's BLI_path_sequence_decode on the file name: the last run of digits (or of '#') of the name without its
// extension. head: everything before it (folder included), tail: after it (the extension). False without one.
bool video_sequence_split(const char* path, char* head, size_t head_cap, char* tail, size_t tail_cap, int* number,
                          int* digits);
// The file of number n in the sequence of `path` (its digits, at least that many: Blender's frame numbers).
void video_sequence_file(const char* path, int n, char* out, size_t cap);
// The files of the sequence of `path` in its folder: first and last numbers and how many. False with none.
bool video_sequence_scan(const char* path, int* first, int* last, int* count, int* digits);

// What a path holds, opened on first use and kept (main thread). kind is the source: VIDEO_MOVIE or VIDEO_SEQUENCE.
// NULL for an empty path.
const VideoInfo* video_info(const char* path, int kind);

// Frame numbers: a movie's are 1..frame_count (Blender's framenr), a sequence's are its file numbers.
// The frame copied into dst (an image cache entry: its texels, alpha, float data replaced; revision bumped), and
// dst->anim_frame set. wait: decoded now when it is not in the cache (blocking); else false when it is not ready
// (asked for: the thread decodes it) and dst keeps what it shows. A missing frame (past the end, unreadable) shows
// the nearest frame that exists.
bool video_in_show(const char* path, int kind, int frame, bool wait, TlImage* dst);
// The same, waiting at most max_wait seconds for a frame that is not in the cache (the interface: a slow decoder, a 4K
// HEVC from a phone, must not hold it). False with dst untouched when the frame is not ready by then: it stays asked
// for, a later call shows it.
bool video_in_show_within(const char* path, int kind, int frame, double max_wait, TlImage* dst);
// The frames the source should have next (the next ones while playing), the first ones first. Frames already in the
// cache only become recent.
void video_in_prefetch(const char* path, int kind, const int* frames, int count);
// The frame as top-row-first RGBA8 straight alpha (malloc'd; the tests and the PNG export). NULL when unreadable.
uint8_t* video_in_read_rgba(const char* path, int kind, int frame, int* w, int* h);
// The frame actually stored for frame (the gap's earlier file, the clamped movie frame): -1 when nothing can be shown.
int video_in_resolve(const char* path, int kind, int frame);
// When a movie's frame shows, in seconds after its first frame: the file's own time (info.timed), else (frame-1)/fps.
// -1 for sequences and unreadable files.
double video_in_frame_seconds(const char* path, int kind, int frame);

// The memory the cached frames may take (bytes, default 1 GB); what they take now.
void video_in_set_budget(size_t bytes);
size_t video_in_budget(void);
size_t video_in_memory(void);
int video_in_cached_frames(void);
// Forgets a source (its file changed: Reload) and its frames.
void video_in_reload(const char* path);
// Stops the threads and frees everything (end of the program, the tests).
void video_in_shutdown(void);
// The time the decoder threads spent decoding and the frames they decoded (since the last reset).
void video_in_decode_stats(double* seconds, int* frames, bool reset);

// The file dialog's extensions of everything an image can open (stills, sequences' frames, movies).
#define VIDEO_OPEN_EXTENSIONS "png;jpg;jpeg;exr;hdr;mp4;mov;avi;mkv;webm;m4v;wmv;mpg;mpeg;mts;m2ts;ogv"
