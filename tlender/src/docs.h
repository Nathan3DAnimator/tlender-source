// In-app manual: the text of docs/manual_<lang>.md (embedded in the executable) parsed into chapters, topics and
// blocks, with search. No ImGui here (ui_docs.c draws it), so the tests check every language's manual.
//
// Markup, one element per line:
//   # Chapter {#id}          a chapter (its paragraphs before the first topic are its introduction)
//   ## Topic {#id}           a topic (a page)
//   ### Heading              a heading inside the page
//   @tags words              extra search words for the topic (not shown)
//   @see id id ...           "see also" links (topic or chapter ids)
//   @keymap CONTEXT          the live shortcut table of a keymap context (WINDOW, VIEW3D...; ALL for every one)
//   - text                   a bullet (indented lines continue it)
//   | keys | text |          a table row; a row followed by |---| is the header
//   > text                   a note
//   ![caption](file.png)     a screenshot (alone on its line): a bare PNG/JPEG name of data/manual/img, taken from
//                            img/<pt|en|es>/ for the manual's language, else from img/
//   text                     a paragraph (lines join until a blank line)
// Inside text, {key:ACTION} becomes the action's current shortcut (keymap ids, e.g. {key:UNDO}).
// Inside text, [label](target) is a link: a topic or chapter id ("#undo"), a web address ("https://..."), or an
// example project of the program ("example:mug", examples.h). Any other target stays plain text.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "keymap.h"

typedef enum DocBlockType {
    DOC_PARA = 0,
    DOC_HEADING,
    DOC_BULLET,
    DOC_ROW,      // text: first column, text2: second
    DOC_ROW_HEAD, // the header row of a table
    DOC_NOTE,
    DOC_SEE,      // text: ids separated by spaces
    DOC_KEYMAP,   // text: context name or "ALL"
    DOC_IMAGE,    // text: the caption, text2: the file's bare name
} DocBlockType;

typedef struct DocBlock {
    int type;
    char* text;
    char* text2;
} DocBlock;

typedef struct DocTopic {
    char* id;
    char* title;
    char* tags;
    int chapter;
    int first_block, block_count;
} DocTopic;

typedef struct DocChapter {
    char* id;
    char* title;
    int first_topic, topic_count;
    int first_block, block_count; // the introduction
} DocChapter;

typedef struct Doc {
    DocChapter* chapters;
    int chapter_count;
    DocTopic* topics;
    int topic_count;
    DocBlock* blocks;
    int block_count, block_cap;
    char error[160]; // first problem found by the parser (a topic outside a chapter, a missing id...)
} Doc;

bool docs_parse(Doc* d, const char* text);
void docs_free(Doc* d);

// The manual of a language (LANG_*), parsed on first use. Never NULL (empty when the text is missing).
const Doc* docs_get(int lang);
const char* docs_source(int lang);

int docs_find_topic(const Doc* d, const char* id);
int docs_find_chapter(const Doc* d, const char* id);

// Lower-case ASCII with the accents dropped (pt/es letters), for search.
void docs_fold(const char* s, char* out, size_t cap);
// Every word of the query is in the text (folded).
bool docs_match(const char* text, const char* query);
// Some word of the query (2 letters or more) is in the text: the page highlights these blocks.
bool docs_match_any(const char* text, const char* query);

typedef struct DocHit {
    int topic;
    int score;
    int block; // first matching block (-1: the title or tags matched)
} DocHit;
// Topics with every word of the query (title, tags, text, the shortcuts the text names), best first. Returns the count.
int docs_search(const Doc* d, const Keymap* km, const char* query, DocHit* out, int max);

// The text with {key:ACTION} replaced by the action's shortcut in km (NULL: the default keymap).
void docs_expand(const char* text, const Keymap* km, char* out, size_t cap);
typedef enum DocLinkKind { DOC_LINK_NONE = 0, DOC_LINK_PAGE, DOC_LINK_WEB, DOC_LINK_EXAMPLE } DocLinkKind;

#define DOC_TARGET_LEN 256
// A run of a block's text: plain (kind DOC_LINK_NONE) or a link's label.
typedef struct DocSpan {
    const char* text; // into the string given to docs_next_span
    int len;
    int kind;                    // DocLinkKind
    bool bold;                   // a "**bold**" run (the marks are not in text)
    char target[DOC_TARGET_LEN]; // PAGE: the id (no '#'); WEB: the address; EXAMPLE: the example's id
} DocSpan;
// The next run from *cursor (advanced); false at the end of the text.
bool docs_next_span(const char** cursor, DocSpan* out);
// True when the text has a link or a bold run (what needs the span-by-span layout).
bool docs_has_links(const char* text);
// The text with the link markup removed (the labels stay). out may not be text.
void docs_plain(const char* text, char* out, size_t cap);

// The manual's data folder: TLENDER_DATA_DIR/manual, else <exe folder>/data/manual.
bool docs_data_dir(char* out, size_t cap);
// The file of a screenshot for a language: <dir>/img/<lang>/<file>, else <dir>/img/<file>. False when neither exists.
bool docs_image_path(const char* dir, int lang, const char* file, char* out, size_t cap);

// The keymap action of an id ("UNDO"), -1 if none.
int docs_action_from_id(const char* id);
// The keymap context of a name ("VIEW3D"), -1 if none; "ALL" gives KMC_COUNT.
int docs_context_from_name(const char* name);

// What the mode object is, for the F1 page of the 3D view.
typedef enum DocsObject { DOCS_OB_OTHER, DOCS_OB_ARMATURE, DOCS_OB_CURVE, DOCS_OB_COUNT } DocsObject;
// The topic F1 opens over an editor (EditorType) in a mode (ObjectMode) with the mode object of a kind (DocsObject).
const char* docs_topic_for_editor(int editor, int mode, int object);
