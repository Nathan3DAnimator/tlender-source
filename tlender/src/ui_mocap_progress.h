// The Mocap tab's progress (mocap_progress.h) and turning the video (mocap_rotate.h), PC. The tab (ui_mocap_engine.c)
// only calls these.
#pragma once
#include <stdbool.h>

typedef struct App App;
struct MocapSession;
struct TlImage;
struct VideoInfo;

// --- Progress ---
// While the queue runs: "Etapa 3 de 8: ExMR: pontos 2D do corpo", the whole queue's bar (percentage, time left,
// elapsed) with Cancelar beside it, and the step's bar (the worker's count, or moving back and forth when it says
// none).
void ui_mocap_progress_draw(App* app, struct MocapSession* ms, float sc);
float ui_mocap_progress_height(float sc); // what it takes
// Every frame: the same progress as a background task (the status bar and its popup, with a cancel button), so it
// shows when the tab is not open.
void ui_mocap_progress_tick(App* app, struct MocapSession* ms);

// --- Turning the video ---
// A video was opened: the turn the file keeps (told, already applied) and the look for a person on its side.
void ui_mocap_rotate_opened(App* app, struct MocapSession* ms, const struct VideoInfo* vi);
// The row under the video: turn left / right / 180°, back to the original, the file's own turn, and "parece estar de
// lado: girar?" when the look found it.
void ui_mocap_rotate_bar(App* app, struct MocapSession* ms, float sc);
float ui_mocap_rotate_height(float sc);
// The frame the preview shows: src turned by the session's rotation (src itself at 0).
struct TlImage* ui_mocap_rotate_frame(struct MocapSession* ms, struct TlImage* src);
void ui_mocap_rotate_tick(App* app, struct MocapSession* ms);
// --- Opening the engine off the interface's thread ---
// Mounting/checking the engine folder and the installation runs Python (seconds; ~8 s measured after the code changed):
// on a thread of its own, the tab says "Abrindo o motor do mocap..." meanwhile. poll: the result into the session (wait:
// until it ends; the smoke tests).
void ui_mocap_engine_open_async(struct MocapSession* ms, const char* source, const char* home);
bool ui_mocap_engine_opening(void);
void ui_mocap_engine_open_poll(struct MocapSession* ms, bool wait);

// --- The preview in real time (mocap_preview.h) ---
// The video's frame k (0-based) into dst: asked ahead while playing, from the 720p preview copy once it is made.
void ui_mocap_preview_show(struct MocapSession* ms, int k, struct TlImage* dst);
int ui_mocap_preview_shown(const struct TlImage* dst); // the frame dst holds (0-based, -1 none)
bool ui_mocap_preview_proxy_ready(void);

// The smoke test and the tests: the rotation as the buttons set it; the look's suggestion (-1: still looking).
void ui_mocap_rotate_set(App* app, struct MocapSession* ms, int degrees);
int ui_mocap_rotate_suggestion(void);
