// MCP tools, F4: set_world and edit_world (mcp_tool_util.h, notas-dev/mcp-modelagem-auditoria.md "Fase 1: contratos"):
// the scene's World without a mouse. set_world is the simple settings (color, strength, a sky preset, film
// transparent); edit_world is edit_material on the World's tree (an HDRI = an Environment Texture with an image
// image_create received inline, or one the scene already uses; no path, so nothing is read from a file the AI chose).
// Main thread; CPU data only: the renders read the tree.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mcp_tool_util.h"
#include "scene.h"
#include "sky.h"
#include "world.h"

#define WORLD_COLOR_MAX 10000.0    // above 1: HDR
#define WORLD_STRENGTH_MAX 1000000.0 // the Data API's range

static const char* const k_presets[] = { "SUNRISE", "MORNING", "NOON", "AFTERNOON", "SUNSET", "DUSK", "NIGHT", "FULL_MOON", "CLOUDY",
                                         "OVERCAST", "STORM", "RAIN", "DAY_CYCLE", "CLEAR", "STORM_DAY", "STORM_NIGHT", "STORM_SUNSET",
                                         "SUPERCELL", "SQUALL" };
_Static_assert(sizeof k_presets / sizeof k_presets[0] == SKY_PRESET_COUNT, "one name per SkyPreset, in its order");

typedef struct WorldArgs {
    bool has_color, has_strength, has_transparent, transparent;
    float color[3], strength;
    int preset; // -1: none
} WorldArgs;

static bool same_word(const char* a, const char* b) {
    for (; *a && *b; a++, b++)
        if ((*a >= 'a' && *a <= 'z' ? *a - 32 : *a) != *b) return false;
    return !*a && !*b;
}

static bool read_args(McpCall* c, WorldArgs* a) {
    memset(a, 0, sizeof *a);
    a->preset = -1;
    for (uint32_t i = 0; i < c->args->count; i++) {
        const char* k = c->args->members[i].key;
        if (strcmp(k, "color") && strcmp(k, "strength") && strcmp(k, "sky_preset") && strcmp(k, "transparent")) {
            mcp_fail(c, "set_world has no \"%s\"; it takes: color strength sky_preset transparent (textures and HDRIs: edit_world)", k);
            return false;
        }
    }
    const JsonValue* v = mcp_arg(c, "color");
    if (v) {
        bool ok = v->type == JSON_ARRAY && v->count == 3;
        for (int k = 0; ok && k < 3; k++) {
            ok = v->items[k].type == JSON_NUMBER && v->items[k].num >= 0 && v->items[k].num <= WORLD_COLOR_MAX;
            if (ok) a->color[k] = (float)v->items[k].num;
        }
        if (!ok) {
            mcp_fail(c, "\"color\" is [r,g,b], linear, 0 to %g (above 1 is brighter than white)", WORLD_COLOR_MAX);
            return false;
        }
        a->has_color = true;
    }
    v = mcp_arg(c, "strength");
    if (v) {
        if (v->type != JSON_NUMBER || !(v->num >= 0 && v->num <= WORLD_STRENGTH_MAX)) {
            mcp_fail(c, "\"strength\" is a number from 0 to %g", WORLD_STRENGTH_MAX);
            return false;
        }
        a->strength = (float)v->num;
        a->has_strength = true;
    }
    v = mcp_arg(c, "sky_preset");
    if (v) {
        for (int i = 0; v->type == JSON_STRING && i < SKY_PRESET_COUNT; i++)
            if (same_word(v->str, k_presets[i])) a->preset = i;
        if (a->preset < 0) {
            char list[320] = "";
            for (int i = 0; i < SKY_PRESET_COUNT; i++) snprintf(list + strlen(list), sizeof list - strlen(list), " %s", k_presets[i]);
            mcp_fail(c, "\"sky_preset\" is one of:%s", list);
            return false;
        }
    }
    v = mcp_arg(c, "transparent");
    if (v) {
        if (v->type != JSON_TRUE && v->type != JSON_FALSE) {
            mcp_fail(c, "\"transparent\" is true or false");
            return false;
        }
        a->transparent = v->type == JSON_TRUE;
        a->has_transparent = true;
    }
    if (a->has_color && a->preset >= 0) {
        mcp_fail(c, "\"sky_preset\" or \"color\", not both: the sky is the color (strength may go with the preset)");
        return false;
    }
    if (!a->has_color && !a->has_strength && !a->has_transparent && a->preset < 0) {
        mcp_fail(c, "set_world needs color, strength, sky_preset or transparent");
        return false;
    }
    return true;
}

// The Background that feeds the World Output, made (with the output, if missing) when there is none. The room was
// checked before.
static int background_node(NodeTree* t) {
    int bg = world_background_node(t);
    if (bg >= 0) return bg;
    int out = nodetree_world_output(t);
    if (out < 0) out = nodetree_add_node(t, NODE_OUTPUT_WORLD, 120.0f, -40.0f);
    bg = nodetree_add_node(t, NODE_BACKGROUND, -200.0f, -40.0f);
    if (out >= 0 && bg >= 0) nodetree_link(t, bg, 0, out, 0);
    return bg;
}

// color and strength: what is set loses its link (a sky or a texture there would keep the old look), the rest stays.
static void set_simple(Scene* s, const WorldArgs* a) {
    bool made = world_background_node(s->world.tree) < 0;
    int bg = background_node(s->world.tree);
    if (bg < 0) return;
    Node* n = &s->world.tree->nodes[bg];
    if (a->has_color) {
        nodetree_unlink_input(s->world.tree, bg, 0);
        for (int k = 0; k < 3; k++) n->in[0][k] = s->render.world_color[k] = a->color[k];
    }
    if (a->has_strength) {
        nodetree_unlink_input(s->world.tree, bg, 1);
        n->in[1][0] = s->render.world_strength = a->strength;
    } else if (made) {
        n->in[1][0] = s->render.world_strength = 1.0f; // Blender's new Background
    }
}

static void jw_world(JsonWriter* w, const Scene* s) {
    const NodeTree* t = s->world.tree;
    float radiance[3];
    jw_kbool(w, "constant", world_constant_radiance(&s->world, &s->render, radiance));
    int bg = t ? world_background_node(t) : -1;
    // the Background's own values; null: a node drives them (or no Background feeds the output)
    jw_key(w, "color");
    if (t && (bg < 0 || nodetree_input_link(t, bg, 0) >= 0)) jw_null(w);
    else {
        const float* rgb = t ? t->nodes[bg].in[0] : s->render.world_color;
        jw_arr_begin(w);
        for (int k = 0; k < 3; k++) mcp_jw_num(w, rgb[k]);
        jw_arr_end(w);
    }
    jw_key(w, "strength");
    if (t && (bg < 0 || nodetree_input_link(t, bg, 1) >= 0)) jw_null(w);
    else mcp_jw_num(w, t ? t->nodes[bg].in[1][0] : s->render.world_strength);
    jw_kbool(w, "transparent", s->render.film_transparent);
    jw_key(w, "exposure"); // the render's: a sky preset changes it, and it stays with a color set later
    mcp_jw_num(w, s->render.exposure);
    jw_key(w, "nodes");
    jw_arr_begin(w);
    for (int i = 0; t && i < t->node_count; i++) {
        const NodeDef* d = node_def(t->nodes[i].type);
        jw_str(w, d ? d->idname : "?");
    }
    jw_arr_end(w);
}

static int t_set_world(McpCall* c) {
    Scene* s = c->host->scene;
    WorldArgs a;
    if (!read_args(c, &a)) return MCP_DONE;
    const NodeTree* t = s->world.tree;
    if (t && a.preset < 0 && (a.has_color || a.has_strength) && world_background_node(t) < 0) {
        if (!a.has_color)
            return mcp_fail(c, "no Background feeds the World Output, so there is no strength to set: give a color too (it makes one), "
                               "or use edit_world");
        if (t->node_count + 2 > NT_MAX_NODES || t->link_count + 1 > NT_MAX_LINKS)
            return mcp_fail(c, "the World's tree is full: remove nodes with edit_world first");
    }
    NodeTree* before = NULL;
    if (t) {
        before = malloc(sizeof *before);
        if (!before) return mcp_fail(c, "out of memory: nothing was changed");
        memcpy(before, t, sizeof *before);
    }
    RenderSettings* r = &s->render;
    float color[3] = { r->world_color[0], r->world_color[1], r->world_color[2] };
    float strength = r->world_strength;
    bool transparent = r->film_transparent;
    int objects = s->object_count;
    if (a.preset >= 0) {
        if (!sky_preset_apply(s, a.preset)) { // only without memory for the tree: nothing was written
            free(before);
            return mcp_fail(c, "out of memory: nothing was changed");
        }
    } else if (a.has_color || a.has_strength) {
        if (!world_ensure_tree(&s->world, r)) {
            free(before);
            return mcp_fail(c, "out of memory: nothing was changed");
        }
    }
    if (a.has_color || a.has_strength) set_simple(s, &a); // a preset's strength may be replaced
    if (a.has_transparent) r->film_transparent = a.transparent;
    bool differs = a.preset >= 0 || (!before != !s->world.tree) || (before && memcmp(before, s->world.tree, sizeof *before) != 0) ||
                   memcmp(color, r->world_color, sizeof color) != 0 || strength != r->world_strength || transparent != r->film_transparent;
    free(before);
    if (differs) {
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "set_world");
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_world(&w, s);
    if (a.preset >= 0) {
        jw_kstr(&w, "sky_preset", k_presets[a.preset]);
        if (s->object_count != objects) jw_kint(&w, "added_lamps", s->object_count - objects); // the storms' lightning
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

static int t_edit_world(McpCall* c) {
    Scene* s = c->host->scene;
    // a scene without a tree gets one only when the edits work: they run on the default one first
    NodeTree* made = NULL;
    NodeTree* t = s->world.tree;
    if (!t) {
        made = malloc(sizeof *made);
        if (!made) return mcp_fail(c, "out of memory: nothing was changed");
        nodetree_default_world(made, s->render.world_color, s->render.world_strength);
        t = made;
    }
    if (mcp_edit_node_tree(c, t, MCP_TREE_WORLD) > 0) {
        if (made) {
            if (!s->world.name[0]) snprintf(s->world.name, sizeof s->world.name, "World");
            s->world.tree = made;
            made = NULL;
        }
        snprintf(c->undo_label, sizeof c->undo_label, "edit_world");
    }
    free(made);
    return MCP_DONE;
}

static const McpToolInfo k_world_tools[] = {
    { "set_world", "Set the World",
      "The light and background around the scene (one undo step; render_view and render_image show it). color: linear [r,g,b], above 1 "
      "is HDR; strength multiplies it. Setting color or strength unlinks only that input of the Background (a sky or texture there "
      "stops showing). sky_preset: Tlender's physical sky, replaces the World's whole tree and sets the render exposure (storms also "
      "set weather, some add rain or lightning lamps; the exposure they set, often negative, stays after a later color); strength may go with it, color may not. transparent: Film > Transparent (the World "
      "lights but is not seen). Undo brings all of it back. Answer: constant, color, strength (null: a node drives it), transparent, exposure, nodes.",
      "{\"type\":\"object\",\"properties\":{\"color\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"strength\":{\"type\":\"number\"},"
      "\"sky_preset\":{\"type\":\"string\",\"enum\":[\"SUNRISE\",\"MORNING\",\"NOON\",\"AFTERNOON\",\"SUNSET\",\"DUSK\",\"NIGHT\","
      "\"FULL_MOON\",\"CLOUDY\",\"OVERCAST\",\"STORM\",\"RAIN\",\"DAY_CYCLE\",\"CLEAR\",\"STORM_DAY\",\"STORM_NIGHT\",\"STORM_SUNSET\","
      "\"SUPERCELL\",\"SQUALL\"]},\"transparent\":{\"type\":\"boolean\"}}}",
      true, false, false, t_set_world },
    { "edit_world", "Edit World nodes",
      "edit_material on the World's node tree (the same arguments, node data included), all or nothing (one undo step; any bad entry changes nothing). get_material world:true reads it. The default nodes are "
      "\"Background\" and \"World Output\"; types: search_api kind=node (no BSDFs). HDRI: image_create hdr_base64 (.hdr or "
      ".exr bytes; png_base64 works too, without light above 1), then add ShaderNodeTexEnvironment with \"image\": the \"image\" it "
      "answered (or one a node of this scene already uses) and link its Color to Background.Color; no file is ever opened by path. To "
      "swap it, remove_nodes the old Environment node and add the new one in the same call.",
      "{\"type\":\"object\",\"properties\":{\"add_nodes\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"{type: idname, "
      "name, x, y, inputs: {}, props: {}, image}\"},\"inputs\":{\"type\":\"object\",\"description\":\"Node.Socket: value\"},"
      "\"props\":{\"type\":\"object\",\"description\":\"Node.Property: item\"},\"value\":{\"type\":\"object\"},"
      "\"ramp\":{\"type\":\"object\"},\"curves\":{\"type\":\"object\"},\"attribute\":{\"type\":\"object\"},"
      "\"sun_object\":{\"type\":\"object\"},\"links\":{\"type\":\"array\",\"items\":{\"type\":\"array\","
      "\"items\":{\"type\":\"string\"}},\"description\":\"[from Node.Output, to Node.Input]\"},\"unlinks\":{\"type\":\"array\",\"items\":"
      "{\"type\":\"string\"}},\"remove_nodes\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}}}}",
      true, false, true, t_edit_world },
};

McpToolTable mcp_tools_world_table(void) { return (McpToolTable){ k_world_tools, (int)(sizeof k_world_tools / sizeof k_world_tools[0]) }; }
