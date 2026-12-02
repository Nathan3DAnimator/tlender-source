// The texts of the Text Editor (plan item M1c): scripts open in the program, each a file on disk (or not saved yet).
// They belong to the program, not to the scene: nothing of them goes in the .tlend. Pure (no ImGui); the operators
// text.new, text.open, text.save and text.run work on the active one.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define TEXT_DOC_MAX 32

typedef struct TextDoc {
    bool used;
    char name[96];    // the file's name, or "Texto", "Texto.001"
    char path[1024];  // "" until saved
    char* buf;        // the text, UTF-8, zero-terminated, line breaks as '\n'
    size_t len, cap;  // cap counts the terminator's room
    bool dirty;       // changed since it was opened or saved
    unsigned revision; // bumped on every change (the editor's caches)
} TextDoc;

int text_doc_count(void);          // how many are open
TextDoc* text_doc_at(int slot);    // NULL when the slot is free (slots: 0 .. TEXT_DOC_MAX - 1)
int text_doc_active(void);         // slot, -1 when none
void text_doc_set_active(int slot);

int text_doc_new(const char* name);                          // slot, -1 when full
int text_doc_open(const char* path, char* err, size_t cap);  // the slot of the file (opened once), -1 and why
// Saves to path (NULL or "": the doc's own; false when it has none). Line breaks go out as '\n'.
bool text_doc_save(int slot, const char* path, char* err, size_t cap);
void text_doc_close(int slot);
void text_doc_close_all(void);

bool text_doc_set(int slot, const char* text);               // replaces the text (marks it changed)
bool text_doc_reserve(TextDoc* d, size_t cap);               // room for cap bytes (the editor's field grows it)
void text_doc_touched(TextDoc* d, size_t len);               // the buffer was edited in place: its new length
int text_doc_line_count(const TextDoc* d);
// The line (0-based) and column in bytes of a byte offset.
void text_doc_line_col(const TextDoc* d, size_t offset, int* line, int* col);

void text_doc_register_ops(void); // op_registry.c calls it
