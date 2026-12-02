// The video mocap's face on a character (mocap_retarget.h, plan item MC10): what face the character has, the map of
// the 52 ARKit values onto its keys and bones (with curves), and MC7's solver (mocap_face_solve.c) for the faces the
// map cannot reach (face bones, other keys, rigs with controls).
#include "pose_limits.h"
#include "mocap_retarget.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature.h"
#include "charmap.h"
#include "face_rig.h"
#include "i18n.h"
#include "render.h"
#include "rig.h"
#include "scene.h"
#include "shapekey.h"

const char* mrt_face_kind_name(int kind) {
    switch (kind) {
    case MRT_FACE_ARKIT: return N_("Shape keys ARKit");
    case MRT_FACE_KEYS: return N_("Outras shape keys");
    case MRT_FACE_BONES: return N_("Ossos do rosto");
    case MRT_FACE_MIXED: return N_("Misto (ossos e shape keys)");
    case MRT_FACE_CONTROLS: return N_("Rig com controles");
    default: return N_("Sem rosto");
    }
}

float mrt_curve_eval(const float c[5], float v) {
    if (!(v > 0.0f)) return c[0];
    if (v >= 1.0f) return c[4] + (c[4] - c[3]) * 4.0f * (v - 1.0f); // past 1 (a gain above 1) the last piece goes on
    float x = v * 4.0f;
    int i = (int)x;
    if (i > 3) i = 3;
    if (i < 0) i = 0;
    float u = clampf(x - (float)i, 0.0f, 1.0f);
    return c[i] + (c[i + 1] - c[i]) * u;
}

void mrt_curve_identity(float c[5]) {
    for (int i = 0; i < 5; i++) c[i] = (float)i * 0.25f;
}

float mrt_entry_eval(const MrtMapEntry* e, float v) { return e->from + mrt_curve_eval(e->curve, v) * (e->amount - e->from); }

// --- Names ---------------------------------------------------------------------------------------------------------------
// A name reduced to lowercase letters and digits, after its last '.' or ':' (Maya's "blendShape1.eyeBlinkLeft").
static void name_norm(const char* in, char* out, size_t cap) {
    const char* s = in;
    for (const char* p = in; *p; p++)
        if (*p == '.' || *p == ':' || *p == '|') s = p + 1;
    size_t n = 0;
    for (; *s && n + 1 < cap; s++)
        if (isalnum((unsigned char)*s)) out[n++] = (char)tolower((unsigned char)*s);
    out[n] = 0;
}

static bool ends_with(const char* s, const char* end) {
    size_t a = strlen(s), b = strlen(end);
    return a >= b && strcmp(s + a - b, end) == 0;
}

// The ARKit value a key name means (ARKit's names in any case and spacing, "_L" / "L" / "Left" sides), -1.
static int arkit_of_name(const char* name) {
    char n[96];
    name_norm(name, n, sizeof n);
    if (!n[0]) return -1;
    for (int i = 0; i < FACE_ARKIT_COUNT; i++) {
        char a[64];
        name_norm(face_arkit_name(i), a, sizeof a);
        if (strcmp(a, n) == 0) return i;
        // "eyeblinkleft" -> "eyeblinkl", and the side first: "lefteyeblink", "leyeblink"
        const char* sides[2] = { "left", "right" };
        for (int sd = 0; sd < 2; sd++) {
            if (!ends_with(a, sides[sd])) continue;
            char base[64], alt[96];
            size_t bl = strlen(a) - strlen(sides[sd]);
            memcpy(base, a, bl), base[bl] = 0;
            snprintf(alt, sizeof alt, "%s%c", base, sides[sd][0]);
            if (strcmp(alt, n) == 0) return i;
            snprintf(alt, sizeof alt, "%s%s", sides[sd], base);
            if (strcmp(alt, n) == 0) return i;
        }
    }
    return -1;
}

int mrt_face_arkit_of_name(const char* name) { return name ? arkit_of_name(name) : -1; }

// Other rigs' names (VRM / VRoid, Character Creator, the usual sculptors' names), normalized, and the ARKit value
// that moves them most like the name says.
static const struct { const char* norm; const char* arkit; float amount; } k_alias[] = {
    { "a", "jawOpen", 1.0f }, { "aa", "jawOpen", 1.0f }, { "fclmtha", "jawOpen", 1.0f }, { "vrca", "jawOpen", 1.0f },
    { "mouthopen", "jawOpen", 1.0f }, { "openmouth", "jawOpen", 1.0f }, { "jawdown", "jawOpen", 1.0f }, { "mthopen", "jawOpen", 1.0f },
    { "o", "mouthFunnel", 1.0f }, { "oh", "mouthFunnel", 1.0f }, { "fclmtho", "mouthFunnel", 1.0f },
    { "u", "mouthPucker", 1.0f }, { "ou", "mouthPucker", 1.0f }, { "fclmthu", "mouthPucker", 1.0f }, { "kiss", "mouthPucker", 1.0f },
    { "i", "mouthStretchLeft", 0.7f }, { "ih", "mouthStretchLeft", 0.7f }, { "fclmthi", "mouthStretchLeft", 0.7f },
    { "e", "mouthSmileLeft", 0.5f }, { "ee", "mouthSmileLeft", 0.5f }, { "fclmthe", "mouthSmileLeft", 0.5f },
    { "blink", "eyeBlinkLeft", 1.0f }, { "fcleyeclose", "eyeBlinkLeft", 1.0f }, { "eyesclosed", "eyeBlinkLeft", 1.0f },
    { "blinkl", "eyeBlinkLeft", 1.0f }, { "blinkleft", "eyeBlinkLeft", 1.0f }, { "fcleyeclosel", "eyeBlinkLeft", 1.0f },
    { "eyeclosel", "eyeBlinkLeft", 1.0f }, { "leftblink", "eyeBlinkLeft", 1.0f }, { "blinkr", "eyeBlinkRight", 1.0f },
    { "blinkright", "eyeBlinkRight", 1.0f }, { "fcleyecloser", "eyeBlinkRight", 1.0f }, { "eyecloser", "eyeBlinkRight", 1.0f },
    { "rightblink", "eyeBlinkRight", 1.0f }, { "smile", "mouthSmileLeft", 1.0f }, { "joy", "mouthSmileLeft", 1.0f },
    { "fclalljoy", "mouthSmileLeft", 1.0f }, { "fclmthjoy", "mouthSmileLeft", 1.0f }, { "happy", "mouthSmileLeft", 1.0f },
    { "smilel", "mouthSmileLeft", 1.0f }, { "smileleft", "mouthSmileLeft", 1.0f }, { "smiler", "mouthSmileRight", 1.0f },
    { "smileright", "mouthSmileRight", 1.0f }, { "frownl", "mouthFrownLeft", 1.0f }, { "frownr", "mouthFrownRight", 1.0f },
    { "sad", "mouthFrownLeft", 1.0f }, { "fclallsorrow", "mouthFrownLeft", 1.0f }, { "angry", "browDownLeft", 1.0f },
    { "fclbrwangry", "browDownLeft", 1.0f }, { "fclallangry", "browDownLeft", 1.0f }, { "surprised", "browInnerUp", 1.0f },
    { "fclbrwsurprised", "browInnerUp", 1.0f }, { "fclallsurprised", "browInnerUp", 1.0f }, { "browup", "browInnerUp", 1.0f },
    { "browsup", "browInnerUp", 1.0f }, { "browraise", "browInnerUp", 1.0f }, { "browraiseinnerl", "browInnerUp", 1.0f },
    { "browraiseinnerr", "browInnerUp", 1.0f }, { "browraiseouterl", "browOuterUpLeft", 1.0f }, { "browraiseouterr", "browOuterUpRight", 1.0f },
    { "browdropl", "browDownLeft", 1.0f }, { "browdropr", "browDownRight", 1.0f }, { "browdownl", "browDownLeft", 1.0f },
    { "browdownr", "browDownRight", 1.0f }, { "squintl", "eyeSquintLeft", 1.0f }, { "squintr", "eyeSquintRight", 1.0f },
    { "puff", "cheekPuff", 1.0f }, { "cheekpuffl", "cheekPuff", 1.0f }, { "cheekpuffr", "cheekPuff", 1.0f }, { "cheekspuff", "cheekPuff", 1.0f },
    { "sneerl", "noseSneerLeft", 1.0f }, { "sneerr", "noseSneerRight", 1.0f }, { "tongue", "tongueOut", 1.0f },
    { "mouthpucker", "mouthPucker", 1.0f }, { "mouthfunnel", "mouthFunnel", 1.0f }, { "pucker", "mouthPucker", 1.0f },
    { "funnel", "mouthFunnel", 1.0f }, { "mouthwide", "mouthStretchLeft", 0.8f }, { "wide", "eyeWideLeft", 1.0f },
};

static int alias_of_name(const char* name, float* amount) {
    char n[96];
    name_norm(name, n, sizeof n);
    for (size_t i = 0; i < sizeof k_alias / sizeof k_alias[0]; i++)
        if (strcmp(k_alias[i].norm, n) == 0) {
            *amount = k_alias[i].amount;
            return face_arkit_find(k_alias[i].arkit);
        }
    return -1;
}

// --- Portuguese names (the modular face, 20/11/2026) -------------------------------------------------------------------------
// The side of a name ("OlhoFecha.L", "Sorriso_E", "SobranCimaDireita", "L_olho"): 0 the character's left, 1 its right,
// -1 none; base gets the name without it (and without a copy's ".001").
static int name_side(const char* name, char* base, size_t cap) {
    snprintf(base, cap, "%s", name ? name : "");
    size_t n = strlen(base), d = n;
    while (d > 0 && isdigit((unsigned char)base[d - 1])) d--;
    if (d < n && d > 1 && base[d - 1] == '.' && n - d <= 3) base[d - 1] = 0, n = d - 1;
    static const struct { const char* s; int side; } suf[] = {
        { ".L", 0 },   { ".R", 1 },    { ".l", 0 },        { ".r", 1 },       { "_L", 0 },        { "_R", 1 },       { "_l", 0 },
        { "_r", 1 },   { "-L", 0 },    { "-R", 1 },        { " L", 0 },       { " R", 1 },        { "_E", 0 },       { "_D", 1 },
        { ".E", 0 },   { ".D", 1 },    { "Esquerda", 0 },  { "Direita", 1 },  { "esquerda", 0 },  { "direita", 1 },  { "Esq", 0 },
        { "Dir", 1 },  { "Left", 0 },  { "Right", 1 },     { "left", 0 },     { "right", 1 },
    };
    for (size_t i = 0; i < sizeof suf / sizeof suf[0]; i++) {
        size_t sl = strlen(suf[i].s);
        if (n > sl + 1 && strcmp(base + n - sl, suf[i].s) == 0) {
            base[n - sl] = 0;
            return suf[i].side;
        }
    }
    static const struct { const char* s; int side; } pre[] = { { "L_", 0 }, { "R_", 1 }, { "l_", 0 }, { "r_", 1 }, { "L.", 0 }, { "R.", 1 } };
    for (size_t i = 0; i < sizeof pre / sizeof pre[0]; i++) {
        size_t pl = strlen(pre[i].s);
        if (n > pl + 1 && strncmp(base, pre[i].s, pl) == 0) {
            memmove(base, base + pl, n - pl + 1);
            return pre[i].side;
        }
    }
    return -1;
}

// Lowercase ASCII letters only, the Portuguese accents folded (UTF-8: á à â ã é ê í ó ô õ ú ç and their capitals)
static void name_fold(const char* in, char* out, size_t cap) {
    size_t n = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p && n + 1 < cap; p++) {
        char c = 0;
        if (*p == 0xC3 && p[1]) {
            unsigned char x = (unsigned char)(p[1] | 0x20); // the capitals (0x80..0x9F) onto the small ones
            p++;
            if (x >= 0xA0 && x <= 0xA5) c = 'a';
            else if (x == 0xA7) c = 'c';
            else if (x >= 0xA8 && x <= 0xAB) c = 'e';
            else if (x >= 0xAC && x <= 0xAF) c = 'i';
            else if (x >= 0xB2 && x <= 0xB6) c = 'o';
            else if (x >= 0xB9 && x <= 0xBC) c = 'u';
        } else if (isalpha(*p)) c = (char)tolower(*p);
        if (c) out[n++] = c;
    }
    out[n] = 0;
}

enum { PP_NONE = 0, PP_MOUTH, PP_EYE, PP_BROW, PP_CHEEK, PP_TEETH, PP_JAW, PP_NOSE, PP_TONGUE };
enum { PA_NONE = 0, PA_OPEN, PA_CLOSE, PA_SMILE, PA_SAD, PA_SURPRISE, PA_UP, PA_DOWN, PA_KISS, PA_ANGRY, PA_PUFF, PA_SQUINT, PA_WIDE, PA_OUT };
static const struct { const char* stem; int part, act; } k_pt_words[] = {
    { "boca", PP_MOUTH, 0 },   { "labio", PP_MOUTH, 0 },  { "olho", PP_EYE, 0 },       { "palpebra", PP_EYE, 0 },  { "sobran", PP_BROW, 0 },
    { "testa", PP_BROW, 0 },   { "bochecha", PP_CHEEK, 0 }, { "dente", PP_TEETH, 0 },  { "queixo", PP_JAW, 0 },    { "mandibula", PP_JAW, 0 },
    { "maxilar", PP_JAW, 0 },  { "nariz", PP_NOSE, 0 },   { "lingua", PP_TONGUE, 0 },  { "abre", 0, PA_OPEN },     { "abert", 0, PA_OPEN },
    { "abrir", 0, PA_OPEN },   { "fecha", 0, PA_CLOSE },  { "pisca", 0, PA_CLOSE },    { "sorri", 0, PA_SMILE },   { "feliz", 0, PA_SMILE },
    { "alegr", 0, PA_SMILE },  { "triste", 0, PA_SAD },   { "surpres", 0, PA_SURPRISE }, { "espant", 0, PA_SURPRISE }, { "cima", 0, PA_UP },
    { "sobe", 0, PA_UP },      { "levant", 0, PA_UP },    { "ergue", 0, PA_UP },       { "baix", 0, PA_DOWN },     { "desce", 0, PA_DOWN },
    { "beij", 0, PA_KISS },    { "bico", 0, PA_KISS },    { "brav", 0, PA_ANGRY },     { "raiva", 0, PA_ANGRY },   { "zangad", 0, PA_ANGRY },
    { "infla", 0, PA_PUFF },   { "sopr", 0, PA_PUFF },    { "apert", 0, PA_SQUINT },   { "arregal", 0, PA_WIDE },  { "fora", 0, PA_OUT },
};

// One ARKit value (a sided one by its base, "mouthSmile") with a weight onto the outputs: a side given takes that side,
// none takes both at half
static int pt_put(const char* base, bool sided, float w, int side, int* arkit, float* weight, int n, int cap) {
    char nm[48];
    if (!sided) {
        int a = face_arkit_find(base);
        if (a >= 0 && n < cap) arkit[n] = a, weight[n] = w, n++;
        return n;
    }
    for (int sd = 0; sd < 2; sd++) {
        if (side >= 0 && side != sd) continue;
        snprintf(nm, sizeof nm, "%s%s", base, sd ? "Right" : "Left");
        int a = face_arkit_find(nm);
        if (a >= 0 && n < cap) arkit[n] = a, weight[n] = side >= 0 ? w : w * 0.5f, n++;
    }
    return n;
}

int mrt_face_pt_of_name(const char* name, int* arkit, float* weight, int cap) {
    char base[96], nm[96];
    int side = name_side(name, base, sizeof base);
    name_fold(base, nm, sizeof nm);
    if (!nm[0]) return 0;
    int part = PP_NONE, act = PA_NONE;
    for (size_t i = 0; i < sizeof k_pt_words / sizeof k_pt_words[0]; i++) {
        if (!strstr(nm, k_pt_words[i].stem)) continue;
        if (k_pt_words[i].part && !part) part = k_pt_words[i].part;
        if (k_pt_words[i].act && !act) act = k_pt_words[i].act;
    }
    int n = 0;
    bool mouth = part == PP_MOUTH || part == PP_NONE;
    switch (act) {
    case PA_OPEN:
        if (part == PP_EYE) n = pt_put("eyeWide", true, 1.0f, side, arkit, weight, n, cap);
        else if (mouth || part == PP_TEETH || part == PP_JAW) n = pt_put("jawOpen", false, 1.0f, side, arkit, weight, n, cap);
        break;
    case PA_CLOSE:
        if (part == PP_MOUTH) n = pt_put("mouthClose", false, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_EYE || part == PP_NONE) n = pt_put("eyeBlink", true, 1.0f, side, arkit, weight, n, cap);
        break;
    case PA_SMILE:
        if (part == PP_EYE) n = pt_put("eyeSquint", true, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_CHEEK) n = pt_put("cheekSquint", true, 1.0f, side, arkit, weight, n, cap);
        else if (mouth) n = pt_put("mouthSmile", true, 1.0f, side, arkit, weight, n, cap);
        break;
    case PA_SAD:
        if (part == PP_EYE || part == PP_BROW) n = pt_put("browInnerUp", false, part == PP_EYE ? 0.5f : 1.0f, side, arkit, weight, n, cap);
        else if (mouth) n = pt_put("mouthFrown", true, 1.0f, side, arkit, weight, n, cap);
        break;
    case PA_SURPRISE:
        if (part == PP_MOUTH) n = pt_put("mouthFunnel", false, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_EYE) n = pt_put("eyeWide", true, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_NONE || part == PP_BROW) n = pt_put("browInnerUp", false, 1.0f, side, arkit, weight, n, cap);
        break;
    case PA_UP:
        if (part == PP_BROW) { // the brow up: its inner half and its outer one
            n = pt_put("browInnerUp", false, 0.5f, side, arkit, weight, n, cap);
            n = pt_put("browOuterUp", true, 0.5f, side, arkit, weight, n, cap);
        } else if (part == PP_EYE) n = pt_put("eyeLookUp", true, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_CHEEK) n = pt_put("cheekSquint", true, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_MOUTH) n = pt_put("mouthUpperUp", true, 1.0f, side, arkit, weight, n, cap);
        break;
    case PA_DOWN:
        if (part == PP_BROW) n = pt_put("browDown", true, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_EYE) n = pt_put("eyeLookDown", true, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_MOUTH) n = pt_put("mouthLowerDown", true, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_JAW) n = pt_put("jawOpen", false, 1.0f, side, arkit, weight, n, cap);
        break;
    case PA_KISS: n = pt_put("mouthPucker", false, 1.0f, side, arkit, weight, n, cap); break;
    case PA_ANGRY: n = pt_put("browDown", true, 1.0f, side, arkit, weight, n, cap); break;
    case PA_PUFF: n = pt_put("cheekPuff", false, 1.0f, side, arkit, weight, n, cap); break;
    case PA_SQUINT:
        n = pt_put(part == PP_CHEEK ? "cheekSquint" : "eyeSquint", true, 1.0f, side, arkit, weight, n, cap);
        break;
    case PA_WIDE: n = pt_put("eyeWide", true, 1.0f, side, arkit, weight, n, cap); break;
    case PA_OUT:
        if (part == PP_TONGUE) n = pt_put("tongueOut", false, 1.0f, side, arkit, weight, n, cap);
        break;
    default: // a part alone
        if (part == PP_CHEEK) n = pt_put("cheekSquint", true, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_TONGUE) n = pt_put("tongueOut", false, 1.0f, side, arkit, weight, n, cap);
        else if (part == PP_NOSE) n = pt_put("noseSneer", true, 1.0f, side, arkit, weight, n, cap);
        break;
    }
    return n;
}

// The studio characters' shape keys (a series' characters, the same names on each): ARKit -> key with a weight. sure:
// the meaning is plain (the preset links it green); the others are the nearest ARKit has (yellow until confirmed).
// DenteMove and SobranGira have no ARKit counterpart: left without a link (an own expression can drive them).
typedef struct PresetRow { const char* key; const char* arkit; float w; bool sure; } PresetRow;
static const PresetRow k_preset_studio[] = {
    { "Sorrindo", "mouthSmileLeft", 0.5f, true },     { "Sorrindo", "mouthSmileRight", 0.5f, true },
    { "Bochecha", "cheekSquintLeft", 0.5f, true },    { "Bochecha", "cheekSquintRight", 0.5f, true },
    { "BocaAbre", "jawOpen", 1.0f, true },            { "DenteAbre", "jawOpen", 1.0f, true },
    { "BocaTriste", "mouthFrownLeft", 0.5f, true },   { "BocaTriste", "mouthFrownRight", 0.5f, true },
    { "BocaSurpreso", "mouthFunnel", 1.0f, true },    { "OlhoFecha.L", "eyeBlinkLeft", 1.0f, true },
    { "OlhoFecha.R", "eyeBlinkRight", 1.0f, true },   { "OlhoFecha", "eyeBlinkLeft", 0.5f, true },
    { "OlhoFecha", "eyeBlinkRight", 0.5f, true },     { "OlhoFeliz", "eyeSquintLeft", 0.5f, true },
    { "OlhoFeliz", "eyeSquintRight", 0.5f, true },    { "OlhoTriste", "browInnerUp", 0.5f, false },
    { "SobranCima.L", "browOuterUpLeft", 0.5f, true }, { "SobranCima.L", "browInnerUp", 0.5f, true },
    { "SobranCima.R", "browOuterUpRight", 0.5f, true }, { "SobranCima.R", "browInnerUp", 0.5f, true },
    { "SobranCima", "browInnerUp", 0.5f, true },      { "SobranCima", "browOuterUpLeft", 0.25f, true },
    { "SobranCima", "browOuterUpRight", 0.25f, true }, { "SobranBaixo", "browDownLeft", 0.5f, true },
    { "SobranBaixo", "browDownRight", 0.5f, true },   { "SobranLado", "browDownLeft", 0.5f, false },
    { "SobranLado", "browDownRight", 0.5f, false },   { "SibranLado", "browDownLeft", 0.5f, false }, // a misspelled copy of SobranLado on one of them
    { "SibranLado", "browDownRight", 0.5f, false },
};
static const struct { const char* name; const PresetRow* rows; int n; } k_presets[] = {
    { N_("Personagens de estúdio (português)"), k_preset_studio, (int)(sizeof k_preset_studio / sizeof k_preset_studio[0]) },
};
int mrt_face_preset_count(void) { return (int)(sizeof k_presets / sizeof k_presets[0]); }
const char* mrt_face_preset_name(int i) { return i >= 0 && i < mrt_face_preset_count() ? k_presets[i].name : ""; }

// Two names the same key for the presets: the same side and the same folded base ("OlhoFecha_L" is "OlhoFecha.L")
static bool same_key_name(const char* a, const char* b) {
    char ba[96], bb[96], fa[96], fb[96];
    int sa = name_side(a, ba, sizeof ba), sb = name_side(b, bb, sizeof bb);
    if (sa != sb) return false;
    name_fold(ba, fa, sizeof fa), name_fold(bb, fb, sizeof fb);
    return fa[0] && strcmp(fa, fb) == 0;
}

// --- Detection -----------------------------------------------------------------------------------------------------------
static bool name_has(const char* s, const char* sub) {
    for (; *s; s++) {
        size_t i = 0;
        while (sub[i] && s[i] && tolower((unsigned char)s[i]) == tolower((unsigned char)sub[i])) i++;
        if (!sub[i]) return true;
    }
    return false;
}

static bool is_eye_name(const char* n) {
    bool lid = name_has(n, "lid") || name_has(n, "palpebra") || name_has(n, "brow") || name_has(n, "sobrancelha") || name_has(n, "lash") ||
               name_has(n, "blink") || name_has(n, "mood") || name_has(n, "pisca"); // a face panel's sliders (EyeBlink.L, EyesMood)
    return !lid && (name_has(n, "eye") || name_has(n, "olho") || name_has(n, "ojo"));
}
static bool is_jaw_name(const char* n) {
    return name_has(n, "jaw") || name_has(n, "mandibula") || name_has(n, "chin") || name_has(n, "queixo");
}

static bool is_tongue_name(const char* n) {
    return (name_has(n, "tong") || name_has(n, "lingua") || name_has(n, "lengua")) && !name_has(n, "ref");
}

// An eyelid bone (a face panel's slider is filtered by the caller): 0 upper, 1 lower, -1 not a lid. Neither word in
// the name: by where its tail goes (above the head: upper).
static int lid_of_name(const Bone* b) {
    const char* n = b->name;
    if (!(name_has(n, "lid") || name_has(n, "palpebra") || name_has(n, "pálpebra") || name_has(n, "parpado"))) return -1;
    if (name_has(n, "ctrl") || name_has(n, "target") || name_has(n, "track") || name_has(n, "mch")) return -1;
    if (name_has(n, "lower") || name_has(n, "low") || name_has(n, "bot") || name_has(n, "inf") || name_has(n, "baixo") || name_has(n, "under"))
        return 1;
    if (name_has(n, "upper") || name_has(n, "top") || name_has(n, "sup") || name_has(n, "cima") || name_has(n, "up")) return 0;
    return b->tail.z >= b->head.z ? 0 : 1;
}

// An eye bone that only aims or glows (a look-at target, an emission's bone): never the eye itself
static bool is_eye_helper(const char* n) {
    return name_has(n, "track") || name_has(n, "target") || name_has(n, "aim") || name_has(n, "look") || name_has(n, "glow") ||
           name_has(n, "ctrl") || name_has(n, "mch");
}

// A shape key that changes the eye's look, not an expression (Foxy's iris and pupil shapes)
static bool is_fx_key(const char* n) {
    return name_has(n, "iris") || name_has(n, "pupil") || name_has(n, "cornea") || name_has(n, "córnea") || name_has(n, "íris");
}

static int bone_depth(const Armature* a, int b) {
    int d = 0;
    for (int p = a->bones[b].parent; p >= 0 && d < 256; p = a->bones[p].parent) d++;
    return d;
}

// How far a lid's tail points above the front (-Y), in degrees about the armature's X
static float lid_angle(const Bone* b) {
    vec3 d = v3_sub(b->tail, b->head);
    return TL_RAD2DEG(atan2f(d.z, -d.y));
}

static int mesh_list(Scene* s, int arm, int object, int* out, int cap) {
    int n = 0;
    if (arm < 0) {
        if (object >= 0 && object_has_mesh(&s->objects[object]) && n < cap) out[n++] = object;
        return n;
    }
    // the meshes the armature deforms, those with face keys first, then the others (a body), up to cap
    for (int pass = 0; pass < 2; pass++)
        for (int o = 0; o < s->object_count && n < cap; o++) {
            const Object* ob = &s->objects[o];
            if (ob->type != OBJ_MESH || ob->mesh < 0) continue;
            bool skinned = ob->deform_modifier && ob->deform_armature == arm;
            bool child = ob->parent == arm;
            if (!skinned && !child) continue;
            const Mesh* m = &s->meshes[ob->mesh];
            bool keys = m->sk && m->sk->count > 1;
            if ((pass == 0) != keys) continue;
            out[n++] = o;
        }
    return n;
}

bool mrt_face_detect(Scene* s, int object, MrtFaceInfo* fi) {
    memset(fi, 0, sizeof *fi);
    fi->arm = -1;
    if (object < 0 || object >= s->object_count) return false;
    const Object* ob = &s->objects[object];
    if (ob->type == OBJ_ARMATURE) fi->arm = object;
    else if (object_has_mesh(ob)) {
        if (ob->deform_modifier && ob->deform_armature >= 0) fi->arm = ob->deform_armature;
        else if (ob->parent >= 0 && s->objects[ob->parent].type == OBJ_ARMATURE) fi->arm = ob->parent;
    } else return false;
    fi->mesh_count = mesh_list(s, fi->arm, object, fi->meshes, MF_MAX_MESHES);
    Armature* a = fi->arm >= 0 ? object_armature(s, &s->objects[fi->arm]) : NULL;
    // the head, the jaw and the eyes: by role, else by name
    if (a) {
        const CharMap* m = a->charmap;
        int hb = m ? charmap_bone(a, m, CR_HEAD) : -1;
        int jb = m ? charmap_bone(a, m, CR_JAW) : -1;
        int eb[2] = { m ? charmap_bone(a, m, CR_EYE_L) : -1, m ? charmap_bone(a, m, CR_EYE_R) : -1 };
        for (int b = 0; hb < 0 && b < a->bone_count; b++)
            if (name_has(a->bones[b].name, "head") || name_has(a->bones[b].name, "cabeca") || name_has(a->bones[b].name, "cabeza")) hb = b;
        // the bones that drive the face's shape keys by drivers (a face panel's sliders): never the jaw nor an eye
        bool* slider = calloc((size_t)(a->bone_count > 0 ? a->bone_count : 1), sizeof(bool));
        for (int d = 0; slider && d < s->rig.driver_count; d++) {
            const Driver* drv = &s->rig.drivers[d];
            bool face_mesh = false;
            for (int i = 0; i < fi->mesh_count && !face_mesh; i++) face_mesh = drv->object == fi->meshes[i];
            if (!face_mesh || drv->channel != CH_PROP || strncmp(drv->prop, "key_blocks[", 11) != 0) continue;
            for (int v = 0; v < drv->var_count; v++) {
                const DriverTarget* t = &drv->vars[v].t[0];
                int b = t->object == fi->arm && t->bone[0] ? armature_find_bone(a, t->bone) : -1;
                if (b >= 0) slider[b] = true;
            }
        }
        int lb[2][2] = { { -1, -1 }, { -1, -1 } };
        if (hb >= 0) {
            snprintf(fi->head_bone, sizeof fi->head_bone, "%s", a->bones[hb].name);
            for (int b = 0; b < a->bone_count; b++) {
                if (b == hb || !armature_bone_is_ancestor(a, hb, b) || (slider && slider[b])) continue;
                const char* n = a->bones[b].name;
                int side = a->bones[b].head.x >= a->bones[hb].head.x ? 0 : 1;
                if (jb < 0 && is_jaw_name(n)) jb = b;
                if (is_eye_name(n) && !is_eye_helper(n) && eb[side] < 0) eb[side] = b;
                int lid = lid_of_name(&a->bones[b]);
                if (lid >= 0 && fabsf(a->bones[b].head.x - a->bones[hb].head.x) > 1e-4f) {
                    int p = a->bones[b].parent; // the chain's root: a lid under a lid is its tip
                    bool under_lid = p >= 0 && lid_of_name(&a->bones[p]) >= 0;
                    if (!under_lid && lb[side][lid] < 0) lb[side][lid] = b;
                }
            }
            // the two eyes are each other's mirror: a role or a name on something else beside the eye (Foxy's "Eye.R"
            // under the snout while the eye is "Eye.R.001") gives way to the eye bone that mirrors the other one
            if (eb[0] >= 0 && eb[1] >= 0) {
                float tol = 0.15f * fmaxf(v3_len(v3_sub(a->bones[hb].tail, a->bones[hb].head)), 1e-3f);
                float cx = a->bones[hb].head.x;
                vec3 h0 = a->bones[eb[0]].head, h1 = a->bones[eb[1]].head;
                vec3 m0 = v3(2.0f * cx - h0.x, h0.y, h0.z);
                if (v3_len(v3_sub(m0, h1)) > tol) {
                    int best[2] = { eb[0], eb[1] };
                    float berr = 1e30f;
                    for (int keep = 0; keep < 2; keep++) {
                        vec3 k = a->bones[eb[keep]].head, want = v3(2.0f * cx - k.x, k.y, k.z);
                        for (int b = 0; b < a->bone_count; b++) {
                            if (b == hb || b == eb[keep] || !armature_bone_is_ancestor(a, hb, b) || (slider && slider[b])) continue;
                            const char* n = a->bones[b].name;
                            int side = a->bones[b].head.x >= cx ? 0 : 1;
                            if (side == keep || !is_eye_name(n) || is_eye_helper(n)) continue;
                            float err = v3_len(v3_sub(a->bones[b].head, want)) + 1e-4f * (float)bone_depth(a, b);
                            if (err < berr) {
                                berr = err;
                                best[keep] = eb[keep], best[1 - keep] = b;
                            }
                        }
                    }
                    if (berr <= tol) eb[0] = best[0], eb[1] = best[1];
                }
            }
        }
        free(slider);
        if (jb >= 0) fi->jaw = true, snprintf(fi->jaw_bone, sizeof fi->jaw_bone, "%s", a->bones[jb].name);
        if (hb >= 0) fi->head_len = v3_len(v3_sub(a->bones[hb].tail, a->bones[hb].head));
        // Auto-Rig Pro's face: its controls are moved (the jaw and the lids by their place, as the rig reads them)
        fi->arp = hb >= 0 && armature_find_bone(a, "c_jawbone.x") >= 0 && armature_find_bone(a, "c_eyelid_top.l") >= 0 &&
                  armature_find_bone(a, "c_lips_smile.l") >= 0;
        if (fi->arp) {
            snprintf(fi->jaw_bone, sizeof fi->jaw_bone, "c_jawbone.x"), fi->jaw = true;
            int el = armature_find_bone(a, "c_eye.l"), er = armature_find_bone(a, "c_eye.r");
            if (el >= 0 && er >= 0) eb[0] = el, eb[1] = er; // the eyes by their controls
        }
        // the lids: what turn closes each (about the armature's X; + turns the front down)
        if (!fi->arp) {
            for (int sd = 0; sd < 2; sd++) {
                int up = lb[sd][0], lo = lb[sd][1];
                if (up < 0 && lo < 0) continue;
                float au = up >= 0 ? lid_angle(&a->bones[up]) : 0.0f, al = lo >= 0 ? lid_angle(&a->bones[lo]) : 0.0f;
                float meet;
                if (up >= 0 && lo >= 0) meet = al + 0.4f * (au - al); // the upper lid does most of a blink
                else if (up >= 0) meet = -fmaxf(10.0f, 0.5f * fabsf(au)); // alone: past the eye's middle
                else meet = fmaxf(10.0f, 0.5f * fabsf(al));
                for (int l = 0; l < 2; l++) {
                    int b = l ? lo : up;
                    if (b < 0) continue;
                    float close = (l ? al : au) - meet;
                    float mag = clampf(fabsf(close), 15.0f, 120.0f);
                    fi->lid_close[sd][l] = l ? -mag : mag; // the upper goes down (+X), the lower up
                    snprintf(fi->lid_bone[sd][l], sizeof fi->lid_bone[sd][l], "%s", a->bones[b].name);
                    fi->lids = true;
                }
            }
        }
        // the tongue: its controls when the rig has them (Auto-Rig Pro's c_tong_*), else its bones; the chain's root
        for (int pass = 0; pass < 2 && hb >= 0 && !fi->tongue; pass++) {
            int root = -1;
            float len = 0;
            for (int b = 0; b < a->bone_count; b++) {
                const char* n = a->bones[b].name;
                if (!is_tongue_name(n) || !armature_bone_is_ancestor(a, hb, b)) continue;
                if ((pass == 0) != (strncmp(n, "c_", 2) == 0)) continue;
                len += v3_len(v3_sub(a->bones[b].tail, a->bones[b].head));
                int p = a->bones[b].parent;
                if (root < 0 || !(p >= 0 && is_tongue_name(a->bones[p].name))) {
                    if (root < 0 || armature_bone_is_ancestor(a, b, root)) root = b;
                }
            }
            if (root >= 0 && len > 1e-5f) {
                fi->tongue = true, fi->tongue_len = len;
                snprintf(fi->tongue_bone, sizeof fi->tongue_bone, "%s", a->bones[root].name);
            }
        }
        for (int e = 0; e < 2; e++)
            if (eb[e] >= 0) snprintf(fi->eye_bone[e], sizeof fi->eye_bone[e], "%s", a->bones[eb[e]].name);
        fi->eyes = eb[0] >= 0 && eb[1] >= 0;
    }
    // the keys
    for (int i = 0; i < fi->mesh_count; i++) {
        const Mesh* m = &s->meshes[s->objects[fi->meshes[i]].mesh];
        if (!m->sk) continue;
        for (int k = 1; k < m->sk->count; k++) {
            if (arkit_of_name(m->sk->keys[k].name) >= 0) fi->arkit_keys++;
            else if (is_fx_key(m->sk->keys[k].name)) fi->fx_keys++;
            else fi->other_keys++;
        }
    }
    // the face bones and the controls: MC7's reading of the character
    if (a && fi->head_bone[0] && fi->mesh_count > 0) {
        char err[128];
        MfChar* c = mf_char_new(s, fi->arm, fi->meshes, fi->mesh_count, fi->head_bone, true, err, sizeof err);
        if (c) {
            fi->face_bones = mf_char_bone_count(c);
            fi->controls = mf_char_ctrl_count(c);
            mf_char_free(c);
        }
    }
    int real_bones = 0; // the face bones beyond the jaw and the eyes
    if (a && fi->face_bones > 0) {
        char err[128];
        MfChar* c = mf_char_new(s, fi->arm, fi->meshes, fi->mesh_count, fi->head_bone, false, err, sizeof err);
        for (int b = 0; c && b < mf_char_bone_count(c); b++) {
            const char* n = mf_char_bone_name(c, b);
            if (strcmp(n, fi->jaw_bone) == 0 || strcmp(n, fi->eye_bone[0]) == 0 || strcmp(n, fi->eye_bone[1]) == 0) continue;
            bool lid = false; // the lids found above are moved by the map, like the jaw and the eyes
            for (int sd = 0; sd < 2 && !lid; sd++)
                for (int l = 0; l < 2 && !lid; l++) lid = fi->lid_bone[sd][l][0] && strcmp(n, fi->lid_bone[sd][l]) == 0;
            if (lid) continue;
            real_bones++;
        }
        mf_char_free(c);
    }
    int keys = fi->arkit_keys + fi->other_keys;
    if (fi->controls > 0) fi->kind = MRT_FACE_CONTROLS;
    else if (real_bones > 0 && keys > 0) fi->kind = MRT_FACE_MIXED;
    else if (real_bones > 0) fi->kind = MRT_FACE_BONES;
    else if (fi->arkit_keys >= 26) fi->kind = MRT_FACE_ARKIT;
    else if (keys > 0) fi->kind = MRT_FACE_KEYS;
    else if (fi->jaw || fi->eyes || fi->lids) fi->kind = MRT_FACE_BONES;
    else fi->kind = MRT_FACE_NONE;
    return fi->mesh_count > 0 || fi->arm >= 0;
}

void mrt_face_summary(const MrtFaceInfo* fi, char* out, size_t cap) {
    snprintf(out, cap, TR("Rosto: %s (%d shape keys ARKit, %d outras, %d ossos, %d controles)"), TR(mrt_face_kind_name(fi->kind)),
             fi->arkit_keys, fi->other_keys, fi->face_bones, fi->controls);
    if (fi->tongue) {
        size_t l = strlen(out);
        snprintf(out + l, cap - l, TR(", língua: %s"), fi->tongue_bone);
    }
    if (fi->lids) {
        int n = 0;
        for (int sd = 0; sd < 2; sd++)
            for (int l = 0; l < 2; l++) n += fi->lid_bone[sd][l][0] ? 1 : 0;
        size_t l = strlen(out);
        snprintf(out + l, cap - l, TR(", pálpebras: %d ossos"), n);
    }
}

int mrt_face_mode_for(const MrtFaceInfo* fi, bool has_points) {
    switch (fi->kind) {
    case MRT_FACE_ARKIT: return MRT_FMODE_MAP; // the tracker's calibrated values straight: measured better than the solver
    case MRT_FACE_KEYS: case MRT_FACE_MIXED: case MRT_FACE_CONTROLS: return has_points ? MRT_FMODE_SOLVE : MRT_FMODE_MAP;
    case MRT_FACE_BONES:
        if (fi->arp) return MRT_FMODE_MAP; // its controls by the map: steadier than fitting 48 bones to the points
    {
        int simple = (fi->jaw ? 1 : 0) + (fi->eyes ? 2 : 0); // the jaw, the eyes and the lids go by the map
        for (int sd = 0; sd < 2; sd++)
            for (int l = 0; l < 2; l++) simple += fi->lid_bone[sd][l][0] ? 1 : 0;
        return has_points && fi->face_bones > simple ? MRT_FMODE_SOLVE : MRT_FMODE_MAP;
    }
    default: return MRT_FMODE_OFF;
    }
}

// --- The default map -----------------------------------------------------------------------------------------------------
static void map_add(MrtProfile* p, int src, int kind, const char* target, int axis, float amount) {
    if (p->map_count >= MRT_MAP_MAX || src < 0) return;
    MrtMapEntry* e = &p->map[p->map_count++];
    memset(e, 0, sizeof *e);
    e->src = src, e->kind = kind, e->axis = axis, e->amount = amount, e->on = true;
    snprintf(e->target, sizeof e->target, "%s", target);
    mrt_curve_identity(e->curve);
}

// Auto-Rig Pro's face controls from the 52 ARKit values. Each move is along an armature axis (X the character's left,
// -Y its front, Z up), in meters for a head bone of 0.1985 (the user's "Man", the rig it was measured on: a control
// moved one at a time and the face looked at), scaled by the head's length. The jaw opens and the lids close by moving
// their controls down (turning them does nothing on these rigs).
static void arp_add(MrtProfile* p, const char* shape, const char* bone, int axis, float m, float k) {
    map_add(p, face_arkit_find(shape), MRT_FT_BONE_LOC, bone, axis, m * k);
}
static void arp_map(const MrtFaceInfo* fi, MrtProfile* p) {
    float k = fi->head_len > 0.01f ? fi->head_len / 0.1985f : 1.0f;
    for (int sd = 0; sd < 2; sd++) {
        const char* S = sd ? "Right" : "Left";
        const char* b = sd ? ".r" : ".l";
        float out = sd ? -1.0f : 1.0f; // outwards along X
        char shape[40], bone[40];
#define ARP(sh, bn, ax, m)                                   \
    snprintf(shape, sizeof shape, "%s%s", sh, S);            \
    snprintf(bone, sizeof bone, "%s%s", bn, b);              \
    arp_add(p, shape, bone, ax, m, k);
        ARP("eyeBlink", "c_eyelid_top", 2, -0.028f)
        ARP("eyeBlink", "c_eyelid_bot", 2, 0.004f)
        ARP("eyeWide", "c_eyelid_top", 2, 0.006f)
        ARP("eyeSquint", "c_eyelid_bot", 2, 0.006f)
        ARP("browDown", "c_eyebrow_full", 2, -0.008f)
        ARP("browOuterUp", "c_eyebrow_03", 2, 0.010f)
        ARP("mouthSmile", "c_lips_smile", 2, 0.010f)
        ARP("mouthSmile", "c_lips_smile", 0, 0.004f * out)
        ARP("mouthFrown", "c_lips_smile", 2, -0.008f)
        ARP("mouthStretch", "c_lips_smile", 0, 0.008f * out)
        ARP("mouthDimple", "c_lips_smile", 0, 0.004f * out)
        ARP("mouthUpperUp", "c_lips_top", 2, 0.005f)
        ARP("mouthLowerDown", "c_lips_bot", 2, -0.005f)
        ARP("cheekSquint", "c_cheek_smile", 2, 0.005f)
        ARP("noseSneer", "c_cheek_smile", 2, 0.004f)
#undef ARP
        snprintf(bone, sizeof bone, "c_eyebrow_01%s", b);
        arp_add(p, "browInnerUp", bone, 2, 0.010f, k);
        snprintf(bone, sizeof bone, "c_cheek_inflate%s", b);
        arp_add(p, "cheekPuff", bone, 0, 0.010f * out, k);
        snprintf(bone, sizeof bone, "c_lips_smile%s", b);
        arp_add(p, "mouthPucker", bone, 0, -0.007f * out, k);
    }
    arp_add(p, "jawOpen", "c_jawbone.x", 2, -0.028f, k);
    arp_add(p, "jawLeft", "c_jawbone.x", 0, 0.010f, k);
    arp_add(p, "jawRight", "c_jawbone.x", 0, -0.010f, k);
    arp_add(p, "jawForward", "c_jawbone.x", 1, -0.010f, k);
    arp_add(p, "mouthClose", "c_lips_top.x", 2, -0.004f, k);
    arp_add(p, "mouthClose", "c_lips_bot.x", 2, 0.004f, k);
    arp_add(p, "mouthPucker", "c_lips_top.x", 1, -0.006f, k);
    arp_add(p, "mouthPucker", "c_lips_bot.x", 1, -0.006f, k);
    arp_add(p, "mouthFunnel", "c_lips_top.x", 2, 0.004f, k);
    arp_add(p, "mouthFunnel", "c_lips_bot.x", 2, -0.004f, k);
    arp_add(p, "mouthFunnel", "c_lips_top.x", 1, -0.005f, k);
    arp_add(p, "mouthFunnel", "c_lips_bot.x", 1, -0.005f, k);
    arp_add(p, "mouthLeft", "c_lips_top.x", 0, 0.006f, k);
    arp_add(p, "mouthLeft", "c_lips_bot.x", 0, 0.006f, k);
    arp_add(p, "mouthRight", "c_lips_top.x", 0, -0.006f, k);
    arp_add(p, "mouthRight", "c_lips_bot.x", 0, -0.006f, k);
    arp_add(p, "mouthShrugUpper", "c_lips_top.x", 2, 0.003f, k);
    arp_add(p, "mouthShrugLower", "c_lips_bot.x", 2, 0.004f, k);
}

// The character's own expressions, their entries and the routes stay; the built-in expressions' entries go
static void keep_own(MrtProfile* p) {
    int n = 0;
    for (int i = 0; i < p->map_count; i++) {
        const MrtMapEntry* e = &p->map[i];
        if (e->kind == MRT_FT_EXPR || e->kind == MRT_FT_ROUTE || e->src >= MRT_EXPR_ARKIT) p->map[n++] = *e;
    }
    p->map_count = n;
}

// The face's shape key names, each once, in the meshes' order. Returns how many.
static int face_key_names(Scene* s, const MrtFaceInfo* fi, char (*out)[64], int cap) {
    int n = 0;
    for (int i = 0; i < fi->mesh_count; i++) {
        const Mesh* m = &s->meshes[s->objects[fi->meshes[i]].mesh];
        for (int k = 1; m->sk && k < m->sk->count; k++) {
            const char* name = m->sk->keys[k].name;
            bool dup = false;
            for (int q = 0; q < n && !dup; q++) dup = strcmp(out[q], name) == 0;
            if (dup || n >= cap) continue;
            snprintf(out[n++], 64, "%s", name);
        }
    }
    return n;
}

// An unsided name the character also has with sides ("OlhoFecha" beside "OlhoFecha.L" / ".R"): the sided ones take
// the expression (both would close the eye twice)
static bool has_sided_variant(char (*names)[64], int n, const char* name) {
    char b[96], fb[96], fn[96];
    if (name_side(name, b, sizeof b) >= 0) return false;
    name_fold(b, fn, sizeof fn);
    for (int i = 0; i < n && fn[0]; i++) {
        if (name_side(names[i], b, sizeof b) < 0) continue;
        name_fold(b, fb, sizeof fb);
        if (strcmp(fb, fn) == 0) return true;
    }
    return false;
}

// A preset's rows onto one key (by its name): the entries added. sure: as the row says (else all suggestions).
static int preset_rows(MrtProfile* p, int preset, const char* key, bool use_sure) {
    int made = 0;
    for (int r = 0; preset >= 0 && preset < mrt_face_preset_count() && r < k_presets[preset].n; r++) {
        const PresetRow* row = &k_presets[preset].rows[r];
        if (!same_key_name(row->key, key)) continue;
        int a = face_arkit_find(row->arkit);
        if (a < 0 || p->map_count >= MRT_MAP_MAX) continue;
        map_add(p, a, MRT_FT_KEY, key, 0, row->w);
        p->map[p->map_count - 1].sure = use_sure && row->sure;
        made++;
    }
    return made;
}

// The face's bones by turns and moves: Auto-Rig Pro's controls, the jaw, the tongue, the eyes
static void auto_bones(const MrtFaceInfo* fi, MrtProfile* p) {
    if (fi->arp) arp_map(fi, p);
    // the jaw opens about X (the chin down), the eyes turn about Z (yaw) and X (pitch)
    if (fi->jaw && !fi->arp) map_add(p, face_arkit_find("jawOpen"), MRT_FT_BONE_ROT, fi->jaw_bone, 0, 25.0f);
    if (fi->tongue) { // out: the chain slides forward (-Y, the character's front) and its tip drops a little
        map_add(p, face_arkit_find("tongueOut"), MRT_FT_BONE_LOC, fi->tongue_bone, 1, -0.6f * fi->tongue_len);
        map_add(p, face_arkit_find("tongueOut"), MRT_FT_BONE_ROT, fi->tongue_bone, 0, 20.0f);
    }
    for (int e = 0; e < 2; e++) {
        if (!fi->eye_bone[e][0]) continue;
        const char* sd = e ? "Right" : "Left";
        char nm[32];
        snprintf(nm, sizeof nm, "eyeLookOut%s", sd);
        map_add(p, face_arkit_find(nm), MRT_FT_BONE_ROT, fi->eye_bone[e], 2, e ? -30.0f : 30.0f);
        snprintf(nm, sizeof nm, "eyeLookIn%s", sd);
        map_add(p, face_arkit_find(nm), MRT_FT_BONE_ROT, fi->eye_bone[e], 2, e ? 30.0f : -30.0f);
        snprintf(nm, sizeof nm, "eyeLookUp%s", sd);
        map_add(p, face_arkit_find(nm), MRT_FT_BONE_ROT, fi->eye_bone[e], 0, -25.0f);
        snprintf(nm, sizeof nm, "eyeLookDown%s", sd);
        map_add(p, face_arkit_find(nm), MRT_FT_BONE_ROT, fi->eye_bone[e], 0, 25.0f);
    }
    // the lids (bones of their own, not Auto-Rig Pro's): a blink closes them by the turn measured on the rig, a squint
    // lifts the lower one (the cheek pushing it) and lowers the upper a little, wide eyes open the upper past its rest
    for (int e = 0; e < 2; e++) {
        const char* sd = e ? "Right" : "Left";
        char nm[32];
        for (int l = 0; l < 2; l++) {
            if (!fi->lid_bone[e][l][0]) continue;
            float c = fi->lid_close[e][l];
            snprintf(nm, sizeof nm, "eyeBlink%s", sd);
            map_add(p, face_arkit_find(nm), MRT_FT_BONE_ROT, fi->lid_bone[e][l], 0, c);
            snprintf(nm, sizeof nm, "eyeSquint%s", sd);
            map_add(p, face_arkit_find(nm), MRT_FT_BONE_ROT, fi->lid_bone[e][l], 0, (l ? 0.5f : 0.15f) * c);
            snprintf(nm, sizeof nm, "eyeWide%s", sd);
            map_add(p, face_arkit_find(nm), MRT_FT_BONE_ROT, fi->lid_bone[e][l], 0, (l ? -0.2f : -0.3f) * c);
        }
    }
}

// --- What the character lacks: read by what it has ----------------------------------------------------------------------
// A character seldom has every part: a jaw without lips, the outer brows without the inner one. An ARKit value with no
// target of its own goes, when it means something for a part the character does have, onto that part's targets (as
// suggestions, yellow in the Retarget window):
//  - nothing that shuts the lips (no target of mouthClose; a funnel or pucker key does not): mouthClose is the lips
//    shut while the jaw is open, so it closes the jaw back (−0.9 of what jawOpen opens; a mouth-open key the same);
//  - no inner brow: browInnerUp lifts both outer brows by half.
// A shape key with the exact ARKit name is left alone: the mesh follows ARKit, its key takes the value straight (as
// the FBX of the tracker gives it); only bones, aliases, the studio names and the sliders are read this way.
static bool arkit_moves(const MrtProfile* p, int a) {
    for (int i = 0; i < p->map_count; i++) {
        const MrtMapEntry* e = &p->map[i];
        if (e->src == a && e->on && mrt_entry_moves(e)) return true;
    }
    return false;
}
static int route_onto(MrtProfile* p, int from, int to, float w) {
    int n = p->map_count, made = 0;
    for (int i = 0; i < n && from >= 0 && to >= 0; i++) {
        MrtMapEntry e = p->map[i];
        if (e.src != from || !e.on || !mrt_entry_moves(&e) || p->map_count >= MRT_MAP_MAX) continue;
        if (e.kind == MRT_FT_KEY && arkit_of_name(e.target) == from) continue; // the ARKit key itself: straight
        e.src = to, e.amount *= w, e.from *= w, e.sure = false;
        p->map[p->map_count++] = e;
        made++;
    }
    return made;
}
int mrt_face_fill_missing(MrtProfile* p) {
    int made = 0;
    // a funnel or a pucker key does not shut the lips: only a target of mouthClose itself does
    if (!arkit_moves(p, face_arkit_find("mouthClose"))) made += route_onto(p, face_arkit_find("jawOpen"), face_arkit_find("mouthClose"), -0.9f);
    int inner = face_arkit_find("browInnerUp");
    if (inner >= 0 && !arkit_moves(p, inner)) {
        made += route_onto(p, face_arkit_find("browOuterUpLeft"), inner, 0.5f);
        made += route_onto(p, face_arkit_find("browOuterUpRight"), inner, 0.5f);
    }
    return made;
}

int mrt_face_auto_map(Scene* s, const MrtFaceInfo* fi, MrtProfile* p) {
    keep_own(p);
    int kept = p->map_count;
    // the keys: by ARKit name, else by a known alias, else read in Portuguese (the studio characters' names first)
    char (*names)[64] = malloc(sizeof(char[64]) * MRT_MAP_MAX);
    int nn = names ? face_key_names(s, fi, names, MRT_MAP_MAX) : 0;
    for (int i = 0; i < nn; i++) {
        const char* name = names[i];
        float amount = 1.0f;
        int a = arkit_of_name(name);
        bool exact = a >= 0;
        if (a < 0) a = alias_of_name(name, &amount);
        if (a >= 0) {
            map_add(p, a, MRT_FT_KEY, name, 0, amount);
            if (exact && p->map_count > 0) p->map[p->map_count - 1].sure = true; // the ARKit name itself: no doubt
            continue;
        }
        if (has_sided_variant(names, nn, name) || preset_rows(p, 0, name, false) > 0) continue;
        int ar[8];
        float w[8];
        int n = mrt_face_pt_of_name(name, ar, w, 8);
        for (int k = 0; k < n; k++) map_add(p, ar[k], MRT_FT_KEY, name, 0, w[k]);
    }
    free(names);
    auto_bones(fi, p);
    mrt_face_keys_to_drives(s, fi, p);
    mrt_face_fill_missing(p);
    return p->map_count - kept;
}

int mrt_face_preset_map(Scene* s, const MrtFaceInfo* fi, MrtProfile* p, int preset) {
    if (preset < 0 || preset >= mrt_face_preset_count()) return 0;
    keep_own(p);
    int kept = p->map_count;
    char (*names)[64] = malloc(sizeof(char[64]) * MRT_MAP_MAX);
    int nn = names ? face_key_names(s, fi, names, MRT_MAP_MAX) : 0;
    for (int i = 0; i < nn; i++)
        if (!has_sided_variant(names, nn, names[i])) preset_rows(p, preset, names[i], true);
    free(names);
    auto_bones(fi, p); // the jaw, the eyes and the tongue as the automatic map moves them
    mrt_face_keys_to_drives(s, fi, p);
    mrt_face_fill_missing(p);
    return p->map_count - kept;
}

// --- Shape keys driven by bones (a face panel's sliders) ----------------------------------------------------------------
// One variable of a driver read as a channel of a bone of the face's armature: what moving it means for the map entry,
// the variable's value at the channel's rest and how far the channel may go from it (its Limit Location / Rotation).
typedef struct DriveVar {
    int bone, kind, axis;
    bool local;
    float rest, lo, hi;            // lo..hi: the moves from the rest the channel allows (1e30: no limit)
} DriveVar;

static bool drive_var(Scene* s, const MrtFaceInfo* fi, const Armature* a, const DriverVar* v, DriveVar* out) {
    memset(out, 0, sizeof *out);
    out->lo = -1e30f, out->hi = 1e30f;
    const DriverTarget* t = &v->t[0];
    if (t->object != fi->arm || !t->bone[0] || (v->flags & DVARF_SELF)) return false;
    int b = armature_find_bone(a, t->bone);
    if (b < 0) return false;
    out->bone = b;
    int i = -1;
    if (v->type == DVAR_SINGLE_PROP) { // 'pose.bones["X"].location[1]', 'pose.bones["X"].rotation_euler[2]'
        if (t->channel >= CH_LOC_X && t->channel <= CH_LOC_Z) out->kind = MRT_FT_BONE_LOC, out->axis = t->channel - CH_LOC_X;
        else if (t->channel == CH_PROP && sscanf(t->prop, "rotation_euler[%d]", &i) == 1 && i >= 0 && i <= 2) out->kind = MRT_FT_BONE_ROT, out->axis = i;
        else return false;
        out->local = true;
    } else if (v->type == DVAR_TRANSFORM) {
        bool euler = v->rot_mode == DROT_EULER || (v->rot_mode >= DROT_EULER_XYZ && v->rot_mode <= DROT_EULER_ZYX);
        if (t->transform >= DT_LOC_X && t->transform <= DT_LOC_Z) out->kind = MRT_FT_BONE_LOC, out->axis = t->transform - DT_LOC_X;
        else if (t->transform >= DT_ROT_X && t->transform <= DT_ROT_Z && euler && (t->space == DSPACE_LOCAL || t->space == DSPACE_TRANSFORM))
            out->kind = MRT_FT_BONE_ROT, out->axis = t->transform - DT_ROT_X;
        else return false;
        out->local = t->space == DSPACE_LOCAL || t->space == DSPACE_TRANSFORM;
        if (!out->local) { // the armature's (or the world's) place of the bone at rest
            vec3 h = a->bones[b].head;
            if (t->space == DSPACE_WORLD) h = mat4_mul_point(object_matrix(&s->objects[fi->arm]), h);
            out->rest = out->axis == 0 ? h.x : out->axis == 1 ? h.y : h.z;
        }
    } else return false;
    // the channel's limits (its own space)
    for (int c = 0; out->local && c < a->bones[b].con_count; c++) {
        const BoneConstraint* k = &a->bones[b].cons[c];
        int want = out->kind == MRT_FT_BONE_LOC ? CON_LIMIT_LOCATION : CON_LIMIT_ROTATION;
        if (k->type != want || !k->enabled || k->influence < 0.5f || !k->axis[out->axis]) continue;
        out->lo = fmaxf(out->lo, k->min[out->axis]), out->hi = fminf(out->hi, k->max[out->axis]);
    }
    return true;
}

static float drive_value(const Driver* drv, const DriverExpr* ex, const float* vals, float klo, float khi) {
    float raw = 0.0f;
    int n = drv->var_count;
    switch (drv->type) {
    case DRIVER_AVERAGE:
    case DRIVER_SUM:
        for (int v = 0; v < n; v++) raw += vals[v];
        if (drv->type == DRIVER_AVERAGE && n) raw /= (float)n;
        break;
    case DRIVER_MIN:
    case DRIVER_MAX:
        raw = n ? vals[0] : 0.0f;
        for (int v = 1; v < n; v++) raw = drv->type == DRIVER_MIN ? fminf(raw, vals[v]) : fmaxf(raw, vals[v]);
        break;
    default: {
        bool ok = true;
        raw = ex ? driver_expr_eval(ex, vals, 1.0f, &ok) : 0.0f;
        if (!ok) raw = 0.0f;
        break;
    }
    }
    return clampf(driver_curve_value(drv, raw), klo, khi);
}

// The key against one variable moved from its rest (the others at theirs): the side and the move that take the key
// furthest up (to its 1 at most), and the curve that keeps the key linear in the expression. Returns the key's rise.
#define DRIVE_STEPS 256
static float drive_solve(const Driver* drv, const DriverExpr* ex, float* vals, int v, const DriveVar* dv, float klo, float khi, MrtKeyDrive* out) {
    float base = vals[v];
    float v0 = drive_value(drv, ex, vals, klo, khi);
    float best = 0.0f, best_reach = 0.0f;
    int best_side = 0;
    for (int side = 1; side >= -1; side -= 2) {
        float lim = side > 0 ? dv->hi : -dv->lo;
        float R = dv->kind == MRT_FT_BONE_LOC ? 0.5f : 1.5708f, reach = 0.0f, vmax = v0;
        for (int tries = 0; tries < 4; tries++) {
            reach = fminf(lim, R);
            if (!(reach > 1e-6f)) break;
            vmax = v0;
            for (int k = 1; k <= DRIVE_STEPS; k++) {
                vals[v] = base + (float)side * reach * (float)k / DRIVE_STEPS;
                vmax = fmaxf(vmax, drive_value(drv, ex, vals, klo, khi));
            }
            if (vmax >= fminf(khi, 1.0f) - 1e-3f || lim <= R) break; // the key's top, or the channel's limit
            R *= 2.0f;
        }
        vals[v] = base;
        float gain = fminf(vmax, 1.0f) - v0;
        if (reach > 1e-6f && gain > best + 1e-4f) best = gain, best_side = side, best_reach = reach;
    }
    if (best < 0.05f) return 0.0f;
    // the moves at which the key passes 0, .25, .5, .75 and 1 of its way up (the first time)
    float T = v0 + best, x[5] = { 0 };
    float prev_x = 0.0f, prev_v = v0;
    int i = 1;
    for (int k = 1; k <= DRIVE_STEPS && i <= 4; k++) {
        float xx = best_reach * (float)k / DRIVE_STEPS;
        vals[v] = base + (float)best_side * xx;
        float vv = drive_value(drv, ex, vals, klo, khi);
        while (i <= 4 && vv >= v0 + (T - v0) * (float)i * 0.25f - 1e-6f) {
            // the crossing between the two samples, by halves (the key clamped at its top is flat after it)
            float want = v0 + (T - v0) * (float)i * 0.25f - 1e-6f, lo = prev_x, hi = xx;
            (void)prev_v;
            for (int it = 0; it < 24; it++) {
                float mid = 0.5f * (lo + hi);
                vals[v] = base + (float)best_side * mid;
                if (drive_value(drv, ex, vals, klo, khi) >= want) hi = mid;
                else lo = mid;
            }
            vals[v] = base + (float)best_side * xx;
            x[i++] = hi;
        }
        prev_x = xx, prev_v = vv;
    }
    vals[v] = base;
    for (; i <= 4; i++) x[i] = best_reach;
    if (!(x[4] > 1e-7f)) return 0.0f;
    out->kind = dv->kind, out->axis = dv->axis, out->local = dv->local;
    out->amount = (float)best_side * x[4] * (dv->kind == MRT_FT_BONE_ROT ? (float)(180.0 / 3.14159265358979) : 1.0f);
    for (int c = 0; c < 5; c++) out->curve[c] = x[c] / x[4];
    out->rest_value = v0, out->top_value = T;
    return best;
}

bool mrt_face_key_drive(Scene* s, const MrtFaceInfo* fi, const char* key, MrtKeyDrive* out) {
    memset(out, 0, sizeof *out);
    out->driver = -1;
    Armature* a = fi->arm >= 0 && fi->arm < s->object_count ? object_armature(s, &s->objects[fi->arm]) : NULL;
    if (!a || !key || !key[0]) return false;
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(key, path, sizeof path);
    int d = -1, mesh = -1;
    for (int i = 0; i < fi->mesh_count && d < 0; i++)
        for (int k = 0; k < s->rig.driver_count && d < 0; k++) {
            const Driver* drv = &s->rig.drivers[k];
            if (drv->object == fi->meshes[i] && drv->enabled && drv->channel == CH_PROP && strcmp(drv->prop, path) == 0) d = k, mesh = fi->meshes[i];
        }
    if (d < 0) return false;
    const Driver* drv = &s->rig.drivers[d];
    const Mesh* m = &s->meshes[s->objects[mesh].mesh];
    int kk = shapekey_find(m, key);
    float klo = kk > 0 ? m->sk->keys[kk].slider_min : 0.0f, khi = kk > 0 ? m->sk->keys[kk].slider_max : 1.0f;
    if (!(khi > klo)) klo = 0.0f, khi = 1.0f;
    static DriverExpr ex;
    bool has_ex = false;
    if (drv->type == DRIVER_EXPR) {
        const char* names[TL_DRIVER_VARS];
        for (int v = 0; v < drv->var_count; v++) names[v] = drv->vars[v].name;
        char err[128];
        if (!driver_expr_compile(drv->expr, names, drv->var_count, &ex, err, (int)sizeof err)) return false;
        has_ex = true;
    }
    // every variable at its rest (a bone's channel), or as the rig last had it (a property, a distance...)
    float vals[TL_DRIVER_VARS] = { 0 };
    DriveVar dv[TL_DRIVER_VARS];
    bool is_bone[TL_DRIVER_VARS] = { false };
    for (int v = 0; v < drv->var_count && v < TL_DRIVER_VARS; v++) {
        is_bone[v] = drive_var(s, fi, a, &drv->vars[v], &dv[v]);
        vals[v] = is_bone[v] ? dv[v].rest : (drv->vars[v].flags & DVARF_SELF) ? 0.0f : rig_driver_var_value(s, d, v);
    }
    // the variable that raises the key most (a tie: the bone on the key's side, else the first)
    char kb[96], bb[96];
    int kside = name_side(key, kb, sizeof kb);
    float best = 0.0f;
    bool best_side_ok = false;
    for (int v = 0; v < drv->var_count && v < TL_DRIVER_VARS; v++) {
        if (!is_bone[v]) continue;
        MrtKeyDrive cand = *out;
        float g = drive_solve(drv, has_ex ? &ex : NULL, vals, v, &dv[v], klo, khi, &cand);
        if (g <= 0.0f) continue;
        bool side_ok = kside >= 0 && name_side(a->bones[dv[v].bone].name, bb, sizeof bb) == kside;
        if (g > best + 1e-3f || (fabsf(g - best) <= 1e-3f && side_ok && !best_side_ok)) {
            best = g, best_side_ok = side_ok;
            *out = cand;
            snprintf(out->bone, sizeof out->bone, "%s", a->bones[dv[v].bone].name);
        }
    }
    out->driver = best > 0.0f ? d : -1;
    return best > 0.0f;
}

int mrt_face_keys_to_drives(Scene* s, const MrtFaceInfo* fi, MrtProfile* p) {
    if (fi->arm < 0) return 0;
    int changed = 0;
    bool conv[MRT_MAP_MAX] = { false };
    for (int i = 0; i < p->map_count; i++) {
        MrtMapEntry* e = &p->map[i];
        MrtKeyDrive d;
        if (e->kind != MRT_FT_KEY || !mrt_face_key_drive(s, fi, e->target, &d)) continue;
        // the key's values at the expression's 0 and 1 (its from / amount, 1 = the key's top) as the slider's moves,
        // the key's own curve read through the driver's
        float c[5];
        for (int k = 0; k < 5; k++) c[k] = mrt_curve_eval(d.curve, clampf(mrt_curve_eval(e->curve, (float)k * 0.25f), 0.0f, 1.0f));
        float from = e->from, to = e->amount;
        e->kind = d.kind, e->axis = d.axis, e->local = d.local;
        snprintf(e->target, sizeof e->target, "%s", d.bone);
        e->from = d.amount * from, e->amount = d.amount * to;
        memcpy(e->curve, c, sizeof c);
        conv[i] = true;
        changed++;
    }
    // one expression on one channel twice (BocaAbre and DenteAbre both from the jaw: the same slider) is one move, the
    // bigger one
    for (int i = 0; i < p->map_count; i++)
        for (int j = p->map_count - 1; j > i; j--) {
            MrtMapEntry *x = &p->map[i], *y = &p->map[j];
            if (!(conv[i] || conv[j]) || x->src != y->src || x->kind != y->kind || x->kind == MRT_FT_KEY || !mrt_entry_moves(x) || x->axis != y->axis ||
                x->local != y->local || strcmp(x->target, y->target) != 0)
                continue;
            if (fabsf(y->amount) > fabsf(x->amount)) *x = *y, conv[i] = true;
            x->sure = x->sure && y->sure;
            memmove(&p->map[j], &p->map[j + 1], sizeof p->map[0] * (size_t)(p->map_count - j - 1));
            memmove(&conv[j], &conv[j + 1], sizeof conv[0] * (size_t)(p->map_count - j - 1));
            p->map_count--;
        }
    return changed;
}

void mrt_expr_values(const MrtProfile* p, const float* arkit, float* out) {
    bool routed[MRT_EXPR_TOTAL] = { false };
    memset(out, 0, sizeof(float) * MRT_EXPR_TOTAL);
    for (int i = 0; i < p->map_count; i++)
        if (p->map[i].kind == MRT_FT_ROUTE && p->map[i].src >= 0 && p->map[i].src < MRT_EXPR_TOTAL) routed[p->map[i].src] = true;
    for (int j = 0; j < MRT_EXPR_ARKIT; j++)
        if (!routed[j]) out[j] = arkit[j];
    for (int i = 0; i < p->map_count; i++) {
        const MrtMapEntry* r = &p->map[i];
        if (r->kind != MRT_FT_ROUTE || !r->on || r->src < 0 || r->src >= MRT_EXPR_TOTAL) continue;
        int a = face_arkit_find(r->target);
        if (a >= 0 && a < MRT_EXPR_ARKIT) out[r->src] += mrt_entry_eval(r, clampf(arkit[a], 0.0f, 1.0f));
    }
    for (int j = 0; j < MRT_EXPR_TOTAL; j++) out[j] = clampf(out[j], 0.0f, 1.0f);
}

// --- The applier ---------------------------------------------------------------------------------------------------------
typedef struct MrtKeyTarget {
    char name[64];
    int obj[MF_MAX_MESHES], key[MF_MAX_MESHES], n;
} MrtKeyTarget;
typedef struct MrtBoneTarget {
    char name[TL_BONE_NAME_LEN];
    int bone;
    float rest_q[4];
} MrtBoneTarget;

struct MrtFace {
    Scene* s;
    MrtFaceInfo fi;
    MrtProfile p;
    int mode;
    // map mode
    int nkt, nbt;
    MrtKeyTarget kt[MRT_MAP_MAX];
    MrtBoneTarget bt[MRT_MAP_MAX];
    int entry_target[MRT_MAP_MAX]; // index into kt (keys) or bt (bones)
    float kval[MRT_MAP_MAX];
    float smooth[MF_ARKIT];
    bool has_smooth;
    // solver mode
    MfChar* ch;
    MfPose pose;
    bool bound, fitted;
    int nctrl_bone;
    int ctrl_bone[MF_MAX_CTRL];
    float last_rms;
};

static Armature* face_arm(MrtFace* f) { return f->fi.arm >= 0 ? object_armature(f->s, &f->s->objects[f->fi.arm]) : NULL; }

static int key_target(MrtFace* f, const char* name) {
    for (int i = 0; i < f->nkt; i++)
        if (strcmp(f->kt[i].name, name) == 0) return i;
    if (f->nkt >= MRT_MAP_MAX) return -1;
    MrtKeyTarget* t = &f->kt[f->nkt];
    memset(t, 0, sizeof *t);
    snprintf(t->name, sizeof t->name, "%s", name);
    for (int i = 0; i < f->fi.mesh_count; i++) {
        Mesh* m = &f->s->meshes[f->s->objects[f->fi.meshes[i]].mesh];
        int k = shapekey_find(m, name);
        if (k > 0 && t->n < MF_MAX_MESHES) t->obj[t->n] = f->fi.meshes[i], t->key[t->n] = k, t->n++;
    }
    if (t->n == 0) return -1;
    return f->nkt++;
}

static int bone_target(MrtFace* f, const char* name) {
    for (int i = 0; i < f->nbt; i++)
        if (strcmp(f->bt[i].name, name) == 0) return i;
    Armature* a = face_arm(f);
    int b = a ? armature_find_bone(a, name) : -1;
    if (b < 0 || f->nbt >= MRT_MAP_MAX) return -1;
    MrtBoneTarget* t = &f->bt[f->nbt];
    snprintf(t->name, sizeof t->name, "%s", name);
    t->bone = b;
    quat_from_mat4(bone_rest_matrix(a->bones[b].head, a->bones[b].tail, a->bones[b].roll), t->rest_q);
    quat_normalize(t->rest_q);
    return f->nbt++;
}

MrtFace* mrt_face_new(Scene* s, const MrtFaceInfo* fi, const MrtProfile* p, char* err, size_t cap) {
    MrtFace* f = calloc(1, sizeof *f);
    if (!f) return snprintf(err, cap, "sem memória"), NULL;
    f->s = s;
    f->fi = *fi;
    f->p = *p;
    f->mode = p->face_mode == MRT_FMODE_AUTO ? mrt_face_mode_for(fi, true) : p->face_mode;
    if (f->mode == MRT_FMODE_SOLVE) {
        if (fi->mesh_count == 0) {
            free(f);
            return snprintf(err, cap, "nenhuma malha do rosto"), NULL;
        }
        f->ch = mf_char_new(s, fi->arm, fi->meshes, fi->mesh_count, fi->head_bone, fi->kind == MRT_FACE_CONTROLS, err, cap);
        if (!f->ch) {
            free(f);
            return NULL;
        }
        mf_pose_rest(f->ch, &f->pose);
        // the controls' bones (keyed instead of the face bones and keys they drive)
        Armature* a = face_arm(f);
        if (a && fi->kind == MRT_FACE_CONTROLS) {
            FaceGuiItem items[MF_MAX_CTRL];
            int n = face_gui_build(a, items, MF_MAX_CTRL);
            for (int i = 0; i < n && f->nctrl_bone < MF_MAX_CTRL; i++) {
                int b = armature_find_bone(a, items[i].bone);
                bool dup = false;
                for (int q = 0; q < f->nctrl_bone; q++) dup |= f->ctrl_bone[q] == b;
                if (b >= 0 && !dup) f->ctrl_bone[f->nctrl_bone++] = b;
            }
        }
    }
    // the map's targets (also in solver mode: the jaw and eyes of a rig the solver does not reach)
    for (int i = 0; i < p->map_count; i++) {
        const MrtMapEntry* e = &p->map[i];
        f->entry_target[i] = -1;
        if (!e->on || !mrt_entry_moves(e) || e->src < 0 || e->src >= MRT_EXPR_TOTAL) continue;
        f->entry_target[i] = e->kind == MRT_FT_KEY ? key_target(f, e->target) : bone_target(f, e->target);
    }
    return f;
}

void mrt_face_free(MrtFace* f) {
    if (!f) return;
    mf_char_free(f->ch);
    free(f);
}

int mrt_face_mode(const MrtFace* f) { return f ? f->mode : MRT_FMODE_OFF; }
MfChar* mrt_face_char(MrtFace* f) { return f ? f->ch : NULL; }

int mrt_face_bind_render(MrtFace* f, const RenderCamera* cam, const float (*lm)[3], const bool* use) {
    if (!f || !f->ch) return 0;
    int n = mf_char_bind_rays(f->ch, cam, lm, use);
    f->bound = n > 100;
    return n;
}

// The eyes' centers of the character (armature space): its eye bones, else guessed on the head bone.
static bool char_eyes(MrtFace* f, vec3 eye[2]) {
    Armature* a = face_arm(f);
    if (!a) return false;
    int eb[2] = { armature_find_bone(a, f->fi.eye_bone[0]), armature_find_bone(a, f->fi.eye_bone[1]) };
    if (eb[0] >= 0 && eb[1] >= 0) {
        eye[0] = a->bones[eb[0]].head, eye[1] = a->bones[eb[1]].head;
        return v3_len(v3_sub(eye[0], eye[1])) > 1e-3f;
    }
    int hb = armature_find_bone(a, f->fi.head_bone);
    if (hb < 0) return false;
    // eyeball meshes (named as eyes): their centers
    Scene* s = f->s;
    mat4 Ai;
    if (!mat4_inverse(object_matrix(&s->objects[f->fi.arm]), &Ai)) Ai = mat4_identity();
    bool got[2] = { false, false };
    for (int i = 0; i < f->fi.mesh_count; i++) {
        const Object* o = &s->objects[f->fi.meshes[i]];
        const Mesh* m = &s->meshes[o->mesh];
        if (!is_eye_name(o->name) || m->vert_count == 0) continue;
        vec3 c = v3(0, 0, 0);
        for (uint32_t v = 0; v < m->vert_count; v++) c = v3_add(c, m->co[v]);
        c = mat4_mul_point(Ai, mat4_mul_point(object_matrix(o), v3_scale(c, 1.0f / (float)m->vert_count)));
        int side = c.x >= a->bones[hb].head.x ? 0 : 1;
        if (!got[side]) eye[side] = c, got[side] = true;
    }
    if (got[0] && got[1] && v3_len(v3_sub(eye[0], eye[1])) > 1e-3f) return true;
    vec3 h = a->bones[hb].head, t = a->bones[hb].tail;
    float len = v3_len(v3_sub(t, h));
    vec3 mid = v3_add(h, v3(0, -0.40f * len, 0.50f * len));
    eye[0] = v3_add(mid, v3(0.16f * len, 0, 0)), eye[1] = v3_add(mid, v3(-0.16f * len, 0, 0));
    return true;
}

int mrt_face_bind_actor(MrtFace* f, const MfActor* actor) {
    if (!f || !f->ch || !actor) return 0;
    vec3 ce[2];
    if (!char_eyes(f, ce)) return 0;
    // the actor's eyes (0 the actor's right, at -X) against the character's (0 its left, at +X)
    vec3 ae[2] = { v3(actor->eye_center[1][0], actor->eye_center[1][1], actor->eye_center[1][2]),
                   v3(actor->eye_center[0][0], actor->eye_center[0][1], actor->eye_center[0][2]) };
    float da = v3_len(v3_sub(ae[0], ae[1]));
    if (!(da > 1e-3f)) da = actor->eye_span_m * 0.68f, ae[0] = v3(da * 0.5f, 0, 0), ae[1] = v3(-da * 0.5f, 0, 0);
    float sc = v3_len(v3_sub(ce[0], ce[1])) / da;
    vec3 amid = v3_scale(v3_add(ae[0], ae[1]), 0.5f), cmid = v3_scale(v3_add(ce[0], ce[1]), 0.5f);
    // a far camera in front of the face (armature -Y), the actor's neutral points placed on the character, projected
    Scene* s = f->s;
    mat4 W = f->fi.arm >= 0 ? object_matrix(&s->objects[f->fi.arm]) : mat4_identity();
    float dist = 4.0f;
    RenderCamera cam;
    memset(&cam, 0, sizeof cam);
    vec3 fwd = v3_norm(mat4_mul_dir(W, v3(0, 1, 0))), up = v3_norm(mat4_mul_dir(W, v3(0, 0, 1)));
    vec3 right = v3_norm(v3_cross(fwd, up));
    cam.pos = v3_sub(mat4_mul_point(W, cmid), v3_scale(fwd, dist));
    cam.fwd = fwd, cam.up = up, cam.right = right;
    cam.width = cam.height = 2000;
    cam.half_w = cam.half_h = 0.06f;
    static float lm[MF_LM][3];
    static bool use[MF_LM];
    for (int i = 0; i < MF_LM; i++) {
        vec3 p = v3(actor->neutral[i][0], actor->neutral[i][1], actor->neutral[i][2]);
        vec3 q = v3_add(cmid, v3_scale(v3_sub(p, amid), sc));
        vec3 d = v3_sub(mat4_mul_point(W, q), cam.pos);
        float z = v3_dot(d, cam.fwd);
        use[i] = z > 0.1f;
        if (!use[i]) continue;
        float sx = v3_dot(d, cam.right) / z / cam.half_w, sy = v3_dot(d, cam.up) / z / cam.half_h;
        lm[i][0] = (sx + 1.0f) * 0.5f * (float)cam.width;
        lm[i][1] = (1.0f - sy) * 0.5f * (float)cam.height;
        lm[i][2] = 0.0f;
    }
    return mrt_face_bind_render(f, &cam, (const float (*)[3])lm, use);
}

bool mrt_face_set_actor(MrtFace* f, const MfActor* actor) {
    if (!f || !f->ch || !actor) return false;
    f->fitted = mf_char_fit_actor(f->ch, actor);
    return f->fitted;
}

// The map: each target's value from its entries. The source's values (gain, smoothing) give the character's
// expressions through the routes (mrt_expr_values); expr_in: the expressions given straight (a test), no routes.
static void map_apply(MrtFace* f, const float* arkit_in, const float* expr_in) {
    Scene* s = f->s;
    float arkit[MF_ARKIT], ev[MRT_EXPR_TOTAL];
    float g = f->p.face_gain > 0.0f ? f->p.face_gain : 1.0f;
    float al = clampf(f->p.face_smooth, 0.0f, 0.95f);
    if (expr_in) {
        for (int i = 0; i < MRT_EXPR_TOTAL; i++) ev[i] = clampf(expr_in[i] * g, 0.0f, 1.0f);
    } else {
        for (int i = 0; i < MF_ARKIT; i++) {
            float v = arkit_in[i] * g;
            if (f->has_smooth && al > 0.0f) v = f->smooth[i] + (1.0f - al) * (v - f->smooth[i]);
            f->smooth[i] = v;
            arkit[i] = v;
        }
        f->has_smooth = true;
        mrt_expr_values(&f->p, arkit, ev);
    }
    float kv[MRT_MAP_MAX] = { 0 };
    bool kset[MRT_MAP_MAX] = { false };
    vec3 rv[MRT_MAP_MAX], lv[MRT_MAP_MAX], rl[MRT_MAP_MAX], ll[MRT_MAP_MAX]; // armature axes, and the bone's own (local)
    bool bset[MRT_MAP_MAX] = { false };
    for (int i = 0; i < f->nbt; i++) rv[i] = lv[i] = rl[i] = ll[i] = v3(0, 0, 0);
    for (int i = 0; i < f->p.map_count; i++) {
        const MrtMapEntry* e = &f->p.map[i];
        int t = f->entry_target[i];
        if (t < 0 || !e->on || !mrt_entry_moves(e) || e->src < 0 || e->src >= MRT_EXPR_TOTAL) continue;
        if (e->kind == MRT_FT_KEY ? t >= f->nkt : t >= f->nbt) continue;
        float v = mrt_entry_eval(e, ev[e->src]);
        if (e->kind == MRT_FT_KEY) kv[t] += v, kset[t] = true;
        else {
            vec3 ax = e->axis == 0 ? v3(1, 0, 0) : (e->axis == 1 ? v3(0, 1, 0) : v3(0, 0, 1));
            vec3* r = e->local ? rl : rv;
            vec3* l = e->local ? ll : lv;
            if (e->kind == MRT_FT_BONE_ROT) r[t] = v3_add(r[t], v3_scale(ax, TL_DEG2RAD(v)));
            else l[t] = v3_add(l[t], v3_scale(ax, v));
            bset[t] = true;
        }
    }
    for (int t = 0; t < f->nkt; t++) {
        if (!kset[t]) continue;
        f->kval[t] = kv[t];
        for (int q = 0; q < f->kt[t].n; q++) shapekey_set_value(&s->meshes[s->objects[f->kt[t].obj[q]].mesh], f->kt[t].key[q], kv[t]);
    }
    Armature* a = face_arm(f);
    if (a) {
        for (int t = 0; t < f->nbt; t++) {
            if (!bset[t]) continue;
            Bone* bn = &a->bones[f->bt[t].bone];
            float th = v3_len(rv[t]), R[4], inv[4], tmp[4];
            if (th > 1e-9f) quat_from_axis_angle(v3_scale(rv[t], 1.0f / th), th, R);
            else quat_identity(R);
            quat_conjugate(f->bt[t].rest_q, inv);
            quat_mul(inv, R, tmp);
            quat_mul(tmp, f->bt[t].rest_q, bn->quat);
            // the turns about the bone's own axes come after (its local space, as Pose Mode turns it)
            float tl = v3_len(rl[t]), L[4], q[4];
            if (tl > 1e-9f) {
                quat_from_axis_angle(v3_scale(rl[t], 1.0f / tl), tl, L);
                quat_mul(bn->quat, L, q);
                memcpy(bn->quat, q, sizeof q);
            }
            quat_normalize(bn->quat);
            bn->loc = v3_add(mat4_mul_dir(mat4_from_quat(inv), lv[t]), ll[t]);
            pose_limit_bone(a, f->bt[t].bone); // the rig's own limits (a slider's travel, an eye control's box)
        }
        armature_update(a);
    }
}

bool mrt_face_frame(MrtFace* f, const MfFrame* fr, const float* cam_to_world) {
    if (!f || !fr || !fr->ok || f->mode == MRT_FMODE_OFF) return false;
    if (f->mode == MRT_FMODE_MAP || !f->ch || !f->bound || !f->fitted) {
        map_apply(f, fr->arkit, NULL);
        scene_update_world(f->s);
        return true;
    }
    if (!mf_solve(f->ch, fr, cam_to_world, &f->p.solve, &f->pose)) return false;
    f->last_rms = f->pose.rms_mm;
    MfPose out = f->pose;
    float bg = f->p.bone_gain > 0.0f ? f->p.bone_gain : 1.0f;
    for (int b = 0; b < MF_MAX_BONES; b++)
        for (int k = 0; k < 3; k++) out.loc[b][k] *= bg, out.rot[b][k] *= bg;
    float g = f->p.face_gain > 0.0f ? f->p.face_gain : 1.0f;
    for (int k = 0; k < MF_MAX_KEYS; k++) out.key[k] *= g;
    // the head stays as the body put it
    Armature* a = face_arm(f);
    int hb = a ? armature_find_bone(a, f->fi.head_bone) : -1;
    vec3 hl = v3(0, 0, 0), hs = v3(1, 1, 1);
    float hq[4] = { 1, 0, 0, 0 };
    if (hb >= 0) hl = a->bones[hb].loc, hs = a->bones[hb].scale, memcpy(hq, a->bones[hb].quat, sizeof hq);
    mf_char_apply(f->s, f->ch, &out);
    if (hb >= 0) {
        a->bones[hb].loc = hl, a->bones[hb].scale = hs;
        memcpy(a->bones[hb].quat, hq, sizeof hq);
        armature_update(a);
    }
    // entries of the map on bones the solver does not have (a jaw or eyes outside its face bones)
    bool extra = false;
    for (int i = 0; i < f->p.map_count && !extra; i++) {
        const MrtMapEntry* e = &f->p.map[i];
        if (f->entry_target[i] < 0 || e->kind == MRT_FT_KEY) continue;
        bool in_solver = false;
        for (int b = 0; b < mf_char_bone_count(f->ch) && !in_solver; b++) in_solver = strcmp(mf_char_bone_name(f->ch, b), e->target) == 0;
        extra = !in_solver;
    }
    if (extra) {
        // only the bone entries outside the solver: a copy of the profile without the others
        MrtProfile keep = f->p;
        for (int i = 0; i < f->p.map_count; i++) {
            MrtMapEntry* e = &f->p.map[i];
            bool in_solver = e->kind == MRT_FT_KEY; // a route or an own expression stays (the bones need their values)
            for (int b = 0; b < mf_char_bone_count(f->ch) && !in_solver; b++) in_solver = strcmp(mf_char_bone_name(f->ch, b), e->target) == 0;
            if (in_solver) e->on = false;
        }
        map_apply(f, fr->arkit, NULL);
        f->p = keep;
    }
    scene_update_world(f->s);
    return true;
}

bool mrt_face_frame_expr(MrtFace* f, const float* expr) {
    if (!f || !expr || f->mode == MRT_FMODE_OFF) return false;
    map_apply(f, NULL, expr);
    scene_update_world(f->s);
    return true;
}

int mrt_face_key(MrtFace* f, float frame, int layer) {
    if (!f) return 0;
    Scene* s = f->s;
    int keys = 0;
    Armature* a = face_arm(f);
    bool controls = f->ch && f->bound && f->fitted && f->fi.kind == MRT_FACE_CONTROLS;
    if (f->mode == MRT_FMODE_SOLVE && f->ch && f->bound && f->fitted) {
        if (controls) {
            for (int i = 0; i < f->nctrl_bone; i++) {
                int got = anim_key_bone(s, f->fi.arm, f->ctrl_bone[i], frame, KEY_LOC | KEY_ROT, layer, 0);
                if (got > 0) keys += got;
            }
        } else {
            for (int b = 0; a && b < mf_char_bone_count(f->ch); b++) {
                int ab = armature_find_bone(a, mf_char_bone_name(f->ch, b));
                int got = ab >= 0 ? anim_key_bone(s, f->fi.arm, ab, frame, KEY_LOC | KEY_ROT, layer, 0) : 0;
                if (got > 0) keys += got;
            }
            for (int k = 0; k < mf_char_key_count(f->ch); k++) {
                const char* nm = mf_char_key_name(f->ch, k);
                char path[TL_CURVE_PROP_LEN];
                shapekey_value_path(nm, path, sizeof path);
                for (int i = 0; i < f->fi.mesh_count; i++) {
                    int o = f->fi.meshes[i];
                    Mesh* m = &s->meshes[s->objects[o].mesh];
                    int kk = shapekey_find(m, nm);
                    if (kk > 0 && anim_key_prop(s, o, "", path, m->sk->keys[kk].value, frame, layer) > 0) keys++;
                }
            }
        }
    }
    // the map's targets (in solver mode only those outside the solver)
    for (int t = 0; t < f->nkt; t++) {
        if (f->mode == MRT_FMODE_SOLVE && f->ch && f->bound && f->fitted) break;
        char path[TL_CURVE_PROP_LEN];
        shapekey_value_path(f->kt[t].name, path, sizeof path);
        for (int q = 0; q < f->kt[t].n; q++) {
            Mesh* m = &s->meshes[s->objects[f->kt[t].obj[q]].mesh];
            if (anim_key_prop(s, f->kt[t].obj[q], "", path, m->sk->keys[f->kt[t].key[q]].value, frame, layer) > 0) keys++;
        }
    }
    for (int t = 0; a && t < f->nbt; t++) {
        bool in_solver = false;
        if (f->mode == MRT_FMODE_SOLVE && f->ch && f->bound && f->fitted)
            for (int b = 0; b < mf_char_bone_count(f->ch) && !in_solver; b++) in_solver = strcmp(mf_char_bone_name(f->ch, b), f->bt[t].name) == 0;
        if (in_solver || controls) continue;
        int got = anim_key_bone(s, f->fi.arm, f->bt[t].bone, frame, KEY_LOC | KEY_ROT, layer, 0);
        if (got > 0) keys += got;
    }
    return keys;
}

int mrt_face_values(const MrtFace* f, const char** names, float* values, int cap) {
    if (!f) return 0;
    int n = 0;
    if (f->mode == MRT_FMODE_SOLVE && f->ch && f->bound && f->fitted) {
        for (int k = 0; k < mf_char_key_count(f->ch) && n < cap; k++) {
            if (names) names[n] = mf_char_key_name(f->ch, k);
            if (values) values[n] = f->pose.key[k];
            n++;
        }
        return n;
    }
    for (int t = 0; t < f->nkt && n < cap; t++) {
        if (names) names[n] = f->kt[t].name;
        if (values) values[n] = f->kval[t];
        n++;
    }
    return n;
}

float mrt_face_rms_mm(const MrtFace* f) { return f && f->mode == MRT_FMODE_SOLVE && f->bound && f->fitted ? f->last_rms : 0.0f; }
