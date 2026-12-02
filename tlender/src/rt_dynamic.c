// Real-time engine: the scene on the GPU, kept up to date without converting it again (rt_gpu.h). Every mesh object has
// a bottom level of its own and an instance in the top level: a move is its instance's transform (and its triangles
// moved for the shading and the raster, on the GPU); a deformation (armature, shape keys: the GPU skinning, skin.h, run
// by the engine; any other: the corners from the CPU) makes its triangles again from the mesh corners and refits its
// level; lights are records written again; hidden or deleted objects switch their instance and clusters off; new mesh
// objects get triangles, clusters, a level and an instance in the room the conversion left. The rest of the scene (hair,
// particles, volumes, grass) is one static level. Lumen and MegaLights in UE 5 rely on the same thing: a scene whose
// instances move every frame while its geometry stays.
#include "rt_gpu.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "crashlog.h"
#include "i18n.h"
#include "modifier_eval.h"
#include "platform.h"
#include "rain.h"
#include "shapekey.h"
#include "svm_compile.h"

#include "kernel/kernel_rain_types.h"
#include "kernel/kernel_types.h"

#define RANGE_WORDS 8       // per range in the range buffer: start thread, first, count, mode, object, dyn base, 0, 0
#define RANGE_HEADER 16     // words before the ranges
#define LGRID_DIM 16        // light grid: cells per axis
#define LGRID_K 24          // lights per cell (the strongest there)
#define MEGALIGHTS_MIN 9    // lamps from which the direct light goes through ReSTIR (Auto)

typedef struct ObjCpu {     // what a sync leaves for the frame, per object (parallel to RtObj / RtObjGpu)
    float (*mats)[12];      // skinning matrices
    uint32_t nmats, mats_cap;
    float* shape_w;         // shape key slot weights, NULL: none
    int shape_cap;
} ObjCpu;
static ObjCpu* g_objcpu;    // indexed by a view's object slot; one view syncs at a time (main thread)
static int g_objcpu_cap;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static mat4 mat_of_rows(const float* r) {
    mat4 m = mat4_identity();
    for (int i = 0; i < 3; i++)
        for (int c = 0; c < 4; c++) m.m[c * 4 + i] = r[i * 4 + c];
    return m;
}
static void rows_of_mat(mat4 m, float* r) {
    for (int i = 0; i < 3; i++)
        for (int c = 0; c < 4; c++) r[i * 4 + c] = m.m[c * 4 + i];
}
static void normal_rows(mat4 m, float* out9) { // inverse transpose, 3x3 rows
    mat4 inv;
    if (!mat4_inverse(m, &inv)) inv = mat4_identity();
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) out9[r * 3 + c] = inv.m[r * 4 + c];
}

static VkDeviceSize align_up(VkDeviceSize x, VkDeviceSize a) { return a > 1 ? (x + a - 1) / a * a : x; }

void rt_defer_buf(RtView* v, RtBuf* b) {
    if (!b->buf) return;
    if (v->ndead == 64) { // full: wait for the queue and free everything (rare)
        vkQueueWaitIdle(v->d->queue);
        v->frame += 4;
        rt_collect_dead(v);
    }
    v->dead_buf[v->ndead] = *b;
    v->dead_as[v->ndead] = VK_NULL_HANDLE;
    v->dead_frame[v->ndead] = v->frame;
    v->ndead++;
    memset(b, 0, sizeof *b);
}

static void defer_level(RtView* v, RtLevel* l) {
    if (v->ndead == 64) {
        vkQueueWaitIdle(v->d->queue);
        v->frame += 4;
        rt_collect_dead(v);
    }
    v->dead_buf[v->ndead] = l->own;
    v->dead_as[v->ndead] = l->as;
    v->dead_frame[v->ndead] = v->frame;
    v->ndead++;
    memset(&l->own, 0, sizeof l->own);
    l->as = VK_NULL_HANDLE;
}

void rt_collect_dead(RtView* v) {
    int k = 0;
    for (int i = 0; i < v->ndead; i++) {
        if (v->dead_frame[i] + 2 <= v->frame) {
            if (v->dead_as[i]) v->d->destroy_as(v->d->device, v->dead_as[i], NULL);
            rt_buf_destroy(v->d, &v->dead_buf[i]);
            continue;
        }
        v->dead_buf[k] = v->dead_buf[i];
        v->dead_as[k] = v->dead_as[i];
        v->dead_frame[k] = v->dead_frame[i];
        k++;
    }
    v->ndead = k;
}

static bool ring_reserve(RtView* v, int slot, VkDeviceSize size) {
    RtBuf* r = &v->ring[slot];
    v->ring_used = 0;
    if (r->buf && r->size >= size) return true;
    VkDeviceSize n = r->size ? r->size : (VkDeviceSize)1 << 20;
    while (n < size) n *= 2;
    rt_buf_destroy(v->d, r); // the frame that used this slot is done (its fence was waited)
    if (!rt_buf_create(v->d, r, n, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        return false;
    return vkMapMemory(v->d->device, r->mem, 0, VK_WHOLE_SIZE, 0, &r->map) == VK_SUCCESS;
}

void* rt_ring_alloc(RtView* v, int slot, VkDeviceSize size, VkDeviceSize* offset) {
    RtBuf* r = &v->ring[slot];
    VkDeviceSize at = align_up(v->ring_used, 16);
    if (!r->map || at + size > r->size) return NULL;
    v->ring_used = at + size;
    *offset = at;
    return (uint8_t*)r->map + at;
}

// Copies `size` bytes into dst at `dst_off` through the ring.
static void ring_copy(VkCommandBuffer cmd, RtView* v, int slot, VkBuffer dst, VkDeviceSize dst_off, const void* data,
                      VkDeviceSize size) {
    if (!size) return;
    VkDeviceSize at;
    void* p = rt_ring_alloc(v, slot, size, &at);
    if (!p) return;
    memcpy(p, data, size);
    VkBufferCopy region = { at, dst_off, size };
    vkCmdCopyBuffer(cmd, v->ring[slot].buf, dst, 1, &region);
}

static ObjCpu* objcpu(int k) {
    if (k >= g_objcpu_cap) {
        int n = g_objcpu_cap ? g_objcpu_cap : 64;
        while (n <= k) n *= 2;
        ObjCpu* g = realloc(g_objcpu, sizeof *g * (size_t)n);
        if (!g) return NULL;
        memset(g + g_objcpu_cap, 0, sizeof *g * (size_t)(n - g_objcpu_cap));
        g_objcpu = g;
        g_objcpu_cap = n;
    }
    return &g_objcpu[k];
}

// ---------------------------------------------------------------------------
// Bottom and top levels
// ---------------------------------------------------------------------------

#define AS_FLAGS (VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR)

static VkAccelerationStructureGeometryKHR tri_geometry(VkDeviceAddress verts, uint32_t count) {
    VkAccelerationStructureGeometryKHR g = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    g.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    g.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    g.geometry.triangles.vertexData.deviceAddress = verts;
    g.geometry.triangles.vertexStride = sizeof(float) * 3;
    g.geometry.triangles.maxVertex = count * 3 - 1;
    g.geometry.triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
    return g;
}

// The geometries of a level (the static level: one per run).
static uint32_t level_geometries(RtView* v, const RtLevel* l, VkAccelerationStructureGeometryKHR* geo,
                                 VkAccelerationStructureBuildRangeInfoKHR* ranges, uint32_t cap) {
    if (l->obj < 0) {
        uint32_t n = 0;
        for (int r = 0; r < v->c.nsruns && n < cap; r++, n++) {
            uint32_t first = v->c.sruns[r * 2], count = v->c.sruns[r * 2 + 1];
            geo[n] = tri_geometry(v->verts.addr + (VkDeviceAddress)first * 36, count);
            memset(&ranges[n], 0, sizeof ranges[n]);
            ranges[n].primitiveCount = count;
        }
        return n;
    }
    const RtObj* ob = &v->c.obj[l->obj];
    geo[0] = tri_geometry((l->from_verts ? v->verts.addr : v->verts0.addr) + (VkDeviceAddress)ob->first * 36, ob->count);
    memset(&ranges[0], 0, sizeof ranges[0]);
    ranges[0].primitiveCount = ob->count;
    return 1;
}

static void level_sizes(RtView* v, RtLevel* l) {
    int ng = l->obj < 0 ? v->c.nsruns : 1;
    VkAccelerationStructureGeometryKHR* geo = malloc(sizeof *geo * (size_t)ng);
    VkAccelerationStructureBuildRangeInfoKHR* rg = malloc(sizeof *rg * (size_t)ng);
    uint32_t* counts = malloc(sizeof(uint32_t) * (size_t)ng);
    if (!geo || !rg || !counts) {
        free(geo), free(rg), free(counts);
        return;
    }
    uint32_t n = level_geometries(v, l, geo, rg, (uint32_t)ng);
    for (uint32_t k = 0; k < n; k++) counts[k] = rg[k].primitiveCount;
    VkAccelerationStructureBuildGeometryInfoKHR bi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bi.flags = AS_FLAGS;
    bi.geometryCount = n;
    bi.pGeometries = geo;
    VkAccelerationStructureBuildSizesInfoKHR sz = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    v->d->as_sizes(v->d->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, counts, &sz);
    l->size = sz.accelerationStructureSize;
    l->build_scratch = sz.buildScratchSize;
    l->update_scratch = sz.updateScratchSize;
    free(geo), free(rg), free(counts);
}

static bool level_create(RtView* v, RtLevel* l, VkBuffer buf, VkDeviceSize offset) {
    VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
    ci.buffer = buf;
    ci.offset = offset;
    ci.size = l->size;
    ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    return v->d->create_as(v->d->device, &ci, NULL, &l->as) == VK_SUCCESS;
}

static VkDeviceAddress as_address(RtView* v, VkAccelerationStructureKHR as) {
    VkAccelerationStructureDeviceAddressInfoKHR adr = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };
    adr.accelerationStructure = as;
    return v->d->as_address(v->d->device, &adr);
}

static void as_barrier(VkCommandBuffer cmd) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &mb, 0, NULL, 0, NULL);
}

// Records the builds and refits marked on the levels, in batches that fit the scratch buffer (each its own part of it).
static void record_levels(VkCommandBuffer cmd, RtView* v) {
    VkDeviceSize align = v->d->as_props.minAccelerationStructureScratchOffsetAlignment;
    if (align < 1) align = 1;
    enum { BATCH = 256 };
    VkAccelerationStructureBuildGeometryInfoKHR bi[BATCH];
    const VkAccelerationStructureBuildRangeInfoKHR* pr[BATCH];
    VkAccelerationStructureGeometryKHR* geo[BATCH];
    VkAccelerationStructureBuildRangeInfoKHR* rg[BATCH];
    int nb = 0;
    VkDeviceSize used = 0;
    for (int i = 0; i <= v->nlv; i++) {
        RtLevel* l = i < v->nlv ? &v->lv[i] : NULL;
        bool want = l && l->as && (l->build || l->refit);
        VkDeviceSize need = want ? align_up(l->build ? l->build_scratch : l->update_scratch, align) : 0;
        if (nb > 0 && (!l || nb == BATCH || used + need > v->scratch_size)) { // flush
            v->d->cmd_build_as(cmd, (uint32_t)nb, bi, pr);
            as_barrier(cmd);
            for (int k = 0; k < nb; k++) free(geo[k]), free(rg[k]);
            nb = 0;
            used = 0;
        }
        if (!want) continue;
        if (need > v->scratch_size) { // bigger than the scratch buffer (it was made for the conversion): skip
            l->build = l->refit = false;
            continue;
        }
        int ng = l->obj < 0 ? v->c.nsruns : 1;
        geo[nb] = malloc(sizeof(VkAccelerationStructureGeometryKHR) * (size_t)ng);
        rg[nb] = malloc(sizeof(VkAccelerationStructureBuildRangeInfoKHR) * (size_t)ng);
        if (!geo[nb] || !rg[nb]) {
            free(geo[nb]), free(rg[nb]);
            continue;
        }
        uint32_t n = level_geometries(v, l, geo[nb], rg[nb], (uint32_t)ng);
        VkAccelerationStructureBuildGeometryInfoKHR* b = &bi[nb];
        memset(b, 0, sizeof *b);
        b->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        b->type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        b->flags = AS_FLAGS;
        b->mode = l->build ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
        b->srcAccelerationStructure = l->build ? VK_NULL_HANDLE : l->as;
        b->dstAccelerationStructure = l->as;
        b->geometryCount = n;
        b->pGeometries = geo[nb];
        b->scratchData.deviceAddress = v->scratch_addr + used;
        pr[nb] = rg[nb];
        used += need;
        if (l->build) l->refits = 0;
        else l->refits++;
        l->build = l->refit = false;
        nb++;
    }
}

static void record_tlas(VkCommandBuffer cmd, RtView* v) {
    VkAccelerationStructureGeometryKHR tgeo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    tgeo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tgeo.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    tgeo.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    tgeo.geometry.instances.data.deviceAddress = v->instances.addr;
    VkAccelerationStructureBuildGeometryInfoKHR tbi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    tbi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    tbi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    tbi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    tbi.dstAccelerationStructure = v->tlas;
    tbi.geometryCount = 1;
    tbi.pGeometries = &tgeo;
    tbi.scratchData.deviceAddress = v->scratch_addr;
    VkAccelerationStructureBuildRangeInfoKHR trange = { 0 };
    trange.primitiveCount = v->ninst;
    const VkAccelerationStructureBuildRangeInfoKHR* ptr = &trange;
    v->d->cmd_build_as(cmd, 1, &tbi, &ptr);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1,
                         &mb, 0, NULL, 0, NULL);
}

// An object's instance: its level, mask (0: hidden), transform (the move since its triangles were made; identity for a
// level made from the current triangles), the first of its geometries' first triangles.
static void write_instance(RtView* v, int k) {
    RtObjGpu* g = &v->og[k];
    const RtObj* ob = &v->c.obj[k];
    if (g->inst < 0 || g->level < 0) return;
    VkAccelerationStructureInstanceKHR* in = &v->inst[g->inst];
    RtLevel* l = &v->lv[g->level];
    memset(&in->transform, 0, sizeof in->transform);
    if (l->from_verts) {
        in->transform.matrix[0][0] = in->transform.matrix[1][1] = in->transform.matrix[2][2] = 1.0f;
    } else {
        mat4 build = mat_of_rows(ob->build), now = mat_of_rows(ob->cur), ib;
        if (!mat4_inverse(build, &ib)) ib = mat4_identity();
        float rows[12];
        rows_of_mat(mat4_mul(now, ib), rows);
        memcpy(in->transform.matrix, rows, sizeof rows);
    }
    in->mask = ob->hidden ? 0x00 : 0x01;
    in->accelerationStructureReference = as_address(v, l->as);
}

// ---------------------------------------------------------------------------
// Upload of a converted scene
// ---------------------------------------------------------------------------

// Triangle-table entries of an object: its triangles, then its coarse ones (rt_lod.c), deformed from the same corners.
static uint32_t dyn_count(const RtObj* ob) { return ob->count + (ob->lod_src ? ob->lod_count : 0); }
static void dyn_entry(const RtObj* ob, const RtObjGpu* g, uint32_t j, uint32_t* e) {
    if (j < ob->count) {
        e[0] = ob->first + j;
        for (int q = 0; q < 3; q++) e[1 + q] = g->corner_base + ob->corners[j * 3 + q];
        return;
    }
    uint32_t l = j - ob->count;
    e[0] = ob->lod_first + l;
    for (int q = 0; q < 3; q++) e[1 + q] = g->corner_base + ob->corners[ob->lod_src[l * 3 + q]];
}

void rt_scene_free_gpu(RtView* v) {
    GpuDevice* d = v->d;
    if (v->tlas) d->destroy_as(d->device, v->tlas, NULL);
    if (v->sblas) d->destroy_as(d->device, v->sblas, NULL);
    v->tlas = v->sblas = VK_NULL_HANDLE;
    for (int i = 0; i < v->nlv; i++) {
        if (v->lv[i].as) d->destroy_as(d->device, v->lv[i].as, NULL);
        rt_buf_destroy(d, &v->lv[i].own);
    }
    RtBuf* b[] = { &v->kf,       &v->verts,     &v->attr,  &v->tex,      &v->clusters, &v->lod, &v->cull,    &v->rtmat,
                   &v->aabbs,    &v->verts0,    &v->attr0, &v->vprev,    &v->xform,    &v->corners, &v->dyn,
                   &v->ranges,   &v->geofirst,  &v->instances, &v->blas_all, &v->sblas_buf, &v->tlas_buf, &v->scratch,
                   &v->lgrid };
    for (size_t i = 0; i < sizeof b / sizeof b[0]; i++) rt_buf_destroy(d, b[i]);
    for (int k = 0; v->og && k < v->c.obj_cap; k++)
        if (v->og[k].skin) skin_gpu_free(&v->skin, v->og[k].skin);
    rt_cpu_scene_free(&v->c);
    free(v->og);
    free(v->lv);
    free(v->inst);
    free(v->geofirst_cpu);
    free(v->xf);
    free(v->hidden_cpu);
    free(v->stage);
    free(v->stage_at);
    free(v->lgrid_cpu);
    v->og = NULL;
    v->lv = NULL;
    v->inst = NULL;
    v->geofirst_cpu = NULL;
    v->xf = NULL;
    v->hidden_cpu = NULL;
    v->stage = NULL;
    v->stage_at = NULL;
    v->lgrid_cpu = NULL;
    v->nlv = v->lv_cap = 0;
    v->ninst = v->inst_cap = v->ngeo = v->geo_cap = 0;
    v->static_level = -1;
    v->stage_used = v->stage_cap = 0;
    v->has_scene = false;
    v->sets_written = false;
    rt_vt_free(v);
}

// The move table entry of object k: its move since its triangles were made (rows, normal rows), flags, its matrix now.
static void write_xf(RtView* v, int k) {
    const RtObj* ob = &v->c.obj[k];
    float* t = v->xf + (size_t)k * RT_XF;
    mat4 build = mat_of_rows(ob->build), now = mat_of_rows(ob->cur), ib;
    if (!mat4_inverse(build, &ib)) ib = mat4_identity();
    mat4 dl = mat4_mul(now, ib);
    rows_of_mat(dl, t);
    normal_rows(dl, t + 12);
    t[21] = 0.0f;
    t[22] = ob->hidden ? 1.0f : 0.0f;
    t[23] = 0.0f;
    rows_of_mat(now, t + 24);
    normal_rows(now, t + 36);
}

// The kernel's object record of a moved object: its texture space follows it (generated coordinates as converted),
// its transform and inverse.
static void write_object_record(RtView* v, int k) {
    const RtObj* ob = &v->c.obj[k];
    float* rec = v->c.kf + v->c.obj_off + (size_t)k * KOBJ_SIZE;
    mat4 now = mat_of_rows(ob->cur), inow, build = mat_of_rows(ob->build);
    if (!mat4_inverse(now, &inow)) inow = mat4_identity();
    rows_of_mat(mat4_mul(mat4_mul(mat_of_rows(ob->gen0), build), inow), rec + KOBJ_GENERATED);
    memcpy(rec + KOBJ_TFM, ob->cur, sizeof(float) * 12);
    rows_of_mat(inow, rec + KOBJ_ITFM);
}

// The light grid of MegaLights (rt_shade.comp): LGRID_DIM^3 cells over the scene, each with the LGRID_K lamps that
// light its center the most (power over squared distance, a cell's size apart at least); the shader samples a cell's
// list with the global power CDF (one-sample MIS between them).
static void build_light_grid(RtView* v) {
    RtCpuScene* c = &v->c;
    int n = LGRID_DIM, ncell = n * n * n;
    if (!v->lgrid_cpu) v->lgrid_cpu = calloc((size_t)ncell * (1 + LGRID_K), sizeof(float));
    if (!v->lgrid_cpu) return;
    // bounds: the scene's triangles (the conversion's radius around the centroid of the lamps and the scene)
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (uint32_t t = 0; t < c->ntris; t += 1 + c->ntris / 4096) {
        const float* p = c->verts + (size_t)t * 9;
        lo = v3(fminf(lo.x, p[0]), fminf(lo.y, p[1]), fminf(lo.z, p[2]));
        hi = v3(fmaxf(hi.x, p[0]), fmaxf(hi.y, p[1]), fmaxf(hi.z, p[2]));
    }
    int active = 0;
    for (int k = 0; k < c->lamp_cap; k++) {
        const float* l = c->kf + c->light_off + (size_t)k * KL_SIZE;
        if (c->lw[k] <= 0.0f) continue;
        active++;
        int type;
        memcpy(&type, &l[KL_TYPE], sizeof type);
        if (type == KLIGHT_SUN) continue;
        lo = v3(fminf(lo.x, l[KL_POS]), fminf(lo.y, l[KL_POS + 1]), fminf(lo.z, l[KL_POS + 2]));
        hi = v3(fmaxf(hi.x, l[KL_POS]), fmaxf(hi.y, l[KL_POS + 1]), fmaxf(hi.z, l[KL_POS + 2]));
    }
    v->active_lamps = active;
    if (lo.x > hi.x) lo = hi = v3(0, 0, 0);
    vec3 ext = v3_sub(hi, lo);
    float size = fmaxf(fmaxf(ext.x, ext.y), fmaxf(ext.z, 1e-3f)) * 1.02f;
    float cell = size / (float)n;
    v->lgrid_org[0] = lo.x - 0.01f * size, v->lgrid_org[1] = lo.y - 0.01f * size, v->lgrid_org[2] = lo.z - 0.01f * size;
    v->lgrid_cell = cell;
    v->lgrid_dim = n;
    uint32_t* g = (uint32_t*)v->lgrid_cpu;
    for (int ci = 0; ci < ncell; ci++) {
        int cx = ci % n, cy = (ci / n) % n, cz = ci / (n * n);
        vec3 ctr = v3(v->lgrid_org[0] + ((float)cx + 0.5f) * cell, v->lgrid_org[1] + ((float)cy + 0.5f) * cell,
                      v->lgrid_org[2] + ((float)cz + 0.5f) * cell);
        float best_w[LGRID_K];
        int best[LGRID_K], nb = 0;
        for (int k = 0; k < c->lamp_cap; k++) {
            if (c->lw[k] <= 0.0f) continue;
            const float* l = c->kf + c->light_off + (size_t)k * KL_SIZE;
            int type;
            memcpy(&type, &l[KL_TYPE], sizeof type);
            float w;
            if (type == KLIGHT_SUN) w = c->lw[k] / (c->scene_r2 * TL_PI); // irradiance everywhere
            else {
                vec3 d = v3_sub(v3(l[KL_POS], l[KL_POS + 1], l[KL_POS + 2]), ctr);
                float r = fmaxf(v3_len(d), 0.5f * cell);
                w = c->lw[k] / (4.0f * TL_PI * r * r);
            }
            if (nb < LGRID_K) {
                best[nb] = k, best_w[nb] = w, nb++;
                continue;
            }
            int worst = 0;
            for (int q = 1; q < LGRID_K; q++)
                if (best_w[q] < best_w[worst]) worst = q;
            if (w > best_w[worst]) best[worst] = k, best_w[worst] = w;
        }
        uint32_t* cellw = g + (size_t)ci * (1 + LGRID_K);
        cellw[0] = (uint32_t)nb;
        for (int q = 0; q < LGRID_K; q++) cellw[1 + q] = q < nb ? (uint32_t)best[q] : 0u;
    }
    v->lgrid_words = (uint32_t)ncell * (1 + LGRID_K);
    v->up_lgrid = true;
}

bool rt_scene_upload(RtView* v, RtCpuScene* cs, char* err, size_t err_cap) {
    GpuDevice* d = v->d;
    v->c = *cs;
    memset(cs, 0, sizeof *cs);
    RtCpuScene* c = &v->c;
    int oc = c->obj_cap;
    v->og = calloc((size_t)oc, sizeof *v->og);
    v->xf = calloc((size_t)oc * RT_XF, sizeof(float));
    v->hidden_cpu = calloc((size_t)oc, sizeof(bool));
    v->stage_at = calloc((size_t)oc, sizeof(uint32_t));
    v->lv_cap = oc + 2;
    v->lv = calloc((size_t)v->lv_cap, sizeof *v->lv);
    v->inst_cap = (uint32_t)oc + 2;
    v->inst = calloc(v->inst_cap, sizeof *v->inst);
    v->geo_cap = (uint32_t)oc + (uint32_t)c->nsruns + 16;
    v->geofirst_cpu = calloc(v->geo_cap, sizeof(uint32_t));
    if (!v->og || !v->xf || !v->hidden_cpu || !v->stage_at || !v->lv || !v->inst || !v->geofirst_cpu) goto fail;
    // corner and triangle tables of the objects likely to deform, with room for more
    uint32_t corners = 0, dyn = 0;
    for (int k = 0; k < oc; k++) {
        RtObjGpu* g = &v->og[k];
        g->level = g->inst = -1;
        g->corner_base = g->dyn_base = UINT32_MAX;
        const RtObj* ob = &c->obj[k];
        v->hidden_cpu[k] = ob->hidden;
        g->hsurf = -1;
        if ((ob->kind == RTO_MESH || ob->kind == RTO_HAIR) && ob->corners) {
            g->corner_base = corners;
            g->dyn_base = dyn;
            corners += ob->ncorners;
            dyn += dyn_count(ob);
        }
    }
    v->corner_used = corners;
    v->dyn_used = dyn;
    // room for the corners of what the triangle room takes (2 corners per triangle: quads), so an object added (or one
    // that takes a deleted object's room: revive) can deform and the deleted objects' rooms are taken again
    uint64_t corner_room = (uint64_t)(c->tri_cap - c->ntris) * 2u;
    if (corner_room < corners / 4) corner_room = corners / 4;
    if (corner_room < 65536) corner_room = 65536;
    if (corner_room > (uint64_t)UINT32_MAX / 2 - corners) corner_room = (uint64_t)UINT32_MAX / 2 - corners;
    v->corner_cap = corners + (uint32_t)corner_room;
    v->dyn_cap = dyn + (c->tri_cap - c->ntris) + c->nlod;
    uint32_t* dyn_cpu = calloc((size_t)v->dyn_cap * 4, sizeof(uint32_t));
    if (!dyn_cpu) goto fail;
    for (int k = 0; k < oc; k++) {
        const RtObj* ob = &c->obj[k];
        const RtObjGpu* g = &v->og[k];
        if (g->dyn_base == UINT32_MAX) continue;
        for (uint32_t j = 0; j < dyn_count(ob); j++) dyn_entry(ob, g, j, dyn_cpu + ((size_t)g->dyn_base + j) * 4);
    }
    VkBufferUsageFlags sb = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    size_t nt = (size_t)c->tri_cap + c->nsph;
    size_t cull_words = CULL_LIST + 2 * (size_t)c->cluster_cap + 2 * (((size_t)c->cluster_cap + 31) / 32) + 16;
    rt_vt_setup(v); // virtual textures: the large images' texel offsets change (before the kernel data goes up)
    size_t ntex = 0;
    const uint32_t* texels = rt_vt_texels(v, &ntex);
    bool ok = rt_buf_upload(d, &v->kf, c->kf, sizeof(float) * c->nkf, sb) &&
              rt_buf_upload(d, &v->tex, texels, ntex ? sizeof(uint32_t) * ntex : 16, sb) &&
              rt_buf_upload(d, &v->verts, c->verts, sizeof(float) * 9 * nt, sb | input | VK_BUFFER_USAGE_TRANSFER_SRC_BIT) &&
              rt_buf_upload(d, &v->attr, c->attr, sizeof(float) * RENDER_TRI_ATTR * nt, sb | VK_BUFFER_USAGE_TRANSFER_SRC_BIT) &&
              rt_buf_upload(d, &v->verts0, c->verts, sizeof(float) * 9 * nt, sb | input) &&
              rt_buf_upload(d, &v->attr0, c->attr, sizeof(float) * RENDER_TRI_ATTR * nt, sb) &&
              rt_buf_upload(d, &v->vprev, c->verts, sizeof(float) * 9 * nt, sb) &&
              rt_buf_upload(d, &v->clusters, c->clusters, sizeof(uint32_t) * 8 * c->cluster_cap, sb) &&
              rt_buf_upload(d, &v->lod, c->lodinfo, sizeof(float) * RT_LOD_INFO * c->cluster_cap, sb) &&
              rt_buf_upload(d, &v->rtmat, c->rtmat, sizeof(float) * RTMAT_SIZE * (size_t)c->mat_cap, sb) &&
              rt_buf_upload(d, &v->cull, NULL, sizeof(uint32_t) * cull_words, sb | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT) &&
              rt_buf_upload(d, &v->corners, NULL, sizeof(MeshVertex) * (size_t)(v->corner_cap ? v->corner_cap : 1), sb) &&
              rt_buf_upload(d, &v->dyn, dyn_cpu, sizeof(uint32_t) * 4 * (size_t)(v->dyn_cap ? v->dyn_cap : 1), sb) &&
              rt_buf_upload(d, &v->ranges, NULL, sizeof(uint32_t) * (RANGE_HEADER + RANGE_WORDS * 4 * (size_t)(oc + 4)), sb) &&
              rt_buf_upload(d, &v->lgrid, NULL, sizeof(uint32_t) * (size_t)LGRID_DIM * LGRID_DIM * LGRID_DIM * (1 + LGRID_K), sb);
    free(dyn_cpu);
    if (!ok) goto fail;
    for (int k = 0; k < oc; k++) {
        RtObj* ob = &c->obj[k];
        memcpy(ob->gen0, c->kf + c->obj_off + (size_t)k * KOBJ_SIZE + KOBJ_GENERATED, sizeof ob->gen0);
        write_xf(v, k);
    }
    ok = rt_buf_upload(d, &v->xform, v->xf, sizeof(float) * RT_XF * (size_t)oc, sb);
    if (!ok) goto fail;
    // levels: the static one, one per mesh object with triangles; one buffer for all of them
    v->nlv = 0;
    if (c->nsruns > 0) {
        v->static_level = v->nlv;
        RtLevel* l = &v->lv[v->nlv++];
        memset(l, 0, sizeof *l);
        l->obj = -1;
    }
    for (int k = 0; k < oc; k++) {
        const RtObj* ob = &c->obj[k];
        if ((ob->kind != RTO_MESH && ob->kind != RTO_HAIR) || ob->count == 0) continue;
        v->og[k].level = v->nlv;
        RtLevel* l = &v->lv[v->nlv++];
        memset(l, 0, sizeof *l);
        l->obj = k;
    }
    VkDeviceSize total = 0, scratch = 0;
    VkDeviceSize sal = v->d->as_props.minAccelerationStructureScratchOffsetAlignment;
    for (int i = 0; i < v->nlv; i++) {
        level_sizes(v, &v->lv[i]);
        total = align_up(total, 256) + v->lv[i].size;
        scratch += align_up(v->lv[i].build_scratch > v->lv[i].update_scratch ? v->lv[i].build_scratch : v->lv[i].update_scratch,
                            sal > 1 ? sal : 1);
    }
    // the particle spheres' level
    VkAccelerationStructureGeometryKHR sgeo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    VkAccelerationStructureBuildSizesInfoKHR ssz = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    if (c->nsph) {
        float* box = malloc(sizeof(float) * 6 * c->nsph);
        if (!box) goto fail;
        for (uint32_t k = 0; k < c->nsph; k++) {
            const float* sp = c->verts + ((size_t)c->tri_cap + k) * 9;
            for (int a = 0; a < 3; a++) {
                box[k * 6 + a] = sp[a] - sp[3];
                box[k * 6 + 3 + a] = sp[a] + sp[3];
            }
        }
        ok = rt_buf_upload(d, &v->aabbs, box, sizeof(float) * 6 * c->nsph, input);
        free(box);
        if (!ok) goto fail;
        sgeo.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
        sgeo.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        sgeo.geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
        sgeo.geometry.aabbs.data.deviceAddress = v->aabbs.addr;
        sgeo.geometry.aabbs.stride = sizeof(float) * 6;
        VkAccelerationStructureBuildGeometryInfoKHR bi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
        bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        bi.flags = AS_FLAGS;
        bi.geometryCount = 1;
        bi.pGeometries = &sgeo;
        d->as_sizes(d->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &c->nsph, &ssz);
        VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
        if (!rt_buf_create(d, &v->sblas_buf, ssz.accelerationStructureSize,
                           VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            goto fail;
        ci.buffer = v->sblas_buf.buf;
        ci.size = ssz.accelerationStructureSize;
        ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        if (d->create_as(d->device, &ci, NULL, &v->sblas) != VK_SUCCESS) goto fail;
    }
    // the top level, sized for every object slot
    VkAccelerationStructureGeometryKHR tgeo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    tgeo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tgeo.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    VkAccelerationStructureBuildGeometryInfoKHR tbi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    tbi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    tbi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    tbi.geometryCount = 1;
    tbi.pGeometries = &tgeo;
    VkAccelerationStructureBuildSizesInfoKHR tsz = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    d->as_sizes(d->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tbi, &v->inst_cap, &tsz);
    if (!rt_buf_create(d, &v->tlas_buf, tsz.accelerationStructureSize,
                       VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        goto fail;
    VkAccelerationStructureCreateInfoKHR tci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
    tci.buffer = v->tlas_buf.buf;
    tci.size = tsz.accelerationStructureSize;
    tci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    if (d->create_as(d->device, &tci, NULL, &v->tlas) != VK_SUCCESS) goto fail;
    // scratch: every level built at once (the conversion), and later the refits and the top level
    if (ssz.buildScratchSize > 0) scratch += align_up(ssz.buildScratchSize, sal > 1 ? sal : 1);
    if (tsz.buildScratchSize > scratch) scratch = tsz.buildScratchSize;
    VkDeviceSize min_scratch = (VkDeviceSize)32 << 20; // room for the levels of objects added later
    if (scratch < min_scratch) scratch = min_scratch;
    v->scratch_size = scratch;
    if (!rt_buf_create(d, &v->scratch, scratch + (sal > 1 ? sal : 1),
                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        goto fail;
    v->scratch_addr = align_up(v->scratch.addr, sal > 1 ? sal : 1);
    if (total > 0 && !rt_buf_create(d, &v->blas_all, total,
                                    VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        goto fail;
    VkDeviceSize at = 0;
    for (int i = 0; i < v->nlv; i++) {
        at = align_up(at, 256);
        if (!level_create(v, &v->lv[i], v->blas_all.buf, at)) goto fail;
        at += v->lv[i].size;
        v->lv[i].build = true;
    }
    // instances and the first triangle of every geometry
    v->ninst = 0;
    v->ngeo = 0;
    if (v->static_level >= 0) {
        VkAccelerationStructureInstanceKHR* in = &v->inst[v->ninst++];
        memset(in, 0, sizeof *in);
        in->transform.matrix[0][0] = in->transform.matrix[1][1] = in->transform.matrix[2][2] = 1.0f;
        in->mask = 0x01;
        in->instanceCustomIndex = v->ngeo;
        in->flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        for (int r = 0; r < c->nsruns; r++) v->geofirst_cpu[v->ngeo++] = c->sruns[r * 2];
    }
    for (int k = 0; k < oc; k++) {
        RtObjGpu* g = &v->og[k];
        if (g->level < 0) continue;
        g->inst = (int)v->ninst++;
        VkAccelerationStructureInstanceKHR* in = &v->inst[g->inst];
        memset(in, 0, sizeof *in);
        in->instanceCustomIndex = v->ngeo;
        in->flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        v->geofirst_cpu[v->ngeo++] = c->obj[k].first;
    }
    VkCommandBuffer cmd = rt_begin_once(d);
    vkCmdFillBuffer(cmd, v->cull.buf, 0, VK_WHOLE_SIZE, 0);
    rt_barrier_all(cmd);
    record_levels(cmd, v);
    if (v->sblas) {
        VkAccelerationStructureBuildGeometryInfoKHR sbi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
        sbi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        sbi.flags = AS_FLAGS;
        sbi.dstAccelerationStructure = v->sblas;
        sbi.geometryCount = 1;
        sbi.pGeometries = &sgeo;
        sbi.scratchData.deviceAddress = v->scratch_addr;
        VkAccelerationStructureBuildRangeInfoKHR sr = { 0 };
        sr.primitiveCount = c->nsph;
        const VkAccelerationStructureBuildRangeInfoKHR* spr = &sr;
        d->cmd_build_as(cmd, 1, &sbi, &spr);
        as_barrier(cmd);
        VkAccelerationStructureInstanceKHR* in = &v->inst[v->ninst++];
        memset(in, 0, sizeof *in);
        in->transform.matrix[0][0] = in->transform.matrix[1][1] = in->transform.matrix[2][2] = 1.0f;
        in->mask = 0x02; // spheres (rt_shade.comp: MASK_*)
        in->flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        in->accelerationStructureReference = as_address(v, v->sblas);
    }
    for (int k = 0; k < oc; k++) write_instance(v, k);
    if (v->static_level >= 0) v->inst[0].accelerationStructureReference = as_address(v, v->lv[v->static_level].as);
    ok = rt_end_once(d, cmd);
    ok = ok && rt_buf_upload(d, &v->instances, v->inst, sizeof *v->inst * v->inst_cap, input) &&
         rt_buf_upload(d, &v->geofirst, v->geofirst_cpu, sizeof(uint32_t) * v->geo_cap, sb);
    if (!ok) goto fail;
    cmd = rt_begin_once(d);
    record_tlas(cmd, v);
    ok = rt_end_once(d, cmd);
    if (!ok) goto fail;
    memcpy(v->kd, c->kf + KD_OFFSET, sizeof v->kd);
    v->kd_flags = c->kd_flags;
    v->node_groups = c->node_groups;
    rt_shade_prefetch(v); // its shading module starts compiling now (before the first frame asks)
    v->ntris = c->tri_cap;
    v->nsph = c->nsph;
    v->nclusters = c->nclusters;
    build_light_grid(v);
    v->has_scene = true;
    return true;
fail:
    if (err && err_cap && !err[0]) snprintf(err, err_cap, "%s", N_("Memória insuficiente na GPU"));
    rt_scene_free_gpu(v);
    return false;
}

// ---------------------------------------------------------------------------
// Converting and syncing
// ---------------------------------------------------------------------------

// The converted scene into the view: uploads, acceleration structures and the view's record of the scene. c is
// consumed. t0: when the conversion began (the statistics).
static bool view_take_scene(RtView* v, const Scene* s, RtCpuScene* cp, double t0, char* err, size_t err_cap);

bool rt_view_set_scene(RtView* v, const Scene* s, const RenderCamera* cam, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    int plain = rt_conv_plain;
    rt_conv_plain = v->plain; // a final render's view: no virtual textures, no cluster LOD (the hash in view_take_scene too)
    RtCpuScene c;
    bool ok = rt_cpu_scene_build(s, cam, &c, err, err_cap);
    if (ok) {
        v->scene_cold = false;
        ok = view_take_scene(v, s, &c, t0, err, err_cap);
    }
    rt_conv_plain = plain;
    return ok;
}

void rt_view_set_plain(RtView* v, bool on) {
    if (v) v->plain = on;
}

struct RtPrewarm {
    RtCpuScene c;
    double ms;
    bool worked, failed; // rt_prewarm_work ran / without memory
};

RtPrewarm* rt_prewarm_begin(const Scene* s, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    RtPrewarm* p = calloc(1, sizeof *p);
    if (!p) return NULL;
    if (!rt_cpu_scene_begin(s, NULL, &p->c, err, err_cap)) {
        free(p);
        return NULL;
    }
    p->ms = (tl_time_seconds() - t0) * 1000.0;
    return p;
}

void rt_prewarm_work(RtPrewarm* p) {
    double t0 = tl_time_seconds();
    p->failed = !rt_cpu_scene_middle(&p->c);
    p->ms += (tl_time_seconds() - t0) * 1000.0;
    p->worked = true;
}

RtPrewarm* rt_prewarm_build(const Scene* s, char* err, size_t err_cap) {
    RtPrewarm* p = rt_prewarm_begin(s, err, err_cap);
    if (p) rt_prewarm_work(p);
    return p;
}

void rt_prewarm_free(RtPrewarm* p) {
    if (!p) return;
    rt_cpu_scene_free(&p->c);
    free(p);
}

double rt_prewarm_ms(const RtPrewarm* p) { return p ? p->ms : 0.0; }

bool rt_view_set_prewarmed(RtView* v, const Scene* s, RtPrewarm* p, char* err, size_t err_cap) {
    if (!p) return false;
    if (!p->worked || p->failed) {
        rt_prewarm_free(p);
        return false;
    }
    double t0 = tl_time_seconds();
    RtCpuScene c = p->c; // the view takes it
    free(p);
    rt_cpu_scene_end(s, &c);
    bool ok = view_take_scene(v, s, &c, t0, err, err_cap);
    v->scene_cold = ok;
    v->st.scene_gpu_ms = v->st.scene_ms; // only the lights, the uploads and the acceleration structures ran now
    return ok;
}

static bool view_take_scene(RtView* v, const Scene* s, RtCpuScene* cp, double t0, char* err, size_t err_cap) {
    RtCpuScene c = *cp;
    rt_view_wait(v);
    rt_scene_free_gpu(v);
    v->st.triangles = c.ntris;
    v->st.clusters = c.nclusters;
    v->st.scene_build_ms = c.build_ms;
    v->st.scene_mat_ms = c.mat_ms;
    v->st.lod_triangles = c.nlod;
    v->st.lod_ms = c.lod_ms;
    v->st.lod_objects = 0;
    for (int k = 0; k < c.obj_cap; k++) v->st.lod_objects += c.obj[k].lod_levels > 1;
    bool ok = rt_scene_upload(v, &c, err, err_cap);
    rt_cpu_scene_free(&c); // what upload didn't take (on failure)
    if (ok) {
        if (v->kinds_cap < s->object_count) {
            free(v->kinds);
            v->kinds_cap = s->object_count + 64;
            v->kinds = malloc(sizeof(int) * (size_t)v->kinds_cap);
        }
        if (v->kinds) {
            rt_object_kinds(s, v->kinds);
            v->struct_hash = rt_structure_hash(s, v->kinds);
        }
        const RainMap* rm = s->rain.enabled ? rain_map_peek(s) : NULL;
        v->rain_rev = rm ? rm->revision : -1;
        v->up_rain = false;
        v->scene_new = v->scene_frames == 0 && v->frame == 0; // the very first scene: nothing to keep
        v->sets_written = false;
        v->scene_frames = 0;
        v->lights_changed = true;
    }
    v->st.scene_ms = (tl_time_seconds() - t0) * 1000.0;
    v->st.scene_gpu_ms = v->st.scene_ms - v->st.scene_build_ms - v->st.scene_mat_ms;
    return ok;
}

typedef struct NameMap {
    int* slot;
    int cap;
} NameMap;

static uint32_t name_hash(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static bool name_map_build(NameMap* nm, const RtCpuScene* c) {
    int cap = 64;
    while (cap < c->obj_cap * 2) cap *= 2;
    nm->slot = malloc(sizeof(int) * (size_t)cap);
    nm->cap = cap;
    if (!nm->slot) return false;
    for (int i = 0; i < cap; i++) nm->slot[i] = -1;
    for (int k = 0; k < c->obj_cap; k++) {
        if (!c->obj[k].name[0]) continue;
        uint32_t h = name_hash(c->obj[k].name) & (uint32_t)(cap - 1);
        while (nm->slot[h] >= 0) h = (h + 1) & (uint32_t)(cap - 1);
        nm->slot[h] = k;
    }
    return true;
}

static int name_map_find(const NameMap* nm, const RtCpuScene* c, const char* name) {
    uint32_t h = name_hash(name) & (uint32_t)(nm->cap - 1);
    while (nm->slot[h] >= 0) {
        if (strcmp(c->obj[nm->slot[h]].name, name) == 0) return nm->slot[h];
        h = (h + 1) & (uint32_t)(nm->cap - 1);
    }
    return -1;
}

// Can object i (scene) deform through the engine's GPU skinning: an Armature and / or shape keys on the mesh, nothing else
// in its stack, the corner normals the skinning makes.
static bool skinnable(const RtView* v, const Scene* s, int i, const RtObj* ob) {
    const Object* o = &s->objects[i];
    if (getenv("TLENDER_RT_CPU_DEFORM")) return false; // tests: the CPU's corners instead
    if (!v->skin_ok || o->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap) return false;
    const Mesh* m = &s->meshes[o->mesh];
    if (!m->deform_on || !m->deformed || m->wn.on || m->rvert_count != m->loop_count || m->loop_count != ob->ncorners) return false;
    if (mods_object_uses_stack(s, i, false)) return false;
    if (rt_mesh_topology(m) != ob->base_topo) return false;
    int ai = m->deform_arm;
    bool arm = ai >= 0 && ai < s->object_count && object_armature_c(s, &s->objects[ai]);
    return arm || m->deform_sk;
}

// The skinning of object k (scene i): its tables when they changed, this frame's matrices and shape key weights.
static bool skin_prepare(RtView* v, const Scene* s, int i, int k) {
    const Object* o = &s->objects[i];
    Mesh* m = (Mesh*)&s->meshes[o->mesh];
    RtObjGpu* g = &v->og[k];
    int ai = m->deform_arm;
    const Armature* a = ai >= 0 && ai < s->object_count ? object_armature_c(s, &s->objects[ai]) : NULL;
    const DeformLayout* l = a ? armature_deform_layout(a, m->deform_rel, m) : NULL;
    if (!l && !m->deform_sk) return false;
    uint64_t parts[8] = { m->revision, m->weight_revision, m->infl_bkey, l ? l->key : 0, m->vert_count, m->loop_count,
                          m->edge_count, m->deform_sk ? shapekeys_gpu_layout_key(m) : 0 };
    uint64_t key = 1469598103934665603ull;
    for (int q = 0; q < 8; q++) key = (key ^ parts[q]) * 1099511628211ull;
    if (!g->skin || g->skin_key != key) {
        SkinTables t = { 0 };
        ShapeGpuTables st = { 0 };
        SkinGpu* sg = NULL;
        bool shapes_ok = !m->deform_sk || shapekeys_gpu_tables(m, &st);
        if (shapes_ok && skin_tables_build(m, l, 0, &t))
            sg = skin_gpu_sync(&v->skin, g->skin, m, &t, l ? l->mat_count : 0, m->deform_sk ? &st : NULL, key);
        else if (g->skin)
            skin_gpu_free(&v->skin, g->skin);
        skin_tables_free(&t);
        shapekeys_gpu_tables_free(&st);
        g->skin = sg;
        g->skin_key = key;
        if (!sg) return false;
    }
    ObjCpu* oc = objcpu(k);
    if (!oc) return false;
    uint32_t nm = l ? l->mat_count : 0;
    if (nm > oc->mats_cap) {
        float(*mats)[12] = realloc(oc->mats, sizeof *mats * nm);
        if (!mats) return false;
        oc->mats = mats;
        oc->mats_cap = nm;
    }
    oc->nmats = nm;
    if (l && nm) armature_deform_matrices(a, m->deform_rel, l, oc->mats);
    free(oc->shape_w);
    oc->shape_w = NULL;
    if (m->deform_sk && m->sk && m->sk->count > 0) {
        oc->shape_w = malloc(sizeof(float) * (size_t)m->sk->count);
        if (oc->shape_w) shapekeys_slot_weights(m, oc->shape_w);
    }
    return true;
}

// Corner and triangle-table room for object k's corners (an object without them yet): false when there is none.
static bool table_room(RtView* v, int k, const Scene* s, int i, const Mesh* m) {
    RtObj* ob = &v->c.obj[k];
    RtObjGpu* g = &v->og[k];
    if (g->corner_base != UINT32_MAX && ob->corners && m->loop_count == ob->ncorners) return true;
    if (v->corner_used + m->loop_count > v->corner_cap || v->dyn_used + dyn_count(ob) > v->dyn_cap) return false;
    uint32_t* corners = malloc(sizeof(uint32_t) * 3 * ob->count);
    if (!corners || !rt_tri_corners(s, i, m, ob->count, corners)) {
        free(corners);
        return false;
    }
    if (ob->perm) rt_lod_permute_corners(corners, ob->perm, ob->count); // its triangles were reordered (rt_lod.c)
    free(ob->corners);
    ob->corners = corners;
    ob->ncorners = m->loop_count;
    g->corner_base = v->corner_used;
    g->dyn_base = v->dyn_used;
    v->corner_used += m->loop_count;
    v->dyn_used += dyn_count(ob);
    if (v->new_dyn_first == v->new_dyn_end) v->new_dyn_first = g->dyn_base;
    if (g->dyn_base < v->new_dyn_first) v->new_dyn_first = g->dyn_base;
    if (g->dyn_base + dyn_count(ob) > v->new_dyn_end) v->new_dyn_end = g->dyn_base + dyn_count(ob);
    return true;
}

// The object's level now made from the current triangles (it deforms): built again in the next frame.
static void make_dynamic(RtView* v, int k) {
    RtObjGpu* g = &v->og[k];
    g->dyn = true;
    if (g->level < 0) return;
    RtLevel* l = &v->lv[g->level];
    if (!l->from_verts) {
        l->from_verts = true;
        l->build = true;
        v->up_tlas = true;
    }
}

// Object slot k takes scene object i when converting would make the same of it but for the mesh slot: its type, color
// and materials, and a mesh of the same topology (an OBJ imported again after its objects were deleted, an object made
// again by the MCP, a mesh of the same shape assigned). Its triangles, clusters, level, instance and corner room stay
// its own: the triangles are made again from the new mesh's corners by the deformation's path (the GPU skinning or the
// CPU's corners, view_sync), so deleting and importing again never spends the room the conversion left. Nothing changes
// when it returns false (the scene is converted).
static bool revive(RtView* v, const Scene* s, int i, int k, const uint64_t* topo /* evaluated, base; NULL: computed */) {
    RtCpuScene* c = &v->c;
    RtObj* ob = &c->obj[k];
    RtObjGpu* g = &v->og[k];
    const Object* o = &s->objects[i];
    static int off = -1;
    if (off < 0) off = getenv("TLENDER_RT_NO_REVIVE") != NULL; // (tests: the conversion it saves)
    if (off || ob->kind != RTO_MESH || c->attrs || ob->count == 0 || ob->emissive || g->level < 0 || g->inst < 0) return false;
    if (o->type != OBJ_MESH || ob->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap || !object_has_mesh(o)) return false;
    if (ob->look_rest != rt_object_look_rest(s, i)) return false;
    const Mesh* m = object_eval_mesh(s, o);
    if (!m || m->rvert_count != m->loop_count || (ob->corners && m->loop_count != ob->ncorners)) return false;
    if ((topo ? topo[0] : rt_mesh_topology(m)) != ob->topo || (topo ? topo[1] : rt_mesh_topology(&s->meshes[o->mesh])) != ob->base_topo)
        return false;
    uint32_t* corners = malloc(sizeof(uint32_t) * 3 * ob->count); // the new mesh's triangles, as many as the slot's
    if (!corners || !rt_tri_corners(s, i, m, ob->count, corners)) {
        free(corners);
        return false;
    }
    if (ob->perm) rt_lod_permute_corners(corners, ob->perm, ob->count); // its triangles were reordered (rt_lod.c)
    if (g->corner_base != UINT32_MAX && ob->corners && m->loop_count == ob->ncorners) { // its table, in its room
        free(ob->corners);
        ob->corners = corners;
        if (v->new_dyn_first == v->new_dyn_end) v->new_dyn_first = g->dyn_base;
        if (g->dyn_base < v->new_dyn_first) v->new_dyn_first = g->dyn_base;
        if (g->dyn_base + dyn_count(ob) > v->new_dyn_end) v->new_dyn_end = g->dyn_base + dyn_count(ob);
    } else {
        free(corners); // table_room makes it (view_sync), or there is no room and the scene converts
    }
    snprintf(ob->name, sizeof ob->name, "%s", o->name);
    ob->look = rt_object_look(s, i);
    ob->dkey = ~rt_mesh_dkey(s, o); // its triangles made again from this mesh in this sync
    ob->hair_key = 0;
    rt_object_record(s, i, k, c->kf + c->obj_off + (size_t)k * KOBJ_SIZE);
    rt_rows_of(o, ob->build);
    memcpy(ob->cur, ob->build, sizeof ob->cur);
    memcpy(ob->gen0, c->kf + c->obj_off + (size_t)k * KOBJ_SIZE + KOBJ_GENERATED, sizeof ob->gen0);
    g->skin_key = 0; // its skinning tables made again (another mesh)
    write_xf(v, k);
    write_instance(v, k);
    v->up_xf = v->up_kf_objs = v->up_tlas = true;
    return true;
}

// Why a sync converts the scene again (TLENDER_RT_SYNC_DEBUG=1 prints the line of rt_dynamic.c; a slow conversion logs
// it). Always true.
static _Thread_local int g_sync_why_line;
static bool sync_why(int line) {
    static int on = -1;
    g_sync_why_line = line;
    if (on < 0) on = getenv("TLENDER_RT_SYNC_DEBUG") != NULL;
    if (on) printf("  [rt_view_sync: conversão pela linha %d de rt_dynamic.c]\n", line);
    return true;
}

// A new mesh object (or one that had no triangles) at object slot k: triangles, clusters, a record, a level and an
// instance in the room the conversion left. False: it needs a conversion.
static bool add_object(RtView* v, const Scene* s, int i, int k) {
    RtCpuScene* c = &v->c;
    RtObj* ob = &c->obj[k];
    RtObjGpu* g = &v->og[k];
    if (c->attrs || g->level >= 0 || v->nlv >= v->lv_cap || v->ninst >= v->inst_cap || v->ngeo >= v->geo_cap) return !sync_why(__LINE__);
    const Object* o = &s->objects[i];
    // its default material when a face has none (svm_default_surface in a free material slot)
    int dm = -1;
    for (int q = 0; q < o->slot_count && q < TL_MAX_SLOTS; q++)
        if (o->mat_slots[q] < 0 || o->mat_slots[q] >= s->material_count) dm = 0;
    if (o->slot_count == 0) dm = 0;
    if (dm == 0) {
        if (c->nmat_used >= c->mat_cap) return !sync_why(__LINE__);
        dm = c->nmat_used;
    }
    uint32_t first = c->ntris, room = c->tri_cap - c->ntris;
    uint32_t* corners = malloc(sizeof(uint32_t) * 3 * (room ? room : 1));
    if (!corners) return !sync_why(__LINE__);
    int n = rt_emit_object(s, i, k, c->kf, c->mat_off, s->material_count, dm >= 0 ? dm : 0, c->verts + (size_t)first * 9,
                           c->attr + (size_t)first * RENDER_TRI_ATTR, corners, room);
    if (n <= 0) {
        free(corners);
        return n == 0; // nothing to render (an empty mesh) is fine
    }
    for (int t = 0; t < n; t++) { // the triangles' indices in the scene
        int obj = k;
        memcpy(&c->attr[((size_t)first + t) * RENDER_TRI_ATTR + 16], &obj, sizeof obj);
    }
    uint32_t cl0 = c->nclusters;
    uint32_t ncl = rt_make_clusters(c->verts, first, (uint32_t)n, c->clusters, &c->nclusters, c->cluster_cap);
    uint32_t need_cl = ((uint32_t)n + RT_CLUSTER_TRIS - 1) / RT_CLUSTER_TRIS;
    if (ncl != need_cl) {
        c->nclusters = cl0;
        free(corners);
        return !sync_why(__LINE__);
    }
    if (dm >= 0) { // the default material: the object's color
        svm_default_surface(o->color, c->kf + c->mat_off + (size_t)dm * KMAT_SIZE);
        float* rm = c->rtmat + (size_t)dm * RTMAT_SIZE;
        memset(rm, 0, sizeof(float) * RTMAT_SIZE);
        rm[0] = o->color[0], rm[1] = o->color[1], rm[2] = o->color[2];
        c->nmat_used++;
        v->up_kf_mats = v->up_rtmat = true;
    }
    rt_object_record(s, i, k, c->kf + c->obj_off + (size_t)k * KOBJ_SIZE);
    snprintf(ob->name, sizeof ob->name, "%s", o->name);
    ob->type = o->type;
    ob->kind = RTO_MESH;
    ob->scene = i;
    ob->present = true;
    ob->hidden = false;
    ob->first = first;
    ob->count = (uint32_t)n;
    ob->cl_first = cl0;
    ob->cl_count = ncl;
    rt_rows_of(o, ob->build);
    memcpy(ob->cur, ob->build, sizeof ob->cur);
    memcpy(ob->gen0, c->kf + c->obj_off + (size_t)k * KOBJ_SIZE + KOBJ_GENERATED, sizeof ob->gen0);
    ob->look = rt_object_look(s, i);
    ob->look_rest = rt_object_look_rest(s, i);
    ob->dkey = rt_mesh_dkey(s, o);
    const Mesh* m = object_eval_mesh(s, o);
    ob->topo = m ? rt_mesh_topology(m) : 0;
    ob->base_topo = o->mesh >= 0 && o->mesh < s->mesh_cap ? rt_mesh_topology(&s->meshes[o->mesh]) : 0;
    ob->emissive = false;
    ob->lamp = -1;
    free(ob->corners);
    ob->corners = corners;
    ob->ncorners = m ? m->loop_count : 0;
    g->corner_base = g->dyn_base = UINT32_MAX;
    if (v->corner_used + ob->ncorners <= v->corner_cap && v->dyn_used + ob->count <= v->dyn_cap) { // it may deform later
        g->corner_base = v->corner_used;
        g->dyn_base = v->dyn_used;
        v->corner_used += ob->ncorners;
        v->dyn_used += ob->count;
        if (v->new_dyn_first == v->new_dyn_end) v->new_dyn_first = g->dyn_base;
        if (g->dyn_base + ob->count > v->new_dyn_end) v->new_dyn_end = g->dyn_base + ob->count;
    }
    c->ntris += (uint32_t)n;
    if (v->new_tri_first == v->new_tri_end) v->new_tri_first = first;
    v->new_tri_end = c->ntris;
    if (v->new_cl_first == v->new_cl_end) v->new_cl_first = cl0;
    v->new_cl_end = c->nclusters;
    // its level (a buffer of its own) and instance
    RtLevel* l = &v->lv[v->nlv];
    memset(l, 0, sizeof *l);
    l->obj = k;
    level_sizes(v, l);
    if (!rt_buf_create(v->d, &l->own, l->size,
                       VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
        !level_create(v, l, l->own.buf, 0)) {
        rt_buf_destroy(v->d, &l->own);
        return false;
    }
    l->build = true;
    g->level = v->nlv++;
    g->inst = (int)v->ninst++;
    VkAccelerationStructureInstanceKHR* in = &v->inst[g->inst];
    memset(in, 0, sizeof *in);
    in->instanceCustomIndex = v->ngeo;
    in->flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    v->geofirst_cpu[v->ngeo++] = first;
    write_instance(v, k);
    write_xf(v, k);
    v->hidden_cpu[k] = false;
    v->up_kf_objs = v->up_xf = v->up_tlas = true;
    return true;
}

// --- Hair (RTO_HAIR) ------------------------------------------------------------------------------------------------

#define RT_HAIR_LOD 3.0f // m: full density within it (Hair.lod), a share of the strands past it (hair_ribbon.comp)

static uint64_t hfnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// A hair object of the converted scene: shown or hidden, moved, and its ribbons when the surface's deformation, the
// guides, the hair's place or the camera (in its space) changed. Returns true when its ribbons are to be made this
// frame (the deformation is decided after every object synced: hair_resolve).
static bool hair_sync(RtView* v, const Scene* s, int i, int k, const NameMap* nm, const RenderCamera* cam, RtSyncInfo* si,
                      bool* hidden_changed) {
    RtCpuScene* c = &v->c;
    RtObj* ob = &c->obj[k];
    RtObjGpu* g = &v->og[k];
    const Object* o = &s->objects[i];
    ob->present = true;
    ob->scene = i;
    bool renders = object_renders(o) && ob->count > 0;
    if (renders == ob->hidden) {
        ob->hidden = !renders;
        v->hidden_cpu[k] = ob->hidden;
        write_xf(v, k);
        write_instance(v, k);
        v->up_xf = v->up_tlas = true;
        *hidden_changed = *hidden_changed || ob->emissive;
        if (ob->hidden) si->removed++;
        else si->added++;
    }
    if (ob->hidden) return false;
    float rows[12];
    rt_rows_of(o, rows);
    if (memcmp(rows, ob->cur, sizeof rows) != 0) {
        memcpy(ob->cur, rows, sizeof rows);
        g->moved = true;
        write_xf(v, k);
        write_object_record(v, k);
        if (!g->dyn) write_instance(v, k);
        v->up_xf = v->up_kf_objs = v->up_tlas = true;
        si->moved++;
    }
    Hair* h = (Hair*)object_hair_c(s, o);
    int sfi = h ? hair_surface_object(s, h) : -1;
    if (!h || sfi < 0 || !ob->corners || g->corner_base == UINT32_MAX || !cam) return false;
    const Object* so = &s->objects[sfi];
    const Mesh* rest = &s->meshes[so->mesh];
    if (!hair_runtime(h, rest)) return false;
    if (!v->hair_tried) {
        v->hair_tried = true;
        v->hair_ok = hair_device_init_rt(&v->hair, v->d->gpu, v->d->device, v->d->queue, v->d->family);
    }
    if (!v->hair_ok) return false;
    mat4 m = object_matrix(o), im;
    if (!mat4_inverse(m, &im)) return false;
    vec3 cl = cam->ortho ? v3_norm(mat4_mul_dir(im, v3_scale(cam->fwd, -1.0f))) : mat4_mul_point(im, cam->pos);
    float scale = (v3_len(v3(m.m[0], m.m[1], m.m[2])) + v3_len(v3(m.m[4], m.m[5], m.m[6])) + v3_len(v3(m.m[8], m.m[9], m.m[10]))) / 3.0f;
    uint64_t dkey = rt_mesh_dkey(s, so);
    const HairGuideTable* gt = hair_runtime_guides(h->rt);
    uint64_t key = hfnv(1469598103934665603ull, &dkey, sizeof dkey);
    if (gt) key = hfnv(key, &gt->serial, sizeof gt->serial);
    key = hfnv(key, &h->revision, sizeof h->revision);
    key = hfnv(key, &h->lod, sizeof h->lod);
    key = hfnv(key, rows, sizeof rows);
    key = hfnv(key, &cl, sizeof cl);
    key = hfnv(key, &cam->ortho, sizeof cam->ortho);
    if (key == ob->hair_key && ob->hair_key) return false;
    ob->hair_key = key;
    HairRibbonJob* j = &g->hjob;
    memset(j, 0, sizeof *j);
    j->h = h;
    j->rest = rest;
    j->def_key = dkey;
    j->strands = ob->hair_strands;
    j->cam = cl;
    j->ortho = cam->ortho;
    j->lod_dist = RT_HAIR_LOD / (scale > 1e-6f ? scale : 1.0f);
    j->widen = ob->hair_widen;
    j->dst_corner = g->corner_base;
    g->hsurf = name_map_find(nm, c, so->name);
    g->hpending = true;
    g->deformed = true;
    make_dynamic(v, k);
    si->deformed++;
    return true;
}

// After every object synced: a pending hair reads its surface skinned by the engine on the GPU (hair_rt_record takes
// the positions then), else the surface's vertices on the CPU (deformed, or at rest).
static void hair_resolve(RtView* v, const Scene* s) {
    RtCpuScene* c = &v->c;
    for (int k = 0; k < c->obj_cap; k++) {
        RtObjGpu* g = &v->og[k];
        if (!g->hpending) continue;
        HairRibbonJob* j = &g->hjob;
        const RtObjGpu* sg = g->hsurf >= 0 ? &v->og[g->hsurf] : NULL;
        if (sg && sg->skin && !sg->cpu_corners) continue; // the engine's skinning (record)
        int sfi = hair_surface_object(s, j->h);
        j->def = sfi >= 0 ? hair_surface_def(s, j->h, &s->objects[sfi], NULL) : NULL;
    }
}

// The rain's block in place (a scene converted with it): the header every sync (the time, the levels, the settings),
// the rows of the map's cells an update changed (an object moved under the rain), and the scene time (the ripples,
// the running water and drops).
static int kget_i(const float* f, int at) {
    int v;
    memcpy(&v, &f[at], sizeof v);
    return v;
}

static void rain_sync(RtView* v, const Scene* s) {
    v->kd[KD_SCENE_TIME] = (float)(s->frame_current - 1) / (s->fps > 0.0f ? s->fps : 24.0f);
    int rb = kget_i(v->kd, KD_RAIN_DATA);
    const RainMap* m = s->rain.enabled && rb > 0 ? rain_map_peek(s) : NULL;
    RtCpuScene* c = &v->c;
    if (!m || (size_t)rb + (size_t)rain_block_floats(s) > c->nkf || kget_i(c->kf + rb, RAIN_MAP_W) != m->w) return;
    if (kget_i(c->kf + rb, RAIN_CELLS_AT) != rain_head_floats(s)) return; // the moving objects changed: converted again
    rain_kernel_header(s, c->kf + rb);
    rain_kernel_objects(s, c->kf + rb); // the moving objects' wetness and drops (rain_obj.h), every frame
    if (!v->up_rain) v->rain_y0 = INT32_MAX, v->rain_y1 = -1;
    v->up_rain = true;
    if (m->revision == v->rain_rev) return;
    int y0, y1;
    if (!rain_map_rows_since(s, v->rain_rev, &y0, &y1)) y0 = 0, y1 = m->h - 1;
    if (y0 <= y1) {
        rain_kernel_rows(s, c->kf + rb, y0, y1);
        if (y0 < v->rain_y0) v->rain_y0 = y0;
        if (y1 > v->rain_y1) v->rain_y1 = y1;
    }
    v->rain_rev = m->revision;
}

// A mesh object of the scene (i) at its slot k: shown or hidden, moved, deformed in place. False: the scene converts.
static bool mesh_sync(RtView* v, const Scene* s, int i, int k, RtSyncInfo* si, bool* hidden_changed) {
    RtObj* ob = &v->c.obj[k];
    RtObjGpu* g = &v->og[k];
    const Object* o = &s->objects[i];
    ob->present = true;
    ob->scene = i;
    bool renders = object_renders(o) && object_has_mesh(o);
    if (renders == ob->hidden) {
        ob->hidden = !renders;
        v->hidden_cpu[k] = ob->hidden;
        write_xf(v, k);
        write_instance(v, k);
        v->up_xf = v->up_tlas = true;
        *hidden_changed = *hidden_changed || ob->emissive;
        if (ob->hidden) si->removed++;
        else si->added++;
    }
    if (ob->hidden) return true;
    float rows[12];
    rt_rows_of(o, rows);
    bool moved = memcmp(rows, ob->cur, sizeof rows) != 0;
    uint64_t dkey = rt_mesh_dkey(s, o);
    bool deformed = dkey != ob->dkey;
    if (moved) {
        memcpy(ob->cur, rows, sizeof rows);
        g->moved = true;
        write_xf(v, k);
        write_object_record(v, k);
        if (!g->dyn) write_instance(v, k);
        v->up_xf = v->up_kf_objs = v->up_tlas = true;
        si->moved++;
    }
    if (deformed) {
        ob->dkey = dkey;
        if (skinnable(v, s, i, ob) && table_room(v, k, s, i, &s->meshes[o->mesh]) && skin_prepare(v, s, i, k)) {
            g->cpu_corners = false;
        } else { // the corners from the CPU (cloth, caches, modifiers, an edit)
            const Mesh* m = object_eval_mesh(s, o);
            if (!m || m->rvert_count != m->loop_count || !table_room(v, k, s, i, m) || m->loop_count != ob->ncorners ||
                rt_mesh_topology(m) != ob->topo) {
                return !sync_why(__LINE__);
            }
            if (v->stage_used + m->loop_count > v->stage_cap) {
                uint32_t cap = v->stage_cap ? v->stage_cap : 65536;
                while (cap < v->stage_used + m->loop_count) cap *= 2;
                MeshVertex* st = realloc(v->stage, sizeof *st * cap);
                if (!st) {
                    return !sync_why(__LINE__);
                }
                v->stage = st;
                v->stage_cap = cap;
            }
            v->stage_at[k] = v->stage_used;
            memcpy(v->stage + v->stage_used, m->rverts, sizeof(MeshVertex) * m->loop_count);
            v->stage_used += m->loop_count;
            g->cpu_corners = true;
        }
        g->deformed = true;
        make_dynamic(v, k);
        si->deformed++;
    }
    return true;
}

static bool view_sync(RtView* v, const Scene* s, const RenderCamera* cam, RtSyncInfo* info, char* err, size_t err_cap);

bool rt_view_sync(RtView* v, const Scene* s, const RenderCamera* cam, RtSyncInfo* info, char* err, size_t err_cap) {
    int plain = rt_conv_plain;
    rt_conv_plain = v->plain; // the structure is compared as this view converts it (RtView.plain)
    bool ok = view_sync(v, s, cam, info, err, err_cap);
    rt_conv_plain = plain;
    return ok;
}

static bool view_sync(RtView* v, const Scene* s, const RenderCamera* cam, RtSyncInfo* info, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    RtSyncInfo si;
    memset(&si, 0, sizeof si);
    if (s->rain.enabled) rain_map_get_live((Scene*)s); // what moved under the rain (a big change: made on a worker meanwhile)
    g_sync_why_line = 0;
    bool had_scene = v->has_scene;
    bool rebuild = !v->has_scene;
    if (!rebuild && v->kinds_cap < s->object_count) {
        free(v->kinds);
        v->kinds_cap = s->object_count + 64;
        v->kinds = malloc(sizeof(int) * (size_t)v->kinds_cap);
    }
    if (!rebuild && !v->kinds) rebuild = sync_why(__LINE__);
    if (!rebuild) {
        rt_object_kinds(s, v->kinds);
        rebuild = rt_structure_hash(s, v->kinds) != v->struct_hash && sync_why(__LINE__);
    }
    double t_hash = tl_time_seconds();
    NameMap nm = { NULL, 0 };
    RtCpuScene* c = &v->c;
    if (!rebuild && !name_map_build(&nm, c)) rebuild = sync_why(__LINE__);
    bool hidden_changed = false;
    int added[64], nadded = 0;
    if (!rebuild) {
        for (int k = 0; k < c->obj_cap; k++) c->obj[k].present = false;
        for (int i = 0; i < s->object_count && !rebuild; i++) {
            int kind = v->kinds[i];
            const Object* o = &s->objects[i];
            if (kind == RTO_OTHER || kind == RTO_STATIC) continue;
            int k = name_map_find(&nm, c, o->name);
            if (kind == RTO_LIGHT) {
                if (k >= 0) c->obj[k].present = true;
                continue;
            }
            if (kind == RTO_HAIR) { // strands: a level of their own, ribbons from the GPU
                if (k < 0 || c->obj[k].kind != RTO_HAIR || c->obj[k].look != rt_object_look(s, i)) {
                    rebuild = sync_why(__LINE__);
                    break;
                }
                if (object_renders(o) && c->obj[k].count == 0) { // shown again: its strands were not converted
                    rebuild = sync_why(__LINE__);
                    break;
                }
                hair_sync(v, s, i, k, &nm, cam, &si, &hidden_changed);
                continue;
            }
            if (k < 0) { // a new mesh object
                if (nadded < 64) added[nadded++] = i;
                else rebuild = sync_why(__LINE__);
                continue;
            }
            RtObj* ob = &c->obj[k];
            if ((ob->kind != RTO_MESH || ob->look != rt_object_look(s, i)) && !revive(v, s, i, k, NULL)) { // other materials, color: convert
                rebuild = sync_why(__LINE__);
                break;
            }
            ob->present = true;
            ob->scene = i;
            bool renders = object_renders(o) && object_has_mesh(o);
            const Mesh* em = renders && ob->count == 0 ? object_eval_mesh(s, o) : NULL;
            if (renders && ob->count == 0 && em && em->rindex_count >= 3) { // shown again (or first shown): its triangles now
                if (nadded < 64) added[nadded++] = i;
                else rebuild = sync_why(__LINE__);
                continue;
            }
            if (!mesh_sync(v, s, i, k, &si, &hidden_changed)) {
                rebuild = true;
                break;
            }
        }
    }
    // objects gone: hidden (their kernel slots stay)
    for (int k = 0; !rebuild && k < c->obj_cap; k++) {
        RtObj* ob = &c->obj[k];
        if ((ob->kind != RTO_MESH && ob->kind != RTO_HAIR) || ob->present || !ob->name[0] || ob->hidden) continue;
        ob->hidden = true;
        v->hidden_cpu[k] = true;
        write_xf(v, k);
        write_instance(v, k);
        v->up_xf = v->up_tlas = true;
        hidden_changed = hidden_changed || ob->emissive;
        si.removed++;
    }
    // new objects: triangles in the room left, or a conversion
    for (int a = 0; !rebuild && a < nadded; a++) {
        int i = added[a];
        int k = name_map_find(&nm, c, s->objects[i].name);
        const Object* no = &s->objects[i];
        const Mesh* nem = k < 0 && no->type == OBJ_MESH && no->mesh >= 0 && no->mesh < s->mesh_cap ? object_eval_mesh(s, no) : NULL;
        if (nem) { // a deleted object's room first (the same look and topology: revive), so the room left lasts
            uint64_t topo[2] = { rt_mesh_topology(nem), rt_mesh_topology(&s->meshes[no->mesh]) };
            uint64_t rest = rt_object_look_rest(s, i);
            for (int q = 0; q < c->obj_cap && k < 0; q++) {
                const RtObj* d = &c->obj[q];
                if (d->kind == RTO_MESH && !d->present && d->hidden && d->name[0] && d->look_rest == rest && d->topo == topo[0] &&
                    revive(v, s, i, q, topo))
                    k = q;
            }
            if (k >= 0) {
                if (!mesh_sync(v, s, i, k, &si, &hidden_changed)) rebuild = true;
                continue;
            }
        }
        if (k < 0)
            for (int q = c->nobj; q < c->obj_cap && k < 0; q++)
                if (!c->obj[q].name[0] && c->obj[q].kind == RTO_OTHER) k = q;
        if (k < 0 || !add_object(v, s, i, k)) rebuild = sync_why(__LINE__);
        else si.added++;
    }
    if (!rebuild) hair_resolve(v, s);
    double t_objs = tl_time_seconds();
    // lights
    if (!rebuild) {
        bool changed = false;
        if (!rt_lights_update(s, c, v->kd, &changed)) rebuild = sync_why(__LINE__);
        else if (changed || hidden_changed) {
            rt_lights_cdf(c, v->hidden_cpu);
            build_light_grid(v);
            v->up_kf_lights = true;
            v->lights_changed = true;
            si.lights++;
        }
    }
    if (!rebuild) rain_sync(v, s);
    double t_lights = tl_time_seconds();
    if (getenv("TLENDER_RT_SYNC_PROFILE"))
        printf("  [rt_view_sync: hash %.2f ms, objetos %.2f ms, luzes %.2f ms]\n", (t_hash - t0) * 1e3, (t_objs - t_hash) * 1e3,
               (t_lights - t_objs) * 1e3);
    free(nm.slot);
    bool ok = true;
    int why = rebuild ? g_sync_why_line : 0;
    if (rebuild) {
        ok = rt_view_set_scene(v, s, cam, err, err_cap);
        si.rebuilt = true;
    }
    si.ms = (tl_time_seconds() - t0) * 1000.0;
    if (si.rebuilt && had_scene && si.ms > 200.0) // a pause on the calling thread (the UI's): why and how long
        tl_log(TL_LOG_WARN, "vista RT: cena convertida de novo em %.0f ms (%u triângulos, %d objetos; motivo: linha %d de rt_dynamic.c)",
               si.ms, v->st.triangles, s->object_count, why);
    v->st.sync = si;
    if (si.rebuilt) v->st.conversions++;
    if (info) *info = si;
    return ok;
}

// ---------------------------------------------------------------------------
// A frame's part
// ---------------------------------------------------------------------------

static void copy_range(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, VkDeviceSize off, VkDeviceSize size) {
    if (!size) return;
    VkBufferCopy r = { off, off, size };
    vkCmdCopyBuffer(cmd, src, dst, 1, &r);
}

void rt_scene_record(VkCommandBuffer cmd, RtView* v, int slot) {
    if (!v->has_scene) return;
    RtCpuScene* c = &v->c;
    RtDev* r = v->dev;
    int oc = c->obj_cap;
    // the ranges of this frame: triangles (rigid moves from the converted ones, deformed or moved dynamic objects from
    // their corners), then the clusters of every changed object
    uint32_t* ranges = malloc(sizeof(uint32_t) * (RANGE_HEADER + RANGE_WORDS * 4 * (size_t)(oc + 4)));
    uint32_t ntr = 0, ncr = 0, tthreads = 0, cthreads = 0;
    bool any_change = false;
    for (int k = 0; ranges && k < oc; k++) {
        RtObjGpu* g = &v->og[k];
        const RtObj* ob = &c->obj[k];
        if (!(g->moved || g->deformed) || ob->count == 0) continue;
        any_change = true;
        uint32_t* e = ranges + RANGE_HEADER + RANGE_WORDS * ntr++;
        e[0] = tthreads, e[1] = ob->first, e[2] = ob->count, e[3] = g->dyn ? 1u : 0u, e[4] = (uint32_t)k;
        e[5] = g->dyn_base, e[6] = e[7] = 0;
        tthreads += ob->count;
        if (ob->lod_count && (!g->dyn || ob->lod_src)) { // its coarse triangles (rt_lod.c): moved or deformed alike
            e = ranges + RANGE_HEADER + RANGE_WORDS * ntr++;
            e[0] = tthreads, e[1] = ob->lod_first, e[2] = ob->lod_count, e[3] = g->dyn ? 1u : 0u, e[4] = (uint32_t)k;
            e[5] = g->dyn_base + ob->count, e[6] = e[7] = 0;
            tthreads += ob->lod_count;
        }
    }
    uint32_t cbase = RANGE_HEADER + RANGE_WORDS * ntr;
    for (int k = 0; ranges && k < oc; k++) {
        RtObjGpu* g = &v->og[k];
        const RtObj* ob = &c->obj[k];
        if (!(g->moved || g->deformed) || ob->cl_count == 0) continue;
        uint32_t* e = ranges + cbase + RANGE_WORDS * ncr++;
        e[0] = cthreads, e[1] = ob->cl_first, e[2] = ob->cl_count, e[3] = 2u, e[4] = (uint32_t)k;
        e[5] = e[6] = e[7] = 0;
        cthreads += ob->cl_count;
    }
    // what goes through the ring
    VkDeviceSize need = 0;
    if (v->up_kf_lights) need += sizeof(float) * ((size_t)c->nlights * KL_SIZE + c->nlights + 1) + 16;
    if (v->up_kf_objs) need += sizeof(float) * (size_t)oc * KOBJ_SIZE + 16;
    if (v->up_kf_mats) need += sizeof(float) * (size_t)c->mat_cap * KMAT_SIZE + 16;
    if (v->up_rtmat) need += sizeof(float) * (size_t)c->mat_cap * RTMAT_SIZE + 16;
    if (v->up_xf) need += sizeof(float) * (size_t)oc * RT_XF + 16;
    if (v->up_lgrid) need += sizeof(uint32_t) * v->lgrid_words + 16;
    int rb = v->up_rain ? kget_i(v->kd, KD_RAIN_DATA) : 0, rw = rb > 0 ? kget_i(c->kf + rb, RAIN_MAP_W) : 0;
    size_t rain_rows = rb > 0 && v->rain_y1 >= v->rain_y0 ? (size_t)(v->rain_y1 - v->rain_y0 + 1) * (size_t)rw * RAIN_CELL_WORDS : 0;
    int rhead = rb > 0 ? kget_i(c->kf + rb, RAIN_CELLS_AT) : 0; // the header and the moving objects' section
    if (rb > 0) need += sizeof(float) * ((size_t)rhead + rain_rows) + 32;
    if (v->up_tlas) need += sizeof(VkAccelerationStructureInstanceKHR) * v->inst_cap + sizeof(uint32_t) * v->geo_cap + 32;
    uint32_t nnew = v->new_tri_end - v->new_tri_first;
    need += (VkDeviceSize)nnew * sizeof(float) * (9 + RENDER_TRI_ATTR) + 32;
    need += (VkDeviceSize)(v->new_cl_end - v->new_cl_first) * 32 + 16;
    need += (VkDeviceSize)(v->new_dyn_end - v->new_dyn_first) * 16 + 16;
    need += (VkDeviceSize)v->stage_used * sizeof(MeshVertex) + 16;
    need += sizeof(uint32_t) * (cbase + RANGE_WORDS * ncr) + 16;
    need += rt_vt_upload_size(v);
    if (!ring_reserve(v, slot, need)) {
        free(ranges);
        return;
    }
    if (v->up_kf_lights)
        ring_copy(cmd, v, slot, v->kf.buf, sizeof(float) * c->light_off, c->kf + c->light_off,
                  sizeof(float) * ((size_t)c->nlights * KL_SIZE + c->nlights + 1));
    if (v->up_kf_objs)
        ring_copy(cmd, v, slot, v->kf.buf, sizeof(float) * c->obj_off, c->kf + c->obj_off, sizeof(float) * (size_t)oc * KOBJ_SIZE);
    if (v->up_kf_mats)
        ring_copy(cmd, v, slot, v->kf.buf, sizeof(float) * c->mat_off, c->kf + c->mat_off,
                  sizeof(float) * (size_t)c->mat_cap * KMAT_SIZE);
    if (v->up_rtmat) ring_copy(cmd, v, slot, v->rtmat.buf, 0, c->rtmat, sizeof(float) * (size_t)c->mat_cap * RTMAT_SIZE);
    if (v->up_xf) ring_copy(cmd, v, slot, v->xform.buf, 0, v->xf, sizeof(float) * (size_t)oc * RT_XF);
    if (v->up_lgrid && v->lgrid_cpu) ring_copy(cmd, v, slot, v->lgrid.buf, 0, v->lgrid_cpu, sizeof(uint32_t) * v->lgrid_words);
    if (rb > 0) { // the rain's header, the rows of its map an update changed
        ring_copy(cmd, v, slot, v->kf.buf, sizeof(float) * (size_t)rb, c->kf + rb, sizeof(float) * (size_t)rhead);
        size_t at = (size_t)rb + (size_t)rhead + (size_t)(rain_rows ? v->rain_y0 : 0) * (size_t)rw * RAIN_CELL_WORDS;
        if (rain_rows) ring_copy(cmd, v, slot, v->kf.buf, sizeof(float) * at, c->kf + at, sizeof(float) * rain_rows);
    }
    if (nnew) { // triangles of objects added: current, as converted, previous
        VkDeviceSize off = (VkDeviceSize)v->new_tri_first;
        ring_copy(cmd, v, slot, v->verts.buf, off * 36, c->verts + off * 9, (VkDeviceSize)nnew * 36);
        VkDeviceSize at;
        void* p = rt_ring_alloc(v, slot, (VkDeviceSize)nnew * 36, &at);
        if (p) {
            memcpy(p, c->verts + off * 9, (size_t)nnew * 36);
            VkBufferCopy rg[2] = { { at, off * 36, (VkDeviceSize)nnew * 36 }, { at, off * 36, (VkDeviceSize)nnew * 36 } };
            vkCmdCopyBuffer(cmd, v->ring[slot].buf, v->verts0.buf, 1, &rg[0]);
            vkCmdCopyBuffer(cmd, v->ring[slot].buf, v->vprev.buf, 1, &rg[1]);
        }
        VkDeviceSize ab = sizeof(float) * RENDER_TRI_ATTR;
        p = rt_ring_alloc(v, slot, (VkDeviceSize)nnew * ab, &at);
        if (p) {
            memcpy(p, c->attr + off * RENDER_TRI_ATTR, (size_t)nnew * ab);
            VkBufferCopy rg = { at, off * ab, (VkDeviceSize)nnew * ab };
            vkCmdCopyBuffer(cmd, v->ring[slot].buf, v->attr.buf, 1, &rg);
            vkCmdCopyBuffer(cmd, v->ring[slot].buf, v->attr0.buf, 1, &rg);
        }
    }
    if (v->new_cl_end > v->new_cl_first)
        ring_copy(cmd, v, slot, v->clusters.buf, (VkDeviceSize)v->new_cl_first * 32, c->clusters + (size_t)v->new_cl_first * 8,
                  (VkDeviceSize)(v->new_cl_end - v->new_cl_first) * 32);
    if (v->new_dyn_end > v->new_dyn_first) { // triangle tables of objects that got corners
        uint32_t n = v->new_dyn_end - v->new_dyn_first;
        VkDeviceSize at;
        uint32_t* p = rt_ring_alloc(v, slot, (VkDeviceSize)n * 16, &at);
        if (p) {
            memset(p, 0, (size_t)n * 16);
            for (int k = 0; k < oc; k++) {
                const RtObjGpu* g = &v->og[k];
                const RtObj* ob = &c->obj[k];
                if (g->dyn_base == UINT32_MAX || !ob->corners || g->dyn_base + dyn_count(ob) <= v->new_dyn_first ||
                    g->dyn_base >= v->new_dyn_end)
                    continue;
                for (uint32_t j = 0; j < dyn_count(ob); j++) {
                    uint32_t at_e = g->dyn_base + j;
                    if (at_e < v->new_dyn_first || at_e >= v->new_dyn_end) continue;
                    dyn_entry(ob, g, j, p + (size_t)(at_e - v->new_dyn_first) * 4);
                }
            }
            VkBufferCopy rg = { at, (VkDeviceSize)v->new_dyn_first * 16, (VkDeviceSize)n * 16 };
            vkCmdCopyBuffer(cmd, v->ring[slot].buf, v->dyn.buf, 1, &rg);
        }
    }
    for (int k = 0; k < oc && v->stage_used; k++) { // corners from the CPU
        const RtObjGpu* g = &v->og[k];
        if (!g->cpu_corners || !g->deformed || g->corner_base == UINT32_MAX) continue;
        ring_copy(cmd, v, slot, v->corners.buf, (VkDeviceSize)g->corner_base * sizeof(MeshVertex), v->stage + v->stage_at[k],
                  (VkDeviceSize)c->obj[k].ncorners * sizeof(MeshVertex));
    }
    if (ntr || ncr) {
        ranges[0] = ntr, ranges[1] = tthreads, ranges[2] = ncr, ranges[3] = cthreads;
        ring_copy(cmd, v, slot, v->ranges.buf, 0, ranges, sizeof(uint32_t) * (cbase + RANGE_WORDS * ncr));
    }
    rt_vt_record_uploads(cmd, v, slot);
    rt_barrier_all(cmd);
    // the previous triangles of the objects changed now or last frame (motion vectors), before they change
    for (int k = 0; k < oc; k++) {
        RtObjGpu* g = &v->og[k];
        const RtObj* ob = &c->obj[k];
        if (!(g->moved || g->deformed || g->changed_last) || ob->count == 0) continue;
        copy_range(cmd, v->verts.buf, v->vprev.buf, (VkDeviceSize)ob->first * 36, (VkDeviceSize)ob->count * 36);
        copy_range(cmd, v->verts.buf, v->vprev.buf, (VkDeviceSize)ob->lod_first * 36, (VkDeviceSize)ob->lod_count * 36);
    }
    // the GPU skinning of the deformed objects, then their corners into the corner buffer
    bool skinned = false;
    for (int k = 0; k < oc; k++) {
        RtObjGpu* g = &v->og[k];
        if (!g->deformed || g->cpu_corners || !g->skin || g->corner_base == UINT32_MAX) continue;
        ObjCpu* o = objcpu(k);
        skin_gpu_record(&v->skin, g->skin, cmd, (uint32_t)slot, o && o->nmats ? (const float(*)[12])o->mats : NULL,
                        o ? o->shape_w : NULL, true, false);
        VkBufferCopy rg = { 0, (VkDeviceSize)g->corner_base * sizeof(MeshVertex), (VkDeviceSize)c->obj[k].ncorners * sizeof(MeshVertex) };
        vkCmdCopyBuffer(cmd, skin_gpu_vertices(g->skin), v->corners.buf, 1, &rg);
        skinned = true;
    }
    // the hair's strands and ribbons (RTO_HAIR) into their corners, after the skinning of their surfaces
    bool hairs = false;
    for (int k = 0; k < oc; k++) {
        RtObjGpu* g = &v->og[k];
        if (!g->hpending) continue;
        g->hpending = false;
        if (!v->hair_ok) continue;
        if (!hairs && skinned) rt_barrier_all(cmd);
        HairRibbonJob j = g->hjob;
        const RtObjGpu* sg = g->hsurf >= 0 ? &v->og[g->hsurf] : NULL;
        if (!j.def && sg && sg->skin) j.def_buf = skin_gpu_positions(sg->skin);
        j.dst = v->corners.buf;
        hair_rt_record(&v->hair, cmd, (uint32_t)slot, &j);
        hairs = true;
    }
    if (v->hair_ok) hair_device_collect(&v->hair, 3);
    if (skinned || hairs || ntr) rt_barrier_all(cmd);
    if (ntr) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r->layout, 0, 1, &v->set[slot], 0, NULL);
        RtPush p = rt_push_of(0, (int)ntr, RANGE_HEADER);
        p.b[0] = 0.0f;
        p.a[3] = (int32_t)tthreads;
        rt_dispatch(cmd, r, r->dyn, &p, (tthreads + 63) / 64, 1);
        rt_barrier_all(cmd);
    }
    if (ncr) {
        RtPush p = rt_push_of(1, (int)ncr, (int)cbase);
        p.a[3] = (int32_t)cthreads;
        rt_dispatch(cmd, r, r->dyn, &p, (cthreads + 63) / 64, 1);
        rt_barrier_all(cmd);
    }
    // levels: the deformed ones refitted (built again every 32 refits and once they stop), new ones built
    bool levels = false;
    for (int i = 0; i < v->nlv; i++) {
        RtLevel* l = &v->lv[i];
        if (l->obj < 0) continue;
        RtObjGpu* g = &v->og[l->obj];
        if (g->deformed || (g->dyn && g->moved)) {
            if (!l->build) {
                if (l->refits >= 32) l->build = true;
                else l->refit = true;
            }
            l->still = 0;
        } else if (l->from_verts && l->refits > 0 && ++l->still >= 2) {
            l->build = true; // still again: a full build restores the level's quality
        }
        levels = levels || l->build || l->refit;
    }
    if (levels) {
        record_levels(cmd, v);
        v->up_tlas = true;
        for (int k = 0; k < oc; k++) write_instance(v, k); // the level's address stays; a build keeps it too
    }
    if (v->up_tlas) {
        if (levels) { // the instances again (a level built in place keeps its address, but write them for new ones)
            VkDeviceSize at;
            void* p = rt_ring_alloc(v, slot, sizeof(VkAccelerationStructureInstanceKHR) * v->ninst, &at);
            if (p) {
                memcpy(p, v->inst, sizeof(VkAccelerationStructureInstanceKHR) * v->ninst);
                VkBufferCopy rg = { at, 0, sizeof(VkAccelerationStructureInstanceKHR) * v->ninst };
                vkCmdCopyBuffer(cmd, v->ring[slot].buf, v->instances.buf, 1, &rg);
            }
        } else {
            ring_copy(cmd, v, slot, v->instances.buf, 0, v->inst, sizeof(VkAccelerationStructureInstanceKHR) * v->ninst);
        }
        ring_copy(cmd, v, slot, v->geofirst.buf, 0, v->geofirst_cpu, sizeof(uint32_t) * v->ngeo);
        rt_barrier_all(cmd);
        record_tlas(cmd, v);
    }
    // bookkeeping
    for (int k = 0; k < oc; k++) {
        RtObjGpu* g = &v->og[k];
        g->changed_last = g->moved || g->deformed;
        g->moved = g->deformed = g->cpu_corners = false;
    }
    (void)any_change;
    v->up_kf_lights = v->up_kf_objs = v->up_kf_mats = v->up_xf = v->up_tlas = v->up_rtmat = v->up_lgrid = v->up_rain = false;
    v->new_tri_first = v->new_tri_end = 0;
    v->new_cl_first = v->new_cl_end = 0;
    v->new_dyn_first = v->new_dyn_end = 0;
    v->stage_used = 0;
    v->nclusters = c->nclusters;
    free(ranges);
}

bool rt_scene_changing(const RtView* v) {
    if (!v->has_scene) return false;
    if (v->lights_changed || v->up_tlas || v->new_tri_end > v->new_tri_first) return true;
    for (int k = 0; k < v->c.obj_cap; k++)
        if (v->og[k].moved || v->og[k].deformed || v->og[k].changed_last) return true;
    return false;
}

// Moves the scene of one view into another and back (rt_engine.h, rt_view_swap_scene): everything a scene keeps on the
// CPU and the GPU lies between has_scene and vt in RtView (buffers, levels, instances, the skinning, the virtual
// textures, the frames' leftovers), so the swap is a swap of that range, with the radiance cache and the frame clock it
// counts by. Both views' frames are waited for; their images and histories stay theirs.
void rt_view_swap_scene(RtView* a, RtView* b) {
    if (!a || !b || a == b) return;
    rt_view_wait(a);
    rt_view_wait(b);
    size_t lo = offsetof(RtView, has_scene), hi = offsetof(RtView, vt) + sizeof(a->vt);
    unsigned char* tmp = malloc(hi - lo);
    if (!tmp) return;
    memcpy(tmp, (unsigned char*)a + lo, hi - lo);
    memcpy((unsigned char*)a + lo, (unsigned char*)b + lo, hi - lo);
    memcpy((unsigned char*)b + lo, tmp, hi - lo);
    free(tmp);
    RtBuf rc = a->rcache;
    a->rcache = b->rcache;
    b->rcache = rc;
    uint64_t f = a->frame;
    a->frame = b->frame;
    b->frame = f;
    RtView* v2[2] = { a, b };
    for (int i = 0; i < 2; i++) {
        RtView* v = v2[i];
        v->sets_written = false;
        v->have_prev = false;
        v->scene_frames = 0;
        v->scene_new = false;
        v->static_frames = 0;
        v->since_change = 0;
        v->qp_valid = 0;
    }
}
