// Tests of the plan item AM8, Motion Check (motion_check.h). Included by test_am3.c after test_am3_skel.c.
#include "motion_check.h"
#include "pose_lock.h"

// A clip of 40 frames keyed on every role bone: the character stands with the arms down. `defects`: the four defects
// of the acceptance are planted in it (else it is clean):
//   frames 6 to 15: the left foot slides (the thigh opens a little more each frame: the foot drags along the floor);
//   frame 22: the head turns 40 degrees for one frame (inside its limit: only a pop);
//   frames 28 to 31: the hips sink 5 cm with the legs straight (both feet go through the floor);
//   frames 35 to 37: the left knee bends 25 degrees the wrong way (reached and left over a frame each side, slowly
//   enough not to be a pop).
static void am8_pose(Armature* a, const CharMap* m, int frame, bool defects) {
    am11_rest(a);
    charpose_apply(a, m, 0.0f);
    vec3 X = v3(1, 0, 0), Y = v3(0, 1, 0);
    am11_turn(a, m, CR_UPPER_ARM_L, Y, 70.0f);
    am11_turn(a, m, CR_UPPER_ARM_R, Y, -70.0f);
    am11_turn(a, m, CR_FOREARM_L, X, -15.0f);
    am11_turn(a, m, CR_FOREARM_R, X, -15.0f);
    if (!defects) {
        armature_update(a);
        return;
    }
    if (frame >= 6 && frame <= 15) am11_turn(a, m, CR_THIGH_L, Y, -0.4f * (float)(frame - 5));
    if (frame > 15 && frame < 20) am11_turn(a, m, CR_THIGH_L, Y, -4.0f); // it stays where it slid to, then steps back
    if (frame == 22) am11_turn(a, m, CR_HEAD, v3(0, 0, 1), 40.0f);
    if (frame >= 28 && frame <= 31) {
        int hips = charmap_control(a, m, CR_HIPS);
        armature_update(a);
        armature_set_pose_matrix(a, hips, mat4_mul(mat4_translate(v3(0, 0, -0.05f)), a->bones[hips].pose));
    }
    if (frame >= 34 && frame <= 38) am11_turn(a, m, CR_SHIN_L, X, frame == 34 || frame == 38 ? -12.0f : -25.0f);
    armature_update(a);
}

static int am8_scene(Scene* s, bool defects) {
    scene_init_empty(s);
    s->fps = 30.0f;
    s->frame_start = 1, s->frame_end = 40;
    int o = am11_scene_skel(s, &AM_CONVS[1], v3(0, 0, 0), 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    if (o < 0) return -1;
    Armature* a = object_armature(s, &s->objects[o]);
    charlimit_preset_human(a->charmap);
    for (int f = 1; f <= 40; f++) {
        am8_pose(a, a->charmap, f, defects);
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            int b = charmap_bone(a, a->charmap, r);
            if (b >= 0) anim_key_bone(s, o, b, (float)f, KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
        }
    }
    am11_rest(a);
    return o;
}

static const MotionIssue* am8_find(const MotionIssue* is, int n, int kind, int role) {
    for (int i = 0; i < n; i++)
        if (is[i].kind == kind && (role == CR_NONE || is[i].role == role)) return &is[i];
    return NULL;
}

static int am8_count(const MotionIssue* is, int n, int kind) {
    int c = 0;
    for (int i = 0; i < n; i++) c += is[i].kind == kind;
    return c;
}

static void test_am8_detect(void) {
    printf("AM8: Motion Check acha os 4 defeitos plantados\n");
    static Scene s;
    MotionIssue is[64];
    char text[256];
    // the clean clip has nothing
    int o = am8_scene(&s, false);
    int n = o >= 0 ? motion_check(&s, o, 1, 40, NULL, is, 64) : -1;
    CHECK(n == 0, "ação limpa (parado, braços para baixo): nenhum problema (%d)", n);
    scene_clear(&s);
    o = am8_scene(&s, true);
    if (o < 0) {
        CHECK(false, "cena com os defeitos");
        return;
    }
    s.frame_current = 3;
    n = motion_check(&s, o, 1, 40, NULL, is, 64);
    for (int i = 0; i < n && i < 64; i++) {
        motion_check_text(&is[i], text, sizeof text);
        printf("    %s\n", text);
    }
    const MotionIssue* slide = am8_find(is, n, MCK_FOOT_SLIDE, CR_FOOT_L);
    const MotionIssue* pop = am8_find(is, n, MCK_JOINT_POP, CR_HEAD);
    const MotionIssue* fl = am8_find(is, n, MCK_FOOT_FLOOR, CR_FOOT_L);
    const MotionIssue* fr = am8_find(is, n, MCK_FOOT_FLOOR, CR_FOOT_R);
    const MotionIssue* lim = am8_find(is, n, MCK_LIMIT, CR_SHIN_L);
    CHECK(slide && slide->frame_start == 5 && slide->frame_end == 15 && slide->value > 0.05f && slide->value < 0.5f,
          "pé deslizando: pé esquerdo, quadros %d a %d, %.1f cm/s (plantado: 6 a 15)", slide ? slide->frame_start : 0, slide ? slide->frame_end : 0,
          slide ? (double)(slide->value * 100.0f) : 0.0);
    CHECK(pop && !pop->flip && pop->frame_start == 22 && pop->frame_end == 23 && pop->value > 38.0f && pop->value < 42.0f,
          "junta estourando: cabeça, quadros %d a %d (o salto e a volta), %.0f graus (plantado: quadro 22, 40 graus)", pop ? pop->frame_start : 0,
          pop ? pop->frame_end : 0, pop ? (double)pop->value : 0.0);
    CHECK(fl && fr && fl->frame_start == 28 && fl->frame_end == 31 && fabsf(fl->value - 0.05f) < 0.002f && am8_count(is, n, MCK_FOOT_FLOOR) == 2,
          "pé atravessando o chão: os dois pés, quadros %d a %d, %.1f cm (plantado: 28 a 31, 5 cm)", fl ? fl->frame_start : 0, fl ? fl->frame_end : 0,
          fl ? (double)(fl->value * 100.0f) : 0.0);
    CHECK(lim && lim->frame_start >= 34 && lim->frame_start <= 35 && lim->frame_end >= 37 && lim->frame_end <= 38 && lim->value > 15.0f && lim->value < 26.0f,
          "limite violado: canela esquerda (o joelho dobra para trás), quadros %d a %d, %.0f graus além do limite (plantado: 25 graus para trás nos quadros 35 a 37)",
          lim ? lim->frame_start : 0, lim ? lim->frame_end : 0, lim ? (double)lim->value : 0.0);
    CHECK(am8_count(is, n, MCK_FOOT_SLIDE) == 1 && am8_count(is, n, MCK_JOINT_POP) == 1 && am8_count(is, n, MCK_LIMIT) == 1 && s.frame_current == 3,
          "nenhum alarme a mais: %d deslizes, %d estouros, %d limites (um de cada), e a cena fica no quadro em que estava", am8_count(is, n, MCK_FOOT_SLIDE),
          am8_count(is, n, MCK_JOINT_POP), am8_count(is, n, MCK_LIMIT));
    // a quaternion that flips sign: the same pose written with the other sign at a key
    Armature* a = object_armature(&s, &s.objects[o]);
    int head = charmap_bone(a, a->charmap, CR_NECK1);
    anim_evaluate_scene(&s, 10.0f);
    for (int c = 0; c < 4; c++) a->bones[head].quat[c] = -a->bones[head].quat[c];
    for (int f = 10; f <= 40; f++) {
        float q[4];
        memcpy(q, a->bones[head].quat, sizeof q);
        anim_evaluate_scene(&s, (float)f);
        memcpy(a->bones[head].quat, q, sizeof q);
        anim_key_bone(&s, o, head, (float)f, KEY_ROT, 0, 0);
    }
    n = motion_check(&s, o, 1, 40, NULL, is, 64);
    const MotionIssue* flip = am8_find(is, n, MCK_JOINT_POP, CR_NECK1);
    CHECK(flip && flip->flip && flip->frame_start == 10, "quaternion que troca de sinal no pescoço, no quadro %d: achado como estouro por troca de sinal",
          flip ? flip->frame_start : 0);
    scene_clear(&s);
}

static void test_am8_fix(void) {
    printf("AM8: corrigir\n");
    static Scene s;
    MotionIssue is[64];
    int o = am8_scene(&s, true);
    if (o < 0) {
        CHECK(false, "cena com os defeitos");
        return;
    }
    int n = motion_check(&s, o, 1, 40, NULL, is, 64), n0 = n;
    int layer = anim_layer_add(&s, "Correção", LAYER_ADDITIVE);
    const Action* base = anim_object_action(&s, o, 0, false);
    int base_keys = 0;
    for (int c = 0; base && c < base->curve_count; c++) base_keys += base->curves[c].count;
    static const int kinds[4] = { MCK_FOOT_SLIDE, MCK_JOINT_POP, MCK_FOOT_FLOOR, MCK_LIMIT };
    static const char* const names[4] = { "pé deslizando", "junta estourando", "pé atravessando o chão", "limite violado" };
    for (int k = 0; k < 4; k++) {
        int fixed = 0, guard = 0;
        float before = 0.0f;
        const MotionIssue* it;
        while ((it = am8_find(is, n, kinds[k], CR_NONE)) != NULL && guard++ < 6) {
            MotionIssue copy = *it;
            before = fmaxf(before, copy.value);
            int frames = motion_check_fix(&s, o, &copy, NULL, layer);
            fixed += frames > 0;
            n = motion_check(&s, o, 1, 40, NULL, is, 64);
            if (!frames) break;
        }
        int left = am8_count(is, n, kinds[k]);
        for (int i = 0; getenv("AM8_DEBUG") && i < n && i < 64; i++) {
            char t[256];
            motion_check_text(&is[i], t, sizeof t);
            printf("      depois de %s: %s\n", names[k], t);
        }
        CHECK(fixed > 0 && left == 0, "%s: %d correção(ões), sobram %d (antes: %.3f)", names[k], fixed, left, (double)before);
    }
    for (int i = 0; i < n && i < 64; i++) {
        char t[256];
        motion_check_text(&is[i], t, sizeof t);
        printf("    sobrou: %s\n", t);
    }
    CHECK(n == 0, "depois das correções o Motion Check não acha mais nada (%d de %d)", n, n0);
    // the fixes are keys on the additive layer; the base layer is as it was; with the layer muted the defects are back
    const Action* fix = anim_object_action(&s, o, layer, false);
    base = anim_object_action(&s, o, 0, false);
    int keys = 0, now = 0;
    for (int c = 0; fix && c < fix->curve_count; c++) keys += fix->curves[c].count;
    for (int c = 0; base && c < base->curve_count; c++) now += base->curves[c].count;
    s.layers[layer].mute = true;
    int muted = motion_check(&s, o, 1, 40, NULL, is, 64);
    s.layers[layer].mute = false;
    CHECK(fix && keys > 0 && now == base_keys && muted == n0, "as correções são keys na camada aditiva (%d keys); a camada base não muda; com a camada muda os %d problemas voltam (%d)",
          keys, n0, muted);
    scene_clear(&s);
}

static void test_am8_all(void) {
    test_am8_detect();
    test_am8_fix();
}
