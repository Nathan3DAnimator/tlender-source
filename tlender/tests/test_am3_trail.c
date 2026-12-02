// Tests of the plan item AM9, the tools of the editable motion path (trail_tools.h). Included by test_am3.c after
// test_am3_lock.c.
#include "trail_tools.h"

// An empty keyed every 2 frames along a jittery line (frames 1 to 41), and an armature whose hand bone is keyed the
// same way.
static int am9_scene(Scene* s, int* arm, int* hand) {
    scene_init_empty(s);
    s->fps = 24.0f;
    s->frame_start = 1, s->frame_end = 41;
    int emp = scene_add_empty(s, v3(0, 0, 0));
    *arm = am11_scene_skel(s, &AM_CONVS[1], v3(3, 0, 0), 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    if (emp < 0 || *arm < 0) return -1;
    Armature* a = object_armature(s, &s->objects[*arm]);
    *hand = charmap_bone(a, a->charmap, CR_HAND_L);
    a->bones[*hand].connected = false;
    for (int f = 1; f <= 41; f += 2) {
        float t = (float)(f - 1) / 40.0f, jitter = ((f / 2) % 2 ? 1.0f : -1.0f) * 0.06f;
        s->objects[emp].loc = v3(2.0f * t, jitter, 0.5f + jitter * 0.5f);
        anim_key_object(s, emp, (float)f, KEY_LOC, 0, 0);
        a->bones[*hand].loc = v3(0.2f * t, jitter, -jitter);
        anim_key_bone(s, *arm, *hand, (float)f, KEY_LOC, 0, 0);
    }
    a->bones[*hand].loc = v3(0, 0, 0);
    anim_evaluate_scene(s, 1.0f);
    scene_update_world(s);
    return emp;
}

static void am9_curve_values(Scene* s, int object, const char* bone, float* out, int cap, int* n) {
    const Action* act = anim_object_action(s, object, 0, false);
    *n = 0;
    for (int c = 0; act && c < act->curve_count; c++) {
        if (strcmp(act->curves[c].bone, bone) != 0) continue;
        for (int k = 0; k < act->curves[c].count && *n < cap; k++) out[(*n)++] = act->curves[c].keys[k].value;
    }
}

static void test_am9_smooth(void) {
    printf("AM9: suavizar a trilha muda as keys\n");
    static Scene s;
    int arm, hand;
    int emp = am9_scene(&s, &arm, &hand);
    if (emp < 0) {
        CHECK(false, "cena");
        return;
    }
    int keys[64];
    int nk = trail_keyed_frames(&s, emp, -1, 0, keys, 64);
    float before[128], after[128];
    int nb, na;
    am9_curve_values(&s, emp, "", before, 128, &nb);
    float rough0 = trail_roughness(&s, emp, -1, 0);
    int moved = trail_smooth(&s, emp, -1, keys, nk, 0.5f, 0);
    am9_curve_values(&s, emp, "", after, 128, &na);
    float rough1 = trail_roughness(&s, emp, -1, 0);
    int changed = 0;
    for (int i = 0; i < nb && i < na; i++) changed += fabsf(before[i] - after[i]) > 1e-5f;
    int nk2 = trail_keyed_frames(&s, emp, -1, 0, keys, 64);
    printf("    objeto: %d keys, %d pontos movidos, %d valores de key mudaram; aspereza %.4f -> %.4f m\n", nk, moved, changed, (double)rough0, (double)rough1);
    CHECK(nk == 21 && moved == 19 && changed > 0 && na == nb && nk2 == nk && rough1 < 0.6f * rough0,
          "aceite: suavizar a trilha de um objeto muda as keys (%d valores), os mesmos %d quadros de key, a trilha fica menos áspera (%.4f para %.4f m)", changed, nk,
          (double)rough0, (double)rough1);
    // the first and the last key stay
    anim_evaluate_scene(&s, 1.0f);
    scene_update_world(&s);
    vec3 p1 = motion_trail_point(&s, emp, -1);
    CHECK(v3_len(v3_sub(p1, v3(0, -0.06f, 0.47f))) < 1e-5f, "a primeira key fica onde estava");
    // repeated, the path gets smoother still
    nk = trail_keyed_frames(&s, emp, -1, 0, keys, 64);
    for (int r = 0; r < 4; r++) trail_smooth(&s, emp, -1, keys, nk, 0.5f, 0);
    float rough2 = trail_roughness(&s, emp, -1, 0);
    CHECK(rough2 < rough1, "passar o pincel de novo suaviza mais (%.4f m)", (double)rough2);
    // a bone (the hand, free to move): its location keys change
    int hk[64];
    int nh = trail_keyed_frames(&s, arm, hand, 0, hk, 64);
    Armature* a = object_armature(&s, &s.objects[arm]);
    am9_curve_values(&s, arm, a->bones[hand].name, before, 128, &nb);
    float hr0 = trail_roughness(&s, arm, hand, 0);
    int hm = trail_smooth(&s, arm, hand, hk + 5, 6, 1.0f, 0); // only part of the path: frames of keys 5..10
    a = object_armature(&s, &s.objects[arm]);
    am9_curve_values(&s, arm, a->bones[hand].name, after, 128, &na);
    float hr1 = trail_roughness(&s, arm, hand, 0);
    int ch = 0;
    for (int i = 0; i < nb && i < na; i++) ch += fabsf(before[i] - after[i]) > 1e-5f;
    CHECK(nh == 21 && hm == 6 && ch > 0 && hr1 < hr0, "osso da mão: só os 6 pontos sob o pincel mudam (%d), as keys mudam (%d valores) e a trilha fica menos áspera",
          hm, ch);
    // a locked layer is not touched
    s.layers[0].lock = true;
    CHECK(trail_smooth(&s, emp, -1, keys, nk, 0.5f, 0) == 0, "camada travada: nada muda");
    s.layers[0].lock = false;
    scene_clear(&s);
}

static void test_am9_retime(void) {
    printf("AM9: alça de tempo\n");
    static Scene s;
    int arm, hand;
    int emp = am9_scene(&s, &arm, &hand);
    if (emp < 0) {
        CHECK(false, "cena");
        return;
    }
    anim_evaluate_scene(&s, 11.0f);
    scene_update_world(&s);
    vec3 at11 = motion_trail_point(&s, emp, -1);
    int got = trail_retime(&s, emp, -1, 11, 12, 0);
    anim_evaluate_scene(&s, 12.0f);
    scene_update_world(&s);
    vec3 at12 = motion_trail_point(&s, emp, -1);
    int keys[64];
    int nk = trail_keyed_frames(&s, emp, -1, 0, keys, 64);
    bool has12 = false, has11 = false;
    for (int i = 0; i < nk; i++) has12 = has12 || keys[i] == 12, has11 = has11 || keys[i] == 11;
    CHECK(got == 12 && has12 && !has11 && nk == 21 && v3_len(v3_sub(at11, at12)) < 1e-5f,
          "a key do quadro 11 vai para o 12: o ponto da trilha agora está no quadro 12, no mesmo lugar");
    // it stops before the next key (13) and the previous (9)
    got = trail_retime(&s, emp, -1, 12, 20, 0);
    int back = trail_retime(&s, emp, -1, got, 2, 0);
    CHECK(got == 12 && back == 10, "não passa da key seguinte (para no 12, a seguinte é o 13) nem da anterior (para no 10, a anterior é o 9): %d e %d", got, back);
    CHECK(trail_retime(&s, emp, -1, 14, 15, 0) == 14, "quadro sem key: nada muda");
    scene_clear(&s);
}

static void test_am9_zoetrope(void) {
    printf("AM9: zoetrópio\n");
    int frames[17], offset[17];
    int n = zoetrope_frames(20, 3, 2, 1, 100, frames, offset, 17);
    bool ok = n == 7 && frames[0] == 14 && frames[3] == 20 && frames[6] == 26 && offset[0] == -3 && offset[6] == 3;
    int edge = zoetrope_frames(2, 3, 2, 1, 100, frames, offset, 17);
    CHECK(ok && edge == 4 && frames[0] == 2 && offset[0] == 0, "3 poses de cada lado de 2 em 2 quadros: 14 a 26; perto do início da cena só as que existem (%d)", edge);
}

static void test_am9_all(void) {
    test_am9_smooth();
    test_am9_retime();
    test_am9_zoetrope();
}
