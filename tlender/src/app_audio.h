// Sound in the app (the Video Editing workspace and the timeline): the output device and the mixer's plan kept up to
// date with the scene's sequencer, playback with the timeline (Sync to Audio, Frame Dropping, Play Every Frame),
// scrubbing (moving the playhead by hand plays one frame of sound), adding sounds, the mixdown and the movie's track.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "sequencer.h"

void app_audio_init(App* app);     // the output (TLENDER_AUDIO_NULL=1: the null device: no sound, the same clock)
void app_audio_shutdown(App* app);
// Once per frame (before app_anim_tick): sounds that finished loading set their strips' length, the plan follows the
// sequencer, playback starts / stops / seeks with the timeline, the playhead moved by hand scrubs.
void app_audio_tick(App* app);
// Sync to Audio: the frame the sound is at (the timeline's playback shows it). False when the playback follows the
// clock instead (another sync mode, no sound playing, reverse / other speeds).
bool app_audio_sync_frame(App* app, double* frame);
// The playhead Sync to Audio set (the frame the sound plays now), or INT_MIN after a wrap / any other move
void app_audio_synced(int frame);
void app_audio_file_loaded(App* app); // a new or opened file: no scrub for the frame it jumps to

Sequencer* app_seq(App* app);      // the scene's sequencer (made on first use)
// A sound strip of a file at frame (on a free channel from `channel` up), one undo step. Returns the strip, -1.
int app_audio_add_sound(App* app, const char* path, int channel, double frame);
void app_audio_add_sound_dialog(App* app, int channel, double frame); // the file dialog, then app_audio_add_sound
// Is it a sound file (by extension)? For the drops on the window.
bool app_audio_is_sound_file(const char* path);

// The scene's sound from frame `first` to `last` (inclusive) at `rate` (stereo or mono), every sound loaded first.
// NULL when the scene has no audible strips (or without memory). *frames gets the sample frames.
float* app_audio_render_range(App* app, int first, int last, int rate, int channels, int64_t* frames);
bool app_audio_has_sound(App* app); // audible strips in the scene
// Render > Render Audio: the mixdown of the scene's frame range to a WAV file (format: AudioWavFormat).
bool app_audio_mixdown(App* app, const char* path, int format, int rate, int channels, char* err, size_t err_cap);
void app_audio_mixdown_dialog(App* app); // asks for the file, writes it, reports
// What the mixer is doing (the status bar and the sequencer's header: no sound in UI tests)
void app_audio_status_text(App* app, char* out, size_t cap);
