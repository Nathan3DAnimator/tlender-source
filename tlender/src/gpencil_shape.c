// Grease Pencil shapes (gpencil_shape.h): the pure geometry and state of the Box, Circle, Line, Polyline, Arc and Curve
// tools and of E (extrude), in UI pixels.
#include "gpencil_shape.h"

#include <math.h>
#include <string.h>

#include "i18n.h"

#define SH_PI 3.14159265358979323846f

// v turned by the angle whose cosine and sine are c, s (screen space)
static void turn(float c, float s, float x, float y, float out[2]) {
    out[0] = c * x - s * y;
    out[1] = s * x + c * y;
}

// p turned by angle about o
static void turn_about(float angle, const float o[2], const float p[2], float out[2]) {
    float r[2];
    turn(cosf(angle), sinf(angle), p[0] - o[0], p[1] - o[1], r);
    out[0] = o[0] + r[0];
    out[1] = o[1] + r[1];
}

static bool is_boxed(int kind) { return kind == GP_SHAPE_BOX || kind == GP_SHAPE_CIRCLE; }

// The center of the control points' bounds ((a + b) / 2 of a Box or Circle)
static void center_of(float (*p)[2], int n, float c[2]) {
    float lo[2] = { p[0][0], p[0][1] }, hi[2] = { p[0][0], p[0][1] };
    for (int i = 1; i < n; i++)
        for (int k = 0; k < 2; k++) {
            lo[k] = fminf(lo[k], p[i][k]);
            hi[k] = fmaxf(hi[k], p[i][k]);
        }
    c[0] = 0.5f * (lo[0] + hi[0]);
    c[1] = 0.5f * (lo[1] + hi[1]);
}

// Shift: a square box, a line at a multiple of 45 degrees (its length kept)
static void constrain_vector(int kind, float d[2]) {
    if (is_boxed(kind)) {
        float m = fmaxf(fabsf(d[0]), fabsf(d[1]));
        d[0] = copysignf(m, d[0]);
        d[1] = copysignf(m, d[1]);
        return;
    }
    float len = sqrtf(d[0] * d[0] + d[1] * d[1]);
    float a = floorf(atan2f(d[1], d[0]) / (SH_PI * 0.25f) + 0.5f) * (SH_PI * 0.25f);
    d[0] = len * cosf(a);
    d[1] = len * sinf(a);
}

// A piece from a to b, its start at ctrl[first]: Arc's control at the corner (a.x, b.y), Curve's at 1/3 and 2/3
static void set_piece(GpShape* sh, int first, const float a[2], const float b[2]) {
    int n = gp_shape_piece(sh->kind);
    float from[2] = { a[0], a[1] }, to[2] = { b[0], b[1] }; // (a may point into ctrl)
    for (int i = 0; i <= n; i++)
        for (int k = 0; k < 2; k++) sh->ctrl[first + i][k] = from[k] + (to[k] - from[k]) * (float)i / (float)n;
    sh->ctrl[first + n][0] = to[0];
    sh->ctrl[first + n][1] = to[1];
    if (sh->kind == GP_SHAPE_ARC) sh->ctrl[first + 1][0] = from[0], sh->ctrl[first + 1][1] = to[1];
}

// The last piece's points all within px of where it starts: nothing was placed
static bool piece_short(const GpShape* sh, float px) {
    int first = sh->ctrl_count - 1 - gp_shape_piece(sh->kind);
    if (first < 0) return false;
    for (int i = first + 1; i < sh->ctrl_count; i++)
        if (hypotf(sh->ctrl[i][0] - sh->ctrl[first][0], sh->ctrl[i][1] - sh->ctrl[first][1]) >= px) return false;
    return true;
}

bool gp_shape_full(const GpShape* sh) { return sh->ctrl_count + gp_shape_piece(sh->kind) > GP_SHAPE_MAX_CTRL; }

void gp_shape_begin(GpShape* sh, int kind, float x, float y) {
    uint8_t keep[GP_SHAPE_COUNT];
    memcpy(keep, sh->subdiv_of, sizeof keep);
    uint64_t serial = sh->serial;
    memset(sh, 0, sizeof *sh);
    memcpy(sh->subdiv_of, keep, sizeof keep);
    sh->kind = (uint8_t)(kind >= 0 && kind < GP_SHAPE_COUNT ? kind : GP_SHAPE_LINE);
    sh->phase = GPS_DRAG;
    sh->subdiv = keep[sh->kind] ? keep[sh->kind] - 1 : gp_shape_subdiv_default(sh->kind);
    sh->ctrl_count = 1 + gp_shape_piece(sh->kind);
    sh->x0 = x;
    sh->y0 = y;
    for (int i = 0; i < sh->ctrl_count; i++) sh->ctrl[i][0] = x, sh->ctrl[i][1] = y;
    sh->serial = serial + 1;
}

// The first drag: from where it began to (x, y), Alt with that point as the center
static void drag_to(GpShape* sh, float x, float y) {
    float d[2] = { x - sh->x0, y - sh->y0 };
    if (sh->constrain) constrain_vector(sh->kind, d);
    const float a[2] = { sh->center ? sh->x0 - d[0] : sh->x0, sh->center ? sh->y0 - d[1] : sh->y0 };
    const float b[2] = { sh->x0 + d[0], sh->y0 + d[1] };
    set_piece(sh, 0, a, b);
}

// A chained piece (a Polyline's point, an extruded one): from the end before it to (x, y)
static void piece_to(GpShape* sh, float x, float y) {
    int first = sh->ctrl_count - 1 - gp_shape_piece(sh->kind);
    float d[2] = { x - sh->ctrl[first][0], y - sh->ctrl[first][1] };
    if (sh->constrain) constrain_vector(sh->kind, d);
    const float b[2] = { sh->ctrl[first][0] + d[0], sh->ctrl[first][1] + d[1] };
    set_piece(sh, first, sh->ctrl[first], b);
}

// A handle dragged: it moves by what the pointer moved since it was taken; the other end stays (Alt: the center stays)
static void handle_to(GpShape* sh, float x, float y) {
    int h = sh->handle, other = 1 - h;
    float angle = sh->saved_angle, mid[2], held[2], fixed[2];
    center_of(sh->saved, sh->ctrl_count, mid);
    turn_about(angle, mid, sh->saved[h], held);
    turn_about(angle, mid, sh->saved[other], fixed);
    float p[2] = { held[0] + (x - sh->x0), held[1] + (y - sh->y0) };
    const float* anchor = sh->center ? mid : fixed;
    float local[2];
    turn(cosf(angle), -sinf(angle), p[0] - anchor[0], p[1] - anchor[1], local);
    if (sh->constrain) constrain_vector(sh->kind, local);
    float d[2];
    turn(cosf(angle), sinf(angle), local[0], local[1], d);
    p[0] = anchor[0] + d[0];
    p[1] = anchor[1] + d[1];
    float o[2] = { sh->center ? mid[0] - d[0] : fixed[0], sh->center ? mid[1] - d[1] : fixed[1] };
    float now[2] = { 0.5f * (p[0] + o[0]), 0.5f * (p[1] + o[1]) };
    // the ends back to the frame that is not turned, about the new center
    turn_about(-angle, now, p, sh->ctrl[h]);
    turn_about(-angle, now, o, sh->ctrl[other]);
}

// A handle of a chain, an arc or a curve: that point alone follows. Shift: at a multiple of 45 degrees from the other
// end of its piece (a control point: from the end before it)
static void point_to(GpShape* sh, float x, float y) {
    int h = sh->handle, n = gp_shape_piece(sh->kind);
    memcpy(sh->ctrl, sh->saved, sizeof sh->ctrl[0] * (size_t)sh->ctrl_count);
    float p[2] = { sh->saved[h][0] + (x - sh->x0), sh->saved[h][1] + (y - sh->y0) };
    if (sh->constrain) {
        const float* anchor = sh->saved[h % n ? h - 1 : h >= n ? h - n : h + n];
        float d[2] = { p[0] - anchor[0], p[1] - anchor[1] };
        constrain_vector(sh->kind, d);
        p[0] = anchor[0] + d[0];
        p[1] = anchor[1] + d[1];
    }
    sh->ctrl[h][0] = p[0];
    sh->ctrl[h][1] = p[1];
}

static void transform_to(GpShape* sh, float x, float y) {
    float c[2];
    center_of(sh->saved, sh->ctrl_count, c);
    if (sh->phase == GPS_GRAB) {
        for (int i = 0; i < sh->ctrl_count; i++) {
            sh->ctrl[i][0] = sh->saved[i][0] + (x - sh->x0);
            sh->ctrl[i][1] = sh->saved[i][1] + (y - sh->y0);
        }
    } else if (sh->phase == GPS_SCALE) {
        float from = hypotf(sh->x0 - c[0], sh->y0 - c[1]);
        float f = from > 1.0f ? hypotf(x - c[0], y - c[1]) / from : 1.0f;
        for (int i = 0; i < sh->ctrl_count; i++) {
            sh->ctrl[i][0] = c[0] + (sh->saved[i][0] - c[0]) * f;
            sh->ctrl[i][1] = c[1] + (sh->saved[i][1] - c[1]) * f;
        }
    } else { // GPS_ROTATE
        float a = atan2f(y - c[1], x - c[0]) - atan2f(sh->y0 - c[1], sh->x0 - c[0]);
        if (is_boxed(sh->kind)) sh->angle = sh->saved_angle + a;
        else
            for (int i = 0; i < sh->ctrl_count; i++) turn_about(a, c, sh->saved[i], sh->ctrl[i]);
    }
}

bool gp_shape_update(GpShape* sh, float x, float y, bool shift, bool alt) {
    if (sh->phase == GPS_NONE || sh->phase == GPS_WAIT) return false;
    float before[GP_SHAPE_MAX_CTRL][2], angle = sh->angle;
    size_t bytes = sizeof sh->ctrl[0] * (size_t)sh->ctrl_count;
    memcpy(before, sh->ctrl, bytes);
    // Curve takes neither Shift nor Alt; a Polyline and a chained piece start where they start (no Alt)
    if (sh->kind == GP_SHAPE_CURVE) shift = alt = false;
    if (sh->kind == GP_SHAPE_POLYLINE || (sh->chained && sh->phase < GPS_GRAB)) alt = false;
    sh->constrain = shift;
    sh->center = alt;
    bool two = is_boxed(sh->kind) || (sh->kind == GP_SHAPE_LINE && sh->ctrl_count == 2);
    if (sh->phase == GPS_POLY || (sh->phase == GPS_DRAG && sh->chained)) piece_to(sh, x, y);
    else if (sh->phase == GPS_DRAG) drag_to(sh, x, y);
    else if (sh->phase == GPS_HANDLE) {
        // the pointer where it took the handle and no modifier: nothing moves
        if (x == sh->x0 && y == sh->y0 && !shift && !alt) memcpy(sh->ctrl, sh->saved, bytes);
        else if (two) handle_to(sh, x, y);
        else point_to(sh, x, y);
    } else {
        transform_to(sh, x, y);
    }
    if (!memcmp(before, sh->ctrl, bytes) && angle == sh->angle) return false;
    sh->serial++;
    return true;
}


static void save_points(GpShape* sh, float x, float y) {
    memcpy(sh->saved, sh->ctrl, sizeof sh->ctrl[0] * (size_t)sh->ctrl_count);
    sh->saved_angle = sh->angle;
    sh->x0 = x;
    sh->y0 = y;
}

int gp_shape_handles(const GpShape* sh, float (*xy)[2], uint8_t* kind, int cap) {
    if (sh->phase == GPS_NONE) return 0;
    float c[2] = { 0, 0 };
    if (is_boxed(sh->kind)) {
        c[0] = 0.5f * (sh->ctrl[0][0] + sh->ctrl[1][0]);
        c[1] = 0.5f * (sh->ctrl[0][1] + sh->ctrl[1][1]);
    }
    int n = sh->ctrl_count < cap ? sh->ctrl_count : cap;
    for (int i = 0; i < n; i++) {
        if (is_boxed(sh->kind)) turn_about(sh->angle, c, sh->ctrl[i], xy[i]);
        else xy[i][0] = sh->ctrl[i][0], xy[i][1] = sh->ctrl[i][1];
        if (kind) kind[i] = (uint8_t)(i % gp_shape_piece(sh->kind) != 0);
    }
    return n;
}

int gp_shape_press(GpShape* sh, float x, float y, float hit_px) {
    if (sh->phase == GPS_POLY) { // the following piece is placed here; dragging adjusts its end
        sh->constrain = sh->center = false;
        sh->phase = GPS_DRAG;
        sh->x0 = x;
        sh->y0 = y;
        piece_to(sh, x, y);
        sh->serial++;
        return 2;
    }
    if (sh->phase != GPS_WAIT) return 0;
    float xy[GP_SHAPE_MAX_CTRL][2];
    int n = gp_shape_handles(sh, xy, NULL, GP_SHAPE_MAX_CTRL), best = -1;
    float best_d = hit_px;
    for (int i = n - 1; i >= 0; i--) { // the end wins a tie
        float d = hypotf(x - xy[i][0], y - xy[i][1]);
        if (d <= best_d && (best < 0 || d < best_d)) best = i, best_d = d;
    }
    if (best < 0) return 0;
    save_points(sh, x, y);
    sh->handle = best;
    sh->phase = GPS_HANDLE;
    sh->serial++;
    return 1;
}

void gp_shape_release(GpShape* sh) {
    if (sh->phase != GPS_DRAG && sh->phase != GPS_HANDLE) return;
    bool drag = sh->phase == GPS_DRAG;
    sh->phase = GPS_WAIT;
    sh->serial++;
    if (!drag) return;
    bool none = piece_short(sh, GP_SHAPE_SAME_PX);
    if (sh->kind != GP_SHAPE_POLYLINE) {
        if (none && sh->chained) sh->ctrl_count -= gp_shape_piece(sh->kind); // a click on the end: no new piece
        return;
    }
    // a Polyline goes on: the next point follows the pointer (a point not away from the one before stays the following one)
    sh->chained = true;
    int last = sh->ctrl_count - 1;
    if (none) memcpy(sh->ctrl[last], sh->ctrl[last - 1], sizeof sh->ctrl[0]);
    else if (gp_shape_full(sh)) return; // no room: it waits (the app confirms it)
    else memcpy(sh->ctrl[sh->ctrl_count++], sh->ctrl[last], sizeof sh->ctrl[0]);
    sh->phase = GPS_POLY;
}

bool gp_shape_extrude(GpShape* sh, float x, float y) {
    if (is_boxed(sh->kind) || (sh->phase != GPS_WAIT && sh->phase != GPS_POLY)) return false;
    if (sh->phase == GPS_POLY) { // the following piece is placed at (x, y) first
        piece_to(sh, x, y);
        sh->serial++;
        if (piece_short(sh, GP_SHAPE_SAME_PX)) return false;
    }
    if (gp_shape_full(sh)) return false;
    int first = sh->ctrl_count - 1, n = gp_shape_piece(sh->kind);
    for (int i = 1; i <= n; i++) memcpy(sh->ctrl[first + i], sh->ctrl[first], sizeof sh->ctrl[0]);
    sh->ctrl_count += n;
    sh->chained = true;
    sh->phase = GPS_POLY;
    piece_to(sh, x, y);
    sh->serial++;
    return true;
}

bool gp_shape_drop_piece(GpShape* sh) {
    int n = gp_shape_piece(sh->kind);
    if (!(sh->phase == GPS_POLY || (sh->phase == GPS_DRAG && sh->chained)) || sh->ctrl_count <= n) return false;
    sh->ctrl_count -= n;
    sh->phase = GPS_WAIT;
    sh->serial++;
    return true;
}

void gp_shape_transform(GpShape* sh, int mode, float x, float y) {
    if (mode < GPS_GRAB || mode > GPS_SCALE || (sh->phase != GPS_WAIT && sh->phase < GPS_GRAB)) return;
    if (sh->phase == mode) { // the key again: it stays as it is
        sh->phase = GPS_WAIT;
    } else {
        save_points(sh, x, y);
        sh->phase = (uint8_t)mode;
    }
    sh->serial++;
}

void gp_shape_transform_cancel(GpShape* sh) {
    if (sh->phase < GPS_GRAB) return;
    memcpy(sh->ctrl, sh->saved, sizeof sh->ctrl[0] * (size_t)sh->ctrl_count);
    sh->angle = sh->saved_angle;
    sh->phase = GPS_WAIT;
    sh->serial++;
}

void gp_shape_subdiv(GpShape* sh, int delta) {
    int v = sh->subdiv + delta;
    v = v < 0 ? 0 : v > GP_SHAPE_SUBDIV_MAX ? GP_SHAPE_SUBDIV_MAX : v;
    sh->subdiv_of[sh->kind] = (uint8_t)(v + 1);
    if (v == sh->subdiv) return;
    sh->subdiv = v;
    sh->serial++;
}

typedef struct Samples {
    GpInputSample* out;
    int count, cap;
} Samples;

static void put(Samples* s, float x, float y) {
    if (s->count < s->cap) s->out[s->count++] = (GpInputSample){ x, y, 1.0f, 0.0f };
}

int gp_shape_samples(const GpShape* sh, GpInputSample* out, int cap, bool* cyclic) {
    Samples s = { out, 0, cap };
    int steps = sh->subdiv + 1;
    const float *a = sh->ctrl[0], *b = sh->ctrl[1];
    *cyclic = is_boxed(sh->kind);
    float c[2] = { 0.5f * (a[0] + b[0]), 0.5f * (a[1] + b[1]) };
    float cs = cosf(sh->angle), sn = sinf(sh->angle);
    if (sh->kind == GP_SHAPE_BOX) {
        const float corner[4][2] = { { a[0], a[1] }, { b[0], a[1] }, { b[0], b[1] }, { a[0], b[1] } };
        float turned[4][2];
        for (int i = 0; i < 4; i++) {
            float r[2];
            turn(cs, sn, corner[i][0] - c[0], corner[i][1] - c[1], r);
            turned[i][0] = c[0] + r[0];
            turned[i][1] = c[1] + r[1];
        }
        for (int e = 0; e < 4; e++)
            for (int i = 0; i < steps; i++) {
                float u = (float)i / (float)steps;
                const float *p = turned[e], *q = turned[(e + 1) % 4];
                put(&s, p[0] + (q[0] - p[0]) * u, p[1] + (q[1] - p[1]) * u);
            }
    } else if (sh->kind == GP_SHAPE_CIRCLE) {
        int n = steps > 4 ? steps : 4;
        float rx = 0.5f * fabsf(b[0] - a[0]), ry = 0.5f * fabsf(b[1] - a[1]);
        for (int i = 0; i < n; i++) {
            float phi = 2.0f * SH_PI * (float)i / (float)n, r[2];
            turn(cs, sn, rx * cosf(phi), -ry * sinf(phi), r); // y down: counter-clockwise on screen
            put(&s, c[0] + r[0], c[1] + r[1]);
        }
    } else { // the pieces in order, the shared points once: lines, quadratic (Arc) or cubic (Curve) Beziers
        int degree = gp_shape_piece(sh->kind), count = sh->ctrl_count;
        // the following piece before it goes anywhere is not part of what is seen
        if (sh->phase == GPS_POLY && count > 1 + degree && piece_short(sh, GP_SHAPE_SAME_PX)) count -= degree;
        put(&s, a[0], a[1]);
        for (int k = 0; k + degree < count; k += degree)
            for (int i = 1; i <= steps; i++) {
                float u = (float)i / (float)steps, w = 1.0f - u, p[2];
                float(*q)[2] = (float(*)[2]) & sh->ctrl[k];
                for (int j = 0; j < 2; j++)
                    p[j] = degree == 1   ? q[0][j] + (q[1][j] - q[0][j]) * u
                           : degree == 2 ? w * w * q[0][j] + 2.0f * w * u * q[1][j] + u * u * q[2][j]
                                         : w * w * w * q[0][j] + 3.0f * w * w * u * q[1][j] + 3.0f * w * u * u * q[2][j] +
                                               u * u * u * q[3][j];
                put(&s, p[0], p[1]);
            }
    }
    return s.count;
}

const char* gp_shape_name_msgid(int kind) {
    static const char* const names[GP_SHAPE_COUNT] = { N_("Retângulo"), N_("Círculo"), N_("Linha"), N_("Polilinha"),
                                                       N_("Arco"), N_("Curva") };
    return kind >= 0 && kind < GP_SHAPE_COUNT ? names[kind] : "";
}

const char* gp_shape_status_msgid(const GpShape* sh) {
    bool curve = sh->kind == GP_SHAPE_CURVE, poly = sh->kind == GP_SHAPE_POLYLINE;
    switch (sh->phase) {
    case GPS_DRAG:
        if (curve) return N_("Arraste a curva e solte; depois ajuste as alças. Esc cancela");
        if (poly) return N_("Solte para pôr o ponto. Shift: 45°. Esc cancela");
        if (sh->chained) return N_("Solte para terminar o trecho. Shift: 45°. Esc cancela");
        return N_("Arraste a forma. Shift: quadrado, círculo ou 45°. Alt: do centro. Esc cancela");
    case GPS_POLY:
        if (poly)
            return N_("Clique ou toque para pôr cada ponto (arraste para ajustar). Enter termina com o trecho que segue o "
                      "ponteiro; Confirmar na barra, só com os pontos postos; Esc cancela");
        return N_("Clique ou toque onde o novo trecho termina (arraste para ajustar). E: mais um trecho; Enter confirma; "
                  "Esc cancela");
    case GPS_WAIT:
        if (!is_boxed(sh->kind))
            return N_("Enter confirma, Esc cancela. Arraste as alças; E estende; G move, R gira, S escala; setas: "
                      "subdivisões; clicar fora confirma");
        return N_("Enter confirma, Esc cancela. Arraste as alças; G move, R gira, S escala; setas: subdivisões; "
                  "clicar fora confirma");
    case GPS_HANDLE:
        if (curve) return N_("Solte a alça. Esc cancela");
        if (!is_boxed(sh->kind) && sh->ctrl_count > 2) return N_("Solte a alça. Shift: 45°. Esc cancela");
        return N_("Solte a alça. Shift: quadrado, círculo ou 45°. Alt: o centro fica. Esc cancela");
    case GPS_GRAB:
    case GPS_ROTATE:
    case GPS_SCALE: return N_("Mova o ponteiro; clique, Enter ou a mesma tecla fixam. Esc desfaz só este ajuste");
    default: return "";
    }
}
