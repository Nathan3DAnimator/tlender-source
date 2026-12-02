// Math with units in number fields (num_expr.h): Blender's bUnit_ReplaceString, then the driver expression compiler.
#include "num_expr.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "rig.h"

typedef struct UnitDef {
    const char* name; // as typed (UTF-8)
    double factor;    // in the base unit of its kind
} UnitDef;

// The names Blender's unit system accepts (metric, imperial, the symbols), longest first where one is a prefix of
// another so that the longest match wins ("mm" before "m", "min" before "mi").
static const UnitDef LENGTH[] = {
    { "kilometers", 1000.0 }, { "kilometer", 1000.0 }, { "km", 1000.0 }, { "hm", 100.0 }, { "dam", 10.0 },
    { "millimeters", 0.001 }, { "millimeter", 0.001 }, { "micrometers", 1e-6 }, { "micrometer", 1e-6 },
    { "meters", 1.0 }, { "meter", 1.0 }, { "metres", 1.0 }, { "metre", 1.0 },
    { "mm", 0.001 }, { "mil", 2.54e-5 }, { "mi", 1609.344 }, { "miles", 1609.344 }, { "mile", 1609.344 },
    { "m", 1.0 }, { "dm", 0.1 }, { "centimeters", 0.01 }, { "centimeter", 0.01 }, { "cm", 0.01 },
    { "um", 1e-6 }, { "\xC2\xB5m", 1e-6 }, { "nm", 1e-9 }, { "pm", 1e-12 },
    { "yards", 0.9144 }, { "yard", 0.9144 }, { "yd", 0.9144 }, { "feet", 0.3048 }, { "foot", 0.3048 },
    { "ft", 0.3048 }, { "'", 0.3048 }, { "inches", 0.0254 }, { "inch", 0.0254 }, { "in", 0.0254 }, { "\"", 0.0254 },
    { "thou", 2.54e-5 }, { "furlong", 201.168 }, { "chain", 20.1168 },
};
static const UnitDef ANGLE[] = {
    { "degrees", 1.0 }, { "degree", 1.0 }, { "deg", 1.0 }, { "d", 1.0 }, { "\xC2\xB0", 1.0 },
    { "radians", 57.29577951308232 }, { "radian", 57.29577951308232 }, { "rad", 57.29577951308232 },
    { "r", 57.29577951308232 }, { "arcminute", 1.0 / 60.0 }, { "arcsecond", 1.0 / 3600.0 }, { "'", 1.0 / 60.0 },
    { "\"", 1.0 / 3600.0 },
};
static const UnitDef TIME[] = {
    { "milliseconds", 0.001 }, { "millisecond", 0.001 }, { "ms", 0.001 }, { "microseconds", 1e-6 }, { "us", 1e-6 },
    { "\xC2\xB5s", 1e-6 }, { "seconds", 1.0 }, { "second", 1.0 }, { "sec", 1.0 }, { "s", 1.0 },
    { "minutes", 60.0 }, { "minute", 60.0 }, { "min", 60.0 }, { "hours", 3600.0 }, { "hour", 3600.0 }, { "hr", 3600.0 },
    { "h", 3600.0 }, { "days", 86400.0 }, { "day", 86400.0 }, { "d", 86400.0 },
};
static const UnitDef MASS[] = {
    { "tonnes", 1000.0 }, { "tonne", 1000.0 }, { "t", 1000.0 }, { "kilograms", 1.0 }, { "kilogram", 1.0 }, { "kg", 1.0 },
    { "hg", 0.1 }, { "dag", 0.01 }, { "grams", 0.001 }, { "gram", 0.001 }, { "g", 0.001 }, { "mg", 1e-6 },
    { "ug", 1e-9 }, { "\xC2\xB5g", 1e-9 }, { "pounds", 0.45359237 }, { "pound", 0.45359237 }, { "lb", 0.45359237 },
    { "ounces", 0.028349523125 }, { "ounce", 0.028349523125 }, { "oz", 0.028349523125 }, { "stone", 6.35029318 },
    { "st", 6.35029318 },
};
static const UnitDef VELOCITY[] = {
    { "m/s", 1.0 }, { "km/h", 1.0 / 3.6 }, { "kmh", 1.0 / 3.6 }, { "mph", 0.44704 }, { "ft/s", 0.3048 },
    { "fps", 0.3048 }, { "knots", 0.514444 }, { "kt", 0.514444 },
};

static const UnitDef* table(int kind, int* n) {
    switch (kind) {
    case NUMU_LENGTH: *n = (int)(sizeof LENGTH / sizeof LENGTH[0]); return LENGTH;
    case NUMU_ANGLE: *n = (int)(sizeof ANGLE / sizeof ANGLE[0]); return ANGLE;
    case NUMU_TIME: *n = (int)(sizeof TIME / sizeof TIME[0]); return TIME;
    case NUMU_MASS: *n = (int)(sizeof MASS / sizeof MASS[0]); return MASS;
    case NUMU_VELOCITY: *n = (int)(sizeof VELOCITY / sizeof VELOCITY[0]); return VELOCITY;
    default: *n = 0; return NULL;
    }
}

static bool ident_char(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80;
}

// The longest unit of the kind at p (followed by something that can't continue a name): its length, 0 when none.
static int match_unit(const char* p, int kind, double* factor) {
    int n, best = 0;
    const UnitDef* t = table(kind, &n);
    for (int i = 0; i < n; i++) {
        size_t len = strlen(t[i].name);
        if ((int)len <= best || strncmp(p, t[i].name, len) != 0) continue;
        unsigned char last = (unsigned char)t[i].name[len - 1], next = (unsigned char)p[len];
        // a name must end there ("m" in "max" is not meters); a digit may follow ("1m30cm")
        if (ident_char(last) && ident_char(next) && !(next >= '0' && next <= '9')) continue;
        best = (int)len;
        *factor = t[i].factor;
    }
    return best;
}

NumUnit num_unit(int kind, double scale) {
    NumUnit u = { kind, scale > 0.0 ? scale : 1.0 };
    return u;
}

NumUnit num_unit_from_format(const char* fmt) {
    NumUnit none = { NUMU_NONE, 1.0 };
    if (!fmt) return none;
    const char* p = strchr(fmt, '%');
    while (p && p[1] == '%') p = strchr(p + 2, '%');
    if (!p) return none;
    p++;
    while (*p && !strchr("diouxXeEfFgGaAs", *p)) p++; // flags, width, precision, length
    if (!*p) return none;
    p++;
    while (*p == ' ') p++;
    if (!*p) return none;
    // the suffix up to the next space or format: "m", "mm", "°", "m/s"
    char suf[16];
    size_t n = 0;
    while (p[n] && p[n] != ' ' && p[n] != '%' && p[n] != '#' && n + 1 < sizeof suf) n++;
    memcpy(suf, p, n);
    suf[n] = '\0';
    static const struct { const char* suf; int kind; double scale; } SUFFIX[] = {
        { "m", NUMU_LENGTH, 1.0 }, { "mm", NUMU_LENGTH, 0.001 }, { "cm", NUMU_LENGTH, 0.01 }, { "km", NUMU_LENGTH, 1000.0 },
        { "\xC2\xB0", NUMU_ANGLE, 1.0 }, { "s", NUMU_TIME, 1.0 }, { "ms", NUMU_TIME, 0.001 }, { "min", NUMU_TIME, 60.0 },
        { "kg", NUMU_MASS, 1.0 }, { "g", NUMU_MASS, 0.001 }, { "m/s", NUMU_VELOCITY, 1.0 }, { "km/h", NUMU_VELOCITY, 1.0 / 3.6 },
    };
    for (size_t i = 0; i < sizeof SUFFIX / sizeof SUFFIX[0]; i++)
        if (strcmp(suf, SUFFIX[i].suf) == 0) return num_unit(SUFFIX[i].kind, SUFFIX[i].scale);
    return none;
}

typedef struct Out {
    char* s;
    size_t cap, n;
    bool overflow;
} Out;

static void put(Out* o, const char* t, size_t len) {
    if (o->n + len + 1 > o->cap) {
        o->overflow = true;
        return;
    }
    memcpy(o->s + o->n, t, len);
    o->n += len;
    o->s[o->n] = '\0';
}

static void puts_(Out* o, const char* t) { put(o, t, strlen(t)); }

// A number literal at p (digits, a point, an exponent): its length, 0 when none.
static size_t number_len(const char* p) {
    const char* s = p;
    bool digits = false;
    while (*p >= '0' && *p <= '9') { p++; digits = true; }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') { p++; digits = true; }
    }
    if (!digits) return 0;
    if (*p == 'e' || *p == 'E') {
        const char* q = p + 1;
        if (*q == '+' || *q == '-') q++;
        if (*q >= '0' && *q <= '9') {
            while (*q >= '0' && *q <= '9') q++;
            p = q;
        }
    }
    return (size_t)(p - s);
}

static void set_err(char* err, size_t cap, const char* fmt, const char* what) {
    if (err && cap) snprintf(err, cap, fmt, what);
}

bool num_expr_units(const char* text, NumUnit u, char* out, size_t cap, char* err, size_t err_cap) {
    Out o = { out, cap, 0, false };
    if (cap) out[0] = '\0';
    if (err && err_cap) err[0] = '\0';
    const char* p = text ? text : "";
    bool prev_ident = false; // the char before p continues a name ("x2": not a number)
    while (*p) {
        size_t nl = prev_ident ? 0 : number_len(p);
        bool close = *p == ')';
        if (!nl && !close) {
            unsigned char c = (unsigned char)*p;
            // "°", "'" or '"' alone after a name would never be valid Python: leave them to the parser's error
            prev_ident = ident_char(c);
            put(&o, p, 1);
            p++;
            continue;
        }
        size_t len = nl ? nl : 1;
        put(&o, p, len);
        p += len;
        // the unit after the quantity (spaces allowed)
        const char* q = p;
        while (*q == ' ') q++;
        double f = 1.0;
        int ul = u.kind != NUMU_NONE ? match_unit(q, u.kind, &f) : 0;
        if (!ul) { // a unit of another kind: an error, not a name
            for (int k = NUMU_LENGTH; k < NUMU_KIND_COUNT && !ul; k++) {
                double g;
                int l2 = k == u.kind ? 0 : match_unit(q, k, &g);
                if (l2) {
                    char name[24];
                    snprintf(name, sizeof name, "%.*s", l2 < 20 ? l2 : 20, q);
                    set_err(err, err_cap, TR("A unidade \"%s\" não cabe neste campo"), name);
                    return false;
                }
            }
            prev_ident = false;
            continue;
        }
        char buf[48];
        snprintf(buf, sizeof buf, "*%.17g", f / u.scale);
        puts_(&o, buf);
        p = q + ul;
        // "1m 30cm", "1ft6in": quantities side by side are added
        const char* r = p;
        while (*r == ' ') r++;
        if (number_len(r)) puts_(&o, "+");
        prev_ident = false;
    }
    if (o.overflow) {
        set_err(err, err_cap, "%s", TR("Expressão longa demais"));
        return false;
    }
    return true;
}

bool num_expr_eval(const char* text, NumUnit u, float frame, double* value, char* err, size_t err_cap) {
    char expanded[512];
    if (!num_expr_units(text, u, expanded, sizeof expanded, err, err_cap)) return false;
    // nothing but spaces: no value
    const char* p = expanded;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) {
        set_err(err, err_cap, "%s", TR("Expressão vazia"));
        return false;
    }
    DriverExpr e;
    char msg[160];
    if (!driver_expr_compile(expanded, NULL, 0, &e, msg, (int)sizeof msg)) {
        set_err(err, err_cap, "%s", msg);
        return false;
    }
    bool ok = true;
    float v = driver_expr_eval(&e, NULL, frame, &ok);
    if (!ok || !isfinite(v)) {
        set_err(err, err_cap, "%s", TR("Conta inválida (divisão por zero ou fora do domínio)"));
        return false;
    }
    *value = (double)v;
    return true;
}

bool num_expr_is_driver(const char* text, const char** expr) {
    if (!text) return false;
    while (*text == ' ' || *text == '\t') text++;
    if (*text != '#') return false;
    text++;
    while (*text == ' ' || *text == '\t') text++;
    if (expr) *expr = text;
    return true;
}
