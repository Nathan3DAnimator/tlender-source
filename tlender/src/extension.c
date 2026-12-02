// Extensions (extension.h): the checks of a package, installing, the list of what is on, and running through script.h.
#include "extension.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_json.h"
#include "op_registry.h"
#include "platform.h"
#include "platform_files.h"
#include "script.h"
#include "updater.h" // update_exe_dir
#include "zip_read.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define DriverType TlWinDriverType // winnt.h has an enum value of this name, rig.h a type
#include <windows.h>
#undef DriverType
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#define PATH_CAP 1100

// What happened in this session to an extension, kept across the refreshes of the list.
typedef struct ExtSession {
    char id[49];
    bool running;
    char error[400];
} ExtSession;

static struct {
    char root[PATH_CAP]; // "": the default
    ExtensionInfo list[EXTENSION_MAX];
    int count;
    ExtSession session[EXTENSION_MAX];
    int session_count;
} X;

static bool fail(char* err, size_t cap, const char* fmt, const char* a) {
    if (err && cap) snprintf(err, cap, fmt, a ? a : "");
    return false;
}

static ExtSession* session_of(const char* id, bool make) {
    for (int i = 0; i < X.session_count; i++)
        if (!strcmp(X.session[i].id, id)) return &X.session[i];
    if (!make) return NULL;
    ExtSession* s = NULL;
    for (int i = 0; i < X.session_count && !s; i++) // a slot that says nothing any more
        if (!X.session[i].running && !X.session[i].error[0]) s = &X.session[i];
    if (!s && X.session_count < EXTENSION_MAX) s = &X.session[X.session_count++];
    if (!s) return NULL;
    memset(s, 0, sizeof *s);
    snprintf(s->id, sizeof s->id, "%s", id);
    return s;
}

static void set_error(const char* id, const char* text) {
    ExtSession* s = session_of(id, true);
    if (s) snprintf(s->error, sizeof s->error, "%s", text ? text : "");
    int i = extension_find(id);
    if (i >= 0) snprintf(X.list[i].error, sizeof X.list[i].error, "%s", text ? text : "");
}

void extension_set_root(const char* dir) {
    snprintf(X.root, sizeof X.root, "%s", dir ? dir : "");
    X.count = 0;
    X.session_count = 0;
}

bool extension_root(char* out, size_t cap) {
    if (X.root[0]) return snprintf(out, cap, "%s", X.root) < (int)cap;
    char dir[PATH_CAP];
    if (!tl_config_dir(dir, sizeof dir)) return false;
    return snprintf(out, cap, "%s/extensions", dir) < (int)cap;
}

// <root>/<name>
static bool in_root(const char* name, char* out, size_t cap) {
    char root[PATH_CAP];
    if (!extension_root(root, sizeof root)) return false;
    return snprintf(out, cap, "%s/%s", root, name) < (int)cap;
}

// ---------------------------------------------------------------------------
// Names and paths
// ---------------------------------------------------------------------------

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

// "CON", "nul.txt", "Com1 .py": names Windows takes for devices, whatever the extension.
static bool device_name(const char* part, size_t n) {
    char base[16];
    size_t k = 0;
    while (k < n && part[k] != '.') k++;
    while (k > 0 && part[k - 1] == ' ') k--;
    if (k == 0 || k >= sizeof base) return false;
    for (size_t i = 0; i < k; i++) base[i] = lower(part[i]);
    base[k] = '\0';
    if (!strcmp(base, "con") || !strcmp(base, "prn") || !strcmp(base, "aux") || !strcmp(base, "nul") || !strcmp(base, "conin$") ||
        !strcmp(base, "conout$"))
        return true;
    return k == 4 && (!strncmp(base, "com", 3) || !strncmp(base, "lpt", 3)) && base[3] >= '0' && base[3] <= '9';
}

bool extension_path_safe(const char* rel) {
    if (!rel || !rel[0] || strlen(rel) >= EXTENSION_REL_MAX) return false;
    int depth = 0;
    const char* s = rel;
    for (;;) {
        const char* e = s;
        while (*e && *e != '/') {
            unsigned char c = (unsigned char)*e;
            if (c < 32 || c == 127 || strchr("\\:<>\"|?*", c)) return false;
            e++;
        }
        size_t n = (size_t)(e - s);
        // an empty part (a leading, doubled or final '/'); a part ending in '.' or ' ' (Windows cuts them, so ".. "
        // and "..." would not be what they read as; this also refuses "." and "..")
        if (n == 0 || s[n - 1] == '.' || s[n - 1] == ' ' || device_name(s, n)) return false;
        if (++depth > EXTENSION_DEPTH_MAX) return false;
        if (!*e) return true;
        s = e + 1;
    }
}

static bool id_valid(const char* id) {
    size_t n = id ? strlen(id) : 0;
    if (n == 0 || n > 48 || id[0] == '-' || id[0] == '_' || device_name(id, n)) return false;
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

static void id_from_name(const char* name, char* out, size_t cap) {
    size_t n = 0;
    for (const char* p = name; *p && n + 1 < cap; p++) {
        char c = lower(*p);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[n++] = c;
        else if (n > 0 && out[n - 1] != '_') out[n++] = '_';
    }
    while (n > 0 && out[n - 1] == '_') n--;
    out[n] = '\0';
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------

// A symbolic link or a junction: never followed, neither when copying a folder nor when removing one.
static bool is_link(const char* path) {
#ifdef _WIN32
    wchar_t w[PATH_CAP];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, PATH_CAP)) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(w, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    return (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(fd.dwReserved0);
#else
    struct stat st;
    return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
#endif
}

typedef struct Names {
    char (*name)[260];
    bool* dir;
    int count, cap;
    bool over;
} Names;

static void names_add(void* user, const TlDirEntry* e) {
    Names* n = user;
    if (n->count >= n->cap || strlen(e->name) >= sizeof n->name[0]) {
        n->over = true;
        return;
    }
    snprintf(n->name[n->count], sizeof n->name[0], "%s", e->name);
    n->dir[n->count++] = e->is_dir;
}

static bool names_read(const char* dir, Names* n, int cap) {
    memset(n, 0, sizeof *n);
    n->cap = cap;
    n->name = malloc((size_t)cap * sizeof *n->name);
    n->dir = malloc((size_t)cap * sizeof *n->dir);
    return n->name && n->dir && tl_dir_walk(dir, names_add, n);
}

static void names_free(Names* n) {
    free(n->name);
    free(n->dir);
}

// Deletes a file or a folder for good. A link goes away by itself: what it points to is left alone (tl_remove_tree
// would walk into a junction).
static bool remove_safe(const char* path, int depth) {
    bool is_dir = false;
    bool link = is_link(path);
    if (!tl_file_stat(path, NULL, NULL, &is_dir) && !link) return true;
    if (is_dir && !link && depth < 64) {
        for (;;) { // in rounds: a folder may hold more than one round's names
            Names n;
            bool read = names_read(path, &n, 512);
            int removed = 0;
            for (int i = 0; read && i < n.count; i++) {
                char sub[PATH_CAP];
                if (snprintf(sub, sizeof sub, "%s/%s", path, n.name[i]) < (int)sizeof sub && remove_safe(sub, depth + 1)) removed++;
            }
            bool more = read && n.over && removed > 0;
            names_free(&n);
            if (!more) break;
        }
    }
#ifdef _WIN32
    wchar_t w[PATH_CAP];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, PATH_CAP)) return false;
    DWORD attr = GetFileAttributesW(w);
    if (attr == INVALID_FILE_ATTRIBUTES) return true;
    if (attr & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(w, attr & ~(DWORD)FILE_ATTRIBUTE_READONLY);
    return (attr & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(w) != 0 : DeleteFileW(w) != 0;
#else
    return (is_dir && !link ? rmdir(path) : unlink(path)) == 0;
#endif
}

// The whole file when it has at most max bytes (malloc'd, a 0 after it).
static char* read_file(const char* path, size_t max, size_t* size) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    char* data = malloc(max + 2);
    size_t n = data ? fread(data, 1, max + 1, f) : 0;
    fclose(f);
    if (!data || n > max) {
        free(data);
        return NULL;
    }
    data[n] = '\0';
    if (size) *size = n;
    return data;
}

static bool write_file(const char* path, const void* data, size_t size) {
    FILE* f = tl_fopen(path, "wb");
    bool ok = f && fwrite(data, 1, size, f) == size;
    if (f && fclose(f) != 0) ok = false;
    return ok;
}

// ---------------------------------------------------------------------------
// The manifest
// ---------------------------------------------------------------------------

static bool field(const JsonValue* root, const char* key, char* out, size_t cap, bool required, char* err, size_t err_cap) {
    const char* s = json_get_str(root, key, "");
    if (!s[0]) {
        if (required) return fail(err, err_cap, TR("O manifesto da extensão precisa do campo \"%s\"."), key);
        return true;
    }
    if (strlen(s) >= cap) return fail(err, err_cap, TR("O campo \"%s\" do manifesto é longo demais."), key);
    snprintf(out, cap, "%s", s);
    for (char* p = out; *p; p++)
        if ((unsigned char)*p < 32) *p = ' ';
    return true;
}

// <folder>/tlender_extension.json, and the main script it names, which has to be there.
static bool read_manifest(const char* folder, ExtensionInfo* info, char* err, size_t err_cap) {
    memset(info, 0, sizeof *info);
    char path[PATH_CAP];
    snprintf(path, sizeof path, "%s/%s", folder, EXTENSION_MANIFEST);
    size_t size = 0;
    char* text = read_file(path, EXTENSION_MANIFEST_MAX, &size);
    if (!text) return fail(err, err_cap, TR("Não há um manifesto %s que possa ser lido na raiz do pacote."), EXTENSION_MANIFEST);
    JsonDoc doc;
    char why[160] = "";
    if (!json_parse(text, size, &doc, why, sizeof why)) {
        free(text);
        return fail(err, err_cap, TR("O manifesto da extensão não é um JSON válido: %s"), why);
    }
    const JsonValue* r = &doc.root;
    bool ok = r->type == JSON_OBJECT;
    if (!ok) fail(err, err_cap, TR("O manifesto da extensão não é um JSON válido: %s"), "{ }");
    ok = ok && field(r, "name", info->name, sizeof info->name, true, err, err_cap) &&
         field(r, "version", info->version, sizeof info->version, true, err, err_cap) &&
         field(r, "author", info->author, sizeof info->author, true, err, err_cap);
    if (ok) { // the description may be long: it is only cut
        snprintf(info->description, sizeof info->description, "%s", json_get_str(r, "description", ""));
        size_t n = strlen(info->description);
        if (n + 1 == sizeof info->description) { // not in the middle of a UTF-8 character
            while (n > 0 && ((unsigned char)info->description[n - 1] & 0xC0) == 0x80) n--;
            if (n > 0 && ((unsigned char)info->description[n - 1] & 0x80)) n--;
            info->description[n] = '\0';
        }
        for (char* p = info->description; *p; p++)
            if ((unsigned char)*p < 32) *p = ' ';
    }
    ok = ok && field(r, "id", info->id, sizeof info->id, false, err, err_cap) &&
         field(r, "main", info->main, sizeof info->main, false, err, err_cap);
    json_free(&doc);
    free(text);
    if (!ok) return false;
    if (!info->id[0]) id_from_name(info->name, info->id, sizeof info->id);
    if (!id_valid(info->id))
        return fail(err, err_cap, TR("O id da extensão não serve (\"%s\"): use letras minúsculas, números, _ ou -."), info->id);
    if (!info->main[0]) snprintf(info->main, sizeof info->main, "main.py");
    size_t n = strlen(info->main);
    bool is_dir = true;
    snprintf(path, sizeof path, "%s/%s", folder, info->main);
    if (!extension_path_safe(info->main) || n < 4 || strcmp(info->main + n - 3, ".py") != 0 ||
        !tl_file_stat(path, NULL, NULL, &is_dir) || is_dir)
        return fail(err, err_cap, TR("O script principal da extensão não está no pacote: %s"), info->main);
    return true;
}

// ---------------------------------------------------------------------------
// What is on: <root>/enabled.txt, one id per line
// ---------------------------------------------------------------------------

typedef struct IdSet {
    char id[EXTENSION_MAX][49];
    int count;
} IdSet;

static bool set_has(const IdSet* s, const char* id) {
    for (int i = 0; i < s->count; i++)
        if (!strcmp(s->id[i], id)) return true;
    return false;
}

static void enabled_read(IdSet* s) {
    s->count = 0;
    char path[PATH_CAP];
    if (!in_root("enabled.txt", path, sizeof path)) return;
    char* text = read_file(path, 8192, NULL);
    if (!text) return;
    for (char* p = text; *p && s->count < EXTENSION_MAX;) {
        size_t n = strcspn(p, "\r\n");
        char end = p[n];
        p[n] = '\0';
        if (id_valid(p) && !set_has(s, p)) snprintf(s->id[s->count++], 49, "%s", p);
        p += n + (end ? 1 : 0);
    }
    free(text);
}

static bool enabled_write(const IdSet* s) {
    char path[PATH_CAP], tmp[PATH_CAP], root[PATH_CAP], text[EXTENSION_MAX * 50 + 1];
    if (!extension_root(root, sizeof root) || !tl_make_dirs(root) || !in_root("enabled.txt", path, sizeof path) ||
        !in_root("enabled.tmp", tmp, sizeof tmp))
        return false;
    size_t n = 0;
    text[0] = '\0';
    for (int i = 0; i < s->count; i++) n += (size_t)snprintf(text + n, sizeof text - n, "%s\n", s->id[i]);
    return write_file(tmp, text, n) && tl_replace_file(tmp, path);
}

static bool enabled_set(const char* id, bool on) {
    static IdSet s;
    enabled_read(&s);
    if (set_has(&s, id) == on) return true;
    if (on) {
        if (s.count >= EXTENSION_MAX) return false;
        snprintf(s.id[s.count++], 49, "%s", id);
    } else {
        int n = 0;
        for (int i = 0; i < s.count; i++)
            if (strcmp(s.id[i], id) != 0) {
                if (n != i) memcpy(s.id[n], s.id[i], 49);
                n++;
            }
        s.count = n;
    }
    bool ok = enabled_write(&s);
    int at = extension_find(id);
    if (ok && at >= 0) X.list[at].enabled = on;
    return ok;
}

// ---------------------------------------------------------------------------
// The list
// ---------------------------------------------------------------------------

static void list_one(void* user, const TlDirEntry* e) {
    const IdSet* enabled = user;
    if (!e->is_dir || !id_valid(e->name) || X.count >= EXTENSION_MAX) return;
    char folder[PATH_CAP], why[400] = "";
    if (!in_root(e->name, folder, sizeof folder)) return;
    ExtensionInfo* x = &X.list[X.count++];
    bool good = read_manifest(folder, x, why, sizeof why);
    snprintf(x->id, sizeof x->id, "%s", e->name); // the folder is the id
    if (!good) {
        if (!x->name[0]) snprintf(x->name, sizeof x->name, "%s", e->name);
        x->main[0] = '\0'; // it can't be turned on
        snprintf(x->error, sizeof x->error, "%s", why);
    }
    x->enabled = set_has(enabled, e->name);
    const ExtSession* s = session_of(e->name, false);
    if (s) {
        x->running = s->running;
        if (s->error[0]) snprintf(x->error, sizeof x->error, "%s", s->error);
    }
}

static int by_name(const void* a, const void* b) {
    const ExtensionInfo* x = a;
    const ExtensionInfo* y = b;
    int c = strcmp(x->name, y->name);
    return c ? c : strcmp(x->id, y->id);
}

int extension_refresh(void) {
    static IdSet enabled;
    enabled_read(&enabled);
    X.count = 0;
    char root[PATH_CAP];
    if (!extension_root(root, sizeof root) || !tl_dir_walk(root, list_one, &enabled)) return 0;
    qsort(X.list, (size_t)X.count, sizeof X.list[0], by_name);
    // An id left on without its folder would turn on whatever came to that folder later: it goes.
    if (X.count < EXTENSION_MAX) {
        bool changed = false;
        int n = 0;
        for (int i = 0; i < enabled.count; i++) {
            if (extension_find(enabled.id[i]) >= 0) {
                if (n != i) memcpy(enabled.id[n], enabled.id[i], 49);
                n++;
            } else changed = true;
        }
        enabled.count = n;
        if (changed) enabled_write(&enabled);
    }
    return X.count;
}

int extension_count(void) { return X.count; }
const ExtensionInfo* extension_at(int i) { return i >= 0 && i < X.count ? &X.list[i] : NULL; }

int extension_find(const char* id) {
    for (int i = 0; id && i < X.count; i++)
        if (!strcmp(X.list[i].id, id)) return i;
    return -1;
}

// ---------------------------------------------------------------------------
// Installing: everything into <root>/.staging, checked, then moved into place. Nothing here runs code.
// ---------------------------------------------------------------------------

typedef struct Budget {
    int files;
    uint64_t total;
    char* err;
    size_t err_cap;
    char (*seen)[EXTENSION_REL_MAX]; // the names of a zip, lower case: no two that Windows takes for one
} Budget;

static bool budget_add(Budget* b, const char* name, uint64_t size) {
    if (++b->files > EXTENSION_FILES_MAX) return fail(b->err, b->err_cap, TR("O pacote tem arquivos demais (limite: %s)."), "500");
    if (size > EXTENSION_FILE_MAX) return fail(b->err, b->err_cap, TR("Um arquivo do pacote é grande demais: %s"), name);
    b->total += size;
    if (b->total > EXTENSION_TOTAL_MAX) return fail(b->err, b->err_cap, TR("O pacote desempacotado passa do limite de %s MB."), "48");
    return true;
}

static bool check_entry(void* user, const char* name, uint64_t size) {
    Budget* b = user;
    char rel[EXTENSION_REL_MAX + 2];
    size_t n = strlen(name);
    bool folder = n > 0 && name[n - 1] == '/';
    if (n >= sizeof rel) return fail(b->err, b->err_cap, TR("O pacote tem um caminho inseguro e foi recusado: %s"), name);
    snprintf(rel, sizeof rel, "%s", name);
    if (folder) rel[n - 1] = '\0';
    if (!extension_path_safe(rel) || (folder && size != 0))
        return fail(b->err, b->err_cap, TR("O pacote tem um caminho inseguro e foi recusado: %s"), name);
    if (!budget_add(b, name, size)) return false;
    char* mine = b->seen[b->files - 1];
    for (size_t i = 0; i <= strlen(rel); i++) mine[i] = lower(rel[i]);
    for (int i = 0; i < b->files - 1; i++)
        if (!strcmp(b->seen[i], mine)) return fail(b->err, b->err_cap, TR("O pacote tem dois arquivos com o mesmo nome: %s"), name);
    return true;
}

static bool install_zip(const char* path, const char* staging, char* err, size_t err_cap) {
    // a copy of our own: what is checked is what is unpacked, whoever writes the original meanwhile
    size_t size = 0;
    char* data = read_file(path, EXTENSION_ZIP_MAX, &size);
    if (!data) return fail(err, err_cap, TR("Não foi possível ler o zip, ou ele passa do limite de %s MB."), "24");
    char copy[PATH_CAP], why[300] = "";
    bool ok = in_root(".staging.zip", copy, sizeof copy) && write_file(copy, data, size);
    free(data);
    if (!ok) return fail(err, err_cap, TR("Não foi possível gravar na pasta das extensões."), NULL);
    Budget b = { 0, 0, err, err_cap, NULL };
    b.seen = malloc((size_t)(EXTENSION_FILES_MAX + 1) * sizeof *b.seen);
    if (err && err_cap) err[0] = '\0';
    ok = b.seen && zip_list(copy, check_entry, &b, why, sizeof why);
    if (ok) ok = zip_extract(copy, staging, true, NULL, why, sizeof why);
    if (!ok && err && err_cap && !err[0]) fail(err, err_cap, TR("O zip não pôde ser aberto: %s"), why);
    free(b.seen);
    tl_remove_file(copy);
    return ok;
}

static bool copy_folder(const char* from, const char* to, const char* rel, Budget* b) {
    if (!tl_make_dirs(to)) return fail(b->err, b->err_cap, TR("Não foi possível gravar na pasta das extensões."), NULL);
    Names n;
    if (!names_read(from, &n, EXTENSION_FILES_MAX + 1)) {
        names_free(&n);
        return fail(b->err, b->err_cap, TR("Não foi possível ler a pasta: %s"), from);
    }
    bool ok = !n.over || fail(b->err, b->err_cap, TR("O pacote tem arquivos demais (limite: %s)."), "500");
    for (int i = 0; ok && i < n.count; i++) {
        const char* name = n.name[i];
        // a developer's folder: version control and Python's cache stay behind
        if (name[0] == '.' || !strcmp(name, "__pycache__")) continue;
        char src[PATH_CAP], dst[PATH_CAP], r[PATH_CAP];
        snprintf(r, sizeof r, "%s%s%s", rel, rel[0] ? "/" : "", name);
        if (snprintf(src, sizeof src, "%s/%s", from, name) >= (int)sizeof src ||
            snprintf(dst, sizeof dst, "%s/%s", to, name) >= (int)sizeof dst || !extension_path_safe(r) || is_link(src)) {
            ok = fail(b->err, b->err_cap, TR("O pacote tem um caminho inseguro e foi recusado: %s"), r);
            break;
        }
        uint64_t size = 0;
        bool is_dir = false;
        if (!tl_file_stat(src, &size, NULL, &is_dir)) ok = fail(b->err, b->err_cap, TR("Não foi possível ler a pasta: %s"), src);
        else if (is_dir) ok = budget_add(b, r, 0) && copy_folder(src, dst, r, b);
        else if ((ok = budget_add(b, r, size)) != false) {
            size_t got = 0;
            char* data = read_file(src, (size_t)size, &got);
            ok = data && write_file(dst, data, got);
            free(data);
            if (!ok) fail(b->err, b->err_cap, TR("Não foi possível ler a pasta: %s"), src);
        }
    }
    names_free(&n);
    return ok;
}

bool extension_install(const char* path, char* id_out, size_t id_cap, char* err, size_t err_cap) {
    if (id_out && id_cap) id_out[0] = '\0';
    if (err && err_cap) err[0] = '\0';
    bool is_dir = false;
    if (!path || !path[0] || !tl_file_stat(path, NULL, NULL, &is_dir))
        return fail(err, err_cap, TR("Não foi possível ler a pasta: %s"), path);
    char root[PATH_CAP], staging[PATH_CAP], source[PATH_CAP];
    if (!extension_root(root, sizeof root) || !tl_make_dirs(root) || !in_root(".staging", staging, sizeof staging) ||
        !remove_safe(staging, 0))
        return fail(err, err_cap, TR("Não foi possível gravar na pasta das extensões."), NULL);
    ExtensionInfo info;
    bool ok;
    if (is_dir) {
        snprintf(source, sizeof source, "%s", path);
        size_t n = strlen(source);
        while (n > 1 && (source[n - 1] == '/' || source[n - 1] == '\\')) source[--n] = '\0';
        // the manifest first: a folder picked by mistake is not copied
        Budget b = { 0, 0, err, err_cap, NULL };
        ok = read_manifest(source, &info, err, err_cap) && copy_folder(source, staging, "", &b);
    } else ok = install_zip(path, staging, err, err_cap);
    ok = ok && read_manifest(staging, &info, err, err_cap);
    if (ok) {
        const ExtSession* s = session_of(info.id, false);
        if (s && s->running)
            ok = fail(err, err_cap, TR("Já há uma extensão ligada com o id \"%s\": desligue-a antes de instalar de novo."), info.id);
    }
    if (ok) {
        extension_refresh();
        char dest[PATH_CAP];
        if (extension_find(info.id) < 0 && extension_count() >= EXTENSION_MAX)
            ok = fail(err, err_cap, TR("Há extensões instaladas demais."), NULL);
        // off before anything is put in place: what arrives is always off
        else if (!enabled_set(info.id, false) || !in_root(info.id, dest, sizeof dest) || !remove_safe(dest, 0) ||
                 !tl_move_path(staging, dest))
            ok = fail(err, err_cap, TR("Não foi possível gravar na pasta das extensões."), NULL);
    }
    if (!ok) remove_safe(staging, 0);
    else {
        set_error(info.id, "");
        if (id_out && id_cap) snprintf(id_out, id_cap, "%s", info.id);
    }
    extension_refresh();
    return ok;
}

// ---------------------------------------------------------------------------
// On and off
// ---------------------------------------------------------------------------

// Runs one that is installed. <root>/loading.txt says which while it loads: left behind, it closed the program.
static bool run_extension(OpContext* c, const ExtensionInfo* x, char* err, size_t err_cap) {
    char folder[PATH_CAP], main_path[PATH_CAP], mark[PATH_CAP], id[49];
    snprintf(id, sizeof id, "%s", x->id);
    if (!x->main[0]) return fail(err, err_cap, "%s", x->error);
    if (!in_root(id, folder, sizeof folder) || snprintf(main_path, sizeof main_path, "%s/%s", folder, x->main) >= (int)sizeof main_path ||
        !in_root("loading.txt", mark, sizeof mark))
        return fail(err, err_cap, TR("Não foi possível gravar na pasta das extensões."), NULL);
    ExtSession* s = session_of(id, true);
    if (!s) return fail(err, err_cap, TR("Há extensões instaladas demais."), NULL);
    write_file(mark, id, strlen(id));
    ScriptResult r;
    bool ok = script_extension_run(c, id, main_path, &r);
    tl_remove_file(mark);
    s = session_of(id, true); // the extension may have asked for the list meanwhile
    if (s) {
        s->running = ok;
        snprintf(s->error, sizeof s->error, "%s", ok ? "" : r.error);
    }
    if (!ok) fail(err, err_cap, "%s", r.error);
    script_result_free(&r);
    int at = extension_find(id);
    if (at >= 0) {
        X.list[at].running = ok;
        snprintf(X.list[at].error, sizeof X.list[at].error, "%s", s ? s->error : "");
    }
    return ok;
}

bool extension_enable(OpContext* c, const char* id, char* err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    extension_refresh();
    int at = extension_find(id);
    if (at < 0) return fail(err, err_cap, TR("Extensão não instalada: %s"), id);
    if (X.list[at].running) return enabled_set(id, true);
    char why[300] = "";
    if (!script_available(why, sizeof why)) {
        set_error(id, why);
        return fail(err, err_cap, "%s", why);
    }
    ExtensionInfo x = X.list[at];
    if (!run_extension(c, &x, err, err_cap)) {
        enabled_set(x.id, false);
        return false;
    }
    if (!enabled_set(x.id, true)) return fail(err, err_cap, TR("Não foi possível gravar na pasta das extensões."), NULL);
    return true;
}

bool extension_disable(OpContext* c, const char* id, char* err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    if (!id_valid(id)) return fail(err, err_cap, TR("Extensão não instalada: %s"), id);
    char own[49];
    snprintf(own, sizeof own, "%s", id);
    bool ok = true;
    // off first: an unregister() that closes the program must not find it on again
    if (!enabled_set(own, false)) ok = fail(err, err_cap, TR("Não foi possível gravar na pasta das extensões."), NULL);
    ExtSession* s = session_of(own, false);
    if (s && s->running) {
        s->running = false;
        ScriptResult r;
        if (!script_extension_stop(c, own, &r)) ok = fail(err, err_cap, "%s", r.error);
        script_result_free(&r);
    }
    set_error(own, ok ? "" : err ? err : "");
    int at = extension_find(own);
    if (at >= 0) X.list[at].running = false;
    return ok;
}

bool extension_remove(OpContext* c, const char* id, char* err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    if (!id_valid(id)) return fail(err, err_cap, TR("Extensão não instalada: %s"), id);
    char own[49], folder[PATH_CAP];
    snprintf(own, sizeof own, "%s", id);
    extension_refresh();
    if (extension_find(own) < 0 || !in_root(own, folder, sizeof folder)) return fail(err, err_cap, TR("Extensão não instalada: %s"), own);
    extension_disable(c, own, err, err_cap); // an unregister() that fails doesn't keep it installed
    if (err && err_cap) err[0] = '\0';
    bool ok = remove_safe(folder, 0);
    if (!ok) fail(err, err_cap, TR("Não foi possível excluir a pasta da extensão: %s"), folder);
    else set_error(own, "");
    extension_refresh();
    return ok;
}

int extension_load_enabled(OpContext* c, char* err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    const char* env = getenv("TLENDER_EXTENSIONS");
    if (env && !strcmp(env, "none")) return 0;
    extension_refresh();
    char mark[PATH_CAP];
    if (in_root("loading.txt", mark, sizeof mark)) {
        char* left = read_file(mark, 64, NULL);
        if (left) {
            if (id_valid(left)) {
                const char* why = TR("O programa fechou enquanto carregava esta extensão: ela foi desligada.");
                enabled_set(left, false);
                set_error(left, why);
                fail(err, err_cap, "%s", why);
            }
            free(left);
            tl_remove_file(mark);
        }
    }
    int running = 0;
    static char ids[EXTENSION_MAX][49];
    int n = 0;
    for (int i = 0; i < X.count; i++)
        if (X.list[i].enabled && !X.list[i].running) snprintf(ids[n++], 49, "%s", X.list[i].id);
    for (int i = 0; i < n; i++) {
        int at = extension_find(ids[i]);
        if (at < 0) continue;
        ExtensionInfo x = X.list[at];
        char why[400] = "";
        if (run_extension(c, &x, why, sizeof why)) running++;
        else if (err && err_cap && !err[0]) snprintf(err, err_cap, "%s: %s", x.name, why);
    }
    return running;
}

// ---------------------------------------------------------------------------
// The examples that come with the program
// ---------------------------------------------------------------------------

bool script_examples_dir(char* out, size_t cap) {
    char base[PATH_CAP];
    bool is_dir = false;
    if (tl_getenv_utf8("TLENDER_DATA_DIR", base, sizeof base) && base[0]) snprintf(out, cap, "%s/script_examples", base);
    else if (update_exe_dir(base, sizeof base)) snprintf(out, cap, "%s/data/script_examples", base);
    else return false;
    return tl_file_stat(out, NULL, NULL, &is_dir) && is_dir;
}

typedef struct ExampleList {
    char (*names)[96];
    int count, max;
} ExampleList;

static void example_one(void* user, const char* name) {
    ExampleList* l = user;
    size_t n = strlen(name);
    if (l->count < l->max && n > 3 && n < 96 && !strcmp(name + n - 3, ".py")) snprintf(l->names[l->count++], 96, "%s", name);
}

static int by_text(const void* a, const void* b) { return strcmp(a, b); }

int script_examples_list(const char* dir, char (*names)[96], int max) {
    ExampleList l = { names, 0, max };
    if (!tl_list_dir(dir, example_one, &l)) return 0;
    qsort(names, (size_t)l.count, 96, by_text);
    return l.count;
}
