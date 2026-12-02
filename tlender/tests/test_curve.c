// Curve objects (tlender_tests curve): the evaluated mesh against Blender 5.1's obj.to_mesh() for every case of
// tests/data/curve/curve_ref_v501.txt (tools/curve_ref.py), the handles Blender computes, the scene integration
// (Add menu, duplicate, delete, undo copies, .tlend v32, convert) and the evaluation speed.
#include "curve.h"
#include "curve_edit.h"

#define CURVE_REF_MAX_OBJS 4

typedef struct CurveRefMesh {
    int nv, ne, nf, nuv;
    float* v;            // 3 per vertex
    int* fstart;         // nf + 1
    int* fv;             // face vertices
    uint8_t* fsmooth;
    int* fmat;
    float* fuv;          // 2 per face corner (when nuv)
    int* edges;          // 2 per edge, sorted
} CurveRefMesh;

typedef struct CurveRefCase {
    char name[96];
    int nobj;
    Curve cu[CURVE_REF_MAX_OBJS];
    int bevel_obj, taper_obj; // of the first curve
    float bevel_scale[2];
    CurveRefMesh mesh;
} CurveRefCase;

static void curve_ref_free(CurveRefCase* c) {
    for (int i = 0; i < c->nobj; i++) curve_free(&c->cu[i]);
    free(c->mesh.v), free(c->mesh.fstart), free(c->mesh.fv), free(c->mesh.fsmooth), free(c->mesh.fmat);
    free(c->mesh.fuv), free(c->mesh.edges);
    memset(c, 0, sizeof *c);
}

static char* cv_line(FILE* f, char* buf, size_t cap) {
    for (;;) {
        if (!fgets(buf, (int)cap, f)) return NULL;
        if (buf[0] != '#') return buf;
    }
}

// Reads the next case (false at the end of the file).
static bool curve_ref_read(FILE* f, CurveRefCase* c) {
    static char buf[1 << 20];
    memset(c, 0, sizeof *c);
    if (!cv_line(f, buf, sizeof buf)) return false;
    if (sscanf(buf, "case %95s %d", c->name, &c->nobj) != 2 || c->nobj < 1 || c->nobj > CURVE_REF_MAX_OBJS) return false;
    for (int o = 0; o < c->nobj; o++) {
        Curve* cu = &c->cu[o];
        curve_reset(cu);
        int is3d, resu, renu, twist, fill, caps, bevres, bevmode, tapmode, maptaper, bev, tap, nsp;
        float tsmooth, offset, ext, depth, bsx, bsy;
        if (!cv_line(f, buf, sizeof buf) ||
            sscanf(buf, "cu %d %d %d %d %f %d %d %f %f %f %d %d %d %d %d %d %f %f %d", &is3d, &resu, &renu, &twist,
                   &tsmooth, &fill, &caps, &offset, &ext, &depth, &bevres, &bevmode, &tapmode, &maptaper, &bev, &tap,
                   &bsx, &bsy, &nsp) != 19)
            return false;
        cu->is_3d = is3d != 0;
        cu->resolu = resu;
        cu->resolu_ren = renu;
        cu->twist_mode = twist;
        cu->twist_smooth = tsmooth;
        cu->fill = (uint8_t)fill;
        cu->fill_caps = caps != 0;
        cu->offset = offset;
        cu->extrude = ext;
        cu->bevel_depth = depth;
        cu->bevel_res = bevres;
        cu->bevel_mode = bevmode;
        cu->taper_mode = tapmode;
        cu->map_taper = maptaper != 0;
        if (o == 0) {
            c->bevel_obj = bev;
            c->taper_obj = tap;
            c->bevel_scale[0] = bsx;
            c->bevel_scale[1] = bsy;
        }
        for (int s = 0; s < nsp; s++) {
            int type, cyc, endp, bez, order, res, smooth, mat, ti, ri, np;
            if (!cv_line(f, buf, sizeof buf) || sscanf(buf, "sp %d %d %d %d %d %d %d %d %d %d %d", &type, &cyc, &endp,
                                                       &bez, &order, &res, &smooth, &mat, &ti, &ri, &np) != 11)
                return false;
            CurveSpline* sp = curve_add_spline(cu, type);
            if (!sp) return false;
            sp->cyclic = cyc != 0;
            sp->endpoint = endp != 0;
            sp->bezier = bez != 0;
            sp->order = (uint8_t)(order > 0 ? order : 4);
            sp->resolu = res;
            sp->smooth = smooth != 0;
            sp->mat = (uint16_t)mat;
            sp->tilt_interp = (uint8_t)ti;
            sp->radius_interp = (uint8_t)ri;
            for (int k = 0; k < np; k++) {
                CurvePoint* p = spline_add_point(sp);
                int h1, h2;
                if (!p || !cv_line(f, buf, sizeof buf) ||
                    sscanf(buf, "p %f %f %f %f %f %f %f %f %f %d %d %f %f %f", &p->co.x, &p->co.y, &p->co.z, &p->h1.x,
                           &p->h1.y, &p->h1.z, &p->h2.x, &p->h2.y, &p->h2.z, &h1, &h2, &p->w, &p->tilt, &p->radius) != 14)
                    return false;
                p->ht1 = (uint8_t)h1;
                p->ht2 = (uint8_t)h2;
            }
        }
    }
    CurveRefMesh* m = &c->mesh;
    if (!cv_line(f, buf, sizeof buf) || sscanf(buf, "mesh %d %d %d %d", &m->nv, &m->ne, &m->nf, &m->nuv) != 4) return false;
    m->v = malloc(sizeof(float) * 3 * (size_t)(m->nv + 1));
    m->fstart = calloc((size_t)m->nf + 1, sizeof(int));
    m->fsmooth = calloc((size_t)m->nf + 1, 1);
    m->fmat = calloc((size_t)m->nf + 1, sizeof(int));
    m->edges = malloc(sizeof(int) * 2 * (size_t)(m->ne + 1));
    int fv_cap = 4 * m->nf + 16;
    m->fv = malloc(sizeof(int) * (size_t)fv_cap);
    m->fuv = malloc(sizeof(float) * 2 * (size_t)fv_cap);
    if (!m->v || !m->fstart || !m->fsmooth || !m->fmat || !m->edges || !m->fv || !m->fuv) return false;
    for (int i = 0; i < m->nv; i++)
        if (!cv_line(f, buf, sizeof buf) || sscanf(buf, "v %f %f %f", &m->v[3 * i], &m->v[3 * i + 1], &m->v[3 * i + 2]) != 3)
            return false;
    int k = 0;
    for (int i = 0; i < m->nf; i++) {
        int sm, mat, n, used = 0;
        if (!cv_line(f, buf, sizeof buf) || sscanf(buf, "f %d %d %d %n", &sm, &mat, &n, &used) != 3) return false;
        m->fsmooth[i] = (uint8_t)sm;
        m->fmat[i] = mat;
        m->fstart[i] = k;
        if (k + n > fv_cap) return false;
        const char* q = buf + used;
        for (int j = 0; j < n; j++) m->fv[k + j] = (int)strtol(q, (char**)&q, 10);
        for (int j = 0; j < n && m->nuv; j++) {
            m->fuv[2 * (k + j)] = strtof(q, (char**)&q);
            m->fuv[2 * (k + j) + 1] = strtof(q, (char**)&q);
        }
        k += n;
    }
    m->fstart[m->nf] = k;
    if (!cv_line(f, buf, sizeof buf) || buf[0] != 'e') return false;
    const char* q = buf + 1;
    for (int i = 0; i < 2 * m->ne; i++) m->edges[i] = (int)strtol(q, (char**)&q, 10);
    if (!cv_line(f, buf, sizeof buf) || strncmp(buf, "end", 3) != 0) return false;
    return true;
}

static float cv_dist3(const float* a, vec3 b) {
    float dx = a[0] - b.x, dy = a[1] - b.y, dz = a[2] - b.z;
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

static int cmp_int2(const void* a, const void* b) {
    const int *x = a, *y = b;
    return x[0] != y[0] ? (x[0] < y[0] ? -1 : 1) : (x[1] < y[1] ? -1 : (x[1] > y[1]));
}

// The edges of a Tlender mesh as sorted pairs (face edges and loose edges).
static int curve_mesh_edges(const Mesh* m, int** out) {
    int n = (int)(m->edge_count + m->loose_count);
    int* e = malloc(sizeof(int) * 2 * (size_t)(n + 1));
    if (!e) return 0;
    int k = 0;
    for (uint32_t i = 0; i < m->edge_count; i++) {
        uint32_t a = m->edges[i][0], b = m->edges[i][1];
        e[2 * k] = (int)(a < b ? a : b), e[2 * k + 1] = (int)(a < b ? b : a), k++;
    }
    for (uint32_t i = 0; i < m->loose_count; i++) {
        uint32_t a = m->loose[i][0], b = m->loose[i][1];
        e[2 * k] = (int)(a < b ? a : b), e[2 * k + 1] = (int)(a < b ? b : a), k++;
    }
    qsort(e, (size_t)k, sizeof(int) * 2, cmp_int2);
    *out = e;
    return k;
}

// Area vector (twice the area along the normal) of a face of the reference / of the Tlender mesh.
static vec3 ref_face_area(const CurveRefMesh* r, int f) {
    vec3 s = v3(0, 0, 0);
    int a = r->fstart[f], n = r->fstart[f + 1] - a;
    for (int i = 0; i < n; i++) {
        const float *p = &r->v[3 * r->fv[a + i]], *q = &r->v[3 * r->fv[a + (i + 1) % n]];
        s = v3_add(s, v3_cross(v3(p[0], p[1], p[2]), v3(q[0], q[1], q[2])));
    }
    return s;
}

static vec3 mesh_face_area_vec(const Mesh* m, uint32_t f) {
    vec3 s = v3(0, 0, 0);
    uint32_t a = m->face_start[f], n = m->face_size[f];
    for (uint32_t i = 0; i < n; i++)
        s = v3_add(s, v3_cross(m->co[m->loops[a + i]], m->co[m->loops[a + (i + 1) % n]]));
    return s;
}

// Compares one case; returns the largest vertex distance (or a huge value when the topology differs).
static float curve_ref_compare(const CurveRefCase* c, const Mesh* m, bool verbose) {
    const CurveRefMesh* r = &c->mesh;
    char what[160] = "";
    float worst = 0.0f;
    if ((int)m->vert_count != r->nv) {
        snprintf(what, sizeof what, "%u vértices (Blender %d)", m->vert_count, r->nv);
        worst = 1e9f;
    } else {
        for (int i = 0; i < r->nv; i++) {
            float d = cv_dist3(&r->v[3 * i], m->co[i]);
            if (d > worst) {
                worst = d;
                snprintf(what, sizeof what, "vértice %d: (%.5f %.5f %.5f), Blender (%.5f %.5f %.5f)", i, m->co[i].x,
                         m->co[i].y, m->co[i].z, r->v[3 * i], r->v[3 * i + 1], r->v[3 * i + 2]);
            }
        }
    }
    bool faces_ok = (int)m->face_count == r->nf;
    if (worst < 1e8f && faces_ok) {
        // Quads (the bevel surfaces) in order, exactly; triangles (the fills, Blender's scanfill) as a whole: same
        // count, vertices, area vector and smooth flag per run of consecutive triangles.
        vec3 tri_a = v3(0, 0, 0), tri_b = v3(0, 0, 0);
        for (int f = 0; f < r->nf && faces_ok; f++) {
            int a = r->fstart[f], n = r->fstart[f + 1] - a;
            if ((int)m->face_size[f] != n) {
                faces_ok = false;
                snprintf(what, sizeof what, "face %d com %u cantos (Blender %d)", f, m->face_size[f], n);
                break;
            }
            bool smooth = mesh_face_smooth(m, (uint32_t)f);
            if (smooth != (r->fsmooth[f] != 0) || (int)m->face_mat[f] != r->fmat[f]) {
                faces_ok = false;
                snprintf(what, sizeof what, "face %d: suave %d material %d (Blender %d %d)", f, smooth, m->face_mat[f],
                         r->fsmooth[f], r->fmat[f]);
                break;
            }
            if (n == 3) {
                tri_a = v3_add(tri_a, ref_face_area(r, f));
                tri_b = v3_add(tri_b, mesh_face_area_vec(m, (uint32_t)f));
                continue;
            }
            for (int j = 0; j < n; j++)
                if ((int)m->loops[m->face_start[f] + (uint32_t)j] != r->fv[a + j]) {
                    faces_ok = false;
                    snprintf(what, sizeof what, "face %d difere", f);
                }
            for (int j = 0; j < n && faces_ok && r->nuv; j++) {
                const float* uv = m->uv[m->face_start[f] + (uint32_t)j];
                if (fabsf(uv[0] - r->fuv[2 * (a + j)]) > 1e-4f || fabsf(uv[1] - r->fuv[2 * (a + j) + 1]) > 1e-4f) {
                    faces_ok = false;
                    snprintf(what, sizeof what, "UV da face %d canto %d: (%.4f %.4f), Blender (%.4f %.4f)", f, j, uv[0],
                             uv[1], r->fuv[2 * (a + j)], r->fuv[2 * (a + j) + 1]);
                }
            }
        }
        if (faces_ok && v3_len(v3_sub(tri_a, tri_b)) > 1e-3f * (1.0f + v3_len(tri_a))) {
            faces_ok = false;
            snprintf(what, sizeof what, "área dos triângulos (%.4f %.4f %.4f), Blender (%.4f %.4f %.4f)", tri_b.x, tri_b.y,
                     tri_b.z, tri_a.x, tri_a.y, tri_a.z);
        }
    } else if (!faces_ok && worst < 1e8f) {
        snprintf(what, sizeof what, "%u faces (Blender %d)", m->face_count, r->nf);
    }
    if (!faces_ok) worst = 1e9f;
    if (worst < 1e8f) { // edges: exact without fills (with them the triangulation's diagonals differ)
        bool tris = false;
        for (int f = 0; f < r->nf; f++) tris |= r->fstart[f + 1] - r->fstart[f] == 3;
        int* e = NULL;
        int ne = curve_mesh_edges(m, &e);
        if (!tris && (ne != r->ne || memcmp(e, r->edges, sizeof(int) * 2 * (size_t)ne) != 0)) {
            snprintf(what, sizeof what, "%d arestas (Blender %d) ou pares diferentes", ne, r->ne);
            worst = 1e9f;
        }
        free(e);
    }
    if (verbose || worst > 1e-4f) printf("    %s: %s (desvio %.3g)\n", c->name, what[0] ? what : "ok", worst);
    if (getenv("TLENDER_CURVE_ROWS") && r->nv == (int)m->vert_count) { // twist difference of each bevel ring
        int P = atoi(getenv("TLENDER_CURVE_ROWS"));
        for (int row = 0; P > 0 && (row + 1) * P <= r->nv; row++) {
            vec3 c = v3(0, 0, 0);
            for (int k = 0; k < P; k++) c = v3_add(c, v3(r->v[3 * (row * P + k)], r->v[3 * (row * P + k) + 1], r->v[3 * (row * P + k) + 2]));
            c = v3_scale(c, 1.0f / (float)P);
            const float* b0 = &r->v[3 * row * P];
            vec3 a = v3_sub(m->co[row * P], c), b = v3_sub(v3(b0[0], b0[1], b0[2]), c);
            float ang = acosf(clampf(v3_dot(v3_norm(a), v3_norm(b)), -1.0f, 1.0f));
            printf("      anel %d: %.4f rad\n", row, ang);
        }
    }
    if (getenv("TLENDER_CURVE_DUMP")) { // vertices side by side, and the faces
        for (int i = 0; i < r->nv || i < (int)m->vert_count; i++) {
            printf("      v%-4d", i);
            if (i < (int)m->vert_count) printf(" %9.5f %9.5f %9.5f", m->co[i].x, m->co[i].y, m->co[i].z);
            else printf(" %29s", "");
            if (i < r->nv) printf("   | %9.5f %9.5f %9.5f", r->v[3 * i], r->v[3 * i + 1], r->v[3 * i + 2]);
            printf("\n");
        }
        for (uint32_t f = 0; f < m->face_count; f++) {
            printf("      f%-4u", f);
            for (uint32_t j = 0; j < m->face_size[f]; j++) printf(" %u", m->loops[m->face_start[f] + j]);
            printf("\n");
        }
        for (int f = 0; f < r->nf; f++) {
            printf("      F%-4d", f);
            for (int j = r->fstart[f]; j < r->fstart[f + 1]; j++) printf(" %d", r->fv[j]);
            printf("\n");
        }
    }
    return worst;
}

static void curve_ref_links(const CurveRefCase* c, CurveEvalLinks* l) {
    memset(l, 0, sizeof *l);
    l->bevel = c->bevel_obj > 0 && c->bevel_obj < c->nobj ? &c->cu[c->bevel_obj] : NULL;
    l->bevel_scale[0] = c->bevel_scale[0];
    l->bevel_scale[1] = c->bevel_scale[1];
    l->taper = c->taper_obj > 0 && c->taper_obj < c->nobj ? &c->cu[c->taper_obj] : NULL;
}

static void test_curve_reference(void) {
    printf("curvas contra o Blender 5.1 (to_mesh)\n");
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/curve/curve_ref_v501.txt", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "r");
    CHECK(f != NULL, "abrir %s", path);
    if (!f) return;
    bool verbose = getenv("TLENDER_CURVE_VERBOSE") != NULL;
    const char* only = getenv("TLENDER_CURVE_CASE");
    static CurveRefCase c;
    int cases = 0, handles = 0;
    while (curve_ref_read(f, &c)) {
        if (only && !strstr(c.name, only)) {
            curve_ref_free(&c);
            continue;
        }
        cases++;
        // The handles Blender computed: auto and vector ones recalculated from the knots come out the same.
        for (int o = 0; o < c.nobj; o++)
            for (int s = 0; s < c.cu[o].spline_count; s++) {
                CurveSpline* sp = &c.cu[o].splines[s];
                if (sp->type != CURVE_BEZIER) continue;
                CurveSpline t = *sp;
                t.pts = malloc(sizeof *t.pts * (size_t)sp->count);
                if (!t.pts) continue;
                memcpy(t.pts, sp->pts, sizeof *t.pts * (size_t)sp->count);
                for (int k = 0; k < t.count; k++) { // forget the computed ones
                    if (t.pts[k].ht1 == CV_HANDLE_AUTO || t.pts[k].ht1 == CV_HANDLE_VECTOR) t.pts[k].h1 = v3(9, 9, 9);
                    if (t.pts[k].ht2 == CV_HANDLE_AUTO || t.pts[k].ht2 == CV_HANDLE_VECTOR) t.pts[k].h2 = v3(9, 9, 9);
                }
                spline_handles_calc(&t);
                float worst = 0.0f;
                for (int k = 0; k < t.count; k++) {
                    worst = fmaxf(worst, v3_len(v3_sub(t.pts[k].h1, sp->pts[k].h1)));
                    worst = fmaxf(worst, v3_len(v3_sub(t.pts[k].h2, sp->pts[k].h2)));
                }
                CHECK(worst < 1e-4f, "%s: alças calculadas a %.3g das do Blender", c.name, worst);
                handles++;
                free(t.pts);
            }
        CurveEvalLinks links;
        curve_ref_links(&c, &links);
        Mesh m;
        memset(&m, 0, sizeof m);
        bool ok = curve_to_mesh(&c.cu[0], &links, false, &m);
        CHECK(ok, "%s: avaliar", c.name);
        float worst = ok ? curve_ref_compare(&c, &m, verbose) : 1e9f;
        CHECK(worst < 1e-4f, "%s: malha igual à do Blender (desvio %.3g)", c.name, worst);
        if (ok && c.mesh.nf > 0) CHECK(mesh_has_uv(&m) == (c.mesh.nuv > 0), "%s: mapa UV", c.name);
        mesh_free(&m);
        curve_ref_free(&c);
    }
    fclose(f);
    CHECK(cases >= (only ? 1 : 80), "%d casos lidos", cases);
    printf("  %d casos, %d splines Bézier com alças\n", cases, handles);
}

// Many beveled Bezier tubes (cables): splines x points, resolution res, round bevel of bevel_res.
static void build_cables(Curve* cu, int splines, int points, int res, int bevel_res) {
    curve_reset(cu);
    cu->bevel_depth = 0.02f;
    cu->bevel_res = bevel_res;
    cu->fill_caps = true;
    for (int s = 0; s < splines; s++) {
        CurveSpline* sp = curve_add_spline(cu, CURVE_BEZIER);
        sp->resolu = res;
        float ox = (float)(s % 64) * 0.1f, oy = (float)(s / 64) * 0.1f;
        for (int i = 0; i < points; i++) {
            CurvePoint* p = spline_add_point(sp);
            p->co = v3(ox + 0.03f * sinf((float)i + (float)s), oy + 0.02f * cosf((float)i * 1.3f), (float)i * 0.25f);
            p->tilt = 0.1f * (float)i;
        }
    }
    curve_changed(cu);
}

static bool meshes_equal(const Mesh* a, const Mesh* b, float tol) {
    if (a->vert_count != b->vert_count || a->face_count != b->face_count || a->loop_count != b->loop_count ||
        a->loose_count != b->loose_count)
        return false;
    for (uint32_t i = 0; i < a->vert_count; i++)
        if (v3_len(v3_sub(a->co[i], b->co[i])) > tol) return false;
    for (uint32_t l = 0; l < a->loop_count; l++)
        if (a->loops[l] != b->loops[l]) return false;
    return true;
}

// The cache: editing one point re-evaluates its spline only and gives the same mesh as a full evaluation.
static void test_curve_cache(void) {
    printf("curvas: cache por spline\n");
    static Curve cu;
    build_cables(&cu, 40, 6, 6, 2);
    Mesh full, cached, out;
    memset(&full, 0, sizeof full);
    memset(&cached, 0, sizeof cached);
    memset(&out, 0, sizeof out);
    bool in_place = true;
    CHECK(curve_mesh_update(&cu, NULL, &cached, &out, &in_place) && !in_place, "primeira avaliação: malha nova");
    mesh_free(&cached);
    cached = out;
    memset(&out, 0, sizeof out);
    CHECK(curve_to_mesh(&cu, NULL, false, &full) && meshes_equal(&full, &cached, 0.0f), "com cache = sem cache");
    // move a point: in place, the same as a full evaluation
    cu.splines[7].pts[3].co.x += 0.05f;
    curve_changed(&cu);
    CHECK(curve_mesh_update(&cu, NULL, &cached, &out, &in_place) && in_place, "mover um ponto: vértices no lugar");
    mesh_free(&full);
    memset(&full, 0, sizeof full);
    CHECK(curve_to_mesh(&cu, NULL, false, &full) && meshes_equal(&full, &cached, 0.0f), "mover: igual à avaliação inteira");
    // add a point: a new layout
    CurvePoint* p = spline_add_point(&cu.splines[3]);
    p->co = v3(0.3f, 0.0f, 2.0f);
    curve_changed(&cu);
    CHECK(curve_mesh_update(&cu, NULL, &cached, &out, &in_place) && !in_place, "ponto novo: malha nova");
    mesh_free(&full);
    memset(&full, 0, sizeof full);
    CHECK(curve_to_mesh(&cu, NULL, false, &full) && meshes_equal(&full, &out, 0.0f), "ponto novo: igual à avaliação inteira");
    // settings: every spline again
    cu.bevel_res = 3;
    curve_changed(&cu);
    mesh_free(&cached);
    cached = out;
    memset(&out, 0, sizeof out);
    CHECK(curve_mesh_update(&cu, NULL, &cached, &out, &in_place) && !in_place, "resolução do bevel: malha nova");
    mesh_free(&full);
    memset(&full, 0, sizeof full);
    CHECK(curve_to_mesh(&cu, NULL, false, &full) && meshes_equal(&full, &out, 0.0f), "bevel: igual à avaliação inteira");
    // a 2D curve (holes tie the splines together) through the cache
    static Curve c2;
    curve_reset(&c2);
    c2.is_3d = false;
    c2.fill = CURVE_FILL_FRONT | CURVE_FILL_BACK;
    c2.extrude = 0.1f;
    for (int k = 0; k < 2; k++) {
        CurveSpline* sp = curve_add_spline(&c2, CURVE_POLY);
        sp->cyclic = true;
        float r = k ? 0.4f : 1.0f;
        for (int i = 0; i < 8; i++) spline_add_point(sp)->co = v3(r * cosf((float)i * 0.785f), r * sinf((float)i * 0.785f), 0);
    }
    curve_changed(&c2);
    Mesh a, b, o2;
    memset(&a, 0, sizeof a), memset(&b, 0, sizeof b), memset(&o2, 0, sizeof o2);
    curve_mesh_update(&c2, NULL, &a, &o2, &in_place);
    mesh_free(&a);
    a = o2;
    memset(&o2, 0, sizeof o2);
    c2.splines[1].pts[2].co.y += 0.05f;
    curve_changed(&c2);
    curve_mesh_update(&c2, NULL, &a, &o2, &in_place);
    const Mesh* got = in_place ? &a : &o2;
    CHECK(curve_to_mesh(&c2, NULL, false, &b) && meshes_equal(&b, got, 0.0f), "2D com furo: igual à avaliação inteira");
    mesh_free(&a), mesh_free(&b), mesh_free(&o2);
    curve_free(&c2);
    mesh_free(&full), mesh_free(&cached), mesh_free(&out);
    curve_free(&cu);
}

// Bezier point on segment a -> b at t (for the subdivision check).
static vec3 bez_at(const CurvePoint* a, const CurvePoint* b, float t) {
    float u = 1.0f - t;
    return v3_add(v3_add(v3_scale(a->co, u * u * u), v3_scale(a->h2, 3 * u * u * t)),
                  v3_add(v3_scale(b->h1, 3 * u * t * t), v3_scale(b->co, t * t * t)));
}

static void select_points(Curve* cu, int s, const int* idx, int n) {
    curve_select_all(cu, 1);
    for (int i = 0; i < n; i++) cu->splines[s].pts[idx[i]].sel = CURVE_SEL_ALL;
}

// Edit Mode operations (curve_edit.h).
static void test_curve_edit_ops(void) {
    printf("curvas: Modo Edição\n");
    static Curve cu;
    curve_reset(&cu);
    curve_build_primitive(&cu, CURVE_PRIM_CIRCLE);
    CurveSpline* sp = &cu.splines[0];
    CHECK(sp->count == 4 && sp->cyclic, "círculo Bézier");
    // subdivide keeps the shape: the new knot lies on the old segment
    CurvePoint a = sp->pts[0], b = sp->pts[1];
    vec3 mid = bez_at(&a, &b, 0.5f);
    for (int i = 0; i < 4; i++) sp->pts[i].ht1 = sp->pts[i].ht2 = CV_HANDLE_FREE; // keep the computed handles
    select_points(&cu, 0, (int[]){ 0, 1 }, 2);
    CHECK(curve_subdivide(&cu, 1) == 1 && cu.splines[0].count == 5, "subdividir: 1 ponto");
    CHECK(v3_len(v3_sub(cu.splines[0].pts[1].co, mid)) < 1e-5f, "subdividir: o ponto novo na curva");
    vec3 q = bez_at(&cu.splines[0].pts[0], &cu.splines[0].pts[1], 0.5f), want = bez_at(&a, &b, 0.25f);
    CHECK(v3_len(v3_sub(q, want)) < 1e-5f, "subdividir: a forma fica");
    // switch direction twice: the same
    Curve copy;
    curve_copy(&copy, &cu);
    curve_select_all(&cu, 0);
    curve_switch_direction(&cu);
    CHECK(fabsf(cu.splines[0].pts[0].co.x - copy.splines[0].pts[4].co.x) < 1e-6f, "inverter direção");
    curve_switch_direction(&cu);
    bool same = true;
    for (int i = 0; i < 5; i++) same &= v3_len(v3_sub(cu.splines[0].pts[i].h1, copy.splines[0].pts[i].h1)) < 1e-6f;
    CHECK(same, "inverter duas vezes = identidade");
    curve_free(&copy);
    // toggle cyclic, delete a segment (the spline opens), delete a vertex
    curve_select_all(&cu, 0);
    CHECK(curve_toggle_cyclic(&cu) == 1 && !cu.splines[0].cyclic, "alternar cíclica");
    curve_toggle_cyclic(&cu);
    select_points(&cu, 0, (int[]){ 1, 2 }, 2);
    CHECK(curve_delete(&cu, CURVE_DELETE_SEGMENTS) == 1 && cu.spline_count == 1 && !cu.splines[0].cyclic &&
              cu.splines[0].count == 5,
          "apagar segmento de cíclica: abre");
    select_points(&cu, 0, (int[]){ 2 }, 1);
    CHECK(curve_delete(&cu, CURVE_DELETE_VERTICES) == 1 && cu.splines[0].count == 4, "apagar vértice");
    // extrude from the last point, then F joins the two ends (closes)
    int last = cu.splines[0].count - 1;
    select_points(&cu, 0, (int[]){ last }, 1);
    CHECK(curve_extrude(&cu) == 1 && cu.splines[0].count == 5 && curve_point_selected(&cu.splines[0].pts[4]) &&
              !curve_point_selected(&cu.splines[0].pts[3]),
          "extrudar a ponta");
    select_points(&cu, 0, (int[]){ 0, 4 }, 2);
    const char* err = NULL;
    CHECK(curve_make_segment(&cu, &err) && cu.splines[0].cyclic, "F fecha a spline");
    // two splines joined by F
    CurveSpline* s2 = curve_add_spline(&cu, CURVE_BEZIER);
    spline_add_point(s2)->co = v3(5, 0, 0);
    spline_add_point(&cu.splines[1])->co = v3(6, 0, 0);
    cu.splines[0].cyclic = false;
    curve_select_all(&cu, 1);
    cu.splines[0].pts[cu.splines[0].count - 1].sel = CURVE_SEL_ALL;
    cu.splines[1].pts[0].sel = CURVE_SEL_ALL;
    int before = cu.splines[0].count + cu.splines[1].count;
    CHECK(curve_make_segment(&cu, &err) && cu.spline_count == 1 && cu.splines[0].count == before, "F junta duas splines");
    // handle types: V
    curve_select_all(&cu, 0);
    CHECK(curve_set_handle_type(&cu, CV_HANDLE_VECTOR) > 0 && cu.splines[0].pts[0].ht1 == CV_HANDLE_VECTOR, "V vetor");
    curve_set_handle_type(&cu, CURVE_HANDLE_SET_TOGGLE);
    CHECK(cu.splines[0].pts[0].ht1 == CV_HANDLE_FREE, "V alternar livre/alinhada");
    // spline type: Bezier -> Poly -> Bezier keeps the knots
    int n0 = cu.splines[0].count;
    curve_set_handle_type(&cu, CV_HANDLE_VECTOR);
    curve_set_spline_type(&cu, CURVE_POLY);
    CHECK(cu.splines[0].type == CURVE_POLY && cu.splines[0].count == n0, "Bézier com vetores -> Poly: um ponto por nó");
    curve_select_all(&cu, 0);
    curve_set_spline_type(&cu, CURVE_NURBS);
    CHECK(cu.splines[0].type == CURVE_NURBS && cu.splines[0].order == 4, "Poly -> NURBS (ordem 4)");
    curve_set_spline_type(&cu, CURVE_BEZIER);
    CHECK(cu.splines[0].type == CURVE_BEZIER && cu.splines[0].count == n0 / 3, "NURBS -> Bézier (3 pontos por nó)");
    // add vertex after the selected end, or a new spline
    curve_select_all(&cu, 1);
    int ns = cu.spline_count;
    CHECK(curve_add_vertex(&cu, v3(9, 9, 0)) && cu.spline_count == ns + 1, "Ctrl+clique sem seleção: spline nova");
    CHECK(curve_add_vertex(&cu, v3(9, 10, 0)) && cu.splines[cu.spline_count - 1].count == 2, "Ctrl+clique: continua a ponta");
    // tilt and radius
    float* saved = malloc(sizeof(float) * (size_t)curve_point_count(&cu));
    curve_save_values(&cu, true, saved);
    curve_apply_radius(&cu, saved, 2.0f);
    CHECK(fabsf(cu.splines[cu.spline_count - 1].pts[1].radius - 2.0f) < 1e-6f && fabsf(cu.splines[0].pts[0].radius - 1.0f) < 1e-6f,
          "Alt+S só nos selecionados");
    curve_save_values(&cu, false, saved);
    curve_apply_tilt(&cu, saved, 0.5f);
    CHECK(fabsf(cu.splines[cu.spline_count - 1].pts[1].tilt - 0.5f) < 1e-6f, "Ctrl+T");
    free(saved);
    // smooth: a middle point moves a sixth of the way to its neighbors' average
    static Curve cs;
    curve_reset(&cs);
    CurveSpline* p3 = curve_add_spline(&cs, CURVE_POLY);
    spline_add_point(p3)->co = v3(0, 0, 0);
    spline_add_point(p3)->co = v3(1, 6, 0);
    spline_add_point(p3)->co = v3(2, 0, 0);
    curve_select_all(&cs, 0);
    curve_smooth(&cs);
    CHECK(fabsf(cs.splines[0].pts[1].co.y - 5.0f) < 1e-5f && cs.splines[0].pts[0].co.y == 0.0f, "suavizar");
    // handle test: a handle moved alone turns auto into aligned
    curve_reset(&cs);
    curve_build_primitive(&cs, CURVE_PRIM_CIRCLE);
    curve_select_all(&cs, 1);
    cs.splines[0].pts[0].sel = CURVE_SEL_H1;
    curve_handles_test(&cs);
    CHECK(cs.splines[0].pts[0].ht1 == CV_HANDLE_ALIGNED && cs.splines[0].pts[1].ht1 == CV_HANDLE_AUTO, "alça movida: alinhada");
    curve_free(&cs);
    curve_free(&cu);
}

// Scene: primitives as Blender's, duplicate, delete, convert.
static void test_curve_scene(void) {
    printf("curvas: cena\n");
    static Scene s;
    scene_init_empty(&s);
    for (int p = 0; p < CURVE_PRIM_COUNT; p++) {
        int i = scene_add_curve(&s, p, v3(1, 2, 3));
        CHECK(i >= 0 && s.objects[i].type == OBJ_CURVE && s.objects[i].mesh >= 0, "%s: objeto", curve_primitive_name(p));
    }
    // the primitives against Blender's (the prim_* cases of the reference)
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/curve/curve_ref_v501.txt", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "r");
    static CurveRefCase c;
    static const char* names[CURVE_PRIM_COUNT] = { "prim_bezier", "prim_circle", "prim_nurbs", "prim_nurbs_circle", "prim_path" };
    int found = 0;
    while (f && curve_ref_read(f, &c)) {
        for (int p = 0; p < CURVE_PRIM_COUNT; p++) {
            if (strcmp(c.name, names[p]) != 0) continue;
            found++;
            const Curve* mine = object_curve_c(&s, &s.objects[p]);
            const CurveSpline *a = &mine->splines[0], *b = &c.cu[0].splines[0];
            bool same = a->type == b->type && a->count == b->count && a->cyclic == b->cyclic && a->order == b->order &&
                        a->endpoint == b->endpoint && a->bezier == b->bezier;
            for (int k = 0; same && k < a->count; k++) {
                same &= v3_len(v3_sub(a->pts[k].co, b->pts[k].co)) < 1e-5f && fabsf(a->pts[k].w - b->pts[k].w) < 1e-6f;
                if (a->type == CURVE_BEZIER)
                    same &= v3_len(v3_sub(a->pts[k].h1, b->pts[k].h1)) < 1e-5f && v3_len(v3_sub(a->pts[k].h2, b->pts[k].h2)) < 1e-5f &&
                            a->pts[k].ht1 == b->pts[k].ht1 && a->pts[k].ht2 == b->pts[k].ht2;
            }
            CHECK(same, "%s igual ao do Blender", names[p]);
            const Mesh* m = &s.meshes[s.objects[p].mesh];
            CHECK((int)m->vert_count == c.mesh.nv && (int)m->loose_count == c.mesh.ne, "%s: malha avaliada %u/%u (Blender %d/%d)",
                  names[p], m->vert_count, m->loose_count, c.mesh.nv, c.mesh.ne);
        }
        curve_ref_free(&c);
    }
    if (f) fclose(f);
    CHECK(found == CURVE_PRIM_COUNT, "primitivas na referência");
    // bevel through the scene, duplicate (own data), delete
    scene_select_only(&s, 0);
    Curve* cu0 = object_curve(&s, &s.objects[0]);
    cu0->bevel_depth = 0.1f;
    curve_changed(cu0);
    scene_evaluate(&s, -1);
    CHECK(s.meshes[s.objects[0].mesh].face_count > 0, "bevel na cena");
    CHECK(scene_duplicate_selected(&s) == 1, "duplicar");
    int dup = s.active;
    CHECK(s.objects[dup].curve != s.objects[0].curve && s.objects[dup].mesh != s.objects[0].mesh, "duplicata com dados próprios");
    scene_evaluate(&s, -1);
    CHECK(s.meshes[s.objects[dup].mesh].face_count == s.meshes[s.objects[0].mesh].face_count, "duplicata avaliada");
    int count = s.object_count, freed[8];
    scene_select_only(&s, dup);
    int nf = scene_delete_selected(&s, freed, 8);
    for (int k = 0; k < nf; k++) mesh_free(&s.meshes[freed[k]]); // as the app does
    CHECK(s.object_count == count - 1, "apagar");
    // convert to mesh, and a plane back to a curve
    scene_select_only(&s, 0);
    uint32_t faces = s.meshes[s.objects[0].mesh].face_count;
    CHECK(scene_convert_curves_to_mesh(&s) == 1 && s.objects[0].type == OBJ_MESH && s.meshes[s.objects[0].mesh].face_count == faces,
          "converter em malha");
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    scene_select_only(&s, pl);
    CHECK(scene_convert_meshes_to_curve(&s) == 1 && s.objects[pl].type == OBJ_CURVE, "plano em curva");
    const Curve* pc = object_curve_c(&s, &s.objects[pl]);
    CHECK(pc && pc->spline_count == 1 && pc->splines[0].count == 4 && pc->splines[0].cyclic && pc->splines[0].type == CURVE_POLY,
          "plano: uma Poly cíclica de 4 pontos");
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    scene_select_only(&s, cube);
    CHECK(scene_convert_meshes_to_curve(&s) == 0 && s.objects[cube].type == OBJ_MESH, "cubo fechado fica malha");
    // .tlend v32: the curves and their settings come back; the evaluated meshes are made again (not saved)
    int ci = scene_add_curve(&s, CURVE_PRIM_NURBS_CIRCLE, v3(0, 0, 1));
    Curve* nc = object_curve(&s, &s.objects[ci]);
    nc->extrude = 0.25f;
    nc->bevel_depth = 0.05f;
    nc->bevel_res = 2;
    nc->fill_caps = true;
    nc->splines[0].pts[2].tilt = 0.7f;
    nc->splines[0].pts[3].radius = 1.5f;
    snprintf(nc->taper_object, sizeof nc->taper_object, "%s", s.objects[1].name);
    curve_changed(nc);
    scene_evaluate(&s, -1);
    uint32_t nv = s.meshes[s.objects[ci].mesh].vert_count, mesh_slots = 0;
    for (int i = 0; i < s.mesh_cap; i++) mesh_slots += s.meshes[i].used;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* tpath = "tlender_test_curve.tlend";
    static Scene b;
    CHECK(scene_save_file(&s, &v, tpath, err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, tpath, err, sizeof err), "abrir: %s", err);
    if (b.object_count == s.object_count) {
        const Curve* lc = object_curve_c(&b, &b.objects[ci]);
        CHECK(lc && lc->spline_count == 1 && lc->extrude == 0.25f && lc->fill_caps && lc->splines[0].order == 3 &&
                  lc->splines[0].cyclic && lc->splines[0].pts[1].w == nc->splines[0].pts[1].w &&
                  lc->splines[0].pts[2].tilt == 0.7f && strcmp(lc->taper_object, nc->taper_object) == 0,
              "curva no .tlend");
        CHECK(b.objects[ci].mesh >= 0 && b.meshes[b.objects[ci].mesh].vert_count == nv, "malha avaliada refeita ao abrir");
        uint32_t lslots = 0;
        for (int i = 0; i < b.mesh_cap; i++) lslots += b.meshes[i].used;
        CHECK(lslots == mesh_slots, "uma malha por objeto, como antes (%u, %u)", lslots, mesh_slots);
        const Curve* bez = object_curve_c(&b, &b.objects[1]);
        CHECK(bez && bez->splines[0].pts[0].ht1 == CV_HANDLE_AUTO && bez->spline_count == 1, "círculo Bézier no .tlend");
    } else {
        CHECK(false, "objetos ao abrir: %d (salvos %d)", b.object_count, s.object_count);
    }
    scene_clear(&b);
    remove(tpath);
    // the bevel / taper names follow a renamed object
    scene_rename_object(&s, 1, "Perfil");
    CHECK(strcmp(nc->taper_object, "Perfil") == 0 || strcmp(object_curve(&s, &s.objects[ci])->taper_object, "Perfil") == 0,
          "renomear leva o afunilamento");
    scene_clear(&s);
}

// Two curves have the same data (settings that matter and every point).
static bool curves_same(const Curve* a, const Curve* b, char* what, size_t cap) {
    if (a->is_3d != b->is_3d || a->fill != b->fill || a->fill_caps != b->fill_caps || a->twist_mode != b->twist_mode ||
        fabsf(a->extrude - b->extrude) > 1e-6f || fabsf(a->bevel_depth - b->bevel_depth) > 1e-6f || a->bevel_res != b->bevel_res ||
        a->bevel_mode != b->bevel_mode || a->taper_mode != b->taper_mode || a->spline_count != b->spline_count) {
        snprintf(what, cap, "ajustes");
        return false;
    }
    for (int s = 0; s < a->spline_count; s++) {
        const CurveSpline *x = &a->splines[s], *y = &b->splines[s];
        if (x->type != y->type || x->count != y->count || x->cyclic != y->cyclic || x->order != y->order ||
            x->endpoint != y->endpoint || x->bezier != y->bezier || x->resolu != y->resolu || x->mat != y->mat) {
            snprintf(what, cap, "spline %d", s);
            return false;
        }
        for (int i = 0; i < x->count; i++) {
            const CurvePoint *p = &x->pts[i], *q = &y->pts[i];
            bool ok = v3_len(v3_sub(p->co, q->co)) < 1e-5f && fabsf(p->tilt - q->tilt) < 1e-5f && fabsf(p->radius - q->radius) < 1e-5f;
            if (x->type == CURVE_BEZIER)
                ok &= v3_len(v3_sub(p->h1, q->h1)) < 1e-5f && v3_len(v3_sub(p->h2, q->h2)) < 1e-5f && p->ht1 == q->ht1 && p->ht2 == q->ht2;
            else
                ok &= fabsf(p->w - q->w) < 1e-6f;
            if (!ok) {
                snprintf(what, cap, "spline %d ponto %d", s, i);
                return false;
            }
        }
    }
    return true;
}

// The .blend importer: curve objects of Blender 5.1 and 4.2 files (tools/curve_blend_ref.py) with their data, and the
// meshes Blender evaluated (5.1; 4.2 samples NURBS by segment, 5.x by knot span).
static void test_curve_blend_import(void) {
    printf("curvas: importar .blend\n");
    static const char* versions[2] = { "v501", "v402" };
    for (int vi = 0; vi < 2; vi++) {
        char bpath[1024], tpath[1024], err[256] = "";
        snprintf(bpath, sizeof bpath, "%s/tests/data/curve/curves_%s.blend", TLENDER_SOURCE_DIR, versions[vi]);
        snprintf(tpath, sizeof tpath, "%s/tests/data/curve/curves_%s.txt", TLENDER_SOURCE_DIR, versions[vi]);
        static Scene s;
        scene_init_empty(&s);
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        BlendImport imp;
        memset(&imp, 0, sizeof imp);
        bool ok = blend_import_file(&s, bpath, &opt, &imp, err, sizeof err);
        CHECK(ok, "%s: importar (%s)", versions[vi], err);
        CHECK(imp.curves == 7, "%s: 7 curvas (%d)", versions[vi], imp.curves);
        scene_evaluate(&s, -1);
        FILE* f = fopen(tpath, "r");
        static CurveRefCase c;
        int cases = 0;
        while (ok && f && curve_ref_read(f, &c)) {
            int oi = -1;
            for (int i = 0; i < s.object_count; i++)
                if (strcmp(s.objects[i].name, c.name) == 0) oi = i;
            const Curve* cu = oi >= 0 ? object_curve_c(&s, &s.objects[oi]) : NULL;
            char what[64] = "";
            CHECK(cu && curves_same(cu, &c.cu[0], what, sizeof what), "%s %s: dados da curva (%s)", versions[vi], c.name, what);
            if (cu && c.bevel_obj > 0) CHECK(strcmp(cu->bevel_object, "Perfil") == 0, "%s: objeto do chanfro", c.name);
            if (cu && c.taper_obj > 0) CHECK(strcmp(cu->taper_object, "Afunilar") == 0, "%s: objeto de afunilamento", c.name);
            if (cu && vi == 0) {
                float worst = curve_ref_compare(&c, &s.meshes[s.objects[oi].mesh], false);
                CHECK(worst < 1e-4f, "%s %s: malha avaliada igual à do Blender (%.3g)", versions[vi], c.name, worst);
            }
            if (cu && strcmp(c.name, "Tubo") == 0)
                CHECK(s.objects[oi].slot_count == 1 && s.objects[oi].mat_slots[0] >= 0, "Tubo: material do slot");
            cases++;
            curve_ref_free(&c);
        }
        if (f) fclose(f);
        CHECK(cases == 7, "%s: casos (%d)", versions[vi], cases);
        blend_import_free(&imp);
        scene_clear(&s);
    }
}

// Triangles of every object with faces, and the world bounds of their vertices (exchange formats rename and split
// objects: compared as a whole).
static long curve_tri_total(Scene* s, float lo[3], float hi[3]) {
    long tris = 0;
    for (int k = 0; k < 3; k++) lo[k] = 1e30f, hi[k] = -1e30f;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        const Mesh* m = object_has_mesh(o) ? object_eval_mesh(s, o) : NULL;
        if (!m || !m->face_count) continue;
        tris += (long)m->tri_count;
        mat4 w = object_matrix(o);
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(w, m->co[v]);
            float c[3] = { p.x, p.y, p.z };
            for (int k = 0; k < 3; k++) lo[k] = fminf(lo[k], c[k]), hi[k] = fmaxf(hi[k], c[k]);
        }
    }
    return tris;
}

// Exporting curve objects: to .blend (every target; read back with the same data and the same evaluated mesh) and to
// the exchange formats (their evaluated mesh, as Blender's exporters write curves).
static void test_curve_export(void) {
    printf("curvas: exportar\n");
    char bpath[1024], err[256] = "";
    snprintf(bpath, sizeof bpath, "%s/tests/data/curve/curves_v501.blend", TLENDER_SOURCE_DIR);
    static Scene src;
    scene_init_empty(&src);
    BlendImportOptions io;
    blend_import_options_default(&io);
    io.append = false;
    BlendImport imp;
    memset(&imp, 0, sizeof imp);
    bool ok = blend_import_file(&src, bpath, &io, &imp, err, sizeof err);
    blend_import_free(&imp);
    CHECK(ok, "importar a cena das curvas (%s)", err);
    if (!ok) return;
    scene_evaluate(&src, -1);
    float lo0[3], hi0[3];
    long tris0 = curve_tri_total(&src, lo0, hi0);
    // .blend, each target
    for (int t = 0; t < blend_export_target_count(); t++) {
        int version = blend_export_target(t)->version;
        char path[256];
        snprintf(path, sizeof path, "tlender_test_curves_%d.blend", version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = version;
        BlendExportReport rep;
        memset(&rep, 0, sizeof rep);
        ok = blend_export_file(&src, path, &eo, &rep, err, sizeof err);
        CHECK(ok && rep.curves == 7, "%d: exportar (%s, %d curvas)", version, err, rep.curves);
        static Scene dst;
        scene_init_empty(&dst);
        memset(&imp, 0, sizeof imp);
        ok = ok && blend_import_file(&dst, path, &io, &imp, err, sizeof err);
        CHECK(ok && imp.curves == 7 && imp.approx_curves == 0, "%d: importar de volta (%s, %d curvas)", version, err, imp.curves);
        blend_import_free(&imp);
        if (!getenv("TLENDER_CURVE_KEEP")) tl_remove_file(path); // kept: tools/curve_export_verify.py opens them in Blender
        if (ok) {
            scene_evaluate(&dst, -1);
            int same = 0;
            for (int i = 0; i < src.object_count; i++) {
                const Object* a = &src.objects[i];
                const Curve* ca = object_curve_c(&src, a);
                if (!ca) continue;
                const Object* b = NULL;
                for (int j = 0; j < dst.object_count && !b; j++)
                    if (strcmp(dst.objects[j].name, a->name) == 0) b = &dst.objects[j];
                const Curve* cb = b ? object_curve_c(&dst, b) : NULL;
                char what[64] = "";
                bool data = cb && curves_same(ca, cb, what, sizeof what) && strcmp(ca->bevel_object, cb->bevel_object) == 0 &&
                            strcmp(ca->taper_object, cb->taper_object) == 0 && a->slot_count == b->slot_count;
                CHECK(data, "%d %s: mesmos dados (%s)", version, a->name, what);
                const Mesh *ma = object_eval_mesh(&src, a), *mb = cb ? object_eval_mesh(&dst, b) : NULL;
                bool mesh = ma && mb && ma->vert_count == mb->vert_count && ma->face_count == mb->face_count;
                float worst = 0.0f;
                for (uint32_t v = 0; mesh && v < ma->vert_count; v++) worst = fmaxf(worst, v3_len(v3_sub(ma->co[v], mb->co[v])));
                CHECK(mesh && worst < 1e-5f, "%d %s: mesma malha avaliada (%.2g)", version, a->name, worst);
                same += data && mesh;
            }
            CHECK(same == 7, "%d: %d curvas iguais", version, same);
        }
        scene_clear(&dst);
    }
    // Exchange formats: the evaluated meshes, read back as meshes
    static const IoFormatId fmts[] = { IO_FMT_FBX, IO_FMT_GLTF, IO_FMT_USD, IO_FMT_ABC, IO_FMT_OBJ, IO_FMT_PLY, IO_FMT_STL };
    for (int k = 0; k < (int)(sizeof fmts / sizeof fmts[0]); k++) {
        const IoFormat* f = io_format(fmts[k]);
        char path[256], ext[16];
        snprintf(ext, sizeof ext, "%s", f->extensions);
        char* semi = strchr(ext, ';');
        if (semi) *semi = '\0';
        snprintf(path, sizeof path, "tlender_test_curves.%s", ext);
        IoImportOptions iopt;
        IoExportOptions eopt;
        io_format_defaults(f, &iopt, &eopt);
        eopt.materials = false;
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        ok = f->export_file(&src, path, &eopt, &rep, err, sizeof err);
        CHECK(ok, "%s: exportar (%s)", f->name, err);
        static Scene dst;
        scene_init_empty(&dst);
        ok = ok && f->import_file(&dst, path, &iopt, NULL, err, sizeof err);
        CHECK(ok, "%s: importar de volta (%s)", f->name, err);
        tl_remove_file(path);
        if (fmts[k] == IO_FMT_OBJ) {
            char mtl[256];
            snprintf(mtl, sizeof mtl, "tlender_test_curves.mtl");
            tl_remove_file(mtl);
        }
        if (ok) {
            scene_evaluate(&dst, -1);
            float lo[3], hi[3];
            long tris = curve_tri_total(&dst, lo, hi);
            float d = 0.0f;
            for (int c = 0; c < 3; c++) d = fmaxf(d, fmaxf(fabsf(lo[c] - lo0[c]), fabsf(hi[c] - hi0[c])));
            CHECK(tris == tris0 && d < 1e-3f, "%s: %ld triângulos (curvas %ld), limites a %.2g", f->name, tris, tris0, d);
        }
        scene_clear(&dst);
    }
    scene_clear(&src);
}

static void test_curve_all(void) {
    test_curve_reference();
    test_curve_blend_import();
    test_curve_export();
    test_curve_cache();
    test_curve_edit_ops();
    test_curve_scene();
}

static double curve_now(void) { return tl_time_seconds(); }

// Speed of the evaluation (tlender_tests bench-curve [splines]): cables of beveled Bezier splines, millions of
// triangles; a full evaluation, moving one point (in place) and changing a setting.
static int bench_curve(int splines) {
    static Curve cu;
    build_cables(&cu, splines, 8, 12, 4);
    Mesh target, out;
    memset(&target, 0, sizeof target);
    memset(&out, 0, sizeof out);
    bool in_place = false;
    double t0 = curve_now();
    curve_mesh_update(&cu, NULL, &target, &out, &in_place);
    double t_full = curve_now() - t0;
    mesh_free(&target);
    target = out;
    memset(&out, 0, sizeof out);
    printf("%d splines: %u vértices, %u faces (%u triângulos)\n", splines, target.vert_count, target.face_count, target.tri_count);
    printf("  avaliação inteira (cache frio): %.1f ms\n", t_full * 1000.0);
    double best = 1e9;
    for (int r = 0; r < 10; r++) {
        cu.splines[r % splines].pts[4].co.x += 0.001f;
        curve_changed(&cu);
        t0 = curve_now();
        curve_mesh_update(&cu, NULL, &target, &out, &in_place);
        double t = curve_now() - t0;
        if (!in_place) {
            mesh_free(&target);
            target = out;
            memset(&out, 0, sizeof out);
        }
        if (t < best) best = t;
    }
    printf("  mover um ponto (no lugar=%d): %.2f ms\n", in_place, best * 1000.0);
    t0 = curve_now();
    Mesh full;
    memset(&full, 0, sizeof full);
    curve_to_mesh(&cu, NULL, false, &full);
    printf("  curve_to_mesh sem cache: %.1f ms\n", (curve_now() - t0) * 1000.0);
    t0 = curve_now();
    mesh_update_positions(&target);
    printf("  mesh_update_positions sozinho: %.2f ms\n", (curve_now() - t0) * 1000.0);
    mesh_free(&full), mesh_free(&target), mesh_free(&out);
    curve_free(&cu);
    return 0;
}

static int test_curve_main(void) {
    test_curve_all();
    printf("\n%d checagens, %d falhas\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
