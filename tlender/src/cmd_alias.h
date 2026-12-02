// The command search by other programs' names (plan item MI4): F3 finds "Aplicar transformação" when the user types
// "Freeze" (Maya), "Reset XForm" (3ds Max) or "Apply Transformation" (the English of the interface), whatever the
// interface profile and language in use. Pure data: the aliases are the "termos" of every interface profile that
// comes with the program (ui_profile.h), the English text of the translation table and a short list of extra
// synonyms. Also the searches that found nothing, kept in a file to become aliases later.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct CmdAlias {
    const char* msgid;  // the Tlender text it names
    const char* alias;  // the other name
    const char* source; // "Maya", "Cinema 4D", "3ds Max", "English", "" (a synonym)
} CmdAlias;

// Every alias that comes from the profiles and the synonyms (built once; not the English texts, looked up on demand).
int cmd_aliases(const CmdAlias** out);

// Text folded for searching: lower case, Latin accents removed, an ImGui "##" suffix cut.
void cmd_fold(const char* text, char* out, size_t cap);
// Every word of the query is in the text (both folded), in any order.
bool cmd_words_match(const char* text, const char* query);

// An alias of msgid that the query matches: its name in `alias` and where it comes from in `source` ("" for a
// synonym). False when none does. The current interface text is not an alias (the search already looks at it).
bool cmd_alias_find(const char* msgid, const char* query, const char** alias, const char** source);

// A search that found nothing goes to the end of the list in `path` (one per line, folded, once each, the last
// CMD_MISS_MAX kept). False when the term is too short (under 3 letters) or the file can't be written.
#define CMD_MISS_MAX 200
bool cmd_miss_record(const char* path, const char* term);
// <settings>/busca_sem_resultado.txt
bool cmd_miss_path(char* out, size_t cap);
