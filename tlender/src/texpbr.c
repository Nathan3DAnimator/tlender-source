// Importing a PBR material from loose textures (texpbr.h).
#include "texpbr.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_fbx_internal.h"
#include "platform.h"
#include "platform_files.h"

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

static const char* base_name(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

static const char* ext_of(const char* path) {
    const char* b = base_name(path), *d = strrchr(b, '.');
    return d ? d + 1 : "";
}

static bool ieq(const char* a, const char* b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return *a == *b;
}

bool texpbr_is_image(const char* path) {
    static const char* const exts[] = { "png", "jpg", "jpeg", "tga", "exr", "hdr", "bmp", "tif", "tiff" };
    const char* e = ext_of(path);
    for (size_t i = 0; i < sizeof exts / sizeof exts[0]; i++)
        if (ieq(e, exts[i])) return true;
    return false;
}

// --- Names ---

#define MAX_TOK 24
typedef struct Tokens {
    char t[MAX_TOK][32];
    int n;
} Tokens;

// "T_Wall_BaseColor_4K.png" -> t wall base color 4k (separators and lower-to-upper case changes split)
static void tokenize(const char* path, Tokens* out) {
    out->n = 0;
    char s[256];
    snprintf(s, sizeof s, "%s", base_name(path));
    char* dot = strrchr(s, '.');
    if (dot) *dot = '\0';
    size_t len = strlen(s), k = 0;
    char cur[32];
    for (size_t i = 0; i <= len; i++) {
        char c = s[i];
        bool sep = c == '\0' || !isalnum((unsigned char)c);
        bool camel = !sep && k > 0 && isupper((unsigned char)c) && islower((unsigned char)s[i - 1]);
        bool digit_end = !sep && k > 0 && isalpha((unsigned char)c) && isdigit((unsigned char)s[i - 1]) &&
                         !(tolower((unsigned char)c) == 'k' && (i + 1 >= len || !isalnum((unsigned char)s[i + 1])));
        if ((sep || camel || digit_end) && k > 0) {
            cur[k] = '\0';
            if (out->n < MAX_TOK) snprintf(out->t[out->n++], 32, "%s", cur);
            k = 0;
        }
        if (!sep && k + 1 < sizeof cur) cur[k++] = (char)tolower((unsigned char)c);
    }
}

// The last token position (the end of a joined match) where a word is, -1
static int where(const Tokens* t, const char* w) {
    int at = -1;
    for (int i = 0; i < t->n; i++) {
        if (!strcmp(t->t[i], w)) at = i;
        char j[96];
        if (i + 1 < t->n) {
            snprintf(j, sizeof j, "%s%s", t->t[i], t->t[i + 1]);
            if (!strcmp(j, w)) at = i + 1;
        }
        if (i + 2 < t->n) {
            snprintf(j, sizeof j, "%s%s%s", t->t[i], t->t[i + 1], t->t[i + 2]);
            if (!strcmp(j, w)) at = i + 2;
        }
    }
    return at;
}

static int any_at(const Tokens* t, const char* words) { // space separated: the last position of any
    char w[48];
    int best = -1;
    const char* p = words;
    while (*p) {
        size_t n = strcspn(p, " ");
        if (n && n < sizeof w) {
            memcpy(w, p, n);
            w[n] = '\0';
            int a = where(t, w);
            if (a > best) best = a;
        }
        p += n;
        while (*p == ' ') p++;
    }
    return best;
}

static bool any(const Tokens* t, const char* words) { return any_at(t, words) >= 0; }

static int put(TexPbrMap* out, int cap, int n, int ch, int comp, bool inv) {
    if (n >= cap) return n;
    out[n].channel = ch;
    out[n].image_channel = comp;
    out[n].invert = inv;
    out[n].directx = false;
    return n + 1;
}

int texpbr_classify(const char* path, TexPbrMap* out, int cap) {
    if (!path || !texpbr_is_image(path) || cap < 1) return 0;
    Tokens t;
    tokenize(path, &t);
    if (any(&t, "preview thumb thumbnail sphere icon swatch")) return 0;
    // the channel word nearest the end of the name wins ("Metal_Plate_Height" is a height, "Gold_Roughness" a roughness)
    enum { R_ORM, R_MASK, R_NORMAL, R_COLOR, R_ROUGH, R_GLOSS, R_METAL, R_HEIGHT, R_AO, R_EMIT, R_OPACITY, R_SPEC, R_COUNT };
    static const char* const words[R_COUNT] = {
        "occlusionroughnessmetallic orm arm", "maskmap",
        "normal normals nor nrm nrml norm normalgl normaldx normalopengl normaldirectx",
        "basecolor basecolour albedo diffuse diff color colour col alb basecol", "roughness rough rgh",
        "glossiness gloss glossy smoothness", "metallic metalness metal mtl",
        "height displacement disp displace dsp heightmap bump bmp", "ao ambientocclusion occlusion mixedao",
        "emissive emission emit glow", "opacity alpha transparency", "specular spec specularlevel",
    };
    int best = -1, at = -1;
    for (int r = 0; r < R_COUNT; r++) {
        int a = any_at(&t, words[r]);
        if (a > at) { // ties keep the earlier rule (packed maps, then normal...)
            at = a;
            best = r;
        }
    }
    int n = 0;
    switch (best) {
    case R_ORM: // Unreal's ORM (Substance's "Unreal Engine" export), Poly Haven's ARM
        n = put(out, cap, n, TCH_AO, 1, false);
        n = put(out, cap, n, TCH_ROUGHNESS, 2, false);
        return put(out, cap, n, TCH_METALLIC, 3, false);
    case R_MASK: // Unity HDRP's mask map: metallic R, AO G, smoothness A
        n = put(out, cap, n, TCH_METALLIC, 1, false);
        n = put(out, cap, n, TCH_AO, 2, false);
        return put(out, cap, n, TCH_ROUGHNESS, 4, true);
    case R_NORMAL:
        n = put(out, cap, n, TCH_NORMAL, 0, false);
        out[0].directx = any(&t, "dx directx normaldx normaldirectx");
        return n;
    case R_COLOR: return put(out, cap, n, TCH_BASE_COLOR, 0, false);
    case R_ROUGH: return put(out, cap, n, TCH_ROUGHNESS, 0, false);
    case R_GLOSS: return put(out, cap, n, TCH_ROUGHNESS, 0, true);
    case R_METAL: return put(out, cap, n, TCH_METALLIC, 0, false);
    case R_HEIGHT: return put(out, cap, n, TCH_HEIGHT, 0, false);
    case R_AO: return put(out, cap, n, TCH_AO, 0, false);
    case R_EMIT: return put(out, cap, n, TCH_EMISSIVE, 0, false);
    case R_OPACITY: return put(out, cap, n, TCH_OPACITY, 0, false);
    case R_SPEC: return put(out, cap, n, TCH_SPECULAR, 0, false);
    default: return 0;
    }
}

static bool channel_word(const char* w) {
    static const char* const words[] = { "basecolor", "base", "color", "colour", "albedo", "diffuse", "diff", "col", "alb",
                                         "roughness", "rough", "rgh", "glossiness", "gloss", "smoothness", "metallic",
                                         "metalness", "metal", "mtl", "normal", "nor", "nrm", "norm", "gl", "dx", "opengl",
                                         "directx", "height", "displacement", "disp", "bump", "ao", "ambient", "occlusion",
                                         "ambientocclusion", "mixed", "emissive", "emission", "opacity", "alpha", "specular",
                                         "spec", "orm", "arm", "maskmap", "mask", "map", "texture", "tex", "t", "jpg", "jpeg", "png", "exr", "tga", "tif" };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (!strcmp(w, words[i])) return true;
    size_t n = strlen(w); // resolutions and numbers: 2k, 4096, 001
    bool num = n > 0;
    for (size_t i = 0; i < n; i++)
        if (!isdigit((unsigned char)w[i]) && !(i == n - 1 && w[i] == 'k')) num = false;
    return num;
}

void texpbr_name(const char* const* files, int count, char* out, size_t cap) {
    if (!cap) return;
    out[0] = '\0';
    if (count < 1) return;
    // the first file's name pieces (split at '_', '-', ' ', '.'), the trailing channel / resolution pieces dropped
    char s[256];
    snprintf(s, sizeof s, "%s", base_name(files[0]));
    char* dot = strrchr(s, '.');
    if (dot) *dot = '\0';
    for (;;) {
        char* cut = NULL;
        for (char* p = s; *p; p++)
            if (*p == '_' || *p == '-' || *p == ' ' || *p == '.') cut = p;
        const char* piece = cut ? cut + 1 : s;
        Tokens t;
        tokenize(piece, &t);
        bool drop = t.n > 0;
        for (int i = 0; i < t.n; i++) drop &= channel_word(t.t[i]);
        if (!drop || !cut) break;
        *cut = '\0';
    }
    if (strncmp(s, "T_", 2) == 0 && s[2]) memmove(s, s + 2, strlen(s + 2) + 1); // Unreal's texture prefix
    snprintf(out, cap, "%s", s[0] ? s : TR("Material importado"));
}

int texpbr_fill(const char* const* files, int count, bool image_names, TexFill* fill) {
    texfill_default(fill);
    int set = 0;
    int dx_normal = -1, gl_normal = -1;
    bool used[TCH_COUNT] = { 0 };
    for (int i = 0; i < count; i++) {
        TexPbrMap m[4];
        int n = texpbr_classify(files[i], m, 4);
        for (int k = 0; k < n; k++) {
            int ch = m[k].channel;
            if (ch == TCH_NORMAL) {
                if (m[k].directx) {
                    if (dx_normal < 0) dx_normal = i;
                } else if (gl_normal < 0) {
                    gl_normal = i;
                }
                continue;
            }
            if (used[ch]) continue;
            used[ch] = true;
            TexSource* s = &fill->src[ch];
            s->kind = TSRC_IMAGE;
            snprintf(s->image, sizeof s->image, "%s", image_names ? base_name(files[i]) : files[i]);
            s->value[0] = s->value[1] = s->value[2] = 1.0f;
            s->image_channel = (uint8_t)m[k].image_channel;
            s->invert = m[k].invert;
            set++;
        }
    }
    int nf = gl_normal >= 0 ? gl_normal : dx_normal;
    if (nf >= 0) {
        TexSource* s = &fill->src[TCH_NORMAL];
        s->kind = TSRC_IMAGE;
        snprintf(s->image, sizeof s->image, "%s", image_names ? base_name(files[nf]) : files[nf]);
        s->value[0] = s->value[1] = s->value[2] = 1.0f;
        set++;
    }
    if (used[TCH_ROUGHNESS] && !used[TCH_METALLIC]) texsource_uniform(&fill->src[TCH_METALLIC], 0, 0, 0);
    texpbr_name(files, count, fill->material, sizeof fill->material);
    return set;
}

// --- Gathering the files ---

typedef struct Gather {
    char (*files)[TEXPBR_PATH];
    int n, cap;
    const char* dir;
    int depth;
} Gather;

static void gather_dir(const char* dir, Gather* g, int depth);

static void walk_fn(void* user, const TlDirEntry* e) {
    Gather* g = user;
    char path[TEXPBR_PATH];
    snprintf(path, sizeof path, "%s/%s", g->dir, e->name);
    if (e->is_dir) {
        if (g->depth < 1) gather_dir(path, g, g->depth + 1);
        return;
    }
    if (g->n < g->cap && texpbr_is_image(path)) snprintf(g->files[g->n++], TEXPBR_PATH, "%s", path);
}

static void gather_dir(const char* dir, Gather* g, int depth) {
    Gather sub = *g;
    sub.dir = dir;
    sub.depth = depth;
    tl_dir_walk(dir, walk_fn, &sub);
    g->n = sub.n;
}

static uint32_t rd16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t* p) { return rd16(p) | rd16(p + 2) << 16; }

static uint8_t* read_file(const char* path, size_t* n) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = len > 0 ? malloc((size_t)len) : NULL;
    if (d && fread(d, 1, (size_t)len, f) != (size_t)len) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *n = d ? (size_t)len : 0;
    return d;
}

// The images of a zip (stored or deflated entries) written into dir, flattened by name.
static int unzip_images(const char* zip, const char* dir, Gather* g, char* err, size_t err_cap) {
    size_t n = 0;
    uint8_t* d = read_file(zip, &n);
    if (!d) {
        set_err(err, err_cap, TR("Não foi possível ler o arquivo"));
        return -1;
    }
    // the end of central directory record: the last "PK\5\6" within the comment's reach
    long eocd = -1;
    for (long i = (long)n - 22; i >= 0 && i >= (long)n - 22 - 65535; i--)
        if (d[i] == 'P' && d[i + 1] == 'K' && d[i + 2] == 5 && d[i + 3] == 6) {
            eocd = i;
            break;
        }
    if (eocd < 0) {
        free(d);
        set_err(err, err_cap, TR("O arquivo não é um .zip"));
        return -1;
    }
    uint32_t entries = rd16(d + eocd + 10), cd = rd32(d + eocd + 16);
    tl_make_dirs(dir);
    size_t at = cd;
    for (uint32_t e = 0; e < entries && at + 46 <= n && g->n < g->cap; e++) {
        const uint8_t* h = d + at;
        if (rd32(h) != 0x02014b50u) break;
        uint32_t method = rd16(h + 10), csize = rd32(h + 20), usize = rd32(h + 24);
        uint32_t nlen = rd16(h + 28), xlen = rd16(h + 30), clen = rd16(h + 32), lofs = rd32(h + 42);
        char name[512];
        size_t k = nlen < sizeof name - 1 ? nlen : sizeof name - 1;
        if (at + 46 + nlen > n) break;
        memcpy(name, h + 46, k);
        name[k] = '\0';
        at += 46 + (size_t)nlen + xlen + clen;
        if (!texpbr_is_image(name) || strstr(name, "__MACOSX") || usize == 0 || usize > (1u << 30)) continue;
        if ((size_t)lofs + 30 > n || rd32(d + lofs) != 0x04034b50u) continue;
        size_t data = (size_t)lofs + 30 + rd16(d + lofs + 26) + rd16(d + lofs + 28);
        if (data + csize > n) continue;
        uint8_t* out = malloc(usize);
        if (!out) continue;
        bool ok = method == 0 ? (csize == usize && (memcpy(out, d + data, usize), true))
                : method == 8 ? fbx_inflate_raw(d + data, csize, out, usize)
                              : false;
        if (ok) {
            char path[TEXPBR_PATH];
            snprintf(path, sizeof path, "%s/%s", dir, base_name(name));
            FILE* f = tl_fopen(path, "wb");
            if (f) {
                ok = fwrite(out, 1, usize, f) == usize;
                fclose(f);
                if (ok) snprintf(g->files[g->n++], TEXPBR_PATH, "%s", path);
            }
        }
        free(out);
    }
    free(d);
    return g->n;
}

int texpbr_gather(const char* path, const char* extract_dir, char (*files)[TEXPBR_PATH], int cap, char* err, size_t err_cap) {
    Gather g = { files, 0, cap, path, 0 };
    bool dir = false;
    uint64_t size = 0;
    int64_t mt = 0;
    if (!tl_file_stat(path, &size, &mt, &dir)) {
        set_err(err, err_cap, TR("O arquivo não existe"));
        return -1;
    }
    if (dir) {
        gather_dir(path, &g, 0);
        return g.n;
    }
    if (ieq(ext_of(path), "zip")) {
        if (!extract_dir || !extract_dir[0]) {
            set_err(err, err_cap, TR("Sem pasta para extrair"));
            return -1;
        }
        return unzip_images(path, extract_dir, &g, err, err_cap);
    }
    if (ieq(ext_of(path), "sbsar") || ieq(ext_of(path), "spsm") || ieq(ext_of(path), "spmsk")) {
        set_err(err, err_cap, TR("Arquivos .sbsar, .spsm e .spmsk do Substance precisam do Substance Engine: exporte as texturas "
                                 "do material (PNG) e importe a pasta delas"));
        return -1;
    }
    if (texpbr_is_image(path) && cap > 0) {
        snprintf(files[0], TEXPBR_PATH, "%s", path);
        return 1;
    }
    set_err(err, err_cap, TR("Nenhuma textura reconhecida"));
    return -1;
}
