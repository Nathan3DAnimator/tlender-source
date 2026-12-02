// The scene's sequencer (sequencer.h): sounds, channels, the sound and video strips and their editing operations.
#include "sequencer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"

void seq_init(Sequencer* q) {
    memset(q, 0, sizeof *q);
    q->active = -1;
    q->volume = 1.0f;
    q->scrub = true;          // Tlender's default (Blender's is off): the needle plays the sound under it
    q->sync = SEQ_SYNC_AUDIO; // Blender's default for new scenes ("Sync to Audio")
    q->timeline_waveform = true;
}

static void strip_free(SeqStrip* s) {
    fcurve_free(&s->volume_curve);
    fcurve_free(&s->pan_curve);
    fcurve_free(&s->vis.opacity_curve);
    if (s->meta) {
        seq_free(s->meta);
        free(s->meta);
        s->meta = NULL;
    }
}

void seq_free(Sequencer* q) {
    for (int i = 0; i < q->strip_count; i++) strip_free(&q->strips[i]);
    free(q->strips);
    free(q->sounds);
    memset(q, 0, sizeof *q);
    q->active = -1;
}

static bool strip_copy(SeqStrip* d, const SeqStrip* s) {
    *d = *s;
    memset(&d->volume_curve, 0, sizeof d->volume_curve);
    memset(&d->pan_curve, 0, sizeof d->pan_curve);
    memset(&d->vis.opacity_curve, 0, sizeof d->vis.opacity_curve);
    d->meta = NULL;
    if (!fcurve_copy(&d->volume_curve, &s->volume_curve) || !fcurve_copy(&d->pan_curve, &s->pan_curve) ||
        !fcurve_copy(&d->vis.opacity_curve, &s->vis.opacity_curve)) {
        strip_free(d);
        return false;
    }
    if (s->meta) { // a meta's strips: a copy of their own
        d->meta = malloc(sizeof *d->meta);
        if (!d->meta || !seq_copy(d->meta, s->meta)) {
            free(d->meta);
            d->meta = NULL;
            strip_free(d);
            return false;
        }
    }
    return true;
}

bool seq_copy(Sequencer* d, const Sequencer* s) {
    Sequencer t = *s;
    t.sounds = NULL;
    t.strips = NULL;
    t.sound_cap = s->sound_count;
    t.strip_cap = s->strip_count;
    t.strip_count = 0;
    if (s->sound_count) {
        t.sounds = malloc((size_t)s->sound_count * sizeof *t.sounds);
        if (!t.sounds) goto fail;
        memcpy(t.sounds, s->sounds, (size_t)s->sound_count * sizeof *t.sounds);
    }
    if (s->strip_count) {
        t.strips = calloc((size_t)s->strip_count, sizeof *t.strips);
        if (!t.strips) goto fail;
        for (int i = 0; i < s->strip_count; i++) {
            if (!strip_copy(&t.strips[i], &s->strips[i])) goto fail;
            t.strip_count++;
        }
    }
    *d = t;
    return true;
fail:
    seq_free(&t);
    seq_init(d);
    return false;
}

void seq_touch(Sequencer* q) { q->revision++; }

// --- Sounds ----------------------------------------------------------------------------------------------------------

static const char* file_name(const char* path) {
    const char* n = path;
    for (const char* c = path; *c; c++)
        if (*c == '/' || *c == '\\') n = c + 1;
    return n;
}

int seq_sound_add(Sequencer* q, const char* path) {
    for (int i = 0; i < q->sound_count; i++)
        if (strcmp(q->sounds[i].path, path) == 0) return i;
    if (q->sound_count == q->sound_cap) {
        int nc = q->sound_cap ? q->sound_cap * 2 : 8;
        SeqSound* n = realloc(q->sounds, (size_t)nc * sizeof *n);
        if (!n) return -1;
        q->sounds = n;
        q->sound_cap = nc;
    }
    SeqSound* s = &q->sounds[q->sound_count];
    memset(s, 0, sizeof *s);
    snprintf(s->path, sizeof s->path, "%s", path);
    // a unique name (Blender's ID names: "voice.wav", "voice.wav.001")
    const char* base = file_name(path);
    snprintf(s->name, sizeof s->name, "%s", base);
    for (int k = 1; k < 1000; k++) {
        bool taken = false;
        for (int i = 0; i < q->sound_count && !taken; i++) taken = strcmp(q->sounds[i].name, s->name) == 0;
        if (!taken) break;
        snprintf(s->name, sizeof s->name, "%.*s.%03d", SEQ_NAME_LEN - 6, base, k);
    }
    seq_touch(q);
    return q->sound_count++;
}

int seq_sound_users(const Sequencer* q, int sound) {
    int n = 0;
    for (int i = 0; i < q->strip_count; i++) n += q->strips[i].type == SEQ_TYPE_SOUND && q->strips[i].sound == sound;
    return n;
}

void seq_sound_remove_unused(Sequencer* q) {
    for (int i = q->sound_count - 1; i >= 0; i--) {
        if (seq_sound_users(q, i)) continue;
        memmove(&q->sounds[i], &q->sounds[i + 1], (size_t)(q->sound_count - i - 1) * sizeof q->sounds[0]);
        q->sound_count--;
        for (int k = 0; k < q->strip_count; k++)
            if (q->strips[k].sound > i) q->strips[k].sound--;
    }
    seq_touch(q);
}

// --- Strips ----------------------------------------------------------------------------------------------------------

double seq_strip_left(const SeqStrip* s) { return s->start + s->offs_start; }
double seq_strip_right(const SeqStrip* s) { return s->start + s->len - s->offs_end; }

bool seq_strip_overlaps(const Sequencer* q, int channel, double a, double b, int skip_selected, int skip) {
    for (int i = 0; i < q->strip_count; i++) {
        const SeqStrip* s = &q->strips[i];
        if (i == skip || s->channel != channel || (skip_selected && s->select)) continue;
        double l = seq_strip_left(s), r = seq_strip_right(s);
        if (a < r - 1e-6 && l < b - 1e-6) return true;
    }
    return false;
}

int seq_free_channel(const Sequencer* q, int channel, double a, double b, int skip) {
    if (channel < 1) channel = 1;
    for (int c = channel; c <= SEQ_MAX_CHANNELS; c++)
        if (!seq_strip_overlaps(q, c, a, b, 0, skip)) return c;
    return 0;
}

void seq_strip_unique_name(const Sequencer* q, const char* base, int skip, char* out, int cap) {
    char stem[SEQ_NAME_LEN];
    snprintf(stem, sizeof stem, "%s", base && base[0] ? base : "Sound");
    size_t n = strlen(stem); // "Name.003" -> "Name" (as Blender counts up from the stem)
    if (n > 4 && stem[n - 4] == '.' && stem[n - 3] >= '0' && stem[n - 3] <= '9' && stem[n - 2] >= '0' && stem[n - 2] <= '9' &&
        stem[n - 1] >= '0' && stem[n - 1] <= '9')
        stem[n - 4] = '\0';
    snprintf(out, (size_t)cap, "%s", base && base[0] ? base : stem);
    for (int k = 0; k < 10000; k++) {
        bool taken = false;
        for (int i = 0; i < q->strip_count && !taken; i++) taken = i != skip && strcmp(q->strips[i].name, out) == 0;
        if (!taken) return;
        snprintf(out, (size_t)cap, "%.*s.%03d", SEQ_NAME_LEN - 6, stem, k + 1);
    }
}

static int strip_alloc(Sequencer* q) {
    if (q->strip_count == q->strip_cap) {
        int nc = q->strip_cap ? q->strip_cap * 2 : 16;
        SeqStrip* n = realloc(q->strips, (size_t)nc * sizeof *n);
        if (!n) return -1;
        q->strips = n;
        q->strip_cap = nc;
    }
    SeqStrip* s = &q->strips[q->strip_count];
    memset(s, 0, sizeof *s);
    return q->strip_count++;
}

int seq_strip_add(Sequencer* q, int sound, int channel, double start, double len, const char* name) {
    if (sound < 0 || sound >= q->sound_count || len <= 0.0) return -1;
    int ch = seq_free_channel(q, channel, start, start + len, -1);
    if (!ch) return -1;
    int i = strip_alloc(q);
    if (i < 0) return -1;
    SeqStrip* s = &q->strips[i];
    s->sound = sound;
    s->channel = ch;
    s->vis.input1 = s->vis.input2 = -1;
    s->start = start;
    s->len = len;
    s->volume = 1.0f;
    fcurve_init(&s->volume_curve, "", CH_PROP, "volume");
    fcurve_init(&s->pan_curve, "", CH_PROP, "pan");
    char nm[SEQ_NAME_LEN];
    seq_strip_unique_name(q, name && name[0] ? name : q->sounds[sound].name, i, nm, sizeof nm);
    snprintf(s->name, sizeof s->name, "%s", nm);
    for (int k = 0; k < q->strip_count; k++) q->strips[k].select = q->strips[k].select_left = q->strips[k].select_right = false;
    s->select = true;
    q->active = i;
    seq_touch(q);
    return i;
}

void seq_strip_remove(Sequencer* q, int i) {
    if (i < 0 || i >= q->strip_count) return;
    strip_free(&q->strips[i]);
    memmove(&q->strips[i], &q->strips[i + 1], (size_t)(q->strip_count - i - 1) * sizeof q->strips[0]);
    q->strip_count--;
    if (q->active == i) q->active = -1;
    else if (q->active > i) q->active--;
    for (int k = 0; k < q->strip_count; k++) { // the effects on the strips after it, and on it
        int* in[2] = { &q->strips[k].vis.input1, &q->strips[k].vis.input2 };
        for (int a = 0; a < 2; a++) *in[a] = *in[a] == i ? -1 : *in[a] > i ? *in[a] - 1 : *in[a];
    }
    seq_touch(q);
}

int seq_delete_selected(Sequencer* q) {
    int n = 0;
    for (int i = q->strip_count - 1; i >= 0; i--)
        if (q->strips[i].select && !q->strips[i].lock && !q->channels[q->strips[i].channel].lock) {
            seq_strip_remove(q, i);
            n++;
        }
    return n;
}

static bool editable(const Sequencer* q, const SeqStrip* s) {
    return !s->lock && !(s->channel >= 1 && s->channel <= SEQ_MAX_CHANNELS && q->channels[s->channel].lock);
}

// An effect on other strips: it follows them (seq_effects_update), it never moves or splits by itself
static bool attached(const SeqStrip* s) {
    return seq_type_is_effect(s->type) && (s->vis.input1 >= 0 || s->vis.input2 >= 0);
}

int seq_split_strip(Sequencer* q, int i, double frame, bool hard) {
    if (i < 0 || i >= q->strip_count) return -1;
    SeqStrip* s = &q->strips[i];
    if (!(frame > seq_strip_left(s) + 1e-6 && frame < seq_strip_right(s) - 1e-6)) return -1;
    int j = strip_alloc(q);
    if (j < 0) return -1;
    s = &q->strips[i]; // realloc
    SeqStrip* r = &q->strips[j];
    if (!strip_copy(r, s)) {
        q->strip_count--;
        return -1;
    }
    double total_right = s->start + s->len; // end of the content
    if (hard) {
        // left: the content ends at the cut; right: it begins at the cut (content_start skips what was before)
        double cut_in = frame - s->start;
        s->len = cut_in;
        s->offs_end = 0.0;
        r->content_start = s->content_start + cut_in;
        r->start = frame;
        r->len = total_right - frame;
        r->offs_start = 0.0;
    } else {
        s->offs_end = total_right - frame;
        r->offs_start = frame - r->start;
    }
    s->fade_out = 0.0f; // the cut plays continuously: no fades inside it
    r->fade_in = 0.0f;
    char nm[SEQ_NAME_LEN];
    seq_strip_unique_name(q, s->name, j, nm, sizeof nm);
    snprintf(r->name, sizeof r->name, "%s", nm);
    seq_touch(q);
    return j;
}

int seq_split(Sequencer* q, double frame, bool hard) {
    bool any = false;
    for (int i = 0; i < q->strip_count && !any; i++) any = q->strips[i].select;
    int n = 0, count = q->strip_count;
    int* right = malloc((size_t)(count ? count : 1) * sizeof *right);
    int nr = 0;
    for (int i = 0; i < count; i++) {
        SeqStrip* s = &q->strips[i];
        if ((any && !s->select) || !editable(q, s) || attached(s)) continue;
        int j = seq_split_strip(q, i, frame, hard);
        if (j >= 0) {
            n++;
            if (right) right[nr++] = j;
        }
    }
    if (n) { // Blender selects the side after the cut
        for (int i = 0; i < q->strip_count; i++) q->strips[i].select = q->strips[i].select_left = q->strips[i].select_right = false;
        for (int k = 0; k < nr; k++) q->strips[right[k]].select = true;
        if (nr) q->active = right[nr - 1];
    }
    free(right);
    return n;
}

int seq_duplicate_selected(Sequencer* q) {
    int count = q->strip_count, n = 0;
    int* copy_of = malloc((size_t)(count ? count : 1) * sizeof *copy_of); // the copy of each original, -1
    for (int i = 0; copy_of && i < count; i++) copy_of[i] = -1;
    for (int i = 0; i < count; i++) {
        if (!q->strips[i].select) continue;
        int j = strip_alloc(q);
        if (j < 0) break;
        if (!strip_copy(&q->strips[j], &q->strips[i])) {
            q->strip_count--;
            break;
        }
        char nm[SEQ_NAME_LEN];
        seq_strip_unique_name(q, q->strips[i].name, j, nm, sizeof nm);
        snprintf(q->strips[j].name, sizeof q->strips[j].name, "%s", nm);
        q->strips[j].lock = false;
        if (copy_of) copy_of[i] = j;
        q->strips[i].select = q->strips[i].select_left = q->strips[i].select_right = false;
        if (q->active == i) q->active = j;
        n++;
    }
    // a copied effect takes the copies of its inputs when they were copied too (Blender duplicates them together)
    for (int i = 0; copy_of && i < count; i++) {
        if (copy_of[i] < 0) continue;
        SeqVisual* v = &q->strips[copy_of[i]].vis;
        if (v->input1 >= 0 && v->input1 < count && copy_of[v->input1] >= 0) v->input1 = copy_of[v->input1];
        if (v->input2 >= 0 && v->input2 < count && copy_of[v->input2] >= 0) v->input2 = copy_of[v->input2];
    }
    free(copy_of);
    if (n) seq_touch(q);
    return n;
}

void seq_select_all(Sequencer* q, int action) {
    bool any = false;
    for (int i = 0; i < q->strip_count; i++) any |= q->strips[i].select;
    for (int i = 0; i < q->strip_count; i++) {
        SeqStrip* s = &q->strips[i];
        bool v = action == 0 ? true : action == 1 ? false : action == 2 ? !s->select : !any;
        s->select = v;
        s->select_left = s->select_right = false;
    }
}

void seq_select_box(Sequencer* q, double f0, double f1, int c0, int c1, int mode) {
    if (f1 < f0) { double t = f0; f0 = f1; f1 = t; }
    if (c1 < c0) { int t = c0; c0 = c1; c1 = t; }
    for (int i = 0; i < q->strip_count; i++) {
        SeqStrip* s = &q->strips[i];
        bool in = s->channel >= c0 && s->channel <= c1 && seq_strip_left(s) < f1 && seq_strip_right(s) > f0;
        if (mode == 0) s->select = in;
        else if (in) s->select = mode == 1;
        s->select_left = s->select_right = false;
    }
}

int seq_mute(Sequencer* q, int mode) {
    int n = 0;
    for (int i = 0; i < q->strip_count; i++) {
        SeqStrip* s = &q->strips[i];
        bool target = mode == 2 ? !s->select : s->select;
        if (!target) continue;
        bool v = mode != 0;
        if (s->mute != v) n++;
        s->mute = v;
    }
    if (n) seq_touch(q);
    return n;
}

int seq_lock(Sequencer* q, bool lock) {
    int n = 0;
    for (int i = 0; i < q->strip_count; i++)
        if (q->strips[i].select && q->strips[i].lock != lock) {
            q->strips[i].lock = lock;
            n++;
        }
    if (n) seq_touch(q);
    return n;
}

// --- Move and trim ---------------------------------------------------------------------------------------------------

bool seq_transform_begin(Sequencer* q, SeqXform* x, int mode, double current_frame, int scene_start, int scene_end) {
    memset(x, 0, sizeof *x);
    x->mode = mode;
    int n = 0;
    for (int i = 0; i < q->strip_count; i++) {
        const SeqStrip* s = &q->strips[i];
        if (!s->select || !editable(q, s) || attached(s)) continue;
        if (mode == SEQX_TRIM && !s->select_left && !s->select_right) continue;
        n++;
    }
    if (!n) return false;
    x->index = malloc((size_t)n * sizeof *x->index);
    x->saved = malloc((size_t)n * sizeof *x->saved);
    if (!x->index || !x->saved) {
        free(x->index);
        free(x->saved);
        memset(x, 0, sizeof *x);
        return false;
    }
    for (int i = 0; i < q->strip_count; i++) {
        const SeqStrip* s = &q->strips[i];
        if (!s->select || !editable(q, s) || attached(s)) continue;
        if (mode == SEQX_TRIM && !s->select_left && !s->select_right) continue;
        x->index[x->count] = i;
        x->saved[x->count++] = *s;
    }
    // snap targets: the other strips' edges, the playhead and the scene range
    x->snap_targets[x->snap_count++] = current_frame;
    x->snap_targets[x->snap_count++] = scene_start;
    x->snap_targets[x->snap_count++] = scene_end + 1;
    for (int i = 0; i < q->strip_count && x->snap_count + 2 <= 512; i++) {
        if (q->strips[i].select) continue;
        x->snap_targets[x->snap_count++] = seq_strip_left(&q->strips[i]);
        x->snap_targets[x->snap_count++] = seq_strip_right(&q->strips[i]);
    }
    return true;
}

// The moving edges of a saved strip (both ends when moving; the selected handle when trimming)
static int moving_edges(const SeqXform* x, int k, double* e) {
    const SeqStrip* s = &x->saved[k];
    int n = 0;
    if (x->mode == SEQX_MOVE || s->select_left) e[n++] = seq_strip_left(s);
    if (x->mode == SEQX_MOVE || s->select_right) e[n++] = seq_strip_right(s);
    return n;
}

double seq_transform_apply(Sequencer* q, SeqXform* x, double dframe, int dchannel, double snap_frames, bool round_frames) {
    bool snapped = false;
    if (snap_frames > 0.0) { // the moved edge nearest to a target snaps to it
        double best = snap_frames, adjust = 0.0;
        for (int k = 0; k < x->count; k++) {
            double e[2];
            int ne = moving_edges(x, k, e);
            for (int a = 0; a < ne; a++)
                for (int t = 0; t < x->snap_count; t++) {
                    double d = x->snap_targets[t] - (e[a] + dframe);
                    if (fabs(d) < best) {
                        best = fabs(d);
                        adjust = d;
                        snapped = true;
                    }
                }
        }
        dframe += adjust;
    }
    if (round_frames && !snapped) dframe = floor(dframe + 0.5);
    for (int k = 0; k < x->count; k++) {
        SeqStrip* s = &q->strips[x->index[k]];
        const SeqStrip* o = &x->saved[k];
        if (x->mode == SEQX_MOVE) {
            s->start = o->start + dframe;
            int ch = o->channel + dchannel;
            s->channel = ch < 1 ? 1 : ch > SEQ_MAX_CHANNELS ? SEQ_MAX_CHANNELS : ch;
        } else {
            // trim inside the content: offsets stay >= 0 and the strip keeps at least one frame
            if (o->select_left) {
                double os = o->offs_start + dframe;
                double max_os = o->len - o->offs_end - 1.0;
                if (os < 0.0) os = 0.0;
                if (os > max_os) os = max_os;
                s->offs_start = os;
            }
            if (o->select_right) {
                double oe = o->offs_end - dframe;
                double max_oe = o->len - s->offs_start - 1.0;
                if (oe < 0.0) oe = 0.0;
                if (oe > max_oe) oe = max_oe;
                s->offs_end = oe;
            }
        }
    }
    seq_effects_update(q); // the effects on the moved strips follow them
    seq_touch(q);
    return dframe;
}

void seq_transform_end(Sequencer* q, SeqXform* x, bool confirm) {
    if (!confirm) {
        for (int k = 0; k < x->count; k++) {
            SeqStrip* s = &q->strips[x->index[k]];
            FCurve vc = s->volume_curve, pc = s->pan_curve, oc = s->vis.opacity_curve;
            *s = x->saved[k];
            s->volume_curve = vc; // the curves never moved
            s->pan_curve = pc;
            s->vis.opacity_curve = oc;
        }
    } else {
        for (int k = 0; k < x->count; k++) {
            SeqStrip* s = &q->strips[x->index[k]];
            double d = s->start - x->saved[k].start;
            if (x->mode == SEQX_MOVE && d != 0.0) { // the keys go with the strip (Blender offsets the animation)
                FCurve* c[3] = { &s->volume_curve, &s->pan_curve, &s->vis.opacity_curve };
                for (int a = 0; a < 3; a++) {
                    for (int i = 0; i < c[a]->count; i++) {
                        c[a]->keys[i].frame += (float)d;
                        c[a]->keys[i].lx += (float)d;
                        c[a]->keys[i].rx += (float)d;
                    }
                }
            }
        }
        // overlaps: each moved strip in turn goes up to the next free channel (Blender's shuffle); the strips that
        // still have to be placed don't count
        uint8_t* pending = calloc((size_t)(q->strip_count ? q->strip_count : 1), 1);
        for (int k = 0; pending && k < x->count; k++) pending[x->index[k]] = 1;
        for (int k = 0; k < x->count; k++) {
            int i = x->index[k];
            SeqStrip* s = &q->strips[i];
            if (pending) pending[i] = 0;
            double a = seq_strip_left(s), b = seq_strip_right(s);
            for (int c = s->channel; c <= SEQ_MAX_CHANNELS; c++) {
                bool free_c = true;
                for (int j = 0; j < q->strip_count && free_c; j++) {
                    if (j == i || q->strips[j].channel != c || (pending && pending[j])) continue;
                    double l = seq_strip_left(&q->strips[j]), r = seq_strip_right(&q->strips[j]);
                    free_c = !(a < r - 1e-6 && l < b - 1e-6);
                }
                if (free_c) {
                    s->channel = c;
                    break;
                }
            }
        }
        free(pending);
    }
    seq_effects_update(q);
    seq_touch(q);
    free(x->index);
    free(x->saved);
    memset(x, 0, sizeof *x);
}

// --- Values over time ------------------------------------------------------------------------------------------------

float seq_strip_volume_at(const SeqStrip* s, double frame) {
    return s->volume_curve.count ? fcurve_eval(&s->volume_curve, (float)frame) : s->volume;
}

float seq_strip_pan_at(const SeqStrip* s, double frame) {
    return s->pan_curve.count ? fcurve_eval(&s->pan_curve, (float)frame) : s->pan;
}

float seq_strip_fade_at(const SeqStrip* s, double frame) {
    double g = 1.0;
    if (s->fade_in > 0.0f) {
        double t = (frame - seq_strip_left(s)) / s->fade_in;
        if (t < g) g = t;
    }
    if (s->fade_out > 0.0f) {
        double t = (seq_strip_right(s) - frame) / s->fade_out;
        if (t < g) g = t;
    }
    return (float)(g < 0.0 ? 0.0 : g > 1.0 ? 1.0 : g);
}

float seq_strip_opacity_at(const SeqStrip* s, double frame) {
    float o = s->vis.opacity_curve.count ? fcurve_eval(&s->vis.opacity_curve, (float)frame) : s->vis.opacity;
    o *= seq_strip_fade_at(s, frame);
    return o < 0.0f ? 0.0f : o > 1.0f ? 1.0f : o;
}

// --- Visual strips and effects ---------------------------------------------------------------------------------------

bool seq_type_is_effect(int type) { return type >= SEQ_TYPE_CROSS && type <= SEQ_TYPE_MULTICAM; }
bool seq_type_is_visual(int type) { return type > SEQ_TYPE_SOUND && type < SEQ_TYPE_COUNT; }

int seq_type_inputs(int type) {
    switch (type) {
    case SEQ_TYPE_CROSS: case SEQ_TYPE_GAMMA_CROSS: case SEQ_TYPE_WIPE: case SEQ_TYPE_ADD: case SEQ_TYPE_SUBTRACT:
    case SEQ_TYPE_MULTIPLY: case SEQ_TYPE_ALPHA_OVER: case SEQ_TYPE_ALPHA_UNDER: case SEQ_TYPE_COLOR_MIX: return 2;
    case SEQ_TYPE_GLOW: case SEQ_TYPE_BLUR: case SEQ_TYPE_SPEED: return 1;
    default: return 0;
    }
}

const char* seq_type_label(int type) {
    static const char* const k[SEQ_TYPE_COUNT] = {
        N_("Som"), N_("Filme"), N_("Imagem"), N_("Cor"), N_("Texto"), N_("Camada de ajuste"), N_("Cruzar"),
        N_("Cruzar com gama"), N_("Wipe"), N_("Somar"), N_("Subtrair"), N_("Multiplicar"), N_("Alpha Over"),
        N_("Alpha Under"), N_("Mistura de cor"), N_("Glow"), N_("Desfoque gaussiano"), N_("Controle de velocidade"),
        N_("Multicâmera"), N_("Cena"), N_("Strip meta"),
    };
    return type >= 0 && type < SEQ_TYPE_COUNT ? k[type] : "";
}

const char* seq_blend_label(int blend) {
    static const char* const k[SEQ_BLEND_COUNT] = {
        N_("Substituir"), N_("Cruzar"), N_("Escurecer"), N_("Multiplicar"), N_("Queimar cor"), N_("Queimar linear"),
        N_("Clarear"), N_("Tela"), N_("Subexpor cor"), N_("Somar"), N_("Sobrepor"), N_("Luz suave"), N_("Luz forte"),
        N_("Luz vívida"), N_("Luz linear"), N_("Luz pontual"), N_("Diferença"), N_("Exclusão"), N_("Subtrair"),
        N_("Matiz"), N_("Saturação"), N_("Cor"), N_("Valor"), N_("Alpha Over"), N_("Alpha Under"), N_("Cruzar com gama"),
    };
    return blend >= 0 && blend < SEQ_BLEND_COUNT ? k[blend] : "";
}

const char* seq_blend_id(int blend) {
    static const char* const k[SEQ_BLEND_COUNT] = {
        "REPLACE", "CROSS", "DARKEN", "MULTIPLY", "BURN", "LINEAR_BURN", "LIGHTEN", "SCREEN", "DODGE", "ADD", "OVERLAY",
        "SOFT_LIGHT", "HARD_LIGHT", "VIVID_LIGHT", "LINEAR_LIGHT", "PIN_LIGHT", "DIFFERENCE", "EXCLUSION", "SUBTRACT",
        "HUE", "SATURATION", "COLOR", "VALUE", "ALPHA_OVER", "ALPHA_UNDER", "GAMMA_CROSS",
    };
    return blend >= 0 && blend < SEQ_BLEND_COUNT ? k[blend] : "REPLACE";
}

void seq_visual_default(SeqVisual* v, int type) {
    memset(v, 0, sizeof *v);
    // Blender: new movie, image, color and text strips blend Alpha Over, effects and adjustment layers Replace
    v->blend = seq_type_is_effect(type) || type == SEQ_TYPE_ADJUSTMENT ? SEQ_BLEND_REPLACE : SEQ_BLEND_ALPHA_OVER;
    v->opacity = 1.0f;
    fcurve_init(&v->opacity_curve, "", CH_PROP, "blend_alpha");
    v->scale[0] = v->scale[1] = 1.0f;
    v->origin[0] = v->origin[1] = 0.5f;
    v->saturation = v->multiply = 1.0f;
    v->color[0] = v->color[1] = v->color[2] = v->color[3] = 1.0f;
    v->media_first = 1;
    v->font_size = 60.0f;
    v->location[0] = 0.5f;
    v->location[1] = 0.5f;
    v->anchor_x = v->anchor_y = SEQ_ANCHOR_CENTER;
    v->shadow_color[3] = 1.0f;
    v->box_color[0] = v->box_color[1] = v->box_color[2] = 0.2f;
    v->box_color[3] = 1.0f;
    v->box_margin = 0.01f;
    v->input1 = v->input2 = -1;
    v->default_fade = true;
    v->effect_fac = 1.0f;
    v->wipe_type = SEQ_WIPE_SINGLE;
    v->mix_blend = SEQ_BLEND_OVERLAY;
    v->mix_factor = 1.0f;
    v->glow_threshold = 0.5f;
    v->glow_clamp = 1.0f;
    v->glow_boost = 0.5f;
    v->glow_size = 3.0f;
    v->speed_factor = 1.0f;
    v->multicam_source = 1;
}

int seq_strip_add_visual(Sequencer* q, int type, int channel, double start, double len, const char* name) {
    if (!seq_type_is_visual(type) || !(len > 0.0)) return -1;
    int ch = seq_free_channel(q, channel < 1 ? 1 : channel, start, start + len, -1);
    if (!ch) return -1;
    int i = strip_alloc(q);
    if (i < 0) return -1;
    SeqStrip* s = &q->strips[i];
    s->type = type;
    s->sound = -1;
    s->channel = ch;
    s->start = start;
    s->len = len;
    s->volume = 1.0f;
    fcurve_init(&s->volume_curve, "", CH_PROP, "volume");
    fcurve_init(&s->pan_curve, "", CH_PROP, "pan");
    seq_visual_default(&s->vis, type);
    char nm[SEQ_NAME_LEN];
    seq_strip_unique_name(q, name && name[0] ? name : TR(seq_type_label(type)), i, nm, sizeof nm);
    snprintf(s->name, sizeof s->name, "%s", nm);
    for (int k = 0; k < q->strip_count; k++) q->strips[k].select = q->strips[k].select_left = q->strips[k].select_right = false;
    s->select = true;
    q->active = i;
    seq_touch(q);
    return i;
}

// The range an effect spans from its inputs (false when it has none to follow)
static bool effect_range(const Sequencer* q, const SeqStrip* e, double* a, double* b) {
    int in[2] = { e->vis.input1, e->vis.input2 }, n = 0;
    for (int k = 0; k < 2; k++) {
        if (in[k] < 0 || in[k] >= q->strip_count) continue;
        double l = seq_strip_left(&q->strips[in[k]]), r = seq_strip_right(&q->strips[in[k]]);
        if (n == 0) *a = l, *b = r;
        else *a = fmax(*a, l), *b = fmin(*b, r);
        n++;
    }
    if (n && *b <= *a) *b = *a + 1.0; // inputs that don't overlap: a frame (Blender keeps the effect, empty)
    return n > 0;
}

int seq_effect_add(Sequencer* q, int type, int in1, int in2) {
    int need = seq_type_inputs(type);
    if (!seq_type_is_effect(type) || (need >= 1 && (in1 < 0 || in1 >= q->strip_count)) ||
        (need == 2 && (in2 < 0 || in2 >= q->strip_count || in2 == in1)))
        return -1;
    int top = 1;
    if (need >= 1) top = q->strips[in1].channel;
    if (need == 2 && q->strips[in2].channel > top) top = q->strips[in2].channel;
    SeqStrip probe;
    memset(&probe, 0, sizeof probe);
    probe.vis.input1 = need >= 1 ? in1 : -1;
    probe.vis.input2 = need == 2 ? in2 : -1;
    double a = 1.0, b = 26.0; // inputless (Multicam): 25 frames from the first one
    effect_range(q, &probe, &a, &b);
    int i = seq_strip_add_visual(q, type, top + 1, a, b - a, NULL);
    if (i < 0) return -1;
    q->strips[i].vis.input1 = probe.vis.input1;
    q->strips[i].vis.input2 = probe.vis.input2;
    return i;
}

void seq_effects_update(Sequencer* q) {
    for (int pass = 0; pass < 4; pass++) { // effects on effects follow in a few passes
        bool moved = false;
        for (int i = 0; i < q->strip_count; i++) {
            SeqStrip* e = &q->strips[i];
            double a, b;
            if (!seq_type_is_effect(e->type) || !effect_range(q, e, &a, &b)) continue;
            if (e->start == a && e->len == b - a && e->offs_start == 0.0 && e->offs_end == 0.0) continue;
            e->start = a;
            e->len = b - a;
            e->offs_start = e->offs_end = 0.0;
            moved = true;
        }
        if (!moved) break;
    }
}

void seq_strip_key(SeqStrip* s, int which, double frame) {
    if (which == 2) { // the opacity (Blender's blend_alpha)
        FCurve* o = &s->vis.opacity_curve;
        if (!o->prop[0]) fcurve_init(o, "", CH_PROP, "blend_alpha");
        fcurve_insert(o, (float)frame, o->count ? fcurve_eval(o, (float)frame) : s->vis.opacity);
        return;
    }
    FCurve* c = which ? &s->pan_curve : &s->volume_curve;
    if (!c->prop[0]) fcurve_init(c, "", CH_PROP, which ? "pan" : "volume");
    float v = which ? seq_strip_pan_at(s, frame) : seq_strip_volume_at(s, frame);
    fcurve_insert(c, (float)frame, v);
}

bool seq_channel_audible(const Sequencer* q, int channel) {
    if (channel < 1 || channel > SEQ_MAX_CHANNELS) return false;
    if (q->channels[channel].mute) return false;
    bool solo = false;
    for (int c = 1; c <= SEQ_MAX_CHANNELS && !solo; c++) solo = q->channels[c].solo;
    return !solo || q->channels[channel].solo;
}

const char* seq_channel_name(const Sequencer* q, int channel, char* buf, int cap) {
    if (channel >= 1 && channel <= SEQ_MAX_CHANNELS && q->channels[channel].name[0])
        snprintf(buf, (size_t)cap, "%s", q->channels[channel].name);
    else
        snprintf(buf, (size_t)cap, TR("Canal %d"), channel);
    return buf;
}

bool seq_bounds(const Sequencer* q, double* first, double* last) {
    if (!q->strip_count) return false;
    *first = 1e30;
    *last = -1e30;
    for (int i = 0; i < q->strip_count; i++) {
        double l = seq_strip_left(&q->strips[i]), r = seq_strip_right(&q->strips[i]);
        if (l < *first) *first = l;
        if (r > *last) *last = r;
    }
    return true;
}

void seq_update_length(Sequencer* q, int sound, double duration, double fps, bool force) {
    bool changed = false;
    for (int i = 0; i < q->strip_count; i++) {
        SeqStrip* s = &q->strips[i];
        if (s->sound != sound || (!s->len_pending && !force)) continue;
        double len = duration * fps - s->content_start;
        if (len < 1.0) len = 1.0;
        s->len = len;
        if (s->offs_start > len - 1.0) s->offs_start = 0.0;
        if (s->offs_end > len - s->offs_start - 1.0) s->offs_end = 0.0;
        s->len_pending = false;
        changed = true;
    }
    if (changed) seq_touch(q);
}

// --- The scene's sequencer -------------------------------------------------------------------------------------------

#include "scene.h"

Sequencer* scene_sequencer(Scene* s) {
    if (!s->seq) {
        s->seq = malloc(sizeof *s->seq);
        if (s->seq) seq_init(s->seq);
    }
    return s->seq;
}

void scene_sequencer_free(Scene* s) {
    if (!s->seq) return;
    seq_free(s->seq);
    free(s->seq);
    s->seq = NULL;
}

bool seq_append(Sequencer* dst, const Sequencer* src) {
    if (!dst || !src) return false;
    bool empty = dst->strip_count == 0 && dst->sound_count == 0;
    int base = dst->strip_count; // src strip i becomes dst strip base + i (the effects' inputs too)
    for (int i = 0; i < src->strip_count; i++) {
        const SeqStrip* t = &src->strips[i];
        bool sound = t->type == SEQ_TYPE_SOUND;
        int snd = sound ? seq_sound_add(dst, src->sounds[t->sound].path) : -1;
        int j = snd >= 0 || !sound ? strip_alloc(dst) : -1;
        if (j < 0 || !strip_copy(&dst->strips[j], t)) {
            if (j >= 0) dst->strip_count--;
            return false;
        }
        dst->strips[j].sound = snd;
        SeqVisual* v = &dst->strips[j].vis;
        if (!sound) {
            if (v->input1 >= 0) v->input1 += base;
            if (v->input2 >= 0) v->input2 += base;
        }
        char nm[SEQ_NAME_LEN];
        seq_strip_unique_name(dst, t->name, j, nm, sizeof nm);
        snprintf(dst->strips[j].name, sizeof dst->strips[j].name, "%s", nm);
        if (src->active == i) dst->active = j;
    }
    for (int c = 1; c <= SEQ_MAX_CHANNELS; c++) {
        const SeqChannel* a = &src->channels[c];
        SeqChannel* b = &dst->channels[c];
        b->mute |= a->mute;
        b->lock |= a->lock;
        b->solo |= a->solo;
        if (!b->name[0]) snprintf(b->name, sizeof b->name, "%s", a->name);
    }
    if (empty) { // the scene had no sound yet: the file's audio settings come with its strips
        dst->volume = src->volume;
        dst->mute = src->mute;
        dst->scrub = src->scrub;
        dst->sync = src->sync;
    }
    seq_touch(dst);
    return true;
}

// --- Meta strips ---------------------------------------------------------------------------------------------------------

double seq_meta_shift(const SeqStrip* meta) { return meta->start - meta->vis.meta_origin; }

// Moves strip `from` of src to the end of dst (no copy of its data: the struct moves), the inputs that point to it
// follow through map (old index -> new index in dst, -1 elsewhere).
static bool strips_push(Sequencer* dst, const SeqStrip* t) {
    if (dst->strip_count == dst->strip_cap) {
        int cap = dst->strip_cap ? dst->strip_cap * 2 : 16;
        SeqStrip* n = realloc(dst->strips, sizeof *n * (size_t)cap);
        if (!n) return false;
        dst->strips = n;
        dst->strip_cap = cap;
    }
    dst->strips[dst->strip_count++] = *t;
    return true;
}

int seq_meta_make(Sequencer* q) {
    int n = 0, lowest = SEQ_MAX_CHANNELS;
    double a = 1e300, b = -1e300;
    for (int i = 0; i < q->strip_count; i++) {
        const SeqStrip* t = &q->strips[i];
        if (!t->select || t->lock) continue;
        if (!seq_type_is_visual(t->type)) return -1; // sounds play from the top level
        n++;
        if (t->channel < lowest) lowest = t->channel;
        if (seq_strip_left(t) < a) a = seq_strip_left(t);
        if (seq_strip_right(t) > b) b = seq_strip_right(t);
    }
    if (!n) return -1;
    for (int i = 0; i < q->strip_count; i++) { // an effect inside with an input outside, or the other way round
        const SeqStrip* t = &q->strips[i];
        bool in = t->select && !t->lock;
        int ins[2] = { t->vis.input1, t->vis.input2 };
        for (int k = 0; k < 2; k++) {
            if (!seq_type_is_visual(t->type) || ins[k] < 0 || ins[k] >= q->strip_count) continue;
            const SeqStrip* u = &q->strips[ins[k]];
            if (in != (u->select && !u->lock)) return -1;
        }
    }
    Sequencer* m = malloc(sizeof *m);
    int* map = malloc(sizeof(int) * (size_t)q->strip_count);
    SeqStrip* keep = malloc(sizeof *keep * (size_t)q->strip_count);
    if (!m || !map || !keep) {
        free(m);
        free(map);
        free(keep);
        return -1;
    }
    seq_init(m);
    int nk = 0;
    for (int i = 0; i < q->strip_count; i++) {
        SeqStrip* t = &q->strips[i];
        if (t->select && !t->lock) {
            map[i] = m->strip_count;
            t->select = t->select_left = t->select_right = false;
            strips_push(m, t);
        } else {
            map[i] = nk;
            keep[nk++] = *t;
        }
    }
    for (int i = 0; i < m->strip_count; i++) { // the inputs inside the meta: its own indices
        SeqVisual* v = &m->strips[i].vis;
        if (v->input1 >= 0) v->input1 = map[v->input1];
        if (v->input2 >= 0) v->input2 = map[v->input2];
    }
    for (int i = 0; i < nk; i++) {
        SeqVisual* v = &keep[i].vis;
        if (v->input1 >= 0) v->input1 = map[v->input1];
        if (v->input2 >= 0) v->input2 = map[v->input2];
    }
    memcpy(q->strips, keep, sizeof *keep * (size_t)nk);
    q->strip_count = nk;
    free(keep);
    free(map);
    char name[SEQ_NAME_LEN];
    seq_strip_unique_name(q, "MetaStrip", -1, name, sizeof name);
    int mi = seq_strip_add_visual(q, SEQ_TYPE_META, lowest, a, b - a, name);
    if (mi < 0) { // no memory: the strips stay inside a meta nobody holds; put them back
        for (int i = 0; i < m->strip_count; i++) strips_push(q, &m->strips[i]);
        free(m->strips);
        free(m);
        return -1;
    }
    SeqStrip* t = &q->strips[mi];
    t->start = a;
    t->len = b - a;
    t->vis.meta_origin = a;
    t->vis.blend = SEQ_BLEND_ALPHA_OVER;
    t->meta = m;
    seq_touch(m);
    seq_touch(q);
    return mi;
}

int seq_meta_separate(Sequencer* q, int i) {
    if (i < 0 || i >= q->strip_count || q->strips[i].type != SEQ_TYPE_META || !q->strips[i].meta) return 0;
    Sequencer* m = q->strips[i].meta;
    double shift = seq_meta_shift(&q->strips[i]);
    q->strips[i].meta = NULL;
    seq_strip_remove(q, i);
    for (int k = 0; k < q->strip_count; k++) q->strips[k].select = q->strips[k].select_left = q->strips[k].select_right = false;
    int base = q->strip_count, n = 0;
    for (int k = 0; k < m->strip_count; k++) {
        SeqStrip t = m->strips[k];
        t.start += shift;
        t.select = true;
        if (t.vis.input1 >= 0) t.vis.input1 += base;
        if (t.vis.input2 >= 0) t.vis.input2 += base;
        if (!strips_push(q, &t)) {
            strip_free(&m->strips[k]);
            continue;
        }
        int at = q->strip_count - 1;
        int ch = seq_free_channel(q, t.channel, seq_strip_left(&t), seq_strip_right(&t), at);
        if (ch > 0) q->strips[at].channel = ch;
        n++;
    }
    free(m->strips);
    free(m->sounds);
    free(m);
    q->active = q->strip_count - 1;
    seq_effects_update(q);
    seq_touch(q);
    return n;
}
