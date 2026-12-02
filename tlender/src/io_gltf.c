// glTF 2.0 (.glb, .gltf + .bin, .gltf with data URIs): the format's description, reading the file and its buffers,
// accessors, base64 and the axis conversion shared by the importer (io_gltf_import.c) and the exporter
// (io_gltf_export.c). Both follow Blender's glTF add-on (io_scene_gltf2): its defaults, axes (+Y up), bone heuristic
// and unit conversions.
#include "io_gltf.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_gltf_internal.h"
#include "platform.h"

#ifdef _WIN32
#include <direct.h>
#include <errno.h>
#include <wchar.h>
#endif

const float GLTF_QX90[4] = { 0.70710678f, 0.70710678f, 0.0f, 0.0f };
const float GLTF_QXM90[4] = { 0.70710678f, -0.70710678f, 0.0f, 0.0f };

// --- File ------------------------------------------------------------------------------------

static uint8_t* read_whole(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 1 << 16, n = 0;
    uint8_t* buf = malloc(cap + 1);
    while (buf) {
        if (n == cap) {
            uint8_t* q = realloc(buf, cap * 2 + 1);
            if (!q) {
                free(buf);
                buf = NULL;
                break;
            }
            buf = q;
            cap *= 2;
        }
        size_t k = fread(buf + n, 1, cap - n, f);
        n += k;
        if (k == 0) break;
    }
    fclose(f);
    if (buf) buf[n] = 0;
    *len = n;
    return buf;
}

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

const JsonValue* gltf_item(const JsonValue* array, int index) { return index < 0 ? NULL : json_at(array, (size_t)index); }

void gltf_uri_decode(const char* uri, char* out, size_t cap) {
    size_t n = 0;
    if (strncmp(uri, "file:///", 8) == 0) uri += 8; // an absolute file URI ("file:///C:/a.png")
    else if (strncmp(uri, "file://", 7) == 0) uri += 7;
    for (const char* c = uri; *c && n + 1 < cap; c++) {
        if (c[0] == '%' && c[1] && c[2]) {
            int h = 0, ok = 1;
            for (int k = 1; k <= 2; k++) {
                char x = c[k];
                h <<= 4;
                if (x >= '0' && x <= '9') h |= x - '0';
                else if (x >= 'a' && x <= 'f') h |= x - 'a' + 10;
                else if (x >= 'A' && x <= 'F') h |= x - 'A' + 10;
                else ok = 0;
            }
            if (ok) {
                out[n++] = (char)h;
                c += 2;
                continue;
            }
        }
        out[n++] = *c;
    }
    out[n] = '\0';
}

static const int8_t B64[256] = {
    ['A'] = 1,  ['B'] = 2,  ['C'] = 3,  ['D'] = 4,  ['E'] = 5,  ['F'] = 6,  ['G'] = 7,  ['H'] = 8,  ['I'] = 9,
    ['J'] = 10, ['K'] = 11, ['L'] = 12, ['M'] = 13, ['N'] = 14, ['O'] = 15, ['P'] = 16, ['Q'] = 17, ['R'] = 18,
    ['S'] = 19, ['T'] = 20, ['U'] = 21, ['V'] = 22, ['W'] = 23, ['X'] = 24, ['Y'] = 25, ['Z'] = 26, ['a'] = 27,
    ['b'] = 28, ['c'] = 29, ['d'] = 30, ['e'] = 31, ['f'] = 32, ['g'] = 33, ['h'] = 34, ['i'] = 35, ['j'] = 36,
    ['k'] = 37, ['l'] = 38, ['m'] = 39, ['n'] = 40, ['o'] = 41, ['p'] = 42, ['q'] = 43, ['r'] = 44, ['s'] = 45,
    ['t'] = 46, ['u'] = 47, ['v'] = 48, ['w'] = 49, ['x'] = 50, ['y'] = 51, ['z'] = 52, ['0'] = 53, ['1'] = 54,
    ['2'] = 55, ['3'] = 56, ['4'] = 57, ['5'] = 58, ['6'] = 59, ['7'] = 60, ['8'] = 61, ['9'] = 62, ['+'] = 63,
    ['/'] = 64, ['-'] = 63, ['_'] = 64, // value + 1 (0 = not base64); URL-safe alphabet too
};

uint8_t* gltf_base64_decode(const char* s, size_t n, size_t* out_len) {
    uint8_t* out = malloc(n / 4 * 3 + 4);
    if (!out) return NULL;
    size_t o = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        int v = B64[(unsigned char)s[i]];
        if (!v) {
            if (s[i] == '=') break;
            continue; // whitespace
        }
        acc = acc << 6 | (uint32_t)(v - 1);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[o++] = (uint8_t)(acc >> bits);
        }
    }
    *out_len = o;
    return out;
}

char* gltf_base64_encode(const uint8_t* data, size_t len) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char* out = malloc((len + 2) / 3 * 4 + 1);
    if (!out) return NULL;
    size_t o = 0, i = 0;
    for (; i + 2 < len; i += 3) {
        uint32_t v = (uint32_t)data[i] << 16 | (uint32_t)data[i + 1] << 8 | data[i + 2];
        out[o++] = T[v >> 18];
        out[o++] = T[v >> 12 & 63];
        out[o++] = T[v >> 6 & 63];
        out[o++] = T[v & 63];
    }
    if (i < len) {
        uint32_t v = (uint32_t)data[i] << 16 | (i + 1 < len ? (uint32_t)data[i + 1] << 8 : 0);
        out[o++] = T[v >> 18];
        out[o++] = T[v >> 12 & 63];
        out[o++] = i + 1 < len ? T[v >> 6 & 63] : '=';
        out[o++] = '=';
    }
    out[o] = '\0';
    return out;
}

void gltf_doc_free(GltfDoc* d) {
    for (int i = 0; i < d->buffer_count; i++) free(d->buffers[i].owned);
    free(d->buffers);
    json_free(&d->json);
    free(d->file);
    memset(d, 0, sizeof *d);
}

bool gltf_doc_parse(GltfDoc* d, const uint8_t* data, size_t len, const char* dir, char* err, size_t err_cap) {
    snprintf(d->dir, sizeof d->dir, "%s", dir ? dir : ".");
    const char* json = (const char*)data;
    size_t jlen = len;
    const uint8_t* bin = NULL;
    size_t bin_len = 0;
    if (len >= 12 && rd32(data) == GLB_MAGIC) {
        d->glb = true;
        uint32_t version = rd32(data + 4), total = rd32(data + 8);
        if (version != 2) {
            set_err(err, err_cap, TR("Só a versão 2 do glTF é suportada."));
            return false;
        }
        if (total > len) total = (uint32_t)len;
        size_t p = 12;
        json = NULL;
        while (p + 8 <= total) {
            uint32_t clen = rd32(data + p), ctype = rd32(data + p + 4);
            if (p + 8 + clen > total) break;
            if (ctype == GLB_CHUNK_JSON && !json) {
                json = (const char*)data + p + 8;
                jlen = clen;
            } else if (ctype == GLB_CHUNK_BIN && !bin) {
                bin = data + p + 8;
                bin_len = clen;
            }
            p += 8 + ((clen + 3) & ~3u);
        }
        if (!json) {
            set_err(err, err_cap, TR("Arquivo GLB sem o bloco JSON."));
            return false;
        }
    }
    char jerr[160];
    if (!json_parse(json, jlen, &d->json, jerr, sizeof jerr)) {
        if (err && err_cap) snprintf(err, err_cap, TR("glTF inválido: %s"), jerr);
        return false;
    }
    d->root = &d->json.root;
    if (d->root->type != JSON_OBJECT) {
        set_err(err, err_cap, TR("glTF inválido: a raiz não é um objeto."));
        return false;
    }
    const JsonValue* asset = json_get(d->root, "asset");
    const char* ver = json_get_str(asset, "version", "");
    if (ver[0] != '2') {
        if (err && err_cap) snprintf(err, err_cap, TR("Versão do glTF não suportada: %s"), ver[0] ? ver : "?");
        return false;
    }
    d->nodes = json_get(d->root, "nodes");
    d->meshes = json_get(d->root, "meshes");
    d->accessors = json_get(d->root, "accessors");
    d->views = json_get(d->root, "bufferViews");
    d->materials = json_get(d->root, "materials");
    d->textures = json_get(d->root, "textures");
    d->images = json_get(d->root, "images");
    d->samplers = json_get(d->root, "samplers");
    d->skins = json_get(d->root, "skins");
    d->animations = json_get(d->root, "animations");
    d->cameras = json_get(d->root, "cameras");
    d->scenes = json_get(d->root, "scenes");
    d->lights = json_get(json_get(json_get(d->root, "extensions"), "KHR_lights_punctual"), "lights");
    // Buffers: the GLB chunk, data URIs and files
    const JsonValue* bufs = json_get(d->root, "buffers");
    d->buffer_count = (int)json_len(bufs);
    if (d->buffer_count) {
        d->buffers = calloc((size_t)d->buffer_count, sizeof *d->buffers);
        if (!d->buffers) {
            set_err(err, err_cap, TR("Memória insuficiente."));
            return false;
        }
    }
    for (int i = 0; i < d->buffer_count; i++) {
        const JsonValue* b = json_at(bufs, (size_t)i);
        const char* uri = json_get_str(b, "uri", NULL);
        size_t want = (size_t)json_get_num(b, "byteLength", 0);
        GltfBuffer* gb = &d->buffers[i];
        if (!uri) {
            if (i == 0 && bin) {
                gb->data = bin;
                gb->len = bin_len < want || !want ? bin_len : want;
            }
            continue;
        }
        if (strncmp(uri, "data:", 5) == 0) {
            const char* comma = strchr(uri, ',');
            if (comma && strstr(uri, ";base64")) {
                gb->owned = gltf_base64_decode(comma + 1, strlen(comma + 1), &gb->len);
                gb->data = gb->owned;
            }
        } else {
            char rel[1024], full[2048];
            gltf_uri_decode(uri, rel, sizeof rel);
            io_resolve_path(d->dir, rel, full, sizeof full);
            gb->owned = read_whole(full, &gb->len);
            gb->data = gb->owned;
            if (!gb->owned) {
                if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível ler o buffer %s."), rel);
                return false;
            }
        }
        if (gb->data && want && gb->len > want) gb->len = want;
    }
    return true;
}

bool gltf_doc_load(GltfDoc* d, const char* path, char* err, size_t err_cap) {
    memset(d, 0, sizeof *d);
    snprintf(d->path, sizeof d->path, "%s", path);
    d->file = read_whole(path, &d->file_len);
    if (!d->file) {
        set_err(err, err_cap, TR("Não foi possível abrir o arquivo."));
        return false;
    }
    char dir[1024];
    io_dirname(path, dir, sizeof dir);
    if (!gltf_doc_parse(d, d->file, d->file_len, dir, err, err_cap)) {
        uint8_t* f = d->file;
        d->file = NULL;
        gltf_doc_free(d);
        free(f);
        return false;
    }
    return true;
}

// --- Accessors -------------------------------------------------------------------------------

static int type_comps(const char* t) {
    if (!t) return 0;
    if (strcmp(t, "SCALAR") == 0) return 1;
    if (strcmp(t, "VEC2") == 0) return 2;
    if (strcmp(t, "VEC3") == 0) return 3;
    if (strcmp(t, "VEC4") == 0) return 4;
    if (strcmp(t, "MAT2") == 0) return 4;
    if (strcmp(t, "MAT3") == 0) return 9;
    if (strcmp(t, "MAT4") == 0) return 16;
    return 0;
}

static int ctype_size(int c) {
    switch (c) {
    case GLTF_BYTE:
    case GLTF_UNSIGNED_BYTE: return 1;
    case GLTF_SHORT:
    case GLTF_UNSIGNED_SHORT: return 2;
    case GLTF_UNSIGNED_INT:
    case GLTF_FLOAT: return 4;
    default: return 0;
    }
}

bool gltf_accessor_info(const GltfDoc* d, int index, GltfAccessorInfo* out) {
    memset(out, 0, sizeof *out);
    const JsonValue* a = gltf_item(d->accessors, index);
    if (!a) return false;
    out->count = json_get_int(a, "count", -1);
    out->comps = type_comps(json_get_str(a, "type", NULL));
    out->ctype = json_get_int(a, "componentType", 0);
    out->normalized = json_get_bool(a, "normalized", false);
    const JsonValue* mn = json_get(a, "min");
    const JsonValue* mx = json_get(a, "max");
    for (int i = 0; i < out->comps && i < 16; i++) {
        out->min[i] = json_num(json_at(mn, (size_t)i), 0);
        out->max[i] = json_num(json_at(mx, (size_t)i), 0);
    }
    out->has_min = json_len(mn) == (size_t)out->comps;
    out->has_max = json_len(mx) == (size_t)out->comps;
    return out->count >= 0 && out->comps > 0 && ctype_size(out->ctype) > 0;
}

static double comp_value(const uint8_t* p, int ctype, bool normalized) {
    switch (ctype) {
    case GLTF_BYTE: {
        int v = (int8_t)p[0];
        return normalized ? fmax(v / 127.0, -1.0) : v;
    }
    case GLTF_UNSIGNED_BYTE: return normalized ? p[0] / 255.0 : p[0];
    case GLTF_SHORT: {
        int v = (int16_t)(p[0] | p[1] << 8);
        return normalized ? fmax(v / 32767.0, -1.0) : v;
    }
    case GLTF_UNSIGNED_SHORT: {
        int v = p[0] | p[1] << 8;
        return normalized ? v / 65535.0 : v;
    }
    case GLTF_UNSIGNED_INT: return (double)rd32(p);
    case GLTF_FLOAT: {
        float f;
        memcpy(&f, p, 4);
        return f;
    }
    default: return 0.0;
    }
}

// The bytes of a view and its stride; NULL when invalid.
static const uint8_t* view_data(const GltfDoc* d, int view, size_t* len, int* stride) {
    const JsonValue* v = gltf_item(d->views, view);
    if (!v) return NULL;
    int b = json_get_int(v, "buffer", -1);
    if (b < 0 || b >= d->buffer_count || !d->buffers[b].data) return NULL;
    double off = json_get_num(v, "byteOffset", 0), n = json_get_num(v, "byteLength", -1);
    if (off < 0 || n < 0 || off + n > (double)d->buffers[b].len) return NULL;
    *len = (size_t)n;
    if (stride) *stride = json_get_int(v, "byteStride", 0);
    return d->buffers[b].data + (size_t)off;
}

const uint8_t* gltf_view_bytes(const GltfDoc* d, int view, size_t* len) { return view_data(d, view, len, NULL); }

// Reads an accessor as doubles in out[count * comps] (NULL: info only). Matrices of 1- and 2-byte components have
// their columns aligned to 4 bytes (the spec's data alignment).
static bool read_accessor(const GltfDoc* d, int index, double* out, GltfAccessorInfo* info) {
    if (!gltf_accessor_info(d, index, info)) return false;
    const JsonValue* a = gltf_item(d->accessors, index);
    int cs = ctype_size(info->ctype), comps = info->comps;
    int rows = comps == 4 && strcmp(json_get_str(a, "type", ""), "MAT2") == 0 ? 2 : comps == 9 ? 3 : comps == 16 ? 4 : comps;
    int cols = comps / rows;
    int col_bytes = rows * cs;
    if (cols > 1) col_bytes = (col_bytes + 3) & ~3;
    int elem = cols * col_bytes;
    size_t count = (size_t)info->count;
    if (!out) return true;
    int view = json_get_int(a, "bufferView", -1);
    if (view >= 0) {
        size_t vlen;
        int stride;
        const uint8_t* base = view_data(d, view, &vlen, &stride);
        double off = json_get_num(a, "byteOffset", 0);
        if (!base || off < 0) return false;
        if (stride < elem) stride = elem;
        if (count && (size_t)off + (size_t)stride * (count - 1) + (size_t)elem > vlen) return false;
        base += (size_t)off;
        for (size_t i = 0; i < count; i++) {
            const uint8_t* e = base + (size_t)stride * i;
            double* o = out + i * (size_t)comps;
            for (int c = 0; c < cols; c++)
                for (int r = 0; r < rows; r++) o[c * rows + r] = comp_value(e + c * col_bytes + r * cs, info->ctype, info->normalized);
        }
    } else {
        memset(out, 0, sizeof(double) * count * (size_t)comps);
    }
    const JsonValue* sp = json_get(a, "sparse");
    if (sp) {
        int n = json_get_int(sp, "count", 0);
        const JsonValue* si = json_get(sp, "indices");
        const JsonValue* sv = json_get(sp, "values");
        int ict = json_get_int(si, "componentType", 0), ics = ctype_size(ict);
        size_t ilen, vlen;
        const uint8_t* ip = view_data(d, json_get_int(si, "bufferView", -1), &ilen, NULL);
        const uint8_t* vp = view_data(d, json_get_int(sv, "bufferView", -1), &vlen, NULL);
        size_t ioff = (size_t)json_get_num(si, "byteOffset", 0), voff = (size_t)json_get_num(sv, "byteOffset", 0);
        if (n < 0 || !ip || !vp || !ics || ioff + (size_t)n * (size_t)ics > ilen || voff + (size_t)n * (size_t)elem > vlen)
            return false;
        for (int k = 0; k < n; k++) {
            size_t at = (size_t)comp_value(ip + ioff + (size_t)k * (size_t)ics, ict, false);
            if (at >= count) return false;
            const uint8_t* e = vp + voff + (size_t)k * (size_t)elem;
            for (int c = 0; c < cols; c++)
                for (int r = 0; r < rows; r++)
                    out[at * (size_t)comps + (size_t)(c * rows + r)] = comp_value(e + c * col_bytes + r * cs, info->ctype, info->normalized);
        }
    }
    return true;
}

float* gltf_read_floats(const GltfDoc* d, int index, int* count, int* comps) {
    GltfAccessorInfo info;
    if (!read_accessor(d, index, NULL, &info)) return NULL;
    size_t n = (size_t)info.count * (size_t)info.comps;
    double* tmp = malloc(sizeof(double) * (n ? n : 1));
    float* out = malloc(sizeof(float) * (n ? n : 1));
    bool ok = tmp && out && read_accessor(d, index, tmp, &info);
    if (ok)
        for (size_t i = 0; i < n; i++) out[i] = (float)tmp[i];
    free(tmp);
    if (!ok) {
        free(out);
        return NULL;
    }
    *count = info.count;
    *comps = info.comps;
    return out;
}

uint32_t* gltf_read_uints(const GltfDoc* d, int index, int* count, int* comps) {
    GltfAccessorInfo info;
    if (!read_accessor(d, index, NULL, &info)) return NULL;
    info.normalized = false;
    size_t n = (size_t)info.count * (size_t)info.comps;
    double* tmp = malloc(sizeof(double) * (n ? n : 1));
    uint32_t* out = malloc(sizeof(uint32_t) * (n ? n : 1));
    bool ok = tmp && out && read_accessor(d, index, tmp, &info);
    if (ok) // integers read as is, even when the accessor says normalized (JOINTS never are)
        for (size_t i = 0; i < n; i++) out[i] = tmp[i] < 0 ? 0u : (uint32_t)tmp[i];
    free(tmp);
    if (!ok) {
        free(out);
        return NULL;
    }
    *count = info.count;
    *comps = info.comps;
    return out;
}

// --- Axes and matrices --------------------------------------------------------------------------

mat4 gltf_matrix_in(const float g[16]) {
    mat4 m;
    // Blender's convert_matrix (rows): [g0 -g8 g4 g12] [-g2 g10 -g6 -g14] [g1 -g9 g5 g13] [g3 -g11 g7 g15]
    const float rows[4][4] = { { g[0], -g[8], g[4], g[12] }, { -g[2], g[10], -g[6], -g[14] },
                               { g[1], -g[9], g[5], g[13] }, { g[3], -g[11], g[7], g[15] } };
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) m.m[c * 4 + r] = rows[r][c];
    return m;
}

mat4 gltf_matrix_out(mat4 m) {
    // C * m * C^T with C: x -> x, y -> -z, z -> y (the inverse of gltf_matrix_in)
    mat4 r;
    int map[3] = { 0, 2, 1 };       // Tlender axis of glTF axis i
    float sign[3] = { 1, 1, -1 };   // glTF y = Tlender z, glTF z = -Tlender y
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++) {
            int tc = c < 3 ? map[c] : 3, tr = rr < 3 ? map[rr] : 3;
            float sc = c < 3 ? sign[c] : 1.0f, sr = rr < 3 ? sign[rr] : 1.0f;
            r.m[c * 4 + rr] = m.m[tc * 4 + tr] * sc * sr;
        }
    return r;
}

void gltf_decompose(mat4 m, vec3* t, float q[4], vec3* s) {
    vec3 loc, scale;
    mat4 rot;
    mat4_decompose(m, &loc, &rot, &scale);
    if (t) *t = loc;
    if (s) *s = scale;
    if (q) quat_from_mat4(rot, q);
}

mat4 gltf_trs(vec3 t, const float q[4], vec3 s) {
    mat4 r = mat4_from_quat(q);
    for (int c = 0; c < 3; c++)
        for (int k = 0; k < 3; k++) r.m[c * 4 + k] *= v3_get(s, c);
    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    return r;
}

bool gltf_write_file(const char* path, const void* a, size_t alen, const void* b, size_t blen) {
    char tmp[2100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return false;
    bool ok = (alen == 0 || fwrite(a, 1, alen, f) == alen) && (blen == 0 || fwrite(b, 1, blen, f) == blen);
    if (fclose(f) != 0) ok = false;
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) tl_remove_file(tmp);
    return ok;
}

bool gltf_make_dir(const char* path) {
#ifdef _WIN32
    wchar_t w[1024];
    size_t n = 0;
    for (const unsigned char* p = (const unsigned char*)path; *p && n + 2 < 1024;) { // UTF-8 -> UTF-16
        uint32_t cp = *p++;
        int extra = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
        if (extra) cp &= 0x3Fu >> extra;
        for (int k = 0; k < extra && (*p & 0xC0) == 0x80; k++) cp = cp << 6 | (*p++ & 0x3Fu);
        if (cp >= 0x10000) {
            cp -= 0x10000;
            w[n++] = (wchar_t)(0xD800 + (cp >> 10));
            w[n++] = (wchar_t)(0xDC00 + (cp & 0x3FF));
        } else {
            w[n++] = (wchar_t)cp;
        }
    }
    w[n] = 0;
    return _wmkdir(w) == 0 || errno == EEXIST;
#else
    (void)path;
    return false;
#endif
}

// --- Format ----------------------------------------------------------------------------------

bool gltf_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    return gltf_import_file_ex(s, path, opt, rep, NULL, err, err_cap);
}

static void gltf_defaults(IoImportOptions* imp, IoExportOptions* exp) {
    imp->forward = exp->forward = IO_AXIS_NEG_Z; // glTF is +Y up, the asset faces +Z
    imp->up = exp->up = IO_AXIS_Y;
    imp->merge_vertices = false; // Blender's "Merge Vertices" is off
    exp->bake = true;
    exp->path_mode = IO_PATH_AUTO;
    exp->cameras = exp->lights = false; // Blender's "Cameras" and "Punctual Lights" are off
}

static const char* const GLTF_VARIANTS[] = {
    N_("Binário (.glb)"),
    N_("Separado (.gltf + .bin + texturas)"),
    N_("Embutido (.gltf)"),
};

const IoFormat g_io_gltf = {
    IO_FMT_GLTF, IO_CAT_DEFAULT, "glTF 2.0 (.glb/.gltf/.vrm)", "glb;gltf;vrm",
    N_("O formato da Khronos para a web e motores de jogo (o importador/exportador glTF do Blender)"),
    true, true,
    gltf_import_file, gltf_export_file,
    IO_OPT_MATERIALS | IO_OPT_ANIMATION | IO_OPT_ARMATURES | IO_OPT_CAMERAS | IO_OPT_LIGHTS | IO_OPT_NORMALS | IO_OPT_MERGE_VERTS,
    IO_OPT_SELECTED_ONLY | IO_OPT_VISIBLE_ONLY | IO_OPT_MATERIALS | IO_OPT_ANIMATION | IO_OPT_BAKE | IO_OPT_ARMATURES |
        IO_OPT_APPLY_DEFORM | IO_OPT_CAMERAS | IO_OPT_LIGHTS | IO_OPT_NORMALS | IO_OPT_UVS | IO_OPT_FRAME_RANGE |
        IO_OPT_PATH_MODE | IO_OPT_VARIANT,
    NULL, 0, GLTF_VARIANTS, 3, gltf_defaults,
};
