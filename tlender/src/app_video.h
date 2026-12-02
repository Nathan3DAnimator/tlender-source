// Movies, image sequences and reference images in the app (app_video.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>

struct App;

// Every UI frame: the frames of the movies and sequences the scene shows follow the timeline (no waiting).
void app_video_tick(struct App* app);
void app_video_shutdown(void); // end of the program: the decoder threads stop
// The open dialog for images, sequences and movies (false when cancelled).
bool app_video_open_dialog(struct App* app, char* path, size_t cap);
// Add > Image > Reference / Background: an image empty at the 3D cursor aligned to the view, selected, one undo step.
int app_add_image_empty(struct App* app, const char* path, bool background);
// Camera > Background Images > Add Image (with an image, or empty): the slot, -1.
int app_camera_bg_add(struct App* app, int camera, const char* path);
