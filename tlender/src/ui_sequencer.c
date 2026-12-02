// The Sequencer (Blender's Video Sequencer in Sequencer view) and its Preview (ED_SEQ_PREVIEW, at the end): channels from
// the bottom up with their mute / lock / solo toggles on the left, the time ruler on top (click or drag: the playhead,
// with scrubbing), the strips colored by type with their name, length, the sounds' waveform (the cached peaks, scaled
// by the volume and the fades), the opacity line of the picture strips and the handles.
//   - a click selects (Shift toggles), a drag moves (whole frames, other strips' edges and the playhead snap within
//     10 px unless Ctrl; overlaps shuffle up a channel), a drag on a handle trims, a drag on the empty area boxes;
//   - G moves, K / Shift+K cut at the playhead (soft / hard), Shift+D duplicates and moves, X deletes, H / Alt+H /
//     Shift+H mute, Shift+L / Shift+Alt+L lock, A / Alt+A / Ctrl+I select, B boxes, I keys the volume, Ctrl+F fades,
//     Shift+A adds a sound, Home frames everything, N the side panel;
//   - the wheel zooms the frames at the mouse, Ctrl+wheel scrolls them, Shift+wheel scrolls the channels, the middle
//     button pans, Ctrl+middle drag zooms.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_audio.h"
#include "audio.h"
#include "audio_device.h"
#include "icons.h"
#include "platform.h"
#include "render_view.h"
#include "seq_render.h"
#include "ui.h"
#include "ui_drag.h"
#include "video_in.h"
#include "videoout.h"

typedef enum SeqSideTab { SEQ_TAB_STRIP = 0, SEQ_TAB_AUDIO } SeqSideTab;

typedef struct SeqView {
    int area;
    bool init;
    float f0, f1;      // visible frames
    float c0;          // channel coordinate at the bottom of the strips (1 = channel 1 sits on the bottom edge)
    float ch_px;       // channel height (pixels at scale 1)
    bool snap;         // Blender's sequencer snapping (on)
    bool waveforms;    // draw the waveforms
    SidePanelState side;
} SeqView;

#define SEQ_MAX_VIEWS 16
static SeqView s_views[SEQ_MAX_VIEWS];
static int s_view_count;

typedef enum DragMode { DRAG_NONE = 0, DRAG_SCRUB, DRAG_PRESS, DRAG_BOX, DRAG_XFORM, DRAG_PAN, DRAG_ZOOM } DragMode;
static struct {
    int mode;
    int area;
    float x0, y0;          // press point
    bool dragging;
    bool modal;            // G / Shift+D: moves with the mouse until a click (no button held)
    bool xform;            // s_x is running
    int xmode;             // SeqXformMode
    bool duplicated;       // Shift+D: cancelling removes the copies
    int dup_from;          // the strip count before the copies (they were appended)
    bool box_key;          // B: the next press boxes
    float f0, f1;          // view when a middle zoom drag began
    float zoom_x;
} s_drag;
static SeqXform s_x;

static SeqView* view_for(int area) {
    for (int i = 0; i < s_view_count; i++)
        if (s_views[i].area == area) return &s_views[i];
    int i = s_view_count < SEQ_MAX_VIEWS ? s_view_count++ : SEQ_MAX_VIEWS - 1;
    SeqView* v = &s_views[i];
    memset(v, 0, sizeof *v);
    v->area = area;
    v->ch_px = 40.0f;
    v->c0 = 1.0f;
    v->snap = true;
    v->waveforms = true;
    return v;
}

// --- Mapping ---------------------------------------------------------------------------------------------------------
typedef struct SeqMap {
    float x0, x1, y0, y1; // the strips region (y1: bottom)
    float f0, ppf;        // frame at x0, pixels per frame
    float c0, chh;        // channel at the bottom edge, pixels per channel
} SeqMap;
static float mx_of(const SeqMap* m, double f) { return m->x0 + (float)(f - m->f0) * m->ppf; }
static double f_of(const SeqMap* m, float x) { return m->f0 + (x - m->x0) / m->ppf; }
static float y_of(const SeqMap* m, float ch) { return m->y1 - (ch - m->c0) * m->chh; } // bottom edge of channel ch
static float ch_of(const SeqMap* m, float y) { return m->c0 + (m->y1 - y) / m->chh; }

static double fps_of(const App* app) { return app->scene.fps > 0.0f ? app->scene.fps : 24.0; }

static void frame_all(App* app, SeqView* v, bool selected) {
    const Sequencer* q = app->scene.seq;
    double a = app->scene.frame_start, b = app->scene.frame_end + 1;
    int cmax = 4;
    if (q) {
        bool any = false;
        double sa = 1e30, sb = -1e30;
        for (int i = 0; i < q->strip_count; i++) {
            const SeqStrip* t = &q->strips[i];
            if (selected && !t->select) continue;
            sa = fmin(sa, seq_strip_left(t));
            sb = fmax(sb, seq_strip_right(t));
            if (t->channel + 1 > cmax) cmax = t->channel + 1;
            any = true;
        }
        if (any && selected) {
            a = sa;
            b = sb;
        } else if (any) {
            a = fmin(a, sa);
            b = fmax(b, sb);
        }
    }
    double margin = fmax(2.0, (b - a) * 0.04);
    v->f0 = (float)(a - margin);
    v->f1 = (float)(b + margin);
    v->c0 = 1.0f - 0.25f;
    (void)cmax;
}

// --- Drawing the waveform of a strip ---------------------------------------------------------------------------------
// The sound's sample at a scene frame, as the mixer maps it (audio_mix.h)
static double sound_sample_at(const SeqStrip* t, double frame, double fps, int rate) {
    double origin = (double)llround((t->start - t->content_start) * rate / fps) - (double)llround((double)t->sound_offset * rate);
    return frame * rate / fps - origin;
}

// min / max (and rms) of the sound over [a, b) samples: the raw samples when the range is short, else the peaks
static bool wave_range(const AudioSound* snd, int64_t a, int64_t b, float* mn, float* mx, float* rms) {
    if (b <= 0 || a >= snd->frames) return false;
    if (a < 0) a = 0;
    if (b > snd->frames) b = snd->frames;
    if (b <= a) b = a + 1;
    if (b - a <= AUDIO_PEAK_BASE * 2 || !snd->peaks_ready) {
        float lo = 1e9f, hi = -1e9f;
        double sq = 0.0;
        int ch = snd->channels;
        int64_t step = (b - a) > 4096 ? (b - a) / 4096 : 1; // peaks still being built: a sparse look
        int64_t n = 0;
        for (int64_t i = a; i < b; i += step)
            for (int c = 0; c < ch; c++) {
                float x = snd->data[i * ch + c];
                lo = fminf(lo, x);
                hi = fmaxf(hi, x);
                sq += (double)x * x;
                n++;
            }
        *mn = lo;
        *mx = hi;
        *rms = n ? (float)sqrt(sq / (double)n) : 0.0f;
        return true;
    }
    return audio_peaks_range(&snd->peaks, a, b, mn, mx, rms);
}

// The waveform of strip t between screen x xa..xb, centered in [ya, yb], scaled by its volume and fades.
static void draw_wave(ImDrawList* dl, const SeqStrip* t, const AudioSound* snd, const SeqMap* m, float xa, float xb, float ya,
                      float yb, double fps, ImU32 col, ImU32 col_rms, bool gain_shape) {
    if (!snd || snd->state != AUDIO_SOUND_READY || snd->frames <= 0) return;
    float mid = (ya + yb) * 0.5f, half = (yb - ya) * 0.5f;
    for (float x = floorf(xa); x < xb; x += 1.0f) {
        double fa = f_of(m, x), fb = f_of(m, x + 1.0f);
        double sa = sound_sample_at(t, fa, fps, snd->rate), sb = sound_sample_at(t, fb, fps, snd->rate);
        float mn, mxv, rms;
        if (!wave_range(snd, (int64_t)floor(sa), (int64_t)ceil(sb), &mn, &mxv, &rms)) continue;
        float g = 1.0f;
        if (gain_shape) {
            double f = (fa + fb) * 0.5;
            g = seq_strip_volume_at(t, f) * seq_strip_fade_at(t, f);
            if (g > 1.5f) g = 1.5f;
        }
        float top = mid - fminf(mxv * g, 1.0f) * half, bot = mid - fmaxf(mn * g, -1.0f) * half;
        if (bot - top < 1.0f) bot = top + 1.0f;
        ImDrawList_AddRectFilled(dl, V2(x, top), V2(x + 1.0f, bot), col, 0, 0);
        float r = fminf(rms * g, 1.0f) * half;
        ImDrawList_AddRectFilled(dl, V2(x, mid - r), V2(x + 1.0f, mid + r), col_rms, 0, 0);
    }
}

void ui_seq_waveform_band(App* app, ImDrawList* dl, float x0, float y0, float x1, float y1, float f0, float f1) {
    const Sequencer* q = app->scene.seq;
    if (!q || !q->timeline_waveform || !q->strip_count || x1 - x0 < 4.0f || y1 - y0 < 4.0f) return;
    double fps = fps_of(app);
    SeqMap m = { x0, x1, y0, y1, f0, (x1 - x0) / fmaxf(f1 - f0, 1e-3f), 1.0f, 1.0f };
    ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x1, y1), COL32(0, 0, 0, 40), 0, 0);
    ImDrawList_PushClipRect(dl, V2(x0, y0), V2(x1, y1), true);
    for (int i = 0; i < q->strip_count; i++) {
        const SeqStrip* t = &q->strips[i];
        if (t->type != SEQ_TYPE_SOUND || t->sound < 0 || t->mute || !seq_channel_audible(q, t->channel)) continue;
        float xa = fmaxf(mx_of(&m, seq_strip_left(t)), x0), xb = fminf(mx_of(&m, seq_strip_right(t)), x1);
        if (xb <= xa) continue;
        AudioSound* snd = audio_sound_acquire(q->sounds[t->sound].path);
        ImDrawList_AddRectFilled(dl, V2(xa, y0), V2(xb, y1), COL32(48, 146, 140, 50), 0, 0);
        draw_wave(dl, t, snd, &m, xa, xb, y0 + 1.0f, y1 - 1.0f, fps, COL32(120, 220, 210, 170), COL32(170, 255, 245, 200), true);
        audio_sound_release(snd);
    }
    ImDrawList_PopClipRect(dl);
}

// --- Hit testing -----------------------------------------------------------------------------------------------------
typedef enum HitPart { HIT_NONE = 0, HIT_BODY, HIT_LEFT, HIT_RIGHT } HitPart;

static int strip_at(const Sequencer* q, const SeqMap* m, float x, float y, int* part) {
    *part = HIT_NONE;
    float ch = ch_of(m, y);
    int c = (int)floorf(ch);
    double f = f_of(m, x);
    float hpx = 7.0f * ui_s();
    for (int i = q->strip_count - 1; i >= 0; i--) {
        const SeqStrip* t = &q->strips[i];
        if (t->channel != c) continue;
        float xa = mx_of(m, seq_strip_left(t)), xb = mx_of(m, seq_strip_right(t));
        if (x < xa - 2.0f || x > xb + 2.0f) continue;
        (void)f;
        float w = xb - xa, h = fminf(hpx, w / 3.0f);
        *part = x <= xa + h ? HIT_LEFT : x >= xb - h ? HIT_RIGHT : HIT_BODY;
        return i;
    }
    return -1;
}

// --- Operations ------------------------------------------------------------------------------------------------------
static void begin_xform(App* app, int mode, bool modal, float mx, float my) {
    Sequencer* q = app->scene.seq;
    if (!q || !seq_transform_begin(q, &s_x, mode, app->scene.frame_current, app->scene.frame_start, app->scene.frame_end))
        return;
    s_drag.xform = true;
    s_drag.xmode = mode;
    s_drag.modal = modal;
    s_drag.mode = DRAG_XFORM;
    s_drag.x0 = mx;
    s_drag.y0 = my;
}

static void end_xform(App* app, bool confirm) {
    Sequencer* q = app->scene.seq;
    if (!s_drag.xform || !q) return;
    bool moved = false;
    for (int k = 0; k < s_x.count; k++) {
        const SeqStrip* a = &q->strips[s_x.index[k]];
        const SeqStrip* b = &s_x.saved[k];
        moved |= a->start != b->start || a->channel != b->channel || a->offs_start != b->offs_start || a->offs_end != b->offs_end;
    }
    int mode = s_drag.xmode;
    seq_transform_end(q, &s_x, confirm);
    s_drag.xform = false;
    s_drag.mode = DRAG_NONE;
    if (!confirm && s_drag.duplicated) { // Shift+D cancelled: the copies go
        for (int i = q->strip_count - 1; i >= s_drag.dup_from; i--) seq_strip_remove(q, i);
    } else if (confirm && (moved || s_drag.duplicated)) {
        undo_push(app, s_drag.duplicated ? N_("Duplicar strips") : mode == SEQX_TRIM ? N_("Aparar strips") : N_("Mover strips"));
    }
    s_drag.duplicated = false;
}

static void op_cut(App* app, bool hard) {
    Sequencer* q = app->scene.seq;
    if (!q) return;
    int n = seq_split(q, app->scene.frame_current, hard);
    if (n) undo_push(app, hard ? N_("Cortar strips (duro)") : N_("Cortar strips"));
    else app_set_status(app, "%s", TR("Nenhuma strip sob o quadro atual para cortar"));
}

static void op_delete(App* app) {
    Sequencer* q = app->scene.seq;
    if (q && seq_delete_selected(q)) {
        seq_sound_remove_unused(q);
        undo_push(app, N_("Excluir strips"));
    }
}

// Meta strips (M5d): the selected picture strips into one, and a meta's strips back out
static void op_meta_make(App* app) {
    Sequencer* q = app->scene.seq;
    int i = q ? seq_meta_make(q) : -1;
    if (i < 0) {
        app_set_status(app, "%s", TR("Selecione strips de imagem (sem som) cujos efeitos tenham as entradas também selecionadas"));
        return;
    }
    undo_push(app, N_("Fazer meta"));
}

static void op_meta_separate(App* app) {
    Sequencer* q = app->scene.seq;
    if (!q || q->active < 0 || q->active >= q->strip_count || q->strips[q->active].type != SEQ_TYPE_META) return;
    if (seq_meta_separate(q, q->active)) undo_push(app, N_("Separar a meta"));
}

static void op_mute(App* app, int mode) {
    Sequencer* q = app->scene.seq;
    if (q && seq_mute(q, mode)) undo_push(app, mode ? N_("Silenciar strips") : N_("Tirar o silêncio das strips"));
}

static void op_lock(App* app, bool lock) {
    Sequencer* q = app->scene.seq;
    if (q && seq_lock(q, lock)) undo_push(app, lock ? N_("Travar strips") : N_("Destravar strips"));
}

static void op_key_volume(App* app) {
    Sequencer* q = app->scene.seq;
    if (!q) return;
    int n = 0;
    for (int i = 0; i < q->strip_count; i++)
        if (q->strips[i].select) {
            seq_strip_key(&q->strips[i], q->strips[i].type == SEQ_TYPE_SOUND ? 0 : 2, app->scene.frame_current); // the opacity
            n++;
        }
    if (n) {
        seq_touch(q);
        undo_push(app, N_("Keyframe do volume / opacidade"));
    }
}

static void op_fades(App* app) {
    Sequencer* q = app->scene.seq;
    if (!q) return;
    float len = (float)(fps_of(app) * 0.5); // half a second
    int n = 0;
    for (int i = 0; i < q->strip_count; i++) {
        SeqStrip* t = &q->strips[i];
        if (!t->select) continue;
        float w = (float)(seq_strip_right(t) - seq_strip_left(t));
        t->fade_in = t->fade_out = fminf(len, w * 0.5f);
        n++;
    }
    if (n) {
        seq_touch(q);
        undo_push(app, N_("Fades de entrada e saída"));
    }
}

static void op_range_to_strips(App* app) {
    const Sequencer* q = app->scene.seq;
    double a, b;
    if (!q || !seq_bounds(q, &a, &b)) return;
    app->scene.frame_start = (int)floor(a);
    app->scene.frame_end = (int)ceil(b) - 1;
    if (app->scene.frame_end < app->scene.frame_start) app->scene.frame_end = app->scene.frame_start;
    undo_push(app, N_("Intervalo da cena pelas strips"));
}

static int active_channel(const App* app) {
    const Sequencer* q = app->scene.seq;
    if (q && q->active >= 0 && q->active < q->strip_count) return q->strips[q->active].channel;
    return 1;
}

// --- Menus -----------------------------------------------------------------------------------------------------------
static bool header_menu(const char* label, const char* popup) {
    igAlignTextToFramePadding();
    bool open = igIsPopupOpen_Str(popup, 0);
    if (igSelectable_Bool(label, open, ImGuiSelectableFlags_NoAutoClosePopups, V2(igCalcTextSize(label, NULL, true, -1).x, 0)))
        igOpenPopup_Str(popup, ImGuiPopupFlags_None);
    ImVec2_c mn = igGetItemRectMin();
    igSetNextWindowPos(V2(mn.x, igGetItemRectMax().y + 2), ImGuiCond_Appearing, V2(0, 0));
    igSameLine(0, 10 * ui_s());
    return igBeginPopup(popup, 0);
}

static void strip_menu_items(App* app) {
    Sequencer* q = app->scene.seq;
    bool any = false;
    for (int i = 0; q && i < q->strip_count && !any; i++) any = q->strips[i].select;
    if (ui_menu_item(ICON_SEQ_CUT, TR("Cortar no quadro atual"), KM_SEQ_CUT, false, q && q->strip_count)) op_cut(app, false);
    if (ui_menu_item(ICON_SEQ_CUT, TR("Cortar duro no quadro atual"), KM_SEQ_CUT_HARD, false, q && q->strip_count)) op_cut(app, true);
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_SEQ_DUPLICATE, false, any)) {
        int before = q->strip_count;
        if (seq_duplicate_selected(q)) {
            s_drag.duplicated = true;
            s_drag.dup_from = before;
            s_drag.area = ui_current_area();
            ImGuiIO* io = igGetIO_Nil();
            begin_xform(app, SEQX_MOVE, true, io->MousePos.x, io->MousePos.y);
        }
    }
    if (ui_menu_item(ICON_TRASH, TR("Excluir"), KM_SEQ_DELETE, false, any)) op_delete(app);
    igSeparator();
    bool meta_active = q && q->active >= 0 && q->active < q->strip_count && q->strips[q->active].type == SEQ_TYPE_META;
    if (ui_menu_item(ICON_NONE, TR("Fazer meta"), -1, false, any)) op_meta_make(app);
    if (ui_menu_item(ICON_NONE, TR("Separar a meta"), -1, false, meta_active)) op_meta_separate(app);
    igSeparator();
    if (ui_menu_item(ICON_SPEAKER_OFF, TR("Silenciar"), KM_SEQ_MUTE, false, any)) op_mute(app, 1);
    if (ui_menu_item(ICON_SPEAKER, TR("Tirar o silêncio"), KM_SEQ_UNMUTE, false, any)) op_mute(app, 0);
    if (ui_menu_item(ICON_SPEAKER_OFF, TR("Silenciar as não selecionadas"), KM_SEQ_MUTE_UNSELECTED, false, q && q->strip_count))
        op_mute(app, 2);
    if (ui_menu_item(ICON_LOCKED, TR("Travar"), KM_SEQ_LOCK, false, any)) op_lock(app, true);
    if (ui_menu_item(ICON_UNLOCKED, TR("Destravar"), KM_SEQ_UNLOCK, false, any)) op_lock(app, false);
    igSeparator();
    if (ui_menu_item(ICON_KEYFRAME_FILLED, TR("Keyframe do volume / opacidade no quadro atual"), KM_SEQ_INSERT_KEY, false, any)) op_key_volume(app);
    if (ui_menu_item(ICON_NONE, TR("Fades de entrada e saída (0,5 s)"), KM_SEQ_FADE, false, any)) op_fades(app);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Intervalo da cena pelas strips"), -1, false, q && q->strip_count)) op_range_to_strips(app);
    if (ui_menu_item(ICON_SOUND, TR("Renderizar áudio (mixdown)..."), -1, false, app_audio_has_sound(app))) app_audio_mixdown_dialog(app);
}

// Add > Movie / Image / Image Sequence: the file dialog, then the strip at the frame (Blender's Scale to Fit; a movie
// brings its sound)
static void add_media(App* app, double frame, int channel, int kind) {
    char path[1024] = "";
    const char* label = kind == SEQ_TYPE_MOVIE ? TR("Vídeos") : TR("Imagens");
    const char* ext = kind == SEQ_TYPE_MOVIE ? "mp4;mov;avi;mkv;webm;m4v;wmv;mpg;mpeg;mts;m2ts;ogv" : "png;jpg;jpeg;exr;hdr";
    if (!platform_file_dialog_ext(app->window, false, label, ext, path, sizeof path)) return;
    char err[192] = "";
    int i = kind == SEQ_TYPE_MOVIE ? seq_add_movie(&app->scene, path, channel, frame, true, SEQ_FIT_FIT, err, sizeof err)
                                   : seq_add_image(&app->scene, path, channel, frame, kind == -1, SEQ_FIT_FIT, err, sizeof err);
    if (i < 0) {
        app_set_status(app, TR("Não foi possível adicionar: %s"), TR(err));
        return;
    }
    undo_push(app, N_("Adicionar strip"));
    app_set_status(app, TR("Strip adicionada: %s"), app->scene.seq->strips[i].name);
}

static void add_visual(App* app, int type, double frame, int channel) {
    Sequencer* q = app_seq(app);
    if (!q) return;
    // Blender's 25 frames; a scene strip the scene's range
    double len = type == SEQ_TYPE_SCENE ? (double)(app->scene.frame_end - app->scene.frame_start + 1) : 25.0;
    int i = seq_strip_add_visual(q, type, channel, frame, len > 0.0 ? len : 25.0, NULL);
    if (i < 0) return;
    if (type == SEQ_TYPE_TEXT) snprintf(q->strips[i].vis.text, sizeof q->strips[i].vis.text, "%s", TR("Texto"));
    undo_push(app, N_("Adicionar strip"));
}

// Effect > ...: on the selected strips (two: the lower channel is the first input; one: the active one)
static int selected_inputs(const Sequencer* q, int* a, int* b) {
    *a = *b = -1;
    int n = 0;
    for (int i = 0; q && i < q->strip_count; i++) {
        if (!q->strips[i].select || !seq_type_is_visual(q->strips[i].type)) continue;
        if (n == 0) *a = i;
        else if (n == 1) *b = i;
        n++;
    }
    if (n >= 2 && q->strips[*b].channel < q->strips[*a].channel) {
        int t = *a;
        *a = *b;
        *b = t;
    }
    if (n == 1 && q->active >= 0 && q->strips[q->active].select) *a = q->active;
    return n;
}

static void add_effect(App* app, int type) {
    Sequencer* q = app_seq(app);
    if (!q) return;
    if (type == SEQ_TYPE_MULTICAM) { // no inputs: 25 frames at the playhead, above the active strip
        if (seq_strip_add_visual(q, type, active_channel(app) + 1, app->scene.frame_current, 25.0, NULL) >= 0)
            undo_push(app, N_("Adicionar efeito"));
        return;
    }
    int a, b;
    selected_inputs(q, &a, &b);
    int e = seq_effect_add(q, type, seq_type_inputs(type) >= 1 ? a : -1, seq_type_inputs(type) == 2 ? b : -1);
    if (e < 0) {
        app_set_status(app, "%s", seq_type_inputs(type) == 2 ? TR("Selecione duas strips de imagem para o efeito")
                                                             : TR("Selecione uma strip de imagem para o efeito"));
        return;
    }
    undo_push(app, N_("Adicionar efeito"));
}

static void add_menu_items(App* app, double frame, int channel) {
    if (ui_menu_item(ICON_SEQUENCER, TR("Filme..."), -1, false, true)) add_media(app, frame, channel, SEQ_TYPE_MOVIE);
    if (ui_menu_item(ICON_SOUND, TR("Som..."), KM_SEQ_ADD_SOUND, false, true)) app_audio_add_sound_dialog(app, channel, frame);
    if (ui_menu_item(ICON_EDITOR_IMAGE, TR("Imagem..."), -1, false, true)) add_media(app, frame, channel, SEQ_TYPE_IMAGE);
    if (ui_menu_item(ICON_EDITOR_IMAGE, TR("Sequência de imagens..."), -1, false, true)) add_media(app, frame, channel, -1);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Cor"), -1, false, true)) add_visual(app, SEQ_TYPE_COLOR, frame, channel);
    if (ui_menu_item(ICON_NONE, TR("Texto"), -1, false, true)) add_visual(app, SEQ_TYPE_TEXT, frame, channel);
    if (ui_menu_item(ICON_NONE, TR("Camada de ajuste"), -1, false, true)) add_visual(app, SEQ_TYPE_ADJUSTMENT, frame, channel);
    if (ui_menu_item(ICON_NONE, TR("Cena"), -1, false, true)) add_visual(app, SEQ_TYPE_SCENE, frame, channel);
    const Sequencer* q = app->scene.seq;
    int a, b, n = selected_inputs(q, &a, &b);
    if (ui_begin_menu(ICON_NONE, TR("Transição"), true)) {
        static const int k[] = { SEQ_TYPE_CROSS, SEQ_TYPE_GAMMA_CROSS, SEQ_TYPE_WIPE };
        for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
            if (ui_menu_item(ICON_NONE, TR(seq_type_label(k[i])), -1, false, n >= 2)) add_effect(app, k[i]);
        igEndMenu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Efeito"), true)) {
        static const int k2[] = { SEQ_TYPE_ADD, SEQ_TYPE_SUBTRACT, SEQ_TYPE_MULTIPLY, SEQ_TYPE_ALPHA_OVER,
                                  SEQ_TYPE_ALPHA_UNDER, SEQ_TYPE_COLOR_MIX };
        for (size_t i = 0; i < sizeof k2 / sizeof k2[0]; i++)
            if (ui_menu_item(ICON_NONE, TR(seq_type_label(k2[i])), -1, false, n >= 2)) add_effect(app, k2[i]);
        igSeparator();
        static const int k1[] = { SEQ_TYPE_GLOW, SEQ_TYPE_BLUR, SEQ_TYPE_SPEED };
        for (size_t i = 0; i < sizeof k1 / sizeof k1[0]; i++)
            if (ui_menu_item(ICON_NONE, TR(seq_type_label(k1[i])), -1, false, n >= 1)) add_effect(app, k1[i]);
        if (ui_menu_item(ICON_NONE, TR(seq_type_label(SEQ_TYPE_MULTICAM)), -1, false, true)) add_effect(app, SEQ_TYPE_MULTICAM);
        igEndMenu();
    }
}

// --- Side panel --------------------------------------------------------------------------------------------------------
static bool key_button(const char* id, const FCurve* c, double frame) {
    int k = c->count ? fcurve_find_key(c, (float)frame) : -1;
    float h = igGetFrameHeight();
    bool on = k >= 0;
    bool pressed = ui_icon_button_ex(id, on ? ICON_KEYFRAME_FILLED : ICON_KEYFRAME, on, NULL, h, h, icon_size(), g_theme.widget,
                                     COL32(190, 160, 40, 255));
    ui_tooltip(on ? TR("Remover o keyframe do quadro atual") : TR("Inserir um keyframe no quadro atual"), -1);
    return pressed;
}

// A keyable value: the field (yellow on a keyed frame, green when animated, as Blender) and the key button.
static bool keyable(App* app, SeqStrip* t, int which, const char* label, float lo, float hi, const char* fmt) {
    FCurve* c = which == 2 ? &t->vis.opacity_curve : which ? &t->pan_curve : &t->volume_curve; // 2: the opacity
    double frame = app->scene.frame_current;
    float v = which == 2 ? (c->count ? fcurve_eval(c, (float)frame) : t->vis.opacity)
                         : which ? seq_strip_pan_at(t, frame) : seq_strip_volume_at(t, frame);
    bool animated = c->count > 0, on_key = animated && fcurve_find_key(c, (float)frame) >= 0;
    int pushed = 0;
    if (animated) {
        igPushStyleColor_U32(ImGuiCol_FrameBg, on_key ? COL32(140, 120, 30, 255) : COL32(50, 110, 50, 255));
        pushed = 1;
    }
    float pad = igGetFrameHeight() + 4.0f * ui_s();
    ui_panel_push_pad(pad);
    bool changed = ui_prop_slider_float(label, &v, lo, hi, fmt);
    bool edited = ui_prop_edited();
    ui_panel_pop_pad(pad);
    if (pushed) igPopStyleColor(1);
    igSameLine(0, 4 * ui_s());
    char id[32];
    snprintf(id, sizeof id, "##key%d", which);
    bool toggled = key_button(id, c, frame);
    if (changed) {
        if (animated) { // an animated value keys the frame (as auto-keying would)
            if (!c->prop[0]) fcurve_init(c, "", CH_PROP, which == 2 ? "blend_alpha" : which ? "pan" : "volume");
            fcurve_insert(c, (float)frame, v);
        } else if (which == 2) {
            t->vis.opacity = v;
        } else if (which) {
            t->pan = v;
        } else {
            t->volume = v;
        }
        seq_touch(app->scene.seq);
    }
    if (toggled) {
        int k = fcurve_find_key(c, (float)frame);
        if (k >= 0) fcurve_delete_key(c, k);
        else seq_strip_key(t, which, frame);
        seq_touch(app->scene.seq);
        undo_push(app, k >= 0 ? N_("Remover keyframe") : N_("Inserir keyframe"));
    }
    return edited;
}

// The panels of a picture strip (Blender's Strip tab: Compositing, Transform, Crop, Color and its type's settings).
// Returns true when an edit ended (an undo step).
static bool visual_panels(App* app, SeqStrip* t) {
    Sequencer* q = app->scene.seq;
    SeqVisual* v = &t->vis;
    bool edited = false, changed = false;
#define SEQ_EDIT(expr)              \
    do {                            \
        changed |= (expr);          \
        edited |= ui_prop_edited(); \
    } while (0)
    if (ui_panel_begin("seq_comp", TR("Composição"), true, NULL)) {
        const char* modes[SEQ_BLEND_COUNT];
        for (int i = 0; i < SEQ_BLEND_COUNT; i++) modes[i] = TR(seq_blend_label(i));
        SEQ_EDIT(ui_prop_combo(TR("Mistura"), &v->blend, modes, SEQ_BLEND_COUNT));
        edited |= keyable(app, t, 2, TR("Opacidade"), 0.0f, 1.0f, "%.3f");
        SEQ_EDIT(ui_prop_float(TR("Fade de entrada"), &t->fade_in, 0.1f, 0.0f, 100000.0f, TR("%.1f quadros")));
        SEQ_EDIT(ui_prop_float(TR("Fade de saída"), &t->fade_out, 0.1f, 0.0f, 100000.0f, TR("%.1f quadros")));
        ui_panel_end();
    }
    if (ui_panel_begin("seq_xform", TR("Transformação"), true, NULL)) {
        SEQ_EDIT(ui_prop_float(TR("Posição X"), &v->offset[0], 1.0f, -100000.0f, 100000.0f, "%.0f px"));
        SEQ_EDIT(ui_prop_float(TR("Posição Y"), &v->offset[1], 1.0f, -100000.0f, 100000.0f, "%.0f px"));
        SEQ_EDIT(ui_prop_float(TR("Escala X"), &v->scale[0], 0.005f, -100.0f, 100.0f, "%.3f"));
        SEQ_EDIT(ui_prop_float(TR("Escala Y"), &v->scale[1], 0.005f, -100.0f, 100.0f, "%.3f"));
        SEQ_EDIT(ui_prop_float(TR("Rotação"), &v->rotation, 0.5f, -36000.0f, 36000.0f, "%.1f°"));
        SEQ_EDIT(ui_prop_float(TR("Origem X"), &v->origin[0], 0.005f, -10.0f, 10.0f, "%.3f"));
        SEQ_EDIT(ui_prop_float(TR("Origem Y"), &v->origin[1], 0.005f, -10.0f, 10.0f, "%.3f"));
        SEQ_EDIT(ui_prop_check(TR("Espelhar X"), &v->flip_x));
        SEQ_EDIT(ui_prop_check(TR("Espelhar Y"), &v->flip_y));
        if (t->type == SEQ_TYPE_MOVIE || t->type == SEQ_TYPE_IMAGE) {
            static int fit = SEQ_FIT_FIT;
            const char* fits[SEQ_FIT_COUNT] = { TR("Ajustar"), TR("Preencher"), TR("Esticar"), TR("Tamanho original") };
            ui_prop_combo(TR("Ajuste"), &fit, fits, SEQ_FIT_COUNT);
            ui_prop_label("");
            if (ui_button(TR("Ajustar à tela"), ICON_NONE, 0)) { // Blender's Strip > Image Transform > Scale To ...
                int w = 0, h = 0;
                if (t->type == SEQ_TYPE_MOVIE || v->media_kind == VIDEO_SEQUENCE) {
                    const VideoInfo* in = video_info(v->path, t->type == SEQ_TYPE_MOVIE ? VIDEO_MOVIE : VIDEO_SEQUENCE);
                    if (in) w = in->width, h = in->height;
                } else {
                    const TlImage* im = image_cache_get(v->path);
                    if (im) w = im->width, h = im->height;
                }
                if (w > 0 && h > 0) {
                    seq_fit_scale(&app->scene, fit, w, h, v->scale);
                    v->offset[0] = v->offset[1] = 0.0f;
                    changed = edited = true;
                }
            }
        }
        ui_panel_end();
    }
    if (ui_panel_begin("seq_crop", TR("Cortar"), false, NULL)) {
        SEQ_EDIT(ui_prop_int(TR("Esquerda"), &v->crop[0], 0.2f, 0, 100000, "%d px"));
        SEQ_EDIT(ui_prop_int(TR("Direita"), &v->crop[1], 0.2f, 0, 100000, "%d px"));
        SEQ_EDIT(ui_prop_int(TR("Topo"), &v->crop[2], 0.2f, 0, 100000, "%d px"));
        SEQ_EDIT(ui_prop_int(TR("Base"), &v->crop[3], 0.2f, 0, 100000, "%d px"));
        ui_panel_end();
    }
    if (ui_panel_begin("seq_color", TR("Cor"), true, NULL)) {
        if (t->type == SEQ_TYPE_COLOR) SEQ_EDIT(ui_prop_color(TR("Cor"), v->color));
        SEQ_EDIT(ui_prop_slider_float(TR("Saturação"), &v->saturation, 0.0f, 20.0f, "%.3f"));
        SEQ_EDIT(ui_prop_float(TR("Multiplicar"), &v->multiply, 0.005f, 0.0f, 20.0f, "%.3f"));
        if (t->type == SEQ_TYPE_MOVIE || t->type == SEQ_TYPE_IMAGE) SEQ_EDIT(ui_prop_check(TR("Inverter os quadros"), &v->reverse));
        ui_panel_end();
    }
    if ((t->type == SEQ_TYPE_MOVIE || t->type == SEQ_TYPE_IMAGE) && ui_panel_begin("seq_source", TR("Origem"), true, NULL)) {
        ui_prop_label(TR("Arquivo"));
        igTextWrapped("%s", v->path);
        if (t->type == SEQ_TYPE_MOVIE) {
            const VideoInfo* in = video_info(v->path, VIDEO_MOVIE);
            if (in && in->kind == VIDEO_MOVIE) {
                ui_prop_label(TR("Formato"));
                igText(TR("%d x %d, %.3f fps, %d quadros (%s)"), in->width, in->height, in->fps, in->frame_count, in->codec);
            } else if (in) {
                ui_prop_label("");
                igTextColored(V4(1, 0.4f, 0.3f, 1), "%s", in->error);
            }
        } else if (v->media_kind == VIDEO_SEQUENCE) {
            ui_prop_label(TR("Sequência"));
            igText(TR("quadros %d a %.0f"), v->media_first, v->media_first + t->len - 1.0);
        }
        ui_panel_end();
    }
    if (t->type == SEQ_TYPE_TEXT && ui_panel_begin("seq_text", TR("Texto"), true, NULL)) {
        igPushStyleColor_U32(ImGuiCol_FrameBg, g_theme.widget_dark);
        if (igInputTextMultiline("##seqtext", v->text, sizeof v->text, V2(-1, igGetTextLineHeight() * 4), 0, NULL, NULL))
            changed = true;
        edited |= igIsItemDeactivatedAfterEdit();
        igPopStyleColor(1);
        SEQ_EDIT(ui_prop_color(TR("Cor do texto"), v->color));
        SEQ_EDIT(ui_prop_float(TR("Tamanho"), &v->font_size, 0.5f, 1.0f, 2000.0f, "%.0f px"));
        SEQ_EDIT(ui_prop_float(TR("Local X"), &v->location[0], 0.002f, -2.0f, 3.0f, "%.3f"));
        SEQ_EDIT(ui_prop_float(TR("Local Y"), &v->location[1], 0.002f, -2.0f, 3.0f, "%.3f"));
        const char* ax[3] = { TR("Esquerda"), TR("Centro"), TR("Direita") };
        const char* ay[3] = { TR("Topo"), TR("Centro"), TR("Base") };
        SEQ_EDIT(ui_prop_combo(TR("Âncora X"), &v->anchor_x, ax, 3));
        SEQ_EDIT(ui_prop_combo(TR("Âncora Y"), &v->anchor_y, ay, 3));
        SEQ_EDIT(ui_prop_slider_float(TR("Largura da quebra"), &v->wrap_width, 0.0f, 1.0f, "%.3f"));
        SEQ_EDIT(ui_prop_check(TR("Sombra"), &v->shadow));
        if (v->shadow) SEQ_EDIT(ui_prop_color(TR("Cor da sombra"), v->shadow_color));
        SEQ_EDIT(ui_prop_check(TR("Caixa"), &v->box));
        if (v->box) {
            SEQ_EDIT(ui_prop_color(TR("Cor da caixa"), v->box_color));
            SEQ_EDIT(ui_prop_slider_float(TR("Margem da caixa"), &v->box_margin, 0.0f, 0.2f, "%.3f"));
        }
        ui_panel_end();
    }
    if (t->type == SEQ_TYPE_SCENE && ui_panel_begin("seq_scene", TR("Cena"), true, NULL)) {
        // the camera: the scene's own ("") or a camera object by name
        int ncam = 0, cur = 0;
        const char* names[65];
        names[ncam++] = TR("Câmera da cena");
        for (int o = 0; o < app->scene.object_count && ncam < 65; o++) {
            if (app->scene.objects[o].type != OBJ_CAMERA) continue;
            if (!strcmp(app->scene.objects[o].name, v->camera)) cur = ncam;
            names[ncam++] = app->scene.objects[o].name;
        }
        if (ui_prop_combo(TR("Câmera"), &cur, names, ncam)) {
            snprintf(v->camera, sizeof v->camera, "%s", cur > 0 ? names[cur] : "");
            changed = edited = true;
        }
        const char* in[2] = { TR("Câmera"), TR("Sequenciador") };
        SEQ_EDIT(ui_prop_combo(TR("Entrada"), &v->scene_input, in, 2));
        igTextDisabled("%s", TR("A prévia do sequenciador ainda não desenha a cena."));
        ui_panel_end();
    }
    if (t->type == SEQ_TYPE_META && t->meta && ui_panel_begin("seq_meta", TR("Strip meta"), true, NULL)) {
        igText(TR("%d strips dentro"), t->meta->strip_count);
        ui_panel_end();
    }
    if (seq_type_is_effect(t->type) && ui_panel_begin("seq_effect", TR("Efeito"), true, NULL)) {
        int need = seq_type_inputs(t->type);
        for (int k = 0; k < need; k++) {
            int in = k ? v->input2 : v->input1;
            ui_prop_label(k ? TR("Entrada 2") : TR("Entrada 1"));
            igText("%s", in >= 0 && in < q->strip_count ? q->strips[in].name : TR("(nenhuma)"));
        }
        if (need == 2 && ui_button(TR("Trocar as entradas"), ICON_NONE, 0)) { // Blender's Swap Inputs
            int x = v->input1;
            v->input1 = v->input2;
            v->input2 = x;
            changed = edited = true;
        }
        bool transition = t->type == SEQ_TYPE_CROSS || t->type == SEQ_TYPE_GAMMA_CROSS || t->type == SEQ_TYPE_WIPE;
        if (need == 2) {
            SEQ_EDIT(ui_prop_check(transition ? TR("Fade pelo tempo") : TR("Fator padrão"), &v->default_fade));
            if (!v->default_fade) SEQ_EDIT(ui_prop_slider_float(TR("Fator"), &v->effect_fac, 0.0f, 1.0f, "%.3f"));
        }
        if (t->type == SEQ_TYPE_WIPE) {
            const char* wt[SEQ_WIPE_COUNT] = { TR("Único"), TR("Duplo"), TR("Íris"), TR("Relógio") };
            SEQ_EDIT(ui_prop_combo(TR("Tipo"), &v->wipe_type, wt, SEQ_WIPE_COUNT));
            SEQ_EDIT(ui_prop_float(TR("Ângulo"), &v->wipe_angle, 0.5f, -90.0f, 90.0f, "%.1f°"));
            SEQ_EDIT(ui_prop_slider_float(TR("Desfoque da borda"), &v->wipe_blur, 0.0f, 1.0f, "%.3f"));
            SEQ_EDIT(ui_prop_check(TR("Para fora"), &v->wipe_out));
        } else if (t->type == SEQ_TYPE_COLOR_MIX) {
            const char* modes[SEQ_BLEND_COUNT];
            for (int i = 0; i < SEQ_BLEND_COUNT; i++) modes[i] = TR(seq_blend_label(i));
            SEQ_EDIT(ui_prop_combo(TR("Modo"), &v->mix_blend, modes, SEQ_BLEND_COUNT));
            SEQ_EDIT(ui_prop_slider_float(TR("Fator da mistura"), &v->mix_factor, 0.0f, 1.0f, "%.3f"));
        } else if (t->type == SEQ_TYPE_GLOW) {
            SEQ_EDIT(ui_prop_slider_float(TR("Limiar"), &v->glow_threshold, 0.0f, 1.0f, "%.3f"));
            SEQ_EDIT(ui_prop_slider_float(TR("Limite"), &v->glow_clamp, 0.0f, 1.0f, "%.3f"));
            SEQ_EDIT(ui_prop_float(TR("Intensidade"), &v->glow_boost, 0.01f, 0.0f, 10.0f, "%.2f"));
            SEQ_EDIT(ui_prop_float(TR("Distância do desfoque"), &v->glow_size, 0.05f, 0.5f, 20.0f, "%.2f"));
            SEQ_EDIT(ui_prop_check(TR("Só o brilho"), &v->glow_only));
        } else if (t->type == SEQ_TYPE_BLUR) {
            SEQ_EDIT(ui_prop_float(TR("Tamanho X"), &v->blur_size[0], 0.2f, 0.0f, 1000.0f, "%.1f px"));
            SEQ_EDIT(ui_prop_float(TR("Tamanho Y"), &v->blur_size[1], 0.2f, 0.0f, 1000.0f, "%.1f px"));
        } else if (t->type == SEQ_TYPE_SPEED) {
            SEQ_EDIT(ui_prop_float(TR("Velocidade"), &v->speed_factor, 0.01f, -100.0f, 100.0f, "%.3f x"));
        } else if (t->type == SEQ_TYPE_MULTICAM) {
            ui_next_limits(UI_HARD_RANGE);
            SEQ_EDIT(ui_prop_int(TR("Canal mostrado"), &v->multicam_source, 0.1f, 1, SEQ_MAX_CHANNELS, "%d"));
        }
        ui_panel_end();
    }
#undef SEQ_EDIT
    if (changed) {
        seq_effects_update(q);
        seq_touch(q);
    }
    return edited;
}

static void strip_panel(App* app, SeqStrip* t) {
    Sequencer* q = app->scene.seq;
    bool edited = false;
    if (ui_panel_begin("seq_strip", TR("Strip"), true, NULL)) {
        char name[SEQ_NAME_LEN];
        snprintf(name, sizeof name, "%s", t->name);
        if (ui_prop_text(TR("Nome"), name, sizeof name) && name[0]) {
            char unique[SEQ_NAME_LEN];
            seq_strip_unique_name(q, name, (int)(t - q->strips), unique, sizeof unique);
            snprintf(t->name, sizeof t->name, "%s", unique);
        }
        edited |= ui_prop_edited();
        int ch = t->channel;
        ui_next_limits(UI_HARD_RANGE); // the channels
        if (ui_prop_int(TR("Canal"), &ch, 0.1f, 1, SEQ_MAX_CHANNELS, "%d")) {
            t->channel = ch;
            seq_touch(q);
        }
        edited |= ui_prop_edited();
        ui_prop_check(TR("Silenciada"), &t->mute);
        edited |= ui_prop_edited();
        ui_prop_check(TR("Travada"), &t->lock);
        edited |= ui_prop_edited();
        ui_panel_end();
    }
    if (ui_panel_begin("seq_time", TR("Tempo"), true, NULL)) {
        float start = (float)t->start, os = (float)t->offs_start, oe = (float)t->offs_end;
        if (ui_prop_float(TR("Início do conteúdo"), &start, 0.1f, -1048574.0f, 1048574.0f, "%.0f")) {
            double d = floor(start + 0.5) - t->start;
            t->start += d;
            FCurve* c[3] = { &t->volume_curve, &t->pan_curve, &t->vis.opacity_curve };
            for (int a = 0; a < 3; a++)
                for (int k = 0; k < c[a]->count; k++) {
                    c[a]->keys[k].frame += (float)d;
                    c[a]->keys[k].lx += (float)d;
                    c[a]->keys[k].rx += (float)d;
                }
            seq_touch(q);
        }
        edited |= ui_prop_edited();
        if (ui_prop_float(TR("Aparar o início"), &os, 0.1f, 0.0f, (float)(t->len - t->offs_end - 1.0), "%.0f")) {
            t->offs_start = floor(os + 0.5);
            seq_touch(q);
        }
        edited |= ui_prop_edited();
        if (ui_prop_float(TR("Aparar o fim"), &oe, 0.1f, 0.0f, (float)(t->len - t->offs_start - 1.0), "%.0f")) {
            t->offs_end = floor(oe + 0.5);
            seq_touch(q);
        }
        edited |= ui_prop_edited();
        double fps = fps_of(app);
        double l = seq_strip_left(t), r = seq_strip_right(t);
        ui_prop_label(TR("Visível"));
        igText(TR("%.0f - %.0f (%.0f quadros, %.2f s)"), l, r - 1.0, r - l, (r - l) / fps);
        ui_prop_label(TR("Conteúdo"));
        igText(TR("%.0f quadros (pula %.0f)"), t->len, t->content_start);
        ui_panel_end();
    }
    if (t->type != SEQ_TYPE_SOUND) {
        edited |= visual_panels(app, t);
    } else if (ui_panel_begin("seq_sound", TR("Som"), true, NULL)) {
        edited |= keyable(app, t, 0, TR("Volume"), 0.0f, 2.0f, "%.3f");
        edited |= keyable(app, t, 1, TR("Pan"), -1.0f, 1.0f, "%.2f");
        if (ui_prop_float(TR("Fade de entrada"), &t->fade_in, 0.1f, 0.0f, 100000.0f, TR("%.1f quadros"))) seq_touch(q);
        edited |= ui_prop_edited();
        if (ui_prop_float(TR("Fade de saída"), &t->fade_out, 0.1f, 0.0f, 100000.0f, TR("%.1f quadros"))) seq_touch(q);
        edited |= ui_prop_edited();
        if (ui_prop_float(TR("Deslocamento do som"), &t->sound_offset, 0.001f, -3600.0f, 3600.0f, "%.3f s")) seq_touch(q);
        edited |= ui_prop_edited();
        const SeqSound* sd = &q->sounds[t->sound];
        ui_prop_label(TR("Arquivo"));
        igTextWrapped("%s", sd->path);
        AudioSound* a = audio_sound_acquire(sd->path);
        if (a) {
            ui_prop_label(TR("Formato"));
            if (a->state == AUDIO_SOUND_READY)
                igText(TR("%s, %d Hz, %d canal(is), %.2f s"), a->codec, a->src_rate, a->src_channels, a->duration);
            else if (a->state == AUDIO_SOUND_LOADING)
                igTextUnformatted(TR("Carregando..."), NULL);
            else
                igTextColored(V4(1, 0.4f, 0.3f, 1), "%s", TR(a->error));
        }
        audio_sound_release(a);
        if (ui_button(TR("Trocar o arquivo..."), ICON_FILE_OPEN, 0)) {
            char path[1024];
            snprintf(path, sizeof path, "%s", sd->path);
            if (platform_file_dialog_ext(app->window, false, TR("Arquivos de som"), audio_file_extensions(), path, sizeof path)) {
                int k = seq_sound_add(q, path);
                if (k >= 0) {
                    t = &q->strips[q->active >= 0 ? q->active : 0];
                    t->sound = k;
                    t->len_pending = true;
                    seq_sound_remove_unused(q);
                    undo_push(app, N_("Trocar o som"));
                }
            }
        }
        ui_panel_end();
    }
    if (edited) undo_push(app, N_("Propriedades da strip"));
}

static void audio_panel(App* app) {
    Sequencer* q = app_seq(app);
    if (!q) return;
    bool edited = false;
    if (ui_panel_begin("seq_scene_audio", TR("Áudio da cena"), true, NULL)) {
        if (ui_prop_slider_float(TR("Volume"), &q->volume, 0.0f, 2.0f, "%.3f")) seq_touch(q);
        edited |= ui_prop_edited();
        if (ui_prop_check(TR("Mudo"), &q->mute)) seq_touch(q);
        edited |= ui_prop_edited();
        ui_prop_check(TR("Scrubbing"), &q->scrub);
        edited |= ui_prop_edited();
        static const char* syncs[SEQ_SYNC_COUNT] = { N_("Sincronizar com o áudio"), N_("Pular quadros"),
                                                     N_("Reproduzir todos os quadros") };
        const char* tr_syncs[SEQ_SYNC_COUNT] = { TR(syncs[0]), TR(syncs[1]), TR(syncs[2]) };
        if (ui_prop_combo(TR("Sincronia"), &q->sync, tr_syncs, SEQ_SYNC_COUNT)) app->play_every_frame = q->sync == SEQ_SYNC_NONE;
        edited |= ui_prop_edited();
        ui_prop_check(TR("Forma de onda na linha do tempo"), &q->timeline_waveform);
        edited |= ui_prop_edited();
        ui_panel_end();
    }
    if (ui_panel_begin("seq_device", TR("Saída de áudio"), true, NULL)) {
        AudioDeviceStatus st;
        audio_device_status(&st);
        ui_prop_label(TR("Dispositivo"));
        igTextWrapped("%s", st.hardware ? st.name : TR("Nenhum (dispositivo nulo: sem som, o mesmo relógio)"));
        ui_prop_label(TR("Mixagem"));
        igText(TR("%d Hz, buffer de %d amostras"), st.rate, st.buffer_frames);
        ui_prop_label(TR("Mixer"));
        static const char* const states[3] = { N_("parado"), N_("tocando"), N_("scrub") };
        igText("%s, %.3f s", TR(states[st.state >= 0 && st.state < 3 ? st.state : 0]),
               st.rate ? (double)st.position / st.rate : 0.0);
        // the level meters
        for (int c = 0; c < 2; c++) {
            ui_prop_label(c ? TR("Direita") : TR("Esquerda"));
            ImVec2_c p = igGetCursorScreenPos();
            float w = igGetContentRegionAvail().x - 4 * ui_s(), h = igGetFrameHeight() * 0.5f;
            float db = st.peak[c] > 1e-5f ? 20.0f * log10f(st.peak[c]) : -60.0f;
            float k = fmaxf(0.0f, fminf(1.0f, (db + 60.0f) / 60.0f));
            ImDrawList* dl = igGetWindowDrawList();
            ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), g_theme.widget_dark, 2, 0);
            ImDrawList_AddRectFilled(dl, p, V2(p.x + w * k, p.y + h), db > -3.0f ? COL32(220, 80, 60, 255) : COL32(80, 190, 110, 255), 2, 0);
            igDummy(V2(w, h));
        }
        if (st.underruns) {
            ui_prop_label(TR("Falhas"));
            igText("%d", st.underruns);
        }
        ui_panel_end();
    }
    if (ui_panel_begin("seq_mixdown", TR("Exportar"), true, NULL)) {
        OutputSettings* o = &app->scene.render.out;
        static const int rates[5] = { 22050, 32000, 44100, 48000, 96000 };
        int ri = 3;
        for (int i = 0; i < 5; i++)
            if (o->audio_mixrate == rates[i]) ri = i;
        const char* rl[5] = { "22050 Hz", "32000 Hz", "44100 Hz", "48000 Hz", "96000 Hz" };
        if (ui_prop_combo(TR("Taxa"), &ri, rl, 5)) o->audio_mixrate = rates[ri];
        edited |= ui_prop_edited();
        int chi = o->audio_channels == 1 ? 0 : 1;
        const char* cl[2] = { TR("Mono"), TR("Estéreo") };
        if (ui_prop_combo(TR("Canais"), &chi, cl, 2)) o->audio_channels = chi ? 2 : 1;
        edited |= ui_prop_edited();
        if (ui_button(TR("Renderizar áudio (WAV)..."), ICON_SOUND, 0)) app_audio_mixdown_dialog(app);
        ui_tooltip(TR("O mixdown do intervalo da cena num arquivo WAV (o vídeo do Ctrl+F12 já leva o som)"), -1);
        ui_panel_end();
    }
    if (edited) undo_push(app, N_("Áudio da cena"));
}

// --- The editor --------------------------------------------------------------------------------------------------------

// The strip colors by type (Blender's theme: sound teal, movie blue, image purple, color yellow, text orange, effects
// red, adjustment layers grey), and lighter when selected
static ImU32 strip_color(int type, bool selected) {
    static const ImU32 k[][2] = {
        { COL32(48, 146, 140, 255), COL32(70, 186, 178, 255) },  { COL32(64, 112, 172, 255), COL32(96, 150, 214, 255) },
        { COL32(122, 86, 156, 255), COL32(160, 120, 198, 255) }, { COL32(170, 150, 74, 255), COL32(212, 190, 104, 255) },
        { COL32(176, 112, 70, 255), COL32(214, 148, 100, 255) }, { COL32(120, 120, 120, 255), COL32(160, 160, 160, 255) },
        { COL32(160, 78, 88, 255), COL32(204, 112, 122, 255) },  { COL32(98, 150, 80, 255), COL32(132, 190, 110, 255) },
        { COL32(84, 92, 112, 255), COL32(118, 128, 152, 255) },
    };
    int i = type == SEQ_TYPE_SOUND ? 0 : type <= SEQ_TYPE_ADJUSTMENT ? type : type == SEQ_TYPE_SCENE ? 7 : type == SEQ_TYPE_META ? 8 : 6;
    return k[i][selected ? 1 : 0];
}

static void draw_strip(App* app, ImDrawList* dl, const SeqMap* m, const SeqView* v, int i, int hover_i, int hover_part) {
    const Sequencer* q = app->scene.seq;
    const SeqStrip* t = &q->strips[i];
    float sc = ui_s();
    double fps = fps_of(app);
    float xa = mx_of(m, seq_strip_left(t)), xb = mx_of(m, seq_strip_right(t));
    float yb = y_of(m, (float)t->channel) - 2.0f * sc, ya = y_of(m, (float)t->channel + 1.0f) + 2.0f * sc;
    if (xb < m->x0 || xa > m->x1 || ya > m->y1 || yb < m->y0) return;
    bool sound = t->type == SEQ_TYPE_SOUND;
    bool audible = !t->mute && (sound ? seq_channel_audible(q, t->channel) : !q->channels[t->channel].mute);
    ImU32 body = strip_color(t->type, t->select);
    if (!audible) body = theme_with_alpha(body, 0.45f);
    ImDrawList_AddRectFilled(dl, V2(xa, ya), V2(xb, yb), theme_with_alpha(body, t->mute ? 0.5f : 1.0f), 3 * sc, 0);
    // the trimmed content, faint, so the handles show how far it reaches (soft cuts)
    float ca = mx_of(m, t->start), cb = mx_of(m, t->start + t->len);
    if (t->select && (ca < xa - 1 || cb > xb + 1)) {
        ImDrawList_AddRectFilled(dl, V2(fmaxf(ca, m->x0), yb - 3 * sc), V2(fminf(xa, m->x1), yb), COL32(48, 146, 140, 90), 0, 0);
        ImDrawList_AddRectFilled(dl, V2(fmaxf(xb, m->x0), yb - 3 * sc), V2(fminf(cb, m->x1), yb), COL32(48, 146, 140, 90), 0, 0);
    }
    float lh = igGetTextLineHeight();
    float text_h = (yb - ya) > lh * 2.2f ? lh + 2 * sc : 0.0f;
    ImDrawList_PushClipRect(dl, V2(fmaxf(xa, m->x0), fmaxf(ya, m->y0)), V2(fminf(xb, m->x1), fminf(yb, m->y1)), true);
    if (sound && v->waveforms) {
        AudioSound* snd = audio_sound_acquire(q->sounds[t->sound].path);
        if (snd && snd->state == AUDIO_SOUND_READY)
            draw_wave(dl, t, snd, m, fmaxf(xa, m->x0), fminf(xb, m->x1), ya + text_h, yb - 1 * sc, fps, COL32(20, 50, 48, 200),
                      COL32(10, 30, 28, 230), true);
        else if (snd && snd->state == AUDIO_SOUND_ERROR)
            ImDrawList_AddText_Vec2(dl, V2(xa + 4 * sc, yb - lh - 2 * sc), COL32(255, 130, 110, 255), TR(snd->error), NULL);
        audio_sound_release(snd);
    }
    if (t->len_pending) { // the sound is loading: diagonal stripes
        for (float x = xa - (yb - ya); x < xb; x += 8 * sc)
            ImDrawList_AddLine(dl, V2(x, yb), V2(x + (yb - ya), ya), COL32(255, 255, 255, 40), 2 * sc);
    }
    // the gain: volume x fades as a line (1 at three quarters of the height, Blender draws the fades this way)
    if (!sound && t->type == SEQ_TYPE_COLOR) { // the color itself, a band at the bottom
        const float* c = t->vis.color;
        ImDrawList_AddRectFilled(dl, V2(xa, yb - 5 * sc), V2(xb, yb), COL32((int)(c[0] * 255), (int)(c[1] * 255), (int)(c[2] * 255), 255), 0, 0);
    }
    bool gain = sound ? (t->fade_in > 0 || t->fade_out > 0 || t->volume_curve.count || t->volume != 1.0f)
                      : (t->fade_in > 0 || t->fade_out > 0 || t->vis.opacity_curve.count || t->vis.opacity != 1.0f);
    if (gain) {
        float gy0 = yb - 1.0f, gh = (yb - (ya + text_h)) * 0.75f;
        ImVec2_c prev = V2(0, 0);
        for (float x = fmaxf(xa, m->x0); x <= fminf(xb, m->x1) + 0.5f; x += 3.0f) {
            double f = f_of(m, x);
            float g = sound ? seq_strip_volume_at(t, f) * seq_strip_fade_at(t, f) : seq_strip_opacity_at(t, f);
            ImVec2_c p = V2(x, gy0 - fminf(g, 1.33f) * gh);
            if (x > fmaxf(xa, m->x0)) ImDrawList_AddLine(dl, prev, p, COL32(255, 225, 120, 210), 1.5f * sc);
            prev = p;
        }
    }
    // keys of the volume / pan
    const FCurve* cs[2] = { sound ? &t->volume_curve : &t->vis.opacity_curve, &t->pan_curve };
    for (int a = 0; a < 2; a++)
        for (int k = 0; k < cs[a]->count; k++) {
            float kx = mx_of(m, cs[a]->keys[k].frame), ky = yb - 5 * sc - a * 8 * sc, r = 3.5f * sc;
            ImDrawList_AddQuadFilled(dl, V2(kx, ky - r), V2(kx + r, ky), V2(kx, ky + r), V2(kx - r, ky),
                                     a ? COL32(180, 220, 255, 230) : COL32(255, 230, 120, 230));
        }
    if (yb - ya >= lh + 2 * sc) { // its own line when tall, else over the waveform (as Blender)
        char label[160];
        double secs = (seq_strip_right(t) - seq_strip_left(t)) / fps;
        char inputs[140] = "";
        if (seq_type_is_effect(t->type) && t->vis.input1 >= 0 && t->vis.input1 < q->strip_count) // "Cruzar: A > B"
            snprintf(inputs, sizeof inputs, ": %s%s%s", q->strips[t->vis.input1].name, t->vis.input2 >= 0 ? " > " : "",
                     t->vis.input2 >= 0 && t->vis.input2 < q->strip_count ? q->strips[t->vis.input2].name : "");
        snprintf(label, sizeof label, "%s%s | %.2f s%s", t->name, inputs, secs, t->mute ? TR(" (mudo)") : "");
        ImDrawList_AddText_Vec2(dl, V2(xa + 5 * sc, ya + 1 * sc), t->select ? COL32(0, 0, 0, 255) : COL32(235, 245, 245, 255),
                                label, NULL);
    }
    if (t->lock) // Blender's locked strips: hatched
        for (float x = xa - (yb - ya); x < xb; x += 6 * sc)
            ImDrawList_AddLine(dl, V2(x, yb), V2(x + (yb - ya), ya), COL32(0, 0, 0, 60), 1.0f);
    ImDrawList_PopClipRect(dl);
    // handles
    float hw = fminf(7.0f * sc, (xb - xa) / 3.0f);
    bool hl = (hover_i == i && hover_part == HIT_LEFT) || (t->select && t->select_left);
    bool hr = (hover_i == i && hover_part == HIT_RIGHT) || (t->select && t->select_right);
    if (hl) ImDrawList_AddRectFilled(dl, V2(xa, ya), V2(xa + hw, yb), t->select_left ? COL32(255, 255, 255, 200) : COL32(0, 0, 0, 90), 3 * sc, ImDrawFlags_RoundCornersLeft);
    if (hr) ImDrawList_AddRectFilled(dl, V2(xb - hw, ya), V2(xb, yb), t->select_right ? COL32(255, 255, 255, 200) : COL32(0, 0, 0, 90), 3 * sc, ImDrawFlags_RoundCornersRight);
    bool active = q->active == i;
    ImU32 outline = t->select ? (active ? COL32(255, 255, 255, 255) : COL32(255, 160, 40, 255)) : COL32(0, 0, 0, 160);
    ImDrawList_AddRect(dl, V2(xa, ya), V2(xb, yb), outline, 3 * sc, t->select ? 2.0f * sc : 1.0f, 0);
}

static void draw_ruler(App* app, ImDrawList* dl, const SeqMap* m, float y0, float h) {
    float sc = ui_s();
    ImDrawList_AddRectFilled(dl, V2(m->x0, y0), V2(m->x1, y0 + h), COL32(0, 0, 0, 45), 0, 0);
    static const int steps[] = { 1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2500, 5000, 10000, 25000 };
    int step = 25000;
    for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++)
        if (steps[i] * m->ppf >= 50.0f * sc) {
            step = steps[i];
            break;
        }
    double fend = f_of(m, m->x1);
    for (int f = (int)floor(m->f0 / step) * step; f <= (int)ceil(fend); f += step) {
        float x = mx_of(m, f);
        if (x < m->x0 || x > m->x1) continue;
        ImDrawList_AddLine(dl, V2(x, y0 + h), V2(x, m->y1), COL32(0, 0, 0, 40), 1.0f);
        char label[16];
        snprintf(label, sizeof label, "%d", f);
        ImDrawList_AddText_Vec2(dl, V2(x + 3 * sc, y0 + 2 * sc), g_theme.text_dim, label, NULL);
    }
    (void)app;
}

void ui_draw_sequencer(App* app, float x, float y, float w, float h) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
    float sc = ui_s();
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Sequenciador"), "sequencer", x, y, w, h, wf | ImGuiWindowFlags_NoTitleBar)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    Scene* s = &app->scene;
    int area = ui_current_area();
    SeqView* v = view_for(area);
    if (!v->init) {
        frame_all(app, v, false);
        v->init = true;
    }
    Sequencer* q = s->seq; // may be NULL (no sound yet): made when something needs it
    double fps = fps_of(app);
    ImVec2_c mouse = io->MousePos;

    // --- Header
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    if (header_menu(TR("Exibir"), "seq_view_menu")) {
        if (ui_menu_item(ICON_NONE, TR("Enquadrar tudo"), KM_SEQ_FRAME_ALL, false, true)) frame_all(app, v, false);
        if (ui_menu_item(ICON_NONE, TR("Enquadrar as selecionadas"), KM_SEQ_FRAME_SELECTED, false, q && q->strip_count))
            frame_all(app, v, true);
        if (ui_menu_item(ICON_NONE, TR("Ir para o quadro atual"), -1, false, true)) {
            float span = v->f1 - v->f0;
            v->f0 = (float)s->frame_current - span * 0.5f;
            v->f1 = v->f0 + span;
        }
        igSeparator();
        if (ui_menu_item(ICON_WAVEFORM, TR("Mostrar as formas de onda"), -1, v->waveforms, true)) v->waveforms = !v->waveforms;
        Sequencer* qq = app_seq(app);
        if (qq && ui_menu_item(ICON_EDITOR_TIMELINE, TR("Forma de onda na linha do tempo"), -1, qq->timeline_waveform, true))
            qq->timeline_waveform = !qq->timeline_waveform;
        if (ui_menu_item(ICON_HS_SNAP, TR("Encaixe"), KM_SEQ_SNAP_TOGGLE, v->snap, true)) v->snap = !v->snap;
        if (ui_menu_item(ICON_NONE, TR("Painel lateral"), KM_SEQ_SIDEBAR, v->side.open, true)) v->side.open = !v->side.open;
        igEndPopup();
    }
    if (header_menu(TR("Selecionar"), "seq_select_menu")) {
        bool has = q && q->strip_count;
        if (ui_menu_item(ICON_NONE, TR("Tudo"), KM_SEQ_SELECT_ALL, false, has)) seq_select_all(q, 0);
        if (ui_menu_item(ICON_NONE, TR("Nenhuma"), KM_SEQ_DESELECT_ALL, false, has)) seq_select_all(q, 1);
        if (ui_menu_item(ICON_NONE, TR("Inverter"), KM_SEQ_SELECT_INVERT, false, has)) seq_select_all(q, 2);
        if (ui_menu_item(ICON_NONE, TR("Seleção por caixa"), KM_SEQ_BOX_SELECT, false, has)) s_drag.box_key = true;
        igEndPopup();
    }
    if (header_menu(TR("Adicionar"), "seq_add_menu")) {
        add_menu_items(app, s->frame_current, active_channel(app));
        igEndPopup();
    }
    if (header_menu(TR("Strip"), "seq_strip_menu")) {
        strip_menu_items(app);
        igEndPopup();
    }
    if (ui_icon_button("##seq_snap", ICON_HS_SNAP, v->snap, NULL)) v->snap = !v->snap;
    ui_tooltip(TR("Encaixe nas bordas das strips e no quadro atual (Ctrl inverte durante o arraste)"), KM_SEQ_SNAP_TOGGLE);
    igSameLine(0, 12 * sc);
    char status[256];
    app_audio_status_text(app, status, sizeof status);
    igAlignTextToFramePadding();
    igTextDisabled("%s", status);

    // --- Canvas: channel headers on the left, the ruler on top
    ImVec2_c c0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 40 || avail.y < 30) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    igInvisibleButton("##seq_canvas", avail, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                                 ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = igIsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    bool item_active = igIsItemActive();
    ImDrawList* dl = igGetWindowDrawList();
    float lh = igGetTextLineHeight();
    float ruler_h = lh + 4 * sc, chw = 118 * sc;
    float cx0 = c0.x, cy0 = c0.y, cx1 = c0.x + avail.x, cy1 = c0.y + avail.y;
    SeqMap m;
    m.x0 = cx0 + chw;
    m.x1 = cx1;
    m.y0 = cy0 + ruler_h;
    m.y1 = cy1;
    m.f0 = v->f0;
    m.ppf = (m.x1 - m.x0) / fmaxf(v->f1 - v->f0, 1e-3f);
    m.c0 = v->c0;
    m.chh = v->ch_px * sc;
    ImDrawList_AddRectFilled(dl, V2(cx0, cy0), V2(cx1, cy1), g_theme.timeline_bg, 0, 0);
    // the scene range
    float ra = mx_of(&m, s->frame_start), rb = mx_of(&m, s->frame_end + 1);
    if (ra > m.x0) ImDrawList_AddRectFilled(dl, V2(m.x0, m.y0), V2(fminf(ra, m.x1), m.y1), g_theme.timeline_out, 0, 0);
    if (rb < m.x1) ImDrawList_AddRectFilled(dl, V2(fmaxf(rb, m.x0), m.y0), V2(m.x1, m.y1), g_theme.timeline_out, 0, 0);
    // channel rows
    int cfirst = (int)floorf(m.c0), clast = (int)ceilf(ch_of(&m, m.y0));
    if (cfirst < 1) cfirst = 1;
    if (clast > SEQ_MAX_CHANNELS) clast = SEQ_MAX_CHANNELS;
    for (int c = cfirst; c <= clast; c++) {
        float yb = y_of(&m, (float)c), ya = y_of(&m, (float)c + 1);
        if (c & 1) ImDrawList_AddRectFilled(dl, V2(m.x0, fmaxf(ya, m.y0)), V2(m.x1, fminf(yb, m.y1)), COL32(255, 255, 255, 6), 0, 0);
        ImDrawList_AddLine(dl, V2(m.x0, yb), V2(m.x1, yb), COL32(0, 0, 0, 50), 1.0f);
    }
    draw_ruler(app, dl, &m, cy0, ruler_h);

    // hover
    int hover_part = HIT_NONE;
    int hover = -1;
    bool in_strips = mouse.x >= m.x0 && mouse.x < m.x1 && mouse.y >= m.y0 && mouse.y < m.y1;
    if (q && hovered && in_strips && s_drag.mode == DRAG_NONE) hover = strip_at(q, &m, mouse.x, mouse.y, &hover_part);

    // strips (unselected first, the selected on top)
    ImDrawList_PushClipRect(dl, V2(m.x0, m.y0), V2(m.x1, m.y1), true);
    if (q) {
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < q->strip_count; i++)
                if (q->strips[i].select == (pass == 1)) draw_strip(app, dl, &m, v, i, hover, hover_part);
    } else {
        const char* msg = TR("Sequenciador vazio: Adicionar (Shift+A) > Filme, Som, Imagem, Cor ou Texto");
        ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2((m.x0 + m.x1 - ts.x) * 0.5f, (m.y0 + m.y1 - ts.y) * 0.5f), g_theme.text_dim, msg, NULL);
    }
    ImDrawList_PopClipRect(dl);
    // the playhead
    float px = mx_of(&m, s->frame_current);
    if (px >= m.x0 - 1 && px <= m.x1 + 1) {
        ImDrawList_AddLine(dl, V2(px, cy0), V2(px, cy1), g_theme.playhead, 2.0f * sc);
        char cur[16];
        snprintf(cur, sizeof cur, "%d", s->frame_current);
        ImVec2_c ts = igCalcTextSize(cur, NULL, false, -1);
        ImDrawList_AddRectFilled(dl, V2(px - ts.x * 0.5f - 5 * sc, cy0), V2(px + ts.x * 0.5f + 5 * sc, cy0 + ruler_h), g_theme.playhead,
                                 4 * sc, 0);
        ImDrawList_AddText_Vec2(dl, V2(px - ts.x * 0.5f, cy0 + 2 * sc), COL32(255, 255, 255, 255), cur, NULL);
    }
    // channel headers
    ImDrawList_AddRectFilled(dl, V2(cx0, cy0), V2(cx0 + chw, cy1), g_theme.region_bg, 0, 0);
    ImDrawList_AddLine(dl, V2(cx0 + chw, cy0), V2(cx0 + chw, cy1), COL32(0, 0, 0, 120), 1.0f);
    int ch_click = -1, ch_toggle = -1; // channel and toggle (0 mute, 1 lock, 2 solo) clicked
    {
        float is = fminf(m.chh - 4 * sc, 16 * sc);
        for (int c = cfirst; c <= clast; c++) {
            float yb = y_of(&m, (float)c), ya = y_of(&m, (float)c + 1);
            if (yb < m.y0) continue;
            float ym = (ya + yb) * 0.5f;
            Sequencer* qn = q;
            SeqChannel dummy = { "", false, false, false };
            const SeqChannel* ch = qn ? &qn->channels[c] : &dummy;
            char name[40];
            if (qn) seq_channel_name(qn, c, name, sizeof name);
            else snprintf(name, sizeof name, TR("Canal %d"), c);
            ImDrawList_PushClipRect(dl, V2(cx0, fmaxf(ya, m.y0)), V2(cx0 + chw, fminf(yb, m.y1)), true);
            ImDrawList_AddText_Vec2(dl, V2(cx0 + 4 * sc, ym - lh * 0.5f), ch->mute ? g_theme.text_dim : g_theme.text, name, NULL);
            IconId icons[3] = { ch->mute ? ICON_SPEAKER_OFF : ICON_SPEAKER, ch->lock ? ICON_LOCKED : ICON_UNLOCKED, ICON_SOLO };
            bool on[3] = { !ch->mute, ch->lock, ch->solo };
            for (int k = 0; k < 3; k++) {
                float ix = cx0 + chw - (3 - k) * (is + 3 * sc) - 2 * sc;
                bool over = hovered && mouse.x >= ix && mouse.x < ix + is && mouse.y >= ym - is * 0.5f && mouse.y < ym + is * 0.5f;
                ImU32 col = on[k] ? (k == 2 ? COL32(240, 200, 80, 255) : g_theme.text) : theme_with_alpha(g_theme.text, 0.35f);
                if (over) {
                    ImDrawList_AddRectFilled(dl, V2(ix - 1, ym - is * 0.5f - 1), V2(ix + is + 1, ym + is * 0.5f + 1), g_theme.widget_hover, 3, 0);
                    if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
                        ch_click = c;
                        ch_toggle = k;
                    }
                    static const char* tips[3] = { N_("Silenciar o canal"), N_("Travar o canal"), N_("Solo: só os canais em solo tocam") };
                    igSetTooltip("%s", TR(tips[k]));
                }
                icon_draw(dl, icons[k], ix, ym - is * 0.5f, is, col);
            }
            ImDrawList_PopClipRect(dl);
        }
    }
    if (ch_click >= 0) {
        Sequencer* qn = app_seq(app);
        SeqChannel* ch = &qn->channels[ch_click];
        if (ch_toggle == 0) ch->mute = !ch->mute;
        else if (ch_toggle == 1) ch->lock = !ch->lock;
        else ch->solo = !ch->solo;
        seq_touch(qn);
        undo_push(app, N_("Canal do sequenciador"));
        q = qn;
    }

    // --- Navigation: wheel and middle button (Blender's View2D)
    if (hovered && s_drag.mode != DRAG_XFORM) {
        float wheel = io->MouseWheel, wheel_h = io->MouseWheelH;
        if (wheel != 0.0f && io->KeyShift) { // channels
            v->c0 = fmaxf(0.75f, v->c0 + wheel * 1.0f);
        } else if ((wheel != 0.0f && io->KeyCtrl) || wheel_h != 0.0f) { // frames sideways
            float d = (v->f1 - v->f0) * 0.1f * (wheel_h != 0.0f ? -wheel_h : -wheel);
            v->f0 += d;
            v->f1 += d;
        } else if (wheel != 0.0f) { // zoom at the mouse
            float fm = (float)f_of(&m, fmaxf(mouse.x, m.x0));
            float k = powf(0.85f, wheel);
            v->f0 = fm - (fm - v->f0) * k;
            v->f1 = fm + (v->f1 - fm) * k;
        }
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Middle, false)) {
            s_drag.mode = io->KeyCtrl ? DRAG_ZOOM : DRAG_PAN;
            s_drag.area = area;
            s_drag.x0 = mouse.x;
            s_drag.y0 = mouse.y;
            s_drag.f0 = v->f0;
            s_drag.f1 = v->f1;
            s_drag.zoom_x = mouse.x;
        }
    }
    if ((s_drag.mode == DRAG_PAN || s_drag.mode == DRAG_ZOOM) && s_drag.area == area) {
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Middle)) {
            s_drag.mode = DRAG_NONE;
        } else if (s_drag.mode == DRAG_PAN) {
            float df = io->MouseDelta.x / m.ppf;
            v->f0 -= df;
            v->f1 -= df;
            v->c0 = fmaxf(0.75f, v->c0 + io->MouseDelta.y / m.chh);
        } else {
            float k = powf(1.006f, -(mouse.x - s_drag.x0) + (mouse.y - s_drag.y0));
            float fm = (float)(s_drag.f0 + (s_drag.zoom_x - m.x0) / (m.x1 - m.x0) * (s_drag.f1 - s_drag.f0));
            v->f0 = fm - (fm - s_drag.f0) * k;
            v->f1 = fm + (s_drag.f1 - fm) * k;
        }
    }
    if (v->f1 - v->f0 < 2.0f) v->f1 = v->f0 + 2.0f;
    if (v->f1 - v->f0 > 2000000.0f) v->f1 = v->f0 + 2000000.0f;

    // --- Mouse: scrub in the ruler, select / move / trim / box below
    const float DRAG_PX = 5.0f * sc;
    bool in_ruler = mouse.y >= cy0 && mouse.y < cy0 + ruler_h && mouse.x >= m.x0;
    if (s_drag.mode == DRAG_XFORM && s_drag.area == area && q) {
        double df = (mouse.x - s_drag.x0) / m.ppf;
        int dch = s_drag.xmode == SEQX_MOVE ? (int)lroundf((s_drag.y0 - mouse.y) / m.chh) : 0;
        bool snap = v->snap != io->KeyCtrl;
        seq_transform_apply(q, &s_x, df, dch, snap ? 10.0f * sc / m.ppf : 0.0, true);
        igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
        bool confirm = s_drag.modal ? (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsKeyPressed_Bool(ImGuiKey_Enter, false))
                                    : !igIsMouseDown_Nil(ImGuiMouseButton_Left);
        bool cancel = igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false);
        if (cancel) end_xform(app, false);
        else if (confirm) end_xform(app, true);
    } else if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && ch_click < 0 && mouse.x >= m.x0) {
        s_drag.area = area;
        s_drag.x0 = mouse.x;
        s_drag.y0 = mouse.y;
        s_drag.dragging = false;
        if (in_ruler) {
            s_drag.mode = DRAG_SCRUB;
        } else if (s_drag.box_key) {
            s_drag.mode = DRAG_BOX;
            s_drag.dragging = true;
            s_drag.box_key = false;
        } else {
            int part = HIT_NONE;
            int hit = q ? strip_at(q, &m, mouse.x, mouse.y, &part) : -1;
            if (hit >= 0) {
                SeqStrip* t = &q->strips[hit];
                if (io->KeyShift && part == HIT_BODY) {
                    t->select = !t->select;
                    t->select_left = t->select_right = false;
                } else {
                    bool keep = t->select && part == HIT_BODY && !io->KeyShift; // a drag moves the whole selection
                    if (!keep && !io->KeyShift) seq_select_all(q, 1);
                    for (int i = 0; i < q->strip_count; i++) q->strips[i].select_left = q->strips[i].select_right = false;
                    t->select = true;
                    t->select_left = part == HIT_LEFT;
                    t->select_right = part == HIT_RIGHT;
                }
                if (t->select) q->active = hit;
                s_drag.mode = DRAG_PRESS;
                s_drag.xmode = part == HIT_BODY ? SEQX_MOVE : SEQX_TRIM;
            } else {
                s_drag.mode = DRAG_BOX;
            }
        }
    }
    if (s_drag.area == area) {
        if (s_drag.mode == DRAG_SCRUB) {
            if (igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
                int f = (int)lround(f_of(&m, mouse.x));
                if (f < s->frame_start) f = s->frame_start;
                if (f > s->frame_end) f = s->frame_end;
                if (f != s->frame_current) app_set_frame(app, f);
                igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
            } else {
                s_drag.mode = DRAG_NONE;
            }
        } else if (s_drag.mode == DRAG_PRESS) {
            if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
                s_drag.mode = DRAG_NONE;
            } else if (hypotf(mouse.x - s_drag.x0, mouse.y - s_drag.y0) > DRAG_PX) {
                float ox = s_drag.x0, oy = s_drag.y0;
                begin_xform(app, s_drag.xmode, false, ox, oy);
                if (s_drag.mode != DRAG_XFORM) s_drag.mode = DRAG_NONE; // nothing could move (locked)
            }
        } else if (s_drag.mode == DRAG_BOX) {
            if (hypotf(mouse.x - s_drag.x0, mouse.y - s_drag.y0) > DRAG_PX) s_drag.dragging = true;
            if (igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
                if (s_drag.dragging) {
                    float r[4];
                    ui_select_box_rect(s_drag.x0, s_drag.y0, mouse.x, mouse.y, m.y0, m.y1, r);
                    ui_select_box_rect_draw(dl, r);
                }
            } else {
                if (q) {
                    if (s_drag.dragging) {
                        int c0i = (int)floorf(ch_of(&m, fmaxf(s_drag.y0, mouse.y))), c1i = (int)floorf(ch_of(&m, fminf(s_drag.y0, mouse.y)));
                        seq_select_box(q, f_of(&m, fminf(s_drag.x0, mouse.x)), f_of(&m, fmaxf(s_drag.x0, mouse.x)), c0i, c1i,
                                       io->KeyCtrl ? 2 : io->KeyShift ? 1 : 0);
                    } else if (!io->KeyShift) {
                        seq_select_all(q, 1); // a click on nothing
                    }
                }
                s_drag.mode = DRAG_NONE;
            }
        }
    }
    if (hover >= 0 && s_drag.mode == DRAG_NONE && (hover_part == HIT_LEFT || hover_part == HIT_RIGHT))
        igSetMouseCursor(ImGuiMouseCursor_ResizeEW);

    // --- Keys (KMC_SEQUENCER) while the mouse is over the editor
    bool keys = hovered && !io->WantTextInput && !ui_menu_open() && !app->keymap_capturing && s_drag.mode != DRAG_XFORM;
    if (keys) {
        if (input_action(app, KM_SEQ_SIDEBAR)) v->side.open = !v->side.open;
        if (input_action(app, KM_SEQ_FRAME_ALL)) frame_all(app, v, false);
        if (input_action(app, KM_SEQ_FRAME_SELECTED)) frame_all(app, v, true);
        if (input_action(app, KM_SEQ_SNAP_TOGGLE)) v->snap = !v->snap;
        if (input_action(app, KM_SEQ_ADD_SOUND)) igOpenPopup_Str("seq_add_ctx", ImGuiPopupFlags_None);
        if (q) {
            if (input_action(app, KM_SEQ_SELECT_ALL)) seq_select_all(q, 0);
            if (input_action(app, KM_SEQ_DESELECT_ALL)) seq_select_all(q, 1);
            if (input_action(app, KM_SEQ_SELECT_INVERT)) seq_select_all(q, 2);
            if (input_action(app, KM_SEQ_BOX_SELECT)) s_drag.box_key = true;
            if (input_action(app, KM_SEQ_CUT)) op_cut(app, false);
            if (input_action(app, KM_SEQ_CUT_HARD)) op_cut(app, true);
            if (input_action(app, KM_SEQ_DELETE)) op_delete(app);
            if (input_action(app, KM_SEQ_MUTE)) op_mute(app, 1);
            if (input_action(app, KM_SEQ_UNMUTE)) op_mute(app, 0);
            if (input_action(app, KM_SEQ_MUTE_UNSELECTED)) op_mute(app, 2);
            if (input_action(app, KM_SEQ_LOCK)) op_lock(app, true);
            if (input_action(app, KM_SEQ_UNLOCK)) op_lock(app, false);
            if (input_action(app, KM_SEQ_INSERT_KEY)) op_key_volume(app);
            if (input_action(app, KM_SEQ_FADE)) op_fades(app);
            if (input_action(app, KM_SEQ_GRAB)) {
                for (int i = 0; i < q->strip_count; i++) q->strips[i].select_left = q->strips[i].select_right = false;
                s_drag.area = area;
                begin_xform(app, SEQX_MOVE, true, mouse.x, mouse.y);
            }
            int before = q->strip_count;
            if (input_action(app, KM_SEQ_DUPLICATE) && seq_duplicate_selected(q)) {
                s_drag.area = area;
                s_drag.duplicated = true;
                s_drag.dup_from = before;
                begin_xform(app, SEQX_MOVE, true, mouse.x, mouse.y);
                if (s_drag.mode != DRAG_XFORM) { // nothing to move (all locked): keep the copies
                    s_drag.duplicated = false;
                    undo_push(app, N_("Duplicar strips"));
                }
            }
        }
    }
    if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) && s_drag.mode == DRAG_NONE && mouse.x >= m.x0 && !in_ruler) {
        int part;
        int hit = q ? strip_at(q, &m, mouse.x, mouse.y, &part) : -1;
        if (hit >= 0 && !q->strips[hit].select) {
            seq_select_all(q, 1);
            q->strips[hit].select = true;
            q->active = hit;
        }
        igOpenPopup_Str("seq_ctx", ImGuiPopupFlags_None);
    }
    if (igBeginPopup("seq_ctx", 0)) {
        if (q && q->strip_count) {
            igSeparatorText(TR("Strip"));
            strip_menu_items(app);
            igSeparator();
        }
        add_menu_items(app, s->frame_current, active_channel(app));
        igEndPopup();
    }
    if (igBeginPopup("seq_add_ctx", 0)) {
        igSeparatorText(TR("Adicionar"));
        float ch = ch_of(&m, mouse.y);
        add_menu_items(app, s->frame_current, in_strips ? (int)floorf(ch) : active_channel(app));
        igEndPopup();
    }
    (void)item_active;

    // --- Side panel (N)
    {
        q = s->seq;
        const UiSidebarTab tabs[2] = { { SEQ_TAB_STRIP, TR("Strip") }, { SEQ_TAB_AUDIO, TR("Áudio") } };
        if (ui_sidebar_begin("seq_side", &v->side, cx0 + chw, cy0 + ruler_h, cx1, cy1, tabs, 2, KM_SEQ_SIDEBAR)) {
            if (v->side.tab == SEQ_TAB_AUDIO) {
                audio_panel(app);
            } else if (q && q->active >= 0 && q->active < q->strip_count) {
                strip_panel(app, &q->strips[q->active]);
            } else {
                igTextWrapped("%s", TR("Nenhuma strip ativa: clique numa strip para ver as propriedades dela."));
            }
        }
        ui_sidebar_end();
    }
    if (s_drag.mode == DRAG_XFORM && s_drag.area == area && q && s_x.count) {
        const SeqStrip* t = &q->strips[s_x.index[0]];
        const SeqStrip* o = &s_x.saved[0];
        char info[128];
        if (s_drag.xmode == SEQX_MOVE)
            snprintf(info, sizeof info, TR("Mover: %+.0f quadros, %+d canal(is)"), t->start - o->start, t->channel - o->channel);
        else
            snprintf(info, sizeof info, TR("Aparar: início %.0f, fim %.0f"), seq_strip_left(t), seq_strip_right(t) - 1.0);
        ImDrawList_AddText_Vec2(dl, V2(m.x0 + 8 * sc, m.y0 + 4 * sc), COL32(255, 255, 255, 230), info, NULL);
    }
    ui_area_end();
    igPopStyleVar(1);
}

// --- The Preview (ED_SEQ_PREVIEW) ---------------------------------------------------------------------------------------
// The edit's frame at the current frame, made on the CPU at a proxy size (Blender's Proxy Render Size) and shown fitted
// in the area. Made again when the frame, the sequencer, the scene's resolution or the proxy change, and every frame
// while a movie frame it shows is still decoding (it shows the frame it had meanwhile).
static struct {
    RenderTexture tex;
    float* px;
    uint8_t* rgba;
    int w, h, frame, proxy; // proxy: 100, 50, 25 (%)
    uint32_t revision;
    bool complete, valid;
    double ms;              // how long the last frame took
} s_prev = { .proxy = 50 };

void ui_seq_preview_free(App* app) {
    render_texture_destroy(&app->vk, &s_prev.tex);
    free(s_prev.px);
    free(s_prev.rgba);
    memset(&s_prev, 0, sizeof s_prev);
    s_prev.proxy = 50;
}

static void preview_update(App* app) {
    Scene* s = &app->scene;
    int RW, RH;
    seq_render_size(s, &RW, &RH);
    float scale = (float)s_prev.proxy / 100.0f;
    int w = (int)(RW * scale + 0.5f), h = (int)(RH * scale + 0.5f);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    uint32_t rev = s->seq ? s->seq->revision : 0;
    if (s_prev.valid && s_prev.complete && s_prev.w == w && s_prev.h == h && s_prev.frame == s->frame_current &&
        s_prev.revision == rev)
        return;
    if (s_prev.w != w || s_prev.h != h || !s_prev.px) {
        free(s_prev.px);
        free(s_prev.rgba);
        s_prev.px = malloc(sizeof(float) * 4 * (size_t)w * h);
        s_prev.rgba = malloc(4 * (size_t)w * h);
        if (!s_prev.px || !s_prev.rgba) {
            s_prev.valid = false;
            return;
        }
    }
    double t0 = tl_time_seconds();
    SeqRenderOptions o = { w, h, (float)w / (float)RW, false };
    s_prev.complete = seq_render_frame(s, s->frame_current, &o, s_prev.px);
    seq_frame_flatten(s_prev.px, w, h, s_prev.rgba, NULL);
    render_texture_upload(&app->vk, &s_prev.tex, s_prev.rgba, (uint32_t)w, (uint32_t)h);
    s_prev.ms = (tl_time_seconds() - t0) * 1000.0;
    s_prev.w = w, s_prev.h = h, s_prev.frame = s->frame_current, s_prev.revision = rev;
    s_prev.valid = true;
}

void ui_draw_seq_preview(App* app, float x, float y, float w, float h) {
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoTitleBar;
    float sc = ui_s();
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Prévia do sequenciador"), "seq_preview", x, y, w, h, wf)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    Scene* s = &app->scene;
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    igAlignTextToFramePadding();
    igTextUnformatted(TR("Tamanho da prévia"), NULL);
    igSameLine(0, 6 * sc);
    static const int proxies[3] = { 100, 50, 25 };
    for (int i = 0; i < 3; i++) {
        char label[16];
        snprintf(label, sizeof label, "%d%%", proxies[i]);
        if (igRadioButton_Bool(label, s_prev.proxy == proxies[i])) s_prev.proxy = proxies[i];
        igSameLine(0, 6 * sc);
    }
    int RW, RH;
    seq_render_size(s, &RW, &RH);
    igTextDisabled(TR("   quadro %d  |  %d x %d  |  %.1f ms%s"), s->frame_current, RW, RH, s_prev.ms,
                   s_prev.valid && !s_prev.complete ? TR("  |  decodificando o vídeo...") : "");
    ImVec2_c c0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, c0, V2(c0.x + avail.x, c0.y + avail.y), COL32(28, 28, 28, 255), 0, 0);
    if (!seq_has_picture(s->seq)) {
        const char* msg = TR("Sem strips de imagem: no Sequenciador, Adicionar > Filme, Imagem, Cor ou Texto");
        ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2(c0.x + (avail.x - ts.x) * 0.5f, c0.y + (avail.y - ts.y) * 0.5f), g_theme.text_dim, msg,
                                NULL);
    } else if (avail.x > 8 && avail.y > 8) {
        preview_update(app);
        if (s_prev.valid && s_prev.tex.set) {
            float k = fminf(avail.x / (float)RW, avail.y / (float)RH);
            float iw = RW * k, ih = RH * k, ix = c0.x + (avail.x - iw) * 0.5f, iy = c0.y + (avail.y - ih) * 0.5f;
            ImTextureRef_c ref;
            ref._TexData = NULL;
            ref._TexID = (ImTextureID)(uintptr_t)s_prev.tex.set;
            ImDrawList_AddImage(dl, ref, V2(ix, iy), V2(ix + iw, iy + ih), V2(0, 0), V2(1, 1), COL32(255, 255, 255, 255));
            ImDrawList_AddRect(dl, V2(ix - 1, iy - 1), V2(ix + iw + 1, iy + ih + 1), COL32(0, 0, 0, 200), 0.0f, 1.0f, 0);
        }
    }
    igDummy(avail);
    ui_area_end();
    igPopStyleVar(1);
}
