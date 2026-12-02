// The printable shortcut sheet (shortcut_sheet.h): the list of commands, the keyboard and the PDF.
#include "shortcut_sheet.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

static bool listed_context(KmContext c) {
    return c == KMC_WINDOW || c == KMC_VIEW3D || c == KMC_OBJECT || c == KMC_EDIT || c == KMC_MESH || c == KMC_ARMATURE || c == KMC_POSE ||
           c == KMC_CURVE;
}

int shortcut_sheet_actions(const Keymap* km, const Keymap* base, int* out, int cap) {
    int n = 0;
    for (int a = 0; a < KM_ACTION_COUNT; a++) {
        if (!listed_context(keymap_action_context((KmAction)a))) continue;
        bool bound = km->chord[a][0].key || km->chord[a][1].key || (base && (base->chord[a][0].key || base->chord[a][1].key));
        if (!bound) continue;
        if (out && n < cap) out[n] = a;
        n++;
    }
    return n;
}

int shortcut_sheet_key_action(const Keymap* km, int key) {
    static const KmContext order[] = { KMC_WINDOW, KMC_VIEW3D, KMC_OBJECT, KMC_EDIT, KMC_MESH };
    if (!key) return -1;
    for (size_t o = 0; o < sizeof order / sizeof order[0]; o++)
        for (int a = 0; a < KM_ACTION_COUNT; a++) {
            if (keymap_action_context((KmAction)a) != order[o]) continue;
            for (int s = 0; s < KM_SLOTS; s++)
                if (km->chord[a][s].key == key && km->chord[a][s].mods == 0) return a;
        }
    return -1;
}

// --- a growing buffer of text ---------------------------------------------------------------------------------------------

typedef struct Buf {
    char* data;
    size_t len, cap;
    bool failed;
} Buf;

static void buf_add(Buf* b, const char* text, size_t n) {
    if (b->failed) return;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 16384;
        while (cap < b->len + n + 1) cap *= 2;
        char* grown = realloc(b->data, cap);
        if (!grown) {
            b->failed = true;
            return;
        }
        b->data = grown;
        b->cap = cap;
    }
    memcpy(b->data + b->len, text, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void buf_printf(Buf* b, const char* fmt, ...) {
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (n > 0) buf_add(b, text, (size_t)n < sizeof text ? (size_t)n : sizeof text - 1);
}

// UTF-8 to the bytes of a PDF string in WinAnsi (the Latin letters of Portuguese and Spanish are there), escaped;
// at most max_chars letters.
static void pdf_text(const char* utf8, int max_chars, char* out, size_t cap) {
    size_t n = 0;
    int chars = 0;
    for (const unsigned char* p = (const unsigned char*)utf8; *p && n + 5 < cap && chars < max_chars; chars++) {
        unsigned cp = *p;
        if (cp < 0x80) p++;
        else if ((cp & 0xE0) == 0xC0 && p[1]) cp = ((cp & 0x1F) << 6) | (p[1] & 0x3F), p += 2;
        else if ((cp & 0xF0) == 0xE0 && p[1] && p[2]) cp = ((cp & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F), p += 3;
        else if (p[1] && p[2] && p[3]) cp = '?', p += 4;
        else cp = '?', p++;
        if (cp == 0x2013 || cp == 0x2014) cp = '-';
        else if (cp == 0x2192) cp = '>';
        else if (cp > 0xFF) cp = '?';
        if (cp == '(' || cp == ')' || cp == '\\') out[n++] = '\\', out[n++] = (char)cp;
        else if (cp < 0x20) out[n++] = ' ';
        else if (cp < 0x80) out[n++] = (char)cp;
        else n += (size_t)snprintf(out + n, cap - n, "\\%03o", cp);
    }
    out[n] = '\0';
}

static void text_at(Buf* b, int font, float size, float x, float y, const char* utf8, int max_chars) {
    char t[400];
    pdf_text(utf8, max_chars, t, sizeof t);
    buf_printf(b, "BT /F%d %.1f Tf %.1f %.1f Td (%s) Tj ET\n", font, size, x, y, t);
}

// --- the keyboard ---------------------------------------------------------------------------------------------------------

typedef struct KeyCap {
    const char* key; // ImGui's name (keymap_parse_chord); "" a gap
    const char* cap; // what the key shows
    float w;         // in key units
} KeyCap;

static const KeyCap ROW0[] = { { "Escape", "Esc", 1 }, { "", "", 1 },   { "F1", "F1", 1 }, { "F2", "F2", 1 },   { "F3", "F3", 1 },   { "F4", "F4", 1 },
                               { "", "", 0.5f },       { "F5", "F5", 1 }, { "F6", "F6", 1 }, { "F7", "F7", 1 },   { "F8", "F8", 1 },   { "", "", 0.5f },
                               { "F9", "F9", 1 },      { "F10", "F10", 1 }, { "F11", "F11", 1 }, { "F12", "F12", 1 } };
static const KeyCap ROW1[] = { { "GraveAccent", "`", 1 }, { "1", "1", 1 }, { "2", "2", 1 }, { "3", "3", 1 }, { "4", "4", 1 }, { "5", "5", 1 },
                               { "6", "6", 1 },           { "7", "7", 1 }, { "8", "8", 1 }, { "9", "9", 1 }, { "0", "0", 1 }, { "Minus", "-", 1 },
                               { "Equal", "=", 1 },       { "Backspace", "Backspace", 2 } };
static const KeyCap ROW2[] = { { "Tab", "Tab", 1.5f }, { "Q", "Q", 1 }, { "W", "W", 1 }, { "E", "E", 1 }, { "R", "R", 1 },
                               { "T", "T", 1 },        { "Y", "Y", 1 }, { "U", "U", 1 }, { "I", "I", 1 }, { "O", "O", 1 },
                               { "P", "P", 1 },        { "LeftBracket", "[", 1 }, { "RightBracket", "]", 1 }, { "Backslash", "\\", 1.5f } };
static const KeyCap ROW3[] = { { "", "Caps", 1.75f }, { "A", "A", 1 }, { "S", "S", 1 }, { "D", "D", 1 }, { "F", "F", 1 },
                               { "G", "G", 1 },       { "H", "H", 1 }, { "J", "J", 1 }, { "K", "K", 1 }, { "L", "L", 1 },
                               { "Semicolon", ";", 1 }, { "Apostrophe", "'", 1 }, { "Enter", "Enter", 2.25f } };
static const KeyCap ROW4[] = { { "", "Shift", 2.25f }, { "Z", "Z", 1 }, { "X", "X", 1 }, { "C", "C", 1 }, { "V", "V", 1 },
                               { "B", "B", 1 },        { "N", "N", 1 }, { "M", "M", 1 }, { "Comma", ",", 1 }, { "Period", ".", 1 },
                               { "Slash", "/", 1 },    { "", "Shift", 2.75f } };
static const KeyCap ROW5[] = { { "", "Ctrl", 1.5f }, { "", "", 1 }, { "", "Alt", 1.5f }, { "Space", "Space", 6.5f }, { "", "Alt", 1.5f }, { "", "", 1 },
                               { "", "Ctrl", 2 } };
static const struct {
    const KeyCap* keys;
    int count;
} ROWS[] = { { ROW0, 16 }, { ROW1, 14 }, { ROW2, 14 }, { ROW3, 13 }, { ROW4, 12 }, { ROW5, 7 } };

static void keyboard(Buf* b, const Keymap* km, float x0, float top, float unit, float row_h) {
    for (size_t r = 0; r < sizeof ROWS / sizeof ROWS[0]; r++) {
        float x = x0, y = top - (float)(r + 1) * row_h - (r > 0 ? 6.0f : 0.0f);
        for (int k = 0; k < ROWS[r].count; k++) {
            const KeyCap* c = &ROWS[r].keys[k];
            float w = c->w * unit;
            if (c->cap[0]) {
                KmChord chord = { 0, 0 };
                int action = c->key[0] && keymap_parse_chord(c->key, &chord) ? shortcut_sheet_key_action(km, chord.key) : -1;
                buf_printf(b, "%s %.1f %.1f %.1f %.1f re %s\n", action >= 0 ? "0.86 0.92 1 rg" : "0.96 g", x + 1.0f, y + 1.0f, w - 2.0f, row_h - 2.0f, "B");
                buf_printf(b, "0 g\n");
                text_at(b, 2, 6.5f, x + 3.0f, y + row_h - 9.0f, c->cap, 10);
                if (action >= 0) { // what it does, in up to two short lines
                    const char* label = keymap_action_label((KmAction)action);
                    int per = (int)(w / 2.35f);
                    if (per < 4) per = 4;
                    text_at(b, 1, 4.2f, x + 3.0f, y + row_h - 16.0f, label, per);
                    size_t skip = 0; // the second line: what comes after `per` letters (UTF-8 aware)
                    int chars = 0;
                    while (label[skip] && chars < per) {
                        skip++;
                        while (((unsigned char)label[skip] & 0xC0) == 0x80) skip++;
                        chars++;
                    }
                    if (label[skip]) text_at(b, 1, 4.2f, x + 3.0f, y + row_h - 21.5f, label + skip, per);
                }
            }
            x += w;
        }
    }
}

// --- the PDF --------------------------------------------------------------------------------------------------------------

#define SHEET_MAX_PAGES 16
#define PAGE_W 595.0f
#define PAGE_H 842.0f

bool shortcut_sheet_pdf(const char* path, const char* profile, const Keymap* km, const Keymap* base, char* err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    static int actions[KM_ACTION_COUNT];
    int count = shortcut_sheet_actions(km, base, actions, KM_ACTION_COUNT);
    Buf pages[SHEET_MAX_PAGES];
    memset(pages, 0, sizeof pages);
    int page_count = 0;
    float margin = 28.0f, row_h = 9.6f, y = 0.0f;
    float col_key = base ? 300.0f : 360.0f, col_base = 440.0f; // where the key columns begin
    char title[200], text[160];
    Buf* b = NULL;
    for (int i = 0; i <= count; i++) {
        if (!b || y < margin + row_h) { // a new page: its header (and on the first one the keyboard)
            if (page_count == SHEET_MAX_PAGES) break;
            b = &pages[page_count++];
            buf_printf(b, "0.4 w 0.55 G\n");
            snprintf(title, sizeof title, TR("Tlender: atalhos do perfil %s"), profile && profile[0] ? profile : "Tlender");
            text_at(b, 2, 13.0f, margin, PAGE_H - margin - 8.0f, title, 90);
            y = PAGE_H - margin - 26.0f;
            if (page_count == 1) {
                text_at(b, 1, 7.0f, margin, y, TR("O que cada tecla faz sozinha na vista 3D (as teclas em azul têm um comando):"), 120);
                float unit = (PAGE_W - 2.0f * margin) / 15.0f, key_h = 27.0f;
                keyboard(b, km, margin, y - 4.0f, unit, key_h);
                y -= 4.0f + 6.0f * key_h + 6.0f + 18.0f;
            }
            text_at(b, 2, 7.5f, margin, y, TR("Comando"), 60);
            if (base) {
                snprintf(text, sizeof text, TR("No %s"), profile && profile[0] ? profile : "Tlender");
                text_at(b, 2, 7.5f, col_key, y, text, 40);
                text_at(b, 2, 7.5f, col_base, y, TR("No Tlender"), 40);
            } else {
                text_at(b, 2, 7.5f, col_key, y, TR("Atalho"), 40);
            }
            buf_printf(b, "%.1f %.1f m %.1f %.1f l S\n", margin, y - 2.5f, PAGE_W - margin, y - 2.5f);
            y -= row_h + 2.0f;
        }
        if (i == count) break;
        int a = actions[i];
        char here[96], there[96];
        keymap_display_action(km, (KmAction)a, here, sizeof here);
        text_at(b, 1, 7.0f, margin, y, keymap_action_label((KmAction)a), base ? 62 : 76);
        text_at(b, 1, 7.0f, col_key, y, here[0] ? here : "-", 32);
        if (base) {
            keymap_display_action(base, (KmAction)a, there, sizeof there);
            text_at(b, 1, 7.0f, col_base, y, there[0] ? there : "-", 30);
        }
        y -= row_h;
    }
    // the file: catalog, pages, two fonts, then a page and its content for each page
    Buf out;
    memset(&out, 0, sizeof out);
    size_t offsets[5 + 2 * SHEET_MAX_PAGES];
    int objects = 4 + 2 * page_count;
    buf_printf(&out, "%%PDF-1.4\n%%\xE2\xE3\xCF\xD3\n");
    offsets[1] = out.len;
    buf_printf(&out, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    offsets[2] = out.len;
    buf_printf(&out, "2 0 obj\n<< /Type /Pages /Count %d /Kids [", page_count);
    for (int p = 0; p < page_count; p++) buf_printf(&out, "%d 0 R ", 5 + 2 * p);
    buf_printf(&out, "] >>\nendobj\n");
    offsets[3] = out.len;
    buf_printf(&out, "3 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>\nendobj\n");
    offsets[4] = out.len;
    buf_printf(&out, "4 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>\nendobj\n");
    for (int p = 0; p < page_count; p++) {
        offsets[5 + 2 * p] = out.len;
        buf_printf(&out, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %.0f %.0f] /Resources << /Font << /F1 3 0 R /F2 4 0 R >> >> /Contents %d 0 R >>\nendobj\n",
                   5 + 2 * p, PAGE_W, PAGE_H, 6 + 2 * p);
        offsets[6 + 2 * p] = out.len;
        buf_printf(&out, "%d 0 obj\n<< /Length %u >>\nstream\n", 6 + 2 * p, (unsigned)pages[p].len);
        if (pages[p].data) buf_add(&out, pages[p].data, pages[p].len);
        buf_printf(&out, "endstream\nendobj\n");
    }
    size_t xref = out.len;
    buf_printf(&out, "xref\n0 %d\n0000000000 65535 f \n", objects + 1);
    for (int o = 1; o <= objects; o++) buf_printf(&out, "%010u 00000 n \n", (unsigned)offsets[o]);
    buf_printf(&out, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%u\n%%%%EOF\n", objects + 1, (unsigned)xref);
    bool failed = out.failed;
    for (int p = 0; p < page_count; p++) {
        failed |= pages[p].failed;
        free(pages[p].data);
    }
    bool ok = false;
    if (failed) {
        if (err) snprintf(err, err_cap, "%s", TR("sem memória"));
    } else {
        FILE* f = tl_fopen(path, "wb");
        if (f) {
            ok = fwrite(out.data, 1, out.len, f) == out.len;
            ok = fclose(f) == 0 && ok;
        }
        if (!ok && err) snprintf(err, err_cap, "%s", TR("não foi possível gravar o arquivo"));
    }
    free(out.data);
    return ok;
}
