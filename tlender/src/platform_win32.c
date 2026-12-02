#include "packfile.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "pointer_queue.h"

bool g_platform_synthetic_input;

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib") // CommandLineToArgvW
#include <commdlg.h>
#define COBJMACROS
#include <shobjidl.h>

#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

FILE* tl_fopen(const char* path_utf8, const char* mode) {
    char packed[PACKFILE_PATH_LEN]; // a packed file (#159): its copy in the cache
    if (mode[0] == 'r' && !strchr(mode, '+') && packfile_redirect(path_utf8, packed, sizeof packed)) path_utf8 = packed;
    wchar_t wpath[1024], wmode[16];
    if (!MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, wpath, 1024)) return NULL;
    if (!MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, 16)) return NULL;
    return _wfopen(wpath, wmode);
}

bool tl_getenv_utf8(const char* name, char* out, size_t cap) {
    if (cap) out[0] = '\0';
    wchar_t wname[128], w[4096];
    if (!cap || !MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, 128)) return false;
    DWORD n = GetEnvironmentVariableW(wname, w, 4096);
    if (!n || n >= 4096) return false;
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0;
}

char** tl_utf8_argv(int argc, char** argv) {
    int n = 0;
    wchar_t** w = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!w || n != argc) {
        if (w) LocalFree(w);
        return argv;
    }
    char** out = calloc((size_t)n + 1, sizeof *out);
    for (int i = 0; out && i < n; i++) {
        int len = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, NULL, 0, NULL, NULL);
        out[i] = len > 0 ? malloc((size_t)len) : NULL;
        if (!out[i] || !WideCharToMultiByte(CP_UTF8, 0, w[i], -1, out[i], len, NULL, NULL)) out[i] = argv[i];
    }
    LocalFree(w);
    return out ? out : argv;
}

bool tl_replace_file(const char* src_utf8, const char* dst_utf8) {
    wchar_t src[1024], dst[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, src_utf8, -1, src, 1024)) return false;
    if (!MultiByteToWideChar(CP_UTF8, 0, dst_utf8, -1, dst, 1024)) return false;
    // a file just written can be held for a moment (an antivirus scanning it, the indexer): try again for a while
    for (int attempt = 0; attempt < 40; attempt++) {
        if (MoveFileExW(src, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        DWORD e = GetLastError();
        if (e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION && e != ERROR_LOCK_VIOLATION) return false;
        Sleep(5);
    }
    return false;
}

void tl_remove_file(const char* path_utf8) {
    wchar_t w[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, w, 1024)) DeleteFileW(w);
}

void tl_remove_empty_dir(const char* path_utf8) {
    wchar_t w[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, w, 1024)) RemoveDirectoryW(w);
}

bool tl_list_dir(const char* dir_utf8, void (*fn)(void* user, const char* name), void* user) {
    wchar_t w[1024];
    int n = MultiByteToWideChar(CP_UTF8, 0, dir_utf8 && dir_utf8[0] ? dir_utf8 : ".", -1, w, 1020);
    if (!n) return false;
    n--; // without the terminator
    if (n > 0 && w[n - 1] != L'\\' && w[n - 1] != L'/') w[n++] = L'\\';
    w[n++] = L'*';
    w[n] = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(w, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        char name[1024];
        if (WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof name, NULL, NULL)) fn(user, name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}

bool tl_file_info(const char* path_utf8, int64_t* size, int64_t* mtime) {
    wchar_t w[1024];
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, w, 1024) || !GetFileAttributesExW(w, GetFileExInfoStandard, &a))
        return false;
    if (size) *size = ((int64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    if (mtime) *mtime = (int64_t)((((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime) / 10000000ull);
    return true;
}

void tl_touch_file(const char* path_utf8) {
    wchar_t w[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, w, 1024)) return;
    HANDLE h = CreateFileW(w, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    SetFileTime(h, NULL, NULL, &ft);
    CloseHandle(h);
}

bool tl_list_subdirs(const char* dir_utf8, void (*fn)(void* user, const char* name), void* user) {
    wchar_t w[1024];
    int n = MultiByteToWideChar(CP_UTF8, 0, dir_utf8 && dir_utf8[0] ? dir_utf8 : ".", -1, w, 1020);
    if (!n) return false;
    n--;
    if (n > 0 && w[n - 1] != L'\\' && w[n - 1] != L'/') w[n++] = L'\\';
    w[n++] = L'*';
    w[n] = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(w, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        char name[1024];
        if (WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof name, NULL, NULL)) fn(user, name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}

bool tl_config_dir(char* out, size_t cap) {
    const wchar_t* appdata = _wgetenv(L"APPDATA");
    if (!appdata || !appdata[0]) return false;
    wchar_t dir[1024];
    _snwprintf(dir, 1024, L"%ls\\Tlender", appdata);
    dir[1023] = 0;
    CreateDirectoryW(dir, NULL); // fails harmlessly when it already exists
    DWORD attr = GetFileAttributesW(dir);
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return false;
    return WideCharToMultiByte(CP_UTF8, 0, dir, -1, out, (int)cap, NULL, NULL) > 0;
}

// The color on the screen at (x, y) in screen pixels (the theme editor's eyedropper): r | g << 8 | b << 16.
bool tl_screen_pixel(int x, int y, unsigned* rgb) {
    HDC dc = GetDC(NULL);
    if (!dc) return false;
    COLORREF c = GetPixel(dc, x, y);
    ReleaseDC(NULL, dc);
    if (c == CLR_INVALID) return false;
    *rgb = (unsigned)GetRValue(c) | ((unsigned)GetGValue(c) << 8) | ((unsigned)GetBValue(c) << 16);
    return true;
}

bool platform_file_dialog(struct GLFWwindow* parent, bool save, FileKind kind, char* path, size_t cap) {
    if (g_platform_synthetic_input) return false;
    wchar_t buf[1024] = L"";
    if (path && path[0]) MultiByteToWideChar(CP_UTF8, 0, path, -1, buf, 1024);
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = parent ? glfwGetWin32Window(parent) : NULL;
    // Filter "name\0pattern\0...\0\0" in the interface language: '|' marks the separators until the conversion.
    char filter8[512];
    const char* pattern = kind == FILE_KIND_PNG ? "png" : kind == FILE_KIND_BLEND ? "blend" : "tlend";
    const char* label = kind == FILE_KIND_PNG     ? TR("Imagem PNG")
                        : kind == FILE_KIND_BLEND ? TR("Arquivos do Blender")
                                                  : TR("Cenas do Tlender");
    snprintf(filter8, sizeof filter8, "%s (*.%s)|*.%s|%s (*.*)|*.*|", label, pattern, pattern, TR("Todos os arquivos"));
    wchar_t filter[512];
    if (!MultiByteToWideChar(CP_UTF8, 0, filter8, -1, filter, 512)) filter[0] = filter[1] = L'\0';
    for (wchar_t* c = filter; *c; c++)
        if (*c == L'|') *c = L'\0';
    ofn.lpstrFilter = filter;
    ofn.lpstrDefExt = kind == FILE_KIND_PNG ? L"png" : kind == FILE_KIND_BLEND ? L"blend" : L"tlend";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = 1024;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    if (!ok) return false;
    return WideCharToMultiByte(CP_UTF8, 0, buf, -1, path, (int)cap, NULL, NULL) > 0;
}

bool platform_file_dialog_ext(struct GLFWwindow* parent, bool save, const char* label, const char* extensions,
                              char* path, size_t cap) {
    if (g_platform_synthetic_input) return false;
    wchar_t buf[1024] = L"", initial_dir[1024] = L"";
    if (path && path[0]) {
        // A start in a folder that doesn't exist (the output path's "//render/" before the first render) makes the
        // dialog fail at once without showing: it starts in the nearest folder that exists, with the file's name.
        char dir[1024], start[1024];
        platform_existing_folder(path, dir, sizeof dir);
        const char* name = strrchr(path, '\\');
        const char* name2 = strrchr(path, '/');
        if (name2 > name) name = name2;
        name = name ? name + 1 : path;
        snprintf(start, sizeof start, "%s", name);
        MultiByteToWideChar(CP_UTF8, 0, start, -1, buf, 1024);
        MultiByteToWideChar(CP_UTF8, 0, dir, -1, initial_dir, 1024);
    }
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    if (initial_dir[0]) ofn.lpstrInitialDir = initial_dir;
    ofn.hwndOwner = parent ? glfwGetWin32Window(parent) : NULL;
    // "label (*.a;*.b)|*.a;*.b|All files (*.*)|*.*|", '|' becoming the separators after the conversion
    char patterns[1024] = "", def[32] = "";
    size_t n = 0;
    for (const char* e = extensions ? extensions : ""; *e;) {
        const char* end = strchr(e, ';');
        size_t len = end ? (size_t)(end - e) : strlen(e);
        if (!def[0]) snprintf(def, sizeof def, "%.*s", (int)len, e);
        if (n < sizeof patterns) n += (size_t)snprintf(patterns + n, sizeof patterns - n, "%s*.%.*s", n ? ";" : "", (int)len, e);
        e = end ? end + 1 : e + len;
    }
    char filter8[2600];
    if (strlen(patterns) <= 60) snprintf(filter8, sizeof filter8, "%s (%s)|%s|%s (*.*)|*.*|", label, patterns, patterns, TR("Todos os arquivos"));
    else snprintf(filter8, sizeof filter8, "%s|%s|%s (*.*)|*.*|", label, patterns, TR("Todos os arquivos")); // long lists: only the label
    wchar_t filter[2600];
    if (!MultiByteToWideChar(CP_UTF8, 0, filter8, -1, filter, 2600)) filter[0] = filter[1] = L'\0';
    for (wchar_t* c = filter; *c; c++)
        if (*c == L'|') *c = L'\0';
    wchar_t defw[32] = L"";
    MultiByteToWideChar(CP_UTF8, 0, def, -1, defw, 32);
    ofn.lpstrFilter = filter;
    ofn.lpstrDefExt = defw[0] ? defw : NULL;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = 1024;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    if (!ok) return false;
    return WideCharToMultiByte(CP_UTF8, 0, buf, -1, path, (int)cap, NULL, NULL) > 0;
}


static bool is_dir_w(const wchar_t* p) {
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

void platform_existing_folder(const char* path, char* out, size_t cap) {
    if (cap) out[0] = '\0';
    wchar_t w[1024];
    if (!path || !path[0] || !MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1024)) return;
    for (wchar_t* c = w; *c; c++)
        if (*c == L'/') *c = L'\\';
    for (;;) {
        size_t n = wcslen(w);
        while (n > 3 && w[n - 1] == L'\\') w[--n] = L'\0'; // "C:\" stays
        if (n && is_dir_w(w)) break;
        wchar_t* sep = wcsrchr(w, L'\\');
        if (!sep) return;
        if (sep == w + 2 && w[1] == L':') sep[1] = L'\0'; // down to the drive's root
        else *sep = L'\0';
        if (!w[0]) return;
    }
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
}

// The common item dialog in folder mode. It needs an STA apartment: on the calling thread when its COM is (or can be)
// STA; else (the Media Foundation made it MTA) on a thread of its own and without an owner window: a dialog owned by
// a window whose thread waits for it never shows (that thread must answer the owner's messages: it hung the app).
typedef struct FolderJob {
    HWND owner;
    wchar_t title[256], start[1024], result[1024];
    bool ok;
} FolderJob;

static void folder_run(FolderJob* j) {
    IFileOpenDialog* d = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void**)&d))) {
        DWORD opts = 0;
        d->lpVtbl->GetOptions(d, &opts);
        d->lpVtbl->SetOptions(d, opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        if (j->title[0]) d->lpVtbl->SetTitle(d, j->title);
        IShellItem* start = NULL;
        if (j->start[0] && SUCCEEDED(SHCreateItemFromParsingName(j->start, NULL, &IID_IShellItem, (void**)&start))) {
            d->lpVtbl->SetFolder(d, start);
            start->lpVtbl->Release(start);
        }
        if (SUCCEEDED(d->lpVtbl->Show(d, j->owner))) {
            IShellItem* item = NULL;
            if (SUCCEEDED(d->lpVtbl->GetResult(d, &item))) {
                PWSTR p = NULL;
                if (SUCCEEDED(item->lpVtbl->GetDisplayName(item, SIGDN_FILESYSPATH, &p)) && p) {
                    wcsncpy(j->result, p, 1023);
                    j->result[1023] = L'\0';
                    j->ok = true;
                    CoTaskMemFree(p);
                }
                item->lpVtbl->Release(item);
            }
        }
        d->lpVtbl->Release(d);
    }
}

static DWORD WINAPI folder_thread(LPVOID arg) {
    HRESULT ci = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    folder_run((FolderJob*)arg);
    if (SUCCEEDED(ci)) CoUninitialize();
    return 0;
}

bool platform_folder_dialog(struct GLFWwindow* parent, const char* title, char* path, size_t cap) {
    FolderJob j;
    ZeroMemory(&j, sizeof j);
    j.owner = parent ? glfwGetWin32Window(parent) : NULL;
    if (title) MultiByteToWideChar(CP_UTF8, 0, title, -1, j.title, 256);
    char start[1024];
    platform_existing_folder(path, start, sizeof start);
    if (start[0]) MultiByteToWideChar(CP_UTF8, 0, start, -1, j.start, 1024);
    HRESULT ci = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(ci)) { // this thread is STA: the dialog runs here, modal to the window
        folder_run(&j);
        CoUninitialize();
    } else {
        j.owner = NULL;
        HANDLE t = CreateThread(NULL, 0, folder_thread, &j, 0, NULL);
        if (!t) return false;
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
    if (!j.ok) return false;
    size_t n = wcslen(j.result);
    if (n && j.result[n - 1] != L'\\' && n + 1 < 1024) {
        j.result[n] = L'\\';
        j.result[n + 1] = L'\0';
    }
    return WideCharToMultiByte(CP_UTF8, 0, j.result, -1, path, (int)cap, NULL, NULL) > 0;
}
int platform_file_dialog_multi(struct GLFWwindow* parent, const char* label, const char* extensions, char (*out)[1024],
                               int cap) {
    if (g_platform_synthetic_input) return 0;
    static wchar_t buf[32768];
    buf[0] = L'\0';
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = parent ? glfwGetWin32Window(parent) : NULL;
    char patterns[1024] = "";
    size_t n = 0;
    for (const char* e = extensions ? extensions : ""; *e;) {
        const char* end = strchr(e, ';');
        size_t len = end ? (size_t)(end - e) : strlen(e);
        if (n < sizeof patterns) n += (size_t)snprintf(patterns + n, sizeof patterns - n, "%s*.%.*s", n ? ";" : "", (int)len, e);
        e = end ? end + 1 : e + len;
    }
    char filter8[2600];
    if (strlen(patterns) <= 60) snprintf(filter8, sizeof filter8, "%s (%s)|%s|%s (*.*)|*.*|", label, patterns, patterns, TR("Todos os arquivos"));
    else snprintf(filter8, sizeof filter8, "%s|%s|%s (*.*)|*.*|", label, patterns, TR("Todos os arquivos")); // long lists: only the label
    wchar_t filter[2600];
    if (!MultiByteToWideChar(CP_UTF8, 0, filter8, -1, filter, 2600)) filter[0] = filter[1] = L'\0';
    for (wchar_t* c = filter; *c; c++)
        if (*c == L'|') *c = L'\0';
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)(sizeof buf / sizeof buf[0]);
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return 0;
    // One file: its full path. Several: the folder, then each name, separated by '\0' and ended by an empty one.
    const wchar_t* dir = buf;
    const wchar_t* name = buf + wcslen(buf) + 1;
    int count = 0;
    if (!*name) {
        if (cap > 0 && WideCharToMultiByte(CP_UTF8, 0, dir, -1, out[0], 1024, NULL, NULL) > 0) count = 1;
        return count;
    }
    for (; *name && count < cap; name += wcslen(name) + 1) {
        wchar_t full[1024];
        _snwprintf(full, 1024, L"%ls\\%ls", dir, name);
        full[1023] = 0;
        if (WideCharToMultiByte(CP_UTF8, 0, full, -1, out[count], 1024, NULL, NULL) > 0) count++;
    }
    return count;
}

// --- Pointer input hook --------------------------------------------------------------------------------------------

static WNDPROC s_prev_proc;
static volatile PlatformWheel s_last_wheel = PLATFORM_WHEEL_MOUSE;
static struct {
    float pan_x, pan_y, zoom, cx, cy;
    bool any;
    POINT last_pan;
    ULONGLONG last_dist;
} s_touch = { 0, 0, 1.0f, 0, 0, false, { 0, 0 }, 0 };

#ifndef IMDT_TOUCHPAD
#define IMDT_TOUCHPAD 0x00000010
#endif

// Pen pressure (WM_POINTER of a pen; the default procedure still turns it into mouse messages): the last one, until
// a real mouse moves.
static volatile float s_pen_pressure = -1.0f;

// Every sample of a drag (platform.h, pointer_queue.h). Fed here, on the main thread; read through platform_pointer_*.
static PointerQueue s_ptrq;
static uint8_t s_ptr_kind;      // PlatformPointerKind of the latest contact
static UINT32 s_ptr_id;         // a pen's or finger's pointer id
static DWORD s_ptr_down_ms;     // the mouse's press (the history before it is the hover)
static double s_ptr_last_t;     // ...and the time of its last sample

#define PTR_HISTORY 64

static bool promoted_mouse(void) { return (GetMessageExtraInfo() & 0xFFFFFF00) == 0xFF515700; } // from a pen or touch

static PlatformPointerSample ptr_sample(HWND hwnd, LONG x, LONG y, float pressure, uint8_t kind, double t, bool screen) {
    POINT p = { x, y };
    if (screen) ScreenToClient(hwnd, &p);
    PlatformPointerSample s = { (float)p.x, (float)p.y, pressure, kind, 0, 0, t };
    return s;
}

static PlatformPointerSample mouse_sample(HWND hwnd, LPARAM lp, DWORD ms) {
    return ptr_sample(hwnd, (short)LOWORD(lp), (short)HIWORD(lp), -1.0f, PLATFORM_PTR_MOUSE, (double)ms * 0.001, false);
}

// The positions the mouse went through since the last WM_MOUSEMOVE (the system keeps the last 64), newest first
static void mouse_history(HWND hwnd, LPARAM lp) {
    DWORD now = (DWORD)GetMessageTime();
    POINT at = { (short)LOWORD(lp), (short)HIWORD(lp) };
    ClientToScreen(hwnd, &at);
    MOUSEMOVEPOINT in = { at.x & 0xFFFF, at.y & 0xFFFF, now, 0 }, out[PTR_HISTORY];
    int n = GetMouseMovePointsEx(sizeof in, &in, out, PTR_HISTORY, GMMP_USE_DISPLAY_POINTS);
    PlatformPointerSample list[PTR_HISTORY];
    int count = 0;
    for (int i = 0; i < n; i++) {
        // newer than the press, and not older than what is already recorded (the lists overlap)
        if ((LONG)(out[i].time - s_ptr_down_ms) <= 0 || (double)out[i].time * 0.001 < s_ptr_last_t) break;
        int x = out[i].x > 32767 ? out[i].x - 65536 : out[i].x; // monitors left of / above the primary one
        int y = out[i].y > 32767 ? out[i].y - 65536 : out[i].y;
        list[count++] = ptr_sample(hwnd, x, y, -1.0f, PLATFORM_PTR_MOUSE, (double)out[i].time * 0.001, true);
    }
    if (count) {
        ptrq_move_history(&s_ptrq, list, count);
        s_ptr_last_t = list[0].t;
    } else { // the call failed (or nothing newer): the message's own point
        PlatformPointerSample s = mouse_sample(hwnd, lp, now);
        ptrq_move(&s_ptrq, s);
        s_ptr_last_t = s.t;
    }
}

static double pointer_time(const POINTER_INFO* i) {
    static LARGE_INTEGER freq;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    return i->PerformanceCount ? (double)i->PerformanceCount / (double)freq.QuadPart : (double)i->dwTime * 0.001;
}

static PlatformPointerSample pen_sample(HWND hwnd, const POINTER_PEN_INFO* p) {
    uint8_t kind = p->penFlags & (PEN_FLAG_INVERTED | PEN_FLAG_ERASER) ? PLATFORM_PTR_ERASER : PLATFORM_PTR_PEN;
    float pressure = p->penMask & PEN_MASK_PRESSURE ? (float)p->pressure / 1024.0f : -1.0f;
    return ptr_sample(hwnd, p->pointerInfo.ptPixelLocation.x, p->pointerInfo.ptPixelLocation.y, pressure, kind,
                      pointer_time(&p->pointerInfo), true);
}

static PlatformPointerSample finger_sample(HWND hwnd, const POINTER_TOUCH_INFO* p) {
    float pressure = p->touchMask & TOUCH_MASK_PRESSURE ? (float)p->pressure / 1024.0f : -1.0f;
    return ptr_sample(hwnd, p->pointerInfo.ptPixelLocation.x, p->pointerInfo.ptPixelLocation.y, pressure,
                      PLATFORM_PTR_TOUCH, pointer_time(&p->pointerInfo), true);
}

// A pen's or a finger's contact: the tip (not the barrel button, a right click) or the primary finger
static void record_pointer(HWND hwnd, UINT msg, WPARAM wp, UINT32 id, POINTER_INPUT_TYPE type) {
    bool open = s_ptrq.open && s_ptr_kind != PLATFORM_PTR_MOUSE && s_ptr_id == id;
    if (msg != WM_POINTERDOWN && !open) return;
    POINTER_PEN_INFO pen;
    POINTER_TOUCH_INFO touch;
    PlatformPointerSample now;
    POINTER_FLAGS flags;
    if (type == PT_PEN) {
        if (!GetPointerPenInfo(id, &pen) || (msg == WM_POINTERDOWN && (pen.penFlags & PEN_FLAG_BARREL))) return;
        now = pen_sample(hwnd, &pen);
        flags = pen.pointerInfo.pointerFlags;
    } else {
        if (!GetPointerTouchInfo(id, &touch)) return;
        now = finger_sample(hwnd, &touch);
        flags = touch.pointerInfo.pointerFlags;
    }
    if (msg == WM_POINTERDOWN) {
        if (!IS_POINTER_INCONTACT_WPARAM(wp) || !IS_POINTER_PRIMARY_WPARAM(wp)) return;
        ptrq_down(&s_ptrq, now);
        s_ptr_kind = now.kind;
        s_ptr_id = id;
        return;
    }
    if (msg == WM_POINTERUP) {
        now.pressure = s_ptrq.s[(s_ptrq.head - 1) % PTRQ_CAP].pressure; // lifting reads about 0: the last one's stays
        ptrq_up(&s_ptrq, now, (flags & POINTER_FLAG_CANCELED) != 0);
        return;
    }
    if (!IS_POINTER_INCONTACT_WPARAM(wp)) return;
    PlatformPointerSample list[PTR_HISTORY]; // newest first, as the system gives it
    UINT32 n = PTR_HISTORY;
    bool ok;
    if (type == PT_PEN) {
        POINTER_PEN_INFO h[PTR_HISTORY];
        ok = GetPointerPenInfoHistory(id, &n, h) != 0;
        n = n > PTR_HISTORY ? PTR_HISTORY : n;
        for (UINT32 i = 0; ok && i < n; i++) list[i] = pen_sample(hwnd, &h[i]);
    } else {
        POINTER_TOUCH_INFO h[PTR_HISTORY];
        ok = GetPointerTouchInfoHistory(id, &n, h) != 0;
        n = n > PTR_HISTORY ? PTR_HISTORY : n;
        for (UINT32 i = 0; ok && i < n; i++) list[i] = finger_sample(hwnd, &h[i]);
    }
    if (ok && n) ptrq_move_history(&s_ptrq, list, (int)n);
    else ptrq_move(&s_ptrq, now);
}

static void record_mouse(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        if (promoted_mouse()) return; // a pen or finger: recorded from its WM_POINTER messages
        s_ptr_down_ms = (DWORD)GetMessageTime();
        PlatformPointerSample s = mouse_sample(hwnd, lp, s_ptr_down_ms);
        s_ptr_last_t = s.t;
        s_ptr_kind = PLATFORM_PTR_MOUSE;
        ptrq_down(&s_ptrq, s);
    } else if (msg == WM_LBUTTONUP) {
        if (s_ptr_kind == PLATFORM_PTR_MOUSE && !promoted_mouse())
            ptrq_up(&s_ptrq, mouse_sample(hwnd, lp, (DWORD)GetMessageTime()), false);
    } else if (msg == WM_MOUSEMOVE && (wp & MK_LBUTTON)) {
        if (s_ptr_kind == PLATFORM_PTR_MOUSE && s_ptrq.open && !promoted_mouse()) mouse_history(hwnd, lp);
    }
}

bool platform_pointer_begin(void) { return ptrq_begin(&s_ptrq); }
int platform_pointer_take(PlatformPointerSample* out, int cap) { return ptrq_take(&s_ptrq, out, cap); }
uint32_t platform_pointer_dropped(void) { return s_ptrq.dropped; }
void platform_pointer_end(void) { ptrq_end(&s_ptrq); }

static LRESULT CALLBACK input_hook_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    record_mouse(hwnd, msg, wp, lp);
    if (msg == WM_POINTERDOWN || msg == WM_POINTERUPDATE || msg == WM_POINTERUP) {
        UINT32 id = GET_POINTERID_WPARAM(wp);
        POINTER_INPUT_TYPE type = PT_POINTER;
        if (GetPointerType(id, &type) && type == PT_PEN) {
            POINTER_PEN_INFO pen;
            if (GetPointerPenInfo(id, &pen) && (pen.penMask & PEN_MASK_PRESSURE)) s_pen_pressure = (float)pen.pressure / 1024.0f;
            else s_pen_pressure = 1.0f;
        }
        if (type == PT_PEN || type == PT_TOUCH) record_pointer(hwnd, msg, wp, id, type);
    } else if (msg == WM_MOUSEMOVE && (GetMessageExtraInfo() & 0xFFFFFF00) != 0xFF515700) {
        s_pen_pressure = -1.0f; // a mouse (not a pen or touch turned into mouse messages)
    }
    if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
        PlatformWheel kind = PLATFORM_WHEEL_MOUSE;
        INPUT_MESSAGE_SOURCE src;
        if (GetCurrentInputMessageSource(&src) && src.deviceType == IMDT_TOUCHPAD) kind = PLATFORM_WHEEL_TOUCHPAD;
        // A pinch arrives as Ctrl+wheel without Ctrl being held (precision touchpads and legacy touch zoom).
        if (msg == WM_MOUSEWHEEL && (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) && !(GetKeyState(VK_CONTROL) & 0x8000))
            kind = PLATFORM_WHEEL_PINCH;
        s_last_wheel = kind;
    } else if (msg == WM_GESTURE) {
        GESTUREINFO gi;
        ZeroMemory(&gi, sizeof gi);
        gi.cbSize = sizeof gi;
        if (GetGestureInfo((HGESTUREINFO)lp, &gi)) {
            POINT p = { gi.ptsLocation.x, gi.ptsLocation.y };
            ScreenToClient(hwnd, &p);
            bool begin = (gi.dwFlags & GF_BEGIN) != 0;
            bool handled = false;
            if (gi.dwID == GID_ZOOM) {
                if (!begin && s_touch.last_dist > 0 && gi.ullArguments > 0)
                    s_touch.zoom *= (float)((double)gi.ullArguments / (double)s_touch.last_dist);
                s_touch.last_dist = gi.ullArguments;
                handled = true;
            } else if (gi.dwID == GID_PAN) {
                if (!begin) {
                    s_touch.pan_x += (float)(p.x - s_touch.last_pan.x);
                    s_touch.pan_y += (float)(p.y - s_touch.last_pan.y);
                }
                s_touch.last_pan = p;
                handled = true;
            }
            if (handled) {
                s_touch.cx = (float)p.x;
                s_touch.cy = (float)p.y;
                s_touch.any = true;
                CloseGestureInfoHandle((HGESTUREINFO)lp);
                return 0;
            }
        }
    }
    return CallWindowProcW(s_prev_proc, hwnd, msg, wp, lp);
}

void platform_input_hook(struct GLFWwindow* window) {
    HWND hwnd = glfwGetWin32Window(window);
    if (!hwnd || s_prev_proc) return;
    // One finger stays the mouse (no single-finger pan gesture); two fingers pan, a pinch zooms.
    GESTURECONFIG cfg[2] = {
        { GID_ZOOM, GC_ZOOM, 0 },
        { GID_PAN, GC_PAN, GC_PAN_WITH_SINGLE_FINGER_VERTICALLY | GC_PAN_WITH_SINGLE_FINGER_HORIZONTALLY | GC_PAN_WITH_GUTTER |
                               GC_PAN_WITH_INERTIA },
    };
    SetGestureConfig(hwnd, 0, 2, cfg, sizeof cfg[0]);
    s_prev_proc = (WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)input_hook_proc);
}

PlatformWheel platform_last_wheel(void) { return s_last_wheel; }
float platform_pen_pressure(void) { return s_pen_pressure; }

bool platform_touch_take(float* pan_x, float* pan_y, float* zoom, float* cx, float* cy) {
    if (!s_touch.any) return false;
    *pan_x = s_touch.pan_x;
    *pan_y = s_touch.pan_y;
    *zoom = s_touch.zoom;
    *cx = s_touch.cx;
    *cy = s_touch.cy;
    s_touch.pan_x = s_touch.pan_y = 0.0f;
    s_touch.zoom = 1.0f;
    s_touch.any = false;
    return true;
}

bool platform_touch_peek(int* fingers, float* cx, float* cy) {
    if (!s_touch.any) return false;
    if (fingers) *fingers = 2; // Windows' gestures: two-finger pan and the pinch
    if (cx) *cx = s_touch.cx;
    if (cy) *cy = s_touch.cy;
    return true;
}

bool platform_touch_screen(void) { return (GetSystemMetrics(SM_DIGITIZER) & NID_READY) != 0; }
void platform_text_input(bool want) { (void)want; } // Windows shows its touch keyboard by itself
void platform_touch_hover_mode(bool on) { (void)on; } // Windows turns touch into mouse messages itself
int platform_touch_points(int* ids, float* xy, int cap) {
    (void)ids; (void)xy; (void)cap;
    return 0; // the mouse stands for a finger (ui_vcam.c)
}
void platform_touch_raw_mode(bool on) { (void)on; }
void platform_set_sticky_mods(int glfw_mods) { (void)glfw_mods; }
void platform_set_key_target(float x, float y) { (void)x; (void)y; }
void platform_point_at(float x, float y) { (void)x; (void)y; }

struct TlThread {
    HANDLE handle;
    int (*fn)(void*);
    void* arg;
};

static DWORD WINAPI thread_entry(LPVOID p) {
    TlThread* t = p;
    return (DWORD)t->fn(t->arg);
}

TlThread* tl_thread_start(int (*fn)(void* arg), void* arg) {
    TlThread* t = calloc(1, sizeof *t);
    t->fn = fn;
    t->arg = arg;
    t->handle = CreateThread(NULL, 0, thread_entry, t, 0, NULL);
    if (!t->handle) {
        free(t);
        return NULL;
    }
    return t;
}

void tl_thread_join(TlThread* t) {
    if (!t) return;
    WaitForSingleObject(t->handle, INFINITE);
    CloseHandle(t->handle);
    free(t);
}

int tl_cpu_count(void) {
    DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return n > 0 ? (int)n : 1;
}

double tl_free_memory_gb(void) {
    MEMORYSTATUSEX ms = { sizeof ms };
    return GlobalMemoryStatusEx(&ms) ? (double)ms.ullAvailPhys / (1024.0 * 1024.0 * 1024.0) : 0.0;
}

// The counters of GetProcessMemoryInfo, declared here (kernel32 has it as K32GetProcessMemoryInfo) so psapi.h and its
// library are not needed.
typedef struct TlProcessMemory {
    DWORD cb, PageFaultCount;
    SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage, QuotaPeakNonPagedPoolUsage,
        QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage;
} TlProcessMemory;
BOOL WINAPI K32GetProcessMemoryInfo(HANDLE process, TlProcessMemory* counters, DWORD size);

double tl_process_memory_mb(void) {
    TlProcessMemory pm = { sizeof pm };
    return K32GetProcessMemoryInfo(GetCurrentProcess(), &pm, sizeof pm) ? (double)pm.PagefileUsage / (1024.0 * 1024.0) : 0.0;
}

double tl_peak_memory_mb(void) {
    TlProcessMemory pm = { sizeof pm };
    return K32GetProcessMemoryInfo(GetCurrentProcess(), &pm, sizeof pm) ? (double)pm.PeakWorkingSetSize / (1024.0 * 1024.0) : 0.0;
}

double tl_time_seconds(void) {
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)freq.QuadPart;
}

uint32_t tl_thread_id(void) { return (uint32_t)GetCurrentThreadId(); }
void tl_thread_set_low_priority(bool low) {
    SetThreadPriority(GetCurrentThread(), low ? THREAD_PRIORITY_BELOW_NORMAL : THREAD_PRIORITY_NORMAL);
}

int32_t tl_atomic_add(volatile int32_t* p, int32_t v) { return InterlockedAdd((volatile LONG*)p, v); }
int32_t tl_atomic_load(volatile int32_t* p) { return InterlockedCompareExchange((volatile LONG*)p, 0, 0); }
void tl_atomic_store(volatile int32_t* p, int32_t v) { InterlockedExchange((volatile LONG*)p, v); }
bool tl_atomic_cas(volatile int32_t* p, int32_t expected, int32_t desired) {
    return InterlockedCompareExchange((volatile LONG*)p, desired, expected) == expected;
}
uint64_t tl_atomic_or64(volatile uint64_t* p, uint64_t v) { return (uint64_t)InterlockedOr64((volatile LONG64*)p, (LONG64)v); }
void tl_yield(void) { SwitchToThread(); }
void tl_cpu_relax(void) { YieldProcessor(); }

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

// A high resolution waitable timer (Windows 10 1803+) sleeps with ~0.5 ms precision; the rest is a short spin.
void tl_sleep_seconds(double s) {
    if (s <= 0.0) return;
    double end = tl_time_seconds() + s;
    static __declspec(thread) HANDLE timer;
    static __declspec(thread) bool tried;
    if (!tried) {
        tried = true;
        timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    }
    double coarse = s - 0.0015; // leave the last 1.5 ms to the spin
    if (coarse > 0.0) {
        if (timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)(coarse * 1e7); // relative, 100 ns units
            if (SetWaitableTimerEx(timer, &due, 0, NULL, NULL, NULL, 0)) WaitForSingleObject(timer, INFINITE);
        } else {
            Sleep((DWORD)(coarse * 1000.0));
        }
    }
    while (tl_time_seconds() < end) SwitchToThread();
}

void tl_terminate_process(int code) { TerminateProcess(GetCurrentProcess(), (UINT)code); }

// --- Thread pool ---
// Workers wait for a new generation of the job and take items by an atomic counter; the caller takes items too and
// returns once every item is done and no worker is inside the job any more, so none still runs the old job when the
// next call writes a new one. A worker that wakes after the job closed (`open` is 0, or the generation moved on) does
// not join it. Before, the caller waited for every worker to report, even the ones that took no item: with ~hundreds
// of small calls a frame (the modifier stacks, skinning, normals) and other threads on the cores, each call waited for
// the slowest worker to be scheduled (a body's Armature stage 1 ms alone, 3 to 9 ms in the playing app, 15 cores busy).
// After a job workers spin for a while before sleeping: the calls of one frame follow each other within microseconds.
#define POOL_MAX 31
#define POOL_SPIN_SECONDS 0.0002
static struct {
    volatile LONG state;  // 0 not started, 1 starting, 2 ready, 3 unavailable
    int workers;
    SRWLOCK lock, call;
    CONDITION_VARIABLE wake, done_cv;
    volatile LONG gen, next, count, done, open, active;
    void (*fn)(void*, int);
    void* arg;
} g_pool = { 0, 0, SRWLOCK_INIT, SRWLOCK_INIT, CONDITION_VARIABLE_INIT, CONDITION_VARIABLE_INIT };
static __declspec(thread) int t_pool_worker;

// The items left of the current job; each one done is counted (the last wakes the caller).
static void pool_take_items(void) {
    for (;;) {
        LONG i = InterlockedIncrement(&g_pool.next) - 1;
        if (i >= g_pool.count) break;
        g_pool.fn(g_pool.arg, (int)i);
        if (InterlockedIncrement(&g_pool.done) == g_pool.count) {
            AcquireSRWLockExclusive(&g_pool.lock);
            WakeConditionVariable(&g_pool.done_cv);
            ReleaseSRWLockExclusive(&g_pool.lock);
        }
    }
}

static int pool_worker(void* p) {
    (void)p;
    t_pool_worker = 1;
    LONG seen = 0;
    for (;;) {
        if (g_pool.gen == seen) {
            double until = tl_time_seconds() + POOL_SPIN_SECONDS;
            for (int k = 0; g_pool.gen == seen; k++) {
                YieldProcessor();
                if ((k & 63) == 63 && tl_time_seconds() > until) break;
            }
            AcquireSRWLockExclusive(&g_pool.lock);
            while (g_pool.gen == seen) SleepConditionVariableSRW(&g_pool.wake, &g_pool.lock, INFINITE, 0);
            ReleaseSRWLockExclusive(&g_pool.lock);
        }
        seen = g_pool.gen;
        InterlockedIncrement(&g_pool.active); // inside: the caller does not reuse the job until this leaves
        if (g_pool.open && g_pool.gen == seen) pool_take_items();
        InterlockedDecrement(&g_pool.active);
    }
}

static bool pool_ready(void) {
    LONG st = InterlockedCompareExchange(&g_pool.state, 1, 0);
    if (st == 0) {
        int n = tl_cpu_count() - 1;
        n = n > POOL_MAX ? POOL_MAX : n;
        int started = 0;
        for (int i = 0; i < n; i++) started += tl_thread_start(pool_worker, NULL) != NULL; // kept until the process ends
        g_pool.workers = started;
        InterlockedExchange(&g_pool.state, started > 0 ? 2 : 3);
        return started > 0;
    }
    while (st == 1) {
        SwitchToThread();
        st = g_pool.state;
    }
    return st == 2;
}

int tl_pool_threads(void) { return pool_ready() ? g_pool.workers + 1 : 1; }

void tl_parallel_for(int count, void (*fn)(void* arg, int index), void* arg) {
    if (count <= 0) return;
    // Serially: one item, inside a worker (nested), or while another thread runs a job.
    if (count == 1 || t_pool_worker || !pool_ready() || !TryAcquireSRWLockExclusive(&g_pool.call)) {
        for (int i = 0; i < count; i++) fn(arg, i);
        return;
    }
    // no worker is inside the last job (the last call waited for that): its fields are free
    g_pool.fn = fn;
    g_pool.arg = arg;
    g_pool.count = count;
    InterlockedExchange(&g_pool.done, 0);
    InterlockedExchange(&g_pool.next, 0);
    AcquireSRWLockExclusive(&g_pool.lock);
    InterlockedExchange(&g_pool.open, 1); // before the generation: a worker that sees it finds the job open
    InterlockedIncrement(&g_pool.gen);
    WakeAllConditionVariable(&g_pool.wake);
    ReleaseSRWLockExclusive(&g_pool.lock);
    t_pool_worker = 1; // nested calls from fn run serially
    pool_take_items();
    t_pool_worker = 0;
    double until = tl_time_seconds() + POOL_SPIN_SECONDS;
    for (int k = 0; g_pool.done < count; k++) {
        YieldProcessor();
        if ((k & 63) == 63 && tl_time_seconds() > until) break;
    }
    AcquireSRWLockExclusive(&g_pool.lock);
    while (g_pool.done < count) SleepConditionVariableSRW(&g_pool.done_cv, &g_pool.lock, INFINITE, 0);
    ReleaseSRWLockExclusive(&g_pool.lock);
    // closed: a worker waking now does not join; the ones inside are leaving (every item is done)
    InterlockedExchange(&g_pool.open, 0);
    for (int k = 0; g_pool.active > 0; k++) {
        if (k < 4096) YieldProcessor();
        else SwitchToThread();
    }
    ReleaseSRWLockExclusive(&g_pool.call);
}

// --- External programs (tl_process_*) ------------------------------------------------------------------------------------
struct TlProcess {
    HANDLE job, proc, thread, out_r;
    int code;
    bool done;
};

TlProcess* tl_process_start(const char* cmdline, const char* cwd, char* err, size_t cap) {
    if (err && cap) err[0] = 0;
    wchar_t* wcmd = NULL;
    wchar_t wcwd[1024];
    int n = MultiByteToWideChar(CP_UTF8, 0, cmdline, -1, NULL, 0);
    if (n <= 0 || !(wcmd = malloc(sizeof(wchar_t) * (size_t)n))) {
        if (err) snprintf(err, cap, "%s", TR("Linha de comando inválida."));
        return NULL;
    }
    MultiByteToWideChar(CP_UTF8, 0, cmdline, -1, wcmd, n);
    if (cwd && !MultiByteToWideChar(CP_UTF8, 0, cwd, -1, wcwd, 1024)) cwd = NULL;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE r = NULL, w = NULL;
    if (!CreatePipe(&r, &w, &sa, 0)) {
        free(wcmd);
        if (err) snprintf(err, cap, "%s", TR("Não deu para criar o canal de saída do programa."));
        return NULL;
    }
    SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = w, si.hStdError = w, si.hStdInput = NULL;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, cwd ? wcwd : NULL, &si, &pi);
    DWORD e = ok ? 0 : GetLastError();
    free(wcmd);
    CloseHandle(w);
    if (!ok) {
        CloseHandle(r);
        if (err) snprintf(err, cap, TR("Não deu para iniciar o programa (erro %lu)."), (unsigned long)e);
        return NULL;
    }
    TlProcess* p = calloc(1, sizeof *p);
    if (!p) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread), CloseHandle(pi.hProcess), CloseHandle(r);
        return NULL;
    }
    p->proc = pi.hProcess, p->thread = pi.hThread, p->out_r = r;
    p->job = CreateJobObjectW(NULL, NULL);
    if (p->job) { // the program's children (ffmpeg, workers) go with it
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
        memset(&li, 0, sizeof li);
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(p->job, JobObjectExtendedLimitInformation, &li, sizeof li);
        AssignProcessToJobObject(p->job, p->proc);
    }
    ResumeThread(p->thread);
    return p;
}

size_t tl_process_read(TlProcess* p, char* buf, size_t cap) {
    if (!p || !p->out_r || !buf || cap == 0) return 0;
    DWORD avail = 0;
    if (!PeekNamedPipe(p->out_r, NULL, 0, NULL, &avail, NULL) || avail == 0) return 0;
    DWORD want = avail < cap ? avail : (DWORD)cap, got = 0;
    if (!ReadFile(p->out_r, buf, want, &got, NULL)) return 0;
    return got;
}

bool tl_process_done(TlProcess* p, int* code) {
    if (!p) return true;
    if (!p->done && WaitForSingleObject(p->proc, 0) == WAIT_OBJECT_0) {
        DWORD c = 0;
        GetExitCodeProcess(p->proc, &c);
        p->code = (int)c;
        p->done = true;
    }
    if (p->done && code) *code = p->code;
    return p->done;
}

void tl_process_kill(TlProcess* p) {
    if (!p) return;
    if (p->job) TerminateJobObject(p->job, 1);
    else TerminateProcess(p->proc, 1);
    WaitForSingleObject(p->proc, 2000);
}

void tl_process_free(TlProcess* p) {
    if (!p) return;
    if (!tl_process_done(p, NULL)) tl_process_kill(p);
    if (p->job) CloseHandle(p->job);
    if (p->thread) CloseHandle(p->thread);
    if (p->proc) CloseHandle(p->proc);
    if (p->out_r) CloseHandle(p->out_r);
    free(p);
}

#else
#include <dirent.h>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

FILE* tl_fopen(const char* path_utf8, const char* mode) {
    char packed[PACKFILE_PATH_LEN]; // a packed file (#159): its copy in the cache
    if (mode[0] == 'r' && !strchr(mode, '+') && packfile_redirect(path_utf8, packed, sizeof packed)) path_utf8 = packed;
    return fopen(path_utf8, mode);
}
bool tl_getenv_utf8(const char* name, char* out, size_t cap) {
    const char* v = getenv(name);
    if (cap) snprintf(out, cap, "%s", v ? v : "");
    return v != NULL && cap;
}
bool tl_replace_file(const char* src_utf8, const char* dst_utf8) { return rename(src_utf8, dst_utf8) == 0; }
bool tl_file_info(const char* path_utf8, int64_t* size, int64_t* mtime) {
    struct stat st;
    if (stat(path_utf8, &st) != 0) return false;
    if (size) *size = (int64_t)st.st_size;
    if (mtime) *mtime = (int64_t)st.st_mtime;
    return true;
}
void tl_touch_file(const char* path_utf8) { utimes(path_utf8, NULL); }
char** tl_utf8_argv(int argc, char** argv) {
    (void)argc;
    return argv;
}
void tl_remove_file(const char* path_utf8) { remove(path_utf8); }
void tl_remove_empty_dir(const char* path_utf8) { remove(path_utf8); } // POSIX remove(): rmdir for a folder

bool tl_list_dir(const char* dir_utf8, void (*fn)(void* user, const char* name), void* user) {
    DIR* d = opendir(dir_utf8 && dir_utf8[0] ? dir_utf8 : ".");
    if (!d) return false;
    for (struct dirent* e; (e = readdir(d)) != NULL;) {
        char path[2048];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", dir_utf8 && dir_utf8[0] ? dir_utf8 : ".", e->d_name);
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) fn(user, e->d_name);
    }
    closedir(d);
    return true;
}

bool tl_list_subdirs(const char* dir_utf8, void (*fn)(void* user, const char* name), void* user) {
    DIR* d = opendir(dir_utf8 && dir_utf8[0] ? dir_utf8 : ".");
    if (!d) return false;
    for (struct dirent* e; (e = readdir(d)) != NULL;) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char path[2048];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", dir_utf8 && dir_utf8[0] ? dir_utf8 : ".", e->d_name);
        if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode)) fn(user, e->d_name);
    }
    closedir(d);
    return true;
}

// Android (android/platform_android.c): the settings folder, the file pickers and the touch input are its own.
#ifndef __ANDROID__
bool tl_config_dir(char* out, size_t cap) {
    const char* home = getenv("HOME");
    if (!home) return false;
    char dir[1024], parent[1024];
    snprintf(parent, sizeof parent, "%s/.config", home);
    snprintf(dir, sizeof dir, "%s/.config/tlender", home);
    mkdir(parent, 0755);
    mkdir(dir, 0755);
    snprintf(out, cap, "%s", dir);
    return true;
}

bool tl_screen_pixel(int x, int y, unsigned* rgb) {
    (void)x;
    (void)y;
    (void)rgb;
    return false;
}

bool platform_file_dialog(struct GLFWwindow* parent, bool save, FileKind kind, char* path, size_t cap) {
    (void)parent; (void)save; (void)kind; (void)path; (void)cap;
    return false; // native dialogs are only implemented on Windows for now
}

int platform_file_dialog_multi(struct GLFWwindow* parent, const char* label, const char* extensions, char (*out)[1024],
                               int cap) {
    (void)parent; (void)label; (void)extensions; (void)out; (void)cap;
    return 0;
}


bool platform_folder_dialog(struct GLFWwindow* parent, const char* title, char* path, size_t cap) {
    (void)parent; (void)title; (void)path; (void)cap;
    return false;
}

void platform_existing_folder(const char* path, char* out, size_t cap) {
    (void)path;
    if (cap) out[0] = '\0';
}
void platform_input_hook(struct GLFWwindow* window) { (void)window; }
PlatformWheel platform_last_wheel(void) { return PLATFORM_WHEEL_MOUSE; }
float platform_pen_pressure(void) { return -1.0f; }
bool platform_pointer_begin(void) { return false; } // nothing recorded here: one sample a frame
int platform_pointer_take(PlatformPointerSample* out, int cap) {
    (void)out; (void)cap;
    return 0;
}
uint32_t platform_pointer_dropped(void) { return 0; }
void platform_pointer_end(void) {}
bool platform_touch_take(float* pan_x, float* pan_y, float* zoom, float* cx, float* cy) {
    (void)pan_x; (void)pan_y; (void)zoom; (void)cx; (void)cy;
    return false;
}
bool platform_touch_peek(int* fingers, float* cx, float* cy) {
    (void)fingers; (void)cx; (void)cy;
    return false;
}
bool platform_touch_screen(void) { return false; }
void platform_text_input(bool want) { (void)want; }
void platform_touch_hover_mode(bool on) { (void)on; }
int platform_touch_points(int* ids, float* xy, int cap) {
    (void)ids; (void)xy; (void)cap;
    return 0; // the mouse stands for a finger (ui_vcam.c)
}
void platform_touch_raw_mode(bool on) { (void)on; }
void platform_set_sticky_mods(int glfw_mods) { (void)glfw_mods; }
void platform_set_key_target(float x, float y) { (void)x; (void)y; }
void platform_point_at(float x, float y) { (void)x; (void)y; }
bool platform_file_dialog_ext(struct GLFWwindow* parent, bool save, const char* label, const char* extensions,
                              char* path, size_t cap) {
    (void)parent; (void)save; (void)label; (void)extensions; (void)path; (void)cap;
    return false;
}
#endif

struct TlThread {
    pthread_t handle;
    int (*fn)(void*);
    void* arg;
};

static void* thread_entry(void* p) {
    TlThread* t = p;
    t->fn(t->arg);
    return NULL;
}

TlThread* tl_thread_start(int (*fn)(void* arg), void* arg) {
    TlThread* t = calloc(1, sizeof *t);
    t->fn = fn;
    t->arg = arg;
    if (pthread_create(&t->handle, NULL, thread_entry, t) != 0) {
        free(t);
        return NULL;
    }
    return t;
}

void tl_thread_join(TlThread* t) {
    if (!t) return;
    pthread_join(t->handle, NULL);
    free(t);
}

int tl_cpu_count(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
}

double tl_free_memory_gb(void) {
    long pages = sysconf(_SC_AVPHYS_PAGES), size = sysconf(_SC_PAGESIZE);
    return pages > 0 && size > 0 ? (double)pages * (double)size / (1024.0 * 1024.0 * 1024.0) : 0.0;
}

double tl_process_memory_mb(void) { return 0.0; } // not measured here (tests only)

double tl_peak_memory_mb(void) {
    struct rusage ru;
    return getrusage(RUSAGE_SELF, &ru) == 0 ? (double)ru.ru_maxrss / 1024.0 : 0.0; // kilobytes on Linux and Android
}

double tl_time_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

uint32_t tl_thread_id(void) { return (uint32_t)(uintptr_t)pthread_self(); }
void tl_thread_set_low_priority(bool low) {
#ifdef __ANDROID__
    setpriority(PRIO_PROCESS, (id_t)gettid(), low ? 10 : 0); // per thread on Android (Linux threads are tasks)
#else
    (void)low; // nice() is per process on Linux
#endif
}
int32_t tl_atomic_add(volatile int32_t* p, int32_t v) { return __atomic_add_fetch(p, v, __ATOMIC_SEQ_CST); }
int32_t tl_atomic_load(volatile int32_t* p) { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }
void tl_atomic_store(volatile int32_t* p, int32_t v) { __atomic_store_n(p, v, __ATOMIC_SEQ_CST); }
bool tl_atomic_cas(volatile int32_t* p, int32_t expected, int32_t desired) {
    return __atomic_compare_exchange_n(p, &expected, desired, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
uint64_t tl_atomic_or64(volatile uint64_t* p, uint64_t v) { return __atomic_fetch_or(p, v, __ATOMIC_SEQ_CST); }
void tl_yield(void) { sched_yield(); }
void tl_cpu_relax(void) {
#if defined(__aarch64__) || defined(__arm__)
    __asm__ __volatile__("yield");
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
}

void tl_sleep_seconds(double s) {
    if (s <= 0.0) return;
    struct timespec ts;
    ts.tv_sec = (time_t)s;
    ts.tv_nsec = (long)((s - (double)ts.tv_sec) * 1e9);
    nanosleep(&ts, NULL);
}

void tl_terminate_process(int code) { _exit(code); }

// --- Thread pool (the same scheme as Windows': generations, an atomic item counter, the caller waiting for the items
// and the workers inside the job, not for every worker; a short spin before sleeping) ---
// Phones: the spin is shorter (battery) and the pool skips one core for the UI thread's frame on big.LITTLE chips.
#define POOL_MAX 31
#ifdef __ANDROID__
#define POOL_SPIN_SECONDS 0.00005
#else
#define POOL_SPIN_SECONDS 0.0002
#endif
static struct {
    volatile int32_t state; // 0 not started, 1 starting, 2 ready, 3 unavailable
    int workers;
    pthread_mutex_t lock, call;
    pthread_cond_t wake, done_cv;
    volatile int32_t gen, next, count, done, open, active;
    void (*fn)(void*, int);
    void* arg;
} g_pool = { 0, 0, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER,
             PTHREAD_COND_INITIALIZER, 0, 0, 0, 0, 0, 0, NULL, NULL };
static __thread int t_pool_worker;

static void pool_take_items(void) {
    for (;;) {
        int32_t i = tl_atomic_add(&g_pool.next, 1) - 1;
        if (i >= g_pool.count) break;
        g_pool.fn(g_pool.arg, (int)i);
        if (tl_atomic_add(&g_pool.done, 1) == g_pool.count) {
            pthread_mutex_lock(&g_pool.lock);
            pthread_cond_signal(&g_pool.done_cv);
            pthread_mutex_unlock(&g_pool.lock);
        }
    }
}

static int pool_worker(void* p) {
    (void)p;
    t_pool_worker = 1;
    int32_t seen = 0;
    for (;;) {
        if (tl_atomic_load(&g_pool.gen) == seen) {
            double until = tl_time_seconds() + POOL_SPIN_SECONDS;
            for (int k = 0; tl_atomic_load(&g_pool.gen) == seen; k++) {
                tl_cpu_relax();
                if ((k & 63) == 63 && tl_time_seconds() > until) break;
            }
            pthread_mutex_lock(&g_pool.lock);
            while (tl_atomic_load(&g_pool.gen) == seen) pthread_cond_wait(&g_pool.wake, &g_pool.lock);
            pthread_mutex_unlock(&g_pool.lock);
        }
        seen = tl_atomic_load(&g_pool.gen);
        tl_atomic_add(&g_pool.active, 1); // inside: the caller does not reuse the job until this leaves
        if (tl_atomic_load(&g_pool.open) && tl_atomic_load(&g_pool.gen) == seen) pool_take_items();
        tl_atomic_add(&g_pool.active, -1);
    }
    return 0;
}

static bool pool_ready(void) {
    if (tl_atomic_cas(&g_pool.state, 0, 1)) {
        int n = tl_cpu_count() - 1;
        n = n > POOL_MAX ? POOL_MAX : n;
        int started = 0;
        for (int i = 0; i < n; i++) started += tl_thread_start(pool_worker, NULL) != NULL; // kept until the process ends
        g_pool.workers = started;
        tl_atomic_store(&g_pool.state, started > 0 ? 2 : 3);
        return started > 0;
    }
    int32_t st;
    while ((st = tl_atomic_load(&g_pool.state)) == 1) sched_yield();
    return st == 2;
}

int tl_pool_threads(void) { return pool_ready() ? g_pool.workers + 1 : 1; }

void tl_parallel_for(int count, void (*fn)(void* arg, int index), void* arg) {
    if (count <= 0) return;
    if (count == 1 || t_pool_worker || !pool_ready() || pthread_mutex_trylock(&g_pool.call) != 0) {
        for (int i = 0; i < count; i++) fn(arg, i);
        return;
    }
    g_pool.fn = fn;
    g_pool.arg = arg;
    g_pool.count = count;
    tl_atomic_store(&g_pool.done, 0);
    tl_atomic_store(&g_pool.next, 0);
    pthread_mutex_lock(&g_pool.lock);
    tl_atomic_store(&g_pool.open, 1); // before the generation: a worker that sees it finds the job open
    tl_atomic_add(&g_pool.gen, 1);
    pthread_cond_broadcast(&g_pool.wake);
    pthread_mutex_unlock(&g_pool.lock);
    t_pool_worker = 1; // nested calls from fn run serially
    pool_take_items();
    t_pool_worker = 0;
    double until = tl_time_seconds() + POOL_SPIN_SECONDS;
    for (int k = 0; tl_atomic_load(&g_pool.done) < count; k++) {
        tl_cpu_relax();
        if ((k & 63) == 63 && tl_time_seconds() > until) break;
    }
    pthread_mutex_lock(&g_pool.lock);
    while (tl_atomic_load(&g_pool.done) < count) pthread_cond_wait(&g_pool.done_cv, &g_pool.lock);
    pthread_mutex_unlock(&g_pool.lock);
    // closed: a worker waking now does not join; the ones inside are leaving (every item is done)
    tl_atomic_store(&g_pool.open, 0);
    for (int k = 0; tl_atomic_load(&g_pool.active) > 0; k++) {
        if (k < 4096) tl_cpu_relax();
        else sched_yield();
    }
    pthread_mutex_unlock(&g_pool.call);
}

// External programs: not here (the FlowHMR bridge is for the PC)
struct TlProcess { int unused; };
TlProcess* tl_process_start(const char* cmdline, const char* cwd, char* err, size_t cap) {
    (void)cmdline, (void)cwd;
    if (err && cap) snprintf(err, cap, "%s", TR("Programas externos só no PC."));
    return NULL;
}
size_t tl_process_read(TlProcess* p, char* buf, size_t cap) { (void)p, (void)buf, (void)cap; return 0; }
bool tl_process_done(TlProcess* p, int* code) { (void)p; if (code) *code = -1; return true; }
void tl_process_kill(TlProcess* p) { (void)p; }
void tl_process_free(TlProcess* p) { (void)p; }

#endif
