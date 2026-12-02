// A tiny HTTP/1.1 server on 127.0.0.1 for the updater and upload tests (test_appupdate.c): fixed routes, redirects and
// the last body each route received. One connection at a time, Connection: close. Its own unit: winsock2.h and
// windows.h clash with names of the app's headers that test_core.c includes.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#define TS_ROUTES 32

typedef struct Route {
    char path[256];
    int status;
    char* body;
    size_t len;
    char location[512];
    int hits;
    int (*handler)(const char* headers, const char* body, size_t len, char* reply, size_t cap); // or NULL: a fixed answer
    char* got; // the last request body
    size_t got_len;
    char got_headers[2048];
} Route;

static struct {
    SOCKET listener;
    HANDLE thread;
    volatile LONG stop;
    int port;
    Route routes[TS_ROUTES];
    int count;
    CRITICAL_SECTION lock;
    bool ready;
} S;

static Route* find(const char* path) {
    for (int i = 0; i < S.count; i++)
        if (!strcmp(S.routes[i].path, path)) return &S.routes[i];
    return NULL;
}

static Route* ensure(const char* path) {
    Route* r = find(path);
    if (r || S.count >= TS_ROUTES) return r;
    r = &S.routes[S.count++];
    memset(r, 0, sizeof *r);
    snprintf(r->path, sizeof r->path, "%s", path);
    return r;
}

void test_http_route(const char* path, int status, const void* body, size_t len) {
    EnterCriticalSection(&S.lock);
    Route* r = ensure(path);
    if (r) {
        free(r->body);
        r->body = malloc(len + 1);
        if (r->body) {
            memcpy(r->body, body, len);
            r->len = len;
        }
        r->status = status;
        r->handler = NULL;
        r->location[0] = 0;
    }
    LeaveCriticalSection(&S.lock);
}

void test_http_handler(const char* path, int (*fn)(const char*, const char*, size_t, char*, size_t)) {
    EnterCriticalSection(&S.lock);
    Route* r = ensure(path);
    if (r) {
        r->handler = fn;
        r->location[0] = 0;
    }
    LeaveCriticalSection(&S.lock);
}

void test_http_redirect(const char* path, const char* to) {
    EnterCriticalSection(&S.lock);
    Route* r = ensure(path);
    if (r) {
        r->status = 302;
        snprintf(r->location, sizeof r->location, "%s", to);
    }
    LeaveCriticalSection(&S.lock);
}

int test_http_hits(const char* path) {
    EnterCriticalSection(&S.lock);
    Route* r = find(path);
    int n = r ? r->hits : 0;
    LeaveCriticalSection(&S.lock);
    return n;
}

// A copy of the last body (malloc'd) and headers posted to path.
char* test_http_last(const char* path, size_t* len, char* headers, size_t hcap) {
    EnterCriticalSection(&S.lock);
    Route* r = find(path);
    char* out = NULL;
    if (r && r->got) {
        out = malloc(r->got_len + 1);
        if (out) {
            memcpy(out, r->got, r->got_len);
            out[r->got_len] = 0;
        }
        if (len) *len = r->got_len;
        if (headers) snprintf(headers, hcap, "%s", r->got_headers);
    }
    LeaveCriticalSection(&S.lock);
    return out;
}

static void send_all(SOCKET c, const char* p, size_t n) {
    while (n) {
        int k = send(c, p, n > 1 << 20 ? 1 << 20 : (int)n, 0);
        if (k <= 0) return;
        p += k;
        n -= (size_t)k;
    }
}

static void serve(SOCKET c) {
    char* req = malloc(1 << 16);
    size_t cap = 1 << 16, n = 0;
    long body_at = -1;
    size_t clen = 0;
    while (req) {
        if (n + 4096 > cap) {
            cap *= 2;
            char* nr = realloc(req, cap);
            if (!nr) break;
            req = nr;
        }
        int k = recv(c, req + n, (int)(cap - n - 1), 0);
        if (k <= 0) break;
        n += (size_t)k;
        req[n] = 0;
        if (body_at < 0) {
            char* e = strstr(req, "\r\n\r\n");
            if (e) {
                body_at = (long)(e - req) + 4;
                char* cl = strstr(req, "Content-Length:");
                if (!cl) cl = strstr(req, "content-length:");
                clen = cl && cl < e ? (size_t)strtoul(cl + 15, NULL, 10) : 0;
            }
        }
        if (body_at >= 0 && n >= (size_t)body_at + clen) break;
    }
    if (!req || body_at < 0) {
        free(req);
        return;
    }
    char method[16] = "", path[512] = "";
    sscanf(req, "%15s %511s", method, path);
    EnterCriticalSection(&S.lock);
    Route* r = find(path);
    char head[1024];
    if (!r) {
        LeaveCriticalSection(&S.lock);
        const char* nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\nConnection: close\r\n\r\nnot found";
        send_all(c, nf, strlen(nf));
        free(req);
        return;
    }
    r->hits++;
    free(r->got);
    r->got_len = n - (size_t)body_at;
    r->got = malloc(r->got_len + 1);
    if (r->got) memcpy(r->got, req + body_at, r->got_len);
    size_t hl = (size_t)body_at < sizeof r->got_headers ? (size_t)body_at : sizeof r->got_headers - 1;
    memcpy(r->got_headers, req, hl);
    r->got_headers[hl] = 0;
    if (r->handler) { // the answer computed from the request (the relay stand-in)
        static char reply[4096];
        int (*fn)(const char*, const char*, size_t, char*, size_t) = r->handler;
        char hdr[2048];
        snprintf(hdr, sizeof hdr, "%s", r->got_headers);
        size_t blen = r->got_len;
        char* bcopy = malloc(blen + 1);
        if (bcopy) {
            memcpy(bcopy, req + body_at, blen);
            bcopy[blen] = 0;
        }
        LeaveCriticalSection(&S.lock);
        int status = bcopy ? fn(hdr, bcopy, blen, reply, sizeof reply) : 500;
        free(bcopy);
        snprintf(head, sizeof head, "HTTP/1.1 %d X\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                 status, strlen(reply));
        send_all(c, head, strlen(head));
        send_all(c, reply, strlen(reply));
    } else if (r->location[0]) {
        snprintf(head, sizeof head, "HTTP/1.1 302 Found\r\nLocation: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                 r->location);
        LeaveCriticalSection(&S.lock);
        send_all(c, head, strlen(head));
    } else {
        snprintf(head, sizeof head, "HTTP/1.1 %d X\r\nContent-Type: application/octet-stream\r\nContent-Length: %zu\r\n"
                                    "Connection: close\r\n\r\n", r->status, r->len);
        char* body = malloc(r->len + 1);
        size_t len = r->len;
        if (body && r->body) memcpy(body, r->body, len);
        LeaveCriticalSection(&S.lock);
        send_all(c, head, strlen(head));
        if (body && strcmp(method, "HEAD") != 0) send_all(c, body, len);
        free(body);
    }
    shutdown(c, SD_SEND);
    free(req);
}

static DWORD WINAPI run(void* arg) {
    (void)arg;
    while (!S.stop) {
        SOCKET c = accept(S.listener, NULL, NULL);
        if (c == INVALID_SOCKET) break;
        serve(c);
        closesocket(c);
    }
    return 0;
}

int test_http_start(void) {
    if (S.ready) return S.port;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    InitializeCriticalSection(&S.lock);
    S.listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0; // any free port
    if (bind(S.listener, (struct sockaddr*)&a, sizeof a) != 0 || listen(S.listener, 8) != 0) return 0;
    int al = sizeof a;
    getsockname(S.listener, (struct sockaddr*)&a, &al);
    S.port = ntohs(a.sin_port);
    S.thread = CreateThread(NULL, 0, run, NULL, 0, NULL);
    S.ready = true;
    return S.port;
}

void test_http_stop(void) {
    if (!S.ready) return;
    S.stop = 1;
    closesocket(S.listener);
    WaitForSingleObject(S.thread, 5000);
    CloseHandle(S.thread);
    for (int i = 0; i < S.count; i++) {
        free(S.routes[i].body);
        free(S.routes[i].got);
    }
    S.count = 0;
    DeleteCriticalSection(&S.lock);
    WSACleanup();
    memset(&S, 0, sizeof S);
}

// Opens path without sharing (the installer cannot move it: a DLL another process holds). Returns a handle to close.
void* test_lock_file(const char* path) {
    wchar_t w[1100];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1100);
    HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    return h == INVALID_HANDLE_VALUE ? NULL : h;
}
void test_unlock_file(void* h) {
    if (h) CloseHandle(h);
}
#else
int test_http_start(void) { return 0; }
void test_http_stop(void) {}
void test_http_route(const char* p, int s, const void* b, size_t l) { (void)p; (void)s; (void)b; (void)l; }
void test_http_redirect(const char* p, const char* t) { (void)p; (void)t; }
void test_http_handler(const char* p, int (*fn)(const char*, const char*, size_t, char*, size_t)) { (void)p; (void)fn; }
int test_http_hits(const char* p) { (void)p; return 0; }
char* test_http_last(const char* p, size_t* l, char* h, size_t c) { (void)p; (void)l; (void)h; (void)c; return NULL; }
void* test_lock_file(const char* p) { (void)p; return NULL; }
void test_unlock_file(void* h) { (void)h; }
#endif

#ifdef _WIN32
// Runs exe with args (UTF-8, accents kept) and returns its exit code (-1 when it could not start or did not end).
int test_run_exe(const char* exe, const char* args, int timeout_ms) {
    wchar_t wexe[1100], wargs[3000], cmd[4200];
    MultiByteToWideChar(CP_UTF8, 0, exe, -1, wexe, 1100);
    MultiByteToWideChar(CP_UTF8, 0, args, -1, wargs, 3000);
    _snwprintf(cmd, 4200, L"\"%ls\" %ls", wexe, wargs);
    cmd[4199] = 0;
    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(wexe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return -1;
    DWORD wait = WaitForSingleObject(pi.hProcess, (DWORD)timeout_ms), code = (DWORD)-1;
    if (wait != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
    else GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}
#else
int test_run_exe(const char* exe, const char* args, int timeout_ms) { (void)exe; (void)args; (void)timeout_ms; return -1; }
#endif
