// The episode panel's data (episode.h; plan item I49). Read-only on the series' folders.
#include "episode.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "platform_files.h"

const char* episode_state_label(int state) {
    static const char* const k[EP_STATE_COUNT] = { "Sem arquivo", "Layout", "Prévia", "Animação", "Playblast" };
    return state >= 0 && state < EP_STATE_COUNT ? k[state] : "";
}

static bool ends_with(const char* s, const char* end) {
    size_t a = strlen(s), b = strlen(end);
    if (b > a) return false;
    for (size_t i = 0; i < b; i++) {
        char x = s[a - b + i], y = end[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
    }
    return true;
}

static bool starts_with_nocase(const char* s, const char* pre) {
    for (; *pre; s++, pre++) {
        char x = *s, y = *pre;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
    }
    return true;
}

// "Scene_07..." -> 7 and where the number ends; -1 when the name is not a scene's
static int scene_number(const char* name, const char** rest) {
    if (!starts_with_nocase(name, "scene_")) return -1;
    const char* p = name + 6;
    if (*p < '0' || *p > '9') return -1;
    int n = 0;
    while (*p >= '0' && *p <= '9') n = n * 10 + (*p++ - '0');
    if (rest) *rest = p;
    return n;
}

static EpisodeShot* shot_of(Episode* e, int number) {
    for (int i = 0; i < e->count; i++)
        if (e->shots[i].number == number) return &e->shots[i];
    EpisodeShot* s = realloc(e->shots, sizeof *s * (size_t)(e->count + 1));
    if (!s) return NULL;
    e->shots = s;
    s = &e->shots[e->count++];
    memset(s, 0, sizeof *s);
    s->number = number;
    snprintf(s->name, sizeof s->name, "Scene_%02d", number);
    return s;
}

typedef struct Walk {
    Episode* e;
    int kind; // 0 the episode's folder, 1 Shots, 2 Preview, 3 Animacao, 4 Characters, 5 Maps, 6 Audios
} Walk;

static void walk_fn(void* user, const TlDirEntry* d) {
    Walk* w = user;
    Episode* e = w->e;
    if (w->kind == 0) {
        if (!d->is_dir && (ends_with(d->name, "roteiro.docx") || ends_with(d->name, "roteiro.pdf") || ends_with(d->name, "roteiro.txt")))
            snprintf(e->script, sizeof e->script, "%s", d->name);
        return;
    }
    if (d->is_dir) return;
    if (w->kind == 4) e->characters++;
    else if (w->kind == 5) e->maps++;
    else if (w->kind == 6) e->audios++;
    if (w->kind >= 4) return;
    const char* rest = NULL;
    int n = scene_number(d->name, &rest);
    if (w->kind == 1) { // Shots/Scene_XX.blend
        if (n < 0 || strcmp(rest, ".blend") != 0) return;
        EpisodeShot* s = shot_of(e, n);
        if (!s) return;
        snprintf(s->layout, sizeof s->layout, "%s", d->name);
        if (d->mtime > s->mtime) s->mtime = d->mtime;
    } else if (w->kind == 2) { // Preview/Scene_XX.mp4, and the episode's own movies
        bool movie = ends_with(d->name, ".mp4") || ends_with(d->name, ".mov") || ends_with(d->name, ".m4v") || ends_with(d->name, ".mkv") || ends_with(d->name, ".avi");
        if (!movie) return;
        if (n >= 0 && rest[0] == '.') {
            EpisodeShot* s = shot_of(e, n);
            if (!s) return;
            snprintf(s->preview, sizeof s->preview, "%s", d->name);
            if (d->mtime > s->mtime) s->mtime = d->mtime;
        } else {
            char (*m)[TL_EP_FILE_LEN] = realloc(e->movies, sizeof *m * (size_t)(e->movie_count + 1));
            if (!m) return;
            e->movies = m;
            snprintf(e->movies[e->movie_count++], TL_EP_FILE_LEN, "%s", d->name);
        }
    } else if (w->kind == 3) { // Animacao/Scene_XX_vNN.blend, Scene_XX_vNN_playblast_*.mp4
        if (n < 0 || (rest[0] != '_' || (rest[1] != 'v' && rest[1] != 'V'))) return;
        const char* p = rest + 2;
        if (*p < '0' || *p > '9') return;
        int ver = 0;
        while (*p >= '0' && *p <= '9') ver = ver * 10 + (*p++ - '0');
        EpisodeShot* s = shot_of(e, n);
        if (!s) return;
        if (strcmp(p, ".blend") == 0) {
            s->anim_versions++;
            if (ver > s->anim_version) {
                s->anim_version = ver;
                snprintf(s->anim, sizeof s->anim, "%s", d->name);
            }
            if (d->mtime > s->mtime) s->mtime = d->mtime;
        } else if (starts_with_nocase(p, "_playblast") && (ends_with(d->name, ".mp4") || ends_with(d->name, ".mov") || ends_with(d->name, ".m4v"))) {
            // kept per version; the pass after the walk picks the latest version's
            if (ver > s->playblast_version || (ver == s->playblast_version && d->mtime >= s->playblast_mtime)) {
                s->playblast_version = ver;
                snprintf(s->playblast, sizeof s->playblast, "%s", d->name);
                s->playblast_mtime = d->mtime;
            }
            if (d->mtime > s->mtime) s->mtime = d->mtime;
        }
    }
}

static int shot_cmp(const void* a, const void* b) { return ((const EpisodeShot*)a)->number - ((const EpisodeShot*)b)->number; }

bool episode_scan(const char* dir, Episode* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    snprintf(out->dir, sizeof out->dir, "%s", dir);
    size_t len = strlen(out->dir);
    while (len && (out->dir[len - 1] == '/' || out->dir[len - 1] == '\\')) out->dir[--len] = '\0';
    Walk w = { out, 0 };
    if (!tl_dir_walk(out->dir, walk_fn, &w)) {
        snprintf(err, err_cap, "%s", "a pasta do episódio não pôde ser lida");
        return false;
    }
    static const char* const folders[6] = { "Shots", "Preview", "Animacao", "Characters", "Maps", "Audios" };
    for (int k = 0; k < 6; k++) {
        char sub[1200];
        snprintf(sub, sizeof sub, "%s/%s", out->dir, folders[k]);
        w.kind = k + 1;
        tl_dir_walk(sub, walk_fn, &w); // a missing folder: nothing of that kind
    }
    for (int i = 0; i < out->count; i++) {
        EpisodeShot* s = &out->shots[i];
        // the playblast counts for the state only when it is of the latest version
        bool blast_latest = s->playblast[0] && s->playblast_version == s->anim_version && s->anim_version > 0;
        s->state = blast_latest ? EP_STATE_PLAYBLAST : s->anim_version > 0 ? EP_STATE_ANIMATION : s->preview[0] ? EP_STATE_PREVIEW : s->layout[0] ? EP_STATE_LAYOUT : EP_STATE_NONE;
    }
    if (out->count) qsort(out->shots, (size_t)out->count, sizeof *out->shots, shot_cmp);
    return true;
}

void episode_free(Episode* e) {
    free(e->shots);
    free(e->movies);
    memset(e, 0, sizeof *e);
}

typedef struct NumWalk {
    int* out;
    int cap, n;
} NumWalk;

static void num_fn(void* user, const TlDirEntry* d) {
    NumWalk* w = user;
    if (!d->is_dir || !d->name[0]) return;
    for (const char* p = d->name; *p; p++)
        if (*p < '0' || *p > '9') return;
    if (w->n < w->cap) w->out[w->n] = atoi(d->name);
    w->n++;
}

static int int_cmp(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }

int episode_numbered_dirs(const char* dir, int* out, int cap) {
    NumWalk w = { out, cap, 0 };
    if (!tl_dir_walk(dir, num_fn, &w)) return 0;
    int n = w.n < cap ? w.n : cap;
    if (n > 1) qsort(out, (size_t)n, sizeof *out, int_cmp);
    return n;
}

void episode_file_path(const Episode* e, const char* folder, const char* file, char* out, size_t cap) {
    snprintf(out, cap, "%s/%s/%s", e->dir, folder, file);
}

// --- Notes (the program's own folder) ----------------------------------------------------------------------------

static void notes_path(const char* notes_dir, const char* episode_dir, char* out, size_t cap) {
    unsigned h = 2166136261u;
    for (const unsigned char* p = (const unsigned char*)episode_dir; *p; p++) {
        unsigned c = *p == '\\' ? '/' : *p;
        if (c >= 'A' && c <= 'Z') c += 32;
        h = (h ^ c) * 16777619u;
    }
    snprintf(out, cap, "%s/episodio_%08x.txt", notes_dir, h);
}

// The file: "@<shot>" lines, each followed by the note's lines (a note's own line starting with @ is written "@@")
bool episode_note_load(const char* notes_dir, const char* episode_dir, const char* shot, char* out, size_t cap) {
    if (cap) out[0] = '\0';
    char path[1400];
    notes_path(notes_dir, episode_dir, path, sizeof path);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return true;
    char line[2048];
    bool mine = false;
    size_t n = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '@' && line[1] != '@') {
            size_t l = strlen(line);
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            mine = strcmp(line + 1, shot) == 0;
            continue;
        }
        if (!mine) continue;
        const char* text = line[0] == '@' ? line + 1 : line;
        size_t l = strlen(text);
        if (n + l + 1 < cap) memcpy(out + n, text, l), n += l, out[n] = '\0';
    }
    fclose(f);
    while (n && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
    return true;
}

bool episode_note_save(const char* notes_dir, const char* episode_dir, const char* shot, const char* text) {
    char path[1400], tmp[1420];
    notes_path(notes_dir, episode_dir, path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.novo", path);
    tl_make_dirs(notes_dir);
    FILE* in = tl_fopen(path, "rb");
    FILE* out = tl_fopen(tmp, "wb");
    if (!out) {
        if (in) fclose(in);
        return false;
    }
    char line[2048];
    bool skip = false;
    while (in && fgets(line, sizeof line, in)) { // every other scene's note as it is
        if (line[0] == '@' && line[1] != '@') {
            char name[TL_EP_NAME_LEN + 8];
            snprintf(name, sizeof name, "%s", line + 1);
            size_t l = strlen(name);
            while (l && (name[l - 1] == '\n' || name[l - 1] == '\r')) name[--l] = '\0';
            skip = strcmp(name, shot) == 0;
        }
        if (!skip) fputs(line, out);
    }
    if (in) fclose(in);
    if (text && text[0]) {
        fprintf(out, "@%s\n", shot);
        for (const char* p = text; *p;) {
            const char* e = strchr(p, '\n');
            size_t l = e ? (size_t)(e - p) : strlen(p);
            if (*p == '@') fputc('@', out);
            fwrite(p, 1, l, out);
            fputc('\n', out);
            p += l + (e ? 1 : 0);
        }
    }
    fclose(out);
    tl_remove_file(path); // (the notes file, in the program's own folder)
    return tl_move_path(tmp, path);
}
