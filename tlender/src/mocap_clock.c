// Mocap by video, MC1: the NTP-style common clock (mocap_clock.h).
#include "mocap_clock.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void mocap_clock_reset(MocapClock* c) {
    memset(c, 0, sizeof *c);
}

bool mocap_clock_add(MocapClock* c, double t0, double t1, double t2, double t3) {
    if (!(t3 >= t0) || !(t2 >= t1)) return false;
    double delay = (t3 - t0) - (t2 - t1);
    if (delay < -1e-6 || delay > 5.0) return false;
    MocapClockSample* s = &c->s[c->next];
    s->t0 = t0;
    s->t1 = t1;
    s->t2 = t2;
    s->t3 = t3;
    c->next = (c->next + 1) % MOCAP_CLOCK_SAMPLES;
    if (c->count < MOCAP_CLOCK_SAMPLES) c->count++;
    return true;
}

typedef struct Pick {
    double delay, local, offset;
} Pick;

static int by_delay(const void* a, const void* b) {
    double x = ((const Pick*)a)->delay, y = ((const Pick*)b)->delay;
    return x < y ? -1 : x > y;
}
static int by_local(const void* a, const void* b) {
    double x = ((const Pick*)a)->local, y = ((const Pick*)b)->local;
    return x < y ? -1 : x > y;
}

// The samples cut in segments of time (up to 8, at least ~40 samples each); in each, the quickest tenth (the round
// trips where the network added least, so the ways out and back were most alike) gives one point: their mean time
// and offset, and the mean delay. The offset is the mean of the points; the drift the line through them when they
// span 20 s or more. Quickest of all would bunch where the network was calm and spoil the drift.
bool mocap_clock_solve(MocapClock* c) {
    int n = c->count;
    if (n < 3) {
        c->valid = false;
        return false;
    }
    Pick* p = malloc((size_t)n * sizeof *p);
    if (!p) return false;
    for (int i = 0; i < n; i++) {
        const MocapClockSample* s = &c->s[i];
        p[i].delay = (s->t3 - s->t0) - (s->t2 - s->t1);
        p[i].local = 0.5 * (s->t0 + s->t3);
        p[i].offset = 0.5 * ((s->t1 - s->t0) + (s->t2 - s->t3));
    }
    qsort(p, (size_t)n, sizeof *p, by_local);
    int segs = n / 40;
    if (segs < 1) segs = 1;
    if (segs > 8) segs = 8;
    double pl[8], po[8], pd[8];
    int np = 0, used = 0;
    double quickest = 1e30;
    for (int g = 0; g < segs; g++) {
        int a = (int)((long long)n * g / segs), b = (int)((long long)n * (g + 1) / segs);
        int m = b - a;
        if (m <= 0) continue;
        qsort(p + a, (size_t)m, sizeof *p, by_delay);
        int q = m / 10;
        if (q < 1) q = 1;
        if (q > 8) q = 8;
        // the quickest few, without ones much slower than the quickest of the segment
        double l = 0.0, o = 0.0, d = 0.0;
        int k = 0;
        for (int i = 0; i < q; i++) {
            if (i > 0 && p[a + i].delay > p[a].delay * 2.0 + 0.002) break;
            l += p[a + i].local;
            o += p[a + i].offset;
            d += p[a + i].delay;
            k++;
        }
        if (p[a].delay < quickest) quickest = p[a].delay;
        pl[np] = l / k;
        po[np] = o / k;
        pd[np] = d / k;
        np++;
        used += k;
    }
    double ml = 0.0, mo = 0.0, md = 0.0;
    for (int i = 0; i < np; i++) {
        ml += pl[i];
        mo += po[i];
        md += pd[i];
    }
    ml /= np;
    mo /= np;
    md /= np;
    double sxx = 0.0, sxy = 0.0, lo = pl[0], hi = pl[0];
    for (int i = 0; i < np; i++) {
        double dx = pl[i] - ml;
        sxx += dx * dx;
        sxy += dx * (po[i] - mo);
        if (pl[i] < lo) lo = pl[i];
        if (pl[i] > hi) hi = pl[i];
    }
    double drift = 0.0;
    if (np >= 3 && hi - lo >= 20.0 && sxx > 0.0) {
        drift = sxy / sxx;
        if (fabs(drift) > 1e-3) drift = 0.0; // 1000 ppm: no quartz is that bad, a bad fit
    }
    double scatter = 0.0;
    for (int i = 0; i < np; i++) {
        double r = po[i] - (mo + drift * (pl[i] - ml));
        scatter += r * r;
    }
    scatter = np > 1 ? sqrt(scatter / (np - 1)) : 0.0;
    c->offset = mo;
    c->drift = drift;
    c->ref = ml;
    c->best_delay = quickest;
    // the asymmetry of a round trip is at most its delay; averaged over the points it shrinks, the scatter shows it
    c->error = 0.5 * md / sqrt((double)np) + scatter;
    c->used = used;
    c->valid = true;
    free(p);
    return true;
}

double mocap_clock_to_remote(const MocapClock* c, double local) {
    return local + c->offset + c->drift * (local - c->ref);
}

double mocap_clock_to_local(const MocapClock* c, double remote) {
    // remote = local (1 + drift) + offset - drift ref
    return (remote - c->offset + c->drift * c->ref) / (1.0 + c->drift);
}
