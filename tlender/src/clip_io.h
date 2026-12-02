// The .tlend's motion tracking and render layer blocks (v80; clip_io.c).
#pragma once
#include <stdbool.h>
#include <stdio.h>

struct Scene;

// "tracking ..." (the clips with everything) ... "trackingend", then "viewlayers ..." when the scene has them.
void tracking_save_tlend(FILE* f, const struct Scene* s, const char* path);
// From the "tracking" line in *line; false on a broken block.
bool tracking_load_tlend(FILE* f, char** line, size_t* cap, struct Scene* s, const char* path);
bool viewlayers_load_tlend(FILE* f, char** line, size_t* cap, struct Scene* s);
