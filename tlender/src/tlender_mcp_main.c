// tlender_mcp.exe: the bridge of the AI clients that only start a program and talk JSON-RPC on its stdin / stdout
// (MCP's stdio transport: Claude Desktop, some editors) to the MCP server of a running Tlender (Streamable HTTP on
// 127.0.0.1, mcp.h). One message per line each way. The port and the token come from the command line
// (--port N --token T), the environment (TLENDER_MCP_PORT, TLENDER_MCP_TOKEN) or Tlender's own preferences
// (%APPDATA%\Tlender\userpref.ini, the [ai] lines that Preferences > AI writes). When Tlender restarts, the bridge
// starts a new session by itself (it repeats the client's initialize). Nothing here but the bridge: the program does
// the work.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mcp_net.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static int g_port = 47823; // MCP_DEFAULT_PORT
static char g_token[128];
static char g_session[80];
static char* g_init;   // the client's initialize, repeated for a new session
static char* g_inited; // and its notifications/initialized

static void read_prefs(void) {
    const char* appdata = getenv("APPDATA");
    char path[1024];
    if (appdata && appdata[0]) snprintf(path, sizeof path, "%s\\Tlender\\userpref.ini", appdata);
    else {
        const char* home = getenv("HOME");
        if (!home) return;
        snprintf(path, sizeof path, "%s/.config/tlender/userpref.ini", home);
    }
    FILE* f = fopen(path, "rb");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char* nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        if (!strncmp(line, "mcp_port = ", 11)) g_port = atoi(line + 11);
        else if (!strncmp(line, "mcp_token = ", 12)) snprintf(g_token, sizeof g_token, "%s", line + 12);
    }
    fclose(f);
}

// A line of any length from stdin (malloc'd, without the end of line); NULL at the end.
static char* read_line(void) {
    size_t cap = 4096, n = 0;
    char* buf = malloc(cap);
    if (!buf) return NULL;
    int ch;
    while ((ch = getchar()) != EOF && ch != '\n') {
        if (n + 2 > cap) {
            char* b = realloc(buf, cap * 2);
            if (!b) break;
            buf = b;
            cap *= 2;
        }
        buf[n++] = (char)ch;
    }
    if (ch == EOF && n == 0) {
        free(buf);
        return NULL;
    }
    if (n && buf[n - 1] == '\r') n--;
    buf[n] = '\0';
    return buf;
}

// The top-level "id" of a message as raw JSON ("7", "\"abc\""), "" when it has none (a notification).
static void message_id(const char* m, char* out, size_t cap) {
    out[0] = '\0';
    int depth = 0;
    bool in_str = false;
    for (const char* p = m; *p; p++) {
        if (in_str) {
            if (*p == '\\' && p[1]) p++;
            else if (*p == '"') in_str = false;
            continue;
        }
        if (*p == '{' || *p == '[') depth++;
        else if (*p == '}' || *p == ']') depth--;
        else if (*p == '"') {
            if (depth == 1 && !strncmp(p, "\"id\"", 4)) {
                const char* v = p + 4;
                while (*v == ' ' || *v == ':') v++;
                const char* e = v;
                if (*e == '"') {
                    e++;
                    while (*e && *e != '"') e += *e == '\\' && e[1] ? 2 : 1;
                    if (*e) e++;
                } else
                    while (*e && *e != ',' && *e != '}' && *e != ' ') e++;
                size_t k = (size_t)(e - v);
                if (k >= cap) k = cap - 1;
                memcpy(out, v, k);
                out[k] = '\0';
                return;
            }
            in_str = true;
        }
    }
}

static bool post(const char* body, McpHttpAnswer* a) {
    char headers[512];
    int n = snprintf(headers, sizeof headers, "Content-Type: application/json\r\nAccept: application/json, text/event-stream\r\nAuthorization: Bearer %s\r\n",
                     g_token);
    if (g_session[0]) snprintf(headers + n, sizeof headers - (size_t)n, "Mcp-Session-Id: %s\r\n", g_session);
    return mcp_http_post("127.0.0.1", g_port, "POST", "/mcp", headers, body, strlen(body), a, 15 * 60 * 1000);
}

static void reply_error(const char* id, const char* why) {
    if (!id[0]) return; // a notification gets no answer
    printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":-32000,\"message\":\"%s\"}}\n", id, why);
    fflush(stdout);
}

static char* str_dup(const char* s) {
    size_t n = strlen(s);
    char* d = malloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}

// A new session with the client's own initialize (Tlender restarted). True when it answered.
static bool reinitialize(void) {
    if (!g_init) return false;
    g_session[0] = '\0';
    McpHttpAnswer a;
    if (!post(g_init, &a) || a.status != 200) {
        free(a.body);
        return false;
    }
    snprintf(g_session, sizeof g_session, "%s", a.session);
    free(a.body);
    if (g_inited && post(g_inited, &a)) free(a.body);
    return true;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    read_prefs();
    const char* e = getenv("TLENDER_MCP_PORT");
    if (e && atoi(e) > 0) g_port = atoi(e);
    e = getenv("TLENDER_MCP_TOKEN");
    if (e && e[0]) snprintf(g_token, sizeof g_token, "%s", e);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--port") && i + 1 < argc) g_port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--token") && i + 1 < argc) snprintf(g_token, sizeof g_token, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--help")) {
            fprintf(stderr, "tlender_mcp [--port N] [--token T]: MCP stdio <-> the MCP server of a running Tlender (Preferences > AI)\n");
            return 0;
        }
    }
    char* line;
    while ((line = read_line()) != NULL) {
        if (!line[0]) {
            free(line);
            continue;
        }
        char id[128];
        message_id(line, id, sizeof id);
        bool is_init = strstr(line, "\"method\":\"initialize\"") || strstr(line, "\"method\": \"initialize\"");
        if (is_init) {
            free(g_init);
            g_init = str_dup(line);
            g_session[0] = '\0';
        } else if (strstr(line, "notifications/initialized")) {
            free(g_inited);
            g_inited = str_dup(line);
        }
        McpHttpAnswer a;
        bool got = post(line, &a);
        if (got && a.status == 404 && !is_init) { // the session is gone (Tlender restarted): a new one, then again
            free(a.body);
            got = reinitialize() && post(line, &a);
        }
        if (!got) reply_error(id, "Tlender is not running, or its MCP server is off (Tlender: Preferences > AI)");
        else {
            if (a.session[0]) snprintf(g_session, sizeof g_session, "%s", a.session);
            if (a.status == 200 && a.body && a.len) {
                fwrite(a.body, 1, a.len, stdout);
                if (a.body[a.len - 1] != '\n') fputc('\n', stdout);
                fflush(stdout);
            } else if (a.status == 401) reply_error(id, "wrong token: Tlender's Preferences > AI has the token (or run tlender_mcp --token T)");
            else if (a.status == 503) reply_error(id, "Tlender is busy (a dialog or a long task): try again");
            else if (a.status != 202 && a.status != 200) {
                char why[160];
                snprintf(why, sizeof why, "Tlender answered HTTP %d", a.status);
                reply_error(id, why);
            }
            free(a.body);
        }
        free(line);
    }
    if (g_session[0]) { // the session ends with the client
        McpHttpAnswer a;
        char headers[300];
        snprintf(headers, sizeof headers, "Authorization: Bearer %s\r\nMcp-Session-Id: %s\r\n", g_token, g_session);
        if (mcp_http_post("127.0.0.1", g_port, "DELETE", "/mcp", headers, NULL, 0, &a, 3000)) free(a.body);
    }
    return 0;
}
