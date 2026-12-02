// Cryptomatte passes (cryptomatte.h).
#include "cryptomatte.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mesh.h"
#include "movieclip.h"
#include "platform.h"
#include "retopo.h"
#include "scene.h"

// --- Hash ---------------------------------------------------------------------------------------------------------------

// MurmurHash3_x86_32 (Austin Appleby, public domain), seed 0: the hash the Cryptomatte specification names.
uint32_t crypto_hash(const char* name) {
    const uint8_t* data = (const uint8_t*)name;
    size_t len = strlen(name), nblocks = len / 4;
    uint32_t h = 0;
    const uint32_t c1 = 0xcc9e2d51u, c2 = 0x1b873593u;
    for (size_t i = 0; i < nblocks; i++) {
        uint32_t k = (uint32_t)data[i * 4] | (uint32_t)data[i * 4 + 1] << 8 | (uint32_t)data[i * 4 + 2] << 16 | (uint32_t)data[i * 4 + 3] << 24;
        k *= c1;
        k = (k << 15) | (k >> 17);
        k *= c2;
        h ^= k;
        h = (h << 13) | (h >> 19);
        h = h * 5 + 0xe6546b64u;
    }
    const uint8_t* tail = data + nblocks * 4;
    uint32_t k = 0;
    switch (len & 3) {
    case 3: k ^= (uint32_t)tail[2] << 16; // fallthrough
    case 2: k ^= (uint32_t)tail[1] << 8;  // fallthrough
    case 1:
        k ^= tail[0];
        k *= c1;
        k = (k << 15) | (k >> 17);
        k *= c2;
        h ^= k;
    }
    h ^= (uint32_t)len;
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    return h;
}

// The specification's conversion: the hash's bits as a float with the exponent kept out of 0 (denormals) and 255
// (infinity, NaN), so that no reader or filter changes the value.
float crypto_hash_float(uint32_t hash) {
    uint32_t mantissa = hash & ((1u << 23) - 1u), exponent = (hash >> 23) & 255u, sign = hash >> 31;
    if (exponent < 1u) exponent = 1u;
    if (exponent > 254u) exponent = 254u;
    uint32_t bits = (sign << 31) | (exponent << 23) | mantissa;
    float f;
    memcpy(&f, &bits, sizeof f);
    return f;
}

float crypto_name_id(const char* name) { return crypto_hash_float(crypto_hash(name)); }

const char* crypto_kind_name(int kind) {
    static const char* const N[CRYPTO_KIND_COUNT] = { "CryptoObject", "CryptoMaterial", "CryptoAsset" };
    return kind >= 0 && kind < CRYPTO_KIND_COUNT ? N[kind] : "CryptoObject";
}

const char* crypto_kind_label(int kind) {
    static const char* const N[CRYPTO_KIND_COUNT] = { N_("Objeto"), N_("Material"), N_("Asset") };
    return kind >= 0 && kind < CRYPTO_KIND_COUNT ? N[kind] : N[0];
}

void crypto_layer_key(const char* layer_name, char out[8]) {
    uint32_t h = crypto_hash(layer_name);
    snprintf(out, 8, "%08x", h); // the first 7 digits
    out[7] = '\0';
}

// --- The pass -----------------------------------------------------------------------------------------------------------

typedef struct CryptoJob {
    RenderCamera cam;
    RetopoSurface surf;
    const float* tri_id; // per triangle: its id in this pass (0: none, e.g. a holdout)
    int* center;         // per pixel: the triangle under its center (-1: nothing)
    int aa;
    CryptoPass* out;
    volatile int* cancel;
} CryptoJob;

static void cj_ray(const RenderCamera* c, float x, float y, vec3* o, vec3* d) {
    float sx = (2.0f * x / (float)c->width - 1.0f) * c->half_w + c->off_x;
    float sy = (1.0f - 2.0f * y / (float)c->height) * c->half_h + c->off_y;
    if (c->ortho) {
        *o = v3_add(c->pos, v3_add(v3_scale(c->right, sx), v3_scale(c->up, sy)));
        *d = c->fwd;
    } else {
        *o = c->pos;
        *d = v3_norm(v3_add(c->fwd, v3_add(v3_scale(c->right, sx), v3_scale(c->up, sy))));
    }
}

static int cj_hit(const CryptoJob* j, float x, float y) {
    vec3 o, d, hit, hn;
    uint32_t tri = 0;
    cj_ray(&j->cam, x, y, &o, &d);
    float t = retopo_surface_ray(&j->surf, o, d, &hit, &hn, &tri);
    return t < 0 ? -1 : (int)tri;
}

static void cj_center_row(void* arg, int y) {
    CryptoJob* j = arg;
    if (track_cancelled(j->cancel)) return;
    int w = j->out->w;
    for (int x = 0; x < w; x++) j->center[(size_t)y * w + x] = cj_hit(j, x + 0.5f, y + 0.5f);
}

static float cj_id(const CryptoJob* j, int tri) { return tri < 0 ? 0.0f : j->tri_id[tri]; }

static void cj_row(void* arg, int y) {
    CryptoJob* j = arg;
    if (track_cancelled(j->cancel)) return;
    CryptoPass* P = j->out;
    int w = P->w, h = P->h, L = P->levels;
    for (int x = 0; x < w; x++) {
        float* r = P->ranks + ((size_t)y * w + x) * L * 2;
        float c = cj_id(j, j->center[(size_t)y * w + x]);
        bool edge = false;
        for (int dy = -1; dy <= 1 && !edge; dy++)
            for (int dx = -1; dx <= 1 && !edge; dx++) {
                int xx = x + dx, yy = y + dy;
                if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                edge = cj_id(j, j->center[(size_t)yy * w + xx]) != c;
            }
        if (!edge) { // the same id all around: the whole pixel is its
            if (c != 0.0f) r[0] = c, r[1] = 1.0f;
            continue;
        }
        float ids[CRYPTO_MAX_LEVELS * 4];
        int counts[CRYPTO_MAX_LEVELS * 4], n = 0, aa = j->aa;
        for (int sy = 0; sy < aa; sy++)
            for (int sx = 0; sx < aa; sx++) {
                float id = cj_id(j, cj_hit(j, x + (sx + 0.5f) / (float)aa, y + (sy + 0.5f) / (float)aa));
                if (id == 0.0f) continue;
                int k = 0;
                while (k < n && ids[k] != id) k++;
                if (k == n) {
                    if (n == CRYPTO_MAX_LEVELS * 4) continue;
                    ids[n] = id, counts[n] = 0, n++;
                }
                counts[k]++;
            }
        for (int l = 0; l < L; l++) { // the best coverages first
            int best = -1;
            for (int k = 0; k < n; k++)
                if (counts[k] > 0 && (best < 0 || counts[k] > counts[best])) best = k;
            if (best < 0) break;
            r[l * 2] = ids[best];
            r[l * 2 + 1] = (float)counts[best] / (float)(aa * aa);
            counts[best] = 0;
        }
    }
}

static int manifest_add(CryptoPass* p, const char* name, uint32_t hash, int* cap) {
    for (int i = 0; i < p->name_count; i++)
        if (p->hashes[i] == hash && strcmp(p->names[i], name) == 0) return i;
    if (p->name_count == *cap) {
        int nc = *cap ? *cap * 2 : 64;
        char (*nn)[CRYPTO_NAME_LEN] = realloc(p->names, sizeof(*p->names) * (size_t)nc);
        uint32_t* nh = realloc(p->hashes, sizeof(uint32_t) * (size_t)nc);
        if (nn) p->names = nn;
        if (nh) p->hashes = nh;
        if (!nn || !nh) return -1;
        *cap = nc;
    }
    snprintf(p->names[p->name_count], CRYPTO_NAME_LEN, "%s", name);
    p->hashes[p->name_count] = hash;
    return p->name_count++;
}

void crypto_pass_free(CryptoPass* p) {
    free(p->ranks), free(p->names), free(p->hashes);
    memset(p, 0, sizeof *p);
}

bool crypto_render(const Scene* s, const RenderCamera* cam, int kind, int levels, int aa, volatile int* cancel, CryptoPass* out) {
    memset(out, 0, sizeof *out);
    int w = cam->width, h = cam->height;
    if (w <= 0 || h <= 0 || kind < 0 || kind >= CRYPTO_KIND_COUNT) return false;
    if (levels < 2) levels = 2;
    if (levels > CRYPTO_MAX_LEVELS) levels = CRYPTO_MAX_LEVELS;
    if (aa < 1) aa = 1;
    if (aa > 8) aa = 8;
    out->kind = kind, out->w = w, out->h = h, out->levels = levels;
    out->ranks = calloc((size_t)w * h * levels * 2, sizeof(float));
    if (!out->ranks) return false;
    // the rendered meshes as one soup of world triangles, each with its id
    vec3* v = NULL;
    uint32_t (*t)[3] = NULL;
    float* tid = NULL;
    size_t nv = 0, nt = 0, vcap = 0, tcap = 0;
    int mcap = 0;
    bool ok = true;
    for (int i = 0; i < s->object_count && ok; i++) {
        const Object* o = &s->objects[i];
        if (!object_has_mesh(o) || !object_renders(o)) continue;
        const Mesh* m = object_eval_mesh(s, o);
        if (!m || !m->tri_count) continue;
        if (nv + m->rvert_count > vcap) {
            vcap = (nv + m->rvert_count) * 3 / 2 + 1024;
            vec3* n2 = realloc(v, sizeof(vec3) * vcap);
            if (!n2) ok = false;
            else v = n2;
        }
        if (ok && nt + m->tri_count > tcap) {
            tcap = (nt + m->tri_count) * 3 / 2 + 1024;
            uint32_t (*t2)[3] = realloc(t, sizeof(*t) * tcap);
            float* i2 = realloc(tid, sizeof(float) * tcap);
            if (t2) t = t2;
            if (i2) tid = i2;
            if (!t2 || !i2) ok = false;
        }
        if (!ok) break;
        // the object's id: its name, or its topmost parent's (asset); a holdout has none
        float oid = 0.0f;
        if (!o->rl_holdout && kind != CRYPTO_MATERIAL) {
            const Object* named = o;
            for (int guard = 0; kind == CRYPTO_ASSET && named->parent >= 0 && named->parent < s->object_count && guard < 256; guard++)
                named = &s->objects[named->parent];
            uint32_t hh = crypto_hash(named->name);
            if (manifest_add(out, named->name, hh, &mcap) < 0) ok = false;
            oid = crypto_hash_float(hh);
        }
        float slot_id[TL_MAX_SLOTS];
        for (int k = 0; k < TL_MAX_SLOTS; k++) slot_id[k] = 0.0f;
        for (int k = 0; kind == CRYPTO_MATERIAL && !o->rl_holdout && k < o->slot_count && k < TL_MAX_SLOTS; k++) {
            int mi = o->mat_slots[k];
            if (mi < 0 || mi >= s->material_count) continue;
            uint32_t hh = crypto_hash(s->materials[mi].name);
            if (manifest_add(out, s->materials[mi].name, hh, &mcap) < 0) ok = false;
            slot_id[k] = crypto_hash_float(hh);
        }
        mat4 W = object_matrix(o);
        uint32_t base = (uint32_t)nv;
        for (uint32_t k = 0; k < m->rvert_count; k++)
            v[nv++] = mat4_mul_point(W, v3(m->rverts[k].pos[0], m->rverts[k].pos[1], m->rverts[k].pos[2]));
        for (uint32_t k = 0; k < m->tri_count; k++) {
            for (int c = 0; c < 3; c++) t[nt][c] = base + m->rindices[k * 3 + c];
            float id = oid;
            if (kind == CRYPTO_MATERIAL) {
                uint32_t f = m->tri_face ? m->tri_face[k] : 0;
                int slot = m->face_mat && f < m->face_count ? m->face_mat[f] : 0;
                id = slot >= 0 && slot < TL_MAX_SLOTS ? slot_id[slot] : 0.0f;
            }
            tid[nt++] = id;
        }
    }
    CryptoJob j;
    memset(&j, 0, sizeof j);
    j.cam = *cam;
    j.tri_id = tid;
    j.aa = aa;
    j.out = out;
    j.cancel = cancel;
    j.center = ok ? malloc(sizeof(int) * (size_t)w * h) : NULL;
    ok = ok && j.center;
    if (ok && nt > 0) {
        ok = retopo_surface_build_raw(&j.surf, v, (uint32_t)nv, (const uint32_t (*)[3])t, (uint32_t)nt);
        if (ok) {
            tl_parallel_for(h, cj_center_row, &j);
            tl_parallel_for(h, cj_row, &j);
            retopo_surface_free(&j.surf);
        }
    }
    free(j.center);
    free(v), free(t), free(tid);
    if (!ok || track_cancelled(cancel)) {
        crypto_pass_free(out);
        return false;
    }
    return true;
}

// --- Mattes -------------------------------------------------------------------------------------------------------------

int crypto_parse_ids(const char* list, float* ids, int cap) {
    int n = 0;
    const char* p = list ? list : "";
    while (*p && n < cap) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        const char* e = p;
        while (*e && *e != ',') e++;
        const char* last = e;
        while (last > p && last[-1] == ' ') last--;
        char name[CRYPTO_NAME_LEN + 16];
        size_t len = (size_t)(last - p);
        if (len >= sizeof name) len = sizeof name - 1;
        memcpy(name, p, len);
        name[len] = '\0';
        if (name[0] == '<' && len > 2 && name[len - 1] == '>') ids[n++] = (float)strtod(name + 1, NULL);
        else if (len) ids[n++] = crypto_name_id(name);
        p = e;
    }
    return n;
}

static bool list_has(const char* list, const char* name, size_t* at, size_t* end) {
    const char* p = list;
    size_t nl = strlen(name);
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        const char* e = p;
        while (*e && *e != ',') e++;
        const char* last = e;
        while (last > p && last[-1] == ' ') last--;
        if ((size_t)(last - p) == nl && nl && memcmp(p, name, nl) == 0) {
            if (at) *at = (size_t)(p - list);
            if (end) *end = (size_t)(e - list);
            return true;
        }
        p = e;
    }
    return false;
}

bool crypto_list_add(char* list, size_t cap, const char* name) {
    if (!name || !name[0] || strchr(name, ',') || list_has(list, name, NULL, NULL)) return false;
    size_t n = strlen(list), nl = strlen(name);
    if (n + nl + 2 >= cap) return false;
    if (n) list[n++] = ',';
    memcpy(list + n, name, nl + 1);
    return true;
}

bool crypto_list_remove(char* list, size_t cap, const char* name) {
    (void)cap;
    size_t at, end;
    if (!name || !list_has(list, name, &at, &end)) return false;
    if (list[end] == ',') end++; // its comma
    else if (at > 0) { // the last one: the comma before it
        while (at > 0 && (list[at - 1] == ' ' || list[at - 1] == ',')) at--;
    }
    memmove(list + at, list + end, strlen(list + end) + 1);
    return true;
}

void crypto_matte(const CryptoPass* p, const float* ids, int n, float* matte) {
    size_t np = (size_t)p->w * p->h;
    int L = p->levels;
    for (size_t i = 0; i < np; i++) {
        const float* r = p->ranks + i * L * 2;
        float m = 0.0f;
        for (int l = 0; l < L; l++) {
            if (r[l * 2 + 1] <= 0.0f) break;
            for (int k = 0; k < n; k++)
                if (r[l * 2] == ids[k]) {
                    m += r[l * 2 + 1];
                    break;
                }
        }
        matte[i] = m > 1.0f ? 1.0f : m;
    }
}

float crypto_pick(const CryptoPass* p, int x, int y) {
    if (!p->ranks || x < 0 || y < 0 || x >= p->w || y >= p->h) return 0.0f;
    const float* r = p->ranks + ((size_t)y * p->w + x) * p->levels * 2;
    return r[1] > 0.0f ? r[0] : 0.0f;
}

const char* crypto_name_of(const CryptoPass* p, float id) {
    for (int i = 0; i < p->name_count; i++)
        if (crypto_hash_float(p->hashes[i]) == id) return p->names[i];
    return NULL;
}

char* crypto_manifest_json(const CryptoPass* p) {
    size_t cap = 3;
    for (int i = 0; i < p->name_count; i++) cap += strlen(p->names[i]) * 2 + 16;
    char* out = malloc(cap);
    if (!out) return NULL;
    size_t n = 0;
    out[n++] = '{';
    for (int i = 0; i < p->name_count; i++) {
        if (i) out[n++] = ',';
        out[n++] = '"';
        for (const char* c = p->names[i]; *c; c++) {
            if (*c == '"' || *c == '\\') out[n++] = '\\';
            out[n++] = *c;
        }
        n += (size_t)snprintf(out + n, cap - n, "\":\"%08x\"", p->hashes[i]);
    }
    out[n++] = '}';
    out[n] = '\0';
    return out;
}
