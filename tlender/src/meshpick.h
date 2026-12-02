// Mesh picking (the "click the body, get the control" of production rigs): in Pose Mode a click on a mesh the posed
// armature moves selects the control bone of that part of the mesh.
//  - Regions: each face goes to the deform bone with the largest weight summed over its vertices, or to the parent
//    bone of a mesh parented to a bone; faces assigned by hand in Edit Mode win (mesh_pick_assign).
//  - Controls: a region's bone selects its Bone.pick_bone (followed a few steps), or itself.
//  - Runtime (MeshPick): per mesh object, the face table (redone only when the weights, the bones, the mapping or the
//    topology change), its triangles grouped by control (the highlight's index buffer) and a BVH of the shown mesh,
//    built the first time a ray needs it and refitted when the deformation changes. All of it uses every core.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "scene.h"

// Object-space positions of the mesh an object shows now (the Armature modifier's result, or its own vertices), their
// count and a key that changes when they do. The one way to the deformed vertices on the CPU: if the skinning moves
// to the GPU, this reads them back on demand.
const vec3* pick_deformed_positions(const Scene* s, const Object* o, uint32_t* count, uint64_t* key);

// Control of a bone: its pick_bone (followed while it names another bone, a few steps) or itself; -1 for -1.
int meshpick_control(const Armature* a, int bone);
// Detect Controls: the pick_bone of every deform bone, following Copy Transforms / Copy Rotation / Child Of targets and the
// non-deform parents of deform bones up to the first bone that follows nothing (Rigify/mGear style DEF -> MCH ->
// CTRL chains). A deform bone that reaches no other bone gets "" (itself). Returns how many changed.
int meshpick_detect_controls(Armature* a);
// The mesh object is picked for armature object arm: deformed by it (with weights), or parented to one of its bones.
bool meshpick_uses(const Scene* s, int object, int arm);

typedef struct PickMesh PickMesh;
typedef struct MeshPick {
    PickMesh* meshes;
    int count, cap;
} MeshPick;
void meshpick_free(MeshPick* mp);

#define MESHPICK_MAX_CANDIDATES 8
typedef struct MeshPickHit {
    int object;          // mesh object hit
    uint32_t face;
    float t;             // distance along the ray (in units of its direction)
    int bones[MESHPICK_MAX_CANDIDATES]; // visible control bones, best first: the face's region, then the others
    int count;           // that weight its vertices, by summed weight (repeated clicks cycle through them)
} MeshPickHit;
// Nearest picked mesh of armature object arm along a world ray; whatever it needs is built or refitted first.
bool meshpick_ray(MeshPick* mp, Scene* s, int arm, vec3 ro, vec3 rd, MeshPickHit* hit);
// The face -> control bone table of a picked mesh object (one per face, -1: none), up to date; NULL otherwise.
const int32_t* meshpick_face_controls(MeshPick* mp, Scene* s, int arm, int object);
// Highlight of a control bone on a mesh object (after meshpick_face_controls or meshpick_ray made its table): the
// triangles of the whole mesh as index triples into its render vertices, grouped by control (*idx, *idx_count
// indices, *key changes with them), and bone's range in it (*first, *count indices). False when there is none.
bool meshpick_highlight(const MeshPick* mp, int object, int bone, const uint32_t** idx, uint32_t* idx_count,
                        uint64_t* key, uint32_t* first, uint32_t* count);

// Timings of the last builds (ms), for the bench.
typedef struct MeshPickStats {
    double table_ms, bvh_ms, refit_ms;
    uint32_t bvh_nodes;
} MeshPickStats;
MeshPickStats meshpick_stats(void);
