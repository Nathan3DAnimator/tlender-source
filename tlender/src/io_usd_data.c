// USD layers in memory (io_usd_internal.h): the arena, typed values, prims and properties, reading a file of any kind,
// the usdz package, composing a stage and resolving asset paths.
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "io_usd_internal.h"
#include "platform.h"

#ifdef _WIN32
// The few Win32 calls used here (windows.h clashes with names of the scene headers)
__declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int cp, unsigned long flags, const char* s, int n,
                                                         wchar_t* w, int wn);
__declspec(dllimport) int __stdcall CreateDirectoryW(const wchar_t* path, void* security);
__declspec(dllimport) unsigned long __stdcall GetFileAttributesW(const wchar_t* path);
#define CP_UTF8 65001
#define INVALID_FILE_ATTRIBUTES ((unsigned long)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#else
#include <sys/stat.h>
#endif

// --- Arena ---------------------------------------------------------------------------------------------------------

typedef struct UsdBlock {
    struct UsdBlock* next;
    size_t size;
} UsdBlock;

#define UA_CHUNK (256u * 1024u)
#define UA_BIG (64u * 1024u)

void* ua_alloc_raw(UsdArena* a, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (n >= UA_BIG) {
        if (a->big_count >= a->big_cap) {
            int cap = a->big_cap ? a->big_cap * 2 : 32;
            void** b = realloc(a->big, sizeof *b * (size_t)cap);
            if (!b) return NULL;
            a->big = b;
            a->big_cap = cap;
        }
        void* p = malloc(n);
        if (p) a->big[a->big_count++] = p;
        return p;
    }
    if (n > a->left) {
        UsdBlock* b = malloc(sizeof(UsdBlock) + 16 + UA_CHUNK);
        if (!b) return NULL;
        b->next = a->blocks;
        b->size = UA_CHUNK;
        a->blocks = b;
        uintptr_t start = ((uintptr_t)(b + 1) + 15) & ~(uintptr_t)15;
        a->cur = (char*)start;
        a->left = UA_CHUNK;
    }
    void* p = a->cur;
    a->cur += n;
    a->left -= n;
    return p;
}

void* ua_alloc(UsdArena* a, size_t n) {
    void* p = ua_alloc_raw(a, n ? n : 1);
    if (p) memset(p, 0, n ? n : 1);
    return p;
}

char* ua_strndup(UsdArena* a, const char* s, size_t n) {
    char* d = ua_alloc_raw(a, n + 1);
    if (!d) return NULL;
    memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

char* ua_strdup(UsdArena* a, const char* s) { return ua_strndup(a, s ? s : "", s ? strlen(s) : 0); }

void ua_free(UsdArena* a) {
    for (UsdBlock* b = a->blocks; b;) {
        UsdBlock* n = b->next;
        free(b);
        b = n;
    }
    for (int i = 0; i < a->big_count; i++) free(a->big[i]);
    free(a->big);
    memset(a, 0, sizeof *a);
}

// --- Half floats ---------------------------------------------------------------------------------------------------

float usd_half_to_float(uint16_t h) {
    uint32_t s = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 0x1f, m = h & 0x3ff, bits;
    if (e == 0) {
        if (m == 0) bits = s;
        else { // subnormal
            e = 127 - 15 + 1;
            while (!(m & 0x400)) {
                m <<= 1;
                e--;
            }
            m &= 0x3ff;
            bits = s | (e << 23) | (m << 13);
        }
    } else if (e == 31) bits = s | 0x7f800000u | (m << 13);
    else bits = s | ((e + 127 - 15) << 23) | (m << 13);
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

uint16_t usd_float_to_half(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t s = (x >> 16) & 0x8000;
    int e = (int)((x >> 23) & 0xff) - 127 + 15;
    uint32_t m = x & 0x7fffff;
    if (((x >> 23) & 0xff) == 0xff) return (uint16_t)(s | 0x7c00 | (m ? 0x200 : 0));
    if (e >= 31) return (uint16_t)(s | 0x7c00);
    if (e <= 0) {
        if (e < -10) return (uint16_t)s;
        m |= 0x800000;
        uint32_t shift = (uint32_t)(14 - e);
        uint32_t hm = m >> shift, rem = m & ((1u << shift) - 1), half = 1u << (shift - 1);
        if (rem > half || (rem == half && (hm & 1))) hm++;
        return (uint16_t)(s | hm);
    }
    uint32_t hm = m >> 13, rem = m & 0x1fff;
    uint32_t h = s | ((uint32_t)e << 10) | hm;
    if (rem > 0x1000 || (rem == 0x1000 && (hm & 1))) h++; // round to nearest even (may carry into the exponent)
    return (uint16_t)h;
}

// --- Types ---------------------------------------------------------------------------------------------------------

int usd_type_comps(int t) {
    switch (t) {
    case UT_MATRIX2D: return 4;
    case UT_MATRIX3D: return 9;
    case UT_MATRIX4D: return 16;
    case UT_QUATD: case UT_QUATF: case UT_QUATH: return 4;
    case UT_VEC2D: case UT_VEC2F: case UT_VEC2H: case UT_VEC2I: return 2;
    case UT_VEC3D: case UT_VEC3F: case UT_VEC3H: case UT_VEC3I: return 3;
    case UT_VEC4D: case UT_VEC4F: case UT_VEC4H: case UT_VEC4I: return 4;
    default: return 1;
    }
}

bool usd_type_is_float(int t) {
    return t == UT_HALF || t == UT_FLOAT || t == UT_QUATF || t == UT_QUATH || t == UT_VEC2F || t == UT_VEC2H ||
           t == UT_VEC3F || t == UT_VEC3H || t == UT_VEC4F || t == UT_VEC4H;
}

bool usd_type_is_double(int t) {
    return t == UT_DOUBLE || t == UT_TIMECODE || t == UT_MATRIX2D || t == UT_MATRIX3D || t == UT_MATRIX4D ||
           t == UT_QUATD || t == UT_VEC2D || t == UT_VEC3D || t == UT_VEC4D;
}

bool usd_type_is_int(int t) {
    return t == UT_BOOL || t == UT_UCHAR || t == UT_INT || t == UT_UINT || t == UT_INT64 || t == UT_UINT64 ||
           t == UT_VEC2I || t == UT_VEC3I || t == UT_VEC4I || t == UT_SPECIFIER || t == UT_VARIABILITY ||
           t == UT_PERMISSION;
}

bool usd_type_is_string(int t) { return t == UT_STRING || t == UT_TOKEN || t == UT_ASSET || t == UT_PATH; }

int usd_type_storage(int t) {
    if (t == UT_BOOL || t == UT_UCHAR) return 1;
    if (t == UT_INT64 || t == UT_UINT64) return 8;
    if (usd_type_is_double(t)) return 8;
    if (usd_type_is_string(t)) return (int)sizeof(char*);
    if (t == UT_REFERENCE_LISTOP || t == UT_PAYLOAD || t == UT_PAYLOAD_LISTOP) return (int)sizeof(UsdRef);
    if (t == UT_DICT || t == UT_VARIANT_SELECTION) return (int)sizeof(UsdDict);
    return 4;
}

static const struct { const char* name; int type; } TYPE_NAMES[] = {
    { "bool", UT_BOOL },         { "uchar", UT_UCHAR },        { "int", UT_INT },             { "uint", UT_UINT },
    { "int64", UT_INT64 },       { "uint64", UT_UINT64 },      { "half", UT_HALF },           { "float", UT_FLOAT },
    { "double", UT_DOUBLE },     { "timecode", UT_TIMECODE },  { "string", UT_STRING },       { "token", UT_TOKEN },
    { "asset", UT_ASSET },       { "int2", UT_VEC2I },         { "int3", UT_VEC3I },          { "int4", UT_VEC4I },
    { "half2", UT_VEC2H },       { "half3", UT_VEC3H },        { "half4", UT_VEC4H },         { "float2", UT_VEC2F },
    { "float3", UT_VEC3F },      { "float4", UT_VEC4F },       { "double2", UT_VEC2D },       { "double3", UT_VEC3D },
    { "double4", UT_VEC4D },     { "point3h", UT_VEC3H },      { "point3f", UT_VEC3F },       { "point3d", UT_VEC3D },
    { "normal3h", UT_VEC3H },    { "normal3f", UT_VEC3F },     { "normal3d", UT_VEC3D },      { "vector3h", UT_VEC3H },
    { "vector3f", UT_VEC3F },    { "vector3d", UT_VEC3D },     { "color3h", UT_VEC3H },       { "color3f", UT_VEC3F },
    { "color3d", UT_VEC3D },     { "color4h", UT_VEC4H },      { "color4f", UT_VEC4F },       { "color4d", UT_VEC4D },
    { "texCoord2h", UT_VEC2H },  { "texCoord2f", UT_VEC2F },   { "texCoord2d", UT_VEC2D },    { "texCoord3h", UT_VEC3H },
    { "texCoord3f", UT_VEC3F },  { "texCoord3d", UT_VEC3D },   { "quath", UT_QUATH },         { "quatf", UT_QUATF },
    { "quatd", UT_QUATD },       { "matrix2d", UT_MATRIX2D },  { "matrix3d", UT_MATRIX3D },   { "matrix4d", UT_MATRIX4D },
    { "frame4d", UT_MATRIX4D },  { "dictionary", UT_DICT },    { "pathExpression", UT_STRING }, { "opaque", UT_NONE },
    { "group", UT_NONE },
};

bool usd_type_from_name(const char* name, int* type, bool* array) {
    size_t n = strlen(name);
    bool arr = n > 2 && name[n - 2] == '[' && name[n - 1] == ']';
    if (arr) n -= 2;
    for (size_t i = 0; i < sizeof TYPE_NAMES / sizeof TYPE_NAMES[0]; i++)
        if (strlen(TYPE_NAMES[i].name) == n && strncmp(TYPE_NAMES[i].name, name, n) == 0) {
            *type = TYPE_NAMES[i].type;
            *array = arr;
            return true;
        }
    return false;
}

const char* usd_type_name(int type) {
    for (size_t i = 0; i < sizeof TYPE_NAMES / sizeof TYPE_NAMES[0]; i++)
        if (TYPE_NAMES[i].type == type) return TYPE_NAMES[i].name;
    return "token";
}

// --- Values --------------------------------------------------------------------------------------------------------

int usd_value_elems(const UsdValue* v) { return v && v->type && v->type != UT_VALUE_BLOCK ? (int)v->n : 0; }

bool usd_value_is_num(const UsdValue* v) {
    return v && v->p && (usd_type_is_float(v->type) || usd_type_is_double(v->type) || usd_type_is_int(v->type));
}

static double comp_at(const UsdValue* v, size_t i) {
    int t = v->type;
    if (usd_type_is_float(t)) return ((const float*)v->p)[i];
    if (usd_type_is_double(t)) return ((const double*)v->p)[i];
    if (t == UT_BOOL || t == UT_UCHAR) return ((const uint8_t*)v->p)[i];
    if (t == UT_INT64) return (double)((const int64_t*)v->p)[i];
    if (t == UT_UINT64) return (double)((const uint64_t*)v->p)[i];
    if (t == UT_UINT) return ((const uint32_t*)v->p)[i];
    return ((const int32_t*)v->p)[i];
}

int usd_value_floats(const UsdValue* v, float* out, int count) {
    if (!usd_value_is_num(v)) return 0;
    size_t total = (size_t)v->n * (size_t)usd_type_comps(v->type);
    int n = total < (size_t)count ? (int)total : count;
    if (usd_type_is_float(v->type)) memcpy(out, v->p, sizeof(float) * (size_t)n);
    else
        for (int i = 0; i < n; i++) out[i] = (float)comp_at(v, (size_t)i);
    return n;
}

int usd_value_doubles(const UsdValue* v, double* out, int count) {
    if (!usd_value_is_num(v)) return 0;
    size_t total = (size_t)v->n * (size_t)usd_type_comps(v->type);
    int n = total < (size_t)count ? (int)total : count;
    for (int i = 0; i < n; i++) out[i] = comp_at(v, (size_t)i);
    return n;
}

int usd_value_ints(const UsdValue* v, int* out, int count) {
    if (!usd_value_is_num(v)) return 0;
    size_t total = (size_t)v->n * (size_t)usd_type_comps(v->type);
    int n = total < (size_t)count ? (int)total : count;
    if (v->type == UT_INT || v->type == UT_UINT || v->type == UT_VEC2I || v->type == UT_VEC3I || v->type == UT_VEC4I)
        memcpy(out, v->p, sizeof(int) * (size_t)n);
    else
        for (int i = 0; i < n; i++) out[i] = (int)comp_at(v, (size_t)i);
    return n;
}

double usd_value_double(const UsdValue* v, double def) {
    if (!usd_value_is_num(v) || v->n == 0) return def;
    return comp_at(v, 0);
}

const char* usd_value_str(const UsdValue* v, int i) {
    if (!v || !v->p || !usd_type_is_string(v->type) || i < 0 || (uint32_t)i >= v->n) return NULL;
    return ((const char* const*)v->p)[i];
}

UsdValue usd_v_array(UsdArena* a, int type, const void* data, uint32_t n) {
    UsdValue v = { (uint16_t)type, true, n, NULL };
    size_t bytes = (size_t)n * (size_t)usd_type_comps(type) * (size_t)usd_type_storage(type);
    v.p = ua_alloc_raw(a, bytes ? bytes : 1);
    if (v.p && bytes) memcpy(v.p, data, bytes);
    return v;
}

UsdValue usd_v_array_ref(int type, void* data, uint32_t n) {
    UsdValue v = { (uint16_t)type, true, n, data };
    return v;
}

UsdValue usd_v_float(UsdArena* a, int type, const float* comps) {
    UsdValue v = usd_v_array(a, type, comps, 1);
    v.array = false;
    return v;
}

UsdValue usd_v_double(UsdArena* a, int type, const double* comps) {
    UsdValue v = usd_v_array(a, type, comps, 1);
    v.array = false;
    return v;
}

UsdValue usd_v_int(UsdArena* a, int type, const int* comps) {
    UsdValue v = usd_v_array(a, type, comps, 1);
    v.array = false;
    return v;
}

UsdValue usd_v_bool(UsdArena* a, bool b) {
    uint8_t x = b;
    UsdValue v = usd_v_array(a, UT_BOOL, &x, 1);
    v.array = false;
    return v;
}

UsdValue usd_v_str(UsdArena* a, int type, const char* s) {
    const char* d = ua_strdup(a, s);
    UsdValue v = usd_v_array(a, type, &d, 1);
    v.array = false;
    return v;
}

UsdValue usd_v_strs(UsdArena* a, int type, const char* const* s, uint32_t n) {
    UsdValue v = { (uint16_t)type, true, n, ua_alloc(a, sizeof(char*) * (n ? n : 1)) };
    if (v.p)
        for (uint32_t i = 0; i < n; i++) ((const char**)v.p)[i] = ua_strdup(a, s[i]);
    return v;
}

// --- Tree ----------------------------------------------------------------------------------------------------------

static bool grow(UsdArena* a, void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int c = *cap ? *cap * 2 : 4;
    while (c < need) c *= 2;
    void* q = ua_alloc_raw(a, elem * (size_t)c);
    if (!q) return false;
    if (*p && *cap) memcpy(q, *p, elem * (size_t)*cap);
    *p = q;
    *cap = c;
    return true;
}

UsdPrim* usd_new_prim(UsdArena* a, UsdPrim* parent, const char* name, const char* type_name, int spec) {
    UsdPrim* p = ua_alloc(a, sizeof *p);
    if (!p) return NULL;
    p->name = ua_strdup(a, name);
    p->type_name = ua_strdup(a, type_name ? type_name : "");
    p->spec = (uint8_t)spec;
    p->defined = spec == USD_SPEC_DEF;
    p->active = true;
    p->parent = parent;
    p->obj = -1;
    if (parent) {
        if (!grow(a, (void**)&parent->kids, &parent->kcap, parent->nkids + 1, sizeof(UsdPrim*))) return NULL;
        parent->kids[parent->nkids++] = p;
        p->layer = parent->layer;
    }
    return p;
}

UsdPrim* usd_child(const UsdPrim* p, const char* name) {
    for (int i = 0; p && i < p->nkids; i++)
        if (strcmp(p->kids[i]->name, name) == 0) return p->kids[i];
    return NULL;
}

UsdProp* usd_prop(const UsdPrim* p, const char* name) {
    for (int i = 0; p && i < p->nprops; i++)
        if (strcmp(p->props[i]->name, name) == 0) return p->props[i];
    return NULL;
}

UsdProp* usd_add_prop(UsdArena* a, UsdPrim* p, const char* name) {
    UsdProp* pr = usd_prop(p, name);
    if (pr) return pr;
    if (!grow(a, (void**)&p->props, &p->pcap, p->nprops + 1, sizeof(UsdProp*))) return NULL;
    pr = ua_alloc(a, sizeof *pr);
    if (!pr) return NULL;
    pr->name = ua_strdup(a, name);
    pr->layer = p->layer;
    p->props[p->nprops++] = pr;
    return pr;
}

bool usd_has_api(const UsdPrim* p, const char* api) {
    for (int i = 0; i < p->napi; i++)
        if (strcmp(p->api[i], api) == 0) return true;
    return false;
}

bool usd_add_api(UsdArena* a, UsdPrim* p, const char* api) {
    if (usd_has_api(p, api)) return true;
    const char** n = ua_alloc_raw(a, sizeof(char*) * (size_t)(p->napi + 1));
    if (!n) return false;
    if (p->napi) memcpy(n, p->api, sizeof(char*) * (size_t)p->napi);
    n[p->napi++] = ua_strdup(a, api);
    p->api = n;
    return true;
}

void usd_add_target(UsdArena* a, UsdProp* pr, const char* path) {
    const char** n = ua_alloc_raw(a, sizeof(char*) * (size_t)(pr->ntargets + 1));
    if (!n) return;
    if (pr->ntargets) memcpy(n, pr->targets, sizeof(char*) * (size_t)pr->ntargets);
    n[pr->ntargets++] = ua_strdup(a, path);
    pr->targets = n;
    pr->has_targets = true;
}

void usd_add_sample(UsdArena* a, UsdProp* pr, double t, UsdValue v) {
    // Samples arrive in order almost always: appended, the arrays doubled when full
    int n = pr->nsamples;
    if (n >= pr->scap) {
        int nc = pr->scap ? pr->scap * 2 : 8;
        double* times = ua_alloc_raw(a, sizeof(double) * (size_t)nc);
        UsdValue* vals = ua_alloc_raw(a, sizeof(UsdValue) * (size_t)nc);
        if (!times || !vals) return;
        if (n) {
            memcpy(times, pr->times, sizeof(double) * (size_t)n);
            memcpy(vals, pr->samples, sizeof(UsdValue) * (size_t)n);
        }
        pr->times = times;
        pr->samples = vals;
        pr->scap = nc;
    }
    int i = n;
    while (i > 0 && pr->times[i - 1] > t) i--;
    if (i > 0 && pr->times[i - 1] == t) {
        pr->samples[i - 1] = v;
        return;
    }
    memmove(pr->times + i + 1, pr->times + i, sizeof(double) * (size_t)(n - i));
    memmove(pr->samples + i + 1, pr->samples + i, sizeof(UsdValue) * (size_t)(n - i));
    pr->times[i] = t;
    pr->samples[i] = v;
    pr->nsamples = n + 1;
}

UsdVariantSet* usd_vset(UsdArena* a, UsdPrim* p, const char* name, bool create) {
    for (int i = 0; i < p->nvsets; i++)
        if (strcmp(p->vsets[i].name, name) == 0) return &p->vsets[i];
    if (!create) return NULL;
    UsdVariantSet* n = ua_alloc(a, sizeof *n * (size_t)(p->nvsets + 1));
    if (!n) return NULL;
    if (p->nvsets) memcpy(n, p->vsets, sizeof *n * (size_t)p->nvsets);
    p->vsets = n;
    UsdVariantSet* vs = &p->vsets[p->nvsets++];
    vs->name = ua_strdup(a, name);
    return vs;
}

UsdPrim* usd_variant(UsdArena* a, UsdVariantSet* vs, const char* name, bool create) {
    for (int i = 0; i < vs->n; i++)
        if (strcmp(vs->variants[i]->name, name) == 0) return vs->variants[i];
    if (!create || !grow(a, (void**)&vs->variants, &vs->cap, vs->n + 1, sizeof(UsdPrim*))) return NULL;
    UsdPrim* v = usd_new_prim(a, NULL, name, "", USD_SPEC_OVER);
    if (!v) return NULL;
    v->is_variant = true;
    vs->variants[vs->n++] = v;
    return v;
}

void usd_set_vsel(UsdArena* a, UsdPrim* p, const char* set, const char* sel) {
    for (int i = 0; i < p->nvsel; i++)
        if (strcmp(p->vsel_set[i], set) == 0) return; // the first (strongest) selection stays
    const char** s = ua_alloc_raw(a, sizeof(char*) * (size_t)(p->nvsel + 1));
    const char** v = ua_alloc_raw(a, sizeof(char*) * (size_t)(p->nvsel + 1));
    if (!s || !v) return;
    if (p->nvsel) {
        memcpy(s, p->vsel_set, sizeof(char*) * (size_t)p->nvsel);
        memcpy(v, p->vsel_val, sizeof(char*) * (size_t)p->nvsel);
    }
    s[p->nvsel] = ua_strdup(a, set);
    v[p->nvsel] = ua_strdup(a, sel);
    p->vsel_set = s;
    p->vsel_val = v;
    p->nvsel++;
}

void usd_add_meta(UsdArena* a, UsdPrim* p, const char* key, UsdValue v) {
    for (int i = 0; i < p->nmeta; i++)
        if (strcmp(p->meta[i].key, key) == 0) return;
    UsdMeta* m = ua_alloc_raw(a, sizeof *m * (size_t)(p->nmeta + 1));
    if (!m) return;
    if (p->nmeta) memcpy(m, p->meta, sizeof *m * (size_t)p->nmeta);
    m[p->nmeta].key = ua_strdup(a, key);
    m[p->nmeta].v = v;
    p->meta = m;
    p->nmeta++;
}

const UsdMeta* usd_meta(const UsdPrim* p, const char* key) {
    for (int i = 0; i < p->nmeta; i++)
        if (strcmp(p->meta[i].key, key) == 0) return &p->meta[i];
    return NULL;
}

// --- Stage, files --------------------------------------------------------------------------------------------------

void usd_stage_init(UsdStage* st) { memset(st, 0, sizeof *st); }

void usd_stage_free(UsdStage* st) {
    ua_free(&st->arena);
    free(st->layers);
    free(st->zips);
    memset(st, 0, sizeof *st);
}

static bool is_sep(char c) { return c == '/' || c == '\\'; }

// Joins a folder and a relative path, folding "./" and "../" (forward slashes in the result).
static void join_path(const char* dir, const char* rel, char* out, size_t cap) {
    char buf[2048];
    if (!dir || !dir[0] || is_sep(rel[0]) || (isalpha((unsigned char)rel[0]) && rel[1] == ':'))
        snprintf(buf, sizeof buf, "%s", rel);
    else snprintf(buf, sizeof buf, "%s/%s", dir, rel);
    // Fold the segments
    char* seg[256];
    int nseg = 0;
    char prefix[8] = "";
    char* p = buf;
    if (isalpha((unsigned char)p[0]) && p[1] == ':') {
        snprintf(prefix, sizeof prefix, "%c:", p[0]);
        p += 2;
    }
    bool abs = is_sep(*p);
    for (char* c = p; *c; c++)
        if (*c == '\\') *c = '/';
    char* tok = p;
    while (*tok) {
        while (*tok == '/') tok++;
        if (!*tok) break;
        char* end = tok;
        while (*end && *end != '/') end++;
        char save = *end;
        *end = '\0';
        if (strcmp(tok, ".") == 0) {
        } else if (strcmp(tok, "..") == 0 && nseg > 0 && strcmp(seg[nseg - 1], "..") != 0) nseg--;
        else if (nseg < 256) seg[nseg++] = tok;
        if (!save) break;
        tok = end + 1;
    }
    size_t n = (size_t)snprintf(out, cap, "%s%s", prefix, abs ? "/" : "");
    for (int i = 0; i < nseg && n < cap; i++) n += (size_t)snprintf(out + n, cap - n, "%s%s", i ? "/" : "", seg[i]);
}

static void dirname_of(const char* path, char* out, size_t cap) {
    snprintf(out, cap, "%s", path);
    char* last = NULL;
    for (char* c = out; *c; c++)
        if (is_sep(*c)) last = c;
    if (last) *last = '\0';
    else out[0] = '\0';
}

static bool read_file(UsdArena* a, const char* path, uint8_t** data, size_t* size) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
#ifdef _WIN32
    _fseeki64(f, 0, SEEK_END);
    long long n = _ftelli64(f);
#else
    fseeko(f, 0, SEEK_END);
    long long n = (long long)ftello(f);
#endif
    fseek(f, 0, SEEK_SET);
    if (n < 0) {
        fclose(f);
        return false;
    }
    uint8_t* buf = ua_alloc_raw(a, (size_t)n + 1);
    if (!buf) {
        fclose(f);
        return false;
    }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    *data = buf;
    *size = got;
    return true;
}

UsdLayer* usd_new_layer(UsdStage* st, const char* path) {
    UsdLayer* l = ua_alloc(&st->arena, sizeof *l);
    if (!l) return NULL;
    snprintf(l->path, sizeof l->path, "%s", path ? path : "");
    dirname_of(l->path, l->dir, sizeof l->dir);
    l->root = usd_new_prim(&st->arena, NULL, "", "", USD_SPEC_DEF);
    if (!l->root) return NULL;
    l->root->layer = l;
    l->mpu = 0.01;
    l->tcps = l->fps = 24.0;
    return l;
}

static bool parse_layer_data(UsdStage* st, UsdLayer* l, const uint8_t* data, size_t size) {
    if (size >= 8 && memcmp(data, "PXR-USDC", 8) == 0) {
        l->crate = true;
        return usdc_parse(st, l, data, size);
    }
    size_t i = 0;
    if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) i = 3; // UTF-8 BOM
    if (size - i >= 5 && memcmp(data + i, "#usda", 5) == 0) return usda_parse(st, l, (const char*)data, size);
    snprintf(st->err, sizeof st->err, "not a USD layer");
    return false;
}

static void merge_prim(UsdStage* st, UsdPrim* dst, const UsdPrim* src, const char* from, const char* to);

const UsdZipEntry* usd_zip_find(const UsdZip* z, const char* name) {
    for (int i = 0; i < z->count; i++) {
        const char* a = z->entries[i].name;
        const char* b = name;
        while (*a && *b && (*a == *b || (is_sep(*a) && is_sep(*b)))) a++, b++;
        if (!*a && !*b) return &z->entries[i];
    }
    return NULL;
}

static uint32_t rd16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t* p) { return rd16(p) | rd16(p + 2) << 16; }
static uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }

bool usd_zip_open(UsdZip* z, UsdArena* a, const uint8_t* data, size_t size) {
    memset(z, 0, sizeof *z);
    z->data = data;
    z->size = size;
    if (size < 22) return false;
    size_t eocd = (size_t)-1;
    size_t lo = size > 65557 ? size - 65557 : 0;
    for (size_t i = size - 22 + 1; i-- > lo;)
        if (rd32(data + i) == 0x06054b50) {
            eocd = i;
            break;
        }
    if (eocd == (size_t)-1) return false;
    uint64_t count = rd16(data + eocd + 10), cd_size = rd32(data + eocd + 12), cd_off = rd32(data + eocd + 16);
    if ((count == 0xffff || cd_off == 0xffffffffu) && eocd >= 20 && rd32(data + eocd - 20) == 0x07064b50) {
        uint64_t z64 = rd64(data + eocd - 20 + 8);
        if (z64 + 56 <= size && rd32(data + z64) == 0x06064b50) {
            count = rd64(data + z64 + 32);
            cd_size = rd64(data + z64 + 40);
            cd_off = rd64(data + z64 + 48);
        }
    }
    if (cd_off + cd_size > size || count > 1000000) return false;
    z->entries = ua_alloc(a, sizeof *z->entries * (size_t)(count ? count : 1));
    if (!z->entries) return false;
    size_t p = (size_t)cd_off;
    for (uint64_t i = 0; i < count; i++) {
        if (p + 46 > size || rd32(data + p) != 0x02014b50) return false;
        uint32_t method = rd16(data + p + 10);
        uint64_t csize = rd32(data + p + 20), usize = rd32(data + p + 24);
        uint32_t nlen = rd16(data + p + 28), elen = rd16(data + p + 30), clen = rd16(data + p + 32);
        uint64_t loff = rd32(data + p + 42);
        if (p + 46 + nlen + elen > size) return false;
        // Zip64 extra field: the sizes and offset that did not fit
        const uint8_t* ex = data + p + 46 + nlen;
        for (uint32_t k = 0; k + 4 <= elen;) {
            uint32_t id = rd16(ex + k), len = rd16(ex + k + 2);
            if (id == 1) {
                uint32_t o = k + 4;
                if (usize == 0xffffffffu && o + 8 <= k + 4 + len) usize = rd64(ex + o), o += 8;
                if (csize == 0xffffffffu && o + 8 <= k + 4 + len) csize = rd64(ex + o), o += 8;
                if (loff == 0xffffffffu && o + 8 <= k + 4 + len) loff = rd64(ex + o);
            }
            k += 4 + len;
        }
        if (loff + 30 > size || rd32(data + loff) != 0x04034b50) return false;
        size_t doff = (size_t)loff + 30 + rd16(data + loff + 26) + rd16(data + loff + 28);
        if (method != 0 || csize != usize || doff + csize > size) {
            p += 46 + nlen + elen + clen;
            continue; // compressed entries are not valid in a usdz: left out
        }
        UsdZipEntry* e = &z->entries[z->count++];
        e->name = ua_strndup(a, (const char*)data + p + 46, nlen);
        e->offset = doff;
        e->size = (size_t)csize;
        p += 46 + nlen + elen + clen;
    }
    return z->count > 0;
}

static bool has_usd_ext(const char* name) {
    const char* dot = strrchr(name, '.');
    return dot && (strcmp(dot, ".usd") == 0 || strcmp(dot, ".usda") == 0 || strcmp(dot, ".usdc") == 0);
}

static UsdLayer* find_layer(UsdStage* st, const char* key) {
    for (int i = 0; i < st->nlayers; i++)
        if (strcmp(st->layers[i]->path, key) == 0) return st->layers[i];
    return NULL;
}

static bool add_layer(UsdStage* st, UsdLayer* l) {
    if (st->nlayers >= st->lcap) {
        int cap = st->lcap ? st->lcap * 2 : 8;
        UsdLayer** n = realloc(st->layers, sizeof *n * (size_t)cap);
        if (!n) return false;
        st->layers = n;
        st->lcap = cap;
    }
    st->layers[st->nlayers++] = l;
    return true;
}

static UsdLayer* layer_from_zip(UsdStage* st, const UsdZip* z, const UsdZipEntry* e) {
    char key[1100];
    snprintf(key, sizeof key, "%s[%s]", z->path, e->name);
    UsdLayer* l = find_layer(st, key);
    if (l) return l;
    l = usd_new_layer(st, key);
    if (!l) return NULL;
    l->zip = z;
    dirname_of(e->name, l->dir, sizeof l->dir);
    if (!add_layer(st, l) || !parse_layer_data(st, l, z->data + e->offset, e->size)) return NULL;
    return l;
}

static void compose_sublayers(UsdStage* st, UsdLayer* l);

UsdLayer* usd_load_layer(UsdStage* st, const char* path, const UsdLayer* from) {
    if (st->depth > 32) {
        snprintf(st->err, sizeof st->err, "layers nested too deep");
        return NULL;
    }
    // A layer in the same package first
    if (from && from->zip) {
        char inner[1024];
        join_path(from->dir, path, inner, sizeof inner);
        const UsdZipEntry* e = usd_zip_find(from->zip, inner);
        if (e) {
            UsdLayer* l = layer_from_zip(st, from->zip, e);
            if (l) compose_sublayers(st, l);
            return l;
        }
    }
    char full[1024];
    if (from) {
        char dir[1024];
        if (from->zip) dirname_of(from->zip->path, dir, sizeof dir);
        else snprintf(dir, sizeof dir, "%s", from->dir);
        join_path(dir, path, full, sizeof full);
    } else join_path("", path, full, sizeof full);
    UsdLayer* l = find_layer(st, full);
    if (l) return l;
    uint8_t* data;
    size_t size;
    if (!read_file(&st->arena, full, &data, &size)) {
        snprintf(st->err, sizeof st->err, "cannot read %s", full);
        return NULL;
    }
    if (size >= 4 && memcmp(data, "PK\x03\x04", 4) == 0) { // usdz: the first layer of the package is the root
        UsdZip* z = ua_alloc(&st->arena, sizeof *z);
        if (!z || !usd_zip_open(z, &st->arena, data, size)) {
            snprintf(st->err, sizeof st->err, "not a valid usdz package");
            return NULL;
        }
        snprintf(z->path, sizeof z->path, "%s", full);
        for (int i = 0; i < z->count; i++)
            if (has_usd_ext(z->entries[i].name)) {
                l = layer_from_zip(st, z, &z->entries[i]);
                if (l) compose_sublayers(st, l);
                return l;
            }
        snprintf(st->err, sizeof st->err, "no USD layer in the package");
        return NULL;
    }
    l = usd_new_layer(st, full);
    if (!l || !add_layer(st, l) || !parse_layer_data(st, l, data, size)) return NULL;
    compose_sublayers(st, l);
    return l;
}

UsdLayer* usd_load_layer_alone(UsdStage* st, const char* path) {
    char full[1024];
    join_path("", path, full, sizeof full);
    uint8_t* data;
    size_t size;
    if (!read_file(&st->arena, full, &data, &size)) {
        snprintf(st->err, sizeof st->err, "cannot read %s", full);
        return NULL;
    }
    if (size >= 4 && memcmp(data, "PK\x03\x04", 4) == 0) {
        snprintf(st->err, sizeof st->err, "a usdz package");
        return NULL;
    }
    UsdLayer* l = usd_new_layer(st, full);
    if (!l || !add_layer(st, l) || !parse_layer_data(st, l, data, size)) return NULL;
    return l;
}

// The sublayers' opinions under the layer's own (stronger first, as listed); their metadata does not count.
static void compose_sublayers(UsdStage* st, UsdLayer* l) {
    for (int i = 0; i < l->nsub; i++) {
        st->depth++;
        UsdLayer* sub = usd_load_layer(st, l->sublayers[i], l);
        st->depth--;
        if (!sub) {
            st->refs_missing++;
            continue;
        }
        st->sublayers++;
        merge_prim(st, l->root, sub->root, NULL, NULL);
    }
    l->nsub = 0; // merged
}

// --- Composition ---------------------------------------------------------------------------------------------------

static size_t prim_path(const UsdPrim* p, char* out, size_t cap) {
    if (!p || !p->parent) {
        if (cap) out[0] = '\0';
        return 0;
    }
    size_t n = prim_path(p->parent, out, cap);
    n += (size_t)snprintf(out + n, n < cap ? cap - n : 0, "/%s", p->name);
    return n < cap ? n : cap - 1;
}

// A target path of a copied opinion in the destination's namespace (prefix from -> to).
static const char* remap(UsdArena* a, const char* path, const char* from, const char* to) {
    if (!from || !to) return path;
    size_t n = strlen(from);
    if (strncmp(path, from, n) != 0 || (path[n] && path[n] != '/' && path[n] != '.' && path[n] != '[')) return path;
    char buf[2048];
    snprintf(buf, sizeof buf, "%s%s", to, path + n);
    return ua_strdup(a, buf);
}

static void merge_prop(UsdStage* st, UsdProp* d, const UsdProp* s, const char* from, const char* to) {
    UsdArena* a = &st->arena;
    if (!d->type_name && s->type_name) d->type_name = s->type_name;
    if (!d->def.type && !d->nsamples) {
        d->def = s->def;
        d->nsamples = s->nsamples;
        d->times = s->times;
        d->samples = s->samples;
        d->layer = s->layer;
    }
    if (!d->has_targets && s->has_targets) {
        d->has_targets = true;
        d->ntargets = 0;
        d->targets = ua_alloc(a, sizeof(char*) * (size_t)(s->ntargets ? s->ntargets : 1));
        if (d->targets)
            for (int i = 0; i < s->ntargets; i++) d->targets[d->ntargets++] = remap(a, s->targets[i], from, to);
    }
    if (!d->interpolation) d->interpolation = s->interpolation;
    if (!d->color_space) d->color_space = s->color_space;
    if (!d->element_size) d->element_size = s->element_size;
}

static UsdProp* clone_prop(UsdStage* st, const UsdProp* s, const char* from, const char* to) {
    UsdProp* d = ua_alloc(&st->arena, sizeof *d);
    if (!d) return NULL;
    d->name = s->name;
    d->rel = s->rel;
    d->custom = s->custom;
    d->uniform = s->uniform;
    merge_prop(st, d, s, from, to);
    return d;
}

static void append_ref(UsdArena* a, UsdPrim* d, const UsdRef* r, bool payload) {
    for (int i = 0; i < d->nrefs; i++)
        if (d->refs[i].layer == r->layer && strcmp(d->refs[i].asset, r->asset) == 0 &&
            strcmp(d->refs[i].prim, r->prim) == 0)
            return;
    UsdRef* n = ua_alloc_raw(a, sizeof *n * (size_t)(d->nrefs + 1));
    bool* np = ua_alloc_raw(a, sizeof *np * (size_t)(d->nrefs + 1));
    if (!n || !np) return;
    if (d->nrefs) {
        memcpy(n, d->refs, sizeof *n * (size_t)d->nrefs);
        memcpy(np, d->ref_payload, sizeof *np * (size_t)d->nrefs);
    }
    n[d->nrefs] = *r;
    np[d->nrefs] = payload;
    d->refs = n;
    d->ref_payload = np;
    d->nrefs++;
}

// src's opinions under dst's (dst stronger): metadata dst lacks, properties, children (copied), references, variant
// sets and selections. Target paths under `from` move under `to`.
static void merge_prim(UsdStage* st, UsdPrim* d, const UsdPrim* s, const char* from, const char* to) {
    UsdArena* a = &st->arena;
    if (st->depth > 64) return;
    if (!d->type_name[0] && s->type_name[0]) d->type_name = s->type_name;
    if (d->spec == USD_SPEC_OVER && s->spec != USD_SPEC_OVER) d->spec = s->spec;
    d->defined |= s->defined;
    if (!d->has_active && s->has_active) d->active = s->active, d->has_active = true;
    if (!d->has_instanceable && s->has_instanceable) d->instanceable = s->instanceable, d->has_instanceable = true;
    if (!d->kind && s->kind) d->kind = s->kind;
    if (!d->layer) d->layer = s->layer;
    for (int i = 0; i < s->napi; i++) usd_add_api(a, d, s->api[i]);
    for (int i = 0; i < s->nmeta; i++) usd_add_meta(a, d, s->meta[i].key, s->meta[i].v);
    for (int i = 0; i < s->nrefs; i++) append_ref(a, d, &s->refs[i], s->ref_payload[i]);
    if (s->ninherits) {
        const char** n = ua_alloc_raw(a, sizeof(char*) * (size_t)(d->ninherits + s->ninherits));
        if (n) {
            if (d->ninherits) memcpy(n, d->inherits, sizeof(char*) * (size_t)d->ninherits);
            for (int i = 0; i < s->ninherits; i++) n[d->ninherits + i] = remap(a, s->inherits[i], from, to);
            d->inherits = n;
            d->ninherits += s->ninherits;
        }
    }
    for (int i = 0; i < s->nvsel; i++) usd_set_vsel(a, d, s->vsel_set[i], s->vsel_val[i]);
    for (int i = 0; i < s->nvsets; i++) {
        UsdVariantSet* dv = usd_vset(a, d, s->vsets[i].name, true);
        if (!dv) continue;
        for (int k = 0; k < s->vsets[i].n; k++) {
            UsdPrim* sv = s->vsets[i].variants[k];
            UsdPrim* v = usd_variant(a, dv, sv->name, true);
            if (v) {
                st->depth++;
                merge_prim(st, v, sv, from, to);
                st->depth--;
            }
        }
    }
    for (int i = 0; i < s->nprops; i++) {
        UsdProp* dp = usd_prop(d, s->props[i]->name);
        if (dp) merge_prop(st, dp, s->props[i], from, to);
        else {
            UsdProp* c = clone_prop(st, s->props[i], from, to);
            if (c && grow(a, (void**)&d->props, &d->pcap, d->nprops + 1, sizeof(UsdProp*))) d->props[d->nprops++] = c;
        }
    }
    // Children: a weaker opinion's new names go right after its previous name that the stronger has (USD composes
    // the name order from the weakest layer up, the stronger's new names after)
    int after = -1; // index in d of the last weak child seen
    for (int i = 0; i < s->nkids; i++) {
        const UsdPrim* sk = s->kids[i];
        UsdPrim* dk = NULL;
        int at = -1;
        for (int k = 0; k < d->nkids; k++)
            if (strcmp(d->kids[k]->name, sk->name) == 0) {
                dk = d->kids[k];
                at = k;
                break;
            }
        if (!dk) {
            dk = usd_new_prim(a, d, sk->name, "", USD_SPEC_OVER); // appended
            if (!dk) continue;
            dk->defined = false;
            dk->layer = sk->layer;
            int pos = after + 1;
            memmove(d->kids + pos + 1, d->kids + pos, sizeof(UsdPrim*) * (size_t)(d->nkids - 1 - pos));
            d->kids[pos] = dk;
            at = pos;
        }
        after = at;
        st->depth++;
        merge_prim(st, dk, sk, from, to);
        st->depth--;
    }
}

static UsdPrim* find_in(UsdPrim* root, const char* path) {
    UsdPrim* p = root;
    const char* c = path;
    while (*c == '/') c++;
    while (*c && p) {
        const char* end = c;
        while (*end && *end != '/' && *end != '.' && *end != '{') end++;
        char name[256];
        size_t n = (size_t)(end - c) < sizeof name - 1 ? (size_t)(end - c) : sizeof name - 1;
        memcpy(name, c, n);
        name[n] = '\0';
        p = usd_child(p, name);
        if (*end == '{') { // a variant selection in the path: skipped (the variant is merged into the prim)
            while (*end && *end != '}') end++;
            if (*end) end++;
        }
        if (*end == '.') break;
        c = end;
        while (*c == '/') c++;
    }
    return p;
}

UsdPrim* usd_find_prim(UsdStage* st, UsdPrim* root, const char* path) {
    (void)st;
    return find_in(root, path);
}

// The prim a reference names in its layer (the defaultPrim, else the first root prim, as USD does for references
// without a prim path to a layer without defaultPrim it errors; we take the first).
static UsdPrim* ref_target(UsdStage* st, UsdPrim* at, const UsdRef* r, char* src_path, size_t cap) {
    const UsdLayer* layer = r->layer;
    UsdPrim* root = NULL;
    if (r->asset[0]) {
        st->depth++;
        UsdLayer* l = usd_load_layer(st, r->asset, layer);
        st->depth--;
        if (!l) return NULL;
        root = l->root;
        if (r->prim[0]) {
            snprintf(src_path, cap, "%s", r->prim);
            return find_in(root, r->prim);
        }
        UsdPrim* p = l->default_prim ? usd_child(root, l->default_prim) : NULL;
        if (!p && root->nkids) p = root->kids[0];
        if (p) snprintf(src_path, cap, "/%s", p->name);
        return p;
    }
    // Internal: the prim of the same layer stack (the composed tree of the stage when the layer is the root's)
    if (!r->prim[0]) return NULL;
    snprintf(src_path, cap, "%s", r->prim);
    if (layer == st->root_layer || !layer) {
        UsdPrim* p = find_in(st->root, r->prim);
        return p == at ? NULL : p;
    }
    return find_in(layer->root, r->prim);
}

static bool is_ancestor(const UsdPrim* a, const UsdPrim* p) {
    for (; p; p = p->parent)
        if (p == a) return true;
    return false;
}

static void compose_prim(UsdStage* st, UsdPrim* p) {
    if (st->depth > 128) return;
    char here[2048];
    prim_path(p, here, sizeof here);
    int done_refs = 0, done_inh = 0;
    for (int iter = 0; iter < 64; iter++) {
        bool changed = false;
        // Variant selections (stronger than references)
        for (int i = 0; i < p->nvsets; i++) {
            if (p->vsets_applied & (1 << (i & 31))) continue;
            UsdVariantSet* vs = &p->vsets[i];
            const char* sel = NULL;
            for (int k = 0; k < p->nvsel; k++)
                if (strcmp(p->vsel_set[k], vs->name) == 0) sel = p->vsel_val[k];
            if (!sel || !sel[0]) continue;
            p->vsets_applied |= 1 << (i & 31);
            UsdPrim* v = usd_variant(&st->arena, vs, sel, false);
            if (!v) continue;
            st->variants++;
            st->depth++;
            merge_prim(st, p, v, NULL, NULL);
            st->depth--;
            changed = true;
        }
        for (; done_inh < p->ninherits; done_inh++) {
            UsdPrim* t = find_in(st->root, p->inherits[done_inh]);
            if (!t || is_ancestor(p, t) || is_ancestor(t, p)) continue;
            st->inherits++;
            st->depth++;
            merge_prim(st, p, t, p->inherits[done_inh], here);
            st->depth--;
            changed = true;
        }
        for (; done_refs < p->nrefs && done_refs < 256; done_refs++) {
            UsdRef r = p->refs[done_refs];
            char src[2048] = "";
            UsdPrim* t = ref_target(st, p, &r, src, sizeof src);
            if (!t || t == p || is_ancestor(t, p)) {
                if (!t) st->refs_missing++;
                continue;
            }
            if (p->ref_payload[done_refs]) st->payloads++;
            else st->refs_followed++;
            if (!p->proto) p->proto = t; // M6c: what an importer can share between the prims that reference it
            st->depth++;
            merge_prim(st, p, t, src, here);
            st->depth--;
            changed = true;
        }
        if (!changed) break;
    }
    p->composed = true;
    if (p->instanceable) st->instances++;
    for (int i = 0; i < p->nkids; i++) {
        st->depth++;
        compose_prim(st, p->kids[i]);
        st->depth--;
    }
}

bool usd_open_stage(UsdStage* st, const char* path) {
    UsdLayer* l = usd_load_layer(st, path, NULL);
    if (!l) return false;
    st->root_layer = l;
    st->root = l->root;
    st->depth = 0;
    compose_prim(st, st->root);
    return true;
}

static int assign(UsdArena* a, UsdPrim* p, const char* parent_path) {
    char buf[2048];
    snprintf(buf, sizeof buf, "%s/%s", parent_path, p->name);
    p->path = ua_strdup(a, buf);
    int n = 1;
    for (int i = 0; i < p->nkids; i++) n += assign(a, p->kids[i], p->path);
    return n;
}

int usd_assign_paths(UsdStage* st) {
    if (!st->root) return 0;
    st->root->path = "/";
    int n = 0;
    for (int i = 0; i < st->root->nkids; i++) n += assign(&st->arena, st->root->kids[i], "");
    return n;
}

// --- Assets --------------------------------------------------------------------------------------------------------

static bool file_exists(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static bool make_dirs(const char* path) {
#ifdef _WIN32
    wchar_t w[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1024)) return false;
    for (wchar_t* c = w; *c; c++) {
        if (*c != L'/' && *c != L'\\') continue;
        if (c == w || c[-1] == L':') continue;
        wchar_t save = *c;
        *c = 0;
        CreateDirectoryW(w, NULL);
        *c = save;
    }
    CreateDirectoryW(w, NULL);
    unsigned long at = GetFileAttributesW(w);
    return at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY);
#else
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", path);
    for (char* c = buf + 1; *c; c++)
        if (*c == '/') {
            *c = 0;
            mkdir(buf, 0755);
            *c = '/';
        }
    mkdir(buf, 0755);
    return true;
#endif
}

bool usd_resolve_asset(UsdStage* st, const UsdLayer* layer, const char* asset, char* out, size_t cap) {
    if (!asset || !asset[0]) return false;
    if (image_key_is_tiled(asset)) { // UDIM ("<UDIM>" / "<UVTILE>" in the path): the pattern where its tiles are
        int tiles[IMAGE_UDIM_MAX - IMAGE_UDIM_FIRST + 1];
        if (!layer || !layer->zip) {
            join_path(layer ? layer->dir : "", asset, out, cap);
            return image_detect_tiles(out, tiles, (int)(sizeof tiles / sizeof *tiles)) > 0;
        }
        bool any = false; // in a package: each tile written into the textures folder (as one asset would be)
        char tile[1024], file[1100], inner[1024];
        for (int n = IMAGE_UDIM_FIRST; n <= IMAGE_UDIM_MAX; n++) {
            image_tile_key(asset, n, tile, sizeof tile);
            join_path(layer->dir, tile, inner, sizeof inner);
            if (usd_zip_find(layer->zip, inner) && usd_resolve_asset(st, layer, tile, file, sizeof file)) any = true;
        }
        const char* base = asset;
        for (const char* c = asset; *c; c++)
            if (is_sep(*c)) base = c + 1;
        if (any && st->tex_dir[0]) {
            snprintf(out, cap, "%s/%s", st->tex_dir, base);
            return true;
        }
        char dir[1024]; // the files next to the package
        dirname_of(layer->zip->path, dir, sizeof dir);
        join_path(dir, asset, out, cap);
        return image_detect_tiles(out, tiles, (int)(sizeof tiles / sizeof *tiles)) > 0;
    }
    if (layer && layer->zip) {
        char inner[1024];
        join_path(layer->dir, asset, inner, sizeof inner);
        const UsdZipEntry* e = usd_zip_find(layer->zip, inner);
        if (e) { // written once into the textures folder of the import
            if (!st->tex_dir[0]) return false;
            const char* base = inner;
            for (const char* c = inner; *c; c++)
                if (is_sep(*c)) base = c + 1;
            char dst[1100];
            snprintf(dst, sizeof dst, "%s/%s", st->tex_dir, base);
            if (!file_exists(dst)) {
                if (!make_dirs(st->tex_dir)) return false;
                FILE* f = tl_fopen(dst, "wb");
                if (!f) return false;
                bool ok = fwrite(layer->zip->data + e->offset, 1, e->size, f) == e->size;
                if (fclose(f) != 0 || !ok) return false;
            }
            snprintf(out, cap, "%s", dst);
            return true;
        }
        char dir[1024];
        dirname_of(layer->zip->path, dir, sizeof dir);
        join_path(dir, asset, out, cap);
        return file_exists(out);
    }
    join_path(layer ? layer->dir : "", asset, out, cap);
    return file_exists(out);
}
