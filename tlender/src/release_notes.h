// The release notes (Help > Release Notes, and the splash after an update): what changed in each version, with
// screenshots and before/after numbers. Files: data/release_notes/<version>/{pt,en,es}.md and the images next to them
// (copied next to the executable when it is built and into the package). No UI here (ui_release_notes.c draws them).
//
// Markup, one element per line:
//   # Tlender 0.08                 the version's title
//   @date 2026-10-28               its date
//   @summary text                  one line for the splash's notice
//   ## Section {#id}               an item: a feature, an improvement, an optimization, a fix
//   @kind novo|melhoria|desempenho|correcao   its badge (the item's kind)
//   ### Heading                    a heading inside an item
//   - text                         a bullet (indented lines continue it)
//   | a | b | c |                  a table row (up to 6 columns); a row followed by |---| is the header
//   ![caption](file.png)           an image of the version's folder (PNG or JPEG), with its caption
//   > text                         a note
//   text                           a paragraph (lines join until a blank line)
// Before/after numbers: a table with "Antes" and "Agora" columns; ui_release_notes.c shows the gain (x times).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define RN_MAX_COLS 6

typedef enum RnKind { RN_KIND_NONE = 0, RN_KIND_NEW, RN_KIND_IMPROVED, RN_KIND_PERF, RN_KIND_FIX, RN_KIND_COUNT } RnKind;

typedef enum RnBlockType {
    RN_PARA = 0,
    RN_HEADING,
    RN_BULLET,
    RN_ROW,      // cells
    RN_ROW_HEAD, // the header row of a table
    RN_IMAGE,    // text: the caption; image: the file (relative to the version's folder)
    RN_NOTE,
} RnBlockType;

typedef struct RnBlock {
    int type;
    char* text;
    char* image;
    char* cells[RN_MAX_COLS];
    int cols;
} RnBlock;

typedef struct RnSection {
    char* id;
    char* title;
    int kind; // RnKind
    int first_block, block_count;
} RnSection;

typedef struct RnDoc {
    char* title;   // "Tlender 0.08"
    char* date;
    char* summary;
    RnSection* sections;
    int section_count;
    RnBlock* blocks; // blocks before the first section are the introduction (section -1)
    int block_count, block_cap;
    int intro_count;
    char error[160];
} RnDoc;

bool rn_parse(RnDoc* d, const char* text);
void rn_free(RnDoc* d);
RnKind rn_kind_parse(const char* s);
const char* rn_kind_label(RnKind k); // msgid (TR at the call)

// A table cell "12,3 s" / "0.6 ms" / "85 FPS" / "4.2 GB": its number (',' or '.') and unit. False when it is no number.
bool rn_cell_number(const char* cell, double* value, char* unit, size_t unit_cap);
// The gain of a before/after pair: > 1 when "after" is better (times faster, fewer ms/s/MB; more FPS/qps). 0 when the
// cells cannot be compared (no numbers or different units).
double rn_gain(const char* before, const char* after);

// The versions that have notes: folder names under dir, newest first (tl_version_compare). Returns the count.
int rn_list_versions(const char* dir, char (*out)[48], int max);
// The notes folder: <exe folder>/data/release_notes, or TLENDER_DATA_DIR/release_notes (the tests, a build tree).
bool rn_notes_dir(char* out, size_t cap);
// The file of a version in a language ("pt", "en", "es"), falling back to Portuguese. malloc'd text, NULL if none.
char* rn_read(const char* dir, const char* version, const char* lang, char* path_out, size_t path_cap);
