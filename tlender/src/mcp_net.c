// The MCP server's HTTP side (mcp_net.h).
#include "mcp_net.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET net_sock;
#define NET_BAD INVALID_SOCKET
#define net_close closesocket
typedef CRITICAL_SECTION net_lock_t;
#define lock_init(l) InitializeCriticalSection(l)
#define lock_enter(l) EnterCriticalSection(l)
#define lock_leave(l) LeaveCriticalSection(l)
static double now_s(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
static void nap_ms(int ms) { Sleep((DWORD)ms); }
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
typedef int net_sock;
#define NET_BAD (-1)
#define net_close close
typedef pthread_mutex_t net_lock_t;
#define lock_init(l) pthread_mutex_init(l, NULL)
#define lock_enter(l) pthread_mutex_lock(l)
#define lock_leave(l) pthread_mutex_unlock(l)
static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
static void nap_ms(int ms) { usleep((useconds_t)ms * 1000u); }
#endif

#define MCP_BODY_MAX (16u << 20) // a request bigger than this is refused (413)

enum { ST_IDLE = 0, ST_WAITING, ST_TAKEN, ST_REPLIED };

static struct {
    bool lock_ready;
    net_lock_t lock;
    // the server
    net_sock listener;
    volatile int stop;
    bool running;
    int port;
#ifdef _WIN32
    HANDLE thread;
#else
    pthread_t thread;
    bool has_thread;
#endif
    void (*wake)(void);
    double untaken_s, taken_s;
    // the request in flight (one at a time)
    int state;
    uint32_t serial;
    McpHttpReq req;
    int status;
    char content_type[64];
    char* body;
    size_t len;
    char session[80];
} g = { .listener = NET_BAD, .untaken_s = 20.0, .taken_s = 900.0 };

static bool net_up(void) {
#ifdef _WIN32
    static bool up;
    if (!up) {
        WSADATA d;
        up = WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }
    return up;
#else
    return true;
#endif
}

static void ensure_lock(void) {
    if (!g.lock_ready) { // first use is on the main thread (start), before the server thread exists
        lock_init(&g.lock);
        g.lock_ready = true;
    }
}

void mcp_net_set_wake(void (*wake)(void)) { g.wake = wake; }
void mcp_net_set_timeouts(double untaken_s, double taken_s) {
    g.untaken_s = untaken_s;
    g.taken_s = taken_s;
}
bool mcp_net_running(void) { return g.running; }
int mcp_net_port(void) { return g.running ? g.port : 0; }

// --- One connection -----------------------------------------------------------------------------------------------

static bool send_all(net_sock s, const char* p, size_t n) {
    while (n > 0) {
        int k = send(s, p, (int)(n > 1u << 20 ? 1u << 20 : n), 0);
        if (k <= 0) return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

static const char* reason(int status) {
    switch (status) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 406: return "Not Acceptable";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 503: return "Service Unavailable";
    default: return "Error";
    }
}

static void respond(net_sock s, int status, const char* type, const char* body, size_t len, const char* session) {
    char head[512];
    int n = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nConnection: close\r\nCache-Control: no-store\r\n", status,
                     reason(status));
    if (body && len) n += snprintf(head + n, sizeof head - (size_t)n, "Content-Type: %s\r\n", type ? type : "application/json");
    n += snprintf(head + n, sizeof head - (size_t)n, "Content-Length: %zu\r\n", body ? len : 0);
    if (status == 405) n += snprintf(head + n, sizeof head - (size_t)n, "Allow: POST, DELETE\r\n");
    if (session && session[0]) n += snprintf(head + n, sizeof head - (size_t)n, "Mcp-Session-Id: %s\r\n", session);
    n += snprintf(head + n, sizeof head - (size_t)n, "\r\n");
    if (send_all(s, head, (size_t)n) && body && len) send_all(s, body, len);
}

static void respond_text(net_sock s, int status, const char* json) { respond(s, status, NULL, json, strlen(json), NULL); }

// The value of a header (case-insensitive name) in the block of headers, trimmed, into out.
static void header_value(const char* heads, const char* name, char* out, size_t cap) {
    out[0] = '\0';
    size_t nl = strlen(name);
    for (const char* p = heads; p && *p;) {
        const char* end = strstr(p, "\r\n");
        size_t linelen = end ? (size_t)(end - p) : strlen(p);
        if (linelen > nl && p[nl] == ':') {
            bool same = true;
            for (size_t i = 0; i < nl && same; i++) same = tolower((unsigned char)p[i]) == tolower((unsigned char)name[i]);
            if (same) {
                const char* v = p + nl + 1;
                const char* e = p + linelen;
                while (v < e && (*v == ' ' || *v == '\t')) v++;
                while (e > v && (e[-1] == ' ' || e[-1] == '\t')) e--;
                size_t k = (size_t)(e - v);
                if (k >= cap) k = cap - 1;
                memcpy(out, v, k);
                out[k] = '\0';
                return;
            }
        }
        p = end ? end + 2 : NULL;
    }
}

// Reads the head (to the empty line) and the body (Content-Length). False: the connection is answered and closed.
static bool read_request(net_sock s, McpHttpReq* r) {
    size_t cap = 8192, n = 0;
    char* buf = malloc(cap + 1);
    if (!buf) return false;
    char* head_end = NULL;
    while (!head_end) {
        if (n == cap) {
            respond_text(s, 400, "{\"error\":\"headers too long\"}");
            free(buf);
            return false;
        }
        int k = recv(s, buf + n, (int)(cap - n), 0);
        if (k <= 0) {
            free(buf);
            return false;
        }
        n += (size_t)k;
        buf[n] = '\0';
        head_end = strstr(buf, "\r\n\r\n");
    }
    *head_end = '\0';
    const char* line_end = strstr(buf, "\r\n");
    const char* heads = line_end ? line_end + 2 : "";
    // request line: METHOD SP target SP version
    char target[256] = "";
    if (sscanf(buf, "%7s %255s", r->method, target) != 2) {
        respond_text(s, 400, "{\"error\":\"bad request line\"}");
        free(buf);
        return false;
    }
    char* q = strchr(target, '?');
    if (q) *q = '\0';
    snprintf(r->path, sizeof r->path, "%s", target);
    header_value(heads, "Authorization", r->auth, sizeof r->auth);
    header_value(heads, "Origin", r->origin, sizeof r->origin);
    header_value(heads, "Mcp-Session-Id", r->session, sizeof r->session);
    header_value(heads, "MCP-Protocol-Version", r->protocol, sizeof r->protocol);
    header_value(heads, "Accept", r->accept, sizeof r->accept);
    char cl[32], te[64];
    header_value(heads, "Content-Length", cl, sizeof cl);
    header_value(heads, "Transfer-Encoding", te, sizeof te);
    if (te[0]) { // the clients send a Content-Length; chunked bodies are not read
        respond_text(s, 400, "{\"error\":\"chunked bodies are not supported\"}");
        free(buf);
        return false;
    }
    size_t want = cl[0] ? (size_t)strtoull(cl, NULL, 10) : 0;
    if (want > MCP_BODY_MAX) {
        respond_text(s, 413, "{\"error\":\"request too large\"}");
        free(buf);
        return false;
    }
    char* body = malloc(want + 1);
    if (!body) {
        free(buf);
        return false;
    }
    size_t have = n - (size_t)(head_end + 4 - buf);
    if (have > want) have = want;
    memcpy(body, head_end + 4, have);
    free(buf);
    while (have < want) {
        int k = recv(s, body + have, (int)(want - have > 1u << 20 ? 1u << 20 : want - have), 0);
        if (k <= 0) {
            free(body);
            return false;
        }
        have += (size_t)k;
    }
    body[want] = '\0';
    r->body = body;
    r->len = want;
    return true;
}

static void serve(net_sock s, const char* peer) {
#ifdef _WIN32
    DWORD tmo = 15000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof tmo);
#else
    struct timeval tv = { 15, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#endif
    McpHttpReq r;
    memset(&r, 0, sizeof r);
    if (!read_request(s, &r)) return;
    snprintf(r.peer, sizeof r.peer, "%s", peer);
    lock_enter(&g.lock);
    g.req = r;
    g.serial++;
    uint32_t mine = g.serial;
    g.state = ST_WAITING;
    g.body = NULL;
    lock_leave(&g.lock);
    if (g.wake) g.wake();
    double t0 = now_s(), taken_at = 0;
    for (;;) {
        lock_enter(&g.lock);
        int st = g.state;
        if (st == ST_REPLIED && g.serial == mine) {
            int status = g.status;
            char type[64], session[80];
            snprintf(type, sizeof type, "%s", g.content_type);
            snprintf(session, sizeof session, "%s", g.session);
            char* body = g.body;
            size_t len = g.len;
            g.body = NULL;
            g.state = ST_IDLE;
            lock_leave(&g.lock);
            respond(s, status, type[0] ? type : NULL, body, len, session);
            free(body);
            return;
        }
        double t = now_s();
        if (st == ST_TAKEN && taken_at == 0) taken_at = t;
        bool give_up = g.stop || (st == ST_WAITING && t - t0 > g.untaken_s) || (st == ST_TAKEN && t - taken_at > g.taken_s);
        if (give_up) {
            if (st == ST_WAITING) free(g.req.body); // never taken: still ours
            g.req.body = NULL;
            g.state = ST_IDLE; // a late reply finds another serial (or none) and is dropped
            g.serial++;
            lock_leave(&g.lock);
            respond_text(s, 503, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32000,\"message\":\"Tlender is busy (a modal "
                                 "tool, a dialog or a long task): try again\"}}");
            return;
        }
        lock_leave(&g.lock);
        nap_ms(1);
    }
}

#ifdef _WIN32
static DWORD WINAPI server_main(LPVOID arg)
#else
static void* server_main(void* arg)
#endif
{
    (void)arg;
    while (!g.stop) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(g.listener, &set);
        struct timeval tv = { 0, 200000 };
        int ready = select((int)g.listener + 1, &set, NULL, NULL, &tv);
        if (ready <= 0) continue;
        struct sockaddr_storage from;
        socklen_t flen = sizeof from;
        net_sock c = accept(g.listener, (struct sockaddr*)&from, &flen);
        if (c == NET_BAD) continue;
        char peer[48] = "";
        if (from.ss_family == AF_INET) inet_ntop(AF_INET, &((struct sockaddr_in*)&from)->sin_addr, peer, sizeof peer);
        serve(c, peer);
#ifdef _WIN32
        shutdown(c, SD_SEND);
#else
        shutdown(c, SHUT_WR);
#endif
        net_close(c);
    }
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

bool mcp_net_start(int port, bool lan, char* err, size_t err_cap) {
    mcp_net_stop();
    ensure_lock();
    if (err && err_cap) err[0] = '\0';
    if (!net_up()) {
        if (err) snprintf(err, err_cap, "sockets unavailable");
        return false;
    }
    net_sock l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (l == NET_BAD) {
        if (err) snprintf(err, err_cap, "socket");
        return false;
    }
#ifdef _WIN32
    BOOL excl = TRUE; // nobody else may bind the same port while we listen
    setsockopt(l, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof excl);
#else
    int one = 1;
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#endif
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(lan ? INADDR_ANY : INADDR_LOOPBACK);
    if (bind(l, (struct sockaddr*)&a, sizeof a) != 0 || listen(l, 16) != 0) {
        if (err) snprintf(err, err_cap, "port %d in use", port);
        net_close(l);
        return false;
    }
    socklen_t al = sizeof a;
    getsockname(l, (struct sockaddr*)&a, &al);
    g.port = ntohs(a.sin_port);
    g.listener = l;
    g.stop = 0;
    g.state = ST_IDLE;
#ifdef _WIN32
    g.thread = CreateThread(NULL, 0, server_main, NULL, 0, NULL);
    bool ok = g.thread != NULL;
#else
    bool ok = pthread_create(&g.thread, NULL, server_main, NULL) == 0;
    g.has_thread = ok;
#endif
    if (!ok) {
        net_close(l);
        g.listener = NET_BAD;
        if (err) snprintf(err, err_cap, "thread");
        return false;
    }
    g.running = true;
    return true;
}

void mcp_net_stop(void) {
    if (!g.running) return;
    g.stop = 1;
#ifdef _WIN32
    WaitForSingleObject(g.thread, INFINITE);
    CloseHandle(g.thread);
    g.thread = NULL;
#else
    if (g.has_thread) pthread_join(g.thread, NULL);
    g.has_thread = false;
#endif
    net_close(g.listener);
    g.listener = NET_BAD;
    g.running = false;
    lock_enter(&g.lock);
    free(g.body);
    g.body = NULL;
    if (g.state == ST_WAITING) free(g.req.body);
    g.req.body = NULL;
    g.state = ST_IDLE;
    lock_leave(&g.lock);
}

bool mcp_net_take(McpHttpReq* out, uint32_t* serial) {
    if (!g.lock_ready) return false;
    bool got = false;
    lock_enter(&g.lock);
    if (g.state == ST_WAITING) {
        *out = g.req;
        g.req.body = NULL; // the taker's now
        *serial = g.serial;
        g.state = ST_TAKEN;
        got = true;
    }
    lock_leave(&g.lock);
    return got;
}

void mcp_net_reply(uint32_t serial, int status, const char* content_type, char* body, size_t len, const char* session) {
    if (!g.lock_ready) {
        free(body);
        return;
    }
    lock_enter(&g.lock);
    if (g.state == ST_TAKEN && g.serial == serial) {
        g.status = status;
        snprintf(g.content_type, sizeof g.content_type, "%s", content_type ? content_type : "");
        snprintf(g.session, sizeof g.session, "%s", session ? session : "");
        g.body = body;
        g.len = body ? len : 0;
        g.state = ST_REPLIED;
        body = NULL;
    }
    lock_leave(&g.lock);
    free(body); // the server thread gave up on it
}

// --- The client -----------------------------------------------------------------------------------------------------

bool mcp_http_post(const char* host, int port, const char* method, const char* path, const char* headers,
                   const char* body, size_t len, McpHttpAnswer* out, int timeout_ms) {
    memset(out, 0, sizeof *out);
    if (!net_up()) return false;
    net_sock s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == NET_BAD) return false;
#ifdef _WIN32
    DWORD tmo = (DWORD)(timeout_ms > 0 ? timeout_ms : 30000);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof tmo);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tmo, sizeof tmo);
#else
    int ms = timeout_ms > 0 ? timeout_ms : 30000;
    struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#endif
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, host && host[0] ? host : "127.0.0.1", &a.sin_addr) != 1 || connect(s, (struct sockaddr*)&a, sizeof a) != 0) {
        net_close(s);
        return false;
    }
    char head[2048];
    int n = snprintf(head, sizeof head, "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\nContent-Length: %zu\r\n%s\r\n",
                     method ? method : "POST", path ? path : "/mcp", port, body ? len : 0, headers ? headers : "");
    bool ok = n > 0 && (size_t)n < sizeof head && send_all(s, head, (size_t)n) && (!body || !len || send_all(s, body, len));
    size_t cap = 1 << 16, got = 0;
    char* buf = ok ? malloc(cap + 1) : NULL;
    while (buf) {
        if (got == cap) {
            char* b = realloc(buf, cap * 2 + 1);
            if (!b) break;
            buf = b;
            cap *= 2;
        }
        int k = recv(s, buf + got, (int)(cap - got), 0);
        if (k <= 0) break;
        got += (size_t)k;
    }
    net_close(s);
    if (!buf) return false;
    buf[got] = '\0';
    char* end = strstr(buf, "\r\n\r\n");
    if (!end || sscanf(buf, "HTTP/%*s %d", &out->status) != 1) {
        free(buf);
        return false;
    }
    *end = '\0';
    header_value(buf, "Mcp-Session-Id", out->session, sizeof out->session);
    header_value(buf, "Content-Type", out->content_type, sizeof out->content_type);
    size_t blen = got - (size_t)(end + 4 - buf);
    out->body = malloc(blen + 1);
    if (out->body) {
        memcpy(out->body, end + 4, blen);
        out->body[blen] = '\0';
        out->len = blen;
    }
    free(buf);
    return true;
}

bool mcp_exe_dir(char* out, size_t cap) {
#ifdef _WIN32
    wchar_t w[1024];
    DWORD n = GetModuleFileNameW(NULL, w, 1024);
    if (!n || n >= 1024) return false;
    while (n && w[n - 1] != L'\\' && w[n - 1] != L'/') n--;
    if (n) w[n - 1] = 0;
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0;
#else
    (void)out, (void)cap;
    return false;
#endif
}
