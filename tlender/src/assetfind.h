// The search for missing files (Blender's File > External Data > Find Missing Files, made smarter): when a texture,
// sound, video or other file of the scene is not on this computer, it is looked for and the best candidate offered.
//
// What is tried, best first:
//   - Idêntico: a file with the same fingerprint (size + hash of its start and end) the .tlend recorded when it was
//     saved ("tlassets", fileio.c), whatever its name: a renamed or moved copy;
//   - Mesmo lugar: the same name under a search folder with the original's last folders (a project folder moved or
//     copied to another drive: "D:/Proj/tex/a.png" found as "E:/Backup/Proj/tex/a.png");
//   - Mesmo nome: the file name anywhere under the search folders (ties: the most folder names in common with the
//     original, then the nearest to the .tlend);
//   - Outra extensão: the same name with another extension of the kind ("a.png" -> "a.jpg", "a.wav" -> "a.mp3");
//   - Nome parecido: the same name once case, separators and copy marks ("a (1).png", "a_copy.png", "a.001.png") go.
// The search folders: the .tlend's, its parent and grandparent, the nearest folder of the original path that still
// exists, the ones the user adds, then the user's Documents, Downloads, Desktop, Pictures, Videos and Music. It runs on
// its own thread (assetfind_start) or inline (assetfind_run, the tests).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "extdata.h"

// --- Fingerprints ------------------------------------------------------------------------------------------------------
// The size and a hash of the first and last 64 KB of a file (cached by path, size and date). False when unreadable.
bool assetfind_fingerprint(const char* path, uint64_t* size, uint64_t* qhash);
// The fingerprints the opened .tlend recorded for its files (kept until cleared).
void assetfind_note(const char* path, uint64_t size, uint64_t qhash);
bool assetfind_noted(const char* path, uint64_t* size, uint64_t* qhash);
void assetfind_clear_notes(void);

// --- The search -------------------------------------------------------------------------------------------------------
typedef enum FindMatch {
    FIND_NONE = 0,
    FIND_SIMILAR,   // Nome parecido
    FIND_OTHER_EXT, // Outra extensão
    FIND_SAME_NAME, // Mesmo nome
    FIND_SAME_PLACE,// Mesmo lugar
    FIND_IDENTICAL, // Idêntico
    FIND_MATCH_COUNT
} FindMatch;
const char* assetfind_match_name(FindMatch m); // msgid
const char* assetfind_match_tip(FindMatch m);  // msgid

typedef struct FindItem {
    char path[PACKFILE_PATH_LEN];  // the missing file
    ExtKind kind;
    bool has_fp;                   // size/qhash known (recorded by the .tlend)
    uint64_t size, qhash;
    // results
    char found[PACKFILE_PATH_LEN]; // the best candidate ("" none)
    FindMatch match;
    bool content_differs;          // same name but another size/hash than recorded
    int candidates;                // how many files matched at all
} FindItem;

#define ASSETFIND_MAX_ROOTS 24

// Inline search (cancel: polled, may be NULL). progress (0..1) and scanned (files seen) updated as it goes.
void assetfind_run(FindItem* items, int count, const char* const* roots, int root_count, volatile int32_t* cancel,
                   volatile int32_t* scanned);
// The default search folders for a scene saved at tlend_path (may be "") and its missing files. Returns the count.
int assetfind_default_roots(const char* tlend_path, const FindItem* items, int count, char (*out)[PACKFILE_PATH_LEN],
                            int cap);

typedef struct FindJob FindJob;
FindJob* assetfind_start(const FindItem* items, int count, const char* const* roots, int root_count);
bool assetfind_done(FindJob* j);
int assetfind_scanned(FindJob* j); // files seen so far
const FindItem* assetfind_items(FindJob* j, int* count); // valid once done
void assetfind_cancel(FindJob* j);
void assetfind_free(FindJob* j); // cancels and waits when still running
