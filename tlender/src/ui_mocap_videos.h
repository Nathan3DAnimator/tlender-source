// The Mocap tab's video list (PC; mocap_videos.h, mocap_fuse.h): the "Vídeos" section of the left column (each video
// with its thumbnail, duration and role, "Pessoa nova" or "Outro ângulo de: <X>", and an angle's delay), the strip of
// thumbnails over the video (the active one shown, as RGB MoCap does for MAMMA's views), "Reconstruir 3D" over every
// video, and the groups put in the scene: a new person's video as its armature, an angle group fused into one, the
// groups side by side. ui_mocap_engine.c calls these hooks.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct App App;
struct MocapSession;

// The left column's section
void ui_mocap_videos_panel(App* app, struct MocapSession* ms, float sc);
// The strip of thumbnails over the video (only with two or more videos); its height is reserved by the caller
void ui_mocap_videos_strip(App* app, struct MocapSession* ms, float w, float sc);
float ui_mocap_videos_strip_height(float sc);
// A video the tab opened (the open dialog, a drop): it joins the list and becomes the active one
void ui_mocap_videos_opened(App* app, const char* path, double duration, double fps, int width, int height);
// "Reconstruir 3D": true when the list took it (two or more videos), false for the one video flow
bool ui_mocap_videos_reconstruct(App* app, struct MocapSession* ms);
bool ui_mocap_videos_busy(void);
// The groups put in the scene again (the "Pôr na cena de novo" button; the Root motion choice changed). False: nothing
bool ui_mocap_videos_compose(App* app, struct MocapSession* ms);
void ui_mocap_videos_cancel(struct MocapSession* ms);
// The list belongs to the .tlend: another file ("": a new one, nothing saved) empties it and reads that file's list;
// a save writes it for the file's path. Kept in the engine's folder (tlender_videos/<file key>.json).
void ui_mocap_videos_file_changed(App* app, struct MocapSession* ms, const char* path);
void ui_mocap_videos_file_saved(App* app, struct MocapSession* ms, const char* path);
void ui_mocap_videos_clear(App* app, struct MocapSession* ms); // "Limpar a lista": every video out (results stay on disk)
// Every redraw: the run moves on; true when it took the session's result (the tab does not put it in the scene)
bool ui_mocap_videos_tick(App* app, struct MocapSession* ms);
// Several videos dropped on the window: all join the list. True when taken.
bool ui_mocap_videos_drop(App* app, struct MocapSession* ms, int count, const char** paths);

// The smoke test and the tests drive it as a user would
int ui_mocap_videos_count(void);
// Where the Mocap tab's face comes from (the video list's "Só rosto" / "Corpo e rosto"): true when the list decides it,
// with the project of the video that gives the face to the active video's group ("" when the group has none: every
// video "Só corpo"), its delay (the face's clip second + delay = the scene motion's clip second) and its file's name;
// false with one video, or when the active video gives its own face (the session's project, no delay).
bool ui_mocap_videos_face_source(const struct MocapSession* ms, char* project, size_t cap, double* delay, char* name, size_t ncap);
// "Só corpo" / "Só rosto" / "Corpo e rosto" of the video at index (the smoke and the tests)
bool ui_mocap_videos_set_content(App* app, struct MocapSession* ms, int index, int content);
bool ui_mocap_videos_set_role(App* app, int index, bool angle, int of);
void ui_mocap_videos_activate(App* app, struct MocapSession* ms, int index);
void ui_mocap_videos_remove(App* app, struct MocapSession* ms, int index);
void ui_mocap_videos_set_offset(int index, double offset); // a manual delay (seconds)
// Puts the groups in the scene again from the last results (the fusion with the delays of now). False with the reason.
bool ui_mocap_videos_compose(App* app, struct MocapSession* ms);
int ui_mocap_videos_objects(const App* app, int* out, int cap); // the armatures the list made
void ui_mocap_videos_describe(char* out, size_t cap);
