// Video output of animation renders (Blender's FFmpeg Video format), without libraries of our own:
//   - MPEG-4 (.mp4) with H.264 or H.265 through Windows' Media Foundation (its Sink Writer and the system encoders;
//     we hand it NV12 in BT.709 limited range, like Blender's ffmpeg output);
//   - AVI with Motion JPEG, PNG or uncompressed frames, written by our own RIFF writer;
//   - every other container/codec of Blender's list through an ffmpeg.exe found in the PATH (raw RGB on its stdin).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "imageout.h"

typedef enum VideoBackend {
    VBACK_NONE = 0,   // not available
    VBACK_MF,         // Media Foundation
    VBACK_AVI,        // own AVI writer
    VBACK_FFMPEG,     // ffmpeg.exe
} VideoBackend;

typedef struct VideoWriter VideoWriter;

const char* video_container_id(int c); // Blender's ffmpeg.format ("MPEG4", "MKV", "QUICKTIME"...)
int video_container_from_id(const char* id);
const char* video_container_label(int c); // msgid
const char* video_codec_id(int c);     // Blender's ffmpeg.codec ("H264", "H265", "WEBM"...; "MJPEG"/"RAW" ours)
int video_codec_from_id(const char* id);
const char* video_codec_label(int c);
const char* video_quality_id(int q);   // Blender's constant_rate_factor ("MEDIUM"...)
int video_quality_from_id(const char* id);
const char* video_quality_label(int q);
const char* video_extension(int container); // ".mp4", ".mkv"...
bool video_codec_in_container(int container, int codec);
// Who writes this combination (VBACK_NONE: none; then `why` says what is missing, msgid)
VideoBackend video_backend(int container, int codec, const char** why);
// The same for a given system (video_backend asks for the one it was built for): Android has neither Media Foundation
// nor ffmpeg.exe, only our AVI writer.
typedef enum VideoPlatform { VPLAT_WINDOWS = 0, VPLAT_ANDROID, VPLAT_OTHER } VideoPlatform;
VideoPlatform video_platform(void);
VideoBackend video_backend_on(VideoPlatform platform, bool have_ffmpeg, int container, int codec, const char** why);
// ffmpeg.exe in the PATH (looked up once; "" when none)
const char* video_ffmpeg_path(void);

// Opens the movie for frames of w x h (odd sizes are padded to even ones for 4:2:0 codecs).
VideoWriter* video_open(const char* path_utf8, const OutputSettings* o, int w, int h, double fps, char* err,
                        size_t err_cap);
// One frame of 8-bit RGBA, top row first (alpha ignored).
bool video_write_frame(VideoWriter* v, const uint8_t* rgba, char* err, size_t err_cap);
// Finishes the file (false: it may be unusable). Frees v.
bool video_close(VideoWriter* v, char* err, size_t err_cap);
int video_frames_written(const VideoWriter* v);

// --- The audio track (Blender's ffmpeg.audio_codec) ----------------------------------------------------------------
typedef enum AudioCodec {
    ACODEC_NONE = 0, ACODEC_AAC, ACODEC_AC3, ACODEC_FLAC, ACODEC_MP2, ACODEC_MP3, ACODEC_OPUS, ACODEC_PCM, ACODEC_VORBIS,
    ACODEC_COUNT
} AudioCodec;
const char* audio_codec_id(int c);    // "NONE", "AAC"... (Blender's)
int audio_codec_from_id(const char* id);
const char* audio_codec_label(int c); // msgid
// The codec the writer will really use for the container and video codec (Media Foundation's MP4 only writes AAC,
// our AVI only PCM; ffmpeg.exe what the container takes), ACODEC_NONE when no track can go in.
int video_audio_codec_used(const OutputSettings* o);
// The mix rate the track is written at (AAC through Media Foundation: 44100 or 48000)
int video_audio_rate_used(const OutputSettings* o);

// Samples of the movie's sound: interleaved float, `channels` (1 or 2) at `rate`, starting with the first frame.
typedef struct VideoAudio {
    const float* data;
    int64_t frames;
    int rate, channels;
} VideoAudio;
// video_open with a sound track (audio NULL or empty: none). The samples are copied.
VideoWriter* video_open_av(const char* path_utf8, const OutputSettings* o, int w, int h, double fps, const VideoAudio* audio,
                           char* err, size_t err_cap);
int64_t video_audio_written(const VideoWriter* v); // sample frames written to the track so far
