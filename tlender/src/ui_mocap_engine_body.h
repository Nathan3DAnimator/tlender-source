// The Mocap tab's "Boneco 3D" (PC; mocap_engine_body.h): the boxes in the left column, the boneco made with each
// result that goes into the scene, and "Pôr o boneco" on an RGB MoCap FBX imported into the scene.
#pragma once
#include <stdbool.h>

struct App;
struct MocapSession;

void ui_mocap_body_sidebar(struct App* app, struct MocapSession* ms, bool busy);
// A result's armature just went into the scene: its boneco when the box is on (people: the "every person" box), in
// srgb (NULL: RGB MoCap's gray). Keeps the result to add or take the boneco away when the box changes.
void ui_mocap_body_result(struct App* app, int armature, const char* project, const char* kind, const float srgb[3], bool people);
// The result's armature is about to be deleted: its boneco gets selected too (deleted with it).
void ui_mocap_body_select_with(struct App* app, int armature);
// The boxes set as if clicked (the smoke): the bonecos of the results in the scene follow.
void ui_mocap_body_set(struct App* app, bool on, bool people);
