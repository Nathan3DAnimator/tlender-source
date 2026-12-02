// Syntax colors of Python (py_syntax.h).
#include "py_syntax.h"

#include <string.h>

static bool is_alpha(unsigned char c) { return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80; }
static bool is_digit(unsigned char c) { return c >= '0' && c <= '9'; }
static bool is_word(unsigned char c) { return is_alpha(c) || is_digit(c); }

static bool in_list(const char* const* list, const char* w, int n) {
    for (int i = 0; list[i]; i++)
        if ((int)strlen(list[i]) == n && memcmp(list[i], w, (size_t)n) == 0) return true;
    return false;
}

static const char* const k_keywords[] = {
    "and", "as", "assert", "async", "await", "break", "class", "continue", "def", "del", "elif", "else", "except",
    "finally", "for", "from", "global", "if", "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise",
    "return", "try", "while", "with", "yield", "match", "case", NULL,
};
static const char* const k_builtins[] = {
    "True", "False", "None", "print", "len", "range", "int", "float", "str", "bool", "list", "dict", "tuple", "set",
    "abs", "min", "max", "sum", "round", "sorted", "reversed", "enumerate", "zip", "map", "filter", "any", "all", "open",
    "isinstance", "getattr", "setattr", "hasattr", "type", "repr", "dir", "help", "input", "super", "self", "Exception",
    NULL,
};

static int add(PySpan* out, int cap, int n, int start, int len, int kind) {
    if (len <= 0) return n;
    if (n > 0 && out[n - 1].kind == kind && out[n - 1].start + out[n - 1].len == start) { // joins equal neighbours
        out[n - 1].len += len;
        return n;
    }
    if (n < cap) {
        out[n].start = start;
        out[n].len = len;
        out[n].kind = kind;
        return n + 1;
    }
    out[cap - 1].len = start + len - out[cap - 1].start; // no room: the last span takes the rest
    return n;
}

// The end of a triple-quoted string from i, or -1 when the line ends inside it.
static int triple_end(const char* s, int len, int i, char q) {
    for (; i + 2 < len; i++) {
        if (s[i] == '\\') {
            i++;
            continue;
        }
        if (s[i] == q && s[i + 1] == q && s[i + 2] == q) return i + 3;
    }
    return -1;
}

int py_syntax_line(const char* s, int len, int* state, PySpan* out, int cap) {
    int n = 0, i = 0;
    bool def_next = false; // the next word is the name of a def / class
    if (cap <= 0) return 0;
    if (*state != PYS_STATE_NONE) {
        char q = *state == PYS_IN_TRIPLE_SINGLE ? '\'' : '"';
        int e = triple_end(s, len, 0, q);
        if (e < 0) return add(out, cap, n, 0, len, PYS_STRING) ? 1 : 0;
        n = add(out, cap, n, 0, e, PYS_STRING);
        *state = PYS_STATE_NONE;
        i = e;
    }
    while (i < len) {
        unsigned char c = (unsigned char)s[i];
        if (c == '#') {
            n = add(out, cap, n, i, len - i, PYS_COMMENT);
            break;
        }
        // strings, with their prefixes (r, b, f, u and pairs)
        int p = i;
        while (p < len && p - i < 2 && strchr("rRbBfFuU", s[p]) && s[p]) p++;
        if (p < len && (s[p] == '"' || s[p] == '\'') && (p == i || !(i > 0 && is_word((unsigned char)s[i - 1])))) {
            char q = s[p];
            if (p + 2 < len && s[p + 1] == q && s[p + 2] == q) {
                int e = triple_end(s, len, p + 3, q);
                if (e < 0) {
                    n = add(out, cap, n, i, len - i, PYS_STRING);
                    *state = q == '\'' ? PYS_IN_TRIPLE_SINGLE : PYS_IN_TRIPLE_DOUBLE;
                    return n;
                }
                n = add(out, cap, n, i, e - i, PYS_STRING);
                i = e;
                continue;
            }
            int e = p + 1;
            while (e < len && s[e] != q) e += s[e] == '\\' && e + 1 < len ? 2 : 1;
            if (e < len) e++; // the closing quote (an open string ends with the line)
            if (e > len) e = len;
            n = add(out, cap, n, i, e - i, PYS_STRING);
            i = e;
            continue;
        }
        if (is_digit(c) || (c == '.' && i + 1 < len && is_digit((unsigned char)s[i + 1]))) {
            int e = i + 1;
            while (e < len && (is_word((unsigned char)s[e]) || s[e] == '.' ||
                               ((s[e] == '+' || s[e] == '-') && (s[e - 1] == 'e' || s[e - 1] == 'E'))))
                e++;
            n = add(out, cap, n, i, e - i, PYS_NUMBER);
            i = e;
            continue;
        }
        if (is_alpha(c)) {
            int e = i + 1;
            while (e < len && is_word((unsigned char)s[e])) e++;
            int kind = PYS_PLAIN;
            bool after_dot = i > 0 && s[i - 1] == '.';
            if (def_next) kind = PYS_DEFNAME;
            else if (!after_dot && in_list(k_keywords, s + i, e - i)) kind = PYS_KEYWORD;
            else if (!after_dot && in_list(k_builtins, s + i, e - i)) kind = PYS_BUILTIN;
            def_next = kind == PYS_KEYWORD && ((e - i == 3 && !memcmp(s + i, "def", 3)) || (e - i == 5 && !memcmp(s + i, "class", 5)));
            n = add(out, cap, n, i, e - i, kind);
            i = e;
            continue;
        }
        if (c == '@') { // a decorator: the first thing in the line
            int b = 0;
            while (b < i && (s[b] == ' ' || s[b] == '\t')) b++;
            if (b == i) {
                int e = i + 1;
                while (e < len && (is_word((unsigned char)s[e]) || s[e] == '.')) e++;
                n = add(out, cap, n, i, e - i, PYS_DECORATOR);
                i = e;
                continue;
            }
        }
        n = add(out, cap, n, i, 1, PYS_PLAIN);
        i++;
    }
    return n;
}

int py_word_start(const char* text, int at) {
    int i = at;
    while (i > 0 && (is_word((unsigned char)text[i - 1]) || text[i - 1] == '.')) i--;
    return i;
}
