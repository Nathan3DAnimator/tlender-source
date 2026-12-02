// Edit Mode of curves (curve_edit.h).
#include "curve_edit.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"

bool curve_point_selected(const CurvePoint* p) { return (p->sel & CURVE_SEL_ALL) != 0; }

bool curve_handles_shown(const CurvePoint* p, int display) {
    if (display == CURVE_HANDLES_ALL) return true;
    if (display == CURVE_HANDLES_NONE) return false;
    return curve_point_selected(p);
}

static bool spline_has_selection(const CurveSpline* sp) {
    for (int i = 0; i < sp->count; i++)
        if (curve_point_selected(&sp->pts[i])) return true;
    return false;
}

int curve_selected_count(const Curve* cu) {
    int n = 0;
    for (int s = 0; s < cu->spline_count; s++)
        for (int i = 0; i < cu->splines[s].count; i++) n += curve_point_selected(&cu->splines[s].pts[i]) ? 1 : 0;
    return n;
}

static vec3 part_pos(const CurvePoint* p, int part) { return part == CURVE_PART_H1 ? p->h1 : (part == CURVE_PART_H2 ? p->h2 : p->co); }
static uint8_t part_bit(int part) { return part == CURVE_PART_H1 ? CURVE_SEL_H1 : (part == CURVE_PART_H2 ? CURVE_SEL_H2 : CURVE_SEL_KNOT); }

bool curve_pick(const Curve* cu, mat4 model, const View3D* v, int display, float mx, float my, float radius,
                int* spline, int* point, int* part) {
    float best = radius * radius;
    bool hit = false;
    for (int s = 0; s < cu->spline_count; s++) {
        const CurveSpline* sp = &cu->splines[s];
        for (int i = 0; i < sp->count; i++) {
            const CurvePoint* p = &sp->pts[i];
            if (p->hide) continue;
            int parts = sp->type == CURVE_BEZIER && curve_handles_shown(p, display) ? 3 : 1;
            for (int k = 0; k < parts; k++) {
                float sx, sy;
                if (!view3d_project(v, mat4_mul_point(model, part_pos(p, k)), &sx, &sy)) continue;
                float d = (sx - mx) * (sx - mx) + (sy - my) * (sy - my);
                // a knot wins over its handles at the same distance (handles lie on top of knots when short)
                if (d < best || (k == 0 && d <= best && hit && *spline == s && *point == i)) {
                    best = d;
                    *spline = s;
                    *point = i;
                    *part = k;
                    hit = true;
                }
            }
        }
    }
    return hit;
}

void curve_select_all(Curve* cu, int action) {
    bool any = false;
    for (int s = 0; s < cu->spline_count; s++)
        for (int i = 0; i < cu->splines[s].count; i++) {
            CurvePoint* p = &cu->splines[s].pts[i];
            if (p->hide) continue;
            bool bez = cu->splines[s].type == CURVE_BEZIER;
            uint8_t all = bez ? CURVE_SEL_ALL : CURVE_SEL_KNOT;
            if (action == 0) p->sel = all;
            else if (action == 1) p->sel = 0;
            else p->sel = curve_point_selected(p) ? 0 : all;
            any = true;
        }
    if (any) cu->revision++;
}

bool curve_click_select(Curve* cu, mat4 model, const View3D* v, int display, float mx, float my, float radius, bool extend) {
    int s = 0, i = 0, part = 0;
    if (!curve_pick(cu, model, v, display, mx, my, radius, &s, &i, &part)) {
        if (extend || curve_selected_count(cu) == 0) return false;
        curve_select_all(cu, 1);
        return true;
    }
    CurvePoint* p = &cu->splines[s].pts[i];
    bool bez = cu->splines[s].type == CURVE_BEZIER;
    uint8_t bits = part == CURVE_PART_KNOT ? (bez ? CURVE_SEL_ALL : CURVE_SEL_KNOT) : part_bit(part);
    if (extend) {
        bool on = (p->sel & part_bit(part)) != 0;
        if (on && cu->active_spline == s && cu->active_point == i) p->sel &= (uint8_t)~bits; // toggle off the active
        else p->sel |= bits;
    } else {
        curve_select_all(cu, 1);
        p->sel = bits;
    }
    cu->active_spline = s;
    cu->active_point = i;
    cu->revision++;
    return true;
}

int curve_box_select(Curve* cu, mat4 model, const View3D* v, int display, float x0, float y0, float x1, float y1, int op) {
    float ax = fminf(x0, x1), bx = fmaxf(x0, x1), ay = fminf(y0, y1), by = fmaxf(y0, y1);
    if (op == CURVE_SELOP_SET) curve_select_all(cu, 1);
    int n = 0;
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        for (int i = 0; i < sp->count; i++) {
            CurvePoint* p = &sp->pts[i];
            if (p->hide) continue;
            int parts = sp->type == CURVE_BEZIER && curve_handles_shown(p, display) ? 3 : 1;
            for (int k = 0; k < parts; k++) {
                float sx, sy;
                if (!view3d_project(v, mat4_mul_point(model, part_pos(p, k)), &sx, &sy)) continue;
                if (sx < ax || sx > bx || sy < ay || sy > by) continue;
                // a knot inside takes its handles along (Blender selects the whole triple from the knot)
                uint8_t bits = k == 0 ? (sp->type == CURVE_BEZIER && parts == 1 ? CURVE_SEL_ALL : CURVE_SEL_KNOT) : part_bit(k);
                if (op == CURVE_SELOP_SUB) p->sel &= (uint8_t)~bits;
                else p->sel |= bits;
                n++;
            }
        }
    }
    cu->revision++;
    return n;
}

void curve_select_linked(Curve* cu) {
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        if (!spline_has_selection(sp)) continue;
        for (int i = 0; i < sp->count; i++)
            if (!sp->pts[i].hide) sp->pts[i].sel = sp->type == CURVE_BEZIER ? CURVE_SEL_ALL : CURVE_SEL_KNOT;
    }
    cu->revision++;
}

bool curve_select_linked_pick(Curve* cu, mat4 model, const View3D* v, int display, float mx, float my, float radius,
                              bool deselect) {
    int s = 0, i = 0, part = 0;
    if (!curve_pick(cu, model, v, display, mx, my, radius, &s, &i, &part)) return false;
    CurveSpline* sp = &cu->splines[s];
    for (int k = 0; k < sp->count; k++)
        if (!sp->pts[k].hide) sp->pts[k].sel = deselect ? 0 : (sp->type == CURVE_BEZIER ? CURVE_SEL_ALL : CURVE_SEL_KNOT);
    cu->revision++;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Topology
// ---------------------------------------------------------------------------------------------------------------

static void deselect_spline(CurveSpline* sp) {
    for (int i = 0; i < sp->count; i++) sp->pts[i].sel = 0;
}

static uint8_t full_sel(const CurveSpline* sp) { return sp->type == CURVE_BEZIER ? CURVE_SEL_ALL : CURVE_SEL_KNOT; }

int curve_extrude(Curve* cu) {
    int added = 0, nsp = cu->spline_count;
    for (int s = 0; s < nsp; s++) {
        CurveSpline* sp = &cu->splines[s];
        if (sp->count == 0) continue;
        bool first = curve_point_selected(&sp->pts[0]), last = curve_point_selected(&sp->pts[sp->count - 1]);
        if (!sp->cyclic && (first || last)) {
            if (sp->count == 1) first = false; // one point: extrude after it
            CurvePoint a = sp->pts[0], b = sp->pts[sp->count - 1];
            deselect_spline(sp);
            if (last) {
                b.sel = full_sel(sp);
                if (spline_insert_point(sp, sp->count, &b)) {
                    added++;
                    cu->active_spline = s;
                    cu->active_point = sp->count - 1;
                }
            }
            if (first) {
                a.sel = full_sel(sp);
                if (spline_insert_point(sp, 0, &a)) {
                    added++;
                    if (cu->active_spline == s && cu->active_point >= 0) cu->active_point++;
                    else cu->active_spline = s, cu->active_point = 0;
                }
            }
            continue;
        }
        // selected points inside a spline (or a cyclic one): each becomes a new spline of one point
        for (int i = 0; i < sp->count; i++) {
            if (!curve_point_selected(&sp->pts[i])) continue;
            CurvePoint p = sp->pts[i];
            sp->pts[i].sel = 0;
            CurveSpline* ns = curve_add_spline(cu, sp->type);
            sp = &cu->splines[s]; // the array may have moved
            if (!ns) break;
            CurveSpline keep = *ns;
            *ns = *sp;
            ns->pts = keep.pts;
            ns->count = keep.count;
            ns->cap = keep.cap;
            ns->cyclic = false;
            p.sel = full_sel(ns);
            if (spline_insert_point(ns, 0, &p)) {
                added++;
                cu->active_spline = cu->spline_count - 1;
                cu->active_point = 0;
            }
        }
    }
    if (added) curve_changed(cu);
    return added;
}

bool curve_add_vertex(Curve* cu, vec3 at) {
    // a selected end point of an open spline: the new point follows it
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        if (sp->cyclic || sp->count == 0) continue;
        bool first = curve_point_selected(&sp->pts[0]), last = curve_point_selected(&sp->pts[sp->count - 1]);
        if (!first && !last) continue;
        if (first && last && sp->count > 1) continue; // ambiguous
        int from = last ? sp->count - 1 : 0;
        CurvePoint p = sp->pts[from];
        vec3 d = v3_sub(at, p.co);
        p.co = at;
        p.h1 = v3_add(p.h1, d);
        p.h2 = v3_add(p.h2, d);
        if (sp->type == CURVE_BEZIER && p.ht1 != CV_HANDLE_VECTOR && p.ht2 != CV_HANDLE_VECTOR)
            p.ht1 = p.ht2 = CV_HANDLE_AUTO; // the new knot rounds the curve, as Blender's
        curve_select_all(cu, 1);
        p.sel = full_sel(sp);
        if (!spline_insert_point(sp, last ? sp->count : 0, &p)) return false;
        cu->active_spline = s;
        cu->active_point = last ? sp->count - 1 : 0;
        curve_changed(cu);
        return true;
    }
    // nothing to continue: a new spline of one point, of the active spline's type (Bezier by default)
    int type = cu->active_spline >= 0 && cu->active_spline < cu->spline_count ? cu->splines[cu->active_spline].type : CURVE_BEZIER;
    curve_select_all(cu, 1);
    CurveSpline* sp = curve_add_spline(cu, type);
    if (!sp) return false;
    CurvePoint* p = spline_add_point(sp);
    if (!p) return false;
    p->co = at;
    p->h1 = v3_add(at, v3(-0.5f, 0, 0));
    p->h2 = v3_add(at, v3(0.5f, 0, 0));
    p->sel = full_sel(sp);
    cu->active_spline = cu->spline_count - 1;
    cu->active_point = 0;
    curve_changed(cu);
    return true;
}

int curve_set_handle_type(Curve* cu, int code) {
    int n = 0;
    if (code == CURVE_HANDLE_SET_TOGGLE) { // any selected handle not free: free them all, else align
        int h_new = CV_HANDLE_FREE;
        for (int s = 0; s < cu->spline_count; s++) {
            const CurveSpline* sp = &cu->splines[s];
            if (sp->type != CURVE_BEZIER) continue;
            for (int i = 0; i < sp->count; i++) {
                const CurvePoint* p = &sp->pts[i];
                if (((p->sel & CURVE_SEL_H1) && p->ht1 != CV_HANDLE_FREE) || ((p->sel & CURVE_SEL_H2) && p->ht2 != CV_HANDLE_FREE))
                    h_new = CV_HANDLE_AUTO;
            }
        }
        code = h_new == CV_HANDLE_FREE ? CV_HANDLE_ALIGNED : CV_HANDLE_FREE;
    }
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        if (sp->type != CURVE_BEZIER) continue;
        for (int i = 0; i < sp->count; i++) {
            CurvePoint* p = &sp->pts[i];
            if (!(p->sel & (CURVE_SEL_H1 | CURVE_SEL_H2))) continue;
            if (p->sel & CURVE_SEL_H1) p->ht1 = (uint8_t)code;
            if (p->sel & CURVE_SEL_H2) p->ht2 = (uint8_t)code;
            if ((code == CV_HANDLE_AUTO || code == CV_HANDLE_VECTOR) && p->ht1 != p->ht2) {
                // Blender: mixed auto / aligned don't make sense together
                if (p->ht1 == CV_HANDLE_ALIGNED || p->ht1 == CV_HANDLE_AUTO) p->ht1 = CV_HANDLE_FREE;
                if (p->ht2 == CV_HANDLE_ALIGNED || p->ht2 == CV_HANDLE_AUTO) p->ht2 = CV_HANDLE_FREE;
            }
            n++;
        }
    }
    if (n) curve_changed(cu);
    return n;
}

int curve_toggle_cyclic(Curve* cu) {
    int n = 0;
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        if (!spline_has_selection(sp) || sp->count < 2) continue;
        sp->cyclic = !sp->cyclic;
        n++;
    }
    if (n) curve_changed(cu);
    return n;
}

static void spline_reverse(CurveSpline* sp) {
    for (int i = 0, j = sp->count - 1; i < j; i++, j--) {
        CurvePoint t = sp->pts[i];
        sp->pts[i] = sp->pts[j];
        sp->pts[j] = t;
    }
    for (int i = 0; i < sp->count; i++) { // Blender's BKE_nurb_direction_switch: handles swap, tilt flips
        CurvePoint* p = &sp->pts[i];
        vec3 h = p->h1;
        p->h1 = p->h2;
        p->h2 = h;
        uint8_t t = p->ht1;
        p->ht1 = p->ht2;
        p->ht2 = t;
        uint8_t s1 = (uint8_t)(p->sel & CURVE_SEL_H1), s2 = (uint8_t)(p->sel & CURVE_SEL_H2);
        p->sel = (uint8_t)((p->sel & CURVE_SEL_KNOT) | (s1 ? CURVE_SEL_H2 : 0) | (s2 ? CURVE_SEL_H1 : 0));
        p->tilt = -p->tilt;
    }
}

int curve_switch_direction(Curve* cu) {
    int n = 0;
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        if (!spline_has_selection(sp)) continue;
        spline_reverse(sp);
        n++;
    }
    if (n) curve_changed(cu);
    return n;
}

bool curve_make_segment(Curve* cu, const char** err) {
    int ends[2], end_at[2], found = 0;
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        if (sp->cyclic || sp->count == 0) continue;
        bool a = curve_point_selected(&sp->pts[0]), b = curve_point_selected(&sp->pts[sp->count - 1]);
        if (sp->count > 1 && a && b && found == 0) { // both ends of one spline: close it
            bool others = false;
            for (int t = 0; t < cu->spline_count; t++)
                if (t != s && spline_has_selection(&cu->splines[t])) others = true;
            if (!others) {
                sp->cyclic = true;
                curve_changed(cu);
                return true;
            }
        }
        if (!a && !b) continue;
        if (found == 2) {
            if (err) *err = N_("Selecione as pontas de duas splines");
            return false;
        }
        ends[found] = s;
        end_at[found] = b ? 1 : 0; // 1: its last point
        found++;
    }
    if (found != 2) {
        if (err) *err = N_("Selecione as pontas de duas splines");
        return false;
    }
    CurveSpline *s1 = &cu->splines[ends[0]], *s2 = &cu->splines[ends[1]];
    if (s1->type != s2->type) {
        if (err) *err = N_("As splines precisam ser do mesmo tipo");
        return false;
    }
    if (end_at[0] == 0) spline_reverse(s1); // s1 ends at its selected point
    if (end_at[1] == 1) spline_reverse(s2); // s2 starts at its selected point
    for (int i = 0; i < s2->count; i++)
        if (!spline_insert_point(s1, s1->count, &s2->pts[i])) {
            if (err) *err = N_("Memória insuficiente");
            return false;
        }
    curve_remove_spline(cu, ends[1]);
    cu->active_spline = ends[0] < ends[1] ? ends[0] : ends[0] - 1;
    curve_changed(cu);
    return true;
}

// de Casteljau split of the Bezier segment a -> b at t: the new knot with its handles; a's right and b's left
// handles shortened (the shape stays).
static CurvePoint bezier_split(CurvePoint* a, CurvePoint* b, float t) {
    vec3 p0 = a->co, p1 = a->h2, p2 = b->h1, p3 = b->co;
    vec3 q0 = v3_add(p0, v3_scale(v3_sub(p1, p0), t)), q1 = v3_add(p1, v3_scale(v3_sub(p2, p1), t));
    vec3 q2 = v3_add(p2, v3_scale(v3_sub(p3, p2), t));
    vec3 r0 = v3_add(q0, v3_scale(v3_sub(q1, q0), t)), r1 = v3_add(q1, v3_scale(v3_sub(q2, q1), t));
    vec3 s0 = v3_add(r0, v3_scale(v3_sub(r1, r0), t));
    CurvePoint n = *a;
    n.co = s0;
    n.h1 = r0;
    n.h2 = r1;
    n.tilt = a->tilt + (b->tilt - a->tilt) * t;
    n.radius = a->radius + (b->radius - a->radius) * t;
    a->h2 = q0;
    b->h1 = q2;
    if (a->ht2 == CV_HANDLE_AUTO || a->ht2 == CV_HANDLE_VECTOR) a->ht2 = a->ht2 == CV_HANDLE_AUTO ? CV_HANDLE_AUTO : CV_HANDLE_VECTOR;
    if (n.ht1 != CV_HANDLE_VECTOR || n.ht2 != CV_HANDLE_VECTOR) n.ht1 = n.ht2 = CV_HANDLE_ALIGNED;
    return n;
}

int curve_subdivide(Curve* cu, int cuts) {
    if (cuts < 1) cuts = 1;
    int added = 0;
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        int n = sp->count, segs = sp->cyclic ? n : n - 1;
        for (int seg = segs - 1; seg >= 0; seg--) { // from the end: the indices before stay
            int ia = seg, ib = (seg + 1) % n;
            if (!curve_point_selected(&sp->pts[ia]) || !curve_point_selected(&sp->pts[ib])) continue;
            for (int c = cuts; c >= 1; c--) {
                // the remaining segment ia -> ia+1 is split at the cut's fraction of what is left
                float t = 1.0f / (float)(c + 1);
                CurvePoint* a = &sp->pts[ia];
                CurvePoint* b = &sp->pts[(ia + 1) % sp->count];
                CurvePoint np;
                if (sp->type == CURVE_BEZIER) {
                    np = bezier_split(a, b, t);
                } else {
                    np = *a;
                    np.co = v3_add(a->co, v3_scale(v3_sub(b->co, a->co), t));
                    np.w = a->w + (b->w - a->w) * t;
                    np.tilt = a->tilt + (b->tilt - a->tilt) * t;
                    np.radius = a->radius + (b->radius - a->radius) * t;
                }
                np.sel = full_sel(sp);
                if (!spline_insert_point(sp, ia + 1, &np)) break;
                ia++;
                added++;
            }
        }
    }
    if (added) curve_changed(cu);
    return added;
}

int curve_delete(Curve* cu, int mode) {
    int n = 0;
    for (int s = cu->spline_count - 1; s >= 0; s--) {
        CurveSpline* sp = &cu->splines[s];
        if (mode == CURVE_DELETE_VERTICES) {
            int w = 0;
            for (int i = 0; i < sp->count; i++) {
                if (curve_point_selected(&sp->pts[i])) {
                    n++;
                    continue;
                }
                sp->pts[w++] = sp->pts[i];
            }
            sp->count = w;
            if (sp->count == 0) curve_remove_spline(cu, s);
            else if (sp->count < 3 && sp->cyclic && sp->type != CURVE_BEZIER) sp->cyclic = sp->count > 2;
            continue;
        }
        // segments: those between two selected knots go; the spline splits into the runs left (two points or more)
        int cnt = sp->count, segs = sp->cyclic ? cnt : cnt - 1;
        bool* cut = calloc((size_t)(segs > 0 ? segs : 1), sizeof(bool));
        CurvePoint* run = malloc(sizeof *run * (size_t)(cnt + 1));
        if (!cut || !run) {
            free(cut), free(run);
            continue;
        }
        int ncut = 0, first_cut = -1;
        for (int g = 0; g < segs; g++)
            if (curve_point_selected(&sp->pts[g]) && curve_point_selected(&sp->pts[(g + 1) % cnt])) {
                cut[g] = true;
                ncut++;
                if (first_cut < 0) first_cut = g;
            }
        if (!ncut) {
            free(cut), free(run);
            continue;
        }
        n += ncut;
        CurveSpline tmpl = *sp;
        // walk the points from after the first cut (cyclic) or from the start (open), splitting at each cut
        int start = tmpl.cyclic ? (first_cut + 1) % cnt : 0, steps = tmpl.cyclic ? cnt : cnt - 1;
        int run_len = 0;
        run[run_len++] = tmpl.pts[start];
        for (int k = 0; k < steps; k++) {
            int g = (start + k) % cnt;
            if (!cut[g]) {
                run[run_len++] = tmpl.pts[(g + 1) % cnt];
                if (k < steps - 1) continue;
            }
            if (run_len >= 2) {
                CurveSpline* ns = curve_add_spline(cu, tmpl.type);
                if (ns) {
                    CurvePoint* keep = ns->pts;
                    *ns = tmpl;
                    ns->pts = keep;
                    ns->count = ns->cap = 0;
                    ns->cyclic = false;
                    for (int i = 0; i < run_len; i++) spline_insert_point(ns, ns->count, &run[i]);
                }
            }
            run_len = 0;
            if (k < steps - 1 || cut[g]) run[run_len++] = tmpl.pts[(g + 1) % cnt];
        }
        free(run);
        free(cut);
        curve_remove_spline(cu, s); // the original (its points were copied)
    }
    if (cu->active_spline >= cu->spline_count) cu->active_spline = cu->active_point = -1;
    if (n) curve_changed(cu);
    return n;
}

int curve_set_spline_type(Curve* cu, int type) {
    int n = 0;
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        if (!spline_has_selection(sp) || sp->type == type) continue;
        if (sp->type == CURVE_POLY && type == CURVE_BEZIER) { // vector handles
            for (int i = 0; i < sp->count; i++) {
                CurvePoint* p = &sp->pts[i];
                p->ht1 = p->ht2 = CV_HANDLE_VECTOR;
                p->h1 = p->h2 = p->co;
                p->sel = (p->sel & CURVE_SEL_KNOT) ? CURVE_SEL_ALL : 0;
            }
        } else if (sp->type == CURVE_POLY && type == CURVE_NURBS) {
            sp->order = 4;
            sp->endpoint = sp->bezier = false;
            for (int i = 0; i < sp->count; i++) sp->pts[i].w = 1.0f;
        } else if (sp->type == CURVE_BEZIER) { // to Poly / NURBS: with the handles as points (Poly: vector knots alone)
            int cap = sp->count * 3;
            CurvePoint* np = malloc(sizeof *np * (size_t)(cap ? cap : 1));
            if (!np) continue;
            int k = 0;
            for (int i = 0; i < sp->count; i++) {
                const CurvePoint* p = &sp->pts[i];
                CurvePoint q = *p;
                q.w = 1.0f;
                q.ht1 = q.ht2 = CV_HANDLE_AUTO;
                if (type == CURVE_POLY && p->ht1 == CV_HANDLE_VECTOR && p->ht2 == CV_HANDLE_VECTOR) {
                    q.sel = (p->sel & CURVE_SEL_KNOT) ? CURVE_SEL_KNOT : 0;
                    np[k++] = q;
                } else {
                    const vec3 c[3] = { p->h1, p->co, p->h2 };
                    const uint8_t b[3] = { CURVE_SEL_H1, CURVE_SEL_KNOT, CURVE_SEL_H2 };
                    for (int j = 0; j < 3; j++) {
                        q.co = c[j];
                        q.sel = (p->sel & b[j]) ? CURVE_SEL_KNOT : 0;
                        np[k++] = q;
                    }
                }
            }
            free(sp->pts);
            sp->pts = np;
            sp->count = k;
            sp->cap = cap;
            sp->order = 4;
            if (type == CURVE_NURBS) {
                sp->endpoint = false;
                sp->bezier = true;
            }
        } else if (sp->type == CURVE_NURBS && type == CURVE_POLY) {
            // the points as they are
        } else if (sp->type == CURVE_NURBS && type == CURVE_BEZIER) {
            int nr = sp->count / 3;
            if (nr < 2) continue; // Blender: at least 6 points
            for (int i = 0; i < nr; i++) {
                CurvePoint a = sp->pts[3 * i], b = sp->pts[3 * i + 1], c = sp->pts[3 * i + 2];
                CurvePoint q = c;
                q.h1 = a.co;
                q.co = b.co;
                q.h2 = c.co;
                q.ht1 = q.ht2 = CV_HANDLE_FREE;
                q.sel = (uint8_t)(((a.sel & CURVE_SEL_KNOT) ? CURVE_SEL_H1 : 0) | (b.sel & CURVE_SEL_KNOT) |
                                  ((c.sel & CURVE_SEL_KNOT) ? CURVE_SEL_H2 : 0));
                sp->pts[i] = q;
            }
            sp->count = nr;
        }
        sp->type = (uint8_t)type;
        n++;
    }
    if (n) curve_changed(cu);
    return n;
}

int curve_smooth(Curve* cu) {
    int n = 0;
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        int cnt = sp->count;
        if (cnt < 3) continue;
        vec3* orig = malloc(sizeof *orig * (size_t)cnt);
        if (!orig) continue;
        for (int i = 0; i < cnt; i++) orig[i] = sp->pts[i].co;
        for (int i = 0; i < cnt; i++) {
            CurvePoint* p = &sp->pts[i];
            if (!(p->sel & CURVE_SEL_KNOT)) continue;
            if (!sp->cyclic && (i == 0 || i == cnt - 1)) continue;
            vec3 prev = orig[(i + cnt - 1) % cnt], next = orig[(i + 1) % cnt];
            // Blender's curve.smooth: a sixth of the way to the neighbors' average, the handles move along
            vec3 avg = v3_scale(v3_add(prev, next), 0.5f);
            vec3 d = v3_scale(v3_sub(avg, orig[i]), 1.0f / 6.0f);
            p->co = v3_add(p->co, d);
            p->h1 = v3_add(p->h1, d);
            p->h2 = v3_add(p->h2, d);
            n++;
        }
        free(orig);
    }
    if (n) curve_changed(cu);
    return n;
}

int curve_point_count(const Curve* cu) {
    int n = 0;
    for (int s = 0; s < cu->spline_count; s++) n += cu->splines[s].count;
    return n;
}

void curve_save_values(const Curve* cu, bool radius, float* out) {
    int k = 0;
    for (int s = 0; s < cu->spline_count; s++)
        for (int i = 0; i < cu->splines[s].count; i++) out[k++] = radius ? cu->splines[s].pts[i].radius : cu->splines[s].pts[i].tilt;
}

void curve_apply_tilt(Curve* cu, const float* saved, float delta) {
    int k = 0;
    for (int s = 0; s < cu->spline_count; s++)
        for (int i = 0; i < cu->splines[s].count; i++, k++) {
            CurvePoint* p = &cu->splines[s].pts[i];
            p->tilt = (p->sel & CURVE_SEL_KNOT) ? saved[k] + delta : saved[k];
        }
    cu->revision++;
}

void curve_apply_radius(Curve* cu, const float* saved, float factor) {
    int k = 0;
    for (int s = 0; s < cu->spline_count; s++)
        for (int i = 0; i < cu->splines[s].count; i++, k++) {
            CurvePoint* p = &cu->splines[s].pts[i];
            float r = (p->sel & CURVE_SEL_KNOT) ? saved[k] * factor : saved[k];
            p->radius = r < 0.0f ? 0.0f : r;
        }
    cu->revision++;
}

void curve_handles_test(Curve* cu) {
    for (int s = 0; s < cu->spline_count; s++) {
        CurveSpline* sp = &cu->splines[s];
        if (sp->type != CURVE_BEZIER) continue;
        for (int i = 0; i < sp->count; i++) {
            CurvePoint* p = &sp->pts[i];
            uint8_t f = p->sel & CURVE_SEL_ALL;
            if (f == 0 || f == CURVE_SEL_ALL) continue; // only partial selections
            if (p->ht1 == CV_HANDLE_AUTO || p->ht1 == CV_HANDLE_AUTO_CLAMPED) p->ht1 = CV_HANDLE_ALIGNED;
            if (p->ht2 == CV_HANDLE_AUTO || p->ht2 == CV_HANDLE_AUTO_CLAMPED) p->ht2 = CV_HANDLE_ALIGNED;
            if (p->ht1 == CV_HANDLE_VECTOR && !(f & CURVE_SEL_H1) != !(f & CURVE_SEL_KNOT)) p->ht1 = CV_HANDLE_FREE;
            if (p->ht2 == CV_HANDLE_VECTOR && !(f & CURVE_SEL_H2) != !(f & CURVE_SEL_KNOT)) p->ht2 = CV_HANDLE_FREE;
        }
    }
}

int curve_duplicate(Curve* cu) {
    int made = 0, nsp = cu->spline_count;
    for (int s = 0; s < nsp; s++) {
        int cnt = cu->splines[s].count;
        bool all = cnt > 0;
        for (int i = 0; i < cnt; i++) all &= curve_point_selected(&cu->splines[s].pts[i]);
        // runs of selected points (a cyclic spline wholly selected stays cyclic; a run may wrap around the start)
        int start = 0;
        if (cu->splines[s].cyclic && !all)
            for (int i = 0; i < cnt; i++)
                if (!curve_point_selected(&cu->splines[s].pts[i])) {
                    start = (i + 1) % cnt;
                    break;
                }
        int k = 0;
        while (k < cnt) {
            int i = (start + k) % cnt;
            if (!curve_point_selected(&cu->splines[s].pts[i])) {
                k++;
                continue;
            }
            int len = 0;
            while (k + len < cnt && curve_point_selected(&cu->splines[s].pts[(start + k + len) % cnt])) len++;
            CurveSpline* ns = curve_add_spline(cu, cu->splines[s].type);
            if (!ns) return made;
            const CurveSpline* src = &cu->splines[s];
            CurvePoint* keep = ns->pts;
            *ns = *src;
            ns->pts = keep;
            ns->count = ns->cap = 0;
            ns->cyclic = all && src->cyclic;
            for (int j = 0; j < len; j++) spline_insert_point(ns, ns->count, &cu->splines[s].pts[(start + k + j) % cnt]);
            made++;
            k += len;
        }
    }
    if (!made) return 0;
    for (int s = 0; s < nsp; s++) // the copies are the selection
        for (int i = 0; i < cu->splines[s].count; i++) cu->splines[s].pts[i].sel = 0;
    cu->active_spline = cu->spline_count - 1;
    cu->active_point = 0;
    curve_changed(cu);
    return made;
}
