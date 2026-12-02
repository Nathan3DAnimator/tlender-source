// Plan item I16 (`tlender_tests lipsync`): the lip sync engine (lipsync.h). The spelling rules of Brazilian Portuguese
// on a list of words; the placement of the phonemes on four sentences spoken by the Windows pt-BR voice, against the
// times that voice reports for its own phonemes (tests/data/lipsync, made by tools/sapi_fala.ps1); the keys.
// Included by test_core.c after test_poseinterp.c.
#include "audio.h"
#include "lipsync.h"

static void ls_phones(const char* text, char* out, size_t cap) {
    LipUnit u[256];
    int n = lipsync_g2p(text, u, 256);
    out[0] = '\0';
    for (int i = 0; i < n; i++) {
        if (u[i].phone == LP_SIL) continue;
        size_t len = strlen(out);
        snprintf(out + len, cap - len, "%s%s", len ? " " : "", lip_phone_name(u[i].phone));
    }
}

static void test_lipsync_g2p(void) {
    printf("I16: do texto aos fonemas (regras do português do Brasil)\n");
    static const struct {
        const char* word;
        const char* phones;
    } k[] = {
        { "rato", "rr a t u" },         { "carro", "k a rr u" },          { "caro", "k a r u" },           { "mar", "m a rr" },
        { "casa", "k a z a" },          { "massa", "m a s a" },           { "chuva", "sh u v a" },         { "filho", "f i lh u" },
        { "banho", "b a nh u" },        { "quero", "k e r u" },           { "quando", "k w an d u" },      { "guerra", "g e rr a" },
        { "água", "a g w a" },          { "gente", "zh en tch i" },       { "dia", "dj i a" },             { "tia", "tch i a" },
        { "leite", "l e j tch i" },     { "cidade", "s i d a dj i" },     { "pão", "p an w" },             { "mãe", "m an j" },
        { "também", "t an b en j" },    { "falam", "f a l an w" },        { "Brasil", "b r a z i w" },     { "alto", "a w t u" },
        { "exame", "e z a m i" },       { "caixa", "k a j sh a" },        { "texto", "t e s t u" },        { "feliz", "f e l i s" },
        { "roeu", "rr o e w" },         { "muito", "m u j t u" },         { "coração", "k o r a s an w" }, { "homem", "o m en j" },
        { "o", "u" },                   { "e", "i" },                     { "os", "u s" },                 { "de", "dj i" },
        { "bom", "b on" },              { "um", "un" },                   { "saída", "s a i d a" },        { "país", "p a i s" },
    };
    int bad = 0;
    char first_bad[160] = "";
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        char got[160];
        ls_phones(k[i].word, got, sizeof got);
        if (strcmp(got, k[i].phones) != 0) {
            if (!bad) snprintf(first_bad, sizeof first_bad, "%s: \"%s\" e não \"%s\"", k[i].word, got, k[i].phones);
            bad++;
        }
    }
    CHECK(bad == 0, "%d palavras viram os fonemas esperados (%d erradas%s%s)", (int)(sizeof k / sizeof k[0]), bad, bad ? ": " : "", first_bad);
    LipUnit u[64];
    int n = lipsync_g2p("Oi, tudo bem? Sim.", u, 64);
    int pauses = 0, words = 0, stressed = 0;
    for (int i = 0; i < n; i++) pauses += u[i].phone == LP_SIL, words += u[i].word_start, stressed += u[i].stressed;
    CHECK(n > 0 && u[0].phone == LP_SIL && u[n - 1].phone == LP_SIL && pauses == 4 && words == 4 && stressed == 4,
          "pontuação vira pausa (%d pausas com o começo e o fim), %d palavras, uma vogal tônica por palavra (%d)", pauses, words, stressed);
    CHECK(lipsync_g2p("123 !!! ...", u, 64) == 1, "texto sem letras: só a pausa");
    CHECK(lip_phone_viseme(LP_P) == LIP_PP && lip_phone_viseme(LP_M) == LIP_PP && lip_phone_viseme(LP_F) == LIP_FF && lip_phone_viseme(LP_AN) == LIP_AA &&
              lip_phone_viseme(LP_W) == LIP_OU && lip_phone_viseme(LP_TCH) == LIP_CH && strcmp(lip_viseme_name(LIP_OU), "ou") == 0,
          "os fonemas caem nos 15 visemas (p, b, m: PP; f, v: FF; a, ã: aa; u, w: ou; tch: CH)");
    LipArkit ak[8];
    int na = lip_viseme_arkit(LIP_AA, ak, 8);
    CHECK(na >= 1 && strcmp(ak[0].name, "jawOpen") == 0 && lip_viseme_arkit(LIP_SIL, ak, 8) == 0 && lip_viseme_arkit(LIP_PP, ak, 8) >= 2,
          "cada visema tem a sua mistura de shapes ARKit (aa abre o queixo; sil não tem nenhuma)");
}

// The reference voice's phoneme symbols as visemes (-1: a mark to skip, as the tilde that follows a nasal vowel)
static int ls_ref_viseme(const char* sym) {
    static const struct {
        const char* s;
        int v;
    } k[] = {
        { "a", LIP_AA },  { "e", LIP_E },   { "\xC9\x9B", LIP_E }, { "i", LIP_IH },  { "o", LIP_OH },  { "\xC9\x94", LIP_OH }, { "u", LIP_OU },
        { "j", LIP_IH },  { "w", LIP_OU },  { "p", LIP_PP },       { "b", LIP_PP },  { "m", LIP_PP },  { "f", LIP_FF },        { "v", LIP_FF },
        { "t", LIP_DD },  { "d", LIP_DD },  { "l", LIP_DD },       { "n", LIP_NN },  { "\xC9\xB2", LIP_NN }, { "k", LIP_KK },  { "g", LIP_KK },
        { "s", LIP_SS },  { "z", LIP_SS },  { "\xCA\x83", LIP_CH }, { "\xCA\x92", LIP_CH }, { "\xCA\xA7", LIP_CH }, { "\xCA\xA4", LIP_CH },
        { "\xCA\x8E", LIP_DD }, { "\xC9\xBE", LIP_RR }, { "x", LIP_RR }, { "r", LIP_RR }, { "h", LIP_RR }, { "\xC9\x90", LIP_AA }, { "\xC9\x99", LIP_E },
        { "\xC9\xAA", LIP_IH }, { "\xCA\x8A", LIP_OU }, { "\xC9\x92", LIP_OH },
    };
    if (!sym[0] || sym[0] == 0x04) return LIP_SIL; // nothing, or the voice's mark of a word boundary
    if ((unsigned char)sym[0] == 0xCC) return -1; // a combining mark alone
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        if (strncmp(sym, k[i].s, strlen(k[i].s)) == 0 && (strlen(sym) == strlen(k[i].s) || (unsigned char)sym[strlen(k[i].s)] == 0xCC)) return k[i].v;
    return -2;
}

typedef struct LsRef {
    float t0, t1;
    int viseme;
} LsRef;

static int ls_ref_cmp(const void* a, const void* b) {
    float x = ((const LsRef*)a)->t0, y = ((const LsRef*)b)->t0;
    return x < y ? -1 : x > y ? 1 : 0;
}

static int ls_float_cmp(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

typedef struct LsResult {
    int ref, mine, matched, unknown;
    float mean, median, p90, within40, bias;
    double ms;
    float seconds;
} LsResult;

static bool ls_sentence(const char* name, LsResult* r, float* errs_all, int* errs_n, int errs_cap) {
    memset(r, 0, sizeof *r);
    char path[512], text[512] = "";
    snprintf(path, sizeof path, "%s/tests/data/lipsync/%s.txt", TLENDER_SOURCE_DIR, name);
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    static LsRef ref[512];
    int nr = 0;
    char line[600];
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (strncmp(line, "text ", 5) == 0) snprintf(text, sizeof text, "%s", line + 5);
        int a = 0, d = 0, used = 0;
        if (sscanf(line, "ph %d %d %n", &a, &d, &used) >= 2 && nr < 512) {
            int v = ls_ref_viseme(used ? line + used : "");
            if (v == -1) continue;
            if (v == -2) r->unknown++, v = LIP_SIL;
            ref[nr].t0 = (float)a / 1000.0f, ref[nr].t1 = (float)(a + d) / 1000.0f, ref[nr].viseme = v, nr++;
        }
    }
    fclose(f);
    qsort(ref, (size_t)nr, sizeof *ref, ls_ref_cmp);
    int w = 0;
    for (int i = 0; i < nr; i++)
        if (ref[i].viseme != LIP_SIL) ref[w++] = ref[i];
    nr = w;
    snprintf(path, sizeof path, "%s/tests/data/lipsync/%s.wav", TLENDER_SOURCE_DIR, name);
    AudioPcm pcm;
    char err[128] = "";
    if (!audio_decode_file(path, &pcm, err, sizeof err)) return false;
    float* mono = malloc(sizeof *mono * (size_t)pcm.frames);
    for (int64_t i = 0; i < pcm.frames; i++) {
        float s = 0.0f;
        for (int c = 0; c < pcm.channels; c++) s += pcm.data[i * pcm.channels + c];
        mono[i] = s / (float)pcm.channels;
    }
    static LipUnit units[512];
    static LipSegment seg[512];
    int n = lipsync_g2p(text, units, 512);
    double t0 = tl_time_seconds();
    bool ok = lipsync_align(mono, pcm.frames, pcm.rate, units, n, seg);
    r->ms = (tl_time_seconds() - t0) * 1000.0;
    r->seconds = (float)pcm.frames / (float)pcm.rate;
    free(mono);
    audio_pcm_free(&pcm);
    if (!ok) return false;
    static LipSegment mine[512];
    int nm = 0;
    for (int i = 0; i < n; i++)
        if (seg[i].phone != LP_SIL) mine[nm++] = seg[i];
    r->ref = nr, r->mine = nm;
    // pair the two sequences by their visemes (the longest common subsequence), then compare the starts of the pairs
    static uint16_t lcs[513][513];
    for (int i = nr; i >= 0; i--)
        for (int j = nm; j >= 0; j--) {
            if (i == nr || j == nm) lcs[i][j] = 0;
            else if (ref[i].viseme == lip_phone_viseme(mine[j].phone)) lcs[i][j] = (uint16_t)(lcs[i + 1][j + 1] + 1);
            else lcs[i][j] = lcs[i + 1][j] > lcs[i][j + 1] ? lcs[i + 1][j] : lcs[i][j + 1];
        }
    static float errs[512];
    int ne = 0;
    float sum = 0.0f, signed_sum = 0.0f;
    int in40 = 0;
    for (int i = 0, j = 0; i < nr && j < nm;) {
        if (ref[i].viseme == lip_phone_viseme(mine[j].phone)) {
            float e = mine[j].t0 - ref[i].t0;
            errs[ne++] = fabsf(e);
            if (*errs_n < errs_cap) errs_all[(*errs_n)++] = fabsf(e);
            sum += fabsf(e), signed_sum += e;
            in40 += fabsf(e) <= 0.040f;
            i++, j++;
        } else if (lcs[i + 1][j] >= lcs[i][j + 1]) i++;
        else j++;
    }
    r->matched = ne;
    if (ne) {
        qsort(errs, (size_t)ne, sizeof *errs, ls_float_cmp);
        r->mean = sum / (float)ne, r->bias = signed_sum / (float)ne;
        r->median = errs[ne / 2], r->p90 = errs[(int)((float)ne * 0.9f)];
        r->within40 = (float)in40 / (float)ne;
    }
    return true;
}

static void test_lipsync_align(void) {
    printf("I16: fonemas colocados no áudio, contra os tempos da própria voz de referência (Windows pt-BR)\n");
    static const char* const names[4] = { "frase1", "frase2", "frase3", "frase4" };
    static float all[2048];
    int na = 0, total_ref = 0, total_match = 0, loaded = 0;
    float worst_mean = 0.0f;
    for (int k = 0; k < 4; k++) {
        LsResult r;
        if (!ls_sentence(names[k], &r, all, &na, 2048)) {
            printf("  %s: não abriu\n", names[k]);
            continue;
        }
        loaded++;
        total_ref += r.ref, total_match += r.matched;
        worst_mean = fmaxf(worst_mean, r.mean);
        printf("  medida: %s (%.2f s): %d fonemas da voz, %d do texto, %d casados; início com erro médio %.0f ms, mediano %.0f ms, 90%% até %.0f ms, %.0f%% até 40 ms; "
               "viés %+.0f ms; alinhado em %.1f ms%s\n",
               names[k], r.seconds, r.ref, r.mine, r.matched, r.mean * 1000.0f, r.median * 1000.0f, r.p90 * 1000.0f, r.within40 * 100.0f, r.bias * 1000.0f, r.ms,
               r.unknown ? " (símbolos da voz não reconhecidos)" : "");
    }
    float mean = 0.0f, in40 = 0.0f, in80 = 0.0f;
    for (int i = 0; i < na; i++) mean += all[i], in40 += all[i] <= 0.040f, in80 += all[i] <= 0.080f;
    if (na) mean /= (float)na, in40 /= (float)na, in80 /= (float)na;
    qsort(all, (size_t)na, sizeof *all, ls_float_cmp);
    float median = na ? all[na / 2] : 0.0f, p90 = na ? all[(int)((float)na * 0.9f)] : 0.0f;
    printf("  medida: as 4 frases juntas: %d de %d fonemas casados (%.0f%%); erro médio %.0f ms, mediano %.0f ms, 90%% até %.0f ms; %.0f%% até 40 ms (um quadro a 24 qps: "
           "42 ms), %.0f%% até 80 ms\n",
           total_match, total_ref, total_ref ? 100.0f * (float)total_match / (float)total_ref : 0.0f, mean * 1000.0f, median * 1000.0f, p90 * 1000.0f, in40 * 100.0f,
           in80 * 100.0f);
    CHECK(loaded == 4 && total_ref > 100 && (float)total_match >= 0.9f * (float)total_ref,
          "o texto dá os mesmos visemas da voz em %d de %d fonemas (as regras de pronúncia concordam com a voz)", total_match, total_ref);
    CHECK(na > 100 && mean < 0.045f && median < 0.035f && in80 > 0.85f,
          "os visemas começam onde a voz diz: erro médio %.0f ms, mediano %.0f ms, %.0f%% até 80 ms", mean * 1000.0f, median * 1000.0f, in80 * 100.0f);
    CHECK(worst_mean < 0.070f, "nenhuma frase fica longe (a pior tem erro médio de %.0f ms)", worst_mean * 1000.0f);
}

static void test_lipsync_tracks(void) {
    printf("I16: dos fonemas às keys dos visemas\n");
    // "mapa": m a p a, placed by hand
    LipSegment seg[6] = {
        { LP_SIL, 0, 0, 0.00f, 0.10f, 0.0f }, { LP_M, 0, 1, 0.10f, 0.18f, 0.5f }, { LP_A, 0, 2, 0.18f, 0.30f, 1.0f },
        { LP_P, 0, 3, 0.30f, 0.38f, 0.1f },   { LP_A, 0, 4, 0.38f, 0.52f, 0.8f }, { LP_SIL, 0, 5, 0.52f, 0.80f, 0.0f },
    };
    LipTracks tr;
    bool ok = lipsync_tracks(seg, 6, 1.0f, 1.0f / 24.0f, &tr);
    int used = 0, total = 0;
    for (int v = 0; v < LIP_VISEME_COUNT; v++) used += tr.count[v] > 0, total += tr.count[v];
    // PP: closed from the start of each of m and p; aa: open in the middle of each a, 0 in the middle of the p between
    float pp_at_m = -1.0f, pp_at_p = -1.0f, aa_first = -1.0f, aa_mid = -1.0f;
    for (int i = 0; i < tr.count[LIP_PP]; i++) {
        if (fabsf(tr.keys[LIP_PP][i].t - 0.10f) < 0.03f) pp_at_m = tr.keys[LIP_PP][i].v;
        if (fabsf(tr.keys[LIP_PP][i].t - 0.30f) < 0.03f) pp_at_p = tr.keys[LIP_PP][i].v;
    }
    for (int i = 0; i < tr.count[LIP_AA]; i++) {
        if (fabsf(tr.keys[LIP_AA][i].t - 0.24f) < 0.021f) aa_first = tr.keys[LIP_AA][i].v;
        if (fabsf(tr.keys[LIP_AA][i].t - 0.34f) < 0.021f) aa_mid = tr.keys[LIP_AA][i].v;
    }
    bool sorted = true, range = true;
    for (int v = 0; v < LIP_VISEME_COUNT; v++)
        for (int i = 0; i < tr.count[v]; i++) {
            if (i > 0 && tr.keys[v][i].t - tr.keys[v][i - 1].t < 1.0f / 24.0f - 1e-5f) sorted = false;
            if (tr.keys[v][i].v < 0.0f || tr.keys[v][i].v > 1.0f) range = false;
        }
    CHECK(ok && used == 2 && tr.count[LIP_SIL] == 0 && fabsf(pp_at_m - 1.0f) < 1e-6f && fabsf(pp_at_p - 1.0f) < 1e-6f && aa_first > 0.9f && aa_mid == 0.0f && sorted && range,
          "\"mapa\": 2 visemas com %d keys; os lábios fecham no começo do m e do p (%.2f, %.2f); o a abre no meio dele (%.2f) e fecha no meio do p (%.2f); keys a pelo "
          "menos um quadro uma da outra",
          total, pp_at_m, pp_at_p, aa_first, aa_mid);
    lipsync_tracks_free(&tr);
    // strength scales the values
    ok = lipsync_tracks(seg, 6, 0.5f, 0.0f, &tr);
    float top = 0.0f;
    for (int v = 0; v < LIP_VISEME_COUNT; v++)
        for (int i = 0; i < tr.count[v]; i++) top = fmaxf(top, tr.keys[v][i].v);
    CHECK(ok && fabsf(top - 0.5f) < 1e-6f, "força 0,5: o maior valor é %.2f", top);
    lipsync_tracks_free(&tr);
    // a sound too short for the text is refused
    LipUnit u[64];
    int n = lipsync_g2p("uma frase comprida demais para um som tão curto", u, 64);
    float* tiny = calloc(1600, sizeof *tiny);
    LipSegment out[64];
    CHECK(!lipsync_align(tiny, 1600, 16000, u, n, out) && !lipsync_align(NULL, 0, 16000, u, n, out), "som curto demais para o texto: recusado");
    free(tiny);
}

static void test_lipsync_all(void) {
    test_lipsync_g2p();
    test_lipsync_align();
    test_lipsync_tracks();
}
