// The ring behind platform_pointer_* (platform.h; Onda 2 of the Grease Pencil, notas-dev/grease-pencil.md): pure C, no OS
// call, so the tests run the same code platform_win32.c and android/glfw_android.c use (pointer_queue.c, in the PC and
// the Android source lists and in tlender_tests; test mode gpencil-entrada).
//
// Ownership: a PointerQueue is plain memory with no pointer inside: the platforms keep ONE static instance (zeroed, then
// ptrq_reset), the tests their own on the stack. Nothing to free.
// Thread: whoever owns the instance; the platforms use it on the main thread only (see platform.h).
//
// Rules (the tests check each one):
// - Samples are recorded only inside a contact: ptrq_down opens one (a new serial; a contact still open is closed first
//   with UP | CANCEL), ptrq_move adds to it (ignored with no open contact), ptrq_up closes it.
// - The ring keeps the last PTRQ_CAP samples (absolute indices: `head` counts every sample ever written). A sample not
//   taken yet that gets overwritten counts in `dropped` (the reader skips to the oldest one kept).
// - ptrq_move drops an exact repeat of the contact's last sample (same x, y, t): the Windows mouse history overlaps
//   from one WM_MOUSEMOVE to the next.
// - Reading follows ONE contact: ptrq_begin picks the latest one (false when none, or its DOWN was overwritten); ptrq_take
//   returns its samples in order and stops after its UP; samples of a later contact are never returned to that reader.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "platform.h"

#define PTRQ_CAP 1024 // ~1 s of a 1 kHz mouse; 32 KiB

typedef struct PointerQueue {
    PlatformPointerSample s[PTRQ_CAP]; // s[i % PTRQ_CAP] for absolute index i
    uint64_t head;       // samples ever written (the next goes to head % PTRQ_CAP)
    uint64_t down_at;    // absolute index of the latest contact's DOWN sample (valid when contact != 0)
    uint32_t contact;    // serial of the latest contact (0: none yet); a new one on each ptrq_down
    bool open;           // the latest contact has no UP yet
    // the reader
    uint32_t reading;    // the contact being read (0: none)
    uint64_t read;       // absolute index of its next sample
    bool read_done;      // its UP was returned
    uint32_t dropped;    // its samples overwritten before taken (since ptrq_begin)
} PointerQueue;

void ptrq_reset(PointerQueue* q);                       // empty, no contact, no reader
void ptrq_down(PointerQueue* q, PlatformPointerSample s); // flags become DOWN
void ptrq_move(PointerQueue* q, PlatformPointerSample s); // flags become 0
void ptrq_up(PointerQueue* q, PlatformPointerSample s, bool cancel); // flags UP (| CANCEL); ignored with no open contact
// Windows' histories come NEWEST FIRST (GetMouseMovePointsEx, GetPointer*InfoHistory: entry 0 is the current one).
// Pushes, oldest first, the entries newer than the contact's last sample: the last sample is looked for in the list
// (same x, y, t) and only what came after it goes in; when it is not there (more than the list moved, or the first call
// of the contact) every entry goes in. Returns how many went in. Ignored with no open contact.
int ptrq_move_history(PointerQueue* q, const PlatformPointerSample* newest_first, int n);

bool ptrq_begin(PointerQueue* q);
int ptrq_take(PointerQueue* q, PlatformPointerSample* out, int cap);
void ptrq_end(PointerQueue* q);
