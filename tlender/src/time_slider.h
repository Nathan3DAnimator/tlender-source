// The Time Slider and the Range Slider (plan item MI15; Maya's): the frames of the playback range along a strip, the
// keys of the selection as red marks, an interval of frames picked with Shift and the keys in it moved (dragging its
// middle) or scaled (dragging an end). Pure data and geometry here (no ImGui); ui_time_slider.c draws and drags.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "anim.h"
#include "scene.h"

// The picked interval: whole frames, f0 <= f1, both included.
typedef struct TimeRange {
    bool on;
    float f0, f1;
} TimeRange;

enum { TS_HIT_NONE = 0, TS_HIT_LEFT, TS_HIT_RIGHT, TS_HIT_MIDDLE };

// The strip shows the frames start..end, each one a cell of the same width: the x of the middle of a frame's cell, and
// the frame (with its fraction) under an x.
float ts_frame_x(float x0, float w, int start, int end, float frame);
float ts_x_frame(float x0, float w, int start, int end, float x);
// How many frames between two numbers of the ruler so they stay at least min_px apart (1, 2, 5, 10, 20, 50...).
int ts_tick_step(float w, int start, int end, float min_px);
// What of the interval is under x: an end (within handle_px of it, inside the interval), the middle, or nothing.
int ts_range_hit(const TimeRange* r, float x0, float w, int start, int end, float x, float handle_px);
void ts_range_set(TimeRange* r, float a, float b); // in order, on whole frames

// marks[frame - start] = 1 where a filtered curve has a key (rounded to the frame); the number of frames marked.
int ts_key_marks(Scene* s, const AnimFilter* f, int start, int end, uint8_t* marks);
// Only the keys in the interval stay selected; how many they are.
int ts_range_select(Scene* s, const AnimFilter* f, const TimeRange* r);
// The selected keys and the interval go delta frames along. False when delta is 0.
bool ts_range_move(Scene* s, const AnimFilter* f, TimeRange* r, float delta);
// An end of the interval goes to new_edge and the selected keys scale with it, about the other end (which stays).
// The end never crosses the other one (one frame apart at least). False when nothing changes (an interval of one
// frame has nothing to scale).
bool ts_range_scale(Scene* s, const AnimFilter* f, TimeRange* r, bool left_edge, float new_edge);
// The end of a drag: the keys on whole frames, the ones left on the same frame of a curve merged.
void ts_range_finish(Scene* s, const AnimFilter* f, TimeRange* r);

// The Range Slider: the playback range (the preview range when it is on, else the whole animation) inside the
// animation's start and end. Setting it to the whole animation turns the preview range off.
void ts_play_range(const Scene* s, int* a, int* b);
void ts_set_play_range(Scene* s, int a, int b);
