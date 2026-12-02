// bake_writer.h: a small job queue (a ring under a spin lock) served by its own threads.
#include "bake_writer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io_fbx_internal.h" // fbx_deflate_thread_free
#include "platform.h"

#define BW_MAX_THREADS 12
#define BW_RING 64

typedef struct BwJob {
    BakeWriteFn fn;
    void* arg;
} BwJob;

struct BakeWriter {
    TlThread* threads[BW_MAX_THREADS];
    int thread_count;
    int max_pending;
    volatile int32_t lock;
    BwJob ring[BW_RING];
    int head, tail;            // under the lock: jobs in [head, tail)
    volatile int32_t pending;  // queued + running
    volatile int32_t closing;
    volatile int32_t failed;
    double waited;             // seconds submit waited for room (the writers are the limit)
    char err[256];
};

static void bw_lock(BakeWriter* w) {
    while (!tl_atomic_cas(&w->lock, 0, 1)) tl_cpu_relax();
}
static void bw_unlock(BakeWriter* w) { tl_atomic_store(&w->lock, 0); }

static void run_job(BakeWriter* w, BwJob j) {
    char err[256] = "";
    bool ok = j.fn(j.arg, err, sizeof err);
    if (!ok && tl_atomic_cas(&w->failed, 0, 1)) snprintf(w->err, sizeof w->err, "%s", err[0] ? err : "Erro ao gravar");
    tl_atomic_add(&w->pending, -1);
}

static int worker(void* arg) {
    BakeWriter* w = arg;
    int idle = 0;
    for (;;) {
        BwJob j = { 0 };
        bool got = false;
        bw_lock(w);
        if (w->head != w->tail) {
            j = w->ring[w->head % BW_RING];
            w->head++;
            got = true;
        }
        bw_unlock(w);
        if (got) {
            run_job(w, j);
            idle = 0;
            continue;
        }
        if (tl_atomic_load(&w->closing)) {
            fbx_deflate_thread_free();
            return 0;
        }
        if (++idle < 64) tl_yield();
        else tl_sleep_seconds(0.0005);
    }
}

BakeWriter* bake_writer_start(int threads, int max_pending) {
    BakeWriter* w = calloc(1, sizeof *w);
    if (!w) return NULL;
    if (threads <= 0) {
        threads = tl_cpu_count() - 2; // the simulating thread mostly waits for the GPU
        if (threads < 1) threads = 1;
        if (threads > BW_MAX_THREADS) threads = BW_MAX_THREADS;
    }
    if (threads > BW_MAX_THREADS) threads = BW_MAX_THREADS;
    w->max_pending = max_pending > 0 ? max_pending : threads + 2;
    if (w->max_pending > BW_RING) w->max_pending = BW_RING;
    for (int i = 0; i < threads; i++) {
        w->threads[i] = tl_thread_start(worker, w);
        if (w->threads[i]) w->thread_count++;
    }
    return w;
}

bool bake_writer_submit(BakeWriter* w, BakeWriteFn fn, void* arg) {
    if (!w || !w->thread_count) { // no threads: write now
        char err[256] = "";
        bool ok = fn(arg, err, sizeof err);
        if (w && !ok && tl_atomic_cas(&w->failed, 0, 1)) snprintf(w->err, sizeof w->err, "%s", err);
        return ok;
    }
    double t0 = tl_time_seconds();
    while (tl_atomic_load(&w->pending) >= w->max_pending) tl_sleep_seconds(0.0002);
    w->waited += tl_time_seconds() - t0;
    tl_atomic_add(&w->pending, 1);
    bw_lock(w);
    w->ring[w->tail % BW_RING] = (BwJob){ fn, arg };
    w->tail++;
    bw_unlock(w);
    return !tl_atomic_load(&w->failed);
}

int bake_writer_pending(BakeWriter* w) { return w ? tl_atomic_load(&w->pending) : 0; }

bool bake_writer_finish(BakeWriter* w, char* err, int cap) {
    if (!w) return true;
    while (tl_atomic_load(&w->pending) > 0) tl_sleep_seconds(0.0005);
    tl_atomic_store(&w->closing, 1);
    for (int i = 0; i < w->thread_count; i++) tl_thread_join(w->threads[i]);
    if (getenv("TLENDER_BAKE_PROFILE")) fprintf(stderr, "[bake writer] %d threads, submit waited %.2f s\n", w->thread_count, w->waited);
    bool ok = !w->failed;
    if (!ok && err && cap > 0) snprintf(err, (size_t)cap, "%s", w->err);
    free(w);
    return ok;
}
