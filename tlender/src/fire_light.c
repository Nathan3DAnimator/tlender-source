// S11: the emission samples of a volume clustered into a few lights (fire_light.h).
#include "fire_light.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static float lum3(vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

int fire_lights_cluster(const vec3* pos, const vec3* rgb, int n, int k, float min_radius, int object, FireLight* out) {
    if (k > FIRE_LIGHT_MAX) k = FIRE_LIGHT_MAX;
    if (n <= 0 || k <= 0) return 0;
    float* w = malloc(sizeof(float) * (size_t)n);
    int* own = malloc(sizeof(int) * (size_t)n);
    if (!w || !own) {
        free(w), free(own);
        return 0;
    }
    double total = 0.0;
    int brightest = 0;
    for (int i = 0; i < n; i++) {
        w[i] = fmaxf(lum3(rgb[i]), 0.0f);
        total += w[i];
        if (w[i] > w[brightest]) brightest = i;
    }
    if (!(total > 0.0)) {
        free(w), free(own);
        return 0;
    }
    // seeds: the brightest sample, then the sample with the most weight x squared distance to the nearest seed
    vec3 c[FIRE_LIGHT_MAX];
    int nc = 1;
    c[0] = pos[brightest];
    while (nc < k) {
        int best = -1;
        float score = 0.0f;
        for (int i = 0; i < n; i++) {
            if (!(w[i] > 0.0f)) continue;
            float d2 = 1e30f;
            for (int q = 0; q < nc; q++) {
                vec3 d = v3_sub(pos[i], c[q]);
                d2 = fminf(d2, v3_dot(d, d));
            }
            float sc = w[i] * d2;
            if (sc > score) score = sc, best = i;
        }
        if (best < 0) break; // every lit sample sits on a seed
        c[nc++] = pos[best];
    }
    for (int it = 0; it < 12; it++) {
        double sx[FIRE_LIGHT_MAX] = { 0 }, sy[FIRE_LIGHT_MAX] = { 0 }, sz[FIRE_LIGHT_MAX] = { 0 }, sw[FIRE_LIGHT_MAX] = { 0 };
        bool moved = false;
        for (int i = 0; i < n; i++) {
            if (!(w[i] > 0.0f)) {
                own[i] = -1;
                continue;
            }
            int b = 0;
            float bd = 1e30f;
            for (int q = 0; q < nc; q++) {
                vec3 d = v3_sub(pos[i], c[q]);
                float d2 = v3_dot(d, d);
                if (d2 < bd) bd = d2, b = q;
            }
            if (it == 0 || own[i] != b) moved = true;
            own[i] = b;
            sx[b] += (double)w[i] * pos[i].x, sy[b] += (double)w[i] * pos[i].y, sz[b] += (double)w[i] * pos[i].z, sw[b] += w[i];
        }
        for (int q = 0; q < nc; q++)
            if (sw[q] > 0.0) c[q] = v3((float)(sx[q] / sw[q]), (float)(sy[q] / sw[q]), (float)(sz[q] / sw[q]));
        if (!moved) break;
    }
    int made = 0;
    for (int q = 0; q < nc; q++) {
        double r2 = 0.0, sw = 0.0;
        vec3 sum = v3(0, 0, 0);
        for (int i = 0; i < n; i++) {
            if (own[i] != q) continue;
            vec3 d = v3_sub(pos[i], c[q]);
            r2 += (double)w[i] * v3_dot(d, d);
            sw += w[i];
            sum = v3_add(sum, rgb[i]);
        }
        if (!(sw > 0.0)) continue;
        FireLight* l = &out[made++];
        l->pos = c[q];
        l->radius = fmaxf((float)sqrt(r2 / sw), min_radius);
        l->intensity = sum;
        l->object = object;
    }
    free(w), free(own);
    return made;
}
