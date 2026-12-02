// The contact tracks of the Mocap tab (plan RG4): RGB MoCap's foot-lock timeline (mocap/footlock_editor.py,
// foot_contacts.py, preview_data.load_contact_track) on its own files, so the engine's `correct` stage reads our edits
// as it reads its window's.
//
// Four tracks: left foot, right foot, left hand, right hand. Frames are the motion's (zero based, end exclusive). What
// the correction found: `corrected_<base>_contacts.npz` (`segments` (S, 6): foot, start, end, anchor x y z; `automatic`
// (A, 3): foot, start, end) and the hands in `corrected_<base>_correction.json` (`hand_lock.segments`/`automatic`). The
// edits: `footlock_<base>_state.json` = {frames, fps, sources, revision, manual, file} (a small commit record) and the
// ranges in `footlock_<base>_edit0.json` / `_edit1.json` alternately = {revision, ranges}; frames, fps and sources (the
// `corrected_<base>_sources.json` stamps) must be those of the motion, or the correction ignores the edits. Each edit is
// a command (undo/redo, at most 100), as in its window. Pure logic: the interface (ui_mocap_rg4.c) draws it.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define MCT_TRACKS 4 // left foot, right foot, left hand, right hand
#define MCT_UNDO 100

typedef struct McRange {
    int start, end; // [start, end) motion frames
} McRange;

typedef struct McTrack {
    McRange* r;
    int n, cap;
} McTrack;

typedef struct McCommand {
    int track, index;
    bool had, has; // a range before / after (none before: inserted; none after: deleted)
    McRange before, after;
} McCommand;

typedef struct MocapContacts {
    bool available;        // loaded (a corrected result with its contact files)
    char project[1024];
    char base[48];         // "initial" for "corrected_initial"
    int frames;            // the motion's frames
    double fps;
    char* sources;         // the raw JSON object of corrected_<base>_sources.json (its numbers kept as written)
    McTrack ranges[MCT_TRACKS];
    McTrack automatic[MCT_TRACKS];
    char revision[64];     // the saved state's ("" none)
    bool manual;           // the ranges are edits (else the automatic ones)
    char mode[16];         // flat | multi_level
    char warning[300];     // edits that belong to an older motion (ignored), as its window says
    McCommand undo[MCT_UNDO], redo[MCT_UNDO];
    int nundo, nredo;
    int sel_track, sel_index; // the selected range (-1: none)
    int saves;                // files written (the tests)
} MocapContacts;

void mct_init(MocapContacts* c);
void mct_free(MocapContacts* c);
// "corrected_initial" -> "initial"; "" when kind is not a corrected result (no contacts).
const char* mct_base_of(const char* kind, char* out, size_t cap);
// Reads the contacts of <project>/<kind> (kind: corrected_<base>). False with the reason (err "" when the result simply
// has no contacts yet: not corrected, or a correction pending).
bool mct_load(MocapContacts* c, const char* project, const char* kind, char* err, size_t cap);

// Index of the range that holds frame (-1: none); the insertion index of a new range at frame (bisect_right).
int mct_find(const MocapContacts* c, int track, int frame);
int mct_insertion(const MocapContacts* c, int track, int frame);
// Whether a track holds the frame
bool mct_active(const MocapContacts* c, int track, int frame);
// The frames a range may take while it is edited: [low, high) between its neighbours. index: the range edited, or (new)
// the insertion index.
void mct_limits(const MocapContacts* c, int track, int index, bool existing, int* low, int* high);

// The commands (each kept for undo; the caller saves after them with mct_save).
bool mct_change(MocapContacts* c, int track, int index, const McRange* before, const McRange* after); // NULL before: insert
bool mct_add(MocapContacts* c, int track, int frame); // a lock of 0.3 s at frame, up to the next one (add_contact)
bool mct_delete_selected(MocapContacts* c);
bool mct_undo(MocapContacts* c);
bool mct_redo(MocapContacts* c);
void mct_reset_track(MocapContacts* c, int track); // the track back to automatic (clears undo); then mct_save
// Writes the edits as its window writes them: manual true = the ranges (edit file + state), false = every track back to
// automatic (state only: "Reset All Locks to Automatic"). False with the reason.
bool mct_save(MocapContacts* c, bool manual, char* err, size_t cap);
// The four tracks sorted, overlaps joined, inside [0, frames] (foot_contacts.normalize_ranges). False when a range is
// invalid.
bool mct_normalize(McTrack* t, int frames);
