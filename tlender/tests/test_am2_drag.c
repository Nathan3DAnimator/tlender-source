// Tests of the plan item AM5, the Pose by dragging tool without its interface (pose_drag.h). Included by test_am2.c.

typedef struct Am5Rig {
    Armature a;
    AmSkel sk;
    CharMap m;
    PoseDrag d;
} Am5Rig;

static void am5_rig(Am5Rig* r, const char* conv) {
    CharAnalysis rep;
    am_skel_build(&r->a, &r->sk, am4_conv(conv), 0.0f);
    charmap_analyze(&r->a, NULL, &r->m, &rep);
    charpose_update(&r->a, &r->m);
    charlimit_preset_human(&r->m);
    charmass_preset_human(&r->m);
    armature_update(&r->a);
    posedrag_init(&r->d);
    r->d.opt.floor_z = posedrag_rest_floor(&r->a, &r->m);
}

static void am5_rig_free(Am5Rig* r) {
    posedrag_free(&r->d);
    armature_free(&r->a);
}

static vec3 am5_handle(const Am5Rig* r, int h) {
    vec3 p = v3(0, 0, 0);
    posedrag_handle_place(&r->a, &r->m, h, &p, NULL);
    return p;
}

// One drag of a handle by `delta` from where it is (begin, update, end). Returns how far the handle ended from the target.
static float am5_drag(Am5Rig* r, int h, vec3 delta) {
    vec3 target = v3_add(am5_handle(r, h), delta);
    if (!posedrag_begin(&r->d, &r->a, &r->m, h, false)) return 1e9f;
    posedrag_update(&r->d, &r->a, &r->m, target, NULL);
    posedrag_end(&r->d, &r->a, &r->m, true);
    return v3_len(v3_sub(am5_handle(r, h), target));
}

static float am5_flex(const Am5Rig* r, int role) {
    float ang[3] = { 0, 0, 0 };
    charlimit_angles(&r->a, &r->m, role, ang);
    return ang[CLIM_FLEX] / AM_DEG;
}

// The ten test poses of the item: each is made from the rest pose with the tool's own operations, and after each the
// feet that should stay did, no joint is outside its limit and the handle is where it was asked to be.
static void test_am5_poses(const char* conv) {
    printf("AM5: as 10 poses de teste (%s)\n", conv[0] ? conv : "sem nomes");
    static Am5Rig r;
    int done = 0;
    for (int pose = 0; pose < 10; pose++) {
        am5_rig(&r, conv);
        vec3 foot0[2] = { am5_handle(&r, PH_FOOT_L), am5_handle(&r, PH_FOOT_R) };
        vec3 hand0[2] = { am5_handle(&r, PH_HAND_L), am5_handle(&r, PH_HAND_R) };
        float err = 0.0f, feet = 0.0f;
        bool ok = false, check_feet[2] = { true, true };
        const char* name = "";
        char extra[160] = "";
        switch (pose) {
        case 0: { // crouch: the hips go down and back (as a person's do: straight down the ankle's limit stops the shin,
                  // which test_am5_drag checks), the feet stay, the knees bend
            name = "agachar";
            err = am5_drag(&r, PH_HIPS, v3(0, 0.2f, -0.2f));
            float kl = am5_flex(&r, CR_SHIN_L), kr = am5_flex(&r, CR_SHIN_R);
            ok = err < 0.005f && kl > 40.0f && kr > 40.0f;
            snprintf(extra, sizeof extra, "joelhos %.0f e %.0f graus", kl, kr);
            break;
        }
        case 1: { // the right hand up over the head
            name = "mão direita ao alto";
            vec3 t = v3(-0.22f, -0.05f, 1.84f);
            err = am5_drag(&r, PH_HAND_R, v3_sub(t, hand0[1]));
            ok = err < 0.005f;
            break;
        }
        case 2: { // both hands forward, one dragged and the other by the live mirror
            name = "mãos à frente (espelho ao vivo)";
            r.d.opt.mirror = true;
            vec3 t = v3(0.2f, -0.45f, 1.3f);
            err = am5_drag(&r, PH_HAND_L, v3_sub(t, hand0[0]));
            vec3 hr = am5_handle(&r, PH_HAND_R), hl = am5_handle(&r, PH_HAND_L);
            float sym = v3_len(v3_sub(hr, v3(-hl.x, hl.y, hl.z)));
            ok = err < 0.005f && sym < 0.005f;
            snprintf(extra, sizeof extra, "a outra mão a %.2f mm do espelho", sym * 1000.0f);
            break;
        }
        case 3: { // a step: the left foot forward and off the floor, the right one stays
            name = "passo";
            err = am5_drag(&r, PH_FOOT_L, v3(0, -0.35f, 0.12f));
            check_feet[0] = false;
            ok = err < 0.005f;
            break;
        }
        case 4: { // lean: the chest forward and down
            name = "inclinar o tronco";
            err = am5_drag(&r, PH_CHEST, v3(0, -0.22f, -0.06f));
            ok = err < 0.01f;
            break;
        }
        case 5: { // look to the side: the head turned 40 degrees about the vertical, in place
            name = "olhar para o lado";
            float q0[4], turn[4], want[4], got[4], inv[4], dq[4];
            vec3 p0 = am5_handle(&r, PH_HEAD);
            posedrag_handle_place(&r.a, &r.m, PH_HEAD, NULL, q0);
            quat_from_axis_angle(v3(0, 0, 1), 40.0f * AM_DEG, turn);
            quat_mul(turn, q0, want);
            posedrag_begin(&r.d, &r.a, &r.m, PH_HEAD, true);
            posedrag_update(&r.d, &r.a, &r.m, p0, want);
            posedrag_end(&r.d, &r.a, &r.m, true);
            posedrag_handle_place(&r.a, &r.m, PH_HEAD, NULL, got);
            quat_conjugate(want, inv);
            quat_mul(got, inv, dq);
            float off = 2.0f * acosf(fminf(1.0f, fabsf(dq[0]))) / AM_DEG;
            err = v3_len(v3_sub(am5_handle(&r, PH_HEAD), p0));
            ok = off < 1.0f && err < 0.005f;
            snprintf(extra, sizeof extra, "a %.2f graus do pedido", off);
            break;
        }
        case 6: { // touch the shin: the right hand down to the right leg, the body folds and the knees give
            name = "mão direita na canela";
            vec3 t = v3(-0.12f, -0.2f, 0.42f);
            err = am5_drag(&r, PH_HAND_R, v3_sub(t, hand0[1]));
            ok = err < 0.01f;
            snprintf(extra, sizeof extra, "quadril desceu %.0f mm", (1.0f - am5_handle(&r, PH_HIPS).z) * 1000.0f);
            break;
        }
        case 7: { // kick: the right foot forward and high
            name = "chute";
            err = am5_drag(&r, PH_FOOT_R, v3(0, -0.45f, 0.4f));
            check_feet[1] = false;
            ok = err < 0.01f;
            break;
        }
        case 8: { // an elbow hint: the left elbow down while the hand stays where it is
            name = "cotovelo para baixo (dica)";
            am5_drag(&r, PH_HAND_L, v3(-0.2f, -0.15f, 0)); // the arm folded first, so the elbow has room to swing
            vec3 hand = am5_handle(&r, PH_HAND_L), elbow = am5_handle(&r, PH_ELBOW_L);
            am5_drag(&r, PH_ELBOW_L, v3(0, 0, -0.15f));
            err = v3_len(v3_sub(am5_handle(&r, PH_HAND_L), hand));
            float down = elbow.z - am5_handle(&r, PH_ELBOW_L).z;
            ok = err < 0.0005f && down > 0.05f;
            snprintf(extra, sizeof extra, "cotovelo desceu %.0f mm, a mão ficou", down * 1000.0f);
            break;
        }
        default: { // sit: the hips down and back with the feet planted, then the hips pinned and a hand on the knee
            name = "sentar com a mão no joelho";
            float e1 = am5_drag(&r, PH_HIPS, v3(0, 0.3f, -0.4f));
            posedrag_set_pin(&r.d, &r.a, &r.m, PH_HIPS, true);
            vec3 knee = am5_handle(&r, PH_KNEE_L);
            err = am5_drag(&r, PH_HAND_L, v3_sub(v3(knee.x, knee.y - 0.03f, knee.z + 0.08f), am5_handle(&r, PH_HAND_L)));
            float hips_moved = v3_len(v3_sub(am5_handle(&r, PH_HIPS), r.d.pin_pos[PH_HIPS]));
            ok = e1 < 0.01f && err < 0.01f && hips_moved < 0.0005f;
            snprintf(extra, sizeof extra, "quadril a %.2f mm do alvo; preso, mexeu %.3f mm", e1 * 1000.0f, hips_moved * 1000.0f);
            break;
        }
        }
        for (int s = 0; s < 2; s++)
            if (check_feet[s]) feet = fmaxf(feet, v3_len(v3_sub(am5_handle(&r, PH_FOOT_L + s), foot0[s])));
        int out = charlimit_check(&r.a, &r.m, NULL, NULL, 0);
        float floor_gap = fminf(am5_handle(&r, PH_FOOT_L).z, am5_handle(&r, PH_FOOT_R).z) - (r.d.opt.floor_z + posedrag_ankle_height(&r.a, &r.m, 0));
        bool good = ok && feet < 0.0005f && out == 0 && floor_gap > -0.0005f;
        CHECK(good, "pose %d (%s): alça a %.2f mm do alvo, pés presos mexeram %.4f mm, %d juntas fora do limite%s%s", pose + 1, name, err * 1000.0f, feet * 1000.0f, out,
              extra[0] ? "; " : "", extra);
        printf("    pose %d (%s): alça a %.2f mm do alvo; pés presos %.4f mm; fora do limite %d; %d iterações%s%s\n", pose + 1, name, err * 1000.0f, feet * 1000.0f, out,
               r.d.result.iterations, extra[0] ? "; " : "", extra);
        done += good;
        am5_rig_free(&r);
    }
    CHECK(done == 10, "%s: as 10 poses de teste feitas pela ferramenta (%d de 10)", conv[0] ? conv : "sem nomes", done);
}

static bool am5_same_pose(const Armature* a, const PoseSnap* s) { return posesnap_changed(s, a, NULL, NULL, 0) == 0; }

static void test_am5_drag(void) {
    printf("AM5: arrasto, pinos, cancelar\n");
    static Am5Rig r;
    static PoseSnap rest, after_b;
    memset(&rest, 0, sizeof rest);
    memset(&after_b, 0, sizeof after_b);
    am5_rig(&r, "ue");
    posesnap_take(&rest, &r.a);
    CHECK(posedrag_pin_count(&r.d) == 0 && r.d.opt.feet_on_floor && r.d.opt.limits && !r.d.opt.mirror && !r.d.opt.balance,
          "a ferramenta começa sem pinos, com pés no chão e limites ligados");
    CHECK(posedrag_foot_planted(&r.d, &r.a, &r.m, 0) && posedrag_foot_planted(&r.d, &r.a, &r.m, 1), "no descanso os dois pés estão no chão");
    // a cancelled drag leaves the pose bit for bit as it was
    vec3 h0 = am5_handle(&r, PH_HAND_L);
    posedrag_begin(&r.d, &r.a, &r.m, PH_HAND_L, false);
    posedrag_update(&r.d, &r.a, &r.m, v3_add(h0, v3(-0.2f, -0.3f, -0.4f)), NULL);
    bool moved = !am5_same_pose(&r.a, &rest);
    posedrag_end(&r.d, &r.a, &r.m, false);
    CHECK(moved && am5_same_pose(&r.a, &rest), "arrasto cancelado: a pose volta bit a bit");
    // the result depends on where the handle is, not on the path: A then B gives the same as B alone
    vec3 ta = v3_add(h0, v3(0.0f, -0.3f, 0.2f)), tb = v3_add(h0, v3(-0.25f, -0.2f, -0.35f));
    posedrag_begin(&r.d, &r.a, &r.m, PH_HAND_L, false);
    posedrag_update(&r.d, &r.a, &r.m, tb, NULL);
    posedrag_end(&r.d, &r.a, &r.m, true);
    posesnap_take(&after_b, &r.a);
    posesnap_restore(&rest, &r.a);
    armature_update(&r.a);
    posedrag_begin(&r.d, &r.a, &r.m, PH_HAND_L, false);
    posedrag_update(&r.d, &r.a, &r.m, ta, NULL);
    posedrag_update(&r.d, &r.a, &r.m, tb, NULL);
    posedrag_end(&r.d, &r.a, &r.m, true);
    CHECK(am5_same_pose(&r.a, &after_b), "o resultado depende de onde a alça está, não do caminho (A e depois B = só B, bit a bit)");
    // only the bones of mapped roles changed, and their channels are plain rotations (the hips may move too)
    int changed[256];
    bool loc[256];
    int n = posesnap_changed(&rest, &r.a, changed, loc, 256), roles = 0, moved_others = 0;
    for (int i = 0; i < n && i < 256; i++) {
        int role = charmap_role_of_bone(&r.m, r.a.bones[changed[i]].name);
        roles += role != CR_NONE;
        if (loc[i] && role != CR_HIPS) moved_others++;
    }
    CHECK(n > 3 && roles == n && moved_others == 0, "o arrasto mexe só em ossos com papel (%d de %d) e só o quadril muda de lugar (%d outros)", roles, n, moved_others);
    // pins: a pinned hand stays while the other is dragged; dragging a pinned handle moves its pin
    posesnap_restore(&rest, &r.a);
    armature_update(&r.a);
    posedrag_set_pin(&r.d, &r.a, &r.m, PH_HAND_R, true);
    vec3 pinned = am5_handle(&r, PH_HAND_R);
    float q_pin[4], q_now[4];
    posedrag_handle_place(&r.a, &r.m, PH_HAND_R, NULL, q_pin);
    float e1 = am5_drag(&r, PH_HAND_L, v3(-0.3f, -0.3f, -0.5f));
    posedrag_handle_place(&r.a, &r.m, PH_HAND_R, NULL, q_now);
    float pin_err = v3_len(v3_sub(am5_handle(&r, PH_HAND_R), pinned));
    float pin_rot = 1.0f - fabsf(q_pin[0] * q_now[0] + q_pin[1] * q_now[1] + q_pin[2] * q_now[2] + q_pin[3] * q_now[3]);
    CHECK(posedrag_pin_count(&r.d) == 1 && pin_err < 0.0005f && pin_rot < 1e-6f && e1 < 0.01f, "mão presa fica (%.4f mm, orientação %.1e) enquanto a outra vai ao alvo (%.2f mm)",
          pin_err * 1000.0f, pin_rot, e1 * 1000.0f);
    float e2 = am5_drag(&r, PH_HAND_R, v3(0.1f, -0.2f, 0.1f));
    float pin_follow = v3_len(v3_sub(r.d.pin_pos[PH_HAND_R], am5_handle(&r, PH_HAND_R)));
    CHECK(e2 < 0.005f && r.d.pin[PH_HAND_R] && pin_follow < 1e-6f, "arrastar uma alça presa leva o pino junto (alça a %.2f mm do alvo)", e2 * 1000.0f);
    CHECK(posedrag_pin_feet(&r.d, &r.a, &r.m) == 2 && posedrag_pin_count(&r.d) == 3, "travar os dois pés: 3 pinos");
    posedrag_unpin_all(&r.d);
    CHECK(posedrag_pin_count(&r.d) == 0, "soltar tudo: nenhum pino");
    // feet on the floor: a foot dragged below the floor stops on it; with the option off it goes through
    posesnap_restore(&rest, &r.a);
    armature_update(&r.a);
    float ankle = r.d.opt.floor_z + posedrag_ankle_height(&r.a, &r.m, 0);
    am5_drag(&r, PH_FOOT_L, v3(0.05f, -0.2f, -0.3f));
    float z_on = am5_handle(&r, PH_FOOT_L).z;
    posesnap_restore(&rest, &r.a);
    armature_update(&r.a);
    r.d.opt.feet_on_floor = false;
    am5_drag(&r, PH_FOOT_L, v3(0.05f, -0.2f, -0.3f));
    float z_off = am5_handle(&r, PH_FOOT_L).z;
    r.d.opt.feet_on_floor = true;
    CHECK(z_on > ankle - 0.0005f && z_off < ankle - 0.1f, "pés no chão: pé puxado 30 cm para baixo para no chão (%.4f m acima); com a opção desligada desce %.3f m",
          z_on - ankle, ankle - z_off);
    // the limits hold during a drag: the hips pulled straight down 35 cm with the feet flat stop where the ankles'
    // limit lets the shins lean (a person's heels would lift); with the limits off they go all the way
    posesnap_restore(&rest, &r.a);
    armature_update(&r.a);
    float down_on = am5_drag(&r, PH_HIPS, v3(0, 0, -0.35f));
    int out_on = charlimit_check(&r.a, &r.m, NULL, NULL, 0);
    posesnap_restore(&rest, &r.a);
    armature_update(&r.a);
    r.d.opt.limits = false;
    float down_off = am5_drag(&r, PH_HIPS, v3(0, 0, -0.35f));
    int out_off = charlimit_check(&r.a, &r.m, NULL, NULL, 0);
    r.d.opt.limits = true;
    CHECK(down_on > 0.05f && out_on == 0 && down_off < 0.005f && out_off > 0,
          "limites no arrasto: quadril 35 cm reto para baixo para a %.0f mm do alvo sem junta fora; com os limites desligados chega (%.2f mm) com %d juntas fora", down_on * 1000.0f,
          down_off * 1000.0f, out_off);
    // balance: reaching far forward with the option on keeps the center of mass nearer the feet
    float com_y[2];
    for (int k = 0; k < 2; k++) {
        posesnap_restore(&rest, &r.a);
        armature_update(&r.a);
        r.d.opt.balance = k == 1;
        am5_drag(&r, PH_HAND_R, v3(0.4f, -0.75f, -0.3f));
        vec3 com;
        charmap_center_of_mass(&r.a, &r.m, &com, NULL);
        com_y[k] = com.y;
    }
    r.d.opt.balance = false;
    CHECK(com_y[1] > com_y[0] + 0.003f, "equilíbrio: alcançando à frente o centro de massa fica mais sobre os pés (y %.3f; sem a opção %.3f)", com_y[1], com_y[0]);
    // the time of a drag update (the pose put back, the tree read, solved and written): the hand swept along a curve
    posesnap_restore(&rest, &r.a);
    armature_update(&r.a);
    posedrag_set_pin(&r.d, &r.a, &r.m, PH_HAND_R, true);
    vec3 sweep0 = am5_handle(&r, PH_HAND_L);
    double total = 0.0, worst = 0.0;
    enum { SWEEP = 120 };
    posedrag_begin(&r.d, &r.a, &r.m, PH_HAND_L, false);
    for (int i = 1; i <= SWEEP; i++) {
        float t = (float)i / SWEEP;
        vec3 target = v3_add(sweep0, v3(-0.45f * t, -0.35f * sinf(3.14159265f * t), -0.6f * t));
        double t0 = tl_time_seconds();
        posedrag_update(&r.d, &r.a, &r.m, target, NULL);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        total += ms;
        if (ms > worst) worst = ms;
    }
    posedrag_end(&r.d, &r.a, &r.m, true);
    posedrag_unpin_all(&r.d);
    printf("    tempo de uma atualização do arrasto (%d ossos, %d juntas, pés plantados e uma mão presa): média %.3f ms, pior %.3f ms\n", r.a.bone_count, r.d.joints,
           total / SWEEP, worst);
    CHECK(total / SWEEP < 4.0, "uma atualização do arrasto leva menos de 4 ms (%.3f ms em média, pior %.3f)", total / SWEEP, worst);
    // a handle the map does not have
    static Am5Rig s;
    am5_rig(&s, "smpl"); // no fingers; and take the head out of the map
    charmap_set_role(&s.m, CR_HEAD, "", "", 0.0f, CSRC_NONE);
    CHECK(!posedrag_begin(&s.d, &s.a, &s.m, PH_HEAD, false) && !s.d.dragging && posedrag_fingers(&s.a, &s.m, 0, FGP_FIST, 1.0f) == 0,
          "alça sem osso no mapa não arrasta; dedos sem papel não mudam nada");
    am5_rig_free(&s);
    posesnap_free(&rest);
    posesnap_free(&after_b);
    am5_rig_free(&r);
}

static float am5_role_dir_err(const Am5Rig* r, int role_l) {
    // how far the right role's bone direction is from the left one's mirrored in X
    int bl = charmap_bone(&r->a, &r->m, role_l), br = charmap_bone(&r->a, &r->m, charrole_mirror(role_l));
    if (bl < 0 || br < 0) return 0.0f;
    vec3 dl = am_pose_dir(&r->a.bones[bl]), dr = am_pose_dir(&r->a.bones[br]);
    return v3_len(v3_sub(dr, v3(-dl.x, dl.y, dl.z)));
}

static void test_am5_helpers(void) {
    printf("AM5: espelhar a pose, reset por região, dedos\n");
    static Am5Rig r;
    static PoseSnap rest, posed, tmp;
    memset(&rest, 0, sizeof rest);
    memset(&posed, 0, sizeof posed);
    memset(&tmp, 0, sizeof tmp);
    am5_rig(&r, "ue");
    posesnap_take(&rest, &r.a);
    // pose the left side only: the hand dragged, the foot lifted
    am5_drag(&r, PH_HAND_L, v3(-0.3f, -0.25f, 0.2f));
    am5_drag(&r, PH_FOOT_L, v3(0.05f, -0.2f, 0.2f));
    posesnap_take(&posed, &r.a);
    static const int side_roles[8] = { CR_CLAVICLE_L, CR_UPPER_ARM_L, CR_FOREARM_L, CR_HAND_L, CR_THIGH_L, CR_SHIN_L, CR_FOOT_L, CR_TOE_L };
    float before = 0.0f, after = 0.0f;
    for (int i = 0; i < 8; i++) before = fmaxf(before, am5_role_dir_err(&r, side_roles[i]));
    int n = posedrag_mirror_pose(&r.a, &r.m, PMIR_LEFT_TO_RIGHT);
    for (int i = 0; i < 8; i++) after = fmaxf(after, am5_role_dir_err(&r, side_roles[i]));
    // the left side and the middle are untouched
    int changed[256], left_changed = 0;
    int nc = posesnap_changed(&posed, &r.a, changed, NULL, 256);
    for (int i = 0; i < nc && i < 256; i++) left_changed += charrole_side(charmap_role_of_bone(&r.m, r.a.bones[changed[i]].name)) != 2;
    CHECK(n > 8 && before > 0.1f && after < 1e-3f && left_changed == 0,
          "espelhar esquerda para direita: %d ossos; lados diferentes antes (%.3f) e iguais depois (%.2e); o lado esquerdo e o meio não mudam (%d)", n, before, after,
          left_changed);
    // flip: the pose of the two sides swaps; twice gives the pose back
    posesnap_restore(&posed, &r.a);
    armature_update(&r.a);
    vec3 hl = am5_handle(&r, PH_HAND_L), hr = am5_handle(&r, PH_HAND_R), fl0 = am5_handle(&r, PH_FOOT_L);
    posedrag_mirror_pose(&r.a, &r.m, PMIR_FLIP);
    vec3 fl = am5_handle(&r, PH_HAND_L), fr = am5_handle(&r, PH_HAND_R);
    float swap = fmaxf(v3_len(v3_sub(fr, v3(-hl.x, hl.y, hl.z))), v3_len(v3_sub(fl, v3(-hr.x, hr.y, hr.z))));
    posedrag_mirror_pose(&r.a, &r.m, PMIR_FLIP);
    float back = fmaxf(v3_len(v3_sub(am5_handle(&r, PH_HAND_L), hl)), v3_len(v3_sub(am5_handle(&r, PH_FOOT_L), fl0)));
    back = fmaxf(back, v3_len(v3_sub(am5_handle(&r, PH_HAND_R), hr)));
    CHECK(swap < 1e-3f && back < 1e-3f, "inverter a pose: as mãos trocam de lado (%.2e m) e duas vezes devolve a pose (%.2e m)", swap, back);
    // reset by region: the left arm back to the reference pose, the leg stays posed
    posesnap_restore(&posed, &r.a);
    armature_update(&r.a);
    vec3 foot = am5_handle(&r, PH_FOOT_L);
    int nr = posedrag_reset(&r.a, &r.m, PRG_ARM_L, PRS_REFERENCE);
    // the left arm's bones along +X again (the right arm moved with the body and is not part of the region)
    float arm = fmaxf(am_dir_err(am_pose_dir(&r.a.bones[charmap_bone(&r.a, &r.m, CR_UPPER_ARM_L)]), v3(1, 0, 0)),
                      am_dir_err(am_pose_dir(&r.a.bones[charmap_bone(&r.a, &r.m, CR_FOREARM_L)]), v3(1, 0, 0)));
    CHECK(nr >= 4 && arm < 1e-3f && v3_len(v3_sub(am5_handle(&r, PH_FOOT_L), foot)) < 1e-5f,
          "reset do braço esquerdo para a pose de referência: %d ossos, o braço em T (%.2e), a perna fica como estava", nr, arm);
    posedrag_reset(&r.a, &r.m, PRG_ALL, PRS_REST);
    CHECK(am5_same_pose(&r.a, &rest), "reset do corpo todo para o descanso: os canais voltam a zero");
    CHECK(poseregion_has_role(PRG_ARM_L, CR_FOREARM_L) && !poseregion_has_role(PRG_ARM_L, CR_FOREARM_R) && !poseregion_has_role(PRG_ARM_L, CR_INDEX1_L) &&
              poseregion_has_role(PRG_FINGERS_L, CR_INDEX1_L) && poseregion_has_role(PRG_HEAD, CR_NECK1) && !poseregion_has_role(PRG_ALL, CR_JAW) &&
              !poseregion_has_role(PRG_SPINE, CR_HIPS) && poseregion_has_role(PRG_ALL, CR_HIPS),
          "regiões: o braço não leva os dedos, o rosto fica fora, o quadril só no corpo todo");
    // fingers: a fist bends every finger joint by the preset's angle; half weight, half the angle; open hand again
    posesnap_take(&tmp, &r.a);
    int nf = posedrag_fingers(&r.a, &r.m, 1, FGP_FIST, 1.0f);
    float idx1 = am5_flex(&r, CR_INDEX1_L), idx2 = am5_flex(&r, CR_INDEX2_L), pk3 = am5_flex(&r, CR_PINKY3_L), right = am5_flex(&r, CR_INDEX1_R);
    CHECK(nf == 15 && fabsf(idx1 - 80.0f) < 0.05f && fabsf(idx2 - 95.0f) < 0.05f && fabsf(pk3 - 76.0f) < 0.05f && fabsf(right) < 0.05f,
          "punho na mão esquerda: %d ossos; indicador %.1f e %.1f graus, mínimo %.1f; a mão direita não muda (%.2f)", nf, idx1, idx2, pk3, right);
    int out = charlimit_check(&r.a, &r.m, NULL, NULL, 0);
    CHECK(out == 0, "punho: nenhuma junta fora do limite (%d)", out);
    posedrag_fingers(&r.a, &r.m, 0, FGP_FIST, 0.5f);
    CHECK(fabsf(am5_flex(&r, CR_INDEX1_L) - 40.0f) < 0.05f && fabsf(am5_flex(&r, CR_INDEX1_R) - 40.0f) < 0.05f, "meio punho nas duas mãos: indicador a %.1f e %.1f graus",
          am5_flex(&r, CR_INDEX1_L), am5_flex(&r, CR_INDEX1_R));
    posedrag_fingers(&r.a, &r.m, 0, FGP_POINT, 1.0f);
    CHECK(fabsf(am5_flex(&r, CR_INDEX1_L)) < 0.05f && am5_flex(&r, CR_MIDDLE1_L) > 80.0f, "apontar: indicador reto (%.1f) e os outros fechados (%.1f)", am5_flex(&r, CR_INDEX1_L),
          am5_flex(&r, CR_MIDDLE1_L));
    posedrag_fingers(&r.a, &r.m, 0, FGP_OPEN, 1.0f);
    float open = fmaxf(fabsf(am5_flex(&r, CR_INDEX1_L)), fabsf(am5_flex(&r, CR_THUMB2_R)));
    CHECK(open < 0.05f, "mão aberta: os dedos voltam (%.3f graus)", open);
    int names = 0;
    for (int i = 0; i < FGP_COUNT; i++) names += fingerpreset_name(i)[0] != 0;
    for (int i = 0; i < PRG_COUNT; i++) names += poseregion_name(i)[0] != 0;
    for (int i = 0; i < PH_COUNT; i++) names += posehandle_name(i)[0] != 0 && posehandle_mirror(posehandle_mirror(i)) == i;
    CHECK(names == FGP_COUNT + PRG_COUNT + PH_COUNT, "predefinições, regiões e alças têm nome; o espelho de uma alça volta a ela");
    posesnap_free(&rest);
    posesnap_free(&posed);
    posesnap_free(&tmp);
    am5_rig_free(&r);
}

static void test_am5_all(void) {
    test_am5_drag();
    test_am5_poses("ue");
    test_am5_poses("mixamo");
    test_am5_helpers();
}
