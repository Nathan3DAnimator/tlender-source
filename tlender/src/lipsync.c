// Automatic lip sync in Portuguese (lipsync.h; plan item I16).
#include "lipsync.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"

// --- Names and visemes -------------------------------------------------------------------------------------------

static const char* const k_viseme_names[LIP_VISEME_COUNT] = { "sil", "PP", "FF", "TH", "DD", "kk", "CH", "SS", "nn", "RR", "aa", "E", "ih", "oh", "ou" };
static const char* const k_phone_names[LP_COUNT] = { "sil", "a",  "e", "i", "o", "u", "an", "en", "in", "on", "un", "j", "w", "p", "b", "t", "d",
                                                     "k",   "g",  "tch", "dj", "f", "v", "s", "z", "sh", "zh", "m", "n", "nh", "l", "lh", "r", "rr" };
static const uint8_t k_phone_viseme[LP_COUNT] = {
    LIP_SIL, LIP_AA, LIP_E, LIP_IH, LIP_OH, LIP_OU, LIP_AA, LIP_E, LIP_IH, LIP_OH, LIP_OU, LIP_IH, LIP_OU, LIP_PP, LIP_PP, LIP_DD, LIP_DD,
    LIP_KK,  LIP_KK, LIP_CH, LIP_CH, LIP_FF, LIP_FF, LIP_SS, LIP_SS, LIP_CH, LIP_CH, LIP_PP, LIP_NN, LIP_NN, LIP_DD, LIP_DD, LIP_RR, LIP_RR,
};

const char* lip_viseme_name(int v) { return v >= 0 && v < LIP_VISEME_COUNT ? k_viseme_names[v] : ""; }
const char* lip_phone_name(int p) { return p >= 0 && p < LP_COUNT ? k_phone_names[p] : ""; }
int lip_phone_viseme(int p) { return p >= 0 && p < LP_COUNT ? k_phone_viseme[p] : LIP_SIL; }

static bool phone_is_vowel(int p) { return p >= LP_A && p <= LP_UN; }

int lip_viseme_arkit(int viseme, LipArkit* out, int cap) {
    // The mouth of each viseme as amounts of ARKit shapes (this module's own table, by the look of each sound)
    static const struct {
        uint8_t v;
        const char* name;
        float w;
    } k[] = {
        { LIP_PP, "mouthClose", 0.35f },      { LIP_PP, "mouthPressLeft", 0.6f },    { LIP_PP, "mouthPressRight", 0.6f },
        { LIP_FF, "mouthRollLower", 0.6f },   { LIP_FF, "mouthUpperUpLeft", 0.3f },  { LIP_FF, "mouthUpperUpRight", 0.3f }, { LIP_FF, "jawOpen", 0.05f },
        { LIP_TH, "jawOpen", 0.15f },         { LIP_TH, "tongueOut", 0.4f },
        { LIP_DD, "jawOpen", 0.15f },         { LIP_DD, "mouthUpperUpLeft", 0.15f }, { LIP_DD, "mouthUpperUpRight", 0.15f },
        { LIP_KK, "jawOpen", 0.2f },
        { LIP_CH, "mouthFunnel", 0.5f },      { LIP_CH, "mouthPucker", 0.2f },       { LIP_CH, "jawOpen", 0.12f },
        { LIP_SS, "mouthStretchLeft", 0.4f }, { LIP_SS, "mouthStretchRight", 0.4f }, { LIP_SS, "jawOpen", 0.05f },
        { LIP_NN, "jawOpen", 0.1f },          { LIP_NN, "mouthUpperUpLeft", 0.1f },  { LIP_NN, "mouthUpperUpRight", 0.1f },
        { LIP_RR, "mouthFunnel", 0.3f },      { LIP_RR, "jawOpen", 0.15f },
        { LIP_AA, "jawOpen", 0.6f },          { LIP_AA, "mouthLowerDownLeft", 0.2f }, { LIP_AA, "mouthLowerDownRight", 0.2f },
        { LIP_E, "jawOpen", 0.3f },           { LIP_E, "mouthStretchLeft", 0.35f },  { LIP_E, "mouthStretchRight", 0.35f },
        { LIP_IH, "jawOpen", 0.12f },         { LIP_IH, "mouthSmileLeft", 0.4f },    { LIP_IH, "mouthSmileRight", 0.4f },
        { LIP_OH, "jawOpen", 0.4f },          { LIP_OH, "mouthFunnel", 0.6f },
        { LIP_OU, "mouthPucker", 0.8f },      { LIP_OU, "jawOpen", 0.1f },
    };
    int n = 0;
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        if (k[i].v == viseme && n < cap) out[n].name = k[i].name, out[n].weight = k[i].w, n++;
    return n;
}

// --- Text to phonemes (Brazilian Portuguese) ---------------------------------------------------------------------

typedef struct Let {
    char c;      // 'a'..'z'; 'C' is c with cedilla
    uint8_t acc; // 1 acute / circumflex / grave (a stress mark), 2 tilde
    int at;      // byte offset in the text
} Let;

static bool is_vowel(char c) { return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' || c == 'y'; }

// One UTF-8 character as a letter (false: not a letter). *len: its bytes.
static bool read_letter(const unsigned char* s, Let* out, int* len) {
    unsigned c = s[0];
    *len = 1;
    out->acc = 0;
    if (c < 0x80) {
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c < 'a' || c > 'z') return false;
        out->c = (char)c;
        return true;
    }
    if ((c & 0xE0) == 0xC0 && s[1]) {
        unsigned cp = ((c & 0x1F) << 6) | (s[1] & 0x3F);
        *len = 2;
        if (cp >= 0xC0 && cp <= 0xDE) cp += 32; // capitals of Latin-1
        switch (cp) {
        case 0xE0: out->c = 'a', out->acc = 1; return true; // à
        case 0xE1: case 0xE2: out->c = 'a', out->acc = 1; return true; // á â
        case 0xE3: out->c = 'a', out->acc = 2; return true; // ã
        case 0xE7: out->c = 'C'; return true;               // ç
        case 0xE9: case 0xEA: case 0xE8: out->c = 'e', out->acc = 1; return true;
        case 0xED: case 0xEC: out->c = 'i', out->acc = 1; return true;
        case 0xF3: case 0xF4: case 0xF2: out->c = 'o', out->acc = 1; return true;
        case 0xF5: out->c = 'o', out->acc = 2; return true; // õ
        case 0xFA: case 0xF9: case 0xFC: out->c = 'u', out->acc = cp == 0xFC ? 0 : 1; return true;
        case 0xF1: out->c = 'n'; return true;               // ñ in a borrowed name
        default: return false;
        }
    }
    if ((c & 0xF0) == 0xE0) *len = s[1] && s[2] ? 3 : 1;
    else if ((c & 0xF8) == 0xF0) *len = s[1] && s[2] && s[3] ? 4 : 1;
    return false;
}

typedef struct G2p {
    LipUnit* out;
    int cap, n;
} G2p;

static void emit(G2p* g, int phone, int at, bool word_start, bool stressed) {
    if (g->n >= g->cap) return;
    if (phone == LP_SIL && g->n > 0 && g->out[g->n - 1].phone == LP_SIL) return; // one pause is enough
    LipUnit* u = &g->out[g->n++];
    u->phone = (uint8_t)phone;
    u->word_start = word_start;
    u->stressed = stressed;
    u->text_at = at;
}

// The vowels of a word that carry a syllable (the others are glides or silent), then the stressed one
static void word_nuclei(const Let* w, int n, bool* nuc, int* stress) {
    for (int i = 0; i < n; i++) {
        char c = w[i].c;
        nuc[i] = false;
        if (!is_vowel(c)) continue;
        nuc[i] = true;
        char p = i > 0 ? w[i - 1].c : 0, nx = i + 1 < n ? w[i + 1].c : 0, nx2 = i + 2 < n ? w[i + 2].c : 0;
        if (c == 'u' && p == 'q' && is_vowel(nx)) nuc[i] = false;                       // quando, quero
        else if (c == 'u' && p == 'g' && (nx == 'e' || nx == 'i' || nx == 'a' || nx == 'o')) nuc[i] = false; // guerra, água
        else if ((c == 'i' || c == 'u') && !w[i].acc && i > 0 && nuc[i - 1] && w[i - 1].c != c) {
            // pai, mau, rei, roeu: the second vowel glides, unless it closes its own syllable (ruim, juiz, cair, rainha)
            bool own = (nx == 'n' && nx2 == 'h') || ((nx == 'l' || nx == 'r' || nx == 'z' || nx == 'm' || nx == 'n') && (i + 2 == n || !is_vowel(nx2)));
            if (!own) nuc[i] = false;
        } else if ((c == 'o' || c == 'e') && !w[i].acc && i > 0 && w[i - 1].acc == 2) nuc[i] = false; // ão, õe, ãe
    }
    int count = 0, last = -1, pen = -1;
    *stress = -1;
    for (int i = 0; i < n; i++) {
        if (!nuc[i]) continue;
        count++;
        pen = last, last = i;
        if (w[i].acc == 1) *stress = i;
    }
    if (*stress < 0)
        for (int i = 0; i < n; i++)
            if (nuc[i] && w[i].acc == 2) *stress = i; // ã / õ without another mark
    if (*stress >= 0 || count == 0) return;
    // no mark: words ending in a, e, o (with s), am, em, ens stress the syllable before the last; the others the last
    char e1 = w[n - 1].c, e2 = n > 1 ? w[n - 2].c : 0, e3 = n > 2 ? w[n - 3].c : 0;
    bool paroxytone = e1 == 'a' || e1 == 'e' || e1 == 'o' || (e1 == 's' && (e2 == 'a' || e2 == 'e' || e2 == 'o')) || (e1 == 'm' && (e2 == 'a' || e2 == 'e')) ||
                      (e1 == 's' && e2 == 'n' && e3 == 'e');
    *stress = paroxytone && pen >= 0 ? pen : last;
}

static void word_phones(G2p* g, const Let* w, int n) {
    bool nuc[64];
    int stress;
    if (n > 64) n = 64;
    word_nuclei(w, n, nuc, &stress);
    // little words of one syllable without a mark (de, que, se, me, do, no, os) are said weak: their e / o close
    int nuclei = 0;
    bool marked = false;
    for (int i = 0; i < n; i++) nuclei += nuc[i] ? 1 : 0, marked = marked || w[i].acc != 0;
    bool weak = nuclei == 1 && !marked && n <= 3;
    bool first = true;
#define EMIT(ph, i) (emit(g, (ph), w[(i)].at, first, (i) == stress && phone_is_vowel(ph)), first = false)
    for (int i = 0; i < n; i++) {
        char c = w[i].c;
        char p = i > 0 ? w[i - 1].c : 0, nx = i + 1 < n ? w[i + 1].c : 0, nx2 = i + 2 < n ? w[i + 2].c : 0;
        bool last = i == n - 1;
        // m / n closing a syllable nasalise the vowel before them and are not said
        bool coda_nasal = (nx == 'm' || nx == 'n') && !(nx == 'n' && nx2 == 'h') && (i + 2 == n || !is_vowel(nx2)) && !(i + 2 < n && nx2 == nx && false);
        bool plural_last = i == n - 2 && nx == 's'; // casas, livros
        switch (c) {
        case 'a':
            if (w[i].acc == 2 || coda_nasal) {
                EMIT(LP_AN, i);
                if (coda_nasal && i + 2 == n && nx == 'm') EMIT(LP_W, i + 1); // falam
            } else EMIT(LP_A, i);
            break;
        case 'e':
            if (!nuc[i]) EMIT(LP_J, i);                                   // mãe, põe
            else if (coda_nasal) {
                EMIT(LP_EN, i);
                if (i + 2 == n && nx == 'm') EMIT(LP_J, i + 1);           // bem, também
            } else if ((last || plural_last) && (i != stress || weak) && n > 1) EMIT(LP_I, i); // leite, pontes, de, que
            else if (n == 1) EMIT(LP_I, i);                               // the conjunction "e"
            else EMIT(LP_E, i);
            break;
        case 'i':
        case 'y':
            if (!nuc[i]) EMIT(LP_J, i);
            else if (coda_nasal) EMIT(LP_IN, i);
            else EMIT(LP_I, i);
            break;
        case 'o':
            if (!nuc[i]) EMIT(LP_W, i);                                   // pão
            else if (w[i].acc == 2 || coda_nasal) EMIT(LP_ON, i);
            else if ((last || plural_last) && (i != stress || weak) && n > 1) EMIT(LP_U, i); // rato, livros, do, no
            else if (n == 1) EMIT(LP_U, i);                               // the article "o"
            else if (n == 2 && nx == 's' && i == 0) EMIT(LP_U, i);        // os
            else EMIT(LP_O, i);
            break;
        case 'u':
            if (!nuc[i]) {
                if ((p == 'q' || p == 'g') && (nx == 'e' || nx == 'i')) break; // quero, guerra: silent
                EMIT(LP_W, i);
            } else if (coda_nasal) EMIT(LP_UN, i);
            else EMIT(LP_U, i);
            break;
        case 'b': EMIT(LP_B, i); break;
        case 'C': EMIT(LP_S, i); break;
        case 'c':
            if (nx == 'h') EMIT(LP_SH, i), i++;
            else if (nx == 'e' || nx == 'i') EMIT(LP_S, i);
            else EMIT(LP_K, i);
            break;
        case 'd':
        case 't': {
            // before the sound of i (tia, dia, and the final unstressed e of leite, cidade) they become tch / dj
            bool before_i = (nx == 'i' || nx == 'y') || (nx == 'e' && (i + 2 == n || (i + 3 == n && nx2 == 's')) && i + 1 != stress && n > 2) || (n == 2 && nx == 'e');
            if (c == 't' && nx == 'h') {
                EMIT(LP_T, i), i++;
                break;
            }
            EMIT(c == 'd' ? (before_i ? LP_DJ : LP_D) : (before_i ? LP_TCH : LP_T), i);
            break;
        }
        case 'f': EMIT(LP_F, i); break;
        case 'g':
            if (nx == 'e' || nx == 'i') EMIT(LP_ZH, i);
            else EMIT(LP_G, i);
            break;
        case 'h': break; // silent (ch, lh, nh are taken with their first letter)
        case 'j': EMIT(LP_ZH, i); break;
        case 'k': EMIT(LP_K, i); break;
        case 'l':
            if (nx == 'h') EMIT(LP_LH, i), i++;
            else if (last || !is_vowel(nx)) EMIT(LP_W, i); // Brasil, alto
            else EMIT(LP_L, i);
            break;
        case 'm':
        case 'n':
            if (c == 'n' && nx == 'h') {
                EMIT(LP_NH, i), i++;
                break;
            }
            if (i > 0 && is_vowel(p) && (last || !is_vowel(nx))) break; // the coda that nasalised the vowel
            EMIT(c == 'm' ? LP_M : LP_N, i);
            break;
        case 'p':
            if (nx == 'h') EMIT(LP_F, i), i++;
            else EMIT(LP_P, i);
            break;
        case 'q': EMIT(LP_K, i); break;
        case 'r':
            if (nx == 'r') EMIT(LP_RR, i), i++;
            else if (i == 0 || p == 'n' || p == 'l' || p == 's' || last || !is_vowel(nx)) EMIT(LP_RR, i); // rato, honra, mar, carta
            else EMIT(LP_R, i);
            break;
        case 's':
            if (nx == 's') EMIT(LP_S, i), i++;
            else if (nx == 'h') EMIT(LP_SH, i), i++;
            else if (nx == 'c' && (nx2 == 'e' || nx2 == 'i')) EMIT(LP_S, i), i++; // nascer
            else if (i > 0 && is_vowel(p) && is_vowel(nx)) EMIT(LP_Z, i);          // casa
            else if (nx == 'b' || nx == 'd' || nx == 'g' || nx == 'v' || nx == 'z' || nx == 'j' || nx == 'l' || nx == 'm' || nx == 'n' || nx == 'r') EMIT(LP_Z, i);
            else EMIT(LP_S, i);
            break;
        case 'v': EMIT(LP_V, i); break;
        case 'w': EMIT(LP_W, i); break;
        case 'x':
            if (i == 0) EMIT(LP_SH, i);                                            // xícara
            else if (i == 1 && p == 'e' && is_vowel(nx)) EMIT(LP_Z, i);            // exame
            else if (last) EMIT(LP_K, i), EMIT(LP_S, i);                           // tórax
            else if (!is_vowel(nx)) EMIT(LP_S, i);                                 // texto
            else EMIT(LP_SH, i);                                                   // caixa, peixe
            break;
        case 'z':
            if (last) EMIT(LP_S, i);                                               // feliz
            else EMIT(LP_Z, i);
            break;
        default: break;
        }
    }
#undef EMIT
}

int lipsync_g2p(const char* text, LipUnit* out, int cap) {
    G2p g = { out, cap, 0 };
    const unsigned char* s = (const unsigned char*)text;
    Let word[64];
    int wn = 0;
    emit(&g, LP_SIL, 0, false, false);
    for (int i = 0;;) {
        Let l;
        int len = 1;
        bool letter = s[i] && read_letter(s + i, &l, &len);
        if (letter) {
            l.at = i;
            if (wn < 64) word[wn++] = l;
        } else {
            if (wn) word_phones(&g, word, wn), wn = 0;
            unsigned c = s[i];
            if (c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?' || c == '\n' || c == '(' || c == ')' || (c == 0xE2 && s[i + 1] == 0x80))
                emit(&g, LP_SIL, i, false, false); // punctuation (and the dashes and ellipsis of U+20xx)
            if (!c) break;
        }
        i += len;
    }
    emit(&g, LP_SIL, (int)strlen(text), false, false);
    return g.n;
}

// --- The sound's measures ----------------------------------------------------------------------------------------

#define LS_RATE 16000
#define LS_HOP 160  // 10 ms
#define LS_WIN 400  // 25 ms
#define LS_FFT 512
#define LS_DIM 8    // loudness, high / low / mid share of the energy, voicing, loudness change, first and second resonance

static void fft512(float* re, float* im) {
    int n = LS_FFT;
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i];
            re[i] = re[j], re[j] = t;
            t = im[i];
            im[i] = im[j], im[j] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        float ang = -6.28318530718f / (float)len;
        float wr = cosf(ang), wi = sinf(ang);
        for (int i = 0; i < n; i += len) {
            float cr = 1.0f, ci = 0.0f;
            for (int k = 0; k < len / 2; k++) {
                int a = i + k, b = i + k + len / 2;
                float xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr;
                re[b] = re[a] - xr, im[b] = im[a] - xi;
                re[a] += xr, im[a] += xi;
                float nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr, cr = nr;
            }
        }
    }
}

// feat: frames x LS_DIM. Returns the frame count (0 without memory or sound).
static int features(const float* x, int64_t n, float** feat_out) {
    int T = n >= LS_WIN ? (int)((n - LS_WIN) / LS_HOP) + 1 : 0;
    if (T <= 0) return 0;
    float* f = calloc((size_t)T * LS_DIM, sizeof *f);
    float* db = malloc(sizeof *db * (size_t)T);
    if (!f || !db) {
        free(f), free(db);
        return 0;
    }
    float win[LS_WIN];
    for (int i = 0; i < LS_WIN; i++) win[i] = 0.5f - 0.5f * cosf(6.28318530718f * (float)i / (float)(LS_WIN - 1));
    float top = -200.0f;
    for (int t = 0; t < T; t++) {
        const float* s = x + (int64_t)t * LS_HOP;
        float re[LS_FFT], im[LS_FFT];
        float e = 1e-12f, prev = 0.0f;
        for (int i = 0; i < LS_FFT; i++) {
            float v = i < LS_WIN ? s[i] : 0.0f;
            float pre = v - 0.95f * prev; // pre-emphasis, so the resonances above the first one count
            if (i < LS_WIN) prev = v;
            if (i < LS_WIN) e += v * v;
            re[i] = i < LS_WIN ? pre * win[i] : 0.0f;
            im[i] = 0.0f;
        }
        db[t] = 10.0f * log10f(e / (float)LS_WIN);
        if (db[t] > top) top = db[t];
        fft512(re, im);
        float lo = 0, mid = 0, hi = 0, f1n = 0, f1d = 1e-12f, f2n = 0, f2d = 1e-12f;
        for (int k = 2; k < LS_FFT / 2; k++) {
            float hz = (float)k * (float)LS_RATE / (float)LS_FFT;
            float p = re[k] * re[k] + im[k] * im[k];
            if (hz < 700.0f) lo += p;
            else if (hz < 3500.0f) mid += p;
            else hi += p;
            if (hz >= 200.0f && hz < 1000.0f) f1n += p * hz, f1d += p;
            if (hz >= 800.0f && hz < 3000.0f) f2n += p * hz, f2d += p;
        }
        float tot = lo + mid + hi + 1e-12f;
        float* o = f + (size_t)t * LS_DIM;
        o[1] = hi / tot, o[2] = lo / tot, o[3] = mid / tot;
        o[6] = (f1n / f1d - 200.0f) / 800.0f;
        o[7] = (f2n / f2d - 800.0f) / 2200.0f;
        // voicing: the strongest repeat of the wave between 2.5 and 12.5 ms (80 to 400 Hz), 0..1
        float r0 = 1e-9f, best = 0.0f;
        for (int i = 0; i < LS_WIN; i++) r0 += s[i] * s[i];
        for (int lag = 40; lag <= 200; lag += 2) {
            float r = 0.0f, ea = 1e-9f, eb = 1e-9f;
            for (int i = 0; i + lag < LS_WIN; i++) r += s[i] * s[i + lag], ea += s[i] * s[i], eb += s[i + lag] * s[i + lag];
            float c = r / sqrtf(ea * eb);
            if (c > best) best = c;
        }
        o[4] = best;
    }
    for (int t = 0; t < T; t++) {
        float* o = f + (size_t)t * LS_DIM;
        float rel = (db[t] - top + 50.0f) / 50.0f; // 50 dB under the loudest frame is silence
        o[0] = rel < 0.0f ? 0.0f : rel > 1.0f ? 1.0f : rel;
    }
    for (int t = 0; t < T; t++) {
        float* o = f + (size_t)t * LS_DIM;
        float a = f[(size_t)(t > 0 ? t - 1 : 0) * LS_DIM], b = f[(size_t)(t + 1 < T ? t + 1 : T - 1) * LS_DIM];
        o[5] = 0.5f + 2.0f * (b - a);
    }
    free(db);
    *feat_out = f;
    return T;
}

// What each phoneme is expected to look like in the measures, before anything is learned from the recording
static void prototype(int p, float mean[LS_DIM], float dev[LS_DIM]) {
    //                      loud  high  low   mid   voice change f1    f2
    static const float sil[LS_DIM] = { 0.05f, 0.30f, 0.40f, 0.30f, 0.15f, 0.5f, 0.4f, 0.4f };
    static const float vow[LS_DIM] = { 0.88f, 0.03f, 0.40f, 0.57f, 0.85f, 0.5f, 0.5f, 0.5f };
    static const float nas[LS_DIM] = { 0.62f, 0.02f, 0.80f, 0.18f, 0.85f, 0.5f, 0.2f, 0.4f };
    static const float liq[LS_DIM] = { 0.68f, 0.04f, 0.55f, 0.41f, 0.80f, 0.5f, 0.4f, 0.5f };
    static const float frs[LS_DIM] = { 0.55f, 0.75f, 0.03f, 0.22f, 0.20f, 0.5f, 0.5f, 0.7f };
    static const float fsh[LS_DIM] = { 0.55f, 0.45f, 0.03f, 0.52f, 0.20f, 0.5f, 0.5f, 0.8f };
    static const float frf[LS_DIM] = { 0.35f, 0.35f, 0.25f, 0.40f, 0.25f, 0.5f, 0.5f, 0.5f };
    static const float plo[LS_DIM] = { 0.22f, 0.30f, 0.35f, 0.35f, 0.20f, 0.5f, 0.4f, 0.5f };
    const float* src = sil;
    float f1 = 0.5f, f2 = 0.5f;
    bool voiced = false;
    switch (p) {
    case LP_A: case LP_AN: src = vow, f1 = 0.72f, f2 = 0.30f; break;
    case LP_E: case LP_EN: src = vow, f1 = 0.38f, f2 = 0.58f; break;
    case LP_I: case LP_IN: case LP_J: src = vow, f1 = 0.15f, f2 = 0.72f; break;
    case LP_O: case LP_ON: src = vow, f1 = 0.40f, f2 = 0.10f; break;
    case LP_U: case LP_UN: case LP_W: src = vow, f1 = 0.18f, f2 = 0.06f; break;
    case LP_M: case LP_N: case LP_NH: src = nas; break;
    case LP_L: case LP_LH: case LP_R: src = liq; break;
    case LP_S: src = frs; break;
    case LP_Z: src = frs, voiced = true; break;
    case LP_SH: case LP_TCH: src = fsh; break;
    case LP_ZH: case LP_DJ: src = fsh, voiced = true; break;
    case LP_F: case LP_RR: src = frf; break;
    case LP_V: src = frf, voiced = true; break;
    case LP_P: case LP_T: case LP_K: src = plo; break;
    case LP_B: case LP_D: case LP_G: src = plo, voiced = true; break;
    default: break;
    }
    for (int d = 0; d < LS_DIM; d++) mean[d] = src[d], dev[d] = 0.22f;
    if (src == vow) mean[6] = f1, mean[7] = f2, dev[6] = dev[7] = 0.18f;
    else dev[6] = dev[7] = 0.6f; // the resonances say little outside the vowels
    if (voiced) mean[4] = 0.6f, mean[0] += 0.1f;
    if (p == LP_J || p == LP_W) mean[0] = 0.75f;
    dev[0] = 0.16f;
    dev[5] = 0.5f;
}

// How long a phoneme may last, frames of 10 ms, and its usual length
static void durations(const LipUnit* u, bool edge, int* dmin, int* dmax, float* usual) {
    int p = u->phone;
    if (p == LP_SIL) *dmin = 0, *dmax = edge ? 100000 : 300, *usual = 0.0f; // a pause between words may not happen at all
    else if (phone_is_vowel(p)) *dmin = 3, *dmax = 45, *usual = u->stressed ? 12.0f : 8.0f;
    else if (p == LP_J || p == LP_W) *dmin = 2, *dmax = 25, *usual = 6.0f;
    else if (p == LP_R) *dmin = 2, *dmax = 12, *usual = 3.0f;
    else *dmin = 3, *dmax = 30, *usual = 8.0f;
}

bool lipsync_align(const float* mono, int64_t frames, int rate, const LipUnit* units, int n, LipSegment* out) {
    if (!mono || frames <= 0 || rate <= 0 || n <= 0) return false;
    float* x = NULL;
    int64_t xn = frames;
    if (rate != LS_RATE) {
        if (!audio_resample(mono, frames, 1, rate, LS_RATE, &x, &xn)) return false;
    } else {
        x = malloc(sizeof *x * (size_t)frames);
        if (!x) return false;
        memcpy(x, mono, sizeof *x * (size_t)frames);
    }
    if (xn > (int64_t)LS_RATE * 120) { // 2 minutes
        free(x);
        return false;
    }
    float* feat = NULL;
    int T = features(x, xn, &feat);
    free(x);
    if (T <= 0) return false;
    int need = 0;
    for (int i = 0; i < n; i++) {
        int a, b;
        float u;
        durations(&units[i], i == 0 || i == n - 1, &a, &b, &u);
        need += a;
    }
    bool ok = need <= T;
    size_t cells = (size_t)(n + 1) * (size_t)(T + 1);
    float* best = ok ? malloc(sizeof *best * cells) : NULL;
    uint16_t* back = ok ? malloc(sizeof *back * cells) : NULL;
    float* pre = ok ? malloc(sizeof *pre * (size_t)LP_COUNT * (size_t)(T + 1)) : NULL; // per phoneme: the running sum of its frame scores
    int* seg_end = ok ? malloc(sizeof *seg_end * (size_t)(n + 1)) : NULL;
    ok = ok && best && back && pre && seg_end;
    float mean[LP_COUNT][LS_DIM], dev[LP_COUNT][LS_DIM];
    for (int p = 0; p < LP_COUNT; p++) prototype(p, mean[p], dev[p]);
    bool used[LP_COUNT] = { false };
    for (int i = 0; i < n; i++) used[units[i].phone] = true;
    for (int pass = 0; ok && pass < 4; pass++) {
        for (int p = 0; p < LP_COUNT; p++) {
            if (!used[p]) continue;
            float* row = pre + (size_t)p * (size_t)(T + 1);
            row[0] = 0.0f;
            for (int t = 0; t < T; t++) {
                const float* f = feat + (size_t)t * LS_DIM;
                float s = 0.0f;
                for (int d = 0; d < LS_DIM; d++) {
                    float z = (f[d] - mean[p][d]) / dev[p][d];
                    s -= 0.5f * z * z + logf(dev[p][d]);
                }
                row[t + 1] = row[t] + s;
            }
        }
        const float NEG = -1e30f;
        for (size_t c = 0; c < cells; c++) best[c] = NEG;
        best[0] = 0.0f;
        for (int i = 1; i <= n; i++) {
            const LipUnit* u = &units[i - 1];
            int dmin, dmax;
            float usual;
            durations(u, i == 1 || i == n, &dmin, &dmax, &usual);
            const float* row = pre + (size_t)u->phone * (size_t)(T + 1);
            const float* prev = best + (size_t)(i - 1) * (size_t)(T + 1);
            float* cur = best + (size_t)i * (size_t)(T + 1);
            uint16_t* bk = back + (size_t)i * (size_t)(T + 1);
            for (int t = dmin; t <= T; t++) {
                float bs = NEG;
                int bd = 0;
                int hi = dmax < t ? dmax : t;
                for (int d = dmin; d <= hi; d++) {
                    float pv = prev[t - d];
                    if (pv <= NEG * 0.5f) continue;
                    float s = pv + row[t] - row[t - d];
                    if (usual > 0.0f) {
                        float z = ((float)d - usual) / usual;
                        s -= 1.5f * z * z; // a mild pull to the usual length
                    }
                    if (s > bs) bs = s, bd = d;
                }
                cur[t] = bs;
                bk[t] = (uint16_t)(bd > 65535 ? 65535 : bd);
            }
        }
        if (best[(size_t)n * (size_t)(T + 1) + (size_t)T] <= NEG * 0.5f) {
            ok = false;
            break;
        }
        int t = T;
        for (int i = n; i >= 1; i--) {
            seg_end[i] = t;
            t -= back[(size_t)i * (size_t)(T + 1) + (size_t)t];
        }
        seg_end[0] = 0;
        if (pass == 3) break;
        // learn each phoneme's look from where it was placed in this recording, kept close to what was expected
        for (int p = 0; p < LP_COUNT; p++) {
            if (!used[p]) continue;
            double sum[LS_DIM] = { 0 }, sq[LS_DIM] = { 0 };
            int cnt = 0;
            for (int i = 1; i <= n; i++) {
                if (units[i - 1].phone != p) continue;
                for (int f = seg_end[i - 1]; f < seg_end[i]; f++) {
                    const float* v = feat + (size_t)f * LS_DIM;
                    for (int d = 0; d < LS_DIM; d++) sum[d] += v[d], sq[d] += (double)v[d] * v[d];
                    cnt++;
                }
            }
            if (cnt < 4) continue;
            float pm[LS_DIM], pd[LS_DIM];
            prototype(p, pm, pd);
            const float keep = 12.0f; // frames of weight for what was expected
            for (int d = 0; d < LS_DIM; d++) {
                float m = (float)(sum[d] / cnt), var = (float)(sq[d] / cnt) - m * m;
                float sd = sqrtf(var > 0.0f ? var : 0.0f);
                mean[p][d] = (m * (float)cnt + pm[d] * keep) / ((float)cnt + keep);
                float nd = (sd * (float)cnt + pd[d] * keep) / ((float)cnt + keep);
                dev[p][d] = nd < 0.06f ? 0.06f : nd;
            }
        }
    }
    if (ok) {
        // a frame's time is the middle of its window
        const float hop = (float)LS_HOP / (float)LS_RATE, lead = 0.5f * (float)(LS_WIN - LS_HOP) / (float)LS_RATE;
        float total = (float)frames / (float)rate;
        for (int i = 1; i <= n; i++) {
            LipSegment* s = &out[i - 1];
            s->phone = units[i - 1].phone;
            s->unit = 0;
            s->source = i - 1;
            s->t0 = seg_end[i - 1] == 0 ? 0.0f : (float)seg_end[i - 1] * hop + lead;
            s->t1 = seg_end[i] >= T ? total : (float)seg_end[i] * hop + lead;
            if (s->t1 < s->t0) s->t1 = s->t0;
            float lv = 0.0f;
            int c = 0;
            for (int f = seg_end[i - 1]; f < seg_end[i]; f++) lv += feat[(size_t)f * LS_DIM], c++;
            s->level = c ? lv / (float)c : 0.0f;
        }
    }
    free(feat), free(best), free(back), free(pre), free(seg_end);
    return ok;
}

// --- Keys --------------------------------------------------------------------------------------------------------

static bool track_add(LipTracks* t, int v, float time, float value) {
    if ((t->count[v] & 15) == 0) {
        LipKey* k = realloc(t->keys[v], sizeof *k * (size_t)(t->count[v] + 16));
        if (!k) return false;
        t->keys[v] = k;
    }
    t->keys[v][t->count[v]].t = time;
    t->keys[v][t->count[v]].v = value;
    t->count[v]++;
    return true;
}

static int key_cmp(const void* a, const void* b) {
    float x = ((const LipKey*)a)->t, y = ((const LipKey*)b)->t;
    return x < y ? -1 : x > y ? 1 : 0;
}

void lipsync_tracks_free(LipTracks* t) {
    for (int v = 0; v < LIP_VISEME_COUNT; v++) free(t->keys[v]);
    memset(t, 0, sizeof *t);
}

bool lipsync_tracks(const LipSegment* seg, int n, float strength, float min_gap, LipTracks* out) {
    memset(out, 0, sizeof *out);
    // the phonemes that were said (a pause that did not happen has no length)
    int* idx = malloc(sizeof *idx * (size_t)(n ? n : 1));
    if (!idx) return false;
    int m = 0;
    for (int i = 0; i < n; i++)
        if (seg[i].t1 > seg[i].t0 || seg[i].phone != LP_SIL) idx[m++] = i;
    bool ok = true;
    for (int k = 0; k < m && ok; k++) {
        const LipSegment* s = &seg[idx[k]];
        int v = lip_phone_viseme(s->phone);
        if (v == LIP_SIL) continue;
        const LipSegment* pv = k > 0 ? &seg[idx[k - 1]] : NULL;
        const LipSegment* nx = k + 1 < m ? &seg[idx[k + 1]] : NULL;
        float mid = 0.5f * (s->t0 + s->t1);
        float val = phone_is_vowel(s->phone) ? 0.65f + 0.35f * s->level : v == LIP_PP || v == LIP_FF ? 1.0f : 0.75f;
        val *= strength;
        if (val > 1.0f) val = 1.0f;
        bool same_before = pv && lip_phone_viseme(pv->phone) == v, same_after = nx && lip_phone_viseme(nx->phone) == v;
        if (!same_before) {
            // gone by the middle of the phoneme before (a pause: a little before this one starts)
            float t0 = pv && pv->phone != LP_SIL ? 0.5f * (pv->t0 + pv->t1) : s->t0 - 0.06f;
            if (t0 > s->t0 - 0.02f) t0 = s->t0 - 0.02f;
            ok = ok && track_add(out, v, t0, 0.0f);
        }
        if (v == LIP_PP || v == LIP_FF) ok = ok && track_add(out, v, s->t0, val); // the lips are already there when the sound starts
        ok = ok && track_add(out, v, mid, val);
        if (!same_after) {
            float t1 = nx && nx->phone != LP_SIL ? 0.5f * (nx->t0 + nx->t1) : s->t1 + 0.08f;
            if (t1 < s->t1 + 0.02f) t1 = s->t1 + 0.02f;
            ok = ok && track_add(out, v, t1, 0.0f);
        }
    }
    free(idx);
    if (!ok) {
        lipsync_tracks_free(out);
        return false;
    }
    for (int v = 0; v < LIP_VISEME_COUNT; v++) {
        LipKey* k = out->keys[v];
        int c = out->count[v];
        if (!c) continue;
        qsort(k, (size_t)c, sizeof *k, key_cmp);
        // keys closer than min_gap become one, with the larger value (a closed mouth is not lost to a zero next to it)
        int w = 0;
        for (int i = 0; i < c; i++) {
            if (w > 0 && k[i].t - k[w - 1].t < min_gap) {
                if (k[i].v > k[w - 1].v) k[w - 1].v = k[i].v;
                continue;
            }
            k[w++] = k[i];
        }
        // a zero between two zeros says nothing
        int w2 = 0;
        for (int i = 0; i < w; i++) {
            if (i > 0 && i + 1 < w && k[i].v == 0.0f && k[w2 - 1].v == 0.0f && k[i + 1].v == 0.0f) continue;
            k[w2++] = k[i];
        }
        out->count[v] = w2;
    }
    return true;
}
