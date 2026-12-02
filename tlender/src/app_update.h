// The program's own services in the app (session P1): the state between runs (appstate.h), the splash screen, the
// release notes, the update check and install (updater.h, on threads of their own) and the uploads of bug reports,
// crash reports and suggestions (report_upload.h, the outbox sent in the background). UI: ui_splash.c,
// ui_release_notes.c, ui_update.c.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "appstate.h"
#include "report_upload.h"
#include "updater.h"

typedef struct App App;

void app_update_init(App* app);     // after the preferences: app_state.ini, the startup check, the outbox
void app_update_tick(App* app);     // every frame: results of the threads
void app_update_on_exit(App* app);  // after the main loop: the state saved, the installer started when one is ready
void app_update_shutdown(void);     // the threads joined

AppState* app_state(void);
void app_state_changed(void); // saved at once (small file)
void app_recent_add(const char* path);

// The update: what the check found and where the install is.
typedef enum UpdateStatus {
    UPD_IDLE = 0,
    UPD_CHECKING,
    UPD_NONE,      // up to date
    UPD_AVAILABLE, // app_update_info() has the release
    UPD_ERROR,     // the check failed (no network...): app_update_message()
    UPD_DOWNLOADING,
    UPD_READY,     // downloaded and checked: installs when the program closes
    UPD_FAILED,    // the download or the check failed: app_update_message()
} UpdateStatus;
UpdateStatus app_update_status(void);
const UpdateInfo* app_update_info(void);
const char* app_update_message(void);
float app_update_progress(void); // of the download, 0..1 (< 0 unknown)
double app_update_download_mb(void); // the size of what is being downloaded (the changed files only on a delta), 0 unknown
bool app_update_configured(void); // [update] latest_url set
bool app_update_can_install(void); // a public key is set: the package can be checked and installed here
void app_update_check(App* app, bool manual); // manual: the dialog shows "up to date" or the error too
void app_update_download(App* app);
void app_update_cancel(void);
void app_update_restart(App* app); // asks to quit (the "save changes?" prompt) and installs on the way out
void app_update_open_page(void);   // the release page in the browser
bool app_update_dialog_wanted(void); // the check found a release the user was not asked about (the dialog shows it)
void app_update_dialog_done(void);

// Uploads
bool app_upload_enabled(void); // [reports] report_url is set in endpoints.ini
// A draft of the item (scrubbed, within the relay's limits) for the confirmation window; draft gets its folder.
bool app_upload_prepare(App* app, const UploadItem* item, char* draft, size_t draft_cap, char* msg, size_t cap);
bool app_upload_confirm(App* app, const char* draft, char* msg, size_t cap); // the draft into the outbox, sent
void app_upload_discard(const char* draft);
// Straight into the outbox (the crash report with "Always send"). msg says what happened.
bool app_upload_send(App* app, const UploadItem* item, char* msg, size_t cap);
int app_upload_pending(void); // items waiting in the outbox
const char* app_upload_last(void); // the last result to show ("" none)

// Anonymous usage statistics (usage.h): the user's answer (the window and Preferences), the pings while allowed
void app_usage_set_consent(int consent); // UsageConsent: saved at once; allowed starts the pings, declined stops them
bool app_usage_window_due(void);         // not asked yet (and not off in the tests): the window opens by itself
int app_usage_pings_sent(void);          // pings answered 2xx in this run (the in-app check)
void ui_usage_open(App* app);            // the window again (Preferences > Interface)

// UI (ui_splash.c, ui_release_notes.c, ui_update.c)
void ui_splash_open(App* app);
void ui_setup_open(App* app); // the quick setup window (ui_setup.c): "which program do you come from?" and the tour
void ui_splash_draw(App* app);
bool ui_splash_is_open(void);
void ui_splash_dismiss(void); // closes the opening screen (the watched in-app tests)
void ui_release_notes_open(App* app, const char* version); // NULL: the newest
void ui_release_notes_draw(App* app);
bool ui_release_notes_is_open(void);
void ui_release_notes_shutdown(App* app); // its image textures, before the ImGui backend goes
void ui_update_draw(App* app);  // the update dialog, its notices, the suggestion window
void ui_suggestion_open(App* app);
void ui_update_open_dialog(App* app);
// A new version, hard to miss: the splash's card (the version, a summary of its notes, Update / Release notes / Later;
// false when there is none to show: the splash's own line then) and the status bar's badge left of right_x (until it is
// installed or that version skipped; returns its left edge, right_x when none). Window-local x like the status bar's.
bool ui_update_splash_card(App* app, float w, bool* close);
float ui_update_status_badge(App* app, float right_x);
void ui_update_shutdown(App* app); // the splash and notes textures, before the ImGui backend goes
void ui_update_prefs(App* app);    // Preferences > Interface: splash, update check, reports
// Prepares the item as a draft and opens the confirmation window (exactly what goes; Send / Cancel). False with msg
// when nothing can be sent (not configured, a file error).
bool ui_upload_ask(App* app, const UploadItem* item, char* msg, size_t cap);
