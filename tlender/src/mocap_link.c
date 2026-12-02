// Mocap by video, MC1: the phone as a camera of the PC (mocap_link.h). Its own unit: winsock2.h first.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "mocap_os.h"

#include "mocap_link.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "artake.h"
#include "i18n.h"
#include "image.h"
#include "imageout.h"
#include "mocap_cam.h"
#include "platform.h"
#include "platform_files.h"

#ifdef _WIN32
typedef SOCKET sock_t;
#define BADSOCK INVALID_SOCKET
#define closesock closesocket
#define SEND_FLAGS 0
#else
typedef int sock_t;
#define BADSOCK (-1)
#define closesock close
#define SEND_FLAGS MSG_NOSIGNAL
#endif

#define MSG_MAGIC 0x434D4C54u // "TLMC"
#define MSG_MAX (16u << 20)
#define FILE_CHUNK (256 * 1024)
#define PREVIEW_W 320
#define PREVIEW_EVERY 0.125
#define PING_EVERY 0.25

enum {
    M_HELLO = 1, M_PING, M_PONG, M_START, M_STOP, M_PREVIEW, M_STATUS, M_TIMES, M_FILE_BEGIN, M_FILE_DATA, M_FILE_END,
    M_BYE,
    M_VCAM,    // phone -> PC: the virtual camera's input (vcam.h)
    M_VCAM_FB, // PC -> phone: the camera it moves, the lens, the take
    M_VCAM_IMG, // PC -> phone: the camera's image (JPEG), the monitor
    M_TAKE_OK,  // PC -> phone (B4): the ARCore take it sent arrived and was unpacked (u32 ok, its folder)
};
#define HELLO_VCAM 1u // HELLO's flags: a virtual camera
#define HELLO_TAKE 2u // (B4) a phone that only sends an ARCore take (artake.h), then leaves
#define VCAM_FB_EVERY 0.125

static bool net_init(void) {
#ifdef _WIN32
    static int up = 0;
    if (!up) {
        WSADATA d;
        up = WSAStartup(MAKEWORD(2, 2), &d) == 0 ? 1 : -1;
    }
    return up == 1;
#else
    return true;
#endif
}

static void set_nodelay(sock_t s) {
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
}

static int wait_readable(sock_t s, sock_t s2, int ms, bool* first, bool* second) {
    fd_set r;
    FD_ZERO(&r);
    FD_SET(s, &r);
    sock_t top = s;
    if (s2 != BADSOCK) {
        FD_SET(s2, &r);
        if (s2 > top) top = s2;
    }
    struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };
    int n = select((int)top + 1, &r, NULL, NULL, &tv);
    if (first) *first = n > 0 && FD_ISSET(s, &r);
    if (second) *second = n > 0 && s2 != BADSOCK && FD_ISSET(s2, &r);
    return n;
}

static bool send_all(sock_t s, const void* data, size_t n) {
    const char* p = data;
    while (n) {
        int k = send(s, p, (int)(n > (1u << 20) ? (1u << 20) : n), SEND_FLAGS);
        if (k <= 0) return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

// --- Messages ------------------------------------------------------------------------------------------------------

typedef struct Out {
    uint8_t* p;
    size_t n, cap;
    bool bad;
} Out;
static void out_put(Out* o, const void* d, size_t n) {
    if (o->bad) return;
    if (o->n + n > o->cap) {
        size_t cap = o->cap ? o->cap : 256;
        while (cap < o->n + n) cap *= 2;
        uint8_t* g = realloc(o->p, cap);
        if (!g) {
            o->bad = true;
            return;
        }
        o->p = g;
        o->cap = cap;
    }
    if (n) memcpy(o->p + o->n, d, n);
    o->n += n;
}
static void out_u32(Out* o, uint32_t v) {
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    out_put(o, b, 4);
}
static void out_u64(Out* o, uint64_t v) {
    out_u32(o, (uint32_t)v);
    out_u32(o, (uint32_t)(v >> 32));
}
static void out_f64(Out* o, double d) {
    uint64_t v;
    memcpy(&v, &d, 8);
    out_u64(o, v);
}
static void out_f32(Out* o, float f) {
    uint32_t v;
    memcpy(&v, &f, 4);
    out_u32(o, v);
}
static void out_str(Out* o, const char* s) {
    uint32_t n = (uint32_t)strlen(s ? s : "");
    out_u32(o, n);
    out_put(o, s, n);
}
static void out_begin(Out* o, int type) {
    o->n = 0;
    o->bad = false;
    out_u32(o, MSG_MAGIC);
    out_u32(o, (uint32_t)type);
    out_u32(o, 0);
}
static bool out_send(Out* o, sock_t s) {
    if (o->bad || o->n < 12) return false;
    uint32_t len = (uint32_t)(o->n - 12);
    for (int i = 0; i < 4; i++) o->p[8 + i] = (uint8_t)(len >> (8 * i));
    return send_all(s, o->p, o->n);
}

typedef struct In {
    const uint8_t* p;
    size_t n, at;
    bool bad;
} In;
static bool in_get(In* r, void* d, size_t n) {
    if (r->bad || n > r->n - r->at) {
        r->bad = true;
        if (d) memset(d, 0, n);
        return false;
    }
    if (d) memcpy(d, r->p + r->at, n);
    r->at += n;
    return true;
}
static uint32_t in_u32(In* r) {
    uint8_t b[4];
    if (!in_get(r, b, 4)) return 0;
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
static uint64_t in_u64(In* r) {
    uint64_t lo = in_u32(r);
    return lo | (uint64_t)in_u32(r) << 32;
}
static double in_f64(In* r) {
    uint64_t v = in_u64(r);
    double d;
    memcpy(&d, &v, 8);
    return d;
}
static int32_t in_i32(In* r) { return (int32_t)in_u32(r); }
static float in_f32(In* r) {
    uint32_t v = in_u32(r);
    float f;
    memcpy(&f, &v, 4);
    return f == f ? f : 0.0f; // never a NaN into the scene
}
static void in_str(In* r, char* out, size_t cap) {
    uint32_t n = in_u32(r);
    if (r->bad || n > r->n - r->at) {
        r->bad = true;
        if (cap) out[0] = 0;
        return;
    }
    size_t k = n < cap ? n : cap - 1;
    if (cap) {
        memcpy(out, r->p + r->at, k);
        out[k] = 0;
    }
    r->at += n;
}

// The bytes a connection received, cut into messages
typedef struct Rx {
    uint8_t* p;
    size_t n, cap;
} Rx;
// Reads what the socket has. False when the connection closed or failed.
static bool rx_fill(Rx* x, sock_t s) {
    if (x->cap - x->n < 65536) {
        size_t cap = x->cap ? x->cap * 2 : 131072;
        while (cap - x->n < 65536) cap *= 2;
        uint8_t* g = realloc(x->p, cap);
        if (!g) return false;
        x->p = g;
        x->cap = cap;
    }
    int k = recv(s, (char*)x->p + x->n, (int)(x->cap - x->n), 0);
    if (k <= 0) return false;
    x->n += (size_t)k;
    return true;
}
// The next whole message: its type and payload (valid until the next rx_pop). 0: none yet; -1: garbage.
static int rx_next(Rx* x, In* payload, size_t* used) {
    if (x->n < 12) return 0;
    In h = { x->p, x->n, 0, false };
    uint32_t magic = in_u32(&h), type = in_u32(&h), len = in_u32(&h);
    if (magic != MSG_MAGIC || len > MSG_MAX) return -1;
    if (x->n < 12u + len) {
        if (x->cap < 12u + len) { // room for the whole message
            uint8_t* g = realloc(x->p, 12u + len);
            if (!g) return -1;
            x->p = g;
            x->cap = 12u + len;
        }
        return 0;
    }
    payload->p = x->p + 12;
    payload->n = len;
    payload->at = 0;
    payload->bad = false;
    *used = 12u + len;
    return (int)type;
}
static void rx_pop(Rx* x, size_t used) {
    memmove(x->p, x->p + used, x->n - used);
    x->n -= used;
}

static uint64_t fnv_add(uint64_t h, const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}
#define FNV_START 14695981039346656037ull

// --- The PC's side -------------------------------------------------------------------------------------------------

typedef struct Phone {
    bool used;
    sock_t s;
    TlThread* thread;
    volatile int quit;
    struct MocapLinkServer* server;
    MocapPhoneInfo info;
    MocapClock clock;
    volatile int cmd_start, cmd_stop;
    int req_w, req_h;
    double req_fps;
    uint8_t* preview;
    int pw, ph;
    double rate_t0;
    int rate_n0;
    double* times;  // the recording's frame times on the phone's clock
    int time_count;
    char file_path[1024];
    FILE* file;
    uint64_t hash;
    bool done, collected;
    bool is_take; // (B4) the file is an ARCore take (.tltake)
    uint64_t file_declared; // the size M_FILE_BEGIN said
    bool file_refused;      // too big, more than declared, not a take on the take server: the rest is dropped
    double drop_at;         // the connection ends then (after a refusal, so the phone reads why first)
    double rec_fps;
    int rec_w, rec_h;
    // a virtual camera (vcam.h)
    VcamInput vcam_in;
    bool vcam_has;
    double vcam_t0;
    int vcam_n0;
    VcamFeedback fb;
    volatile int fb_dirty;
    uint8_t* img;        // the monitor's next image (RGBA, under lock), NULL: none waiting
    int img_w, img_h, img_quality;
    double img_t;        // when the PC handed it over
} Phone;

struct MocapLinkServer {
    sock_t listen, udp;
    int port;
    TlThread* thread;
    volatile int quit;
    MocapLock lock;
    char media_dir[1024];
    char host_name[64];
    int file_counter;
    int connections;
    MocapServerOpts opts; // (B4) the take server's limits
    int refused;          // connections from outside the local network
    char refused_addr[48];
    Phone phones[MOCAP_LINK_MAX_PHONES];
};

static void clean_name(char* s) {
    for (; *s; s++) {
        char c = *s;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) *s = '_';
    }
}

static void phone_status(Phone* p, int state, const char* text) {
    MOCAP_LOCK(&p->server->lock);
    if (state >= 0) p->info.state = state;
    if (text) snprintf(p->info.status, sizeof p->info.status, "%s", text);
    MOCAP_UNLOCK(&p->server->lock);
}

// (B4) A file refused: what came is deleted, the rest is dropped, a take's phone hears why (M_TAKE_OK 0) and the
// connection ends 2 s later
static void file_refuse(Phone* p, const char* why, double now) {
    MocapLinkServer* srv = p->server;
    if (p->file) {
        fclose(p->file);
        p->file = NULL;
    }
    if (p->file_path[0]) remove(p->file_path);
    p->file_refused = true;
    p->drop_at = now + 2.0;
    MOCAP_LOCK(&srv->lock);
    p->info.state = MOCAP_PHONE_ERROR;
    p->done = p->collected = true; // nothing to collect
    snprintf(p->info.status, sizeof p->info.status, "%s", why);
    MOCAP_UNLOCK(&srv->lock);
    if (p->is_take || p->info.take) {
        Out o = { 0 };
        out_begin(&o, M_TAKE_OK);
        out_u32(&o, 0u);
        out_str(&o, why);
        out_send(&o, p->s);
        free(o.p);
    }
}

static void handle_phone_msg(Phone* p, int type, In* m, double arrival) {
    MocapLinkServer* srv = p->server;
    switch (type) {
    case M_HELLO: {
        MocapPhoneInfo hi = { 0 };
        uint32_t ver = in_u32(m);
        (void)ver;
        in_str(m, hi.name, sizeof hi.name);
        in_str(m, hi.camera, sizeof hi.camera);
        hi.width = in_i32(m);
        hi.height = in_i32(m);
        hi.rotation = in_i32(m);
        hi.fps = in_f64(m);
        uint32_t flags = m->at + 4 <= m->n ? in_u32(m) : 0; // older phones end here
        MOCAP_LOCK(&srv->lock);
        p->info.vcam = (flags & HELLO_VCAM) != 0;
        p->info.take = (flags & HELLO_TAKE) != 0;
        if (srv->opts.takes_only && !p->info.take) { // (B4) the take server takes no mocap or VCam phone
            p->info.state = MOCAP_PHONE_ERROR;
            snprintf(p->info.status, sizeof p->info.status, "%s", TR("Este servidor só recebe tomadas de tracking."));
            p->drop_at = arrival;
        }
        snprintf(p->info.name, sizeof p->info.name, "%s", hi.name);
        snprintf(p->info.camera, sizeof p->info.camera, "%s", hi.camera);
        p->info.width = hi.width;
        p->info.height = hi.height;
        p->info.rotation = hi.rotation;
        p->info.fps = hi.fps;
        MOCAP_UNLOCK(&srv->lock);
        break;
    }
    case M_PONG: {
        double t0 = in_f64(m), t1 = in_f64(m), t2 = in_f64(m);
        if (m->bad) break;
        MOCAP_LOCK(&srv->lock);
        if (mocap_clock_add(&p->clock, t0, t1, t2, arrival) && mocap_clock_solve(&p->clock)) {
            p->info.clock_valid = true;
            p->info.clock_offset = p->clock.offset;
            p->info.clock_error = p->clock.error;
            p->info.clock_drift = p->clock.drift;
        }
        p->info.clock_samples = p->clock.count;
        if (p->info.state == MOCAP_PHONE_CONNECTED && p->clock.count >= 8 && p->info.clock_valid)
            p->info.state = MOCAP_PHONE_READY;
        MOCAP_UNLOCK(&srv->lock);
        break;
    }
    case M_PREVIEW: {
        in_f64(m); // the frame's time on the phone (shown later by MC11)
        int w = 0, h = 0;
        char err[64];
        uint8_t* rgba = m->bad ? NULL : jpeg_decode_rgba(m->p + m->at, m->n - m->at, &w, &h, err, sizeof err);
        if (!rgba) break;
        MOCAP_LOCK(&srv->lock);
        free(p->preview);
        p->preview = rgba;
        p->pw = w;
        p->ph = h;
        p->info.preview_serial++;
        if (p->rate_t0 == 0.0 || arrival - p->rate_t0 > 1.0) {
            if (p->rate_t0 != 0.0) p->info.preview_rate = (p->info.preview_serial - p->rate_n0) / (arrival - p->rate_t0);
            p->rate_t0 = arrival;
            p->rate_n0 = p->info.preview_serial;
        }
        MOCAP_UNLOCK(&srv->lock);
        break;
    }
    case M_VCAM: {
        VcamInput in;
        memset(&in, 0, sizeof in);
        in.seq = in_u32(m);
        in.time = in_f64(m);
        for (int k = 0; k < 4; k++) in.q[k] = in_f32(m);
        in.q_valid = in_u32(m) != 0;
        in.move[0] = in_f32(m);
        in.move[1] = in_f32(m);
        in.lift = in_f32(m);
        in.turn = in_f32(m);
        in.lens_mm = in_f32(m);
        in.recenter = in_u32(m);
        in.record = in_u32(m);
        if (m->bad) break;
        if (m->at + 4 <= m->n) { // the configurable controls and the position (older phones end before)
            in.tilt = in_f32(m);
            in.speed = in_f32(m);
            in.focus_m = in_f32(m);
            in.fstop = in_f32(m);
            for (int k = 0; k < VCB_COUNT; k++) in.buttons[k] = in_u32(m);
            in.q_source = (int)in_u32(m);
            in.pos_valid = in_u32(m) != 0;
            for (int k = 0; k < 3; k++) in.pos[k] = in_f32(m);
            if (m->bad) { // cut short: what came before stays, the rest is off
                memset(in.buttons, 0, sizeof in.buttons);
                in.pos_valid = false;
                in.tilt = in.speed = in.focus_m = in.fstop = 0.0f;
                in.q_source = 0;
            }
        }
        MOCAP_LOCK(&srv->lock);
        p->vcam_in = in;
        p->vcam_has = true;
        p->info.vcam_serial++;
        if (p->vcam_t0 == 0.0 || arrival - p->vcam_t0 > 1.0) {
            if (p->vcam_t0 != 0.0) p->info.vcam_rate = (p->info.vcam_serial - p->vcam_n0) / (arrival - p->vcam_t0);
            p->vcam_t0 = arrival;
            p->vcam_n0 = p->info.vcam_serial;
        }
        MOCAP_UNLOCK(&srv->lock);
        break;
    }
    case M_STATUS: {
        int st = in_i32(m), frames = in_i32(m);
        char text[160];
        in_str(m, text, sizeof text);
        MOCAP_LOCK(&srv->lock);
        p->info.frames_recorded = frames;
        snprintf(p->info.status, sizeof p->info.status, "%s", text);
        if (st == MOCAP_CLIENT_ERROR && p->info.state == MOCAP_PHONE_RECORDING) p->info.state = MOCAP_PHONE_ERROR;
        MOCAP_UNLOCK(&srv->lock);
        break;
    }
    case M_TIMES: {
        int w = in_i32(m), h = in_i32(m);
        double fps = in_f64(m);
        int n = in_i32(m);
        if (m->bad || n < 0 || (size_t)n * 8u > m->n - m->at) break;
        double* t = malloc((size_t)(n ? n : 1) * sizeof *t);
        if (!t) break;
        for (int i = 0; i < n; i++) t[i] = in_f64(m);
        MOCAP_LOCK(&srv->lock);
        free(p->times);
        p->times = t;
        p->time_count = n;
        p->rec_w = w;
        p->rec_h = h;
        p->rec_fps = fps;
        p->info.frames_recorded = n;
        MOCAP_UNLOCK(&srv->lock);
        break;
    }
    case M_FILE_BEGIN: {
        uint64_t size = in_u64(m);
        char ext[16];
        in_str(m, ext, sizeof ext);
        bool take = strcmp(ext, ARTAKE_PACK_EXT) == 0; // (B4) an ARCore take, unpacked when it ends
        if (!take && strcmp(ext, ".mp4") != 0 && strcmp(ext, ".avi") != 0 && strcmp(ext, ".mov") != 0) snprintf(ext, sizeof ext, ".mp4");
        if (p->file) { // a file that never ended: a take's part is no use
            fclose(p->file);
            p->file = NULL;
            if (p->is_take) remove(p->file_path);
        }
        p->is_take = take || srv->opts.takes_only;
        p->file_declared = size;
        p->file_refused = false;
        p->file_path[0] = 0;
        uint64_t take_max = srv->opts.take_max_bytes ? srv->opts.take_max_bytes : ARTAKE_MAX_TAKE_BYTES;
        if (!take && srv->opts.takes_only) {
            file_refuse(p, TR("Este servidor só recebe tomadas de tracking."), arrival);
            break;
        }
        if (take && !srv->opts.takes_only) { // only the take server (MOCAP_LINK_TAKE_PORT) unpacks takes, not the mocap's/VCam's
            file_refuse(p, TR("Este servidor não recebe tomadas de tracking (use Janela > Tomada de tracking (ARCore) no PC)."),
                        arrival);
            break;
        }
        if (take && size > take_max) {
            char why[200];
            snprintf(why, sizeof why, TR("Tomada grande demais: %.2f GB (o limite do PC é %.2f GB)."), size / 1073741824.0,
                     take_max / 1073741824.0);
            file_refuse(p, why, arrival);
            break;
        }
        char name[64];
        MOCAP_LOCK(&srv->lock);
        snprintf(name, sizeof name, "%s", p->info.name[0] ? p->info.name : "celular");
        int n = ++srv->file_counter;
        char dir[1024];
        snprintf(dir, sizeof dir, "%s", srv->media_dir);
        MOCAP_UNLOCK(&srv->lock);
        clean_name(name);
        tl_make_dirs(dir);
        char path[1024];
        for (int k = 0; k < 1000; k++) { // a name not taken yet
            snprintf(path, sizeof path, "%s%s%s_%03d%s", dir, dir[0] ? "/" : "", name, n + k, ext);
            uint64_t sz;
            int64_t mt;
            bool is_dir;
            if (!tl_file_stat(path, &sz, &mt, &is_dir)) break;
        }
        p->file = tl_fopen(path, "wb");
        p->hash = FNV_START;
        MOCAP_LOCK(&srv->lock);
        snprintf(p->file_path, sizeof p->file_path, "%s", path);
        p->info.file_total = (int64_t)size;
        p->info.file_bytes = 0;
        p->info.state = p->file ? MOCAP_PHONE_SENDING : MOCAP_PHONE_ERROR;
        if (!p->file) snprintf(p->info.status, sizeof p->info.status, TR("Não foi possível gravar %s"), path);
        p->done = false;
        p->collected = false;
        MOCAP_UNLOCK(&srv->lock);
        break;
    }
    case M_FILE_DATA: {
        size_t n = m->n - m->at;
        if (p->file_refused) break; // the rest of a refused file
        // (B4) never more than the phone declared (a take always; a video when it said its size)
        if (p->file && (p->is_take || p->file_declared) && (uint64_t)p->info.file_bytes + n > p->file_declared) {
            file_refuse(p, TR("O celular mandou mais dados do que o tamanho que declarou: o arquivo foi apagado."), arrival);
            break;
        }
        if (p->file && n) {
            if (fwrite(m->p + m->at, 1, n, p->file) != n) {
                fclose(p->file);
                p->file = NULL;
                phone_status(p, MOCAP_PHONE_ERROR, TR("Disco cheio: o vídeo do celular não foi gravado."));
            }
            p->hash = fnv_add(p->hash, m->p + m->at, n);
        }
        MOCAP_LOCK(&srv->lock);
        p->info.file_bytes += (int64_t)n;
        MOCAP_UNLOCK(&srv->lock);
        break;
    }
    case M_FILE_END: {
        uint64_t hash = in_u64(m);
        if (p->file_refused) break; // already answered
        bool ok = p->file != NULL;
        if (p->file && fclose(p->file) != 0) ok = false;
        p->file = NULL;
        ok = ok && hash == p->hash;
        if (p->is_take && (!ok || (uint64_t)p->info.file_bytes != p->file_declared)) { // (B4) the phone hears why
            file_refuse(p, TR("A tomada chegou incompleta ou corrompida: foi apagada."), arrival);
            break;
        }
        if (ok && p->is_take) { // (B4) the take's folder next to the file (media_dir/tomadas/<name>), the phone told
            char parent[1100], dir[1024] = "", err[256] = "";
            MOCAP_LOCK(&srv->lock);
            snprintf(parent, sizeof parent, "%s%stomadas", srv->media_dir, srv->media_dir[0] ? "/" : "");
            MOCAP_UNLOCK(&srv->lock);
            tl_make_dirs(parent);
            bool un = artake_unpack_ex(p->file_path, parent, srv->opts.take_max_bytes, srv->opts.take_max_file, dir,
                                       sizeof dir, err, sizeof err);
            remove(p->file_path); // a pack that does not unpack is no use either
            if (!un) p->drop_at = arrival + 2.0;
            MOCAP_LOCK(&srv->lock);
            p->done = p->collected = true; // not a video of the mocap take
            p->info.state = un ? MOCAP_PHONE_DONE : MOCAP_PHONE_ERROR;
            snprintf(p->info.take_dir, sizeof p->info.take_dir, "%s", un ? dir : "");
            if (un) snprintf(p->info.status, sizeof p->info.status, TR("Tomada recebida: %s"), dir);
            else snprintf(p->info.status, sizeof p->info.status, "%s", err);
            MOCAP_UNLOCK(&srv->lock);
            Out o = { 0 };
            out_begin(&o, M_TAKE_OK);
            out_u32(&o, un ? 1u : 0u);
            out_str(&o, un ? dir : err);
            out_send(&o, p->s);
            free(o.p);
            break;
        }
        MOCAP_LOCK(&srv->lock);
        if (ok) {
            p->done = true;
            p->info.state = MOCAP_PHONE_DONE;
            snprintf(p->info.status, sizeof p->info.status, "%s", TR("Vídeo recebido"));
        } else {
            p->info.state = MOCAP_PHONE_ERROR;
            snprintf(p->info.status, sizeof p->info.status, "%s", TR("O vídeo do celular chegou corrompido."));
        }
        MOCAP_UNLOCK(&srv->lock);
        break;
    }
    default: break;
    }
}

static int phone_main(void* arg) {
    Phone* p = arg;
    MocapLinkServer* srv = p->server;
    Rx rx = { 0 };
    Out o = { 0 };
    double next_ping = 0.0, next_fb = 0.0;
    bool alive = true;
    while (alive && !p->quit && !srv->quit) {
        bool readable = false;
        wait_readable(p->s, BADSOCK, 10, &readable, NULL);
        double now = tl_time_seconds();
        if (readable) {
            if (!rx_fill(&rx, p->s)) {
                alive = false;
                break;
            }
            for (;;) {
                In m;
                size_t used = 0;
                int type = rx_next(&rx, &m, &used);
                if (type == 0) break;
                if (type < 0) {
                    alive = false;
                    break;
                }
                handle_phone_msg(p, type, &m, now);
                rx_pop(&rx, used);
            }
        }
        if (p->drop_at > 0.0 && now >= p->drop_at) break; // (B4) a refused file: the phone was told why
        int state;
        MOCAP_LOCK(&srv->lock);
        state = p->info.state;
        MOCAP_UNLOCK(&srv->lock);
        if (alive && state != MOCAP_PHONE_SENDING && tl_time_seconds() >= next_ping) {
            out_begin(&o, M_PING);
            out_f64(&o, tl_time_seconds());
            alive = out_send(&o, p->s);
            next_ping = tl_time_seconds() + (p->clock.count < 40 ? PING_EVERY : 1.0); // quick at first, then 1 a second
        }
        if (alive && p->cmd_start) {
            p->cmd_start = 0;
            out_begin(&o, M_START);
            out_u32(&o, (uint32_t)p->req_w);
            out_u32(&o, (uint32_t)p->req_h);
            out_f64(&o, p->req_fps);
            alive = out_send(&o, p->s);
            MOCAP_LOCK(&srv->lock);
            p->info.state = MOCAP_PHONE_RECORDING;
            p->info.frames_recorded = 0;
            p->done = p->collected = false;
            MOCAP_UNLOCK(&srv->lock);
        }
        if (alive && p->cmd_stop) {
            p->cmd_stop = 0;
            out_begin(&o, M_STOP);
            alive = out_send(&o, p->s);
        }
        if (alive && p->info.vcam && (p->fb_dirty || tl_time_seconds() >= next_fb)) {
            VcamFeedback fb;
            MOCAP_LOCK(&srv->lock);
            fb = p->fb;
            p->fb_dirty = 0;
            MOCAP_UNLOCK(&srv->lock);
            out_begin(&o, M_VCAM_FB);
            out_str(&o, fb.camera);
            out_f32(&o, fb.lens_mm);
            out_u32(&o, fb.camera_serial);
            out_u32(&o, (fb.controlling ? 1u : 0u) | (fb.recording ? 2u : 0u) | (fb.playing ? 4u : 0u) | (fb.dof ? 8u : 0u));
            out_u32(&o, (uint32_t)fb.frame);
            out_f32(&o, fb.sensor_mm);
            out_f32(&o, fb.focus_m);
            out_f32(&o, fb.fstop);
            alive = out_send(&o, p->s);
            next_fb = tl_time_seconds() + VCAM_FB_EVERY;
        }
        if (alive && p->info.vcam) { // the monitor: compressed here, off the PC's main loop
            uint8_t* rgba = NULL;
            int w = 0, h = 0, q = 60;
            double t = 0.0;
            MOCAP_LOCK(&srv->lock);
            if (p->img) {
                rgba = p->img;
                p->img = NULL;
                w = p->img_w, h = p->img_h, q = p->img_quality, t = p->img_t;
            }
            MOCAP_UNLOCK(&srv->lock);
            if (rgba) {
                double c0 = tl_time_seconds();
                uint8_t* rgb = malloc((size_t)w * h * 3);
                size_t len = 0;
                uint8_t* jpg = NULL;
                if (rgb) {
                    for (int k = 0; k < w * h; k++) memcpy(rgb + (size_t)k * 3, rgba + (size_t)k * 4, 3);
                    jpg = jpeg_encode(rgb, w, h, 3, q, &len);
                }
                free(rgb);
                free(rgba);
                if (jpg) {
                    double c1 = tl_time_seconds();
                    out_begin(&o, M_VCAM_IMG);
                    out_f64(&o, t);
                    out_put(&o, jpg, len);
                    free(jpg);
                    alive = out_send(&o, p->s);
                    MOCAP_LOCK(&srv->lock);
                    p->info.vcam_images++;
                    p->info.vcam_image_kb = (double)len / 1024.0;
                    p->info.vcam_image_ms = (c1 - c0) * 1000.0;
                    MOCAP_UNLOCK(&srv->lock);
                }
            }
        }
    }
    if (p->file) {
        fclose(p->file);
        p->file = NULL;
        if (p->is_take) remove(p->file_path); // (B4) a take cut by the connection: its part is no use
    }
    MOCAP_LOCK(&srv->lock);
    if (p->info.state != MOCAP_PHONE_DONE && !(p->info.state == MOCAP_PHONE_ERROR && p->info.take))
        p->info.state = MOCAP_PHONE_GONE; // a take refused keeps its reason on the PC's list
    MOCAP_UNLOCK(&srv->lock);
    closesock(p->s);
    p->s = BADSOCK;
    free(rx.p);
    free(o.p);
    return 0;
}

static void answer_discovery(MocapLinkServer* srv) {
    char buf[64];
    struct sockaddr_in from;
#ifdef _WIN32
    int fl = sizeof from;
#else
    socklen_t fl = sizeof from;
#endif
    int k = recvfrom(srv->udp, buf, sizeof buf - 1, 0, (struct sockaddr*)&from, &fl);
    if (k < 5 || memcmp(buf, "TLMC?", 5) != 0) return;
    if (srv->opts.local_only) { // (B4) no answer outside the local network
        char ip[48] = "";
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        if (!mocap_link_addr_is_local(ip)) return;
    }
    char reply[128];
    int n = snprintf(reply, sizeof reply, "TLMC! %d %s", srv->port, srv->host_name);
    sendto(srv->udp, reply, n, 0, (struct sockaddr*)&from, fl);
}

static void phone_free(Phone* p) {
    if (p->thread) {
        p->quit = 1;
        tl_thread_join(p->thread);
        p->thread = NULL;
    }
    free(p->img);
    free(p->preview);
    free(p->times);
    if (p->file) fclose(p->file);
    memset(p, 0, sizeof *p);
    p->s = BADSOCK;
}

static int server_main(void* arg) {
    MocapLinkServer* srv = arg;
    while (!srv->quit) {
        bool tcp = false, udp = false;
        wait_readable(srv->listen, srv->udp, 100, &tcp, &udp);
        if (udp) answer_discovery(srv);
        if (!tcp) continue;
        struct sockaddr_in from;
#ifdef _WIN32
        int fl = sizeof from;
#else
        socklen_t fl = sizeof from;
#endif
        sock_t s = accept(srv->listen, (struct sockaddr*)&from, &fl);
        if (s == BADSOCK) continue;
        if (srv->opts.local_only) { // (B4) only the local network (the phones on the Wi-Fi)
            char ip[48] = "";
            inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
            if (!mocap_link_addr_is_local(ip)) {
                closesock(s);
                MOCAP_LOCK(&srv->lock);
                srv->refused++;
                snprintf(srv->refused_addr, sizeof srv->refused_addr, "%s", ip);
                MOCAP_UNLOCK(&srv->lock);
                continue;
            }
        }
        set_nodelay(s);
        MOCAP_LOCK(&srv->lock);
        int slot = -1;
        for (int i = 0; i < MOCAP_LINK_MAX_PHONES && slot < 0; i++)
            if (!srv->phones[i].used) slot = i;
        for (int i = 0; i < MOCAP_LINK_MAX_PHONES && slot < 0; i++) { // a phone that left and whose video was taken
            Phone* q = &srv->phones[i];
            if (q->info.state == MOCAP_PHONE_GONE || (q->info.state == MOCAP_PHONE_DONE && q->collected && q->s == BADSOCK) ||
                (q->info.state == MOCAP_PHONE_ERROR && q->info.take && q->s == BADSOCK)) // (B4) a take refused, gone
                slot = i;
        }
        MOCAP_UNLOCK(&srv->lock);
        if (slot < 0) {
            closesock(s);
            continue;
        }
        Phone* p = &srv->phones[slot];
        if (p->used) phone_free(p); // its thread ended (GONE)
        MOCAP_LOCK(&srv->lock);
        memset(p, 0, sizeof *p);
        p->used = true;
        p->s = s;
        p->server = srv;
        mocap_clock_reset(&p->clock);
        inet_ntop(AF_INET, &from.sin_addr, p->info.address, sizeof p->info.address);
        p->info.state = MOCAP_PHONE_CONNECTED;
        p->info.connection = ++srv->connections;
        MOCAP_UNLOCK(&srv->lock);
        p->thread = tl_thread_start(phone_main, p);
    }
    return 0;
}

bool mocap_link_addr_is_local(const char* ipv4) {
    struct in_addr a;
    if (!ipv4 || !ipv4[0] || inet_pton(AF_INET, ipv4, &a) != 1) return false;
    uint32_t v = ntohl(a.s_addr);
    uint32_t b0 = v >> 24, b1 = (v >> 16) & 0xff;
    return b0 == 127 || b0 == 10 || (b0 == 172 && b1 >= 16 && b1 <= 31) || (b0 == 192 && b1 == 168) ||
           (b0 == 169 && b1 == 254);
}

int mocap_link_server_refused(MocapLinkServer* s, char* last, size_t cap) {
    if (!s) return 0;
    MOCAP_LOCK(&s->lock);
    int n = s->refused;
    if (last && cap) snprintf(last, cap, "%s", s->refused_addr);
    MOCAP_UNLOCK(&s->lock);
    return n;
}

MocapLinkServer* mocap_link_server_start(int port, const char* media_dir, char* err, size_t err_cap) {
    return mocap_link_server_start_ex(port, media_dir, NULL, err, err_cap);
}

MocapLinkServer* mocap_link_server_start_ex(int port, const char* media_dir, const MocapServerOpts* opts, char* err,
                                            size_t err_cap) {
    if (!net_init()) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("A rede não está disponível."));
        return NULL;
    }
    jpeg_tables_init();
    MocapLinkServer* srv = calloc(1, sizeof *srv);
    if (!srv) return NULL;
    MOCAP_LOCK_INIT(&srv->lock);
    for (int i = 0; i < MOCAP_LINK_MAX_PHONES; i++) srv->phones[i].s = BADSOCK;
    snprintf(srv->media_dir, sizeof srv->media_dir, "%s", media_dir ? media_dir : "");
    if (opts) srv->opts = *opts;
    if (gethostname(srv->host_name, sizeof srv->host_name) != 0) snprintf(srv->host_name, sizeof srv->host_name, "PC");
    srv->listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    srv->udp = BADSOCK;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    // port 0 (the tests): this machine only, so no firewall asks; else every address (the phones on the Wi-Fi)
    a.sin_addr.s_addr = htonl(port == 0 ? INADDR_LOOPBACK : INADDR_ANY);
    a.sin_port = htons((unsigned short)port);
    bool ok = srv->listen != BADSOCK && bind(srv->listen, (struct sockaddr*)&a, sizeof a) == 0 && listen(srv->listen, 8) == 0;
    if (ok) {
#ifdef _WIN32
        int al = sizeof a;
#else
        socklen_t al = sizeof a;
#endif
        getsockname(srv->listen, (struct sockaddr*)&a, &al);
        srv->port = ntohs(a.sin_port);
        // the discovery answers on the same port number over UDP (not fatal when it is taken)
        srv->udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (srv->udp != BADSOCK) {
            struct sockaddr_in u = a; // the same address as the TCP side
            if (bind(srv->udp, (struct sockaddr*)&u, sizeof u) != 0) {
                closesock(srv->udp);
                srv->udp = BADSOCK;
            }
        }
        srv->thread = tl_thread_start(server_main, srv);
        ok = srv->thread != NULL;
    }
    if (!ok) {
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível abrir a porta %d (outro programa a usa?)."), port);
        if (srv->listen != BADSOCK) closesock(srv->listen);
        if (srv->udp != BADSOCK) closesock(srv->udp);
        free(srv);
        return NULL;
    }
    return srv;
}

void mocap_link_server_stop(MocapLinkServer* s) {
    if (!s) return;
    s->quit = 1;
    tl_thread_join(s->thread);
    for (int i = 0; i < MOCAP_LINK_MAX_PHONES; i++) {
        Phone* p = &s->phones[i];
        if (p->used) {
            if (p->thread) {
                p->quit = 1;
                tl_thread_join(p->thread);
                p->thread = NULL;
            }
            if (p->s != BADSOCK) closesock(p->s);
            p->s = BADSOCK;
            phone_free(p);
        }
    }
    closesock(s->listen);
    if (s->udp != BADSOCK) closesock(s->udp);
    MOCAP_LOCK_FREE(&s->lock);
    free(s);
}

int mocap_link_server_port(const MocapLinkServer* s) { return s ? s->port : 0; }

void mocap_link_server_set_media_dir(MocapLinkServer* s, const char* media_dir) {
    MOCAP_LOCK(&s->lock);
    snprintf(s->media_dir, sizeof s->media_dir, "%s", media_dir ? media_dir : "");
    MOCAP_UNLOCK(&s->lock);
}

void mocap_link_local_addresses(char* out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    if (!net_init()) return;
    // The address the system would use to reach the network (a UDP "connect" sends nothing)
    sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s != BADSOCK) {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons(53);
        inet_pton(AF_INET, "10.255.255.254", &a.sin_addr);
        if (connect(s, (struct sockaddr*)&a, sizeof a) == 0) {
#ifdef _WIN32
            int al = sizeof a;
#else
            socklen_t al = sizeof a;
#endif
            if (getsockname(s, (struct sockaddr*)&a, &al) == 0 && a.sin_addr.s_addr != 0)
                inet_ntop(AF_INET, &a.sin_addr, out, (socklen_t)cap);
        }
        closesock(s);
    }
    // and every other IPv4 address of the machine's name
    char host[256];
    if (gethostname(host, sizeof host) != 0) return;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    if (getaddrinfo(host, NULL, &hints, &res) != 0) return;
    for (struct addrinfo* r = res; r; r = r->ai_next) {
        char ip[48];
        inet_ntop(AF_INET, &((struct sockaddr_in*)r->ai_addr)->sin_addr, ip, sizeof ip);
        if (strncmp(ip, "127.", 4) == 0 || strstr(out, ip)) continue;
        size_t n = strlen(out);
        snprintf(out + n, cap - n, "%s%s", n ? "\n" : "", ip);
    }
    freeaddrinfo(res);
}

int mocap_link_phone_count(MocapLinkServer* s) {
    int n = 0;
    MOCAP_LOCK(&s->lock);
    for (int i = 0; i < MOCAP_LINK_MAX_PHONES; i++)
        if (s->phones[i].used) n = i + 1;
    MOCAP_UNLOCK(&s->lock);
    return n;
}

bool mocap_link_phone_info(MocapLinkServer* s, int i, MocapPhoneInfo* out) {
    if (i < 0 || i >= MOCAP_LINK_MAX_PHONES) return false;
    MOCAP_LOCK(&s->lock);
    bool used = s->phones[i].used;
    if (used) *out = s->phones[i].info;
    MOCAP_UNLOCK(&s->lock);
    return used;
}

bool mocap_link_phone_preview(MocapLinkServer* s, int i, uint8_t** rgba, int* w, int* h, int* serial) {
    if (i < 0 || i >= MOCAP_LINK_MAX_PHONES) return false;
    bool got = false;
    MOCAP_LOCK(&s->lock);
    Phone* p = &s->phones[i];
    if (p->used && p->preview && p->info.preview_serial != *serial) {
        uint8_t* g = realloc(*rgba, (size_t)p->pw * p->ph * 4);
        if (g) {
            memcpy(g, p->preview, (size_t)p->pw * p->ph * 4);
            *rgba = g;
            *w = p->pw;
            *h = p->ph;
            *serial = p->info.preview_serial;
            got = true;
        }
    }
    MOCAP_UNLOCK(&s->lock);
    return got;
}

int mocap_link_record_start(MocapLinkServer* s, int width, int height, double fps) {
    int n = 0;
    MOCAP_LOCK(&s->lock);
    for (int i = 0; i < MOCAP_LINK_MAX_PHONES; i++) {
        Phone* p = &s->phones[i];
        if (!p->used || p->s == BADSOCK || p->info.state == MOCAP_PHONE_GONE || p->info.state == MOCAP_PHONE_RECORDING ||
            p->info.state == MOCAP_PHONE_SENDING || p->info.vcam)
            continue;
        p->req_w = width;
        p->req_h = height;
        p->req_fps = fps;
        p->cmd_start = 1;
        n++;
    }
    MOCAP_UNLOCK(&s->lock);
    return n;
}

void mocap_link_record_stop(MocapLinkServer* s) {
    MOCAP_LOCK(&s->lock);
    for (int i = 0; i < MOCAP_LINK_MAX_PHONES; i++) {
        Phone* p = &s->phones[i];
        if (p->used && p->info.state == MOCAP_PHONE_RECORDING) p->cmd_stop = 1;
    }
    MOCAP_UNLOCK(&s->lock);
}

bool mocap_link_busy(MocapLinkServer* s) {
    bool busy = false;
    MOCAP_LOCK(&s->lock);
    for (int i = 0; i < MOCAP_LINK_MAX_PHONES; i++) {
        const Phone* p = &s->phones[i];
        if (p->used && (p->info.state == MOCAP_PHONE_RECORDING || p->info.state == MOCAP_PHONE_SENDING || p->cmd_start)) busy = true;
    }
    MOCAP_UNLOCK(&s->lock);
    return busy;
}

int mocap_link_collect(MocapLinkServer* s, MocapTake* take, double take_origin) {
    int added = 0;
    MOCAP_LOCK(&s->lock);
    for (int i = 0; i < MOCAP_LINK_MAX_PHONES; i++) {
        Phone* p = &s->phones[i];
        if (!p->used || !p->done || p->collected || p->time_count <= 0) continue;
        mocap_clock_solve(&p->clock);
        MocapSource src;
        mocap_source_init(&src);
        src.kind = MOCAP_SRC_PHONE;
        snprintf(src.path, sizeof src.path, "%s", p->file_path);
        snprintf(src.name, sizeof src.name, "%s: %s", TR("Celular"), p->info.name);
        snprintf(src.device, sizeof src.device, "%s / %s", p->info.name, p->info.camera);
        src.width = p->rec_w;
        src.height = p->rec_h;
        src.fps_nominal = p->rec_fps;
        src.rotation = p->info.rotation;
        double first = p->times[0];
        double* rel = malloc((size_t)p->time_count * sizeof *rel);
        if (!rel) continue;
        for (int k = 0; k < p->time_count; k++) rel[k] = p->times[k] - first;
        bool ok = mocap_source_set_times(&src, rel, p->time_count);
        free(rel);
        if (!ok) continue;
        if (p->clock.valid) {
            src.sync_method = MOCAP_SYNC_CLOCK;
            src.sync_scale = 1.0 / (1.0 + p->clock.drift);
            src.sync_offset = mocap_clock_to_local(&p->clock, first) - take_origin;
            src.clock_error = p->clock.error;
            double frame = p->rec_fps > 0.0 ? 1.0 / p->rec_fps : 1.0 / 30.0;
            src.sync_confidence = p->clock.error < frame * 0.25 ? 0.95f : p->clock.error < frame * 0.5 ? 0.7f : 0.3f;
        }
        if (mocap_take_add_source(take, &src) >= 0) {
            p->collected = true;
            added++;
        }
        mocap_source_free(&src);
    }
    MOCAP_UNLOCK(&s->lock);
    if (added) mocap_take_update_duration(take);
    return added;
}

bool mocap_link_phone_vcam(MocapLinkServer* s, int i, VcamInput* out, int* serial) {
    if (!s || i < 0 || i >= MOCAP_LINK_MAX_PHONES) return false;
    MOCAP_LOCK(&s->lock);
    const Phone* p = &s->phones[i];
    bool ok = p->used && p->info.vcam && p->vcam_has && p->info.state != MOCAP_PHONE_GONE;
    if (ok) {
        *out = p->vcam_in;
        if (serial) *serial = p->info.vcam_serial;
    }
    MOCAP_UNLOCK(&s->lock);
    return ok;
}

void mocap_link_phone_vcam_feedback(MocapLinkServer* s, int i, const VcamFeedback* fb) {
    if (!s || i < 0 || i >= MOCAP_LINK_MAX_PHONES) return;
    MOCAP_LOCK(&s->lock);
    Phone* p = &s->phones[i];
    if (p->used && p->info.vcam) {
        bool changed = strcmp(p->fb.camera, fb->camera) != 0 || p->fb.camera_serial != fb->camera_serial ||
                       p->fb.controlling != fb->controlling || p->fb.recording != fb->recording ||
                       p->fb.playing != fb->playing || fabsf(p->fb.lens_mm - fb->lens_mm) > 0.05f || p->fb.dof != fb->dof ||
                       fabsf(p->fb.focus_m - fb->focus_m) > 0.005f || fabsf(p->fb.fstop - fb->fstop) > 0.01f;
        p->fb = *fb;
        if (changed) p->fb_dirty = 1;
    }
    MOCAP_UNLOCK(&s->lock);
}

bool mocap_link_phone_vcam_image(MocapLinkServer* s, int i, const uint8_t* rgba, int w, int h, int quality) {
    if (!s || i < 0 || i >= MOCAP_LINK_MAX_PHONES || !rgba || w <= 0 || h <= 0) return false;
    MOCAP_LOCK(&s->lock);
    Phone* p = &s->phones[i];
    bool ok = p->used && p->info.vcam && p->info.state != MOCAP_PHONE_GONE && !p->img;
    MOCAP_UNLOCK(&s->lock);
    if (!ok) return false;
    uint8_t* copy = malloc((size_t)w * h * 4);
    if (!copy) return false;
    memcpy(copy, rgba, (size_t)w * h * 4);
    MOCAP_LOCK(&s->lock);
    free(p->img); // one handed over meanwhile (another caller): the newest stays
    p->img = copy;
    p->img_w = w;
    p->img_h = h;
    p->img_quality = quality > 0 && quality <= 100 ? quality : 60;
    p->img_t = tl_time_seconds();
    MOCAP_UNLOCK(&s->lock);
    return true;
}

// --- The phone's side ----------------------------------------------------------------------------------------------

int mocap_link_discover(const char* host, int port, MocapLinkPeer* out, int cap, double seconds) {
    if (!net_init()) return 0;
    sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == BADSOCK) return 0;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&one, sizeof one);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)(port > 0 ? port : MOCAP_LINK_PORT));
    if (host && host[0]) inet_pton(AF_INET, host, &a.sin_addr);
    else a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    int n = 0;
    double until = tl_time_seconds() + seconds, next_ask = 0.0;
    while (tl_time_seconds() < until && n < cap) {
        if (tl_time_seconds() >= next_ask) {
            sendto(s, "TLMC?", 5, 0, (struct sockaddr*)&a, sizeof a);
            next_ask = tl_time_seconds() + 0.5;
        }
        bool r = false;
        wait_readable(s, BADSOCK, 50, &r, NULL);
        if (!r) continue;
        char buf[160];
        struct sockaddr_in from;
#ifdef _WIN32
        int fl = sizeof from;
#else
        socklen_t fl = sizeof from;
#endif
        int k = recvfrom(s, buf, sizeof buf - 1, 0, (struct sockaddr*)&from, &fl);
        if (k < 6 || memcmp(buf, "TLMC! ", 6) != 0) continue;
        buf[k] = 0;
        MocapLinkPeer pe;
        memset(&pe, 0, sizeof pe);
        inet_ntop(AF_INET, &from.sin_addr, pe.address, sizeof pe.address);
        char* name = NULL;
        pe.port = (int)strtol(buf + 6, &name, 10);
        if (name && *name == ' ') name++;
        snprintf(pe.name, sizeof pe.name, "%s", name ? name : "");
        bool dup = false;
        for (int i = 0; i < n && !dup; i++) dup = strcmp(out[i].address, pe.address) == 0 && out[i].port == pe.port;
        if (!dup && pe.port > 0) out[n++] = pe;
    }
    closesock(s);
    return n;
}

struct MocapLinkClient {
    char host[128];
    int port;
    char cam_id[512];
    int w, h;
    double fps;
    char work_dir[1024];
    char device[64];
    TlThread* thread;
    volatile int quit;
    MocapLock lock;
    int state;
    char status[160];
    MocapCam* cam;       // the link thread's
    uint8_t* shown;      // the latest preview, for the phone's own screen (under lock)
    int shown_w, shown_h, shown_serial;
    // a virtual camera (mocap_link_vcam_start)
    bool vcam;
    VcamInput vcam_in;   // under lock
    VcamFeedback fb;
    bool fb_has;
    uint8_t* mon;        // the monitor's latest image, decoded (under lock)
    int mon_w, mon_h, mon_serial;
    double mon_t0, mon_rate, mon_kb, mon_decode_ms;
    int mon_n0;
};

static void client_status(MocapLinkClient* c, int state, const char* text) {
    MOCAP_LOCK(&c->lock);
    if (state >= 0) c->state = state;
    if (text) snprintf(c->status, sizeof c->status, "%s", text);
    MOCAP_UNLOCK(&c->lock);
}

static bool send_status(sock_t s, Out* o, int state, int frames, const char* text) {
    out_begin(o, M_STATUS);
    out_u32(o, (uint32_t)state);
    out_u32(o, (uint32_t)frames);
    out_str(o, text);
    return out_send(o, s);
}

static sock_t client_connect(const char* host, int port, double seconds) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char ps[16];
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) return BADSOCK;
    sock_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == BADSOCK) {
        freeaddrinfo(res);
        return BADSOCK;
    }
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
    connect(s, res->ai_addr, (int)res->ai_addrlen);
    freeaddrinfo(res);
    fd_set w, e;
    FD_ZERO(&w);
    FD_SET(s, &w);
    FD_ZERO(&e);
    FD_SET(s, &e);
    struct timeval tv = { (long)seconds, (long)((seconds - (long)seconds) * 1e6) };
    bool ok = select((int)s + 1, NULL, &w, &e, &tv) > 0 && FD_ISSET(s, &w) && !FD_ISSET(s, &e);
    if (ok) {
        int so = 0;
#ifdef _WIN32
        int sl = sizeof so;
#else
        socklen_t sl = sizeof so;
#endif
        getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&so, &sl);
        ok = so == 0;
    }
#ifdef _WIN32
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) & ~O_NONBLOCK);
#endif
    if (!ok) {
        closesock(s);
        return BADSOCK;
    }
    set_nodelay(s);
    return s;
}

static bool send_preview(MocapLinkClient* c, sock_t s, Out* o, uint8_t** rgba, int* serial) {
    int w = 0, h = 0;
    double t = 0.0;
    if (!mocap_cam_preview(c->cam, PREVIEW_W, rgba, &w, &h, serial, &t)) return true;
    MOCAP_LOCK(&c->lock);
    uint8_t* g = realloc(c->shown, (size_t)w * h * 4);
    if (g) {
        memcpy(g, *rgba, (size_t)w * h * 4);
        c->shown = g;
        c->shown_w = w;
        c->shown_h = h;
        c->shown_serial++;
    }
    MOCAP_UNLOCK(&c->lock);
    uint8_t* rgb = malloc((size_t)w * h * 3);
    if (!rgb) return true;
    for (int i = 0; i < w * h; i++) memcpy(rgb + (size_t)i * 3, *rgba + (size_t)i * 4, 3);
    size_t len = 0;
    uint8_t* jpg = jpeg_encode(rgb, w, h, 3, 60, &len);
    free(rgb);
    if (!jpg) return true;
    out_begin(o, M_PREVIEW);
    out_f64(o, t);
    out_put(o, jpg, len);
    free(jpg);
    return out_send(o, s);
}

// The recording to the PC: its frame times, then the file in pieces with its hash
static bool send_recording(MocapLinkClient* c, sock_t s, Out* o, const MocapSource* src, double first) {
    out_begin(o, M_TIMES);
    out_u32(o, (uint32_t)src->width);
    out_u32(o, (uint32_t)src->height);
    out_f64(o, src->fps_nominal);
    out_u32(o, (uint32_t)src->frame_count);
    for (int i = 0; i < src->frame_count; i++) out_f64(o, first + src->frame_time[i]);
    if (!out_send(o, s)) return false;
    FILE* f = tl_fopen(src->path, "rb");
    if (!f) return send_status(s, o, MOCAP_CLIENT_ERROR, src->frame_count, TR("O celular não leu o próprio vídeo."));
    uint64_t size = 0;
    int64_t mt;
    bool is_dir;
    tl_file_stat(src->path, &size, &mt, &is_dir);
    const char* ext = strrchr(src->path, '.');
    out_begin(o, M_FILE_BEGIN);
    out_u64(o, size);
    out_str(o, ext ? ext : ".mp4");
    bool ok = out_send(o, s);
    uint8_t* buf = malloc(FILE_CHUNK);
    uint64_t hash = FNV_START, sent = 0;
    while (ok && buf && !c->quit) {
        size_t k = fread(buf, 1, FILE_CHUNK, f);
        if (!k) break;
        hash = fnv_add(hash, buf, k);
        out_begin(o, M_FILE_DATA);
        out_put(o, buf, k);
        ok = out_send(o, s);
        sent += k;
        char text[96];
        snprintf(text, sizeof text, TR("Enviando o vídeo: %d%%"), size ? (int)(sent * 100 / size) : 100);
        client_status(c, -1, text);
    }
    free(buf);
    fclose(f);
    if (!ok || c->quit) return false;
    out_begin(o, M_FILE_END);
    out_u64(o, hash);
    return out_send(o, s);
}

static int client_main(void* arg) {
    MocapLinkClient* c = arg;
    client_status(c, MOCAP_CLIENT_CONNECTING, TR("Conectando ao PC..."));
    sock_t s = client_connect(c->host, c->port, 5.0);
    if (s == BADSOCK) {
        client_status(c, MOCAP_CLIENT_ERROR, TR("O PC não respondeu (mesma rede Wi-Fi? Tlender esperando celulares?)."));
        return 0;
    }
    Out o = { 0 };
    Rx rx = { 0 };
    char err[256] = "";
    c->cam = mocap_cam_open(c->cam_id, c->w, c->h, c->fps, err, sizeof err);
    int cw = 0, ch = 0;
    double cfps = 0.0;
    if (c->cam) mocap_cam_mode(c->cam, &cw, &ch, &cfps);
    out_begin(&o, M_HELLO);
    out_u32(&o, MOCAP_LINK_VERSION);
    out_str(&o, c->device);
    out_str(&o, c->cam ? mocap_cam_name(c->cam) : "");
    out_u32(&o, (uint32_t)cw);
    out_u32(&o, (uint32_t)ch);
    out_u32(&o, (uint32_t)(c->cam ? mocap_cam_rotation(c->cam) : 0));
    out_f64(&o, cfps);
    bool alive = out_send(&o, s);
    if (!c->cam) {
        send_status(s, &o, MOCAP_CLIENT_ERROR, 0, err);
        client_status(c, MOCAP_CLIENT_ERROR, err);
        alive = false;
    } else {
        client_status(c, MOCAP_CLIENT_CONNECTED, TR("Conectado: o PC vê a câmera"));
    }
    uint8_t* prev = NULL;
    int serial = 0;
    double next_preview = 0.0, next_status = 0.0;
    while (alive && !c->quit) {
        bool readable = false;
        wait_readable(s, BADSOCK, 5, &readable, NULL);
        if (readable) {
            double t1 = tl_time_seconds();
            if (!rx_fill(&rx, s)) break;
            for (;;) {
                In m;
                size_t used = 0;
                int type = rx_next(&rx, &m, &used);
                if (type == 0) break;
                if (type < 0) {
                    alive = false;
                    break;
                }
                if (type == M_PING) {
                    double t0 = in_f64(&m);
                    out_begin(&o, M_PONG);
                    out_f64(&o, t0);
                    out_f64(&o, t1);
                    out_f64(&o, tl_time_seconds());
                    alive = out_send(&o, s);
                } else if (type == M_START && !mocap_cam_recording(c->cam)) {
                    int w = (int)in_u32(&m), h = (int)in_u32(&m);
                    double fps = in_f64(&m);
                    int nw, nh;
                    double nf;
                    mocap_cam_mode(c->cam, &nw, &nh, &nf);
                    if ((w > 0 && h > 0 && (w != nw || h != nh)) || (fps > 0.0 && fabs(fps - nf) > 0.5)) {
                        mocap_cam_close(c->cam); // another mode: the camera again
                        c->cam = mocap_cam_open(c->cam_id, w, h, fps, err, sizeof err);
                        if (!c->cam) {
                            send_status(s, &o, MOCAP_CLIENT_ERROR, 0, err);
                            client_status(c, MOCAP_CLIENT_ERROR, err);
                            alive = false;
                            break;
                        }
                    }
                    char path[1100];
                    snprintf(path, sizeof path, "%s%stlmocap_%lld", c->work_dir, c->work_dir[0] ? "/" : "",
                             (long long)tl_unix_time());
                    if (mocap_cam_record_start(c->cam, path, err, sizeof err)) {
                        client_status(c, MOCAP_CLIENT_RECORDING, TR("Gravando"));
                        alive = send_status(s, &o, MOCAP_CLIENT_RECORDING, 0, TR("Gravando"));
                    } else {
                        client_status(c, MOCAP_CLIENT_ERROR, err);
                        alive = send_status(s, &o, MOCAP_CLIENT_ERROR, 0, err);
                    }
                } else if (type == M_STOP && mocap_cam_recording(c->cam)) {
                    MocapSource src;
                    mocap_source_init(&src);
                    double first = 0.0;
                    client_status(c, MOCAP_CLIENT_SENDING, TR("Enviando o vídeo ao PC..."));
                    if (mocap_cam_record_stop(c->cam, &src, &first, err, sizeof err)) {
                        alive = send_status(s, &o, MOCAP_CLIENT_SENDING, src.frame_count, TR("Enviando o vídeo ao PC...")) &&
                                send_recording(c, s, &o, &src, first);
                        client_status(c, MOCAP_CLIENT_CONNECTED, alive ? TR("Vídeo enviado ao PC") : TR("O envio parou."));
                    } else {
                        client_status(c, MOCAP_CLIENT_CONNECTED, err);
                        alive = send_status(s, &o, MOCAP_CLIENT_ERROR, 0, err);
                    }
                    mocap_source_free(&src);
                } else if (type == M_BYE) {
                    alive = false;
                }
                rx_pop(&rx, used);
                if (!alive) break;
            }
        }
        double now = tl_time_seconds();
        if (alive && c->cam && now >= next_preview) {
            next_preview = now + PREVIEW_EVERY;
            alive = send_preview(c, s, &o, &prev, &serial);
        }
        if (alive && c->cam && mocap_cam_recording(c->cam) && now >= next_status) {
            next_status = now + 0.5;
            alive = send_status(s, &o, MOCAP_CLIENT_RECORDING, mocap_cam_frames_recorded(c->cam), TR("Gravando"));
        }
    }
    free(prev);
    if (c->cam) {
        mocap_cam_close(c->cam); // a recording cut by a lost connection stays in work_dir
        c->cam = NULL;
    }
    closesock(s);
    free(o.p);
    free(rx.p);
    MOCAP_LOCK(&c->lock);
    if (c->state != MOCAP_CLIENT_ERROR) {
        c->state = MOCAP_CLIENT_CLOSED;
        snprintf(c->status, sizeof c->status, "%s", c->quit ? TR("Desconectado") : TR("O PC fechou a conexão."));
    }
    MOCAP_UNLOCK(&c->lock);
    return 0;
}

// The phone as a virtual camera: no camera, the input sent as it changes (at most ~120 a second), the PC's answers kept
static int vcam_client_main(void* arg) {
    MocapLinkClient* c = arg;
    client_status(c, MOCAP_CLIENT_CONNECTING, TR("Conectando ao PC..."));
    sock_t s = client_connect(c->host, c->port, 5.0);
    if (s == BADSOCK) {
        client_status(c, MOCAP_CLIENT_ERROR,
                      TR("O PC não respondeu (mesma rede Wi-Fi? Tlender com a câmera virtual esperando o celular?)."));
        return 0;
    }
    Out o = { 0 };
    Rx rx = { 0 };
    out_begin(&o, M_HELLO);
    out_u32(&o, MOCAP_LINK_VERSION);
    out_str(&o, c->device);
    out_str(&o, "");
    out_u32(&o, 0);
    out_u32(&o, 0);
    out_u32(&o, 0);
    out_f64(&o, 0.0);
    out_u32(&o, HELLO_VCAM);
    bool alive = out_send(&o, s);
    client_status(c, MOCAP_CLIENT_CONNECTED, TR("Conectado: o celular move a câmera do PC"));
    uint32_t sent_seq = 0;
    bool sent_any = false;
    double next_send = 0.0, keep_alive = 0.0;
    while (alive && !c->quit) {
        bool readable = false;
        wait_readable(s, BADSOCK, 4, &readable, NULL);
        if (readable) {
            double t1 = tl_time_seconds();
            if (!rx_fill(&rx, s)) break;
            for (;;) {
                In m;
                size_t used = 0;
                int type = rx_next(&rx, &m, &used);
                if (type == 0) break;
                if (type < 0) {
                    alive = false;
                    break;
                }
                if (type == M_PING) {
                    double t0 = in_f64(&m);
                    out_begin(&o, M_PONG);
                    out_f64(&o, t0);
                    out_f64(&o, t1);
                    out_f64(&o, tl_time_seconds());
                    alive = out_send(&o, s);
                } else if (type == M_VCAM_FB) {
                    VcamFeedback fb;
                    memset(&fb, 0, sizeof fb);
                    in_str(&m, fb.camera, sizeof fb.camera);
                    fb.lens_mm = in_f32(&m);
                    fb.camera_serial = in_u32(&m);
                    uint32_t fl = in_u32(&m);
                    fb.frame = in_i32(&m);
                    fb.controlling = (fl & 1u) != 0;
                    fb.recording = (fl & 2u) != 0;
                    fb.playing = (fl & 4u) != 0;
                    fb.dof = (fl & 8u) != 0;
                    if (!m.bad && m.at + 12 <= m.n) {
                        fb.sensor_mm = in_f32(&m);
                        fb.focus_m = in_f32(&m);
                        fb.fstop = in_f32(&m);
                    }
                    if (!m.bad) {
                        MOCAP_LOCK(&c->lock);
                        c->fb = fb;
                        c->fb_has = true;
                        MOCAP_UNLOCK(&c->lock);
                    }
                } else if (type == M_VCAM_IMG) { // decoded here: the phone's UI only uploads it
                    in_f64(&m);
                    int w = 0, h = 0;
                    char err[64];
                    double d0 = tl_time_seconds();
                    uint8_t* rgba = m.bad ? NULL : jpeg_decode_rgba(m.p + m.at, m.n - m.at, &w, &h, err, sizeof err);
                    double d1 = tl_time_seconds();
                    if (rgba) {
                        MOCAP_LOCK(&c->lock);
                        free(c->mon);
                        c->mon = rgba;
                        c->mon_w = w;
                        c->mon_h = h;
                        c->mon_serial++;
                        c->mon_kb = (double)(m.n - m.at) / 1024.0;
                        c->mon_decode_ms = (d1 - d0) * 1000.0;
                        if (c->mon_t0 == 0.0 || d1 - c->mon_t0 > 1.0) {
                            if (c->mon_t0 != 0.0) c->mon_rate = (c->mon_serial - c->mon_n0) / (d1 - c->mon_t0);
                            c->mon_t0 = d1;
                            c->mon_n0 = c->mon_serial;
                        }
                        MOCAP_UNLOCK(&c->lock);
                    }
                } else if (type == M_BYE) {
                    alive = false;
                }
                rx_pop(&rx, used);
                if (!alive) break;
            }
        }
        double now = tl_time_seconds();
        VcamInput in;
        MOCAP_LOCK(&c->lock);
        in = c->vcam_in;
        MOCAP_UNLOCK(&c->lock);
        // a new input at most every 1/120 s, the last one again twice a second (the PC knows the phone is there)
        bool fresh = !sent_any || in.seq != sent_seq;
        if (alive && ((fresh && now >= next_send) || now >= keep_alive)) {
            out_begin(&o, M_VCAM);
            out_u32(&o, in.seq);
            out_f64(&o, in.time);
            for (int k = 0; k < 4; k++) out_f32(&o, in.q[k]);
            out_u32(&o, in.q_valid ? 1u : 0u);
            out_f32(&o, in.move[0]);
            out_f32(&o, in.move[1]);
            out_f32(&o, in.lift);
            out_f32(&o, in.turn);
            out_f32(&o, in.lens_mm);
            out_u32(&o, in.recenter);
            out_u32(&o, in.record);
            out_f32(&o, in.tilt);
            out_f32(&o, in.speed);
            out_f32(&o, in.focus_m);
            out_f32(&o, in.fstop);
            for (int k = 0; k < VCB_COUNT; k++) out_u32(&o, in.buttons[k]);
            out_u32(&o, (uint32_t)in.q_source);
            out_u32(&o, in.pos_valid ? 1u : 0u);
            for (int k = 0; k < 3; k++) out_f32(&o, in.pos[k]);
            alive = out_send(&o, s);
            sent_seq = in.seq;
            sent_any = true;
            next_send = now + 1.0 / 120.0;
            keep_alive = now + 0.5;
        }
    }
    closesock(s);
    free(o.p);
    free(rx.p);
    MOCAP_LOCK(&c->lock);
    if (c->state != MOCAP_CLIENT_ERROR) {
        c->state = MOCAP_CLIENT_CLOSED;
        snprintf(c->status, sizeof c->status, "%s", c->quit ? TR("Desconectado") : TR("O PC fechou a conexão."));
    }
    MOCAP_UNLOCK(&c->lock);
    return 0;
}

MocapLinkClient* mocap_link_vcam_start(const char* host, int port, const char* device_name, char* err, size_t err_cap) {
    if (!net_init()) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("A rede não está disponível."));
        return NULL;
    }
    MocapLinkClient* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    snprintf(c->host, sizeof c->host, "%s", host);
    c->port = port > 0 ? port : MOCAP_LINK_VCAM_PORT;
    snprintf(c->device, sizeof c->device, "%s", device_name && device_name[0] ? device_name : "Tlender Mobile");
    c->vcam = true;
    quat_identity(c->vcam_in.q);
    jpeg_tables_init();
    MOCAP_LOCK_INIT(&c->lock);
    c->thread = tl_thread_start(vcam_client_main, c);
    if (!c->thread) {
        MOCAP_LOCK_FREE(&c->lock);
        free(c);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Não foi possível iniciar a conexão."));
        return NULL;
    }
    return c;
}

void mocap_link_client_vcam_input(MocapLinkClient* c, const VcamInput* in) {
    if (!c) return;
    MOCAP_LOCK(&c->lock);
    c->vcam_in = *in;
    MOCAP_UNLOCK(&c->lock);
}

bool mocap_link_client_vcam_image(MocapLinkClient* c, uint8_t** rgba, int* w, int* h, int* serial) {
    if (!c) return false;
    bool got = false;
    MOCAP_LOCK(&c->lock);
    if (c->mon && c->mon_serial != *serial) {
        uint8_t* g = realloc(*rgba, (size_t)c->mon_w * c->mon_h * 4);
        if (g) {
            memcpy(g, c->mon, (size_t)c->mon_w * c->mon_h * 4);
            *rgba = g;
            *w = c->mon_w;
            *h = c->mon_h;
            *serial = c->mon_serial;
            got = true;
        }
    }
    MOCAP_UNLOCK(&c->lock);
    return got;
}

void mocap_link_client_vcam_image_stats(MocapLinkClient* c, int* count, double* rate, double* kb, double* decode_ms) {
    if (!c) return;
    MOCAP_LOCK(&c->lock);
    if (count) *count = c->mon_serial;
    if (rate) *rate = c->mon_rate;
    if (kb) *kb = c->mon_kb;
    if (decode_ms) *decode_ms = c->mon_decode_ms;
    MOCAP_UNLOCK(&c->lock);
}

bool mocap_link_client_vcam_feedback(MocapLinkClient* c, VcamFeedback* out) {
    if (!c) return false;
    MOCAP_LOCK(&c->lock);
    bool has = c->fb_has;
    if (has) *out = c->fb;
    MOCAP_UNLOCK(&c->lock);
    return has;
}

MocapLinkClient* mocap_link_client_start(const char* host, int port, const char* cam_id, int width, int height,
                                         double fps, const char* work_dir, const char* device_name, char* err,
                                         size_t err_cap) {
    if (!net_init()) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("A rede não está disponível."));
        return NULL;
    }
    MocapLinkClient* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    snprintf(c->host, sizeof c->host, "%s", host);
    c->port = port > 0 ? port : MOCAP_LINK_PORT;
    snprintf(c->cam_id, sizeof c->cam_id, "%s", cam_id);
    c->w = width;
    c->h = height;
    c->fps = fps;
    snprintf(c->work_dir, sizeof c->work_dir, "%s", work_dir ? work_dir : "");
    if (c->work_dir[0]) tl_make_dirs(c->work_dir);
    snprintf(c->device, sizeof c->device, "%s", device_name && device_name[0] ? device_name : "Tlender Mobile");
    MOCAP_LOCK_INIT(&c->lock);
    c->thread = tl_thread_start(client_main, c);
    if (!c->thread) {
        MOCAP_LOCK_FREE(&c->lock);
        free(c);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Não foi possível iniciar a conexão."));
        return NULL;
    }
    return c;
}

void mocap_link_client_stop(MocapLinkClient* c) {
    if (!c) return;
    c->quit = 1;
    tl_thread_join(c->thread);
    MOCAP_LOCK_FREE(&c->lock);
    free(c->shown);
    free(c->mon);
    free(c);
}

int mocap_link_client_state(MocapLinkClient* c, char* status, size_t cap) {
    MOCAP_LOCK(&c->lock);
    int st = c->state;
    if (status && cap) snprintf(status, cap, "%s", c->status);
    MOCAP_UNLOCK(&c->lock);
    return st;
}

bool mocap_link_client_preview(MocapLinkClient* c, int max_w, uint8_t** rgba, int* w, int* h, int* serial) {
    (void)max_w; // the preview is already small (PREVIEW_W)
    bool got = false;
    MOCAP_LOCK(&c->lock);
    if (c->shown && c->shown_serial != *serial) {
        uint8_t* g = realloc(*rgba, (size_t)c->shown_w * c->shown_h * 4);
        if (g) {
            memcpy(g, c->shown, (size_t)c->shown_w * c->shown_h * 4);
            *rgba = g;
            *w = c->shown_w;
            *h = c->shown_h;
            *serial = c->shown_serial;
            got = true;
        }
    }
    MOCAP_UNLOCK(&c->lock);
    return got;
}

// --- (B4) An ARCore take to the PC ----------------------------------------------------------------------------------

bool mocap_link_send_take(const char* host, int port, const char* pack_file, const char* device_name,
                          volatile int* progress, volatile int* cancel, char* msg, size_t msg_cap) {
    if (msg && msg_cap) msg[0] = 0;
    if (progress) *progress = 0;
    if (!net_init()) {
        if (msg) snprintf(msg, msg_cap, "%s", TR("A rede não está disponível."));
        return false;
    }
    FILE* f = tl_fopen(pack_file, "rb");
    if (!f) {
        if (msg) snprintf(msg, msg_cap, TR("Não foi possível ler %s"), pack_file);
        return false;
    }
    uint64_t size = 0;
    int64_t mt;
    bool is_dir;
    tl_file_stat(pack_file, &size, &mt, &is_dir);
    sock_t s = client_connect(host, port > 0 ? port : MOCAP_LINK_TAKE_PORT, 5.0);
    if (s == BADSOCK) {
        fclose(f);
        if (msg) snprintf(msg, msg_cap, "%s", TR("O PC não respondeu (mesma rede Wi-Fi? o PC esperando tomadas?)."));
        return false;
    }
    Out o = { 0 };
    out_begin(&o, M_HELLO);
    out_u32(&o, MOCAP_LINK_VERSION);
    out_str(&o, device_name && device_name[0] ? device_name : "Tlender Mobile");
    out_str(&o, "ARCore");
    out_u32(&o, 0), out_u32(&o, 0), out_u32(&o, 0);
    out_f64(&o, 0.0);
    out_u32(&o, HELLO_TAKE);
    bool ok = out_send(&o, s);
    out_begin(&o, M_FILE_BEGIN);
    out_u64(&o, size);
    out_str(&o, ARTAKE_PACK_EXT);
    ok = ok && out_send(&o, s);
    uint8_t* buf = malloc(FILE_CHUNK);
    uint64_t hash = FNV_START, sent = 0;
    Rx rx = { 0 };
    bool refused = false;
    while (ok && buf && !(cancel && *cancel)) {
        size_t k = fread(buf, 1, FILE_CHUNK, f);
        if (!k) break;
        hash = fnv_add(hash, buf, k);
        out_begin(&o, M_FILE_DATA);
        out_put(&o, buf, k);
        ok = out_send(&o, s);
        sent += k;
        if (progress) *progress = size ? (int)(sent * 100 / size) : 100;
        // the PC's pings pile up unread otherwise
        bool rd = false;
        wait_readable(s, BADSOCK, 0, &rd, NULL);
        if (rd && rx_fill(&rx, s)) {
            for (;;) {
                In m;
                size_t used = 0;
                int type = rx_next(&rx, &m, &used);
                if (type <= 0) break;
                if (type == M_TAKE_OK && in_u32(&m) == 0) { // (B4) the PC refused it midway (too big...): stop, say why
                    char text[512];
                    in_str(&m, text, sizeof text);
                    ok = false;
                    refused = true;
                    if (msg) snprintf(msg, msg_cap, TR("O PC recusou a tomada: %s"), text);
                }
                rx_pop(&rx, used);
            }
        }
    }
    free(buf);
    fclose(f);
    bool cancelled = cancel && *cancel;
    if (ok && !cancelled) {
        out_begin(&o, M_FILE_END);
        out_u64(&o, hash);
        ok = out_send(&o, s);
    }
    // the PC unpacks it and says so (TAKE_OK); the pings meanwhile are skipped
    bool confirmed = false;
    double until = tl_time_seconds() + 60.0;
    while (ok && !cancelled && !confirmed && tl_time_seconds() < until && !(cancel && *cancel)) {
        bool rd = false;
        wait_readable(s, BADSOCK, 100, &rd, NULL);
        if (!rd) continue;
        if (!rx_fill(&rx, s)) {
            ok = false;
            break;
        }
        for (;;) {
            In m;
            size_t used = 0;
            int type = rx_next(&rx, &m, &used);
            if (type <= 0) break;
            if (type == M_TAKE_OK) {
                uint32_t good = in_u32(&m);
                char text[512];
                in_str(&m, text, sizeof text);
                confirmed = true;
                ok = good != 0;
                if (msg) snprintf(msg, msg_cap, good ? TR("O PC recebeu a tomada: %s") : TR("O PC recusou a tomada: %s"), text);
            }
            rx_pop(&rx, used);
        }
    }
    if (!confirmed && !refused && msg && !msg[0])
        snprintf(msg, msg_cap, "%s", cancelled ? TR("Envio cancelado.") : TR("O PC não confirmou o recebimento da tomada."));
    out_begin(&o, M_BYE);
    out_send(&o, s);
    closesock(s);
    free(o.p);
    free(rx.p);
    return ok && confirmed;
}

bool mocap_link_test_send_take_raw(const char* host, int port, const char* ext, uint64_t declared, const void* data,
                                   size_t n, char* msg, size_t msg_cap) {
    if (msg && msg_cap) msg[0] = 0;
    if (!net_init()) return false;
    sock_t s = client_connect(host, port, 5.0);
    if (s == BADSOCK) return false;
    Out o = { 0 };
    out_begin(&o, M_HELLO);
    out_u32(&o, MOCAP_LINK_VERSION);
    out_str(&o, "teste");
    out_str(&o, "ARCore");
    out_u32(&o, 0), out_u32(&o, 0), out_u32(&o, 0);
    out_f64(&o, 0.0);
    out_u32(&o, HELLO_TAKE);
    bool ok = out_send(&o, s);
    out_begin(&o, M_FILE_BEGIN);
    out_u64(&o, declared);
    out_str(&o, ext ? ext : ARTAKE_PACK_EXT);
    ok = ok && out_send(&o, s);
    uint64_t hash = FNV_START;
    for (size_t at = 0; ok && at < n; at += FILE_CHUNK) {
        size_t k = n - at < FILE_CHUNK ? n - at : FILE_CHUNK;
        hash = fnv_add(hash, (const uint8_t*)data + at, k);
        out_begin(&o, M_FILE_DATA);
        out_put(&o, (const uint8_t*)data + at, k);
        ok = out_send(&o, s);
    }
    if (ok) {
        out_begin(&o, M_FILE_END);
        out_u64(&o, hash);
        out_send(&o, s); // the PC may have refused and left already: its answer is read below
    }
    Rx rx = { 0 };
    bool confirmed = false, good = false;
    double until = tl_time_seconds() + 10.0;
    while (!confirmed && tl_time_seconds() < until) {
        bool rd = false;
        wait_readable(s, BADSOCK, 100, &rd, NULL);
        if (!rd) continue;
        if (!rx_fill(&rx, s)) break;
        for (;;) {
            In m;
            size_t used = 0;
            int type = rx_next(&rx, &m, &used);
            if (type <= 0) break;
            if (type == M_TAKE_OK) {
                good = in_u32(&m) != 0;
                char text[512];
                in_str(&m, text, sizeof text);
                if (msg) snprintf(msg, msg_cap, "%s", text);
                confirmed = true;
            }
            rx_pop(&rx, used);
        }
    }
    closesock(s);
    free(o.p);
    free(rx.p);
    return confirmed && good;
}
