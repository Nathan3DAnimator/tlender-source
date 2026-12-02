// feet-check <file.tlend> [source] [target] [refazer]: how much the feet slide in a retargeted take. A stance of a foot is
// found on the source (the mocap skeleton): the ankle low (within 4% of the hip height above its lowest) and slow
// (under 0.25 hip heights per second), at least 4 frames. Over each stance, how far the ankle and the toe travel along
// the floor, on the source and on the target (the character), in centimeters; the worst stance and the mean. With
// "refazer" the retarget is baked again first (the window's defaults) and its own report printed. Prints only.
static vec3 fk_head(const Scene* s, int ob, const Armature* a, int b) {
    mat4 w = mat4_mul(object_matrix(&s->objects[ob]), a->bones[b].pose);
    return v3(w.m[12], w.m[13], w.m[14]);
}

static int feet_check(const char* path, const char* src_name, const char* dst_name, bool rebake) {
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
    if (rebake) {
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
        double t0 = tl_time_seconds();
        int n = rtjob_bake(&j, &s, NULL, 0, 0, &rep, &la, &ac);
        printf("retarget refeito em %.1f s: %d quadros; pés segurados %d / %d quadros; deslize maior %.3f m/s; pé mais longe do alvo %.3f m\n",
               tl_time_seconds() - t0, n, rep.contact_frames[0], rep.contact_frames[1], rep.foot_slide, rep.worst_foot_error);
    }
    Armature* as = object_armature(&s, &s.objects[src]);
    Armature* ad = object_armature(&s, &s.objects[dst]);
    int f0 = s.frame_start, nf = s.frame_end - s.frame_start + 1;
    float fps = s.fps > 1.0f ? s.fps : 30.0f;
    static const int foot_role[2] = { CR_FOOT_L, CR_FOOT_R }, toe_role[2] = { CR_TOE_L, CR_TOE_R };
    int sf[2], st[2], df[2], dtoe[2], hips = charmap_bone(as, as->charmap, CR_HIPS);
    for (int k = 0; k < 2; k++) {
        sf[k] = charmap_bone(as, as->charmap, foot_role[k]);
        st[k] = charmap_bone(as, as->charmap, toe_role[k]);
        df[k] = charmap_bone(ad, ad->charmap, foot_role[k]);
        dtoe[k] = charmap_bone(ad, ad->charmap, toe_role[k]);
    }
    if (sf[0] < 0 || sf[1] < 0 || df[0] < 0 || df[1] < 0 || hips < 0) {
        printf("faltam pés ou quadril nos mapas\n");
        return 1;
    }
    vec3* P = malloc(sizeof *P * (size_t)nf * 8); // per frame: source ankle L/R, source toe L/R, target ankle L/R, target toe L/R
    float hip_h = 0.0f;
    for (int i = 0; i < nf; i++) {
        anim_evaluate_scene(&s, (float)(f0 + i));
        s.frame_current = f0 + i;
        scene_evaluate(&s, -1);
        for (int k = 0; k < 2; k++) {
            P[i * 8 + k] = fk_head(&s, src, as, sf[k]);
            P[i * 8 + 2 + k] = st[k] >= 0 ? fk_head(&s, src, as, st[k]) : P[i * 8 + k];
            P[i * 8 + 4 + k] = fk_head(&s, dst, ad, df[k]);
            P[i * 8 + 6 + k] = dtoe[k] >= 0 ? fk_head(&s, dst, ad, dtoe[k]) : P[i * 8 + 4 + k];
        }
        if (i == 0) hip_h = fk_head(&s, src, as, hips).z;
    }
    if (hip_h < 0.1f) hip_h = 1.0f;
    for (int k = 0; k < 2; k++) {
        float low = 1e30f;
        for (int i = 0; i < nf; i++) low = fminf(low, P[i * 8 + k].z);
        {
            vec3 rest = mat4_mul_point(object_matrix(&s.objects[src]), as->bones[sf[k]].head);
            int below = 0;
            for (int i = 0; i < nf; i++) below += P[i * 8 + k].z < rest.z + 0.06f * hip_h ? 1 : 0;
            printf("pé %s da origem: tornozelo em repouso z %.3f m, o mais baixo no clipe %.3f m; quadros a menos de 6%% do quadril acima do repouso: %d de %d\n",
                   k ? "direito" : "esquerdo", rest.z, low, below, nf);
        }
        int stances = 0, in = 0, start = 0;
        double sum_src = 0, sum_dst = 0, sum_dst_toe = 0, worst = 0;
        int worst_at = -1;
        for (int i = 0; i <= nf; i++) {
            bool c = false;
            if (i < nf && i > 0) {
                vec3 a = P[i * 8 + k], b = P[(i - 1) * 8 + k];
                float sp = v3_len(v3_sub(a, b)) * fps / hip_h;
                c = a.z - low < 0.04f * hip_h && sp < 0.25f;
            }
            if (c && !in) in = 1, start = i;
            if (!c && in) {
                in = 0;
                if (i - start >= 4) {
                    double ds = 0, dd = 0, dt2 = 0;
                    for (int q = start + 1; q < i; q++) {
                        vec3 a = v3_sub(P[q * 8 + k], P[(q - 1) * 8 + k]), b = v3_sub(P[q * 8 + 4 + k], P[(q - 1) * 8 + 4 + k]);
                        vec3 t = v3_sub(P[q * 8 + 6 + k], P[(q - 1) * 8 + 6 + k]);
                        ds += sqrt(a.x * a.x + a.y * a.y), dd += sqrt(b.x * b.x + b.y * b.y), dt2 += sqrt(t.x * t.x + t.y * t.y);
                    }
                    stances++;
                    sum_src += ds, sum_dst += dd, sum_dst_toe += dt2;
                    if (dd > worst) worst = dd, worst_at = f0 + start;
                }
            }
        }
        const char* dump = getenv("TLENDER_FEET_DUMP"); // "side,first,last": per frame, the source's height and speed, the target's travel
        if (dump) {
            int ds = -1, d0 = 0, d1 = -1;
            if (sscanf(dump, "%d,%d,%d", &ds, &d0, &d1) == 3 && ds == k)
                for (int f = d0; f <= d1; f++) {
                    int i = f - f0;
                    if (i < 1 || i >= nf) continue;
                    vec3 a = v3_sub(P[i * 8 + k], P[(i - 1) * 8 + k]), b = v3_sub(P[i * 8 + 4 + k], P[(i - 1) * 8 + 4 + k]);
                    printf("  quadro %d: origem %.1f cm acima do mais baixo, %.2f quadris/s; destino andou %.2f cm, z %.3f\n", f,
                           (P[i * 8 + k].z - low) * 100.0f, v3_len(a) * fps / hip_h, sqrtf(b.x * b.x + b.y * b.y) * 100.0f, P[i * 8 + 4 + k].z);
                }
        }
        { // the steps: frames where the source foot moves fast; the target's foot should travel about as far
            double ts = 0, td = 0;
            for (int i = 1; i < nf; i++) {
                vec3 a = v3_sub(P[i * 8 + k], P[(i - 1) * 8 + k]), b = v3_sub(P[i * 8 + 4 + k], P[(i - 1) * 8 + 4 + k]);
                float sp = v3_len(a) * fps / hip_h;
                if (sp < 0.8f) continue;
                ts += sqrt(a.x * a.x + a.y * a.y), td += sqrt(b.x * b.x + b.y * b.y);
            }
            printf("pé %s nos passos (origem rápida): a origem andou %.1f cm, o destino %.1f cm (%.0f%%)\n", k ? "direito" : "esquerdo", ts * 100.0,
                   td * 100.0, ts > 1e-6 ? td * 100.0 / ts : 0.0);
        }
        printf("pé %s: %d apoios; deslize médio por apoio: origem %.1f cm, destino tornozelo %.1f cm, destino dedos %.1f cm; pior %.1f cm (apoio no quadro %d)\n",
               k ? "direito" : "esquerdo", stances, stances ? sum_src * 100.0 / stances : 0.0, stances ? sum_dst * 100.0 / stances : 0.0,
               stances ? sum_dst_toe * 100.0 / stances : 0.0, worst * 100.0, worst_at);
    }
    free(P);
    return 0;
}
