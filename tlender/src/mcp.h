// The MCP server (Model Context Protocol, https://modelcontextprotocol.io): an AI client (Claude Code, Claude
// Desktop, an IDE...) reads and edits the open scene through tools, and reads the program's reference (api_ref.h) as
// resources. Transport: Streamable HTTP on 127.0.0.1 (mcp_net.h), one JSON answer per POST (no SSE stream); the
// clients that only speak stdio go through tlender_mcp.exe (tlender_mcp_main.c). Off until the user turns it on in
// Preferences > AI; every request carries the token (Authorization: Bearer); a browser page can't reach it (Origin
// checked). The host (app_mcp.c, or the tests) gives the scene and the program's hooks. Main thread. No UI.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io_json.h"
#include "mcp_net.h"

struct Scene;
struct OpContext;

#define MCP_SERVER_VERSION_FALLBACK "dev"
#define MCP_DEFAULT_PORT 47823

enum { MCP_ACCESS_READ = 0, MCP_ACCESS_EDIT = 1 };

// What the program gives the server. Every hook may be NULL (the tests): the tool then says it is unavailable.
typedef struct McpHost {
    struct Scene* scene;
    void* app;
    int access;          // MCP_ACCESS_*
    bool python;         // run_python is offered (edit access and the user's own checkbox)
    char token[96];      // "" refuses every request
    const char* version; // the program's version (serverInfo)
    // An OpContext for the operators (NULL: one with the scene only, as the tests).
    void (*op_context)(void* app, struct OpContext* c);
    // The edit tools may run now (Object Mode, no modal drag, no render of the program running...). False: why.
    bool (*edits_ok)(void* app, char* why, size_t cap);
    // edits_ok refused only because of the interface mode (nothing dragged or running): run_operator then still runs
    // the keymap actions (as the person's keys, TOGGLE_EDIT among them) and data.get; everything else stays refused.
    bool (*only_mode_blocks)(void* app);
    // A mesh slot that no object uses any more after a tool removed its object (object_op join): the program releases its
    // GPU buffers and frees it. NULL (the tests, no renderer): the tool frees the slot itself (mesh_free).
    void (*free_mesh)(void* app, int mesh);
    // One undo step after an edit tool changed something; and taking steps back / forward (the program's).
    void (*undo_push)(void* app, const char* label);
    int (*undo)(void* app, int steps, bool redo, char* msg, size_t cap); // steps done
    void (*changed)(void* app); // the file has unsaved changes now (the window's title)
    // The file: its path ("" never saved), unsaved changes, the interface mode (Object, Edit...) as text.
    const char* (*file_path)(void* app);
    bool (*file_modified)(void* app);
    const char* (*mode_name)(void* app);
    // A picture of the 3D viewport (as drawn, without overlays) or through the scene camera, at most max_size pixels
    // on its longer side. start: false with why. poll: 1 ready (rgba is the caller's), 0 not yet (call again next
    // frame), -1 failed.
    bool (*capture_start)(void* app, int max_size, bool camera, char* err, size_t cap);
    int (*capture_poll)(void* app, uint8_t** rgba, int* w, int* h, char* err, size_t cap);
    // Files: through the program (one undo step for an import; the report is short text).
    bool (*import_file)(void* app, const char* path, char* report, size_t cap);
    bool (*export_file)(void* app, const char* path, bool selected_only, char* report, size_t cap);
    bool (*save_file)(void* app, const char* path, char* msg, size_t cap); // path "": the open file
    // Python (script.h) with the program's guard; out: what it printed, the error.
    bool (*run_python)(void* app, const char* code, char* out, size_t cap);
    // Each tool call, for the log the user sees in Preferences > AI.
    void (*log)(void* app, const char* client, const char* tool, const char* args, bool ok, const char* summary);
} McpHost;

// One tool call in progress (a tool may need several frames: the viewport capture, a render).
typedef struct McpCall {
    McpHost* host;
    const JsonValue* args; // the "arguments" object (an empty one when missing)
    char* text;            // what the tool answers (text content), grown by mcp_printf
    size_t text_len, text_cap;
    uint8_t* png;          // an image content (PNG), malloc'd
    size_t png_len;
    bool error;            // isError: the tool did not do it
    bool changed;          // the scene changed: one undo step at the end
    bool own_undo;         // the tool's work pushed its own undo step (the program's delete, an import)
    char mode_lock[240];   // run_operator outside Object Mode: why the data operators are refused ("": no lock)
    char undo_label[96];
    int frames;            // how many times it was called (pending tools)
    void* state;           // a pending tool's own state (it frees it when done)
} McpCall;

enum { MCP_DONE = 0, MCP_PENDING = 1 };
typedef int (*McpToolFn)(McpCall* c);

typedef struct McpToolInfo {
    const char* name;
    const char* title;
    const char* description;
    const char* input_schema; // JSON Schema text
    bool edits;               // needs edit access
    bool python;              // needs the Python checkbox
    bool destructive;         // annotations: removes data
    McpToolFn fn;
} McpToolInfo;

int mcp_tool_count(void);
const McpToolInfo* mcp_tool_info(int i);
const McpToolInfo* mcp_tool_find(const char* name);

// Tool helpers (mcp_tools.c)
void mcp_printf(McpCall* c, const char* fmt, ...);
void mcp_puts(McpCall* c, const char* s);
int mcp_fail(McpCall* c, const char* fmt, ...); // isError with the message; returns MCP_DONE

// The protocol on one HTTP request: the status, the content type and the answer (malloc'd, NULL for 202). Returns
// MCP_PENDING when a tool needs more frames: mcp_resume each frame until it returns MCP_DONE, then the answer is out.
typedef struct McpAnswer {
    int status;
    char* body;
    size_t len;
    char session[80];
} McpAnswer;
int mcp_handle(McpHost* h, const McpHttpReq* r, McpAnswer* out);
int mcp_resume(McpHost* h, McpAnswer* out);
bool mcp_pending(void);
void mcp_cancel_pending(void); // the server stops: a waiting tool frees its state

// The app's loop: takes the waiting request from the network thread, answers it (now or frames later).
void mcp_serve_tick(McpHost* h);

// The protocol versions this server speaks, newest first, and the instructions sent at initialize.
extern const char* const g_mcp_versions[];
const char* mcp_instructions(void);
// A new random token (64 hex digits).
bool mcp_token_new(char* out, size_t cap);
// Strings for the clients' settings: the URL, a Claude Code command line and the JSON of a client config file.
void mcp_client_url(int port, char* out, size_t cap);
void mcp_client_command(int port, const char* token, char* out, size_t cap);
void mcp_client_json(int port, const char* token, const char* bridge_exe, char* out, size_t cap);
// The client's name (initialize's clientInfo) of the request being handled, for the log.
const char* mcp_current_client(void);
