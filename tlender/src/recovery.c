// What can be recovered after the program closed without saving (recovery.h).
#include "recovery.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "i18n.h"
#include "platform_files.h"

void recovery_offer_build(const char* report_path, const char* autosave_path, RecoveryOffer* o) {
    memset(o, 0, sizeof *o);
    uint64_t size = 0;
    bool is_dir = false;
    if (report_path && report_path[0]) {
        o->crashed = true;
        snprintf(o->report, sizeof o->report, "%s", report_path);
        if (!tl_file_stat(o->report, &size, &o->crash_time, &is_dir)) o->crash_time = 0;
        size_t n = strlen(o->report);
        if (n > 4) { // <report>.txt -> <report>_cena.tlend
            snprintf(o->crash_scene, sizeof o->crash_scene, "%.*s_cena.tlend", (int)(n - 4), o->report);
            if (!tl_file_stat(o->crash_scene, &size, &o->crash_scene_time, &is_dir) || is_dir || size == 0) o->crash_scene[0] = '\0';
        }
    }
    if (autosave_path && autosave_path[0]) {
        snprintf(o->autosave, sizeof o->autosave, "%s", autosave_path);
        if (!tl_file_stat(o->autosave, &size, &o->autosave_time, &is_dir) || is_dir || size == 0) o->autosave[0] = '\0';
    }
    if (o->crash_scene[0] && (!o->autosave[0] || o->crash_scene_time >= o->autosave_time)) o->best = RECOVERY_CRASH_SCENE;
    else if (o->autosave[0]) o->best = RECOVERY_AUTOSAVE;
}

const char* recovery_path(const RecoveryOffer* o, int which, int64_t* t) {
    const char* p = which == RECOVERY_CRASH_SCENE ? o->crash_scene : which == RECOVERY_AUTOSAVE ? o->autosave : "";
    if (t) *t = which == RECOVERY_CRASH_SCENE ? o->crash_scene_time : which == RECOVERY_AUTOSAVE ? o->autosave_time : 0;
    return p[0] ? p : NULL;
}

void recovery_format_time(int64_t t, char* out, size_t cap) {
    if (!cap) return;
    out[0] = '\0';
    time_t tt = (time_t)t;
    struct tm* lt = t > 0 ? localtime(&tt) : NULL;
    if (!lt) return;
    // the order of a date in each language: year first in English, day first in Portuguese and Spanish
    const char* code = i18n_language_code(i18n_language());
    bool english = code && code[0] == 'e' && code[1] == 'n';
    if (!strftime(out, cap, english ? "%Y-%m-%d %H:%M" : "%d/%m/%Y %H:%M", lt)) out[0] = '\0';
}

void recovery_format_ago(int64_t t, int64_t now, char* out, size_t cap) {
    int64_t d = now - t;
    if (t <= 0 || d < 0) snprintf(out, cap, "%s", "");
    else if (d < 90) snprintf(out, cap, "%s", TR("agora há pouco"));
    else if (d < 3600) snprintf(out, cap, TR("há %d min"), (int)(d / 60));
    else if (d < 48 * 3600) snprintf(out, cap, TR("há %d h"), (int)(d / 3600));
    else snprintf(out, cap, TR("há %d dias"), (int)(d / 86400));
}

void recovery_describe(const RecoveryOffer* o, int which, int64_t now, char* out, size_t cap) {
    int64_t t = 0;
    if (cap) out[0] = '\0';
    if (!recovery_path(o, which, &t)) return;
    char when[64], ago[64];
    recovery_format_time(t, when, sizeof when);
    recovery_format_ago(t, now, ago, sizeof ago);
    const char* what = which == RECOVERY_CRASH_SCENE ? TR("Cena salva no travamento") : TR("Autossalvamento");
    if (ago[0]) snprintf(out, cap, TR("%s de %s (%s)"), what, when, ago);
    else snprintf(out, cap, TR("%s de %s"), what, when);
}

void recovery_crash_headline(const RecoveryOffer* o, char* out, size_t cap) {
    char when[64];
    recovery_format_time(o->crash_time, when, sizeof when);
    if (when[0]) snprintf(out, cap, TR("O Tlender fechou de forma inesperada em %s."), when);
    else snprintf(out, cap, "%s", TR("O Tlender fechou de forma inesperada."));
}
