// Grease Pencil Draw Mode in the app (gpencil_draw.h): the session of the pointer over the viewport (mouse, pen or one
// finger), one undo step per stroke or erase drag, and the mode's keys.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "gpencil_draw.h"
#include "gpencil_edit.h"
#include "gpencil_fill.h"
#include "gpencil_interp.h"
#include "gpencil_shape.h"
#include "gpencil_ux.h"
#include "i18n.h"
#include "platform.h"
#include "ui.h"

GpDrawApp* app_gpencil(App* app) {
    if (!app->gp_draw) app->gp_draw = calloc(1, sizeof *app->gp_draw);
    return app->gp_draw;
}

void app_gpencil_shutdown(App* app) {
    app_gpencil_transform_end(app, false); // closing during a G / R / S: its snapshot goes
    if (!app->gp_draw) return;
    if (app->gp_draw->interp) gp_interp_end(app->gp_draw->interp, &app->scene, false); // closing during one
    free(app->gp_draw->interp);
    gp_live_free(&app->gp_draw->live);
    free(app->gp_draw->shape);
    free(app->gp_draw);
    app->gp_draw = NULL;
}

void app_gpencil_enter(App* app) {
    GpDrawApp* d = app_gpencil(app);
    if (d) d->phase = GPP_NONE, d->menu = GP_MENU_NONE, d->hidden_warning = false, d->fill_modal = d->fill_open = false;
    scene_gp_tool(&app->scene);
}

void app_gpencil_exit(App* app) {
    if (app_gpencil_busy(app)) app_gpencil_release(app);
}

bool app_gpencil_busy(App* app) { return app->gp_draw && app->gp_draw->phase != GPP_NONE; }

// The object drawn on, NULL when the mode has none (deleted by a script...)
static const Object* gp_target(const App* app) {
    const Scene* s = &app->scene;
    int i = app->edit_object;
    return app->mode == MODE_PAINT_GPENCIL && i >= 0 && i < s->object_count && object_gpencil_c(s, &s->objects[i])
               ? &s->objects[i] : NULL;
}

static bool gp_erasing_wanted(const GpToolSettings* t) {
    ImGuiIO* io = igGetIO_Nil();
    return t->tool == GP_TOOL_ERASE || io->KeyCtrl || (ui_touchbar_mods() & 2 /* GLFW_MOD_CONTROL */);
}

// The capsule from where the eraser was to (mx, my): a fast move doesn't jump over strokes
static void erase_at(App* app, GpDrawApp* d, float mx, float my) {
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    if (!t) return;
    d->erase_changed += gp_erase_sweep(&app->scene, app->edit_object, &app->view, app->scene.frame_current, d->hover_x,
                                       d->hover_y, mx, my, t->erase_radius_px, t->erase_mode);
    d->hover_x = mx;
    d->hover_y = my;
}

// After an erase drag: why nothing went, or which keyframe changed
static void tell_erase(App* app, const GpDrawApp* d) {
    const Object* o = gp_target(app);
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    const GpData* g = o ? object_gpencil_c(&app->scene, o) : NULL;
    if (!g || !t) return;
    int frame = app->scene.frame_current, key = 0;
    if (d->erase_changed <= 0) {
        if (!t->erase_active_only) return; // every editable layer was looked at
        int other = gpx_other_layer_at(&app->scene, app->edit_object, &app->view, frame, d->down_x, d->down_y, t->erase_radius_px);
        if (other < 0)
            other = gpx_other_layer_at(&app->scene, app->edit_object, &app->view, frame, d->hover_x, d->hover_y,
                                       t->erase_radius_px);
        if (other >= 0)
            app_set_status(app, TR("A borracha só apaga a camada ativa. Os traços aqui estão na camada %s"),
                           g->layers[other].name);
    } else if (gpx_erased_other_key(g, frame, t->erase_active_only, &key)) {
        app_set_status(app, TR("Apagado na chave do quadro %d (a que aparece aqui)"), key);
    }
}

typedef enum GpDrain { GP_DRAIN_OPEN = 0, GP_DRAIN_UP, GP_DRAIN_CANCEL } GpDrain;

#define GP_ERASE_SWEEPS 64 // passes a frame at most; what is left goes as one capsule

static int s_frames; // the running stroke's updates (TLENDER_GP_LOG: samples and frames on release)

// The shape being made: the frame it began on, the view and the settings its live stroke was made with
static int s_shape_frame;
static uint64_t s_shape_key;
static mat4 s_shape_vp;
static float s_shape_rect[4];
static float s_shape_x, s_shape_y; // the pointer's last position (the following piece moves only when it does)

static void shape_finish(App* app, GpDrawApp* d, bool as_seen);
// Interpolate (below), which also uses what Edit Mode defines further down
static const Object* gp_edited(const App* app);
static bool edit_xform_running(void);
static void interp_notice(const GpInterp* it, char* out, size_t cap);
static void interp_update(App* app, GpDrawApp* d, float mx, float my);
static void interp_drag_begin(const GpDrawApp* d, float mx);
static void interp_gesture(App* app, GpDrawApp* d);
static void gp_end(App* app, GpDrawApp* d, bool keep);

// Every sample the platform recorded since the last call, into the stroke or the eraser; how the contact stands
static GpDrain gp_drain(App* app, GpDrawApp* d) {
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    PlatformPointerSample raw[GP_INPUT_BATCH];
    GpInputSample in[GP_INPUT_BATCH];
    GpDrain state = GP_DRAIN_OPEN;
    int sweeps = 0;
    bool left = false; // samples past the sweeps' limit: the last one's position
    float lx = 0, ly = 0;
    while (t && state == GP_DRAIN_OPEN) {
        int n = platform_pointer_take(raw, GP_INPUT_BATCH), m = 0;
        if (n <= 0) break;
        for (int i = 0; i < n && state != GP_DRAIN_CANCEL; i++) {
            const PlatformPointerSample* q = &raw[i];
            if (q->flags & PLATFORM_PTR_CANCEL) {
                state = GP_DRAIN_CANCEL;
                break;
            }
            if (q->flags & PLATFORM_PTR_DOWN) {
                d->t0 = q->t;
                if (d->phase == GPP_ERASE) d->hover_x = q->x, d->hover_y = q->y;
            }
            if (q->flags & PLATFORM_PTR_UP) state = GP_DRAIN_UP;
            if (d->phase == GPP_DRAW) {
                in[m++] = (GpInputSample){ q->x, q->y, q->pressure, (float)(q->t - d->t0) };
                d->hover_x = q->x;
                d->hover_y = q->y;
            } else if (sweeps < GP_ERASE_SWEEPS - 1) {
                erase_at(app, d, q->x, q->y);
                sweeps++;
            } else {
                left = true, lx = q->x, ly = q->y;
            }
        }
        if (m) gp_live_feed(&d->live, &app->view, &app->scene, t, in, m);
    }
    if (left) erase_at(app, d, lx, ly);
    return state;
}

// The box eraser's rectangle, from where it began to the pointer's last position: one undo step when anything went
static void box_apply(App* app, GpDrawApp* d) {
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    const Object* o = gp_target(app);
    if (!t || !o) return;
    int frame = app->scene.frame_current, key = 0;
    int n = gp_erase_box(&app->scene, app->edit_object, &app->view, frame, d->box_x0, d->box_y0, d->hover_x, d->hover_y,
                         t->erase_mode);
    if (n <= 0) {
        app_set_status(app, "%s", TR(t->erase_active_only ? N_("Nada para apagar na caixa (só a camada ativa)")
                                                          : N_("Nada para apagar na caixa")));
        return;
    }
    bool other = gpx_erased_other_key(object_gpencil_c(&app->scene, o), frame, t->erase_active_only, &key);
    undo_push(app, N_("Apagar em caixa"));
    if (other) app_set_status(app, TR("Apagado na chave do quadro %d (a que aparece aqui)"), key);
    else app_set_status(app, TR("Apagar em caixa: %d traço(s)"), n);
}

// The Fill tool's click, on release: one new stroke and one undo step (true), or why nothing was filled
static bool fill_apply(App* app, GpDrawApp* d) {
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    const Object* o = gp_target(app);
    const GpData* g = o ? object_gpencil_c(&app->scene, o) : NULL;
    d->fill_open = false;
    if (!g || !t) return false;
    int frame = app->scene.frame_current, why = GP_OK;
    // a new blank key hides what the layer showed (asked before the fill makes it)
    bool new_key = false;
    if (app->autokey && !t->additive && g->layer_active >= 0 && g->layer_active < g->layer_count) {
        const GpLayer* l = &g->layers[g->layer_active];
        int at = gp_layer_frame_at(l, frame);
        new_key = at >= 0 && l->frames[at].frame != frame && l->frames[at].drawing->stroke_count > 0;
    }
    GpFillStats st;
    int r = gp_fill_at(&app->scene, app->edit_object, &app->view, frame, d->down_x, d->down_y, t, app->autokey, t->additive,
                       NULL, &why, &st);
    if (r != GP_FILLR_OK) {
        if (r == GP_FILLR_REFUSED) app_set_status(app, "%s", TR(gp_refusal_msgid(why)));
        else if (r == GP_FILLR_OPEN && st.strokes == 0)
            app_set_status(app, "%s", TR("Nada para contornar: desenhe com o lápis um contorno fechado nas camadas escolhidas em Camadas (o material precisa ter Traço)"));
        else if (r == GP_FILLR_OPEN && t->fill.gap_px > 0.0f)
            app_set_status(app, TR("Área ainda aberta com Fechar vãos em %d px: aumente, feche o contorno com o lápis ou afaste a vista"),
                           (int)(t->fill.gap_px + 0.5f));
        else app_set_status(app, "%s", TR(gp_fill_result_msgid(r)));
        if (r == GP_FILLR_OPEN && st.strokes > 0) {
            d->fill_open = true;
            d->fill_open_x = d->down_x, d->fill_open_y = d->down_y;
            d->fill_open_vp = app->view.viewproj;
            d->fill_frame = frame, d->fill_object = app->edit_object;
        }
        return false;
    }
    undo_push(app, N_("Preencher"));
    g = object_gpencil_c(&app->scene, &app->scene.objects[app->edit_object]);
    if (new_key)
        app_set_status(app, TR("Preenchido numa chave nova do quadro %d, que não tem os traços anteriores. Para mantê-los, ligue Desenho aditivo ou preencha em outra camada"),
                       frame);
    else if (g && gp_fill_layer_below(g) >= 0)
        app_set_status(app, "%s", TR("Área preenchida. Para a cor ficar por baixo das linhas, escolha a camada Fills antes de preencher"));
    else app_set_status(app, "%s", TR("Área preenchida"));
    return true;
}

void app_gpencil_close_gaps(App* app) {
    GpDrawApp* d = app->gp_draw;
    GpToolSettings* t = scene_gp_tool(&app->scene);
    if (!d || !t || !d->fill_open || d->phase != GPP_NONE) return;
    float next = gpx_fill_next_gap(t->fill.gap_px);
    if (next <= 0.0f) return;
    t->fill.gap_px = next;
    d->down_x = d->fill_open_x, d->down_y = d->fill_open_y;
    if (fill_apply(app, d))
        app_set_status(app, TR("Área preenchida com Fechar vãos em %d px (continua ligado: mude em Opções do balde)"),
                       (int)(next + 0.5f));
}

// --- Interpolate (gpencil_interp.h): Ctrl+E, the tool's drag, the touch bar -----------------------------------------------

static int s_interp_drive;              // GpInterpDrive
static float s_interp_from, s_interp_x; // the shift when the drag began and where it began (UI px)
static float s_interp_wheel;            // the wheel's notches since
static bool s_interp_down;              // GP_DRIVE_WAIT: a drag is on; GP_DRIVE_POINTER: the confirming button is down

GpInterpOptions* app_gpencil_interp_options(App* app) {
    (void)app;
    static GpInterpOptions o;
    static bool made;
    if (!made) gp_interp_options_default(&o), made = true;
    return &o;
}

bool app_gpencil_interpolating(const App* app) { return app->gp_draw && app->gp_draw->phase == GPP_INTERP; }

// Strokes with no pair and layers left out, "" when the two keys match
static void interp_notice(const GpInterp* it, char* out, size_t cap) {
    int copied = 0;
    for (int k = 0; k < it->count; k++) copied += it->layers[k].extra_count;
    out[0] = '\0';
    int n = 0;
    if (copied || it->left_out)
        n = snprintf(out, cap, TR("Traços sem par: %d da chave anterior copiados sem mudar, %d da seguinte fora"), copied,
                     it->left_out);
    if (it->skipped && n >= 0 && (size_t)n < cap) {
        if (n) n += snprintf(out + n, cap - (size_t)n, ". ");
        if ((size_t)n < cap)
            snprintf(out + n, cap - (size_t)n, TR("%d camada(s) sem chaves que casem ficaram de fora"), it->skipped);
    }
}

// Why it did not start, naming a layer that could when the active one cannot
static void interp_refused(App* app, int r, const GpInterpOptions* o) {
    const Scene* s = &app->scene;
    int object = app->edit_object, frame = s->frame_current;
    int other = o->layers == GP_INTERP_ACTIVE && r != GP_INTERP_MEMORY ? gp_interp_other_layer(s, object, frame, o) : -1;
    const GpData* g = object_gpencil_c(s, &s->objects[object]);
    if (other >= 0 && g && g->layer_active >= 0 && g->layer_active < g->layer_count)
        app_set_status(app, TR("A camada ativa %s não tem o que interpolar aqui, mas a camada %s tem: escolha-a (Y) ou mude Camadas para Todas"),
                       g->layers[g->layer_active].name, g->layers[other].name);
    else if (r == GP_INTERP_NO_PAIRS && o->use_selection)
        app_set_status(app, "%s", TR("No Modo Edição, a interpolação casa os traços selecionados nas duas chaves: selecione em cada uma (no Modo Desenho ela casa todos)"));
    else app_set_status(app, "%s", TR(gp_interp_result_msgid(r)));
}

static void interp_drag_begin(const GpDrawApp* d, float mx) {
    s_interp_down = true;
    s_interp_x = mx;
    s_interp_from = d->interp->shift;
    s_interp_wheel = 0.0f;
}

bool app_gpencil_interpolate(App* app, int drive, float mx, float my) {
    (void)my;
    GpDrawApp* d = app_gpencil(app);
    if (!d || (!gp_target(app) && !gp_edited(app)) || app->view.modal != MODAL_NONE || edit_xform_running()) return false;
    if (d->phase == GPP_INTERP) { // the button again: never mind
        app_gpencil_cancel(app);
        app_set_status(app, "%s", TR("Interpolação cancelada"));
        return false;
    }
    if (d->phase == GPP_SHAPE) app_gpencil_shape_confirm(app);
    if (d->phase == GPP_BOX_ERASE) app_gpencil_cancel(app);
    if (d->phase != GPP_NONE) return false;
    if (app->playing) {
        app_set_status(app, "%s", TR("Pare a reprodução para interpolar"));
        return false;
    }
    if (!d->interp) d->interp = calloc(1, sizeof *d->interp);
    GpInterpOptions* o = app_gpencil_interp_options(app);
    o->use_selection = app->mode == MODE_EDIT_GPENCIL;
    int r = d->interp ? gp_interp_begin(d->interp, &app->scene, app->edit_object, app->scene.frame_current, o)
                      : GP_INTERP_MEMORY;
    if (r != GP_INTERP_OK) {
        interp_refused(app, r, o);
        return false;
    }
    d->phase = GPP_INTERP;
    d->hidden_warning = d->fill_open = false;
    s_interp_drive = drive;
    s_interp_down = false;
    s_interp_x = mx;
    s_interp_from = s_interp_wheel = 0.0f;
    char notice[256];
    interp_notice(d->interp, notice, sizeof notice);
    if (notice[0]) app_set_status(app, "%s", notice);
    else app_set_status(app, "%s", TR("Interpolando: ajuste o Shift e confirme (Esc cancela)"));
    return true;
}

void app_gpencil_interp_confirm(App* app) {
    if (app_gpencil_interpolating(app)) gp_end(app, app->gp_draw, true);
}

void app_gpencil_interp_sequence(App* app) {
    GpDrawApp* d = app_gpencil(app);
    if (!d || (!gp_target(app) && !gp_edited(app)) || app->view.modal != MODAL_NONE || edit_xform_running()) return;
    if (d->phase == GPP_SHAPE) app_gpencil_shape_confirm(app);
    if (d->phase == GPP_BOX_ERASE || d->phase == GPP_INTERP) app_gpencil_cancel(app); // the waiting in-between goes
    if (d->phase != GPP_NONE) return;
    if (app->playing) {
        app_set_status(app, "%s", TR("Pare a reprodução para interpolar"));
        return;
    }
    GpInterpOptions* o = app_gpencil_interp_options(app);
    o->use_selection = app->mode == MODE_EDIT_GPENCIL;
    int made = 0;
    int r = gp_interp_sequence(&app->scene, app->edit_object, app->scene.frame_current, o, &made);
    if (r != GP_INTERP_OK) {
        interp_refused(app, r, o);
        return;
    }
    if (!made) {
        app_set_status(app, TR("Sequência: nenhum quadro entre as duas chaves com o Passo %d (vá a um quadro entre chaves afastadas ou diminua o Passo)"),
                       o->step);
        return;
    }
    d->hidden_warning = d->fill_open = false;
    undo_push(app, N_("Interpolar sequência"));
    app_set_status(app, TR("Sequência: %d chave(s) Breakdown criada(s)"), made);
}

void app_gpencil_interp_redo(App* app) {
    GpDrawApp* d = app->gp_draw;
    if (!d || d->phase != GPP_INTERP) return;
    float shift = d->interp->shift;
    int frame = d->interp->frame, object = d->interp->object;
    gp_interp_end(d->interp, &app->scene, false);
    const GpInterpOptions* o = app_gpencil_interp_options(app);
    int r = gp_interp_begin(d->interp, &app->scene, object, frame, o);
    if (r == GP_INTERP_OK && gp_interp_set(d->interp, &app->scene, shift)) return;
    app_gpencil_cancel(app);
    interp_refused(app, r != GP_INTERP_OK ? r : GP_INTERP_MEMORY, o);
}

static void interp_gesture(App* app, GpDrawApp* d) {
    if (s_interp_drive != GP_DRIVE_WAIT || !s_interp_down) return;
    s_interp_down = false;
    s_interp_wheel = 0.0f;
    gp_interp_set(d->interp, &app->scene, s_interp_from);
}

// GPP_INTERP, one frame (Blender's "Interpolate Tool Modal Map")
static void interp_update(App* app, GpDrawApp* d, float mx, float my) {
    GpInterp* it = d->interp;
    if (!it || !it->active || (!gp_target(app) && !gp_edited(app)) || app->edit_object != it->object ||
        app->scene.frame_current != it->frame) {
        app_gpencil_cancel(app);
        app_set_status(app, "%s", TR("Interpolação cancelada"));
        return;
    }
    ImGuiIO* io = igGetIO_Nil();
    bool keys = !io->WantTextInput && !app->keymap_capturing && !ui_menu_open();
    bool over = view3d_contains(&app->view, mx, my) && app_view_mouse_free(app);
    if (gpx_cancel_request(d->phase, keys && igIsKeyPressed_Bool(ImGuiKey_Escape, false),
                           over && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) != GPX_GO_ON) {
        app_gpencil_cancel(app);
        app_set_status(app, "%s", TR("Interpolação cancelada"));
        return;
    }
    if (input_action(app, KM_UNDO)) { // the in-between goes, then the step before it
        app_gpencil_cancel(app);
        app_undo(app);
        return;
    }
    bool enter = keys && (igIsKeyPressed_Bool(ImGuiKey_Enter, false) || igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false));
    bool down = igIsMouseDown_Nil(ImGuiMouseButton_Left);
    int fingers = 0;
    float cx = 0, cy = 0;
    bool press = over && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !platform_touch_peek(&fingers, &cx, &cy);
    if (s_interp_drive == GP_DRIVE_WAIT && press && !s_interp_down) interp_drag_begin(d, mx);
    if (over) s_interp_wheel += io->MouseWheel;
    bool follows = s_interp_drive != GP_DRIVE_WAIT || s_interp_down;
    float shift = gpx_interp_shift(s_interp_from, follows ? mx - s_interp_x : 0.0f, app->view.w, s_interp_wheel);
    if (!gp_interp_set(it, &app->scene, shift)) app_set_status(app, "%s", TR(gp_interp_result_msgid(GP_INTERP_MEMORY)));
    if (enter) {
        gp_end(app, d, true);
    } else if (s_interp_drive == GP_DRIVE_WAIT) {
        if (s_interp_down && !down) { // the drag ends, the shift stays
            s_interp_down = false;
            s_interp_from = shift;
            s_interp_wheel = 0.0f;
        }
    } else if (s_interp_drive == GP_DRIVE_TOOL) {
        if (!down) gp_end(app, d, true);
    } else { // Ctrl+E: a click over the view confirms, on its release
        if (press) s_interp_down = true;
        else if (s_interp_down && !down) gp_end(app, d, true);
    }
}

// The Fill tool's modal (Visual Aids on), one frame: the gap settings by wheel and keys; the next click fills
static void fill_modal_update(App* app, GpDrawApp* d, float mx, float my) {
    GpToolSettings* t = scene_gp_tool(&app->scene);
    if (!t || t->tool != GP_TOOL_FILL || !t->fill.show_aids || app->scene.frame_current != d->fill_frame ||
        app->edit_object != d->fill_object) {
        app_gpencil_cancel(app);
        app_set_status(app, "%s", TR("Preenchimento cancelado"));
        return;
    }
    ImGuiIO* io = igGetIO_Nil();
    bool over = view3d_contains(&app->view, mx, my) && app_view_mouse_free(app);
    bool keys = !io->WantTextInput && !io->KeyCtrl;
    float steps = over ? io->MouseWheel : 0.0f;
    if (keys && igIsKeyPressed_Bool(ImGuiKey_PageUp, true)) steps += 1.0f;
    if (keys && igIsKeyPressed_Bool(ImGuiKey_PageDown, true)) steps -= 1.0f;
    gpx_fill_modal(&t->fill, steps, keys && igIsKeyPressed_Bool(ImGuiKey_S, false),
                   keys && igIsKeyPressed_Bool(ImGuiKey_D, false));
    bool down = igIsMouseDown_Nil(ImGuiMouseButton_Left);
    if (d->fill_starting) {
        d->fill_starting = down;
    } else if (!d->fill_confirming) {
        int fingers = 0;
        float cx = 0, cy = 0;
        // a press on a button or a menu is theirs; two or three fingers navigate
        if (over && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !platform_touch_peek(&fingers, &cx, &cy)) {
            d->fill_confirming = true;
            d->down_x = mx, d->down_y = my;
        }
    } else if (!down) {
        gp_end(app, d, true);
    }
}

// The stroke or the erase drag ends: kept (committed, one undo step) or, for a stroke, dropped without a trace
static void gp_end(App* app, GpDrawApp* d, bool keep) {
    int phase = d->phase;
    d->phase = GPP_NONE; // before the undo step, which cancels a running stroke
    d->fill_modal = false;
    if (d->queued) platform_pointer_end();
    d->queued = false;
    if (phase == GPP_INTERP) {
        if (!d->interp) return;
        char notice[256];
        interp_notice(d->interp, notice, sizeof notice);
        int percent = (int)lroundf(d->interp->shift * 100.0f), frame = d->interp->frame;
        gp_interp_end(d->interp, &app->scene, keep);
        if (!keep) return;
        undo_push(app, N_("Interpolar"));
        if (notice[0]) app_set_status(app, "%s", notice);
        else app_set_status(app, TR("Chave Breakdown criada no quadro %d (Shift %d%%)"), frame, percent);
        return;
    }
    if (phase == GPP_FILL) {
        if (keep) fill_apply(app, d);
        return;
    }
    if (phase == GPP_BOX_ERASE) {
        bool dragged = d->box_dragging;
        d->box_dragging = false;
        if (keep && dragged) box_apply(app, d);
        return;
    }
    if (phase == GPP_ERASE) { // what was erased stays
        tell_erase(app, d);
        if (d->erase_changed > 0) undo_push(app, N_("Apagar"));
        d->erase_changed = 0;
        return;
    }
    if (!keep) {
        if (phase == GPP_SHAPE && d->shape) d->shape->phase = GPS_NONE;
        gp_live_clear(&d->live);
        return;
    }
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    int why = GP_OK, frame = app->scene.frame_current;
    const char* label = N_("Desenhar");
    if (phase == GPP_SHAPE) { // committed as previewed: no post-processing
        label = d->shape ? gp_shape_name_msgid(d->shape->kind) : label;
        if (d->shape) d->shape->phase = GPS_NONE;
        frame = s_shape_frame;
    } else {
        if (t && gp_target(app)) gp_live_finish(&d->live, &app->view, &app->scene, t); // (without memory: as drawn)
        char log[8];
        if (tl_getenv_utf8("TLENDER_GP_LOG", log, sizeof log)) // on screen: how many samples the system gave
            printf("grease pencil: %u amostras em %d quadros, %d pontos\n", d->live.samples_in, s_frames, d->live.count);
    }
    const char* lost = gpx_lost_stroke_msgid(d->live.samples_in, d->live.count);
    // asked before the commit, which clears the live stroke and may make a keyframe
    const GpData* g = gp_target(app) ? object_gpencil_c(&app->scene, gp_target(app)) : NULL;
    int key = 0, occluder = -1;
    bool other = gpx_edits_other_key(g, frame, app->autokey, false, &key);
    float hidden = g && !g->in_front && d->live.count
                       ? gpx_hidden_fraction(&app->scene, &app->view, d->live.object, d->live.pts, d->live.count, &occluder)
                       : 0.0f;
    uint32_t uid = g ? g->uid : 0;
    int stroke = gp_stroke_commit(&app->scene, &d->live, frame, app->autokey, t && t->additive, &why);
    if (stroke < 0) {
        if (why != GP_OK) app_set_status(app, "%s", TR(gp_refusal_msgid(why)));
        else if (lost) app_set_status(app, "%s", TR(lost));
        return;
    }
    undo_push(app, label);
    d->hidden_warning = hidden >= GPX_HIDDEN_SHARE && occluder >= 0;
    if (d->hidden_warning) {
        d->hidden_uid = uid;
        d->hidden_by = occluder;
        app_set_status(app, TR("O traço ficou escondido atrás de %s: ligue Na frente"), app->scene.objects[occluder].name);
    } else if (other) {
        app_set_status(app, TR("Desenhado na chave do quadro %d (a que aparece aqui). Para uma chave nova: Auto Key ou Shift+I"),
                       key);
    }
}

GpShape* app_gpencil_shape(App* app) {
    GpDrawApp* d = app_gpencil(app);
    if (d && !d->shape) d->shape = calloc(1, sizeof *d->shape);
    return d ? d->shape : NULL;
}

// The live stroke made again when the shape or what draws it changed. The view it was made with is kept: a view that
// changes while the shape waits confirms the stroke as it was previewed.
void app_gpencil_shape_sync(App* app) {
    GpDrawApp* d = app->gp_draw;
    const Object* o = gp_target(app);
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    if (!d || d->phase != GPP_SHAPE || !d->shape || !o || !t) return;
    uint64_t key = 1469598103934665603ULL;
    const uint64_t words[] = { d->shape->serial, (uint64_t)(t->radius_px * 1024.0f), (uint64_t)(t->strength * 65536.0f),
                               (uint64_t)o->active_slot, t->plane, t->placement, t->pressure_radius, t->pressure_strength };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) key = (key ^ words[i]) * 1099511628211ULL;
    if (key == s_shape_key) return;
    s_shape_key = key;
    d->live.object = app->edit_object;
    d->live.mat = o->active_slot;
    gp_live_shape(&d->live, &app->view, &app->scene, t, d->shape);
    s_shape_vp = app->view.viewproj;
    s_shape_rect[0] = app->view.x, s_shape_rect[1] = app->view.y, s_shape_rect[2] = app->view.w, s_shape_rect[3] = app->view.h;
}

// The pointer's kind of the contact that is starting, -1 when the platform does not say (the samples are read from the
// first one again afterwards)
static int press_kind(bool* queued) {
    PlatformPointerSample first;
    *queued = !g_platform_synthetic_input && platform_pointer_begin();
    if (!*queued) return -1;
    int kind = platform_pointer_take(&first, 1) == 1 ? first.kind : -1;
    *queued = platform_pointer_begin();
    return kind;
}

// The shape goes into the drawing. as_seen (Enter, MMB, a view that already moved): the piece that only follows the
// pointer too; else only what was placed. Nothing but a point: nothing is made.
static void shape_finish(App* app, GpDrawApp* d, bool as_seen) {
    if (!d || d->phase != GPP_SHAPE || !d->shape) return;
    GpShape* sh = d->shape;
    if (sh->phase == GPS_HANDLE || sh->phase == GPS_DRAG) gp_shape_release(sh);
    if (!as_seen) gp_shape_drop_piece(sh);
    if (gpx_shape_too_small(sh, 3.0f * app->ui_scale)) {
        app_gpencil_cancel(app);
        return;
    }
    // (a view that moved keeps the preview as it is: only a change of the shape or of the pencil remakes it)
    if (!memcmp(&s_shape_vp, &app->view.viewproj, sizeof s_shape_vp)) app_gpencil_shape_sync(app);
    gp_end(app, d, true);
}

void app_gpencil_shape_confirm(App* app) { shape_finish(app, app->gp_draw, false); }

// The touch bar's Extend: the new piece begins at the end, to be placed with the finger or the pen
void app_gpencil_shape_extrude(App* app) {
    GpDrawApp* d = app->gp_draw;
    if (!d || d->phase != GPP_SHAPE || !d->shape || d->shape->ctrl_count < 1) return;
    GpShape* sh = d->shape;
    if (gp_shape_full(sh)) {
        app_set_status(app, "%s", TR("A forma chegou ao limite de pontos: confirme e comece outra"));
        return;
    }
    gp_shape_drop_piece(sh); // one still not placed: the new one replaces it
    if (sh->phase >= GPS_GRAB) sh->phase = GPS_WAIT;
    gp_shape_extrude(sh, sh->ctrl[sh->ctrl_count - 1][0], sh->ctrl[sh->ctrl_count - 1][1]);
    app_gpencil_shape_sync(app);
}

// The view's keys over the view: the shape is confirmed and the key still does what it does (input.c goes on)
static bool shape_nav_key(App* app) {
    int n = 0;
    const int* keys = gpx_shape_nav_actions(&n);
    for (int i = 0; i < n; i++) {
        int injected = app->inject_action;
        if (!input_action(app, keys[i])) continue;
        app->inject_action = injected; // (one picked in a menu is left for input.c to run)
        return true;
    }
    return false;
}

static void shape_pass_on(App* app, GpDrawApp* d) {
    d->pass_event = true;
    shape_finish(app, d, false);
}

void app_gpencil_shape_subdiv(App* app, int delta) {
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    GpShape* sh = app_gpencil_shape(app);
    int kind = t ? gp_tool_shape(t->tool) : -1;
    if (!sh || kind < 0) return;
    if (app->gp_draw->phase != GPP_SHAPE) { // none being made: the next one of this tool's
        sh->kind = (uint8_t)kind;
        sh->subdiv = sh->subdiv_of[kind] ? sh->subdiv_of[kind] - 1 : gp_shape_subdiv_default(kind);
    }
    gp_shape_subdiv(sh, delta);
    app_set_status(app, TR("Subdivisões: %d"), sh->subdiv);
}

// GPP_SHAPE, one frame: the first drag and the handles follow the button; a waiting shape takes its keys (Blender's
// "Primitive Tool Modal Map"), and whatever moves the view or the frame confirms it
static void shape_update(App* app, GpDrawApp* d, float mx, float my) {
    GpShape* sh = d->shape;
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    if (!sh || !t) {
        app_gpencil_cancel(app);
        return;
    }
    ImGuiIO* io = igGetIO_Nil();
    bool keys = !io->WantTextInput && !app->keymap_capturing && !ui_menu_open();
    bool over = view3d_contains(&app->view, mx, my) && app_view_mouse_free(app);
    bool held = sh->phase == GPS_DRAG || sh->phase == GPS_HANDLE;
    bool escape = keys && (igIsKeyPressed_Bool(ImGuiKey_Escape, false) || igIsKeyPressed_Bool(ImGuiKey_Q, false));
    bool right = igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) && (held || over);
    if (gpx_cancel_request(d->phase, escape, right) != GPX_GO_ON) {
        if (sh->phase >= GPS_GRAB) { // only this G / R / S
            gp_shape_transform_cancel(sh);
            app_gpencil_shape_sync(app);
            return;
        }
        app_gpencil_cancel(app);
        app_set_status(app, "%s", TR("Forma cancelada"));
        return;
    }
    if (input_action(app, KM_UNDO)) { // as a stroke: the shape goes, then the step before it
        app_gpencil_cancel(app);
        app_undo(app);
        return;
    }
    if (app->scene.frame_current != s_shape_frame || gp_tool_shape(t->tool) != sh->kind) {
        shape_pass_on(app, d);
        return;
    }
    bool moved = mx != s_shape_x || my != s_shape_y;
    s_shape_x = mx;
    s_shape_y = my;
    int mods = ui_touchbar_mods(); // GLFW's: Shift 1, Alt 4
    bool shift_now = io->KeyShift || (mods & 1), alt_now = io->KeyAlt || (mods & 4);
    if (held) {
        bool down = igIsMouseDown_Nil(ImGuiMouseButton_Left);
        // on the release frame the touch bar already let its one-shot modifiers go: the last ones stand
        bool shift = down ? shift_now : sh->constrain;
        bool alt = down ? alt_now : sh->center;
        gp_shape_update(sh, mx, my, shift, alt);
        if (!down) {
            bool first = sh->phase == GPS_DRAG && !sh->chained;
            gp_shape_release(sh);
            // a click: nothing is made (a Polyline begins with one)
            if (first && sh->kind != GP_SHAPE_POLYLINE && gpx_shape_too_small(sh, 3.0f * app->ui_scale)) {
                app_gpencil_cancel(app);
                return;
            }
            if (sh->kind == GP_SHAPE_POLYLINE && sh->phase == GPS_WAIT && gp_shape_full(sh)) { // no room: it is done
                shape_finish(app, d, true);
                return;
            }
        }
        app_gpencil_shape_sync(app);
        return;
    }
    const View3D* v = &app->view;
    if (memcmp(&s_shape_vp, &v->viewproj, sizeof s_shape_vp) || s_shape_rect[0] != v->x || s_shape_rect[1] != v->y ||
        s_shape_rect[2] != v->w || s_shape_rect[3] != v->h) { // the view moved: as previewed
        d->pass_event = true;
        shape_finish(app, d, true);
        return;
    }
    // Navigating confirms and still navigates: the wheel zooms, Shift / Ctrl+MMB pans / zooms. MMB alone only confirms
    // (Blender's modal map), with what is seen
    if (over && io->MouseWheel != 0.0f) {
        shape_pass_on(app, d);
        return;
    }
    if (over && igIsMouseClicked_Bool(ImGuiMouseButton_Middle, false)) {
        if (io->KeyShift || io->KeyCtrl) shape_pass_on(app, d);
        else shape_finish(app, d, true);
        return;
    }
    bool click = over && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false);
    bool enter = keys && (igIsKeyPressed_Bool(ImGuiKey_Enter, false) || igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false));
    bool plain = keys && !io->KeyCtrl && !io->KeyShift && !io->KeyAlt;
    int mode = GPS_NONE;
    if (plain && sh->phase != GPS_POLY) {
        if (igIsKeyPressed_Bool(ImGuiKey_G, false)) mode = GPS_GRAB;
        if (igIsKeyPressed_Bool(ImGuiKey_R, false)) mode = GPS_ROTATE;
        if (igIsKeyPressed_Bool(ImGuiKey_S, false)) mode = GPS_SCALE;
    }
    if (mode != GPS_NONE) gp_shape_transform(sh, mode, mx, my);
    if (plain && sh->phase < GPS_GRAB && igIsKeyPressed_Bool(ImGuiKey_E, false)) {
        float ex = mx, ey = my;
        if (!over) ex = sh->ctrl[sh->ctrl_count - 1][0], ey = sh->ctrl[sh->ctrl_count - 1][1];
        if (!gp_shape_extrude(sh, ex, ey) && gp_shape_piece(sh->kind) + sh->ctrl_count > GP_SHAPE_MAX_CTRL)
            app_set_status(app, "%s", TR("A forma chegou ao limite de pontos: confirme e comece outra"));
        app_gpencil_shape_sync(app);
        return;
    }
    if (sh->phase >= GPS_GRAB) {
        if (over && mode == GPS_NONE) gp_shape_update(sh, mx, my, false, false);
        if (click || enter) gp_shape_transform(sh, sh->phase, mx, my); // it stays
    } else if (enter) {
        shape_finish(app, d, true);
        return;
    } else if (click) {
        int fingers = 0;
        float cx = 0, cy = 0;
        if (platform_touch_peek(&fingers, &cx, &cy)) return; // two / three fingers: app_gpencil_gesture
        bool queued = false;
        int kind = press_kind(&queued);
        if (queued) platform_pointer_end();
        float hit = (kind == PLATFORM_PTR_TOUCH ? GP_SHAPE_TOUCH_HIT_PX : GP_SHAPE_HIT_PX) * app->ui_scale;
        int took = 0;
        if (kind != PLATFORM_PTR_ERASER && !io->KeyCtrl && !(sh->phase == GPS_POLY && ui_nav_gizmo_hit(app, mx, my)))
            took = gp_shape_press(sh, mx, my, hit);
        if (!took) {
            shape_pass_on(app, d); // input.c then takes the same click: a new shape, the eraser, the nav gizmo
            return;
        }
        if (took == 2) gp_shape_update(sh, mx, my, shift_now, alt_now);
    } else if (sh->phase == GPS_POLY && over && (moved || shift_now != sh->constrain)) {
        gp_shape_update(sh, mx, my, shift_now, false);
    }
    if (keys) {
        if (igIsKeyPressed_Bool(ImGuiKey_UpArrow, true)) gp_shape_subdiv(sh, 1);
        if (igIsKeyPressed_Bool(ImGuiKey_DownArrow, true)) gp_shape_subdiv(sh, -1);
    }
    if (input_action(app, KM_GP_RADIUS)) app_brush_modal_begin(app, 1);
    else if (input_action(app, KM_GP_STRENGTH)) app_brush_modal_begin(app, 2);
    else if (keys && mode == GPS_NONE && (over || app->inject_action >= 0) && shape_nav_key(app)) {
        shape_pass_on(app, d);
        return;
    }
    app_gpencil_shape_sync(app);
}

// GPP_BOX_ERASE, one frame: waiting for the press, then the rectangle until the release
static void box_update(App* app, GpDrawApp* d, float mx, float my) {
    if (!d->box_dragging) {
        int fingers = 0;
        float cx = 0, cy = 0;
        // a press on a button or a menu is theirs; two or three fingers navigate
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && view3d_contains(&app->view, mx, my) &&
            app_view_mouse_free(app) && !platform_touch_peek(&fingers, &cx, &cy)) {
            d->box_dragging = true;
            d->box_x0 = d->hover_x = mx;
            d->box_y0 = d->hover_y = my;
        }
        return;
    }
    d->hover_x = mx;
    d->hover_y = my;
    if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) gp_end(app, d, true);
}

void app_gpencil_box_erase(App* app) {
    GpDrawApp* d = app_gpencil(app);
    GpToolSettings* t = scene_gp_tool(&app->scene);
    const Object* o = gp_target(app);
    if (!d || !t || !o) return;
    if (d->phase == GPP_BOX_ERASE) { // the button again: never mind
        app_gpencil_cancel(app);
        return;
    }
    if (d->phase == GPP_SHAPE) app_gpencil_shape_confirm(app);
    if (d->phase != GPP_NONE) return;
    int why = gpx_press_refusal(object_gpencil_c(&app->scene, o), true, t->erase_active_only);
    if (why != GP_OK) {
        app_set_status(app, "%s", TR(gp_refusal_msgid(why)));
        return;
    }
    d->phase = GPP_BOX_ERASE;
    d->box_dragging = false;
    d->hidden_warning = false;
    app_set_status(app, "%s", TR("Borracha de caixa: arraste um retângulo sobre os traços (Esc ou o botão direito cancelam)"));
}

void app_gpencil_press(App* app, float mx, float my) {
    GpDrawApp* d = app_gpencil(app);
    GpToolSettings* t = scene_gp_tool(&app->scene);
    const Object* o = gp_target(app);
    if (!d || !t || !o || d->phase != GPP_NONE) return;
    int fingers = 0;
    float cx = 0, cy = 0;
    if (platform_touch_peek(&fingers, &cx, &cy)) return; // a two / three finger gesture is starting: it navigates
    const GpData* g = object_gpencil_c(&app->scene, o);
    int shape = gp_tool_shape(t->tool);
    if (t->tool == GP_TOOL_INTERPOLATE && !gp_erasing_wanted(t)) {
        bool read = false;
        int pointer = press_kind(&read);
        if (read) platform_pointer_end();
        if (pointer != PLATFORM_PTR_ERASER) { // the pen upside down still erases
#ifdef __ANDROID__
            bool finger = pointer != PLATFORM_PTR_MOUSE;
#else
            bool finger = pointer == PLATFORM_PTR_TOUCH;
#endif
            // a finger's lift keeps the in-between waiting for Confirm; this very drag already adjusts it
            if (app_gpencil_interpolate(app, finger ? GP_DRIVE_WAIT : GP_DRIVE_TOOL, mx, my) && finger)
                interp_drag_begin(d, mx);
            return;
        }
    }
    int wanted = gp_erasing_wanted(t) ? GPP_ERASE : t->tool == GP_TOOL_FILL ? GPP_FILL : shape >= 0 ? GPP_SHAPE : GPP_DRAW;
    // every sample of the drag (not for the synthetic input of the tests, which the platform never sees); the first one
    // says what the pointer is before anything is refused: the pen upside down erases whatever the tool
    bool queued = false;
    int kind = press_kind(&queued), why = GP_OK;
    int phase = gpx_contact_resolve(g, wanted, t->erase_active_only, kind, &why);
    if (phase == GPP_SHAPE && !app_gpencil_shape(app)) phase = GPP_NONE, why = GP_REFUSE_MEMORY;
    if (phase == GPP_NONE) {
        if (queued) platform_pointer_end();
        app_set_status(app, "%s", TR(gp_refusal_msgid(why)));
        return;
    }
    if (phase == GPP_FILL && !gp_fill_material_fills(&app->scene, app->edit_object)) {
        if (queued) platform_pointer_end();
        app_set_status(app, "%s", TR("O material ativo não preenche: use Novo material de preenchimento (embaixo na vista) ou ligue Preenchimento no material"));
        return;
    }
    d->hover_x = d->down_x = mx;
    d->hover_y = d->down_y = my;
    d->hidden_warning = false;
    d->t0 = 0.0;
    s_frames = 1;
    d->queued = queued;
    if (phase != GPP_ERASE && gpx_plane_edge_on(&app->view, &app->scene, o, t))
        app_set_status(app, "%s", TR("O plano de desenho está de lado: use a vista de frente (Numpad 1) ou mude o Plano"));
    if (phase == GPP_SHAPE) { // the shape follows the frame's pointer, not every sample
        if (queued) platform_pointer_end();
        d->queued = false;
        d->phase = GPP_SHAPE;
        gp_live_clear(&d->live);
        gp_shape_begin(d->shape, shape, mx, my);
        s_shape_x = mx, s_shape_y = my;
        s_shape_frame = app->scene.frame_current;
        s_shape_key = 0;
        app_gpencil_shape_sync(app);
        return;
    }
    if (phase == GPP_FILL) { // fills on release: a second finger turns it into a gesture instead
        if (queued) platform_pointer_end();
        d->queued = false;
        d->phase = GPP_FILL;
        // with Visual Aids on, this click opens the gap closure's modal and the next one fills
        d->fill_open = false;
        d->fill_modal = d->fill_starting = t->fill.show_aids;
        d->fill_confirming = false;
        d->fill_frame = app->scene.frame_current, d->fill_object = app->edit_object;
        if (d->fill_modal)
            app_set_status(app, "%s", TR("Ajuste Fechar vãos vendo as linhas azuis e clique na área para preencher (Esc cancela)"));
        return;
    }
    if (phase == GPP_ERASE) {
        d->phase = GPP_ERASE;
        d->erase_changed = 0;
    } else {
        d->phase = GPP_DRAW;
        gp_live_clear(&d->live);
        d->live.object = app->edit_object;
        d->live.mat = o->active_slot;
        d->live.stabilize = t->use_stabilizer;
    }
    if (d->queued) { // a release already there (a quick tap) is handled by the next update
        GpDrain state = gp_drain(app, d);
        if (state != GP_DRAIN_OPEN) gp_end(app, d, state == GP_DRAIN_UP);
    } else if (d->phase == GPP_ERASE) {
        erase_at(app, d, mx, my);
    } else {
        GpInputSample first = { mx, my, platform_pen_pressure(), 0.0f };
        gp_live_feed(&d->live, &app->view, &app->scene, t, &first, 1);
    }
}

void app_gpencil_update(App* app, float mx, float my) {
    GpDrawApp* d = app->gp_draw;
    if (!d || d->phase == GPP_NONE) return;
    if (d->phase == GPP_INTERP) { // Draw Mode and Edit Mode
        interp_update(app, d, mx, my);
        return;
    }
    if (!gp_target(app)) {
        app_gpencil_cancel(app);
        return;
    }
    if (d->phase == GPP_SHAPE) {
        d->pass_event = false;
        shape_update(app, d, mx, my);
        return;
    }
    GpxEnd end = gpx_cancel_request(d->phase, igIsKeyPressed_Bool(ImGuiKey_Escape, false),
                                    igIsMouseClicked_Bool(ImGuiMouseButton_Right, false));
    if (end != GPX_GO_ON) {
        const char* said = d->phase == GPP_BOX_ERASE ? N_("Borracha de caixa cancelada")
                           : d->phase == GPP_FILL    ? N_("Preenchimento cancelado")
                                                     : N_("Traço cancelado");
        gp_end(app, d, false); // a stroke goes without a trace; an erase drag keeps its undo step
        if (end == GPX_DISCARD) app_set_status(app, "%s", TR(said));
        return;
    }
    if (d->phase == GPP_BOX_ERASE) {
        box_update(app, d, mx, my);
        return;
    }
    if (d->phase == GPP_FILL) {
        if (d->fill_modal) fill_modal_update(app, d, mx, my);
        else if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) gp_end(app, d, true);
        return;
    }
    s_frames++;
    if (d->queued) {
        GpDrain state = gp_drain(app, d);
        if (state != GP_DRAIN_OPEN) { // CANCEL: the finger turned into a gesture
            gp_end(app, d, state == GP_DRAIN_UP);
            return;
        }
    }
    if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
        app_gpencil_release(app);
        return;
    }
    if (d->queued) return;
    if (d->phase == GPP_ERASE) {
        erase_at(app, d, mx, my);
        return;
    }
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    GpInputSample now = { mx, my, platform_pen_pressure(), 0.0f };
    if (t) gp_live_feed(&d->live, &app->view, &app->scene, t, &now, 1);
    d->hover_x = mx;
    d->hover_y = my;
}

void app_gpencil_release(App* app) {
    GpDrawApp* d = app->gp_draw;
    if (!d || d->phase == GPP_NONE) return;
    if (d->phase == GPP_SHAPE) { // leaving the mode: what was placed
        shape_finish(app, d, false);
        return;
    }
    if (d->phase == GPP_INTERP || (d->phase == GPP_FILL && d->fill_modal)) { // leaving the mode: nothing was confirmed
        app_gpencil_cancel(app);
        return;
    }
    bool keep = !d->queued || !gp_target(app) || gp_drain(app, d) != GP_DRAIN_CANCEL;
    gp_end(app, d, keep);
}

void app_gpencil_cancel(App* app) {
    GpDrawApp* d = app->gp_draw;
    if (!d) return;
    if (d->interp) gp_interp_end(d->interp, &app->scene, false); // the in-between goes (nothing when none runs)
    d->phase = GPP_NONE;
    d->erase_changed = 0;
    d->box_dragging = false;
    d->fill_modal = false;
    if (d->queued) platform_pointer_end();
    d->queued = false;
    if (d->shape) d->shape->phase = GPS_NONE;
    gp_live_clear(&d->live);
}

void app_gpencil_gesture(App* app) { // two or three fingers: the stroke goes without a trace; what was erased stays
    if (app->mode == MODE_EDIT_GPENCIL && !app_gpencil_interpolating(app)) { // the box or the tap the first finger began goes: nothing selected
        if (app->lmb_pending) platform_pointer_end();
        app->lmb_pending = app->box_active = false;
        return;
    }
    if (!app_gpencil_busy(app)) return;
    if (app->gp_draw->phase == GPP_INTERP) { // what that finger dragged goes back; the in-between stays, waiting
        interp_gesture(app, app->gp_draw);
        return;
    }
    if (app->gp_draw->phase == GPP_SHAPE) { // navigating confirms the shape; the one the first finger began goes
        GpShape* sh = app->gp_draw->shape;
        if (!sh || (sh->phase == GPS_DRAG && !sh->chained)) {
            app_gpencil_cancel(app);
            return;
        }
        if (sh->phase == GPS_DRAG) gp_shape_drop_piece(sh); // the point that finger was placing
        if (sh->phase == GPS_HANDLE) { // what that finger moved goes back
            memcpy(sh->ctrl, sh->saved, sizeof sh->ctrl[0] * (size_t)sh->ctrl_count);
            sh->angle = sh->saved_angle;
            sh->serial++;
        }
        gp_shape_transform_cancel(sh);
        app_gpencil_shape_confirm(app);
    } else if (app->gp_draw->phase == GPP_BOX_ERASE) app->gp_draw->box_dragging = false; // nothing erased; it stays armed
    else if (app->gp_draw->phase == GPP_FILL && app->gp_draw->fill_modal && !app->gp_draw->fill_starting)
        app->gp_draw->fill_confirming = false; // the modal stays: navigate, then tap the area
    else if (app->gp_draw->phase == GPP_ERASE) app_gpencil_release(app);
    else app_gpencil_cancel(app);
}

// --- Edit Mode (gpencil_edit.h): the selection --------------------------------------------------------------------------

static bool s_edit_queued;     // the contact's samples are being read
static int s_edit_kind = -1;   // its PlatformPointerKind, -1 unknown

void app_gpencil_edit_press(App* app) {
    (void)app;
    s_edit_kind = press_kind(&s_edit_queued);
}

bool app_gpencil_edit_contact_end(App* app) {
    (void)app;
    if (!s_edit_queued) return true;
    s_edit_queued = false;
    PlatformPointerSample raw[GP_INPUT_BATCH];
    bool kept = true;
    for (int n; (n = platform_pointer_take(raw, GP_INPUT_BATCH)) > 0;)
        for (int i = 0; i < n; i++)
            if (raw[i].flags & PLATFORM_PTR_CANCEL) kept = false;
    platform_pointer_end();
    return kept;
}

static const Object* gp_edited(const App* app) {
    const Scene* s = &app->scene;
    int i = app->edit_object;
    return app->mode == MODE_EDIT_GPENCIL && i >= 0 && i < s->object_count && object_gpencil_c(s, &s->objects[i])
               ? &s->objects[i] : NULL;
}

// One undo step per action that changed the selection (Blender's select operators are undoable)
static void edit_selected(App* app, int changed) {
    if (changed > 0) undo_push(app, N_("Selecionar"));
}

void app_gpencil_edit_click(App* app, float mx, float my, bool extend) {
    if (!gp_edited(app) || app_gpencil_interpolating(app)) return;
#ifdef __ANDROID__
    bool touch = s_edit_kind != PLATFORM_PTR_PEN && s_edit_kind != PLATFORM_PTR_MOUSE;
#else
    bool touch = s_edit_kind == PLATFORM_PTR_TOUCH;
#endif
    s_edit_kind = -1;
    extend = extend || (ui_touchbar_mods() & 1 /* GLFW_MOD_SHIFT */);
    edit_selected(app, gp_edit_select_pick(&app->scene, app->edit_object, &app->view, app->scene.frame_current, mx, my,
                                           gpx_edit_click_px(touch, app->ui_scale), extend ? GP_SEL_TOGGLE : GP_SEL_SET));
}

void app_gpencil_edit_box(App* app, float x0, float y0, float x1, float y1, int op) {
    if (!gp_edited(app) || app_gpencil_interpolating(app)) return;
    edit_selected(app, gp_edit_select_box(&app->scene, app->edit_object, &app->view, app->scene.frame_current, x0, y0, x1,
                                          y1, op));
}

void app_gpencil_edit_select_all(App* app, int action) {
    if (!gp_edited(app) || app_gpencil_interpolating(app)) return;
    edit_selected(app, gp_edit_select_all(&app->scene, app->edit_object, app->scene.frame_current, action));
}

// --- Edit Mode: G / R / S (gpencil_edit.h) ------------------------------------------------------------------------------

static GpEditXform s_edit_xform; // zeroed while none runs
static bool edit_xform_running(void) { return s_edit_xform.active; }

bool app_gpencil_transforming(const App* app) {
    (void)app;
    return s_edit_xform.active;
}

bool app_gpencil_transform_begin(App* app, vec3* pivot) {
    if (!gp_edited(app) || s_edit_xform.active || app_gpencil_interpolating(app)) return false;
    Scene* s = &app->scene;
    int frame = s->frame_current;
    if (!gp_edit_selection_center(s, app->edit_object, frame, pivot)) {
        app_set_status(app, "%s", TR("Selecione os traços para mover, girar ou escalar"));
        return false;
    }
    if (!gp_edit_xform_begin(&s_edit_xform, s, app->edit_object, frame)) {
        app_set_status(app, "%s", TR("Não dá para transformar os traços: o objeto tem escala zero ou falta memória"));
        return false;
    }
    return true;
}

void app_gpencil_transform_update(App* app) {
    if (!s_edit_xform.active) return;
    mat4 xf = gp_edit_modal_xf(&app->view);
    if (!gp_edit_xform_set(&s_edit_xform, &app->scene, &xf))
        app_set_status(app, "%s", TR("Memória insuficiente para transformar os traços"));
}

void app_gpencil_transform_end(App* app, bool keep) { gp_edit_xform_end(&s_edit_xform, &app->scene, keep); }

// --- Edit Mode: delete, duplicate, material (gpencil_edit.h) ------------------------------------------------------------

// The edited object with no modal running on it (a G / R / S would put its snapshot back over the change), NULL
static const Object* gp_actionable(const App* app) {
    return app->view.modal == MODAL_NONE && !s_edit_xform.active && !app_gpencil_interpolating(app) ? gp_edited(app) : NULL;
}

// The strokes selected; 0 says so in the status
static int gp_need_selection(App* app) {
    int n = gp_edit_selected_count(&app->scene, app->edit_object, app->scene.frame_current);
    if (!n) app_set_status(app, "%s", TR("Nenhum traço selecionado (camadas travadas e ocultas ficam fora)"));
    return n;
}

void app_gpencil_edit_delete(App* app) {
    if (!gp_actionable(app) || !gp_need_selection(app)) return;
    int n = gp_edit_delete_selected(&app->scene, app->edit_object, app->scene.frame_current);
    if (!n) {
        app_set_status(app, "%s", TR("Memória insuficiente para excluir os traços"));
        return;
    }
    undo_push(app, N_("Excluir traços"));
    app_set_status(app, TR("%d traço(s) excluído(s)"), n);
}

void app_gpencil_edit_duplicate(App* app) {
    if (!gp_actionable(app) || !gp_need_selection(app)) return;
    if (gp_edit_duplicate_selected(&app->scene, app->edit_object, app->scene.frame_current) <= 0) {
        app_set_status(app, "%s", TR("Memória insuficiente para duplicar os traços"));
        return;
    }
    app_transform_begin(app, MODAL_GRAB, N_("Duplicar"));
    if (s_edit_xform.active) app->xform_push_on_cancel = true; // cancelled: the copies stay in place, one step all the same
    else undo_push(app, N_("Duplicar")); // the move could not start (the status says why)
}

void app_gpencil_edit_material(App* app, int slot) {
    if (!gp_actionable(app) || !gp_need_selection(app)) return;
    int n = gp_edit_set_material_selected(&app->scene, app->edit_object, app->scene.frame_current, slot);
    if (!n) {
        app_set_status(app, "%s", TR("Nenhum traço mudou de material"));
        return;
    }
    undo_push(app, N_("Atribuir material"));
    app_set_status(app, TR("Material atribuído a %d traço(s)"), n);
}

void app_gpencil_edit_select_material(App* app, int slot, bool select) {
    if (!gp_actionable(app)) return;
    edit_selected(app, gp_edit_select_material(&app->scene, app->edit_object, app->scene.frame_current, slot, select));
}

void app_gpencil_edit_keys(App* app) {
    if (input_action(app, KM_SELECT_ALL)) app_gpencil_edit_select_all(app, 0);
    if (input_action(app, KM_DESELECT_ALL)) app_gpencil_edit_select_all(app, 1);
    if (input_action(app, KM_SELECT_INVERT)) app_gpencil_edit_select_all(app, 2);
    if (input_action(app, KM_SELECT_BOX)) input_box_begin(app);
    if (input_action(app, KM_SELECT_VERTEX) || input_action(app, KM_SELECT_FACE))
        app_set_status(app, "%s", TR("A seleção é por traços inteiros: pontos e segmentos ainda não"));
    if (input_action(app, KM_GRAB)) app_transform_begin(app, MODAL_GRAB, N_("Mover"));
    if (input_action(app, KM_ROTATE)) app_transform_begin(app, MODAL_ROTATE, N_("Rotacionar"));
    if (input_action(app, KM_SCALE)) app_transform_begin(app, MODAL_SCALE, N_("Escalar"));
    if (input_action(app, KM_GPE_DUPLICATE)) app_gpencil_edit_duplicate(app);
    if (input_action(app, KM_GPE_DELETE_MENU)) app_gpencil_menu(app, GP_MENU_DELETE);
    if (input_action(app, KM_GPE_INTERPOLATE)) {
        ImVec2_c m = igGetIO_Nil()->MousePos;
        app_gpencil_interpolate(app, GP_DRIVE_POINTER, m.x, m.y);
    }
    if (input_action(app, KM_GPE_INTERP_SEQ)) app_gpencil_interp_sequence(app);
    if (input_action(app, KM_GP_BLANK_FRAME)) app_gpencil_blank_frame(app);
    if (input_action(app, KM_GP_KEY_MENU)) app_gpencil_menu(app, GP_MENU_KEYS);
    if (input_action(app, KM_GP_LAYER_MENU)) app_gpencil_menu(app, GP_MENU_LAYER);
}

// The object the keyframe commands act on: the one drawn on, else the active one (the timeline's menu in Object Mode)
static GpData* key_target(App* app) {
    if (app_gpencil_interpolating(app)) app_gpencil_cancel(app); // the keys act on the data without the in-between
    const Object* o = gp_target(app);
    if (!o) o = gp_edited(app);
    Scene* s = &app->scene;
    if (!o && s->active >= 0 && s->active < s->object_count) o = &s->objects[s->active];
    return o ? object_gpencil(s, o) : NULL;
}

static void key_done(App* app, GpxKey r, const char* label) {
    if (r == GPX_KEY_DONE) undo_push(app, label);
    else app_set_status(app, "%s", TR(gpx_key_msgid(r)));
}

void app_gpencil_blank_frame(App* app) { // Insert Blank Keyframe on the active layer at the current frame
    key_done(app, gpx_blank_key(key_target(app), app->scene.frame_current), N_("Inserir chave em branco"));
}

void app_gpencil_duplicate_frame(App* app) {
    key_done(app, gpx_duplicate_key(key_target(app), app->scene.frame_current), N_("Duplicar chave"));
}

void app_gpencil_delete_frame(App* app) {
    key_done(app, gpx_delete_key(key_target(app), app->scene.frame_current), N_("Apagar chave"));
}

void app_gpencil_menu(App* app, int menu) {
    GpDrawApp* d = app_gpencil(app);
    if (d) d->menu = menu;
}

void app_gpencil_keys(App* app, float mx, float my) {
    GpToolSettings* t = scene_gp_tool(&app->scene);
    if (!t) return;
    if (input_action(app, KM_GP_INTERPOLATE)) {
        app_gpencil_interpolate(app, GP_DRIVE_POINTER, mx, my);
        return;
    }
    if (input_action(app, KM_GP_INTERP_SEQ)) {
        app_gpencil_interp_sequence(app);
        return;
    }
    if (input_action(app, KM_GP_DRAW)) t->tool = GP_TOOL_DRAW;
    if (input_action(app, KM_GP_ERASE)) t->tool = t->tool == GP_TOOL_ERASE ? GP_TOOL_DRAW : GP_TOOL_ERASE;
    if (input_action(app, KM_GP_BOX_ERASE)) app_gpencil_box_erase(app);
    if (input_action(app, KM_GP_RADIUS)) app_brush_modal_begin(app, 1);
    if (input_action(app, KM_GP_STRENGTH)) app_brush_modal_begin(app, 2);
    float* radius = gpx_tool_radius(t);
    if (input_action(app, KM_GP_SMALLER)) *radius = gpx_scaled_radius(*radius, false);
    if (input_action(app, KM_GP_BIGGER)) *radius = gpx_scaled_radius(*radius, true);
    if (input_action(app, KM_GP_BLANK_FRAME)) app_gpencil_blank_frame(app);
    if (input_action(app, KM_GP_KEY_MENU)) app_gpencil_menu(app, GP_MENU_KEYS);
    if (input_action(app, KM_GP_MATERIAL_MENU)) app_gpencil_menu(app, GP_MENU_MATERIAL);
    if (input_action(app, KM_GP_LAYER_MENU)) app_gpencil_menu(app, GP_MENU_LAYER);
}
