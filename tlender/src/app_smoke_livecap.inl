// TLENDER_SMOKE=livecap (plan item I15): live capture in the running program, with the network of this machine. A
// character (a skeleton with a character definition, taller than the sender's) and a face (a sphere with the ARKit
// shape keys jawOpen and eyeBlinkLeft) are made; Window > Captura ao vivo is opened and connected on a UDP port; the
// test sends VMC bundles to that port, one per redraw, the way a tracker does: the source skeleton appears, the
// character and the face follow live; Record, two seconds of motion, Stop: the take becomes keys on a new layer (the
// source, the character, the face). The delay from arrival to pose is read from the window. Undo goes back to the
// scene as it was. Ends "livecap: OK" or "livecap: FALHOU".
#include "livecap.h"
#include "livecap_scene.h"

static void sml_bundle(OscWriter* w, double t, float scale, bool with_time) {
    static const struct { int b; float x, y, z; } k[] = {
        { LCB_HIPS, 0, 0.95f, 0 },  { LCB_SPINE, 0, 0.10f, 0 },  { LCB_CHEST, 0, 0.15f, 0 }, { LCB_NECK, 0, 0.25f, 0 }, { LCB_HEAD, 0, 0.10f, 0 },
        { LCB_LEFT_SHOULDER, -0.03f, 0.20f, 0 }, { LCB_LEFT_UPPER_ARM, -0.12f, 0, 0 }, { LCB_LEFT_LOWER_ARM, -0.27f, 0, 0 }, { LCB_LEFT_HAND, -0.25f, 0, 0 },
        { LCB_RIGHT_SHOULDER, 0.03f, 0.20f, 0 }, { LCB_RIGHT_UPPER_ARM, 0.12f, 0, 0 }, { LCB_RIGHT_LOWER_ARM, 0.27f, 0, 0 }, { LCB_RIGHT_HAND, 0.25f, 0, 0 },
        { LCB_LEFT_UPPER_LEG, -0.09f, -0.05f, 0 }, { LCB_LEFT_LOWER_LEG, 0, -0.42f, 0 }, { LCB_LEFT_FOOT, 0, -0.40f, 0 }, { LCB_LEFT_TOES, 0, -0.06f, 0.13f },
        { LCB_RIGHT_UPPER_LEG, 0.09f, -0.05f, 0 }, { LCB_RIGHT_LOWER_LEG, 0, -0.42f, 0 }, { LCB_RIGHT_FOOT, 0, -0.40f, 0 }, { LCB_RIGHT_TOES, 0, -0.06f, 0.13f },
    };
    float ph = (float)(2.0 * TL_PI * t);
    osc_begin_bundle(w);
    if (with_time) osc_message(w, "/VMC/Ext/T", "f", t);
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        float h = 0.0f, ax = 0, ay = 0, az = 0;
        if (k[i].b == LCB_LEFT_UPPER_ARM) h = (50.0f + 30.0f * sinf(ph)) * TL_PI / 360.0f, az = 1;
        if (k[i].b == LCB_HEAD) h = 10.0f * sinf(ph) * TL_PI / 360.0f, ax = 1;
        float s = sinf(h);
        osc_message(w, "/VMC/Ext/Bone/Pos", "sfffffff", livecap_bone_name(k[i].b), (double)(k[i].x * scale), (double)(k[i].y * scale), (double)(k[i].z * scale),
                    (double)(ax * s), (double)(ay * s), (double)(az * s), (double)cosf(h));
    }
    osc_message(w, "/VMC/Ext/Blend/Val", "sf", "jawOpen", (double)(0.5f + 0.5f * sinf(ph * 2.0f)));
    osc_message(w, "/VMC/Ext/Blend/Val", "sf", "eyeBlinkLeft", 0.3);
    osc_message(w, "/VMC/Ext/Blend/Apply", "");
}

static bool livecap_step(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos, body, face, port, sent, src_before;
    static double t0;
    static unsigned char buf[8192];
    OscWriter w = { buf, 0, sizeof buf, false };
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0, sent = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        undo_push(app, "livecap: antes");
        // the character: a skeleton with a character definition, 1.15 times the sender's size
        LiveFrame f;
        livecap_frame_clear(&f);
        sml_bundle(&w, 0.0, 1.15f, false);
        livecap_parse_osc(buf, w.len, &f);
        LiveRig cr;
        body = livecap_source_build(s, &f, "Personagem", &cr);
        if (body >= 0) s->objects[body].loc = v3(1.5f, 0, 0);
        face = scene_add_primitive(s, PRIM_UV_SPHERE, v3(-1.5f, 0, 1.6f));
        Mesh* fm = face >= 0 ? &s->meshes[s->objects[face].mesh] : NULL;
        if (fm) shapekey_add(fm, "Basis", false), shapekey_add(fm, "jawOpen", false), shapekey_add(fm, "eyeBlinkLeft", false);
        if (body < 0 || !fm) bad++;
        src_before = s->object_count;
        ui_livecap_open(app);
        ui_livecap_set_targets(body, face);
        port = 0;
        for (int p = 39570; p < 39590 && !port; p++)
            if (ui_livecap_connect(app, p)) port = p;
        sm_log("livecap: personagem %d, rosto %d, porta UDP %d", body, face, port);
        if (!port) {
            bad++;
            stage = 9;
        } else stage = 1;
        return true;
    }
    if (stage == 1 || stage == 2) {
        // one bundle per redraw; the window polls and poses before the next one
        double t = sent / 60.0;
        sml_bundle(&w, t, 1.0f, true);
        if (!livecap_send_local(port, buf, w.len)) bad++;
        sent++;
        if (stage == 1 && sent == 10) {
            LiveCapStats st;
            ui_livecap_stats(&st);
            Mesh* fm = &s->meshes[s->objects[face].mesh];
            int jk = shapekey_find(fm, "jawOpen");
            float jaw = jk > 0 ? fm->sk->keys[jk].value : -1.0f;
            sm_log("livecap: 10 pacotes enviados, %d recebidos; esqueleto de origem %d; jawOpen no rosto = %.2f", st.packets, st.source_object, (double)jaw);
            if (st.packets < 5 || st.source_object < 0 || st.source_object < src_before - 1 || jaw < 0.0f) bad++;
            ui_livecap_record(app, true);
            t0 = tl_time_seconds();
            stage = 2;
        }
        if (stage == 2 && sent >= 10 + 120) stage = 3;
        return true;
    }
    if (stage == 3) {
        ui_livecap_record(app, false);
        LiveCapStats st;
        ui_livecap_stats(&st);
        sm_log("livecap: take de %.1f s gravado em %.1f s de relógio: %d quadros, %d keys no esqueleto de origem, %d no rosto, %d ossos do personagem com keys", st.take_seconds,
               tl_time_seconds() - t0, st.frames, st.source_keys, st.shape_keys, st.body_bones_keyed);
        sm_log("livecap: atraso no Tlender (chegada até a pose) em %d quadros: médio %.3f ms, pior %.3f ms", st.delay_count, st.delay_mean_ms, st.delay_worst_ms);
        if (!st.has_report || st.frames < 40 || st.source_keys <= 0 || st.shape_keys <= 0 || st.body_bones_keyed < 10 || st.layer < 0) bad++;
        if (st.delay_count < 100 || st.delay_mean_ms > 16.0) bad++;
        // the keys play: the character's left hand moves between two frames of the take
        Armature* da = object_armature(s, &s->objects[body]);
        int hand = charmap_bone(da, da->charmap, CR_HAND_L);
        float zmin = 1e9f, zmax = -1e9f;
        for (int fr = s->frame_current; hand >= 0 && fr < s->frame_current + 40; fr += 4) {
            anim_evaluate_scene(s, (float)fr);
            scene_update_world(s);
            float z = bone_pose_head(&da->bones[hand]).z;
            zmin = fminf(zmin, z), zmax = fmaxf(zmax, z);
        }
        sm_log("livecap: a mão esquerda do personagem anda %.3f m na altura ao tocar o take", (double)(zmax - zmin));
        if (!(zmax - zmin > 0.05f)) bad++;
        ui_livecap_disconnect(app);
        stage = 9;
        return true;
    }
    app_undo_goto(app, base_pos + 1);
    app_undo_goto(app, base_pos);
    sm_log("livecap: desfeito, a cena tem %d objetos", s->object_count);
    sm_log(bad ? "livecap: FALHOU (%d coisa(s) fora do esperado)" : "livecap: OK (%d coisa(s) fora do esperado)", bad);
    stage = 0;
    return false;
}
