// OpenTimelineIO (plan item I40): see io_otio.h.
#include "io_otio.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_json.h"
#include "platform.h"
#include "sequencer.h"
#include "video_in.h"

static bool strip_has_file(const Sequencer* q, const SeqStrip* st) {
    if (st->type == SEQ_TYPE_SOUND) return st->sound >= 0 && st->sound < q->sound_count && q->sounds[st->sound].path[0];
    return (st->type == SEQ_TYPE_MOVIE || st->type == SEQ_TYPE_IMAGE) && st->vis.path[0];
}

static const char* strip_path(const Sequencer* q, const SeqStrip* st) {
    return st->type == SEQ_TYPE_SOUND ? q->sounds[st->sound].path : st->vis.path;
}

static void rt(JsonWriter* w, const char* key, double value, double rate) {
    jw_key(w, key);
    jw_obj_begin(w);
    jw_kstr(w, "OTIO_SCHEMA", "RationalTime.1");
    jw_kfloat(w, "rate", rate);
    jw_kfloat(w, "value", value);
    jw_obj_end(w);
}

static void range(JsonWriter* w, const char* key, double start, double dur, double rate) {
    jw_key(w, key);
    jw_obj_begin(w);
    jw_kstr(w, "OTIO_SCHEMA", "TimeRange.1");
    rt(w, "duration", dur, rate);
    rt(w, "start_time", start, rate);
    jw_obj_end(w);
}

static void gap(JsonWriter* w, double dur, double rate) {
    jw_obj_begin(w);
    jw_kstr(w, "OTIO_SCHEMA", "Gap.1");
    jw_kstr(w, "name", "");
    jw_key(w, "metadata");
    jw_obj_begin(w);
    jw_obj_end(w);
    range(w, "source_range", 0.0, dur, rate);
    jw_obj_end(w);
}

typedef struct StripRef {
    int index;
    double left;
} StripRef;

static int cmp_left(const void* a, const void* b) {
    double x = ((const StripRef*)a)->left, y = ((const StripRef*)b)->left;
    return x < y ? -1 : x > y ? 1 : 0;
}

char* otio_build(Scene* s, int* skipped) {
    Sequencer* q = scene_sequencer(s);
    if (skipped) *skipped = 0;
    double rate = s->fps > 0.0f ? s->fps : 24.0f;
    double origin = s->frame_start;
    for (int i = 0; q && i < q->strip_count; i++)
        if (strip_has_file(q, &q->strips[i]) && seq_strip_left(&q->strips[i]) < origin) origin = seq_strip_left(&q->strips[i]);
    StripRef* refs = malloc(sizeof *refs * (size_t)(q && q->strip_count ? q->strip_count : 1));
    if (!refs) return NULL;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "OTIO_SCHEMA", "Timeline.1");
    jw_kstr(&w, "name", "Tlender");
    jw_key(&w, "metadata");
    jw_obj_begin(&w);
    jw_obj_end(&w);
    rt(&w, "global_start_time", origin, rate);
    jw_key(&w, "tracks");
    jw_obj_begin(&w);
    jw_kstr(&w, "OTIO_SCHEMA", "Stack.1");
    jw_kstr(&w, "name", "tracks");
    jw_key(&w, "children");
    jw_arr_begin(&w);
    for (int ch = 1; q && ch <= SEQ_MAX_CHANNELS; ch++) {
        for (int pass = 0; pass < 2; pass++) { // pictures, then sounds (a channel with both makes two tracks)
            int n = 0;
            for (int i = 0; i < q->strip_count; i++) {
                const SeqStrip* st = &q->strips[i];
                if (st->channel != ch) continue;
                if (!strip_has_file(q, st)) {
                    if (pass == 0 && skipped) (*skipped)++;
                    continue;
                }
                if ((st->type == SEQ_TYPE_SOUND) != (pass == 1)) continue;
                refs[n].index = i;
                refs[n].left = seq_strip_left(st);
                n++;
            }
            if (!n) continue;
            qsort(refs, (size_t)n, sizeof *refs, cmp_left);
            jw_obj_begin(&w);
            jw_kstr(&w, "OTIO_SCHEMA", "Track.1");
            char name[64];
            snprintf(name, sizeof name, "%s %d", pass ? "A" : "V", ch);
            jw_kstr(&w, "name", q->channels[ch].name[0] ? q->channels[ch].name : name);
            jw_kstr(&w, "kind", pass ? "Audio" : "Video");
            jw_key(&w, "metadata");
            jw_obj_begin(&w);
            jw_obj_end(&w);
            jw_key(&w, "children");
            jw_arr_begin(&w);
            double at = origin;
            for (int k = 0; k < n; k++) {
                const SeqStrip* st = &q->strips[refs[k].index];
                double left = seq_strip_left(st), right = seq_strip_right(st);
                if (left < at) left = at; // overlapping strips on one channel (Blender doesn't allow it): trimmed
                if (right <= left) continue;
                if (left > at + 1e-6) gap(&w, left - at, rate);
                jw_obj_begin(&w);
                jw_kstr(&w, "OTIO_SCHEMA", "Clip.1");
                jw_kstr(&w, "name", st->name);
                jw_key(&w, "metadata");
                jw_obj_begin(&w);
                jw_key(&w, "tlender");
                jw_obj_begin(&w);
                jw_kint(&w, "channel", st->channel);
                jw_kfloat(&w, "volume", st->volume);
                jw_obj_end(&w);
                jw_obj_end(&w);
                double in = st->content_start + (left - st->start); // frames into the media (the content starts at st->start)
                if (in < 0.0) in = 0.0;
                range(&w, "source_range", in, right - left, rate);
                jw_key(&w, "media_reference");
                jw_obj_begin(&w);
                jw_kstr(&w, "OTIO_SCHEMA", "ExternalReference.1");
                jw_kstr(&w, "name", "");
                jw_key(&w, "metadata");
                jw_obj_begin(&w);
                jw_obj_end(&w);
                range(&w, "available_range", 0.0, st->content_start + st->len, rate);
                jw_kstr(&w, "target_url", strip_path(q, st));
                jw_obj_end(&w);
                jw_obj_end(&w);
                at = right;
            }
            jw_arr_end(&w);
            jw_obj_end(&w);
        }
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    jw_obj_end(&w);
    free(refs);
    if (w.fail) {
        jw_free(&w);
        return NULL;
    }
    char* out = malloc(w.len + 1);
    if (out) {
        memcpy(out, w.buf, w.len);
        out[w.len] = 0;
    }
    jw_free(&w);
    return out;
}

static double rt_value(const JsonValue* t, double rate_to) {
    double v = json_get_num(t, "value", 0.0), r = json_get_num(t, "rate", rate_to);
    return r > 0.0 ? v * rate_to / r : v;
}

static bool ext_is(const char* path, const char* const* list) {
    const char* dot = strrchr(path, '.');
    if (!dot) return false;
    char e[16];
    size_t n = strlen(dot + 1);
    if (n >= sizeof e) return false;
    for (size_t i = 0; i <= n; i++) e[i] = (char)tolower((unsigned char)dot[1 + i]);
    for (int i = 0; list[i]; i++)
        if (strcmp(e, list[i]) == 0) return true;
    return false;
}

int otio_read_text(Scene* s, const char* text, size_t len, int* skipped, char* err, size_t err_cap) {
    if (skipped) *skipped = 0;
    JsonDoc doc;
    char jerr[160] = "";
    if (!json_parse(text, len, &doc, jerr, sizeof jerr)) {
        snprintf(err, err_cap, TR("OTIO inválido: %s"), jerr);
        return -1;
    }
    const JsonValue* root = &doc.root;
    const JsonValue* tracks = json_get(root, "tracks");
    if (strncmp(json_get_str(root, "OTIO_SCHEMA", ""), "Timeline.", 9) != 0 || !tracks) {
        json_free(&doc);
        snprintf(err, err_cap, "%s", TR("O arquivo não é uma timeline do OpenTimelineIO."));
        return -1;
    }
    Sequencer* q = scene_sequencer(s);
    if (!q) {
        json_free(&doc);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return -1;
    }
    double rate = s->fps > 0.0f ? s->fps : 24.0f;
    const JsonValue* gst = json_get(root, "global_start_time");
    double origin = gst ? rt_value(gst, rate) : (double)s->frame_start;
    int base = 0; // new channels above the used ones
    for (int i = 0; i < q->strip_count; i++)
        if (q->strips[i].channel > base) base = q->strips[i].channel;
    static const char* const audio_ext[] = { "wav", "flac", "mp3", "ogg", "aac", "m4a", "wma", "aif", "aiff", NULL };
    static const char* const image_ext[] = { "png", "jpg", "jpeg", "exr", "tif", "tiff", "tga", "bmp", "webp", "hdr", NULL };
    const JsonValue* children = json_get(tracks, "children");
    int added = 0, track_no = 0;
    for (size_t t = 0; t < json_len(children); t++) {
        const JsonValue* tr = json_at(children, t);
        if (strncmp(json_get_str(tr, "OTIO_SCHEMA", ""), "Track.", 6) != 0) {
            if (skipped) (*skipped)++;
            continue;
        }
        int channel = base + 1 + track_no++;
        if (channel > SEQ_MAX_CHANNELS) {
            if (skipped) (*skipped)++;
            continue;
        }
        bool audio_track = strcmp(json_get_str(tr, "kind", "Video"), "Audio") == 0;
        double at = origin;
        const JsonValue* items = json_get(tr, "children");
        for (size_t k = 0; k < json_len(items); k++) {
            const JsonValue* it = json_at(items, k);
            const char* schema = json_get_str(it, "OTIO_SCHEMA", "");
            const JsonValue* sr = json_get(it, "source_range");
            double dur = sr ? rt_value(json_get(sr, "duration"), rate) : 0.0;
            if (strncmp(schema, "Gap.", 4) == 0) {
                at += dur;
                continue;
            }
            if (strncmp(schema, "Clip.", 5) != 0) { // transitions take no time in OTIO; nested stacks are skipped
                if (strncmp(schema, "Transition.", 11) != 0) at += dur;
                if (skipped) (*skipped)++;
                continue;
            }
            const JsonValue* ref = json_get(it, "media_reference");
            if (!ref) { // Clip.2: the active one of media_references
                const JsonValue* refs = json_get(it, "media_references");
                ref = json_get(refs, json_get_str(it, "active_media_reference_key", "DEFAULT_MEDIA"));
            }
            const char* path = json_get_str(ref, "target_url", "");
            if (strncmp(path, "file://", 7) == 0) path += 7;
            if (!path[0] || dur <= 0.0) {
                at += dur;
                if (skipped) (*skipped)++;
                continue;
            }
            double in = sr ? rt_value(json_get(sr, "start_time"), rate) : 0.0;
            const JsonValue* ar = json_get(ref, "available_range");
            double avail = ar ? rt_value(json_get(ar, "duration"), rate) + rt_value(json_get(ar, "start_time"), rate) : in + dur;
            if (avail < in + dur) avail = in + dur;
            double start = at - in; // where the content's frame 0 would be
            const char* name = json_get_str(it, "name", "");
            int idx = -1;
            bool sound = audio_track || ext_is(path, audio_ext);
            if (sound) {
                int snd = seq_sound_add(q, path);
                if (snd >= 0) idx = seq_strip_add(q, snd, channel, start, avail, name[0] ? name : q->sounds[snd].name);
            } else {
                idx = seq_strip_add_visual(q, ext_is(path, image_ext) ? SEQ_TYPE_IMAGE : SEQ_TYPE_MOVIE, channel, start, avail, name[0] ? name : path);
                if (idx >= 0) {
                    SeqStrip* st = &q->strips[idx];
                    snprintf(st->vis.path, sizeof st->vis.path, "%s", path);
                    st->vis.media_kind = ext_is(path, image_ext) ? 0 : VIDEO_MOVIE;
                }
            }
            if (idx >= 0) {
                SeqStrip* st = &q->strips[idx];
                st->len = avail;
                st->len_pending = false;
                st->offs_start = in;
                st->offs_end = avail - in - dur;
                added++;
            } else if (skipped) {
                (*skipped)++;
            }
            at += dur;
        }
    }
    json_free(&doc);
    seq_touch(q);
    return added;
}

static bool otio_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    (void)opt;
    int skipped = 0;
    char* text = otio_build(s, &skipped);
    if (!text) {
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    FILE* f = tl_fopen(path, "wb");
    bool ok = f && fwrite(text, 1, strlen(text), f) == strlen(text);
    if (f && fclose(f) != 0) ok = false;
    free(text);
    if (!ok) {
        snprintf(err, err_cap, "%s", TR("Erro ao gravar o arquivo."));
        return false;
    }
    if (rep && skipped) {
        rep->skipped = skipped;
        io_report_warn(rep, TR("%d strip(s) sem arquivo (efeitos, cor, texto) ficaram fora"), skipped);
    }
    return true;
}

static bool otio_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    (void)opt;
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        snprintf(err, err_cap, "%s", TR("Não foi possível abrir o arquivo."));
        return false;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = n > 0 ? malloc((size_t)n) : NULL;
    bool read = text && fread(text, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!read) {
        free(text);
        snprintf(err, err_cap, "%s", TR("Não foi possível abrir o arquivo."));
        return false;
    }
    int skipped = 0;
    int added = otio_read_text(s, text, (size_t)n, &skipped, err, err_cap);
    free(text);
    if (added < 0) return false;
    if (rep) {
        rep->skipped = skipped;
        if (skipped) io_report_warn(rep, TR("%d item(ns) da timeline ficaram fora (transições, pilhas, sem arquivo)"), skipped);
    }
    return true;
}

const IoFormat g_io_otio = {
    IO_FMT_OTIO, IO_CAT_SPECIAL, "OpenTimelineIO (.otio)", "otio",
    N_("A timeline do sequenciador (filmes, imagens e sons) para editores de vídeo: Resolve, Premiere, Avid, Hiero"),
    true, true,
    otio_import_file, otio_export_file,
    0, 0,
    NULL, 0, NULL, 0, NULL,
};
