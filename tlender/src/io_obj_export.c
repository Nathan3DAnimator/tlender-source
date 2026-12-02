// Wavefront OBJ (.obj + .mtl) export, like Blender's exporter (obj_exporter.cc): "o" per mesh object, vertices in the
// file's axes and scale with the object transforms applied, "vn" (face normals of flat objects, vertex normals of
// smooth ones, rounded to 4 decimals and shared) and "vt" shared per object, faces grouped by material slot, "s 0/1",
// "usemtl"/"mtllib", faces reversed for mirrored transforms. The text of each part is made in parallel blocks.
// Optionally one file per frame (Blender's Export Animation: "name<frame>.obj").
#include "io_obj_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "platform.h"
#include "rig.h"

#define EXP_BLOCKS 64

typedef struct ObjExp {
    const IomObj* e;
    const IoExportOptions* opt;
    // Normals: per item (face of a flat object, vertex of a smooth one) its index in the written list
    vec3* items;      // the item normals in file space
    uint32_t nitems;
    uint32_t* item_idx;
    uint32_t nn;      // written normals
    uint32_t* uv_idx; // per loop, index in the written UVs
    uint32_t nuv;
    uint32_t* order;  // faces in written order (by slot)
    const char* const* slot_names; // material names per slot (NULL: no usemtl)
    uint32_t v_off, vt_off, vn_off;
    IomBuf* parts;    // EXP_BLOCKS each: v, vn, vt, f
    uint64_t* hash;
    int32_t (*rounded)[3];
} ObjExp;

static inline uint32_t blk(uint32_t n, int k) { return (uint32_t)((uint64_t)n * (uint32_t)k / EXP_BLOCKS); }

static void put_v(void* arg, int k) {
    ObjExp* x = arg;
    const Mesh* m = x->e->m;
    IomBuf* b = &x->parts[k];
    for (uint32_t v = blk(m->vert_count, k), e = blk(m->vert_count, k + 1); v < e; v++) {
        char* o = iom_buf_need(b, 128);
        if (!o) return;
        vec3 p = iom_xf_point(&x->e->xf, m->co[v]);
        char* w = o;
        *w++ = 'v';
        *w++ = ' ';
        w = iom_put_fixed(w, p.x, 6);
        *w++ = ' ';
        w = iom_put_fixed(w, p.y, 6);
        *w++ = ' ';
        w = iom_put_fixed(w, p.z, 6);
        *w++ = '\n';
        b->len += (size_t)(w - o);
    }
}

// Rounded normals and their hashes (Blender rounds them to 4 decimals before sharing them).
static void normal_items(void* arg, int k) {
    ObjExp* x = arg;
    for (uint32_t i = blk(x->nitems, k), e = blk(x->nitems, k + 1); i < e; i++) {
        vec3 n = v3_norm(iom_xf_dir(&x->e->nxf, x->items[i]));
        x->items[i] = n;
        int32_t r[3] = { (int32_t)lroundf(n.x * 10000.0f), (int32_t)lroundf(n.y * 10000.0f),
                         (int32_t)lroundf(n.z * 10000.0f) };
        memcpy(x->rounded[i], r, sizeof r);
        x->hash[i] = iom_hash64(((uint64_t)(uint32_t)r[0] << 32 | (uint32_t)r[1]) ^ iom_hash64((uint32_t)r[2] + 7u));
    }
}

static bool rounded_equal(const void* ctx, uint32_t a, uint32_t b) {
    const ObjExp* x = ctx;
    return memcmp(x->rounded[a], x->rounded[b], sizeof x->rounded[a]) == 0;
}

static void put_vn(void* arg, int k) {
    ObjExp* x = arg;
    IomBuf* b = &x->parts[EXP_BLOCKS + k];
    for (uint32_t i = blk(x->nitems, k), e = blk(x->nitems, k + 1); i < e; i++) {
        if (x->item_idx[i] != UINT32_MAX) continue; // a later copy of a written normal
        char* o = iom_buf_need(b, 96);
        if (!o) return;
        char* w = o;
        *w++ = 'v';
        *w++ = 'n';
        for (int c = 0; c < 3; c++) {
            *w++ = ' ';
            float r = (float)x->rounded[i][c] / 10000.0f;
            w = iom_put_fixed(w, r == 0.0f && (&x->items[i].x)[c] < 0.0f ? -0.0f : r, 4);
        }
        *w++ = '\n';
        b->len += (size_t)(w - o);
    }
}

static void uv_hash(void* arg, int k) {
    ObjExp* x = arg;
    const Mesh* m = x->e->m;
    for (uint32_t l = blk(m->loop_count, k), e = blk(m->loop_count, k + 1); l < e; l++) {
        uint32_t a, b;
        float u = m->uv[l][0] + 0.0f, v = m->uv[l][1] + 0.0f;
        memcpy(&a, &u, 4);
        memcpy(&b, &v, 4);
        x->hash[l] = iom_hash64(((uint64_t)a << 32) | b);
    }
}

static bool uv_equal(const void* ctx, uint32_t a, uint32_t b) {
    const Mesh* m = ((const ObjExp*)ctx)->e->m;
    return m->uv[a][0] + 0.0f == m->uv[b][0] + 0.0f && m->uv[a][1] + 0.0f == m->uv[b][1] + 0.0f;
}

static void put_vt(void* arg, int k) {
    ObjExp* x = arg;
    const Mesh* m = x->e->m;
    IomBuf* b = &x->parts[2 * EXP_BLOCKS + k];
    for (uint32_t l = blk(m->loop_count, k), e = blk(m->loop_count, k + 1); l < e; l++) {
        if (x->hash[l] != UINT64_MAX) continue; // marked: not the first of its value
        char* o = iom_buf_need(b, 64);
        if (!o) return;
        char* w = o;
        *w++ = 'v';
        *w++ = 't';
        *w++ = ' ';
        w = iom_put_fixed(w, m->uv[l][0], 6);
        *w++ = ' ';
        w = iom_put_fixed(w, m->uv[l][1], 6);
        *w++ = '\n';
        b->len += (size_t)(w - o);
    }
}

static char* put_corner(char* w, const ObjExp* x, uint32_t loop, uint32_t f) {
    const Mesh* m = x->e->m;
    w = iom_put_uint(w, (uint64_t)x->v_off + m->loops[loop] + 1);
    if (x->uv_idx || x->item_idx) *w++ = '/';
    if (x->uv_idx) w = iom_put_uint(w, (uint64_t)x->vt_off + x->uv_idx[loop] + 1);
    if (x->item_idx) {
        *w++ = '/';
        uint32_t item = iom_normal_item(x->e, loop, f);
        w = iom_put_uint(w, (uint64_t)x->vn_off + x->item_idx[item] + 1);
    }
    return w;
}

static void put_f(void* arg, int k) {
    ObjExp* x = arg;
    const Mesh* m = x->e->m;
    IomBuf* b = &x->parts[3 * EXP_BLOCKS + k];
    uint32_t loops[512];
    for (uint32_t i = blk(m->face_count, k), e = blk(m->face_count, k + 1); i < e; i++) {
        uint32_t f = x->order[i];
        if (x->slot_names) { // "usemtl" where the slot changes
            uint32_t slot = m->face_mat[f];
            if (i == 0 || m->face_mat[x->order[i - 1]] != slot) {
                const char* name = x->slot_names[slot];
                if (name) iom_buf_printf(b, "usemtl %s\n", name);
            }
        }
        uint32_t n = m->face_size[f];
        const uint32_t* ls = loops;
        uint32_t* heap = NULL;
        if (n > 512) {
            heap = malloc(sizeof *heap * n);
            if (!heap) {
                b->fail = true;
                return;
            }
            ls = heap;
        }
        iom_face_loops(m, f, x->e->mirrored, heap ? heap : loops);
        if (x->opt->triangulate && n > 3) {
            for (uint32_t t = 1; t + 1 < n; t++) {
                char* o = iom_buf_need(b, 3 * 40 + 8);
                if (!o) break;
                char* w = o;
                *w++ = 'f';
                uint32_t tri[3] = { ls[0], ls[t], ls[t + 1] };
                for (int c = 0; c < 3; c++) {
                    *w++ = ' ';
                    w = put_corner(w, x, tri[c], f);
                }
                *w++ = '\n';
                b->len += (size_t)(w - o);
            }
        } else {
            char* o = iom_buf_need(b, (size_t)n * 40 + 8);
            if (o) {
                char* w = o;
                *w++ = 'f';
                for (uint32_t c = 0; c < n; c++) {
                    *w++ = ' ';
                    w = put_corner(w, x, ls[c], f);
                }
                *w++ = '\n';
                b->len += (size_t)(w - o);
            }
        }
        free(heap);
    }
}

typedef struct ObjExportStats {
    MtlStats ms;
    uint32_t vertices, faces; // of the last file
    int objects, materials;
} ObjExportStats;

// The text of one object into parts (EXP_BLOCKS x 4 buffers, appended to the list).
static bool write_object(const IomObj* e, const IoExportOptions* opt, const Scene* s, IomBuf* head, IomBuf* parts,
                         uint32_t* v_off, uint32_t* vt_off, uint32_t* vn_off, const char* const* slot_names) {
    const Mesh* m = e->m;
    const Object* o = &s->objects[e->object];
    ObjExp x;
    memset(&x, 0, sizeof x);
    x.e = e;
    x.opt = opt;
    x.parts = parts;
    x.v_off = *v_off;
    x.vt_off = *vt_off;
    x.vn_off = *vn_off;
    x.slot_names = slot_names;
    iom_buf_printf(head, "o %s\n", o->name);
    tl_parallel_for(EXP_BLOCKS, put_v, &x);
    bool ok = true;
    // Normals
    if (opt->normals && m->face_count) {
        x.items = iom_normal_items(e, &x.nitems);
        x.item_idx = malloc(sizeof *x.item_idx * (x.nitems ? x.nitems : 1));
        x.hash = malloc(sizeof *x.hash * (x.nitems ? x.nitems : 1));
        x.rounded = malloc(sizeof *x.rounded * (x.nitems ? x.nitems : 1));
        ok = x.items && x.item_idx && x.hash && x.rounded;
        if (ok) {
            tl_parallel_for(EXP_BLOCKS, normal_items, &x);
            ok = iom_dedupe(x.nitems, x.hash, rounded_equal, &x, x.item_idx);
        }
        if (ok) { // first of each value: UINT32_MAX (written), then the written indices
            uint32_t k = 0;
            for (uint32_t i = 0; i < x.nitems; i++) {
                if (x.item_idx[i] == i) x.item_idx[i] = UINT32_MAX;
            }
            tl_parallel_for(EXP_BLOCKS, put_vn, &x);
            for (uint32_t i = 0; i < x.nitems; i++)
                x.item_idx[i] = x.item_idx[i] == UINT32_MAX ? k++ : x.item_idx[x.item_idx[i]];
            x.nn = k;
        }
        free(x.hash);
        free(x.rounded);
        free(x.items);
        x.hash = NULL;
    }
    // UVs (only when the mesh has some)
    if (ok && opt->uvs && iom_mesh_has_uvs(m)) {
        x.uv_idx = malloc(sizeof *x.uv_idx * (m->loop_count ? m->loop_count : 1));
        x.hash = malloc(sizeof *x.hash * (m->loop_count ? m->loop_count : 1));
        ok = x.uv_idx && x.hash;
        if (ok) {
            tl_parallel_for(EXP_BLOCKS, uv_hash, &x);
            ok = iom_dedupe(m->loop_count, x.hash, uv_equal, &x, x.uv_idx);
        }
        if (ok) {
            for (uint32_t l = 0; l < m->loop_count; l++) x.hash[l] = x.uv_idx[l] == l ? UINT64_MAX : 0;
            tl_parallel_for(EXP_BLOCKS, put_vt, &x);
            uint32_t k = 0;
            for (uint32_t l = 0; l < m->loop_count; l++) x.uv_idx[l] = x.uv_idx[l] == l ? k++ : x.uv_idx[x.uv_idx[l]];
            x.nuv = k;
        }
        free(x.hash);
        x.hash = NULL;
    }
    // Faces by material slot (stable), then the text
    if (ok && m->face_count) {
        x.order = malloc(sizeof *x.order * m->face_count);
        ok = x.order != NULL;
        if (ok) {
            uint32_t count[TL_MAX_SLOTS + 1] = { 0 };
            for (uint32_t f = 0; f < m->face_count; f++) count[m->face_mat[f] < TL_MAX_SLOTS ? m->face_mat[f] + 1 : TL_MAX_SLOTS]++;
            for (int k = 1; k <= TL_MAX_SLOTS; k++) count[k] += count[k - 1];
            for (uint32_t f = 0; f < m->face_count; f++) x.order[count[m->face_mat[f] < TL_MAX_SLOTS ? m->face_mat[f] : TL_MAX_SLOTS - 1]++] = f;
            IomBuf* sb = &parts[3 * EXP_BLOCKS - 1]; // "s" goes after the last vt block
            iom_buf_puts(sb, mesh_smooth_face_count(m) * 2 > m->face_count ? "s 1\n" : "s 0\n");
            tl_parallel_for(EXP_BLOCKS, put_f, &x);
        }
    }
    free(x.order);
    free(x.item_idx);
    free(x.uv_idx);
    *v_off += m->vert_count;
    *vt_off += x.nuv;
    *vn_off += x.nn;
    for (int k = 0; k < 4 * EXP_BLOCKS; k++) ok &= !parts[k].fail;
    return ok;
}

static int cmp_names(const void* a, const void* b) {
    return strcmp((*(const Material* const*)a)->name, (*(const Material* const*)b)->name);
}

// One .obj (+ .mtl) of the scene as it is now.
static bool export_one(Scene* s, const char* path, const IoExportOptions* opt, ObjExportStats* st, char* err,
                       size_t err_cap) {
    st->vertices = st->faces = 0;
    IomObj* list = NULL;
    int n = iom_export_objects(s, opt, &list);
    if (n < 0) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    bool pbr = opt->variant == 1;
    char mtl_path[1100], mtl_name[512];
    snprintf(mtl_path, sizeof mtl_path - 4, "%s", path); // room for ".mtl"
    char* dot = strrchr(mtl_path, '.');
    char* sep = strrchr(mtl_path, '/');
    char* sep2 = strrchr(mtl_path, '\\');
    if (sep2 > sep) sep = sep2;
    if (dot && (!sep || dot > sep)) *dot = '\0';
    strcat(mtl_path, ".mtl");
    const char* base = sep ? mtl_path + (sep - mtl_path) + 1 : mtl_path;
    snprintf(mtl_name, sizeof mtl_name, "%s", base);
    // Materials of the written objects' slots (Blender writes them sorted by name)
    const Material** mats = calloc((size_t)s->material_count + 1, sizeof *mats);
    int nmats = 0;
    bool ok = mats != NULL;
    if (ok && opt->materials) {
        bool* used = calloc((size_t)s->material_count + 1, 1);
        ok = used != NULL;
        for (int i = 0; ok && i < n; i++) {
            const Object* o = &s->objects[list[i].object];
            for (int k = 0; k < o->slot_count && k < TL_MAX_SLOTS; k++) {
                int mi = o->mat_slots[k];
                if (mi >= 0 && mi < s->material_count && !used[mi]) {
                    used[mi] = true;
                    mats[nmats++] = &s->materials[mi];
                }
            }
        }
        free(used);
        qsort(mats, (size_t)nmats, sizeof *mats, cmp_names);
    }
    IomBuf head = { 0 };
    iom_buf_puts(&head, "# Tlender\n");
    if (nmats) iom_buf_printf(&head, "mtllib %s\n", mtl_name);
    // Each object: a head buffer (o) + 4 x EXP_BLOCKS parts
    int per = 1 + 4 * EXP_BLOCKS;
    IomBuf* bufs = calloc((size_t)(n ? n : 1) * (size_t)per, sizeof *bufs);
    IomBuf** order = malloc(sizeof *order * ((size_t)n * (size_t)per + 1));
    ok = ok && bufs && order;
    uint32_t v_off = 0, vt_off = 0, vn_off = 0;
    int count = 0;
    if (ok) order[count++] = &head;
    for (int i = 0; ok && i < n; i++) {
        const Object* o = &s->objects[list[i].object];
        const char* names[TL_MAX_SLOTS];
        bool any = false;
        for (int k = 0; k < TL_MAX_SLOTS; k++) {
            int mi = k < o->slot_count ? o->mat_slots[k] : -1;
            names[k] = opt->materials && mi >= 0 && mi < s->material_count ? s->materials[mi].name : NULL;
            any |= names[k] != NULL;
        }
        // Faces of slots past the last one use the last (object_material)
        for (int k = o->slot_count > 0 ? o->slot_count : 0; k < TL_MAX_SLOTS; k++)
            names[k] = o->slot_count > 0 ? names[o->slot_count - 1] : NULL;
        IomBuf* ob = &bufs[(size_t)i * (size_t)per];
        ok = write_object(&list[i], opt, s, ob, ob + 1, &v_off, &vt_off, &vn_off, any ? names : NULL);
        for (int k = 0; k < per; k++) order[count++] = &ob[k];
        st->vertices += list[i].m->vert_count;
        st->faces += list[i].m->face_count;
    }
    if (ok) ok = iom_write_file(path, (IomBuf* const*)order, count, err, err_cap);
    else if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    if (ok && nmats) {
        IomBuf mb = { 0 };
        iom_buf_puts(&mb, "# Tlender MTL File\n");
        for (int i = 0; i < nmats; i++) mtl_write_material(&mb, mats[i], pbr, mtl_path, opt->path_mode, &st->ms);
        IomBuf* one = &mb;
        ok = iom_write_file(mtl_path, &one, 1, err, err_cap);
        iom_buf_free(&mb);
    }
    st->objects = n;
    st->materials = nmats;
    for (int i = 0; bufs && i < n * per; i++) iom_buf_free(&bufs[i]);
    iom_buf_free(&head);
    free(bufs);
    free(order);
    free(mats);
    free(list);
    return ok;
}

bool obj_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    ObjExportStats st;
    memset(&st, 0, sizeof st);
    bool ok = true;
    if (!opt->animation) {
        ok = export_one(s, path, opt, &st, err, err_cap);
    } else {
        // One file per frame: "<name><frame>.obj", the scene evaluated at each one and restored afterwards
        int a, b, step;
        io_export_frames(s, opt, &a, &b, &step);
        int no = s->object_count;
        Object* saved = malloc(sizeof *saved * (size_t)(no ? no : 1));
        Bone** bones = calloc((size_t)s->armature_cap + 1, sizeof *bones);
        float* props = malloc(sizeof *props * (size_t)(s->rig.prop_count + 1));
        ok = saved && bones && props;
        for (int i = 0; ok && i < s->armature_cap; i++) {
            const Armature* arm = &s->armatures[i];
            if (!arm->used || !arm->bone_count) continue;
            bones[i] = malloc(sizeof(Bone) * (size_t)arm->bone_count);
            if (!bones[i]) ok = false;
            else memcpy(bones[i], arm->bones, sizeof(Bone) * (size_t)arm->bone_count);
        }
        if (ok) {
            memcpy(saved, s->objects, sizeof *saved * (size_t)no);
            for (int p = 0; p < s->rig.prop_count; p++) props[p] = s->rig.props[p].value;
            char stem[1100];
            snprintf(stem, sizeof stem, "%s", path);
            char* dot = strrchr(stem, '.');
            char* sep = strrchr(stem, '/');
            char* sep2 = strrchr(stem, '\\');
            if (sep2 > sep) sep = sep2;
            if (dot && (!sep || dot > sep)) *dot = '\0';
            for (int f = a; ok && f <= b; f += step) {
                anim_evaluate_scene(s, (float)f);
                scene_update_world(s);
                scene_evaluate(s, -1);
                char fp[1200];
                snprintf(fp, sizeof fp, "%s%d.obj", stem, f);
                ok = export_one(s, fp, opt, &st, err, err_cap);
                rep->frames++;
            }
            for (int i = 0; i < no; i++) {
                s->objects[i].loc = saved[i].loc;
                s->objects[i].rot = saved[i].rot;
                s->objects[i].scale = saved[i].scale;
            }
            for (int i = 0; i < s->armature_cap; i++) {
                if (!bones[i]) continue;
                Armature* arm = &s->armatures[i];
                for (int k = 0; k < arm->bone_count; k++) {
                    Bone* bn = &arm->bones[k];
                    bn->loc = bones[i][k].loc;
                    memcpy(bn->quat, bones[i][k].quat, sizeof bn->quat);
                    bn->scale = bones[i][k].scale;
                    bn->bbone_pose = bones[i][k].bbone_pose;
                    memcpy(bn->cons, bones[i][k].cons, sizeof bn->cons);
                }
            }
            for (int p = 0; p < s->rig.prop_count; p++) s->rig.props[p].value = props[p];
            rig_invalidate(s);
            scene_update_world(s);
            scene_evaluate(s, -1);
        } else if (err && err_cap) {
            snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        }
        for (int i = 0; bones && i < s->armature_cap; i++) free(bones[i]);
        free(bones);
        free(saved);
        free(props);
    }
    rep->objects = rep->meshes = st.objects;
    rep->materials = st.materials;
    rep->vertices = (int)st.vertices;
    rep->faces = (int)st.faces;
    if (st.ms.approximated)
        io_report_warn(rep, TR("%d materiais aproximados: o MTL só guarda o Principled BSDF e texturas simples"), st.ms.approximated);
    if (st.ms.copy_failed) io_report_warn(rep, TR("%d imagens não puderam ser copiadas"), st.ms.copy_failed);
    rep->seconds = tl_time_seconds() - t0;
    return ok;
}
