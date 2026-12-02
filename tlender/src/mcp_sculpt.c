// The pure part of mcp_sculpt.h (MCP fase 2). F8a: the brush list, points to dabs, the report and the mask by geometry.
#include "mcp_sculpt.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// --- Brushes ----------------------------------------------------------------------------------------------------------

bool mcp_sculpt_brush_ok(int type) {
    switch (type) {
    case SB_DRAW: case SB_DRAW_SHARP: case SB_CLAY: case SB_CLAY_STRIPS: case SB_CLAY_THUMB: case SB_LAYER:
    case SB_INFLATE: case SB_BLOB: case SB_CREASE: case SB_SMOOTH: case SB_FLATTEN: case SB_FILL: case SB_SCRAPE:
    case SB_PINCH: case SB_GRAB: case SB_SNAKE_HOOK: case SB_THUMB: case SB_NUDGE: case SB_ELASTIC_DEFORM:
    case SB_MASK: case SB_PAINT: return true;
    default: return false;
    }
}

bool mcp_sculpt_grab_like(int type) {
    return type == SB_GRAB || type == SB_SNAKE_HOOK || type == SB_THUMB || type == SB_NUDGE || type == SB_ELASTIC_DEFORM;
}

// --- The surface point nearest to a point -------------------------------------------------------------------------------

// Ericson's closest point on a triangle, as barycentric weights.
static void closest_bary(vec3 p, vec3 a, vec3 b, vec3 c, float w[3]) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    w[0] = 1.0f, w[1] = w[2] = 0.0f;
    if (d1 <= 0.0f && d2 <= 0.0f) return;
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) {
        w[0] = 0.0f, w[1] = 1.0f;
        return;
    }
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float t = d1 - d3 > 0.0f ? d1 / (d1 - d3) : 0.0f;
        w[0] = 1.0f - t, w[1] = t;
        return;
    }
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) {
        w[0] = 0.0f, w[2] = 1.0f;
        return;
    }
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float t = d2 - d6 > 0.0f ? d2 / (d2 - d6) : 0.0f;
        w[0] = 1.0f - t, w[2] = t;
        return;
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
        float den = (d4 - d3) + (d5 - d6), t = den > 0.0f ? (d4 - d3) / den : 0.0f;
        w[0] = 0.0f, w[1] = 1.0f - t, w[2] = t;
        return;
    }
    float den = va + vb + vc;
    if (!(den > 0.0f)) return; // a triangle without area: a corner
    w[1] = vb / den, w[2] = vc / den, w[0] = 1.0f - w[1] - w[2];
}

static float box_dist2(vec3 p, vec3 mn, vec3 mx) {
    float dx = fmaxf(fmaxf(mn.x - p.x, p.x - mx.x), 0.0f);
    float dy = fmaxf(fmaxf(mn.y - p.y, p.y - mx.y), 0.0f);
    float dz = fmaxf(fmaxf(mn.z - p.z, p.z - mx.z), 0.0f);
    return dx * dx + dy * dy + dz * dz;
}

// The same triangles sculpt_nodes_in_sphere(p, max_dist) would give, walked nearest box first and pruned by the best
// distance, so a large radius on a large mesh stays cheap.
bool mcp_sculpt_snap(const SculptSession* ss, vec3 p, float max_dist, vec3* hit, vec3* normal, uint32_t* tri) {
    if (!ss || !ss->node_count || !(max_dist >= 0.0f)) return false;
    const Mesh* m = ss->m;
    const uint8_t* hide = sculpt_hide(m);
    float best = max_dist * max_dist; // INFINITY stays
    uint32_t best_tri = UINT32_MAX;
    vec3 best_p = v3(0, 0, 0);
    float best_w[3] = { 1, 0, 0 };
    int stack[256], sp = 0;
    stack[sp++] = ss->root;
    while (sp) {
        const SculptNode* nd = &ss->nodes[stack[--sp]];
        if (nd->child < 0 && nd->tri_count == 0) continue;
        if (box_dist2(p, nd->bmin, nd->bmax) > best) continue;
        if (nd->child >= 0) {
            if (sp + 2 > 256) continue;
            const SculptNode *a = &ss->nodes[nd->child], *b = &ss->nodes[nd->child2];
            bool a_first = box_dist2(p, a->bmin, a->bmax) <= box_dist2(p, b->bmin, b->bmax);
            stack[sp++] = a_first ? nd->child2 : nd->child; // the nearer one on top
            stack[sp++] = a_first ? nd->child : nd->child2;
            continue;
        }
        for (uint32_t k = 0; k < nd->tri_count; k++) {
            uint32_t t = nd->tris[k];
            if (ss->tri_dead && ss->tri_dead[t]) continue;
            if (hide && hide[ss->tri_face[t]]) continue;
            vec3 a = m->co[ss->tri[t][0]], b = m->co[ss->tri[t][1]], c = m->co[ss->tri[t][2]];
            float w[3];
            closest_bary(p, a, b, c, w);
            vec3 q = v3_add(v3_add(v3_scale(a, w[0]), v3_scale(b, w[1])), v3_scale(c, w[2]));
            vec3 d = v3_sub(q, p);
            float d2 = v3_dot(d, d);
            if (d2 <= best) {
                best = d2, best_tri = t, best_p = q;
                memcpy(best_w, w, sizeof w);
            }
        }
    }
    if (best_tri == UINT32_MAX) return false;
    vec3 no = v3(0, 0, 0);
    for (int k = 0; k < 3; k++) no = v3_add(no, v3_scale(ss->vnor[ss->tri[best_tri][k]], best_w[k]));
    if (!(v3_len(no) > 1e-6f)) no = ss->tri_nor[best_tri];
    if (!(v3_len(no) > 1e-20f)) no = v3(0, 0, 1);
    if (hit) *hit = best_p;
    if (normal) *normal = v3_norm(no);
    if (tri) *tri = best_tri;
    return true;
}

// --- Points to dabs ---------------------------------------------------------------------------------------------------

// A point on the path: segment seg (from pts[seg - 1] to pts[seg]) at t.
typedef struct PathAt {
    uint32_t seg;
    float t;
} PathAt;

// The places of the dabs along the polyline, every `step`; grab-like also ends on the last point. Fills out (NULL: only
// counts) and returns how many (stops past MCP_SCULPT_MAX_DABS).
static uint32_t path_walk(const vec3* pts, uint32_t n, double step, bool grab_like, PathAt* out) {
    uint32_t count = 1;
    if (out) out[0] = (PathAt){ 0, 0.0f };
    double carry = 0.0; // the length walked since the last dab
    for (uint32_t i = 1; i < n; i++) {
        double len = v3_len(v3_sub(pts[i], pts[i - 1]));
        double total = carry + len;
        double fit = floor(total / step + 1e-5);
        if (!(fit < (double)MCP_SCULPT_MAX_DABS)) return MCP_SCULPT_MAX_DABS + 1;
        for (uint32_t k = 1; k <= (uint32_t)fit; k++) {
            if (count >= MCP_SCULPT_MAX_DABS) return MCP_SCULPT_MAX_DABS + 1;
            double t = len > 0.0 ? (k * step - carry) / len : 1.0;
            if (out) out[count] = (PathAt){ i, (float)(t < 0 ? 0 : t > 1 ? 1 : t) };
            count++;
        }
        carry = total - fit * step;
        if (carry < 0) carry = 0;
    }
    if (grab_like && n > 1 && carry > step * 1e-3) {
        if (count >= MCP_SCULPT_MAX_DABS) return MCP_SCULPT_MAX_DABS + 1;
        if (out) out[count] = (PathAt){ n - 1, 1.0f };
        count++;
    }
    return count;
}

static bool plan_far(const SculptSession* ss, vec3 p, uint32_t index, McpSculptPlan* out) {
    vec3 hit;
    out->far_point = index;
    out->far_dist = mcp_sculpt_snap(ss, p, INFINITY, &hit, NULL, NULL) ? v3_len(v3_sub(hit, p)) : INFINITY;
    mcp_sculpt_plan_free(out);
    return false;
}

bool mcp_sculpt_plan(const SculptSession* ss, const vec3* pts, const float* pressure, uint32_t n, float radius,
                     float spacing, bool grab_like, float detail, McpSculptPlan* out) {
    memset(out, 0, sizeof *out);
    out->far_point = UINT32_MAX;
    if (!ss || !pts || !n || !(radius > 0.0f) || !(spacing > 0.0f)) return false;
    float reach = MCP_SCULPT_SNAP_FACTOR * radius;
    // every point given (grab-like: the one that grabs) is on the surface, also the ones the spacing skips
    vec3 first_hit = v3(0, 0, 0), first_no = v3(0, 0, 1);
    for (uint32_t i = 0; i < (grab_like ? 1u : n); i++) {
        vec3 hit, no;
        if (!mcp_sculpt_snap(ss, pts[i], reach, &hit, &no, NULL)) return plan_far(ss, pts[i], i, out);
        if (!i) first_hit = hit, first_no = no;
    }
    double step = (double)spacing * 2.0 * radius;
    uint32_t count = path_walk(pts, n, step, grab_like, NULL);
    if (count > MCP_SCULPT_MAX_DABS) return false;
    PathAt* at = malloc(sizeof *at * count);
    out->dabs = calloc(count, sizeof *out->dabs);
    if (!at || !out->dabs) {
        free(at);
        mcp_sculpt_plan_free(out);
        return false;
    }
    path_walk(pts, n, step, grab_like, at);
    vec3 last = pts[0], offset = v3_sub(first_hit, pts[0]);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t s = at[i].seg, a = s ? s - 1 : 0;
        vec3 q = s ? v3_add(pts[a], v3_scale(v3_sub(pts[s], pts[a]), at[i].t)) : pts[0];
        SculptDab* d = &out->dabs[i];
        vec3 hit = first_hit, no = first_no;
        if (grab_like) { // the path, carried onto the grabbed point
            d->location = v3_add(q, offset);
            d->delta = v3_sub(q, last);
        } else {
            if (!mcp_sculpt_snap(ss, q, reach, &hit, &no, NULL)) {
                free(at);
                return plan_far(ss, q, s, out);
            }
            d->location = hit;
            d->delta = i ? v3_sub(hit, out->dabs[i - 1].location) : v3(0, 0, 0);
        }
        last = q;
        d->normal = no;
        d->view_dir = v3_scale(no, -1.0f);
        d->radius = radius;
        d->pressure = pressure ? pressure[a] + (pressure[s] - pressure[a]) * at[i].t : 1.0f;
        d->pixel_size = radius / 50.0f;
        d->detail = detail;
    }
    free(at);
    out->count = count;
    return true;
}

void mcp_sculpt_plan_free(McpSculptPlan* p) {
    free(p->dabs);
    p->dabs = NULL;
    p->count = 0;
}

// --- What a call did ----------------------------------------------------------------------------------------------------

void mcp_sculpt_report(const Mesh* m, const vec3* before, uint32_t vert_count, McpSculptReport* rep) {
    uint32_t dabs = rep->dabs;
    memset(rep, 0, sizeof *rep);
    rep->dabs = dabs;
    uint32_t n = m->vert_count < vert_count ? m->vert_count : vert_count;
    for (uint32_t v = 0; v < n; v++) {
        float d = v3_len(v3_sub(m->co[v], before[v]));
        if (d <= MCP_SCULPT_MOVED_EPS) continue;
        rep->moved++;
        if (d > rep->max_move) rep->max_move = d, rep->max_at = m->co[v];
    }
    for (uint32_t v = 0; v < m->vert_count; v++) {
        rep->bmin = v ? v3_min(rep->bmin, m->co[v]) : m->co[v];
        rep->bmax = v ? v3_max(rep->bmax, m->co[v]) : m->co[v];
    }
}

// --- Mask ---------------------------------------------------------------------------------------------------------------

static float mask_mix(float old, float w, int mode) {
    if (mode == MCP_MASK_ADD) return fmaxf(old, w);
    if (mode == MCP_MASK_SUBTRACT) return fminf(old, 1.0f - w);
    return w;
}

// Writes the vertex's new mask; the array is made at the first real change (a call that changes nothing makes none).
static bool mask_put(Mesh* m, float** mask, uint32_t v, float w, int mode, uint32_t* changed) {
    float old = *mask ? (*mask)[v] : 0.0f;
    float now = clampf(mask_mix(old, clampf(w, 0.0f, 1.0f), mode), 0.0f, 1.0f);
    if (now == old) return true;
    if (!*mask && !(*mask = sculpt_mask_ensure(m))) return false;
    (*mask)[v] = now;
    (*changed)++;
    return true;
}

uint32_t mcp_mask_sphere(Mesh* m, vec3 center, float radius, float value, float hardness, int mode) {
    SculptBrush b;
    sculpt_brush_defaults(&b, SB_MASK);
    b.curve = SCURVE_SMOOTH;
    b.hardness = clampf(hardness, 0.0f, 1.0f);
    float* mask = sculpt_mask(m);
    uint32_t changed = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float d = v3_len(v3_sub(m->co[v], center));
        if (!(d < radius)) continue;
        if (!mask_put(m, &mask, v, value * sculpt_curve_strength(&b, d, radius), mode, &changed)) break;
    }
    if (changed && m->sd) m->sd->revision++;
    return changed;
}

uint32_t mcp_mask_verts(Mesh* m, const uint32_t* verts, uint32_t n, const float* values, float value, int mode) {
    float* mask = sculpt_mask(m);
    uint32_t changed = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (verts[i] >= m->vert_count) continue;
        if (!mask_put(m, &mask, verts[i], values ? values[i] : value, mode, &changed)) break;
    }
    if (changed && m->sd) m->sd->revision++;
    return changed;
}
