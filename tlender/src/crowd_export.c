// Crowds: export to Alembic and USD (crowd.h), through the Tlender's own writers (io_abc_internal.h's archive writer,
// io_usd_internal.h's layers). Two ways, both every frame of the range:
//   - meshes: per agent type and part one mesh holding every agent of that type (the part's topology repeated, its
//     vertices posed — clips blended, the feet's IK — and placed in the world each frame), named
//     "<crowd>_<type>_<part>";
//   - points: Alembic: the agents as a Points object (P, ids, velocities; the type, heading and scale as arbitrary
//     attributes); USD: a PointInstancer whose prototypes are the types at rest (their parts), with positions,
//     orientations, scales, prototype indices and ids per frame — what other programs instance a crowd with.
// Alembic is Y up like Blender's exporter writes it; USD Z up (metersPerUnit 1).
#include "crowd_internal.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "i18n.h"
#include "io_abc_internal.h"
#include "io_common.h"
#include "io_usd_internal.h"
#include "mesh.h"
#include "platform.h"
#include "scene.h"

#define XFORM_META "schema=AbcGeom_Xform_v3;schemaObjTitle=AbcGeom_Xform_v3:.xform"
#define MESH_META "schema=AbcGeom_PolyMesh_v1;schemaBaseType=AbcGeom_GeomBase_v1;schemaObjTitle=AbcGeom_PolyMesh_v1:.geom"
#define MESH_GEOM_META "schema=AbcGeom_PolyMesh_v1;schemaBaseType=AbcGeom_GeomBase_v1"
#define POINTS_META "schema=AbcGeom_Points_v1;schemaBaseType=AbcGeom_GeomBase_v1;schemaObjTitle=AbcGeom_Points_v1:.geom"
#define POINTS_GEOM_META "schema=AbcGeom_Points_v1;schemaBaseType=AbcGeom_GeomBase_v1"
#define P_META "geoScope=vtx;interpretation=point"
#define V_META "geoScope=vtx;interpretation=vector"
#define BOX_META "interpretation=box"
#define MAX_FLOATS (1u << 29) // 2 GB of positions per frame range: past it the meshes are refused (the points are the way)

void crowd_export_defaults(CrowdExportOptions* o, bool alembic) {
    memset(o, 0, sizeof *o);
    o->crowd = -1;
    o->meshes = true;
    o->points = true;
    o->y_up = alembic;
    o->scale = 1.0f;
}

typedef struct XMesh {
    int crowd, type, part;
    const CrowdTypeCache* c;
    const CrowdDesc* d;
    const Mesh* src;
    int* agents;
    int nagents;
    char name[128];
    AwObject* xo;
    AwProp *inherits, *ops, *vals, *ident, *visible, *bnds, *P, *fi, *fc;
    UsdProp *points, *extent;
} XMesh;

typedef struct Exp {
    Scene* s;
    const CrowdExportOptions* opt;
    mat4 conv;           // Tlender -> the file's axes and scale
    XMesh* m;
    int nm, mcap;
    int crowds[16], ncrowds;
    int f0, f1;
} Exp;

static void ident(const char* in, char* out, size_t cap) {
    size_t n = 0;
    if (!in || !in[0]) in = "_";
    if (in[0] >= '0' && in[0] <= '9' && n + 1 < cap) out[n++] = '_';
    for (const char* c = in; *c && n + 1 < cap; c++) {
        unsigned char u = (unsigned char)*c;
        out[n++] = ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_') ? (char)u : '_';
    }
    out[n] = 0;
}

// The agent's world matrix (crowd_render.c's: its place, heading, tilt toward the ground and scale).
static mat4 agent_matrix(const CrowdAgentFrame* a) {
    vec3 u = v3_norm(v3(a->tilt[0], a->tilt[1], 1.0f));
    vec3 f0 = v3(cosf(a->heading), sinf(a->heading), 0.0f);
    vec3 l = v3_norm(v3_cross(u, f0));
    vec3 f = v3_cross(l, u);
    mat4 m = mat4_identity();
    float sc = a->scale;
    m.m[0] = f.x * sc, m.m[1] = f.y * sc, m.m[2] = f.z * sc;
    m.m[4] = l.x * sc, m.m[5] = l.y * sc, m.m[6] = l.z * sc;
    m.m[8] = u.x * sc, m.m[9] = u.y * sc, m.m[10] = u.z * sc;
    m.m[12] = a->pos.x, m.m[13] = a->pos.y, m.m[14] = a->pos.z;
    return m;
}

// The meshes to write: per crowd, agent type and part, the agents of that type (as the first frame has them).
static bool gather(Exp* e) {
    Scene* s = e->s;
    for (int q = 0; q < e->ncrowds; q++) {
        int ci = e->crowds[q];
        int n = 0, n2;
        const CrowdAgentFrame* f = crowd_frame(s, ci, e->f0, &n);
        const CrowdDesc* d = NULL;
        crowd_current(s, ci, &n2, &d);
        if (!f || !d) continue;
        for (int k = 0; k < d->type_count; k++) {
            const CrowdTypeCache* c = crowd_type_cache(s, ci, k);
            if (!c) continue;
            int na = 0;
            for (int a = 0; a < n; a++) na += f[a].type == k;
            if (!na) continue;
            for (int p = 0; p < c->part_count; p++) {
                if (e->nm == e->mcap) {
                    int cap = e->mcap ? e->mcap * 2 : 16;
                    XMesh* nm = realloc(e->m, sizeof *nm * (size_t)cap);
                    if (!nm) return false;
                    e->m = nm;
                    e->mcap = cap;
                }
                XMesh* x = &e->m[e->nm];
                memset(x, 0, sizeof *x);
                x->crowd = ci, x->type = k, x->part = p, x->c = c, x->d = d;
                const Object* o = &s->objects[c->parts[p].object];
                x->src = &s->meshes[o->mesh];
                x->agents = malloc(sizeof(int) * (size_t)na);
                if (!x->agents) return false;
                for (int a = 0; a < n; a++)
                    if (f[a].type == k) x->agents[x->nagents++] = a;
                const Node* sn = &s->crowd_tree->nodes[d->sim_node];
                char crowd[64], type[64], part[64];
                snprintf(crowd, sizeof crowd, "%s", sn->label[0] ? sn->label : "Crowd");
                const Object* to = d->types[k].object >= 0 ? &s->objects[d->types[k].object] : NULL;
                ident(crowd, x->name, sizeof x->name);
                ident(to ? to->name : "type", type, sizeof type);
                ident(o->name, part, sizeof part);
                size_t l = strlen(x->name);
                snprintf(x->name + l, sizeof x->name - l, "_%d_%.40s_%.40s", ci, type, part);
                e->nm++;
            }
        }
    }
    return true;
}

typedef struct PoseJob {
    const Exp* e;
    const XMesh* x;
    const CrowdAgentFrame* f;
    float* P;             // the mesh's vertices (agents x vert_count x 3), in the file's axes
    bool reverse_y_up;
} PoseJob;

static void pose_block(void* arg, int block) {
    PoseJob* j = arg;
    const XMesh* x = j->x;
    const CrowdPart* pt = &x->c->parts[x->part];
    const Mesh* m = x->src;
    float* pos = malloc(sizeof(float) * 3 * pt->corners);
    float* nrm = malloc(sizeof(float) * 3 * pt->corners);
    if (!pos || !nrm) {
        free(pos), free(nrm);
        return;
    }
    int a0 = block * 16, a1 = a0 + 16 < x->nagents ? a0 + 16 : x->nagents;
    for (int ai = a0; ai < a1; ai++) {
        const CrowdAgentFrame* ag = &j->f[x->agents[ai]];
        crowd_part_pose(x->c, x->part, &ag->pose, pos, nrm);
        CrowdLegIK ik;
        crowd_leg_ik(x->c, x->d, ag, 1.0f, &ik);
        crowd_part_apply_ik(x->c, x->part, &ik, pos, nrm);
        mat4 W = mat4_mul(j->e->conv, agent_matrix(ag));
        float* out = j->P + (size_t)ai * m->vert_count * 3;
        for (uint32_t l = 0; l < pt->corners && l < m->loop_count; l++) {
            vec3 w = mat4_mul_point(W, v3(pos[l * 3], pos[l * 3 + 1], pos[l * 3 + 2]));
            float* v = out + (size_t)m->loops[l] * 3;
            v[0] = w.x, v[1] = w.y, v[2] = w.z;
        }
    }
    free(pos), free(nrm);
}

// The vertices of mesh x at a frame (every agent posed, in the file's axes).
static bool pose_mesh(const Exp* e, const XMesh* x, const CrowdAgentFrame* f, float* P) {
    PoseJob j = { e, x, f, P, false };
    int blocks = (x->nagents + 15) / 16;
    memset(P, 0, sizeof(float) * 3 * (size_t)x->src->vert_count * (size_t)x->nagents);
    if (blocks > 1) tl_parallel_for(blocks, pose_block, &j);
    else if (blocks == 1) pose_block(&j, 0);
    return true;
}

static void bounds(const float* P, size_t n, double bb[6]) {
    bb[0] = bb[1] = bb[2] = DBL_MAX;
    bb[3] = bb[4] = bb[5] = -DBL_MAX;
    for (size_t i = 0; i < n; i++)
        for (int k = 0; k < 3; k++) {
            if (P[i * 3 + k] < bb[k]) bb[k] = P[i * 3 + k];
            if (P[i * 3 + k] > bb[3 + k]) bb[3 + k] = P[i * 3 + k];
        }
    if (!n) memset(bb, 0, sizeof(double) * 6);
}

// --- Alembic --------------------------------------------------------------------------------------------------------

static bool write_abc(Exp* e, const char* path, int* frames, char* err, int cap) {
    Scene* s = e->s;
    double fps = s->fps > 0 ? s->fps : 24;
    int nframes = e->f1 - e->f0 + 1;
    char tmp[1100], meta[512], date[64];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    time_t now = time(NULL);
    strftime(date, sizeof date, "%a %b %d %H:%M:%S %Y", localtime(&now));
    snprintf(meta, sizeof meta,
             "FramesPerTimeUnit=%f;_ai_AlembicVersion=Alembic 1.8.3 (Tlender);_ai_Application=Tlender;_ai_DateWritten=%s;"
             "_ai_Description=Tlender crowd",
             fps, date);
    AwArchive* a = aw_create(tmp, meta);
    if (!a) {
        snprintf(err, (size_t)cap, "%s", TR("Não foi possível criar o arquivo."));
        return false;
    }
    uint32_t ts = 0;
    if (nframes > 1) {
        double t = e->f0 / fps;
        ts = aw_add_time_sampling(a, 1.0 / fps, &t, 1);
    }
    AwProp* child_bnds = aw_scalar(a, aw_object_props(aw_top(a)), ".childBnds", BOX_META, ABC_F64, 6, ts);
    // the meshes: an Xform (identity) and its PolyMesh
    for (int k = 0; e->opt->meshes && k < e->nm; k++) {
        XMesh* x = &e->m[k];
        x->xo = aw_object(a, aw_top(a), x->name, XFORM_META);
        AwProp* top = aw_object_props(x->xo);
        AwProp* xf = aw_compound(a, top, ".xform", "schema=AbcGeom_Xform_v3");
        x->inherits = aw_scalar(a, xf, ".inherits", "", ABC_BOOL, 1, ts);
        x->ops = aw_scalar(a, xf, ".ops", "", ABC_U8, 1, 0);
        x->vals = aw_scalar(a, xf, ".vals", "", ABC_F64, 16, ts);
        x->ident = aw_scalar(a, xf, "isNotConstantIdentity", "", ABC_BOOL, 1, 0);
        x->visible = aw_scalar(a, top, "visible", "", ABC_I8, 1, ts);
        uint8_t yes = 1;
        aw_sample(a, x->ident, &yes, 1);
        AwObject* mo = aw_object(a, x->xo, x->name, MESH_META);
        AwProp* geom = aw_compound(a, aw_object_props(mo), ".geom", MESH_GEOM_META);
        x->bnds = aw_scalar(a, geom, ".selfBnds", BOX_META, ABC_F64, 6, ts);
        x->P = aw_array(a, geom, "P", P_META, ABC_F32, 3, ts);
        x->fi = aw_array(a, geom, ".faceIndices", "", ABC_I32, 1, ts);
        x->fc = aw_array(a, geom, ".faceCounts", "", ABC_I32, 1, ts);
        aw_compound(a, geom, ".arbGeomParams", "");
    }
    // the agents as points
    AwProp *pP = NULL, *pid = NULL, *pv = NULL, *pb = NULL, *ptype = NULL, *phead = NULL, *pscale = NULL;
    AwProp *pinh = NULL, *pops = NULL, *pvals = NULL, *pvis = NULL;
    if (e->opt->points) {
        AwObject* xo = aw_object(a, aw_top(a), "crowd_agents", XFORM_META);
        AwProp* top = aw_object_props(xo);
        AwProp* xf = aw_compound(a, top, ".xform", "schema=AbcGeom_Xform_v3");
        pinh = aw_scalar(a, xf, ".inherits", "", ABC_BOOL, 1, ts);
        pops = aw_scalar(a, xf, ".ops", "", ABC_U8, 1, 0);
        pvals = aw_scalar(a, xf, ".vals", "", ABC_F64, 16, ts);
        AwProp* id1 = aw_scalar(a, xf, "isNotConstantIdentity", "", ABC_BOOL, 1, 0);
        uint8_t yes = 1;
        aw_sample(a, id1, &yes, 1);
        pvis = aw_scalar(a, top, "visible", "", ABC_I8, 1, ts);
        AwObject* po = aw_object(a, xo, "crowd_agents", POINTS_META);
        AwProp* geom = aw_compound(a, aw_object_props(po), ".geom", POINTS_GEOM_META);
        pb = aw_scalar(a, geom, ".selfBnds", BOX_META, ABC_F64, 6, ts);
        pP = aw_array(a, geom, "P", P_META, ABC_F32, 3, ts);
        pid = aw_array(a, geom, ".pointIds", "", ABC_U64, 1, ts);
        pv = aw_array(a, geom, ".velocities", V_META, ABC_F32, 3, ts);
        AwProp* arb = aw_compound(a, geom, ".arbGeomParams", "");
        ptype = aw_array(a, arb, "type", "geoScope=var;isGeomParam=true;podExtent=1;podName=int32_t", ABC_I32, 1, ts);
        phead = aw_array(a, arb, "heading", "geoScope=var;isGeomParam=true;podExtent=1;podName=float32_t", ABC_F32, 1, ts);
        pscale = aw_array(a, arb, "scale", "geoScope=var;isGeomParam=true;podExtent=1;podName=float32_t", ABC_F32, 1, ts);
    }
    bool ok = true;
    float* P = NULL;
    size_t Pcap = 0;
    for (int fi = 0; ok && fi < nframes; fi++) {
        int frame = e->f0 + fi;
        double inv_box[6] = { DBL_MAX, DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX, -DBL_MAX };
        aw_sample(a, child_bnds, inv_box, 1);
        static const double I16[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        uint8_t inherit = 1, op = 0x30;
        int8_t vis = 1;
        for (int k = 0; e->opt->meshes && ok && k < e->nm; k++) {
            XMesh* x = &e->m[k];
            int n = 0;
            const CrowdAgentFrame* f = crowd_frame(s, x->crowd, frame, &n);
            if (!f) continue;
            size_t nv = (size_t)x->src->vert_count * (size_t)x->nagents;
            if (nv * 3 > Pcap) {
                float* np = realloc(P, sizeof(float) * 3 * nv);
                if (!np) {
                    ok = false;
                    break;
                }
                P = np;
                Pcap = nv * 3;
            }
            pose_mesh(e, x, f, P);
            aw_sample(a, x->inherits, &inherit, 1);
            aw_sample(a, x->ops, &op, 1);
            aw_sample(a, x->vals, I16, 1);
            aw_sample(a, x->visible, &vis, 1);
            double bb[6];
            bounds(P, nv, bb);
            aw_sample(a, x->bnds, bb, 1);
            aw_sample(a, x->P, P, nv);
            if (fi == 0) { // the topology once (repeated after): each agent's faces, Alembic's winding
                const Mesh* m = x->src;
                int32_t* fc = malloc(sizeof(int32_t) * (size_t)m->face_count * (size_t)x->nagents + 4);
                int32_t* fx = malloc(sizeof(int32_t) * (size_t)m->loop_count * (size_t)x->nagents + 4);
                if (!fc || !fx) {
                    free(fc), free(fx);
                    ok = false;
                    break;
                }
                size_t q = 0, r = 0;
                for (int ai = 0; ai < x->nagents; ai++) {
                    int32_t off = (int32_t)(m->vert_count * (uint32_t)ai);
                    for (uint32_t fa = 0; fa < m->face_count; fa++) {
                        uint32_t st = m->face_start[fa], ns = m->face_size[fa];
                        fc[r++] = (int32_t)ns;
                        for (uint32_t c = 0; c < ns; c++) fx[q++] = off + (int32_t)m->loops[st + ns - 1 - c];
                    }
                }
                aw_sample(a, x->fi, fx, q);
                aw_sample(a, x->fc, fc, r);
                free(fc), free(fx);
            } else {
                aw_sample_repeat(a, x->fi);
                aw_sample_repeat(a, x->fc);
            }
        }
        if (e->opt->points && ok) {
            size_t total = 0;
            for (int q = 0; q < e->ncrowds; q++) {
                int n = 0;
                if (crowd_frame(s, e->crowds[q], frame, &n)) total += (size_t)n;
            }
            float* pp = malloc(sizeof(float) * 3 * (total + 1));
            float* vv = malloc(sizeof(float) * 3 * (total + 1));
            uint64_t* ids = malloc(sizeof(uint64_t) * (total + 1));
            int32_t* ty = malloc(sizeof(int32_t) * (total + 1));
            float* hd = malloc(sizeof(float) * (total + 1));
            float* sc = malloc(sizeof(float) * (total + 1));
            if (!pp || !vv || !ids || !ty || !hd || !sc) ok = false;
            size_t at = 0;
            for (int q = 0; ok && q < e->ncrowds; q++) {
                int n = 0;
                const CrowdAgentFrame* f = crowd_frame(s, e->crowds[q], frame, &n);
                for (int i = 0; f && i < n; i++, at++) {
                    vec3 w = mat4_mul_point(e->conv, f[i].pos);
                    vec3 vel = mat4_mul_dir(e->conv, v3(cosf(f[i].heading) * f[i].speed, sinf(f[i].heading) * f[i].speed, 0));
                    pp[at * 3] = w.x, pp[at * 3 + 1] = w.y, pp[at * 3 + 2] = w.z;
                    vv[at * 3] = vel.x, vv[at * 3 + 1] = vel.y, vv[at * 3 + 2] = vel.z;
                    ids[at] = ((uint64_t)e->crowds[q] << 32) | (uint64_t)i;
                    ty[at] = f[i].type, hd[at] = f[i].heading, sc[at] = f[i].scale;
                }
            }
            if (ok) {
                aw_sample(a, pinh, &inherit, 1);
                aw_sample(a, pops, &op, 1);
                aw_sample(a, pvals, I16, 1);
                aw_sample(a, pvis, &vis, 1);
                double bb[6];
                bounds(pp, at, bb);
                aw_sample(a, pb, bb, 1);
                aw_sample(a, pP, pp, at);
                aw_sample(a, pid, ids, at);
                aw_sample(a, pv, vv, at);
                aw_sample(a, ptype, ty, at);
                aw_sample(a, phead, hd, at);
                aw_sample(a, pscale, sc, at);
            }
            free(pp), free(vv), free(ids), free(ty), free(hd), free(sc);
        }
    }
    free(P);
    if (!ok) {
        aw_abort(a);
        tl_remove_file(tmp);
        snprintf(err, (size_t)cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    if (!aw_close(a) || !tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        snprintf(err, (size_t)cap, "%s", TR("Erro ao gravar o arquivo."));
        return false;
    }
    *frames = nframes;
    return true;
}

// --- USD ------------------------------------------------------------------------------------------------------------

static UsdProp* uattr(UsdArena* a, UsdPrim* p, const char* name, const char* type) {
    UsdProp* pr = usd_add_prop(a, p, name);
    if (pr) pr->type_name = ua_strdup(a, type);
    return pr;
}

static const char* prim_path(UsdArena* a, const UsdPrim* p) {
    char buf[1024];
    const UsdPrim* chain[64];
    int k = 0;
    for (const UsdPrim* q = p; q && q->parent && k < 64; q = q->parent) chain[k++] = q;
    size_t n = 0;
    buf[0] = 0;
    while (k-- > 0 && n < sizeof buf) n += (size_t)snprintf(buf + n, sizeof buf - n, "/%s", chain[k]->name);
    return ua_strdup(a, buf);
}

// A mesh prim with its topology (faces of `copies` copies of m, the next one's vertices after the last).
static void usd_topology(UsdArena* a, UsdPrim* mp, const Mesh* m, int copies) {
    size_t nf = (size_t)m->face_count * (size_t)copies, nl = (size_t)m->loop_count * (size_t)copies;
    int* counts = ua_alloc_raw(a, sizeof(int) * (nf ? nf : 1));
    int* loops = ua_alloc_raw(a, sizeof(int) * (nl ? nl : 1));
    if (!counts || !loops) return;
    size_t r = 0, q = 0;
    for (int c = 0; c < copies; c++)
        for (uint32_t f = 0; f < m->face_count; f++) {
            counts[r++] = (int)m->face_size[f];
            for (uint32_t k = 0; k < m->face_size[f]; k++) loops[q++] = (int)(m->loops[m->face_start[f] + k] + m->vert_count * (uint32_t)c);
        }
    UsdProp* fc = uattr(a, mp, "faceVertexCounts", "int[]");
    if (fc) fc->def = usd_v_array_ref(UT_INT, counts, (uint32_t)r);
    UsdProp* fi = uattr(a, mp, "faceVertexIndices", "int[]");
    if (fi) fi->def = usd_v_array_ref(UT_INT, loops, (uint32_t)q);
    UsdProp* sd = uattr(a, mp, "subdivisionScheme", "token");
    if (sd) sd->def = usd_v_str(a, UT_TOKEN, "none"), sd->uniform = true;
    UsdProp* ds = uattr(a, mp, "doubleSided", "bool");
    if (ds) ds->def = usd_v_bool(a, true), ds->uniform = true;
}

static void usd_extent(UsdArena* a, UsdProp* ext, const float* P, size_t n, double t, bool sample) {
    double bb[6];
    bounds(P, n, bb);
    float e6[6] = { (float)bb[0], (float)bb[1], (float)bb[2], (float)bb[3], (float)bb[4], (float)bb[5] };
    UsdValue v = usd_v_array(a, UT_VEC3F, e6, 2);
    if (sample) usd_add_sample(a, ext, t, v);
    else ext->def = v;
}

static bool write_usd(Exp* e, const char* path, int* frames, char* err, int cap) {
    Scene* s = e->s;
    UsdStage st;
    usd_stage_init(&st);
    UsdArena* a = &st.arena;
    UsdLayer* L = usd_new_layer(&st, path);
    bool ok = L != NULL;
    int nframes = e->f1 - e->f0 + 1;
    if (ok) {
        L->up_axis = e->opt->y_up ? "Y" : "Z";
        L->mpu = 1.0;
        L->has_mpu = true;
        L->doc = "Tlender crowd";
        L->start = e->f0;
        L->end = e->f1;
        L->has_start = L->has_end = true;
        L->tcps = L->fps = s->fps > 0 ? s->fps : 24.0;
        L->has_tcps = L->has_fps = true;
        L->default_prim = "root";
    }
    UsdPrim* root = ok ? usd_new_prim(a, L->root, "root", "Xform", USD_SPEC_DEF) : NULL;
    ok = ok && root;
    for (int k = 0; ok && e->opt->meshes && k < e->nm; k++) {
        XMesh* x = &e->m[k];
        UsdPrim* mp = usd_new_prim(a, root, ua_strdup(a, x->name), "Mesh", USD_SPEC_DEF);
        if (!mp) {
            ok = false;
            break;
        }
        usd_topology(a, mp, x->src, x->nagents);
        x->points = uattr(a, mp, "points", "point3f[]");
        x->extent = uattr(a, mp, "extent", "float3[]");
        if (!x->points || !x->extent) ok = false;
    }
    // the PointInstancer: the types at rest as its prototypes
    UsdPrim* inst = NULL;
    UsdProp *ipos = NULL, *iori = NULL, *isc = NULL, *iproto = NULL, *iids = NULL;
    int proto_of[16][CROWD_MAX_TYPES]; // (crowd, type) -> prototype index
    memset(proto_of, 0xff, sizeof proto_of);
    if (ok && e->opt->points) {
        inst = usd_new_prim(a, root, "crowd_agents", "PointInstancer", USD_SPEC_DEF);
        UsdPrim* protos = inst ? usd_new_prim(a, inst, "Prototypes", "Scope", USD_SPEC_DEF) : NULL;
        UsdProp* rel = inst ? usd_add_prop(a, inst, "prototypes") : NULL;
        if (!inst || !protos || !rel) ok = false;
        else rel->rel = true;
        int np = 0;
        for (int q = 0; ok && q < e->ncrowds; q++) {
            int n2;
            const CrowdDesc* d = NULL;
            crowd_current(s, e->crowds[q], &n2, &d);
            for (int k = 0; d && k < d->type_count; k++) {
                const CrowdTypeCache* c = crowd_type_cache(s, e->crowds[q], k);
                if (!c) continue;
                char nm[96], on[64];
                ident(d->types[k].object >= 0 ? s->objects[d->types[k].object].name : "type", on, sizeof on);
                snprintf(nm, sizeof nm, "type_%d_%d_%s", e->crowds[q], k, on);
                UsdPrim* tp = usd_new_prim(a, protos, ua_strdup(a, nm), "Xform", USD_SPEC_DEF);
                if (!tp) continue;
                for (int p = 0; p < c->part_count; p++) { // each part at rest, in the agent's space
                    const Mesh* m = &s->meshes[s->objects[c->parts[p].object].mesh];
                    char pn[96];
                    ident(s->objects[c->parts[p].object].name, pn, sizeof pn);
                    UsdPrim* mp = usd_new_prim(a, tp, ua_strdup(a, pn), "Mesh", USD_SPEC_DEF);
                    if (!mp) continue;
                    usd_topology(a, mp, m, 1);
                    float* P = ua_alloc_raw(a, sizeof(float) * 3 * (m->vert_count ? m->vert_count : 1));
                    if (!P) continue;
                    for (uint32_t l = 0; l < c->parts[p].corners && l < m->loop_count; l++)
                        memcpy(P + (size_t)m->loops[l] * 3, c->parts[p].vat + (size_t)l * 6, sizeof(float) * 3);
                    UsdProp* pts = uattr(a, mp, "points", "point3f[]");
                    if (pts) pts->def = usd_v_array_ref(UT_VEC3F, P, m->vert_count);
                    UsdProp* ext = uattr(a, mp, "extent", "float3[]");
                    if (ext) usd_extent(a, ext, P, m->vert_count, 0, false);
                }
                usd_add_target(a, rel, prim_path(a, tp));
                if (q < 16) proto_of[q][k] = np;
                np++;
            }
        }
        ipos = inst ? uattr(a, inst, "positions", "point3f[]") : NULL;
        iori = inst ? uattr(a, inst, "orientations", "quath[]") : NULL;
        isc = inst ? uattr(a, inst, "scales", "float3[]") : NULL;
        iproto = inst ? uattr(a, inst, "protoIndices", "int[]") : NULL;
        iids = inst ? uattr(a, inst, "ids", "int64[]") : NULL;
        if (!ipos || !iori || !isc || !iproto || !iids) ok = false;
    }
    float* P = NULL;
    size_t Pcap = 0;
    for (int fi = 0; ok && fi < nframes; fi++) {
        int frame = e->f0 + fi;
        double t = (double)frame;
        for (int k = 0; e->opt->meshes && ok && k < e->nm; k++) {
            XMesh* x = &e->m[k];
            int n = 0;
            const CrowdAgentFrame* f = crowd_frame(s, x->crowd, frame, &n);
            if (!f) continue;
            size_t nv = (size_t)x->src->vert_count * (size_t)x->nagents;
            if (nv * 3 > Pcap) {
                float* np = realloc(P, sizeof(float) * 3 * nv);
                if (!np) {
                    ok = false;
                    break;
                }
                P = np;
                Pcap = nv * 3;
            }
            pose_mesh(e, x, f, P);
            usd_add_sample(a, x->points, t, usd_v_array(a, UT_VEC3F, P, (uint32_t)nv));
            usd_extent(a, x->extent, P, nv, t, true);
        }
        if (inst && ok) {
            size_t total = 0;
            for (int q = 0; q < e->ncrowds; q++) {
                int n = 0;
                if (crowd_frame(s, e->crowds[q], frame, &n)) total += (size_t)n;
            }
            float* pos = malloc(sizeof(float) * 3 * (total + 1));
            float* ori = malloc(sizeof(float) * 4 * (total + 1));
            float* sc = malloc(sizeof(float) * 3 * (total + 1));
            int* pr = malloc(sizeof(int) * (total + 1));
            int64_t* ids = malloc(sizeof(int64_t) * (total + 1));
            if (!pos || !ori || !sc || !pr || !ids) ok = false;
            size_t at = 0;
            for (int q = 0; ok && q < e->ncrowds; q++) {
                int n = 0;
                const CrowdAgentFrame* f = crowd_frame(s, e->crowds[q], frame, &n);
                for (int i = 0; f && i < n; i++) {
                    int pi = q < 16 && f[i].type < CROWD_MAX_TYPES ? proto_of[q][f[i].type] : -1;
                    if (pi < 0) continue;
                    vec3 w = mat4_mul_point(e->conv, f[i].pos);
                    pos[at * 3] = w.x, pos[at * 3 + 1] = w.y, pos[at * 3 + 2] = w.z;
                    float h = f[i].heading * 0.5f; // about +Z (the stage's up when Z up)
                    ori[at * 4] = cosf(h), ori[at * 4 + 1] = 0.0f, ori[at * 4 + 2] = 0.0f, ori[at * 4 + 3] = sinf(h);
                    if (e->opt->y_up) ori[at * 4 + 2] = sinf(h), ori[at * 4 + 3] = 0.0f;
                    float scl = f[i].scale * (e->opt->scale > 0 ? e->opt->scale : 1.0f);
                    sc[at * 3] = sc[at * 3 + 1] = sc[at * 3 + 2] = scl;
                    pr[at] = pi;
                    ids[at] = ((int64_t)e->crowds[q] << 32) | i;
                    at++;
                }
            }
            if (ok) {
                usd_add_sample(a, ipos, t, usd_v_array(a, UT_VEC3F, pos, (uint32_t)at));
                usd_add_sample(a, iori, t, usd_v_array(a, UT_QUATH, ori, (uint32_t)at));
                usd_add_sample(a, isc, t, usd_v_array(a, UT_VEC3F, sc, (uint32_t)at));
                usd_add_sample(a, iproto, t, usd_v_array(a, UT_INT, pr, (uint32_t)at));
                usd_add_sample(a, iids, t, usd_v_array(a, UT_INT64, ids, (uint32_t)at));
            }
            free(pos), free(ori), free(sc), free(pr), free(ids);
        }
    }
    free(P);
    if (ok) { // usda by its extension, else the crate
        const char* dot = strrchr(path, '.');
        bool text = dot && (strcmp(dot, ".usda") == 0 || strcmp(dot, ".USDA") == 0);
        char tmp[1100];
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        FILE* f = tl_fopen(tmp, "wb");
        ok = f != NULL;
        if (ok && text) ok = usda_write(L, f);
        else if (ok) {
            uint8_t* data = NULL;
            size_t len = 0;
            ok = usdc_write(L, &data, &len) && fwrite(data, 1, len, f) == len;
            free(data);
        }
        if (f && fclose(f) != 0) ok = false;
        if (!ok || !tl_replace_file(tmp, path)) {
            tl_remove_file(tmp);
            ok = false;
            snprintf(err, (size_t)cap, "%s", TR("Erro ao gravar o arquivo."));
        }
    } else snprintf(err, (size_t)cap, "%s", TR("Memória insuficiente."));
    usd_stage_free(&st);
    if (ok) *frames = nframes;
    return ok;
}

bool crowd_export(Scene* s, const char* path, const CrowdExportOptions* opt, int* meshes, int* frames, char* err, int cap) {
    char ebuf[256];
    if (!err) err = ebuf, cap = (int)sizeof ebuf;
    err[0] = 0;
    if (meshes) *meshes = 0;
    if (frames) *frames = 0;
    const char* dot = strrchr(path, '.');
    bool abc = dot && (strcmp(dot, ".abc") == 0 || strcmp(dot, ".ABC") == 0);
    bool usd = dot && (!strncmp(dot, ".usd", 4) || !strncmp(dot, ".USD", 4));
    if (!abc && !usd) {
        snprintf(err, (size_t)cap, "%s", TR("Use um arquivo .abc ou .usd / .usda / .usdc."));
        return false;
    }
    CrowdExportOptions def;
    if (!opt) {
        crowd_export_defaults(&def, abc);
        opt = &def;
    }
    Exp e;
    memset(&e, 0, sizeof e);
    e.s = s;
    e.opt = opt;
    float sc = opt->scale > 0 ? opt->scale : 1.0f;
    e.conv = mat4_mul(opt->y_up ? io_axis_from_tlender(IO_AXIS_NEG_Z, IO_AXIS_Y) : mat4_identity(), mat4_scale(v3(sc, sc, sc)));
    int count = crowd_count(s);
    e.f0 = INT32_MAX, e.f1 = INT32_MIN;
    for (int i = 0; i < count && e.ncrowds < 16; i++) {
        if (opt->crowd >= 0 && i != opt->crowd) continue;
        int n = 0, n2;
        const CrowdDesc* d = NULL;
        crowd_frame(s, i, s->frame_current, &n);
        crowd_current(s, i, &n2, &d);
        if (!d) continue;
        e.crowds[e.ncrowds++] = i;
        if (d->start < e.f0) e.f0 = d->start;
        if (d->end > e.f1) e.f1 = d->end;
    }
    if (!e.ncrowds) {
        snprintf(err, (size_t)cap, "%s", TR("Nenhuma multidão para exportar."));
        return false;
    }
    if (opt->frame_start || opt->frame_end) e.f0 = opt->frame_start, e.f1 = opt->frame_end > opt->frame_start ? opt->frame_end : opt->frame_start;
    bool ok = gather(&e);
    double floats = 0.0;
    for (int k = 0; k < e.nm; k++) floats += 3.0 * e.m[k].src->vert_count * e.m[k].nagents * (e.f1 - e.f0 + 1);
    if (ok && opt->meshes && floats > MAX_FLOATS) {
        snprintf(err, (size_t)cap, "%s", TR("Malhas grandes demais para exportar: use os pontos ou um intervalo menor."));
        ok = false;
    }
    int nframes = 0;
    if (ok) ok = abc ? write_abc(&e, path, &nframes, err, cap) : write_usd(&e, path, &nframes, err, cap);
    if (ok && meshes) *meshes = opt->meshes ? e.nm : 0;
    if (ok && frames) *frames = nframes;
    for (int k = 0; k < e.nm; k++) free(e.m[k].agents);
    free(e.m);
    return ok;
}
