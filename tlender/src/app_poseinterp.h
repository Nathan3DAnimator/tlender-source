// Correctives by pose in the app (plan item I22; pose_interp.h): the operations behind the "Corretivas por pose" panel
// of a mesh's Data tab. Each one evaluates the scene and pushes its undo step.
#pragma once
#include <stdbool.h>

#include "app.h"

// The active mesh object gets a Pose Interpolator; the active bone of the armature that deforms it, when there is one,
// becomes its first driver bone.
void app_pin_add(App* app);
void app_pin_remove(App* app, int index);
void app_pin_add_bone(App* app, int index);            // the deforming armature's active bone
void app_pin_remove_bone(App* app, int index, int bone);
// A pose from the bones as they are: neutral (no key) or for the mesh's active shape key.
void app_pin_add_pose(App* app, int index, bool neutral);
void app_pin_update_pose(App* app, int index, int pose);
void app_pin_remove_pose(App* app, int index, int pose);
void app_pin_set_radius(App* app, int index, float radius, bool done);
void app_pin_set_enabled(App* app, int index, bool enabled);
// A copy of the active mesh as it looks now (pose, shape keys and modifiers applied), to be sculpted: "<name>.pose".
void app_corrective_sculpt_copy(App* app);
// With the sculpted mesh selected and the character active: the difference becomes a shape key of the character that
// gives the sculpted shape in the current pose; when the character has a Pose Interpolator with driver bones, the
// pose is added to it for the new key (and a neutral pose, when it has none).
void app_corrective_apply(App* app);
