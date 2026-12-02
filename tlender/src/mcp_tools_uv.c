// MCP tools, F3: uv_unwrap and set_uv (contracts in mcp_mesh.h, mcp_tool_util.h and
// notas-dev/mcp-modelagem-auditoria.md "Fase 1: contratos"): the operations of uv.h without a mouse. The selection
// lives on the vertices, so selecting the asked faces could take others along: uv_unwrap runs on a copy that has only
// the asked faces and writes back their corners (and the seams the automatic unwrap placed). Nothing else of the mesh
// changes: not the selection, not the topology. Main thread; CPU data only.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mcp_mesh.h"
#include "mcp_tool_util.h"
#include "scene.h"
#include "uv.h"

enum { UVM_ANGLE = 0, UVM_MIN_STRETCH, UVM_AUTO, UVM_SMART, UVM_CUBE, UVM_CYLINDER, UVM_SPHERE, UVM_RESET, UVM_COUNT };

static const char* const k_methods[UVM_COUNT] = { "angle_based", "min_stretch", "auto", "smart", "cube", "cylinder", "sphere", "reset" };

#define M_BIT(m) (1u << (m))

// The settings and the methods that take each one.
static const struct {
    const char* name;
    uint32_t methods;
    const char* takes;
} k_settings[] = {
    { "margin", M_BIT(UVM_ANGLE) | M_BIT(UVM_MIN_STRETCH) | M_BIT(UVM_AUTO) | M_BIT(UVM_SMART), "angle_based, min_stretch, auto, smart" },
    { "angle_limit", M_BIT(UVM_AUTO) | M_BIT(UVM_SMART), "auto, smart" },
    { "cube_size", M_BIT(UVM_CUBE), "cube" },
    { "pack", M_BIT(UVM_ANGLE) | M_BIT(UVM_MIN_STRETCH), "angle_based, min_stretch" },
};

typedef struct UvArgs {
    int method;
    float margin, angle_limit, cube_size; // margin, angle_limit < 0: the method's default
    bool pack;
} UvArgs;

static bool known_keys(McpCall* c, const char* tool, const char* const* keys) {
    for (uint32_t i = 0; i < c->args->count; i++) {
        bool known = false;
        for (int k = 0; keys[k]; k++) known |= strcmp(c->args->members[i].key, keys[k]) == 0;
        if (!known) {
            char list[240] = "";
            for (int k = 0; keys[k]; k++) snprintf(list + strlen(list), sizeof list - strlen(list), " %s", keys[k]);
            mcp_fail(c, "%s has no \"%s\"; it takes:%s", tool, c->args->members[i].key, list);
            return false;
        }
    }
    return true;
}

static bool arg_range(McpCall* c, const char* key, double lo, double hi, float* out) {
    const JsonValue* v = mcp_arg(c, key);
    if (!v) return true;
    if (v->type != JSON_NUMBER || !(v->num >= lo && v->num <= hi)) {
        mcp_fail(c, "\"%s\" is a number from %g to %g", key, lo, hi);
        return false;
    }
    *out = (float)v->num;
    return true;
}

static bool read_settings(McpCall* c, UvArgs* a) {
    const JsonValue* mv = mcp_arg(c, "method");
    const char* name = mv ? mcp_arg_str(c, "method", "") : k_methods[UVM_ANGLE];
    a->method = -1;
    for (int i = 0; i < UVM_COUNT; i++)
        if (name && strcmp(name, k_methods[i]) == 0) a->method = i;
    if (a->method < 0) {
        mcp_fail(c, "\"method\": angle_based (default), min_stretch, auto, smart, cube, cylinder, sphere or reset");
        return false;
    }
    for (int i = 0; i < (int)(sizeof k_settings / sizeof k_settings[0]); i++)
        if (mcp_arg(c, k_settings[i].name) && !(k_settings[i].methods & M_BIT(a->method))) {
            mcp_fail(c, "\"%s\" does nothing with method \"%s\": it belongs to %s", k_settings[i].name, k_methods[a->method], k_settings[i].takes);
            return false;
        }
    a->margin = -1.0f;
    a->angle_limit = -1.0f;
    a->cube_size = 2.0f;
    a->pack = true;
    const JsonValue* pack = mcp_arg(c, "pack");
    if (pack) {
        if (pack->type != JSON_TRUE && pack->type != JSON_FALSE) {
            mcp_fail(c, "\"pack\" is true or false");
            return false;
        }
        a->pack = pack->type == JSON_TRUE;
    }
    return arg_range(c, "margin", 0, 1, &a->margin) && arg_range(c, "angle_limit", 1, 89, &a->angle_limit) &&
           arg_range(c, "cube_size", 0.001, MCP_MESH_MAX_COORD, &a->cube_size);
}

// --- The faces on their own ----------------------------------------------------------------------------------------------

typedef struct UvPart {
    Mesh* m;          // a mesh with the asked faces only (their corners in the same order, UVs, pins and seams)
    uint32_t* face;   // its face k is the mesh's face face[k]
    uint32_t* vert;   // its vertex v is the mesh's vertex vert[v]
    uint32_t n;
} UvPart;

static void part_free(UvPart* p) {
    if (p->m) mesh_free(p->m);
    free(p->m);
    free(p->face);
    free(p->vert);
}

static bool part_make(const Mesh* m, const uint32_t* asked, uint32_t n, UvPart* p) {
    memset(p, 0, sizeof *p);
    uint32_t nv = m->vert_count ? m->vert_count : 1, ne = m->edge_count ? m->edge_count : 1;
    uint32_t* map = malloc(sizeof *map * nv); // the mesh's vertex -> the part's
    uint32_t(*seams)[2] = malloc(sizeof *seams * ne);
    uint32_t* corner = malloc(sizeof *corner * MCP_MESH_MAX_FACE_SIZE);
    float(*uv)[2] = malloc(sizeof *uv * MCP_MESH_MAX_FACE_SIZE);
    p->face = malloc(sizeof *p->face * n);
    p->vert = malloc(sizeof *p->vert * nv);
    p->m = calloc(1, sizeof *p->m);
    bool ok = map && seams && corner && uv && p->face && p->vert && p->m;
    uint32_t loops = 0;
    if (ok) {
        mesh_reset(p->m);
        memset(map, 0xff, sizeof *map * nv);
        p->n = n;
    }
    for (uint32_t k = 0; ok && k < n; k++) {
        uint32_t f = asked[k], s = m->face_start[f], size = m->face_size[f];
        if (size > MCP_MESH_MAX_FACE_SIZE) {
            ok = false;
            break;
        }
        for (uint32_t i = 0; i < size; i++) {
            uint32_t v = m->loops[s + i];
            if (map[v] == UINT32_MAX) {
                p->vert[p->m->vert_count] = v;
                map[v] = mesh_add_vert(p->m, m->co[v]);
            }
            corner[i] = map[v];
            uv[i][0] = mesh_has_uv(m) ? m->uv[s + i][0] : 0.0f;
            uv[i][1] = mesh_has_uv(m) ? m->uv[s + i][1] : 0.0f;
        }
        mesh_add_face_uv(p->m, corner, uv, size);
        p->face[k] = f;
        loops += size;
        ok = p->m->face_count == k + 1 && p->m->loop_count == loops;
    }
    if (ok) {
        mesh_rebuild(p->m);
        for (uint32_t k = 0; m->lflag && p->m->lflag && k < n; k++)
            memcpy(p->m->lflag + p->m->face_start[k], m->lflag + m->face_start[asked[k]], m->face_size[asked[k]]);
        uint32_t count = 0;
        for (uint32_t e = 0; e < m->edge_count; e++) {
            if (!mesh_edge_seam(m, e)) continue;
            uint32_t a = 0, b = 0;
            mesh_edge_verts(m, e, &a, &b);
            if (map[a] == UINT32_MAX || map[b] == UINT32_MAX) continue;
            seams[count][0] = map[a];
            seams[count][1] = map[b];
            count++;
        }
        if (count) mesh_set_seam_pairs(p->m, (const uint32_t(*)[2])seams, count, true);
    }
    free(map);
    free(seams);
    free(corner);
    free(uv);
    if (!ok) part_free(p);
    return ok;
}

static bool part_run(const UvPart* p, const UvArgs* a, UvResult* r) {
    Mesh* m = p->m;
    memset(r, 0, sizeof *r);
    if (a->method == UVM_ANGLE || a->method == UVM_MIN_STRETCH) {
        UvUnwrapOptions o;
        uv_unwrap_defaults(&o);
        o.method = a->method == UVM_ANGLE ? UV_CONFORMAL : UV_MIN_STRETCH;
        if (a->margin >= 0.0f) o.margin = a->margin;
        o.pack = a->pack;
        o.selected_only = false;
        return uv_unwrap(m, &o, r);
    }
    if (a->method == UVM_AUTO) {
        UvAutoOptions o;
        uv_auto_defaults(&o);
        if (a->margin >= 0.0f) o.margin = a->margin;
        if (a->angle_limit >= 0.0f) o.sharp_angle = a->angle_limit;
        o.keep_seams = true;
        o.selected_only = false;
        return uv_auto_unwrap(m, &o, r);
    }
    // Blender's Smart UV Project defaults: 66 degrees, no margin
    if (a->method == UVM_SMART)
        return uv_smart_project(m, a->angle_limit >= 0.0f ? a->angle_limit : 66.0f, a->margin >= 0.0f ? a->margin : 0.0f, false, r);
    if (a->method == UVM_CUBE) uv_project_cube(m, a->cube_size, false);
    else if (a->method == UVM_CYLINDER) uv_project_cylinder(m, false);
    else if (a->method == UVM_SPHERE) uv_project_sphere(m, false);
    else uv_reset(m, false);
    int* island = malloc(sizeof *island * (m->face_count ? m->face_count : 1));
    if (!island) return false;
    r->islands = uv_islands(m, NULL, island);
    free(island);
    r->faces = m->face_count;
    r->distortion = uv_distortion(m, NULL, &r->flipped);
    return true;
}

static int t_uv_unwrap(McpCall* c) {
    static const char* const keys[] = { "object", "method", "faces", "margin", "angle_limit", "cube_size", "pack", "topo", NULL };
    if (!known_keys(c, "uv_unwrap", keys)) return MCP_DONE;
    int obj, mi;
    Mesh* m = mcp_need_mesh(c, "object", true, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    UvArgs a;
    if (!read_settings(c, &a)) return MCP_DONE;
    if (!m->face_count) return mcp_fail(c, "this mesh has no faces to unwrap");
    uint32_t* faces = NULL;
    uint32_t n = 0;
    if (mcp_arg(c, "faces")) {
        if (!mcp_arg_indices(c, "faces", m->face_count, m->face_count, true, &faces, &n)) return MCP_DONE;
        if (!n) {
            free(faces);
            return mcp_fail(c, "\"faces\" is empty: give the face indices, or leave it out to unwrap every face");
        }
    } else {
        n = m->face_count;
        faces = malloc(sizeof *faces * n);
        if (!faces) return mcp_fail(c, "out of memory: nothing was changed");
        for (uint32_t f = 0; f < n; f++) faces[f] = f;
    }
    UvPart p;
    if (!part_make(m, faces, n, &p)) {
        free(faces);
        return mcp_fail(c, "out of memory: nothing was changed");
    }
    free(faces);
    UvResult r;
    if (!part_run(&p, &a, &r)) {
        part_free(&p);
        return mcp_fail(c, "\"%s\" could not unwrap these faces (no area, or no memory): nothing was changed. Try method cube, or other faces",
                        k_methods[a.method]);
    }
    // everything is checked before the first write
    bool had_uv = mesh_has_uv(m), differs = !had_uv;
    float box[4] = { 1e30f, 1e30f, -1e30f, -1e30f };
    for (uint32_t k = 0; k < p.n; k++) {
        const float(*from)[2] = (const float(*)[2])(p.m->uv + p.m->face_start[k]);
        uint32_t size = m->face_size[p.face[k]];
        for (uint32_t i = 0; i < size; i++) {
            if (!isfinite(from[i][0]) || !isfinite(from[i][1])) {
                part_free(&p);
                return mcp_fail(c, "\"%s\" gave invalid UVs on face %u (degenerate geometry): nothing was changed", k_methods[a.method], p.face[k]);
            }
            box[0] = fminf(box[0], from[i][0]);
            box[1] = fminf(box[1], from[i][1]);
            box[2] = fmaxf(box[2], from[i][0]);
            box[3] = fmaxf(box[3], from[i][1]);
        }
        if (had_uv && memcmp(m->uv[m->face_start[p.face[k]]], from, sizeof *from * size) != 0) differs = true;
    }
    mesh_uv_map_add(m, NULL); // a mesh without a map gets one (the other faces on the unit square, as Blender)
    for (uint32_t k = 0; k < p.n; k++)
        memcpy(m->uv[m->face_start[p.face[k]]], p.m->uv[p.m->face_start[k]], sizeof *m->uv * m->face_size[p.face[k]]);
    uint32_t seams_before = mesh_seam_count(m);
    for (uint32_t e = 0; a.method == UVM_AUTO && e < p.m->edge_count; e++) {
        if (!mesh_edge_seam(p.m, e)) continue;
        uint32_t x = 0, y = 0;
        mesh_edge_verts(p.m, e, &x, &y);
        uint32_t pair[1][2] = { { p.vert[x], p.vert[y] } };
        uint32_t at = mesh_find_edge(m, pair[0][0], pair[0][1]);
        if (at < m->edge_count && !mesh_edge_seam(m, at)) mesh_set_seam_pairs(m, (const uint32_t(*)[2])pair, 1, true);
    }
    uint32_t new_seams = mesh_seam_count(m) - seams_before;
    part_free(&p);
    if (differs || new_seams) {
        mesh_uv_changed(m);
        if (new_seams) m->overlay_dirty = true;
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "uv_unwrap %s", c->host->scene->objects[obj].name);
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "method", k_methods[a.method]);
    jw_kint(&w, "topo", m->topo_stamp);
    jw_kint(&w, "islands", r.islands);
    jw_kint(&w, "faces", r.faces);
    if (a.method == UVM_AUTO) jw_kint(&w, "seams", new_seams);
    jw_key(&w, "distortion");
    mcp_jw_num(&w, r.distortion);
    jw_kint(&w, "flipped", r.flipped);
    jw_key(&w, "uv_bounds");
    jw_arr_begin(&w);
    for (int i = 0; i < 4; i++) mcp_jw_num(&w, box[i]);
    jw_arr_end(&w);
    mcp_jw_shared_with(&w, c->host->scene, mi, obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- set_uv -----------------------------------------------------------------------------------------------------------

static int t_set_uv(McpCall* c) {
    static const char* const keys[] = { "object", "uv", "start", "topo", NULL };
    if (!known_keys(c, "set_uv", keys)) return MCP_DONE;
    int obj, mi;
    Mesh* m = mcp_need_mesh(c, "object", true, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    if (!m->loop_count) return mcp_fail(c, "this mesh has no face corners: UVs live on the corners of faces");
    uint32_t start = 0;
    const JsonValue* sv = mcp_arg(c, "start");
    if (sv) {
        if (sv->type != JSON_NUMBER || sv->num != floor(sv->num) || !(sv->num >= 0 && sv->num < (double)m->loop_count))
            return mcp_fail(c, "\"start\" is a face corner, a whole number from 0 to %u (corners go face after face: add up the sizes of the "
                               "faces before; get_mesh what=faces lists them)", m->loop_count - 1);
        start = (uint32_t)sv->num;
    }
    if (!mcp_arg(c, "uv")) return mcp_fail(c, "\"uv\" is required: flat [u,v,...], one pair per face corner");
    float* uv = NULL;
    uint32_t n = 0;
    if (!mcp_arg_floats(c, "uv", 2, MCP_MESH_MAX_LOOPS, &uv, &n)) return MCP_DONE;
    if (!n || n > m->loop_count - start) {
        free(uv);
        if (!n) return mcp_fail(c, "\"uv\" is empty: give [u,v,...], one pair per face corner");
        return mcp_fail(c, "\"uv\" has %u corners from corner %u, the mesh has %u corners (0..%u): send at most %u", n, start, m->loop_count,
                        m->loop_count - 1, m->loop_count - start);
    }
    _Static_assert(sizeof *m->uv == 2 * sizeof(float), "a corner's UV is two packed floats");
    if (!mesh_has_uv(m) || memcmp(m->uv + start, uv, sizeof *m->uv * n) != 0) {
        mesh_uv_map_add(m, NULL);
        memcpy(m->uv + start, uv, sizeof *m->uv * n);
        mesh_uv_changed(m);
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "set_uv %s", c->host->scene->objects[obj].name);
    }
    free(uv);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kint(&w, "set", n);
    jw_kint(&w, "topo", m->topo_stamp);
    mcp_jw_shared_with(&w, c->host->scene, mi, obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- The table --------------------------------------------------------------------------------------------------------

static const McpToolInfo k_uv_tools[] = {
    { "uv_unwrap", "Unwrap UVs",
      "Unwraps a mesh object's UV map (Blender's U menu), one undo step; made if missing. method: angle_based (default) and min_stretch "
      "(islands cut at the seams, set_mesh_data seam; margin, pack), auto (places the missing seams itself; margin, angle_limit), smart "
      "(Smart UV Project; angle_limit, margin), cube (cube_size meters, default 2: u,v = coordinate / cube_size + 0.5, so cube_size = "
      "the side of a centered square region fills [0,1]), cylinder and sphere (around Z), reset (each face on the whole square). "
      "faces: only these faces change (default all); the selection is neither used nor changed. For a sticker or lettering on a region: "
      "give the region its own material slot (assign_material slot, set_mesh_data materials), unwrap just those faces (or place each "
      "corner with set_uv), link ShaderNodeTexCoord UV to the texture's Vector (edit_material) and check with render_view. Answer: "
      "islands, faces, seams (auto: new ones), distortion, flipped, uv_bounds [umin,vmin,umax,vmax].",
      "{\"type\":\"object\",\"properties\":{\"object\":{\"type\":\"string\"},\"method\":{\"type\":\"string\",\"enum\":[\"angle_based\","
      "\"min_stretch\",\"auto\",\"smart\",\"cube\",\"cylinder\",\"sphere\",\"reset\"]},"
      "\"faces\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},\"margin\":{\"type\":\"number\"},"
      "\"angle_limit\":{\"type\":\"number\",\"description\":\"degrees, 1..89\"},\"cube_size\":{\"type\":\"number\"},"
      "\"pack\":{\"type\":\"boolean\"},\"topo\":{\"type\":\"integer\"}},\"required\":[\"object\"]}",
      true, false, false, t_uv_unwrap },
    { "set_uv", "Set UVs",
      "Writes UVs corner by corner (one undo step; the UV map is made if missing). uv: flat [u,v,...] for consecutive face corners from "
      "\"start\" (default 0). Corners go face after face, in each face in the order of get_mesh's face verts: face f starts at the sum of "
      "the sizes of the faces before it. Read them back with get_mesh what=faces fields [\"uv\"]. (0,0) is the bottom left of the image.",
      "{\"type\":\"object\",\"properties\":{\"object\":{\"type\":\"string\"},\"uv\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},"
      "\"start\":{\"type\":\"integer\"},\"topo\":{\"type\":\"integer\"}},\"required\":[\"object\",\"uv\"]}",
      true, false, false, t_set_uv },
};

McpToolTable mcp_tools_uv_table(void) { return (McpToolTable){ k_uv_tools, (int)(sizeof k_uv_tools / sizeof k_uv_tools[0]) }; }
