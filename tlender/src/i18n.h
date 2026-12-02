// Interface languages (Edit > Preferences > Interface > Language), switched while the program runs.
// The texts in the code are the Portuguese ones (the msgid, like Blender's English): TR() looks them up in the table
// of i18n_table.c and returns the current language's text, or the msgid itself when there is no translation.
// Translate where the text is shown, not where it is stored: undo names, node and keymap labels keep the msgid, so a
// language change reaches them on the next frame.
#pragma once
#include <stdbool.h>

typedef enum Language { LANG_PT_BR = 0, LANG_EN, LANG_ES, LANG_COUNT } Language;

typedef struct I18nEntry {
    const char* msgid;                 // Portuguese, exactly as written in the code
    const char* text[LANG_COUNT - 1]; // LANG_EN, LANG_ES ... (NULL or "": not translated)
} I18nEntry;

void i18n_set_language(int lang);
int i18n_language(void);
const char* i18n_language_name(int lang);        // in the language itself: "Português (Brasil)", "English"...
const char* i18n_language_code(int lang);        // as saved in userpref.ini: "pt_BR", "en_US", "es"
int i18n_language_from_code(const char* code);   // -1 when unknown

// Text of msgid in the current language. A label with an ImGui ID suffix ("Exposição##window") keeps the suffix.
// Thread-safe, except for labels with "##" (UI thread: their results are cached until the language changes).
const char* tr(const char* msgid);
// ImGui label whose ID doesn't depend on the language ("Exposure###Exposição"): windows, tabs, popups. UI thread.
const char* tr_id(const char* msgid);

// The glossary of the interface profile (plan item MI3): the names another program gives to things, over the
// translation ("Aplicar transformação" -> "Freeze Transformations" in the Maya profile). A term says its text per
// language; NULL leaves that language to the translation table. The array is kept, not copied (it must live while it
// is set); NULL or 0 removes the glossary, and then tr() costs what it did before (one test of a counter).
typedef struct I18nTerm {
    const char* msgid;
    const char* text[LANG_COUNT];
} I18nTerm;
#define I18N_TERMS_MAX 1024
void i18n_set_glossary(const I18nTerm* terms, int count); // UI thread
int i18n_glossary_count(void);
// The text without the glossary: the translation table's (the hint "Tlender: Aplicar transformação").
const char* tr_plain(const char* msgid);
// For a text tr() gave: the Tlender name of it when the glossary renamed it, NULL otherwise. For hovers, not per frame.
const char* tr_origin(const char* shown);

#define TR(s) tr(s)
#define TR_ID(s) tr_id(s)
#define N_(s) (s) // marks a msgid that is translated later, where it is shown (tables, undo names)

// The translation table, for the tests.
const I18nEntry* i18n_table(int* count);
bool i18n_has(const char* msgid);
// The table's text of msgid in a language (the msgid itself for Portuguese), NULL when it has none. No glossary.
const char* i18n_text(const char* msgid, int lang);
// The msgid whose current-language text is `text` (the text itself when none): favorites keep msgids, so they survive
// a language change. A linear search: for clicks, not for every frame.
const char* i18n_msgid(const char* text);
