// The facial rigging tools in the app (face_rig.h): placing the face markers on the mesh (a modal in the 3D view), the
// guides added / mirrored / fitted, the ARKit keys baked, correctives, face weights and Mirror Vertex Groups, each one
// undo step. ui_face.c has their buttons and the face controls board.
#pragma once
#include <stdbool.h>

#include "face_rig.h"

struct App;

typedef struct FaceMarkState {
    bool active;
    int meta;                 // the meta-rig object
    int step;                 // index in face_mark_order
    vec3 pts[FL_COUNT];       // armature space
    bool have[FL_COUNT];
    vec3 hit_world[FL_COUNT]; // where it was clicked (drawn)
    int mesh;                 // the mesh the clicks hit (snap target), -1
} FaceMarkState;

// The order the markers are asked in (the eye's corners before its center: they give its radius).
int face_mark_order(int step);
const FaceMarkState* app_face_marks(void);

// The meta-rig the face tools work on (the active armature with face guides, or the meta-rig of the active generated
// rig), -1; and the generated rig (the active one or the meta-rig's), -1; the face mesh (selected, else the one the rig
// deforms), -1.
int app_face_meta(struct App* app);
int app_face_rig(struct App* app);
int app_face_mesh(struct App* app, int rig);
// The armature of the face controls board: the generated rig, else the active armature (any rig: its rigger's board), -1.
// The board's edits (face_rig.h): add the selected bones, detect the face controls, remove the selected items; one undo
// step each, with the status.
int app_face_board_rig(struct App* app);
void app_face_board_add_selected(struct App* app);
void app_face_board_detect(struct App* app);
void app_face_board_remove(struct App* app);

void app_face_add_guides(struct App* app);
void app_face_mirror_guides(struct App* app); // left -> right
void app_face_marks_begin(struct App* app);
void app_face_marks_cancel(struct App* app);
bool app_face_input(struct App* app, float mx, float my, bool hover); // true: the click / key was the tool's
void app_face_bake_arkit(struct App* app, bool drivers);
void app_face_corrective(struct App* app, const char* bone, int axis, float angle);
void app_face_weights(struct App* app);
void app_face_mirror_weights(struct App* app);
