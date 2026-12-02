// The face of the Mocap tab (plan RG4): RGB MoCap's face tracking result read as its window and its exporter read it
// (mocap/face_data.FaceArchive, face_neutral.py, face_smoothing.py, face_export.expression_frames), turned into the
// FaceAnim the face importer keys onto shape keys (io_face_anim.h: the mocap's face map, ARKit names and aliases).
//
// The `face_track --project <root>` stage (MediaPipe Face Landmarker on the CPU) writes `<root>/face_capture.npz`: `ids`
// (people), `channels` (the 52 ARKit names in its order), `valid` (people x frames), `values` (people x frames x 52),
// `identity` (the inputs' fingerprint). The root is the model project, or its people group (`people_root`). The capture
// runs on the root's frames (its project.json: start, fps, frames); a motion frame i of a model project is the capture
// frame round((start + i / fps - capture start) * capture fps), and a frame without a face holds the last one tracked.
// The neutral face (`face_neutral.json` = {version 1, identity, people: {"<id>": {frame}}}) makes the values relative:
// clip((v - neutral) / max(1 - neutral, 0.1), 0, 1). The optional smoothing is its One Euro filter (per channel group).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "io_face_anim.h"

#define MFC_CHANNELS 52

typedef struct MocapFaceCapture {
    char root[1024];
    char* identity;          // the archive's (malloc'd)
    int people, frames;
    int* ids;                // people
    unsigned char* valid;    // people x frames
    float* values;           // people x frames x 52, the archive's channel order (mfc_channel_name)
    int arkit[MFC_CHANNELS]; // archive channel -> face_arkit index (-1: unknown)
    double fps, start;       // the capture's (root project.json)
} MocapFaceCapture;

// RGB MoCap's channel order (face_data.CHANNELS)
const char* mfc_channel_name(int c);
// The face root of a model project (its people group, or itself). False with the reason.
bool mfc_root_for(const char* project, char* root, size_t cap, char* err, size_t ecap);
// Reads <root>/face_capture.npz. False with the reason ("" when there is none yet).
bool mfc_load(const char* root, MocapFaceCapture* fc, char* err, size_t cap);
void mfc_free(MocapFaceCapture* fc);
int mfc_slot(const MocapFaceCapture* fc, int person); // -1 when the person was not tracked
// The project's person (project.json "person_id", 1 by default) and its time base (start seconds, fps)
int mfc_project_person(const char* project);
bool mfc_project_time(const char* project, double* start, double* fps);

// The capture frame of motion frame i of a project with the given start/fps; *sample the last tracked one at or before it
// (-1: none yet). Returns the capture frame (may be out of range).
int mfc_resolve(const MocapFaceCapture* fc, int slot, double project_start, double project_fps, int frame, int* sample);
// The neutral frame of a person (-1: the default, none set or set for older tracking).
int mfc_neutral_frame(const MocapFaceCapture* fc, int person);
// "Set Neutral" at a capture frame (it must be one tracked, not held) / "Reset". False with the reason.
bool mfc_set_neutral(const MocapFaceCapture* fc, int person, int frame, char* err, size_t cap);
bool mfc_reset_neutral(const char* root, int person, char* err, size_t cap);

// RGB MoCap's One Euro over the tracked samples of one person (values frames x 52 in its channel order, in place).
void mfc_smooth(float* values, const unsigned char* valid, int frames, double fps);

// The motion of a model project as face rows (FaceAnim, face_arkit order): one row per motion frame, file frame
// i + first_frame - 1 (the scene frame first_frame + i, as the armature's keys), held frames carry the last face, frames
// before the first face have no values; smoothed and relative to the neutral face as its exporter does. False with
// the reason.
bool mfc_to_faceanim(const MocapFaceCapture* fc, const char* project, bool smooth, int first_frame, FaceAnim* out, char* err, size_t cap);
