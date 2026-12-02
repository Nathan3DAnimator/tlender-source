// Performance of large rigs (tlender_tests rigperf, bench-anim-rig, rigperf-scene <file>).
#include "rig_check.h"
#include "skin.h"


// --- The heavy scene -------------------------------------------------------------------------------------------------

static bool rp_is_control(const char* n) {
    return strcmp(n, "root") == 0 || strstr(n, "_ctrl") || strstr(n, "_ik") || strstr(n, "_pole") || strncmp(n, "extra", 5) == 0;
}

// Weights from the closest deform bones (rest pose, armature space = the mesh object's space plus its offset): up to
// max_infl groups per vertex, by 1 / (d + 0.05)^4, those under a tenth of the strongest dropped, normalized.
static void rp_weight_mesh(Mesh* m, const Armature* a, vec3 offset, int max_infl) {
    int nb = a->bone_count;
    int* group = malloc(sizeof *group * (size_t)nb);
    for (int b = 0; b < nb; b++) group[b] = a->bones[b].deform ? mesh_vgroup_add(m, a->bones[b].name) : -1;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = v3_add(m->co[v], offset);
        int best[8];
        float bw[8];
        int n = 0;
        for (int b = 0; b < nb; b++) {
            if (group[b] < 0) continue;
            vec3 h = a->bones[b].head, t = a->bones[b].tail, d = v3_sub(t, h);
            float l2 = v3_dot(d, d), u = l2 > 0 ? clampf(v3_dot(v3_sub(p, h), d) / l2, 0, 1) : 0;
            float dist = v3_len(v3_sub(p, v3_add(h, v3_scale(d, u)))) + 0.05f;
            float w = 1.0f / (dist * dist * dist * dist);
            int k;
            if (n < max_infl) k = n++;
            else if (w > bw[n - 1]) k = n - 1;
            else continue;
            best[k] = b;
            bw[k] = w;
            for (; k > 0 && bw[k] > bw[k - 1]; k--) { // sorted, strongest first
                float tw = bw[k]; bw[k] = bw[k - 1]; bw[k - 1] = tw;
                int tb = best[k]; best[k] = best[k - 1]; best[k - 1] = tb;
            }
        }
        float sum = 0;
        int keep = 0;
        for (int k = 0; k < n && bw[k] >= 0.1f * bw[0]; k++) sum += bw[k], keep++;
        for (int k = 0; k < keep; k++) mesh_set_weight(m, group[best[k]], v, bw[k] / sum);
    }
    mesh_weights_changed(m);
    free(group);
}

// bench-rig's 300 bones (controls marked as not deforming, B-Bones of 6 segments on the limbs) and weights-scene's
// 128 x 1600 tube (205 k vertices) widened around them, skinned to the deform bones with up to max_infl groups per
// vertex. Returns the armature object; *mesh_obj the mesh object.
static int rp_heavy_scene(Scene* s, int around, int rings, int max_infl, int* mesh_obj) {
    int arm = bench_rig_build(s);
    Armature* a = object_armature(s, &s->objects[arm]);
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bo = &a->bones[b];
        bo->deform = !rp_is_control(bo->name);
        if (strncmp(bo->name, "limb", 4) == 0 && !strchr(bo->name, '_')) bo->bbone_segments = 6;
    }
    a->revision++;
    int mo = add_tube(s, around, rings, 4.4f, v3(0, 0, 0.5f));
    Mesh* m = &s->meshes[s->objects[mo].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v].x *= 3.2f, m->co[v].y *= 3.2f;
    mesh_rebuild(m);
    armature_update(a);
    rp_weight_mesh(m, a, v3(0, 0, 0.5f), max_infl);
    Object* o = &s->objects[mo];
    o->parent = arm;
    o->parent_type = PARENT_OBJECT;
    o->parent_inv = mat4_identity();
    o->deform_modifier = true;
    o->deform_armature = arm;
    rig_touch(s);
    if (mesh_obj) *mesh_obj = mo;
    return arm;
}

// tlender_tests rigperf-scene <file>: the heavy scene, to try playback and dragging in the app.
static int make_rigperf_scene(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    int mo = -1;
    int arm = rp_heavy_scene(&s, 128, 1600, 4, &mo);
    scene_rename_object(&s, arm, "Rig");
    scene_rename_object(&s, mo, "Corpo");
    s.frame_start = 1;
    s.frame_end = 48;
    scene_select_only(&s, arm);
    scene_evaluate(&s, -1);
    View3D v;
    view3d_init(&v);
    v.target = v3(0, 0, 2.5f);
    v.dist = 12.0f;
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena gravada em %s\n" : "falhou: %s\n", ok ? path : err);
    RigIssue is[64];
    int n = rig_check(&s, arm, 4, is, 64), errors = 0;
    for (int i = 0; i < n; i++) errors += rig_check_is_error(is[i].kind);
    static Scene b;
    int berrors = -1;
    if (ok && scene_load_file(&b, NULL, path, err, sizeof err)) {
        n = rig_check(&b, arm, 4, is, 64);
        berrors = 0;
        for (int i = 0; i < n; i++) berrors += rig_check_is_error(is[i].kind);
        scene_clear(&b);
    }
    printf("verificar rig: %d erro(s) na cena, %d depois de abrir o arquivo\n", errors, berrors);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// --- bench-anim-rig --------------------------------------------------------------------------------------------------

static uint32_t rp_memory_type(VkPhysicalDevice gpu, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(gpu, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}

// What the viewport does with a mesh deformed on the CPU (renderer.c sync_mesh): host-visible buffers allocated and
// filled, the old ones destroyed. all: the three of before the GPU skinning (render vertices, indices, edge lines);
// else the render vertices only (the index buffer stays, the edge lines are made only for selected meshes).
static void rp_upload_like_sync_mesh(GpuDevice* d, const Mesh* m, bool all) {
    uint32_t n = all ? m->edge_count * 2 : 0;
    typedef struct { float pos[3], col[4]; } LineVertex; // renderer.c
    LineVertex* lines = malloc(sizeof *lines * (n ? n : 1));
    for (uint32_t e = 0; e < n / 2; e++)
        for (int k = 0; k < 2; k++) {
            vec3 p = m->co[m->edges[e][k]];
            LineVertex lv = { { p.x, p.y, p.z }, { 1, 1, 1, 1 } };
            lines[e * 2 + k] = lv;
        }
    const void* data[3] = { m->rverts, m->rindices, lines };
    VkDeviceSize size[3] = { sizeof(MeshVertex) * m->rvert_count, sizeof(uint32_t) * m->rindex_count, sizeof *lines * n };
    for (int i = 0; i < (all ? 3 : 1); i++) {
        VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bi.size = size[i];
        bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        VkBuffer buf;
        if (vkCreateBuffer(d->device, &bi, NULL, &buf) != VK_SUCCESS) continue;
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(d->device, buf, &req);
        VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = rp_memory_type(d->gpu, req.memoryTypeBits,
                                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkDeviceMemory mem;
        if (vkAllocateMemory(d->device, &ai, NULL, &mem) == VK_SUCCESS) {
            vkBindBufferMemory(d->device, buf, mem, 0);
            void* p = NULL;
            if (vkMapMemory(d->device, mem, 0, size[i], 0, &p) == VK_SUCCESS) {
                memcpy(p, data[i], (size_t)size[i]);
                vkUnmapMemory(d->device, mem);
            }
            vkFreeMemory(d->device, mem, NULL);
        }
        vkDestroyBuffer(d->device, buf, NULL);
    }
    free(lines);
}

// The viewport's skinning in the bench: the GPU one (skin.h, waited for) or the old CPU path (deformed on the CPU,
// then rp_upload_like_sync_mesh).
typedef struct RpGpu {
    GpuDevice* dev;
    SkinDevice skin;
    bool skin_ok;
    SkinGpu* g;
    float (*mats)[12];
    double gpu_ms;
    int runs;
} RpGpu;

typedef struct RpTimes {
    double anim, graph, bbone, deform, upload, total, gpu_ms;
} RpTimes;

static void rp_print(const char* label, RpTimes t, int frames) {
    double k = 1000.0 / frames;
    printf("%-28s %8.3f ms/quadro  (F-curves %.3f, grafo %.3f (B-Bones sozinhos %.3f), deformação %.3f, "
           "upload/GPU %.3f",
           label, t.total * k, t.anim * k, t.graph * k, t.bbone * k, t.deform * k, t.upload * k);
    if (t.gpu_ms > 0) printf("; tempo de GPU %.3f", t.gpu_ms / frames);
    printf(")\n");
}

// The GPU skinning of the mesh as the renderer does it, submitted and waited for (gpu_ms from timestamps).
static void rp_skin_gpu(RpGpu* x, const Scene* s, Mesh* m, double* gpu_ms) {
    const Armature* a = object_armature_c(s, &s->objects[m->deform_arm]);
    const DeformLayout* l = armature_deform_layout(a, m->deform_rel, m);
    if (!l) return;
    uint64_t key = (uint64_t)m->weight_revision * 31 + m->revision + l->key;
    if (!x->g || skin_gpu_key(x->g) != key) {
        SkinTables t = { 0 };
        skin_tables_build(m, l, SKIN_DEFAULT_LIMIT, &t);
        x->g = skin_gpu_sync(&x->skin, x->g, m, &t, l->mat_count, NULL, key);
        skin_tables_free(&t);
        free(x->mats);
        x->mats = malloc(sizeof *x->mats * l->mat_count);
    }
    if (!x->g || !x->mats) return;
    armature_deform_matrices(a, m->deform_rel, l, x->mats);
    double ms = 0;
    skin_gpu_run(&x->skin, x->g, (const float(*)[12])x->mats, NULL, NULL, NULL, &ms);
    *gpu_ms += ms;
}

// One evaluation of the viewport's frame, timed by stage. anim: F-curves at frame (< 0: no animation step).
static void rp_frame(Scene* s, RpGpu* x, int arm, int mo, float frame, RpTimes* t) {
    double t0 = tl_time_seconds();
    if (frame >= 0) {
        for (int i = 0; i < s->object_count; i++) anim_evaluate_object(s, i, frame);
        animgraph_evaluate_scene(s, frame);
    }
    double t1 = tl_time_seconds();
    rig_evaluate(s);
    double t2 = tl_time_seconds();
    Armature* a = object_armature(s, &s->objects[arm]);
    armature_bbone_update(a); // again, alone: what the B-Bones cost when they run (not in the total)
    double t3 = tl_time_seconds();
    Mesh* m = &s->meshes[s->objects[mo].mesh];
    uint32_t serial = m->deform_serial;
    scene_evaluate(s, -1);
    double t4 = tl_time_seconds();
    if (x && m->deformed && m->deform_serial != serial) {
        if (s->gpu_skinning) rp_skin_gpu(x, s, m, &t->gpu_ms);
        else rp_upload_like_sync_mesh(x->dev, m->deformed, false);
    }
    double t5 = tl_time_seconds();
    t->anim += t1 - t0;
    t->graph += t2 - t1; // with the B-Bones when they had to run
    t->bbone += t3 - t2;
    t->deform += t4 - t3;
    t->upload += t5 - t4;
    t->total += (t5 - t0) - (t3 - t2);
}

// tlender_tests bench-anim-rig [cpu]: the heavy scene in playback, dragging an IK control and idle, by stage. cpu: the
// deformation on the CPU and the upload the viewport did before the GPU skinning.
static int bench_anim_rig(bool cpu) {
    static Scene s;
    scene_init_empty(&s);
    int mo = -1;
    double tb = tl_time_seconds();
    int arm = rp_heavy_scene(&s, 128, 1600, 4, &mo);
    Armature* a = object_armature(&s, &s.objects[arm]);
    Mesh* m = &s.meshes[s.objects[mo].mesh];
    mesh_update_influences(m);
    uint32_t infl = m->infl_start[m->vert_count], over4 = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) over4 += m->infl_start[v + 1] - m->infl_start[v] > 4;
    int ndef = 0, nbb = 0;
    for (int b = 0; b < a->bone_count; b++) ndef += a->bones[b].deform, nbb += a->bones[b].bbone_segments > 1;
    printf("cena: %u vértices, %u triângulos, %d ossos (%d deformam, %d B-Bones), %u influências (%.2f por vértice, "
           "%u vértices com mais de 4); montada em %.2f s; %d threads\n",
           m->vert_count, m->tri_count, a->bone_count, ndef, nbb, infl, (double)infl / m->vert_count, over4,
           tl_time_seconds() - tb, tl_pool_threads());
    char err[256] = "";
    GpuDevice dev;
    RpGpu x = { 0 };
    bool gpu = gpu_device_create_headless(&dev, err, sizeof err);
    if (gpu) {
        x.dev = &dev;
        x.skin_ok = !cpu && skin_device_init(&x.skin, dev.gpu, dev.device, dev.queue, dev.family);
    } else {
        printf("sem GPU (%s): sem a etapa de upload\n", err);
    }
    s.gpu_skinning = x.skin_ok;
    printf("%s\n", x.skin_ok ? "skinning na GPU (o upload/GPU espera a GPU terminar; na viewport ele corre junto do quadro)"
                             : "deformação na CPU + upload dos buffers como a viewport fazia");
    anim_evaluate_scene(&s, 1.0f);
    scene_evaluate(&s, -1);
    const int frames = 96;
    RpTimes play = { 0 }, drag = { 0 }, idle = { 0 };
    for (int f = 0; f < frames; f++) rp_frame(&s, gpu ? &x : NULL, arm, mo, (float)(1 + f % 48), &play);
    int ik = armature_find_bone(a, "limb0_ik");
    for (int f = 0; f < frames; f++) {
        a->bones[ik].loc.x = 0.002f * (float)f;
        rp_frame(&s, gpu ? &x : NULL, arm, mo, -1.0f, &drag);
    }
    for (int f = 0; f < frames; f++) rp_frame(&s, gpu ? &x : NULL, arm, mo, -1.0f, &idle);
    rp_print("reprodução:", play, frames);
    rp_print("arrastando o IK (limb0_ik):", drag, frames);
    rp_print("parado:", idle, frames);
    // The CPU copy on demand (picking, render): once per deformation
    if (x.skin_ok) {
        double t0 = tl_time_seconds();
        object_eval_mesh(&s, &s.objects[mo]);
        double t1 = tl_time_seconds();
        object_eval_mesh(&s, &s.objects[mo]);
        printf("cópia na CPU sob demanda: %.3f ms (de novo, sem mudança: %.4f ms)\n", (t1 - t0) * 1000.0,
               (tl_time_seconds() - t1) * 1000.0);
    }
    if (x.g) skin_gpu_free(&x.skin, x.g);
    free(x.mats);
    if (x.skin_ok) {
        vkDeviceWaitIdle(dev.device);
        skin_device_destroy(&x.skin);
    }
    if (gpu) gpu_device_destroy(&dev);
    scene_clear(&s);
    return 0;
}

// --- Tests -------------------------------------------------------------------------------------------------------------

// A tube on a chain of 6 bones (B-Bones of 4 segments on the middle ones when bbones), weighted with up to max_infl
// groups per vertex, posed; plus a control bone that deforms nothing. Returns the armature object.
static int rp_small_scene(Scene* s, bool bbones, int max_infl, int* mesh_obj) {
    int arm = add_chain(s, 6, 3.0f, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    int ctrl = armature_add_bone(a, "ctrl", v3(1, 0, 0), v3(1, 0.3f, 0));
    a->bones[ctrl].deform = false;
    for (int b = 1; b <= 4 && bbones; b++) a->bones[b].bbone_segments = 4;
    a->revision++;
    armature_update(a);
    int mo = add_tube(s, 24, 60, 3.0f, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[mo].mesh];
    rp_weight_mesh(m, a, v3(0, 0, 0), max_infl);
    Object* o = &s->objects[mo];
    o->parent = arm;
    o->parent_type = PARENT_OBJECT;
    o->parent_inv = mat4_identity();
    o->deform_modifier = true;
    o->deform_armature = arm;
    for (int b = 1; b < 6; b++) quat_from_axis_angle(v3(1, 0.3f * b, 0), TL_DEG2RAD(12.0f * b), a->bones[b].quat);
    a->bones[2].scale = v3(1.1f, 0.9f, 1.2f);
    if (bbones) a->bones[3].bbone_pose.curve_in_x = 0.3f, a->bones[3].bbone_pose.roll_out = 0.4f;
    *mesh_obj = mo;
    return arm;
}

static float rp_max_diff(const float* a, const float* b, size_t n, size_t stride, size_t first, size_t count) {
    float d = 0.0f;
    for (size_t i = 0; i < n; i++)
        for (size_t k = first; k < first + count; k++) d = fmaxf(d, fabsf(a[i * stride + k] - b[i * stride + k]));
    return d;
}

// GPU skinning against the CPU: the deformed mesh of the Armature modifier (all influences within the limit), or the
// tables' own math when the limit drops some.
// shade: the tube flat (0), Shade Smooth (1) or mixed (2: every third face flat and a sharp edge), the GPU's smooth
// normals against the CPU's.
static void rp_skin_parity(SkinDevice* d, bool bbones, int max_infl, int limit, int shade) {
    static Scene s;
    scene_init_empty(&s);
    int mo;
    rp_small_scene(&s, bbones, max_infl, &mo);
    if (shade) {
        Mesh* sm = &s.meshes[s.objects[mo].mesh];
        mesh_set_smooth(sm, true);
        if (shade == 2) {
            for (uint32_t f = 0; f < sm->face_count; f += 3) sm->fflag[f] = 0;
            mesh_select_all(sm, false);
            sm->vsel[sm->edges[7][0]] = sm->vsel[sm->edges[7][1]] = true;
            mesh_mark_sharp(sm, true);
            mesh_shading_changed(sm);
        }
    }
    scene_evaluate(&s, -1);
    Mesh* m = &s.meshes[s.objects[mo].mesh];
    const Mesh* cpu = object_eval_mesh(&s, &s.objects[mo]);
    const Armature* a = object_armature_c(&s, &s.objects[m->deform_arm]);
    const DeformLayout* l = armature_deform_layout(a, m->deform_rel, m);
    SkinTables t = { 0 };
    bool ok = cpu != m && l && skin_tables_build(m, l, limit, &t);
    SkinGpu* g = ok ? skin_gpu_sync(d, NULL, m, &t, l->mat_count, NULL, 1) : NULL;
    float(*mats)[12] = l ? malloc(sizeof *mats * l->mat_count) : NULL;
    vec3* pos = malloc(sizeof *pos * m->vert_count);
    vec3* ref = malloc(sizeof *ref * m->vert_count);
    MeshVertex* rv = malloc(sizeof *rv * m->rvert_count);
    if (mats) armature_deform_matrices(a, m->deform_rel, l, mats);
    ok = g && mats && pos && ref && rv && skin_gpu_run(d, g, (const float(*)[12])mats, NULL, pos, rv, NULL);
    char what[96];
    static const char* shades[3] = { "facetado", "suave", "misto" };
    snprintf(what, sizeof what, "%s, até %d influências, limite %d, %s", bbones ? "B-Bones" : "ossos", max_infl, limit, shades[shade]);
    CHECK(ok, "skinning na GPU roda (%s)", what);
    if (ok) {
        bool exact = t.over_limit == 0;
        if (exact) memcpy(ref, cpu->co, sizeof *ref * m->vert_count);
        else skin_tables_deform(&t, m->co, (const float(*)[12])mats, ref);
        float dp = rp_max_diff(&pos->x, &ref->x, m->vert_count, 3, 0, 3);
        printf("  %s: %u vértices, diferença máx. %.2e m%s\n", what, m->vert_count, dp, exact ? "" : " (contra as tabelas)");
        CHECK(dp < 2e-5f, "posições GPU × %s (%s): diferença máx. %.2e m", exact ? "CPU" : "tabelas na CPU", what, dp);
        if (exact) {
            float dv = rp_max_diff(rv[0].pos, cpu->rverts[0].pos, m->rvert_count, 6, 0, 3);
            float dn = rp_max_diff(rv[0].pos, cpu->rverts[0].pos, m->rvert_count, 6, 3, 3);
            // flat faces (also those of the mixed tube): Newell on each side, within 1e-3 as before
            CHECK(dv < 2e-5f && dn < (shade == 1 ? 1e-5f : 1e-3f), "vértices de desenho GPU × CPU (%s): posição %.2e, normal %.2e",
                  what, dv, dn);
        } else {
            float full = rp_max_diff(&pos->x, &cpu->co->x, m->vert_count, 3, 0, 3);
            CHECK(t.over_limit > 0 && full > 1e-5f, "limite %d: %u vértices perdem influências (%.3f m da CPU completa)",
                  limit, t.over_limit, full);
        }
    }
    if (g) skin_gpu_free(d, g);
    skin_tables_free(&t);
    free(mats);
    free(pos);
    free(ref);
    free(rv);
    scene_clear(&s);
}

// --- Dual quaternions and the mix per vertex (I20) --------------------------------------------------------------------

#define RP_TW_AROUND 24
#define RP_TW_RINGS 60

// A tube on a chain of 6 bones up Z, the upper half twisted about its own axis by `degrees` at the middle joint (a
// shoulder or a forearm turned): the plain matrices pinch the tube there (the "candy wrapper"), dual quaternions do not.
static int rp_twist_scene(Scene* s, float degrees, int* mesh_obj) {
    int arm = add_chain(s, 6, 3.0f, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    armature_update(a);
    int mo = add_tube(s, RP_TW_AROUND, RP_TW_RINGS, 3.0f, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[mo].mesh];
    rp_weight_mesh(m, a, v3(0, 0, 0), 4);
    Object* o = &s->objects[mo];
    o->parent = arm;
    o->parent_type = PARENT_OBJECT;
    o->parent_inv = mat4_identity();
    o->deform_modifier = true;
    o->deform_armature = arm;
    quat_from_axis_angle(v3(0, 1, 0), TL_DEG2RAD(degrees), a->bones[3].quat); // about the bone's own length
    rig_touch(s);
    *mesh_obj = mo;
    return arm;
}

// The tube's volume from its rings (each ring's area times the spacing) and its thinnest ring's radius, as a fraction
// of the rest tube's.
static void rp_tube_measure(const vec3* co, double* volume, double* thinnest) {
    double vol = 0.0, thin = 1e30;
    for (int i = 0; i <= RP_TW_RINGS; i++) {
        const vec3* r = co + (size_t)i * RP_TW_AROUND;
        double area = 0.0, rad = 0.0, cx = 0.0, cy = 0.0;
        for (int k = 0; k < RP_TW_AROUND; k++) {
            cx += r[k].x;
            cy += r[k].y;
        }
        cx /= RP_TW_AROUND;
        cy /= RP_TW_AROUND;
        for (int k = 0; k < RP_TW_AROUND; k++) {
            const vec3 a = r[k], b = r[(k + 1) % RP_TW_AROUND];
            area += 0.5 * ((double)(a.x - cx) * (b.y - cy) - (double)(b.x - cx) * (a.y - cy));
            rad += sqrt((a.x - cx) * (a.x - cx) + (a.y - cy) * (a.y - cy));
        }
        rad /= RP_TW_AROUND;
        if (rad < thin) thin = rad;
        if (i < RP_TW_RINGS) vol += fabs(area) * (3.0 / RP_TW_RINGS);
    }
    *volume = vol;
    *thinnest = thin / 0.5; // the rest radius
}

static void test_rigperf_dq(void) {
    printf("rigperf: dual quaternion e mistura por vértice (ombro torcido)\n");
    static Scene s;
    scene_init_empty(&s);
    int mo;
    rp_twist_scene(&s, 170.0f, &mo);
    Object* o = &s.objects[mo];
    Mesh* m = &s.meshes[o->mesh];
    uint32_t n = m->vert_count;
    double v_rest, t_rest, v_lin, t_lin, v_dq, t_dq, v_half, t_half;
    rp_tube_measure(m->co, &v_rest, &t_rest);
    scene_evaluate(&s, -1);
    vec3* lin = malloc(sizeof *lin * n);
    vec3* dq = malloc(sizeof *dq * n);
    memcpy(lin, object_eval_mesh(&s, o)->co, sizeof *lin * n);
    rp_tube_measure(lin, &v_lin, &t_lin);
    o->deform_preserve_volume = true;
    scene_evaluate(&s, -1);
    memcpy(dq, object_eval_mesh(&s, o)->co, sizeof *dq * n);
    rp_tube_measure(dq, &v_dq, &t_dq);
    printf("  tubo torcido 170 graus: volume em repouso %.4f; matrizes %.4f (%.0f%%), anel mais fino %.0f%% do raio; dual quaternion %.4f (%.0f%%), anel mais fino %.0f%%\n",
           v_rest, v_lin, v_lin / v_rest * 100.0, t_lin * 100.0, v_dq, v_dq / v_rest * 100.0, t_dq * 100.0);
    CHECK(t_lin < 0.5 && v_lin < 0.97 * v_rest, "matrizes comuns: o tubo afina na junta torcida (anel a %.0f%% do raio, volume %.1f%%)", t_lin * 100.0,
          v_lin / v_rest * 100.0);
    CHECK(t_dq > 0.95 && v_dq > 0.99 * v_rest, "dual quaternion: sem o embrulho de bala (anel a %.0f%% do raio, volume %.1f%%)", t_dq * 100.0,
          v_dq / v_rest * 100.0);
    // the mix per vertex: a group of weights says how much of the dual quaternion result each vertex takes
    int g = mesh_vgroup_add(m, "mistura");
    for (uint32_t v = 0; v < n; v++) mesh_set_weight(m, g, v, 0.0f);
    mesh_weights_changed(m);
    snprintf(o->deform_dq_blend, sizeof o->deform_dq_blend, "mistura");
    scene_evaluate(&s, -1);
    float d0 = rp_max_diff(&object_eval_mesh(&s, o)->co->x, &lin->x, n, 3, 0, 3);
    CHECK(d0 < 2e-5f, "mistura com peso 0 em tudo: igual às matrizes comuns (diferença máx. %.2e m)", d0);
    for (uint32_t v = 0; v < n; v++) mesh_set_weight(m, g, v, 1.0f);
    mesh_weights_changed(m);
    scene_evaluate(&s, -1);
    float d1 = rp_max_diff(&object_eval_mesh(&s, o)->co->x, &dq->x, n, 3, 0, 3);
    CHECK(d1 < 1e-6f, "mistura com peso 1 em tudo: igual ao dual quaternion (diferença máx. %.2e m)", d1);
    for (uint32_t v = 0; v < n; v++) mesh_set_weight(m, g, v, 0.5f);
    mesh_weights_changed(m);
    scene_evaluate(&s, -1);
    const vec3* half = object_eval_mesh(&s, o)->co;
    rp_tube_measure(half, &v_half, &t_half);
    float worst = 0.0f;
    for (uint32_t v = 0; v < n; v++) {
        vec3 mid = v3_scale(v3_add(lin[v], dq[v]), 0.5f);
        float d = v3_len(v3_sub(half[v], mid));
        worst = d > worst ? d : worst;
    }
    CHECK(worst < 2e-5f && t_half > t_lin && t_half < t_dq, "peso 0,5: cada vértice no meio dos dois resultados (%.2e m), anel a %.0f%% do raio", worst,
          t_half * 100.0);
    // only the lower half of the tube takes dual quaternions
    for (uint32_t v = 0; v < n; v++) mesh_set_weight(m, g, v, m->co[v].z < 1.5f ? 1.0f : 0.0f);
    mesh_weights_changed(m);
    scene_evaluate(&s, -1);
    const vec3* part = object_eval_mesh(&s, o)->co;
    bool split = true;
    for (uint32_t v = 0; v < n; v++) split &= v3_len(v3_sub(part[v], m->co[v].z < 1.5f ? dq[v] : lin[v])) < 2e-5f;
    CHECK(split, "peso por vértice: metade do tubo em dual quaternion, a outra nas matrizes");
    // a group that does not exist: all dual quaternion; without Preserve Volume the group changes nothing
    snprintf(o->deform_dq_blend, sizeof o->deform_dq_blend, "nao_existe");
    scene_evaluate(&s, -1);
    bool none = rp_max_diff(&object_eval_mesh(&s, o)->co->x, &dq->x, n, 3, 0, 3) < 1e-6f;
    snprintf(o->deform_dq_blend, sizeof o->deform_dq_blend, "mistura");
    o->deform_preserve_volume = false;
    scene_evaluate(&s, -1);
    bool off = rp_max_diff(&object_eval_mesh(&s, o)->co->x, &lin->x, n, 3, 0, 3) < 1e-6f;
    CHECK(none && off, "grupo que não existe: tudo dual quaternion; sem Preservar volume o grupo não muda nada");
    // the file keeps the group
    o->deform_preserve_volume = true;
    char path[600], err[200] = "";
    const char* tmp = getenv("TEMP");
    snprintf(path, sizeof path, "%s/tlender_dq_teste.tlend", tmp ? tmp : ".");
    View3D v3d;
    view3d_init(&v3d);
    static Scene back;
    bool saved = scene_save_file(&s, &v3d, path, err, sizeof err) && scene_load_file(&back, NULL, path, err, sizeof err);
    CHECK(saved && back.objects[mo].deform_preserve_volume && !strcmp(back.objects[mo].deform_dq_blend, "mistura"),
          ".tlend: o grupo da mistura vai e volta (%s)", err);
    if (saved) scene_clear(&back);
    tl_remove_file(path);
    free(lin);
    free(dq);
    scene_clear(&s);
}

// GPU x CPU with Preserve Volume, all dual quaternion (blend false) or mixed per vertex by a group whose weights go
// from 0 at one end of the tube to 1 at the other.
static void rp_skin_parity_dq(SkinDevice* d, bool bbones, bool blend) {
    static Scene s;
    scene_init_empty(&s);
    int mo;
    rp_small_scene(&s, bbones, 4, &mo);
    Object* o = &s.objects[mo];
    Mesh* m = &s.meshes[o->mesh];
    o->deform_preserve_volume = true;
    if (blend) {
        int g = mesh_vgroup_add(m, "mistura");
        for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, g, v, m->co[v].z / 3.0f);
        mesh_weights_changed(m);
        snprintf(o->deform_dq_blend, sizeof o->deform_dq_blend, "mistura");
    }
    scene_evaluate(&s, -1);
    const Mesh* cpu = object_eval_mesh(&s, o);
    const Armature* a = object_armature_c(&s, &s.objects[m->deform_arm]);
    const DeformLayout* l = armature_deform_layout(a, m->deform_rel, m);
    const float* w = blend && m->deform_dq_group >= 0 ? m->vgroups[m->deform_dq_group].w : NULL;
    SkinTables t = { 0 };
    bool ok = cpu != m && l && m->deform_dq && (!blend || w) && skin_tables_build(m, l, 0, &t) && (!w || skin_tables_add_dq_blend(&t, w));
    uint32_t nm = l ? (w ? 3 : 2) * l->mat_count + 2 : 0;
    SkinGpu* g = ok ? skin_gpu_sync(d, NULL, m, &t, nm, NULL, 1) : NULL;
    float(*mats)[12] = nm ? malloc(sizeof *mats * nm) : NULL;
    vec3* pos = malloc(sizeof *pos * m->vert_count);
    MeshVertex* rv = malloc(sizeof *rv * m->rvert_count);
    if (mats && w) armature_deform_dq_table_blend(a, m->deform_rel, l, mats);
    else if (mats) armature_deform_dq_table(a, m->deform_rel, l, mats);
    if (g) {
        skin_gpu_set_dq(g, 2 * l->mat_count);
        skin_gpu_set_dq_blend(g, w ? 2 * l->mat_count + 2 : 0);
    }
    ok = g && mats && pos && rv && skin_gpu_run(d, g, (const float(*)[12])mats, NULL, pos, rv, NULL);
    char what[96];
    snprintf(what, sizeof what, "%s, %s", bbones ? "B-Bones" : "ossos", blend ? "dual quaternion misturado por vértice" : "dual quaternion");
    CHECK(ok, "skinning na GPU roda (%s)", what);
    if (ok) {
        float dp = rp_max_diff(&pos->x, &cpu->co->x, m->vert_count, 3, 0, 3);
        printf("  %s: %u vértices, diferença máx. GPU × CPU %.2e m\n", what, m->vert_count, dp);
        CHECK(dp < 5e-5f, "posições GPU × CPU (%s): diferença máx. %.2e m", what, dp);
    }
    if (g) skin_gpu_free(d, g);
    skin_tables_free(&t);
    free(mats);
    free(pos);
    free(rv);
    scene_clear(&s);
}

static void test_rigperf_gpu(GpuDevice* dev) {
    printf("rigperf: skinning na GPU × CPU\n");
    SkinDevice d;
    bool ok = skin_device_init(&d, dev->gpu, dev->device, dev->queue, dev->family);
    CHECK(ok, "pipeline do skinning (%s)", ok ? "ok" : d.error);
    if (!ok) return;
    rp_skin_parity(&d, false, 4, 4, 0);
    rp_skin_parity(&d, true, 4, 4, 0);
    rp_skin_parity(&d, true, 6, 0, 0);
    rp_skin_parity(&d, true, 6, 4, 0);
    rp_skin_parity(&d, false, 8, 8, 0);
    rp_skin_parity(&d, false, 4, 4, 1);
    rp_skin_parity(&d, true, 4, 4, 2);
    rp_skin_parity_dq(&d, false, false);
    rp_skin_parity_dq(&d, true, false);
    rp_skin_parity_dq(&d, false, true);
    rp_skin_parity_dq(&d, true, true);
    vkDeviceWaitIdle(dev->device);
    skin_device_destroy(&d);
}

// The CPU copy on demand and what does not deform again.
static void test_rigperf_deform_cache(void) {
    printf("rigperf: deformação sob demanda, parado, ossos que não deformam\n");
    static Scene s;
    scene_init_empty(&s);
    int mo;
    int arm = rp_small_scene(&s, true, 4, &mo);
    Armature* a = object_armature(&s, &s.objects[arm]);
    Mesh* m = &s.meshes[s.objects[mo].mesh];
    scene_evaluate(&s, -1);
    vec3* eager = malloc(sizeof *eager * m->vert_count);
    memcpy(eager, m->deformed->co, sizeof *eager * m->vert_count);
    float q[4];
    memcpy(q, a->bones[3].quat, sizeof q);
    // with the GPU skinning the copy waits until something reads it
    s.gpu_skinning = true;
    quat_identity(a->bones[3].quat);
    scene_evaluate(&s, -1);
    CHECK(object_deform_pending(&s, &s.objects[mo]), "com skinning na GPU a cópia na CPU fica para depois");
    memcpy(a->bones[3].quat, q, sizeof q);
    scene_evaluate(&s, -1);
    const Mesh* dm = object_eval_mesh(&s, &s.objects[mo]);
    CHECK(!object_deform_pending(&s, &s.objects[mo]) && memcmp(dm->co, eager, sizeof *eager * m->vert_count) == 0,
          "pedida, ela sai igual (bit a bit) à deformação imediata");
    uint32_t rev = dm->revision;
    object_eval_mesh(&s, &s.objects[mo]);
    CHECK(dm->revision == rev, "pedida de novo sem mudança: nada é refeito");
    // idle: nothing evaluated, nothing deformed
    uint32_t serial = m->deform_serial;
    scene_evaluate(&s, -1);
    CHECK(m->deform_serial == serial && rig_stats(&s).evaluated == 0, "parado: nenhum nó avaliado, nada deformado");
    // a bone that deforms nothing on the mesh
    int ctrl = armature_find_bone(a, "ctrl");
    a->bones[ctrl].loc = v3(0.3f, 0.1f, 0);
    scene_evaluate(&s, -1);
    CHECK(m->deform_serial == serial && rig_stats(&s).evaluated > 0, "mover um osso que não deforma não redeforma a malha");
    quat_from_axis_angle(v3(1, 0, 0), 0.05f, a->bones[2].quat); // a rotation: a connected bone's location is ignored (Blender)
    scene_evaluate(&s, -1);
    CHECK(m->deform_serial == serial + 1, "mover um osso DEF redeforma");
    free(eager);
    scene_clear(&s);
}

static void test_rigperf_parallel(void);
static void test_rigperf_check(void);

// --- Scene evaluation graph (scene_eval.h, I45) ------------------------------------------------------------------------

// A character: a chain of 6 bones and `meshes` tubes skinned to it (each its own object and mesh), at x.
#define RP_CHAR_MESHES 4
static int rp_character(Scene* s, float x, int around, int rings, int* mesh_objs) {
    int arm = add_chain(s, 6, 3.0f, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    armature_update(a);
    for (int k = 0; k < RP_CHAR_MESHES; k++) {
        int mo = add_tube(s, around, rings, 3.0f, v3(0, 0, 0));
        Mesh* m = &s->meshes[s->objects[mo].mesh];
        rp_weight_mesh(m, a, v3(0, 0, 0), 4);
        Object* o = &s->objects[mo];
        o->parent = arm;
        o->parent_type = PARENT_OBJECT;
        o->parent_inv = mat4_identity();
        o->deform_modifier = true;
        o->deform_armature = arm;
        mesh_objs[k] = mo;
    }
    s->objects[arm].loc.x = x;
    rig_touch(s);
    return arm;
}

static void rp_pose_character(Scene* s, int arm, float t) {
    Armature* a = object_armature(s, &s->objects[arm]);
    for (int b = 1; b < 6; b++) quat_from_axis_angle(v3(1, 0.3f * b, 0), 0.02f * t * (float)b, a->bones[b].quat);
}

// The deformation stage's time over `frames` evaluations with every character moving (ms per evaluation).
static double rp_deform_ms(Scene* s, const int* arms, int n, int frames, int mode, bool* ran_parallel) {
    scene_eval_set_parallel(s, mode);
    double sum = 0;
    bool par = true;
    for (int f = 1; f <= frames; f++) {
        for (int c = 0; c < n; c++) rp_pose_character(s, arms[c], (float)(f + 7 * c));
        scene_evaluate(s, -1);
        SceneEvalStats st = scene_eval_stats(s);
        sum += st.stage_ms[SCENE_STAGE_DEFORM];
        par &= st.parallel;
    }
    if (ran_parallel) *ran_parallel = par;
    return sum / frames;
}

static void test_rigperf_scene_graph(void) {
    printf("rigperf: grafo de avaliação da cena (sujo, ilhas, paralelo, profiler)\n");
    static Scene s, b;
    scene_init_empty(&s);
    scene_init_empty(&b);
    int arms[3], mos[3][RP_CHAR_MESHES], barms[3], bmos[3][RP_CHAR_MESHES];
    for (int c = 0; c < 3; c++) {
        arms[c] = rp_character(&s, 4.0f * (float)c, 48, 160, mos[c]);
        barms[c] = rp_character(&b, 4.0f * (float)c, 48, 160, bmos[c]);
    }
    int loose = add_tube(&s, 8, 4, 1.0f, v3(0, 9, 0)); // an object of no character
    // islands and dependents
    int* isl = malloc(sizeof *isl * (size_t)s.object_count);
    int ni = scene_eval_islands(&s, isl);
    bool together = true, apart = isl[arms[0]] != isl[arms[1]] && isl[arms[1]] != isl[arms[2]] && isl[arms[0]] != isl[arms[2]];
    for (int c = 0; c < 3; c++)
        for (int k = 0; k < RP_CHAR_MESHES; k++) together &= isl[mos[c][k]] == isl[arms[c]];
    CHECK(ni == 4 && together && apart && isl[loose] != isl[arms[0]], "ilhas: cada personagem é uma, o objeto solto é outra");
    free(isl);
    int dep[16];
    int nd = scene_eval_dependents(&s, arms[1], dep, 16);
    bool own = nd == RP_CHAR_MESHES;
    for (int k = 0; k < nd && k < 16; k++) own &= s.objects[dep[k]].deform_armature == arms[1];
    CHECK(own, "dependentes de um rig: só as malhas dele");
    CHECK(scene_eval_dependents(&s, mos[0][0], NULL, 0) == 0 && scene_eval_dependents(&s, loose, NULL, 0) == 0,
          "uma malha e o objeto solto não têm dependentes");
    // dirty: one character moves, only its meshes are deformed again
    for (int c = 0; c < 3; c++) rp_pose_character(&s, arms[c], 3.0f);
    scene_evaluate(&s, -1);
    SceneEvalStats st = scene_eval_stats(&s);
    CHECK(st.deform_nodes == 3 * RP_CHAR_MESHES && st.deformed == 3 * RP_CHAR_MESHES, "primeira avaliação: as 12 malhas deformadas");
    uint32_t serial[3][RP_CHAR_MESHES];
    for (int c = 0; c < 3; c++)
        for (int k = 0; k < RP_CHAR_MESHES; k++) serial[c][k] = s.meshes[s.objects[mos[c][k]].mesh].deform_serial;
    scene_evaluate(&s, -1);
    CHECK(scene_eval_stats(&s).deformed == 0 && rig_stats(&s).evaluated == 0, "parado: nenhum nó reavaliado");
    rp_pose_character(&s, arms[1], 9.0f);
    scene_evaluate(&s, -1);
    st = scene_eval_stats(&s);
    bool only = st.deformed == RP_CHAR_MESHES;
    for (int c = 0; c < 3; c++)
        for (int k = 0; k < RP_CHAR_MESHES; k++)
            only &= s.meshes[s.objects[mos[c][k]].mesh].deform_serial == serial[c][k] + (c == 1 ? 1u : 0u);
    RigStats rs = rig_stats(&s);
    CHECK(only && rs.evaluated > 0 && rs.evaluated < rs.nodes, "mudar um personagem só reavalia o que depende dele");
    s.objects[loose].loc.z = 2.0f;
    scene_evaluate(&s, -1);
    CHECK(scene_eval_stats(&s).deformed == 0, "mover o objeto solto não deforma nenhum personagem");
    // parallel == serial, bit for bit
    scene_eval_set_parallel(&s, SCENE_PARALLEL_OFF);
    scene_eval_set_parallel(&b, SCENE_PARALLEL_ON);
    bool same = true, ran = true, never = true;
    for (int f = 1; f <= 20 && same; f++) {
        for (int c = 0; c < 3; c++) {
            rp_pose_character(&s, arms[c], (float)(f + 5 * c));
            rp_pose_character(&b, barms[c], (float)(f + 5 * c));
        }
        scene_evaluate(&s, -1);
        scene_evaluate(&b, -1);
        ran &= scene_eval_stats(&b).parallel;
        never &= !scene_eval_stats(&s).parallel;
        for (int c = 0; c < 3 && same; c++)
            for (int k = 0; k < RP_CHAR_MESHES && same; k++) {
                const Mesh* ma = object_eval_mesh(&s, &s.objects[mos[c][k]]);
                const Mesh* mb = object_eval_mesh(&b, &b.objects[bmos[c][k]]);
                same = ma->vert_count == mb->vert_count && memcmp(ma->co, mb->co, sizeof *ma->co * ma->vert_count) == 0 &&
                       memcmp(&ma->bmin, &mb->bmin, sizeof ma->bmin) == 0;
            }
    }
    int threads = tl_pool_threads();
    CHECK(same && never && (ran || threads < 2), "deformações em paralelo: iguais às seriais, bit a bit, em 20 quadros");
    // measured: 3 characters, serial against parallel (the best of 3 rounds each)
    double ser = 1e30, par = 1e30;
    bool ranp = false;
    for (int round = 0; round < 3; round++) {
        double t = rp_deform_ms(&s, arms, 3, 40, SCENE_PARALLEL_OFF, NULL);
        if (t < ser) ser = t;
        t = rp_deform_ms(&s, arms, 3, 40, SCENE_PARALLEL_AUTO, &ranp);
        if (t < par) par = t;
    }
    printf("  3 personagens (12 malhas de %u vértices), %d threads: deformação serial %.3f ms, paralela %.3f ms (%.2fx)\n",
           s.meshes[s.objects[mos[0][0]].mesh].vert_count, threads, ser, par, par > 0 ? ser / par : 0.0);
    CHECK(threads < 4 || (ranp && par < ser), "3 personagens avaliados em paralelo: mais rápido que em série (medido)");
    // profiler: a cost per node, the most expensive first
    SceneProfItem items[32];
    int np = scene_eval_profile_items(&s, items, 32);
    bool sorted = np == 3 * RP_CHAR_MESHES;
    for (int k = 0; k < np; k++) {
        sorted &= items[k].kind == SCENE_NODE_DEFORM && items[k].ms > 0 && items[k].runs > 0;
        sorted &= s.objects[items[k].object].deform_armature >= 0;
        if (k) sorted &= items[k].ms <= items[k - 1].ms;
    }
    CHECK(sorted && scene_eval_stage_ms(&s, SCENE_STAGE_DEFORM) > 0 && scene_eval_stage_ms(&s, SCENE_STAGE_RIG) > 0,
          "profiler: custo por nó (cada malha deformada) e por etapa");
    scene_eval_profile_reset(&s);
    CHECK(scene_eval_profile_items(&s, items, 32) == 0, "profiler zerado");
    scene_clear(&s);
    scene_clear(&b);
}

static void test_rigperf_all(void) {
    test_rigperf_parallel();
    test_rigperf_check();
    test_rigperf_deform_cache();
    test_rigperf_scene_graph();
    test_rigperf_dq();
}

// Every bone pose matrix of every armature, appended to out (for the bit-for-bit comparisons).
static size_t rp_poses(const Scene* s, float* out, size_t cap) {
    size_t n = 0;
    for (int i = 0; i < s->armature_cap; i++) {
        const Armature* a = &s->armatures[i];
        for (int b = 0; a->used && b < a->bone_count; b++)
            for (int k = 0; k < 16 && n < cap; k++) out[n++] = a->bones[b].pose.m[k];
    }
    return n;
}

// tlender_tests bench-rig-par [copies]: bench-rig's rig `copies` times (characters side by side), animated, serial
// against parallel evaluation of the graph.
static int bench_rig_parallel(int copies) {
    static Scene s;
    scene_init_empty(&s);
    for (int c = 0; c < copies; c++) {
        int arm = bench_rig_build(&s);
        s.objects[arm].loc.x = 3.0f * (float)c;
    }
    rig_set_parallel(&s, getenv("RP_SERIAL") ? RIG_PARALLEL_OFF : RIG_PARALLEL_AUTO);
    printf("montado\n");
    anim_evaluate_scene(&s, 1.0f);
    RigStats st = rig_stats(&s);
    printf("%d rigs: %d nós, %d threads\n", copies, st.nodes, tl_pool_threads());
    const int frames = 400;
    const char* names[3] = { "automático", "serial", "paralelo" };
    for (int round = 0; round < 2; round++)
        for (int mode = RIG_PARALLEL_AUTO; mode <= RIG_PARALLEL_ON; mode++) {
            rig_set_parallel(&s, mode);
            double t0 = tl_time_seconds();
            for (int f = 0; f < frames; f++) anim_evaluate_scene(&s, (float)(1 + f % 48));
            double t_play = (tl_time_seconds() - t0) * 1000.0 / frames;
            t0 = tl_time_seconds();
            for (int f = 0; f < frames; f++) rig_evaluate(&s);
            double t_idle = (tl_time_seconds() - t0) * 1000.0 / frames;
            printf("%-11s reprodução %.3f ms/quadro (grafo %s), parado %.4f ms\n", names[mode], t_play,
                   rig_stats(&s).parallel ? "paralelo" : "serial", t_idle);
        }
    scene_clear(&s);
    return 0;
}

// The parallel evaluation gives the serial one's poses, bit for bit, frame after frame.
static void test_rigperf_parallel(void) {
    printf("rigperf: avaliação paralela igual à serial (bit a bit)\n");
    static Scene a, b;
    scene_init_empty(&a);
    scene_init_empty(&b);
    for (int c = 0; c < 3; c++) {
        bench_rig_build(&a);
        bench_rig_build(&b);
    }
    rig_set_parallel(&a, RIG_PARALLEL_OFF);
    rig_set_parallel(&b, RIG_PARALLEL_ON);
    size_t cap = 3 * 300 * 16;
    float* pa = malloc(sizeof *pa * cap);
    float* pb = malloc(sizeof *pb * cap);
    bool same = pa && pb, ran_parallel = true;
    int frames = 0;
    for (int f = 1; f <= 60 && same; f++, frames++) {
        anim_evaluate_scene(&a, (float)f);
        anim_evaluate_scene(&b, (float)f);
        ran_parallel &= rig_stats(&b).parallel;
        size_t na = rp_poses(&a, pa, cap), nb = rp_poses(&b, pb, cap);
        same = na == nb && memcmp(pa, pb, sizeof *pa * na) == 0;
        for (int p = 0; p < a.rig.prop_count && same; p++)
            same = memcmp(&a.rig.props[p].value, &b.rig.props[p].value, sizeof(float)) == 0;
    }
    CHECK(ran_parallel && !rig_stats(&a).parallel, "uma cena em paralelo, a outra serial");
    CHECK(same, "poses e propriedades iguais bit a bit em %d quadros (%d nós)", frames, rig_stats(&b).nodes);
    // dragging one control: only its part of the graph again, same result
    Armature* aa = object_armature(&a, &a.objects[0]);
    Armature* ab = object_armature(&b, &b.objects[0]);
    int ik = armature_find_bone(aa, "limb0_ik");
    aa->bones[ik].loc.x += 0.2f;
    ab->bones[ik].loc.x += 0.2f;
    rig_evaluate(&a);
    rig_evaluate(&b);
    size_t na = rp_poses(&a, pa, cap), nb = rp_poses(&b, pb, cap);
    CHECK(na == nb && memcmp(pa, pb, sizeof *pa * na) == 0 && rig_stats(&a).evaluated == rig_stats(&b).evaluated,
          "arrastando um controle: o mesmo resultado e os mesmos %d nós avaliados", rig_stats(&b).evaluated);
    // the automatic mode keeps idle frames serial
    rig_set_parallel(&b, RIG_PARALLEL_AUTO);
    rig_evaluate(&b);
    rig_evaluate(&b);
    CHECK(!rig_stats(&b).parallel && rig_stats(&b).evaluated == 0, "parado: serial e nenhum nó avaliado");
    free(pa);
    free(pb);
    scene_clear(&a);
    scene_clear(&b);
}

static bool rp_has_issue(const RigIssue* is, int n, int kind, int bone) {
    for (int i = 0; i < n; i++)
        if (is[i].kind == kind && (bone < 0 || is[i].bone == bone)) return true;
    return false;
}

// Check Rig: every kind of problem is found, and the fixable ones are fixed.
static void test_rigperf_check(void) {
    printf("rigperf: verificar rig (cada problema detectado e corrigido) e limitar influências\n");
    static Scene s;
    scene_init_empty(&s);
    int mo;
    int arm = rp_small_scene(&s, false, 4, &mo);
    Armature* a = object_armature(&s, &s.objects[arm]);
    Mesh* m = &s.meshes[s.objects[mo].mesh];
    scene_evaluate(&s, -1);
    RigIssue is[64];
    int n = rig_check(&s, arm, 4, is, 64);
    // clean, but for bone 2's uneven scale (its children inherit it)
    int others = 0;
    for (int i = 0; i < n; i++) others += is[i].kind != RIGCHK_NONUNIFORM_SCALE;
    CHECK(others == 0 && rp_has_issue(is, n, RIGCHK_NONUNIFORM_SCALE, 2) && !rp_has_issue(is, n, RIGCHK_NONUNIFORM_SCALE, 1),
          "rig limpo: só a escala não uniforme do osso 2 e filhos (%d itens)", n);
    // break it in every way
    int b1 = 1, b4 = 4;
    int k = bone_constraint_add(&a->bones[b1], CON_COPY_LOCATION);
    snprintf(a->bones[b1].cons[k].target, TL_BONE_NAME_LEN, "%s", a->bones[b4].name);
    k = bone_constraint_add(&a->bones[b4], CON_COPY_LOCATION); // b4 is below b1: a cycle
    snprintf(a->bones[b4].cons[k].target, TL_BONE_NAME_LEN, "%s", a->bones[b1].name);
    k = bone_constraint_add(&a->bones[3], CON_COPY_ROTATION);
    snprintf(a->bones[3].cons[k].target, TL_BONE_NAME_LEN, "nao.existe");
    int d = rig_driver_add(&s, arm, a->bones[5].name, CH_LOC_Z, NULL);
    s.rig.drivers[d].type = DRIVER_EXPR;
    snprintf(s.rig.drivers[d].expr, sizeof s.rig.drivers[d].expr, "1 +");
    int ctrl = armature_find_bone(a, "ctrl");
    a->bones[ctrl].deform = true; // a control deforming: it gets weights below
    int def_empty = armature_add_bone(a, "DEF-vazio", v3(2, 0, 0), v3(2, 0, 1));
    int gc = mesh_vgroup_add(m, "ctrl");
    int gj = mesh_vgroup_add(m, "Lixo");
    for (uint32_t v = 0, added = 0; v < m->vert_count && added < 40; v++) { // 40 over the limit: a 5th group
        int in = 0;
        for (int g = 0; g < gc; g++) in += m->vgroups[g].w[v] > 0.0f;
        if (in == 4) mesh_set_weight(m, gc, v, 0.3f), added++;
    }
    for (uint32_t v = 100; v < 110; v++) m->vgroups[0].w[v] *= 0.5f;           // not normalized
    for (uint32_t v = 200; v < 205; v++) mesh_set_weight(m, gj, v, 1.0f);     // the orphan group's
    mesh_weights_changed(m);
    rig_touch(&s);
    a->revision++;
    scene_evaluate(&s, -1);
    n = rig_check(&s, arm, 4, is, 64);
    CHECK(rp_has_issue(is, n, RIGCHK_CYCLE, b1) && rp_has_issue(is, n, RIGCHK_CYCLE, b4), "ciclo detectado nos dois ossos");
    CHECK(rp_has_issue(is, n, RIGCHK_NO_TARGET, 3), "restrição sem alvo");
    CHECK(rp_has_issue(is, n, RIGCHK_DRIVER_ERROR, -1), "driver com erro");
    CHECK(rp_has_issue(is, n, RIGCHK_CTRL_DEFORMS, ctrl), "controle deformando");
    CHECK(rp_has_issue(is, n, RIGCHK_DEF_NO_WEIGHTS, def_empty), "osso de deformação sem pesos");
    CHECK(rp_has_issue(is, n, RIGCHK_NONUNIFORM_SCALE, 2), "escala não uniforme");
    uint32_t over = 0, unnorm = 0;
    for (int i = 0; i < n; i++) {
        if (is[i].kind == RIGCHK_OVER_LIMIT) over = is[i].count;
        if (is[i].kind == RIGCHK_NOT_NORMALIZED) unnorm = is[i].count;
    }
    CHECK(over > 0 && over <= 40, "vértices acima do limite (%u)", over);
    CHECK(unnorm >= 10, "pesos que não somam 1 (%u vértices)", unnorm);
    CHECK(rp_has_issue(is, n, RIGCHK_ORPHAN_GROUP, -1), "grupo sem osso de deformação");
    CHECK(rig_check_is_error(is[0].kind), "erros primeiro");
    // selecting the vertices of an item
    RigIssue sel = { RIGCHK_OVER_LIMIT, mo, -1, -1, -1, -1, 0, true };
    CHECK(rig_check_select_vertices(&s, &sel, 4) == over && mesh_selected_vert_count(m) == over, "clicar seleciona os vértices");
    // fix everything fixable, again until nothing changes (a fix may move the group indices)
    int fixed = 0;
    for (int round = 0; round < 8; round++) {
        n = rig_check(&s, arm, 4, is, 64);
        int i = 0;
        while (i < n && !is[i].fixable) i++;
        if (i == n) break;
        fixed += rig_check_fix(&s, &is[i], 4);
        scene_evaluate(&s, -1);
    }
    n = rig_check(&s, arm, 4, is, 64);
    bool any_fixable = false;
    for (int i = 0; i < n; i++) any_fixable |= is[i].fixable;
    CHECK(!any_fixable && fixed >= 5, "corrigir: nada corrigível sobra (%d correções)", fixed);
    CHECK(!a->bones[ctrl].deform && !a->bones[def_empty].deform && mesh_vgroup_find(m, "Lixo") < 0,
          "controle e osso vazio deixam de deformar, grupo órfão removido");
    CHECK(rp_has_issue(is, n, RIGCHK_CYCLE, b1) && rp_has_issue(is, n, RIGCHK_NO_TARGET, 3), "os erros sem correção ficam");
    // Limit Total on its own
    int g5 = mesh_vgroup_add(m, "extra");
    mesh_set_weight(m, g5, 7, 0.05f);
    for (int g = 0; g < 4 && g < m->vgroup_count; g++) mesh_set_weight(m, g, 7, 0.2f + 0.1f * g);
    CHECK(mesh_weights_limit_total(m, 4, NULL, false) >= 1, "limitar total");
    int cnt = 0;
    for (int g = 0; g < m->vgroup_count; g++) cnt += m->vgroups[g].w[7] > 0.0f;
    CHECK(cnt == 4 && m->vgroups[g5].w[7] == 0.0f, "o menor peso sai, ficam 4");
    mesh_weights_normalize(m, NULL, false);
    float sum = 0;
    for (int g = 0; g < m->vgroup_count; g++) sum += m->vgroups[g].w[7];
    CHECK(fabsf(sum - 1.0f) < 1e-5f, "normalizar: soma 1 (%.6f)", sum);
    scene_clear(&s);
}
