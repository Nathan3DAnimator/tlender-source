// Which two-tone icon each animation choice shows (MR-A, the animation review): interpolation, easing, handle type, key
// type and extrapolation of action.h, by value, so the Dope Sheet, the Graph Editor, the timeline and the menus agree.
// The drawings are in icons_animation.inc. No UI (also in the tests).
#pragma once
#include "modeling_icons.h" // ModelingIcon: an icon and its label for the review sheet

IconId icon_interp(int interp);      // KeyInterp
IconId icon_easing(int easing);      // KeyEasing
IconId icon_handle_type(int handle); // HandleType
IconId icon_key_type(int type);      // KeyType
IconId icon_extrapolation(int ex);   // Extrapolation
// Every animation icon (transport, keys, curves, the Animation Timeline's tools, pose, editors, the reserved ids).
int anim_icons(const ModelingIcon** list);
