// Writing a bake's frames on threads while the simulation goes on (session S3): the smoke's OpenVDB files and the
// liquid's .tlliq were converted, compressed and written by the thread that simulates, between frames, so the GPU waited
// for the disk and the disk for the GPU. A BakeWriter runs the writes of the frames already simulated on its own threads
// (one file per job, several at once: the zip compression is the slow part), with a bound on the frames waiting (their
// data is in memory).
#pragma once
#include <stdbool.h>

typedef struct BakeWriter BakeWriter;

// A job writes one frame: returns false with a message on failure. It owns `arg` and frees it.
typedef bool (*BakeWriteFn)(void* arg, char* err, int cap);

// threads 0: from the core count (all but two, at most 12); max_pending: jobs waiting at most (submit waits beyond, 0: threads + 2).
BakeWriter* bake_writer_start(int threads, int max_pending);
// Queues a job (waits while the queue is full). False when the writer failed already (the job is run anyway to free it).
bool bake_writer_submit(BakeWriter* w, BakeWriteFn fn, void* arg);
int bake_writer_pending(BakeWriter* w); // jobs queued or running
// Waits for every job, stops the threads and frees the writer. False (with the first error) when a job failed.
bool bake_writer_finish(BakeWriter* w, char* err, int cap);
