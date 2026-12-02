// platform_win32.c's pointer hook without a screen (test mode gpencil-entrada): messages sent to a hidden window. A unit
// of its own: windows.h clashes with names of the headers test_core.c includes.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include "platform.h"

// Mouse messages of one drag; promoted: marked as made from a pen or a finger (they must not be recorded)
static void drag(HWND hwnd, int base, bool promoted) {
    SetMessageExtraInfo(promoted ? (LPARAM)0xFF515700 : 0);
    SendMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(base, base)); // hover: not recorded
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(base + 10, base + 20));
    SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(base + 30, base + 40));
    SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM((short)-5, (short)-7)); // captured, left of the window
    SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(base + 50, base + 60));
    SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(base + 70, base + 80));
    SetMessageExtraInfo(0);
}

// A real drag, then a promoted one. real: what was read after the first; again: what a new read gives after the second
// (the same contact, when nothing more was recorded). False without a window.
bool test_pointer_win(PlatformPointerSample* real, int* n_real, PlatformPointerSample* again, int* n_again, int cap) {
    if (!glfwInit()) return false;
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    GLFWwindow* w = glfwCreateWindow(200, 150, "pointer", NULL, NULL);
    glfwDefaultWindowHints();
    if (!w) return false;
    platform_input_hook(w);
    HWND hwnd = glfwGetWin32Window(w);
    drag(hwnd, 0, false);
    *n_real = platform_pointer_begin() ? platform_pointer_take(real, cap) : 0;
    platform_pointer_end();
    drag(hwnd, 100, true);
    *n_again = platform_pointer_begin() ? platform_pointer_take(again, cap) : 0;
    platform_pointer_end();
    glfwDestroyWindow(w);
    return true;
}
