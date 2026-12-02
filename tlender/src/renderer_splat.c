// Gaussian splats in the viewport (renderer_splat.h).
#include "renderer_splat.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_attr.h"
#include "renderer_internal.h"
#include "scene.h"

static const uint32_t splat_vert_spv[] =
#include "splat.vert.inc"
    ;
static const uint32_t splat_frag_spv[] =
#include "splat.frag.inc"
    ;

#define SPLAT_VIEWS 8

typedef struct SplatPush {
    float viewproj[16];
    float size[4];
} SplatPush;

typedef struct SplatView {
    GpuBuffer order[TL_FRAMES_IN_FLIGHT];
    void* order_map[TL_FRAMES_IN_FLIGHT];
    uint32_t order_cap[TL_FRAMES_IN_FLIGHT];
    VkDescriptorSet set[TL_FRAMES_IN_FLIGHT];
    uint64_t sorted[TL_FRAMES_IN_FLIGHT]; // the view and data the order holds
    VkBuffer set_data[TL_FRAMES_IN_FLIGHT], set_order[TL_FRAMES_IN_FLIGHT]; // what the set points at
} SplatView;

struct SplatRenderer {
    VkDescriptorSetLayout set_layout;
    VkDescriptorPool pool;
    VkPipelineLayout layout;
    VkPipeline pipe;
    GpuBuffer data;
    uint32_t count;
    uint64_t key;
    float* centers; // xyz per splat (the sort)
    uint32_t cap;
    uint16_t* tmp;
    SplatView views[SPLAT_VIEWS];
};

SplatRenderer* splat_renderer_create(VkCtx* ctx) {
    SplatRenderer* sr = calloc(1, sizeof *sr);
    if (!sr) return NULL;
    VkDescriptorSetLayoutBinding b[2] = {
        { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL },
    };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 2;
    li.pBindings = b;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * SPLAT_VIEWS * TL_FRAMES_IN_FLIGHT };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.maxSets = SPLAT_VIEWS * TL_FRAMES_IN_FLIGHT;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &ps;
    VkPushConstantRange pc = { VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SplatPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pc;
    if (vkCreateDescriptorSetLayout(ctx->device, &li, NULL, &sr->set_layout) != VK_SUCCESS ||
        vkCreateDescriptorPool(ctx->device, &pi, NULL, &sr->pool) != VK_SUCCESS) {
        splat_renderer_destroy(sr, ctx);
        return NULL;
    }
    pli.pSetLayouts = &sr->set_layout;
    if (vkCreatePipelineLayout(ctx->device, &pli, NULL, &sr->layout) != VK_SUCCESS) {
        splat_renderer_destroy(sr, ctx);
        return NULL;
    }
    VkDescriptorSetLayout layouts[SPLAT_VIEWS * TL_FRAMES_IN_FLIGHT];
    for (int i = 0; i < SPLAT_VIEWS * TL_FRAMES_IN_FLIGHT; i++) layouts[i] = sr->set_layout;
    VkDescriptorSet sets[SPLAT_VIEWS * TL_FRAMES_IN_FLIGHT];
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = sr->pool;
    ai.descriptorSetCount = SPLAT_VIEWS * TL_FRAMES_IN_FLIGHT;
    ai.pSetLayouts = layouts;
    if (vkAllocateDescriptorSets(ctx->device, &ai, sets) != VK_SUCCESS) {
        splat_renderer_destroy(sr, ctx);
        return NULL;
    }
    for (int v = 0; v < SPLAT_VIEWS; v++)
        for (int f = 0; f < TL_FRAMES_IN_FLIGHT; f++) sr->views[v].set[f] = sets[v * TL_FRAMES_IN_FLIGHT + f];
    PipelineDesc d;
    memset(&d, 0, sizeof d);
    d.vs = splat_vert_spv;
    d.vs_size = sizeof splat_vert_spv;
    d.fs = splat_frag_spv;
    d.fs_size = sizeof splat_frag_spv;
    d.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    d.no_vertex_input = true;
    d.blend = true; // back to front, over what is behind; depth tested against the meshes, not written
    sr->pipe = rnd_make_pipeline(ctx, sr->layout, &d);
    return sr;
}

void splat_renderer_destroy(SplatRenderer* sr, VkCtx* ctx) {
    if (!sr) return;
    vkDeviceWaitIdle(ctx->device);
    for (int v = 0; v < SPLAT_VIEWS; v++)
        for (int f = 0; f < TL_FRAMES_IN_FLIGHT; f++)
            if (sr->views[v].order[f].buffer) {
                vkUnmapMemory(ctx->device, sr->views[v].order[f].memory);
                gpu_buffer_destroy(ctx, &sr->views[v].order[f]);
            }
    if (sr->data.buffer) gpu_buffer_destroy(ctx, &sr->data);
    if (sr->pipe) vkDestroyPipeline(ctx->device, sr->pipe, NULL);
    if (sr->layout) vkDestroyPipelineLayout(ctx->device, sr->layout, NULL);
    if (sr->pool) vkDestroyDescriptorPool(ctx->device, sr->pool, NULL);
    if (sr->set_layout) vkDestroyDescriptorSetLayout(ctx->device, sr->set_layout, NULL);
    free(sr->centers);
    free(sr->tmp);
    free(sr);
}

void splat_record(mat4 world, vec3 p, const float* q, const float* scale, float size, const float* rgba, float* o) {
    float w = q[0], x = q[1], y = q[2], z = q[3];
    // the rotation's columns (the splat's axes), scaled, then through the object's matrix
    float R[3][3] = { { 1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y) },
                      { 2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x) },
                      { 2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y) } };
    vec3 c = mat4_mul_point(world, p);
    o[0] = c.x, o[1] = c.y, o[2] = c.z, o[3] = rgba[3];
    for (int k = 0; k < 3; k++) {
        vec3 a = v3(R[k][0] * scale[k] * size, R[k][1] * scale[k] * size, R[k][2] * scale[k] * size);
        vec3 wa = mat4_mul_dir(world, a);
        o[4 + k * 4] = wa.x, o[5 + k * 4] = wa.y, o[6 + k * 4] = wa.z, o[7 + k * 4] = rgba[k];
    }
}

static bool shows_splats(const Scene* s, const Object* o) {
    if (!o->show_splats || !o->visible || o->type != OBJ_MESH || o->mesh < 0) return false;
    const Mesh* m = &s->meshes[o->mesh];
    return m->vert_count > 0 && mesh_attr_find(m, "splat_color") && mesh_attr_find(m, "splat_scale") &&
           mesh_attr_find(m, "splat_rot");
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

uint32_t splat_renderer_prepare(SplatRenderer* sr, Renderer* r, VkCtx* ctx, const Scene* s) {
    if (!sr || !sr->pipe) return 0;
    uint64_t key = 1469598103934665603ull;
    uint64_t total = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!shows_splats(s, o)) continue;
        const Mesh* m = &s->meshes[o->mesh];
        mat4 w = object_matrix(o);
        key = fnv(key, &i, sizeof i);
        key = fnv(key, w.m, sizeof w.m);
        key = fnv(key, &m->revision, sizeof m->revision);
        key = fnv(key, &o->splat_scale, sizeof o->splat_scale);
        const char* names[3] = { "splat_color", "splat_scale", "splat_rot" };
        for (int k = 0; k < 3; k++) key = fnv(key, &mesh_attr_find(m, names[k])->revision, sizeof(uint64_t));
        total += m->vert_count;
    }
    if (total > 50000000) total = 50000000;
    if (key == sr->key && (uint32_t)total == sr->count) return sr->count;
    sr->key = key;
    sr->count = 0;
    if (!total) return 0;
    if (total > sr->cap) {
        float* nc = realloc(sr->centers, sizeof(float) * 3 * (size_t)total);
        uint16_t* nt = realloc(sr->tmp, sizeof(uint16_t) * (size_t)total);
        if (nc) sr->centers = nc;
        if (nt) sr->tmp = nt;
        if (!nc || !nt) return 0;
        sr->cap = (uint32_t)total;
    }
    float* rec = malloc(sizeof(float) * 16 * (size_t)total);
    if (!rec) return 0;
    uint32_t n = 0;
    for (int i = 0; i < s->object_count && n < total; i++) {
        const Object* o = &s->objects[i];
        if (!shows_splats(s, o)) continue;
        const Mesh* m = &s->meshes[o->mesh];
        const float* col = mesh_attr_find(m, "splat_color")->data;
        const MeshAttr* sca = mesh_attr_find(m, "splat_scale");
        const float* rot = mesh_attr_find(m, "splat_rot")->data;
        mat4 w = object_matrix(o);
        float size = o->splat_scale > 0.0f ? o->splat_scale : 1.0f;
        for (uint32_t v = 0; v < m->vert_count && n < total; v++, n++) {
            float rgba[4] = { col[v * 4], col[v * 4 + 1], col[v * 4 + 2], col[v * 4 + 3] };
            splat_record(w, m->co[v], rot + v * 4, sca->data + v * 3, size, rgba, rec + (size_t)n * 16);
            memcpy(sr->centers + (size_t)n * 3, rec + (size_t)n * 16, sizeof(float) * 3);
        }
    }
    VkDeviceSize bytes = sizeof(float) * 16 * (VkDeviceSize)n;
    bool ok = rnd_device_buffer_min(r, ctx, &sr->data, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
              rnd_upload_data(r, ctx, sr->data.buffer, 0, rec, bytes);
    free(rec);
    sr->count = ok ? n : 0;
    for (int v = 0; v < SPLAT_VIEWS; v++) // every view sorts again
        for (int f = 0; f < TL_FRAMES_IN_FLIGHT; f++) sr->views[v].sorted[f] = 0;
    return sr->count;
}

void splat_sort(const float* c, uint32_t n, vec3 eye, vec3 fwd, uint16_t* tmp, uint32_t* out) {
    if (!n) return;
    float lo = 1e30f, hi = -1e30f;
    for (uint32_t i = 0; i < n; i++) {
        float d = (c[i * 3] - eye.x) * fwd.x + (c[i * 3 + 1] - eye.y) * fwd.y + (c[i * 3 + 2] - eye.z) * fwd.z;
        lo = fminf(lo, d), hi = fmaxf(hi, d);
    }
    float k = hi > lo ? 65535.0f / (hi - lo) : 0.0f;
    static uint32_t hist[65536];
    memset(hist, 0, sizeof hist);
    for (uint32_t i = 0; i < n; i++) {
        float d = (c[i * 3] - eye.x) * fwd.x + (c[i * 3 + 1] - eye.y) * fwd.y + (c[i * 3 + 2] - eye.z) * fwd.z;
        uint16_t q = (uint16_t)(65535 - (int)((d - lo) * k)); // far first: the largest depth gets the smallest key
        tmp[i] = q;
        hist[q]++;
    }
    uint32_t sum = 0;
    for (int b = 0; b < 65536; b++) {
        uint32_t h = hist[b];
        hist[b] = sum;
        sum += h;
    }
    for (uint32_t i = 0; i < n; i++) out[hist[tmp[i]]++] = i;
}

static bool order_buffer(VkCtx* ctx, SplatView* sv, int f, uint32_t n) {
    if (sv->order_cap[f] >= n && sv->order[f].buffer) return true;
    if (sv->order[f].buffer) {
        vkUnmapMemory(ctx->device, sv->order[f].memory);
        gpu_buffer_destroy(ctx, &sv->order[f]); // this frame's: the GPU finished with it (the frame's fence)
    }
    uint32_t cap = n + n / 4 + 1024;
    if (!gpu_buffer_create(ctx, &sv->order[f], NULL, sizeof(uint32_t) * (VkDeviceSize)cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        memset(&sv->order[f], 0, sizeof sv->order[f]);
        sv->order_cap[f] = 0;
        return false;
    }
    if (vkMapMemory(ctx->device, sv->order[f].memory, 0, VK_WHOLE_SIZE, 0, &sv->order_map[f]) != VK_SUCCESS) {
        gpu_buffer_destroy(ctx, &sv->order[f]);
        sv->order_cap[f] = 0;
        return false;
    }
    sv->order_cap[f] = cap;
    sv->sorted[f] = 0;
    return true;
}

void splat_renderer_draw(SplatRenderer* sr, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, int slot) {
    if (!sr || !sr->pipe || !sr->count || !sr->data.buffer) return;
    SplatView* sv = &sr->views[(slot < 0 ? 0 : slot) % SPLAT_VIEWS];
    int f = (int)(ctx->frame % TL_FRAMES_IN_FLIGHT);
    if (!order_buffer(ctx, sv, f, sr->count)) return;
    uint64_t key = fnv(sr->key, &v->eye, sizeof v->eye);
    key = fnv(key, &v->forward, sizeof v->forward);
    key = fnv(key, &sr->count, sizeof sr->count);
    if (sv->sorted[f] != key) {
        splat_sort(sr->centers, sr->count, v->eye, v->forward, sr->tmp, sv->order_map[f]);
        sv->sorted[f] = key;
    }
    if (sv->set_data[f] != sr->data.buffer || sv->set_order[f] != sv->order[f].buffer) {
        VkDescriptorBufferInfo bi[2] = { { sr->data.buffer, 0, VK_WHOLE_SIZE }, { sv->order[f].buffer, 0, VK_WHOLE_SIZE } };
        VkWriteDescriptorSet w[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
        for (int k = 0; k < 2; k++) {
            w[k].dstSet = sv->set[f];
            w[k].dstBinding = (uint32_t)k;
            w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[k].pBufferInfo = &bi[k];
        }
        vkUpdateDescriptorSets(ctx->device, 2, w, 0, NULL);
        sv->set_data[f] = sr->data.buffer;
        sv->set_order[f] = sv->order[f].buffer;
    }
    SplatPush p;
    memcpy(p.viewproj, v->viewproj.m, sizeof p.viewproj);
    p.size[0] = v->w * (v->fb_scale_x > 0.0f ? v->fb_scale_x : 1.0f);
    p.size[1] = v->h * (v->fb_scale_y > 0.0f ? v->fb_scale_y : 1.0f);
    p.size[2] = p.size[3] = 0.0f;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sr->pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sr->layout, 0, 1, &sv->set[f], 0, NULL);
    vkCmdPushConstants(cmd, sr->layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof p, &p);
    vkCmdDraw(cmd, 4, sr->count, 0, 0);
}
