// A camera tracking take recorded with ARCore (artake.h).
#include "artake.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io_json.h"
#include "movieclip.h"
#include "platform.h"
#include "platform_files.h"
#include "scene.h"
#include "track_solve.h"

_Static_assert(sizeof(ArTakeFrame) == 168, "ArTakeFrame");
_Static_assert(sizeof(ArTakeImu) == 24, "ArTakeImu");
_Static_assert(sizeof(ArTakeDepth) == 100, "ArTakeDepth");
_Static_assert(sizeof(ArTakeLight) == 172, "ArTakeLight");

void artake_info_default(ArTakeInfo* in) {
    memset(in, 0, sizeof *in);
    in->version = ARTAKE_VERSION;
    snprintf(in->video, sizeof in->video, "video.mp4");
    snprintf(in->codec, sizeof in->codec, "h264");
    snprintf(in->clock, sizeof in->clock, "realtime");
    in->fps = 30;
}

static void put_str(FILE* f, const char* key, const char* v, bool comma) {
    fprintf(f, "  \"%s\": \"", key);
    for (const unsigned char* p = (const unsigned char*)v; *p; p++) {
        if (*p == '"' || *p == '\\') fprintf(f, "\\%c", *p);
        else if (*p < 0x20) fprintf(f, "\\u%04x", *p);
        else fputc(*p, f);
    }
    fprintf(f, "\"%s\n", comma ? "," : "");
}

bool artake_write_info(const char* dir, const ArTakeInfo* in) {
    char p[1200];
    snprintf(p, sizeof p, "%s/tomada.json", dir);
    FILE* f = tl_fopen(p, "wb");
    if (!f) return false;
    fprintf(f, "{\n  \"versao\": %d,\n", in->version > 0 ? in->version : ARTAKE_VERSION);
    put_str(f, "nome", in->name, true);
    put_str(f, "criada", in->created, true);
    put_str(f, "dispositivo", in->device, true);
    put_str(f, "app", in->app, true);
    put_str(f, "video", in->video[0] ? in->video : "video.mp4", true);
    put_str(f, "codec", in->codec[0] ? in->codec : "h264", true);
    put_str(f, "codificador", in->encoder, true);
    fprintf(f, "  \"largura\": %d,\n  \"altura\": %d,\n  \"sensor_largura\": %d,\n  \"sensor_altura\": %d,\n", in->width,
            in->height, in->sensor_w, in->sensor_h);
    fprintf(f, "  \"rotacao\": %d,\n", in->rotation);
    put_str(f, "orientacao", in->orientation[0] ? in->orientation : (in->rotation == 90 || in->rotation == 270 ? "retrato" : "paisagem"), true);
    fprintf(f, "  \"orientacao_sensor\": %d,\n  \"fps\": %.6f,\n  \"bitrate\": %d,\n  \"quadros\": %d,\n  \"descartados\": %d,\n",
            in->sensor_orientation, in->fps, in->bitrate, in->frames, in->dropped);
    fprintf(f, "  \"duracao\": %.4f,\n", in->duration);
    put_str(f, "relogio_camera", in->clock[0] ? in->clock : "realtime", true);
    fprintf(f, "  \"foco_travado\": %d,\n  \"profundidade\": %d,\n  \"mapas_profundidade\": %d,\n", in->focus_locked, in->depth,
            in->depth_maps);
    fprintf(f, "  \"exposicao_travada\": 0,\n  \"balanco_travado\": 0,\n");
    fprintf(f, "  \"imu_amostras\": %d,\n  \"giroscopio_hz\": %.1f,\n  \"acelerometro_hz\": %.1f,\n  \"planos\": %d,\n",
            in->imu_samples, in->gyro_hz, in->accel_hz, in->planes);
    fprintf(f, "  \"avisos\": [");
    for (int i = 0; i < in->warning_count && i < 4; i++) {
        fprintf(f, "%s\"", i ? ", " : "");
        for (const unsigned char* q = (const unsigned char*)in->warnings[i]; *q; q++) {
            if (*q == '"' || *q == '\\') fprintf(f, "\\%c", *q);
            else if (*q >= 0x20) fputc(*q, f);
        }
        fputc('"', f);
    }
    fprintf(f, "]\n}\n");
    return fclose(f) == 0;
}

static char* read_all(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b);
        b = NULL;
    }
    fclose(f);
    if (b) b[n] = 0, *len = (size_t)n;
    return b;
}

static uint64_t file_size(const char* path) {
    uint64_t sz = 0;
    int64_t mt;
    bool is_dir = false;
    if (!tl_file_stat(path, &sz, &mt, &is_dir) || is_dir) return 0;
    return sz;
}

bool artake_is_dir(const char* dir) {
    char p[1200];
    snprintf(p, sizeof p, "%s/tomada.json", dir);
    uint64_t a = file_size(p);
    snprintf(p, sizeof p, "%s/quadros.bin", dir);
    return a > 0 && file_size(p) >= sizeof(ArTakeFrame);
}

static void get_s(const JsonValue* r, const char* k, char* out, size_t cap) {
    snprintf(out, cap, "%s", json_get_str(r, k, ""));
}

bool artake_read(const char* dir, ArTake* t, char* err, size_t err_cap) {
    memset(t, 0, sizeof *t);
    snprintf(t->dir, sizeof t->dir, "%s", dir);
    char p[1200];
    snprintf(p, sizeof p, "%s/tomada.json", dir);
    size_t len = 0;
    char* text = read_all(p, &len);
    if (!text) {
        if (err) snprintf(err, err_cap, "sem %s", p);
        return false;
    }
    JsonDoc doc;
    char jerr[128] = "";
    bool ok = json_parse(text, len, &doc, jerr, sizeof jerr);
    free(text);
    if (!ok) {
        if (err) snprintf(err, err_cap, "tomada.json: %s", jerr);
        return false;
    }
    const JsonValue* r = &doc.root;
    ArTakeInfo* in = &t->info;
    artake_info_default(in);
    in->version = json_get_int(r, "versao", 1);
    get_s(r, "nome", in->name, sizeof in->name);
    get_s(r, "criada", in->created, sizeof in->created);
    get_s(r, "dispositivo", in->device, sizeof in->device);
    get_s(r, "app", in->app, sizeof in->app);
    get_s(r, "video", in->video, sizeof in->video);
    if (!in->video[0]) snprintf(in->video, sizeof in->video, "video.mp4");
    get_s(r, "codec", in->codec, sizeof in->codec);
    get_s(r, "codificador", in->encoder, sizeof in->encoder);
    in->width = json_get_int(r, "largura", 0);
    in->height = json_get_int(r, "altura", 0);
    in->sensor_w = json_get_int(r, "sensor_largura", in->width);
    in->sensor_h = json_get_int(r, "sensor_altura", in->height);
    in->rotation = json_get_int(r, "rotacao", 0);
    get_s(r, "orientacao", in->orientation, sizeof in->orientation);
    in->sensor_orientation = json_get_int(r, "orientacao_sensor", 0);
    in->fps = json_get_num(r, "fps", 30);
    in->bitrate = json_get_int(r, "bitrate", 0);
    in->frames = json_get_int(r, "quadros", 0);
    in->dropped = json_get_int(r, "descartados", 0);
    in->duration = json_get_num(r, "duracao", 0);
    get_s(r, "relogio_camera", in->clock, sizeof in->clock);
    in->focus_locked = json_get_int(r, "foco_travado", 0);
    in->depth = json_get_int(r, "profundidade", 0);
    in->depth_maps = json_get_int(r, "mapas_profundidade", 0);
    in->imu_samples = json_get_int(r, "imu_amostras", 0);
    in->gyro_hz = json_get_num(r, "giroscopio_hz", 0);
    in->accel_hz = json_get_num(r, "acelerometro_hz", 0);
    in->planes = json_get_int(r, "planos", 0);
    const JsonValue* av = json_get(r, "avisos");
    for (size_t i = 0; i < json_len(av) && in->warning_count < 4; i++)
        snprintf(in->warnings[in->warning_count++], sizeof in->warnings[0], "%s", json_str(json_at(av, i), ""));
    json_free(&doc);
    if (in->rotation != 0 && in->rotation != 90 && in->rotation != 180 && in->rotation != 270) in->rotation = 0;
    // quadros.bin
    snprintf(p, sizeof p, "%s/quadros.bin", dir);
    char* fr = read_all(p, &len);
    if (!fr || len < sizeof(ArTakeFrame)) {
        free(fr);
        if (err) snprintf(err, err_cap, "sem quadros em %s", p);
        return false;
    }
    t->frame_count = (int)(len / sizeof(ArTakeFrame));
    t->frames = malloc(sizeof(ArTakeFrame) * (size_t)t->frame_count);
    if (!t->frames) {
        free(fr);
        return false;
    }
    memcpy(t->frames, fr, sizeof(ArTakeFrame) * (size_t)t->frame_count);
    free(fr);
    for (int i = 0; i < t->frame_count; i++) t->tracked += (t->frames[i].flags & ARTAKE_TRACKING) != 0;
    snprintf(p, sizeof p, "%s/imu.bin", dir);
    t->imu_count = (int)(file_size(p) / sizeof(ArTakeImu));
    // the depth maps: header + u16 [+ u8] each
    snprintf(p, sizeof p, "%s/profundidade.bin", dir);
    FILE* f = tl_fopen(p, "rb");
    if (f) {
        ArTakeDepth h;
        while (fread(&h, sizeof h, 1, f) == 1 && h.w > 0 && h.h > 0) {
            long skip = (long)h.w * h.h * (h.has_conf ? 3 : 2);
            if (fseek(f, skip, SEEK_CUR) != 0) break;
            t->depth_count++;
        }
        fclose(f);
    }
    snprintf(p, sizeof p, "%s/planos.json", dir);
    char* pl = read_all(p, &len);
    if (pl) {
        JsonDoc pd;
        if (json_parse(pl, len, &pd, jerr, sizeof jerr)) {
            t->plane_count = (int)json_len(json_get(&pd.root, "planos"));
            json_free(&pd);
        }
        free(pl);
    }
    t->light_count = artake_light_count(dir);
    if (in->sensor_w <= 0 || in->sensor_h <= 0) {
        if (err) snprintf(err, err_cap, "tomada.json sem o tamanho do sensor");
        artake_free(t);
        return false;
    }
    if (in->width <= 0 || in->height <= 0) artake_rot_size(in->rotation, in->sensor_w, in->sensor_h, &in->width, &in->height);
    return true;
}

void artake_free(ArTake* t) {
    if (!t) return;
    free(t->frames);
    t->frames = NULL;
    t->frame_count = 0;
}

void artake_rot_size(int rot, int sw, int sh, int* vw, int* vh) {
    if (rot == 90 || rot == 270) *vw = sh, *vh = sw;
    else *vw = sw, *vh = sh;
}

void artake_rot_intr(int rot, int sw, int sh, const float* in, float* out) {
    float fx = in[0], fy = in[1], cx = in[2], cy = in[3];
    if (rot == 90) out[0] = fy, out[1] = fx, out[2] = (float)sh - cy, out[3] = cx;
    else if (rot == 180) out[0] = fx, out[1] = fy, out[2] = (float)sw - cx, out[3] = (float)sh - cy;
    else if (rot == 270) out[0] = fy, out[1] = fx, out[2] = cy, out[3] = (float)sw - cx;
    else out[0] = fx, out[1] = fy, out[2] = cx, out[3] = cy;
}

void artake_rot_cam(int rot, double M[9]) {
    static const double m0[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, m90[9] = { 0, -1, 0, 1, 0, 0, 0, 0, 1 },
                        m180[9] = { -1, 0, 0, 0, -1, 0, 0, 0, 1 }, m270[9] = { 0, 1, 0, -1, 0, 0, 0, 0, 1 };
    const double* m = rot == 90 ? m90 : rot == 180 ? m180 : rot == 270 ? m270 : m0;
    memcpy(M, m, sizeof(double) * 9);
}

bool artake_frame_camera(const ArTake* t, int i, double R[9], double tr[3], double C[3]) {
    if (i < 0 || i >= t->frame_count || !(t->frames[i].flags & ARTAKE_TRACKING)) return false;
    const float* v = t->frames[i].view; // column-major: v[col*4 + row]
    double Rs[9], ts[3], M[9];
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) Rs[r * 3 + c] = v[c * 4 + r];
        ts[r] = v[12 + r];
    }
    artake_rot_cam(t->info.rotation, M);
    for (int r = 0; r < 3; r++) {
        tr[r] = 0;
        for (int c = 0; c < 3; c++) {
            double s = 0;
            for (int k = 0; k < 3; k++) s += M[r * 3 + k] * Rs[k * 3 + c];
            R[r * 3 + c] = s;
            tr[r] += M[r * 3 + c] * ts[c];
        }
    }
    for (int c = 0; c < 3; c++) { // C = -R^T t
        C[c] = 0;
        for (int r = 0; r < 3; r++) C[c] -= R[r * 3 + c] * tr[r];
    }
    return true;
}

void artake_frame_intr(const ArTake* t, int i, float out[4]) {
    const ArTakeFrame* f = &t->frames[i < 0 ? 0 : i >= t->frame_count ? t->frame_count - 1 : i];
    float in[4] = { f->fx, f->fy, f->cx, f->cy };
    artake_rot_intr(t->info.rotation, t->info.sensor_w, t->info.sensor_h, in, out);
}

static int f_cmp(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

static float median_of(const ArTake* t, int what) {
    float* v = malloc(sizeof(float) * (size_t)(t->frame_count + 1));
    if (!v) return 0;
    int n = 0;
    for (int i = 0; i < t->frame_count; i++) {
        float x = 0;
        if (what < 4) {
            float o[4];
            if (t->frames[i].fx <= 0) continue;
            artake_frame_intr(t, i, o);
            x = o[what];
        } else {
            if (t->frames[i].rs_skew_ns <= 0) continue;
            x = (float)(t->frames[i].rs_skew_ns * 1e-9);
        }
        v[n++] = x;
    }
    float m = 0;
    if (n) {
        qsort(v, (size_t)n, sizeof(float), f_cmp);
        m = v[n / 2];
    }
    free(v);
    return m;
}

float artake_rolling(const ArTake* t, int* axis) {
    // the sensor's line of a video pixel (rs_take_rot_row): 0 rows from the top, 90 the columns from the right, 180 the
    // rows from the bottom, 270 the columns from the left
    int r = t->info.rotation;
    if (axis) *axis = r == 90 ? ROLL_COLS_RIGHT : r == 180 ? ROLL_ROWS_BOTTOM : r == 270 ? ROLL_COLS_LEFT : ROLL_ROWS_TOP;
    float s = median_of(t, 4);
    return s > 0 && s < 0.5f ? s : 0;
}

void artake_apply_clip(const ArTake* t, MovieClip* c) {
    float fx = median_of(t, 0), cx = median_of(t, 2), cy = median_of(t, 3);
    if (fx > 0 && c->width > 0) {
        float sensor = c->camera.sensor_mm > 0 ? c->camera.sensor_mm : 36.0f;
        c->camera.focal_mm = fx * sensor / (float)c->width;
        // ARCore's intrinsics are of its CPU image: the video has the same size (the recorder encodes that image)
        float sx = t->info.width > 0 ? (float)c->width / (float)t->info.width : 1.0f;
        float sy = t->info.height > 0 ? (float)c->height / (float)t->info.height : 1.0f;
        c->camera.focal_mm *= sx;
        c->camera.principal[0] = cx * sx, c->camera.principal[1] = cy * sy;
    }
    int axis = 0;
    float rs = artake_rolling(t, &axis);
    if (rs > 0) c->camera.rolling_s = rs, c->camera.rolling_axis = axis;
    c->artake = true;
}

int artake_priors(const ArTake* t, TrackPosePrior** out) {
    *out = NULL;
    if (t->tracked <= 0) return 0;
    TrackPosePrior* p = calloc((size_t)t->tracked, sizeof *p);
    if (!p) return 0;
    int n = 0;
    for (int i = 0; i < t->frame_count; i++) {
        double R[9], tr[3], C[3];
        if (!artake_frame_camera(t, i, R, tr, C)) continue;
        p[n].frame = (int)t->frames[i].index + 1;
        for (int k = 0; k < 9; k++) p[n].R[k] = (float)R[k];
        p[n].C = v3((float)C[0], (float)C[1], (float)C[2]);
        n++;
    }
    *out = p;
    return n;
}

bool artake_of_clip(const MovieClip* c, ArTake* t) {
    if (!c || !c->artake || !c->path[0]) return false;
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", c->path);
    char* s1 = strrchr(dir, '/');
    char* s2 = strrchr(dir, '\\');
    char* s = s1 > s2 ? s1 : s2;
    if (!s) return false;
    *s = 0;
    return artake_is_dir(dir) && artake_read(dir, t, NULL, 0);
}

// --- One file for the Wi-Fi --------------------------------------------------------------------------------------------

typedef struct PackList {
    char (*names)[128];
    int n, cap;
} PackList;

static void pack_add(void* user, const char* name) {
    PackList* l = user;
    if (!name[0] || name[0] == '.' || strlen(name) >= 128) return;
    if (l->n == l->cap) {
        int nc = l->cap ? l->cap * 2 : 16;
        char(*nn)[128] = realloc(l->names, sizeof *nn * (size_t)nc);
        if (!nn) return;
        l->names = nn, l->cap = nc;
    }
    snprintf(l->names[l->n++], 128, "%s", name);
}

static int name_cmp(const void* a, const void* b) { return strcmp((const char*)a, (const char*)b); }

static void put_u32(FILE* f, uint32_t v) {
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    fwrite(b, 1, 4, f);
}
static void put_u64(FILE* f, uint64_t v) {
    put_u32(f, (uint32_t)v);
    put_u32(f, (uint32_t)(v >> 32));
}
static bool get_u32(FILE* f, uint32_t* v) {
    uint8_t b[4];
    if (fread(b, 1, 4, f) != 4) return false;
    *v = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    return true;
}
static bool get_u64(FILE* f, uint64_t* v) {
    uint32_t lo, hi;
    if (!get_u32(f, &lo) || !get_u32(f, &hi)) return false;
    *v = (uint64_t)hi << 32 | lo;
    return true;
}

bool artake_pack(const char* dir, const char* out_file, char* err, size_t err_cap) {
    PackList l = { 0 };
    tl_list_dir(dir, pack_add, &l);
    // files only (no subfolders: the PC's solve/ and exportar/), sorted (the same pack every time)
    int k = 0;
    for (int i = 0; i < l.n; i++) {
        char p[1200];
        snprintf(p, sizeof p, "%s/%s", dir, l.names[i]);
        uint64_t sz;
        int64_t mt;
        bool is_dir = true;
        if (tl_file_stat(p, &sz, &mt, &is_dir) && !is_dir) memmove(l.names[k++], l.names[i], 128);
    }
    l.n = k;
    if (l.n > 1) qsort(l.names, (size_t)l.n, 128, name_cmp);
    FILE* o = tl_fopen(out_file, "wb");
    if (!o) {
        free(l.names);
        if (err) snprintf(err, err_cap, "não foi possível criar %s", out_file);
        return false;
    }
    fwrite("TLTAKE\0\0", 1, 8, o);
    put_u32(o, ARTAKE_VERSION);
    put_u32(o, (uint32_t)l.n);
    bool ok = true;
    uint8_t* buf = malloc(1 << 20);
    for (int i = 0; ok && buf && i < l.n; i++) {
        char p[1200];
        snprintf(p, sizeof p, "%s/%s", dir, l.names[i]);
        FILE* f = tl_fopen(p, "rb");
        if (!f) {
            ok = false;
            break;
        }
        uint64_t sz = file_size(p);
        uint32_t nl = (uint32_t)strlen(l.names[i]);
        put_u32(o, nl);
        fwrite(l.names[i], 1, nl, o);
        put_u64(o, sz);
        uint64_t done = 0;
        while (done < sz) {
            size_t want = sz - done > (1u << 20) ? (1u << 20) : (size_t)(sz - done);
            size_t got = fread(buf, 1, want, f);
            if (got != want || fwrite(buf, 1, got, o) != got) {
                ok = false;
                break;
            }
            done += got;
        }
        fclose(f);
    }
    free(buf);
    free(l.names);
    if (fclose(o) != 0) ok = false;
    if (!ok && err) snprintf(err, err_cap, "não foi possível empacotar %s", dir);
    return ok;
}

static char lower_ascii(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

// Windows' device names (CON, NUL, COM1...): with any extension, any case, spaces before the dot, they open the device
// and not a file, on every folder (B4: a take received over the Wi-Fi, falha da revisão em 25/11/2026)
static bool reserved_name(const char* s) {
    char base[16];
    size_t n = 0;
    while (s[n] && s[n] != '.' && n < sizeof base - 1) base[n] = lower_ascii(s[n]), n++;
    if (s[n] && s[n] != '.') return false; // longer than every device name
    while (n && base[n - 1] == ' ') n--;
    base[n] = 0;
    static const char* const dev[] = { "con", "prn", "aux", "nul", "conin$", "conout$", "clock$" };
    for (size_t i = 0; i < sizeof dev / sizeof *dev; i++)
        if (strcmp(base, dev[i]) == 0) return true;
    if (n >= 4 && (memcmp(base, "com", 3) == 0 || memcmp(base, "lpt", 3) == 0)) {
        const char* d = base + 3;
        if (n == 4 && *d >= '0' && *d <= '9') return true;
        // the superscripts 1, 2, 3 (UTF-8 C2 B9, C2 B2, C2 B3) are digits to Windows here
        if (n == 5 && (uint8_t)d[0] == 0xC2 && ((uint8_t)d[1] == 0xB9 || (uint8_t)d[1] == 0xB2 || (uint8_t)d[1] == 0xB3))
            return true;
    }
    return false;
}

bool artake_safe_name(const char* s) {
    if (!s || !s[0] || s[0] == '.') return false;
    size_t n = strlen(s);
    if (s[n - 1] == '.' || s[n - 1] == ' ') return false; // Windows drops them: another name than the one checked
    for (const char* p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7f || strchr("/\\:<>\"|?*", c)) return false;
    }
    return !reserved_name(s);
}

bool artake_unpack(const char* file, const char* parent, char* out_dir, size_t out_cap, char* err, size_t err_cap) {
    return artake_unpack_ex(file, parent, 0, 0, out_dir, out_cap, err, err_cap);
}

static bool is_json_name(const char* name) {
    size_t n = strlen(name);
    if (n < 5) return false;
    const char* e = name + n - 5;
    return lower_ascii(e[0]) == '.' && lower_ascii(e[1]) == 'j' && lower_ascii(e[2]) == 's' && lower_ascii(e[3]) == 'o' &&
           lower_ascii(e[4]) == 'n';
}

bool artake_unpack_ex(const char* file, const char* parent, uint64_t max_total, uint64_t max_file, char* out_dir,
                      size_t out_cap, char* err, size_t err_cap) {
    if (!max_total) max_total = ARTAKE_MAX_TAKE_BYTES;
    if (!max_file) max_file = ARTAKE_MAX_FILE_BYTES;
    uint64_t pack_size = 0;
    {
        int64_t mt;
        bool is_dir;
        if (!tl_file_stat(file, &pack_size, &mt, &is_dir) || is_dir) pack_size = 0;
    }
    FILE* f = tl_fopen(file, "rb");
    if (!f) {
        if (err) snprintf(err, err_cap, "sem %s", file);
        return false;
    }
    char magic[8];
    uint32_t ver = 0, n = 0;
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, "TLTAKE\0\0", 8) != 0 || !get_u32(f, &ver) || ver < 1 ||
        !get_u32(f, &n) || n > 4096) {
        fclose(f);
        if (err) snprintf(err, err_cap, "%s não é uma tomada empacotada", file);
        return false;
    }
    // the folder: the file's name without the extension, free
    const char* b1 = strrchr(file, '/');
    const char* b2 = strrchr(file, '\\');
    const char* base = b1 > b2 ? b1 + 1 : b2 ? b2 + 1 : file;
    char stem[256];
    snprintf(stem, sizeof stem, "%s", base);
    char* dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    char dir[1024] = "";
    for (int k = 0; k < 1000; k++) {
        if (k == 0) snprintf(dir, sizeof dir, "%s/%s", parent, stem);
        else snprintf(dir, sizeof dir, "%s/%s_%d", parent, stem, k);
        uint64_t sz;
        int64_t mt;
        bool is_dir;
        if (!tl_file_stat(dir, &sz, &mt, &is_dir)) break;
    }
    if (pack_size > max_total + 16ull * 1024 * 1024) { // the files plus their headers (at most 4096 of ~270 bytes)
        fclose(f);
        if (err)
            snprintf(err, err_cap, "tomada acima do limite de %.1f GB: %.1f GB", max_total / 1073741824.0,
                     pack_size / 1073741824.0);
        return false;
    }
    bool ok = tl_make_dirs(dir);
    bool made = ok;
    char why[256] = "";
    uint64_t total = 0, at = 16; // what the pack has read so far (its header: 8 + 4 + 4)
    uint8_t* buf = malloc(1 << 20);
    for (uint32_t i = 0; ok && buf && i < n; i++) {
        uint32_t nl = 0;
        char name[256];
        uint64_t sz = 0;
        if (!get_u32(f, &nl) || nl == 0 || nl >= sizeof name || fread(name, 1, nl, f) != nl) {
            ok = false;
            break;
        }
        name[nl] = 0;
        if (!get_u64(f, &sz)) {
            ok = false;
            break;
        }
        at += 4 + nl + 8;
        if (!artake_safe_name(name)) {
            snprintf(why, sizeof why, "nome de arquivo recusado na tomada: \"%.120s\"", name);
            ok = false;
            break;
        }
        // the limits on what it declares, before writing anything of it
        uint64_t cap = is_json_name(name) && ARTAKE_MAX_META_BYTES < max_file ? ARTAKE_MAX_META_BYTES : max_file;
        if (sz > cap || total + sz > max_total) {
            snprintf(why, sizeof why, "%s acima do limite (%.1f MB de no máximo %.1f MB, a tomada no máximo %.1f GB)", name,
                     sz / 1048576.0, cap / 1048576.0, max_total / 1073741824.0);
            ok = false;
            break;
        }
        if (pack_size && sz > pack_size - (at < pack_size ? at : pack_size)) { // more than the pack still has
            ok = false;
            break;
        }
        total += sz;
        at += sz;
        char p[1300];
        snprintf(p, sizeof p, "%s/%s", dir, name);
        FILE* o = tl_fopen(p, "wb");
        if (!o) {
            ok = false;
            break;
        }
        uint64_t done = 0;
        while (done < sz) {
            size_t want = sz - done > (1u << 20) ? (1u << 20) : (size_t)(sz - done);
            size_t got = fread(buf, 1, want, f);
            if (got != want || fwrite(buf, 1, got, o) != got) {
                ok = false;
                break;
            }
            done += got;
        }
        if (fclose(o) != 0) ok = false;
    }
    if (!buf) ok = false;
    free(buf);
    fclose(f);
    if (!ok && made) tl_remove_tree(dir); // nothing half made stays
    if (ok && out_dir) snprintf(out_dir, out_cap, "%s", dir);
    if (!ok && err) {
        if (why[0]) snprintf(err, err_cap, "%s", why);
        else snprintf(err, err_cap, "tomada empacotada cortada ou corrompida: %s", file);
    }
    return ok;
}

// The take of a path: the folder itself, its tomada.json or its video
static bool take_dir_of(const char* path, char* dir, size_t cap) {
    if (artake_is_dir(path)) {
        snprintf(dir, cap, "%s", path);
        return true;
    }
    snprintf(dir, cap, "%s", path);
    char* s1 = strrchr(dir, '/');
    char* s2 = strrchr(dir, '\\');
    char* s = s1 > s2 ? s1 : s2;
    if (!s) return false;
    *s = 0;
    return artake_is_dir(dir);
}

int artake_open(struct Scene* s, const char* path, ArTake* out, char* err, size_t err_cap) {
    char dir[1024];
    if (!take_dir_of(path, dir, sizeof dir)) return -2;
    ArTake t;
    if (!artake_read(dir, &t, err, err_cap)) return -1;
    char video[1200];
    snprintf(video, sizeof video, "%s/%s", dir, t.info.video);
    int ci = clip_open(s, video, err, err_cap);
    if (ci >= 0 && t.tracked >= 2) artake_apply_clip(&t, &s->tracking->clips[ci]);
    if (out) *out = t;
    else artake_free(&t);
    return ci;
}

// --- B5: the planes, the depth maps and the light --------------------------------------------------------------------

int artake_plane_kind(const char* tipo) {
    if (!tipo) return ARTAKE_PLANE_OTHER;
    if (!strcmp(tipo, "chao")) return ARTAKE_PLANE_FLOOR;
    if (!strcmp(tipo, "parede")) return ARTAKE_PLANE_WALL;
    if (!strcmp(tipo, "mesa")) return ARTAKE_PLANE_TABLE;
    if (!strcmp(tipo, "teto")) return ARTAKE_PLANE_CEILING;
    return ARTAKE_PLANE_OTHER;
}

int artake_read_planes(const char* dir, ArTakePlane** out) {
    *out = NULL;
    char p[1200];
    snprintf(p, sizeof p, "%s/planos.json", dir);
    size_t len = 0;
    char* text = read_all(p, &len);
    if (!text) return 0;
    JsonDoc doc;
    char jerr[128] = "";
    bool ok = len <= ARTAKE_MAX_META_BYTES && json_parse(text, len, &doc, jerr, sizeof jerr);
    free(text);
    if (!ok) return 0;
    const JsonValue* arr = json_get(&doc.root, "planos");
    int n = (int)json_len(arr);
    ArTakePlane* pl = n > 0 ? calloc((size_t)n, sizeof *pl) : NULL;
    int m = 0;
    for (int i = 0; pl && i < n; i++) {
        const JsonValue* v = json_at(arr, (size_t)i);
        ArTakePlane* q = &pl[m];
        q->kind = artake_plane_kind(json_get_str(v, "tipo", ""));
        if (json_get_floats(v, "pose", q->pose, 16) != 16) continue; // a plane without its pose is no use
        float ex[2] = { 0, 0 };
        json_get_floats(v, "extensao", ex, 2);
        q->ext[0] = ex[0] > 0 ? ex[0] : 0, q->ext[1] = ex[1] > 0 ? ex[1] : 0;
        const JsonValue* pv = json_get(v, "poligono");
        int pn = (int)json_len(pv) / 2;
        if (pn >= 3 && pn < 100000) {
            q->poly = malloc(sizeof(float) * 2 * (size_t)pn);
            if (q->poly) {
                for (int k = 0; k < pn * 2; k++) q->poly[k] = (float)json_num(json_at(pv, (size_t)k), 0);
                q->poly_n = pn;
            }
        }
        m++;
    }
    json_free(&doc);
    if (!m) {
        free(pl);
        return 0;
    }
    *out = pl;
    return m;
}

void artake_planes_free(ArTakePlane* p, int n) {
    for (int i = 0; p && i < n; i++) free(p[i].poly);
    free(p);
}

int artake_read_depths(const char* dir, int max_maps, ArTakeDepthMap** out) {
    *out = NULL;
    char p[1200];
    snprintf(p, sizeof p, "%s/profundidade.bin", dir);
    FILE* f = tl_fopen(p, "rb");
    if (!f) return 0;
    // how many there are (the headers' sizes), then every k-th
    int total = 0;
    ArTakeDepth h;
    while (fread(&h, sizeof h, 1, f) == 1 && h.w > 0 && h.h > 0) {
        if (fseek(f, (long)h.w * h.h * (h.has_conf ? 3 : 2), SEEK_CUR) != 0) break;
        total++;
    }
    int want = max_maps > 0 && max_maps < total ? max_maps : total;
    ArTakeDepthMap* d = want > 0 ? calloc((size_t)want, sizeof *d) : NULL;
    int n = 0, next = 0, k = 0;
    fseek(f, 0, SEEK_SET);
    while (d && n < want && fread(&h, sizeof h, 1, f) == 1 && h.w > 0 && h.h > 0) {
        size_t px = (size_t)h.w * h.h;
        // the k-th map is kept when it is the next of the even spread (k = round(i * total / want))
        next = (int)((double)n * total / want + 0.5);
        if (k++ != next) {
            if (fseek(f, (long)(px * (h.has_conf ? 3 : 2)), SEEK_CUR) != 0) break;
            continue;
        }
        ArTakeDepthMap* q = &d[n];
        q->h = h;
        uint16_t* mm = malloc(px * 2);
        q->z = malloc(sizeof(float) * px);
        if (!mm || !q->z || fread(mm, 2, px, f) != px) {
            free(mm);
            free(q->z);
            q->z = NULL;
            break;
        }
        for (size_t i = 0; i < px; i++) q->z[i] = mm[i] * 0.001f;
        free(mm);
        if (h.has_conf) {
            q->conf = malloc(px);
            if (!q->conf || fread(q->conf, 1, px, f) != px) {
                free(q->conf), free(q->z);
                q->conf = NULL, q->z = NULL;
                break;
            }
        }
        n++;
    }
    fclose(f);
    if (!n) {
        free(d);
        return 0;
    }
    *out = d;
    return n;
}

void artake_depths_free(ArTakeDepthMap* d, int n) {
    for (int i = 0; d && i < n; i++) free(d[i].z), free(d[i].conf);
    free(d);
}

// luz.bin's records: the estimate and its cubemap (cube_size up to 512, the RealScan's limit)
static size_t light_record(const ArTakeLight* L) { return sizeof *L + (size_t)L->cube_size * L->cube_size * 6 * 8; }

int artake_light_count(const char* dir) {
    char p[1200];
    snprintf(p, sizeof p, "%s/luz.bin", dir);
    FILE* f = tl_fopen(p, "rb");
    if (!f) return 0;
    int n = 0;
    ArTakeLight L;
    while (fread(&L, sizeof L, 1, f) == 1 && L.cube_size <= 512) {
        n++;
        if (L.cube_size && fseek(f, (long)(light_record(&L) - sizeof L), SEEK_CUR) != 0) break;
    }
    fclose(f);
    return n;
}

bool artake_read_light(const char* dir, ArTakeLight* out, uint16_t** cube) {
    if (cube) *cube = NULL;
    char p[1200];
    snprintf(p, sizeof p, "%s/luz.bin", dir);
    size_t n = 0;
    char* d = read_all(p, &n);
    if (!d) return false;
    size_t off = 0, best = (size_t)-1, best_nc = (size_t)-1;
    while (off + sizeof(ArTakeLight) <= n) {
        ArTakeLight L;
        memcpy(&L, d + off, sizeof L);
        if (L.cube_size > 512 || off + light_record(&L) > n) break;
        if (L.valid) {
            if (L.cube_size) best = off;
            else best_nc = off;
        }
        off += light_record(&L);
    }
    if (best == (size_t)-1) best = best_nc;
    bool ok = best != (size_t)-1;
    if (ok) {
        memcpy(out, d + best, sizeof *out);
        if (cube && out->cube_size) {
            size_t bytes = (size_t)out->cube_size * out->cube_size * 6 * 8;
            *cube = malloc(bytes);
            if (*cube) memcpy(*cube, d + best + sizeof *out, bytes);
        }
        if (cube && !*cube) out->cube_size = 0;
    }
    free(d);
    return ok;
}
