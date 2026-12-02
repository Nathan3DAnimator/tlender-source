#include "usage.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "endpoints.h"
#include "net_http.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#endif

static bool random_bytes(uint8_t* out, size_t n) {
#ifdef _WIN32
    return BCryptGenRandom(NULL, out, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#elif defined(__ANDROID__) || defined(__APPLE__) || defined(__OpenBSD__) || defined(__FreeBSD__)
    arc4random_buf(out, n);
    return true;
#else
    FILE* f = fopen("/dev/urandom", "rb");
    if (!f) return false;
    bool ok = fread(out, 1, n, f) == n;
    fclose(f);
    return ok;
#endif
}

bool usage_uuid_new(char* out, size_t cap) {
    uint8_t b[16];
    if (cap < 37 || !random_bytes(b, sizeof b)) return false;
    b[6] = (uint8_t)((b[6] & 0x0F) | 0x40); // version 4
    b[8] = (uint8_t)((b[8] & 0x3F) | 0x80); // variant 10xx
    snprintf(out, cap, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0], b[1], b[2], b[3], b[4],
             b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return true;
}

static bool hex_lower(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

bool usage_uuid_valid(const char* s) {
    if (!s || strlen(s) != 36) return false;
    for (int i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return false;
        } else if (!hex_lower(s[i])) {
            return false;
        }
    }
    return s[14] == '4' && (s[19] == '8' || s[19] == '9' || s[19] == 'a' || s[19] == 'b');
}

bool usage_uuid_ensure(char* uuid, size_t cap) {
    if (usage_uuid_valid(uuid)) return false;
    char u[40];
    if (!usage_uuid_new(u, sizeof u)) return false;
    snprintf(uuid, cap, "%s", u);
    return true;
}

void usage_target_load(UsageTarget* t) {
    memset(t, 0, sizeof *t);
    const char* base = endpoints_get("reports", "report_url");
    if (base[0]) {
        size_t n = strlen(base);
        snprintf(t->url, sizeof t->url, "%.*s/ping", (int)(n && base[n - 1] == '/' ? n - 1 : n), base);
    }
    snprintf(t->key, sizeof t->key, "%s", endpoints_get("reports", "app_key"));
}

const char* usage_product(void) {
#ifdef TLENDER_MOBILE
    return "tlender-mobile";
#else
    return "tlender";
#endif
}

const char* usage_platform(void) {
#if defined(TLENDER_MOBILE) || defined(__ANDROID__)
    return "android";
#elif defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

static bool token_ok(const char* s, size_t max) { // what the relay accepts: [0-9A-Za-z._-], 1..max
    size_t n = s ? strlen(s) : 0;
    if (!n || n > max) return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '_' || c == '-'))
            return false;
    }
    return true;
}

size_t usage_ping_json(const char* uuid, const char* product, const char* platform, const char* version,
                       const char* event, char* out, size_t cap) {
    if (!usage_uuid_valid(uuid) || !token_ok(product, 32) || !token_ok(platform, 16) || !token_ok(version, 24) ||
        !token_ok(event, 16))
        return 0;
    int n = snprintf(out, cap, "{\"uuid\":\"%s\",\"produto\":\"%s\",\"plataforma\":\"%s\",\"versao\":\"%s\",\"evento\":\"%s\"}",
                     uuid, product, platform, version, event);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

int usage_send(const UsageTarget* t, const char* json, int timeout_ms) {
    if (!t->url[0] || !json || !json[0]) return 0;
    char headers[300];
    snprintf(headers, sizeof headers, "Content-Type: application/json\r\nX-Tlender-Key: %s\r\n", t->key);
    HttpRequest req = { 0 };
    req.method = "POST";
    req.url = t->url;
    req.headers = headers;
    req.body = json;
    req.body_len = strlen(json);
    req.timeout_ms = timeout_ms;
    HttpResponse r = { 0 };
    bool answered = http_request(&req, &r);
    int status = answered ? r.status : 0;
    http_response_free(&r);
    return status;
}

static bool env_on(const char* name) {
    const char* v = getenv(name);
    return v && v[0] == '1';
}

bool usage_disabled_by_env(void) { return env_on("TLENDER_NO_USAGE_PING") || env_on("TLENDER_NO_UPDATE_CHECK"); }

bool usage_should_ask(int consent, bool off) { return !off && consent == USAGE_UNASKED; }

const char* usage_due(UsageSchedule* s, double now, bool allowed, bool busy) {
    if (!allowed) {
        s->opened = false; // allowed again later in this run: an "open" first
        return NULL;
    }
    if (busy) return NULL;
    if (!s->opened) {
        s->opened = true;
        s->next = now + USAGE_HEARTBEAT_S;
        return "open";
    }
    if (now >= s->next) {
        s->next = now + USAGE_HEARTBEAT_S; // not a burst after a sleep: one ping, the next 5 min later
        return "heartbeat";
    }
    return NULL;
}
