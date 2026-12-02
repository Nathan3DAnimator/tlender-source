// "Export..." of the Mocap tab (plan RG4): RGB MoCap's source export (mocap/gui.py: submit_fbx_exports;
// source_export_dialog.py; fbx_export.py; export_copy.py; source_export_worker.py) on its own worker. The request is a
// JSON list of rows {project, kind, source = <project>/<kind>_mixamo.json "bvh_file", target, rig_name, prepend_tpose,
// export_face, face_format, smooth_face, bvh_profile, [fbx_profile, fbx_rest_pose | ue5_target, ue5_in_place,
// ue5_include_mesh], place_at_origin, symmetric_rest, origin_group, animate_camera, background_refine,
// camera_translation_scale} written to <project>/.fbx-export-<id>.json, and the stage `save_fbx` (FBX) or `copy_bvh`
// (BVH) runs with `--project <project> --output <request>`; the face goes beside it (<target>_face.txt or .csv) when
// asked. The worker deletes the request; a failed export leaves `.<target>.rgbmocap-<id>.partial`, removed here.
//
// Also the small job runner the tab uses beside the reconstruction queue (face tracking, export): one stage at a time.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "mocap_engine.h"

typedef struct MocapExportOptions {
    bool bvh;            // BVH (else FBX)
    bool biped;          // BVH: 3ds Max Biped profile (else generic)
    bool ue5;            // FBX: UE5 mannequin profile (Manny/Quinn; needs third_party/ue5_mannequin)
    bool ue5_quinn;      // Quinn (else Manny)
    bool ue5_in_place;   // In Place (else Root Motion)
    bool ue5_mesh;       // include the mannequin mesh
    bool rest_a;         // FBX generic: A-pose rest (else T-pose)
    bool prepend_tpose;  // reference frame (the rest pose) before the motion
    bool place_at_origin;
    bool symmetric_rest;
    char rig_name[64];   // "" = SourceAnimation
    bool export_face;    // the face beside the file
    bool face_csv;       // Live Link Face CSV (else the .txt)
    bool smooth_face;
} MocapExportOptions;

void mex_defaults(MocapExportOptions* o);
// Whether the UE5 mannequin profile can be offered (<home>/third_party/ue5_mannequin/reference.json)
bool mex_ue5_available(const char* home);
const char* mex_stage(const MocapExportOptions* o); // "save_fbx" or "copy_bvh"
const char* mex_extension(const MocapExportOptions* o); // "fbx" or "bvh"
// The source the worker checks (<project>/<kind>_mixamo.json's bvh_file). False with the reason.
bool mex_source(const char* project, const char* kind, char* out, size_t cap, char* err, size_t ecap);
// Writes the request for one take; request: its path. False with the reason.
bool mex_write_request(const char* project, const char* kind, const char* target, const MocapExportOptions* o, char* request,
                       size_t rcap, char* err, size_t ecap);
// After the stage: the request and the staging file of a failed export go.
void mex_cleanup(const char* request, const char* target);

// --- The job runner -----------------------------------------------------------------------------------------------------
typedef enum MtState { MT_IDLE = 0, MT_RUNNING, MT_DONE, MT_FAILED, MT_CANCELLED } MtState;
typedef struct MocapTask {
    MocapJob* job;
    char stage[48];
    MtState state;
    char status[512];
    double current, total;
    char console[4096];
    char output[1024]; // the "complete" event's output
    int serial;        // grows each time a stage ends (done, failed or cancelled)
} MocapTask;

bool mtask_start(MocapTask* t, const MocapEngine* e, const char* const* env, int nenv, const char* stage, const char* const* args, int n);
bool mtask_poll(MocapTask* t); // true when something changed
void mtask_cancel(MocapTask* t);
bool mtask_busy(const MocapTask* t);
// Runs a stage to its end (the tests): the final state
MtState mtask_run(MocapTask* t, const MocapEngine* e, const char* const* env, int nenv, const char* stage, const char* const* args, int n,
                  double timeout_s);
