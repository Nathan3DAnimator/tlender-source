// Tests of the spaces and world-transform tools (anim_space.h; included by test_core.c, `tlender_tests an-espacos` runs
// only these): a space switch keeps the world pose of every frame (to the world, to another bone, an object to a bone,
// an auto-rig "Space" value), the temporary space there and back, copy / paste of the world transform (one pose, a
// range, mirrored), sticky (held in the world with its fades, the frames outside unchanged), smart bake only on the
// keyed frames (and every N), keying groups keying their members, the previews and the .tlend round trip of a group.
#include "anim_space.h"
#include "autorig.h"
#include "channel_set.h"

#include "constraint_stack.h"
#include "rig.h"

enum { ANS_FIRST = 1, ANS_LAST = 41 };

static int find_object_by_name_ans(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int ans_cmp_int(const void* x, const void* y) {
    int a = *(const int*)x, b = *(const int*)y;
    return (a > b) - (a < b);
}

typedef struct AnsRig {
    int arm, ball;
    int root, hips, foot, hand, prop, ctrl;
} AnsRig;

static void ans_quat_z(Bone* b, float ang) {
    b->quat[0] = cosf(ang * 0.5f);
    b->quat[1] = 0.0f;
    b->quat[2] = 0.0f;
    b->quat[3] = sinf(ang * 0.5f);
}

// An armature that walks (the object and its root move), with hips that turn, a foot control and a free control under
// the root, a hand under the hips, and an animated empty "Ball".
static void ans_scene(Scene* s, AnsRig* r) {
    scene_init_empty(s);
    s->frame_start = ANS_FIRST;
    s->frame_end = ANS_LAST;
    r->arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[r->arm]);
    r->root = 0;
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "%s", "root");
    r->hips = armature_add_bone(a, "hips", v3(0, 0, 1), v3(0, 0, 1.3f));
    r->foot = armature_add_bone(a, "foot.L", v3(0.2f, 0, 0.1f), v3(0.2f, -0.3f, 0.1f));
    r->hand = armature_add_bone(a, "hand.L", v3(0.6f, 0, 1.2f), v3(0.9f, 0, 1.2f));
    r->prop = armature_add_bone(a, "prop", v3(-0.5f, 0, 0.5f), v3(-0.5f, 0, 0.8f));
    r->ctrl = armature_add_bone(a, "ctrl", v3(0, 0.5f, 0.5f), v3(0, 0.5f, 0.8f));
    a->bones[r->hips].parent = r->root;
    a->bones[r->foot].parent = r->root;
    a->bones[r->hand].parent = r->hips;
    a->bones[r->prop].parent = r->root;
    a->bones[r->ctrl].parent = r->root;
    armature_update(a);
    for (int f = ANS_FIRST; f <= ANS_LAST; f += 20) { // the object moves and turns a little
        s->objects[r->arm].loc = v3((float)f * 0.05f, 0, 0);
        s->objects[r->arm].rot = v3(0, 0, (float)f * 0.01f);
        anim_key_object(s, r->arm, (float)f, KEY_LOC | KEY_ROT, 0, 0);
    }
    for (int f = ANS_FIRST; f <= ANS_LAST; f += 10) {
        a = object_armature(s, &s->objects[r->arm]);
        a->bones[r->root].loc = v3(0, (float)f * 0.03f, 0);
        anim_key_bone(s, r->arm, r->root, (float)f, KEY_LOC, 0, 0);
        ans_quat_z(&a->bones[r->hips], sinf((float)f * 0.2f) * 0.5f);
        anim_key_bone(s, r->arm, r->hips, (float)f, KEY_ROT, 0, 0);
    }
    const int ff[4] = { 1, 15, 30, 41 };
    for (int i = 0; i < 4; i++) {
        a = object_armature(s, &s->objects[r->arm]);
        a->bones[r->foot].loc = v3(0.1f * (float)i, 0.2f * (float)(i & 1), 0.05f * (float)i);
        ans_quat_z(&a->bones[r->foot], 0.3f * (float)i);
        anim_key_bone(s, r->arm, r->foot, (float)ff[i], KEY_LOC | KEY_ROT, 0, 0);
        ans_quat_z(&a->bones[r->hand], -0.4f * (float)i);
        anim_key_bone(s, r->arm, r->hand, (float)ff[i], KEY_ROT, 0, 0);
    }
    r->ball = scene_add_empty(s, v3(2, 0, 0));
    for (int f = ANS_FIRST; f <= ANS_LAST; f += 20) {
        s->objects[r->ball].loc = v3(2.0f, (float)f * 0.04f, (float)f * 0.02f);
        s->objects[r->ball].rot = v3(0, (float)f * 0.02f, 0);
        anim_key_object(s, r->ball, (float)f, KEY_LOC | KEY_ROT, 0, 0);
    }
    as_evaluate(s, ANS_FIRST);
}

// The world matrices of a control over the scene's frames.
static void ans_record(Scene* s, int object, int bone, mat4* out) {
    for (int f = ANS_FIRST; f <= ANS_LAST; f++) {
        as_evaluate(s, f);
        out[f - ANS_FIRST] = as_control_world(s, object, bone);
    }
}

static float ans_diff(mat4 a, mat4 b) {
    float e = 0.0f;
    for (int k = 0; k < 16; k++) e = fmaxf(e, fabsf(a.m[k] - b.m[k]));
    return e;
}

// The largest difference between the recorded matrices and the control now, over every frame.
static float ans_worst(Scene* s, int object, int bone, const mat4* want, int* worst_frame) {
    float worst = 0.0f;
    for (int f = ANS_FIRST; f <= ANS_LAST; f++) {
        as_evaluate(s, f);
        float e = ans_diff(as_control_world(s, object, bone), want[f - ANS_FIRST]);
        if (e > worst) worst = e, *worst_frame = f;
    }
    return worst;
}

static int ans_find_space(const AsSpace* l, int n, int kind, const char* bone) {
    for (int i = 0; i < n; i++)
        if (l[i].kind == kind && (!bone || strcmp(l[i].bone, bone) == 0)) return i;
    return -1;
}

static void test_ans_space_switch(void) {
    printf("an-espacos: troca de espaço sem pulo\n");
    Scene s;
    AnsRig r;
    ans_scene(&s, &r);
    mat4 want[ANS_LAST];
    int wf = 0;
    AsSpace list[16];
    int n = as_space_list(&s, r.arm, r.foot, list, 16);
    int iw = ans_find_space(list, n, AS_SPACE_WORLD, NULL), ih = ans_find_space(list, n, AS_SPACE_TARGET, "hips");
    int ir = ans_find_space(list, n, AS_SPACE_TARGET, "root"), ip = ans_find_space(list, n, AS_SPACE_PARENT, NULL);
    CHECK(n >= 4 && iw >= 0 && ih >= 0 && ir >= 0 && ip >= 0, "espaços do pé: pai, mundo, raiz e quadril (%d)", n);
    as_evaluate(&s, 20);
    CHECK(as_space_active(&s, r.arm, r.foot, list, n) == ip, "no começo o pé segue o pai do rig");

    // To the world over 10..30, every frame
    ans_record(&s, r.arm, r.foot, want);
    AsRange rg = as_range(10, 30, AS_FRAMES_EVERY, 1, 0);
    AsReport rep;
    int k = as_space_switch(&s, r.arm, r.foot, &list[iw], &rg, &rep);
    float worst = ans_worst(&s, r.arm, r.foot, want, &wf);
    CHECK(k == 21 && worst < 1e-4f, "mundo em 10..30: 21 quadros com key, pose no mundo igual em todos os quadros (%.2e no %d)", worst, wf);
    as_evaluate(&s, 20);
    n = as_space_list(&s, r.arm, r.foot, list, 16);
    CHECK(as_space_active(&s, r.arm, r.foot, list, n) == ans_find_space(list, n, AS_SPACE_WORLD, NULL), "no quadro 20 o pé está no Mundo");
    as_evaluate(&s, 35);
    CHECK(as_space_active(&s, r.arm, r.foot, list, n) == ans_find_space(list, n, AS_SPACE_PARENT, NULL), "no quadro 35 volta ao pai");
    CHECK(find_object_by_name_ans(&s, AS_WORLD_EMPTY) >= 0, "o empty do Mundo foi criado");
    // The world space really holds: the root moving more inside the range does not move the foot there
    {
        as_evaluate(&s, 20);
        mat4 before = as_control_world(&s, r.arm, r.foot);
        Armature* a = object_armature(&s, &s.objects[r.arm]);
        a->bones[r.root].loc.x += 1.0f;
        armature_update(a);
        scene_update_world(&s);
        float moved = ans_diff(before, as_control_world(&s, r.arm, r.foot));
        CHECK(moved < 1e-4f, "no Mundo, mover a raiz não move o pé (%.2e)", moved);
    }

    // To the hips over 15..25 (another bone), every frame
    ans_record(&s, r.arm, r.foot, want);
    n = as_space_list(&s, r.arm, r.foot, list, 16);
    ih = ans_find_space(list, n, AS_SPACE_TARGET, "hips");
    rg = as_range(15, 25, AS_FRAMES_EVERY, 1, 0);
    k = as_space_switch(&s, r.arm, r.foot, &list[ih], &rg, &rep);
    worst = ans_worst(&s, r.arm, r.foot, want, &wf);
    CHECK(k == 11 && worst < 1e-4f, "quadril em 15..25: pose no mundo igual em todos os quadros (%.2e no %d)", worst, wf);

    // An object (the Ball) into the space of the hand over 5..35
    mat4 bwant[ANS_LAST];
    ans_record(&s, r.ball, -1, bwant);
    AsSpace hs = as_space_toward(&s, r.ball, r.arm, r.hand);
    rg = as_range(5, 35, AS_FRAMES_EVERY, 1, 0);
    k = as_space_switch(&s, r.ball, -1, &hs, &rg, &rep);
    worst = ans_worst(&s, r.ball, -1, bwant, &wf);
    CHECK(k == 31 && worst < 1e-4f, "objeto no espaço da mão em 5..35: igual em todos os quadros (%.2e no %d)", worst, wf);

    // Only on the keys: the keyed frames (and the frames outside) keep their pose
    ans_record(&s, r.arm, r.hand, want);
    n = as_space_list(&s, r.arm, r.hand, list, 16);
    ir = ans_find_space(list, n, AS_SPACE_TARGET, "root");
    rg = as_range(1, 41, AS_FRAMES_KEYS, 1, 0);
    int frames[64];
    int nf = as_frames_of(&s, r.arm, r.hand, &rg, false, frames, 64);
    CHECK(nf == 4 && frames[0] == 1 && frames[1] == 15 && frames[2] == 30 && frames[3] == 41, "só nas keys: os quadros 1, 15, 30, 41 (%d)", nf);
    k = as_space_switch(&s, r.arm, r.hand, &list[ir], &rg, &rep);
    worst = 0.0f;
    for (int i = 0; i < nf; i++) {
        as_evaluate(&s, frames[i]);
        worst = fmaxf(worst, ans_diff(as_control_world(&s, r.arm, r.hand), want[frames[i] - ANS_FIRST]));
    }
    CHECK(k == 4 && worst < 1e-4f, "mão na raiz só nas keys: 4 keys, a pose nas keys igual (%.2e)", worst);
    scene_clear(&s);

    // The auto-rig: the hand IK control's "Space" property
    AutoRigReport ar;
    scene_init_empty(&s);
    s.frame_start = ANS_FIRST;
    s.frame_end = ANS_LAST;
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    Armature* a = rig >= 0 ? object_armature(&s, &s.objects[rig]) : NULL;
    int hb = a ? armature_find_bone(a, "hand_ik.L") : -1;
    int torso = a ? armature_find_bone(a, "torso") : -1;
    if (torso < 0 && a) torso = armature_find_bone(a, "root");
    CHECK(hb >= 0 && torso >= 0, "auto-rig com hand_ik.L e o tronco");
    if (hb >= 0 && torso >= 0) {
        for (int f = ANS_FIRST; f <= ANS_LAST; f += 20) {
            a = object_armature(&s, &s.objects[rig]);
            a->bones[torso].loc = v3((float)f * 0.01f, (float)f * 0.02f, 0);
            anim_key_bone(&s, rig, torso, (float)f, KEY_LOC, 0, 0);
            a->bones[hb].loc = v3(0.0f, 0.0f, (float)f * 0.005f);
            anim_key_bone(&s, rig, hb, (float)f, KEY_LOC, 0, 0);
        }
        n = as_space_list(&s, rig, hb, list, 16);
        int prop_spaces = 0;
        for (int i = 0; i < n; i++) prop_spaces += list[i].kind == AS_SPACE_PROP;
        CHECK(n >= 2 && prop_spaces == n, "auto-rig: os espaços vêm da propriedade Space (%d)", n);
        as_evaluate(&s, 20);
        int cur = as_space_active(&s, rig, hb, list, n), other = cur == 0 ? 1 : 0;
        CHECK(cur >= 0, "auto-rig: o espaço atual é achado (%d)", cur);
        mat4 rwant[ANS_LAST];
        ans_record(&s, rig, hb, rwant);
        rg = as_range(10, 30, AS_FRAMES_EVERY, 1, 0);
        k = as_space_switch(&s, rig, hb, &list[other], &rg, &rep);
        worst = ans_worst(&s, rig, hb, rwant, &wf);
        CHECK(k == 21 && worst < 1e-4f, "auto-rig: Space trocado em 10..30 sem pulo (%.2e no %d)", worst, wf);
        as_evaluate(&s, 20);
        CHECK(as_space_active(&s, rig, hb, list, n) == other, "auto-rig: no quadro 20 o espaço novo");
    }
    scene_clear(&s);
}

static void test_ans_temp_space(void) {
    printf("an-espacos: espaço temporário (ida e volta)\n");
    Scene s;
    AnsRig r;
    ans_scene(&s, &r);
    mat4 want[ANS_LAST];
    int wf = 0;
    ans_record(&s, r.arm, r.foot, want);
    int objects = s.object_count;
    AsRange rg = as_range(5, 35, AS_FRAMES_EVERY, 1, 0);
    int li = as_temp_space(&s, r.arm, r.foot, &rg, -1, -1, false) - 1;
    CHECK(li >= 0 && as_temp_space_on(&s, r.arm, r.foot), "ida: locator criado e o pé o segue");
    float worst = 0.0f;
    for (int f = 5; f <= 35; f++) {
        as_evaluate(&s, f);
        worst = fmaxf(worst, ans_diff(as_control_world(&s, r.arm, r.foot), want[f - ANS_FIRST]));
    }
    CHECK(worst < 1e-3f, "com o locator o pé fica igual (%.2e)", worst);
    int back = as_temp_space(&s, r.arm, r.foot, &rg, -1, -1, false);
    CHECK(back == 31 && !as_temp_space_on(&s, r.arm, r.foot) && s.object_count == objects, "volta: 31 quadros, locator apagado");
    worst = 0.0f;
    for (int f = 5; f <= 35; f++) {
        as_evaluate(&s, f);
        worst = fmaxf(worst, ans_diff(as_control_world(&s, r.arm, r.foot), want[f - ANS_FIRST]));
    }
    CHECK(worst < 2e-3f, "depois da volta o pé fica igual (%.2e)", worst);

    // In the hips' space, only on the keys (a fresh scene: the round trip above keyed every frame): the locator moves with
    // the hips, the keyed frames stay
    scene_clear(&s);
    ans_scene(&s, &r);
    ans_record(&s, r.arm, r.foot, want);
    rg = as_range(1, 41, AS_FRAMES_KEYS, 1, 0);
    li = as_temp_space(&s, r.arm, r.foot, &rg, r.arm, r.hips, false) - 1;
    bool childof = false;
    for (int i = 0; li >= 0 && i < s.rig.ocon_count; i++) childof |= s.rig.ocons[i].c.type == CON_CHILD_OF && strcmp(s.rig.ocons[i].c.target, "hips") == 0;
    CHECK(li >= 0 && childof, "locator no espaço do quadril (Child Of)");
    const int keyed[4] = { 1, 15, 30, 41 };
    worst = 0.0f;
    for (int i = 0; i < 4; i++) {
        as_evaluate(&s, keyed[i]);
        worst = fmaxf(worst, ans_diff(as_control_world(&s, r.arm, r.foot), want[keyed[i] - ANS_FIRST]));
    }
    CHECK(worst < 1e-3f, "no espaço do quadril as keys ficam (%.2e)", worst);
    back = as_temp_space(&s, r.arm, r.foot, &rg, -1, -1, false);
    worst = 0.0f;
    for (int i = 0; i < 4; i++) {
        as_evaluate(&s, keyed[i]);
        worst = fmaxf(worst, ans_diff(as_control_world(&s, r.arm, r.foot), want[keyed[i] - ANS_FIRST]));
    }
    CHECK(back == 4 && !as_temp_space_on(&s, r.arm, r.foot) && worst < 2e-3f, "volta só nas keys: 4 quadros, iguais (%d, %.2e)", back,
          worst);
    (void)wf;
    scene_clear(&s);
}

static void test_ans_world_clip(void) {
    printf("an-espacos: copiar e colar a transformação no mundo\n");
    Scene s;
    AnsRig r;
    ans_scene(&s, &r);
    AsWorldClip clip = { 0 };
    CHECK(as_world_copy(&s, r.arm, r.foot, 12, 12, &clip) && clip.count == 1, "copiar uma pose");
    AsRange rg = as_range(33, 33, AS_FRAMES_EVERY, 1, 0);
    int k = as_world_paste(&s, r.arm, r.hand, &clip, &rg, false, NULL);
    as_evaluate(&s, 33);
    float e = ans_diff(as_control_world(&s, r.arm, r.hand), clip.m[0]);
    CHECK(k == 1 && e < 1e-4f, "colar na mão no quadro 33: no mesmo lugar do mundo (%.2e)", e);
    // a range onto another control, every frame
    CHECK(as_world_copy(&s, r.arm, r.foot, 10, 20, &clip) && clip.count == 11, "copiar 10..20");
    mat4 pwant[ANS_LAST];
    ans_record(&s, r.arm, r.prop, pwant);
    rg = as_range(10, 20, AS_FRAMES_EVERY, 1, 0);
    vec3 pts[32];
    int np = as_preview_paste(&s, r.arm, r.prop, &clip, &rg, false, pts, NULL, 32);
    CHECK(np == 11 && v3_len(v3_sub(pts[3], v3(clip.m[3].m[12], clip.m[3].m[13], clip.m[3].m[14]))) < 1e-5f, "prévia: a trilha colada (%d)", np);
    k = as_world_paste(&s, r.arm, r.prop, &clip, &rg, false, NULL);
    float worst = 0.0f;
    for (int f = 10; f <= 20; f++) {
        as_evaluate(&s, f);
        worst = fmaxf(worst, ans_diff(as_control_world(&s, r.arm, r.prop), clip.m[f - 10]));
    }
    CHECK(k == 11 && worst < 1e-4f, "colar 10..20 no prop: cada quadro no lugar do pé (%.2e)", worst);
    worst = 0.0f;
    for (int f = ANS_FIRST; f <= ANS_LAST; f++) {
        if (f >= 10 && f <= 20) continue;
        as_evaluate(&s, f);
        worst = fmaxf(worst, ans_diff(as_control_world(&s, r.arm, r.prop), pwant[f - ANS_FIRST]));
    }
    CHECK(worst < 1e-4f, "fora do intervalo o prop não muda (%.2e)", worst);
    // mirrored: the armature-space X flips
    CHECK(as_world_copy(&s, r.arm, r.foot, 12, 12, &clip), "copiar de novo");
    rg = as_range(40, 40, AS_FRAMES_EVERY, 1, 0);
    as_world_paste(&s, r.arm, r.prop, &clip, &rg, true, NULL);
    as_evaluate(&s, 40); // mirrored across the armature as it is at the frame of the paste
    mat4 arm40 = object_matrix(&s.objects[r.arm]);
    mat4 inv12;
    mat4_inverse(arm40, &inv12);
    vec3 src = mat4_mul_point(inv12, v3(clip.m[0].m[12], clip.m[0].m[13], clip.m[0].m[14]));
    as_evaluate(&s, 40);
    Armature* a = object_armature(&s, &s.objects[r.arm]);
    vec3 dst = v3(a->bones[r.prop].pose.m[12], a->bones[r.prop].pose.m[13], a->bones[r.prop].pose.m[14]);
    CHECK(fabsf(dst.x + src.x) < 1e-4f && fabsf(dst.y - src.y) < 1e-4f && fabsf(dst.z - src.z) < 1e-4f,
          "colar espelhado: o X do armature troca de lado (%.4f / %.4f)", src.x, dst.x);
    as_world_clip_free(&clip);
    scene_clear(&s);
}

static void test_ans_sticky(void) {
    printf("an-espacos: travar no mundo (sticky)\n");
    Scene s;
    AnsRig r;
    ans_scene(&s, &r);
    mat4 want[ANS_LAST];
    int wf = 0;
    ans_record(&s, r.arm, r.foot, want);
    AsRange rg = as_range(10, 20, AS_FRAMES_EVERY, 1, 0);
    vec3 pts[64];
    int np = as_preview_sticky(&s, r.arm, r.foot, &rg, 3, 3, AS_STICKY_ROTATION, pts, NULL, 64);
    float spread = 0.0f;
    for (int i = 3; i < 3 + 11 && i < np; i++) spread = fmaxf(spread, v3_len(v3_sub(pts[i], pts[3])));
    CHECK(np == 17 && spread < 1e-5f, "prévia: 17 pontos, parados no intervalo (%d, %.2e)", np, spread);
    CHECK(fabsf(as_sticky_weight(&rg, 3, 3, 8) - 0.2592593f) < 1e-4f && as_sticky_weight(&rg, 3, 3, 6) == 0.0f &&
              as_sticky_weight(&rg, 3, 3, 15) == 1.0f,
          "peso: suave na entrada, 1 dentro, 0 fora");
    AsReport rep;
    int k = as_sticky(&s, r.arm, r.foot, &rg, 3, 3, AS_STICKY_ROTATION, &rep);
    float hold = 0.0f;
    for (int f = 10; f <= 20; f++) {
        as_evaluate(&s, f);
        hold = fmaxf(hold, ans_diff(as_control_world(&s, r.arm, r.foot), want[10 - ANS_FIRST]));
    }
    CHECK(k == 17 && hold < 1e-4f, "o pé fica parado no mundo de 10 a 20 enquanto o corpo anda (%.2e)", hold);
    float outside = 0.0f;
    for (int f = ANS_FIRST; f <= ANS_LAST; f++) {
        if (f >= 7 && f <= 23) continue;
        as_evaluate(&s, f);
        float e = ans_diff(as_control_world(&s, r.arm, r.foot), want[f - ANS_FIRST]);
        if (e > outside) outside = e, wf = f;
    }
    CHECK(outside < 1e-4f, "fora do sticky e das transições o pé não muda (%.2e no %d)", outside, wf);
    // in the fade it is between the two
    as_evaluate(&s, 8);
    mat4 m8 = as_control_world(&s, r.arm, r.foot);
    float d_anim = v3_len(v3_sub(v3(m8.m[12], m8.m[13], m8.m[14]), v3(want[7].m[12], want[7].m[13], want[7].m[14])));
    float d_hold = v3_len(v3_sub(v3(m8.m[12], m8.m[13], m8.m[14]), v3(want[9].m[12], want[9].m[13], want[9].m[14])));
    float d_all = v3_len(v3_sub(v3(want[7].m[12], want[7].m[13], want[7].m[14]), v3(want[9].m[12], want[9].m[13], want[9].m[14])));
    CHECK(d_all > 1e-3f && d_anim > 1e-4f && d_hold < d_all, "na entrada o pé vai do animado ao travado (%.4f, %.4f de %.4f)", d_anim, d_hold,
          d_all);
    scene_clear(&s);
}

static void ans_key_frames(Scene* s, int object, const char* bone, int* out, int* n) {
    *n = 0;
    Action* act = anim_object_action(s, object, 0, false);
    for (int i = 0; act && i < act->curve_count; i++) {
        const FCurve* c = &act->curves[i];
        if (strcmp(c->bone, bone) != 0 || c->channel == CH_PROP) continue;
        for (int k = 0; k < c->count; k++) {
            int f = (int)lroundf(c->keys[k].frame);
            bool have = false;
            for (int j = 0; j < *n; j++) have |= out[j] == f;
            if (!have && *n < 128) out[(*n)++] = f;
        }
    }
    qsort(out, (size_t)*n, sizeof *out, ans_cmp_int);
}

static void test_ans_smart_bake(void) {
    printf("an-espacos: smart bake (só nos quadros com key)\n");
    for (int mode = AS_FRAMES_KEYS; mode <= AS_FRAMES_STEP; mode++) {
        Scene s;
        AnsRig r;
        ans_scene(&s, &r);
        // ctrl: keys at 1, 7, 15, 41 and a Child Of toward the Ball (keys at 1, 21, 41)
        const int kf[4] = { 1, 7, 15, 41 };
        for (int i = 0; i < 4; i++) {
            Armature* a = object_armature(&s, &s.objects[r.arm]);
            a->bones[r.ctrl].loc = v3(0.05f * (float)i, 0.0f, 0.1f * (float)(i % 2));
            anim_key_bone(&s, r.arm, r.ctrl, (float)kf[i], KEY_LOC, 0, 0);
        }
        ConOwnerRef ow = { r.arm, r.ctrl };
        int pos = con_stack_add(&s, ow, CON_CHILD_OF);
        BoneConstraint* c = con_stack_get(&s, ow, pos);
        snprintf(c->target_obj, sizeof c->target_obj, "%s", s.objects[r.ball].name);
        c->target[0] = '\0';
        c->childof.channels = CHILDOF_ALL;
        c->childof.inverse = mat4_identity();
        c->influence = 1.0f;
        rig_touch(&s);
        rig_mark_dirty(&s);
        CHECK(as_has_bakeable(&s, r.arm, r.ctrl), "o ctrl tem restrição para assar");
        mat4 want[ANS_LAST];
        ans_record(&s, r.arm, r.ctrl, want);
        AsRange rg = as_range(ANS_FIRST, ANS_LAST, mode, 10, 0);
        AsReport rep;
        int k = as_smart_bake(&s, r.arm, r.ctrl, &rg, &rep);
        int frames[128], n = 0;
        ans_key_frames(&s, r.arm, "ctrl", frames, &n);
        Armature* a = object_armature(&s, &s.objects[r.arm]);
        CHECK(a->bones[r.ctrl].con_count == 0, "%s: a restrição saiu", as_frames_name(mode));
        if (mode == AS_FRAMES_KEYS) {
            CHECK(k == 5 && n == 5 && frames[0] == 1 && frames[1] == 7 && frames[2] == 15 && frames[3] == 21 && frames[4] == 41,
                  "só nas keys: keys nos quadros do ctrl e da bola (1, 7, 15, 21, 41; %d keys)", n);
        } else {
            CHECK(k == 5 && n == 5 && frames[0] == 1 && frames[1] == 11 && frames[2] == 21 && frames[3] == 31 && frames[4] == 41,
                  "a cada 10: keys em 1, 11, 21, 31, 41 (%d keys)", n);
        }
        float worst = 0.0f;
        for (int i = 0; i < n; i++) {
            as_evaluate(&s, frames[i]);
            worst = fmaxf(worst, ans_diff(as_control_world(&s, r.arm, r.ctrl), want[frames[i] - ANS_FIRST]));
        }
        CHECK(worst < 1e-4f, "%s: o resultado nas keys é o da restrição (%.2e)", as_frames_name(mode), worst);
        scene_clear(&s);
    }
}

static void test_ans_keying_groups(void) {
    printf("an-espacos: keying groups\n");
    Scene s;
    AnsRig r;
    ans_scene(&s, &r);
    int g = channel_set_add(&s, "Braço esquerdo IK", CHSET_KEYING_GROUP);
    ChannelSet* set = channel_set_get(&s, g);
    channel_set_add_item(set, "", "hand.L", CHSET_ALL, "");
    channel_set_add_item(set, "", "prop", CHSET_ALL, "");
    channel_set_add_item(set, "", "hips", CH_ROT_Z, "");
    CHECK(as_keying_groups_after_key(&s, r.arm, "ctrl", 50.0f, 0, 0) == 0, "um controle fora do grupo não dispara nada");
    Armature* a = object_armature(&s, &s.objects[r.arm]);
    a->bones[r.hand].loc = v3(0.1f, 0, 0);
    anim_key_bone(&s, r.arm, r.hand, 50.0f, KEY_ALL, 0, 0);
    int n = as_keying_groups_after_key(&s, r.arm, "hand.L", 50.0f, 0, 0);
    int frames[128], nk = 0;
    ans_key_frames(&s, r.arm, "prop", frames, &nk);
    bool prop50 = nk > 0 && frames[nk - 1] == 50;
    ans_key_frames(&s, r.arm, "hips", frames, &nk);
    bool hips50 = nk > 0 && frames[nk - 1] == 50;
    ans_key_frames(&s, r.arm, "ctrl", frames, &nk);
    CHECK(n > 0 && prop50 && hips50 && nk == 0, "key na mão põe key no prop e no quadril, não no ctrl (%d)", n);
    // the hips only on its rotation
    Action* act = anim_object_action(&s, r.arm, 0, false);
    const FCurve* hl = act ? action_find_curve(act, "hips", CH_LOC_X, NULL) : NULL;
    CHECK(!hl || fcurve_find_key(hl, 50.0f) < 0, "o quadril leva key só na rotação");
    // the group is saved with its kind
    char path[512], err[256] = "";
    snprintf(path, sizeof path, "%s", "tlender_test_an_espacos.tlend");
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    Scene l;
    ok = ok && scene_load_file(&l, &v, path, err, sizeof err);
    CHECK(ok, "salvo e lido (%s)", err);
    if (ok) {
        int lg = channel_set_find(&l, "Braço esquerdo IK");
        ChannelSet* ls = channel_set_get(&l, lg);
        CHECK(ls && ls->kind == CHSET_KEYING_GROUP && ls->count == 3, "o keying group volta do arquivo");
        scene_clear(&l);
    }
    remove(path);
    scene_clear(&s);
}

static void test_an_espacos_all(void) {
    test_ans_space_switch();
    test_ans_temp_space();
    test_ans_world_clip();
    test_ans_sticky();
    test_ans_smart_bake();
    test_ans_keying_groups();
}
