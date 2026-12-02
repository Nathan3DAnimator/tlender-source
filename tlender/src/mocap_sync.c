// Mocap by video, MC2: the sources' clocks put together (sound, brightness edges, 2D movement, manual marks).
// See mocap_sync.h for the methods; the numbers that matter:
//   - sound at 16 kHz mono; onset envelope at 100 Hz (STFT 512, hop 160); coarse windows of 10 s; fine GCC-PHAT
//     windows of 2 s with +-100 ms of search, two passes, a line through them (offset + drift);
//   - brightness edges with a robust threshold (8 MADs of the frame-to-frame change, at least 2.5 % of white);
//   - movement: velocities over ~0.1 s; a 100 Hz grid (coarse, windows of 12 s), fine windows of 8 s every 1.5 s
//     sampled every 5 ms, lags every 4 ms refined by a parabola.
#include "mocap_sync.h"
#include "audio.h"
#include "platform.h"
#include "video_in.h"
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SND_RATE 16000
#define STFT_N 512
#define STFT_HOP 160
#define ENV_RATE ((double)SND_RATE / STFT_HOP) // 100 Hz
#define SPEC_N 4096                           // the long-term spectrum (the steady tones)
#define SPEC_BINS (SPEC_N / 2 + 1)
#define MOT_RATE 100.0
#define MOT_MAX_CH 48
#define FINE_HALF 1.0     // seconds each side of a fine sound window
#define FINE_MARGIN 0.1   // seconds of search each side
#define PI_D 3.14159265358979323846

static double now_ms(void) { return tl_time_seconds() * 1000.0; }

const char* mocap_sync_method_id(int m) {
    static const char* ids[] = { "none", "clock", "audio", "image", "motion", "manual" };
    return m >= 0 && m < MOCAP_SYNC_METHOD_COUNT ? ids[m] : "none";
}

void mocap_sync_default_options(MocapSyncOptions* o) {
    memset(o, 0, sizeof *o);
    o->reference = -1;
    o->max_drift = 0.005;
    o->max_offset = 0;
    o->fit_drift = true;
    o->band_lo = 250, o->band_hi = 4000;
    o->notch_tones = true;
    o->methods = (1u << MOCAP_SYNC_AUDIO) | (1u << MOCAP_SYNC_IMAGE) | (1u << MOCAP_SYNC_MOTION);
    o->min_confidence = 0.15f;
    o->exposure = 1.0f;
}

double mocap_sync_frame_time(const MocapSource* s, int k) {
    if (s->frame_time && k >= 0 && k < s->frame_count) return s->frame_time[k];
    double fps = s->fps_nominal > 0 ? s->fps_nominal : 30.0;
    return k / fps;
}

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}
static int cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

// The median frame interval of a source (1/30 s when it says nothing).
static double frame_interval(const MocapSource* s) {
    if (!s) return 1.0 / 30;
    if (s->frame_time && s->frame_count >= 3) {
        int n = s->frame_count - 1;
        double* d = malloc(sizeof(double) * n);
        if (d) {
            for (int k = 0; k < n; k++) d[k] = s->frame_time[k + 1] - s->frame_time[k];
            qsort(d, n, sizeof *d, cmp_double);
            double m = d[n / 2];
            free(d);
            if (m > 0) return m;
        }
    }
    return s->fps_nominal > 0 ? 1.0 / s->fps_nominal : 1.0 / 30;
}

// --- FFT (radix 2, in place, split real / imaginary) ----------------------------------------------------------------
typedef struct Fft {
    int n;
    float *cs, *sn; // n/2 twiddles
} Fft;

static int next_pow2(int64_t n) {
    int64_t p = 1;
    while (p < n) p <<= 1;
    return (int)p;
}

static bool fft_init(Fft* f, int n) {
    if (f->n == n) return true;
    free(f->cs), free(f->sn);
    f->n = n;
    f->cs = malloc(sizeof(float) * (n / 2 + 1));
    f->sn = malloc(sizeof(float) * (n / 2 + 1));
    if (!f->cs || !f->sn) return false;
    for (int k = 0; k <= n / 2; k++) {
        double a = 2 * PI_D * k / n;
        f->cs[k] = (float)cos(a), f->sn[k] = (float)sin(a);
    }
    return true;
}
static void fft_free(Fft* f) {
    free(f->cs), free(f->sn);
    memset(f, 0, sizeof *f);
}

static void fft_run(const Fft* f, float* re, float* im, bool inverse) {
    int n = f->n;
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        int half = len >> 1, step = n / len;
        for (int i = 0; i < n; i += len)
            for (int k = 0; k < half; k++) {
                float wr = f->cs[k * step], wi = inverse ? f->sn[k * step] : -f->sn[k * step];
                int a = i + k, b = a + half;
                float xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
                re[b] = re[a] - xr, im[b] = im[a] - xi;
                re[a] += xr, im[a] += xi;
            }
    }
    if (inverse) {
        float s = 1.0f / n;
        for (int i = 0; i < n; i++) re[i] *= s, im[i] *= s;
    }
}

// --- Correspondences and the robust line ----------------------------------------------------------------------------
typedef struct Corr {
    double ts, tr; // the same instant on the source's and on the reference's clock
    float w;       // its weight (> 0)
    int g;         // group: one correspondence per group counts (a window, an event)
} Corr;

typedef struct Line {
    bool ok;
    double a, b;    // tr = a + b * ts
    int inliers;
    double rms;     // seconds
    double span;    // ts span of the inliers
    double score, score2; // the best hypothesis and the best one that disagrees with it (an ambiguity)
    double wmean;   // mean weight of the inliers
} Line;

typedef struct Hyp {
    double a, b, score;
} Hyp;

static uint32_t rng_next(uint32_t* s) {
    uint32_t x = *s;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return *s = x ? x : 0x9e3779b9u;
}

// Score of a hypothesis: per group the best correspondence within tol (MSAC weight).
static double line_score(const Corr* c, int n, int groups, double a, double b, double tol, double* best_g) {
    for (int g = 0; g < groups; g++) best_g[g] = 0;
    for (int i = 0; i < n; i++) {
        double r = fabs(c[i].tr - (a + b * c[i].ts));
        if (r > tol) continue;
        double s = c[i].w * (1 - (r / tol) * (r / tol));
        if (s > best_g[c[i].g]) best_g[c[i].g] = s;
    }
    double s = 0;
    for (int g = 0; g < groups; g++) s += best_g[g];
    return s;
}

// The inliers of (a, b): the closest correspondence of each group within tol; weighted least squares on them.
static void line_refit(const Corr* c, int n, int groups, double tol, bool fit_scale, double max_drift,
                       double min_span, Line* L) {
    int* pick = malloc(sizeof(int) * groups);
    double* best = malloc(sizeof(double) * groups);
    if (!pick || !best) {
        free(pick), free(best);
        return;
    }
    for (int it = 0; it < 3; it++) {
        for (int g = 0; g < groups; g++) pick[g] = -1, best[g] = tol;
        for (int i = 0; i < n; i++) {
            double r = fabs(c[i].tr - (L->a + L->b * c[i].ts));
            if (r <= best[c[i].g]) best[c[i].g] = r, pick[c[i].g] = i;
        }
        double sw = 0, st = 0, sr = 0, tmin = DBL_MAX, tmax = -DBL_MAX;
        int m = 0;
        for (int g = 0; g < groups; g++) {
            if (pick[g] < 0) continue;
            const Corr* q = &c[pick[g]];
            sw += q->w, st += q->w * q->ts, sr += q->w * q->tr, m++;
            if (q->ts < tmin) tmin = q->ts;
            if (q->ts > tmax) tmax = q->ts;
        }
        if (m == 0 || sw <= 0) break;
        double mt = st / sw, mr = sr / sw, b = L->b;
        if (fit_scale && m >= 2 && tmax - tmin >= min_span) {
            double sxx = 0, sxy = 0;
            for (int g = 0; g < groups; g++) {
                if (pick[g] < 0) continue;
                const Corr* q = &c[pick[g]];
                sxx += q->w * (q->ts - mt) * (q->ts - mt), sxy += q->w * (q->ts - mt) * (q->tr - mr);
            }
            if (sxx > 0) b = sxy / sxx;
        } else if (!fit_scale) {
            b = 1;
        }
        if (b < 1 - max_drift) b = 1 - max_drift;
        if (b > 1 + max_drift) b = 1 + max_drift;
        L->b = b, L->a = mr - b * mt;
        double e2 = 0, ws = 0;
        for (int g = 0; g < groups; g++) {
            if (pick[g] < 0) continue;
            const Corr* q = &c[pick[g]];
            double r = q->tr - (L->a + L->b * q->ts);
            e2 += r * r, ws += q->w;
        }
        L->inliers = m;
        L->rms = sqrt(e2 / m);
        L->span = tmax - tmin;
        L->wmean = ws / m;
        L->ok = true;
    }
    free(pick), free(best);
}

// RANSAC over the correspondences: hypotheses from one correspondence (scale 1) and from pairs (with the drift),
// the best scored, then refitted. tol in seconds.
static bool ransac_line(const Corr* c, int n, double tol, double max_drift, bool fit_scale, double min_span, Line* L) {
    memset(L, 0, sizeof *L);
    L->b = 1;
    if (n <= 0) return false;
    int groups = 0;
    for (int i = 0; i < n; i++)
        if (c[i].g + 1 > groups) groups = c[i].g + 1;
    double* bg = malloc(sizeof(double) * groups);
    if (!bg) return false;
    enum { TOP = 64 };
    Hyp top[TOP];
    int ntop = 0;
    uint32_t rs = 0x1234567u;
    int singles = n < 400 ? n : 400;
    int64_t all_pairs = (int64_t)n * (n - 1) / 2;
    int pairs = fit_scale ? (int)(all_pairs < 3000 ? all_pairs : 3000) : 0;
    for (int h = 0; h < singles + pairs; h++) {
        double a, b = 1;
        if (h < singles) {
            int i = singles == n ? h : (int)(rng_next(&rs) % (uint32_t)n);
            a = c[i].tr - c[i].ts;
        } else {
            int i = (int)(rng_next(&rs) % (uint32_t)n), j = (int)(rng_next(&rs) % (uint32_t)n);
            if (c[i].g == c[j].g || fabs(c[j].ts - c[i].ts) < 1e-3) continue;
            b = (c[j].tr - c[i].tr) / (c[j].ts - c[i].ts);
            if (fabs(b - 1) > max_drift) continue;
            a = c[i].tr - b * c[i].ts;
        }
        double s = line_score(c, n, groups, a, b, tol, bg);
        if (s <= 0) continue;
        // keep the TOP best (sorted, descending)
        if (ntop < TOP || s > top[ntop - 1].score) {
            int k = ntop < TOP ? ntop++ : TOP - 1;
            while (k > 0 && top[k - 1].score < s) top[k] = top[k - 1], k--;
            top[k] = (Hyp){ a, b, s };
        }
    }
    free(bg);
    if (ntop == 0) return false;
    // the middle of the source times: where two hypotheses are compared
    double tmin = DBL_MAX, tmax = -DBL_MAX;
    for (int i = 0; i < n; i++) {
        if (c[i].ts < tmin) tmin = c[i].ts;
        if (c[i].ts > tmax) tmax = c[i].ts;
    }
    double tm = 0.5 * (tmin + tmax);
    L->a = top[0].a, L->b = top[0].b, L->score = top[0].score;
    for (int k = 1; k < ntop; k++) {
        double d = fabs((top[k].a + top[k].b * tm) - (top[0].a + top[0].b * tm));
        if (d > 3 * tol) {
            L->score2 = top[k].score;
            break;
        }
    }
    line_refit(c, n, groups, tol, fit_scale, max_drift, min_span, L);
    return L->ok;
}

// --- Uniform multichannel signals and their coarse correlation ------------------------------------------------------
typedef struct Grid {
    int ch;
    int64_t n;
    double t0, rate;
    float* v; // channel-major: v[c * n + k]
} Grid;

static void grid_free(Grid* g) {
    free(g->v);
    memset(g, 0, sizeof *g);
}

// Window by window of src against the whole ref (FFT); up to 3 peaks per window as correspondences. Returns the count
// (*out malloc'd).
static int coarse_corrs(const Grid* ref, const Grid* src, double win_sec, int max_windows, double max_offset,
                        Corr** out) {
    *out = NULL;
    if (ref->n < 4 || src->n < 4 || ref->ch != src->ch) return 0;
    int64_t nw = (int64_t)(win_sec * src->rate);
    if (nw > src->n) nw = src->n;
    if (nw < (int64_t)(2 * src->rate) && nw < src->n) return 0;
    int N = next_pow2(ref->n + nw + 1);
    int ch = ref->ch;
    Fft f = { 0 };
    float* R = malloc(sizeof(float) * 2 * (size_t)N * ch);
    float* acc_re = malloc(sizeof(float) * N);
    float* acc_im = malloc(sizeof(float) * N);
    float* s_re = malloc(sizeof(float) * N);
    float* s_im = malloc(sizeof(float) * N);
    double* pre = malloc(sizeof(double) * (ref->n + 1));
    float* ncc = malloc(sizeof(float) * (ref->n + nw + 1));
    int K = src->n <= nw ? 1 : (int)(1 + (src->n - nw) / (nw / 2));
    if (K > max_windows) K = max_windows;
    Corr* cs = malloc(sizeof(Corr) * (size_t)K * 3);
    int nc = 0;
    if (!R || !acc_re || !acc_im || !s_re || !s_im || !pre || !ncc || !cs || !fft_init(&f, N)) goto done;
    for (int c = 0; c < ch; c++) {
        float* re = R + (size_t)c * 2 * N;
        float* im = re + N;
        memset(re, 0, sizeof(float) * N), memset(im, 0, sizeof(float) * N);
        memcpy(re, ref->v + (size_t)c * ref->n, sizeof(float) * ref->n);
        fft_run(&f, re, im, false);
    }
    pre[0] = 0;
    for (int64_t k = 0; k < ref->n; k++) {
        double e = 0;
        for (int c = 0; c < ch; c++) {
            double x = ref->v[(size_t)c * ref->n + k];
            e += x * x;
        }
        pre[k + 1] = pre[k] + e;
    }
    for (int w = 0; w < K; w++) {
        int64_t s0 = K == 1 ? 0 : (int64_t)((double)(src->n - nw) * w / (K - 1));
        memset(acc_re, 0, sizeof(float) * N), memset(acc_im, 0, sizeof(float) * N);
        double es = 0;
        for (int c = 0; c < ch; c++) {
            memset(s_re, 0, sizeof(float) * N), memset(s_im, 0, sizeof(float) * N);
            const float* sv = src->v + (size_t)c * src->n + s0;
            for (int64_t k = 0; k < nw; k++) s_re[k] = sv[k], es += (double)sv[k] * sv[k];
            fft_run(&f, s_re, s_im, false);
            const float* re = R + (size_t)c * 2 * N;
            const float* im = re + N;
            for (int k = 0; k < N; k++) { // R * conj(S)
                acc_re[k] += re[k] * s_re[k] + im[k] * s_im[k];
                acc_im[k] += im[k] * s_re[k] - re[k] * s_im[k];
            }
        }
        if (es < 1e-9) {
            if (getenv("TLENDER_SYNC_DEBUG")) fprintf(stderr, "    janela %d: sem energia%c", w, 10);
            continue;
        }
        fft_run(&f, acc_re, acc_im, true);
        // lags l: ref sample k + l matches src sample s0 + k; at least half the window overlapping
        int64_t lmin = -nw / 2, lmax = ref->n - nw / 2;
        double sum = 0, sum2 = 0;
        int cnt = 0;
        for (int64_t l = lmin; l <= lmax; l++) {
            int64_t a = l < 0 ? 0 : l, b = l + nw > ref->n ? ref->n : l + nw;
            float v = 0;
            bool ok = b - a >= nw / 2;
            if (ok && max_offset > 0) {
                double d = (ref->t0 + l / ref->rate) - (src->t0 + s0 / src->rate);
                ok = fabs(d) <= max_offset;
            }
            if (ok) {
                double er = pre[b] - pre[a];
                double x = acc_re[l >= 0 ? l : N + l];
                v = (float)(x / sqrt(es * er + 1e-12));
                sum += v, sum2 += (double)v * v, cnt++;
            } else {
                v = -FLT_MAX;
            }
            ncc[l - lmin] = v;
        }
        if (cnt < 8) {
            if (getenv("TLENDER_SYNC_DEBUG")) fprintf(stderr, "    janela %d: poucos atrasos (%d)%c", w, cnt, 10);
            continue;
        }
        double mean = sum / cnt, sd = sqrt(fmax(sum2 / cnt - mean * mean, 1e-12));
        int64_t nl = lmax - lmin + 1, guard = (int64_t)(0.25 * ref->rate) + 1;
        for (int p = 0; p < 3; p++) {
            int64_t bi = -1;
            float bv = -FLT_MAX;
            for (int64_t i = 0; i < nl; i++)
                if (ncc[i] > bv) bv = ncc[i], bi = i;
            if (bi < 0 || bv == -FLT_MAX) break;
            double psr = (bv - mean) / sd;
            double frac = 0;
            if (bi > 0 && bi < nl - 1 && ncc[bi - 1] != -FLT_MAX && ncc[bi + 1] != -FLT_MAX) {
                double y0 = ncc[bi - 1], y1 = bv, y2 = ncc[bi + 1], den = y0 - 2 * y1 + y2;
                if (den < 0) frac = 0.5 * (y0 - y2) / den;
            }
            for (int64_t i = bi - guard; i <= bi + guard; i++)
                if (i >= 0 && i < nl) ncc[i] = -FLT_MAX;
            if (getenv("TLENDER_SYNC_DEBUG") && p == 0)
                fprintf(stderr, "    janela %d: pico %.3f psr %.2f lag %.2f s (ref %d amostras a %.0f Hz, canais %d)%c", w, bv, psr,
                        (lmin + bi) / ref->rate + ref->t0 - src->t0 - s0 / src->rate, (int)ref->n, ref->rate, ch, 10);
            if (psr < 3.5 || bv <= 0) break;
            double l = lmin + bi + frac;
            Corr* q = &cs[nc++];
            q->ts = src->t0 + (s0 + (nw - 1) * 0.5) / src->rate;
            q->tr = ref->t0 + (l + (nw - 1) * 0.5) / ref->rate;
            q->w = (float)(bv * fmin(1.0, (psr - 3.5) / 6.0));
            if (q->w <= 0) q->w = 1e-3f;
            q->g = w;
        }
    }
done:
    fft_free(&f);
    free(R), free(acc_re), free(acc_im), free(s_re), free(s_im), free(pre), free(ncc);
    if (nc == 0) free(cs), cs = NULL;
    *out = cs;
    return nc;
}

// --- Sound ------------------------------------------------------------------------------------------------------------
typedef struct SndPrep {
    bool ok;
    float* pcm; // mono, SND_RATE
    int64_t n;
    double t0;  // the source's time of sample 0
    float keep[SPEC_BINS]; // 1: the bin is used (in the band, not a steady tone)
    Grid env;   // onset strength at ENV_RATE (1 channel, zero mean, unit variance)
    double rms;
} SndPrep;

static void snd_free(SndPrep* p) {
    free(p->pcm);
    grid_free(&p->env);
    memset(p, 0, sizeof *p);
}

static float* mono_mix(const float* in, int64_t frames, int ch) {
    float* m = malloc(sizeof(float) * (size_t)(frames > 0 ? frames : 1));
    if (!m) return NULL;
    if (ch <= 1) {
        memcpy(m, in, sizeof(float) * (size_t)frames);
        return m;
    }
    for (int64_t k = 0; k < frames; k++) {
        double s = 0;
        for (int c = 0; c < ch; c++) s += in[k * ch + c];
        m[k] = (float)(s / ch);
    }
    return m;
}

static bool snd_prep(const MocapSyncInput* in, const MocapSyncOptions* o, SndPrep* p) {
    memset(p, 0, sizeof *p);
    if (!in->audio || in->audio_frames < SND_RATE / 2 || in->audio_rate <= 0) return false;
    float* mono = mono_mix(in->audio, in->audio_frames, in->audio_channels > 0 ? in->audio_channels : 1);
    if (!mono) return false;
    if (in->audio_rate == SND_RATE) {
        p->pcm = mono, p->n = in->audio_frames;
    } else {
        bool ok = audio_resample(mono, in->audio_frames, 1, in->audio_rate, SND_RATE, &p->pcm, &p->n);
        free(mono);
        if (!ok) return false;
    }
    p->t0 = in->audio_start;
    double e = 0;
    for (int64_t k = 0; k < p->n; k++) e += (double)p->pcm[k] * p->pcm[k];
    p->rms = sqrt(e / (p->n > 0 ? p->n : 1));

    // long-term spectrum (Welch, Hann, half overlap, at most 600 frames spread over the take)
    Fft f = { 0 };
    float* re = malloc(sizeof(float) * SPEC_N);
    float* im = malloc(sizeof(float) * SPEC_N);
    double* pw = calloc(SPEC_BINS, sizeof(double));
    float* db = malloc(sizeof(float) * SPEC_BINS);
    bool ok = re && im && pw && db && fft_init(&f, SPEC_N);
    int64_t frames = p->n >= SPEC_N ? (p->n - SPEC_N) / (SPEC_N / 2) + 1 : 0;
    int use = frames > 600 ? 600 : (int)frames;
    for (int i = 0; ok && i < use; i++) {
        int64_t s0 = (use > 1 ? (frames - 1) * i / (use - 1) : 0) * (SPEC_N / 2);
        for (int k = 0; k < SPEC_N; k++) {
            double w = 0.5 - 0.5 * cos(2 * PI_D * k / SPEC_N);
            re[k] = (float)(p->pcm[s0 + k] * w), im[k] = 0;
        }
        fft_run(&f, re, im, false);
        for (int k = 0; k < SPEC_BINS; k++) pw[k] += (double)re[k] * re[k] + (double)im[k] * im[k];
    }
    double bin_hz = (double)SND_RATE / SPEC_N;
    for (int k = 0; k < SPEC_BINS; k++) {
        double hz = k * bin_hz;
        p->keep[k] = hz >= o->band_lo && hz <= o->band_hi ? 1.0f : 0.0f;
    }
    if (ok && use > 0 && o->notch_tones) {
        for (int k = 0; k < SPEC_BINS; k++) db[k] = (float)(10 * log10(pw[k] / use + 1e-20));
        enum { HW = 24 };
        float win[2 * HW + 1];
        for (int k = 0; k < SPEC_BINS; k++) {
            int m = 0;
            for (int j = k - HW; j <= k + HW; j++)
                if (j >= 0 && j < SPEC_BINS) win[m++] = db[j];
            qsort(win, m, sizeof(float), cmp_float);
            if (db[k] > win[m / 2] + 6.0f) // a steady tone: it and two bins each side
                for (int j = k - 2; j <= k + 2; j++)
                    if (j >= 0 && j < SPEC_BINS) p->keep[j] = 0;
        }
    }
    free(re), free(im), free(pw), free(db);
    // onset envelope: spectral flux of the compressed magnitudes in the kept bins
    if (fft_init(&f, STFT_N) && p->n >= STFT_N) {
        int64_t nf = (p->n - STFT_N) / STFT_HOP + 1;
        float wb[STFT_N / 2 + 1], prev[STFT_N / 2 + 1], fr[STFT_N], fi[STFT_N], hann[STFT_N];
        double wsum = 0;
        for (int b = 0; b <= STFT_N / 2; b++) {
            int r = SPEC_N / STFT_N, c = b * r;
            double s = 0;
            int m = 0;
            for (int j = c - r / 2; j <= c + r / 2; j++)
                if (j >= 0 && j < SPEC_BINS) s += p->keep[j], m++;
            wb[b] = (float)(m ? s / m : 0);
            wsum += wb[b];
            prev[b] = 0;
        }
        for (int k = 0; k < STFT_N; k++) hann[k] = (float)(0.5 - 0.5 * cos(2 * PI_D * k / STFT_N));
        p->env.ch = 1, p->env.n = nf, p->env.rate = ENV_RATE;
        p->env.t0 = p->t0 + (STFT_N * 0.5) / SND_RATE;
        p->env.v = malloc(sizeof(float) * (size_t)nf);
        float* tmp = malloc(sizeof(float) * (size_t)nf);
        if (p->env.v && tmp && wsum > 0) {
            for (int64_t i = 0; i < nf; i++) {
                const float* x = p->pcm + i * STFT_HOP;
                for (int k = 0; k < STFT_N; k++) fr[k] = x[k] * hann[k], fi[k] = 0;
                fft_run(&f, fr, fi, false);
                double flux = 0;
                for (int b = 0; b <= STFT_N / 2; b++) {
                    float c = log1pf(100.0f * sqrtf(fr[b] * fr[b] + fi[b] * fi[b]));
                    if (i > 0 && c > prev[b]) flux += wb[b] * (c - prev[b]);
                    prev[b] = c;
                }
                tmp[i] = (float)(flux / wsum);
            }
            // minus its moving mean over +-0.5 s, then zero mean and unit variance
            int H = (int)(0.5 * ENV_RATE);
            double run = 0;
            int64_t lo = 0, hi = -1;
            for (int64_t i = 0; i < nf; i++) {
                int64_t a = i - H < 0 ? 0 : i - H, b = i + H >= nf ? nf - 1 : i + H;
                while (hi < b) run += tmp[++hi];
                while (lo < a) run -= tmp[lo++];
                p->env.v[i] = tmp[i] - (float)(run / (hi - lo + 1));
            }
            double s = 0, s2 = 0;
            for (int64_t i = 0; i < nf; i++) s += p->env.v[i], s2 += (double)p->env.v[i] * p->env.v[i];
            double m = s / nf, sd = sqrt(fmax(s2 / nf - m * m, 1e-20));
            for (int64_t i = 0; i < nf; i++) p->env.v[i] = (float)((p->env.v[i] - m) / sd);
            p->ok = true;
        }
        free(tmp);
    }
    fft_free(&f);
    if (!p->ok) snd_free(p);
    return p->ok;
}

// One fine window: the source warped by (a, b) onto the reference's samples around source time tc, GCC-PHAT against
// the reference with +-FINE_MARGIN of lags. False when one side is silent or out of range.
static bool gcc_window(const SndPrep* src, const SndPrep* ref, double a, double b, double tc, const float* keep,
                       Fft* f, float* x_re, float* x_im, float* c_re, float* c_im, Corr* out, double* psr_out) {
    const int M = (int)(2 * FINE_HALF * SND_RATE), L = (int)(FINE_MARGIN * SND_RATE), N = f->n;
    double tau_c = a + b * tc;
    int64_t k0 = (int64_t)llround((tau_c - FINE_HALF - FINE_MARGIN - ref->t0) * SND_RATE);
    memset(x_re, 0, sizeof(float) * N), memset(x_im, 0, sizeof(float) * N);
    int valid_r = 0, valid_s = 0;
    double er = 0, es = 0;
    for (int j = 0; j < M + 2 * L; j++) {
        int64_t k = k0 + j;
        if (k >= 0 && k < ref->n) x_re[j] = ref->pcm[k], valid_r++, er += (double)ref->pcm[k] * ref->pcm[k];
    }
    int taper = M / 10;
    for (int j = 0; j < M; j++) {
        double tau = ref->t0 + (double)(k0 + L + j) / SND_RATE;
        double pos = ((tau - a) / b - src->t0) * SND_RATE;
        int64_t i = (int64_t)floor(pos);
        if (i < 0 || i + 1 >= src->n) continue;
        double fr = pos - i, v = src->pcm[i] * (1 - fr) + src->pcm[i + 1] * fr;
        double w = 1;
        if (j < taper) w = 0.5 - 0.5 * cos(PI_D * j / taper);
        else if (j >= M - taper) w = 0.5 - 0.5 * cos(PI_D * (M - 1 - j) / taper);
        x_im[j] = (float)(v * w);
        valid_s++, es += v * v;
    }
    if (valid_r < 0.8 * (M + 2 * L) || valid_s < 0.8 * M) return false;
    if (sqrt(er / valid_r) < 1e-4 || sqrt(es / valid_s) < 1e-4) return false;
    fft_run(f, x_re, x_im, false); // both at once: ref in the real part, source in the imaginary part
    double bin_hz = (double)SND_RATE / N, kscale = 1.0 / ((double)SND_RATE / SPEC_N);
    double mag_sum = 0;
    for (int k = 0; k <= N / 2; k++) {
        int nk = (N - k) & (N - 1);
        // R = (Z[k] + conj Z[N-k]) / 2, S = (Z[k] - conj Z[N-k]) / 2i
        double rr = 0.5 * (x_re[k] + x_re[nk]), ri = 0.5 * (x_im[k] - x_im[nk]);
        double sr = 0.5 * (x_im[k] + x_im[nk]), si = -0.5 * (x_re[k] - x_re[nk]);
        double cr = rr * sr + ri * si, ci = ri * sr - rr * si; // R * conj(S)
        c_re[k] = (float)cr, c_im[k] = (float)ci;
        mag_sum += sqrt(cr * cr + ci * ci);
    }
    double eps = 1e-6 * mag_sum / (N / 2 + 1) + 1e-30;
    for (int k = 0; k <= N / 2; k++) {
        int kb = (int)lrint(k * bin_hz * kscale);
        float w = kb < SPEC_BINS ? keep[kb] : 0;
        double m = sqrt((double)c_re[k] * c_re[k] + (double)c_im[k] * c_im[k]) + eps;
        c_re[k] = (float)(c_re[k] * w / m), c_im[k] = (float)(c_im[k] * w / m);
    }
    for (int k = 1; k < N / 2; k++) c_re[N - k] = c_re[k], c_im[N - k] = -c_im[k];
    fft_run(f, c_re, c_im, true);
    // c[l] = sum r[k + l] s[k]: l = 0..2L (lag l - L samples)
    int bi = 0;
    float bv = -FLT_MAX;
    for (int l = 0; l <= 2 * L; l++)
        if (c_re[l] > bv) bv = c_re[l], bi = l;
    double s = 0, s2 = 0;
    int cnt = 0;
    for (int l = 0; l <= 2 * L; l++) {
        if (abs(l - bi) <= 8) continue;
        s += c_re[l], s2 += (double)c_re[l] * c_re[l], cnt++;
    }
    double mean = s / cnt, sd = sqrt(fmax(s2 / cnt - mean * mean, 1e-30));
    double psr = (bv - mean) / sd;
    double frac = 0;
    if (bi > 0 && bi < 2 * L) {
        double y0 = c_re[bi - 1], y1 = bv, y2 = c_re[bi + 1], den = y0 - 2 * y1 + y2;
        if (den < 0) frac = 0.5 * (y0 - y2) / den;
    }
    double delta = (bi - L + frac) / SND_RATE;
    double tau_mid = ref->t0 + (double)(k0 + L) / SND_RATE + (M - 1) * 0.5 / SND_RATE;
    out->ts = (tau_mid - a) / b;
    out->tr = tau_mid + delta;
    out->w = (float)fmin(1.0, fmax(0.0, (psr - 6) / 12));
    *psr_out = psr;
    return true;
}

// The source time range covered by a source: frames, else its sound.
static void source_range(const MocapSyncInput* in, double* t0, double* t1) {
    if (in->src && in->src->frame_count > 1) {
        *t0 = mocap_sync_frame_time(in->src, 0), *t1 = mocap_sync_frame_time(in->src, in->src->frame_count - 1);
    } else if (in->audio && in->audio_rate > 0) {
        *t0 = in->audio_start, *t1 = in->audio_start + (double)in->audio_frames / in->audio_rate;
    } else {
        *t0 = *t1 = 0;
    }
}

static void est_none(MocapSyncEstimate* e, int method) {
    memset(e, 0, sizeof *e);
    e->method = method, e->scale = 1;
}

static double conf_count(int used) { return 1 - exp(-used / 3.0); }

static double conf_ambiguity(const Line* L) {
    if (L->score <= 0) return 0;
    double r = L->score2 / L->score;
    double f = (1 - r) / 0.7;
    return f < 0 ? 0 : f > 1 ? 1 : f;
}

static bool pair_audio(const SndPrep* a, const SndPrep* b, const MocapSyncOptions* o, MocapSyncEstimate* e) {
    est_none(e, MOCAP_SYNC_AUDIO);
    if (getenv("TLENDER_SYNC_DEBUG")) fprintf(stderr, "  [sync som] preparo %d %d%c", a->ok, b->ok, 10);
    if (!a->ok || !b->ok) return false;
    // coarse: a's envelope windows against all of b
    Corr* cc = NULL;
    int nc = coarse_corrs(&b->env, &a->env, 10.0, 16, o->max_offset, &cc);
    Line L;
    bool got = nc > 0 && ransac_line(cc, nc, 0.03, o->max_drift, o->fit_drift, 4.0, &L);
    if (getenv("TLENDER_SYNC_DEBUG")) {
        fprintf(stderr, "  [sync som] janelas %d, reta %d", nc, got);
        for (int i = 0; i < nc && i < 16; i++) fprintf(stderr, " (%.2f->%.2f %.2f)", cc[i].ts, cc[i].tr, cc[i].w);
        if (got) fprintf(stderr, " a %.3f b %.5f inliers %d", L.a, L.b, L.inliers);
        fputc(10, stderr);
    }
    free(cc);
    if (!got) return false;
    double amb = conf_ambiguity(&L);
    if (L.inliers < 2 && nc > 3) return false;
    float keep[SPEC_BINS];
    for (int k = 0; k < SPEC_BINS; k++) keep[k] = a->keep[k] * b->keep[k];
    const int M = (int)(2 * FINE_HALF * SND_RATE), Lm = (int)(FINE_MARGIN * SND_RATE);
    Fft f = { 0 };
    int N = next_pow2(M + 2 * Lm);
    float* buf = malloc(sizeof(float) * 4 * (size_t)N);
    if (!buf || !fft_init(&f, N)) {
        free(buf), fft_free(&f);
        return false;
    }
    // the overlap in a's time
    double a0 = a->t0 + FINE_HALF + FINE_MARGIN + 0.05, a1 = a->t0 + (double)a->n / SND_RATE - FINE_HALF - 0.05;
    double ra = (b->t0 + FINE_HALF + FINE_MARGIN + 0.05 - L.a) / L.b;
    double rb = (b->t0 + (double)b->n / SND_RATE - FINE_HALF - FINE_MARGIN - 0.05 - L.a) / L.b;
    if (ra > a0) a0 = ra;
    if (rb < a1) a1 = rb;
    Corr cs[48];
    double psr[48];
    Line F = L;
    int tried = 0;
    bool fine = false;
    for (int pass = 0; pass < 2 && a1 > a0; pass++) {
        int K = (int)((a1 - a0) / 2.5) + 1;
        if (K > 40) K = 40;
        int n = 0;
        tried = 0;
        for (int w = 0; w < K; w++) {
            double tc = K == 1 ? 0.5 * (a0 + a1) : a0 + (a1 - a0) * w / (K - 1);
            if (gcc_window(a, b, F.a, F.b, tc, keep, &f, buf, buf + N, buf + 2 * N, buf + 3 * N, &cs[n], &psr[n])) {
                tried++;
                if (psr[n] >= 6) cs[n].g = n, n++;
            }
        }
        Line G;
        double tol = pass == 0 ? 0.004 : 0.0015;
        if (n > 0 && ransac_line(cs, n, tol, o->max_drift, o->fit_drift, 4.0, &G)) {
            F = G, fine = true;
            F.score = G.score;
        } else {
            break;
        }
    }
    free(buf), fft_free(&f);
    if (!fine) return false;
    e->ok = true;
    e->offset = F.a, e->scale = F.b;
    e->residual_ms = F.rms * 1000;
    e->used = F.inliers, e->tried = tried;
    // windows that agree on one line to a millisecond are the evidence; the PHAT peaks' height and the coarse
    // search's ambiguity (a repetitive sound) weigh less
    double q = F.wmean; // the inliers' PHAT quality 0..1
    double c = conf_count(F.inliers) * sqrt((double)F.inliers / (tried > 0 ? tried : 1)) * (0.6 + 0.4 * q) *
               exp(-pow(e->residual_ms / 3.0, 2)) * (0.5 + 0.5 * amb);
    e->confidence = (float)fmin(1.0, fmax(0.0, c));
    return true;
}

// --- Brightness edges ----------------------------------------------------------------------------------------------
typedef struct Edge {
    double t;
    float mag;
    int sign;
} Edge;

static int luma_edges(const MocapSyncInput* in, float exposure, Edge** out) {
    *out = NULL;
    const MocapSource* s = in->src;
    if (!in->luma || !s || s->frame_count < 3) return 0;
    int F = s->frame_count;
    const float* Lm = in->luma;
    float* d = malloc(sizeof(float) * F);
    float* ad = malloc(sizeof(float) * F);
    Edge* e = malloc(sizeof(Edge) * F);
    int ne = 0;
    if (!d || !ad || !e) goto done;
    for (int k = 1; k < F; k++) d[k] = Lm[k] - Lm[k - 1];
    for (int k = 1; k < F; k++) ad[k - 1] = d[k];
    qsort(ad, F - 1, sizeof(float), cmp_float);
    float med = ad[(F - 1) / 2];
    for (int k = 1; k < F; k++) ad[k - 1] = fabsf(d[k] - med);
    qsort(ad, F - 1, sizeof(float), cmp_float);
    float sigma = 1.4826f * ad[(F - 1) / 2];
    float thr = fmaxf(0.025f, 8 * sigma);
    for (int k = 1; k < F; k++) {
        if (fabsf(d[k]) <= thr) continue;
        int sg = d[k] > 0 ? 1 : -1, k0 = k, k1 = k;
        while (k1 + 1 < F && k1 - k0 < 4 && d[k1 + 1] * sg > 0.25f * thr) k1++;
        float B = Lm[k0 - 1], A = Lm[k1];
        double t_prev = mocap_sync_frame_time(s, k0 - 1), t_k = mocap_sync_frame_time(s, k0);
        double I = t_k - t_prev, ex = exposure * I, t;
        if (k1 == k0) {
            t = 0.5 * (t_prev + t_k); // between two exposures
        } else if (k1 == k0 + 1) {
            double frac = (Lm[k0] - B) / (A - B);
            double t_next = mocap_sync_frame_time(s, k0 + 1);
            if (frac < 0.02) t = 0.5 * (t_k + t_next);
            else if (frac > 0.98) t = 0.5 * (t_prev + t_k);
            else t = t_k + 0.5 * ex - frac * ex;
        } else { // a ramp: where it crosses the middle level
            float mid = 0.5f * (A + B);
            t = t_k;
            for (int j = k0 - 1; j < k1; j++) {
                float y0 = Lm[j], y1 = Lm[j + 1];
                if ((y0 - mid) * (y1 - mid) <= 0 && y1 != y0) {
                    double tj = mocap_sync_frame_time(s, j), tj1 = mocap_sync_frame_time(s, j + 1);
                    t = tj + (tj1 - tj) * (mid - y0) / (y1 - y0);
                    break;
                }
            }
        }
        e[ne++] = (Edge){ t, A - B, sg };
        k = k1;
    }
done:
    free(d), free(ad);
    if (ne == 0) free(e), e = NULL;
    *out = e;
    return ne;
}

static bool pair_flash(const MocapSyncInput* ia, const Edge* ea, int na, const MocapSyncInput* ib, const Edge* eb,
                       int nb, const MocapSyncOptions* o, MocapSyncEstimate* e) {
    est_none(e, MOCAP_SYNC_IMAGE);
    if (na < 1 || nb < 1) return false;
    if (na > 200) na = 200;
    if (nb > 200) nb = 200;
    Corr* cs = malloc(sizeof(Corr) * (size_t)na * nb);
    if (!cs) return false;
    int n = 0;
    for (int i = 0; i < na; i++)
        for (int j = 0; j < nb; j++) {
            if (ea[i].sign != eb[j].sign) continue;
            if (o->max_offset > 0 && fabs(eb[j].t - ea[i].t) > o->max_offset) continue;
            cs[n++] = (Corr){ ea[i].t, eb[j].t, 1.0f, i };
        }
    double Ia = frame_interval(ia->src), Ib = frame_interval(ib->src), Imax = fmax(Ia, Ib);
    Line L;
    bool got = n > 0 && ransac_line(cs, n, 0.75 * Imax, o->max_drift, o->fit_drift, 4.0, &L);
    free(cs);
    if (!got) return false;
    // edges of each side that fall inside the other's range (what could have matched)
    double a0, a1, b0, b1;
    source_range(ia, &a0, &a1), source_range(ib, &b0, &b1);
    int ca = 0, cb = 0;
    for (int i = 0; i < na; i++) {
        double t = L.a + L.b * ea[i].t;
        if (t >= b0 && t <= b1) ca++;
    }
    for (int j = 0; j < nb; j++) {
        double t = (eb[j].t - L.a) / L.b;
        if (t >= a0 && t <= a1) cb++;
    }
    int possible = ca > cb ? ca : cb;
    if (possible < L.inliers) possible = L.inliers;
    e->ok = true;
    e->offset = L.a, e->scale = L.b;
    e->residual_ms = L.rms * 1000;
    e->used = L.inliers, e->tried = possible;
    double hf = 0.5 * fmin(Ia, Ib);
    double c = (L.inliers == 1 ? 0.35 : conf_count(L.inliers)) * ((double)L.inliers / possible) *
               exp(-0.5 * pow(L.rms / hf, 2)) * conf_ambiguity(&L);
    e->confidence = (float)fmin(1.0, fmax(0.0, c));
    return true;
}

// --- Movement of 2D points -------------------------------------------------------------------------------------------
typedef struct MotPrep {
    bool ok;
    int P, C, nm;   // points, channels (3 per point: the speed and the vertical velocity relative to the person, the
                    // speed on the picture), samples per channel
    double* tm;     // the speed samples' times (between two frames)
    float* sp;      // [C][nm] normalized velocity (0 where missing)
    uint8_t* val;   // [C][nm]
    double gap;     // largest gap bridged by the interpolation
    Grid grid;      // coarse grid (groups of points)
    Grid grid_sp;   // the speeds on the picture alone (the second try: a front and a side view of one take did not
                    // link by the first channels, the centroid of all the points moving with the legs a webcam guesses
                    // at its lower edge; the speeds on the picture of a still camera peaked at one lag in every window)
} MotPrep;

static void mot_free(MotPrep* m) {
    free(m->tm), free(m->sp), free(m->val);
    grid_free(&m->grid), grid_free(&m->grid_sp);
    memset(m, 0, sizeof *m);
}

static bool pt_valid(const MocapSyncInput* in, int k, int p, float* x, float* y) {
    const float* q = in->points + ((size_t)k * in->point_count + p) * 2;
    if (!isfinite(q[0]) || !isfinite(q[1])) return false;
    if (in->point_conf && !(in->point_conf[(size_t)k * in->point_count + p] > 0.2f)) return false;
    *x = q[0], *y = q[1];
    return true;
}

// Channel p at time t (linear between samples); false where missing.
static bool mot_eval(const MotPrep* m, int p, double t, float* v) {
    if (t < m->tm[0] || t > m->tm[m->nm - 1]) return false;
    int lo = 0, hi = m->nm - 1;
    while (hi - lo > 1) {
        int mid = (lo + hi) >> 1;
        if (m->tm[mid] <= t) lo = mid;
        else hi = mid;
    }
    const uint8_t* ok = m->val + (size_t)p * m->nm;
    if (!ok[lo] || !ok[hi] || m->tm[hi] - m->tm[lo] > m->gap) return false;
    const float* s = m->sp + (size_t)p * m->nm;
    double f = m->tm[hi] > m->tm[lo] ? (t - m->tm[lo]) / (m->tm[hi] - m->tm[lo]) : 0;
    *v = (float)(s[lo] * (1 - f) + s[hi] * f);
    return true;
}

static bool mot_prep(const MocapSyncInput* in, MotPrep* m) {
    memset(m, 0, sizeof *m);
    const MocapSource* s = in->src;
    if (!in->points || in->point_count < 1 || !s || s->frame_count < 8) return false;
    // velocities over a fixed time base (~0.1 s: frames k - j and k + j), the same filter at 24, 30 or 60 fps and
    // less noise than frame to frame; two channels per point: the speed (compressed) and the signed vertical
    // velocity, both relative to the centroid and the size of the person in those frames. A level camera sees the
    // vertical motion the same from any side, which a speed alone does not.
    int P = in->point_count, F = s->frame_count, C = 3 * P;
    double I = frame_interval(s);
    int j = (int)lrint(0.05 / I);
    if (j < 1) j = 1;
    int nm = F - 2 * j;
    if (nm < 8) return false;
    m->P = P, m->C = C, m->nm = nm;
    m->tm = malloc(sizeof(double) * nm);
    m->sp = calloc((size_t)C * nm, sizeof(float));
    m->val = calloc((size_t)C * nm, 1);
    uint8_t* c0 = malloc(P);
    if (!m->tm || !m->sp || !m->val || !c0) {
        free(c0), mot_free(m);
        return false;
    }
    double width = s->width > 0 ? s->width : 1000;
    for (int i = 0; i < nm; i++) {
        int k0 = i, k1 = i + 2 * j;
        double t0 = mocap_sync_frame_time(s, k0), t1 = mocap_sync_frame_time(s, k1);
        m->tm[i] = 0.5 * (t0 + t1);
        double dt = t1 - t0;
        if (dt <= 0) continue;
        // the points seen in both frames: their centroid and size in each
        int nc = 0;
        double cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
        for (int p = 0; p < P; p++) {
            float x0, y0, x1, y1;
            c0[p] = pt_valid(in, k0, p, &x0, &y0) && pt_valid(in, k1, p, &x1, &y1);
            if (c0[p]) cx0 += x0, cy0 += y0, cx1 += x1, cy1 += y1, nc++;
        }
        if (nc == 0) continue;
        double size = width;
        if (nc >= 3) {
            cx0 /= nc, cy0 /= nc, cx1 /= nc, cy1 /= nc;
            double r0 = 0, r1 = 0;
            for (int p = 0; p < P; p++) {
                if (!c0[p]) continue;
                const float* q0 = in->points + ((size_t)k0 * P + p) * 2;
                const float* q1 = in->points + ((size_t)k1 * P + p) * 2;
                r0 += (q0[0] - cx0) * (q0[0] - cx0) + (q0[1] - cy0) * (q0[1] - cy0);
                r1 += (q1[0] - cx1) * (q1[0] - cx1) + (q1[1] - cy1) * (q1[1] - cy1);
            }
            size = 0.5 * (sqrt(r0 / nc) + sqrt(r1 / nc));
            if (size < 1e-6) continue;
        } else {
            cx0 = cy0 = cx1 = cy1 = 0;
        }
        for (int p = 0; p < P; p++) {
            if (!c0[p]) continue;
            const float* q0 = in->points + ((size_t)k0 * P + p) * 2;
            const float* q1 = in->points + ((size_t)k1 * P + p) * 2;
            double vx = ((q1[0] - cx1) - (q0[0] - cx0)) / size / dt, vy = ((q1[1] - cy1) - (q0[1] - cy0)) / size / dt;
            m->sp[(size_t)p * nm + i] = (float)log1p(2.0 * sqrt(vx * vx + vy * vy));
            m->sp[(size_t)(P + p) * nm + i] = (float)(vy < 0 ? -log1p(-2.0 * vy) : log1p(2.0 * vy));
            double ax = (q1[0] - q0[0]) / size / dt, ay = (q1[1] - q0[1]) / size / dt;
            m->sp[(size_t)(2 * P + p) * nm + i] = (float)log1p(2.0 * sqrt(ax * ax + ay * ay));
            m->val[(size_t)p * nm + i] = m->val[(size_t)(P + p) * nm + i] = m->val[(size_t)(2 * P + p) * nm + i] = 1;
        }
    }
    free(c0);
    // per channel: zero mean, unit variance
    int good = 0;
    for (int c = 0; c < C; c++) {
        float* v = m->sp + (size_t)c * nm;
        uint8_t* ok = m->val + (size_t)c * nm;
        double sum = 0, s2 = 0;
        int n = 0;
        for (int k = 0; k < nm; k++)
            if (ok[k]) sum += v[k], s2 += (double)v[k] * v[k], n++;
        double mean = n ? sum / n : 0, sd = n ? sqrt(fmax(s2 / n - mean * mean, 0)) : 0;
        if (n < 8 || sd < 1e-6) {
            memset(ok, 0, nm);
            continue;
        }
        good++;
        for (int k = 0; k < nm; k++) v[k] = ok[k] ? (float)((v[k] - mean) / sd) : 0;
    }
    if (!good) {
        mot_free(m);
        return false;
    }
    m->gap = 3.5 * I;
    // the coarse grid: up to MOT_MAX_CH groups of consecutive channels (a keypoint layout keeps a part together)
    int C2 = 2 * P, G = C2 < MOT_MAX_CH ? C2 : MOT_MAX_CH; // the first grid: the two relative channels
    double t0 = m->tm[0], t1 = m->tm[nm - 1];
    int64_t n = (int64_t)((t1 - t0) * MOT_RATE) + 1;
    m->grid.ch = G, m->grid.n = n, m->grid.t0 = t0, m->grid.rate = MOT_RATE;
    m->grid.v = calloc((size_t)G * n, sizeof(float));
    if (!m->grid.v) {
        mot_free(m);
        return false;
    }
    for (int64_t i = 0; i < n; i++) {
        double t = t0 + i / MOT_RATE;
        for (int c = 0; c < C2; c++) {
            float v;
            if (mot_eval(m, c, t, &v)) m->grid.v[(size_t)((int64_t)c * G / C2) * n + i] += v;
        }
    }
    int G2 = P < MOT_MAX_CH ? P : MOT_MAX_CH;
    m->grid_sp.ch = G2, m->grid_sp.n = n, m->grid_sp.t0 = t0, m->grid_sp.rate = MOT_RATE;
    m->grid_sp.v = calloc((size_t)G2 * n, sizeof(float));
    for (int64_t i = 0; m->grid_sp.v && i < n; i++) {
        double t = t0 + i / MOT_RATE;
        for (int c = 0; c < P; c++) {
            float v;
            if (mot_eval(m, 2 * P + c, t, &v)) m->grid_sp.v[(size_t)((int64_t)c * G2 / P) * n + i] += v;
        }
    }
    m->ok = true;
    return true;
}

// Fine NCC of the movement between a (warped by tr = a + b ts) and b around tc: the lag peak. b is resampled once on
// a 1 ms grid over the window (every lag then reads it by index).
static bool mot_window(const MotPrep* A, const MotPrep* B, double la, double lb, double tc, double half, int c0, int c1, Corr* out,
                       double* peak) {
    enum { NL = 31 };            // lags -60..60 ms, every 4 ms (then refined by the parabola)
    const double step = 0.004, dt = 0.005, gb = 0.001;
    int ns = (int)(2 * half / dt), C = c1 - c0; // channels c0..c1-1 of both
    if (C <= 0 || c1 > A->C || c1 > B->C) return false;
    double tb0 = la + lb * (tc - half) - (NL / 2 + 1) * step, tb1 = la + lb * (tc + half) + (NL / 2 + 1) * step;
    int nb = (int)((tb1 - tb0) / gb) + 2;
    float* bv = malloc(sizeof(float) * (size_t)C * nb);
    uint8_t* bok = malloc((size_t)C * nb);
    if (!bv || !bok) {
        free(bv), free(bok);
        return false;
    }
    for (int c = 0; c < C; c++)
        for (int i = 0; i < nb; i++) bok[(size_t)c * nb + i] = mot_eval(B, c0 + c, tb0 + i * gb, &bv[(size_t)c * nb + i]);
    double sxy[NL] = { 0 }, sxx[NL] = { 0 }, syy[NL] = { 0 };
    int cnt[NL] = { 0 };
    for (int j = 0; j < ns; j++) {
        double ts = tc - half + j * dt, base = (la + lb * ts - tb0) / gb;
        for (int c = 0; c < C; c++) {
            float x;
            if (!mot_eval(A, c0 + c, ts, &x)) continue;
            const float* bc = bv + (size_t)c * nb;
            const uint8_t* oc = bok + (size_t)c * nb;
            for (int l = 0; l < NL; l++) {
                double pos = base + (l - NL / 2) * (step / gb);
                int i = (int)pos;
                if (i < 0 || i + 1 >= nb || !oc[i] || !oc[i + 1]) continue;
                double f = pos - i, y = bc[i] + (bc[i + 1] - bc[i]) * f;
                sxy[l] += x * y, sxx[l] += (double)x * x, syy[l] += y * y, cnt[l]++;
            }
        }
    }
    free(bv), free(bok);
    double v[NL];
    int bi = -1;
    for (int l = 0; l < NL; l++) {
        v[l] = cnt[l] > ns / 2 ? sxy[l] / sqrt(sxx[l] * syy[l] + 1e-12) : -2;
        if (v[l] > -2 && (bi < 0 || v[l] > v[bi])) bi = l;
    }
    if (bi <= 0 || bi >= NL - 1 || v[bi] < 0.15 || v[bi - 1] <= -2 || v[bi + 1] <= -2) return false;
    double den = v[bi - 1] - 2 * v[bi] + v[bi + 1], frac = den < 0 ? 0.5 * (v[bi - 1] - v[bi + 1]) / den : 0;
    double delta = (bi - NL / 2 + frac) * step;
    out->ts = tc, out->tr = la + lb * tc + delta;
    out->w = (float)fmin(1.0, (v[bi] - 0.1) / 0.5);
    *peak = v[bi];
    return true;
}

static bool pair_motion(const MocapSyncInput* ia, const MotPrep* a, const MocapSyncInput* ib, const MotPrep* b,
                        const MocapSyncOptions* o, MocapSyncEstimate* e) {
    est_none(e, MOCAP_SYNC_MOTION);
    if (getenv("TLENDER_SYNC_DEBUG")) fprintf(stderr, "  [sync movimento] preparo %d %d pontos %d %d%c", a->ok, b->ok, a->P, b->P, 10);
    if (!a->ok || !b->ok || a->P != b->P) return false;
    // the speeds and the vertical velocities first; the speeds alone when those do not link the views (a front and a
    // side view: the coarse windows peaked at 0.08 everywhere, the speeds alone at one lag)
    Line L;
    bool got = false;
    int c0 = 0, c1 = 2 * a->P; // the channels of the fine windows
    for (int v = 0; v < 2 && !got; v++) {
        const Grid *gb = v ? &b->grid_sp : &b->grid, *ga = v ? &a->grid_sp : &a->grid;
        if (!ga->v || !gb->v) continue;
        Corr* cc = NULL;
        int nc = coarse_corrs(gb, ga, v ? 10.0 : 12.0, 16, o->max_offset, &cc);
        // the second try only with two windows that agree (one window of a short clip linked views 1.2 s apart)
        got = nc > 0 && ransac_line(cc, nc, 0.05, o->max_drift, o->fit_drift, 4.0, &L) && (v ? L.inliers >= 2 : !(L.inliers < 2 && nc > 3));
        if (getenv("TLENDER_SYNC_DEBUG")) {
            fprintf(stderr, "  [sync movimento%s] pontos %d/%d, janelas %d, reta %d", v ? " so velocidade" : "", a->P, b->P, nc, got);
            for (int i = 0; i < nc && i < 16; i++) fprintf(stderr, " (%.2f->%.2f %.2f)", cc[i].ts, cc[i].tr, cc[i].w);
            if (got) fprintf(stderr, " a %.3f b %.5f inliers %d", L.a, L.b, L.inliers);
            fputc(10, stderr);
        }
        free(cc);
        if (got && v) c0 = 2 * a->P, c1 = 3 * a->P;
    }
    if (!got) return false;
    double amb = conf_ambiguity(&L);
    double Ia = frame_interval(ia->src), Ib = frame_interval(ib->src);
    const double half = 4.0;
    double a0 = a->tm[0] + half + 0.1, a1 = a->tm[a->nm - 1] - half - 0.1;
    double ra = (b->tm[0] + half + 0.2 - L.a) / L.b, rb = (b->tm[b->nm - 1] - half - 0.2 - L.a) / L.b;
    if (ra > a0) a0 = ra;
    if (rb < a1) a1 = rb;
    if (a1 < a0) { // short clips: one window in the middle of the overlap
        double m = 0.5 * (a0 + a1);
        a0 = a1 = m;
    }
    Corr cs[48];
    Line F = L;
    int tried = 0;
    bool fine = false;
    for (int pass = 0; pass < 2; pass++) {
        int K = (int)((a1 - a0) / 1.5) + 1; // overlapping windows: the lag noise averages out
        if (K > 40) K = 40;
        int n = 0;
        tried = 0;
        for (int w = 0; w < K; w++) {
            double tc = K == 1 ? 0.5 * (a0 + a1) : a0 + (a1 - a0) * w / (K - 1), pk;
            tried++;
            if (mot_window(a, b, F.a, F.b, tc, half, c0, c1, &cs[n], &pk)) cs[n].g = n, n++;
        }
        Line G;
        double tol = pass == 0 ? fmax(0.012, 0.5 * fmax(Ia, Ib)) : fmax(0.005, 0.3 * fmin(Ia, Ib));
        if (n > 0 && ransac_line(cs, n, tol, o->max_drift, o->fit_drift, 4.0, &G)) F = G, fine = true;
        else break;
    }
    if (!fine) return false;
    e->ok = true;
    e->offset = F.a, e->scale = F.b;
    e->residual_ms = F.rms * 1000;
    e->used = F.inliers, e->tried = tried;
    double hf = 0.5 * fmin(Ia, Ib);
    double c = conf_count(F.inliers) * ((double)F.inliers / (tried > 0 ? tried : 1)) * (0.3 + 0.7 * F.wmean) *
               exp(-pow(F.rms / (0.5 * hf), 2)) * amb;
    e->confidence = (float)fmin(1.0, fmax(0.0, c));
    return true;
}

// --- Manual marks ----------------------------------------------------------------------------------------------------
static bool pair_manual(const MocapSyncMark* marks, int nm, int ia, int ib, const MocapSyncEstimate* auto_best,
                        const MocapSyncOptions* o, MocapSyncEstimate* e) {
    est_none(e, MOCAP_SYNC_MANUAL);
    Corr cs[64];
    int n = 0;
    for (int i = 0; i < nm && n < 64; i++) {
        if (marks[i].source != ia) continue;
        for (int j = 0; j < nm; j++)
            if (marks[j].source == ib && marks[j].id == marks[i].id) {
                cs[n] = (Corr){ marks[i].t, marks[j].t, 1.0f, n };
                n++;
                break;
            }
    }
    if (n == 0) return false;
    double tmin = cs[0].ts, tmax = cs[0].ts;
    for (int i = 1; i < n; i++) tmin = fmin(tmin, cs[i].ts), tmax = fmax(tmax, cs[i].ts);
    double b = 1;
    if (n >= 2 && tmax - tmin >= 2.0 && o->fit_drift) {
        double mt = 0, mr = 0, sxx = 0, sxy = 0;
        for (int i = 0; i < n; i++) mt += cs[i].ts, mr += cs[i].tr;
        mt /= n, mr /= n;
        for (int i = 0; i < n; i++) sxx += (cs[i].ts - mt) * (cs[i].ts - mt), sxy += (cs[i].ts - mt) * (cs[i].tr - mr);
        b = sxx > 0 ? sxy / sxx : 1;
        if (b < 1 - o->max_drift) b = 1 - o->max_drift;
        if (b > 1 + o->max_drift) b = 1 + o->max_drift;
    } else if (auto_best && auto_best->ok && auto_best->confidence >= 0.5f) {
        b = auto_best->scale; // one mark: the drift of the sure automatic method
    }
    double a = 0, e2 = 0;
    for (int i = 0; i < n; i++) a += cs[i].tr - b * cs[i].ts;
    a /= n;
    for (int i = 0; i < n; i++) {
        double r = cs[i].tr - (a + b * cs[i].ts);
        e2 += r * r;
    }
    e->ok = true;
    e->offset = a, e->scale = b;
    e->residual_ms = sqrt(e2 / n) * 1000;
    e->used = e->tried = n;
    e->confidence = 1.0f;
    return true;
}

// Largest difference of two maps a -> b over a's range.
static double map_diff(const MocapSyncEstimate* x, const MocapSyncEstimate* y, double t0, double t1) {
    double d0 = fabs((x->offset + x->scale * t0) - (y->offset + y->scale * t0));
    double d1 = fabs((x->offset + x->scale * t1) - (y->offset + y->scale * t1));
    return d0 > d1 ? d0 : d1;
}

// --- Public ------------------------------------------------------------------------------------------------------------
typedef struct Prep {
    SndPrep snd;
    Edge* edges;
    int ne;
    MotPrep mot;
} Prep;

static void prep_method(const MocapSyncInput* in, const MocapSyncOptions* o, int method, Prep* p) {
    if (method == MOCAP_SYNC_AUDIO) snd_prep(in, o, &p->snd);
    if (method == MOCAP_SYNC_IMAGE) p->ne = luma_edges(in, o->exposure > 0 ? o->exposure : 1.0f, &p->edges);
    if (method == MOCAP_SYNC_MOTION) mot_prep(in, &p->mot);
}

static void prep_free(Prep* p) {
    snd_free(&p->snd);
    free(p->edges);
    mot_free(&p->mot);
    memset(p, 0, sizeof *p);
}

static bool pair_method(const MocapSyncInput* ia, const Prep* pa, const MocapSyncInput* ib, const Prep* pb, int method,
                        const MocapSyncOptions* o, MocapSyncEstimate* e) {
    switch (method) {
    case MOCAP_SYNC_AUDIO: return pair_audio(&pa->snd, &pb->snd, o, e);
    case MOCAP_SYNC_IMAGE: return pair_flash(ia, pa->edges, pa->ne, ib, pb->edges, pb->ne, o, e);
    case MOCAP_SYNC_MOTION: return pair_motion(ia, &pa->mot, ib, &pb->mot, o, e);
    default: est_none(e, method); return false;
    }
}

bool mocap_sync_pair(const MocapSyncInput* a, const MocapSyncInput* b, int method, const MocapSyncOptions* opt,
                     MocapSyncEstimate* out) {
    MocapSyncOptions def;
    if (!opt) mocap_sync_default_options(&def), opt = &def;
    Prep pa = { 0 }, pb = { 0 };
    prep_method(a, opt, method, &pa), prep_method(b, opt, method, &pb);
    bool ok = pair_method(a, &pa, b, &pb, method, opt, out);
    prep_free(&pa), prep_free(&pb);
    return ok;
}

bool mocap_sync_run(const MocapSyncInput* in, int count, const MocapSyncMark* marks, int mark_count,
                    const MocapSyncOptions* opt, MocapSyncResult* out) {
    memset(out, 0, sizeof *out);
    if (count < 1) return false;
    if (count > MOCAP_SYNC_MAX_SOURCES) count = MOCAP_SYNC_MAX_SOURCES;
    MocapSyncOptions def;
    if (!opt) mocap_sync_default_options(&def), opt = &def;
    double t_start = now_ms();
    out->count = count;
    Prep* prep = calloc(count, sizeof(Prep));
    if (!prep) return false;
    for (int m = MOCAP_SYNC_AUDIO; m <= MOCAP_SYNC_MOTION; m++) {
        if (!(opt->methods & (1u << m))) continue;
        double t0 = now_ms();
        for (int i = 0; i < count; i++) prep_method(&in[i], opt, m, &prep[i]);
        out->ms_method[m] += now_ms() - t0;
    }
    // every pair, every method; the best per pair
    for (int i = 0; i < count; i++)
        for (int j = i + 1; j < count; j++) {
            MocapSyncEstimate* best = &out->best[i][j];
            est_none(best, MOCAP_SYNC_NONE);
            for (int m = MOCAP_SYNC_AUDIO; m <= MOCAP_SYNC_MOTION; m++) {
                MocapSyncEstimate* e = &out->pair[i][j][m];
                est_none(e, m);
                if (!(opt->methods & (1u << m))) continue;
                double t0 = now_ms();
                pair_method(&in[i], &prep[i], &in[j], &prep[j], m, opt, e);
                out->ms_method[m] += now_ms() - t0;
            }
            // the most precise of the trusted methods (residual over the points used), else the most confident
            for (int m = MOCAP_SYNC_AUDIO; m <= MOCAP_SYNC_MOTION; m++) {
                const MocapSyncEstimate* e = &out->pair[i][j][m];
                if (!e->ok) continue;
                bool trusted = e->confidence >= 0.3f, best_trusted = best->method && best->confidence >= 0.3f;
                double pe = e->residual_ms / sqrt(e->used > 0 ? e->used : 1);
                double pb = best->residual_ms / sqrt(best->used > 0 ? best->used : 1);
                if (!best->method || (trusted && !best_trusted) ||
                    (trusted == best_trusted && (trusted ? pe < pb : e->confidence > best->confidence)))
                    *best = *e;
            }
            // two methods that agree to a frame: more sure
            double t0, t1;
            source_range(&in[i], &t0, &t1);
            double fi = fmin(frame_interval(in[i].src), frame_interval(in[j].src));
            for (int m = MOCAP_SYNC_AUDIO; m <= MOCAP_SYNC_MOTION && best->method; m++) {
                const MocapSyncEstimate* e = &out->pair[i][j][m];
                if (m == best->method || !e->ok || e->confidence < 0.1f) continue;
                if (map_diff(best, e, t0, t1) < fi)
                    best->confidence = 1 - (1 - best->confidence) * (1 - e->confidence);
            }
            // manual marks: kept unless an automatic estimate agrees with them (then it is confirmed)
            if (marks && mark_count > 0) {
                double tm = now_ms();
                MocapSyncEstimate* e = &out->pair[i][j][MOCAP_SYNC_MANUAL];
                if (pair_manual(marks, mark_count, i, j, best->method ? best : NULL, opt, e)) {
                    bool agree = false;
                    for (int m = MOCAP_SYNC_AUDIO; m <= MOCAP_SYNC_MOTION; m++) {
                        const MocapSyncEstimate* a = &out->pair[i][j][m];
                        if (!a->ok || a->confidence < 0.3f) continue;
                        double worst = 0;
                        for (int k = 0; k < mark_count; k++) {
                            if (marks[k].source != i) continue;
                            double d = fabs((a->offset + a->scale * marks[k].t) - (e->offset + e->scale * marks[k].t));
                            if (d > worst) worst = d;
                        }
                        if (worst <= 0.15 && (!agree || a->confidence > best->confidence)) {
                            *best = *a;
                            agree = true;
                        }
                    }
                    if (agree) best->confirmed = true, best->confidence = fmaxf(best->confidence, 0.95f);
                    else *best = *e;
                }
                out->ms_method[MOCAP_SYNC_MANUAL] += now_ms() - tm;
            }
            // the same map read the other way (j -> i), for the tree
            out->best[j][i] = *best;
            if (best->ok) {
                out->best[j][i].offset = -best->offset / best->scale;
                out->best[j][i].scale = 1 / best->scale;
            }
        }
    for (int i = 0; i < count; i++) prep_free(&prep[i]);
    free(prep);
    // the reference: asked for, or the best connected
    int ref = opt->reference;
    if (ref < 0 || ref >= count) {
        double bs = -1;
        for (int i = 0; i < count; i++) {
            double s = 0;
            for (int j = 0; j < count; j++)
                if (j != i && out->best[i][j].ok) s += out->best[i][j].confidence;
            if (s > bs + 1e-9) bs = s, ref = i;
        }
    }
    out->reference = ref;
    // maximum spanning tree from the reference (Prim on the confidences)
    for (int i = 0; i < count; i++) {
        out->offset[i] = 0, out->scale[i] = 1, out->confidence[i] = 0, out->parent[i] = -1;
        out->method[i] = MOCAP_SYNC_NONE, out->linked[i] = false;
    }
    out->linked[ref] = true, out->confidence[ref] = 1;
    for (;;) {
        int bi = -1, bp = -1;
        float bc = -1;
        for (int p = 0; p < count; p++) {
            if (!out->linked[p]) continue;
            for (int i = 0; i < count; i++) {
                if (out->linked[i] || i == p) continue;
                const MocapSyncEstimate* e = &out->best[i][p];
                if (!e->ok || e->confidence < opt->min_confidence) continue;
                float c = out->confidence[p] * e->confidence;
                if (c > bc) bc = c, bi = i, bp = p;
            }
        }
        if (bi < 0) break;
        const MocapSyncEstimate* e = &out->best[bi][bp]; // t_p = a + b t_i
        out->offset[bi] = out->offset[bp] + out->scale[bp] * e->offset;
        out->scale[bi] = out->scale[bp] * e->scale;
        out->confidence[bi] = bc;
        out->parent[bi] = bp;
        out->method[bi] = e->method;
        out->linked[bi] = true;
    }
    out->ms_total = now_ms() - t_start;
    return true;
}

void mocap_sync_apply(const MocapSyncResult* r, MocapSource* s, int count) {
    for (int i = 0; i < count && i < r->count; i++) {
        s[i].sync_offset = r->offset[i];
        s[i].sync_scale = r->scale[i];
        s[i].sync_confidence = r->linked[i] ? r->confidence[i] : 0.0f;
    }
}

// --- Helpers -----------------------------------------------------------------------------------------------------------
float mocap_sync_luma(const uint8_t* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return 0;
    double s = 0;
    int64_t n = 0;
    for (int y = 0; y < h; y += 2)
        for (int x = 0; x < w; x += 2) {
            const uint8_t* p = rgba + ((size_t)y * w + x) * 4;
            s += 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
            n++;
        }
    return (float)(s / (255.0 * n));
}

bool mocap_sync_luma_from_video(const char* path, int kind, int count, float* out) {
    for (int k = 0; k < count; k++) {
        int w = 0, h = 0;
        uint8_t* px = video_in_read_rgba(path, kind, k + 1, &w, &h);
        if (!px) return false;
        out[k] = mocap_sync_luma(px, w, h);
        free(px);
    }
    return true;
}

bool mocap_sync_load_audio(const char* path, float** mono, int64_t* frames, int* rate, char* err, size_t cap) {
    *mono = NULL, *frames = 0, *rate = 0;
    AudioPcm p = { 0 };
    if (!audio_decode_file(path, &p, err, cap)) return false;
    *mono = mono_mix(p.data, p.frames, p.channels);
    *frames = p.frames, *rate = p.rate;
    audio_pcm_free(&p);
    return *mono != NULL;
}

double mocap_sync_snap_mark(const MocapSyncInput* in, double t, double radius) {
    if (in->audio && in->audio_rate > 0) {
        int ch = in->audio_channels > 0 ? in->audio_channels : 1, R = in->audio_rate, blk = R / 1000;
        if (blk < 1) blk = 1;
        int64_t a = (int64_t)((t - radius - in->audio_start) * R), b = (int64_t)((t + radius - in->audio_start) * R);
        if (a < 0) a = 0;
        if (b > in->audio_frames) b = in->audio_frames;
        int nb = (int)((b - a) / blk);
        if (nb >= 12) {
            double* le = malloc(sizeof(double) * nb);
            if (le) {
                for (int i = 0; i < nb; i++) {
                    double e = 0;
                    for (int64_t k = a + (int64_t)i * blk; k < a + (int64_t)(i + 1) * blk; k++)
                        for (int c = 0; c < ch; c++) e += (double)in->audio[k * ch + c] * in->audio[k * ch + c];
                    le[i] = log10(e / (blk * ch) + 1e-12);
                }
                int bi = -1;
                double bv = 0.5; // at least 5 dB over the 5 ms before
                for (int i = 5; i < nb; i++) {
                    double before = 0;
                    for (int j = i - 5; j < i; j++) before += le[j];
                    double rise = le[i] - before / 5;
                    if (rise > bv) bv = rise, bi = i;
                }
                free(le);
                if (bi >= 0) return in->audio_start + (double)(a + (int64_t)bi * blk) / R;
            }
        }
    }
    Edge* e = NULL;
    int ne = luma_edges(in, 1.0f, &e);
    double best = t, bd = radius;
    for (int i = 0; i < ne; i++)
        if (fabs(e[i].t - t) <= bd) bd = fabs(e[i].t - t), best = e[i].t;
    free(e);
    return best;
}
