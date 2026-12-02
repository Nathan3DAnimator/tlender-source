// The constraint stacks as stacks, like the modifiers' (Properties > Bone Constraints / Object Constraints): one owner
// (a bone of an armature object, or an object) and its constraints in order; the operations of a panel's menu and
// shortcuts (Apply, Duplicate, Copy to Selected, Move to First / Last, Remove, Copy / Paste) and the groups of Blender's
// Add Constraint menu. No UI: ui_rig.c draws the panels, the tests run the operations.
#pragma once
#include <stdbool.h>

#include "armature.h"
#include "scene.h"

// Blender 4.x/5.x's Add Constraint columns (Motion Tracking has no type here yet, so it isn't shown).
typedef enum ConGroup { CONG_MOTION_TRACKING = 0, CONG_TRANSFORM, CONG_TRACKING, CONG_RELATIONSHIP, CONG_COUNT } ConGroup;
const char* constraint_group_name(int group); // msgid
int constraint_group_of(int type);           // -1 for CON_NONE / out of range
// The types of a group in Blender's order (alphabetical inside a column); object: only the ones an object can have.
int constraint_group_types(int group, bool object, int* out, int cap);

typedef struct ConOwnerRef {
    int object; // the armature object (bone constraints) or the object
    int bone;   // -1: the object's own stack (Scene.rig.ocons)
} ConOwnerRef;

int con_stack_count(const Scene* s, ConOwnerRef o);
BoneConstraint* con_stack_get(Scene* s, ConOwnerRef o, int pos); // NULL when out of range
int con_stack_add(Scene* s, ConOwnerRef o, int type);           // the new one's position, -1 when full
bool con_stack_rename(Scene* s, ConOwnerRef o, int pos, const char* name); // unique among the owner's

typedef enum ConStackOp {
    CONOP_APPLY = 0,        // the constraint's effect goes into the owner's transform (the pose channels or loc/rot/scale)
    CONOP_DUPLICATE,        // a copy right after it
    CONOP_COPY_TO_SELECTED, // a copy at the end of every selected bone (of the armature) or selected object
    CONOP_MOVE_FIRST,
    CONOP_MOVE_LAST,
    CONOP_MOVE_TO,          // to position arg (dragging a panel)
    CONOP_DELETE,
    CONOP_COPY,             // into the constraint clipboard
    CONOP_PASTE,            // the clipboard's at the end of the owner's stack (pos ignored)
    CONOP_COUNT
} ConStackOp;
// Runs op on the constraint at pos and brings the scene up to date (armature, world matrices). Returns: the new
// position (Duplicate, Move, Paste), how many copies were made (Copy to Selected), 1 when done (Apply, Delete, Copy),
// -1 when nothing happened (out of range, a full stack, an empty clipboard).
int con_stack_op(Scene* s, ConOwnerRef o, int pos, int op, int arg);
bool con_clipboard_ready(void);
