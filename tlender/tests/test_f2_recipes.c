// S32 (plan part 14): the one-click VFX recipes. Included by test_core.c after test_f2_ocean.c (and test_f2_firelight.c:
// rt_test_device). Mode "recipes": every recipe is made in an empty scene, played on the GPU solvers as it is (no
// setting changed) and rendered by the scene's camera with the GPU path tracer; the effect must be in the picture (the
// image with the effect's objects hidden differs from it).

static double rc_grid_total(Scene* s, int dom, const char* name) {
    const VolumeGridSet* set = volume_object_grids(s, dom);
    const VolumeGrid* g = set ? volume_set_find(set, name) : NULL;
    double t = 0.0;
    for (int l = 0; g && l < g->leaf_count; l++)
        for (int v = 0; v < VG_LEAF_VOXELS; v++) t += g->leaves[l].values[v];
    return t;
}

// The highest voxel with a value over `min` (world z), -1e9 when none
static float rc_grid_top(Scene* s, int dom, const char* name, float min) {
    const VolumeGridSet* set = volume_object_grids(s, dom);
    const VolumeGrid* g = set ? volume_set_find(set, name) : NULL;
    float top = -1e9f;
    for (int l = 0; g && l < g->leaf_count; l++)
        for (int v = 0; v < VG_LEAF_VOXELS; v++)
            if (g->leaves[l].values[v] > min) {
                int k = v / 64;
                vec3 p = mat4_mul_point(g->xform, v3((float)g->leaves[l].origin[0], (float)g->leaves[l].origin[1], (float)(g->leaves[l].origin[2] + k)));
                mat4 wm = object_matrix(&s->objects[dom]);
                const mat4* w = &wm;
                p = mat4_mul_point(*w, p);
                if (p.z > top) top = p.z;
            }
    return top;
}

static bool rc_render(Scene* s, int w, int h, float* out) {
    s->render.res_x = w, s->render.res_y = h, s->render.res_percent = 100;
    s->render.engine = RENDER_ENGINE_RT;
    s->render.samples = 16;
    char err[256] = "";
    GpuRenderJob* job = gpu_render_start(&g_gpu, s, err, sizeof err);
    if (!job) {
        printf("   render: %s\n", err);
        return false;
    }
    gpu_render_wait(job);
    gpu_render_read(job, out, NULL, NULL);
    gpu_render_free(job);
    return true;
}

typedef struct RcResult {
    bool built, ran, rendered, in_picture;
    double diff, mean;
    char what[160];
} RcResult;

static void rc_scene_empty(Scene* s) {
    scene_init_default(s);
    for (int i = s->object_count - 1; i >= 0; i--) s->objects[i].selected = s->objects[i].type == OBJ_MESH;
    int freed[8];
    scene_delete_selected(s, freed, 8); // the default cube goes; the camera and the light stay
}

static void rc_one(int r, RcResult* res) {
    memset(res, 0, sizeof *res);
    static Scene s;
    rc_scene_empty(&s);
    int before = s.object_count;
    char err[256] = "";
    double t0 = tl_time_seconds();
    int o = vfx_recipe_build(&s, r, v3(0, 0, 0), err, sizeof err);
    double tb = tl_time_seconds() - t0;
    res->built = o >= 0 && s.frame_end == vfx_recipe_frames(r);
    if (!res->built) {
        printf("   %s: não foi criada (%s)\n", vfx_recipe_name(r), err);
        scene_clear(&s);
        return;
    }
    // the recipe's frames: a part of them, as the timeline plays
    int play = r == VFX_BUILDING_COLLAPSE ? 48 : r == VFX_BOAT_OCEAN ? 120 : r == VFX_SEA_PARTS ? 40 : r == VFX_EXPLOSION_DEBRIS ? 12 : 30;
    // what each recipe must have done by then
    vec3* start = NULL;
    int npieces = 0;
    if (r == VFX_EXPLOSION_DEBRIS || r == VFX_BUILDING_COLLAPSE) {
        start = malloc(sizeof(vec3) * (size_t)s.object_count);
        for (int i = before; i < s.object_count; i++)
            if (s.objects[i].rigid.type == RB_ACTIVE) start[i] = object_world_pos(&s.objects[i]), npieces++;
    }
    double t1 = tl_time_seconds();
    for (int f = 1; f <= play; f++) {
        lqt_goto(&s, f);
    }
    double ts = tl_time_seconds() - t1;
    switch (r) {
    case VFX_EXPLOSION_DEBRIS:
    case VFX_BUILDING_COLLAPSE: {
        double moved = 0.0, dz = 0.0;
        int n = 0;
        for (int i = before; i < s.object_count; i++)
            if (s.objects[i].rigid.type == RB_ACTIVE) {
                vec3 p = object_world_pos(&s.objects[i]);
                moved += v3_len(v3_sub(p, start[i])), dz += p.z - start[i].z, n++;
            }
        double gas = rc_grid_total(&s, o, "density") + rc_grid_total(&s, o, "flame");
        moved = n ? moved / n : 0.0, dz = n ? dz / n : 0.0;
        snprintf(res->what, sizeof res->what, "%d peças, andaram %.2f m em média (z %.2f m); gás %.0f", npieces, moved, dz, gas);
        res->ran = npieces > 20 && gas > 1.0 && (r == VFX_EXPLOSION_DEBRIS ? moved > 1.0 : dz < -0.5);
        break;
    }
    case VFX_SEA_PARTS: {
        LiquidStats st;
        liquid_stats(&s, o, &st);
        // the corridor: the liquid between the walls' final places (|y| < 1.5 m, away from the ends) against the start
        const LqSim* sim = lq_domain_state_at(&s, o, play);
        int mid = 0;
        for (int p = 0; sim && p < sim->p.count; p++) mid += fabsf(sim->p.py[p]) < 1.5f && fabsf(sim->p.px[p]) < 3.0f;
        float frac = sim && sim->p.count ? (float)mid / (float)sim->p.count : 1.0f;
        snprintf(res->what, sizeof res->what, "%d partículas, %d whitewater; no corredor (|y| < 1,5 m) %.1f%% do líquido (no começo ~37%%)", st.particles,
                 st.whitewater, 100.0f * frac);
        res->ran = st.particles > 1000 && frac < 0.12f;
        break;
    }
    case VFX_FIRE_COLUMN: {
        double flame = rc_grid_total(&s, o, "flame");
        float top = rc_grid_top(&s, o, "flame", 0.05f);
        snprintf(res->what, sizeof res->what, "chama %.0f, até z = %.1f m", flame, top);
        res->ran = flame > 1.0 && top > 3.0f;
        break;
    }
    case VFX_BOAT_OCEAN: {
        OceanStats st;
        ocean_stats(&s, o, &st);
        snprintf(res->what, sizeof res->what, "oceano com %d vértices, %d rastro(s), Hs %.2f m, %.1f ms por quadro", st.verts, st.wakes, st.hs, st.ms_total);
        res->ran = st.verts > 50000 && st.wakes == 1;
        break;
    }
    default: break;
    }
    free(start);
    // the render: the scene's camera; again with the recipe's own objects hidden (the effect must be in the picture)
    int w = 160, h = 90;
    size_t px = (size_t)w * h;
    float* a = malloc(px * 12); // RGB
    float* b = malloc(px * 12);
    if (a && b && rc_render(&s, w, h, a)) {
        bool finite = true;
        double mean = 0.0;
        for (size_t i = 0; i < px * 3; i++) finite &= isfinite(a[i]);
        for (size_t i = 0; i < px; i++) mean += (a[3 * i] + a[3 * i + 1] + a[3 * i + 2]) / 3.0;
        res->mean = mean / (double)px;
        res->rendered = finite && res->mean > 0.002;
        bool* hid = calloc((size_t)s.object_count, 1);
        for (int i = before; i < s.object_count; i++)
            if (!s.objects[i].hide_render && strcmp(s.objects[i].name, TR("Chão")) != 0 && s.objects[i].type != OBJ_LIGHT && s.objects[i].type != OBJ_CAMERA)
                s.objects[i].hide_render = true, hid[i] = true;
        if (rc_render(&s, w, h, b)) {
            double d = 0.0;
            for (size_t i = 0; i < px; i++) d += fabs((a[3 * i] + a[3 * i + 1] + a[3 * i + 2]) - (b[3 * i] + b[3 * i + 1] + b[3 * i + 2])) / 3.0;
            res->diff = d / (double)px;
            res->in_picture = res->diff > 0.005;
        }
        for (int i = before; i < s.object_count; i++)
            if (hid[i]) s.objects[i].hide_render = false;
        free(hid);
        char path[256];
        snprintf(path, sizeof path, "tlender_test_recipe_%d.png", r);
        if (getenv("TLENDER_RECIPE_PNG")) rt_save_png(path, a, w, h);
    }
    free(a), free(b);
    printf("   %s: criada em %.0f ms, %d quadros simulados em %.1f s; %s; render média %.4f, o efeito muda a imagem %.4f\n", vfx_recipe_name(r),
           tb * 1000.0, play, ts, res->what, res->mean, res->diff);
    scene_clear(&s);
}

static void test_f2_recipes_all(void) {
    printf("-- S32: receitas de VFX de um clique\n");
    if (!g_gpu_ok) {
        printf("   sem GPU: pulado\n");
        return;
    }
    char err[256] = "";
    SmokeGpu* sg = smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err);
    if (sg) smoke_gpu_set_default(sg), smoke_sim_force_cpu(false);
    LiquidGpu* keep = liquid_get_gpu();
    LiquidGpu* lg = lqt_gpu();
    liquid_set_gpu(lg);
    for (int r = 0; r < VFX_RECIPE_COUNT; r++) {
        RcResult res;
        rc_one(r, &res);
        CHECK(res.built, "%s: criada (câmera, chão, luz, intervalo de %d quadros)", vfx_recipe_name(r), vfx_recipe_frames(r));
        CHECK(res.ran, "%s: roda sem ajuste (%s)", vfx_recipe_name(r), res.what);
        CHECK(res.rendered && res.in_picture, "%s: renderiza pela câmera da cena com o efeito na imagem (média %.4f, diferença %.4f)", vfx_recipe_name(r),
              res.mean, res.diff);
    }
    liquid_set_gpu(keep);
}
