// Live capture: the VMC protocol read, the receiver and the take recorder (livecap.h; plan item I15).
#include "livecap.h"

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "face_rig.h"
#include "platform.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET lc_sock;
#define LC_BAD INVALID_SOCKET
#define lc_closesock closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int lc_sock;
#define LC_BAD (-1)
#define lc_closesock close
#endif

// ---------------------------------------------------------------------------------------------------------------------------
// The bones
// ---------------------------------------------------------------------------------------------------------------------------
static const char* const k_bone[LCB_COUNT] = {
    "Hips", "LeftUpperLeg", "RightUpperLeg", "LeftLowerLeg", "RightLowerLeg", "LeftFoot", "RightFoot", "Spine", "Chest", "Neck",
    "Head", "LeftShoulder", "RightShoulder", "LeftUpperArm", "RightUpperArm", "LeftLowerArm", "RightLowerArm", "LeftHand",
    "RightHand", "LeftToes", "RightToes", "LeftEye", "RightEye", "Jaw",
    "LeftThumbProximal", "LeftThumbIntermediate", "LeftThumbDistal", "LeftIndexProximal", "LeftIndexIntermediate",
    "LeftIndexDistal", "LeftMiddleProximal", "LeftMiddleIntermediate", "LeftMiddleDistal", "LeftRingProximal",
    "LeftRingIntermediate", "LeftRingDistal", "LeftLittleProximal", "LeftLittleIntermediate", "LeftLittleDistal",
    "RightThumbProximal", "RightThumbIntermediate", "RightThumbDistal", "RightIndexProximal", "RightIndexIntermediate",
    "RightIndexDistal", "RightMiddleProximal", "RightMiddleIntermediate", "RightMiddleDistal", "RightRingProximal",
    "RightRingIntermediate", "RightRingDistal", "RightLittleProximal", "RightLittleIntermediate", "RightLittleDistal",
    "UpperChest",
};

const char* livecap_bone_name(int bone) { return bone >= 0 && bone < LCB_COUNT ? k_bone[bone] : ""; }

int livecap_bone_find(const char* name) {
    if (!name) return -1;
    for (int i = 0; i < LCB_COUNT; i++)
        if (strcmp(name, k_bone[i]) == 0) return i;
    return -1;
}

int livecap_bone_parent(int b) {
    switch (b) {
    case LCB_HIPS: return -1;
    case LCB_LEFT_UPPER_LEG: case LCB_RIGHT_UPPER_LEG: case LCB_SPINE: return LCB_HIPS;
    case LCB_LEFT_LOWER_LEG: return LCB_LEFT_UPPER_LEG;
    case LCB_RIGHT_LOWER_LEG: return LCB_RIGHT_UPPER_LEG;
    case LCB_LEFT_FOOT: return LCB_LEFT_LOWER_LEG;
    case LCB_RIGHT_FOOT: return LCB_RIGHT_LOWER_LEG;
    case LCB_LEFT_TOES: return LCB_LEFT_FOOT;
    case LCB_RIGHT_TOES: return LCB_RIGHT_FOOT;
    case LCB_CHEST: return LCB_SPINE;
    case LCB_UPPER_CHEST: return LCB_CHEST;
    // the neck and the shoulders hang from the upper chest when the avatar has one (livecap_parent_present)
    case LCB_NECK: case LCB_LEFT_SHOULDER: case LCB_RIGHT_SHOULDER: return LCB_UPPER_CHEST;
    case LCB_HEAD: return LCB_NECK;
    case LCB_LEFT_EYE: case LCB_RIGHT_EYE: case LCB_JAW: return LCB_HEAD;
    case LCB_LEFT_UPPER_ARM: return LCB_LEFT_SHOULDER;
    case LCB_RIGHT_UPPER_ARM: return LCB_RIGHT_SHOULDER;
    case LCB_LEFT_LOWER_ARM: return LCB_LEFT_UPPER_ARM;
    case LCB_RIGHT_LOWER_ARM: return LCB_RIGHT_UPPER_ARM;
    case LCB_LEFT_HAND: return LCB_LEFT_LOWER_ARM;
    case LCB_RIGHT_HAND: return LCB_RIGHT_LOWER_ARM;
    default: break;
    }
    if (b >= LCB_LEFT_THUMB_PROXIMAL && b <= LCB_RIGHT_LITTLE_DISTAL) {
        int k = (b - LCB_LEFT_THUMB_PROXIMAL) % 3;
        if (k) return b - 1;
        return b < LCB_RIGHT_THUMB_PROXIMAL ? LCB_LEFT_HAND : LCB_RIGHT_HAND;
    }
    return -1;
}

void livecap_bone_vrm_name(int bone, char* out, size_t cap) {
    if (!out || !cap) return;
    snprintf(out, cap, "%s", livecap_bone_name(bone));
    if (out[0] >= 'A' && out[0] <= 'Z') out[0] = (char)(out[0] - 'A' + 'a');
}

void livecap_frame_clear(LiveFrame* f) {
    memset(f, 0, sizeof *f);
    for (int b = 0; b < LCB_COUNT; b++) quat_identity(f->bone_rot[b]);
    quat_identity(f->root_rot);
}

vec3 livecap_point_from_unity(float x, float y, float z) { return v3(-x, -z, y); }

void livecap_rot_from_unity(float x, float y, float z, float w, float out[4]) {
    out[0] = w, out[1] = x, out[2] = z, out[3] = -y;
    quat_normalize(out);
}

// ---------------------------------------------------------------------------------------------------------------------------
// OSC
// ---------------------------------------------------------------------------------------------------------------------------
typedef struct OscIn {
    const unsigned char* p;
    int len, at;
} OscIn;

static int pad4(int n) { return (n + 3) & ~3; }

static const char* osc_string(OscIn* r) {
    int start = r->at;
    while (r->at < r->len && r->p[r->at]) r->at++;
    if (r->at >= r->len) return NULL;
    r->at = start + pad4(r->at - start + 1);
    if (r->at > r->len) return NULL;
    return (const char*)r->p + start;
}

static bool osc_u32(OscIn* r, uint32_t* v) {
    if (r->at + 4 > r->len) return false;
    const unsigned char* q = r->p + r->at;
    *v = (uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 8 | (uint32_t)q[3];
    r->at += 4;
    return true;
}

static bool osc_float(OscIn* r, float* v) {
    uint32_t u;
    if (!osc_u32(r, &u)) return false;
    memcpy(v, &u, 4);
    return isfinite(*v);
}

// The arguments of one message: up to 16, strings and numbers (i and f; d read as a number too).
typedef struct OscArgs {
    int n;
    char type[16];
    const char* s[16];
    float f[16];
} OscArgs;

static bool osc_args(OscIn* r, OscArgs* a) {
    const char* tags = osc_string(r);
    a->n = 0;
    if (!tags || tags[0] != ',') return false;
    for (const char* t = tags + 1; *t && a->n < 16; t++) {
        int i = a->n;
        a->type[i] = *t;
        a->s[i] = NULL, a->f[i] = 0.0f;
        uint32_t u;
        switch (*t) {
        case 's': if (!(a->s[i] = osc_string(r))) return false; break;
        case 'f': if (!osc_float(r, &a->f[i])) return false; break;
        case 'i': if (!osc_u32(r, &u)) return false; a->f[i] = (float)(int32_t)u; break;
        case 'd': {
            uint32_t hi, lo;
            if (!osc_u32(r, &hi) || !osc_u32(r, &lo)) return false;
            uint64_t x = (uint64_t)hi << 32 | lo;
            double d;
            memcpy(&d, &x, 8);
            a->f[i] = (float)d;
            break;
        }
        case 'T': case 'F': case 'N': case 'I': break; // no data
        default: return false;                         // a type whose size is not known: the rest cannot be read
        }
        a->n++;
    }
    return true;
}

static bool args_are(const OscArgs* a, const char* types) {
    int n = (int)strlen(types);
    if (a->n < n) return false;
    for (int i = 0; i < n; i++) {
        char want = types[i], got = a->type[i];
        if (want == 'f' ? !(got == 'f' || got == 'i' || got == 'd') : got != want) return false;
    }
    return true;
}

static int osc_message_in(OscIn* r, LiveFrame* f) {
    const char* addr = osc_string(r);
    OscArgs a;
    if (!addr || !osc_args(r, &a)) return -1;
    if (strcmp(addr, "/VMC/Ext/Blend/Val") == 0 && args_are(&a, "sf")) {
        int k = face_arkit_find(a.s[0]);
        if (k < 0) {
            // some senders use the ARKit names with a capital first letter ("JawOpen")
            char low[64];
            snprintf(low, sizeof low, "%s", a.s[0]);
            if (low[0] >= 'A' && low[0] <= 'Z') low[0] = (char)(low[0] - 'A' + 'a');
            k = face_arkit_find(low);
        }
        if (k < 0 || k >= LC_ARKIT_COUNT) return 0;
        float v = a.f[1];
        f->blend[k] = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
        f->has_blend[k] = true;
        f->messages++;
        return 1;
    }
    if (strcmp(addr, "/VMC/Ext/Blend/Apply") == 0) {
        f->blend_applies++;
        f->messages++;
        return 1;
    }
    if (strcmp(addr, "/VMC/Ext/Bone/Pos") == 0 && args_are(&a, "sfffffff")) {
        int b = livecap_bone_find(a.s[0]);
        if (b < 0) return 0;
        f->bone_pos[b] = livecap_point_from_unity(a.f[1], a.f[2], a.f[3]);
        livecap_rot_from_unity(a.f[4], a.f[5], a.f[6], a.f[7], f->bone_rot[b]);
        f->has_bone[b] = true;
        f->messages++;
        return 1;
    }
    if (strcmp(addr, "/VMC/Ext/Root/Pos") == 0 && args_are(&a, "sfffffff")) {
        f->root_pos = livecap_point_from_unity(a.f[1], a.f[2], a.f[3]);
        livecap_rot_from_unity(a.f[4], a.f[5], a.f[6], a.f[7], f->root_rot);
        f->has_root = true;
        f->messages++;
        return 1;
    }
    if (strcmp(addr, "/VMC/Ext/T") == 0 && args_are(&a, "f")) {
        f->sender_time = a.f[0];
        f->has_time = true;
        f->messages++;
        return 1;
    }
    return 0; // a message of the protocol this does not use (/VMC/Ext/OK, cameras, trackers...)
}

static int osc_packet(const unsigned char* data, int len, LiveFrame* f, int depth) {
    if (!data || len < 4 || len % 4 || depth > 8) return -1;
    if (len >= 16 && memcmp(data, "#bundle", 8) == 0) {
        OscIn r = { data, len, 16 }; // "#bundle\0" + the 8-byte time tag
        int total = 0;
        while (r.at < len) {
            uint32_t n;
            if (!osc_u32(&r, &n) || n > (uint32_t)(len - r.at)) return -1;
            int got = osc_packet(data + r.at, (int)n, f, depth + 1);
            if (got < 0) return -1;
            total += got;
            r.at += (int)n;
        }
        return total;
    }
    if (data[0] != '/') return -1;
    OscIn r = { data, len, 0 };
    return osc_message_in(&r, f);
}

int livecap_parse_osc(const unsigned char* data, int len, LiveFrame* f) { return osc_packet(data, len, f, 0); }

// --- Writing ---------------------------------------------------------------------------------------------------------------
static void w_bytes(OscWriter* w, const void* p, int n) {
    if (w->overflow || w->len + n > w->cap) {
        w->overflow = true;
        return;
    }
    memcpy(w->buf + w->len, p, (size_t)n);
    w->len += n;
}

static void w_u32(OscWriter* w, uint32_t v) {
    unsigned char q[4] = { (unsigned char)(v >> 24), (unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v };
    w_bytes(w, q, 4);
}

static void w_string(OscWriter* w, const char* s) {
    int n = (int)strlen(s) + 1;
    static const unsigned char zero[4] = { 0 };
    w_bytes(w, s, n);
    w_bytes(w, zero, pad4(n) - n);
}

void osc_begin_bundle(OscWriter* w) {
    w->len = 0, w->overflow = false;
    w_bytes(w, "#bundle", 8);
    w_u32(w, 0), w_u32(w, 1); // the time tag "immediately"
}

void osc_message(OscWriter* w, const char* address, const char* types, ...) {
    // the message is written after a size slot; in a bundle the slot holds its size, alone the slot is not written
    bool bundle = w->len >= 16 && memcmp(w->buf, "#bundle", 8) == 0;
    int slot = w->len;
    if (bundle) w_u32(w, 0);
    int start = w->len;
    w_string(w, address);
    char tags[40];
    snprintf(tags, sizeof tags, ",%s", types);
    w_string(w, tags);
    va_list ap;
    va_start(ap, types);
    for (const char* t = types; *t; t++) {
        if (*t == 's') w_string(w, va_arg(ap, const char*));
        else if (*t == 'f') {
            float v = (float)va_arg(ap, double);
            uint32_t u;
            memcpy(&u, &v, 4);
            w_u32(w, u);
        } else if (*t == 'i') w_u32(w, (uint32_t)va_arg(ap, int));
    }
    va_end(ap);
    if (bundle && !w->overflow) {
        uint32_t n = (uint32_t)(w->len - start);
        unsigned char* q = w->buf + slot;
        q[0] = (unsigned char)(n >> 24), q[1] = (unsigned char)(n >> 16), q[2] = (unsigned char)(n >> 8), q[3] = (unsigned char)n;
    }
}

// ---------------------------------------------------------------------------------------------------------------------------
// The receiver
// ---------------------------------------------------------------------------------------------------------------------------
struct LiveReceiver {
    lc_sock s;
    int port;
    unsigned char buf[65536];
};

static bool net_up(void) {
#ifdef _WIN32
    static bool up;
    if (!up) {
        WSADATA d;
        up = WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }
    return up;
#else
    return true;
#endif
}

LiveReceiver* livecap_open(int port, char* err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    if (port <= 0 || port > 65535 || !net_up()) {
        if (err) snprintf(err, err_cap, "porta %d", port);
        return NULL;
    }
    LiveReceiver* r = malloc(sizeof *r);
    if (!r) return NULL;
    r->port = port;
    r->s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (r->s == LC_BAD) {
        free(r);
        if (err) snprintf(err, err_cap, "socket");
        return NULL;
    }
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_ANY); // the phone or the tracker on another machine of the network, or this one
    if (bind(r->s, (struct sockaddr*)&a, sizeof a) != 0) {
        lc_closesock(r->s);
        free(r);
        if (err) snprintf(err, err_cap, "porta %d em uso", port);
        return NULL;
    }
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(r->s, FIONBIO, &nb);
#else
    fcntl(r->s, F_SETFL, fcntl(r->s, F_GETFL, 0) | O_NONBLOCK);
#endif
    return r;
}

void livecap_close(LiveReceiver* r) {
    if (!r) return;
    lc_closesock(r->s);
    free(r);
}

int livecap_port(const LiveReceiver* r) { return r ? r->port : 0; }

int livecap_poll(LiveReceiver* r, LiveFrame* f, double* last_arrival) {
    if (!r) return 0;
    int n = 0;
    for (int guard = 0; guard < 4096; guard++) {
        int got = (int)recv(r->s, (char*)r->buf, (int)sizeof r->buf, 0);
        if (got <= 0) break;
        n++;
        if (last_arrival) *last_arrival = tl_time_seconds();
        livecap_parse_osc(r->buf, got, f);
    }
    return n;
}

bool livecap_send_local(int port, const void* data, int len) {
    if (!net_up()) return false;
    lc_sock s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == LC_BAD) return false;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool ok = sendto(s, (const char*)data, len, 0, (struct sockaddr*)&a, sizeof a) == len;
    lc_closesock(s);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------------
// The recorder
// ---------------------------------------------------------------------------------------------------------------------------
void livetake_free(LiveTake* k) {
    free(k->s);
    memset(k, 0, sizeof *k);
}

bool livetake_add(LiveTake* k, double t, const LiveFrame* f) {
    if (k->count == k->cap) {
        int cap = k->cap ? k->cap * 2 : 256;
        LiveSample* g = realloc(k->s, sizeof *g * (size_t)cap);
        if (!g) return false;
        k->s = g, k->cap = cap;
    }
    if (!k->count) k->t0 = t;
    k->s[k->count].t = t - k->t0;
    k->s[k->count].f = *f;
    k->count++;
    return true;
}

double livetake_seconds(const LiveTake* k) { return k->count ? k->s[k->count - 1].t : 0.0; }

void livetake_sample(const LiveTake* k, double t, LiveFrame* out) {
    livecap_frame_clear(out);
    if (!k->count) return;
    // the sample at or before t (binary search), and the next
    int lo = 0, hi = k->count - 1;
    if (t <= k->s[0].t) hi = 0;
    else if (t >= k->s[hi].t) lo = hi;
    else {
        while (hi - lo > 1) {
            int mid = (lo + hi) / 2;
            if (k->s[mid].t <= t) lo = mid;
            else hi = mid;
        }
    }
    const LiveFrame* a = &k->s[lo].f;
    const LiveFrame* b = &k->s[hi].f;
    double span = k->s[hi].t - k->s[lo].t;
    float w = span > 1e-9 ? (float)((t - k->s[lo].t) / span) : 0.0f;
    if (w < 0.0f) w = 0.0f;
    if (w > 1.0f) w = 1.0f;
    *out = *a;
    for (int i = 0; i < LC_ARKIT_COUNT; i++)
        if (a->has_blend[i] && b->has_blend[i]) out->blend[i] = a->blend[i] + (b->blend[i] - a->blend[i]) * w;
    for (int i = 0; i < LCB_COUNT; i++) {
        if (!a->has_bone[i] || !b->has_bone[i]) continue;
        out->bone_pos[i] = v3_add(a->bone_pos[i], v3_scale(v3_sub(b->bone_pos[i], a->bone_pos[i]), w));
        quat_slerp(a->bone_rot[i], b->bone_rot[i], w, out->bone_rot[i]);
    }
    if (a->has_root && b->has_root) {
        out->root_pos = v3_add(a->root_pos, v3_scale(v3_sub(b->root_pos, a->root_pos), w));
        quat_slerp(a->root_rot, b->root_rot, w, out->root_rot);
    }
}
