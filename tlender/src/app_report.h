// Crash and bug reports in the app: the crash handler with the app's state and the emergency save (app_report.c),
// and the bug report window (ui_bugreport.c). The reports themselves: crashlog.h and bugreport.h.
#pragma once
#include <stdbool.h>

typedef struct App App;

void app_report_install(void);    // first thing in main: the crash handler and the log of stdout/stderr
void app_report_attach(App* app); // after Vulkan and the scene: the GPU, the state and the emergency save
void app_report_tick(App* app);   // every frame: keeps the exception filter, TLENDER_CRASH_TEST

// The bug report window (Help > Report a Bug, the status bar's button) and the notice of the last crash.
void ui_bugreport_open(App* app);
void ui_bugreport_draw(App* app);          // in ui_draw
void ui_bugreport_after_present(App* app); // main loop, after the frame is on screen: the window capture
bool ui_bugreport_drop(App* app, int count, const char** paths); // image files dropped on the window while it is open
void ui_bugreport_shutdown(App* app);      // before the ImGui backend goes
