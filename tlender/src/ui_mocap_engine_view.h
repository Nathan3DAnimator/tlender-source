// The Mocap tab's "Ajustar à imagem" and camera preview controls (plan RG4, PC; ui_mocap_engine.c calls these):
// the options in the left column, the bones and the tracking box over the video, the result moved by the fit when it
// goes into the scene, and "Câmera na cena" (a Tlender camera with the video's lens and place, the video behind).
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct App App;
struct MocapSession;
struct MocapRigMotion;

// The left column's section (after the correction)
void ui_mev_sidebar(App* app, struct MocapSession* ms, bool busy);
// A result loaded for the scene: moved by the saved fit when "Ajustar à imagem" is on, kept for the preview
void ui_mev_prepare(App* app, struct MocapSession* ms, struct MocapRigMotion* m);
// After the armature went into the scene: the camera follows ("Câmera na cena")
void ui_mev_scene(App* app);
// Over the video drawn at (x, y, w, h) (the video's whole frame)
void ui_mev_overlay(App* app, float x, float y, float w, float h);
// The same at a result frame (the tab passes the frame of the video it shows, so the bones never run ahead of it).
void ui_mev_overlay_at(App* app, float x, float y, float w, float h, int result_frame);
// The preview's state in words (the smoke test's log)
void ui_mev_describe(char* out, size_t cap);
// The smoke test turns the options on
void ui_mev_set_options(App* app, bool bones, bool boxes, bool camera_in_scene);
int ui_mev_camera_object(void); // "Câmera na cena"'s camera (-1: none)
// The armature in the scene seen through "Câmera na cena" against the preview's projection at the current frame: the
// worst head distance in pixels (-1: nothing to compare). The smoke test's check.
float ui_mev_check_scene(App* app, int armature);
