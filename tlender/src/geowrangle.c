// The Wrangle node's expression (geowrangle.h): a recursive descent compiler to a register program with typed widths
// (numbers and vectors decided at compile time), run over blocks of WR_BLOCK elements. Each instruction loops over the
// whole block, so the cost of reading an instruction is shared by all the block's elements; the blocks run over the
// thread pool.
#include "geowrangle.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/kernel_types.h"
// The kernel's noise (the same function as the Noise Texture of the materials and of the geometry nodes' fields): its
// helpers need these declared, nothing of the shading data block is read (as in geonodes_eval.c)
struct KernelGlobals {
    const float* f;
    const uint32_t* tex;
};
static inline float kfetch(const KernelGlobals* kg, int i) { return kg->f[i]; }
static inline kuint ktex_fetch(const KernelGlobals* kg, int i) { return kg->tex[i]; }
static inline KTriangle fetch_triangle(const KernelGlobals* kg, int prim) {
    KTriangle t;
    memset(&t, 0, sizeof t);
    (void)kg, (void)prim;
    return t;
}
#include "kernel/kernel_svm_tex.h"
#include "i18n.h"
#include "platform.h"

#define WR_BLOCK 128
#define WR_CHUNK 8192 // elements per job of the thread pool
// The registers: the slots first, then the locals, then the temporaries of a statement
#define WR_SLOT0 0
#define WR_LOCAL0 WRANGLE_MAX_SLOTS
#define WR_MAX_LOCALS 32
#define WR_TEMP0 (WR_LOCAL0 + WR_MAX_LOCALS)
#define WR_MAX_TEMPS 64
#define WR_REGS (WR_TEMP0 + WR_MAX_TEMPS)
#define WR_MAX_INS 1024

enum {
    OP_CONST, OP_MOV, OP_SPLAT, OP_COMP, OP_SETCOMP, OP_INDEX, OP_COUNT,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_NEG,
    OP_LT, OP_GT, OP_LE, OP_GE, OP_EQ, OP_NE, OP_AND, OP_OR, OP_NOT, OP_SEL,
    OP_F1, OP_F2, OP_CLAMP, OP_MIX,
    OP_LEN, OP_NORM, OP_DOT, OP_CROSS, OP_DIST, OP_VEC, OP_NOISE, OP_VNOISE, OP_RAND,
};
enum { F_SIN, F_COS, F_TAN, F_ASIN, F_ACOS, F_ATAN, F_SQRT, F_ABS, F_SIGN, F_FLOOR, F_CEIL, F_FRACT, F_EXP, F_LOG };
enum { F_POW, F_MIN, F_MAX, F_ATAN2 };

typedef struct Ins {
    uint8_t op, w, fn;
    uint8_t d, a, b, c; // registers (c: also the component of OP_COMP / OP_SETCOMP)
    float k[3];
} Ins;

struct WrangleProg {
    Ins* ins;
    int nins;
    WrangleSlot slots[WRANGLE_MAX_SLOTS];
    int nslots;
};

// --- Compiling --------------------------------------------------------------------------------------------------

typedef enum { T_END, T_NUM, T_IDENT, T_ATTR, T_OP } TokKind;
typedef struct Tok {
    TokKind kind;
    char text[WRANGLE_NAME_LEN];
    float num;
    int col;
} Tok;

typedef struct Val {
    int reg, w;
} Val;

typedef struct Local {
    char name[WRANGLE_NAME_LEN];
    int reg, w;
} Local;

typedef struct Cc {
    const char* src;
    int pos;
    Tok tok;
    WrangleProg* p;
    WrangleWidthFn width;
    void* user;
    Local locals[WR_MAX_LOCALS];
    int nlocals;
    int temps;
    char* err;
    int err_cap;
    bool failed;
} Cc;

static void cfail(Cc* c, int col, const char* msg, const char* what) {
    if (c->failed) return;
    c->failed = true;
    if (!c->err || c->err_cap <= 0) return;
    if (what && what[0]) snprintf(c->err, (size_t)c->err_cap, "%s \"%s\" (%s %d)", TR(msg), what, TR("coluna"), col);
    else snprintf(c->err, (size_t)c->err_cap, "%s (%s %d)", TR(msg), TR("coluna"), col);
}

static bool is_ident_char(char ch, bool first) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || (!first && ch >= '0' && ch <= '9');
}

static void next(Cc* c) {
    const char* s = c->src;
    while (s[c->pos] == ' ' || s[c->pos] == '\t' || s[c->pos] == '\r') c->pos++;
    Tok* t = &c->tok;
    memset(t, 0, sizeof *t);
    t->col = c->pos + 1;
    char ch = s[c->pos];
    if (!ch) {
        t->kind = T_END;
        return;
    }
    if (ch == '\n') { // a line break ends a statement
        t->kind = T_OP;
        t->text[0] = ';';
        c->pos++;
        return;
    }
    if ((ch >= '0' && ch <= '9') || (ch == '.' && s[c->pos + 1] >= '0' && s[c->pos + 1] <= '9')) {
        char* end = NULL;
        t->num = strtof(s + c->pos, &end);
        t->kind = T_NUM;
        c->pos = (int)(end - s);
        return;
    }
    if (ch == '@' || is_ident_char(ch, true)) {
        bool attr = ch == '@';
        if (attr) c->pos++;
        int n = 0;
        while (is_ident_char(s[c->pos], n == 0) && n < WRANGLE_NAME_LEN - 1) t->text[n++] = s[c->pos++];
        t->text[n] = 0;
        if (attr && !n) {
            cfail(c, t->col, N_("Falta o nome do atributo depois do @"), NULL);
            t->kind = T_END;
            return;
        }
        t->kind = attr ? T_ATTR : T_IDENT;
        return;
    }
    static const char* const two[] = { "<=", ">=", "==", "!=", "&&", "||", "+=", "-=", "*=", "/=" };
    for (int i = 0; i < (int)(sizeof two / sizeof two[0]); i++)
        if (s[c->pos] == two[i][0] && s[c->pos + 1] == two[i][1]) {
            t->kind = T_OP;
            memcpy(t->text, two[i], 2);
            c->pos += 2;
            return;
        }
    if (strchr("+-*/%<>=!?:;,.()", ch)) {
        t->kind = T_OP;
        t->text[0] = ch;
        c->pos++;
        return;
    }
    char bad[2] = { ch, 0 };
    cfail(c, t->col, N_("Caractere inesperado"), bad);
    t->kind = T_END;
}

static bool is_op(const Cc* c, const char* op) { return c->tok.kind == T_OP && strcmp(c->tok.text, op) == 0; }

static bool expect(Cc* c, const char* op) {
    if (!is_op(c, op)) {
        cfail(c, c->tok.col, N_("Era esperado"), op);
        return false;
    }
    next(c);
    return true;
}

static Ins* emit(Cc* c, int op, int w) {
    if (c->p->nins >= WR_MAX_INS) {
        cfail(c, c->tok.col, N_("A expressão é longa demais"), NULL);
        return NULL;
    }
    Ins* i = &c->p->ins[c->p->nins++];
    memset(i, 0, sizeof *i);
    i->op = (uint8_t)op;
    i->w = (uint8_t)w;
    return i;
}

static Val temp(Cc* c, int w) {
    if (c->temps >= WR_MAX_TEMPS) {
        cfail(c, c->tok.col, N_("A expressão é longa demais"), NULL);
        return (Val){ WR_TEMP0, w };
    }
    return (Val){ WR_TEMP0 + c->temps++, w };
}

static Val constant(Cc* c, float x, float y, float z, int w) {
    Val v = temp(c, w);
    Ins* i = emit(c, OP_CONST, w);
    if (i) i->d = (uint8_t)v.reg, i->k[0] = x, i->k[1] = y, i->k[2] = z;
    return v;
}

static Val widen(Cc* c, Val v, int w) { // a number repeated on the three components
    if (v.w == w || w == 1) return v;
    Val r = temp(c, 3);
    Ins* i = emit(c, OP_SPLAT, 3);
    if (i) i->d = (uint8_t)r.reg, i->a = (uint8_t)v.reg;
    return r;
}

static Val op2(Cc* c, int op, Val a, Val b, int col) {
    bool logic = op >= OP_LT && op <= OP_OR;
    if (logic && (a.w != 1 || b.w != 1)) {
        cfail(c, col, N_("Comparações e operadores lógicos são só entre números"), NULL);
        return a;
    }
    int w = a.w > b.w ? a.w : b.w;
    a = widen(c, a, w);
    b = widen(c, b, w);
    Val r = temp(c, w);
    Ins* i = emit(c, op, w);
    if (i) i->d = (uint8_t)r.reg, i->a = (uint8_t)a.reg, i->b = (uint8_t)b.reg;
    return r;
}

static int slot_find(Cc* c, const char* name) {
    for (int i = 0; i < c->p->nslots; i++)
        if (strcmp(c->p->slots[i].name, name) == 0) return i;
    return -1;
}

// A slot for an attribute or an input; -1 when there's no room. Its width: the geometry's (0: a new attribute).
static int slot_get(Cc* c, const char* name, int col) {
    int s = slot_find(c, name);
    if (s >= 0) return s;
    if (c->p->nslots >= WRANGLE_MAX_SLOTS) {
        cfail(c, col, N_("Atributos demais na expressão"), NULL);
        return -1;
    }
    s = c->p->nslots++;
    WrangleSlot* sl = &c->p->slots[s];
    memset(sl, 0, sizeof *sl);
    snprintf(sl->name, sizeof sl->name, "%s", name);
    int w = name[0] == '#' ? (strcmp(name, "#V") == 0 ? 3 : 1) : c->width ? c->width(c->user, name) : 0;
    sl->width = w;
    sl->exists = w > 0;
    return s;
}

static const char* attr_slot_name(const char* text) { return text; } // "@P" is the slot "P", the rest by name

static Val expr(Cc* c);

static int local_find(Cc* c, const char* name) {
    for (int i = 0; i < c->nlocals; i++)
        if (strcmp(c->locals[i].name, name) == 0) return i;
    return -1;
}

typedef struct FnDef {
    const char* name;
    int nargs, op, fn;
} FnDef;
static const FnDef FNS[] = {
    { "sin", 1, OP_F1, F_SIN },       { "cos", 1, OP_F1, F_COS },     { "tan", 1, OP_F1, F_TAN },       { "asin", 1, OP_F1, F_ASIN },
    { "acos", 1, OP_F1, F_ACOS },     { "atan", 1, OP_F1, F_ATAN },   { "sqrt", 1, OP_F1, F_SQRT },     { "abs", 1, OP_F1, F_ABS },
    { "sign", 1, OP_F1, F_SIGN },     { "floor", 1, OP_F1, F_FLOOR }, { "ceil", 1, OP_F1, F_CEIL },     { "fract", 1, OP_F1, F_FRACT },
    { "exp", 1, OP_F1, F_EXP },       { "log", 1, OP_F1, F_LOG },     { "pow", 2, OP_F2, F_POW },       { "min", 2, OP_F2, F_MIN },
    { "max", 2, OP_F2, F_MAX },       { "atan2", 2, OP_F2, F_ATAN2 }, { "clamp", 3, OP_CLAMP, 0 },      { "mix", 3, OP_MIX, 0 },
    { "length", 1, OP_LEN, 0 },       { "normalize", 1, OP_NORM, 0 }, { "dot", 2, OP_DOT, 0 },          { "cross", 2, OP_CROSS, 0 },
    { "distance", 2, OP_DIST, 0 },    { "vec", 3, OP_VEC, 0 },        { "noise", 1, OP_NOISE, 0 },      { "vnoise", 1, OP_VNOISE, 0 },
    { "rand", 1, OP_RAND, 0 },
};

static Val call(Cc* c, const char* name, int col) {
    const FnDef* f = NULL;
    for (int i = 0; i < (int)(sizeof FNS / sizeof FNS[0]) && !f; i++)
        if (strcmp(FNS[i].name, name) == 0) f = &FNS[i];
    if (!f) {
        cfail(c, col, N_("Função desconhecida"), name);
        return (Val){ WR_TEMP0, 1 };
    }
    Val a[3] = { 0 };
    int n = 0;
    next(c); // '('
    while (!c->failed && !is_op(c, ")")) {
        if (n >= 3) {
            cfail(c, c->tok.col, N_("Argumentos demais"), name);
            return a[0];
        }
        a[n++] = expr(c);
        if (!is_op(c, ",")) break;
        next(c);
    }
    if (!expect(c, ")")) return a[0];
    if (n != f->nargs) {
        cfail(c, col, N_("Número errado de argumentos"), name);
        return a[0];
    }
    int w = 1;
    switch (f->op) {
    case OP_F1: w = a[0].w; break;
    case OP_F2:
    case OP_CLAMP:
    case OP_MIX:
        for (int k = 0; k < n; k++)
            if (a[k].w > w) w = a[k].w;
        for (int k = 0; k < n; k++) a[k] = widen(c, a[k], w);
        break;
    case OP_LEN:
    case OP_NOISE:
    case OP_VNOISE: a[0] = widen(c, a[0], 3), w = f->op == OP_VNOISE ? 3 : 1; break;
    case OP_NORM: a[0] = widen(c, a[0], 3), w = 3; break;
    case OP_DOT:
    case OP_DIST:
    case OP_CROSS:
        a[0] = widen(c, a[0], 3), a[1] = widen(c, a[1], 3);
        w = f->op == OP_CROSS ? 3 : 1;
        break;
    case OP_VEC:
        if (a[0].w != 1 || a[1].w != 1 || a[2].w != 1) {
            cfail(c, col, N_("vec() recebe três números"), NULL);
            return a[0];
        }
        w = 3;
        break;
    case OP_RAND: w = 1; break;
    default: break;
    }
    Val r = temp(c, w);
    Ins* i = emit(c, f->op, f->op == OP_RAND ? a[0].w : w);
    if (i) {
        i->fn = (uint8_t)f->fn;
        i->d = (uint8_t)r.reg, i->a = (uint8_t)a[0].reg, i->b = (uint8_t)a[1].reg, i->c = (uint8_t)a[2].reg;
    }
    return r;
}

static int component(const char* s) {
    if (!s[0] || s[1]) return -1;
    switch (s[0]) {
    case 'x': case 'r': return 0;
    case 'y': case 'g': return 1;
    case 'z': case 'b': return 2;
    default: return -1;
    }
}

static Val primary(Cc* c) {
    Tok t = c->tok;
    if (t.kind == T_NUM) {
        next(c);
        return constant(c, t.num, t.num, t.num, 1);
    }
    if (is_op(c, "(")) {
        next(c);
        Val v = expr(c);
        expect(c, ")");
        return v;
    }
    if (t.kind == T_ATTR) {
        next(c);
        if (strcmp(t.text, "index") == 0 || strcmp(t.text, "count") == 0) {
            Val r = temp(c, 1);
            Ins* i = emit(c, t.text[0] == 'i' ? OP_INDEX : OP_COUNT, 1);
            if (i) i->d = (uint8_t)r.reg;
            return r;
        }
        int s = slot_get(c, attr_slot_name(t.text), t.col);
        if (s < 0) return (Val){ WR_TEMP0, 1 };
        WrangleSlot* sl = &c->p->slots[s];
        if (!sl->width) {
            cfail(c, t.col, N_("O atributo não existe"), t.text);
            return (Val){ WR_TEMP0, 1 };
        }
        if (!sl->write) sl->read = true; // read before any write: the caller's values are needed
        return (Val){ WR_SLOT0 + s, sl->width };
    }
    if (t.kind == T_IDENT) {
        next(c);
        if (is_op(c, "(")) return call(c, t.text, t.col);
        if (strcmp(t.text, "PI") == 0) return constant(c, 3.14159265358979f, 3.14159265358979f, 3.14159265358979f, 1);
        if (strcmp(t.text, "A") == 0 || strcmp(t.text, "B") == 0 || strcmp(t.text, "V") == 0) {
            char nm[4] = { '#', t.text[0], 0, 0 };
            int s = slot_get(c, nm, t.col);
            if (s < 0) return (Val){ WR_TEMP0, 1 };
            c->p->slots[s].read = true;
            return (Val){ WR_SLOT0 + s, c->p->slots[s].width };
        }
        int l = local_find(c, t.text);
        if (l < 0) {
            cfail(c, t.col, N_("Variável não definida"), t.text);
            return (Val){ WR_TEMP0, 1 };
        }
        return (Val){ c->locals[l].reg, c->locals[l].w };
    }
    cfail(c, t.col, t.kind == T_END ? N_("A expressão acabou antes da hora") : N_("Era esperado um valor"), t.kind == T_OP ? t.text : NULL);
    return (Val){ WR_TEMP0, 1 };
}

static Val postfix(Cc* c) {
    Val v = primary(c);
    while (!c->failed && is_op(c, ".")) {
        next(c);
        int k = c->tok.kind == T_IDENT ? component(c->tok.text) : -1;
        if (k < 0 || v.w != 3) {
            cfail(c, c->tok.col, N_("Componente só de vetor: .x .y .z (ou .r .g .b)"), NULL);
            return v;
        }
        next(c);
        Val r = temp(c, 1);
        Ins* i = emit(c, OP_COMP, 1);
        if (i) i->d = (uint8_t)r.reg, i->a = (uint8_t)v.reg, i->c = (uint8_t)k;
        v = r;
    }
    return v;
}

static Val unary(Cc* c) {
    if (is_op(c, "-") || is_op(c, "!")) {
        bool neg = c->tok.text[0] == '-';
        int col = c->tok.col;
        next(c);
        Val a = unary(c);
        if (!neg && a.w != 1) {
            cfail(c, col, N_("Comparações e operadores lógicos são só entre números"), NULL);
            return a;
        }
        Val r = temp(c, a.w);
        Ins* i = emit(c, neg ? OP_NEG : OP_NOT, a.w);
        if (i) i->d = (uint8_t)r.reg, i->a = (uint8_t)a.reg;
        return r;
    }
    if (is_op(c, "+")) {
        next(c);
        return unary(c);
    }
    return postfix(c);
}

static Val mul(Cc* c) {
    Val v = unary(c);
    while (!c->failed && (is_op(c, "*") || is_op(c, "/") || is_op(c, "%"))) {
        char o = c->tok.text[0];
        int col = c->tok.col;
        next(c);
        v = op2(c, o == '*' ? OP_MUL : o == '/' ? OP_DIV : OP_MOD, v, unary(c), col);
    }
    return v;
}

static Val add(Cc* c) {
    Val v = mul(c);
    while (!c->failed && (is_op(c, "+") || is_op(c, "-"))) {
        char o = c->tok.text[0];
        int col = c->tok.col;
        next(c);
        v = op2(c, o == '+' ? OP_ADD : OP_SUB, v, mul(c), col);
    }
    return v;
}

static Val cmp(Cc* c) {
    Val v = add(c);
    static const char* const ops[] = { "<", ">", "<=", ">=", "==", "!=" };
    for (int k = 0; k < 6 && !c->failed; k++)
        if (is_op(c, ops[k])) {
            int col = c->tok.col;
            next(c);
            return op2(c, OP_LT + k, v, add(c), col);
        }
    return v;
}

static Val land(Cc* c) {
    Val v = cmp(c);
    while (!c->failed && is_op(c, "&&")) {
        int col = c->tok.col;
        next(c);
        v = op2(c, OP_AND, v, cmp(c), col);
    }
    return v;
}

static Val lor(Cc* c) {
    Val v = land(c);
    while (!c->failed && is_op(c, "||")) {
        int col = c->tok.col;
        next(c);
        v = op2(c, OP_OR, v, land(c), col);
    }
    return v;
}

static Val expr(Cc* c) {
    Val v = lor(c);
    if (c->failed || !is_op(c, "?")) return v;
    int col = c->tok.col;
    next(c);
    Val a = expr(c);
    if (!expect(c, ":")) return v;
    Val b = expr(c);
    if (v.w != 1) {
        cfail(c, col, N_("A condição tem que ser um número"), NULL);
        return v;
    }
    int w = a.w > b.w ? a.w : b.w;
    a = widen(c, a, w);
    b = widen(c, b, w);
    Val r = temp(c, w);
    Ins* i = emit(c, OP_SEL, w);
    if (i) i->d = (uint8_t)r.reg, i->a = (uint8_t)a.reg, i->b = (uint8_t)b.reg, i->c = (uint8_t)v.reg;
    return r;
}

// target (op)= expression, the target a local, an attribute or one component of a vector one.
static void statement(Cc* c) {
    Tok t = c->tok;
    if (t.kind != T_IDENT && t.kind != T_ATTR) {
        cfail(c, t.col, N_("Cada comando começa com uma variável ou um @atributo"), NULL);
        return;
    }
    next(c);
    int comp = -1;
    if (is_op(c, ".")) {
        next(c);
        comp = c->tok.kind == T_IDENT ? component(c->tok.text) : -1;
        if (comp < 0) {
            cfail(c, c->tok.col, N_("Componente só de vetor: .x .y .z (ou .r .g .b)"), NULL);
            return;
        }
        next(c);
    }
    int op = -1;
    if (is_op(c, "+=")) op = OP_ADD;
    else if (is_op(c, "-=")) op = OP_SUB;
    else if (is_op(c, "*=")) op = OP_MUL;
    else if (is_op(c, "/=")) op = OP_DIV;
    else if (!is_op(c, "=")) {
        cfail(c, c->tok.col, N_("Era esperado"), "=");
        return;
    }
    int col = c->tok.col;
    next(c);
    // the target's register and width (0: a new local or a new attribute, made by the value)
    int reg = -1, w = 0;
    WrangleSlot* sl = NULL;
    int local = -1;
    if (t.kind == T_ATTR) {
        if (strcmp(t.text, "N") == 0 || strcmp(t.text, "index") == 0 || strcmp(t.text, "count") == 0) {
            cfail(c, t.col, N_("Só de leitura"), t.text);
            return;
        }
        int s = slot_get(c, attr_slot_name(t.text), t.col);
        if (s < 0) return;
        sl = &c->p->slots[s];
        if (sl->width && (op >= 0 || comp >= 0) && !sl->write) sl->read = true; // the old value takes part
        reg = WR_SLOT0 + s;
        w = sl->width;
    } else {
        if (strcmp(t.text, "A") == 0 || strcmp(t.text, "B") == 0 || strcmp(t.text, "V") == 0 || strcmp(t.text, "PI") == 0) {
            cfail(c, t.col, N_("Só de leitura"), t.text);
            return;
        }
        local = local_find(c, t.text);
        if (local >= 0) reg = c->locals[local].reg, w = c->locals[local].w;
    }
    if (!w && (op >= 0 || comp >= 0)) {
        cfail(c, t.col, t.kind == T_ATTR ? N_("O atributo não existe") : N_("Variável não definida"), t.text);
        return;
    }
    if (comp >= 0 && w != 3) {
        cfail(c, t.col, N_("Componente só de vetor: .x .y .z (ou .r .g .b)"), NULL);
        return;
    }
    Val v = expr(c);
    if (c->failed) return;
    if (op >= 0) { // the old value (or its component) with the new one
        Val old = { reg, w };
        if (comp >= 0) {
            Val r = temp(c, 1);
            Ins* i = emit(c, OP_COMP, 1);
            if (i) i->d = (uint8_t)r.reg, i->a = (uint8_t)reg, i->c = (uint8_t)comp;
            old = r;
        }
        v = op2(c, op, old, v, col);
    }
    if (comp >= 0) {
        if (v.w != 1) {
            cfail(c, col, N_("Um componente recebe um número"), NULL);
            return;
        }
        Ins* i = emit(c, OP_SETCOMP, 3);
        if (i) i->d = (uint8_t)reg, i->a = (uint8_t)v.reg, i->c = (uint8_t)comp;
    } else {
        if (!w) { // a new local or a new attribute: as wide as its first value
            w = v.w;
            if (sl) sl->width = w;
            else {
                if (c->nlocals >= WR_MAX_LOCALS) {
                    cfail(c, t.col, N_("Variáveis demais"), NULL);
                    return;
                }
                local = c->nlocals++;
                snprintf(c->locals[local].name, sizeof c->locals[local].name, "%s", t.text);
                c->locals[local].reg = WR_LOCAL0 + local;
                c->locals[local].w = w;
                reg = c->locals[local].reg;
            }
        }
        if (v.w == 3 && w == 1) {
            cfail(c, col, N_("Um vetor não cabe num número"), t.text);
            return;
        }
        v = widen(c, v, w);
        Ins* i = emit(c, OP_MOV, w);
        if (i) i->d = (uint8_t)reg, i->a = (uint8_t)v.reg;
    }
    if (sl) sl->write = true;
}

WrangleProg* wrangle_compile(const char* src, WrangleWidthFn width, void* user, char* err, int err_cap) {
    if (err && err_cap > 0) err[0] = 0;
    WrangleProg* p = calloc(1, sizeof *p);
    if (p) p->ins = malloc(sizeof *p->ins * WR_MAX_INS);
    if (!p || !p->ins) {
        wrangle_free(p);
        if (err && err_cap > 0) snprintf(err, (size_t)err_cap, "%s", TR("Memória insuficiente."));
        return NULL;
    }
    Cc* c = calloc(1, sizeof *c);
    if (!c) {
        wrangle_free(p);
        return NULL;
    }
    c->src = src ? src : "";
    c->p = p;
    c->width = width;
    c->user = user;
    c->err = err;
    c->err_cap = err_cap;
    next(c);
    while (!c->failed && c->tok.kind != T_END) {
        if (is_op(c, ";")) {
            next(c);
            continue;
        }
        c->temps = 0;
        statement(c);
        if (!c->failed && c->tok.kind != T_END && !is_op(c, ";")) cfail(c, c->tok.col, N_("Era esperado"), ";");
    }
    bool ok = !c->failed;
    free(c);
    if (!ok) {
        wrangle_free(p);
        return NULL;
    }
    return p;
}

void wrangle_free(WrangleProg* p) {
    if (!p) return;
    free(p->ins);
    free(p);
}

int wrangle_slot_count(const WrangleProg* p) { return p ? p->nslots : 0; }
const WrangleSlot* wrangle_slot(const WrangleProg* p, int i) { return p && i >= 0 && i < p->nslots ? &p->slots[i] : NULL; }
int wrangle_instruction_count(const WrangleProg* p) { return p ? p->nins : 0; }

// --- Running ----------------------------------------------------------------------------------------------------

typedef float Reg[3][WR_BLOCK];

static uint32_t hash_u32(uint32_t x) { // a 32-bit integer hash (avalanche of every input bit)
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static uint32_t float_bits(float f) {
    uint32_t u;
    if (f == 0.0f) f = 0.0f; // -0 and 0 alike
    memcpy(&u, &f, 4);
    return u;
}

static float f1(int fn, float x) {
    switch (fn) {
    case F_SIN: return sinf(x);
    case F_COS: return cosf(x);
    case F_TAN: return tanf(x);
    case F_ASIN: return asinf(fminf(fmaxf(x, -1.0f), 1.0f));
    case F_ACOS: return acosf(fminf(fmaxf(x, -1.0f), 1.0f));
    case F_ATAN: return atanf(x);
    case F_SQRT: return x > 0.0f ? sqrtf(x) : 0.0f;
    case F_ABS: return fabsf(x);
    case F_SIGN: return x > 0.0f ? 1.0f : x < 0.0f ? -1.0f : 0.0f;
    case F_FLOOR: return floorf(x);
    case F_CEIL: return ceilf(x);
    case F_FRACT: return x - floorf(x);
    case F_EXP: return expf(x);
    case F_LOG: return x > 0.0f ? logf(x) : 0.0f;
    default: return 0.0f;
    }
}
static float f2(int fn, float a, float b) {
    switch (fn) {
    case F_POW: return a < 0.0f && b != floorf(b) ? 0.0f : powf(a, b);
    case F_MIN: return fminf(a, b);
    case F_MAX: return fmaxf(a, b);
    case F_ATAN2: return atan2f(a, b);
    default: return 0.0f;
    }
}

static void run_block(const WrangleProg* p, Reg* r, uint32_t base, uint32_t len, uint32_t count) {
    for (int k = 0; k < p->nins; k++) {
        const Ins* in = &p->ins[k];
        float(*d)[WR_BLOCK] = r[in->d];
        float(*a)[WR_BLOCK] = r[in->a];
        float(*b)[WR_BLOCK] = r[in->b];
        float(*c)[WR_BLOCK] = r[in->c];
        int w = in->w;
        switch (in->op) {
        case OP_CONST:
            for (int l = 0; l < w; l++)
                for (uint32_t i = 0; i < len; i++) d[l][i] = in->k[l];
            break;
        case OP_MOV:
            for (int l = 0; l < w; l++) memcpy(d[l], a[l], sizeof(float) * len);
            break;
        case OP_SPLAT:
            for (int l = 0; l < 3; l++) memcpy(d[l], a[0], sizeof(float) * len);
            break;
        case OP_COMP: memcpy(d[0], a[in->c], sizeof(float) * len); break;
        case OP_SETCOMP: memcpy(d[in->c], a[0], sizeof(float) * len); break;
        case OP_INDEX:
            for (uint32_t i = 0; i < len; i++) d[0][i] = (float)(base + i);
            break;
        case OP_COUNT:
            for (uint32_t i = 0; i < len; i++) d[0][i] = (float)count;
            break;
#define LANES(expr_)                                                                                                   \
    for (int l = 0; l < w; l++)                                                                                        \
        for (uint32_t i = 0; i < len; i++) d[l][i] = (expr_);
        case OP_ADD: LANES(a[l][i] + b[l][i]) break;
        case OP_SUB: LANES(a[l][i] - b[l][i]) break;
        case OP_MUL: LANES(a[l][i] * b[l][i]) break;
        case OP_DIV: LANES(b[l][i] != 0.0f ? a[l][i] / b[l][i] : 0.0f) break; // as Blender's Math Divide: zero
        case OP_MOD: LANES(b[l][i] != 0.0f ? fmodf(a[l][i], b[l][i]) : 0.0f) break;
        case OP_NEG: LANES(-a[l][i]) break;
        case OP_LT: LANES(a[l][i] < b[l][i] ? 1.0f : 0.0f) break;
        case OP_GT: LANES(a[l][i] > b[l][i] ? 1.0f : 0.0f) break;
        case OP_LE: LANES(a[l][i] <= b[l][i] ? 1.0f : 0.0f) break;
        case OP_GE: LANES(a[l][i] >= b[l][i] ? 1.0f : 0.0f) break;
        case OP_EQ: LANES(a[l][i] == b[l][i] ? 1.0f : 0.0f) break;
        case OP_NE: LANES(a[l][i] != b[l][i] ? 1.0f : 0.0f) break;
        case OP_AND: LANES(a[l][i] > 0.0f && b[l][i] > 0.0f ? 1.0f : 0.0f) break;
        case OP_OR: LANES(a[l][i] > 0.0f || b[l][i] > 0.0f ? 1.0f : 0.0f) break;
        case OP_NOT: LANES(a[l][i] > 0.0f ? 0.0f : 1.0f) break;
        case OP_SEL: LANES(c[0][i] > 0.0f ? a[l][i] : b[l][i]) break;
        case OP_F1: LANES(f1(in->fn, a[l][i])) break;
        case OP_F2: LANES(f2(in->fn, a[l][i], b[l][i])) break;
        case OP_CLAMP: LANES(fminf(fmaxf(a[l][i], b[l][i]), c[l][i])) break;
        case OP_MIX: LANES(a[l][i] + (b[l][i] - a[l][i]) * c[l][i]) break;
#undef LANES
        case OP_LEN:
            for (uint32_t i = 0; i < len; i++) d[0][i] = sqrtf(a[0][i] * a[0][i] + a[1][i] * a[1][i] + a[2][i] * a[2][i]);
            break;
        case OP_DIST:
            for (uint32_t i = 0; i < len; i++) {
                float x = a[0][i] - b[0][i], y = a[1][i] - b[1][i], z = a[2][i] - b[2][i];
                d[0][i] = sqrtf(x * x + y * y + z * z);
            }
            break;
        case OP_NORM:
            for (uint32_t i = 0; i < len; i++) {
                float l2 = sqrtf(a[0][i] * a[0][i] + a[1][i] * a[1][i] + a[2][i] * a[2][i]);
                float s = l2 > 0.0f ? 1.0f / l2 : 0.0f;
                d[0][i] = a[0][i] * s, d[1][i] = a[1][i] * s, d[2][i] = a[2][i] * s;
            }
            break;
        case OP_DOT:
            for (uint32_t i = 0; i < len; i++) d[0][i] = a[0][i] * b[0][i] + a[1][i] * b[1][i] + a[2][i] * b[2][i];
            break;
        case OP_CROSS:
            for (uint32_t i = 0; i < len; i++) {
                float x = a[1][i] * b[2][i] - a[2][i] * b[1][i], y = a[2][i] * b[0][i] - a[0][i] * b[2][i],
                      z = a[0][i] * b[1][i] - a[1][i] * b[0][i];
                d[0][i] = x, d[1][i] = y, d[2][i] = z;
            }
            break;
        case OP_VEC:
            for (uint32_t i = 0; i < len; i++) {
                float x = a[0][i], y = b[0][i], z = c[0][i];
                d[0][i] = x, d[1][i] = y, d[2][i] = z;
            }
            break;
        case OP_NOISE:
        case OP_VNOISE: { // Blender's Noise Texture with its defaults (3D, fBM, normalized, detail 2, roughness 0.5, lacunarity 2), scale 1
            bool col = in->op == OP_VNOISE;
            for (uint32_t i = 0; i < len; i++) {
                TexResult t = tex_noise(3, NOISE_FBM, true, v3(a[0][i], a[1][i], a[2][i]), 0.0f, 1.0f, 2.0f, 0.5f, 2.0f, 0.0f, 1.0f, 0.0f, col);
                if (col) d[0][i] = t.color.x, d[1][i] = t.color.y, d[2][i] = t.color.z;
                else d[0][i] = t.fac;
            }
            break;
        }
        case OP_RAND:
            for (uint32_t i = 0; i < len; i++) {
                uint32_t h = hash_u32(float_bits(a[0][i]) ^ 0x9e3779b9u);
                if (w == 3) h = hash_u32(h ^ float_bits(a[1][i])), h = hash_u32(h ^ float_bits(a[2][i]));
                d[0][i] = (float)(h >> 8) * (1.0f / 16777216.0f);
            }
            break;
        default: break;
        }
    }
}

typedef struct RunJob {
    const WrangleProg* p;
    float* const* data;
    const float* sel;
    uint32_t n;
    bool failed;
} RunJob;

static void run_chunk(void* arg, int chunk) {
    RunJob* j = arg;
    const WrangleProg* p = j->p;
    Reg* r = calloc(WR_REGS, sizeof *r);
    if (!r) {
        j->failed = true;
        return;
    }
    uint32_t a = (uint32_t)chunk * WR_CHUNK, b = a + WR_CHUNK < j->n ? a + WR_CHUNK : j->n;
    for (uint32_t base = a; base < b; base += WR_BLOCK) {
        uint32_t len = b - base < WR_BLOCK ? b - base : WR_BLOCK;
        for (int s = 0; s < p->nslots; s++) { // the slots' values in (a new attribute starts at zero)
            const WrangleSlot* sl = &p->slots[s];
            const float* src = j->data[s];
            for (int l = 0; l < sl->width; l++)
                for (uint32_t i = 0; i < len; i++) r[WR_SLOT0 + s][l][i] = sl->exists && src ? src[(size_t)(base + i) * 4 + l] : 0.0f;
        }
        run_block(p, r, base, len, j->n);
        for (int s = 0; s < p->nslots; s++) { // the written slots out, where the selection is on
            const WrangleSlot* sl = &p->slots[s];
            float* dst = j->data[s];
            if (!sl->write || !dst) continue;
            for (uint32_t i = 0; i < len; i++) {
                if (j->sel && !(j->sel[(size_t)(base + i) * 4] > 0.0f)) continue;
                for (int l = 0; l < sl->width; l++) dst[(size_t)(base + i) * 4 + l] = r[WR_SLOT0 + s][l][i];
            }
        }
    }
    free(r);
}

bool wrangle_run(const WrangleProg* p, float* const* data, const float* sel, uint32_t n) {
    if (!p || !n) return p != NULL;
    RunJob j = { p, data, sel, n, false };
    int chunks = (int)((n + WR_CHUNK - 1) / WR_CHUNK);
    if (chunks > 1) tl_parallel_for(chunks, run_chunk, &j);
    else run_chunk(&j, 0);
    return !j.failed;
}
