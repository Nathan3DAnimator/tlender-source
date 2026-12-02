// B0 (tracking igual ao RealScan): the same shot through both solvers. `tlender_tests realscan-compare <tomada>`
// takes a RealScan take folder (video.mp4 + exportar/tracking.json; the synthetic ones of `realscan-cli selftest-e2e`
// also have verdade.json) and measures
//   - the RealScan's solve: its own error (tracking.json, with its rolling shutter), the same cameras through the
//     Tlender's projection (global shutter, the Brown lens) on its markers, its lens;
//   - the Tlender's solve of the same video (automatic tracking + the solver), only by the image (focal unknown) and,
//     with a synthetic take, with the true lens;
//   - against the truth (synthetic): the focal, k1, the trajectory (similarity of the camera centers: RMS over the
//     path's extent) and the rotations; without a truth (a real video): the Tlender's trajectory against the RealScan's.
// The numbers are the baseline of the phase B1 (rolling shutter and p1/p2 in the BA): notas-dev/motion-tracking-*.md.
// Included by test_core.c after test_realscan.c.

typedef struct RscPoses {
    int n;            // frames
    double (*R)[9];   // world -> camera (OpenCV), row-major
    dvec3* C;         // camera centers
    bool* ok;
} RscPoses;

static void rsc_poses_alloc(RscPoses* P, int n) {
    P->n = n;
    P->R = calloc((size_t)n, sizeof *P->R);
    P->C = calloc((size_t)n, sizeof *P->C);
    P->ok = calloc((size_t)n, sizeof *P->ok);
}
static void rsc_poses_free(RscPoses* P) {
    free(P->R), free(P->C), free(P->ok);
    memset(P, 0, sizeof *P);
}

// The RealScan's synthetic camera path (pc/take_proc.c synth_pose, copied): the video camera of frame i of nf.
static void rsc_synth_pose(int i, int nf, double* Rout, dvec3* Cout) {
    double t = i / 30.0, u = i / (double)(nf - 1);
    double C[3] = { -1.0 + 2.0 * u + 0.05 * sin(t * 6), 1.45 + 0.04 * sin(t * 2.3), 1.0 - 1.4 * u };
    double T[3] = { 0.7 * sin(u * 3.0), 0.9 + 0.2 * sin(u * 4), -3.5 };
    double fw[3] = { T[0] - C[0], T[1] - C[1], T[2] - C[2] }, l = sqrt(fw[0] * fw[0] + fw[1] * fw[1] + fw[2] * fw[2]);
    for (int k = 0; k < 3; k++) fw[k] /= l;
    double r[3] = { -fw[2], 0, fw[0] };
    l = sqrt(r[0] * r[0] + r[2] * r[2]);
    r[0] /= l, r[2] /= l;
    double d[3] = { fw[1] * r[2] - fw[2] * r[1], fw[2] * r[0] - fw[0] * r[2], fw[0] * r[1] - fw[1] * r[0] };
    double roll = 0.03 * sin(t * 1.7), c = cos(roll), s = sin(roll);
    for (int k = 0; k < 3; k++) {
        Rout[k] = r[k] * c + d[k] * s;
        Rout[3 + k] = d[k] * c - r[k] * s;
        Rout[6 + k] = fw[k];
    }
    *Cout = dv3(C[0], C[1], C[2]);
}

static void rsc_from_clip(const MovieClip* c, RscPoses* P) {
    rsc_poses_alloc(P, c->frames);
    const TrackObject* o = &c->objects[0];
    for (int i = 0; i < o->cam_count; i++) {
        const ReconCamera* rc = &o->cams[i];
        int f = rc->frame - 1;
        if (f < 0 || f >= P->n) continue;
        for (int k = 0; k < 9; k++) P->R[f][k] = rc->R[k];
        P->C[f] = dv3_scale(m3t_mul_v(P->R[f], dv3(rc->t.x, rc->t.y, rc->t.z)), -1);
        P->ok[f] = true;
    }
}

typedef struct RscCmp {
    int n;
    double pos_rms, pos_rel; // meters (the reference's units) and over the path's extent (%)
    double rot_rms, rot_max; // degrees
    double extent;
} RscCmp;

// Aligns A onto B by a similarity of the centers (Umeyama) and measures the positions and the rotations.
static RscCmp rsc_compare(const RscPoses* A, const RscPoses* B) {
    RscCmp out;
    memset(&out, 0, sizeof out);
    int n = 0, cap = A->n < B->n ? A->n : B->n;
    int* idx = malloc(sizeof(int) * (size_t)(cap + 1));
    for (int f = 0; f < cap; f++)
        if (A->ok[f] && B->ok[f]) idx[n++] = f;
    out.n = n;
    if (n < 3) {
        free(idx);
        out.pos_rel = 1e9;
        return out;
    }
    dvec3 ma = dv3(0, 0, 0), mb = dv3(0, 0, 0);
    for (int k = 0; k < n; k++) ma = dv3_add(ma, A->C[idx[k]]), mb = dv3_add(mb, B->C[idx[k]]);
    ma = dv3_scale(ma, 1.0 / n), mb = dv3_scale(mb, 1.0 / n);
    // The world rotation from the cameras' orientations (R_A = R_B R for every frame: R = mean of R_B^T R_A, projected
    // on the rotations), not from the centers: with a path that is almost a line the rotation about it is free there
    // (the note of the tracking says so). Then the scale from the centers with that rotation.
    double S[9] = { 0 };
    for (int k = 0; k < n; k++) {
        double RBt[9], M[9];
        m3_transpose(B->R[idx[k]], RBt);
        m3_mul(RBt, A->R[idx[k]], M);
        for (int q = 0; q < 9; q++) S[q] += M[q];
    }
    double U[9], s[3], V[9], Vt[9], R[9];
    tk_svd3(S, U, s, V);
    m3_transpose(V, Vt);
    m3_mul(U, Vt, R);
    if (m3_det(R) < 0) {
        for (int r = 0; r < 3; r++) U[r * 3 + 2] = -U[r * 3 + 2];
        m3_mul(U, Vt, R);
    }
    double num = 0, va = 0;
    for (int k = 0; k < n; k++) {
        dvec3 a = m3_mul_v(R, dv3_sub(A->C[idx[k]], ma)), b = dv3_sub(B->C[idx[k]], mb);
        num += dv3_dot(a, b), va += dv3_dot(a, a);
    }
    double scale = va > 0 ? num / va : 1;
    double e2 = 0, r2 = 0;
    for (int k = 0; k < n; k++) {
        int f = idx[k];
        dvec3 p = dv3_add(dv3_scale(m3_mul_v(R, dv3_sub(A->C[f], ma)), scale), mb);
        dvec3 e = dv3_sub(p, B->C[f]);
        e2 += dv3_dot(e, e);
        out.extent = fmax(out.extent, dv3_len(dv3_sub(B->C[f], B->C[idx[0]])));
        // A's rotation in B's world: R_A R^T; the difference D = R_B (R_A R^T)^T = R_B R R_A^T
        double RAt[9], M[9], D[9];
        m3_transpose(A->R[f], RAt);
        m3_mul(R, RAt, M);
        m3_mul(B->R[f], M, D);
        double c = fmax(-1.0, fmin(1.0, (D[0] + D[4] + D[8] - 1.0) * 0.5));
        double ang = acos(c) * 180.0 / M_PI;
        r2 += ang * ang;
        out.rot_max = fmax(out.rot_max, ang);
    }
    out.pos_rms = sqrt(e2 / n);
    out.pos_rel = out.extent > 1e-12 ? 100.0 * out.pos_rms / out.extent : 0;
    out.rot_rms = sqrt(r2 / n);
    free(idx);
    return out;
}

// Mean distance of the solved bundles projected by the clip's solution (track_project) to their markers, over the
// markers within 3 px (the solver's outlier limit: the ones farther are dropped from the solve, as the RealScan's
// error is over its inliers); *outliers: how many were farther.
static double rsc_reproj(const MovieClip* c, int* count, int* outliers) {
    double se = 0;
    int n = 0, far = 0;
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (!(t->flags & TRACK_HAS_BUNDLE) || t->object != 0) continue;
        for (int k = 0; k < t->marker_count; k++) {
            const TrackMarker* m = &t->markers[k];
            if (m->flags & MARKER_DISABLED) continue;
            float qx, qy, mx, my;
            if (!track_project(c, 0, m->frame, t->bundle, &qx, &qy)) continue;
            clip_norm_to_px(c, m->pos, &mx, &my);
            double e = hypot(qx - mx, qy - my);
            if (e > 3.0) {
                far++;
                continue;
            }
            se += e, n++;
        }
    }
    if (count) *count = n;
    if (outliers) *outliers = far;
    return n ? se / n : -1;
}

static char* rsc_read(const char* path, size_t* len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = n > 0 ? malloc((size_t)n + 1) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) free(b), b = NULL;
    fclose(f);
    if (b) b[n] = 0, *len = (size_t)n;
    return b;
}

static bool rsc_json(const char* path, JsonDoc* doc) {
    size_t len = 0;
    char* t = rsc_read(path, &len);
    if (!t) return false;
    char err[160];
    bool ok = json_parse(t, len, doc, err, sizeof err);
    free(t);
    return ok;
}

typedef struct RscTruth {
    bool have;
    double f, cx, cy, k1, k2, p1, p2, rs;
} RscTruth;

// One Tlender solve of the take's video: automatic tracking (once, kept in `tracked`), then the solver.
// brown: the image-only solve with the Brown lens (p1 p2 refined, B1); true_lens: the true lens and the true rolling
// shutter given (B1: the read-out time held in the solve; landscape reads the rows from the top, portrait the
// columns from the right, as io_realscan.c)
static void rsc_tlender(const char* label, const MovieClip* tracked, const RscTruth* T, bool true_lens, bool brown,
                        const RscPoses* truth, const RscPoses* rsp) {
    MovieClip c;
    clip_copy(&c, tracked);
    SolveSettings ss;
    solve_settings_default(&ss);
    if (brown) {
        c.camera.model = LENS_BROWN;
        ss.refine_tangential = true;
    }
    // TLENDER_RSC_PRINCIPAL=<sigma px>: the optical center refined too, around the frame's center (B3 measures)
    const char* pc = getenv("TLENDER_RSC_PRINCIPAL");
    if (pc && atof(pc) > 0 && !true_lens) {
        ss.refine_principal = true;
        ss.prior_principal_px = (float)atof(pc);
    }
    if (true_lens) {
        c.detect_dense = false; // the lens given: the optical center held (B3 refines it on dense tracks)
        c.camera.rolling_s = (float)T->rs;
        c.camera.rolling_axis = c.height > c.width ? ROLL_COLS_RIGHT : ROLL_ROWS_TOP;
        c.camera.model = LENS_BROWN;
        c.camera.focal_mm = (float)(T->f * c.camera.sensor_mm / c.width);
        c.camera.principal[0] = (float)T->cx, c.camera.principal[1] = (float)T->cy;
        c.camera.k[0] = (float)T->k1, c.camera.k[1] = (float)T->k2, c.camera.k[2] = 0;
        c.camera.p[0] = (float)T->p1, c.camera.p[1] = (float)T->p2;
        ss.refine_focal = ss.refine_k1 = ss.refine_k2 = ss.refine_tangential = false;
    }
    SolveReport r;
    double t0 = tl_time_seconds();
    bool ok = track_solve(&c, &ss, NULL, &r);
    double secs = tl_time_seconds() - t0;
    int nobs = 0, nfar = 0;
    double rp = rsc_reproj(&c, &nobs, &nfar);
    printf("  Tlender %s: %s em %.1f s\n", label, ok ? "resolvido" : "FALHOU", secs);
    printf("    erro do solver %.3f px (%d quadros de %d, %d pontos); conferido pela lente %.3f px em %d marcadores (%d acima de 3 px)\n",
           r.error, r.cameras, c.frames, r.bundles, rp, nobs, nfar);
    printf("    focal %.2f px, k1 %.4f k2 %.4f p1 %.5f p2 %.5f, centro (%.1f, %.1f), rolling shutter %.1f ms sentido %d%s",
           r.focal_px, c.camera.k[0], c.camera.k[1], c.camera.p[0], c.camera.p[1],
           c.camera.principal[0] < 0 ? c.width * 0.5 : c.camera.principal[0],
           c.camera.principal[1] < 0 ? c.height * 0.5 : c.camera.principal[1], r.rolling_s * 1000, r.rolling_axis,
           r.rolling_estimated ? " (estimado)" : "");
    if (T->have) printf(" (verdade %.2f, %.4f, %.4f: focal %+.2f%%)", T->f, T->k1, T->k2, 100.0 * (r.focal_px - T->f) / T->f);
    printf("\n");
    RscPoses P;
    rsc_from_clip(&c, &P);
    if (truth) {
        RscCmp m = rsc_compare(&P, truth);
        printf("    câmera × verdade: posição RMS %.2f mm (%.3f%% do caminho de %.2f m), rotação RMS %.4f° (pior %.4f°), %d quadros\n",
               m.pos_rms * 1000, m.pos_rel, m.extent, m.rot_rms, m.rot_max, m.n);
        // only by the image the solve may fall into another focal (a finding for the phase B1, not a failure of this
        // measure); with the true lens it has to follow the truth
        if (true_lens) CHECK(ok && m.pos_rel < 2.0, "Tlender %s: trajetória a %.3f%% da verdade", label, m.pos_rel);
        else if (!ok || m.pos_rel >= 2.0)
            printf("    ACHADO (para a B1): só pela imagem a trajetória fica a %.2f%% da verdade e a focal a %+.1f%%\n", m.pos_rel,
                   100.0 * (r.focal_px - T->f) / T->f);
    }
    if (rsp) {
        RscCmp m = rsc_compare(&P, rsp);
        printf("    câmera × RealScan: posição RMS %.3f%% do caminho, rotação RMS %.4f° (pior %.4f°), %d quadros\n", m.pos_rel,
               m.rot_rms, m.rot_max, m.n);
    }
    CHECK(ok && r.error < 1.0f, "Tlender %s: erro %.3f px", label, r.error);
    rsc_poses_free(&P);
    clip_free(&c);
}

static int realscan_compare(const char* dir) {
    printf("B0: RealScan × Tlender na tomada %s\n", dir);
    char p[1024];
    // the truth (synthetic takes)
    RscTruth T;
    memset(&T, 0, sizeof T);
    JsonDoc vd;
    snprintf(p, sizeof p, "%s/verdade.json", dir);
    if (rsc_json(p, &vd)) {
        const JsonValue* r = &vd.root;
        T.have = true;
        T.f = json_get_num(r, "f", 0), T.cx = json_get_num(r, "cx", 0), T.cy = json_get_num(r, "cy", 0);
        T.k1 = json_get_num(r, "k1", 0), T.k2 = json_get_num(r, "k2", 0);
        T.p1 = json_get_num(r, "p1", 0), T.p2 = json_get_num(r, "p2", 0), T.rs = json_get_num(r, "rolling_shutter_s", 0);
        json_free(&vd);
        printf("  verdade: f %.2f, centro (%.1f, %.1f), k1 %.4f k2 %.4f p1 %.5f p2 %.5f, rolling shutter %.1f ms\n", T.f, T.cx,
               T.cy, T.k1, T.k2, T.p1, T.p2, T.rs * 1000);
    } else {
        printf("  sem verdade.json: vídeo real, as câmeras do Tlender contra as do RealScan\n");
    }
    // the RealScan's solve
    snprintf(p, sizeof p, "%s/exportar/tracking.json", dir);
    JsonDoc td;
    double rs_err = -1, rs_rms = -1, rs_f = 0, rs_k1 = 0, rs_k2 = 0;
    if (rsc_json(p, &td)) {
        const JsonValue* e = json_get(&td.root, "erro");
        rs_err = json_get_num(e, "medio_px", -1), rs_rms = json_get_num(e, "rms_px", -1);
        const JsonValue* l = json_get(&td.root, "lente");
        rs_f = json_get_num(l, "f_px", 0), rs_k1 = json_get_num(l, "k1", 0), rs_k2 = json_get_num(l, "k2", 0);
        json_free(&td);
    }
    static Scene s;
    scene_init_default(&s);
    char err[512] = "";
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    bool ok = realscan_import_file(&s, p, NULL, &rep, err, sizeof err);
    CHECK(ok, "importar o tracking.json do RealScan: %s", err);
    if (!ok) {
        scene_clear(&s);
        return 1;
    }
    MovieClip* rc = &s.tracking->clips[0];
    RscPoses truth, rsp;
    memset(&truth, 0, sizeof truth);
    if (T.have) {
        rsc_poses_alloc(&truth, rc->frames);
        for (int i = 0; i < rc->frames; i++) {
            rsc_synth_pose(i, rc->frames, truth.R[i], &truth.C[i]);
            truth.ok[i] = true;
        }
    }
    rsc_from_clip(rc, &rsp);
    int nobs = 0, nfar = 0;
    double rp = rsc_reproj(rc, &nobs, &nfar);
    printf("  RealScan: erro dele %.3f px (RMS %.3f, com o rolling shutter); pela projeção do Tlender (obturador global) %.3f px em %d marcadores (%d acima de 3 px)\n",
           rs_err, rs_rms, rp, nobs, nfar);
    printf("    focal %.2f px, k1 %.4f k2 %.4f", rs_f, rs_k1, rs_k2);
    if (T.have) printf(" (focal %+.2f%%)", 100.0 * (rs_f - T.f) / T.f);
    printf(", %d quadros resolvidos de %d\n", rc->objects[0].cam_count, rc->frames);
    if (T.have) {
        RscCmp m = rsc_compare(&rsp, &truth);
        printf("    câmera × verdade: posição RMS %.2f mm (%.3f%% do caminho de %.2f m), rotação RMS %.4f° (pior %.4f°), %d quadros\n",
               m.pos_rms * 1000, m.pos_rel, m.extent, m.rot_rms, m.rot_max, m.n);
        CHECK(m.pos_rel < 2.0, "RealScan: trajetória a %.3f%% da verdade", m.pos_rel);
    }
    // TLENDER_RSC_EXTRA: the Tlender's solver on the RealScan's own tracks (the 800 imported), the true lens given
    // (B3: tells the tracker's share of the gap from the solver's)
    if (getenv("TLENDER_RSC_EXTRA") && T.have)
        rsc_tlender("nas trilhas do RealScan (as importadas), lente e RS verdadeiros", rc, &T, true, false, &truth, &rsp);
    // the Tlender on the same video
    snprintf(p, sizeof p, "%s/video.mp4", dir);
    static Scene ts;
    scene_init_default(&ts);
    int ci = clip_open(&ts, p, err, sizeof err);
    CHECK(ci >= 0, "abrir o vídeo no Tlender: %s", err);
    if (ci >= 0) {
        MovieClip* c = &ts.tracking->clips[ci];
        AutoTrackSettings as;
        auto_track_defaults(&as);
        TrackRunStats st;
        double t0 = tl_time_seconds();
        int made = track_auto(c, 0, 1, c->frames, &as, NULL, &st);
        printf("  Tlender: %d x %d, %d quadros; rastreamento automático %d trackers, %d marcadores em %.1f s\n", c->width,
               c->height, c->frames, made, st.tracked, tl_time_seconds() - t0);
        rsc_tlender("só pela imagem", c, &T, false, false, T.have ? &truth : NULL, &rsp);
        rsc_tlender("só pela imagem, lente Brown (p1 p2)", c, &T, false, true, T.have ? &truth : NULL, &rsp);
        if (T.have) rsc_tlender("com a lente e o rolling shutter verdadeiros", c, &T, true, false, &truth, &rsp);
    }
    if (T.have) rsc_poses_free(&truth);
    rsc_poses_free(&rsp);
    scene_clear(&ts);
    scene_clear(&s);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
