// Tlender Mobile: the parts of platform.h that are Android's own (the rest is the POSIX branch of platform_win32.c):
// the settings folder, the file pickers (Storage Access Framework through TlenderActivity.java) and the data folder
// extracted from the APK.
//
// Files and other apps: Android gives no paths to the user's files. Opening copies the picked document into the cache
// and hands the app that path; saving hands the app a path in the cache and TlenderActivity copies the file to the
// chosen document each time the app finishes writing it (a FileObserver), so the app reads and writes plain files as on
// the PC. The documents folder (Android/data/com.tlender.mobile/files/Projetos) is a plain folder too (autosave, folder
// pickers), reachable over USB.
#include <android/asset_manager.h>
#include <android/log.h>
#include <android_native_app_glue.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "platform.h"
#include "tl_android.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Tlender", __VA_ARGS__)

bool tl_config_dir(char* out, size_t cap) {
    char dir[600];
    snprintf(dir, sizeof dir, "%s/config", tl_android_files_dir());
    mkdir(dir, 0770);
    snprintf(out, cap, "%s", dir);
    return true;
}

bool tl_screen_pixel(int x, int y, unsigned* rgb) {
    (void)x; (void)y; (void)rgb;
    return false; // the eyedropper samples inside the app only
}

// --- Pickers -----------------------------------------------------------------------------------------------------
#define PICK_MAX 32
static volatile int g_pick_done;
static int g_pick_request;
static int g_pick_n;
static char g_pick_paths[PICK_MAX][1024];

void JNICALL tl_android_native_files_picked(JNIEnv* env, jobject self, jint request, jobjectArray paths) {
    (void)self;
    if (request != g_pick_request) return; // an old picker's late answer
    int n = paths ? (int)(*env)->GetArrayLength(env, paths) : 0;
    g_pick_n = 0;
    for (int i = 0; i < n && g_pick_n < PICK_MAX; i++) {
        jstring s = (jstring)(*env)->GetObjectArrayElement(env, paths, i);
        if (!s) continue;
        const char* u = (*env)->GetStringUTFChars(env, s, NULL);
        if (u && u[0]) snprintf(g_pick_paths[g_pick_n++], sizeof g_pick_paths[0], "%s", u);
        if (u) (*env)->ReleaseStringUTFChars(env, s, u);
        (*env)->DeleteLocalRef(env, s);
    }
    __atomic_store_n(&g_pick_done, 1, __ATOMIC_SEQ_CST);
}

static const char* base_name(const char* path) {
    const char* s = strrchr(path, '/');
    const char* b = strrchr(path, '\\');
    if (b && (!s || b > s)) s = b;
    return s ? s + 1 : path;
}

// Runs a picker and waits for its answer: the number of paths (0: cancelled).
static int run_picker(bool save, bool multiple, const char* extensions, const char* suggested) {
    static int counter;
    g_pick_request = ++counter;
    g_pick_n = 0;
    __atomic_store_n(&g_pick_done, 0, __ATOMIC_SEQ_CST);
    JNIEnv* env = tl_android_env();
    if (!env) return 0;
    jstring jext = (*env)->NewStringUTF(env, extensions ? extensions : "");
    if (save) {
        jstring jname = (*env)->NewStringUTF(env, suggested ? suggested : "");
        tl_android_call_void("pickSave", "(ILjava/lang/String;Ljava/lang/String;)V", (jint)g_pick_request, jname, jext);
        (*env)->DeleteLocalRef(env, jname);
    } else {
        tl_android_call_void("pickOpen", "(ILjava/lang/String;Z)V", (jint)g_pick_request, jext, multiple ? JNI_TRUE : JNI_FALSE);
    }
    (*env)->DeleteLocalRef(env, jext);
    tl_android_wait(&g_pick_done);
    return g_pick_n;
}

static void first_extension(const char* extensions, char* out, size_t cap) {
    size_t i = 0;
    while (extensions && extensions[i] && extensions[i] != ';' && i + 1 < cap) {
        out[i] = extensions[i];
        i++;
    }
    out[i] = 0;
}

bool platform_file_dialog_ext(struct GLFWwindow* parent, bool save, const char* label, const char* extensions,
                              char* path, size_t cap) {
    (void)parent; (void)label;
    if (g_platform_synthetic_input) return false;
    char suggested[256];
    if (path && path[0]) {
        snprintf(suggested, sizeof suggested, "%s", base_name(path));
    } else {
        char ext[32];
        first_extension(extensions, ext, sizeof ext);
        snprintf(suggested, sizeof suggested, "sem_titulo%s%s", ext[0] ? "." : "", ext);
    }
    if (save && !strchr(suggested, '.')) {
        char ext[32];
        first_extension(extensions, ext, sizeof ext);
        if (ext[0]) {
            size_t l = strlen(suggested);
            snprintf(suggested + l, sizeof suggested - l, ".%s", ext);
        }
    }
    if (run_picker(save, false, extensions, suggested) < 1) return false;
    snprintf(path, cap, "%s", g_pick_paths[0]);
    return true;
}

bool platform_file_dialog(struct GLFWwindow* parent, bool save, FileKind kind, char* path, size_t cap) {
    const char* ext = kind == FILE_KIND_PNG ? "png" : kind == FILE_KIND_BLEND ? "blend" : "tlend";
    return platform_file_dialog_ext(parent, save, NULL, ext, path, cap);
}

int platform_file_dialog_multi(struct GLFWwindow* parent, const char* label, const char* extensions, char (*out)[1024],
                               int cap) {
    (void)parent; (void)label;
    if (g_platform_synthetic_input) return 0;
    int n = run_picker(false, true, extensions, NULL);
    if (n > cap) n = cap;
    for (int i = 0; i < n; i++) snprintf(out[i], 1024, "%s", g_pick_paths[i]);
    return n;
}

// Folders: Android hands out no folder paths; the documents folder (where the projects and renders go) is the answer.
bool platform_folder_dialog(struct GLFWwindow* parent, const char* title, char* path, size_t cap) {
    (void)parent; (void)title;
    if (g_platform_synthetic_input) return false;
    snprintf(path, cap, "%s/", tl_android_documents_dir());
    return true;
}

void platform_existing_folder(const char* path, char* out, size_t cap) {
    if (!cap) return;
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path ? path : "");
    for (;;) {
        size_t l = strlen(tmp);
        while (l > 1 && tmp[l - 1] == '/') tmp[--l] = 0;
        struct stat st;
        if (l && stat(tmp, &st) == 0 && S_ISDIR(st.st_mode)) {
            snprintf(out, cap, "%s", tmp);
            return;
        }
        char* s = strrchr(tmp, '/');
        if (!s || s == tmp) break;
        *s = 0;
    }
    out[0] = 0;
}

// --- The data folder from the APK ---------------------------------------------------------------------------------
// assets/manifest.txt (written by android/build_apk.ps1) lists every file under assets/data; they are copied into
// <files>/data when the app's version changed (or the folder is missing).
static void make_dirs_for(const char* file) {
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", file);
    for (char* p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(tmp, 0770);
        *p = '/';
    }
}

void tl_android_extract_assets(void) {
    struct android_app* app = tl_android_app();
    AAssetManager* am = app->activity->assetManager;
    char stamp_path[600], stamp[64] = "";
    snprintf(stamp_path, sizeof stamp_path, "%s/data/.versao", tl_android_files_dir());
    FILE* f = fopen(stamp_path, "rb");
    if (f) {
        size_t n = fread(stamp, 1, sizeof stamp - 1, f);
        stamp[n] = 0;
        fclose(f);
    }
    if (!strcmp(stamp, TLENDER_VERSION)) return;
    AAsset* list = AAssetManager_open(am, "manifest.txt", AASSET_MODE_BUFFER);
    if (!list) {
        LOGI("sem assets/manifest.txt: nada a extrair");
        return;
    }
    size_t len = (size_t)AAsset_getLength(list);
    char* text = malloc(len + 1);
    memcpy(text, AAsset_getBuffer(list), len);
    text[len] = 0;
    AAsset_close(list);
    int count = 0;
    for (char* line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        if (!line[0]) continue;
        AAsset* a = AAssetManager_open(am, line, AASSET_MODE_STREAMING);
        if (!a) continue;
        char out[1200];
        snprintf(out, sizeof out, "%s/%s", tl_android_files_dir(), line);
        make_dirs_for(out);
        FILE* o = fopen(out, "wb");
        if (o) {
            char buf[64 * 1024];
            int r;
            while ((r = AAsset_read(a, buf, sizeof buf)) > 0) fwrite(buf, 1, (size_t)r, o);
            fclose(o);
            count++;
        }
        AAsset_close(a);
    }
    free(text);
    make_dirs_for(stamp_path);
    f = fopen(stamp_path, "wb");
    if (f) {
        fputs(TLENDER_VERSION, f);
        fclose(f);
    }
    LOGI("%d arquivos de dados extraídos (versão %s)", count, TLENDER_VERSION);
}

// --- Crash test (hidden) ------------------------------------------------------------------------------------------
// The PC tests its crash reports with TLENDER_CRASH_TEST=<kind>; an Android app gets no environment from adb, so a beta
// build takes the kind from the launch intent and sets the variable (app_report_tick crashes 2 s after the start):
//   adb shell am force-stop com.tlender.mobile
//   adb shell am start -n com.tlender.mobile/.TlenderActivity --es tlender_crash_test acesso
// Kinds: crash_test in crashlog.h ("acesso", "abort", "pilha", "heap", "thread", "pool", "imgui", "gpu"). Only in
// betas (the version ends in _b): the activity is exported and any other app could send the extra to a release.
void tl_android_read_test_extras(void) {
    size_t vl = strlen(TLENDER_VERSION);
    if (vl < 2 || strcmp(&TLENDER_VERSION[vl - 2], "_b")) return;
    JNIEnv* env = tl_android_env();
    jobject act = tl_android_activity();
    if (!env || !act) return;
    jclass ac = (*env)->GetObjectClass(env, act);
    jmethodID get_intent = (*env)->GetMethodID(env, ac, "getIntent", "()Landroid/content/Intent;");
    jobject intent = get_intent ? (*env)->CallObjectMethod(env, act, get_intent) : NULL;
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (intent) {
        jclass ic = (*env)->GetObjectClass(env, intent);
        jmethodID get = (*env)->GetMethodID(env, ic, "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;");
        jstring key = (*env)->NewStringUTF(env, "tlender_crash_test");
        jstring v = get && key ? (jstring)(*env)->CallObjectMethod(env, intent, get, key) : NULL;
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        if (v) {
            const char* s = (*env)->GetStringUTFChars(env, v, NULL);
            if (s && s[0]) {
                setenv("TLENDER_CRASH_TEST", s, 1);
                __android_log_print(ANDROID_LOG_WARN, "Tlender", "crash de teste pedido pelo intent: %s", s);
            }
            if (s) (*env)->ReleaseStringUTFChars(env, v, s);
            (*env)->DeleteLocalRef(env, v);
        }
        if (key) (*env)->DeleteLocalRef(env, key);
        // "--es tlender_verify_test <package>": the updater's signature check on it, into the log (app_update.c)
        key = (*env)->NewStringUTF(env, "tlender_verify_test");
        v = get && key ? (jstring)(*env)->CallObjectMethod(env, intent, get, key) : NULL;
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        if (v) {
            const char* s = (*env)->GetStringUTFChars(env, v, NULL);
            if (s && s[0]) setenv("TLENDER_VERIFY_TEST", s, 1);
            if (s) (*env)->ReleaseStringUTFChars(env, v, s);
            (*env)->DeleteLocalRef(env, v);
        }
        if (key) (*env)->DeleteLocalRef(env, key);
        (*env)->DeleteLocalRef(env, ic);
        (*env)->DeleteLocalRef(env, intent);
    }
    (*env)->DeleteLocalRef(env, ac);
}
