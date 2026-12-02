// Inset (region and individual faces), extrude variants and Shrink/Fatten (mesh_ops.h), as Blender's bmo_inset,
// extrude_region_shrink_fatten, extrude_faces_indiv and transform.shrink_fatten.
#include "mesh_ops.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_ops_util.h"
#include "mesh_topo.h"

void inset_params_default(InsetParams* p) {
    memset(p, 0, sizeof *p);
    p->use_boundary = true;
    p->use_even_offset = true;
    p->use_interpolate = true;
}

// shell_v3v3_mid_normalized_to_dist: 1 / cos(half the angle between two unit vectors)
static float shell_mid_dist(vec3 a, vec3 b) {
    vec3 mid = v3_add(a, b);
    mo_normalize(&mid);
    float d = v3_dot(a, mid);
    return d > 1e-6f ? 1.0f / d : 1.0f;
}

// the unit vector perpendicular to edge l (from its vertex to the next corner's) in its face, pointing inside
static vec3 edge_tangent(const Mesh* m, const MeshTopo* t, uint32_t l, vec3 fno) {
    vec3 a = m->co[mt_lv(t, l)], b = m->co[mt_lv(t, mt_lnext(t, l))];
    vec3 d = v3_sub(b, a);
    vec3 tan = v3_cross(fno, d);
    mo_normalize(&tan);
    return tan;
}

static void push_face(TopoBuild* b, const Mesh* m, uint32_t sf, const uint32_t* v, uint32_t n, const vec3* pos_for_uv,
                      const float (*uv_fixed)[2]) {
    float stack[16][2];
    float (*uv)[2] = n <= 16 ? stack : malloc(sizeof *uv * n);
    if (!uv) return;
    for (uint32_t i = 0; i < n; i++) {
        if (uv_fixed && uv_fixed[i][0] != INFINITY) {
            uv[i][0] = uv_fixed[i][0];
            uv[i][1] = uv_fixed[i][1];
        } else {
            mesh_face_uv_at(m, sf, pos_for_uv[i], uv[i]);
        }
    }
    tb_face(b, sf, v, (const float(*)[2])uv, n);
    if (uv != stack) free(uv);
}

static uint32_t inset_individual(Mesh* m, const InsetParams* p, const uint8_t* fsel) {
    TopoBuild b;
    if (!tb_begin(&b, m)) return 0;
    for (uint32_t v = 0; v < m->vert_count; v++) tb_vert_copy_once(&b, v);
    uint32_t made = 0;
    float thick = p->use_outset ? -p->thickness : p->thickness;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!fsel[f]) {
            tb_face_copy(&b, f);
            continue;
        }
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 fno = mesh_face_normal(m, f);
        uint32_t* nv = malloc(sizeof *nv * n * 2);
        vec3* npos = malloc(sizeof *npos * n);
        if (!nv || !npos) {
            free(nv);
            free(npos);
            continue;
        }
        for (uint32_t i = 0; i < n; i++) {
            vec3 c = m->co[m->loops[s + i]];
            vec3 pv = m->co[m->loops[s + (i + n - 1) % n]], nx = m->co[m->loops[s + (i + 1) % n]];
            vec3 d1 = v3_sub(pv, c), d2 = v3_sub(nx, c);
            mo_normalize(&d1);
            mo_normalize(&d2);
            // BM_loop_calc_face_tangent: the bisector pointing inside the face
            vec3 tvec = v3_add(d1, d2);
            float tl = mo_normalize(&tvec);
            if (tl < 1e-6f) tvec = v3_cross(fno, d2), mo_normalize(&tvec);
            if (v3_dot(v3_cross(d2, d1), fno) < 0.0f) tvec = v3_scale(tvec, -1.0f); // reflex corner
            if (p->use_even_offset) {
                float ang = mo_angle_normalized(d1, d2);
                float sn = sinf(ang * 0.5f);
                if (sn > 1e-4f) tvec = v3_scale(tvec, 1.0f / sn);
            }
            if (p->use_relative_offset)
                tvec = v3_scale(tvec, (mo_dist(pv, c) + mo_dist(nx, c)) * 0.5f);
            npos[i] = v3_add(mo_madd(c, tvec, thick), v3_scale(fno, p->depth));
            nv[n + i] = tb_vert_new(&b, npos[i], &m->loops[s + i], NULL, 1);
            nv[i] = b.copy_of[m->loops[s + i]];
        }
        // the inner face, then a quad per edge
        float (*uvin)[2] = malloc(sizeof *uvin * n);
        if (uvin) {
            for (uint32_t i = 0; i < n; i++) {
                if (p->use_interpolate) {
                    mesh_face_uv_at(m, f, npos[i], uvin[i]);
                } else {
                    uvin[i][0] = m->uv ? m->uv[s + i][0] : 0.0f;
                    uvin[i][1] = m->uv ? m->uv[s + i][1] : 0.0f;
                }
            }
            tb_face(&b, f, nv + n, (const float(*)[2])uvin, n);
            for (uint32_t i = 0; i < n; i++) b.out.vsel[nv[n + i]] = true;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t j = (i + 1) % n;
                uint32_t q[4] = { nv[i], nv[j], nv[n + j], nv[n + i] };
                float quv[4][2] = { { m->uv ? m->uv[s + i][0] : 0, m->uv ? m->uv[s + i][1] : 0 },
                                    { m->uv ? m->uv[s + j][0] : 0, m->uv ? m->uv[s + j][1] : 0 },
                                    { uvin[j][0], uvin[j][1] },
                                    { uvin[i][0], uvin[i][1] } };
                tb_face(&b, f, q, (const float(*)[2])quv, 4);
                made++;
            }
            free(uvin);
        }
        free(nv);
        free(npos);
    }
    tb_finish(&b, m);
    return made;
}

uint32_t mesh_inset(Mesh* m, const InsetParams* p) {
    if (!m->face_count || (p->thickness == 0.0f && p->depth == 0.0f)) return 0;
    uint8_t* fsel = mesh_selected_faces_mask(m);
    if (!fsel) return 0;
    uint32_t nsel = 0;
    for (uint32_t f = 0; f < m->face_count; f++) nsel += fsel[f];
    if (!nsel) {
        free(fsel);
        return 0;
    }
    if (p->use_individual) {
        uint32_t r = inset_individual(m, p, fsel);
        free(fsel);
        return r;
    }
    // the region: the selected faces (outset: every other face, inset away from the selection)
    uint8_t* tag = malloc(m->face_count);
    if (!tag) {
        free(fsel);
        return 0;
    }
    for (uint32_t f = 0; f < m->face_count; f++) tag[f] = p->use_outset ? !fsel[f] : fsel[f];
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) {
        free(fsel);
        free(tag);
        return 0;
    }
    // inset edges: between a tagged and an untagged face, or on the boundary of a tagged face (use_boundary)
    uint8_t* einset = calloc(m->edge_count + 1, 1);
    vec3* fno = malloc(sizeof *fno * m->face_count);
    uint32_t* newv = malloc(sizeof *newv * (m->loop_count + 1)); // per corner of a tagged face: its new vertex
    uint32_t L = m->loop_count;
    if (!einset || !fno || !newv) {
        free(einset);
        free(fno);
        free(newv);
        free(fsel);
        free(tag);
        mesh_topo_free(&t);
        return 0;
    }
    for (uint32_t f = 0; f < m->face_count; f++) fno[f] = mesh_face_normal(m, f);
    uint32_t inset_count = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t c = mt_ecount(&t, e);
        uint32_t tagged = 0;
        for (uint32_t k = 0; k < c; k++) tagged += tag[t.lf[mt_eloop(&t, e, k)]];
        // outset: only the edges against the selection (the open edges of the rest are left alone, which also keeps
        // the result the same when the operator runs on the region around the selection)
        bool on = (c == 1 && tagged == 1 && p->use_boundary && !p->use_outset) || (c == 2 && tagged == 1);
        einset[e] = on;
        inset_count += on;
    }
    if (!inset_count) {
        free(einset);
        free(fno);
        free(newv);
        free(fsel);
        free(tag);
        mesh_topo_free(&t);
        return 0;
    }
    TopoBuild b;
    if (!tb_begin(&b, m)) {
        free(einset);
        free(fno);
        free(newv);
        free(fsel);
        free(tag);
        mesh_topo_free(&t);
        return 0;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) tb_vert_copy_once(&b, v);
    for (uint32_t l = 0; l < L; l++) newv[l] = MT_NONE;
    float thick = p->thickness;
    // per vertex: the runs of tagged faces in its fan; a run bounded by inset edges gets a new vertex
    uint32_t* fe = malloc(sizeof *fe * 64);
    uint32_t* ff = malloc(sizeof *ff * 64);
    uint32_t fcap = 64;
    for (uint32_t v = 0; v < m->vert_count && fe && ff; v++) {
        uint32_t deg = mt_vdegree(&t, v);
        if (!deg) continue;
        bool any = false;
        for (uint32_t i = t.vstart[v]; i < t.vstart[v + 1] && !any; i++) any = tag[t.lf[t.vloops[i]]];
        if (!any) continue;
        if (deg > fcap) {
            fcap = deg * 2;
            uint32_t* a = realloc(fe, sizeof *fe * fcap);
            uint32_t* c = realloc(ff, sizeof *ff * fcap);
            if (!a || !c) {
                free(a ? a : fe);
                free(c ? c : ff);
                fe = ff = NULL;
                break;
            }
            fe = a;
            ff = c;
        }
        uint32_t n = mesh_topo_vert_fan(&t, v, fe, ff, deg);
        bool vinset = false;
        for (uint32_t i = 0; i < n; i++) vinset = vinset || einset[fe[i]];
        if (!vinset) { // inside the region: keeps its vertex
            for (uint32_t i = t.vstart[v]; i < t.vstart[v + 1]; i++)
                if (tag[t.lf[t.vloops[i]]]) newv[t.vloops[i]] = b.copy_of[v];
            continue;
        }
        // runs: maximal sequences i0..i1 of tagged faces[i] (between fe[i] and fe[i+1])
        uint32_t start = MT_NONE;
        for (uint32_t i = 0; i < n; i++) {
            bool tg = ff[i] != MT_NONE && tag[ff[i]];
            bool prev_tg = ff[(i + n - 1) % n] != MT_NONE && tag[ff[(i + n - 1) % n]];
            if (tg && !prev_tg) {
                start = i;
                break;
            }
        }
        if (start == MT_NONE) start = 0; // every face tagged (an inset edge among them can't happen)
        for (uint32_t k = 0; k < n;) {
            uint32_t i0 = (start + k) % n;
            if (ff[i0] == MT_NONE || !tag[ff[i0]]) {
                k++;
                continue;
            }
            uint32_t len = 0;
            while (len < n && ff[(i0 + len) % n] != MT_NONE && tag[ff[(i0 + len) % n]]) len++;
            uint32_t ea = fe[i0], eb = fe[(i0 + len) % n]; // the edges bounding the run
            if (ff[(i0 + n - 1) % n] == MT_NONE && !einset[ea]) ea = fe[i0];
            // tangents of the two bounding edges, from the run's end faces
            vec3 tvec = v3(0, 0, 0);
            bool a_in = einset[ea], b_in = einset[eb] && len < n;
            uint32_t fa = ff[i0], fb = ff[(i0 + len - 1) % n];
            uint32_t la = mesh_topo_face_loop(&t, fa, v); // corner of fa at v: leaves along ea
            uint32_t lb = mesh_topo_face_loop(&t, fb, v); // corner of fb at v: arrives along eb
            vec3 na = v3(0, 0, 0), nb = v3(0, 0, 0);
            if (a_in && la != MT_NONE) na = edge_tangent(m, &t, la, fno[fa]);
            if (b_in && lb != MT_NONE) nb = edge_tangent(m, &t, mt_lprev(&t, lb), fno[fb]);
            if (a_in && b_in) {
                tvec = v3_add(na, nb);
                if (mo_normalize(&tvec) < 1e-6f) tvec = na;
                if (p->use_even_offset) tvec = v3_scale(tvec, shell_mid_dist(na, nb));
                if (p->use_relative_offset)
                    tvec = v3_scale(tvec, (mo_dist(m->co[v], m->co[mt_eother(&t, ea, v)]) +
                                           mo_dist(m->co[v], m->co[mt_eother(&t, eb, v)])) * 0.5f);
                if (p->use_edge_rail && len == 2) { // slide along the one edge inside the run
                    uint32_t er = fe[(i0 + 1) % n];
                    vec3 rd = v3_sub(m->co[mt_eother(&t, er, v)], m->co[v]);
                    mo_normalize(&rd);
                    float d = v3_dot(rd, na);
                    if (fabsf(d) > 1e-4f) tvec = v3_scale(rd, 1.0f / d);
                }
            } else if (a_in || b_in) {
                // one inset edge: slide along the other bounding edge (the rail on the mesh boundary)
                uint32_t rail = a_in ? eb : ea;
                vec3 nn = a_in ? na : nb;
                vec3 rd = v3_sub(m->co[mt_eother(&t, rail, v)], m->co[v]);
                mo_normalize(&rd);
                float d = v3_dot(rd, nn);
                tvec = fabsf(d) > 1e-4f ? v3_scale(rd, 1.0f / d) : nn;
            }
            vec3 pos = mo_madd(m->co[v], tvec, p->use_outset ? thick : thick);
            uint32_t nvx = tb_vert_new(&b, pos, &v, NULL, 1);
            for (uint32_t q = 0; q < len; q++) {
                uint32_t f = ff[(i0 + q) % n];
                uint32_t l = mesh_topo_face_loop(&t, f, v);
                if (l != MT_NONE) newv[l] = nvx;
            }
            k += len;
        }
    }
    free(fe);
    free(ff);
    // depth: the region's vertices along their normals (from the region's faces)
    if (p->depth != 0.0f) {
        uint32_t nb = b.out.vert_count;
        vec3* vn = calloc(nb, sizeof *vn);
        float* shell = calloc(nb, sizeof *shell);
        float* wsum = calloc(nb, sizeof *wsum);
        if (vn && shell && wsum) {
            for (uint32_t f = 0; f < m->face_count; f++) {
                if (!tag[f]) continue;
                uint32_t s = m->face_start[f], n = m->face_size[f];
                for (uint32_t i = 0; i < n; i++) {
                    uint32_t ov = newv[s + i];
                    if (ov == MT_NONE) continue;
                    vec3 c = m->co[m->loops[s + i]];
                    vec3 a = v3_sub(m->co[m->loops[s + (i + n - 1) % n]], c), d = v3_sub(m->co[m->loops[s + (i + 1) % n]], c);
                    mo_normalize(&a);
                    mo_normalize(&d);
                    float w = mo_angle_normalized(a, d);
                    vn[ov] = mo_madd(vn[ov], fno[f], w);
                }
            }
            for (uint32_t f = 0; f < m->face_count; f++) { // shell factor: mean of 1/cos to each face normal
                if (!tag[f]) continue;
                uint32_t s = m->face_start[f], n = m->face_size[f];
                for (uint32_t i = 0; i < n; i++) {
                    uint32_t ov = newv[s + i];
                    if (ov == MT_NONE) continue;
                    vec3 nn = vn[ov];
                    mo_normalize(&nn);
                    float c = v3_dot(nn, fno[f]);
                    shell[ov] += c > 1e-4f ? 1.0f / c : 1.0f;
                    wsum[ov] += 1.0f;
                }
            }
            for (uint32_t v = 0; v < nb; v++) {
                if (wsum[v] == 0.0f) continue;
                vec3 nn = vn[v];
                mo_normalize(&nn);
                float sf = p->use_even_offset ? shell[v] / wsum[v] : 1.0f;
                b.out.co[v] = mo_madd(b.out.co[v], nn, p->depth * sf);
            }
        }
        free(vn);
        free(shell);
        free(wsum);
    }
    // faces: untagged copied; tagged with their new corners; a quad per inset edge
    uint32_t made = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!tag[f]) {
            tb_face_copy(&b, f);
            continue;
        }
        uint32_t s = m->face_start[f], n = m->face_size[f];
        uint32_t stack[64];
        vec3 pstack[64];
        uint32_t* v = n <= 64 ? stack : malloc(sizeof *v * n);
        vec3* pos = n <= 64 ? pstack : malloc(sizeof *pos * n);
        if (!v || !pos) continue;
        for (uint32_t i = 0; i < n; i++) {
            v[i] = newv[s + i] != MT_NONE ? newv[s + i] : b.copy_of[m->loops[s + i]];
            pos[i] = b.out.co[v[i]];
        }
        push_face(&b, m, f, v, n, pos, NULL);
        if (!p->use_interpolate && m->uv) memcpy(b.out.uv + b.out.loop_count - n, m->uv + s, sizeof *m->uv * n);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t l = s + i, e = t.le[l];
            if (!einset[e]) continue;
            uint32_t j = (i + 1) % n;
            uint32_t a = b.copy_of[m->loops[l]], c = b.copy_of[m->loops[s + j]];
            uint32_t q[4] = { a, c, v[j], v[i] };
            vec3 qp[4] = { m->co[m->loops[l]], m->co[m->loops[s + j]], pos[j], pos[i] };
            float fixed[4][2] = { { INFINITY, 0 }, { INFINITY, 0 }, { INFINITY, 0 }, { INFINITY, 0 } };
            if (m->uv) {
                fixed[0][0] = m->uv[l][0];
                fixed[0][1] = m->uv[l][1];
                fixed[1][0] = m->uv[s + j][0];
                fixed[1][1] = m->uv[s + j][1];
            }
            push_face(&b, m, f, q, 4, qp, (const float(*)[2])fixed);
            tb_edge_from(&b, a, c, e); // the old edge stays where it was
            made++;
        }
        if (v != stack) free(v);
        if (pos != pstack) free(pos);
    }
    // selection: the inset faces (Blender's default) or the new ring
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!fsel[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t ov = newv[s + i] != MT_NONE ? newv[s + i] : b.copy_of[m->loops[s + i]];
            if (p->use_outset) {
                b.out.vsel[b.copy_of[m->loops[s + i]]] = true;
            } else {
                b.out.vsel[ov] = true;
                if (p->use_select_inset) b.out.vsel[b.copy_of[m->loops[s + i]]] = true; // the ring too
            }
        }
    }
    free(einset);
    free(fno);
    free(newv);
    free(fsel);
    free(tag);
    mesh_topo_free(&t);
    tb_finish(&b, m);
    return made;
}

// ---------------------------------------------------------------------------
// Extrude variants and Shrink/Fatten
// ---------------------------------------------------------------------------

// The normals the shrink/fatten moves along: per vertex, its selected faces' normals (corner-angle weighted); vertices
// without selected faces use all their faces. shell: the factor that keeps an even thickness.
static void shell_normals(const Mesh* m, const uint8_t* fsel, vec3* no, float* shell) {
    uint32_t V = m->vert_count;
    float* cnt = calloc(V ? V : 1, sizeof *cnt);
    uint8_t* has = calloc(V ? V : 1, 1);
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], n = m->face_size[f];
            vec3 fn = mesh_face_normal(m, f);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t v = m->loops[s + i];
                if (pass == 0 ? !(fsel && fsel[f]) : has[v]) continue;
                vec3 c = m->co[v];
                vec3 a = v3_sub(m->co[m->loops[s + (i + n - 1) % n]], c), d = v3_sub(m->co[m->loops[s + (i + 1) % n]], c);
                mo_normalize(&a);
                mo_normalize(&d);
                no[v] = mo_madd(no[v], fn, mo_angle_normalized(a, d));
            }
        }
        if (pass == 0)
            for (uint32_t v = 0; v < V; v++) has[v] = !mo_is_zero(no[v]);
    }
    for (uint32_t v = 0; v < V; v++) mo_normalize(&no[v]);
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 fn = mesh_face_normal(m, f);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = m->loops[s + i];
            if (fsel && has[v] && !fsel[f]) continue;
            float c = v3_dot(no[v], fn);
            shell[v] += c > 1e-4f ? 1.0f / c : 1.0f;
            cnt[v] += 1.0f;
        }
    }
    for (uint32_t v = 0; v < V; v++) shell[v] = cnt[v] > 0.0f ? shell[v] / cnt[v] : 1.0f;
    free(cnt);
    free(has);
}

uint32_t mesh_shrink_fatten(Mesh* m, float value, bool even) {
    uint32_t V = m->vert_count, moved = 0;
    vec3* no = calloc(V ? V : 1, sizeof *no);
    float* shell = calloc(V ? V : 1, sizeof *shell);
    uint8_t* fsel = mesh_selected_faces_mask(m);
    if (!no || !shell || !fsel) {
        free(no);
        free(shell);
        free(fsel);
        return 0;
    }
    shell_normals(m, fsel, no, shell);
    for (uint32_t v = 0; v < V; v++) {
        if (!m->vsel[v]) continue;
        m->co[v] = mo_madd(m->co[v], no[v], value * (even ? shell[v] : 1.0f));
        moved++;
    }
    free(no);
    free(shell);
    free(fsel);
    if (moved) mesh_update_positions(m);
    return moved;
}

void mesh_vertex_normals(const Mesh* m, vec3* nrm);

uint32_t mesh_extrude_along_normals(Mesh* m, float offset, bool even) {
    if (!mesh_selected_face_count(m)) return 0;
    vec3 n;
    if (mesh_extrude(m, &n) != EXTRUDE_REGION) return 0;
    uint32_t c = mesh_selected_vert_count(m);
    mesh_shrink_fatten(m, offset, even);
    return c;
}

uint32_t mesh_extrude_individual(Mesh* m, float offset) {
    uint8_t* fsel = mesh_selected_faces_mask(m);
    if (!fsel) return 0;
    uint32_t nsel = 0;
    for (uint32_t f = 0; f < m->face_count; f++) nsel += fsel[f];
    if (!nsel) {
        free(fsel);
        return 0;
    }
    // each selected face gets its own copies of its vertices, side quads along every edge, then moves along its normal
    TopoBuild b;
    if (!tb_begin(&b, m)) {
        free(fsel);
        return 0;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) tb_vert_copy_once(&b, v);
    uint32_t made = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!fsel[f]) {
            tb_face_copy(&b, f);
            continue;
        }
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 fn = mesh_face_normal(m, f);
        uint32_t* nv = malloc(sizeof *nv * n);
        if (!nv) continue;
        for (uint32_t i = 0; i < n; i++)
            nv[i] = tb_vert_new(&b, mo_madd(m->co[m->loops[s + i]], fn, offset), &m->loops[s + i], NULL, 1);
        tb_face(&b, f, nv, m->uv ? (const float(*)[2])(m->uv + s) : NULL, n);
        for (uint32_t i = 0; i < n; i++) {
            b.out.vsel[nv[i]] = true;
            uint32_t j = (i + 1) % n;
            uint32_t q[4] = { b.copy_of[m->loops[s + i]], b.copy_of[m->loops[s + j]], nv[j], nv[i] };
            float quv[4][2] = { { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 } };
            if (m->uv) {
                quv[0][0] = quv[3][0] = m->uv[s + i][0];
                quv[0][1] = quv[3][1] = m->uv[s + i][1];
                quv[1][0] = quv[2][0] = m->uv[s + j][0];
                quv[1][1] = quv[2][1] = m->uv[s + j][1];
            }
            tb_face(&b, f, q, (const float(*)[2])quv, 4);
            made++;
        }
        free(nv);
    }
    free(fsel);
    tb_finish(&b, m);
    return made;
}
