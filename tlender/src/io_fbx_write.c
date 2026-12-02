// Writing FBX documents: binary records (end offsets patched when a node ends, arrays above 128 bytes zlib-compressed
// like Blender's exporter and the FBX SDK do) or ASCII text, into memory and then atomically to the file.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "i18n.h"
#include "io_fbx_internal.h"

// Blender's encode_bin.py constants: the FBX SDK checks the footer against the file id and creation time, so files
// with these fixed values are accepted everywhere.
static const uint8_t HEAD_MAGIC[23] = "Kaydara FBX Binary  \x00\x1a";
static const uint8_t FOOT_ID[16] = { 0xfa, 0xbc, 0xab, 0x09, 0xd0, 0xc8, 0xd4, 0x66,
                                     0xb1, 0x76, 0xfb, 0x83, 0x1c, 0xf7, 0x26, 0x7e };
static const uint8_t FOOT_MAGIC[16] = { 0xf8, 0x5a, 0x8c, 0x6a, 0xde, 0xf5, 0xd9, 0x7e,
                                        0xec, 0xe9, 0x0c, 0xe3, 0x75, 0x8f, 0x29, 0x0b };

static void put(FbxWriter* w, const void* p, size_t n) {
    if (w->oom) return;
    if (w->len + n > w->cap) {
        size_t nc = w->cap ? w->cap * 2 : (1u << 20);
        while (nc < w->len + n) nc *= 2;
        uint8_t* b = realloc(w->buf, nc);
        if (!b) {
            w->oom = true;
            return;
        }
        w->buf = b;
        w->cap = nc;
    }
    memcpy(w->buf + w->len, p, n);
    w->len += n;
}

static void puts_(FbxWriter* w, const char* s) { put(w, s, strlen(s)); }

static void putf(FbxWriter* w, const char* fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) put(w, tmp, (size_t)(n < (int)sizeof tmp ? n : (int)sizeof tmp - 1));
}

static void indent(FbxWriter* w, int depth) {
    static const char tabs[] = "\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t";
    put(w, tabs, (size_t)(depth < 32 ? depth : 32));
}

void fw_init(FbxWriter* w, bool ascii, int version) {
    memset(w, 0, sizeof *w);
    w->ascii = ascii;
    w->version = version;
    w->compress = true;
    if (ascii) {
        putf(w, "; FBX %d.%d.0 project file\n", version / 1000, (version / 100) % 10);
        puts_(w, "; Created by Tlender\n; ----------------------------------------------------\n\n");
    } else {
        put(w, HEAD_MAGIC, sizeof HEAD_MAGIC);
        uint32_t v = (uint32_t)version;
        put(w, &v, 4);
    }
}

void fw_free(FbxWriter* w) {
    free(w->buf);
    memset(w, 0, sizeof *w);
}

static bool wide(const FbxWriter* w) { return w->version >= 7500; }
static size_t sentinel_len(const FbxWriter* w) { return wide(w) ? 25 : 13; }

static void sentinel(FbxWriter* w) {
    static const uint8_t zero[25] = { 0 };
    put(w, zero, sentinel_len(w));
}

// Binary: the property list ends when the first child starts or the node ends.
static void close_props(FbxWriter* w) {
    if (w->depth == 0) return;
    FbxWriterLevel* s = &w->stack[w->depth - 1];
    if (s->props_closed) return;
    s->props_closed = true;
    if (w->ascii || w->oom) return;
    uint64_t plen = w->len - s->props_start;
    if (wide(w)) {
        uint64_t np = s->nprops;
        memcpy(w->buf + s->start + 8, &np, 8);
        memcpy(w->buf + s->start + 16, &plen, 8);
    } else {
        uint32_t np = s->nprops, pl = (uint32_t)plen;
        memcpy(w->buf + s->start + 4, &np, 4);
        memcpy(w->buf + s->start + 8, &pl, 4);
    }
}

void fw_begin(FbxWriter* w, const char* name) {
    if (w->depth > 0) {
        FbxWriterLevel* parent = &w->stack[w->depth - 1];
        close_props(w);
        if (w->ascii && !parent->children) put(w, " {\n", 3);
        parent->children = true;
    }
    if (w->depth >= 32) {
        w->oom = true;
        return;
    }
    FbxWriterLevel* s = &w->stack[w->depth++];
    memset(s, 0, sizeof *s);
    s->always_sentinel = strcmp(name, "AnimationStack") == 0 || strcmp(name, "AnimationLayer") == 0;
    if (w->ascii) {
        indent(w, w->depth - 1);
        putf(w, "%s: ", name);
        return;
    }
    s->start = w->len;
    static const uint8_t zero[24] = { 0 };
    put(w, zero, wide(w) ? 24 : 12);
    uint8_t nl = (uint8_t)strlen(name);
    put(w, &nl, 1);
    put(w, name, nl);
    s->props_start = w->len;
}

void fw_end(FbxWriter* w) {
    if (w->depth == 0) return;
    close_props(w);
    FbxWriterLevel* s = &w->stack[w->depth - 1];
    if (w->ascii) {
        if (s->children) {
            indent(w, w->depth - 1);
            put(w, "}\n", 2);
        } else if (s->nprops == 0) {
            put(w, " {\n", 3);
            indent(w, w->depth - 1);
            put(w, "}\n", 2);
        } else {
            put(w, "\n", 1);
        }
        w->depth--;
        return;
    }
    if (s->children || s->nprops == 0 || s->always_sentinel) sentinel(w);
    if (!w->oom) {
        if (wide(w)) {
            uint64_t end = w->len;
            memcpy(w->buf + s->start, &end, 8);
        } else {
            uint32_t end = (uint32_t)w->len;
            memcpy(w->buf + s->start, &end, 4);
        }
    }
    w->depth--;
}

// ASCII: the separator before a property
static void asc_sep(FbxWriter* w) {
    if (w->stack[w->depth - 1].nprops > 0) put(w, ", ", 2);
}

static void bin_scalar(FbxWriter* w, char type, const void* v, size_t n) {
    put(w, &type, 1);
    put(w, v, n);
}

static void count_prop(FbxWriter* w) {
    if (w->depth > 0) w->stack[w->depth - 1].nprops++;
}

void fw_i16(FbxWriter* w, int16_t v) {
    if (w->ascii) {
        asc_sep(w);
        putf(w, "%d", v);
    } else {
        bin_scalar(w, 'Y', &v, 2);
    }
    count_prop(w);
}

void fw_char(FbxWriter* w, char v) {
    if (w->ascii) {
        asc_sep(w);
        putf(w, "%c", v >= 32 ? v : v ? 'T' : 'F');
    } else {
        bin_scalar(w, 'C', &v, 1);
    }
    count_prop(w);
}

void fw_bool(FbxWriter* w, bool v) { fw_char(w, v ? 1 : 0); }

void fw_i32(FbxWriter* w, int32_t v) {
    if (w->ascii) {
        asc_sep(w);
        putf(w, "%d", v);
    } else {
        bin_scalar(w, 'I', &v, 4);
    }
    count_prop(w);
}

void fw_i64(FbxWriter* w, int64_t v) {
    if (w->ascii) {
        asc_sep(w);
        putf(w, "%lld", (long long)v);
    } else {
        bin_scalar(w, 'L', &v, 8);
    }
    count_prop(w);
}

// Text that reads back as the same number: 9 significant digits for a value a float holds exactly (vertices, UVs),
// 17 for other doubles.
static int fmt_double(char* out, size_t cap, double v) {
    if (v == 0.0) {
        out[0] = '0';
        out[1] = '\0';
        return 1;
    }
    return snprintf(out, cap, (double)(float)v == v ? "%.9g" : "%.17g", v);
}

static int fmt_int(char* out, long long v) {
    char tmp[24];
    int n = 0;
    unsigned long long u = v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v;
    do {
        tmp[n++] = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    int k = 0;
    if (v < 0) out[k++] = '-';
    while (n) out[k++] = tmp[--n];
    out[k] = '\0';
    return k;
}

void fw_f32(FbxWriter* w, float v) {
    if (w->ascii) {
        asc_sep(w);
        char t[40];
        put(w, t, (size_t)fmt_double(t, sizeof t, v));
    } else {
        bin_scalar(w, 'F', &v, 4);
    }
    count_prop(w);
}

void fw_f64(FbxWriter* w, double v) {
    if (w->ascii) {
        asc_sep(w);
        char t[40];
        put(w, t, (size_t)fmt_double(t, sizeof t, v));
    } else {
        bin_scalar(w, 'D', &v, 8);
    }
    count_prop(w);
}

static void str_n(FbxWriter* w, const char* s, size_t n) {
    if (w->ascii) {
        asc_sep(w);
        put(w, "\"", 1);
        for (size_t i = 0; i < n; i++) {
            if (s[i] == '"') puts_(w, "&quot;");
            else put(w, s + i, 1);
        }
        put(w, "\"", 1);
    } else {
        put(w, "S", 1);
        uint32_t len = (uint32_t)n;
        put(w, &len, 4);
        put(w, s, n);
    }
    count_prop(w);
}

void fw_str(FbxWriter* w, const char* s) { str_n(w, s ? s : "", s ? strlen(s) : 0); }

void fw_name(FbxWriter* w, const char* name, const char* cls) {
    char tmp[512];
    int n;
    if (w->ascii) n = snprintf(tmp, sizeof tmp, "%s::%s", cls, name);
    else n = snprintf(tmp, sizeof tmp, "%s%c%c%s", name, 0, 1, cls);
    if (n < 0) n = 0;
    str_n(w, tmp, (size_t)(n < (int)sizeof tmp ? n : (int)sizeof tmp - 1));
}

void fw_raw(FbxWriter* w, const void* data, size_t n) {
    if (w->ascii) { // base64 like the SDK's ASCII files
        static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        asc_sep(w);
        put(w, "\"", 1);
        const uint8_t* p = data;
        for (size_t i = 0; i < n; i += 3) {
            uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
            char q[4] = { b64[(v >> 18) & 63], b64[(v >> 12) & 63], i + 1 < n ? b64[(v >> 6) & 63] : '=',
                          i + 2 < n ? b64[v & 63] : '=' };
            put(w, q, 4);
        }
        put(w, "\"", 1);
    } else {
        put(w, "R", 1);
        uint32_t len = (uint32_t)n;
        put(w, &len, 4);
        put(w, data, n);
    }
    count_prop(w);
}

static void bin_array(FbxWriter* w, char type, const void* v, size_t n, size_t es) {
    put(w, &type, 1);
    uint32_t hdr[3] = { (uint32_t)n, 0, (uint32_t)(n * es) };
    if (w->compress && n * es > 128) {
        size_t clen;
        uint8_t* z = fbx_deflate(v, n * es, &clen);
        if (z) {
            hdr[1] = 1;
            hdr[2] = (uint32_t)clen;
            put(w, hdr, 12);
            put(w, z, clen);
            free(z);
            count_prop(w);
            return;
        }
    }
    put(w, hdr, 12);
    put(w, v, n * es);
    count_prop(w);
}

// ASCII arrays: *N { a: v,v,... } with a line break every so often
static void asc_array_open(FbxWriter* w, size_t n) {
    asc_sep(w);
    putf(w, "*%zu {\n", n);
    indent(w, w->depth);
    puts_(w, "a: ");
}

static void asc_array_close(FbxWriter* w) {
    put(w, "\n", 1);
    indent(w, w->depth - 1);
    put(w, "} ", 2);
    count_prop(w);
}

void fw_arr_i32(FbxWriter* w, const int32_t* v, size_t n) {
    if (!w->ascii) {
        bin_array(w, 'i', v, n, 4);
        return;
    }
    asc_array_open(w, n);
    char t[24];
    for (size_t i = 0; i < n; i++) {
        if (i) put(w, i % 32 ? "," : ",\n", i % 32 ? 1 : 2);
        put(w, t, (size_t)fmt_int(t, v[i]));
    }
    asc_array_close(w);
}

void fw_arr_i64(FbxWriter* w, const int64_t* v, size_t n) {
    if (!w->ascii) {
        bin_array(w, 'l', v, n, 8);
        return;
    }
    asc_array_open(w, n);
    char t[24];
    for (size_t i = 0; i < n; i++) {
        if (i) put(w, i % 16 ? "," : ",\n", i % 16 ? 1 : 2);
        put(w, t, (size_t)fmt_int(t, v[i]));
    }
    asc_array_close(w);
}

static void asc_doubles(FbxWriter* w, const double* d, const float* f, size_t n) {
    asc_array_open(w, n);
    char t[48];
    for (size_t i = 0; i < n; i++) {
        if (i) put(w, i % 16 ? "," : ",\n", i % 16 ? 1 : 2);
        put(w, t, (size_t)fmt_double(t, sizeof t, d ? d[i] : (double)f[i]));
    }
    asc_array_close(w);
}

void fw_arr_f32(FbxWriter* w, const float* v, size_t n) {
    if (w->ascii) asc_doubles(w, NULL, v, n);
    else bin_array(w, 'f', v, n, 4);
}

void fw_arr_f64(FbxWriter* w, const double* v, size_t n) {
    if (w->ascii) asc_doubles(w, v, NULL, n);
    else bin_array(w, 'd', v, n, 8);
}

bool fw_save(FbxWriter* w, const char* path, char* err, size_t err_cap) {
    while (w->depth > 0) fw_end(w);
    if (!w->ascii) {
        sentinel(w); // the end of the top-level list
        put(w, FOOT_ID, sizeof FOOT_ID);
        static const uint8_t zero[128] = { 0 };
        put(w, zero, 4);
        size_t pad = ((w->len + 15) & ~(size_t)15) - w->len;
        put(w, zero, pad ? pad : 16);
        uint32_t v = (uint32_t)w->version;
        put(w, &v, 4);
        put(w, zero, 120);
        put(w, FOOT_MAGIC, sizeof FOOT_MAGIC);
    }
    if (w->oom) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Não foi possível gravar o arquivo FBX."));
        return false;
    }
    bool ok = fwrite(w->buf, 1, w->len, f) == w->len;
    if (fclose(f) != 0) ok = false;
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) {
        tl_remove_file(tmp);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Não foi possível gravar o arquivo FBX."));
    }
    return ok;
}

// --- Properties70 ---------------------------------------------------------------------------------------------------------

static void p_head(FbxWriter* w, const char* name, const char* type, const char* label, const char* flags) {
    fw_begin(w, "P");
    fw_str(w, name);
    fw_str(w, type);
    fw_str(w, label);
    fw_str(w, flags);
}

void fw_p_int(FbxWriter* w, const char* name, int32_t v) {
    p_head(w, name, "int", "Integer", "");
    fw_i32(w, v);
    fw_end(w);
}

void fw_p_enum(FbxWriter* w, const char* name, int32_t v) {
    p_head(w, name, "enum", "", "");
    fw_i32(w, v);
    fw_end(w);
}

void fw_p_bool(FbxWriter* w, const char* name, bool v) {
    p_head(w, name, "bool", "", "");
    fw_i32(w, v ? 1 : 0);
    fw_end(w);
}

void fw_p_double(FbxWriter* w, const char* name, double v) {
    p_head(w, name, "double", "Number", "");
    fw_f64(w, v);
    fw_end(w);
}

void fw_p_number(FbxWriter* w, const char* name, double v, bool animatable) {
    p_head(w, name, "Number", "", animatable ? "A" : "");
    fw_f64(w, v);
    fw_end(w);
}

void fw_p_string(FbxWriter* w, const char* name, const char* v) {
    p_head(w, name, "KString", "", "");
    fw_str(w, v);
    fw_end(w);
}

void fw_p_color(FbxWriter* w, const char* name, const double* rgb) {
    p_head(w, name, "Color", "", "A");
    fw_f64(w, rgb[0]);
    fw_f64(w, rgb[1]);
    fw_f64(w, rgb[2]);
    fw_end(w);
}

void fw_p_vec3(FbxWriter* w, const char* name, const char* type, const char* label, const char* flags, const double* v) {
    p_head(w, name, type, label, flags);
    fw_f64(w, v[0]);
    fw_f64(w, v[1]);
    fw_f64(w, v[2]);
    fw_end(w);
}

void fw_p_time(FbxWriter* w, const char* name, int64_t v) {
    p_head(w, name, "KTime", "Time", "");
    fw_i64(w, v);
    fw_end(w);
}

void fw_p_object(FbxWriter* w, const char* name) {
    p_head(w, name, "object", "", "");
    fw_end(w);
}
