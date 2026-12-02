// Face animation from the RGB MoCap's face files (plan RG, item RG6): the "<take>_face.txt" its face_export.py writes
// (rgbmocap_face_v1: '#' lines, then a tab-separated table with export_frame, state and the 52 ARKit values) and the
// CSV of Unreal's Live Link Face (Timecode, BlendShapeCount, the 52 values with capitalized names, head and eye
// rotations), keyed onto a mesh's shape keys.
//
// A key gets the ARKit value by its name, or by the aliases the mocap's face map knows (VRM, Character Creator, the
// "_L" / "Left" variants: mrt_face_auto_map of mocap_retarget.h), so the same character the video mocap drives takes
// these files too. The file's frame f is the scene frame f + 1, as the FBX the face goes with (its time 0 is frame 1,
// Blender's offset); a reference row (the FBX's bind pose frame) is keyed at rest. Rows without values ("missing")
// make no key: the curves go straight through them.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "scene.h"

#define FACEANIM_CHANNELS 52 // face_arkit_name order (face_rig.h)

typedef struct FaceAnim {
    int count;                          // rows
    float fps;                          // the .txt's ("# fps="); 0 in a CSV (its timecode is on a 30 fps clock)
    bool live_link;                     // read from a Live Link Face CSV
    int* frame;                         // the file's frame of each row (.txt: export_frame; CSV: from the timecode)
    double* seconds;                    // the row's time (.txt: export_seconds; CSV: the timecode)
    float (*value)[FACEANIM_CHANNELS];  // 0..1
    bool* has;                          // the row has values
    bool* reference;                    // the .txt's "reference" row
    int channels;                       // ARKit channels the file has (52 in both of the RGB MoCap's)
} FaceAnim;

// Reads a .txt or .csv (by its first line, not its name). false with err (translated) when it is not one of them.
bool faceanim_load(const char* path, FaceAnim* out, char* err, size_t err_cap);
// The same from text in memory (the tests).
bool faceanim_parse(const char* text, size_t len, FaceAnim* out, char* err, size_t err_cap);
void faceanim_free(FaceAnim* f);

typedef struct FaceAnimReport {
    int frames;        // rows keyed
    int keys;          // keys made
    int matched;       // shape keys of the mesh that took an ARKit value
    int missing;       // rows without values (no key)
    int first, last;   // scene frames keyed
} FaceAnimReport;

// Keys the animation onto the shape keys of a mesh object, on its base layer. fps: the scene frame rate the rows go at
// (0: the file's, else the scene's); a CSV's frames are made at it. Returns false with err when the object is not a
// mesh with shape keys that take an ARKit value.
bool faceanim_apply(Scene* s, int object, const FaceAnim* f, float fps, FaceAnimReport* rep, char* err, size_t err_cap);
