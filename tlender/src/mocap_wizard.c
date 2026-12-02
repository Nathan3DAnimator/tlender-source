// The Mocap tab's assistant (mocap_wizard.h): the sources, the jobs of each step on a thread, and the hand-over of
// their results on the UI's thread.
#include "mocap_wizard.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mocap_models.h"
#include "mocap_claude.h"
#include "mocap_hands_nn.h"
#include "mocap_mono_run.h"
#include "mocap_nn.h"
#include "mocap_presence.h"
#include "mocap_tongue.h"
#include "math3d.h"
#include "face_rig.h"
#include "mocap_sync.h"
#include "platform.h"
#include "platform_files.h"
#include "video_in.h"

// How the face's shapes of a whole take are smoothed (mf_smooth_shapes: measured in mocap-face)
#define MW_FACE_SMOOTH MF_SMOOTH_WINDOW

#define NP MBD_POINTS
#define BODY_PTS 17 // COCO's body points (0 nose .. 16 right ankle)

const char* mw_step_label(int step) {
    static const char* const k[MW_STEP_COUNT] = { N_("Fontes"), N_("Sincronizar"), N_("Calibrar"),
                                                  N_("Rastrear"), N_("Limpeza"), N_("Aplicar") };
    return step >= 0 && step < MW_STEP_COUNT ? k[step] : "?";
}

const char* mw_step_hint(int step) {
    static const char* const k[MW_STEP_COUNT] = {
        N_("Os vídeos, a webcam e os celulares do take; cada um para o corpo, o rosto ou os dois."),
        N_("Põe as fontes no mesmo relógio pelo som, pela luz e pelo movimento."),
        N_("Acha as câmeras em volta do ator pelo próprio corpo dele; a altura dá a escala."),
        N_("O esqueleto, os dedos e o rosto em cada momento, com a qualidade de cada trecho."),
        N_("Suaviza sem borrar os golpes, trava os pés no chão e corrige trechos."),
        N_("Põe o movimento no esqueleto pronto ou no personagem, numa camada nova."),
    };
    return step >= 0 && step < MW_STEP_COUNT ? k[step] : "";
}

const char* mw_reason_label(int why) {
    static const char* const k[MW_WHY_COUNT] = { N_("bom"), N_("oclusão"), N_("fora do quadro"), N_("desfocado ou escuro"),
                                                 N_("ninguém no quadro"), N_("poucas câmeras veem") };
    return why >= 0 && why < MW_WHY_COUNT ? k[why] : "?";
}

void mw_settings_default(MwSettings* s) {
    memset(s, 0, sizeof *s);
    s->set = MOCAP_SET_HIGH;
    s->actor_height = 0.0f;
    s->hfov_deg = 60.0f;
    s->hands = true;
    s->face = true;
    s->smooth_ms = 60.0f;
    s->rate = 60.0;
    char dir[1024] = "";
    if (tl_config_dir(dir, sizeof dir)) snprintf(s->cache_dir, sizeof s->cache_dir, "%s/cache/mocap", dir);
}

// --- What a job hands over -------------------------------------------------------------------------------------------
typedef struct MwAnalysis {
    bool done;
    float *kp, *luma, *motion;
    int frames, suggested;
    float face_frac, person_frac;
    char note[160];
} MwAnalysis;

struct MwJobOut {
    int job;
    bool ok;
    char msg[320];
    MwAnalysis an[MW_MAX_SOURCES];
    // sync
    MocapSyncResult* sync;
    bool sync_set;
    double offset[MW_MAX_SOURCES], scale[MW_MAX_SOURCES];
    float conf[MW_MAX_SOURCES];
    int method[MW_MAX_SOURCES];
    float* wave[MW_MAX_SOURCES];
    int wave_count[MW_MAX_SOURCES];
    // calibration
    int mode, mono_source;
    MocapCamCalib cam[MW_MAX_SOURCES];
    bool cam_ok[MW_MAX_SOURCES];
    float rms, height;
    // tracking
    MwMotion motion;
    MwFace face;
    bool face_done; // the face tracked during the body's pass (one reading of the video)
    MocapClaudeView* claude; // the frames Claude checked (mocap_claude.h), claude_n of them
    int claude_n, claude_fixes;
    char claude_note[200];
    char face_note[160];
    float* mono_cam;
    float* quality;
    uint8_t* why;
    MwSegment seg[MW_MAX_SEGMENTS];
    int seg_count;
    bool motion_rot;                // the motion has real rotations (the skeleton solver's)
    float* mono_vis;                // MW_MODE_MONO: per source frame MBJ_COUNT BlazePose visibilities (-1: none)
    bool presence;                  // mocap_presence_apply ran: body_seen says which joints the video showed
    bool model_placed;              // a temporal model's motion re-placed on the picture (no presence holds; none since RG8)
    uint8_t body_seen[MBJ_COUNT];
    bool external;                  // a temporal model's body: no despin, no steady filter (none since RG8: the bridge left)
    // cleanup
    MwMotion clean;
};

static void out_free(MwJobOut* o) {
    if (!o) return;
    for (int i = 0; i < MW_MAX_SOURCES; i++) {
        free(o->an[i].kp), free(o->an[i].luma), free(o->an[i].motion);
        free(o->wave[i]);
        mocap_cam_calib_free(&o->cam[i]);
    }
    free(o->sync);
    mw_motion_free(&o->motion);
    mw_face_free(&o->face);
    free(o->mono_cam), free(o->quality), free(o->why), free(o->mono_vis), free(o->claude);
    mw_motion_free(&o->clean);
    free(o);
}

static void source_free(MwSource* s) {
    free(s->kp), free(s->kp_seen), free(s->luma), free(s->motion), free(s->wave), free(s->thumb);
    memset(s, 0, sizeof *s);
}

void mw_init(MocapWizard* w) {
    memset(w, 0, sizeof *w);
    mocap_take_init(&w->take);
    mw_settings_default(&w->set);
    mwx_clean_defaults(&w->clean_opt);
    w->mono_source = -1;
    w->face.source = -1;
}

static void results_free(MocapWizard* w) {
    free(w->sync);
    w->sync = NULL;
    for (int i = 0; i < MW_MAX_SOURCES; i++) mocap_cam_calib_free(&w->cam[i]);
    memset(w->cam_ok, 0, sizeof w->cam_ok);
    mw_motion_free(&w->motion);
    mw_face_free(&w->face);
    free(w->mono_cam), free(w->quality), free(w->why);
    w->mono_cam = NULL, w->quality = NULL, w->why = NULL;
    w->seg_count = 0;
    mw_motion_free(&w->clean);
}

void mw_cancel(MocapWizard* w) {
    if (w->thread) tl_atomic_store(&w->cancel, 1);
}

static void join(MocapWizard* w) {
    if (!w->thread) return;
    tl_thread_join(w->thread);
    w->thread = NULL;
}

void mw_free(MocapWizard* w) {
    mw_cancel(w);
    join(w);
    out_free(w->out);
    w->out = NULL;
    results_free(w);
    for (int i = 0; i < MW_MAX_SOURCES; i++) source_free(&w->src[i]);
    mocap_take_free(&w->take);
}

void mw_reset(MocapWizard* w) {
    MwSettings keep = w->set;
    MwxCleanOptions ck = w->clean_opt;
    mw_free(w);
    mw_init(w);
    w->set = keep;
    w->clean_opt = ck;
}

bool mw_busy(const MocapWizard* w) { return w->thread != NULL; }

// The later steps' results no longer match (a source added, a step redone): they stay, marked stale.
static void stale_from(MocapWizard* w, int step) {
    for (int s = step; s < MW_STEP_COUNT; s++)
        if (w->state[s] == MW_DONE) w->state[s] = MW_STALE;
}

// --- Sources ---------------------------------------------------------------------------------------------------------
static void make_thumb(MocapWizard* w, int i) {
    MocapSource* s = &w->take.sources[i];
    MwSource* m = &w->src[i];
    if (s->kind != MOCAP_SRC_FILE && s->frame_count <= 0) return;
    int fw = 0, fh = 0;
    uint8_t* px = video_in_read_rgba(s->path, VIDEO_MOVIE, s->frame_count > 0 ? s->frame_count / 2 + 1 : 1, &fw, &fh);
    if (!px || fw <= 0 || fh <= 0) {
        free(px);
        return;
    }
    int tw = fw < MW_THUMB_W ? fw : MW_THUMB_W, th = (int)((double)fh * tw / fw + 0.5);
    if (th < 1) th = 1;
    uint8_t* t = malloc((size_t)tw * th * 4);
    if (t) {
        for (int y = 0; y < th; y++)
            for (int x = 0; x < tw; x++) { // box filter over the source pixels the thumbnail's pixel covers
                int x0 = x * fw / tw, x1 = (x + 1) * fw / tw, y0 = y * fh / th, y1 = (y + 1) * fh / th;
                if (x1 <= x0) x1 = x0 + 1;
                if (y1 <= y0) y1 = y0 + 1;
                unsigned acc[4] = { 0, 0, 0, 0 }, n = 0;
                for (int yy = y0; yy < y1 && yy < fh; yy++)
                    for (int xx = x0; xx < x1 && xx < fw; xx++, n++)
                        for (int c = 0; c < 4; c++) acc[c] += px[((size_t)yy * fw + xx) * 4 + c];
                for (int c = 0; c < 4; c++) t[((size_t)y * tw + x) * 4 + c] = (uint8_t)(n ? acc[c] / n : 0);
            }
        free(m->thumb);
        m->thumb = t, m->thumb_w = tw, m->thumb_h = th, m->thumb_rev++;
    }
    free(px);
}

static int add_common(MocapWizard* w, int i) {
    MwSource* m = &w->src[i];
    memset(m, 0, sizeof *m);
    m->suggested_role = w->take.sources[i].role;
    m->frames = w->take.sources[i].frame_count;
    make_thumb(w, i);
    mocap_take_update_duration(&w->take);
    w->state[MW_STEP_SOURCES] = MW_TODO;
    stale_from(w, MW_STEP_SYNC);
    return i;
}

int mw_add_video(MocapWizard* w, const char* path, char* err, size_t cap) {
    if (mw_busy(w)) {
        snprintf(err, cap, "%s", TR("Espere o trabalho em andamento terminar."));
        return -1;
    }
    for (int i = 0; i < w->take.source_count; i++)
        if (strcmp(w->take.sources[i].path, path) == 0) {
            snprintf(err, cap, "%s", TR("Este vídeo já está no take."));
            return -1;
        }
    MocapSource s;
    mocap_source_init(&s);
    if (!mocap_source_from_video(&s, path, err, cap)) {
        mocap_source_free(&s);
        return -1;
    }
    int i = mocap_take_add_source(&w->take, &s);
    mocap_source_free(&s);
    if (i < 0) {
        snprintf(err, cap, "%s", TR("O take está cheio."));
        return -1;
    }
    return add_common(w, i);
}

int mw_add_source(MocapWizard* w, const MocapSource* s) {
    if (mw_busy(w)) return -1;
    int i = mocap_take_add_source(&w->take, s);
    return i < 0 ? -1 : add_common(w, i);
}

void mw_adopt(MocapWizard* w, int first) {
    for (int i = first < 0 ? 0 : first; i < w->take.source_count; i++) add_common(w, i);
}

bool mw_load_take(MocapWizard* w, const char* path, char* err, size_t cap) {
    if (mw_busy(w)) {
        snprintf(err, cap, "%s", TR("Espere o trabalho em andamento terminar."));
        return false;
    }
    MocapTake k;
    mocap_take_init(&k);
    if (!mocap_take_load(&k, path, err, cap)) {
        mocap_take_free(&k);
        return false;
    }
    mw_reset(w);
    mocap_take_free(&w->take);
    w->take = k;
    for (int i = 0; i < w->take.source_count; i++) {
        add_common(w, i);
        w->src[i].role_user = true; // the roles saved are the user's
    }
    return true;
}

bool mw_save_take(MocapWizard* w, const char* path, char* err, size_t cap) {
    MocapTake* k = &w->take;
    for (int i = 0; i < k->source_count; i++) {
        const MwSource* m = &w->src[i];
        if (!m->kp || m->frames != k->sources[i].frame_count) continue;
        int t = mocap_take_add_track(k, "body133", MOCAP_TRACK_2D, i, m->frames, NP, 3);
        if (t >= 0) memcpy(k->tracks[t].data, m->kp, sizeof(float) * (size_t)m->frames * NP * 3);
    }
    const MwMotion* r = mw_result(w);
    if (r->frames > 1) {
        // the take's 3D frames are at take->fps from take time 0: the motion resampled onto them
        k->fps = r->rate;
        int F = (int)floor((r->t0 + (r->frames - 1) / r->rate) * k->fps) + 1;
        int t = mocap_take_add_track(k, "body3d", MOCAP_TRACK_3D, -1, F, MBJ_COUNT, 4);
        float jt[MBJ_COUNT * 3];
        for (int f = 0; t >= 0 && f < F; f++) {
            if (!mw_motion_at(r, f / k->fps, jt, NULL)) continue;
            int i = (int)floor((f / k->fps - r->t0) * r->rate + 0.5);
            if (i < 0) i = 0;
            if (i >= r->frames) i = r->frames - 1;
            for (int j = 0; j < MBJ_COUNT; j++) {
                float* d = mocap_track_at(&k->tracks[t], f, j);
                d[0] = jt[j * 3], d[1] = jt[j * 3 + 1], d[2] = jt[j * 3 + 2], d[3] = r->conf[(size_t)i * MBJ_COUNT + j];
            }
        }
    }
    if (w->face.frames > 1) {
        int t = mocap_take_add_track(k, "arkit52", MOCAP_TRACK_CURVES, -1, w->face.frames, MF_ARKIT, 1);
        if (t >= 0) memcpy(k->tracks[t].data, w->face.arkit, sizeof(float) * (size_t)w->face.frames * MF_ARKIT);
    }
    char dir[1024];
    mocap_path_dir(path, dir, sizeof dir);
    if (dir[0]) tl_make_dirs(dir);
    if (!k->name[0]) {
        const char* b = strrchr(path, '/');
        const char* b2 = strrchr(path, 92); // a backslash
        if (b2 > b) b = b2;
        snprintf(k->name, sizeof k->name, "%s", b ? b + 1 : path);
        char* dot = strrchr(k->name, '.');
        if (dot) *dot = 0;
    }
    mocap_take_update_duration(k);
    return mocap_take_save(k, path, err, cap);
}

void mw_remove_source(MocapWizard* w, int i) {
    if (mw_busy(w) || i < 0 || i >= w->take.source_count) return;
    source_free(&w->src[i]);
    mocap_cam_calib_free(&w->cam[i]);
    for (int k = i; k + 1 < w->take.source_count; k++) {
        w->src[k] = w->src[k + 1];
        w->cam[k] = w->cam[k + 1];
        w->cam_ok[k] = w->cam_ok[k + 1];
    }
    int last = w->take.source_count - 1;
    memset(&w->src[last], 0, sizeof w->src[last]);
    memset(&w->cam[last], 0, sizeof w->cam[last]);
    w->cam_ok[last] = false;
    mocap_take_remove_source(&w->take, i);
    mocap_take_update_duration(&w->take);
    if (w->mono_source == i) w->mono_source = -1;
    else if (w->mono_source > i) w->mono_source--;
    free(w->sync);
    w->sync = NULL;
    w->state[MW_STEP_SOURCES] = w->take.source_count && !mw_needs_analysis(w) ? MW_DONE : MW_TODO;
    stale_from(w, MW_STEP_SYNC);
}

void mw_set_role(MocapWizard* w, int i, int role) {
    if (i < 0 || i >= w->take.source_count || role < 0 || role >= MOCAP_ROLE_COUNT || mw_busy(w)) return;
    w->src[i].role_user = true;
    if (w->take.sources[i].role == role) return;
    w->take.sources[i].role = role;
    stale_from(w, MW_STEP_CALIB);
}

bool mw_needs_analysis(const MocapWizard* w) {
    for (int i = 0; i < w->take.source_count; i++)
        if (!w->src[i].analyzed) return true;
    return false;
}

void mw_span(const MocapWizard* w, double* t0, double* t1) {
    double a = 0.0, b = 0.0;
    bool any = false;
    for (int i = 0; i < w->take.source_count; i++) {
        if (w->take.sources[i].frame_count <= 0) continue;
        double s, e;
        mocap_source_take_span(&w->take.sources[i], &s, &e);
        if (!any || s < a) a = s;
        if (!any || e > b) b = e;
        any = true;
    }
    *t0 = a, *t1 = b;
}

void mw_nudge_sync(MocapWizard* w, int i, double dt) {
    if (i < 0 || i >= w->take.source_count || mw_busy(w)) return;
    MocapSource* s = &w->take.sources[i];
    s->sync_offset += dt;
    s->sync_method = MOCAP_SYNC_MANUAL;
    w->src[i].manual = true;
    mocap_take_update_duration(&w->take);
    stale_from(w, MW_STEP_CALIB);
}

void mw_mark_clap(MocapWizard* w, double t) {
    for (int i = 0; i < w->take.source_count; i++) {
        w->src[i].has_mark = true;
        w->src[i].mark_t = mocap_source_local_time(&w->take.sources[i], t);
        w->src[i].manual = false; // the marks decide now
    }
}

void mw_clear_marks(MocapWizard* w) {
    for (int i = 0; i < w->take.source_count; i++) w->src[i].has_mark = false;
}

int mw_source_frame(const MocapWizard* w, int i, double t) {
    if (i < 0 || i >= w->take.source_count) return -1;
    const MocapSource* s = &w->take.sources[i];
    double a, b;
    mocap_source_take_span(s, &a, &b);
    if (t < a - 1e-6 || t > b + 1e-6) return -1;
    return mocap_source_frame_nearest(s, t);
}

const MwMotion* mw_result(const MocapWizard* w) {
    if (w->clean.frames > 0 && (w->state[MW_STEP_CLEAN] == MW_DONE || w->state[MW_STEP_CLEAN] == MW_STALE)) return &w->clean;
    return &w->motion;
}

int mw_quality_at(const MocapWizard* w, double t, int* why) {
    for (int i = 0; i < w->seg_count; i++)
        if (t >= w->seg[i].t0 && t <= w->seg[i].t1) {
            if (why) *why = w->seg[i].why;
            return w->seg[i].level;
        }
    if (why) *why = MW_WHY_NONE;
    return -1;
}

// --- The worker's helpers ---------------------------------------------------------------------------------------------
static bool cancelled(MocapWizard* w) { return tl_atomic_load(&w->cancel) != 0; }

static void say(MocapWizard* w, float progress, const char* fmt, ...) {
    w->progress = progress;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(w->status, sizeof w->status, fmt, ap);
    va_end(ap);
}

static uint64_t fnv(const void* p, size_t n, uint64_t h) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static void cache_path(const MocapWizard* w, const MocapSource* s, char* out, size_t cap) {
    uint64_t h = fnv(s->path, strlen(s->path), 1469598103934665603ull);
    h = fnv(&s->frame_count, sizeof s->frame_count, h);
    h = fnv(&w->set.set, sizeof w->set.set, h);
    snprintf(out, cap, "%s/%016llx.mw2d", w->set.cache_dir, (unsigned long long)h);
}

// The analysis kept: "MW2D" frames points then kp and luma
static bool cache_read(const char* path, int frames, float* kp, float* luma) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    int hdr[3] = { 0, 0, 0 };
    char magic[4];
    size_t nk = (size_t)frames * NP * 3;
    bool ok = fread(magic, 4, 1, f) == 1 && memcmp(magic, "MW2D", 4) == 0 && fread(hdr, sizeof hdr, 1, f) == 1 &&
              hdr[0] == frames && hdr[1] == NP && fread(kp, sizeof(float), nk, f) == nk &&
              fread(luma, sizeof(float), (size_t)frames, f) == (size_t)frames;
    fclose(f);
    return ok;
}

static void cache_write(const char* path, const char* dir, int frames, const float* kp, const float* luma) {
    if (!dir[0]) return;
    tl_make_dirs(dir);
    FILE* f = tl_fopen(path, "wb");
    if (!f) return;
    int hdr[3] = { frames, NP, 1 };
    fwrite("MW2D", 4, 1, f);
    fwrite(hdr, sizeof hdr, 1, f);
    fwrite(kp, sizeof(float), (size_t)frames * NP * 3, f);
    fwrite(luma, sizeof(float), (size_t)frames, f);
    fclose(f);
}

// MC5's bench keeps the 2D next to the video as "<name>_2d.bin" (frames, points, then the points): taken when it matches.
static bool bench_2d_read(const char* video, int frames, float* kp) {
    char p[1100];
    snprintf(p, sizeof p, "%s", video);
    char* dot = strrchr(p, '.');
    char* slash = strrchr(p, '/');
    char* bs = strrchr(p, '\\');
    if (dot && (!slash || dot > slash) && (!bs || dot > bs)) *dot = 0;
    strncat(p, "_2d.bin", sizeof p - strlen(p) - 1);
    FILE* f = tl_fopen(p, "rb");
    if (!f) return false;
    int hdr[2] = { 0, 0 };
    size_t n = (size_t)frames * NP * 3;
    bool ok = fread(hdr, sizeof hdr, 1, f) == 1 && hdr[0] == frames && hdr[1] == NP && fread(kp, sizeof(float), n, f) == n;
    fclose(f);
    return ok;
}

static float frame_luma(const uint8_t* px, int w, int h) { return mocap_sync_luma(px, w, h); }

// A person's center and size from its confident body points (false when too few)
static bool body_box(const float* kp, float min_conf, float c[2], float* size) {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    int n = 0;
    for (int p = 0; p < BODY_PTS; p++) {
        const float* q = &kp[p * 3];
        if (q[2] < min_conf) continue;
        x0 = fminf(x0, q[0]), x1 = fmaxf(x1, q[0]), y0 = fminf(y0, q[1]), y1 = fmaxf(y1, q[1]);
        n++;
    }
    if (n < 5) return false;
    c[0] = 0.5f * (x0 + x1), c[1] = 0.5f * (y0 + y1);
    *size = fmaxf(fmaxf(x1 - x0, y1 - y0), 1.0f);
    return true;
}

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

// The motion curve, the face's size, the share of frames with a person, and the suggested role.
static void analysis_summary(const MocapSource* s, MwAnalysis* a, bool face_seen, float face_det_frac) {
    int n = a->frames;
    float* fr = malloc(sizeof(float) * (size_t)(n > 0 ? n : 1));
    float* sp = malloc(sizeof(float) * (size_t)(n > 0 ? n : 1));
    a->motion = calloc((size_t)(n > 0 ? n : 1), sizeof(float));
    int with = 0, nf = 0, legs = 0, arms = 0, ns = 0;
    for (int k = 0; k < n; k++) {
        const float* kp = &a->kp[(size_t)k * NP * 3];
        float c[2], size;
        if (!body_box(kp, 0.3f, c, &size)) continue;
        with++;
        float lx0 = 1e30f, ly0 = 1e30f, lx1 = -1e30f, ly1 = -1e30f;
        int fp = 0;
        for (int p = 23; p <= 90; p++)
            if (kp[p * 3 + 2] > 0.3f) {
                lx0 = fminf(lx0, kp[p * 3]), lx1 = fmaxf(lx1, kp[p * 3]);
                ly0 = fminf(ly0, kp[p * 3 + 1]), ly1 = fmaxf(ly1, kp[p * 3 + 1]);
                fp++;
            }
        if (fp > 20 && fr) fr[nf++] = (ly1 - ly0) / (float)(s->height > 0 ? s->height : 1);
        if (kp[13 * 3 + 2] > 0.4f && kp[14 * 3 + 2] > 0.4f && kp[15 * 3 + 2] > 0.4f) legs++;
        { // a whole forearm seen (elbow and wrist, not piled on the frame's edge): the arms act (a webcam's upper body)
            uint8_t sj[MBJ_COUNT] = { 0 };
            mocap_presence_from_2d(kp, s->width, s->height, NULL, sj);
            if ((sj[MBJ_L_LOWER_ARM] && sj[MBJ_L_HAND]) || (sj[MBJ_R_LOWER_ARM] && sj[MBJ_R_HAND])) arms++;
        }
        if (k > 0 && a->motion) {
            const float* pk = &a->kp[(size_t)(k - 1) * NP * 3];
            double dt = mocap_sync_frame_time(s, k) - mocap_sync_frame_time(s, k - 1);
            if (dt <= 0) dt = 1.0 / (s->fps_nominal > 0 ? s->fps_nominal : 30.0);
            float acc = 0;
            int m = 0;
            for (int p = 0; p < BODY_PTS; p++)
                if (kp[p * 3 + 2] > 0.3f && pk[p * 3 + 2] > 0.3f) {
                    acc += hypotf(kp[p * 3] - pk[p * 3], kp[p * 3 + 1] - pk[p * 3 + 1]);
                    m++;
                }
            if (m) a->motion[k] = acc / m / size / (float)dt;
            if (sp) sp[ns++] = a->motion[k];
        }
    }
    if (ns > 4 && sp) { // normalized by the 95th percentile
        qsort(sp, (size_t)ns, sizeof *sp, cmp_float);
        float ref = sp[(int)(ns * 0.95f)];
        if (ref > 1e-6f)
            for (int k = 0; k < n; k++) a->motion[k] = fminf(a->motion[k] / ref, 1.0f);
    }
    a->person_frac = n ? (float)with / n : 0.0f;
    a->face_frac = 0.0f;
    if (nf && fr) {
        qsort(fr, (size_t)nf, sizeof *fr, cmp_float);
        a->face_frac = fr[nf / 2];
    }
    float legs_frac = with ? (float)legs / with : 0.0f;
    if (face_seen && face_det_frac > a->face_frac) a->face_frac = face_det_frac;
    float arms_frac = with ? (float)arms / with : 0.0f;
    // a big face (or a face with no legs seen) is the face's camera, unless the arms act in it too (a webcam on the
    // upper body: both); a face still clear with the whole body, both
    bool face_cam = a->face_frac > 0.28f || (a->person_frac < 0.2f && face_seen) || (legs_frac < 0.15f && a->face_frac > 0.15f);
    if (face_cam && (arms_frac < 0.25f || a->person_frac < 0.2f))
        a->suggested = MOCAP_ROLE_FACE;
    else if (a->face_frac > 0.10f || face_cam)
        a->suggested = MOCAP_ROLE_BOTH;
    else
        a->suggested = MOCAP_ROLE_BODY;
    free(fr);
    free(sp);
}

// --- 1. The analysis ---------------------------------------------------------------------------------------------------
static void job_analyze(MocapWizard* w, MwJobOut* o) {
    MocapNn* nn = NULL;
    char err[512] = "";
    int todo = 0, done = 0;
    for (int i = 0; i < w->take.source_count; i++) todo += !w->src[i].analyzed;
    o->ok = true;
    for (int i = 0; i < w->take.source_count && !cancelled(w); i++) {
        if (w->src[i].analyzed) continue;
        const MocapSource* s = &w->take.sources[i];
        MwAnalysis* a = &o->an[i];
        int n = s->frame_count;
        a->frames = n;
        a->kp = calloc((size_t)(n > 0 ? n : 1) * NP * 3, sizeof(float));
        a->luma = calloc((size_t)(n > 0 ? n : 1), sizeof(float));
        if (!a->kp || !a->luma || n <= 0) {
            snprintf(a->note, sizeof a->note, "%s", TR("Sem quadros."));
            a->done = true;
            continue;
        }
        char cpath[1200];
        cache_path(w, s, cpath, sizeof cpath);
        bool have_kp = false, have_luma = false;
        if (cache_read(cpath, n, a->kp, a->luma)) have_kp = have_luma = true;
        else have_kp = bench_2d_read(s->path, n, a->kp);
        bool face_seen = false;
        float face_det = 0.0f;
        if (!have_kp && !nn) {
            nn = mocap_nn_open(w->set.set, MOCAP_NN_BODY | MOCAP_NN_FACE, NN_DEVICE_AUTO, err, sizeof err);
            if (!nn) nn = mocap_nn_open(w->set.set, MOCAP_NN_BODY, NN_DEVICE_AUTO, err, sizeof err);
            if (!nn) {
                snprintf(o->msg, sizeof o->msg, "%s %s", TR("Faltam os modelos do mocap (Baixar modelos)."), err);
                o->ok = false;
                break;
            }
        }
        MocapBody2D body;
        MocapBox box;
        bool have_box = false;
        if (!have_kp || !have_luma) {
            for (int k = 0; k < n && !cancelled(w); k++) {
                say(w, ((float)done + (float)k / n) / (float)(todo ? todo : 1), TR("Analisando %s: quadro %d de %d"), s->name, k + 1, n);
                w->src[i].progress = (float)k / n;
                int fw = 0, fh = 0;
                uint8_t* px = video_in_read_rgba(s->path, VIDEO_MOVIE, k + 1, &fw, &fh);
                if (!px) continue;
                a->luma[k] = frame_luma(px, fw, fh);
                if (!have_kp) {
                    float* q = &a->kp[(size_t)k * NP * 3];
                    MocapImage im = { px, fw, fh, fw * 4, 4 };
                    if (!have_box || k % 8 == 0) { // the detector every 8 frames, the box follows the points between
                        MocapBox det[8];
                        int nd = mocap_nn_detect(nn, &im, det, 8, err, sizeof err);
                        if (nd > 0) {
                            int best = 0;
                            if (have_box) {
                                double bd = 1e30;
                                for (int d = 0; d < nd; d++) {
                                    double dx = 0.5 * (det[d].x0 + det[d].x1 - box.x0 - box.x1), dy = 0.5 * (det[d].y0 + det[d].y1 - box.y0 - box.y1);
                                    if (dx * dx + dy * dy < bd) bd = dx * dx + dy * dy, best = d;
                                }
                            }
                            box = det[best], have_box = true;
                        } else {
                            have_box = false;
                        }
                    }
                    if (have_box && mocap_nn_body(nn, &im, NULL, &box, 1, &body, err, sizeof err)) {
                        for (int p = 0; p < NP; p++) q[p * 3] = body.kp[p][0], q[p * 3 + 1] = body.kp[p][1], q[p * 3 + 2] = body.conf[p];
                        have_box = mocap_box_from_body(&body, fw, fh, &box);
                    }
                }
                free(px);
            }
            if (cancelled(w)) break;
            cache_write(cpath, w->set.cache_dir, n, a->kp, a->luma);
        }
        // a face the body network can't see (a close-up): the face detector on the middle frame
        if (nn) {
            int fw = 0, fh = 0;
            uint8_t* px = video_in_read_rgba(s->path, VIDEO_MOVIE, n / 2 + 1, &fw, &fh);
            if (px) {
                MocapImage im = { px, fw, fh, fw * 4, 4 };
                MocapFaceRoi roi[2];
                if (mocap_nn_face_detect(nn, &im, roi, 2, err, sizeof err) > 0) {
                    face_seen = true;
                    face_det = roi[0].h / (float)fh / 1.5f; // the region is the face x1.5
                }
                free(px);
            }
        }
        analysis_summary(s, a, face_seen, face_det);
        a->done = true;
        w->src[i].progress = 1.0f;
        done++;
    }
    if (nn) mocap_nn_close(nn);
    if (cancelled(w)) {
        o->ok = false;
        snprintf(o->msg, sizeof o->msg, "%s", TR("Cancelado."));
    } else if (o->ok) {
        snprintf(o->msg, sizeof o->msg, TR("%d fonte(s) analisada(s)."), done);
    }
}

// --- 2. The sync ---------------------------------------------------------------------------------------------------------
static void job_sync(MocapWizard* w, MwJobOut* o) {
    int n = w->take.source_count;
    bool all_clock = n > 0;
    for (int i = 0; i < n; i++) all_clock = all_clock && w->take.sources[i].sync_method == MOCAP_SYNC_CLOCK;
    MocapSyncInput in[MW_MAX_SOURCES];
    float* audio[MW_MAX_SOURCES] = { 0 };
    float* pts[MW_MAX_SOURCES] = { 0 };
    float* pcf[MW_MAX_SOURCES] = { 0 };
    memset(in, 0, sizeof in);
    const int K = 23; // the body and the feet
    for (int i = 0; i < n && !cancelled(w); i++) {
        const MocapSource* s = &w->take.sources[i];
        const MwSource* m = &w->src[i];
        say(w, 0.4f * i / n, TR("Lendo o som de %s"), s->name);
        in[i].src = s;
        if (s->has_audio || s->kind == MOCAP_SRC_FILE) {
            int64_t frames = 0;
            int rate = 0;
            char err[256];
            if (mocap_sync_load_audio(s->path, &audio[i], &frames, &rate, err, sizeof err) && frames > 0) {
                in[i].audio = audio[i], in[i].audio_frames = frames, in[i].audio_channels = 1, in[i].audio_rate = rate;
                // the envelope for the timeline: RMS of 10 ms
                int hop = rate / 100 > 0 ? rate / 100 : 1;
                int cnt = (int)(frames / hop);
                o->wave[i] = malloc(sizeof(float) * (size_t)(cnt > 0 ? cnt : 1));
                if (o->wave[i]) {
                    float mx = 1e-9f;
                    for (int k = 0; k < cnt; k++) {
                        double acc = 0;
                        for (int j = 0; j < hop; j++) {
                            float v = audio[i][(int64_t)k * hop + j];
                            acc += v * v;
                        }
                        o->wave[i][k] = (float)sqrt(acc / hop);
                        mx = fmaxf(mx, o->wave[i][k]);
                    }
                    for (int k = 0; k < cnt; k++) o->wave[i][k] = sqrtf(o->wave[i][k] / mx);
                    o->wave_count[i] = cnt;
                }
            }
        }
        if (m->luma) in[i].luma = m->luma;
        if (m->kp && m->frames == s->frame_count) {
            pts[i] = malloc(sizeof(float) * (size_t)s->frame_count * K * 2);
            pcf[i] = malloc(sizeof(float) * (size_t)s->frame_count * K);
            if (pts[i] && pcf[i]) {
                for (int k = 0; k < s->frame_count; k++)
                    for (int p = 0; p < K; p++) {
                        const float* q = &m->kp[((size_t)k * NP + p) * 3];
                        pts[i][((size_t)k * K + p) * 2] = q[0], pts[i][((size_t)k * K + p) * 2 + 1] = q[1];
                        pcf[i][(size_t)k * K + p] = q[2];
                    }
                in[i].points = pts[i], in[i].point_conf = pcf[i], in[i].point_count = K;
            }
        }
    }
    if (all_clock && !cancelled(w)) {
        for (int i = 0; i < n; i++) {
            o->offset[i] = w->take.sources[i].sync_offset, o->scale[i] = w->take.sources[i].sync_scale;
            o->conf[i] = 1.0f, o->method[i] = MOCAP_SYNC_CLOCK;
        }
        o->sync_set = true;
        o->ok = true;
        snprintf(o->msg, sizeof o->msg, "%s", TR("As fontes vieram gravadas pelo Tlender: o relógio comum já as sincronizou."));
    } else if (!cancelled(w)) {
        MocapSyncMark marks[MW_MAX_SOURCES];
        int nm = 0;
        for (int i = 0; i < n; i++)
            if (w->src[i].has_mark) marks[nm].source = i, marks[nm].id = 1, marks[nm].t = w->src[i].mark_t, nm++;
        // The sound and the motion first: a flash's edge is timed by the camera's exposure, which is not known (a
        // rendered frame has none, a phone's changes with the light), and MC2 picks it by its small residual even when
        // it is a frame off (the bench: the sound 0.02 ms, the brightness 11-20 ms). The brightness only links what the
        // other two can't.
        MocapSyncOptions opt;
        mocap_sync_default_options(&opt);
        opt.methods = 1u << MOCAP_SYNC_AUDIO | 1u << MOCAP_SYNC_MOTION;
        o->sync = calloc(1, sizeof *o->sync);
        say(w, 0.5f, "%s", TR("Comparando as fontes (som, luz e movimento)..."));
        bool ran = o->sync && mocap_sync_run(in, n, nm ? marks : NULL, nm, &opt, o->sync);
        int missing = 0;
        for (int i = 0; ran && i < n; i++) missing += !o->sync->linked[i];
        MocapSyncResult* all = missing ? calloc(1, sizeof *all) : NULL;
        if (!ran && o->sync) { // nothing without the brightness: everything with it
            mocap_sync_default_options(&opt);
            ran = mocap_sync_run(in, n, nm ? marks : NULL, nm, &opt, o->sync);
        } else if (all) {
            MocapSyncOptions o2;
            mocap_sync_default_options(&o2);
            say(w, 0.75f, "%s", TR("Comparando as fontes (som, luz e movimento)..."));
            int r1 = o->sync->reference;
            if (mocap_sync_run(in, n, nm ? marks : NULL, nm, &o2, all) && all->linked[r1]) {
                // the unlinked ones from the second run, onto the first run's clock through its reference
                for (int i = 0; i < n; i++) {
                    if (o->sync->linked[i] || !all->linked[i]) continue;
                    double s1 = o->sync->scale[r1], s2 = all->scale[r1];
                    o->sync->offset[i] = o->sync->offset[r1] + s1 * (all->offset[i] - all->offset[r1]) / s2;
                    o->sync->scale[i] = s1 * all->scale[i] / s2;
                    o->sync->confidence[i] = all->confidence[i];
                    o->sync->method[i] = all->method[i];
                    o->sync->parent[i] = all->parent[i];
                    o->sync->linked[i] = true;
                }
            }
        }
        free(all);
        if (ran) {
            int linked = 0;
            for (int i = 0; i < n; i++) {
                o->offset[i] = o->sync->offset[i], o->scale[i] = o->sync->scale[i];
                o->conf[i] = o->sync->confidence[i];
                o->method[i] = o->sync->method[i];
                if (i == o->sync->reference) o->method[i] = MOCAP_SYNC_NONE;
                linked += o->sync->linked[i];
            }
            o->sync_set = true;
            o->ok = true;
            snprintf(o->msg, sizeof o->msg, TR("%d de %d fontes ligadas no mesmo relógio (%.1f s)."), linked, n, o->sync->ms_total / 1000.0);
        } else {
            snprintf(o->msg, sizeof o->msg, "%s", TR("A sincronia falhou."));
        }
    }
    for (int i = 0; i < n; i++) free(audio[i]), free(pts[i]), free(pcf[i]);
    if (cancelled(w)) o->ok = false, snprintf(o->msg, sizeof o->msg, "%s", TR("Cancelado."));
}

// --- 3. Calibration ------------------------------------------------------------------------------------------------------
static bool body_source(const MocapWizard* w, int i) {
    const MocapSource* s = &w->take.sources[i];
    return s->role != MOCAP_ROLE_FACE && w->src[i].analyzed && w->src[i].kp && w->src[i].person_frac > 0.2f;
}

static int make_views(const MocapWizard* w, MocapView* v, int* map) {
    int n = 0;
    for (int i = 0; i < w->take.source_count; i++) {
        if (!body_source(w, i)) continue;
        const MocapSource* s = &w->take.sources[i];
        if (w->sync && i < w->sync->count && !w->sync->linked[i] && !w->src[i].manual) continue; // not on the take's clock
        MocapView* x = &v[n];
        memset(x, 0, sizeof *x);
        snprintf(x->name, sizeof x->name, "%s", s->name);
        x->width = s->width, x->height = s->height, x->frames = s->frame_count;
        x->fps = s->fps_nominal > 0 ? s->fps_nominal : 30.0;
        x->frame_time = s->frame_time;
        x->sync_offset = s->sync_offset, x->sync_scale = s->sync_scale;
        x->kp = w->src[i].kp_seen ? w->src[i].kp_seen : w->src[i].kp;
        x->moving = w->src[i].moving;
        x->video = s->path;
        map[n++] = i;
    }
    return n;
}

static int best_mono(const MocapWizard* w) {
    int best = -1;
    float bs = 0;
    for (int i = 0; i < w->take.source_count; i++) {
        if (!body_source(w, i)) continue;
        float sc = w->src[i].person_frac * (w->take.sources[i].role == MOCAP_ROLE_BODY ? 1.0f : 0.8f);
        if (sc > bs) bs = sc, best = i;
    }
    return best;
}

static void job_calib(MocapWizard* w, MwJobOut* o) {
    MocapView v[MW_MAX_SOURCES];
    int map[MW_MAX_SOURCES];
    int n = make_views(w, v, map), fixed = 0;
    for (int i = 0; i < n; i++) fixed += !v[i].moving;
    o->height = w->set.actor_height > 0 ? w->set.actor_height : 1.75f;
    o->mono_source = -1;
    bool face = false;
    for (int i = 0; i < w->take.source_count; i++) face = face || w->take.sources[i].role != MOCAP_ROLE_BODY;
    if (n >= 2 && fixed >= 2) {
        say(w, 0.2f, TR("Calibrando %d câmeras pelo ator..."), n);
        MocapCalibSettings cs;
        mocap_calib_settings_default(&cs);
        cs.actor_height = o->height;
        MocapCamCalib cams[MW_MAX_SOURCES];
        memset(cams, 0, sizeof cams);
        MocapCalibReport rep;
        memset(&rep, 0, sizeof rep);
        if (mocap_calibrate(v, n, &cs, cams, &rep) && rep.views_ok >= 2) {
            for (int k = 0; k < n; k++) {
                o->cam[map[k]] = cams[k];
                o->cam_ok[map[k]] = cams[k].ok;
            }
            o->mode = MW_MODE_MULTI;
            o->rms = rep.rms_px;
            o->ok = true;
            snprintf(o->msg, sizeof o->msg, TR("%d de %d câmeras calibradas, erro %.2f px, chão inclinado %.1f°, %.1f s."), rep.views_ok,
                     rep.views, rep.rms_px, rep.floor_tilt_deg, rep.seconds);
            return;
        }
        for (int k = 0; k < n; k++) mocap_cam_calib_free(&cams[k]);
        snprintf(o->msg, sizeof o->msg, TR("Não deu para calibrar as câmeras juntas (%s); segue com a melhor câmera sozinha."), rep.message);
    }
    if (n >= 1) {
        o->mode = MW_MODE_MONO;
        o->mono_source = best_mono(w);
        o->ok = o->mono_source >= 0;
        char tail[200];
        snprintf(tail, sizeof tail, TR("Uma câmera (%s): o chão, a altura dela e a profundidade saem do rastreio."),
                 o->mono_source >= 0 ? w->take.sources[o->mono_source].name : "?");
        size_t l = strlen(o->msg);
        snprintf(o->msg + l, sizeof o->msg - l, "%s%s", l ? " " : "", tail);
        return;
    }
    if (face) {
        o->mode = MW_MODE_FACE_ONLY;
        o->ok = true;
        snprintf(o->msg, sizeof o->msg, "%s", TR("Só o rosto: nada a calibrar."));
        return;
    }
    o->ok = false;
    snprintf(o->msg, sizeof o->msg, "%s", TR("Nenhuma fonte mostra o ator: confira os papéis das fontes."));
}

// --- 4. Tracking -----------------------------------------------------------------------------------------------------------
static void quat_from_mat(const float m[9], float q[4]) {
    float tr = m[0] + m[4] + m[8];
    if (tr > 0) {
        float s = sqrtf(tr + 1.0f) * 2;
        q[0] = 0.25f * s, q[1] = (m[7] - m[5]) / s, q[2] = (m[2] - m[6]) / s, q[3] = (m[3] - m[1]) / s;
    } else if (m[0] > m[4] && m[0] > m[8]) {
        float s = sqrtf(1.0f + m[0] - m[4] - m[8]) * 2;
        q[0] = (m[7] - m[5]) / s, q[1] = 0.25f * s, q[2] = (m[1] + m[3]) / s, q[3] = (m[2] + m[6]) / s;
    } else if (m[4] > m[8]) {
        float s = sqrtf(1.0f + m[4] - m[0] - m[8]) * 2;
        q[0] = (m[2] - m[6]) / s, q[1] = (m[1] + m[3]) / s, q[2] = 0.25f * s, q[3] = (m[5] + m[7]) / s;
    } else {
        float s = sqrtf(1.0f + m[8] - m[0] - m[4]) * 2;
        q[0] = (m[3] - m[1]) / s, q[1] = (m[2] + m[6]) / s, q[2] = (m[5] + m[7]) / s, q[3] = 0.25f * s;
    }
}

// The feet on the floor: low and slow (with a little hysteresis)
static void find_contacts(MwMotion* m) {
    static const int feet[2] = { MBJ_L_FOOT, MBJ_R_FOOT };
    for (int s = 0; s < 2; s++) {
        bool on = false;
        for (int i = 0; i < m->frames; i++) {
            const float* p = &m->joints[((size_t)i * MBJ_COUNT + feet[s]) * 3];
            int j = i > 0 ? i - 1 : (i + 1 < m->frames ? i + 1 : i);
            const float* q = &m->joints[((size_t)j * MBJ_COUNT + feet[s]) * 3];
            float v = hypotf(p[0] - q[0], p[1] - q[1]) * (float)m->rate;
            float lo = on ? 0.14f : 0.11f, vs = on ? 0.45f : 0.3f;
            on = p[2] < lo && v < vs;
            m->contact[i * 2 + s] = on;
        }
    }
}

// What the video did not show stays still (mocap_presence.h): each bone follows the video only where its ends are
// inside a body source's frame; never seen: at rest (T pose), before / after: the first / last pose seen.
// --- Claude's look (mocap_claude.h) -----------------------------------------------------------------------------------------
// The view nearest t (within 0.6 s), NULL when none answered there
static const MocapClaudeView* claude_at(const MwJobOut* o, double t) {
    const MocapClaudeView* best = NULL;
    double bd = 0.6;
    for (int i = 0; i < o->claude_n; i++) {
        double d = fabs(o->claude[i].t - t);
        if (o->claude[i].ok && d <= bd) bd = d, best = &o->claude[i];
    }
    return best;
}

// The 3D guess's facing in the camera's axes (x right, y down, z forward): < 0 toward the camera, 0 when unknown
static float prior_facing(const float* P) {
    const float *ls = &P[MBJ_L_UPPER_ARM * 4], *rs = &P[MBJ_R_UPPER_ARM * 4], *lh = &P[MBJ_L_UPPER_LEG * 4], *rh = &P[MBJ_R_UPPER_LEG * 4];
    if (ls[3] <= 0 || rs[3] <= 0 || lh[3] <= 0 || rh[3] <= 0) return 0.0f;
    float left[3], up[3];
    for (int k = 0; k < 3; k++) left[k] = ls[k] - rs[k], up[k] = 0.5f * (ls[k] + rs[k]) - 0.5f * (lh[k] + rh[k]);
    float fz = left[0] * up[1] - left[1] * up[0];
    float l = sqrtf(left[0] * left[0] + left[1] * left[1] + left[2] * left[2]) * sqrtf(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    return l > 1e-9f ? fz / l : 0.0f;
}

static void claude_review(MocapWizard* w, MwJobOut* o, const MocapClaudeFrame* cf, int ncf, const double* t, int n, float* prior) {
    say(w, 0.86f, TR("Conferindo %d quadros com o Claude..."), ncf);
    MocapClaudeView* v = calloc((size_t)ncf, sizeof *v);
    char err[256] = "";
    double t0 = tl_time_seconds();
    if (!v || !mocap_claude_review(NULL, cf, ncf, v, err, sizeof err)) {
        snprintf(o->claude_note, sizeof o->claude_note, TR(" Claude: não conferido (%s)."), err[0] ? err : "?");
        free(v);
        return;
    }
    free(o->claude);
    o->claude = v, o->claude_n = ncf;
    int ok = 0;
    for (int i = 0; i < ncf; i++) ok += v[i].ok;
    // the guess facing the other way from what Claude sees: its depth mirrored (the same picture, turned round)
    int fixes = 0;
    for (int k = 0; prior && k < n; k++) {
        const MocapClaudeView* c = claude_at(o, t[k]);
        if (!c || (c->facing != MCL_FACE_CAMERA && c->facing != MCL_FACE_AWAY)) continue;
        float* P = &prior[(size_t)k * MMP_COUNT * 4];
        float fz = prior_facing(P);
        bool wrong = c->facing == MCL_FACE_CAMERA ? fz > 0.2f : fz < -0.2f;
        if (!wrong) continue;
        float zc = 0, m = 0;
        for (int p = 0; p < MMP_COUNT; p++)
            if (P[p * 4 + 3] > 0) zc += P[p * 4 + 2], m++;
        if (m <= 0) continue;
        zc /= m;
        for (int p = 0; p < MMP_COUNT; p++)
            if (P[p * 4 + 3] > 0) P[p * 4 + 2] = 2.0f * zc - P[p * 4 + 2];
        fixes++;
    }
    o->claude_fixes = fixes;
    snprintf(o->claude_note, sizeof o->claude_note, TR(" Claude: %d de %d quadros conferidos em %.0f s, %d quadros desvirados."), ok, ncf,
             tl_time_seconds() - t0, fixes);
}

static void presence(MocapWizard* w, MwJobOut* o, char* note, size_t cap) {
    MwMotion* m = &o->motion;
    if (!o->motion_rot || m->frames < 1) return;
    // a temporal model's whole body (FlowHMR, ExMR) re-placed on the picture: its unseen parts are the model's steady
    // guesses, not the per frame networks' thrashing, and holding the hips where the legs are unseen threw the re-placing
    // away (a webcam take against two cameras, 20/11/2026: 91 -> 156 mm). Only the parts the model never had stay to rest.
    if (o->model_placed) return;
    uint8_t* seen = calloc((size_t)m->frames * MBJ_COUNT, 1);
    if (!seen) return;
    for (int s = 0; s < w->take.source_count; s++) {
        if (!body_source(w, s)) continue;
        if (w->mode == MW_MODE_MONO && s != w->mono_source) continue;
        if (w->mode == MW_MODE_MULTI && !w->cam_ok[s]) continue;
        const MocapSource* src = &w->take.sources[s];
        for (int i = 0; i < m->frames; i++) {
            int k = mw_source_frame(w, s, m->t0 + i / m->rate);
            if (k < 0 || k >= w->src[s].frames) continue;
            const float* vis = w->mode == MW_MODE_MONO && o->mono_vis ? &o->mono_vis[(size_t)k * MBJ_COUNT] : NULL;
            mocap_presence_from_2d(&w->src[s].kp[(size_t)k * NP * 3], src->width, src->height, vis, &seen[(size_t)i * MBJ_COUNT]);
        }
    }
    // what Claude says the picture does not show is not seen, whatever the networks placed there
    for (int i = 0; o->claude && i < m->frames; i++) {
        const MocapClaudeView* c = claude_at(o, m->t0 + i / m->rate);
        if (!c) continue;
        uint8_t* sv = &seen[(size_t)i * MBJ_COUNT];
        static const int8_t parts[MCL_PARTS][5] = {
            { MBJ_HEAD, MBJ_HEAD_TOP, -1, -1, -1 },
            { MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST, MBJ_NECK, -1 },
            { MBJ_L_LOWER_ARM, MBJ_L_HAND, MBJ_L_HAND_TIP, -1, -1 },
            { MBJ_R_LOWER_ARM, MBJ_R_HAND, MBJ_R_HAND_TIP, -1, -1 },
            { MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_L_TOES, MBJ_L_TOE_TIP, -1 },
            { MBJ_R_LOWER_LEG, MBJ_R_FOOT, MBJ_R_TOES, MBJ_R_TOE_TIP, -1 },
        };
        for (int p = 0; p < MCL_PARTS; p++)
            if (!c->seen[p])
                for (int j = 0; j < 5 && parts[p][j] >= 0; j++) sv[parts[p][j]] = 0;
    }
    MocapPresenceReport rep;
    bool changed = mocap_presence_apply(&m->profile, m->frames, m->rate, m->joints, m->conf, m->rot, seen, w->set.offscreen, &rep);
    o->presence = true;
    memcpy(o->body_seen, rep.ever_seen, sizeof o->body_seen);
    if (changed) {
        find_contacts(m);
        snprintf(note, cap, TR(" Fora do quadro: %d parte(s) em T-pose, %d parada(s) na pose vista antes ou depois."), rep.rest_bones,
                 rep.held_bones);
    }
    free(seen);
}

// One camera that shows the face too: the head's turn from the face tracker (478 points: far steadier than the body
// networks' nose, eyes and ears, which left the head bowed 20 to 30 degrees) through the camera the solve found. The
// head's rest frame and the tracker's head space have the same axes (X the actor's left, -Y the front, Z up).
static void face_head(MocapWizard* w, MwJobOut* o) {
    MwMotion* m = &o->motion;
    const MwFace* f = &o->face;
    if (!o->motion_rot || !o->mono_cam || f->frames < 1 || !f->fr || f->source != w->mono_source || m->frames < 1) return;
    float* q = malloc(sizeof(float) * 4 * (size_t)m->frames);
    uint8_t* ok = calloc((size_t)m->frames, 1);
    if (!q || !ok) {
        free(q), free(ok);
        return;
    }
    int used = 0;
    for (int i = 0; i < m->frames; i++) {
        double t = m->t0 + i / m->rate;
        int k = (int)floor((t - f->t0) * f->rate + 0.5);
        if (k < 0 || k >= f->frames || !f->ok[k]) continue;
        const float *Rf = f->fr[k].R, *Rc = &o->mono_cam[(size_t)i * 12];
        float G[9];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) G[r * 3 + c] = Rc[r * 3] * Rf[c] + Rc[r * 3 + 1] * Rf[3 + c] + Rc[r * 3 + 2] * Rf[6 + c];
        float qg[4], qp[4], inv[4];
        quat_from_mat(G, qg);
        float* R = &m->rot[(size_t)i * MBJ_COUNT * 4];
        // the chest turns about the vertical at most 50 degrees away from where the face looks (the face's turn is
        // measured well; the body networks' torso, guessed in depth, swung round with the face still toward the camera)
        {
            float gc[4], t2[4];
            memcpy(gc, &R[MBJ_HIPS * 4], sizeof gc);
            static const int up3[3] = { MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST };
            for (int c = 0; c < 3; c++) quat_mul(gc, &R[up3[c] * 4], t2), memcpy(gc, t2, sizeof gc);
            // where each one's left (+X at rest) points over the floor (a twist about Z breaks with a head bent down or a
            // trunk leaning into the lens)
            float yc = atan2f(2.0f * (gc[1] * gc[2] + gc[0] * gc[3]), 1.0f - 2.0f * (gc[2] * gc[2] + gc[3] * gc[3]));
            float yh = atan2f(G[3], G[0]);
            bool level = hypotf(G[3], G[0]) > 0.3f; // a head's left straight up or down says nothing of its turn
            float dlt = yh - yc;
            while (dlt > 3.14159265f) dlt -= 6.2831853f;
            while (dlt < -3.14159265f) dlt += 6.2831853f;
            float most = 0.8727f; // 50 degrees
            if (level && fabsf(dlt) > most) {
                float e = dlt - (dlt > 0 ? most : -most);
                float rz[4] = { cosf(0.5f * e), 0, 0, sinf(0.5f * e) }, hi[4], a2[4], b2[4];
                const float* qh = &R[MBJ_HIPS * 4];
                quat_conjugate(qh, hi);
                quat_mul(hi, rz, a2);
                quat_mul(a2, qh, b2); // the turn seen in the hips' frame
                quat_mul(b2, &R[MBJ_SPINE * 4], a2);
                quat_normalize(a2);
                memcpy(&R[MBJ_SPINE * 4], a2, sizeof a2);
            }
        }
        memcpy(qp, &R[MBJ_HIPS * 4], sizeof qp);
        static const int chain[4] = { MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST, MBJ_NECK };
        for (int c = 0; c < 4; c++) {
            float t2[4];
            quat_mul(qp, &R[chain[c] * 4], t2);
            memcpy(qp, t2, sizeof qp);
        }
        quat_conjugate(qp, inv);
        quat_mul(inv, qg, &q[(size_t)i * 4]);
        quat_normalize(&q[(size_t)i * 4]);
        ok[i] = 1, used++;
    }
    if (used > m->frames / 4) {
        // a light centered average (5 frames; the tracker's head is not filtered on a recorded take)
        for (int i = 0; i < m->frames; i++) {
            if (!ok[i]) continue;
            float acc[4] = { 0, 0, 0, 0 };
            const float* c0 = &q[(size_t)i * 4];
            for (int d = -2; d <= 2; d++) {
                int j = i + d;
                if (j < 0 || j >= m->frames || !ok[j]) continue;
                const float* c = &q[(size_t)j * 4];
                float sg = c[0] * c0[0] + c[1] * c0[1] + c[2] * c0[2] + c[3] * c0[3] < 0 ? -1.0f : 1.0f;
                for (int e = 0; e < 4; e++) acc[e] += sg * c[e];
            }
            quat_normalize(acc);
            memcpy(&m->rot[((size_t)i * MBJ_COUNT + MBJ_HEAD) * 4], acc, sizeof acc);
        }
        for (int i = 0; i < m->frames; i++) {
            float* J = &m->joints[(size_t)i * MBJ_COUNT * 3];
            float root[3] = { J[0], J[1], J[2] };
            mocap_skel_fk(&m->profile, root, (const float (*)[4]) & m->rot[(size_t)i * MBJ_COUNT * 4], J);
        }
    }
    free(q), free(ok);
}

// TLENDER_MV_STAGES=<folder>: the motion after each step of the tracking (stage_<name>.csv as the test's motion.csv)
static void dump_stage(const MwMotion* m, const char* name) {
    const char* dir = getenv("TLENDER_MV_STAGES");
    if (!dir || !m || m->frames < 1) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/stage_%s.csv", dir, name);
    FILE* f = tl_fopen(path, "wb");
    if (!f) return;
    for (int i = 0; i < m->frames; i++) {
        fprintf(f, "%.4f", m->t0 + i / m->rate);
        for (int j = 0; j < MBJ_COUNT; j++) {
            const float* p = &m->joints[((size_t)i * MBJ_COUNT + j) * 3];
            fprintf(f, ",%.4f,%.4f,%.4f,%.3f", p[0], p[1], p[2], m->conf[(size_t)i * MBJ_COUNT + j]);
        }
        fputc(10, f);
    }
    fclose(f);
    if (!m->rot) return;
    snprintf(path, sizeof path, "%s/rot_%s.csv", dir, name);
    if (!(f = tl_fopen(path, "wb"))) return;
    for (int i = 0; i < m->frames; i++) {
        fprintf(f, "%.4f", m->t0 + i / m->rate);
        for (int k = 0; k < MBJ_COUNT * 4; k++) fprintf(f, ",%.5f", m->rot[(size_t)i * MBJ_COUNT * 4 + k]);
        fputc(10, f);
    }
    fclose(f);
}

// The quality of every motion frame and its reason, from what the body sources saw then
static void quality(MocapWizard* w, MwJobOut* o) {
    MwMotion* m = &o->motion;
    o->quality = calloc((size_t)(m->frames > 0 ? m->frames : 1), sizeof(float));
    o->why = calloc((size_t)(m->frames > 0 ? m->frames : 1), 1);
    if (!o->quality || !o->why) return;
    static const int core[] = { MBJ_HEAD, MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, MBJ_L_HAND, MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM, MBJ_R_HAND,
                                MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, MBJ_R_FOOT };
    const int ncore = (int)(sizeof core / sizeof core[0]);
    int nuse = 0;
    for (int c = 0; c < ncore; c++) nuse += !o->presence || o->body_seen[core[c]];
    for (int i = 0; i < m->frames; i++) {
        double t = m->t0 + i / m->rate;
        float sc = 0;
        for (int c = 0; c < ncore; c++) // a part the take never shows (the legs of a webcam) is not a fault of the moment
            if (!o->presence || o->body_seen[core[c]] || !nuse) sc += fminf(m->conf[(size_t)i * MBJ_COUNT + core[c]], 1.0f);
        sc /= nuse ? nuse : ncore;
        int votes[MW_WHY_COUNT] = { 0 }, seeing = 0, sources = 0;
        for (int s = 0; s < w->take.source_count; s++) {
            if (!body_source(w, s)) continue;
            if (w->mode == MW_MODE_MONO && s != w->mono_source) continue;
            int k = mw_source_frame(w, s, t);
            if (k < 0) continue;
            sources++;
            const float* kp = &w->src[s].kp[(size_t)k * NP * 3];
            const MocapSource* src = &w->take.sources[s];
            float c[2], size;
            if (!body_box(kp, 0.3f, c, &size)) {
                votes[MW_WHY_NO_PERSON]++;
                continue;
            }
            seeing++;
            int low = 0, edge = 0;
            float mean = 0;
            float bx = src->width * 0.02f, by = src->height * 0.02f;
            for (int p = 5; p < BODY_PTS; p++) {
                const float* q = &kp[p * 3];
                mean += q[2];
                if (q[2] < 0.35f) low++;
                if (q[0] < bx || q[1] < by || q[0] > src->width - bx || q[1] > src->height - by) edge++;
            }
            mean /= (BODY_PTS - 5);
            if (edge >= 2) votes[MW_WHY_OUT_OF_FRAME]++;
            else if (low >= 3) votes[MW_WHY_OCCLUDED]++;
            else if (mean < 0.55f) votes[MW_WHY_BLURRY]++;
        }
        int why = MW_WHY_NONE, bv = 0;
        for (int k = 1; k < MW_WHY_COUNT; k++)
            if (votes[k] > bv) bv = votes[k], why = k;
        if (w->mode == MW_MODE_MULTI && seeing < 2 && sources >= 2) {
            why = MW_WHY_FEW_VIEWS;
            sc = fminf(sc, 0.45f);
        }
        if (seeing == 0) sc = fminf(sc, 0.2f);
        o->quality[i] = sc;
        int level = sc >= 0.62f ? MW_Q_GOOD : (sc >= 0.38f ? MW_Q_FAIR : MW_Q_BAD);
        if (level == MW_Q_GOOD) why = MW_WHY_NONE;
        else if (why == MW_WHY_NONE) why = MW_WHY_BLURRY;
        o->why[i] = (uint8_t)(level << 4 | why);
    }
    // the segments: runs of one level and reason, the ones shorter than 0.2 s joined to the one before
    int n = 0;
    for (int i = 0; i < m->frames; i++) {
        int level = o->why[i] >> 4, why = o->why[i] & 15;
        double t = m->t0 + i / m->rate;
        if (n && o->seg[n - 1].level == level && o->seg[n - 1].why == why) {
            o->seg[n - 1].t1 = t;
            continue;
        }
        if (n && o->seg[n - 1].t1 - o->seg[n - 1].t0 < 0.2 && n >= 2 && o->seg[n - 2].level == level && o->seg[n - 2].why == why) {
            n--; // the short one before swallowed: the run continues
            o->seg[n - 1].t1 = t;
            continue;
        }
        if (n == MW_MAX_SEGMENTS) {
            o->seg[n - 1].t1 = t;
            continue;
        }
        o->seg[n].t0 = n ? o->seg[n - 1].t1 : t, o->seg[n].t1 = t, o->seg[n].level = level, o->seg[n].why = why;
        n++;
    }
    o->seg_count = n;
    for (int i = 0; i < m->frames; i++) o->why[i] &= 15;
}

// The fingers (MC8) in several calibrated cameras: each camera's view of each hand at every motion frame (the hand
// network in its enlarged crop when it is installed, else the body network's 21 points, coarse), solved over the take
// by mh_track_offline with the body's wrist. Returns the hand-frames seen.
static int track_fingers(MocapWizard* w, const MocapView* v, const int* map, int n, MwMotion* m, float height) {
    char err[256] = "";
    int F = m->frames;
    MocapHandNn* hn = mocap_hand_nn_open(false, NN_DEVICE_AUTO, err, sizeof err); // NULL: the body's points only
    MocapHand2D* h2[MW_MAX_SOURCES] = { 0 };
    for (int k = 0; hn && k < n && !cancelled(w); k++) { // the crops: one pass over each calibrated video
        int si = map[k];
        if (!w->cam_ok[si]) continue;
        const MocapSource* s = &w->take.sources[si];
        h2[k] = calloc((size_t)s->frame_count * 2, sizeof(MocapHand2D));
        for (int f = 0; h2[k] && f < s->frame_count && !cancelled(w); f++) {
            say(w, 0.75f + 0.15f * ((float)k + (float)f / s->frame_count) / n, TR("Dedos em %s: quadro %d de %d"), s->name, f + 1, s->frame_count);
            MocapBody2D body;
            for (int q = 0; q < NP; q++) {
                const float* c = &v[k].kp[((size_t)f * NP + q) * 3];
                body.kp[q][0] = c[0], body.kp[q][1] = c[1], body.conf[q] = c[2];
            }
            MocapHandRoi roi[2];
            int nr = 0, which[2];
            for (int hand = 0; hand < 2; hand++)
                if (mocap_hand_roi_from_body(&body, hand, &roi[nr])) which[nr++] = hand;
            if (!nr) continue;
            int fw = 0, fh = 0;
            uint8_t* px = video_in_read_rgba(s->path, VIDEO_MOVIE, f + 1, &fw, &fh);
            if (!px) continue;
            MocapImage im = { px, fw, fh, fw * 4, 4 };
            MocapHand2D got[2];
            if (mocap_hand_landmarks(hn, &im, NULL, roi, nr, got, err, sizeof err))
                for (int r = 0; r < nr; r++) h2[k][(size_t)f * 2 + which[r]] = got[r];
            free(px);
        }
    }
    if (hn) mocap_hand_nn_close(hn);
    MhObs* obs = calloc((size_t)F, sizeof *obs);
    MhCam* cams = calloc((size_t)F * MH_MAX_VIEWS, sizeof *cams);
    double* times = malloc(sizeof(double) * (size_t)F);
    MhHandResult* res = calloc((size_t)F, sizeof *res);
    MhHandModel hm;
    mh_model_default(&hm, 0.185f * height / 1.75f);
    MhTrackOpts to;
    mh_track_defaults(&to);
    to.contacts = to.objects = false;
    int seen = 0;
    for (int hand = 0; obs && cams && times && res && hand < 2 && !cancelled(w); hand++) {
        say(w, 0.92f + 0.04f * hand, "%s", TR("Dedos..."));
        memset(obs, 0, sizeof *obs * (size_t)F);
        for (int i = 0; i < F; i++) {
            double t = m->t0 + i / m->rate;
            times[i] = t;
            MhObs* o = &obs[i];
            for (int k = 0; k < n && o->views < MH_MAX_VIEWS; k++) {
                int si = map[k];
                if (!w->cam_ok[si]) continue;
                int f = mw_source_frame(w, si, t);
                double R[9], tt[3];
                if (f < 0 || !mocap_cam_pose_at(&w->cam[si], f, R, tt)) continue;
                MhCam* c = &cams[(size_t)i * MH_MAX_VIEWS + o->views];
                for (int q = 0; q < 9; q++) c->R[q] = (float)R[q];
                for (int q = 0; q < 3; q++) c->t[q] = (float)tt[q];
                c->fx = c->fy = (float)w->cam[si].f;
                c->cx = (float)w->cam[si].cx, c->cy = (float)w->cam[si].cy;
                c->width = v[k].width, c->height = v[k].height;
                MocapBody2D body;
                for (int q = 0; q < NP; q++) {
                    const float* p = &v[k].kp[((size_t)f * NP + q) * 3];
                    body.kp[q][0] = p[0], body.kp[q][1] = p[1], body.conf[q] = p[2];
                }
                const MocapHand2D* hh = h2[k] && h2[k][(size_t)f * 2 + hand].presence > 0.5f ? &h2[k][(size_t)f * 2 + hand] : NULL;
                mocap_hand_view(hh, &body, hand, c, &o->view[o->views]);
                o->views++;
            }
            int wj = hand == MH_LEFT ? MBJ_L_HAND : MBJ_R_HAND;
            o->has_wrist = true;
            memcpy(o->wrist, &m->joints[((size_t)i * MBJ_COUNT + wj) * 3], sizeof o->wrist);
            o->wrist_conf = fminf(m->conf[(size_t)i * MBJ_COUNT + wj], 1.0f);
        }
        mh_track_offline(&hm, hand, &to, times, obs, F, NULL, NULL, res);
        for (int i = 0; i < F; i++) {
            m->hands[i * 2 + hand] = res[i].pose;
            m->hand_ok[i * 2 + hand] = res[i].state != MH_HELD && res[i].conf > 0.3f;
            memcpy(&m->hand_local[((size_t)i * 2 + hand) * MH_BONES * 4], res[i].local, sizeof res[i].local);
            seen += m->hand_ok[i * 2 + hand];
        }
    }
    for (int k = 0; k < MW_MAX_SOURCES; k++) free(h2[k]);
    free(obs), free(cams), free(times), free(res);
    return seen;
}

// A limb's point only one camera sees (a webcam that shows the actor from the waist up beside a phone that shows the
// whole body: the legs had no triangulation and the fit left them splayed 50 degrees): on that camera's ray, at the
// bone's length from its parent triangulated (or filled before it, down the chain), the one of the two places nearer
// the point's place a moment before, else the lower one. The bone's length: its median where both ends were
// triangulated, else the actor's proportions.
static int fill_one_view(const MocapWizard* w, const MocapView* v, const MocapCamCalib* cams, const int* map, int n, MocapTri3D* tri,
                         float height) {
    static const int8_t chain[][2] = { { 13, 11 }, { 15, 13 }, { 17, 15 }, { 18, 15 }, { 19, 15 }, { 14, 12 }, { 16, 14 }, { 20, 16 },
                                       { 21, 16 }, { 22, 16 }, { 7, 5 },   { 9, 7 },   { 8, 6 },   { 10, 8 } };
    static const float prop[] = { 0.245f, 0.246f, 0.10f, 0.09f, 0.04f, 0.245f, 0.246f, 0.10f, 0.09f, 0.04f, 0.172f, 0.157f, 0.172f, 0.157f };
    const int NC = (int)(sizeof chain / sizeof chain[0]), F = tri->frames;
    float len[16];
    for (int c = 0; c < NC; c++) {
        float* d = malloc(sizeof(float) * (size_t)(F > 0 ? F : 1));
        int m = 0;
        for (int i = 0; d && i < F; i++) {
            const float *a = &tri->pts[((size_t)i * NP + chain[c][0]) * 4], *b = &tri->pts[((size_t)i * NP + chain[c][1]) * 4];
            if (a[3] > 0 && b[3] > 0) d[m++] = sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
        }
        if (m >= 20) { // the median
            for (int x = 1; x < m; x++)
                for (int y = x; y > 0 && d[y - 1] > d[y]; y--) {
                    float t = d[y];
                    d[y] = d[y - 1], d[y - 1] = t;
                }
            len[c] = d[m / 2];
        } else {
            len[c] = prop[c] * height;
        }
        free(d);
    }
    int filled = 0;
    for (int i = 0; i < F; i++) {
        double t = tri->t0 + i / tri->rate;
        for (int c = 0; c < NC; c++) {
            float* X = &tri->pts[((size_t)i * NP + chain[c][0]) * 4];
            const float* P = &tri->pts[((size_t)i * NP + chain[c][1]) * 4];
            if (X[3] > 0 || P[3] <= 0) continue;
            // the camera that sees it best now
            int bk = -1;
            float bc = 0.4f, bu = 0, bv = 0;
            for (int k = 0; k < n; k++) {
                if (!cams[k].ok || cams[k].moving || !v[k].kp) continue;
                int f = mw_source_frame(w, map[k], t);
                if (f < 0 || f >= v[k].frames) continue;
                const float* q = &v[k].kp[((size_t)f * NP + chain[c][0]) * 3];
                if (q[2] > bc) bc = q[2], bk = k, bu = q[0], bv = q[1];
            }
            if (bk < 0) continue;
            const MocapCamCalib* cm = &cams[bk];
            double dc[3] = { (bu - cm->cx) / cm->f, (bv - cm->cy) / cm->f, 1.0 }, d[3], C[3];
            for (int e = 0; e < 3; e++) { // the ray in the world: C = -R^T t, d = R^T dc
                d[e] = cm->R[e] * dc[0] + cm->R[3 + e] * dc[1] + cm->R[6 + e] * dc[2];
                C[e] = -(cm->R[e] * cm->t[0] + cm->R[3 + e] * cm->t[1] + cm->R[6 + e] * cm->t[2]);
            }
            double dl = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (int e = 0; e < 3; e++) d[e] /= dl;
            double pc[3] = { P[0] - C[0], P[1] - C[1], P[2] - C[2] };
            double b = d[0] * pc[0] + d[1] * pc[1] + d[2] * pc[2], cc = pc[0] * pc[0] + pc[1] * pc[1] + pc[2] * pc[2];
            double disc = b * b - cc + (double)len[c] * len[c];
            double s0 = b, s1 = b;
            if (disc > 0) s0 = b - sqrt(disc), s1 = b + sqrt(disc);
            double A[3], B[3];
            for (int e = 0; e < 3; e++) A[e] = C[e] + s0 * d[e], B[e] = C[e] + s1 * d[e];
            const float* prev = i > 0 ? &tri->pts[((size_t)(i - 1) * NP + chain[c][0]) * 4] : NULL;
            bool pick_a;
            if (prev && prev[3] > 0) {
                double da = 0, db = 0;
                for (int e = 0; e < 3; e++) da += (A[e] - prev[e]) * (A[e] - prev[e]), db += (B[e] - prev[e]) * (B[e] - prev[e]);
                pick_a = da <= db;
            } else {
                pick_a = A[2] <= B[2]; // the lower one (a leg, an arm hanging)
            }
            const double* Q = pick_a ? A : B;
            X[0] = (float)Q[0], X[1] = (float)Q[1], X[2] = (float)Q[2], X[3] = 0.5f * bc;
            filled++;
        }
    }
    return filled;
}

static void track_multi(MocapWizard* w, MwJobOut* o) {
    MocapView v[MW_MAX_SOURCES];
    int map[MW_MAX_SOURCES];
    int n = make_views(w, v, map);
    MocapCamCalib cams[MW_MAX_SOURCES];
    for (int k = 0; k < n; k++) cams[k] = w->cam[map[k]], cams[k].ok = cams[k].ok && w->cam_ok[map[k]];
    MocapTriSettings ts;
    mocap_tri_settings_default(&ts);
    ts.rate = w->set.rate;
    MocapTri3D tri;
    memset(&tri, 0, sizeof tri);
    say(w, 0.1f, TR("Triangulando %d câmeras..."), n);
    if (!mocap_triangulate(v, cams, n, &ts, &tri) || tri.frames < 2) {
        snprintf(o->msg, sizeof o->msg, "%s", TR("A triangulação não achou o ator em duas câmeras ao mesmo tempo."));
        mocap_tri_free(&tri);
        return;
    }
    int F = tri.frames;
    float height = w->found_height > 0 ? w->found_height : 1.75f;
    fill_one_view(w, v, cams, map, n, &tri, height); // the limbs only one camera sees
    float* joints = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 3);
    float* conf = malloc(sizeof(float) * (size_t)F * MBJ_COUNT);
    if (!joints || !conf || !mw_motion_alloc(&o->motion, F, tri.t0, tri.rate, w->set.hands)) {
        free(joints), free(conf);
        mocap_tri_free(&tri);
        snprintf(o->msg, sizeof o->msg, "%s", TR("Sem memória."));
        return;
    }
    for (int i = 0; i < F; i++) mocap_body_joints(&tri.pts[(size_t)i * NP * 4], height, &joints[(size_t)i * MBJ_COUNT * 3], &conf[(size_t)i * MBJ_COUNT]);
    MocapActorProfile prof;
    if (!mocap_skel_profile_measure(&prof, joints, conf, F, w->set.actor_height)) mocap_skel_profile_default(&prof, height);
    MocapSkelSettings ss;
    mocap_skel_settings_default(&ss, (float)tri.rate);
    ss.smooth_ms = w->set.smooth_ms;
    ss.use_floor = true, ss.floor_z = 0.0f;
    MocapSkelResult sr;
    memset(&sr, 0, sizeof sr);
    say(w, 0.4f, TR("Ajustando o esqueleto em %d quadros..."), F);
    if (!mocap_skel_fit(&prof, joints, conf, F, &ss, &sr) || sr.frames != F) {
        snprintf(o->msg, sizeof o->msg, "%s", TR("O ajuste do esqueleto falhou."));
        free(joints), free(conf);
        mocap_tri_free(&tri);
        mw_motion_free(&o->motion);
        return;
    }
    MwMotion* m = &o->motion;
    m->profile = prof;
    o->motion_rot = true;
    for (int i = 0; i < F; i++) {
        memcpy(&m->joints[(size_t)i * MBJ_COUNT * 3], sr.f[i].joints, sizeof(float) * MBJ_COUNT * 3);
        memcpy(&m->rot[(size_t)i * MBJ_COUNT * 4], sr.f[i].rot, sizeof(float) * MBJ_COUNT * 4);
        for (int j = 0; j < MBJ_COUNT; j++) {
            float c = conf[(size_t)i * MBJ_COUNT + j];
            m->conf[(size_t)i * MBJ_COUNT + j] = c > 0 ? c : 0.5f; // the inferred joints (spine...) count as half sure
        }
    }
    find_contacts(m);
    int hands = 0;
    if (m->hands) hands = track_fingers(w, v, map, n, m, prof.height);
    snprintf(o->msg, sizeof o->msg, TR("%d câmeras, %d quadros a %.0f qps, erro do esqueleto %.1f cm, altura %.2f m%s."), n, F,
             tri.rate, sr.mean_error * 100.0f, prof.height, hands ? TR(", com os dedos") : "");
    o->ok = true;
    free(joints), free(conf);
    mocap_skel_result_free(&sr);
    mocap_tri_free(&tri);
}

// Samples on any times (ascending) onto the motion's grid
static bool resample(MwMotion* m, const double* t, int n, const float* joints, const float* conf, const float* rot,
                     const uint8_t* contact, double rate) {
    if (n < 2) return false;
    int F = (int)floor((t[n - 1] - t[0]) * rate) + 1;
    if (!mw_motion_alloc(m, F, t[0], rate, false)) return false;
    int k = 0;
    for (int i = 0; i < F; i++) {
        double tt = t[0] + i / rate;
        while (k + 2 < n && t[k + 1] < tt) k++;
        double span = t[k + 1] - t[k];
        float a = span > 1e-9 ? (float)((tt - t[k]) / span) : 0.0f;
        a = fminf(fmaxf(a, 0.0f), 1.0f);
        // the rotations between two video frames: each bone's turn in the world blended, then made local again (each
        // local turn blended alone broke where a parent's turn and its child's undid each other: the chest twisted round
        // its length, the collarbone back, and the arms between swung half a meter)
        float G0[MBJ_COUNT][4], G1[MBJ_COUNT][4], G[MBJ_COUNT][4];
        for (int j = 0; j < MBJ_COUNT; j++) {
            for (int c = 0; c < 3; c++)
                m->joints[((size_t)i * MBJ_COUNT + j) * 3 + c] =
                    joints[((size_t)k * MBJ_COUNT + j) * 3 + c] * (1 - a) + joints[((size_t)(k + 1) * MBJ_COUNT + j) * 3 + c] * a;
            m->conf[(size_t)i * MBJ_COUNT + j] = conf[(size_t)k * MBJ_COUNT + j] * (1 - a) + conf[(size_t)(k + 1) * MBJ_COUNT + j] * a;
            float* q = &m->rot[((size_t)i * MBJ_COUNT + j) * 4];
            if (rot) {
                const float* q0 = &rot[((size_t)k * MBJ_COUNT + j) * 4];
                const float* q1 = &rot[((size_t)(k + 1) * MBJ_COUNT + j) * 4];
                int pj = mocap_skel_parent(j);
                if (pj < 0 || pj >= j) memcpy(G0[j], q0, sizeof G0[j]), memcpy(G1[j], q1, sizeof G1[j]);
                else quat_mul(G0[pj], q0, G0[j]), quat_mul(G1[pj], q1, G1[j]);
                const float *g0 = G0[j], *g1 = G1[j];
                float d = g0[0] * g1[0] + g0[1] * g1[1] + g0[2] * g1[2] + g0[3] * g1[3], sg = d < 0 ? -1.0f : 1.0f, l = 0;
                for (int c = 0; c < 4; c++) G[j][c] = g0[c] * (1 - a) + sg * g1[c] * a, l += G[j][c] * G[j][c];
                l = l > 0 ? 1.0f / sqrtf(l) : 1.0f;
                for (int c = 0; c < 4; c++) G[j][c] *= l;
                if (pj < 0 || pj >= j) memcpy(q, G[j], sizeof G[j]);
                else {
                    float pi[4];
                    quat_conjugate(G[pj], pi);
                    quat_mul(pi, G[j], q);
                    quat_normalize(q);
                }
            } else {
                q[0] = 1, q[1] = q[2] = q[3] = 0;
            }
        }
        if (contact)
            for (int s = 0; s < 2; s++) m->contact[i * 2 + s] = contact[(a < 0.5f ? k : k + 1) * 2 + s];
    }
    return true;
}

// --- The face pass ---------------------------------------------------------------------------------------------------------
// One frame at a time (face_frame), fed by its own reading of the video (track_face) or by the body's pass through a
// queue to its own thread (track_mono: the video read once, the face's networks beside the body's)
#define FACE_QUEUE 16
typedef struct FaceRun {
    MocapWizard* w;
    int fi, n, got, lost;
    MocapNn* nn;
    MfTracker* trk;
    MfFrame* fr;
    MfTongueFeat* tf;
    MocapFace2D prev;
    bool have_prev;
    double ft[5]; // decode, find, network, solve, tongue
    char err[512];
    struct {
        uint8_t* px;
        int k, w, h;
    } q[FACE_QUEUE];
    volatile int32_t head, tail, done;
} FaceRun;

static int face_source(const MocapWizard* w) {
    int fi = -1;
    for (int i = 0; i < w->take.source_count && fi < 0; i++)
        if (w->take.sources[i].role == MOCAP_ROLE_FACE) fi = i;
    for (int i = 0; i < w->take.source_count && fi < 0; i++)
        if (w->take.sources[i].role == MOCAP_ROLE_BOTH) fi = i;
    return fi;
}

static bool face_begin(MocapWizard* w, int fi, FaceRun* r, char* note, size_t cap) {
    memset(r, 0, sizeof *r);
    r->w = w, r->fi = fi;
    r->nn = mocap_nn_open(w->set.set, MOCAP_NN_FACE, NN_DEVICE_AUTO, r->err, sizeof r->err);
    if (!r->nn) {
        snprintf(note, cap, " %s", TR("Rosto: faltam os modelos."));
        return false;
    }
    MfTrackOptions to;
    mf_track_defaults(&to);
    to.hfov_deg = w->set.hfov_deg;
    to.smooth = false; // the take is whole: smoothed afterwards without lag (the One Euro filter is for live)
    r->trk = mf_tracker_new(&to, NULL);
    r->n = w->take.sources[fi].frame_count;
    r->fr = calloc((size_t)(r->n > 0 ? r->n : 1), sizeof *r->fr);
    r->tf = calloc((size_t)(r->n > 0 ? r->n : 1), sizeof *r->tf); // the tongue (the network has no tongueOut)
    return true;
}

static void face_frame(FaceRun* r, int k, uint8_t* px, int fw, int fh) {
    if (!r->trk || !r->fr) return;
    MocapWizard* w = r->w;
    const MocapSource* s = &w->take.sources[r->fi];
    MocapImage im = { px, fw, fh, fw * 4, 4 };
    MocapBody2D body, *bp = NULL;
    if (w->src[r->fi].kp) {
        memset(&body, 0, sizeof body);
        for (int p = 0; p < NP; p++) {
            const float* q = &w->src[r->fi].kp[((size_t)k * NP + p) * 3];
            body.kp[p][0] = q[0], body.kp[p][1] = q[1], body.conf[p] = q[2];
        }
        bp = &body;
    }
    MocapFaceRoi roi;
    MocapFace2D cur;
    double fa = tl_time_seconds();
    // lost: the whole search (the detector, the zoom: a third of a second) every 8th frame, between them only the
    // body's head
    bool found = r->have_prev || r->lost < 2 || k % 8 == 0
                     ? mf_find_face(r->nn, &im, r->have_prev ? &r->prev : NULL, bp, &roi, NULL, r->err, sizeof r->err)
                     : bp && mocap_face_roi_from_body(bp, &roi);
    double fb = tl_time_seconds();
    r->ft[1] += fb - fa;
    if (found && mocap_nn_face(r->nn, &im, NULL, &roi, 1, &cur, r->err, sizeof r->err) && cur.presence > 0.5f) {
        fa = tl_time_seconds();
        r->ft[2] += fa - fb;
        if (mf_track(r->trk, &cur, fw, fh, mocap_sync_frame_time(s, k), &r->fr[r->got])) {
            fb = tl_time_seconds();
            r->ft[3] += fb - fa;
            if (r->tf) mf_tongue_measure(&im, &cur, &r->tf[r->got]);
            r->ft[4] += tl_time_seconds() - fb;
            r->got++;
        }
        r->prev = cur, r->have_prev = true, r->lost = 0;
    } else {
        r->have_prev = false, r->lost++;
    }
}

static int face_worker(void* arg) {
    FaceRun* r = arg;
    for (;;) {
        int32_t h = tl_atomic_load(&r->head), t = tl_atomic_load(&r->tail);
        if (t == h) {
            if (tl_atomic_load(&r->done)) break;
            tl_sleep_seconds(0.001);
            continue;
        }
        int slot = t % FACE_QUEUE;
        face_frame(r, r->q[slot].k, r->q[slot].px, r->q[slot].w, r->q[slot].h);
        free(r->q[slot].px);
        tl_atomic_store(&r->tail, t + 1);
    }
    return 0;
}

// The frame handed to the face's thread (it frees px)
static void face_push(FaceRun* r, int k, uint8_t* px, int fw, int fh) {
    while (tl_atomic_load(&r->head) - tl_atomic_load(&r->tail) >= FACE_QUEUE) tl_sleep_seconds(0.001);
    int32_t h = tl_atomic_load(&r->head);
    int slot = h % FACE_QUEUE;
    r->q[slot].px = px, r->q[slot].k = k, r->q[slot].w = fw, r->q[slot].h = fh;
    tl_atomic_store(&r->head, h + 1);
}

static void face_end(MocapWizard* w, MwJobOut* o, FaceRun* r, char* note, size_t cap) {
    const MocapSource* s = &w->take.sources[r->fi];
    mocap_nn_close(r->nn);
    if (getenv("TLENDER_MV_TIME"))
        fprintf(stderr, "  tempo rosto: ler %.1f s, achar %.1f s, rede %.1f s, ajuste %.1f s, lingua %.1f s%c", r->ft[0], r->ft[1], r->ft[2],
                r->ft[3], r->ft[4], 10);
    float* tv = r->tf && r->got ? malloc(sizeof(float) * (size_t)r->got) : NULL;
    int tongue = face_arkit_find("tongueOut");
    if (tv && tongue >= 0) {
        mf_tongue_solve(r->tf, r->got, tv);
        for (int i = 0; i < r->got; i++) r->fr[i].arkit[tongue] = r->fr[i].raw[tongue] = tv[i];
    }
    free(tv), free(r->tf);
    MfActor* actor = NULL;
    if (r->trk && (actor = malloc(sizeof *actor)) != NULL) *actor = *mf_tracker_actor(r->trk);
    if (r->trk) mf_tracker_free(r->trk);
    double t0, t1;
    mw_span(w, &t0, &t1);
    int cap_frames = (int)(t1 * w->set.rate) + 2;
    MfFrame* take = r->got ? calloc((size_t)cap_frames, sizeof *take) : NULL;
    int nt = take ? mf_frames_to_take(r->fr, r->got, s->sync_offset, s->sync_scale, w->set.rate, t1, 0.3, take, cap_frames) : 0;
    if (nt > 0 && mw_face_alloc(&o->face, nt, 0.0, w->set.rate)) {
        o->face.source = r->fi;
        int ok = 0;
        for (int i = 0; i < nt; i++) {
            o->face.ok[i] = take[i].ok;
            memcpy(&o->face.arkit[(size_t)i * MF_ARKIT], take[i].arkit, sizeof(float) * MF_ARKIT);
            quat_from_mat(take[i].R, &o->face.head[(size_t)i * 4]);
            ok += take[i].ok;
        }
        // the shapes smoothed over the whole take without lag (mf_smooth_shapes; TLENDER_FACE_SMOOTH=0..3 to study)
        int smode = MW_FACE_SMOOTH;
        if (getenv("TLENDER_FACE_SMOOTH")) smode = atoi(getenv("TLENDER_FACE_SMOOTH"));
        mf_smooth_shapes(o->face.arkit, o->face.ok, nt, (float)w->set.rate, smode);
        snprintf(note, cap, TR(" Rosto (%s): %d de %d quadros."), s->name, ok, nt);
        o->face.fr = take, take = NULL; // the whole frames stay (MC10's solver)
        o->face.actor = actor, actor = NULL;
    } else {
        snprintf(note, cap, TR(" Rosto (%s): nenhum rosto achado."), s->name);
    }
    free(actor);
    free(take);
    free(r->fr);
}

static void track_face(MocapWizard* w, MwJobOut* o, char* note, size_t cap) {
    int fi = face_source(w);
    if (fi < 0) return;
    FaceRun* r = malloc(sizeof *r);
    if (!r) return;
    if (face_begin(w, fi, r, note, cap)) {
        const MocapSource* s = &w->take.sources[fi];
        for (int k = 0; k < r->n && !cancelled(w); k++) {
            say(w, 0.9f * k / r->n, TR("Rosto em %s: quadro %d de %d"), s->name, k + 1, r->n);
            int fw = 0, fh = 0;
            double fa = tl_time_seconds();
            uint8_t* px = video_in_read_rgba(s->path, VIDEO_MOVIE, k + 1, &fw, &fh);
            r->ft[0] += tl_time_seconds() - fa;
            if (!px) continue;
            face_frame(r, k, px, fw, fh);
            free(px);
        }
        face_end(w, o, r, note, cap);
    }
    free(r);
}

// model: NULL (the 3D guess by the network), or a temporal model's motion (FlowHMR's) that becomes the 3D guess: its
// still camera found from the 2D, the body re-placed per frame on the 2D (mocap_mono_prior_replace), then the usual
// solve fits the limbs to the picture with the model's depth and steadiness
static void track_mono_with(MocapWizard* w, MwJobOut* o, const MwMotion* model) {
    int si = w->mono_source;
    if (si < 0 || si >= w->take.source_count) {
        snprintf(o->msg, sizeof o->msg, "%s", TR("Nenhuma câmera escolhida para o corpo."));
        return;
    }
    const MocapSource* s = &w->take.sources[si];
    MocapMonoTracker mt;
    char err[512] = "";
    bool with3d = true;
    if (model) {
        with3d = false; // the 2D only: the model gives the 3D
        if (!mocap_mono_tracker_open(&mt, w->set.set, NN_DEVICE_AUTO, false, err, sizeof err)) {
            snprintf(o->msg, sizeof o->msg, "%s %s", TR("Faltam os modelos do mocap (Baixar modelos)."), err);
            return;
        }
    } else if (!mocap_mono_tracker_open(&mt, w->set.set, NN_DEVICE_AUTO, true, err, sizeof err)) {
        with3d = false;
        if (!mocap_mono_tracker_open(&mt, w->set.set, NN_DEVICE_AUTO, false, err, sizeof err)) {
            snprintf(o->msg, sizeof o->msg, "%s %s", TR("Faltam os modelos do mocap (Baixar modelos)."), err);
            return;
        }
    }
    int n = s->frame_count;
    { // the camera and the actor for the RTMW3D guess (the same lens the solve gets below)
        MocapMonoLens L;
        float hf0 = w->set.hfov_deg > 1 ? w->set.hfov_deg : 60.0f;
        L.width = s->width, L.height = s->height;
        L.fx = L.fy = s->width * 0.5f / tanf(hf0 * 0.5f * 3.14159265f / 180.0f);
        L.cx = s->width * 0.5f - 0.5f, L.cy = s->height * 0.5f - 0.5f;
        mocap_mono_tracker_set_lens(&mt, &L, w->found_height > 0 ? w->found_height : 1.75f);
    }
    // the face from the same reading of the video, on its own thread
    FaceRun* face = NULL;
    TlThread* face_th = NULL;
    if (w->set.face && face_source(w) == si && (face = malloc(sizeof *face)) != NULL) {
        if (face_begin(w, si, face, o->face_note, sizeof o->face_note)) face_th = tl_thread_start(face_worker, face); // none: here
        else free(face), face = NULL, o->face_done = true; // no models: the note says so
    }
    // the key frames for Claude: two a second, at most 96 over the take
    MocapClaudeFrame* cf = NULL;
    int ncf = 0, cstep = 1;
    if (w->set.claude && n > 0 && !model) {
        cstep = (int)((s->fps_nominal > 0 ? s->fps_nominal : 30.0) * 0.5 + 0.5);
        if (cstep < 1) cstep = 1;
        if (n / cstep > 96) cstep = (n + 95) / 96;
        cf = calloc((size_t)(n / cstep + 2), sizeof *cf);
    }
    float* obs = calloc((size_t)n * MMP_COUNT * 3, sizeof(float));
    float* prior = calloc((size_t)n * MMP_COUNT * 4, sizeof(float));
    double* t = malloc(sizeof(double) * (size_t)n);
    int fw = s->width, fh = s->height;
    for (int k = 0; obs && prior && t && k < n && !cancelled(w); k++) {
        say(w, 0.85f * k / n, TR("Rastreando %s: quadro %d de %d"), s->name, k + 1, n);
        t[k] = mocap_source_take_time(s, k);
        uint8_t* px = video_in_read_rgba(s->path, VIDEO_MOVIE, k + 1, &fw, &fh);
        if (!px) continue;
        MocapImage im = { px, fw, fh, fw * 4, 4 };
        if (cf && k % cstep == 0 && mocap_claude_frame(px, fw, fh, fw * 4, (float)t[k], &cf[ncf])) ncf++;
        float* ob = &obs[(size_t)k * MMP_COUNT * 3];
        mocap_mono_tracker_frame(&mt, &im, ob, &prior[(size_t)k * MMP_COUNT * 4], err, sizeof err);
        // a point on the frame's edge is the network's guess of one outside it: not a measure (mocap_presence.h)
        for (int p = 0; p < MMP_COUNT; p++)
            if (ob[p * 3 + 2] > 0 && !mocap_presence_in_frame(ob[p * 3], ob[p * 3 + 1], fw, fh)) ob[p * 3 + 2] = 0;
        if (face_th) face_push(face, k, px, fw, fh); // the face's thread frees it
        else {
            if (face) face_frame(face, k, px, fw, fh);
            free(px);
        }
    }
    if (face) {
        if (face_th) tl_atomic_store(&face->done, 1), tl_thread_join(face_th);
        face_end(w, o, face, o->face_note, sizeof o->face_note);
        o->face_done = true;
        free(face);
    }
    if (getenv("TLENDER_MV_TIME"))
        fprintf(stderr, "  tempo corpo: detector %.1f s, 2D %.1f s, 3D %.1f s (%s; %d quadros com 2 passes, %d virados)%c", mt.sec_detect,
                mt.sec_body, mt.sec_3d, mt.body3d ? "RTMW3D" : "BlazePose", mt.flip_frames, mt.facing_fixes, 10);
    if (getenv("TLENDER_MV_PRIOR") && obs && prior && t) { // the networks' frames as the solver gets them (to study the 3D guess)
        FILE* pf = tl_fopen(getenv("TLENDER_MV_PRIOR"), "wb");
        for (int k = 0; pf && k < n; k++) {
            fprintf(pf, "%d,%.4f", k, t[k]);
            for (int p = 0; p < MMP_COUNT; p++) {
                const float *ob = &obs[((size_t)k * MMP_COUNT + p) * 3], *pr = &prior[((size_t)k * MMP_COUNT + p) * 4];
                fprintf(pf, ",%.1f,%.1f,%.3f,%.4f,%.4f,%.4f,%.3f", ob[0], ob[1], ob[2], pr[0], pr[1], pr[2], pr[3]);
            }
            fputc(10, pf);
        }
        if (pf) fclose(pf);
    }
    mocap_mono_tracker_close(&mt);
    char model_note[200] = "";
    if (model && obs && prior && t && !cancelled(w)) { // the model's motion as the 3D guess, re-placed on the 2D
        say(w, 0.86f, "%s", TR("Encaixando o modelo na imagem..."));
        MocapMonoLens L;
        float hf = w->set.hfov_deg > 1 ? w->set.hfov_deg : 60.0f;
        L.width = fw, L.height = fh;
        L.fx = L.fy = fw * 0.5f / tanf(hf * 0.5f * 3.14159265f / 180.0f);
        L.cx = fw * 0.5f - 0.5f, L.cy = fh * 0.5f - 0.5f;
        float cam[12], rp = -1;
        const char* rs = getenv("TLENDER_MV_REPLACE_S"); // the re-placing's smoothing (seconds; 0.6)
        if (mocap_mono_prior_from_motion(model->joints, model->conf, model->frames, model->t0, model->rate, t, obs, n, &L, prior, cam, &rp)) {
            int own = mocap_mono_prior_replace(prior, n, t, obs, &L, rs ? (float)atof(rs) : 0.6f, NULL);
            with3d = true;
            snprintf(model_note, sizeof model_note, TR(" Modelo encaixado na imagem (%d de %d quadros recolocados)."), own, n);
        } else {
            snprintf(model_note, sizeof model_note, "%s", TR(" O modelo não encaixou na imagem: o corpo vem só do 2D."));
        }
    }
    // the 3D network's visibility or confidence of each joint (the prior's confidence is 0.3 + 0.7 of it; 0: no pose
    // that frame): which limbs are out of the frame (mocap_presence.h). A model's guess has no visibility: the 2D decides
    o->mono_vis = model ? NULL : malloc(sizeof(float) * (size_t)(n > 0 ? n : 1) * MBJ_COUNT);
    for (int k = 0; o->mono_vis && prior && k < n; k++)
        for (int j = 0; j < MBJ_COUNT; j++) {
            float c = prior[((size_t)k * MMP_COUNT + j) * 4 + 3];
            o->mono_vis[(size_t)k * MBJ_COUNT + j] = c > 0 && with3d ? (c - 0.3f) / 0.7f : -1.0f;
        }
    if (cancelled(w) || !obs || !prior || !t) {
        free(obs), free(prior), free(t);
        snprintf(o->msg, sizeof o->msg, "%s", cancelled(w) ? TR("Cancelado.") : TR("Sem memória."));
        return;
    }
    MocapMonoInput in;
    memset(&in, 0, sizeof in);
    in.frames = n, in.t = t, in.obs = obs, in.prior = with3d ? prior : NULL;
    float hf = w->set.hfov_deg > 1 ? w->set.hfov_deg : 60.0f;
    in.lens.width = fw, in.lens.height = fh;
    in.lens.fx = in.lens.fy = fw * 0.5f / tanf(hf * 0.5f * 3.14159265f / 180.0f);
    in.lens.cx = fw * 0.5f - 0.5f, in.lens.cy = fh * 0.5f - 0.5f;
    MocapMonoSettings ms;
    mocap_mono_defaults(&ms);
    ms.height = w->found_height > 0 ? w->found_height : 1.75f;
    ms.rigid_skeleton = true;
    MocapMonoResult res;
    memset(&res, 0, sizeof res);
    say(w, 0.88f, "%s", TR("Resolvendo o corpo em 3D..."));
    if (cf) { // Claude's look at the key frames: the 3D guess turned to face the way the picture shows
        if (ncf > 0) claude_review(w, o, cf, ncf, t, n, prior);
        for (int i = 0; i < ncf; i++) mocap_claude_frame_free(&cf[i]);
        free(cf), cf = NULL;
    }
    double ts0 = tl_time_seconds();
    bool solved = mocap_mono_solve(&in, &ms, &res, err, sizeof err);
    if (getenv("TLENDER_MV_TIME")) fprintf(stderr, "  tempo solve 3D: %.1f s%c", tl_time_seconds() - ts0, 10);
    if (!solved) {
        snprintf(o->msg, sizeof o->msg, "%s %s", TR("O corpo com uma câmera falhou:"), err);
    } else if (resample(&o->motion, res.t, res.frames, res.joints, res.conf, res.rot, res.contact, w->set.rate)) {
        if (res.rot) { // the skeleton the rotations belong to; the joints between video frames from them
            o->motion.profile = res.profile;
            for (int i = 0; i < o->motion.frames; i++) {
                float* J = &o->motion.joints[(size_t)i * MBJ_COUNT * 3];
                float root[3] = { J[0], J[1], J[2] };
                mocap_skel_fk(&o->motion.profile, root, (const float (*)[4]) & o->motion.rot[(size_t)i * MBJ_COUNT * 4], J);
            }
        }
        else mocap_skel_profile_default(&o->motion.profile, ms.height);
        o->motion_rot = res.rot != NULL;
        o->mono_cam = malloc(sizeof(float) * 12 * (size_t)o->motion.frames);
        if (o->mono_cam && res.cam)
            for (int i = 0; i < o->motion.frames; i++) {
                double tt = o->motion.t0 + i / o->motion.rate;
                int k = 0;
                while (k + 1 < res.frames && res.t[k + 1] <= tt) k++;
                memcpy(&o->mono_cam[(size_t)i * 12], &res.cam[(size_t)k * 12], sizeof(float) * 12);
            }
        o->ok = true;
        snprintf(o->msg, sizeof o->msg, TR("Uma câmera (%s%s): %d quadros, câmera a %.2f m do chão, erro 2D %.1f px."), s->name,
                 model ? "" : (with3d ? TR(", com a rede 3D") : ""), o->motion.frames, res.cam_height, res.reproj_px);
        if (model_note[0]) snprintf(o->msg + strlen(o->msg), sizeof o->msg - strlen(o->msg), "%s", model_note);
    }
    mocap_mono_result_free(&res);
    free(obs), free(prior), free(t);
}

static void track_mono(MocapWizard* w, MwJobOut* o) { track_mono_with(w, o, NULL); }

// The face of the first face source (Rosto, else Os dois) onto the take's clock

static void job_track(MocapWizard* w, MwJobOut* o) {
    char face_note[160] = "";
    double tm0 = tl_time_seconds();
    if (w->mode == MW_MODE_MULTI) track_multi(w, o);
    else if (w->mode == MW_MODE_MONO) track_mono(w, o);
    double tm1 = tl_time_seconds();
    if (cancelled(w)) {
        o->ok = false;
        snprintf(o->msg, sizeof o->msg, "%s", TR("Cancelado."));
        return;
    }
    char pres_note[200] = "";
    if (o->ok) dump_stage(&o->motion, "1_solve");
    if (o->ok && o->motion_rot && !o->external && (w->mode == MW_MODE_MONO || w->mode == MW_MODE_MULTI)) { // the trunk's spins of a few frames back
        mocap_motion_despin(&o->motion.profile, o->motion.frames, o->motion.rate, o->motion.joints, o->motion.rot);
        dump_stage(&o->motion, "1b_giros");
    }
    // the face first: its head and the chest kept toward it, then what the video does not show, then the shake
    double tm2 = tl_time_seconds();
    if (o->face_done) snprintf(face_note, sizeof face_note, "%s", o->face_note);
    else if (w->set.face) track_face(w, o, face_note, sizeof face_note);
    double tm3 = tl_time_seconds();
    if (o->ok && w->mode == MW_MODE_MONO) face_head(w, o);
    if (o->ok) dump_stage(&o->motion, "2_cabeca");
    if (o->ok) presence(w, o, pres_note, sizeof pres_note);
    if (o->ok) dump_stage(&o->motion, "3_presenca");
    if (o->ok && o->motion_rot && !o->external && (w->mode == MW_MODE_MULTI || (w->mode == MW_MODE_MONO && w->mono_source >= 0))) { // shake and pops out
        double fps = 0; // the body's camera; several: the fastest
        if (w->mode == MW_MODE_MONO) fps = w->take.sources[w->mono_source].fps_nominal;
        else
            for (int i = 0; i < w->take.source_count; i++)
                if (body_source(w, i) && w->take.sources[i].fps_nominal > fps) fps = w->take.sources[i].fps_nominal;
        mocap_motion_steady(&o->motion.profile, o->motion.frames, o->motion.rate, o->motion.joints, o->motion.rot,
                            (float)(fps > 0 ? fps : 30.0));
        find_contacts(&o->motion);
    }
    if (o->ok) dump_stage(&o->motion, "4_estavel");
    if (o->ok) quality(w, o);
    if (getenv("TLENDER_MV_TIME"))
        fprintf(stderr, "  tempo: corpo %.1f s, rosto %.1f s, o resto %.1f s%c", tm1 - tm0, tm3 - tm2,
                tl_time_seconds() - tm0 - (tm1 - tm0) - (tm3 - tm2), 10);
    if (w->mode == MW_MODE_FACE_ONLY) {
        o->ok = o->face.frames > 0;
        snprintf(o->msg, sizeof o->msg, "%s", o->ok ? TR("Só o rosto.") : TR("Nenhum rosto achado."));
    }
    size_t l = strlen(o->msg);
    snprintf(o->msg + l, sizeof o->msg - l, "%s%s%s", pres_note, face_note, o->claude_note);
    if (cancelled(w)) o->ok = false;
}

// --- 5. Cleanup ------------------------------------------------------------------------------------------------------------
static void job_clean(MocapWizard* w, MwJobOut* o) {
    say(w, 0.3f, "%s", TR("Limpando o movimento..."));
    char err[256] = "";
    const MwMotion* src = &w->motion;
    double a = w->clean_span[0], b = w->clean_span[1];
    if (b > a && w->clean.frames > 0) src = &w->clean; // a span redone on what was cleaned before
    if (mwx_clean(src, &w->clean_opt, a, b, &o->clean, err, sizeof err)) {
        o->ok = true;
        if (b > a) snprintf(o->msg, sizeof o->msg, TR("Trecho de %.2f s a %.2f s refeito (%s)."), a, b, mwx_clean_backend());
        else snprintf(o->msg, sizeof o->msg, TR("Movimento limpo: %d quadros (%s)."), o->clean.frames, mwx_clean_backend());
    } else {
        snprintf(o->msg, sizeof o->msg, "%s", err[0] ? err : TR("A limpeza falhou."));
    }
}

// --- Jobs ------------------------------------------------------------------------------------------------------------------
static int worker(void* arg) {
    MocapWizard* w = arg;
    MwJobOut* o = w->out;
    switch (o->job) {
    case MW_JOB_ANALYZE: job_analyze(w, o); break;
    case MW_JOB_SYNC: job_sync(w, o); break;
    case MW_JOB_CALIB: job_calib(w, o); break;
    case MW_JOB_TRACK: job_track(w, o); break;
    case MW_JOB_CLEAN: job_clean(w, o); break;
    default: break;
    }
    w->progress = 1.0f;
    tl_atomic_store(&w->finished, 1);
    return 0;
}

int mw_job_step(int job) {
    switch (job) {
    case MW_JOB_ANALYZE: return MW_STEP_SOURCES;
    case MW_JOB_SYNC: return MW_STEP_SYNC;
    case MW_JOB_CALIB: return MW_STEP_CALIB;
    case MW_JOB_TRACK: return MW_STEP_TRACK;
    case MW_JOB_CLEAN: return MW_STEP_CLEAN;
    default: return -1;
    }
}

int mw_step_job(int step) {
    static const int k[MW_STEP_COUNT] = { MW_JOB_ANALYZE, MW_JOB_SYNC, MW_JOB_CALIB, MW_JOB_TRACK, MW_JOB_CLEAN, MW_JOB_NONE };
    return step >= 0 && step < MW_STEP_COUNT ? k[step] : MW_JOB_NONE;
}

static bool usable(const MocapWizard* w, int step) { return w->state[step] == MW_DONE || w->state[step] == MW_STALE; }

bool mw_can_run(const MocapWizard* w, int step, const char** why) {
    const char* r = NULL;
    switch (step) {
    case MW_STEP_SOURCES:
        if (!w->take.source_count) r = N_("Adicione um vídeo, a webcam ou um celular.");
        break;
    case MW_STEP_SYNC:
        if (!w->take.source_count) r = N_("Adicione um vídeo, a webcam ou um celular.");
        else if (mw_needs_analysis(w)) r = N_("Espere a análise das fontes.");
        break;
    case MW_STEP_CALIB:
        if (!usable(w, MW_STEP_SYNC)) r = N_("Sincronize primeiro.");
        break;
    case MW_STEP_TRACK:
        if (!usable(w, MW_STEP_CALIB)) r = N_("Calibre primeiro.");
        break;
    case MW_STEP_CLEAN:
        if (!usable(w, MW_STEP_TRACK) || w->motion.frames < 2) r = N_("Rastreie o corpo primeiro.");
        break;
    case MW_STEP_APPLY:
        if (!usable(w, MW_STEP_TRACK)) r = N_("Rastreie primeiro.");
        break;
    default: r = "?";
    }
    if (why) *why = r;
    return r == NULL;
}

bool mw_start(MocapWizard* w, int job) {
    int step = mw_job_step(job);
    const char* why = NULL;
    if (step < 0 || w->thread) return false;
    if (!mw_can_run(w, step, &why)) {
        snprintf(w->status, sizeof w->status, "%s", TR(why));
        return false;
    }
    if (job == MW_JOB_ANALYZE && !mw_needs_analysis(w)) { // nothing new to look at
        w->state[MW_STEP_SOURCES] = MW_DONE;
        return false;
    }
    MwJobOut* o = calloc(1, sizeof *o);
    if (!o) return false;
    o->job = job;
    w->out = o;
    if (job == MW_JOB_TRACK) w->found_height = w->set.actor_height > 0 ? w->set.actor_height : 1.75f;
    tl_atomic_store(&w->cancel, 0);
    tl_atomic_store(&w->finished, 0);
    w->job = job;
    w->progress = 0.0f;
    snprintf(w->status, sizeof w->status, "%s", TR(mw_step_label(step)));
    w->state[step] = MW_RUNNING;
    w->thread = tl_thread_start(worker, w);
    if (!w->thread) { // no thread: run here
        worker(w);
    }
    return true;
}

static void hand_over(MocapWizard* w, MwJobOut* o) {
    switch (o->job) {
    case MW_JOB_ANALYZE:
        for (int i = 0; i < w->take.source_count; i++) {
            MwAnalysis* a = &o->an[i];
            if (!a->done) continue;
            MwSource* m = &w->src[i];
            free(m->kp), free(m->kp_seen), free(m->luma), free(m->motion);
            m->kp = a->kp, m->luma = a->luma, m->motion = a->motion;
            a->kp = a->luma = a->motion = NULL;
            m->frames = a->frames;
            m->kp_seen = m->kp ? malloc(sizeof(float) * (size_t)m->frames * NP * 3) : NULL;
            if (m->kp_seen) { // what the picture really shows (the calibration, the triangulation)
                memcpy(m->kp_seen, m->kp, sizeof(float) * (size_t)m->frames * NP * 3);
                const MocapSource* sv = &w->take.sources[i];
                for (int k = 0; k < m->frames; k++) {
                    uint8_t okp[23];
                    float* q = &m->kp_seen[(size_t)k * NP * 3];
                    mocap_presence_points(q, sv->width, sv->height, okp);
                    for (int p = 0; p < 23; p++)
                        if (!okp[p]) q[p * 3 + 2] = 0;
                }
            }
            m->analyzed = true;
            m->suggested_role = a->suggested;
            m->face_frac = a->face_frac, m->person_frac = a->person_frac;
            snprintf(m->note, sizeof m->note, "%s", a->note);
            if (!m->role_user) w->take.sources[i].role = a->suggested;
        }
        break;
    case MW_JOB_SYNC:
        if (o->sync_set) {
            for (int i = 0; i < w->take.source_count; i++) {
                MocapSource* s = &w->take.sources[i];
                free(w->src[i].wave);
                w->src[i].wave = o->wave[i], w->src[i].wave_count = o->wave_count[i], w->src[i].wave_rate = 100.0;
                o->wave[i] = NULL;
                if (w->src[i].manual) continue; // dragged by hand: kept
                s->sync_offset = o->offset[i], s->sync_scale = o->scale[i], s->sync_confidence = o->conf[i];
                if (o->method[i] != MOCAP_SYNC_NONE || s->sync_method != MOCAP_SYNC_CLOCK) s->sync_method = o->method[i];
            }
            // the take's clock starts with the earliest source
            double t0, t1;
            mw_span(w, &t0, &t1);
            if (t0 != 0.0)
                for (int i = 0; i < w->take.source_count; i++) w->take.sources[i].sync_offset -= t0;
            mocap_take_update_duration(&w->take);
            free(w->sync);
            w->sync = o->sync;
            o->sync = NULL;
        }
        break;
    case MW_JOB_CALIB:
        for (int i = 0; i < MW_MAX_SOURCES; i++) {
            mocap_cam_calib_free(&w->cam[i]);
            w->cam[i] = o->cam[i], w->cam_ok[i] = o->cam_ok[i];
            memset(&o->cam[i], 0, sizeof o->cam[i]);
        }
        w->mode = o->mode, w->mono_source = o->mono_source;
        w->calib_rms_px = o->rms, w->found_height = o->height;
        break;
    case MW_JOB_TRACK:
        mw_motion_free(&w->motion);
        w->motion = o->motion;
        memset(&o->motion, 0, sizeof o->motion);
        mw_face_free(&w->face);
        w->face = o->face;
        memset(&o->face, 0, sizeof o->face);
        free(w->mono_cam), free(w->quality), free(w->why);
        w->mono_cam = o->mono_cam, w->quality = o->quality, w->why = o->why;
        o->mono_cam = NULL, o->quality = NULL, o->why = NULL;
        memcpy(w->seg, o->seg, sizeof w->seg);
        w->seg_count = o->seg_count;
        w->presence = o->presence;
        memcpy(w->body_seen, o->body_seen, sizeof w->body_seen);
        if (w->motion.profile.height > 0) w->found_height = w->motion.profile.height;
        break;
    case MW_JOB_CLEAN:
        mw_motion_free(&w->clean);
        w->clean = o->clean;
        memset(&o->clean, 0, sizeof o->clean);
        break;
    default: break;
    }
}

bool mw_poll(MocapWizard* w) {
    if (!w->out || !tl_atomic_load(&w->finished)) return false;
    join(w);
    MwJobOut* o = w->out;
    w->out = NULL;
    int step = mw_job_step(o->job);
    if (o->ok) hand_over(w, o);
    else if (o->job == MW_JOB_ANALYZE) hand_over(w, o); // the sources that were finished stay analyzed
    if (step >= 0) {
        snprintf(w->report[step], sizeof w->report[step], "%s", o->msg);
        if (o->ok) {
            w->state[step] = MW_DONE;
            if (o->job == MW_JOB_ANALYZE && mw_needs_analysis(w)) w->state[step] = MW_TODO;
            if (o->job != MW_JOB_CLEAN || w->clean_span[1] <= w->clean_span[0]) stale_from(w, step + 1);
            else if (w->state[MW_STEP_APPLY] == MW_DONE) w->state[MW_STEP_APPLY] = MW_STALE;
        } else {
            w->state[step] = MW_FAILED;
            w->chain = false;
        }
    }
    w->clean_span[0] = w->clean_span[1] = 0.0;
    bool ok = o->ok;
    w->job = MW_JOB_NONE;
    snprintf(w->status, sizeof w->status, "%s", o->msg);
    out_free(o);
    if (ok && w->chain) { // "Fazer tudo": the next step that is not done yet, up to the cleanup
        int next = -1;
        for (int s = MW_STEP_SOURCES; s <= MW_STEP_CLEAN && next < 0; s++)
            if (w->state[s] != MW_DONE) next = s;
        if (next < 0 || (next == MW_STEP_SOURCES && !mw_needs_analysis(w)) || !mw_start(w, mw_step_job(next))) w->chain = false;
    }
    return true;
}

bool mw_start_all(MocapWizard* w) {
    if (w->thread) return false;
    for (int s = MW_STEP_SOURCES; s <= MW_STEP_CLEAN; s++) {
        if (w->state[s] == MW_DONE) continue;
        if (s == MW_STEP_SOURCES && !mw_needs_analysis(w)) {
            if (w->take.source_count) w->state[s] = MW_DONE;
            continue;
        }
        w->chain = true;
        if (mw_start(w, mw_step_job(s))) return true;
        w->chain = false;
        return false;
    }
    return false;
}

bool mw_run(MocapWizard* w, int job) {
    if (!mw_start(w, job)) return false;
    int step = mw_job_step(job);
    while (!tl_atomic_load(&w->finished)) tl_sleep_seconds(0.005);
    mw_poll(w);
    return step >= 0 && w->state[step] == MW_DONE;
}

bool mw_apply(MocapWizard* w, struct Scene* s, const MwxApplyOptions* o, char* err, size_t cap) {
    const char* why = NULL;
    if (!mw_can_run(w, MW_STEP_APPLY, &why)) {
        snprintf(err, cap, "%s", TR(why));
        return false;
    }
    const MwMotion* m = mw_result(w);
    MwxApplyReport rep;
    memset(&rep, 0, sizeof rep);
    bool ok = mwx_apply(s, m->frames > 1 ? m : NULL, w->face.frames > 0 ? &w->face : NULL, o, &rep, err, cap);
    if (ok) {
        w->applied = rep;
        w->has_applied = true;
        w->state[MW_STEP_APPLY] = MW_DONE;
        snprintf(w->report[MW_STEP_APPLY], sizeof w->report[MW_STEP_APPLY], "%s", rep.message);
    }
    return ok;
}
