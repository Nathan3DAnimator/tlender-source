// IES profiles (light.h): IESNA LM-63 files read the way Cycles reads them (util/ies.cpp): the header and the TILT
// block skipped, the candela values times the multiplier, the ballast factors and Cycles' candela-to-W/sr conversion
// (4 pi / 177.83, the luminous efficacy of D65), type C files mirrored to the full circle. The interpolation (bicubic
// over the angles, ies_eval) is the kernel's (kernel_light.h, Cycles' kernel_ies_interp).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "light.h"
#include "i18n.h"
#include "platform.h"

typedef struct IesParser {
    const char* p;
    const char* end;
    bool error;
} IesParser;

static double get_double(IesParser* ps) {
    while (ps->p < ps->end && (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\r' || *ps->p == '\n' || *ps->p == ','))
        ps->p++;
    if (ps->p >= ps->end) {
        ps->error = true;
        return 0.0;
    }
    char buf[64];
    size_t n = 0;
    while (ps->p < ps->end && n + 1 < sizeof buf && !(*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\r' || *ps->p == '\n' || *ps->p == ','))
        buf[n++] = *ps->p++;
    buf[n] = '\0';
    char* e = NULL;
    double v = strtod(buf, &e);
    if (e == buf) ps->error = true;
    return v;
}

static int get_long(IesParser* ps) { return (int)lround(get_double(ps)); }

void ies_free(IesProfile* p) {
    free(p->h);
    free(p->v);
    free(p->value);
    memset(p, 0, sizeof *p);
}

static bool fail(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
    return false;
}

// Appends a horizontal angle row (copy of row src).
static bool push_row(float** h, float** val, int* hn, int vn, float angle, int src) {
    float* nh = realloc(*h, sizeof(float) * (size_t)(*hn + 1));
    if (!nh) return false;
    *h = nh;
    float* nv = realloc(*val, sizeof(float) * (size_t)(*hn + 1) * (size_t)vn);
    if (!nv) return false;
    *val = nv;
    (*h)[*hn] = angle;
    memmove(*val + (size_t)*hn * vn, *val + (size_t)src * vn, sizeof(float) * (size_t)vn);
    (*hn)++;
    return true;
}

bool ies_parse(const char* text, size_t len, IesProfile* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    IesParser ps = { text, text + len, false };
    // The header ends at the TILT line; TILT=INCLUDE carries the tilt block in the file.
    const char* tilt = NULL;
    for (const char* q = text; q + 5 <= text + len; q++)
        if (strncmp(q, "TILT=", 5) == 0) {
            tilt = q;
            break;
        }
    if (!tilt) return fail(err, err_cap, N_("Arquivo IES sem a linha TILT."));
    if (tilt + 12 <= text + len && strncmp(tilt, "TILT=INCLUDE", 12) == 0) {
        ps.p = tilt + 12;
        get_double(&ps); // lamp to luminaire geometry
        int n = get_long(&ps);
        for (int i = 0; i < 2 * n && !ps.error; i++) get_double(&ps);
    } else {
        const char* nl = memchr(tilt, '\n', (size_t)(text + len - tilt));
        ps.p = nl ? nl + 1 : text + len;
    }
    get_long(&ps);                 // number of lamps
    get_double(&ps);               // lumens per lamp
    double factor = get_double(&ps); // candela multiplier
    int vn = get_long(&ps), hn = get_long(&ps), type = get_long(&ps);
    get_long(&ps);   // units
    get_double(&ps); // width, length, height
    get_double(&ps);
    get_double(&ps);
    factor *= get_double(&ps); // ballast factor
    factor *= get_double(&ps); // ballast-lamp photometric factor
    get_double(&ps);           // input watts
    if (ps.error) return fail(err, err_cap, N_("Cabeçalho IES incompleto."));
    if (type != 1) return fail(err, err_cap, N_("Só perfis IES do tipo C (o Tlender não lê os tipos A e B)."));
    if (vn < 1 || hn < 1 || vn > 4096 || hn > 4096) return fail(err, err_cap, N_("Ângulos IES inválidos."));
    factor *= 0.0706650768394; // Cycles: candela to W/sr x 4 pi (1 / 177.83 lm/W, D65)
    float* v = malloc(sizeof(float) * (size_t)vn);
    float* h = malloc(sizeof(float) * (size_t)hn);
    float* val = malloc(sizeof(float) * (size_t)vn * (size_t)hn);
    if (!v || !h || !val) {
        free(v), free(h), free(val);
        return fail(err, err_cap, N_("Memória insuficiente."));
    }
    for (int i = 0; i < vn; i++) v[i] = (float)get_double(&ps);
    for (int i = 0; i < hn; i++) h[i] = (float)get_double(&ps);
    for (int i = 0; i < hn * vn; i++) val[i] = (float)(get_double(&ps) * factor);
    if (ps.error) {
        free(v), free(h), free(val);
        return fail(err, err_cap, N_("Valores IES incompletos."));
    }
    // Cycles' process_type_c: 90-270 rotated to 0-180, one quadrant mirrored to two, two to four, the 360 entry added.
    bool ok = true;
    if (h[0] == 90.0f)
        for (int i = 0; i < hn; i++) h[i] -= 90.0f;
    if (h[0] != 0.0f) ok = false;
    if (ok && hn == 1) ok = push_row(&h, &val, &hn, vn, 360.0f, 0);
    if (ok && h[hn - 1] == 90.0f)
        for (int i = hn - 2, n0 = hn; i >= 0 && ok; i--) ok = push_row(&h, &val, &hn, vn, 180.0f - h[i], i), (void)n0;
    if (ok && h[hn - 1] == 180.0f)
        for (int i = hn - 2; i >= 0 && ok; i--) ok = push_row(&h, &val, &hn, vn, 360.0f - h[i], i);
    if (ok && h[hn - 1] != 360.0f) {
        float last = hn > 1 ? h[hn - 1] - h[hn - 2] : 0.0f, first = hn > 1 ? h[1] - h[0] : 0.0f;
        float diff = 360.0f - h[hn - 1];
        if (hn > 1 && (last == diff || first == diff)) ok = push_row(&h, &val, &hn, vn, 360.0f, 0);
        else ok = false;
    }
    if (ok && !(v[0] == 0.0f || (v[0] == 90.0f && v[vn - 1] == 180.0f))) ok = false;
    if (!ok) {
        free(v), free(h), free(val);
        return fail(err, err_cap, N_("Perfil IES com ângulos que o Tlender não lê."));
    }
    out->h_count = hn;
    out->v_count = vn;
    out->h = h;
    out->v = v;
    out->value = val;
    for (int i = 0; i < hn; i++) h[i] = TL_DEG2RAD(h[i]);
    for (int i = 0; i < vn; i++) v[i] = TL_DEG2RAD(v[i]);
    out->peak = 0.0f;
    for (int i = 0; i < hn * vn; i++)
        if (val[i] > out->peak) out->peak = val[i];
    return true;
}

static char* read_text(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* t = n >= 0 && n < (64L << 20) ? malloc((size_t)n + 1) : NULL;
    if (t && fread(t, 1, (size_t)n, f) != (size_t)n) {
        free(t);
        t = NULL;
    }
    fclose(f);
    if (t) {
        t[n] = '\0';
        *len = (size_t)n;
    }
    return t;
}

bool ies_load(const char* path, IesProfile* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    size_t len = 0;
    char* text = read_text(path, &len);
    if (!text) return fail(err, err_cap, N_("Não foi possível ler o arquivo IES."));
    bool ok = ies_parse(text, len, out, err, err_cap);
    free(text);
    return ok;
}

// --- Evaluation (the kernel's code, kernel_light.h) ---------------------------------------------------------------------

static float cubic_interp(float a, float b, float c, float d, float x) {
    return 0.5f * (((d + 3.0f * (b - c) - a) * x + (2.0f * a - 5.0f * b + 4.0f * c - d)) * x + (c - a)) * x + b;
}

static float vertical(const IesProfile* p, bool wlow, bool whigh, int v, float vf, int hi) {
    const float* row = p->value + (size_t)hi * p->v_count;
    int vn = p->v_count;
    float a = v > 0 ? row[v - 1] : wlow ? row[1 < vn ? 1 : 0] : 0.0f;
    float b = row[v], c = row[v + 1 < vn ? v + 1 : v];
    float d = v + 2 < vn ? row[v + 2] : whigh ? row[v] : 0.0f;
    return cubic_interp(a, b, c, d, vf);
}

float ies_eval(const IesProfile* p, vec3 dir) {
    if (!p || p->h_count < 2 || p->v_count < 2) return 0.0f;
    float l = v3_len(dir);
    if (l <= 0.0f) return 0.0f;
    vec3 d = v3_scale(dir, 1.0f / l);
    float va = acosf(fmaxf(-1.0f, fminf(1.0f, -d.z)));
    float ha = atan2f(d.x, d.y) + TL_PI;
    int hn = p->h_count, vn = p->v_count;
    float vlo = p->v[0], vhi = p->v[vn - 1], hlo = p->h[0], hhi = p->h[hn - 1];
    if (va < vlo || va >= vhi || ha < hlo || ha >= hhi) return 0.0f;
    bool wrap_h = hlo < 1e-4f && hhi > 2.0f * TL_PI - 1e-4f, wlow = vlo < 1e-4f, whigh = vhi > TL_PI - 1e-4f; // 1e-7 is under a float ulp at 2 pi
    int hi = 0, vi = 0;
    while (hi + 2 < hn && p->h[hi + 1] < ha) hi++;
    while (vi + 2 < vn && p->v[vi + 1] < va) vi++;
    float hf = (ha - p->h[hi]) / (p->h[hi + 1] - p->h[hi]);
    float vf = (va - p->v[vi]) / (p->v[vi + 1] - p->v[vi]);
    float a = hi > 0 ? vertical(p, wlow, whigh, vi, vf, hi - 1) : wrap_h ? vertical(p, wlow, whigh, vi, vf, hn - 2) : 0.0f;
    float b = vertical(p, wlow, whigh, vi, vf, hi);
    float c = vertical(p, wlow, whigh, vi, vf, hi + 1);
    float dd = hi + 2 < hn ? vertical(p, wlow, whigh, vi, vf, hi + 2) : wrap_h ? vertical(p, wlow, whigh, vi, vf, 1) : 0.0f;
    float r = cubic_interp(a, b, c, dd, hf);
    return r > 0.0f ? r : 0.0f;
}

int ies_table_size(const IesProfile* p) { return 2 + p->h_count + p->v_count + p->h_count * p->v_count; }

void ies_table_write(const IesProfile* p, float* out, float scale) {
    int hn = p->h_count, vn = p->v_count;
    memcpy(&out[0], &hn, sizeof hn);
    memcpy(&out[1], &vn, sizeof vn);
    memcpy(out + 2, p->h, sizeof(float) * (size_t)hn);
    memcpy(out + 2 + hn, p->v, sizeof(float) * (size_t)vn);
    for (int i = 0; i < hn * vn; i++) out[2 + hn + vn + i] = p->value[i] * scale;
}

// --- Cache by path ----------------------------------------------------------------------------------------------------

#define IES_CACHE 32
static struct {
    char path[TL_LIGHT_PATH_LEN];
    IesProfile p;
    bool ok;
} g_ies[IES_CACHE];
static int g_ies_next;

const IesProfile* lighting_ies_get(const char* path) {
    if (!path || !path[0]) return NULL;
    for (int i = 0; i < IES_CACHE; i++)
        if (g_ies[i].path[0] && strcmp(g_ies[i].path, path) == 0) return g_ies[i].ok ? &g_ies[i].p : NULL;
    int i = g_ies_next++ % IES_CACHE;
    if (g_ies[i].ok) ies_free(&g_ies[i].p);
    snprintf(g_ies[i].path, sizeof g_ies[i].path, "%s", path);
    g_ies[i].ok = ies_load(path, &g_ies[i].p, NULL, 0);
    return g_ies[i].ok ? &g_ies[i].p : NULL;
}

void lighting_ies_reload(const char* path) {
    for (int i = 0; i < IES_CACHE; i++)
        if (g_ies[i].path[0] && (!path || strcmp(g_ies[i].path, path) == 0)) {
            if (g_ies[i].ok) ies_free(&g_ies[i].p);
            g_ies[i].ok = false;
            g_ies[i].path[0] = '\0';
        }
}
