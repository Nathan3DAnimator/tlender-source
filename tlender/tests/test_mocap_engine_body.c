// The "Boneco 3D" of the mocap result (mocap_engine_body.h): `tlender_tests mocap-engine-body`.
// The sample (tests/data/mocap_engine/body, made by its make_sample.py without any body model data): RGB MoCap's
// surface reimplemented against its Python (expected.npz), the fit, the boneco in the scene deformed by the armature.
// With TLENDER_MOCAP_PROJECT=<a project's model folder> [TLENDER_MOCAP_KIND] the real result too: the boneco against
// RGB MoCap's surface in every frame, through Tlender's own Armature modifier.
#include "io_fbx.h"
#include "io_npy.h"
#include "mocap_bench.h"
#include "mocap_engine_body.h"
#include "mocap_export.h"
#include "mocap_session.h"

typedef struct MebStats {
    double max, sum;
    long long n;
    long long hist[4096]; // 0.05 mm bins (to 204.8 mm)
} MebStats;

static void meb_add(MebStats* st, double d) {
    if (d > st->max) st->max = d;
    st->sum += d;
    st->n++;
    int b = (int)(d * 1000.0 / 0.05);
    st->hist[b < 0 ? 0 : b > 4095 ? 4095 : b]++;
}

static double meb_quantile(const MebStats* st, double q) {
    long long want = (long long)(q * (double)st->n), acc = 0;
    for (int b = 0; b < 4096; b++) {
        acc += st->hist[b];
        if (acc > want) return (b + 1) * 0.05 / 1000.0;
    }
    return st->max;
}

static double meb_dist(const float* a, const float* b) {
    double dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return sqrt(dx * dx + dy * dy + dz * dz);
}

static bool meb_read_expected(const char* path, const char* name, int n, float* out) {
    TlNpz z;
    char err[256];
    if (!npz_read_file(path, &z, err, sizeof err)) return false;
    const TlNpy* a = npz_get(&z, name);
    bool ok = a && a->count == (size_t)n * 3;
    if (ok) memcpy(out, a->data, sizeof(float) * 3 * (size_t)n);
    npz_free(&z);
    return ok;
}

// The boneco against RGB MoCap's surface, by the fit's own skinning and by the scene (Tlender's Armature modifier) in
// every frame. sample: the small checks of the synthetic data.
static void meb_project(const char* project, const char* kind, bool sample) {
    static MocapRigMotion m;
    char err[512];
    bool ok = mocap_rig_motion_load(project, kind, &m, err, sizeof err);
    CHECK(ok, "boneco: esqueleto lido (%s)", err);
    if (!ok) return;
    static MocapBodySource src;
    double t0 = tl_time_seconds();
    ok = mocap_body_source_load(project, kind, &m, &src, err, sizeof err);
    double t_load = tl_time_seconds() - t0;
    CHECK(ok, "boneco: a malha do corpo do RGB MoCap lida (%s)", err);
    if (!ok) {
        mocap_rig_motion_free(&m);
        return;
    }
    int n = src.verts;
    float* ref = malloc(sizeof(float) * 3 * (size_t)n);
    float* sk = malloc(sizeof(float) * 3 * (size_t)n);
    float* srf = malloc(sizeof(float) * 3 * (size_t)n);
    float(*M)[16] = malloc(sizeof(float) * 16 * 52);
    if (sample) {
        // the reimplementation of RGB MoCap's surfaces against its Python
        char exp[1200];
        snprintf(exp, sizeof exp, "%s/expected.npz", project);
        float* e = malloc(sizeof(float) * 3 * (size_t)n);
        const char* names[3] = { "rig0", "rig9", "source0" };
        for (int t = 0; t < 3; t++) {
            bool got = meb_read_expected(exp, names[t], n, e);
            CHECK(got, "boneco: expected.npz tem %s", names[t]);
            if (!got) continue;
            if (t < 2) mocap_body_reference(&src, t ? src.frames - 1 : 0, ref);
            else CHECK(mocap_body_source_surface(&src, 0, ref), "boneco: a superfície de origem existe");
            double worst = 0;
            for (int v = 0; v < n; v++) worst = fmax(worst, meb_dist(ref + v * 3, e + v * 3));
            CHECK(worst < 2e-6, "boneco: %s igual à conta do RGB MoCap (%.4f mm)", names[t], worst * 1000.0);
        }
        free(e);
    }
    static MocapBody b;
    ok = mocap_body_fit(&src, mocap_body_rig_deform, &m, 120, &b, err, sizeof err);
    CHECK(ok, "boneco ajustado (%s)", err);
    if (ok) {
        CHECK(b.verts == n && b.faces == src.faces && b.fit_frames == (src.frames < 120 ? src.frames : 120), "boneco: %d vértices, %d faces, %d quadros no ajuste",
              b.verts, b.faces, b.fit_frames);
        int infl_max = 0;
        double wsum_err = 0;
        for (int v = 0; v < n; v++) {
            double s = 0;
            for (int k = 0; k < b.infl_count[v]; k++) s += b.infl_w[v][k];
            wsum_err = fmax(wsum_err, fabs(s - 1.0));
            if (b.infl_count[v] > infl_max) infl_max = b.infl_count[v];
        }
        CHECK(wsum_err < 1e-4, "boneco: os pesos de cada vértice somam 1 (%.2g)", wsum_err);
        // the fit's own skinning against the surface (every frame)
        static MebStats fit_st, src_st;
        memset(&fit_st, 0, sizeof fit_st), memset(&src_st, 0, sizeof src_st);
        bool have_source = false;
        for (int f = 0; f < src.frames; f++) {
            mocap_body_rig_deform(&m, f, M);
            mocap_body_skin(&b, (const float(*)[16])M, sk);
            mocap_body_reference(&src, f, ref);
            for (int v = 0; v < n; v++) meb_add(&fit_st, meb_dist(sk + v * 3, ref + v * 3));
            if (mocap_body_source_surface(&src, f, srf)) {
                have_source = true;
                for (int v = 0; v < n; v++) meb_add(&src_st, meb_dist(sk + v * 3, srf + v * 3));
            }
        }
        printf("  boneco %s: %d vértices (até %d pesos), %d quadros; ler %.2f s, ajustar %.2f s\n", kind, n, infl_max, src.frames, t_load,
               b.fit_seconds);
        printf("  contra a malha do RGB MoCap ligada aos ossos (rig_mesh.reference_vertices): pior %.2f mm, média %.3f mm, 99%% abaixo de %.2f mm\n",
               fit_st.max * 1000.0, fit_st.sum / (double)fit_st.n * 1000.0, meb_quantile(&fit_st, 0.99) * 1000.0);
        if (have_source)
            printf("  contra a superfície que a viewport do RGB MoCap mostra (mesh_data.reference_vertices): pior %.2f mm, média %.3f mm, 99%% abaixo de %.2f mm\n",
                   src_st.max * 1000.0, src_st.sum / (double)src_st.n * 1000.0, meb_quantile(&src_st, 0.99) * 1000.0);
        if (sample) CHECK(fit_st.max < 0.010, "boneco (amostra): pior vértice a menos de 1 cm da conta do RGB MoCap (%.2f mm)", fit_st.max * 1000.0);
        else {
            CHECK(fit_st.sum / (double)fit_st.n < 0.003, "boneco: média a menos de 3 mm da malha do RGB MoCap (%.3f mm)", fit_st.sum / (double)fit_st.n * 1000.0);
            CHECK(meb_quantile(&fit_st, 0.99) < 0.010, "boneco: 99%% dos vértices a menos de 1 cm (%.2f mm)", meb_quantile(&fit_st, 0.99) * 1000.0);
        }
        // in the scene: the armature, the boneco as its child, deformed by Tlender's Armature modifier
        static Scene s;
        scene_init_empty(&s);
        MocapRigSceneOptions o = { "Mocap", 1, true, true };
        int arm = mocap_rig_motion_to_scene(&s, &m, &o, err, sizeof err);
        CHECK(arm >= 0, "boneco: armature na cena (%s)", err);
        int body = arm >= 0 ? mocap_body_to_scene(&s, arm, &b, NULL, project, kind, err, sizeof err) : -1;
        CHECK(body >= 0, "boneco na cena (%s)", err);
        if (body >= 0) {
            const Object* bo = &s.objects[body];
            const Mesh* bm = &s.meshes[bo->mesh];
            CHECK(bo->parent == arm && bo->deform_modifier && bo->deform_armature == arm, "boneco: filho da armature com o modificador Armature");
            CHECK(bm->vgroup_count == 52 && !strcmp(bm->vgroups[0].name, "Hips") && !strcmp(bm->vgroups[51].name, "RightHandPinky3"),
                  "boneco: 52 grupos de vértices com os nomes dos ossos (%d)", bm->vgroup_count);
            CHECK((int)bm->vert_count == n && object_material(bo, 0) >= 0, "boneco: %u vértices e o material", bm->vert_count);
            int kids[4];
            CHECK(mocap_body_children(&s, arm, kids, 4) == 1 && kids[0] == body, "boneco: achado como filho da armature");
            const Armature* a = object_armature_c(&s, &s.objects[arm]);
            CHECK(a && a->in_front, "boneco: os ossos por cima do corpo (Na frente)");
            static MebStats sc_st;
            memset(&sc_st, 0, sizeof sc_st);
            double worst_skin = 0, t_eval = 0;
            for (int f = 0; f < src.frames; f++) {
                anim_evaluate_scene(&s, (float)(1 + f));
                scene_update_world(&s);
                double t1 = tl_time_seconds();
                scene_evaluate(&s, -1);
                const Mesh* e = object_eval_mesh(&s, &s.objects[body]);
                t_eval += tl_time_seconds() - t1;
                if (!e || e == &s.meshes[s.objects[body].mesh]) {
                    CHECK(false, "boneco: malha deformada no quadro %d", f);
                    break;
                }
                mocap_body_rig_deform(&m, f, M);
                mocap_body_skin(&b, (const float(*)[16])M, sk);
                mocap_body_reference(&src, f, ref);
                for (int v = 0; v < n && v < (int)e->vert_count; v++) {
                    float r[3] = { ref[v * 3], -ref[v * 3 + 2], ref[v * 3 + 1] }, k[3] = { sk[v * 3], -sk[v * 3 + 2], sk[v * 3 + 1] };
                    float c[3] = { e->co[v].x, e->co[v].y, e->co[v].z };
                    meb_add(&sc_st, meb_dist(c, r));
                    worst_skin = fmax(worst_skin, meb_dist(c, k));
                }
            }
            CHECK(worst_skin < 2e-5, "boneco: a deformação do Tlender igual à do ajuste (%.4f mm)", worst_skin * 1000.0);
            printf("  na cena (modificador Armature do Tlender) contra o RGB MoCap: pior %.2f mm, média %.3f mm, 99%% abaixo de %.2f mm; %.1f ms por quadro\n",
                   sc_st.max * 1000.0, sc_st.sum / (double)sc_st.n * 1000.0, meb_quantile(&sc_st, 0.99) * 1000.0,
                   t_eval / (double)src.frames * 1000.0);
        }
        scene_clear(&s);
    }
    mocap_body_free(&b);
    free(ref), free(sk), free(srf), free(M);
    mocap_body_source_free(&src);
    mocap_rig_motion_free(&m);
}

// The real project exported by RGB MoCap as an FBX (T-pose rest, the reference frame first, at the origin), imported
// back (RG6) and given its boneco by "Pôr o boneco": the source found under the home, the boneco against RGB MoCap's
// surface with each frame's move (the origin) taken out by the joints.
static void meb_fbx_real(const char* project, const char* kind) {
    char source[1024];
    if (!tl_test_mocap_source(source, sizeof source)) {
        printf("    (sem instalação do RGB MoCap: o FBX fica de fora)\n");
        return;
    }
    // the home with the project: the part of its path before /projects/
    char home[1024];
    snprintf(home, sizeof home, "%s", project);
    for (char* p = home; *p; p++)
        if (*p == '\\') *p = '/';
    char* cut = strstr(home, "/projects/");
    if (!cut) {
        printf("    (o projeto não está numa pasta projects/ do motor: o FBX fica de fora)\n");
        return;
    }
    *cut = 0;
    // the stage runs in the project's own home as it is (mounting it with this build's code would change the code files'
    // dates, and RGB MoCap would take every result made there as old)
    static MocapEngine eng;
    memset(&eng, 0, sizeof eng);
    snprintf(eng.source, sizeof eng.source, "%s", source);
    snprintf(eng.home, sizeof eng.home, "%s", home);
    mocap_engine_code_dir(eng.code, sizeof eng.code);
    bool ok = true;
    char dir[1100], fbx[1200], req[1300], err[600];
    const char* tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s/tlender_boneco", tmp ? tmp : ".");
    tl_make_dirs(dir);
    snprintf(fbx, sizeof fbx, "%s/boneco_t_ref_origem.fbx", dir);
    tl_remove_file(fbx);
    MocapExportOptions o;
    mex_defaults(&o);
    o.prepend_tpose = true, o.place_at_origin = true, o.rest_a = false;
    ok = mex_write_request(project, kind, fbx, &o, req, sizeof req, err, sizeof err);
    const char* eargs[] = { "--project", project, "--output", req };
    static MocapTask task;
    MtState st = ok ? mtask_run(&task, &eng, NULL, 0, mex_stage(&o), eargs, 4, 900) : MT_FAILED;
    mex_cleanup(req, fbx);
    int64_t sz = 0, mt;
    CHECK(st == MT_DONE && tl_file_info(fbx, &sz, &mt), "boneco FBX: exportado pelo RGB MoCap (%s %s)", task.status, err);
    if (st != MT_DONE) return;
    static Scene s;
    scene_init_empty(&s);
    IoImportOptions iopt;
    io_format_defaults(&g_io_fbx, &iopt, NULL);
    IoReport irep;
    ok = fbx_import_file(&s, fbx, &iopt, &irep, err, sizeof err);
    int arm = -1;
    for (int i = 0; ok && i < s.object_count; i++)
        if (s.objects[i].type == OBJ_ARMATURE) arm = i;
    CHECK(ok && arm >= 0, "boneco FBX: reimportado (%s)", err);
    if (arm < 0) {
        scene_clear(&s);
        return;
    }
    char fp[1024], fk[64];
    double t0 = tl_time_seconds();
    int body = mocap_body_attach_imported(&s, arm, home, fp, sizeof fp, fk, sizeof fk, err, sizeof err);
    double dt = tl_time_seconds() - t0;
    char want[1024], got[1024];
    snprintf(want, sizeof want, "%s", project), snprintf(got, sizeof got, "%s", fp);
    for (char* p = want; *p; p++) *p = *p == '\\' ? '/' : *p;
    for (char* p = got; *p; p++) *p = *p == '\\' ? '/' : *p;
    CHECK(body >= 0 && !strcmp(got, want) && !strcmp(fk, kind), "boneco FBX: \"Pôr o boneco\" achou o projeto de origem (%s, %s; %.1f s) %s", fp, fk, dt, err);
    if (body >= 0) {
        static MocapRigMotion m;
        static MocapBodySource src;
        ok = mocap_rig_motion_load(project, kind, &m, err, sizeof err) && mocap_body_source_load(project, kind, &m, &src, err, sizeof err);
        const Armature* a = object_armature_c(&s, &s.objects[arm]);
        int map[52];
        for (int j = 0; ok && j < 52; j++) map[j] = armature_find_bone(a, m.names[j]);
        static MebStats st2;
        memset(&st2, 0, sizeof st2);
        int first = s.frame_start; // the motion (the import leaves the reference frame out of the scene's range)
        float* ref = malloc(sizeof(float) * 3 * (size_t)src.verts);
        for (int f = 0; ok && f < m.frames; f++) {
            anim_evaluate_scene(&s, (float)(first + f));
            scene_update_world(&s);
            scene_evaluate(&s, -1);
            const Mesh* e = object_eval_mesh(&s, &s.objects[body]);
            mat4 ow = object_matrix(&s.objects[body]), aw = object_matrix(&s.objects[arm]);
            float q[156], p[156], R[9], sc, t[3];
            for (int j = 0; j < 52; j++) {
                const mat4* bp = &a->bones[map[j]].pose;
                vec3 h = mat4_mul_point(aw, v3(bp->m[12], bp->m[13], bp->m[14]));
                q[j * 3] = h.x, q[j * 3 + 1] = h.z, q[j * 3 + 2] = -h.y; // RGB MoCap axes
                const float* W = m.world + ((size_t)f * 52 + (size_t)j) * 16;
                p[j * 3] = W[3], p[j * 3 + 1] = W[7], p[j * 3 + 2] = W[11];
            }
            mb_procrustes(p, q, 52, R, &sc, t);
            mocap_body_reference(&src, f, ref);
            for (int v = 0; v < src.verts && v < (int)e->vert_count; v++) {
                vec3 w = mat4_mul_point(ow, e->co[v]);
                float c[3] = { w.x, w.z, -w.y }, y[3];
                const float* r = ref + v * 3;
                for (int k = 0; k < 3; k++) y[k] = sc * (R[k * 3] * r[0] + R[k * 3 + 1] * r[1] + R[k * 3 + 2] * r[2]) + t[k];
                meb_add(&st2, meb_dist(c, y) / sc);
            }
        }
        free(ref);
        printf("  FBX reimportado + Pôr o boneco: pior %.2f mm, média %.3f mm, 99%% abaixo de %.2f mm\n", st2.max * 1000.0,
               st2.n ? st2.sum / (double)st2.n * 1000.0 : 0.0, meb_quantile(&st2, 0.99) * 1000.0);
        CHECK(ok && st2.n > 0 && st2.sum / (double)st2.n < 0.003 && meb_quantile(&st2, 0.99) < 0.010,
              "boneco FBX: o boneco do FBX junto da malha do RGB MoCap (média %.3f mm)", st2.n ? st2.sum / (double)st2.n * 1000.0 : 0.0);
        mocap_body_source_free(&src);
        mocap_rig_motion_free(&m);
    }
    scene_clear(&s);
}

static void test_mocap_engine_body(void) {
    char dir[1024];
    snprintf(dir, sizeof dir, "%s/tests/data/mocap_engine/body", TLENDER_SOURCE_DIR);
    meb_project(dir, "sample", true);
    // a result without the body (the rig sample has no binding): a clear reason, nothing made
    static MocapRigMotion m;
    char err[512];
    snprintf(dir, sizeof dir, "%s/tests/data/mocap_engine/rig", TLENDER_SOURCE_DIR);
    if (mocap_rig_motion_load(dir, "sample", &m, err, sizeof err)) {
        static MocapBodySource src;
        bool ok = mocap_body_source_load(dir, "sample", &m, &src, err, sizeof err);
        CHECK(!ok && err[0], "boneco: resultado sem a malha diz por quê (%s)", err);
        if (ok) mocap_body_source_free(&src);
        mocap_rig_motion_free(&m);
    }
    const char* real = getenv("TLENDER_MOCAP_PROJECT");
    const char* kind = getenv("TLENDER_MOCAP_KIND") ? getenv("TLENDER_MOCAP_KIND") : "corrected_initial";
    if (real && real[0]) {
        meb_project(real, kind, false);
        meb_fbx_real(real, kind);
    }
}
