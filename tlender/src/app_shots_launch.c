// Starts the episode's render queue in a process of its own (app_shots.h; plan item P4): this program again, with
// --queue. Apart from app_shots.c so that the Windows headers meet none of the program's.
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#endif

// A file opened by the system's own program for it (a movie in the player): the file is only read by that program.
bool app_open_external(const char* path_utf8) {
#ifdef _WIN32
    wchar_t wpath[1500];
    if (!MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, wpath, 1500)) return false;
    for (wchar_t* p = wpath; *p; p++)
        if (*p == L'/') *p = L'\\';
    return (INT_PTR)ShellExecuteW(NULL, L"open", wpath, NULL, NULL, SW_SHOWNORMAL) > 32;
#else
    (void)path_utf8;
    return false;
#endif
}

bool app_shots_launch_queue(const char* queue_utf8) {
#ifdef _WIN32
    wchar_t exe[1200], wargs[2600];
    char args[2400];
    if (!GetModuleFileNameW(NULL, exe, 1200)) return false;
    snprintf(args, sizeof args, "--queue \"%s\" --console --log \"%s.log\"", queue_utf8, queue_utf8);
    if (!MultiByteToWideChar(CP_UTF8, 0, args, -1, wargs, 2600)) return false;
    SHELLEXECUTEINFOW sei;
    memset(&sei, 0, sizeof sei);
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOASYNC;
    sei.lpVerb = L"open";
    sei.lpFile = exe;
    sei.lpParameters = wargs;
    sei.nShow = SW_SHOWMINNOACTIVE;
    return ShellExecuteExW(&sei) != 0;
#else
    (void)queue_utf8;
    return false;
#endif
}
