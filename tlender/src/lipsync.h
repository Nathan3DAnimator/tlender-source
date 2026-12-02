// Automatic lip sync in Portuguese, aligned by the script's text (plan item I16). The one lip sync engine of the
// program. Three steps, all here and without any model file:
//   1. the line's text becomes phonemes by the spelling rules of Brazilian Portuguese (lipsync_g2p);
//   2. the phonemes are placed in time on the recording (lipsync_align): the sound is described every 10 ms by a few
//      measures (loudness, where the energy sits in the spectrum, voicing), each phoneme has an expected look in those
//      measures, and the best placement of the whole sequence is found at once; the looks are then learned from this
//      same recording and the placement is done again, so it adapts to the voice;
//   3. the phonemes become mouth shapes (visemes) and those become keys (lipsync_tracks): ordinary keyframes on shape
//      key values, to be edited like any animation.
// The visemes are the 15 of the usual set (sil PP FF TH DD kk CH SS nn RR aa E ih oh ou).
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum LipViseme {
    LIP_SIL = 0, LIP_PP, LIP_FF, LIP_TH, LIP_DD, LIP_KK, LIP_CH, LIP_SS, LIP_NN, LIP_RR, LIP_AA, LIP_E, LIP_IH, LIP_OH, LIP_OU,
    LIP_VISEME_COUNT
} LipViseme;
const char* lip_viseme_name(int v);     // "sil", "PP"... (the shape keys are "viseme_" + this)

// Phonemes of Brazilian Portuguese as this module writes them
typedef enum LipPhone {
    LP_SIL = 0, // a pause
    LP_A, LP_E, LP_I, LP_O, LP_U,                 // vowels (open and closed e / o are one here: the mouth is the same)
    LP_AN, LP_EN, LP_IN, LP_ON, LP_UN,            // nasal vowels
    LP_J, LP_W,                                   // glides (pai, mau)
    LP_P, LP_B, LP_T, LP_D, LP_K, LP_G,           // stops
    LP_TCH, LP_DJ,                                // tia, dia
    LP_F, LP_V, LP_S, LP_Z, LP_SH, LP_ZH,         // fricatives (chá, já)
    LP_M, LP_N, LP_NH, LP_L, LP_LH,               // nasals and laterals
    LP_R, LP_RR,                                  // caro; rato, carro, mar
    LP_COUNT
} LipPhone;
const char* lip_phone_name(int p);      // "a", "an", "tch"...
int lip_phone_viseme(int p);            // LipViseme

typedef struct LipUnit {
    uint8_t phone;      // LipPhone
    uint8_t word_start; // the first phoneme of a word
    uint8_t stressed;   // a vowel of the word's stressed syllable
    int text_at;        // byte offset of its letter in the text
} LipUnit;

// The text's phonemes, with a pause (LP_SIL) at the start, at the end and where the punctuation asks for one. Numbers
// and symbols are not spelled out (write them in words). Returns how many units were written (at most cap).
int lipsync_g2p(const char* text_utf8, LipUnit* out, int cap);

typedef struct LipSegment {
    uint8_t phone;   // LipPhone
    uint8_t unit;    // unused padding kept at 0
    int source;      // index in the units given to lipsync_align
    float t0, t1;    // seconds from the start of the sound
    float level;     // 0..1: how loud the sound is there (the mouth opens more on a loud vowel)
} LipSegment;

// Places the units on the sound (mono, any rate; up to 2 minutes). Between words a pause is allowed where the sound
// has one. out: n segments, one per unit, in order (a pause that did not happen has t0 == t1). Returns false when the
// sound is too short for the text, too long, or without memory.
bool lipsync_align(const float* mono, int64_t frames, int rate, const LipUnit* units, int n, LipSegment* out);

typedef struct LipKey {
    float t;     // seconds
    float v;     // 0..1
} LipKey;
typedef struct LipTracks {
    LipKey* keys[LIP_VISEME_COUNT];
    int count[LIP_VISEME_COUNT];
} LipTracks;
// The keys of each viseme from the placed phonemes: a viseme is at its value in the middle of its phoneme and gone by
// the middle of the neighbours (lips that must close, PP and FF, hold their value from the phoneme's start). strength
// scales everything (1); keys closer than min_gap seconds are merged (a frame of the scene is a good value).
bool lipsync_tracks(const LipSegment* seg, int n, float strength, float min_gap, LipTracks* out);
void lipsync_tracks_free(LipTracks* t);

// A viseme as weights of ARKit shapes (face_rig.h's 52 names), for faces that have those and no viseme keys.
// Fills up to cap (name, weight) pairs; returns how many.
typedef struct LipArkit {
    const char* name;
    float weight;
} LipArkit;
int lip_viseme_arkit(int viseme, LipArkit* out, int cap);
