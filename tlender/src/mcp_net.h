// The MCP server's HTTP side (mcp.h has the protocol): one thread that listens on 127.0.0.1 (or every address of the
// machine when the user allows the local network), reads one HTTP/1.1 request per connection and hands it to the
// program's main thread, which answers when it can (the scene is not thread safe). One request at a time: the others
// wait in the listen queue. Connection: close after each answer. Its own unit: winsock2.h clashes with the app's
// headers. No UI.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct McpHttpReq {
    char method[8];     // "POST", "GET", "DELETE", "OPTIONS"
    char path[128];     // "/mcp" (the query string cut)
    char auth[320];     // Authorization
    char origin[200];   // Origin ("" when the client sent none: not a browser)
    char session[80];   // Mcp-Session-Id
    char protocol[32];  // MCP-Protocol-Version
    char accept[160];   // Accept
    char peer[48];      // the client's address ("127.0.0.1")
    char* body;         // malloc'd, NUL-terminated (the taker frees it)
    size_t len;
} McpHttpReq;

// Starts listening (stops a running server first). port 0: any free port (the tests; mcp_net_port says which).
bool mcp_net_start(int port, bool lan, char* err, size_t err_cap);
void mcp_net_stop(void);
bool mcp_net_running(void);
int mcp_net_port(void);
// Called from the server thread when a request waits (the app wakes its event loop: glfwPostEmptyEvent).
void mcp_net_set_wake(void (*wake)(void));

// Main thread: the request waiting, if any (true: *out filled, its body is the caller's; *serial names it for the
// reply). Then mcp_net_reply, at once or frames later (a viewport capture). body is taken (malloc'd or NULL);
// content_type NULL: application/json; session: an Mcp-Session-Id header to send ("" or NULL: none).
bool mcp_net_take(McpHttpReq* out, uint32_t* serial);
void mcp_net_reply(uint32_t serial, int status, const char* content_type, char* body, size_t len, const char* session);
// How long the server thread waits for the main thread: a request not taken in time gets 503; one taken gets up to
// the long limit (a render).
void mcp_net_set_timeouts(double untaken_s, double taken_s);

// A tiny HTTP client to 127.0.0.1 for the tests and the stdio bridge (POST with headers, the answer's status, body
// and Mcp-Session-Id). False when nothing answered.
typedef struct McpHttpAnswer {
    int status;
    char* body; // malloc'd, NUL-terminated
    size_t len;
    char session[80];
    char content_type[80];
} McpHttpAnswer;
bool mcp_http_post(const char* host, int port, const char* method, const char* path, const char* headers,
                   const char* body, size_t len, McpHttpAnswer* out, int timeout_ms);

// The folder of the running executable (UTF-8, no slash at the end). False where unknown (Android).
bool mcp_exe_dir(char* out, size_t cap);
