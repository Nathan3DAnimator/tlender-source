// FBX export (7.4 binary, or ASCII as the variant), laid out like Blender's exporter writes it so Blender's importer and
// the FBX SDK read it the same way:
// - Axes and units: the global matrix (scale 100 = centimeters, then the chosen forward / up) on the root Models,
//   UnitScaleFactor 1 (Blender's "All Local"); cameras and lights rotated to FBX's +X / -Y view axes.
// - Meshes: positions, polygons (or triangles), per-corner normals, face smoothing, the UV map, material indices.
//   Materials as Phong with Blender's conversions (Shininess from the roughness...), textures with the path mode (or
//   embedded in the Video).
// - Armatures: a Null Model with a LimbNode per bone (local transforms of the current pose; the LimbNode attribute's
//   Size holds the bone's length, read back by Tlender), a BindPose with the rest pose, and per skinned mesh a Skin with
//   one Cluster per bone (weights of the deform bones). Skinned meshes are written in world space, as Blender does.
// - Animation: one stack ("Scene") with the evaluated transform of every node sampled on each frame (layers,
//   AnimGraph, constraints and drivers included), linear keys, constant runs dropped. Frame f is at time (f - 1) / fps,
//   so Blender's importer (1 frame of offset) and Tlender's put it back on frame f.
#include <stdio.h>
#include <stdlib.h>

#include "action.h"
#include "anim.h"
#include "armature.h"
#include "i18n.h"
#include "io_fbx_internal.h"
#include "rig.h"
#include "shapekey.h"

typedef enum ExKind { EX_OBJECT = 0, EX_BONE } ExKind;

typedef struct ExNode {
    ExKind kind;
    int object;            // the Tlender object (bones: their armature)
    int bone;
    int parent;            // ExNode, -1: the root
    int64_t uid, attr_uid, geom_uid;
    const char* type;      // Model type: Mesh, Camera, Light, Null, LimbNode
    bool skinned;          // a mesh deformed by an exported armature: in world space, with a Skin
    float* samples;        // animation: [frame][9] loc, rot (degrees), scale
    double prev_rot[3];    // the previous Euler, for compatible angles
    int nkeys;             // meshes: blend shapes written (the shape keys after the Basis)
    int64_t* chan_uid;     // their BlendShapeChannel deformers
    float* wsamples;       // animation: [frame][nkeys] the keys' values (percent)
} ExNode;

typedef struct ExConn {
    bool op;
    int64_t src, dst;
    const char* prop;
} ExConn;

typedef struct ExTex {
    char path[TL_IMAGE_PATH_LEN];
    int64_t video_uid;
} ExTex;

typedef struct Ex {
    Scene* s;
    const IoExportOptions* opt;
    IoReport* rep;
    FbxWriter w;
    char dir[TL_IMAGE_PATH_LEN];
    dmat4 global;
    double gscale;
    ExNode* nodes;
    int nnode;
    int* node_of;          // per object: its node
    int** bone_node;       // per armature object: per bone, its node (only for exported armatures)
    ExConn* conns;
    int nconn, capconn;
    int64_t next_uid;
    int* mat_used;         // per scene material: its FBX uid index (0: not exported)
    int64_t* mat_uid;
    ExTex* videos;
    int nvideo;
    int lost_paths, embedded, missing;
    bool oom;
} Ex;

static int64_t uid(Ex* e) { return e->next_uid++; }

static void conn(Ex* e, bool op, int64_t src, int64_t dst, const char* prop) {
    if (e->nconn == e->capconn) {
        int cap = e->capconn ? e->capconn * 2 : 256;
        ExConn* n = realloc(e->conns, sizeof *n * (size_t)cap);
        if (!n) {
            e->oom = true;
            return;
        }
        e->conns = n;
        e->capconn = cap;
    }
    e->conns[e->nconn++] = (ExConn){ op, src, dst, prop };
}

// ---------------------------------------------------------------------------------------------------------------------
// Matrices
// ---------------------------------------------------------------------------------------------------------------------

static const double PI = 3.14159265358979323846;

// The node's world matrix in FBX space (the current evaluation of the scene).
static dmat4 node_world(const Ex* e, const ExNode* n, bool rest) {
    const Object* o = &e->s->objects[n->object];
    dmat4 w = dm_mul(e->global, dm_from_mat4(object_matrix(o)));
    if (n->kind == EX_BONE) {
        const Bone* b = &e->s->armatures[o->armature].bones[n->bone];
        return dm_mul(w, dm_from_mat4(rest ? b->rest : b->pose));
    }
    if (o->type == OBJ_CAMERA) w = dm_mul(w, dm_rot_axis(1, PI / 2.0)); // Blender -Z view, FBX +X
    else if (o->type == OBJ_LIGHT) w = dm_mul(w, dm_rot_axis(0, PI / 2.0)); // Blender -Z, FBX -Y
    return w;
}

static dmat4 node_local(const Ex* e, const ExNode* n) {
    dmat4 w = node_world(e, n, false);
    if (n->parent < 0) return w;
    return dm_mul(dm_inverse(node_world(e, &e->nodes[n->parent], false)), w);
}

// Lcl Translation / Rotation (degrees, XYZ, compatible with the previous value) / Scaling.
static void node_trs(Ex* e, ExNode* n, double out[9], bool compat) {
    dmat4 l = node_local(e, n);
    double loc[3], q[4], s[3], eul[3];
    dm_decompose(l, loc, q, s);
    dm_quat_to_euler_xyz(q, compat ? n->prev_rot : NULL, eul);
    memcpy(n->prev_rot, eul, sizeof eul);
    for (int k = 0; k < 3; k++) {
        out[k] = loc[k];
        out[3 + k] = eul[k] * 180.0 / PI;
        out[6 + k] = s[k];
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Header sections
// ---------------------------------------------------------------------------------------------------------------------

static void write_header(Ex* e) {
    FbxWriter* w = &e->w;
    fw_begin(w, "FBXHeaderExtension");
    fw_begin(w, "FBXHeaderVersion"); fw_i32(w, 1003); fw_end(w);
    fw_begin(w, "FBXVersion"); fw_i32(w, w->version); fw_end(w);
    fw_begin(w, "EncryptionType"); fw_i32(w, 0); fw_end(w);
    fw_begin(w, "CreationTimeStamp");
    static const char* const parts[] = { "Version", "Year", "Month", "Day", "Hour", "Minute", "Second", "Millisecond" };
    static const int vals[] = { 1000, 1970, 1, 1, 10, 0, 0, 0 };
    for (int i = 0; i < 8; i++) {
        fw_begin(w, parts[i]);
        fw_i32(w, vals[i]);
        fw_end(w);
    }
    fw_end(w);
    fw_begin(w, "Creator"); fw_str(w, "Tlender - FBX exporter"); fw_end(w);
    fw_begin(w, "SceneInfo");
    fw_name(w, "GlobalInfo", "SceneInfo");
    fw_str(w, "UserData");
    fw_begin(w, "Type"); fw_str(w, "UserData"); fw_end(w);
    fw_begin(w, "Version"); fw_i32(w, 100); fw_end(w);
    fw_begin(w, "MetaData");
    fw_begin(w, "Version"); fw_i32(w, 100); fw_end(w);
    static const char* const meta[] = { "Title", "Subject", "Author", "Keywords", "Revision", "Comment" };
    for (int i = 0; i < 6; i++) {
        fw_begin(w, meta[i]);
        fw_str(w, "");
        fw_end(w);
    }
    fw_end(w);
    fw_begin(w, "Properties70");
    fw_p_string(w, "DocumentUrl", "/foobar.fbx");
    fw_p_string(w, "SrcDocumentUrl", "/foobar.fbx");
    fw_p_string(w, "Original|ApplicationVendor", "Tlender");
    fw_p_string(w, "Original|ApplicationName", "Tlender");
    fw_p_string(w, "Original|ApplicationVersion", "0.1");
    fw_p_string(w, "LastSaved|ApplicationVendor", "Tlender");
    fw_p_string(w, "LastSaved|ApplicationName", "Tlender");
    fw_p_string(w, "LastSaved|ApplicationVersion", "0.1");
    fw_end(w);
    fw_end(w); // SceneInfo
    fw_end(w); // FBXHeaderExtension
    // Blender's fixed id and time (the footer of a binary file is checked against them)
    static const uint8_t file_id[16] = { 0x28, 0xb3, 0x2a, 0xeb, 0xb6, 0x24, 0xcc, 0xc2,
                                         0xbf, 0xc8, 0xb0, 0x2a, 0xa9, 0x2b, 0xfc, 0xf1 };
    fw_begin(w, "FileId"); fw_raw(w, file_id, sizeof file_id); fw_end(w);
    fw_begin(w, "CreationTime"); fw_str(w, "1970-01-01 10:00:00:000"); fw_end(w);
    fw_begin(w, "Creator"); fw_str(w, "Tlender - FBX exporter"); fw_end(w);

    // Axes: up, front (toward the viewer: the opposite of forward), coord = up x front
    IoAxis fwd = e->opt->forward, up = e->opt->up;
    if (fwd % 3 == up % 3) {
        fwd = IO_AXIS_NEG_Z;
        up = IO_AXIS_Y;
    }
    vec3 u = io_axis_vec(up), f = v3_scale(io_axis_vec(fwd), -1.0f), c = v3_cross(u, f);
    int ua = (int)up % 3, fa = (int)fwd % 3, ca = 3 - ua - fa;
    fw_begin(w, "GlobalSettings");
    fw_begin(w, "Version"); fw_i32(w, 1000); fw_end(w);
    fw_begin(w, "Properties70");
    fw_p_int(w, "UpAxis", ua);
    fw_p_int(w, "UpAxisSign", v3_get(u, ua) < 0 ? -1 : 1);
    fw_p_int(w, "FrontAxis", fa);
    fw_p_int(w, "FrontAxisSign", v3_get(f, fa) < 0 ? -1 : 1);
    fw_p_int(w, "CoordAxis", ca);
    fw_p_int(w, "CoordAxisSign", v3_get(c, ca) < 0 ? -1 : 1);
    fw_p_int(w, "OriginalUpAxis", -1);
    fw_p_int(w, "OriginalUpAxisSign", 1);
    fw_p_double(w, "UnitScaleFactor", 1.0);
    fw_p_double(w, "OriginalUnitScaleFactor", 1.0);
    double black[3] = { 0, 0, 0 };
    fw_begin(w, "P");
    fw_str(w, "AmbientColor"); fw_str(w, "ColorRGB"); fw_str(w, "Color"); fw_str(w, "");
    fw_f64(w, black[0]); fw_f64(w, black[1]); fw_f64(w, black[2]);
    fw_end(w);
    fw_p_string(w, "DefaultCamera", "Producer Perspective");
    double fps = e->s->fps > 0.0f ? e->s->fps : 24.0;
    static const double rates[] = { 120, 100, 60, 50, 48, 30, 25, 24, 96, 72 };
    static const int modes[] = { 1, 2, 3, 4, 5, 6, 10, 11, 15, 16 };
    int mode = 14; // custom
    for (int i = 0; i < 10; i++)
        if (fabs(fps - rates[i]) < 1e-6) mode = modes[i];
    fw_p_enum(w, "TimeMode", mode);
    fw_p_time(w, "TimeSpanStart", 0);
    fw_p_time(w, "TimeSpanStop", FBX_KTIME_V7);
    fw_p_double(w, "CustomFrameRate", fps);
    fw_end(w);
    fw_end(w);

    fw_begin(w, "Documents");
    fw_begin(w, "Count"); fw_i32(w, 1); fw_end(w);
    fw_begin(w, "Document");
    fw_i64(w, uid(e));
    fw_str(w, "Scene");
    fw_str(w, "Scene");
    fw_begin(w, "Properties70");
    fw_p_object(w, "SourceObject");
    fw_p_string(w, "ActiveAnimStackName", "");
    fw_end(w);
    fw_begin(w, "RootNode"); fw_i64(w, 0); fw_end(w);
    fw_end(w);
    fw_end(w);
    fw_begin(w, "References");
    fw_end(w);
}

static void write_definitions(Ex* e, const int* counts, const char* const* types, int ntypes) {
    FbxWriter* w = &e->w;
    int total = 0;
    for (int i = 0; i < ntypes; i++) total += counts[i];
    fw_begin(w, "Definitions");
    fw_begin(w, "Version"); fw_i32(w, 100); fw_end(w);
    fw_begin(w, "Count"); fw_i32(w, total); fw_end(w);
    for (int i = 0; i < ntypes; i++) {
        if (!counts[i]) continue;
        fw_begin(w, "ObjectType");
        fw_str(w, types[i]);
        fw_begin(w, "Count"); fw_i32(w, counts[i]); fw_end(w);
        fw_end(w);
    }
    fw_end(w);
}

// ---------------------------------------------------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------------------------------------------------

typedef struct UvHash {
    uint64_t* keys;
    int32_t* vals;
    uint32_t cap;
} UvHash;

static int32_t uv_index(UvHash* h, const float uv[2], double* out, int32_t* n) {
    uint32_t a, b;
    memcpy(&a, &uv[0], 4);
    memcpy(&b, &uv[1], 4);
    uint64_t key = ((uint64_t)a << 32) | b;
    uint32_t mask = h->cap - 1;
    for (uint32_t i = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 40) & mask;; i = (i + 1) & mask) {
        if (h->vals[i] < 0) {
            h->keys[i] = key;
            h->vals[i] = *n;
            out[*n * 2] = uv[0];
            out[*n * 2 + 1] = uv[1];
            return (*n)++;
        }
        if (h->keys[i] == key) return h->vals[i];
    }
}

static void layer_head(FbxWriter* w, const char* name, int version, const char* layer_name, const char* mapping,
                       const char* ref) {
    fw_begin(w, name);
    fw_i32(w, 0);
    fw_begin(w, "Version"); fw_i32(w, version); fw_end(w);
    fw_begin(w, "Name"); fw_str(w, layer_name); fw_end(w);
    fw_begin(w, "MappingInformationType"); fw_str(w, mapping); fw_end(w);
    fw_begin(w, "ReferenceInformationType"); fw_str(w, ref); fw_end(w);
}

static void write_geometry(Ex* e, const ExNode* n) {
    FbxWriter* w = &e->w;
    const Object* o = &e->s->objects[n->object];
    const Mesh* src = &e->s->meshes[o->mesh];
    const Mesh* m = io_export_mesh(e->s, o, e->opt);
    if (!m) m = src;
    bool tri = e->opt->triangulate;
    // Polygons: the faces, or the triangles Tlender renders them with (a fan from each face's first corner)
    uint32_t ntri = 0;
    for (uint32_t f = 0; f < m->face_count; f++) ntri += m->face_size[f] - 2;
    uint32_t npoly = tri ? ntri : m->face_count;
    uint32_t ncorner = tri ? ntri * 3 : m->loop_count;
    int32_t* pvi = malloc(sizeof(int32_t) * (ncorner + 1));
    uint32_t* corner_loop = malloc(sizeof(uint32_t) * (ncorner + 1));
    uint32_t* poly_face = malloc(sizeof(uint32_t) * (npoly + 1));
    double* verts = malloc(sizeof(double) * (size_t)m->vert_count * 3 + 8);
    if (!pvi || !corner_loop || !poly_face || !verts) {
        free(pvi);
        free(corner_loop);
        free(poly_face);
        free(verts);
        e->oom = true;
        return;
    }
    uint32_t k = 0, p = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s0 = m->face_start[f], sz = m->face_size[f];
        if (tri) {
            for (uint32_t i = 1; i + 1 < sz; i++, p++) {
                uint32_t tl[3] = { s0, s0 + i, s0 + i + 1 };
                for (int c = 0; c < 3; c++) {
                    corner_loop[k] = tl[c];
                    pvi[k++] = (int32_t)m->loops[tl[c]];
                }
                poly_face[p] = f;
                pvi[k - 1] = ~pvi[k - 1];
            }
        } else {
            for (uint32_t c = 0; c < sz; c++) {
                corner_loop[k] = s0 + c;
                pvi[k++] = (int32_t)m->loops[s0 + c];
            }
            poly_face[p++] = f;
            pvi[k - 1] = ~pvi[k - 1];
        }
    }
    for (uint32_t v = 0; v < m->vert_count; v++) {
        verts[v * 3] = m->co[v].x;
        verts[v * 3 + 1] = m->co[v].y;
        verts[v * 3 + 2] = m->co[v].z;
    }
    fw_begin(w, "Geometry");
    fw_i64(w, n->geom_uid);
    fw_name(w, o->name, "Geometry");
    fw_str(w, "Mesh");
    fw_begin(w, "Properties70");
    fw_end(w);
    fw_begin(w, "GeometryVersion"); fw_i32(w, 124); fw_end(w);
    fw_begin(w, "Vertices"); fw_arr_f64(w, verts, (size_t)m->vert_count * 3); fw_end(w);
    fw_begin(w, "PolygonVertexIndex"); fw_arr_i32(w, pvi, ncorner); fw_end(w);
    free(verts);
    // Normals per corner (the shading: the smooth faces' corner normals, the face normal of flat ones)
    if (e->opt->normals) {
        double* nr = malloc(sizeof(double) * (size_t)ncorner * 3 + 8);
        vec3* vn = mesh_smooth_face_count(m) ? malloc(sizeof *vn * ((size_t)m->loop_count + 1)) : NULL;
        if (vn) mesh_corner_normals(m, vn);
        if (nr) {
            for (uint32_t q = 0, c = 0; q < npoly; q++) {
                vec3 fn = mesh_face_normal(m, poly_face[q]);
                uint32_t cnt = tri ? 3 : m->face_size[q];
                for (uint32_t i = 0; i < cnt; i++, c++) {
                    vec3 nv = vn && mesh_face_smooth(m, poly_face[q]) ? vn[corner_loop[c]] : fn;
                    nr[c * 3] = nv.x;
                    nr[c * 3 + 1] = nv.y;
                    nr[c * 3 + 2] = nv.z;
                }
            }
            layer_head(w, "LayerElementNormal", 101, "", "ByPolygonVertex", "Direct");
            fw_begin(w, "Normals"); fw_arr_f64(w, nr, (size_t)ncorner * 3); fw_end(w);
            fw_end(w);
        }
        free(nr);
        free(vn);
    }
    // Face smoothing
    int32_t* sm = malloc(sizeof(int32_t) * (npoly + 1));
    if (sm) {
        for (uint32_t q = 0; q < npoly; q++) sm[q] = mesh_face_smooth(m, poly_face[q]) ? 1 : 0;
        layer_head(w, "LayerElementSmoothing", 102, "", "ByPolygon", "Direct");
        fw_begin(w, "Smoothing"); fw_arr_i32(w, sm, npoly); fw_end(w);
        fw_end(w);
        free(sm);
    }
    // UVs: unique values + an index per corner
    bool uvs = e->opt->uvs && mesh_has_uv(m);
    if (uvs) {
        UvHash h = { NULL, NULL, 64 };
        while (h.cap < ncorner * 2) h.cap *= 2;
        h.keys = malloc(sizeof(uint64_t) * h.cap);
        h.vals = malloc(sizeof(int32_t) * h.cap);
        double* uv = malloc(sizeof(double) * (size_t)ncorner * 2 + 8);
        int32_t* ui = malloc(sizeof(int32_t) * (ncorner + 1));
        if (h.keys && h.vals && uv && ui) {
            for (uint32_t i = 0; i < h.cap; i++) h.vals[i] = -1;
            int32_t nuv = 0;
            for (uint32_t c = 0; c < ncorner; c++) ui[c] = uv_index(&h, m->uv[corner_loop[c]], uv, &nuv);
            layer_head(w, "LayerElementUV", 101, "UVMap", "ByPolygonVertex", "IndexToDirect");
            fw_begin(w, "UV"); fw_arr_f64(w, uv, (size_t)nuv * 2); fw_end(w);
            fw_begin(w, "UVIndex"); fw_arr_i32(w, ui, ncorner); fw_end(w);
            fw_end(w);
        } else {
            uvs = false;
        }
        free(h.keys);
        free(h.vals);
        free(uv);
        free(ui);
    }
    // Materials: the FBX index of each face's slot (the object's unique materials, in slot order)
    int fbx_of_slot[TL_MAX_SLOTS], nm = 0, first_mat[TL_MAX_SLOTS];
    for (int sl = 0; sl < TL_MAX_SLOTS; sl++) fbx_of_slot[sl] = 0;
    bool mats = e->opt->materials;
    for (int sl = 0; mats && sl < o->slot_count; sl++) {
        int mi = o->mat_slots[sl];
        if (mi < 0) continue;
        int found = -1;
        for (int q = 0; q < nm; q++)
            if (first_mat[q] == mi) found = q;
        if (found < 0) {
            found = nm;
            first_mat[nm++] = mi;
        }
        fbx_of_slot[sl] = found;
    }
    if (nm) {
        if (nm > 1) {
            int32_t* fm = malloc(sizeof(int32_t) * (npoly + 1));
            if (fm) {
                for (uint32_t q = 0; q < npoly; q++) {
                    int sl = m->face_mat[poly_face[q]];
                    if (sl >= o->slot_count) sl = o->slot_count - 1; // as object_material
                    fm[q] = fbx_of_slot[sl < 0 ? 0 : sl];
                }
                layer_head(w, "LayerElementMaterial", 101, "", "ByPolygon", "IndexToDirect");
                fw_begin(w, "Materials"); fw_arr_i32(w, fm, npoly); fw_end(w);
                fw_end(w);
                free(fm);
            }
        } else {
            int32_t zero = 0;
            layer_head(w, "LayerElementMaterial", 101, "", "AllSame", "IndexToDirect");
            fw_begin(w, "Materials"); fw_arr_i32(w, &zero, 1); fw_end(w);
            fw_end(w);
        }
    }
    fw_begin(w, "Layer");
    fw_i32(w, 0);
    fw_begin(w, "Version"); fw_i32(w, 100); fw_end(w);
    const char* elems[4] = { e->opt->normals ? "LayerElementNormal" : NULL, "LayerElementSmoothing",
                             uvs ? "LayerElementUV" : NULL, nm ? "LayerElementMaterial" : NULL };
    for (int i = 0; i < 4; i++) {
        if (!elems[i]) continue;
        fw_begin(w, "LayerElement");
        fw_begin(w, "Type"); fw_str(w, elems[i]); fw_end(w);
        fw_begin(w, "TypedIndex"); fw_i32(w, 0); fw_end(w);
        fw_end(w);
    }
    fw_end(w);
    fw_end(w); // Geometry
    e->rep->meshes++;
    e->rep->vertices += (int)m->vert_count;
    e->rep->faces += (int)npoly;
    free(pvi);
    free(corner_loop);
    free(poly_face);
}

// ---------------------------------------------------------------------------------------------------------------------
// Node attributes and models
// ---------------------------------------------------------------------------------------------------------------------

static void write_attribute(Ex* e, const ExNode* n) {
    FbxWriter* w = &e->w;
    const Object* o = &e->s->objects[n->object];
    fw_begin(w, "NodeAttribute");
    fw_i64(w, n->attr_uid);
    if (n->kind == EX_BONE) {
        const Bone* b = &e->s->armatures[o->armature].bones[n->bone];
        fw_name(w, b->name, "NodeAttribute");
        fw_str(w, "LimbNode");
        fw_begin(w, "Properties70");
        fw_p_double(w, "Size", b->length > 0.0f ? b->length : v3_len(v3_sub(b->tail, b->head)));
        fw_end(w);
        fw_begin(w, "TypeFlags"); fw_str(w, "Skeleton"); fw_end(w);
    } else if (o->type == OBJ_CAMERA) {
        fw_name(w, o->name, "NodeAttribute");
        fw_str(w, "Camera");
        const RenderSettings* r = &e->s->render;
        double width = r->res_x > 0 ? r->res_x : 1920, height = r->res_y > 0 ? r->res_y : 1080;
        double lens = o->cam_lens_mm > 0.0f ? o->cam_lens_mm : 50.0;
        const double M2I = 0.0393700787;
        const CameraSettings* cs = &o->cam; // camera.h, as Blender's export_fbx_bin (fbx_data_camera_elements)
        double fw_in = cs->sensor_w * M2I, fh_in = cs->sensor_h * M2I;
        double offx = fw_in * cs->shift_x, offy = fw_in * cs->shift_y;
        CameraView cv; // the angles of the render's frame (Blender's angle_x / angle_y)
        camera_view_params(cs, (float)lens, (int)width, (int)height, &cv);
        double ax = 2.0 * atan(cv.half_w), ay = 2.0 * atan(cv.half_h);
        double zero[3] = { 0, 0, 0 };
        fw_begin(w, "Properties70");
        fw_p_vec3(w, "Position", "Vector", "", "A", zero);
        fw_p_enum(w, "AspectRatioMode", 2);
        fw_p_double(w, "AspectWidth", width);
        fw_p_double(w, "AspectHeight", height);
        fw_p_double(w, "PixelAspectRatio", 1.0);
        fw_p_double(w, "FilmWidth", fw_in);
        fw_p_double(w, "FilmHeight", fh_in);
        fw_p_double(w, "FilmAspectRatio", fw_in / fh_in);
        fw_p_double(w, "FilmOffsetX", offx);
        fw_p_double(w, "FilmOffsetY", offy);
        fw_p_enum(w, "ApertureMode", 3);
        fw_p_enum(w, "GateFit", 2);
        fw_p_number(w, "FieldOfView", ax * 180.0 / PI, true);
        fw_p_number(w, "FieldOfViewX", ax * 180.0 / PI, true);
        fw_p_number(w, "FieldOfViewY", ay * 180.0 / PI, true);
        fw_p_number(w, "FocalLength", lens, true);
        fw_p_double(w, "SafeAreaAspectRatio", width / height);
        fw_p_bool(w, "UseDepthOfField", cs->use_dof);
        fw_p_number(w, "FocusDistance", scene_camera_focus(e->s, o) * e->gscale, true);
        fw_p_enum(w, "CameraProjectionType", cs->type == CAM_ORTHO ? 1 : 0);
        fw_p_double(w, "OrthoZoom", cs->ortho_scale);
        fw_p_double(w, "NearPlane", cs->clip_start * e->gscale);
        fw_p_double(w, "FarPlane", cs->clip_end * e->gscale);
        fw_p_enum(w, "BackPlaneDistanceMode", 1);
        fw_p_double(w, "BackPlaneDistance", cs->clip_end * e->gscale);
        fw_end(w);
        fw_begin(w, "TypeFlags"); fw_str(w, "Camera"); fw_end(w);
        fw_begin(w, "GeometryVersion"); fw_i32(w, 124); fw_end(w);
        e->rep->cameras++;
    } else if (o->type == OBJ_LIGHT) {
        fw_name(w, o->name, "NodeAttribute");
        fw_str(w, "Light");
        fw_begin(w, "GeometryVersion"); fw_i32(w, 124); fw_end(w);
        static const int types[4] = { 0, 1, 2, 3 }; // point, sun (directional), spot, area
        double col[3] = { o->light_color[0], o->light_color[1], o->light_color[2] };
        fw_begin(w, "Properties70");
        fw_p_enum(w, "LightType", types[o->light_type & 3]);
        fw_p_bool(w, "CastLight", true);
        fw_p_color(w, "Color", col);
        fw_p_number(w, "Intensity", o->light_power_w * 100.0, true);
        fw_p_enum(w, "DecayType", 2); // inverse square
        fw_p_double(w, "DecayStart", 25.0 * e->gscale);
        fw_p_bool(w, "CastShadows", true);
        double black[3] = { 0, 0, 0 };
        fw_p_color(w, "ShadowColor", black);
        if (o->light_type == LIGHT_SPOT) {
            fw_p_number(w, "OuterAngle", o->light_spot_size * 180.0 / PI, true);
            fw_p_number(w, "InnerAngle", o->light_spot_size * (1.0 - o->light_spot_blend) * 180.0 / PI, true);
        }
        fw_end(w);
        e->rep->lights++;
    } else { // empties and armatures: Null
        fw_name(w, o->name, "NodeAttribute");
        fw_str(w, "Null");
        fw_begin(w, "TypeFlags"); fw_str(w, "Null"); fw_end(w);
    }
    fw_end(w);
}

static void write_model(Ex* e, ExNode* n) {
    FbxWriter* w = &e->w;
    const Object* o = &e->s->objects[n->object];
    const char* name = n->kind == EX_BONE ? e->s->armatures[o->armature].bones[n->bone].name : o->name;
    fw_begin(w, "Model");
    fw_i64(w, n->uid);
    fw_name(w, name, "Model");
    fw_str(w, n->type);
    fw_begin(w, "Version"); fw_i32(w, 232); fw_end(w);
    double trs[9];
    node_trs(e, n, trs, false);
    fw_begin(w, "Properties70");
    fw_p_vec3(w, "Lcl Translation", "Lcl Translation", "", "A", trs);
    fw_p_vec3(w, "Lcl Rotation", "Lcl Rotation", "", "A", trs + 3);
    fw_p_vec3(w, "Lcl Scaling", "Lcl Scaling", "", "A", trs + 6);
    fw_begin(w, "P");
    fw_str(w, "Visibility"); fw_str(w, "Visibility"); fw_str(w, ""); fw_str(w, "A");
    fw_f64(w, n->kind == EX_BONE || o->visible ? 1.0 : 0.0);
    fw_end(w);
    fw_p_int(w, "DefaultAttributeIndex", 0);
    fw_p_enum(w, "InheritType", 1);
    if (n->kind == EX_OBJECT && object_has_mesh(o)) {
        double col[3] = { o->color[0], o->color[1], o->color[2] };
        fw_begin(w, "P");
        fw_str(w, "Color"); fw_str(w, "ColorRGB"); fw_str(w, "Color"); fw_str(w, "");
        fw_f64(w, col[0]); fw_f64(w, col[1]); fw_f64(w, col[2]);
        fw_end(w);
    }
    fw_end(w);
    fw_begin(w, "MultiLayer"); fw_i32(w, 0); fw_end(w);
    fw_begin(w, "MultiTake"); fw_i32(w, 0); fw_end(w);
    fw_begin(w, "Shading"); fw_char(w, 1); fw_end(w);
    fw_begin(w, "Culling"); fw_str(w, "CullingOff"); fw_end(w);
    fw_end(w);
    e->rep->objects += n->kind == EX_OBJECT;
}

// ---------------------------------------------------------------------------------------------------------------------
// Materials and textures
// ---------------------------------------------------------------------------------------------------------------------

static bool read_file(const char* path, uint8_t** data, size_t* size) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    _fseeki64(f, 0, SEEK_END);
    long long n = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    *data = n > 0 ? malloc((size_t)n) : NULL;
    bool ok = *data && fread(*data, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok) {
        free(*data);
        *data = NULL;
        return false;
    }
    *size = (size_t)n;
    return true;
}

static const char* path_base(const char* p) {
    const char* b = p;
    for (const char* q = p; *q; q++)
        if (*q == '/' || *q == '\\') b = q + 1;
    return b;
}

// A Texture (and its Video, once per image file) connected to the material's property.
static void write_texture(Ex* e, const IoTexture* t, int64_t mat_uid, const char* prop, const char* mat_name,
                          const char* path_out) {
    if (!t->path[0]) return;
    FbxWriter* w = &e->w;
    int64_t tex_uid = uid(e);
    // The Video of this image (written once)
    int vi = -1;
    for (int i = 0; i < e->nvideo; i++)
        if (strcmp(e->videos[i].path, t->path) == 0) vi = i;
    bool embed = e->opt->path_mode == IO_PATH_EMBED;
    char rel[TL_IMAGE_PATH_LEN];
    if (embed) snprintf(rel, sizeof rel, "%s", path_base(t->path));
    else if (!io_image_path_for_export(t->path, path_out, e->opt->path_mode, rel, sizeof rel)) e->lost_paths++;
    if (vi < 0) {
        ExTex* nv = realloc(e->videos, sizeof *nv * (size_t)(e->nvideo + 1));
        if (!nv) {
            e->oom = true;
            return;
        }
        e->videos = nv;
        vi = e->nvideo++;
        snprintf(e->videos[vi].path, sizeof e->videos[vi].path, "%s", t->path);
        e->videos[vi].video_uid = uid(e);
        fw_begin(w, "Video");
        fw_i64(w, e->videos[vi].video_uid);
        fw_name(w, path_base(t->path), "Video");
        fw_str(w, "Clip");
        fw_begin(w, "Type"); fw_str(w, "Clip"); fw_end(w);
        fw_begin(w, "Properties70");
        fw_begin(w, "P");
        fw_str(w, "Path"); fw_str(w, "KString"); fw_str(w, "XRefUrl"); fw_str(w, "");
        fw_str(w, t->path);
        fw_end(w);
        fw_end(w);
        fw_begin(w, "UseMipMap"); fw_i32(w, 0); fw_end(w);
        fw_begin(w, "Filename"); fw_str(w, t->path); fw_end(w);
        fw_begin(w, "RelativeFilename"); fw_str(w, rel); fw_end(w);
        if (embed) {
            uint8_t* data;
            size_t size;
            if (read_file(t->path, &data, &size)) {
                fw_begin(w, "Content");
                fw_raw(w, data, size);
                fw_end(w);
                free(data);
                e->embedded++;
            } else {
                e->missing++;
            }
        }
        fw_end(w);
        e->rep->images++;
    }
    fw_begin(w, "Texture");
    fw_i64(w, tex_uid);
    char tname[160];
    snprintf(tname, sizeof tname, "%s_%s", mat_name, prop);
    fw_name(w, tname, "Texture");
    fw_str(w, "");
    fw_begin(w, "Type"); fw_str(w, "TextureVideoClip"); fw_end(w);
    fw_begin(w, "Version"); fw_i32(w, 202); fw_end(w);
    fw_begin(w, "TextureName"); fw_name(w, tname, "Texture"); fw_end(w);
    fw_begin(w, "Properties70");
    fw_p_enum(w, "AlphaSource", t->channel == 3 ? 2 : 0);
    fw_p_enum(w, "CurrentMappingType", 0);
    int wrap = t->extension == IMAGE_EXT_REPEAT ? 0 : 1;
    fw_p_enum(w, "WrapModeU", wrap);
    fw_p_enum(w, "WrapModeV", wrap);
    // Blender's Mapping (Texture type): translation t, rotation -r, scale 1/s; IoTexture is uv' = R(r) S uv + offset
    if (t->offset[0] != 0.0f || t->offset[1] != 0.0f || t->scale[0] != 1.0f || t->scale[1] != 1.0f || t->rotation != 0.0f) {
        double sx = t->scale[0] != 0.0f ? t->scale[0] : 1.0, sy = t->scale[1] != 0.0f ? t->scale[1] : 1.0;
        double cr = cos(t->rotation), sr = sin(t->rotation);
        // offset = -s R t  =>  t = -R^-1 (offset / s)
        double ox = -t->offset[0] / sx, oy = -t->offset[1] / sy;
        double tr[3] = { cr * ox + sr * oy, -sr * ox + cr * oy, 0.0 };
        double rot[3] = { 0, 0, t->rotation * 180.0 / PI }, sc[3] = { sx, sy, 1.0 };
        fw_p_vec3(w, "Translation", "Vector", "", "A", tr);
        fw_p_vec3(w, "Rotation", "Vector", "", "A", rot);
        fw_p_vec3(w, "Scaling", "Vector", "", "A", sc);
    }
    fw_p_bool(w, "UseMaterial", true);
    fw_end(w);
    fw_begin(w, "Media"); fw_name(w, path_base(t->path), "Video"); fw_end(w);
    fw_begin(w, "FileName"); fw_str(w, t->path); fw_end(w);
    fw_begin(w, "RelativeFilename"); fw_str(w, rel); fw_end(w);
    fw_end(w);
    conn(e, true, tex_uid, mat_uid, prop);
    conn(e, false, e->videos[vi].video_uid, tex_uid, NULL);
}

static void write_material(Ex* e, int mi, int64_t mat_uid, const char* path_out) {
    FbxWriter* w = &e->w;
    const Material* ma = &e->s->materials[mi];
    IoPbr p;
    io_pbr_from_material(ma, &p);
    fw_begin(w, "Material");
    fw_i64(w, mat_uid);
    fw_name(w, ma->name, "Material");
    fw_str(w, "");
    fw_begin(w, "Version"); fw_i32(w, 102); fw_end(w);
    fw_begin(w, "ShadingModel"); fw_str(w, "Phong"); fw_end(w);
    fw_begin(w, "MultiLayer"); fw_i32(w, 0); fw_end(w);
    double base[3] = { p.base_color[0], p.base_color[1], p.base_color[2] };
    double em[3] = { p.emission_color[0], p.emission_color[1], p.emission_color[2] };
    double black[3] = { 0, 0, 0 };
    double alpha = p.alpha;
    fw_begin(w, "Properties70");
    fw_p_string(w, "ShadingModel", "Phong");
    fw_p_color(w, "DiffuseColor", base);
    fw_p_number(w, "DiffuseFactor", 1.0, true);
    fw_p_color(w, "EmissiveColor", em);
    fw_p_number(w, "EmissiveFactor", p.emission_strength, true);
    fw_p_color(w, "AmbientColor", black);
    fw_p_number(w, "AmbientFactor", 0.0, true);
    if (alpha < 1e-5 || alpha > 1.0 - 1e-5) {
        double tc[3] = { 1.0 - alpha, 1.0 - alpha, 1.0 - alpha };
        fw_p_color(w, "TransparentColor", tc);
    } else {
        fw_p_color(w, "TransparentColor", base);
    }
    fw_p_number(w, "TransparencyFactor", 1.0 - alpha, true);
    fw_p_number(w, "Opacity", alpha, true);
    fw_p_vec3(w, "NormalMap", "Vector3D", "Vector", "", black);
    fw_p_double(w, "BumpFactor", p.normal_strength);
    fw_p_color(w, "SpecularColor", base);
    fw_p_number(w, "SpecularFactor", p.specular_ior_level / 2.0, true);
    double shin = (1.0 - p.roughness) * 10.0;
    shin *= shin;
    fw_p_number(w, "Shininess", shin, true);
    fw_p_number(w, "ShininessExponent", shin, true);
    fw_p_color(w, "ReflectionColor", base);
    fw_p_number(w, "ReflectionFactor", p.metallic, true);
    fw_end(w);
    fw_end(w);
    e->rep->materials++;
    if (p.approximated) e->rep->skipped++;
    write_texture(e, &p.base_color_tex, mat_uid, "DiffuseColor", ma->name, path_out);
    write_texture(e, &p.alpha_tex, mat_uid, "TransparencyFactor", ma->name, path_out);
    write_texture(e, &p.emission_tex, mat_uid, "EmissiveColor", ma->name, path_out);
    write_texture(e, &p.normal_tex, mat_uid, "NormalMap", ma->name, path_out);
    write_texture(e, &p.roughness_tex, mat_uid, "ShininessExponent", ma->name, path_out);
    write_texture(e, &p.metallic_tex, mat_uid, "ReflectionFactor", ma->name, path_out);
}

// ---------------------------------------------------------------------------------------------------------------------
// Skin and bind poses
// ---------------------------------------------------------------------------------------------------------------------

static void write_matrix(FbxWriter* w, const char* name, dmat4 m) {
    fw_begin(w, name);
    fw_arr_f64(w, m.m, 16);
    fw_end(w);
}

// BindPose of a skinned mesh (mesh_node >= 0) or of an armature alone: the world matrices of the rest pose.
static void write_bind_pose(Ex* e, int mesh_node, int arm_object) {
    FbxWriter* w = &e->w;
    const Object* ao = &e->s->objects[arm_object];
    const Armature* a = &e->s->armatures[ao->armature];
    int arm_node = e->node_of[arm_object];
    int nb = 0;
    for (int b = 0; b < a->bone_count; b++) nb += e->bone_node[arm_object][b] >= 0;
    fw_begin(w, "Pose");
    fw_i64(w, uid(e));
    fw_name(w, mesh_node >= 0 ? e->s->objects[e->nodes[mesh_node].object].name : ao->name, "Pose");
    fw_str(w, "BindPose");
    fw_begin(w, "Type"); fw_str(w, "BindPose"); fw_end(w);
    fw_begin(w, "Version"); fw_i32(w, 100); fw_end(w);
    fw_begin(w, "NbPoseNodes"); fw_i32(w, nb + 1 + (mesh_node >= 0)); fw_end(w);
    if (mesh_node >= 0) {
        fw_begin(w, "PoseNode");
        fw_begin(w, "Node"); fw_i64(w, e->nodes[mesh_node].uid); fw_end(w);
        write_matrix(w, "Matrix", node_world(e, &e->nodes[mesh_node], true));
        fw_end(w);
    }
    fw_begin(w, "PoseNode");
    fw_begin(w, "Node"); fw_i64(w, e->nodes[arm_node].uid); fw_end(w);
    write_matrix(w, "Matrix", node_world(e, &e->nodes[arm_node], true));
    fw_end(w);
    for (int b = 0; b < a->bone_count; b++) {
        int bn = e->bone_node[arm_object][b];
        if (bn < 0) continue;
        fw_begin(w, "PoseNode");
        fw_begin(w, "Node"); fw_i64(w, e->nodes[bn].uid); fw_end(w);
        write_matrix(w, "Matrix", node_world(e, &e->nodes[bn], true));
        fw_end(w);
    }
    fw_end(w);
}

// Blend shapes (Blender's export_fbx_bin): a BlendShape deformer on the geometry, per shape key after the Basis a
// BlendShapeChannel (DeformPercent = value * 100, FullWeights = the key's vertex group * 100) and a Shape geometry with
// the offsets from the key's relative key at the vertices that move.
static int node_shape_keys(const Ex* e, const ExNode* n) {
    if (n->kind != EX_OBJECT || e->opt->apply_deform) return 0;
    const Object* o = &e->s->objects[n->object];
    if (o->type != OBJ_MESH || o->mesh < 0) return 0;
    const ShapeKeys* sk = e->s->meshes[o->mesh].sk;
    return sk && sk->count > 1 && sk->edit_key < 0 ? sk->count - 1 : 0;
}

static void write_blend_shapes(Ex* e, ExNode* n) {
    FbxWriter* w = &e->w;
    const Object* o = &e->s->objects[n->object];
    const Mesh* m = &e->s->meshes[o->mesh];
    const ShapeKeys* sk = m->sk;
    n->nkeys = node_shape_keys(e, n);
    if (!n->nkeys) return;
    n->chan_uid = calloc((size_t)n->nkeys, sizeof *n->chan_uid);
    uint32_t nv = m->vert_count;
    vec3* d = malloc(sizeof *d * (nv ? nv : 1));
    vec3* r = malloc(sizeof *r * (nv ? nv : 1));
    int32_t* idx = malloc(sizeof(int32_t) * (nv ? nv : 1));
    double* dv = malloc(sizeof(double) * 3 * (nv ? nv : 1));
    double* fwts = malloc(sizeof(double) * (nv ? nv : 1));
    if (!n->chan_uid || !d || !r || !idx || !dv || !fwts) {
        e->oom = true;
        n->nkeys = 0;
    }
    int64_t bs = uid(e);
    if (n->nkeys) {
        fw_begin(w, "Deformer");
        fw_i64(w, bs);
        fw_name(w, o->name, "Deformer");
        fw_str(w, "BlendShape");
        fw_begin(w, "Version"); fw_i32(w, 100); fw_end(w);
        fw_end(w);
        conn(e, false, bs, n->geom_uid, NULL);
    }
    for (int t = 0; t < n->nkeys; t++) {
        int k = t + 1, rk = sk->keys[k].relative >= 0 && sk->keys[k].relative < sk->count ? sk->keys[k].relative : 0;
        shapekey_offsets(m, k, d);
        shapekey_offsets(m, rk, r);
        const float* vg = NULL;
        int g = sk->keys[k].vgroup[0] ? mesh_vgroup_find(m, sk->keys[k].vgroup) : -1;
        if (g >= 0) vg = m->vgroups[g].w;
        uint32_t cnt = 0;
        for (uint32_t v = 0; v < nv; v++) {
            vec3 x = v3_sub(d[v], r[v]);
            if (fabsf(x.x) < 1e-6f && fabsf(x.y) < 1e-6f && fabsf(x.z) < 1e-6f) continue;
            idx[cnt] = (int32_t)v;
            dv[cnt * 3] = x.x;
            dv[cnt * 3 + 1] = x.y;
            dv[cnt * 3 + 2] = x.z;
            fwts[cnt] = vg ? (double)vg[v] * 100.0 : 100.0;
            cnt++;
        }
        int64_t shape = uid(e), chan = uid(e);
        n->chan_uid[t] = chan;
        fw_begin(w, "Geometry");
        fw_i64(w, shape);
        fw_name(w, sk->keys[k].name, "Geometry");
        fw_str(w, "Shape");
        fw_begin(w, "Version"); fw_i32(w, 100); fw_end(w);
        fw_begin(w, "Indexes"); fw_arr_i32(w, idx, cnt); fw_end(w);
        fw_begin(w, "Vertices"); fw_arr_f64(w, dv, (size_t)cnt * 3); fw_end(w);
        for (uint32_t q = 0; q < cnt * 3; q++) dv[q] = 0.0;
        fw_begin(w, "Normals"); fw_arr_f64(w, dv, (size_t)cnt * 3); fw_end(w);
        fw_end(w);
        fw_begin(w, "Deformer");
        fw_i64(w, chan);
        fw_name(w, sk->keys[k].name, "SubDeformer");
        fw_str(w, "BlendShapeChannel");
        fw_begin(w, "Version"); fw_i32(w, 100); fw_end(w);
        fw_begin(w, "DeformPercent"); fw_f64(w, sk->keys[k].value * 100.0); fw_end(w);
        fw_begin(w, "FullWeights"); fw_arr_f64(w, fwts, cnt); fw_end(w);
        fw_begin(w, "Properties70");
        fw_p_number(w, "DeformPercent", sk->keys[k].value * 100.0, true);
        fw_end(w);
        fw_end(w);
        conn(e, false, shape, chan, NULL);
        conn(e, false, chan, bs, NULL);
        e->rep->shape_keys++;
    }
    free(d);
    free(r);
    free(idx);
    free(dv);
    free(fwts);
}

static void write_skin(Ex* e, int mesh_node) {
    FbxWriter* w = &e->w;
    const ExNode* mn = &e->nodes[mesh_node];
    const Object* mo = &e->s->objects[mn->object];
    int arm_object = mo->deform_armature;
    const Object* ao = &e->s->objects[arm_object];
    const Armature* a = &e->s->armatures[ao->armature];
    const Mesh* m = &e->s->meshes[mo->mesh];
    write_bind_pose(e, mesh_node, arm_object);
    int64_t skin_uid = uid(e);
    fw_begin(w, "Deformer");
    fw_i64(w, skin_uid);
    fw_name(w, ao->name, "Deformer");
    fw_str(w, "Skin");
    fw_begin(w, "Version"); fw_i32(w, 101); fw_end(w);
    fw_begin(w, "Link_DeformAcuracy"); fw_f64(w, 50.0); fw_end(w);
    fw_end(w);
    conn(e, false, skin_uid, mn->geom_uid, NULL);
    dmat4 mesh_world = node_world(e, mn, true), arm_world = node_world(e, &e->nodes[e->node_of[arm_object]], true);
    int32_t* idx = malloc(sizeof(int32_t) * (m->vert_count + 1));
    double* wts = malloc(sizeof(double) * (m->vert_count + 1));
    if (!idx || !wts) {
        free(idx);
        free(wts);
        e->oom = true;
        return;
    }
    for (int b = 0; b < a->bone_count; b++) {
        int bn = e->bone_node[arm_object][b];
        if (bn < 0) continue;
        const Bone* bone = &a->bones[b];
        int g = bone->deform ? mesh_vgroup_find(m, bone->name) : -1;
        uint32_t n = 0;
        for (uint32_t v = 0; g >= 0 && v < m->vert_count; v++)
            if (m->vgroups[g].w[v] > 0.0f) {
                idx[n] = (int32_t)v;
                wts[n++] = m->vgroups[g].w[v];
            }
        int64_t cl_uid = uid(e);
        fw_begin(w, "Deformer");
        fw_i64(w, cl_uid);
        fw_name(w, bone->name, "SubDeformer");
        fw_str(w, "Cluster");
        fw_begin(w, "Version"); fw_i32(w, 100); fw_end(w);
        fw_begin(w, "UserData"); fw_str(w, ""); fw_str(w, ""); fw_end(w);
        if (n) {
            fw_begin(w, "Indexes"); fw_arr_i32(w, idx, n); fw_end(w);
            fw_begin(w, "Weights"); fw_arr_f64(w, wts, n); fw_end(w);
        }
        dmat4 link = node_world(e, &e->nodes[bn], true);
        write_matrix(w, "Transform", dm_mul(dm_inverse(link), mesh_world)); // in the bone's space (as stored)
        write_matrix(w, "TransformLink", link);
        write_matrix(w, "TransformAssociateModel", arm_world);
        fw_end(w);
        conn(e, false, cl_uid, skin_uid, NULL);
        conn(e, false, e->nodes[bn].uid, cl_uid, NULL);
    }
    free(idx);
    free(wts);
}

// ---------------------------------------------------------------------------------------------------------------------
// Animation
// ---------------------------------------------------------------------------------------------------------------------

typedef struct SavedState {
    vec3* ob;              // loc, rot, scale per object
    float** sk;            // per mesh slot: the shape key values and the evaluation time
    Bone** bones;          // per armature slot
    float* props;
} SavedState;

static bool save_state(const Scene* s, SavedState* st) {
    memset(st, 0, sizeof *st);
    st->ob = malloc(sizeof(vec3) * 3 * ((size_t)s->object_count + 1));
    st->bones = calloc((size_t)s->armature_cap + 1, sizeof *st->bones);
    st->props = malloc(sizeof(float) * ((size_t)s->rig.prop_count + 1));
    if (!st->ob || !st->bones || !st->props) return false;
    for (int i = 0; i < s->object_count; i++) {
        st->ob[i * 3] = s->objects[i].loc;
        st->ob[i * 3 + 1] = s->objects[i].rot;
        st->ob[i * 3 + 2] = s->objects[i].scale;
    }
    for (int a = 0; a < s->armature_cap; a++) {
        if (!s->armatures[a].used || !s->armatures[a].bone_count) continue;
        st->bones[a] = malloc(sizeof(Bone) * (size_t)s->armatures[a].bone_count);
        if (!st->bones[a]) return false;
        memcpy(st->bones[a], s->armatures[a].bones, sizeof(Bone) * (size_t)s->armatures[a].bone_count);
    }
    st->sk = calloc((size_t)s->mesh_cap + 1, sizeof *st->sk);
    if (!st->sk) return false;
    for (int mi = 0; mi < s->mesh_cap; mi++) {
        const ShapeKeys* sk = s->meshes[mi].used ? s->meshes[mi].sk : NULL;
        if (!sk) continue;
        st->sk[mi] = malloc(sizeof(float) * ((size_t)sk->count + 1));
        if (!st->sk[mi]) return false;
        for (int k = 0; k < sk->count; k++) st->sk[mi][k] = sk->keys[k].value;
        st->sk[mi][sk->count] = sk->eval_time;
    }
    for (int p = 0; p < s->rig.prop_count; p++) st->props[p] = s->rig.props[p].value;
    return true;
}

static void restore_state(Scene* s, SavedState* st) {
    if (st->ob)
        for (int i = 0; i < s->object_count; i++) {
            s->objects[i].loc = st->ob[i * 3];
            s->objects[i].rot = st->ob[i * 3 + 1];
            s->objects[i].scale = st->ob[i * 3 + 2];
        }
    for (int a = 0; st->bones && a < s->armature_cap; a++) {
        if (!st->bones[a]) continue;
        for (int b = 0; b < s->armatures[a].bone_count; b++) {
            Bone* bn = &s->armatures[a].bones[b];
            const Bone* sv = &st->bones[a][b];
            bn->loc = sv->loc;
            memcpy(bn->quat, sv->quat, sizeof bn->quat);
            bn->scale = sv->scale;
            bn->bbone_pose = sv->bbone_pose;
            memcpy(bn->cons, sv->cons, sizeof bn->cons);
        }
        free(st->bones[a]);
    }
    if (st->props)
        for (int p = 0; p < s->rig.prop_count; p++) s->rig.props[p].value = st->props[p];
    for (int mi = 0; st->sk && mi < s->mesh_cap; mi++) {
        ShapeKeys* sk = s->meshes[mi].used ? s->meshes[mi].sk : NULL;
        if (sk && st->sk[mi]) {
            for (int k = 0; k < sk->count; k++) sk->keys[k].value = st->sk[mi][k];
            sk->eval_time = st->sk[mi][sk->count];
        }
        free(st->sk[mi]);
    }
    free(st->sk);
    free(st->ob);
    free(st->bones);
    free(st->props);
    memset(st, 0, sizeof *st);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

// The frames sampled: every step of the range, or (no bake) the keys of the exported objects' actions in it.
static float* sample_frames(Ex* e, int* count) {
    int start, end, step;
    io_export_frames(e->s, e->opt, &start, &end, &step);
    *count = 0;
    if (e->opt->bake) {
        int n = (end - start) / step + 1;
        float* f = malloc(sizeof(float) * (size_t)(n + 1));
        if (!f) return NULL;
        for (int i = 0; i < n; i++) f[i] = (float)(start + i * step);
        if (f[n - 1] != (float)end) f[n++] = (float)end;
        *count = n;
        return f;
    }
    int cap = 64, n = 0;
    float* f = malloc(sizeof(float) * (size_t)cap);
    if (!f) return NULL;
    f[n++] = (float)start;
    f[n++] = (float)end;
    for (int i = 0; i < e->s->object_count; i++) {
        if (e->node_of[i] < 0) continue;
        for (int l = 0; l < e->s->layer_count; l++) {
            const Action* a = scene_action_c(e->s, e->s->objects[i].layer_action[l]);
            for (int c = 0; a && c < a->curve_count; c++)
                for (int k = 0; k < a->curves[c].count; k++) {
                    float fr = a->curves[c].keys[k].frame;
                    if (fr < (float)start || fr > (float)end) continue;
                    if (n == cap) {
                        cap *= 2;
                        float* nf = realloc(f, sizeof(float) * (size_t)cap);
                        if (!nf) {
                            free(f);
                            return NULL;
                        }
                        f = nf;
                    }
                    f[n++] = fr;
                }
        }
    }
    qsort(f, (size_t)n, sizeof(float), cmp_float);
    int w = 0;
    for (int i = 0; i < n; i++)
        if (!w || f[i] != f[w - 1]) f[w++] = f[i];
    *count = w;
    return f;
}

static bool varies(const float* v, int n, int stride) {
    for (int i = 1; i < n; i++) {
        float a = v[0], b = v[i * stride];
        if (fabsf(a - b) > 1e-6f * fmaxf(1.0f, fabsf(a))) return true;
    }
    return false;
}

static void write_curve(Ex* e, int64_t cn_uid, const char* prop, const float* frames, const float* v, int n, int stride) {
    FbxWriter* w = &e->w;
    int64_t* times = malloc(sizeof(int64_t) * (size_t)(n + 1));
    float* vals = malloc(sizeof(float) * (size_t)(n + 1));
    if (!times || !vals) {
        free(times);
        free(vals);
        e->oom = true;
        return;
    }
    double fps = e->s->fps > 0.0f ? e->s->fps : 24.0;
    int k = 0;
    for (int i = 0; i < n; i++) { // a key that equals both neighbors adds nothing to a linear curve
        float x = v[i * stride];
        if (i > 0 && i < n - 1) {
            float p = v[(i - 1) * stride], q = v[(i + 1) * stride];
            float tol = 1e-7f * fmaxf(1.0f, fabsf(x));
            if (fabsf(x - p) <= tol && fabsf(x - q) <= tol) continue;
        }
        times[k] = (int64_t)llround(((double)frames[i] - 1.0) / fps * (double)FBX_KTIME_V7);
        vals[k++] = x;
    }
    int64_t cu = uid(e);
    fw_begin(w, "AnimationCurve");
    fw_i64(w, cu);
    fw_name(w, "", "AnimCurve");
    fw_str(w, "");
    fw_begin(w, "Default"); fw_f64(w, vals[0]); fw_end(w);
    fw_begin(w, "KeyVer"); fw_i32(w, 4009); fw_end(w);
    fw_begin(w, "KeyTime"); fw_arr_i64(w, times, (size_t)k); fw_end(w);
    fw_begin(w, "KeyValueFloat"); fw_arr_f32(w, vals, (size_t)k); fw_end(w);
    int32_t flags = 4 | 256 | 8192 | 16384; // linear, Blender's tangent bits
    float attr[4] = { 0.0f, 0.0f, 9.419963346924634e-30f, 0.0f };
    int32_t refc = k;
    fw_begin(w, "KeyAttrFlags"); fw_arr_i32(w, &flags, 1); fw_end(w);
    fw_begin(w, "KeyAttrDataFloat"); fw_arr_f32(w, attr, 4); fw_end(w);
    fw_begin(w, "KeyAttrRefCount"); fw_arr_i32(w, &refc, 1); fw_end(w);
    fw_end(w);
    conn(e, true, cu, cn_uid, prop);
    free(times);
    free(vals);
}

static int write_animation(Ex* e, const float* frames, int nf) {
    FbxWriter* w = &e->w;
    double fps = e->s->fps > 0.0f ? e->s->fps : 24.0;
    int64_t start = (int64_t)llround(((double)frames[0] - 1.0) / fps * (double)FBX_KTIME_V7);
    int64_t stop = (int64_t)llround(((double)frames[nf - 1] - 1.0) / fps * (double)FBX_KTIME_V7);
    int64_t stack = uid(e), layer = uid(e);
    fw_begin(w, "AnimationStack");
    fw_i64(w, stack);
    fw_name(w, "Scene", "AnimStack");
    fw_str(w, "");
    fw_begin(w, "Properties70");
    fw_p_time(w, "LocalStart", start);
    fw_p_time(w, "LocalStop", stop);
    fw_p_time(w, "ReferenceStart", start);
    fw_p_time(w, "ReferenceStop", stop);
    fw_end(w);
    fw_end(w);
    fw_begin(w, "AnimationLayer");
    fw_i64(w, layer);
    fw_name(w, "Scene", "AnimLayer");
    fw_str(w, "");
    fw_end(w);
    conn(e, false, layer, stack, NULL);
    static const char* const props[3] = { "Lcl Translation", "Lcl Rotation", "Lcl Scaling" };
    static const char* const names[3] = { "T", "R", "S" };
    int curves = 0;
    for (int i = 0; i < e->nnode; i++) {
        ExNode* n = &e->nodes[i];
        if (!n->samples) continue;
        for (int p = 0; p < 3; p++) {
            const float* base = n->samples + p * 3;
            if (!varies(base, nf, 9) && !varies(base + 1, nf, 9) && !varies(base + 2, nf, 9)) continue;
            int64_t cn = uid(e);
            fw_begin(w, "AnimationCurveNode");
            fw_i64(w, cn);
            fw_name(w, names[p], "AnimCurveNode");
            fw_str(w, "");
            fw_begin(w, "Properties70");
            fw_p_number(w, "d|X", base[0], true);
            fw_p_number(w, "d|Y", base[1], true);
            fw_p_number(w, "d|Z", base[2], true);
            fw_end(w);
            fw_end(w);
            conn(e, false, cn, layer, NULL);
            conn(e, true, cn, n->uid, props[p]);
            static const char* const ch[3] = { "d|X", "d|Y", "d|Z" };
            for (int c = 0; c < 3; c++) write_curve(e, cn, ch[c], frames, base + c, nf, 9);
            curves++;
        }
    }
    for (int i = 0; i < e->nnode; i++) { // blend shape values: DeformPercent of each channel
        ExNode* n = &e->nodes[i];
        if (!n->wsamples || !n->chan_uid) continue;
        for (int k = 0; k < n->nkeys; k++) {
            const float* base = n->wsamples + k;
            if (!varies(base, nf, n->nkeys)) continue;
            int64_t cn = uid(e);
            fw_begin(w, "AnimationCurveNode");
            fw_i64(w, cn);
            fw_name(w, "DeformPercent", "AnimCurveNode");
            fw_str(w, "");
            fw_begin(w, "Properties70");
            fw_p_number(w, "d|DeformPercent", base[0], true);
            fw_end(w);
            fw_end(w);
            conn(e, false, cn, layer, NULL);
            conn(e, true, cn, n->chan_uid[k], "DeformPercent");
            write_curve(e, cn, "d|DeformPercent", frames, base, nf, n->nkeys);
            curves++;
        }
    }
    return curves;
}

// ---------------------------------------------------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------------------------------------------------

static int add_node(Ex* e, ExKind kind, int object, int bone, const char* type) {
    ExNode* nn = realloc(e->nodes, sizeof *nn * (size_t)(e->nnode + 1));
    if (!nn) {
        e->oom = true;
        return -1;
    }
    e->nodes = nn;
    ExNode* n = &e->nodes[e->nnode];
    memset(n, 0, sizeof *n);
    n->kind = kind;
    n->object = object;
    n->bone = bone;
    n->parent = -1;
    n->type = type;
    n->uid = uid(e);
    n->attr_uid = uid(e);
    n->geom_uid = uid(e);
    return e->nnode++;
}

bool fbx_export_file(Scene* s, const char* path, const IoExportOptions* opt_in, IoReport* rep_in, char* err,
                     size_t err_cap) {
    double t0 = tl_time_seconds();
    IoExportOptions opt;
    if (opt_in) opt = *opt_in;
    else io_format_defaults(&g_io_fbx, NULL, &opt);
    IoReport local;
    IoReport* rep = rep_in ? rep_in : &local;
    memset(rep, 0, sizeof *rep);
    Ex ex;
    memset(&ex, 0, sizeof ex);
    Ex* e = &ex;
    e->s = s;
    e->opt = &opt;
    e->rep = rep;
    e->next_uid = 1000000000ll;
    io_dirname(path, e->dir, sizeof e->dir);
    e->gscale = 100.0 * (opt.scale > 0.0f ? opt.scale : 1.0);
    IoAxis fwd = opt.forward, up = opt.up;
    if (fwd % 3 == up % 3) {
        fwd = IO_AXIS_NEG_Z;
        up = IO_AXIS_Y;
    }
    e->global = dm_mul(dm_scale(e->gscale, e->gscale, e->gscale), dm_from_mat4(io_axis_from_tlender(fwd, up)));
    fw_init(&e->w, opt.variant == 1, 7400);

    // Which objects, as which nodes
    bool* mask = io_export_object_mask(s, &opt);
    e->node_of = malloc(sizeof(int) * ((size_t)s->object_count + 1));
    e->bone_node = calloc((size_t)s->object_count + 1, sizeof *e->bone_node);
    e->mat_uid = calloc((size_t)s->material_count + 1, sizeof *e->mat_uid);
    if (!mask || !e->node_of || !e->bone_node || !e->mat_uid) e->oom = true;
    scene_update_world(s);
    scene_evaluate(s, -1);
    for (int i = 0; i < s->object_count && !e->oom; i++) {
        e->node_of[i] = -1;
        if (!mask[i]) continue;
        const Object* o = &s->objects[i];
        const char* type = "Null";
        if (object_has_mesh(o)) type = "Mesh";
        else if (o->type == OBJ_CAMERA) type = "Camera";
        else if (o->type == OBJ_LIGHT) type = "Light";
        e->node_of[i] = add_node(e, EX_OBJECT, i, -1, type);
    }
    // Bones of the exported armatures
    for (int i = 0; i < s->object_count && !e->oom; i++) {
        const Object* o = &s->objects[i];
        if (e->node_of[i] < 0 || o->type != OBJ_ARMATURE || o->armature < 0) continue;
        const Armature* a = &s->armatures[o->armature];
        e->bone_node[i] = malloc(sizeof(int) * ((size_t)a->bone_count + 1));
        if (!e->bone_node[i]) {
            e->oom = true;
            break;
        }
        for (int b = 0; b < a->bone_count; b++) e->bone_node[i][b] = add_node(e, EX_BONE, i, b, "LimbNode");
        for (int b = 0; b < a->bone_count; b++) {
            int pb = a->bones[b].parent;
            e->nodes[e->bone_node[i][b]].parent = pb >= 0 ? e->bone_node[i][pb] : e->node_of[i];
        }
        rep->armatures++;
        rep->bones += a->bone_count;
    }
    // Parents of the objects; skinned meshes stay in world space
    for (int i = 0; i < s->object_count && !e->oom; i++) {
        int ni = e->node_of[i];
        if (ni < 0) continue;
        const Object* o = &s->objects[i];
        ExNode* n = &e->nodes[ni];
        n->skinned = o->type == OBJ_MESH && o->deform_modifier && o->deform_armature >= 0 && opt.armatures &&
                     !opt.apply_deform && e->node_of[o->deform_armature] >= 0 &&
                     s->objects[o->deform_armature].type == OBJ_ARMATURE;
        if (n->skinned || o->parent < 0 || e->node_of[o->parent] < 0) continue;
        n->parent = e->node_of[o->parent];
        if (o->parent_type == PARENT_BONE && e->bone_node[o->parent]) {
            int b = armature_find_bone(&s->armatures[s->objects[o->parent].armature], o->parent_bone);
            if (b >= 0) n->parent = e->bone_node[o->parent][b];
        }
    }

    // Animation samples (the scene is evaluated on each frame and put back as it was)
    float* frames = NULL;
    int nf = 0;
    if (opt.animation && !e->oom) {
        bool any = false;
        for (int i = 0; i < s->object_count && !any; i++) {
            if (e->node_of[i] < 0) continue;
            const Object* o = &s->objects[i];
            for (int l = 0; l < s->layer_count && !any; l++) any = o->layer_action[l] >= 0;
            any |= o->anim_graph >= 0 && o->anim_graph_on;
        }
        any |= s->rig.driver_count > 0;
        if (any) frames = sample_frames(e, &nf);
        if (frames && nf > 1) {
            SavedState st;
            if (save_state(s, &st)) {
                for (int i = 0; i < e->nnode; i++) {
                    if (e->nodes[i].skinned) continue; // follows its bones (as Blender writes it)
                    e->nodes[i].samples = malloc(sizeof(float) * 9 * (size_t)nf);
                    if (!e->nodes[i].samples) e->oom = true;
                }
                for (int i = 0; i < e->nnode; i++) { // the shape key values of each frame
                    int nk = node_shape_keys(e, &e->nodes[i]);
                    if (!nk) continue;
                    e->nodes[i].wsamples = malloc(sizeof(float) * (size_t)nk * (size_t)nf);
                    if (!e->nodes[i].wsamples) e->oom = true;
                }
                for (int f = 0; f < nf && !e->oom; f++) {
                    anim_evaluate_scene(s, frames[f]);
                    scene_update_world(s);
                    for (int i = 0; i < e->nnode; i++) {
                        ExNode* n = &e->nodes[i];
                        if (!n->samples) continue;
                        double trs[9];
                        node_trs(e, n, trs, f > 0);
                        for (int k = 0; k < 9; k++) n->samples[f * 9 + k] = (float)trs[k];
                    }
                    for (int i = 0; i < e->nnode; i++) {
                        ExNode* n = &e->nodes[i];
                        if (!n->wsamples) continue;
                        const Mesh* m = &s->meshes[s->objects[n->object].mesh];
                        float wb[1025];
                        float* wv = m->sk->count <= 1025 ? wb : malloc(sizeof(float) * (size_t)m->sk->count);
                        if (!wv) continue;
                        shapekeys_slot_weights(m, wv);
                        int nk = m->sk->count - 1;
                        for (int k = 0; k < nk; k++) n->wsamples[(size_t)f * (size_t)nk + (size_t)k] = wv[k + 1] * 100.0f;
                        if (wv != wb) free(wv);
                    }
                }
                rep->frames = nf;
            } else {
                e->oom = true;
            }
            restore_state(s, &st);
        }
    }

    // Counts for the Definitions
    int nmodel = e->nnode, nattr = 0, ngeom = 0, nmat = 0, ndeformer = 0, npose = 0;
    for (int i = 0; i < e->nnode; i++) {
        const ExNode* n = &e->nodes[i];
        if (n->kind == EX_BONE || strcmp(n->type, "Mesh") != 0) nattr++;
        else ngeom++;
        int nk = node_shape_keys(e, n);
        if (nk) {
            ngeom += nk;
            ndeformer += 1 + nk;
        }
        if (n->skinned) {
            const Armature* a = &s->armatures[s->objects[s->objects[n->object].deform_armature].armature];
            ndeformer += 1 + a->bone_count;
            npose++;
        }
    }
    for (int i = 0; i < s->object_count && e->mat_uid; i++) {
        const Object* o = &s->objects[i];
        if (e->node_of[i] < 0 || !object_has_mesh(o) || !opt.materials) continue;
        for (int k = 0; k < o->slot_count; k++) {
            int mi = o->mat_slots[k];
            if (mi >= 0 && mi < s->material_count && !e->mat_uid[mi]) {
                e->mat_uid[mi] = uid(e);
                nmat++;
            }
        }
    }
    for (int i = 0; i < s->object_count; i++)
        if (e->bone_node && e->bone_node[i]) {
            bool skinned = false;
            for (int k = 0; k < e->nnode; k++)
                skinned |= e->nodes[k].skinned && s->objects[e->nodes[k].object].deform_armature == i;
            npose += !skinned;
        }

    if (!e->oom) {
        write_header(e);
        static const char* const types[] = { "GlobalSettings", "Model", "NodeAttribute", "Geometry", "Material",
                                             "Deformer", "Pose", "AnimationStack", "AnimationLayer" };
        int counts[] = { 1, nmodel, nattr, ngeom, nmat, ndeformer, npose, frames && nf > 1, frames && nf > 1 };
        write_definitions(e, counts, types, 9);
        FbxWriter* w = &e->w;
        fw_begin(w, "Objects");
        for (int i = 0; i < e->nnode; i++)
            if (e->nodes[i].kind == EX_BONE || strcmp(e->nodes[i].type, "Mesh") != 0) write_attribute(e, &e->nodes[i]);
        for (int i = 0; i < e->nnode && !e->oom; i++)
            if (e->nodes[i].kind == EX_OBJECT && strcmp(e->nodes[i].type, "Mesh") == 0) {
                write_geometry(e, &e->nodes[i]);
                write_blend_shapes(e, &e->nodes[i]);
            }
        for (int i = 0; i < e->nnode; i++) write_model(e, &e->nodes[i]);
        // Skins, bind poses (also of armatures without a skinned mesh: their rest pose)
        for (int i = 0; i < e->nnode && !e->oom; i++)
            if (e->nodes[i].skinned) write_skin(e, i);
        for (int i = 0; i < s->object_count; i++) {
            if (!e->bone_node[i]) continue;
            bool skinned = false;
            for (int k = 0; k < e->nnode; k++)
                skinned |= e->nodes[k].skinned && s->objects[e->nodes[k].object].deform_armature == i;
            if (!skinned) write_bind_pose(e, -1, i);
        }
        for (int mi = 0; mi < s->material_count; mi++)
            if (e->mat_uid[mi]) write_material(e, mi, e->mat_uid[mi], path);
        int curves = frames && nf > 1 ? write_animation(e, frames, nf) : 0;
        fw_end(w); // Objects
        // Connections: hierarchy, data, materials, then what was collected while writing
        fw_begin(w, "Connections");
        for (int i = 0; i < e->nnode; i++) {
            const ExNode* n = &e->nodes[i];
            fw_begin(w, "C");
            fw_str(w, "OO");
            fw_i64(w, n->uid);
            fw_i64(w, n->parent >= 0 ? e->nodes[n->parent].uid : 0);
            fw_end(w);
            fw_begin(w, "C");
            fw_str(w, "OO");
            fw_i64(w, n->kind == EX_OBJECT && strcmp(n->type, "Mesh") == 0 ? n->geom_uid : n->attr_uid);
            fw_i64(w, n->uid);
            fw_end(w);
            const Object* o = &s->objects[n->object];
            if (n->kind == EX_OBJECT && object_has_mesh(o) && opt.materials) {
                int seen[TL_MAX_SLOTS], ns = 0;
                for (int k = 0; k < o->slot_count; k++) {
                    int mi = o->mat_slots[k];
                    bool dup = false;
                    for (int q = 0; q < ns; q++) dup |= seen[q] == mi;
                    if (mi < 0 || dup) continue;
                    seen[ns++] = mi;
                    fw_begin(w, "C");
                    fw_str(w, "OO");
                    fw_i64(w, e->mat_uid[mi]);
                    fw_i64(w, n->uid);
                    fw_end(w);
                }
            }
        }
        for (int i = 0; i < e->nconn; i++) {
            const ExConn* c = &e->conns[i];
            fw_begin(w, "C");
            fw_str(w, c->op ? "OP" : "OO");
            fw_i64(w, c->src);
            fw_i64(w, c->dst);
            if (c->op) fw_str(w, c->prop);
            fw_end(w);
        }
        fw_end(w);
        // Takes (some readers still look at them)
        fw_begin(w, "Takes");
        fw_begin(w, "Current"); fw_str(w, ""); fw_end(w);
        if (curves) {
            double fps = s->fps > 0.0f ? s->fps : 24.0;
            int64_t a = (int64_t)llround(((double)frames[0] - 1.0) / fps * (double)FBX_KTIME_V7);
            int64_t b = (int64_t)llround(((double)frames[nf - 1] - 1.0) / fps * (double)FBX_KTIME_V7);
            fw_begin(w, "Take");
            fw_str(w, "Scene");
            fw_begin(w, "FileName"); fw_str(w, "Scene.tak"); fw_end(w);
            fw_begin(w, "LocalTime"); fw_i64(w, a); fw_i64(w, b); fw_end(w);
            fw_begin(w, "ReferenceTime"); fw_i64(w, a); fw_i64(w, b); fw_end(w);
            fw_end(w);
            rep->actions = 1;
        } else {
            rep->frames = 0;
        }
        fw_end(w);
    }
    bool ok = !e->oom && fw_save(&e->w, path, err, err_cap);
    if (e->oom && err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    if (ok) {
        if (e->embedded) io_report_warn(rep, TR("%d imagem(ns) embutidas no FBX."), e->embedded);
        if (e->missing) io_report_warn(rep, TR("%d imagem(ns) para o FBX não encontradas."), e->missing);
        if (e->lost_paths) io_report_warn(rep, TR("%d imagem(ns) do FBX não puderam ser copiadas."), e->lost_paths);
        if (rep->skipped) io_report_warn(rep, TR("%d material(is) aproximados (o FBX guarda só o Phong simples)."), rep->skipped);
    }
    for (int i = 0; i < e->nnode; i++) {
        free(e->nodes[i].samples);
        free(e->nodes[i].wsamples);
        free(e->nodes[i].chan_uid);
    }
    for (int i = 0; e->bone_node && i < s->object_count; i++) free(e->bone_node[i]);
    free(e->bone_node);
    free(e->nodes);
    free(e->node_of);
    free(e->conns);
    free(e->mat_uid);
    free(e->videos);
    free(frames);
    free(mask);
    fw_free(&e->w);
    rep->seconds = tl_time_seconds() - t0;
    return ok;
}
