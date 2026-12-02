// Facial rigging tools around the auto-rig's face modules (autorig.h, autorig_face.inc), pure data (no ImGui), also in
// the tests:
//  - landmarks: the rigger marks a few points on the face mesh (chin, mouth corner, eye corners...) and every face guide
//    of the meta-rig is fitted to them (an affine fit, then a smooth warp exact at the markers; the right side mirrored),
//    then the skin guides snap onto the surface;
//  - the 52 ARKit (FACS) shape keys baked from the face rig's poses, each with a driver from a property;
//  - corrective shape keys driven by a bone's rotation;
//  - face weights: the face DEF bones' weights by distance, with the upper / lower lips and lids kept apart (a vertex
//    above the mouth's seam never takes the lower lip or the jaw, and the same for the lids);
//  - Mirror Vertex Groups (L -> R by position, Blender's);
//  - the face controls board (Bonnie / Joystick style): 2D joysticks and sliders bound to the face controls.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "armature.h"
#include "mesh.h"

typedef struct Scene Scene;

// --- Face guides in the meta-rig -------------------------------------------------------------------------------------
// Adds the face guides (eyelids, lips, jaw, tongue, brows, cheeks, nose and an eye when missing) under the meta-rig's
// "head" bone (a "head" is made when it has none), left side mirrored to the right. Returns how many bones were added
// (0 when it already has face modules).
int metarig_add_face(Armature* meta);
bool metarig_has_face(const Armature* meta);

typedef enum FaceLandmark {
    FL_CHIN = 0,       // the chin's front (the jaw's tail)
    FL_JAW_HINGE,      // the jaw's pivot (center, under the ears' line)
    FL_LIP_TOP,        // the upper lip's middle
    FL_LIP_BOTTOM,     // the lower lip's middle
    FL_MOUTH_CORNER,   // left side from here on (the right one is mirrored)
    FL_NOSE_TIP,
    FL_NOSE_BRIDGE,
    FL_EYE_CENTER,     // on the eyelid over the pupil: the eye's center is behind it
    FL_EYE_INNER,
    FL_EYE_OUTER,
    FL_BROW_INNER,
    FL_BROW_OUTER,
    FL_CHEEK,
    FL_COUNT
} FaceLandmark;
const char* face_landmark_name(int i); // msgid ("Queixo", "Canto da boca (esquerdo)"...)
const char* face_landmark_hint(int i); // msgid: where to click
bool face_landmark_center(int i);      // on the middle line (x = 0)
// The markers where the meta-rig's guides are now (armature space); false when the face guides are missing.
bool face_landmarks_from_guides(const Armature* meta, vec3 out[FL_COUNT]);
// The eye's center from the marker clicked on the eyelid: pushed back (along `view`, the click's direction) by the eye's
// radius, which the corners give.
vec3 face_eye_center_from_surface(vec3 surface, vec3 view, vec3 inner, vec3 outer);
// Fits the face guides to the markers (armature space): affine + smooth warp of every face guide joint, the lids back on
// the eye's sphere, the middle bones on x = 0, the right side the mirror of the left. Returns how many bones moved.
int face_fit_guides(Armature* meta, const vec3 lm[FL_COUNT]);
// The skin guides (lips, brows, cheeks, nose) snapped onto a mesh within max_dist (meta_world, mesh_world: the objects'
// matrices). Returns how many joints moved.
int face_snap_guides(Armature* meta, mat4 meta_world, const Mesh* mesh, mat4 mesh_world, float max_dist);

// --- ARKit / FACS shape keys -----------------------------------------------------------------------------------------
#define FACE_ARKIT_COUNT 52
const char* face_arkit_name(int i);   // "eyeBlinkLeft"... (Apple's ARKit blend shape names, in its order)
int face_arkit_find(const char* name); // -1
typedef struct FaceBakeReport {
    int keys, skipped;   // made / poses whose controls the rig doesn't have
    int drivers;
    char error[160];
} FaceBakeReport;
// For every ARKit pose: the rig's face controls take it, the mesh deformed by the rig becomes a shape key (relative to
// the rest; replaced when it exists), the rig goes back. drivers: a property per key on the mesh object (named as the
// key, 0..1) drives its value. The keys' values are left at 0 (the rig still deforms the mesh). Returns how many keys.
int face_bake_arkit(Scene* s, int mesh_obj, int rig_obj, bool drivers, FaceBakeReport* rep);
// One pose on the rig (the face controls' channels and properties; the others untouched). False when the rig has
// none of its controls. face_pose_reset puts every face control and face property back to rest.
bool face_arkit_pose(Scene* s, int rig_obj, int pose);
void face_pose_reset(Scene* s, int rig_obj);

// A corrective shape key (empty: edit it in Edit Mode) driven by a bone's rotation about one of its axes (axis 0..2,
// local, after constraints): 0 at rest, 1 at `angle` radians. Returns the key, -1.
int face_corrective_add(Scene* s, int mesh_obj, int rig_obj, const char* bone, int axis, float angle);

// --- Weights --------------------------------------------------------------------------------------------------------
typedef struct FaceWeightReport {
    int bones;           // face DEF bones weighted
    uint32_t verts;      // vertices in the face region
    uint32_t split_lips, split_lids; // vertices the seams kept on their side
} FaceWeightReport;
// The face DEF bones' weights on m (rel = mesh object world^-1 * armature world): by the distance to each bone, inside
// the face region; the head's (and every other group's) weights there make room; vertices above the mouth's seam get
// no lower lip / jaw weight and those below no upper lip, the same for the lids; inside the eyeball, the eye.
int face_weights(const Armature* rig, mat4 rel, Mesh* m, FaceWeightReport* rep);
// Blender's Mirror Vertex Group (all groups, mirrored names): the vertices on the side `to_right ? -X : +X` take the
// weights of their mirror vertex (within tol), .L groups into .R ones (created when missing). Returns the vertices set.
uint32_t mesh_vgroups_mirror(Mesh* m, bool to_right, float tol);

// --- The face controls board ------------------------------------------------------------------------------------------
typedef enum FaceGuiKind { FGUI_JOYSTICK = 0, FGUI_SLIDER } FaceGuiKind;
typedef enum FaceGuiMode { FGM_MOVE = 0, FGM_JAW, FGM_PROP } FaceGuiMode;
typedef struct FaceGuiItem {
    char label[32];      // msgid
    uint8_t kind, mode;  // FaceGuiKind, FaceGuiMode
    float x, y, w, h;    // on the board, 0..1 (y down)
    char bone[TL_BONE_NAME_LEN];
    char prop[32];       // FGM_PROP: the bone's property (x); slider value lo..hi
    float lo, hi;
    vec3 ax, ay;         // FGM_MOVE: the armature-space directions of the knob's x and y (y up), times range
    float range;
} FaceGuiItem;
// The board: the rigger's (Armature.face_board) when it has items, else that of a rig generated with a face (the items
// whose controls exist). Returns how many.
int face_gui_build(const Armature* rig, FaceGuiItem* out, int cap);
// The rigger's board of any rig (relatório #87: an imported rig's face controls): add the selected bones (pose
// selection; those already there are left), detect the face controls (the shown bones that do not deform under the
// head), remove the selected items, and lay the items not moved by hand out as the face is seen from the front.
// Return how many items were added / removed.
int face_board_add_selected(Armature* rig);
int face_board_detect(Armature* rig);
int face_board_remove_selected(Armature* rig);
void face_board_layout(Armature* rig);
// The knob's place (-1..1; sliders 0..1 in x) from the controls, and setting it.
void face_gui_get(const Scene* s, int rig_obj, const FaceGuiItem* it, float* x, float* y);
bool face_gui_set(Scene* s, int rig_obj, const FaceGuiItem* it, float x, float y);
// The face's size (the distance between the eyes' controls, or a share of the rig's height), the board's unit.
float face_rig_unit(const Armature* rig);
