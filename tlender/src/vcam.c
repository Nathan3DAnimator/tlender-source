// The phone as a virtual camera: the pure part (vcam.h).
#include "vcam.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void vcam_settings_default(VcamSettings* s) {
    s->sensitivity = 1.0f;
    s->smoothing = 0.08f;
    s->move_speed = 2.0f;
    s->lift_speed = 1.0f;
    s->turn_speed = 1.0f;
    s->absolute_tilt = false;
    s->tilt_speed = 0.8f;
    s->use_position = true;
    s->pos_scale = 1.0f;
}

vec3 vcam_rotate(const float q[4], vec3 v) {
    // v + 2w (u x v) + 2 u x (u x v), u = (x, y, z)
    vec3 u = v3(q[1], q[2], q[3]);
    vec3 t = v3_scale(v3_cross(u, v), 2.0f);
    return v3_add(v3_add(v, v3_scale(t, q[0])), v3_cross(u, t));
}

void vcam_quat_rz(float angle, float out[4]) {
    out[0] = cosf(angle * 0.5f);
    out[1] = out[2] = 0.0f;
    out[3] = sinf(angle * 0.5f);
}

float vcam_heading(const float q[4]) {
    vec3 f = vcam_rotate(q, v3(0, 0, -1));
    float flat = sqrtf(f.x * f.x + f.y * f.y);
    if (flat > 0.3f) return atan2f(f.y, f.x);
    // straight down: the camera's top points where it heads; straight up: its bottom
    vec3 u = vcam_rotate(q, v3(0, 1, 0));
    return f.z < 0.0f ? atan2f(u.y, u.x) : atan2f(-u.y, -u.x);
}

float vcam_angle(const float a[4], const float b[4]) {
    float d = fabsf(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
    if (d > 1.0f) d = 1.0f;
    return 2.0f * acosf(d);
}

float vcam_smooth_alpha(float dt, float tau) {
    if (tau <= 1e-4f) return 1.0f;
    if (dt <= 0.0f) return 0.0f;
    return 1.0f - expf(-dt / tau);
}

float vcam_lens_from_slider(float t, float lo, float hi) {
    t = clampf(t, 0.0f, 1.0f);
    return lo * powf(hi / lo, t);
}

float vcam_slider_from_lens(float lens, float lo, float hi) {
    if (lens <= lo) return 0.0f;
    if (lens >= hi) return 1.0f;
    return logf(lens / lo) / logf(hi / lo);
}

void vcam_screen_quat(const float dev_q[4], int rotation_deg, float out[4]) {
    // the screen's axes in the device's: a turn of the device's frame about its Z by -rotation
    float s[4];
    vcam_quat_rz(-(float)rotation_deg * (TL_PI / 180.0f), s);
    quat_mul(dev_q, s, out);
    quat_normalize(out);
}

void vcam_init(Vcam* v, const VcamSettings* set) {
    memset(v, 0, sizeof *v);
    if (set) v->set = *set;
    else vcam_settings_default(&v->set);
    quat_identity(v->dev_ref);
    quat_identity(v->cam_ref);
    quat_identity(v->yaw_fix);
    quat_identity(v->out_rot);
}

void vcam_attach(Vcam* v, vec3 cam_pos, const float cam_rot[4], float lens_mm, const float dev_q[4]) {
    float d[4] = { 1, 0, 0, 0 };
    if (dev_q) memcpy(d, dev_q, sizeof d);
    quat_normalize(d);
    memcpy(v->dev_ref, d, sizeof d);
    v->ref_has_q = dev_q != NULL;
    memcpy(v->cam_ref, cam_rot, sizeof v->cam_ref);
    quat_normalize(v->cam_ref);
    vcam_quat_rz(vcam_heading(v->cam_ref) - vcam_heading(d), v->yaw_fix);
    v->turn = 0.0f;
    v->tilt = 0.0f;
    v->has_prev_pos = false; // the phone's next position is the start of its moves
    v->pos = cam_pos;
    v->lens = lens_mm;
    v->out_pos = cam_pos;
    v->out_lens = lens_mm;
    // absolute tilt: the camera takes the phone's pitch and roll at once (the heading kept)
    vcam_target_rotation(v, d, v->out_rot);
    memcpy(v->last_target, v->out_rot, sizeof v->last_target);
    v->has_target = true;
    v->attached = true;
}

void vcam_target_rotation(const Vcam* v, const float dev_q[4], float out[4]) {
    float r[4], t[4], yinv[4], z[4];
    if (v->set.absolute_tilt) {
        quat_mul(v->yaw_fix, dev_q, r); // Y * phone
    } else {
        float inv[4], w[4], ws[4];
        quat_conjugate(v->dev_ref, inv);
        quat_mul(dev_q, inv, w); // the phone's turn since the reference, in its world
        quat_pow(w, v->set.sensitivity, ws);
        quat_conjugate(v->yaw_fix, yinv);
        quat_mul(v->yaw_fix, ws, t);
        quat_mul(t, yinv, w); // the same turn in the scene's world
        quat_mul(w, v->cam_ref, r);
    }
    vcam_quat_rz(v->turn, z);
    quat_mul(z, r, t);
    float x[4] = { cosf(v->tilt * 0.5f), sinf(v->tilt * 0.5f), 0.0f, 0.0f }; // about the camera's own X
    quat_mul(t, x, out);
    quat_normalize(out);
}

// The phone's orientation now (from another source, or the first one) becomes the reference, from where the camera
// aims: nothing jumps
static void rebase(Vcam* v, const float q[4]) {
    // where the camera aims now: the last step's target (the reference's own aim only before any step)
    float cur[4];
    if (v->has_target) memcpy(cur, v->last_target, sizeof cur);
    else vcam_target_rotation(v, v->dev_ref, cur);
    vec3 pos = v->pos, out_pos = v->out_pos;
    float lens = v->lens, out_lens = v->out_lens, out_rot[4];
    memcpy(out_rot, v->out_rot, sizeof out_rot);
    bool had_prev = v->has_prev_pos;
    float prev[3];
    memcpy(prev, v->prev_pos, sizeof prev);
    vcam_attach(v, pos, cur, lens, q);
    v->out_pos = out_pos;
    v->out_lens = out_lens;
    v->has_prev_pos = had_prev;
    memcpy(v->prev_pos, prev, sizeof prev);
    if (!v->set.absolute_tilt) memcpy(v->out_rot, out_rot, sizeof out_rot);
}

void vcam_step(Vcam* v, const VcamInput* in, float dt, vec3* pos, float rot[4], float* lens) {
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.25f) dt = 0.25f; // a hitch never throws the camera
    float dev[4];
    if (in && in->q_valid && (!v->ref_has_q || in->q_source != v->q_source)) {
        // the sensor answers only now (the phone's first messages had none), or the orientation comes from another
        // source (ARCore started or lost its tracking: its world's heading is not the sensor's)
        rebase(v, in->q);
        v->q_source = in->q_source;
    }
    if (in && in->q_valid) {
        memcpy(dev, in->q, sizeof dev);
        quat_normalize(dev);
    } else {
        memcpy(dev, v->dev_ref, sizeof dev);
    }
    float speed = in && in->speed > 0.0f ? clampf(in->speed, 0.05f, 10.0f) : 1.0f;
    if (in) {
        v->turn -= clampf(in->turn, -1.0f, 1.0f) * v->set.turn_speed * speed * dt; // to the right: clockwise from above
        v->tilt = clampf(v->tilt + clampf(in->tilt, -1.0f, 1.0f) * v->set.tilt_speed * speed * dt, -1.55f, 1.55f);
        if (in->lens_mm > 0.0f) v->lens = clampf(in->lens_mm, 1.0f, 5000.0f);
    }
    float target[4];
    vcam_target_rotation(v, dev, target);
    memcpy(v->last_target, target, sizeof target);
    v->has_target = true;
    if (in) { // the sticks: along the ground where the camera heads, and up along Z
        vec3 f = vcam_rotate(target, v3(0, 0, -1));
        vec3 flat = v3(f.x, f.y, 0);
        if (v3_len(flat) < 0.3f) { // looking straight down or up: where its top (or bottom) points
            vec3 u = vcam_rotate(target, v3(0, 1, 0));
            flat = f.z < 0.0f ? v3(u.x, u.y, 0) : v3(-u.x, -u.y, 0);
        }
        flat = v3_norm(flat);
        vec3 right = v3(flat.y, -flat.x, 0);
        float mx = clampf(in->move[0], -1.0f, 1.0f), my = clampf(in->move[1], -1.0f, 1.0f);
        float k = v->set.move_speed * speed * dt;
        v->pos = v3_add(v->pos, v3_add(v3_scale(right, mx * k), v3_scale(flat, my * k)));
        v->pos.z += clampf(in->lift, -1.0f, 1.0f) * v->set.lift_speed * speed * dt;
        // the phone's own moves (ARCore): what it moved since the last message, into the scene's world
        if (in->pos_valid && v->set.use_position) {
            if (v->has_prev_pos) {
                vec3 d = v3(in->pos[0] - v->prev_pos[0], in->pos[1] - v->prev_pos[1], in->pos[2] - v->prev_pos[2]);
                if (v3_len(d) < 2.0f) { // a jump of the tracking (relocalized) is not a move
                    float z[4], zy[4];
                    vcam_quat_rz(v->turn, z);
                    quat_mul(z, v->yaw_fix, zy);
                    v->pos = v3_add(v->pos, v3_scale(vcam_rotate(zy, d), v->set.pos_scale));
                }
            }
            memcpy(v->prev_pos, in->pos, sizeof v->prev_pos);
            v->has_prev_pos = true;
        } else {
            v->has_prev_pos = false; // lost: the next position starts again (no jump)
        }
    }
    float a = vcam_smooth_alpha(dt, v->set.smoothing);
    v->out_pos = v3_add(v->out_pos, v3_scale(v3_sub(v->pos, v->out_pos), a));
    quat_slerp(v->out_rot, target, a, v->out_rot);
    v->out_lens += (v->lens - v->out_lens) * a;
    if (pos) *pos = v->out_pos;
    if (rot) memcpy(rot, v->out_rot, sizeof v->out_rot);
    if (lens) *lens = v->out_lens;
}

void vcam_take_presses(Vcam* v, const VcamInput* in, int* recenters, int* records) {
    int rc = 0, rk = 0;
    if (in) {
        if (!v->counters_known) { // the presses made before the PC listened do not count
            v->recenter_seen = in->recenter;
            v->record_seen = in->record;
            memcpy(v->buttons_seen, in->buttons, sizeof v->buttons_seen);
            v->counters_known = true;
        }
        rc = (int)(uint32_t)(in->recenter - v->recenter_seen);
        rk = (int)(uint32_t)(in->record - v->record_seen);
        if (rc < 0 || rc > 1000) rc = 0; // the phone started over
        if (rk < 0 || rk > 1000) rk = 0;
        v->recenter_seen = in->recenter;
        v->record_seen = in->record;
    }
    if (recenters) *recenters = rc;
    if (records) *records = rk;
}

void vcam_record_begin(VcamRecord* r, int frame) {
    r->on = true;
    r->start_frame = frame;
    r->last_frame = INT_MIN;
    r->keyed = 0;
}

int vcam_record_frame(VcamRecord* r, int frame, bool playing) {
    if (!r->on) return VCAM_REC_END;
    if (!playing || (r->last_frame != INT_MIN && frame < r->last_frame)) {
        r->on = false;
        return VCAM_REC_END;
    }
    if (frame == r->last_frame) return VCAM_REC_SKIP;
    r->last_frame = frame;
    r->keyed++;
    return VCAM_REC_KEY;
}

void vcam_take_buttons(Vcam* v, const VcamInput* in, int presses[VCB_COUNT]) {
    for (int b = 0; b < VCB_COUNT; b++) {
        int n = 0;
        if (in && v->counters_known) {
            n = (int)(uint32_t)(in->buttons[b] - v->buttons_seen[b]);
            if (n < 0 || n > 1000) n = 0;
        }
        if (in) v->buttons_seen[b] = in->buttons[b];
        presses[b] = n;
    }
}

void vcam_ar_to_zup(const float raw[7], float q[4], float pos[3]) {
    // ARCore's world has Y up and -Z ahead (OpenGL's); a turn of +90 degrees about X puts its Y on our Z
    const float h = 0.70710678f;
    float c[4] = { h, h, 0.0f, 0.0f }, a[4] = { raw[3], raw[0], raw[1], raw[2] };
    quat_normalize(a);
    quat_mul(c, a, q);
    quat_normalize(q);
    pos[0] = raw[4];
    pos[1] = -raw[6];
    pos[2] = raw[5];
}

float vcam_fov_deg(float lens_mm, float sensor_mm) {
    if (lens_mm < 0.1f) lens_mm = 0.1f;
    return 2.0f * atanf(sensor_mm * 0.5f / lens_mm) * (180.0f / TL_PI);
}

float vcam_lens_from_fov_deg(float fov_deg, float sensor_mm) {
    fov_deg = clampf(fov_deg, 0.5f, 175.0f);
    return sensor_mm * 0.5f / tanf(fov_deg * 0.5f * (TL_PI / 180.0f));
}

// --- The phone's controls ------------------------------------------------------------------------------------------

static const char* const k_codes[VCC_COUNT] = { "stick_l", "stick_r", "zoom", "focus", "fstop", "speed", "recenter",
                                                "record", "play", "prev_frame", "next_frame", "next_camera", "dof", "exit" };

const char* vcam_control_code(int c) { return c >= 0 && c < VCC_COUNT ? k_codes[c] : ""; }

void vcam_layout_default(VcamLayout* l) {
    memset(l, 0, sizeof *l);
    static const VcamPlace d[VCC_COUNT] = {
        // a phone held on its side: the sticks in the corners under the thumbs, the sliders in a column in the middle,
        // the buttons under them; nothing overlaps when every control is on
        [VCC_STICK_L] = { true, 0.13f, 0.72f, 1.0f },     [VCC_STICK_R] = { true, 0.87f, 0.72f, 1.0f },
        [VCC_ZOOM] = { true, 0.50f, 0.24f, 1.0f },        [VCC_FOCUS] = { false, 0.50f, 0.37f, 1.0f },
        [VCC_FSTOP] = { false, 0.50f, 0.50f, 1.0f },      [VCC_SPEED] = { false, 0.50f, 0.12f, 0.8f },
        [VCC_RECENTER] = { true, 0.42f, 0.64f, 1.0f },    [VCC_RECORD] = { true, 0.58f, 0.64f, 1.0f },
        [VCC_PLAY] = { false, 0.50f, 0.92f, 0.8f },       [VCC_PREV_FRAME] = { false, 0.40f, 0.92f, 0.8f },
        [VCC_NEXT_FRAME] = { false, 0.60f, 0.92f, 0.8f }, [VCC_NEXT_CAMERA] = { false, 0.50f, 0.78f, 0.8f },
        [VCC_DOF] = { false, 0.84f, 0.40f, 0.8f },        [VCC_EXIT] = { true, 0.95f, 0.06f, 0.8f },
    };
    memcpy(l->c, d, sizeof d);
    l->stick_fn[0] = VSF_MOVE;
    l->stick_fn[1] = VSF_LIFT_TURN;
    l->zoom_unit = VZU_MM;
    l->use_position = true;
    l->opacity = 0.85f;
}

int vcam_layout_write(const VcamLayout* l, char* out, int cap) {
    int n = snprintf(out, (size_t)cap, "# Tlender: os controles da camera virtual no celular\nversao 1\n"
                                       "joysticks %d %d\nzoom %d\nposicao %d\nopacidade %.3f\n",
                     l->stick_fn[0], l->stick_fn[1], l->zoom_unit, l->use_position ? 1 : 0, l->opacity);
    for (int c = 0; c < VCC_COUNT && n < cap; c++)
        n += snprintf(out + n, (size_t)(cap - n), "controle %s %d %.4f %.4f %.3f\n", k_codes[c], l->c[c].shown ? 1 : 0,
                      l->c[c].x, l->c[c].y, l->c[c].size);
    return n;
}

bool vcam_layout_read(VcamLayout* l, const char* text) {
    vcam_layout_default(l);
    bool any = false;
    const char* p = text;
    while (p && *p) {
        const char* e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        char line[256];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = 0;
        p = e ? e + 1 : NULL;
        char code[32];
        int a, b, shown;
        float x, y, sz;
        if (sscanf(line, "joysticks %d %d", &a, &b) == 2) {
            if (a >= 0 && a < VSF_COUNT) l->stick_fn[0] = a;
            if (b >= 0 && b < VSF_COUNT) l->stick_fn[1] = b;
            any = true;
        } else if (sscanf(line, "zoom %d", &a) == 1) {
            if (a >= 0 && a < VZU_COUNT) l->zoom_unit = a;
            any = true;
        } else if (sscanf(line, "posicao %d", &a) == 1) {
            l->use_position = a != 0;
            any = true;
        } else if (sscanf(line, "opacidade %f", &x) == 1) {
            l->opacity = clampf(x, 0.2f, 1.0f);
            any = true;
        } else if (sscanf(line, "controle %31s %d %f %f %f", code, &shown, &x, &y, &sz) == 5) {
            for (int c = 0; c < VCC_COUNT; c++)
                if (strcmp(code, k_codes[c]) == 0) {
                    l->c[c].shown = shown != 0;
                    l->c[c].x = clampf(x, 0.0f, 1.0f);
                    l->c[c].y = clampf(y, 0.0f, 1.0f);
                    l->c[c].size = clampf(sz, 0.5f, 2.0f);
                    any = true;
                }
        }
    }
    l->c[VCC_EXIT].shown = true; // the way out never goes away
    return any;
}

void vcam_layout_swap_sticks(VcamLayout* l) {
    // the functions change sides with their sizes; the places on the screen stay
    int f = l->stick_fn[0];
    l->stick_fn[0] = l->stick_fn[1];
    l->stick_fn[1] = f;
    VcamPlace* a = &l->c[VCC_STICK_L];
    VcamPlace* b = &l->c[VCC_STICK_R];
    bool s = a->shown;
    float z = a->size;
    a->shown = b->shown;
    a->size = b->size;
    b->shown = s;
    b->size = z;
}

void vcam_stick_apply(int fn, float x, float y, VcamInput* in) {
    switch (fn) {
    case VSF_MOVE:
        in->move[0] += x;
        in->move[1] += y;
        break;
    case VSF_LIFT_TURN:
        in->lift += y;
        in->turn += x;
        break;
    case VSF_TURN_TILT:
        in->turn += x;
        in->tilt += y;
        break;
    case VSF_LIFT_SIDE:
        in->lift += y;
        in->move[0] += x;
        break;
    default: break;
    }
}
