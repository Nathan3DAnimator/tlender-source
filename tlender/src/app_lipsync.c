// Lip sync in the app (app_lipsync.h; plan item I16).
#include "app_lipsync.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "audio.h"
#include "i18n.h"
#include "lipsync.h"
#include "platform.h"
#include "shapekey.h"

// The value of a viseme's track at time t (linear between its keys, 0 outside)
static float track_at(const LipTracks* tr, int v, float t) {
    const LipKey* k = tr->keys[v];
    int n = tr->count[v];
    if (!n || t <= k[0].t) return n && t == k[0].t ? k[0].v : 0.0f;
    if (t >= k[n - 1].t) return t == k[n - 1].t ? k[n - 1].v : 0.0f;
    for (int i = 1; i < n; i++)
        if (t <= k[i].t) {
            float span = k[i].t - k[i - 1].t;
            float f = span > 0.0f ? (t - k[i - 1].t) / span : 1.0f;
            return k[i - 1].v + (k[i].v - k[i - 1].v) * f;
        }
    return 0.0f;
}

static int key_shape(App* app, int obj, const char* name, float value, float frame) {
    Scene* s = &app->scene;
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(name, path, sizeof path);
    return anim_key_prop(s, obj, "", path, value, frame, s->layer_active);
}

static int float_cmp(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

bool app_lipsync_run(App* app, const char* sound_path, const char* text, float start_frame, float strength, LipSyncReport* rep) {
    Scene* s = &app->scene;
    LipSyncReport r;
    memset(&r, 0, sizeof r);
    if (rep) *rep = r;
    int obj = s->active;
    if (obj < 0 || obj >= s->object_count || s->objects[obj].type != OBJ_MESH || s->objects[obj].mesh < 0) {
        app_set_status(app, TR("Lip sync: escolha a malha do rosto (objeto ativo)"));
        return false;
    }
    if (!text || !text[0]) {
        app_set_status(app, TR("Lip sync: escreva o texto da fala"));
        return false;
    }
    Mesh* m = &s->meshes[s->objects[obj].mesh];
    AudioPcm pcm;
    char err[160] = "";
    if (!sound_path || !sound_path[0] || !audio_decode_file(sound_path, &pcm, err, sizeof err)) {
        app_set_status(app, TR("Lip sync: não foi possível abrir o som (%s)"), err[0] ? err : TR("sem arquivo"));
        return false;
    }
    float* mono = malloc(sizeof *mono * (size_t)(pcm.frames > 0 ? pcm.frames : 1));
    enum { MAX_UNITS = 4096 };
    LipUnit* units = malloc(sizeof *units * MAX_UNITS);
    LipSegment* seg = malloc(sizeof *seg * MAX_UNITS);
    bool ok = mono && units && seg;
    int n = 0;
    LipTracks trk;
    memset(&trk, 0, sizeof trk);
    if (ok) {
        for (int64_t i = 0; i < pcm.frames; i++) {
            float v = 0.0f;
            for (int c = 0; c < pcm.channels; c++) v += pcm.data[i * pcm.channels + c];
            mono[i] = v / (float)pcm.channels;
        }
        n = lipsync_g2p(text, units, MAX_UNITS);
        double t0 = tl_time_seconds();
        ok = lipsync_align(mono, pcm.frames, pcm.rate, units, n, seg);
        r.align_ms = (tl_time_seconds() - t0) * 1000.0;
        r.seconds = (float)pcm.frames / (float)pcm.rate;
        if (!ok) app_set_status(app, TR("Lip sync: o som é curto demais para o texto, ou tem mais de 2 minutos (%.1f s, %d fonemas)"), r.seconds, n);
    }
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    if (ok) ok = lipsync_tracks(seg, n, strength, 1.0f / fps, &trk);
    free(mono);
    audio_pcm_free(&pcm);
    if (!ok) {
        free(units), free(seg);
        lipsync_tracks_free(&trk);
        return false;
    }
    for (int i = 0; i < n; i++) r.phonemes += seg[i].phone != LP_SIL ? 1 : 0;
    // which keys
    int have_viseme = 0;
    char name[TL_SHAPEKEY_NAME_LEN];
    for (int v = 1; v < LIP_VISEME_COUNT; v++) {
        snprintf(name, sizeof name, "viseme_%s", lip_viseme_name(v));
        have_viseme += shapekey_find(m, name) > 0 ? 1 : 0;
    }
    r.arkit = !have_viseme && shapekey_find(m, "jawOpen") > 0;
    bool locked = false;
    if (!r.arkit) {
        if (!m->sk || m->sk->count == 0) shapekey_add(m, "Basis", false);
        int keep = m->sk ? m->sk->active : 0;
        for (int v = 1; v < LIP_VISEME_COUNT; v++) {
            if (!trk.count[v]) continue;
            snprintf(name, sizeof name, "viseme_%s", lip_viseme_name(v));
            if (shapekey_find(m, name) <= 0) {
                if (shapekey_add(m, name, false) > 0) r.created++;
            }
            if (shapekey_find(m, name) <= 0) continue;
            r.shapes++;
            for (int i = 0; i < trk.count[v]; i++) {
                if (key_shape(app, obj, name, trk.keys[v][i].v, start_frame + trk.keys[v][i].t * fps) < 0) locked = true;
                else r.keys++;
            }
        }
        if (m->sk && keep >= 0 && keep < m->sk->count) m->sk->active = keep;
    } else {
        // every ARKit shape a viseme uses: its curve is the visemes' curves mixed, keyed where any of them has a key
        const char* shapes[64];
        int ns = 0;
        for (int v = 1; v < LIP_VISEME_COUNT; v++) {
            LipArkit ak[8];
            int na = trk.count[v] ? lip_viseme_arkit(v, ak, 8) : 0;
            for (int a = 0; a < na; a++) {
                bool seen = false;
                for (int k = 0; k < ns && !seen; k++) seen = strcmp(shapes[k], ak[a].name) == 0;
                if (!seen && ns < 64) shapes[ns++] = ak[a].name;
            }
        }
        for (int k = 0; k < ns; k++) {
            if (shapekey_find(m, shapes[k]) <= 0) continue;
            int cap = 0;
            for (int v = 1; v < LIP_VISEME_COUNT; v++) cap += trk.count[v];
            float* times = malloc(sizeof *times * (size_t)(cap ? cap : 1));
            if (!times) continue;
            int nt = 0;
            float w_of[LIP_VISEME_COUNT] = { 0 };
            for (int v = 1; v < LIP_VISEME_COUNT; v++) {
                LipArkit ak[8];
                int na = trk.count[v] ? lip_viseme_arkit(v, ak, 8) : 0;
                for (int a = 0; a < na; a++)
                    if (strcmp(ak[a].name, shapes[k]) == 0) w_of[v] = ak[a].weight;
                if (w_of[v] > 0.0f)
                    for (int i = 0; i < trk.count[v]; i++) times[nt++] = trk.keys[v][i].t;
            }
            qsort(times, (size_t)nt, sizeof *times, float_cmp);
            float last = -1e9f;
            bool any = false;
            for (int i = 0; i < nt; i++) {
                if (times[i] - last < 0.5f / fps) continue; // one key per frame at most
                last = times[i];
                float val = 0.0f;
                for (int v = 1; v < LIP_VISEME_COUNT; v++)
                    if (w_of[v] > 0.0f) val += w_of[v] * track_at(&trk, v, times[i]);
                if (val > 1.0f) val = 1.0f;
                if (key_shape(app, obj, shapes[k], val, start_frame + times[i] * fps) < 0) locked = true;
                else r.keys++, any = true;
            }
            r.shapes += any ? 1 : 0;
            free(times);
        }
    }
    free(units), free(seg);
    lipsync_tracks_free(&trk);
    if (rep) *rep = r;
    if (locked && !r.keys) {
        app_set_status(app, TR("A camada ativa está travada"));
        return false;
    }
    app_anim_changed(app);
    undo_push(app, N_("Lip sync"));
    if (r.created)
        app_set_status(app, TR("Lip sync: %d fonemas em %.1f s, %d keys em %d shape keys; %d chaves de visema foram criadas vazias (modele a boca de cada uma)"), r.phonemes,
                       r.seconds, r.keys, r.shapes, r.created);
    else
        app_set_status(app, TR("Lip sync: %d fonemas em %.1f s, %d keys em %d shape keys%s"), r.phonemes, r.seconds, r.keys, r.shapes, r.arkit ? TR(" (shapes ARKit)") : "");
    return true;
}
