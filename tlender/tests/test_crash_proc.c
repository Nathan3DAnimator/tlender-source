// Win32 helpers of the crash report tests (test_crash.c), in a unit of their own: windows.h clashes with names of the
// app's headers that test_core.c includes (rig.h's DriverType).
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

// Runs this exe again with args (UTF-8), its output discarded; waits up to timeout_ms. False when it can't start or
// it did not end in time (then it is killed).
bool test_run_self(const char* args, int timeout_ms, uint32_t* exit_code) {
    wchar_t exe[1024], wargs[2048], cmd[3200];
    GetModuleFileNameW(NULL, exe, 1024);
    MultiByteToWideChar(CP_UTF8, 0, args, -1, wargs, 2048);
    _snwprintf(cmd, 3200, L"\"%ls\" %ls", exe, wargs);
    cmd[3199] = 0;
    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES; // the child's output stays out of the test log
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return false;
    DWORD wait = WaitForSingleObject(pi.hProcess, (DWORD)timeout_ms);
    DWORD code = 0;
    if (wait != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (exit_code) *exit_code = code;
    return wait == WAIT_OBJECT_0;
}

// A fresh folder in %TEMP% (UTF-8, with an accent on purpose: the reports' paths are UTF-8).
bool test_temp_folder(const char* name, char* out, size_t cap) {
    wchar_t tmp[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, tmp)) return false;
    char t8[1024];
    WideCharToMultiByte(CP_UTF8, 0, tmp, -1, t8, sizeof t8, NULL, NULL);
    snprintf(out, cap, "%s%s_%lu", t8, name, GetCurrentProcessId());
    wchar_t w[1100];
    MultiByteToWideChar(CP_UTF8, 0, out, -1, w, 1100);
    CreateDirectoryW(w, NULL);
    return true;
}

void test_make_folder(const char* path) {
    wchar_t w[1100];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1100);
    CreateDirectoryW(w, NULL);
}

long test_file_size(const char* path) {
    wchar_t w[1100];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1100);
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(w, GetFileExInfoStandard, &a)) return -1;
    return (long)a.nFileSizeLow;
}

void test_remove_tree(const char* dir) {
    wchar_t w[1100];
    MultiByteToWideChar(CP_UTF8, 0, dir, -1, w, 1098);
    for (wchar_t* c = w; *c; c++)
        if (*c == L'/') *c = L'\\';
    w[wcslen(w) + 1] = 0; // double-terminated for SHFileOperation
    SHFILEOPSTRUCTW op;
    memset(&op, 0, sizeof op);
    op.wFunc = FO_DELETE;
    op.pFrom = w;
    op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
}
#endif

#ifdef _WIN32
// Every file under root (recursive, UTF-8 paths with '/'), for the importers' fuzz (test_estabilidade.c)
void test_walk_files(const char* root, void (*fn)(void* user, const char* path), void* user) {
    wchar_t pat[1100];
    char base[1024];
    snprintf(base, sizeof base, "%s", root);
    MultiByteToWideChar(CP_UTF8, 0, base, -1, pat, 1090);
    wcscat(pat, L"/*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        char name[600], path[1700];
        WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof name, NULL, NULL);
        snprintf(path, sizeof path, "%s/%s", base, name);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) test_walk_files(path, fn, user);
        else fn(user, path);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
#endif

#ifdef _WIN32
// The watchdog's tests (test_crash.c): a message-only window of the calling thread, and its messages pumped for a
// while (what a modal dialog's loop does).
void* test_message_window_create(void) {
    return CreateWindowExW(0, L"STATIC", L"vigia", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
}
void test_message_window_destroy(void* hwnd) {
    if (hwnd) DestroyWindow((HWND)hwnd);
}
void test_pump_messages_for(double seconds) {
    ULONGLONG t0 = GetTickCount64();
    while ((double)(GetTickCount64() - t0) < seconds * 1000.0) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(10);
    }
}
#endif
