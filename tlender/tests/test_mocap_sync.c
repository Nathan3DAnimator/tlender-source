// Mocap by video, MC2 (`tlender_tests mocap-sync`): the sources' clocks put together by mocap_sync.h. One synthetic
// take (a scene with sound, lights and an actor moving) recorded by four sources that started at different times,
// with clocks that drift (hundreds of ppm), at 24, 30 and 60 fps, two of them with a variable frame rate (a phone):
//   - phone   30 fps variable, sound 48 kHz, the actor's 2D points           (T = t)
//   - webcam  30 fps,          sound 44.1 kHz (through a WAV file), brightness
//   - drone   24 fps,          sound buried in propeller noise, points from a flying camera
//   - camera  60 fps variable, points, brightness
// and three AVI files (MJPEG, 24 / 30 / 60 fps) whose brightness is read back by video_in. Every method is checked
// pair by pair against the truth (error < 1/2 frame of the faster source of the pair), then the whole run (the
// automatic choice: the drone by movement, the webcam by sound), the manual marks, an unrelated source left out, the
// mark snapped to the clap, and the times.
#include "audio.h"
#include "imageout.h"
#include "io_common.h"
#include "mocap_sync.h"
#include "video_in.h"
#include "videoout.h"

#define MS_SCENE_RATE 48000
#define MS_T0 (-10.0) // the scene's sound covers take time -10..70 s
#define MS_T1 70.0
#define MS_JOINTS 17

static uint32_t ms_rng = 1;
static double ms_uniform(void) { // 0..1
    uint32_t x = ms_rng;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    ms_rng = x ? x : 0x2545f491u;
    return (ms_rng >> 8) * (1.0 / 16777216.0);
}
static double ms_gauss(void) {
    double u = ms_uniform() + 1e-12, v = ms_uniform();
    return sqrt(-2 * log(u)) * cos(2 * 3.14159265358979 * v);
}

// --- The scene ---------------------------------------------------------------------------------------------------------
typedef struct MsScene {
    float* snd; // take time MS_T0.. at MS_SCENE_RATE
    int64_t n;
    double pulse_t[10], pulse_d[10]; // lights on
    int pulses;
    double flash_t[3];               // 3 ms photo flashes
    int flashes;
    double clap_t[32];
    int claps;
    // the actor: per joint a base offset and 6 swings on 3 axes
    float base[MS_JOINTS][3], amp[MS_JOINTS][6][3], freq[MS_JOINTS][6], phase[MS_JOINTS][6];
    float act_f[6], act_p[6];
    double jump_t[8];
} MsScene;

static float ms_snd_at(const MsScene* s, double T) { // Catmull-Rom
    double pos = (T - MS_T0) * MS_SCENE_RATE;
    int64_t i = (int64_t)floor(pos);
    if (i < 1 || i + 2 >= s->n) return 0;
    double f = pos - i, p0 = s->snd[i - 1], p1 = s->snd[i], p2 = s->snd[i + 1], p3 = s->snd[i + 2];
    return (float)(p1 + 0.5 * f * (p2 - p0 + f * (2 * p0 - 5 * p1 + 4 * p2 - p3 + f * (3 * (p1 - p2) + p3 - p0))));
}

static bool ms_scene_build(MsScene* s, uint32_t seed, const float* extra, int64_t extra_n) {
    memset(s, 0, sizeof *s);
    ms_rng = seed;
    s->n = (int64_t)((MS_T1 - MS_T0) * MS_SCENE_RATE);
    s->snd = calloc((size_t)s->n, sizeof(float));
    if (!s->snd) return false;
    // speech-like: band-passed noise (RBJ, 1 kHz, Q 0.7) with syllables, in talk segments of 1..4 s
    double w0 = 2 * 3.14159265358979 * 1000 / MS_SCENE_RATE, al = sin(w0) / (2 * 0.7);
    double b0 = al, b2 = -al, a0 = 1 + al, a1 = -2 * cos(w0), a2 = 1 - al;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0, seg_end = 0;
    bool talk = false;
    double syl_rate = 4.3, syl_ph = 0;
    for (int64_t i = 0; i < s->n; i++) {
        double T = MS_T0 + (double)i / MS_SCENE_RATE;
        if (T >= seg_end) talk = ms_uniform() < 0.65, seg_end = T + 1 + 3 * ms_uniform(), syl_rate = 3 + 3 * ms_uniform();
        double x = ms_gauss();
        double y = (b0 * x + b2 * x2 - a1 * y1 - a2 * y2) / a0;
        x2 = x1, x1 = x, y2 = y1, y1 = y;
        syl_ph += syl_rate / MS_SCENE_RATE;
        double env = talk ? pow(fmax(0, sin(2 * 3.14159265358979 * syl_ph)), 2) : 0.02;
        s->snd[i] = (float)(0.25 * env * y);
    }
    // claps every 2.5..6 s
    for (double T = MS_T0 + 1; T < MS_T1 - 1 && s->claps < 32; T += 2.5 + 3.5 * ms_uniform()) {
        s->clap_t[s->claps++] = T;
        int64_t i0 = (int64_t)((T - MS_T0) * MS_SCENE_RATE);
        for (int k = 0; k < MS_SCENE_RATE / 5 && i0 + k < s->n; k++)
            s->snd[i0 + k] += (float)(0.6 * exp(-k / (0.03 * MS_SCENE_RATE)) * ms_gauss());
    }
    // the repository's test sound at 6 places
    for (int r = 0; extra && r < 6; r++) {
        int64_t i0 = (int64_t)((5 + 10 * r + 3 * ms_uniform() - MS_T0) * MS_SCENE_RATE);
        for (int64_t k = 0; k < extra_n && i0 + k < s->n; k++) s->snd[i0 + k] += 0.5f * extra[k];
    }
    // lights: 9 pulses (0.25..1 s) and 2 flashes over the take
    for (int p = 0; p < 9; p++) {
        s->pulse_t[p] = -3 + 5 * p + 2.5 * ms_uniform();
        s->pulse_d[p] = 0.25 + 0.75 * ms_uniform();
    }
    s->pulses = 9;
    s->flash_t[0] = 9.37, s->flash_t[1] = 27.81;
    s->flashes = 2;
    // the actor
    static const float body[MS_JOINTS][3] = {
        { 0, 1.0f, 0 },     { 0, 1.3f, 0 },     { 0, 1.55f, 0 },    { 0, 1.7f, 0 },  // hips, spine, neck, head
        { -0.2f, 1.45f, 0 }, { -0.45f, 1.45f, 0 }, { -0.7f, 1.45f, 0 }, // left arm
        { 0.2f, 1.45f, 0 }, { 0.45f, 1.45f, 0 }, { 0.7f, 1.45f, 0 },     // right arm
        { -0.1f, 0.95f, 0 }, { -0.1f, 0.5f, 0 }, { -0.1f, 0.05f, 0.1f },  // left leg
        { 0.1f, 0.95f, 0 }, { 0.1f, 0.5f, 0 }, { 0.1f, 0.05f, 0.1f },     // right leg
        { 0, 1.75f, 0.1f },                                               // nose
    };
    static const float limb[MS_JOINTS] = { 0.1f, 0.1f, 0.1f, 0.15f, 0.15f, 0.5f, 1, 0.15f, 0.5f, 1, 0.1f, 0.5f, 0.8f,
                                           0.1f, 0.5f, 0.8f, 0.15f };
    for (int j = 0; j < MS_JOINTS; j++) {
        memcpy(s->base[j], body[j], sizeof body[j]);
        for (int m = 0; m < 6; m++) {
            for (int a = 0; a < 3; a++) s->amp[j][m][a] = (float)(limb[j] * 0.12 * ms_gauss());
            s->freq[j][m] = (float)(0.2 + 2.8 * ms_uniform());
            s->phase[j][m] = (float)(6.283 * ms_uniform());
        }
    }
    for (int m = 0; m < 6; m++) s->act_f[m] = (float)(0.03 + 0.1 * ms_uniform()), s->act_p[m] = (float)(6.283 * ms_uniform());
    for (int k = 0; k < 8; k++) s->jump_t[k] = -5 + 9 * k + 4 * ms_uniform();
    return true;
}

static double ms_bright(const MsScene* s, double T) {
    double b = 0.30 + 0.04 * sin(0.4 * T);
    for (int p = 0; p < s->pulses; p++)
        if (T >= s->pulse_t[p] && T < s->pulse_t[p] + s->pulse_d[p]) b += 0.30;
    for (int f = 0; f < s->flashes; f++)
        if (T >= s->flash_t[f] && T < s->flash_t[f] + 0.003) b += 3.0;
    return b;
}

// The mean brightness a camera sees in a frame centered on take time Tc, exposing for e seconds of take time.
static double ms_exposure(const MsScene* s, double Tc, double e) {
    double sum = 0;
    for (int k = 0; k < 400; k++) sum += ms_bright(s, Tc - 0.5 * e + e * (k + 0.5) / 400);
    return sum / 400;
}

static void ms_actor(const MsScene* s, double T, float out[MS_JOINTS][3]) {
    double rx = 2 * sin(0.11 * T), rz = 1.5 * sin(0.07 * T + 1), yaw = 0.6 * sin(0.05 * T);
    double ry = 0;
    for (int k = 0; k < 8; k++) ry += 0.3 * exp(-pow((T - s->jump_t[k]) / 0.15, 2));
    double act[6];
    for (int m = 0; m < 6; m++) act[m] = 0.55 + 0.45 * sin(2 * 3.14159265358979 * s->act_f[m] * T + s->act_p[m]);
    double c = cos(yaw), sn = sin(yaw);
    for (int j = 0; j < MS_JOINTS; j++) {
        double p[3] = { s->base[j][0], s->base[j][1], s->base[j][2] };
        for (int m = 0; m < 6; m++) {
            double w = act[m] * sin(2 * 3.14159265358979 * s->freq[j][m] * T + s->phase[j][m]);
            for (int a = 0; a < 3; a++) p[a] += s->amp[j][m][a] * w;
        }
        out[j][0] = (float)(rx + c * p[0] + sn * p[2]);
        out[j][1] = (float)(ry + p[1]);
        out[j][2] = (float)(rz - sn * p[0] + c * p[2]);
    }
}

// --- The sources -------------------------------------------------------------------------------------------------------
typedef enum { MS_CAM_FRONT, MS_CAM_SIDE, MS_CAM_DRONE } MsCamKind;

typedef struct MsSrc {
    MocapSource src;
    double o, s;      // truth: T = o + s t
    float* audio;
    int64_t audio_n;
    int audio_rate;
    float* luma;
    float* pts;
    float* conf;
} MsSrc;

static void ms_src_free(MsSrc* m) {
    free(m->src.frame_time), free(m->audio), free(m->luma), free(m->pts), free(m->conf);
    memset(m, 0, sizeof *m);
}

static void ms_times(MsSrc* m, double fps, double dur, double jitter, double drop) {
    int cap = (int)(dur * fps * 1.5) + 4, n = 0;
    double* t = malloc(sizeof(double) * cap), I = 1 / fps, now = 0;
    while (now <= dur && n < cap) {
        t[n++] = now;
        now += I * (1 + jitter * (2 * ms_uniform() - 1));
        if (ms_uniform() < drop) now += I;
    }
    m->src.frame_time = t, m->src.frame_count = n, m->src.fps_nominal = fps;
    m->src.width = 1920, m->src.height = 1080;
}

// The source's microphone: the scene at its clock, a small echo of its room, its own noise; a drone adds propeller
// harmonics (190 Hz wandering 3 %, 10 harmonics) and wind, `drone` times as loud as the scene's sound.
static void ms_record(const MsScene* sc, MsSrc* m, int rate, double dur, double gain, double echo, double noise,
                      double drone) {
    m->audio_rate = rate;
    m->audio_n = (int64_t)(dur * rate);
    m->audio = malloc(sizeof(float) * (size_t)m->audio_n);
    double ph = 0, wind = 0, hph[10];
    for (int h = 0; h < 10; h++) hph[h] = 6.283 * ms_uniform();
    for (int64_t n = 0; n < m->audio_n; n++) {
        double t = (double)n / rate, T = m->o + m->s * t;
        double v = gain * (ms_snd_at(sc, T) + 0.35 * ms_snd_at(sc, T - echo)) + noise * ms_gauss();
        if (drone > 0) {
            double f0 = 190 * (1 + 0.03 * sin(0.3 * t));
            ph += 2 * 3.14159265358979 * f0 / rate;
            double pr = 0;
            for (int h = 0; h < 10; h++) pr += 0.5 / pow(h + 1, 0.7) * sin((h + 1) * ph + hph[h]);
            wind = 0.98 * wind + 0.02 * ms_gauss();
            v += drone * 0.1 * (pr + 3 * wind);
        }
        m->audio[n] = (float)v;
    }
}

static void ms_cam(MsCamKind kind, double T, const float root[3], double pos[3], double tgt[3]) {
    if (kind == MS_CAM_FRONT) pos[0] = 0, pos[1] = 1.5, pos[2] = 7, tgt[0] = 0, tgt[1] = 1, tgt[2] = 0;
    else if (kind == MS_CAM_SIDE) pos[0] = 6, pos[1] = 1.6, pos[2] = 2, tgt[0] = 0, tgt[1] = 1, tgt[2] = 0;
    else {
        pos[0] = 9 * cos(0.05 * T) + 0.02 * sin(43 * T), pos[1] = 4 + 0.3 * sin(0.2 * T) + 0.02 * sin(37 * T);
        pos[2] = 9 * sin(0.05 * T) + 0.02 * cos(41 * T);
        tgt[0] = root[0], tgt[1] = 1, tgt[2] = root[2];
    }
}

static void ms_points(const MsScene* sc, MsSrc* m, MsCamKind kind, double noise_px) {
    int F = m->src.frame_count;
    m->pts = malloc(sizeof(float) * (size_t)F * MS_JOINTS * 2);
    m->conf = malloc(sizeof(float) * (size_t)F * MS_JOINTS);
    double occl = 5 + 20 * ms_uniform(); // two seconds where the left arm and leg are hidden
    for (int k = 0; k < F; k++) {
        double T = m->o + m->s * m->src.frame_time[k];
        float J[MS_JOINTS][3];
        ms_actor(sc, T, J);
        double pos[3], tgt[3], fw[3], rt[3], up[3];
        ms_cam(kind, T, J[0], pos, tgt);
        for (int a = 0; a < 3; a++) fw[a] = tgt[a] - pos[a];
        double l = sqrt(fw[0] * fw[0] + fw[1] * fw[1] + fw[2] * fw[2]);
        for (int a = 0; a < 3; a++) fw[a] /= l;
        rt[0] = -fw[2], rt[1] = 0, rt[2] = fw[0]; // fw x (0,1,0)
        l = sqrt(rt[0] * rt[0] + rt[2] * rt[2]), rt[0] /= l, rt[2] /= l;
        up[0] = rt[1] * fw[2] - rt[2] * fw[1], up[1] = rt[2] * fw[0] - rt[0] * fw[2], up[2] = rt[0] * fw[1] - rt[1] * fw[0];
        for (int j = 0; j < MS_JOINTS; j++) {
            double d[3] = { J[j][0] - pos[0], J[j][1] - pos[1], J[j][2] - pos[2] };
            double x = d[0] * rt[0] + d[1] * rt[1] + d[2] * rt[2], y = d[0] * up[0] + d[1] * up[1] + d[2] * up[2];
            double z = d[0] * fw[0] + d[1] * fw[1] + d[2] * fw[2];
            float* q = m->pts + ((size_t)k * MS_JOINTS + j) * 2;
            q[0] = (float)(960 + 1100 * x / z + noise_px * ms_gauss());
            q[1] = (float)(540 - 1100 * y / z + noise_px * ms_gauss());
            bool hidden = ms_uniform() < 0.05 || (T > occl && T < occl + 2 && (j == 4 || j == 5 || j == 6 || j == 10 || j == 11 || j == 12));
            m->conf[(size_t)k * MS_JOINTS + j] = hidden ? 0.0f : (float)(0.6 + 0.4 * ms_uniform());
        }
    }
}

static void ms_luma(const MsScene* sc, MsSrc* m, double exposure) {
    int F = m->src.frame_count;
    m->luma = malloc(sizeof(float) * F);
    for (int k = 0; k < F; k++) {
        double I = k + 1 < F ? m->src.frame_time[k + 1] - m->src.frame_time[k] : m->src.frame_time[k] - m->src.frame_time[k - 1];
        double T = m->o + m->s * m->src.frame_time[k];
        m->luma[k] = (float)(0.7 * ms_exposure(sc, T, m->s * exposure * I) + 0.002 * ms_gauss());
    }
}

static MocapSyncInput ms_input(const MsSrc* m) {
    MocapSyncInput in = { 0 };
    in.src = &m->src;
    in.audio = m->audio, in.audio_frames = m->audio_n, in.audio_channels = 1, in.audio_rate = m->audio_rate;
    in.luma = m->luma;
    in.points = m->pts, in.point_conf = m->conf, in.point_count = m->pts ? MS_JOINTS : 0;
    return in;
}

static double ms_dur(const MsSrc* m) { return m->src.frame_time[m->src.frame_count - 1]; }
static double ms_half_frame(const MsSrc* a, const MsSrc* b) {
    return 0.5 / fmax(a->src.fps_nominal, b->src.fps_nominal);
}

// Largest error of an estimated map a -> b over a's frames.
static double ms_pair_err(const MocapSyncEstimate* e, const MsSrc* a, const MsSrc* b) {
    double worst = 0;
    for (int k = 0; k < a->src.frame_count; k += 7) {
        double t = a->src.frame_time[k], truth = (a->o + a->s * t - b->o) / b->s;
        double d = fabs(e->offset + e->scale * t - truth);
        if (d > worst) worst = d;
    }
    return worst;
}

static void ms_check_pair(const char* name, const MsSrc* a, const MsSrc* b, int method, const MocapSyncOptions* o,
                          bool must) {
    MocapSyncInput ia = ms_input(a), ib = ms_input(b);
    MocapSyncEstimate e;
    double t0 = tl_time_seconds();
    bool ok = mocap_sync_pair(&ia, &ib, method, o, &e);
    double ms = (tl_time_seconds() - t0) * 1000, err = ok ? ms_pair_err(&e, a, b) : 1e9, hf = ms_half_frame(a, b);
    double truth_drift = (a->s / b->s - 1) * 1e6;
    printf("  %-28s %-6s ok=%d conf=%.2f erro máx=%6.2f ms (1/2 quadro=%.1f) deriva=%+7.1f ppm (verdade %+7.1f) "
           "usados=%d/%d resíduo=%.2f ms  %.0f ms\n",
           name, mocap_sync_method_id(method), ok, e.confidence, err * 1000, hf * 1000, (e.scale - 1) * 1e6,
           truth_drift, e.used, e.tried, e.residual_ms, ms);
    if (must) {
        CHECK(ok, "mocap-sync %s (%s): não sincronizou", name, mocap_sync_method_id(method));
        CHECK(err < hf, "mocap-sync %s (%s): erro %.2f ms >= meio quadro %.2f ms", name, mocap_sync_method_id(method),
              err * 1000, hf * 1000);
        CHECK(e.confidence >= 0.3f, "mocap-sync %s (%s): confiança baixa %.2f", name, mocap_sync_method_id(method),
              e.confidence);
    }
}

// --- The AVI files: brightness read back through video_in --------------------------------------------------------------
static bool ms_write_avi(const MsScene* sc, const char* path, MsSrc* m, double fps, double dur, double exposure) {
    const int W = 96, H = 64;
    ms_times(m, fps, dur, 0, 0);
    for (int k = 0; k < m->src.frame_count; k++) m->src.frame_time[k] = k / fps; // a constant rate: the file's
    OutputSettings os;
    output_settings_default(&os);
    os.video_container = VID_AVI, os.video_codec = VCODEC_MJPEG, os.video_quality = VQ_HIGH;
    char err[256] = "";
    VideoWriter* v = video_open(path, &os, W, H, fps, err, sizeof err);
    if (!v) {
        printf("  (AVI não gravado: %s)\n", err);
        return false;
    }
    uint8_t* px = malloc((size_t)W * H * 4);
    bool ok = px != NULL;
    for (int k = 0; ok && k < m->src.frame_count; k++) {
        double T = m->o + m->s * m->src.frame_time[k];
        double b = ms_exposure(sc, T, m->s * exposure / fps);
        int sq = (int)(40 + 30 * sin(T));
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                double p = 0.75 + 0.25 * (((x / 8) + (y / 8)) & 1);
                if (x >= sq && x < sq + 16 && y >= 24 && y < 40) p = 0.3;
                uint8_t* q = px + ((size_t)y * W + x) * 4;
                q[0] = (uint8_t)lrint(fmin(1, b * p) * 255), q[1] = (uint8_t)lrint(fmin(1, b * p * 0.95) * 255);
                q[2] = (uint8_t)lrint(fmin(1, b * p * 0.9) * 255), q[3] = 255;
            }
        ok = video_write_frame(v, px, err, sizeof err);
    }
    free(px);
    ok = video_close(v, err, sizeof err) && ok;
    if (!ok) return false;
    m->luma = malloc(sizeof(float) * m->src.frame_count);
    const VideoInfo* info = video_info(path, VIDEO_MOVIE);
    CHECK(info && info->frame_count == m->src.frame_count, "mocap-sync: AVI %s com %d quadros (esperado %d)", path,
          info ? info->frame_count : -1, m->src.frame_count);
    return mocap_sync_luma_from_video(path, VIDEO_MOVIE, m->src.frame_count, m->luma);
}

static void test_mocap_sync_all(void) {
    printf("\n=== mocap-sync (MC2: sincronia por som, brilho, movimento e marcas) ===\n");
    double t_all = tl_time_seconds();
    char dir[512];
    snprintf(dir, sizeof dir, "mocap_sync_tmp");
    io_make_dir(dir);
    // the repository's test sound (decoded by Media Foundation, as a movie's sound would be)
    char path[1024], err[256] = "";
    snprintf(path, sizeof path, "%s/tests/data/audio/stereo.mp3", TLENDER_SOURCE_DIR);
    float* extra = NULL;
    int64_t extra_n = 0;
    int extra_rate = 0;
    bool got_extra = mocap_sync_load_audio(path, &extra, &extra_n, &extra_rate, err, sizeof err);
    CHECK(got_extra && extra_n > 1000, "mocap-sync: som do repositório não lido (%s)", err);
    float* extra48 = NULL;
    int64_t extra48_n = 0;
    if (got_extra) audio_resample(extra, extra_n, 1, extra_rate, MS_SCENE_RATE, &extra48, &extra48_n);
    static MsScene sc;
    double t0 = tl_time_seconds();
    ms_scene_build(&sc, 0xC0FFEEu, extra48, extra48_n);
    // the four sources (truth: T = o + s t)
    static MsSrc phone, webcam, drone, cam60, drone_ok, drone_mid, other;
    phone.o = 0, phone.s = 1;
    webcam.o = 2.5, webcam.s = 1 + 300e-6;
    drone.o = -4.25, drone.s = 1 - 700e-6;
    cam60.o = 1.1, cam60.s = 1 + 150e-6;
    drone_ok = drone, drone_mid = drone;
    ms_rng = 77;
    ms_times(&phone, 30, 45, 0.2, 0.02);
    ms_times(&webcam, 30, 40, 0, 0);
    ms_times(&drone, 24, 42, 0, 0);
    ms_times(&drone_ok, 24, 42, 0, 0);
    ms_times(&drone_mid, 24, 42, 0, 0);
    ms_times(&cam60, 60, 38, 0.1, 0.01);
    ms_record(&sc, &phone, 48000, 45, 1.0, 0.017, 0.003, 0);
    ms_record(&sc, &webcam, 44100, 40, 0.7, 0.029, 0.005, 0);
    ms_record(&sc, &drone, 48000, 42, 0.005, 0.011, 0.003, 3.0);  // far: the scene ~55 dB under the propellers
    ms_record(&sc, &drone_mid, 48000, 42, 0.15, 0.011, 0.003, 3.0); // the scene ~25 dB under them
    ms_record(&sc, &drone_ok, 48000, 42, 0.3, 0.011, 0.003, 0.5);   // close: noisy but usable
    ms_points(&sc, &phone, MS_CAM_FRONT, 1.0);
    ms_points(&sc, &drone, MS_CAM_DRONE, 1.5);
    ms_points(&sc, &cam60, MS_CAM_SIDE, 1.0);
    ms_luma(&sc, &webcam, 1.0);
    ms_luma(&sc, &cam60, 0.5); // a 180° shutter
    printf("  cena e 6 fontes sintéticas geradas em %.0f ms\n", (tl_time_seconds() - t0) * 1000);
    // the webcam's sound through a WAV file (audio_write_wav / audio_decode_file)
    snprintf(path, sizeof path, "%s/webcam.wav", dir);
    bool wav = audio_write_wav(path, webcam.audio, webcam.audio_n, 1, 44100, AUDIO_WAV_S16, err, sizeof err);
    CHECK(wav, "mocap-sync: WAV da webcam não gravado (%s)", err);
    if (wav) {
        float* back = NULL;
        int64_t nb = 0;
        int rb = 0;
        bool ok = mocap_sync_load_audio(path, &back, &nb, &rb, err, sizeof err);
        CHECK(ok && nb == webcam.audio_n && rb == 44100, "mocap-sync: WAV da webcam relido errado");
        if (ok) free(webcam.audio), webcam.audio = back, webcam.audio_n = nb;
    }

    MocapSyncOptions opt;
    mocap_sync_default_options(&opt);
    printf(" -- pares, método por método (erro máximo ao longo do take contra a verdade):\n");
    ms_check_pair("webcam -> celular", &webcam, &phone, MOCAP_SYNC_AUDIO, &opt, true);
    ms_check_pair("drone (perto) -> celular", &drone_ok, &phone, MOCAP_SYNC_AUDIO, &opt, true);
    ms_check_pair("drone (hélice alta) -> cel.", &drone_mid, &phone, MOCAP_SYNC_AUDIO, &opt, true);
    {
        MocapSyncOptions no = opt;
        no.notch_tones = false, no.band_lo = 20, no.band_hi = 8000;
        ms_check_pair("  o mesmo sem filtro de hélice", &drone_mid, &phone, MOCAP_SYNC_AUDIO, &no, false);
    }
    ms_check_pair("drone (longe) -> celular", &drone, &phone, MOCAP_SYNC_AUDIO, &opt, false);
    ms_check_pair("drone -> celular", &drone, &phone, MOCAP_SYNC_MOTION, &opt, true);
    ms_check_pair("câmera 60 -> celular", &cam60, &phone, MOCAP_SYNC_MOTION, &opt, true);
    ms_check_pair("câmera 60 -> drone", &cam60, &drone, MOCAP_SYNC_MOTION, &opt, true);
    ms_check_pair("câmera 60 -> webcam", &cam60, &webcam, MOCAP_SYNC_IMAGE, &opt, true);

    // the far drone's sound alone is not trusted
    {
        MocapSyncInput a = ms_input(&drone), b = ms_input(&phone);
        MocapSyncEstimate e;
        bool ok = mocap_sync_pair(&a, &b, MOCAP_SYNC_AUDIO, &opt, &e);
        double err_s = ok ? ms_pair_err(&e, &drone, &phone) : 1e9;
        CHECK(!ok || err_s < ms_half_frame(&drone, &phone) || e.confidence < 0.3f,
              "mocap-sync: som do drone longe errado (%.1f ms) com confiança %.2f", err_s * 1000, e.confidence);
    }

    // AVI files at 24 / 30 / 60 fps: brightness through video_in
    printf(" -- vídeos AVI (MJPEG) 24 / 30 / 60 fps, brilho lido pelo video_in:\n");
    {
        static MsSrc v30, v24, v60;
        v30.o = 0.4, v30.s = 1;
        v24.o = 2.134, v24.s = 1 + 400e-6;
        v60.o = -1.719, v60.s = 1 - 300e-6;
        char p30[600], p24[600], p60[600];
        snprintf(p30, sizeof p30, "%s/cam30.avi", dir), snprintf(p24, sizeof p24, "%s/cam24.avi", dir);
        snprintf(p60, sizeof p60, "%s/cam60.avi", dir);
        double tv = tl_time_seconds();
        bool ok = ms_write_avi(&sc, p30, &v30, 30, 40, 1.0) && ms_write_avi(&sc, p24, &v24, 24, 40, 0.5) &&
                  ms_write_avi(&sc, p60, &v60, 60, 40, 1.0);
        printf("  3 AVIs gravados e relidos em %.0f ms\n", (tl_time_seconds() - tv) * 1000);
        CHECK(ok, "mocap-sync: AVIs sintéticos");
        if (ok) {
            ms_check_pair("AVI 24 -> AVI 30", &v24, &v30, MOCAP_SYNC_IMAGE, &opt, true);
            ms_check_pair("AVI 60 -> AVI 30", &v60, &v30, MOCAP_SYNC_IMAGE, &opt, true);
            ms_check_pair("AVI 60 -> AVI 24", &v60, &v24, MOCAP_SYNC_IMAGE, &opt, true);
        }
        video_in_shutdown();
        ms_src_free(&v30), ms_src_free(&v24), ms_src_free(&v60);
    }

    // the whole run: four sources, automatic choice and reference
    printf(" -- as 4 fontes juntas (escolha automática):\n");
    {
        MsSrc* S[4] = { &phone, &webcam, &drone, &cam60 };
        const char* names[4] = { "celular", "webcam", "drone", "câmera 60" };
        MocapSyncInput in[4];
        for (int i = 0; i < 4; i++) in[i] = ms_input(S[i]);
        static MocapSyncResult r;
        bool ok = mocap_sync_run(in, 4, NULL, 0, &opt, &r);
        CHECK(ok, "mocap-sync: run");
        int ref = r.reference;
        printf("  referência: %s; tempo total %.0f ms (som %.0f, brilho %.0f, movimento %.0f)\n", names[ref], r.ms_total,
               r.ms_method[MOCAP_SYNC_AUDIO], r.ms_method[MOCAP_SYNC_IMAGE], r.ms_method[MOCAP_SYNC_MOTION]);
        for (int i = 0; i < 4; i++) {
            const MsSrc* m = S[i];
            double worst = 0;
            for (int k = 0; k < m->src.frame_count; k += 5) {
                double t = m->src.frame_time[k], truth = (m->o + m->s * t - S[ref]->o) / S[ref]->s;
                double d = fabs(r.offset[i] + r.scale[i] * t - truth);
                if (d > worst) worst = d;
            }
            double hf = 0.5 / m->src.fps_nominal;
            printf("  %-10s ligada=%d via %-6s (pai %d) conf=%.2f offset=%+.4f s escala-1=%+7.1f ppm erro máx=%.2f ms (1/2 "
                   "quadro %.1f)\n",
                   names[i], r.linked[i], mocap_sync_method_id(r.method[i]), r.parent[i], r.confidence[i], r.offset[i],
                   (r.scale[i] - 1) * 1e6, worst * 1000, hf * 1000);
            CHECK(r.linked[i], "mocap-sync: %s não ligada", names[i]);
            CHECK(worst < hf, "mocap-sync: %s com erro %.2f ms >= meio quadro", names[i], worst * 1000);
        }
        // the far drone's sound is useless: it is linked by its movement
        CHECK(r.method[2] == MOCAP_SYNC_MOTION, "mocap-sync: drone ligado por %s (esperado motion)",
              mocap_sync_method_id(r.method[2]));
        CHECK(r.best[0][1].method == MOCAP_SYNC_AUDIO, "mocap-sync: celular-webcam por %s (esperado audio)",
              mocap_sync_method_id(r.best[0][1].method));
        // into the take's sources
        MocapSource srcs[4];
        for (int i = 0; i < 4; i++) srcs[i] = S[i]->src, srcs[i].sync_scale = 0;
        mocap_sync_apply(&r, srcs, 4);
        for (int i = 0; i < 4; i++)
            CHECK(srcs[i].sync_scale == r.scale[i] && srcs[i].sync_offset == r.offset[i] &&
                      srcs[i].sync_confidence == r.confidence[i],
                  "mocap-sync: apply na fonte %d", i);
        // a fixed reference: the webcam
        MocapSyncOptions o2 = opt;
        o2.reference = 1;
        ok = mocap_sync_run(in, 4, NULL, 0, &o2, &r);
        CHECK(ok && r.reference == 1 && fabs(r.offset[1]) < 1e-12 && r.scale[1] == 1, "mocap-sync: referência fixa");
        double worst = 0;
        for (int i = 0; i < 4; i++) {
            const MsSrc* m = S[i];
            double t = ms_dur(m) * 0.5, truth = (m->o + m->s * t - webcam.o) / webcam.s;
            worst = fmax(worst, fabs(r.offset[i] + r.scale[i] * t - truth));
        }
        CHECK(worst < 0.5 / 60, "mocap-sync: referência webcam, erro %.2f ms", worst * 1000);
    }

    // manual marks: one gives the offset, two give the drift; an automatic map that agrees is confirmed
    printf(" -- marcas manuais:\n");
    {
        static MsSrc a, b;
        a.o = 0, a.s = 1, b.o = 3.5, b.s = 1 + 500e-6;
        ms_times(&a, 30, 30, 0, 0), ms_times(&b, 30, 30, 0, 0);
        MocapSyncInput in[2] = { ms_input(&a), ms_input(&b) };
        double tb1 = 5.0, ta1 = b.o + b.s * tb1, tb2 = 25.0, ta2 = b.o + b.s * tb2;
        MocapSyncMark mk[4] = { { 0, 1, ta1 }, { 1, 1, tb1 }, { 0, 2, ta2 }, { 1, 2, tb2 } };
        static MocapSyncResult r;
        mocap_sync_run(in, 2, mk, 2, &opt, &r);
        CHECK(r.linked[1] && r.method[1] == MOCAP_SYNC_MANUAL && r.reference == 0, "mocap-sync: uma marca não ligou");
        double e1 = fabs(r.offset[1] + r.scale[1] * tb1 - ta1);
        CHECK(e1 < 1e-9 && r.scale[1] == 1, "mocap-sync: uma marca, erro %.3g s, escala %.6f", e1, r.scale[1]);
        mocap_sync_run(in, 2, mk, 4, &opt, &r);
        double e2 = fmax(fabs(r.offset[1] + r.scale[1] * tb1 - ta1), fabs(r.offset[1] + r.scale[1] * tb2 - ta2));
        CHECK(e2 < 1e-9 && fabs(r.scale[1] - b.s) < 1e-9, "mocap-sync: duas marcas, erro %.3g s, escala %.6f", e2,
              r.scale[1]);
        printf("  1 marca: erro %.2g s (escala 1); 2 marcas: erro %.2g s, deriva %+.1f ppm (verdade %+.1f)\n", e1, e2,
               (r.scale[1] - 1) * 1e6, (b.s - 1) * 1e6);
        ms_src_free(&a), ms_src_free(&b);
        // a clap marked 3 frames late next to good sound: the sound's precise map is kept, confirmed
        MocapSyncInput w[2] = { ms_input(&phone), ms_input(&webcam) };
        double tw = 12.0, tp = (webcam.o + webcam.s * tw - phone.o) / phone.s;
        MocapSyncMark m2[2] = { { 0, 7, tp + 0.1 }, { 1, 7, tw } };
        MocapSyncOptions oa = opt;
        oa.methods = 1u << MOCAP_SYNC_AUDIO;
        mocap_sync_run(w, 2, m2, 2, &oa, &r);
        double ew = fabs((r.offset[1] + r.scale[1] * tw) - tp); // the webcam's tw on the phone's clock
        CHECK(r.method[1] == MOCAP_SYNC_AUDIO && r.best[0][1].confirmed && ew < 0.5 / 30,
              "mocap-sync: marca 100 ms fora não foi confirmada pelo som (método %s, erro %.1f ms)",
              mocap_sync_method_id(r.method[1]), ew * 1000);
        printf("  marca 100 ms fora + som: método %s, confirmada=%d, erro %.2f ms\n", mocap_sync_method_id(r.method[1]),
               r.best[0][1].confirmed, ew * 1000);
        // snap: the mark moved to the clap's onset
        MocapSyncInput pi = ms_input(&phone);
        double clap = -1;
        for (int c = 0; c < sc.claps; c++)
            if (sc.clap_t[c] > 8 && sc.clap_t[c] < 40) {
                clap = sc.clap_t[c];
                break;
            }
        double t_clap = (clap - phone.o) / phone.s, snapped = mocap_sync_snap_mark(&pi, t_clap + 0.08, 0.25);
        printf("  palma marcada 80 ms depois: movida para %+.2f ms da palma\n", (snapped - t_clap) * 1000);
        CHECK(fabs(snapped - t_clap) < 0.003, "mocap-sync: snap da marca %.2f ms longe da palma",
              (snapped - t_clap) * 1000);
    }

    // an unrelated source (another scene) is not linked
    printf(" -- fonte sem relação com o take:\n");
    {
        static MsScene sc2;
        ms_scene_build(&sc2, 0xBADF00Du, NULL, 0);
        other.o = 1.0, other.s = 1;
        ms_times(&other, 30, 40, 0, 0);
        ms_record(&sc2, &other, 48000, 40, 1.0, 0.02, 0.003, 0);
        free(sc2.snd);
        MocapSyncInput in[2] = { ms_input(&phone), ms_input(&other) };
        static MocapSyncResult r;
        MocapSyncOptions oa = opt;
        oa.methods = 1u << MOCAP_SYNC_AUDIO;
        mocap_sync_run(in, 2, NULL, 0, &oa, &r);
        printf("  confiança do som: %.2f (ok=%d); ligada=%d\n", r.pair[0][1][MOCAP_SYNC_AUDIO].confidence,
               r.pair[0][1][MOCAP_SYNC_AUDIO].ok, r.linked[1]);
        CHECK(!r.linked[1] && r.confidence[1] == 0, "mocap-sync: fonte sem relação foi ligada (conf %.2f)",
              r.pair[0][1][MOCAP_SYNC_AUDIO].confidence);
    }

    ms_src_free(&phone), ms_src_free(&webcam), ms_src_free(&drone), ms_src_free(&cam60), ms_src_free(&drone_ok);
    ms_src_free(&other), ms_src_free(&drone_mid);
    free(sc.snd);
    free(extra), free(extra48);
    printf("  mocap-sync: %.1f s no total\n", tl_time_seconds() - t_all);
}
