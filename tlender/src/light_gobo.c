// Generated gobos (light.h): patterns the image cache makes from a key, like the generated images ("gobo:<pattern>:
// <count>:<softness>"), so a light can use one without a file and the render reads it as any image.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "image.h"
#include "light.h"

#define GOBO_SIZE 256

static const char* const k_names[GOBO_PATTERN_COUNT] = {
    N_("Janela"), N_("Persiana"), N_("Folhas"), N_("Pontos"), N_("Anel"), N_("Softbox"), N_("Listras"),
};

const char* lighting_gobo_pattern_name(int pattern) {
    return pattern >= 0 && pattern < GOBO_PATTERN_COUNT ? k_names[pattern] : "";
}

void lighting_gobo_key(char* out, size_t cap, int pattern, int count, float softness) {
    snprintf(out, cap, "gobo:%d:%d:%.3f", pattern, count, softness);
}

bool lighting_gobo_is_key(const char* path) { return path && strncmp(path, "gobo:", 5) == 0; }

static float smooth01(float e0, float e1, float x) {
    if (e1 <= e0) return x < e0 ? 0.0f : 1.0f;
    float t = (x - e0) / (e1 - e0);
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    return t * t * (3.0f - 2.0f * t);
}

static uint32_t hash2(int x, int y, uint32_t seed) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

// Value noise on a lattice of `period` cells that wraps (the gobo tiles).
static float vnoise(float x, float y, int period, uint32_t seed) {
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    float v[4];
    for (int k = 0; k < 4; k++) {
        int cx = ((xi + (k & 1)) % period + period) % period, cy = ((yi + (k >> 1)) % period + period) % period;
        v[k] = (float)(hash2(cx, cy, seed) & 0xFFFF) / 65535.0f;
    }
    return (v[0] * (1 - fx) + v[1] * fx) * (1 - fy) + (v[2] * (1 - fx) + v[3] * fx) * fy;
}

// Light passing at (u, v) in 0..1 (1 = through).
static float pattern(int p, int count, float soft, float u, float v) {
    float e = 0.004f + 0.15f * soft; // edge width
    int n = count > 0 ? count : 1;
    switch (p) {
    case GOBO_WINDOW: { // n x n panes inside a frame; bars 6% of a pane
        float m = 0.06f;
        if (u < m || v < m || u > 1.0f - m || v > 1.0f - m) {
            float d = fminf(fminf(u, v), fminf(1.0f - u, 1.0f - v));
            return smooth01(m - e, m + e, d);
        }
        float cu = (u - m) / (1.0f - 2.0f * m) * n, cv = (v - m) / (1.0f - 2.0f * m) * n;
        float du = fabsf(cu - roundf(cu)) / n, dv = fabsf(cv - roundf(cv)) / n; // distance to the bars (in 0..1)
        float bar = 0.018f;
        return smooth01(bar - e * 0.5f, bar + e * 0.5f, du) * smooth01(bar - e * 0.5f, bar + e * 0.5f, dv);
    }
    case GOBO_BLINDS: { // n slats: 60% open
        float s = v * n;
        float f = s - floorf(s);
        float d = fabsf(f - 0.5f);
        return 1.0f - smooth01(0.3f - e * n, 0.3f + e * n, d);
    }
    case GOBO_LEAVES: { // fbm thresholded: light through foliage
        float sum = 0.0f, amp = 0.5f, w = 0.0f;
        int per = n * 2 + 2;
        for (int o = 0; o < 4; o++) {
            sum += amp * vnoise(u * per, v * per, per, 17u + (uint32_t)o);
            w += amp;
            amp *= 0.5f;
            per *= 2;
        }
        sum /= w;
        return smooth01(0.52f - e, 0.52f + e, sum);
    }
    case GOBO_DOTS: { // n x n round holes
        float cu = u * n - floorf(u * n) - 0.5f, cv = v * n - floorf(v * n) - 0.5f;
        float r = sqrtf(cu * cu + cv * cv);
        return 1.0f - smooth01(0.32f - e * n, 0.32f + e * n, r);
    }
    case GOBO_RING: { // an annulus: outer 0.5, inner 0.5 - 0.25 / n
        float x = u - 0.5f, y = v - 0.5f, r = sqrtf(x * x + y * y);
        float inner = 0.5f - 0.25f / (float)n;
        return smooth01(inner - e, inner + e, r) * (1.0f - smooth01(0.5f - e - 0.01f, 0.5f - 0.002f, r));
    }
    case GOBO_SOFTBOX: { // a diffuser: bright center, falling to 60% at the edge; a faint grid of n cells
        float x = u - 0.5f, y = v - 0.5f, r = fmaxf(fabsf(x), fabsf(y)) * 2.0f;
        float base = 1.0f - 0.4f * smooth01(0.2f, 1.0f, r);
        float cu = fabsf(u * n - roundf(u * n)), cv = fabsf(v * n - roundf(v * n));
        float grid = 1.0f - 0.15f * (1.0f - smooth01(0.0f, 0.06f + e, fminf(cu, cv)));
        return base * grid;
    }
    case GOBO_STRIPES: {
        float s = u * n;
        float f = s - floorf(s);
        return 1.0f - smooth01(0.25f - e * n, 0.25f + e * n, fabsf(f - 0.5f));
    }
    default: return 1.0f;
    }
}

bool lighting_gobo_pixels(const char* key, int* w, int* h, uint8_t** rgba) {
    int p = 0, count = 0;
    float soft = 0.0f;
    if (!lighting_gobo_is_key(key) || sscanf(key + 5, "%d:%d:%f", &p, &count, &soft) != 3 || p < 0 || p >= GOBO_PATTERN_COUNT)
        return false;
    uint8_t* px = malloc((size_t)GOBO_SIZE * GOBO_SIZE * 4);
    if (!px) return false;
    for (int y = 0; y < GOBO_SIZE; y++)
        for (int x = 0; x < GOBO_SIZE; x++) {
            float u = (x + 0.5f) / GOBO_SIZE, v = (y + 0.5f) / GOBO_SIZE;
            float t = pattern(p, count, soft, u, v);
            t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
            uint8_t c = (uint8_t)lroundf(t * 255.0f);
            uint8_t* q = px + ((size_t)(GOBO_SIZE - 1 - y) * GOBO_SIZE + x) * 4; // top row first in the buffer
            q[0] = q[1] = q[2] = c;
            q[3] = 255;
        }
    *w = *h = GOBO_SIZE;
    *rgba = px;
    return true;
}

static uint8_t* gobo_provider(const char* key, int* width, int* height, char* err, size_t err_cap) {
    uint8_t* px = NULL;
    if (!lighting_gobo_pixels(key, width, height, &px)) {
        if (err && err_cap) snprintf(err, err_cap, "%s", N_("Gobo inválido."));
        return NULL;
    }
    return px;
}

void lighting_gobo_register(void) {
    static bool done;
    if (done) return;
    done = true;
    image_set_key_provider("gobo:", gobo_provider);
}
