// Check Rig (Properties > Armature > Check Rig): what makes a rig wrong or heavy for the animators, each item pointing
// at the bone, constraint, driver, group or vertices, with a fix where there is one.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct Scene Scene;

typedef enum RigCheckKind {
    // errors
    RIGCHK_CYCLE = 0,        // a bone in a dependency cycle (evaluated in a cut order)
    RIGCHK_NO_TARGET,        // a constraint whose target (or list entry) does not exist
    RIGCHK_DRIVER_ERROR,     // a driver that does not compile or resolve
    // the deformation
    RIGCHK_CTRL_DEFORMS,     // a control (shape, ctrl / ik / pole / mch name) deforms the mesh: deform off
    RIGCHK_DEF_NO_WEIGHTS,   // a deform bone no vertex follows: deform off
    RIGCHK_NONUNIFORM_SCALE, // a deform bone scaled unevenly in the pose (shears the skin)
    RIGCHK_OVER_LIMIT,       // vertices with more deform groups than the limit: Limit Total + Normalize
    RIGCHK_NOT_NORMALIZED,   // vertices whose deform weights do not sum to 1: Normalize
    RIGCHK_ORPHAN_GROUP,     // a vertex group no deform bone uses: removed
    RIGCHK_COUNT
} RigCheckKind;

typedef struct RigIssue {
    int kind;        // RigCheckKind
    int object;      // the armature object, or the mesh object of a weights / group item
    int bone, con;   // -1 when none
    int driver;      // Scene.rig.drivers index, -1
    int group;       // vertex group of the mesh, -1
    uint32_t count;  // vertices concerned
    bool fixable;
} RigIssue;

// The issues of the armature object arm and the meshes it deforms (limit: influences per vertex the viewport's GPU
// skinning keeps, 0: no limit check). Errors first. Returns how many (at most cap).
int rig_check(Scene* s, int arm, int limit, RigIssue* out, int cap);
const char* rig_check_kind_name(int kind); // msgid
bool rig_check_is_error(int kind);
// Applies the item's fix (true when something changed). The caller makes it one undo step and evaluates the scene.
bool rig_check_fix(Scene* s, const RigIssue* is, int limit);
// The vertices of a weights item become the mesh's selection (Edit Mode / Weight Paint show them). Returns how many.
uint32_t rig_check_select_vertices(Scene* s, const RigIssue* is, int limit);
// The deform groups of a mesh object's mesh for the armature object arm (mask: vgroup_count bytes, 1 = a deform bone).
void rig_deform_group_mask(const Scene* s, int mesh_object, int arm, uint8_t* mask);
