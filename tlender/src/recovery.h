// What can be recovered after the program closed without saving (plan item N3b): the scene the crash handler saved
// next to its report and the last autosave, each with its date and time, and which of them is the newest. Pure (no
// ImGui): the crash notice, the splash screen and the tests ask the same thing.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { RECOVERY_NONE = 0, RECOVERY_CRASH_SCENE, RECOVERY_AUTOSAVE };

typedef struct RecoveryOffer {
    bool crashed;               // a crash report was left by the last run
    char report[1100];
    int64_t crash_time;         // the report's time (seconds since 1970, UTC); 0 when unknown
    char crash_scene[1100];     // the scene saved at the crash (<report>_cena.tlend); "" when there is none
    int64_t crash_scene_time;
    char autosave[1100];        // the autosave file; "" when there is none
    int64_t autosave_time;
    int best;                   // RECOVERY_*: the newest of the two that exist
} RecoveryOffer;

// report_path: the pending crash report (NULL or "": the last run closed normally). autosave_path: where the program
// autosaves (NULL or "": nowhere).
void recovery_offer_build(const char* report_path, const char* autosave_path, RecoveryOffer* out);
// The path and the time of one of the two (RECOVERY_CRASH_SCENE, RECOVERY_AUTOSAVE); NULL when it does not exist.
const char* recovery_path(const RecoveryOffer* o, int which, int64_t* time);

// A date and time in the interface's language, local time: "11/11/2026 14:32" (English: "2026-11-11 14:32").
void recovery_format_time(int64_t t, char* out, size_t cap);
// How long ago, in words: "agora há pouco", "há 5 min", "há 3 h", "há 2 dias".
void recovery_format_ago(int64_t t, int64_t now, char* out, size_t cap);
// One line for a button or a list: "Autossalvamento de 11/11/2026 14:32 (há 5 min)"; "" when it does not exist.
void recovery_describe(const RecoveryOffer* o, int which, int64_t now, char* out, size_t cap);
// The crash notice's first line: "O Tlender fechou de forma inesperada em 11/11/2026 14:32." (without the time when
// it is unknown).
void recovery_crash_headline(const RecoveryOffer* o, char* out, size_t cap);
