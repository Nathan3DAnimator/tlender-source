// Shared by the smoke files (smoke_solver.c, smoke_emit.c, smoke_sim.c): row ranges on the thread pool.
#pragma once
#include "platform.h"

typedef struct SmokeParRange {
    void (*fn)(void* arg, int start, int end);
    void* arg;
    int rows, block;
} SmokeParRange;

static void smoke_par_item(void* a, int index) {
    SmokeParRange* p = a;
    int s = index * p->block, e = s + p->block;
    p->fn(p->arg, s, e > p->rows ? p->rows : e);
}

// fn(arg, start, end) over rows 0..rows-1 in blocks (a few per thread, at least `grain` rows each).
static inline void smoke_par_rows(int rows, int grain, void (*fn)(void* arg, int start, int end), void* arg) {
    if (rows <= 0) return;
    int blocks = tl_pool_threads() * 4;
    if (grain < 1) grain = 1;
    if (blocks > rows / grain) blocks = rows / grain;
    if (blocks < 1) blocks = 1;
    SmokeParRange p = { fn, arg, rows, (rows + blocks - 1) / blocks };
    if (blocks == 1) {
        fn(arg, 0, rows);
        return;
    }
    tl_parallel_for((rows + p.block - 1) / p.block, smoke_par_item, &p);
}
