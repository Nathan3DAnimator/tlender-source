// The character picker's layout (picker.h).
#include "picker.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "autorig.h"
#include "i18n.h"

const char* picker_shape_name(int shape) {
    static const char* names[PSHAPE_COUNT] = { N_("Arredondado"), N_("Retângulo"), N_("Círculo"), N_("Losango"),
                                               N_("Só o rótulo"), N_("Triângulo"), N_("Hexágono") };
    return shape >= 0 && shape < PSHAPE_COUNT ? names[shape] : names[0];
}

// --- Bones of a button ---

int picker_button_bone_count(const PickerButton* p) {
    if (!p->bones[0]) return 0;
    int n = 1;
    for (const char* c = p->bones; *c; c++) n += *c == '\n';
    return n;
}

bool picker_button_bone(const PickerButton* p, int i, char* out) {
    out[0] = 0;
    const char* c = p->bones;
    for (int k = 0; k < i && c; k++) {
        c = strchr(c, '\n');
        if (c) c++;
    }
    if (!c || !*c) return false;
    size_t n = strcspn(c, "\n");
    if (n >= TL_BONE_NAME_LEN) n = TL_BONE_NAME_LEN - 1;
    memcpy(out, c, n);
    out[n] = 0;
    return n > 0;
}

bool picker_button_has_bone(const PickerButton* p, const char* name) {
    char b[TL_BONE_NAME_LEN];
    int n = picker_button_bone_count(p);
    for (int i = 0; i < n; i++)
        if (picker_button_bone(p, i, b) && strcmp(b, name) == 0) return true;
    return false;
}

bool picker_button_add_bone(PickerButton* p, const char* name) {
    if (!name || !name[0] || strchr(name, '\n') || picker_button_has_bone(p, name)) return false;
    size_t len = strlen(p->bones), add = strlen(name) + (len ? 1 : 0);
    if (len + add + 1 > sizeof p->bones) return false;
    if (len) p->bones[len++] = '\n';
    memcpy(p->bones + len, name, strlen(name) + 1);
    return true;
}

void picker_button_remove_bone(PickerButton* p, int i) {
    int n = picker_button_bone_count(p);
    char names[TL_PICKER_BONES_LEN / 2][TL_BONE_NAME_LEN];
    int m = 0;
    for (int k = 0; k < n && m < (int)(sizeof names / sizeof names[0]); k++)
        if (k != i && picker_button_bone(p, k, names[m])) m++;
    p->bones[0] = 0;
    for (int k = 0; k < m; k++) picker_button_add_bone(p, names[k]);
}

void picker_button_clear_bones(PickerButton* p) { p->bones[0] = 0; }

// --- The list ---

int picker_add(Armature* a, int view, float x, float y, float w, float h, int shape) {
    if (a->picker_count >= a->picker_cap) {
        int cap = a->picker_cap ? a->picker_cap * 2 : 16;
        PickerButton* p = realloc(a->picker, sizeof *p * (size_t)cap);
        if (!p) return -1;
        a->picker = p;
        a->picker_cap = cap;
    }
    PickerButton* p = &a->picker[a->picker_count];
    memset(p, 0, sizeof *p);
    p->view = (uint8_t)(view == PICKER_SIDE ? PICKER_SIDE : PICKER_FRONT);
    p->shape = (uint8_t)(shape >= 0 && shape < PSHAPE_COUNT ? shape : PSHAPE_ROUNDED);
    p->x = x;
    p->y = y;
    p->w = w;
    p->h = h;
    p->color[0] = p->color[1] = p->color[2] = 0.6f;
    return a->picker_count++;
}

void picker_remove(Armature* a, int i) {
    if (i < 0 || i >= a->picker_count) return;
    memmove(&a->picker[i], &a->picker[i + 1], sizeof *a->picker * (size_t)(a->picker_count - i - 1));
    a->picker_count--;
}

int picker_remove_selected(Armature* a) {
    int n = 0;
    for (int i = a->picker_count - 1; i >= 0; i--)
        if (a->picker[i].select) {
            picker_remove(a, i);
            n++;
        }
    return n;
}

void picker_clear(Armature* a) { a->picker_count = 0; }

void picker_free(Armature* a) {
    free(a->picker);
    a->picker = NULL;
    a->picker_count = a->picker_cap = 0;
}

bool picker_copy(Armature* dst, const Armature* src) {
    dst->picker = NULL;
    dst->picker_count = dst->picker_cap = 0;
    if (!src->picker_count) return true;
    dst->picker = malloc(sizeof *dst->picker * (size_t)src->picker_count);
    if (!dst->picker) return false;
    memcpy(dst->picker, src->picker, sizeof *dst->picker * (size_t)src->picker_count);
    dst->picker_count = dst->picker_cap = src->picker_count;
    return true;
}

// --- The automatic layout ---

// A generated rig's button size: masters and IK controls bigger, fingers and tweaks smaller.
static float control_size(const Bone* b) {
    switch (b->rig_kind) {
    case RK_ROOT: return 1.8f;
    case RK_MASTER: return 1.6f;
    case RK_IK_CTRL: return b->rig_mtype == RMOD_FINGER ? 0.8f : 1.4f;
    case RK_POLE: return 0.9f;
    case RK_TWEAK: return 0.8f;
    case RK_FK: return b->rig_mtype == RMOD_FINGER ? 0.7f : 1.1f;
    default: return 1.0f;
    }
}

void picker_auto_layout(Armature* a) {
    picker_clear(a);
    bool generated = a->autorig_rig;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bn = &a->bones[b];
        if (generated && bn->rig_role != RROLE_CTRL) continue;
        for (int k = 0; k < 3; k++) {
            lo[k] = fminf(lo[k], fminf(v3_get(bn->head, k), v3_get(bn->tail, k)));
            hi[k] = fmaxf(hi[k], fmaxf(v3_get(bn->head, k), v3_get(bn->tail, k)));
        }
    }
    float extent = fmaxf(fmaxf(hi[0] - lo[0], hi[1] - lo[1]), hi[2] - lo[2]);
    if (!(extent > 1e-6f)) extent = 1.0f;
    float base = generated ? 0.01f * extent : 0.03f * extent; // half the width of a plain button (as the picker drew them)
    a->picker_grid = 0.01f * extent;
    for (int view = 0; view < PICKER_VIEWS; view++)
        for (int b = 0; b < a->bone_count; b++) {
            const Bone* bn = &a->bones[b];
            if (!armature_bone_visible(a, b)) continue;
            if (generated && bn->rig_role != RROLE_CTRL) continue;
            vec3 mid = v3_scale(v3_add(bn->head, bn->tail), 0.5f);
            float x = view == PICKER_FRONT ? mid.x : mid.y, y = mid.z;
            if (generated && view == PICKER_FRONT) {
                x = bn->picker[0];
                y = bn->picker[1];
            }
            bool deform = bn->deform && !generated;
            float r = deform ? base : base * (generated ? control_size(bn) : 1.25f);
            int i = picker_add(a, view, x, y, 2.0f * r, deform ? 2.0f * r : 1.4f * r, deform ? PSHAPE_CIRCLE : PSHAPE_ROUNDED);
            if (i < 0) return;
            picker_button_add_bone(&a->picker[i], bn->name);
        }
}

bool picker_bounds(const Armature* a, int view, float* x0, float* y0, float* x1, float* y1) {
    bool any = false;
    *x0 = *y0 = 1e30f;
    *x1 = *y1 = -1e30f;
    for (int i = 0; i < a->picker_count; i++) {
        const PickerButton* p = &a->picker[i];
        if (p->view != view) continue;
        any = true;
        *x0 = fminf(*x0, p->x - p->w * 0.5f);
        *x1 = fmaxf(*x1, p->x + p->w * 0.5f);
        *y0 = fminf(*y0, p->y - p->h * 0.5f);
        *y1 = fmaxf(*y1, p->y + p->h * 0.5f);
    }
    return any;
}

int picker_hit(const Armature* a, int view, float x, float y) {
    for (int i = a->picker_count - 1; i >= 0; i--) {
        const PickerButton* p = &a->picker[i];
        if (p->view != view) continue;
        float dx = fabsf(x - p->x) / fmaxf(p->w * 0.5f, 1e-9f), dy = fabsf(y - p->y) / fmaxf(p->h * 0.5f, 1e-9f);
        bool in = p->shape == PSHAPE_CIRCLE ? dx * dx + dy * dy <= 1.0f : p->shape == PSHAPE_DIAMOND ? dx + dy <= 1.0f
                                                                                                    : dx <= 1.0f && dy <= 1.0f;
        if (in) return i;
    }
    return -1;
}

// --- Editing ---

// The bones of a button with their mirrored names, in order; false when none of them has a side.
static bool mirrored_bones(const PickerButton* p, PickerButton* out) {
    picker_button_clear_bones(out);
    bool side = false;
    char b[TL_BONE_NAME_LEN], m[TL_BONE_NAME_LEN];
    int n = picker_button_bone_count(p);
    for (int i = 0; i < n; i++) {
        if (!picker_button_bone(p, i, b)) continue;
        bone_mirror_name(b, m, sizeof m);
        side |= strcmp(m, b) != 0;
        picker_button_add_bone(out, m);
    }
    return side;
}

static bool same_bones(const PickerButton* a, const PickerButton* b) {
    int n = picker_button_bone_count(a);
    if (n != picker_button_bone_count(b)) return false;
    char x[TL_BONE_NAME_LEN];
    for (int i = 0; i < n; i++)
        if (!picker_button_bone(a, i, x) || !picker_button_has_bone(b, x)) return false;
    return true;
}

int picker_mirror_selected(Armature* a, int view) {
    int written = 0, count = a->picker_count;
    for (int i = 0; i < count; i++) {
        if (!a->picker[i].select || a->picker[i].view != view) continue;
        PickerButton src = a->picker[i], m;
        memset(&m, 0, sizeof m);
        if (!mirrored_bones(&src, &m)) continue;
        // a selected counterpart on the other side: only one of the two writes (the one at +X, Blender's left)
        int j = -1;
        for (int k = 0; k < a->picker_count; k++)
            if (k != i && a->picker[k].view == view && same_bones(&a->picker[k], &m)) {
                j = k;
                break;
            }
        if (j >= 0 && a->picker[j].select && view == PICKER_FRONT && src.x < 0.0f) continue;
        if (j < 0) {
            j = picker_add(a, view, 0, 0, 0, 0, src.shape);
            if (j < 0) return written;
        }
        PickerButton* d = &a->picker[j];
        bool sel = d->select;
        *d = src;
        d->select = sel;
        memcpy(d->bones, m.bones, sizeof d->bones);
        if (view == PICKER_FRONT) d->x = -src.x;
        bone_mirror_name(src.label, d->label, sizeof d->label);
        written++;
    }
    return written;
}

int picker_align_selected(Armature* a, int view, int mode) {
    float lo = 1e30f, hi = -1e30f;
    int n = 0;
    bool horizontal = mode <= PALIGN_RIGHT;
    for (int i = 0; i < a->picker_count; i++) {
        const PickerButton* p = &a->picker[i];
        if (!p->select || p->view != view) continue;
        float c = horizontal ? p->x : p->y, e = (horizontal ? p->w : p->h) * 0.5f;
        lo = fminf(lo, c - e);
        hi = fmaxf(hi, c + e);
        n++;
    }
    if (n < 2) return 0;
    for (int i = 0; i < a->picker_count; i++) {
        PickerButton* p = &a->picker[i];
        if (!p->select || p->view != view) continue;
        float* c = horizontal ? &p->x : &p->y;
        float e = (horizontal ? p->w : p->h) * 0.5f;
        switch (mode) {
        case PALIGN_LEFT:
        case PALIGN_BOTTOM: *c = lo + e; break;
        case PALIGN_RIGHT:
        case PALIGN_TOP: *c = hi - e; break;
        default: *c = (lo + hi) * 0.5f; break;
        }
    }
    return n;
}

int picker_distribute_selected(Armature* a, int view, bool vertical) {
    int idx[1024], n = 0;
    for (int i = 0; i < a->picker_count && n < 1024; i++)
        if (a->picker[i].select && a->picker[i].view == view) idx[n++] = i;
    if (n < 3) return 0;
    for (int i = 1; i < n; i++) // by the coordinate (insertion: few buttons)
        for (int j = i; j > 0; j--) {
            const PickerButton *p = &a->picker[idx[j - 1]], *q = &a->picker[idx[j]];
            if ((vertical ? p->y : p->x) <= (vertical ? q->y : q->x)) break;
            int t = idx[j];
            idx[j] = idx[j - 1];
            idx[j - 1] = t;
        }
    float c0 = vertical ? a->picker[idx[0]].y : a->picker[idx[0]].x;
    float c1 = vertical ? a->picker[idx[n - 1]].y : a->picker[idx[n - 1]].x;
    for (int i = 1; i < n - 1; i++) {
        float c = c0 + (c1 - c0) * (float)i / (float)(n - 1);
        if (vertical) a->picker[idx[i]].y = c;
        else a->picker[idx[i]].x = c;
    }
    return n;
}

void picker_select(Armature* a, int i, bool extend) {
    if (!extend)
        for (int k = 0; k < a->picker_count; k++) a->picker[k].select = false;
    if (i < 0 || i >= a->picker_count) return;
    a->picker[i].select = extend ? !a->picker[i].select : true;
}

void picker_select_box(Armature* a, int view, float x0, float y0, float x1, float y1, bool extend) {
    float lx = fminf(x0, x1), hx = fmaxf(x0, x1), ly = fminf(y0, y1), hy = fmaxf(y0, y1);
    for (int i = 0; i < a->picker_count; i++) {
        PickerButton* p = &a->picker[i];
        if (p->view != view) continue;
        bool in = p->x >= lx && p->x <= hx && p->y >= ly && p->y <= hy;
        if (in) p->select = true;
        else if (!extend) p->select = false;
    }
}

void picker_select_all(Armature* a, int view, bool select) {
    for (int i = 0; i < a->picker_count; i++)
        if (a->picker[i].view == view) a->picker[i].select = select;
}

int picker_selected_count(const Armature* a, int view) {
    int n = 0;
    for (int i = 0; i < a->picker_count; i++) n += a->picker[i].select && a->picker[i].view == view;
    return n;
}

float picker_snap(float v, float grid) { return grid > 0.0f ? roundf(v / grid) * grid : v; }

void picker_bone_renamed(Armature* a, const char* from, const char* to) {
    if (!from || !from[0]) return;
    for (int i = 0; i < a->picker_count; i++) {
        PickerButton* p = &a->picker[i];
        int n = picker_button_bone_count(p);
        char names[TL_PICKER_BONES_LEN / 2][TL_BONE_NAME_LEN];
        bool hit = false;
        int m = 0;
        for (int k = 0; k < n && m < (int)(sizeof names / sizeof names[0]); k++) {
            if (!picker_button_bone(p, k, names[m])) continue;
            if (strcmp(names[m], from) == 0) {
                snprintf(names[m], sizeof names[m], "%s", to);
                hit = true;
            }
            m++;
        }
        if (!hit) continue;
        p->bones[0] = 0;
        for (int k = 0; k < m; k++) picker_button_add_bone(p, names[k]);
    }
}

int picker_duplicate_selected(Armature* a, int view, float dx, float dy) {
    int count = a->picker_count, n = 0;
    for (int i = 0; i < count; i++) {
        if (!a->picker[i].select || a->picker[i].view != view) continue;
        int j = picker_add(a, view, 0, 0, 0, 0, 0);
        if (j < 0) break;
        a->picker[j] = a->picker[i];
        a->picker[j].x += dx;
        a->picker[j].y += dy;
        a->picker[i].select = false;
        n++;
    }
    return n;
}
