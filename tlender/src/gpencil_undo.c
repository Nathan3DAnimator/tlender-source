// The Grease Pencil part of an undo step (gpencil_undo.h).
#include "gpencil_undo.h"

#include <stdlib.h>
#include <string.h>

#include "gpencil_internal.h"
#include "scene.h"

size_t gp_undo_bytes(const Scene* s) {
    static uint32_t stamp;
    if (++stamp == 0) ++stamp; // 0: a block never visited
    size_t held = 0;
    for (int i = 0; i < s->gpencil_cap; i++) {
        const GpData* g = &s->gpencils[i];
        if (!g->used) continue;
        for (int l = 0; l < g->layer_count; l++)
            for (int f = 0; f < g->layers[l].frame_count; f++) {
                const GpDrawing* d = g->layers[l].frames[f].drawing;
                for (int b = 0; b < d->block_count; b++) {
                    if (d->blocks[b]->mark == stamp) continue;
                    d->blocks[b]->mark = stamp;
                    held += gp_block_bytes(d->blocks[b]);
                }
            }
    }
    size_t all = gp_block_memory();
    return all > held ? all - held : 0;
}

void gp_undo_free(GpUndo* u) {
    if (!u) return;
    for (int i = 0; i < u->count; i++) gp_data_free(&u->data[i]);
    free(u->data);
    free(u->slots);
    memset(u, 0, sizeof *u);
}

bool gp_undo_capture(GpUndo* u, const Scene* s) {
    memset(u, 0, sizeof *u);
    int n = 0;
    for (int i = 0; i < s->gpencil_cap; i++) n += s->gpencils[i].used ? 1 : 0;
    if (!n) return true;
    u->data = calloc((size_t)n, sizeof *u->data);
    u->slots = malloc(sizeof *u->slots * (size_t)n);
    if (!u->data || !u->slots) {
        gp_undo_free(u);
        return false;
    }
    for (int i = 0; i < s->gpencil_cap; i++) {
        if (!s->gpencils[i].used) continue;
        u->slots[u->count] = i;
        if (!gp_data_copy(&u->data[u->count], &s->gpencils[i])) {
            gp_undo_free(u);
            return false;
        }
        u->count++;
    }
    return true;
}

bool gp_undo_restore(const GpUndo* u, Scene* s) {
    for (int i = 0; i < s->gpencil_cap; i++)
        if (s->gpencils[i].used) gp_data_free(&s->gpencils[i]);
    bool ok = true;
    for (int i = 0; i < u->count; i++)
        ok = scene_reserve_gpencils(s, u->slots[i] + 1) && gp_data_copy(&s->gpencils[u->slots[i]], &u->data[i]) && ok;
    return ok;
}
