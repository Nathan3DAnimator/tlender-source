// Bevel (mesh_ops.h): Blender's bmesh_bevel, rebuilt from its behavior. Each vertex touching a beveled edge (or each
// selected vertex in vertex mode) becomes a ring of boundary vertices around it, made where the offset lines of the
// beveled edges meet in the faces or slide along the unbeveled edges between them; each beveled edge becomes a strip
// of `segments` quads along superellipse profiles between its boundary vertices; the hole left at the vertex is filled
// by a polygon, a triangle fan or, with more segments, a grid (Blender's "Grid Fill" vertex mesh: a cube-like corner
// is a superellipsoid octant, others a cubic subdivision of a 2-segment control mesh). The faces around keep their
// attributes; the new faces take those of their neighbors.
#include "mesh_ops.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_ops_util.h"
#include "mesh_topo.h"

#define BEVEL_EPSILON 1e-6f
#define BEVEL_EPSILON_SQ 1e-12f
#define BEVEL_EPSILON_BIG 1e-4f
#define BEVEL_EPSILON_ANG (2.0f * TL_PI / 180.0f)
#define BEVEL_SMALL_ANG (10.0f * TL_PI / 180.0f)
#define BEVEL_GOOD_ANGLE 0.1f

#define PRO_SQUARE_R 1e4f
#define PRO_CIRCLE_R 2.0f
#define PRO_LINE_R 1.0f
#define PRO_SQUARE_IN_R 0.0f

typedef enum MeshKind { M_NONE = 0, M_POLY, M_ADJ, M_TRI_FAN } MeshKind;

void bevel_params_default(BevelParams* p) {
    memset(p, 0, sizeof *p);
    p->offset_type = BEVEL_OFFSET;
    p->offset = 0.0f;
    p->offset_pct = 0.0f;
    p->segments = 1;
    p->profile = 0.5f;
    p->clamp_overlap = false;
    p->loop_slide = true;
    p->material = -1;
    p->miter_outer = p->miter_inner = BEVEL_MITER_SHARP;
    p->spread = 0.1f;
}

// ---------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------

typedef struct Profile {
    float super_r;
    vec3 start, middle, end;
    vec3 plane_co, plane_no, proj_dir;
} Profile;

typedef struct BndV {
    vec3 co;
    int efirst, elast, ebev, eon; // edge halves of the vertex (-1)
    float sinratio;
    Profile pro;
} BndV;

typedef struct EHalf {
    uint32_t e, other;    // mesh edge, its other vertex
    uint32_t fprev, fnext; // faces before / after it in CCW order (MT_NONE)
    bool is_bev;
    float off_l_spec, off_r_spec, off_l, off_r;
    int leftv, rightv;    // boundary vertices
} EHalf;

typedef struct BVert {
    uint32_t v;
    int ecount, selcount;
    EHalf* e;
    BndV* b;
    int bcount;
    int kind;   // MeshKind
    bool weld;  // two boundary vertices whose two profiles are one
    vec3 no;    // vertex normal
} BVert;

typedef struct ProfileSpacing {
    int seg, seg_2;
    double *xvals, *yvals, *xvals_2, *yvals_2;
    float fullness;
    float flat;       // BevelParams.flat: the points pulled toward the straight chord
} ProfileSpacing;

typedef struct Bevel {
    Mesh* m;
    const BevelParams* p;
    MeshTopo t;
    vec3* fno;        // face normals
    vec3* vno;        // vertex normals
    uint8_t* ebev;    // per edge: beveled
    int32_t* bv_of;   // per vertex: its BVert, -1
    BVert* bv;
    int bv_count;
    int seg;
    float offset;     // the amount after clamping (Percent: the percentage)
    float super_r;
    ProfileSpacing sp;
} Bevel;

// A vertex mesh: n sides, each a (ns/2 + 1) x (ns + 1) grid of positions (and output vertex ids), shared between
// neighbor sides (canon): side i's k axis runs along profile i (from boundary vertex i to i + 1), its j axis inwards
// along profile i - 1 backwards.
typedef struct VMesh {
    int n, ns;
    vec3* co;
    int32_t* id;
    const Profile* const* pro; // profile of each side (from the boundary vertex)
} VMesh;

static inline int vm_index(const VMesh* vm, int i, int j, int k) {
    return (i * (vm->ns / 2 + 1) + j) * (vm->ns + 1) + k;
}
static void vm_canon(const VMesh* vm, int* i, int* j, int* k) {
    int n = vm->n, ns = vm->ns, ns2 = ns / 2, odd = ns % 2;
    if (!odd && *j == ns2 && *k == ns2) {
        *i = 0;
    } else if (*j <= ns2 - 1 + odd && *k <= ns2) {
        // canonical already
    } else if (*k <= ns2) {
        int i2 = (*i + n - 1) % n, j2 = *k, k2 = ns - *j;
        *i = i2;
        *j = j2;
        *k = k2;
    } else {
        int i2 = (*i + 1) % n, j2 = ns - *k, k2 = *j;
        *i = i2;
        *j = j2;
        *k = k2;
    }
}
static inline vec3* vm_co(VMesh* vm, int i, int j, int k) { return &vm->co[vm_index(vm, i, j, k)]; }
static inline vec3* vm_canon_co(VMesh* vm, int i, int j, int k) {
    vm_canon(vm, &i, &j, &k);
    return &vm->co[vm_index(vm, i, j, k)];
}
static inline int32_t* vm_canon_id(VMesh* vm, int i, int j, int k) {
    vm_canon(vm, &i, &j, &k);
    return &vm->id[vm_index(vm, i, j, k)];
}

static bool vm_alloc(VMesh* vm, int n, int ns, const Profile* const* pro) {
    vm->n = n;
    vm->ns = ns;
    vm->pro = pro;
    size_t cnt = (size_t)n * (ns / 2 + 1) * (ns + 1);
    vm->co = calloc(cnt, sizeof *vm->co);
    vm->id = malloc(sizeof *vm->id * cnt);
    if (!vm->co || !vm->id) return false;
    for (size_t i = 0; i < cnt; i++) vm->id[i] = -1;
    return true;
}
static void vm_free(VMesh* vm) {
    free(vm->co);
    free(vm->id);
    memset(vm, 0, sizeof *vm);
}
static void vm_copy_equiv(VMesh* vm) {
    int ns2 = vm->ns / 2;
    for (int i = 0; i < vm->n; i++)
        for (int j = 0; j <= ns2; j++)
            for (int k = 0; k <= vm->ns; k++) {
                int ci = i, cj = j, ck = k;
                vm_canon(vm, &ci, &cj, &ck);
                if (ci != i || cj != j || ck != k) *vm_co(vm, i, j, k) = *vm_co(vm, ci, cj, ck);
            }
}

// ---------------------------------------------------------------------------
// Profile spacing (find_even_superellipse_chords)
// ---------------------------------------------------------------------------

static double superellipse_co(double x, float r, bool rbig) {
    if (rbig) return pow(1.0 - pow(x, r), 1.0 / r);
    return 1.0 - pow(1.0 - pow(1.0 - x, r), 1.0 / r);
}

static double find_superellipse_chord_endpoint(double x0, double dtarget, float r, bool rbig) {
    double y0 = superellipse_co(x0, r, rbig);
    const double tol = 1e-13;
    double xmin = x0 + 0.70710678118654752 * dtarget;
    if (xmin > 1.0) xmin = 1.0;
    double xmax = x0 + dtarget;
    if (xmax > 1.0) xmax = 1.0;
    double ymin = superellipse_co(xmin, r, rbig), ymax = superellipse_co(xmax, r, rbig);
    double dmaxerr = sqrt((xmax - x0) * (xmax - x0) + (ymax - y0) * (ymax - y0)) - dtarget;
    double dminerr = sqrt((xmin - x0) * (xmin - x0) + (ymin - y0) * (ymin - y0)) - dtarget;
    double xnew = xmax - dmaxerr * (xmax - xmin) / (dmaxerr - dminerr);
    bool lastupdated_upper = true;
    for (int iter = 0; iter < 10; iter++) {
        double ynew = superellipse_co(xnew, r, rbig);
        double dnewerr = sqrt((xnew - x0) * (xnew - x0) + (ynew - y0) * (ynew - y0)) - dtarget;
        if (fabs(dnewerr) < tol) break;
        if (dnewerr < 0) {
            xmin = xnew;
            ymin = ynew;
            dminerr = dnewerr;
            if (!lastupdated_upper) xnew = (dmaxerr / 2 * xmin - dminerr * xmax) / (dmaxerr / 2 - dminerr);
            else xnew = xmax - dmaxerr * (xmax - xmin) / (dmaxerr - dminerr);
            lastupdated_upper = false;
        } else {
            xmax = xnew;
            ymax = ynew;
            dmaxerr = dnewerr;
            if (lastupdated_upper) xnew = (dmaxerr * xmin - dminerr / 2 * xmax) / (dmaxerr - dminerr / 2);
            else xnew = xmax - dmaxerr * (xmax - xmin) / (dmaxerr - dminerr);
            lastupdated_upper = true;
        }
    }
    (void)ymin;
    (void)ymax;
    return xnew;
}

static void find_even_superellipse_chords_general(int seg, float r, double* xvals, double* yvals) {
    int imax = (seg + 1) / 2 - 1;
    bool seg_odd = seg % 2;
    bool rbig = r > 1.0f;
    double mx = rbig ? pow(0.5, 1.0 / r) : 1.0 - pow(0.5, 1.0 / r);
    for (int i = 0; i <= imax; i++) {
        xvals[i] = i * mx / seg * 2;
        yvals[i] = superellipse_co(xvals[i], r, rbig);
    }
    yvals[0] = 1;
    for (int iter = 0; iter < 10; iter++) {
        double sum = 0.0, dmin = 2.0, dmax = 0.0;
        for (int i = 0; i < imax; i++) {
            double d = sqrt((xvals[i + 1] - xvals[i]) * (xvals[i + 1] - xvals[i]) +
                            (yvals[i + 1] - yvals[i]) * (yvals[i + 1] - yvals[i]));
            sum += d;
            if (d > dmax) dmax = d;
            if (d < dmin) dmin = d;
        }
        double sumdist;
        if (seg_odd) {
            double d = 0.70710678118654752 * (yvals[imax] - xvals[imax]);
            sum += d;
            if (d > dmax) dmax = d;
            if (d < dmin) dmin = d;
            sumdist = imax + 0.5;
        } else {
            double d = sqrt((xvals[imax] - mx) * (xvals[imax] - mx) + (yvals[imax] - mx) * (yvals[imax] - mx));
            sum += d;
            if (d > dmax) dmax = d;
            if (d < dmin) dmin = d;
            sumdist = imax + 1.0;
        }
        double davg = sum / sumdist;
        if ((davg - dmin > dmax - davg ? davg - dmin : dmax - davg) <= 1e-7) break;
        for (int i = 1; i <= imax; i++) {
            xvals[i] = find_superellipse_chord_endpoint(xvals[i - 1], davg, r, rbig);
            yvals[i] = superellipse_co(xvals[i], r, rbig);
        }
    }
    if (!seg_odd) {
        xvals[imax + 1] = mx;
        yvals[imax + 1] = mx;
    }
    for (int i = imax + 1; i <= seg; i++) {
        yvals[i] = xvals[seg - i];
        xvals[i] = yvals[seg - i];
    }
    if (!rbig)
        for (int i = 0; i <= seg; i++) {
            double tmp = xvals[i];
            xvals[i] = 1.0 - yvals[i];
            yvals[i] = 1.0 - tmp;
        }
}

static void find_even_superellipse_chords(int n, float r, double* xvals, double* yvals) {
    if (r == PRO_LINE_R) {
        for (int i = 0; i <= n; i++) {
            xvals[i] = (double)i / n;
            yvals[i] = 1.0 - (double)i / n;
        }
        return;
    }
    if (r == PRO_CIRCLE_R) {
        double temp = 1.5707963267948966 / n;
        for (int i = 0; i <= n; i++) {
            xvals[i] = sin(i * temp);
            yvals[i] = cos(i * temp);
        }
        return;
    }
    if (r == PRO_SQUARE_R || r == PRO_SQUARE_IN_R) {
        // even steps along the L path (0,1)-(1,1)-(1,0), or (0,1)-(0,0)-(1,0) for the inward square
        for (int i = 0; i <= n; i++) {
            double s = 2.0 * i / n;
            if (r == PRO_SQUARE_R) {
                xvals[i] = s <= 1.0 ? s : 1.0;
                yvals[i] = s <= 1.0 ? 1.0 : 2.0 - s;
            } else {
                xvals[i] = s <= 1.0 ? 0.0 : s - 1.0;
                yvals[i] = s <= 1.0 ? 1.0 - s : 0.0;
            }
        }
        return;
    }
    find_even_superellipse_chords_general(n, r, xvals, yvals);
}

static float find_profile_fullness(float super_r, float profile, int nseg) {
    static const float circle_fullness[11] = { 0.0f,   0.559f, 0.642f, 0.551f, 0.646f, 0.624f,
                                               0.646f, 0.619f, 0.647f, 0.639f, 0.647f };
    if (super_r == PRO_LINE_R) return 0.0f;
    if (super_r == PRO_CIRCLE_R && nseg > 0 && nseg <= 11) return circle_fullness[nseg - 1];
    if (nseg % 2 == 0) return 2.4506f * profile - 0.00000300f * nseg - 0.6266f;
    return 2.3635f * profile + 0.000152f * nseg - 0.6060f;
}

static bool spacing_init(ProfileSpacing* sp, int seg, float r, float profile) {
    memset(sp, 0, sizeof *sp);
    sp->seg = seg;
    int s2 = 1;
    while (s2 < seg) s2 *= 2;
    sp->seg_2 = s2 < 4 ? 4 : s2;
    sp->xvals = malloc(sizeof(double) * (size_t)(seg + 1));
    sp->yvals = malloc(sizeof(double) * (size_t)(seg + 1));
    sp->xvals_2 = malloc(sizeof(double) * (size_t)(sp->seg_2 + 1));
    sp->yvals_2 = malloc(sizeof(double) * (size_t)(sp->seg_2 + 1));
    if (!sp->xvals || !sp->yvals || !sp->xvals_2 || !sp->yvals_2) return false;
    find_even_superellipse_chords(seg, r, sp->xvals, sp->yvals);
    find_even_superellipse_chords(sp->seg_2, r, sp->xvals_2, sp->yvals_2);
    sp->fullness = find_profile_fullness(r, profile, seg);
    return true;
}

static void spacing_free(ProfileSpacing* sp) {
    free(sp->xvals);
    free(sp->yvals);
    free(sp->xvals_2);
    free(sp->yvals_2);
    memset(sp, 0, sizeof *sp);
}

// make_unit_square_map: (0,1) -> va, (1,1) -> vmid, (1,0) -> vb in the parallelogram of the three
static bool unit_square_map(vec3 va, vec3 vmid, vec3 vb, vec3* o, vec3* ax, vec3* ay) {
    vec3 va_vmid = v3_sub(vmid, va), vb_vmid = v3_sub(vmid, vb);
    if (mo_is_zero(va_vmid) || mo_is_zero(vb_vmid)) return false;
    if (fabsf(mo_angle(va_vmid, vb_vmid) - TL_PI) <= BEVEL_EPSILON_ANG) return false;
    *o = v3_sub(va, vb_vmid);
    *ax = v3_sub(vmid, va);
    *ay = v3_sub(vmid, vb);
    return true;
}

// get_profile_point: point k of nseg along the profile (nseg is the bevel's segments or a power of 2 up to seg_2)
static vec3 profile_point(const ProfileSpacing* sp, const Profile* pro, int k, int nseg) {
    if (k <= 0) return pro->start;
    if (k >= nseg) return pro->end;
    if (sp->seg == 1) return k == 0 ? pro->start : pro->end;
    double x, y;
    if (nseg == sp->seg) {
        x = sp->xvals[k];
        y = sp->yvals[k];
    } else {
        int sub = sp->seg_2 / nseg;
        x = sp->xvals_2[k * sub];
        y = sp->yvals_2[k * sub];
    }
    vec3 co;
    vec3 o, ax, ay;
    if (pro->super_r == PRO_LINE_R || !unit_square_map(pro->start, pro->middle, pro->end, &o, &ax, &ay)) {
        co = mo_lerp(pro->start, pro->end, (float)k / (float)nseg);
    } else {
        co = v3_add(o, v3_add(v3_scale(ax, (float)x), v3_scale(ay, (float)y)));
    }
    if (!mo_is_zero(pro->proj_dir)) {
        vec3 hit;
        if (mo_isect_line_plane(co, v3_add(co, pro->proj_dir), pro->plane_co, pro->plane_no, &hit)) co = hit;
    }
    if (sp->flat > 0.0f) co = mo_lerp(co, mo_lerp(pro->start, pro->end, (float)k / (float)nseg), sp->flat);
    return co;
}

// ---------------------------------------------------------------------------
// Geometry helpers on edge halves
// ---------------------------------------------------------------------------

static inline vec3 vco(const Bevel* bp, uint32_t v) { return bp->m->co[v]; }
static inline float edge_len(const Bevel* bp, uint32_t e) {
    return mo_dist(vco(bp, bp->m->edges[e][0]), vco(bp, bp->m->edges[e][1]));
}

// the dihedral angle inside the edge (pi minus the angle between the face normals)
static float edge_face_angle(const Bevel* bp, const EHalf* e) {
    if (e->fprev != MT_NONE && e->fnext != MT_NONE)
        return TL_PI - mo_angle_normalized(bp->fno[e->fprev], bp->fno[e->fnext]);
    return 0.0f;
}

static vec3 slide_dist(const Bevel* bp, const EHalf* e, uint32_t v, float d) {
    vec3 dir = v3_sub(vco(bp, v), vco(bp, e->other));
    float len = mo_normalize(&dir);
    if (d > len) d = len - (float)(50.0 * 1e-6);
    return mo_madd(vco(bp, v), dir, -d);
}

static vec3 offset_in_plane(const Bevel* bp, const EHalf* e, uint32_t v, const vec3* plane_no, bool left) {
    vec3 dir = v3_sub(vco(bp, e->other), vco(bp, v));
    mo_normalize(&dir);
    vec3 no;
    if (plane_no) no = *plane_no;
    else no = fabsf(dir.x) < fabsf(dir.y) ? v3(1, 0, 0) : v3(0, 1, 0);
    vec3 fdir = left ? v3_cross(dir, no) : v3_cross(no, dir);
    mo_normalize(&fdir);
    return mo_madd(vco(bp, v), fdir, left ? e->off_l : e->off_r);
}

static bool is_outside_edge(const Bevel* bp, const EHalf* e, uint32_t v, vec3 co, uint32_t* closer_v) {
    vec3 a = vco(bp, v), b = vco(bp, e->other);
    vec3 d = v3_sub(b, a);
    float l = v3_dot(d, d);
    if (l < BEVEL_EPSILON_SQ) {
        *closer_v = v;
        return false;
    }
    float t = v3_dot(v3_sub(co, a), d) / l;
    if (t < 0.0f) {
        *closer_v = v;
        return true;
    }
    if (t > 1.0f) {
        *closer_v = e->other;
        return true;
    }
    return false;
}

static bool point_between_edges(const Bevel* bp, vec3 co, uint32_t v, uint32_t f, const EHalf* e1, const EHalf* e2) {
    vec3 dir1 = v3_sub(vco(bp, e1->other), vco(bp, v)), dir2 = v3_sub(vco(bp, e2->other), vco(bp, v));
    vec3 dirco = v3_sub(co, vco(bp, v));
    mo_normalize(&dir1);
    mo_normalize(&dir2);
    mo_normalize(&dirco);
    float ang11 = mo_angle_normalized(dir1, dir2), ang1co = mo_angle_normalized(dir1, dirco);
    if (v3_dot(v3_cross(dir1, dir2), bp->fno[f]) < 0.0f) ang11 = 2.0f * TL_PI - ang11;
    if (v3_dot(v3_cross(dir1, dirco), bp->fno[f]) < 0.0f) ang1co = 2.0f * TL_PI - ang1co;
    return ang11 - ang1co > -BEVEL_EPSILON_ANG;
}

// offset_meet: where the offset lines of e1 (right side) and e2 (left side), e1 before e2 in CCW order, meet
static vec3 offset_meet(const Bevel* bp, const BVert* bv, int i1, int i2, uint32_t f, bool edges_between, int i_in_plane) {
    const EHalf* e1 = &bv->e[i1];
    const EHalf* e2 = &bv->e[i2];
    uint32_t v = bv->v;
    vec3 vc = vco(bp, v);
    vec3 dir1 = v3_sub(vc, vco(bp, e1->other)), dir2 = v3_sub(vco(bp, e2->other), vc);
    vec3 dir1n = v3(0, 0, 0), dir2p = v3(0, 0, 0);
    if (edges_between) {
        const EHalf* e1next = &bv->e[(i1 + 1) % bv->ecount];
        const EHalf* e2prev = &bv->e[(i2 + bv->ecount - 1) % bv->ecount];
        dir1n = v3_sub(vco(bp, e1next->other), vc);
        dir2p = v3_sub(vc, vco(bp, e2prev->other));
    }
    float ang = mo_angle(dir1, dir2);
    vec3 meetco;
    if (ang < BEVEL_EPSILON_ANG) {
        vec3 norm_v;
        if (f != MT_NONE) {
            norm_v = bp->fno[f];
        } else {
            int fcount = 0;
            norm_v = v3(0, 0, 0);
            for (int k = i1; k != i2; k = (k + 1) % bv->ecount)
                if (bv->e[k].fnext != MT_NONE) {
                    norm_v = v3_add(norm_v, bp->fno[bv->e[k].fnext]);
                    fcount++;
                }
            if (fcount == 0) norm_v = bv->no;
            else norm_v = v3_scale(norm_v, 1.0f / (float)fcount);
        }
        vec3 d12 = v3_add(dir1, dir2);
        vec3 norm_perp1 = v3_cross(d12, norm_v);
        mo_normalize(&norm_perp1);
        float d = e1->off_r > e2->off_l ? e1->off_r : e2->off_l;
        d = d / cosf(ang / 2.0f);
        meetco = mo_madd(vc, norm_perp1, d);
    } else if (fabsf(ang - TL_PI) < BEVEL_EPSILON_ANG) {
        float d = e1->off_r > e2->off_l ? e1->off_r : e2->off_l;
        meetco = slide_dist(bp, e2, v, d);
    } else {
        vec3 norm_v1, norm_v2;
        if (f != MT_NONE && ang < BEVEL_SMALL_ANG) {
            norm_v1 = norm_v2 = bp->fno[f];
        } else if (!edges_between) {
            norm_v1 = v3_cross(dir2, dir1);
            mo_normalize(&norm_v1);
            if (v3_dot(norm_v1, f != MT_NONE ? bp->fno[f] : bv->no) < 0.0f) norm_v1 = v3_scale(norm_v1, -1.0f);
            norm_v2 = norm_v1;
        } else {
            norm_v1 = v3_cross(dir1n, dir1);
            mo_normalize(&norm_v1);
            uint32_t ff = e1->fnext;
            if (v3_dot(norm_v1, ff != MT_NONE ? bp->fno[ff] : bv->no) < 0.0f) norm_v1 = v3_scale(norm_v1, -1.0f);
            norm_v2 = v3_cross(dir2, dir2p);
            mo_normalize(&norm_v2);
            ff = e2->fprev;
            if (v3_dot(norm_v2, ff != MT_NONE ? bp->fno[ff] : bv->no) < 0.0f) norm_v2 = v3_scale(norm_v2, -1.0f);
        }
        vec3 norm_perp1 = v3_cross(dir1, norm_v1), norm_perp2 = v3_cross(dir2, norm_v2);
        mo_normalize(&norm_perp1);
        mo_normalize(&norm_perp2);
        vec3 off1a = mo_madd(vc, norm_perp1, e1->off_r), off1b = v3_add(off1a, dir1);
        vec3 off2a = mo_madd(vc, norm_perp2, e2->off_l), off2b = v3_add(off2a, dir2);
        vec3 isect2;
        int kind = mo_isect_line_line(off1a, off1b, off2a, off2b, &meetco, &isect2);
        if (kind == 0) {
            meetco = off1a;
        } else {
            uint32_t closer_v;
            if (e1->off_r == 0.0f && is_outside_edge(bp, e1, v, meetco, &closer_v)) meetco = vco(bp, closer_v);
            if (e2->off_l == 0.0f && is_outside_edge(bp, e2, v, meetco, &closer_v)) meetco = vco(bp, closer_v);
            if (edges_between && e1->off_r > 0.0f && e2->off_l > 0.0f) {
                if (kind == 2) meetco = mo_mid(meetco, isect2);
                for (int k = i1; k != i2; k = (k + 1) % bv->ecount) {
                    uint32_t fn = bv->e[k].fnext;
                    if (fn == MT_NONE) continue;
                    vec3 dropco = mo_closest_to_plane(meetco, vc, bp->fno[fn]);
                    if (i_in_plane >= 0 && bv->e[i_in_plane].fnext != MT_NONE) {
                        float a = mo_angle_normalized(bp->fno[fn], bp->fno[bv->e[i_in_plane].fnext]);
                        if (fabsf(a) < BEVEL_SMALL_ANG || fabsf(a - TL_PI) < BEVEL_SMALL_ANG) continue;
                    }
                    if (point_between_edges(bp, dropco, v, fn, &bv->e[k], &bv->e[(k + 1) % bv->ecount])) {
                        meetco = dropco;
                        break;
                    }
                }
            }
        }
    }
    return meetco;
}

// offset_meet_edge: the meet point of e1's offset line with e2 (placed on e2's line), viewed from the vertex normal;
// false when the angle is too small, reflex or straight
static bool offset_meet_edge(const Bevel* bp, const BVert* bv, const EHalf* e1, const EHalf* e2, vec3* meetco, float* r_angle) {
    vec3 vc = vco(bp, bv->v);
    vec3 dir1 = v3_sub(vco(bp, e1->other), vc), dir2 = v3_sub(vco(bp, e2->other), vc);
    mo_normalize(&dir1);
    mo_normalize(&dir2);
    float ang = mo_angle_normalized(dir1, dir2);
    if (fabsf(ang) < BEVEL_GOOD_ANGLE) {
        if (r_angle) *r_angle = 0.0f;
        return false;
    }
    vec3 fno = v3_cross(dir1, dir2);
    if (v3_dot(fno, bv->no) < 0.0f) {
        ang = 2.0f * TL_PI - ang;
        if (r_angle) *r_angle = ang;
        return false;
    }
    if (r_angle) *r_angle = ang;
    if (fabsf(ang - TL_PI) < BEVEL_GOOD_ANGLE) return false;
    float sinang = sinf(ang);
    *meetco = vc;
    if (e1->off_r == 0.0f) *meetco = mo_madd(*meetco, dir1, e2->off_l / sinang);
    else *meetco = mo_madd(*meetco, dir2, e1->off_r / sinang);
    return true;
}

static bool good_offset_on_edge_between(const Bevel* bp, const BVert* bv, int i1, int i2, int imid) {
    vec3 meet;
    float ang;
    return offset_meet_edge(bp, bv, &bv->e[i1], &bv->e[imid], &meet, &ang) &&
           offset_meet_edge(bp, bv, &bv->e[imid], &bv->e[i2], &meet, &ang);
}

static bool offset_on_edge_between(const Bevel* bp, const BVert* bv, int i1, int i2, int imid, vec3* meetco, float* r_sinratio) {
    const EHalf *e1 = &bv->e[i1], *e2 = &bv->e[i2], *emid = &bv->e[imid];
    vec3 meet1 = v3(0, 0, 0), meet2 = v3(0, 0, 0);
    float ang1 = 0.0f, ang2 = 0.0f;
    bool ok1 = offset_meet_edge(bp, bv, e1, emid, &meet1, &ang1);
    bool ok2 = offset_meet_edge(bp, bv, emid, e2, &meet2, &ang2);
    int ot = bp->p->offset_type;
    if (ot == BEVEL_PERCENT || ot == BEVEL_ABSOLUTE) {
        vec3 a = vco(bp, bv->v), b = vco(bp, emid->other);
        if (ot == BEVEL_PERCENT) {
            *meetco = mo_lerp(a, b, bp->offset / 100.0f);
        } else {
            vec3 dir = v3_sub(b, a);
            mo_normalize(&dir);
            *meetco = mo_madd(a, dir, bp->offset);
        }
        if (r_sinratio) *r_sinratio = ang1 == 0.0f ? 1.0f : sinf(ang2) / sinf(ang1);
        return true;
    }
    bool ret = false;
    if (ok1 && ok2) {
        *meetco = mo_mid(meet1, meet2);
        if (r_sinratio) *r_sinratio = ang1 == 0.0f ? 1.0f : sinf(ang2) / sinf(ang1);
        ret = true;
    } else if (ok1) {
        *meetco = meet1;
    } else if (ok2) {
        *meetco = meet2;
    } else {
        *meetco = slide_dist(bp, emid, bv->v, e1->off_r);
    }
    return ret;
}

static bool eh_on_plane(const Bevel* bp, const EHalf* e) {
    if (e->fprev != MT_NONE && e->fnext != MT_NONE) {
        float dot = v3_dot(bp->fno[e->fprev], bp->fno[e->fnext]);
        if (fabsf(dot) <= BEVEL_EPSILON_BIG || fabsf(dot - 1.0f) <= BEVEL_EPSILON_BIG) return true;
    }
    return false;
}

// project_to_edge: the point of edge e's line closest to the line a-b
static vec3 project_to_edge(const Bevel* bp, uint32_t e, vec3 a, vec3 b) {
    vec3 p0 = vco(bp, bp->m->edges[e][0]), p1 = vco(bp, bp->m->edges[e][1]);
    vec3 r1, r2;
    if (!mo_isect_line_line(p0, p1, a, b, &r1, &r2)) return p0;
    return r1;
}

static bool nearly_parallel(vec3 d1, vec3 d2) {
    float ang = mo_angle(d1, d2);
    return fabsf(ang) < BEVEL_EPSILON_ANG || fabsf(ang - TL_PI) < BEVEL_EPSILON_ANG;
}

// ---------------------------------------------------------------------------
// Boundary
// ---------------------------------------------------------------------------

static int add_bound(BVert* bv, vec3 co) {
    BndV* b = &bv->b[bv->bcount];
    memset(b, 0, sizeof *b);
    b->co = co;
    b->efirst = b->elast = b->ebev = b->eon = -1;
    b->sinratio = 1.0f;
    return bv->bcount++;
}

static int next_bev(const BVert* bv, int from) {
    for (int k = 0; k < bv->ecount; k++) {
        int i = (from + 1 + k) % bv->ecount;
        if (bv->e[i].is_bev) return i;
    }
    return -1;
}

static void build_boundary_terminal_edge(const Bevel* bp, BVert* bv, int ef) {
    int n = bv->ecount;
    EHalf* e = &bv->e[ef];
    EHalf* enext = &bv->e[(ef + 1) % n];
    EHalf* eprev = &bv->e[(ef + n - 1) % n];
    if (n == 2) {
        const vec3* no = e->fprev != MT_NONE ? &bp->fno[e->fprev] : (e->fnext != MT_NONE ? &bp->fno[e->fnext] : NULL);
        int b0 = add_bound(bv, offset_in_plane(bp, e, bv->v, no, true));
        bv->b[b0].efirst = bv->b[b0].elast = bv->b[b0].ebev = ef;
        e->leftv = b0;
        no = e->fnext != MT_NONE ? &bp->fno[e->fnext] : (e->fprev != MT_NONE ? &bp->fno[e->fprev] : NULL);
        int b1 = add_bound(bv, offset_in_plane(bp, e, bv->v, no, false));
        bv->b[b1].efirst = bv->b[b1].elast = ef;
        e->rightv = b1;
        int b2 = add_bound(bv, slide_dist(bp, enext, bv->v, e->off_l));
        bv->b[b2].efirst = bv->b[b2].elast = (ef + 1) % n;
        enext->leftv = enext->rightv = b2;
        bv->kind = M_TRI_FAN;
        return;
    }
    // the e->prev side: e->prev has offset 0, so the meet point is on it
    int ip = (ef + n - 1) % n;
    int b0 = add_bound(bv, offset_meet(bp, bv, ip, ef, e->fprev, false, -1));
    bv->b[b0].efirst = ip;
    bv->b[b0].elast = bv->b[b0].ebev = ef;
    e->leftv = b0;
    eprev->leftv = eprev->rightv = b0;
    int in = (ef + 1) % n;
    int b1 = add_bound(bv, offset_meet(bp, bv, ef, in, enext->fprev, false, -1));
    bv->b[b1].efirst = ef;
    bv->b[b1].elast = in;
    enext->leftv = enext->rightv = b1;
    e->rightv = b1;
    // the other edges get the offset slid along them
    float d = e->off_l_spec;
    if (bp->super_r < 0.25f) d *= sqrtf(2.0f); // Blender: profile < 0.25 needs room for the full profile area
    // (the ring stays in CCW order: b0 left of e, b1 right of it, then the edges after next up to prev)
    for (int i = (in + 1) % n; i != ip; i = (i + 1) % n) {
        int bb = add_bound(bv, slide_dist(bp, &bv->e[i], bv->v, d));
        bv->b[bb].efirst = bv->b[bb].elast = i;
        bv->e[i].leftv = bv->e[i].rightv = bb;
    }
    if (bv->bcount == 2 && n == 3) bv->kind = M_NONE;
    else if (bv->bcount == 3) bv->kind = M_TRI_FAN;
    else bv->kind = M_POLY;
}

static void build_boundary(const Bevel* bp, BVert* bv) {
    int n = bv->ecount;
    if (bp->p->vertices) {
        for (int i = 0; i < n; i++) {
            EHalf* e = &bv->e[i];
            int b = add_bound(bv, slide_dist(bp, e, bv->v, e->off_l));
            bv->b[b].efirst = bv->b[b].elast = bv->b[b].ebev = i;
            e->leftv = e->rightv = b;
        }
        if (bv->bcount == 2 && n == 3) bv->kind = M_NONE;
        else if (bp->seg == 1) bv->kind = M_POLY;
        else bv->kind = bv->bcount == 2 ? M_NONE : M_ADJ;
        return;
    }
    int efirst = next_bev(bv, n - 1);
    if (bv->selcount == 1) {
        build_boundary_terminal_edge(bp, bv, efirst);
        return;
    }
    int ie = efirst;
    do {
        EHalf* e = &bv->e[ie];
        int in_plane = 0, not_in_plane = 0, enip = -1, eip = -1;
        int ie2;
        for (ie2 = (ie + 1) % n; !bv->e[ie2].is_bev; ie2 = (ie2 + 1) % n) {
            if (eh_on_plane(bp, &bv->e[ie2])) {
                in_plane++;
                eip = ie2;
            } else {
                not_in_plane++;
                enip = ie2;
            }
        }
        vec3 co;
        float r = 1.0f;
        int eon = -1;
        if (in_plane == 0 && not_in_plane == 0) {
            co = offset_meet(bp, bv, ie, ie2, e->fnext, false, -1);
        } else if (not_in_plane > 0) {
            if (bp->p->loop_slide && not_in_plane == 1 && good_offset_on_edge_between(bp, bv, ie, ie2, enip)) {
                if (offset_on_edge_between(bp, bv, ie, ie2, enip, &co, &r)) eon = enip;
            } else {
                co = offset_meet(bp, bv, ie, ie2, MT_NONE, true, eip);
            }
        } else {
            if (bp->p->loop_slide && in_plane == 1 && good_offset_on_edge_between(bp, bv, ie, ie2, eip)) {
                if (offset_on_edge_between(bp, bv, ie, ie2, eip, &co, &r)) eon = eip;
            } else {
                co = offset_meet(bp, bv, ie, ie2, e->fnext, true, eip);
            }
        }
        int b = add_bound(bv, co);
        BndV* bnd = &bv->b[b];
        bnd->efirst = ie;
        bnd->elast = ie2;
        bnd->ebev = ie2;
        bnd->eon = eon;
        bnd->sinratio = r;
        e->rightv = b;
        bv->e[ie2].leftv = b;
        for (int i3 = (ie + 1) % n; i3 != ie2; i3 = (i3 + 1) % n) bv->e[i3].leftv = bv->e[i3].rightv = b;
        ie = ie2;
    } while (ie != efirst);
    // the ring was built from efirst's right side: its first boundary vertex is efirst->rightv; Blender's ring starts
    // there too (boundstart)
    if (bv->bcount == 2) bv->kind = M_NONE;
    else if (bp->seg == 1) bv->kind = M_POLY;
    else bv->kind = M_ADJ;
}

// set_profile_params for boundary vertex b (its profile runs to the next one)
static void set_profile_params(const Bevel* bp, BVert* bv, int bi) {
    BndV* bnd = &bv->b[bi];
    Profile* pro = &bnd->pro;
    vec3 start = bnd->co, end = bv->b[(bi + 1) % bv->bcount].co;
    bool linear = false;
    memset(pro, 0, sizeof *pro);
    if (bnd->ebev >= 0) {
        const EHalf* e = &bv->e[bnd->ebev];
        pro->super_r = bp->super_r;
        // projection along the edge's direction (from v outwards)
        vec3 pd = v3_sub(vco(bp, bv->v), vco(bp, e->other));
        mo_normalize(&pd);
        pro->proj_dir = pd;
        if (bp->p->vertices) pro->middle = vco(bp, bv->v);
        else pro->middle = project_to_edge(bp, e->e, start, end);
        pro->start = start;
        pro->end = end;
        vec3 d1 = v3_sub(pro->middle, start), d2 = v3_sub(pro->middle, end);
        mo_normalize(&d1);
        mo_normalize(&d2);
        pro->plane_no = v3_cross(d1, d2);
        mo_normalize(&pro->plane_no);
        if (nearly_parallel(d1, d2)) {
            // start - middle - end collinear: move the middle to the meet point of the neighbor offset lines
            pro->plane_co = vco(bp, bv->v);
            int n = bv->ecount;
            int ip = (bnd->ebev + n - 1) % n, in = (bnd->ebev + 1) % n;
            if (bv->e[ip].is_bev && bv->e[in].is_bev && bv->selcount >= 3) {
                const EHalf *epv = &bv->e[ip], *enx = &bv->e[in];
                vec3 d3 = v3_sub(vco(bp, bp->m->edges[epv->e][0]), vco(bp, bp->m->edges[epv->e][1]));
                vec3 d4 = v3_sub(vco(bp, bp->m->edges[enx->e][0]), vco(bp, bp->m->edges[enx->e][1]));
                mo_normalize(&d3);
                mo_normalize(&d4);
                if (nearly_parallel(d3, d4)) {
                    pro->middle = mo_mid(start, end);
                    linear = true;
                } else {
                    vec3 meet, isect2;
                    int kind = mo_isect_line_line(start, v3_add(start, d3), end, v3_add(end, d4), &meet, &isect2);
                    if (kind != 0) {
                        pro->middle = meet;
                    } else {
                        pro->middle = mo_mid(start, end);
                        linear = true;
                    }
                }
            }
            d1 = v3_sub(pro->middle, start);
            mo_normalize(&d1);
            d2 = v3_sub(pro->middle, end);
            mo_normalize(&d2);
            pro->plane_no = v3_cross(d1, d2);
            mo_normalize(&pro->plane_no);
            if (nearly_parallel(d1, d2)) {
                linear = true;
            } else {
                pro->plane_co = vco(bp, bv->v);
                pro->proj_dir = pro->plane_no;
            }
        }
        pro->plane_co = start;
    } else {
        linear = true;
    }
    if (linear) {
        pro->super_r = PRO_LINE_R;
        pro->start = start;
        pro->end = end;
        pro->middle = mo_mid(start, end);
        pro->plane_co = pro->plane_no = pro->proj_dir = v3(0, 0, 0);
    }
}

// move_profile_plane (the terminal edge: the profile goes into the plane of the two edges next to it)
static void move_profile_plane(const Bevel* bp, BndV* bnd, uint32_t v) {
    Profile* pro = &bnd->pro;
    if (mo_is_zero(pro->proj_dir)) return;
    vec3 d1 = v3_sub(vco(bp, v), pro->start), d2 = v3_sub(vco(bp, v), pro->end);
    mo_normalize(&d1);
    mo_normalize(&d2);
    vec3 no = v3_cross(d1, d2), no2 = v3_cross(d1, pro->proj_dir), no3 = v3_cross(d2, pro->proj_dir);
    if (mo_normalize(&no) > BEVEL_EPSILON_BIG && mo_normalize(&no2) > BEVEL_EPSILON_BIG &&
        mo_normalize(&no3) > BEVEL_EPSILON_BIG) {
        float dot2 = v3_dot(no, no2), dot3 = v3_dot(no, no3);
        if (fabsf(dot2) < 1.0f - BEVEL_EPSILON_BIG && fabsf(dot3) < 1.0f - BEVEL_EPSILON_BIG) pro->plane_no = no;
    }
}

// move_weld_profile_planes: the two profiles of a weld go to the plane through the vertex and both boundary vertices
// (each point is then projected there along its edge, so the two profiles land on the same points)
static void move_weld_profile_planes(const Bevel* bp, const BVert* bv, BndV* b1, BndV* b2) {
    if (mo_is_zero(b1->pro.proj_dir) || mo_is_zero(b2->pro.proj_dir)) return;
    vec3 d1 = v3_sub(vco(bp, bv->v), b1->co), d2 = v3_sub(vco(bp, bv->v), b2->co);
    vec3 no = v3_cross(d1, d2);
    float l1 = mo_normalize(&no);
    vec3 no2 = v3_cross(d1, b1->pro.proj_dir), no3 = v3_cross(d2, b2->pro.proj_dir);
    float l2 = mo_normalize(&no2), l3 = mo_normalize(&no3);
    if (l1 > BEVEL_EPSILON && (l2 > BEVEL_EPSILON || l3 > BEVEL_EPSILON)) {
        float dot1 = fabsf(v3_dot(no, no2)), dot2 = fabsf(v3_dot(no, no3));
        if (fabsf(dot1 - 1.0f) > BEVEL_EPSILON) b1->pro.plane_no = no;
        if (fabsf(dot2 - 1.0f) > BEVEL_EPSILON) b2->pro.plane_no = no;
    }
}

// ---------------------------------------------------------------------------
// Clamp overlap (bevel_limit_offset)
// ---------------------------------------------------------------------------

// The edge half at the other end of e's edge (and its vertex), NULL when that end is not beveled.
static const EHalf* other_end(const Bevel* bp, const EHalf* e, const BVert** r_bv) {
    int32_t ob = bp->bv_of[e->other];
    if (ob < 0) return NULL;
    const BVert* obv = &bp->bv[ob];
    for (int i = 0; i < obv->ecount; i++)
        if (obv->e[i].e == e->e) {
            if (r_bv) *r_bv = obv;
            return &obv->e[i];
        }
    return NULL;
}

static float safe_divide(float a, float b) { return b == 0.0f ? 0.0f : a / b; }

static float geometry_collide_offset(const Bevel* bp, const BVert* bv, int ib) {
    float no_collide = bp->offset + 1e6f;
    if (bp->offset == 0.0f) return no_collide;
    const EHalf* eb = &bv->e[ib];
    float kb = eb->off_l_spec;
    const EHalf* ea = &bv->e[(ib + 1) % bv->ecount];
    float ka = ea->off_r_spec;
    uint32_t vb = bv->v, vc = eb->other, va = ea->other;
    const BVert* bvc = NULL;
    const EHalf* ebother = other_end(bp, eb, &bvc);
    int ot = bp->p->offset_type;
    if (ot == BEVEL_PERCENT || ot == BEVEL_ABSOLUTE) {
        if (ea->is_bev && ebother && bvc) {
            int io = (int)(ebother - bvc->e);
            if (bvc->e[(io + bvc->ecount - 1) % bvc->ecount].is_bev) {
                if (ot == BEVEL_PERCENT) return 50.0f;
                float blen = edge_len(bp, eb->e);
                return bp->offset > blen / 2.0f ? blen / 2.0f : blen;
            }
        }
        return no_collide;
    }
    float kc = 0.0f;
    uint32_t vd = MT_NONE;
    if (ebother && bvc) {
        int io = (int)(ebother - bvc->e);
        const EHalf* ec = &bvc->e[(io + bvc->ecount - 1) % bvc->ecount];
        kc = ec->off_l_spec;
        vd = ec->other;
    }
    float th1 = mo_angle3(vco(bp, va), vco(bp, vb), vco(bp, vc));
    float th2 = vd != MT_NONE ? mo_angle3(vco(bp, vb), vco(bp, vc), vco(bp, vd)) : 0.0f;
    float sin1 = sinf(th1), sin2 = sinf(th2), cos1 = cosf(th1), cos2 = cosf(th2);
    float proj = safe_divide(ka + cos1 * kb, sin1) + safe_divide(kc + cos2 * kb, sin2);
    float limit = no_collide;
    if (proj > BEVEL_EPSILON) {
        proj = bp->offset * (edge_len(bp, eb->e) / proj);
        if (proj > BEVEL_EPSILON) limit = proj;
    }
    return limit;
}

static float vertex_collide_offset(const Bevel* bp, const BVert* bv, int ia) {
    float no_collide = bp->offset + 1e6f;
    if (bp->offset == 0.0f) return no_collide;
    const EHalf* ea = &bv->e[ia];
    float ka = ea->off_l_spec / bp->offset;
    const EHalf* eb = other_end(bp, ea, NULL);
    float kb = eb ? eb->off_l_spec / bp->offset : 0.0f;
    float la = edge_len(bp, ea->e);
    if (la == 0.0f) return no_collide;
    if (ka + kb > BEVEL_EPSILON) return la / (ka + kb);
    return no_collide;
}

static void bevel_limit_offset(Bevel* bp) {
    float limited = bp->offset;
    for (int b = 0; b < bp->bv_count; b++) {
        const BVert* bv = &bp->bv[b];
        for (int i = 0; i < bv->ecount; i++) {
            float c = bp->p->vertices ? vertex_collide_offset(bp, bv, i) : geometry_collide_offset(bp, bv, i);
            if (c < limited) limited = c;
        }
    }
    if (limited < bp->offset && bp->offset > 0.0f) {
        float factor = limited / bp->offset;
        for (int b = 0; b < bp->bv_count; b++)
            for (int i = 0; i < bp->bv[b].ecount; i++) {
                EHalf* e = &bp->bv[b].e[i];
                e->off_l_spec *= factor;
                e->off_r_spec *= factor;
                e->off_l *= factor;
                e->off_r *= factor;
            }
        bp->offset = limited;
    }
}

// ---------------------------------------------------------------------------
// Vertex meshes (Grid Fill)
// ---------------------------------------------------------------------------

static void avg4(vec3* co, vec3 a, vec3 b, vec3 c, vec3 d) { *co = v3_scale(v3_add(v3_add(a, b), v3_add(c, d)), 0.25f); }

static float sabin_gamma(int n) {
    if (n < 3) return 0.0f;
    if (n == 3) return 0.065247584f;
    if (n == 4) return 0.25f;
    if (n == 5) return 0.401983447f;
    if (n == 6) return 0.523423277f;
    double k = cos(3.14159265358979323846 / (double)n);
    double k2 = k * k, k4 = k2 * k2, k6 = k4 * k2;
    double y = pow(1.7320508075688772 * sqrt(64.0 * k6 - 144.0 * k4 + 135.0 * k2 - 27.0) + 9.0 * k, 1.0 / 3.0);
    double x = 0.480749856769136 * y - (0.231120424783545 * (12.0 * k2 - 9.0)) / y;
    return (float)((k * x + 2.0 * k2 - 1.0) / (x * x * (k * x + 1.0)));
}

// one step of Catmull-Clark-like subdivision of the vertex mesh (Blender's cubic_subdiv, Levin's scheme)
static bool cubic_subdiv(const Bevel* bp, VMesh* vm_in, VMesh* vm_out) {
    int n = vm_in->n, ns_in = vm_in->ns, nsub_in = ns_in / 2, ns_out = 2 * ns_in;
    if (!vm_alloc(vm_out, n, ns_out, vm_in->pro)) return false;
    vec3 co;
    for (int i = 0; i < n; i++) {
        *vm_co(vm_out, i, 0, 0) = *vm_co(vm_in, i, 0, 0);
        for (int k = 1; k < ns_in; k++) {
            co = *vm_co(vm_in, i, 0, k);
            vec3 co1 = *vm_canon_co(vm_in, i, 0, k - 1), co2 = *vm_canon_co(vm_in, i, 0, k + 1);
            vec3 acc = v3_add(v3_add(co1, co2), v3_scale(co, -2.0f));
            co = mo_madd(co, acc, -1.0f / 6.0f);
            *vm_canon_co(vm_out, i, 0, 2 * k) = co;
        }
    }
    for (int i = 0; i < n; i++)
        for (int k = 1; k < ns_out; k += 2) {
            co = profile_point(&bp->sp, vm_in->pro[i], k, ns_out);
            vec3 co1 = *vm_canon_co(vm_out, i, 0, k - 1), co2 = *vm_canon_co(vm_out, i, 0, k + 1);
            vec3 acc = v3_add(v3_add(co1, co2), v3_scale(co, -2.0f));
            co = mo_madd(co, acc, -1.0f / 6.0f);
            *vm_canon_co(vm_out, i, 0, k) = co;
        }
    vm_copy_equiv(vm_out);
    for (int i = 0; i < n; i++)
        for (int k = 0; k < ns_in; k++) *vm_co(vm_in, i, 0, k) = *vm_co(vm_out, i, 0, 2 * k);
    vm_copy_equiv(vm_in);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < nsub_in; j++)
            for (int k = 0; k < nsub_in; k++) {
                avg4(&co, *vm_canon_co(vm_in, i, j, k), *vm_canon_co(vm_in, i, j, k + 1),
                     *vm_canon_co(vm_in, i, j + 1, k), *vm_canon_co(vm_in, i, j + 1, k + 1));
                *vm_co(vm_out, i, 2 * j + 1, 2 * k + 1) = co;
            }
    for (int i = 0; i < n; i++)
        for (int j = 0; j < nsub_in; j++)
            for (int k = 1; k <= nsub_in; k++) {
                avg4(&co, *vm_canon_co(vm_in, i, j, k), *vm_canon_co(vm_in, i, j + 1, k),
                     *vm_canon_co(vm_out, i, 2 * j + 1, 2 * k - 1), *vm_canon_co(vm_out, i, 2 * j + 1, 2 * k + 1));
                *vm_canon_co(vm_out, i, 2 * j + 1, 2 * k) = co;
            }
    for (int i = 0; i < n; i++)
        for (int j = 1; j < nsub_in; j++)
            for (int k = 0; k < nsub_in; k++) {
                avg4(&co, *vm_canon_co(vm_in, i, j, k), *vm_canon_co(vm_in, i, j, k + 1),
                     *vm_canon_co(vm_out, i, 2 * j - 1, 2 * k + 1), *vm_canon_co(vm_out, i, 2 * j + 1, 2 * k + 1));
                *vm_canon_co(vm_out, i, 2 * j, 2 * k + 1) = co;
            }
    vm_copy_equiv(vm_out);
    float gamma = 0.25f, beta = -gamma;
    for (int i = 0; i < n; i++)
        for (int j = 1; j < nsub_in; j++)
            for (int k = 1; k <= nsub_in; k++) {
                vec3 co1, co2;
                avg4(&co1, *vm_canon_co(vm_out, i, 2 * j, 2 * k - 1), *vm_canon_co(vm_out, i, 2 * j, 2 * k + 1),
                     *vm_canon_co(vm_out, i, 2 * j - 1, 2 * k), *vm_canon_co(vm_out, i, 2 * j + 1, 2 * k));
                avg4(&co2, *vm_canon_co(vm_out, i, 2 * j - 1, 2 * k - 1), *vm_canon_co(vm_out, i, 2 * j + 1, 2 * k - 1),
                     *vm_canon_co(vm_out, i, 2 * j - 1, 2 * k + 1), *vm_canon_co(vm_out, i, 2 * j + 1, 2 * k + 1));
                co = mo_madd(co1, co2, beta);
                co = mo_madd(co, *vm_canon_co(vm_in, i, j, k), gamma);
                *vm_canon_co(vm_out, i, 2 * j, 2 * k) = co;
            }
    vm_copy_equiv(vm_out);
    gamma = sabin_gamma(n);
    beta = -gamma;
    vec3 co1 = v3(0, 0, 0), co2 = v3(0, 0, 0);
    for (int i = 0; i < n; i++) {
        co1 = v3_add(co1, *vm_canon_co(vm_out, i, ns_in, ns_in - 1));
        co2 = v3_add(co2, *vm_canon_co(vm_out, i, ns_in - 1, ns_in - 1));
        co2 = v3_add(co2, *vm_canon_co(vm_out, i, ns_in - 1, ns_in + 1));
    }
    co = v3_scale(co1, 1.0f / (float)n);
    co = mo_madd(co, co2, beta / (2.0f * (float)n));
    co = mo_madd(co, *vm_canon_co(vm_in, 0, nsub_in, nsub_in), gamma);
    for (int i = 0; i < n; i++) *vm_canon_co(vm_out, i, ns_in, ns_in) = co;
    for (int i = 0; i < n; i++) {
        int inext = (i + 1) % n;
        for (int k = 0; k <= ns_out; k++) {
            co = profile_point(&bp->sp, vm_out->pro[i], k, ns_out);
            *vm_canon_co(vm_out, i, 0, k) = co;
            if (k >= ns_in && k < ns_out) *vm_canon_co(vm_out, inext, ns_out - k, 0) = co;
        }
    }
    vm_copy_equiv(vm_out);
    return true;
}

static int interp_range(const float* frac, int n, float f, float* r_rest) {
    for (int i = 0; i < n; i++)
        if (f <= frac[i + 1]) {
            float rest = f - frac[i];
            *r_rest = rest == 0.0f ? 0.0f : rest / (frac[i + 1] - frac[i]);
            if (i == n - 1 && *r_rest == 1.0f) {
                i = n;
                *r_rest = 0.0f;
            }
            return i;
        }
    *r_rest = 0.0f;
    return n;
}

static void fill_vmesh_fracs(VMesh* vm, float* frac, int i) {
    int ns = vm->ns;
    frac[0] = 0.0f;
    float total = 0.0f;
    for (int k = 0; k < ns; k++) {
        total += mo_dist(*vm_canon_co(vm, i, 0, k), *vm_canon_co(vm, i, 0, k + 1));
        frac[k + 1] = total;
    }
    if (total > 0.0f)
        for (int k = 1; k <= ns; k++) frac[k] /= total;
    else frac[ns] = 1.0f;
}

static void fill_profile_fracs(const Bevel* bp, const Profile* pro, float* frac, int ns) {
    frac[0] = 0.0f;
    float total = 0.0f;
    vec3 co = pro->start;
    for (int k = 0; k < ns; k++) {
        vec3 nextco = profile_point(&bp->sp, pro, k + 1, ns);
        total += mo_dist(co, nextco);
        frac[k + 1] = total;
        co = nextco;
    }
    if (total > 0.0f)
        for (int k = 1; k <= ns; k++) frac[k] /= total;
    else frac[ns] = 1.0f;
}

static void vmesh_center(VMesh* vm, vec3* cent) {
    int n = vm->n, ns2 = vm->ns / 2;
    if (vm->ns % 2) {
        *cent = v3(0, 0, 0);
        for (int i = 0; i < n; i++) *cent = v3_add(*cent, *vm_canon_co(vm, i, ns2, ns2));
        *cent = v3_scale(*cent, 1.0f / (float)n);
    } else {
        *cent = *vm_canon_co(vm, 0, ns2, ns2);
    }
}

static vec3 interp_bilinear_quad(const vec3 q[4], float u, float v) {
    vec3 r = v3_scale(q[0], (1 - u) * (1 - v));
    r = mo_madd(r, q[1], u * (1 - v));
    r = mo_madd(r, q[2], u * v);
    return mo_madd(r, q[3], (1 - u) * v);
}

static bool interp_vmesh(const Bevel* bp, VMesh* vm_in, int nseg, VMesh* vm_out) {
    int n = vm_in->n, ns_in = vm_in->ns, nseg2 = nseg / 2, odd = nseg % 2;
    if (!vm_alloc(vm_out, n, nseg, vm_in->pro)) return false;
    float* prev_frac = malloc(sizeof(float) * (size_t)(ns_in + 1));
    float* frac = malloc(sizeof(float) * (size_t)(ns_in + 1));
    float* new_frac = malloc(sizeof(float) * (size_t)(nseg + 1));
    float* prev_new_frac = malloc(sizeof(float) * (size_t)(nseg + 1));
    if (!prev_frac || !frac || !new_frac || !prev_new_frac) {
        free(prev_frac);
        free(frac);
        free(new_frac);
        free(prev_new_frac);
        return false;
    }
    fill_vmesh_fracs(vm_in, prev_frac, n - 1);
    fill_profile_fracs(bp, vm_in->pro[n - 1], prev_new_frac, nseg);
    for (int i = 0; i < n; i++) {
        fill_vmesh_fracs(vm_in, frac, i);
        fill_profile_fracs(bp, vm_in->pro[i], new_frac, nseg);
        for (int j = 0; j <= nseg2 - 1 + odd; j++)
            for (int k = 0; k <= nseg2; k++) {
                float restk, restkprev;
                int k_in = interp_range(frac, ns_in, new_frac[k], &restk);
                int k_in_prev = interp_range(prev_frac, ns_in, prev_new_frac[nseg - j], &restkprev);
                int j_in = ns_in - k_in_prev;
                float restj = -restkprev;
                if (restj > -BEVEL_EPSILON) {
                    restj = 0.0f;
                } else {
                    j_in = j_in - 1;
                    restj = 1.0f + restj;
                }
                vec3 co;
                if (restj < BEVEL_EPSILON && restk < BEVEL_EPSILON) {
                    co = *vm_canon_co(vm_in, i, j_in, k_in);
                } else {
                    int j0inc = (restj < BEVEL_EPSILON || j_in == ns_in) ? 0 : 1;
                    int k0inc = (restk < BEVEL_EPSILON || k_in == ns_in) ? 0 : 1;
                    vec3 quad[4] = { *vm_canon_co(vm_in, i, j_in, k_in), *vm_canon_co(vm_in, i, j_in, k_in + k0inc),
                                     *vm_canon_co(vm_in, i, j_in + j0inc, k_in + k0inc),
                                     *vm_canon_co(vm_in, i, j_in + j0inc, k_in) };
                    co = interp_bilinear_quad(quad, restk, restj);
                }
                *vm_co(vm_out, i, j, k) = co;
            }
        memcpy(prev_frac, frac, sizeof(float) * (size_t)(ns_in + 1));
        memcpy(prev_new_frac, new_frac, sizeof(float) * (size_t)(nseg + 1));
    }
    if (!odd) {
        vec3 center;
        vmesh_center(vm_in, &center);
        *vm_co(vm_out, 0, nseg2, nseg2) = center;
    }
    vm_copy_equiv(vm_out);
    free(prev_frac);
    free(frac);
    free(new_frac);
    free(prev_new_frac);
    return true;
}

static void snap_to_superellipsoid(vec3* co, float r) {
    if (r == PRO_CIRCLE_R) {
        mo_normalize(co);
        return;
    }
    float x = co->x, y = co->y, z = co->z;
    if (r == PRO_SQUARE_R || r == PRO_SQUARE_IN_R) return; // the square corners are built exactly
    float rinv = 1.0f / r;
    if (x == 0.0f) {
        if (y == 0.0f) {
            z = 1.0f;
        } else if (z == 0.0f) {
            y = 1.0f;
        } else {
            float b = y / z;
            z = powf(1.0f / (1.0f + powf(fabsf(b), r)), rinv);
            y = b * z;
        }
    } else {
        float a = y / x, b = z / x;
        x = powf(1.0f / (1.0f + powf(fabsf(a), r) + powf(fabsf(b), r)), rinv);
        y = a * x;
        z = b * x;
    }
    *co = v3(x, y, z);
}

// the edges at bv as Blender's tri_corner_test: 1 for a cube-like corner of 3 equally beveled edges
static float face_angle_signed(const Bevel* bp, const EHalf* e) {
    if (e->fprev == MT_NONE || e->fnext == MT_NONE) return 0.0f;
    float ang = mo_angle_normalized(bp->fno[e->fprev], bp->fno[e->fnext]);
    // BM_edge_is_convex: the cross of the two face normals along the edge as its first corner walks it
    const MeshTopo* t = &bp->t;
    if (mt_ecount(t, e->e) != 2) return ang;
    uint32_t l1 = mt_eloop(t, e->e, 0), l2 = mt_eloop(t, e->e, 1);
    vec3 n1 = bp->fno[t->lf[l1]], n2 = bp->fno[t->lf[l2]];
    if (n1.x == n2.x && n1.y == n2.y && n1.z == n2.z) return ang;
    vec3 dir = v3_sub(vco(bp, mt_lv(t, mt_lnext(t, l1))), vco(bp, mt_lv(t, l1)));
    return v3_dot(dir, v3_cross(n1, n2)) > 0.0f ? ang : -ang;
}

static int tri_corner_test(const Bevel* bp, const BVert* bv) {
    if (bp->p->vertices) return -1;
    if (bv->bcount != 3) return 0;
    float offset = bv->e[0].off_l;
    float totang = 0.0f;
    int in_plane_e = 0;
    for (int i = 0; i < bv->ecount; i++) {
        const EHalf* e = &bv->e[i];
        float ang = face_angle_signed(bp, e), absang = fabsf(ang);
        if (absang <= TL_PI / 4.0f) in_plane_e++;
        else if (absang >= 3.0f * TL_PI / 4.0f) return -1;
        if (e->is_bev && fabsf(e->off_l - offset) > BEVEL_EPSILON) return -1;
        totang += ang;
    }
    if (in_plane_e != bv->ecount - 3) return -1;
    float angdiff = fabsf(fabsf(totang) - 3.0f * TL_PI / 2.0f);
    if ((bp->super_r == PRO_SQUARE_R && angdiff > TL_PI / 16.0f) || angdiff > TL_PI / 4.0f) return -1;
    if (bv->ecount != 3 || bv->selcount != 3) return 0;
    return 1;
}

// The unit cube corner vertex mesh: superellipsoid octant through (1,0,0), (0,1,0), (0,0,1).
static bool make_cube_corner_adj_vmesh(const Bevel* bp, Profile unit[3], const Profile* upro[3], VMesh* out) {
    int nseg = bp->seg;
    float r = bp->super_r;
    VMesh vm0;
    if (!vm_alloc(&vm0, 3, 2, upro)) return false;
    for (int i = 0; i < 3; i++) {
        vec3 st = v3(0, 0, 0), en = v3(0, 0, 0), coc = v3(0, 0, 0);
        v3_set(&st, i, 1.0f);
        v3_set(&en, (i + 1) % 3, 1.0f);
        v3_set(&coc, i, 1.0f);
        v3_set(&coc, (i + 1) % 3, 1.0f);
        Profile* p = &unit[i];
        p->super_r = r;
        p->start = st;
        p->end = en;
        p->middle = coc;
        p->plane_co = st;
        p->plane_no = v3_cross(st, en);
        p->proj_dir = p->plane_no;
        *vm_co(&vm0, i, 0, 0) = st;
        *vm_co(&vm0, i, 0, 1) = profile_point(&bp->sp, p, 1, 2);
    }
    vec3 c = v3(0.57735026918962576f, 0.57735026918962576f, 0.57735026918962576f);
    if (nseg > 2) {
        if (r > 1.5f) c = v3_scale(c, 1.4f);
        else if (r < 0.75f) c = v3_scale(c, 0.6f);
    }
    *vm_co(&vm0, 0, 1, 1) = c;
    vm_copy_equiv(&vm0);
    VMesh cur = vm0;
    while (cur.ns < nseg) {
        VMesh nx;
        if (!cubic_subdiv(bp, &cur, &nx)) {
            vm_free(&cur);
            return false;
        }
        vm_free(&cur);
        cur = nx;
    }
    if (cur.ns != nseg) {
        VMesh nx;
        if (!interp_vmesh(bp, &cur, nseg, &nx)) {
            vm_free(&cur);
            return false;
        }
        vm_free(&cur);
        cur = nx;
    }
    int ns2 = nseg / 2;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j <= ns2; j++)
            for (int k = 0; k <= nseg; k++) snap_to_superellipsoid(vm_co(&cur, i, j, k), r);
    *out = cur;
    return true;
}

// The vertex mesh of bv (positions), M_ADJ.
static bool adj_vmesh(const Bevel* bp, BVert* bv, const Profile** pro, VMesh* out) {
    int n = bv->bcount, nseg = bp->seg;
    if (n == 3 && bp->sp.flat <= 0.0f && tri_corner_test(bp, bv) != -1 && bp->super_r != PRO_SQUARE_IN_R) {
        Profile unit[3];
        const Profile* upro[3] = { &unit[0], &unit[1], &unit[2] };
        VMesh cube;
        if (!make_cube_corner_adj_vmesh(bp, unit, upro, &cube)) return false;
        // map the unit corner onto (b0, b1, b2) around v (make_unit_cube_map)
        vec3 va = bv->b[0].co, vb = bv->b[1].co, vc = bv->b[2].co, vd = vco(bp, bv->v);
        vec3 c0 = v3_scale(v3_add(v3_sub(v3_sub(va, vb), vc), vd), 0.5f);
        vec3 c1 = v3_scale(v3_add(v3_sub(v3_sub(vb, va), vc), vd), 0.5f);
        vec3 c2 = v3_scale(v3_add(v3_sub(v3_sub(vc, va), vb), vd), 0.5f);
        vec3 c3 = v3_scale(v3_sub(v3_add(v3_add(va, vb), vc), vd), 0.5f);
        if (!vm_alloc(out, 3, nseg, pro)) {
            vm_free(&cube);
            return false;
        }
        size_t cnt = (size_t)3 * (nseg / 2 + 1) * (nseg + 1);
        for (size_t q = 0; q < cnt; q++) {
            vec3 p = cube.co[q];
            out->co[q] = v3_add(c3, v3_add(v3_scale(c0, p.x), v3_add(v3_scale(c1, p.y), v3_scale(c2, p.z))));
        }
        vm_free(&cube);
        return true;
    }
    VMesh vm0;
    if (!vm_alloc(&vm0, n, 2, pro)) return false;
    vec3 center = v3(0, 0, 0);
    for (int i = 0; i < n; i++) {
        *vm_co(&vm0, i, 0, 0) = bv->b[i].co;
        *vm_co(&vm0, i, 0, 1) = profile_point(&bp->sp, pro[i], 1, 2);
        center = v3_add(center, bv->b[i].co);
    }
    center = v3_scale(center, 1.0f / (float)n);
    vec3 dir = v3_sub(vco(bp, bv->v), center);
    if (mo_len_sq(dir) > BEVEL_EPSILON_SQ) *vm_co(&vm0, 0, 1, 1) = mo_madd(center, dir, bp->sp.fullness);
    else *vm_co(&vm0, 0, 1, 1) = center;
    vm_copy_equiv(&vm0);
    VMesh cur = vm0;
    do {
        VMesh nx;
        if (!cubic_subdiv(bp, &cur, &nx)) {
            vm_free(&cur);
            return false;
        }
        vm_free(&cur);
        cur = nx;
    } while (cur.ns < nseg);
    if (cur.ns != nseg) {
        VMesh nx;
        if (!interp_vmesh(bp, &cur, nseg, &nx)) {
            vm_free(&cur);
            return false;
        }
        vm_free(&cur);
        cur = nx;
    }
    *out = cur;
    return true;
}

// ---------------------------------------------------------------------------
// The operator
// ---------------------------------------------------------------------------

static void bevel_free(Bevel* bp) {
    for (int b = 0; b < bp->bv_count; b++) {
        free(bp->bv[b].e);
        free(bp->bv[b].b);
    }
    free(bp->bv);
    free(bp->bv_of);
    free(bp->ebev);
    free(bp->fno);
    free(bp->vno);
    spacing_free(&bp->sp);
    mesh_topo_free(&bp->t);
}

void mesh_vertex_normals(const Mesh* m, vec3* nrm) {
    for (uint32_t v = 0; v < m->vert_count; v++) nrm[v] = v3(0, 0, 0);
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 fn = mesh_face_normal(m, f);
        for (uint32_t i = 0; i < n; i++) {
            vec3 p = m->co[m->loops[s + i]];
            vec3 a = v3_sub(m->co[m->loops[s + (i + n - 1) % n]], p), b = v3_sub(m->co[m->loops[s + (i + 1) % n]], p);
            mo_normalize(&a);
            mo_normalize(&b);
            float w = mo_angle_normalized(a, b);
            nrm[m->loops[s + i]] = mo_madd(nrm[m->loops[s + i]], fn, w);
        }
    }
    for (uint32_t v = 0; v < m->vert_count; v++) mo_normalize(&nrm[v]);
}

// The offsets of each edge half as the offset type asks (Blender's bevel_vert_construct).
static void set_offsets(Bevel* bp, BVert* bv) {
    const BevelParams* p = bp->p;
    int n = bv->ecount;
    for (int i = 0; i < n; i++) {
        EHalf* e = &bv->e[i];
        float w = 1.0f;
        if (p->use_weights) w = mesh_edge_bweight(bp->m, e->e);
        if (e->is_bev) {
            switch (p->offset_type) {
            case BEVEL_WIDTH: {
                float z = fabsf(2.0f * sinf(edge_face_angle(bp, e) / 2.0f));
                e->off_l_spec = z < BEVEL_EPSILON ? 0.01f * bp->offset : bp->offset / z;
                break;
            }
            case BEVEL_DEPTH: {
                float z = fabsf(cosf(edge_face_angle(bp, e) / 2.0f));
                e->off_l_spec = z < BEVEL_EPSILON ? 0.01f * bp->offset : bp->offset / z;
                break;
            }
            case BEVEL_PERCENT:
                e->off_l_spec = edge_len(bp, bv->e[(i + n - 1) % n].e) * bp->offset / 100.0f;
                e->off_r_spec = edge_len(bp, bv->e[(i + 1) % n].e) * bp->offset / 100.0f;
                break;
            case BEVEL_ABSOLUTE:
                e->off_l_spec = e->off_r_spec = bp->offset;
                break;
            default:
                e->off_l_spec = bp->offset;
                break;
            }
            if (p->offset_type != BEVEL_PERCENT && p->offset_type != BEVEL_ABSOLUTE) e->off_r_spec = e->off_l_spec;
            e->off_l_spec *= w;
            e->off_r_spec *= w;
        } else if (p->vertices) {
            if (p->offset_type == BEVEL_PERCENT) e->off_l_spec = edge_len(bp, e->e) * bp->offset / 100.0f;
            else e->off_l_spec = bp->offset;
            e->off_r_spec = e->off_l_spec;
        } else {
            e->off_l_spec = e->off_r_spec = 0.0f;
        }
        e->off_l = e->off_l_spec;
        e->off_r = e->off_r_spec;
    }
}

// Builds the BVert of vertex v (edges in CCW order); false when it can't be beveled (non-manifold).
static bool bvert_init(Bevel* bp, BVert* bv, uint32_t v) {
    const MeshTopo* t = &bp->t;
    uint32_t deg = mt_vdegree(t, v);
    memset(bv, 0, sizeof *bv);
    bv->v = v;
    bv->no = bp->vno[v];
    if (deg < 2) return false;
    for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1]; i++)
        if (mt_ecount(t, t->vedges[i]) > 2 || mt_ecount(t, t->vedges[i]) == 0) return false;
    uint32_t* edges = malloc(sizeof *edges * deg);
    uint32_t* faces = malloc(sizeof *faces * deg);
    if (!edges || !faces) {
        free(edges);
        free(faces);
        return false;
    }
    uint32_t n = mesh_topo_vert_fan(t, v, edges, faces, deg);
    // a fan that doesn't reach every face is not a disk or half-disk around v
    uint32_t nf = 0, fan_faces = 0;
    for (uint32_t i = t->vstart[v]; i < t->vstart[v + 1]; i++) nf++;
    for (uint32_t i = 0; i < n; i++) fan_faces += faces[i] != MT_NONE;
    if (n != deg || fan_faces != nf) {
        free(edges);
        free(faces);
        return false;
    }
    bv->ecount = (int)n;
    bv->e = calloc(n, sizeof *bv->e);
    bv->b = calloc((size_t)n * 3 + 4, sizeof *bv->b);
    if (!bv->e || !bv->b) {
        free(edges);
        free(faces);
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        EHalf* e = &bv->e[i];
        e->e = edges[i];
        e->other = mt_eother(t, edges[i], v);
        e->fnext = faces[i];
        e->fprev = faces[(i + n - 1) % n];
        e->is_bev = !bp->p->vertices && bp->ebev[edges[i]];
        e->leftv = e->rightv = -1;
        bv->selcount += e->is_bev;
    }
    free(edges);
    free(faces);
    return true;
}

typedef struct OutFace {
    uint32_t* v;
    uint32_t n, cap;
} OutFace;

static void of_push(OutFace* f, uint32_t v) {
    if (f->n && f->v[f->n - 1] == v) return;
    if (f->n == f->cap) {
        f->cap = f->cap ? f->cap * 2 : 16;
        uint32_t* nv = realloc(f->v, sizeof *nv * f->cap);
        if (!nv) return;
        f->v = nv;
    }
    f->v[f->n++] = v;
}
static void of_close(OutFace* f) {
    while (f->n > 1 && f->v[f->n - 1] == f->v[0]) f->n--;
}

// A new face of the bevel: winding chosen so its normal agrees with ref (the faces it replaces), slot and flags from
// rep, UVs interpolated in rep at each corner.
static void emit_face(Bevel* bp, TopoBuild* b, OutFace* f, uint32_t rep, vec3 ref, uint8_t extra_flag) {
    of_close(f);
    if (f->n < 3) return;
    Mesh* o = &b->out;
    vec3 nrm = v3(0, 0, 0);
    for (uint32_t i = 0; i < f->n; i++) {
        vec3 c = o->co[f->v[i]], nx = o->co[f->v[(i + 1) % f->n]];
        nrm.x += (c.y - nx.y) * (c.z + nx.z);
        nrm.y += (c.z - nx.z) * (c.x + nx.x);
        nrm.z += (c.x - nx.x) * (c.y + nx.y);
    }
    if (v3_dot(nrm, ref) < 0.0f)
        for (uint32_t i = 0; i < f->n / 2; i++) {
            uint32_t tmp = f->v[i];
            f->v[i] = f->v[f->n - 1 - i];
            f->v[f->n - 1 - i] = tmp;
        }
    float (*uv)[2] = malloc(sizeof *uv * f->n);
    if (uv && rep != MT_NONE)
        for (uint32_t i = 0; i < f->n; i++) mesh_face_uv_at(bp->m, rep, o->co[f->v[i]], uv[i]);
    else if (uv)
        memset(uv, 0, sizeof *uv * f->n);
    tb_face(b, rep, f->v, (const float(*)[2])uv, f->n);
    free(uv);
    uint32_t nf = o->face_count - 1;
    if (bp->p->material >= 0) o->face_mat[nf] = (uint16_t)bp->p->material;
    o->fflag[nf] = (uint8_t)((o->fflag[nf] & MESH_FACE_SMOOTH) | extra_flag | MESH_FACE_BEVEL);
    for (uint32_t i = 0; i < f->n; i++) o->vsel[f->v[i]] = true;
}

// ---------------------------------------------------------------------------
// Quad Chamfer (3ds Max): the pass that leaves only quads in the strips and at the corners
// ---------------------------------------------------------------------------

// An edge of the output (its two vertex ids, a < b) that gets a vertex in its middle, and where that vertex goes.
typedef struct QuadSplit {
    uint32_t a, b;
    vec3 mid;
} QuadSplit;
typedef struct QuadSplits {
    QuadSplit* a;
    uint32_t n, cap;
} QuadSplits;

static void qs_add(QuadSplits* q, uint32_t a, uint32_t b, vec3 mid) {
    if (a > b) {
        uint32_t t = a;
        a = b;
        b = t;
    }
    if (q->n == q->cap) {
        uint32_t nc = q->cap ? q->cap * 2 : 64;
        QuadSplit* na = realloc(q->a, sizeof *na * nc);
        if (!na) return;
        q->a = na;
        q->cap = nc;
    }
    q->a[q->n++] = (QuadSplit){ a, b, mid };
}
static int qs_cmp(const void* x, const void* y) {
    const QuadSplit *p = x, *r = y;
    if (p->a != r->a) return p->a < r->a ? -1 : 1;
    if (p->b != r->b) return p->b < r->b ? -1 : 1;
    return 0;
}
static int64_t qs_find(const QuadSplits* q, uint32_t a, uint32_t b) {
    if (a > b) {
        uint32_t t = a;
        a = b;
        b = t;
    }
    int64_t lo = 0, hi = (int64_t)q->n - 1;
    while (lo <= hi) {
        int64_t md = (lo + hi) / 2;
        const QuadSplit* s = &q->a[md];
        if (s->a == a && s->b == b) return md;
        if (s->a < a || (s->a == a && s->b < b)) lo = md + 1;
        else hi = md - 1;
    }
    return -1;
}

// After the bevel (its new faces from first_new on): every edge of the split list gets its middle vertex (in every
// face using it), then each new face is made of quads: a quad that got two middle vertices on opposite sides is cut
// through them (the loop down a strip's middle), any other new face with an even number of corners becomes a fan of
// quads around its center (the corners' grid pattern). Returns how many faces it added.
static uint32_t quad_pass(Mesh* m, QuadSplits* q, uint32_t first_new) {
    if (q->n) {
        qsort(q->a, q->n, sizeof *q->a, qs_cmp);
        uint32_t w = 1;
        for (uint32_t i = 1; i < q->n; i++)
            if (q->a[i].a != q->a[w - 1].a || q->a[i].b != q->a[w - 1].b) q->a[w++] = q->a[i];
        q->n = w;
    } else {
        bool need = false;
        for (uint32_t f = first_new; f < m->face_count && !need; f++) need = m->face_size[f] != 4 && m->face_size[f] % 2 == 0;
        if (!need) return 0;
    }
    TopoBuild b;
    if (!tb_begin(&b, m)) return 0;
    uint32_t* mid_id = malloc(sizeof *mid_id * (q->n + 1));
    uint32_t cap = 64, *vl = malloc(sizeof *vl * cap);
    float (*uv)[2] = malloc(sizeof *uv * cap);
    uint8_t* ismid = malloc(cap);
    if (!mid_id || !vl || !uv || !ismid) {
        free(mid_id), free(vl), free(uv), free(ismid);
        tb_abort(&b);
        return 0;
    }
    for (uint32_t i = 0; i < q->n; i++) mid_id[i] = MT_NONE;
    uint32_t added = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        if (2 * n + 2 > cap) {
            uint32_t nc = 2 * n + 2;
            uint32_t* nv = realloc(vl, sizeof *nv * nc);
            if (nv) vl = nv;
            float (*nu)[2] = realloc(uv, sizeof *nu * nc);
            if (nu) uv = nu;
            uint8_t* nm = realloc(ismid, nc);
            if (nm) ismid = nm;
            if (!nv || !nu || !nm) break;
            cap = nc;
        }
        uint32_t cnt = 0, nmid = 0;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = m->loops[s + i], c = m->loops[s + (i + 1) % n];
            const float* ua = m->uv ? m->uv[s + i] : NULL;
            const float* uc = m->uv ? m->uv[s + (i + 1) % n] : NULL;
            vl[cnt] = tb_vert_copy_once(&b, a);
            uv[cnt][0] = ua ? ua[0] : 0.0f;
            uv[cnt][1] = ua ? ua[1] : 0.0f;
            ismid[cnt++] = 0;
            int64_t k = q->n ? qs_find(q, a, c) : -1;
            if (k < 0) continue;
            if (mid_id[k] == MT_NONE) {
                uint32_t sv[2] = { a, c };
                mid_id[k] = tb_vert_new(&b, q->a[k].mid, sv, NULL, 2);
                b.out.vsel[mid_id[k]] = m->vsel[a] && m->vsel[c];
            }
            vl[cnt] = mid_id[k];
            uv[cnt][0] = ua && uc ? 0.5f * (ua[0] + uc[0]) : 0.0f;
            uv[cnt][1] = ua && uc ? 0.5f * (ua[1] + uc[1]) : 0.0f;
            ismid[cnt++] = 1;
            nmid++;
        }
        bool is_new = f >= first_new;
        if (!nmid && (!is_new || cnt == 4 || cnt % 2)) {
            tb_face_copy(&b, f);
            continue;
        }
        if (!is_new || cnt % 2 || cnt < 6) {
            tb_face(&b, f, vl, (const float(*)[2])uv, cnt);
            continue;
        }
        int first_mid = -1;
        for (uint32_t i = 0; i < cnt && first_mid < 0; i++)
            if (ismid[i]) first_mid = (int)i;
        if (n == 4 && nmid == 2 && cnt == 6 && ismid[(first_mid + 3) % 6]) {
            // a strip's middle quad: cut lengthwise through its two middle vertices
            for (int h = 0; h < 2; h++) {
                uint32_t qv[4];
                float qu[4][2];
                for (int c = 0; c < 4; c++) {
                    int idx = (first_mid + 3 * h + c) % 6;
                    qv[c] = vl[idx];
                    qu[c][0] = uv[idx][0];
                    qu[c][1] = uv[idx][1];
                }
                tb_face(&b, f, qv, (const float(*)[2])qu, 4);
            }
            added++;
            continue;
        }
        // a corner patch (or any even polygon): quads around its center, each with one original corner
        vec3 c = v3(0, 0, 0);
        float cu[2] = { 0, 0 };
        for (uint32_t i = 0; i < cnt; i++) {
            c = v3_add(c, b.out.co[vl[i]]);
            cu[0] += uv[i][0];
            cu[1] += uv[i][1];
        }
        c = v3_scale(c, 1.0f / (float)cnt);
        cu[0] /= (float)cnt;
        cu[1] /= (float)cnt;
        uint32_t cv = tb_vert_new(&b, c, &m->loops[s], NULL, n);
        b.out.vsel[cv] = true;
        int st = first_mid >= 0 ? first_mid : 0;
        for (uint32_t t = 0; t < cnt / 2; t++) {
            uint32_t qv[4] = { cv };
            float qu[4][2] = { { cu[0], cu[1] } };
            for (int k = 0; k < 3; k++) {
                uint32_t idx = (uint32_t)(st + 2 * (int)t + k) % cnt;
                qv[k + 1] = vl[idx];
                qu[k + 1][0] = uv[idx][0];
                qu[k + 1][1] = uv[idx][1];
            }
            tb_face(&b, f, qv, (const float(*)[2])qu, 4);
        }
        added += cnt / 2 - 1;
    }
    free(mid_id), free(vl), free(uv), free(ismid);
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (b.copy_of[v] != MT_NONE) b.out.vsel[b.copy_of[v]] = m->vsel[v];
    tb_finish(&b, m);
    return added;
}

uint32_t mesh_bevel(Mesh* m, const BevelParams* p) {
    if (!m->face_count) return 0;
    Bevel bpv;
    Bevel* bp = &bpv;
    memset(bp, 0, sizeof *bp);
    bp->m = m;
    bp->p = p;
    bp->seg = p->segments < 1 ? 1 : (p->segments > 1000 ? 1000 : p->segments);
    bp->offset = p->offset_type == BEVEL_PERCENT ? p->offset_pct : p->offset;
    if (bp->offset <= 0.0f) return 0;
    float prof = clampf(p->profile, 0.0f, 1.0f);
    if (prof >= 0.950f) {
        bp->super_r = PRO_SQUARE_R;
    } else {
        bp->super_r = -logf(2.0f) / logf(sqrtf(prof));
        if (fabsf(bp->super_r - PRO_CIRCLE_R) < 1e-4f) bp->super_r = PRO_CIRCLE_R;
        else if (fabsf(bp->super_r - PRO_LINE_R) < 1e-4f) bp->super_r = PRO_LINE_R;
        else if (bp->super_r < 1e-4f || prof <= 0.0f) bp->super_r = PRO_SQUARE_IN_R;
    }
    if (!mesh_topo_build(&bp->t, m)) return 0;
    const MeshTopo* t = &bp->t;
    bp->fno = malloc(sizeof *bp->fno * (m->face_count + 1));
    bp->vno = malloc(sizeof *bp->vno * (m->vert_count + 1));
    bp->ebev = calloc(m->edge_count + 1, 1);
    bp->bv_of = malloc(sizeof *bp->bv_of * (m->vert_count + 1));
    if (!bp->fno || !bp->vno || !bp->ebev || !bp->bv_of || !spacing_init(&bp->sp, bp->seg, bp->super_r, prof)) {
        bevel_free(bp);
        return 0;
    }
    bp->sp.flat = clampf(p->flat, 0.0f, 1.0f);
    for (uint32_t f = 0; f < m->face_count; f++) bp->fno[f] = mesh_face_normal(m, f);
    mesh_vertex_normals(m, bp->vno);
    for (uint32_t v = 0; v < m->vert_count; v++) bp->bv_of[v] = -1;
    // what gets beveled
    uint32_t candidates = 0;
    if (p->vertices) {
        for (uint32_t v = 0; v < m->vert_count; v++) candidates += m->vsel[v];
    } else {
        for (uint32_t e = 0; e < m->edge_count; e++) {
            bool on = m->vsel[m->edges[e][0]] && m->vsel[m->edges[e][1]] && mt_ecount(t, e) == 2;
            if (on && p->use_weights) on = mesh_edge_bweight(m, e) > 0.0f;
            bp->ebev[e] = on;
            candidates += on;
        }
    }
    if (!candidates) {
        bevel_free(bp);
        return 0;
    }
    bp->bv = calloc(m->vert_count, sizeof *bp->bv);
    if (!bp->bv) {
        bevel_free(bp);
        return 0;
    }
    // BVerts; an end that can't be beveled takes its edges out (and so on until none changes)
    for (bool again = true; again;) {
        again = false;
        for (int b = 0; b < bp->bv_count; b++) {
            free(bp->bv[b].e);
            free(bp->bv[b].b);
        }
        bp->bv_count = 0;
        for (uint32_t v = 0; v < m->vert_count; v++) bp->bv_of[v] = -1;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            bool want = false;
            if (p->vertices) {
                want = m->vsel[v];
            } else {
                for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1] && !want; i++) want = bp->ebev[t->vedges[i]];
            }
            if (!want) continue;
            BVert* bv = &bp->bv[bp->bv_count];
            if (!bvert_init(bp, bv, v) || (!p->vertices && bv->selcount == 0)) {
                free(bv->e);
                free(bv->b);
                memset(bv, 0, sizeof *bv);
                if (!p->vertices)
                    for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1]; i++)
                        if (bp->ebev[t->vedges[i]]) {
                            bp->ebev[t->vedges[i]] = 0;
                            again = true;
                        }
                continue;
            }
            bp->bv_of[v] = bp->bv_count++;
        }
    }
    if (!bp->bv_count) {
        bevel_free(bp);
        return 0;
    }
    for (int b = 0; b < bp->bv_count; b++) set_offsets(bp, &bp->bv[b]);
    if (p->clamp_overlap) bevel_limit_offset(bp);
    for (int b = 0; b < bp->bv_count; b++) {
        BVert* bv = &bp->bv[b];
        build_boundary(bp, bv);
        for (int i = 0; i < bv->bcount; i++) set_profile_params(bp, bv, i);
        if (!p->vertices && bv->selcount == 1 && bv->ecount >= 3) {
            // the terminal edge: its profile goes into the plane of the two edges next to it
            for (int i = 0; i < bv->bcount; i++)
                if (bv->b[i].ebev >= 0) {
                    move_profile_plane(bp, &bv->b[i], bv->v);
                    break;
                }
        }
        bv->weld = bv->bcount == 2 && (p->vertices ? bv->ecount == 2 : bv->selcount == 2);
        if (bv->weld && !p->vertices && bv->b[0].ebev >= 0 && bv->b[1].ebev >= 0)
            move_weld_profile_planes(bp, bv, &bv->b[0], &bv->b[1]);
    }

    // Vertex meshes: positions of the boundary rows (profiles) and of the grid fills
    VMesh* vms = calloc((size_t)bp->bv_count, sizeof *vms);
    const Profile*** pros = calloc((size_t)bp->bv_count, sizeof *pros);
    TopoBuild b;
    if (!vms || !pros || !tb_begin(&b, m)) {
        free(vms);
        free(pros);
        bevel_free(bp);
        return 0;
    }
    int ns = bp->seg, ns2 = ns / 2;
    bool ok = true;
    for (int bi = 0; bi < bp->bv_count && ok; bi++) {
        BVert* bv = &bp->bv[bi];
        pros[bi] = malloc(sizeof(Profile*) * (size_t)bv->bcount);
        if (!pros[bi]) {
            ok = false;
            break;
        }
        for (int i = 0; i < bv->bcount; i++) pros[bi][i] = &bv->b[i].pro;
        VMesh* vm = &vms[bi];
        if (bv->kind == M_ADJ) {
            ok = adj_vmesh(bp, bv, pros[bi], vm);
            if (!ok) break;
            for (int i = 0; i < bv->bcount; i++) *vm_co(vm, i, 0, 0) = bv->b[i].co;
            vm_copy_equiv(vm);
        } else {
            ok = vm_alloc(vm, bv->bcount, ns, pros[bi]);
            if (!ok) break;
            for (int i = 0; i < bv->bcount; i++) {
                *vm_co(vm, i, 0, 0) = bv->b[i].co;
                for (int k = 1; k < ns; k++) {
                    vec3 co = profile_point(&bp->sp, &bv->b[i].pro, k, ns);
                    if (bv->weld) {
                        // the two profiles are one: their average (Blender's weld)
                        const BndV *b1 = &bv->b[0], *b2 = &bv->b[1];
                        vec3 va = profile_point(&bp->sp, &b1->pro, i == 0 ? k : ns - k, ns);
                        vec3 vb = profile_point(&bp->sp, &b2->pro, i == 0 ? ns - k : k, ns);
                        if (b1->ebev >= 0 && b2->ebev >= 0) co = mo_mid(va, vb);
                        else if (b1->ebev >= 0) co = va;
                        else co = vb;
                    }
                    *vm_canon_co(vm, i, 0, k) = co;
                }
            }
            vm_copy_equiv(vm);
        }
        // output vertices: the boundary vertices, the profile points that exist, the grid
        uint32_t sv = bv->v;
        for (int i = 0; i < bv->bcount; i++) *vm_canon_id(vm, i, 0, 0) = (int32_t)tb_vert_new(&b, bv->b[i].co, &sv, NULL, 1);
        for (int i = 0; i < bv->bcount; i++) {
            bool want = bv->kind == M_ADJ || bv->b[i].ebev >= 0;
            if (bv->weld && i == 1) want = false; // shared with profile 0
            if (bv->weld && i == 0) want = bv->b[0].ebev >= 0 || bv->b[1].ebev >= 0;
            if (!want) continue;
            for (int k = 1; k < ns; k++) {
                int32_t* id = vm_canon_id(vm, i, 0, k);
                if (*id < 0) *id = (int32_t)tb_vert_new(&b, *vm_canon_co(vm, i, 0, k), &sv, NULL, 1);
            }
        }
        if (bv->bcount == 2) // two boundary vertices: their two profiles are the same points, reversed
            for (int k = 1; k < ns; k++) {
                int32_t* a = vm_canon_id(vm, 0, 0, k);
                int32_t* c = vm_canon_id(vm, 1, 0, ns - k);
                if (*c < 0) *c = *a;
                else if (*a < 0) *a = *c;
            }
        if (bv->kind == M_ADJ)
            for (int i = 0; i < bv->bcount; i++)
                for (int j = 1; j <= ns2; j++)
                    for (int k = 0; k <= ns; k++) {
                        int32_t* id = vm_canon_id(vm, i, j, k);
                        if (*id < 0) *id = (int32_t)tb_vert_new(&b, *vm_canon_co(vm, i, j, k), &sv, NULL, 1);
                    }
    }
    // Quad Chamfer with an odd number of segments: the edges across the middle segment of every profile (and across
    // the middle column of the grid fills) get a vertex in their middle (quad_pass splits the faces through them)
    QuadSplits qs = { 0 };
    if (ok && p->quad && ns % 2) {
        ProfileSpacing sp2 = { 0 };
        bool have2 = spacing_init(&sp2, 2 * ns, bp->super_r, prof);
        sp2.flat = bp->sp.flat;
        for (int bi = 0; bi < bp->bv_count; bi++) {
            BVert* bv = &bp->bv[bi];
            VMesh* vm = &vms[bi];
            for (int i = 0; i < bv->bcount; i++) {
                bool adj = bv->kind == M_ADJ;
                if (!adj && bv->b[i].ebev < 0) {
                    // a profile of an unbeveled side: only when the weld shares it with a beveled one
                    if (!(bv->weld && (bv->b[0].ebev >= 0 || bv->b[1].ebev >= 0))) continue;
                }
                for (int j = 0; j <= (adj ? ns2 : 0); j++) {
                    int32_t a = *vm_canon_id(vm, i, j, ns2), c = *vm_canon_id(vm, i, j, ns2 + 1);
                    if (a < 0 || c < 0 || a == c) continue;
                    vec3 mid = mo_mid(*vm_canon_co(vm, i, j, ns2), *vm_canon_co(vm, i, j, ns2 + 1));
                    if (j == 0 && have2 && !bv->weld) mid = profile_point(&sp2, &bv->b[i].pro, 2 * ns2 + 1, 2 * ns);
                    qs_add(&qs, (uint32_t)a, (uint32_t)c, mid);
                }
            }
        }
        if (have2) spacing_free(&sp2);
    }
    if (!ok) {
        for (int bi = 0; bi < bp->bv_count; bi++) {
            vm_free(&vms[bi]);
            free(pros[bi]);
        }
        free(vms);
        free(pros);
        free(qs.a);
        tb_abort(&b);
        bevel_free(bp);
        return 0;
    }

    uint32_t new_faces = 0;
    OutFace of = { 0 };
    uint8_t fs_new_edge = 0, fs_new_vert = 0, fs_recon = 0;
    if (p->face_strength >= BEVEL_FS_NEW) {
        fs_new_vert = (uint8_t)(1 << MESH_FACE_STRENGTH_SHIFT);          // weak
        fs_new_edge = 0;                                                  // medium
        if (p->face_strength >= BEVEL_FS_AFFECTED) fs_recon = (uint8_t)(2 << MESH_FACE_STRENGTH_SHIFT); // strong
    }
    if (p->harden_normals) {
        fs_new_vert = (uint8_t)(1 << MESH_FACE_STRENGTH_SHIFT);
        fs_recon = (uint8_t)(2 << MESH_FACE_STRENGTH_SHIFT);
    }
    // 1. the original faces, with their corners at beveled vertices replaced
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        bool touched = false;
        for (uint32_t i = 0; i < n && !touched; i++) touched = bp->bv_of[m->loops[s + i]] >= 0;
        if (!touched) {
            tb_face_copy(&b, f);
            if (p->face_strength == BEVEL_FS_ALL || p->harden_normals) {
                uint32_t nf = b.out.face_count - 1;
                b.out.fflag[nf] = (uint8_t)((b.out.fflag[nf] & ~MESH_FACE_STRENGTH_MASK) | (2 << MESH_FACE_STRENGTH_SHIFT));
            }
            continue;
        }
        of.n = 0;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t l = s + i, v = m->loops[l];
            int32_t bvi = bp->bv_of[v];
            if (bvi < 0) {
                of_push(&of, tb_vert_copy_once(&b, v));
                continue;
            }
            BVert* bv = &bp->bv[bvi];
            VMesh* vm = &vms[bvi];
            uint32_t eout = t->le[l], ein = t->le[mt_lprev(t, l)];
            int ie = -1, iep = -1;
            for (int k = 0; k < bv->ecount; k++) {
                if (bv->e[k].e == eout) ie = k;
                if (bv->e[k].e == ein) iep = k;
            }
            if (ie < 0 || iep < 0) continue;
            int ecn = bv->ecount;
            bool go_ccw;
            if ((ie + ecn - 1) % ecn == iep) {
                go_ccw = (iep + ecn - 1) % ecn == ie ? bv->e[ie].fnext != f : true;
            } else if ((iep + ecn - 1) % ecn == ie) {
                go_ccw = false;
            } else {
                go_ccw = false;
            }
            int vstart = go_ccw ? bv->e[iep].rightv : bv->e[iep].leftv;
            int vend = go_ccw ? bv->e[ie].leftv : bv->e[ie].rightv;
            if (vstart < 0 || vend < 0) continue;
            int bvx = vstart;
            of_push(&of, (uint32_t)*vm_canon_id(vm, bvx, 0, 0));
            int guard = 0;
            while (bvx != vend && guard++ <= bv->bcount) {
                if (go_ccw) {
                    for (int k = 1; k <= ns; k++) {
                        int32_t id = *vm_canon_id(vm, bvx, 0, k);
                        if (id >= 0) of_push(&of, (uint32_t)id);
                    }
                    bvx = (bvx + 1) % bv->bcount;
                } else {
                    int ip = (bvx + bv->bcount - 1) % bv->bcount;
                    for (int k = ns - 1; k >= 0; k--) {
                        int32_t id = *vm_canon_id(vm, ip, 0, k);
                        if (id >= 0) of_push(&of, (uint32_t)id);
                    }
                    bvx = ip;
                }
            }
        }
        of_close(&of);
        if (of.n >= 3) {
            float (*uv)[2] = malloc(sizeof *uv * of.n);
            if (uv)
                for (uint32_t i = 0; i < of.n; i++) mesh_face_uv_at(m, f, b.out.co[of.v[i]], uv[i]);
            tb_face(&b, f, of.v, (const float(*)[2])uv, of.n);
            free(uv);
            if (fs_recon) {
                uint32_t nf = b.out.face_count - 1;
                b.out.fflag[nf] = (uint8_t)((b.out.fflag[nf] & ~MESH_FACE_STRENGTH_MASK) | fs_recon);
            }
        }
    }
    // the kept edges between a boundary vertex sliding on an unbeveled edge and the far vertex keep that edge's data
    for (int bi = 0; bi < bp->bv_count; bi++) {
        BVert* bv = &bp->bv[bi];
        for (int i = 0; i < bv->ecount; i++) {
            EHalf* e = &bv->e[i];
            if (e->is_bev || e->leftv < 0 || e->leftv != e->rightv) continue;
            int32_t ob = bp->bv_of[e->other];
            uint32_t far = MT_NONE;
            if (ob < 0) {
                far = b.copy_of[e->other];
            } else {
                const BVert* obv = &bp->bv[ob];
                for (int k = 0; k < obv->ecount; k++)
                    if (obv->e[k].e == e->e && obv->e[k].leftv >= 0 && obv->e[k].leftv == obv->e[k].rightv)
                        far = (uint32_t)*vm_canon_id(&vms[ob], obv->e[k].leftv, 0, 0);
            }
            if (far != MT_NONE) tb_edge_from(&b, (uint32_t)*vm_canon_id(&vms[bi], e->leftv, 0, 0), far, e->e);
        }
    }
    uint32_t first_new_face = b.out.face_count;
    // 2. the strips along the beveled edges
    for (uint32_t e = 0; e < m->edge_count && !p->vertices; e++) {
        if (!bp->ebev[e]) continue;
        uint32_t v1 = m->edges[e][0], v2 = m->edges[e][1];
        int32_t b1i = bp->bv_of[v1], b2i = bp->bv_of[v2];
        if (b1i < 0 || b2i < 0) continue;
        BVert *bv1 = &bp->bv[b1i], *bv2 = &bp->bv[b2i];
        const EHalf *e1 = NULL, *e2 = NULL;
        for (int k = 0; k < bv1->ecount; k++)
            if (bv1->e[k].e == e) e1 = &bv1->e[k];
        for (int k = 0; k < bv2->ecount; k++)
            if (bv2->e[k].e == e) e2 = &bv2->e[k];
        if (!e1 || !e2 || e1->leftv < 0 || e2->leftv < 0) continue;
        int i1 = e1->leftv, i2 = e2->leftv;
        vec3 ref = v3_add(bp->fno[e1->fprev != MT_NONE ? e1->fprev : e1->fnext], bp->fno[e1->fnext != MT_NONE ? e1->fnext : e1->fprev]);
        uint8_t flag = mesh_edge_seam(m, e) ? MESH_EDGE_SEAM : 0;
        if (p->mark_seam) flag |= MESH_EDGE_SEAM;
        for (int k = 0; k < ns; k++) {
            of.n = 0;
            int32_t q[4] = { *vm_canon_id(&vms[b1i], i1, 0, k), *vm_canon_id(&vms[b1i], i1, 0, k + 1),
                             *vm_canon_id(&vms[b2i], i2, 0, ns - k - 1), *vm_canon_id(&vms[b2i], i2, 0, ns - k) };
            if (q[0] < 0 || q[1] < 0 || q[2] < 0 || q[3] < 0) continue;
            for (int c = 0; c < 4; c++) of_push(&of, (uint32_t)q[c]);
            uint32_t rep = (k < ns / 2 || (ns % 2 && k == ns / 2 && 0)) ? e1->fprev : e1->fnext;
            if (rep == MT_NONE) rep = e1->fprev != MT_NONE ? e1->fprev : e1->fnext;
            emit_face(bp, &b, &of, rep, ref, fs_new_edge);
            new_faces++;
        }
        // the strip's long sides: sharp (mark_sharp), seams where the edge was one
        int32_t l1 = *vm_canon_id(&vms[b1i], i1, 0, 0), r1 = *vm_canon_id(&vms[b1i], i1, 0, ns);
        int32_t l2 = *vm_canon_id(&vms[b2i], i2, 0, 0), r2 = *vm_canon_id(&vms[b2i], i2, 0, ns);
        uint8_t side = (uint8_t)(flag | (p->mark_sharp || p->harden_normals ? MESH_EDGE_SHARP : 0));
        if (side) {
            tb_edge_data(&b, (uint32_t)l1, (uint32_t)r2, side, 0.0f, 0.0f);
            tb_edge_data(&b, (uint32_t)r1, (uint32_t)l2, side, 0.0f, 0.0f);
        }
    }
    // 3. the vertex meshes
    for (int bi = 0; bi < bp->bv_count; bi++) {
        BVert* bv = &bp->bv[bi];
        VMesh* vm = &vms[bi];
        if (bv->kind == M_NONE) continue;
        vec3 ref = bv->no;
        // the face to take attributes from: the fan face nearest the vertex mesh's middle
        vec3 mid = v3(0, 0, 0);
        for (int i = 0; i < bv->bcount; i++) mid = v3_add(mid, bv->b[i].co);
        mid = v3_scale(mid, 1.0f / (float)bv->bcount);
        uint32_t rep = MT_NONE;
        float best = 1e30f;
        for (int i = 0; i < bv->ecount; i++) {
            uint32_t ff = bv->e[i].fnext;
            if (ff == MT_NONE) continue;
            float d = mo_dist(mesh_face_center(m, ff), mid);
            if (d < best) {
                best = d;
                rep = ff;
            }
        }
        if (bv->kind == M_POLY || (bv->kind == M_TRI_FAN && ns == 1 && bv->bcount <= 3)) {
            of.n = 0;
            for (int i = 0; i < bv->bcount; i++)
                for (int k = 0; k < ns; k++) {
                    int32_t id = *vm_canon_id(vm, i, 0, k);
                    if (id >= 0) of_push(&of, (uint32_t)id);
                }
            emit_face(bp, &b, &of, rep, ref, fs_new_vert | MESH_FACE_BEVEL_CORNER);
            new_faces++;
        } else if (bv->kind == M_TRI_FAN && p->quad) {
            // Quad Chamfer: one polygon (quad_pass makes quads of it when it has an even number of sides)
            of.n = 0;
            for (int i = 0; i < bv->bcount; i++)
                for (int k = 0; k < ns; k++) {
                    int32_t id = *vm_canon_id(vm, i, 0, k);
                    if (id >= 0) of_push(&of, (uint32_t)id);
                }
            emit_face(bp, &b, &of, rep, ref, fs_new_vert | MESH_FACE_BEVEL_CORNER);
            new_faces++;
        } else if (bv->kind == M_TRI_FAN) {
            OutFace ring = { 0 };
            for (int i = 0; i < bv->bcount; i++)
                for (int k = 0; k < ns; k++) {
                    int32_t id = *vm_canon_id(vm, i, 0, k);
                    if (id >= 0) of_push(&ring, (uint32_t)id);
                }
            for (uint32_t i = 0; i + 2 < ring.n; i++) { // a fan from the ring's last vertex, as Blender's trifan
                of.n = 0;
                of_push(&of, ring.v[ring.n - 1]);
                of_push(&of, ring.v[i]);
                of_push(&of, ring.v[i + 1]);
                emit_face(bp, &b, &of, rep, ref, fs_new_vert | MESH_FACE_BEVEL_CORNER);
                new_faces++;
            }
            free(ring.v);
        } else if (bv->kind == M_ADJ) {
            int odd = ns % 2;
            for (int i = 0; i < bv->bcount; i++)
                for (int j = 0; j < ns2; j++)
                    for (int k = 0; k < ns2 + odd; k++) {
                        of.n = 0;
                        of_push(&of, (uint32_t)*vm_canon_id(vm, i, j, k));
                        of_push(&of, (uint32_t)*vm_canon_id(vm, i, j, k + 1));
                        of_push(&of, (uint32_t)*vm_canon_id(vm, i, j + 1, k + 1));
                        of_push(&of, (uint32_t)*vm_canon_id(vm, i, j + 1, k));
                        emit_face(bp, &b, &of, rep, ref, fs_new_vert | MESH_FACE_BEVEL_CORNER);
                        new_faces++;
                    }
            if (odd) {
                of.n = 0;
                for (int i = 0; i < bv->bcount; i++) of_push(&of, (uint32_t)*vm_canon_id(vm, i, ns2, ns2));
                emit_face(bp, &b, &of, rep, ref, fs_new_vert | MESH_FACE_BEVEL_CORNER);
                new_faces++;
            }
        }
    }
    free(of.v);
    for (int bi = 0; bi < bp->bv_count; bi++) {
        vm_free(&vms[bi]);
        free(pros[bi]);
    }
    free(vms);
    free(pros);
    bool harden = p->harden_normals;
    bevel_free(bp);
    if (!new_faces) {
        free(qs.a);
        tb_abort(&b);
        return 0;
    }
    tb_finish(&b, m);
    if (p->quad) new_faces += quad_pass(m, &qs, first_new_face);
    free(qs.a);
    if (harden) {
        // Blender's Harden Normals: the bevel faces shade with the normals of the flat faces next to them. Here: the
        // Weighted Normal with Face Influence (bevel faces weak, the others strong) over smooth bevel faces.
        MeshWeightedNormal wn = m->wn;
        if (!wn.on) mesh_wnormal_defaults(&wn);
        wn.on = true;
        wn.face_influence = true;
        wn.keep_sharp = true;
        mesh_set_smooth(m, true);
        mesh_set_wnormal(m, &wn);
    }
    return new_faces;
}
