// Icon packs of the interface profiles (plan item MI7): a pack is a folder data/interface_profiles/<code>/icones/ with
// one SVG per icon, <ICON NAME>.svg (the names of icons_raster.h: TOOL_MOVE.svg, PRIM_CUBE.svg...), embedded in the
// program. A profile picks a pack in its "icones" layer:
//   "icones": { "pacote": "maya", "mapa": { "MT_SMOOTH": "SC_SMOOTH" } }
// "mapa" points an icon at another drawing of the pack (one drawing for two icons). An icon the pack has no drawing for
// keeps the program's own (icons_raster.c). A drawing named in lower case ("poly_combine.svg") is one only the profile
// uses (the Shelf's buttons, the hotbox, the Hypershade tab): an extra icon, drawn by the id icons_extra() gives.
// Pure C, no ImGui: the tests read and rasterize every pack.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "icons_raster.h"
#include "io_json.h"
#include "svg_raster.h"

typedef struct IconPackFile {
    const char* name; // the file's name without ".svg"
    const char* text;
    size_t len;
} IconPackFile;

int icon_pack_count(void);
const char* icon_pack_code(int pack); // "maya"
int icon_pack_find(const char* code); // -1
// The files of a pack (count in *n).
const IconPackFile* icon_pack_files(int pack, int* n);
int icon_pack_file_find(int pack, const char* name); // -1
IconId icon_id_from_name(const char* name);         // ICON_NONE when unknown

// Checks an "icones" layer (ui_profile_parse): the pack exists, "mapa" names icons and files that exist.
// False with the reason in err.
bool icon_pack_layer_check(const JsonValue* layer, char* err, size_t cap);

bool icon_pack_name_is_extra(const char* name); // lower case: a drawing of the profile only

// The drawings of a pack for every icon, parsed (what the atlas rasterizes).
#define ICON_PACK_EXTRA_MAX 96
typedef struct IconPackSet {
    int pack;                 // -1: none (every icon is the program's)
    SvgImage img[ICON_COUNT]; // count 0: the program's own icon
    SvgImage extra[ICON_PACK_EXTRA_MAX]; // the pack's own drawings (lower-case names), in the files' order
    const char* extra_name[ICON_PACK_EXTRA_MAX];
    int extra_count;
    int from_pack;            // icons with a drawing of the pack
    int errors;               // files that did not read (their icons stay the program's)
    char first_error[200];
} IconPackSet;
// Loads the pack a layer names (NULL or no "pacote": none). Free with icon_pack_set_free.
void icon_pack_set_load(IconPackSet* set, const JsonValue* layer);
void icon_pack_set_free(IconPackSet* set);
int icon_pack_set_extra(const IconPackSet* set, const char* name); // index in extra[], -1
