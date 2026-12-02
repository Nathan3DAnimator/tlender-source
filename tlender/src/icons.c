#include "icons.h"
#include "icon_pack.h"
#include "interface_preset.h"
#include "platform.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

// Fixed-size RGBA atlas (white + coverage alpha, tinted when drawn). A scale change re-rasterizes into the
// same texture and queues a full upload, so the backend never has to recreate it. 4096 rows: the two-tone modeling icons
// take a second cell (their accent layer), and 48 px icons (scale 2) still fit.
#define ATLAS_W 1024
#define ATLAS_H 4096

// The program's icons, then the slots of the profile pack's own drawings (icons_extra).
#define ICON_SLOTS (ICON_COUNT + ICON_PACK_EXTRA_MAX)

typedef struct IconRect {
    float u0, v0, u1, v1;
} IconRect;

static ImTextureData* s_tex;
// The cells: the slots, then the accent layers of the two-tone icons (s_accent_cell: that cell, or -1).
static IconRect s_small[ICON_SLOTS + ICON_COUNT], s_large[ICON_SLOTS + ICON_COUNT];
static int s_accent_cell[ICON_COUNT], s_accents;
static int s_small_px, s_large_px;
static float s_scale;
// The interface profile's icon pack (plan item MI7): its drawings replace the program's icons they exist for; an icon
// drawn in colors of its own (not currentColor) is drawn untinted (only the caller's alpha is kept).
static IconPackSet s_pack = { .pack = -1 };
static bool s_colored[ICON_SLOTS];
static int s_profile = -1, s_profile_wanted = -1;
static int s_slots = ICON_COUNT; // laid out: the program's icons and the pack's own drawings (no gap for the Blender profile)

// One icon of one size into its atlas cell (the cells were laid out by rasterize_all; they do not overlap).
static void raster_item(void* arg, int index) {
    uint8_t* pixels = arg;
    int set = index / s_slots, i = index % s_slots;
    int px = set == 0 ? s_small_px : s_large_px;
    const IconRect* rc = set == 0 ? &s_small[i] : &s_large[i];
    int x = (int)lroundf(rc->u0 * ATLAS_W), y = (int)lroundf(rc->v0 * ATLAS_H);
    const SvgImage* img = i < ICON_COUNT ? &s_pack.img[i] : &s_pack.extra[i - ICON_COUNT];
    if (i >= ICON_COUNT && i - ICON_COUNT >= s_pack.extra_count) return; // an empty extra slot
    if (img->count) { // a drawing of the profile's pack, in its colors (white where it uses currentColor)
        svg_rasterize(img, px, pixels + ((size_t)y * ATLAS_W + x) * 4, ATLAS_W * 4);
        return;
    }
    uint8_t stack[2 * 64 * 64];
    uint8_t* alpha = 2 * px * px <= (int)sizeof stack ? stack : malloc((size_t)2 * px * px);
    if (!alpha) return;
    int cell = i < ICON_COUNT ? s_accent_cell[i] : -1; // a two-tone icon: its accent goes to a cell of its own
    icon_rasterize2((IconId)i, px, alpha, cell >= 0 ? alpha + px * px : NULL, px);
    for (int layer = 0; layer < (cell >= 0 ? 2 : 1); layer++) {
        const IconRect* lr = layer == 0 ? rc : set == 0 ? &s_small[s_slots + cell] : &s_large[s_slots + cell];
        int lx = (int)lroundf(lr->u0 * ATLAS_W), ly = (int)lroundf(lr->v0 * ATLAS_H);
        const uint8_t* src = alpha + layer * px * px;
        for (int r = 0; r < px; r++) {
            uint8_t* dst = pixels + ((size_t)(ly + r) * ATLAS_W + lx) * 4;
            for (int c = 0; c < px; c++) {
                dst[c * 4 + 0] = 255;
                dst[c * 4 + 1] = 255;
                dst[c * 4 + 2] = 255;
                dst[c * 4 + 3] = src[r * px + c];
            }
        }
    }
    if (alpha != stack) free(alpha);
}

static void rasterize_all(float scale) {
    s_scale = scale;
    s_slots = ICON_COUNT + s_pack.extra_count; // the same atlas as before when the profile has no drawings of its own
    s_accents = 0;
    for (int i = 0; i < ICON_COUNT; i++) // the program's two-tone icons (a drawing of the profile's pack has its own colors)
        s_accent_cell[i] = !s_pack.img[i].count && icon_has_accent((IconId)i) ? s_accents++ : -1;
    int cells = s_slots + s_accents;
    s_small_px = (int)lroundf(16.0f * scale);
    s_large_px = (int)lroundf(24.0f * scale);
    if (s_small_px < 8) s_small_px = 8;
    if (s_large_px < 12) s_large_px = 12;
    // Atlas capacity limits the scale: 1 px of padding around every icon.
    while ((cells / (ATLAS_W / (s_large_px + 2)) + 1) * (s_large_px + 2) +
               (cells / (ATLAS_W / (s_small_px + 2)) + 1) * (s_small_px + 2) >
           ATLAS_H) {
        s_small_px--;
        s_large_px--;
    }
    uint8_t* pixels = (uint8_t*)s_tex->Pixels;
    memset(pixels, 0, (size_t)ATLAS_W * ATLAS_H * 4);
    // Where each icon goes (both sizes), then every icon rasterized on the thread pool into its own cell: the atlas
    // took ~200 ms of the startup on one thread.
    int x = 1, y = 1;
    for (int set = 0; set < 2; set++) {
        int px = set == 0 ? s_small_px : s_large_px;
        IconRect* rects = set == 0 ? s_small : s_large;
        for (int i = 0; i < cells; i++) {
            if (x + px + 1 > ATLAS_W) {
                x = 1;
                y += px + 2;
            }
            rects[i].u0 = (float)x / ATLAS_W;
            rects[i].v0 = (float)y / ATLAS_H;
            rects[i].u1 = (float)(x + px) / ATLAS_W;
            rects[i].v1 = (float)(y + px) / ATLAS_H;
            x += px + 2;
        }
        y += px + 2;
        x = 1;
    }
    tl_parallel_for(2 * s_slots, raster_item, pixels);
}

static void load_profile(int preset) {
    icon_pack_set_free(&s_pack);
    icon_pack_set_load(&s_pack, preset >= 0 ? interface_preset_icons(preset) : NULL);
    for (int i = 0; i < ICON_COUNT; i++) s_colored[i] = s_pack.img[i].count && s_pack.img[i].uses_color;
    for (int i = 0; i < ICON_PACK_EXTRA_MAX; i++) s_colored[ICON_COUNT + i] = i < s_pack.extra_count && s_pack.extra[i].uses_color;
    s_profile = preset;
    if (s_pack.errors) fprintf(stderr, "icones do perfil: %d desenho(s) com erro (%s)\n", s_pack.errors, s_pack.first_error);
}

void icons_init(float ui_scale) {
    if (s_tex) {
        icons_set_scale(ui_scale);
        return;
    }
    s_tex = ImTextureData_ImTextureData();
    ImTextureData_Create(s_tex, ImTextureFormat_RGBA32, ATLAS_W, ATLAS_H);
    if (s_profile_wanted >= 0) load_profile(s_profile_wanted);
    rasterize_all(ui_scale);
    igRegisterUserTexture(s_tex);
}

static void upload_all(void) {
    // Full re-upload of the existing texture (the backend reads UpdateRect for WantUpdates).
    if (s_tex->Status == ImTextureStatus_OK) {
        s_tex->UpdateRect.x = 0;
        s_tex->UpdateRect.y = 0;
        s_tex->UpdateRect.w = ATLAS_W;
        s_tex->UpdateRect.h = ATLAS_H;
        ImTextureData_SetStatus(s_tex, ImTextureStatus_WantUpdates);
    }
}

void icons_set_scale(float ui_scale) {
    if (!s_tex || fabsf(ui_scale - s_scale) < 1e-4f) return;
    rasterize_all(ui_scale);
    upload_all();
}

void icons_set_profile(int preset) {
    if (preset >= 0 && !interface_preset_icons(preset)) preset = -1; // a profile without a pack: the program's icons
    s_profile_wanted = preset;
    if (!s_tex || preset == s_profile) return; // icons_init loads the one wanted
    load_profile(preset);
    rasterize_all(s_scale);
    upload_all();
}

int icons_profile(void) { return s_profile; }
bool icon_from_pack(IconId id) { return id > ICON_NONE && id < ICON_COUNT && s_pack.img[id].count > 0; }
int icons_pack_count(void) { return s_pack.from_pack; }
int icons_pack_errors(void) { return s_pack.errors; }

IconId icons_extra(const char* name) {
    int k = icon_pack_set_extra(&s_pack, name);
    return k >= 0 ? (IconId)(ICON_COUNT + k) : ICON_NONE;
}

IconId icons_named(const char* name) {
    if (!name || !name[0]) return ICON_NONE;
    if (icon_pack_name_is_extra(name)) return icons_extra(name);
    IconId id = icon_id_from_name(name);
    return id;
}

void icons_shutdown(void) {
    // Call after the renderer backend shut down (it frees the GPU texture of every registered texture).
    if (!s_tex) return;
    igUnregisterUserTexture(s_tex);
    ImTextureData_destroy(s_tex);
    s_tex = NULL;
    icon_pack_set_free(&s_pack);
    memset(s_colored, 0, sizeof s_colored);
    s_profile = -1;
}

float icon_size(void) { return (float)s_small_px; }
float icon_size_large(void) { return (float)s_large_px; }

void icon_draw(ImDrawList* dl, IconId id, float x, float y, float size, uint32_t color) {
    if (!s_tex || id <= ICON_NONE || id >= s_slots) return;
    bool large = size > (s_small_px + s_large_px) * 0.5f;
    const IconRect* r = large ? &s_large[id] : &s_small[id];
    float native = (float)(large ? s_large_px : s_small_px);
    // Draw at the native size when close, snapped to whole pixels, so icons stay crisp.
    if (fabsf(size - native) < 2.0f) size = native;
    if (s_colored[id]) color = (color & 0xff000000u) | 0x00ffffffu; // its own colors, the caller's transparency
    x = floorf(x + 0.5f);
    y = floorf(y + 0.5f);
    ImTextureRef_c ref;
    ref._TexData = s_tex;
    ref._TexID = ImTextureID_Invalid;
    ImDrawList_AddImage(dl, ref, (ImVec2_c){ x, y }, (ImVec2_c){ x + size, y + size }, (ImVec2_c){ r->u0, r->v0 },
                        (ImVec2_c){ r->u1, r->v1 }, color);
    int cell = id < ICON_COUNT ? s_accent_cell[id] : -1;
    if (cell >= 0) { // a two-tone icon: the element the tool acts on, in orange over the base
        const IconRect* ra = large ? &s_large[s_slots + cell] : &s_small[s_slots + cell];
        ImDrawList_AddImage(dl, ref, (ImVec2_c){ x, y }, (ImVec2_c){ x + size, y + size }, (ImVec2_c){ ra->u0, ra->v0 },
                            (ImVec2_c){ ra->u1, ra->v1 }, icon_accent_color(color));
    }
}

void icon_draw_centered(ImDrawList* dl, IconId id, float x0, float y0, float x1, float y1, float size, uint32_t color) {
    icon_draw(dl, id, (x0 + x1 - size) * 0.5f, (y0 + y1 - size) * 0.5f, size, color);
}
