// The audio output (Blender's audio device): a thread that feeds the system's default output through WASAPI (shared
// mode, 32-bit float stereo at the device's mix rate, 20 ms buffers) from the mixer's plan (audio_mix.h). Without a
// device (or when it fails) a null device consumes the samples at the speed of the clock, so playback and the clock
// behave the same.
//   - play / stop / seek: the scene's timeline from a sample; a seek fades in over AUDIO_DECLICK samples, a stop
//     fades out over as many (no clicks);
//   - scrub: plays `n` samples from a position and stops (Blender's audio scrubbing: one frame of sound each time the
//     playhead moves by hand);
//   - the clock: the scene sample being heard now (what the device has played, from its IAudioClock, plus the time
//     since): the AV-sync of the timeline's playback reads it.
// Every call is for the main thread; the plan is handed over (owned by the device from then on, freed on the main
// thread by audio_device_collect when the audio thread let it go).
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct MixPlan;

#define AUDIO_DECLICK 96

typedef struct AudioDeviceStatus {
    bool running;        // the thread runs
    bool hardware;       // a real device (false: the null device)
    int rate;            // mix rate
    int buffer_frames;   // device buffer
    int state;           // 0 stopped, 1 playing, 2 scrubbing
    int64_t position;    // scene sample the mixer renders next
    int64_t written;     // frames given to the device since it started
    float peak[2];       // peak of the last rendered block (meters)
    int underruns;       // buffers the thread could not fill in time
    char name[128];      // the device's name
    char error[160];
} AudioDeviceStatus;

// Starts the thread (null_device: never opens the hardware, for tests). True when it runs.
bool audio_device_init(bool null_device);
void audio_device_shutdown(void);
bool audio_device_running(void);
int audio_device_rate(void); // AUDIO_DEFAULT_RATE before init
// The plan the thread mixes from (NULL: silence). Takes ownership.
void audio_device_set_plan(struct MixPlan* plan);
// Plans the thread let go of are freed here (call once per frame).
void audio_device_collect(void);

void audio_device_play(int64_t sample);
void audio_device_stop(void);
void audio_device_seek(int64_t sample);
void audio_device_scrub(int64_t sample, int64_t n);
bool audio_device_playing(void); // play (not scrub) in progress
// The scene sample being heard now (fractional); false when nothing plays.
bool audio_device_clock(double* sample);
void audio_device_status(AudioDeviceStatus* out);
