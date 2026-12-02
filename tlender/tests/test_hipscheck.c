// hips-check <file.tlend> [source] [target] [refazer]: the flicks of the pelvis in a retargeted take. Per frame, the
// hips' position and turn on the source (the mocap skeleton) and on the target (the character); a flick is a frame whose
// second difference (the jerk of a frame that goes and comes back) is far over the take's usual one. Prints the worst
// frames of each side and how many flicks over 4x the median each has. With "refazer" the retarget is baked first.
#include "mocap_engine_scene.h"

// despike-test: mocap_rig_motion_despike on a made-up take: the root walks and turns smoothly, a fast real turn (90
// degrees in 3 frames) and a crouch stay as they are; a 1-frame flick of 12 cm and a 2-frame flick of 25 degrees go; the
// child keeps its place relative to the root on the corrected frames.
static void dt_set(MocapRigMotion* m, int f, int b, float yaw, vec3 pos) {
    float* M = m->world + ((size_t)f * (size_t)m->bones + (size_t)b) * 16;
    float c = cosf(yaw), s = sinf(yaw);
    float R[16] = { c, -s, 0, pos.x, s, c, 0, pos.y, 0, 0, 1, pos.z, 0, 0, 0, 1 };
    memcpy(M, R, sizeof R);
}

// despike-test <project folder> [kind]: the flicks a real result of the mocap engine has (mocap_rig_motion_load fixes them)
static int despike_project(const char* project, const char* kind) {
    MocapRigMotion m;
    char err[512] = "";
    if (!mocap_rig_motion_load(project, kind, &m, err, sizeof err)) {
        printf("não abriu: %s\n", err);
        return 1;
    }
    // load fixed them already: count again on what it left (0 when none is left), and say how many frames
    printf("%s: %d quadros, %d ossos; quadros corrigidos ao abrir: %d; sobraram depois: %d\n", kind, m.frames, m.bones, mocap_rig_motion_last_despiked(), mocap_rig_motion_despike(&m));
    mocap_rig_motion_free(&m);
    return 0;
}

static int despike_test(void) {
    static MocapRigMotion m;
    memset(&m, 0, sizeof m);
    m.bones = 2, m.frames = 120, m.fps = 30.0f;
    m.parents[0] = -1, m.parents[1] = 0;
    m.world = calloc((size_t)m.frames * 2 * 16, sizeof(float));
    float yaw[120];
    vec3 pos[120];
    for (int f = 0; f < 120; f++) {
        yaw[f] = 0.01f * f + (f >= 70 && f < 73 ? TL_DEG2RAD(30.0f) * (f - 69) : f >= 73 ? TL_DEG2RAD(90.0f) : 0.0f); // the fast real turn
        pos[f] = v3(0.01f * f, 0.0f, 1.0f - (f >= 90 && f < 100 ? 0.04f * (f - 90) : f >= 100 ? 0.4f : 0.0f));            // a crouch
    }
    for (int f = 0; f < 120; f++) {
        float y = yaw[f];
        vec3 p = pos[f];
        if (f == 30) p.z -= 0.12f;                               // a flick down
        if (f == 50 || f == 51) y += TL_DEG2RAD(25.0f);           // a flick to the side
        dt_set(&m, f, 0, y, p);
        dt_set(&m, f, 1, y, v3_add(p, v3(cosf(y) * 0.2f, sinf(y) * 0.2f, 0.3f))); // the child, rigid with the root
    }
    int fixed = mocap_rig_motion_despike(&m);
    float worst_spike = 0.0f, worst_keep = 0.0f, worst_child = 0.0f;
    for (int f = 0; f < 120; f++) {
        const float* M = m.world + (size_t)f * 2 * 16;
        float y = atan2f(M[4], M[0]);
        vec3 p = v3(M[3], M[7], M[11]);
        float e = fabsf(y - yaw[f]) + v3_len(v3_sub(p, pos[f]));
        if (f == 30 || f == 50 || f == 51) worst_spike = fmaxf(worst_spike, e);
        else worst_keep = fmaxf(worst_keep, e);
        const float* C = M + 16;
        vec3 want = v3_add(p, v3(cosf(y) * 0.2f, sinf(y) * 0.2f, 0.3f));
        worst_child = fmaxf(worst_child, v3_len(v3_sub(v3(C[3], C[7], C[11]), want)));
    }
    int bad = 0;
    printf("despike: %d quadros corrigidos (esperado 3); erro nos trancos %.4f, no resto %.4f, filho %.4f\n", fixed, worst_spike, worst_keep, worst_child);
    if (fixed != 3) bad++;
    if (worst_spike > 0.02f) bad++;   // the flicks back on the smooth path (within 2 cm + ~1 degree of the interpolation)
    if (worst_keep > 1e-4f) bad++;    // the real turn and the crouch untouched
    if (worst_child > 1e-3f) bad++;   // the child moved with the root
    free(m.world);
    printf("%d verificações, %d falha(s)\n", 4, bad);
    return bad ? 1 : 0;
}

static float hc_angle(const float a[4], const float b[4]) {
    float d = fabsf(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
    return TL_RAD2DEG(2.0f * acosf(d > 1.0f ? 1.0f : d));
}

static int hc_cmp(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

static int hips_check(const char* path, const char* src_name, const char* dst_name, bool rebake) {
    static Scene s;
    char err[256] = "";
    if (!scene_load_file(&s, NULL, path, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    posemotion_set_enabled(true);
    int src = -1, dst = -1;
    for (int i = 0; i < s.object_count; i++) {
        if (s.objects[i].type != OBJ_ARMATURE) continue;
        int how;
        if (!rtjob_map_armature(&s, i, &how)) continue;
        const char* n = s.objects[i].name;
        if (src_name ? strcmp(n, src_name) == 0 : (src < 0 && strstr(n, "Mocap") != NULL)) src = i;
        else if (dst_name ? strcmp(n, dst_name) == 0 : dst < 0) dst = i;
    }
    if (src < 0 || dst < 0) {
        printf("não achei as duas armatures\n");
        return 1;
    }
    if (rebake) {
        RetargetJob j;
        rtjob_init(&j);
        if (!rtjob_set_source(&j, &s, src) || !rtjob_set_target(&j, &s, dst)) return 1;
        for (int l = 1; l < s.layer_count; l++) s.layers[l].mute = true;
        RetargetReport rep;
        memset(&rep, 0, sizeof rep);
        int la = -1, ac = -1;
        rtjob_bake(&j, &s, NULL, 0, 0, &rep, &la, &ac);
        printf("retarget refeito\n");
    }
    Armature* arm[2] = { object_armature(&s, &s.objects[src]), object_armature(&s, &s.objects[dst]) };
    int ob[2] = { src, dst }, hb[2];
    for (int k = 0; k < 2; k++) hb[k] = charmap_bone(arm[k], arm[k]->charmap, CR_HIPS);
    if (hb[0] < 0 || hb[1] < 0) return 1;
    int f0 = s.frame_start, nf = s.frame_end - s.frame_start + 1;
    vec3* pos = malloc(sizeof *pos * 2 * (size_t)nf);
    float (*rot)[4] = malloc(sizeof *rot * 2 * (size_t)nf);
    for (int i = 0; i < nf; i++) {
        anim_evaluate_scene(&s, (float)(f0 + i));
        s.frame_current = f0 + i;
        scene_update_world(&s);
        for (int k = 0; k < 2; k++) {
            mat4 w = mat4_mul(object_matrix(&s.objects[ob[k]]), arm[k]->bones[hb[k]].pose);
            pos[2 * i + k] = v3(w.m[12], w.m[13], w.m[14]);
            mat4 r = w;
            r.m[12] = r.m[13] = r.m[14] = 0.0f;
            for (int c = 0; c < 3; c++) { // without the scale (a rig under a scaled object): quat_from_mat4 wants it orthonormal
                vec3 col = v3(r.m[4 * c], r.m[4 * c + 1], r.m[4 * c + 2]);
                float l = v3_len(col);
                if (l > 1e-9f) r.m[4 * c] /= l, r.m[4 * c + 1] /= l, r.m[4 * c + 2] /= l;
            }
            quat_from_mat4(r, rot[2 * i + k]);
        }
    }
    const char* dump = getenv("TLENDER_HIPS_DUMP"); // "first,last": the hips' turn of both sides and the target's keyed bones
    int d0 = 0, d1 = -1;
    if (dump && sscanf(dump, "%d,%d", &d0, &d1) == 2) {
        for (int f = d0; f <= d1; f++) {
            int i = f - f0;
            if (i < 0 || i >= nf) continue;
            printf("  quadro %d: origem q %.3f %.3f %.3f %.3f  destino q %.3f %.3f %.3f %.3f  pos z %.3f\n", f, rot[2 * i][0], rot[2 * i][1],
                   rot[2 * i][2], rot[2 * i][3], rot[2 * i + 1][0], rot[2 * i + 1][1], rot[2 * i + 1][2], rot[2 * i + 1][3], pos[2 * i + 1].z);
        }
        // the target's bones above the hips (the chain from the root down to them) and their channels at those frames
        Armature* ad = arm[1];
        for (int f = d0; f <= d1; f++) {
            anim_evaluate_scene(&s, (float)f);
            scene_update_world(&s);
            printf("  quadro %d:", f);
            for (int b = hb[1]; b >= 0; b = ad->bones[b].parent)
                printf("  %s q(%.3f %.3f %.3f %.3f) modo %d", ad->bones[b].name, ad->bones[b].quat[0], ad->bones[b].quat[1], ad->bones[b].quat[2],
                       ad->bones[b].quat[3], (int)ad->bones[b].rot_order);
            printf("\n");
        }
    }
    static const char* names[2] = { "origem (mocap)", "destino (personagem)" };
    for (int k = 0; k < 2; k++) {
        float* jp = calloc((size_t)nf, sizeof *jp);
        float* jr = calloc((size_t)nf, sizeof *jr);
        for (int i = 1; i + 1 < nf; i++) {
            vec3 a = pos[2 * (i - 1) + k], b = pos[2 * i + k], c = pos[2 * (i + 1) + k];
            jp[i] = v3_len(v3_add(v3_sub(a, b), v3_sub(c, b))) * 100.0f; // cm: how far the frame sits off the line of its neighbors
            // the turn: how far frame i is from the halfway turn of its neighbors
            float mid[4];
            quat_slerp(rot[2 * (i - 1) + k], rot[2 * (i + 1) + k], 0.5f, mid);
            jr[i] = hc_angle(mid, rot[2 * i + k]);
        }
        float* sp = malloc(sizeof *sp * (size_t)nf);
        memcpy(sp, jp, sizeof *sp * (size_t)nf);
        qsort(sp, (size_t)nf, sizeof *sp, hc_cmp);
        float medp = sp[nf / 2] > 1e-4f ? sp[nf / 2] : 1e-4f;
        memcpy(sp, jr, sizeof *sp * (size_t)nf);
        qsort(sp, (size_t)nf, sizeof *sp, hc_cmp);
        float medr = sp[nf / 2] > 1e-4f ? sp[nf / 2] : 1e-4f;
        int np = 0, nrr = 0;
        for (int i = 0; i < nf; i++) np += jp[i] > 4.0f * medp && jp[i] > 0.5f, nrr += jr[i] > 4.0f * medr && jr[i] > 1.0f;
        printf("%s: tranco típico %.2f cm / %.2f°; quadros com tranco > 4x (e > 0,5 cm / 1°): %d na posição, %d na rotação\n", names[k], medp, medr, np, nrr);
        for (int t = 0; t < 8; t++) { // the worst frames
            int bi = -1;
            float bv = 0.0f;
            for (int i = 0; i < nf; i++) {
                float v = jp[i] / medp + jr[i] / medr;
                if (v > bv) bv = v, bi = i;
            }
            if (bi < 0) break;
            printf("   quadro %d: %.2f cm, %.2f°\n", f0 + bi, jp[bi], jr[bi]);
            for (int q = bi - 2; q <= bi + 2; q++)
                if (q >= 0 && q < nf) jp[q] = jr[q] = 0.0f;
        }
        free(jp), free(jr), free(sp);
    }
    free(pos), free(rot);
    return 0;
}
