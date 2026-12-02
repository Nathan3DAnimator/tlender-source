// The example projects shipped with the program (data/examples/*.tlend, made by exemplos/primeiros-passos): the splash
// and the manual's "example:<id>" links open them. An example opens as an untitled file (app_open_path), so saving asks
// for a name and never writes into the installed folder, which updates replace. No UI nor App here (tlender_tests docs).
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct ExampleProject {
    const char* id;    // the manual's link: "example:<id>"
    const char* file;  // in data/examples
    const char* title; // msgid (TR at the call)
    const char* tip;   // msgid
} ExampleProject;

int examples_count(void);
const ExampleProject* examples_get(int index); // NULL out of range
const ExampleProject* examples_find(const char* id);
// TLENDER_DATA_DIR/examples, else <exe folder>/data/examples. False when the folder is not there.
bool examples_dir(char* out, size_t cap);
// The file of an example, false when the id is unknown or the file is missing.
bool examples_path(const char* id, char* out, size_t cap);
// path is a file inside dir (any slash; letter case ignored on Windows' paths).
bool examples_inside(const char* dir, const char* path);
