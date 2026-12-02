// NumPy's .npy and .npz as floats (io_npy.h).
#include "io_npy.h"
#include "i18n.h"
#include "io_fbx_internal.h" // fbx_inflate_raw
#include "platform.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }

void npy_free(TlNpy* a) {
    if (!a) return;
    free(a->data);
    memset(a, 0, sizeof *a);
}

// unsupported type: *skip set, false without an error worth showing
static bool npy_parse(const uint8_t* b, size_t n, TlNpy* a, bool* skip, char* err, size_t cap) {
    memset(a, 0, sizeof *a);
    if (skip) *skip = false;
    if (n < 10 || memcmp(b, "\x93NUMPY", 6) != 0) {
        snprintf(err, cap, "%s", TR("Não é um arquivo .npy."));
        return false;
    }
    size_t hlen, hoff;
    if (b[6] == 1) hlen = rd16(b + 8), hoff = 10;
    else hlen = rd32(b + 8), hoff = 12;
    if (hoff + hlen > n) {
        snprintf(err, cap, "%s", TR("Cabeçalho do .npy truncado."));
        return false;
    }
    char h[2048];
    size_t hl = hlen < sizeof h - 1 ? hlen : sizeof h - 1;
    memcpy(h, b + hoff, hl);
    h[hl] = 0;
    const char* d = strstr(h, "'descr'");
    const char* f = strstr(h, "'fortran_order'");
    const char* s = strstr(h, "'shape'");
    if (!d || !f || !s) {
        snprintf(err, cap, "%s", TR("Cabeçalho do .npy sem descr/shape."));
        return false;
    }
    const char* v = f + 15;
    while (*v == ':' || *v == ' ') v++;
    if (strncmp(v, "True", 4) == 0) {
        snprintf(err, cap, "%s", TR("Array em ordem Fortran: não suportado."));
        if (skip) *skip = true;
        return false;
    }
    const char* q = d + 7;
    while (*q && *q != '\'' && *q != '"') q++;
    if (!*q) return false;
    q++;
    char descr[16] = "";
    for (int i = 0; i < 15 && q[i] && q[i] != '\'' && q[i] != '"'; i++) descr[i] = q[i], descr[i + 1] = 0;
    char order = descr[0], type = descr[1];
    int size = atoi(descr + 2);
    if (order == '>') {
        snprintf(err, cap, "%s", TR("Array big-endian: não suportado."));
        if (skip) *skip = true;
        return false;
    }
    if (order != '|' && order != '<' && order != '=') type = descr[0], size = atoi(descr + 1);
    const char* po = strchr(s, '(');
    const char* pc = po ? strchr(po, ')') : NULL;
    if (!po || !pc) return false;
    a->count = 1;
    for (const char* p = po + 1; p < pc;) {
        while (p < pc && (*p == ' ' || *p == ',')) p++;
        if (p >= pc) break;
        long long dim = strtoll(p, (char**)&p, 10);
        if (a->ndim < 6) a->shape[a->ndim] = dim;
        a->ndim++;
        a->count *= (size_t)(dim > 0 ? dim : 0);
    }
    if (a->ndim > 6) {
        snprintf(err, cap, "%s", TR("Array com mais de 4 dimensões."));
        return false;
    }
    bool known = (type == 'f' && (size == 2 || size == 4 || size == 8)) || ((type == 'i' || type == 'u') && (size == 1 || size == 4 || size == 8)) ||
                 (type == 'b' && size == 1);
    if (!known) {
        snprintf(err, cap, TR("Tipo de array não suportado: %s"), descr);
        if (skip) *skip = true;
        return false;
    }
    const uint8_t* data = b + hoff + hlen;
    if (a->count * (size_t)size > n - hoff - hlen) {
        snprintf(err, cap, "%s", TR("Dados do .npy truncados."));
        return false;
    }
    a->data = (float*)malloc(sizeof(float) * (a->count ? a->count : 1));
    if (!a->data) return false;
    for (size_t i = 0; i < a->count; i++) {
        const uint8_t* e = data + i * (size_t)size;
        float x = 0;
        if (type == 'f' && size == 4) memcpy(&x, e, 4);
        else if (type == 'f' && size == 8) {
            double dd;
            memcpy(&dd, e, 8);
            x = (float)dd;
        } else if (type == 'f') {
            uint16_t hv = rd16(e);
            int ex = (hv >> 10) & 31, ma = hv & 1023;
            float sg = hv & 0x8000 ? -1.0f : 1.0f;
            x = ex == 0 ? sg * ldexpf((float)ma, -24) : ex == 31 ? (ma ? NAN : sg * INFINITY) : sg * ldexpf((float)(ma + 1024), ex - 25);
        } else if (size == 1) x = type == 'i' ? (float)(int8_t)e[0] : (float)e[0];
        else if (type == 'i' && size == 4) x = (float)(int32_t)rd32(e);
        else if (type == 'i') x = (float)(int64_t)rd64(e);
        else if (size == 4) x = (float)rd32(e);
        else x = (float)rd64(e);
        a->data[i] = x;
    }
    return true;
}

bool npy_read_mem(const uint8_t* b, size_t n, TlNpy* out, char* err, size_t cap) {
    if (cap) err[0] = 0;
    return npy_parse(b, n, out, NULL, err, cap);
}

static uint8_t* read_all(const char* path, size_t* n, char* err, size_t cap) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        snprintf(err, cap, TR("Não deu para abrir %s."), path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > (1ll << 31)) {
        fclose(f);
        snprintf(err, cap, "%s", TR("Arquivo vazio ou grande demais."));
        return NULL;
    }
    uint8_t* b = (uint8_t*)malloc((size_t)sz);
    if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        free(b), fclose(f);
        snprintf(err, cap, "%s", TR("Não deu para ler o arquivo."));
        return NULL;
    }
    fclose(f);
    *n = (size_t)sz;
    return b;
}

bool npy_read_file(const char* path, TlNpy* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    if (cap) err[0] = 0;
    size_t n;
    uint8_t* b = read_all(path, &n, err, cap);
    if (!b) return false;
    bool ok = npy_parse(b, n, out, NULL, err, cap);
    free(b);
    return ok;
}

// --- .npz -------------------------------------------------------------------------------------------------------------
static bool zip_dir(const uint8_t* b, size_t n, size_t* cd, uint64_t* count) {
    if (n < 22) return false;
    size_t lo = n > 22 + 65536 ? n - 22 - 65536 : 0, e = n - 22;
    bool found = false;
    for (;; e--) {
        if (rd32(b + e) == 0x06054b50) {
            found = true;
            break;
        }
        if (e == lo) break;
    }
    if (!found) return false;
    *count = rd16(b + e + 10);
    *cd = rd32(b + e + 16);
    if ((*count == 0xFFFF || *cd == 0xFFFFFFFFu) && e >= 20 && rd32(b + e - 20) == 0x07064b50) {
        uint64_t z = rd64(b + e - 20 + 8);
        if (z + 56 > n || rd32(b + z) != 0x06064b50) return false;
        *count = rd64(b + z + 32);
        *cd = (size_t)rd64(b + z + 48);
    }
    return *cd < n;
}

// One entry of the central directory at ce: its name and data (inflated into *owned when deflated)
static bool zip_entry(const uint8_t* b, size_t n, size_t ce, char* name, size_t name_cap, const uint8_t** data, size_t* size,
                      uint8_t** owned, size_t* next, char* err, size_t cap) {
    *owned = NULL;
    if (ce + 46 > n || rd32(b + ce) != 0x02014b50) {
        snprintf(err, cap, "%s", TR("Diretório do zip inválido."));
        return false;
    }
    int method = rd16(b + ce + 10);
    uint64_t csize = rd32(b + ce + 20), usize = rd32(b + ce + 24), off = rd32(b + ce + 42);
    size_t nlen = rd16(b + ce + 28), xlen = rd16(b + ce + 30), clen = rd16(b + ce + 32);
    if (ce + 46 + nlen + xlen + clen > n) return false;
    size_t nl = nlen < name_cap - 1 ? nlen : name_cap - 1;
    memcpy(name, b + ce + 46, nl);
    name[nl] = 0;
    const uint8_t* x = b + ce + 46 + nlen;
    for (size_t i = 0; i + 4 <= xlen;) {
        int id = rd16(x + i), len = rd16(x + i + 2);
        if (i + 4 + (size_t)len > xlen) break;
        if (id == 0x0001) {
            const uint8_t* z = x + i + 4;
            int k = 0;
            if (usize == 0xFFFFFFFFu && k + 8 <= len) usize = rd64(z + k), k += 8;
            if (csize == 0xFFFFFFFFu && k + 8 <= len) csize = rd64(z + k), k += 8;
            if (off == 0xFFFFFFFFu && k + 8 <= len) off = rd64(z + k), k += 8;
        }
        i += 4 + (size_t)len;
    }
    *next = ce + 46 + nlen + xlen + clen;
    if (off + 30 > n || rd32(b + off) != 0x04034b50) {
        snprintf(err, cap, "%s", TR("Entrada do zip inválida."));
        return false;
    }
    size_t dstart = (size_t)off + 30 + rd16(b + off + 26) + rd16(b + off + 28);
    if (dstart + csize > n) {
        snprintf(err, cap, "%s", TR("Entrada do zip truncada."));
        return false;
    }
    *size = (size_t)usize;
    if (method == 0) {
        *data = b + dstart;
        return true;
    }
    if (method == 8) {
        *owned = (uint8_t*)malloc(usize ? (size_t)usize : 1);
        if (!*owned || !fbx_inflate_raw(b + dstart, (size_t)csize, *owned, (size_t)usize)) {
            free(*owned), *owned = NULL;
            snprintf(err, cap, TR("Não deu para descompactar %s."), name);
            return false;
        }
        *data = *owned;
        return true;
    }
    snprintf(err, cap, TR("Compressão %d do zip não suportada (%s)."), method, name);
    return false;
}

void npz_free(TlNpz* z) {
    if (!z) return;
    for (int i = 0; i < z->count; i++) npy_free(&z->arrays[i]);
    free(z->arrays);
    free(z->names);
    memset(z, 0, sizeof *z);
}

bool npz_read_file(const char* path, TlNpz* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    if (cap) err[0] = 0;
    size_t n, cd;
    uint64_t count;
    uint8_t* b = read_all(path, &n, err, cap);
    if (!b) return false;
    if (!zip_dir(b, n, &cd, &count) || count > 100000) {
        free(b);
        snprintf(err, cap, "%s", TR("Não é um arquivo zip (.npz)."));
        return false;
    }
    out->names = calloc(count ? (size_t)count : 1, sizeof *out->names);
    out->arrays = calloc(count ? (size_t)count : 1, sizeof *out->arrays);
    bool ok = out->names && out->arrays;
    for (uint64_t i = 0; ok && i < count; i++) {
        char name[128];
        const uint8_t* data = NULL;
        size_t size = 0, next = cd;
        uint8_t* owned = NULL;
        ok = zip_entry(b, n, cd, name, sizeof name, &data, &size, &owned, &next, err, cap);
        if (!ok) break;
        cd = next;
        size_t l = strlen(name);
        if (l > 4 && !strcmp(name + l - 4, ".npy")) name[l - 4] = 0;
        int k = out->count++;
        snprintf(out->names[k], sizeof out->names[k], "%s", name);
        bool skip = false;
        char perr[256];
        if (!npy_parse(data, size, &out->arrays[k], &skip, perr, sizeof perr) && !skip) {
            snprintf(err, cap, "%s: %s", name, perr);
            ok = false;
        }
        free(owned);
    }
    free(b);
    if (!ok) npz_free(out);
    return ok;
}

const TlNpy* npz_get(const TlNpz* z, const char* name) {
    for (int i = 0; z && i < z->count; i++)
        if (!strcmp(z->names[i], name)) return z->arrays[i].data ? &z->arrays[i] : NULL;
    return NULL;
}

// --- Unicode entries ('<U') ---------------------------------------------------------------------------------------------
static size_t utf8_put(char* o, uint32_t c) {
    if (c < 0x80) return o[0] = (char)c, 1;
    if (c < 0x800) return o[0] = (char)(0xC0 | c >> 6), o[1] = (char)(0x80 | (c & 63)), 2;
    if (c < 0x10000) return o[0] = (char)(0xE0 | c >> 12), o[1] = (char)(0x80 | (c >> 6 & 63)), o[2] = (char)(0x80 | (c & 63)), 3;
    return o[0] = (char)(0xF0 | c >> 18), o[1] = (char)(0x80 | (c >> 12 & 63)), o[2] = (char)(0x80 | (c >> 6 & 63)), o[3] = (char)(0x80 | (c & 63)), 4;
}

static char* npy_unicode(const uint8_t* b, size_t n, int* count, char* err, size_t cap) {
    if (n < 10 || memcmp(b, "\x93NUMPY", 6) != 0) {
        snprintf(err, cap, "%s", TR("Não é um arquivo .npy."));
        return NULL;
    }
    size_t hlen = b[6] == 1 ? rd16(b + 8) : rd32(b + 8), hoff = b[6] == 1 ? 10 : 12;
    if (hoff + hlen > n) {
        snprintf(err, cap, "%s", TR("Cabeçalho do .npy truncado."));
        return NULL;
    }
    char h[2048];
    size_t hl = hlen < sizeof h - 1 ? hlen : sizeof h - 1;
    memcpy(h, b + hoff, hl);
    h[hl] = 0;
    const char* d = strstr(h, "'descr'");
    const char* s = strstr(h, "'shape'");
    const char* u = d ? strstr(d, "<U") : NULL;
    if (!d || !s || !u || u - d > 16) {
        snprintf(err, cap, "%s", TR("A entrada não é texto."));
        return NULL;
    }
    long width = strtol(u + 2, NULL, 10);
    const char* p = strchr(s, '(');
    size_t items = 1;
    if (p) {
        p++;
        while (*p && *p != ')') {
            while (*p == ' ' || *p == ',') p++;
            if (*p == ')' || !*p) break;
            items *= (size_t)strtoull(p, (char**)&p, 10);
        }
    }
    size_t data = hoff + hlen;
    if (width <= 0 || data + items * (size_t)width * 4 > n) {
        snprintf(err, cap, "%s", TR("Cabeçalho do .npy truncado."));
        return NULL;
    }
    char* out = malloc(items * (size_t)width * 4 + items + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < items; i++) {
        if (i) out[o++] = '\n';
        for (long k = 0; k < width; k++) {
            uint32_t c = rd32(b + data + (i * (size_t)width + (size_t)k) * 4);
            if (!c) break;
            o += utf8_put(out + o, c);
        }
    }
    out[o] = 0;
    *count = (int)items;
    return out;
}

char* npz_read_unicode(const char* path, const char* name, int* count, char* err, size_t cap) {
    *count = 0;
    if (cap) err[0] = 0;
    size_t n, cd;
    uint64_t entries;
    uint8_t* b = read_all(path, &n, err, cap);
    if (!b) return NULL;
    char* text = NULL;
    if (!zip_dir(b, n, &cd, &entries) || entries > 100000) {
        snprintf(err, cap, "%s", TR("Não é um arquivo zip (.npz)."));
        free(b);
        return NULL;
    }
    bool found = false;
    for (uint64_t i = 0; i < entries && !found; i++) {
        char ename[128];
        const uint8_t* data = NULL;
        size_t size = 0, next = cd;
        uint8_t* owned = NULL;
        if (!zip_entry(b, n, cd, ename, sizeof ename, &data, &size, &owned, &next, err, cap)) break;
        cd = next;
        size_t l = strlen(ename);
        if (l > 4 && !strcmp(ename + l - 4, ".npy")) ename[l - 4] = 0;
        if (!strcmp(ename, name)) {
            found = true;
            text = npy_unicode(data, size, count, err, cap);
        }
        free(owned);
    }
    if (!found && !err[0]) snprintf(err, cap, TR("O arquivo não tem a entrada %s."), name);
    free(b);
    return text;
}
