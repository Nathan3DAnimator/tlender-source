// The 3D view's own undo and the next name of a file (view_history.h).
#include "view_history.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

void view_history_clear(ViewHistory* h) {
    h->count = 0;
    h->at = -1;
}

bool view_state_same(const ViewState* a, const ViewState* b) {
    return a->ortho == b->ortho && fabsf(a->dist - b->dist) < 1e-4f && fabsf(a->yaw - b->yaw) < 1e-5f && fabsf(a->pitch - b->pitch) < 1e-5f &&
           v3_len(v3_sub(a->target, b->target)) < 1e-4f;
}

bool view_history_push(ViewHistory* h, const ViewState* s) {
    if (h->at >= 0 && h->at < h->count && view_state_same(&h->items[h->at], s)) return false;
    h->count = h->at + 1; // what was ahead can't be redone any more
    if (h->count == VIEW_HISTORY_MAX) {
        memmove(&h->items[0], &h->items[1], sizeof h->items[0] * (VIEW_HISTORY_MAX - 1));
        h->count--;
    }
    h->items[h->count] = *s;
    h->at = h->count++;
    return true;
}

bool view_history_undo(ViewHistory* h, ViewState* out) {
    if (h->at <= 0) return false;
    *out = h->items[--h->at];
    return true;
}

bool view_history_redo(ViewHistory* h, ViewState* out) {
    if (h->at < 0 || h->at + 1 >= h->count) return false;
    *out = h->items[++h->at];
    return true;
}

void path_increment(const char* path, char* out, size_t cap) {
    if (!cap) return;
    size_t len = strlen(path), name = 0;
    for (size_t i = 0; i < len; i++)
        if (path[i] == '/' || path[i] == '\\') name = i + 1;
    size_t dot = len; // the extension: the last dot of the name (not its first character)
    for (size_t i = len; i > name + 1; i--)
        if (path[i - 1] == '.') {
            dot = i - 1;
            break;
        }
    size_t d0 = dot; // the digits right before the extension
    while (d0 > name && path[d0 - 1] >= '0' && path[d0 - 1] <= '9') d0--;
    if (d0 == dot) { // no number: "_001"
        snprintf(out, cap, "%.*s_001%s", (int)dot, path, path + dot);
        return;
    }
    // the number plus one, in the same digits (one more when it overflows: 99 -> 100); the digits before the last 9
    // are kept as text, so any length works
    char digits[64];
    size_t nd = dot - d0;
    if (nd >= sizeof digits) nd = sizeof digits - 1;
    memcpy(digits, path + dot - nd, nd);
    digits[nd] = '\0';
    int i = (int)nd - 1;
    while (i >= 0 && digits[i] == '9') digits[i--] = '0';
    if (i >= 0) {
        digits[i]++;
        snprintf(out, cap, "%.*s%s%s", (int)(dot - nd), path, digits, path + dot);
    } else {
        snprintf(out, cap, "%.*s1%s%s", (int)(dot - nd), path, digits, path + dot);
    }
}
