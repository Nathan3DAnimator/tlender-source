// TLENDER_SMOKE=playsync: Sync to Audio keeps the scene's frame rate when the program is slow. Each UI frame is made to
// take 150 ms (about 6 FPS, the scene at 24 fps: 4 frames per UI frame). (1) Without sound, with Play Every Frame left
// on from an earlier choice (app->play_every_frame, the session's): the playhead follows the clock. (2) With a sound
// strip (a 12 s tone written to %TEMP%; run with TLENDER_AUDIO_NULL=1 for the silent device on the clock): the playhead
// follows the sound and the sound is not pulled back to it every UI frame (it was, more than 3 frames apart, and the
// playback crawled). Ends "playsync: OK" or "playsync: FALHOU".
#include "app_audio.h"
#include "sequencer.h"
static struct {
    int bad, stage, base_pos, f0;
    double t0;
    bool slow;
    char wav[512];
} g_ps;

static void playsync_frame(void) { // app_smoke_input: every UI frame
    if (g_ps.slow) tl_sleep_seconds(0.15);
}

static bool ps_write_tone(const char* path, int seconds) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    const int rate = 48000, n = rate * seconds;
    uint32_t data = (uint32_t)n * 2, riff = 36 + data, fmt_len = 16, byte_rate = (uint32_t)rate * 2, srate = (uint32_t)rate;
    uint16_t pcm = 1, ch = 1, align = 2, bits = 16;
    fwrite("RIFF", 1, 4, f), fwrite(&riff, 4, 1, f), fwrite("WAVEfmt ", 1, 8, f), fwrite(&fmt_len, 4, 1, f);
    fwrite(&pcm, 2, 1, f), fwrite(&ch, 2, 1, f), fwrite(&srate, 4, 1, f), fwrite(&byte_rate, 4, 1, f);
    fwrite(&align, 2, 1, f), fwrite(&bits, 2, 1, f), fwrite("data", 1, 4, f), fwrite(&data, 4, 1, f);
    for (int i = 0; i < n; i++) {
        int16_t v = (int16_t)(3000.0 * sin(2.0 * 3.14159265358979 * 220.0 * i / rate));
        fwrite(&v, 2, 1, f);
    }
    fclose(f);
    return true;
}

static void ps_start(App* app) {
    app_set_frame(app, 1);
    if (!app->playing) app_toggle_play(app);
    g_ps.f0 = app->scene.frame_current;
    g_ps.t0 = tl_time_seconds();
    g_ps.slow = true;
}

// After 3 s of slow playback: the frames played against the clock's
static bool ps_measure(App* app, const char* what) {
    double el = tl_time_seconds() - g_ps.t0;
    if (el < 3.0) return false;
    g_ps.slow = false;
    int played = app->scene.frame_current - g_ps.f0;
    double h = 0.0;
    bool av = app_audio_sync_frame(app, &h);
    if (app->playing) app_toggle_play(app);
    double want = el * app->scene.fps;
    bool ok = played >= 0.85 * want && played <= 1.15 * want;
    if (!ok) g_ps.bad++;
    sm_log("playsync: %s: %d quadros em %.2f s a ~6 FPS (o relógio pede %.0f; pelo som: %d)%s", what, played, el, want, av ? 1 : 0,
           ok ? "" : "  ERRADO");
    return true;
}

static bool playsync_step(App* app, int step) {
    Scene* s = &app->scene;
    (void)step;
    if (step == 0) {
        memset(&g_ps, 0, sizeof g_ps);
        if (ui_splash_is_open()) ui_splash_dismiss();
        sm_back_to_object(app);
        app_set_workspace(app, WS_LAYOUT);
        g_ps.base_pos = app->undo_pos;
        s->fps = 24.0f;
        s->frame_start = 1, s->frame_end = 2000;
        s->use_preview = false;
        Sequencer* q = app_seq(app);
        if (q) q->sync = SEQ_SYNC_AUDIO;
        app->play_every_frame = true; // chosen in another file earlier: the scene's Sync to Audio wins
        ps_start(app);
        g_ps.stage = 1;
        return true;
    }
    if (g_ps.stage == 1) {
        if (!ps_measure(app, "sem som")) return true;
        app->play_every_frame = false;
        const char* tmp = getenv("TEMP");
        snprintf(g_ps.wav, sizeof g_ps.wav, "%s\\tlender_playsync_tone.wav", tmp ? tmp : ".");
        if (!ps_write_tone(g_ps.wav, 12) || app_audio_add_sound(app, g_ps.wav, 1, 1.0) < 0) {
            g_ps.bad++;
            sm_log("playsync: não deu para pôr o som de teste (%s)  ERRADO", g_ps.wav);
            g_ps.stage = 4;
            return true;
        }
        Sequencer* q = app_seq(app);
        if (q) q->sync = SEQ_SYNC_AUDIO;
        g_ps.t0 = tl_time_seconds();
        g_ps.stage = 2;
        return true;
    }
    if (g_ps.stage == 2) { // the sound loads (its length, the mix plan)
        if (tl_time_seconds() - g_ps.t0 < 1.5) return true;
        ps_start(app);
        g_ps.stage = 3;
        return true;
    }
    if (g_ps.stage == 3) {
        if (!ps_measure(app, "com som")) return true;
        g_ps.stage = 4;
        return true;
    }
    g_ps.slow = false;
    if (app->playing) app_toggle_play(app);
    app_undo_goto(app, g_ps.base_pos);
    if (g_ps.wav[0]) remove(g_ps.wav);
    sm_log(g_ps.bad ? "playsync: FALHOU (%d coisa(s) fora do esperado)" : "playsync: OK (%d coisa(s) fora do esperado)", g_ps.bad);
    return false;
}
