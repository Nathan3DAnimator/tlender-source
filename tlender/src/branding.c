#include "branding.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imageout.h"
#include "platform.h"

static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float smooth(float a, float b, float x) {
    float t = clampf((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static void put(uint8_t* p, float r, float g, float b, float a) {
    // linear to sRGB-ish (gamma 2.2), premultiplied colors written straight
    float inv = a > 1e-5f ? 1.0f / a : 0.0f;
    p[0] = (uint8_t)(clampf(powf(clampf(r * inv, 0, 1), 1.0f / 2.2f), 0, 1) * 255.0f + 0.5f);
    p[1] = (uint8_t)(clampf(powf(clampf(g * inv, 0, 1), 1.0f / 2.2f), 0, 1) * 255.0f + 0.5f);
    p[2] = (uint8_t)(clampf(powf(clampf(b * inv, 0, 1), 1.0f / 2.2f), 0, 1) * 255.0f + 0.5f);
    p[3] = (uint8_t)(clampf(a, 0, 1) * 255.0f + 0.5f);
}

// One sample of the icon at (x, y) in [-1, 1]: a rounded square in a deep blue with a lit orange sphere and a tilted
// white ring around it (premultiplied linear RGBA).
static void icon_sample(float x, float y, float out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0.0f;
    // rounded square, corner radius 0.42
    float qx = fabsf(x) - 0.58f, qy = fabsf(y) - 0.58f;
    float d = sqrtf(fmaxf(qx, 0) * fmaxf(qx, 0) + fmaxf(qy, 0) * fmaxf(qy, 0)) + fminf(fmaxf(qx, qy), 0.0f) - 0.4f;
    if (d > 0.0f) return;
    float t = (y + 1.0f) * 0.5f;
    float r = 0.010f + 0.030f * t, g = 0.016f + 0.045f * t, b = 0.060f + 0.160f * t; // navy, lighter at the bottom
    // the ring behind the sphere (back half) and in front (front half)
    float ry = (y - 0.02f) * 3.2f + x * 0.55f; // tilted ellipse
    float ring = sqrtf(x * x + ry * ry);
    float band = 1.0f - smooth(0.035f, 0.075f, fabsf(ring - 0.80f));
    bool front = (y - 0.02f) > -x * 0.17f; // the lower half of the tilted ring passes in front of the sphere
    float sr = 0.48f, sx = x, sy = y - 0.02f;
    float s2 = sx * sx + sy * sy;
    bool on_sphere = s2 < sr * sr;
    if (band > 0.0f && !front && !on_sphere) {
        r += (0.95f - r) * band;
        g += (0.80f - g) * band;
        b += (0.60f - b) * band;
    }
    if (on_sphere) {
        float nz = sqrtf(fmaxf(sr * sr - s2, 0.0f)) / sr, nx = sx / sr, ny = sy / sr;
        // light from the top left, in front
        float lx = -0.55f, ly = -0.60f, lz = 0.58f;
        float ndl = fmaxf(nx * lx + ny * ly + nz * lz, 0.0f);
        float hx = lx, hy = ly, hz = lz + 1.0f, hl = sqrtf(hx * hx + hy * hy + hz * hz);
        float spec = powf(fmaxf((nx * hx + ny * hy + nz * hz) / hl, 0.0f), 60.0f);
        float rim = powf(1.0f - nz, 3.0f) * 0.6f;
        r = 0.92f * (0.08f + 0.95f * ndl) + spec + rim * 0.25f;
        g = 0.36f * (0.08f + 0.95f * ndl) + spec + rim * 0.35f;
        b = 0.08f * (0.08f + 0.95f * ndl) + spec + rim * 0.9f;
    }
    if (band > 0.0f && front) {
        r += (1.0f - r) * band;
        g += (0.86f - g) * band;
        b += (0.68f - b) * band;
    }
    out[0] = r;
    out[1] = g;
    out[2] = b;
    out[3] = 1.0f;
}

uint8_t* branding_placeholder_icon(int size) {
    uint8_t* img = malloc((size_t)size * size * 4);
    if (!img) return NULL;
    const int ss = 4;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float acc[4] = { 0, 0, 0, 0 };
            for (int j = 0; j < ss; j++)
                for (int i = 0; i < ss; i++) {
                    float fx = ((x + (i + 0.5f) / ss) / size) * 2.0f - 1.0f;
                    float fy = ((y + (j + 0.5f) / ss) / size) * 2.0f - 1.0f;
                    float s[4];
                    icon_sample(fx, fy, s);
                    for (int c = 0; c < 4; c++) acc[c] += c < 3 ? s[c] * s[3] : s[3];
                }
            for (int c = 0; c < 4; c++) acc[c] /= (float)(ss * ss);
            put(img + ((size_t)y * size + x) * 4, acc[0], acc[1], acc[2], acc[3]);
        }
    return img;
}

// --- The splash: a little ray-traced scene (three spheres on a glossy floor under a dusk sky) -------------------------

typedef struct V3 {
    float x, y, z;
} V3;
static V3 v3(float x, float y, float z) { V3 r = { x, y, z }; return r; }
static V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 mul(V3 a, float k) { return v3(a.x * k, a.y * k, a.z * k); }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 norm(V3 a) { return mul(a, 1.0f / sqrtf(dot(a, a))); }

typedef struct Sph {
    V3 c;
    float r;
    V3 color;
    float gloss; // reflection
    float emit;
} Sph;

static const Sph k_sph[] = {
    { { -1.15f, 0.62f, 0.4f }, 0.62f, { 0.95f, 0.38f, 0.07f }, 0.18f, 0.0f },
    { { 0.25f, 0.9f, 1.35f }, 0.9f, { 0.85f, 0.86f, 0.9f }, 0.65f, 0.0f },
    { { 1.95f, 0.42f, 0.35f }, 0.42f, { 0.2f, 0.5f, 1.0f }, 0.12f, 0.0f },
    { { 1.05f, 0.16f, 2.45f }, 0.16f, { 1.0f, 0.7f, 0.3f }, 0.0f, 6.0f },
};
#define NSPH (int)(sizeof k_sph / sizeof k_sph[0])

static V3 sky(V3 d) {
    float t = clampf(d.y * 1.4f + 0.1f, 0.0f, 1.0f);
    V3 horizon = v3(0.95f, 0.38f, 0.14f), top = v3(0.01f, 0.015f, 0.07f);
    V3 c = add(mul(horizon, (1.0f - t) * (1.0f - t)), mul(top, 1.0f - (1.0f - t) * (1.0f - t)));
    V3 sun = norm(v3(-0.6f, 0.12f, -1.0f));
    float s = fmaxf(dot(d, sun), 0.0f);
    return add(c, mul(v3(1.0f, 0.6f, 0.3f), powf(s, 400.0f) * 8.0f + powf(s, 12.0f) * 0.12f));
}

static float hit_sphere(V3 o, V3 d, const Sph* s) {
    V3 oc = sub(o, s->c);
    float b = dot(oc, d), c = dot(oc, oc) - s->r * s->r, h = b * b - c;
    if (h < 0.0f) return -1.0f;
    float t = -b - sqrtf(h);
    return t > 1e-3f ? t : -1.0f;
}

static V3 trace(V3 o, V3 d, int depth) {
    float best = 1e9f;
    int hit = -1;
    for (int i = 0; i < NSPH; i++) {
        float t = hit_sphere(o, d, &k_sph[i]);
        if (t > 0.0f && t < best) best = t, hit = i;
    }
    float tp = d.y < -1e-4f ? -o.y / d.y : -1.0f; // floor y = 0
    V3 sun = norm(v3(-0.6f, 0.35f, -1.0f));
    if (tp > 0.0f && tp < best) {
        V3 p = add(o, mul(d, tp));
        float fade = expf(-0.035f * tp * tp);
        V3 base = v3(0.05f, 0.05f, 0.07f);
        // soft shadows and glows of the spheres
        float shade = 1.0f;
        V3 glow = v3(0, 0, 0);
        for (int i = 0; i < NSPH; i++) {
            V3 to = sub(k_sph[i].c, p);
            float dist = sqrtf(dot(to, to));
            float occl = k_sph[i].r / dist;
            if (k_sph[i].emit > 0.0f) glow = add(glow, mul(k_sph[i].color, k_sph[i].emit * 0.06f / (dist * dist)));
            else {
                float ds = dot(norm(to), sun);
                shade *= 1.0f - 0.85f * smooth(0.85f, 1.0f, ds + occl * 0.3f) * occl * 1.6f;
                shade *= 1.0f - 0.5f * occl * occl; // contact occlusion
            }
        }
        V3 col = add(mul(base, clampf(shade, 0.0f, 1.0f) * (0.4f + 0.6f * fade)), glow);
        if (depth < 2) {
            V3 r = v3(d.x, -d.y, d.z);
            col = add(col, mul(trace(p, r, depth + 1), 0.22f * fade + 0.03f));
        }
        return col;
    }
    if (hit < 0) return sky(d);
    const Sph* s = &k_sph[hit];
    V3 p = add(o, mul(d, best));
    V3 n = norm(sub(p, s->c));
    if (s->emit > 0.0f) return mul(s->color, s->emit);
    float ndl = fmaxf(dot(n, sun), 0.0f);
    float amb = 0.12f + 0.12f * n.y;
    V3 col = mul(s->color, ndl * 1.1f + amb);
    // the warm glow of the little light
    V3 lp = k_sph[NSPH - 1].c;
    V3 tl = sub(lp, p);
    float dl = sqrtf(dot(tl, tl));
    col = add(col, mul(v3(s->color.x * 1.0f, s->color.y * 0.75f, s->color.z * 0.35f), fmaxf(dot(n, mul(tl, 1.0f / dl)), 0.0f) * 0.9f / (dl * dl)));
    V3 r = sub(d, mul(n, 2.0f * dot(d, n)));
    float fres = s->gloss + (1.0f - s->gloss) * powf(1.0f - fmaxf(-dot(d, n), 0.0f), 5.0f) * 0.6f;
    V3 refl = depth < 3 ? trace(p, r, depth + 1) : sky(r);
    return add(mul(col, 1.0f - fres), mul(refl, fres));
}

static float aces(float x) {
    x *= 0.9f;
    return clampf((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
}

uint8_t* branding_placeholder_splash(int w, int h) {
    uint8_t* img = malloc((size_t)w * h * 4);
    if (!img) return NULL;
    V3 eye = v3(0.0f, 1.25f, 5.6f);
    V3 at = v3(0.0f, 0.75f, 0.0f);
    V3 fw = norm(sub(at, eye)), right = norm(v3(fw.z, 0.0f, -fw.x));
    right = mul(right, -1.0f);
    V3 up = v3(right.y * fw.z - right.z * fw.y, right.z * fw.x - right.x * fw.z, right.x * fw.y - right.y * fw.x);
    float fov = 0.42f;
    const int ss = 3;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            V3 acc = v3(0, 0, 0);
            for (int j = 0; j < ss; j++)
                for (int i = 0; i < ss; i++) {
                    float u = ((x + (i + 0.5f) / ss) / w * 2.0f - 1.0f) * fov * (float)w / h;
                    float v = (1.0f - (y + (j + 0.5f) / ss) / h * 2.0f) * fov;
                    V3 d = norm(add(fw, add(mul(right, u), mul(up, v))));
                    acc = add(acc, trace(eye, d, 0));
                }
            acc = mul(acc, 1.0f / (ss * ss));
            // filmic-ish curve, then a soft vignette
            float vx = (float)x / w - 0.5f, vy = (float)y / h - 0.5f;
            float vig = 1.0f - 0.55f * (vx * vx + vy * vy) * 2.0f;
            V3 c = mul(acc, vig);
            // ACES (Narkowicz): contrast and saturated highlights
            c = v3(aces(c.x), aces(c.y), aces(c.z));
            put(img + ((size_t)y * w + x) * 4, c.x, c.y, c.z, 1.0f);
        }
    return img;
}

uint8_t* branding_resample(const uint8_t* rgba, int w, int h, int nw, int nh) {
    uint8_t* out = malloc((size_t)nw * nh * 4);
    if (!out) return NULL;
    for (int y = 0; y < nh; y++) {
        float y0 = (float)y * h / nh, y1 = (float)(y + 1) * h / nh;
        for (int x = 0; x < nw; x++) {
            float x0 = (float)x * w / nw, x1 = (float)(x + 1) * w / nw;
            double acc[4] = { 0, 0, 0, 0 }, area = 0;
            for (int sy = (int)y0; sy < (int)ceilf(y1) && sy < h; sy++) {
                float wy = fminf(y1, (float)sy + 1) - fmaxf(y0, (float)sy);
                for (int sx = (int)x0; sx < (int)ceilf(x1) && sx < w; sx++) {
                    float wx = fminf(x1, (float)sx + 1) - fmaxf(x0, (float)sx);
                    const uint8_t* p = rgba + ((size_t)sy * w + sx) * 4;
                    double k = (double)wx * wy, a = p[3] / 255.0;
                    for (int c = 0; c < 3; c++) acc[c] += k * a * p[c];
                    acc[3] += k * a;
                    area += k;
                }
            }
            uint8_t* o = out + ((size_t)y * nw + x) * 4;
            for (int c = 0; c < 3; c++) o[c] = acc[3] > 1e-9 ? (uint8_t)fmin(255.0, acc[c] / acc[3] + 0.5) : 0;
            o[3] = area > 0 ? (uint8_t)fmin(255.0, acc[3] / area * 255.0 + 0.5) : 0;
        }
    }
    return out;
}

static void w16(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void w32(uint8_t* p, uint32_t v) {
    w16(p, v & 0xFFFF);
    w16(p + 2, v >> 16);
}

bool branding_write_ico(const char* path, const uint8_t* rgba, int w, int h, char* err, size_t err_cap) {
    return branding_write_ico2(path, rgba, w, h, NULL, 0, 0, 0, err, err_cap);
}

bool branding_write_ico2(const char* path, const uint8_t* rgba, int w, int h, const uint8_t* small, int sw, int sh, int small_max,
                         char* err, size_t err_cap) {
    static const int sizes[] = { 16, 20, 24, 32, 40, 48, 64, 96, 128, 256 };
    enum { N = sizeof sizes / sizeof sizes[0] };
    uint8_t* data[N] = { 0 };
    size_t len[N] = { 0 };
    bool ok = true;
    for (int i = 0; i < N && ok; i++) {
        int s = sizes[i];
        uint8_t* img = small && s <= small_max ? branding_resample(small, sw, sh, s, s) : branding_resample(rgba, w, h, s, s);
        if (!img) {
            ok = false;
            break;
        }
        if (s == 256) { // PNG inside the icon (Vista and later)
            data[i] = png_encode(img, s, s, 4, 8, 50, &len[i]);
        } else { // BITMAPINFOHEADER + BGRA bottom-up + the 1-bit AND mask (all 0: the alpha decides)
            size_t mask_row = (size_t)((s + 31) / 32) * 4;
            len[i] = 40 + (size_t)s * s * 4 + mask_row * s;
            data[i] = calloc(1, len[i]);
            if (data[i]) {
                uint8_t* b = data[i];
                w32(b, 40);
                w32(b + 4, (uint32_t)s);
                w32(b + 8, (uint32_t)s * 2); // the color and the mask
                w16(b + 12, 1);
                w16(b + 14, 32);
                w32(b + 20, (uint32_t)((size_t)s * s * 4 + mask_row * s));
                for (int y = 0; y < s; y++)
                    for (int x = 0; x < s; x++) {
                        const uint8_t* p = img + ((size_t)(s - 1 - y) * s + x) * 4;
                        uint8_t* q = b + 40 + ((size_t)y * s + x) * 4;
                        q[0] = p[2];
                        q[1] = p[1];
                        q[2] = p[0];
                        q[3] = p[3];
                    }
            }
        }
        free(img);
        if (!data[i]) ok = false;
    }
    FILE* f = ok ? tl_fopen(path, "wb") : NULL;
    if (f) {
        uint8_t hdr[6 + 16 * N];
        memset(hdr, 0, sizeof hdr);
        w16(hdr + 2, 1);
        w16(hdr + 4, N);
        uint32_t off = (uint32_t)sizeof hdr;
        for (int i = 0; i < N; i++) {
            uint8_t* e = hdr + 6 + 16 * i;
            e[0] = (uint8_t)(sizes[i] >= 256 ? 0 : sizes[i]);
            e[1] = e[0];
            w16(e + 4, 1);
            w16(e + 6, 32);
            w32(e + 8, (uint32_t)len[i]);
            w32(e + 12, off);
            off += (uint32_t)len[i];
        }
        ok = fwrite(hdr, 1, sizeof hdr, f) == sizeof hdr;
        for (int i = 0; i < N && ok; i++) ok = fwrite(data[i], 1, len[i], f) == len[i];
        if (fclose(f) != 0) ok = false;
    } else if (ok) {
        ok = false;
    }
    if (!ok && err) snprintf(err, err_cap, "não foi possível gravar %s", path);
    for (int i = 0; i < N; i++) free(data[i]);
    return ok;
}

int branding_read_ico_sizes(const char* path, int* out, int max) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return 0;
    uint8_t hdr[6];
    int n = 0;
    if (fread(hdr, 1, 6, f) == 6 && hdr[0] == 0 && hdr[1] == 0 && hdr[2] == 1 && hdr[3] == 0) {
        int count = hdr[4] | hdr[5] << 8;
        for (int i = 0; i < count && n < max; i++) {
            uint8_t e[16];
            if (fread(e, 1, 16, f) != 16) break;
            out[n++] = e[0] ? e[0] : 256;
        }
    }
    fclose(f);
    return n;
}

// --- The mark on a transparent background (the opening animation) ----------------------------------------------------

uint8_t* branding_extract_logo(const uint8_t* rgba, int w, int h, int out_size, int* bbox) {
    // The art is the colored mark (saturated blue to orange, pale in the middle of the stem) and a white name under it on
    // near black: the box of what has color (grown a little for the anti-aliased edge) is the mark; the name stays out.
    size_t n = (size_t)w * h;
    uint8_t* sat = calloc(n, 1);
    uint8_t* grow = calloc(n, 1);
    if (!sat || !grow) {
        free(sat);
        free(grow);
        return NULL;
    }
    int bg[3] = { 0, 0, 0 }; // the background: the darkest corner region inside the rounded square (its middle row)
    {
        const uint8_t* p = rgba + ((size_t)(h / 2) * w + w / 8) * 4;
        for (int c = 0; c < 3; c++) bg[c] = p[c];
    }
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t* p = rgba + ((size_t)y * w + x) * 4;
            int mx = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2]) : (p[1] > p[2] ? p[1] : p[2]);
            int mn = p[0] < p[1] ? (p[0] < p[2] ? p[0] : p[2]) : (p[1] < p[2] ? p[1] : p[2]);
            if (mx - mn > 60 && mx > 90) {
                sat[(size_t)y * w + x] = 1;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
        }
    if (x1 < 0) {
        free(sat);
        free(grow);
        return NULL;
    }
    int r = w / 160 + 2; // grown by a few pixels (the anti-aliased edge)
    for (int y = y0 - r; y <= y1 + r; y++)
        for (int x = x0 - r; x <= x1 + r; x++) {
            if (x < 0 || y < 0 || x >= w || y >= h) continue;
            bool any = false;
            for (int dy = -r; dy <= r && !any; dy++)
                for (int dx = -r; dx <= r && !any; dx++) {
                    int sx = x + dx, sy = y + dy;
                    if (sx >= 0 && sy >= 0 && sx < w && sy < h && dx * dx + dy * dy <= r * r && sat[(size_t)sy * w + sx]) any = true;
                }
            grow[(size_t)y * w + x] = any;
        }
    // A square around the mark with a margin, the color un-blended from the black background.
    int cw = x1 - x0 + 1, ch = y1 - y0 + 1, side = (cw > ch ? cw : ch) * 108 / 100;
    int cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, sx0 = cx - side / 2, sy0 = cy - side / 2;
    uint8_t* crop = calloc((size_t)side * side * 4, 1);
    if (!crop) {
        free(sat);
        free(grow);
        return NULL;
    }
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++) {
            int X = sx0 + x, Y = sy0 + y;
            if (X < 0 || Y < 0 || X >= w || Y >= h || X < x0 - r || X > x1 + r || Y < y0 - r || Y > y1 + r) continue;
            const uint8_t* p = rgba + ((size_t)Y * w + X) * 4;
            float d = 0;
            for (int c = 0; c < 3; c++) {
                float v = (float)(p[c] - bg[c]) / (float)(255 - bg[c]);
                if (v > d) d = v;
            }
            float a = d / 0.55f; // the mark's colors are bright: its darkest parts still reach ~0.6 of the scale
            if (a > 1) a = 1;
            if (a < 0.02f) continue;
            uint8_t* o = crop + ((size_t)y * side + x) * 4;
            for (int c = 0; c < 3; c++) {
                float v = ((float)p[c] - bg[c] * (1 - a)) / a;
                o[c] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5f);
            }
            o[3] = (uint8_t)(a * 255 + 0.5f);
        }
    // The edge's colors from the solid pixels next to it: un-blending the compressed art there leaves colored fringes
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++) {
            uint8_t* o = crop + ((size_t)y * side + x) * 4;
            if (o[3] == 0 || o[3] >= 235) continue;
            int acc[3] = { 0, 0, 0 }, cnt = 0;
            for (int dy = -4; dy <= 4; dy++)
                for (int dx = -4; dx <= 4; dx++) {
                    int X = x + dx, Y = y + dy;
                    if (X < 0 || Y < 0 || X >= side || Y >= side) continue;
                    const uint8_t* q = crop + ((size_t)Y * side + X) * 4;
                    if (q[3] < 235) continue;
                    for (int c = 0; c < 3; c++) acc[c] += q[c];
                    cnt++;
                }
            if (cnt)
                for (int c = 0; c < 3; c++) o[c] = (uint8_t)(acc[c] / cnt);
        }
    free(sat);
    free(grow);
    if (bbox) bbox[0] = sx0, bbox[1] = sy0, bbox[2] = side, bbox[3] = side;
    uint8_t* out = branding_resample(crop, side, side, out_size, out_size);
    free(crop);
    return out;
}
