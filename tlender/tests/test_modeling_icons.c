// The two-tone modeling and topology icons (MR-A of the modeling review: icons_modeling.inc, modeling_icons.c): every
// one drawn in both layers at 16, 24 and 48 px, no two alike, one icon per tool / operation, the accent's colors, and
// the review sheet (icons-modeling <file>: every icon with its name, on a dark and a light background).
#include "app_hs.h"
#include "anim_icons.h"
#include "app_meshtool.h"
#include "modeling_icons.h"
#include "seq_render.h"

static void icon_list_layers(const char* what, const ModelingIcon* list, int n, int min_count) {
    printf("ícones de %s: dois tons em 16, 24 e 48 px, todos diferentes\n", what);
    static uint8_t base[48 * 48], acc[48 * 48];
    int flat = 0, empty = 0, full = 0, dup_id = 0;
    for (int i = 0; i < n; i++) {
        flat += !icon_has_accent(list[i].id);
        for (int s = 0; s < 3; s++) {
            int px = s == 0 ? 16 : s == 1 ? 24 : 48;
            icon_rasterize2(list[i].id, px, base, acc, px);
            int nb = 0, na = 0, solid = 0, ink = 0;
            for (int k = 0; k < px * px; k++) {
                nb += base[k] > 40;
                na += acc[k] > 40;
                solid += acc[k] > 200;
                ink += base[k] > 200 || acc[k] > 200;
            }
            // both tones show: some base, some accent (a whole pixel's worth at 16 px); not a solid block (under 70% of
            // the pixels fully inked)
            if (nb < px / 2 || solid < 1 || na < px / 4) {
                empty++;
                if (s == 0) printf("  pouco desenho: %s (base %d, destaque %d)\n", icon_name(list[i].id), nb, na);
            }
            if (ink > px * px * 7 / 10) {
                full++;
                printf("  cheio demais: %s a %d px (%d de %d)\n", icon_name(list[i].id), px, ink, px * px);
            }
        }
        for (int j = 0; j < i; j++) dup_id += list[j].id == list[i].id;
    }
    CHECK(n >= min_count, "a lista tem todos os ícones de %s (%d)", what, n);
    CHECK(flat == 0, "todos em dois tons (%d de um tom só)", flat);
    CHECK(empty == 0 && full == 0, "base e destaque visíveis em 16/24/48 px (%d fracos, %d cheios demais)", empty, full);
    CHECK(dup_id == 0, "nenhum id repetido na lista (%d)", dup_id);
    // no two drawings alike (24 px, both layers together): a pair counts as alike under 3% of the pixels different
    static uint8_t a[24 * 24], b[24 * 24], fa[24 * 24], fb[24 * 24];
    int alike = 0;
    for (int i = 0; i < n; i++) {
        icon_rasterize2(list[i].id, 24, a, fa, 24);
        for (int j = 0; j < i; j++) {
            icon_rasterize2(list[j].id, 24, b, fb, 24);
            int diff = 0;
            for (int k = 0; k < 24 * 24; k++) diff += abs((int)a[k] - b[k]) > 96 || abs((int)fa[k] - fb[k]) > 96;
            if (diff < 24 * 24 * 3 / 100) {
                alike++;
                printf("  parecidos demais: %s e %s (%d px)\n", icon_name(list[i].id), icon_name(list[j].id), diff);
            }
        }
    }
    CHECK(alike == 0, "nenhum par de desenhos parecido demais (%d)", alike);
}

static void test_modeling_icons_layers(void) {
    const ModelingIcon* list;
    int n = modeling_icons(&list);
    icon_list_layers("modelagem", list, n, 130);
    // the old one-tone drawings still rasterize as one coverage (icon_rasterize: both layers together)
    static uint8_t a[24 * 24], b[24 * 24], fb[24 * 24];
    int filled = icon_rasterize(ICON_HS_BEVEL, 16, a, 16), split = icon_rasterize2(ICON_HS_BEVEL, 16, b, fb, 16);
    CHECK(filled > 0 && filled == split, "icon_rasterize = as duas camadas juntas (%d, %d)", filled, split);
    CHECK(!icon_has_accent(ICON_TRASH) && !icon_has_accent(ICON_PLAY) && !icon_has_accent(ICON_KEYFRAME),
          "os ícones genéricos (lixeira, play, keyframe dos campos) seguem de um tom");
}

static void test_modeling_icons_tools(void) {
    printf("ícones de modelagem: um por ferramenta e operação\n");
    // the 22 tools of the Edit Mode toolbar: each its own two-tone icon
    int same = 0, flat = 0;
    for (int t = MTOOL_NONE + 1; t < MTOOL_COUNT; t++) {
        const MeshToolInfo* ti = mesh_tool_info(t);
        flat += !icon_has_accent((IconId)ti->icon);
        for (int u = MTOOL_NONE + 1; u < t; u++) same += mesh_tool_info(u)->icon == ti->icon;
    }
    CHECK(same == 0 && flat == 0, "barra do Modo Edição: um ícone por ferramenta, em dois tons (%d repetidos, %d de um tom)", same,
          flat);
    // the hard surface operators: each its own (Duplicate keeps the program's Duplicate icon)
    int none = 0;
    same = flat = 0;
    for (int op = HSOP_NONE + 1; op < HSOP_COUNT; op++) {
        IconId id = icon_hs_op(op);
        none += id == ICON_NONE;
        flat += op != HSOP_DUPLICATE && !icon_has_accent(id);
        for (int o2 = HSOP_NONE + 1; o2 < op; o2++) same += icon_hs_op(o2) == id && op != HSOP_INSERT_LOOP; // Multi-Cut's Ctrl+click: a loop cut
    }
    CHECK(none == 0 && same == 0 && flat == 0, "operações HSOP: um ícone cada (%d sem, %d repetidos, %d de um tom)", none, same, flat);
    CHECK(icon_hs_op(HSOP_COUNT) == ICON_NONE && icon_hs_op(HSOP_NONE) == ICON_NONE, "HSOP fora da faixa: nenhum");
    // the modal tools show the icon of their operator
    CHECK(icon_hs_modal(HSM_BEVEL) == icon_hs_op(HSOP_BEVEL) && icon_hs_modal(HSM_BWEIGHT) == icon_hs_op(HSOP_BWEIGHT) &&
              icon_hs_modal(HSM_EDGE_SLIDE) == icon_hs_op(HSOP_EDGE_SLIDE) && icon_hs_modal(HSM_NONE) == ICON_NONE,
          "ferramentas modais: o ícone da operação");
    // the ids the other subchats of the review use (MR-C, MR-D)
    static const IconId reserved[] = { ICON_MT_MULTICUT, ICON_MT_CLOSE_HOLE, ICON_MT_STITCH, ICON_MT_TARGET_WELD, ICON_MT_CONNECT,
                                       ICON_MT_SMART_EXTRUDE, ICON_MT_QUAD_CHAMFER, ICON_MT_UNBEVEL, ICON_MT_FILLET, ICON_MT_PRESS_PULL,
                                       ICON_MT_FALLOFF_LINEAR, ICON_MT_FALLOFF_RADIAL, ICON_MT_TWIST, ICON_MT_TAPER,
                                       ICON_MT_ACTION_CENTER, ICON_MT_PIE };
    flat = 0;
    for (size_t i = 0; i < sizeof reserved / sizeof reserved[0]; i++) flat += !icon_has_accent(reserved[i]);
    CHECK(flat == 0 && strcmp(icon_name(ICON_MT_PIE), "MT_PIE") == 0, "ids reservados das ferramentas novas desenhados (%d sem)", flat);
    // the accent: orange on dark themes, deep orange on light ones, amber on a selected button; the tint's alpha kept
    uint32_t dark = icon_accent_color(0xffe0e0e0u), light = icon_accent_color(0xff202020u), sel = icon_accent_color(0xffffffffu);
    uint32_t half = icon_accent_color(0x80e0e0e0u);
    CHECK(dark != light && dark != sel && light != sel && (half >> 24) == 0x80 && (half & 0xffffff) == (dark & 0xffffff),
          "cor do destaque por tema e estado (%08x %08x %08x)", dark, light, sel);
    CHECK((dark & 0xff) > ((dark >> 16) & 0xff) + 120, "o destaque é laranja (R muito acima de B)");
}

static void test_modeling_icons_all(void) {
    test_modeling_icons_layers();
    test_modeling_icons_tools();
}

// The animation icons (icons_animation.inc, anim_icons.c): the same checks, one icon per value of every key setting, and
// no animation icon drawn like a modeling one.
static void test_anim_icons_all(void) {
    const ModelingIcon* list;
    int n = anim_icons(&list);
    icon_list_layers("animação", list, n, 95);
    printf("ícones de animação: um por interpolação, easing, alça, tipo de key e extrapolação\n");
    IconId seen[64];
    int ns = 0, bad = 0, same = 0;
    for (int k = 0; k < 5; k++) {
        int count = k == 0 ? INTERP_COUNT : k == 1 ? EASE_COUNT : k == 2 ? HANDLE_COUNT : k == 3 ? KEYTYPE_COUNT : EXTRAP_COUNT;
        for (int i = 0; i < count; i++) {
            IconId id = k == 0 ? icon_interp(i) : k == 1 ? icon_easing(i) : k == 2 ? icon_handle_type(i)
                        : k == 3 ? icon_key_type(i) : icon_extrapolation(i);
            bad += id == ICON_NONE || !icon_has_accent(id);
            for (int j = 0; j < ns; j++) same += seen[j] == id;
            if (ns < 64) seen[ns++] = id;
        }
    }
    CHECK(bad == 0 && same == 0, "valores das keys: um ícone de dois tons cada (%d sem, %d repetidos)", bad, same);
    CHECK(icon_interp(INTERP_COUNT) == ICON_NONE && icon_key_type(-1) == ICON_NONE, "fora da faixa: nenhum");
    static const IconId reserved[] = { ICON_AN_SPACE_SWITCH, ICON_AN_TEMP_SPACE, ICON_AN_COPY_WORLD, ICON_AN_PASTE_WORLD, ICON_AN_STICKY,
                                       ICON_AN_KEYING_GROUP, ICON_AN_SMART_BAKE, ICON_AN_DRAWOVER, ICON_AN_GHOST, ICON_AN_ARC,
                                       ICON_AN_SPACING, ICON_AN_COM, ICON_AN_BALLISTIC, ICON_AN_PIE };
    bad = 0;
    for (size_t i = 0; i < sizeof reserved / sizeof reserved[0]; i++) bad += !icon_has_accent(reserved[i]);
    CHECK(bad == 0 && strcmp(icon_name(ICON_AN_PIE), "AN_PIE") == 0, "ids reservados da animação desenhados (%d sem)", bad);
    // against the modeling icons: nothing drawn alike
    const ModelingIcon* ml;
    int nm = modeling_icons(&ml), alike = 0;
    static uint8_t a[24 * 24], b[24 * 24], fa[24 * 24], fb[24 * 24];
    for (int i = 0; i < n; i++) {
        icon_rasterize2(list[i].id, 24, a, fa, 24);
        for (int j = 0; j < nm; j++) {
            icon_rasterize2(ml[j].id, 24, b, fb, 24);
            int diff = 0;
            for (int k = 0; k < 24 * 24; k++) diff += abs((int)a[k] - b[k]) > 96 || abs((int)fa[k] - fb[k]) > 96;
            if (diff < 24 * 24 * 3 / 100) {
                alike++;
                printf("  parecidos demais: %s e %s\n", icon_name(list[i].id), icon_name(ml[j].id));
            }
        }
    }
    CHECK(alike == 0, "nenhum ícone da animação parecido com um da modelagem (%d)", alike);
}

// The review sheet: every modeling icon with its name, at 16, 24 and 48 px on a dark band (and a selected button) and a
// light band, colored as the interface draws them.
static void sheet_icon(uint8_t* img, int W, int x0, int y0, IconId id, int px, uint32_t tint) {
    static uint8_t base[48 * 48], acc[48 * 48];
    icon_rasterize2(id, px, base, acc, px);
    uint32_t ac = icon_accent_color(tint);
    for (int y = 0; y < px; y++)
        for (int x = 0; x < px; x++) {
            uint8_t* d = img + ((size_t)(y0 + y) * W + x0 + x) * 4;
            for (int layer = 0; layer < 2; layer++) {
                uint32_t c = layer ? ac : tint;
                float al = (layer ? acc : base)[y * px + x] / 255.0f;
                for (int k = 0; k < 3; k++) {
                    float ink = (float)((c >> (8 * k)) & 0xff);
                    d[k] = (uint8_t)(d[k] + (ink - d[k]) * al + 0.5f);
                }
            }
        }
}

static void sheet_fill(uint8_t* img, int W, int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b) {
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            uint8_t* d = img + ((size_t)y * W + x) * 4;
            d[0] = r;
            d[1] = g;
            d[2] = b;
            d[3] = 255;
        }
}

static bool icon_list_sheet(const char* path, const ModelingIcon* list, int n) {
    const int cols = 6, cw = 196, ch = 150, band = 60;
    int rows = (n + cols - 1) / cols, W = cols * cw, H = rows * ch;
    uint8_t* img = malloc((size_t)W * H * 4);
    if (!img) return false;
    sheet_fill(img, W, 0, 0, W, H, 34, 34, 34);
    for (int i = 0; i < n; i++) {
        int cx = (i % cols) * cw, cy = (i / cols) * ch;
        sheet_fill(img, W, cx, cy, cx + cw, cy + 26, 24, 24, 24);
        sheet_fill(img, W, cx, cy + 26, cx + cw, cy + 26 + band, 48, 48, 48);           // dark theme
        sheet_fill(img, W, cx, cy + 26 + band, cx + cw, cy + 26 + 2 * band, 200, 200, 200); // light theme
        sheet_fill(img, W, cx + cw - 1, cy, cx + cw, cy + ch, 20, 20, 20);
        int x = cx + 8;
        for (int s = 0; s < 3; s++) {
            int px = s == 0 ? 16 : s == 1 ? 24 : 48;
            sheet_icon(img, W, x, cy + 26 + (band - px) / 2, list[i].id, px, 0xffe0e0e0u);
            sheet_icon(img, W, x, cy + 26 + band + (band - px) / 2, list[i].id, px, 0xff202020u);
            x += px + 10;
        }
        // a selected button (Blender's blue, white tint) at 24 px on the dark band and 16 px on the light one
        sheet_fill(img, W, x, cy + 26 + 14, x + 32, cy + 26 + 46, 0x47, 0x72, 0xb3);
        sheet_icon(img, W, x + 4, cy + 26 + 18, list[i].id, 24, 0xffffffffu);
        sheet_fill(img, W, x, cy + 26 + band + 18, x + 24, cy + 26 + band + 42, 0x47, 0x72, 0xb3);
        sheet_icon(img, W, x + 4, cy + 26 + band + 22, list[i].id, 16, 0xffffffffu);
        // the name
        int tw, th;
        float* t = seq_text_mask(list[i].label, 15.0f, 0.0f, &tw, &th);
        if (t) {
            for (int y = 0; y < th && y < 24; y++)
                for (int xx = 0; xx < tw && xx < cw - 8; xx++) {
                    uint8_t* d = img + ((size_t)(cy + 3 + y) * W + cx + 6 + xx) * 4;
                    float al = t[y * tw + xx];
                    for (int k = 0; k < 3; k++) d[k] = (uint8_t)(d[k] + (235.0f - d[k]) * al);
                }
            free(t);
        }
    }
    png_write_rgba(path, img, W, H);
    free(img);
    printf("%d ícones em %s\n", n, path);
    return true;
}

static bool test_modeling_icons_sheet(const char* path) {
    const ModelingIcon* list;
    int n = modeling_icons(&list);
    return icon_list_sheet(path, list, n);
}

static bool test_anim_icons_sheet(const char* path) {
    const ModelingIcon* list;
    int n = anim_icons(&list);
    return icon_list_sheet(path, list, n);
}
