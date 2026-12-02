// What the program remembers about itself between runs, apart from userpref.ini: the splash screen, the last version
// opened (the "updated" notice and the release notes), the update check, the uploads' choices, the suggestion
// sender's name and the recent files (like Blender's recent-files.txt). %APPDATA%\Tlender\app_state.ini. No UI.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define APPSTATE_RECENT 10

typedef struct AppState {
    bool show_splash;          // Blender's Show Splash (Preferences > Interface)
    bool show_intro;           // the animated mark before the window opens (intro.h)
    bool setup_done;           // the quick setup was answered, skipped, or is not for this user (setup_wizard.h)
    char last_version[48];     // the version that last ran ("" on a fresh install)
    char notes_seen[48];       // the newest version whose notice was dismissed or whose notes were opened
    bool update_check;         // check GitHub Releases at start ("Never remind" turns it off)
    char update_skip[48];      // "" or the version the user closed the dialog of (asked again only for a newer one)
    bool update_beta;          // "Use Tlender Beta Version": betas offered too (off: releases only, a beta goes back)
    long long update_none_at;  // unix time of the last check at start that found nothing new (0: never)
    bool update_none_beta;     // its channel (another channel checks again at once)
    bool crash_upload_auto;    // send the crash report at the next start without asking (on by default since 0.16)
    char reporter_name[96];    // the name typed in the last suggestion
    int usage_consent;         // UsageConsent (usage.h): 0 not asked yet, 1 allowed, 2 declined ("Not now")
    char usage_uuid[40];       // the random UUID v4 of this installation (usage.h): only sent when allowed
    char recent[APPSTATE_RECENT][512];
    int recent_count;
    // The last commands picked in the search (F3), the newest first: "a <ACTION_ID>" or "i <root|sub|item>"
#define APPSTATE_SEARCHES 8
    char searches[APPSTATE_SEARCHES][340];
    int search_count;
} AppState;

void appstate_default(AppState* s);
bool appstate_path(char* out, size_t cap);
bool appstate_load(AppState* s, const char* path); // missing file: the defaults (false)
bool appstate_save(const AppState* s, const char* path);
// A file opened or saved goes to the top of the recent files (case-insensitive and / \ equal on Windows).
void appstate_recent_add(AppState* s, const char* path);
void appstate_recent_remove(AppState* s, int index);
void appstate_search_add(AppState* s, const char* entry); // to the top, once
// The splash should show the "updated" notice: this version's notes were not seen yet.
bool appstate_notice_due(const AppState* s, const char* version);
