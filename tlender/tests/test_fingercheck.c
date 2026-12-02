// finger-check <file.tlend> [source armature] [target armature]: the fingers of a retargeted take, frame by frame. For
// each finger role both rigs have, the bend of the bone against its parent role (the hand for the first joint), as the
// change from the first frame, in the source (the mocap skeleton) and in the target (the character); the worst
// difference and its frame, and the frames where the two bend opposite ways. Without the names: the first armature with
// a "Mocap" name is the source, the other mapped armature the target. A fourth argument "refazer": the retarget baked
// again first (the window's defaults). Prints only.
#include "retarget_job.h"
#include "pose_rigout.h"

static vec3 fc_bone_dir(const Scene* s, int ob, const Armature* a, int b) {
    mat4 w = mat4_mul(object_matrix(&s->objects[ob]), a->bones[b].pose);
    return v3_norm(v3(w.m[4], w.m[5], w.m[6])); // the bone's Y axis
}

// The bone's Y axis in the frame of another bone (its parent role): what the finger does relative to the hand whatever
// way the hand bone points (a hand bone across the palm left the angle between the two at 90 degrees as the finger bent)
static vec3 fc_dir_in(const Scene* s, int ob, const Armature* a, int b, int frame_bone) {
    mat4 inv;
    vec3 d = fc_bone_dir(s, ob, a, b);
    mat4 f = mat4_mul(object_matrix(&s->objects[ob]), a->bones[frame_bone].pose);
    if (!mat4_inverse(f, &inv)) return d;
    return v3_norm(mat4_mul_dir(inv, d));
}

static float fc_angle(vec3 a, vec3 b) {
    float d = v3_dot(a, b);
    return TL_RAD2DEG(acosf(d > 1.0f ? 1.0f : d < -1.0f ? -1.0f : d));
}

static int fc_parent_role(int r) {
    const char* code = charrole_code(r);
    char p[32];
    snprintf(p, sizeof p, "%s", code);
    char* dig = p;
    while (*dig && (*dig < '1' || *dig > '9')) dig++;
    if (!*dig) return -1;
    if (*dig == '1') { // the first joint: the hand of that side
        const char* side = strchr(code, '.');
        snprintf(p, sizeof p, "hand%s", side ? side : "");
        return charrole_from_code(p);
    }
    (*dig)--;
    return charrole_from_code(p);
}

static int finger_check(const char* path, const char* src_name, const char* dst_name, bool rebake) {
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
        printf("não achei as duas armatures (origem %d, destino %d)\n", src, dst);
        return 1;
    }
    if (rebake) { // the retarget made again from the mocap (the user's edits and the layers over the base left out)
        RetargetJob j;
        rtjob_init(&j);
        if (!rtjob_set_source(&j, &s, src) || !rtjob_set_target(&j, &s, dst)) {
            printf("o retarget não aceitou as armatures\n");
            return 1;
        }
        for (int l = 1; l < s.layer_count; l++) s.layers[l].mute = true;
        RetargetReport rep;
        memset(&rep, 0, sizeof rep);
        int la = -1, ac = -1;
        int n = rtjob_bake(&j, &s, NULL, 0, 0, &rep, &la, &ac);
        printf("retarget refeito: %d quadros, %d ossos com keys (quadros %d..%d)\n", n, rep.bones_keyed, j.frame_start, j.frame_end);
    }
    Armature* as = object_armature(&s, &s.objects[src]);
    Armature* ad = object_armature(&s, &s.objects[dst]);
    if (getenv("TLENDER_FC_INFO")) { // the target's finger bones: their constraints and keys
        printf("rig de controles: %s\n", poserig_is_control_rig(ad, ad->charmap) ? "sim" : "não");
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            const char* code = charrole_code(r);
            if (strncmp(code, "middle", 6)) continue;
            int cb = charmap_control(ad, ad->charmap, r), pc = poserig_control(ad, ad->charmap, r);
            printf("  papel %-10s osso %-14s controle do mapa %-14s controle usado %s\n", code, ad->charmap->roles[r].bone,
                   cb >= 0 ? ad->bones[cb].name : "-", pc >= 0 ? ad->bones[pc].name : "-");
        }
        Action* act = anim_object_action(&s, dst, 0, false);
        for (int b = 0; b < ad->bone_count; b++) {
            const Bone* bb = &ad->bones[b];
            if (strncmp(bb->name, "Finger3", 7) && strncmp(bb->name, "FingerRoll3", 11)) continue;
            int keys = 0;
            for (int c = 0; act && c < act->curve_count; c++)
                if (strcmp(act->curves[c].bone, bb->name) == 0) keys += act->curves[c].count;
            printf("  %-14s pai %-14s keys %5d", bb->name, bb->parent >= 0 ? ad->bones[bb->parent].name : "-", keys);
            for (int k = 0; k < bb->con_count; k++)
                printf("  [tipo %d alvo %s infl %.2f %s mix %d espaços %d/%d]", bb->cons[k].type, bb->cons[k].target, bb->cons[k].influence,
                       bb->cons[k].enabled ? "ligada" : "desligada", (int)bb->cons[k].mix, (int)bb->cons[k].owner_space, (int)bb->cons[k].target_space);
            printf("\n");
        }
    }
    printf("origem %s, destino %s, quadros %d..%d\n", s.objects[src].name, s.objects[dst].name, s.frame_start, s.frame_end);
    typedef struct { int r, p, bs, bps, bd, bpd; float s0, d0, worst, worst_s, worst_d; int worst_f, opposite, frames; vec3 ls0, ld0; } FRow;
    FRow rows[64];
    int nr = 0;
    for (int r = CR_NONE + 1; r < CR_COUNT && nr < 64; r++) {
        const char* code = charrole_code(r);
        if (strncmp(code, "thumb", 5) && strncmp(code, "index", 5) && strncmp(code, "middle", 6) && strncmp(code, "ring", 4) &&
            strncmp(code, "pinky", 5))
            continue;
        int p = fc_parent_role(r);
        if (p < 0 || !as->charmap || !ad->charmap) continue;
        int bs = armature_find_bone(as, as->charmap->roles[r].bone), bps = armature_find_bone(as, as->charmap->roles[p].bone);
        int bd = armature_find_bone(ad, ad->charmap->roles[r].bone), bpd = armature_find_bone(ad, ad->charmap->roles[p].bone);
        if (bs < 0 || bps < 0 || bd < 0 || bpd < 0) continue;
        rows[nr++] = (FRow){ r, p, bs, bps, bd, bpd, 0, 0, 0, 0, 0, -1, 0, 0, { 0, 0, 0 }, { 0, 0, 0 } };
    }
    for (int f = s.frame_start; f <= s.frame_end; f++) {
        anim_evaluate_scene(&s, (float)f);
        s.frame_current = f;
        scene_evaluate(&s, -1);
        for (int k = 0; k < nr; k++) {
            FRow* w = &rows[k];
            vec3 ls = fc_dir_in(&s, src, as, w->bs, w->bps), ld = fc_dir_in(&s, dst, ad, w->bd, w->bpd);
            if (f == s.frame_start) w->ls0 = ls, w->ld0 = ld;
            float ds = fc_angle(ls, w->ls0), dd = fc_angle(ld, w->ld0), diff = fabsf(ds - dd);
            if (diff > w->worst) w->worst = diff, w->worst_f = f, w->worst_s = ds, w->worst_d = dd;
            if (fabsf(ds) > 10.0f && fabsf(dd) > 3.0f && (ds > 0) != (dd > 0)) w->opposite++;
            w->frames++;
        }
    }
    const char* one = getenv("TLENDER_FC_FRAME"); // a frame: each joint's bend, the source's and the target's, and the target's chain
    if (one) {
        int f = atoi(one);
        anim_evaluate_scene(&s, (float)f);
        s.frame_current = f;
        scene_evaluate(&s, -1);
        for (int k = 0; k < nr; k++) {
            const FRow* w = &rows[k];
            if (strncmp(charrole_code(w->r), "middle", 6) && strncmp(charrole_code(w->r), "thumb", 5)) continue;
            float bs_ = fc_angle(fc_bone_dir(&s, src, as, w->bs), fc_bone_dir(&s, src, as, w->bps));
            float bd_ = fc_angle(fc_bone_dir(&s, dst, ad, w->bd), fc_bone_dir(&s, dst, ad, w->bpd));
            printf("  quadro %d %-10s origem %6.1f° (início %6.1f°)  destino %6.1f° (início %6.1f°)  cadeia:", f, charrole_code(w->r), bs_, w->s0, bd_, w->d0);
            for (int b2 = w->bd; b2 >= 0 && b2 != w->bpd; b2 = ad->bones[b2].parent) {
                const Bone* bb = &ad->bones[b2];
                float ang = TL_RAD2DEG(2.0f * acosf(fminf(1.0f, fabsf(bb->quat[0]))));
                printf(" %s %.1f°", bb->name, ang);
            }
            printf("\n");
        }
    }
    printf("%-10s %-22s %-22s %8s %8s %8s %6s %8s\n", "papel", "origem", "destino", "pior°", "orig°", "dest°", "quadro", "opostos");
    for (int k = 0; k < nr; k++) {
        const FRow* w = &rows[k];
        printf("%-10s %-22s %-22s %8.1f %8.1f %8.1f %6d %8d%s\n", charrole_code(w->r), as->bones[w->bs].name, ad->bones[w->bd].name,
               w->worst, w->worst_s, w->worst_d, w->worst_f, w->opposite, w->worst > 25.0f || w->opposite > 10 ? "  <<" : "");
    }
    return 0;
}
