#include "clipboard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "fileio.h"
#include "i18n.h"
#include "imagelib.h"
#include "io_common.h"
#include "platform.h"
#include "rig.h"
#include "shgroup.h"
#include "uv_edit.h"
#include "view3d.h"

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

// ---------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------

bool scene_extract_objects(const Scene* src, const bool* mask, Scene* out) {
    scene_init_empty(out);
    int n = src->object_count, count = 0;
    for (int i = 0; i < n; i++) count += !mask || mask[i];
    int* obj_of = malloc(sizeof(int) * (size_t)(n + 1));
    int* mesh_of = malloc(sizeof(int) * (size_t)(src->mesh_cap + 1));
    int* arm_of = malloc(sizeof(int) * (size_t)(src->armature_cap + 1));
    int* mat_of = malloc(sizeof(int) * (size_t)(src->material_count + 1));
    int* act_of = malloc(sizeof(int) * (size_t)(src->action_cap + 1));
    bool ok = obj_of && mesh_of && arm_of && mat_of && act_of && scene_reserve_objects(out, count);
    if (ok) {
        for (int i = 0; i < src->mesh_cap; i++) mesh_of[i] = -1;
        for (int i = 0; i < src->armature_cap; i++) arm_of[i] = -1;
        for (int i = 0; i < src->material_count; i++) mat_of[i] = -1;
        for (int i = 0; i < src->action_cap; i++) act_of[i] = -1;
    }
    for (int i = 0; i < n && ok; i++) {
        obj_of[i] = -1;
        if (mask && !mask[i]) continue;
        Object o = src->objects[i];
        if (o.mesh >= 0 && o.mesh < src->mesh_cap && src->meshes[o.mesh].used) {
            if (mesh_of[o.mesh] < 0) {
                int slot = scene_alloc_mesh(out);
                if (slot < 0) {
                    ok = false;
                    break;
                }
                mesh_copy(&out->meshes[slot], &src->meshes[o.mesh]);
                out->meshes[slot].refcount = 0;
                mesh_of[o.mesh] = slot;
            }
            o.mesh = mesh_of[o.mesh];
            out->meshes[o.mesh].refcount++;
        } else {
            o.mesh = -1;
        }
        if (o.type == OBJ_ARMATURE && o.armature >= 0 && o.armature < src->armature_cap && src->armatures[o.armature].used) {
            if (arm_of[o.armature] < 0) {
                int slot = scene_alloc_armature(out);
                if (slot < 0) {
                    ok = false;
                    break;
                }
                armature_free(&out->armatures[slot]);
                if (!armature_copy(&out->armatures[slot], &src->armatures[o.armature])) {
                    ok = false;
                    break;
                }
                out->armatures[slot].refcount = 0;
                arm_of[o.armature] = slot;
            }
            o.armature = arm_of[o.armature];
            out->armatures[o.armature].refcount++;
        }
        if (o.type == OBJ_HAIR && o.hair >= 0 && o.hair < src->hair_cap && src->hairs[o.hair].used) { // a copy of the hair data
            int slot = scene_alloc_hair(out);
            if (slot < 0) {
                ok = false;
                break;
            }
            hair_free(&out->hairs[slot]);
            if (!hair_copy(&out->hairs[slot], &src->hairs[o.hair])) {
                ok = false;
                break;
            }
            out->hairs[slot].refcount = 1;
            o.hair = slot;
        } else if (o.type == OBJ_HAIR) {
            o.hair = -1;
        }
        if (o.type == OBJ_GPENCIL && o.gpencil >= 0 && o.gpencil < src->gpencil_cap && src->gpencils[o.gpencil].used) {
            int slot = scene_alloc_gpencil(out); // a copy of the Grease Pencil data
            if (slot < 0) {
                ok = false;
                break;
            }
            gp_data_free(&out->gpencils[slot]);
            if (!gp_data_copy(&out->gpencils[slot], &src->gpencils[o.gpencil])) {
                ok = false;
                break;
            }
            out->gpencils[slot].uid = gp_new_uid();
            out->gpencils[slot].refcount = 1;
            o.gpencil = slot;
        } else if (o.type == OBJ_GPENCIL) {
            o.gpencil = -1;
        }
        for (int k = 0; k < o.slot_count && k < TL_MAX_SLOTS; k++) {
            int mi = o.mat_slots[k];
            if (mi < 0 || mi >= src->material_count) {
                o.mat_slots[k] = -1;
                continue;
            }
            if (mat_of[mi] < 0) {
                if (!scene_reserve_materials(out, out->material_count + 1) ||
                    !material_copy(&out->materials[out->material_count], &src->materials[mi])) {
                    ok = false;
                    break;
                }
                material_detach_instance(&out->materials[out->material_count]); // another scene: the parent's index means nothing
                mat_of[mi] = out->material_count++;
            }
            o.mat_slots[k] = mat_of[mi];
        }
        // The base layer's action (the other layers belong to the scene's layer stack, which isn't copied)
        int ai = o.layer_action[0];
        for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) o.layer_action[l] = -1;
        if (ai >= 0 && ai < src->action_cap && src->actions[ai].used) {
            if (act_of[ai] < 0) {
                int slot = scene_add_action(out, src->actions[ai].name);
                if (slot < 0) {
                    ok = false;
                    break;
                }
                action_free(&out->actions[slot]);
                if (!action_copy(&out->actions[slot], &src->actions[ai])) {
                    ok = false;
                    break;
                }
                act_of[ai] = slot;
            }
            o.layer_action[0] = act_of[ai];
        }
        o.anim_graph = -1; // graphs stay in their scene
        o.anim_graph_on = false;
        if (o.parent >= 0 && (o.parent >= n || (mask && !mask[o.parent]))) { // keeps its place without the parent
            mat4 world = object_matrix(&src->objects[i]);
            o.parent = -1;
            o.parent_bone[0] = '\0';
            o.parent_inv = mat4_identity();
            o.parent_mat = mat4_identity();
            object_set_world_matrix(&o, world);
        }
        if (o.deform_armature >= 0 && (o.deform_armature >= n || (mask && !mask[o.deform_armature]))) o.deform_armature = -1;
        obj_of[i] = out->object_count;
        out->objects[out->object_count++] = o;
    }
    if (ok && out->material_count) { // the node groups the materials use, as copies of out's own
        NodeTree** trees = malloc(sizeof *trees * (size_t)out->material_count);
        for (int i = 0; trees && i < out->material_count; i++) trees[i] = out->materials[i].tree;
        ok = trees && shgroups_bring(out, trees, out->material_count);
        free(trees);
    }
    if (ok) {
        for (int i = 0; i < out->object_count; i++) {
            Object* o = &out->objects[i];
            if (o->parent >= 0) o->parent = obj_of[o->parent];
            if (o->deform_armature >= 0) o->deform_armature = obj_of[o->deform_armature];
        }
        if (src->active >= 0 && src->active < n) out->active = obj_of[src->active];
        ok = rig_data_copy(&out->rig, &src->rig);
        if (ok) rig_objects_removed(out, obj_of, n);
        out->render = src->render;
        out->fps = src->fps;
        if (ok && src->image_count) { // the UDIM tile lists of the images the materials use (imagelib_sync)
            ok = imagelib_copy(&out->images, &out->image_count, src->images, src->image_count);
            out->image_cap = out->image_count;
        }
    }
    free(obj_of);
    free(mesh_of);
    free(arm_of);
    free(mat_of);
    free(act_of);
    if (!ok) {
        scene_clear(out);
        scene_init_empty(out);
    }
    return ok;
}

// The buffer: the last copy of this process (also being written to the file by a thread) and its stamp, written next
// to the file once it is complete. A stamp in the file that isn't ours: another Tlender copied after us.
static Scene s_objs;
static bool s_objs_valid;
static char s_objs_stamp[64];
static TlThread* s_writer;

typedef struct ObjWrite {
    char path[1100], stamp_path[1100], stamp[64];
} ObjWrite;
static ObjWrite s_write;

static void buffer_paths(const char* dir, char* file, char* stamp, size_t cap) {
    snprintf(file, cap, "%s/copybuffer.tlend", dir);
    snprintf(stamp, cap, "%s/copybuffer.id", dir);
}

static int write_buffer(void* arg) {
    ObjWrite* w = arg;
    View3D v;
    view3d_init(&v);
    char err[256];
    if (scene_save_file(&s_objs, &v, w->path, err, sizeof err)) {
        char tmp[1110];
        snprintf(tmp, sizeof tmp, "%s.tmp", w->stamp_path);
        FILE* f = tl_fopen(tmp, "wb");
        if (f) {
            fputs(w->stamp, f);
            fclose(f);
            tl_replace_file(tmp, w->stamp_path);
        }
    }
    return 0;
}

void clipboard_objects_wait(void) {
    if (s_writer) tl_thread_join(s_writer);
    s_writer = NULL;
}

static bool read_stamp(const char* path, char* out, size_t cap) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = '\0';
    return n > 0;
}

int clipboard_objects_copy(const Scene* s, const char* dir, char* err, size_t err_cap) {
    int count = scene_selected_count(s);
    if (!count) {
        set_err(err, err_cap, TR("Nada selecionado para copiar"));
        return 0;
    }
    bool* mask = malloc(sizeof(bool) * (size_t)s->object_count);
    if (!mask) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return 0;
    }
    for (int i = 0; i < s->object_count; i++) mask[i] = s->objects[i].selected;
    clipboard_objects_wait(); // the thread reads the old buffer
    if (s_objs_valid) scene_clear(&s_objs);
    s_objs_valid = scene_extract_objects(s, mask, &s_objs);
    free(mask);
    if (!s_objs_valid) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return 0;
    }
    static unsigned s_serial;
    snprintf(s_objs_stamp, sizeof s_objs_stamp, "%.0f-%p-%u", tl_time_seconds() * 1e6, (void*)&s_serial, ++s_serial);
    if (dir && dir[0]) {
        buffer_paths(dir, s_write.path, s_write.stamp_path, sizeof s_write.path);
        snprintf(s_write.stamp, sizeof s_write.stamp, "%s", s_objs_stamp);
        tl_remove_file(s_write.stamp_path); // a paste elsewhere waits for the new file
        s_writer = tl_thread_start(write_buffer, &s_write);
        if (!s_writer) write_buffer(&s_write);
    }
    return s_objs.object_count;
}

bool clipboard_objects_available(const char* dir) {
    if (s_objs_valid) return true;
    if (!dir || !dir[0]) return false;
    char file[1100], stamp[1100], id[64];
    buffer_paths(dir, file, stamp, sizeof file);
    return read_stamp(stamp, id, sizeof id);
}

int clipboard_objects_paste(Scene* s, const char* dir, char* err, size_t err_cap) {
    Scene tmp;
    bool from_memory = s_objs_valid;
    if (dir && dir[0]) { // another Tlender's copy, when the stamp next to the file isn't this process's last one
        char file[1100], stamp[1100], id[64];
        buffer_paths(dir, file, stamp, sizeof file);
        if (!s_writer && read_stamp(stamp, id, sizeof id) && (!s_objs_valid || strcmp(id, s_objs_stamp) != 0)) {
            char e[256] = "";
            if (!scene_load_file(&tmp, NULL, file, e, sizeof e)) {
                set_err(err, err_cap, e);
                return 0;
            }
            from_memory = false;
            goto merge;
        }
    }
    if (!from_memory) {
        set_err(err, err_cap, TR("Nada copiado"));
        return 0;
    }
    if (!scene_extract_objects(&s_objs, NULL, &tmp)) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return 0;
    }
merge:;
    int count = tmp.object_count;
    if (!count) {
        scene_clear(&tmp);
        set_err(err, err_cap, TR("Nada copiado"));
        return 0;
    }
    if (!io_import_finish(s, &tmp, NULL, NULL, err, err_cap)) return 0;
    return count;
}

// ---------------------------------------------------------------------------
// Shader Editor nodes
// ---------------------------------------------------------------------------

static Node* s_nodes;
static NodeLink* s_node_links;
static int s_node_count, s_node_link_count;

int clipboard_nodes_copy(const NodeTree* t) {
    int map[NT_MAX_NODES], n = 0;
    for (int i = 0; i < t->node_count; i++) map[i] = t->nodes[i].selected ? n++ : -1;
    if (!n) return 0;
    Node* nodes = malloc(sizeof *nodes * (size_t)n);
    NodeLink* links = malloc(sizeof *links * (size_t)(t->link_count ? t->link_count : 1));
    if (!nodes || !links) {
        free(nodes);
        free(links);
        return 0;
    }
    for (int i = 0; i < t->node_count; i++)
        if (map[i] >= 0) nodes[map[i]] = t->nodes[i];
    int nl = 0;
    for (int l = 0; l < t->link_count; l++) {
        NodeLink k = t->links[l];
        if (k.from < 0 || k.to < 0 || map[k.from] < 0 || map[k.to] < 0) continue;
        k.from = (int16_t)map[k.from];
        k.to = (int16_t)map[k.to];
        links[nl++] = k;
    }
    free(s_nodes);
    free(s_node_links);
    s_nodes = nodes;
    s_node_links = links;
    s_node_count = n;
    s_node_link_count = nl;
    return n;
}

bool clipboard_nodes_empty(void) { return s_node_count == 0; }

int clipboard_nodes_paste(NodeTree* t, float x, float y) {
    if (!s_node_count) return 0;
    float cx = 0, cy = 0;
    for (int i = 0; i < s_node_count; i++) {
        cx += s_nodes[i].x;
        cy += s_nodes[i].y;
    }
    cx /= (float)s_node_count;
    cy /= (float)s_node_count;
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = false;
    int map[NT_MAX_NODES], added = 0;
    for (int i = 0; i < s_node_count; i++) {
        map[i] = -1;
        if (t->node_count >= NT_MAX_NODES) continue;
        Node nd = s_nodes[i];
        if (!node_def(nd.type)) continue; // a node group that is gone
        nd.x += x - cx;
        nd.y += y - cy;
        nd.selected = true;
        map[i] = t->node_count;
        t->nodes[t->node_count++] = nd;
        t->active = map[i];
        added++;
    }
    for (int l = 0; l < s_node_link_count; l++) {
        NodeLink k = s_node_links[l];
        if (map[k.from] >= 0 && map[k.to] >= 0) nodetree_link(t, map[k.from], k.from_sock, map[k.to], k.to_sock);
    }
    return added;
}

// ---------------------------------------------------------------------------
// AnimGraph nodes
// ---------------------------------------------------------------------------

typedef struct GraphClip {
    AgNode nodes[AG_MAX_NODES];
    int node_count;
    AgLink links[AG_MAX_LINKS];
    int link_count;
    AgStateMachine sms[AG_MAX_NODES]; // the machine of each state machine node (by clip node)
    AgParam params[AG_MAX_PARAMS];    // the source graph's, to map the node's indices by name
    int param_count;
} GraphClip;
static GraphClip* s_graph;

int clipboard_graph_copy(const AnimGraph* g) {
    int map[AG_MAX_NODES], n = 0;
    for (int i = 0; i < g->node_count; i++) map[i] = g->nodes[i].selected && g->nodes[i].type != AGN_OUTPUT ? n++ : -1;
    if (!n) return 0;
    GraphClip* c = s_graph ? s_graph : malloc(sizeof *c);
    if (!c) return 0;
    s_graph = c;
    memset(c, 0, sizeof *c);
    for (int i = 0; i < g->node_count; i++) {
        if (map[i] < 0) continue;
        c->nodes[map[i]] = g->nodes[i];
        int sm = g->nodes[i].ival[0];
        if (g->nodes[i].type == AGN_STATE_MACHINE && sm >= 0 && sm < AG_MAX_SM) c->sms[map[i]] = g->sms[sm];
    }
    c->node_count = n;
    for (int l = 0; l < g->link_count; l++) {
        AgLink k = g->links[l];
        if (k.from < 0 || k.to < 0 || map[k.from] < 0 || map[k.to] < 0) continue;
        k.from = (int16_t)map[k.from];
        k.to = (int16_t)map[k.to];
        c->links[c->link_count++] = k;
    }
    memcpy(c->params, g->params, sizeof c->params);
    c->param_count = g->param_count;
    return n;
}

bool clipboard_graph_empty(void) { return !s_graph || s_graph->node_count == 0; }

// The pasted graph's index of the copied graph's parameter p (added when it has none of that name).
static int map_param(AnimGraph* g, const GraphClip* c, int p) {
    if (p < 0 || p >= c->param_count) return -1;
    int k = animgraph_find_param(g, c->params[p].name);
    if (k >= 0) return k;
    k = animgraph_add_param(g, c->params[p].name, c->params[p].type);
    if (k >= 0) {
        char name[AG_NAME_LEN];
        memcpy(name, g->params[k].name, sizeof name);
        g->params[k] = c->params[p];
        memcpy(g->params[k].name, name, sizeof name);
    }
    return k;
}

int clipboard_graph_paste(AnimGraph* g, float x, float y) {
    const GraphClip* c = s_graph;
    if (!c || !c->node_count) return 0;
    float cx = 0, cy = 0;
    for (int i = 0; i < c->node_count; i++) {
        cx += c->nodes[i].x;
        cy += c->nodes[i].y;
    }
    cx /= (float)c->node_count;
    cy /= (float)c->node_count;
    for (int i = 0; i < g->node_count; i++) g->nodes[i].selected = false;
    int map[AG_MAX_NODES], added = 0;
    for (int i = 0; i < c->node_count; i++) {
        map[i] = -1;
        AgNode nd = c->nodes[i];
        int ni;
        if (nd.type == AGN_STATE_MACHINE) { // a new machine slot with a copy of the states
            ni = animgraph_add_node(g, AGN_STATE_MACHINE, nd.x, nd.y);
            if (ni < 0) continue;
            int sm = g->nodes[ni].ival[0];
            g->sms[sm] = c->sms[i];
            AgStateMachine* m = &g->sms[sm];
            for (int t = 0; t < m->trans_count; t++)
                for (int k = 0; k < m->trans[t].cond_count; k++) m->trans[t].conds[k].param = map_param(g, c, m->trans[t].conds[k].param);
            nd.ival[0] = sm;
            g->nodes[ni] = nd;
        } else {
            if (g->node_count >= AG_MAX_NODES) continue;
            if (nd.type == AGN_PARAM) nd.ival[0] = map_param(g, c, nd.ival[0]);
            ni = g->node_count++;
            g->nodes[ni] = nd;
        }
        g->nodes[ni].x = nd.x + x - cx;
        g->nodes[ni].y = nd.y + y - cy;
        g->nodes[ni].selected = true;
        g->active = ni;
        map[i] = ni;
        added++;
    }
    for (int l = 0; l < c->link_count; l++) {
        AgLink k = c->links[l];
        if (map[k.from] >= 0 && map[k.to] >= 0) animgraph_link(g, map[k.from], map[k.to], k.to_sock);
    }
    g->revision++;
    return added;
}

// ---------------------------------------------------------------------------
// Material
// ---------------------------------------------------------------------------

static Material s_mat;
static bool s_mat_valid;
static Scene s_mat_groups; // only its node groups: the copies the material's tree uses (it outlives the scene)

bool clipboard_material_copy(const Material* m) {
    if (s_mat_valid) material_free(&s_mat);
    shgroups_free(&s_mat_groups);
    s_mat_valid = material_copy(&s_mat, m);
    if (s_mat_valid && !shgroups_bring(&s_mat_groups, &s_mat.tree, 1)) {
        material_free(&s_mat);
        s_mat_valid = false;
    }
    if (s_mat_valid) material_detach_instance(&s_mat);
    return s_mat_valid;
}

bool clipboard_material_empty(void) { return !s_mat_valid; }

bool clipboard_material_paste(Scene* s, Material* m) {
    if (!s_mat_valid || !m->tree || !s_mat.tree) return false;
    NodeTree* before = malloc(sizeof *before);
    if (!before) return false;
    *before = *m->tree;
    *m->tree = *s_mat.tree;
    bool ok = shgroups_bring(s, &m->tree, 1);
    if (!ok) *m->tree = *before;
    free(before);
    return ok;
}

// ---------------------------------------------------------------------------
// UVs
// ---------------------------------------------------------------------------


static uint32_t uf_find(uint32_t* p, uint32_t x) {
    while (p[x] != x) {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}

// Islands of the UV-selected visible faces: faces joined through shared vertices. island[f]: its island (numbered in
// the mesh order of their first faces), -1 for the other faces. Returns how many islands (-1 without memory).
static int uv_face_islands(const Mesh* m, const bool* vis, int* island) {
    uint32_t nv = m->vert_count;
    uint32_t* parent = malloc(sizeof *parent * (nv ? nv : 1));
    int* root_island = malloc(sizeof *root_island * (nv ? nv : 1));
    if (!parent || !root_island) {
        free(parent);
        free(root_island);
        return -1;
    }
    for (uint32_t v = 0; v < nv; v++) {
        parent[v] = v;
        root_island[v] = -1;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        island[f] = -1;
        if (!vis[f] || !uvedit_face_selected(m, f)) continue;
        island[f] = 0;
        const uint32_t* lp = m->loops + m->face_start[f];
        uint32_t r = uf_find(parent, lp[0]);
        for (uint32_t k = 1; k < m->face_size[f]; k++) {
            uint32_t q = uf_find(parent, lp[k]);
            if (q != r) parent[q] = r;
        }
    }
    int count = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (island[f] < 0) continue;
        uint32_t r = uf_find(parent, m->loops[m->face_start[f]]);
        if (root_island[r] < 0) root_island[r] = count++;
        island[f] = root_island[r];
    }
    free(parent);
    free(root_island);
    return count;
}

// Copied islands, one after the other: their face counts, the faces' sizes and the UVs of their corners.
static uint32_t* s_uv_island_faces; // faces of each island
static uint32_t* s_uv_sizes;        // size of each face
static float (*s_uv)[2];
static int s_uv_islands;
static uint32_t s_uv_faces, s_uv_corners;

bool clipboard_uv_empty(void) { return s_uv_islands == 0; }

uint32_t clipboard_uv_copy(const Mesh* m, const bool* vis) {
    if (!m->uv || !m->lflag || !m->face_count) return 0;
    int* island = malloc(sizeof *island * m->face_count);
    if (!island) return 0;
    int n = uv_face_islands(m, vis, island);
    if (n <= 0) {
        free(island);
        return 0;
    }
    uint32_t faces = 0, corners = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (island[f] >= 0) {
            faces++;
            corners += m->face_size[f];
        }
    uint32_t* counts = calloc((size_t)n, sizeof *counts);
    uint32_t* sizes = malloc(sizeof *sizes * faces);
    float(*uv)[2] = malloc(sizeof *uv * corners);
    if (!counts || !sizes || !uv) {
        free(counts);
        free(sizes);
        free(uv);
        free(island);
        return 0;
    }
    uint32_t fi = 0, ci = 0;
    for (int i = 0; i < n; i++) // island by island, each in mesh order
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (island[f] != i) continue;
            counts[i]++;
            sizes[fi++] = m->face_size[f];
            memcpy(uv + ci, m->uv + m->face_start[f], sizeof *uv * m->face_size[f]);
            ci += m->face_size[f];
        }
    free(island);
    free(s_uv_island_faces);
    free(s_uv_sizes);
    free(s_uv);
    s_uv_island_faces = counts;
    s_uv_sizes = sizes;
    s_uv = uv;
    s_uv_islands = n;
    s_uv_faces = faces;
    s_uv_corners = corners;
    return faces;
}

uint32_t clipboard_uv_paste(Mesh* m, const bool* vis) {
    if (!s_uv_islands || !m->uv || !m->lflag || !m->face_count) return 0;
    int* island = malloc(sizeof *island * m->face_count);
    if (!island) return 0;
    int n = uv_face_islands(m, vis, island);
    uint32_t changed = 0;
    for (int i = 0; i < n; i++) {
        uint32_t count = 0;
        for (uint32_t f = 0; f < m->face_count; f++) count += island[f] == i;
        // The first copied island with the same faces (count and sizes, in mesh order)
        uint32_t f0 = 0, c0 = 0;
        for (int k = 0; k < s_uv_islands; k++) {
            uint32_t fk = s_uv_island_faces[k];
            bool match = fk == count;
            for (uint32_t f = 0, j = 0; match && f < m->face_count; f++)
                if (island[f] == i) match = m->face_size[f] == s_uv_sizes[f0 + j++];
            if (match) {
                uint32_t c = c0, j = 0;
                for (uint32_t f = 0; f < m->face_count; f++) {
                    if (island[f] != i) continue;
                    memcpy(m->uv + m->face_start[f], s_uv + c, sizeof *s_uv * m->face_size[f]);
                    c += m->face_size[f];
                    j++;
                }
                changed += count;
                break;
            }
            for (uint32_t j = 0; j < fk; j++) c0 += s_uv_sizes[f0 + j];
            f0 += fk;
        }
    }
    free(island);
    if (changed) mesh_uv_changed(m);
    return changed;
}

void clipboard_free(void) {
    clipboard_objects_wait();
    if (s_objs_valid) scene_clear(&s_objs);
    s_objs_valid = false;
    free(s_nodes);
    free(s_node_links);
    s_nodes = NULL;
    s_node_links = NULL;
    s_node_count = s_node_link_count = 0;
    free(s_graph);
    s_graph = NULL;
    if (s_mat_valid) material_free(&s_mat);
    s_mat_valid = false;
    shgroups_free(&s_mat_groups);
    free(s_uv_island_faces);
    free(s_uv_sizes);
    free(s_uv);
    s_uv_island_faces = s_uv_sizes = NULL;
    s_uv = NULL;
    s_uv_islands = 0;
    s_uv_faces = s_uv_corners = 0;
}

int clipboard_parse_numbers(const char* text, double* out, int cap) {
    int n = 0;
    const char* p = text;
    while (p && *p && n < cap) {
        bool sign = (*p == '-' || *p == '+' || *p == '.') && (p[1] == '.' || (p[1] >= '0' && p[1] <= '9'));
        if ((*p >= '0' && *p <= '9') || sign) {
            char* end;
            double d = strtod(p, &end);
            if (end > p) {
                out[n++] = d;
                p = end;
                continue;
            }
        }
        p++;
    }
    return n;
}
