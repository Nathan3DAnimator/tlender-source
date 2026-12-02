#include "appstate.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "updater.h"

void appstate_default(AppState* s) {
    memset(s, 0, sizeof *s);
    s->show_splash = true;
    s->show_intro = true;
    s->update_check = true;
    s->crash_upload_auto = true;
}

bool appstate_path(char* out, size_t cap) {
    char dir[1024];
    if (!tl_config_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/app_state.ini", dir);
    return true;
}

static void trim(char* s) {
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ')) s[--n] = 0;
}

bool appstate_load(AppState* s, const char* path) {
    appstate_default(s);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    char line[1200];
    while (fgets(line, sizeof line, f)) {
        trim(line);
        char* eq = strchr(line, '=');
        if (!eq || line[0] == ';' || line[0] == '#') continue;
        *eq = 0;
        char* k = line;
        char* v = eq + 1;
        trim(k);
        while (*v == ' ') v++;
        if (!strcmp(k, "show_splash")) s->show_splash = atoi(v) != 0;
        else if (!strcmp(k, "show_intro")) s->show_intro = atoi(v) != 0;
        else if (!strcmp(k, "setup_done")) s->setup_done = atoi(v) != 0;
        else if (!strcmp(k, "last_version")) snprintf(s->last_version, sizeof s->last_version, "%s", v);
        else if (!strcmp(k, "notes_seen")) snprintf(s->notes_seen, sizeof s->notes_seen, "%s", v);
        else if (!strcmp(k, "update_check")) s->update_check = atoi(v) != 0;
        else if (!strcmp(k, "update_skip")) snprintf(s->update_skip, sizeof s->update_skip, "%s", v);
        else if (!strcmp(k, "update_beta")) s->update_beta = atoi(v) != 0;
        else if (!strcmp(k, "update_none_at")) s->update_none_at = atoll(v);
        else if (!strcmp(k, "update_none_beta")) s->update_none_beta = atoi(v) != 0;
        else if (!strcmp(k, "crash_upload")) s->crash_upload_auto = atoi(v) != 0;
        // up to 0.15 the default was off and every file has "crash_upload_auto = 0" whether chosen or not: only a 1
        // (ticked by the user) is kept; the 0 becomes the new default (on)
        else if (!strcmp(k, "crash_upload_auto") && atoi(v) != 0) s->crash_upload_auto = true;
        else if (!strcmp(k, "reporter_name")) snprintf(s->reporter_name, sizeof s->reporter_name, "%s", v);
        else if (!strcmp(k, "usage_consent")) s->usage_consent = atoi(v) >= 0 && atoi(v) <= 2 ? atoi(v) : 0;
        else if (!strcmp(k, "usage_uuid")) snprintf(s->usage_uuid, sizeof s->usage_uuid, "%s", v);
        else if (!strcmp(k, "recent") && v[0] && s->recent_count < APPSTATE_RECENT)
            snprintf(s->recent[s->recent_count++], sizeof s->recent[0], "%s", v);
        else if (!strcmp(k, "search") && v[0] && s->search_count < APPSTATE_SEARCHES)
            snprintf(s->searches[s->search_count++], sizeof s->searches[0], "%s", v);
    }
    fclose(f);
    return true;
}

bool appstate_save(const AppState* s, const char* path) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return false;
    fprintf(f, "; Tlender: estado entre execuções (appstate.h)\n");
    fprintf(f, "show_splash = %d\nlast_version = %s\nnotes_seen = %s\nupdate_check = %d\nupdate_skip = %s\n",
            s->show_splash, s->last_version, s->notes_seen, s->update_check, s->update_skip);
    fprintf(f, "show_intro = %d\nupdate_beta = %d\nsetup_done = %d\n", s->show_intro, s->update_beta, s->setup_done);
    fprintf(f, "update_none_at = %lld\nupdate_none_beta = %d\n", s->update_none_at, s->update_none_beta);
    fprintf(f, "crash_upload = %d\nreporter_name = %s\n", s->crash_upload_auto, s->reporter_name);
    fprintf(f, "usage_consent = %d\nusage_uuid = %s\n", s->usage_consent, s->usage_uuid);
    for (int i = 0; i < s->recent_count; i++) fprintf(f, "recent = %s\n", s->recent[i]);
    for (int i = 0; i < s->search_count; i++) fprintf(f, "search = %s\n", s->searches[i]);
    bool ok = fclose(f) == 0;
    return ok && tl_replace_file(tmp, path);
}

void appstate_search_add(AppState* s, const char* entry) {
    if (!entry || !entry[0] || strlen(entry) >= sizeof s->searches[0] || strchr(entry, '\n')) return;
    int at = s->search_count < APPSTATE_SEARCHES ? s->search_count : APPSTATE_SEARCHES - 1;
    for (int i = 0; i < s->search_count; i++)
        if (strcmp(s->searches[i], entry) == 0) at = i;
    memmove(s->searches[1], s->searches[0], (size_t)at * sizeof s->searches[0]);
    snprintf(s->searches[0], sizeof s->searches[0], "%s", entry);
    if (s->search_count < APPSTATE_SEARCHES && at == s->search_count) s->search_count++;
}

static bool same_path(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        char x = *a == '/' ? '\\' : (char)tolower((unsigned char)*a);
        char y = *b == '/' ? '\\' : (char)tolower((unsigned char)*b);
        if (x != y) return false;
    }
    return *a == *b;
}

void appstate_recent_remove(AppState* s, int index) {
    if (index < 0 || index >= s->recent_count) return;
    memmove(s->recent[index], s->recent[index + 1], sizeof s->recent[0] * (size_t)(s->recent_count - index - 1));
    s->recent_count--;
}

void appstate_recent_add(AppState* s, const char* path) {
    if (!path || !path[0] || strlen(path) >= sizeof s->recent[0]) return;
    for (int i = 0; i < s->recent_count; i++)
        if (same_path(s->recent[i], path)) {
            appstate_recent_remove(s, i);
            break;
        }
    if (s->recent_count == APPSTATE_RECENT) s->recent_count--;
    memmove(s->recent[1], s->recent[0], sizeof s->recent[0] * (size_t)s->recent_count);
    snprintf(s->recent[0], sizeof s->recent[0], "%s", path);
    s->recent_count++;
}

bool appstate_notice_due(const AppState* s, const char* version) {
    return !s->notes_seen[0] || tl_version_compare(s->notes_seen, version) < 0;
}
