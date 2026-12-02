// The live capture window (plan item I15; livecap.h, livecap_scene.h): Window > Captura ao vivo. A port is opened only
// when the user presses Connect; what comes in poses a source skeleton made from what the sender says ("Captura ao
// vivo"), the chosen character through the retarget (AM11) and the chosen face's ARKit shape keys, live, without keys.
// Record keeps every frame received; Stop turns the take into ordinary keys on a new animation layer from the current
// frame. The delay shown is Tlender's part: from the packet's arrival to the character and the face posed.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "charmap.h"
#include "i18n.h"
#include "livecap.h"
#include "livecap_scene.h"
#include "platform.h"
#include "pose_drag.h"
#include "retarget.h"
#include "ui.h"

static struct {
    bool open;
    int port;
    LiveReceiver* rx;
    char err[96];
    LiveFrame frame;
    LiveRig rig;
    int body, face;              // the character (armature with a character definition) and the face mesh; -1: none
    Retarget* rt;                // the live retarget onto the character
    PoseSnap saved;              // the character's pose before the live preview
    int bound_body;
    // counters
    int packets, packets_window;
    double window_t0, rate;      // packets per second over the last second
    double last_arrival;
    double delay_ms, delay_sum_ms, delay_worst_ms;
    int delay_count;
    // the take
    bool recording;
    LiveTake take;
    LiveBakeReport report;
    bool has_report;
    int report_layer;
    double report_seconds;   // the length of the last take baked
} g_lc = { .port = LC_DEFAULT_PORT, .body = -1, .face = -1, .bound_body = -1, .rig = { .object = -1 }, .report_layer = -1 };

void ui_livecap_open(App* app) {
    (void)app;
    g_lc.open = true;
}

static void preview_stop(App* app) {
    Scene* s = &app->scene;
    if (g_lc.rt) {
        Armature* da = g_lc.bound_body >= 0 && g_lc.bound_body < s->object_count ? object_armature(s, &s->objects[g_lc.bound_body]) : NULL;
        if (da && g_lc.saved.count == da->bone_count) posesnap_restore(&g_lc.saved, da);
        posesnap_free(&g_lc.saved);
        retarget_free(g_lc.rt);
        g_lc.rt = NULL;
    }
    g_lc.bound_body = -1;
}

static bool character_ok(const Scene* s, int o) {
    if (o < 0 || o >= s->object_count || s->objects[o].type != OBJ_ARMATURE || o == g_lc.rig.object) return false;
    const Armature* a = object_armature((Scene*)s, &s->objects[o]);
    return a && a->charmap && charmap_bone(a, a->charmap, CR_HIPS) >= 0;
}

static bool face_ok(const Scene* s, int o) { return livecap_face_count(s, o) > 0; }

static void preview_bind(App* app) {
    Scene* s = &app->scene;
    if (g_lc.bound_body == g_lc.body && g_lc.rt) return;
    preview_stop(app);
    if (g_lc.rig.object < 0 || !character_ok(s, g_lc.body)) return;
    Armature* da = object_armature(s, &s->objects[g_lc.body]);
    RetargetParams p;
    retarget_params_default(&p);
    g_lc.rt = retarget_new();
    if (!g_lc.rt || !posesnap_take(&g_lc.saved, da) || !retarget_bake_bind(s, g_lc.rig.object, g_lc.body, &p, g_lc.rt)) {
        retarget_free(g_lc.rt);
        g_lc.rt = NULL;
        posesnap_free(&g_lc.saved);
        return;
    }
    g_lc.bound_body = g_lc.body;
}

bool ui_livecap_connect(App* app, int port) {
    ui_livecap_disconnect(app);
    g_lc.rx = livecap_open(port, g_lc.err, sizeof g_lc.err);
    if (!g_lc.rx) {
        app_set_status(app, TR("Captura ao vivo: não foi possível abrir a porta (%s)"), g_lc.err);
        return false;
    }
    g_lc.port = port;
    livecap_frame_clear(&g_lc.frame);
    g_lc.packets = g_lc.packets_window = 0;
    g_lc.window_t0 = tl_time_seconds(), g_lc.rate = 0.0;
    g_lc.delay_ms = g_lc.delay_sum_ms = g_lc.delay_worst_ms = 0.0, g_lc.delay_count = 0;
    g_lc.err[0] = '\0';
    // a source skeleton left by an earlier session is used again
    Scene* s = &app->scene;
    if (g_lc.rig.object < 0 || !livecap_source_find(s, g_lc.rig.object, &g_lc.rig))
        for (int o = 0; o < s->object_count; o++)
            if (strcmp(s->objects[o].name, TR("Captura ao vivo")) == 0 && livecap_source_find(s, o, &g_lc.rig)) break;
    app_set_status(app, TR("Captura ao vivo: esperando na porta UDP %d (protocolo VMC)"), port);
    return true;
}

static void bake_take(App* app);

void ui_livecap_disconnect(App* app) {
    if (g_lc.recording) bake_take(app);
    preview_stop(app);
    livecap_close(g_lc.rx);
    g_lc.rx = NULL;
    app_evaluate(app);
}

void ui_livecap_set_targets(int body_object, int face_object) { g_lc.body = body_object, g_lc.face = face_object; }

void ui_livecap_record(App* app, bool on) {
    if (on == g_lc.recording) return;
    if (on) {
        livetake_free(&g_lc.take);
        g_lc.recording = true;
        app_set_status(app, "%s", TR("Captura ao vivo: gravando"));
    } else bake_take(app);
}

void ui_livecap_stats(LiveCapStats* st) {
    memset(st, 0, sizeof *st);
    st->connected = g_lc.rx != NULL;
    st->packets = g_lc.packets;
    st->source_object = g_lc.rig.object;
    st->delay_mean_ms = g_lc.delay_count ? g_lc.delay_sum_ms / g_lc.delay_count : 0.0;
    st->delay_worst_ms = g_lc.delay_worst_ms;
    st->delay_count = g_lc.delay_count;
    st->recording = g_lc.recording;
    st->take_seconds = g_lc.recording ? livetake_seconds(&g_lc.take) : g_lc.report_seconds;
    st->has_report = g_lc.has_report;
    st->frames = g_lc.report.frames;
    st->source_keys = g_lc.report.source_keys;
    st->shape_keys = g_lc.report.shape_keys;
    st->body_bones_keyed = g_lc.report.rt.bones_keyed;
    st->layer = g_lc.report_layer;
}

static void bake_take(App* app) {
    Scene* s = &app->scene;
    g_lc.recording = false;
    if (g_lc.take.count < 2) {
        livetake_free(&g_lc.take);
        app_set_status(app, "%s", TR("Captura ao vivo: nada gravado"));
        return;
    }
    preview_stop(app); // the character gets its pose back before the keys are made
    char name[TL_LAYER_NAME_LEN];
    snprintf(name, sizeof name, "%s %.1f s", TR("Captura"), livetake_seconds(&g_lc.take));
    int layer = anim_layer_add(s, name, LAYER_OVERRIDE);
    if (layer < 0) {
        app_set_status(app, "%s", TR("Captura ao vivo: não há mais camadas de animação livres"));
        livetake_free(&g_lc.take);
        return;
    }
    LiveBakeReport rep;
    int body = character_ok(s, g_lc.body) ? g_lc.body : -1;
    int face = face_ok(s, g_lc.face) ? g_lc.face : -1;
    g_lc.report_seconds = livetake_seconds(&g_lc.take);
    int frames = livecap_take_bake(s, &g_lc.take, g_lc.rig.object >= 0 ? &g_lc.rig : NULL, body, face, s->frame_current, layer, &rep);
    livetake_free(&g_lc.take);
    if (!frames) {
        anim_layer_remove(s, layer);
        app_set_status(app, "%s", TR("Captura ao vivo: nada foi feito"));
        return;
    }
    g_lc.report = rep, g_lc.has_report = true, g_lc.report_layer = layer;
    undo_push(app, N_("Gravar take da captura ao vivo"));
    app_evaluate(app);
    app_set_status(app, TR("Captura ao vivo: take de %d quadros na camada %s (%d keys no esqueleto, %d no rosto, %d ossos do personagem)"), frames,
                   s->layers[layer].name, rep.source_keys, rep.shape_keys, rep.rt.bones_keyed);
}

// Every redraw (the window open or not): what came in poses the scene.
void ui_livecap_update(App* app) {
    if (!g_lc.rx) return;
    Scene* s = &app->scene;
    double arrival = 0.0;
    int n = livecap_poll(g_lc.rx, &g_lc.frame, &arrival);
    double now = tl_time_seconds();
    if (now - g_lc.window_t0 >= 1.0) {
        g_lc.rate = g_lc.packets_window / (now - g_lc.window_t0);
        g_lc.packets_window = 0, g_lc.window_t0 = now;
    }
    if (!n) return;
    g_lc.packets += n, g_lc.packets_window += n;
    g_lc.last_arrival = arrival;
    if (g_lc.rig.object >= 0 && (g_lc.rig.object >= s->object_count || !livecap_source_find(s, g_lc.rig.object, &g_lc.rig))) g_lc.rig.object = -1;
    if (g_lc.rig.object < 0 && g_lc.frame.has_bone[LCB_HIPS] && g_lc.frame.has_bone[LCB_SPINE] && g_lc.frame.has_bone[LCB_HEAD]) {
        if (livecap_source_build(s, &g_lc.frame, TR("Captura ao vivo"), &g_lc.rig) >= 0) undo_push(app, N_("Esqueleto da captura ao vivo"));
    }
    if (g_lc.rig.object >= 0) {
        livecap_source_pose(s, &g_lc.rig, &g_lc.frame);
        preview_bind(app);
        if (g_lc.rt) {
            Armature* sa = object_armature(s, &s->objects[g_lc.rig.object]);
            Armature* da = object_armature(s, &s->objects[g_lc.bound_body]);
            retarget_pose(g_lc.rt, sa, sa->charmap, da, da->charmap, g_lc.rate > 1.0 ? (float)(1.0 / g_lc.rate) : 0.0f, NULL);
        }
    }
    if (face_ok(s, g_lc.face)) livecap_face_apply(s, g_lc.face, &g_lc.frame);
    scene_update_world(s);
    double d = (tl_time_seconds() - arrival) * 1000.0;
    g_lc.delay_ms = d, g_lc.delay_sum_ms += d, g_lc.delay_count++;
    if (d > g_lc.delay_worst_ms) g_lc.delay_worst_ms = d;
    if (g_lc.recording) livetake_add(&g_lc.take, arrival, &g_lc.frame);
}

static const char* object_label(const Scene* s, int o) { return o >= 0 && o < s->object_count ? s->objects[o].name : TR("(nenhum)"); }

void ui_livecap_draw(App* app) {
    ui_livecap_update(app);
    if (!g_lc.open) return;
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    igSetNextWindowSize(V2(460.0f * sc, 400.0f * sc), ImGuiCond_FirstUseEver);
    bool open = true;
    if (igBegin(TR("Captura ao vivo"), &open, ImGuiWindowFlags_NoCollapse)) {
        igTextWrapped("%s", TR("Recebe o protocolo VMC (OSC por UDP): o rosto em 52 formas do ARKit e o corpo em ossos humanoides, de um "
                               "rastreador no celular ou no PC (VSeeFace, XR Animator, Warudo e outros que enviam VMC)."));
        igSeparator();
        bool on = g_lc.rx != NULL;
        igSetNextItemWidth(110.0f * sc);
        igBeginDisabled(on);
        igInputInt(TR("Porta UDP"), &g_lc.port, 1, 100, 0);
        igEndDisabled();
        if (g_lc.port < 1) g_lc.port = 1;
        if (g_lc.port > 65535) g_lc.port = 65535;
        igSameLine(0, -1);
        if (!on ? igButton(TR("Conectar"), V2(0, 0)) : igButton(TR("Desconectar"), V2(0, 0))) {
            if (!on) ui_livecap_connect(app, g_lc.port);
            else ui_livecap_disconnect(app);
        }
        if (g_lc.err[0]) igTextColored(V4(1.0f, 0.45f, 0.4f, 1.0f), TR("Erro: %s"), g_lc.err);
        // the character and the face
        igSetNextItemWidth(220.0f * sc);
        if (igBeginCombo(TR("Personagem (corpo)"), object_label(s, g_lc.body), 0)) {
            if (igSelectable_Bool(TR("(nenhum)"), g_lc.body < 0, 0, V2(0, 0))) g_lc.body = -1;
            for (int o = 0; o < s->object_count; o++) {
                if (!character_ok(s, o)) continue;
                igPushID_Int(o);
                if (igSelectable_Bool(s->objects[o].name, g_lc.body == o, 0, V2(0, 0))) g_lc.body = o;
                igPopID();
            }
            igEndCombo();
        }
        igSetNextItemWidth(220.0f * sc);
        if (igBeginCombo(TR("Rosto (formas do ARKit)"), object_label(s, g_lc.face), 0)) {
            if (igSelectable_Bool(TR("(nenhum)"), g_lc.face < 0, 0, V2(0, 0))) g_lc.face = -1;
            for (int o = 0; o < s->object_count; o++) {
                if (!face_ok(s, o)) continue;
                igPushID_Int(o);
                char label[160];
                snprintf(label, sizeof label, TR("%s (%d de 52)"), s->objects[o].name, livecap_face_count(s, o));
                if (igSelectable_Bool(label, g_lc.face == o, 0, V2(0, 0))) g_lc.face = o;
                igPopID();
            }
            igEndCombo();
        }
        igTextDisabled("%s", TR("O personagem precisa de uma definição de personagem (Pose e movimento); o rosto, de shape keys com os nomes do ARKit."));
        igSeparator();
        if (on) {
            int bones = 0, shapes = 0;
            for (int b = 0; b < LCB_COUNT; b++) bones += g_lc.frame.has_bone[b];
            for (int k = 0; k < LC_ARKIT_COUNT; k++) shapes += g_lc.frame.has_blend[k];
            igText(TR("Pacotes: %d (%.0f por segundo)"), g_lc.packets, g_lc.rate);
            igText(TR("Ossos recebidos: %d; formas do rosto: %d de 52"), bones, shapes);
            if (g_lc.delay_count)
                igText(TR("Atraso no Tlender (chegada até a pose): %.2f ms; médio %.2f ms; pior %.2f ms"), g_lc.delay_ms, g_lc.delay_sum_ms / g_lc.delay_count,
                       g_lc.delay_worst_ms);
            else igTextDisabled("%s", TR("Nada recebido ainda."));
            igText(TR("Esqueleto de origem: %s"), object_label(s, g_lc.rig.object));
        }
        igSeparator();
        igBeginDisabled(!on);
        if (!g_lc.recording) {
            if (igButton(TR("Gravar"), V2(0, 0))) ui_livecap_record(app, true);
        } else {
            if (igButton(TR("Parar e criar keys"), V2(0, 0))) ui_livecap_record(app, false);
            igSameLine(0, -1);
            igText(TR("Gravando: %.1f s"), livetake_seconds(&g_lc.take));
        }
        igEndDisabled();
        if (g_lc.has_report && g_lc.report_layer >= 0 && g_lc.report_layer < s->layer_count)
            igTextWrapped(TR("Último take: %d quadros na camada %s; %d keys no esqueleto de origem, %d no rosto, %d ossos do personagem com keys."),
                          g_lc.report.frames, s->layers[g_lc.report_layer].name, g_lc.report.source_keys, g_lc.report.shape_keys,
                          g_lc.report.rt.bones_keyed);
    }
    igEnd();
    if (!open) g_lc.open = false; // the connection stays until Disconnect
}
