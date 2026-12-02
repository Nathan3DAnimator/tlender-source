// Liquids to and from other programs (liquid.h): the particles and the whitewater as PLY points (x y z vx vy vz type;
// LiquiGen, Houdini and Blender's point cloud importers read it), the surface as an OpenVDB level set with the velocity
// (vdb.h: Blender's, Houdini's and LiquiGen's VDB loaders), sequences of the cache range, and back: a PLY of points as
// the domain's initial liquid, a VDB level set as a mesh. The surface meshes per frame go out through the Alembic
// exporter (the domain is a mesh whose topology changes each frame).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "liquid_internal.h"
#include "mesh.h"
#include "platform.h"
#include "scene.h"
#include "tasks.h"
#include "vdb.h"
#include "volume_grid.h"

static bool fail(char* err, int cap, const char* msg) {
    if (err && cap > 0) snprintf(err, (size_t)cap, "%s", msg);
    return false;
}

// --- PLY ----------------------------------------------------------------------------------------------------------------------

bool liquid_export_points_ply(Scene* s, int domain_object, int frame, const char* path, bool whitewater, char* err, int cap) {
    const LqSim* sim = lq_domain_state_at(s, domain_object, frame);
    if (!sim) return fail(err, cap, N_("o quadro está fora do intervalo do cache do líquido"));
    int np = whitewater ? 0 : sim->p.count, nw = sim->ww.count;
    FILE* f = tl_fopen(path, "wb");
    if (!f) return fail(err, cap, N_("não foi possível criar o arquivo"));
    fprintf(f, "ply\nformat binary_little_endian 1.0\ncomment Tlender liquid, frame %d\n", frame);
    fprintf(f, "comment type: 0 liquid, 1 spray, 2 foam, 3 bubble\nelement vertex %d\n", np + nw);
    fprintf(f, "property float x\nproperty float y\nproperty float z\nproperty float vx\nproperty float vy\nproperty float vz\n");
    fprintf(f, "property uchar type\nend_header\n");
    enum { REC = 25 };
    size_t chunk = 65536;
    unsigned char* buf = malloc(chunk * REC);
    bool ok = buf != NULL;
    for (int pass = 0; pass < 2 && ok; pass++) {
        int n = pass == 0 ? np : nw;
        for (int a = 0; a < n && ok; a += (int)chunk) {
            int b = a + (int)chunk < n ? a + (int)chunk : n;
            for (int p = a; p < b; p++) {
                float v[6];
                unsigned char t;
                if (pass == 0) {
                    v[0] = sim->p.px[p], v[1] = sim->p.py[p], v[2] = sim->p.pz[p];
                    v[3] = sim->p.vx[p], v[4] = sim->p.vy[p], v[5] = sim->p.vz[p];
                    t = 0;
                } else {
                    v[0] = sim->ww.px[p], v[1] = sim->ww.py[p], v[2] = sim->ww.pz[p];
                    v[3] = sim->ww.vx[p], v[4] = sim->ww.vy[p], v[5] = sim->ww.vz[p];
                    t = (unsigned char)(sim->ww.type[p] + 1);
                }
                memcpy(buf + (size_t)(p - a) * REC, v, 24); // the file is little endian, as this machine
                buf[(size_t)(p - a) * REC + 24] = t;
            }
            ok = fwrite(buf, REC, (size_t)(b - a), f) == (size_t)(b - a);
        }
    }
    free(buf);
    ok = fclose(f) == 0 && ok;
    return ok ? true : fail(err, cap, N_("erro ao gravar o arquivo"));
}

// A PLY's vertices: x y z and the velocity when present (vx vy vz or velocity_x...), ascii or binary of either endianness.
typedef struct PlyProp {
    char name[32];
    int size;    // bytes
    char kind;   // 'f' float, 'd' double, 'i' signed, 'u' unsigned
    int list;    // a list property (skipped)
} PlyProp;

static int ply_type(const char* t, char* kind) {
    static const struct { const char* n; int size; char kind; } T[] = {
        { "char", 1, 'i' },  { "int8", 1, 'i' },    { "uchar", 1, 'u' },  { "uint8", 1, 'u' },   { "short", 2, 'i' },
        { "int16", 2, 'i' }, { "ushort", 2, 'u' },  { "uint16", 2, 'u' }, { "int", 4, 'i' },     { "int32", 4, 'i' },
        { "uint", 4, 'u' },  { "uint32", 4, 'u' },  { "float", 4, 'f' },  { "float32", 4, 'f' }, { "double", 8, 'd' },
        { "float64", 8, 'd' },
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++)
        if (strcmp(t, T[i].n) == 0) {
            *kind = T[i].kind;
            return T[i].size;
        }
    return 0;
}

static double ply_value(const unsigned char* p, const PlyProp* pr, bool big) {
    unsigned char b[8];
    for (int i = 0; i < pr->size; i++) b[i] = big ? p[pr->size - 1 - i] : p[i];
    switch (pr->kind) {
    case 'f': {
        float v;
        memcpy(&v, b, 4);
        return v;
    }
    case 'd': {
        double v;
        memcpy(&v, b, 8);
        return v;
    }
    case 'i':
        if (pr->size == 1) return (int8_t)b[0];
        if (pr->size == 2) return (int16_t)(b[0] | b[1] << 8);
        return (int32_t)((uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24);
    default:
        if (pr->size == 1) return b[0];
        if (pr->size == 2) return (uint16_t)(b[0] | b[1] << 8);
        return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    }
}

bool lq_ply_read_points(const char* path, LqParticles* out, bool* has_velocity, char* err, int cap) {
    memset(out, 0, sizeof *out);
    *has_velocity = false;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return fail(err, cap, N_("não foi possível abrir o arquivo"));
    char line[512];
    if (!fgets(line, sizeof line, f) || strncmp(line, "ply", 3) != 0) {
        fclose(f);
        return fail(err, cap, N_("não é um arquivo PLY"));
    }
    int format = -1; // 0 ascii, 1 little, 2 big
    long long vcount = -1;
    bool in_vertex = false, vertex_first = true, seen_element = false;
    PlyProp props[32];
    int nprop = 0;
    while (fgets(line, sizeof line, f)) {
        char a[64] = "", b[64] = "", c[64] = "", d[64] = "";
        int n = sscanf(line, "%63s %63s %63s %63s", a, b, c, d);
        if (n <= 0) continue;
        if (strcmp(a, "end_header") == 0) break;
        if (strcmp(a, "format") == 0) format = strcmp(b, "ascii") == 0 ? 0 : strcmp(b, "binary_little_endian") == 0 ? 1 : strcmp(b, "binary_big_endian") == 0 ? 2 : -1;
        else if (strcmp(a, "element") == 0) {
            in_vertex = strcmp(b, "vertex") == 0;
            if (in_vertex) {
                vcount = atoll(c);
                vertex_first = !seen_element;
            }
            seen_element = true;
        } else if (strcmp(a, "property") == 0 && in_vertex && nprop < 32) {
            PlyProp* p = &props[nprop++];
            memset(p, 0, sizeof *p);
            if (strcmp(b, "list") == 0) {
                p->list = 1;
                snprintf(p->name, sizeof p->name, "%s", d);
            } else {
                p->size = ply_type(b, &p->kind);
                snprintf(p->name, sizeof p->name, "%s", c);
            }
        }
    }
    if (format < 0 || vcount < 0 || !vertex_first) {
        fclose(f);
        return fail(err, cap, N_("PLY sem vértices no começo (ou formato desconhecido)"));
    }
    int ix[6] = { -1, -1, -1, -1, -1, -1 };
    static const char* const NAMES[6][2] = { { "x", "x" }, { "y", "y" }, { "z", "z" }, { "vx", "velocity_x" }, { "vy", "velocity_y" }, { "vz", "velocity_z" } };
    int rec = 0;
    for (int i = 0; i < nprop; i++) {
        if (props[i].list || !props[i].size) {
            if (format != 0) {
                fclose(f);
                return fail(err, cap, N_("PLY com listas nos vértices"));
            }
            continue;
        }
        for (int q = 0; q < 6; q++)
            if (strcmp(props[i].name, NAMES[q][0]) == 0 || strcmp(props[i].name, NAMES[q][1]) == 0) ix[q] = i;
        rec += props[i].size;
    }
    if (ix[0] < 0 || ix[1] < 0 || ix[2] < 0) {
        fclose(f);
        return fail(err, cap, N_("PLY sem x, y, z"));
    }
    *has_velocity = ix[3] >= 0 && ix[4] >= 0 && ix[5] >= 0;
    if (vcount > 50000000 || !lq_particles_reserve(out, (int)(vcount ? vcount : 1))) {
        fclose(f);
        return fail(err, cap, N_("sem memória"));
    }
    int ofs[32];
    for (int i = 0, o = 0; i < nprop; i++) ofs[i] = o, o += props[i].list ? 0 : props[i].size;
    unsigned char* r = malloc((size_t)(rec ? rec : 1));
    bool ok = r != NULL;
    for (long long p = 0; p < vcount && ok; p++) {
        double v[6] = { 0, 0, 0, 0, 0, 0 };
        if (format == 0) {
            double vals[32];
            for (int i = 0; i < nprop && ok; i++) ok = fscanf(f, "%lf", &vals[i]) == 1;
            for (int q = 0; q < 6 && ok; q++)
                if (ix[q] >= 0) v[q] = vals[ix[q]];
        } else {
            ok = fread(r, 1, (size_t)rec, f) == (size_t)rec;
            for (int q = 0; q < 6 && ok; q++)
                if (ix[q] >= 0) v[q] = ply_value(r + ofs[ix[q]], &props[ix[q]], format == 2);
        }
        if (!ok) break;
        out->px[p] = (float)v[0], out->py[p] = (float)v[1], out->pz[p] = (float)v[2];
        out->vx[p] = (float)v[3], out->vy[p] = (float)v[4], out->vz[p] = (float)v[5];
        out->count = (int)p + 1;
    }
    free(r);
    fclose(f);
    if (!ok) {
        lq_particles_free(out);
        return fail(err, cap, N_("o arquivo PLY terminou antes dos vértices"));
    }
    return true;
}

// --- VDB ----------------------------------------------------------------------------------------------------------------------

bool liquid_export_vdb(Scene* s, int domain_object, int frame, const char* path, char* err, int cap) {
    const LqSim* sim = lq_domain_state_at(s, domain_object, frame);
    if (!sim) return fail(err, cap, N_("o quadro está fora do intervalo do cache do líquido"));
    VolumeGridSet set;
    memset(&set, 0, sizeof set);
    set.frame = (float)frame;
    VolumeGrid* sg = volume_set_add(&set, "surface", VG_FLOAT, sim->g.h);
    bool ok = sg != NULL;
    if (ok) {
        volume_grid_free(sg);
        ok = lq_surface_levelset(&sim->g, &sim->set, sim->p.px, sim->p.py, sim->p.pz, sim->p.count, sg);
    }
    // the velocity at the fluid cells' centres (the mean of the faces)
    VolumeGrid* vg = ok ? volume_set_add(&set, "velocity", VG_VEC3, sim->g.h) : NULL;
    const LqGrid* g = &sim->g;
    if (vg && sim->cnt && sim->u[0]) {
        float hh = g->h;
        vg->xform = mat4_mul(mat4_translate(v3_add(g->origin, v3(0.5f * hh, 0.5f * hh, 0.5f * hh))), mat4_scale(v3(hh, hh, hh)));
        for (int k = 1; k <= g->rz && ok; k++)
            for (int j = 1; j <= g->ry && ok; j++)
                for (int i = 1; i <= g->rx; i++) {
                    size_t id = lq_idx(g, i, j, k);
                    if (sim->cnt[id] <= 0) continue;
                    float v[3] = { 0.5f * (sim->u[0][id] + sim->u[0][lq_idx(g, i + 1, j, k)]),
                                   0.5f * (sim->u[1][id] + sim->u[1][lq_idx(g, i, j + 1, k)]),
                                   0.5f * (sim->u[2][id] + sim->u[2][lq_idx(g, i, j, k + 1)]) };
                    if (!volume_grid_set(vg, i, j, k, v)) {
                        ok = false;
                        break;
                    }
                }
    }
    if (!ok) {
        volume_set_free(&set);
        return fail(err, cap, N_("sem memória"));
    }
    VdbWriteOptions opt = { true, true };
    ok = vdb_write(path, &set, &opt, err, cap);
    volume_set_free(&set);
    return ok;
}

// The frame's path: the last run of '#' (or of digits) replaced by the frame, as Blender's sequences
static void frame_path(const char* first, int frame, char* out, int cap) {
    const char* hash = strrchr(first, '#');
    if (hash) {
        const char* a = hash;
        while (a > first && a[-1] == '#') a--;
        int width = (int)(hash - a) + 1;
        snprintf(out, (size_t)cap, "%.*s%0*d%s", (int)(a - first), first, width, frame, hash + 1);
        return;
    }
    vdb_sequence_path(first, frame, out, cap);
}

bool liquid_export_sequence(Scene* s, int domain_object, const char* first_path, int kind, int task_id, char* err, int cap) {
    const LiquidSettings* ls = liquid_settings_of(s, domain_object);
    if (!ls || ls->role != LIQ_DOMAIN) return fail(err, cap, N_("o objeto não é um domínio de líquido"));
    int a = ls->frame_start, b = ls->frame_end;
    int keep = s->frame_current;
    bool ok = true;
    for (int fr = a; fr <= b && ok; fr++) {
        if (task_id && task_cancel_requested(task_id)) {
            ok = fail(err, cap, N_("cancelado"));
            break;
        }
        char path[1024];
        frame_path(first_path, fr, path, sizeof path);
        ok = kind == LIQ_EXPORT_VDB ? liquid_export_vdb(s, domain_object, fr, path, err, cap)
                                    : liquid_export_points_ply(s, domain_object, fr, path, kind == LIQ_EXPORT_PLY_WW, err, cap);
        if (task_id) {
            task_set_progress(task_id, (float)(fr - a + 1) / (float)(b - a + 1));
            task_step((float)(fr - a + 1) / (float)(b - a + 1));
        }
    }
    if (s->frame_current != keep) s->frame_current = keep;
    return ok;
}

int liquid_import_vdb_mesh(Scene* s, const char* path, char* err, int cap) {
    VolumeGridSet set;
    memset(&set, 0, sizeof set);
    if (!vdb_read(path, &set, NULL, 0, err, cap)) return -1;
    const VolumeGrid* g = volume_set_find(&set, "surface");
    for (int i = 0; !g && i < set.count; i++)
        if (set.grids[i].type == VG_FLOAT && set.grids[i].grid_class == VG_CLASS_LEVEL_SET) g = &set.grids[i];
    for (int i = 0; !g && i < set.count; i++)
        if (set.grids[i].type == VG_FLOAT) g = &set.grids[i]; // a density: the surface at 0.5
    LqSurface m;
    if (!g || !lq_surface_from_grid(g, 2, &m)) {
        volume_set_free(&set);
        fail(err, cap, N_("o arquivo não tem um nível (level set) ou densidade"));
        return -1;
    }
    char name[VG_NAME_LEN + 8];
    snprintf(name, sizeof name, "%s", g->name[0] ? g->name : "surface");
    volume_set_free(&set);
    int mi = scene_alloc_mesh(s);
    if (mi < 0) {
        lq_surface_free(&m);
        fail(err, cap, N_("sem memória"));
        return -1;
    }
    Mesh* mesh = &s->meshes[mi];
    for (int v = 0; v < m.vert_count; v++) mesh_add_vert(mesh, v3(m.pos[3 * v], m.pos[3 * v + 1], m.pos[3 * v + 2]));
    for (int q = 0; q < m.quad_count; q++) mesh_add_face(mesh, m.quads + 4 * q, 4);
    lq_surface_free(&m);
    mesh_set_smooth(mesh, true);
    mesh_rebuild(mesh);
    mesh->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
    if (!o) return -1;
    o->mesh = mi;
    return s->object_count - 1;
}
