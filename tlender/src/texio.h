// The texturing in the .tlend (v39): an optional "texpaint" block at the end of the scene with the projects, texture
// sets, layers and effects as text, and the painted texels in a binary file next to the .tlend ("<name>.tltex", written
// atomically): every allocated block of every paint plane deflated (in parallel), the baked mesh maps in half floats.
// The text names the binary file and its content hash, so a stale or missing .tltex is told apart (the layers then
// open empty, with a warning). Undo copies and the GPU keep nothing here.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

struct Scene;

#define TEXIO_SIDECAR_EXT ".tltex"

// Writes the block (nothing without projects) and the binary file next to tlend_path. False with the reason in err.
bool texio_save(FILE* f, const struct Scene* s, const char* tlend_path, char* err, size_t err_cap);
// Reads the block after its first line ("texpaint ...", in *line) and the binary file. warn (may be NULL) gets a
// message when the binary file is missing or does not match. False on a malformed block.
bool texio_load(FILE* f, char** line, size_t* cap, struct Scene* s, const char* tlend_path, char* warn, size_t warn_cap);
// The binary file's path for a .tlend path.
void texio_sidecar_path(const char* tlend_path, char* out, size_t cap);
// Time and size of the last save / load (bench): ms and the binary file's bytes.
extern double texio_last_ms;
extern long long texio_last_bytes;

// The library's files (texlib.c) in the same text: layers / effects without their painted texels.
struct TexLayer;
struct TexEffect;
bool texio_write_layers(FILE* f, const struct TexLayer* layers, int count);
bool texio_write_effects(FILE* f, const struct TexEffect* fx, int count);
// Read back (the uids as written: the caller gives new ones). False on a malformed text.
bool texio_read_layers(FILE* f, char** line, size_t* cap, struct TexLayer** out, int* count);
bool texio_read_effects(FILE* f, char** line, size_t* cap, struct TexEffect** out, int* count);
