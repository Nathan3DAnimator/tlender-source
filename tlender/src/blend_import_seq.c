// The sequencer of a .blend (Blender's Editing and its Sequence list, the bSound datablocks, the timeline channels and
// the scene's audio settings) into the import scene's Sequencer: the sound strips with their times, trims, hard cuts
// (anim_startofs / anim_endofs), volume, pan, sound offset, mute, lock and selection, and the animation of their volume
// and pan from the scene's action (sequence_editor.sequences_all["name"].volume, strips_all[...] in 5.x); the picture
// strips (0.13: movies, images, image sequences, colors, text, adjustment layers and the effects, with their transform,
// crop, blend, color settings and inputs: read_visual), meta strips with their picture strips inside (their sounds come
// out to the top level, where they play) and scene strips (M5d). Clip and mask strips are counted and left out.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blend_import_internal.h"
#include "sequencer.h"
#include "video_in.h"
#include "shots.h"

// DNA values (DNA_sequence_types.h, DNA_scene_types.h; checked against Blender 4.0-5.1's own files: tests/data/audio)
#define DNA_SEQ_SELECT 1
#define DNA_SEQ_LEFTSEL 2
#define DNA_SEQ_RIGHTSEL 4
#define DNA_SEQ_MUTE (1 << 5)
#define DNA_SEQ_LOCK (1 << 14)
#define DNA_SEQ_TYPE_SOUND 4
#define DNA_CHANNEL_LOCK 1
#define DNA_CHANNEL_MUTE 2
#define DNA_AUDIO_MUTE 1
#define DNA_AUDIO_SYNC 2
#define DNA_AUDIO_SCRUB 4
#define DNA_SCE_FRAME_DROP 8

static void strip_name(BlendRef seq, char* out, size_t cap) {
    char raw[80];
    blend_str(seq, "name", raw, sizeof raw);
    snprintf(out, cap, "%s", raw[0] && raw[1] ? raw + 2 : raw); // "SQVoice" -> "Voice"
}

typedef struct SeqCtx {
    Ctx* c;
    Sequencer* q;        // where the picture strips go (the top level, or a meta's)
    Sequencer* root;     // the scene's: the sounds and the sound strips (a meta's too)
    struct SeqCtx* top;  // the top level's context (its refs: the sound strips' Sequences)
    PtrMap* sound_map;   // bSound -> index in root->sounds
    BlendRef* refs;      // the Sequence of each strip of q
    int cap;
} SeqCtx;

// Room for one more strip (and its Sequence)
static SeqStrip* push_strip(SeqCtx* x, BlendRef seq) {
    Sequencer* q = x->q;
    if (q->strip_count == q->strip_cap || q->strip_count >= x->cap) {
        int nc = q->strip_cap > x->cap ? q->strip_cap * 2 : (x->cap ? x->cap * 2 : 16);
        SeqStrip* ns = realloc(q->strips, (size_t)nc * sizeof *ns);
        if (ns) q->strips = ns, q->strip_cap = nc;
        BlendRef* nr = realloc(x->refs, (size_t)nc * sizeof *nr);
        if (nr) x->refs = nr, x->cap = nc;
        if (!ns || !nr) return NULL;
    }
    SeqStrip* t = &q->strips[q->strip_count];
    memset(t, 0, sizeof *t);
    x->refs[q->strip_count] = seq;
    q->strip_count++;
    return t;
}

// Blender's strip types (Sequence.type) and blend modes (blend_mode: the effect types, then the color blends) to ours
static int visual_type(int dna) {
    switch (dna) {
    case 0: return SEQ_TYPE_IMAGE;
    case 1: return SEQ_TYPE_META;
    case 2: return SEQ_TYPE_SCENE;
    case 3: return SEQ_TYPE_MOVIE;
    case 8: return SEQ_TYPE_CROSS;
    case 9: return SEQ_TYPE_ADD;
    case 10: return SEQ_TYPE_SUBTRACT;
    case 11: return SEQ_TYPE_ALPHA_OVER;
    case 12: return SEQ_TYPE_ALPHA_UNDER;
    case 13: return SEQ_TYPE_GAMMA_CROSS;
    case 14: return SEQ_TYPE_MULTIPLY;
    case 25: return SEQ_TYPE_WIPE;
    case 26: return SEQ_TYPE_GLOW;
    case 28: return SEQ_TYPE_COLOR;
    case 29: return SEQ_TYPE_SPEED;
    case 30: return SEQ_TYPE_MULTICAM;
    case 31: return SEQ_TYPE_ADJUSTMENT;
    case 40: return SEQ_TYPE_BLUR;
    case 41: return SEQ_TYPE_TEXT;
    case 42: return SEQ_TYPE_COLOR_MIX;
    default: return -1; // scenes, clips, masks, Transform (2.7x)
    }
}

static int blend_mode(int dna) {
    switch (dna) {
    case 0: return SEQ_BLEND_REPLACE;
    case 8: return SEQ_BLEND_CROSS;
    case 9: return SEQ_BLEND_ADD;
    case 10: return SEQ_BLEND_SUBTRACT;
    case 11: return SEQ_BLEND_ALPHA_OVER;
    case 12: return SEQ_BLEND_ALPHA_UNDER;
    case 13: return SEQ_BLEND_GAMMA_CROSS;
    case 14: return SEQ_BLEND_MULTIPLY;
    case 43: return SEQ_BLEND_SCREEN; // the values of Blender 5.3's enum (bl_rna enum_items)
    case 44: return SEQ_BLEND_LIGHTEN;
    case 45: return SEQ_BLEND_DODGE;
    case 46: return SEQ_BLEND_DARKEN;
    case 47: return SEQ_BLEND_BURN;
    case 48: return SEQ_BLEND_LINEAR_BURN;
    case 49: return SEQ_BLEND_OVERLAY;
    case 50: return SEQ_BLEND_HARD_LIGHT;
    case 51: return SEQ_BLEND_SOFT_LIGHT;
    case 52: return SEQ_BLEND_PIN_LIGHT;
    case 53: return SEQ_BLEND_LINEAR_LIGHT;
    case 54: return SEQ_BLEND_VIVID_LIGHT;
    case 55: return SEQ_BLEND_HUE;
    case 56: return SEQ_BLEND_SATURATION;
    case 57: return SEQ_BLEND_VALUE;
    case 58: return SEQ_BLEND_COLOR;
    case 59: return SEQ_BLEND_DIFFERENCE;
    case 60: return SEQ_BLEND_EXCLUSION;
    default: return SEQ_BLEND_ALPHA_OVER;
    }
}

#define DNA_SEQ_REVERSE (1 << 7)
#define DNA_SEQ_FLIPX (1 << 11)
#define DNA_SEQ_FLIPY (1 << 12)
#define DNA_SEQ_DEFAULT_FADE (1 << 22) // Blender 5.x (measured: every effect strip of tools/vse_ref.py has it)
#define DNA_SEQ_SCENE_STRIPS (1 << 30) // a scene strip's input: the scene's sequencer (measured, Blender 5.3)
#define DNA_TEXT_SHADOW 1
#define DNA_TEXT_BOX 4

// A picture strip (Blender 4.x / 5.x DNA, measured on tests/data/vse/vse_project.blend): its file, transform, crop,
// blend, color settings and its type's vars (the effects' inputs are resolved after every strip is read)
static void read_visual(SeqCtx* x, BlendRef seq, int type, SeqStrip* t) {
    Ctx* c = x->c;
    t->type = type;
    t->sound = -1;
    seq_visual_default(&t->vis, type);
    SeqVisual* v = &t->vis;
    int flag = blend_int(seq, "flag", 0);
    v->blend = blend_mode(blend_int(seq, "blend_mode", 11));
    v->opacity = blend_float(seq, "blend_opacity", 100.0f) / 100.0f;
    v->saturation = blend_float(seq, "sat", 1.0f);
    v->multiply = blend_float(seq, "mul", 1.0f);
    v->flip_x = (flag & DNA_SEQ_FLIPX) != 0;
    v->flip_y = (flag & DNA_SEQ_FLIPY) != 0;
    v->reverse = (flag & DNA_SEQ_REVERSE) != 0;
    v->default_fade = (flag & DNA_SEQ_DEFAULT_FADE) != 0;
    v->effect_fac = blend_float(seq, "effect_fader", 1.0f);
    v->multicam_source = blend_int(seq, "multicam_source", 1);
    BlendRef data = blend_deref(seq, blend_has(seq, "strip") ? "strip" : "data");
    if (blend_ok(data)) {
        BlendRef xf = blend_deref(data, "transform");
        if (blend_ok(xf)) {
            v->offset[0] = blend_float(xf, "xofs", 0.0f);
            v->offset[1] = blend_float(xf, "yofs", 0.0f);
            v->scale[0] = blend_float(xf, "scale_x", 1.0f);
            v->scale[1] = blend_float(xf, "scale_y", 1.0f);
            v->rotation = blend_float(xf, "rotation", 0.0f) * 57.29577951f;
            float o[2] = { 0.5f, 0.5f };
            blend_floats(xf, "origin", o, 2);
            v->origin[0] = o[0], v->origin[1] = o[1];
        }
        BlendRef cr = blend_deref(data, "crop");
        if (blend_ok(cr)) {
            v->crop[0] = blend_int(cr, "left", 0);
            v->crop[1] = blend_int(cr, "right", 0);
            v->crop[2] = blend_int(cr, "top", 0);
            v->crop[3] = blend_int(cr, "bottom", 0);
        }
        if (type == SEQ_TYPE_MOVIE || type == SEQ_TYPE_IMAGE) { // the folder + the first element's file name
            char dir[800], name[260], stored[1100];
            blend_str(data, "dir", dir, sizeof dir);
            BlendRef el = blend_deref(data, "stripdata");
            name[0] = '\0';
            if (blend_ok(el)) blend_str(el, "name", name, sizeof name);
            snprintf(stored, sizeof stored, "%s%s", dir, name);
            bi_abs_path(c, stored, v->path, sizeof v->path);
            int n = blend_int(data, "stripdata_num", 1);
            if (type == SEQ_TYPE_MOVIE) {
                v->media_kind = VIDEO_MOVIE;
                v->media_first = 1;
                float rate = blend_float(seq, "media_playback_rate", 0.0f);
                v->media_fps = rate > 0.0f ? rate : 0.0;
            } else if (n > 1) { // an image sequence: its files' numbers
                char head[1024], tail[64];
                int number = 1, digits = 0;
                v->media_kind = VIDEO_SEQUENCE;
                v->media_first = video_sequence_split(v->path, head, sizeof head, tail, sizeof tail, &number, &digits) ? number : 1;
            }
        }
    }
    if (type == SEQ_TYPE_SCENE) { // the scene (this one: ""), its camera, the input
        BlendRef sc = blend_deref(seq, "scene");
        if (blend_ok(sc) && sc.p != c->scene.p) bi_id_name(sc, v->scene, sizeof v->scene);
        BlendRef cam = blend_deref(seq, "scene_camera");
        if (blend_ok(cam)) bi_id_name(cam, v->camera, sizeof v->camera);
        v->scene_input = (flag & DNA_SEQ_SCENE_STRIPS) ? 1 : 0;
    }
    BlendRef ev = blend_deref(seq, "effectdata");
    if (blend_ok(ev)) {
        switch (type) {
        case SEQ_TYPE_COLOR: blend_floats(ev, "col", v->color, 3); break;
        case SEQ_TYPE_TEXT: {
            size_t avail = 0;
            const uint8_t* tp = blend_has(ev, "text_ptr") ? blend_ptr_data(ev, "text_ptr", &avail) : NULL;
            if (tp && avail) {
                size_t n = strnlen((const char*)tp, avail < sizeof v->text - 1 ? avail : sizeof v->text - 1);
                memcpy(v->text, tp, n);
                v->text[n] = '\0';
            } else {
                blend_str(ev, "text", v->text, sizeof v->text);
            }
            v->font_size = blend_float(ev, "text_size", 60.0f);
            blend_floats(ev, "color", v->color, 4);
            blend_floats(ev, "shadow_color", v->shadow_color, 4);
            blend_floats(ev, "box_color", v->box_color, 4);
            blend_floats(ev, "loc", v->location, 2);
            v->wrap_width = blend_float(ev, "wrap_width", 0.0f);
            v->box_margin = blend_float(ev, "box_margin", 0.01f);
            int tf = blend_int(ev, "flag", 0);
            v->shadow = (tf & DNA_TEXT_SHADOW) != 0;
            v->box = (tf & DNA_TEXT_BOX) != 0;
            v->anchor_x = blend_has(ev, "anchor_x") ? blend_int(ev, "anchor_x", 1) : blend_int(ev, "align", 1);
            v->anchor_y = blend_has(ev, "anchor_y") ? blend_int(ev, "anchor_y", 1) : blend_int(ev, "align_y", 1);
            break;
        }
        case SEQ_TYPE_WIPE: {
            int wt = blend_int(ev, "wipetype", 0); // Single, Double, Iris, Clock: ours
            v->wipe_type = wt >= 0 && wt < SEQ_WIPE_COUNT ? wt : SEQ_WIPE_SINGLE;
            v->wipe_angle = blend_float(ev, "angle", 0.0f) * 57.29577951f;
            v->wipe_blur = blend_float(ev, "edgeWidth", 0.0f);
            v->wipe_out = blend_int(ev, "forward", 1) == 0;
            break;
        }
        case SEQ_TYPE_GLOW:
            v->glow_threshold = blend_float(ev, "fMini", 0.5f);
            v->glow_clamp = blend_float(ev, "fClamp", 1.0f);
            v->glow_boost = blend_float(ev, "fBoost", 0.5f);
            v->glow_size = blend_float(ev, "dDist", 3.0f);
            v->glow_only = blend_int(ev, "bNoComp", 0) != 0;
            break;
        case SEQ_TYPE_BLUR:
            v->blur_size[0] = blend_float(ev, "size_x", 9.0f);
            v->blur_size[1] = blend_float(ev, "size_y", 9.0f);
            break;
        case SEQ_TYPE_SPEED: v->speed_factor = blend_float(ev, "speed_fader", 1.0f); break;
        case SEQ_TYPE_COLOR_MIX:
            v->mix_blend = blend_mode(blend_int(ev, "blend_effect", 49));
            v->mix_factor = blend_float(ev, "factor", 1.0f);
            break;
        default: break;
        }
    }
    c->imp->picture_strips++;
}

static void resolve_inputs(Sequencer* q, BlendRef* refs, BlendRef ed);

static void read_strips(SeqCtx* x, BlendRef first, int depth) {
    Ctx* c = x->c;
    for (BlendRef seq = first; blend_ok(seq); seq = blend_list_next(seq)) {
        int type = blend_int(seq, "type", 0);
        int vt = type != DNA_SEQ_TYPE_SOUND ? visual_type(type) : -1;
        if (vt >= 0) { // a picture strip
            SeqStrip* t = push_strip(x, seq);
            if (!t) return;
            strip_name(seq, t->name, sizeof t->name);
            int ch = blend_int(seq, "machine", 1);
            t->channel = ch < 1 ? 1 : ch > SEQ_MAX_CHANNELS ? SEQ_MAX_CHANNELS : ch;
            t->start = blend_float(seq, "start", 1.0f);
            t->len = blend_int(seq, "len", 1);
            if (t->len < 1.0) t->len = 1.0;
            t->content_start = blend_int(seq, "anim_startofs", 0);
            // the visible range: Blender's single-frame content (colors, text, still images: len 1) reaches its length
            // through negative offsets (the frame held); ours is a content as long as the strip
            double so = blend_float(seq, "startofs", 0.0f), eo = blend_float(seq, "endofs", 0.0f);
            double left = t->start + so, right = t->start + t->len - eo;
            if (so < 0.0 || eo < 0.0) {
                t->start = left;
                t->len = fmax(right - left, 1.0);
                so = eo = 0.0;
            }
            t->offs_start = so;
            t->offs_end = eo;
            if (t->offs_start + t->offs_end > t->len - 1.0) t->offs_end = 0.0;
            int flag = blend_int(seq, "flag", 0);
            t->select = (flag & DNA_SEQ_SELECT) != 0;
            t->select_left = (flag & DNA_SEQ_LEFTSEL) != 0;
            t->select_right = (flag & DNA_SEQ_RIGHTSEL) != 0;
            t->mute = (flag & DNA_SEQ_MUTE) != 0;
            t->lock = (flag & DNA_SEQ_LOCK) != 0;
            t->volume = 1.0f;
            fcurve_init(&t->volume_curve, "", CH_PROP, "volume");
            fcurve_init(&t->pan_curve, "", CH_PROP, "pan");
            read_visual(x, seq, vt, t);
            if (vt == SEQ_TYPE_META) { // its strips (pictures inside, sounds at the top level), at their own frames
                int mi = (int)(t - x->q->strips);
                Sequencer* m = malloc(sizeof *m);
                if (!m) continue;
                seq_init(m);
                x->q->strips[mi].meta = m;
                x->q->strips[mi].vis.meta_origin = x->q->strips[mi].start; // Blender's strips inside are at their frames
                if (depth < 8) {
                    SeqCtx sub = { c, m, x->root, x->top ? x->top : x, x->sound_map, NULL, 0 };
                    read_strips(&sub, blend_list_first(seq, "seqbase"), depth + 1);
                    resolve_inputs(m, sub.refs, seq);
                    seq_effects_update(m);
                    free(sub.refs);
                }
            }
            continue;
        }
        if (type != DNA_SEQ_TYPE_SOUND) {
            c->imp->other_strips++;
            continue;
        }
        BlendRef snd = blend_deref(seq, "sound");
        if (!blend_ok(snd)) continue;
        Sequencer* q = x->root;
        SeqCtx* top = x->top ? x->top : x; // a meta's sound strip plays from the top level
        int si = ptrmap_get(x->sound_map, snd.p);
        if (si < 0) {
            char stored[1024], abs[1100];
            blend_str(snd, "name", stored, sizeof stored); // bSound.name is its file path
            bi_abs_path(c, stored, abs, sizeof abs);
            si = seq_sound_add(q, abs);
            if (si < 0) continue;
            char idn[SEQ_NAME_LEN];
            bi_id_name(snd, idn, sizeof idn);
            if (idn[0]) snprintf(q->sounds[si].name, sizeof q->sounds[si].name, "%s", idn);
            if (blend_ptr(snd, "packedfile", 0)) bi_note_type(c->imp->ignored_types, sizeof c->imp->ignored_types, "Packed sound");
            ptrmap_set(x->sound_map, snd.p, si);
        }
        SeqStrip* t = push_strip(top, seq);
        if (!t) return;
        t->vis.input1 = t->vis.input2 = -1;
        strip_name(seq, t->name, sizeof t->name);
        t->sound = si;
        int ch = blend_int(seq, "machine", 1);
        t->channel = ch < 1 ? 1 : ch > SEQ_MAX_CHANNELS ? SEQ_MAX_CHANNELS : ch;
        t->start = blend_float(seq, "start", 1.0f);
        t->len = blend_int(seq, "len", 1);
        if (t->len < 1.0) t->len = 1.0;
        t->content_start = blend_int(seq, "anim_startofs", 0); // hard cuts (anim_endofs is already out of len)
        t->offs_start = blend_float(seq, "startofs", 0.0f);
        t->offs_end = blend_float(seq, "endofs", 0.0f);
        if (t->offs_start < 0.0) t->offs_start = 0.0;
        if (t->offs_end < 0.0) t->offs_end = 0.0;
        if (t->offs_start + t->offs_end > t->len - 1.0) t->offs_end = 0.0;
        t->volume = blend_float(seq, "volume", 1.0f);
        t->pan = blend_float(seq, "pan", 0.0f);
        t->sound_offset = blend_has(seq, "sound_offset") ? blend_float(seq, "sound_offset", 0.0f) : 0.0f;
        int flag = blend_int(seq, "flag", 0);
        t->select = (flag & DNA_SEQ_SELECT) != 0;
        t->select_left = (flag & DNA_SEQ_LEFTSEL) != 0;
        t->select_right = (flag & DNA_SEQ_RIGHTSEL) != 0;
        t->mute = (flag & DNA_SEQ_MUTE) != 0;
        t->lock = (flag & DNA_SEQ_LOCK) != 0;
        fcurve_init(&t->volume_curve, "", CH_PROP, "volume");
        fcurve_init(&t->pan_curve, "", CH_PROP, "pan");
        c->imp->sound_strips++;
    }
}

// sequence_editor.sequences_all["Voice"].volume -> the strip and the property
static bool strip_path(const char* path, char* name, size_t cap, char* prop, size_t pcap) {
    const char* p = strstr(path, "sequences_all[\"");
    size_t skip = 15;
    if (!p) {
        p = strstr(path, "strips_all[\"");
        skip = 12;
    }
    if (!p) return false;
    p += skip;
    const char* e = strstr(p, "\"]");
    if (!e || (size_t)(e - p) >= cap || e[2] != '.') return false;
    memcpy(name, p, (size_t)(e - p));
    name[e - p] = '\0';
    snprintf(prop, pcap, "%s", e + 3);
    return true;
}

// The effects' inputs of a strip list (seq1, seq2: Sequence pointers; input1 / input2 in newer files), among its own
// strips (a meta's effects take strips of the same meta)
static void resolve_inputs(Sequencer* q, BlendRef* refs, BlendRef ed) {
    for (int i = 0; refs && i < q->strip_count; i++) {
        if (!seq_type_is_effect(q->strips[i].type) || !blend_ok(refs[i])) continue;
        for (int k = 0; k < 2; k++) {
            const char* m = k ? (blend_has(refs[i], "seq2") ? "seq2" : "input2") : (blend_has(refs[i], "seq1") ? "seq1" : "input1");
            uint64_t p = blend_ptr(refs[i], m, 0);
            const uint8_t* d = p ? blend_addr_data_in(ed, p, NULL) : NULL;
            int found = -1;
            for (int j = 0; d && j < q->strip_count && found < 0; j++)
                if (blend_ok(refs[j]) && refs[j].p == d && j != i) found = j;
            if (k) q->strips[i].vis.input2 = found;
            else q->strips[i].vis.input1 = found;
        }
    }
}

void bi_sequencer(Ctx* c, BlendRef sce) {
    if (c->opt.scene_settings) // Post Processing > Sequencer
        c->s->use_sequencer = (blend_int(blend_member(sce, "r"), "scemode", R_DOSEQ) & R_DOSEQ) != 0;
    // the scene's audio (Blender's AudioData and sync_mode)
    BlendRef audio = blend_member(sce, "audio");
    BlendRef ed = blend_deref(sce, "ed");
    if (!blend_ok(ed) && !blend_ok(audio)) return;
    Sequencer* q = scene_sequencer(c->s);
    if (!q) return;
    if (blend_ok(audio)) {
        int af = blend_int(audio, "flag", 0);
        q->volume = blend_float(audio, "volume", 1.0f);
        q->mute = (af & DNA_AUDIO_MUTE) != 0;
        q->scrub = (af & DNA_AUDIO_SCRUB) != 0;
        int sflag = blend_int(sce, "flag", 0);
        q->sync = (af & DNA_AUDIO_SYNC) ? SEQ_SYNC_AUDIO : (sflag & DNA_SCE_FRAME_DROP) ? SEQ_SYNC_FRAME_DROP : SEQ_SYNC_NONE;
    }
    if (!blend_ok(ed)) return;
    PtrMap sound_map = { 0 };
    SeqCtx x = { c, q, q, NULL, &sound_map, NULL, 0 };
    read_strips(&x, blend_list_first(ed, "seqbase"), 0);
    resolve_inputs(q, x.refs, ed);
    seq_effects_update(q);
    // the active strip
    uint64_t act = blend_ptr(ed, "act_seq", 0);
    for (int i = 0; act && i < q->strip_count; i++)
        if (blend_ok(x.refs[i]) && x.refs[i].p == blend_addr_data_in(ed, act, NULL)) q->active = i;
    // the timeline channels (Blender 3.3+): names, mute, lock
    for (BlendRef ch = blend_list_first(ed, "channels"); blend_ok(ch); ch = blend_list_next(ch)) {
        int i = blend_int(ch, "index", -1);
        if (i < 1 || i > SEQ_MAX_CHANNELS) continue;
        int fl = blend_int(ch, "flag", 0);
        SeqChannel* d = &q->channels[i];
        d->lock = (fl & DNA_CHANNEL_LOCK) != 0;
        d->mute = (fl & DNA_CHANNEL_MUTE) != 0;
        char name[64], def[32];
        blend_str(ch, "name", name, sizeof name);
        snprintf(def, sizeof def, "Channel %d", i); // Blender's default names stay ours ("Canal N")
        if (strcmp(name, def) != 0) snprintf(d->name, sizeof d->name, "%s", name);
    }
    // the volume / pan animation: the scene's action
    BlendRef adt = blend_deref(sce, "adt");
    BlendRef action = blend_ok(adt) ? blend_deref(adt, "action") : blend_null();
    if (blend_ok(action) && c->opt.animation) {
        BlendRef* fcs = NULL;
        int n = bi_action_fcurves(action, &fcs);
        for (int k = 0; k < n; k++) {
            char path[512], name[SEQ_NAME_LEN], prop[64];
            blend_str(fcs[k], "rna_path", path, sizeof path);
            if (!strip_path(path, name, sizeof name, prop, sizeof prop)) continue;
            bool vol = strcmp(prop, "volume") == 0, pan = strcmp(prop, "pan") == 0;
            if (!vol && !pan) {
                bi_note_type(c->imp->ignored_types, sizeof c->imp->ignored_types, "Strip animation");
                continue;
            }
            for (int i = 0; i < q->strip_count; i++) {
                if (strcmp(q->strips[i].name, name) != 0) continue;
                FCurve tmp;
                if (!bi_read_fcurve(c, fcs[k], &tmp)) break;
                FCurve* dstc = vol ? &q->strips[i].volume_curve : &q->strips[i].pan_curve;
                fcurve_free(dstc);
                *dstc = tmp;
                dstc->channel = CH_PROP;
                snprintf(dstc->prop, sizeof dstc->prop, "%s", vol ? "volume" : "pan");
                dstc->bone[0] = '\0';
                break;
            }
        }
        free(fcs);
    }
    ptrmap_free(&sound_map);
    free(x.refs);
    seq_touch(q);
}

// --- Camera cuts of the sequencer: Scene strips -> shots -------------------------------------------------------------

typedef struct CutStrip {
    BlendRef seq;
    int channel;
    double from, to;   // the visible range in the edit (from <= f < to)
    double src0;       // the target's frame shown at edit frame `start`: src(f) = src0 + (f - start)
    double start;
    BlendRef cam;      // its own camera (null: the target's camera)
} CutStrip;

static void cut_strips(Ctx* c, BlendRef first, BlendRef target, int sfra, const uint8_t* chan_mute, CutStrip** out, int* n,
                       int* cap, int depth) {
    for (BlendRef seq = first; blend_ok(seq); seq = blend_list_next(seq)) {
        int type = blend_int(seq, "type", 0), flag = blend_int(seq, "flag", 0), ch = blend_int(seq, "machine", 1);
        if (type == 1 && depth < 8) { // a meta: its strips at their own frames (the meta's range is not applied)
            if (!(flag & DNA_SEQ_MUTE)) cut_strips(c, blend_list_first(seq, "seqbase"), target, sfra, chan_mute, out, n, cap, depth + 1);
            continue;
        }
        if (type != 2 || (flag & DNA_SEQ_MUTE) || (flag & DNA_SEQ_SCENE_STRIPS)) continue;
        if (depth == 0 && ch >= 0 && ch < 128 && chan_mute[ch]) continue;
        BlendRef sc = blend_deref(seq, "scene");
        if (!blend_ok(sc) || sc.p != target.p) continue;
        if (*n == *cap) {
            int nc = *cap ? *cap * 2 : 16;
            CutStrip* ns = realloc(*out, sizeof *ns * (size_t)nc);
            if (!ns) return;
            *out = ns;
            *cap = nc;
        }
        CutStrip* k = &(*out)[(*n)++];
        k->seq = seq;
        k->channel = ch;
        k->start = blend_float(seq, "start", 1.0f);
        double len = blend_int(seq, "len", 1);
        k->from = k->start + blend_float(seq, "startofs", 0.0f);
        k->to = k->start + len - blend_float(seq, "endofs", 0.0f);
        k->src0 = (double)sfra + blend_int(seq, "anim_startofs", 0); // Blender's seq_render_scene_strip
        k->cam = blend_deref(seq, "scene_camera");
        if (!blend_is(k->cam, "Object")) k->cam = blend_null();
    }
}

static int collect_cuts(Ctx* c, BlendRef edit, BlendRef target, CutStrip** out) {
    *out = NULL;
    BlendRef ed = blend_deref(edit, "ed");
    if (!blend_ok(ed)) return 0;
    uint8_t chan_mute[128] = { 0 };
    for (BlendRef ch = blend_list_first(ed, "channels"); blend_ok(ch); ch = blend_list_next(ch)) {
        int i = blend_int(ch, "index", -1);
        if (i >= 0 && i < 128) chan_mute[i] = (blend_int(ch, "flag", 0) & DNA_CHANNEL_MUTE) != 0;
    }
    int n = 0, cap = 0;
    int sfra = blend_int(blend_member(target, "r"), "sfra", 1);
    cut_strips(c, blend_list_first(ed, "seqbase"), target, sfra, chan_mute, out, &n, &cap, 0);
    return n;
}

bool bi_edit_scene_target(Ctx* c, BlendRef sce, BlendRef* target) {
    *target = blend_null();
    if (c->legacy) return false;
    BlendRef master = blend_deref(sce, "master_collection");
    if (!blend_ok(master)) master = blend_member(sce, "master_collection");
    if (blend_ok(blend_list_first(master, "gobject")) || blend_ok(blend_list_first(master, "children"))) return false;
    BlendRef ed = blend_deref(sce, "ed");
    if (!blend_ok(ed)) return false;
    // the scene its first scene strip films (searched in order, metas too)
    BlendRef stack[9];
    int depth = 0;
    stack[0] = blend_list_first(ed, "seqbase");
    while (depth >= 0) {
        BlendRef seq = stack[depth];
        if (!blend_ok(seq)) {
            depth--;
            if (depth >= 0) stack[depth] = blend_list_next(stack[depth]);
            continue;
        }
        int type = blend_int(seq, "type", 0);
        if (type == 2 && !(blend_int(seq, "flag", 0) & DNA_SEQ_SCENE_STRIPS)) {
            BlendRef sc = blend_deref(seq, "scene");
            if (blend_is(sc, "Scene") && sc.p != sce.p) {
                *target = sc;
                return true;
            }
        }
        if (type == 1 && depth < 8) {
            stack[depth + 1] = blend_list_first(seq, "seqbase");
            depth++;
            continue;
        }
        stack[depth] = blend_list_next(seq);
    }
    return false;
}

void bi_scene_cuts(Ctx* c, BlendRef edit, BlendRef target, bool prepare) {
    CutStrip* k = NULL;
    int n = collect_cuts(c, edit, target, &k);
    if (!n) {
        free(k);
        return;
    }
    if (prepare) { // their cameras come in (hidden when the target's collections don't have them)
        for (int i = 0; i < n; i++)
            if (blend_ok(k[i].cam) && ptrmap_get(&c->ob_map, k[i].cam.p) < 0) bi_add_ob(c, k[i].cam, false);
        free(k);
        return;
    }
    // Edit frame by edit frame, the strip on top (the highest channel; Blender's Replace) gives the target's frame and
    // the camera; runs of consecutive frames with one camera are the shots, over the target's frames.
    double lo = k[0].from, hi = k[0].to;
    for (int i = 1; i < n; i++) lo = fmin(lo, k[i].from), hi = fmax(hi, k[i].to);
    int f0 = (int)ceil(lo - 1e-6), f1 = (int)ceil(hi - 1e-6) - 1;
    if (f1 - f0 > 1000000) f1 = f0 + 1000000;
    Scene* s = c->s;
    int shot_start = 0, shot_end = 0, shot_strip = -1, made = 0;
    bool remapped = false, overlap = false;
    const char* edit_name_owner = "";
    char ename[BLEND_NAME_LEN];
    bi_id_name(edit, ename, sizeof ename);
    edit_name_owner = ename;
    for (int f = f0; f <= f1 + 1; f++) {
        int top = -1;
        for (int i = 0; f <= f1 && i < n; i++)
            if ((double)f >= k[i].from - 1e-6 && (double)f < k[i].to - 1e-6 && (top < 0 || k[i].channel > k[top].channel)) top = i;
        int src = top >= 0 ? (int)floor(k[top].src0 + ((double)f - k[top].start) + 1e-6) : 0;
        if (top >= 0 && src != f) remapped = true;
        bool same = shot_strip >= 0 && top >= 0 && (top == shot_strip || k[top].cam.p == k[shot_strip].cam.p) && src == shot_end + 1;
        if (same) {
            shot_end = src;
            continue;
        }
        if (shot_strip >= 0) { // the shot that ended
            int cam = -1;
            if (blend_ok(k[shot_strip].cam)) {
                int oi = ptrmap_get(&c->ob_map, k[shot_strip].cam.p);
                cam = oi >= 0 ? c->obs[oi].tl : -1;
            }
            bool clash = false;
            for (int j = 0; s->shots && j < s->shots->count; j++)
                if (shot_start <= s->shots->shots[j].end && shot_end >= s->shots->shots[j].start) clash = true;
            char nm[64];
            strip_name(k[shot_strip].seq, nm, sizeof nm);
            if (clash) {
                overlap = true;
                bi_lost(c->imp, "shot", nm, "quadros %d-%d da cena já filmados por outra strip (um quadro, uma câmera)", shot_start, shot_end);
            } else if (shot_add(s, nm, shot_start, shot_end, cam) >= 0) {
                made++;
            }
            shot_strip = -1;
        }
        if (top >= 0) shot_strip = top, shot_start = shot_end = src;
    }
    if (made && s->shots) s->shots->use = true;
    c->imp->shots_from_strips += made;
    if (remapped && made)
        bi_lost(c->imp, "shot", edit_name_owner, "a edição mostra a cena em outros quadros: os shots ficam nos quadros da cena%s",
                overlap ? " (partes repetidas de fora)" : "");
    free(k);
}
