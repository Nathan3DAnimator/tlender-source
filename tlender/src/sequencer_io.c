// The sequencer in the .tlend file (v64), and the movie's audio settings:
//   sequencer <volume> <mute> <scrub> <sync> <timeline waveform> <sounds> <strips> <channels> <active> <use sequencer>
//   ssound <name>                     then  spath <path>   ("//relative" to the .tlend when it can be, as Blender)
//   sstrip <sound> <channel> <start> <len> <content start> <offset start> <offset end> <sound offset> <volume> <pan>
//          <fade in> <fade out> <flags> <volume keys> <pan keys> <name>   then the keys ("k ..." lines, as the actions')
//          v88: flag 64, a picture strip (sound -1): then "svis <type> <opacity keys> <has path> <has text> <key=value...>",
//          "svpath <path>", "svtext <text with \n>" and its opacity keys
//          v93 (M5d): flag 128, a meta strip: then "smeta <n>" and its n strips (the same lines, nested); flag 256, a
//          scene strip: then "sscene <camera>|<scene>" ("" each: the scene's camera, this scene)
//   schan <channel> <mute> <lock> <solo> <name>
//   outaudio <codec> <bitrate> <channels> <mixrate>   (only when not the defaults)
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imageout.h"
#include "io_common.h"
#include "scene.h"
#include "sequencer.h"


// "C:/a/b/s.wav" relative to the folder "C:/a/c": "//../b/s.wav" (Blender's form); absolute when nothing is common
// (another drive).
static void relative_path(const char* dir, const char* path, char* out, size_t cap) {
    char d[1024], p[1024];
    snprintf(d, sizeof d, "%s", dir ? dir : "");
    snprintf(p, sizeof p, "%s", path);
    for (char* c = d; *c; c++)
        if (*c == '\\') *c = '/';
    for (char* c = p; *c; c++)
        if (*c == '\\') *c = '/';
    size_t dl = strlen(d);
    while (dl > 1 && d[dl - 1] == '/') d[--dl] = '\0';
    // components: the common leading ones (case-insensitive, as Windows' paths)
    size_t i = 0, common_end = 0;
    int common = 0;
    for (;;) {
        bool dend = d[i] == '\0' || d[i] == '/', pend = p[i] == '\0' || p[i] == '/';
        if (dend && pend) {
            if (i > 0) {
                common++;
                common_end = i;
            }
            if (!d[i] || !p[i]) break;
            i++;
            continue;
        }
        if (!d[i] || !p[i] || dend != pend || (d[i] | 32) != (p[i] | 32)) break;
        i++;
    }
    if (!dl || common == 0 || !p[common_end]) {
        snprintf(out, cap, "%s", path);
        return;
    }
    int ups = 0; // components of dir after the common ones
    for (size_t k = common_end; d[k]; k++)
        if (d[k] == '/' && d[k + 1]) ups++;
    size_t n = (size_t)snprintf(out, cap, "//");
    for (int u = 0; u < ups && n + 3 < cap; u++) n += (size_t)snprintf(out + n, cap - n, "../");
    snprintf(out + n, cap - n, "%s", p + common_end + (p[common_end] == '/' ? 1 : 0));
}

static bool sline(FILE* f, char** line, size_t* cap) {
    size_t n = 0;
    int c;
    if (!*line) {
        *cap = 256;
        *line = malloc(*cap);
        if (!*line) return false;
    }
    while ((c = fgetc(f)) != EOF && c != '\n') {
        if (n + 1 >= *cap) {
            char* nl = realloc(*line, *cap * 2);
            if (!nl) return false;
            *line = nl;
            *cap *= 2;
        }
        (*line)[n++] = (char)c;
    }
    if (n && (*line)[n - 1] == '\r') n--;
    (*line)[n] = '\0';
    return c != EOF || n > 0;
}

static void tail_name(const char* line, int skip_fields, char* out, size_t cap) {
    const char* p = line;
    for (int k = 0; k < skip_fields && *p; k++) {
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
    }
    snprintf(out, cap, "%s", p);
}

static void clean(char* dst, size_t cap, const char* src) {
    snprintf(dst, cap, "%s", src);
    for (char* c = dst; *c; c++)
        if (*c == '\n' || *c == '\r') *c = ' ';
}

static void save_keys(FILE* f, const FCurve* c) {
    for (int k = 0; k < c->count; k++) {
        const BezKey* b = &c->keys[k];
        fprintf(f, "k %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d %d %d %.9g %.9g %.9g\n", b->frame, b->value, b->lx, b->ly, b->rx,
                b->ry, b->interp, b->easing, b->hl, b->hr, b->type, b->back, b->amplitude, b->period);
    }
}

static bool load_keys(FILE* f, char** line, size_t* cap, FCurve* c, int count) {
    for (int k = 0; k < count; k++) {
        BezKey b;
        memset(&b, 0, sizeof b);
        int interp = 0, easing = 0, hl = 0, hr = 0, type = 0;
        if (!sline(f, line, cap) ||
            sscanf(*line, "k %f %f %f %f %f %f %d %d %d %d %d %f %f %f", &b.frame, &b.value, &b.lx, &b.ly, &b.rx, &b.ry,
                   &interp, &easing, &hl, &hr, &type, &b.back, &b.amplitude, &b.period) != 14 ||
            interp < 0 || interp >= INTERP_COUNT || easing < 0 || easing >= EASE_COUNT || hl < 0 || hl >= HANDLE_COUNT ||
            hr < 0 || hr >= HANDLE_COUNT || type < 0 || type >= KEYTYPE_COUNT)
            return false;
        int i = fcurve_insert_ex(c, b.frame, b.value, interp, type);
        if (i < 0) return false;
        BezKey* d = &c->keys[i];
        d->lx = b.lx;
        d->ly = b.ly;
        d->rx = b.rx;
        d->ry = b.ry;
        d->easing = (uint8_t)easing;
        d->hl = (uint8_t)hl;
        d->hr = (uint8_t)hr;
        d->back = b.back;
        d->amplitude = b.amplitude;
        d->period = b.period;
    }
    return true;
}

// The picture fields of a visual strip by name (svis): a field added later reads as its default in older files.
enum { VF_F, VF_I, VF_B, VF_D };
typedef struct VisField {
    const char* key;
    int kind;
    size_t off;
} VisField;
#define VFF(k, m) { k, VF_F, offsetof(SeqVisual, m) }
#define VFI(k, m) { k, VF_I, offsetof(SeqVisual, m) }
#define VFB(k, m) { k, VF_B, offsetof(SeqVisual, m) }
static const VisField k_vis[] = {
    VFI("kind", media_kind), { "fps", VF_D, offsetof(SeqVisual, media_fps) }, VFI("first", media_first),
    VFI("blend", blend), VFF("opacity", opacity), VFF("ox", offset[0]), VFF("oy", offset[1]),
    VFF("sx", scale[0]), VFF("sy", scale[1]), VFF("rot", rotation), VFF("orx", origin[0]), VFF("ory", origin[1]),
    VFI("cl", crop[0]), VFI("cr", crop[1]), VFI("ct", crop[2]), VFI("cb", crop[3]), VFB("fx", flip_x),
    VFB("fy", flip_y), VFB("rev", reverse), VFF("sat", saturation), VFF("mul", multiply), VFF("r", color[0]),
    VFF("g", color[1]), VFF("b", color[2]), VFF("a", color[3]), VFF("size", font_size), VFF("lx", location[0]),
    VFF("ly", location[1]), VFI("ax", anchor_x), VFI("ay", anchor_y), VFF("wrap", wrap_width), VFB("shadow", shadow),
    VFB("box", box), VFF("shr", shadow_color[0]), VFF("shg", shadow_color[1]), VFF("shb", shadow_color[2]),
    VFF("sha", shadow_color[3]), VFF("bxr", box_color[0]), VFF("bxg", box_color[1]), VFF("bxb", box_color[2]),
    VFF("bxa", box_color[3]), VFF("margin", box_margin), VFI("in1", input1), VFI("in2", input2), VFF("fac", effect_fac),
    VFB("dfade", default_fade), VFI("wipe", wipe_type), VFF("wang", wipe_angle), VFF("wblur", wipe_blur),
    VFB("wout", wipe_out), VFI("mix", mix_blend), VFF("mixf", mix_factor), VFF("gth", glow_threshold),
    VFF("gcl", glow_clamp), VFF("gbo", glow_boost), VFF("gsz", glow_size), VFB("gonly", glow_only),
    VFF("bsx", blur_size[0]), VFF("bsy", blur_size[1]), VFF("speed", speed_factor), VFI("cam", multicam_source),
    VFI("scin", scene_input), { "morig", VF_D, offsetof(SeqVisual, meta_origin) }, // v93
};

static void save_visual(FILE* f, const SeqStrip* t, const char* dir) {
    const SeqVisual* v = &t->vis;
    fprintf(f, "svis %d %d %d %d", t->type, v->opacity_curve.count, v->path[0] ? 1 : 0, v->text[0] ? 1 : 0);
    for (size_t i = 0; i < sizeof k_vis / sizeof k_vis[0]; i++) {
        const char* p = (const char*)v + k_vis[i].off;
        switch (k_vis[i].kind) {
        case VF_F: fprintf(f, " %s=%.9g", k_vis[i].key, *(const float*)p); break;
        case VF_I: fprintf(f, " %s=%d", k_vis[i].key, *(const int*)p); break;
        case VF_B: fprintf(f, " %s=%d", k_vis[i].key, *(const bool*)p ? 1 : 0); break;
        default: fprintf(f, " %s=%.17g", k_vis[i].key, *(const double*)p); break;
        }
    }
    fputc('\n', f);
    if (v->path[0]) {
        char rel[1100];
        relative_path(dir, v->path, rel, sizeof rel);
        fprintf(f, "svpath %s\n", rel);
    }
    if (v->text[0]) { // one line: newlines and backslashes escaped
        fputs("svtext ", f);
        for (const char* c = v->text; *c; c++) {
            if (*c == '\n') fputs("\\n", f);
            else if (*c == '\\') fputs("\\\\", f);
            else if (*c != '\r') fputc(*c, f);
        }
        fputc('\n', f);
    }
    save_keys(f, &v->opacity_curve);
}

static bool load_visual(FILE* f, char** line, size_t* cap, SeqStrip* t, const char* dir) {
    int type = 0, nkeys = 0, has_path = 0, has_text = 0, used = 0;
    if (!sline(f, line, cap) || sscanf(*line, "svis %d %d %d %d%n", &type, &nkeys, &has_path, &has_text, &used) != 4 ||
        !seq_type_is_visual(type) || nkeys < 0 || nkeys > 1000000)
        return false;
    t->type = type;
    seq_visual_default(&t->vis, type);
    SeqVisual* v = &t->vis;
    for (const char* p = *line + used; *p;) {
        while (*p == ' ') p++;
        const char* eq = strchr(p, '=');
        if (!eq) break;
        const char* end = strchr(eq, ' ');
        size_t kl = (size_t)(eq - p);
        for (size_t i = 0; i < sizeof k_vis / sizeof k_vis[0]; i++) {
            if (strlen(k_vis[i].key) != kl || strncmp(k_vis[i].key, p, kl) != 0) continue;
            char* dst = (char*)v + k_vis[i].off;
            double x = atof(eq + 1);
            if (k_vis[i].kind == VF_F) *(float*)dst = (float)x;
            else if (k_vis[i].kind == VF_I) *(int*)dst = atoi(eq + 1);
            else if (k_vis[i].kind == VF_B) *(bool*)dst = atoi(eq + 1) != 0;
            else *(double*)dst = x;
        }
        p = end ? end : eq + strlen(eq);
    }
    if (v->blend < 0 || v->blend >= SEQ_BLEND_COUNT) v->blend = SEQ_BLEND_ALPHA_OVER;
    if (v->mix_blend < 0 || v->mix_blend >= SEQ_BLEND_COUNT) v->mix_blend = SEQ_BLEND_OVERLAY;
    if (v->wipe_type < 0 || v->wipe_type >= SEQ_WIPE_COUNT) v->wipe_type = SEQ_WIPE_SINGLE;
    for (int c = 0; c < 4; c++) v->crop[c] = v->crop[c] < 0 ? 0 : v->crop[c];
    if (has_path) {
        char stored[SEQ_PATH_LEN];
        if (!sline(f, line, cap) || strncmp(*line, "svpath", 6) != 0) return false;
        tail_name(*line, 1, stored, sizeof stored);
        io_resolve_path(dir, stored, v->path, sizeof v->path);
    }
    if (has_text) {
        if (!sline(f, line, cap) || strncmp(*line, "svtext ", 7) != 0) return false;
        size_t n = 0;
        for (const char* c = *line + 7; *c && n + 1 < sizeof v->text; c++) {
            if (c[0] == '\\' && c[1] == 'n') v->text[n++] = '\n', c++;
            else if (c[0] == '\\' && c[1] == '\\') v->text[n++] = '\\', c++;
            else v->text[n++] = *c;
        }
        v->text[n] = '\0';
    }
    return load_keys(f, line, cap, &v->opacity_curve, nkeys);
}

// A strip list: its strips' lines, a meta's strips nested after it (v93)
static void save_strips(FILE* f, const Sequencer* q, const char* dir, int depth) {
    char name[SEQ_NAME_LEN];
    for (int i = 0; i < q->strip_count; i++) {
        const SeqStrip* t = &q->strips[i];
        bool meta = t->type == SEQ_TYPE_META && t->meta && depth < 16;
        int flags = (t->select ? 1 : 0) | (t->select_left ? 2 : 0) | (t->select_right ? 4 : 0) | (t->mute ? 8 : 0) |
                    (t->lock ? 16 : 0) | (t->len_pending ? 32 : 0) | (seq_type_is_visual(t->type) ? 64 : 0) |
                    (meta ? 128 : 0) | (t->type == SEQ_TYPE_SCENE ? 256 : 0);
        clean(name, sizeof name, t->name);
        fprintf(f, "sstrip %d %d %.17g %.17g %.17g %.17g %.17g %.9g %.9g %.9g %.9g %.9g %d %d %d %s\n", t->sound, t->channel,
                t->start, t->len, t->content_start, t->offs_start, t->offs_end, t->sound_offset, t->volume, t->pan,
                t->fade_in, t->fade_out, flags, t->volume_curve.count, t->pan_curve.count, name);
        save_keys(f, &t->volume_curve);
        save_keys(f, &t->pan_curve);
        if (seq_type_is_visual(t->type)) save_visual(f, t, dir); // v88
        if (t->type == SEQ_TYPE_SCENE) {
            char cam[SEQ_NAME_LEN], sc[SEQ_NAME_LEN];
            clean(cam, sizeof cam, t->vis.camera);
            clean(sc, sizeof sc, t->vis.scene);
            for (char* c = cam; *c; c++)
                if (*c == '|') *c = '_';
            fprintf(f, "sscene %s|%s\n", cam, sc);
        }
        if (meta) {
            fprintf(f, "smeta %d\n", t->meta->strip_count);
            save_strips(f, t->meta, dir, depth + 1);
        }
    }
}

void seq_save_tlend(FILE* f, const Scene* s, const char* path) {
    const Sequencer* q = s->seq;
    OutputSettings def;
    output_settings_default(&def);
    const OutputSettings* o = &s->render.out;
    if ((q && (q->strip_count || q->sound_count || q->mute || q->volume != 1.0f || !q->scrub || q->sync != SEQ_SYNC_AUDIO ||
               !q->timeline_waveform)) ||
        !s->use_sequencer) {
        Sequencer empty;
        if (!q) {
            seq_init(&empty);
            q = &empty;
        }
        int nch = 0;
        for (int c = 1; c <= SEQ_MAX_CHANNELS; c++) {
            const SeqChannel* ch = &q->channels[c];
            nch += ch->mute || ch->lock || ch->solo || ch->name[0];
        }
        fprintf(f, "sequencer %.9g %d %d %d %d %d %d %d %d %d\n", q->volume, q->mute ? 1 : 0, q->scrub ? 1 : 0, q->sync,
                q->timeline_waveform ? 1 : 0, q->sound_count, q->strip_count, nch, q->active, s->use_sequencer ? 1 : 0);
        char dir[1024], rel[1100], name[SEQ_NAME_LEN];
        io_dirname(path, dir, sizeof dir);
        for (int i = 0; i < q->sound_count; i++) {
            clean(name, sizeof name, q->sounds[i].name);
            fprintf(f, "ssound %s\n", name);
            relative_path(dir, q->sounds[i].path, rel, sizeof rel);
            fprintf(f, "spath %s\n", rel);
        }
        save_strips(f, q, dir, 0);
        for (int c = 1; c <= SEQ_MAX_CHANNELS; c++) {
            const SeqChannel* ch = &q->channels[c];
            if (!(ch->mute || ch->lock || ch->solo || ch->name[0])) continue;
            char cn[32];
            clean(cn, sizeof cn, ch->name);
            fprintf(f, "schan %d %d %d %d %s\n", c, ch->mute ? 1 : 0, ch->lock ? 1 : 0, ch->solo ? 1 : 0, cn);
        }
    }
    if (o->audio_codec != def.audio_codec || o->audio_bitrate != def.audio_bitrate || o->audio_channels != def.audio_channels ||
        o->audio_mixrate != def.audio_mixrate)
        fprintf(f, "outaudio %d %d %d %d\n", o->audio_codec, o->audio_bitrate, o->audio_channels, o->audio_mixrate);
}

static bool load_strips(FILE* f, char** line, size_t* cap, Sequencer* q, const Sequencer* root, int nt, const char* dir,
                        int depth) {
    for (int i = 0; i < nt; i++) {
        if (!sline(f, line, cap)) return false;
        int sound = 0, channel = 1, flags = 0, nv = 0, np = 0;
        double start, len, cs, os, oe;
        float so, vol, pan, fi, fo;
        if (sscanf(*line, "sstrip %d %d %lf %lf %lf %lf %lf %f %f %f %f %f %d %d %d", &sound, &channel, &start, &len, &cs, &os, &oe,
                   &so, &vol, &pan, &fi, &fo, &flags, &nv, &np) != 15 ||
            ((flags & 64) ? sound != -1 : (sound < 0 || sound >= root->sound_count)) || channel < 1 ||
            channel > SEQ_MAX_CHANNELS || nv < 0 || np < 0 || nv > 1000000 || np > 1000000 || !(len > 0.0))
            return false;
        char name[SEQ_NAME_LEN];
        tail_name(*line, 16, name, sizeof name);
        if (q->strip_count == q->strip_cap) {
            int ncap = q->strip_cap ? q->strip_cap * 2 : 16;
            SeqStrip* nsp = realloc(q->strips, (size_t)ncap * sizeof *nsp);
            if (!nsp) return false;
            q->strips = nsp;
            q->strip_cap = ncap;
        }
        SeqStrip* t = &q->strips[q->strip_count++];
        memset(t, 0, sizeof *t);
        snprintf(t->name, sizeof t->name, "%s", name);
        t->sound = sound;
        t->channel = channel;
        t->start = start;
        t->len = len;
        t->content_start = cs;
        t->offs_start = os;
        t->offs_end = oe;
        t->sound_offset = so;
        t->volume = vol;
        t->pan = pan;
        t->fade_in = fi;
        t->fade_out = fo;
        t->select = flags & 1;
        t->select_left = (flags & 2) != 0;
        t->select_right = (flags & 4) != 0;
        t->mute = (flags & 8) != 0;
        t->lock = (flags & 16) != 0;
        t->len_pending = (flags & 32) != 0;
        fcurve_init(&t->volume_curve, "", CH_PROP, "volume");
        fcurve_init(&t->pan_curve, "", CH_PROP, "pan");
        if (!load_keys(f, line, cap, &t->volume_curve, nv) || !load_keys(f, line, cap, &t->pan_curve, np)) return false;
        t->vis.input1 = t->vis.input2 = -1;
        if ((flags & 64) && !load_visual(f, line, cap, t, dir)) return false; // v88: a picture strip
        if (flags & 256) { // v93: a scene strip's camera and scene
            if (!sline(f, line, cap) || strncmp(*line, "sscene ", 7) != 0) return false;
            const char* bar = strchr(*line + 7, '|');
            if (!bar) return false;
            snprintf(t->vis.camera, sizeof t->vis.camera, "%.*s", (int)(bar - (*line + 7)), *line + 7);
            snprintf(t->vis.scene, sizeof t->vis.scene, "%s", bar + 1);
            for (char* c = t->vis.scene; *c; c++)
                if (*c == '\n' || *c == '\r') *c = '\0';
        }
        if (flags & 128) { // v93: a meta strip's strips
            int nm = 0;
            if (depth >= 16 || !sline(f, line, cap) || sscanf(*line, "smeta %d", &nm) != 1 || nm < 0 || nm > 10000000) return false;
            Sequencer* m = malloc(sizeof *m);
            if (!m) return false;
            seq_init(m);
            t->meta = m; // owned from here: freed with the strip if the rest fails
            if (!load_strips(f, line, cap, m, root, nm, dir, depth + 1)) return false;
            for (int k = 0; k < m->strip_count; k++) { // inputs that point nowhere (a damaged file)
                SeqVisual* v = &m->strips[k].vis;
                if (v->input1 >= m->strip_count || v->input1 == k) v->input1 = -1;
                if (v->input2 >= m->strip_count || v->input2 == k) v->input2 = -1;
            }
        }
    }
    return true;
}


bool seq_load_tlend(FILE* f, char** line, size_t* cap, Scene* s, const char* path) {
    float volume = 1.0f;
    int mute = 0, scrub = 1, sync = 0, wave = 1, ns = 0, nt = 0, nch = 0, active = -1, use_seq = 1; // use_seq: v88
    if (sscanf(*line, "sequencer %f %d %d %d %d %d %d %d %d %d", &volume, &mute, &scrub, &sync, &wave, &ns, &nt, &nch, &active,
               &use_seq) < 9 ||
        ns < 0 || nt < 0 || nch < 0 || ns > 1000000 || nt > 10000000 || nch > SEQ_MAX_CHANNELS)
        return false;
    Sequencer* q = scene_sequencer(s);
    if (!q) return false;
    q->volume = volume;
    q->mute = mute != 0;
    q->scrub = scrub != 0;
    q->sync = sync >= 0 && sync < SEQ_SYNC_COUNT ? sync : SEQ_SYNC_AUDIO;
    q->timeline_waveform = wave != 0;
    s->use_sequencer = use_seq != 0;
    char dir[1024];
    io_dirname(path, dir, sizeof dir);
    for (int i = 0; i < ns; i++) {
        char name[SEQ_NAME_LEN], stored[SEQ_PATH_LEN], abs[SEQ_PATH_LEN];
        if (!sline(f, line, cap) || strncmp(*line, "ssound", 6) != 0) return false;
        tail_name(*line, 1, name, sizeof name);
        if (!sline(f, line, cap) || strncmp(*line, "spath", 5) != 0) return false;
        tail_name(*line, 1, stored, sizeof stored);
        io_resolve_path(dir, stored, abs, sizeof abs);
        int k = seq_sound_add(q, abs);
        if (k != i) return false; // the same path twice
        snprintf(q->sounds[k].name, sizeof q->sounds[k].name, "%s", name);
    }
    if (!load_strips(f, line, cap, q, q, nt, dir, 0)) return false;
    for (int i = 0; i < nch; i++) {
        int c = 0, m = 0, l = 0, so = 0;
        if (!sline(f, line, cap) || sscanf(*line, "schan %d %d %d %d", &c, &m, &l, &so) != 4 || c < 1 || c > SEQ_MAX_CHANNELS)
            return false;
        SeqChannel* ch = &q->channels[c];
        ch->mute = m != 0;
        ch->lock = l != 0;
        ch->solo = so != 0;
        tail_name(*line, 5, ch->name, sizeof ch->name);
    }
    for (int i = 0; i < q->strip_count; i++) { // inputs that point nowhere (a damaged file)
        SeqVisual* v = &q->strips[i].vis;
        if (v->input1 >= q->strip_count || v->input1 == i) v->input1 = -1;
        if (v->input2 >= q->strip_count || v->input2 == i) v->input2 = -1;
    }
    q->active = active >= 0 && active < q->strip_count ? active : -1;
    seq_touch(q);
    return true;
}

void seq_parse_output_audio(const char* line, OutputSettings* o) {
    int codec, br, ch, rate;
    if (sscanf(line, "outaudio %d %d %d %d", &codec, &br, &ch, &rate) != 4) return;
    o->audio_codec = codec >= 0 && codec < 16 ? codec : o->audio_codec;
    o->audio_bitrate = br > 0 && br <= 2048 ? br : o->audio_bitrate;
    o->audio_channels = ch == 1 ? 1 : 2;
    o->audio_mixrate = rate >= 8000 && rate <= 384000 ? rate : o->audio_mixrate;
}

void seq_relative_path(const char* dir, const char* path, char* out, size_t cap) { relative_path(dir, path, out, cap); }
