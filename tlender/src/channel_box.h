// The Channel Box (plan item MI12; Maya's): the keyable channels of the selected objects in one list (location,
// rotation, scale, visibility), each with its state (keyed on this frame, animated, static), edited for every selected
// object at once: a typed value goes to all of them, a drag on the channels' names adds the same amount to each (the
// virtual slider), and a channel is keyed or unkeyed on the current frame by itself. Pure data (no ImGui);
// ui_channel_box.c draws the strip.
#pragma once
#include <stdbool.h>

#include "scene.h"

typedef enum CbChannel { CB_TX = 0, CB_TY, CB_TZ, CB_RX, CB_RY, CB_RZ, CB_SX, CB_SY, CB_SZ, CB_VIS, CB_COUNT } CbChannel;
#define CB_ALL ((1u << CB_COUNT) - 1u)
#define CB_KEYABLE (CB_ALL & ~(1u << CB_VIS)) // visibility has no curve

const char* cb_label(int ch);  // msgid: "Localização X"... (the profile's glossary names them: Translate X)
int cb_anim_channel(int ch);   // the AnimChannel of it, -1 for visibility
bool cb_is_angle(int ch);      // shown in degrees

// The value of a channel of an object as the Channel Box shows it (rotation in degrees, visibility 1 or 0).
float cb_get(const Scene* s, int object, int ch);
void cb_set(Scene* s, int object, int ch, float value);

// The objects the box edits: the selected ones, the active first (when it is selected). The count; out may be NULL.
int cb_objects(const Scene* s, int* out, int cap);
// The selected objects don't all have the same value in the channel.
bool cb_mixed(const Scene* s, int ch);
// The value goes to the channel of every selected object. How many changed.
int cb_set_selected(Scene* s, int ch, float value);
// The amount is added to each channel of the mask, in every selected object (the virtual slider). Visibility is not
// added to. How many values changed.
int cb_add_selected(Scene* s, unsigned ch_mask, float amount);

typedef enum CbState { CB_STATE_STATIC = 0, CB_STATE_ANIMATED, CB_STATE_KEYED } CbState;
// A channel of an object on the active animation layer: a key on this frame, a curve with keys elsewhere, or nothing.
int cb_state(const Scene* s, int object, int ch, float frame);
// The strongest state among the selected objects (one keyed makes the row keyed).
int cb_state_selected(const Scene* s, int ch, float frame);
// A key on the frame for each channel of the mask, in every selected object, on the active layer; and those keys
// removed. How many curves were keyed / keys removed.
int cb_key_selected(Scene* s, unsigned ch_mask, float frame);
int cb_unkey_selected(Scene* s, unsigned ch_mask, float frame);
// The whole animation of the channels of the mask removed from every selected object, on the active layer (Maya's
// Delete Selected of the Channel Box): the values stay as they are now. How many curves were removed.
int cb_delete_anim_selected(Scene* s, unsigned ch_mask);
