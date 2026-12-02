// Sound in the app (app_audio.h).
#include "nla.h"
#include "app_audio.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "audio_device.h"
#include "audio_mix.h"
#include "i18n.h"
#include "platform.h"

static uint64_t s_plan_key;
static bool s_plan_set;
static int s_last_frame = INT_MIN;
static double s_seek_frame, s_seek_time = -1.0; // a play / seek in flight: the clock still reports the old position
// The frame Sync to Audio put on the playhead last (app_audio_synced): the timeline still on it did not jump, so the
// sound is not pulled back to it however far it played meanwhile (a slow program: many frames per UI frame)
static int s_synced_frame = INT_MIN;

static double scene_fps(const App* app) { return app->scene.fps > 0.0f ? (double)app->scene.fps : 24.0; }
static int64_t frame_sample(const App* app, double frame) {
    return (int64_t)llround(frame * audio_device_rate() / scene_fps(app));
}

Sequencer* app_seq(App* app) { return scene_sequencer(&app->scene); }

void app_audio_init(App* app) {
    (void)app;
    const char* null_dev = getenv("TLENDER_AUDIO_NULL");
    audio_device_init(null_dev && null_dev[0] && null_dev[0] != '0');
}

void app_audio_shutdown(App* app) {
    (void)app;
    audio_device_shutdown();
    audio_cache_shutdown();
}

void app_audio_file_loaded(App* app) {
    s_last_frame = INT_MIN; // no scrub for the jump to the file's frame
    audio_cache_refresh(); // files changed on disk load again; unused sounds go
    if (app->scene.seq) seq_touch(app->scene.seq);
}

static void start_seek(App* app, double frame, bool play) {
    if (play) audio_device_play(frame_sample(app, frame));
    else audio_device_seek(frame_sample(app, frame));
    s_seek_frame = frame;
    s_seek_time = tl_time_seconds();
}

static bool want_playing(const App* app) {
    return app->playing && app->play_dir >= 0 && fabsf(app->play_speed - 1.0f) < 1e-3f && !app->anim_render && s_plan_set;
}

void app_audio_tick(App* app) {
    Scene* s = &app->scene;
    Sequencer* q = s->seq;
    audio_device_collect();
    double fps = scene_fps(app);
    int rate = audio_device_rate();
    // sounds that loaded: their strips get the real length
    if (q) {
        for (int i = 0; i < q->sound_count; i++) {
            bool pending = false;
            for (int k = 0; k < q->strip_count && !pending; k++) pending = q->strips[k].sound == i && q->strips[k].len_pending;
            if (!pending) continue;
            AudioSound* a = audio_sound_acquire(q->sounds[i].path);
            if (a && a->state == AUDIO_SOUND_READY) {
                seq_update_length(q, i, a->duration, fps, false);
            } else if (!a || a->state == AUDIO_SOUND_ERROR) {
                for (int k = 0; k < q->strip_count; k++)
                    if (q->strips[k].sound == i) q->strips[k].len_pending = false; // keeps its placeholder length
                app_set_status(app, TR("Não foi possível ler o som %s: %s"), q->sounds[i].name, a ? TR(a->error) : "?");
            }
            audio_sound_release(a);
        }
    }
    // the plan follows the sequencer
    uint64_t key = mix_plan_key_scene(s, fps, rate); // 0: nothing audible (the sequencer's strips and the NLA clips' sounds)
    if (key != s_plan_key || (key && !s_plan_set)) {
        MixPlan* p = key ? mix_plan_build_scene(s, fps, rate) : NULL;
        s_plan_set = p != NULL;
        audio_device_set_plan(p);
        s_plan_key = key;
    }
    // playback with the timeline
    bool want = want_playing(app);
    double now = tl_time_seconds();
    if (want && !audio_device_playing()) {
        start_seek(app, s->frame_current, true);
    } else if (!want && audio_device_playing()) {
        audio_device_stop();
        s_seek_time = -1.0;
        s_synced_frame = INT_MIN;
    } else if (want && s_seek_time < 0.0 && s->frame_current != s_synced_frame) { // the playhead jumped (a click, the loop): the sound goes there
        double cs;
        if (audio_device_clock(&cs)) {
            double cf = cs * fps / rate;
            if (fabs(cf - (double)s->frame_current) > 3.0) start_seek(app, s->frame_current, false);
        }
    }
    if (s_seek_time >= 0.0 && now - s_seek_time > 0.6) s_seek_time = -1.0;
    // scrubbing: the playhead moved by hand plays one frame of sound (Blender's audio scrubbing)
    if (!app->playing && s->frame_current != s_last_frame && s_last_frame != INT_MIN && q && q->scrub && !app->anim_render &&
        s_plan_set)
        audio_device_scrub(frame_sample(app, s->frame_current), (int64_t)llround(rate / fps));
    else if (!want && s->frame_current != s_last_frame) // no scrub (render, scrubbing off): the position follows
        audio_device_seek(frame_sample(app, s->frame_current));
    s_last_frame = s->frame_current;
}

void app_audio_synced(int frame) { s_synced_frame = frame; }

bool app_audio_sync_frame(App* app, double* frame) {
    const Sequencer* q = app->scene.seq;
    if (!q || q->sync != SEQ_SYNC_AUDIO || !want_playing(app) || !audio_device_playing()) return false;
    double fps = scene_fps(app);
    double cs;
    bool ok = audio_device_clock(&cs);
    double cf = ok ? cs * fps / audio_device_rate() : 0.0;
    if (s_seek_time >= 0.0) { // waiting for the device to play from the new place: the frame holds
        if (ok && fabs(cf - s_seek_frame) < 2.0) {
            s_seek_time = -1.0;
        } else {
            *frame = app->scene.frame_current;
            return true;
        }
    }
    if (!ok) return false;
    *frame = cf;
    return true;
}

// --- Adding sounds ---------------------------------------------------------------------------------------------------

bool app_audio_is_sound_file(const char* path) {
    const char* dot = strrchr(path, '.');
    if (!dot) return false;
    char ext[16];
    size_t n = strlen(dot + 1);
    if (n >= sizeof ext) return false;
    for (size_t i = 0; i <= n; i++) ext[i] = (char)tolower((unsigned char)dot[1 + i]);
    const char* list = audio_file_extensions();
    size_t el = strlen(ext);
    for (const char* p = list; *p;) {
        const char* e = strchr(p, ';');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == el && strncmp(p, ext, len) == 0) return true;
        if (!e) break;
        p = e + 1;
    }
    return false;
}

int app_audio_add_sound(App* app, const char* path, int channel, double frame) {
    Sequencer* q = app_seq(app);
    if (!q) return -1;
    double fps = scene_fps(app);
    AudioSound* a = audio_sound_acquire(path);
    if (!a) return -1;
    double t0 = tl_time_seconds(); // a short wait: most files decode in a few ms, long ones keep loading after
    while (a->state == AUDIO_SOUND_LOADING && tl_time_seconds() - t0 < 0.3) tl_sleep_seconds(0.002);
    if (a->state == AUDIO_SOUND_ERROR) {
        app_set_status(app, TR("Não foi possível ler o som: %s"), TR(a->error));
        audio_sound_release(a);
        return -1;
    }
    int snd = seq_sound_add(q, path);
    bool ready = a->state == AUDIO_SOUND_READY;
    double len = ready ? a->duration * fps : fps; // a placeholder second while it loads
    if (len < 1.0) len = 1.0;
    int i = snd >= 0 ? seq_strip_add(q, snd, channel, frame, len, NULL) : -1;
    if (i >= 0) {
        q->strips[i].len_pending = !ready;
        undo_push(app, N_("Adicionar som"));
        app_set_status(app, ready ? TR("Som adicionado: %s (%.2f s, %s)") : TR("Som adicionado: %s (carregando...)"),
                       q->strips[i].name, a->duration, a->codec);
    }
    if (snd >= 0 && seq_sound_users(q, snd) == 0) seq_sound_remove_unused(q);
    audio_sound_release(a);
    return i;
}

void app_audio_add_sound_dialog(App* app, int channel, double frame) {
    char path[1024] = "";
    if (!platform_file_dialog_ext(app->window, false, TR("Arquivos de som"), audio_file_extensions(), path, sizeof path)) return;
    app_audio_add_sound(app, path, channel, frame);
}

// --- Rendering the sound -------------------------------------------------------------------------------------------

bool app_audio_has_sound(App* app) {
    const Sequencer* q = app->scene.seq;
    for (int i = 0; q && i < q->strip_count; i++)
        if (!q->strips[i].mute && seq_channel_audible(q, q->strips[i].channel)) return true;
    NlaSound snd;
    for (int t = 0; t < nla_track_total(&app->scene); t++) { // a clip of the NLA with a sound (nla.h)
        const NlaTrack* tr = nla_track_c(&app->scene, t);
        for (int k = 0; k < tr->count; k++)
            if (nla_sounds_at(&app->scene, tr->strips[k].start, 24.0f, &snd, 1)) return true;
    }
    return false;
}

float* app_audio_render_range(App* app, int first, int last, int rate, int channels, int64_t* frames) {
    *frames = 0;
    if (last < first) return NULL;
    double fps = scene_fps(app);
    int er = audio_engine_rate();
    MixPlan* p = mix_plan_build_scene(&app->scene, fps, er);
    if (!p) return NULL;
    for (int i = 0; i < p->count; i++) audio_sound_wait(p->strips[i].sound);
    int64_t a = (int64_t)llround((double)first * er / fps), b = (int64_t)llround((double)(last + 1) * er / fps);
    float* mix = audio_mix_range(p, a, b - a, 2);
    mix_plan_free(p);
    if (!mix) return NULL;
    int64_t n = b - a;
    if (rate != er) {
        float* r = NULL;
        int64_t m = 0;
        bool ok = audio_resample(mix, n, 2, er, rate, &r, &m);
        free(mix);
        if (!ok) return NULL;
        mix = r;
        n = m;
    }
    if (channels == 1)
        for (int64_t i = 0; i < n; i++) mix[i] = 0.5f * (mix[2 * i] + mix[2 * i + 1]);
    *frames = n;
    return mix;
}

bool app_audio_mixdown(App* app, const char* path, int format, int rate, int channels, char* err, size_t err_cap) {
    int64_t n = 0;
    const Scene* s = &app->scene;
    float* mix = app_audio_render_range(app, s->frame_start, s->frame_end, rate, channels, &n);
    if (!mix) {
        snprintf(err, err_cap, "%s", TR("A cena não tem sons audíveis"));
        return false;
    }
    bool ok = audio_write_wav(path, mix, n, channels, rate, format, err, err_cap);
    free(mix);
    return ok;
}

void app_audio_mixdown_dialog(App* app) {
    if (!app_audio_has_sound(app)) {
        app_set_status(app, "%s", TR("A cena não tem sons audíveis"));
        return;
    }
    char path[1024] = "mixdown.wav";
    if (app->filepath[0]) {
        snprintf(path, sizeof path, "%s", app->filepath);
        char* dot = strrchr(path, '.');
        if (dot && !strpbrk(dot, "/\\")) *dot = '\0';
        size_t l = strlen(path);
        snprintf(path + l, sizeof path - l, ".wav");
    }
    if (!platform_file_dialog_ext(app->window, true, TR("Áudio WAV"), "wav", path, sizeof path)) return;
    char err[256] = "";
    double t0 = tl_time_seconds();
    int rate = app->scene.render.out.audio_mixrate > 0 ? app->scene.render.out.audio_mixrate : AUDIO_DEFAULT_RATE;
    int ch = app->scene.render.out.audio_channels == 1 ? 1 : 2;
    if (app_audio_mixdown(app, path, AUDIO_WAV_S16, rate, ch, err, sizeof err))
        app_set_status(app, TR("Áudio salvo: %s (%.2f s)"), path, tl_time_seconds() - t0);
    else
        app_set_status(app, TR("Erro ao salvar o áudio: %s"), err);
}

void app_audio_status_text(App* app, char* out, size_t cap) {
    (void)app;
    AudioDeviceStatus st;
    audio_device_status(&st);
    static const char* const states[3] = { N_("parado"), N_("tocando"), N_("scrub") };
    int loading = audio_cache_loading();
    double pos = st.rate > 0 ? (double)st.position / st.rate : 0.0;
    float pk = st.peak[0] > st.peak[1] ? st.peak[0] : st.peak[1];
    char db[32];
    if (pk > 1e-5f) snprintf(db, sizeof db, "%.1f dB", 20.0 * log10(pk));
    else snprintf(db, sizeof db, "-inf dB");
    int n = snprintf(out, cap, TR("Áudio: %s, %d Hz, %s em %.3f s, pico %s"), st.hardware ? st.name : TR("sem dispositivo (nulo)"),
                     st.rate, TR(states[st.state >= 0 && st.state < 3 ? st.state : 0]), pos, db);
    if (loading && n > 0 && (size_t)n < cap) snprintf(out + n, cap - (size_t)n, TR(", %d som(ns) carregando"), loading);
}
