// Mocap by video, MC2: the sources of a take put on one clock (pure: no UI, no scene). Each source has its own clock;
// the take's time is  T = sync_offset + sync_scale * t_source  (MocapSource). sync_scale != 1 is the clock drift (a
// linear deviation along the take: a camera whose crystal runs 300 ppm fast, a 29.97 file labeled 30); different and
// variable frame rates come in through each source's frame_time (seconds on its own clock, one per frame).
//
// Methods (each gives a map between two sources and a confidence 0..1). Per pair the choice is automatic: the most
// precise (residual over the points used) of the trusted ones (confidence >= 0.3), else the most confident; methods
// that agree to a frame raise its confidence.
//   - Sound (MOCAP_SYNC_AUDIO): coarse search on an onset envelope (spectral flux, 100 Hz) correlated window by window
//     against the whole other track, then GCC-PHAT on short windows of the 16 kHz sound with the source warped by the
//     coarse map (sub-sample peaks), and a robust line through the windows (offset + drift). A band filter
//     (default 250..4000 Hz) and a notch of the steady tones found in each track's long-term spectrum (a drone's
//     propeller harmonics, a hum) keep the noise out; PHAT whitens the rest.
//   - Image (MOCAP_SYNC_IMAGE): brightness edges of the frame's mean luma (a flash, a light switched on or off, a slate
//     screen), timed to a fraction of a frame from the partial brightness of the frame the edge falls in, matched
//     between the sources by sign (RANSAC with drift) and fitted.
//   - Movement (MOCAP_SYNC_MOTION): for a source without useful sound: the velocities of the same 2D points seen by
//     both views (the person's joints; MC3 gives them) over a fixed ~0.1 s base (the same filter at any frame rate),
//     relative to the person's centroid and size in those frames (a camera that pans or flies does not count); two
//     channels per point, the speed and the signed vertical velocity (a level camera sees the vertical motion alike
//     from any side; with the speed alone a side and a front view disagreed by up to 12 ms), compressed and
//     normalized, correlated across the views window by window (coarse at 100 Hz by FFT, then fine: 8 s windows
//     every 1.5 s, lags every 4 ms refined by a parabola), and the same robust line.
//   - Manual (MOCAP_SYNC_MANUAL): marks with the same id in two sources (the "Mark clap" button); one mark gives the
//     offset (the drift from the best automatic method when it is sure), two or more give offset and drift. An
//     automatic estimate that agrees with the marks (within 0.15 s: a clap marked a few frames off) is kept (it is more
//     precise) and the marks confirm it.
// With 3+ sources every pair is measured and the take is a maximum spanning tree on the confidences from the reference
// (a drone without useful sound syncs to the phone by movement, the phone to the webcam by sound).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mocap_take.h" // MocapSource (MC1)

#define MOCAP_SYNC_MAX_SOURCES 16

typedef int MocapSyncMethod; // the MOCAP_SYNC_* values of mocap_take.h (MC1 owns them; IMAGE is the flash/brightness method)
const char* mocap_sync_method_id(int method); // "none", "clock", "audio", "image", "motion", "manual" (not translated: ids)

// What one source brings; every part is optional and borrowed (not copied, not freed).
typedef struct MocapSyncInput {
    const MocapSource* src; // frame_count, frame_time (NULL: k / fps_nominal), fps_nominal
    // Sound: interleaved float samples; audio_start = the source's time of sample 0 (seconds).
    const float* audio;
    int64_t audio_frames;
    int audio_channels, audio_rate;
    double audio_start;
    // Mean brightness of each frame (0..1, frame_count values; mocap_sync_luma for RGBA frames).
    const float* luma;
    // 2D points: frame_count * point_count * 2 (pixels); point_conf: frame_count * point_count (NULL: all valid;
    // <= 0.2 or NaN coordinates: missing). The same index is the same point (joint) in every source.
    const float* points;
    const float* point_conf;
    int point_count;
} MocapSyncInput;

typedef struct MocapSyncMark {
    int source; // index into the inputs
    int id;     // marks with the same id in two sources are the same instant (a clap)
    double t;   // seconds on the source's clock
} MocapSyncMark;

typedef struct MocapSyncOptions {
    int reference;         // the source whose clock is the take's (-1: automatic, the best connected)
    double max_drift;      // |scale - 1| allowed (default 0.005 = 5000 ppm)
    double max_offset;     // largest |offset| searched, seconds (0: anything the tracks allow)
    bool fit_drift;        // estimate the drift (default true; false: scale stays 1)
    float band_lo, band_hi; // the sound's band, Hz (default 250, 4000)
    bool notch_tones;      // remove the steady tones (drone propellers, hum; default true)
    unsigned methods;      // bit (1 << MocapSyncMethod) per automatic method used (default: all)
    float min_confidence;  // a pair below it does not link two sources (default 0.15)
    float exposure;        // the cameras' exposure as a fraction of the frame interval (default 1: the frame's whole
                           // interval; the brightness edges' sub-frame timing)
} MocapSyncOptions;
void mocap_sync_default_options(MocapSyncOptions* o);

// One method's map between two sources a -> b:  t_b = offset + scale * t_a.
typedef struct MocapSyncEstimate {
    int method;        // MocapSyncMethod; NONE when not measured
    bool ok;
    double offset, scale;
    float confidence;  // 0..1
    double residual_ms; // RMS of the points the line went through
    int used, tried;   // windows / events / marks used and evaluated
    bool confirmed;    // an automatic estimate the manual marks agree with
} MocapSyncEstimate;

typedef struct MocapSyncResult {
    int count, reference;
    double offset[MOCAP_SYNC_MAX_SOURCES], scale[MOCAP_SYNC_MAX_SOURCES]; // T = offset + scale * t_source
    float confidence[MOCAP_SYNC_MAX_SOURCES]; // product of the confidences along the path to the reference (1 for it)
    int method[MOCAP_SYNC_MAX_SOURCES];       // the method of the link to its parent
    int parent[MOCAP_SYNC_MAX_SOURCES];       // -1: the reference or not linked
    bool linked[MOCAP_SYNC_MAX_SOURCES];
    // Every pair (i < j) and method, the map i -> j; best[i][j] is the chosen one.
    MocapSyncEstimate pair[MOCAP_SYNC_MAX_SOURCES][MOCAP_SYNC_MAX_SOURCES][MOCAP_SYNC_METHOD_COUNT];
    MocapSyncEstimate best[MOCAP_SYNC_MAX_SOURCES][MOCAP_SYNC_MAX_SOURCES];
    double ms_method[MOCAP_SYNC_METHOD_COUNT]; // time spent per method (preparation + pairs)
    double ms_total;
} MocapSyncResult;

// All the sources at once (up to MOCAP_SYNC_MAX_SOURCES). marks may be NULL. False when count < 1.
bool mocap_sync_run(const MocapSyncInput* in, int count, const MocapSyncMark* marks, int mark_count,
                    const MocapSyncOptions* opt, MocapSyncResult* out);
// Writes sync_offset / sync_scale / sync_confidence into the sources (index i of the run).
void mocap_sync_apply(const MocapSyncResult* r, MocapSource* sources, int count);

// One method between two sources (the UI's readout, the tests). The map a -> b.
bool mocap_sync_pair(const MocapSyncInput* a, const MocapSyncInput* b, int method, const MocapSyncOptions* opt,
                     MocapSyncEstimate* out);

// --- Helpers ----------------------------------------------------------------------------------------------------
// Mean Rec.709 luma of an RGBA8 frame (0..1; every 2nd pixel of every 2nd row).
float mocap_sync_luma(const uint8_t* rgba, int w, int h);
// The brightness of every frame of a movie or sequence (video_in; frames 1..count). out: count values. False when a
// frame cannot be read.
bool mocap_sync_luma_from_video(const char* path, int kind, int count, float* out);
// A sound file's samples as mono at its own rate (audio_decode_file + a mix of the channels). Free *mono with free().
bool mocap_sync_load_audio(const char* path_utf8, float** mono, int64_t* frames, int* rate, char* err, size_t err_cap);
// A manual mark moved to the sharpest sound onset (or, without sound, the brightness edge) within +-radius seconds of
// t; t itself when there is none.
double mocap_sync_snap_mark(const MocapSyncInput* in, double t, double radius);
// The source's time of frame k (frame_time, or k / fps_nominal).
double mocap_sync_frame_time(const MocapSource* s, int k);
