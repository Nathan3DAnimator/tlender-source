// BVH, the motion capture format (plan item AM13): a reader and a writer of the text file (HIERARCHY + MOTION, any
// order of channels), the JSON that travels beside it with what a BVH cannot hold (the feet's contacts per frame, the
// fps, where the motion came from), and the bridge to a scene: a clip becomes an armature object with plain keys, a
// rig's animation becomes a clip.
//
// A BVH is Y up and, by habit, in centimeters with the character facing +Z; Tlender is Z up, meters, facing -Y. The
// conversion is done here, when a clip is put on a scene or taken from one: (x, y, z) of the file is (x, -z, y) in
// Tlender. The clip itself (BvhClip) holds the file's numbers untouched, so reading a file and writing it again gives
// the same numbers.
//
// One of the optional pose and motion tools (rule 15.0 of the plan): the menu entries and the drop of a .bvh file only
// exist with the tools on. The reader and the writer are pure (no ImGui); the scene part needs a Scene.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "math3d.h"

typedef struct Scene Scene;

typedef enum BvhChannel { BVH_XPOS = 0, BVH_YPOS, BVH_ZPOS, BVH_XROT, BVH_YROT, BVH_ZROT } BvhChannel;

#define BVH_NAME_LEN 64
typedef struct BvhJoint {
    char name[BVH_NAME_LEN];
    int parent;            // index in the clip (parents first), -1: the root
    float offset[3];       // from the parent joint, the file's units and axes
    int channel_count;     // 0, 3 or 6
    unsigned char channels[6]; // BvhChannel, in the file's order (rotations compose in this order)
    int channel_start;     // the joint's first number in a frame's row
    bool has_end;          // an End Site closes the joint (a leaf)
    float end_offset[3];
} BvhJoint;

typedef struct BvhClip {
    BvhJoint* joints;
    int joint_count;
    int channel_total;     // numbers per frame
    int frame_count;
    float frame_time;      // seconds per frame
    float* motion;         // frame_count rows of channel_total numbers (positions in the file's units, angles in degrees)
} BvhClip;

void bvh_free(BvhClip* c); // zeroes it
// Parses the text of a file. false with the reason (and the line) in err.
bool bvh_parse(const char* text, size_t len, BvhClip* out, char* err, size_t err_cap);
bool bvh_load_file(const char* path, BvhClip* out, char* err, size_t err_cap);
// The text of a file (malloc'ed, NUL-terminated): every number written so that it reads back the same float.
char* bvh_write(const BvhClip* c, size_t* len);
bool bvh_save_file(const BvhClip* c, const char* path, char* err, size_t err_cap);
// Two clips with the same joints, channels and numbers. why (may be NULL) says the first difference.
bool bvh_equal(const BvhClip* a, const BvhClip* b, char* why, size_t cap);

// --- The JSON beside the file ------------------------------------------------------------------------------------------------
// "<name>.json" beside "<name>.bvh": { "fps", "quadros", "esqueleto", "contatos": [[left, right] per frame], "texto",
// "semente", "modelo", "versao", "licenca", "tempo_de_geracao" }. Every field is optional.
typedef struct BvhSide {
    float fps;                // 0: not given
    int frames;
    char skeleton[64];        // the source skeleton ("soma30", "mixamo"...; "": not given)
    unsigned char* contacts;  // 2 per frame (left foot, right foot on the floor), NULL: none
    int contact_frames;
    char text[512];           // the prompt of a generated motion
    int seed;
    char model[96], version[32], license[160];
    float generation_seconds;
} BvhSide;
void bvh_side_free(BvhSide* s);
void bvh_side_path(const char* bvh_path, char* out, size_t cap);
bool bvh_side_load(const char* bvh_path, BvhSide* out); // false when there is no JSON beside the file (or it does not parse)
bool bvh_side_save(const char* bvh_path, const BvhSide* s, char* err, size_t err_cap);

// --- A clip and a scene ------------------------------------------------------------------------------------------------------
typedef struct BvhImportOptions {
    float scale;       // file units to meters; 0: guessed (0.01 when the skeleton is taller than 10 units, else 1)
    bool z_up;         // the file is already Z up (no axis conversion)
    int frame_start;   // the scene frame of the clip's first frame (0: 1)
    bool set_fps;      // the scene's fps becomes the clip's
} BvhImportOptions;
typedef struct BvhExportOptions {
    float scale;       // meters to file units (0: 100, centimeters)
    bool z_up;         // write Z up (no axis conversion)
    bool deform_only;  // only the deforming bones (a control rig's skeleton); bones in between are skipped
} BvhExportOptions;

// The scale an import would use for the clip (the guess when opt->scale is 0).
float bvh_import_scale(const BvhClip* c, const BvhImportOptions* opt);
// A new armature object with a bone per joint (named as the joints; the bone points at the joint's first child, or
// its End Site) and the clip keyed on its base layer: rotation keys on every joint with rotation channels, location
// keys on the joints with position channels. Returns the object, -1 without memory or for an empty clip.
int bvh_import(Scene* s, const BvhClip* c, const BvhImportOptions* opt, const char* name);
// The clip keyed on an armature that already has bones with the joints' names (the rig the clip was exported from):
// the joints without a bone are skipped. Returns how many bones were keyed (0: no joint has a bone).
int bvh_apply(Scene* s, int object, const BvhClip* c, const BvhImportOptions* opt, int layer);
// How many of the clip's joints have a bone of the same name in the armature object (to tell "the same rig" from
// "another rig" on an import).
int bvh_matching_bones(const Scene* s, int object, const BvhClip* c);
// The animation of an armature object over [frame_start, frame_end] as a clip: a joint per bone (parents first; a
// root joint "Root" is added when the armature has several root bones), ZXY rotations, position channels on the
// root. The scene comes back at its current frame. false without bones or memory.
bool bvh_export(Scene* s, int object, int frame_start, int frame_end, const BvhExportOptions* opt, BvhClip* out);

// What the interface's import did (ui_bvh.c), for the status line and the in-app test.
typedef struct BvhImportInfo {
    int object;       // the object that holds the motion now (-1: nothing was imported)
    int source;       // the new armature made from the clip (-1: the clip was keyed straight on the target)
    int layer;        // the layer the target's keys went to (same rig or retargeted)
    int joints, frames;
    float scale;
    bool has_side;    // a JSON was found beside the file
    bool same_rig;    // the clip's joints are the target's bones: keyed on it
    bool retargeted;  // the clip is of another rig: retargeted onto the target
    int keyed;        // bones keyed (same rig) or bones with keys (retargeted)
    int source_class, source_main; // the class the analyzer gave the clip's skeleton and its main roles found
    int skeleton;     // the known source skeleton the clip was recognized as (SkelLib of skeleton_lib.h), -1: analyzed
    float foot_error, foot_slide;  // of the retarget (meters, meters per second)
    int contact_frames[2];
} BvhImportInfo;

