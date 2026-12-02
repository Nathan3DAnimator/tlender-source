// The MCP server's protocol (mcp.h): JSON-RPC 2.0 over Streamable HTTP, the sessions, the token, the tools and the
// resources. The tools themselves are in mcp_tools.c.
#include "mcp.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api_ref.h"
#include "crashlog.h"
#include "platform.h"
#include "usage.h"

const char* const g_mcp_versions[] = { "2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05", NULL };

const char* mcp_instructions(void) {
    return "Tlender is a 3D program (Blender's conventions: meters, Z up, Blender's names for operators, modifiers and "
           "nodes). Start with scene_overview; list_objects, get_object and get_data read more. Before guessing, use search_api "
           "(then get_api for the arguments): MCP tools, operators, keymap actions, Data API paths, node types, modifiers, file "
           "formats, examples. Tool rotations are degrees, colors linear RGB 0..1; "
           "evaluate does unit math. Edit tools need Object Mode (outside it run_operator still runs keymap actions, e.g. "
           "TOGGLE_EDIT, and data.get); each call is one undo step (\"AI: <tool>\"), undo takes it back. "
           "\n"
           // each guide: the order of work and what trips an AI up
           "OBJECTS: create_object (mesh sizes, segments; look_at aims cameras and lights), transform_objects, delete_objects, "
           "move_to_collection (parent nests). get_data/set_data read and write Data API paths, also scene.camera and "
           "scene.render.exposure, view_transform, look. add_modifier/set_modifier (MIRROR, SUBSURF, BEVEL, BOOLEAN with "
           "settings {object: name}; apply, remove). object_op by names: duplicate (answers the new names; linked shares "
           "the mesh), join (into), separate (mode selected after mesh_select, material, loose), origin, apply_transform.\n"
           "MODELING, in this order: 1) create_mesh the base shape (vertices and faces in one call; faces counter-clockwise seen "
           "from outside), or create_object, or an existing mesh; get_mesh reads it (summary, then pages). 2) mesh_op shapes it "
           "(extrude, inset, bevel, loopcut...), set_mesh_verts moves points, set_mesh_data marks sharp edges, seams, creases, "
           "smooth and material slots, weighted_normal (hard surface); mesh_select only to keep a selection. 3) measure (closed, flipped edges, negative volume = "
           "inside out; mesh_op recalc_normals fixes) and raycast to find a face. 4) uv_unwrap when the shape is done; set_uv to "
           "place corners by hand. 5) set_world (color, strength, sky_preset, transparent) or edit_world for the light around. "
           "6) render_view from several sides. Sculpting: sculpt_stroke, sculpt_mask, sculpt_filter; "
           "remesh makes even voxels (new indices; UVs and weights are lost).\n"
           "RIG AND ANIMATION, in this order: 1) create_bones inside the mesh (create:true makes the armature); get_bones. "
           "Model and rig one side only, named .L: roll_to aims each bone's Z, collection groups bones, symmetrize:\"+x\" makes "
           "the .R side. "
           "2) bind_mesh (automatic weights). 3) set_weights fixes them; get_weights reads; mirror or mirror_all copies weights "
           "to the other side; active:true picks the active group. 4) set_pose to test the deformation, "
           "then reset. 5) set_keys writes many keys on a channel, or set_pose key:true per pose; objects: insert_keyframes; "
           "shape_keys adds shapes (set_keys channel shape_key:<name>); get_keys and get_animation read, edit_keys changes; "
           "set_frame sets frame, range, fps. 6) render_view with \"frame\" checks poses. A posed channel that has keys goes "
           "back to them on a frame change unless keyed. constraints (bones, or objects without bone; get_constraints reads) "
           "adds IK and copy, limit, track, stretch, child of: IK goes on the last bone (forearm, shin) with chain 2 and a "
           "target_bone with no parent in the chain; pole_bone aims the knee (try pole_angle -90, 90, 180). A dependency "
           "cycle is refused. custom_props makes switches and sliders on a control bone "
           "(get_custom_props reads). 7) drivers makes any property follow others, many per call (get_drivers shows values "
           "and errors). IK/FK switch: custom_props ik_fk, then a driver on constraint:IK.influence reading prop:ik_fk. "
           "Shape keys: shape_key:<name>. In "
           "drivers angles are radians (radians() in expr). 8) bone_shapes gives the controls shapes and colors, many bones "
           "per call (get_bone_shapes reads; renders never show bones).\n"
           "SHADING, in this order: 1) create_material (Principled; assign_to), assign_material for other objects or slots "
           "(faces take a slot by set_mesh_data materials). 2) edit_material (get_material first): nodes by their unique names, "
           "links as pairs [\"A.Out\",\"B.In\"], any Principled input; all or nothing (one bad entry changes nothing). Node data by "
           "node name: value (RGB, Value, Normal), ramp (Color Ramp stops [pos,r,g,b,a]), curves ([curve,x,y,handle]), "
           "attribute (the Attribute node's name); edit_world takes the same, get_material world:true reads the World. 3) uv_unwrap before any image. 4) texture_create, "
           "texture_layer for layers; get_texture checks; bake_maps bakes ao, curvature.... 5) paint strokes; decal puts a PNG sent inline or a text; own "
           "picture: image_create, then add_nodes ShaderNodeTexImage \"image\". 6) "
           "render_view while working, with lights (create_object type=light, light_type, energy; size by set_data) and a camera with look_at, set_data scene.camera "
           "(cuts and camera markers come first); render_image shoots through it, "
           "capture_viewport for the window.\n"
           "EDGE WEAR: Geometry Pointiness (flat 0.5, convex above; per vertex: subdivide) -> Color Ramp.\n"
           "SHARED LOOKS, node groups: create_node_group, edit_node_group (nodes, \"Group Input.X\" to \"Group Output.Y\"), "
           "then add_nodes {type:ShaderNodeGroup, group} in edit_material / edit_world; an edit changes all users. "
           "get_node_group, list_node_groups, remove_node_group.\n"
           "Nodes with no effect in renders: Ambient Occlusion, Bevel and Wireframe.\n"
           "CAMERA, LIGHT, RENDER: set_data paths (search_api kind=property): a camera's data.lens, data.dof.use_dof / "
           "focus_object / aperture_fstop; a light's data.exposure, temperature, shape, size...; scene.render.* (samples, "
           "bounces, denoise). render_image has depth of field (render_view none): whole picture small, then \\\"region\\\" "
           "windows 1:1.\n"
           "TRAPS: indices change when the topology does. Send the \"topo\" of your last read with any indices (a stale one is "
           "refused: call get_mesh again). mesh_op answers \"stable\" {verts, faces}: false means read them again; edge indices "
           "are never kept by mesh_op; use \"created\". The selection lives on the vertices, so a faces or edges list may take "
           "others along (implied_faces): mesh_op refuses that without allow_implied. In set_uv \"start\" is a face corner, not a "
           "face or vertex: face f starts at the sum of the sizes of the faces before it, and corners shift when faces change. "
           "measure, raycast and get_mesh see the base mesh (no modifiers, no armature); render_view shows them, and get_mesh "
           "and measure with evaluated:true read the result. Writes to a "
           "Multires mesh are refused. A mesh in \"shared_with\" changes every object that uses it. A sky_preset replaces the "
           "World's tree and sets the render exposure (set_data scene.render.exposure brings it back). The modeling and World "
           "tools take never a file path: send your own HDRI with image_create hdr_base64 (.hdr / .exr, at most 8 MB, "
           "2048 x 2048 pixels in all), then edit_world adds ShaderNodeTexEnvironment with that \"image\".\n"
           "FILES, only when the user asks: import_file, export_file, save_file. run_python only if the user allowed it.";
}

// --- Sessions ---------------------------------------------------------------------------------------------------------

#define MCP_SESSIONS 8
static struct {
    char id[40];
    char client[64];
} s_sessions[MCP_SESSIONS];
static int s_session_next;
static char s_client[64];

const char* mcp_current_client(void) { return s_client[0] ? s_client : "?"; }

static int session_find(const char* id) {
    for (int i = 0; id && id[0] && i < MCP_SESSIONS; i++)
        if (strcmp(s_sessions[i].id, id) == 0) return i;
    return -1;
}

static bool random_hex(char* out, size_t cap, int uuids) {
    size_t n = 0;
    for (int u = 0; u < uuids; u++) {
        char id[64];
        if (!usage_uuid_new(id, sizeof id)) return false;
        for (const char* p = id; *p && n + 1 < cap; p++)
            if (*p != '-') out[n++] = *p;
    }
    out[n] = '\0';
    return n > 0;
}

bool mcp_token_new(char* out, size_t cap) { return random_hex(out, cap, 2); }

void mcp_client_url(int port, char* out, size_t cap) { snprintf(out, cap, "http://127.0.0.1:%d/mcp", port); }

void mcp_client_command(int port, const char* token, char* out, size_t cap) {
    snprintf(out, cap, "claude mcp add --transport http tlender http://127.0.0.1:%d/mcp --header \"Authorization: Bearer %s\"", port,
             token ? token : "");
}

void mcp_client_json(int port, const char* token, const char* bridge_exe, char* out, size_t cap) {
    if (bridge_exe && bridge_exe[0]) { // the stdio bridge: the clients that start a program (Claude Desktop)
        char exe[600];
        size_t n = 0;
        for (const char* p = bridge_exe; *p && n + 2 < sizeof exe; p++) {
            if (*p == '\\' || *p == '"') exe[n++] = '\\';
            exe[n++] = *p;
        }
        exe[n] = '\0';
        snprintf(out, cap, "{\n  \"mcpServers\": {\n    \"tlender\": {\n      \"command\": \"%s\",\n      \"args\": []\n    }\n  }\n}", exe);
        return;
    }
    snprintf(out, cap,
             "{\n  \"mcpServers\": {\n    \"tlender\": {\n      \"type\": \"http\",\n      \"url\": \"http://127.0.0.1:%d/mcp\",\n"
             "      \"headers\": { \"Authorization\": \"Bearer %s\" }\n    }\n  }\n}",
             port, token ? token : "");
}

// --- Answers -------------------------------------------------------------------------------------------------------

static void answer(McpAnswer* out, int status, JsonWriter* w) {
    out->status = status;
    out->body = w ? w->buf : NULL;
    out->len = w ? w->len : 0;
    if (w && w->fail) {
        jw_free(w);
        out->status = 500;
        out->body = NULL;
        out->len = 0;
    }
}

static void answer_text(McpAnswer* out, int status, const char* json) {
    size_t n = strlen(json);
    out->status = status;
    out->body = malloc(n + 1);
    if (out->body) memcpy(out->body, json, n + 1);
    out->len = out->body ? n : 0;
}

static void rpc_begin(JsonWriter* w, const char* id_raw) {
    jw_init(w);
    jw_obj_begin(w);
    jw_kstr(w, "jsonrpc", "2.0");
    jw_key(w, "id");
    jw_raw(w, id_raw && id_raw[0] ? id_raw : "null");
}

static void rpc_error(McpAnswer* out, const char* id_raw, int code, const char* msg) {
    JsonWriter w;
    rpc_begin(&w, id_raw);
    jw_key(&w, "error");
    jw_obj_begin(&w);
    jw_kint(&w, "code", code);
    jw_kstr(&w, "message", msg);
    jw_obj_end(&w);
    jw_obj_end(&w);
    answer(out, 200, &w);
}

static void id_text(const JsonValue* id, char* out, size_t cap) {
    out[0] = '\0';
    if (!id) return;
    if (id->type == JSON_NUMBER) snprintf(out, cap, "%.17g", id->num);
    else if (id->type == JSON_STRING) {
        JsonWriter w;
        jw_init(&w);
        jw_str(&w, id->str);
        if (!w.fail && w.len < cap) snprintf(out, cap, "%s", w.buf);
        jw_free(&w);
    } else snprintf(out, cap, "null");
}

// --- Base64 --------------------------------------------------------------------------------------------------------

static char* base64(const uint8_t* in, size_t n) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char* out = malloc(4 * ((n + 2) / 3) + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = T[v >> 18 & 63];
        out[o++] = T[v >> 12 & 63];
        out[o++] = i + 1 < n ? T[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = '\0';
    return out;
}

// --- Tools ---------------------------------------------------------------------------------------------------------

static bool tool_allowed(const McpHost* h, const McpToolInfo* t) {
    if (t->edits && h->access < MCP_ACCESS_EDIT) return false;
    if (t->python && !h->python) return false;
    return true;
}

static void write_tools(JsonWriter* w, const McpHost* h) {
    jw_key(w, "tools");
    jw_arr_begin(w);
    for (int i = 0; i < mcp_tool_count(); i++) {
        const McpToolInfo* t = mcp_tool_info(i);
        if (!tool_allowed(h, t)) continue;
        jw_obj_begin(w);
        jw_kstr(w, "name", t->name);
        jw_kstr(w, "title", t->title);
        jw_kstr(w, "description", t->description);
        jw_key(w, "inputSchema");
        jw_raw(w, t->input_schema);
        jw_key(w, "annotations");
        jw_obj_begin(w);
        jw_kbool(w, "readOnlyHint", !t->edits);
        if (t->edits) jw_kbool(w, "destructiveHint", t->destructive);
        jw_kbool(w, "openWorldHint", false);
        jw_obj_end(w);
        jw_obj_end(w);
    }
    jw_arr_end(w);
}

static struct {
    bool active;
    McpCall call;
    const McpToolInfo* tool;
    JsonDoc doc;
    JsonValue empty;
    char id[96];
    char args[240]; // for the log
    char session[80];
    uint32_t serial; // mcp_serve_tick's request
    double t0;       // when the tool call came (its duration in the log)
} P;

static void call_free(McpCall* c) {
    free(c->text);
    free(c->png);
    memset(c, 0, sizeof *c);
}

// The JSON-RPC answer of a finished tool call, the undo step and the log.
static void finish_call(McpHost* h, McpAnswer* out) {
    McpCall* c = &P.call;
    if (c->changed && !c->own_undo && !c->error && h->undo_push) {
        char label[128];
        snprintf(label, sizeof label, "AI: %s", c->undo_label[0] ? c->undo_label : P.tool->name);
        h->undo_push(h->app, label);
    }
    if ((c->changed || c->own_undo) && h->changed) h->changed(h->app);
    // tlender.log: the tool and how long it took, never its arguments nor what it read or wrote
    tl_log(TL_LOG_INFO, "MCP: %s %s em %.0f ms (%d quadros)", P.tool->name, c->error ? "falhou" : "ok",
           (tl_time_seconds() - P.t0) * 1000.0, c->frames);
    if (h->log) {
        char sum[200];
        snprintf(sum, sizeof sum, "%.*s", 180, c->text ? c->text : "");
        for (char* p = sum; *p; p++)
            if (*p == '\n' || *p == '\r') *p = ' ';
        h->log(h->app, mcp_current_client(), P.tool->name, P.args, !c->error, sum);
    }
    JsonWriter w;
    rpc_begin(&w, P.id);
    jw_key(&w, "result");
    jw_obj_begin(&w);
    jw_key(&w, "content");
    jw_arr_begin(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "type", "text");
    jw_kstr(&w, "text", c->text ? c->text : (c->error ? "failed" : "ok"));
    jw_obj_end(&w);
    if (c->png && c->png_len) {
        char* b = base64(c->png, c->png_len);
        if (b) {
            jw_obj_begin(&w);
            jw_kstr(&w, "type", "image");
            jw_kstr(&w, "data", b);
            jw_kstr(&w, "mimeType", "image/png");
            jw_obj_end(&w);
            free(b);
        }
    }
    jw_arr_end(&w);
    jw_kbool(&w, "isError", c->error);
    jw_obj_end(&w);
    jw_obj_end(&w);
    answer(out, 200, &w);
    snprintf(out->session, sizeof out->session, "%s", P.session);
    call_free(c);
    json_free(&P.doc);
    P.active = false;
    P.tool = NULL;
}

static int tools_call(McpHost* h, const JsonValue* params, McpAnswer* out) {
    const char* name = json_get_str(params, "name", "");
    const McpToolInfo* t = mcp_tool_find(name);
    if (!t) {
        rpc_error(out, P.id, -32602, "unknown tool (tools/list has them)");
        json_free(&P.doc);
        return MCP_DONE;
    }
    P.tool = t;
    P.t0 = tl_time_seconds();
    memset(&P.call, 0, sizeof P.call);
    McpCall* c = &P.call;
    c->host = h;
    const JsonValue* args = json_get(params, "arguments");
    memset(&P.empty, 0, sizeof P.empty);
    P.empty.type = JSON_OBJECT;
    c->args = args && args->type == JSON_OBJECT ? args : &P.empty;
    { // a short copy of the arguments for the log
        JsonWriter w;
        jw_init(&w);
        if (args) {
            // re-serialize compactly: strings and numbers as they came are enough for the log
            jw_obj_begin(&w);
            for (uint32_t i = 0; args->type == JSON_OBJECT && i < args->count; i++) {
                const JsonMember* m = &args->members[i];
                jw_key(&w, m->key);
                if (m->value.type == JSON_STRING) jw_str(&w, m->value.str);
                else if (m->value.type == JSON_NUMBER) jw_float(&w, m->value.num);
                else if (m->value.type == JSON_TRUE || m->value.type == JSON_FALSE) jw_bool(&w, m->value.type == JSON_TRUE);
                else jw_str(&w, m->value.type == JSON_ARRAY ? "[...]" : "{...}");
            }
            jw_obj_end(&w);
        }
        snprintf(P.args, sizeof P.args, "%s", !w.fail && w.buf ? w.buf : "");
        jw_free(&w);
    }
    if (!tool_allowed(h, t)) {
        mcp_fail(c, t->python ? "Python is off: the user can allow it in Tlender's Preferences > AI"
                              : "Tlender's AI access is read only: the user can allow editing in Preferences > AI");
        finish_call(h, out);
        return MCP_DONE;
    }
    char why[240] = "";
    if (t->edits && h->edits_ok && !h->edits_ok(h->app, why, sizeof why)) {
        if (strcmp(t->name, "run_operator") == 0 && h->only_mode_blocks && h->only_mode_blocks(h->app)) {
            // the person's keys (leaving the mode too) and reading; the tool refuses the rest line by line
            snprintf(c->mode_lock, sizeof c->mode_lock, "%s", why[0] ? why : "Tlender is not in Object Mode");
        } else {
            mcp_fail(c, "%s", why[0] ? why : "Tlender can't change the scene now");
            finish_call(h, out);
            return MCP_DONE;
        }
    }
    P.active = true;
    c->frames = 0;
    return mcp_resume(h, out);
}

int mcp_resume(McpHost* h, McpAnswer* out) {
    memset(out, 0, sizeof *out);
    if (!P.active) return MCP_DONE;
    int r = P.tool->fn(&P.call);
    P.call.frames++;
    if (r == MCP_PENDING) return MCP_PENDING;
    finish_call(h, out);
    return MCP_DONE;
}

bool mcp_pending(void) { return P.active; }

void mcp_cancel_pending(void) {
    if (!P.active) return;
    P.call.frames = -1; // the tool sees it is cancelled and frees its state
    P.tool->fn(&P.call);
    call_free(&P.call);
    json_free(&P.doc);
    P.active = false;
}

// --- Resources -----------------------------------------------------------------------------------------------------

static const struct {
    const char* uri;
    const char* name;
    const char* description;
    int kind; // ApiKind, -1 the overview, -2 the scene
} k_resources[] = {
    { "tlender://api/index", "api-index", "How the reference is organized and the conventions (read first)", -1 },
    { "tlender://api/tools", "api-tools", "The MCP tools with their arguments", API_TOOL },
    { "tlender://api/examples", "api-examples", "Worked examples: the tool calls of whole tasks", API_EXAMPLE },
    { "tlender://api/operators", "api-operators", "Operators with arguments (run_operator)", API_OPERATOR },
    { "tlender://api/actions", "api-actions", "Keymap actions (run_operator runs them as their key)", API_ACTION },
    { "tlender://api/properties", "api-properties", "Data API paths (get_data / set_data)", API_PROPERTY },
    { "tlender://api/nodes", "api-nodes", "Node types with sockets and defaults (edit_material)", API_NODE },
    { "tlender://api/modifiers", "api-modifiers", "Modifier types with their settings (add_modifier)", API_MODIFIER },
    { "tlender://api/formats", "api-formats", "File formats (import_file / export_file)", API_FORMAT },
    { "tlender://scene/overview", "scene-overview", "The open scene: objects, collections, materials, animation", -2 },
};
#define N_RESOURCES (int)(sizeof k_resources / sizeof k_resources[0])

static void resources_list(McpAnswer* out) {
    JsonWriter w;
    rpc_begin(&w, P.id);
    jw_key(&w, "result");
    jw_obj_begin(&w);
    jw_key(&w, "resources");
    jw_arr_begin(&w);
    for (int i = 0; i < N_RESOURCES; i++) {
        jw_obj_begin(&w);
        jw_kstr(&w, "uri", k_resources[i].uri);
        jw_kstr(&w, "name", k_resources[i].name);
        jw_kstr(&w, "description", k_resources[i].description);
        jw_kstr(&w, "mimeType", k_resources[i].kind == -2 ? "application/json" : "text/markdown");
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    jw_obj_end(&w);
    answer(out, 200, &w);
}

static void templates_list(McpAnswer* out) {
    JsonWriter w;
    rpc_begin(&w, P.id);
    jw_key(&w, "result");
    jw_obj_begin(&w);
    jw_key(&w, "resourceTemplates");
    jw_arr_begin(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "uriTemplate", "tlender://api/entry/{id}");
    jw_kstr(&w, "name", "api-entry");
    jw_kstr(&w, "description", "One entry of the reference by id: object.add, GROUP, SUBSURF, ShaderNodeTexNoise, objects[\"Name\"].location");
    jw_kstr(&w, "mimeType", "text/markdown");
    jw_obj_end(&w);
    jw_arr_end(&w);
    jw_obj_end(&w);
    jw_obj_end(&w);
    answer(out, 200, &w);
}

static void resource_contents(McpAnswer* out, const char* uri, const char* mime, const char* text) {
    JsonWriter w;
    rpc_begin(&w, P.id);
    jw_key(&w, "result");
    jw_obj_begin(&w);
    jw_key(&w, "contents");
    jw_arr_begin(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "uri", uri);
    jw_kstr(&w, "mimeType", mime);
    jw_kstr(&w, "text", text ? text : "");
    jw_obj_end(&w);
    jw_arr_end(&w);
    jw_obj_end(&w);
    jw_obj_end(&w);
    answer(out, 200, &w);
}

static void resources_read(McpHost* h, const JsonValue* params, McpAnswer* out) {
    const char* uri = json_get_str(params, "uri", "");
    if (strncmp(uri, "tlender://api/entry/", 20) == 0) {
        const ApiEntry* e = api_ref_find(uri + 20);
        if (!e) {
            rpc_error(out, P.id, -32002, "no such entry (search_api finds ids)");
            return;
        }
        resource_contents(out, uri, "text/markdown", e->detail);
        return;
    }
    for (int i = 0; i < N_RESOURCES; i++) {
        if (strcmp(uri, k_resources[i].uri) != 0) continue;
        if (k_resources[i].kind == -2) { // the scene_overview tool's answer
            const McpToolInfo* t = mcp_tool_find("scene_overview");
            McpCall c;
            memset(&c, 0, sizeof c);
            JsonValue empty;
            memset(&empty, 0, sizeof empty);
            empty.type = JSON_OBJECT;
            c.host = h;
            c.args = &empty;
            if (t) t->fn(&c);
            resource_contents(out, uri, "application/json", c.text);
            free(c.text);
            free(c.png);
            return;
        }
        char* text = k_resources[i].kind == -1 ? api_ref_overview() : api_ref_markdown(k_resources[i].kind);
        resource_contents(out, uri, "text/markdown", text);
        free(text);
        return;
    }
    rpc_error(out, P.id, -32002, "resource not found (resources/list has them)");
}

// --- The request ---------------------------------------------------------------------------------------------------

static bool origin_ok(const char* o) {
    if (!o || !o[0]) return true; // not a browser
    static const char* const ok[] = { "http://127.0.0.1", "http://localhost", "http://[::1]", "https://127.0.0.1", "https://localhost" };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        size_t n = strlen(ok[i]);
        if (strncmp(o, ok[i], n) == 0 && (o[n] == '\0' || o[n] == ':' || o[n] == '/')) return true;
    }
    return false;
}

static bool token_ok(const McpHost* h, const char* auth) {
    if (!h->token[0]) return false;
    const char* p = auth;
    if (strncmp(p, "Bearer ", 7) != 0 && strncmp(p, "bearer ", 7) != 0) return false;
    p += 7;
    while (*p == ' ') p++;
    size_t a = strlen(p), b = strlen(h->token);
    unsigned diff = (unsigned)(a ^ b);
    for (size_t i = 0; i < b; i++) diff |= (unsigned char)(i < a ? p[i] : 0) ^ (unsigned char)h->token[i]; // constant time
    return diff == 0;
}

static void initialize(McpHost* h, const JsonValue* params, McpAnswer* out) {
    const char* want = json_get_str(params, "protocolVersion", "");
    const char* use = g_mcp_versions[0];
    for (int i = 0; g_mcp_versions[i]; i++)
        if (strcmp(want, g_mcp_versions[i]) == 0) use = g_mcp_versions[i];
    int slot = s_session_next++ % MCP_SESSIONS;
    random_hex(s_sessions[slot].id, sizeof s_sessions[slot].id, 1);
    const JsonValue* ci = json_get(params, "clientInfo");
    snprintf(s_sessions[slot].client, sizeof s_sessions[slot].client, "%s", json_get_str(ci, "name", "client"));
    snprintf(s_client, sizeof s_client, "%s", s_sessions[slot].client);
    JsonWriter w;
    rpc_begin(&w, P.id);
    jw_key(&w, "result");
    jw_obj_begin(&w);
    jw_kstr(&w, "protocolVersion", use);
    jw_key(&w, "capabilities");
    jw_obj_begin(&w);
    jw_key(&w, "tools");
    jw_raw(&w, "{\"listChanged\":false}");
    jw_key(&w, "resources");
    jw_raw(&w, "{\"subscribe\":false,\"listChanged\":false}");
    jw_obj_end(&w);
    jw_key(&w, "serverInfo");
    jw_obj_begin(&w);
    jw_kstr(&w, "name", "tlender");
    jw_kstr(&w, "title", "Tlender");
    jw_kstr(&w, "version", h->version ? h->version : MCP_SERVER_VERSION_FALLBACK);
    jw_obj_end(&w);
    jw_kstr(&w, "instructions", mcp_instructions());
    jw_obj_end(&w);
    jw_obj_end(&w);
    answer(out, 200, &w);
    snprintf(out->session, sizeof out->session, "%s", s_sessions[slot].id);
}

int mcp_handle(McpHost* h, const McpHttpReq* r, McpAnswer* out) {
    memset(out, 0, sizeof *out);
    if (P.active) { // one call at a time (mcp_serve_tick never asks while one waits)
        answer_text(out, 503, "{\"error\":\"busy\"}");
        return MCP_DONE;
    }
    if (strcmp(r->path, "/mcp") != 0 && strcmp(r->path, "/") != 0) {
        answer_text(out, 404, "{\"error\":\"the MCP endpoint is /mcp\"}");
        return MCP_DONE;
    }
    if (!origin_ok(r->origin)) {
        answer_text(out, 403, "{\"error\":\"origin not allowed\"}");
        return MCP_DONE;
    }
    if (!token_ok(h, r->auth)) {
        answer_text(out, 401, "{\"error\":\"missing or wrong token: Authorization: Bearer <token> (Tlender, Preferences > AI)\"}");
        return MCP_DONE;
    }
    if (strcmp(r->method, "DELETE") == 0) { // the client ends its session
        int s = session_find(r->session);
        if (s >= 0) s_sessions[s].id[0] = '\0';
        answer_text(out, 200, "{}");
        return MCP_DONE;
    }
    if (strcmp(r->method, "POST") != 0) { // GET: no server-sent stream (every answer is the POST's)
        answer_text(out, 405, "{\"error\":\"POST JSON-RPC to /mcp\"}");
        return MCP_DONE;
    }
    char err[200];
    memset(&P.doc, 0, sizeof P.doc);
    if (!json_parse(r->body ? r->body : "", r->len, &P.doc, err, sizeof err)) {
        P.id[0] = '\0';
        rpc_error(out, NULL, -32700, err);
        out->status = 400;
        return MCP_DONE;
    }
    const JsonValue* root = &P.doc.root;
    if (root->type != JSON_OBJECT) {
        rpc_error(out, NULL, -32600, root->type == JSON_ARRAY ? "batches are not supported: one message per POST" : "not a JSON-RPC message");
        out->status = 400;
        json_free(&P.doc);
        return MCP_DONE;
    }
    const char* method = json_get_str(root, "method", NULL);
    const JsonValue* id = json_get(root, "id");
    id_text(id, P.id, sizeof P.id);
    int sess = session_find(r->session);
    if (sess >= 0) snprintf(s_client, sizeof s_client, "%s", s_sessions[sess].client);
    snprintf(P.session, sizeof P.session, "%s", sess >= 0 ? s_sessions[sess].id : "");
    if (!method || !id) { // a notification (initialized, cancelled) or a response: accepted, no body
        out->status = 202;
        json_free(&P.doc);
        return MCP_DONE;
    }
    if (strcmp(method, "initialize") != 0 && r->session[0] && sess < 0) { // the program restarted: a new session
        answer_text(out, 404, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32001,\"message\":\"session expired: initialize again\"}}");
        json_free(&P.doc);
        return MCP_DONE;
    }
    const JsonValue* params = json_get(root, "params");
    int result = MCP_DONE;
    if (strcmp(method, "initialize") == 0) initialize(h, params, out);
    else if (strcmp(method, "ping") == 0) {
        JsonWriter w;
        rpc_begin(&w, P.id);
        jw_key(&w, "result");
        jw_raw(&w, "{}");
        jw_obj_end(&w);
        answer(out, 200, &w);
    } else if (strcmp(method, "tools/list") == 0) {
        JsonWriter w;
        rpc_begin(&w, P.id);
        jw_key(&w, "result");
        jw_obj_begin(&w);
        write_tools(&w, h);
        jw_obj_end(&w);
        jw_obj_end(&w);
        answer(out, 200, &w);
    } else if (strcmp(method, "tools/call") == 0) {
        result = tools_call(h, params, out); // owns the doc from here (pending calls keep it)
        if (result == MCP_DONE && out->session[0] == '\0') snprintf(out->session, sizeof out->session, "%s", P.session);
        return result;
    } else if (strcmp(method, "resources/list") == 0) resources_list(out);
    else if (strcmp(method, "resources/templates/list") == 0) templates_list(out);
    else if (strcmp(method, "resources/read") == 0) resources_read(h, params, out);
    else if (strcmp(method, "prompts/list") == 0) {
        JsonWriter w;
        rpc_begin(&w, P.id);
        jw_key(&w, "result");
        jw_raw(&w, "{\"prompts\":[]}");
        jw_obj_end(&w);
        answer(out, 200, &w);
    } else if (strcmp(method, "logging/setLevel") == 0) {
        JsonWriter w;
        rpc_begin(&w, P.id);
        jw_key(&w, "result");
        jw_raw(&w, "{}");
        jw_obj_end(&w);
        answer(out, 200, &w);
    } else rpc_error(out, P.id, -32601, "method not found");
    if (!out->session[0]) snprintf(out->session, sizeof out->session, "%s", P.session);
    json_free(&P.doc);
    return result;
}

void mcp_serve_tick(McpHost* h) {
    McpAnswer a;
    if (P.active) {
        if (mcp_resume(h, &a) == MCP_DONE) mcp_net_reply(P.serial, a.status, NULL, a.body, a.len, a.session);
        return;
    }
    McpHttpReq r;
    uint32_t serial;
    if (!mcp_net_take(&r, &serial)) return;
    int st = mcp_handle(h, &r, &a);
    free(r.body);
    if (st == MCP_PENDING) {
        P.serial = serial;
        return;
    }
    mcp_net_reply(serial, a.status, NULL, a.body, a.len, a.session);
}
