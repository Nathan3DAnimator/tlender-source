// The reference of the program for an AI (and for people): every operator with its arguments, the keymap actions,
// the Data API paths, the node types with their sockets, the modifiers with their settings, the file formats, the MCP
// tools and worked examples, generated from the code at run time (so it never drifts from what the program does).
// Searched by the MCP tool search_api, read as MCP resources (tlender://api/...), written as Markdown and JSON by
// `tlender.exe --api-reference <folder>` and by Preferences > AI. Always in English (the language of the ids and of
// Blender's names the AI knows). No UI.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum ApiKind {
    API_TOOL = 0,   // an MCP tool (mcp.c)
    API_OPERATOR,   // an operator with arguments (op_registry.h), run by the run_operator tool
    API_ACTION,     // a keymap action (an operator without arguments that runs as its key over the 3D viewport)
    API_PROPERTY,   // a Data API path (data_api.h), read by get_data and written by set_data
    API_NODE,       // a node type (nodes.h) with its sockets
    API_MODIFIER,   // a modifier type (modifier.h) with its settings
    API_FORMAT,     // a file format (io_formats.h)
    API_EXAMPLE,    // a worked example: the tool calls of a whole task
    API_KIND_COUNT
} ApiKind;

typedef struct ApiEntry {
    int kind;      // ApiKind
    char* id;      // "object.add", "GROUP", "objects[].location", "ShaderNodeBsdfPrincipled", "SUBSURF", "fbx"
    char* title;   // a short name ("Add Object")
    char* summary; // one line: what a search shows
    char* detail;  // everything (arguments, sockets, settings); may equal the summary
} ApiEntry;

// The entries (built on first use, again when operators were registered since). Main thread.
int api_ref_count(void);
const ApiEntry* api_ref_at(int i);
const ApiEntry* api_ref_find(const char* id);     // exact id (any case), then "kind:id"
const char* api_kind_name(int kind);               // "tool", "operator", "action", "property", "node", "modifier"...
int api_kind_from_name(const char* name);          // -1 unknown
void api_ref_invalidate(void);
void api_ref_free(void);

// The best entries for a query (words in any order, accents and case ignored; the id counts most). kind -1: every
// kind. Returns how many went into out.
int api_ref_search(const char* query, int kind, const ApiEntry** out, int cap);

// The whole reference as Markdown (kind -1) or one part of it, and as JSON. malloc'd, NUL-terminated.
char* api_ref_markdown(int kind);
char* api_ref_json(void);
// tlender_api.md and tlender_api.json in a folder. False with the reason in err.
bool api_ref_write_files(const char* dir, char* err, size_t err_cap);
// A short overview: what each part has and how to look things up (the MCP server's index resource).
char* api_ref_overview(void);
