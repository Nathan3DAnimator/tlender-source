// The reference of the program for an AI (api_ref.h): built from the operator registry, the keymap, the Data API,
// the node definitions, the modifier types, the file formats and the MCP tools.
#include "api_ref.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "data_api.h"
#include "i18n.h"
#include "io_formats.h"
#include "keymap.h"
#include "mcp.h"
#include "modifier.h"
#include "modifier_types.h"
#include "nodes.h"
#include "op_registry.h"
#include "platform.h"
#include "platform_files.h"

static ApiEntry* s_e;
static int s_n, s_cap;
static int s_ops_seen = -1; // op_count() when built (a script registering an operator rebuilds)

// --- A growing string ---------------------------------------------------------------------------------------------
typedef struct Sb {
    char* p;
    size_t n, cap;
} Sb;

static void sb_add(Sb* b, const char* s, size_t len) {
    if (b->n + len + 1 > b->cap) {
        size_t c = b->cap ? b->cap * 2 : 256;
        while (c < b->n + len + 1) c *= 2;
        char* q = realloc(b->p, c);
        if (!q) return;
        b->p = q;
        b->cap = c;
    }
    memcpy(b->p + b->n, s, len);
    b->n += len;
    b->p[b->n] = '\0';
}
static void sb_puts(Sb* b, const char* s) { sb_add(b, s, strlen(s)); }
static void sb_printf(Sb* b, const char* fmt, ...) {
    char tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof tmp) {
        sb_add(b, tmp, (size_t)n);
        return;
    }
    char* big = malloc((size_t)n + 1);
    if (!big) return;
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    sb_add(b, big, (size_t)n);
    free(big);
}
static char* sb_take(Sb* b) {
    if (!b->p) {
        char* e = malloc(1);
        if (e) e[0] = '\0';
        return e;
    }
    return b->p;
}

static char* dup(const char* s) {
    size_t n = strlen(s ? s : "");
    char* d = malloc(n + 1);
    if (d) memcpy(d, s ? s : "", n + 1);
    return d;
}

static void add(int kind, const char* id, const char* title, const char* summary, char* detail_owned) {
    if (s_n == s_cap) {
        int c = s_cap ? s_cap * 2 : 1024;
        ApiEntry* q = realloc(s_e, sizeof *q * (size_t)c);
        if (!q) {
            free(detail_owned);
            return;
        }
        s_e = q;
        s_cap = c;
    }
    ApiEntry* e = &s_e[s_n++];
    e->kind = kind;
    e->id = dup(id);
    e->title = dup(title);
    e->summary = dup(summary);
    e->detail = detail_owned ? detail_owned : dup(summary);
}

const char* api_kind_name(int kind) {
    static const char* const n[API_KIND_COUNT] = { "tool", "operator", "action", "property", "node", "modifier", "format", "example" };
    return kind >= 0 && kind < API_KIND_COUNT ? n[kind] : "?";
}

int api_kind_from_name(const char* name) {
    if (!name || !name[0] || strcmp(name, "all") == 0) return -1;
    for (int k = 0; k < API_KIND_COUNT; k++)
        if (strcmp(name, api_kind_name(k)) == 0) return k;
    // plurals
    for (int k = 0; k < API_KIND_COUNT; k++) {
        size_t l = strlen(api_kind_name(k));
        if (strncmp(name, api_kind_name(k), l) == 0 && name[l] == 's' && !name[l + 1]) return k;
    }
    return -2;
}

// --- The parts -----------------------------------------------------------------------------------------------------

static void build_tools(void) {
    for (int i = 0; i < mcp_tool_count(); i++) {
        const McpToolInfo* t = mcp_tool_info(i);
        char sum[600];
        snprintf(sum, sizeof sum, "%s%s: %s", t->name, t->edits ? " (edits)" : "", t->description);
        Sb d = { 0 };
        sb_printf(&d, "%s\nArguments (JSON Schema): %s", sum, t->input_schema);
        add(API_TOOL, t->name, t->title, sum, sb_take(&d));
    }
}

static const char* arg_type(char t) { return t == 'n' ? "number" : t == 'b' ? "bool" : "text"; }

static void build_operators(const Keymap* km) {
    for (int i = 0; i < op_count(); i++) {
        const OpDef* d = op_at(i);
        if (!d) continue;
        if (d->action >= 0) {
            char keys[96] = "";
            keymap_display_action(km, (KmAction)d->action, keys, sizeof keys);
            char sum[400];
            snprintf(sum, sizeof sum, "%s: %s [%s]%s%s", d->id, op_label(d), keymap_context_label(keymap_action_context((KmAction)d->action)),
                     keys[0] ? " keys " : "", keys);
            add(API_ACTION, d->id, op_label(d), sum, NULL);
            continue;
        }
        Sb sig = { 0 };
        sb_puts(&sig, d->id);
        for (int a = 0; a < d->arg_count; a++) {
            const OpArgDef* ad = &d->args[a];
            if (!ad->def) sb_printf(&sig, " %s=<%s>", ad->name, arg_type(ad->type));
            else sb_printf(&sig, " %s=%s", ad->name, ad->def[0] ? ad->def : "\"\"");
        }
        char* s = sb_take(&sig);
        char sum[600];
        snprintf(sum, sizeof sum, "%s: %s%s", s ? s : d->id, op_label(d), d->undo ? " (undoable)" : "");
        Sb det = { 0 };
        sb_printf(&det, "%s\nRun: run_operator {\"operator\":\"%s\"", sum, d->id);
        if (d->arg_count) {
            sb_puts(&det, ",\"args\":{");
            for (int a = 0; a < d->arg_count; a++) {
                const OpArgDef* ad = &d->args[a];
                sb_printf(&det, "%s\"%s\":", a ? "," : "", ad->name);
                if (ad->type == 's') sb_printf(&det, "\"%s\"", ad->def ? ad->def : "...");
                else sb_puts(&det, ad->def && ad->def[0] ? ad->def : ad->type == 'b' ? "false" : "0");
            }
            sb_puts(&det, "}");
        }
        sb_puts(&det, "}\nArguments: ");
        for (int a = 0; a < d->arg_count; a++) {
            const OpArgDef* ad = &d->args[a];
            sb_printf(&det, "%s%s (%s, %s)", a ? "; " : "", ad->name, arg_type(ad->type), ad->def ? (ad->def[0] ? ad->def : "optional") : "required");
        }
        if (!d->arg_count) sb_puts(&det, "none");
        add(API_OPERATOR, d->id, op_label(d), sum, sb_take(&det));
        free(s);
    }
}

static void build_properties(void) {
    static const struct {
        const char* kind;
        const char* path;
        const char* what;
    } kinds[] = {
        { "scene", "scene.", "the scene's frame settings" },
        { "objects", "objects[\"Name\"].", "an object (by name or index); rotation_euler in radians, location in meters" },
        { "meshes", "meshes[i].", "a mesh's data" },
        { "materials", "materials[\"Name\"].", "a material (its nodes: get_material / edit_material)" },
        { "actions", "actions[\"Name\"].", "an action (keys: get_animation)" },
        { "armatures", "armatures[i].", "an armature" },
        { "bones", "armatures[i].bones[\"Name\"].", "a bone of an armature (rest pose, armature space)" },
    };
    for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
        const char* props[96];
        int n = data_properties(kinds[k].kind, props, 96);
        for (int i = 0; i < n && i < 96; i++) {
            char name[96];
            snprintf(name, sizeof name, "%s", props[i]);
            bool ro = strstr(name, " (read only)") != NULL;
            char* cut = strstr(name, " (");
            if (cut) *cut = '\0';
            char id[160], sum[400];
            snprintf(id, sizeof id, "%s%s", kinds[k].path, name);
            snprintf(sum, sizeof sum, "%s (%s): %s", id, ro ? "read only" : "read/write", kinds[k].what);
            add(API_PROPERTY, id, name, sum, NULL);
        }
    }
}

static const char* sock_type(const SocketDef* s) {
    if (s->flags & SOCKF_MENU) return "menu";
    if (s->flags & SOCKF_BOOL) return "bool";
    if (s->flags & SOCKF_INT) return "int";
    switch (s->type) {
    case SOCK_FLOAT: return "float";
    case SOCK_VECTOR: return "vector";
    case SOCK_COLOR: return "color";
    case SOCK_SHADER: return "shader";
    default: return "?";
    }
}

static void sock_default(Sb* b, const SocketDef* s) {
    if (s->type == SOCK_SHADER || (s->flags & SOCKF_HIDE_VALUE)) return;
    if (s->flags & SOCKF_MENU) {
        sb_puts(b, "={");
        for (int i = 0; i < s->nitems; i++) sb_printf(b, "%s%s", i ? "," : "", TR(s->items[i]));
        sb_puts(b, "}");
        return;
    }
    if (s->type == SOCK_FLOAT) sb_printf(b, "=%g", (double)s->def[0]);
    else if (s->type == SOCK_VECTOR) sb_printf(b, "=(%g,%g,%g)", (double)s->def[0], (double)s->def[1], (double)s->def[2]);
    else if (s->type == SOCK_COLOR) sb_printf(b, "=(%g,%g,%g,%g)", (double)s->def[0], (double)s->def[1], (double)s->def[2], (double)s->def[3]);
    if (s->type == SOCK_FLOAT && s->max > s->min && (s->min != -1e9f && s->max < 1e8f)) sb_printf(b, " [%g..%g]", (double)s->min, (double)s->max);
}

static void build_nodes(void) {
    const NodeDef* defs[1024];
    int n = node_def_list(defs, 1024);
    for (int i = 0; i < n && i < 1024; i++) {
        const NodeDef* d = defs[i];
        if (!d || !d->idname) continue;
        const char* cat = TR(node_category_label(d->category));
        char sum[400];
        snprintf(sum, sizeof sum, "%s: %s [%s nodes]", d->idname, TR(d->label), cat);
        Sb det = { 0 };
        sb_printf(&det, "%s\nInputs: ", sum);
        for (int k = 0; k < d->nin; k++) {
            sb_printf(&det, "%s%s(%s)", k ? "; " : "", d->in[k].name, sock_type(&d->in[k]));
            sock_default(&det, &d->in[k]);
        }
        if (!d->nin) sb_puts(&det, "none");
        sb_puts(&det, "\nOutputs: ");
        for (int k = 0; k < d->nout; k++) sb_printf(&det, "%s%s(%s)", k ? "; " : "", d->out[k].name, sock_type(&d->out[k]));
        if (!d->nout) sb_puts(&det, "none");
        if (d->nprops) {
            sb_puts(&det, "\nProperties (edit_material \"props\": index or label = item): ");
            for (int k = 0; k < d->nprops; k++) {
                const PropDef* p = &d->props[k];
                sb_printf(&det, "%s%d %s", k ? "; " : "", k, TR(p->label));
                if (p->items) {
                    sb_puts(&det, "{");
                    for (int j = 0; j < p->count; j++) sb_printf(&det, "%s%s", j ? "," : "", TR(p->items[j]));
                    sb_puts(&det, "}");
                } else sb_puts(&det, "(on/off)");
            }
        }
        add(API_NODE, d->idname, TR(d->label), sum, sb_take(&det));
    }
}

static void build_modifiers(void) {
    for (int t = 0; t < MOD_TYPE_COUNT; t++) {
        const ModifierTypeInfo* info = modifier_type_info(t);
        if (!info || !info->id) continue;
        char sum[400];
        snprintf(sum, sizeof sum, "%s: %s [%s]%s", info->id, TR(info->label), TR(modifier_group_name(info->group)),
                 info->tip ? "" : "");
        Sb det = { 0 };
        sb_printf(&det, "%s\n%s\nAdd: add_modifier {\"object\":\"Cube\",\"type\":\"%s\",\"settings\":{...}}\nSettings (Blender's names, defaults): ",
                  sum, info->tip ? TR(info->tip) : "", info->id);
        Modifier* md = calloc(1, sizeof *md);
        if (md) {
            md->object = -1;
            modifier_defaults(md, t);
            char* params = malloc(1 << 15);
            if (params) {
                params[0] = '\0';
                modifier_params(md, params, 1 << 15);
                for (char* p = params; *p; p++)
                    if (*p == ';') *p = ' ';
                sb_puts(&det, params[0] ? params : "none");
                free(params);
            }
            free(md);
        }
        add(API_MODIFIER, info->id, TR(info->label), sum, sb_take(&det));
    }
}

static void build_formats(void) {
    for (int c = 0; c < IO_CAT_COUNT; c++)
        for (int i = 0; i < io_format_count((IoCategory)c); i++) {
            const IoFormat* f = io_format_at((IoCategory)c, i);
            if (!f) continue;
            char id[32];
            snprintf(id, sizeof id, "%s", f->extensions);
            char* semi = strchr(id, ';');
            if (semi) *semi = '\0';
            char sum[400];
            snprintf(sum, sizeof sum, "%s: %s, extensions %s;%s%s (import_file / export_file by the path's extension)", id, TR(f->name), f->extensions,
                     f->can_import ? " import" : "", f->can_export ? " export" : "");
            add(API_FORMAT, id, TR(f->name), sum, NULL);
        }
    add(API_FORMAT, "tlend", "Tlender scene (.tlend)",
        "tlend: the program's own file; save_file writes it (path: a copy), run_operator file.open opens one", NULL);
}

static void example(const char* id, const char* title, const char* steps) {
    char sum[300];
    snprintf(sum, sizeof sum, "%s: %s", id, title);
    Sb d = { 0 };
    sb_printf(&d, "%s\n%s", sum, steps);
    add(API_EXAMPLE, id, title, sum, sb_take(&d));
}

static void build_examples(void) {
    example("example.red_metal_sphere", "A red metallic sphere on a plane",
            "1. create_object {\"type\":\"plane\",\"name\":\"Floor\",\"scale\":[5,5,1]}\n"
            "2. create_object {\"type\":\"sphere\",\"name\":\"Ball\",\"location\":[0,0,1]}\n"
            "3. create_material {\"name\":\"RedMetal\",\"base_color\":[0.8,0.05,0.05],\"metallic\":1,\"roughness\":0.25,\"assign_to\":[\"Ball\"]}\n"
            "4. add_modifier {\"object\":\"Ball\",\"type\":\"SUBSURF\",\"settings\":{\"levels\":2}}\n"
            "5. capture_viewport {} to look at it");
    example("example.animate_move", "Animate an object moving 5 m along X over 2 seconds",
            "1. scene_overview {} (fps and frame range)\n"
            "2. insert_keyframes {\"object\":\"Cube\",\"frame\":1,\"location\":[0,0,0]}\n"
            "3. insert_keyframes {\"object\":\"Cube\",\"frame\":49,\"location\":[5,0,0]}\n"
            "4. get_animation {\"object\":\"Cube\"} to check the keys");
    example("example.noise_material", "A material with a Noise Texture into the Base Color",
            "1. create_material {\"name\":\"Rock\"}\n"
            "2. edit_material {\"material\":\"Rock\",\"add_nodes\":[{\"type\":\"ShaderNodeTexNoise\",\"name\":\"Noise\",\"inputs\":{\"Scale\":8}}],"
            "\"links\":[[\"Noise.Color\",\"Principled BSDF.Base Color\"]],\"inputs\":{\"Principled BSDF.Roughness\":0.9}}\n"
            "3. assign_material {\"objects\":[\"Cube\"],\"material\":\"Rock\"}\n"
            "Node types: search_api {\"query\":\"noise texture\",\"kind\":\"node\"}");
    example("example.light_and_render", "Light the scene and render a preview",
            "1. create_object {\"type\":\"light\",\"name\":\"Key\",\"location\":[4,-4,6]}\n"
            "2. set_data {\"values\":{\"objects[\\\"Key\\\"].rotation_euler\":[0.6,0,0.8]}}\n"
            "3. set_data {\"values\":{\"objects[\\\"Camera\\\"].data.dof.use_dof\":true,\"objects[\\\"Camera\\\"].data.dof.focus_object\":\"Cube\","
            "\"objects[\\\"Camera\\\"].data.dof.aperture_fstop\":1.8}}\n"
            "4. render_image {\"samples\":16,\"percent\":50} (the scene camera; the image comes back to look at)\n"
            "5. render_image {\"resolution\":[3840,2160],\"percent\":100,\"region\":[1600,800,640,480],\"samples\":64,\"denoise\":true} "
            "(a window of the 4K picture, 1:1)");
    example("example.find_command", "Find the right command before acting",
            "search_api {\"query\":\"bevel\"} lists operators, keymap actions, modifiers and nodes that match; "
            "get_api {\"id\":\"BEVEL\"} gives the arguments or settings of one. Keymap actions run with run_operator as if "
            "their key were pressed over the 3D viewport (most need a selection and the right mode).");
    example("example.edit_mode", "Use mesh editing commands (keymap actions) on an object",
            "1. run_operator {\"operator\":\"object.select\",\"args\":{\"name\":\"Cube\"}}\n"
            "2. run_operator {\"operator\":\"TOGGLE_EDIT\"} (Tab)\n"
            "3. run_operator {\"operator\":\"SELECT_ALL\"} then a mesh action (search_api {\"query\":\"subdivide\",\"kind\":\"action\"})\n"
            "4. run_operator {\"operator\":\"TOGGLE_EDIT\"} back to Object Mode (the other edit tools of the server need Object Mode; "
            "outside it run_operator runs only keymap actions and data.get)\n"
            "Keymap actions run on the next frames, in order: look at the result in another call.");
    example("example.rig", "Rig a mesh and pose it, without Edit or Pose Mode",
            "1. run_operator {\"lines\":[\"object.add type=armature name=Rig\",\"armature.bone_delete name=Bone\","
            "\"armature.bone_add name=Low head=\\\"(0,0,-1)\\\" tail=\\\"(0,0,0)\\\"\","
            "\"armature.bone_add name=Up tail=\\\"(0,0,1)\\\" parent=Low connected=true\"]}\n"
            "2. run_operator {\"lines\":[\"object.select name=Cube\",\"object.parent_set parent=Rig weights=auto\"]} "
            "(weights: auto, envelope, empty; bone=Up parents to a bone instead)\n"
            "3. Weights by hand: object.vertex_group_assign object=Cube group=Up weight=1 verts=0-3 replace=true "
            "(vertex positions: get_data meshes[0].vertices[0].co)\n"
            "4. run_operator {\"lines\":[\"pose.bone_set armature=Rig bone=Up rotation=\\\"(45,0,0)\\\" key=true frame=1\"]} "
            "(degrees, the bone's own axes)\n"
            "5. A loop: select the objects, anim.extrapolation mode=cycle. Look: capture_viewport or render_image.");
    example("example.import_export", "Import a model and export the scene",
            "1. import_file {\"path\":\"C:/models/chair.fbx\"} (the format comes from the extension: search_api {\"kind\":\"format\"})\n"
            "2. list_objects {\"selected\":true} (what was imported is selected)\n"
            "3. export_file {\"path\":\"C:/out/scene.glb\",\"selected_only\":false}");
    example("example.undo", "Undo what went wrong",
            "Every edit tool call is one step of the program's undo, named \"AI: <tool>\". undo {\"steps\":1} takes the last "
            "one back; redo {} redoes it. The person can undo them too (Ctrl+Z).");
}

static void build(void) {
    api_ref_free();
    int lang = i18n_language();
    i18n_set_language(LANG_EN); // the reference is in English whatever the interface's language
    Keymap* km = calloc(1, sizeof *km);
    if (km) keymap_default(km);
    build_tools();
    build_examples();
    build_operators(km);
    build_properties();
    build_modifiers();
    build_nodes();
    build_formats();
    free(km);
    i18n_set_language(lang);
    s_ops_seen = op_count();
}

static void ensure(void) {
    if (!s_e || s_ops_seen != op_count()) build();
}

int api_ref_count(void) {
    ensure();
    return s_n;
}

const ApiEntry* api_ref_at(int i) {
    ensure();
    return i >= 0 && i < s_n ? &s_e[i] : NULL;
}

static bool same(const char* a, const char* b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return !*a && !*b;
}

const ApiEntry* api_ref_find(const char* id) {
    ensure();
    if (!id || !id[0]) return NULL;
    const char* colon = strchr(id, ':');
    int kind = -1;
    if (colon) {
        char k[24];
        size_t n = (size_t)(colon - id);
        if (n < sizeof k) {
            memcpy(k, id, n);
            k[n] = '\0';
            kind = api_kind_from_name(k);
            if (kind >= 0) id = colon + 1;
        }
    }
    for (int i = 0; i < s_n; i++)
        if ((kind < 0 || s_e[i].kind == kind) && same(s_e[i].id, id)) return &s_e[i];
    for (int i = 0; i < s_n; i++) // the title ("Principled BSDF"), the path without quotes...
        if ((kind < 0 || s_e[i].kind == kind) && same(s_e[i].title, id)) return &s_e[i];
    return NULL;
}

void api_ref_invalidate(void) { s_ops_seen = -1; }

void api_ref_free(void) {
    for (int i = 0; i < s_n; i++) {
        free(s_e[i].id);
        free(s_e[i].title);
        free(s_e[i].summary);
        free(s_e[i].detail);
    }
    free(s_e);
    s_e = NULL;
    s_n = s_cap = 0;
}

// --- Search -----------------------------------------------------------------------------------------------------------

// Lower case ASCII, the Latin accents of UTF-8 dropped, '_' '.' '-' as spaces.
static void fold(const char* in, char* out, size_t cap) {
    size_t n = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p && n + 1 < cap; p++) {
        unsigned c = *p;
        if (c == 0xC3 && p[1]) { // U+00C0..U+00FF: upper and lower case share the letter
            static const char map[] = "aaaaaaaceeeeiiiidnooooo/ouuuuyby";
            c = (unsigned char)map[p[1] & 0x1F];
            p++;
        } else if (c >= 0x80) continue;
        else if (c == '_' || c == '.' || c == '-' || c == '[' || c == ']' || c == '"' || c == '(' || c == ')') c = ' ';
        else c = (unsigned)tolower((int)c);
        out[n++] = (char)c;
    }
    out[n] = '\0';
}

static int word_score(const char* word, const char* id, const char* title, const char* text) {
    if (strstr(id, word)) return 6;
    if (strstr(title, word)) return 4;
    if (strstr(text, word)) return 1;
    return 0;
}

int api_ref_search(const char* query, int kind, const ApiEntry** out, int cap) {
    ensure();
    char q[256];
    fold(query ? query : "", q, sizeof q);
    char* words[16];
    int nw = 0;
    for (char* t = strtok(q, " "); t && nw < 16; t = strtok(NULL, " ")) words[nw++] = t;
    int* score = calloc((size_t)s_n + 1, sizeof *score);
    if (!score) return 0;
    char* id = malloc(256);
    char* title = malloc(256);
    char* text = malloc(8192);
    for (int i = 0; id && title && text && i < s_n; i++) {
        if (kind >= 0 && s_e[i].kind != kind) continue;
        if (!nw) {
            score[i] = 1;
            continue;
        }
        fold(s_e[i].id, id, 256);
        fold(s_e[i].title, title, 256);
        fold(s_e[i].detail, text, 8192);
        int total = 0;
        bool all = true;
        for (int w = 0; w < nw; w++) {
            int sc = word_score(words[w], id, title, text);
            if (!sc) all = false;
            total += sc;
        }
        if (!total) continue;
        if (all) total += 10 * nw;
        if (same(s_e[i].id, query) || same(s_e[i].title, query)) total += 100;
        if (s_e[i].kind == API_TOOL || s_e[i].kind == API_OPERATOR || s_e[i].kind == API_EXAMPLE) total += 2; // the direct ways first
        score[i] = total;
    }
    free(id);
    free(title);
    free(text);
    int n = 0;
    while (n < cap) { // the best remaining, cap times (the list is short)
        int best = -1;
        for (int i = 0; i < s_n; i++)
            if (score[i] > 0 && (best < 0 || score[i] > score[best])) best = i;
        if (best < 0) break;
        out[n++] = &s_e[best];
        score[best] = 0;
    }
    free(score);
    return n;
}

// --- Documents --------------------------------------------------------------------------------------------------------

static const char* kind_heading(int k) {
    static const char* const h[API_KIND_COUNT] = { "MCP tools", "Operators (run_operator)", "Keymap actions (run_operator, as their key)",
                                                  "Data API paths (get_data / set_data)", "Node types (edit_material)",
                                                  "Modifiers (add_modifier / set_modifier)", "File formats (import_file / export_file)",
                                                  "Examples" };
    return k >= 0 && k < API_KIND_COUNT ? h[k] : "?";
}

char* api_ref_overview(void) {
    ensure();
    int count[API_KIND_COUNT] = { 0 };
    for (int i = 0; i < s_n; i++) count[s_e[i].kind]++;
    Sb b = { 0 };
    sb_puts(&b, "# Tlender API reference\n"
                "Generated from the running program. Look things up with the search_api tool (words in any order) and "
                "get_api {\"id\"} for the full entry; the parts are resources tlender://api/<part>.\n"
                "Conventions: meters, Z up, Blender's names and defaults; the tools take rotations in degrees, the Data "
                "API's rotation_euler is in radians; colors are linear RGB 0..1. Edit tools need Object Mode; each call is one undo step.\n\n");
    for (int k = 0; k < API_KIND_COUNT; k++)
        sb_printf(&b, "- tlender://api/%ss: %s (%d)\n", api_kind_name(k), kind_heading(k), count[k]);
    return sb_take(&b);
}

char* api_ref_markdown(int kind) {
    ensure();
    Sb b = { 0 };
    if (kind < 0) {
        char* o = api_ref_overview();
        if (o) sb_puts(&b, o);
        free(o);
    }
    for (int k = 0; k < API_KIND_COUNT; k++) {
        if (kind >= 0 && k != kind) continue;
        sb_printf(&b, "\n## %s\n", kind_heading(k));
        for (int i = 0; i < s_n; i++) {
            if (s_e[i].kind != k) continue;
            // the detail's first line is the summary; the rest are indented lines of the item
            const char* d = s_e[i].detail;
            const char* nl = strchr(d, '\n');
            sb_puts(&b, "- ");
            sb_add(&b, d, nl ? (size_t)(nl - d) : strlen(d));
            sb_puts(&b, "\n");
            while (nl) {
                const char* next = strchr(nl + 1, '\n');
                sb_puts(&b, "  ");
                sb_add(&b, nl + 1, next ? (size_t)(next - nl - 1) : strlen(nl + 1));
                sb_puts(&b, "\n");
                nl = next;
            }
        }
    }
    return sb_take(&b);
}

static void sb_json_str(Sb* b, const char* s) {
    sb_puts(b, "\"");
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        if (*p == '"' || *p == '\\') {
            char e[3] = { '\\', (char)*p, 0 };
            sb_puts(b, e);
        } else if (*p == '\n') sb_puts(b, "\\n");
        else if (*p < 0x20) sb_printf(b, "\\u%04x", *p);
        else sb_add(b, (const char*)p, 1);
    }
    sb_puts(b, "\"");
}

char* api_ref_json(void) {
    ensure();
    Sb b = { 0 };
    sb_puts(&b, "{\"generator\":\"Tlender\",\"entries\":[\n");
    for (int i = 0; i < s_n; i++) {
        sb_puts(&b, i ? ",\n{\"kind\":" : "{\"kind\":");
        sb_json_str(&b, api_kind_name(s_e[i].kind));
        sb_puts(&b, ",\"id\":");
        sb_json_str(&b, s_e[i].id);
        sb_puts(&b, ",\"title\":");
        sb_json_str(&b, s_e[i].title);
        sb_puts(&b, ",\"text\":");
        sb_json_str(&b, s_e[i].detail);
        sb_puts(&b, "}");
    }
    sb_puts(&b, "\n]}\n");
    return sb_take(&b);
}

static bool write_text(const char* path, const char* text, char* err, size_t err_cap) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) {
        if (err) snprintf(err, err_cap, "%s", path);
        return false;
    }
    size_t n = strlen(text);
    bool ok = fwrite(text, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (!ok && err) snprintf(err, err_cap, "%s", path);
    return ok;
}

bool api_ref_write_files(const char* dir, char* err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    if (!dir || !dir[0] || !tl_make_dirs(dir)) {
        if (err) snprintf(err, err_cap, "%s", dir ? dir : "");
        return false;
    }
    char path[1024];
    char* md = api_ref_markdown(-1);
    char* js = api_ref_json();
    bool ok = md && js;
    if (ok) {
        snprintf(path, sizeof path, "%s/tlender_api.md", dir);
        ok = write_text(path, md, err, err_cap);
    }
    if (ok) {
        snprintf(path, sizeof path, "%s/tlender_api.json", dir);
        ok = write_text(path, js, err, err_cap);
    }
    free(md);
    free(js);
    return ok;
}
