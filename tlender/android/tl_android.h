// Tlender Mobile: what the Android layer (glfw_android.c, platform_android.c) offers the rest of the app.
// Only compiled on Android (__ANDROID__); the PC never includes this header.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __ANDROID__
#include <jni.h>

struct android_app;
struct android_app* tl_android_app(void);
// The JNI environment of the app thread (attached once in android_main) and the activity object (TlenderActivity).
JNIEnv* tl_android_env(void);
jobject tl_android_activity(void);
// Folders: internal files (settings, extracted data, crash logs), the shared documents folder the user sees over USB
// (Android/data/com.tlender.mobile/files/Projetos) and the cache (files picked from other apps are copied here).
const char* tl_android_files_dir(void);
const char* tl_android_documents_dir(void);
const char* tl_android_cache_dir(void);
// The screen's density as a scale (dpi / 160) and the diagonal in inches (phone or tablet defaults).
float tl_android_density(void);
float tl_android_screen_inches(void);

// The Vulkan surface lives with the window: the app goes to the background (or a file picker covers it) and Android
// destroys the window; the swapchain and the surface must go first, and come back with the new window.
void tl_android_set_surface_callbacks(void (*lost)(void* user), void (*gained)(void* user), void* user);

// Waits (pumping the activity's lifecycle, dropping input) until *done turns nonzero: a picker or another activity on
// top of the app. The UI does not draw meanwhile.
void tl_android_wait(volatile int* done);

// Calls a void method of the activity with a signature, e.g. tl_android_call_void("showKeyboard", "(Z)V", JNI_TRUE).
void tl_android_call_void(const char* name, const char* sig, ...);
// The same for a method returning a String: the UTF-8 copy in out (empty on failure).
bool tl_android_call_string(const char* name, const char* sig, char* out, size_t cap, ...);

// HTTP through Java's HttpURLConnection (net_http.c on Android; any thread): the status (0: no answer, err says why), the
// body malloc'd into body_out (NUL-terminated) or written to out_path.
#include <stdint.h>
int tl_android_http(const char* method, const char* url, const char* headers, const void* body, size_t body_len,
                    const char* out_path, int timeout_ms, bool (*progress)(void*, uint64_t, uint64_t), void* user,
                    uint8_t** body_out, size_t* len_out, char* err, size_t err_cap);
// The JNI environment of the calling thread, attached when it was not (pass *attached to tl_android_thread_env_end).
JNIEnv* tl_android_thread_env(bool* attached);
void tl_android_thread_env_end(bool attached);
// ECDSA P-256 over a SHA-256 (the updater's package signature, tl_crypto.c): Java's Signature (any thread).
bool tl_android_p256_verify(const uint8_t pub[64], const uint8_t hash[32], const uint8_t sig[64]);
// The opening animation (intro.c) in a window over the app (TlenderActivity.introShow/introFrame/introHide; any thread).
// introCaption: a stage's name as coverage (w x h, capitals, letter-spaced), false when Java could not draw it.
bool tl_android_intro_caption(const char* text, int w, int h, float size_px, float spacing_px, float* out);
// Mocap by video (MC1): whether the app may use the camera; ask: the system asks the user (any thread)
bool tl_android_camera_permission(bool ask);
// Mocap by video (MC11): the tlender://mocap link the app was opened by (QR code of the PC), once; false when none.
bool tl_android_take_link(char* out, size_t cap);
// The system's package installer for a downloaded APK under the cache (the updater; the main thread).
void tl_android_install_apk(const char* path);
// A beta started with "--es tlender_crash_test <kind>" crashes on purpose (TLENDER_CRASH_TEST, platform_android.c).
void tl_android_read_test_extras(void);
// Reads the input and lifecycle events already queued, without waiting (start-up, the main thread: tasks.c
// startup_pump), so Android does not report the app as not responding while it starts.
void tl_android_pump_events(void);
#endif
