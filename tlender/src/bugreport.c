// Bug reports (bugreport.h).
#include "bugreport.h"

#include "crashlog.h"
#include "image.h"
#include "imageout.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif
#ifndef _WIN32
#include <errno.h>
#include <sys/stat.h>
#endif

// Accented letters (UTF-8, Latin-1 Supplement) to their ASCII letter
static char fold_latin1(unsigned cp) {
    static const char* const map = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    if (cp >= 0xC0 && cp <= 0xFF) return map[cp - 0xC0];
    return 0;
}

void bugreport_slug(const char* title, char* out, size_t cap) {
    size_t n = 0, limit = cap ? (cap - 1 < 48 ? cap - 1 : 48) : 0;
    bool dash = false;
    const unsigned char* s = (const unsigned char*)(title ? title : "");
    while (*s && n < limit) {
        unsigned cp = *s++;
        if (cp >= 0xC0 && cp < 0xE0 && (*s & 0xC0) == 0x80) cp = ((cp & 0x1F) << 6) | (*s++ & 0x3F);
        else if (cp >= 0x80) { // other multi-byte characters: skipped
            while ((*s & 0xC0) == 0x80) s++;
            cp = ' ';
        }
        char c = cp < 0x80 ? (char)cp : fold_latin1(cp);
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        bool word = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (word) {
            if (dash && n) out[n++] = '-';
            if (n < limit) out[n++] = c;
            dash = false;
        } else {
            dash = true;
        }
    }
    while (n && out[n - 1] == '-') n--;
    if (!n) {
        snprintf(out, cap, "bug");
        return;
    }
    out[n] = 0;
}

#ifdef _WIN32
static bool make_dir_new(const char* path) {
    wchar_t w[1100];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1100);
    return CreateDirectoryW(w, NULL) != FALSE;
}
static bool dir_exists_err(void) { return GetLastError() == ERROR_ALREADY_EXISTS; }
#else // Android and Linux: the same exclusive creation (the report folder was never made there)
static bool make_dir_new(const char* path) { return mkdir(path, 0755) == 0; }
static bool dir_exists_err(void) { return errno == EEXIST; }
#endif

// A compressed PNG (the Output tab's encoder; a window capture is 14 MB stored, ~0.3 MB compressed), rows top first.
static bool write_png(const char* path, const uint8_t* rgba, int w, int h) {
    size_t len = 0;
    uint8_t* png = png_encode(rgba, w, h, 4, 8, 15, &len);
    if (!png) return png_write_rgba(path, rgba, w, h);
    FILE* f = tl_fopen(path, "wb");
    bool ok = f && fwrite(png, 1, len, f) == len;
    if (f) ok = (fclose(f) == 0) && ok;
    free(png);
    return ok;
}

// Markdown text of a field: kept as typed (the reader is a person or Claude), "(vazio)" when empty.
static void field(FILE* f, const char* title, const char* text) {
    fprintf(f, "## %s\n\n%s\n\n", title, text && text[0] ? text : "(vazio)");
}

bool bugreport_save(const BugReportData* r, const char* base, char* out_dir, size_t dir_cap, char* out_file,
                    size_t file_cap, char* err, size_t err_cap) {
    if (err_cap) err[0] = 0;
    char root[1100];
    if (base && base[0]) {
        snprintf(root, sizeof root, "%s/bugReport", base);
        make_dir_new(base);
        make_dir_new(root);
    } else if (!crash_reports_dir("bugReport", root, sizeof root)) {
        snprintf(err, err_cap, "não foi possível criar a pasta %s", root);
        return false;
    }
    char slug[64], stamp[64];
    bugreport_slug(r->title, slug, sizeof slug);
    crash_timestamp(stamp, sizeof stamp);
    // The folder: created new (an existing one is never reused)
    bool made = false;
    for (int n = 1; n < 10000 && !made; n++) {
        if (n == 1) snprintf(out_dir, dir_cap, "%s/%s_%s", root, slug, stamp);
        else snprintf(out_dir, dir_cap, "%s/%s_%s_%d", root, slug, stamp, n);
        crash_native_slashes(out_dir);
        if (make_dir_new(out_dir)) made = true;
        else if (!dir_exists_err()) break;
    }
    if (!made) {
        snprintf(err, err_cap, "não foi possível criar a pasta do relatório em %s", root);
        return false;
    }
    // The images first (the report links the ones written)
    char names[32][64];
    int written = 0;
    for (int i = 0; i < r->image_count && i < 32; i++) {
        const BugImage* im = &r->images[i];
        if (!im->rgba || im->width <= 0 || im->height <= 0) continue;
        char path[1200];
        snprintf(names[written], sizeof names[0], "imagem_%02d.png", written + 1);
        snprintf(path, sizeof path, "%s/%s", out_dir, names[written]);
        if (write_png(path, im->rgba, im->width, im->height)) written++;
    }
    snprintf(out_file, file_cap, "%s/report.md", out_dir);
    crash_native_slashes(out_file);
    FILE* f = tl_fopen(out_file, "wb");
    if (!f) {
        snprintf(err, err_cap, "não foi possível gravar %s", out_file);
        return false;
    }
    char when[64];
    snprintf(when, sizeof when, "%s", stamp);
    when[10] = ' ';
    when[13] = when[16] = ':';
    fprintf(f, "# Bug: %s\n\n", r->title && r->title[0] ? r->title : "(sem título)");
    fprintf(f, "> Relatório de bug do Tlender. A descrição e os passos são do usuário; o resto (programa, sistema, estado do "
               "app, últimas ações e log) foi juntado pelo programa no momento do envio.\n\n");
    fprintf(f, "- **Quando**: %s\n- **Imagens**: %d\n\n", when, written);
    field(f, "Descrição", r->description);
    field(f, "Passos para reproduzir", r->steps);
    if (written) {
        fprintf(f, "## Imagens\n\n");
        int k = 0;
        for (int i = 0; i < r->image_count && i < 32 && k < written; i++) {
            const BugImage* im = &r->images[i];
            if (!im->rgba || im->width <= 0 || im->height <= 0) continue;
            fprintf(f, "### %d. %s (%d x %d)\n\n![%s](%s)\n\n", k + 1, im->label[0] ? im->label : names[k], im->width,
                    im->height, im->label[0] ? im->label : names[k], names[k]);
            k++;
        }
    }
    if (r->include_context) {
        size_t cap = 256 * 1024;
        char* ctx = malloc(cap);
        if (ctx) {
            size_t n = crash_context_markdown(ctx, cap, CRASH_CTX_ALL);
            fwrite(ctx, 1, n, f);
            free(ctx);
        }
    }
    bool ok = !ferror(f);
    fclose(f);
    if (!ok) snprintf(err, err_cap, "erro ao gravar %s", out_file);
    return ok;
}

uint8_t* bugreport_downscale(const uint8_t* rgba, int w, int h, int max_side, int* out_w, int* out_h) {
    if (!rgba || w <= 0 || h <= 0 || max_side <= 0) return NULL;
    int ow = w, oh = h;
    if (w > max_side || h > max_side) {
        if (w >= h) {
            ow = max_side;
            oh = (int)((long long)h * max_side / w);
        } else {
            oh = max_side;
            ow = (int)((long long)w * max_side / h);
        }
        if (ow < 1) ow = 1;
        if (oh < 1) oh = 1;
    }
    uint8_t* out = malloc((size_t)ow * oh * 4);
    if (!out) return NULL;
    for (int y = 0; y < oh; y++) {
        int y0 = (int)((long long)y * h / oh), y1 = (int)((long long)(y + 1) * h / oh);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < ow; x++) {
            int x0 = (int)((long long)x * w / ow), x1 = (int)((long long)(x + 1) * w / ow);
            if (x1 <= x0) x1 = x0 + 1;
            unsigned sum[4] = { 0, 0, 0, 0 }, cnt = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    const uint8_t* p = rgba + ((size_t)yy * w + xx) * 4;
                    for (int c = 0; c < 4; c++) sum[c] += p[c];
                    cnt++;
                }
            uint8_t* q = out + ((size_t)y * ow + x) * 4;
            for (int c = 0; c < 4; c++) q[c] = (uint8_t)(sum[c] / cnt);
        }
    }
    *out_w = ow;
    *out_h = oh;
    return out;
}

#ifdef _WIN32
// 32-bit BGRA rows (bottom-up when h > 0) to RGBA top-down, opaque.
static uint8_t* bgra_to_rgba(const uint8_t* bits, int w, int h, int stride, bool bottom_up, bool keep_alpha) {
    uint8_t* out = malloc((size_t)w * h * 4);
    if (!out) return NULL;
    for (int y = 0; y < h; y++) {
        const uint8_t* src = bits + (size_t)(bottom_up ? h - 1 - y : y) * stride;
        uint8_t* dst = out + (size_t)y * w * 4;
        for (int x = 0; x < w; x++) {
            dst[x * 4 + 0] = src[x * 4 + 2];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + 0];
            dst[x * 4 + 3] = keep_alpha ? src[x * 4 + 3] : 255;
        }
    }
    return out;
}

uint8_t* bugreport_capture_window(struct GLFWwindow* window, int* width, int* height) {
    HWND hwnd = window ? glfwGetWin32Window(window) : NULL;
    RECT rc;
    if (!hwnd || !GetClientRect(hwnd, &rc)) return NULL;
    POINT tl = { 0, 0 };
    ClientToScreen(hwnd, &tl);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return NULL;
    // From the screen (what the user sees: a flip-model swapchain is not in the window's own DC)
    HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = NULL;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    uint8_t* out = NULL;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        if (BitBlt(mem, 0, 0, w, h, screen, tl.x, tl.y, SRCCOPY | CAPTUREBLT)) {
            GdiFlush();
            out = bgra_to_rgba(bits, w, h, w * 4, false, false);
        }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
    if (out) {
        *width = w;
        *height = h;
    }
    return out;
}

uint8_t* bugreport_capture_window_content(struct GLFWwindow* window, int* width, int* height) {
    HWND hwnd = window ? glfwGetWin32Window(window) : NULL;
    RECT rc;
    if (!hwnd || !GetClientRect(hwnd, &rc)) return NULL;
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return NULL;
    HDC wdc = GetDC(hwnd), mem = CreateCompatibleDC(wdc);
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = NULL;
    HBITMAP bmp = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    uint8_t* out = NULL;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        // PW_CLIENTONLY (1) | PW_RENDERFULLCONTENT (2): the flip-model swapchain as composited, the client area only
        if (PrintWindow(hwnd, mem, 1 | 2)) {
            GdiFlush();
            out = bgra_to_rgba(bits, w, h, w * 4, false, false);
        }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(hwnd, wdc);
    if (out) {
        *width = w;
        *height = h;
    }
    return out;
}

uint8_t* bugreport_clipboard_image(int* width, int* height) {
    if (!OpenClipboard(NULL)) return NULL;
    uint8_t* out = NULL;
    UINT fmt = IsClipboardFormatAvailable(CF_DIBV5) ? CF_DIBV5 : (IsClipboardFormatAvailable(CF_DIB) ? CF_DIB : 0);
    HANDLE h = fmt ? GetClipboardData(fmt) : NULL;
    const BITMAPINFOHEADER* bh = h ? (const BITMAPINFOHEADER*)GlobalLock(h) : NULL;
    if (bh) {
        int w = bh->biWidth, hh = bh->biHeight < 0 ? -bh->biHeight : bh->biHeight;
        bool bottom_up = bh->biHeight > 0;
        int bpp = bh->biBitCount;
        size_t header = bh->biSize;
        if (bh->biCompression == BI_BITFIELDS && bh->biSize == sizeof(BITMAPINFOHEADER)) header += 12; // the masks
        size_t palette = bpp <= 8 ? (size_t)(bh->biClrUsed ? bh->biClrUsed : (1u << bpp)) * 4 : 0;
        const uint8_t* bits = (const uint8_t*)bh + header + palette;
        if (w > 0 && hh > 0 && (bpp == 32 || bpp == 24)) {
            int stride = ((w * bpp + 31) / 32) * 4;
            if (bpp == 32) {
                // Alpha in 32-bit DIBs is often garbage (0): kept only when some pixel has it non-zero
                bool any_alpha = false;
                for (int y = 0; y < hh && !any_alpha; y++)
                    for (int x = 0; x < w; x++)
                        if (bits[(size_t)y * stride + x * 4 + 3]) {
                            any_alpha = true;
                            break;
                        }
                out = bgra_to_rgba(bits, w, hh, stride, bottom_up, any_alpha && fmt == CF_DIBV5);
            } else {
                out = malloc((size_t)w * hh * 4);
                if (out)
                    for (int y = 0; y < hh; y++) {
                        const uint8_t* src = bits + (size_t)(bottom_up ? hh - 1 - y : y) * stride;
                        for (int x = 0; x < w; x++) {
                            uint8_t* d = out + ((size_t)y * w + x) * 4;
                            d[0] = src[x * 3 + 2];
                            d[1] = src[x * 3 + 1];
                            d[2] = src[x * 3 + 0];
                            d[3] = 255;
                        }
                    }
            }
            if (out) {
                *width = w;
                *height = hh;
            }
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    return out;
}

int bugreport_clipboard_files(char (*paths)[1024], int cap) {
    if (!IsClipboardFormatAvailable(CF_HDROP) || !OpenClipboard(NULL)) return 0;
    int n = 0;
    HDROP drop = (HDROP)GetClipboardData(CF_HDROP);
    if (drop) {
        UINT count = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
        for (UINT i = 0; i < count && n < cap; i++) {
            wchar_t w[1024];
            if (DragQueryFileW(drop, i, w, 1024))
                if (WideCharToMultiByte(CP_UTF8, 0, w, -1, paths[n], 1024, NULL, NULL) > 0) n++;
        }
    }
    CloseClipboard();
    return n;
}
#else
uint8_t* bugreport_capture_window(struct GLFWwindow* window, int* width, int* height) {
    (void)window; (void)width; (void)height;
    return NULL;
}
uint8_t* bugreport_capture_window_content(struct GLFWwindow* window, int* width, int* height) {
    (void)window; (void)width; (void)height;
    return NULL;
}
uint8_t* bugreport_clipboard_image(int* width, int* height) {
    (void)width; (void)height;
    return NULL;
}
int bugreport_clipboard_files(char (*paths)[1024], int cap) {
    (void)paths; (void)cap;
    return 0;
}
#endif
