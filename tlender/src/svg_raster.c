// The SVG subset of svg_raster.h: a strict little XML walk, paths flattened into polylines, and a rasterizer that
// takes 4x4 samples per pixel (winding test for the fills, distance to the segments for the strokes), composited in
// order. Written for this project.
#include "svg_raster.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Style {
    uint32_t fill, stroke; // 0xAARRGGBB, alpha 0 = none
    float sw, op, fop, sop;
    bool evenodd;
} Style;

typedef struct Build {
    float* pts;
    int pt_count, pt_cap;
    int* runs;
    bool* closed;
    int run_count, run_cap;
    int run_start; // the first point of the open subpath
} Build;

static bool fail(char* err, size_t cap, const char* fmt, ...) {
    if (err && cap) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, cap, fmt, ap);
        va_end(ap);
    }
    return false;
}

// --- building outlines -------------------------------------------------------------------------------------------------

static bool b_point(Build* b, float x, float y) {
    if (b->pt_count + 1 > b->pt_cap) {
        int cap = b->pt_cap ? b->pt_cap * 2 : 64;
        float* p = realloc(b->pts, (size_t)cap * 2 * sizeof *p);
        if (!p) return false;
        b->pts = p;
        b->pt_cap = cap;
    }
    b->pts[b->pt_count * 2] = x;
    b->pts[b->pt_count * 2 + 1] = y;
    b->pt_count++;
    return true;
}

// Ends the open subpath (a single point is dropped).
static bool b_end(Build* b, bool closed) {
    int n = b->pt_count - b->run_start;
    if (n < 2) {
        b->pt_count = b->run_start;
        return true;
    }
    if (b->run_count + 1 > b->run_cap) {
        int cap = b->run_cap ? b->run_cap * 2 : 8;
        int* r = realloc(b->runs, (size_t)cap * sizeof *r);
        if (!r) return false;
        b->runs = r;
        bool* c = realloc(b->closed, (size_t)cap * sizeof *c);
        if (!c) return false;
        b->closed = c;
        b->run_cap = cap;
    }
    b->runs[b->run_count] = n;
    b->closed[b->run_count] = closed;
    b->run_count++;
    b->run_start = b->pt_count;
    return true;
}

static void b_free(Build* b) {
    free(b->pts);
    free(b->runs);
    free(b->closed);
    memset(b, 0, sizeof *b);
}

static bool b_ellipse(Build* b, float cx, float cy, float rx, float ry) {
    const int n = 48;
    for (int i = 0; i < n; i++) {
        float a = (float)i / n * 6.2831853f;
        if (!b_point(b, cx + rx * cosf(a), cy + ry * sinf(a))) return false;
    }
    return b_end(b, true);
}

// A quarter of an ellipse from angle a0 (radians), 6 segments
static bool b_corner(Build* b, float cx, float cy, float rx, float ry, float a0) {
    for (int i = 0; i <= 6; i++) {
        float a = a0 + (float)i / 6 * 1.5707963f;
        if (!b_point(b, cx + rx * cosf(a), cy + ry * sinf(a))) return false;
    }
    return true;
}

static bool b_rect(Build* b, float x, float y, float w, float h, float rx, float ry) {
    if (rx > w * 0.5f) rx = w * 0.5f;
    if (ry > h * 0.5f) ry = h * 0.5f;
    if (rx <= 0 || ry <= 0) {
        bool ok = b_point(b, x, y) && b_point(b, x + w, y) && b_point(b, x + w, y + h) && b_point(b, x, y + h);
        return ok && b_end(b, true);
    }
    const float pi = 3.14159265f;
    bool ok = b_corner(b, x + w - rx, y + ry, rx, ry, -pi * 0.5f) && b_corner(b, x + w - rx, y + h - ry, rx, ry, 0) &&
              b_corner(b, x + rx, y + h - ry, rx, ry, pi * 0.5f) && b_corner(b, x + rx, y + ry, rx, ry, pi);
    return ok && b_end(b, true);
}

// --- numbers, colors, attributes -------------------------------------------------------------------------------------------

static const char* skip_sep(const char* s) {
    while (*s && (isspace((unsigned char)*s) || *s == ',')) s++;
    return s;
}

// A number at *s (SVG's: "1.5-2" is two numbers, ".5.5" too). False when there is none.
static bool read_num(const char** s, float* out) {
    const char* p = skip_sep(*s);
    const char* q = p;
    if (*q == '+' || *q == '-') q++;
    bool digits = false, dot = false;
    while (isdigit((unsigned char)*q) || (*q == '.' && !dot)) {
        if (*q == '.') dot = true;
        else digits = true;
        q++;
    }
    if (!digits) return false;
    if (*q == 'e' || *q == 'E') {
        const char* e = q + 1;
        if (*e == '+' || *e == '-') e++;
        if (isdigit((unsigned char)*e)) {
            while (isdigit((unsigned char)*e)) e++;
            q = e;
        }
    }
    char buf[64];
    size_t n = (size_t)(q - p);
    if (n >= sizeof buf) return false;
    memcpy(buf, p, n);
    buf[n] = 0;
    *out = strtof(buf, NULL);
    *s = q;
    return true;
}

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)tolower((unsigned char)c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool read_color(const char* v, uint32_t* out) {
    while (isspace((unsigned char)*v)) v++;
    if (strcmp(v, "none") == 0) return *out = 0, true;
    if (strcmp(v, "currentColor") == 0) return *out = 0xff000000u | SVG_CURRENT, true;
    if (strcmp(v, "black") == 0) return *out = 0xff000000u, true;
    if (strcmp(v, "white") == 0) return *out = 0xfffffffeu, true; // never SVG_CURRENT: white of its own
    if (v[0] != '#') return false;
    size_t n = strlen(v + 1);
    int h[6];
    for (size_t i = 0; i < n && i < 6; i++)
        if ((h[i] = hexv(v[1 + i])) < 0) return false;
    uint32_t r, g, b;
    if (n == 3) r = (uint32_t)h[0] * 17, g = (uint32_t)h[1] * 17, b = (uint32_t)h[2] * 17;
    else if (n == 6) r = (uint32_t)(h[0] * 16 + h[1]), g = (uint32_t)(h[2] * 16 + h[3]), b = (uint32_t)(h[4] * 16 + h[5]);
    else return false;
    uint32_t rgb = (r << 16) | (g << 8) | b;
    if (rgb == SVG_CURRENT) rgb = 0x00fffffe; // white of its own, not the tint
    *out = 0xff000000u | rgb;
    return true;
}

typedef struct Attr {
    char name[32];
    const char* val; // into a copy, NUL-terminated
} Attr;
#define ATTR_MAX 24

// --- the path data ---------------------------------------------------------------------------------------------------------

static bool path_data(Build* b, const char* d, char* err, size_t cap) {
    float cx = 0, cy = 0, sx = 0, sy = 0, lcx = 0, lcy = 0; // current, subpath start, last control
    char cmd = 0, last = 0;
    const char* s = d;
    for (;;) {
        s = skip_sep(s);
        if (!*s) break;
        if (isalpha((unsigned char)*s)) {
            cmd = *s++;
            if (!strchr("MmLlHhVvCcSsQqTtZz", cmd)) return fail(err, cap, "path: comando \"%c\" não suportado", cmd);
            if (cmd == 'Z' || cmd == 'z') {
                if (!b_end(b, true)) return fail(err, cap, "sem memória");
                cx = sx, cy = sy;
                b->run_start = b->pt_count;
                last = 'Z';
                continue;
            }
        } else if (!cmd) {
            return fail(err, cap, "path: começa sem comando");
        }
        bool rel = islower((unsigned char)cmd) != 0;
        char up = (char)toupper((unsigned char)cmd);
        float v[6];
        int need = up == 'M' || up == 'L' || up == 'T' ? 2 : up == 'H' || up == 'V' ? 1 : up == 'C' ? 6 : 4;
        for (int i = 0; i < need; i++)
            if (!read_num(&s, &v[i])) return fail(err, cap, "path: faltam números depois de \"%c\"", cmd);
        float ox = rel ? cx : 0, oy = rel ? cy : 0;
        if (up == 'M') {
            if (b->pt_count > b->run_start && !b_end(b, false)) return fail(err, cap, "sem memória");
            cx = v[0] + ox, cy = v[1] + oy;
            sx = cx, sy = cy;
            b_point(b, cx, cy);
            cmd = rel ? 'l' : 'L'; // the next pairs are lines
        } else if (up == 'L' || up == 'H' || up == 'V') {
            if (b->pt_count == b->run_start) b_point(b, cx, cy); // after a Z
            if (up == 'L') cx = v[0] + ox, cy = v[1] + oy;
            else if (up == 'H') cx = v[0] + (rel ? cx : 0);
            else cy = v[0] + (rel ? cy : 0);
            b_point(b, cx, cy);
        } else {
            if (b->pt_count == b->run_start) b_point(b, cx, cy);
            float x1, y1, x2, y2, x, y;
            bool cubic = up == 'C' || up == 'S';
            bool smooth_prev = (up == 'S' && strchr("CcSs", last)) || (up == 'T' && strchr("QqTt", last));
            if (up == 'C') x1 = v[0] + ox, y1 = v[1] + oy, x2 = v[2] + ox, y2 = v[3] + oy, x = v[4] + ox, y = v[5] + oy;
            else if (up == 'S') {
                x1 = smooth_prev ? 2 * cx - lcx : cx, y1 = smooth_prev ? 2 * cy - lcy : cy;
                x2 = v[0] + ox, y2 = v[1] + oy, x = v[2] + ox, y = v[3] + oy;
            } else if (up == 'Q') x1 = v[0] + ox, y1 = v[1] + oy, x = v[2] + ox, y = v[3] + oy, x2 = x1, y2 = y1;
            else {
                x1 = smooth_prev ? 2 * cx - lcx : cx, y1 = smooth_prev ? 2 * cy - lcy : cy;
                x = v[0] + ox, y = v[1] + oy, x2 = x1, y2 = y1;
            }
            const int n = 16;
            for (int i = 1; i <= n; i++) {
                float t = (float)i / n, u = 1 - t, px, py;
                if (cubic) {
                    px = u * u * u * cx + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x;
                    py = u * u * u * cy + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y;
                } else {
                    px = u * u * cx + 2 * u * t * x1 + t * t * x;
                    py = u * u * cy + 2 * u * t * y1 + t * t * y;
                }
                if (!b_point(b, px, py)) return fail(err, cap, "sem memória");
            }
            lcx = cubic ? x2 : x1, lcy = cubic ? y2 : y1;
            cx = x, cy = y;
        }
        last = cmd;
    }
    if (b->pt_count > b->run_start && !b_end(b, false)) return fail(err, cap, "sem memória");
    return true;
}

// --- the XML walk -----------------------------------------------------------------------------------------------------

static const char* attr_get(const Attr* a, int n, const char* name) {
    for (int i = 0; i < n; i++)
        if (strcmp(a[i].name, name) == 0) return a[i].val;
    return NULL;
}

static bool attr_num(const Attr* a, int n, const char* name, float def, float* out, char* err, size_t cap) {
    const char* v = attr_get(a, n, name);
    if (!v) return *out = def, true;
    const char* s = v;
    if (!read_num(&s, out)) return fail(err, cap, "\"%s\" não é um número (\"%s\")", name, v);
    s = skip_sep(s);
    if (*s && strcmp(s, "px") != 0) return fail(err, cap, "\"%s\": unidade não suportada (\"%s\")", name, v);
    return true;
}

static const char* const KNOWN_ATTRS[] = { "fill", "stroke", "stroke-width", "opacity", "fill-opacity", "stroke-opacity", "fill-rule",
                                           "stroke-linecap", "stroke-linejoin", "id", "class", "x", "y", "width", "height", "rx", "ry",
                                           "cx", "cy", "r", "x1", "y1", "x2", "y2", "points", "d", "viewBox", "xmlns", "version",
                                           "xmlns:xlink", "stroke-miterlimit" };

// The style of an element over its parent's
static bool read_style(const Attr* a, int n, Style* st, char* err, size_t cap) {
    for (int i = 0; i < n; i++) {
        bool known = false;
        for (size_t k = 0; k < sizeof KNOWN_ATTRS / sizeof KNOWN_ATTRS[0] && !known; k++) known = strcmp(a[i].name, KNOWN_ATTRS[k]) == 0;
        if (strcmp(a[i].name, "transform") == 0 || strcmp(a[i].name, "style") == 0)
            return fail(err, cap, "atributo \"%s\" não suportado", a[i].name);
        if (!known) return fail(err, cap, "atributo desconhecido \"%s\"", a[i].name);
    }
    const char* v;
    if ((v = attr_get(a, n, "fill")) && !read_color(v, &st->fill)) return fail(err, cap, "cor inválida \"%s\"", v);
    if ((v = attr_get(a, n, "stroke")) && !read_color(v, &st->stroke)) return fail(err, cap, "cor inválida \"%s\"", v);
    if (!attr_num(a, n, "stroke-width", st->sw, &st->sw, err, cap)) return false;
    float op = 1, fop = 1, sop = 1;
    if (!attr_num(a, n, "opacity", 1, &op, err, cap) || !attr_num(a, n, "fill-opacity", 1, &fop, err, cap) ||
        !attr_num(a, n, "stroke-opacity", 1, &sop, err, cap))
        return false;
    st->op *= op;
    if (attr_get(a, n, "fill-opacity")) st->fop = fop;
    if (attr_get(a, n, "stroke-opacity")) st->sop = sop;
    if ((v = attr_get(a, n, "fill-rule"))) {
        if (strcmp(v, "evenodd") == 0) st->evenodd = true;
        else if (strcmp(v, "nonzero") == 0) st->evenodd = false;
        else return fail(err, cap, "fill-rule inválido \"%s\"", v);
    }
    return true;
}

static uint32_t with_alpha(uint32_t c, float a) {
    if (!(c >> 24)) return 0;
    float al = (float)(c >> 24) / 255.0f * a;
    if (al <= 0) return 0;
    uint32_t A = (uint32_t)(al * 255.0f + 0.5f);
    if (A > 255) A = 255;
    if (!A) A = 1;
    return (A << 24) | (c & 0xffffffu);
}

static bool add_shape(SvgImage* img, Build* b, const Style* st, char* err, size_t cap) {
    if (b->pt_count > b->run_start && !b_end(b, false)) return fail(err, cap, "sem memória");
    uint32_t fill = with_alpha(st->fill, st->op * st->fop), stroke = st->sw > 0 ? with_alpha(st->stroke, st->op * st->sop) : 0;
    if (!b->run_count || (!fill && !stroke)) {
        b_free(b);
        return true;
    }
    SvgShape* arr = realloc(img->shapes, (size_t)(img->count + 1) * sizeof *arr);
    if (!arr) return fail(err, cap, "sem memória");
    img->shapes = arr;
    SvgShape* sh = &arr[img->count++];
    memset(sh, 0, sizeof *sh);
    sh->pts = b->pts;
    sh->runs = b->runs;
    sh->closed = b->closed;
    sh->run_count = b->run_count;
    sh->pt_count = b->pt_count;
    sh->fill = fill;
    sh->stroke = stroke;
    sh->stroke_w = st->sw;
    sh->evenodd = st->evenodd;
    float pad = stroke ? st->sw * 0.5f + 0.01f : 0.01f;
    sh->minx = sh->miny = 1e30f;
    sh->maxx = sh->maxy = -1e30f;
    for (int i = 0; i < b->pt_count; i++) {
        float x = b->pts[i * 2], y = b->pts[i * 2 + 1];
        if (x - pad < sh->minx) sh->minx = x - pad;
        if (y - pad < sh->miny) sh->miny = y - pad;
        if (x + pad > sh->maxx) sh->maxx = x + pad;
        if (y + pad > sh->maxy) sh->maxy = y + pad;
    }
    if ((fill && (fill & 0xffffffu) != SVG_CURRENT) || (stroke && (stroke & 0xffffffu) != SVG_CURRENT)) img->uses_color = true;
    memset(b, 0, sizeof *b); // the shape owns the arrays now
    return true;
}

static bool element(SvgImage* img, const char* name, const Attr* a, int n, const Style* st, char* err, size_t cap) {
    Build b = { 0 };
    bool ok = true;
    float x = 0, y = 0, w = 0, h = 0, rx = 0, ry = 0, cx = 0, cy = 0, r = 0, x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    if (strcmp(name, "path") == 0) {
        const char* d = attr_get(a, n, "d");
        if (!d) return fail(err, cap, "path sem \"d\"");
        ok = path_data(&b, d, err, cap);
    } else if (strcmp(name, "rect") == 0) {
        ok = attr_num(a, n, "x", 0, &x, err, cap) && attr_num(a, n, "y", 0, &y, err, cap) && attr_num(a, n, "width", 0, &w, err, cap) &&
             attr_num(a, n, "height", 0, &h, err, cap) && attr_num(a, n, "rx", -1, &rx, err, cap) && attr_num(a, n, "ry", -1, &ry, err, cap);
        if (ok) {
            if (rx < 0) rx = ry < 0 ? 0 : ry;
            if (ry < 0) ry = rx;
            if (w > 0 && h > 0) ok = b_rect(&b, x, y, w, h, rx, ry);
        }
    } else if (strcmp(name, "circle") == 0) {
        ok = attr_num(a, n, "cx", 0, &cx, err, cap) && attr_num(a, n, "cy", 0, &cy, err, cap) && attr_num(a, n, "r", 0, &r, err, cap);
        if (ok && r > 0) ok = b_ellipse(&b, cx, cy, r, r);
    } else if (strcmp(name, "ellipse") == 0) {
        ok = attr_num(a, n, "cx", 0, &cx, err, cap) && attr_num(a, n, "cy", 0, &cy, err, cap) && attr_num(a, n, "rx", 0, &rx, err, cap) &&
             attr_num(a, n, "ry", 0, &ry, err, cap);
        if (ok && rx > 0 && ry > 0) ok = b_ellipse(&b, cx, cy, rx, ry);
    } else if (strcmp(name, "line") == 0) {
        ok = attr_num(a, n, "x1", 0, &x1, err, cap) && attr_num(a, n, "y1", 0, &y1, err, cap) && attr_num(a, n, "x2", 0, &x2, err, cap) &&
             attr_num(a, n, "y2", 0, &y2, err, cap);
        if (ok) ok = b_point(&b, x1, y1) && b_point(&b, x2, y2) && b_end(&b, false);
        if (ok) { // a line never fills
            Style s2 = *st;
            s2.fill = 0;
            ok = add_shape(img, &b, &s2, err, cap);
            b_free(&b);
            return ok;
        }
    } else if (strcmp(name, "polyline") == 0 || strcmp(name, "polygon") == 0) {
        const char* p = attr_get(a, n, "points");
        if (!p) return fail(err, cap, "%s sem \"points\"", name);
        float px, py;
        while (ok && read_num(&p, &px)) {
            if (!read_num(&p, &py)) return b_free(&b), fail(err, cap, "%s: \"points\" ímpar", name);
            ok = b_point(&b, px, py);
        }
        if (*skip_sep(p)) return b_free(&b), fail(err, cap, "%s: \"points\" não lê", name);
        if (ok) ok = b_end(&b, name[4] == 'g');
    } else {
        return fail(err, cap, "elemento <%s> não suportado", name);
    }
    if (ok) ok = add_shape(img, &b, st, err, cap);
    b_free(&b);
    return ok;
}

void svg_free(SvgImage* img) {
    for (int i = 0; i < img->count; i++) {
        free(img->shapes[i].pts);
        free(img->shapes[i].runs);
        free(img->shapes[i].closed);
    }
    free(img->shapes);
    memset(img, 0, sizeof *img);
}

bool svg_parse(const char* text, size_t len, SvgImage* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    char* buf = malloc(len + 1);
    if (!buf) return fail(err, cap, "sem memória");
    memcpy(buf, text, len);
    buf[len] = 0;
    Style stack[16];
    int depth = 0; // inside <svg> = 1, each <g> + 1
    stack[0] = (Style){ .fill = 0xff000000u, .stroke = 0, .sw = 1, .op = 1, .fop = 1, .sop = 1, .evenodd = false };
    bool ok = true, seen_svg = false, closed_svg = false;
    int skip_depth = 0; // inside <title> / <desc>
    char* s = buf;
    while (ok && *s) {
        if (*s != '<') {
            s++;
            continue;
        }
        if (strncmp(s, "<!--", 4) == 0) {
            char* e = strstr(s + 4, "-->");
            if (!e) {
                ok = fail(err, cap, "comentário sem fim");
                break;
            }
            s = e + 3;
            continue;
        }
        if (s[1] == '?' || s[1] == '!') {
            char* e = strchr(s, '>');
            if (!e) {
                ok = fail(err, cap, "marcação sem fim");
                break;
            }
            s = e + 1;
            continue;
        }
        bool closing = s[1] == '/';
        char* p = s + (closing ? 2 : 1);
        char name[32];
        int k = 0;
        while ((isalnum((unsigned char)*p) || *p == ':' || *p == '-' || *p == '_') && k < 31) name[k++] = *p++;
        name[k] = 0;
        // the attributes
        Attr attrs[ATTR_MAX];
        int na = 0;
        bool self = false;
        for (;;) {
            while (isspace((unsigned char)*p)) p++;
            if (*p == '/' && p[1] == '>') {
                self = true;
                p += 2;
                break;
            }
            if (*p == '>') {
                p++;
                break;
            }
            if (!*p) {
                ok = fail(err, cap, "<%s> sem fim", name);
                break;
            }
            char an[32];
            int ak = 0;
            while ((isalnum((unsigned char)*p) || *p == ':' || *p == '-' || *p == '_') && ak < 31) an[ak++] = *p++;
            an[ak] = 0;
            while (isspace((unsigned char)*p)) p++;
            if (!ak || *p != '=') {
                ok = fail(err, cap, "<%s>: atributo mal escrito", name);
                break;
            }
            p++;
            while (isspace((unsigned char)*p)) p++;
            char q = *p;
            if (q != '"' && q != '\'') {
                ok = fail(err, cap, "<%s>: valor sem aspas", name);
                break;
            }
            char* v = ++p;
            while (*p && *p != q) p++;
            if (!*p) {
                ok = fail(err, cap, "<%s>: aspas sem fim", name);
                break;
            }
            *p++ = 0;
            if (na >= ATTR_MAX) {
                ok = fail(err, cap, "<%s>: atributos demais", name);
                break;
            }
            snprintf(attrs[na].name, sizeof attrs[na].name, "%s", an);
            attrs[na].val = v;
            na++;
        }
        if (!ok) break;
        s = p;
        if (strcmp(name, "title") == 0 || strcmp(name, "desc") == 0 || strcmp(name, "metadata") == 0) {
            if (!self) skip_depth += closing ? -1 : 1;
            continue;
        }
        if (skip_depth) continue;
        if (closing) {
            if (strcmp(name, "g") == 0) {
                if (depth <= 1) ok = fail(err, cap, "</g> sobrando");
                else depth--;
            } else if (strcmp(name, "svg") == 0) {
                if (depth != 1) ok = fail(err, cap, "</svg> fora do lugar");
                depth = 0;
                closed_svg = true;
            }
            continue;
        }
        if (strcmp(name, "svg") == 0) {
            if (seen_svg) {
                ok = fail(err, cap, "<svg> dentro de <svg>");
                break;
            }
            seen_svg = true;
            const char* vb = attr_get(attrs, na, "viewBox");
            float w = 0, h = 0;
            if (vb) {
                const char* q = vb;
                if (!read_num(&q, &out->vx) || !read_num(&q, &out->vy) || !read_num(&q, &out->vw) || !read_num(&q, &out->vh)) {
                    ok = fail(err, cap, "viewBox inválido");
                    break;
                }
            } else if (attr_num(attrs, na, "width", 0, &w, err, cap) && attr_num(attrs, na, "height", 0, &h, err, cap)) {
                out->vw = w, out->vh = h;
            } else {
                ok = false;
                break;
            }
            if (out->vw <= 0 || out->vh <= 0) {
                ok = fail(err, cap, "o desenho precisa de viewBox ou de width e height");
                break;
            }
            Style st = stack[0];
            if (!read_style(attrs, na, &st, err, cap)) {
                ok = false;
                break;
            }
            stack[1] = st;
            depth = self ? 0 : 1;
            continue;
        }
        if (!depth) {
            ok = fail(err, cap, "<%s> fora de <svg>", name);
            break;
        }
        Style st = stack[depth];
        if (!read_style(attrs, na, &st, err, cap)) {
            ok = false;
            break;
        }
        if (strcmp(name, "g") == 0) {
            if (self) continue;
            if (depth + 1 >= (int)(sizeof stack / sizeof stack[0])) {
                ok = fail(err, cap, "grupos fundos demais");
                break;
            }
            stack[++depth] = st;
            continue;
        }
        ok = element(out, name, attrs, na, &st, err, cap);
        if (ok && !self) { // <path ...></path>: the closing tag is ignored
            char close[40];
            snprintf(close, sizeof close, "</%s", name);
            char* e = strstr(s, close);
            if (e) s = e;
        }
    }
    free(buf);
    if (ok && (!seen_svg || !closed_svg)) ok = fail(err, cap, seen_svg ? "<svg> sem </svg>" : "sem <svg>");
    if (ok && !out->count) ok = fail(err, cap, "o desenho está vazio");
    if (!ok) svg_free(out);
    return ok;
}

// --- rasterizing ---------------------------------------------------------------------------------------------------------

static bool inside(const SvgShape* sh, float x, float y) {
    int wind = 0;
    const float* p = sh->pts;
    for (int r = 0; r < sh->run_count; r++) {
        int n = sh->runs[r];
        for (int i = 0; i < n; i++) {
            float x0 = p[i * 2], y0 = p[i * 2 + 1];
            float x1 = p[((i + 1) % n) * 2], y1 = p[((i + 1) % n) * 2 + 1];
            if ((y0 <= y) != (y1 <= y)) {
                float t = (y - y0) / (y1 - y0);
                if (x < x0 + t * (x1 - x0)) wind += y1 > y0 ? 1 : -1;
            }
        }
        p += n * 2;
    }
    return sh->evenodd ? (wind & 1) != 0 : wind != 0;
}

static bool on_stroke(const SvgShape* sh, float x, float y) {
    float lim = sh->stroke_w * 0.5f;
    lim *= lim;
    const float* p = sh->pts;
    for (int r = 0; r < sh->run_count; r++) {
        int n = sh->runs[r], segs = sh->closed[r] ? n : n - 1;
        for (int i = 0; i < segs; i++) {
            float ax = p[i * 2], ay = p[i * 2 + 1], bx = p[((i + 1) % n) * 2], by = p[((i + 1) % n) * 2 + 1];
            float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
            float t = l2 > 0 ? ((x - ax) * dx + (y - ay) * dy) / l2 : 0;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            float ex = ax + t * dx - x, ey = ay + t * dy - y;
            if (ex * ex + ey * ey <= lim) return true;
        }
        p += n * 2;
    }
    return false;
}

static void over(float* acc, uint32_t c) {
    float a = (float)(c >> 24) / 255.0f;
    uint32_t rgb = c & 0xffffffu;
    if (rgb == SVG_CURRENT) rgb = 0xffffff;
    float r = (float)((rgb >> 16) & 255) / 255.0f, g = (float)((rgb >> 8) & 255) / 255.0f, b = (float)(rgb & 255) / 255.0f;
    acc[0] = r * a + acc[0] * (1 - a);
    acc[1] = g * a + acc[1] * (1 - a);
    acc[2] = b * a + acc[2] * (1 - a);
    acc[3] = a + acc[3] * (1 - a);
}

int svg_rasterize(const SvgImage* img, int size, uint8_t* rgba, int stride) {
    if (!img || !img->count || size <= 0) return 0;
    float big = img->vw > img->vh ? img->vw : img->vh;
    float k = big / (float)size; // view units per pixel
    float ox = img->vx - (big - img->vw) * 0.5f, oy = img->vy - (big - img->vh) * 0.5f;
    const int ss = 4;
    int filled = 0;
    for (int py = 0; py < size; py++) {
        for (int px = 0; px < size; px++) {
            float sum[4] = { 0, 0, 0, 0 }; // premultiplied
            for (int sy = 0; sy < ss; sy++)
                for (int sx = 0; sx < ss; sx++) {
                    float x = ox + ((float)px + ((float)sx + 0.5f) / ss) * k, y = oy + ((float)py + ((float)sy + 0.5f) / ss) * k;
                    float acc[4] = { 0, 0, 0, 0 };
                    for (int i = 0; i < img->count; i++) {
                        const SvgShape* sh = &img->shapes[i];
                        if (x < sh->minx || x > sh->maxx || y < sh->miny || y > sh->maxy) continue;
                        if (sh->fill && inside(sh, x, y)) over(acc, sh->fill);
                        if (sh->stroke && on_stroke(sh, x, y)) over(acc, sh->stroke);
                    }
                    for (int c = 0; c < 4; c++) sum[c] += acc[c];
                }
            float a = sum[3] / (ss * ss);
            uint8_t* d = rgba + (size_t)py * stride + (size_t)px * 4;
            if (a <= 0) {
                d[0] = d[1] = d[2] = 255;
                d[3] = 0;
                continue;
            }
            for (int c = 0; c < 3; c++) {
                float v = sum[c] / sum[3] * 255.0f + 0.5f;
                d[c] = (uint8_t)(v > 255 ? 255 : v);
            }
            int av = (int)(a * 255.0f + 0.5f);
            d[3] = (uint8_t)(av > 255 ? 255 : av);
            if (d[3]) filled++;
        }
    }
    return filled;
}
