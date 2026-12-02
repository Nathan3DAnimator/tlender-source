// The Grease Pencil part of an undo step (gpencil.h's "Undo"): what app.c's UndoState keeps. A piece of its own so the
// tests run the same code as the app. Main thread only.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "gpencil.h"

struct Scene;

typedef struct GpUndo {
    GpData* data; // one gp_data_copy per used slot (the drawings shared); owned
    int* slots;   // its slot in Scene.gpencils; owned
    int count;
} GpUndo;

// Into a zeroed / freed u. False without memory (u left empty).
bool gp_undo_capture(GpUndo* u, const struct Scene* s);
// The scene's slots become the step's (those it does not have are freed). The step stays as it was. False without
// memory (the slots that could not be copied are left unused).
bool gp_undo_restore(const GpUndo* u, struct Scene* s);
void gp_undo_free(GpUndo* u); // NULL-safe
// Bytes of the Grease Pencil blocks the scene does NOT hold (gp_block_memory() minus the distinct blocks reachable from
// s's slots, deduplicated through GpBlock.mark with a new stamp per call; drawing headers, a few pointers per block, are
// not counted): what the undo steps
// (and a running timeline drag's GpUndo) keep alive. app.c's undo memory limit adds it to mesh_snap_memory()
// (`while (limit && mesh_snap_memory() + gp_undo_bytes(s) > limit && ...)`). O(the scene's blocks). Main thread.
size_t gp_undo_bytes(const struct Scene* s);
