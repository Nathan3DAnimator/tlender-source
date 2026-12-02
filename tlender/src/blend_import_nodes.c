// .blend importer: materials. The file's node tree is read as stored (BlendNodeTree, kept in BlendImport), node groups
// expanded inline, and converted node by node into Tlender's (nodes.c uses Blender's idnames and socket identifiers):
// input values, properties (custom1/custom2/storage), links (through reroutes, group inputs/outputs and muted nodes),
// images (packed ones written to files). Older node types are mapped as Blender's versioning does (MixRGB,
// Separate/Combine RGB/HSV, Glossy, Velvet, the Principled BSDF of Blender <= 3.6).
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blend_import_internal.h"
#include "animprop.h"
#include "comp_nodes.h"
#include "geonodes.h"
#include "geometry.h"
#include "modifier.h"
#include "modifier_types.h"
#include "scene.h"
#include "image.h"
#include "imagelib.h"
#include "io_common.h"
#include "platform.h"
#include "sky.h"

// bNode.flag, bNodeLink.flag
enum { NODE_DO_OUTPUT = 1 << 6, NODE_MUTED = 1 << 9 };
enum { NODE_LINK_VALID = 1 << 1, NODE_LINK_MUTED = 1 << 4 };
// Material Output target (custom1)
enum { SHD_OUTPUT_ALL = 0, SHD_OUTPUT_EEVEE = 1, SHD_OUTPUT_CYCLES = 2 };
// Glossy distributions (custom1 of the BSDFs)
enum { SHD_GLOSSY_BECKMANN = 0, SHD_GLOSSY_SHARP = 1, SHD_GLOSSY_GGX = 2, SHD_GLOSSY_ASHIKHMIN = 3,
       SHD_GLOSSY_MULTI_GGX = 4 };
// Color ramp interpolations (ColorBand.ipotype)
enum { COLBAND_LINEAR = 0, COLBAND_EASE = 1, COLBAND_BSPLINE = 2, COLBAND_CARDINAL = 3, COLBAND_CONSTANT = 4 };

#define GROW(arr, count, cap)                                                   \
    do {                                                                        \
        if ((count) >= (cap)) {                                                 \
            (cap) = (cap) ? (cap) * 2 : 16;                                     \
            void* np_ = realloc((arr), sizeof *(arr) * (size_t)(cap));          \
            if (!np_) abort();                                                  \
            (arr) = np_;                                                        \
        }                                                                       \
    } while (0)

// ---------------------------------------------------------------------------
// The tree as stored
// ---------------------------------------------------------------------------

static void read_socket_value(BlendRef sock, BlendSocket* out) {
    uint64_t dv = blend_ptr(sock, "default_value", 0);
    if (!dv) return;
    const char* id = out->idname;
    if (strncmp(id, "NodeSocketFloat", 15) == 0) {
        BlendRef v = blend_ref_addr_in(sock, dv, "bNodeSocketValueFloat");
        out->value[0] = blend_float(v, "value", 0.0f);
        out->value_count = blend_ok(v) ? 1 : 0;
    } else if (strncmp(id, "NodeSocketVector", 16) == 0) {
        BlendRef v = blend_ref_addr_in(sock, dv, "bNodeSocketValueVector");
        out->value_count = blend_ok(v) ? 3 : 0;
        blend_floats(v, "value", out->value, 3);
    } else if (strncmp(id, "NodeSocketRotation", 18) == 0) {
        BlendRef v = blend_ref_addr_in(sock, dv, "bNodeSocketValueRotation");
        out->value_count = blend_ok(v) ? 3 : 0;
        blend_floats(v, "value_euler", out->value, 3);
    } else if (strncmp(id, "NodeSocketColor", 15) == 0) {
        BlendRef v = blend_ref_addr_in(sock, dv, "bNodeSocketValueRGBA");
        out->value_count = blend_ok(v) ? 4 : 0;
        blend_floats(v, "value", out->value, 4);
    } else if (strncmp(id, "NodeSocketInt", 13) == 0) {
        BlendRef v = blend_ref_addr_in(sock, dv, "bNodeSocketValueInt");
        out->value[0] = (float)blend_int(v, "value", 0);
        out->value_count = blend_ok(v) ? 1 : 0;
        if (blend_has(v, "min") && blend_has(v, "max")) {
            out->lo = (float)blend_int(v, "min", 0);
            out->hi = (float)blend_int(v, "max", -1);
        }
    } else if (strncmp(id, "NodeSocketBool", 14) == 0) {
        BlendRef v = blend_ref_addr_in(sock, dv, "bNodeSocketValueBoolean");
        out->value[0] = (float)blend_int(v, "value", 0);
        out->value_count = blend_ok(v) ? 1 : 0;
    } else if (strncmp(id, "NodeSocketMenu", 14) == 0) { // the compositor's menus (Blender 5.x): the item's enum value
        BlendRef v = blend_ref_addr_in(sock, dv, "bNodeSocketValueMenu");
        out->value[0] = (float)blend_int(v, "value", 0);
        out->value_count = blend_ok(v) ? 1 : 0;
    }
}

// Reads a tree; refs (when given) receives the bNode of each node, in the same order (caller frees).
static void read_node_tree(BlendRef nt, BlendNodeTree* tree, BlendRef** refs_out, int** link_flags) {
    memset(tree, 0, sizeof *tree);
    if (refs_out) *refs_out = NULL;
    if (link_flags) *link_flags = NULL;
    if (!blend_ok(nt)) return;
    int node_cap = 0, sock_cap = 0, link_cap = 0, ref_cap = 0, sp_cap = 0, lf_cap = 0;
    BlendRef* refs = NULL;
    const uint8_t** sock_p = NULL;
    int* lflags = NULL;
    for (BlendRef nd = blend_list_first(nt, "nodes"); blend_ok(nd) && tree->node_count < 100000; nd = blend_list_next(nd)) {
        GROW(tree->nodes, tree->node_count, node_cap);
        GROW(refs, tree->node_count, ref_cap);
        BlendNode* n = &tree->nodes[tree->node_count];
        memset(n, 0, sizeof *n);
        n->tl_node = -1;
        refs[tree->node_count] = nd;
        blend_str(nd, "name", n->name, sizeof n->name);
        blend_str(nd, "idname", n->idname, sizeof n->idname);
        blend_str(nd, "label", n->label, sizeof n->label);
        if (blend_floats(nd, "location", n->location, 2) == 0) {
            n->location[0] = blend_float(nd, "locx", 0.0f);
            n->location[1] = blend_float(nd, "locy", 0.0f);
        }
        BlendRef id = blend_deref(nd, "id");
        if (blend_is(id, "Image")) {
            bi_id_name(id, n->image, sizeof n->image);
            blend_str(id, "filepath|name", n->image_path, sizeof n->image_path);
        }
        for (int out = 0; out < 2; out++) {
            if (out) n->first_output = tree->socket_count;
            else n->first_input = tree->socket_count;
            for (BlendRef sk = blend_list_first(nd, out ? "outputs" : "inputs"); blend_ok(sk) && tree->socket_count < 1000000;
                 sk = blend_list_next(sk)) {
                GROW(tree->sockets, tree->socket_count, sock_cap);
                GROW(sock_p, tree->socket_count, sp_cap);
                BlendSocket* s = &tree->sockets[tree->socket_count];
                memset(s, 0, sizeof *s);
                sock_p[tree->socket_count] = sk.p;
                blend_str(sk, "name", s->name, sizeof s->name);
                blend_str(sk, "identifier", s->identifier, sizeof s->identifier);
                blend_str(sk, "idname", s->idname, sizeof s->idname);
                s->node = tree->node_count;
                s->is_output = out != 0;
                read_socket_value(sk, s);
                tree->socket_count++;
            }
            if (out) n->output_count = tree->socket_count - n->first_output;
            else n->input_count = tree->socket_count - n->first_input;
            // Older files number repeated identifiers with a dot ("Value.001") or repeat them ("Shader", "Shader");
            // newer ones use "Value_001"
            int first = out ? n->first_output : n->first_input, count = out ? n->output_count : n->input_count;
            for (int a = 0; a < count; a++) {
                char* id = tree->sockets[first + a].identifier;
                size_t len = strlen(id);
                if (len > 4 && id[len - 4] == '.' && id[len - 3] >= '0' && id[len - 3] <= '9' && id[len - 2] >= '0' &&
                    id[len - 2] <= '9' && id[len - 1] >= '0' && id[len - 1] <= '9')
                    id[len - 4] = '_';
            }
            for (int a = 1; a < count; a++) {
                int dup = 0;
                for (int b = 0; b < a; b++)
                    if (strcmp(tree->sockets[first + a].identifier, tree->sockets[first + b].identifier) == 0) dup++;
                if (dup) {
                    char base[BLEND_NAME_LEN];
                    snprintf(base, sizeof base, "%s", tree->sockets[first + a].identifier);
                    snprintf(tree->sockets[first + a].identifier, BLEND_NAME_LEN, "%.55s_%03d", base, dup);
                }
            }
        }
        tree->node_count++;
    }
    for (BlendRef lk = blend_list_first(nt, "links"); blend_ok(lk); lk = blend_list_next(lk)) {
        BlendRef fn = blend_deref(lk, "fromnode"), tn = blend_deref(lk, "tonode");
        BlendRef fs = blend_deref(lk, "fromsock"), ts = blend_deref(lk, "tosock");
        BlendLink L = { -1, -1, -1, -1 };
        for (int i = 0; i < tree->node_count; i++) {
            if (refs[i].p == fn.p) L.from_node = i;
            if (refs[i].p == tn.p) L.to_node = i;
        }
        if (L.from_node < 0 || L.to_node < 0) continue;
        const BlendNode* a = &tree->nodes[L.from_node];
        const BlendNode* b = &tree->nodes[L.to_node];
        for (int i = a->first_output; i < a->first_output + a->output_count; i++)
            if (sock_p[i] == fs.p) L.from_socket = i;
        for (int i = b->first_input; i < b->first_input + b->input_count; i++)
            if (sock_p[i] == ts.p) L.to_socket = i;
        if (L.from_socket < 0 || L.to_socket < 0) continue;
        GROW(tree->links, tree->link_count, link_cap);
        GROW(lflags, tree->link_count, lf_cap);
        lflags[tree->link_count] = blend_int(lk, "flag", NODE_LINK_VALID);
        tree->links[tree->link_count++] = L;
        tree->sockets[L.to_socket].linked = true;
    }
    free(sock_p);
    if (refs_out) *refs_out = refs;
    else free(refs);
    if (link_flags) *link_flags = lflags;
    else free(lflags);
}

void bi_free_tree(BlendNodeTree* t) {
    free(t->nodes);
    free(t->sockets);
    free(t->links);
    free(t->fans);
    memset(t, 0, sizeof *t);
}

static const BlendSocket* node_input(const BlendNodeTree* t, int node, const char* names) {
    const BlendNode* n = &t->nodes[node];
    for (const char* alt = names;;) {
        const char* bar = strchr(alt, '|');
        size_t len = bar ? (size_t)(bar - alt) : strlen(alt);
        for (int i = 0; i < n->input_count; i++) {
            const BlendSocket* s = &t->sockets[n->first_input + i];
            if ((strncmp(s->identifier, alt, len) == 0 && s->identifier[len] == '\0') ||
                (strncmp(s->name, alt, len) == 0 && s->name[len] == '\0'))
                return s;
        }
        if (!bar) return NULL;
        alt = bar + 1;
    }
}

static void extract_principled(BlendMaterial* m) {
    const BlendNodeTree* t = &m->tree;
    BlendPrincipled* p = &m->principled;
    int best = -1;
    for (int i = 0; i < t->node_count; i++) {
        if (strcmp(t->nodes[i].idname, "ShaderNodeBsdfPrincipled") != 0) continue;
        if (best < 0) best = i;
        for (int l = 0; l < t->link_count; l++) // the node feeding a Material Output wins
            if (t->links[l].from_node == i && strcmp(t->nodes[t->links[l].to_node].idname, "ShaderNodeOutputMaterial") == 0) {
                best = i;
                break;
            }
    }
    if (best < 0) return;
    p->found = true;
    p->node = best;
    static const struct { int input; const char* names; float def[4]; } inputs[BP_INPUT_COUNT] = {
        { BP_BASE_COLOR, "Base Color", { 0.8f, 0.8f, 0.8f, 1.0f } },
        { BP_METALLIC, "Metallic", { 0 } },
        { BP_ROUGHNESS, "Roughness", { 0.5f } },
        { BP_IOR, "IOR", { 1.5f } },
        { BP_ALPHA, "Alpha", { 1.0f } },
        { BP_EMISSION_COLOR, "Emission Color|Emission", { 1, 1, 1, 1 } },
        { BP_EMISSION_STRENGTH, "Emission Strength", { 0.0f } },
        { BP_TRANSMISSION, "Transmission Weight|Transmission", { 0 } },
        { BP_COAT, "Coat Weight|Clearcoat", { 0 } },
        { BP_COAT_ROUGHNESS, "Coat Roughness|Clearcoat Roughness", { 0.03f } },
        { BP_SHEEN, "Sheen Weight|Sheen", { 0 } },
        { BP_SHEEN_ROUGHNESS, "Sheen Roughness", { 0.5f } },
        { BP_SUBSURFACE, "Subsurface Weight|Subsurface", { 0 } },
        { BP_SPECULAR, "Specular IOR Level|Specular", { 0.5f } },
    };
    float vals[BP_INPUT_COUNT][4];
    for (int k = 0; k < BP_INPUT_COUNT; k++) {
        memcpy(vals[k], inputs[k].def, sizeof vals[k]);
        const BlendSocket* s = node_input(t, best, inputs[k].names);
        if (!s) continue;
        if (s->value_count) memcpy(vals[k], s->value, sizeof(float) * (size_t)s->value_count);
        if (s->linked) p->linked |= 1u << k;
    }
    memcpy(p->base_color, vals[BP_BASE_COLOR], sizeof p->base_color);
    p->metallic = vals[BP_METALLIC][0];
    p->roughness = vals[BP_ROUGHNESS][0];
    p->ior = vals[BP_IOR][0];
    p->alpha = vals[BP_ALPHA][0];
    memcpy(p->emission_color, vals[BP_EMISSION_COLOR], sizeof p->emission_color);
    p->emission_strength = vals[BP_EMISSION_STRENGTH][0];
    p->transmission_weight = vals[BP_TRANSMISSION][0];
    p->coat_weight = vals[BP_COAT][0];
    p->coat_roughness = vals[BP_COAT_ROUGHNESS][0];
    p->sheen_weight = vals[BP_SHEEN][0];
    p->sheen_roughness = vals[BP_SHEEN_ROUGHNESS][0];
    p->subsurface_weight = vals[BP_SUBSURFACE][0];
    p->specular_ior_level = vals[BP_SPECULAR][0];
}

// ---------------------------------------------------------------------------
// Images: the file of an Image datablock (packed images written next to the .blend)
// ---------------------------------------------------------------------------

enum { IMA_SRC_FILE = 1, IMA_SRC_SEQUENCE = 2, IMA_SRC_MOVIE = 3, IMA_SRC_GENERATED = 4, IMA_SRC_VIEWER = 5,
       IMA_SRC_TILED = 6 };

static bool file_exists(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static const char* base_name(const char* p) {
    const char* b = p;
    for (; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

// A missing image found by its file name next to the .blend: in its folder or a textures folder there or one level up
// (models downloaded with their textures keep the author's absolute paths). Each folder is listed once per import and
// the names compared without case (as Windows opens them); the path keeps the stored spelling of the name.
static const char* const NAME_DIRS[] = { "", "textures/", "Textures/", "../textures/", "../Textures/", "tex/", "maps/" };

typedef struct NameList {
    char** names;
    int count, cap;
} NameList;

static void name_list_add(void* user, const char* name) {
    NameList* l = user;
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        char** n = realloc(l->names, sizeof *n * (size_t)cap);
        if (!n) return;
        l->names = n;
        l->cap = cap;
    }
    size_t len = strlen(name);
    char* d = malloc(len + 1);
    if (!d) return;
    memcpy(d, name, len + 1);
    l->names[l->count++] = d;
}

static bool name_ieq(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x < 128) x = tolower(x);
        if (y < 128) y = tolower(y);
        if (x != y) return false;
    }
    return *a == *b;
}

void bi_name_lists_free(Ctx* c) {
    for (int i = 0; i < 8; i++) {
        for (int k = 0; k < c->name_count[i]; k++) free(c->name_list[i][k]);
        free(c->name_list[i]);
        c->name_list[i] = NULL;
        c->name_count[i] = 0;
        c->name_listed[i] = false;
    }
    c->name_base[0] = '\0';
}

static bool find_by_name(Ctx* c, const char* stored, char* out, size_t cap) {
    const char* name = base_name(stored);
    if (!name[0]) return false;
    bool off = getenv("TLENDER_A8_OFF") != NULL; // a file open per folder, as before A8 (the test compares both)
    if (off) {
        for (size_t i = 0; i < sizeof NAME_DIRS / sizeof NAME_DIRS[0]; i++) {
            int w = snprintf(out, cap, "%s/%s%s", c->dir, NAME_DIRS[i], name);
            if (w > 0 && (size_t)w < cap && file_exists(out)) return true;
        }
        return false;
    }
    if (strcmp(c->name_base, c->dir) != 0) { // another folder (a library's): list again
        bi_name_lists_free(c);
        snprintf(c->name_base, sizeof c->name_base, "%s", c->dir);
    }
    for (size_t i = 0; i < sizeof NAME_DIRS / sizeof NAME_DIRS[0]; i++) {
        if (!c->name_listed[i]) {
            char dir[1100];
            snprintf(dir, sizeof dir, "%s/%s", c->dir, NAME_DIRS[i]);
            NameList l = { NULL, 0, 0 };
            tl_list_dir(dir, name_list_add, &l);
            c->name_list[i] = l.names;
            c->name_count[i] = l.count;
            c->name_listed[i] = true;
        }
        for (int k = 0; k < c->name_count[i]; k++) {
            if (!name_ieq(c->name_list[i][k], name)) continue;
            int w = snprintf(out, cap, "%s/%s%s", c->dir, NAME_DIRS[i], name);
            if (w > 0 && (size_t)w < cap) return true;
        }
    }
    return false;
}

// 0: no file at path; 1: a file with these bytes; -1: another file.
static int file_holds(const char* path, const uint8_t* data, size_t size) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return 0;
    int r = 1;
    uint8_t buf[65536];
    size_t at = 0, n;
    while (r == 1 && (n = fread(buf, 1, sizeof buf, f)) > 0) {
        if (at + n > size || memcmp(buf, data + at, n) != 0) r = -1;
        at += n;
    }
    fclose(f);
    return r == 1 && at == size ? 1 : -1;
}

// The packed tiles of a UDIM image written to the extraction folder at one pattern ("brick.<UDIM>.png", or
// "brick_1.<UDIM>.png" when other files already take those names), each tile at its number. false: nothing written.
static bool extract_tiles(Ctx* c, BlendRef ima, const char* name_pattern, char* out) {
    if (!c->img_dir_state) {
        if (c->opt.textures_dir && c->opt.textures_dir[0] && io_make_dir(c->opt.textures_dir))
            snprintf(c->img_dir, sizeof c->img_dir, "%s", c->opt.textures_dir);
        else
            io_embedded_dir(c->path ? c->path : "import.blend", c->img_dir, sizeof c->img_dir);
        c->img_dir_state = c->img_dir[0] ? 1 : 2;
    }
    if (c->img_dir_state != 1) return false;
    const char* tok = strstr(name_pattern, "<UDIM>");
    if (!tok) tok = strstr(name_pattern, "<UVTILE>");
    if (!tok) return false;
    int pre = (int)(tok - name_pattern);
    char sep = pre > 0 && strchr("._-", name_pattern[pre - 1]) ? name_pattern[pre - 1] : '.';
    int stem = pre > 0 && strchr("._-", name_pattern[pre - 1]) ? pre - 1 : pre;
    for (int k = 0; k < 100; k++) {
        char cand[TL_IMAGE_PATH_LEN], tile_path[TL_IMAGE_PATH_LEN];
        if (k) snprintf(cand, sizeof cand, "%s/%.*s_%d%c%s", c->img_dir, stem, name_pattern, k, sep, tok);
        else snprintf(cand, sizeof cand, "%s/%s", c->img_dir, name_pattern);
        bool free_slot = true;
        for (BlendRef p = blend_list_first(ima, "packedfiles"); blend_ok(p) && free_slot; p = blend_list_next(p)) {
            BlendRef pf = blend_deref(p, "packedfile");
            size_t avail = 0;
            const uint8_t* data = blend_ok(pf) ? blend_ptr_data(pf, "data", &avail) : NULL;
            size_t size = blend_ok(pf) ? (size_t)blend_num(pf, "size", 0, 0.0) : 0;
            if (!data || !size || size > avail) continue;
            image_tile_key(cand, blend_int(p, "tile_number", IMAGE_UDIM_FIRST), tile_path, sizeof tile_path);
            free_slot = file_holds(tile_path, data, size) >= 0;
        }
        if (!free_slot) continue;
        int written = 0;
        for (BlendRef p = blend_list_first(ima, "packedfiles"); blend_ok(p); p = blend_list_next(p)) {
            BlendRef pf = blend_deref(p, "packedfile");
            size_t avail = 0;
            const uint8_t* data = blend_ok(pf) ? blend_ptr_data(pf, "data", &avail) : NULL;
            size_t size = blend_ok(pf) ? (size_t)blend_num(pf, "size", 0, 0.0) : 0;
            if (!data || !size || size > avail) continue;
            image_tile_key(cand, blend_int(p, "tile_number", IMAGE_UDIM_FIRST), tile_path, sizeof tile_path);
            if (file_holds(tile_path, data, size) == 0) {
                FILE* f = tl_fopen(tile_path, "wb");
                bool ok = f && fwrite(data, 1, size, f) == size;
                if (f && fclose(f) != 0) ok = false;
                if (!ok) continue;
            }
            image_cache_reload(tile_path); // an earlier import may have left another image in the cache under this name
            written++;
        }
        if (!written) return false;
        c->imp->extracted_images += written;
        snprintf(out, TL_IMAGE_PATH_LEN, "%s", cand);
        return true;
    }
    return false;
}

// A UDIM image (source Tiled): its packed tiles extracted (at one pattern), else its file pattern made absolute (or the
// tiles found by name next to the .blend). Its ImageTile list (numbers and labels) goes to the import scene's image
// list, which the merge hands to the target scene.
static void tiled_image_file(Ctx* c, BlendRef ima, const char* stored, char* out) {
    BlendImport* imp = c->imp;
    char name_pattern[TL_IMAGE_PATH_LEN] = "";
    if (stored[0] && !image_tile_tokenize(base_name(stored), name_pattern, sizeof name_pattern)) name_pattern[0] = '\0';
    if (!name_pattern[0]) { // nothing to name the files after: the image's name
        char idn[128];
        bi_id_name(ima, idn, sizeof idn);
        if (!image_tile_tokenize(idn, name_pattern, sizeof name_pattern)) snprintf(name_pattern, sizeof name_pattern, "%s.<UDIM>.png", idn);
    }
    imp->images++;
    if (blend_ok(blend_list_first(ima, "packedfiles"))) {
        if (!extract_tiles(c, ima, name_pattern, out)) {
            imp->packed_images++;
            out[0] = '\0';
            return;
        }
    } else if (stored[0]) {
        bi_abs_path(c, stored, out, TL_IMAGE_PATH_LEN);
        if (!image_key_is_tiled(out)) { // a tiled image whose path lost its token
            char tok[TL_IMAGE_PATH_LEN];
            if (image_tile_tokenize(out, tok, sizeof tok)) snprintf(out, TL_IMAGE_PATH_LEN, "%s", tok);
        }
        int found[IMAGE_UDIM_MAX - IMAGE_UDIM_FIRST + 1];
        if (image_detect_tiles(out, found, (int)(sizeof found / sizeof *found)) <= 0) {
            char first[TL_IMAGE_PATH_LEN], at[TL_IMAGE_PATH_LEN];
            BlendRef t0 = blend_list_first(ima, "tiles");
            image_tile_key(out, blend_ok(t0) ? blend_int(t0, "tile_number", IMAGE_UDIM_FIRST) : IMAGE_UDIM_FIRST, first,
                           sizeof first);
            if (find_by_name(c, first, at, sizeof at)) { // the tiles next to the .blend: the pattern in that folder
                snprintf(out, TL_IMAGE_PATH_LEN, "%.*s%s", (int)(base_name(at) - at), at, base_name(out));
                imp->found_images++;
            } else {
                imp->missing_images++;
            }
        }
    } else {
        return; // generated tiles that were never saved: nothing to read
    }
    // The tile list and labels
    int n = 0;
    for (BlendRef t = blend_list_first(ima, "tiles"); blend_ok(t); t = blend_list_next(t)) n++;
    SceneImageTile* tiles = n ? calloc((size_t)n, sizeof *tiles) : NULL;
    int k = 0;
    for (BlendRef t = blend_list_first(ima, "tiles"); tiles && blend_ok(t); t = blend_list_next(t), k++) {
        tiles[k].number = blend_int(t, "tile_number", IMAGE_UDIM_FIRST + k);
        blend_str(t, "label", tiles[k].label, sizeof tiles[k].label);
        imagegen_default(&tiles[k].gen);
    }
    char cs[68], idn[TL_NAME_LEN];
    blend_str(blend_member(ima, "colorspace_settings"), "name", cs, sizeof cs);
    bool data = (cs[0] && !strstr(cs, "sRGB")) || strstr(cs, "Linear") || strstr(cs, "linear");
    int i = imagelib_add(c->s, out, bi_id_name(ima, idn, sizeof idn), data ? IMAGE_COLORSPACE_NONCOLOR : IMAGE_COLORSPACE_SRGB);
    if (i >= 0) imagelib_set_tiles(c->s, i, tiles, k, blend_int(ima, "active_tile_index", 0));
    free(tiles);
}

// The packed file of an Image (the first ImagePackedFile, else the old single PackedFile): its bytes and the name and
// extension it is written under (the packed file's or the image's file name, the extension from the bytes).
static bool packed_file(BlendRef ima, const char* stored, char* name, size_t name_cap, const char** ext_out,
                        const uint8_t** data_out, size_t* size_out) {
    BlendRef ipf = blend_list_first(ima, "packedfiles");
    BlendRef pf = blend_ok(ipf) ? blend_deref(ipf, "packedfile") : blend_deref(ima, "packedfile");
    if (!blend_ok(pf)) return false;
    size_t avail = 0;
    const uint8_t* data = blend_ptr_data(pf, "data", &avail);
    size_t size = (size_t)blend_num(pf, "size", 0, 0.0);
    if (size > avail) size = avail;
    if (!data || !size) return false;
    char pfpath[1100] = "";
    if (blend_ok(ipf)) blend_str(ipf, "filepath", pfpath, sizeof pfpath);
    const char* from = base_name(pfpath[0] ? pfpath : stored);
    if (from[0]) snprintf(name, name_cap, "%s", from);
    else bi_id_name(ima, name, name_cap);
    const char* stored_ext = strrchr(name, '.');
    const char* ext = io_image_ext_of(data, size);
    static char ext_buf[16];
    if (!ext) {
        snprintf(ext_buf, sizeof ext_buf, "%s", stored_ext && stored_ext[1] ? stored_ext + 1 : "png");
        ext = ext_buf;
    }
    char* dot = strrchr(name, '.');
    if (dot && dot != name) *dot = '\0';
    *ext_out = ext;
    *data_out = data;
    *size_out = size;
    return true;
}

// The folder packed images are written to (made on the first one).
static void images_dir(Ctx* c) {
    if (c->img_dir_state) return;
    if (c->opt.textures_dir && c->opt.textures_dir[0] && io_make_dir(c->opt.textures_dir))
        snprintf(c->img_dir, sizeof c->img_dir, "%s", c->opt.textures_dir);
    else
        io_embedded_dir(c->path ? c->path : "import.blend", c->img_dir, sizeof c->img_dir);
    c->img_dir_state = c->img_dir[0] ? 1 : 2;
}

// A8: the packed images the file's node trees use, written (or found written by an earlier import: read back to
// compare) on every core before the objects are built; image_file takes the result. Only the images whose name no
// other packed image shares (nor makes with a ".NNN"): those that collide keep the one-by-one order of before, so the
// numbering is the same.
typedef struct PfJob {
    const char* dir;
    char name[128];
    char ext[16];
    const uint8_t* data;
    size_t size;
    char* out;
    uint8_t* ok;
} PfJob;

static void pf_job(void* arg, int i) {
    PfJob* j = (PfJob*)arg + i;
    *j->ok = io_extract_file(j->dir, j->name, j->ext, j->data, j->size, j->out, TL_IMAGE_PATH_LEN) ? 1 : 0;
}

static bool name_numbered(const char* n) { // "wood.001"
    size_t l = strlen(n);
    return l > 4 && n[l - 4] == '.' && isdigit((unsigned char)n[l - 3]) && isdigit((unsigned char)n[l - 2]) &&
           isdigit((unsigned char)n[l - 1]);
}

void bi_images_prefetch(Ctx* c) {
    if (!c->opt.materials || getenv("TLENDER_A8_OFF")) return;
    const BlendFile* f = c->f;
    PfJob* jobs = NULL;
    const void** keys = NULL;
    int n = 0, cap = 0;
    for (int b = 0; b < f->block_count; b++) { // the node trees: materials, worlds, node groups
        uint32_t code = f->blocks[b].code;
        bool own = code == BLEND_CODE('N', 'T', 0, 0);
        if (code != BLEND_CODE('M', 'A', 0, 0) && code != BLEND_CODE('W', 'O', 0, 0) && !own) continue;
        BlendRef id = blend_ref_block(f, &f->blocks[b], 0);
        BlendRef nt = own ? id : blend_deref(id, "nodetree");
        for (BlendRef nd = blend_list_first(nt, "nodes"); blend_ok(nd); nd = blend_list_next(nd)) {
            BlendRef ima = blend_deref(nd, "id");
            if (!blend_is(ima, "Image") || blend_int(ima, "source", IMA_SRC_FILE) == IMA_SRC_TILED) continue;
            bool seen = false;
            for (int k = 0; k < n && !seen; k++) seen = keys[k] == ima.p;
            if (seen) continue;
            char stored[1100];
            blend_str(ima, "filepath|name", stored, sizeof stored);
            PfJob j;
            memset(&j, 0, sizeof j);
            const char* ext;
            if (!packed_file(ima, stored, j.name, sizeof j.name, &ext, &j.data, &j.size)) continue;
            snprintf(j.ext, sizeof j.ext, "%s", ext);
            if (n == cap) {
                cap = cap ? cap * 2 : 32;
                PfJob* nj = realloc(jobs, sizeof *nj * (size_t)cap);
                const void** nk = realloc(keys, sizeof *nk * (size_t)cap);
                if (nj) jobs = nj;
                if (nk) keys = nk;
                if (!nj || !nk) break;
            }
            jobs[n] = j;
            keys[n++] = ima.p;
        }
    }
    // names that collide (the same name, one a prefix of another's ".NNN", or numbered themselves): left out
    bool* skip = calloc((size_t)(n ? n : 1), sizeof *skip);
    for (int a = 0; skip && a < n; a++) {
        if (name_numbered(jobs[a].name)) skip[a] = true;
        size_t la = strlen(jobs[a].name);
        for (int b2 = 0; b2 < n; b2++) {
            if (b2 == a) continue;
            if (!strcmp(jobs[a].name, jobs[b2].name) ||
                (!strncmp(jobs[a].name, jobs[b2].name, la) && jobs[b2].name[la] == '.'))
                skip[a] = skip[b2] = true;
        }
    }
    int m = 0;
    for (int k = 0; skip && k < n; k++) m += !skip[k];
    if (m >= 2) {
        images_dir(c);
        if (c->img_dir_state == 1) {
            c->pf_path = calloc((size_t)m, sizeof *c->pf_path);
            c->pf_ok = calloc((size_t)m, 1);
            PfJob* run = malloc(sizeof *run * (size_t)m);
            if (c->pf_path && c->pf_ok && run) {
                int w = 0;
                for (int k = 0; k < n; k++) {
                    if (skip[k]) continue;
                    run[w] = jobs[k];
                    run[w].dir = c->img_dir;
                    run[w].out = c->pf_path[w];
                    run[w].ok = &c->pf_ok[w];
                    ptrmap_set(&c->pf_map, keys[k], w);
                    w++;
                }
                tl_parallel_for(m, pf_job, run);
            }
            free(run);
        }
    }
    free(skip);
    free(jobs);
    free(keys);
}

// The file of an Image (once per datablock): its path made absolute, a packed image written to the extraction folder
// (io_embedded_dir, an identical file from an earlier import reused) or the image found by name next to the .blend.
// "" when there is no file at all; a missing file keeps its path (rendered magenta, like Blender does).
double bi_prof_images; // TLENDER_BLEND_PROFILE: seconds spent finding / extracting the images' files
double bi_prof_packed; // ...of which the packed ones
int bi_prof_counts[2];

static const char* image_file_impl(Ctx* c, BlendRef ima);
static const char* image_file(Ctx* c, BlendRef ima) {
    int known = ptrmap_get(&c->img_map, ima.p);
    if (known >= 0) return c->img_paths[known];
    double t0 = tl_time_seconds();
    const char* r = image_file_impl(c, ima);
    bi_prof_images += tl_time_seconds() - t0;
    return r;
}

static const char* image_file_impl(Ctx* c, BlendRef ima) {
    GROW(c->img_paths, c->img_count, c->img_cap);
    int idx = c->img_count++;
    ptrmap_set(&c->img_map, ima.p, idx);
    char* out = c->img_paths[idx];
    out[0] = '\0';
    BlendImport* imp = c->imp;
    int src = blend_int(ima, "source", IMA_SRC_FILE);
    char stored[1100];
    blend_str(ima, "filepath|name", stored, sizeof stored);
    if (src == IMA_SRC_TILED) { // UDIM: every tile
        tiled_image_file(c, ima, stored, out);
        return out;
    }
    // Packed: the first ImagePackedFile (2.8+; UDIM tiles and stereo views have more), else the old single PackedFile
    BlendRef ipf = blend_list_first(ima, "packedfiles");
    BlendRef pf = blend_ok(ipf) ? blend_deref(ipf, "packedfile") : blend_deref(ima, "packedfile");
    if (blend_ok(pf)) {
        double tp = tl_time_seconds();
        bi_prof_counts[0]++;
        char name[128];
        const char* ext;
        const uint8_t* data;
        size_t size;
        if (packed_file(ima, stored, name, sizeof name, &ext, &data, &size)) {
            images_dir(c);
            int pre = ptrmap_get(&c->pf_map, ima.p); // extracted ahead, on its own thread (A8)
            bool ok = pre >= 0 ? c->pf_ok[pre] != 0
                               : c->img_dir_state == 1 && io_extract_file(c->img_dir, name, ext, data, size, out, TL_IMAGE_PATH_LEN);
            if (pre >= 0 && ok) snprintf(out, TL_IMAGE_PATH_LEN, "%s", c->pf_path[pre]);
            if (ok) {
                bi_prof_packed += tl_time_seconds() - tp;
                imp->extracted_images++;
                imp->images++;
                image_cache_reload(out); // an earlier import may have left another image in the cache under this name
                return out;
            }
        }
        imp->packed_images++;
        return out;
    }
    if (src == IMA_SRC_GENERATED || src == IMA_SRC_VIEWER || !stored[0]) return out;
    bi_abs_path(c, stored, out, TL_IMAGE_PATH_LEN);
    imp->images++;
    if (file_exists(out)) return out;
    char found[TL_IMAGE_PATH_LEN];
    if (find_by_name(c, out, found, sizeof found)) {
        snprintf(out, TL_IMAGE_PATH_LEN, "%s", found);
        imp->found_images++;
        return out;
    }
    imp->missing_images++;
    return out;
}

// ---------------------------------------------------------------------------
// Node groups: the material's tree followed by the nodes of each group instance (Blender evaluates groups inline)
// ---------------------------------------------------------------------------

#define MAX_GROUP_DEPTH 16
#define MAX_FLAT_NODES 20000

typedef struct Flat {
    BlendNodeTree t;  // node names inside groups are "Group/Node"
    BlendRef* refs;   // the bNode of each node
    int* lflags;      // bNodeLink.flag of each link
    int* owner;       // the group node whose instance holds the node, -1 at the material's level
    int* depth;       // group nesting
    bool* expanded;   // a group node whose nodes were added
} Flat;

static void* grow_to(void* p, size_t count, size_t elem) {
    void* q = realloc(p, elem * (count ? count : 1));
    if (!q) abort();
    return q;
}

static void flat_append(Flat* fl, const BlendNodeTree* g, const BlendRef* grefs, const int* glf, int owner) {
    BlendNodeTree* t = &fl->t;
    int n0 = t->node_count, s0 = t->socket_count, l0 = t->link_count;
    size_t nn = (size_t)(n0 + g->node_count), ns = (size_t)(s0 + g->socket_count), nl = (size_t)(l0 + g->link_count);
    t->nodes = grow_to(t->nodes, nn, sizeof *t->nodes);
    t->sockets = grow_to(t->sockets, ns, sizeof *t->sockets);
    t->links = grow_to(t->links, nl, sizeof *t->links);
    fl->refs = grow_to(fl->refs, nn, sizeof *fl->refs);
    fl->owner = grow_to(fl->owner, nn, sizeof *fl->owner);
    fl->depth = grow_to(fl->depth, nn, sizeof *fl->depth);
    fl->expanded = grow_to(fl->expanded, nn, sizeof *fl->expanded);
    fl->lflags = grow_to(fl->lflags, nl, sizeof *fl->lflags);
    for (int k = 0; k < g->node_count; k++) {
        BlendNode* n = &t->nodes[n0 + k];
        *n = g->nodes[k];
        n->first_input += s0;
        n->first_output += s0;
        n->tl_node = -1;
        if (owner >= 0) snprintf(n->name, sizeof n->name, "%.31s/%.31s", t->nodes[owner].name, g->nodes[k].name);
        fl->refs[n0 + k] = grefs[k];
        fl->owner[n0 + k] = owner;
        fl->depth[n0 + k] = owner >= 0 ? fl->depth[owner] + 1 : 0;
        fl->expanded[n0 + k] = false;
    }
    for (int k = 0; k < g->socket_count; k++) {
        t->sockets[s0 + k] = g->sockets[k];
        t->sockets[s0 + k].node += n0;
    }
    for (int k = 0; k < g->link_count; k++) {
        BlendLink L = g->links[k];
        L.from_node += n0;
        L.to_node += n0;
        L.from_socket += s0;
        L.to_socket += s0;
        t->links[l0 + k] = L;
        fl->lflags[l0 + k] = glf ? glf[k] : NODE_LINK_VALID;
    }
    t->node_count = (int)nn;
    t->socket_count = (int)ns;
    t->link_count = (int)nl;
}

static bool is_group_node(const char* idname) {
    return strcmp(idname, "ShaderNodeGroup") == 0 || strcmp(idname, "NodeCustomGroup") == 0 ||
           strcmp(idname, "ShaderNodeCustomGroup") == 0 || strcmp(idname, "CompositorNodeGroup") == 0;
}

// The material's tree with the nodes of every group instance after it (nested groups too).
static void flat_build(Ctx* c, Flat* fl, const BlendNodeTree* top, const BlendRef* refs, const int* lflags) {
    memset(fl, 0, sizeof *fl);
    flat_append(fl, top, refs, lflags, -1);
    for (int i = 0; i < fl->t.node_count; i++) {
        if (!is_group_node(fl->t.nodes[i].idname) || (blend_int(fl->refs[i], "flag", 0) & NODE_MUTED)) continue;
        BlendRef gt = blend_deref(fl->refs[i], "id");
        BlendNodeTree g;
        BlendRef* grefs = NULL;
        int* glf = NULL;
        read_node_tree(blend_is(gt, "bNodeTree") ? gt : blend_null(), &g, &grefs, &glf);
        if (!g.node_count || fl->depth[i] >= MAX_GROUP_DEPTH || fl->t.node_count + g.node_count > MAX_FLAT_NODES) {
            c->imp->node_groups++; // a group linked from another file has no nodes here
        } else {
            flat_append(fl, &g, grefs, glf, i);
            fl->expanded[i] = true;
            c->imp->expanded_groups++;
        }
        bi_free_tree(&g);
        free(grefs);
        free(glf);
    }
}

static void flat_free(Flat* fl) {
    bi_free_tree(&fl->t);
    free(fl->refs);
    free(fl->lflags);
    free(fl->owner);
    free(fl->depth);
    free(fl->expanded);
    memset(fl, 0, sizeof *fl);
}

// ---------------------------------------------------------------------------
// Conversion to Tlender's nodes
// ---------------------------------------------------------------------------

// Converting the scene's compositing tree: its own Group Input / Output are nodes (bi_compositing).
static bool s_comp_import;

// K_GROUP: an expanded group node, K_GROUP_IN / K_GROUP_OUT: its Group Input / Output nodes (links pass through them);
// K_MUTED: a muted node (Blender passes its inputs through).
typedef enum Kind { K_NODE = 0, K_REROUTE, K_SKIP, K_UNKNOWN, K_GROUP, K_GROUP_IN, K_GROUP_OUT, K_MUTED } Kind;

// Older idnames and the type they became (Blender's versioning); sockets renamed by the alias tables below.
static int node_type_of(const char* idname, Kind* kind, bool* approx) {
    *kind = K_NODE;
    *approx = false;
    if (strcmp(idname, "NodeReroute") == 0) {
        *kind = K_REROUTE;
        return 0;
    }
    if (strcmp(idname, "NodeFrame") == 0) {
        *kind = K_SKIP;
        return 0;
    }
    if (strcmp(idname, "NodeGroupInput") == 0 || strcmp(idname, "NodeGroupOutput") == 0) {
        *kind = idname[9] == 'I' ? K_GROUP_IN : K_GROUP_OUT;
        return 0;
    }
    const NodeDef* d = node_def_by_idname(idname);
    if (d) return d->type;
    static const struct { const char* idname; int type; bool approx; } legacy[] = {
        { "ShaderNodeBsdfGlossy", NODE_BSDF_GLOSSY, false },
        { "ShaderNodeBsdfVelvet", NODE_BSDF_SHEEN, false },
        { "ShaderNodeMixRGB", NODE_MIX, false },
        { "ShaderNodeSeparateRGB", NODE_SEPARATE_COLOR, false },
        { "ShaderNodeSeparateHSV", NODE_SEPARATE_COLOR, false },
        { "ShaderNodeCombineRGB", NODE_COMBINE_COLOR, false },
        { "ShaderNodeCombineHSV", NODE_COMBINE_COLOR, false },
        { "ShaderNodeTexMusgrave", NODE_TEX_NOISE, true },
        // Without an equivalent in Tlender: the closest node (the Tangent node gives the UV tangent)
        { "ShaderNodeTangent", NODE_GEOMETRY, true },
        // The compositor's own copies of the shared nodes (Blender <= 4.x)
        { "CompositorNodeMath", NODE_MATH, false },
        { "CompositorNodeMixRGB", NODE_MIX, false },
        { "CompositorNodeValToRGB", NODE_COLOR_RAMP, false },
        { "CompositorNodeValue", NODE_VALUE, false },
        { "CompositorNodeGamma", NODE_GAMMA, false },
        { "CompositorNodeMapRange", NODE_MAP_RANGE, false },
    };
    for (size_t i = 0; i < sizeof legacy / sizeof legacy[0]; i++)
        if (strcmp(idname, legacy[i].idname) == 0) {
            *approx = legacy[i].approx;
            return legacy[i].type;
        }
    *kind = K_UNKNOWN;
    return 0;
}

// The Tlender name of a Blender socket identifier on a node type ("" = the same).
static const char* socket_alias(const char* idname, const char* ident, bool output, bool principled_v1) {
    static const struct { const char* idname; bool output; const char* from; const char* to; } t[] = {
        { "ShaderNodeMix", false, "Factor_Float", "Factor" },
        { "ShaderNodeMix", false, "Factor_Vector", "Factor" },
        { "ShaderNodeMixRGB", false, "Fac", "Factor" },
        { "ShaderNodeMixRGB", false, "Color1", "A_Color" },
        { "ShaderNodeMixRGB", false, "Color2", "B_Color" },
        { "ShaderNodeMixRGB", true, "Color", "Result_Color" },
        { "CompositorNodeMixRGB", false, "Fac", "Factor" },
        { "CompositorNodeMixRGB", false, "Image", "A_Color" },
        { "CompositorNodeMixRGB", false, "Image_001", "B_Color" },
        { "CompositorNodeMixRGB", true, "Image", "Result_Color" },
        { "CompositorNodeValToRGB", true, "Image", "Color" },
        { "CompositorNodeGamma", false, "Image", "Color" },
        { "CompositorNodeGamma", true, "Image", "Color" },
        { "ShaderNodeSeparateRGB", false, "Image", "Color" },
        { "ShaderNodeSeparateRGB", true, "R", "Red" },
        { "ShaderNodeSeparateRGB", true, "G", "Green" },
        { "ShaderNodeSeparateRGB", true, "B", "Blue" },
        { "ShaderNodeSeparateHSV", true, "H", "Red" },
        { "ShaderNodeSeparateHSV", true, "S", "Green" },
        { "ShaderNodeSeparateHSV", true, "V", "Blue" },
        { "ShaderNodeCombineRGB", false, "R", "Red" },
        { "ShaderNodeCombineRGB", false, "G", "Green" },
        { "ShaderNodeCombineRGB", false, "B", "Blue" },
        { "ShaderNodeCombineRGB", true, "Image", "Color" },
        { "ShaderNodeCombineHSV", false, "H", "Red" },
        { "ShaderNodeCombineHSV", false, "S", "Green" },
        { "ShaderNodeCombineHSV", false, "V", "Blue" },
        { "ShaderNodeBsdfVelvet", false, "Sigma", "Roughness" },
        { "ShaderNodeFloatCurve", false, "Fac", "Factor" },
        { "ShaderNodeTexMusgrave", true, "Fac", "Fac" },
        { "ShaderNodeTexMusgrave", true, "Height", "Fac" },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        if (t[i].output == output && strcmp(t[i].idname, idname) == 0 && strcmp(t[i].from, ident) == 0) return t[i].to;
    if (principled_v1 && !output && strcmp(idname, "ShaderNodeBsdfPrincipled") == 0) {
        static const struct { const char* from; const char* to; } v1[] = {
            { "Subsurface", "Subsurface Scale" }, { "Specular", "Specular IOR Level" }, { "Clearcoat", "Coat Weight" },
            { "Clearcoat Roughness", "Coat Roughness" }, { "Clearcoat Normal", "Coat Normal" },
            { "Transmission", "Transmission Weight" }, { "Sheen", "Sheen Weight" }, { "Emission", "Emission Color" },
        };
        for (size_t i = 0; i < sizeof v1 / sizeof v1[0]; i++)
            if (strcmp(v1[i].from, ident) == 0) return v1[i].to;
    }
    return ident;
}

static int def_input(const NodeDef* d, const char* name) {
    for (int i = 0; i < d->nin; i++)
        if (strcmp(socket_ident(&d->in[i]), name) == 0) return i;
    // The compositing tree's Group Output: its interface socket ("Socket_0") is the image
    if (d->type == CMP_NODE_GROUP_OUTPUT && strncmp(name, "Socket_", 7) == 0 && d->nin > 0) return 0;
    return -1;
}

static int def_output(const NodeDef* d, const char* name) {
    for (int i = 0; i < d->nout; i++)
        if (strcmp(socket_ident(&d->out[i]), name) == 0) return i;
    if (d->type == CMP_NODE_GROUP_INPUT && strncmp(name, "Socket_", 7) == 0 && d->nout > 0) return 0;
    return -1;
}

static int glossy_dist(int blender) { return blender == SHD_GLOSSY_GGX || blender == SHD_GLOSSY_SHARP ? DIST_GGX : DIST_MULTI_GGX; }

// An Attribute node's name that reads a UV map (Tlender meshes keep one: the render map): the maps of the meshes
// read so far, and the usual names of UV maps ("UVMap", "uv", "st", "map1", "UVChannel_1", "TEXCOORD_0"...).
static bool is_uv_name(const Ctx* c, const char* name) {
    if (!name[0]) return false;
    for (int i = 0; i < c->imp->mesh_extra_count; i++)
        for (int k = 0; k < c->imp->mesh_extra[i].uv_count; k++)
            if (strcmp(c->imp->mesh_extra[i].uv_names[k], name) == 0) return true;
    char low[256];
    size_t n = 0;
    for (; name[n] && n + 1 < sizeof low; n++) low[n] = (char)(name[n] >= 'A' && name[n] <= 'Z' ? name[n] + 32 : name[n]);
    low[n] = '\0';
    return strncmp(low, "uv", 2) == 0 || strncmp(low, "texcoord", 8) == 0 || strcmp(low, "st") == 0 ||
           strcmp(low, "map1") == 0;
}

// CurveMapping (RGB / Vector / Float Curves) into Node.ramp rows (x, y, curve, handle, 0). True when approximated
// (more points than Tlender keeps, black/white levels).
enum { CUMA_HANDLE_VECTOR = 1 << 1, CUMA_HANDLE_AUTO_ANIM = 1 << 2, CUMA_EXTEND_EXTRAPOLATE = 1 << 4 };
static bool read_curves(Ctx* c, Node* n, BlendRef st) {
    if (!blend_ok(st)) return false;
    int curves = n->type == NODE_RGB_CURVE || n->type == CMP_NODE_CURVE_RGB ? 4 : n->type == NODE_VECTOR_CURVE ? 3 : 1;
    const BlendField* fd = blend_field(c->f, st.st, "cm");
    const BlendStruct* cms = blend_struct_by_name(c->f, "CurveMap");
    if (!fd || !cms) return true;
    bool approx = false;
    int flag = blend_int(st, "flag", 0);
    n->prop[0] = (flag & CUMA_EXTEND_EXTRAPOLATE) != 0;
    n->ramp_count = 0;
    for (int k = 0; k < curves && k < fd->count; k++) {
        BlendRef cm = { c->f, cms, st.p + fd->offset + (size_t)cms->size * (size_t)k, st.block };
        int tot = blend_int(cm, "totpoint", 0);
        for (int i = 0; i < tot; i++) {
            BlendRef p = blend_deref_index(cm, "curve", (size_t)i);
            if (!blend_ok(p)) break;
            if (n->ramp_count >= RAMP_MAX_STOPS) {
                approx = true;
                break;
            }
            float* r = n->ramp[n->ramp_count++];
            int pf = blend_int(p, "flag", 0);
            r[0] = blend_float(p, "x", 0.0f);
            r[1] = blend_float(p, "y", 0.0f);
            r[2] = (float)k;
            r[3] = (float)(pf & CUMA_HANDLE_VECTOR ? CURVE_HANDLE_VECTOR : pf & CUMA_HANDLE_AUTO_ANIM ? CURVE_HANDLE_AUTO_ANIM
                                                                                                  : CURVE_HANDLE_AUTO);
            r[4] = 0.0f;
        }
    }
    // Black/white levels (RGB Curves) other than 0 / 1 change the input first
    float black[3] = { 0, 0, 0 }, white[3] = { 1, 1, 1 };
    blend_floats(st, "black", black, 3);
    blend_floats(st, "white", white, 3);
    if (n->type != CMP_NODE_CURVE_RGB) // (the compositor's levels are inputs)
        for (int k = 0; k < 3; k++) approx |= black[k] != 0.0f || white[k] != 1.0f;
    return approx;
}

// Blender's subsurface method (SHD_SUBSURFACE_BURLEY 3, RANDOM_WALK 4, RANDOM_WALK_SKIN 5) as SSS_*; older values (cubic,
// gaussian) are Random Walk, Blender's default.
static int sss_method(int v) { return v == 5 ? SSS_RANDOM_WALK_SKIN : v == 3 ? SSS_BURLEY : SSS_RANDOM_WALK; }

// Properties of a node from its bNode (custom1/2, storage) into Tlender's prop[]; true when approximated.
static bool node_props(Ctx* c, Node* n, BlendRef nd, const char* idname) {
    int c1 = blend_int(nd, "custom1", 0), c2 = blend_int(nd, "custom2", 0);
    BlendRef st = blend_deref(nd, "storage");
    bool approx = false;
    switch (n->type) {
    case NODE_BSDF_PRINCIPLED:
    case NODE_BSDF_GLASS:
    case NODE_BSDF_GLOSSY:
        n->prop[0] = glossy_dist(c1);
        approx = c1 == SHD_GLOSSY_BECKMANN || c1 == SHD_GLOSSY_ASHIKHMIN || strcmp(idname, "ShaderNodeBsdfRefraction") == 0;
        if (c1 == SHD_GLOSSY_SHARP && n->type != NODE_BSDF_PRINCIPLED) { // Sharp (<= 3.6): GGX without roughness
            const NodeDef* d = node_def(n->type);
            int r = def_input(d, "Roughness");
            if (r >= 0) n->in[r][0] = 0.0f;
        }
        if (n->type == NODE_BSDF_PRINCIPLED) n->prop[1] = sss_method(c2); // subsurface_method in custom2
        break;
    case NODE_SUBSURFACE_SCATTERING: n->prop[0] = sss_method(c1); break; // falloff in custom1
    case NODE_BSDF_TOON: n->prop[0] = c1 == 1 ? TOON_GLOSSY : TOON_DIFFUSE; break; // component
    case NODE_BSDF_METALLIC: // distribution in custom1, the Fresnel type in custom2 (0 physical conductor, 1 F82)
        n->prop[0] = glossy_dist(c1);
        n->prop[1] = c2 == 0 ? METAL_PHYSICAL : METAL_F82;
        approx = c1 == SHD_GLOSSY_BECKMANN;
        break;
    case NODE_BSDF_REFRACTION: approx = c1 == SHD_GLOSSY_BECKMANN; break; // Blender's default Beckmann reads as GGX
    case NODE_MATH:
        n->prop[0] = c1 >= 0 && c1 < MATH_COUNT ? c1 : MATH_ADD;
        n->prop[1] = (c2 & 1) != 0;
        approx = c1 < 0 || c1 >= MATH_COUNT;
        break;
    case NODE_VECTOR_MATH:
        n->prop[0] = c1 >= 0 && c1 < VMATH_COUNT ? c1 : VMATH_ADD;
        approx = c1 < 0 || c1 >= VMATH_COUNT;
        break;
    case NODE_MIX:
        if (strstr(idname, "NodeMixRGB")) { // the shader's and the compositor's (<= 4.x)
            n->prop[0] = MIX_DATA_COLOR;
            n->prop[1] = c1 >= 0 && c1 < BLEND_COUNT ? c1 : BLEND_MIX;
            n->prop[2] = 1;
            n->prop[3] = (c2 & 2) != 0; // SHD_MIXRGB_CLAMP
        } else {
            int dt = blend_int(st, "data_type", 2); // SOCK_FLOAT 0, SOCK_VECTOR 1, SOCK_RGBA 2
            n->prop[0] = dt == 0 ? MIX_DATA_FLOAT : dt == 1 ? MIX_DATA_VECTOR : MIX_DATA_COLOR;
            int bt = blend_int(st, "blend_type", 0);
            n->prop[1] = bt >= 0 && bt < BLEND_COUNT ? bt : BLEND_MIX;
            n->prop[2] = blend_int(st, "clamp_factor", 1) != 0;
            n->prop[3] = blend_int(st, "clamp_result", 0) != 0;
            approx = dt > 2 || (dt == 1 && blend_int(st, "factor_mode", 0) != 0); // rotation, non-uniform factor
        }
        break;
    case NODE_MAP_RANGE:
        n->prop[0] = blend_int(st, "interpolation_type", c2);
        if (n->prop[0] < 0 || n->prop[0] > MAP_RANGE_SMOOTHERSTEP) n->prop[0] = MAP_RANGE_LINEAR;
        n->prop[1] = blend_ok(st) && blend_has(st, "clamp") ? blend_int(st, "clamp", 1) != 0 : c1 != 0;
        approx = blend_int(st, "data_type", 10) != 10; // vectors
        break;
    case NODE_CLAMP: n->prop[0] = c1 == 1 ? CLAMP_RANGE : CLAMP_MINMAX; break;
    case NODE_MAPPING: n->prop[0] = c1 >= 0 && c1 <= MAPPING_NORMAL ? c1 : MAPPING_POINT; break;
    case NODE_BUMP: n->prop[0] = c1 != 0; break;
    case NODE_SEPARATE_COLOR:
    case NODE_COMBINE_COLOR:
        if (strstr(idname, "HSV")) n->prop[0] = COLOR_MODE_HSV;
        else if (strstr(idname, "RGB")) n->prop[0] = COLOR_MODE_RGB;
        else {
            int mode = blend_int(st, "mode", 0);
            n->prop[0] = mode >= 0 && mode <= COLOR_MODE_HSL ? mode : COLOR_MODE_RGB;
        }
        break;
    case NODE_TEX_NOISE: { // NodeTexNoise: dimensions 1..4, type (SHD_NOISE_*, the NOISE_* values), normalize
        bool musgrave = strstr(idname, "Musgrave") != NULL; // <= 4.0: NodeTexMusgrave (musgrave_type, no normalize)
        int dims = blend_int(st, "dimensions", 3), type = blend_int(st, musgrave ? "musgrave_type" : "type", NOISE_FBM);
        n->prop[0] = (dims < 1 ? 1 : dims > 4 ? 4 : dims) - 1;
        n->prop[1] = type >= NOISE_MULTIFRACTAL && type <= NOISE_HETERO_TERRAIN ? type : NOISE_FBM;
        n->prop[2] = musgrave ? 0 : blend_ok(st) ? blend_int(st, "normalize", 1) != 0 : 1;
        break;
    }
    case NODE_TEX_VORONOI: {
        int feat = blend_int(st, "feature", 0), dist = blend_int(st, "distance", 0);
        n->prop[0] = feat == 1 ? VORONOI_F2 : VORONOI_F1;
        n->prop[1] = dist >= 0 && dist <= VORONOI_CHEBYCHEV ? dist : VORONOI_EUCLIDEAN;
        approx = feat > 1 || dist > VORONOI_CHEBYCHEV || blend_int(st, "dimensions", 3) != 3;
        break;
    }
    case NODE_TEX_BRICK: { // NodeTexBrick: the frequencies (props: index + 1), offset and squash (Tlender's inputs)
        int of = blend_int(st, "offset_freq", 2), sf = blend_int(st, "squash_freq", 2);
        n->prop[0] = (of < 1 ? 1 : of > 10 ? 10 : of) - 1;
        n->prop[1] = (sf < 1 ? 1 : sf > 10 ? 10 : sf) - 1;
        n->in[10][0] = blend_float(st, "offset", 0.5f);
        n->in[11][0] = blend_float(st, "squash", 1.0f);
        approx = of > 10 || sf > 10;
        break;
    }
    case NODE_TEX_MAGIC: { // NodeTexMagic.depth
        int depth = blend_int(st, "depth", 2);
        n->prop[0] = depth < 0 ? 0 : depth > 10 ? 10 : depth;
        break;
    }
    case NODE_TEX_GRADIENT: {
        // SHD_BLEND_*: radial 4 and spherical 6 (Tlender keeps the menu's order)
        int g = blend_int(st, "gradient_type", 0);
        n->prop[0] = g == 4 ? GRADIENT_RADIAL : g == 6 ? GRADIENT_SPHERICAL : g >= 0 && g <= 5 ? g : GRADIENT_LINEAR;
        break;
    }
    case NODE_TEX_WAVE: {
        int wt = blend_int(st, "wave_type", 0);
        n->prop[0] = wt == 1 ? WAVE_RINGS : WAVE_BANDS;
        // Before 2.90 the waves had no direction (diagonal bands, spherical rings) and the sine started half a period
        // later: Blender's versioning sets those and a phase offset of pi/2
        bool old = blend_ok(st) && !blend_has(st, "bands_direction");
        int dir = old ? 3 : wt == 1 ? blend_int(st, "rings_direction", 0) : blend_int(st, "bands_direction", 0);
        n->prop[1] = dir >= 0 && dir <= 3 ? dir : 0;
        int prof = blend_int(st, "wave_profile", 0);
        n->prop[2] = prof >= 0 && prof <= WAVE_PROFILE_TRI ? prof : WAVE_PROFILE_SIN;
        if (old && prof == WAVE_PROFILE_SIN) {
            int ph = def_input(node_def(NODE_TEX_WAVE), "Phase Offset");
            if (ph >= 0) n->in[ph][0] = (float)(TL_PI * 0.5);
        }
        break;
    }
    case NODE_TEX_WHITE_NOISE: approx = c1 != 3; break; // dimensions
    case NODE_TEX_IMAGE: {
        int interp = blend_int(st, "interpolation", 0), ext = blend_int(st, "extension", 0);
        n->prop[0] = interp == 1 ? IMAGE_INTERP_CLOSEST : IMAGE_INTERP_LINEAR;
        n->prop[1] = ext >= 0 && ext <= 3 ? ext : IMAGE_EXT_REPEAT;
        approx = interp >= 2 || blend_int(st, "projection", 0) != 0; // cubic/smart, box/sphere/tube
        BlendRef ima = blend_deref(nd, "id");
        n->prop[2] = IMAGE_COLORSPACE_SRGB;
        if (blend_is(ima, "Image")) {
            char cs[68];
            blend_str(blend_member(ima, "colorspace_settings"), "name", cs, sizeof cs);
            // Tlender has sRGB and Non-Color (raw); linear spaces read as raw data are the same
            if (cs[0] && !strstr(cs, "sRGB")) n->prop[2] = IMAGE_COLORSPACE_NONCOLOR;
            if (strstr(cs, "Linear") || strstr(cs, "linear")) n->prop[2] = IMAGE_COLORSPACE_NONCOLOR;
            snprintf(n->image, sizeof n->image, "%s", image_file(c, ima));
            int am = blend_int(ima, "alpha_mode", IMAGE_ALPHA_STRAIGHT); // the same values as Blender's
            n->prop[3] = am >= 0 && am <= IMAGE_ALPHA_NONE ? am : IMAGE_ALPHA_STRAIGHT;
            // Cycles before 5.1 reads a Premultiplied byte image as a Straight one (measured in 5.0)
            if (n->prop[3] == IMAGE_ALPHA_PREMUL && c->f->version < 501) n->prop[3] = IMAGE_ALPHA_STRAIGHT;
            int src = blend_int(ima, "source", IMA_SRC_FILE);
            if (src == IMA_SRC_SEQUENCE || src == IMA_SRC_MOVIE) bi_image_animation(c, ima, n->image, blend_member(st, "iuser"));
            approx |= src == IMA_SRC_GENERATED;
        }
        break;
    }
    case NODE_TEX_ENVIRONMENT: { // NodeTexEnvironment: projection and interpolation as Blender's (SHD_PROJ_*, SHD_INTERP_*)
        int interp = blend_int(st, "interpolation", 0), proj = blend_int(st, "projection", 0);
        n->prop[0] = interp >= 0 && interp <= 3 ? interp : IMAGE_INTERP_LINEAR;
        n->prop[1] = proj == ENV_MIRROR_BALL ? ENV_MIRROR_BALL : ENV_EQUIRECTANGULAR;
        approx = interp >= 2; // cubic / smart read as linear
        BlendRef ima = blend_deref(nd, "id");
        n->prop[2] = IMAGE_COLORSPACE_SRGB;
        if (blend_is(ima, "Image")) {
            char cs[68];
            blend_str(blend_member(ima, "colorspace_settings"), "name", cs, sizeof cs);
            if (cs[0] && !strstr(cs, "sRGB")) n->prop[2] = IMAGE_COLORSPACE_NONCOLOR; // float images are linear anyway
            snprintf(n->image, sizeof n->image, "%s", image_file(c, ima));
        }
        break;
    }
    case NODE_TEX_SKY: { // NodeTexSky (sky.h): the model (DNA 0 Preetham, 1 Hosek, 2 Single / Nishita, 3 Multiple) and settings
        int model = blend_int(st, "sky_model", SKY_DNA_SINGLE);
        n->prop[0] = sky_menu_from_dna(model);
        n->in[TSKY_SUN_DISC][0] = blend_int(st, "sun_disc", 1) != 0 ? 1.0f : 0.0f;
        n->in[TSKY_SUN_SIZE][0] = blend_float(st, "sun_size", 0.009512044f);
        n->in[TSKY_SUN_INTENSITY][0] = blend_float(st, "sun_intensity", 1.0f);
        n->in[TSKY_SUN_ELEVATION][0] = blend_float(st, "sun_elevation", 0.2617994f);
        n->in[TSKY_SUN_ROTATION][0] = blend_float(st, "sun_rotation", 0.0f);
        n->in[TSKY_ALTITUDE][0] = blend_float(st, "altitude", 100.0f);
        n->in[TSKY_AIR][0] = blend_float(st, "air_density", 1.0f);
        n->in[TSKY_AEROSOL][0] = blend_has(st, "aerosol_density") ? blend_float(st, "aerosol_density", 1.0f) : blend_float(st, "dust_density", 1.0f);
        n->in[TSKY_OZONE][0] = blend_float(st, "ozone_density", 1.0f);
        n->in[TSKY_TURBIDITY][0] = blend_float(st, "turbidity", 2.2f);
        n->in[TSKY_GROUND_ALBEDO][0] = blend_float(st, "ground_albedo", 0.3f);
        approx = model == SKY_DNA_PREETHAM || model == SKY_DNA_HOSEK; // rendered by the physical model
        break;
    }
    case NODE_NORMAL_MAP: { // the space: in the storage since 5.1 (custom1 before); the convention since 5.1
        int sp = blend_ok(st) && blend_has(st, "space") ? blend_int(st, "space", 0) : c1;
        n->prop[0] = sp >= 0 && sp <= NMAP_BLENDER_WORLD ? sp : NMAP_TANGENT;
        n->prop[1] = blend_int(st, "convention", 0) == 1;
        approx = blend_int(st, "base", 0) != 0; // the displaced normal as the base
        break;
    }
    case NODE_DISPLACEMENT: n->prop[0] = c1 == NMAP_WORLD ? 1 : 0; break; // SHD_SPACE_OBJECT 1, SHD_SPACE_WORLD 2
    case NODE_VECTOR_DISPLACEMENT: n->prop[0] = c1 >= 0 && c1 <= NMAP_WORLD ? c1 : NMAP_TANGENT; break;
    case NODE_VECTOR_ROTATE:
        n->prop[0] = c1 >= 0 && c1 <= VROT_EULER_XYZ ? c1 : VROT_AXIS;
        n->prop[1] = c2 != 0;
        break;
    case NODE_BSDF_HAIR_PRINCIPLED: { // NodeShaderHairPrincipled: the same values as Tlender's (CHIANG 0, HUANG 1; COLOR 0,
        int model = blend_int(st, "model", HAIR_MODEL_CHIANG), par = blend_int(st, "parametrization", HAIR_PARAM_COLOR);
        n->prop[0] = model == HAIR_MODEL_HUANG ? HAIR_MODEL_HUANG : HAIR_MODEL_CHIANG; // MELANIN 1, ABSORPTION 2)
        n->prop[1] = par >= HAIR_PARAM_COLOR && par <= HAIR_PARAM_ABSORPTION ? par : HAIR_PARAM_COLOR;
        break;
    }
    case NODE_BSDF_HAIR: n->prop[0] = c1 == 1; break; // SHD_HAIR_REFLECTION 0, SHD_HAIR_TRANSMISSION 1
    case NODE_ATTRIBUTE: {
        // Geometry attributes Tlender has: the UV map (the mesh's maps by name; other color/float attributes read zero)
        char name[256] = "";
        blend_str(st, "name", name, sizeof name);
        n->prop[0] = blend_int(st, "type", 0) == 0 && is_uv_name(c, name) ? 1 : 0;
        if (n->prop[0] == 0) snprintf(n->image, sizeof n->image, "%s", name); // by name: mesh attributes, volume grids
        approx = n->prop[0] == 0 && blend_int(st, "type", 0) != 0; // object / instancer / view layer attributes
        break;
    }
    case NODE_COLOR_ATTRIBUTE: { // the color attribute by name (layer_name), "" the first one
        char name[256] = "";
        blend_str(st, "layer_name", name, sizeof name);
        snprintf(n->image, sizeof n->image, "%s", name);
        break;
    }
    case NODE_AMBIENT_OCCLUSION:
        n->prop[0] = (c2 & 1) != 0; // SHD_AO_INSIDE
        n->prop[1] = (c2 & 2) != 0; // SHD_AO_LOCAL
        approx = true;
        break;
    case NODE_BEVEL:
    case NODE_WIREFRAME:
        n->prop[0] = n->type == NODE_WIREFRAME && c1 != 0;
        approx = true;
        break;
    case NODE_RGB_CURVE:
    case NODE_VECTOR_CURVE:
    case NODE_FLOAT_CURVE: approx = read_curves(c, n, st); break;
    case CMP_NODE_CURVE_RGB: approx = read_curves(c, n, st); break;
    case CMP_NODE_IMAGE: {
        BlendRef ima = blend_deref(nd, "id");
        if (blend_is(ima, "Image")) snprintf(n->image, sizeof n->image, "%s", image_file(c, ima));
        break;
    }
    case CMP_NODE_DEFOCUS: { // NodeDefocus: the settings are not sockets
        const NodeDef* d = node_def(n->type);
        int bk = blend_int(st, "bktype", 0);
        n->in[def_input(d, "bokeh")][0] = (float)bk;
        n->in[def_input(d, "angle")][0] = blend_float(st, "rotation", 0.0f);
        n->in[def_input(d, "f_stop")][0] = blend_float(st, "fstop", 128.0f);
        n->in[def_input(d, "blur_max")][0] = blend_float(st, "maxblur", 16.0f);
        n->in[def_input(d, "use_zbuffer")][0] = blend_int(st, "no_zbuf", 1) ? 0.0f : 1.0f;
        n->in[def_input(d, "z_scale")][0] = blend_float(st, "scale", 1.0f);
        break;
    }
    case CMP_NODE_SEPARATE_COLOR:
    case CMP_NODE_COMBINE_COLOR: // NodeCMPCombSepColor
        n->prop[0] = blend_int(st, "mode", 0);
        n->prop[1] = blend_int(st, "ycc_mode", 1);
        break;
    case CMP_NODE_FILE_OUTPUT: { // the folder and the file name (5.x), or the base path (4.x)
        char dir[512] = "", name[256] = "";
        blend_str(st, "directory|base_path", dir, sizeof dir);
        blend_str(st, "file_name", name, sizeof name);
        size_t dl = strlen(dir);
        snprintf(n->image, sizeof n->image, "%s%s%s", dir, dl && dir[dl - 1] != '/' && dir[dl - 1] != '\\' && name[0] ? "/" : "", name);
        approx = true; // one image (the Image input); the format is the scene's
        break;
    }
    case NODE_GEOMETRY: approx = strcmp(idname, "ShaderNodeTangent") == 0; break;
    case NODE_BSDF_DIFFUSE: approx = strcmp(idname, "ShaderNodeSubsurfaceScattering") == 0; break;
    case NODE_COLOR_RAMP: {
        int ipo = blend_int(st, "ipotype", COLBAND_LINEAR);
        static const int ipos[5] = { RAMP_LINEAR, RAMP_EASE, RAMP_BSPLINE, RAMP_CARDINAL, RAMP_CONSTANT }; // COLBAND_*
        n->prop[0] = ipo >= 0 && ipo < 5 ? ipos[ipo] : RAMP_LINEAR;
        approx = blend_int(st, "color_mode", 0) != 0; // HSV / HSL blending
        int tot = blend_int(st, "tot", 0);
        if (tot > RAMP_MAX_STOPS) {
            tot = RAMP_MAX_STOPS;
            approx = true;
        }
        const BlendField* fd = blend_field(c->f, st.st, "data");
        const BlendStruct* cb = blend_struct_by_name(c->f, "CBData");
        if (fd && cb && tot > 0) {
            n->ramp_count = 0;
            for (int i = 0; i < tot && i < fd->count; i++) {
                BlendRef e = { c->f, cb, st.p + fd->offset + (size_t)cb->size * (size_t)i, st.block };
                float* r = n->ramp[n->ramp_count++];
                r[0] = blend_float(e, "pos", 0.0f);
                r[1] = blend_float(e, "r", 0.0f);
                r[2] = blend_float(e, "g", 0.0f);
                r[3] = blend_float(e, "b", 0.0f);
                r[4] = blend_float(e, "a", 1.0f);
            }
            node_ramp_sort(n);
        }
        break;
    }
    default: break;
    }
    return approx;
}

// The Principled BSDF of Blender <= 3.6 into the 4.0 one, as Blender's versioning_400 does (values only; the inputs
// that became colors from floats take the base color as the tint).
static bool principled_v1(const BlendNodeTree* t, int node, Node* n, const NodeDef* d) {
    const BlendSocket* sub = node_input(t, node, "Subsurface");
    if (!node_input(t, node, "Subsurface Color") && !node_input(t, node, "Clearcoat")) return false;
    bool approx = false;
    const BlendSocket* base = node_input(t, node, "Base Color");
    const BlendSocket* subcol = node_input(t, node, "Subsurface Color");
    float* bc = n->in[def_input(d, "Base Color")];
    if (sub && (sub->value[0] > 0.0f || sub->linked)) {
        // Base Color becomes a mix of it and the Subsurface Color by the old Subsurface; the weight 1, the old value
        // the scale.
        float f = sub->linked ? 1.0f : sub->value[0];
        if (subcol && subcol->value_count >= 3)
            for (int k = 0; k < 3; k++) bc[k] = bc[k] * (1.0f - f) + subcol->value[k] * f;
        n->in[def_input(d, "Subsurface Weight")][0] = 1.0f;
        approx |= sub->linked; // a linked Base / Subsurface Color: a Mix node before the Base Color (convert_tree)
    } else {
        n->in[def_input(d, "Subsurface Weight")][0] = 0.0f;
        n->in[def_input(d, "Subsurface Scale")][0] = 0.05f; // the new input's default
    }
    // Specular Tint: white toward the (new) base color by the old factor; Sheen Tint: white
    const BlendSocket* st = node_input(t, node, "Specular Tint");
    int si = def_input(d, "Specular Tint");
    if (st && st->value_count == 1) {
        float f = st->value[0];
        for (int j = 0; j < 3; j++) n->in[si][j] = 1.0f - f + f * bc[j];
        n->in[si][3] = 1.0f;
        approx |= st->linked;
    }
    int ht = def_input(d, "Sheen Tint");
    for (int j = 0; j < 4; j++) n->in[ht][j] = 1.0f;
    // The new coat and sheen are stronger: Blender scales the old weights (by 0.25 and 0.2)
    n->in[def_input(d, "Coat Weight")][0] *= 0.25f;
    n->in[def_input(d, "Sheen Weight")][0] *= 0.2f;
    approx |= (node_input(t, node, "Clearcoat") && node_input(t, node, "Clearcoat")->linked) ||
              (node_input(t, node, "Sheen") && node_input(t, node, "Sheen")->linked);
    // Emission Strength came in 2.91 (1 for older files); without an Emission input at all, the new defaults stay
    if (!node_input(t, node, "Emission Strength") && node_input(t, node, "Emission")) n->in[def_input(d, "Emission Strength")][0] = 1.0f;
    return approx;
}

// Socket kinds for conversions: float (also int and bool), vector, color, shader.
enum { SK_FLOAT, SK_VECTOR, SK_COLOR, SK_SHADER, SK_OTHER };
static int socket_kind(const BlendSocket* s) {
    if (strncmp(s->idname, "NodeSocketFloat", 15) == 0 || strncmp(s->idname, "NodeSocketInt", 13) == 0 ||
        strncmp(s->idname, "NodeSocketBool", 14) == 0)
        return SK_FLOAT;
    if (strncmp(s->idname, "NodeSocketVector", 16) == 0) return SK_VECTOR;
    if (strncmp(s->idname, "NodeSocketColor", 15) == 0) return SK_COLOR;
    if (strncmp(s->idname, "NodeSocketShader", 16) == 0) return SK_SHADER;
    return SK_OTHER;
}

static int socket_by_identifier(const BlendNodeTree* t, int node, bool output, const char* ident) {
    const BlendNode* n = &t->nodes[node];
    int first = output ? n->first_output : n->first_input, count = output ? n->output_count : n->input_count;
    for (int i = first; i < first + count; i++)
        if (strcmp(t->sockets[i].identifier, ident) == 0) return i;
    return -1;
}

// The input a muted node passes to an output (Blender's internal links: the best matching type, linked inputs
// preferred), -1 for none.
static int muted_input(const BlendNodeTree* t, const int* in_link, int node, int out_socket) {
    int ok = socket_kind(&t->sockets[out_socket]);
    int best = -1, best_pri = -1;
    bool best_linked = false;
    const BlendNode* n = &t->nodes[node];
    for (int i = n->first_input; i < n->first_input + n->input_count; i++) {
        int ik = socket_kind(&t->sockets[i]);
        if (ik == SK_OTHER) continue;
        int pri;
        if (ok == SK_SHADER || ik == SK_SHADER) pri = ok == ik ? 3 : -1;
        else if (ok == ik) pri = 3;
        else if (ok != SK_FLOAT && ik != SK_FLOAT) pri = 2; // color <-> vector
        else pri = 1;
        if (pri < 0) continue;
        bool linked = in_link[i] >= 0;
        if (pri > best_pri || (linked && !best_linked)) {
            best = i;
            best_pri = pri;
            best_linked = linked;
        }
    }
    return best;
}

// Where a link's data comes from: a converted node's output, a constant (an unlinked group or muted node input), or
// nothing (the destination keeps its own value).
typedef struct Src {
    int node, socket;          // flat node and socket of a converted node's output; -1 for none
    const BlendSocket* value;  // else this socket's default value (when not NULL)
    bool dropped;              // the source is a node that was left out (unknown or past the node limit)
    bool through_float;        // crossed a float group socket: Blender converts the data to a float there
} Src;

typedef struct Conv {
    const Flat* fl;
    const Kind* kind;
    const int* in_link;   // the valid link into each socket, -1
    const int* group_out; // the active Group Output of each expanded group node, -1
    const int* tl;        // the Tlender node of each flat node, -1
} Conv;

static Src resolve(const Conv* v, int from, int fsock) {
    const BlendNodeTree* t = &v->fl->t;
    Src r = { -1, -1, NULL, false, false };
    for (int guard = 0; guard < 4096; guard++) {
        int in = -1;
        switch (v->kind[from]) {
        case K_NODE:
            if (v->tl[from] < 0) r.dropped = true;
            else r.node = from, r.socket = fsock;
            return r;
        case K_REROUTE: in = t->nodes[from].input_count ? t->nodes[from].first_input : -1; break;
        case K_MUTED: in = muted_input(t, v->in_link, from, fsock); break;
        case K_GROUP_IN: { // the group node's input of the same identifier
            int g = v->fl->owner[from];
            in = g >= 0 && v->kind[g] == K_GROUP ? socket_by_identifier(t, g, false, t->sockets[fsock].identifier) : -1;
            break;
        }
        case K_GROUP: { // the Group Output's input of the same identifier
            int go = v->group_out[from];
            in = go >= 0 ? socket_by_identifier(t, go, false, t->sockets[fsock].identifier) : -1;
            break;
        }
        case K_SKIP: return r;
        default: r.dropped = true; return r;
        }
        if (in < 0) return r;
        if (v->kind[from] == K_GROUP_IN || v->kind[from] == K_GROUP)
            r.through_float |= socket_kind(&t->sockets[in]) == SK_FLOAT;
        int l = v->in_link[in];
        if (l < 0) {
            if (v->kind[from] != K_REROUTE) r.value = &t->sockets[in];
            return r;
        }
        from = t->links[l].from_node;
        fsock = t->links[l].from_socket;
    }
    return r;
}

// A constant from a group or muted node input into a node input (Blender's conversions between socket types).
// Hidden inputs (Normal, Vector of the textures...) stay unlinked: Blender unlinks them so they use their implicit
// value.
static void apply_value(Node* n, const SocketDef* sd, int di, const BlendSocket* s) {
    if (!s->value_count || (sd->flags & SOCKF_HIDE_VALUE) || sd->type == SOCK_SHADER) return;
    float v[4] = { s->value[0], s->value[0], s->value[0], 1.0f };
    if (s->value_count >= 3) memcpy(v, s->value, sizeof(float) * 3);
    if (s->value_count == 4) v[3] = s->value[3];
    if (sd->type == SOCK_FLOAT) {
        if (s->value_count == 4) v[0] = 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2];
        else if (s->value_count == 3) v[0] = (v[0] + v[1] + v[2]) / 3.0f;
        n->in[di][0] = v[0];
    } else {
        memcpy(n->in[di], v, sizeof v);
    }
}

// Location of a node in its tree: absolute since 4.4 ("location"), before relative to the parent frames.
static void raw_location(const Flat* fl, int i, float* x, float* y) {
    *x = fl->t.nodes[i].location[0];
    *y = fl->t.nodes[i].location[1];
    if (blend_has(fl->refs[i], "location")) return;
    int depth = 0;
    for (BlendRef p = blend_deref(fl->refs[i], "parent"); blend_ok(p) && depth++ < 16; p = blend_deref(p, "parent")) {
        *x += blend_float(p, "locx", 0.0f);
        *y += blend_float(p, "locy", 0.0f);
    }
}

// The flattened tree of a material into a Tlender tree. The nodes reached from the active output come first, so a tree
// past the node limit keeps what renders.
// The datablock whose tree is being converted (the audit's lines: BlendImport.lost)
static char g_tree_owner[80];
static void bi_internal_principled(Ctx* c, BlendRef ma, NodeTree* t, int p);

static void convert_tree(Ctx* c, Flat* fl, NodeTree* out) {
    BlendImport* imp = c->imp;
    const BlendNodeTree* t = &fl->t;
    nodetree_init(out);
    int n = t->node_count;
    int* tl = bi_calloc((size_t)n + 1, sizeof(int));
    Kind* kind = bi_calloc((size_t)n + 1, sizeof(Kind));
    int* types = bi_calloc((size_t)n + 1, sizeof(int));
    bool* approx = bi_calloc((size_t)n + 1, sizeof(bool));
    int* in_link = bi_calloc((size_t)t->socket_count + 1, sizeof(int));
    int* group_out = bi_calloc((size_t)n + 1, sizeof(int));
    float* px = bi_calloc((size_t)n + 1, sizeof(float));
    float* py = bi_calloc((size_t)n + 1, sizeof(float));
    for (int s = 0; s < t->socket_count; s++) in_link[s] = -1;
    for (int l = 0; l < t->link_count; l++)
        if ((fl->lflags[l] & NODE_LINK_VALID) && !(fl->lflags[l] & NODE_LINK_MUTED)) in_link[t->links[l].to_socket] = l;
    // Kinds
    for (int i = 0; i < n; i++) {
        tl[i] = group_out[i] = -1;
        const BlendNode* bn = &t->nodes[i];
        types[i] = node_type_of(bn->idname, &kind[i], &approx[i]);
        bool muted = (blend_int(fl->refs[i], "flag", 0) & NODE_MUTED) != 0;
        if (is_group_node(bn->idname)) kind[i] = fl->expanded[i] ? K_GROUP : muted ? K_MUTED : K_UNKNOWN;
        else if (muted && kind[i] == K_NODE) kind[i] = K_MUTED;
        if (s_comp_import && fl->owner[i] < 0 && (kind[i] == K_GROUP_IN || kind[i] == K_GROUP_OUT)) { // the scene's tree
            types[i] = kind[i] == K_GROUP_IN ? CMP_NODE_GROUP_INPUT : CMP_NODE_GROUP_OUTPUT;
            kind[i] = K_NODE;
        }
        if (kind[i] == K_GROUP_IN && fl->owner[i] < 0) kind[i] = K_SKIP; // outside a group: nothing to read
        if (kind[i] == K_GROUP_OUT && fl->owner[i] >= 0) {
            int g = fl->owner[i];
            if (group_out[g] < 0 || (blend_int(fl->refs[i], "flag", 0) & NODE_DO_OUTPUT)) group_out[g] = i;
        }
        if (kind[i] == K_MUTED && !is_group_node(bn->idname)) imp->muted_nodes++;
        if (kind[i] == K_UNKNOWN && !is_group_node(bn->idname)) {
            bi_lost(imp, "node", g_tree_owner, "%s \"%s\" (sem equivalente)", bn->idname, bn->name);
            imp->ignored_nodes++;
            bi_note_type(imp->ignored_types, sizeof imp->ignored_types, bn->idname);
        }
    }
    // The active Material Output (Cycles or all renderers) at the material's level; other outputs are left out
    int active_out = -1;
    bool found_active = false;
    for (int i = 0; i < n; i++) {
        if (types[i] != NODE_OUTPUT_MATERIAL || kind[i] != K_NODE) continue;
        int target = blend_int(fl->refs[i], "custom1", SHD_OUTPUT_ALL);
        bool active = (blend_int(fl->refs[i], "flag", 0) & NODE_DO_OUTPUT) != 0;
        kind[i] = K_SKIP;
        if (target == SHD_OUTPUT_EEVEE || fl->owner[i] >= 0 || found_active) continue;
        if (active_out < 0 || active) active_out = i;
        found_active = active;
    }
    if (active_out >= 0) kind[active_out] = K_NODE;
    // What the output reaches (upstream through links, into groups through their outputs, out through their inputs)
    uint8_t* reach = bi_calloc((size_t)n + 1, 1);
    int* stack = bi_calloc((size_t)n * 2 + 2, sizeof(int));
    int sp = 0;
    if (active_out >= 0) stack[sp++] = active_out, reach[active_out] = 1;
    while (sp > 0) {
        int k = stack[--sp];
        int up[2] = { kind[k] == K_GROUP ? group_out[k] : -1, kind[k] == K_GROUP_IN ? fl->owner[k] : -1 };
        for (int u = 0; u < 2; u++)
            if (up[u] >= 0 && !reach[up[u]]) reach[up[u]] = 1, stack[sp++] = up[u];
        const BlendNode* bn = &t->nodes[k];
        for (int s = bn->first_input; s < bn->first_input + bn->input_count; s++) {
            int l = in_link[s];
            if (l < 0 || reach[t->links[l].from_node]) continue;
            reach[t->links[l].from_node] = 1;
            stack[sp++] = t->links[l].from_node;
        }
    }
    free(stack);
    // Locations: the material's nodes as stored; a group's nodes around its group node (centered on it), and the
    // material's nodes pushed sideways to make room for the group's width.
    float* gx0 = bi_calloc((size_t)n + 1, sizeof(float));
    float* gx1 = bi_calloc((size_t)n + 1, sizeof(float));
    float* gy0 = bi_calloc((size_t)n + 1, sizeof(float));
    float* gy1 = bi_calloc((size_t)n + 1, sizeof(float));
    for (int i = 0; i < n; i++) gx0[i] = gy0[i] = 1e30f, gx1[i] = gy1[i] = -1e30f;
    for (int i = 0; i < n; i++) {
        raw_location(fl, i, &px[i], &py[i]);
        int g = fl->owner[i];
        if (g < 0 || kind[i] == K_SKIP) continue;
        if (px[i] < gx0[g]) gx0[g] = px[i];
        if (px[i] > gx1[g]) gx1[g] = px[i];
        if (py[i] < gy0[g]) gy0[g] = py[i];
        if (py[i] > gy1[g]) gy1[g] = py[i];
    }
    for (int g = 0; g < n; g++) {
        if (kind[g] != K_GROUP || fl->owner[g] >= 0 || gx1[g] < gx0[g]) continue;
        float half = (gx1[g] - gx0[g]) * 0.5f + 100.0f, gxs = px[g];
        for (int i = 0; i < n; i++)
            if (fl->owner[i] < 0 && i != g) px[i] += px[i] < gxs ? -half : px[i] > gxs ? half : 0.0f;
    }
    for (int i = 0; i < n; i++) { // owners come before their nodes
        int g = fl->owner[i];
        if (g < 0) continue;
        px[i] = px[g] + px[i] - (gx0[g] + gx1[g]) * 0.5f;
        py[i] = py[g] + py[i] - (gy0[g] + gy1[g]) * 0.5f;
    }
    free(gx0);
    free(gx1);
    free(gy0);
    free(gy1);
    // Nodes: the reached ones, then the others while they fit
    float minx = 1e9f, miny = 1e9f;
    bool truncated = false;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) {
            if (kind[i] != K_NODE || (pass == 0) != (reach[i] != 0)) continue;
            const BlendNode* bn = &t->nodes[i];
            if (out->node_count >= NT_MAX_NODES) {
                truncated = true;
                continue;
            }
            int type = types[i];
            float x = px[i], y = -py[i];
            int ti = nodetree_add_node(out, type, x, y);
            if (ti < 0) continue;
            tl[i] = ti;
            fl->t.nodes[i].tl_node = ti;
            if (x < minx) minx = x;
            if (y < miny) miny = y;
            Node* tn = &out->nodes[ti];
            const NodeDef* d = node_def(type);
            snprintf(tn->label, sizeof tn->label, "%s", bn->label);
            bool v1 = type == NODE_BSDF_PRINCIPLED && node_input(t, i, "Subsurface Color");
            // Input values by identifier
            for (int k = 0; k < bn->input_count; k++) {
                const BlendSocket* s = &t->sockets[bn->first_input + k];
                if (!s->value_count) continue;
                int di = def_input(d, socket_alias(bn->idname, s->identifier, false, v1));
                if (di < 0) continue;
                if (strcmp(bn->idname, "ShaderNodeMix") == 0 && strcmp(s->identifier, "Factor_Vector") == 0 &&
                    blend_int(blend_deref(fl->refs[i], "storage"), "factor_mode", 0) == 0)
                    continue; // the uniform factor is the float one
                if (d->in[di].type == SOCK_FLOAT) {
                    tn->in[di][0] = s->value_count >= 3 ? (s->value[0] + s->value[1] + s->value[2]) / 3.0f : s->value[0];
                } else {
                    for (int j = 0; j < 4 && j < s->value_count; j++) tn->in[di][j] = s->value[j];
                    if (s->value_count == 3) tn->in[di][3] = 1.0f;
                }
            }
            // Blender <= 4.0 has no Filter Width: its bump samples are farther apart (measured on the displacement as bump of
            // 4.0 and 4.2: like 0.5 here)
            if (type == NODE_BUMP && !node_input(t, i, "Filter Width")) tn->in[def_input(d, "Filter Width")][0] = 0.5f;
            // Nodes whose value is their output's (RGB, Value, the Normal node's direction)
            if (type == NODE_RGB || type == NODE_VALUE || type == NODE_NORMAL || type == CMP_NODE_RGB)
                for (int k = 0; k < bn->output_count && k < 1; k++) {
                    const BlendSocket* s = &t->sockets[bn->first_output + k];
                    if (s->value_count) memcpy(tn->value, s->value, sizeof(float) * (size_t)s->value_count);
                }
            bool ap = approx[i];
            if (v1) ap |= principled_v1(t, i, tn, d);
            ap |= node_props(c, tn, fl->refs[i], bn->idname);
            imp->approx_nodes += ap;
            if (ap) bi_lost(imp, "node-approx", g_tree_owner, "%s \"%s\"", bn->idname, bn->name);
            if (ap && getenv("TLENDER_BLEND_APPROX")) printf("  aproximado: %s %s\n", bn->idname, bn->name); // diagnostics
        }
    free(reach);
    if (truncated) imp->truncated_trees++;
    // Links into the converted nodes, from the converted nodes upstream of reroutes, groups and muted nodes
    Conv v = { fl, kind, in_link, group_out, tl };
    for (int l = 0; l < t->link_count; l++) {
        const BlendLink* L = &t->links[l];
        if (in_link[L->to_socket] != l || kind[L->to_node] != K_NODE || tl[L->to_node] < 0) continue;
        const BlendNode* tb = &t->nodes[L->to_node];
        Node* tn = &out->nodes[tl[L->to_node]];
        const NodeDef* td = node_def(tn->type);
        bool v1 = strcmp(tb->idname, "ShaderNodeBsdfPrincipled") == 0 && node_input(t, L->to_node, "Subsurface Color");
        int ti = def_input(td, socket_alias(tb->idname, t->sockets[L->to_socket].identifier, false, v1));
        Src s = resolve(&v, L->from_node, L->from_socket);
        if (ti < 0) {
            if (s.node >= 0 || s.value) imp->ignored_links++;
            continue;
        }
        if (s.node < 0) {
            const SocketDef* sd = &td->in[ti];
            if (s.value && (sd->flags & SOCKF_HIDE_VALUE) && sd->type != SOCK_SHADER && s.value->value_count &&
                c->f->version >= 500 && out->node_count < NT_MAX_NODES) {
                // Blender 5.x gives a hidden input (a texture's Vector, a Normal) the group input's value; 4.x leaves it
                // unlinked (its implicit UV, normal...). The value comes from a constant node.
                int k = nodetree_add_node(out, sd->type == SOCK_FLOAT ? NODE_VALUE : NODE_COMBINE_XYZ, tn->x - 160.0f, tn->y);
                const float* val = s.value->value;
                if (sd->type == SOCK_FLOAT) {
                    out->nodes[k].value[0] = val[0];
                } else {
                    for (int q = 0; q < 3; q++) out->nodes[k].in[q][0] = s.value->value_count >= 3 ? val[q] : val[0];
                }
                nodetree_link(out, k, 0, tl[L->to_node], ti);
            } else if (s.value) {
                apply_value(tn, sd, ti, s.value);
                // the input of a group node at the material's level: where its drivers go (BlendFan)
                int si = (int)(s.value - t->sockets);
                if (si >= 0 && si < t->socket_count && kind[s.value->node] == K_GROUP && fl->owner[s.value->node] < 0 &&
                    (s.value->value_count == 1 || sd->type != SOCK_FLOAT)) {
                    fl->t.fans = grow_to(fl->t.fans, (size_t)fl->t.fan_count + 1, sizeof *fl->t.fans);
                    BlendFan fan = { si, tl[L->to_node], ti, s.value->value_count == 1 && sd->type != SOCK_FLOAT, DROUND_NONE, 0.0f, 0.0f };
                    if (strncmp(s.value->idname, "NodeSocketInt", 13) == 0) fan.round = DROUND_INT, fan.lo = s.value->lo, fan.hi = s.value->hi;
                    else if (strncmp(s.value->idname, "NodeSocketBool", 14) == 0) fan.round = DROUND_BOOL;
                    fl->t.fans[fl->t.fan_count++] = fan;
                }
            } else if (s.dropped) {
                imp->ignored_links++;
            }
            continue;
        }
        const BlendNode* fb = &t->nodes[s.node];
        const NodeDef* fd = node_def(out->nodes[tl[s.node]].type);
        int fo = def_output(fd, socket_alias(fb->idname, t->sockets[s.socket].identifier, true, false));
        if (fo < 0) {
            imp->ignored_links++;
            continue;
        }
        int src_node = tl[s.node];
        if (s.through_float && c->f->version < 500 && fd->out[fo].type != SOCK_FLOAT && td->in[ti].type != SOCK_FLOAT &&
            td->in[ti].type != SOCK_SHADER && out->node_count < NT_MAX_NODES) {
            // A color or vector through a float group socket: Blender 4.x keeps its luminance / average there (5.x
            // passes it unchanged)
            int m = nodetree_add_node(out, NODE_MATH, tn->x - 160.0f, tn->y);
            out->nodes[m].prop[0] = MATH_ADD;
            out->nodes[m].in[1][0] = 0.0f;
            nodetree_link(out, src_node, fo, m, 0);
            src_node = m;
            fo = 0;
        }
        if (!nodetree_link(out, src_node, fo, tl[L->to_node], ti)) imp->ignored_links++;
    }
    // Principled v1 (<= 3.6) whose Base Color or Subsurface Color is linked and whose Subsurface is a value above 0:
    // Blender's versioning puts a Mix (factor: the old Subsurface, A: the base, B: the subsurface color) before the Base
    // Color; with values only, principled_v1 mixed them already.
    for (int i = 0; i < t->node_count; i++) {
        if (kind[i] != K_NODE || tl[i] < 0 || out->nodes[tl[i]].type != NODE_BSDF_PRINCIPLED) continue;
        const BlendSocket* sub = node_input(t, i, "Subsurface");
        const BlendSocket* subcol = node_input(t, i, "Subsurface Color");
        const BlendSocket* base = node_input(t, i, "Base Color");
        if (!sub || !subcol || !base || sub->linked || !(sub->value[0] > 0.0f) || (!base->linked && !subcol->linked)) continue;
        if (out->node_count >= NT_MAX_NODES) break;
        Node* pn = &out->nodes[tl[i]];
        const NodeDef* pd = node_def(NODE_BSDF_PRINCIPLED);
        int bci = def_input(pd, "Base Color");
        int m = nodetree_add_node(out, NODE_MIX, pn->x - 180.0f, pn->y);
        if (m < 0) continue;
        pn = &out->nodes[tl[i]];
        Node* mn = &out->nodes[m];
        mn->prop[0] = MIX_DATA_COLOR;
        mn->prop[1] = BLEND_MIX;
        mn->prop[2] = 1;
        mn->in[0][0] = sub->value[0];
        const BlendSocket* ends[2] = { base, subcol };
        for (int e = 0; e < 2; e++) { // A_Color 5, B_Color 6: the socket's link or its value
            int to = 5 + e;
            for (int k = 0; k < 3 && k < ends[e]->value_count; k++) mn->in[to][k] = ends[e]->value[k];
            mn->in[to][3] = 1.0f;
            int li = in_link[ends[e] - t->sockets];
            if (!ends[e]->linked || li < 0) continue;
            Src s = resolve(&v, t->links[li].from_node, t->links[li].from_socket);
            if (s.node < 0) {
                if (s.value) for (int k = 0; k < 3 && k < s.value->value_count; k++) mn->in[to][k] = s.value->value[k];
                continue;
            }
            int fo = def_output(node_def(out->nodes[tl[s.node]].type),
                                socket_alias(t->nodes[s.node].idname, t->sockets[s.socket].identifier, true, false));
            if (fo >= 0) nodetree_link(out, tl[s.node], fo, m, to);
        }
        nodetree_link(out, m, 2, tl[i], bci); // Result_Color into the Base Color (replaces the base's link)
    }
    out->active = active_out >= 0 ? tl[active_out] : -1;
    if (out->node_count) {
        out->view_x = minx - 80.0f;
        out->view_y = miny - 80.0f;
    }
    free(tl);
    free(kind);
    free(types);
    free(approx);
    free(in_link);
    free(group_out);
    free(px);
    free(py);
}

int bi_material(Ctx* c, BlendRef ma) {
    if (!blend_is(ma, "Material")) return -1;
    BlendImport* imp = c->imp;
    int known = ptrmap_get(&c->mat_map, ma.p);
    if (known >= 0) return known;
    int idx = imp->material_count++;
    imp->materials = realloc(imp->materials, sizeof *imp->materials * (size_t)imp->material_count);
    if (!imp->materials) abort();
    ptrmap_set(&c->mat_map, ma.p, idx);
    BlendMaterial* m = &imp->materials[idx];
    memset(m, 0, sizeof *m);
    m->tl_material = -1;
    bi_id_name(ma, m->name, sizeof m->name);
    snprintf(g_tree_owner, sizeof g_tree_owner, "%s", m->name);
    m->viewport_color[0] = blend_float(ma, "r", 0.8f);
    m->viewport_color[1] = blend_float(ma, "g", 0.8f);
    m->viewport_color[2] = blend_float(ma, "b", 0.8f);
    m->viewport_color[3] = blend_float(ma, "a", 1.0f);
    m->viewport_metallic = blend_float(ma, "metallic", 0.0f);
    m->viewport_roughness = blend_float(ma, "roughness", 0.4f);
    BlendRef nt = blend_deref(ma, "nodetree");
    // Blender <= 4.x renders a material without "Use Nodes" with its viewport values; 5.x always uses the tree
    bool use_nodes = c->f->version >= 500 || blend_int(ma, "use_nodes", 1) != 0;
    bool legacy_bi = false;
    if (c->legacy) { // 2.7x: a Blender Internal material (its nodes or its settings) becomes a Principled with its color
        char engine[32] = "";
        blend_str(blend_member(c->scene, "r"), "engine", engine, sizeof engine);
        bool bi_nodes = false;
        for (BlendRef nd = blend_list_first(nt, "nodes"); blend_ok(nd) && use_nodes && !bi_nodes; nd = blend_list_next(nd)) {
            char id[64];
            blend_str(nd, "idname", id, sizeof id);
            bi_nodes = !strcmp(id, "ShaderNodeMaterial") || !strcmp(id, "ShaderNodeExtendedMaterial") ||
                       !strcmp(id, "ShaderNodeOutput");
        }
        if (bi_nodes || (!use_nodes && strcmp(engine, "CYCLES") != 0)) {
            imp->legacy_bi_materials++;
            use_nodes = false;
            legacy_bi = true;
        } else {
            for (int k = 0; k < 18; k++) // MTex *mtex[18]: Blender Internal texture slots (Cycles ignores them)
                if (blend_ptr(ma, "mtex", k)) imp->legacy_textures++;
        }
    }
    BlendNodeTree top;
    BlendRef* refs = NULL;
    int* lflags = NULL;
    read_node_tree(use_nodes ? nt : blend_null(), &top, &refs, &lflags);
    // The tree with its groups' nodes (kept in BlendImport: the importer's map to the Tlender nodes)
    Flat fl;
    flat_build(c, &fl, &top, refs, lflags);
    bi_free_tree(&top);
    free(refs);
    free(lflags);
    if (c->opt.materials) {
        int mi = scene_add_material(c->s, m->name);
        if (mi >= 0) {
            Material* tm = &c->s->materials[mi];
            snprintf(tm->name, sizeof tm->name, "%s", m->name); // names are unique in the file already
            if (fl.t.node_count) {
                convert_tree(c, &fl, tm->tree);
            } else {
                // Without nodes: the default Principled BSDF with the viewport color, metallic and roughness
                int p = nodetree_surface_principled(tm->tree);
                const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
                if (p >= 0 && d) {
                    memcpy(tm->tree->nodes[p].in[def_input(d, "Base Color")], m->viewport_color, sizeof(float) * 4);
                    tm->tree->nodes[p].in[def_input(d, "Metallic")][0] = m->viewport_metallic;
                    tm->tree->nodes[p].in[def_input(d, "Roughness")][0] = m->viewport_roughness;
                    if (legacy_bi) bi_internal_principled(c, ma, tm->tree, p);
                }
            }
            m->tl_material = mi;
            { // the material's custom properties (owner: the scene, with the material's name)
                char owner[TL_BONE_NAME_LEN];
                snprintf(owner, sizeof owner, "%c%s", TL_PROP_MATERIAL, c->s->materials[mi].name);
                BlendRef id = blend_member(ma, "id");
                bi_import_props_of(c, blend_deref(id, "properties"), blend_deref(id, "system_properties"), TL_OWNER_SCENE, owner);
            }
            imp->materials_created++;
        }
    }
    m->tree = fl.t;
    fl.t.nodes = NULL;
    fl.t.sockets = NULL;
    fl.t.links = NULL;
    fl.t.fans = NULL;
    flat_free(&fl);
    extract_principled(m);
    return idx;
}

// A Blender Internal material (2.7x) as an approximate Principled BSDF p of tree t (its Base Color already the diffuse
// color, as Blender 2.80+ keeps it): specular intensity and color, hardness as roughness, ray mirror as metallic,
// transparency (Z: alpha; ray: transmission and IOR), emit, shadeless as emission, and the image texture slots mapped
// to the color as Image Texture nodes (mixed by their factor and blend type). Other slots are counted as discarded.
enum { MA_SHLESS = 4, MA_TRANSP = 0x10000, MA_RAYTRANSP = 0x20000, MA_RAYMIRROR = 0x40000 };
enum { BI_TEX_IMAGE = 8, BI_TEXCO_ORCO = 1, BI_TEXCO_UV = 16, BI_MAP_COL = 1 };
static void bi_internal_principled(Ctx* c, BlendRef ma, NodeTree* t, int p) {
    BlendImport* imp = c->imp;
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    Node* n = &t->nodes[p];
    float rgb[3] = { blend_float(ma, "r", 0.8f), blend_float(ma, "g", 0.8f), blend_float(ma, "b", 0.8f) };
    int mode = blend_int(ma, "mode", 0);
    float har = (float)blend_int(ma, "har", 50);
    if (har < 1.0f) har = 1.0f;
    // Phong exponent -> Beckmann alpha sqrt(2 / (h + 2)) -> Principled roughness (alpha = roughness^2)
    float rough = powf(2.0f / (har + 2.0f), 0.25f);
    float spec = blend_float(ma, "spec", 0.5f);
    n->in[def_input(d, "Specular IOR Level")][0] = spec < 0.0f ? 0.0f : spec > 1.0f ? 1.0f : spec;
    float* tint = n->in[def_input(d, "Specular Tint")];
    tint[0] = blend_float(ma, "specr", 1.0f);
    tint[1] = blend_float(ma, "specg", 1.0f);
    tint[2] = blend_float(ma, "specb", 1.0f);
    tint[3] = 1.0f;
    if (mode & MA_RAYMIRROR) { // a mirror: metallic by the reflectivity, glossiness as roughness
        n->in[def_input(d, "Metallic")][0] = blend_float(ma, "ray_mirror", 0.0f);
        float gloss = blend_float(ma, "gloss_mir", 1.0f);
        rough = 1.0f - (gloss < 0.0f ? 0.0f : gloss > 1.0f ? 1.0f : gloss);
    }
    n->in[def_input(d, "Roughness")][0] = rough;
    float alpha = blend_float(ma, "alpha", 1.0f);
    if ((mode & MA_TRANSP) && alpha < 1.0f) {
        if (mode & MA_RAYTRANSP) { // raytraced transparency: glass
            n->in[def_input(d, "Transmission Weight")][0] = 1.0f - alpha;
            float ior = blend_float(ma, "ang", 1.0f);
            if (ior >= 1.0f) n->in[def_input(d, "IOR")][0] = ior;
        } else {
            n->in[def_input(d, "Alpha")][0] = alpha;
        }
    }
    float emit = blend_float(ma, "emit", 0.0f);
    if (mode & MA_SHLESS) emit = emit > 1.0f ? emit : 1.0f; // shadeless: its color lights itself
    if (emit > 0.0f) {
        float* ec = n->in[def_input(d, "Emission Color")];
        memcpy(ec, rgb, sizeof rgb);
        ec[3] = 1.0f;
        n->in[def_input(d, "Emission Strength")][0] = emit;
    }
    // Texture slots (MTex *mtex[18], the disabled ones in septex); MTex blend types in Blender's MixRGB numbering
    static const int blend_of[] = { BLEND_MIX, BLEND_MUL, BLEND_ADD, BLEND_SUB, BLEND_DIV, BLEND_DARK, BLEND_DIFF,
                                    BLEND_LIGHT, BLEND_SCREEN, BLEND_OVERLAY, BLEND_HUE, BLEND_SAT, BLEND_VAL, BLEND_COLOR,
                                    BLEND_MIX, BLEND_SOFT, BLEND_LINEAR };
    int septex = blend_int(ma, "septex", 0);
    int src = -1, src_sock = 0; // what feeds the Base Color so far (-1: its value)
    float x = n->x - 260.0f, y = n->y;
    for (int k = 0; k < 18; k++) {
        if (!blend_ptr(ma, "mtex", k)) continue;
        BlendRef mt = blend_deref_array(ma, "mtex", k);
        BlendRef tex = blend_deref(mt, "tex");
        BlendRef ima = blend_deref(tex, "ima");
        int mapto = blend_int(mt, "mapto", BI_MAP_COL);
        if ((septex & (1 << k)) || !blend_ok(tex)) continue; // a disabled or empty slot
        if (blend_int(tex, "type", 0) != BI_TEX_IMAGE || !blend_is(ima, "Image") || !(mapto & BI_MAP_COL) ||
            t->node_count + 3 > NT_MAX_NODES) {
            imp->legacy_textures++;
            bi_lost(imp, "texture", g_tree_owner, "Blender Internal slot %d (type %d)", k, blend_int(tex, "type", 0));
            continue;
        }
        int im = nodetree_add_node(t, NODE_TEX_IMAGE, x, y);
        if (im < 0) break;
        Node* in = &t->nodes[im];
        snprintf(in->image, sizeof in->image, "%s", image_file(c, ima));
        in->prop[0] = IMAGE_INTERP_LINEAR;
        in->prop[1] = IMAGE_EXT_REPEAT;
        char cs[68] = "";
        blend_str(blend_member(ima, "colorspace_settings"), "name", cs, sizeof cs);
        in->prop[2] = cs[0] && !strstr(cs, "sRGB") ? IMAGE_COLORSPACE_NONCOLOR : IMAGE_COLORSPACE_SRGB;
        in->prop[3] = IMAGE_ALPHA_STRAIGHT;
        int texco = blend_int(mt, "texco", BI_TEXCO_ORCO);
        if (texco != BI_TEXCO_UV) { // generated coordinates (BI's orco); the others approximated by them
            int tc = nodetree_add_node(t, NODE_TEX_COORD, x - 200.0f, y);
            if (tc >= 0) nodetree_link(t, tc, 0, im, 0);
            if (texco != BI_TEXCO_ORCO) imp->approx_nodes++;
        }
        float fac = blend_float(mt, "colfac", 1.0f);
        int bt = blend_int(mt, "blendtype", 0);
        int mode_b = bt >= 0 && bt < (int)(sizeof blend_of / sizeof blend_of[0]) ? blend_of[bt] : BLEND_MIX;
        if (fac >= 1.0f && mode_b == BLEND_MIX) {
            src = im;
            src_sock = 0;
        } else { // mixed over what was there by the slot's factor and blend type
            int mx = nodetree_add_node(t, NODE_MIX, x + 130.0f, y - 120.0f);
            if (mx < 0) break;
            Node* mn = &t->nodes[mx];
            mn->prop[0] = MIX_DATA_COLOR;
            mn->prop[1] = mode_b;
            mn->prop[2] = 1;
            mn->in[0][0] = fac;
            memcpy(mn->in[5], rgb, sizeof rgb);
            mn->in[5][3] = 1.0f;
            if (src >= 0) nodetree_link(t, src, src_sock, mx, 5);
            nodetree_link(t, im, 0, mx, 6);
            src = mx;
            src_sock = 2;
        }
        imp->legacy_bi_images++;
        y -= 280.0f;
    }
    if (src >= 0) nodetree_link(t, src, src_sock, p, def_input(d, "Base Color"));
}

bool bi_light_emission(BlendRef nt, float* strength, float color[3]) {
    for (BlendRef nd = blend_list_first(nt, "nodes"); blend_ok(nd); nd = blend_list_next(nd)) {
        char id[64];
        blend_str(nd, "idname", id, sizeof id);
        if (strcmp(id, "ShaderNodeEmission") != 0) continue;
        bool got = false;
        for (BlendRef so = blend_list_first(nd, "inputs"); blend_ok(so); so = blend_list_next(so)) {
            BlendSocket bs;
            memset(&bs, 0, sizeof bs);
            blend_str(so, "idname", bs.idname, sizeof bs.idname);
            char nm[64];
            blend_str(so, "identifier|name", nm, sizeof nm);
            read_socket_value(so, &bs);
            if (!strcmp(nm, "Strength") && bs.value_count >= 1) *strength = bs.value[0], got = true;
            else if (!strcmp(nm, "Color") && bs.value_count >= 3) memcpy(color, bs.value, sizeof(float) * 3);
        }
        return got;
    }
    return false;
}

void bi_world(Ctx* c, BlendRef wo, RenderSettings* r) {
    if (!blend_ok(wo)) return;
    (void)c;
    r->world_color[0] = blend_float(wo, "horr", 0.05f);
    r->world_color[1] = blend_float(wo, "horg", 0.05f);
    r->world_color[2] = blend_float(wo, "horb", 0.05f);
    r->world_strength = 1.0f;
    BlendNodeTree t;
    BlendRef* refs = NULL;
    int* lflags = NULL;
    bool use_nodes = c->f->version >= 500 || blend_int(wo, "use_nodes", 1) != 0;
    read_node_tree(use_nodes ? blend_deref(wo, "nodetree") : blend_null(), &t, &refs, &lflags);
    for (int i = 0; i < t.node_count; i++) { // the constant world of RenderSettings: the Background's values
        if (strcmp(t.nodes[i].idname, "ShaderNodeBackground") != 0) continue;
        const BlendSocket* col = node_input(&t, i, "Color");
        const BlendSocket* str = node_input(&t, i, "Strength");
        if (col && col->value_count >= 3) memcpy(r->world_color, col->value, sizeof r->world_color);
        if (str && str->value_count) r->world_strength = str->value[0];
        break;
    }
    // The World's tree (world.h), node by node like a material's; without nodes, the default tree of its color
    Flat fl;
    flat_build(c, &fl, &t, refs, lflags);
    bi_free_tree(&t);
    free(refs);
    free(lflags);
    NodeTree* wt = malloc(sizeof *wt);
    if (wt) {
        if (fl.t.node_count) convert_tree(c, &fl, wt);
        else nodetree_default_world(wt, r->world_color, r->world_strength);
        world_free(&c->s->world);
        c->s->world.tree = wt;
        bi_id_name(wo, c->s->world.name, sizeof c->s->world.name);
        c->imp->world_nodes = wt->node_count;
        bi_free_tree(&c->world_tree); // kept: the paths of the World's animated inputs name its nodes
        c->world_tree = fl.t;
        fl.t.nodes = NULL;
        fl.t.sockets = NULL;
        fl.t.links = NULL;
        fl.t.fans = NULL;
    }
    flat_free(&fl);
}

// The scene's compositing tree: Scene.compositing_node_group (a node group, 5.x) or the embedded Scene.nodetree with
// "Use Nodes" (4.x), converted like a material's (groups expanded, reroutes and muted nodes passed through); the
// Compositing option of the render (RenderData.scemode R_DOCOMP).
void bi_compositing(Ctx* c, BlendRef sce) {
    BlendImport* imp = c->imp;
    BlendRef nt = blend_deref(sce, "compositing_node_group");
    if (!blend_is(nt, "bNodeTree")) {
        nt = blend_deref(sce, "nodetree");
        if (blend_is(nt, "bNodeTree") && !blend_int(sce, "use_nodes", 0)) nt = blend_null();
    }
    c->s->use_compositing = (blend_int(blend_member(sce, "r"), "scemode", R_DOCOMP) & R_DOCOMP) != 0;
    if (!blend_is(nt, "bNodeTree")) return;
    BlendNodeTree top;
    BlendRef* refs = NULL;
    int* lflags = NULL;
    read_node_tree(nt, &top, &refs, &lflags);
    if (!top.node_count) {
        bi_free_tree(&top);
        free(refs);
        free(lflags);
        return;
    }
    Flat fl;
    flat_build(c, &fl, &top, refs, lflags);
    bi_free_tree(&top);
    free(refs);
    free(lflags);
    NodeTree* t = malloc(sizeof *t);
    if (t) {
        s_comp_import = true;
        convert_tree(c, &fl, t);
        s_comp_import = false;
        free(c->s->comp_tree);
        c->s->comp_tree = t;
        imp->comp_nodes = t->node_count;
    }
    flat_free(&fl);
}

// --- Movies and image sequences (video_in.h) ---

const char* bi_image_file(Ctx* c, BlendRef ima) { return blend_is(ima, "Image") ? image_file(c, ima) : ""; }

// Blender's ImageUser: frames, sfra, offset, cycl and IMA_ANIM_ALWAYS (Auto Refresh) in flag.
void bi_image_user(BlendRef iu, ImageUser* out) {
    image_user_default(out);
    if (!blend_ok(iu)) return;
    out->frames = blend_int(iu, "frames", out->frames);
    out->start = blend_int(iu, "sfra", out->start);
    out->offset = blend_int(iu, "offset", 0);
    out->cyclic = blend_int(iu, "cycl", 0) != 0;
    out->auto_refresh = (blend_int(iu, "flag", 1) & 1) != 0;
}

int bi_image_animation(Ctx* c, BlendRef ima, const char* path, BlendRef iuser) {
    int src = blend_int(ima, "source", IMA_SRC_FILE);
    if ((src != IMA_SRC_SEQUENCE && src != IMA_SRC_MOVIE) || !path || !path[0]) return -1;
    int k = imagelib_find(c->s, path);
    if (k < 0) {
        char name[128];
        bi_id_name(ima, name, sizeof name);
        k = imagelib_add(c->s, path, name, 0);
    }
    if (k < 0) return -1;
    SceneImage* im = &c->s->images[k];
    im->source = src == IMA_SRC_MOVIE ? IMAGE_SOURCE_MOVIE : IMAGE_SOURCE_SEQUENCE;
    if (blend_ok(iuser)) bi_image_user(iuser, &im->user);
    return k;
}

// --- Geometry Nodes (plan item M2e) ----------------------------------------------------------------------------------
// A GeometryNodeTree (a node group used by a Geometry Nodes modifier) into a group of the scene (geonodes.h): the node
// types Tlender evaluates are read with their values, properties and links (through reroutes); the others are left out
// and named in the report (as the modifiers and constraints that have no equivalent).

static int geo_attr_type(int cd) { // Blender's CustomData type -> GeoAttrType
    switch (cd) {
    case 11: return GEO_ATTR_INT;
    case 50: return GEO_ATTR_BOOL;
    case 48: case 24: return GEO_ATTR_VEC3; // FLOAT_VECTOR (FLOAT3 before 4.x reorders: both read as a vector)
    case 47: case 17: return GEO_ATTR_COLOR;
    default: return GEO_ATTR_FLOAT;
    }
}

// The Tlender socket of a Blender socket of a geometry node (by identifier; the Switch and Capture Attribute by their
// type; the group's Input/Output by position), -1 none.
static int geo_socket(const Node* n, const NodeDef* d, const BlendNodeTree* bt, int bnode, int bsock, bool output) {
    const BlendSocket* s = &bt->sockets[bsock];
    const BlendNode* bn = &bt->nodes[bnode];
    int pos = bsock - (output ? bn->first_output : bn->first_input);
    if (n->type == GEO_NODE_GROUP_INPUT || n->type == GEO_NODE_GROUP_OUTPUT) // the interface's first socket: the Geometry
        return pos == 0 && strcmp(s->idname, "NodeSocketGeometry") == 0 ? 0 : -1;
    if (n->type == GEO_NODE_SWITCH) {
        int ty = n->prop[0];
        if (!output && strcmp(s->identifier, "Switch") == 0) return 0;
        if (!output && strcmp(s->identifier, "False") == 0) return 1 + 2 * ty;
        if (!output && strcmp(s->identifier, "True") == 0) return 2 + 2 * ty;
        if (output && strcmp(s->identifier, "Output") == 0) return ty;
        return -1;
    }
    if (n->type == GEO_NODE_CAPTURE_ATTRIBUTE && strcmp(s->identifier, "Geometry") != 0 && strcmp(s->identifier, "Selection") != 0)
        return output ? 1 + (n->prop[0] == 1) : 1 + (n->prop[0] == 1); // the captured item: Value / Value_001 (Attribute / _001)
    int cnt = output ? d->nout : d->nin;
    for (int k = 0; k < cnt; k++) {
        const SocketDef* sd = output ? &d->out[k] : &d->in[k];
        if (strcmp(socket_ident(sd), s->identifier) == 0) return k;
    }
    return -1;
}

// A string input's value (Store / Named Attribute's Name), "" none.
static void geo_string_input(BlendRef nd, const char* ident, char* out, size_t cap) {
    out[0] = 0;
    for (BlendRef sk = blend_list_first(nd, "inputs"); blend_ok(sk); sk = blend_list_next(sk)) {
        char id[64];
        blend_str(sk, "identifier", id, sizeof id);
        if (strcmp(id, ident) != 0) continue;
        uint64_t dv = blend_ptr(sk, "default_value", 0);
        BlendRef v = dv ? blend_ref_addr_in(sk, dv, "bNodeSocketValueString") : blend_null();
        if (blend_ok(v)) blend_str(v, "value", out, cap);
        return;
    }
}

int bi_geonodes_group(Ctx* c, BlendRef nt) {
    BlendImport* imp = c->imp;
    if (!blend_is(nt, "bNodeTree")) return -1;
    char idname[64] = "", gname[GEO_GROUP_NAME_LEN];
    blend_str(nt, "idname", idname, sizeof idname);
    if (strcmp(idname, "GeometryNodeTree") != 0) return -1;
    bi_id_name(nt, gname, sizeof gname);
    int have = geogroup_find(c->s, gname); // read once (the import scene starts empty: its names are this file's)
    if (have >= 0) return have;
    BlendNodeTree bt;
    BlendRef* refs = NULL;
    read_node_tree(nt, &bt, &refs, NULL);
    NodeTree* t = malloc(sizeof *t);
    int* tl = calloc((size_t)(bt.node_count ? bt.node_count : 1), sizeof *tl);
    int* bid = calloc((size_t)(bt.node_count ? bt.node_count : 1), sizeof *bid); // bNode.identifier (zone pairs)
    if (!t || !tl || !bid) {
        free(t), free(tl), free(bid), free(refs);
        bi_free_tree(&bt);
        return -1;
    }
    nodetree_init(t);
    for (int i = 0; i < bt.node_count; i++) {
        const BlendNode* bn = &bt.nodes[i];
        tl[i] = -1;
        bid[i] = blend_int(refs[i], "identifier", 0);
        if (strcmp(bn->idname, "NodeReroute") == 0 || strcmp(bn->idname, "NodeFrame") == 0) continue;
        int type = -1;
        if (strcmp(bn->idname, "NodeGroupInput") == 0) type = GEO_NODE_GROUP_INPUT;
        else if (strcmp(bn->idname, "NodeGroupOutput") == 0) type = GEO_NODE_GROUP_OUTPUT;
        else {
            const NodeDef* gd = geonode_def_by_idname(bn->idname);
            if (gd) type = gd->type;
            else {
                const NodeDef* sd = node_def_by_idname(bn->idname);
                if (sd && geonode_type_supported(sd->type)) type = sd->type;
            }
        }
        if (type < 0 || type == GEO_NODE_WRANGLE) { // no equivalent: left out, named in the report
            imp->geo_unsupported_nodes++;
            bi_note_type(imp->ignored_types, sizeof imp->ignored_types, bn->idname);
            continue;
        }
        int k = nodetree_add_node(t, type, bn->location[0], -bn->location[1]);
        if (k < 0) {
            imp->geo_unsupported_nodes++;
            continue;
        }
        tl[i] = k;
        Node* n = &t->nodes[k];
        snprintf(n->label, sizeof n->label, "%s", bn->label);
        BlendRef nd = refs[i], st = blend_deref(nd, "storage");
        switch (type) { // the properties (custom1 / storage)
        case GEO_NODE_STORE_ATTRIBUTE:
            n->prop[0] = geo_attr_type(blend_int(st, "data_type", 10));
            n->prop[1] = blend_int(st, "domain", 0);
            geo_string_input(nd, "Name", n->image, sizeof n->image);
            break;
        case GEO_NODE_NAMED_ATTRIBUTE:
            n->prop[0] = geo_attr_type(blend_int(st, "data_type", 10));
            geo_string_input(nd, "Name", n->image, sizeof n->image);
            break;
        case GEO_NODE_SWITCH: {
            int it = blend_int(st, "input_type", 0);
            n->prop[0] = it == 1 ? 1 : it == 10 ? 2 : 0;
            if (it != 0 && it != 1 && it != 10) imp->approx_nodes++; // other types: read as numbers
            break;
        }
        case GEO_NODE_CAPTURE_ATTRIBUTE: {
            n->prop[1] = blend_int(st, "domain", 0);
            BlendRef item = blend_deref_index(st, "capture_items", 0);
            int dt = blend_ok(item) ? blend_int(item, "data_type", 10) : blend_int(st, "data_type", 10);
            n->prop[0] = geo_attr_type(dt) == GEO_ATTR_VEC3 || geo_attr_type(dt) == GEO_ATTR_COLOR ? 1 : 0;
            if (blend_int(st, "capture_items_num", 1) > 1) imp->approx_nodes++; // one item here
            break;
        }
        case GEO_NODE_EXTRUDE_MESH: n->prop[0] = blend_int(st, "mode", 2); break;
        case GEO_NODE_MESH_BOOLEAN: n->prop[0] = blend_int(nd, "custom1", 2); break;
        case GEO_NODE_MESH_CYLINDER:
        case GEO_NODE_MESH_CONE:
        case GEO_NODE_MESH_CIRCLE: n->prop[0] = blend_int(st, "fill_type", type == GEO_NODE_MESH_CIRCLE ? 0 : 1); break;
        case GEO_NODE_DISTRIBUTE_POINTS:
            if (blend_int(nd, "custom1", 0) != 0) imp->approx_nodes++; // Poisson Disk: Random here
            break;
        case GEO_NODE_REPEAT_INPUT:
        case GEO_NODE_SIM_INPUT: n->prop[0] = -blend_int(st, "output_node_id", 0); break; // paired below
        default:
            if (type < GEO_NODE_FIRST && node_props(c, n, nd, bn->idname)) imp->approx_nodes++; // Math, Vector Math, Noise...
            break;
        }
        const NodeDef* d = node_def(type);
        for (int s = bn->first_input; d && s < bn->first_input + bn->input_count; s++) { // the unlinked values
            const BlendSocket* bs = &bt.sockets[s];
            int ti = geo_socket(n, d, &bt, i, s, false);
            if (ti < 0 || ti >= d->nin || !bs->value_count) continue;
            for (int v = 0; v < bs->value_count && v < 4; v++) n->in[ti][v] = bs->value[v];
        }
    }
    for (int i = 0; i < bt.node_count; i++) { // the zones: the Inputs name their Output by its bNode identifier
        if (tl[i] < 0) continue;
        Node* n = &t->nodes[tl[i]];
        if ((n->type != GEO_NODE_REPEAT_INPUT && n->type != GEO_NODE_SIM_INPUT) || n->prop[0] > 0) continue;
        int want = -n->prop[0];
        n->prop[0] = 0;
        for (int o = 0; o < bt.node_count; o++)
            if (tl[o] >= 0 && bid[o] == want) {
                int pair = 1;
                for (int k = 0; k < t->node_count; k++)
                    if (t->nodes[k].prop[0] >= pair && (t->nodes[k].type == GEO_NODE_REPEAT_OUTPUT || t->nodes[k].type == GEO_NODE_SIM_OUTPUT))
                        pair = t->nodes[k].prop[0] + 1;
                n->prop[0] = pair;
                t->nodes[tl[o]].prop[0] = pair;
            }
    }
    for (int l = 0; l < bt.link_count; l++) { // the links, through reroutes
        BlendLink L = bt.links[l];
        if (tl[L.to_node] < 0) continue;
        for (int hop = 0; hop < 64 && strcmp(bt.nodes[L.from_node].idname, "NodeReroute") == 0; hop++) {
            int r = L.from_node, found = -1;
            for (int k = 0; k < bt.link_count; k++)
                if (bt.links[k].to_node == r) found = k;
            if (found < 0) break;
            L.from_node = bt.links[found].from_node;
            L.from_socket = bt.links[found].from_socket;
        }
        if (tl[L.from_node] < 0) continue;
        const Node* fn = &t->nodes[tl[L.from_node]];
        const Node* tn = &t->nodes[tl[L.to_node]];
        int fs = geo_socket(fn, node_def(fn->type), &bt, L.from_node, L.from_socket, true);
        int ts = geo_socket(tn, node_def(tn->type), &bt, L.to_node, L.to_socket, false);
        if (fs < 0 || ts < 0 || !nodetree_link(t, tl[L.from_node], fs, tl[L.to_node], ts)) imp->approx_nodes++;
    }
    free(tl), free(bid), free(refs);
    bi_free_tree(&bt);
    if (!geogroup_append_loaded(c->s, gname, t)) {
        free(t);
        return -1;
    }
    imp->geo_groups++;
    return geogroup_count(c->s) - 1;
}

bool bi_geonodes_modifier(Ctx* c, BlendRef m, BlendRef md, int object) {
    const BlendStruct* st = blend_struct_by_name(c->f, "NodesModifierData");
    if (!st) return false;
    BlendRef nm = { c->f, st, m.p, m.block };
    int g = bi_geonodes_group(c, blend_deref(nm, "node_group"));
    if (g < 0) return false;
    Modifier mod;
    modifier_defaults(&mod, MOD_GEOMETRY_NODES);
    mod.object = object;
    blend_str(md, "name", mod.name, sizeof mod.name);
    int mode = blend_int(md, "mode", 3);
    mod.flags = (mode & 1 ? MODF_VIEWPORT : 0) | (mode & 2 ? MODF_RENDER : 0) | (mode & 4 ? MODF_EDITMODE : 0) | MODF_EXPANDED;
    snprintf(mod.nodes.group, sizeof mod.nodes.group, "%s", c->s->geo_groups->items[g].name);
    mods_append_loaded(c->s, &mod);
    return true;
}
