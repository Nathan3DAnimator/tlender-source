// Typed values of a modal transform (numinput.h), Blender's NumInput.
#include "numinput.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

void numinput_reset(NumInput* n, int count, NumUnit unit) {
    memset(n, 0, sizeof *n);
    n->count = count < 1 ? 1 : count > NUMINPUT_MAX ? NUMINPUT_MAX : count;
    n->unit = unit;
}

void numinput_set_count(NumInput* n, int count) {
    n->count = count < 1 ? 1 : count > NUMINPUT_MAX ? NUMINPUT_MAX : count;
    if (n->idx >= n->count) n->idx = n->count - 1;
}

static void refresh_active(NumInput* n) {
    bool any = n->expr;
    for (int i = 0; i < NUMINPUT_MAX; i++) any = any || n->str[i][0] || n->neg[i] || n->inv[i];
    n->active = any;
}

static bool append(NumInput* n, const char* utf8) {
    char* s = n->str[n->idx];
    size_t len = strlen(s), add = strlen(utf8);
    if (len + add + 1 > NUMINPUT_LEN) return true; // full: taken, ignored
    memcpy(s + len, utf8, add + 1);
    n->active = true;
    return true;
}

// UTF-32 -> UTF-8 (0: not printable).
static int utf8(unsigned int c, char out[5]) {
    if (c < 0x20 || c == 0x7F) return 0;
    if (c < 0x80) { out[0] = (char)c; out[1] = 0; return 1; }
    if (c < 0x800) { out[0] = (char)(0xC0 | (c >> 6)); out[1] = (char)(0x80 | (c & 0x3F)); out[2] = 0; return 2; }
    if (c < 0x10000) {
        out[0] = (char)(0xE0 | (c >> 12));
        out[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        out[2] = (char)(0x80 | (c & 0x3F));
        out[3] = 0;
        return 3;
    }
    out[0] = (char)(0xF0 | (c >> 18));
    out[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((c >> 6) & 0x3F));
    out[3] = (char)(0x80 | (c & 0x3F));
    out[4] = 0;
    return 4;
}

bool numinput_char(NumInput* n, unsigned int c) {
    char u[5];
    if (!utf8(c, u)) return false;
    if (c == '=') { // the full expression mode on and off
        n->expr = !n->expr;
        refresh_active(n);
        return true;
    }
    if (n->expr) {
        if (c == ' ' && !n->str[n->idx][0]) return true; // a leading space means nothing
        return append(n, u);
    }
    if ((c >= '0' && c <= '9') || c == '.') return append(n, u);
    if (c == ',') return append(n, "."); // the decimal comma of the keyboard
    if (c == '-') {
        n->neg[n->idx] = !n->neg[n->idx];
        refresh_active(n);
        return true;
    }
    if (c == '/') {
        n->inv[n->idx] = !n->inv[n->idx];
        refresh_active(n);
        return true;
    }
    if (c == '*' || c == '+' || c == '(' || c == ')' || c == '^') {
        // an operator: the rest is an expression ("90*2", "1+0.5"); the sign typed so far goes into the text
        n->expr = true;
        for (int i = 0; i < NUMINPUT_MAX; i++) {
            if (!n->neg[i] && !n->inv[i]) continue;
            char t[NUMINPUT_LEN];
            snprintf(t, sizeof t, "%s%s(%s)", n->inv[i] ? "1/" : "", n->neg[i] ? "-" : "", n->str[i][0] ? n->str[i] : "0");
            snprintf(n->str[i], NUMINPUT_LEN, "%s", t);
            n->neg[i] = n->inv[i] = false;
        }
        if (c == '*' && !n->str[n->idx][0]) { // '*' alone only opens the expression mode, as Blender's numpad *
            refresh_active(n);
            return true;
        }
        return append(n, c == '^' ? "**" : u);
    }
    return false; // letters: X / Y / Z and the other modal keys
}

bool numinput_backspace(NumInput* n, bool all) {
    if (!n->active) return false;
    char* s = n->str[n->idx];
    size_t len = strlen(s);
    if (all) {
        s[0] = '\0';
        n->neg[n->idx] = n->inv[n->idx] = false;
    } else if (!len) { // the sign, then the expression mode go
        if (n->neg[n->idx] || n->inv[n->idx]) n->neg[n->idx] = n->inv[n->idx] = false;
        else n->expr = false;
    } else {
        // the last whole UTF-8 character
        size_t k = len - 1;
        while (k > 0 && ((unsigned char)s[k] & 0xC0) == 0x80) k--;
        s[k] = '\0';
    }
    refresh_active(n);
    return true;
}

void numinput_tab(NumInput* n, bool back) {
    if (n->count <= 1) {
        n->active = true;
        return;
    }
    n->idx = back ? (n->idx + n->count - 1) % n->count : (n->idx + 1) % n->count;
    n->active = true;
}

bool numinput_typed(const NumInput* n, int i) {
    return n->active && i >= 0 && i < n->count && (n->str[i][0] || n->neg[i] || n->inv[i]);
}

bool numinput_value(const NumInput* n, int i, double* out, char* err, size_t err_cap) {
    if (!numinput_typed(n, i)) return false;
    double v = 1.0;
    if (n->str[i][0]) {
        if (!num_expr_eval(n->str[i], n->unit, 0.0f, &v, err, err_cap)) return false;
    } else {
        v = n->inv[i] ? 1.0 : 0.0; // only '-' typed: -0 (nothing), only '/': 1/1
    }
    if (n->neg[i]) v = -v;
    if (n->inv[i]) {
        if (fabs(v) < 1e-30) return false;
        v = 1.0 / v;
    }
    *out = v;
    return true;
}

void numinput_text(const NumInput* n, int i, char* out, size_t cap) {
    const char* s = n->str[i];
    bool cur = n->active && i == n->idx;
    snprintf(out, cap, "%s%s%s%s%s%s", cur ? "[" : "", n->inv[i] ? "1/" : "", n->neg[i] ? "-" : "",
             s[0] ? s : (cur ? "" : "0"), cur ? "|" : "", cur ? "]" : "");
}
