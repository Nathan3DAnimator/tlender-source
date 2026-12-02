// .blend exporter: the scene's sequencer as Blender's (the inverse of blend_import_seq.c, the same numbers). The
// templates have no Editing: it, the Sequence of each strip (with its Strip, as SEQ_sequence_alloc makes it), the
// bSound datablocks and the 129 timeline channels (Blender looks channels up by index: the list must be whole; a meta
// has its own) are new zeroed structs with what Blender reads set, and the scene's audio settings. The volume / pan
// keys are not written (Blender keeps them in the scene's action: reported). M5d: the picture strips too (movies,
// images, colors, text, adjustment layers, the effects with their inputs), meta strips with their strips inside and
// scene strips (this scene, a camera, Camera / Sequencer input), with the values measured on Blender 5.3's own files
// (tests/data/vse: tools/gen_vse_meta_scene.py).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blend_export_internal.h"
#include "i18n.h"
#include "scene.h"
#include "sequencer.h"
#include <math.h>

#define ID_SO BLEND_CODE('S', 'O', 0, 0)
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
#define DNA_SEQ_REVERSE (1 << 7)
#define DNA_SEQ_FLIPX (1 << 11)
#define DNA_SEQ_FLIPY (1 << 12)
#define DNA_SEQ_GENERATOR (1 << 18)    // set by Blender 5.3 on its new color and text strips (measured)
#define DNA_SEQ_DEFAULT_FADE (1 << 22) // effects, colors and text (measured)
#define DNA_SEQ_SCENE_STRIPS (1 << 30) // a scene strip's input: the scene's sequencer (measured)
#define DNA_TEXT_SHADOW 1
#define DNA_TEXT_BOX 4

// The address of a member inside an output block (Blender relinks such pointers: Editing.seqbasep)
static uint64_t member_addr(Exp* e, BwRef r, const char* member) {
    const BlendField* f = blend_field(&e->tpl, r.st, member);
    return f ? r.addr + (uint64_t)f->offset : 0;
}

// Blender's strip type and blend mode values of ours (blend_import_seq.c reads the same tables the other way)
static int dna_type(int type) {
    switch (type) {
    case SEQ_TYPE_IMAGE: return 0;
    case SEQ_TYPE_META: return 1;
    case SEQ_TYPE_SCENE: return 2;
    case SEQ_TYPE_MOVIE: return 3;
    case SEQ_TYPE_CROSS: return 8;
    case SEQ_TYPE_ADD: return 9;
    case SEQ_TYPE_SUBTRACT: return 10;
    case SEQ_TYPE_ALPHA_OVER: return 11;
    case SEQ_TYPE_ALPHA_UNDER: return 12;
    case SEQ_TYPE_GAMMA_CROSS: return 13;
    case SEQ_TYPE_MULTIPLY: return 14;
    case SEQ_TYPE_WIPE: return 25;
    case SEQ_TYPE_GLOW: return 26;
    case SEQ_TYPE_COLOR: return 28;
    case SEQ_TYPE_SPEED: return 29;
    case SEQ_TYPE_MULTICAM: return 30;
    case SEQ_TYPE_ADJUSTMENT: return 31;
    case SEQ_TYPE_BLUR: return 40;
    case SEQ_TYPE_TEXT: return 41;
    case SEQ_TYPE_COLOR_MIX: return 42;
    default: return -1;
    }
}

static int dna_blend(int b) {
    static const int k[SEQ_BLEND_COUNT] = {
        [SEQ_BLEND_REPLACE] = 0, [SEQ_BLEND_CROSS] = 8, [SEQ_BLEND_ADD] = 9, [SEQ_BLEND_SUBTRACT] = 10,
        [SEQ_BLEND_ALPHA_OVER] = 11, [SEQ_BLEND_ALPHA_UNDER] = 12, [SEQ_BLEND_GAMMA_CROSS] = 13, [SEQ_BLEND_MULTIPLY] = 14,
        [SEQ_BLEND_SCREEN] = 43, [SEQ_BLEND_LIGHTEN] = 44, [SEQ_BLEND_DODGE] = 45, [SEQ_BLEND_DARKEN] = 46,
        [SEQ_BLEND_BURN] = 47, [SEQ_BLEND_LINEAR_BURN] = 48, [SEQ_BLEND_OVERLAY] = 49, [SEQ_BLEND_HARD_LIGHT] = 50,
        [SEQ_BLEND_SOFT_LIGHT] = 51, [SEQ_BLEND_PIN_LIGHT] = 52, [SEQ_BLEND_LINEAR_LIGHT] = 53, [SEQ_BLEND_VIVID_LIGHT] = 54,
        [SEQ_BLEND_HUE] = 55, [SEQ_BLEND_SATURATION] = 56, [SEQ_BLEND_VALUE] = 57, [SEQ_BLEND_COLOR] = 58,
        [SEQ_BLEND_DIFFERENCE] = 59, [SEQ_BLEND_EXCLUSION] = 60,
    };
    return b >= 0 && b < SEQ_BLEND_COUNT ? k[b] : 11;
}

// The 129 timeline channels of an Editing or a meta (Blender looks them up by index)
static void write_channels(BlendWriter* w, BwRef owner, const Sequencer* q) {
    for (int c = 0; c <= SEQ_MAX_CHANNELS; c++) {
        BwRef ch = bw_new(w, "SeqTimelineChannel", 1);
        if (!bw_ok(ch)) break;
        char name[64];
        const SeqChannel* sc2 = q ? &q->channels[c] : NULL;
        if (sc2 && c >= 1 && sc2->name[0]) snprintf(name, sizeof name, "%s", sc2->name);
        else snprintf(name, sizeof name, "Channel %d", c);
        bw_set_str(ch, "name", name);
        bw_set_i(ch, "index", c);
        bw_set_i(ch, "flag", (sc2 && c >= 1 && sc2->lock ? DNA_CHANNEL_LOCK : 0) | (sc2 && c >= 1 && sc2->mute ? DNA_CHANNEL_MUTE : 0));
        bw_list_append(owner, "channels", ch);
    }
}

typedef struct SeqOut {
    Exp* e;
    BwRef sc;            // the scene (scene strips of this scene point to it)
    const uint64_t* snd; // the bSound of each sound
    double shift;        // frames added to the strips' (a meta's strips: start - meta_origin)
    int keyed;
} SeqOut;

static void write_strip_list(SeqOut* o, BwRef owner, const Sequencer* q, int depth, uint64_t* act_seq);

// The common part of a Sequence: name, flags, channel, times (Blender's single-frame content for generated strips:
// colors, text, adjustment layers, effects without inputs and scenes are content too, written as they are)
static BwRef new_sequence(SeqOut* o, const SeqStrip* t, int dna_t, bool single_frame) {
    BlendWriter* w = &o->e->w;
    BwRef seq = bw_new(w, "Sequence", 1);
    if (!bw_ok(seq)) return seq;
    char name[80];
    snprintf(name, sizeof name, "SQ%s", t->name);
    bw_set_str(seq, "name", name);
    bw_set_i(seq, "type", dna_t);
    bw_set_i(seq, "machine", t->channel);
    double left = seq_strip_left(t) + o->shift, right = seq_strip_right(t) + o->shift;
    if (single_frame) { // one frame of content held to the visible length (negative end offset), as Blender writes them
        bw_set_i(seq, "len", 1);
        bw_set_f(seq, "start", left);
        bw_set_f(seq, "startofs", 0.0);
        bw_set_f(seq, "endofs", -(right - left - 1.0));
    } else {
        bw_set_i(seq, "len", (long long)(t->len + 0.5));
        bw_set_f(seq, "start", t->start + o->shift);
        bw_set_f(seq, "startofs", t->offs_start);
        bw_set_f(seq, "endofs", t->offs_end);
    }
    if (bw_has(seq, "startdisp")) bw_set_i(seq, "startdisp", (long long)floor(left + 0.5));
    if (bw_has(seq, "enddisp")) bw_set_i(seq, "enddisp", (long long)floor(right + 0.5));
    bw_set_f(seq, "sat", 1.0);
    bw_set_f(seq, "mul", 1.0);
    bw_set_f(seq, "volume", 1.0);
    if (bw_has(seq, "strobe")) bw_set_f(seq, "strobe", 1.0);
    bw_set_f(seq, "blend_opacity", 100.0);
    bw_set_i(seq, "blend_mode", 11);
    if (bw_has(seq, "speed_factor")) bw_set_f(seq, "speed_factor", 1.0);
    bw_set_i(seq, "color_tag", -1); // SEQUENCE_COLOR_NONE
    if (bw_has_struct(w, "Stereo3dFormat")) {
        BwRef st3 = bw_new(w, "Stereo3dFormat", 1);
        if (bw_ok(st3)) bw_set_ptr(seq, "stereo3d_format", 0, st3.addr);
    }
    return seq;
}

// A picture strip's Sequence: the common part, its Strip (transform, crop, the file), its type's vars
static BwRef write_visual(SeqOut* o, const SeqStrip* t, const Sequencer* q, int depth, uint64_t* act_seq) {
    Exp* e = o->e;
    BlendWriter* w = &e->w;
    const SeqVisual* v = &t->vis;
    int dt = dna_type(t->type);
    BwRef none = { 0 };
    if (dt < 0) return none;
    bool generated = t->type == SEQ_TYPE_COLOR || t->type == SEQ_TYPE_TEXT;
    BwRef seq = new_sequence(o, t, dt, generated);
    if (!bw_ok(seq)) return seq;
    int flag = (t->select ? DNA_SEQ_SELECT : 0) | (t->select_left ? DNA_SEQ_LEFTSEL : 0) | (t->select_right ? DNA_SEQ_RIGHTSEL : 0) |
               (t->mute ? DNA_SEQ_MUTE : 0) | (t->lock ? DNA_SEQ_LOCK : 0) | (v->flip_x ? DNA_SEQ_FLIPX : 0) |
               (v->flip_y ? DNA_SEQ_FLIPY : 0) | (v->reverse ? DNA_SEQ_REVERSE : 0) | (generated ? DNA_SEQ_GENERATOR : 0) |
               ((v->default_fade && seq_type_is_effect(t->type)) || generated ? DNA_SEQ_DEFAULT_FADE : 0) |
               (t->type == SEQ_TYPE_SCENE && v->scene_input == 1 ? DNA_SEQ_SCENE_STRIPS : 0);
    bw_set_i(seq, "flag", flag);
    bw_set_i(seq, "blend_mode", dna_blend(v->blend));
    bw_set_f(seq, "blend_opacity", v->opacity * 100.0);
    bw_set_f(seq, "sat", v->saturation);
    bw_set_f(seq, "mul", v->multiply);
    if (bw_has(seq, "effect_fader")) bw_set_f(seq, "effect_fader", v->effect_fac);
    if (t->type == SEQ_TYPE_MULTICAM) bw_set_i(seq, "multicam_source", v->multicam_source);
    if (t->type == SEQ_TYPE_MOVIE && bw_has(seq, "media_playback_rate")) bw_set_f(seq, "media_playback_rate", v->media_fps);
    if (t->type == SEQ_TYPE_MOVIE) bw_set_i(seq, "anim_startofs", (long long)(t->content_start + 0.5));
    // its Strip: the transform and the crop (every picture strip has them), the folder and file of the media
    BwRef st = bw_new(w, "Strip", 1);
    if (bw_ok(st)) {
        bw_set_i(st, "us", 1);
        BwRef xf = bw_new(w, "StripTransform", 1);
        if (bw_ok(xf)) {
            bw_set_f(xf, "xofs", v->offset[0]);
            bw_set_f(xf, "yofs", v->offset[1]);
            bw_set_f(xf, "scale_x", v->scale[0]);
            bw_set_f(xf, "scale_y", v->scale[1]);
            bw_set_f(xf, "rotation", v->rotation / 57.29577951);
            bw_set_fv(xf, "origin", v->origin, 2);
            if (bw_has(xf, "filter")) bw_set_i(xf, "filter", -1); // Blender's "Auto"
            bw_set_ptr(st, "transform", 0, xf.addr);
        }
        BwRef cr = bw_new(w, "StripCrop", 1);
        if (bw_ok(cr)) {
            bw_set_i(cr, "left", v->crop[0]);
            bw_set_i(cr, "right", v->crop[1]);
            bw_set_i(cr, "top", v->crop[2]);
            bw_set_i(cr, "bottom", v->crop[3]);
            bw_set_ptr(st, "crop", 0, cr.addr);
        }
        if ((t->type == SEQ_TYPE_MOVIE || t->type == SEQ_TYPE_IMAGE) && v->path[0]) {
            char rel[1100], dir[1100];
            if (e->opt->relative_paths) seq_relative_path(e->out_dir, v->path, rel, sizeof rel);
            else snprintf(rel, sizeof rel, "%s", v->path);
            const char* slash = strrchr(rel, '/');
            const char* bslash = strrchr(rel, '\\');
            if (bslash > slash) slash = bslash;
            size_t dl = slash ? (size_t)(slash - rel + 1) : 0;
            snprintf(dir, sizeof dir, "%.*s", (int)dl, rel);
            bw_set_str(st, "dir", dir);
            BwRef el = bw_new(w, "StripElem", 1);
            if (bw_ok(el)) {
                bw_set_str(el, "name", rel + dl);
                bw_set_ptr(st, "stripdata", 0, el.addr);
            }
            if (bw_has(st, "stripdata_num")) bw_set_i(st, "stripdata_num", 1);
            if (v->media_kind != 0 && t->type == SEQ_TYPE_IMAGE)
                exp_warn(e, TR("Strip %s: a sequência de imagens vai com o primeiro arquivo."), t->name);
        }
        bw_set_ptr(seq, "strip", 0, st.addr);
    }
    // the type's vars (effectdata)
    BwRef ev = { 0 };
    switch (t->type) {
    case SEQ_TYPE_COLOR:
        ev = bw_new(w, "SolidColorVars", 1);
        if (bw_ok(ev)) bw_set_fv(ev, "col", v->color, 3);
        break;
    case SEQ_TYPE_TEXT:
        ev = bw_new(w, "TextVars", 1);
        if (bw_ok(ev)) {
            size_t n = strlen(v->text);
            if (bw_has(ev, "text_ptr")) { // 5.x: the text in its own block
                bw_set_ptr(ev, "text_ptr", 0, bw_string(w, v->text));
                if (bw_has(ev, "text_len_bytes")) bw_set_i(ev, "text_len_bytes", (long long)n);
            }
            if (bw_has(ev, "text")) bw_set_str(ev, "text", v->text);
            bw_set_f(ev, "text_size", v->font_size);
            bw_set_fv(ev, "color", v->color, 4);
            bw_set_fv(ev, "shadow_color", v->shadow_color, 4);
            bw_set_fv(ev, "box_color", v->box_color, 4);
            bw_set_fv(ev, "loc", v->location, 2);
            bw_set_f(ev, "wrap_width", v->wrap_width);
            bw_set_f(ev, "box_margin", v->box_margin);
            bw_set_i(ev, "flag", (v->shadow ? DNA_TEXT_SHADOW : 0) | (v->box ? DNA_TEXT_BOX : 0));
            if (bw_has(ev, "anchor_x")) {
                bw_set_i(ev, "anchor_x", v->anchor_x);
                bw_set_i(ev, "anchor_y", v->anchor_y);
            } else {
                bw_set_i(ev, "align", v->anchor_x);
                bw_set_i(ev, "align_y", v->anchor_y);
            }
            if (bw_has(ev, "text_blf_id")) bw_set_i(ev, "text_blf_id", -1);
            if (bw_has(ev, "space_line")) bw_set_f(ev, "space_line", 1.0);
            if (bw_has(ev, "abs_space_line")) bw_set_f(ev, "abs_space_line", v->font_size);
            if (bw_has(ev, "shadow_angle")) bw_set_f(ev, "shadow_angle", 1.13446403);
            if (bw_has(ev, "shadow_offset")) bw_set_f(ev, "shadow_offset", 0.04);
            if (bw_has(ev, "outline_width")) bw_set_f(ev, "outline_width", 0.05);
            static const float outline[4] = { 0, 0, 0, 0.7f };
            if (bw_has(ev, "outline_color")) bw_set_fv(ev, "outline_color", outline, 4);
        }
        break;
    case SEQ_TYPE_WIPE:
        ev = bw_new(w, "WipeVars", 1);
        if (bw_ok(ev)) {
            bw_set_i(ev, "wipetype", v->wipe_type);
            bw_set_f(ev, "angle", v->wipe_angle / 57.29577951);
            bw_set_f(ev, "edgeWidth", v->wipe_blur);
            bw_set_i(ev, "forward", v->wipe_out ? 0 : 1);
        }
        break;
    case SEQ_TYPE_GLOW:
        ev = bw_new(w, "GlowVars", 1);
        if (bw_ok(ev)) {
            bw_set_f(ev, "fMini", v->glow_threshold);
            bw_set_f(ev, "fClamp", v->glow_clamp);
            bw_set_f(ev, "fBoost", v->glow_boost);
            bw_set_f(ev, "dDist", v->glow_size);
            bw_set_i(ev, "dQuality", 3);
            bw_set_i(ev, "bNoComp", v->glow_only ? 1 : 0);
        }
        break;
    case SEQ_TYPE_BLUR:
        ev = bw_new(w, "GaussianBlurVars", 1);
        if (bw_ok(ev)) {
            bw_set_f(ev, "size_x", v->blur_size[0]);
            bw_set_f(ev, "size_y", v->blur_size[1]);
        }
        break;
    case SEQ_TYPE_SPEED:
        ev = bw_new(w, "SpeedControlVars", 1);
        if (bw_ok(ev)) bw_set_f(ev, "speed_fader", v->speed_factor);
        break;
    case SEQ_TYPE_COLOR_MIX:
        ev = bw_new(w, "ColorMixVars", 1);
        if (bw_ok(ev)) {
            bw_set_i(ev, "blend_effect", dna_blend(v->mix_blend));
            bw_set_f(ev, "factor", v->mix_factor);
        }
        break;
    default: break;
    }
    if (bw_ok(ev)) bw_set_ptr(seq, "effectdata", 0, ev.addr);
    // a scene strip: this scene (Tlender has one), its camera by name
    if (t->type == SEQ_TYPE_SCENE) {
        bw_set_ptr(seq, "scene", 0, o->sc.addr);
        if (v->scene[0]) exp_warn(e, TR("Strip %s: a cena \"%s\" não existe no Tlender; vai a cena exportada."), t->name, v->scene);
        for (int i = 0; v->camera[0] && i < e->s->object_count; i++)
            if (e->s->objects[i].type == OBJ_CAMERA && !strcmp(e->s->objects[i].name, v->camera) && e->ob_addr[i])
                bw_set_ptr(seq, "scene_camera", 0, e->ob_addr[i]);
    }
    // a meta: its strips inside (their own channels), at their place in the timeline
    if (t->type == SEQ_TYPE_META && t->meta && depth < 16) {
        SeqOut in = *o;
        in.shift = o->shift + seq_meta_shift(t);
        write_strip_list(&in, seq, t->meta, depth + 1, NULL);
        o->keyed += in.keyed;
        write_channels(w, seq, t->meta);
    }
    (void)q;
    (void)act_seq;
    return seq;
}

// The strips of a list (the Editing's, or a meta's): sounds and pictures, then the effects' inputs
static void write_strip_list(SeqOut* o, BwRef owner, const Sequencer* q, int depth, uint64_t* act_seq) {
    Exp* e = o->e;
    BlendWriter* w = &e->w;
    uint64_t* addr = calloc((size_t)(q->strip_count ? q->strip_count : 1), sizeof *addr);
    if (!addr) return;
    for (int i = 0; i < q->strip_count; i++) {
        const SeqStrip* t = &q->strips[i];
        if (seq_type_is_visual(t->type)) {
            BwRef seq = write_visual(o, t, q, depth, act_seq);
            if (!bw_ok(seq)) {
                exp_warn(e, TR("Strip %s: tipo sem equivalente no Blender."), t->name);
                continue;
            }
            bw_list_append(owner, "seqbase", seq);
            addr[i] = seq.addr;
            if (act_seq && q->active == i) *act_seq = seq.addr;
            continue;
        }
        if (t->sound < 0 || !o->snd[t->sound]) continue;
        BwRef seq = bw_new(w, "Sequence", 1);
        if (!bw_ok(seq)) break;
        char name[80];
        snprintf(name, sizeof name, "SQ%s", t->name);
        bw_set_str(seq, "name", name);
        int flag = (t->select ? DNA_SEQ_SELECT : 0) | (t->select_left ? DNA_SEQ_LEFTSEL : 0) | (t->select_right ? DNA_SEQ_RIGHTSEL : 0) |
                   (t->mute ? DNA_SEQ_MUTE : 0) | (t->lock ? DNA_SEQ_LOCK : 0);
        bw_set_i(seq, "flag", flag);
        bw_set_i(seq, "type", DNA_SEQ_TYPE_SOUND);
        bw_set_i(seq, "len", (long long)(t->len + 0.5));
        bw_set_f(seq, "start", t->start + o->shift);
        bw_set_f(seq, "startofs", t->offs_start);
        bw_set_f(seq, "endofs", t->offs_end);
        bw_set_i(seq, "machine", t->channel);
        bw_set_ptr(seq, "sound", 0, o->snd[t->sound]);
        bw_set_f(seq, "volume", t->volume);
        bw_set_f(seq, "pitch", 1.0);
        bw_set_f(seq, "pan", t->pan);
        if (bw_has(seq, "sound_offset")) bw_set_f(seq, "sound_offset", t->sound_offset);
        else if (t->sound_offset != 0.0f) exp_warn(e, TR("Strip %s: o deslocamento do som não existe nesta versão do Blender."), t->name);
        bw_set_i(seq, "anim_startofs", (long long)(t->content_start + 0.5));
        bw_set_f(seq, "sat", 1.0);
        bw_set_f(seq, "mul", 1.0);
        bw_set_f(seq, "blend_opacity", 100.0);
        if (bw_has(seq, "speed_factor")) bw_set_f(seq, "speed_factor", 1.0);
        bw_set_i(seq, "color_tag", -1); // SEQUENCE_COLOR_NONE
        BwRef st = bw_new(w, "Strip", 1); // a sound strip's Strip: no transform or crop (seq_strip_alloc)
        if (bw_ok(st)) {
            bw_set_i(st, "us", 1);
            bw_set_ptr(seq, "strip", 0, st.addr);
        }
        bw_list_append(owner, "seqbase", seq);
        addr[i] = seq.addr;
        if (act_seq && q->active == i) *act_seq = seq.addr;
        o->keyed += t->volume_curve.count > 0 || t->pan_curve.count > 0;
        if (t->fade_in > 0.0f || t->fade_out > 0.0f) exp_warn(e, TR("Strip %s: os fades não foram exportados (o Blender anima o volume)."), t->name);
    }
    // the effects' inputs (seq1 / seq2 in 4.x and 5.x files)
    for (int i = 0; i < q->strip_count; i++) {
        const SeqStrip* t = &q->strips[i];
        if (!addr[i] || !seq_type_is_effect(t->type)) continue;
        BwRef seq = bw_at(w, addr[i], "Sequence");
        int in[2] = { t->vis.input1, t->vis.input2 };
        for (int k = 0; k < 2 && bw_ok(seq); k++)
            if (in[k] >= 0 && in[k] < q->strip_count && addr[in[k]])
                bw_set_ptr(seq, bw_has(seq, k ? "seq2" : "seq1") ? (k ? "seq2" : "seq1") : (k ? "input2" : "input1"), 0, addr[in[k]]);
    }
    free(addr);
}

void exp_write_sequencer(Exp* e, BwRef sc) {
    BlendWriter* w = &e->w;
    const Sequencer* q = e->s->seq;
    // the scene's audio (also without strips: the defaults of a new scene otherwise)
    BwRef audio = bw_member(sc, "audio");
    if (q && bw_ok(audio)) {
        bw_set_f(audio, "volume", q->volume);
        bw_set_flag(audio, "flag", DNA_AUDIO_MUTE, q->mute);
        bw_set_flag(audio, "flag", DNA_AUDIO_SCRUB, q->scrub);
        bw_set_flag(audio, "flag", DNA_AUDIO_SYNC, q->sync == SEQ_SYNC_AUDIO);
        bw_set_flag(sc, "flag", DNA_SCE_FRAME_DROP, q->sync == SEQ_SYNC_FRAME_DROP);
    }
    bw_set_ptr(sc, "ed", 0, 0);
    if (!q || !q->strip_count) return;
    // the sounds (ID blocks), their paths relative to the .blend
    uint64_t* snd = calloc((size_t)(q->sound_count ? q->sound_count : 1), sizeof *snd);
    if (!snd) return;
    for (int i = 0; i < q->sound_count; i++) {
        int users = seq_sound_users(q, i);
        if (!users) continue;
        BwRef so = bw_new_id(w, ID_SO, "bSound");
        if (!bw_ok(so)) continue;
        bw_set_id_name(so, "SO", q->sounds[i].name);
        bw_set_i(bw_member(so, "id"), "us", users);
        char path[1100];
        if (e->opt->relative_paths) seq_relative_path(e->out_dir, q->sounds[i].path, path, sizeof path);
        else snprintf(path, sizeof path, "%s", q->sounds[i].path);
        bw_set_str(so, "name", path); // bSound.name is the file path
        bw_set_f(so, "volume", 1.0);
        bw_set_f(so, "pitch", 1.0);
        bw_set_f(so, "attenuation", 1.0);
        bw_set_f(so, "max_gain", 1.0);
        bw_set_f(so, "distance", 1.0);
        snd[i] = so.addr;
    }
    bw_set_group(w, sc); // the editing data belongs to the scene
    BwRef ed = bw_new(w, "Editing", 1);
    if (!bw_ok(ed)) {
        free(snd);
        return;
    }
    if (bw_has(ed, "seqbasep")) bw_set_ptr(ed, "seqbasep", 0, member_addr(e, ed, "seqbase")); // 4.x
    if (bw_has(ed, "displayed_channels")) bw_set_ptr(ed, "displayed_channels", 0, member_addr(e, ed, "channels"));
    bw_set_i(ed, "cache_flag", 1 | 8); // SEQ_CACHE_STORE_RAW | SEQ_CACHE_STORE_FINAL_OUT (Blender's new Editing)
    if (bw_has(ed, "recycle_max_cost")) bw_set_f(ed, "recycle_max_cost", 10.0);
    if (bw_has(ed, "show_missing_media_flag")) bw_set_i(ed, "show_missing_media_flag", 1);
    write_channels(w, ed, q);
    SeqOut out = { e, sc, snd, 0.0, 0 };
    uint64_t act = 0;
    write_strip_list(&out, ed, q, 0, &act);
    if (act) bw_set_ptr(ed, "act_seq", 0, act);
    int keyed = out.keyed;
    if (keyed) exp_warn(e, TR("%d strip(s) com keys de volume ou pan: as keys não foram exportadas."), keyed);
    bw_set_ptr(sc, "ed", 0, ed.addr);
    free(snd);
}
