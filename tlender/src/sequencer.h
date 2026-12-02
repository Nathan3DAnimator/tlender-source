// The sequencer of the scene (Blender's Video Sequencer): the sounds (bSound datablocks: a name and a file), the
// channels and the strips placed on them: sound strips and the picture's (movies, images, colors, text, adjustment
// layers, effects: SeqType). Pure data and the editing operations (no UI, no audio device): add, cut (soft / hard),
// duplicate, delete, mute, lock, select, move and trim with snapping, fades and the volume / pan / opacity curves.
// audio_mix.h turns it into what the mixer plays, seq_render.h into the picture of a frame.
//
// Times are frames of the scene (fractional allowed, as Blender 4+'s frame_start). A strip shows the sound from
// `start` (where its content begins) on, over `len` frames of content; `offs_start` / `offs_end` trim the ends
// (Blender's frame_offset_start / end) and `content_start` skips the beginning of the sound (a hard cut's,
// Blender's anim_startofs). The visible part is [start + offs_start, start + len - offs_end).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "action.h"

#define SEQ_NAME_LEN 64
#define SEQ_PATH_LEN 1024
#define SEQ_MAX_CHANNELS 128 // Blender's

typedef struct SeqSound {
    char name[SEQ_NAME_LEN];  // Blender's bSound name ("voice.wav")
    char path[SEQ_PATH_LEN];  // absolute file path (the .tlend keeps it relative to itself)
} SeqSound;

// The strip types (Blender's Sequence.type, the video editor's): the sound strips play, the others make the picture
// (seq_render.h). Effects take the strips input1/input2 (Cross, Gamma Cross, Wipe, the blends: two; Glow, Gaussian
// Blur, Speed Control: one; Multicam: none, it shows a channel).
typedef enum SeqType {
    SEQ_TYPE_SOUND = 0,
    SEQ_TYPE_MOVIE,      // a movie file (video_in.h)
    SEQ_TYPE_IMAGE,      // a still image or an image sequence (media_kind)
    SEQ_TYPE_COLOR,      // a solid color
    SEQ_TYPE_TEXT,       // text drawn with a font
    SEQ_TYPE_ADJUSTMENT, // what the channels below make, through this strip's settings
    SEQ_TYPE_CROSS,      // effects from here on (seq_type_is_effect)
    SEQ_TYPE_GAMMA_CROSS,
    SEQ_TYPE_WIPE,
    SEQ_TYPE_ADD,
    SEQ_TYPE_SUBTRACT,
    SEQ_TYPE_MULTIPLY,
    SEQ_TYPE_ALPHA_OVER,
    SEQ_TYPE_ALPHA_UNDER,
    SEQ_TYPE_COLOR_MIX,
    SEQ_TYPE_GLOW,
    SEQ_TYPE_BLUR,       // Gaussian Blur
    SEQ_TYPE_SPEED,      // Speed Control
    SEQ_TYPE_MULTICAM,
    SEQ_TYPE_SCENE,      // the scene seen through a camera (M5d: kept and saved; the preview does not draw it yet)
    SEQ_TYPE_META,       // a group of strips (SeqStrip.meta), shown as one: what its strips make
    SEQ_TYPE_COUNT
} SeqType;
bool seq_type_is_effect(int type);
bool seq_type_is_visual(int type);  // everything but sound
int seq_type_inputs(int type);      // the inputs an effect takes (0 for the others)
const char* seq_type_label(int type); // msgid ("Filme", "Cruzar"...)

// Blender's blend_type (the strip over what is below it): the names and order of its menu.
typedef enum SeqBlend {
    SEQ_BLEND_REPLACE = 0, SEQ_BLEND_CROSS, SEQ_BLEND_DARKEN, SEQ_BLEND_MULTIPLY, SEQ_BLEND_BURN, SEQ_BLEND_LINEAR_BURN,
    SEQ_BLEND_LIGHTEN, SEQ_BLEND_SCREEN, SEQ_BLEND_DODGE, SEQ_BLEND_ADD, SEQ_BLEND_OVERLAY, SEQ_BLEND_SOFT_LIGHT,
    SEQ_BLEND_HARD_LIGHT, SEQ_BLEND_VIVID_LIGHT, SEQ_BLEND_LINEAR_LIGHT, SEQ_BLEND_PIN_LIGHT, SEQ_BLEND_DIFFERENCE,
    SEQ_BLEND_EXCLUSION, SEQ_BLEND_SUBTRACT, SEQ_BLEND_HUE, SEQ_BLEND_SATURATION, SEQ_BLEND_COLOR, SEQ_BLEND_VALUE,
    SEQ_BLEND_ALPHA_OVER, SEQ_BLEND_ALPHA_UNDER, SEQ_BLEND_GAMMA_CROSS, SEQ_BLEND_COUNT
} SeqBlend;
const char* seq_blend_label(int blend); // msgid
const char* seq_blend_id(int blend);    // Blender's identifier ("ALPHA_OVER")

// How a picture of another size goes into the frame when it is added (Blender's fit_method: it becomes the transform's
// scale, the render then takes the picture's pixels as the scene's)
typedef enum SeqFit { SEQ_FIT_FIT = 0, SEQ_FIT_FILL, SEQ_FIT_STRETCH, SEQ_FIT_ORIGINAL, SEQ_FIT_COUNT } SeqFit;
typedef enum SeqWipe { SEQ_WIPE_SINGLE = 0, SEQ_WIPE_DOUBLE, SEQ_WIPE_IRIS, SEQ_WIPE_CLOCK, SEQ_WIPE_COUNT } SeqWipe;
typedef enum SeqAnchor { SEQ_ANCHOR_START = 0, SEQ_ANCHOR_CENTER, SEQ_ANCHOR_END } SeqAnchor; // left/top .. right/bottom

#define SEQ_TEXT_LEN 512

// The picture of a visual strip (Blender's Strip.transform / crop, blend, color settings and the effects' vars).
typedef struct SeqVisual {
    char path[SEQ_PATH_LEN];  // movie or image file (an image sequence: one of its files)
    int media_kind;           // images: 0 a still, VIDEO_SEQUENCE a numbered sequence (video_in.h); movies VIDEO_MOVIE
    double media_fps;         // the movie's frame rate (0: the scene's)
    int media_first;          // the first frame number shown at `start` (movies 1, sequences their first file)
    int blend;                // SeqBlend
    float opacity;            // Blender's blend_alpha (0..1)
    FCurve opacity_curve;     // keys on the opacity (empty: the value)
    float offset[2];          // pixels of the frame (Blender's transform.offset_x/y; y up)
    float scale[2];           // 1
    float rotation;           // degrees, counter-clockwise
    float origin[2];          // 0..1 of the picture (0.5 its middle)
    int crop[4];              // left, right, top, bottom: pixels of the source cut away
    bool flip_x, flip_y;
    bool reverse;             // the frames play backwards (Blender's use_reverse_frames)
    float saturation;         // 1
    float multiply;           // color multiplier (Blender's color_multiply), 1
    float color[4];           // color strips (rgb, a 1); text: its color
    // text
    char text[SEQ_TEXT_LEN];
    float font_size;          // pixels of the frame (Blender's 60)
    float location[2];        // 0..1 of the frame (y up)
    int anchor_x, anchor_y;   // SeqAnchor
    float wrap_width;         // 0..1 of the frame width, 0: no wrapping
    bool shadow, box;
    float shadow_color[4], box_color[4];
    float box_margin;         // 0..1 of the frame width (Blender's 0.01)
    // effects
    int input1, input2;       // strip indices (-1: none)
    float effect_fac;         // the transition's factor when not by time (use_default_fade off), 0..1
    bool default_fade;        // the transitions run 0 -> 1 over the strip (Blender's use_default_fade)
    int wipe_type;            // SeqWipe
    float wipe_angle;         // degrees
    float wipe_blur;          // 0..1 of the frame
    bool wipe_out;            // direction: out (Blender's In by default)
    int mix_blend;            // Color Mix: SeqBlend
    float mix_factor;
    float glow_threshold, glow_clamp, glow_boost, glow_size; // Blender's 0.5, 1, 0.5, 3 (blur distance in pixels / 100)
    bool glow_only;           // only the glow
    float blur_size[2];       // Gaussian Blur, pixels
    float speed_factor;       // Speed Control: the input plays at this speed (1)
    int multicam_source;      // Multicam: the channel shown
    // scene strips (Blender's Strip.scene / scene_camera / scene_input)
    char scene[SEQ_NAME_LEN]; // the scene's name ("": this one)
    char camera[SEQ_NAME_LEN]; // the camera object's ("": the scene's camera)
    int scene_input;          // 0 the camera, 1 the scene's sequencer
    // meta strips: the frame `start` was when its strips were placed (they move with the meta: a strip inside shows
    // at its own frame + start - meta_origin)
    double meta_origin;
} SeqVisual;

typedef struct SeqStrip {
    char name[SEQ_NAME_LEN];
    int type;                 // SeqType (SEQ_TYPE_SOUND: sound, the picture fields unused)
    SeqVisual vis;            // the visual strips' (seq_type_is_visual)
    int sound;                // index in Sequencer.sounds (-1 for visual strips)
    int channel;              // 1..SEQ_MAX_CHANNELS (Blender's machine)
    double start;             // frame where the content begins
    double len;               // frames of content (from the sound's duration and the scene fps)
    double content_start;     // frames of the sound skipped before the content (hard cuts)
    double offs_start, offs_end; // trimmed frames at the ends (>= 0)
    float sound_offset;       // seconds the sound is shifted by inside the strip (Blender's sound_offset)
    float volume;             // 1 (0..100, Blender's)
    float pan;                // -1 left .. 1 right
    float fade_in, fade_out;  // frames of linear fade at the visible ends
    bool select, select_left, select_right; // the strip and its handles (Blender's SELECT, SEQ_LEFTSEL, SEQ_RIGHTSEL)
    bool mute, lock;
    bool len_pending;         // len not known yet (the sound is still loading): set when it loads
    FCurve volume_curve;      // keys on volume / pan (empty: the constant value), frames of the scene
    FCurve pan_curve;
    struct Sequencer* meta;   // SEQ_TYPE_META: its strips (owned; picture strips only, sounds stay outside), else NULL
} SeqStrip;

typedef struct SeqChannel {
    char name[32];            // "" = "Canal N"
    bool mute, lock, solo;
} SeqChannel;

// Blender's scene.sync_mode
typedef enum SeqSyncMode { SEQ_SYNC_AUDIO = 0, SEQ_SYNC_FRAME_DROP, SEQ_SYNC_NONE, SEQ_SYNC_COUNT } SeqSyncMode;

typedef struct Sequencer {
    SeqSound* sounds;
    int sound_count, sound_cap;
    SeqStrip* strips;
    int strip_count, strip_cap;
    SeqChannel channels[SEQ_MAX_CHANNELS + 1]; // by channel number (0 unused)
    int active;               // strip index, -1
    // Scene audio (Blender's scene.audio_volume, use_audio (mute), use_audio_scrub, sync_mode)
    float volume;
    bool mute;
    bool scrub;
    int sync;                 // SeqSyncMode
    bool timeline_waveform;   // the Timeline and the Dope Sheet show the waveform of the sounds (lip sync)
    uint32_t revision;        // bumped by every change (the mixer's plan is rebuilt when it moves)
} Sequencer;

void seq_init(Sequencer* q);
void seq_free(Sequencer* q);
bool seq_copy(Sequencer* dst, const Sequencer* src); // deep copy (curves); false without memory (dst is empty then)
void seq_touch(Sequencer* q);

// --- Sounds ----------------------------------------------------------------------------------------------------------
// The sound of a file (an existing one with the same path, else a new one named after the file). -1 without memory.
int seq_sound_add(Sequencer* q, const char* path);
void seq_sound_remove_unused(Sequencer* q);
int seq_sound_users(const Sequencer* q, int sound);

// --- Strips ----------------------------------------------------------------------------------------------------------
double seq_strip_left(const SeqStrip* s);   // first visible frame
double seq_strip_right(const SeqStrip* s);  // end of the visible part (exclusive)
bool seq_strip_overlaps(const Sequencer* q, int channel, double a, double b, int skip_selected, int skip);
// A free channel from `channel` up where [a, b) fits (Blender's shuffle), 0 when none.
int seq_free_channel(const Sequencer* q, int channel, double a, double b, int skip);
// A new sound strip of sound `sound`, len frames long, its content starting at frame `start` on a free channel from
// `channel` up. It becomes the only selected strip and the active one. Returns its index, -1.
int seq_strip_add(Sequencer* q, int sound, int channel, double start, double len, const char* name);
void seq_strip_unique_name(const Sequencer* q, const char* base, int skip, char* out, int cap);
// The defaults of a visual strip of `type` (Blender's: Alpha Over for media, color and text strips, Replace for
// effects and adjustment layers; opacity 1, Scale to Fit, white 60 px centered text...).
void seq_visual_default(SeqVisual* v, int type);
// A new visual strip (no sound, no inputs) of len frames at `start` on a free channel from `channel` up; the only
// selected and the active one. Returns its index, -1. Movies and images: seq_render.h's seq_add_movie / seq_add_image.
int seq_strip_add_visual(Sequencer* q, int type, int channel, double start, double len, const char* name);
// An effect on the strips in1 / in2 (-1 when it takes fewer), on the first free channel above them: its range follows
// its inputs (seq_effects_update). Returns its index, -1 (wrong inputs).
int seq_effect_add(Sequencer* q, int type, int in1, int in2);
// The effects' ranges after their inputs moved (Blender: an effect spans the overlap of its inputs; a one-input
// effect its input's range). Multicam and inputless effects keep theirs.
void seq_effects_update(Sequencer* q);
// The opacity at a frame: the curve (or the value) times the fades (seq_strip_fade_at).
float seq_strip_opacity_at(const SeqStrip* s, double frame);
// Removes strip i (the active index follows, the effects on it lose that input).
void seq_strip_remove(Sequencer* q, int i);
int seq_delete_selected(Sequencer* q); // unlocked selected strips; returns how many

// Split (Blender's K / Shift+K): every selected unlocked strip that crosses `frame` (none selected: every unlocked
// strip under it) splits there. Soft keeps the whole content in both halves (the handles still reach it), hard
// trims it away. The fades inside the cut are cleared, so both halves play exactly the sound of the whole. The right
// halves become selected (Blender's "Split" with Select Right). Returns how many strips split.
int seq_split(Sequencer* q, double frame, bool hard);
int seq_split_strip(Sequencer* q, int i, double frame, bool hard); // the new (right) strip's index, -1

// Meta strips (Blender's Make Meta Strip, Ctrl+G, and UnMeta, Ctrl+Alt+G). Make: the selected unlocked picture strips
// go into one meta on the lowest of their channels, spanning them; it becomes the only selected and active strip.
// Returns its index, -1 (nothing selected, a sound selected, or an effect whose input stays outside). Separate: the
// strips of meta i come back where they show, selected; returns how many.
int seq_meta_make(Sequencer* q);
int seq_meta_separate(Sequencer* q, int i);
// Shift between a meta's frames and its strips' (start - meta_origin).
double seq_meta_shift(const SeqStrip* meta);

// Duplicates the selected strips in place (the copies selected, the originals not); returns how many. The caller
// moves them (Shift+D) and seq_transform_end shuffles them off the originals.
int seq_duplicate_selected(Sequencer* q);

void seq_select_all(Sequencer* q, int action); // 0 select, 1 deselect, 2 invert, 3 toggle (A, Alt+A, Ctrl+I)
// Box select of [f0, f1) x channels [c0, c1] (mode 0 set, 1 extend, 2 subtract).
void seq_select_box(Sequencer* q, double f0, double f1, int c0, int c1, int mode);
// mute: 0 unmute selected, 1 mute selected, 2 mute unselected (H, Alt+H, Shift+H). Returns how many changed.
int seq_mute(Sequencer* q, int mode);
int seq_lock(Sequencer* q, bool lock);  // selected strips

// --- Move and trim (the modal transform of the editor) ---------------------------------------------------------------
typedef enum SeqXformMode { SEQX_MOVE = 0, SEQX_TRIM } SeqXformMode;
typedef struct SeqXform {
    int mode;
    int count;
    int* index;               // the strips that move (selected, unlocked)
    SeqStrip* saved;          // their state at the start (curves not owned)
    double snap_targets[512]; // frames other strips' edges, the playhead, the range ends
    int snap_count;
} SeqXform;
// Starts on the selected strips (trim: only the strips with a selected handle; a strip selected without handles in
// trim mode does not move). current_frame: a snap target. False when nothing moves.
bool seq_transform_begin(Sequencer* q, SeqXform* x, int mode, double current_frame, int scene_start, int scene_end);
// Applies a delta in frames and channels from the start (dframe snapped to the nearest target within
// snap_frames when > 0; whole frames when round_frames). Returns the delta actually applied (after snapping).
double seq_transform_apply(Sequencer* q, SeqXform* x, double dframe, int dchannel, double snap_frames, bool round_frames);
// confirm: overlapping strips shuffle to a free channel and the moved strips' curves shift with them;
// cancel: back to the start. Frees x.
void seq_transform_end(Sequencer* q, SeqXform* x, bool confirm);

// --- Values over time ------------------------------------------------------------------------------------------------
float seq_strip_volume_at(const SeqStrip* s, double frame); // the curve, else the value (no fades)
float seq_strip_pan_at(const SeqStrip* s, double frame);
float seq_strip_fade_at(const SeqStrip* s, double frame);    // 0..1 from fade_in / fade_out
// Inserts (or replaces) a key of the strip's volume (which 0), pan (1) or opacity (2) at frame with its current value.
void seq_strip_key(SeqStrip* s, int which, double frame);
// The channel plays (not muted, and the soloed ones when any is soloed).
bool seq_channel_audible(const Sequencer* q, int channel);
const char* seq_channel_name(const Sequencer* q, int channel, char* buf, int cap); // its name, or "Canal N"
// The scene frames covered by the strips (false without strips).
bool seq_bounds(const Sequencer* q, double* first, double* last);
// A strip whose sound has a known duration (seconds) gets len = duration * fps (pending ones only, unless force).
void seq_update_length(Sequencer* q, int sound, double duration, double fps, bool force);

// The scene's sequencer (Scene.seq), made on first use; freed with the scene.
struct Scene;
Sequencer* scene_sequencer(struct Scene* s);
void scene_sequencer_free(struct Scene* s);

// The .tlend block (v64, sequencer_io.c): written after the compositing tree, sound paths relative to the file when
// they can be ("//"). Load: *line holds the "sequencer ..." line. The movie's audio settings (OutputSettings) go in an
// optional "outaudio" line after it.
#include <stdio.h>
struct OutputSettings;
void seq_save_tlend(FILE* f, const struct Scene* s, const char* path);
bool seq_load_tlend(FILE* f, char** line, size_t* cap, struct Scene* s, const char* path);
void seq_parse_output_audio(const char* line, struct OutputSettings* o);
void seq_relative_path(const char* dir, const char* path, char* out, size_t cap); // "//../x.wav" or path
// The strips (and their sounds and channel flags) of src appended to dst (an import into the current scene); names
// made unique. dst takes src's audio settings when it had no sound.
bool seq_append(Sequencer* dst, const Sequencer* src);
