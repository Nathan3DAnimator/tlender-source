// Node Wrangler operators on a NodeTree (see node_wrangler.h). Positions follow the add-on's offsets with the
// editor's y growing downwards (Blender's y grows upwards).
#include "node_wrangler.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int nw_input(int type, const char* name) {
    const NodeDef* d = node_def(type);
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

int nw_output(int type, const char* name) {
    const NodeDef* d = node_def(type);
    for (int i = 0; d && i < d->nout; i++)
        if (strcmp(d->out[i].name, name) == 0) return i;
    return -1;
}

int nw_first_output(const Node* n) {
    const NodeDef* d = node_def(n->type);
    for (int o = 0; d && o < d->nout; o++)
        if (node_output_available(n, o)) return o;
    return -1;
}

static bool linked_in(const NodeTree* t, int n, int i) { return nodetree_input_link(t, n, i) >= 0; }

static bool output_linked(const NodeTree* t, int n, int o) {
    for (int l = 0; l < t->link_count; l++)
        if (t->links[l].from == n && t->links[l].from_sock == o) return true;
    return false;
}

static float node_width(const NodeTree* t, int n) {
    const NodeDef* d = node_def(t->nodes[n].type);
    return d ? d->width : 140.0f;
}

static int add_node(NodeTree* t, int type, float x, float y) {
    int n = nodetree_add_node(t, type, x, y);
    if (n >= 0) t->nodes[n].selected = true; // as Blender's nodes.new()
    return n;
}

static void set_label(Node* n, const char* label) { snprintf(n->label, sizeof n->label, "%s", label); }

static bool is_texture_type(int type) {
    return type == NODE_TEX_IMAGE || type == NODE_TEX_NOISE || type == NODE_TEX_VORONOI || type == NODE_TEX_CHECKER ||
           type == NODE_TEX_GRADIENT || type == NODE_TEX_WAVE || type == NODE_TEX_WHITE_NOISE;
}

// --- Add Texture Setup ------------------------------------------------------------------------------------------

int nw_add_texture_setup(NodeTree* t) {
    int count = t->node_count, done = 0;
    bool sel[NT_MAX_NODES];
    for (int i = 0; i < count; i++) sel[i] = t->nodes[i].selected;
    for (int i = 0; i < count; i++) {
        if (!sel[i]) continue;
        const NodeDef* d = node_def(t->nodes[i].type);
        if (!d || d->nin == 0) continue;
        // The first free input (shader inputs take no texture), counting the shown inputs up to it.
        int target = -1, input_index = 0;
        for (int k = 0; k < d->nin; k++) {
            if (!node_input_available(&t->nodes[i], k)) continue;
            input_index++;
            if (d->in[k].type != SOCK_SHADER && !linked_in(t, i, k)) {
                target = k;
                break;
            }
        }
        if (target < 0) continue;
        const float padding = 40.0f;
        float locx = t->nodes[i].x, locy = t->nodes[i].y + (float)input_index * padding, x_offset = 0.0f;
        bool is_texture = is_texture_type(t->nodes[i].type);
        int to = i, to_sock = target;
        t->nodes[i].selected = false;
        if (!is_texture) { // an Image Texture before ordinary nodes
            int img = add_node(t, NODE_TEX_IMAGE, 0, 0);
            if (img < 0) break;
            x_offset += node_width(t, img) + padding;
            t->nodes[img].x = locx - x_offset;
            t->nodes[img].y = locy;
            t->active = img;
            nodetree_link(t, img, 0, to, to_sock);
            to = img;
            to_sock = nw_input(NODE_TEX_IMAGE, "Vector");
        }
        int map = add_node(t, NODE_MAPPING, 0, 0);
        if (map < 0) break;
        x_offset += node_width(t, map) + padding;
        t->nodes[map].x = locx - x_offset;
        t->nodes[map].y = locy;
        nodetree_link(t, map, 0, to, to_sock);
        int tc = add_node(t, NODE_TEX_COORD, 0, 0);
        if (tc < 0) break;
        x_offset += node_width(t, tc) + padding;
        t->nodes[tc].x = locx - x_offset;
        t->nodes[tc].y = locy;
        bool generated = is_texture && t->nodes[i].type != NODE_TEX_IMAGE; // procedural textures: Generated, images: UV
        nodetree_link(t, tc, nw_output(NODE_TEX_COORD, generated ? "Generated" : "UV"), map, nw_input(NODE_MAPPING, "Vector"));
        done++;
    }
    return done;
}

// --- Principled Texture Setup --------------------------------------------------------------------------------------

#define NW_MAX_FILES 64
#define NW_MAX_TAGS 24

// Node Wrangler's default tags (preferences.py), in the add-on's socket order.
static const struct {
    const char* socket;
    const char* tags;
} NW_SOCKETS[] = {
    { "Displacement", "displacement displace disp dsp height heightmap" },
    { "Base Color", "diffuse diff albedo base col color basecolor" },
    { "Metallic", "metallic metalness metal mtl" },
    { "Specular IOR Level", "specularity specular spec spc" },
    { "Roughness", "roughness rough rgh gloss glossy glossiness" },
    { "Bump", "bump bmp" },
    { "Normal", "normal nor nrm nrml norm" },
    { "Transmission Weight", "transmission transparency" },
    { "Emission Color", "emission emissive emit" },
    { "Alpha", "alpha opacity" },
    { "Ambient Occlusion", "ao ambient occlusion" },
};
#define NW_SOCKET_COUNT ((int)(sizeof NW_SOCKETS / sizeof NW_SOCKETS[0]))

typedef struct TagList {
    char tag[NW_MAX_TAGS][32];
    int first, count; // the live range (common prefixes and suffixes are dropped from the ends)
    bool alive;
} TagList;

static const char* base_name(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

// split_into_components: 'WallTexture_diff_2k.002.jpg' -> wall texture diff k (empty pieces kept, like Python's split)
static void split_components(const char* path, TagList* out) {
    char s[256];
    snprintf(s, sizeof s, "%s", base_name(path));
    char* dot = strrchr(s, '.');
    if (dot && dot != s) *dot = '\0';
    char t[512];
    size_t n = 0;
    for (size_t i = 0; s[i] && n + 2 < sizeof t; i++) {
        unsigned char c = (unsigned char)s[i];
        if (isdigit(c)) continue;
        // CamelCase: a lower case letter followed by an upper case one (digits were removed first)
        if (n > 0 && islower((unsigned char)t[n - 1]) && isupper(c)) t[n++] = ' ';
        t[n++] = (c == '_' || c == '.' || c == '-' || c == '#') ? ' ' : (char)c;
    }
    t[n] = '\0';
    memset(out, 0, sizeof *out);
    out->alive = true;
    const char* p = t;
    for (;;) {
        const char* sp = strchr(p, ' ');
        size_t len = sp ? (size_t)(sp - p) : strlen(p);
        if (out->count < NW_MAX_TAGS) {
            char* d = out->tag[out->count++];
            size_t k = 0;
            for (; k < len && k + 1 < 32; k++) d[k] = (char)tolower((unsigned char)p[k]);
            d[k] = '\0';
        }
        if (!sp) break;
        p = sp + 1;
    }
}

static bool tag_in(const char* tags, const char* tag) {
    size_t n = strlen(tag);
    for (const char* p = tags; *p;) {
        const char* sp = strchr(p, ' ');
        size_t len = sp ? (size_t)(sp - p) : strlen(p);
        if (len == n && strncmp(p, tag, n) == 0) return true;
        if (!sp) break;
        p = sp + 1;
    }
    return false;
}

static bool list_has(const TagList* l, const char* tag) {
    for (int k = l->first; k < l->first + l->count; k++)
        if (strcmp(l->tag[k], tag) == 0) return true;
    return false;
}

static bool list_matches(const TagList* l, const char* tags) {
    for (int k = l->first; k < l->first + l->count; k++)
        if (tag_in(tags, l->tag[k])) return true;
    return false;
}

void nw_match_textures(const char* const* names, int count, int* file_of) {
    static TagList lists[NW_MAX_FILES];
    if (count > NW_MAX_FILES) count = NW_MAX_FILES;
    int alive = 0;
    for (int i = 0; i < count; i++) {
        split_components(names[i], &lists[i]);
        alive++;
    }
    char all_tags[1024] = "";
    for (int s = 0; s < NW_SOCKET_COUNT; s++) {
        strcat(all_tags, NW_SOCKETS[s].tags);
        strcat(all_tags, " ");
    }
    // files_to_clean_file_names_for_sockets: common prefixes / suffixes and names matching no tag go away.
    while (alive > 1) {
        bool changed = false;
        for (int end = 0; end < 2; end++) { // prefix, then suffix
            int sample = -1;
            for (int i = 0; i < count; i++)
                if (lists[i].alive) {
                    sample = i;
                    break;
                }
            if (sample < 0 || lists[sample].count == 0) continue;
            const TagList* sl = &lists[sample];
            const char* common = end == 0 ? sl->tag[sl->first] : sl->tag[sl->first + sl->count - 1];
            bool same = true;
            for (int i = 0; i < count && same; i++) {
                const TagList* l = &lists[i];
                if (!l->alive) continue;
                if (l->count == 0) same = false;
                else same = strcmp(end == 0 ? l->tag[l->first] : l->tag[l->first + l->count - 1], common) == 0;
            }
            if (!same) continue;
            for (int i = 0; i < count; i++) {
                if (!lists[i].alive) continue;
                if (end == 0) lists[i].first++;
                lists[i].count--;
            }
            changed = true;
        }
        for (int i = 0; i < count; i++)
            if (lists[i].alive && !list_matches(&lists[i], all_tags)) {
                lists[i].alive = false;
                alive--;
                changed = true;
            }
        if (!changed) break;
    }
    // match_files_to_socket_names: the first remaining file sharing a tag with the socket (no DirectX normal maps).
    for (int s = 0; s < NW_SOCKET_COUNT; s++) {
        file_of[s] = -1;
        for (int i = 0; i < count; i++) {
            const TagList* l = &lists[i];
            if (!l->alive) continue;
            if (strcmp(NW_SOCKETS[s].socket, "Normal") == 0 && (list_has(l, "dx") || list_has(l, "directx"))) continue;
            if (!list_matches(l, NW_SOCKETS[s].tags)) continue;
            file_of[s] = i; // one file per socket; a file may serve two sockets, as in the add-on
            break;
        }
    }
}

const char* nw_texture_socket(int s) { return s >= 0 && s < NW_SOCKET_COUNT ? NW_SOCKETS[s].socket : NULL; }

static int image_node(NodeTree* t, const char* path, bool data, const char* label) {
    int n = add_node(t, NODE_TEX_IMAGE, 0, 0);
    if (n < 0) return -1;
    snprintf(t->nodes[n].image, sizeof t->nodes[n].image, "%s", path);
    if (data) t->nodes[n].prop[2] = IMAGE_COLORSPACE_NONCOLOR;
    set_label(&t->nodes[n], label);
    return n;
}

static bool file_has_tag(const char* path, const char* tags) {
    TagList l;
    split_components(path, &l);
    return list_matches(&l, tags);
}

bool nw_is_image_file(const char* path) {
    const char* dot = strrchr(path, '.');
    if (!dot) return false;
    static const char* const EXT[] = { "png", "jpg", "jpeg", "tga", "tif", "tiff", "exr", "hdr", "bmp", "webp", "dds", "jp2", "j2k" };
    char e[8];
    size_t n = strlen(dot + 1);
    if (n == 0 || n >= sizeof e) return false;
    for (size_t i = 0; i <= n; i++) e[i] = (char)tolower((unsigned char)dot[1 + i]);
    for (size_t i = 0; i < sizeof EXT / sizeof EXT[0]; i++)
        if (!strcmp(e, EXT[i])) return true;
    return false;
}

int nw_drop_images(NodeTree* t, const char* const* files, int count, float x, float y) {
    const char* imgs[NW_MAX_FILES];
    int n = 0;
    for (int i = 0; i < count && n < NW_MAX_FILES; i++)
        if (nw_is_image_file(files[i])) imgs[n++] = files[i];
    if (!n) return 0;
    int p = nodetree_surface_principled(t), used = 0;
    bool matched[NW_MAX_FILES] = { 0 };
    if (p >= 0) {
        int file_of[NW_SOCKET_COUNT];
        nw_match_textures(imgs, n, file_of);
        int any = 0;
        for (int s = 0; s < NW_SOCKET_COUNT; s++)
            if (file_of[s] >= 0) matched[file_of[s]] = true, any++;
        if (any) {
            int act = t->active;
            t->active = p;
            int r = nw_principled_setup(t, imgs, n);
            used += r > 0 ? r : 0;
            if (r <= 0) memset(matched, 0, sizeof matched);
            if (act >= 0 && act < t->node_count) t->active = act;
        }
    }
    int plain = 0, last = -1;
    for (int i = 0; i < n; i++) {
        if (matched[i]) continue;
        int k = nodetree_add_node(t, NODE_TEX_IMAGE, x, y + 300.0f * (float)plain);
        if (k < 0) break;
        snprintf(t->nodes[k].image, sizeof t->nodes[k].image, "%s", imgs[i]);
        plain++;
        used++;
        last = k;
    }
    int base = nw_input(NODE_BSDF_PRINCIPLED, "Base Color");
    if (plain == 1 && last >= 0 && p >= 0 && !linked_in(t, p, base)) nodetree_link(t, last, 0, p, base);
    return used;
}

int nw_principled_setup(NodeTree* t, const char* const* files, int count) {
    int act = t->active;
    if (act < 0 || act >= t->node_count || t->nodes[act].type != NODE_BSDF_PRINCIPLED) return -1;
    if (count > NW_MAX_FILES) count = NW_MAX_FILES;
    int file_of[NW_SOCKET_COUNT];
    nw_match_textures(files, count, file_of);
    float ax = t->nodes[act].x, ay = t->nodes[act].y;
    int textures[NW_MAX_FILES + 4], ntex = 0, used = 0;
    int disp_tex = -1, ao_tex = -1, normal_node = -1, normal_tex = -1, bump_node = -1, bump_tex = -1;
    int rough_tex = -1, invert = -1;
    for (int s = 0; s < NW_SOCKET_COUNT; s++) {
        const char* sock = NW_SOCKETS[s].socket;
        int f = file_of[s];
        if (f < 0) continue;
        const char* path = files[f];
        if (strcmp(sock, "Displacement") == 0) {
            disp_tex = image_node(t, path, true, "Displacement");
            int disp = add_node(t, NODE_DISPLACEMENT, ax + 100.0f, ay + 700.0f);
            if (disp_tex < 0 || disp < 0) break;
            nodetree_link(t, disp_tex, 0, disp, nw_input(NODE_DISPLACEMENT, "Height"));
            int o = nodetree_output_node(t), oi = nw_input(NODE_OUTPUT_MATERIAL, "Displacement");
            if (o >= 0 && !linked_in(t, o, oi)) nodetree_link(t, disp, 0, o, oi);
            used++;
            continue;
        }
        if (strcmp(sock, "Bump") == 0) {
            bump_tex = image_node(t, path, true, "Bump");
            bump_node = add_node(t, NODE_BUMP, 0, 0);
            if (bump_tex < 0 || bump_node < 0) break;
            nodetree_link(t, bump_tex, 0, bump_node, nw_input(NODE_BUMP, "Height"));
            nodetree_link(t, bump_node, 0, act, nw_input(NODE_BSDF_PRINCIPLED, "Normal"));
            used++;
            continue;
        }
        if (strcmp(sock, "Normal") == 0) {
            normal_tex = image_node(t, path, true, "Normal");
            normal_node = add_node(t, NODE_NORMAL_MAP, 0, 0);
            if (normal_tex < 0 || normal_node < 0) break;
            nodetree_link(t, normal_tex, 0, normal_node, nw_input(NODE_NORMAL_MAP, "Color"));
            if (bump_node < 0) nodetree_link(t, normal_node, 0, act, nw_input(NODE_BSDF_PRINCIPLED, "Normal"));
            else nodetree_link(t, normal_node, 0, bump_node, nw_input(NODE_BUMP, "Normal"));
            used++;
            continue;
        }
        if (strcmp(sock, "Ambient Occlusion") == 0) {
            ao_tex = image_node(t, path, true, "Ambient Occlusion");
            if (ao_tex < 0) break;
            used++;
            continue;
        }
        int in = nw_input(NODE_BSDF_PRINCIPLED, sock);
        if (in < 0) continue;
        int tex;
        int l = nodetree_input_link(t, act, in);
        if (l < 0) { // a new image into the input
            bool data = strcmp(sock, "Base Color") != 0 && strcmp(sock, "Emission Color") != 0;
            tex = image_node(t, path, data, sock);
            if (tex < 0) break;
            if (strcmp(sock, "Roughness") == 0 && !file_has_tag(path, "roughness rough rgh")) { // a gloss map: inverted
                invert = add_node(t, NODE_INVERT, 0, 0);
                if (invert < 0) break;
                nodetree_link(t, tex, 0, invert, nw_input(NODE_INVERT, "Color"));
                nodetree_link(t, invert, 0, act, in);
                rough_tex = tex;
            } else {
                nodetree_link(t, tex, 0, act, in);
            }
        } else { // already fed: only aligned with the others
            tex = t->links[l].from;
            set_label(&t->nodes[tex], sock);
        }
        textures[ntex++] = tex;
        used++;
    }
    if (used == 0) return 0;
    if (disp_tex >= 0) textures[ntex++] = disp_tex;
    if (bump_tex >= 0) textures[ntex++] = bump_tex;
    if (normal_tex >= 0) textures[ntex++] = normal_tex;
    if (ao_tex >= 0) { // the ambient occlusion texture goes on top
        memmove(&textures[1], &textures[0], sizeof textures[0] * (size_t)ntex);
        textures[0] = ao_tex;
        ntex++;
    }
    for (int i = 0; i < ntex; i++) {
        t->nodes[textures[i]].x = ax - 550.0f;
        t->nodes[textures[i]].y = ay - 200.0f + 280.0f * (float)i;
    }
    if (normal_node >= 0) {
        t->nodes[normal_node].x = t->nodes[normal_tex].x + 300.0f;
        t->nodes[normal_node].y = t->nodes[normal_tex].y;
    }
    if (bump_node >= 0) {
        t->nodes[bump_node].x = t->nodes[bump_tex].x + 300.0f;
        t->nodes[bump_node].y = t->nodes[bump_tex].y;
    }
    if (invert >= 0) {
        t->nodes[invert].x = t->nodes[rough_tex].x + 300.0f;
        t->nodes[invert].y = t->nodes[rough_tex].y;
    }
    // One Mapping + Texture Coordinate (UV) feeding every texture (the add-on goes through a reroute).
    int map = add_node(t, NODE_MAPPING, ax - 1050.0f, ay);
    int tc = add_node(t, NODE_TEX_COORD, ax - 1250.0f, ay);
    if (map >= 0 && tc >= 0) {
        for (int i = 0; i < ntex; i++) {
            const NodeDef* d = node_def(t->nodes[textures[i]].type);
            if (d && d->nin > 0 && d->in[0].type != SOCK_SHADER) nodetree_link(t, map, 0, textures[i], 0);
        }
        nodetree_link(t, tc, nw_output(NODE_TEX_COORD, "UV"), map, nw_input(NODE_MAPPING, "Vector"));
    }
    t->nodes[act].selected = false;
    return used;
}

// --- Merge Nodes -------------------------------------------------------------------------------------------------

typedef struct MergeItem {
    int node;
    float x, y, w;
} MergeItem;

static int cmp_x_desc(const void* a, const void* b) {
    float d = ((const MergeItem*)b)->x - ((const MergeItem*)a)->x;
    return (d > 0) - (d < 0);
}
static int cmp_y_asc(const void* a, const void* b) { // topmost first (Blender: y descending)
    float d = ((const MergeItem*)a)->y - ((const MergeItem*)b)->y;
    return (d > 0) - (d < 0);
}

static bool mode_is_blend(NwMergeMode m) { return m <= NW_MERGE_DIVIDE; }
static bool mode_is_math(NwMergeMode m) { return m != NW_MERGE_MIX; }

static int blend_of(NwMergeMode m) {
    switch (m) {
    case NW_MERGE_ADD: return BLEND_ADD;
    case NW_MERGE_MULTIPLY: return BLEND_MUL;
    case NW_MERGE_SUBTRACT: return BLEND_SUB;
    case NW_MERGE_DIVIDE: return BLEND_DIV;
    default: return BLEND_MIX;
    }
}

static int math_of(NwMergeMode m) {
    switch (m) {
    case NW_MERGE_SUBTRACT: return MATH_SUBTRACT;
    case NW_MERGE_MULTIPLY: return MATH_MULTIPLY;
    case NW_MERGE_DIVIDE: return MATH_DIVIDE;
    case NW_MERGE_LESS_THAN: return MATH_LESS_THAN;
    case NW_MERGE_GREATER_THAN: return MATH_GREATER_THAN;
    default: return MATH_ADD;
    }
}

// The link goes (directly or not) into one of the merged nodes: relinking it to the merge node would make a cycle.
static bool reaches(const NodeTree* t, int to, const bool* merged) {
    for (int s = 0; s < t->node_count; s++)
        if (merged[s] && (s == to || nodetree_depends_on(t, s, to))) return true;
    return false;
}

typedef struct LinkEnd {
    int to, sock;
} LinkEnd;

static int out_links(const NodeTree* t, int n, int o, LinkEnd* out, int cap) {
    int c = 0;
    for (int l = 0; l < t->link_count && c < cap; l++)
        if (t->links[l].from == n && t->links[l].from_sock == o) out[c++] = (LinkEnd){ t->links[l].to, t->links[l].to_sock };
    return c;
}

enum { LIST_MIX, LIST_SHADER, LIST_MATH, LIST_COUNT };

int nw_merge(NodeTree* t, NwMergeMode mode, NwMergeType type) {
    static MergeItem lists[LIST_COUNT][NT_MAX_NODES];
    int counts[LIST_COUNT] = { 0 };
    bool merged[NT_MAX_NODES] = { false };
    for (int i = 0; i < t->node_count; i++) {
        const Node* nd = &t->nodes[i];
        int o = nd->selected ? nw_first_output(nd) : -1;
        if (o < 0) continue;
        int ot = node_def(nd->type)->out[o].type, list = -1;
        if (type == NW_MERGE_AUTO) {
            if (ot == SOCK_SHADER) list = (mode == NW_MERGE_MIX || mode == NW_MERGE_ADD) ? LIST_SHADER : -1;
            else if (mode == NW_MERGE_MIX) list = LIST_MIX; // Mix: every value kind through Mix nodes
            else if (ot == SOCK_COLOR) list = mode_is_blend(mode) ? LIST_MIX : -1;
            else if (ot == SOCK_FLOAT) list = mode_is_math(mode) ? LIST_MATH : -1;
        } else if (ot != SOCK_SHADER) {
            if (type == NW_MERGE_COLOR) list = mode_is_blend(mode) ? LIST_MIX : -1;
            else list = mode_is_math(mode) ? LIST_MATH : -1;
        }
        if (list < 0) continue;
        lists[list][counts[list]++] = (MergeItem){ i, nd->x, nd->y, node_def(nd->type)->width };
        merged[i] = true;
    }
    if (type == NW_MERGE_AUTO && counts[LIST_MIX] && counts[LIST_MATH]) { // colors and values together: Mix nodes
        memcpy(&lists[LIST_MIX][counts[LIST_MIX]], lists[LIST_MATH], sizeof(MergeItem) * (size_t)counts[LIST_MATH]);
        counts[LIST_MIX] += counts[LIST_MATH];
        counts[LIST_MATH] = 0;
    }
    int added = 0;
    for (int li = 0; li < LIST_COUNT; li++) {
        MergeItem* items = lists[li];
        int n = counts[li];
        if (!n) continue;
        qsort(items, (size_t)n, sizeof *items, cmp_x_desc);
        float loc_x = items[0].x + items[0].w + 70.0f;
        qsort(items, (size_t)n, sizeof *items, cmp_y_asc);
        float loc_y = n >= 2 ? 0.5f * (items[n - 1].y + items[n - 2].y) : items[n - 1].y; // between the lowest two
        float offset_y = li == LIST_SHADER ? 150.0f : 200.0f;
        int range = n > 1 ? n - 1 : 1, first = 0, second = 1;
        int count_before = t->node_count;
        bool full = false;
        for (int i = 0; i < range; i++) {
            int a;
            if (li == LIST_MIX) {
                a = add_node(t, NODE_MIX, loc_x, loc_y);
                if (a < 0) { full = true; break; }
                t->nodes[a].prop[0] = MIX_DATA_COLOR;
                t->nodes[a].prop[1] = blend_of(mode);
                if (mode != NW_MERGE_MIX) t->nodes[a].in[nw_input(NODE_MIX, "Factor")][0] = 1.0f;
                first = nw_input(NODE_MIX, "A_Color");
                second = nw_input(NODE_MIX, "B_Color");
            } else if (li == LIST_MATH) {
                a = add_node(t, NODE_MATH, loc_x, loc_y);
                if (a < 0) { full = true; break; }
                t->nodes[a].prop[0] = math_of(mode);
                first = 0;
                second = 1;
            } else {
                a = add_node(t, mode == NW_MERGE_MIX ? NODE_MIX_SHADER : NODE_ADD_SHADER, loc_x, loc_y);
                if (a < 0) { full = true; break; }
                first = mode == NW_MERGE_MIX ? 1 : 0;
                second = first + 1;
            }
            loc_y -= offset_y; // the next one above
            added++;
        }
        if (full) break;
        int count_after = t->node_count, index = count_after - 1, last_add = count_before;
        int first_sel = items[0].node, fo = nw_first_output(&t->nodes[first_sel]);
        LinkEnd ends[NT_MAX_LINKS];
        int last_out = nw_first_output(&t->nodes[last_add]);
        // Two nodes and the first has no links: the merge node takes the second's links.
        if (n == 2 && !output_linked(t, first_sel, fo)) {
            int second_sel = items[1].node;
            int c = out_links(t, second_sel, nw_first_output(&t->nodes[second_sel]), ends, NT_MAX_LINKS);
            for (int k = 0; k < c; k++)
                if (!reaches(t, ends[k].to, merged)) nodetree_link(t, last_add, last_out, ends[k].to, ends[k].sock);
        }
        int c = out_links(t, first_sel, fo, ends, NT_MAX_LINKS);
        for (int k = 0; k < c; k++)
            if (!reaches(t, ends[k].to, merged)) nodetree_link(t, last_add, last_out, ends[k].to, ends[k].sock);
        nodetree_link(t, first_sel, fo, count_after - 1, first);
        for (int i = 0; i < range; i++) {
            if (i < range - 1) nodetree_link(t, index, nw_first_output(&t->nodes[index]), index - 1, first);
            if (n > 1) {
                int from = items[i + 1].node;
                nodetree_link(t, from, nw_first_output(&t->nodes[from]), index, second);
            }
            index--;
        }
        t->active = last_add;
        for (int i = 0; i < n; i++) t->nodes[items[i].node].selected = false;
    }
    return added;
}

// --- Swap Links --------------------------------------------------------------------------------------------------

typedef struct OutLink {
    int out, to, sock;
} OutLink;

bool nw_swap_links(NodeTree* t) {
    int sel[2], ns = 0;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].selected) {
            if (ns == 2) return false; // at most two
            sel[ns++] = i;
        }
    if (ns == 2) {
        const NodeDef* d1 = node_def(t->nodes[sel[0]].type);
        const NodeDef* d2 = node_def(t->nodes[sel[1]].type);
        if (!d1->nout || !d2->nout) return false;
        OutLink l1[NT_MAX_LINKS], l2[NT_MAX_LINKS];
        int c1 = 0, c2 = 0;
        for (int l = t->link_count - 1; l >= 0; l--) {
            NodeLink k = t->links[l];
            if (k.from != sel[0] && k.from != sel[1]) continue;
            OutLink o = { k.from_sock, k.to, k.to_sock };
            if (k.from == sel[0]) l1[c1++] = o;
            else l2[c2++] = o;
            t->links[l] = t->links[--t->link_count];
        }
        // Output i of one goes to output i of the other (lost when it has fewer outputs, as in the add-on).
        for (int k = 0; k < c1; k++)
            if (l1[k].out < d2->nout) nodetree_link(t, sel[1], l1[k].out, l1[k].to, l1[k].sock);
        for (int k = 0; k < c2; k++)
            if (l2[k].out < d1->nout) nodetree_link(t, sel[0], l2[k].out, l2[k].to, l2[k].sock);
        return c1 + c2 > 0;
    }
    if (ns != 1) return false;
    int n = sel[0];
    const NodeDef* d = node_def(t->nodes[n].type);
    // Linked inputs with the number of linked inputs of their type; the type with most first.
    int ins[NODE_MAX_IN], same[NODE_MAX_IN], c = 0;
    for (int i = 0; i < d->nin; i++) {
        if (!linked_in(t, n, i)) continue;
        int s = 0;
        for (int j = 0; j < d->nin; j++)
            if (d->in[j].type == d->in[i].type && linked_in(t, n, j)) s++;
        ins[c] = i;
        same[c++] = s;
    }
    if (!c) return false;
    int best = 0;
    for (int k = 1; k < c; k++)
        if (same[k] > same[best]) best = k;
    int a = ins[best];
    if (same[best] == 2 || (same[best] == 1 && c == 2)) { // swap the pair
        int b = -1;
        if (same[best] == 2) {
            for (int k = 0; k < c; k++)
                if (ins[k] != a && d->in[ins[k]].type == d->in[a].type) b = ins[k];
        } else {
            b = ins[best == 0 ? 1 : 0];
        }
        NodeLink la = t->links[nodetree_input_link(t, n, a)], lb = t->links[nodetree_input_link(t, n, b)];
        nodetree_link(t, lb.from, lb.from_sock, n, a);
        nodetree_link(t, la.from, la.from_sock, n, b);
        return true;
    }
    if (same[best] == 1 && c == 1) { // a lone link moves to the next free input
        NodeLink la = t->links[nodetree_input_link(t, n, a)];
        nodetree_unlink_input(t, n, a);
        for (int step = 1; step <= d->nin; step++) {
            int i = (a + step) % d->nin;
            if (i == a || linked_in(t, n, i) || !node_input_available(&t->nodes[n], i)) continue;
            if (nodetree_link(t, la.from, la.from_sock, n, i)) return true;
        }
        nodetree_link(t, la.from, la.from_sock, n, a);
        return false;
    }
    return false;
}

// --- Lazy Connect / Lazy Mix --------------------------------------------------------------------------------------

// Socket names as Blender shows them: the identifier up to '_' ("A_Color" -> "A", "Value_001" -> "Value").
static bool same_name(const char* a, const char* b) {
    size_t la = strcspn(a, "_"), lb = strcspn(b, "_");
    return la == lb && strncmp(a, b, la) == 0;
}

bool nw_lazy_connect(NodeTree* t, int a, int b) {
    if (a < 0 || b < 0 || a >= t->node_count || b >= t->node_count || a == b) return false;
    const Node *na = &t->nodes[a], *nb = &t->nodes[b];
    const NodeDef *da = node_def(na->type), *db = node_def(nb->type);
    int outs[NODE_MAX_OUT], no = 0, ins[NODE_MAX_IN], ni = 0;
    for (int o = 0; o < da->nout; o++)
        if (node_output_available(na, o)) outs[no++] = o;
    for (int i = 0; i < db->nin; i++)
        if (node_input_available(nb, i)) ins[ni++] = i;
    for (int pass = 0; pass < 5; pass++) // the add-on's autolink, in its order
        for (int x = 0; x < no; x++) {
            if (pass == 2 && x > 0) break; // "force some connection": the first output only
            for (int y = 0; y < ni; y++) {
                const SocketDef *so = &da->out[outs[x]], *si = &db->in[ins[y]];
                bool free_in = !linked_in(t, b, ins[y]);
                bool ok = pass == 0   ? free_in && same_name(so->name, si->name)
                          : pass == 1 ? free_in && so->type == si->type
                          : pass == 2 ? free_in
                          : pass == 3 ? so->type == si->type
                                      : true;
                if (ok && nodetree_link(t, a, outs[x], b, ins[y])) return true;
            }
        }
    return false;
}

int nw_lazy_mix(NodeTree* t, int a, int b) {
    if (a < 0 || b < 0 || a >= t->node_count || b >= t->node_count || a == b) return 0;
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = i == a || i == b;
    return nw_merge(t, NW_MERGE_MIX, NW_MERGE_AUTO);
}

// --- Preview ------------------------------------------------------------------------------------------------------

static int find_viewer(const NodeTree* t) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == NODE_EMISSION && strcmp(t->nodes[i].label, NW_VIEWER_LABEL) == 0) return i;
    return -1;
}

bool nw_preview(NodeTree* t, int node) {
    if (node < 0 || node >= t->node_count) return false;
    const Node* nd = &t->nodes[node];
    const NodeDef* d = node_def(nd->type);
    if (nd->type == NODE_OUTPUT_MATERIAL || !d || d->nout == 0) return false;
    int viewer = find_viewer(t);
    if (node == viewer) return false;
    int out = nodetree_output_node(t);
    if (out < 0) { // get_output_location: right of the rightmost node, at the average height
        float mx = -1e9f, sy = 0.0f;
        int right = 0;
        for (int i = 0; i < t->node_count; i++) {
            sy += t->nodes[i].y;
            if (t->nodes[i].x > mx) {
                mx = t->nodes[i].x;
                right = i;
            }
        }
        out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, mx + node_width(t, right) + 80.0f, sy / (float)t->node_count);
        if (out < 0) return false;
    }
    // The shown outputs; the one after the last one already previewed (cycling).
    int valid[NODE_MAX_OUT], nv = 0;
    for (int o = 0; o < d->nout; o++)
        if (node_output_available(nd, o)) valid[nv++] = o;
    if (!nv) return false;
    int out_i = valid[0];
    for (int k = 0; k < nv; k++)
        for (int l = 0; l < t->link_count; l++) {
            const NodeLink* lk = &t->links[l];
            if (lk->from != node || lk->from_sock != valid[k]) continue;
            if (lk->to == out || (lk->to == viewer && viewer >= 0)) out_i = valid[(k + 1) % nv];
        }
    const SocketDef* so = &d->out[out_i];
    if (so->type == SOCK_SHADER) {
        int sock = strcmp(so->name, "Volume") == 0 ? nw_input(NODE_OUTPUT_MATERIAL, "Volume") : 0;
        if (!nodetree_link(t, node, out_i, out, sock)) return false;
        if (viewer >= 0) { // a shader again: the viewer goes away
            nodetree_remove_node(t, viewer);
            if (node > viewer) node--;
        }
    } else {
        if (viewer < 0) {
            viewer = nodetree_add_node(t, NODE_EMISSION, t->nodes[out].x, t->nodes[out].y - 140.0f);
            if (viewer < 0) return false;
            set_label(&t->nodes[viewer], NW_VIEWER_LABEL);
        }
        nodetree_link(t, node, out_i, viewer, nw_input(NODE_EMISSION, "Color"));
        nodetree_link(t, viewer, 0, out, 0);
    }
    t->active = node;
    t->nodes[node].selected = true;
    return true;
}

// --- Delete with Reconnect, Detach Outputs, Delete Unused ---------------------------------------------------------

typedef struct Relink {
    int from, from_sock, to, to_sock;
} Relink;

static void remove_reconnect(NodeTree* t, int n) {
    const NodeDef* d = node_def(t->nodes[n].type);
    Relink rl[NT_MAX_LINKS];
    int c = 0;
    for (int o = 0; d && o < d->nout; o++) {
        // The internal link: the first linked input of the output's type, else any linked value input.
        int src = -1;
        for (int pass = 0; pass < 2 && src < 0; pass++)
            for (int i = 0; i < d->nin && src < 0; i++) {
                if (!linked_in(t, n, i)) continue;
                bool fits = pass == 0 ? d->in[i].type == d->out[o].type
                                      : (d->in[i].type == SOCK_SHADER) == (d->out[o].type == SOCK_SHADER);
                if (fits) src = i;
            }
        if (src < 0) continue;
        NodeLink in = t->links[nodetree_input_link(t, n, src)];
        for (int l = 0; l < t->link_count && c < NT_MAX_LINKS; l++)
            if (t->links[l].from == n && t->links[l].from_sock == o)
                rl[c++] = (Relink){ in.from, in.from_sock, t->links[l].to, t->links[l].to_sock };
    }
    nodetree_remove_node(t, n);
    for (int k = 0; k < c; k++) {
        int from = rl[k].from > n ? rl[k].from - 1 : rl[k].from, to = rl[k].to > n ? rl[k].to - 1 : rl[k].to;
        nodetree_link(t, from, rl[k].from_sock, to, rl[k].to_sock);
    }
}

int nw_delete_reconnect(NodeTree* t) {
    int removed = 0;
    for (int i = t->node_count - 1; i >= 0; i--)
        if (t->nodes[i].selected) {
            remove_reconnect(t, i);
            removed++;
        }
    return removed;
}

int nw_detach_outputs(NodeTree* t) {
    int count = t->node_count, map[NT_MAX_NODES], copies = 0;
    for (int i = 0; i < count; i++) {
        map[i] = -1;
        if (!t->nodes[i].selected || t->node_count >= NT_MAX_NODES) continue;
        t->nodes[t->node_count] = t->nodes[i];
        t->nodes[t->node_count].selected = false;
        map[i] = t->node_count++;
        copies++;
    }
    if (!copies) return 0;
    // Duplicate keeping inputs: links between the copies and links coming into them from the rest.
    int nl = t->link_count;
    for (int l = 0; l < nl; l++) {
        NodeLink k = t->links[l];
        if (k.to >= count || map[k.to] < 0) continue;
        int from = k.from < count && map[k.from] >= 0 ? map[k.from] : k.from;
        nodetree_link(t, from, k.from_sock, map[k.to], k.to_sock);
    }
    int removed = nw_delete_reconnect(t); // the originals (the only selected nodes)
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = i >= count - removed;
    t->active = t->node_count - 1;
    return copies;
}

int nw_delete_unused(NodeTree* t) {
    int removed = 0;
    for (bool again = true; again;) { // nodes without output links, until none is left (the add-on's loop)
        again = false;
        for (int i = t->node_count - 1; i >= 0; i--) {
            if (t->nodes[i].type == NODE_OUTPUT_MATERIAL) continue;
            bool used = false;
            for (int l = 0; l < t->link_count && !used; l++) used = t->links[l].from == i;
            if (used) continue;
            nodetree_remove_node(t, i);
            removed++;
            again = true;
        }
    }
    return removed;
}

// --- Link Active to Selected, factors, labels, reset ---------------------------------------------------------------

int nw_link_active_to_selected(NodeTree* t, bool replace) {
    int act = t->active, made = 0;
    if (act < 0 || act >= t->node_count) return 0;
    const Node* an = &t->nodes[act];
    const NodeDef* ad = node_def(an->type);
    for (int o = 0; o < ad->nout && !made; o++) { // the first output that links somewhere
        if (!node_output_available(an, o)) continue;
        for (int n = 0; n < t->node_count; n++) {
            if (n == act || !t->nodes[n].selected) continue;
            const NodeDef* d = node_def(t->nodes[n].type);
            for (int i = 0; i < d->nin; i++) {
                if (d->in[i].type != ad->out[o].type || !node_input_available(&t->nodes[n], i)) continue;
                if (!replace && linked_in(t, n, i)) continue;
                if (nodetree_link(t, act, o, n, i)) made++;
                break;
            }
        }
    }
    return made;
}

int nw_change_factor(NodeTree* t, float delta, bool set, float value) {
    int changed = 0;
    for (int i = 0; i < t->node_count; i++) {
        Node* n = &t->nodes[i];
        if (!n->selected || (n->type != NODE_MIX && n->type != NODE_MIX_SHADER)) continue;
        float v = set ? value : n->in[0][0] + delta;
        n->in[0][0] = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
        changed++;
    }
    return changed;
}

int nw_clear_labels(NodeTree* t) {
    int c = 0;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].selected && t->nodes[i].label[0]) {
            t->nodes[i].label[0] = '\0';
            c++;
        }
    return c;
}

int nw_reset_nodes(NodeTree* t) {
    int c = 0;
    for (int i = 0; i < t->node_count; i++) {
        Node* n = &t->nodes[i];
        if (!n->selected) continue;
        Node d;
        node_init(&d, n->type);
        d.x = n->x;
        d.y = n->y;
        d.selected = true;
        d.panels_open = n->panels_open;
        *n = d; // the links stay: the sockets are the same
        c++;
    }
    return c;
}
