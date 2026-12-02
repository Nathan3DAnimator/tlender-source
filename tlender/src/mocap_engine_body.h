// The "Boneco 3D" of the mocap result (plan RG, 20/11/2026): the actor's body surface as RGB MoCap shows it in its
// viewport, as a mesh object child of the result's "Humanoid52" armature, skinned to the 52 bones.
//
// Where the data comes from (all written by RGB MoCap's own stages, never kept in the repository: the body model is the
// file the user downloaded):
// - SMPL-X (ExMR, GVHMR...): the `rig` stage's canonical binding of the export bones (`<rig>-display-binding.npz`:
//   the actor's vertices in the SMPL-X rest, 55 joint frames) and its exact per-frame LBS inputs
//   (`<rig>-display-mesh.npy`, frames x 1389: 55 4x4 joint transforms, 486 pose-corrective features) over the model's
//   LBS asset (`<kind>_mesh.json` "asset": `packed` = template, 20 shape and 486 pose directions, 55 weights per
//   vertex; `faces`). mocap/rig_mesh.py reference_vertices is the surface, computed here the same way.
// - SMPL-H (FlowHMR): the surface per frame (`raw_file`, frames x 6890 x 3), the faces (`raw_asset`) and the weights
//   of the SMPL-H model file (`model_path`, its `weights` 6890 x 52).
// The 55 SMPL-X joints go to the 52 bones as mocap/rig_mesh.py JOINT_SOURCE maps them (jaw and eyes follow the head);
// SMPL-H has the same 52 joints.
//
// Tlender's Armature modifier is plain linear blend skinning from the armature's rest (the FBX bind pose, not SMPL-X's
// rest) and has no pose correctives, so the mesh's rest is fitted: each vertex the point whose skinning by the 52 bones
// best matches RGB MoCap's surface over the take's frames (least squares, 3x3 per vertex). Measured in
// notas-dev/mocap-motor-embutido.md ("Boneco 3D").
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mocap_engine_scene.h"

typedef struct Scene Scene;

#define MOCAP_BODY_MAX_INFL 12

// RGB MoCap's surface of a result, per frame (its own math), and what the boneco is made of.
typedef struct MocapBodySource {
    int topology;          // 0 SMPL-X (display binding), 1 SMPL-H (surface per frame)
    int verts, faces;
    uint32_t* tri;         // faces x 3
    int joints;            // weight columns of the model: 55 (SMPL-X) or 52 (SMPL-H)
    float* weights;        // verts x joints
    int column_of[MOCAP_RIG_MAX_BONES]; // the rig bone's column (-1: none); SMPL-X jaw/eyes also go to the head
    int bones;
    char names[52][48];    // the rig's bones (the boneco's vertex groups)
    int frames;
    // SMPL-X
    float* packed;         // the LBS asset (owned)
    size_t packed_count;
    float* bind_vertices;  // verts x 3 (owned)
    float bind_frames[55][9];
    float* display;        // frames x 1389 (owned)
    float* source;         // the source surface's frames (<kind>_mesh.json frames_file, frames x 1389; NULL: none)
    int source_frames;
    // SMPL-H
    float* surface;        // frames x verts x 3 (owned)
    char asset_path[1024];
} MocapBodySource;

// The boneco: the fitted rest (RGB MoCap axes, metres, in the armature's rest space), the faces, the weights on the
// 52 bones (each vertex its non-zero ones, at most MOCAP_BODY_MAX_INFL).
typedef struct MocapBody {
    int verts, faces, bones;
    float* rest;            // verts x 3
    uint32_t* tri;          // faces x 3
    uint8_t* infl_count;    // verts
    uint8_t (*infl_bone)[MOCAP_BODY_MAX_INFL];
    float (*infl_w)[MOCAP_BODY_MAX_INFL];
    char names[52][48];     // the bones (vertex groups) in the order of infl_bone
    float unit;             // the armature's unit per metre (1; an FBX imported in centimetres: 100)
    int topology;
    int fit_frames;
    double fit_seconds;
} MocapBody;

// Reads the surface of `<project>/<kind>` (the rig must be prepared: `<kind>_mixamo.json`). False with the reason.
bool mocap_body_source_load(const char* project, const char* kind, const MocapRigMotion* m, MocapBodySource* out, char* err, size_t cap);
void mocap_body_source_free(MocapBodySource* b);
// RGB MoCap's surface at a frame (verts x 3, RGB MoCap axes): rig_mesh.reference_vertices (SMPL-X) or the surface
// (SMPL-H).
void mocap_body_reference(const MocapBodySource* b, int frame, float* out);
// The source surface RGB MoCap's viewport draws by default (mesh_data.reference_vertices of `<kind>_mesh.json`, the
// pose before the export skeleton was fitted). False when there is none (SMPL-H: the same as mocap_body_reference).
bool mocap_body_source_surface(const MocapBodySource* b, int frame, float* out);

// The deformation (pose * rest^-1, row major 4x4, RGB MoCap axes) of each of the 52 bones at the source's frame f:
// fills out[bones][16]; false when the frame cannot be made.
typedef bool (*MocapBodyDeformFn)(void* user, int frame, float (*out)[16]);
// The deformation of the rig motion's bones (its rest = the FBX bind pose): user = the MocapRigMotion.
bool mocap_body_rig_deform(void* user, int frame, float (*out)[16]);

// The boneco fitted to RGB MoCap's surface with the bones' deformations (up to max_frames of the take, evenly spaced;
// 0: all). False with the reason.
bool mocap_body_fit(const MocapBodySource* src, MocapBodyDeformFn deform, void* user, int max_frames, MocapBody* out, char* err, size_t cap);
void mocap_body_free(MocapBody* b);
// The skinned vertices of the boneco at a frame (verts x 3) with the deformations given.
void mocap_body_skin(const MocapBody* b, const float (*deform)[16], float* out);

// The boneco in the scene: a mesh object child of the armature object (no offset), vertex groups named after the 52
// bones with the weights, an Armature modifier on it, smooth shading and a matte material in `srgb` (NULL: RGB MoCap's
// gray #b5b5b5); the armature drawn in front (RGB MoCap's bones over the body). project/kind are kept on the object
// (property "tlender_boneco") to make it again. Returns the mesh object, -1 with the reason.
int mocap_body_to_scene(Scene* s, int armature_object, const MocapBody* b, const float srgb[3], const char* project, const char* kind,
                        char* err, size_t cap);
// The boneco objects of an armature object (children with the "tlender_boneco" property): how many, the first `cap` in out.
int mocap_body_children(const Scene* s, int armature_object, int* out, int cap);

// All of it for a result in the scene: load, fit (with a cache of the last ones, keyed by the result's files) and
// put in the scene under the armature. Returns the mesh object, -1 with the reason.
int mocap_body_attach(Scene* s, int armature_object, const char* project, const char* kind, const float srgb[3], char* err, size_t cap);
void mocap_body_cache_clear(void);

// An RGB MoCap FBX imported into the scene (RG6: the armature with "rgbmocap_skeleton" Humanoid52): the FBX has no
// mesh, so the result it was exported from is looked for under <home>/projects (the same motion, up to a rigid move per
// frame and the unit) and its boneco fitted to this armature's own deformation (its rest may be the export's T or A
// pose). Fills the project and kind found. Returns the mesh object, -1 with the reason.
int mocap_body_attach_imported(Scene* s, int armature, const char* home, char* project, size_t pcap, char* kind, size_t kcap, char* err,
                               size_t cap);
