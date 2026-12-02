#include "updater.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crashlog.h"
// io_fbx_internal.h clashes with windows.h (DriverType): only its raw inflate (zip entries, the delta update's files)
bool fbx_inflate_raw(const uint8_t* in, size_t in_len, uint8_t* out, size_t out_len);
#include "io_json.h"
#include "platform.h"
#include "platform_files.h"
#include "tl_crypto.h"
#include "zip_read.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#endif

// --- Versions ---------------------------------------------------------------------------------------------------------

void tl_version_clean(const char* tag, char* out, size_t cap) {
    const char* s = tag ? tag : "";
    while (*s == ' ') s++;
    if (!_strnicmp(s, "tlender", 7)) s += 7;
    while (*s == ' ' || *s == '-' || *s == '_') s++;
    if (*s == 'v' || *s == 'V') s++;
    snprintf(out, cap, "%s", s);
    size_t n = strlen(out);
    while (n && (out[n - 1] == ' ' || out[n - 1] == '\r' || out[n - 1] == '\n')) out[--n] = 0;
}

bool tl_version_is_beta(const char* v) {
    char c[64];
    tl_version_clean(v, c, sizeof c);
    size_t n = strlen(c);
    return n >= 2 && c[n - 2] == '_' && (c[n - 1] == 'b' || c[n - 1] == 'B');
}

// The numbers of a version (up to 6) and whether it is a beta.
static int parse_version(const char* v, long nums[6], bool* beta) {
    char c[64];
    tl_version_clean(v, c, sizeof c);
    *beta = tl_version_is_beta(c);
    int n = 0;
    const char* s = c;
    while (*s && n < 6) {
        if (!isdigit((unsigned char)*s)) break;
        nums[n++] = strtol(s, (char**)&s, 10);
        if (*s == '.') s++;
        else break;
    }
    for (int i = n; i < 6; i++) nums[i] = 0;
    return n;
}

int tl_version_compare(const char* a, const char* b) {
    long na[6], nb[6];
    bool ba, bb;
    parse_version(a, na, &ba);
    parse_version(b, nb, &bb);
    for (int i = 0; i < 6; i++)
        if (na[i] != nb[i]) return na[i] < nb[i] ? -1 : 1;
    if (ba != bb) return ba ? -1 : 1; // 0.09_b comes before 0.09
    return 0;
}

bool update_wildcard(const char* p, const char* s) {
    if (!*p) return !*s;
    if (*p == '*') {
        for (const char* t = s;; t++) {
            if (update_wildcard(p + 1, t)) return true;
            if (!*t) return false;
        }
    }
    return *s && tolower((unsigned char)*p) == tolower((unsigned char)*s) && update_wildcard(p + 1, s + 1);
}

// --- The release ------------------------------------------------------------------------------------------------------

void update_info_free(UpdateInfo* u) {
    free(u->notes);
    u->notes = NULL;
}

// One release object into u (the package: the first asset matching pattern, with its .sig / .sha256).
static bool parse_release_value(const JsonValue* r, const char* pattern, UpdateInfo* u, char* err, size_t err_cap) {
    memset(u, 0, sizeof *u);
    if (r->type != JSON_OBJECT) {
        snprintf(err, err_cap, "resposta inesperada do servidor");
        return false;
    }
    snprintf(u->tag, sizeof u->tag, "%s", json_get_str(r, "tag_name", ""));
    tl_version_clean(u->tag, u->version, sizeof u->version);
    snprintf(u->name, sizeof u->name, "%s", json_get_str(r, "name", u->tag));
    snprintf(u->page_url, sizeof u->page_url, "%s", json_get_str(r, "html_url", ""));
    u->draft = json_get_bool(r, "draft", false);
    u->prerelease = json_get_bool(r, "prerelease", false);
    const char* body = json_get_str(r, "body", "");
    if (body[0]) {
        u->notes = malloc(strlen(body) + 1);
        if (u->notes) strcpy(u->notes, body);
    }
    const JsonValue* assets = json_get(r, "assets");
    for (size_t i = 0; i < json_len(assets); i++) {
        const JsonValue* a = json_at(assets, i);
        const char* name = json_get_str(a, "name", "");
        if (!u->asset_name[0] && pattern && update_wildcard(pattern, name)) {
            snprintf(u->asset_name, sizeof u->asset_name, "%s", name);
            snprintf(u->asset_url, sizeof u->asset_url, "%s", json_get_str(a, "browser_download_url", ""));
            u->asset_size = (uint64_t)json_get_num(a, "size", 0);
        }
    }
    if (u->asset_name[0]) { // its signature and hash: "<package>.sig", "<package>.sha256"
        for (size_t i = 0; i < json_len(assets); i++) {
            const JsonValue* a = json_at(assets, i);
            const char* name = json_get_str(a, "name", "");
            size_t pn = strlen(u->asset_name);
            if (strncmp(name, u->asset_name, pn) != 0) continue;
            if (!_stricmp(name + pn, ".sig"))
                snprintf(u->sig_url, sizeof u->sig_url, "%s", json_get_str(a, "browser_download_url", ""));
            else if (!_stricmp(name + pn, ".sha256"))
                snprintf(u->sha_url, sizeof u->sha_url, "%s", json_get_str(a, "browser_download_url", ""));
        }
    }
    for (size_t i = 0; i < json_len(assets); i++) { // the file list of the delta update and its signature
        const JsonValue* a = json_at(assets, i);
        const char* name = json_get_str(a, "name", "");
        size_t n = strlen(name);
        if (n > 10 && !_stricmp(name + n - 10, ".files.txt"))
            snprintf(u->files_url, sizeof u->files_url, "%s", json_get_str(a, "browser_download_url", ""));
        else if (n > 14 && !_stricmp(name + n - 14, ".files.txt.sig"))
            snprintf(u->files_sig_url, sizeof u->files_sig_url, "%s", json_get_str(a, "browser_download_url", ""));
    }
    if (!update_version_safe(u->version)) { // the version names folders: a tag like "../x" never gets there
        snprintf(err, err_cap, "versão inválida na release: %s", u->tag);
        update_info_free(u);
        return false;
    }
    return true;
}

bool update_is_offer(const UpdateInfo* u, const char* current) {
    if (u->draft || u->prerelease || tl_version_is_beta(u->version) || tl_version_is_beta(u->tag)) return false;
    if (!u->asset_url[0] && !u->page_url[0]) return false;
    return tl_version_compare(u->version, current) > 0;
}

bool update_is_beta(const UpdateInfo* u) {
    return u->prerelease || tl_version_is_beta(u->version) || tl_version_is_beta(u->tag);
}

bool update_is_offer_channel(const UpdateInfo* u, const char* current, bool beta) {
    if (u->draft || (!u->asset_url[0] && !u->page_url[0]) || !u->version[0]) return false;
    int c = tl_version_compare(u->version, current);
    if (beta) return c > 0; // the newest, beta or release, when ahead of the one in use
    if (update_is_beta(u)) return false;
    return c > 0 || (c != 0 && tl_version_is_beta(current)); // a beta in use, the channel off: back to the release
}

bool update_is_return(const UpdateInfo* u, const char* current) {
    return !update_is_beta(u) && tl_version_is_beta(current) && tl_version_compare(u->version, current) < 0;
}

bool update_parse_release(const char* json, size_t len, const char* pattern, UpdateInfo* u, char* err, size_t err_cap) {
    memset(u, 0, sizeof *u);
    JsonDoc doc;
    if (!json_parse(json, len, &doc, err, err_cap)) return false;
    bool ok = parse_release_value(&doc.root, pattern, u, err, err_cap);
    json_free(&doc);
    return ok;
}

bool update_parse_channel(const char* json, size_t len, const char* pattern, bool beta, UpdateInfo* u, char* err,
                          size_t err_cap) {
    memset(u, 0, sizeof *u);
    JsonDoc doc;
    if (!json_parse(json, len, &doc, err, err_cap)) return false;
    bool ok = false;
    if (doc.root.type == JSON_OBJECT) { // one release (latest_url, the tests)
        ok = parse_release_value(&doc.root, pattern, u, err, err_cap);
    } else if (doc.root.type == JSON_ARRAY) {
        // the newest release of the channel with a package (drafts and broken entries skipped)
        for (size_t i = 0; i < json_len(&doc.root); i++) {
            UpdateInfo c;
            char e2[160];
            if (!parse_release_value(json_at(&doc.root, i), pattern, &c, e2, sizeof e2)) continue;
            bool usable = !c.draft && c.version[0] && (c.asset_url[0] || c.page_url[0]) && (beta || !update_is_beta(&c));
            if (usable && (!ok || tl_version_compare(c.version, u->version) > 0)) {
                if (ok) update_info_free(u);
                *u = c;
                ok = true;
            } else {
                update_info_free(&c);
            }
        }
        if (!ok) snprintf(err, err_cap, "%s", beta ? "nenhuma release publicada" : "nenhuma release (só betas) publicada");
    } else {
        snprintf(err, err_cap, "resposta inesperada do servidor");
    }
    json_free(&doc);
    return ok;
}

void update_endpoint_urls(const char* repo, const char* latest_url, char* api, size_t api_cap, char* page, size_t page_cap) {
    api[0] = page[0] = 0;
    bool repo_ok = repo && repo[0] && strchr(repo, '/') && !strpbrk(repo, " ?#\\");
    if (latest_url && latest_url[0]) snprintf(api, api_cap, "%s", latest_url);
    else if (repo_ok) snprintf(api, api_cap, "https://api.github.com/repos/%s/releases?per_page=100", repo); // releases and betas
    if (repo_ok) snprintf(page, page_cap, "https://github.com/%s/releases", repo);
}

static const char* k_json_headers = "Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";

// The text between two markers inside [s, e), copied into out (false when not there)
static bool atom_between(const char* s, const char* e, const char* a, const char* b, char* out, size_t cap) {
    size_t la = strlen(a);
    for (const char* p = s; p + la <= e; p++) {
        if (memcmp(p, a, la) != 0) continue;
        const char* v = p + la;
        size_t lb = strlen(b);
        for (const char* q = v; q + lb <= e; q++)
            if (memcmp(q, b, lb) == 0) {
                size_t n = (size_t)(q - v) < cap - 1 ? (size_t)(q - v) : cap - 1;
                memcpy(out, v, n);
                out[n] = 0;
                return true;
            }
        return false;
    }
    return false;
}

bool update_parse_atom(const char* xml, size_t len, const char* repo, const char* pattern, bool beta, UpdateInfo* u,
                       char* err, size_t err_cap) {
    memset(u, 0, sizeof *u);
    if (!xml || !repo || !repo[0] || !pattern || !pattern[0]) {
        snprintf(err, err_cap, "feed de releases sem dados");
        return false;
    }
    const char* end = xml + len;
    bool ok = false;
    for (const char* p = xml; p < end;) {
        const char* s = strstr(p, "<entry>");
        if (!s || s >= end) break;
        const char* e = strstr(s, "</entry>");
        if (!e || e > end) e = end;
        p = e + 1;
        char tag[64] = "", title[160] = "";
        if (!atom_between(s, e, "/releases/tag/", "\"", tag, sizeof tag) || !tag[0]) continue;
        atom_between(s, e, "<title>", "</title>", title, sizeof title);
        UpdateInfo c;
        memset(&c, 0, sizeof c);
        snprintf(c.tag, sizeof c.tag, "%s", tag);
        tl_version_clean(c.tag, c.version, sizeof c.version);
        if (!c.version[0] || !update_version_safe(c.version) || strpbrk(tag, "/\\?#\"<> ")) continue;
        snprintf(c.name, sizeof c.name, "%s", title[0] ? title : tag);
        snprintf(c.page_url, sizeof c.page_url, "https://github.com/%s/releases/tag/%s", repo, tag);
        c.prerelease = tl_version_is_beta(c.version) || tl_version_is_beta(c.tag);
        // the package: the pattern with its '*' as the version ("Tlender-*-win64.zip" -> "Tlender-0.32_b-win64.zip")
        const char* star = strchr(pattern, '*');
        if (star) snprintf(c.asset_name, sizeof c.asset_name, "%.*s%s%s", (int)(star - pattern), pattern, c.version, star + 1);
        else snprintf(c.asset_name, sizeof c.asset_name, "%s", pattern);
        if (strchr(c.asset_name, '*') || strchr(c.asset_name, '?')) continue; // a pattern this cannot name
        char base[1200];
        snprintf(base, sizeof base, "https://github.com/%s/releases/download/%s/", repo, tag);
        snprintf(c.asset_url, sizeof c.asset_url, "%s%s", base, c.asset_name);
        snprintf(c.sig_url, sizeof c.sig_url, "%s%s.sig", base, c.asset_name);
        snprintf(c.sha_url, sizeof c.sha_url, "%s%s.sha256", base, c.asset_name);
        size_t an = strlen(c.asset_name);
        if (an > 4 && !_stricmp(c.asset_name + an - 4, ".zip")) { // the delta's file list (a package that is a zip)
            snprintf(c.files_url, sizeof c.files_url, "%s%.*s.files.txt", base, (int)(an - 4), c.asset_name);
            snprintf(c.files_sig_url, sizeof c.files_sig_url, "%s%.*s.files.txt.sig", base, (int)(an - 4), c.asset_name);
        }
        bool usable = beta || !update_is_beta(&c);
        if (usable && (!ok || tl_version_compare(c.version, u->version) > 0)) *u = c, ok = true;
    }
    if (!ok) snprintf(err, err_cap, "%s", beta ? "nenhuma release publicada" : "nenhuma release (só betas) publicada");
    return ok;
}

// owner/name from an API address (https://api.github.com/repos/<owner>/<name>/...)
static bool repo_from_api(const char* url, char* repo, size_t cap) {
    const char* p = url ? strstr(url, "api.github.com/repos/") : NULL;
    if (!p) return false;
    p += strlen("api.github.com/repos/");
    const char* s1 = strchr(p, '/');
    if (!s1) return false;
    const char* s2 = strchr(s1 + 1, '/');
    size_t n = s2 ? (size_t)(s2 - p) : strlen(p);
    if (n == 0 || n >= cap) return false;
    memcpy(repo, p, n);
    repo[n] = 0;
    return !strpbrk(repo, " ?#\\");
}

void update_relay_url(const char* relay, const char* repo, char* out, size_t cap) {
    if (cap) out[0] = 0;
    bool repo_ok = repo && repo[0] && strchr(repo, '/') && !strpbrk(repo, " ?#&\\");
    if (!relay || !relay[0] || !repo_ok) return;
    size_t n = strlen(relay);
    while (n > 0 && relay[n - 1] == '/') n--;
    snprintf(out, cap, "%.*s/releases?repo=%s", (int)n, relay, repo);
}

static bool fetch_api(const char* url, const char* pattern, bool beta, UpdateInfo* u, char* err, size_t err_cap);

bool update_fetch_channel(const char* url, const char* pattern, bool beta, UpdateInfo* u, char* err, size_t err_cap) {
    memset(u, 0, sizeof *u);
    if (!url || !url[0]) {
        snprintf(err, err_cap, "atualização automática não configurada");
        return false;
    }
    // the relay (update_relay_url): the Worker asks GitHub with its token and keeps the answer 5 minutes for everyone,
    // so the 60 requests an hour per address of GitHub's API do not count; when it fails, the API and then the feed
    const char* rq_at = strstr(url, "/releases?repo=");
    if (rq_at) {
        HttpRequest rq = { "GET", url, k_json_headers, NULL, 0, NULL, NULL, NULL, 15000 };
        HttpResponse r;
        bool ok = http_request(&rq, &r) && r.status == 200 && update_parse_channel((const char*)r.body, r.len, pattern, beta, u, err, err_cap);
        int status = r.status;
        http_response_free(&r);
        if (ok) return true;
        char repo[256], api[512], page[512];
        snprintf(repo, sizeof repo, "%s", rq_at + strlen("/releases?repo="));
        repo[strcspn(repo, "&#")] = 0;
        tl_log(TL_LOG_WARN, "atualização: o relay não respondeu (%d), consulta direta ao GitHub", status);
        memset(u, 0, sizeof *u);
        update_endpoint_urls(repo, NULL, api, sizeof api, page, sizeof page);
        return fetch_api(api, pattern, beta, u, err, err_cap);
    }
    return fetch_api(url, pattern, beta, u, err, err_cap);
}

static bool fetch_api(const char* url, const char* pattern, bool beta, UpdateInfo* u, char* err, size_t err_cap) {
    HttpRequest rq = { "GET", url, k_json_headers, NULL, 0, NULL, NULL, NULL, 15000 };
    HttpResponse r;
    if (!http_request(&rq, &r)) {
        snprintf(err, err_cap, "%s", r.error);
        return false;
    }
    bool ok = false, limited = false;
    if (r.status == 404) snprintf(err, err_cap, "nenhuma release publicada");
    else if (r.status == 403 || r.status == 429) limited = true;
    else if (r.status != 200) snprintf(err, err_cap, "o servidor respondeu %d", r.status);
    else ok = update_parse_channel((const char*)r.body, r.len, pattern, beta, u, err, err_cap);
    http_response_free(&r);
    char repo[256];
    if (limited && repo_from_api(url, repo, sizeof repo)) { // the API's limit: the public release feed instead
        char feed[512];
        snprintf(feed, sizeof feed, "https://github.com/%s/releases.atom", repo);
        HttpRequest fq = { "GET", feed, NULL, NULL, 0, NULL, NULL, NULL, 15000 };
        HttpResponse f;
        memset(&f, 0, sizeof f);
        if (http_request(&fq, &f) && f.status == 200)
            ok = update_parse_atom((const char*)f.body, f.len, repo, pattern, beta, u, err, err_cap);
        http_response_free(&f);
    }
    if (limited && !ok) snprintf(err, err_cap, "limite de consultas do GitHub (tente mais tarde)");
    return ok;
}

bool update_fetch_latest(const char* url, const char* pattern, UpdateInfo* u, char* err, size_t err_cap) {
    return update_fetch_channel(url, pattern, false, u, err, err_cap);
}

// --- Download, check, unpack -------------------------------------------------------------------------------------------

static bool fetch_text(const char* url, char* out, size_t cap, char* err, size_t err_cap) {
    HttpRequest rq = { "GET", url, NULL, NULL, 0, NULL, NULL, NULL, 15000 };
    HttpResponse r;
    if (!http_request(&rq, &r)) {
        snprintf(err, err_cap, "%s", r.error);
        return false;
    }
    bool ok = r.status == 200;
    if (ok) snprintf(out, cap, "%s", r.body ? (const char*)r.body : "");
    else snprintf(err, err_cap, "o servidor respondeu %d (%s)", r.status, url);
    http_response_free(&r);
    return ok;
}


bool update_download_and_stage(const UpdateInfo* u, const char* pubkey_hex, const char* work_dir, HttpProgress progress,
                               void* user, UpdateStage* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    if (!pubkey_hex || !pubkey_hex[0]) {
        snprintf(err, err_cap, "esta build não tem a chave para conferir os pacotes: baixe pela página da release");
        return false;
    }
    if (!u->asset_url[0]) {
        snprintf(err, err_cap, "a release não tem o pacote do Windows");
        return false;
    }
    if (!u->sig_url[0]) {
        snprintf(err, err_cap, "a release não tem a assinatura do pacote (%s.sig)", u->asset_name);
        return false;
    }
    if (!update_version_safe(u->version)) {
        snprintf(err, err_cap, "versão inválida na release");
        return false;
    }
    char sig[512];
    if (!fetch_text(u->sig_url, sig, sizeof sig, err, err_cap)) return false;
    char dir[1100], zip[1300];
    snprintf(dir, sizeof dir, "%s/%s", work_dir, u->version);
    tl_remove_tree(dir); // an earlier attempt
    if (!tl_make_dirs(dir)) {
        snprintf(err, err_cap, "não foi possível criar %s", dir);
        return false;
    }
    bool plain_name = u->asset_name[0] && !strpbrk(u->asset_name, "/\\:") && !strstr(u->asset_name, "..");
    snprintf(zip, sizeof zip, "%s/%s", dir, plain_name ? u->asset_name : "pacote.zip");
    HttpRequest rq = { "GET", u->asset_url, NULL, NULL, 0, zip, progress, user, 60000 };
    HttpResponse r;
    if (!http_request(&rq, &r)) {
        snprintf(err, err_cap, "%s", r.error);
        return false;
    }
    int status = r.status;
    http_response_free(&r);
    if (status != 200) {
        snprintf(err, err_cap, "o download respondeu %d", status);
        return false;
    }
    if (!update_verify_file(zip, sig, pubkey_hex, err, err_cap)) {
        tl_remove_file(zip);
        return false;
    }
    tl_file_stat(zip, &out->downloaded, NULL, NULL);
    size_t an = strlen(zip);
    if (an > 4 && !strcmp(zip + an - 4, ".apk")) { // Tlender Mobile: the system installs the checked APK as it is
        snprintf(out->stage_dir, sizeof out->stage_dir, "%s", dir);
        snprintf(out->package, sizeof out->package, "%s", zip);
        snprintf(out->version, sizeof out->version, "%s", u->version);
        out->files = 1;
        return true;
    }
    snprintf(out->stage_dir, sizeof out->stage_dir, "%s/files", dir);
    char zerr[300];
    if (!zip_extract(zip, out->stage_dir, true, &out->files, zerr, sizeof zerr)) {
        snprintf(err, err_cap, "não foi possível abrir o pacote: %s", zerr);
        return false;
    }
    tl_remove_file(zip);
    char probe[1200];
    snprintf(probe, sizeof probe, "%s/tlender.exe", out->stage_dir);
    if (!tl_file_stat(probe, NULL, NULL, NULL)) {
        snprintf(err, err_cap, "o pacote não tem o tlender.exe");
        return false;
    }
    snprintf(out->version, sizeof out->version, "%s", u->version);
    return true;
}

// --- Delta: only the changed files -----------------------------------------------------------------------------------

// A path of the file list: relative, '/' between folders, no "..", no drive or backslash.
static bool rel_path_safe(const char* p) {
    if (!p[0] || p[0] == '/' || strpbrk(p, "\\:*?\"<>|")) return false;
    for (const char* s = p; *s; s++) {
        if ((unsigned char)*s < 32) return false;
        if ((s == p || s[-1] == '/') && s[0] == '.' && (s[1] == '.' || s[1] == '/' || !s[1])) return false;
    }
    return true;
}

typedef struct DeltaProgress {
    HttpProgress fn;
    void* user;
    uint64_t base, total;
    bool cancelled;
} DeltaProgress;

static bool delta_progress(void* user, uint64_t done, uint64_t total) {
    DeltaProgress* d = user;
    (void)total;
    if (!d->fn) return true;
    bool go = d->fn(d->user, d->base + done, d->total);
    if (!go) d->cancelled = true;
    return go;
}

static bool write_whole(const char* path, const void* data, size_t n) {
    char dir[1300];
    snprintf(dir, sizeof dir, "%s", path);
    char* slash = strrchr(dir, '/');
    if (slash) {
        *slash = 0;
        tl_make_dirs(dir);
    }
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    bool ok = !n || fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static char* read_whole(const char* path, size_t* n) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = len >= 0 ? malloc((size_t)len + 1) : NULL;
    if (b && fread(b, 1, (size_t)len, f) != (size_t)len) {
        free(b);
        b = NULL;
    }
    fclose(f);
    if (b) b[len] = 0, *n = (size_t)len;
    return b;
}

typedef struct DeltaFile {
    uint8_t sha[TL_SHA256_LEN];
    uint64_t size, zsize;
    const char* url;
    const char* path;
} DeltaFile;

// 1: staged, 0: failed (the whole package is tried), -1: cancelled.
static int stage_delta(const UpdateInfo* u, const char* pubkey_hex, const char* dir, const char* install_dir,
                       HttpProgress progress, void* user, UpdateStage* out, char* err, size_t err_cap) {
    char sig[512], list_path[1300];
    if (!fetch_text(u->files_sig_url, sig, sizeof sig, err, err_cap)) return 0;
    snprintf(list_path, sizeof list_path, "%s/files.txt", dir);
    HttpRequest rq = { "GET", u->files_url, NULL, NULL, 0, list_path, NULL, NULL, 30000 };
    HttpResponse r;
    if (!http_request(&rq, &r)) {
        snprintf(err, err_cap, "%s", r.error);
        return 0;
    }
    int status = r.status;
    http_response_free(&r);
    if (status != 200) {
        snprintf(err, err_cap, "a lista de arquivos respondeu %d", status);
        return 0;
    }
    if (!update_verify_file(list_path, sig, pubkey_hex, err, err_cap)) return 0; // only a list signed by the project
    size_t tn = 0;
    char* text = read_whole(list_path, &tn);
    tl_remove_file(list_path);
    if (!text || strncmp(text, "tlender-files 1", 15) != 0) {
        free(text);
        snprintf(err, err_cap, "lista de arquivos inválida");
        return 0;
    }
    // the entries (pointing into text), and which of them differ from the installation
    size_t cap = 64, n = 0;
    DeltaFile* fl = malloc(sizeof *fl * cap);
    bool bad = !fl;
    for (char* line = strchr(text, '\n'); !bad && line && *++line;) {
        char* next = strchr(line, '\n');
        if (next) *next = 0;
        if (next && next > line && next[-1] == '\r') next[-1] = 0;
        char* f[5];
        int k = 0;
        for (char* p = line; k < 5; k++) {
            f[k] = p;
            char* tab = k < 4 ? strchr(p, '\t') : NULL;
            if (k < 4 && !tab) break;
            if (tab) *tab = 0, p = tab + 1;
        }
        if (line[0] && k != 5) bad = true; // a broken line: never a partial update
        if (k == 5 && line[0]) {
            if (n == cap) {
                DeltaFile* g = realloc(fl, sizeof *fl * (cap *= 2));
                if (!g) {
                    bad = true;
                    break;
                }
                fl = g;
            }
            DeltaFile* d = &fl[n];
            d->size = strtoull(f[1], NULL, 10);
            d->zsize = strtoull(f[2], NULL, 10);
            d->url = f[3];
            d->path = f[4];
            if (tl_hex_decode(f[0], d->sha, TL_SHA256_LEN) != TL_SHA256_LEN || !rel_path_safe(d->path) ||
                strncmp(d->url, "http", 4) != 0)
                bad = true;
            n++;
        }
        line = next;
    }
    if (bad || !n) {
        free(fl);
        free(text);
        snprintf(err, err_cap, "lista de arquivos inválida");
        return 0;
    }
    uint8_t* need = calloc(n, 1);
    uint64_t total = 0;
    int nneed = 0;
    for (size_t i = 0; need && i < n; i++) {
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", install_dir, fl[i].path);
        uint64_t sz = 0;
        uint8_t h[TL_SHA256_LEN];
        bool same = tl_file_stat(p, &sz, NULL, NULL) && sz == fl[i].size && tl_sha256_file(p, h) &&
                    !memcmp(h, fl[i].sha, TL_SHA256_LEN);
        if (!same) need[i] = 1, nneed++, total += fl[i].zsize ? fl[i].zsize : fl[i].size;
    }
    snprintf(out->stage_dir, sizeof out->stage_dir, "%s/files", dir);
    tl_make_dirs(out->stage_dir);
    DeltaProgress dp = { progress, user, 0, total, false };
    int result = need ? 1 : 0;
    for (size_t i = 0; result == 1 && i < n; i++) {
        if (!need[i]) continue;
        HttpRequest fr = { "GET", fl[i].url, NULL, NULL, 0, NULL, delta_progress, &dp, 60000 };
        HttpResponse fresp;
        if (!http_request(&fr, &fresp)) {
            snprintf(err, err_cap, "%s", fresp.error);
            result = dp.cancelled ? -1 : 0;
            break;
        }
        uint64_t want = fl[i].zsize ? fl[i].zsize : fl[i].size;
        uint8_t* body = (uint8_t*)fresp.body;
        uint8_t* data = NULL;
        if (fresp.status != 200 || fresp.len != want) {
            snprintf(err, err_cap, "%s: o download respondeu %d (%zu bytes)", fl[i].path, fresp.status, fresp.len);
            result = 0;
        } else if (fl[i].zsize) {
            data = malloc(fl[i].size ? (size_t)fl[i].size : 1);
            if (!data || !fbx_inflate_raw(body, fresp.len, data, (size_t)fl[i].size)) {
                snprintf(err, err_cap, "%s: não foi possível descomprimir", fl[i].path);
                result = 0;
            }
        }
        if (result == 1) {
            const uint8_t* bytes = fl[i].zsize ? data : body;
            uint8_t h[TL_SHA256_LEN];
            char dst[1400];
            snprintf(dst, sizeof dst, "%s/%s", out->stage_dir, fl[i].path);
            if (!tl_sha256(bytes, (size_t)fl[i].size, h) || memcmp(h, fl[i].sha, TL_SHA256_LEN) != 0) {
                snprintf(err, err_cap, "%s: o arquivo baixado não confere com a lista assinada", fl[i].path);
                result = 0;
            } else if (!write_whole(dst, bytes, (size_t)fl[i].size)) {
                snprintf(err, err_cap, "não foi possível gravar %s", dst);
                result = 0;
            } else {
                out->files++;
                out->downloaded += want;
            }
        }
        free(data);
        http_response_free(&fresp);
        dp.base += want;
        if (dp.cancelled) result = -1;
    }
    (void)nneed;
    free(need);
    free(fl);
    free(text);
    if (result == 1) {
        out->delta = true;
        snprintf(out->version, sizeof out->version, "%s", u->version);
    }
    return result;
}

bool update_download_and_stage_ex(const UpdateInfo* u, const char* pubkey_hex, const char* work_dir,
                                  const char* install_dir, HttpProgress progress, void* user, UpdateStage* out, char* err,
                                  size_t err_cap) {
    memset(out, 0, sizeof *out);
    if (install_dir && install_dir[0] && u->files_url[0] && u->files_sig_url[0] && pubkey_hex && pubkey_hex[0] &&
        update_version_safe(u->version)) {
        char dir[1100];
        snprintf(dir, sizeof dir, "%s/%s", work_dir, u->version);
        tl_remove_tree(dir);
        if (tl_make_dirs(dir)) {
            int d = stage_delta(u, pubkey_hex, dir, install_dir, progress, user, out, err, err_cap);
            if (d == 1) return true;
            if (d < 0) {
                snprintf(err, err_cap, "download cancelado");
                return false;
            }
            tl_log(TL_LOG_WARN, "atualização: só os arquivos mudados não deu (%s); baixando o pacote inteiro", err);
        }
        memset(out, 0, sizeof *out);
    }
    return update_download_and_stage(u, pubkey_hex, work_dir, progress, user, out, err, err_cap);
}

bool update_take_result(const char* work_dir, bool* ok, char* text, size_t cap) {
    char path[1100];
    snprintf(path, sizeof path, "%s/result.txt", work_dir);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    char line[600] = "";
    size_t n = fread(line, 1, sizeof line - 1, f);
    line[n] = 0;
    fclose(f);
    tl_remove_file(path);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    *ok = !strncmp(line, "ok ", 3);
    const char* t = strchr(line, ' ');
    snprintf(text, cap, "%s", t ? t + 1 : line);
    return true;
}

#ifdef _WIN32
bool update_exe_dir(char* out, size_t cap) {
    wchar_t w[1024];
    DWORD n = GetModuleFileNameW(NULL, w, 1024);
    if (!n || n >= 1024) return false;
    wchar_t* s = wcsrchr(w, L'\\');
    if (s) *s = 0;
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0;
}

bool update_work_dir(char* out, size_t cap) {
    wchar_t w[1024];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", w, 1024)) return false;
    char base[1024];
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, base, sizeof base, NULL, NULL) <= 0) return false;
    snprintf(out, cap, "%s\\Tlender\\update", base);
    return tl_make_dirs(out);
}

static bool writable(const char* dir) {
    char probe[1200];
    snprintf(probe, sizeof probe, "%s/.tlender_write_test", dir);
    FILE* f = tl_fopen(probe, "wb");
    if (!f) return false;
    fclose(f);
    tl_remove_file(probe);
    return true;
}

bool update_launch_installer(const char* work_dir, const UpdateStage* st, const char* install_dir, const char* exe_name,
                             char* err, size_t err_cap) {
    // The installer: the new one from the package when it has it, else the installed one; run from a copy
    char src[1200], dst[1200];
    snprintf(src, sizeof src, "%s/tlender_updater.exe", st->stage_dir);
    if (!tl_file_stat(src, NULL, NULL, NULL)) snprintf(src, sizeof src, "%s/tlender_updater.exe", install_dir);
    snprintf(dst, sizeof dst, "%s/tlender_updater_run.exe", work_dir);
    wchar_t wsrc[1200], wdst[1200];
    MultiByteToWideChar(CP_UTF8, 0, src, -1, wsrc, 1200);
    MultiByteToWideChar(CP_UTF8, 0, dst, -1, wdst, 1200);
    if (!CopyFileW(wsrc, wdst, FALSE)) {
        snprintf(err, err_cap, "não foi possível preparar o instalador (%s)", src);
        return false;
    }
    char args[4000];
    snprintf(args, sizeof args, "--install %lu \"%s\" \"%s\" \"%s\" \"%s\" \"%s\"", (unsigned long)GetCurrentProcessId(),
             st->stage_dir, install_dir, exe_name, work_dir, st->version);
    wchar_t wargs[4000];
    MultiByteToWideChar(CP_UTF8, 0, args, -1, wargs, 4000);
    SHELLEXECUTEINFOW sei;
    memset(&sei, 0, sizeof sei);
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOASYNC;
    sei.lpVerb = writable(install_dir) ? L"open" : L"runas"; // Program Files: the administrator's permission
    sei.lpFile = wdst;
    sei.lpParameters = wargs;
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        snprintf(err, err_cap, GetLastError() == ERROR_CANCELLED ? "permissão de administrador negada"
                                                                  : "não foi possível iniciar o instalador");
        return false;
    }
    return true;
}
#elif defined(__ANDROID__)
#include "tl_android.h"
// Tlender Mobile: the "executable's folder" is the app's files folder (data/ is extracted there from the APK)
bool update_exe_dir(char* out, size_t cap) {
    snprintf(out, cap, "%s", tl_android_files_dir());
    return out[0] != 0;
}
bool update_work_dir(char* out, size_t cap) {
    snprintf(out, cap, "%s/atualizacao", tl_android_cache_dir());
    return out[0] != 0;
}
// the checked APK goes to the system's package installer (TlenderActivity.installApk; it asks for the "install unknown
// apps" permission first when the app doesn't have it)
bool update_launch_installer(const char* w, const UpdateStage* st, const char* i, const char* e, char* err, size_t cap) {
    (void)w; (void)i; (void)e;
    if (!st->package[0] || !tl_file_stat(st->package, NULL, NULL, NULL)) {
        snprintf(err, cap, "a atualização baixada não está mais aqui: baixe de novo");
        return false;
    }
    tl_android_install_apk(st->package);
    return true;
}
#else
bool update_exe_dir(char* out, size_t cap) { (void)cap; out[0] = 0; return false; }
bool update_work_dir(char* out, size_t cap) { (void)cap; out[0] = 0; return false; }
bool update_launch_installer(const char* w, const UpdateStage* st, const char* i, const char* e, char* err, size_t cap) {
    (void)w; (void)st; (void)i; (void)e;
    snprintf(err, cap, "só no Windows");
    return false;
}
#endif

#ifdef _WIN32
void update_open_url(const char* url) {
    if (!url || !url[0]) return;
    int n = MultiByteToWideChar(CP_UTF8, 0, url, -1, NULL, 0);
    wchar_t* w = n > 0 ? malloc(sizeof(wchar_t) * (size_t)n) : NULL;
    if (!w) return;
    MultiByteToWideChar(CP_UTF8, 0, url, -1, w, n);
    ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    free(w);
}
#elif defined(__ANDROID__)
// the browser (or the GitHub app) through an ACTION_VIEW intent (TlenderActivity.openUrl)
void update_open_url(const char* url) {
    JNIEnv* env = tl_android_env();
    if (!url || !url[0] || !env) return;
    jstring s = (*env)->NewStringUTF(env, url);
    tl_android_call_void("openUrl", "(Ljava/lang/String;)V", s);
    (*env)->DeleteLocalRef(env, s);
}
#else
void update_open_url(const char* url) { (void)url; }
#endif
