// Sound files and their decoded samples (Blender's bSound and its aud::Sound): decoders, the resampler, the sound
// cache and the waveform peaks. No UI, no device (audio_device.h plays them, audio_mix.h mixes the sequencer).
//   - WAV (PCM 8/16/24/32 bits, float 32/64, WAVE_FORMAT_EXTENSIBLE, any channel count) and FLAC are decoded by our own
//     code; MP3, AAC (.m4a/.aac/.mp4), WMA, Ogg Vorbis (with Microsoft's Web Media Extensions) and the other formats
//     Windows knows go through Media Foundation's Source Reader (audio_mf.c).
//   - Sounds are kept as 32-bit float, interleaved, mono or stereo (more channels are mixed down, as Blender's
//     downmix to stereo), at the engine rate (audio_engine_rate: the device's mix rate, 48000 Hz without a device):
//     the windowed-sinc resampler converts them once when they load.
//   - The cache loads and resamples in a background thread and then computes the peaks (min / max / RMS per bucket
//     of 64 samples and every coarser level by 2), drawn as the strips' waveforms.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_DEFAULT_RATE 48000
#define AUDIO_PEAK_BASE 64 // samples per bucket of the finest peak level
#define AUDIO_PEAK_LEVELS 16

// Decoded samples at their own rate (float, interleaved).
typedef struct AudioPcm {
    float* data;
    int64_t frames;    // samples per channel
    int channels;      // >= 1
    int rate;          // Hz
    char codec[32];    // "PCM 16 bits", "FLAC", "MP3"... (what the file holds)
} AudioPcm;

void audio_pcm_free(AudioPcm* p);

// Decoders. err gets a message (msgid, English is fine) on failure.
bool audio_decode_wav(const uint8_t* bytes, size_t size, AudioPcm* out, char* err, size_t err_cap);
bool audio_decode_flac(const uint8_t* bytes, size_t size, AudioPcm* out, char* err, size_t err_cap);
// Media Foundation (any format it reads); false without it.
bool audio_decode_mf(const char* path_utf8, AudioPcm* out, char* err, size_t err_cap);
// The file has an audio stream Media Foundation reads (a movie: its sound becomes a strip). Opens the file (~ms).
bool audio_file_has_audio(const char* path_utf8);
// By content (RIFF/WAVE, fLaC), else Media Foundation.
bool audio_decode_file(const char* path_utf8, AudioPcm* out, char* err, size_t err_cap);
// File extensions the Add Sound dialog offers ("wav;flac;mp3;...").
const char* audio_file_extensions(void);

// Windowed-sinc resampling (a Kaiser window of 32 taps each side, scaled for downsampling). The output has
// round(frames * dst_rate / src_rate) frames; same rates copy. Channels unchanged.
bool audio_resample(const float* in, int64_t frames, int channels, int src_rate, int dst_rate, float** out,
                    int64_t* out_frames);
// Mono / stereo: more channels down to 2 (Blender's stereo downmix: front L/R, center and LFE at -3 dB, surrounds
// at -3 dB into their side); in place allowed when out == in.
int audio_downmix(const float* in, int64_t frames, int channels, float* out);

// Little writer: a WAV file of float samples as PCM 16 / 24 / 32 bits or float 32 (format: AUDIO_WAV_*).
typedef enum AudioWavFormat { AUDIO_WAV_S16 = 0, AUDIO_WAV_S24, AUDIO_WAV_S32, AUDIO_WAV_F32, AUDIO_WAV_COUNT } AudioWavFormat;
bool audio_write_wav(const char* path_utf8, const float* data, int64_t frames, int channels, int rate, int format,
                     char* err, size_t err_cap);
// The same into memory (malloc'd, *size bytes).
uint8_t* audio_wav_bytes(const float* data, int64_t frames, int channels, int rate, int format, size_t* size);

// --- Waveform peaks --------------------------------------------------------------------------------------------------
// Level k: one bucket per AUDIO_PEAK_BASE << k samples; channels merged (the min / max over them, RMS of all).
typedef struct AudioPeakLevel {
    int64_t count;
    int16_t* minmax; // 2 per bucket, -32767..32767 for -1..1 (samples past +-1 clamp)
    uint16_t* rms;   // 0..65535 for 0..1
} AudioPeakLevel;
typedef struct AudioPeaks {
    int levels;
    AudioPeakLevel level[AUDIO_PEAK_LEVELS];
} AudioPeaks;
void audio_peaks_build(const float* data, int64_t frames, int channels, AudioPeaks* out);
void audio_peaks_free(AudioPeaks* p);
// min / max / rms over the samples [a, b) of the sound, from the coarsest level that still resolves it. False when
// the range is empty.
bool audio_peaks_range(const AudioPeaks* p, int64_t a, int64_t b, float* mn, float* mx, float* rms);

// --- The sound cache --------------------------------------------------------------------------------------------------
typedef enum AudioSoundState { AUDIO_SOUND_LOADING = 0, AUDIO_SOUND_READY, AUDIO_SOUND_ERROR } AudioSoundState;

// A loaded sound, shared by every strip that plays the file (refcounted). The fields are read-only after state
// becomes READY (published with a barrier: read state first).
typedef struct AudioSound {
    char path[1024];          // absolute, UTF-8
    volatile int32_t state;   // AudioSoundState
    volatile int32_t peaks_ready;
    volatile int32_t refs;
    int rate;                 // the engine rate it was converted to
    int channels;             // 1 or 2
    int64_t frames;           // at rate
    float* data;              // interleaved
    int src_rate, src_channels;
    double duration;          // seconds
    char codec[32];
    char error[160];
    AudioPeaks peaks;
    uint64_t file_size, file_time; // what was loaded (a changed file is loaded again)
    uint32_t serial;          // unique per load (caches of the UI compare it)
} AudioSound;

// The engine rate: what new sounds are converted to (the device's mix rate once audio_device_init ran).
int audio_engine_rate(void);
void audio_set_engine_rate(int rate); // drops the cache (sounds load again at the new rate)
// The sound of a file, loading in the background when not cached yet (a new reference: release it). NULL for an
// empty path. A file that changed on disk (size / time) loads again on the next acquire after audio_cache_refresh.
AudioSound* audio_sound_acquire(const char* path_utf8);
void audio_sound_release(AudioSound* s);
// Waits until it is READY or ERROR (tests, the mixdown); false on error.
bool audio_sound_wait(AudioSound* s);
// Loads synchronously (the calling thread decodes): for tests and exporters.
AudioSound* audio_sound_load_now(const char* path_utf8);
// A sound made from samples (tests, generated tones): READY, peaks built. Path is a key ("gen:...").
AudioSound* audio_sound_from_samples(const char* key, const float* data, int64_t frames, int channels, int rate);
void audio_cache_refresh(void);  // the next acquires check the files' size and time again
int audio_cache_loading(void);   // sounds still loading (the UI shows a task)
void audio_cache_shutdown(void); // waits for the loader and frees everything unused
