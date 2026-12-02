// The ring of pointer samples (pointer_queue.h).
#include "pointer_queue.h"

#include <string.h>

void ptrq_reset(PointerQueue* q) { memset(q, 0, sizeof *q); }

// One more sample. When it overwrites the reader's next one, that one is lost (and if it was the contact's UP, the reader
// is over: what comes after belongs to a later contact).
static void push(PointerQueue* q, PlatformPointerSample s) {
    if (q->reading && !q->read_done && q->head >= PTRQ_CAP && q->read == q->head - PTRQ_CAP) {
        if (q->s[q->read % PTRQ_CAP].flags & PLATFORM_PTR_UP) q->read_done = true;
        q->read++;
        q->dropped++;
    }
    q->s[q->head % PTRQ_CAP] = s;
    q->head++;
}

void ptrq_up(PointerQueue* q, PlatformPointerSample s, bool cancel) {
    if (!q->open) return;
    s.flags = (uint8_t)(PLATFORM_PTR_UP | (cancel ? PLATFORM_PTR_CANCEL : 0));
    push(q, s);
    q->open = false;
}

void ptrq_down(PointerQueue* q, PlatformPointerSample s) {
    if (q->open) ptrq_up(q, q->s[(q->head - 1) % PTRQ_CAP], true); // its UP never came: closed where it was
    if (!++q->contact) q->contact = 1;
    q->down_at = q->head;
    q->open = true;
    s.flags = PLATFORM_PTR_DOWN;
    push(q, s);
}

static bool same_sample(const PlatformPointerSample* a, const PlatformPointerSample* b) {
    return a->x == b->x && a->y == b->y && a->t == b->t;
}

void ptrq_move(PointerQueue* q, PlatformPointerSample s) {
    if (!q->open || same_sample(&s, &q->s[(q->head - 1) % PTRQ_CAP])) return;
    s.flags = 0;
    push(q, s);
}

int ptrq_move_history(PointerQueue* q, const PlatformPointerSample* newest_first, int n) {
    if (!q->open) return 0;
    const PlatformPointerSample last = q->s[(q->head - 1) % PTRQ_CAP];
    int newer = 0; // the entries before the last one recorded (all of them when it is not in the list)
    while (newer < n && !same_sample(&newest_first[newer], &last)) newer++;
    uint64_t head = q->head;
    for (int i = newer - 1; i >= 0; i--) ptrq_move(q, newest_first[i]);
    return (int)(q->head - head);
}

bool ptrq_begin(PointerQueue* q) {
    q->reading = 0;
    q->read_done = false;
    q->dropped = 0;
    if (!q->contact || q->head - q->down_at > PTRQ_CAP) return false;
    q->reading = q->contact;
    q->read = q->down_at;
    return true;
}

int ptrq_take(PointerQueue* q, PlatformPointerSample* out, int cap) {
    int n = 0;
    while (q->reading && !q->read_done && n < cap && q->read < q->head) {
        out[n] = q->s[q->read++ % PTRQ_CAP];
        if (out[n++].flags & PLATFORM_PTR_UP) q->read_done = true;
    }
    return n;
}

void ptrq_end(PointerQueue* q) { q->reading = 0; }
