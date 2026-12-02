// Compilers other than MSVC (clang of the Android NDK: Tlender Mobile; gcc/clang on Linux): the MSVC names the code
// uses, mapped to their POSIX equivalents. Force-included (-include) by CMakeLists.txt when the compiler is not MSVC.
#pragma once
#if !defined(_MSC_VER)
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _fseeki64 fseeko
#define _ftelli64 ftello
#define strtok_s strtok_r

static inline int tl_strcpy_s_(char* dst, size_t cap, const char* src) {
    if (!dst || !cap) return 22;
    snprintf(dst, cap, "%s", src ? src : "");
    return 0;
}
#define strcpy_s tl_strcpy_s_

// __declspec(thread), __declspec(align(n)), __declspec(noinline), __declspec(noreturn)
#define __declspec(x) TL_DECLSPEC_##x
#define TL_DECLSPEC_thread __thread
#define TL_DECLSPEC_noinline __attribute__((noinline))
#define TL_DECLSPEC_noreturn __attribute__((noreturn))
#define TL_DECLSPEC_dllimport
#define TL_DECLSPEC_dllexport __attribute__((visibility("default")))
#define TL_DECLSPEC_align(n) __attribute__((aligned(n)))
#endif

#ifdef __ANDROID__
// Android's libvulkan exports the Vulkan 1.1 core only: the 1.2 functions the app calls directly come through
// vkGetDeviceProcAddr (vkctx.c). Defined before <vulkan/vulkan.h> is read, so its prototype is renamed too.
#define vkGetBufferDeviceAddress tl_vkGetBufferDeviceAddress
#endif
