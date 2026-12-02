// The Mocap tab's contacts timeline, face and export (plan RG4, PC): ui_mocap_rg4.c, hooked into ui_mocap_engine.c.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct App App;
struct MocapSession;
struct MocapContacts;
struct MocapExportOptions;

// The sidebar's "Contatos" and "Rosto" sections
void ui_mocap_rg4_sidebar(App* app, struct MocapSession* ms, float sc);
// "Arquivo" in the tab's header (Export...) and its window
void ui_mocap_rg4_file_menu(App* app, struct MocapSession* ms);
// The tracks under the video: the ruler (scene frame), the video's trim, feet and hands
float ui_mocap_rg4_timeline_height(float sc);
void ui_mocap_rg4_timeline(App* app, struct MocapSession* ms, float w, float sc, float* trim0, float* trim1, double duration);
// Every redraw: a new result reloads the contacts (and tracks the face when asked); the face and export jobs move on
void ui_mocap_rg4_tick(App* app, struct MocapSession* ms);
bool ui_mocap_rg4_busy(void); // a face or export job is running
// A line for the console of the tab (status of the face/export job, "" when none)
const char* ui_mocap_rg4_status(void);

// The tests and the smoke drive it as a user would
struct MocapContacts* ui_mocap_rg4_contacts(void);
bool ui_mocap_rg4_save_contacts(App* app); // after an edit made on ui_mocap_rg4_contacts()
void ui_mocap_rg4_set_face(App* app, bool track, bool smooth, int mesh_object); // mesh -1: none
bool ui_mocap_rg4_track_face(App* app, struct MocapSession* ms);
bool ui_mocap_rg4_apply_face(App* app, struct MocapSession* ms, char* err, size_t cap); // keys onto the chosen mesh
// The tracked face as the Retarget window's face source (onda RG 3): false when the project has no tracking yet
bool ui_mocap_rg4_face_to_retarget(App* app, struct MocapSession* ms);
bool ui_mocap_rg4_export(App* app, struct MocapSession* ms, const struct MocapExportOptions* o, const char* target);
int ui_mocap_rg4_face_frames(int* tracked); // capture frames (and those with a face) loaded, 0 none
const char* ui_mocap_rg4_last_export(void); // the file the last export wrote ("" none)
