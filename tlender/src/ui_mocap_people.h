// The Mocap tab's "People" (plan RG4, PC; mocap_people.h): the panel with Find person (Standard or SAM 3.1 with a
// prompt and clicks on the video), the list (thumbnail, color, check box, name), the boxes over the video, and each
// person's take put in the scene as an armature with the person's name, where RGB MoCap's shared scene places it.
#pragma once
#include <stdbool.h>

typedef struct App App;
struct MocapSession;

// The sidebar's "People" section; trim0/trim1: the video's trim (seconds of the source).
void ui_mocap_people_panel(App* app, struct MocapSession* ms, float trim0, float trim1, float sc);
// Over the video drawn at (x, y, w, h) showing second t of the source: the people's boxes, the SAM 3.1 marks (and the
// clicks that make them).
void ui_mocap_people_overlay(App* app, struct MocapSession* ms, float x, float y, float w, float h, double t);
// A finished people run: Find person (nothing to put in the scene) or the takes made into armatures. False when the
// result is not a people run (the tab puts the single person in the scene as before).
bool ui_mocap_people_result(App* app, struct MocapSession* ms);
// The armatures the last people run made (the smoke test)
int ui_mocap_people_objects(const App* app, int* out, int cap);
