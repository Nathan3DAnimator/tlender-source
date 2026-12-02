// Tests of the plan item RG7 (núcleo): the retarget of the RGB MoCap ported (RETARGET_MODE_RGBMOCAP, retarget_rgb.c),
// measured against the RGB MoCap itself. Included by test_am3.c after test_am3_retarget.c (its rigs and clips).
//
// The reference: tests/data/retarget_rgb/rgbmocap_mixamo_pumpkinhulk.bin, written by tools/rgbmocap_retarget_ref.py
// from a take the RGB MoCap app retargeted onto a Mixamo character (its own Python, its own result files): the source
// skeleton (its FBX rest and its motion), the contacts it used, and what its retarget gave (the final "stance" and the
// rotation-only stage "before").

#define RG7_MM 1e-3f
#define RG7_J 22
#define RG7_FRAME (RG7_J * 3 + RG7_J * 4 + 2 + RG7_J * 3 + RG7_J * 4 + RG7_J * 3)

typedef struct Rg7Ref {
    int frames;
    float fps, ratio;
    int parents[RG7_J];
    vec3 src_rest[RG7_J], dst_rest[RG7_J];
    float* data; // RG7_FRAME floats per frame
} Rg7Ref;

static const float* rg7_frame(const Rg7Ref* r, int f) { return r->data + (size_t)f * RG7_FRAME; }
static vec3 rg7_src_point(const Rg7Ref* r, int f, int j) { const float* p = rg7_frame(r, f) + 3 * j; return v3(p[0], p[1], p[2]); }
static const float* rg7_src_delta(const Rg7Ref* r, int f, int j) { return rg7_frame(r, f) + RG7_J * 3 + 4 * j; }
static bool rg7_contact(const Rg7Ref* r, int f, int s) { return rg7_frame(r, f)[RG7_J * 7 + s] > 0.5f; }
static vec3 rg7_rgb_point(const Rg7Ref* r, int f, int j) { const float* p = rg7_frame(r, f) + RG7_J * 7 + 2 + 3 * j; return v3(p[0], p[1], p[2]); }
static const float* rg7_rgb_delta(const Rg7Ref* r, int f, int j) { return rg7_frame(r, f) + RG7_J * 10 + 2 + 4 * j; }
static vec3 rg7_before_point(const Rg7Ref* r, int f, int j) { const float* p = rg7_frame(r, f) + RG7_J * 14 + 2 + 3 * j; return v3(p[0], p[1], p[2]); }

static bool rg7_load(Rg7Ref* r) {
    memset(r, 0, sizeof *r);
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/retarget_rgb/rgbmocap_mixamo_pumpkinhulk.bin", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    char magic[4];
    int head[3];
    float h2[2];
    bool ok = fread(magic, 1, 4, f) == 4 && memcmp(magic, "TLRG", 4) == 0 && fread(head, 4, 3, f) == 3 && head[0] == 1 && head[2] == RG7_J &&
              fread(h2, 4, 2, f) == 2 && fread(r->parents, 4, RG7_J, f) == RG7_J;
    float rest[2][RG7_J * 3];
    ok = ok && fread(rest, 4, 2 * RG7_J * 3, f) == 2 * RG7_J * 3;
    if (ok) {
        r->frames = head[1], r->fps = h2[0], r->ratio = h2[1];
        for (int j = 0; j < RG7_J; j++) r->src_rest[j] = v3(rest[0][3 * j], rest[0][3 * j + 1], rest[0][3 * j + 2]), r->dst_rest[j] = v3(rest[1][3 * j], rest[1][3 * j + 1], rest[1][3 * j + 2]);
        r->data = malloc(sizeof(float) * RG7_FRAME * (size_t)r->frames);
        ok = r->data && fread(r->data, sizeof(float) * RG7_FRAME, (size_t)r->frames, f) == (size_t)r->frames;
    }
    fclose(f);
    if (!ok) free(r->data), r->data = NULL;
    return ok;
}

// The 22 joints as bones: the RGB MoCap's source by SMPL-X's names, the character by Mixamo's (roll: every bone rolled
// its own amount, which the retarget must not see).
static const char* const RG7_SMPLX[RG7_J] = { "pelvis", "left_hip", "right_hip", "spine1", "left_knee", "right_knee", "spine2", "left_ankle",
                                             "right_ankle", "spine3", "left_foot", "right_foot", "neck", "left_collar", "right_collar", "head",
                                             "left_shoulder", "right_shoulder", "left_elbow", "right_elbow", "left_wrist", "right_wrist" };
static const char* const RG7_MIXAMO[RG7_J] = { "mixamorig:Hips", "mixamorig:LeftUpLeg", "mixamorig:RightUpLeg", "mixamorig:Spine", "mixamorig:LeftLeg",
                                              "mixamorig:RightLeg", "mixamorig:Spine1", "mixamorig:LeftFoot", "mixamorig:RightFoot", "mixamorig:Spine2",
                                              "mixamorig:LeftToeBase", "mixamorig:RightToeBase", "mixamorig:Neck", "mixamorig:LeftShoulder",
                                              "mixamorig:RightShoulder", "mixamorig:Head", "mixamorig:LeftArm", "mixamorig:RightArm",
                                              "mixamorig:LeftForeArm", "mixamorig:RightForeArm", "mixamorig:LeftHand", "mixamorig:RightHand" };
static const int RG7_CHILD[RG7_J] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, -1, -1, 15, 16, 17, -1, 18, 19, 20, 21, -1, -1 };
// the role of each of the 22 joints
static const int RG7_ROLE[RG7_J] = { CR_HIPS,    CR_THIGH_L,    CR_THIGH_R,    CR_SPINE1,     CR_SHIN_L,   CR_SHIN_R,   CR_SPINE2,    CR_FOOT_L,
                                    CR_FOOT_R,  CR_CHEST,      CR_TOE_L,      CR_TOE_R,      CR_NECK1,    CR_CLAVICLE_L, CR_CLAVICLE_R, CR_HEAD,
                                    CR_UPPER_ARM_L, CR_UPPER_ARM_R, CR_FOREARM_L, CR_FOREARM_R, CR_HAND_L, CR_HAND_R };

typedef struct Rg7Rig {
    Armature a;
    CharMap m;
    int bone[RG7_J];
} Rg7Rig;

static bool rg7_build(Rg7Rig* r, const vec3* rest, const int* parents, const char* const* names, float roll) {
    armature_init(&r->a);
    for (int j = 0; j < RG7_J; j++) {
        vec3 h = rest[j], t;
        if (RG7_CHILD[j] >= 0) t = rest[RG7_CHILD[j]];
        else if (j == 15) t = v3_add(h, v3(0, 0, 0.2f));
        else {
            vec3 d = v3_sub(h, rest[parents[j]]);
            if (j == 10 || j == 11) d.z = 0.0f;
            t = v3_add(h, v3_scale(v3_norm(d), j >= 20 ? 0.1f : 0.06f));
        }
        r->bone[j] = armature_add_bone(&r->a, names[j], h, t);
        r->a.bones[r->bone[j]].roll = roll * (float)(j + 1);
        if (parents[j] >= 0) armature_set_bone_parent(&r->a, r->bone[j], r->bone[parents[j]], false);
    }
    armature_update(&r->a);
    CharAnalysis rep;
    charmap_analyze(&r->a, NULL, &r->m, &rep);
    charpose_update(&r->a, &r->m);
    for (int j = 0; j < RG7_J; j++)
        if (charmap_bone(&r->a, &r->m, RG7_ROLE[j]) != r->bone[j]) return false;
    return true;
}

// The source at a frame: each bone's turn from its rest (the RGB MoCap's FBX rest) at its joint's place.
static void rg7_pose_source(Rg7Rig* r, const Rg7Ref* ref, int f) {
    for (int j = 0; j < RG7_J; j++) {
        Bone* b = &r->a.bones[r->bone[j]];
        b->loc = v3(0, 0, 0), b->scale = v3(1, 1, 1);
        quat_identity(b->quat);
    }
    armature_update(&r->a);
    for (int j = 0; j < RG7_J; j++) {
        float rest[4], now[4];
        charpose_bone_rotation(&r->a.bones[r->bone[j]], true, rest);
        quat_mul(rg7_src_delta(ref, f, j), rest, now);
        quat_normalize(now);
        armature_set_pose_matrix(&r->a, r->bone[j], mat4_mul(mat4_translate(rg7_src_point(ref, f, j)), mat4_from_quat(now)));
        armature_update(&r->a);
    }
}

typedef struct Rg7Measure {
    double pos_sum, pos_rel_sum, rot_sum, group_pos[4], group_rot[4];
    int pos_n, rot_n, group_n[4];
    float pos_max, hips_max;
    float stretch;      // the largest change of a bone's length (head to the next head), meters
    float slide, slide_rgb; // the fastest a held ankle moved along the floor (ours, theirs), meters per second
    double slide_sum, slide_rgb_sum;
    int slide_n;
    float floor_min;    // the lowest a held foot's sole went under the floor (negative: under)
    double ankle_held, ankle_free; // the ankles' distance to theirs: feet held, feet free
    double hip_d[3], hip_d2[3];    // theirs minus ours, the hips: sum and sum of squares per axis
    int ankle_held_n, ankle_free_n;
    double ms;
} Rg7Measure;

static int rg7_group(int j) {
    if (j == 0 || j == 3 || j == 6 || j == 9 || j == 12 || j == 15) return 0; // trunk and head
    if (j == 1 || j == 2 || j == 4 || j == 5) return 1;                       // thighs and shins
    if (j == 7 || j == 8 || j == 10 || j == 11) return 2;                     // feet and toes
    return 3;                                                                 // clavicles and arms
}
static const char* const RG7_GROUP[4] = { "tronco", "pernas", "pés", "braços" };

// Runs the retarget over the reference and measures it against the RGB MoCap's result (stage: 0 the final, 1 the
// rotation-only "before").
// plan: the feet planned over the whole clip first (retarget_plan_feet), as the bake does.
static bool rg7_run(const Rg7Ref* ref, Rg7Rig* src, Rg7Rig* dst, const RetargetParams* p, bool given_contacts, bool plan, int stage, Rg7Measure* m) {
    memset(m, 0, sizeof *m);
    m->floor_min = 1e9f;
    Retarget* rt = retarget_new();
    static RetargetSourcePose sp;
    bool ok = rt && retarget_bind(rt, &src->a, &src->m, &dst->a, &dst->m, p);
    float rest_len[RG7_J];
    for (int j = 1; j < RG7_J; j++) rest_len[j] = v3_len(v3_sub(ref->dst_rest[j], ref->dst_rest[ref->parents[j]]));
    float dst_floor = posedrag_rest_floor(&dst->a, &dst->m);
    vec3 prev[2] = { v3(0, 0, 0), v3(0, 0, 0) }, prev_rgb[2] = { v3(0, 0, 0), v3(0, 0, 0) };
    int prev_kind[2] = { -1, -1 }, prev_kind_rgb[2] = { -1, -1 };
    float dt = 1.0f / ref->fps;
    int nf = ref->frames;
    RetargetFootSample* samples = plan ? malloc(sizeof *samples * 2 * (size_t)nf) : NULL;
    unsigned char* contact = plan ? calloc((size_t)nf * 2, 1) : NULL;
    unsigned char* planned = plan ? calloc((size_t)nf * 2, 1) : NULL;
    vec3* offset = plan ? malloc(sizeof *offset * 2 * (size_t)nf) : NULL;
    if (plan) {
        double t0 = tl_time_seconds();
        vec3 foot_prev[2] = { v3(0, 0, 0), v3(0, 0, 0) };
        for (int f = 0; ok && f < nf; f++) {
            rg7_pose_source(src, ref, f);
            retarget_source_pose(rt, &src->a, &src->m, &sp);
            ok = retarget_foot_sample(rt, &sp, &dst->a, &dst->m, &samples[2 * f]);
            for (int s = 0; s < 2; s++) {
                vec3 fp = sp.pos[s ? CR_FOOT_R : CR_FOOT_L];
                contact[2 * f + s] = given_contacts ? rg7_contact(ref, f, s) : f > 0 && retarget_detect_contact(rt, s, fp, foot_prev[s], dt);
                foot_prev[s] = fp;
            }
        }
        retarget_plan_feet(samples, contact, NULL, nf, ref->fps, planned, offset);
        retarget_reset(rt);
        m->ms += (tl_time_seconds() - t0) * 1000.0;
    }
    for (int f = 0; ok && f < ref->frames; f++) {
        rg7_pose_source(src, ref, f);
        double t0 = tl_time_seconds();
        retarget_source_pose(rt, &src->a, &src->m, &sp);
        if (given_contacts) sp.has_contact = true, sp.contact[0] = rg7_contact(ref, f, 0), sp.contact[1] = rg7_contact(ref, f, 1);
        if (plan) {
            sp.has_contact = true, sp.has_plan = true;
            for (int s = 0; s < 2; s++) sp.contact[s] = contact[2 * f + s], sp.planned[s] = planned[2 * f + s], sp.plan_offset[s] = offset[2 * f + s];
        }
        RetargetResult res;
        ok = retarget_apply(rt, &sp, &dst->a, &dst->m, f ? dt : 0.0f, &res);
        m->ms += (tl_time_seconds() - t0) * 1000.0;
        vec3 p_now[RG7_J];
        for (int j = 0; j < RG7_J; j++) p_now[j] = bone_pose_head(&dst->a.bones[dst->bone[j]]);
        for (int j = 0; j < RG7_J; j++) {
            vec3 want = stage ? rg7_before_point(ref, f, j) : rg7_rgb_point(ref, f, j);
            vec3 want0 = stage ? rg7_before_point(ref, f, 0) : rg7_rgb_point(ref, f, 0);
            float e = v3_len(v3_sub(p_now[j], want));
            m->pos_sum += e, m->pos_n++;
            m->pos_rel_sum += v3_len(v3_sub(v3_sub(p_now[j], p_now[0]), v3_sub(want, want0)));
            m->pos_max = fmaxf(m->pos_max, e);
            if (j == 0) {
                m->hips_max = fmaxf(m->hips_max, e);
                float dd[3] = { want.x - p_now[0].x, want.y - p_now[0].y, want.z - p_now[0].z };
                for (int k = 0; k < 3; k++) m->hip_d[k] += dd[k], m->hip_d2[k] += dd[k] * dd[k];
            }
            int g = rg7_group(j);
            m->group_pos[g] += e, m->group_n[g]++;
            if (j > 0) m->stretch = fmaxf(m->stretch, fabsf(v3_len(v3_sub(p_now[j], p_now[ref->parents[j]])) - rest_len[j]));
            if (!stage) {
                float now[4], rest[4], d[4];
                charpose_bone_rotation(&dst->a.bones[dst->bone[j]], false, now);
                charpose_bone_rotation(&dst->a.bones[dst->bone[j]], true, rest);
                float inv[4];
                quat_conjugate(rest, inv);
                quat_mul(now, inv, d);
                float a = am11_angle(d, rg7_rgb_delta(ref, f, j));
                m->rot_sum += a, m->rot_n++, m->group_rot[g] += a;
            }
        }
        for (int s = 0; s < 2; s++) {
            // the point the foot stands on: its heel (the ankle) or, with the heel up, its toe
            int ja = s ? 8 : 7, jt = s ? 11 : 10;
            float stand_a = dst_floor + posedrag_ankle_height(&dst->a, &dst->m, s), stand_t = ref->dst_rest[jt].z;
            vec3 ra = rg7_rgb_point(ref, f, ja), rtoe = rg7_rgb_point(ref, f, jt);
            int kind = p_now[ja].z - stand_a <= p_now[jt].z - stand_t ? ja : jt, kind_rgb = ra.z - stand_a <= rtoe.z - stand_t ? ja : jt;
            vec3 a = p_now[kind], b = kind_rgb == ja ? ra : rtoe;
            bool same = f > 0 && kind == prev_kind[s] && kind_rgb == prev_kind_rgb[s];
            prev_kind[s] = kind, prev_kind_rgb[s] = kind_rgb;
            if (same && rg7_contact(ref, f, s) && rg7_contact(ref, f - 1, s)) {
                float v = sqrtf((a.x - prev[s].x) * (a.x - prev[s].x) + (a.y - prev[s].y) * (a.y - prev[s].y)) / dt;
                float vr = sqrtf((b.x - prev_rgb[s].x) * (b.x - prev_rgb[s].x) + (b.y - prev_rgb[s].y) * (b.y - prev_rgb[s].y)) / dt;
                if (getenv("RG7_DEBUG") && v > 0.15f)
                    printf("      [quadro %d pé %d] %.1f cm/s (RGB %.1f), erro do pé %.2f mm, quadril deslocado %.1f %.1f %.1f mm, pernas por IK %d\n", f, s, (double)(v * 100.0f),
                           (double)(vr * 100.0f), (double)(res.foot_error[s] / RG7_MM), (double)(res.hip_shift.x / RG7_MM), (double)(res.hip_shift.y / RG7_MM),
                           (double)(res.hip_shift.z / RG7_MM), res.ik_legs);
                m->slide = fmaxf(m->slide, v), m->slide_rgb = fmaxf(m->slide_rgb, vr);
                m->slide_sum += v, m->slide_rgb_sum += vr, m->slide_n++;
                float sole = fminf(p_now[ja].z - stand_a, p_now[jt].z - stand_t);
                m->floor_min = fminf(m->floor_min, sole);
            }
            prev[s] = a, prev_rgb[s] = b;
            float ea = v3_len(v3_sub(p_now[ja], ra));
            if (rg7_contact(ref, f, s)) m->ankle_held += ea, m->ankle_held_n++;
            else m->ankle_free += ea, m->ankle_free_n++;
        }
    }
    retarget_free(rt);
    free(samples), free(contact), free(planned), free(offset);
    return ok;
}

static void rg7_print(const char* label, const Rg7Measure* m, const Rg7Ref* ref, bool rot) {
    if (getenv("RG7_DEBUG")) {
        int n = ref->frames;
        printf("      [quadril: o dele menos o nosso, média e desvio por eixo: x %.1f/%.1f, y %.1f/%.1f, z %.1f/%.1f mm]",
               m->hip_d[0] / n / RG7_MM, sqrt(fmax(m->hip_d2[0] / n - (m->hip_d[0] / n) * (m->hip_d[0] / n), 0)) / RG7_MM,
               m->hip_d[1] / n / RG7_MM, sqrt(fmax(m->hip_d2[1] / n - (m->hip_d[1] / n) * (m->hip_d[1] / n), 0)) / RG7_MM,
               m->hip_d[2] / n / RG7_MM, sqrt(fmax(m->hip_d2[2] / n - (m->hip_d[2] / n) * (m->hip_d[2] / n), 0)) / RG7_MM);
        puts("");
    }
    printf("    %s: juntas a %.1f mm em média (pior %.1f mm, quadril pior %.1f mm), %.1f mm com o quadril no lugar; ", label, m->pos_sum / m->pos_n / RG7_MM,
           (double)(m->pos_max / RG7_MM), (double)(m->hips_max / RG7_MM), m->pos_rel_sum / m->pos_n / RG7_MM);
    for (int g = 0; g < 4; g++) printf("%s %.1f mm%s", RG7_GROUP[g], m->group_pos[g] / m->group_n[g] / RG7_MM, g < 3 ? ", " : "");
    if (rot) {
        printf("; rotação %.2f graus em média (", m->rot_sum / m->rot_n / AM_DEG);
        for (int g = 0; g < 4; g++) printf("%s %.2f%s", RG7_GROUP[g], m->group_rot[g] / m->group_n[g] / AM_DEG, g < 3 ? ", " : ")");
    }
    printf("\n      apoio do pé segurado desliza %.2f cm/s em média (pior %.2f; o RGB MoCap: %.2f, pior %.2f), sola no máximo %.2f mm abaixo do chão, ossos esticados no "
           "máximo %.4f mm, %.3f ms por quadro; tornozelos a %.1f mm dos dele com o pé no chão, %.1f mm com o pé solto\n",
           m->slide_n ? m->slide_sum / m->slide_n * 100.0 : 0.0, (double)(m->slide * 100.0f), m->slide_n ? m->slide_rgb_sum / m->slide_n * 100.0 : 0.0,
           (double)(m->slide_rgb * 100.0f), (double)(-fminf(m->floor_min, 0.0f) / RG7_MM), (double)(m->stretch / RG7_MM), m->ms / ref->frames,
           m->ankle_held_n ? m->ankle_held / m->ankle_held_n / RG7_MM : 0.0, m->ankle_free_n ? m->ankle_free / m->ankle_free_n / RG7_MM : 0.0);
}

static void test_rg7_reference(void) {
    printf("RG7: retarget contra o do próprio RGB MoCap (personagem Mixamo, 300 quadros de um take dele)\n");
    static Rg7Ref ref;
    static Rg7Rig src, dst;
    bool ok = rg7_load(&ref);
    CHECK(ok && ref.frames > 100, "referência do RGB MoCap lida: %d quadros a %.0f fps, razão das pernas dele %.4f", ref.frames, (double)ref.fps, (double)ref.ratio);
    if (!ok) return;
    bool built_src = rg7_build(&src, ref.src_rest, ref.parents, RG7_SMPLX, 0.0f);
    bool built_dst = rg7_build(&dst, ref.dst_rest, ref.parents, RG7_MIXAMO, 0.37f);
    CHECK(built_src && built_dst, "a fonte (nomes SMPL-X) e o personagem (nomes Mixamo, ossos rolados) mapeados sozinhos nos 22 papéis");
    if (!built_src || !built_dst) {
        free(ref.data);
        return;
    }
    RetargetParams p;
    Rg7Measure fk, rgb, rgb_det, rgb_live, roles, roles_fk;
    // the rotations alone against its rotation-only stage: the port of baseline + characterize + desired + the soles
    retarget_params_default(&p);
    p.mode = RETARGET_MODE_RGBMOCAP, p.ik_feet = false, p.hands = RTH_FK, p.foot_contact = false, p.source_rest_neutral = true;
    ok = rg7_run(&ref, &src, &dst, &p, false, false, 1, &fk);
    Retarget* probe = retarget_new();
    retarget_bind(probe, &src.a, &src.m, &dst.a, &dst.m, &p);
    float ratio = retarget_scale(probe);
    retarget_free(probe);
    // the whole retarget, contacts given (the ones the RGB MoCap used) and detected
    retarget_params_default(&p);
    p.mode = RETARGET_MODE_RGBMOCAP, p.hands = RTH_FK, p.source_rest_neutral = true; // the source is an RGB MoCap FBX
    ok = ok && rg7_run(&ref, &src, &dst, &p, true, true, 0, &rgb);
    ok = ok && rg7_run(&ref, &src, &dst, &p, false, true, 0, &rgb_det);
    ok = ok && rg7_run(&ref, &src, &dst, &p, true, false, 0, &rgb_live);
    // the Tlender's retarget before (AM11), on the same character and the same source
    retarget_params_default(&p);
    p.mode = RETARGET_MODE_ROLES, p.hands = RTH_REACH;
    ok = ok && rg7_run(&ref, &src, &dst, &p, true, false, 0, &roles);
    p.ik_feet = false, p.hands = RTH_FK, p.foot_contact = false;
    ok = ok && rg7_run(&ref, &src, &dst, &p, false, false, 1, &roles_fk);
    printf("    razão das pernas: %.4f aqui, %.4f no RGB MoCap\n", (double)ratio, (double)ref.ratio);
    rg7_print("só rotações, modo RGB MoCap, contra a etapa só de rotações dele", &fk, &ref, false);
    rg7_print("só rotações, modo Papéis (AM11), contra a mesma etapa", &roles_fk, &ref, false);
    rg7_print("modo RGB MoCap, clipe inteiro (como o bake), contatos dele", &rgb, &ref, true);
    rg7_print("modo RGB MoCap, clipe inteiro, contatos detectados", &rgb_det, &ref, true);
    rg7_print("modo RGB MoCap, quadro a quadro (ao vivo), contatos dele", &rgb_live, &ref, true);
    rg7_print("modo Papéis (AM11), contatos dele", &roles, &ref, true);
    double e_fk = fk.pos_sum / fk.pos_n, e_rgb = rgb.pos_sum / rgb.pos_n, e_roles = roles.pos_sum / roles.pos_n;
    CHECK(ok && fabsf(ratio - ref.ratio) < 2e-3f, "a raiz escala pela razão das pernas como a dele (%.4f contra %.4f)", (double)ratio, (double)ref.ratio);
    CHECK(ok && e_fk < 6.0 * RG7_MM && fk.hips_max < 1.0f * RG7_MM,
          "só as rotações: juntas a %.2f mm em média da etapa só de rotações do RGB MoCap (limite 6 mm), quadril a %.3f mm (limite 1 mm)", e_fk / RG7_MM,
          (double)(fk.hips_max / RG7_MM));
    CHECK(ok && e_rgb < 25.0 * RG7_MM && e_rgb < e_roles,
          "o retarget inteiro: juntas a %.1f mm em média do resultado do RGB MoCap (limite 25 mm), melhor que o modo Papéis (%.1f mm)", e_rgb / RG7_MM,
          e_roles / RG7_MM);
    CHECK(ok && rgb.stretch < 0.05f * RG7_MM && rgb_det.stretch < 0.05f * RG7_MM, "nenhum osso esticado (no máximo %.4f mm)", (double)(fmaxf(rgb.stretch, rgb_det.stretch) / RG7_MM));
    CHECK(ok && rgb.slide_n > 0 && rgb.slide_sum / rgb.slide_n < 0.5 && rgb.floor_min > -0.5f * RG7_MM,
          "pés presos nos contatos: deslizam %.3f cm/s em média (limite 0,5; o RGB MoCap %.3f), sola a no máximo %.3f mm abaixo do chão",
          rgb.slide_n ? rgb.slide_sum / rgb.slide_n * 100.0 : 0.0, rgb.slide_n ? rgb.slide_rgb_sum / rgb.slide_n * 100.0 : 0.0,
          (double)(-fminf(rgb.floor_min, 0.0f) / RG7_MM));
    armature_free(&src.a);
    armature_free(&dst.a);
    free(ref.data);
}

// --- A x T, other leg lengths, the feet held, no bone stretched (the rigs and clips of AM11) --------------------------------------

static void test_rg7_pose_t_a(void) {
    printf("RG7: pose T para pose A, outros nomes e rolagens, mesmo corpo\n");
    static Am11Rig src, dst;
    static RetargetSourcePose sp;
    Retarget* rt = retarget_new();
    RetargetParams p;
    retarget_params_default(&p);
    p.mode = RETARGET_MODE_RGBMOCAP, p.hands = RTH_FK, p.foot_contact = false;
    struct {
        int src_conv, dst_conv;
        float arm_down, scale, roll;
        const char* label;
    } cases[] = {
        { 1, 3, 45.0f, 1.37f, 0.7f, "Mixamo em pose T para VRoid em pose A, 1,37 vez o tamanho, ossos rolados 40 graus" },
        { 3, 1, 0.0f, 0.62f, -1.3f, "VRoid para Mixamo, 0,62 vez, ossos rolados -74 graus" },
    };
    for (int c = 0; c < 2; c++) {
        am11_build(&src, &AM_CONVS[cases[c].src_conv], c == 1 ? 45.0f : 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
        am11_build(&dst, &AM_CONVS[cases[c].dst_conv], cases[c].arm_down, 1.0f, 1.0f, 1.0f, cases[c].scale, cases[c].roll);
        bool ok = retarget_bind(rt, &src.a, &src.m, &dst.a, &dst.m, &p);
        float worst = 0.0f, worst_rot = 0.0f;
        for (int f = 0; ok && f < 24; f++) {
            am11_clip(&src.a, &src.m, (float)f / 24.0f, 1.0f, 0.6f);
            retarget_source_pose(rt, &src.a, &src.m, &sp);
            ok = retarget_apply(rt, &sp, &dst.a, &dst.m, 1.0f / 24.0f, NULL);
            worst = fmaxf(worst, retarget_position_error(rt, &sp, &dst.a, &dst.m, NULL, NULL));
            worst_rot = fmaxf(worst_rot, retarget_rotation_error(rt, &sp, &dst.a, &dst.m, false, NULL));
        }
        float height = 1.7f * cases[c].scale;
        CHECK(ok && fabsf(retarget_scale(rt) - cases[c].scale) < 1e-3f && worst < 1.0f * RG7_MM * height && worst_rot < 0.05f * AM_DEG,
              "%s: escala pelas pernas %.3f, juntas a no máximo %.4f mm da fonte escalada (limite 1 mm por metro), rotações a %.4f graus", cases[c].label,
              (double)retarget_scale(rt), (double)(worst / RG7_MM), (double)(worst_rot / AM_DEG));
        am11_free(&src);
        am11_free(&dst);
    }
    retarget_free(rt);
}

// The lengths of the target's bones (head to the head of the role below it) against their rest.
static float rg7_stretch(const Am11Rig* r) {
    float worst = 0.0f;
    for (int role = CR_HIPS + 1; role < CR_COUNT; role++) {
        int b = charmap_bone(&r->a, &r->m, role), pr = charmap_parent_role(&r->m, role);
        int pb = pr != CR_NONE ? charmap_bone(&r->a, &r->m, pr) : -1;
        if (b < 0 || pb < 0) continue;
        float rest = v3_len(v3_sub(r->a.bones[b].head, r->a.bones[pb].head));
        float now = v3_len(v3_sub(bone_pose_head(&r->a.bones[b]), bone_pose_head(&r->a.bones[pb])));
        worst = fmaxf(worst, fabsf(now - rest));
    }
    return worst;
}

static void test_rg7_legs(void) {
    printf("RG7: pernas de outro tamanho, pés presos nos contatos, sem esticar ossos\n");
    static Am11Rig src, dst;
    static RetargetSourcePose sp;
    Retarget* rt = retarget_new();
    RetargetParams p;
    const float fps = 30.0f;
    struct {
        float leg, trunk, scale;
        const char* label;
    } cases[] = {
        { 1.25f, 0.9f, 1.0f, "pernas 25% mais longas, tronco 10% mais curto" },
        { 0.7f, 1.2f, 1.3f, "pernas 30% mais curtas, tronco 20% mais longo, 1,3 vez o tamanho" },
    };
    for (int c = 0; c < 2; c++) {
        am11_build(&src, &AM_CONVS[1], 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
        am11_build(&dst, &AM_CONVS[2], 0.0f, cases[c].leg, 1.0f, cases[c].trunk, cases[c].scale, 0.4f);
        // the scale: the legs' ratio
        retarget_params_default(&p);
        p.mode = RETARGET_MODE_RGBMOCAP, p.hands = RTH_FK;
        bool ok = retarget_bind(rt, &src.a, &src.m, &dst.a, &dst.m, &p);
        float want = cases[c].leg * cases[c].scale;
        CHECK(ok && fabsf(retarget_scale(rt) - want) < 2e-3f, "%s: a raiz escala pela razão das pernas (%.4f, esperado %.4f)", cases[c].label,
              (double)retarget_scale(rt), (double)want);
        // the left foot stands while the body sways (the source's foot slides a little), then steps: contacts given and detected
        int fb = charmap_bone(&dst.a, &dst.m, CR_FOOT_L);
        for (int given = 0; given < 2; given++) {
            retarget_reset(rt);
            float slide = 0.0f, stretch = 0.0f, lowest = 1e9f, free_rot = 0.0f;
            int held = 0, held_after = 0;
            vec3 prev = v3(0, 0, 0);
            float floor = posedrag_rest_floor(&dst.a, &dst.m), ankle = posedrag_ankle_height(&dst.a, &dst.m, 0);
            for (int f = 0; ok && f <= 46; f++) {
                am11_stand_clip(&src.a, &src.m, f);
                retarget_source_pose(rt, &src.a, &src.m, &sp);
                if (given) sp.has_contact = true, sp.contact[0] = f < 30, sp.contact[1] = true;
                RetargetResult res;
                ok = retarget_apply(rt, &sp, &dst.a, &dst.m, 1.0f / fps, &res);
                vec3 now = bone_pose_head(&dst.a.bones[fb]);
                if (f >= 2 && f < 30) {
                    slide = fmaxf(slide, sqrtf((now.x - prev.x) * (now.x - prev.x) + (now.y - prev.y) * (now.y - prev.y)) * fps);
                    held += res.contact[0];
                    lowest = fminf(lowest, now.z - floor - ankle);
                }
                if (f >= 34) held_after += res.contact[0];
                if (f >= 40) { // lifted and the hold faded: the leg turns as the source's
                    free_rot = fmaxf(free_rot, retarget_role_rotation_error(rt, &sp, &dst.a, &dst.m, CR_THIGH_L));
                    free_rot = fmaxf(free_rot, retarget_role_rotation_error(rt, &sp, &dst.a, &dst.m, CR_SHIN_L));
                }
                stretch = fmaxf(stretch, rg7_stretch(&dst));
                prev = now;
            }
            CHECK(ok && held == 28 && slide < 0.01f && held_after == 0 && fabsf(lowest) < 0.5f * RG7_MM,
                  "%s, contatos %s: pé segurado em %d de 28 quadros, desliza %.4f cm/s (limite 0,01), tornozelo a %.3f mm da altura de pé no chão, solto ao dar o passo",
                  cases[c].label, given ? "dados" : "detectados", held, (double)(slide * 100.0f), (double)(lowest / RG7_MM));
            CHECK(ok && stretch < 0.01f * RG7_MM && free_rot < 0.05f * AM_DEG,
                  "%s, contatos %s: ossos com o comprimento do repouso (no máximo %.5f mm), perna solta com a rotação da fonte (%.4f graus)", cases[c].label,
                  given ? "dados" : "detectados", (double)(stretch / RG7_MM), (double)(free_rot / AM_DEG));
        }
        am11_free(&src);
        am11_free(&dst);
    }
    retarget_free(rt);
}

// The human meta-rig onto the rig generated from it (a control rig): at rest, nothing moves.
static void test_rg7_metarig_rest(void) {
    printf("RG7: meta-rig humano para o rig gerado dele, em repouso\n");
    static Scene s;
    AutoRigReport ar;
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    Armature* ra = rig >= 0 ? object_armature(&s, &s.objects[rig]) : NULL;
    Armature* ma = meta >= 0 ? object_armature(&s, &s.objects[meta]) : NULL;
    CharMap* rm = ra ? armature_charmap_ensure(ra) : NULL;
    CharMap* mm = ma ? armature_charmap_ensure(ma) : NULL;
    CharAnalysis rep;
    bool ok = rm && mm && charmap_analyze(ra, NULL, rm, &rep) && charmap_analyze(ma, NULL, mm, &rep);
    if (ok) charpose_update(ra, rm), charpose_update(ma, mm);
    scene_update_world(&s);
    float worst = 0.0f;
    int worst_role = CR_NONE;
    for (int mode = 0; ok && mode < 2; mode++) {
        RetargetParams p;
        if (mode) retarget_params_default(&p);
        else retarget_params_roles(&p);
        Retarget* rt = retarget_new();
        ok = rt && retarget_bake_bind(&s, meta, rig, &p, rt);
        anim_evaluate_scene(&s, 1.0f);
        scene_update_world(&s);
        ra = object_armature(&s, &s.objects[rig]);
        ma = object_armature(&s, &s.objects[meta]);
        // from the rest pose each time (the last mode's pose is on the rig's channels)
        for (int b = 0; b < ra->bone_count; b++) ra->bones[b].loc = v3(0, 0, 0), quat_identity(ra->bones[b].quat), ra->bones[b].scale = v3(1, 1, 1);
        scene_update_world(&s);
        armature_update(ra);
        vec3 before[CR_COUNT];
        for (int r = CR_HIPS; r < CR_COUNT; r++) {
            int b = charmap_bone(ra, rm, r);
            before[r] = b >= 0 ? bone_pose_head(&ra->bones[b]) : v3(0, 0, 0);
        }
        PoseDragHooks h;
        PoseRig prig;
        poserig_init(&prig, &s, rig);
        h = poserig_hooks(&prig);
        retarget_set_hooks(rt, &h);
        poserig_begin(&prig);
        RetargetResult rres;
        memset(&rres, 0, sizeof rres);
        ok = ok && retarget_pose(rt, ma, mm, ra, rm, 0.0f, &rres);
        if (getenv("RG7_DEBUG"))
            printf("      pernas por IK %d, quadril deslocado %.3f %.3f %.3f mm, escala %.4f\n", rres.ik_legs, (double)(rres.hip_shift.x / RG7_MM),
                   (double)(rres.hip_shift.y / RG7_MM), (double)(rres.hip_shift.z / RG7_MM), (double)retarget_scale(rt));
        float w = 0.0f;
        int wr = CR_NONE;
        for (int r = CR_HIPS; r < CR_COUNT; r++) {
            int b = charmap_bone(ra, rm, r);
            if (b < 0 || charrole_is_twist(r)) continue;
            float e = v3_len(v3_sub(bone_pose_head(&ra->bones[b]), before[r]));
            if (e > w) w = e, wr = r;
            if (getenv("RG7_DEBUG") && e > 0.2f * RG7_MM) printf("      %s andou %.3f mm\n", charrole_code(r), (double)(e / RG7_MM));
        }
        printf("    %s: a junta que mais se mexeu andou %.3f mm (%s)\n", mode ? "modo RGB MoCap" : "modo Papéis", (double)(w / RG7_MM), charrole_code(wr));
        if (mode > 0) worst = w, worst_role = wr;

        retarget_free(rt);
    }
    CHECK(ok && worst < 2.0f * RG7_MM, "em repouso, pela conta do RGB MoCap, o rig fica parado (a junta que mais andou: %.3f mm, %s; o pivô do quadril dele mexe o corpo quando os ossos de quadril apontam diferente)", (double)(worst / RG7_MM),
          charrole_code(worst_role));
    scene_clear(&s);
}

static void test_rg7_all(void) {
    test_rg7_metarig_rest();
    test_rg7_pose_t_a();
    test_rg7_legs();
    test_rg7_reference();
}
