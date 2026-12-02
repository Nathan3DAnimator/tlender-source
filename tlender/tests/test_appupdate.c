// The program's own services (session P1, wave 0.08): versions, the release notes, the app state, the icon and splash
// files, SHA-256 / ECDSA, zip packages, the updater against a local server (check, download, signature, staging,
// installing with rollback, tlender_updater.exe) and the report uploads (privacy, the outbox, relay and GitHub
// requests, the browser link). No network: the server runs on 127.0.0.1 (test_http_server.c). Included by test_core.c.
//   tlender_tests appupdate               these tests
//   tlender_tests branding <folder> [--placeholder]   writes icon.ico from icon.png (and the placeholder art first)
#include "appstate.h"
#include "branding.h"
#include "endpoints.h"
#include "net_http.h"
#include "release_notes.h"
#include "report_upload.h"
#include "tl_crypto.h"
#include "updater.h"
#include "zip_read.h"
#include "io_fbx_internal.h" // fbx_deflate (the delta test's compressed file)

// tests/test_http_server.c
int test_http_start(void);
void test_http_stop(void);
void test_http_route(const char* path, int status, const void* body, size_t len);
void test_http_redirect(const char* path, const char* to);
void test_http_handler(const char* path, int (*fn)(const char*, const char*, size_t, char*, size_t));
int test_http_hits(const char* path);
char* test_http_last(const char* path, size_t* len, char* headers, size_t hcap);
void* test_lock_file(const char* path);
void test_unlock_file(void* h);
int test_run_exe(const char* exe, const char* args, int timeout_ms);
// tests/test_crash_proc.c
bool test_run_self(const char* args, int timeout_ms, uint32_t* exit_code);
bool test_temp_folder(const char* name, char* out, size_t cap);
void test_remove_tree(const char* dir);

static char* au_read(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* s = malloc((size_t)n + 1);
    if (s) {
        size_t got = fread(s, 1, (size_t)n, f);
        s[got] = 0;
        if (len) *len = got;
    }
    fclose(f);
    return s;
}

static bool au_write(const char* path, const void* data, size_t n) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static void test_au_versions(void) {
    printf("app: versões\n");
    CHECK(tl_version_compare("0.08", "0.09") < 0 && tl_version_compare("0.10", "0.09") > 0, "0.08 < 0.09 < 0.10");
    CHECK(tl_version_compare("v0.09", "Tlender 0.09") == 0, "v e Tlender ignorados");
    CHECK(tl_version_compare("0.09_b", "0.09") < 0 && tl_version_compare("0.09_b", "0.08") > 0, "beta antes da release");
    CHECK(tl_version_compare("0.08.1", "0.08") > 0 && tl_version_compare("1.0", "0.99") > 0, "0.08.1 e 1.0");
    CHECK(tl_version_is_beta("0.09_b") && tl_version_is_beta("v0.09_B") && !tl_version_is_beta("0.09"), "beta pelo _b");
    char c[48];
    tl_version_clean(" v0.12 ", c, sizeof c);
    CHECK(!strcmp(c, "0.12"), "limpa a tag: %s", c);
    CHECK(update_wildcard("Tlender-*-win64.zip", "Tlender-0.09-win64.zip") && !update_wildcard("Tlender-*-win64.zip", "a.zip"),
          "padrão do asset");
}

static void test_au_crypto(void) {
    printf("app: SHA-256 e ECDSA P-256\n");
    uint8_t h[32];
    char hex[200];
    CHECK(tl_sha256("abc", 3, h), "sha256");
    tl_hex_encode(h, 32, hex);
    CHECK(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "sha256(abc) = %s", hex);
    // the SHA-256 in C (Tlender Mobile's) equals the CNG's for every length around the blocks and in pieces
    {
        static uint8_t data[3 * 1024 * 1024 + 77];
        uint32_t sd = 7;
        for (size_t i = 0; i < sizeof data; i++) sd = sd * 1664525u + 1013904223u, data[i] = (uint8_t)(sd >> 24);
        int bad = 0;
        uint8_t a[32], b[32];
        for (size_t n = 0; n <= 300; n++) {
            tl_sha256_soft(data, n, a);
            if (!tl_sha256(data, n, b) || memcmp(a, b, 32)) bad++;
        }
        TlSha256 c;
        tl_sha256_begin(&c);
        for (size_t at = 0, step = 1; at < sizeof data; at += step, step = step * 3 + 1) {
            size_t k = at + step > sizeof data ? sizeof data - at : step;
            tl_sha256_add(&c, data + at, k);
        }
        tl_sha256_end(&c, a);
        if (!tl_sha256(data, sizeof data, b) || memcmp(a, b, 32)) bad++;
        CHECK(bad == 0, "SHA-256 em C igual ao da CNG (0..300 bytes e 3 MB em pedaços): %d diferentes", bad);
    }
    uint8_t pub[64], priv[96], sig[64];
    CHECK(tl_p256_keygen(pub, priv), "par de chaves");
    CHECK(tl_p256_sign(priv, h, sig) && tl_p256_verify(pub, h, sig), "assina e confere");
    uint8_t h2[32];
    memcpy(h2, h, 32);
    h2[5] ^= 1;
    CHECK(!tl_p256_verify(pub, h2, sig), "outro hash não confere");
    sig[10] ^= 0x40;
    CHECK(!tl_p256_verify(pub, h, sig), "assinatura alterada não confere");
    uint8_t back[32];
    CHECK(tl_hex_decode("BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD  Tlender-0.09-win64.zip", back,
                        32) == 32 && !memcmp(back, h, 32),
          "hex com o nome do arquivo depois (sha256sum)");
    CHECK(tl_hex_decode("abc", back, 32) < 0, "hex curto recusado");
}

static void test_au_zip(const char* tmp) {
    printf("app: pacotes zip\n");
    char zip[1200], out[1200], path[1300];
    snprintf(zip, sizeof zip, "%s/pacote.zip", tmp);
    static uint8_t big[200000];
    for (int i = 0; i < (int)sizeof big; i++) big[i] = (uint8_t)(i * 7 % 13 + (i / 1000));
    const char* names[] = { "Tlender-9.99-win64/", "Tlender-9.99-win64/tlender.exe", "Tlender-9.99-win64/data/notas/pt.md" };
    const uint8_t* data[] = { (const uint8_t*)"", big, (const uint8_t*)"# Tlender 9.99\nOlá\n" };
    size_t sizes[] = { 0, sizeof big, strlen("# Tlender 9.99\nOlá\n") };
    for (int pass = 0; pass < 2; pass++) {
        CHECK(zip_write(zip, names, data, sizes, 3, pass == 1), "zip %s gravado", pass ? "comprimido" : "armazenado");
        snprintf(out, sizeof out, "%s/x%d", tmp, pass);
        int files = 0;
        char err[300] = "";
        CHECK(zip_extract(zip, out, true, &files, err, sizeof err) && files == 2, "extrai sem a pasta de cima (%d, %s)", files, err);
        snprintf(path, sizeof path, "%s/tlender.exe", out);
        size_t n = 0;
        char* got = au_read(path, &n);
        CHECK(got && n == sizeof big && !memcmp(got, big, n), "conteúdo igual");
        free(got);
        snprintf(path, sizeof path, "%s/data/notas/pt.md", out);
        got = au_read(path, NULL);
        CHECK(got && !strcmp(got, (const char*)data[2]), "subpasta com acento");
        free(got);
    }
    // damaged: a byte of the deflated data changed
    size_t zn = 0;
    char* z = au_read(zip, &zn);
    if (z) {
        z[30 + strlen(names[1]) + 2000 + 60] ^= 0x55;
        z[30 + strlen(names[1]) + 50] ^= 0x10;
        au_write(zip, z, zn);
        free(z);
    }
    char err[300] = "";
    snprintf(out, sizeof out, "%s/dano", tmp);
    CHECK(!zip_extract(zip, out, true, NULL, err, sizeof err), "dados danificados recusados (%s)", err);
    // outside the folder
    const char* evil[] = { "../fora.txt" };
    const uint8_t* ed[] = { (const uint8_t*)"x" };
    size_t es[] = { 1 };
    zip_write(zip, evil, ed, es, 1, false);
    CHECK(!zip_extract(zip, out, false, NULL, err, sizeof err) && strstr(err, "inseguro"), "\"..\" recusado (%s)", err);
    CHECK(!zip_extract("nao_existe.zip", out, false, NULL, err, sizeof err), "zip que não existe");
    // the format PowerShell's Compress-Archive writes (make_dist.ps1): backslashes, deflate
    char src[1100];
    snprintf(src, sizeof src, "%s/tests/data/update/ps_archive.zip", TLENDER_SOURCE_DIR);
    snprintf(out, sizeof out, "%s/ps", tmp);
    int files = 0;
    CHECK(zip_extract(src, out, true, &files, err, sizeof err) && files == 3, "zip do Compress-Archive (%d, %s)", files, err);
    snprintf(path, sizeof path, "%s/data/sub/a.txt", out);
    char* a = au_read(path, NULL);
    CHECK(a && !strncmp(a, "abc", 3), "arquivo da subpasta do Compress-Archive");
    free(a);
    // a file of the delta update as make_dist.ps1 compresses it (.NET DeflateStream, raw deflate)
    snprintf(src, sizeof src, "%s/tests/data/update/ps_deflate.z", TLENDER_SOURCE_DIR);
    size_t pzn = 0;
    char* zb = au_read(src, &pzn);
    uint8_t* plain = malloc(8600);
    uint8_t h[32];
    char hh[80] = "";
    bool inf = zb && plain && fbx_inflate_raw((const uint8_t*)zb, pzn, plain, 8600) && tl_sha256(plain, 8600, h);
    if (inf) tl_hex_encode(h, 32, hh);
    CHECK(inf && !strcmp(hh, "716bb246eadf644cb17d3dbfb2c345e537c6c5d37ad0e67c3897e9cd17eb885b"),
          "arquivo comprimido pelo DeflateStream do PowerShell descomprime igual (%s)", hh);
    free(zb);
    free(plain);
}

static void test_au_release_json(void) {
    printf("app: release do GitHub\n");
    const char* json =
        "{\"tag_name\":\"v0.09\",\"name\":\"Tlender 0.09\",\"draft\":false,\"prerelease\":false,"
        "\"html_url\":\"https://github.com/o/r/releases/tag/v0.09\",\"body\":\"Novidades\\n- **Tudo**\","
        "\"assets\":[{\"name\":\"Tlender-0.09-win64.zip.sig\",\"browser_download_url\":\"http://x/sig\",\"size\":128},"
        "{\"name\":\"outro.zip\",\"browser_download_url\":\"http://x/outro\",\"size\":5},"
        "{\"name\":\"Tlender-0.09-win64.zip\",\"browser_download_url\":\"http://x/zip\",\"size\":123456},"
        "{\"name\":\"Tlender-0.09-win64.zip.sha256\",\"browser_download_url\":\"http://x/sha\",\"size\":90}]}";
    UpdateInfo u;
    char err[200] = "";
    CHECK(update_parse_release(json, strlen(json), "Tlender-*-win64.zip", &u, err, sizeof err), "lida (%s)", err);
    CHECK(!strcmp(u.version, "0.09") && !strcmp(u.asset_url, "http://x/zip") && u.asset_size == 123456, "versão e pacote");
    CHECK(!strcmp(u.sig_url, "http://x/sig") && !strcmp(u.sha_url, "http://x/sha"), "assinatura e hash");
    CHECK(u.notes && strstr(u.notes, "**Tudo**"), "texto da release");
    CHECK(update_is_offer(&u, "0.08") && !update_is_offer(&u, "0.09") && !update_is_offer(&u, "0.10"), "oferecida só se nova");
    CHECK(update_is_offer(&u, "0.09_b"), "a beta 0.09_b recebe a release 0.09");
    u.prerelease = true;
    CHECK(!update_is_offer(&u, "0.08"), "pre-release nunca");
    u.prerelease = false;
    snprintf(u.version, sizeof u.version, "0.10_b");
    CHECK(!update_is_offer(&u, "0.08"), "beta nunca");
    update_info_free(&u);
    CHECK(!update_parse_release("[1,2]", 5, "*", &u, err, sizeof err), "resposta inesperada recusada");
    const char* evil = "{\"tag_name\":\"v0.09/../../../Windows\",\"assets\":[]}";
    CHECK(!update_parse_release(evil, strlen(evil), "*", &u, err, sizeof err), "tag com caminho recusada (%s)", err);
    // The channels ("Use Tlender Beta Version"): GitHub's list, newest first, with a beta ahead of the release
    printf("app: canais Release e Beta\n");
#define REL(tag, pre, draft)                                                                                          \
    "{\"tag_name\":\"" tag "\",\"draft\":" draft ",\"prerelease\":" pre ",\"html_url\":\"https://x/" tag "\","       \
    "\"assets\":[{\"name\":\"Tlender-" tag "-win64.zip\",\"browser_download_url\":\"http://x/" tag "\",\"size\":1}]}"
    const char* list = "[" REL("v0.19_b", "true", "true") "," REL("v0.18_b", "true", "false") "," REL("v0.17", "false", "false")
                       "," REL("v0.17_b", "true", "false") "," REL("v0.16", "false", "false") "]";
#undef REL
    CHECK(update_parse_channel(list, strlen(list), "Tlender-*-win64.zip", true, &u, err, sizeof err) &&
              !strcmp(u.version, "0.18_b") && update_is_beta(&u),
          "canal Beta: a beta mais nova (o rascunho não): %s", u.version);
    CHECK(update_is_offer_channel(&u, "0.17", true) && update_is_offer_channel(&u, "0.17_b", true) &&
              !update_is_offer_channel(&u, "0.18_b", true) && !update_is_offer_channel(&u, "0.19", true),
          "a beta só quando é mais nova que a versão em uso");
    CHECK(!update_is_offer_channel(&u, "0.17", false), "canal Release nunca oferece a beta");
    update_info_free(&u);
    CHECK(update_parse_channel(list, strlen(list), "Tlender-*-win64.zip", false, &u, err, sizeof err) &&
              !strcmp(u.version, "0.17") && !update_is_beta(&u),
          "canal Release: a release mais nova: %s", u.version);
    CHECK(update_is_offer_channel(&u, "0.16", false) && update_is_offer_channel(&u, "0.17_b", false) &&
              !update_is_offer_channel(&u, "0.17", false),
          "release nova oferecida");
    CHECK(update_is_offer_channel(&u, "0.18_b", false) && update_is_return(&u, "0.18_b") && !update_is_return(&u, "0.16"),
          "desmarcou a Beta numa 0.18_b: volta para a release 0.17");
    CHECK(!update_is_offer_channel(&u, "0.18_b", true), "com a Beta marcada não volta");
    update_info_free(&u);
    const char* only_betas = "[{\"tag_name\":\"v0.20_b\",\"prerelease\":true,\"assets\":[]}]";
    CHECK(!update_parse_channel(only_betas, strlen(only_betas), "*", false, &u, err, sizeof err), "só betas: o canal Release não acha (%s)", err);
    CHECK(!update_parse_channel("[]", 2, "*", true, &u, err, sizeof err), "lista vazia: nenhuma");
    // the public release feed (the API's limit): the newest of the channel, the files by name
    const char* atom =
        "<?xml version=\"1.0\"?><feed><title>Release notes</title>"
        "<entry><id>x/v0.32_b</id><link rel=\"alternate\" type=\"text/html\" href=\"https://github.com/o/r/releases/tag/v0.32_b\"/>"
        "<title>Tlender 0.32_b (Beta)</title><content type=\"html\">&lt;p&gt;x&lt;/p&gt;</content></entry>"
        "<entry><id>x/v0.31</id><link rel=\"alternate\" type=\"text/html\" href=\"https://github.com/o/r/releases/tag/v0.31\"/>"
        "<title>Tlender 0.31</title></entry>"
        "<entry><id>x/bad</id><link href=\"https://github.com/o/r/releases/tag/..%2F\"/><title>bad</title></entry></feed>";
    bool fa = update_parse_atom(atom, strlen(atom), "o/r", "Tlender-*-win64.zip", true, &u, err, sizeof err);
    CHECK(fa && strcmp(u.version, "0.32_b") == 0 && update_is_beta(&u) &&
              strcmp(u.asset_url, "https://github.com/o/r/releases/download/v0.32_b/Tlender-0.32_b-win64.zip") == 0 &&
              strcmp(u.sig_url, "https://github.com/o/r/releases/download/v0.32_b/Tlender-0.32_b-win64.zip.sig") == 0 &&
              strcmp(u.files_url, "https://github.com/o/r/releases/download/v0.32_b/Tlender-0.32_b-win64.files.txt") == 0 &&
              strcmp(u.files_sig_url, "https://github.com/o/r/releases/download/v0.32_b/Tlender-0.32_b-win64.files.txt.sig") == 0 &&
              update_is_offer_channel(&u, "0.31_b", true),
          "feed: a beta 0.32_b com os arquivos pelo nome (%s; %s)", err, u.asset_url);
    update_info_free(&u);
    fa = update_parse_atom(atom, strlen(atom), "o/r", "Tlender-*-win64.zip", false, &u, err, sizeof err);
    CHECK(fa && strcmp(u.version, "0.31") == 0 && !update_is_beta(&u), "feed: o canal Release acha a 0.31 (%s)", u.version);
    update_info_free(&u);
    fa = update_parse_atom(atom, strlen(atom), "o/r", "Tlender-Mobile-*-arm64.apk", true, &u, err, sizeof err);
    CHECK(fa && strcmp(u.asset_name, "Tlender-Mobile-0.32_b-arm64.apk") == 0 && !u.files_url[0], "feed: o APK do celular, sem lista de arquivos");
    update_info_free(&u);
    CHECK(!update_parse_atom("<feed></feed>", 13, "o/r", "*", true, &u, err, sizeof err), "feed vazio: nenhuma");
    // TLENDER_UPDATE_LIVE=<owner/name>: the real channel query against GitHub (API, or the feed when it is limited)
    const char* live = getenv("TLENDER_UPDATE_LIVE");
    if (live && live[0]) {
        char api[512], page[512];
        update_endpoint_urls(live, NULL, api, sizeof api, page, sizeof page);
        bool got = update_fetch_channel(api, "Tlender-*-win64.zip", true, &u, err, sizeof err);
        printf("  consulta real (%s): %s %s, pacote %s, lista %s\n", live, got ? "achou" : "falhou:", got ? u.version : err,
               got ? u.asset_url : "-", got && u.files_url[0] ? "sim" : "não");
        CHECK(got, "consulta real do canal Beta em %s: %s", live, err);
        update_info_free(&u);
        // TLENDER_UPDATE_RELAY=<relay>: the same through the published relay (its /releases route)
        const char* rel = getenv("TLENDER_UPDATE_RELAY");
        if (rel && rel[0]) {
            update_relay_url(rel, live, api, sizeof api);
            double t0 = tl_time_seconds();
            got = update_fetch_channel(api, "Tlender-*-win64.zip", true, &u, err, sizeof err);
            printf("  consulta pelo relay (%s): %s %s em %.2f s\n", api, got ? "achou" : "falhou:", got ? u.version : err, tl_time_seconds() - t0);
            CHECK(got, "consulta real pelo relay: %s", err);
            update_info_free(&u);
        }
    }
    CHECK(update_version_safe("0.09") && update_version_safe("0.10_b") && !update_version_safe("..") &&
              !update_version_safe("0.09\\x") && !update_version_safe("") && !update_version_safe("C:"),
          "versões que podem nomear pastas");
}

static void test_au_endpoints(void) {
    printf("app: endpoints.ini\n");
    const char* ini = "\xEF\xBB\xBF; comentário\n[github]\nowner = fulano\nrepo=tlender \n\n[Update]\n"
                      "latest_url = https://api.github.com/repos/{owner}/{repo}/releases/latest\r\n# outro\n[bugs]\nmode = relay\n";
    char v[300];
    CHECK(ini_lookup(ini, "github", "repo", v, sizeof v) && !strcmp(v, "tlender"), "valor sem espaços: [%s]", v);
    CHECK(!ini_lookup(ini, "github", "token", v, sizeof v) && !v[0], "chave que falta");
    endpoints_reload(ini);
    CHECK(!strcmp(endpoints_get("update", "latest_url"), "https://api.github.com/repos/fulano/tlender/releases/latest"),
          "{owner}/{repo}: %s", endpoints_get("update", "latest_url"));
    UploadTarget t;
    upload_target_load(&t);
    CHECK(!upload_target_enabled(&t), "sem report_url: nada sai do computador");
    endpoints_reload("[reports]\nreport_url = https://relay.example/\napp_key = abc\n");
    upload_target_load(&t);
    CHECK(!strcmp(t.url, "https://relay.example/report") && !strcmp(t.key, "abc"), "relay: %s", t.url);
    char api[300], page[300];
    update_endpoint_urls("dono/releases", "", api, sizeof api, page, sizeof page);
    // 100, GitHub's page maximum: its list is not in publication order, and with 30 a new release could stay out of it
    CHECK(!strcmp(api, "https://api.github.com/repos/dono/releases/releases?per_page=100") &&
              !strcmp(page, "https://github.com/dono/releases/releases"),
          "releases_repo: %s", api);
    update_endpoint_urls("dono/releases", "http://127.0.0.1:1/x", api, sizeof api, page, sizeof page);
    CHECK(!strcmp(api, "http://127.0.0.1:1/x"), "latest_url troca a API");
    update_endpoint_urls("", "", api, sizeof api, page, sizeof page);
    CHECK(!api[0] && !page[0], "sem repositório: sem atualização");
    // the relay (the Worker's /releases, cached, with its token): GitHub's 60 requests an hour per address do not count
    char rl[300];
    update_relay_url("https://relay.example/", "dono/releases", rl, sizeof rl);
    CHECK(!strcmp(rl, "https://relay.example/releases?repo=dono/releases"), "relay das releases: %s", rl);
    update_relay_url("", "dono/releases", rl, sizeof rl);
    CHECK(!rl[0], "sem releases_relay: direto na API");
    update_relay_url("https://relay.example", "dono/a&b", rl, sizeof rl);
    CHECK(!rl[0], "repositório com & recusado no relay");
    endpoints_reload(NULL); // the embedded file: the relay and the releases repository of the project
    upload_target_load(&t);
    if (endpoints_get("reports", "report_url")[0]) { // the project's build: releases and reports through its relay
        CHECK(strstr(endpoints_get("update", "releases_relay"), "workers.dev") != NULL, "o arquivo embutido consulta as releases pelo relay");
        CHECK(upload_target_enabled(&t) && strstr(t.url, "/report") && t.key[0], "embutido: o relay do projeto (%s)", t.url);
    } else { // the public source (tools/export_public.ps1): no relay, nothing is sent
        CHECK(!upload_target_enabled(&t) && !endpoints_get("update", "releases_relay")[0], "código público: sem relay, nenhum envio");
    }
    CHECK(endpoints_get("update", "releases_repo")[0] != 0, "embutido: o repositório das releases");
    CHECK(!strcmp(endpoints_get("update", "asset"), "Tlender-*-win64.zip"), "padrão do pacote embutido");
}

static void test_au_server_update(const char* tmp) {
    printf("app: atualizador contra um servidor local\n");
    int port = test_http_start();
    CHECK(port > 0, "servidor local na porta %d", port);
    if (port <= 0) return;
    char base[64], url[300], err[300] = "";
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    // the package: tlender.exe + a data file, signed with a key of this test
    static uint8_t exe_bytes[300000];
    for (int i = 0; i < (int)sizeof exe_bytes; i++) exe_bytes[i] = (uint8_t)(i * 31 >> 3);
    const char* names[] = { "Tlender-9.99-win64/tlender.exe", "Tlender-9.99-win64/data/branding/splash.png",
                            "Tlender-9.99-win64/novo.txt" };
    const uint8_t* data[] = { exe_bytes, (const uint8_t*)"PNG?", (const uint8_t*)"arquivo novo" };
    size_t sizes[] = { sizeof exe_bytes, 4, 12 };
    char zip[1200];
    snprintf(zip, sizeof zip, "%s/srv.zip", tmp);
    zip_write(zip, names, data, sizes, 3, true);
    size_t zn = 0;
    char* zbytes = au_read(zip, &zn);
    uint8_t pub[64], priv[96], hash[32], sig[64];
    tl_p256_keygen(pub, priv);
    tl_sha256(zbytes, zn, hash);
    tl_p256_sign(priv, hash, sig);
    char sighex[200], pubhex[200];
    tl_hex_encode(sig, 64, sighex);
    tl_hex_encode(pub, 64, pubhex);
    test_http_route("/files/Tlender-9.99-win64.zip", 200, zbytes, zn);
    test_http_redirect("/download/Tlender-9.99-win64.zip", "/files/Tlender-9.99-win64.zip"); // GitHub redirects too
    test_http_route("/download/Tlender-9.99-win64.zip.sig", 200, sighex, strlen(sighex));
    char json[2000];
    snprintf(json, sizeof json,
             "{\"tag_name\":\"v9.99\",\"name\":\"Tlender 9.99\",\"draft\":false,\"prerelease\":false,\"html_url\":\"%s/page\","
             "\"body\":\"novidades\",\"assets\":[{\"name\":\"Tlender-9.99-win64.zip\",\"size\":%zu,\"browser_download_url\":"
             "\"%s/download/Tlender-9.99-win64.zip\"},{\"name\":\"Tlender-9.99-win64.zip.sig\",\"size\":128,"
             "\"browser_download_url\":\"%s/download/Tlender-9.99-win64.zip.sig\"}]}",
             base, zn, base, base);
    test_http_route("/repos/o/r/releases/latest", 200, json, strlen(json));
    snprintf(url, sizeof url, "%s/repos/o/r/releases/latest", base);
    UpdateInfo u;
    CHECK(update_fetch_latest(url, "Tlender-*-win64.zip", &u, err, sizeof err), "consulta a última release (%s)", err);
    CHECK(update_is_offer(&u, "0.08") && !strcmp(u.version, "9.99"), "9.99 oferecida a 0.08");
    // the same release through the relay's route (/releases?repo=o/r): the answer is GitHub's, read the same way
    test_http_route("/releases?repo=o/r", 200, json, strlen(json));
    char rurl[300];
    update_relay_url(base, "o/r", rurl, sizeof rurl);
    UpdateInfo ur;
    CHECK(update_fetch_channel(rurl, "Tlender-*-win64.zip", false, &ur, err, sizeof err) && !strcmp(ur.version, "9.99"),
          "consulta pelo relay acha a 9.99 (%s)", err);
    update_info_free(&ur);
    char work[1200];
    snprintf(work, sizeof work, "%s/work", tmp);
    UpdateStage st;
    CHECK(!update_download_and_stage(&u, "", work, NULL, NULL, &st, err, sizeof err), "sem chave pública não instala (%s)", err);
    // a wrong key: refused, nothing staged
    uint8_t pub2[64], priv2[96];
    tl_p256_keygen(pub2, priv2);
    char pub2hex[200];
    tl_hex_encode(pub2, 64, pub2hex);
    CHECK(!update_download_and_stage(&u, pub2hex, work, NULL, NULL, &st, err, sizeof err) && strstr(err, "assinatura"),
          "chave errada recusa o pacote (%s)", err);
    // the right one
    static uint64_t last_done;
    last_done = 0;
    CHECK(update_download_and_stage(&u, pubhex, work, NULL, NULL, &st, err, sizeof err), "baixa, confere e prepara (%s)", err);
    CHECK(st.files == 3 && !strcmp(st.version, "9.99"), "3 arquivos preparados (%d)", st.files);
    char path[1400];
    snprintf(path, sizeof path, "%s/tlender.exe", st.stage_dir);
    size_t n = 0;
    char* got = au_read(path, &n);
    CHECK(got && n == sizeof exe_bytes && !memcmp(got, exe_bytes, n), "tlender.exe preparado igual ao publicado");
    free(got);
    // a package changed on the server after it was signed
    zbytes[100] ^= 0x7f;
    test_http_route("/files/Tlender-9.99-win64.zip", 200, zbytes, zn);
    UpdateStage st2;
    CHECK(!update_download_and_stage(&u, pubhex, work, NULL, NULL, &st2, err, sizeof err), "pacote alterado recusado (%s)", err);
    // the server back to the signed package, staged again (the refused attempt removed the earlier staging)
    zbytes[100] ^= 0x7f;
    test_http_route("/files/Tlender-9.99-win64.zip", 200, zbytes, zn);
    CHECK(update_download_and_stage(&u, pubhex, work, NULL, NULL, &st, err, sizeof err), "preparado de novo (%s)", err);
    // errors of the API
    test_http_route("/repos/o/r/releases/latest", 404, "{}", 2);
    UpdateInfo u2;
    CHECK(!update_fetch_latest(url, "*", &u2, err, sizeof err) && strstr(err, "nenhuma release"), "404: %s", err);
    test_http_route("/repos/o/r/releases/latest", 403, "{}", 2);
    CHECK(!update_fetch_latest(url, "*", &u2, err, sizeof err) && strstr(err, "limite"), "403: %s", err);
    snprintf(url, sizeof url, "http://127.0.0.1:1/nada");
    CHECK(!update_fetch_latest(url, "*", &u2, err, sizeof err), "servidor fora do ar: %s", err);

    // Delta: only the changed and new files (the signed list), the unchanged one never downloaded
    printf("app: atualização só dos arquivos mudados\n");
    {
        char dinst[1200], line[1600], list[6000];
        snprintf(dinst, sizeof dinst, "%s/delta_inst", tmp);
        tl_remove_tree(dinst);
        tl_make_dirs(dinst);
        snprintf(path, sizeof path, "%s/tlender.exe", dinst);
        au_write(path, "velho", 5); // changed
        snprintf(path, sizeof path, "%s/data/branding", dinst);
        tl_make_dirs(path);
        snprintf(path, sizeof path, "%s/data/branding/splash.png", dinst);
        au_write(path, "PNG?", 4); // the same: not downloaded
        // novo.txt is missing: new
        size_t zl = 0;
        uint8_t* z = fbx_deflate(exe_bytes, sizeof exe_bytes, &zl); // the exe compressed (raw deflate, as make_dist)
        test_http_route("/f/exe.z", 200, z + 2, zl - 6);
        test_http_route("/f/splash", 200, "PNG?", 4);
        test_http_route("/f/novo", 200, "arquivo novo", 12);
        snprintf(list, sizeof list, "tlender-files 1\n");
        const char* rel[3] = { "tlender.exe", "data/branding/splash.png", "novo.txt" };
        const char* ru[3] = { "/f/exe.z", "/f/splash", "/f/novo" };
        for (int i = 0; i < 3; i++) {
            uint8_t h[32];
            char hh[80];
            tl_sha256(data[i], sizes[i], h);
            tl_hex_encode(h, 32, hh);
            snprintf(line, sizeof line, "%s\t%zu\t%zu\t%s%s\t%s\n", hh, sizes[i], i == 0 ? zl - 6 : (size_t)0, base, ru[i], rel[i]);
            strncat(list, line, sizeof list - strlen(list) - 1);
        }
        uint8_t lh[32], ls[64];
        char lsig[200];
        tl_sha256(list, strlen(list), lh);
        tl_p256_sign(priv, lh, ls);
        tl_hex_encode(ls, 64, lsig);
        test_http_route("/download/files.txt", 200, list, strlen(list));
        test_http_route("/download/files.txt.sig", 200, lsig, strlen(lsig));
        UpdateInfo ud = u;
        ud.notes = NULL;
        snprintf(ud.files_url, sizeof ud.files_url, "%s/download/files.txt", base);
        snprintf(ud.files_sig_url, sizeof ud.files_sig_url, "%s/download/files.txt.sig", base);
        int splash_hits = test_http_hits("/f/splash"), zip_hits = test_http_hits("/files/Tlender-9.99-win64.zip");
        UpdateStage sd;
        CHECK(update_download_and_stage_ex(&ud, pubhex, work, dinst, NULL, NULL, &sd, err, sizeof err) && sd.delta,
              "delta preparado (%s)", err);
        CHECK(sd.files == 2 && test_http_hits("/f/splash") == splash_hits &&
                  test_http_hits("/files/Tlender-9.99-win64.zip") == zip_hits,
              "só o exe mudado e o arquivo novo baixados, nem o igual nem o pacote (%d)", sd.files);
        snprintf(path, sizeof path, "%s/tlender.exe", sd.stage_dir);
        size_t gn = 0;
        char* g = au_read(path, &gn);
        CHECK(g && gn == sizeof exe_bytes && !memcmp(g, exe_bytes, gn), "exe descomprimido igual ao publicado");
        free(g);
        snprintf(path, sizeof path, "%s/data/branding/splash.png", sd.stage_dir);
        CHECK(!tl_file_stat(path, NULL, NULL, NULL), "o arquivo igual não vai para a preparação");
        // a file changed on the server: the list's hash refuses it, the whole package comes instead
        test_http_route("/f/novo", 200, "arquivo nov0", 12);
        CHECK(update_download_and_stage_ex(&ud, pubhex, work, dinst, NULL, NULL, &sd, err, sizeof err) && !sd.delta &&
                  sd.files == 3,
              "arquivo alterado: volta para o pacote inteiro (%d)", sd.files);
        test_http_route("/f/novo", 200, "arquivo novo", 12);
        // a list signed with another key: not used
        tl_sha256(list, strlen(list), lh);
        tl_p256_sign(priv2, lh, ls);
        tl_hex_encode(ls, 64, lsig);
        test_http_route("/download/files.txt.sig", 200, lsig, strlen(lsig));
        CHECK(update_download_and_stage_ex(&ud, pubhex, work, dinst, NULL, NULL, &sd, err, sizeof err) && !sd.delta,
              "lista com outra assinatura: pacote inteiro");
        // a path leaving the folder in a signed list: refused
        char evil[600];
        snprintf(evil, sizeof evil, "tlender-files 1\n%064d\t1\t0\t%s/f/novo\t../fora.txt\n", 0, base);
        tl_sha256(evil, strlen(evil), lh);
        tl_p256_sign(priv, lh, ls);
        tl_hex_encode(ls, 64, lsig);
        test_http_route("/download/files.txt", 200, evil, strlen(evil));
        test_http_route("/download/files.txt.sig", 200, lsig, strlen(lsig));
        CHECK(update_download_and_stage_ex(&ud, pubhex, work, dinst, NULL, NULL, &sd, err, sizeof err) && !sd.delta,
              "caminho com .. recusado (pacote inteiro)");
        free(z);
        // the parser finds the list and its signature among the assets
        const char* rj = "{\"tag_name\":\"v1.0\",\"assets\":[{\"name\":\"Tlender-1.0-win64.zip\",\"browser_download_url\":\"http://x/z\"},"
                         "{\"name\":\"Tlender-1.0-win64.files.txt\",\"browser_download_url\":\"http://x/l\"},"
                         "{\"name\":\"Tlender-1.0-win64.files.txt.sig\",\"browser_download_url\":\"http://x/s\"}]}";
        UpdateInfo up;
        CHECK(update_parse_release(rj, strlen(rj), "Tlender-*-win64.zip", &up, err, sizeof err) &&
                  !strcmp(up.files_url, "http://x/l") && !strcmp(up.files_sig_url, "http://x/s") &&
                  !strcmp(up.asset_url, "http://x/z"),
              "lista de arquivos achada na release");
        update_info_free(&up);
    }
    free(zbytes);

    // Installing: the staged files over an installation, the replaced ones kept until it worked
    char inst[1200];
    snprintf(inst, sizeof inst, "%s/instalado", tmp);
    tl_make_dirs(inst);
    snprintf(path, sizeof path, "%s/tlender.exe", inst);
    au_write(path, "velho", 5);
    snprintf(path, sizeof path, "%s/meu_arquivo.tlend", inst);
    au_write(path, "do usuário", 11);
    int copied = 0;
    CHECK(update_install_files(st.stage_dir, inst, &copied, err, sizeof err) && copied == 3, "instala (%d, %s)", copied, err);
    snprintf(path, sizeof path, "%s/tlender.exe", inst);
    got = au_read(path, &n);
    CHECK(got && n == sizeof exe_bytes, "tlender.exe trocado");
    free(got);
    snprintf(path, sizeof path, "%s/meu_arquivo.tlend", inst);
    got = au_read(path, NULL);
    CHECK(got && !strcmp(got, "do usuário"), "arquivos do usuário ficam");
    free(got);
    snprintf(path, sizeof path, "%s/.tlender_update_old", inst);
    CHECK(!tl_file_stat(path, NULL, NULL, NULL), "a cópia dos antigos sai no fim");
    // a file in use: everything goes back
    snprintf(path, sizeof path, "%s/tlender.exe", inst);
    au_write(path, "velho2", 6);
    snprintf(path, sizeof path, "%s/novo.txt", inst);
    tl_remove_file(path);
    char locked[1300];
    snprintf(locked, sizeof locked, "%s/data/branding/splash.png", inst);
    void* h = test_lock_file(locked);
    _putenv("TLENDER_INSTALL_TRIES=2");
    CHECK(h && !update_install_files(st.stage_dir, inst, &copied, err, sizeof err) && strstr(err, "em uso"),
          "arquivo em uso: falha (%s)", err);
    _putenv("TLENDER_INSTALL_TRIES=");
    test_unlock_file(h);
    snprintf(path, sizeof path, "%s/tlender.exe", inst);
    got = au_read(path, NULL);
    CHECK(got && !strcmp(got, "velho2"), "volta ao tlender.exe de antes");
    free(got);
    snprintf(path, sizeof path, "%s/novo.txt", inst);
    CHECK(!tl_file_stat(path, NULL, NULL, NULL), "o arquivo novo sai de novo");

    // tlender_updater.exe (next to the tests): keys, signature and the install after a process ends
    char exe_dir[1024], updater[1200];
    update_exe_dir(exe_dir, sizeof exe_dir);
    snprintf(updater, sizeof updater, "%s/tlender_updater.exe", exe_dir);
    if (tl_file_stat(updater, NULL, NULL, NULL)) {

        char args[3000];
        uint32_t code = 99;
        snprintf(args, sizeof args, "--keygen \"%s/chave.txt\"", tmp);
        code = (uint32_t)test_run_exe(updater, args, 20000);
        bool ran = code != (uint32_t)-1;
        CHECK(ran && code == 0, "tlender_updater --keygen (código %u)", code);
        snprintf(args, sizeof args, "--sign \"%s/chave.txt\" \"%s\"", tmp, zip);
        code = (uint32_t)test_run_exe(updater, args, 20000);
        ran = code != (uint32_t)-1;
        char sigpath[1300];
        snprintf(sigpath, sizeof sigpath, "%s.sig", zip);
        CHECK(ran && code == 0 && tl_file_stat(sigpath, NULL, NULL, NULL), "--sign grava o .sig");
        snprintf(sigpath, sizeof sigpath, "%s.sha256", zip);
        char* sha = au_read(sigpath, NULL);
        uint8_t zh[32], back[32];
        tl_sha256_file(zip, zh);
        CHECK(sha && tl_hex_decode(sha, back, 32) == 32 && !memcmp(back, zh, 32), "--sign grava o .sha256 certo");
        free(sha);
        // install after "the program" (pid 0: none) closed, without opening anything
        snprintf(path, sizeof path, "%s/tlender.exe", inst);
        au_write(path, "velho3", 6);
        // a file next to the work folder must survive the clean-up (only <work>/<version> goes)
        char sentinel[1300];
        snprintf(sentinel, sizeof sentinel, "%s/nao_apagar.txt", tmp);
        au_write(sentinel, "fica", 4);
        // a stage outside <work>/<version>: installed, but nothing removed
        snprintf(args, sizeof args, "--install 0 \"%s\" \"%s\" - \"%s/outra\" 9.99", st.stage_dir, inst, tmp);
        code = (uint32_t)test_run_exe(updater, args, 30000);
        CHECK(code == 0 && tl_file_stat(st.stage_dir, NULL, NULL, NULL) && tl_file_stat(sentinel, NULL, NULL, NULL),
              "pacote fora da pasta de trabalho: nada é apagado (código %u)", code);
        snprintf(path, sizeof path, "%s/tlender.exe", inst);
        au_write(path, "velho3", 6);
        snprintf(args, sizeof args, "--install 0 \"%s\" \"%s\" - \"%s\" 9.99", st.stage_dir, inst, work);
        code = (uint32_t)test_run_exe(updater, args, 30000);
        ran = code != (uint32_t)-1;
        got = au_read(path, &n);
        CHECK(ran && code == 0 && got && n == sizeof exe_bytes, "--install troca os arquivos (código %u)", code);
        free(got);
        bool ok = false;
        char text[300] = "";
        CHECK(update_take_result(work, &ok, text, sizeof text) && ok && !strcmp(text, "9.99"), "resultado: %s", text);
        CHECK(!update_take_result(work, &ok, text, sizeof text), "o resultado é lido uma vez");
        char staged[1300];
        snprintf(staged, sizeof staged, "%s/9.99", work);
        CHECK(!tl_file_stat(staged, NULL, NULL, NULL), "o pacote desempacotado sai depois de instalar");
        CHECK(tl_file_stat(sentinel, NULL, NULL, NULL) && tl_file_stat(inst, NULL, NULL, NULL), "e só ele: o resto fica");
    } else {
        printf("  (tlender_updater.exe não está ao lado dos testes: pulado)\n");
    }
    update_info_free(&u);
}

// The relay's stand-in: the checks of tools/report_relay/worker.js (key, kind, files: count, names, extensions, sizes).
static int g_worker_force;   // 0 the checks, else that status (429, 502)
static int g_worker_ok_count;
static int au_worker(const char* headers, const char* body, size_t len, char* reply, size_t cap) {
    if (!strstr(headers, "X-Tlender-Key: au-chave\r\n")) {
        snprintf(reply, cap, "{\"ok\":false,\"error\":\"forbidden\"}");
        return 403;
    }
    if (g_worker_force) {
        snprintf(reply, cap, "{\"ok\":false,\"error\":\"%s\"}", g_worker_force == 429 ? "too many reports, try later" : "github: x");
        return g_worker_force;
    }
    JsonDoc d;
    char err[64];
    if (!json_parse(body, len, &d, err, sizeof err)) {
        snprintf(reply, cap, "{\"ok\":false,\"error\":\"bad json\"}");
        return 400;
    }
    int status = 200;
    const char* kind = json_get_str(&d.root, "kind", "");
    const JsonValue* files = json_get(&d.root, "files");
    long long total = 0;
    if (strcmp(kind, "bug") && strcmp(kind, "crash") && strcmp(kind, "suggestion")) status = 400;
    else if (json_len(files) > UPLOAD_MAX_FILES) status = 400;
    for (size_t i = 0; status == 200 && i < json_len(files); i++) {
        const char* name = json_get_str(json_at(files, i), "name", "");
        const char* data = json_get_str(json_at(files, i), "data", "");
        size_t nl = strlen(name);
        bool ok = nl >= 1 && nl <= 64 && strcmp(name, "report.md") != 0;
        for (size_t k = 0; ok && k < nl; k++)
            ok = isalnum((unsigned char)name[k]) || name[k] == '.' || name[k] == '_' || name[k] == '-';
        const char* dot = strrchr(name, '.');
        static const char* const exts[] = { ".png", ".jpg", ".jpeg", ".txt", ".md", ".log", ".dmp", ".tlend", ".json" };
        bool ext = false;
        for (int k = 0; dot && k < 9; k++) ext |= !_stricmp(dot, exts[k]);
        size_t dl = strlen(data);
        long long bytes = (long long)(dl / 4 * 3) - (dl && data[dl - 1] == '=') - (dl > 1 && data[dl - 2] == '=');
        total += bytes;
        if (!ok || !ext) status = 400;
        else if (bytes > UPLOAD_MAX_FILE || total > UPLOAD_MAX_TOTAL) status = 413;
    }
    json_free(&d);
    if (status != 200) snprintf(reply, cap, "{\"ok\":false,\"error\":\"rejected\"}");
    else snprintf(reply, cap, "{\"ok\":true,\"id\":\"2026-10-28_report_%d\"}", ++g_worker_ok_count);
    return status;
}

static void test_au_upload(const char* tmp) {
    printf("app: envio de relatórios e sugestões (relay)\n");
    UploadPrivacy who = { "Renata", "C:\\Users\\Renata", "ESTUDIO-PC" };
    char* s = upload_scrub("Arquivo C:/Users/Renata/Desktop/cena.tlend aberto por Renata em ESTUDIO-PC; "
                           "fale com renata.lp@gmail.com. Renatas e RenataX ficam. D:\\Users\\Fulano\\x e C:\\Users\\Public ficam?",
                           &who);
    CHECK(s && strstr(s, "%USERPROFILE%/Desktop"), "pasta do usuário: %s", s);
    CHECK(s && !strstr(s, "por Renata") && strstr(s, "por <usuário>") && strstr(s, "<computador>"), "nome e computador");
    CHECK(s && strstr(s, "<email>.") && !strstr(s, "gmail"), "e-mail");
    CHECK(s && strstr(s, "Renatas") && strstr(s, "RenataX"), "palavras que só contêm o nome ficam");
    CHECK(s && strstr(s, "%USERPROFILE%\\x") && !strstr(s, "Fulano") && strstr(s, "C:\\Users\\Public"),
          "outra conta em X:\\Users vira %%USERPROFILE%%; Public fica: %s", s ? s : "");
    free(s);

    char name[80];
    CHECK(upload_file_name("C:/x/Captura ção (1).png", name, sizeof name) && !strcmp(name, "Captura___o__1_.png"), "nome saneado: %s", name);
    CHECK(upload_file_name("C:/x/report.md", name, sizeof name) && !strcmp(name, "relatorio.md"), "report.md é do relay: %s", name);
    CHECK(!upload_file_name("C:/x/virus.exe", name, sizeof name), "extensão recusada");
    char longname[200];
    memset(longname, 'a', 150);
    snprintf(longname + 150, 50, ".png");
    CHECK(upload_file_name(longname, name, sizeof name) && strlen(name) == 64 && !strcmp(name + 60, ".png"), "nome longo: 64 com a extensão");

    // the files: an image, a text with the home folder, a 4 MB minidump (too big), an .exe, and 9 more images (8 at most)
    char home[600];
    snprintf(home, sizeof home, "%s", getenv("USERPROFILE") ? getenv("USERPROFILE") : "C:\\Users\\x");
    char paths[14][1200];
    const char* files[14];
    int nf = 0;
    snprintf(paths[nf], 1200, "%s/imagem_01.png", tmp);
    au_write(paths[nf], "\x89PNG fake", 9);
    files[nf] = paths[nf];
    nf++;
    snprintf(paths[nf], 1200, "%s/log.txt", tmp);
    char text[800];
    snprintf(text, sizeof text, "Onde: %s\\AppData\\x.dll\n", home);
    au_write(paths[nf], text, strlen(text));
    files[nf] = paths[nf];
    nf++;
    snprintf(paths[nf], 1200, "%s/Tlender_crash.dmp", tmp);
    static char big[4 * 1024 * 1024];
    au_write(paths[nf], big, sizeof big);
    files[nf] = paths[nf];
    nf++;
    snprintf(paths[nf], 1200, "%s/prog.exe", tmp);
    au_write(paths[nf], "MZ", 2);
    files[nf] = paths[nf];
    nf++;
    for (int i = 0; i < 9; i++, nf++) {
        snprintf(paths[nf], 1200, "%s/extra_%d.png", tmp, i);
        au_write(paths[nf], "png", 3);
        files[nf] = paths[nf];
    }
    char drafts[1200], outbox[1200], rejected[1200], dir[1300], err[300] = "";
    snprintf(drafts, sizeof drafts, "%s/outbox_draft", tmp);
    snprintf(outbox, sizeof outbox, "%s/outbox", tmp);
    snprintf(rejected, sizeof rejected, "%s/outbox_rejected", tmp);
    char body[600];
    snprintf(body, sizeof body, "O cubo some.\n\nArquivo em %s\\Desktop\\a.tlend", home);
    UploadItem it = { UPLOAD_BUG, "Cubo some ao girar", body, NULL, files, nf };
    CHECK(upload_enqueue(drafts, &it, dir, sizeof dir, err, sizeof err), "rascunho (%s)", err);
    UploadPreview p;
    CHECK(upload_preview_load(dir, &p), "pré-visualização");
    CHECK(p.file_count == UPLOAD_MAX_FILES && !strcmp(p.files[0], "imagem_01.png") && !strcmp(p.files[1], "log.txt"),
          "8 arquivos no máximo (%d)", p.file_count);
    CHECK(strstr(p.skipped, "Tlender_crash.dmp: maior que 3 MB") && strstr(p.skipped, "prog.exe: tipo") && strstr(p.skipped, "mais de 8"),
          "os que ficam de fora dizem por quê:\n%s", p.skipped);
    CHECK(p.body && strstr(p.body, "%USERPROFILE%\\Desktop") && !strstr(p.body, home), "o texto já limpo");
    upload_preview_free(&p);
    char path[1400];
    snprintf(path, sizeof path, "%s/log.txt", dir);
    char* t = au_read(path, NULL);
    CHECK(t && !strstr(t, home) && strstr(t, "%USERPROFILE%"), "o texto anexado também é limpo");
    free(t);
    CHECK(upload_commit_draft(dir, outbox, dir, sizeof dir) && upload_outbox_count(outbox) == 1 && upload_outbox_count(drafts) == 0,
          "confirmado: do rascunho para a fila");

    size_t len = 0;
    char* rq = upload_build_request(dir, &len);
    JsonDoc doc;
    char jerr[100];
    bool parsed = rq && json_parse(rq, len, &doc, jerr, sizeof jerr);
    CHECK(parsed, "pedido é JSON");
    if (parsed) {
        const JsonValue* fl = json_get(&doc.root, "files");
        CHECK(!strcmp(json_get_str(&doc.root, "kind", ""), "bug") && !strcmp(json_get_str(&doc.root, "title", ""), "Cubo some ao girar") &&
                  json_get(&doc.root, "version") && json_len(fl) == UPLOAD_MAX_FILES &&
                  !strcmp(json_get_str(json_at(fl, 0), "data", ""), "iVBORyBmYWtl"),
              "contrato do relay: kind, title, version, files[{name,data}]");
        json_free(&doc);
    }
    free(rq);

    int port = test_http_start();
    test_http_handler("/report", au_worker);
    UploadTarget target;
    snprintf(target.url, sizeof target.url, "http://127.0.0.1:%d/report", port);
    snprintf(target.key, sizeof target.key, "au-chave");
    UploadResult r;
    g_worker_force = 429; // the hourly limit: kept
    upload_flush(outbox, rejected, &target, &r);
    CHECK(r.retry == 1 && r.sent == 0 && upload_outbox_count(outbox) == 1, "429: fica na fila (%s)", r.last_error);
    g_worker_force = 502;
    upload_flush(outbox, rejected, &target, &r);
    CHECK(r.retry == 1 && upload_outbox_count(outbox) == 1, "502: fica na fila");
    snprintf(path, sizeof path, "%s/state.txt", dir);
    t = au_read(path, NULL);
    CHECK(t && t[0] == '2', "tentativas contadas");
    free(t);
    g_worker_force = 0;
    upload_flush(outbox, rejected, &target, &r);
    CHECK(r.sent == 1 && upload_outbox_count(outbox) == 0 && !strncmp(r.last_id, "2026-10-28_report_", 18),
          "enviado, saiu da fila (%s)", r.last_id);
    char headers[2048] = "";
    char* got = test_http_last("/report", NULL, headers, sizeof headers);
    CHECK(got && strstr(headers, "X-Tlender-Key: au-chave") && strstr(got, "\"Cubo some ao girar\""), "o relay recebeu com a chave");
    free(got);
    // a suggestion with the sender's name; a wrong key: refused, not sent again
    UploadItem sug = { UPLOAD_SUGGESTION, "Atalho para duplicar", "Shift+D em tudo", "Maria", NULL, 0 };
    CHECK(upload_enqueue(outbox, &sug, dir, sizeof dir, err, sizeof err), "sugestão na fila");
    upload_flush(outbox, rejected, &target, &r);
    got = test_http_last("/report", NULL, NULL, 0);
    CHECK(r.sent == 1 && got && strstr(got, "\"name\":\"Maria\"") && strstr(got, "\"kind\":\"suggestion\""), "sugestão com o nome");
    free(got);
    UploadItem crash = { UPLOAD_CRASH, "crash", "x", NULL, NULL, 0 };
    upload_enqueue(outbox, &crash, dir, sizeof dir, err, sizeof err);
    UploadTarget wrong = target;
    snprintf(wrong.key, sizeof wrong.key, "outra");
    upload_flush(outbox, rejected, &wrong, &r);
    CHECK(r.rejected == 1 && upload_outbox_count(outbox) == 0 && upload_outbox_count(rejected) == 1, "403: recusado, não reenvia (%s)",
          r.last_error);
    // no server: kept
    UploadItem bug2 = { UPLOAD_BUG, "sem rede", "x", NULL, NULL, 0 };
    upload_enqueue(outbox, &bug2, dir, sizeof dir, err, sizeof err);
    UploadTarget off = target;
    snprintf(off.url, sizeof off.url, "http://127.0.0.1:1/report");
    upload_flush(outbox, rejected, &off, &r);
    CHECK(r.retry == 1 && upload_outbox_count(outbox) == 1, "sem rede: fica (%s)", r.last_error);
}

static void test_au_notes(const char* tmp) {
    printf("app: notas da versão\n");
    const char* md = "# Tlender 9.99\n@date 2026-10-28\n@summary Tudo novo.\n\nIntrodução que\ncontinua.\n\n"
                     "## Atualizador {#updater}\n@kind novo\nTexto.\n- um\n  continua\n- dois\n"
                     "![A janela de atualização](upd.png)\n### Números\n| Medida | Antes | Agora |\n|---|---|---|\n"
                     "| Abrir | 12,5 s | 2,5 s |\n| FPS | 30 FPS | 120 FPS |\n> Nota.\n"
                     "## Correção {#fix}\n@kind correção\n@futuro ignorado\nNada.\n";
    RnDoc d;
    CHECK(rn_parse(&d, md), "notas lidas");
    CHECK(!strcmp(d.title, "Tlender 9.99") && !strcmp(d.date, "2026-10-28") && !strcmp(d.summary, "Tudo novo."), "título, data, resumo");
    CHECK(d.intro_count == 1 && !strcmp(d.blocks[0].text, "Introdução que continua."), "introdução");
    CHECK(d.section_count == 2 && !strcmp(d.sections[0].id, "updater") && d.sections[0].kind == RN_KIND_NEW &&
              d.sections[1].kind == RN_KIND_FIX,
          "seções e tipos");
    const RnSection* s0 = &d.sections[0];
    int bullets = 0, images = 0, rows = 0, heads = 0, notes = 0;
    for (int i = s0->first_block; i < s0->first_block + s0->block_count; i++) {
        const RnBlock* b = &d.blocks[i];
        bullets += b->type == RN_BULLET;
        images += b->type == RN_IMAGE && !strcmp(b->image, "upd.png") && !strcmp(b->text, "A janela de atualização");
        rows += b->type == RN_ROW && b->cols == 3;
        heads += b->type == RN_ROW_HEAD;
        notes += b->type == RN_NOTE;
        if (b->type == RN_BULLET && bullets == 1) CHECK(!strcmp(b->text, "um continua"), "item que continua");
    }
    CHECK(bullets == 2 && images == 1 && rows == 2 && heads == 1 && notes == 1, "blocos %d %d %d %d %d", bullets, images, rows, heads, notes);
    rn_free(&d);
    CHECK(fabs(rn_gain("12,5 s", "2,5 s") - 5.0) < 1e-9 && fabs(rn_gain("30 FPS", "120 FPS") - 4.0) < 1e-9, "ganho");
    CHECK(fabs(rn_gain("1,2 s", "600 ms") - 2.0) < 1e-9 && rn_gain("2 GB", "3 s") == 0.0 && rn_gain("—", "1 s") == 0.0,
          "ganho entre escalas; unidades diferentes não");
    double v;
    char unit[16];
    CHECK(rn_cell_number("1.590.000 tri", &v, unit, sizeof unit) && v == 1590000.0 && !strcmp(unit, "tri"), "milhares");
    // folders: the newest first, a language missing falls back to Portuguese
    char root[1200], p[1300];
    snprintf(root, sizeof root, "%s/notas", tmp);
    const char* vs[] = { "0.09", "0.10", "0.08", "0.10_b" };
    for (int i = 0; i < 4; i++) {
        snprintf(p, sizeof p, "%s/%s", root, vs[i]);
        tl_make_dirs(p);
        snprintf(p, sizeof p, "%s/%s/pt.md", root, vs[i]);
        au_write(p, "# Tlender\n", 10);
    }
    char list[8][48];
    int n = rn_list_versions(root, list, 8);
    CHECK(n == 4 && !strcmp(list[0], "0.10") && !strcmp(list[1], "0.10_b") && !strcmp(list[3], "0.08"), "ordem %s %s %s",
          list[0], list[1], list[3]);
    char used[1300];
    char* text = rn_read(root, "0.09", "es", used, sizeof used);
    CHECK(text && strstr(used, "pt.md"), "sem es.md: o pt");
    free(text);
    // the program's own notes: every language, the same sections, the images there
    char real[1200];
    snprintf(real, sizeof real, "%s/data/release_notes", TLENDER_SOURCE_DIR);
    n = rn_list_versions(real, list, 8);
    CHECK(n >= 1, "notas do programa: %d versão(ões)", n);
    for (int i = 0; i < n; i++) {
        RnDoc docs[3];
        const char* langs[3] = { "pt", "en", "es" };
        bool all = true;
        for (int l = 0; l < 3; l++) {
            char f[1300];
            snprintf(f, sizeof f, "%s/%s/%s.md", real, list[i], langs[l]);
            char* t2 = au_read(f, NULL);
            all = all && t2 && rn_parse(&docs[l], t2);
            free(t2);
            if (!all) {
                for (int k = 0; k < l; k++) rn_free(&docs[k]);
                break;
            }
        }
        CHECK(all, "%s: as 3 línguas lidas", list[i]);
        if (!all) continue;
        bool same = docs[0].section_count == docs[1].section_count && docs[0].section_count == docs[2].section_count;
        for (int k = 0; same && k < docs[0].section_count; k++)
            same = !strcmp(docs[0].sections[k].id, docs[1].sections[k].id) && !strcmp(docs[0].sections[k].id, docs[2].sections[k].id);
        CHECK(same, "%s: as mesmas seções nas 3 línguas", list[i]);
        int missing = 0;
        for (int l = 0; l < 3; l++)
            for (int b = 0; b < docs[l].block_count; b++)
                if (docs[l].blocks[b].type == RN_IMAGE) {
                    char f[1400];
                    snprintf(f, sizeof f, "%s/%s/%s", real, list[i], docs[l].blocks[b].image);
                    if (!tl_file_stat(f, NULL, NULL, NULL)) missing++;
                }
        CHECK(missing == 0, "%s: imagens das notas existem (%d faltando)", list[i], missing);
        for (int l = 0; l < 3; l++) rn_free(&docs[l]);
    }
}

static void test_au_state(const char* tmp) {
    printf("app: estado entre execuções\n");
    AppState s;
    appstate_default(&s);
    CHECK(s.show_splash && s.update_check && appstate_notice_due(&s, "0.08"), "padrões");
    for (int i = 0; i < 14; i++) {
        char p[64];
        snprintf(p, sizeof p, "C:\\cenas\\c%d.tlend", i);
        appstate_recent_add(&s, p);
    }
    appstate_recent_add(&s, "c:/CENAS/c5.tlend");
    CHECK(s.recent_count == APPSTATE_RECENT && !strcmp(s.recent[0], "c:/CENAS/c5.tlend") && !strcmp(s.recent[1], "C:\\cenas\\c13.tlend"),
          "recentes: no máximo %d, o mesmo arquivo sobe", APPSTATE_RECENT);
    snprintf(s.notes_seen, sizeof s.notes_seen, "0.08");
    snprintf(s.reporter_name, sizeof s.reporter_name, "José Ávila");
    s.update_check = false;
    CHECK(!appstate_notice_due(&s, "0.08") && appstate_notice_due(&s, "0.09"), "aviso só para versão nova");
    char path[1200];
    snprintf(path, sizeof path, "%s/app_state.ini", tmp);
    CHECK(appstate_save(&s, path), "gravado");
    AppState b;
    CHECK(appstate_load(&b, path) && !b.update_check && !strcmp(b.reporter_name, "José Ávila") && b.recent_count == s.recent_count &&
              !strcmp(b.recent[3], s.recent[3]),
          "lido igual");
    CHECK(!appstate_load(&b, "nao/existe.ini") && b.show_splash, "sem arquivo: padrões");
    // the crash reports go without asking by default (relatório #95: other users' crashes never arrived); a 0.15 file
    // has "crash_upload_auto = 0" without the user choosing it, a 1 was ticked
    CHECK(b.crash_upload_auto, "crash: enviar sem perguntar por padrão");
    const char* olds[2] = { "crash_upload_auto = 0\n", "crash_upload_auto = 1\n" };
    for (int i = 0; i < 2; i++) {
        FILE* f = fopen(path, "wb");
        if (f) fputs(olds[i], f), fclose(f);
        CHECK(appstate_load(&b, path) && b.crash_upload_auto, "crash: arquivo da 0.15 com %d vira ligado", i);
    }
    b.crash_upload_auto = false; // turned off by the user: stays off
    CHECK(appstate_save(&b, path) && appstate_load(&b, path) && !b.crash_upload_auto, "crash: desligado pelo usuário fica desligado");
}

static void test_au_branding(const char* tmp) {
    printf("app: ícone e splash\n");
    uint8_t* icon = branding_placeholder_icon(256);
    CHECK(icon && icon[3] == 0 && icon[(128 * 256 + 128) * 4 + 3] == 255, "ícone provisório: cantos transparentes, centro opaco");
    char ico[1200];
    snprintf(ico, sizeof ico, "%s/t.ico", tmp);
    char err[200] = "";
    CHECK(icon && branding_write_ico(ico, icon, 256, 256, err, sizeof err), "ico gravado (%s)", err);
    int sizes[16];
    int n = branding_read_ico_sizes(ico, sizes, 16);
    CHECK(n == 10 && sizes[0] == 16 && sizes[n - 1] == 256, "10 tamanhos, 16 a 256 (%d)", n);
    free(icon);
    char src[1200];
    snprintf(src, sizeof src, "%s/data/branding/icon.ico", TLENDER_SOURCE_DIR);
    n = branding_read_ico_sizes(src, sizes, 16);
    CHECK(n == 10, "data/branding/icon.ico com os tamanhos (%d)", n);
    int w = 0, h = 0;
    snprintf(src, sizeof src, "%s/data/branding/splash.png", TLENDER_SOURCE_DIR);
    uint8_t* sp = png_read_rgba(src, &w, &h, err, sizeof err);
    CHECK(sp && w >= 1000 && w * 2 == h * 3, "splash.png 3:2 (%dx%d)", w, h);
    free(sp);
}

static void test_appupdate_all(void) {
    char tmp[1100];
    test_temp_folder("tlender_appupdate_ç", tmp, sizeof tmp);
    test_au_versions();
    test_au_crypto();
    test_au_zip(tmp);
    test_au_release_json();
    test_au_endpoints();
    test_au_server_update(tmp);
    test_au_upload(tmp);
    test_au_notes(tmp);
    test_au_state(tmp);
    test_au_branding(tmp);
    test_http_stop();
    endpoints_reload(NULL);
    test_remove_tree(tmp);
}

// tlender_tests branding <folder> [--placeholder]
static int test_branding_main(int argc, char** argv) {
    const char* dir = argc > 2 ? argv[2] : "data/branding";
    bool placeholder = argc > 3 && !strcmp(argv[3], "--placeholder");
    char path[1200], err[200] = "";
    snprintf(path, sizeof path, "%s/icon.png", dir);
    if (placeholder || !tl_file_stat(path, NULL, NULL, NULL)) {
        uint8_t* icon = branding_placeholder_icon(512);
        bool ok = icon && png_write_rgba(path, icon, 512, 512);
        printf("%s %s\n", path, ok ? "(provisório)" : "FALHOU");
        free(icon);
        char sp[1200];
        snprintf(sp, sizeof sp, "%s/splash.png", dir);
        uint8_t* s = branding_placeholder_splash(1536, 1024);
        ok = s && png_write_rgba(sp, s, 1000, 500);
        printf("%s %s\n", sp, ok ? "(provisório)" : "FALHOU");
        free(s);
    }
    // The mark alone on a transparent background (the opening animation), from the user's source art
    {
        char src[1200], dst[1200];
        snprintf(src, sizeof src, "%s/source/icon_source.webp", dir);
        snprintf(dst, sizeof dst, "%s/logo.png", dir);
        TlImage im;
        memset(&im, 0, sizeof im);
        if (tl_file_stat(src, NULL, NULL, NULL) && image_load_file(&im, src) && im.texels) {
            int iw = im.width, ih = im.height;
            uint8_t* top = malloc((size_t)iw * ih * 4);
            for (int y = 0; top && y < ih; y++)
                for (int x = 0; x < iw; x++) {
                    uint32_t t = im.texels[(size_t)(ih - 1 - y) * iw + x];
                    uint8_t* o = top + ((size_t)y * iw + x) * 4;
                    for (int c = 0; c < 4; c++) o[c] = (uint8_t)(t >> (8 * c));
                }
            int bb[4] = { 0 };
            uint8_t* logo = top ? branding_extract_logo(top, iw, ih, 640, bb) : NULL;
            bool ok = logo && png_write_rgba(dst, logo, 640, 640);
            printf("%s %s (quadrado %d,%d de %d px na arte de %dx%d)\n", dst, ok ? "ok" : "FALHOU", bb[0], bb[1], bb[2], iw, ih);
            free(logo);
            free(top);
            image_data_free(&im);
        }
    }
    int w = 0, h = 0;
    uint8_t* icon = png_read_rgba(path, &w, &h, err, sizeof err);
    if (!icon) {
        printf("não foi possível ler %s: %s\n", path, err);
        return 1;
    }
    char ico[1200];
    snprintf(ico, sizeof ico, "%s/icon.ico", dir);
    // the mark without the name for 16 to 48 px, when there is one
    char small_path[1200];
    snprintf(small_path, sizeof small_path, "%s/icon_small.png", dir);
    int sw = 0, sh = 0;
    uint8_t* small = placeholder ? NULL : png_read_rgba(small_path, &sw, &sh, err, sizeof err);
    bool ok = branding_write_ico2(ico, icon, w, h, small, sw, sh, 48, err, sizeof err);
    printf("%s: %s%s\n", ico, ok ? "ok" : err, small ? " (16 a 48 px do icon_small.png)" : "");
    free(icon);
    free(small);
    return ok ? 0 : 1;
}
