// The opening animation: before the main window shows, the Tlender mark (the T and its ring, no background) forms on the
// desktop in a borderless layered window of its own thread while the program loads. The four things the program does
// build it, one after the other with time to follow each (about 5.3 s, its name under the mark and four dots):
// particles fly in and become the vertices (simulation), edges join them into a wireframe that turns to the front
// (modeling), clay fills the T and a brush crosses it, clouds of paint bringing its colors (texturing), and the ring is
// drawn along its path with keyframes and a timeline playhead (animation), shedding sparks; a burst, a shine and a soft
// glow settle it, held a moment before the fade. A click or a key skips. Windows, and on Android (Tlender Mobile) the same
// frames in a full-screen window of the activity over the app (a touch skips); elsewhere nothing.
#pragma once
#include <stdbool.h>

// Starts the animation (first thing in main). Nothing when off (app_state.ini show_intro, TLENDER_NO_INTRO=1).
void intro_start(void);
// Polled by the main loop, which keeps loading (its window hidden) meanwhile: true once the mark has formed (or was
// skipped), and then it fades out in the background (show the main window). True at once when it is not running.
bool intro_formed(void);
// Closes it now and waits for its thread (startup errors, exit).
void intro_shutdown(void);
// Skips to the formed mark (Tlender Mobile: a touch on its window; on the PC its window's own messages do it).
void intro_skip(void);
