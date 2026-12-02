// Animated fur: a character (a body bent by a three-bone chain) with fur by the million, played in every view
// (tlender_tests bench-fur, fur, fur-scene). Included by test_core.c after test_hair.c and test_realtime.c.
#include "hair_psys.h"
#include "hair_render.h"

// The body: a capsule-like UV sphere (2 m tall) skinned to a chain of three bones bending back and forth over 48 frames;
// fur on it (`strands` children, `dyn`: the realistic solver on the guides). Returns the hair object, *body the body.
static int fur_character(Scene* s, int strands, bool dyn, int* body_out) {
    scene_init_empty(s);
    int body = scene_add_uv_sphere(s, 96, 48, 0.5f, v3(0, 0, 1.0f));
    scene_rename_object(s, body, "Corpo");
    Mesh* m = &s->meshes[s->objects[body].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v].z = 1.0f + (m->co[v].z - 1.0f) * 2.0f;
    mesh_rebuild(m);
    int arm = scene_add_armature(s, v3(0, 0, 0));
    scene_rename_object(s, arm, "Rig");
    Armature* a = object_armature(s, &s->objects[arm]);
    a->bones[0].head = v3(0, 0, 0.0f);
    a->bones[0].tail = v3(0, 0, 0.7f);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "B0");
    int b1 = armature_add_bone(a, "B1", v3(0, 0, 0.7f), v3(0, 0, 1.4f));
    int b2 = armature_add_bone(a, "B2", v3(0, 0, 1.4f), v3(0, 0, 2.0f));
    armature_set_bone_parent(a, b1, 0, true);
    armature_set_bone_parent(a, b2, b1, true);
    armature_update(a);
    const char* names[3] = { "B0", "B1", "B2" };
    int g[3];
    for (int k = 0; k < 3; k++) g[k] = mesh_vgroup_add(m, names[k]);
    for (uint32_t v = 0; v < m->vert_count; v++) { // smooth weights along the height
        float z = m->co[v].z, c[3] = { 0.35f, 1.05f, 1.7f }, w[3], sum = 0;
        for (int k = 0; k < 3; k++) {
            float d = (z - c[k]) / 0.45f;
            w[k] = expf(-d * d), sum += w[k];
        }
        for (int k = 0; k < 3; k++) m->vgroups[g[k]].w[v] = w[k] / sum;
    }
    m->weight_revision++;
    s->objects[body].deform_modifier = true;
    s->objects[body].deform_armature = arm;
    float ang[3] = { -0.5f, 0.6f, -0.5f };
    int frames[3] = { 1, 24, 48 };
    for (int k = 0; k < 3; k++)
        for (int b = 1; b < 3; b++) {
            float q[4];
            quat_from_axis_angle(v3(1, 0, 0), ang[k] * (b == 1 ? 1.0f : 0.7f), q);
            memcpy(a->bones[b].quat, q, sizeof q);
            armature_update(a);
            anim_key_bone(s, arm, b, (float)frames[k], KEY_ROT, 0, 0);
        }
    for (int b = 0; b < 3; b++) quat_identity(a->bones[b].quat);
    armature_update(a);
    s->frame_start = 1, s->frame_end = 48;
    int ho = -1;
    Hair* h = th_hair(s, body, HAIR_PRESET_FUR, &ho);
    if (h) {
        h->dist_mode = HAIR_DIST_COUNT;
        h->count = strands;
        h->dyn.on = dyn;
        hair_changed(h);
    }
    int cam = scene_add_camera(s, v3(0.0f, -4.5f, 1.2f), v3(TL_DEG2RAD(88.0f), 0.0f, 0.0f));
    (void)cam;
    int sun = scene_add_light_type(s, v3(2, -3, 5), LIGHT_SUN);
    if (sun >= 0) {
        s->objects[sun].rot = v3(TL_DEG2RAD(40.0f), TL_DEG2RAD(15.0f), TL_DEG2RAD(20.0f));
        s->objects[sun].light_power_w = 4.0f;
    }
    scene_evaluate(s, -1);
    if (body_out) *body_out = body;
    return ho;
}

static void fur_play_frame(Scene* s, int f) {
    scene_hair_catch_up(s, f);
    sim_catch_up(s, f);
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// tlender_tests bench-fur [millions] [dyn 0|1] [views: s r x t]: the character played over 48 frames; per frame, the
// scene's evaluation, the Solid view's strands on the GPU, the Rendered view's scene (path tracer: its build and the GPU
// job) and the Real-Time engine's update.
static int bench_fur(int argc, char** argv) {
    double millions = argc > 2 ? atof(argv[2]) : 1.0;
    int dyn = argc > 3 ? atoi(argv[3]) : 0;
    const char* views = argc > 4 ? argv[4] : "srt";
    char err[256] = "";
    bool gpu = test_gpu_device(err, sizeof err);
    HairDevice d;
    bool dev = gpu && hair_device_init(&d, g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    if (gpu) hair_sim_gpu_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    static Scene s;
    int body = -1;
    int ho = fur_character(&s, (int)(millions * 1e6), dyn != 0, &body);
    s.gpu_skinning = true;
    Hair* h = object_hair(&s, &s.objects[ho]);
    hair_runtime(h, th_rest(&s, h));
    printf("pelagem: %d fios (%.0f%% na viewport, %d segmentos na viewport, %d no render), %u guias, dinâmica %s\n", h->count,
           h->display_fraction * 100.0f, h->segments_view, h->segments_render, h->guides.count, dyn ? "ligada" : "desligada");
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), 960, 540, &cam);
    // Evaluation + Solid
    if (strchr(views, 's')) {
        double ev = 0, ev_w = 0, gs = 0, gw = 0, gms_sum = 0, prof[5] = { 0 };
        for (int f = 1; f <= 48; f++) {
            double t0 = tl_time_seconds();
            fur_play_frame(&s, f);
            const HairEvalProfile* hp = hair_eval_profile();
            if (f > 2) prof[0] += hp->runtime_ms, prof[1] += hp->targets_ms, prof[2] += hp->surface_ms, prof[3] += hp->sim_ms, prof[4] += hp->back_ms;
            double t = (tl_time_seconds() - t0) * 1e3;
            if (f > 2) ev += t, ev_w = t > ev_w ? t : ev_w;
            if (dev) {
                const vec3* def = NULL;
                const Mesh* rest = hair_rest_mesh(&s, h, &def, NULL);
                double w0 = tl_time_seconds(), gms = 0;
                hair_gpu_run(&d, h, rest, def, NULL, &gms);
                double gt = (tl_time_seconds() - w0) * 1e3;
                if (f > 2) gs += gt, gw = gt > gw ? gt : gw, gms_sum += gms;
            }
        }
        printf("BENCH fur Sólido: avaliação %.2f ms/quadro (pior %.1f); fios na GPU %.2f ms/quadro (pior %.1f; compute %.2f ms)\n",
               ev / 46, ev_w, gs / 46, gw, gms_sum / 46);
        printf("      hair: runtime %.2f, alvos %.2f, superfície %.2f, solver %.2f, volta %.2f ms/quadro\n", prof[0] / 46, prof[1] / 46, prof[2] / 46, prof[3] / 46, prof[4] / 46);
    }
    // Rendered (path tracer viewport): the scene the viewport builds each frame, with the app's hair budgets (stopped and
    // playing; TLENDER_FUR_NOBUDGET: none, as before)
    if (strchr(views, 'r') && gpu) {
        uint32_t budgets[2] = { 4000000, 1000000 };
        for (int b = 0; b < 2; b++) {
            hair_render_viewport = true;
            hair_viewport_tri_budget = getenv("TLENDER_FUR_NOBUDGET") ? 0 : budgets[b];
            double bsum = 0, jsum = 0, worst = 0;
            uint32_t tris = 0;
            for (int f = 1; f <= 8; f++) {
                fur_play_frame(&s, f * 3);
                double t0 = tl_time_seconds();
                RenderScene rs;
                bool ok = render_scene_build_ex(&s, &cam, 1, &rs, err, sizeof err);
                double t1 = tl_time_seconds();
                if (ok) tris = rs.ntris, render_scene_free(&rs);
                GpuRenderJob* j = gpu_render_create(&g_gpu, &s, &cam, 1, err, sizeof err);
                if (j) {
                    gpu_render_wait(j);
                    gpu_render_free(j);
                }
                double t2 = tl_time_seconds();
                if (f > 1) bsum += t1 - t0, jsum += t2 - t1, worst = fmax(worst, t2 - t0);
            }
            hair_render_viewport = false;
            printf("BENCH fur Renderizado (path tracer, %s): %u triângulos; cena %.0f ms, job da GPU (cena + BVH + 1 amostra) "
                   "%.0f ms por quadro (pior %.0f ms no total)\n", hair_viewport_tri_budget ? (b ? "tocando" : "parado") : "sem orçamento",
                   tris, bsum / 7 * 1e3, jsum / 7 * 1e3, worst * 1e3);
            hair_viewport_tri_budget = 0;
            if (getenv("TLENDER_FUR_NOBUDGET")) break;
        }
    }
    // Real-Time
    if (strchr(views, 't') && gpu) {
        s.render.engine = RENDER_ENGINE_REALTIME;
        rt_test_device();
        rt_wait_modules();
        RtView* v = rt_view_create(&g_gpu, err, sizeof err);
        fur_play_frame(&s, 1);
        if (!v || !rt_view_set_scene(v, &s, &cam, err, sizeof err)) {
            printf("erro: %s\n", err);
        } else {
            RtFrameParams fp;
            memset(&fp, 0, sizeof fp);
            fp.cam = cam;
            fp.set = s.render.rt;
            fp.view = render_color_view(&s.render);
            for (int i = 0; i < 4; i++) rt_view_frame(v, &fp);
            rt_view_wait(v);
            double ss = 0, sw = 0, fs = 0, gsum = 0;
            int rebuilt = 0, gn = 0;
            for (int f = 2; f <= 25; f++) {
                fur_play_frame(&s, f);
                double t0 = tl_time_seconds();
                RtSyncInfo si;
                rt_view_sync(v, &s, &cam, &si, err, sizeof err);
                double t1 = tl_time_seconds();
                rt_view_frame(v, &fp);
                rt_view_wait(v);
                double t2 = tl_time_seconds();
                rebuilt += si.rebuilt;
                if (f > 3) {
                    ss += t1 - t0, sw = fmax(sw, t1 - t0), fs += t2 - t1;
                    RtStats st;
                    rt_view_stats(v, &st);
                    if (st.gpu_ms > 0) gsum += st.gpu_ms, gn++;
                }
            }
            RtStats st;
            rt_view_stats(v, &st);
            printf("BENCH fur Tempo real: %u triângulos; atualização do motor %.1f ms/quadro (pior %.0f), quadro %.1f ms "
                   "(GPU %.1f ms); %d conversões em 24 quadros\n", st.triangles, ss / 22 * 1e3, sw * 1e3, fs / 22 * 1e3,
                   gn ? gsum / gn : 0.0, rebuilt);
        }
        if (v) rt_view_free(v);
        rt_device_release(&g_gpu);
    }
    if (dev) hair_device_destroy(&d);
    hair_sim_gpu_detach();
    scene_clear(&s);
    if (gpu) gpu_device_destroy(&g_gpu);
    return 0;
}

static int fur_scene_file(const char* path, double millions, bool dyn) {
    static Scene s;
    fur_character(&s, (int)(millions * 1e6), dyn, NULL);
    View3D v;
    view3d_init(&v);
    s.render.engine = RENDER_ENGINE_REALTIME; // the Real-Time engine in the Rendered view: the fur as the engine updates it
    v.shading = VP_RENDERED;
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// tlender_tests blend-struct <file.blend> <struct...>: the SDNA members of structs as the file declares them.
static int blend_struct_dump(int argc, char** argv) {
    BlendFile f;
    char err[256] = "";
    if (!blend_open(&f, argv[2], err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    for (int i = 3; i < argc; i++) {
        const BlendStruct* st = blend_struct_by_name(&f, argv[i]);
        if (!st) {
            printf("%s: não existe\n", argv[i]);
            continue;
        }
        printf("%s (%d bytes):", st->name, st->size);
        for (int k = 0; k < st->field_count; k++)
            printf(" %s %s;", blend_type_name(&f, st->fields[k].type), st->fields[k].decl);
        printf("\n");
    }
    blend_close(&f);
    return 0;
}

// --- Import from Blender: tests/data/fur/fur_vNNN.{blend,txt} (tools/fur_blend_ref.py) --------------------------------

// The value of key=... in a ;-separated list ("" when missing)
static const char* fur_kv(const char* list, const char* key, char* out, size_t cap) {
    out[0] = '\0';
    size_t kl = strlen(key);
    for (const char* p = list; p && *p;) {
        const char* e = strchr(p, ';');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n > kl && strncmp(p, key, kl) == 0 && p[kl] == '=') {
            snprintf(out, cap, "%.*s", (int)(n - kl - 1), p + kl + 1);
            return out;
        }
        p = e ? e + 1 : NULL;
    }
    return out;
}
static float fur_kvf(const char* list, const char* key) {
    char v[64];
    return (float)atof(fur_kv(list, key, v, sizeof v));
}

// The world positions of a hair's guide curve c
static int fur_guide_world(const Scene* s, const Hair* h, uint32_t c, vec3* out, int cap) {
    int si = hair_surface_object(s, h);
    mat4 w = si >= 0 ? object_matrix(&s->objects[si]) : mat4_identity();
    int n = 0;
    for (uint32_t p = h->guides.start[c]; p < h->guides.start[c + 1] && n < cap; p++) out[n++] = mat4_mul_point(w, h->guides.pts[p]);
    return n;
}

// Largest distance between the guides of h (world) and the reference lines `tag` ("cp" or "hk": index, then xyz...)
static float fur_compare_guides(const Scene* s, const Hair* h, FILE* f, const char* tag, int* compared) {
    static char line[16384];
    float worst = 0.0f;
    *compared = 0;
    rewind(f);
    size_t tl = strlen(tag);
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, tag, tl) != 0 || line[tl] != ' ') continue;
        char* p = line + tl + 1;
        int c = (int)strtol(p, &p, 10);
        if (c < 0 || (uint32_t)c >= h->guides.count) {
            worst = 1e9f;
            continue;
        }
        vec3 got[64];
        int n = fur_guide_world(s, h, (uint32_t)c, got, 64);
        for (int k = 0; k < n; k++) {
            vec3 want;
            want.x = strtof(p, &p), want.y = strtof(p, &p), want.z = strtof(p, &p);
            float e = v3_len(v3_sub(got[k], want));
            if (getenv("TLENDER_FUR_DEBUG") && e > 1e-3f && k == 2) printf("    [%s %d ponto %d: erro %.3f]\n", tag, c, k, e);
            worst = fmaxf(worst, e);
        }
        while (*p == ' ') p++;
        if (*p && *p != '\n' && *p != '\r') worst = 1e9f; // more points in the file
        (*compared)++;
    }
    return worst;
}

static void test_fur_blend_import(void) {
    const char* versions[] = { "v400", "v402", "v405", "v500", "v501" };
    for (int vi = 0; vi < 5; vi++) {
        char bpath[600], tpath[600];
        snprintf(bpath, sizeof bpath, "%s/tests/data/fur/fur_%s.blend", TLENDER_SOURCE_DIR, versions[vi]);
        snprintf(tpath, sizeof tpath, "%s/tests/data/fur/fur_%s.txt", TLENDER_SOURCE_DIR, versions[vi]);
        FILE* f = fopen(tpath, "r");
        CHECK(f != NULL, "fur %s: referência %s", versions[vi], tpath);
        if (!f) continue;
        static Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        char err[256] = "";
        bool ok = blend_import_file(&s, bpath, &opt, &imp, err, sizeof err);
        CHECK(ok, "fur %s: importar (%s)", versions[vi], err);
        if (!ok) {
            fclose(f);
            continue;
        }
        char rep[1024];
        blend_import_report(&imp, rep, sizeof rep);
        // The Curves hair
        int po = bi_find_object(&s, "Pelos");
        Hair* h = po >= 0 ? object_hair(&s, &s.objects[po]) : NULL;
        CHECK(h != NULL, "fur %s: objeto Curves vira hair (%s)", versions[vi], rep);
        if (h) {
            int n = 0;
            float d = fur_compare_guides(&s, h, f, "cp", &n);
            CHECK(h->guides.count == 48 && n == 48 && d < 1e-4f, "fur %s: guias do Curves no mundo (%u guias, %d comparadas, pior %.2g m)",
                  versions[vi], h->guides.count, n, d);
            CHECK(strcmp(h->surface, "Cabeca") == 0 && s.objects[po].parent == bi_find_object(&s, "Cabeca"),
                  "fur %s: superfície e pai do hair (%s)", versions[vi], h->surface);
            CHECK(fabsf(h->radius_root - 0.004f) < 1e-5f && fabsf(h->radius_tip - 0.004f * (1.0f - 0.18f * 4)) < 1e-5f,
                  "fur %s: raio na raiz e na ponta (%g, %g)", versions[vi], h->radius_root, h->radius_tip);
            CHECK(h->children && h->dist_mode == HAIR_DIST_DENSITY && fabsf(h->density - 2000.0f) < 1e-3f,
                  "fur %s: Interpolate Hair Curves vira os filhos (densidade %g)", versions[vi], h->density);
            int attached = 0;
            for (uint32_t c = 0; c < h->guides.count; c++) attached += h->guides.tri[c] != UINT32_MAX;
            CHECK(attached == (int)h->guides.count, "fur %s: guias presas na superfície (%d)", versions[vi], attached);
        }
        // The legacy hair system
        int lo = bi_find_object(&s, "Pelagem");
        Hair* lh = lo >= 0 ? object_hair(&s, &s.objects[lo]) : NULL;
        CHECK(lh != NULL, "fur %s: sistema de partículas Hair vira hair", versions[vi]);
        static char line[16384], psys[4096], em[4096];
        psys[0] = em[0] = '\0';
        rewind(f);
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "psys Pele Pelagem ", 18) == 0) snprintf(psys, sizeof psys, "%s", line + 18);
            if (strncmp(line, "psys Emissor Faiscas ", 21) == 0) snprintf(em, sizeof em, "%s", line + 21);
        }
        if (lh) {
            int n = 0;
            float d = fur_compare_guides(&s, lh, f, "hk", &n);
            CHECK(lh->guides.count == 120 && n == 120 && d < 1e-4f, "fur %s: chaves do hair legado no mundo (%u guias, %d, pior %.2g m)",
                  versions[vi], lh->guides.count, n, d);
            CHECK(lh->children && lh->count == 120 * (int)fur_kvf(psys, "rendered_child_count") &&
                      fabsf(lh->display_fraction - fur_kvf(psys, "child_percent") / fur_kvf(psys, "rendered_child_count")) < 1e-4f,
                  "fur %s: filhos interpolados (%d, fração %g)", versions[vi], lh->count, lh->display_fraction);
            CHECK(lh->segments_render == 16 && lh->segments_view == 8, "fur %s: passos de render e de exibição (%d, %d)", versions[vi],
                  lh->segments_render, lh->segments_view);
            float rr = 0.5f * fur_kvf(psys, "root_radius") * fur_kvf(psys, "radius_scale");
            CHECK(fabsf(lh->radius_root - rr) < 1e-6f, "fur %s: raio da raiz (%g, esperado %g)", versions[vi], lh->radius_root, rr);
            // the Blender particle system itself makes the strands (hair_psys.h; strand by strand in `psys-hair`)
            const HairPsys* hp = lh->psys;
            CHECK(hp && hair_psys_active(lh) && fabsf(hp->clumpfac - fur_kvf(psys, "clump_factor")) < 1e-5f &&
                      hp->kink == HPSYS_KINK_CURL && fabsf(hp->kink_amp - fur_kvf(psys, "kink_amplitude")) < 1e-5f &&
                      fabsf(hp->kink_freq - fur_kvf(psys, "kink_frequency")) < 1e-5f && lh->mod_count == 0,
                  "fur %s: clump e kink curl ficam no sistema de partículas do Blender", versions[vi]);
        }
        // The emitter
        int eo = bi_find_object(&s, "Emissor");
        int sys = -1;
        for (int k = 0; k < s.particles.count; k++)
            if (s.particles.systems[k].object == eo) sys = k;
        CHECK(sys >= 0, "fur %s: sistema emissor importado", versions[vi]);
        if (sys >= 0) {
            const ParticleSystem* ps = &s.particles.systems[sys];
            const ParticleSettings* st = &s.particles.settings[ps->settings];
            struct { const char* key; float got; } kv[] = {
                { "count", (float)st->count }, { "frame_start", st->frame_start }, { "frame_end", st->frame_end },
                { "lifetime", st->lifetime }, { "lifetime_random", st->lifetime_random }, { "normal_factor", st->normal_factor },
                { "factor_random", st->factor_random }, { "object_factor", st->object_factor }, { "tangent_factor", st->tangent_factor },
                { "mass", st->mass }, { "particle_size", st->particle_size }, { "size_random", st->size_random },
                { "drag_factor", st->drag_factor }, { "brownian_factor", st->brownian_factor }, { "damping", st->damping },
                { "timestep", st->timestep }, { "subframes", (float)st->subframes }, { "use_rotations", (float)st->use_rotations },
                { "emit_from", (float)st->emit_from }, { "seed", (float)ps->seed },
            };
            for (size_t k = 0; k < sizeof kv / sizeof kv[0]; k++)
                CHECK(fabsf(kv[k].got - fur_kvf(em, kv[k].key)) < 1e-4f, "fur %s: emissor %s (%g, esperado %g)", versions[vi], kv[k].key,
                      kv[k].got, fur_kvf(em, kv[k].key));
            CHECK(st->render_type == PART_RENDER_OBJECT && st->instance_object == bi_find_object(&s, "Gota"),
                  "fur %s: renderizar como o objeto Gota", versions[vi]);
        }
        // The scene evaluates and makes the strands
        scene_evaluate(&s, -1);
        if (lh) {
            vec3* pts = NULL;
            uint32_t ns = hair_eval_strands(lh, hair_rest_mesh(&s, lh, NULL, NULL), NULL, 4, false, true, &pts, NULL);
            CHECK(ns == (uint32_t)lh->count, "fur %s: fios do hair legado (%u)", versions[vi], ns);
            free(pts);
        }
        blend_import_free(&imp);
        scene_clear(&s);
        fclose(f);
    }
}


// --- The Real-Time engine: the fur as a level of its own, its ribbons made on the GPU ------------------------------------
// The character played: every frame updates the hair in place (no conversion; the body by the engine's GPU skinning, or
// the CPU's corners), the hair's triangles follow the body, and the last frame matches the scene converted again.
static void test_fur_realtime(bool cpu_deform) {
    if (!g_gpu_ok) return;
    if (cpu_deform) _putenv("TLENDER_RT_CPU_DEFORM=1");
    static Scene s;
    int body = -1;
    int ho = fur_character(&s, 30000, false, &body);
    Hair* h = object_hair(&s, &s.objects[ho]);
    h->lod = false; // the same ribbons as the conversion's (no level of detail): comparable to the scene converted again
    hair_changed(h);
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.gpu_skinning = !cpu_deform;
    rt_wait_modules();
    RenderCamera cam;
    RtFrameParams fp;
    fur_play_frame(&s, 1);
    RtView* v = rt_test_view(&s, &cam, 192, 108, &fp);
    CHECK(v != NULL, "fur rt%s: vista criada", cpu_deform ? " (CPU)" : "");
    if (!v) {
        if (cpu_deform) _putenv("TLENDER_RT_CPU_DEFORM=");
        scene_clear(&s);
        return;
    }
    char err[256] = "";
    int rebuilt = 0, deformed = 0;
    double worst = 0.0;
    for (int f = 2; f <= 14; f++) {
        fur_play_frame(&s, f);
        double t0 = tl_time_seconds();
        RtSyncInfo si;
        bool ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        if (f > 2) worst = fmax(worst, tl_time_seconds() - t0); // the first builds the skinning tables, the hair device
        rt_view_frame(v, &fp);
        rebuilt += !ok || si.rebuilt;
        deformed += si.deformed >= 2; // the body and its hair
    }
    RtStats st;
    rt_view_stats(v, &st);
    CHECK(rebuilt == 0 && deformed == 13, "fur rt%s: 13 quadros sem converter, corpo e pelagem atualizados (%d conversões, %d)",
          cpu_deform ? " (CPU)" : "", rebuilt, deformed);
    CHECK(worst < 0.05, "fur rt%s: atualizar o motor é barato (pior %.1f ms)", cpu_deform ? " (CPU)" : "", worst * 1e3);
    double be = rt_vs_fresh(v, &s, &cam, &fp, 24, cpu_deform ? "fur_cpu" : "fur");
    printf("  fur rt%s: %u triângulos; contra a cena convertida de novo: blocos %.1f%%\n", cpu_deform ? " (CPU)" : "", st.triangles,
           be * 100.0);
    CHECK(be < 0.04, "fur rt%s: a pelagem animada bate com a cena convertida de novo (blocos %.1f%%)", cpu_deform ? " (CPU)" : "",
          be * 100.0);
    // the camera moves: the ribbons face it again without a conversion
    cam.pos = v3_add(cam.pos, v3(0.8f, 0.0f, 0.3f));
    fp.cam = cam;
    RtSyncInfo si;
    bool ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    CHECK(ok && !si.rebuilt && si.deformed == 1, "fur rt%s: a câmera move as fitas sem converter (convertida %d, deformados %d)",
          cpu_deform ? " (CPU)" : "", si.rebuilt, si.deformed);
    // a setting of the hair converts (its count)
    h->count += 1000;
    hair_changed(h);
    ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    CHECK(ok && si.rebuilt, "fur rt%s: mudar a contagem dos fios converte a cena", cpu_deform ? " (CPU)" : "");
    rt_view_free(v);
    if (cpu_deform) _putenv("TLENDER_RT_CPU_DEFORM=");
    scene_clear(&s);
}

static void test_fur_all(void) {
    printf("\n--- fur: importar hair e partículas do .blend ---\n");
    test_fur_blend_import();
    printf("\n--- fur: a pelagem animada no Tempo real ---\n");
    test_fur_realtime(false);
    test_fur_realtime(true);
}
