// Tests of the second part of the plan's "Pose e movimento" block (Part 15: AM4 the full-body solver, AM5 the Pose by
// dragging tool, AM6 the output on a control rig, AM31 the picker, AM30 the interface modes). Included by test_core.c
// after test_am.c (it uses its skeleton builders). `tlender_tests am2` runs them.
#include "fbik.h"
#include "fbik_char.h"
#include "pose_drag.h"

#define AM2_MM 1e-3

// --- AM4: the solver on trees made here --------------------------------------------------------------------------------------

static int am4_joint(FbikJoint* j, int* n, int parent, double x, double y, double z) {
    int i = (*n)++;
    fbik_joint_init(&j[i]);
    j[i].parent = parent;
    j[i].pos[0] = x, j[i].pos[1] = y, j[i].pos[2] = z;
    return i;
}

static double am4_dist(const double a[3], const double b[3]) {
    return sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

static FbikEffector am4_eff(const FbikJoint* j, int joint) {
    FbikEffector e;
    memset(&e, 0, sizeof e);
    e.joint = joint;
    memcpy(e.pos, j[joint].pos, sizeof e.pos);
    memcpy(e.rot, j[joint].rot, sizeof e.rot);
    e.weight = 1.0;
    return e;
}

// A tree of exactly 70 joints with the shape of a body: hips, 8 joints of spine, neck and head, two arms of 24
// (clavicle, upper arm, forearm, hand, 5 fingers of 4), two legs of 6 and a tail joint. Every joint free.
typedef struct Am4Body {
    FbikJoint j[FBIK_MAX_JOINTS];
    int n, hips, head, hand[2], elbow[2], foot[2], knee[2];
} Am4Body;

static void am4_body(Am4Body* b) {
    memset(b, 0, sizeof *b);
    b->hips = am4_joint(b->j, &b->n, -1, 0, 0, 1.0);
    int p = b->hips;
    for (int i = 0; i < 8; i++) p = am4_joint(b->j, &b->n, p, 0, 0, 1.08 + 0.075 * i);
    b->head = p;
    int chest = b->hips + 5;
    for (int s = 0; s < 2; s++) {
        double sx = s ? -1.0 : 1.0;
        int a = am4_joint(b->j, &b->n, chest, 0.03 * sx, 0, 1.42);
        a = am4_joint(b->j, &b->n, a, 0.17 * sx, 0, 1.42);
        b->elbow[s] = am4_joint(b->j, &b->n, a, 0.45 * sx, 0.01, 1.42);
        b->hand[s] = am4_joint(b->j, &b->n, b->elbow[s], 0.70 * sx, 0, 1.42);
        for (int f = 0; f < 5; f++) {
            int fp = b->hand[s];
            for (int k = 0; k < 4; k++) fp = am4_joint(b->j, &b->n, fp, (0.74 + 0.03 * k) * sx, -0.04 + 0.02 * f, 1.42);
        }
        int l = am4_joint(b->j, &b->n, b->hips, 0.1 * sx, 0, 0.98);
        b->knee[s] = am4_joint(b->j, &b->n, l, 0.1 * sx, -0.02, 0.54);
        b->foot[s] = am4_joint(b->j, &b->n, b->knee[s], 0.1 * sx, 0, 0.1);
        l = am4_joint(b->j, &b->n, b->foot[s], 0.1 * sx, -0.12, 0.02);
        l = am4_joint(b->j, &b->n, l, 0.1 * sx, -0.17, 0.02);
        am4_joint(b->j, &b->n, l, 0.1 * sx, -0.2, 0.02);
    }
    am4_joint(b->j, &b->n, b->hips, 0, 0.1, 0.95);
    for (int i = 0; i < b->n; i++) b->j[i].stiffness = i <= b->head ? 4.0 : 1.0;
}

static void test_am4_basic(void) {
    printf("AM4: o solver em árvores simples\n");
    // a chain of three joints along +X reaches a point inside its reach
    FbikJoint j[8];
    int n = 0;
    am4_joint(j, &n, -1, 0, 0, 0);
    am4_joint(j, &n, 0, 1, 0, 0);
    am4_joint(j, &n, 1, 2, 0, 0);
    int tip = am4_joint(j, &n, 2, 3, 0, 0);
    FbikEffector e[4];
    e[0] = am4_eff(j, 0); // the root stays where it is
    e[0].use_pos = true, e[0].pin = true;
    e[1] = am4_eff(j, tip);
    e[1].use_pos = true;
    e[1].pos[0] = 1.5, e[1].pos[1] = 1.2, e[1].pos[2] = 0.7;
    FbikResult r;
    bool ok = fbik_solve(j, n, e, 2, NULL, &r);
    double l01 = am4_dist(j[0].pos, j[1].pos), l12 = am4_dist(j[1].pos, j[2].pos), l23 = am4_dist(j[2].pos, j[3].pos);
    CHECK(ok && r.goal_error < 1e-5 && r.pin_error < 1e-6, "cadeia de 3: a ponta chega ao alvo (erro %.2e m, pino %.2e m, %d iterações)", r.goal_error, r.pin_error, r.iterations);
    CHECK(fabs(l01 - 1.0) < 1e-9 && fabs(l12 - 1.0) < 1e-9 && fabs(l23 - 1.0) < 1e-9, "cadeia de 3: os ossos não mudam de tamanho (%.9f %.9f %.9f)", l01, l12, l23);
    // out of reach: the pin holds and the tip gets as near as the chain reaches (3 m from the root)
    n = 0;
    am4_joint(j, &n, -1, 0, 0, 0);
    am4_joint(j, &n, 0, 1, 0, 0);
    am4_joint(j, &n, 1, 2, 0, 0);
    tip = am4_joint(j, &n, 2, 3, 0, 0);
    e[0] = am4_eff(j, 0);
    e[0].use_pos = true, e[0].pin = true;
    e[1] = am4_eff(j, tip);
    e[1].use_pos = true;
    e[1].pos[0] = 0.0, e[1].pos[1] = 5.0, e[1].pos[2] = 0.0;
    FbikParams p = { 0 };
    p.max_iterations = 200;
    ok = fbik_solve(j, n, e, 2, &p, &r);
    CHECK(ok && r.pin_error < 1e-6 && fabs(r.goal_error - 2.0) < 0.03, "fora do alcance: o pino fica (%.2e m) e a ponta para a 2 m do alvo (%.4f m)", r.pin_error, r.goal_error);
    // two pins and a goal that fights them: the pins win
    n = 0;
    am4_joint(j, &n, -1, 0, 0, 0);
    am4_joint(j, &n, 0, 1, 0, 0);
    int mid = am4_joint(j, &n, 1, 2, 0, 0);
    tip = am4_joint(j, &n, 2, 3, 0, 0);
    e[0] = am4_eff(j, 0);
    e[0].use_pos = true, e[0].pin = true;
    e[1] = am4_eff(j, tip);
    e[1].use_pos = true, e[1].pin = true;
    e[1].pos[0] = 2.4; // the chain has to fold a little
    e[2] = am4_eff(j, mid);
    e[2].use_pos = true;
    e[2].pos[1] = 3.0; // the middle is pulled far to the side
    ok = fbik_solve(j, n, e, 3, &p, &r);
    CHECK(ok && r.pin_error < 1e-5 && j[mid].pos[1] > 0.3, "pinos contra um alvo: os dois pinos ficam (%.2e m) e o meio vai para o lado do alvo (y %.3f)", r.pin_error,
          j[mid].pos[1]);
    // an orientation pin: the tip keeps its orientation while its place is dragged
    n = 0;
    am4_joint(j, &n, -1, 0, 0, 0);
    am4_joint(j, &n, 0, 1, 0, 0);
    am4_joint(j, &n, 1, 2, 0, 0);
    tip = am4_joint(j, &n, 2, 3, 0, 0);
    e[0] = am4_eff(j, 0);
    e[0].use_pos = true, e[0].pin = true;
    e[1] = am4_eff(j, tip);
    e[1].use_rot = true, e[1].pin = true;
    e[2] = am4_eff(j, tip);
    e[2].use_pos = true;
    e[2].pos[0] = 2.2, e[2].pos[1] = 1.0;
    ok = fbik_solve(j, n, e, 3, &p, &r);
    CHECK(ok && r.pin_rot_error < 1e-5 && r.goal_error < 1e-4 && fabs(j[tip].rot[0]) > 0.999999, "orientação presa: a ponta chega (%.2e m) sem girar (%.2e rad)",
          r.goal_error, r.pin_rot_error);
    // the same input twice gives the same bits
    FbikJoint a1[8], a2[8];
    for (int k = 0; k < 2; k++) {
        FbikJoint* jj = k ? a2 : a1;
        n = 0;
        am4_joint(jj, &n, -1, 0, 0, 0);
        am4_joint(jj, &n, 0, 1, 0, 0);
        am4_joint(jj, &n, 1, 2, 0, 0);
        tip = am4_joint(jj, &n, 2, 3, 0, 0);
        e[0] = am4_eff(jj, tip);
        e[0].use_pos = true;
        e[0].pos[0] = 1.1, e[0].pos[1] = -0.7, e[0].pos[2] = 1.3;
        fbik_solve(jj, n, e, 1, NULL, &r);
    }
    bool same = true;
    for (int i = 0; i < n; i++) same = same && memcmp(a1[i].pos, a2[i].pos, sizeof a1[i].pos) == 0 && memcmp(a1[i].rot, a2[i].rot, sizeof a1[i].rot) == 0;
    CHECK(same, "a mesma entrada dá a mesma pose, bit a bit");
    // nothing to solve
    CHECK(!fbik_solve(j, 0, e, 1, NULL, NULL) && !fbik_solve(j, n, e, 0, NULL, NULL), "sem juntas ou sem efetores: não resolve");
}

// A knee as a hinge: the shin's limit lets it bend one way only.
static void test_am4_limits(void) {
    printf("AM4: limites das juntas, chão e equilíbrio\n");
    FbikJoint j[8];
    int n = 0;
    int hip = am4_joint(j, &n, -1, 0, 0, 1.0);
    int knee = am4_joint(j, &n, hip, 0, 0, 0.5);
    int foot = am4_joint(j, &n, knee, 0, 0, 0.0);
    // the limit frame of the shin: the bone runs down (-Z), flexion about +X (the foot goes back, +Y), 0 to 150 degrees
    j[knee].has_limit = true;
    j[knee].axis_d[0] = 0, j[knee].axis_d[1] = 0, j[knee].axis_d[2] = -1;
    j[knee].axis_a[0] = 1, j[knee].axis_a[1] = 0, j[knee].axis_a[2] = 0;
    j[knee].axis_b[0] = 0, j[knee].axis_b[1] = 1, j[knee].axis_b[2] = 0;
    j[knee].lim_min[0] = 0.0, j[knee].lim_max[0] = 150.0 * 3.14159265358979 / 180.0;
    j[knee].lim_min[1] = j[knee].lim_max[1] = 0.0;
    j[knee].lim_min[2] = j[knee].lim_max[2] = 0.0;
    FbikJoint start[8];
    memcpy(start, j, sizeof start);
    FbikEffector e[4];
    FbikParams p = { 0 };
    p.use_limits = true;
    p.max_iterations = 200;
    FbikResult r;
    // the hip pinned; the foot pulled forward and up: the knee would bend backwards to reach it. With the limit it does
    // not: the leg stays straight and swings from the hip.
    e[0] = am4_eff(j, hip);
    e[0].use_pos = true, e[0].pin = true;
    e[1] = am4_eff(j, foot);
    e[1].use_pos = true;
    e[1].pos[1] = -0.5, e[1].pos[2] = 0.45;
    fbik_solve(j, n, e, 2, &p, &r);
    double ang[3];
    fbik_limit_angles(&j[knee], j[hip].rot, ang);
    double with_limit = ang[0];
    memcpy(j, start, sizeof start);
    p.use_limits = false;
    fbik_solve(j, n, e, 2, &p, &r);
    fbik_limit_angles(&j[knee], j[hip].rot, ang);
    CHECK(with_limit > -1e-6 && ang[0] < -0.2, "joelho: sem limite dobra %.1f graus para trás; com o limite fica em %.4f", ang[0] * 180.0 / 3.14159265358979,
          with_limit * 180.0 / 3.14159265358979);
    // the right way it bends freely
    memcpy(j, start, sizeof start);
    p.use_limits = true;
    e[1] = am4_eff(j, foot);
    e[1].use_pos = true;
    e[1].pos[1] = 0.1, e[1].pos[2] = 0.4;
    fbik_solve(j, n, e, 2, &p, &r);
    fbik_limit_angles(&j[knee], j[hip].rot, ang);
    CHECK(r.goal_error < 1e-4 && ang[0] > 0.5 && fabs(ang[1]) < 1e-6 && fabs(ang[2]) < 1e-6, "joelho: para o lado certo dobra %.1f graus e o pé chega (%.2e m), sem abrir nem torcer",
          ang[0] * 180.0 / 3.14159265358979, r.goal_error);
    // a joint that starts outside its range is not snapped back
    memcpy(j, start, sizeof start);
    j[knee].lim_min[0] = 0.3;
    e[1] = am4_eff(j, foot);
    e[1].use_pos = true;
    e[1].pos[0] = 0.02;
    fbik_solve(j, n, e, 2, &p, &r);
    fbik_limit_angles(&j[knee], j[hip].rot, ang);
    CHECK(ang[0] > -1e-6 && ang[0] < 0.3, "junta que começa fora da faixa não pula para dentro (%.3f rad, faixa a partir de 0.3)", ang[0]);

    // the floor: a point pulled below it stops on it, and one pulled up leaves it freely. The knee starts a little
    // bent, as a character's does: a leg that is exactly straight under the hip has no way to start bending (the
    // foot's height does not change with the first turn of any joint), here as in any solver of this kind.
    memcpy(j, start, sizeof start);
    j[knee].has_limit = false;
    j[knee].pos[1] = -0.03;
    e[0] = am4_eff(j, hip);
    e[0].use_pos = true;
    e[0].pos[2] = 0.7; // the hip dragged down 30 cm
    e[1] = am4_eff(j, foot);
    e[1].floor = true; // the foot not below where it is (z 0)
    fbik_solve(j, n, e, 2, &p, &r);
    CHECK(j[foot].pos[2] > -1e-5 && r.goal_error < 1e-3 && r.pin_error < 1e-5, "chão: quadril desce 30 cm (erro %.2e m) e o pé não atravessa (z %.2e)", r.goal_error, j[foot].pos[2]);
    e[0].pos[2] = 1.3; // and up again past where it started: the foot comes off the floor
    fbik_solve(j, n, e, 2, &p, &r);
    CHECK(j[foot].pos[2] > 0.25 && r.goal_error < 1e-3, "chão: quadril sobe e o pé sai do chão (z %.3f, erro %.2e m)", j[foot].pos[2], r.goal_error);

    // balance: a body that reaches far forward with its feet planted keeps its center of mass over the feet
    Am4Body b;
    double com[3], com_free[3];
    for (int pass = 0; pass < 2; pass++) {
        am4_body(&b);
        for (int i = 0; i < b.n; i++) b.j[i].mass = 1.0, b.j[i].mass_center[0] = 0.0;
        FbikEffector be[8];
        int ne = 0;
        for (int s = 0; s < 2; s++) {
            be[ne] = am4_eff(b.j, b.foot[s]);
            be[ne].use_pos = be[ne].use_rot = true, be[ne].pin = true;
            ne++;
        }
        for (int s = 0; s < 2; s++) {
            be[ne] = am4_eff(b.j, b.hand[s]);
            be[ne].use_pos = true;
            be[ne].pos[0] = 0.15 * (s ? -1.0 : 1.0), be[ne].pos[1] = -0.75, be[ne].pos[2] = 1.0;
            ne++;
        }
        FbikParams bp = { 0 };
        bp.max_iterations = 200;
        bp.balance = pass == 1;
        bp.support_min[0] = -0.15, bp.support_max[0] = 0.15;
        bp.support_min[1] = -0.2, bp.support_max[1] = 0.02; // the feet: from the toes (y -0.2) to the heels
        bp.balance_weight = 4.0;
        fbik_solve(b.j, b.n, be, ne, &bp, &r);
        fbik_center_of_mass(b.j, b.n, pass ? com : com_free);
        if (pass) CHECK(r.pin_error < 1e-5, "equilíbrio: os pés ficam presos (%.2e m)", r.pin_error);
    }
    CHECK(com[1] > com_free[1] + 0.005 && com[1] > -0.2 - 0.02, "equilíbrio: o centro de massa fica sobre os pés (y %.3f; sem equilíbrio %.3f; base de -0.200 a 0.020)", com[1],
          com_free[1]);
}

// The measures of the item: pins under 0.5 mm and under 4 ms per update, on the tree of 70 joints.
static void test_am4_measure(void) {
    printf("AM4: medidas na árvore de 70 juntas (pinos e tempo por atualização)\n");
    Am4Body b;
    am4_body(&b);
    CHECK(b.n == 70, "a árvore de teste tem 70 juntas (%d)", b.n);
    // both feet planted (place and orientation), the left hand pinned in place, the right hand dragged along a path, an
    // elbow hint and the head asked to keep looking ahead
    FbikEffector e[8];
    int ne = 0;
    for (int s = 0; s < 2; s++) {
        e[ne] = am4_eff(b.j, b.foot[s]);
        e[ne].use_pos = e[ne].use_rot = true, e[ne].pin = true;
        ne++;
    }
    e[ne] = am4_eff(b.j, b.hand[0]);
    e[ne].use_pos = true, e[ne].pin = true;
    ne++;
    int drag = ne;
    e[ne] = am4_eff(b.j, b.hand[1]);
    e[ne].use_pos = true;
    ne++;
    e[ne] = am4_eff(b.j, b.elbow[1]);
    e[ne].use_pos = true, e[ne].weight = 0.1;
    e[ne].pos[2] -= 0.2;
    ne++;
    e[ne] = am4_eff(b.j, b.head);
    e[ne].use_rot = true, e[ne].weight = 0.5;
    ne++;
    FbikParams p = { 0 };
    p.max_iterations = 60;
    FbikJoint start[FBIK_MAX_JOINTS];
    memcpy(start, b.j, sizeof start);
    double hand0[3];
    memcpy(hand0, b.j[b.hand[1]].pos, sizeof hand0);
    // the drag: 60 updates along a curve that takes the hand down, forward and toward the middle (up to 0.6 m away)
    enum { STEPS = 60, REPEAT = 5 };
    double worst_pin = 0.0, worst_rot = 0.0, worst_goal = 0.0, total = 0.0, worst_ms = 0.0, total_cold = 0.0, worst_cold = 0.0;
    int total_it = 0, worst_it = 0;
    for (int rep = 0; rep < REPEAT; rep++) {
        memcpy(b.j, start, sizeof start);
        for (int s = 1; s <= STEPS; s++) {
            double t = (double)s / STEPS;
            e[drag].pos[0] = hand0[0] + 0.45 * t;
            e[drag].pos[1] = hand0[1] - 0.35 * sin(3.14159265 * t);
            e[drag].pos[2] = hand0[2] - 0.35 * t;
            FbikResult r;
            double t0 = tl_time_seconds();
            fbik_solve(b.j, b.n, e, ne, &p, &r); // from the pose of the update before, as a drag does
            double ms = (tl_time_seconds() - t0) * 1000.0;
            total += ms;
            if (ms > worst_ms) worst_ms = ms;
            if (r.pin_error > worst_pin) worst_pin = r.pin_error;
            if (r.pin_rot_error > worst_rot) worst_rot = r.pin_rot_error;
            if (r.goal_error > worst_goal) worst_goal = r.goal_error;
            total_it += r.iterations;
            if (r.iterations > worst_it) worst_it = r.iterations;
        }
    }
    // and each target solved from the start pose (the whole way in one update)
    for (int s = 1; s <= STEPS; s++) {
        double t = (double)s / STEPS;
        memcpy(b.j, start, sizeof start);
        e[drag].pos[0] = hand0[0] + 0.45 * t;
        e[drag].pos[1] = hand0[1] - 0.35 * sin(3.14159265 * t);
        e[drag].pos[2] = hand0[2] - 0.35 * t;
        FbikResult r;
        double t0 = tl_time_seconds();
        fbik_solve(b.j, b.n, e, ne, &p, &r);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        total_cold += ms;
        if (ms > worst_cold) worst_cold = ms;
        if (r.pin_error > worst_pin) worst_pin = r.pin_error;
    }
    double mean = total / (STEPS * REPEAT), mean_cold = total_cold / STEPS;
    printf("    70 juntas, 6 efetores (3 pinos): arrasto de %d atualizações x %d: média %.3f ms, pior %.3f ms, %.1f iterações em média (pior %d)\n", STEPS, REPEAT, mean,
           worst_ms, (double)total_it / (STEPS * REPEAT), worst_it);
    printf("    cada alvo a partir da pose inicial: média %.3f ms, pior %.3f ms\n", mean_cold, worst_cold);
    printf("    pior erro de pino %.4f mm, de orientação presa %.2e rad; pior distância da mão ao alvo %.3f mm\n", worst_pin * 1000.0, worst_rot, worst_goal * 1000.0);
    CHECK(worst_pin < 0.5 * AM2_MM, "pinos com erro abaixo de 0,5 mm em todas as atualizações (pior %.4f mm)", worst_pin * 1000.0);
    CHECK(mean < 4.0, "menos de 4 ms por atualização em média na árvore de 70 juntas (%.3f ms; pior %.3f ms)", mean, worst_ms);
}

// --- AM4: the solver on characters ---------------------------------------------------------------------------------------------

static const AmConv* am4_conv(const char* id) {
    for (int i = 0; i < AM_CONV_COUNT; i++)
        if (strcmp(AM_CONVS[i].id, id) == 0) return &AM_CONVS[i];
    return &AM_CONVS[0];
}

static double am4_bone_err(const Armature* a, const CharMap* m, int role, const double want[3]) {
    int b = charmap_bone(a, m, role);
    if (b < 0) return 1e9;
    vec3 h = bone_pose_head(&a->bones[b]);
    double p[3] = { h.x, h.y, h.z };
    return am4_dist(p, want);
}

// A skeleton with the names of a convention (a plain skeleton: the bones are posed directly), the feet planted, the
// left hand pinned, the right hand dragged: the pins measured on the ARMATURE after the pose is written.
static void test_am4_skeleton(const char* conv, unsigned flags) {
    static Armature a;
    static AmSkel sk;
    static CharMap m;
    static CharIk ik;
    CharAnalysis rep;
    am_skel_build(&a, &sk, am4_conv(conv), 0.0f);
    charmap_analyze(&a, NULL, &m, &rep);
    charpose_update(&a, &m);
    charlimit_preset_human(&m);
    charmass_preset_human(&m);
    armature_update(&a);
    bool built = charik_build(&a, &m, flags, &ik);
    CHECK(built && ik.plain && ik.joint_of_role[CR_HAND_R] >= 0 && ik.joint_of_role[CR_FOOT_L] >= 0, "%s: a árvore do personagem (%d juntas de %d ossos)", conv, ik.n,
          a.bone_count);
    if (!built) {
        armature_free(&a);
        return;
    }
    int limited = 0;
    for (int i = 0; i < ik.n; i++) limited += ik.joints[i].has_limit;
    FbikEffector e[8];
    int ne = 0;
    static const int pins[3] = { CR_FOOT_L, CR_FOOT_R, CR_HAND_L };
    double pin_pos[3][3];
    for (int k = 0; k < 3; k++) {
        charik_effector(&ik, pins[k], &e[ne]);
        e[ne].use_pos = true, e[ne].use_rot = k < 2, e[ne].pin = true;
        memcpy(pin_pos[k], e[ne].pos, sizeof pin_pos[k]);
        ne++;
    }
    int drag = ne;
    charik_effector(&ik, CR_HAND_R, &e[ne++]);
    e[drag].use_pos = true;
    double hand0[3];
    memcpy(hand0, e[drag].pos, sizeof hand0);
    FbikParams p;
    charik_params(&ik, &p);
    enum { STEPS = 40 };
    double worst_pin = 0.0, worst_goal = 0.0, t_build = 0.0, t_solve = 0.0, t_write = 0.0, worst_total = 0.0, worst_write_err = 0.0;
    int out_of_limit = 0, its = 0;
    for (int s = 1; s <= STEPS; s++) {
        double t = (double)s / STEPS;
        // the right hand (at -X) goes down to the knee's height, forward and toward the middle
        e[drag].pos[0] = hand0[0] + 0.45 * t;
        e[drag].pos[1] = hand0[1] - 0.35 * sin(3.14159265 * t);
        e[drag].pos[2] = hand0[2] - 0.75 * t;
        FbikResult r;
        double t0 = tl_time_seconds();
        charik_build(&a, &m, flags, &ik); // an update: read the pose, solve, write it
        double t1 = tl_time_seconds();
        charik_solve(&ik, e, ne, &p, &r);
        double t2 = tl_time_seconds();
        charik_write_pose(&a, &m, &ik);
        double t3 = tl_time_seconds();
        t_build += t1 - t0, t_solve += t2 - t1, t_write += t3 - t2;
        if (t3 - t0 > worst_total) worst_total = t3 - t0;
        its += r.iterations;
        for (int k = 0; k < 3; k++) {
            double d = am4_bone_err(&a, &m, pins[k], pin_pos[k]);
            if (d > worst_pin) worst_pin = d;
        }
        double g = am4_bone_err(&a, &m, CR_HAND_R, e[drag].pos);
        if (g > worst_goal) worst_goal = g;
        double we = charik_pose_error(&a, &ik);
        if (we > worst_write_err) worst_write_err = we;
        out_of_limit += charlimit_check(&a, &m, NULL, NULL, 0);
    }
    double ms = 1000.0 / STEPS;
    printf("    %s (%d ossos, %d juntas, %d com limite): por atualização: ler %.3f ms + resolver %.3f ms + escrever %.3f ms = %.3f ms (pior %.3f ms), %.1f iterações\n", conv,
           a.bone_count, ik.n, limited, t_build * ms, t_solve * ms, t_write * ms, (t_build + t_solve + t_write) * ms, worst_total * 1000.0, (double)its / STEPS);
    printf("    %s: pior erro de pino na armature %.4f mm; mão ao alvo %.3f mm; pose escrita x resolvida %.2e m; juntas fora do limite %d\n", conv, worst_pin * 1000.0,
           worst_goal * 1000.0, worst_write_err, out_of_limit);
    CHECK(worst_pin < 0.5 * AM2_MM, "%s: pinos na armature com erro abaixo de 0,5 mm (pior %.4f mm)", conv, worst_pin * 1000.0);
    CHECK((t_build + t_solve + t_write) * ms < 4.0, "%s: menos de 4 ms por atualização (%.3f ms)", conv, (t_build + t_solve + t_write) * ms);
    CHECK(worst_write_err < 1e-4, "%s: a pose escrita nos ossos é a que o solver deu (%.2e m)", conv, worst_write_err);
    CHECK(out_of_limit == 0, "%s: nenhuma junta fora do limite durante o arrasto (%d)", conv, out_of_limit);
    CHECK(worst_goal < 0.02, "%s: a mão arrastada segue o alvo (pior %.3f mm)", conv, worst_goal * 1000.0);
    // the knees bent the right way and the hips came down for the hand to reach
    float knee[3];
    charlimit_angles(&a, &m, CR_SHIN_R, knee);
    CHECK(knee[CLIM_FLEX] > -1e-4f, "%s: o joelho não dobra para trás (%.2f graus)", conv, knee[CLIM_FLEX] / AM_DEG);
    armature_free(&a);
}

// The generated human auto-rig (a control rig of 191 bones): the tree is its deformation skeleton. The solver's
// measures here; writing to its controls is the item AM6.
static void test_am4_autorig(void) {
    printf("AM4: no auto-rig humano gerado\n");
    static Scene s;
    static CharMap m;
    static CharIk ik;
    CharAnalysis rep;
    AutoRigReport ar;
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    Armature* a = object_armature(&s, &s.objects[rig]);
    charmap_analyze(a, NULL, &m, &rep);
    charpose_update(a, &m);
    charlimit_preset_human(&m);
    charmass_preset_human(&m);
    scene_update_world(&s);
    for (int pass = 0; pass < 2; pass++) {
        unsigned flags = pass ? CHARIK_FINGERS : 0;
        bool built = charik_build(a, &m, flags, &ik);
        CHECK(built && !ik.plain, "auto-rig humano: a árvore %s (%d juntas de %d ossos; rig de controle)", pass ? "com os dedos" : "do corpo", ik.n, a->bone_count);
        static CharIk start;
        start = ik;
        FbikEffector e[8];
        int ne = 0;
        static const int pins[3] = { CR_FOOT_L, CR_FOOT_R, CR_HAND_L };
        for (int k = 0; k < 3; k++) {
            charik_effector(&ik, pins[k], &e[ne]);
            e[ne].use_pos = true, e[ne].use_rot = k < 2, e[ne].pin = true;
            ne++;
        }
        int drag = ne;
        charik_effector(&ik, CR_HAND_R, &e[ne++]);
        e[drag].use_pos = true;
        double hand0[3];
        memcpy(hand0, e[drag].pos, sizeof hand0);
        FbikParams p;
        charik_params(&ik, &p);
        enum { STEPS = 60, REPEAT = 5 };
        double worst_pin = 0.0, worst_goal = 0.0, total = 0.0, worst_ms = 0.0;
        int its = 0;
        for (int rep2 = 0; rep2 < REPEAT; rep2++) {
            ik = start;
            for (int st = 1; st <= STEPS; st++) {
                double t = (double)st / STEPS;
                e[drag].pos[0] = hand0[0] + 0.45 * t;
                e[drag].pos[1] = hand0[1] - 0.35 * sin(3.14159265 * t);
                e[drag].pos[2] = hand0[2] - 0.8 * t;
                FbikResult r;
                double t0 = tl_time_seconds();
                charik_solve(&ik, e, ne, &p, &r);
                double msec = (tl_time_seconds() - t0) * 1000.0;
                total += msec;
                if (msec > worst_ms) worst_ms = msec;
                if (r.pin_error > worst_pin) worst_pin = r.pin_error;
                if (r.goal_error > worst_goal) worst_goal = r.goal_error;
                its += r.iterations;
            }
        }
        double mean = total / (STEPS * REPEAT);
        printf("    auto-rig humano, %d juntas: solver %.3f ms por atualização (pior %.3f ms), %.1f iterações; pior pino %.4f mm; mão ao alvo %.3f mm\n", ik.n, mean, worst_ms,
               (double)its / (STEPS * REPEAT), worst_pin * 1000.0, worst_goal * 1000.0);
        CHECK(worst_pin < 0.5 * AM2_MM && mean < 4.0, "auto-rig humano (%d juntas): pinos abaixo de 0,5 mm (%.4f mm) e menos de 4 ms por atualização (%.3f ms)", ik.n,
              worst_pin * 1000.0, mean);
    }
    scene_clear(&s);
}

static void test_am4_all(void) {
    test_am4_basic();
    test_am4_limits();
    test_am4_measure();
    printf("AM4: em esqueletos por convenção de nomes (ossos posados direto)\n");
    test_am4_skeleton("mixamo", 0);
    test_am4_skeleton("ue", CHARIK_FINGERS);
    test_am4_skeleton("", 0);
    test_am4_autorig();
}

#include "test_am2_drag.c" // AM5: the Pose by dragging tool without its interface

#include "test_am2_rig.c" // AM6: the output on a control rig

#include "test_am2_rigsys.c" // rig systems (Auto-Rig Pro...) and the guide of the correspondence screen

static void test_am2_all_items(void) {
    posemotion_set_enabled(true);
    test_am4_all();
    test_am5_all();
    test_am6_all();
    test_rigsys_all();
    posemotion_set_enabled(false);
}
