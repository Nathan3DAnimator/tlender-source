// Tests of the plan item AM11, the retarget by roles and chains (retarget.h). Included by test_am3.c.
#include "anim.h"
#include "retarget.h"

#define AM11_MM 1e-3f

typedef struct Am11Rig {
    Armature a;
    AmSkel sk;
    CharMap m;
} Am11Rig;

// The rest pose of a skeleton reshaped: the legs, the arms and the trunk made longer or shorter, everything scaled,
// every bone rolled. The joints stay on the same lines, so the reference pose is the same.
static void am11_reshape(Armature* a, float leg, float arm, float trunk, float scale, float roll) {
    for (int b = 0; b < a->bone_count; b++) {
        vec3* pts[2] = { &a->bones[b].head, &a->bones[b].tail };
        for (int k = 0; k < 2; k++) {
            vec3 p = *pts[k];
            if (p.z < 1.0f) p.z *= leg;                         // the legs: below the hips
            else p.z = leg + (p.z - 1.0f) * trunk;              // the trunk and the head on top of them
            if (fabsf(p.x) > 0.15f) p.x = (p.x > 0 ? 1.0f : -1.0f) * (0.15f + (fabsf(p.x) - 0.15f) * arm); // the arms: beyond the shoulders
            *pts[k] = v3_scale(p, scale);
        }
        a->bones[b].roll += roll;
    }
    armature_update(a);
}

// arm_down: the rest pose has the arms that many degrees below the horizontal (the arm factor must then be 1: the
// reshape stretches the arms along X).
static void am11_build(Am11Rig* r, const AmConv* cv, float arm_down, float leg, float arm, float trunk, float scale, float roll) {
    CharAnalysis rep;
    am_skel_build(&r->a, &r->sk, cv, arm_down);
    am11_reshape(&r->a, leg, arm_down != 0.0f ? 1.0f : arm, trunk, scale, roll);
    charmap_analyze(&r->a, NULL, &r->m, &rep);
    charpose_update(&r->a, &r->m);
}

static void am11_free(Am11Rig* r) { armature_free(&r->a); }

static void am11_rest(Armature* a) {
    for (int b = 0; b < a->bone_count; b++) {
        a->bones[b].loc = v3(0, 0, 0);
        quat_identity(a->bones[b].quat);
        a->bones[b].scale = v3(1, 1, 1);
    }
    armature_update(a);
}

static void am11_turn(Armature* a, const CharMap* m, int role, vec3 axis, float deg) {
    if (charmap_bone(a, m, role) >= 0) am_turn_role(a, m, role, axis, deg);
}

// A clip made here, posed by role from the reference pose: a walk on the spot with the arms swinging, the trunk
// twisting, the head turning and a finger curling. t in cycles; `size` scales the hips' motion (the rig's hip height).
static void am11_clip(Armature* a, const CharMap* m, float t, float size, float travel) {
    float ph = 2.0f * TL_PI * t, s = sinf(ph), c = cosf(ph);
    am11_rest(a);
    charpose_apply(a, m, 0.0f); // from the T pose, whatever pose the rig rests in
    int hips = charmap_control(a, m, CR_HIPS);
    armature_update(a);
    mat4 move = mat4_translate(v3(0.03f * s * size, -travel * t * size, (0.03f + 0.02f * cosf(2.0f * ph)) * size)); // the feet stay above the floor
    armature_set_pose_matrix(a, hips, mat4_mul(move, a->bones[hips].pose));
    armature_update(a);
    vec3 X = v3(1, 0, 0), Y = v3(0, 1, 0), Z = v3(0, 0, 1);
    am11_turn(a, m, CR_HIPS, Z, 8.0f * s);
    am11_turn(a, m, CR_SPINE1, Z, -5.0f * s);
    am11_turn(a, m, CR_SPINE1, X, 6.0f);
    am11_turn(a, m, CR_SPINE2, Z, -4.0f * s);
    am11_turn(a, m, CR_CHEST, Z, -5.0f * s);
    am11_turn(a, m, CR_CHEST, X, 4.0f * c);
    am11_turn(a, m, CR_NECK1, X, -6.0f);
    am11_turn(a, m, CR_HEAD, Z, 18.0f * s);
    am11_turn(a, m, CR_HEAD, X, 8.0f * c);
    for (int side = 0; side < 2; side++) {
        int d = side ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        float sg = side ? -1.0f : 1.0f, ss = side ? -s : s, cc = side ? -c : c;
        am11_turn(a, m, CR_THIGH_L + d, X, -28.0f * ss);
        am11_turn(a, m, CR_SHIN_L + d, X, 30.0f + 25.0f * cc);
        am11_turn(a, m, CR_FOOT_L + d, X, -10.0f * ss);
        am11_turn(a, m, CR_CLAVICLE_L + d, Y, sg * 6.0f);
        am11_turn(a, m, CR_UPPER_ARM_L + d, Y, sg * 68.0f);
        am11_turn(a, m, CR_UPPER_ARM_L + d, X, 24.0f * ss);
        am11_turn(a, m, CR_FOREARM_L + d, X, -(22.0f + 14.0f * ss));
        am11_turn(a, m, CR_HAND_L + d, X, -10.0f * cc);
        am11_turn(a, m, CR_INDEX1_L + d, Y, sg * 25.0f * (0.5f + 0.5f * c));
    }
    armature_update(a);
}

// How far the joints of the target are from the source's in the scaled space, and from the bound the proportions
// allow: joint by joint, the sum of the differences between the target's segments and the source's scaled ones from
// the hips down to the joint (what pass 1 alone can be off by: the same directions with other lengths).
static float am11_over_bound(const Retarget* rt, const Am11Rig* src, const Am11Rig* dst, const RetargetSourcePose* sp, float* worst_err) {
    float over = 0.0f, k = retarget_scale(rt);
    *worst_err = 0.0f;
    for (int r = CR_HIPS; r < CR_COUNT; r++) {
        int bs = charmap_bone(&src->a, &src->m, r), bd = charmap_bone(&dst->a, &dst->m, r);
        if (bs < 0 || bd < 0 || charrole_is_twist(r)) continue;
        float bound = 0.0f;
        for (int q = r; q != CR_HIPS && q != CR_NONE;) {
            int ps = charmap_parent_role(&src->m, q), pd = charmap_parent_role(&dst->m, q);
            if (ps != pd || ps == CR_NONE) break;
            float ls = v3_len(v3_sub(src->a.bones[charmap_bone(&src->a, &src->m, q)].head, src->a.bones[charmap_bone(&src->a, &src->m, ps)].head));
            float ld = v3_len(v3_sub(dst->a.bones[charmap_bone(&dst->a, &dst->m, q)].head, dst->a.bones[charmap_bone(&dst->a, &dst->m, pd)].head));
            bound += fabsf(ld - k * ls);
            q = ps;
        }
        float e = v3_len(v3_sub(bone_pose_head(&dst->a.bones[bd]), retarget_map_point(rt, sp->pos[r])));
        *worst_err = fmaxf(*worst_err, e);
        over = fmaxf(over, e - bound);
    }
    return over;
}

static float am11_angle(const float a[4], const float b[4]) {
    float inv[4], d[4];
    quat_conjugate(b, inv);
    quat_mul(a, inv, d);
    return 2.0f * atan2f(sqrtf(d[1] * d[1] + d[2] * d[2] + d[3] * d[3]), fabsf(d[0]));
}

// --- Equal proportions: other names, other rest pose, other rolls, another size ------------------------------------------------

static void test_am11_equal(void) {
    printf("AM11: proporções iguais (outros nomes, outra rolagem dos ossos, outro tamanho)\n");
    static Am11Rig src, dst;
    static RetargetSourcePose sp;
    Retarget* rt = retarget_new();
    RetargetParams p;
    retarget_params_roles(&p);
    struct {
        int src_conv, dst_conv;
        float scale, roll;
        const char* label;
    } cases[] = {
        { 1, 3, 1.37f, 0.7f, "Mixamo em pose T para VRoid em pose A, 1,37 vez o tamanho, ossos rolados 40 graus" },
        { 3, 5, 0.62f, -1.3f, "VRoid para Biped, 0,62 vez, ossos rolados -74 graus" },
        { 8, 1, 1.0f, 2.2f, "sem nomes para Mixamo, mesmo tamanho, ossos rolados 126 graus" },
    };
    for (int c = 0; c < 3; c++) {
        am11_build(&src, &AM_CONVS[cases[c].src_conv], 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
        am11_build(&dst, &AM_CONVS[cases[c].dst_conv], c == 0 ? 45.0f : 0.0f, 1.0f, 1.0f, 1.0f, cases[c].scale, cases[c].roll);
        bool ok = retarget_bind(rt, &src.a, &src.m, &dst.a, &dst.m, &p);
        float worst = 0.0f, worst_rot = 0.0f, mean_sum = 0.0f;
        int frames = 0, solved = 0, roles = 0;
        for (int f = 0; ok && f < 24; f++) {
            am11_clip(&src.a, &src.m, (float)f / 24.0f, 1.0f, 0.6f);
            RetargetResult res;
            retarget_source_pose(rt, &src.a, &src.m, &sp);
            ok = retarget_apply(rt, &sp, &dst.a, &dst.m, 1.0f / 24.0f, &res);
            float mean = 0.0f;
            worst = fmaxf(worst, retarget_position_error(rt, &sp, &dst.a, &dst.m, NULL, &mean));
            worst_rot = fmaxf(worst_rot, retarget_rotation_error(rt, &sp, &dst.a, &dst.m, false, NULL));
            mean_sum += mean, frames++, solved += res.solved, roles = res.roles;
        }
        float height = 1.7f * cases[c].scale;
        CHECK(ok && fabsf(retarget_scale(rt) - cases[c].scale) < 1e-4f && worst < 1.0f * AM11_MM * height && worst_rot < 0.05f * AM_DEG,
              "%s: pior erro de posição %.4f mm (limite %.2f mm: 1 mm por metro de altura), pior erro de rotação %.4f graus, %d papéis", cases[c].label,
              (double)(worst / AM11_MM), (double)height, (double)(worst_rot / AM_DEG), roles);
        printf("    %s: escala %.3f, pior erro de posição %.5f mm, médio %.5f mm, pior erro de rotação %.5f graus, passada 2 rodou em %d de %d quadros\n", cases[c].label,
               (double)retarget_scale(rt), (double)(worst / AM11_MM), (double)(mean_sum / (float)frames / AM11_MM), (double)(worst_rot / AM_DEG), solved, frames);
        am11_free(&src);
        am11_free(&dst);
    }
    retarget_free(rt);
}

// --- Other proportions --------------------------------------------------------------------------------------------------------------

static void test_am11_proportions(void) {
    printf("AM11: proporções diferentes\n");
    static Am11Rig src, dst;
    static RetargetSourcePose sp;
    Retarget* rt = retarget_new();
    RetargetParams p;
    struct {
        float leg, arm, trunk, scale;
        const char* label;
    } cases[] = {
        { 1.25f, 0.8f, 0.9f, 1.0f, "pernas 25% mais longas, braços 20% mais curtos, tronco 10% mais curto" },
        { 0.7f, 1.3f, 1.2f, 0.5f, "pernas 30% mais curtas, braços 30% mais longos, tronco 20% mais longo, metade do tamanho" },
    };
    for (int c = 0; c < 2; c++) {
        am11_build(&src, &AM_CONVS[1], 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
        am11_build(&dst, &AM_CONVS[c ? 3 : 5], 0.0f, cases[c].leg, cases[c].arm, cases[c].trunk, cases[c].scale, 0.9f); // Biped and VRoid: the spine and the neck of the source
        // pass 1 alone: every joint inside what the proportions allow
        retarget_params_roles(&p);
        p.ik_feet = false, p.hands = RTH_FK, p.foot_contact = false;
        bool ok = retarget_bind(rt, &src.a, &src.m, &dst.a, &dst.m, &p);
        float over = 0.0f, worst_fk = 0.0f, worst_rot = 0.0f;
        for (int f = 0; ok && f < 24; f++) {
            am11_clip(&src.a, &src.m, (float)f / 24.0f, 1.0f, 0.6f);
            retarget_source_pose(rt, &src.a, &src.m, &sp);
            ok = retarget_apply(rt, &sp, &dst.a, &dst.m, 1.0f / 24.0f, NULL);
            float e;
            over = fmaxf(over, am11_over_bound(rt, &src, &dst, &sp, &e));
            worst_fk = fmaxf(worst_fk, e);
            worst_rot = fmaxf(worst_rot, retarget_rotation_error(rt, &sp, &dst.a, &dst.m, false, NULL));
        }
        float height = dst.a.bones[charmap_bone(&dst.a, &dst.m, CR_HEAD)].tail.z;
        CHECK(ok && over < 1.0f * AM11_MM * height && worst_rot < 0.05f * AM_DEG,
              "%s; só a passada 1: nenhuma junta passa do que a diferença de proporção permite (sobra %.4f mm), rotações iguais (pior %.4f graus)",
              cases[c].label, (double)(over / AM11_MM), (double)(worst_rot / AM_DEG));
        // with pass 2: the feet where the source's are, the hands where the source's reach
        retarget_params_roles(&p);
        p.foot_contact = false;
        ok = retarget_bind(rt, &src.a, &src.m, &dst.a, &dst.m, &p);
        float foot = 0.0f, hand = 0.0f, worst = 0.0f, mean_sum = 0.0f, rot_out = 0.0f, floor_min = 1e9f;
        int solved = 0, iters = 0;
        float floor = posedrag_rest_floor(&dst.a, &dst.m);
        for (int f = 0; ok && f < 24; f++) {
            am11_clip(&src.a, &src.m, (float)f / 24.0f, 1.0f, 0.6f);
            RetargetResult res;
            retarget_source_pose(rt, &src.a, &src.m, &sp);
            ok = retarget_apply(rt, &sp, &dst.a, &dst.m, 1.0f / 24.0f, &res);
            for (int s = 0; s < 2; s++) {
                foot = fmaxf(foot, res.foot_error[s]), hand = fmaxf(hand, res.hand_error[s]);
                int fb = charmap_bone(&dst.a, &dst.m, s ? CR_FOOT_R : CR_FOOT_L);
                floor_min = fminf(floor_min, bone_pose_head(&dst.a.bones[fb]).z - floor - posedrag_ankle_height(&dst.a, &dst.m, s));
            }
            float mean = 0.0f;
            worst = fmaxf(worst, retarget_position_error(rt, &sp, &dst.a, &dst.m, NULL, &mean));
            mean_sum += mean;
            rot_out = fmaxf(rot_out, retarget_rotation_error(rt, &sp, &dst.a, &dst.m, true, NULL));
            solved += res.solved, iters += res.iterations;
        }
        CHECK(ok && foot < 0.5f * AM11_MM && hand < 0.5f * AM11_MM && rot_out < 0.05f * AM_DEG && floor_min > -0.01f * AM11_MM,
              "%s; com a passada 2: pés a %.4f mm e mãos a %.4f mm dos alvos (limite 0,5 mm), cabeça e dedos com a rotação da fonte (pior %.4f graus)",
              cases[c].label, (double)(foot / AM11_MM), (double)(hand / AM11_MM), (double)(rot_out / AM_DEG));
        printf("    altura %.2f m, escala %.3f; juntas contra a fonte no espaço escalado: pior %.1f mm só com a passada 1, pior %.1f mm e média %.1f mm com a "
               "passada 2; %d de 24 quadros resolvidos, %.1f iterações por quadro\n",
               (double)height, (double)retarget_scale(rt), (double)(worst_fk / AM11_MM), (double)(worst / AM11_MM), (double)(mean_sum / 24.0f / AM11_MM), solved,
               solved ? (double)iters / (double)solved : 0.0);
        printf("    passada 1: sobra sobre o que a proporção permite %.5f mm, pior rotação %.5f graus; passada 2: pés %.5f mm, mãos %.5f mm, cabeça e dedos %.5f graus\n",
               (double)(over / AM11_MM), (double)(worst_rot / AM_DEG), (double)(foot / AM11_MM), (double)(hand / AM11_MM), (double)(rot_out / AM_DEG));
        am11_free(&src);
        am11_free(&dst);
    }
    retarget_free(rt);
}

// --- Chains with other numbers of bones ---------------------------------------------------------------------------------------------

// A tail of `count` bones off the hips; the bones in out[], the last one returned.
static int am11_tail(Armature* a, const CharMap* m, int count, float length, int* out) {
    int hips = charmap_bone(a, m, CR_HIPS);
    vec3 from = a->bones[hips].head;
    int last = -1, prev = hips;
    for (int i = 0; i < count; i++) {
        char name[32];
        snprintf(name, sizeof name, "tail.%03d", i);
        vec3 h = v3_add(from, v3(0, length * (float)i / (float)count, -0.02f * (float)i)), t = v3_add(from, v3(0, length * (float)(i + 1) / (float)count, -0.02f * (float)(i + 1)));
        int b = armature_add_bone(a, name, h, t);
        armature_set_bone_parent(a, b, prev, false);
        out[i] = b;
        prev = last = b;
    }
    armature_update(a);
    return last;
}

static void test_am11_chains(void) {
    printf("AM11: cadeias com número diferente de ossos\n");
    static Am11Rig src, dst;
    static RetargetSourcePose sp;
    Retarget* rt = retarget_new();
    RetargetParams p;
    retarget_params_roles(&p);
    p.ik_feet = false, p.hands = RTH_FK;
    CharAnalysis rep;
    // spine 3 to 5, neck 1 to 2 (Mixamo to the UE mannequin), a tail of 4 to one of 7
    am11_build(&src, &AM_CONVS[1], 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    am11_build(&dst, &AM_CONVS[2], 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.5f);
    int src_tail[4], dst_tail[7];
    int src_end = am11_tail(&src.a, &src.m, 4, 0.8f, src_tail), dst_end = am11_tail(&dst.a, &dst.m, 7, 0.8f, dst_tail);
    charmap_analyze(&src.a, NULL, &src.m, &rep);
    charmap_analyze(&dst.a, NULL, &dst.m, &rep);
    charpose_update(&src.a, &src.m);
    charpose_update(&dst.a, &dst.m);
    int src_tails = am10_chain_kinds(&src.m, CCK_TAIL), dst_tails = am10_chain_kinds(&dst.m, CCK_TAIL);
    bool ok = retarget_bind(rt, &src.a, &src.m, &dst.a, &dst.m, &p);
    float chest = 0.0f, head = 0.0f, hand = 0.0f, tail = 0.0f, spine_pos = 0.0f;
    int chain_bones = 0;
    for (int f = 0; ok && f < 24; f++) {
        am11_clip(&src.a, &src.m, (float)f / 24.0f, 1.0f, 0.0f);
        // the source's tail curls
        for (int i = 0; i < 4; i++) quat_from_axis_angle(v3(1, 0, 0), (12.0f + 6.0f * sinf((float)f * 0.3f)) * AM_DEG, src.a.bones[src_tail[i]].quat);
        armature_update(&src.a);
        RetargetResult res;
        retarget_source_pose(rt, &src.a, &src.m, &sp);
        ok = retarget_apply(rt, &sp, &dst.a, &dst.m, 0.0f, &res);
        chain_bones = res.chain_bones;
        // the ends of the chains turn as the source's: the chest, the head, the tail's last bone
        static const int roles[3] = { CR_CHEST, CR_HEAD, CR_HAND_L };
        float e[3];
        for (int k = 0; k < 3; k++) {
            float sq[4], dq[4], sd[4], dd[4], sref[4], dref[4], inv[4];
            charpose_bone_rotation(&src.a.bones[charmap_bone(&src.a, &src.m, roles[k])], false, sq);
            charpose_bone_rotation(&dst.a.bones[charmap_bone(&dst.a, &dst.m, roles[k])], false, dq);
            charpose_role_target(&src.a, &src.m, roles[k], 0.0f, sref);
            charpose_role_target(&dst.a, &dst.m, roles[k], 0.0f, dref);
            quat_conjugate(sref, inv), quat_mul(sq, inv, sd);
            quat_conjugate(dref, inv), quat_mul(dq, inv, dd);
            e[k] = am11_angle(sd, dd);
        }
        chest = fmaxf(chest, e[0]), head = fmaxf(head, e[1]), hand = fmaxf(hand, e[2]);
        float sq[4], dq[4], sr[4], dr[4], sd[4], dd[4], inv[4];
        charpose_bone_rotation(&src.a.bones[src_end], false, sq), charpose_bone_rotation(&src.a.bones[src_end], true, sr);
        charpose_bone_rotation(&dst.a.bones[dst_end], false, dq), charpose_bone_rotation(&dst.a.bones[dst_end], true, dr);
        quat_conjugate(sr, inv), quat_mul(sq, inv, sd);
        quat_conjugate(dr, inv), quat_mul(dq, inv, dd);
        tail = fmaxf(tail, am11_angle(sd, dd));
        vec3 sc = bone_pose_head(&src.a.bones[charmap_bone(&src.a, &src.m, CR_NECK1)]), dc = bone_pose_head(&dst.a.bones[charmap_bone(&dst.a, &dst.m, CR_NECK1)]);
        spine_pos = fmaxf(spine_pos, v3_len(v3_sub(dc, retarget_map_point(rt, sc))));
    }
    CHECK(ok && src_tails == 1 && dst_tails == 1 && chain_bones == 7, "caudas pareadas pelo nome: %d osso(s) da cauda de 7 posados a partir da de 4", chain_bones);
    CHECK(chest < 0.05f * AM_DEG && head < 0.05f * AM_DEG && hand < 0.05f * AM_DEG,
          "coluna de 3 para 5 ossos e pescoço de 1 para 2: o peito, a cabeça e a mão giram como na fonte (pior %.4f, %.4f, %.4f graus)", (double)(chest / AM_DEG),
          (double)(head / AM_DEG), (double)(hand / AM_DEG));
    CHECK(tail < 0.05f * AM_DEG, "cauda de 4 para 7 ossos: a ponta gira como a da fonte (pior %.4f graus)", (double)(tail / AM_DEG));
    printf("    topo da coluna (base do pescoço) contra a fonte, coluna de 3 para 5 ossos: pior %.2f mm; rotação do peito %.5f, da cabeça %.5f, da mão %.5f, da ponta "
           "da cauda %.5f graus\n",
           (double)(spine_pos / AM11_MM), (double)(chest / AM_DEG), (double)(head / AM_DEG), (double)(hand / AM_DEG), (double)(tail / AM_DEG));
    am11_free(&src);
    am11_free(&dst);
    retarget_free(rt);
}

// --- Foot contact ----------------------------------------------------------------------------------------------------------------------

// A clip where the left foot stands for a while and the body sways over it (the hips move, the leg compensates only
// in part: the foot slides a little, as a foot of a noisy capture does), then the foot steps away.
static void am11_stand_clip(Armature* a, const CharMap* m, int frame) {
    am11_rest(a);
    charpose_apply(a, m, 0.0f);
    int hips = charmap_control(a, m, CR_HIPS);
    armature_update(a);
    float sway = 0.004f * sinf(0.6f * (float)frame);
    armature_set_pose_matrix(a, hips, mat4_mul(mat4_translate(v3(sway, 0.5f * sway, 0)), a->bones[hips].pose));
    armature_update(a);
    if (frame >= 30) { // the step: the left leg lifts and swings forward
        float u = (float)(frame - 30) / 10.0f;
        am11_turn(a, m, CR_THIGH_L, v3(1, 0, 0), -35.0f * u);
        am11_turn(a, m, CR_SHIN_L, v3(1, 0, 0), 50.0f * u);
    }
    armature_update(a);
}

static void test_am11_contact(void) {
    printf("AM11: contato de pé\n");
    static Am11Rig src, dst;
    static RetargetSourcePose sp;
    Retarget* rt = retarget_new();
    RetargetParams p;
    const float fps = 30.0f;
    am11_build(&src, &AM_CONVS[1], 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    am11_build(&dst, &AM_CONVS[2], 0.0f, 1.2f, 1.0f, 0.9f, 1.3f, 0.4f);
    int fb = charmap_bone(&dst.a, &dst.m, CR_FOOT_L), sb = charmap_bone(&src.a, &src.m, CR_FOOT_L);
    for (int mode = 0; mode < 3; mode++) { // 0: no hold; 1: contacts detected; 2: contacts given by the source
        retarget_params_roles(&p);
        p.foot_contact = mode != 0;
        bool ok = retarget_bind(rt, &src.a, &src.m, &dst.a, &dst.m, &p);
        float slide = 0.0f, src_slide = 0.0f, jump = 0.0f;
        vec3 prev = v3(0, 0, 0), sprev = v3(0, 0, 0);
        int held = 0, held_after_step = 0;
        for (int f = 0; ok && f <= 40; f++) {
            am11_stand_clip(&src.a, &src.m, f);
            retarget_source_pose(rt, &src.a, &src.m, &sp);
            if (mode == 2) sp.has_contact = true, sp.contact[0] = f < 30, sp.contact[1] = true;
            RetargetResult res;
            ok = retarget_apply(rt, &sp, &dst.a, &dst.m, 1.0f / fps, &res);
            vec3 now = bone_pose_head(&dst.a.bones[fb]), snow = bone_pose_head(&src.a.bones[sb]);
            float step = sqrtf((now.x - prev.x) * (now.x - prev.x) + (now.y - prev.y) * (now.y - prev.y));
            if (f >= 2 && f < 30) {
                slide = fmaxf(slide, step * fps);
                src_slide = fmaxf(src_slide, sqrtf((snow.x - sprev.x) * (snow.x - sprev.x) + (snow.y - sprev.y) * (snow.y - sprev.y)) * fps);
                held += res.contact[0];
            }
            if (f >= 30) {
                jump = fmaxf(jump, v3_len(v3_sub(now, prev)));
                if (f >= 34) held_after_step += res.contact[0];
            }
            prev = now, sprev = snow;
        }
        float cm = 100.0f;
        printf("    %s: pé da fonte desliza %.3f cm/s, pé do alvo %.5f cm/s, segurado em %d de 28 quadros\n",
               mode == 0 ? "sem segurar" : mode == 1 ? "contato detectado" : "contato dado pela fonte", (double)(src_slide * cm), (double)(slide * cm), held);
        if (mode == 0) {
            CHECK(ok && slide > 0.1f / cm, "sem segurar: o pé do alvo desliza junto com o da fonte (fonte %.2f cm/s, alvo %.2f cm/s)", (double)(src_slide * cm),
                  (double)(slide * cm));
        } else {
            CHECK(ok && held == 28 && slide < 0.01f / cm && held_after_step == 0,
                  "%s: pé segurado em %d de 28 quadros, desliza %.4f cm/s (fonte %.2f cm/s; limite 0,01 cm/s), solto quando dá o passo",
                  mode == 1 ? "contato detectado" : "contato dado pela fonte", held, (double)(slide * cm), (double)(src_slide * cm));
            printf("    ao soltar: maior passo do pé entre dois quadros %.1f mm (o passo da fonte no espaço escalado mais o resto do que foi segurado, em %d quadros)\n",
                   (double)(jump / AM11_MM), 4);
        }
    }
    // the floor: no ankle below its standing height
    retarget_params_roles(&p);
    bool ok = retarget_bind(rt, &src.a, &src.m, &dst.a, &dst.m, &p);
    float lowest = 1e9f;
    for (int f = 0; ok && f < 24; f++) {
        am11_clip(&src.a, &src.m, (float)f / 24.0f, 1.0f, 0.5f);
        int hips = charmap_control(&src.a, &src.m, CR_HIPS);
        armature_set_pose_matrix(&src.a, hips, mat4_mul(mat4_translate(v3(0, 0, -0.06f)), src.a.bones[hips].pose)); // the source sinks into its floor
        armature_update(&src.a);
        ok = retarget_pose(rt, &src.a, &src.m, &dst.a, &dst.m, 1.0f / 24.0f, NULL);
        for (int s = 0; s < 2; s++)
            lowest = fminf(lowest, bone_pose_head(&dst.a.bones[charmap_bone(&dst.a, &dst.m, s ? CR_FOOT_R : CR_FOOT_L)]).z - posedrag_rest_floor(&dst.a, &dst.m) -
                                       posedrag_ankle_height(&dst.a, &dst.m, s));
    }
    CHECK(ok && lowest > -0.5f * AM11_MM, "fonte que afunda 6 cm no chão: nenhum tornozelo do alvo abaixo da altura de pé no chão (o mais baixo: %.3f mm)",
          (double)(lowest / AM11_MM));
    am11_free(&src);
    am11_free(&dst);
    retarget_free(rt);
}

// --- A source that is not an armature (what the live capture of the plan's I15 will hand over) ---------------------------------------

static void test_am11_source(void) {
    printf("AM11: fonte que não é armature\n");
    static Am11Rig src, a, b;
    static RetargetSourcePose sp, hand;
    RetargetSourceRef ref;
    Retarget* rt = retarget_new();
    Retarget* rt2 = retarget_new();
    RetargetParams p;
    retarget_params_roles(&p);
    am11_build(&src, &AM_CONVS[7], 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f); // the SMPL names: no fingers, no toes
    am11_build(&a, &AM_CONVS[0], 0.0f, 1.1f, 0.9f, 1.0f, 1.2f, 0.3f);
    am11_build(&b, &AM_CONVS[0], 0.0f, 1.1f, 0.9f, 1.0f, 1.2f, 0.3f);
    retarget_source_ref(&src.a, &src.m, &ref);
    bool ok = retarget_bind(rt, &src.a, &src.m, &a.a, &a.m, &p) && retarget_bind_source(rt2, &ref, &b.a, &b.m, &p);
    float diff = 0.0f;
    for (int f = 0; ok && f < 12; f++) {
        am11_clip(&src.a, &src.m, (float)f / 12.0f, 1.0f, 0.4f);
        retarget_source_pose(rt, &src.a, &src.m, &sp);
        // the same pose handed over by role, as a capture would: orientations and joints, nothing else
        memset(&hand, 0, sizeof hand);
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            int bone = charmap_bone(&src.a, &src.m, r);
            if (bone < 0) continue;
            hand.has[r] = true;
            charpose_bone_rotation(&src.a.bones[bone], false, hand.quat[r]);
            hand.pos[r] = bone_pose_head(&src.a.bones[bone]);
        }
        ok = retarget_apply(rt, &sp, &a.a, &a.m, 1.0f / 12.0f, NULL) && retarget_apply(rt2, &hand, &b.a, &b.m, 1.0f / 12.0f, NULL);
        for (int i = 0; i < a.a.bone_count; i++) diff = fmaxf(diff, v3_len(v3_sub(bone_pose_head(&a.a.bones[i]), bone_pose_head(&b.a.bones[i]))));
    }
    CHECK(ok && diff < 1e-6f, "a pose entregue por papel (orientações e juntas) dá o mesmo resultado da armature (diferença %.2g m)", (double)diff);
    // a source without hips cannot be bound; a target without a map neither
    RetargetSourceRef none;
    memset(&none, 0, sizeof none);
    CHECK(!retarget_bind_source(rt2, &none, &b.a, &b.m, &p) && !retarget_bind(rt, &src.a, &src.m, &b.a, NULL, &p) && !retarget_apply(rt2, &hand, &b.a, &b.m, 0.0f, NULL),
          "fonte sem quadril ou alvo sem mapa: não liga e não posa");
    am11_free(&src);
    am11_free(&a);
    am11_free(&b);
    retarget_free(rt);
    retarget_free(rt2);
}

// --- On a scene: keys on a layer ----------------------------------------------------------------------------------------------------------

static int am11_scene_skel(Scene* s, const AmConv* cv, vec3 at, float leg, float arm, float trunk, float scale, float roll) {
    int o = scene_add_armature(s, at);
    Armature* a = o >= 0 ? object_armature(s, &s->objects[o]) : NULL;
    if (!a) return -1;
    static AmSkel sk;
    armature_free(a);
    am_skel_build(a, &sk, cv, 0.0f);
    am11_reshape(a, leg, arm, trunk, scale, roll);
    CharMap* m = armature_charmap_ensure(a);
    CharAnalysis rep;
    if (!m || !charmap_analyze(a, NULL, m, &rep)) return -1;
    charpose_update(a, m);
    return o;
}

// Keys the source's clip on the base layer: every bone of a role, every `step` frames.
static void am11_key_clip(Scene* s, int object, int f0, int f1, int step, float travel) {
    Armature* a = object_armature(s, &s->objects[object]);
    for (int f = f0; f <= f1; f += step) {
        am11_clip(a, a->charmap, (float)(f - f0) / (float)(f1 - f0), 1.0f, travel);
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            int b = charmap_bone(a, a->charmap, r);
            if (b >= 0) anim_key_bone(s, object, b, (float)f, KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
        }
    }
    am11_rest(a);
}

static void test_am11_bake(void) {
    printf("AM11: na cena, com keys numa camada\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    int src = am11_scene_skel(&s, &AM_CONVS[1], v3(-2, 0, 0), 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    int dst = am11_scene_skel(&s, &AM_CONVS[2], v3(2, 0, 0), 1.2f, 0.85f, 0.95f, 1.15f, 0.6f);
    bool built = src >= 0 && dst >= 0;
    if (!built) {
        CHECK(false, "cena com a fonte e o alvo");
        scene_clear(&s);
        return;
    }
    am11_key_clip(&s, src, 1, 25, 1, 0.5f);
    int layer = anim_layer_add(&s, "Retarget", LAYER_OVERRIDE);
    RetargetBakeArgs args;
    memset(&args, 0, sizeof args);
    args.src_object = src, args.dst_object = dst, args.frame_start = 1, args.frame_end = 25, args.step = 1, args.layer = layer;
    retarget_params_roles(&args.params);
    RetargetReport rep;
    Armature* da = object_armature(&s, &s.objects[dst]);
    static PoseSnap before;
    memset(&before, 0, sizeof before);
    s.frame_current = 7;
    anim_evaluate_scene(&s, 7.0f);
    scene_update_world(&s);
    posesnap_take(&before, object_armature(&s, &s.objects[src]));
    int frames = retarget_bake(&s, &args, &rep);
    const Action* act = anim_object_action(&s, dst, layer, false);
    const Action* base = anim_object_action(&s, dst, 0, false);
    int curves = act ? act->curve_count : 0, keys = 0;
    for (int c = 0; c < curves; c++) keys += act->curves[c].count;
    CHECK(frames == 25 && act && !base && curves > 0 && keys == curves * 25 && rep.bones_keyed > 20,
          "25 quadros assados: %d ossos com keys, %d curvas com 25 keys cada na camada do retarget, nada na camada base", rep.bones_keyed, curves);
    CHECK(rep.worst_foot_error < 0.5f * AM11_MM && rep.worst_hand_error < 0.5f * AM11_MM,
          "durante o assado: pés a %.4f mm e mãos a %.4f mm dos alvos (limite 0,5 mm)", (double)(rep.worst_foot_error / AM11_MM),
          (double)(rep.worst_hand_error / AM11_MM));
    CHECK(s.frame_current == 7 && posesnap_changed(&before, object_armature(&s, &s.objects[src]), NULL, NULL, 0) == 0,
          "a cena volta ao quadro em que estava e a fonte fica como era");
    // the keys give the retargeted pose back: evaluate the scene at a frame and retarget live from the same frame
    Retarget* rt = retarget_new();
    static RetargetSourcePose sp;
    static Armature live;
    Armature* sa = object_armature(&s, &s.objects[src]);
    da = object_armature(&s, &s.objects[dst]);
    float worst = 0.0f, feet = 0.0f;
    bool ok = retarget_bake_bind(&s, src, dst, &args.params, rt) && armature_copy(&live, da);
    for (int f = 1; ok && f <= 25; f += 3) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        retarget_source_pose(rt, sa, sa->charmap, &sp);
        for (int side = 0; side < 2; side++) {
            int fb = charmap_bone(da, da->charmap, side ? CR_FOOT_R : CR_FOOT_L);
            vec3 want = retarget_map_point(rt, sp.pos[side ? CR_FOOT_R : CR_FOOT_L]);
            vec3 got = bone_pose_head(&da->bones[fb]);
            feet = fmaxf(feet, sqrtf((want.x - got.x) * (want.x - got.x) + (want.y - got.y) * (want.y - got.y)));
        }
        float mean;
        worst = fmaxf(worst, retarget_position_error(rt, &sp, da, da->charmap, NULL, &mean));
    }
    CHECK(ok && feet < 1.0f * AM11_MM, "avaliar a cena pelas keys devolve a pose: pés a %.3f mm (na horizontal) de onde os da fonte estão no espaço escalado", (double)(feet / AM11_MM));
    printf("    juntas contra a fonte no espaço escalado, pelas keys: pior %.1f mm; no assado: pior %.1f mm, média %.1f mm; %.3f ms por quadro (ligar, posar e resolver)\n",
           (double)(worst / AM11_MM), (double)(rep.worst_position_error / AM11_MM), (double)(rep.mean_position_error / AM11_MM), rep.ms_per_frame);
    // the layer is a common layer: with its weight at 0 the target is at rest again; muted too
    da = object_armature(&s, &s.objects[dst]);
    float off[2] = { 0.0f, 0.0f };
    for (int w = 0; w < 2; w++) {
        am11_rest(da); // channels no layer animates keep the values they have: start each evaluation from the rest pose
        s.layers[layer].weight = (float)w;
        anim_evaluate_scene(&s, 13.0f);
        scene_update_world(&s);
        for (int b = 0; b < da->bone_count; b++) off[w] = fmaxf(off[w], v3_len(v3_sub(bone_pose_head(&da->bones[b]), da->bones[b].head)));
    }
    CHECK(off[0] < 1e-5f && off[1] > 0.05f, "a camada é uma camada comum: com o peso em 0 o alvo fica no descanso (%.2g m), com o peso em 1 fica na pose (%.2f m)",
          (double)off[0], (double)off[1]);
    // every other frame, and a locked layer
    int layer2 = anim_layer_add(&s, "Retarget 2", LAYER_OVERRIDE);
    args.layer = layer2, args.step = 2;
    frames = retarget_bake(&s, &args, &rep);
    const Action* act2 = anim_object_action(&s, dst, layer2, false);
    CHECK(frames == 13 && act2 && act2->curve_count > 0 && act2->curves[0].count == 13, "de 2 em 2 quadros: 13 quadros, 13 keys por curva");
    s.layers[layer2].lock = true;
    CHECK(retarget_bake(&s, &args, &rep) == 0, "camada travada: nada é assado");
    armature_free(&live);
    posesnap_free(&before);
    retarget_free(rt);
    scene_clear(&s);
}

// A control rig as the target: the keys go to its controls.
static void test_am11_rig(void) {
    printf("AM11: alvo com rig de controle (auto-rig humano gerado)\n");
    static Scene s;
    AutoRigReport ar;
    scene_init_empty(&s);
    s.fps = 24.0f;
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    int src = am11_scene_skel(&s, &AM_CONVS[1], v3(-2, 0, 0), 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    Armature* ra = rig >= 0 ? object_armature(&s, &s.objects[rig]) : NULL;
    CharMap* rm = ra ? armature_charmap_ensure(ra) : NULL;
    CharAnalysis crep;
    bool ok = ra && rm && src >= 0 && charmap_analyze(ra, NULL, rm, &crep);
    if (!ok) {
        CHECK(false, "auto-rig humano gerado e a fonte na cena");
        scene_clear(&s);
        return;
    }
    charpose_update(ra, rm);
    scene_update_world(&s);
    am11_key_clip(&s, src, 1, 13, 1, 0.3f);
    int layer = anim_layer_add(&s, "Retarget", LAYER_OVERRIDE);
    RetargetBakeArgs args;
    memset(&args, 0, sizeof args);
    args.src_object = src, args.dst_object = rig, args.frame_start = 1, args.frame_end = 13, args.step = 1, args.layer = layer;
    retarget_params_roles(&args.params);
    RetargetReport rep;
    int frames = retarget_bake(&s, &args, &rep);
    const Action* act = anim_object_action(&s, rig, layer, false);
    ra = object_armature(&s, &s.objects[rig]);
    int on_controls = 0, on_inner = 0, torso = 0, arm_fk = 0;
    for (int c = 0; act && c < act->curve_count; c++) {
        const char* bone = act->curves[c].bone;
        if (!bone[0]) continue;
        int b = armature_find_bone(ra, bone);
        if (b >= 0 && poserig_keyable(ra, b, false)) on_controls++;
        else on_inner++;
        torso += strcmp(bone, "torso") == 0;
        arm_fk += strcmp(bone, "upper_arm_fk.L") == 0 || strcmp(bone, "upper_arm_ik.L") == 0 || strcmp(bone, "hand_ik.L") == 0;
    }
    CHECK(frames == 13 && act && on_controls > 0 && on_inner == 0 && torso > 0 && arm_fk > 0,
          "13 quadros assados no rig de controle: %d curvas, todas em controles (0 em ossos internos: %d), o torso e os controles do braço com keys", on_controls,
          on_inner);
    // the pose the keys give: the skeleton against the source in the scaled space
    Retarget* rt = retarget_new();
    static RetargetSourcePose sp;
    Armature* sa = object_armature(&s, &s.objects[src]);
    float feet = 0.0f, worst = 0.0f, head_rot = 0.0f;
    int worst_role = CR_NONE;
    ok = retarget_bake_bind(&s, src, rig, &args.params, rt);
    for (int f = 1; ok && f <= 13; f += 2) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        retarget_source_pose(rt, sa, sa->charmap, &sp);
        for (int side = 0; side < 2; side++) {
            int fb = charmap_bone(ra, rm, side ? CR_FOOT_R : CR_FOOT_L);
            vec3 want = retarget_map_point(rt, sp.pos[side ? CR_FOOT_R : CR_FOOT_L]), got = bone_pose_head(&ra->bones[fb]);
            feet = fmaxf(feet, sqrtf((want.x - got.x) * (want.x - got.x) + (want.y - got.y) * (want.y - got.y)));
        }
        float mean;
        worst = fmaxf(worst, retarget_position_error(rt, &sp, ra, rm, NULL, &mean));
        { int wr = CR_NONE; float hr = retarget_rotation_error(rt, &sp, ra, rm, true, &wr); if (hr > head_rot) head_rot = hr, worst_role = wr; }
    }
    printf("    pelas keys nos controles: pés a %.2f mm (na horizontal) da fonte no espaço escalado, pior junta %.1f mm, fora dos membros %.3f graus (%s); no assado: pés %.3f mm, "
           "%.3f ms por quadro\n",
           (double)(feet / AM11_MM), (double)(worst / AM11_MM), (double)(head_rot / AM_DEG), charrole_code(worst_role), (double)(rep.worst_foot_error / AM11_MM), rep.ms_per_frame);
    CHECK(ok && feet < 5.0f * AM11_MM, "avaliar o rig pelas keys dos controles põe os pés a %.2f mm de onde os da fonte estão (limite 5 mm num rig de controle)",
          (double)(feet / AM11_MM));
    printf("    rig como está: %d juntas que o rig não deixa posar ficaram de fora, %d membros levados pelos controles de IK\n", rep.locked_joints, rep.ik_limbs);
    // the rig switched to FK first: every joint takes the source's turn
    int layer2 = anim_layer_add(&s, "Retarget FK", LAYER_OVERRIDE);
    s.layers[layer].mute = true;
    args.layer = layer2, args.rig_to_fk = true;
    RetargetReport rep2;
    frames = retarget_bake(&s, &args, &rep2);
    float feet2 = 0.0f, rot2 = 0.0f;
    int role2 = CR_NONE;
    ra = object_armature(&s, &s.objects[rig]);
    for (int f = 1; ok && frames && f <= 13; f += 2) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        retarget_source_pose(rt, sa, sa->charmap, &sp);
        for (int side = 0; side < 2; side++) {
            int fb = charmap_bone(ra, rm, side ? CR_FOOT_R : CR_FOOT_L);
            vec3 want = retarget_map_point(rt, sp.pos[side ? CR_FOOT_R : CR_FOOT_L]), got = bone_pose_head(&ra->bones[fb]);
            feet2 = fmaxf(feet2, sqrtf((want.x - got.x) * (want.x - got.x) + (want.y - got.y) * (want.y - got.y)));
        }
        int wr = CR_NONE;
        float e = retarget_rotation_error(rt, &sp, ra, rm, true, &wr);
        if (e > rot2) rot2 = e, role2 = wr;
    }
    printf("    com \"passar o rig para FK\": %d juntas de fora, %d membros em IK; pelas keys: pés a %.2f mm, fora dos membros %.3f graus (%s); %.3f ms por quadro\n",
           rep2.locked_joints, rep2.ik_limbs, (double)(feet2 / AM11_MM), (double)(rot2 / AM_DEG), charrole_code(role2), rep2.ms_per_frame);
    CHECK(frames == 13 && rep2.locked_joints == 0 && rep2.ik_limbs == 0 && feet2 < 5.0f * AM11_MM,
          "com o rig passado para FK: nenhuma junta fica de fora (%d), nenhum membro em IK (%d), pés a %.2f mm pelas keys (limite 5 mm)", rep2.locked_joints,
          rep2.ik_limbs, (double)(feet2 / AM11_MM));
    retarget_free(rt);
    scene_clear(&s);
}

static void test_am11_measure(void) {
    printf("AM11: tempo por quadro (só o retarget: ler a pose da fonte, as duas passadas e escrever no alvo)\n");
    static Am11Rig src, dst;
    static RetargetSourcePose sp[48];
    Retarget* rt = retarget_new();
    RetargetParams p;
    retarget_params_roles(&p);
    am11_build(&src, &AM_CONVS[1], 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    am11_build(&dst, &AM_CONVS[2], 0.0f, 1.2f, 0.85f, 0.95f, 1.15f, 0.6f);
    bool ok = retarget_bind(rt, &src.a, &src.m, &dst.a, &dst.m, &p);
    for (int f = 0; f < 48; f++) {
        am11_clip(&src.a, &src.m, (float)f / 24.0f, 1.0f, 0.5f);
        retarget_source_pose(rt, &src.a, &src.m, &sp[f]);
    }
    double worst = 0.0, total = 0.0;
    int n = 0;
    for (int rep = 0; ok && rep < 10; rep++) {
        retarget_reset(rt);
        for (int f = 0; f < 48; f++) {
            double t0 = tl_time_seconds();
            ok = retarget_apply(rt, &sp[f], &dst.a, &dst.m, 1.0f / 24.0f, NULL);
            double ms = (tl_time_seconds() - t0) * 1000.0;
            total += ms, n++;
            if (ms > worst) worst = ms;
        }
    }
    CHECK(ok && total / (double)n < 4.0, "%d ossos de alvo, proporções diferentes, 480 quadros: %.3f ms por quadro em média, pior %.3f ms (limite 4 ms, o do AM4)",
          dst.a.bone_count, total / (double)n, worst);
    printf("    alvo de %d ossos, proporções diferentes, 480 quadros: %.3f ms por quadro em média, pior %.3f ms\n", dst.a.bone_count, total / (double)n, worst);
    am11_free(&src);
    am11_free(&dst);
    retarget_free(rt);
}

static void test_am11_all(void) {
    test_am11_equal();
    test_am11_proportions();
    test_am11_chains();
    test_am11_contact();
    test_am11_source();
    test_am11_bake();
    test_am11_rig();
    test_am11_measure();
}
