// MC11 (`tlender_tests mocap-tab`): the Mocap tab without its window.
//   - the QR code: encoded, then read back by a decoder written here from the standard's tables (the function
//     patterns, the format bits, the zig-zag, the blocks and a Reed-Solomon syndrome check), not from the encoder;
//   - the tab's workspace and editor;
//   - the cleanup's span tools on a known motion;
//   - the assistant's six steps on MC4/MC5's bench (mocap_bench/corpo/humano: 4 fixed cameras + the drone, or
//     TLENDER_MOCAP_BENCH): the sync against the truth's clocks, the calibration, the body against the truth (PA-MPJPE),
//     the quality bar, the cleanup, Aplicar onto the skeleton "Mocap Tlender" (its bones where the motion's joints are)
//     and the take saved and read back; one camera alone (MC6's path); the face camera of mocap_bench/completo/estudio.
//   tlender_tests mocap-tab          everything (skips the bench without mocap_bench, the networks without the models)
//   tlender_tests mocap-tab rapido   the QR, the workspace and the span tools only (no bench)
// The networks: TLENDER_MOCAP_MODELS (external/mocap/models of tools/fetch_mocap_models.ps1). Included by test_core.c.
#include "audio.h"
#include "docs.h"
#include "livecap_scene.h"
#include "mocap_wizard.h"
#include "qrcode.h"
#include "workspace.h"

// --- A QR decoder of its own (the check of the encoder) ----------------------------------------------------------------
static const int k_qr_align[11][3] = { { 0 }, { 0 }, { 6, 18, 0 }, { 6, 22, 0 }, { 6, 26, 0 }, { 6, 30, 0 }, { 6, 34, 0 },
                                       { 6, 22, 38 }, { 6, 24, 42 }, { 6, 26, 46 }, { 6, 28, 50 } }; // ISO 18004 annex E

static bool qrt_is_function(int ver, int x, int y) {
    int n = 17 + 4 * ver;
    if ((x < 9 && y < 9) || (x >= n - 8 && y < 9) || (x < 9 && y >= n - 8)) return true; // finders, separators, format
    if (x == 6 || y == 6) return true;                                                     // timing
    if (ver >= 7 && ((x >= n - 11 && x < n - 8 && y < 6) || (y >= n - 11 && y < n - 8 && x < 6))) return true; // version
    int na = ver >= 7 ? 3 : (ver >= 2 ? 2 : 0);
    for (int i = 0; i < na; i++)
        for (int j = 0; j < na; j++) {
            int cx = k_qr_align[ver][i], cy = k_qr_align[ver][j];
            if ((i == 0 && j == 0) || (i == 0 && j == na - 1) || (i == na - 1 && j == 0)) continue;
            if (abs(x - cx) <= 2 && abs(y - cy) <= 2) return true;
        }
    return false;
}

static uint8_t qrt_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    while (b) {
        if (b & 1) r ^= a;
        a = (uint8_t)((a << 1) ^ ((a & 0x80) ? 0x1D : 0));
        b >>= 1;
    }
    return r;
}

static int qrt_bits(const uint8_t* d, int* p, int n) {
    int v = 0;
    for (int z = 0; z < n; z++, (*p)++) v = v << 1 | ((d[*p >> 3] >> (7 - (*p & 7))) & 1);
    return v;
}

// Reads a code: the text into out; false when anything does not check
static bool qrt_decode(const QrCode* q, char* out, size_t cap, int* ecc_out) {
    int n = q->size, ver = (n - 17) / 4;
    if (ver < 1 || ver > 10 || 17 + 4 * ver != n) return false;
    // the format: the first copy, matched against the 32 valid words (fewest bits off)
    int f = 0;
    for (int i = 0; i <= 5; i++) f |= qr_module(q, 8, i) << i;
    f |= qr_module(q, 8, 7) << 6 | qr_module(q, 8, 8) << 7 | qr_module(q, 7, 8) << 8;
    for (int i = 9; i < 15; i++) f |= qr_module(q, 14 - i, 8) << i;
    int best = -1, bd = 99;
    for (int e = 0; e < 4; e++)
        for (int m = 0; m < 8; m++) {
            int d = 0;
            for (unsigned x = (unsigned)(f ^ qr_format_bits(e, m)); x; x &= x - 1) d++;
            if (d < bd) bd = d, best = e * 8 + m;
        }
    if (bd > 3) return false;
    int ecc = best / 8, mask = best % 8;
    if (!qr_module(q, 8, n - 8)) return false; // the dark module
    // the bits in the zig-zag, unmasked
    uint8_t raw[400];
    memset(raw, 0, sizeof raw);
    int bit = 0;
    for (int right = n - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int v = 0; v < n; v++)
            for (int j = 0; j < 2; j++) {
                int x = right - j, y = ((right + 1) & 2) == 0 ? n - 1 - v : v;
                if (qrt_is_function(ver, x, y)) continue;
                bool mb;
                switch (mask) {
                case 0: mb = (x + y) % 2 == 0; break;
                case 1: mb = y % 2 == 0; break;
                case 2: mb = x % 3 == 0; break;
                case 3: mb = (x + y) % 3 == 0; break;
                case 4: mb = (x / 3 + y / 2) % 2 == 0; break;
                case 5: mb = x * y % 2 + x * y % 3 == 0; break;
                case 6: mb = (x * y % 2 + x * y % 3) % 2 == 0; break;
                default: mb = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
                }
                int b = qr_module(q, x, y) ^ mb;
                if (b && bit / 8 < (int)sizeof raw) raw[bit / 8] |= (uint8_t)(0x80 >> (bit % 8));
                bit++;
            }
    }
    // the blocks: de-interleaved, each one's syndromes must be zero
    int total = bit / 8, nb = qr_block_count(ver, ecc), eb = qr_ecc_per_block(ver, ecc);
    int nshort = nb - total % nb, slen = total / nb;
    uint8_t blk[8][160], data[400];
    int bl[8], dn = 0;
    for (int i = 0; i < nb; i++) bl[i] = slen + (i >= nshort);
    int k = 0;
    for (int i = 0; i < slen + 1; i++)
        for (int b = 0; b < nb; b++) {
            int dlen = bl[b] - eb;
            if (i < dlen) blk[b][i] = raw[k++];
        }
    for (int i = 0; i < eb; i++)
        for (int b = 0; b < nb; b++) blk[b][bl[b] - eb + i] = raw[k++];
    for (int b = 0; b < nb; b++) {
        for (int s = 0; s < eb; s++) { // S_s = block(alpha^s), the generator's roots
            uint8_t a = 1;
            for (int t = 0; t < s; t++) a = qrt_mul(a, 2);
            uint8_t acc = 0;
            for (int i = 0; i < bl[b]; i++) acc = (uint8_t)(qrt_mul(acc, a) ^ blk[b][i]);
            if (acc) return false;
        }
        for (int i = 0; i < bl[b] - eb; i++) data[dn++] = blk[b][i];
    }
    if (dn != qr_data_codewords(ver, ecc)) return false;
    // byte mode
    int p = 0;
    int mode = qrt_bits(data, &p, 4);
    if (mode != 4) return false;
    int len = qrt_bits(data, &p, ver <= 9 ? 8 : 16);
    if (len + 1 > (int)cap) return false;
    for (int i = 0; i < len; i++) out[i] = (char)qrt_bits(data, &p, 8);
    out[len] = 0;
    if (ecc_out) *ecc_out = ecc;
    return true;
}

static void test_mocap_tab_qr(void) {
    printf("MC11: o QR code (lido de volta por um decodificador próprio)\n");
    const char* texts[] = { "tlender://mocap?h=192.168.0.10&p=39640", "A", "tlender://mocap?h=10.0.0.2&p=39640",
                            "Mocap Tlender: a aba Mocap, o celular vira câmera do PC pelo Wi-Fi. 0123456789",
                            "tlender://mocap?h=fe80::1c2b:3a4d:5e6f:7081&p=39640&n=PC-DO-ESTUDIO-COM-UM-NOME-LONGO-PARA-PASSAR-DA-VERSAO-SETE-0123456789-0123456789-0123456789" };
    int ok = 0, total = 0, versions = 0;
    for (size_t t = 0; t < sizeof texts / sizeof texts[0]; t++)
        for (int e = 0; e < 4; e++) {
            QrCode q;
            if (!qr_encode_text(texts[t], e, &q)) continue;
            total++;
            char back[400];
            int ecc = -1;
            bool good = qrt_decode(&q, back, sizeof back, &ecc) && strcmp(back, texts[t]) == 0 && ecc >= e;
            ok += good;
            versions |= 1 << q.version;
            if (!good) printf("  falhou: \"%s\" nível %d (versão %d, máscara %d)\n", texts[t], e, q.version, q.mask);
        }
    CHECK(total >= 18 && ok == total, "QR: %d de %d códigos lidos de volta iguais (versões usadas: 0x%x)", ok, total, versions);
    CHECK(versions & (1 << 7 | 1 << 8 | 1 << 9 | 1 << 10), "QR: uma versão >= 7 (com o bloco de versão) também testada");
    QrCode q;
    char big[400];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = 0;
    CHECK(!qr_encode_text(big, QR_ECC_LOW, &q), "QR: texto grande demais recusado");
    qr_encode_text(texts[0], QR_ECC_MEDIUM, &q);
    // a module flipped in each of two blocks' data still reads (here: the syndrome check refuses it, the encoder is
    // what is under test, not error correction)
    QrCode bad = q;
    bad.m[(q.size - 1) * q.size + q.size - 1] ^= 1;
    char back[200];
    CHECK(!qrt_decode(&bad, back, sizeof back, NULL), "QR: um módulo trocado é acusado pela conferência");
    CHECK(q.version <= 4, "QR: o endereço do PC cabe numa versão pequena (versão %d, %d x %d módulos)", q.version, q.size, q.size);
}

// --- The workspace ----------------------------------------------------------------------------------------------------
static void test_mocap_tab_workspace(void) {
    printf("MC11: a aba Mocap\n");
    const WorkspaceTemplate* t = workspace_template_find(WS_MOCAP);
    CHECK(t && strcmp(t->code, "MOCAP") == 0 && t->default_tab, "a aba Mocap entre as de fábrica");
    static WorkspaceList l;
    memset(&l, 0, sizeof l);
    workspace_list_default(&l);
    int i = workspace_find_kind(&l, WS_MOCAP);
    bool has = false;
    for (int n = 0; i >= 0 && n < SCREEN_MAX_NODES; n++)
        if (l.tabs[i].screen.n[n].used && l.tabs[i].screen.n[n].split == SPLIT_NONE && l.tabs[i].screen.n[n].editor == ED_MOCAP) has = true;
    CHECK(i >= 0 && has, "a aba tem o editor do assistente (%s)", editor_type_code(ED_MOCAP));
    CHECK(editor_type_from_code("MOCAP") == ED_MOCAP && strcmp(docs_topic_for_editor(ED_MOCAP, MODE_OBJECT, DOCS_OB_OTHER), "mocap") == 0,
          "o editor tem código e página do manual");
    for (int s = 0; s < MW_STEP_COUNT; s++) CHECK(mw_step_label(s)[0] && mw_step_hint(s)[0], "passo %d com nome e dica", s + 1);
}

// --- The cleanup's span tools -----------------------------------------------------------------------------------------
static void test_mocap_tab_span(void) {
    printf("MC11: corrigir um trecho\n");
    // a skeleton (MC5's FK): the hips walk and bob, the left knee (lower leg) bends; frames 50..60 go bad (jitter)
    MwMotion m;
    mw_motion_alloc(&m, 120, 1.0, 60.0, false);
    mocap_skel_profile_default(&m.profile, 1.75f);
    for (int i = 0; i < m.frames; i++) {
        float* q = &m.rot[(size_t)i * MBJ_COUNT * 4];
        for (int j = 0; j < MBJ_COUNT; j++) q[j * 4] = 1, q[j * 4 + 1] = q[j * 4 + 2] = q[j * 4 + 3] = 0;
        float knee = 0.4f + 0.3f * sinf(0.15f * i) + (i >= 50 && i <= 60 ? (i % 2 ? 0.5f : -0.5f) : 0.0f);
        q[MBJ_L_LOWER_LEG * 4] = cosf(knee * 0.5f), q[MBJ_L_LOWER_LEG * 4 + 1] = sinf(knee * 0.5f);
        float root[3] = { 0.01f * i, 0.0f, 0.95f + 0.03f * sinf(0.2f * i) + (i >= 50 && i <= 60 ? (i % 2 ? 0.1f : -0.1f) : 0.0f) };
        mocap_skel_fk(&m.profile, root, (const float (*)[4])q, &m.joints[(size_t)i * MBJ_COUNT * 3]);
        for (int j = 0; j < MBJ_COUNT; j++) m.conf[(size_t)i * MBJ_COUNT + j] = 1.0f;
    }
    MwMotion b;
    mw_motion_copy(&b, &m);
    CHECK(mwx_fix_span(&b, 1.0 + 48 / 60.0, 1.0 + 62 / 60.0, MWX_FIX_BRIDGE), "ponte sobre o trecho");
    // MC9's bridge: the outside untouched, the inside smooth (no jitter left) and joined to both ends
    float outside = 0, step = 0;
    for (int i = 0; i < m.frames; i++)
        if (i <= 48 || i >= 62)
            for (int k = 0; k < MBJ_COUNT * 3; k++) outside = fmaxf(outside, fabsf(b.joints[(size_t)i * MBJ_COUNT * 3 + k] - m.joints[(size_t)i * MBJ_COUNT * 3 + k]));
    for (int i = 48; i < 62; i++) {
        const float* a = &b.joints[((size_t)i * MBJ_COUNT + MBJ_HIPS) * 3];
        const float* c = &b.joints[((size_t)(i + 1) * MBJ_COUNT + MBJ_HIPS) * 3];
        step = fmaxf(step, fabsf(c[2] - a[2]));
    }
    CHECK(outside < 1e-5f && step < 0.02f, "a ponte não mexe fora do trecho e liga as duas pontas sem salto (%.2g, %.1f cm)", outside,
          step * 100);
    // the cleanup of a span: the rest of the take as it was
    MwxCleanOptions co;
    mwx_clean_defaults(&co);
    MwMotion cl;
    char cerr[128] = "";
    bool cok = mwx_clean(&m, &co, 1.0 + 45 / 60.0, 1.0 + 65 / 60.0, &cl, cerr, sizeof cerr);
    float cout_ = 0;
    for (int i = 0; cok && i < 40; i++)
        for (int k = 0; k < MBJ_COUNT * 3; k++) cout_ = fmaxf(cout_, fabsf(cl.joints[(size_t)i * MBJ_COUNT * 3 + k] - m.joints[(size_t)i * MBJ_COUNT * 3 + k]));
    CHECK(cok && cout_ < 1e-5f, "limpar um trecho (MC9) deixa o resto do take como estava (%s, %.2g)", cok ? mwx_clean_backend() : cerr, cout_);
    if (cok) mw_motion_free(&cl);
    MwMotion c;
    mw_motion_copy(&c, &m);
    mwx_fix_span(&c, 1.0 + 45 / 60.0, 1.0 + 65 / 60.0, MWX_FIX_SMOOTH);
    double jm = mb_jerk(m.joints, m.frames, MBJ_COUNT, 60.0), jc = mb_jerk(c.joints, c.frames, MBJ_COUNT, 60.0);
    CHECK(jc < jm * 0.5, "suavizar o trecho tira a tremedeira (jerk %.0f -> %.0f)", jm, jc);
    float j0[MBJ_COUNT * 3], r0[MBJ_COUNT * 4];
    CHECK(mw_motion_at(&m, 1.5, j0, r0) && fabsf(j0[2] - m.joints[(size_t)30 * MBJ_COUNT * 3 + 2]) < 1e-5f && !mw_motion_at(&m, 0.5, j0, r0),
          "a pose num instante e fora dele");
    mw_motion_free(&m), mw_motion_free(&b), mw_motion_free(&c);
}

// A check that also prints what it measured when it passes (the numbers of the merge note)
#define MTAB_CHECK(cond, ...) do { bool ok_ = (cond); CHECK(ok_, __VA_ARGS__); if (ok_) { printf("  ok: "); printf(__VA_ARGS__); printf("%s", "\n"); } } while (0)

// --- The six steps on the bench ---------------------------------------------------------------------------------------
static bool mtab_exists(const char* p) {
    FILE* f = tl_fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}

// A take time of ours onto the truth's clock, through source `ref` (its local time is the same in both)
static double mtab_to_truth(const MocapSource* ours, const MbSource* truth, double T) {
    double local = (T - ours->sync_offset) / ours->sync_scale;
    return truth->sync_offset + truth->sync_scale * local;
}

// The body's PA-MPJPE (mm) of a motion against the truth, every 2nd frame
static double mtab_pa(const MwMotion* m, const MbTake* truth, const MocapSource* ref, const MbSource* tref, int* used) {
    int n = 0;
    float* a = malloc(sizeof(float) * (size_t)m->frames * MBJ_COUNT * 3);
    float* b = malloc(sizeof(float) * (size_t)m->frames * MBJ_COUNT * 3);
    for (int i = 0; a && b && i < m->frames; i += 2) {
        double t = mtab_to_truth(ref, tref, m->t0 + i / m->rate);
        if (t < 0.2 || t > truth->duration - 0.2) continue;
        bool has[MBJ_COUNT];
        mb_take_joints_at(truth, t, &b[(size_t)n * MBJ_COUNT * 3], has);
        memcpy(&a[(size_t)n * MBJ_COUNT * 3], &m->joints[(size_t)i * MBJ_COUNT * 3], sizeof(float) * MBJ_COUNT * 3);
        n++;
    }
    double r = n ? mb_pa_mpjpe(a, b, n, MBJ_COUNT) * 1000.0 : 1e9; // meters to mm
    free(a), free(b);
    *used = n;
    return r;
}

static void test_mocap_tab_bench(const char* dir) {
    printf("MC11: os seis passos no banco (%s)\n", dir);
    char path[1200], err[512] = "";
    snprintf(path, sizeof path, "%s/verdade.txt", dir);
    static MbTake truth;
    memset(&truth, 0, sizeof truth);
    if (!mtab_exists(path) || !mb_take_read(&truth, dir, "verdade.txt", false, err, sizeof err)) {
        printf("  (pulado: sem o banco em %s; gere com tlender_tests mocap-body gerar)\n", dir);
        return;
    }
    static MocapWizard w;
    mw_init(&w);
    snprintf(w.set.cache_dir, sizeof w.set.cache_dir, "mocap_tab_cache");
    int added = 0;
    for (int i = 0; i < truth.source_count; i++) {
        if (truth.src[i].kind == MB_SRC_FACE || truth.src[i].kind == MB_SRC_FACE_BONES) continue;
        snprintf(path, sizeof path, "%s/%s", dir, truth.src[i].video);
        int k = mw_add_video(&w, path, err, sizeof err);
        if (k >= 0) {
            added++;
            if (truth.src[i].kind == MB_SRC_DRONE) w.src[k].moving = true;
        } else {
            printf("  %s: %s\n", path, err);
        }
    }
    bool thumbs = true;
    for (int i = 0; i < w.take.source_count; i++) thumbs = thumbs && w.src[i].thumb && w.src[i].thumb_w > 0;
    MTAB_CHECK(added >= 2 && thumbs, "Fontes: %d vídeos no take, cada um com a miniatura", added);
    w.set.face = false;
    double t0 = tl_time_seconds();
    bool ok = mw_run(&w, MW_JOB_ANALYZE);
    int body = 0;
    for (int i = 0; i < w.take.source_count; i++) body += w.src[i].analyzed && w.take.sources[i].role == MOCAP_ROLE_BODY;
    MTAB_CHECK(ok && body == added, "Fontes: analisadas em %.1f s, papel sugerido Corpo em %d de %d (%s)", tl_time_seconds() - t0, body, added,
          w.report[MW_STEP_SOURCES]);
    if (!ok) {
        printf("  (o resto pulado: sem as redes do mocap? %s)\n", w.report[MW_STEP_SOURCES]);
        mw_free(&w);
        mb_take_free(&truth);
        return;
    }
    // 2. sync against the truth's clocks (source 0 maps one clock onto the other)
    t0 = tl_time_seconds();
    ok = mw_run(&w, MW_JOB_SYNC);
    int ri = w.sync ? w.sync->reference : 0; // the clocks are compared through the sync's reference
    if (ri < 0 || ri >= w.take.source_count) ri = 0;
    const MocapSource* ref = &w.take.sources[ri];
    const MbSource* tref = NULL;
    for (int k = 0; k < truth.source_count; k++)
        if (strstr(ref->path, truth.src[k].video)) tref = &truth.src[k];
    double worst_frames = 0;
    int linked = 0;
    for (int i = 0; ok && tref && i < w.take.source_count; i++) {
        if (i == ri) continue;
        const MocapSource* s = &w.take.sources[i];
        const MbSource* ts = NULL;
        for (int k = 0; k < truth.source_count; k++)
            if (strstr(s->path, truth.src[k].video)) ts = &truth.src[k];
        if (!ts || (w.sync && !w.sync->linked[i])) continue;
        linked++;
        double tl = 0.5 * (s->frame_count - 1) / s->fps_nominal; // the source's middle
        double ours = mtab_to_truth(ref, tref, s->sync_offset + s->sync_scale * tl), want = ts->sync_offset + ts->sync_scale * tl;
        double fr = fabs(ours - want) * s->fps_nominal;
        if (fr > worst_frames) worst_frames = fr;
        int par = w.sync ? w.sync->parent[i] : -1;
        printf("  %s: %+.2f ms (%s, de %s, confiança %.2f)\n", s->name, (ours - want) * 1000.0, mocap_sync_method_id(s->sync_method),
               par >= 0 ? w.take.sources[par].name : "-", s->sync_confidence);
    }
    MTAB_CHECK(ok && linked == w.take.source_count - 1 && worst_frames < 0.5, "Sincronizar: %d fontes ligadas, pior erro %.2f quadro (%.1f s)",
          linked, worst_frames, tl_time_seconds() - t0);
    if (getenv("TLENDER_MTAB_SYNC_ONLY")) { // studying the sync alone
        mw_free(&w);
        mb_take_free(&truth);
        return;
    }
    // 3. calibration
    t0 = tl_time_seconds();
    ok = mw_run(&w, MW_JOB_CALIB);
    int cams = 0;
    for (int i = 0; i < w.take.source_count; i++) cams += w.cam_ok[i];
    MTAB_CHECK(ok && w.mode == MW_MODE_MULTI && cams >= 3 && w.calib_rms_px < 6.0f, "Calibrar: %d câmeras, erro %.2f px (%.1f s): %s", cams,
          w.calib_rms_px, tl_time_seconds() - t0, w.report[MW_STEP_CALIB]);
    // 4. tracking
    t0 = tl_time_seconds();
    ok = mw_run(&w, MW_JOB_TRACK);
    int used = 0;
    double pa = ok ? mtab_pa(&w.motion, &truth, ref, tref, &used) : 1e9;
    MTAB_CHECK(ok && w.motion.frames > 100 && pa < 60.0, "Rastrear: %d quadros, PA-MPJPE %.1f mm em %d quadros (%.1f s)", w.motion.frames, pa,
          used, tl_time_seconds() - t0);
    int good = 0;
    for (int s = 0; s < w.seg_count; s++)
        if (w.seg[s].level == MW_Q_GOOD) good++;
    double green = 0, all = 0;
    for (int s = 0; s < w.seg_count; s++) {
        all += w.seg[s].t1 - w.seg[s].t0;
        if (w.seg[s].level == MW_Q_GOOD) green += w.seg[s].t1 - w.seg[s].t0;
    }
    MTAB_CHECK(w.seg_count > 0 && green > 0.6 * all, "Rastrear: barra de qualidade com %d trechos, %.0f%% verde", w.seg_count, all > 0 ? 100 * green / all : 0);
    MTAB_CHECK(w.motion.profile.height > 1.5f && w.motion.profile.height < 2.0f, "Rastrear: altura do ator %.2f m", w.motion.profile.height);
    int hands = 0;
    for (int i = 0; w.motion.hand_ok && i < w.motion.frames * 2; i++) hands += w.motion.hand_ok[i];
    printf("  dedos em %d de %d mãos-quadro\n", hands, w.motion.frames * 2);
    // a redo of a step keeps the others: the sync again leaves the tracking stale, not gone
    mw_run(&w, MW_JOB_SYNC);
    MTAB_CHECK(w.state[MW_STEP_TRACK] == MW_STALE && w.motion.frames > 100, "refazer a sincronia deixa o rastreio desatualizado, guardado");
    mw_run(&w, MW_JOB_CALIB);
    mw_run(&w, MW_JOB_TRACK);
    // 5. cleanup
    ok = mw_run(&w, MW_JOB_CLEAN);
    int ucl = 0;
    double pac = ok ? mtab_pa(&w.clean, &truth, ref, tref, &ucl) : 1e9;
    double jm = mb_jerk(w.motion.joints, w.motion.frames, MBJ_COUNT, w.motion.rate), jc = mb_jerk(w.clean.joints, w.clean.frames, MBJ_COUNT, w.clean.rate);
    // MC9 holds the feet in their contacts (the jerk may grow a little where a foot stops): the foot's slide on the floor
    // over the tracked contacts, before and after
    double slide[2] = { 0, 0 };
    int steps = 0;
    for (int i = 0; ok && w.motion.contact && i + 1 < w.motion.frames && i + 1 < w.clean.frames; i++)
        for (int side = 0; side < 2; side++) {
            if (!w.motion.contact[i * 2 + side] || !w.motion.contact[(i + 1) * 2 + side]) continue;
            int jf = side ? MBJ_R_FOOT : MBJ_L_FOOT;
            for (int v = 0; v < 2; v++) {
                const float* jj = v ? w.clean.joints : w.motion.joints;
                const float* a = &jj[((size_t)i * MBJ_COUNT + jf) * 3];
                const float* b = &jj[((size_t)(i + 1) * MBJ_COUNT + jf) * 3];
                slide[v] += sqrt((double)(b[0] - a[0]) * (b[0] - a[0]) + (double)(b[1] - a[1]) * (b[1] - a[1]));
            }
            steps++;
        }
    double slide_m = steps ? slide[0] * 1000.0 / steps : 0, slide_c = steps ? slide[1] * 1000.0 / steps : 0;
    // the jerk against the larger of the tracked one's and the true motion's (the tracking steadied first: MC9's feet
    // held in their contacts add a little where a foot stops, which the tracked motion no longer has)
    double span = truth.frames > 1 ? truth.t[truth.frames - 1] - truth.t[0] : 0;
    double jt = span > 0 ? mb_jerk(truth.joints, truth.frames, truth.joint_count, (truth.frames - 1) / span) : 0;
    MTAB_CHECK(ok && w.clean.frames == w.motion.frames && pac < 65.0 && slide_c <= slide_m * 1.05 + 0.05 && jc <= fmax(jm, jt) * 1.5,
          "Limpar: PA-MPJPE %.1f mm, pé no contato %.2f -> %.2f mm/quadro, jerk %.0f -> %.0f (o real %.0f) (%s)", pac, slide_m, slide_c,
          jm, jc, jt, w.report[MW_STEP_CLEAN]);
    w.clean_span[0] = w.motion.t0 + 1.0, w.clean_span[1] = w.motion.t0 + 1.5;
    ok = mw_run(&w, MW_JOB_CLEAN);
    MTAB_CHECK(ok && w.state[MW_STEP_CLEAN] == MW_DONE && w.clean.frames == w.motion.frames, "Limpar: refazer só um trecho (%s)", w.report[MW_STEP_CLEAN]);
    // 6. Aplicar onto the new skeleton, then the bones where the joints are
    static Scene sc;
    scene_init_empty(&sc);
    MwxApplyOptions ao;
    memset(&ao, 0, sizeof ao);
    ao.body_target = 0, ao.face_target = -1, ao.frame_start = 1;
    snprintf(ao.layer_name, sizeof ao.layer_name, "Mocap teste");
    ok = mw_apply(&w, &sc, &ao, err, sizeof err);
    int skel = w.applied.skeleton_object;
    MTAB_CHECK(ok && skel >= 0 && w.applied.layer >= 0 && w.applied.body_keys > 0 && strncmp(sc.objects[skel].name, "Mocap Tlender", 13) == 0,
          "Aplicar: %s", ok ? w.applied.message : err);
    if (ok && skel >= 0) {
        LiveRig rig;
        livecap_source_find(&sc, skel, &rig);
        Armature* a = object_armature(&sc, &sc.objects[skel]);
        float worst = 0;
        const MwMotion* m = mw_result(&w);
        int frames_checked = 0;
        for (int f = 10; f < w.applied.frames; f += 37) {
            anim_evaluate_scene(&sc, (float)(ao.frame_start + f));
            scene_update_world(&sc);
            float j[MBJ_COUNT * 3];
            if (!mw_motion_at(m, m->t0 + f / (double)sc.fps, j, NULL)) continue;
            static const int check[3][2] = { { MBJ_HIPS, LCB_HIPS }, { MBJ_L_HAND, LCB_LEFT_HAND }, { MBJ_R_FOOT, LCB_RIGHT_FOOT } };
            for (int c = 0; c < 3; c++) {
                int b = rig.bone[check[c][1]];
                if (b < 0) continue;
                vec3 h = bone_pose_head(&a->bones[b]);
                float d = sqrtf((h.x - j[check[c][0] * 3]) * (h.x - j[check[c][0] * 3]) + (h.y - j[check[c][0] * 3 + 1]) * (h.y - j[check[c][0] * 3 + 1]) +
                                (h.z - j[check[c][0] * 3 + 2]) * (h.z - j[check[c][0] * 3 + 2]));
                worst = fmaxf(worst, d);
            }
            frames_checked++;
        }
        MTAB_CHECK(frames_checked > 3 && worst < 0.03f, "Aplicar: os ossos do esqueleto onde o movimento põe as juntas (pior %.1f mm em %d quadros)",
              worst * 1000, frames_checked);
    }
    // the take saved with its results and read back
    snprintf(path, sizeof path, "mocap_tab_take%s", MOCAP_TAKE_EXT);
    ok = mw_save_take(&w, path, err, sizeof err);
    MocapTake back;
    mocap_take_init(&back);
    bool rd = ok && mocap_take_load(&back, path, err, sizeof err);
    int t3d = rd ? mocap_take_find_track(&back, "body3d", -1) : -1, t2d = rd ? mocap_take_find_track(&back, "body133", 0) : -1;
    MTAB_CHECK(rd && back.source_count == w.take.source_count && t3d >= 0 && back.tracks[t3d].frame_count > 100 && t2d >= 0,
          "o take salvo com os resultados e lido de volta (%s)", rd ? path : err);
    mocap_take_free(&back);
    mw_free(&w);
    mb_take_free(&truth);
}

// One camera alone (MC6's path): the body from cam1
static void test_mocap_tab_mono(const char* dir) {
    printf("MC11: uma câmera só (%s/cam1)\n", dir);
    char path[1200], err[512] = "";
    static MbTake truth;
    memset(&truth, 0, sizeof truth);
    snprintf(path, sizeof path, "%s/verdade.txt", dir);
    if (!mtab_exists(path) || !mb_take_read(&truth, dir, "verdade.txt", false, err, sizeof err)) return;
    static MocapWizard w;
    mw_init(&w);
    snprintf(w.set.cache_dir, sizeof w.set.cache_dir, "mocap_tab_cache");
    w.set.face = false;
    snprintf(path, sizeof path, "%s/cam1.mp4", dir);
    if (mw_add_video(&w, path, err, sizeof err) < 0 || !mw_run(&w, MW_JOB_ANALYZE)) {
        printf("  (pulado: %s %s)\n", err, w.report[0]);
        mw_free(&w);
        mb_take_free(&truth);
        return;
    }
    for (int k = 0; k < truth.source_count; k++)
        if (strcmp(truth.src[k].name, "cam1") == 0) w.set.hfov_deg = (float)(2.0 * atan(18.0 / truth.src[k].lens_mm) * 180.0 / 3.14159265);
    double t0 = tl_time_seconds();
    bool ok = mw_run(&w, MW_JOB_SYNC) && mw_run(&w, MW_JOB_CALIB) && w.mode == MW_MODE_MONO && mw_run(&w, MW_JOB_TRACK);
    const MbSource* tref = NULL;
    for (int k = 0; k < truth.source_count; k++)
        if (strcmp(truth.src[k].name, "cam1") == 0) tref = &truth.src[k];
    int used = 0;
    double pa = ok && tref ? mtab_pa(&w.motion, &truth, &w.take.sources[0], tref, &used) : 1e9;
    MTAB_CHECK(ok && pa < 120.0, "uma câmera: PA-MPJPE %.1f mm em %d quadros (%.1f s): %s", pa, used, tl_time_seconds() - t0, w.report[MW_STEP_TRACK]);
    mw_free(&w);
    mb_take_free(&truth);
}

// The face camera of the full bench: the role suggested and the face tracked onto the take
static void test_mocap_tab_face(const char* dir) {
    printf("MC11: a câmera do rosto (%s/rosto)\n", dir);
    char path[1200], err[512] = "";
    static MbTake truth;
    memset(&truth, 0, sizeof truth);
    snprintf(path, sizeof path, "%s/verdade.txt", dir);
    if (!mtab_exists(path) || !mb_take_read(&truth, dir, "verdade.txt", false, err, sizeof err)) {
        printf("  (pulado: sem %s)\n", path);
        return;
    }
    static MocapWizard w;
    mw_init(&w);
    snprintf(w.set.cache_dir, sizeof w.set.cache_dir, "mocap_tab_cache");
    snprintf(path, sizeof path, "%s/rosto.mp4", dir);
    if (mw_add_video(&w, path, err, sizeof err) < 0 || !mw_run(&w, MW_JOB_ANALYZE)) {
        printf("  (pulado: %s %s)\n", err, w.report[0]);
        mw_free(&w);
        mb_take_free(&truth);
        return;
    }
    MTAB_CHECK(w.take.sources[0].role == MOCAP_ROLE_FACE, "o close do rosto sugerido como Rosto (rosto com %.0f%% da altura)", w.src[0].face_frac * 100);
    bool ok = mw_run(&w, MW_JOB_SYNC) && mw_run(&w, MW_JOB_CALIB) && mw_run(&w, MW_JOB_TRACK);
    const MbSource* ts = NULL;
    for (int k = 0; k < truth.source_count; k++)
        if (strcmp(truth.src[k].name, "rosto") == 0) ts = &truth.src[k];
    // The bench's mannequin face is a painted sphere, far from the faces the network learned (MC7 measures it on a
    // realistic head): what the tab is checked for here is the face put on the take's clock, by how the tracked jawOpen
    // follows the truth's (correlation, and its best lag within +-0.3 s near 0).
    int jaw = 0;
    for (int c = 0; c < 52; c++)
        if (strcmp(face_arkit_name(c), "jawOpen") == 0) jaw = c;
    double mae = 0, best_r = -2;
    int n = 0, okf = 0, best_lag = 99;
    for (int i = 0; ok && ts && i < w.face.frames; i++) {
        if (!w.face.ok[i]) continue;
        okf++;
        double T = mtab_to_truth(&w.take.sources[0], ts, w.face.t0 + i / w.face.rate);
        if (T < 0.1 || T > truth.duration - 0.1) continue;
        float tv[MB_FACE_COUNT];
        mb_take_face_at(&truth, T, tv);
        for (int c = 0; c < MB_FACE_COUNT; c++) mae += fabs(tv[c] - w.face.arkit[(size_t)i * 52 + c]);
        n++;
    }
    mae = n ? mae / (n * (double)MB_FACE_COUNT) : 1;
    int lag_max = (int)(0.3 * w.face.rate);
    for (int lag = -lag_max; ok && ts && lag <= lag_max; lag++) {
        double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
        int m = 0;
        for (int i = 0; i < w.face.frames; i++) {
            int k = i + lag;
            if (k < 0 || k >= w.face.frames || !w.face.ok[k]) continue;
            double T = mtab_to_truth(&w.take.sources[0], ts, w.face.t0 + i / w.face.rate);
            if (T < 0.1 || T > truth.duration - 0.1) continue;
            float tv[MB_FACE_COUNT];
            mb_take_face_at(&truth, T, tv);
            double x = tv[jaw], y = w.face.arkit[(size_t)k * 52 + jaw];
            sx += x, sy += y, sxx += x * x, syy += y * y, sxy += x * y, m++;
        }
        if (m < 20) continue;
        double cov = sxy / m - sx / m * sy / m, vx = sxx / m - sx / m * sx / m, vy = syy / m - sy / m * sy / m;
        double r = vx > 0 && vy > 0 ? cov / sqrt(vx * vy) : 0;
        if (r > best_r) best_r = r, best_lag = lag;
    }
    double r0 = best_r;
    printf("  rosto: %d de %d quadros, jawOpen r = %.2f no atraso %+d quadro(s), erro médio das 52 %.3f\n", okf, w.face.frames, r0, best_lag, mae);
    MTAB_CHECK(ok && w.mode == MW_MODE_FACE_ONLY && okf > w.face.frames / 2 && r0 > 0.4 && abs(best_lag) <= 1,
          "o rosto no relógio do take: %d de %d quadros, jawOpen acompanha a verdade (r %.2f, atraso %d quadro) (%s)", okf, w.face.frames, r0,
          best_lag, w.report[MW_STEP_TRACK]);
    mw_free(&w);
    mb_take_free(&truth);
}

// TLENDER_MTAB_DIAG=1: each video's own sound against its WAV (the AAC's priming)
static void test_mocap_tab_diag(const char* dir) {
    const char* names[] = { "cam0", "cam1", "cam2", "cam3", "drone" };
    for (int i = 0; i < 5; i++) {
        char a[1200], b[1200], err[256];
        snprintf(a, sizeof a, "%s/%s.mp4", dir, names[i]);
        snprintf(b, sizeof b, "%s/%s.wav", dir, names[i]);
        AudioPcm pa = { 0 }, pb = { 0 };
        if (!audio_decode_file(a, &pa, err, sizeof err) || !audio_decode_file(b, &pb, err, sizeof err)) continue;
        // the lag of a behind b by brute force over +-100 ms on the first 3 s (mono, channel 0)
        int R = pa.rate, best = 0;
        double bv = -1e30;
        for (int lag = -R / 10; lag <= R / 10; lag++) {
            double acc = 0;
            for (int k = R / 5; k < 3 * R && k + lag < pa.frames && k < pb.frames; k += 2)
                if (k + lag >= 0) acc += (double)pa.data[(k + lag) * pa.channels] * pb.data[k * pb.channels];
            if (acc > bv) bv = acc, best = lag;
        }
        printf("  %s: o som do vídeo (%s, %d Hz) atrasado %+d amostras (%.2f ms) do WAV\n", names[i], pa.codec, R, best, 1000.0 * best / R);
        audio_pcm_free(&pa), audio_pcm_free(&pb);
    }
}

static void test_mocap_tab_all(bool quick) {
    test_mocap_tab_qr();
    test_mocap_tab_workspace();
    test_mocap_tab_span();
    if (quick) return;
    const char* bench = getenv("TLENDER_MOCAP_BENCH");
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", bench ? bench : "mocap_bench/corpo/humano");
    if (getenv("TLENDER_MTAB_DIAG")) {
        test_mocap_tab_diag(dir);
        return;
    }
    const char* only = getenv("TLENDER_MTAB_ONLY"); // "bench", "mono", "face": one part
    if (!only || strcmp(only, "bench") == 0) test_mocap_tab_bench(dir);
    if (!only || strcmp(only, "mono") == 0) test_mocap_tab_mono(dir);
    if (only && strcmp(only, "face") != 0) return;
    const char* full = getenv("TLENDER_MOCAP_BENCH_FULL");
    test_mocap_tab_face(full ? full : "mocap_bench/completo/estudio");
}
