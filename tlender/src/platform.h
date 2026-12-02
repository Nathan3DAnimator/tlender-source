// OS services: UTF-8 files, native file dialogs, threads and atomics.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct GLFWwindow;

// fopen() that accepts UTF-8 paths on every platform.
FILE* tl_fopen(const char* path_utf8, const char* mode);
// An environment variable in UTF-8 (getenv gives the ANSI code page on Windows); false (out = "") when not set.
bool tl_getenv_utf8(const char* name, char* out, size_t cap);
// Atomically moves src over dst (replacing it). UTF-8 paths.
bool tl_replace_file(const char* src_utf8, const char* dst_utf8);
void tl_remove_file(const char* path_utf8);
void tl_remove_empty_dir(const char* path_utf8); // does nothing when the folder has something in it
// Calls fn with the name (UTF-8, no folder) of every regular file in a folder; false when the folder cannot be read.
bool tl_list_dir(const char* dir_utf8, void (*fn)(void* user, const char* name), void* user);
// The same with the folders in it (not "." nor ".."): a search that goes down (the libraries of a .blend).
bool tl_list_subdirs(const char* dir_utf8, void (*fn)(void* user, const char* name), void* user);
// A file's size in bytes and its last write time (seconds, any epoch: only compared); false when it is not there.
bool tl_file_info(const char* path_utf8, int64_t* size, int64_t* mtime);
// Sets a file's last write time to now (a cache marks what it used: the oldest go first).
void tl_touch_file(const char* path_utf8);
// The command line as UTF-8 (Windows hands main() its arguments in the ANSI code page: names like "Animação" break).
// Elsewhere argv itself. The strings live until the process ends.
char** tl_utf8_argv(int argc, char** argv);
// Per-user settings folder (%APPDATA%\Tlender on Windows), created when missing. UTF-8.
bool tl_config_dir(char* out, size_t cap);
// The color on the screen at (x, y), screen pixels: r | g << 8 | b << 16 (the eyedropper). False when unavailable.
bool tl_screen_pixel(int x, int y, unsigned* rgb);

// Synthetic input (the app's fuzz, TLENDER_SMOKE=fuzz): the native dialogs answer "cancelled" without showing, the OS
// cursor is never moved or captured and no other program is opened, so a fuzz run never blocks nor takes the user's
// mouse.
extern bool g_platform_synthetic_input;

typedef enum FileKind { FILE_KIND_SCENE = 0, FILE_KIND_PNG, FILE_KIND_BLEND } FileKind;
// Shows the native Open/Save dialog. path holds the initial and the chosen path.
bool platform_file_dialog(struct GLFWwindow* parent, bool save, FileKind kind, char* path, size_t cap);
// The same for a list of extensions without dots ("glb;gltf"; the first is added when saving without one), shown
// under `label` (already translated).
bool platform_file_dialog_ext(struct GLFWwindow* parent, bool save, const char* label, const char* extensions,
                              char* path, size_t cap);
// Open dialog that picks several files: their full paths in out (UTF-8). Returns the count, 0 when cancelled.
int platform_file_dialog_multi(struct GLFWwindow* parent, const char* label, const char* extensions, char (*out)[1024],
                               int cap);
// The native folder picker (Blender's directory browser): path holds the start (a file or folder; the nearest folder that
// exists is opened) and the chosen folder, with a separator at its end.
bool platform_folder_dialog(struct GLFWwindow* parent, const char* title, char* path, size_t cap);
// The longest leading part of path that is an existing folder (UTF-8), without the separator at its end; "" if none.
void platform_existing_folder(const char* path, char* out, size_t cap);

// Pens and touch screens reach GLFW as a mouse (Windows promotes them: a tap clicks, a drag drags, press and hold
// clicks with the right button). What a mouse can't tell apart is caught here (installed after ImGui's hook):
// - the kind of the last wheel message: a precision touchpad's two-finger scroll, and a pinch (Windows sends it as
//   Ctrl+wheel with Ctrl not held) as opposed to a mouse wheel;
// - touch screen gestures: two-finger pan and pinch zoom (one finger stays the mouse), accumulated until taken.
typedef enum PlatformWheel { PLATFORM_WHEEL_MOUSE, PLATFORM_WHEEL_TOUCHPAD, PLATFORM_WHEEL_PINCH } PlatformWheel;
void platform_input_hook(struct GLFWwindow* window);
PlatformWheel platform_last_wheel(void);
// The pen's pressure (0..1) while a pen draws, -1 with a mouse (Sculpt brushes).
float platform_pen_pressure(void);
// Every pointer sample of a drag, not one per frame (Onda 2 of the Grease Pencil, notas-dev/grease-pencil.md; the ring is
// pointer_queue.h). The OS reports a pen at 133-500 Hz, a mouse up to 1 kHz and a finger at 60-240 Hz, and the app reads
// the cursor once per frame: a drawing tool asks for the samples in between.
// - Recorded ONLY while a contact is down (left mouse button, pen tip, the eraser end, the finger that drags), into a
//   fixed ring (no allocation); hover, right / middle buttons and gestures are not recorded. Nothing else of the input
//   changes: the cursor, the buttons, platform_pen_pressure and the messages go on exactly as before, and nobody but
//   the caller of platform_pointer_begin reads the ring.
// - x, y: the space of the GLFW cursor (ImGui's io->MousePos, what the app's mx / my are): Windows client pixels
//   (screen points through ScreenToClient), Android window pixels after the warp offset (move_cursor's w->cx / w->cy).
// - pressure 0..1 for a pen (and a finger that reports it), -1 for a mouse or a finger without pressure (the caller's
//   "mouse = 1"). t: seconds, the platform's input clock, monotonic within a contact (only differences are used; Windows:
//   the pen's QPC count / the mouse history's milliseconds; Android: the event times in ns).
// - Windows: WM_POINTERDOWN / UPDATE / UP of a pen or touch with GetPointerPenInfoHistory / GetPointerTouchInfoHistory
//   (newest first: pushed oldest first, PEN_FLAG_INVERTED / ERASER -> PLATFORM_PTR_ERASER); the mouse: WM_LBUTTONDOWN /
//   UP that are not promoted from a pen or touch (GetMessageExtraInfo signature 0xFF515700), and on each WM_MOUSEMOVE
//   with MK_LBUTTON the GetMouseMovePointsEx(GMMP_USE_DISPLAY_POINTS) history newer than the last sample (coordinates
//   above 32767 are negative monitors: minus 65536; when the call fails, the message's own point). The promoted mouse
//   messages of a pen are not recorded twice. Android: pen_event's DOWN / MOVE (every AMotionEvent_getHistorical* with
//   its event time) / UP / CANCEL; touch_finger: DOWN when it sends the left PRESS (the drag start, at x0, y0), every
//   MOVE sample with its history while TOUCH_DRAG, UP; a second finger (the drag turned gesture) or raw mode ends the
//   contact with PLATFORM_PTR_CANCEL. Other platforms (the Linux stubs): nothing recorded, begin returns false.
// Thread: the main thread only (the Windows window procedure and the Android input queue run on it, inside
// glfwPollEvents); the ring is plain memory, no atomics.
typedef enum PlatformPointerKind {
    PLATFORM_PTR_MOUSE = 0, PLATFORM_PTR_PEN, PLATFORM_PTR_ERASER, PLATFORM_PTR_TOUCH
} PlatformPointerKind;
enum { PLATFORM_PTR_DOWN = 1u << 0, PLATFORM_PTR_UP = 1u << 1, PLATFORM_PTR_CANCEL = 1u << 2 };
typedef struct PlatformPointerSample {
    float x, y;        // the cursor's space (see above)
    float pressure;    // 0..1, -1: none (mouse)
    uint8_t kind;      // PlatformPointerKind
    uint8_t flags;     // PLATFORM_PTR_*: DOWN on the contact's first sample, UP / UP | CANCEL on its last
    uint16_t pad;
    double t;          // seconds (see above)
} PlatformPointerSample;
// Starts reading the LATEST contact from its DOWN sample (the press the app just saw; its DOWN may have arrived in the
// same glfwPollEvents). False when there is none, when its DOWN already left the ring, or on a platform that records
// nothing: the caller then samples the cursor once per frame, as before Onda 2 (the synthetic input of the smoke / fuzz
// goes through ImGui and never reaches the ring: that path stays the old one).
bool platform_pointer_begin(void);
// The samples of the contact being read since the last take, oldest first, at most cap (the rest waits for the next
// call). Stops after its UP (or CANCEL) sample: later contacts are not returned. 0 when nothing is new or not reading.
int platform_pointer_take(PlatformPointerSample* out, int cap);
// Samples of the contact being read that the ring overwrote before they were taken (a frame longer than the ring:
// the stroke just joins across the gap). Reset by platform_pointer_begin.
uint32_t platform_pointer_dropped(void);
void platform_pointer_end(void); // stops reading (release, cancel); recording goes on as before
// The touch gestures since the last call: pan in pixels, zoom as a factor (1 = none), around (cx, cy) in window
// pixels. False when there were none.
bool platform_touch_take(float* pan_x, float* pan_y, float* zoom, float* cx, float* cy);
// The gesture waiting to be taken, without taking it: how many fingers (2 or 3; Windows: 2) and its center, so the
// editor under it takes it (the 3D viewport orbits with two and pans with three, the panels scroll).
bool platform_touch_peek(int* fingers, float* cx, float* cy);
// A touch screen is the main input (Android; a Windows tablet): the touch bar and bigger targets are offered.
bool platform_touch_screen(void);
// ImGui wants text (a field being typed in): Android shows its on-screen keyboard; nothing on the PC.
void platform_text_input(bool want);
// A modal that follows the mouse runs (G / R / S, the gizmo drags, brush size): a finger then moves the cursor by how
// much it moves (as a touchpad, no button held) and lifting it clicks (confirms). Android; nothing on the PC.
void platform_touch_hover_mode(bool on);
// The fingers on the screen now (Android): their ids and window pixels (x, y pairs), up to cap; 0 on the PC. While raw
// mode is on the fingers are neither the mouse nor gestures: a screen of its own reads them (the virtual camera's
// sticks and buttons, ui_vcam.c, several at once).
int platform_touch_points(int* ids, float* xy, int cap);
void platform_touch_raw_mode(bool on);
// Shift / Ctrl / Alt held from the touch bar (GLFW_MOD_* bits): read as held keys by the app and ImGui. Android.
void platform_set_sticky_mods(int glfw_mods);
// Where keys without a mouse go (the touch bar's and the on-screen keyboard's shortcuts): the last point touched
// outside the bar. Shortcuts act on the editor under the mouse, so the cursor is put there first. Android.
void platform_set_key_target(float x, float y);
void platform_point_at(float x, float y); // the cursor to (x, y) now, for ImGui and the app. Android.

// Threads
typedef struct TlThread TlThread;
TlThread* tl_thread_start(int (*fn)(void* arg), void* arg);
void tl_thread_join(TlThread* t); // waits and frees
int tl_cpu_count(void);
double tl_free_memory_gb(void); // physical memory free now (0 when unknown)
double tl_peak_memory_mb(void); // the most memory this process held so far (0 when unknown)
double tl_process_memory_mb(void); // memory this process holds now (private bytes; 0 when unknown)
double tl_time_seconds(void);
uint32_t tl_thread_id(void); // the calling thread (tasks.c: steps count only on the thread that runs the busy task)
// The calling thread below normal priority (work nobody waits for: the kernels compiled ahead) or back to normal.
void tl_thread_set_low_priority(bool low);

// Atomics (sequentially consistent)
int32_t tl_atomic_add(volatile int32_t* p, int32_t v); // returns the new value
int32_t tl_atomic_load(volatile int32_t* p);
void tl_atomic_store(volatile int32_t* p, int32_t v);
bool tl_atomic_cas(volatile int32_t* p, int32_t expected, int32_t desired);
// Sets the bits of v in *p (bitmaps written from tl_parallel_for workers); returns the old value.
uint64_t tl_atomic_or64(volatile uint64_t* p, uint64_t v);
void tl_yield(void);
void tl_cpu_relax(void); // a spin-wait hint (pause)
// Parallel loop on worker threads kept between calls (one per core but the caller's): fn(arg, i) for every i in
// 0..count-1, in any order, the caller taking items too; returns when all are done. Calls from inside fn, or while
// another thread runs one, run serially on the caller.
void tl_parallel_for(int count, void (*fn)(void* arg, int index), void* arg);
int tl_pool_threads(void); // workers + the caller (1: serial)
// Sleeps about s seconds (sub-millisecond precision where the OS allows: frame rate limit).
void tl_sleep_seconds(double s);
// Ends the process at once: no atexit handlers, no library shutdown (threads busy inside a driver).
void tl_terminate_process(int code);

// An external program (the mocap engine, mocap_engine.h): started with its command line (UTF-8, quoted the way the
// program expects) in folder cwd (NULL: the current one), no window, its stdout and stderr captured; everything it
// starts belongs to it (killed together). PC only: NULL elsewhere (err says so).
typedef struct TlProcess TlProcess;
TlProcess* tl_process_start(const char* cmdline, const char* cwd, char* err, size_t cap);
// Output not read yet into buf (at most cap bytes; never blocks); 0 when there is nothing new.
size_t tl_process_read(TlProcess* p, char* buf, size_t cap);
// Whether it ended (its exit code in *code when so).
bool tl_process_done(TlProcess* p, int* code);
// Ends it and what it started.
void tl_process_kill(TlProcess* p);
// Closes the handles (kill first when it still runs; a running process is killed here too).
void tl_process_free(TlProcess* p);
