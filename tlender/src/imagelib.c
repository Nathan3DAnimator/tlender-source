#include "imagelib.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comp_nodes.h"
#include "i18n.h"
#include "material.h"
#include "shgroup.h"
#include "viewtex.h"

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", TR(msg));
}

static void tiles_init(Scene* s, int index);
static void register_tiles(const SceneImage* im);

// --- Generated images ---

void imagegen_default(ImageGen* g) {
    memset(g, 0, sizeof *g);
    g->type = IMAGE_GEN_BLANK;
    g->width = g->height = 1024;
    g->color[3] = 1.0f;
}

bool imagelib_is_generated(const char* path) {
    return path && strncmp(path, IMAGE_GEN_PREFIX, sizeof IMAGE_GEN_PREFIX - 1) == 0;
}

bool image_is_generated(const char* key) { return imagelib_is_generated(key); }

bool imagelib_generated_params(const char* path, ImageGen* g) {
    if (!imagelib_is_generated(path)) return false;
    ImageGen r;
    if (sscanf(path + sizeof IMAGE_GEN_PREFIX - 1, "%d:%d:%d:%d:%f:%f:%f:%f", &r.id, &r.type, &r.width, &r.height,
               &r.color[0], &r.color[1], &r.color[2], &r.color[3]) != 8)
        return false;
    if (r.type < 0 || r.type >= IMAGE_GEN_COUNT || r.width < 1 || r.height < 1 || r.width > IMAGE_GEN_MAX_SIZE ||
        r.height > IMAGE_GEN_MAX_SIZE)
        return false;
    *g = r;
    return true;
}

void imagelib_generated_key(const ImageGen* g, char* out, size_t cap) {
    snprintf(out, cap, IMAGE_GEN_PREFIX "%d:%d:%d:%d:%.4g:%.4g:%.4g:%.4g", g->id, g->type, g->width, g->height,
             g->color[0], g->color[1], g->color[2], g->color[3]);
}

const char* imagegen_type_name(int type) {
    static const char* const names[IMAGE_GEN_COUNT] = { N_("Vazia"), N_("Grade UV"), N_("Grade de cores") };
    return type >= 0 && type < IMAGE_GEN_COUNT ? names[type] : "?";
}

const char* imagelib_colorspace_name(int colorspace) {
    return colorspace == IMAGE_COLORSPACE_NONCOLOR ? "Non-Color" : "sRGB";
}

static uint8_t to_byte(float v) { return (uint8_t)(fminf(fmaxf(v, 0.0f), 1.0f) * 255.0f + 0.5f); }

static void hsv_to_rgb(float h, float s, float v, float out[3]) {
    float hh = (h - floorf(h)) * 6.0f;
    int i = (int)hh;
    float f = hh - (float)i, p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
    float rgb[6][3] = { { v, t, p }, { q, v, p }, { p, v, t }, { p, q, v }, { t, p, v }, { v, p, q } };
    memcpy(out, rgb[i % 6], sizeof(float) * 3);
}

// Blender's UV Grid (image_buf_fill_checker): 32 px checkers of two grays with a colored cross in each, the hue
// stepping along both axes. y counts from the bottom, as in Blender's buffers.
static void fill_uv_grid(uint8_t* out, int w, int h) {
    const int cw = 32;
    for (int row = 0; row < h; row++) {
        int y = h - 1 - row;
        float hoffs = 0.125f * (float)(y / cw);
        for (int x = 0; x < w; x++) {
            uint8_t* p = out + ((size_t)row * w + x) * 4;
            bool dark = ((x / cw) + (y / cw)) % 2 == 0;
            uint8_t v = dark ? 64 : 150;
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
            int dx = abs(x % cw - cw / 2), dy = abs(y % cw - cw / 2);
            if (dx < 4 && dy < 4 && (dx < 1 || dy < 1)) {
                float rgb[3];
                hsv_to_rgb(fmodf(fabsf(0.125f * (float)(x / cw) - hoffs), 1.0f), 1.0f, 1.0f, rgb);
                for (int k = 0; k < 3; k++) p[k] = to_byte(rgb[k]);
            }
        }
    }
}

// The viewport's Color Grid (viewtex_uv_grid), made square at a multiple of 64 and sampled to w x h.
static bool fill_color_grid(uint8_t* out, int w, int h) {
    int big = w > h ? w : h, size = (big + 63) / 64 * 64;
    if (size > 4096) size = 4096;
    uint32_t* grid = malloc(sizeof *grid * (size_t)size * size);
    if (!grid) return false;
    viewtex_uv_grid(grid, size);
    for (int row = 0; row < h; row++) {
        int gy = (int)(((double)(h - 1 - row) + 0.5) * size / h); // the grid's row 0 is the bottom
        for (int x = 0; x < w; x++) {
            int gx = (int)(((double)x + 0.5) * size / w);
            uint32_t c = grid[(size_t)gy * size + gx];
            uint8_t* p = out + ((size_t)row * w + x) * 4;
            p[0] = (uint8_t)c;
            p[1] = (uint8_t)(c >> 8);
            p[2] = (uint8_t)(c >> 16);
            p[3] = 255;
        }
    }
    free(grid);
    return true;
}

uint8_t* image_generated_rgba(const char* key, int* width, int* height, char* err, size_t err_cap) {
    ImageGen g;
    if (!imagelib_generated_params(key, &g)) {
        set_err(err, err_cap, N_("Parâmetros inválidos de imagem gerada."));
        return NULL;
    }
    uint8_t* out = malloc((size_t)g.width * g.height * 4);
    if (!out) {
        set_err(err, err_cap, N_("Memória insuficiente para a imagem."));
        return NULL;
    }
    if (g.type == IMAGE_GEN_UV_GRID) {
        fill_uv_grid(out, g.width, g.height);
    } else if (g.type == IMAGE_GEN_COLOR_GRID) {
        if (!fill_color_grid(out, g.width, g.height)) {
            free(out);
            set_err(err, err_cap, N_("Memória insuficiente para a imagem."));
            return NULL;
        }
    } else {
        uint8_t c[4] = { to_byte(g.color[0]), to_byte(g.color[1]), to_byte(g.color[2]), to_byte(g.color[3]) };
        for (size_t i = 0; i < (size_t)g.width * g.height; i++) memcpy(out + i * 4, c, 4);
    }
    *width = g.width;
    *height = g.height;
    return out;
}

// --- The list ---

int imagelib_find(const Scene* s, const char* path) {
    if (!path || !path[0]) return -1;
    for (int i = 0; i < s->image_count; i++)
        if (strcmp(s->images[i].path, path) == 0) return i;
    return -1;
}

int imagelib_find_name(const Scene* s, const char* name) {
    for (int i = 0; i < s->image_count; i++)
        if (strcmp(s->images[i].name, name) == 0) return i;
    return -1;
}

static bool name_taken(const Scene* s, const char* name, int except) {
    for (int i = 0; i < s->image_count; i++)
        if (i != except && strcmp(s->images[i].name, name) == 0) return true;
    return false;
}

void imagelib_unique_name(const Scene* s, const char* base, int except, char* out, size_t cap) {
    char stem[TL_NAME_LEN];
    snprintf(stem, sizeof stem, "%.55s", base && base[0] ? base : "Untitled");
    size_t len = strlen(stem); // a ".NNN" suffix is dropped first, like Blender
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9' && stem[len - 2] >= '0' &&
        stem[len - 2] <= '9' && stem[len - 1] >= '0' && stem[len - 1] <= '9' && name_taken(s, stem, except))
        stem[len - 4] = '\0';
    if (!name_taken(s, stem, except)) {
        snprintf(out, cap, "%s", stem);
        return;
    }
    for (int k = 1;; k++) {
        char cand[TL_NAME_LEN + 8];
        snprintf(cand, sizeof cand, "%s.%03d", stem, k);
        if (!name_taken(s, cand, except)) {
            snprintf(out, cap, "%s", cand);
            return;
        }
    }
}

static const char* file_name(const char* path) {
    const char* name = path;
    for (const char* c = path; *c; c++)
        if (*c == '/' || *c == '\\') name = c + 1;
    return name;
}

static int append(Scene* s, const char* path, const char* name, int colorspace) {
    if (s->image_count == s->image_cap) {
        int nc = s->image_cap ? s->image_cap * 2 : 8;
        SceneImage* q = realloc(s->images, sizeof *q * (size_t)nc);
        if (!q) return -1;
        s->images = q;
        s->image_cap = nc;
    }
    SceneImage* im = &s->images[s->image_count];
    memset(im, 0, sizeof *im);
    imagelib_unique_name(s, name, -1, im->name, sizeof im->name);
    snprintf(im->path, sizeof im->path, "%s", path);
    im->colorspace = colorspace == IMAGE_COLORSPACE_NONCOLOR ? IMAGE_COLORSPACE_NONCOLOR : IMAGE_COLORSPACE_SRGB;
    image_user_default(&im->user);
    return s->image_count++;
}

int imagelib_add(Scene* s, const char* path, const char* name, int colorspace) {
    if (!path || !path[0]) return -1;
    int i = imagelib_find(s, path);
    if (i >= 0) return i;
    int k = append(s, path, name && name[0] ? name : file_name(path), colorspace);
    if (k >= 0 && video_path_is_movie(path)) imagelib_set_source(s, k, IMAGE_SOURCE_MOVIE); // a movie is one
    return k;
}

// The id of a new generated image: one more than any generated image or tile of the list has.
static int next_gen_id(const Scene* s) {
    int id = 0;
    for (int i = 0; i < s->image_count; i++) {
        ImageGen o;
        if (imagelib_generated_params(s->images[i].path, &o) && o.id >= id) id = o.id + 1;
        for (int k = 0; k < s->images[i].tile_count; k++)
            if (s->images[i].tiles[k].generated && s->images[i].tiles[k].gen.id >= id) id = s->images[i].tiles[k].gen.id + 1;
    }
    return id;
}

int imagelib_new_generated(Scene* s, const char* name, int type, int width, int height, const float color[4]) {
    ImageGen g;
    imagegen_default(&g);
    g.type = type >= 0 && type < IMAGE_GEN_COUNT ? type : IMAGE_GEN_BLANK;
    g.width = width < 1 ? 1 : (width > IMAGE_GEN_MAX_SIZE ? IMAGE_GEN_MAX_SIZE : width);
    g.height = height < 1 ? 1 : (height > IMAGE_GEN_MAX_SIZE ? IMAGE_GEN_MAX_SIZE : height);
    if (color) memcpy(g.color, color, sizeof g.color);
    g.id = next_gen_id(s);
    char key[TL_IMAGE_PATH_LEN];
    imagelib_generated_key(&g, key, sizeof key);
    return append(s, key, name && name[0] ? name : "Untitled", IMAGE_COLORSPACE_SRGB);
}

void imagelib_rename(Scene* s, int index, const char* name) {
    if (index < 0 || index >= s->image_count || !name || !name[0]) return;
    char out[TL_NAME_LEN];
    imagelib_unique_name(s, name, index, out, sizeof out);
    memcpy(s->images[index].name, out, sizeof out);
}

// The trees with image nodes: the compositing tree (-1), the materials, the World's (index material_count), then the
// shader node groups'.
static NodeTree* image_tree(Scene* s, int i) {
    if (i > s->material_count) return shgroup_at(s, i - s->material_count - 1)->tree;
    return i < 0 ? s->comp_tree : i < s->material_count ? s->materials[i].tree : s->world.tree;
}

// Calls fn on every Image / Environment Texture node of the scene's materials and World and Image node of its compositing tree.
#define FOR_IMAGE_NODES(s, n)                                                                                         \
    for (int mi_ = -1; mi_ <= (s)->material_count + shgroup_count(s); mi_++)                                          \
        for (int ni_ = 0; image_tree(s, mi_) && ni_ < image_tree(s, mi_)->node_count; ni_++)                          \
            for (Node* n = &image_tree(s, mi_)->nodes[ni_]; n; n = NULL)                                               \
                if (node_type_uses_image(n->type) || n->type == CMP_NODE_IMAGE)

// The objects' reference images follow an image's new path ("" when it goes away).
static void refs_path(Scene* s, const char* old, const char* path) {
    for (int o = 0; o < s->object_count; o++)
        for (int k = 0; k < TL_REF_IMAGES; k++)
            if (s->objects[o].ref[k].path[0] && strcmp(s->objects[o].ref[k].path, old) == 0)
                snprintf(s->objects[o].ref[k].path, sizeof s->objects[o].ref[k].path, "%s", path);
}

void imagelib_remove(Scene* s, int index) {
    if (index < 0 || index >= s->image_count) return;
    FOR_IMAGE_NODES(s, n) {
        if (strcmp(n->image, s->images[index].path) == 0) n->image[0] = '\0';
    }
    refs_path(s, s->images[index].path, "");
    free(s->images[index].tiles);
    memmove(&s->images[index], &s->images[index + 1], sizeof *s->images * (size_t)(s->image_count - index - 1));
    s->image_count--;
}

int imagelib_purge(Scene* s) {
    imagelib_sync(s);
    int removed = 0;
    for (int i = s->image_count - 1; i >= 0; i--)
        if (s->images[i].users == 0) {
            imagelib_remove(s, i);
            removed++;
        }
    return removed;
}

void imagelib_set_colorspace(Scene* s, int index, int colorspace) {
    if (index < 0 || index >= s->image_count) return;
    colorspace = colorspace == IMAGE_COLORSPACE_NONCOLOR ? IMAGE_COLORSPACE_NONCOLOR : IMAGE_COLORSPACE_SRGB;
    s->images[index].colorspace = colorspace;
    FOR_IMAGE_NODES(s, n) {
        if (n->type == NODE_TEX_IMAGE && strcmp(n->image, s->images[index].path) == 0) n->prop[2] = colorspace;
    }
}

bool imagelib_replace(Scene* s, int index, const char* path) {
    if (index < 0 || index >= s->image_count || !path || !path[0]) return false;
    int other = imagelib_find(s, path);
    if (other >= 0) return other == index;
    char old[TL_IMAGE_PATH_LEN];
    memcpy(old, s->images[index].path, sizeof old);
    snprintf(s->images[index].path, sizeof s->images[index].path, "%s", path);
    FOR_IMAGE_NODES(s, n) {
        if (strcmp(n->image, old) == 0) snprintf(n->image, sizeof n->image, "%s", path);
    }
    refs_path(s, old, path);
    return true;
}

void imagelib_assign(Scene* s, Node* n, int index) {
    if (!n || (!node_type_uses_image(n->type) && n->type != CMP_NODE_IMAGE)) return;
    if (index < 0 || index >= s->image_count) {
        n->image[0] = '\0';
        return;
    }
    snprintf(n->image, sizeof n->image, "%s", s->images[index].path);
    if (n->type == NODE_TEX_IMAGE) n->prop[2] = s->images[index].colorspace;
}

void imagelib_sync(Scene* s) {
    for (int i = 0; i < s->image_count; i++) s->images[i].users = 0;
    int last = -1; // nodes often repeat the image before them
    FOR_IMAGE_NODES(s, n) {
        if (!n->image[0]) continue;
        int i = last >= 0 && last < s->image_count && strcmp(s->images[last].path, n->image) == 0 ? last
                                                                                                 : imagelib_find(s, n->image);
        if (i < 0) i = imagelib_add(s, n->image, NULL, n->type == NODE_TEX_IMAGE ? n->prop[2] : 0);
        if (i < 0) continue;
        s->images[i].users++;
        last = i;
    }
    // The reference images of the objects (camera backgrounds, image empties) are users too
    for (int o = 0; o < s->object_count; o++)
        for (int k = 0; k < scene_ref_slots(&s->objects[o]); k++) {
            const char* p = s->objects[o].ref[k].path;
            if (!p[0]) continue;
            int i = imagelib_find(s, p);
            if (i < 0) i = imagelib_add(s, p, NULL, 0);
            if (i >= 0) s->images[i].users++;
        }
    // Tiled images: their tile list (made the first time), handed to the cache when something shows the image.
    for (int i = 0; i < s->image_count; i++) {
        SceneImage* im = &s->images[i];
        if (!imagelib_is_tiled(im)) continue;
        if (im->tile_count == 0) tiles_init(s, i);
        if (im->users > 0 || image_cache_peek(im->path)) register_tiles(im);
    }
}

const char* imagelib_display_name(const Scene* s, const char* path) {
    if (!path || !path[0]) return "";
    int i = imagelib_find(s, path);
    return i >= 0 ? s->images[i].name : file_name(path);
}

bool imagelib_save_png(const char* key, const char* path, char* err, size_t err_cap) {
    const TlImage* im = image_cache_get(key);
    if (!im || !im->texels) {
        set_err(err, err_cap, im ? im->error : N_("A imagem não tem pixels."));
        return false;
    }
    uint8_t* rgba = malloc((size_t)im->width * im->height * 4);
    if (!rgba) {
        set_err(err, err_cap, N_("Memória insuficiente para a imagem."));
        return false;
    }
    for (int y = 0; y < im->height; y++) { // texels: bottom row first, associated alpha
        const uint32_t* src = im->texels + (size_t)(im->height - 1 - y) * im->width;
        for (int x = 0; x < im->width; x++) {
            uint32_t c = src[x], a = c >> 24;
            uint8_t* p = rgba + ((size_t)y * im->width + x) * 4;
            for (int k = 0; k < 3; k++) {
                uint32_t v = (c >> (8 * k)) & 0xFF, straight = a ? (v * 255 + a / 2) / a : 0;
                p[k] = (uint8_t)(straight > 255 ? 255 : straight);
            }
            p[3] = (uint8_t)a;
        }
    }
    bool ok = png_write_rgba(path, rgba, im->width, im->height);
    free(rgba);
    if (!ok) set_err(err, err_cap, N_("Não foi possível gravar o arquivo."));
    return ok;
}


bool imagelib_copy(SceneImage** dst, int* dst_count, const SceneImage* src, int count) {
    *dst = NULL;
    *dst_count = 0;
    if (count <= 0) return true;
    *dst = malloc(sizeof **dst * (size_t)count);
    if (!*dst) return false;
    memcpy(*dst, src, sizeof **dst * (size_t)count);
    for (int i = 0; i < count; i++) (*dst)[i].tiles = NULL;
    for (int i = 0; i < count; i++) {
        SceneImage* im = &(*dst)[i];
        if (!im->tile_count) continue;
        im->tiles = malloc(sizeof *im->tiles * (size_t)im->tile_count);
        if (!im->tiles) {
            imagelib_free_tiles(*dst, count);
            free(*dst);
            *dst = NULL;
            return false;
        }
        memcpy(im->tiles, src[i].tiles, sizeof *im->tiles * (size_t)im->tile_count);
    }
    *dst_count = count;
    return true;
}

void imagelib_free_tiles(SceneImage* images, int count) {
    for (int i = 0; images && i < count; i++) {
        free(images[i].tiles);
        images[i].tiles = NULL;
        images[i].tile_count = 0;
    }
}

// --- UDIM tiles ---

bool imagelib_is_tiled(const SceneImage* im) { return im && image_key_is_tiled(im->path); }

const char* imagelib_tile_label(const SceneImageTile* t, char* buf, size_t cap) {
    if (t->label[0]) snprintf(buf, cap, "%s", t->label);
    else snprintf(buf, cap, "%d", t->number);
    return buf;
}

void imagelib_tile_source(const SceneImage* im, const SceneImageTile* t, char* out, size_t cap) {
    if (t->generated) imagelib_generated_key(&t->gen, out, cap);
    else if (imagelib_is_generated(im->path)) snprintf(out, cap, "%s", "");
    else image_tile_key(im->path, t->number, out, cap);
}

int imagelib_tile_find(const SceneImage* im, int number) {
    for (int i = 0; i < im->tile_count; i++)
        if (im->tiles[i].number == number) return i;
    return -1;
}

int imagelib_tile_next_free(const SceneImage* im) {
    int next = IMAGE_UDIM_FIRST;
    for (int i = 0; i < im->tile_count; i++) {
        next = im->tiles[i].number + 1;
        if (i + 1 == im->tile_count || im->tiles[i + 1].number > next) break;
    }
    return next > IMAGE_UDIM_MAX ? IMAGE_UDIM_MAX : next;
}

static void register_tiles(const SceneImage* im) {
    ImageTileSource* src = malloc(sizeof *src * (size_t)(im->tile_count ? im->tile_count : 1));
    if (!src) return;
    for (int i = 0; i < im->tile_count; i++) {
        src[i].number = im->tiles[i].number;
        imagelib_tile_source(im, &im->tiles[i], src[i].key, sizeof src[i].key);
    }
    image_cache_set_tiles(im->path, src, im->tile_count);
    free(src);
}

// Makes room for a tile at its place in the number order; NULL without memory or when the number is taken.
static SceneImageTile* tile_insert(SceneImage* im, int number) {
    if (number < IMAGE_UDIM_FIRST || number > IMAGE_UDIM_MAX || imagelib_tile_find(im, number) >= 0) return NULL;
    SceneImageTile* q = realloc(im->tiles, sizeof *q * (size_t)(im->tile_count + 1));
    if (!q) return NULL;
    im->tiles = q;
    int at = 0;
    while (at < im->tile_count && im->tiles[at].number < number) at++;
    memmove(&im->tiles[at + 1], &im->tiles[at], sizeof *q * (size_t)(im->tile_count - at));
    im->tile_count++;
    SceneImageTile* t = &im->tiles[at];
    memset(t, 0, sizeof *t);
    t->number = number;
    imagegen_default(&t->gen);
    return t;
}

// The tiles a tiled image starts with: a generated one keeps its pixels as tile 1001; a file pattern, the files of its
// folder (else 1001).
static void tiles_init(Scene* s, int index) {
    SceneImage* im = &s->images[index];
    free(im->tiles);
    im->tiles = NULL;
    im->tile_count = 0;
    im->active_tile = 0;
    ImageGen g;
    if (imagelib_generated_params(im->path, &g)) {
        SceneImageTile* t = tile_insert(im, IMAGE_UDIM_FIRST);
        if (t) {
            t->generated = true;
            t->gen = g;
        }
        return;
    }
    int found[IMAGE_UDIM_MAX - IMAGE_UDIM_FIRST + 1];
    int n = image_detect_tiles(im->path, found, (int)(sizeof found / sizeof *found));
    if (n <= 0) {
        found[0] = IMAGE_UDIM_FIRST;
        n = 1;
    }
    for (int i = 0; i < n; i++) tile_insert(im, found[i]);
}

void imagelib_detect_tiles(Scene* s, int index) {
    if (index < 0 || index >= s->image_count || !imagelib_is_tiled(&s->images[index])) return;
    tiles_init(s, index);
    register_tiles(&s->images[index]);
}

int imagelib_tile_add(Scene* s, int index, int number, int count, const char* label, bool fill, const ImageGen* gen) {
    if (index < 0 || index >= s->image_count || !imagelib_is_tiled(&s->images[index])) return 0;
    int made = 0, last = -1;
    for (int k = 0; k < count && number + k <= IMAGE_UDIM_MAX; k++) {
        int id = fill ? next_gen_id(s) : 0;
        SceneImageTile* t = tile_insert(&s->images[index], number + k);
        if (!t) continue;
        if (label) snprintf(t->label, sizeof t->label, "%s", label);
        if (fill && gen) {
            t->generated = true;
            t->gen = *gen;
            t->gen.id = id;
        }
        last = number + k;
        made++;
    }
    SceneImage* im = &s->images[index];
    if (last >= 0) im->active_tile = imagelib_tile_find(im, last);
    register_tiles(im);
    return made;
}

bool imagelib_tile_remove(Scene* s, int index, int tile_index) {
    if (index < 0 || index >= s->image_count) return false;
    SceneImage* im = &s->images[index];
    if (im->tile_count <= 1 || tile_index < 0 || tile_index >= im->tile_count) return false;
    memmove(&im->tiles[tile_index], &im->tiles[tile_index + 1],
            sizeof *im->tiles * (size_t)(im->tile_count - tile_index - 1));
    im->tile_count--;
    if (im->active_tile >= im->tile_count) im->active_tile = im->tile_count - 1;
    register_tiles(im);
    return true;
}

void imagelib_tile_fill(Scene* s, int index, int tile_index, const ImageGen* gen) {
    if (index < 0 || index >= s->image_count || !gen) return;
    SceneImage* im = &s->images[index];
    if (tile_index < 0 || tile_index >= im->tile_count) return;
    int id = next_gen_id(s); // a new key: the cache makes the pixels again
    im->tiles[tile_index].generated = true;
    im->tiles[tile_index].gen = *gen;
    im->tiles[tile_index].gen.id = id;
    register_tiles(im);
}

void imagelib_tile_set_label(Scene* s, int index, int tile_index, const char* label) {
    if (index < 0 || index >= s->image_count || tile_index < 0 || tile_index >= s->images[index].tile_count) return;
    snprintf(s->images[index].tiles[tile_index].label, IMAGE_TILE_LABEL_LEN, "%s", label ? label : "");
}

// Points the image (and its nodes) at another path; its tile list stays.
static void set_path(Scene* s, int index, const char* path) {
    if (strcmp(s->images[index].path, path) == 0) return;
    char old[TL_IMAGE_PATH_LEN];
    memcpy(old, s->images[index].path, sizeof old);
    snprintf(s->images[index].path, sizeof s->images[index].path, "%s", path);
    FOR_IMAGE_NODES(s, n) {
        if (strcmp(n->image, old) == 0) snprintf(n->image, sizeof n->image, "%s", path);
    }
    refs_path(s, old, path);
}

int imagelib_open(Scene* s, const char* path, int colorspace) {
    if (!path || !path[0]) return -1;
    char pattern[TL_IMAGE_PATH_LEN];
    int found[IMAGE_UDIM_MAX - IMAGE_UDIM_FIRST + 1];
    if (!image_key_is_tiled(path) && image_tile_tokenize(path, pattern, sizeof pattern) &&
        image_detect_tiles(pattern, found, (int)(sizeof found / sizeof *found)) > 0) {
        int i = imagelib_find(s, pattern);
        if (i >= 0) return i;
        i = append(s, pattern, file_name(pattern), colorspace);
        if (i >= 0) imagelib_detect_tiles(s, i);
        return i;
    }
    int i = imagelib_add(s, path, NULL, colorspace);
    if (i >= 0 && imagelib_is_tiled(&s->images[i]) && s->images[i].tile_count == 0) imagelib_detect_tiles(s, i);
    return i;
}

bool imagelib_set_tiled(Scene* s, int index, bool tiled) {
    if (index < 0 || index >= s->image_count) return false;
    SceneImage* im = &s->images[index];
    if (imagelib_is_tiled(im) == tiled) return true;
    char path[TL_IMAGE_PATH_LEN];
    if (tiled) {
        ImageGen g;
        if (imagelib_generated_params(im->path, &g)) {
            snprintf(path, sizeof path, "%s:<UDIM>", im->path);
            if (imagelib_find(s, path) >= 0) return false;
            set_path(s, index, path);
            imagelib_free_tiles(im, 1);
            SceneImageTile* t = tile_insert(im, IMAGE_UDIM_FIRST);
            if (t) {
                t->generated = true;
                t->gen = g; // the same key: the same pixels
            }
            im->active_tile = 0;
            register_tiles(im);
            return true;
        }
        if (!image_tile_tokenize(im->path, path, sizeof path) || imagelib_find(s, path) >= 0) return false;
        set_path(s, index, path);
        imagelib_detect_tiles(s, index);
        return true;
    }
    int k = imagelib_tile_find(im, IMAGE_UDIM_FIRST);
    if (k < 0) k = 0;
    if (im->tile_count) imagelib_tile_source(im, &im->tiles[k], path, sizeof path);
    else image_tile_key(im->path, IMAGE_UDIM_FIRST, path, sizeof path);
    int other = imagelib_find(s, path);
    if (!path[0] || (other >= 0 && other != index)) return false;
    set_path(s, index, path);
    imagelib_free_tiles(im, 1);
    im->active_tile = 0;
    return true;
}

int imagelib_new_generated_tiled(Scene* s, const char* name, int type, int width, int height, const float color[4]) {
    int i = imagelib_new_generated(s, name, type, width, height, color);
    if (i < 0) return -1;
    if (!imagelib_set_tiled(s, i, true)) {
        imagelib_remove(s, i);
        return -1;
    }
    return i;
}

bool imagelib_save_tiles(Scene* s, int index, const char* pattern, char* err, size_t err_cap) {
    if (index < 0 || index >= s->image_count || !imagelib_is_tiled(&s->images[index])) {
        set_err(err, err_cap, N_("A imagem não tem tiles UDIM."));
        return false;
    }
    char pat[TL_IMAGE_PATH_LEN];
    if (!pattern || !pattern[0] || image_is_generated(pattern)) {
        set_err(err, err_cap, N_("Caminho inválido para os tiles."));
        return false;
    }
    if (!image_tile_tokenize(pattern, pat, sizeof pat)) { // "pele.png": "pele.<UDIM>.png"
        const char* name = file_name(pattern);
        const char* dot = strrchr(name, '.');
        int stem = dot ? (int)(dot - pattern) : (int)strlen(pattern);
        snprintf(pat, sizeof pat, "%.*s.<UDIM>%s", stem, pattern, dot ? dot : ".png");
    }
    int other = imagelib_find(s, pat);
    if (other >= 0 && other != index) {
        set_err(err, err_cap, N_("Outra imagem já usa esses arquivos."));
        return false;
    }
    SceneImage* im = &s->images[index];
    if (im->tile_count == 0) tiles_init(s, index);
    for (int i = 0; i < im->tile_count; i++) {
        char src[TL_IMAGE_PATH_LEN], dst[TL_IMAGE_PATH_LEN];
        imagelib_tile_source(im, &im->tiles[i], src, sizeof src);
        image_tile_key(pat, im->tiles[i].number, dst, sizeof dst);
        if (!src[0] || strcmp(src, dst) == 0) continue; // an empty tile has nothing to write; a file is already there
        if (!imagelib_save_png(src, dst, err, err_cap)) return false;
        image_cache_reload(dst); // a file written over is read again
    }
    for (int i = 0; i < im->tile_count; i++) im->tiles[i].generated = false;
    set_path(s, index, pat);
    register_tiles(&s->images[index]);
    return true;
}

static unsigned g_tick;              // imagelib_tick's count
static bool g_textured_views = true;  // out of the app: every image follows the frame

void imagelib_tick(bool textured_views) {
    g_tick++;
    g_textured_views = textured_views;
}

bool imagelib_in_sight(const SceneImage* im) { return g_textured_views || g_tick - im->shown_tick <= 2; }

const TlImage* imagelib_cache_get(Scene* s, int index) {
    if (index < 0 || index >= s->image_count) return NULL;
    SceneImage* im = &s->images[index];
    im->shown_tick = g_tick; // an editor shows it: its movie or sequence follows the timeline
    if (imagelib_is_tiled(im)) {
        if (im->tile_count == 0) tiles_init(s, index);
        register_tiles(im);
    }
    return image_cache_get(im->path);
}

bool imagelib_set_tiles(Scene* s, int index, const SceneImageTile* tiles, int count, int active) {
    if (index < 0 || index >= s->image_count || !imagelib_is_tiled(&s->images[index])) return false;
    SceneImage* im = &s->images[index];
    imagelib_free_tiles(im, 1);
    for (int i = 0; i < count; i++) {
        SceneImageTile* t = tile_insert(im, tiles[i].number);
        if (!t) continue; // out of range or repeated
        *t = tiles[i];
    }
    im->active_tile = active >= 0 && active < im->tile_count ? active : 0;
    if (!im->tile_count) tiles_init(s, index);
    register_tiles(im);
    return true;
}

// --- Movies and image sequences ---

static const char* const SOURCE_NAMES[IMAGE_SOURCE_COUNT] = { N_("Imagem única"), N_("Sequência de imagens"), N_("Vídeo"),
                                                              N_("Tiles UDIM"), N_("Gerada") };
static const char* const SOURCE_IDS[IMAGE_SOURCE_COUNT] = { "FILE", "SEQUENCE", "MOVIE", "TILED", "GENERATED" };

const char* imagelib_source_name(int source) {
    return source >= 0 && source < IMAGE_SOURCE_COUNT ? SOURCE_NAMES[source] : SOURCE_NAMES[0];
}
const char* imagelib_source_id(int source) { return source >= 0 && source < IMAGE_SOURCE_COUNT ? SOURCE_IDS[source] : "FILE"; }
int imagelib_source_from_id(const char* id) {
    for (int i = 0; id && i < IMAGE_SOURCE_COUNT; i++)
        if (strcmp(id, SOURCE_IDS[i]) == 0) return i;
    return -1;
}

int imagelib_source(const SceneImage* im) {
    if (imagelib_is_tiled(im)) return IMAGE_SOURCE_TILED;
    if (imagelib_is_generated(im->path)) return IMAGE_SOURCE_GENERATED;
    return im->source == IMAGE_SOURCE_SEQUENCE || im->source == IMAGE_SOURCE_MOVIE ? im->source : IMAGE_SOURCE_FILE;
}

int imagelib_video_kind(const SceneImage* im) {
    int src = imagelib_source(im);
    return src == IMAGE_SOURCE_MOVIE ? VIDEO_MOVIE : src == IMAGE_SOURCE_SEQUENCE ? VIDEO_SEQUENCE : VIDEO_NONE;
}

int imagelib_frame_at(const SceneImage* im, int scene_frame) {
    return imagelib_video_kind(im) == VIDEO_NONE ? -1 : image_user_frame(&im->user, scene_frame);
}

// The cache entry of the path follows the image's new source.
static void cache_follow(const SceneImage* im) {
    int kind = imagelib_video_kind(im);
    const TlImage* e = image_cache_peek(im->path);
    if (kind != VIDEO_NONE) {
        TlImage* a = image_cache_animated_entry(im->path, kind);
        if (a) a->anim_frame = -1; // shown again from its frames
    } else if (e && e->anim_kind) {
        image_cache_make_still(im->path);
    }
}

bool imagelib_set_source(Scene* s, int index, int source) {
    if (index < 0 || index >= s->image_count || source < 0 || source >= IMAGE_SOURCE_COUNT) return false;
    SceneImage* im = &s->images[index];
    int cur = imagelib_source(im);
    if (cur == source) return true;
    if (source == IMAGE_SOURCE_GENERATED) return false;
    if (source == IMAGE_SOURCE_TILED) {
        if (cur == IMAGE_SOURCE_SEQUENCE || cur == IMAGE_SOURCE_MOVIE) {
            im->source = IMAGE_SOURCE_FILE;
            cache_follow(im);
        }
        return imagelib_set_tiled(s, index, true);
    }
    if (cur == IMAGE_SOURCE_TILED && !imagelib_set_tiled(s, index, false)) return false;
    im = &s->images[index];
    if (imagelib_is_generated(im->path)) return source == IMAGE_SOURCE_FILE;
    if (source == IMAGE_SOURCE_SEQUENCE && !video_sequence_split(im->path, NULL, 0, NULL, 0, NULL, NULL)) return false;
    im->source = source;
    int kind = imagelib_video_kind(im);
    if (kind != VIDEO_NONE) image_user_for_video(&im->user, video_info(im->path, kind));
    cache_follow(im);
    return true;
}

int imagelib_open_media(Scene* s, const char* path, int colorspace) {
    if (!path || !path[0]) return -1;
    if (video_path_is_movie(path)) {
        int i = imagelib_find(s, path);
        if (i >= 0) return i;
        i = append(s, path, file_name(path), colorspace);
        if (i >= 0) imagelib_set_source(s, i, IMAGE_SOURCE_MOVIE);
        return i;
    }
    char pattern[TL_IMAGE_PATH_LEN];
    int found[IMAGE_UDIM_MAX - IMAGE_UDIM_FIRST + 1];
    bool udim = image_key_is_tiled(path) || (image_tile_tokenize(path, pattern, sizeof pattern) &&
                                             image_detect_tiles(pattern, found, (int)(sizeof found / sizeof *found)) > 0);
    int first, last, count, digits;
    if (!udim && !imagelib_is_generated(path) && video_sequence_split(path, NULL, 0, NULL, 0, NULL, NULL) &&
        video_sequence_scan(path, &first, &last, &count, &digits) && count >= 2) {
        char file[TL_IMAGE_PATH_LEN];
        video_sequence_file(path, first, file, sizeof file); // Blender keeps the first file of the range
        int i = imagelib_find(s, file);
        if (i >= 0) return i;
        i = append(s, file, file_name(file), colorspace);
        if (i >= 0) imagelib_set_source(s, i, IMAGE_SOURCE_SEQUENCE);
        return i;
    }
    return imagelib_open(s, path, colorspace);
}

// A node of the materials, the World or the compositing tree reads this file (a textured view may show it).
static bool on_a_node(const Scene* cs, const char* path) {
    Scene* s = (Scene*)cs; // FOR_IMAGE_NODES walks the trees only
    FOR_IMAGE_NODES(s, n) {
        if (n->image[0] && strcmp(n->image, path) == 0) return true;
    }
    return false;
}

bool imagelib_update_frames(const Scene* s, int frame, bool wait, int prefetch) {
    bool changed = false;
    for (int i = 0; i < s->image_count; i++) {
        const SceneImage* im = &s->images[i];
        int kind = imagelib_video_kind(im);
        if (kind == VIDEO_NONE) continue;
        // only what something shows (an entry made by a renderer, the viewport, an editor); the renders, everything
        if (!wait && !image_cache_peek(im->path)) continue;
        // not in sight (no textured view, no editor showing it in the last frames): it does not decode while playing
        if (!wait && !imagelib_in_sight(im)) continue;
        // A textured view only shows the movies of the materials: one only in the image list (the mocap's videos left
        // there) decoded every frame anyway, three 4K movies in a character's scene taking the thread pool from the
        // evaluation (its normals and stacks then ran on one thread: hitches of 20-50 ms in the play)
        // (never shown: shown_tick 0, also in the first frames after opening; out of the app g_tick stays 0: everything)
        bool shown = im->shown_tick != 0 && g_tick - im->shown_tick <= 2;
        if (!wait && g_tick > 0 && !shown && !on_a_node(s, im->path)) continue;
        TlImage* e = image_cache_animated_entry(im->path, kind);
        if (!e || (!im->user.auto_refresh && e->anim_frame >= 0)) continue;
        int n = image_user_frame(&im->user, frame), rev = e->revision;
        video_in_show(im->path, kind, n, wait || e->anim_frame < 0, e);
        changed |= e->revision != rev;
        if (prefetch > 0) {
            int list[65], k = 0;
            list[k++] = n;
            for (int d = 1; d <= prefetch && k < 65; d++) list[k++] = image_user_frame(&im->user, frame + d);
            video_in_prefetch(im->path, kind, list, k);
        }
    }
    changed |= keyplane_update_frames(s, frame, wait); // the key planes' footage and alpha (keyplane.h)
    return changed;
}
