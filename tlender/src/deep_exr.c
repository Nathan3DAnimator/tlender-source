// Deep EXR: samples from the scene and the deepscanline file (deep_exr.h).
#include "deep_exr.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "imageout_internal.h"
#include "io_fbx_internal.h"
#include "mesh.h"
#include "movieclip.h"
#include "platform.h"
#include "platform_files.h"
#include "retopo.h"
#include "scene.h"

// --- Samples from the geometry ------------------------------------------------------------------------------------------

typedef struct DeepRow {
    uint32_t* count; // per pixel of the row
    float *z, *a;
    int n, cap;
    bool fail;
} DeepRow;

typedef struct DeepJob {
    RenderCamera cam;
    RetopoSurface surf;
    const int* tri_obj; // per triangle: its object
    int* center;        // per pixel: the object under its center (-1: nothing)
    float* center_z;
    int aa, w, h;
    DeepRow* rows;
    volatile int* cancel;
} DeepJob;

static int dj_hit(const DeepJob* j, float x, float y, float* z) {
    const RenderCamera* c = &j->cam;
    float sx = (2.0f * x / (float)c->width - 1.0f) * c->half_w + c->off_x;
    float sy = (1.0f - 2.0f * y / (float)c->height) * c->half_h + c->off_y;
    vec3 o = c->pos, d = c->fwd, hit, hn;
    if (c->ortho) o = v3_add(c->pos, v3_add(v3_scale(c->right, sx), v3_scale(c->up, sy)));
    else d = v3_norm(v3_add(c->fwd, v3_add(v3_scale(c->right, sx), v3_scale(c->up, sy))));
    uint32_t tri = 0;
    float t = retopo_surface_ray(&j->surf, o, d, &hit, &hn, &tri);
    if (t < 0) return -1;
    *z = t * v3_dot(d, c->fwd);
    return j->tri_obj[tri];
}

static void dj_center_row(void* arg, int y) {
    DeepJob* j = arg;
    if (track_cancelled(j->cancel)) return;
    for (int x = 0; x < j->w; x++) {
        float z = 0.0f;
        j->center[(size_t)y * j->w + x] = dj_hit(j, x + 0.5f, y + 0.5f, &z);
        j->center_z[(size_t)y * j->w + x] = z;
    }
}

static bool row_push(DeepRow* r, float z, float a) {
    if (r->n == r->cap) {
        int nc = r->cap ? r->cap * 2 : 256;
        float* nz = realloc(r->z, sizeof(float) * (size_t)nc);
        float* na = realloc(r->a, sizeof(float) * (size_t)nc);
        if (nz) r->z = nz;
        if (na) r->a = na;
        if (!nz || !na) {
            r->fail = true;
            return false;
        }
        r->cap = nc;
    }
    r->z[r->n] = z;
    r->a[r->n++] = a;
    return true;
}

static void dj_row(void* arg, int y) {
    DeepJob* j = arg;
    DeepRow* r = &j->rows[y];
    if (track_cancelled(j->cancel)) return;
    int w = j->w, h = j->h;
    r->count = calloc((size_t)w, sizeof(uint32_t));
    if (!r->count) {
        r->fail = true;
        return;
    }
    for (int x = 0; x < w; x++) {
        int c = j->center[(size_t)y * w + x];
        bool edge = false;
        for (int dy = -1; dy <= 1 && !edge; dy++)
            for (int dx = -1; dx <= 1 && !edge; dx++) {
                int xx = x + dx, yy = y + dy;
                if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                edge = j->center[(size_t)yy * w + xx] != c;
            }
        if (!edge) { // one thing under the whole pixel
            row_push(r, c >= 0 ? j->center_z[(size_t)y * w + x] : DEEP_FAR, 1.0f);
            r->count[x] = 1;
            continue;
        }
        enum { MAXO = 32 };
        int obj[MAXO], cnt[MAXO], n = 0, aa = j->aa, miss = 0;
        float zmin[MAXO];
        for (int sy = 0; sy < aa; sy++)
            for (int sx = 0; sx < aa; sx++) {
                float z = 0.0f;
                int o = dj_hit(j, x + (sx + 0.5f) / (float)aa, y + (sy + 0.5f) / (float)aa, &z);
                if (o < 0) {
                    miss++;
                    continue;
                }
                int k = 0;
                while (k < n && obj[k] != o) k++;
                if (k == n) {
                    if (n == MAXO) continue;
                    obj[n] = o, cnt[n] = 0, zmin[n] = z, n++;
                }
                cnt[k]++;
                if (z < zmin[k]) zmin[k] = z;
            }
        for (int done = 0; done < n; done++) { // nearest first
            int best = -1;
            for (int k = 0; k < n; k++)
                if (cnt[k] > 0 && (best < 0 || zmin[k] < zmin[best])) best = k;
            if (best < 0) break;
            row_push(r, zmin[best], (float)cnt[best] / (float)(aa * aa));
            cnt[best] = 0;
            r->count[x]++;
        }
        if (miss > 0) { // what is left of the pixel sees no mesh: the far sample
            row_push(r, DEEP_FAR, (float)miss / (float)(aa * aa));
            r->count[x]++;
        }
    }
}

void deep_free(DeepImage* d) {
    free(d->offset), free(d->z), free(d->a), free(d->rgb);
    memset(d, 0, sizeof *d);
}

bool deep_from_scene(const Scene* s, const RenderCamera* cam, int aa, volatile int* cancel, DeepImage* out) {
    memset(out, 0, sizeof *out);
    int w = cam->width, h = cam->height;
    if (w <= 0 || h <= 0) return false;
    if (aa < 1) aa = 1;
    if (aa > 8) aa = 8;
    vec3* v = NULL;
    uint32_t (*t)[3] = NULL;
    int* tobj = NULL;
    size_t nv = 0, nt = 0, vcap = 0, tcap = 0;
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
            int* o2 = realloc(tobj, sizeof(int) * tcap);
            if (t2) t = t2;
            if (o2) tobj = o2;
            if (!t2 || !o2) ok = false;
        }
        if (!ok) break;
        mat4 W = object_matrix(o);
        uint32_t base = (uint32_t)nv;
        for (uint32_t k = 0; k < m->rvert_count; k++)
            v[nv++] = mat4_mul_point(W, v3(m->rverts[k].pos[0], m->rverts[k].pos[1], m->rverts[k].pos[2]));
        for (uint32_t k = 0; k < m->tri_count; k++) {
            for (int c = 0; c < 3; c++) t[nt][c] = base + m->rindices[k * 3 + c];
            tobj[nt++] = i;
        }
    }
    DeepJob j;
    memset(&j, 0, sizeof j);
    j.cam = *cam;
    j.tri_obj = tobj;
    j.aa = aa, j.w = w, j.h = h;
    j.cancel = cancel;
    j.center = ok ? malloc(sizeof(int) * (size_t)w * h) : NULL;
    j.center_z = ok ? malloc(sizeof(float) * (size_t)w * h) : NULL;
    j.rows = ok ? calloc((size_t)h, sizeof *j.rows) : NULL;
    ok = ok && j.center && j.center_z && j.rows;
    bool built = false;
    if (ok && nt > 0) ok = built = retopo_surface_build_raw(&j.surf, v, (uint32_t)nv, (const uint32_t (*)[3])t, (uint32_t)nt);
    if (ok) {
        if (built) tl_parallel_for(h, dj_center_row, &j);
        else
            for (size_t p = 0; p < (size_t)w * h; p++) j.center[p] = -1, j.center_z[p] = 0.0f;
        tl_parallel_for(h, dj_row, &j);
    }
    if (built) retopo_surface_free(&j.surf);
    uint64_t total = 0;
    for (int y = 0; ok && y < h; y++) {
        ok = !j.rows[y].fail && j.rows[y].count;
        total += (uint64_t)j.rows[y].n;
    }
    ok = ok && total < 0x7fffffffu && !track_cancelled(cancel);
    if (ok) {
        out->w = w, out->h = h, out->total = (uint32_t)total;
        out->offset = malloc(sizeof(uint32_t) * ((size_t)w * h + 1));
        out->z = malloc(sizeof(float) * (size_t)(total ? total : 1));
        out->a = malloc(sizeof(float) * (size_t)(total ? total : 1));
        ok = out->offset && out->z && out->a;
    }
    uint32_t at = 0;
    for (int y = 0; ok && y < h; y++) {
        const DeepRow* r = &j.rows[y];
        memcpy(out->z + at, r->z, sizeof(float) * (size_t)r->n);
        memcpy(out->a + at, r->a, sizeof(float) * (size_t)r->n);
        uint32_t o = at;
        for (int x = 0; x < w; x++) {
            out->offset[(size_t)y * w + x] = o;
            o += r->count[x];
        }
        at += (uint32_t)r->n;
    }
    if (ok) out->offset[(size_t)w * h] = at;
    for (int y = 0; j.rows && y < h; y++) free(j.rows[y].count), free(j.rows[y].z), free(j.rows[y].a);
    free(j.rows), free(j.center), free(j.center_z);
    free(v), free(t), free(tobj);
    if (!ok) deep_free(out);
    return ok;
}

bool deep_shade(DeepImage* d, const float* rgb, const float* alpha) {
    free(d->rgb);
    d->rgb = malloc(sizeof(float) * 3 * (size_t)(d->total ? d->total : 1));
    if (!d->rgb) return false;
    size_t np = (size_t)d->w * d->h;
    for (size_t p = 0; p < np; p++) {
        uint32_t b = d->offset[p], e = d->offset[p + 1];
        const float* c = rgb + p * 3;
        float ar = alpha ? alpha[p] : 1.0f;
        // each sample's share of the pixel: by coverage; with a transparent film the far sample (no mesh) takes none,
        // unless the pixel has nothing else (a volume, a light seen directly)
        float geo = 0.0f;
        for (uint32_t i = b; i < e; i++)
            if (d->z[i] < DEEP_FAR) geo += d->a[i];
        float tr = 1.0f; // what is still seen through the samples in front
        for (uint32_t i = b; i < e; i++) {
            float cov = d->a[i], share, ca;
            bool far_s = d->z[i] >= DEEP_FAR;
            if (!alpha) share = cov, ca = cov;
            else if (geo > 0.0f) share = far_s ? 0.0f : cov / geo, ca = share * ar;
            else share = 1.0f, ca = ar;
            if (ca > tr) ca = tr;
            float inv = tr > 1e-6f ? 1.0f / tr : 0.0f;
            d->a[i] = ca * inv;
            for (int k = 0; k < 3; k++) d->rgb[i * 3 + k] = c[k] * share * inv;
            tr -= ca;
            if (tr < 0.0f) tr = 0.0f;
        }
    }
    return true;
}

void deep_flatten(const DeepImage* d, float* rgba) {
    size_t np = (size_t)d->w * d->h;
    for (size_t p = 0; p < np; p++) {
        float tr = 1.0f, o[4] = { 0, 0, 0, 0 };
        for (uint32_t i = d->offset[p]; i < d->offset[p + 1]; i++) {
            for (int k = 0; k < 3; k++) o[k] += (d->rgb ? d->rgb[i * 3 + k] : 0.0f) * tr;
            o[3] += d->a[i] * tr;
            tr *= 1.0f - d->a[i];
        }
        memcpy(rgba + p * 4, o, sizeof o);
    }
}

// --- The file -----------------------------------------------------------------------------------------------------------

typedef struct Buf {
    uint8_t* p;
    size_t n, cap;
    bool fail;
} Buf;

static void bput(Buf* b, const void* d, size_t n) {
    if (b->fail) return;
    if (b->n + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 1 << 16;
        while (nc < b->n + n) nc *= 2;
        uint8_t* np = realloc(b->p, nc);
        if (!np) {
            b->fail = true;
            return;
        }
        b->p = np, b->cap = nc;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void bu32(Buf* b, uint32_t v) {
    uint8_t x[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    bput(b, x, 4);
}
static void bu64(Buf* b, uint64_t v) {
    bu32(b, (uint32_t)v);
    bu32(b, (uint32_t)(v >> 32));
}
static void bf32(Buf* b, float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    bu32(b, u);
}
static void battr(Buf* b, const char* name, const char* type, uint32_t size) {
    bput(b, name, strlen(name) + 1);
    bput(b, type, strlen(type) + 1);
    bu32(b, size);
}

// OpenEXR's zip packing of a block: the bytes reordered (even ones, then odd ones) and delta coded, then deflate; the
// block stays raw when that is not smaller.
static uint8_t* zips_pack(const uint8_t* raw, size_t n, size_t* out_len) {
    *out_len = n;
    if (n < 16) return NULL;
    uint8_t* tmp = malloc(n);
    if (!tmp) return NULL;
    uint8_t* t1 = tmp;
    uint8_t* t2 = tmp + (n + 1) / 2;
    for (size_t i = 0; i < n; i += 2) {
        *t1++ = raw[i];
        if (i + 1 < n) *t2++ = raw[i + 1];
    }
    int p = tmp[0];
    for (size_t i = 1; i < n; i++) {
        int dlt = (int)tmp[i] - p + (128 + 256);
        p = tmp[i];
        tmp[i] = (uint8_t)dlt;
    }
    size_t zl = 0;
    uint8_t* z = fbx_deflate(tmp, n, &zl);
    free(tmp);
    if (!z || zl >= n) {
        free(z);
        return NULL;
    }
    *out_len = zl;
    return z;
}

static bool zips_unpack(const uint8_t* in, size_t in_len, uint8_t* out, size_t n) {
    if (in_len == n) {
        memcpy(out, in, n);
        return true;
    }
    uint8_t* tmp = malloc(n ? n : 1);
    if (!tmp || !fbx_inflate(in, in_len, tmp, n)) {
        free(tmp);
        return false;
    }
    for (size_t i = 1; i < n; i++) tmp[i] = (uint8_t)(tmp[i - 1] + tmp[i] - 128);
    const uint8_t* t1 = tmp;
    const uint8_t* t2 = tmp + (n + 1) / 2;
    for (size_t i = 0; i < n; i += 2) {
        out[i] = *t1++;
        if (i + 1 < n) out[i + 1] = *t2++;
    }
    free(tmp);
    return true;
}

static float half_to_float(uint16_t hv) {
    uint32_t s = (uint32_t)(hv >> 15) << 31, e = (hv >> 10) & 31u, m = hv & 1023u, u;
    if (e == 0) {
        if (m == 0) u = s;
        else {
            int sh = 0;
            while (!(m & 1024u)) m <<= 1, sh++;
            u = s | (uint32_t)(127 - 15 - sh + 1) << 23 | (m & 1023u) << 13;
        }
    } else if (e == 31) u = s | 0x7f800000u | m << 13;
    else u = s | (e + 127 - 15) << 23 | m << 13;
    float f;
    memcpy(&f, &u, 4);
    return f;
}

// The channels in the file's order (sorted by name): A, B, G, R, Z
static const char* const DEEP_CH[5] = { "A", "B", "G", "R", "Z" };

bool deep_exr_write(const char* path, const DeepImage* d, bool full_float, char* err, size_t err_cap) {
    int w = d->w, h = d->h;
    if (w <= 0 || h <= 0 || !d->offset || !d->rgb) {
        if (err && err_cap) snprintf(err, err_cap, "%s", N_("Deep EXR: sem amostras"));
        return false;
    }
    Buf b;
    memset(&b, 0, sizeof b);
    static const uint8_t magic[8] = { 0x76, 0x2f, 0x31, 0x01, 2, 0x08, 0, 0 }; // version 2, the "deep data" bit
    bput(&b, magic, 8);
    uint32_t chsize = 1;
    for (int k = 0; k < 5; k++) chsize += (uint32_t)strlen(DEEP_CH[k]) + 1 + 16;
    battr(&b, "channels", "chlist", chsize);
    for (int k = 0; k < 5; k++) {
        bput(&b, DEEP_CH[k], strlen(DEEP_CH[k]) + 1);
        bu32(&b, k == 4 || full_float ? 2u : 1u); // Z always a 32-bit float
        bu32(&b, 0);
        bu32(&b, 1);
        bu32(&b, 1);
    }
    bput(&b, "", 1);
    battr(&b, "chunkCount", "int", 4);
    bu32(&b, (uint32_t)h);
    battr(&b, "compression", "compression", 1);
    bput(&b, "\x02", 1); // ZIPS
    battr(&b, "dataWindow", "box2i", 16);
    bu32(&b, 0), bu32(&b, 0), bu32(&b, (uint32_t)(w - 1)), bu32(&b, (uint32_t)(h - 1));
    battr(&b, "displayWindow", "box2i", 16);
    bu32(&b, 0), bu32(&b, 0), bu32(&b, (uint32_t)(w - 1)), bu32(&b, (uint32_t)(h - 1));
    battr(&b, "lineOrder", "lineOrder", 1);
    bput(&b, "", 1);
    uint32_t maxs = 0;
    for (size_t p = 0; p < (size_t)w * h; p++) {
        uint32_t n = d->offset[p + 1] - d->offset[p];
        if (n > maxs) maxs = n;
    }
    battr(&b, "maxSamplesPerPixel", "int", 4);
    bu32(&b, maxs);
    battr(&b, "pixelAspectRatio", "float", 4);
    bf32(&b, 1.0f);
    battr(&b, "screenWindowCenter", "v2f", 8);
    bf32(&b, 0.0f), bf32(&b, 0.0f);
    battr(&b, "screenWindowWidth", "float", 4);
    bf32(&b, 1.0f);
    battr(&b, "type", "string", 12);
    bput(&b, "deepscanline", 12);
    battr(&b, "version", "int", 4);
    bu32(&b, 1);
    bput(&b, "", 1);
    size_t table = b.n;
    for (int y = 0; y < h; y++) bu64(&b, 0);
    uint32_t* cum = malloc(sizeof(uint32_t) * (size_t)w);
    bool ok = cum != NULL;
    for (int y = 0; y < h && ok && !b.fail; y++) {
        uint32_t first = d->offset[(size_t)y * w], last = d->offset[(size_t)y * w + w], n = last - first;
        for (int x = 0; x < w; x++) cum[x] = d->offset[(size_t)y * w + x + 1] - first; // cumulative counts of the line
        size_t per = full_float ? 20 : 12; // bytes of a sample: 4 colors + Z
        size_t raw_len = (size_t)n * per;
        uint8_t* raw = malloc(raw_len ? raw_len : 1);
        if (!raw) {
            ok = false;
            break;
        }
        size_t o = 0;
        for (int k = 0; k < 5; k++) // channel by channel; within a channel, pixel by pixel, sample by sample
            for (uint32_t i = first; i < last; i++) {
                float val = k == 0 ? d->a[i] : k == 4 ? d->z[i] : d->rgb[i * 3 + (3 - k)]; // B, G, R
                if (k == 4 || full_float) {
                    uint32_t u;
                    memcpy(&u, &val, 4);
                    raw[o++] = (uint8_t)u, raw[o++] = (uint8_t)(u >> 8), raw[o++] = (uint8_t)(u >> 16), raw[o++] = (uint8_t)(u >> 24);
                } else {
                    uint16_t hv = imo_float_to_half(val);
                    raw[o++] = (uint8_t)hv, raw[o++] = (uint8_t)(hv >> 8);
                }
            }
        size_t tl = 0, dl = 0;
        uint8_t* tz = zips_pack((const uint8_t*)cum, (size_t)w * 4, &tl);
        uint8_t* dz = zips_pack(raw, raw_len, &dl);
        uint64_t at = b.n;
        for (int i = 0; i < 8 && !b.fail; i++) b.p[table + (size_t)y * 8 + i] = (uint8_t)(at >> (8 * i));
        bu32(&b, (uint32_t)y);
        bu64(&b, tl);
        bu64(&b, dl);
        bu64(&b, raw_len);
        bput(&b, tz ? tz : (const uint8_t*)cum, tl);
        bput(&b, dz ? dz : raw, dl);
        free(tz), free(dz), free(raw);
    }
    free(cum);
    ok = ok && !b.fail;
    if (ok) {
        FILE* f = tl_fopen(path, "wb");
        ok = f && fwrite(b.p, 1, b.n, f) == b.n;
        if (f) fclose(f);
    }
    free(b.p);
    if (!ok && err && err_cap) snprintf(err, err_cap, "%s", N_("Deep EXR: não foi possível gravar o arquivo"));
    return ok;
}

static uint32_t ru32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t ru64(const uint8_t* p) { return ru32(p) | (uint64_t)ru32(p + 4) << 32; }

bool deep_exr_read(const char* path, DeepImage* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    FILE* f = tl_fopen(path, "rb");
    uint8_t* data = NULL;
    size_t len = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n > 0 && (data = malloc((size_t)n)) != NULL && fread(data, 1, (size_t)n, f) == (size_t)n) len = (size_t)n;
        fclose(f);
    }
    const char* why = "arquivo";
    bool ok = len > 16 && ru32(data) == 0x01312f76u && (data[5] & 0x08);
    size_t p = 8;
    int w = 0, h = 0, comp = -1, types[5] = { 0, 0, 0, 0, 0 }, nch = 0;
    bool deep = false;
    while (ok && p < len && data[p]) { // attributes: name, type, size, value
        const char* name = (const char*)data + p;
        p += strlen(name) + 1;
        const char* type = (const char*)data + p;
        p += strlen(type) + 1;
        uint32_t size = ru32(data + p);
        p += 4;
        const uint8_t* v = data + p;
        if (p + size > len) {
            ok = false;
            break;
        }
        if (!strcmp(name, "channels")) {
            size_t q = 0;
            while (q < size && v[q] && nch < 5) {
                const char* cn = (const char*)v + q;
                q += strlen(cn) + 1;
                ok = ok && strcmp(cn, DEEP_CH[nch]) == 0;
                types[nch++] = (int)ru32(v + q);
                q += 16;
            }
        } else if (!strcmp(name, "dataWindow")) {
            w = (int)ru32(v + 8) - (int)ru32(v) + 1, h = (int)ru32(v + 12) - (int)ru32(v + 4) + 1;
        } else if (!strcmp(name, "compression")) {
            comp = v[0];
        } else if (!strcmp(name, "type")) {
            deep = size == 12 && memcmp(v, "deepscanline", 12) == 0;
        }
        (void)type;
        p += size;
    }
    p++;
    ok = ok && deep && nch == 5 && w > 0 && h > 0 && (comp == 0 || comp == 2) && p + (size_t)h * 8 <= len;
    if (!ok) why = "cabeçalho";
    size_t table = p;
    uint32_t* counts = ok ? calloc((size_t)w * h, sizeof(uint32_t)) : NULL;
    uint32_t* cum = ok ? malloc(sizeof(uint32_t) * (size_t)w) : NULL;
    ok = ok && counts && cum;
    uint64_t total = 0;
    for (int y = 0; ok && y < h; y++) { // first the counts
        uint64_t at = ru64(data + table + (size_t)y * 8);
        if (at + 28 > len) {
            ok = false;
            break;
        }
        uint64_t tl = ru64(data + at + 4);
        ok = at + 28 + tl <= len && zips_unpack(data + at + 28, (size_t)tl, (uint8_t*)cum, (size_t)w * 4);
        for (int x = 0; ok && x < w; x++) counts[(size_t)y * w + x] = cum[x] - (x ? cum[x - 1] : 0);
        if (ok) total += cum[w - 1];
    }
    if (!ok && why[0] == 'a') why = "tabela de amostras";
    if (ok) {
        out->w = w, out->h = h, out->total = (uint32_t)total;
        out->offset = malloc(sizeof(uint32_t) * ((size_t)w * h + 1));
        out->z = malloc(sizeof(float) * (size_t)(total ? total : 1));
        out->a = malloc(sizeof(float) * (size_t)(total ? total : 1));
        out->rgb = malloc(sizeof(float) * 3 * (size_t)(total ? total : 1));
        ok = out->offset && out->z && out->a && out->rgb;
    }
    uint32_t acc = 0;
    for (size_t i = 0; ok && i < (size_t)w * h; i++) {
        out->offset[i] = acc;
        acc += counts[i];
    }
    if (ok) out->offset[(size_t)w * h] = acc;
    for (int y = 0; ok && y < h; y++) {
        uint64_t at = ru64(data + table + (size_t)y * 8);
        uint64_t tl = ru64(data + at + 4), dl = ru64(data + at + 12), rl = ru64(data + at + 20);
        uint32_t first = out->offset[(size_t)y * w], n = out->offset[(size_t)y * w + w] - first;
        size_t per = 0;
        for (int k = 0; k < 5; k++) per += types[k] == 1 ? 2 : 4;
        ok = rl == (uint64_t)n * per && at + 28 + tl + dl <= len;
        uint8_t* raw = ok ? malloc((size_t)(rl ? rl : 1)) : NULL;
        ok = ok && raw && zips_unpack(data + at + 28 + tl, (size_t)dl, raw, (size_t)rl);
        size_t o = 0;
        for (int k = 0; ok && k < 5; k++)
            for (uint32_t i = first; i < first + n; i++) {
                float val;
                if (types[k] == 1) {
                    val = half_to_float((uint16_t)(raw[o] | raw[o + 1] << 8));
                    o += 2;
                } else {
                    uint32_t u = ru32(raw + o);
                    memcpy(&val, &u, 4);
                    o += 4;
                }
                if (k == 0) out->a[i] = val;
                else if (k == 4) out->z[i] = val;
                else out->rgb[i * 3 + (3 - k)] = val;
            }
        free(raw);
    }
    free(counts), free(cum), free(data);
    if (!ok) {
        deep_free(out);
        if (err && err_cap) snprintf(err, err_cap, "deep EXR: %s inválido", why);
    }
    return ok;
}
