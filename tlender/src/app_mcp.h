// The MCP server in the app (mcp.h): started and stopped by Preferences > AI, fed by the main loop, with the log of
// what the AI did (ui_mcp.c draws the section).
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct App App;

void app_mcp_init(App* app);     // after the preferences: starts when they say so
void app_mcp_tick(App* app);     // every frame: the waiting request answered (or a pending tool resumed)
void app_mcp_shutdown(App* app); // the server stopped, a pending tool cancelled
// The preferences changed (on/off, port, network, token): restarts or stops the server as needed.
void app_mcp_apply(App* app);
bool app_mcp_running(void);
int app_mcp_port(void);
const char* app_mcp_error(void); // why the last start failed ("" when it did not)
int app_mcp_requests(void);      // requests answered since the start
// The log: the newest first. Each line: "hh:mm:ss client tool ok/failed args -> summary".
int app_mcp_log_count(void);
const char* app_mcp_log_line(int i);
void app_mcp_log_clear(void);
// The bridge for the stdio clients next to the program (tlender_mcp.exe), "" when it is not there.
const char* app_mcp_bridge_path(void);
