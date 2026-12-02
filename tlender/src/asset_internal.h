// Shared by the asset files (asset.c, asset_query.c, asset_types.c, asset_builtin.c); not for other modules.
#pragma once
#include "asset.h"

// A pack record that is not an asset: the metadata of a loose file (tags, author, description, thumbnail), with the
// loose file's id; its `source` is the file's relative path.
#define PACK_FLAG_SIDECAR 1u

// Fields of an entry's haystack (folded, separated by '\x01'), in this order.
typedef enum HayField { HAY_NAME = 0, HAY_TAGS, HAY_PATH, HAY_TYPE, HAY_AUTHOR, HAY_DESC, HAY_LIB, HAY_EXT, HAY_COUNT } HayField;
// The start and length of one field of a haystack.
const char* asset_hay_field(const char* hay, int field, size_t* len);
// Entry indices sorted by a key (ascending), made when first asked after the index changed.
const int* asset_db_sorted(AssetDB* db, int sort);
// The pack and asset index of an entry's record (a packed asset, or a loose file's sidecar), NULL/-1.
AssetPack* asset_entry_record(AssetDB* db, const AssetEntry* e, int* index);
// The built-in library's pack (asset_builtin.c), made in memory.
AssetPack* asset_builtin_pack_in(const char* tmp_dir); // tmp_dir: where the .tlend files are written while it is made
// Folds text for the search (lower case, accents dropped) and appends it to out (NUL terminated).
void asset_fold_append(const char* s, char** out, uint32_t* len, uint32_t* cap);
// Parses a size like "2MB", "500 KB", "1.5gb" (bytes when no unit). False when it isn't a number.
bool asset_parse_number(const char* s, double* out);
// The file extension of a path (lower case, no dot) into out.
void asset_path_ext(const char* path, char* out, size_t cap);
