// 3D text (text3d.h; plan item I28): the outlines of a text in a TrueType / OpenType font as the splines of a curve.
#include "text3d.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "io_common.h"
#include "platform.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../external/cimgui/imgui/imstb_truetype.h"

void text3d_defaults(TextData* td) {
    memset(td, 0, sizeof *td);
    snprintf(td->text, sizeof td->text, "Texto");
    td->size = 1.0f;
    td->char_spacing = 1.0f;
    td->line_spacing = 1.0f;
}

const char* text3d_default_font(void) {
    static char found[TL_TEXT_FONT_LEN];
    static bool looked;
    if (looked) return found;
    looked = true;
    static const char* const k[] = { "C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/tahoma.ttf",
                                     "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/system/fonts/Roboto-Regular.ttf",
                                     "/System/Library/Fonts/Supplemental/Arial.ttf" };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        FILE* f = tl_fopen(k[i], "rb");
        if (f) {
            fclose(f);
            snprintf(found, sizeof found, "%s", k[i]);
            break;
        }
    }
    return found;
}

static unsigned char* read_file(const char* path, size_t* size) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char* d = n > 0 ? malloc((size_t)n) : NULL;
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    if (d) *size = (size_t)n;
    return d;
}

// One UTF-8 character (bad bytes come out as '?')
static unsigned utf8_next(const unsigned char** p) {
    const unsigned char* s = *p;
    unsigned c = *s++;
    if (c >= 0xF0 && s[0] && s[1] && s[2]) c = ((c & 7u) << 18) | ((s[0] & 63u) << 12) | ((s[1] & 63u) << 6) | (s[2] & 63u), s += 3;
    else if (c >= 0xE0 && s[0] && s[1]) c = ((c & 15u) << 12) | ((s[0] & 63u) << 6) | (s[1] & 63u), s += 2;
    else if (c >= 0xC0 && s[0]) c = ((c & 31u) << 6) | (s[0] & 63u), s += 1;
    else if (c >= 0x80) c = '?';
    *p = s;
    return c;
}

// A closed outline of a glyph as a cyclic Bezier spline: the font's lines get straight handles, its quadratic and
// cubic curves their own control points (a quadratic's control point at two thirds, exactly the same curve).
static bool add_contour(Curve* cu, const stbtt_vertex* v, int n, float scale, float ox, float oy) {
    if (n < 3) return true;
    CurveSpline* sp = curve_add_spline(cu, CURVE_BEZIER);
    if (!sp) return false;
    sp->cyclic = true;
    // v[0] is the start (a move); the last vertex comes back to it: that segment's end handle is the first point's
    int last = n - 1;
    bool closes = fabsf((float)(v[last].x - v[0].x)) < 0.5f && fabsf((float)(v[last].y - v[0].y)) < 0.5f;
    int count = closes ? n - 1 : n;
    for (int i = 0; i < count; i++) {
        CurvePoint* p = spline_add_point(sp);
        if (!p) return false;
        curve_point_default(p);
        p->co = v3(ox + (float)v[i].x * scale, oy + (float)v[i].y * scale, 0.0f);
        p->h1 = p->h2 = p->co;
        p->ht1 = p->ht2 = CV_HANDLE_FREE;
    }
    for (int i = 1; i < n; i++) { // the segment from point i - 1 to point i (the last one wraps to 0)
        CurvePoint* a = &sp->pts[i - 1];
        CurvePoint* b = &sp->pts[closes && i == last ? 0 : i];
        vec3 pa = a->co, pb = b->co;
        if (v[i].type == STBTT_vcurve) {
            vec3 c = v3(ox + (float)v[i].cx * scale, oy + (float)v[i].cy * scale, 0.0f);
            a->h2 = v3_add(pa, v3_scale(v3_sub(c, pa), 2.0f / 3.0f));
            b->h1 = v3_add(pb, v3_scale(v3_sub(c, pb), 2.0f / 3.0f));
        } else if (v[i].type == STBTT_vcubic) {
            a->h2 = v3(ox + (float)v[i].cx * scale, oy + (float)v[i].cy * scale, 0.0f);
            b->h1 = v3(ox + (float)v[i].cx1 * scale, oy + (float)v[i].cy1 * scale, 0.0f);
        } else {
            a->h2 = v3_add(pa, v3_scale(v3_sub(pb, pa), 1.0f / 3.0f));
            b->h1 = v3_add(pb, v3_scale(v3_sub(pa, pb), 1.0f / 3.0f));
        }
    }
    if (!closes) { // an open contour is closed by a straight segment
        CurvePoint* a = &sp->pts[count - 1];
        CurvePoint* b = &sp->pts[0];
        a->h2 = v3_add(a->co, v3_scale(v3_sub(b->co, a->co), 1.0f / 3.0f));
        b->h1 = v3_add(b->co, v3_scale(v3_sub(a->co, b->co), 1.0f / 3.0f));
    }
    return true;
}

bool text3d_rebuild(Curve* cu, char* err, size_t err_cap) {
    const TextData* td = cu->text;
    if (!td) return false;
    const char* path = td->font[0] ? td->font : text3d_default_font();
    size_t size = 0;
    unsigned char* data = path[0] ? read_file(path, &size) : NULL;
    stbtt_fontinfo font;
    if (!data || !stbtt_InitFont(&font, data, stbtt_GetFontOffsetForIndex(data, 0))) {
        free(data);
        snprintf(err, err_cap, "%s", "a fonte não pôde ser lida");
        return false;
    }
    int ascent = 0, descent = 0, gap = 0;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &gap);
    float scale = td->size * stbtt_ScaleForMappingEmToPixels(&font, 1.0f);
    float line_h = (float)(ascent - descent + gap) * scale * (td->line_spacing > 0.0f ? td->line_spacing : 1.0f);
    // the splines of a plain curve leave; the text's come in
    while (cu->spline_count) curve_remove_spline(cu, cu->spline_count - 1);
    bool ok = true;
    const unsigned char* p = (const unsigned char*)td->text;
    float y = 0.0f;
    while (ok) {
        // one line: its width first (for the alignment), then its glyphs
        const unsigned char* q = p;
        float width = 0.0f;
        unsigned prev = 0;
        while (*q && *q != '\n') {
            unsigned c = utf8_next(&q);
            if (c == '\r') continue;
            int g = stbtt_FindGlyphIndex(&font, (int)c);
            int adv = 0, lsb = 0;
            stbtt_GetGlyphHMetrics(&font, g, &adv, &lsb);
            if (prev) width += (float)stbtt_GetGlyphKernAdvance(&font, (int)prev, g) * scale;
            width += (float)adv * scale * td->char_spacing;
            prev = (unsigned)g;
        }
        float x = td->align == TEXT_ALIGN_CENTER ? -0.5f * width : td->align == TEXT_ALIGN_RIGHT ? -width : 0.0f;
        prev = 0;
        while (ok && *p && *p != '\n') {
            unsigned c = utf8_next(&p);
            if (c == '\r') continue;
            int g = stbtt_FindGlyphIndex(&font, (int)c);
            int adv = 0, lsb = 0;
            stbtt_GetGlyphHMetrics(&font, g, &adv, &lsb);
            if (prev) x += (float)stbtt_GetGlyphKernAdvance(&font, (int)prev, g) * scale;
            stbtt_vertex* v = NULL;
            int nv = stbtt_GetGlyphShape(&font, g, &v);
            for (int i = 0; ok && i < nv;) { // each contour starts at a move
                int j = i + 1;
                while (j < nv && v[j].type != STBTT_vmove) j++;
                ok = add_contour(cu, v + i, j - i, scale, x, y);
                i = j;
            }
            stbtt_FreeShape(&font, v);
            x += (float)adv * scale * td->char_spacing;
            prev = (unsigned)g;
        }
        if (!*p) break;
        p++; // the line break
        y -= line_h;
    }
    free(data);
    cu->is_3d = false;
    cu->fill = CURVE_FILL_BACK | CURVE_FILL_FRONT;
    cu->active_spline = cu->active_point = -1;
    curve_changed(cu);
    if (!ok) snprintf(err, err_cap, "%s", "sem memória");
    return ok;
}

bool text3d_set(Curve* cu, const TextData* td, char* err, size_t err_cap) {
    TextData* copy = malloc(sizeof *copy);
    if (!copy) {
        snprintf(err, err_cap, "%s", "sem memória");
        return false;
    }
    *copy = *td;
    TextData* old = cu->text;
    cu->text = copy;
    Curve backup;
    memset(&backup, 0, sizeof backup);
    bool kept = curve_copy(&backup, cu); // to put back when the font fails
    if (!text3d_rebuild(cu, err, err_cap)) {
        cu->text = old;
        free(copy);
        if (kept) {
            struct TextData* t = cu->text;
            cu->text = NULL;
            curve_free(cu);
            *cu = backup;
            free(cu->text);
            cu->text = t;
        }
        return false;
    }
    if (kept) curve_free(&backup);
    free(old);
    return true;
}

void text3d_bounds(const Curve* cu, float* width, float* height) {
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
    for (int s = 0; s < cu->spline_count; s++)
        for (int i = 0; i < cu->splines[s].count; i++) {
            vec3 c = cu->splines[s].pts[i].co;
            x0 = fminf(x0, c.x), x1 = fmaxf(x1, c.x), y0 = fminf(y0, c.y), y1 = fmaxf(y1, c.y);
        }
    *width = x1 > x0 ? x1 - x0 : 0.0f;
    *height = y1 > y0 ? y1 - y0 : 0.0f;
}

void text3d_write(FILE* f, const TextData* td) {
    int lines = 1;
    for (const char* p = td->text; *p; p++) lines += *p == '\n';
    char font[TL_TEXT_FONT_LEN + 8];
    io_path_store(td->font, font, sizeof font); // "//" inside the .tlend's folder (#160)
    fprintf(f, "ct %.9g %.9g %.9g %d\nctf %s\nctn %d\n", td->size, td->char_spacing, td->line_spacing, td->align, font, lines);
    const char* p = td->text;
    for (int i = 0; i < lines; i++) {
        const char* e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        fprintf(f, "ctl %.*s\n", (int)len, p);
        p += len + (e ? 1 : 0);
    }
}

bool text3d_read(TextData* td, const char* line, bool (*next)(void* user, char* out, size_t cap), void* user) {
    text3d_defaults(td);
    td->text[0] = '\0';
    if (sscanf(line, "ct %f %f %f %d", &td->size, &td->char_spacing, &td->line_spacing, &td->align) != 4) return false;
    if (td->align < 0 || td->align >= TEXT_ALIGN_COUNT) td->align = 0;
    char buf[TL_TEXT_LEN + 16];
    if (!next(user, buf, sizeof buf) || strncmp(buf, "ctf", 3) != 0) return false;
    io_path_load(buf[3] == ' ' ? buf + 4 : "", td->font, sizeof td->font);
    int lines = 0;
    if (!next(user, buf, sizeof buf) || sscanf(buf, "ctn %d", &lines) != 1 || lines < 1 || lines > 4096) return false;
    size_t n = 0;
    for (int i = 0; i < lines; i++) {
        if (!next(user, buf, sizeof buf) || strncmp(buf, "ctl", 3) != 0) return false;
        const char* t = buf[3] == ' ' ? buf + 4 : "";
        size_t len = strlen(t);
        if (i && n + 1 < sizeof td->text) td->text[n++] = '\n';
        if (n + len >= sizeof td->text) len = sizeof td->text - 1 - n;
        memcpy(td->text + n, t, len);
        n += len;
        td->text[n] = '\0';
    }
    return true;
}
