// USD text layers (.usda): the parser (Sdf's text file format: layer and prim metadata, prims, variant sets,
// attributes with defaults, time samples and connections, relationships, list ops, dictionaries) and the writer.
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "io_usd_internal.h"

// --- Numbers -------------------------------------------------------------------------------------------------------

static const double P10[23] = { 1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
                                1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };

// Decimal digits with the exact fast path (mantissa < 2^53, power of ten <= 22: one correctly rounded operation),
// strtod otherwise. *after is where the number ends (== s when there is none).
double usd_parse_double(const char* s, const char* end, const char** after) {
    const char* c = s;
    bool neg = false;
    if (c < end && (*c == '-' || *c == '+')) neg = *c++ == '-';
    if (c + 2 < end + 0 && (c[0] == 'i' || c[0] == 'I') && (c[1] == 'n' || c[1] == 'N') && (c[2] == 'f' || c[2] == 'F')) {
        c += 3;
        if (c + 5 <= end && strncmp(c, "inity", 5) == 0) c += 5;
        *after = c;
        return neg ? -INFINITY : INFINITY;
    }
    if (c + 2 < end + 0 && (c[0] == 'n' || c[0] == 'N') && (c[1] == 'a' || c[1] == 'A') && (c[2] == 'n' || c[2] == 'N')) {
        *after = c + 3;
        return NAN;
    }
    uint64_t mant = 0;
    int digits = 0, exp10 = 0;
    bool any = false, truncated = false;
    while (c < end && *c >= '0' && *c <= '9') {
        any = true;
        if (digits < 19) {
            mant = mant * 10 + (uint64_t)(*c - '0');
            if (mant) digits++;
        } else {
            exp10++;
            truncated = true;
        }
        c++;
    }
    if (c < end && *c == '.') {
        c++;
        while (c < end && *c >= '0' && *c <= '9') {
            any = true;
            if (digits < 19) {
                mant = mant * 10 + (uint64_t)(*c - '0');
                if (mant) digits++;
                exp10--;
            } else truncated = true;
            c++;
        }
    }
    if (!any) {
        *after = s;
        return 0.0;
    }
    if (c < end && (*c == 'e' || *c == 'E')) {
        const char* e = c + 1;
        bool eneg = false;
        if (e < end && (*e == '-' || *e == '+')) eneg = *e++ == '-';
        if (e < end && *e >= '0' && *e <= '9') {
            int x = 0;
            while (e < end && *e >= '0' && *e <= '9') {
                if (x < 100000) x = x * 10 + (*e - '0');
                e++;
            }
            exp10 += eneg ? -x : x;
            c = e;
        }
    }
    *after = c;
    double v;
    if (!truncated && mant < (1ull << 53) && exp10 >= -22 && exp10 <= 22)
        v = exp10 < 0 ? (double)mant / P10[-exp10] : (double)mant * P10[exp10];
    else {
        char buf[128];
        size_t n = (size_t)(c - s) < sizeof buf - 1 ? (size_t)(c - s) : sizeof buf - 1;
        memcpy(buf, s, n);
        buf[n] = '\0';
        return strtod(buf, NULL);
    }
    return neg ? -v : v;
}

// --- Lexer ---------------------------------------------------------------------------------------------------------

typedef struct Lx {
    const char* p;
    const char* end;
    const char* start;
    UsdStage* st;
    UsdArena* a;
    UsdLayer* layer;
    bool fail;
} Lx;

static int lx_line(const Lx* lx) {
    int n = 1;
    for (const char* c = lx->start; c < lx->p && c < lx->end; c++) n += *c == '\n';
    return n;
}

static void lx_error(Lx* lx, const char* what) {
    if (lx->fail) return;
    lx->fail = true;
    snprintf(lx->st->err, sizeof lx->st->err, "usda line %d: %s", lx_line(lx), what);
}

static void ws(Lx* lx) {
    const char* p = lx->p;
    const char* e = lx->end;
    for (;;) {
        while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
        if (p < e && *p == '#') {
            while (p < e && *p != '\n') p++;
            continue;
        }
        if (p + 1 < e && p[0] == '/' && p[1] == '/') {
            while (p < e && *p != '\n') p++;
            continue;
        }
        if (p + 1 < e && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < e && !(p[0] == '*' && p[1] == '/')) p++;
            p = p + 2 <= e ? p + 2 : e;
            continue;
        }
        break;
    }
    lx->p = p;
}

static bool at(Lx* lx, char c) {
    ws(lx);
    return lx->p < lx->end && *lx->p == c;
}

static bool accept(Lx* lx, char c) {
    if (!at(lx, c)) return false;
    lx->p++;
    return true;
}

static bool expect(Lx* lx, char c) {
    if (accept(lx, c)) return true;
    char msg[64];
    snprintf(msg, sizeof msg, "expected '%c'", c);
    lx_error(lx, msg);
    return false;
}

static bool ident_char(char c, bool first) {
    unsigned char u = (unsigned char)c;
    return isalpha(u) || c == '_' || u >= 0x80 || (!first && (isdigit(u) || c == ':'));
}

// An identifier (namespaced with ':'), into buf. Empty when there is none.
static size_t ident(Lx* lx, char* buf, size_t cap) {
    ws(lx);
    const char* p = lx->p;
    size_t n = 0;
    if (p < lx->end && ident_char(*p, true)) {
        while (p < lx->end && ident_char(*p, n == 0)) {
            if (n + 1 < cap) buf[n] = *p;
            n++;
            p++;
        }
    }
    buf[n < cap ? n : cap - 1] = '\0';
    lx->p = p;
    return n;
}

static bool keyword(Lx* lx, const char* kw) {
    ws(lx);
    size_t n = strlen(kw);
    if ((size_t)(lx->end - lx->p) < n || strncmp(lx->p, kw, n) != 0) return false;
    if (lx->p + n < lx->end && ident_char(lx->p[n], false)) return false;
    lx->p += n;
    return true;
}

static bool peek_keyword(Lx* lx, const char* kw) {
    const char* save = lx->p;
    bool k = keyword(lx, kw);
    lx->p = save;
    return k;
}

// A quoted string ('...', "...", '''...''', """...""") with its escapes, in the arena; NULL when there is none.
static const char* string_lit(Lx* lx) {
    ws(lx);
    const char* p = lx->p;
    if (p >= lx->end || (*p != '"' && *p != '\'')) return NULL;
    char q = *p;
    bool triple = p + 2 < lx->end && p[1] == q && p[2] == q;
    p += triple ? 3 : 1;
    const char* s = p;
    // Length first (upper bound), then the unescaped copy
    const char* e = p;
    while (e < lx->end) {
        if (*e == '\\' && e + 1 < lx->end) {
            e += 2;
            continue;
        }
        if (*e == q && (!triple || (e + 2 < lx->end && e[1] == q && e[2] == q))) break;
        if (!triple && *e == '\n') break;
        e++;
    }
    if (e >= lx->end || *e != q) {
        lx_error(lx, "unterminated string");
        return NULL;
    }
    char* out = ua_alloc_raw(lx->a, (size_t)(e - s) + 1);
    size_t n = 0;
    for (const char* c = s; c < e; c++) {
        if (*c == '\\' && c + 1 < e) {
            c++;
            switch (*c) {
            case 'n': out[n++] = '\n'; break;
            case 't': out[n++] = '\t'; break;
            case 'r': out[n++] = '\r'; break;
            case '0': out[n++] = '\0'; break;
            default: out[n++] = *c; break;
            }
        } else out[n++] = *c;
    }
    out[n] = '\0';
    lx->p = e + (triple ? 3 : 1);
    return out;
}

static const char* asset_lit(Lx* lx) {
    ws(lx);
    const char* p = lx->p;
    if (p >= lx->end || *p != '@') return NULL;
    bool triple = p + 2 < lx->end && p[1] == '@' && p[2] == '@';
    p += triple ? 3 : 1;
    const char* s = p;
    while (p < lx->end && !(triple ? (p + 2 < lx->end && p[0] == '@' && p[1] == '@' && p[2] == '@') : *p == '@')) p++;
    if (p >= lx->end) {
        lx_error(lx, "unterminated asset path");
        return NULL;
    }
    const char* r = ua_strndup(lx->a, s, (size_t)(p - s));
    lx->p = p + (triple ? 3 : 1);
    return r;
}

static const char* path_lit(Lx* lx) {
    ws(lx);
    if (lx->p >= lx->end || *lx->p != '<') return NULL;
    const char* s = ++lx->p;
    while (lx->p < lx->end && *lx->p != '>') lx->p++;
    const char* r = ua_strndup(lx->a, s, (size_t)(lx->p - s));
    if (lx->p < lx->end) lx->p++;
    return r;
}

static double number(Lx* lx) {
    ws(lx);
    const char* after;
    double v = usd_parse_double(lx->p, lx->end, &after);
    if (after == lx->p) {
        // true/false appear where USD writes numbers for bools in hand-written files
        if (keyword(lx, "true")) return 1.0;
        if (keyword(lx, "false")) return 0.0;
        lx_error(lx, "expected a number");
        return 0.0;
    }
    lx->p = after;
    return v;
}

// Skips any value: literals, identifiers, and bracketed groups (strings inside them included).
static void skip_value(Lx* lx) {
    ws(lx);
    if (lx->p >= lx->end) return;
    char c = *lx->p;
    if (c == '"' || c == '\'') {
        string_lit(lx);
        return;
    }
    if (c == '@') {
        asset_lit(lx);
        return;
    }
    if (c == '<') {
        path_lit(lx);
        return;
    }
    if (c == '(' || c == '[' || c == '{') {
        int depth = 0;
        while (lx->p < lx->end && !lx->fail) {
            ws(lx);
            if (lx->p >= lx->end) break;
            char d = *lx->p;
            if (d == '"' || d == '\'') {
                string_lit(lx);
                continue;
            }
            if (d == '@') {
                asset_lit(lx);
                continue;
            }
            if (d == '(' || d == '[' || d == '{') depth++;
            else if (d == ')' || d == ']' || d == '}') {
                depth--;
                lx->p++;
                if (depth == 0) return;
                continue;
            }
            lx->p++;
        }
        return;
    }
    const char* after;
    usd_parse_double(lx->p, lx->end, &after);
    if (after != lx->p) {
        lx->p = after;
        return;
    }
    char buf[256];
    if (!ident(lx, buf, sizeof buf)) lx->p++;
}

// --- Typed values --------------------------------------------------------------------------------------------------

typedef struct Buf {
    uint8_t* p;
    size_t n, cap;
} Buf;

static bool buf_need(Buf* b, size_t more) {
    if (b->n + more <= b->cap) return true;
    size_t c = b->cap ? b->cap * 2 : 4096;
    while (c < b->n + more) c *= 2;
    uint8_t* q = realloc(b->p, c);
    if (!q) return false;
    b->p = q;
    b->cap = c;
    return true;
}

static UsdValue parse_dict(Lx* lx);

// One element of `type` appended to b.
static bool parse_elem(Lx* lx, int type, Buf* b) {
    int comps = usd_type_comps(type), sz = usd_type_storage(type);
    if (!buf_need(b, (size_t)comps * (size_t)sz)) return false;
    uint8_t* out = b->p + b->n;
    if (usd_type_is_string(type)) {
        const char* s = type == UT_ASSET ? asset_lit(lx) : type == UT_PATH ? path_lit(lx) : string_lit(lx);
        if (!s) {
            char id[256]; // tokens written bare (hand-written files)
            if (type == UT_TOKEN && ident(lx, id, sizeof id)) s = ua_strdup(lx->a, id);
            else {
                lx_error(lx, "expected a string");
                return false;
            }
        }
        memcpy(out, &s, sizeof s);
        b->n += sizeof s;
        return true;
    }
    if (type == UT_DICT) {
        UsdValue d = parse_dict(lx);
        memcpy(out, d.p, sizeof(UsdDict));
        b->n += sizeof(UsdDict);
        return !lx->fail;
    }
    bool matrix = type == UT_MATRIX2D || type == UT_MATRIX3D || type == UT_MATRIX4D;
    bool tuple = comps > 1;
    if (tuple && !expect(lx, '(')) return false;
    int rows = matrix ? (type == UT_MATRIX2D ? 2 : type == UT_MATRIX3D ? 3 : 4) : 1;
    int k = 0;
    for (int r = 0; r < rows; r++) {
        if (matrix && !expect(lx, '(')) return false;
        int per = comps / rows;
        for (int c = 0; c < per; c++, k++) {
            if (c && !expect(lx, ',')) return false;
            double v = number(lx);
            if (usd_type_is_float(type)) ((float*)out)[k] = (float)v;
            else if (usd_type_is_double(type)) ((double*)out)[k] = v;
            else if (sz == 1) out[k] = type == UT_BOOL ? (uint8_t)(v != 0.0) : (uint8_t)(int)v;
            else if (sz == 8) ((int64_t*)out)[k] = (int64_t)v;
            else ((int32_t*)out)[k] = (int32_t)(int64_t)v;
        }
        if (matrix) {
            if (!expect(lx, ')')) return false;
            if (r + 1 < rows && !expect(lx, ',')) return false;
        }
    }
    if (tuple && !expect(lx, ')')) return false;
    b->n += (size_t)comps * (size_t)sz;
    return !lx->fail;
}

static UsdValue parse_typed(Lx* lx, int type, bool array) {
    UsdValue v = { 0 };
    if (keyword(lx, "None")) {
        v.type = UT_VALUE_BLOCK;
        return v;
    }
    if (type == UT_NONE) { // opaque/group: no value
        skip_value(lx);
        return v;
    }
    Buf b = { 0 };
    uint32_t n = 0;
    if (array) {
        if (!expect(lx, '[')) return v;
        while (!lx->fail && !at(lx, ']')) {
            if (!parse_elem(lx, type, &b)) break;
            n++;
            if (!accept(lx, ',')) break;
        }
        expect(lx, ']');
    } else {
        if (parse_elem(lx, type, &b)) n = 1;
    }
    if (type == UT_DICT && n == 1 && !array) {
        v.type = UT_DICT;
        v.n = 1;
        v.p = ua_alloc_raw(lx->a, sizeof(UsdDict));
        if (v.p) memcpy(v.p, b.p, sizeof(UsdDict));
        free(b.p);
        return v;
    }
    v.type = (uint16_t)type;
    v.array = array;
    v.n = n;
    v.p = ua_alloc_raw(lx->a, b.n ? b.n : 1);
    if (v.p && b.n) memcpy(v.p, b.p, b.n);
    free(b.p);
    return v;
}

// A value whose type is unknown (metadata): numbers become doubles (tuples: vec arrays), strings stay strings.
static UsdValue parse_untyped(Lx* lx) {
    UsdValue v = { 0 };
    ws(lx);
    if (lx->p >= lx->end) return v;
    char c = *lx->p;
    if (c == '"' || c == '\'') return usd_v_str(lx->a, UT_STRING, string_lit(lx));
    if (c == '@') return usd_v_str(lx->a, UT_ASSET, asset_lit(lx));
    if (c == '<') return usd_v_str(lx->a, UT_PATH, path_lit(lx));
    if (c == '{') return parse_dict(lx);
    if (c == '[' || c == '(') {
        skip_value(lx);
        return v;
    }
    if (keyword(lx, "None")) {
        v.type = UT_VALUE_BLOCK;
        return v;
    }
    if (keyword(lx, "true")) return usd_v_bool(lx->a, true);
    if (keyword(lx, "false")) return usd_v_bool(lx->a, false);
    const char* after;
    double d = usd_parse_double(lx->p, lx->end, &after);
    if (after != lx->p) {
        lx->p = after;
        return usd_v_double(lx->a, UT_DOUBLE, &d);
    }
    char id[256];
    if (ident(lx, id, sizeof id)) return usd_v_str(lx->a, UT_TOKEN, id);
    lx->p++;
    return v;
}

// dictionary: { <type> <key> = <value> ... }, keys bare or quoted, nested "dictionary key = {...}".
static UsdValue parse_dict(Lx* lx) {
    UsdValue v = { UT_DICT, false, 1, NULL };
    UsdDict* d = ua_alloc(lx->a, sizeof *d);
    v.p = d;
    if (!expect(lx, '{')) return v;
    int cap = 0;
    while (!lx->fail && !at(lx, '}')) {
        char tname[64];
        if (!ident(lx, tname, sizeof tname)) {
            lx_error(lx, "expected a type in the dictionary");
            break;
        }
        int type;
        bool array;
        if (strcmp(tname, "dictionary") == 0) type = UT_DICT, array = false;
        else if (!usd_type_from_name(tname, &type, &array)) {
            ws(lx);
            if (lx->p + 1 < lx->end && lx->p[0] == '[' && lx->p[1] == ']') lx->p += 2;
            type = UT_NONE;
            array = false;
        } else {
            ws(lx);
            if (lx->p + 1 < lx->end && lx->p[0] == '[' && lx->p[1] == ']') {
                lx->p += 2;
                array = true;
            }
        }
        const char* key = string_lit(lx);
        char kbuf[256];
        if (!key) {
            if (!ident(lx, kbuf, sizeof kbuf)) {
                lx_error(lx, "expected a key in the dictionary");
                break;
            }
            key = ua_strdup(lx->a, kbuf);
        }
        if (!expect(lx, '=')) break;
        UsdValue x = type == UT_DICT ? parse_dict(lx) : type == UT_NONE ? parse_untyped(lx) : parse_typed(lx, type, array);
        if (d->n >= cap) {
            int nc = cap ? cap * 2 : 4;
            const char** k = ua_alloc_raw(lx->a, sizeof(char*) * (size_t)nc);
            UsdValue* vals = ua_alloc_raw(lx->a, sizeof(UsdValue) * (size_t)nc);
            if (!k || !vals) break;
            if (d->n) {
                memcpy(k, d->keys, sizeof(char*) * (size_t)d->n);
                memcpy(vals, d->vals, sizeof(UsdValue) * (size_t)d->n);
            }
            d->keys = k;
            d->vals = vals;
            cap = nc;
        }
        d->keys[d->n] = key;
        d->vals[d->n++] = x;
        accept(lx, ';');
    }
    expect(lx, '}');
    return v;
}

// --- Metadata ------------------------------------------------------------------------------------------------------

// List op keyword before a field: none, explicit... "delete" items are dropped by the caller.
enum { LOP_NONE = 0, LOP_PREPEND, LOP_APPEND, LOP_ADD, LOP_DELETE, LOP_REORDER };

static int listop_kw(Lx* lx) {
    if (keyword(lx, "prepend")) return LOP_PREPEND;
    if (keyword(lx, "append")) return LOP_APPEND;
    if (keyword(lx, "add")) return LOP_ADD;
    if (keyword(lx, "delete")) return LOP_DELETE;
    if (keyword(lx, "reorder")) return LOP_REORDER;
    return LOP_NONE;
}

// A reference or payload: @asset@<prim> (offset = x; scale = y), <prim> alone (internal), or None.
static bool parse_ref(Lx* lx, UsdRef* r) {
    memset(r, 0, sizeof *r);
    r->asset = "";
    r->prim = "";
    r->scale = 1.0;
    r->layer = lx->layer;
    const char* a = asset_lit(lx);
    if (a) r->asset = a;
    const char* p = path_lit(lx);
    if (p) r->prim = p;
    if (!a && !p) return false;
    if (at(lx, '(')) { // layer offset and customData
        lx->p++;
        while (!lx->fail && !at(lx, ')')) {
            char k[64];
            if (!ident(lx, k, sizeof k)) {
                skip_value(lx);
                continue;
            }
            if (!expect(lx, '=')) break;
            if (strcmp(k, "offset") == 0) r->offset = number(lx);
            else if (strcmp(k, "scale") == 0) r->scale = number(lx);
            else skip_value(lx);
            accept(lx, ';');
        }
        expect(lx, ')');
    }
    return true;
}

static void add_refs(Lx* lx, UsdPrim* p, bool payload, int op) {
    if (keyword(lx, "None")) return;
    bool list = accept(lx, '[');
    do {
        if (list && at(lx, ']')) break;
        UsdRef r;
        if (!parse_ref(lx, &r)) {
            lx_error(lx, "expected a reference");
            return;
        }
        if (op != LOP_DELETE) {
            UsdRef* n = ua_alloc_raw(lx->a, sizeof *n * (size_t)(p->nrefs + 1));
            bool* np = ua_alloc_raw(lx->a, sizeof *np * (size_t)(p->nrefs + 1));
            if (!n || !np) return;
            if (p->nrefs) {
                memcpy(n, p->refs, sizeof *n * (size_t)p->nrefs);
                memcpy(np, p->ref_payload, sizeof *np * (size_t)p->nrefs);
            }
            n[p->nrefs] = r;
            np[p->nrefs] = payload;
            p->refs = n;
            p->ref_payload = np;
            p->nrefs++;
        }
    } while (list && accept(lx, ','));
    if (list) expect(lx, ']');
}

// A string, token or path, or a list of them.
static int str_list(Lx* lx, int type, const char*** out) {
    *out = NULL;
    if (keyword(lx, "None")) return 0;
    bool list = accept(lx, '[');
    const char* items[512];
    int n = 0;
    do {
        if (list && at(lx, ']')) break;
        const char* s = type == UT_PATH ? path_lit(lx) : string_lit(lx);
        if (!s) {
            char id[256];
            if (type != UT_PATH && ident(lx, id, sizeof id)) s = ua_strdup(lx->a, id);
            else {
                lx_error(lx, "expected a list item");
                return 0;
            }
        }
        if (n < 512) items[n++] = s;
    } while (list && accept(lx, ','));
    if (list) expect(lx, ']');
    *out = ua_alloc_raw(lx->a, sizeof(char*) * (size_t)(n ? n : 1));
    if (*out) memcpy((void*)*out, items, sizeof(char*) * (size_t)n);
    return n;
}

// ( ... ) after a prim header or the layer header: p = NULL for the layer.
static void parse_meta(Lx* lx, UsdPrim* p, UsdProp* pr) {
    if (!accept(lx, '(')) return;
    while (!lx->fail && !at(lx, ')')) {
        if (accept(lx, ';')) continue;
        const char* doc = string_lit(lx);
        if (doc) { // a bare string: the comment / doc
            if (!p && !pr) lx->layer->doc = doc;
            continue;
        }
        int op = listop_kw(lx);
        char key[128];
        if (!ident(lx, key, sizeof key)) {
            lx_error(lx, "expected metadata");
            return;
        }
        if (!expect(lx, '=')) return;
        UsdLayer* L = lx->layer;
        if (!p && !pr) { // layer metadata
            if (strcmp(key, "defaultPrim") == 0) L->default_prim = string_lit(lx);
            else if (strcmp(key, "upAxis") == 0) L->up_axis = string_lit(lx);
            else if (strcmp(key, "doc") == 0 || strcmp(key, "documentation") == 0) L->doc = string_lit(lx);
            else if (strcmp(key, "metersPerUnit") == 0) L->mpu = number(lx), L->has_mpu = true;
            else if (strcmp(key, "startTimeCode") == 0) L->start = number(lx), L->has_start = true;
            else if (strcmp(key, "endTimeCode") == 0) L->end = number(lx), L->has_end = true;
            else if (strcmp(key, "timeCodesPerSecond") == 0) L->tcps = number(lx), L->has_tcps = true;
            else if (strcmp(key, "framesPerSecond") == 0) L->fps = number(lx), L->has_fps = true;
            else if (strcmp(key, "subLayers") == 0) {
                if (!expect(lx, '[')) return;
                const char* subs[256];
                int n = 0;
                while (!lx->fail && !at(lx, ']')) {
                    const char* s = asset_lit(lx);
                    if (!s) {
                        lx_error(lx, "expected a sublayer");
                        return;
                    }
                    if (at(lx, '(')) skip_value(lx); // layer offset (time): not applied
                    if (n < 256) subs[n++] = s;
                    if (!accept(lx, ',')) break;
                }
                expect(lx, ']');
                L->sublayers = ua_alloc_raw(lx->a, sizeof(char*) * (size_t)(n ? n : 1));
                if (L->sublayers) memcpy((void*)L->sublayers, subs, sizeof(char*) * (size_t)n);
                L->nsub = n;
            } else skip_value(lx);
            continue;
        }
        if (pr) { // property metadata
            if (strcmp(key, "interpolation") == 0) {
                const char* s = string_lit(lx);
                pr->interpolation = s;
            } else if (strcmp(key, "elementSize") == 0) pr->element_size = (int)number(lx);
            else if (strcmp(key, "colorSpace") == 0) pr->color_space = string_lit(lx);
            else skip_value(lx);
            continue;
        }
        if (strcmp(key, "kind") == 0) p->kind = string_lit(lx);
        else if (strcmp(key, "active") == 0) {
            p->active = number(lx) != 0.0;
            p->has_active = true;
        } else if (strcmp(key, "instanceable") == 0) {
            p->instanceable = number(lx) != 0.0;
            p->has_instanceable = true;
        } else if (strcmp(key, "apiSchemas") == 0) {
            const char** items;
            int n = str_list(lx, UT_TOKEN, &items);
            if (op != LOP_DELETE)
                for (int i = 0; i < n; i++) usd_add_api(lx->a, p, items[i]);
        } else if (strcmp(key, "references") == 0) add_refs(lx, p, false, op);
        else if (strcmp(key, "payload") == 0) add_refs(lx, p, true, op);
        else if (strcmp(key, "inherits") == 0 || strcmp(key, "specializes") == 0) {
            const char** items;
            int n = str_list(lx, UT_PATH, &items);
            if (op != LOP_DELETE && n) {
                const char** m = ua_alloc_raw(lx->a, sizeof(char*) * (size_t)(p->ninherits + n));
                if (m) {
                    if (p->ninherits) memcpy(m, p->inherits, sizeof(char*) * (size_t)p->ninherits);
                    memcpy(m + p->ninherits, items, sizeof(char*) * (size_t)n);
                    p->inherits = m;
                    p->ninherits += n;
                }
            }
        } else if (strcmp(key, "variants") == 0) {
            UsdValue d = parse_dict(lx);
            const UsdDict* dd = d.p;
            for (int i = 0; dd && i < dd->n; i++) {
                const char* sel = usd_value_str(&dd->vals[i], 0);
                if (sel) usd_set_vsel(lx->a, p, dd->keys[i], sel);
            }
        } else if (strcmp(key, "variantSets") == 0) {
            const char** items;
            str_list(lx, UT_STRING, &items);
        } else if (strcmp(key, "customData") == 0 || strcmp(key, "assetInfo") == 0) {
            usd_add_meta(lx->a, p, key, parse_dict(lx));
        } else usd_add_meta(lx->a, p, key, parse_untyped(lx));
    }
    expect(lx, ')');
}

// --- Prims ---------------------------------------------------------------------------------------------------------

static void parse_body(Lx* lx, UsdPrim* p);

static void parse_prim(Lx* lx, UsdPrim* parent, int spec) {
    char type[128] = "";
    if (!at(lx, '"') && !at(lx, '\'')) ident(lx, type, sizeof type);
    const char* name = string_lit(lx);
    if (!name) {
        lx_error(lx, "expected the prim's name");
        return;
    }
    UsdPrim* p = usd_child(parent, name);
    if (!p) { // the same prim twice in a layer merges (overs after defs)
        p = usd_new_prim(lx->a, parent, name, type, spec);
        if (!p) {
            lx_error(lx, "out of memory");
            return;
        }
    } else {
        if (type[0]) p->type_name = ua_strdup(lx->a, type);
        if (spec != USD_SPEC_OVER) p->spec = (uint8_t)spec;
        p->defined |= spec == USD_SPEC_DEF;
    }
    p->layer = lx->layer;
    parse_meta(lx, p, NULL);
    if (!expect(lx, '{')) return;
    parse_body(lx, p);
    expect(lx, '}');
}

static void parse_variant_set(Lx* lx, UsdPrim* p) {
    const char* name = string_lit(lx);
    if (!name || !expect(lx, '=') || !expect(lx, '{')) {
        lx_error(lx, "bad variantSet");
        return;
    }
    UsdVariantSet* vs = usd_vset(lx->a, p, name, true);
    while (!lx->fail && !at(lx, '}')) {
        const char* vname = string_lit(lx);
        if (!vname) {
            lx_error(lx, "expected a variant name");
            return;
        }
        UsdPrim* v = vs ? usd_variant(lx->a, vs, vname, true) : NULL;
        if (!v) {
            lx_error(lx, "out of memory");
            return;
        }
        v->layer = lx->layer;
        parse_meta(lx, v, NULL);
        if (!expect(lx, '{')) return;
        parse_body(lx, v);
        expect(lx, '}');
    }
    expect(lx, '}');
}

static void parse_samples(Lx* lx, UsdProp* pr, int type, bool array) {
    if (!expect(lx, '{')) return;
    while (!lx->fail && !at(lx, '}')) {
        double t = number(lx);
        if (!expect(lx, ':')) return;
        UsdValue v = parse_typed(lx, type, array);
        usd_add_sample(lx->a, pr, t, v);
        if (!accept(lx, ',')) break;
    }
    expect(lx, '}');
}

static void parse_targets(Lx* lx, UsdProp* pr, int op) {
    if (keyword(lx, "None")) {
        if (op == LOP_NONE) pr->has_targets = true; // explicitly empty
        return;
    }
    const char** items;
    int n = str_list(lx, UT_PATH, &items);
    if (op == LOP_DELETE || op == LOP_REORDER) return;
    if (op == LOP_NONE) pr->ntargets = 0;
    for (int i = 0; i < n; i++) usd_add_target(lx->a, pr, items[i]);
    pr->has_targets = true;
}

static void parse_property(Lx* lx, UsdPrim* p, int op) {
    bool custom = false, uniform = false;
    for (;;) {
        if (keyword(lx, "custom")) custom = true;
        else if (keyword(lx, "uniform")) uniform = true;
        else if (keyword(lx, "varying") || keyword(lx, "config")) {
        } else break;
    }
    char tname[128], name[512];
    if (!ident(lx, tname, sizeof tname)) {
        lx_error(lx, "expected a property");
        return;
    }
    bool rel = strcmp(tname, "rel") == 0;
    int type = UT_NONE;
    bool array = false;
    if (!rel) {
        ws(lx);
        bool brackets = lx->p + 1 < lx->end && lx->p[0] == '[' && lx->p[1] == ']';
        if (brackets) lx->p += 2;
        if (!usd_type_from_name(tname, &type, &array)) type = UT_NONE; // unknown types: values skipped
        if (brackets) {
            array = true;
            size_t n = strlen(tname);
            if (n + 2 < sizeof tname) memcpy(tname + n, "[]", 3);
        }
    }
    if (!ident(lx, name, sizeof name)) {
        lx_error(lx, "expected the property's name");
        return;
    }
    char suffix[32] = "";
    if (lx->p < lx->end && *lx->p == '.') {
        lx->p++;
        ident(lx, suffix, sizeof suffix);
    }
    UsdProp* pr = usd_add_prop(lx->a, p, name);
    if (!pr) {
        lx_error(lx, "out of memory");
        return;
    }
    pr->rel = rel;
    pr->layer = lx->layer;
    if (!rel && !pr->type_name) pr->type_name = ua_strdup(lx->a, tname);
    pr->custom |= custom;
    pr->uniform |= uniform;
    if (lx->p < lx->end && *lx->p == '[') { // rel name[<target>] { ... } (relational attributes): skipped
        skip_value(lx);
        if (at(lx, '{')) skip_value(lx);
        return;
    }
    if (accept(lx, '=')) {
        if (rel || strcmp(suffix, "connect") == 0) parse_targets(lx, pr, op);
        else if (strcmp(suffix, "timeSamples") == 0) parse_samples(lx, pr, type, array);
        else if (strcmp(suffix, "spline") == 0) skip_value(lx);
        else {
            UsdValue v = parse_typed(lx, type, array);
            if (op != LOP_DELETE) pr->def = v;
        }
    }
    parse_meta(lx, NULL, pr);
}

static void parse_body(Lx* lx, UsdPrim* p) {
    while (!lx->fail && !at(lx, '}')) {
        if (lx->p >= lx->end) {
            lx_error(lx, "unexpected end of file");
            return;
        }
        if (accept(lx, ';')) continue;
        if (keyword(lx, "def")) parse_prim(lx, p, USD_SPEC_DEF);
        else if (keyword(lx, "over")) parse_prim(lx, p, USD_SPEC_OVER);
        else if (keyword(lx, "class")) parse_prim(lx, p, USD_SPEC_CLASS);
        else if (keyword(lx, "variantSet")) parse_variant_set(lx, p);
        else {
            int op = listop_kw(lx);
            if (op == LOP_REORDER && (peek_keyword(lx, "nameChildren") || peek_keyword(lx, "properties"))) {
                char k[64];
                ident(lx, k, sizeof k);
                if (expect(lx, '=')) skip_value(lx);
                continue;
            }
            parse_property(lx, p, op);
        }
    }
}

bool usda_parse(UsdStage* st, UsdLayer* layer, const char* text, size_t len) {
    Lx lx = { text, text + len, text, st, &st->arena, layer, false };
    if (len >= 3 && (uint8_t)text[0] == 0xEF) lx.p += 3;
    if ((size_t)(lx.end - lx.p) < 5 || strncmp(lx.p, "#usda", 5) != 0) {
        snprintf(st->err, sizeof st->err, "not a usda file");
        return false;
    }
    while (lx.p < lx.end && *lx.p != '\n') lx.p++;
    ws(&lx);
    if (at(&lx, '(')) parse_meta(&lx, NULL, NULL);
    while (!lx.fail) {
        ws(&lx);
        if (lx.p >= lx.end) break;
        if (keyword(&lx, "def")) parse_prim(&lx, layer->root, USD_SPEC_DEF);
        else if (keyword(&lx, "over")) parse_prim(&lx, layer->root, USD_SPEC_OVER);
        else if (keyword(&lx, "class")) parse_prim(&lx, layer->root, USD_SPEC_CLASS);
        else if (keyword(&lx, "reorder")) {
            char k[64];
            ident(&lx, k, sizeof k);
            if (expect(&lx, '=')) skip_value(&lx);
        } else lx_error(&lx, "expected a prim");
    }
    return !lx.fail;
}

// --- Writer --------------------------------------------------------------------------------------------------------

// Output buffered here (one fwrite per megabyte: the C runtime locks every fputc).
typedef struct Out {
    FILE* f;
    char* b;
    size_t n, cap;
    bool fail;
} Out;

static void out_flush(Out* o) {
    if (o->n && fwrite(o->b, 1, o->n, o->f) != o->n) o->fail = true;
    o->n = 0;
}

static void out_put(Out* o, const char* s, size_t n) {
    if (o->n + n > o->cap) out_flush(o);
    if (n > o->cap) {
        if (fwrite(s, 1, n, o->f) != n) o->fail = true;
        return;
    }
    memcpy(o->b + o->n, s, n);
    o->n += n;
}

static void out_s(Out* o, const char* s) { out_put(o, s, strlen(s)); }
static void out_c(Out* o, char c) { out_put(o, &c, 1); }

static void out_f(Out* o, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n > 0) out_put(o, buf, (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1);
}

static void out_ind(Out* o, int n) {
    static const char spaces[] = "                                                                ";
    while (n > 0) {
        int k = n > 64 ? 64 : n;
        out_put(o, spaces, (size_t)k);
        n -= k;
    }
}

static int fmt_int(char* buf, long long v) {
    char tmp[24];
    int n = 0;
    unsigned long long u = v < 0 ? (unsigned long long)(-(v + 1)) + 1 : (unsigned long long)v;
    do {
        tmp[n++] = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    int k = 0;
    if (v < 0) buf[k++] = '-';
    while (n) buf[k++] = tmp[--n];
    buf[k] = '\0';
    return k;
}

static int put_lit(char* buf, const char* s) {
    strcpy(buf, s);
    return (int)strlen(s);
}

// The shortest decimal (6 to 9 significant digits) that reads back as the same float, as USD writes them.
static int fmt_float(char* buf, float f) {
    if (isnan(f)) return put_lit(buf, "nan");
    if (isinf(f)) return put_lit(buf, f < 0 ? "-inf" : "inf");
    if (fabsf(f) < 1e7f && f == (float)(int)f) {
        if (f == 0.0f && signbit(f)) return put_lit(buf, "-0");
        return fmt_int(buf, (long long)f);
    }
    double av = fabs((double)f);
    int e0 = (int)floor(log10(av)), e = e0;
    long long m = 0;
    int d = 6;
    bool found = false;
    for (; d <= 9; d++) {
        e = e0;
        int sh = d - 1 - e; // m = round(av * 10^sh)
        if (sh < -22 || sh > 22) break;
        double sv = sh >= 0 ? av * P10[sh] : av / P10[-sh];
        m = llround(sv);
        if (m >= (long long)P10[d]) { // the rounding carried a digit
            m /= 10;
            sh--;
            e++;
        }
        double back = sh >= 0 ? (double)m / P10[sh] : (double)m * P10[-sh];
        if ((float)back == (float)av) {
            found = true;
            break;
        }
    }
    if (!found) return snprintf(buf, 32, "%.9g", (double)f);
    // The digits of m without the trailing zeros
    char dig[24];
    int nd = fmt_int(dig, m);
    while (nd > 1 && dig[nd - 1] == '0') nd--;
    int k = 0;
    if (f < 0) buf[k++] = '-';
    if (e >= -5 && e < 9) { // fixed
        if (e < 0) {
            buf[k++] = '0';
            buf[k++] = '.';
            for (int z = 0; z < -e - 1; z++) buf[k++] = '0';
            for (int q = 0; q < nd; q++) buf[k++] = dig[q];
        } else {
            for (int q = 0; q <= e; q++) buf[k++] = q < nd ? dig[q] : '0';
            if (nd > e + 1) {
                buf[k++] = '.';
                for (int q = e + 1; q < nd; q++) buf[k++] = dig[q];
            }
        }
    } else { // scientific, as %g writes it
        buf[k++] = dig[0];
        if (nd > 1) {
            buf[k++] = '.';
            for (int q = 1; q < nd; q++) buf[k++] = dig[q];
        }
        k += snprintf(buf + k, 16, "e%c%02d", e < 0 ? '-' : '+', e < 0 ? -e : e);
    }
    buf[k] = '\0';
    return k;
}

static void put_float(Out* o, float v) {
    char buf[40];
    out_put(o, buf, (size_t)fmt_float(buf, v));
}

static void put_double(Out* o, double v) {
    char buf[48];
    if (isnan(v)) out_s(o, "nan");
    else if (isinf(v)) out_s(o, v < 0 ? "-inf" : "inf");
    else if (fabs(v) < 1e15 && v == (double)(long long)v) {
        if (v == 0.0 && signbit(v)) out_s(o, "-0");
        else out_put(o, buf, (size_t)fmt_int(buf, (long long)v));
    } else {
        for (int prec = 15; prec <= 17; prec++) {
            snprintf(buf, sizeof buf, "%.*g", prec, v);
            if (strtod(buf, NULL) == v) break;
        }
        out_s(o, buf);
    }
}

static void put_string(Out* o, const char* s) {
    out_c(o, '"');
    for (const char* c = s; *c; c++) {
        if (*c == '"' || *c == '\\') out_c(o, '\\'), out_c(o, *c);
        else if (*c == '\n') out_s(o, "\\n");
        else out_c(o, *c);
    }
    out_c(o, '"');
}

static void put_value(Out* o, const UsdValue* v, int indent);

static void put_elem(Out* o, const UsdValue* v, uint32_t i, int indent) {
    int t = v->type, comps = usd_type_comps(t), sz = usd_type_storage(t);
    const uint8_t* e = (const uint8_t*)v->p + (size_t)i * (size_t)comps * (size_t)sz;
    char buf[48];
    if (usd_type_is_string(t)) {
        const char* s = *(const char* const*)e;
        if (t == UT_ASSET) out_c(o, '@'), out_s(o, s), out_c(o, '@');
        else if (t == UT_PATH) out_c(o, '<'), out_s(o, s), out_c(o, '>');
        else put_string(o, s);
        return;
    }
    if (t == UT_DICT) {
        const UsdDict* d = (const UsdDict*)e;
        out_s(o, "{\n");
        for (int k = 0; k < d->n; k++) {
            const UsdValue* x = &d->vals[k];
            out_ind(o, indent + 4);
            out_f(o, "%s%s %s = ", x->type == UT_DICT ? "dictionary" : usd_type_name(x->type), x->array ? "[]" : "",
                  d->keys[k]);
            put_value(o, x, indent + 4);
            out_c(o, '\n');
        }
        out_ind(o, indent);
        out_c(o, '}');
        return;
    }
    bool matrix = t == UT_MATRIX2D || t == UT_MATRIX3D || t == UT_MATRIX4D;
    int rows = matrix ? (t == UT_MATRIX2D ? 2 : t == UT_MATRIX3D ? 3 : 4) : 1, per = comps / rows;
    if (comps > 1) out_c(o, '(');
    for (int r = 0, k = 0; r < rows; r++) {
        if (matrix) out_s(o, r ? ", (" : " (");
        for (int c = 0; c < per; c++, k++) {
            if (c) out_s(o, ", ");
            if (usd_type_is_float(t)) put_float(o, ((const float*)e)[k]);
            else if (usd_type_is_double(t)) put_double(o, ((const double*)e)[k]);
            else if (sz == 1) out_put(o, buf, (size_t)fmt_int(buf, e[k]));
            else if (sz == 8) out_put(o, buf, (size_t)fmt_int(buf, ((const int64_t*)e)[k]));
            else if (t == UT_UINT) out_put(o, buf, (size_t)fmt_int(buf, ((const uint32_t*)e)[k]));
            else out_put(o, buf, (size_t)fmt_int(buf, ((const int32_t*)e)[k]));
        }
        if (matrix) out_c(o, ')');
    }
    if (matrix) out_c(o, ' ');
    if (comps > 1) out_c(o, ')');
}

static void put_value(Out* o, const UsdValue* v, int indent) {
    if (v->type == UT_VALUE_BLOCK) {
        out_s(o, "None");
        return;
    }
    if (!v->array) {
        put_elem(o, v, 0, indent);
        return;
    }
    out_c(o, '[');
    for (uint32_t i = 0; i < v->n; i++) {
        if (i) out_s(o, ", ");
        put_elem(o, v, i, indent);
    }
    out_c(o, ']');
}

static void put_targets(Out* o, const UsdProp* pr) {
    if (pr->ntargets == 1) out_f(o, "<%s>", pr->targets[0]);
    else {
        out_c(o, '[');
        for (int i = 0; i < pr->ntargets; i++) out_f(o, "%s<%s>", i ? ", " : "", pr->targets[i]);
        out_c(o, ']');
    }
}

static void put_prop(Out* o, const UsdProp* pr, int ind) {
    const char* pre = pr->custom ? "custom " : "";
    if (pr->rel) {
        out_ind(o, ind);
        out_f(o, "%srel %s", pre, pr->name);
        if (pr->has_targets) {
            out_s(o, " = ");
            put_targets(o, pr);
        }
        out_c(o, '\n');
        return;
    }
    const char* uni = pr->uniform ? "uniform " : "";
    bool meta = pr->interpolation || pr->element_size || pr->color_space;
    if (pr->def.type || (!pr->nsamples && !pr->has_targets)) {
        out_ind(o, ind);
        out_f(o, "%s%s%s %s", pre, uni, pr->type_name, pr->name);
        if (pr->def.type) {
            out_s(o, " = ");
            put_value(o, &pr->def, ind);
        }
        if (meta) {
            out_s(o, " (\n");
            if (pr->element_size) out_ind(o, ind + 4), out_f(o, "elementSize = %d\n", pr->element_size);
            if (pr->interpolation) out_ind(o, ind + 4), out_f(o, "interpolation = \"%s\"\n", pr->interpolation);
            if (pr->color_space) out_ind(o, ind + 4), out_f(o, "colorSpace = \"%s\"\n", pr->color_space);
            out_ind(o, ind);
            out_c(o, ')');
        }
        out_c(o, '\n');
    }
    if (pr->nsamples) {
        out_ind(o, ind);
        out_f(o, "%s%s%s %s.timeSamples = {\n", pre, uni, pr->type_name, pr->name);
        for (int i = 0; i < pr->nsamples; i++) {
            out_ind(o, ind + 4);
            put_double(o, pr->times[i]);
            out_s(o, ": ");
            put_value(o, &pr->samples[i], ind + 4);
            out_s(o, ",\n");
        }
        out_ind(o, ind);
        out_s(o, "}\n");
    }
    if (pr->has_targets) {
        out_ind(o, ind);
        out_f(o, "%s%s %s.connect = ", pre, pr->type_name, pr->name);
        put_targets(o, pr);
        out_c(o, '\n');
    }
}

static void put_prim(Out* o, const UsdPrim* p, int ind) {
    static const char* const SPEC[3] = { "def", "over", "class" };
    out_ind(o, ind);
    out_f(o, "%s %s%s", SPEC[p->spec < 3 ? p->spec : 0], p->type_name, p->type_name[0] ? " " : "");
    put_string(o, p->name);
    bool meta = p->napi || p->kind || p->has_instanceable || (p->has_active && !p->active) || p->nmeta || p->nrefs;
    if (meta) {
        out_s(o, " (\n");
        if (p->has_active && !p->active) out_ind(o, ind + 4), out_s(o, "active = false\n");
        if (p->nrefs) { // M6c: references (the writers' instances; payloads are not written)
            out_ind(o, ind + 4);
            out_s(o, "prepend references = [");
            int k = 0;
            for (int i = 0; i < p->nrefs; i++) {
                if (p->ref_payload && p->ref_payload[i]) continue;
                if (k++) out_s(o, ", ");
                if (p->refs[i].asset[0]) out_s(o, "@"), out_s(o, p->refs[i].asset), out_s(o, "@");
                if (p->refs[i].prim[0]) out_s(o, "<"), out_s(o, p->refs[i].prim), out_s(o, ">");
            }
            out_s(o, "]\n");
        }
        if (p->napi) {
            out_ind(o, ind + 4);
            out_s(o, "prepend apiSchemas = [");
            for (int i = 0; i < p->napi; i++) {
                if (i) out_s(o, ", ");
                put_string(o, p->api[i]);
            }
            out_s(o, "]\n");
        }
        for (int i = 0; i < p->nmeta; i++) {
            out_ind(o, ind + 4);
            out_f(o, "%s = ", p->meta[i].key);
            put_value(o, &p->meta[i].v, ind + 4);
            out_c(o, '\n');
        }
        if (p->has_instanceable) out_ind(o, ind + 4), out_f(o, "instanceable = %s\n", p->instanceable ? "true" : "false");
        if (p->kind) out_ind(o, ind + 4), out_f(o, "kind = \"%s\"\n", p->kind);
        out_ind(o, ind);
        out_s(o, ")\n");
    } else out_c(o, '\n');
    out_ind(o, ind);
    out_s(o, "{\n");
    for (int i = 0; i < p->nprops; i++) put_prop(o, p->props[i], ind + 4);
    for (int i = 0; i < p->nkids; i++) {
        if (i || p->nprops) out_c(o, '\n');
        put_prim(o, p->kids[i], ind + 4);
    }
    out_ind(o, ind);
    out_s(o, "}\n");
}

bool usda_write(const UsdLayer* l, FILE* f) {
    Out o = { f, malloc(1 << 20), 0, 1 << 20, false };
    if (!o.b) return false;
    out_s(&o, "#usda 1.0\n(\n");
    if (l->default_prim) out_f(&o, "    defaultPrim = \"%s\"\n", l->default_prim);
    if (l->doc) {
        out_s(&o, "    doc = ");
        put_string(&o, l->doc);
        out_c(&o, '\n');
    }
    if (l->has_end) out_s(&o, "    endTimeCode = "), put_double(&o, l->end), out_c(&o, '\n');
    if (l->has_fps) out_s(&o, "    framesPerSecond = "), put_double(&o, l->fps), out_c(&o, '\n');
    if (l->has_mpu) out_s(&o, "    metersPerUnit = "), put_double(&o, l->mpu), out_c(&o, '\n');
    if (l->has_start) out_s(&o, "    startTimeCode = "), put_double(&o, l->start), out_c(&o, '\n');
    if (l->has_tcps) out_s(&o, "    timeCodesPerSecond = "), put_double(&o, l->tcps), out_c(&o, '\n');
    if (l->up_axis) out_f(&o, "    upAxis = \"%s\"\n", l->up_axis);
    if (l->nsub) { // P6: an edit layer over the stage
        out_s(&o, "    subLayers = [\n");
        for (int i = 0; i < l->nsub; i++) {
            out_s(&o, "        @");
            out_s(&o, l->sublayers[i]);
            out_s(&o, i + 1 < l->nsub ? "@,\n" : "@\n");
        }
        out_s(&o, "    ]\n");
    }
    out_s(&o, ")\n");
    for (int i = 0; i < l->root->nkids; i++) {
        out_c(&o, '\n');
        put_prim(&o, l->root->kids[i], 0);
    }
    out_flush(&o);
    free(o.b);
    return !o.fail && !ferror(f);
}
