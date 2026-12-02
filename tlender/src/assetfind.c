#include "assetfind.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_common.h"
#include "packfile.h"
#include "platform.h"
#include "platform_files.h"

#define QH_BYTES (64u * 1024u)
#define MAX_DEPTH 9
#define MAX_FILES 400000

static volatile int32_t s_lock;
static void lock(void) {
    while (!tl_atomic_cas(&s_lock, 0, 1)) tl_cpu_relax();
}
static void unlock(void) { tl_atomic_store(&s_lock, 0); }

// --- Fingerprints -----------------------------------------------------------------------------------------------------

typedef struct Fp {
    char path[PACKFILE_PATH_LEN];
    uint64_t size, qhash;
    int64_t mtime;
} Fp;

#define FP_CACHE 2048
static Fp* s_cache; // ring
static int s_cache_n, s_cache_next;
static Fp* s_notes;
static int s_notes_n, s_notes_cap;

static bool compute_qhash(const char* path, uint64_t size, uint64_t* qhash) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    uint8_t* buf = malloc(QH_BYTES);
    bool ok = buf != NULL;
    uint64_t h = size * 0x9E3779B97F4A7C15ull + 1;
    if (ok) {
        size_t n = fread(buf, 1, QH_BYTES, f);
        h = packfile_hash(buf, n, h);
        if (size > 2ull * QH_BYTES) {
#ifdef _WIN32
            ok = _fseeki64(f, (long long)(size - QH_BYTES), SEEK_SET) == 0;
#else
            ok = fseeko(f, (off_t)(size - QH_BYTES), SEEK_SET) == 0;
#endif
            if (ok) {
                n = fread(buf, 1, QH_BYTES, f);
                h = packfile_hash(buf, n, h);
            }
        } else if (size > QH_BYTES) {
            n = fread(buf, 1, QH_BYTES, f);
            h = packfile_hash(buf, n, h);
        }
    }
    free(buf);
    fclose(f);
    *qhash = h ? h : 1;
    return ok;
}

bool assetfind_fingerprint(const char* path, uint64_t* size, uint64_t* qhash) {
    uint64_t sz = 0;
    int64_t mt = 0;
    bool dir = false;
    if (!path || !path[0] || !tl_file_stat(path, &sz, &mt, &dir) || dir) return false;
    lock();
    for (int i = 0; i < s_cache_n; i++)
        if (s_cache[i].size == sz && s_cache[i].mtime == mt && packfile_same_path(s_cache[i].path, path)) {
            *size = sz;
            *qhash = s_cache[i].qhash;
            unlock();
            return true;
        }
    unlock();
    uint64_t h = 0;
    if (!compute_qhash(path, sz, &h)) return false;
    lock();
    if (!s_cache) s_cache = calloc(FP_CACHE, sizeof *s_cache);
    if (s_cache) {
        Fp* e = &s_cache[s_cache_next];
        s_cache_next = (s_cache_next + 1) % FP_CACHE;
        if (s_cache_n < FP_CACHE) s_cache_n++;
        snprintf(e->path, sizeof e->path, "%s", path);
        e->size = sz;
        e->mtime = mt;
        e->qhash = h;
    }
    unlock();
    *size = sz;
    *qhash = h;
    return true;
}

void assetfind_note(const char* path, uint64_t size, uint64_t qhash) {
    if (!path || !path[0]) return;
    lock();
    int i = 0;
    for (; i < s_notes_n; i++)
        if (packfile_same_path(s_notes[i].path, path)) break;
    if (i == s_notes_n) {
        if (s_notes_n == s_notes_cap) {
            int nc = s_notes_cap ? s_notes_cap * 2 : 64;
            Fp* nn = realloc(s_notes, sizeof *nn * (size_t)nc);
            if (!nn) {
                unlock();
                return;
            }
            s_notes = nn;
            s_notes_cap = nc;
        }
        s_notes_n++;
    }
    snprintf(s_notes[i].path, sizeof s_notes[i].path, "%s", path);
    s_notes[i].size = size;
    s_notes[i].qhash = qhash;
    s_notes[i].mtime = 0;
    unlock();
}

bool assetfind_noted(const char* path, uint64_t* size, uint64_t* qhash) {
    lock();
    for (int i = 0; i < s_notes_n; i++)
        if (packfile_same_path(s_notes[i].path, path)) {
            *size = s_notes[i].size;
            *qhash = s_notes[i].qhash;
            unlock();
            return true;
        }
    unlock();
    return false;
}

void assetfind_clear_notes(void) {
    lock();
    s_notes_n = 0;
    unlock();
}

const char* assetfind_match_name(FindMatch m) {
    switch (m) {
    case FIND_IDENTICAL: return N_("Idêntico");
    case FIND_SAME_PLACE: return N_("Mesmo lugar");
    case FIND_SAME_NAME: return N_("Mesmo nome");
    case FIND_OTHER_EXT: return N_("Outra extensão");
    case FIND_SIMILAR: return N_("Nome parecido");
    default: return N_("Não encontrado");
    }
}

const char* assetfind_match_tip(FindMatch m) {
    switch (m) {
    case FIND_IDENTICAL: return N_("O mesmo conteúdo do arquivo de quando a cena foi salva (tamanho e assinatura iguais), mesmo com outro nome");
    case FIND_SAME_PLACE: return N_("O mesmo nome dentro das mesmas pastas do caminho original (a pasta do projeto foi movida ou copiada)");
    case FIND_SAME_NAME: return N_("Um arquivo com o mesmo nome numa das pastas procuradas");
    case FIND_OTHER_EXT: return N_("O mesmo nome com outra extensão do mesmo tipo (por exemplo .png e .jpg)");
    case FIND_SIMILAR: return N_("Um nome parecido: sem diferença de maiúsculas, separadores ou marcas de cópia como (1) e _copy");
    default: return N_("Nenhum arquivo parecido nas pastas procuradas");
    }
}

// --- Names ------------------------------------------------------------------------------------------------------------

static const char* base_name(const char* p) {
    const char* b = p;
    for (const char* c = p; *c; c++)
        if (*c == '/' || *c == '\\') b = c + 1;
    return b;
}

static void lower_copy(const char* s, char* out, size_t cap) {
    size_t i = 0;
    for (; s[i] && i + 1 < cap; i++) out[i] = (char)(s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]);
    out[i] = '\0';
}

// name -> stem and extension (lowercase)
static void split_name(const char* name, char* stem, size_t scap, char* ext, size_t ecap) {
    char low[512];
    lower_copy(name, low, sizeof low);
    char* dot = strrchr(low, '.');
    if (dot && dot != low) {
        snprintf(ext, ecap, "%s", dot + 1);
        *dot = '\0';
    } else {
        ext[0] = '\0';
    }
    snprintf(stem, scap, "%s", low);
}

static bool ends_with(const char* s, size_t n, const char* tail) {
    size_t t = strlen(tail);
    return n >= t && memcmp(s + n - t, tail, t) == 0;
}

// The stem without case, separators and copy marks: "Pele Final (2)" / "pele_final_copy" / "pele-final.001" -> "pelefinal"
static void norm_stem(const char* stem, char* out, size_t cap) {
    char s[512];
    snprintf(s, sizeof s, "%s", stem);
    size_t n = strlen(s);
    for (int pass = 0; pass < 3; pass++) {
        while (n && (s[n - 1] == ' ' || s[n - 1] == '_' || s[n - 1] == '-' || s[n - 1] == '.')) n--;
        if (n > 2 && s[n - 1] == ')') { // " (12)"
            size_t k = n - 1;
            while (k > 0 && s[k - 1] >= '0' && s[k - 1] <= '9') k--;
            if (k > 0 && k < n - 1 && s[k - 1] == '(') n = k - 1;
        }
        size_t k = n; // ".001", "_1", "-2"
        while (k > 0 && s[k - 1] >= '0' && s[k - 1] <= '9') k--;
        if (k > 0 && k < n && n - k <= 3 && (s[k - 1] == '.' || s[k - 1] == '_' || s[k - 1] == '-' || s[k - 1] == ' ')) n = k - 1;
        static const char* const marks[] = { "copy", "copia", "cópia", "copiar", "copie", "backup", "bak", "old", NULL };
        for (int m = 0; marks[m]; m++)
            if (ends_with(s, n, marks[m]) && n > strlen(marks[m])) {
                size_t k2 = n - strlen(marks[m]);
                if (s[k2 - 1] == ' ' || s[k2 - 1] == '_' || s[k2 - 1] == '-' || s[k2 - 1] == '.') n = k2 - 1;
            }
        s[n] = '\0';
    }
    size_t o = 0;
    for (size_t i = 0; s[i] && o + 1 < cap; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80) out[o++] = (char)c;
    }
    out[o] = '\0';
}

static const char* const k_image_ext[] = { "png", "jpg", "jpeg", "tga", "tif", "tiff", "exr", "hdr", "bmp", "webp", "psd",
                                           "dds", "ktx", "ktx2", "gif", "jp2", "j2c", "dpx", "cin", NULL };

static bool kind_ext(ExtKind kind, const char* ext) {
    if (!ext[0]) return false;
    char fake[64];
    snprintf(fake, sizeof fake, "x.%s", ext);
    ExtKind k = extdata_kind_of_path(fake, EXT_IMAGE);
    if (kind == EXT_IMAGE || kind == EXT_CLIP) {
        if (k == EXT_VIDEO && kind == EXT_CLIP) return true;
        if (k != EXT_IMAGE) return false;
        for (int i = 0; k_image_ext[i]; i++)
            if (strcmp(ext, k_image_ext[i]) == 0) return true;
        return false;
    }
    return k == kind;
}

// --- The search -------------------------------------------------------------------------------------------------------

typedef struct Item {
    FindItem* it;
    char name[256], stem[256], ext[32], norm[256];
    char comps[16][256]; // the original's folders, innermost first (comps[0]: the file's folder)
    int ncomp;
    // the best candidate so far
    int level, common, len;
} Item;

typedef struct Search {
    Item* items;
    int count;
    volatile int32_t* cancel;
    volatile int32_t* scanned;
    int files;
} Search;

static int common_dirs(const Item* x, const char* cand) {
    // folder names shared by the candidate's and the original's innermost folders, in order
    char dir[PACKFILE_PATH_LEN];
    snprintf(dir, sizeof dir, "%s", cand);
    char* cut = (char*)base_name(dir);
    if (cut > dir) cut[-1] = '\0';
    else return 0;
    int n = 0;
    while (n < x->ncomp) {
        const char* last = base_name(dir);
        char low[256];
        lower_copy(last, low, sizeof low);
        if (!low[0] || strcmp(low, x->comps[n]) != 0) break;
        n++;
        if (last == dir) break;
        ((char*)last)[-1] = '\0';
    }
    return n;
}

static void offer(Item* x, const char* cand, int level, bool differs) {
    x->it->candidates++;
    int common = common_dirs(x, cand), len = (int)strlen(cand);
    bool better = level > x->level || (level == x->level && (common > x->common || (common == x->common && len < x->len)));
    if (!better) return;
    x->level = level;
    x->common = common;
    x->len = len;
    snprintf(x->it->found, sizeof x->it->found, "%s", cand);
    x->it->match = (FindMatch)level;
    x->it->content_differs = differs;
}

static bool fp_equal(const Item* x, const char* cand, uint64_t size) {
    if (!x->it->has_fp || size != x->it->size) return false;
    uint64_t s2 = 0, h = 0;
    return assetfind_fingerprint(cand, &s2, &h) && s2 == x->it->size && h == x->it->qhash;
}

static void check_file(Search* s, const char* full, const char* name, uint64_t size) {
    char stem[256], ext[32], low[256], norm[256];
    lower_copy(name, low, sizeof low);
    split_name(name, stem, sizeof stem, ext, sizeof ext);
    norm[0] = '\0';
    for (int i = 0; i < s->count; i++) {
        Item* x = &s->items[i];
        if (x->level >= FIND_IDENTICAL) continue;
        if (strcmp(low, x->name) == 0) {
            if (fp_equal(x, full, size)) offer(x, full, FIND_IDENTICAL, false);
            else offer(x, full, common_dirs(x, full) >= 1 ? FIND_SAME_PLACE : FIND_SAME_NAME, x->it->has_fp);
            continue;
        }
        if (x->it->has_fp && size == x->it->size && fp_equal(x, full, size)) { // renamed copy
            offer(x, full, FIND_IDENTICAL, false);
            continue;
        }
        if (x->level >= FIND_SAME_NAME) continue;
        if (strcmp(stem, x->stem) == 0 && kind_ext(x->it->kind, ext)) {
            offer(x, full, FIND_OTHER_EXT, false);
            continue;
        }
        if (x->level >= FIND_OTHER_EXT || !x->norm[0]) continue;
        if (!norm[0]) norm_stem(stem, norm, sizeof norm);
        if (strcmp(norm, x->norm) == 0 && kind_ext(x->it->kind, ext)) offer(x, full, FIND_SIMILAR, false);
    }
}

static bool skip_dir(const char* name) {
    if (name[0] == '.' || name[0] == '$') return true;
    char low[128];
    lower_copy(name, low, sizeof low);
    static const char* const k_skip[] = { "node_modules", "windows", "program files", "program files (x86)", "programdata",
                                          "appdata", "system volume information", "__pycache__", "$recycle.bin",
                                          "build-dev", "build-release", "build-beta", NULL };
    for (int i = 0; k_skip[i]; i++)
        if (strcmp(low, k_skip[i]) == 0) return true;
    return false;
}

typedef struct DirStack {
    char (*dirs)[PACKFILE_PATH_LEN];
    int* depth;
    int n, cap;
} DirStack;

static void push_dir(DirStack* st, const char* d, int depth) {
    if (st->n == st->cap) {
        int nc = st->cap ? st->cap * 2 : 256;
        char(*nd)[PACKFILE_PATH_LEN] = realloc(st->dirs, sizeof *nd * (size_t)nc);
        int* np = nd ? realloc(st->depth, sizeof *np * (size_t)nc) : NULL;
        if (!nd || !np) {
            if (nd) st->dirs = nd;
            return;
        }
        st->dirs = nd;
        st->depth = np;
        st->cap = nc;
    }
    snprintf(st->dirs[st->n], PACKFILE_PATH_LEN, "%s", d);
    st->depth[st->n++] = depth;
}

typedef struct WalkCtx {
    Search* s;
    DirStack* st;
    const char* dir;
    int depth;
} WalkCtx;

static void walk_entry(void* user, const TlDirEntry* e) {
    WalkCtx* w = user;
    if (w->s->files >= MAX_FILES || (w->s->cancel && tl_atomic_load(w->s->cancel))) return;
    char full[PACKFILE_PATH_LEN];
#ifdef _WIN32
    snprintf(full, sizeof full, "%s\\%s", w->dir, e->name);
#else
    snprintf(full, sizeof full, "%s/%s", w->dir, e->name);
#endif
    if (e->is_dir) {
        if (w->depth < MAX_DEPTH && !skip_dir(e->name)) push_dir(w->st, full, w->depth + 1);
        return;
    }
    w->s->files++;
    if (w->s->scanned) tl_atomic_store(w->s->scanned, w->s->files);
    check_file(w->s, full, e->name, e->size);
}

static void scan_root(Search* s, const char* root, char (*done)[PACKFILE_PATH_LEN], int done_n) {
    DirStack st = { 0 };
    push_dir(&st, root, 0);
    while (st.n > 0 && s->files < MAX_FILES && !(s->cancel && tl_atomic_load(s->cancel))) {
        st.n--;
        char dir[PACKFILE_PATH_LEN];
        snprintf(dir, sizeof dir, "%s", st.dirs[st.n]);
        int depth = st.depth[st.n];
        bool seen = false; // a folder an earlier root already walked
        for (int k = 0; k < done_n && depth > 0; k++)
            if (packfile_same_path(done[k], dir)) seen = true;
        if (seen) continue;
        WalkCtx w = { s, &st, dir, depth };
        tl_dir_walk(dir, walk_entry, &w);
    }
    free(st.dirs);
    free(st.depth);
}

static void prepare(Item* x, FindItem* it) {
    memset(x, 0, sizeof *x);
    x->it = it;
    it->found[0] = '\0';
    it->match = FIND_NONE;
    it->content_differs = false;
    it->candidates = 0;
    const char* name = base_name(it->path);
    lower_copy(name, x->name, sizeof x->name);
    split_name(name, x->stem, sizeof x->stem, x->ext, sizeof x->ext);
    norm_stem(x->stem, x->norm, sizeof x->norm);
    char dir[PACKFILE_PATH_LEN];
    snprintf(dir, sizeof dir, "%s", it->path);
    char* cut = (char*)base_name(dir);
    if (cut > dir) cut[-1] = '\0';
    else dir[0] = '\0';
    while (dir[0] && x->ncomp < 16) {
        const char* last = base_name(dir);
        if (!last[0] || strchr(last, ':')) break; // the drive
        lower_copy(last, x->comps[x->ncomp++], sizeof x->comps[0]);
        if (last == dir) break;
        ((char*)last)[-1] = '\0';
    }
}

// The original's last folders under each root ("Proj/tex/a.png" under "E:/Backup"): no walk needed.
static void same_place(Search* s, const char* const* roots, int root_count) {
    for (int i = 0; i < s->count; i++) {
        Item* x = &s->items[i];
        const char* name = base_name(x->it->path);
        for (int r = 0; r < root_count; r++)
            for (int k = x->ncomp; k >= 1; k--) {
                // original folders comps[k-1] .. comps[0] (original case from the path itself)
                char tail[PACKFILE_PATH_LEN];
                const char* p = x->it->path + strlen(x->it->path);
                int seps = 0;
                while (p > x->it->path) {
                    p--;
                    if (*p == '/' || *p == '\\') {
                        if (++seps == k + 1) {
                            p++;
                            break;
                        }
                    }
                }
                snprintf(tail, sizeof tail, "%s", p);
                char cand[PACKFILE_PATH_LEN];
#ifdef _WIN32
                snprintf(cand, sizeof cand, "%s\\%s", roots[r], tail);
                for (char* c = cand; *c; c++)
                    if (*c == '/') *c = '\\';
#else
                snprintf(cand, sizeof cand, "%s/%s", roots[r], tail);
#endif
                uint64_t size = 0;
                bool dir = false;
                if (packfile_same_path(cand, x->it->path) || !tl_file_stat(cand, &size, NULL, &dir) || dir) continue;
                (void)name;
                if (fp_equal(x, cand, size)) offer(x, cand, FIND_IDENTICAL, false);
                else offer(x, cand, FIND_SAME_PLACE, x->it->has_fp);
                break;
            }
    }
}

void assetfind_run(FindItem* items, int count, const char* const* roots, int root_count, volatile int32_t* cancel,
                   volatile int32_t* scanned) {
    if (count <= 0) return;
    Search s = { calloc((size_t)count, sizeof(Item)), count, cancel, scanned, 0 };
    if (!s.items) return;
    for (int i = 0; i < count; i++) prepare(&s.items[i], &items[i]);
    same_place(&s, roots, root_count);
    char(*done)[PACKFILE_PATH_LEN] = calloc((size_t)(root_count > 0 ? root_count : 1), PACKFILE_PATH_LEN);
    int done_n = 0;
    for (int r = 0; r < root_count && done; r++) {
        bool inside = false; // a root inside an earlier one was walked with it
        for (int k = 0; k < done_n; k++)
            if (packfile_same_path(done[k], roots[r]) || io_path_under(done[k], roots[r])) inside = true;
        if (inside) continue;
        bool all = true;
        for (int i = 0; i < count; i++)
            if (s.items[i].level < FIND_IDENTICAL) all = false;
        if (all) break; // everything found for certain
        scan_root(&s, roots[r], done, done_n);
        snprintf(done[done_n++], PACKFILE_PATH_LEN, "%s", roots[r]);
    }
    free(done);
    free(s.items);
}

// --- Default folders --------------------------------------------------------------------------------------------------

static bool is_dir(const char* p) {
    uint64_t sz;
    bool d = false;
    return p[0] && tl_file_stat(p, &sz, NULL, &d) && d;
}

static bool is_drive_root(const char* p) {
    size_t n = strlen(p);
    return n <= 3 || (n == 1 && (p[0] == '/' || p[0] == '\\'));
}

static int add_root(char (*out)[PACKFILE_PATH_LEN], int n, int cap, const char* p) {
    if (n >= cap || !p || !p[0] || !is_dir(p) || is_drive_root(p)) return n;
    for (int i = 0; i < n; i++)
        if (packfile_same_path(out[i], p)) return n;
    snprintf(out[n], PACKFILE_PATH_LEN, "%s", p);
    return n + 1;
}

int assetfind_default_roots(const char* tlend_path, const FindItem* items, int count, char (*out)[PACKFILE_PATH_LEN],
                            int cap) {
    int n = 0;
    char d[PACKFILE_PATH_LEN];
    if (tlend_path && tlend_path[0]) {
        io_dirname(tlend_path, d, sizeof d);
        n = add_root(out, n, cap, d);
        for (int up = 0; up < 2; up++) {
            char p[PACKFILE_PATH_LEN];
            io_dirname(d, p, sizeof p);
            if (strcmp(p, d) == 0) break;
            snprintf(d, sizeof d, "%s", p);
            n = add_root(out, n, cap, d);
        }
    }
    for (int i = 0; i < count && n < cap; i++) { // the nearest folder of the original that still exists
        snprintf(d, sizeof d, "%s", items[i].path);
        for (int up = 0; up < 12; up++) {
            char p[PACKFILE_PATH_LEN];
            io_dirname(d, p, sizeof p);
            if (strcmp(p, d) == 0 || !p[0] || strcmp(p, ".") == 0) break;
            snprintf(d, sizeof d, "%s", p);
            if (is_dir(d)) {
                n = add_root(out, n, cap, d);
                break;
            }
        }
    }
    const char* home = getenv("USERPROFILE");
    if (!home || !home[0]) home = getenv("HOME");
    if (home && home[0]) {
        static const char* const k_sub[] = { "Documents", "Downloads", "Desktop", "Pictures", "Videos", "Music", NULL };
        for (int i = 0; k_sub[i] && n < cap; i++) {
#ifdef _WIN32
            snprintf(d, sizeof d, "%s\\%s", home, k_sub[i]);
#else
            snprintf(d, sizeof d, "%s/%s", home, k_sub[i]);
#endif
            n = add_root(out, n, cap, d);
        }
    }
    return n;
}

// --- The job ----------------------------------------------------------------------------------------------------------

struct FindJob {
    FindItem* items;
    int count;
    char roots[ASSETFIND_MAX_ROOTS][PACKFILE_PATH_LEN];
    int root_count;
    volatile int32_t cancel, scanned, done;
    TlThread* thread;
};

static int job_main(void* arg) {
    FindJob* j = arg;
    const char* roots[ASSETFIND_MAX_ROOTS];
    for (int i = 0; i < j->root_count; i++) roots[i] = j->roots[i];
    assetfind_run(j->items, j->count, roots, j->root_count, &j->cancel, &j->scanned);
    tl_atomic_store(&j->done, 1);
    return 0;
}

FindJob* assetfind_start(const FindItem* items, int count, const char* const* roots, int root_count) {
    FindJob* j = calloc(1, sizeof *j);
    if (!j) return NULL;
    j->items = calloc((size_t)(count > 0 ? count : 1), sizeof *j->items);
    if (!j->items) {
        free(j);
        return NULL;
    }
    if (count > 0) memcpy(j->items, items, sizeof *items * (size_t)count);
    j->count = count;
    for (int i = 0; i < root_count && i < ASSETFIND_MAX_ROOTS; i++)
        snprintf(j->roots[j->root_count++], PACKFILE_PATH_LEN, "%s", roots[i]);
    j->thread = tl_thread_start(job_main, j);
    if (!j->thread) job_main(j); // no thread: inline
    return j;
}

bool assetfind_done(FindJob* j) { return !j || tl_atomic_load(&j->done) != 0; }
int assetfind_scanned(FindJob* j) { return j ? tl_atomic_load(&j->scanned) : 0; }

const FindItem* assetfind_items(FindJob* j, int* count) {
    if (!j || !assetfind_done(j)) {
        if (count) *count = 0;
        return NULL;
    }
    if (count) *count = j->count;
    return j->items;
}

void assetfind_cancel(FindJob* j) {
    if (j) tl_atomic_store(&j->cancel, 1);
}

void assetfind_free(FindJob* j) {
    if (!j) return;
    assetfind_cancel(j);
    if (j->thread) tl_thread_join(j->thread);
    free(j->items);
    free(j);
}
