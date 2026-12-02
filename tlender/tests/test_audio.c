// Audio and the sequencer (tlender_tests audio): decoders against Blender's aud (tools/audio_ref.py), the resampler,
// the waveform peaks, the mixer (gains, pan, fades, curves, cuts without clicks), the strip operations, the output's
// clock (the null device) and the files.
#include "audio.h"
#include "audio_device.h"
#include "audio_mix.h"
#include "sequencer.h"
#include "videoout.h"
#include "blend_import.h"
#include "blend_export.h"

#ifndef TLENDER_SOURCE_DIR
#define TLENDER_SOURCE_DIR "."
#endif

static const double AU_PI = 3.14159265358979323846;

static bool au_read_ref(const char* name, AudioPcm* out) {
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/audio/%s.ref.wav", TLENDER_SOURCE_DIR, name);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* b = malloc((size_t)n);
    bool ok = b && fread(b, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    char err[128];
    ok = ok && audio_decode_wav(b, (size_t)n, out, err, sizeof err);
    free(b);
    return ok;
}

// Best offset (b shifted by off matches a) within +-range, by correlation of channel 0, and the SNR over the overlap.
static double au_snr(const AudioPcm* a, const AudioPcm* b, int range, int* best_off) {
    double best = -1e30;
    int bo = 0;
    for (int off = -range; off <= range; off++) {
        double dot = 0.0;
        for (int64_t i = 2000; i + 2000 < a->frames; i += 3) {
            int64_t j = i + off;
            if (j < 0 || j >= b->frames) continue;
            dot += (double)a->data[i * a->channels] * b->data[j * b->channels];
        }
        if (dot > best) {
            best = dot;
            bo = off;
        }
    }
    double sig = 0.0, err = 0.0;
    for (int64_t i = 2000; i + 2000 < a->frames; i++) {
        int64_t j = i + bo;
        if (j < 0 || j >= b->frames) continue;
        for (int c = 0; c < a->channels && c < b->channels; c++) {
            double x = a->data[i * a->channels + c], y = b->data[j * b->channels + c];
            sig += x * x;
            err += (x - y) * (x - y);
        }
    }
    *best_off = bo;
    return err > 0.0 ? 10.0 * log10(sig / err) : 200.0;
}

static void test_audio_decoders(void) {
    char list[1024];
    snprintf(list, sizeof list, "%s/tests/data/audio/refs.txt", TLENDER_SOURCE_DIR);
    FILE* f = tl_fopen(list, "rb");
    CHECK(f != NULL, "áudio: tests/data/audio/refs.txt (rode tools/audio_ref.py)");
    if (!f) return;
    char line[256];
    int lossless = 0, lossy = 0, skipped = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        char name[128];
        int frames = 0, channels = 0, rate = 0;
        if (sscanf(line, "%127s %d %d %d", name, &frames, &channels, &rate) != 4) continue;
        AudioPcm ref, got;
        bool ref_ok = au_read_ref(name, &ref);
        CHECK(ref_ok, "áudio: referência de %s", name);
        if (!ref_ok) continue;
        char path[1024], err[160] = "";
        snprintf(path, sizeof path, "%s/tests/data/audio/%s", TLENDER_SOURCE_DIR, name);
        double t0 = tl_time_seconds();
        bool ok = audio_decode_file(path, &got, err, sizeof err);
        double dt = tl_time_seconds() - t0;
        bool is_lossless = strstr(name, ".wav") || strstr(name, ".flac");
        if (!ok && !is_lossless) { // Ogg / Opus need the Web Media Extensions in Media Foundation
            printf("  (sem decodificador para %s: %s)\n", name, err);
            skipped++;
            audio_pcm_free(&ref);
            continue;
        }
        CHECK(ok, "áudio: decodificar %s (%s)", name, err);
        if (!ok) {
            audio_pcm_free(&ref);
            continue;
        }
        CHECK(got.channels == channels && got.rate == rate, "áudio: %s: %d canais a %d Hz (esperado %d a %d)", name,
              got.channels, got.rate, channels, rate);
        if (is_lossless) {
            lossless++;
            double md = 0.0;
            int64_t n = got.frames < ref.frames ? got.frames : ref.frames;
            for (int64_t i = 0; i < n * channels; i++) {
                double d = fabs((double)got.data[i] - ref.data[i]);
                if (d > md) md = d;
            }
            CHECK(got.frames == ref.frames && md < 1e-6, "áudio: %s igual ao aud do Blender (%lld x %lld quadros, dif. máx. %g)",
                  name, (long long)got.frames, (long long)ref.frames, md);
            printf("  %-18s %-16s %lld quadros, dif. máx. %.2g (%.1f ms)\n", name, got.codec, (long long)got.frames, md,
                   dt * 1000.0);
        } else {
            lossy++;
            int off = 0;
            double snr = au_snr(&ref, &got, 3000, &off);
            // AAC's perceptual noise substitution makes each decoder synthesize its own noise in the noisy bands: the
            // waveforms differ there, the loudness does not (compared in blocks of 1024 samples)
            bool aac = strstr(name, ".aac") != NULL;
            double env = 0.0; // worst block loudness difference (dB) where the signal is not near silence
            for (int64_t blk = 2048; blk + 1024 + 2048 < ref.frames; blk += 1024) {
                double ea = 0.0, eb = 0.0;
                for (int64_t i = blk; i < blk + 1024; i++) {
                    int64_t j = i + off;
                    if (j < 0 || j >= got.frames) continue;
                    for (int c = 0; c < channels; c++) {
                        ea += (double)ref.data[i * channels + c] * ref.data[i * channels + c];
                        eb += (double)got.data[j * channels + c] * got.data[j * channels + c];
                    }
                }
                if (ea > 1e-3) env = fmax(env, fabs(10.0 * log10((eb + 1e-12) / ea)));
            }
            CHECK(snr > (aac ? 15.0 : 30.0) && env < 1.0, "áudio: %s contra o aud do Blender: %.1f dB, volume por bloco %.2f dB (deslocamento %d)",
                  name, snr, env, off);
            if (strstr(name, ".mp3"))
                CHECK(off == 0 && got.frames == ref.frames, "áudio: %s sem o atraso do codificador (deslocamento %d, %lld quadros)",
                      name, off, (long long)got.frames);
            printf("  %-18s %-16s %lld quadros (aud %lld), deslocamento %d, %.1f dB, volume %.2f dB (%.1f ms)\n", name, got.codec,
                   (long long)got.frames, (long long)ref.frames, off, snr, env, dt * 1000.0);
        }
        audio_pcm_free(&got);
        audio_pcm_free(&ref);
    }
    fclose(f);
    CHECK(lossless >= 7 && lossy >= 3, "áudio: %d arquivos sem perdas e %d com perdas conferidos (%d sem decodificador)",
          lossless, lossy, skipped);
}

static void test_audio_wav_formats(void) {
    const int n = 1000;
    float* src = malloc((size_t)n * 2 * sizeof(float));
    for (int i = 0; i < n; i++) {
        src[2 * i] = (float)sin(i * 0.05) * 0.9f;
        src[2 * i + 1] = (float)cos(i * 0.031) * 0.7f;
    }
    static const double tol[AUDIO_WAV_COUNT] = { 1.0 / 32767, 1.0 / 8388607, 1.0 / 2147483647.0 * 2, 0.0 };
    for (int fmt = 0; fmt < AUDIO_WAV_COUNT; fmt++) {
        size_t size = 0;
        uint8_t* b = audio_wav_bytes(src, n, 2, 44100, fmt, &size);
        AudioPcm p;
        char err[64];
        bool ok = b && audio_decode_wav(b, size, &p, err, sizeof err);
        double md = 0.0;
        for (int i = 0; ok && i < n * 2; i++) md = fmax(md, fabs((double)p.data[i] - src[i]));
        CHECK(ok && p.frames == n && p.channels == 2 && p.rate == 44100 && md <= tol[fmt] * 1.01 + 1e-9,
              "áudio: WAV formato %d ida e volta (dif. %g)", fmt, md);
        // damaged files: cut at every few bytes, never a crash
        for (size_t cut = 0; b && cut < size; cut += 37) {
            AudioPcm q;
            if (audio_decode_wav(b, cut, &q, err, sizeof err)) audio_pcm_free(&q);
        }
        if (ok) audio_pcm_free(&p);
        free(b);
    }
    // FLAC: truncated and with garbage, no crash
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/audio/stereo_s16.flac", TLENDER_SOURCE_DIR);
    FILE* f = tl_fopen(path, "rb");
    if (f) {
        uint8_t buf[60000];
        size_t len = fread(buf, 1, sizeof buf, f);
        fclose(f);
        int good = 0;
        for (size_t cut = 40; cut < len; cut += 1777) {
            AudioPcm q;
            char err[64];
            if (audio_decode_flac(buf, cut, &q, err, sizeof err)) {
                good++;
                audio_pcm_free(&q);
            }
        }
        for (size_t i = 500; i < len; i += 911) buf[i] ^= 0x5A;
        AudioPcm q;
        char err[64];
        if (audio_decode_flac(buf, len, &q, err, sizeof err)) audio_pcm_free(&q);
        CHECK(good > 0, "áudio: FLAC cortado ainda decodifica o começo");
    }
    free(src);
}

static void test_audio_resample(void) {
    // a 1 kHz sine from 44.1 to 48 kHz and from 48 to 22.05 kHz against the analytic sine (the middle, away from the
    // edges where the kernel sees zeros)
    const int rates[3][2] = { { 44100, 48000 }, { 48000, 22050 }, { 22050, 96000 } };
    for (int k = 0; k < 3; k++) {
        int sr = rates[k][0], dr = rates[k][1];
        int n = sr / 2;
        float* in = malloc((size_t)n * sizeof(float));
        for (int i = 0; i < n; i++) in[i] = (float)sin(2.0 * AU_PI * 1000.0 * i / sr) * 0.8f;
        float* out = NULL;
        int64_t m = 0;
        double t0 = tl_time_seconds();
        bool ok = audio_resample(in, n, 1, sr, dr, &out, &m);
        double dt = tl_time_seconds() - t0;
        double err = 0.0;
        for (int64_t j = m / 8; ok && j < m - m / 8; j++) {
            double want = sin(2.0 * AU_PI * 1000.0 * (double)j / dr) * 0.8;
            err = fmax(err, fabs(out[j] - want));
        }
        CHECK(ok && m == (int64_t)llround((double)n * dr / sr) && err < 3e-4, "áudio: reamostrar %d -> %d Hz: %lld quadros, erro %.2g",
              sr, dr, (long long)m, err);
        printf("  reamostrar %d -> %d Hz: erro máx. %.2g (%.1f dB), %.2f ms por segundo de som\n", sr, dr, err,
               20.0 * log10(err / 0.8), dt * 1000.0 / 0.5);
        free(in);
        free(out);
    }
    // aliasing: 20 kHz at 48 kHz down to 22.05 kHz falls above the new Nyquist and must go away
    int n = 24000;
    float* in = malloc((size_t)n * sizeof(float));
    for (int i = 0; i < n; i++) in[i] = (float)sin(2.0 * AU_PI * 20000.0 * i / 48000.0);
    float* out = NULL;
    int64_t m = 0;
    audio_resample(in, n, 1, 48000, 22050, &out, &m);
    double rms = 0.0;
    for (int64_t j = m / 4; j < m - m / 4; j++) rms += (double)out[j] * out[j];
    rms = sqrt(rms / (double)(m / 2));
    CHECK(rms < 1e-3, "áudio: 20 kHz filtrado ao reamostrar para 22,05 kHz (resto %.2g = %.0f dB)", rms, 20.0 * log10(rms + 1e-12));
    free(in);
    free(out);
    // a constant stays constant (gain 1)
    float dc[4000];
    for (int i = 0; i < 4000; i++) dc[i] = 0.5f;
    audio_resample(dc, 4000, 1, 44100, 48000, &out, &m);
    CHECK(fabs(out[m / 2] - 0.5f) < 2e-4, "áudio: ganho 1 no reamostrador (%.6f)", out[m / 2]);
    free(out);
}

static void test_audio_downmix_peaks(void) {
    float s6[6] = { 1.0f, 0.0f, 0.5f, 0.9f, 0.2f, 0.4f }, o[2];
    int ch = audio_downmix(s6, 1, 6, o);
    CHECK(ch == 2 && fabsf(o[0] - (1.0f + 0.70710678f * 0.5f + 0.70710678f * 0.2f)) < 1e-6 &&
              fabsf(o[1] - (0.70710678f * 0.5f + 0.70710678f * 0.4f)) < 1e-6,
          "áudio: downmix 5.1 para estéreo (%f, %f)", o[0], o[1]);
    // peaks of a ramp -1..1 against brute force
    const int64_t n = 100000;
    float* d = malloc((size_t)n * sizeof(float));
    for (int64_t i = 0; i < n; i++) d[i] = (float)(-1.0 + 2.0 * i / (n - 1)) * (float)((i % 7) ? 1 : 0.5);
    AudioPeaks pk;
    audio_peaks_build(d, n, 1, &pk);
    CHECK(pk.levels >= 10 && pk.level[0].count == (n + 63) / 64, "áudio: %d níveis de picos", pk.levels);
    bool okr = true;
    const int64_t ranges[5][2] = { { 0, 64 }, { 100, 5000 }, { 12345, 99999 }, { 0, n }, { 64000, 64128 } };
    for (int r = 0; r < 5; r++) {
        float mn, mx, rms;
        audio_peaks_range(&pk, ranges[r][0], ranges[r][1], &mn, &mx, &rms);
        // the buckets cover the range (at most a bucket more on each side)
        float bmn = 1e9f, bmx = -1e9f;
        for (int64_t i = ranges[r][0]; i < ranges[r][1]; i++) {
            bmn = fminf(bmn, d[i]);
            bmx = fmaxf(bmx, d[i]);
        }
        if (mn > bmn + 1e-4f || mx < bmx - 1e-4f) okr = false;
    }
    CHECK(okr, "áudio: picos cobrem o mínimo e o máximo de cada intervalo");
    audio_peaks_free(&pk);
    free(d);
}

// --- Mixer ---------------------------------------------------------------------------------------------------------

#define AU_RATE 48000
static float* au_tone(int64_t n, int channels, double freq) {
    float* d = malloc((size_t)n * channels * sizeof(float));
    for (int64_t i = 0; i < n; i++)
        for (int c = 0; c < channels; c++) d[i * channels + c] = (float)(0.5 * sin(2.0 * AU_PI * freq * (c + 1) * i / AU_RATE));
    return d;
}

static void au_seq_with(Sequencer* q, const char* key, int channel, double start, double len) {
    int s = seq_sound_add(q, key);
    seq_strip_add(q, s, channel, start, len, NULL);
}

static double au_max_diff(const float* a, const float* b, int64_t n) {
    double md = 0.0;
    for (int64_t i = 0; i < n; i++) md = fmax(md, fabs((double)a[i] - b[i]));
    return md;
}

static void test_audio_mixer(void) {
    if (audio_engine_rate() != AU_RATE) audio_set_engine_rate(AU_RATE);
    const double fps = 24.0;
    const int64_t n = AU_RATE * 2; // 2 s = 48 frames
    float* tone = au_tone(n, 2, 300.0);
    AudioSound* snd = audio_sound_from_samples("gen:mix-tone", tone, n, 2, AU_RATE);
    CHECK(snd && snd->state == AUDIO_SOUND_READY && snd->frames == n && snd->channels == 2, "áudio: som gerado no cache");
    Sequencer q;
    seq_init(&q);
    au_seq_with(&q, "gen:mix-tone", 1, 10.0, 48.0);
    MixPlan* p = mix_plan_build(&q, fps, AU_RATE);
    CHECK(p && p->count == 1 && p->strips[0].vis0 == 20000 && p->strips[0].vis1 == 116000, "áudio: plano (%lld..%lld)",
          p ? (long long)p->strips[0].vis0 : 0, p ? (long long)p->strips[0].vis1 : 0);
    float* out = malloc((size_t)(n + 48000) * 2 * sizeof(float));
    audio_mix(p, 20000, (int)n, out);
    CHECK(au_max_diff(out, tone, n * 2) == 0.0, "áudio: mixer toca o som exato a partir do quadro 10");
    audio_mix(p, 0, 20000, out);
    bool silent = true;
    for (int i = 0; i < 40000; i++) silent &= out[i] == 0.0f;
    CHECK(silent, "áudio: silêncio antes da strip");
    mix_plan_free(p);

    // volume, pan, scene volume, mute, solo
    SeqStrip* st = &q.strips[0];
    st->volume = 0.5f;
    st->pan = 1.0f;
    q.volume = 0.8f;
    seq_touch(&q);
    p = mix_plan_build(&q, fps, AU_RATE);
    audio_mix(p, 20000, 1000, out);
    double el = 0.0, er = 0.0;
    for (int i = 0; i < 1000; i++) {
        el = fmax(el, fabs(out[2 * i]));
        er = fmax(er, fabs(out[2 * i + 1] - tone[2 * i + 1] * 0.4f));
    }
    CHECK(el == 0.0 && er < 1e-7, "áudio: pan +1 cala a esquerda, volume 0,5 x cena 0,8 na direita (%g %g)", el, er);
    mix_plan_free(p);
    st->pan = -0.5f;
    p = mix_plan_build(&q, fps, AU_RATE);
    audio_mix(p, 20000, 1000, out);
    er = 0.0;
    for (int i = 0; i < 1000; i++) {
        er = fmax(er, fabs(out[2 * i] - tone[2 * i] * 0.4f));
        er = fmax(er, fabs(out[2 * i + 1] - tone[2 * i + 1] * 0.4f * 0.5f));
    }
    CHECK(er < 1e-7, "áudio: pan -0,5 (balanço: o lado direito pela metade) %g", er);
    mix_plan_free(p);
    st->pan = 0.0f;
    st->volume = 1.0f;
    q.volume = 1.0f;
    st->mute = true;
    p = mix_plan_build(&q, fps, AU_RATE);
    CHECK(p == NULL, "áudio: strip muda fora do plano");
    st->mute = false;
    au_seq_with(&q, "gen:mix-tone", 2, 10.0, 48.0); // a second strip on channel 2
    q.channels[2].solo = true;
    p = mix_plan_build(&q, fps, AU_RATE);
    CHECK(p && p->count == 1, "áudio: solo do canal 2 deixa só a strip dele");
    mix_plan_free(p);
    q.channels[2].solo = false;
    q.channels[2].mute = true;
    p = mix_plan_build(&q, fps, AU_RATE);
    CHECK(p && p->count == 1, "áudio: canal 2 mudo");
    mix_plan_free(p);
    seq_strip_remove(&q, 1);
    q.channels[2].mute = false;

    // fades: a linear ramp over 12 frames (0.5 s = 24000 samples) at both ends
    st = &q.strips[0];
    st->fade_in = 12.0f;
    st->fade_out = 12.0f;
    seq_touch(&q);
    p = mix_plan_build(&q, fps, AU_RATE);
    audio_mix(p, 20000, (int)n, out);
    double ef = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double g = fmin(fmin(i / 24000.0, (n - i) / 24000.0), 1.0);
        ef = fmax(ef, fabs(out[2 * i] - tone[2 * i] * g));
    }
    CHECK(ef < 2e-6, "áudio: fades lineares de entrada e saída (erro %g)", ef);
    mix_plan_free(p);
    st->fade_in = st->fade_out = 0.0f;

    // volume keys: 0 at frame 10, 1 at frame 58 (linear): the gain at the middle is 0.5
    fcurve_insert_ex(&st->volume_curve, 10.0f, 0.0f, INTERP_LINEAR, KEYTYPE_KEYFRAME);
    fcurve_insert_ex(&st->volume_curve, 58.0f, 1.0f, INTERP_LINEAR, KEYTYPE_KEYFRAME);
    seq_touch(&q);
    p = mix_plan_build(&q, fps, AU_RATE);
    audio_mix(p, 20000, (int)n, out);
    double ek = 0.0;
    for (int64_t i = 0; i < n; i++) ek = fmax(ek, fabs(out[2 * i] - tone[2 * i] * ((double)i / n)));
    CHECK(ek < 1e-5, "áudio: curva de volume animada (linear, erro %g)", ek);
    mix_plan_free(p);
    fcurve_free(&st->volume_curve);
    fcurve_init(&st->volume_curve, "", CH_PROP, "volume");

    // cuts: soft and hard at frames (whole and fractional) mix exactly the whole strip: no click, no gap, no overlap
    st->fade_in = 6.0f;
    st->fade_out = 6.0f;
    fcurve_insert_ex(&st->volume_curve, 20.0f, 0.3f, INTERP_BEZIER, KEYTYPE_KEYFRAME);
    fcurve_insert_ex(&st->volume_curve, 40.0f, 1.0f, INTERP_BEZIER, KEYTYPE_KEYFRAME);
    seq_touch(&q);
    p = mix_plan_build(&q, fps, AU_RATE);
    float* whole = malloc((size_t)(n + 48000) * 2 * sizeof(float));
    audio_mix(p, 0, (int)(n + 48000), whole);
    mix_plan_free(p);
    const double cuts[4] = { 25.0, 33.5, 41.0, 50.0 }; // outside the fades (a cut inside one clears it)
    for (int hard = 0; hard < 2; hard++)
        for (int c = 0; c < 4; c++) {
            Sequencer w;
            seq_copy(&w, &q);
            seq_select_all(&w, 0);
            int k = seq_split(&w, cuts[c], hard != 0);
            CHECK(k == 1 && w.strip_count == 2, "áudio: corte %s no quadro %.1f", hard ? "duro" : "suave", cuts[c]);
            if (hard) {
                CHECK(fabs(seq_strip_right(&w.strips[0]) - cuts[c]) < 1e-9 && w.strips[0].offs_end == 0.0 &&
                          w.strips[1].offs_start == 0.0 && fabs(w.strips[1].content_start - (cuts[c] - 10.0)) < 1e-9,
                      "áudio: corte duro tira o conteúdo do outro lado");
            } else {
                CHECK(w.strips[0].len == 48.0 && w.strips[1].len == 48.0 && fabs(w.strips[1].offs_start - (cuts[c] - 10.0)) < 1e-9,
                      "áudio: corte suave mantém o conteúdo inteiro nas duas metades");
            }
            MixPlan* pc = mix_plan_build(&w, fps, AU_RATE);
            audio_mix(pc, 0, (int)(n + 48000), out);
            double d = au_max_diff(out, whole, (n + 48000) * 2);
            CHECK(d == 0.0, "áudio: corte %s em %.1f toca igual à strip inteira (dif. %g)", hard ? "duro" : "suave", cuts[c], d);
            mix_plan_free(pc);
            seq_free(&w);
        }
    st->fade_in = st->fade_out = 0.0f;
    fcurve_free(&st->volume_curve);
    fcurve_init(&st->volume_curve, "", CH_PROP, "volume");

    // sound offset: the sound starts 0.25 s late inside the strip
    st->sound_offset = -0.25f;
    seq_touch(&q);
    p = mix_plan_build(&q, fps, AU_RATE);
    audio_mix(p, 20000 + 12000, 1000, out);
    CHECK(au_max_diff(out, tone, 2000) == 0.0, "áudio: deslocamento do som (0,25 s)");
    mix_plan_free(p);
    st->sound_offset = 0.0f;

    // mixdown of a range
    p = mix_plan_build(&q, fps, AU_RATE);
    float* mono = audio_mix_range(p, 20000, 1000, 1);
    double em = 0.0;
    for (int i = 0; i < 1000; i++) em = fmax(em, fabs(mono[i] - 0.5 * (tone[2 * i] + tone[2 * i + 1])));
    CHECK(em < 1e-7, "áudio: mixdown mono (média dos canais)");
    free(mono);
    mix_plan_free(p);

    free(whole);
    free(out);
    seq_free(&q);
    audio_sound_release(snd);
    free(tone);
}

static void test_audio_strip_ops(void) {
    Sequencer q;
    seq_init(&q);
    int s = seq_sound_add(&q, "C:/sons/voz.wav");
    CHECK(s == 0 && seq_sound_add(&q, "C:/sons/voz.wav") == 0 && strcmp(q.sounds[0].name, "voz.wav") == 0,
          "sequenciador: som reaproveitado pelo caminho");
    int s2 = seq_sound_add(&q, "D:/outro/voz.wav");
    CHECK(s2 == 1 && strcmp(q.sounds[1].name, "voz.wav.001") == 0, "sequenciador: nome único do som (%s)", q.sounds[1].name);
    int a = seq_strip_add(&q, 0, 1, 1.0, 100.0, NULL);
    int b = seq_strip_add(&q, 0, 1, 50.0, 100.0, NULL); // overlaps: goes to channel 2
    CHECK(a == 0 && b == 1 && q.strips[1].channel == 2 && strcmp(q.strips[1].name, "voz.wav.001") == 0,
          "sequenciador: strip sobreposta vai para o canal livre (%d, %s)", q.strips[1].channel, q.strips[1].name);
    // move with snapping: strip 1 to start at 101 (the end of strip 0) from 1.6 frames away
    seq_select_all(&q, 1);
    q.strips[1].select = true;
    SeqXform x;
    bool began = seq_transform_begin(&q, &x, SEQX_MOVE, 30.0, 1, 250);
    double d = seq_transform_apply(&q, &x, 49.4, -1, 2.0, true);
    CHECK(began && fabs(d - 51.0) < 1e-9 && q.strips[1].start == 101.0 && q.strips[1].channel == 1,
          "sequenciador: mover com encaixe na borda (delta %.2f, início %.2f)", d, q.strips[1].start);
    seq_transform_end(&q, &x, true);
    CHECK(q.strips[1].channel == 1, "sequenciador: encostada sem sobrepor fica no canal 1");
    // overlapping move: shuffles up
    seq_transform_begin(&q, &x, SEQX_MOVE, 1.0, 1, 250);
    seq_transform_apply(&q, &x, -20.0, 0, 0.0, true);
    seq_transform_end(&q, &x, true);
    CHECK(q.strips[1].channel == 2 && q.strips[1].start == 81.0, "sequenciador: sobreposição sobe de canal (%d)", q.strips[1].channel);
    // cancel restores
    seq_transform_begin(&q, &x, SEQX_MOVE, 1.0, 1, 250);
    seq_transform_apply(&q, &x, 7.0, 3, 0.0, true);
    seq_transform_end(&q, &x, false);
    CHECK(q.strips[1].channel == 2 && q.strips[1].start == 81.0, "sequenciador: cancelar volta");
    // trim: left handle inside the content only
    q.strips[1].select_left = true;
    seq_transform_begin(&q, &x, SEQX_TRIM, 1.0, 1, 250);
    seq_transform_apply(&q, &x, -30.0, 0, 0.0, true);
    CHECK(q.strips[1].offs_start == 0.0, "sequenciador: aparar não passa do começo do som");
    seq_transform_apply(&q, &x, 500.0, 0, 0.0, true);
    CHECK(fabs(seq_strip_right(&q.strips[1]) - seq_strip_left(&q.strips[1]) - 1.0) < 1e-9, "sequenciador: aparar deixa 1 quadro");
    seq_transform_apply(&q, &x, 10.0, 0, 0.0, true);
    seq_transform_end(&q, &x, true);
    CHECK(q.strips[1].offs_start == 10.0 && seq_strip_left(&q.strips[1]) == 91.0, "sequenciador: alça esquerda aparada (10)");
    // keys move with the strip
    SeqStrip* st = &q.strips[1];
    st->select_left = false;
    seq_strip_key(st, 0, 100.0);
    seq_transform_begin(&q, &x, SEQX_MOVE, 1.0, 1, 250);
    seq_transform_apply(&q, &x, 5.0, 0, 0.0, true);
    seq_transform_end(&q, &x, true);
    CHECK(st->volume_curve.count == 1 && st->volume_curve.keys[0].frame == 105.0f, "sequenciador: as keys vão com a strip");
    // duplicate: the copies selected, unique names
    int nd = seq_duplicate_selected(&q);
    CHECK(nd == 1 && q.strip_count == 3 && q.strips[2].select && !q.strips[1].select && strcmp(q.strips[2].name, "voz.wav.002") == 0,
          "sequenciador: duplicar (%s)", q.strips[2].name);
    seq_transform_begin(&q, &x, SEQX_MOVE, 1.0, 1, 250);
    seq_transform_end(&q, &x, true);
    CHECK(q.strips[2].channel == 3, "sequenciador: cópia no mesmo lugar sobe de canal (%d)", q.strips[2].channel);
    // mute / lock / delete
    CHECK(seq_mute(&q, 1) == 1 && q.strips[2].mute, "sequenciador: H muda as selecionadas");
    CHECK(seq_mute(&q, 2) == 2 && q.strips[0].mute && q.strips[1].mute, "sequenciador: Shift+H muda as outras");
    seq_mute(&q, 0);
    seq_select_all(&q, 0);
    seq_mute(&q, 0);
    CHECK(!q.strips[0].mute && !q.strips[1].mute && !q.strips[2].mute, "sequenciador: Alt+H");
    seq_select_all(&q, 1);
    q.strips[0].select = true;
    seq_lock(&q, true);
    seq_select_all(&q, 0);
    CHECK(seq_delete_selected(&q) == 2 && q.strip_count == 1 && q.strips[0].lock, "sequenciador: travada não é apagada");
    // box select
    seq_select_box(&q, 50.0, 60.0, 1, 1, 0);
    CHECK(q.strips[0].select, "sequenciador: seleção por caixa");
    seq_select_box(&q, 200.0, 300.0, 1, 3, 0);
    CHECK(!q.strips[0].select, "sequenciador: caixa fora desmarca");
    // length set when the sound loads
    q.strips[0].len_pending = true;
    seq_update_length(&q, 0, 2.5, 24.0, false);
    CHECK(q.strips[0].len == 60.0 && !q.strips[0].len_pending, "sequenciador: duração do som (2,5 s a 24 qps = 60 quadros)");
    // copy
    Sequencer c;
    CHECK(seq_copy(&c, &q) && c.strip_count == 1 && c.sound_count == 2 && strcmp(c.strips[0].name, q.strips[0].name) == 0,
          "sequenciador: cópia");
    seq_free(&c);
    seq_sound_remove_unused(&q);
    CHECK(q.sound_count == 1, "sequenciador: som sem uso removido");
    seq_free(&q);
}

// The output thread and its clock (the null device: the samples go at the speed of the clock)
static void test_audio_device_sync(void) {
    if (!audio_device_init(true)) {
        CHECK(false, "áudio: dispositivo nulo");
        return;
    }
    int rate = audio_device_rate();
    const int64_t n = rate * 3;
    float* tone = au_tone(n, 2, 440.0);
    AudioSound* snd = audio_sound_from_samples("gen:dev-tone", tone, n, 2, rate);
    Sequencer q;
    seq_init(&q);
    au_seq_with(&q, "gen:dev-tone", 1, 24.0, 72.0);
    audio_device_set_plan(mix_plan_build(&q, 24.0, rate));
    int64_t start = rate; // frame 24 at 24 fps
    audio_device_play(start);
    double t0 = tl_time_seconds();
    double s = 0.0;
    bool got = false;
    while (tl_time_seconds() - t0 < 1.0 && !(got = audio_device_clock(&s))) tl_sleep_seconds(0.002);
    tl_sleep_seconds(0.4);
    double now = tl_time_seconds() - t0;
    got = audio_device_clock(&s);
    double expect = (double)start + now * rate;
    CHECK(got && fabs(s - expect) < 0.05 * rate, "áudio: relógio do dispositivo segue o tempo (%.3f s, esperado %.3f s)",
          got ? (s - start) / rate : -1.0, now);
    AudioDeviceStatus st;
    audio_device_status(&st);
    CHECK(st.state == 1 && st.position > start && st.peak[0] > 0.3f, "áudio: mixer tocando (posição %.3f s, pico %.2f)",
          (double)(st.position - start) / rate, st.peak[0]);
    double ts = tl_time_seconds();
    audio_device_seek(rate * 2);
    tl_sleep_seconds(0.05);
    got = audio_device_clock(&s);
    double since = tl_time_seconds() - ts; // the machine may oversleep: the clock goes on meanwhile
    CHECK(got && s >= rate * 2 && fabs(s - (rate * 2 + since * rate)) < 0.04 * rate, "áudio: busca no meio da reprodução (%.3f s depois de %.3f s)",
          got ? s / rate - 2.0 : -1.0, since);
    audio_device_stop();
    tl_sleep_seconds(0.05);
    audio_device_status(&st);
    CHECK(st.state == 0 && !audio_device_clock(&s), "áudio: parar");
    // scrub: one frame of sound and then silence
    audio_device_scrub(rate + rate / 2, rate / 24);
    bool scrubbing = false;
    double ts0 = tl_time_seconds();
    while (tl_time_seconds() - ts0 < 1.0) { // it plays (the thread may be late on a busy machine), then stops by itself
        audio_device_status(&st);
        int64_t sp = st.position - (rate + rate / 2); // the scrub moved the mixer there (it ran from 2 s before)
        scrubbing |= st.state == 2 || (sp > 0 && sp <= rate / 24 + 2 * AUDIO_DECLICK);
        if (scrubbing && st.state == 0) break;
        tl_sleep_seconds(0.002);
    }
    CHECK(scrubbing && st.state == 0 && st.position >= rate + rate / 2 + rate / 24 - 1 && st.position < rate + rate / 2 + rate / 24 + 2 * AUDIO_DECLICK,
          "áudio: scrub toca um quadro e para (posição %lld)", (long long)(st.position - (rate + rate / 2)));
    // the de-click ramp: right after a play, the first samples fade in (mixer render of a plan without a device)
    audio_device_set_plan(NULL);
    audio_device_shutdown();
    seq_free(&q);
    audio_sound_release(snd);
    free(tone);
}

// The movie's track: MP4 (H.264 + AAC through Media Foundation) read back by Media Foundation, and our AVI with PCM
// read back by parsing its chunks.
static void test_audio_video(void) {
    const int w = 64, h = 48, frames = 24, rate = 48000;
    const double fps = 24.0;
    uint8_t* rgba = malloc((size_t)w * h * 4);
    const int64_t n = rate; // 1 s = 24 frames
    float* tone = au_tone(n, 2, 440.0);
    char tmp[1024];
    const char* tdir = getenv("TEMP");
    snprintf(tmp, sizeof tmp, "%s", tdir && tdir[0] ? tdir : ".");
    for (int kind = 0; kind < 2; kind++) {
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = IMF_FFMPEG;
        o.video_container = kind == 0 ? VID_MPEG4 : VID_AVI;
        o.video_codec = kind == 0 ? VCODEC_H264 : VCODEC_MJPEG;
        o.audio_codec = ACODEC_AAC;
        o.audio_mixrate = rate;
        char path[1100];
        snprintf(path, sizeof path, "%s/tlender_test_av%s", tmp, kind == 0 ? ".mp4" : ".avi");
        VideoAudio a = { tone, n, rate, 2 };
        char err[256] = "";
        VideoWriter* v = video_open_av(path, &o, w, h, fps, &a, err, sizeof err);
        if (!v && kind == 0) {
            printf("  (sem Media Foundation para o MP4: %s)\n", err);
            continue;
        }
        CHECK(v != NULL, "áudio: abrir o vídeo %s com som (%s)", kind ? "AVI" : "MP4", err);
        if (!v) continue;
        bool ok = true;
        for (int f = 0; f < frames && ok; f++) {
            for (int i = 0; i < w * h; i++) {
                rgba[i * 4] = (uint8_t)(f * 10);
                rgba[i * 4 + 1] = (uint8_t)(i % w * 4);
                rgba[i * 4 + 2] = 128;
                rgba[i * 4 + 3] = 255;
            }
            ok = video_write_frame(v, rgba, err, sizeof err);
        }
        int64_t aw = video_audio_written(v);
        ok = video_close(v, err, sizeof err) && ok;
        CHECK(ok && aw == n, "áudio: %s gravado com %lld amostras de som (%s)", kind ? "AVI" : "MP4", (long long)aw, err);
        if (kind == 0) { // read back the AAC track
            AudioPcm p;
            char e2[160] = "";
            bool rd = audio_decode_mf(path, &p, e2, sizeof e2);
            CHECK(rd && p.rate == rate && p.channels == 2 && llabs(p.frames - n) < 4096, "áudio: o MP4 lido de volta (%lld quadros a %d Hz, %s)",
                  rd ? (long long)p.frames : 0, rd ? p.rate : 0, e2);
            if (rd) {
                AudioPcm src = { tone, n, 2, rate, "" };
                int off = 0;
                double snr = au_snr(&src, &p, 3000, &off);
                CHECK(snr > 15.0, "áudio: o som do MP4 é o tom gravado (%.1f dB, deslocamento %d amostras)", snr, off);
                printf("  MP4 H.264 + AAC: %lld amostras, deslocamento %d (atraso do AAC), %.1f dB\n", (long long)p.frames, off, snr);
                audio_pcm_free(&p);
            }
        } else { // parse the AVI: the '01wb' chunks in order are the samples
            FILE* f = tl_fopen(path, "rb");
            fseek(f, 0, SEEK_END);
            long size = ftell(f);
            fseek(f, 0, SEEK_SET);
            uint8_t* b = malloc((size_t)size);
            fread(b, 1, (size_t)size, f);
            fclose(f);
            int64_t got = 0;
            double md = 0.0;
            int chunks = 0, vchunks = 0, idx_entries = 0;
            for (long p = 12; p + 8 <= size;) {
                uint32_t len = (uint32_t)b[p + 4] | (uint32_t)b[p + 5] << 8 | (uint32_t)b[p + 6] << 16 | (uint32_t)b[p + 7] << 24;
                if (memcmp(b + p, "LIST", 4) == 0) {
                    p += 12;
                    continue;
                }
                if (memcmp(b + p, "01wb", 4) == 0) {
                    chunks++;
                    for (uint32_t k = 0; k + 3 < len && got < n; k += 4, got++)
                        for (int c = 0; c < 2; c++) {
                            int16_t sv = (int16_t)(b[p + 8 + k + 2 * c] | b[p + 9 + k + 2 * c] << 8);
                            md = fmax(md, fabs(sv / 32767.0 - tone[got * 2 + c]));
                        }
                } else if (memcmp(b + p, "00dc", 4) == 0) {
                    vchunks++;
                } else if (memcmp(b + p, "idx1", 4) == 0) {
                    idx_entries = (int)(len / 16);
                }
                p += 8 + len + (len & 1);
            }
            free(b);
            CHECK(got == n && vchunks == frames && chunks == frames && idx_entries == frames * 2 && md < 2.0 / 32767,
                  "áudio: AVI com PCM intercalado (%lld amostras em %d blocos, %d quadros, índice %d, dif. %g)", (long long)got,
                  chunks, vchunks, idx_entries, md);
        }
        if (!getenv("TLENDER_AUDIO_KEEP")) tl_remove_file(path);
        else printf("  (mantido: %s)\n", path);
    }
    free(tone);
    free(rgba);
}

// .tlend v64: the sounds relative to the file, strips with their keys, channels, the scene audio and the track settings
static void test_audio_tlend(void) {
    static Scene s, r;
    scene_init_default(&s);
    Sequencer* q = scene_sequencer(&s);
    char snd[1024];
    snprintf(snd, sizeof snd, "%s/tests/data/audio/mono_s16.wav", TLENDER_SOURCE_DIR);
    int k = seq_sound_add(q, snd);
    int a = seq_strip_add(q, k, 2, 12.0, 7.5, "Voz principal");
    q->strips[a].offs_start = 1.0;
    q->strips[a].fade_out = 2.5f;
    q->strips[a].pan = -0.25f;
    q->strips[a].mute = true;
    seq_strip_key(&q->strips[a], 0, 14.0);
    q->strips[a].volume = 0.5f;
    seq_strip_key(&q->strips[a], 0, 18.0);
    int b2 = seq_split_strip(q, a, 15.0, true);
    q->channels[2].solo = true;
    snprintf(q->channels[3].name, sizeof q->channels[3].name, "Música");
    q->volume = 0.7f;
    q->scrub = false;
    q->sync = SEQ_SYNC_FRAME_DROP;
    s.render.out.audio_codec = ACODEC_MP3;
    s.render.out.audio_mixrate = 44100;
    char dir[1024], path[1100];
    snprintf(dir, sizeof dir, "%s/tests/data", TLENDER_SOURCE_DIR);
    snprintf(path, sizeof path, "%s/tlender_audio_test.tlend", dir);
    char err[256] = "";
    View3D view;
    view3d_init(&view);
    bool saved = scene_save_file(&s, &view, path, err, sizeof err);
    CHECK(saved, "áudio: salvar .tlend com sons (%s)", err);
    FILE* f = tl_fopen(path, "rb");
    char line[2048];
    bool rel = false;
    while (f && fgets(line, sizeof line, f))
        if (strncmp(line, "spath //audio/mono_s16.wav", 26) == 0) rel = true;
    if (f) fclose(f);
    CHECK(rel, "áudio: caminho do som relativo ao .tlend (//audio/...)");
    bool loaded = scene_load_file(&r, &view, path, err, sizeof err);
    CHECK(loaded && r.seq && r.seq->strip_count == 2 && r.seq->sound_count == 1, "áudio: ler .tlend v64 (%s)", err);
    if (loaded && r.seq) {
        const SeqStrip* x = &r.seq->strips[0];
        const SeqStrip* y = &r.seq->strips[b2];
        char want[1100], got[1100];
        snprintf(want, sizeof want, "%s", snd);
        snprintf(got, sizeof got, "%s", r.seq->sounds[0].path);
        for (char* c = want; *c; c++) if (*c == '\\') *c = '/';
        for (char* c = got; *c; c++) if (*c == '\\') *c = '/';
        CHECK(strcmp(want, got) == 0, "áudio: o som volta ao mesmo arquivo (%s)", got);
        CHECK(strcmp(x->name, "Voz principal") == 0 && x->channel == 2 && x->start == 12.0 && x->len == 3.0 &&
                  x->offs_start == 1.0 && x->pan == -0.25f && x->mute && x->volume_curve.count == 2 &&
                  y->content_start == 3.0 && y->fade_out == 2.5f && y->start == 15.0,
              "áudio: strips (cortes duros, aparo, pan, mudo, keys) iguais depois de ler");
        CHECK(r.seq->channels[2].solo && strcmp(r.seq->channels[3].name, "Música") == 0 && r.seq->volume == 0.7f && !r.seq->scrub &&
                  r.seq->sync == SEQ_SYNC_FRAME_DROP,
              "áudio: canais e o áudio da cena iguais depois de ler");
        CHECK(r.render.out.audio_codec == ACODEC_MP3 && r.render.out.audio_mixrate == 44100, "áudio: ajustes do som do vídeo (outaudio)");
        MixPlan* p1 = mix_plan_build(s.seq, s.fps, AU_RATE);
        MixPlan* p2 = mix_plan_build(r.seq, r.fps, AU_RATE);
        CHECK((p1 == NULL) == (p2 == NULL) && (!p1 || p1->key == p2->key), "áudio: o mesmo plano do mixer depois de ler");
        mix_plan_free(p1);
        mix_plan_free(p2);
    }
    tl_remove_file(path);
    // relative paths
    char out[1100];
    seq_relative_path("C:/a/c", "C:/a/b/s.wav", out, sizeof out);
    bool r1 = strcmp(out, "//../b/s.wav") == 0;
    seq_relative_path("C:/a", "c:\\A\\s.wav", out, sizeof out);
    bool r2 = strcmp(out, "//s.wav") == 0;
    seq_relative_path("C:/a", "D:/s.wav", out, sizeof out);
    bool r3 = strcmp(out, "D:/s.wav") == 0;
    CHECK(r1 && r2 && r3, "áudio: caminhos relativos (//../b/s.wav, //s.wav, outro disco absoluto)");
    scene_clear(&s);
    scene_clear(&r);
}

// .blend: the sound strips of Blender 4.0-5.1's own files (tools/sequencer_blend_ref.py) against what Blender reads
static void test_audio_blend_import(void) {
    static const int versions[5] = { 400, 402, 405, 500, 501 };
    for (int vi = 0; vi < 5; vi++) {
        char blend[1024], txt[1024];
        snprintf(blend, sizeof blend, "%s/tests/data/audio/seq_v%d.blend", TLENDER_SOURCE_DIR, versions[vi]);
        snprintf(txt, sizeof txt, "%s/tests/data/audio/seq_v%d.txt", TLENDER_SOURCE_DIR, versions[vi]);
        static Scene s;
        scene_init_empty(&s);
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = false;
        BlendImport imp;
        char err[256] = "";
        bool ok = blend_import_file(&s, blend, &opt, &imp, err, sizeof err);
        CHECK(ok && s.seq && s.seq->strip_count == 3 && imp.sound_strips == 3, "áudio: .blend %d com 3 strips de som (%s, %d)",
              versions[vi], err, s.seq ? s.seq->strip_count : -1);
        if (ok) blend_import_free(&imp);
        if (!ok || !s.seq) {
            scene_clear(&s);
            continue;
        }
        const Sequencer* q = s.seq;
        FILE* f = tl_fopen(txt, "rb");
        char line[512];
        int strips = 0, good = 0, chans = 0, chans_ok = 0;
        bool audio_ok = false;
        while (f && fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = '\0';
            if (strncmp(line, "strip ", 6) == 0) {
                char* fld[13];
                int nf = 0;
                for (char* p = line + 6; nf < 13 && p;) {
                    fld[nf++] = p;
                    p = strchr(p, '|');
                    if (p) *p++ = '\0';
                }
                if (nf < 13) continue;
                strips++;
                for (int i = 0; i < q->strip_count; i++) {
                    const SeqStrip* t = &q->strips[i];
                    if (strcmp(t->name, fld[0]) != 0) continue;
                    const char* file = strrchr(q->sounds[t->sound].path, '/');
                    const char* file2 = strrchr(q->sounds[t->sound].path, '\\');
                    if (file2 > file) file = file2;
                    file = file ? file + 1 : q->sounds[t->sound].path;
                    bool m = strcmp(q->sounds[t->sound].name, fld[1]) == 0 && strcmp(file, fld[2]) == 0 && t->channel == atoi(fld[3]) &&
                             fabs(t->start - atof(fld[4])) < 1e-4 && fabs(t->offs_start - atof(fld[5])) < 1e-4 &&
                             fabs(t->offs_end - atof(fld[6])) < 1e-4 && fabs(seq_strip_left(t) - atof(fld[7])) < 1e-4 &&
                             fabs(seq_strip_right(t) - atof(fld[8])) < 1e-4 && fabs(t->volume - atof(fld[9])) < 1e-4 &&
                             fabs(t->pan - atof(fld[10])) < 1e-4 && t->mute == (atoi(fld[11]) != 0) && t->lock == (atoi(fld[12]) != 0);
                    if (!m)
                        printf("  %d: %s: canal %d início %.2f aparos %.2f/%.2f visível %.2f-%.2f vol %.2f pan %.2f mudo %d trava %d (som %s, %s)\n",
                               versions[vi], t->name, t->channel, t->start, t->offs_start, t->offs_end, seq_strip_left(t),
                               seq_strip_right(t), t->volume, t->pan, t->mute, t->lock, q->sounds[t->sound].name, file);
                    good += m;
                }
            } else if (strncmp(line, "channel ", 8) == 0) {
                int ci = 0, mu = 0, lo = 0;
                char name[64] = "";
                char* p1 = strchr(line + 8, '|');
                char* p2 = p1 ? strchr(p1 + 1, '|') : NULL;
                if (!p1 || !p2) continue;
                ci = atoi(line + 8);
                snprintf(name, sizeof name, "%.*s", (int)(p2 - p1 - 1), p1 + 1);
                sscanf(p2 + 1, "%d|%d", &mu, &lo);
                chans++;
                char def[32];
                snprintf(def, sizeof def, "Channel %d", ci);
                const SeqChannel* c = &q->channels[ci];
                chans_ok += c->mute == (mu != 0) && c->lock == (lo != 0) &&
                            (strcmp(name, def) == 0 ? c->name[0] == '\0' : strcmp(c->name, name) == 0);
            } else if (strncmp(line, "audio ", 6) == 0) {
                float vol = 0;
                char mode[32] = "";
                sscanf(line + 6, "%f %31s", &vol, mode);
                audio_ok = fabsf(q->volume - vol) < 1e-4f && q->sync == (strcmp(mode, "AUDIO_SYNC") == 0 ? SEQ_SYNC_AUDIO :
                                                                         strcmp(mode, "FRAME_DROP") == 0 ? SEQ_SYNC_FRAME_DROP : SEQ_SYNC_NONE) &&
                           q->scrub;
            }
        }
        if (f) fclose(f);
        CHECK(strips == 3 && good == 3, "áudio: .blend %d: strips iguais às do Blender (%d de %d)", versions[vi], good, strips);
        CHECK(chans == 3 && chans_ok == 3, "áudio: .blend %d: canais (mudo, travado, nome) %d de %d", versions[vi], chans_ok, chans);
        CHECK(audio_ok, "áudio: .blend %d: volume, sincronia e scrub da cena", versions[vi]);
        // the volume animation of "Voice": 0.5 at frame 10, 1 at frame 16
        const SeqStrip* voice = NULL;
        for (int i = 0; i < q->strip_count; i++)
            if (strcmp(q->strips[i].name, "Voice") == 0) voice = &q->strips[i];
        CHECK(voice && voice->volume_curve.count == 2 && fabsf(fcurve_eval(&voice->volume_curve, 10.0f) - 0.5f) < 1e-5f &&
                  fabsf(fcurve_eval(&voice->volume_curve, 16.0f) - 1.0f) < 1e-5f,
              "áudio: .blend %d: a animação do volume da strip", versions[vi]);
        scene_clear(&s);
    }
}

// .blend export for every target, read back by the importer (TLENDER_AUDIO_KEEP=1 keeps the files in %TEMP% for
// tools/sequencer_blend_ref.py dump in each Blender)
static void test_audio_blend_export(void) {
    static Scene s;
    scene_init_empty(&s);
    char blend[1024], err[256] = "";
    snprintf(blend, sizeof blend, "%s/tests/data/audio/seq_v501.blend", TLENDER_SOURCE_DIR);
    BlendImportOptions io;
    blend_import_options_default(&io);
    io.append = false;
    BlendImport imp;
    if (!blend_import_file(&s, blend, &io, &imp, err, sizeof err) || !s.seq) {
        CHECK(false, "áudio: exportar .blend: ler a cena de partida (%s)", err);
        scene_clear(&s);
        return;
    }
    blend_import_free(&imp);
    const char* tdir = getenv("TEMP");
    for (int ti = 0; ti < blend_export_target_count(); ti++) {
        const BlendTarget* t = blend_export_target(ti);
        char path[1100];
        snprintf(path, sizeof path, "%s/tlender_seq_%d.blend", tdir && tdir[0] ? tdir : ".", t->version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = t->version;
        BlendExportReport rep;
        bool ok = blend_export_file(&s, path, &eo, &rep, err, sizeof err);
        CHECK(ok, "áudio: exportar .blend %d com strips (%s)", t->version, err);
        if (!ok) continue;
        static Scene r;
        scene_init_empty(&r);
        bool rd = blend_import_file(&r, path, &io, &imp, err, sizeof err);
        CHECK(rd && r.seq && r.seq->strip_count == s.seq->strip_count, "áudio: .blend %d exportado lido de volta (%s)", t->version, err);
        if (rd) {
            blend_import_free(&imp);
            int same = 0;
            for (int i = 0; r.seq && i < r.seq->strip_count; i++) {
                const SeqStrip* a = &r.seq->strips[i];
                for (int k = 0; k < s.seq->strip_count; k++) {
                    const SeqStrip* b = &s.seq->strips[k];
                    if (strcmp(a->name, b->name) != 0) continue;
                    char pa[1100], pb[1100];
                    snprintf(pa, sizeof pa, "%s", r.seq->sounds[a->sound].path);
                    snprintf(pb, sizeof pb, "%s", s.seq->sounds[b->sound].path);
                    for (char* c = pa; *c; c++) if (*c == '\\') *c = '/';
                    for (char* c = pb; *c; c++) if (*c == '\\') *c = '/';
                    same += a->channel == b->channel && a->start == b->start && a->len == b->len && a->offs_start == b->offs_start &&
                            a->offs_end == b->offs_end && a->volume == b->volume && a->pan == b->pan && a->mute == b->mute &&
                            a->lock == b->lock && _stricmp(pa, pb) == 0;
                }
            }
            bool ch = r.seq && r.seq->channels[1].lock && r.seq->channels[3].mute && strcmp(r.seq->channels[2].name, "Dialogue") == 0;
            CHECK(same == s.seq->strip_count && ch && r.seq->volume == s.seq->volume && r.seq->sync == s.seq->sync,
                  "áudio: .blend %d: strips, sons, canais e áudio da cena iguais (%d de %d)", t->version, same, s.seq->strip_count);
        }
        scene_clear(&r);
        if (!getenv("TLENDER_AUDIO_KEEP")) tl_remove_file(path);
    }
    scene_clear(&s);
}

static void test_audio_all(void) {
    test_audio_decoders();
    test_audio_wav_formats();
    test_audio_resample();
    test_audio_downmix_peaks();
    test_audio_mixer();
    test_audio_strip_ops();
    test_audio_device_sync();
    test_audio_video();
    test_audio_tlend();
    test_audio_blend_import();
    test_audio_blend_export();
}

// bench-audio [minutes] [strips]: decoding, resampling and peaks of a long WAV, and the mixer with many strips
static void bench_audio(double minutes, int strips) {
    const int src_rate = 44100;
    int64_t n = (int64_t)(minutes * 60.0 * src_rate);
    float* tone = malloc((size_t)n * 2 * sizeof(float));
    if (!tone) return;
    for (int64_t i = 0; i < n; i++) {
        double t = (double)i / src_rate;
        tone[i * 2] = (float)(0.4 * sin(2.0 * AU_PI * 220.0 * t) * fabs(sin(t * 3.0)));
        tone[i * 2 + 1] = (float)(0.4 * sin(2.0 * AU_PI * 330.0 * t));
    }
    size_t bytes = 0;
    uint8_t* wav = audio_wav_bytes(tone, n, 2, src_rate, AUDIO_WAV_S16, &bytes);
    double t0 = tl_time_seconds();
    AudioPcm pcm = { 0 };
    char err[256] = "";
    bool ok = wav && audio_decode_wav(wav, bytes, &pcm, err, sizeof err);
    double t_dec = tl_time_seconds() - t0;
    t0 = tl_time_seconds();
    float* rs = NULL;
    int64_t rn = 0;
    ok = ok && audio_resample(pcm.data, pcm.frames, pcm.channels, src_rate, AU_RATE, &rs, &rn);
    double t_rs = tl_time_seconds() - t0;
    t0 = tl_time_seconds();
    AudioPeaks pk = { 0 };
    if (ok) audio_peaks_build(rs, rn, 2, &pk);
    double t_pk = tl_time_seconds() - t0;
    printf("som de %.1f min estéreo (%.0f MB em WAV 16 bits): decodificar %.1f ms, reamostrar 44100 -> 48000 %.1f ms, "
           "picos %.1f ms\n", minutes, bytes / 1e6, t_dec * 1e3, t_rs * 1e3, t_pk * 1e3);
    if (!ok) {
        printf("falhou: %s\n", err);
        free(tone);
        free(wav);
        return;
    }
    AudioSound* snd = audio_sound_from_samples("gen:bench-audio", rs, rn, 2, AU_RATE);
    Sequencer q;
    seq_init(&q);
    const double fps = 24.0;
    double len = (double)rn / AU_RATE * fps;
    for (int i = 0; i < strips; i++) {
        au_seq_with(&q, "gen:bench-audio", 1 + i % 32, 1.0 + i * 3.0, len - i * 3.0);
        SeqStrip* s = &q.strips[q.strip_count - 1];
        s->fade_in = s->fade_out = 12.0f;
        s->volume = 0.5f;
        s->pan = (float)(i % 5) * 0.4f - 0.8f;
        seq_strip_key(s, 0, 100.0);
        s->volume = 1.0f;
        seq_strip_key(s, 0, 400.0);
    }
    t0 = tl_time_seconds();
    MixPlan* p = mix_plan_build(&q, fps, AU_RATE);
    double t_plan = tl_time_seconds() - t0;
    const int64_t seconds = 60;
    float* buf = malloc(480 * 2 * sizeof(float));
    t0 = tl_time_seconds();
    for (int64_t pos = 0; pos < seconds * AU_RATE; pos += 480) audio_mix(p, AU_RATE * 2 + pos, 480, buf);
    double t_mix = tl_time_seconds() - t0;
    t0 = tl_time_seconds();
    float* all = audio_mix_range(p, 0, (int64_t)(minutes * 60.0 * AU_RATE), 2);
    double t_down = tl_time_seconds() - t0;
    printf("%d strips (fades, volume com keys, pan): plano %.3f ms; mixer %.2f ms por segundo de som (%.0fx o tempo "
           "real, blocos de 480); mixdown de %.1f min %.0f ms\n",
           strips, t_plan * 1e3, t_mix * 1e3 / seconds, seconds / t_mix, minutes, t_down * 1e3);
    free(all);
    free(buf);
    mix_plan_free(p);
    seq_free(&q);
    audio_sound_release(snd);
    audio_peaks_free(&pk);
    audio_pcm_free(&pcm);
    free(rs);
    free(wav);
    free(tone);
}

int test_audio_main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "bench-audio") == 0) {
        if (audio_engine_rate() != AU_RATE) audio_set_engine_rate(AU_RATE);
        bench_audio(argc > 2 ? atof(argv[2]) : 10.0, argc > 3 ? atoi(argv[3]) : 32);
        audio_cache_shutdown();
        return 0;
    }
    test_audio_all();
    audio_cache_shutdown();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
