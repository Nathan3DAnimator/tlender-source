// The asset search (asset.h, asset_search): Unreal's advanced search syntax parsed into a small tree and evaluated on
// every entry in sort order, in parallel blocks.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asset_internal.h"
#include "docs.h"
#include "i18n.h"
#include "platform.h"

typedef enum QKind { Q_TRUE = 0, Q_AND, Q_OR, Q_NOT, Q_TERM } QKind;
typedef enum QField { QF_ANY = -1, QF_META = 100, QF_SIZE, QF_FAV, QF_TAG, QF_TYPE, QF_PATH } QField;
typedef enum QOp { QO_EQ = 0, QO_NE, QO_LT, QO_LE, QO_GT, QO_GE } QOp;
typedef enum QMatch { QM_CONTAINS = 0, QM_EXACT, QM_STARTS, QM_ENDS } QMatch;

#define Q_MAX_NODES 96

typedef struct QNode {
    int kind, a, b;
    int field, op, match;
    bool invert;
    char text[96];  // folded
    char key[24];   // metadata key (lower case)
    bool numeric;
    double num;
} QNode;

typedef struct Query {
    QNode n[Q_MAX_NODES];
    int count, root;
    char err[160];
} Query;

// --- Tokens --------------------------------------------------------------------------------------------------------------

typedef enum TokKind { T_END = 0, T_LP, T_RP, T_AND, T_OR, T_NOT, T_TERM } TokKind;

typedef struct Lexer {
    const char* s;
    size_t at;
    // the current term token
    char key[24];
    int op;          // -1: a plain word
    char value[128];
    bool quoted;
    char prefix;     // '-', '+' or 0
} Lexer;

static bool delim(char c) { return !c || isspace((unsigned char)c) || c == '(' || c == ')' || c == '|' || c == '&'; }

static void read_value(Lexer* L, char* out, size_t cap, bool* quoted) {
    const char* s = L->s;
    size_t n = 0;
    *quoted = false;
    if (s[L->at] == '"' || s[L->at] == '\'') {
        char q = s[L->at++];
        *quoted = true;
        while (s[L->at] && s[L->at] != q) {
            if (s[L->at] == '\\' && s[L->at + 1]) L->at++;
            if (n + 1 < cap) out[n++] = s[L->at];
            L->at++;
        }
        if (s[L->at] == q) L->at++;
    } else {
        while (!delim(s[L->at])) {
            if (n + 1 < cap) out[n++] = s[L->at];
            L->at++;
        }
    }
    out[n] = '\0';
}

// Reads "Key op" at the cursor (Key: letters, digits, _). Returns the op, or -1 (the cursor unchanged).
static int read_key_op(Lexer* L) {
    const char* s = L->s;
    size_t i = L->at, k = 0;
    if (!isalpha((unsigned char)s[i]) && s[i] != '_') return -1;
    while (isalnum((unsigned char)s[i]) || s[i] == '_') {
        if (k + 1 < sizeof L->key) L->key[k++] = (char)tolower((unsigned char)s[i]);
        i++;
    }
    L->key[k] = '\0';
    int op = -1;
    size_t len = 0;
    if (s[i] == '=' && s[i + 1] == '=') op = QO_EQ, len = 2;
    else if (s[i] == '=' || s[i] == ':') op = QO_EQ, len = 1;
    else if (s[i] == '!' && (s[i + 1] == '=' || s[i + 1] == ':')) op = QO_NE, len = 2;
    else if (s[i] == '<' && (s[i + 1] == '=' || s[i + 1] == ':')) op = QO_LE, len = 2;
    else if (s[i] == '>' && (s[i + 1] == '=' || s[i + 1] == ':')) op = QO_GE, len = 2;
    else if (s[i] == '<') op = QO_LT, len = 1;
    else if (s[i] == '>') op = QO_GT, len = 1;
    if (op < 0) return -1;
    L->at = i + len;
    return op;
}

static int next_token(Lexer* L) {
    const char* s = L->s;
    while (s[L->at] && isspace((unsigned char)s[L->at])) L->at++;
    char c = s[L->at];
    if (!c) return T_END;
    if (c == '(') return L->at++, T_LP;
    if (c == ')') return L->at++, T_RP;
    if (c == '|') {
        L->at += s[L->at + 1] == '|' ? 2 : 1;
        return T_OR;
    }
    if (c == '&') {
        L->at += s[L->at + 1] == '&' ? 2 : 1;
        return T_AND;
    }
    if (c == '!' && s[L->at + 1] != '=' && s[L->at + 1] != ':') return L->at++, T_NOT;
    // Keywords (upper case, as Unreal writes them)
    static const struct { const char* w; int t; } kw[3] = { { "AND", T_AND }, { "OR", T_OR }, { "NOT", T_NOT } };
    for (int k = 0; k < 3; k++) {
        size_t n = strlen(kw[k].w);
        if (!strncmp(s + L->at, kw[k].w, n) && delim(s[L->at + n])) {
            L->at += n;
            return kw[k].t;
        }
    }
    L->prefix = 0;
    if ((c == '-' || c == '+') && s[L->at + 1] && !delim(s[L->at + 1])) {
        L->prefix = c;
        L->at++;
    }
    L->op = read_key_op(L);
    if (L->op < 0) L->key[0] = '\0';
    read_value(L, L->value, sizeof L->value, &L->quoted);
    return T_TERM;
}

// --- Parser --------------------------------------------------------------------------------------------------------------

typedef struct Parser {
    Lexer L;
    int tok;
    Query* q;
} Parser;

static int node(Query* q, int kind, int a, int b) {
    if (q->count >= Q_MAX_NODES) {
        snprintf(q->err, sizeof q->err, "%s", TR("Pesquisa longa demais"));
        return -1;
    }
    QNode* n = &q->n[q->count];
    memset(n, 0, sizeof *n);
    n->kind = kind;
    n->a = a;
    n->b = b;
    return q->count++;
}

static void advance(Parser* P) { P->tok = next_token(&P->L); }

static int field_of_key(const char* k) {
    if (!strcmp(k, "name") || !strcmp(k, "nome")) return HAY_NAME;
    if (!strcmp(k, "path") || !strcmp(k, "caminho") || !strcmp(k, "folder") || !strcmp(k, "pasta") || !strcmp(k, "catalog"))
        return QF_PATH;
    if (!strcmp(k, "type") || !strcmp(k, "class") || !strcmp(k, "tipo")) return QF_TYPE;
    if (!strcmp(k, "tag") || !strcmp(k, "tags") || !strcmp(k, "collection") || !strcmp(k, "colecao")) return QF_TAG;
    if (!strcmp(k, "author") || !strcmp(k, "autor")) return HAY_AUTHOR;
    if (!strcmp(k, "lib") || !strcmp(k, "library") || !strcmp(k, "biblioteca")) return HAY_LIB;
    if (!strcmp(k, "ext") || !strcmp(k, "extension")) return HAY_EXT;
    if (!strcmp(k, "desc") || !strcmp(k, "description") || !strcmp(k, "descricao")) return HAY_DESC;
    if (!strcmp(k, "fav") || !strcmp(k, "favorite") || !strcmp(k, "favorito")) return QF_FAV;
    if (!strcmp(k, "size") || !strcmp(k, "tamanho")) return QF_SIZE;
    return QF_META;
}

static int parse_term(Parser* P) {
    Query* q = P->q;
    int i = node(q, Q_TERM, -1, -1);
    if (i < 0) return -1;
    QNode* n = &q->n[i];
    Lexer* L = &P->L;
    n->field = L->op >= 0 ? field_of_key(L->key) : QF_ANY;
    n->op = L->op >= 0 ? L->op : QO_EQ;
    if (n->field == QF_META) snprintf(n->key, sizeof n->key, "%s", L->key);
    n->invert = L->prefix == '-';
    const char* v = L->value;
    char raw[128];
    snprintf(raw, sizeof raw, "%s", v);
    size_t len = strlen(raw);
    n->match = L->prefix == '+' ? QM_EXACT : QM_CONTAINS;
    if (len > 3 && !strcmp(raw + len - 3, "...")) {
        raw[len - 3] = '\0';
        n->match = QM_STARTS;
    } else if (len > 3 && !strncmp(raw, "...", 3)) {
        memmove(raw, raw + 3, len - 2);
        n->match = QM_ENDS;
    }
    docs_fold(raw, n->text, sizeof n->text);
    n->numeric = asset_parse_number(raw, &n->num);
    if (n->op >= QO_LT && !n->numeric) {
        snprintf(q->err, sizeof q->err, TR("Comparação sem número: %s"), v);
        return -1;
    }
    if (!n->text[0] && n->field == QF_ANY) n->kind = Q_TRUE; // a lone "-" or empty quotes
    advance(P);
    return i;
}

static int parse_or(Parser* P);

static int parse_unary(Parser* P) {
    if (P->tok == T_NOT) {
        advance(P);
        int a = parse_unary(P);
        return a < 0 ? -1 : node(P->q, Q_NOT, a, -1);
    }
    if (P->tok == T_LP) {
        advance(P);
        int a = parse_or(P);
        if (a < 0) return -1;
        if (P->tok != T_RP) {
            snprintf(P->q->err, sizeof P->q->err, "%s", TR("Parêntese sem fechar"));
            return -1;
        }
        advance(P);
        return a;
    }
    if (P->tok == T_TERM) return parse_term(P);
    snprintf(P->q->err, sizeof P->q->err, "%s", P->tok == T_RP ? TR("Parêntese a mais") : TR("Termo faltando na pesquisa"));
    return -1;
}

static int parse_and(Parser* P) {
    int a = parse_unary(P);
    while (a >= 0) {
        if (P->tok == T_AND) advance(P);
        else if (P->tok != T_TERM && P->tok != T_NOT && P->tok != T_LP) break; // implicit AND between neighbours
        int b = parse_unary(P);
        a = b < 0 ? -1 : node(P->q, Q_AND, a, b);
    }
    return a;
}

static int parse_or(Parser* P) {
    int a = parse_and(P);
    while (a >= 0 && P->tok == T_OR) {
        advance(P);
        int b = parse_and(P);
        a = b < 0 ? -1 : node(P->q, Q_OR, a, b);
    }
    return a;
}

static bool query_parse(Query* q, const char* text) {
    memset(q, 0, sizeof *q);
    q->root = -1;
    if (!text) return true;
    Parser P = { { text, 0 }, 0, q };
    advance(&P);
    if (P.tok == T_END) return true;
    q->root = parse_or(&P);
    if (q->root >= 0 && P.tok != T_END) {
        snprintf(q->err, sizeof q->err, "%s", P.tok == T_RP ? TR("Parêntese a mais") : TR("Pesquisa inválida"));
        q->root = -1;
        return false;
    }
    return q->root >= 0;
}

// --- Evaluation ----------------------------------------------------------------------------------------------------------

typedef struct Eval {
    AssetDB* db;
    const Query* q;
    const AssetQuery* aq;
    uint64_t type_mask;
    int folder_pre, folder_end; // -1: any
    const int* order;
    int count;
    bool descending;
    int* out;   // [count]: each block writes its matches at its start
    int* found; // per block
    int blocks;
    AssetId* coll; // the collection's ids, sorted by lo
    int coll_count;
} Eval;

static const char* mem_find(const char* h, size_t hn, const char* n, size_t nn) {
    if (!nn) return h;
    if (nn > hn) return NULL;
    char c = n[0];
    for (size_t i = 0; i + nn <= hn; i++)
        if (h[i] == c && !memcmp(h + i, n, nn)) return h + i;
    return NULL;
}

static bool text_match(const char* f, size_t fn, const QNode* n) {
    size_t tn = strlen(n->text);
    switch (n->match) {
    case QM_EXACT: return fn == tn && !memcmp(f, n->text, tn);
    case QM_STARTS: return fn >= tn && !memcmp(f, n->text, tn);
    case QM_ENDS: return fn >= tn && !memcmp(f + fn - tn, n->text, tn);
    default: return mem_find(f, fn, n->text, tn) != NULL;
    }
}

static bool any_field(const char* hay, const QNode* n) {
    if (n->match == QM_CONTAINS) return strstr(hay, n->text) != NULL;
    for (int f = 0; f < HAY_COUNT; f++) {
        size_t len;
        const char* s = asset_hay_field(hay, f, &len);
        if (text_match(s, len, n)) return true;
    }
    return false;
}

static bool num_cmp(double v, const QNode* n) {
    switch (n->op) {
    case QO_EQ: return v == n->num;
    case QO_NE: return v != n->num;
    case QO_LT: return v < n->num;
    case QO_LE: return v <= n->num;
    case QO_GT: return v > n->num;
    default: return v >= n->num;
    }
}

static bool in_collection_named(const AssetDB* db, AssetId id, const QNode* n) {
    for (int c = 0; c < db->collection_count; c++) {
        char f[80];
        docs_fold(db->collections[c].name, f, sizeof f);
        if (text_match(f, strlen(f), n) && asset_collection_has(db, c, id)) return true;
    }
    return false;
}

static bool term(const Eval* ev, const AssetEntry* e, const QNode* n) {
    const char* hay = asset_str(ev->db, e->haystack);
    bool r;
    size_t len;
    const char* f;
    switch (n->field) {
    case QF_ANY: r = any_field(hay, n); break;
    case QF_PATH: {
        f = asset_hay_field(hay, HAY_PATH, &len);
        r = text_match(f, len, n);
        if (!r) {
            f = asset_hay_field(hay, HAY_LIB, &len);
            r = text_match(f, len, n);
        }
        break;
    }
    case QF_TYPE: {
        const AssetType* t = asset_type_get(e->type);
        f = asset_hay_field(hay, HAY_TYPE, &len); // "id name"
        if (n->match == QM_EXACT && t) { // the id or the whole name
            const char* sp = memchr(f, ' ', len);
            size_t idn = sp ? (size_t)(sp - f) : len;
            r = text_match(f, idn, n) || (sp && text_match(sp + 1, len - idn - 1, n));
        } else r = text_match(f, len, n);
        break;
    }
    case QF_TAG:
        f = asset_hay_field(hay, HAY_TAGS, &len);
        if (n->match == QM_EXACT) { // one of the comma-separated tags
            r = false;
            const char* p = f;
            const char* end = f + len;
            while (p < end && !r) {
                const char* c = memchr(p, ',', (size_t)(end - p));
                const char* q = c ? c : end;
                const char* a = p;
                while (a < q && *a == ' ') a++;
                const char* b = q;
                while (b > a && b[-1] == ' ') b--;
                r = text_match(a, (size_t)(b - a), n);
                p = q + 1;
            }
        } else r = text_match(f, len, n);
        if (!r) r = in_collection_named(ev->db, e->id, n);
        break;
    case QF_FAV: {
        bool want = !(n->text[0] == '0' || !strcmp(n->text, "false") || !strcmp(n->text, "nao") || !strcmp(n->text, "no"));
        r = ((e->flags & ASSET_FAVORITE) != 0) == want;
        break;
    }
    case QF_SIZE: r = n->numeric && num_cmp((double)e->size, n); return n->invert ? !r : r;
    case QF_META: {
        const char* v = asset_entry_meta(ev->db, e, n->key);
        if (!v) {
            r = false;
            break;
        }
        double d;
        if (n->numeric && asset_parse_number(v, &d)) return (n->invert ? !num_cmp(d, n) : num_cmp(d, n));
        char fv[128];
        docs_fold(v, fv, sizeof fv);
        r = text_match(fv, strlen(fv), n);
        break;
    }
    default:
        f = asset_hay_field(hay, n->field, &len);
        r = text_match(f, len, n);
        break;
    }
    if (n->op == QO_NE) r = !r;
    return n->invert ? !r : r;
}

static bool eval_node(const Eval* ev, const AssetEntry* e, int i) {
    if (i < 0) return true;
    const QNode* n = &ev->q->n[i];
    switch (n->kind) {
    case Q_AND: return eval_node(ev, e, n->a) && eval_node(ev, e, n->b);
    case Q_OR: return eval_node(ev, e, n->a) || eval_node(ev, e, n->b);
    case Q_NOT: return !eval_node(ev, e, n->a);
    case Q_TERM: return term(ev, e, n);
    default: return true;
    }
}

static bool coll_has(const Eval* ev, AssetId id) {
    int lo = 0, hi = ev->coll_count - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        const AssetId* c = &ev->coll[m];
        if (c->lo == id.lo && c->hi == id.hi) return true;
        if (c->lo < id.lo || (c->lo == id.lo && c->hi < id.hi)) lo = m + 1;
        else hi = m - 1;
    }
    return false;
}

static bool filters(const Eval* ev, const AssetEntry* e) {
    const AssetQuery* q = ev->aq;
    if (ev->type_mask && (e->type < 0 || !(ev->type_mask >> e->type & 1))) return false;
    if (q->library_mask && !(q->library_mask >> e->library & 1)) return false;
    if (ev->folder_pre >= 0) {
        int pre = ev->db->folders[e->folder].pre;
        if (q->recursive ? (pre < ev->folder_pre || pre >= ev->folder_end) : pre != ev->folder_pre) return false;
    }
    if (q->favorites && !(e->flags & ASSET_FAVORITE)) return false;
    if (ev->coll && !coll_has(ev, e->id)) return false;
    return true;
}

#define EVAL_BLOCK 4096

static void eval_block(void* arg, int b) {
    Eval* ev = arg;
    int start = b * EVAL_BLOCK, end = start + EVAL_BLOCK;
    if (end > ev->count) end = ev->count;
    int n = 0;
    for (int i = start; i < end; i++) {
        int k = ev->order[ev->descending ? ev->count - 1 - i : i];
        const AssetEntry* e = &ev->db->entries[k];
        if (filters(ev, e) && eval_node(ev, e, ev->q->root)) ev->out[start + n++] = k;
    }
    ev->found[b] = n;
}

static int cmp_id(const void* a, const void* b) {
    const AssetId* x = a;
    const AssetId* y = b;
    if (x->lo != y->lo) return x->lo < y->lo ? -1 : 1;
    return x->hi < y->hi ? -1 : x->hi > y->hi;
}

void asset_query_default(AssetQuery* q) {
    memset(q, 0, sizeof *q);
    q->folder = -1;
    q->collection = -1;
    q->recursive = true;
}

int asset_search(AssetDB* db, const AssetQuery* aq, int* out, int cap, char* err, size_t err_cap) {
    asset_db_index(db);
    Query* q = malloc(sizeof *q);
    if (!q) return 0;
    if (!query_parse(q, aq->text) && q->err[0]) {
        if (err && err_cap) snprintf(err, err_cap, "%s", q->err);
        free(q);
        return -1;
    }
    Eval ev;
    memset(&ev, 0, sizeof ev);
    ev.db = db;
    ev.q = q;
    ev.aq = aq;
    ev.type_mask = aq->type_mask;
    if (aq->category && aq->category[0]) { // a Shelf category: its types
        uint64_t m = 0;
        for (int t = 0; t < asset_type_count() && t < 64; t++) {
            const AssetType* at = asset_type_get(t);
            if (at->category && !strcmp(at->category, aq->category)) m |= 1ull << t;
        }
        ev.type_mask = ev.type_mask ? ev.type_mask & m : m;
        if (!ev.type_mask) {
            free(q);
            return 0;
        }
    }
    ev.folder_pre = ev.folder_end = -1;
    if (aq->folder >= 0 && aq->folder < db->folder_count) {
        ev.folder_pre = db->folders[aq->folder].pre;
        ev.folder_end = db->folders[aq->folder].end;
    }
    if (aq->collection >= 0) {
        if (aq->collection >= db->collection_count) {
            free(q);
            return 0;
        }
        const AssetCollection* c = &db->collections[aq->collection];
        ev.coll_count = c->count;
        ev.coll = malloc(sizeof *ev.coll * (size_t)(c->count ? c->count : 1));
        if (!ev.coll) {
            free(q);
            return 0;
        }
        memcpy(ev.coll, c->ids, sizeof *ev.coll * (size_t)c->count);
        qsort(ev.coll, (size_t)ev.coll_count, sizeof *ev.coll, cmp_id);
    }
    ev.order = asset_db_sorted(db, aq->sort);
    ev.count = db->entry_count;
    ev.descending = aq->descending;
    ev.blocks = (ev.count + EVAL_BLOCK - 1) / EVAL_BLOCK;
    ev.out = malloc(sizeof(int) * (size_t)(ev.count ? ev.count : 1));
    ev.found = calloc((size_t)(ev.blocks ? ev.blocks : 1), sizeof(int));
    int total = 0;
    if (ev.order && ev.out && ev.found) {
        if (ev.blocks > 1) tl_parallel_for(ev.blocks, eval_block, &ev);
        else if (ev.blocks) eval_block(&ev, 0);
        for (int b = 0; b < ev.blocks; b++) {
            for (int i = 0; i < ev.found[b]; i++) {
                if (total < cap && out) out[total] = ev.out[b * EVAL_BLOCK + i];
                total++;
            }
        }
    }
    free(ev.out);
    free(ev.found);
    free(ev.coll);
    free(q);
    return total;
}
