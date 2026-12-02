// Lip sync in the app (plan item I16; lipsync.h): a sound file and the line's text become keys on the active mesh's
// shape keys. The keys are ordinary keyframes of the shape key values, on the active animation layer.
//
// Which shape keys: the mesh's viseme keys ("viseme_PP", "viseme_aa"... one per viseme of lipsync.h) when it has any;
// else its ARKit keys (face_rig.h: "jawOpen", "mouthPucker"...), each viseme as a mix of them; a mesh with neither
// gets the viseme keys made empty, for the artist to shape, and the keys are written on them.
#pragma once
#include <stdbool.h>

#include "app.h"

typedef struct LipSyncReport {
    int phonemes;      // said (pauses aside)
    int keys;          // keyframes written
    int shapes;        // shape keys that got keys
    int created;       // viseme keys made empty
    bool arkit;        // written on the ARKit keys
    float seconds;     // length of the sound
    double align_ms;   // time to place the phonemes
} LipSyncReport;

// start_frame: where the sound starts in the scene. strength scales the values (1). Pushes one undo step. false with
// the reason in the status bar (no mesh, the file does not open, the sound is too short for the text...).
bool app_lipsync_run(App* app, const char* sound_path, const char* text, float start_frame, float strength, LipSyncReport* rep);
