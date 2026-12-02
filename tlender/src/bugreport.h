// Bug reports (no UI, also in the tests; the window is ui_bugreport.c). A report is a folder
// <base>/bugReport/<title-slug>_<YYYY-MM-DD_HH-MM-SS>/ (never an existing one: _2, _3...) with report.md (title,
// description, steps, the images and the same context as a crash report: program, system, GPU, the app's state, the
// last actions and the log) and the images as PNG next to it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct GLFWwindow;

typedef struct BugImage {
    uint8_t* rgba; // 8-bit RGBA, top row first
    int width, height;
    char label[64]; // "Captura da janela", the file name it came from...
} BugImage;

typedef struct BugReportData {
    const char* title;
    const char* description;
    const char* steps;
    const BugImage* images;
    int image_count;
    bool include_context; // system, state, actions and log (on by default in the window)
} BugReportData;

// "Erro ao renderizar: ção!" -> "erro-ao-renderizar-cao" (ASCII, at most 48 characters; "bug" when empty).
void bugreport_slug(const char* title, char* out, size_t cap);
// Writes the report under base (NULL: the crash reports' base, next to the exe). out_dir gets the folder and
// out_file report.md. False with the reason in err.
bool bugreport_save(const BugReportData* r, const char* base, char* out_dir, size_t dir_cap, char* out_file,
                    size_t file_cap, char* err, size_t err_cap);

// Images from the OS (Windows; NULL elsewhere or when there is none). malloc'd RGBA, top row first.
// The client area of a window as on screen (call when it is in front: after a frame was presented).
uint8_t* bugreport_capture_window(struct GLFWwindow* window, int* width, int* height);
// The client area of the window as the compositor has it (PrintWindow with PW_RENDERFULLCONTENT): only this window, even
// behind another one, without taking the foreground (the in-app tests' pictures while the user works on the PC).
uint8_t* bugreport_capture_window_content(struct GLFWwindow* window, int* width, int* height);
// A bitmap on the clipboard (Print Screen, Snipping Tool, a copied image).
uint8_t* bugreport_clipboard_image(int* width, int* height);
// Image files copied in Explorer (CF_HDROP): their paths, up to cap. Returns the count.
int bugreport_clipboard_files(char (*paths)[1024], int cap);
// Box-filtered copy at most max_side pixels on its longer side (thumbnails); malloc'd.
uint8_t* bugreport_downscale(const uint8_t* rgba, int w, int h, int max_side, int* out_w, int* out_h);
