// Directed simulation (plan item S29): the smoke driven into the shape of an object (a letter), "hold the frame", and
// the velocity brush whose stroke becomes an animated force the simulation follows when it runs again.
// `tlender_tests simdir`; `tlender_tests bench-simdir` is the reference scene (the health panel's k_vfx).

// A letter T as one mesh of two closed boxes (the bar and the stem overlap: the signed distance grid takes the union):
// `w` wide and `h` tall in x / z, `t` thick strokes, `d` deep in y, centered at `at`.
static int sd_letter_t(Scene* s, vec3 at, float w, float h, float t, float d) {
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    vec3 lo[2] = { v3(-0.5f * w, -0.5f * d, 0.5f * h - t), v3(-0.5f * t, -0.5f * d, -0.5f * h) };
    vec3 hi[2] = { v3(0.5f * w, 0.5f * d, 0.5f * h), v3(0.5f * t, 0.5f * d, 0.5f * h - 0.5f * t) };
    static const uint32_t quads[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
    for (int b = 0; b < 2; b++) {
        uint32_t base = m->vert_count;
        for (int k = 0; k < 8; k++) mesh_add_vert(m, v3((k & 1) ? hi[b].x : lo[b].x, (k & 2) ? hi[b].y : lo[b].y, (k & 4) ? hi[b].z : lo[b].z));
        for (int q = 0; q < 6; q++) {
            uint32_t f[4] = { base + quads[q][0], base + quads[q][1], base + quads[q][2], base + quads[q][3] };
            mesh_add_face(m, f, 4);
        }
    }
    mesh_rebuild(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Letra T", at);
    o->mesh = mi;
    return (int)(o - s->objects);
}

// Whether a world point is inside the letter made by sd_letter_t (grown by `grow`).
static bool sd_in_letter(vec3 p, vec3 at, float w, float h, float t, float d, float grow) {
    vec3 q = v3_sub(p, at);
    if (fabsf(q.y) > 0.5f * d + grow) return false;
    bool bar = fabsf(q.x) <= 0.5f * w + grow && q.z >= 0.5f * h - t - grow && q.z <= 0.5f * h + grow;
    bool stem = fabsf(q.x) <= 0.5f * t + grow && q.z >= -0.5f * h - grow && q.z <= 0.5f * h + grow;
    return bar || stem;
}

typedef struct SdSmoke {
    double total;      // density summed over a lattice of the domain
    double in_letter;  // the part of it inside the letter (grown by a cell)
    double filled;     // the part of the letter's lattice points that have smoke
    vec3 centroid;
    double step_ms;
    double total40;    // sd_run_target: the total at frame 40
} SdSmoke;

#define SD_AT v3(0, 0, 1.15f)
#define SD_W 1.1f
#define SD_H 1.2f
#define SD_T 0.3f
#define SD_D 0.3f

static void sd_measure(Scene* s, int dom, SdSmoke* out) {
    memset(out, 0, sizeof *out);
    const VolumeGridSet* set = volume_object_grids(s, dom);
    const VolumeGrid* dens = set ? volume_set_find(set, "density") : NULL;
    if (!dens) return;
    int in_pts = 0, in_filled = 0;
    const int n = 50;
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                vec3 p = v3(-1.0f + 2.0f * ((float)i + 0.5f) / (float)n, -1.0f + 2.0f * ((float)j + 0.5f) / (float)n, 2.0f * ((float)k + 0.5f) / (float)n);
                float d = sdc_density_at(s, dom, dens, p);
                out->total += d;
                out->centroid = v3_add(out->centroid, v3_scale(p, d));
                if (sd_in_letter(p, SD_AT, SD_W, SD_H, SD_T, SD_D, 0.04f)) out->in_letter += d;
                if (sd_in_letter(p, SD_AT, SD_W, SD_H, SD_T, SD_D, -0.02f)) {
                    in_pts++;
                    if (d > 0.02f) in_filled++;
                }
            }
    if (out->total > 0.0) out->centroid = v3_scale(out->centroid, (float)(1.0 / out->total));
    out->filled = in_pts ? (double)in_filled / in_pts : 0.0;
}

// The smoke scene of the tests: a 2 m domain (voxel 4 cm), a sphere emitter low in it. Returns the domain.
static int sd_scene(Scene* s) {
    int dom = smoke_test_scene(s, false);
    VolumeData* v = object_volume(s, &s->objects[dom]);
    v->smoke.voxel_size = 0.04f;
    v->smoke.frame_end = 80;
    v->smoke.smoke_dissipation = 0.0f;
    return dom;
}

static void sd_goto(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static void sd_run_target(bool target, int frames, SdSmoke* out, double* sdf_ms) {
    static Scene s;
    int dom = sd_scene(&s);
    int letter = sd_letter_t(&s, SD_AT, SD_W, SD_H, SD_T, SD_D);
    VolumeData* v = object_volume(&s, &s.objects[dom]);
    s.objects[dom + 1].smoke.frame_start = 1, s.objects[dom + 1].smoke.frame_end = 30; // the emitter: smoke for 30 frames, then none
    if (target) {
        snprintf(v->smoke.target_object, sizeof v->smoke.target_object, "%s", s.objects[letter].name);
        v->smoke.target_start = 1;
        v->smoke.target_full = 8;
    }
    double ms = 0.0, step = 0.0, total40 = 0.0;
    int nms = 0;
    for (int f = 1; f <= frames; f++) {
        sd_goto(&s, f);
        int count = 0;
        double w = 0.0;
        if (smoke_sim_sdf_stats(&s, dom, &count, &w, NULL) && count > 0) ms += w, nms++;
        SimStats st;
        smoke_sim_domain_stats(&s, dom, &st);
        step += st.ms_step;
        if (f == 40) { // the amount once the emitter has stopped and the smoke has gathered
            SdSmoke m;
            sd_measure(&s, dom, &m);
            total40 = m.total;
        }
    }
    sd_measure(&s, dom, out);
    out->total40 = total40;
    out->step_ms = step / frames;
    if (sdf_ms) *sdf_ms = nms ? ms / nms : 0.0;
    scene_clear(&s);
}

static void test_simdir_target(void) {
    printf("-- simulação dirigida: a fumaça forma uma letra (forma-alvo)\n");
    SdSmoke free_run, shaped;
    double sdf_ms = 0.0;
    sd_run_target(false, 70, &free_run, NULL);
    sd_run_target(true, 70, &shaped, &sdf_ms);
    printf("  (emissor ligado nos quadros 1 a 30; medido no quadro 70)\n");
    printf("  sem alvo: %.0f%% da fumaça dentro da letra, %.0f%% da letra preenchida; passo %.2f ms\n", 100.0 * free_run.in_letter / fmax(free_run.total, 1e-9),
           100.0 * free_run.filled, free_run.step_ms);
    printf("  com alvo: %.0f%% da fumaça dentro da letra, %.0f%% da letra preenchida; passo %.2f ms, grade do alvo %.2f ms por quadro\n",
           100.0 * shaped.in_letter / fmax(shaped.total, 1e-9), 100.0 * shaped.filled, shaped.step_ms, sdf_ms);
    CHECK(free_run.total > 0.0 && shaped.total > 0.0, "as duas simulações têm fumaça");
    double in_free = free_run.in_letter / fmax(free_run.total, 1e-9), in_shaped = shaped.in_letter / fmax(shaped.total, 1e-9);
    CHECK(in_shaped > 0.9, "com o alvo, mais de 90%% da fumaça está dentro da letra (%.0f%%; sem alvo %.0f%%)", 100.0 * in_shaped, 100.0 * in_free);
    CHECK(shaped.filled > 0.9 && shaped.filled > free_run.filled + 0.25, "a letra inteira aparece: %.0f%% dos pontos dela têm fumaça (sem alvo %.0f%%)",
          100.0 * shaped.filled, 100.0 * free_run.filled);
    double drift = fabs(shaped.total - shaped.total40) / fmax(shaped.total40, 1e-9);
    CHECK(drift < 0.1, "depois de juntada, a fumaça não some nem aumenta: %.0f no quadro 40, %.0f no 70 (%.1f%%)", shaped.total40, shaped.total,
          100.0 * drift);
    CHECK(shaped.total > 5.0 * free_run.total, "sem alvo a fumaça sai pelo topo do domínio; com alvo ela fica (%.0f × %.0f)", shaped.total,
          free_run.total);
}

// The letter's grid with the distances spread beyond the band (what the shape target samples).
static void test_simdir_grid(void) {
    printf("-- forma-alvo: a grade da letra com as distâncias propagadas\n");
    SdfDevice* d = sdf_device_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    static Scene s;
    scene_init_empty(&s);
    int letter = sd_letter_t(&s, v3(0, 0, 0), SD_W, SD_H, SD_T, SD_D);
    Mesh* m = &s.meshes[s.objects[letter].mesh];
    uint32_t* tris = sdc_mesh_tris(m);
    SdfMesh* sm = d ? sdf_mesh_create(d, tris, m->tri_count, m->vert_count) : NULL;
    SdfPoints* pts = d ? sdf_points_create(d, m->co, m->vert_count) : NULL;
    SdfSet* set = d ? sdf_set_create(d) : NULL;
    CHECK(sm && pts && set, "letra T: %u triângulos", m->tri_count);
    if (sm && pts && set) {
        SdfGridDesc g = { 0 };
        sdf_grid_fit(v3(-1, -1, -1), v3(1, 1, 1), 0.04f, 128, 4, &g);
        g.kind = SDF_KIND_TARGET;
        g.spread = true;
        SdcJob job = { d, set };
        job.mesh[0] = sm, job.pos[0] = sdf_points_buffer(pts);
        float world[12] = { 1, 0, 0, SD_AT.x, 0, 1, 0, SD_AT.y, 0, 0, 1, SD_AT.z };
        memcpy(job.world[0], world, sizeof world);
        double ms = 0.0;
        bool ok = sdf_set_layout(d, set, &g, 1) && sdf_device_run(d, sdc_record, &job, &ms);
        float* buf = ok ? sdf_set_read(d, set) : NULL;
        CHECK(buf != NULL, "grade %d x %d x %d com propagação: %.2f ms de GPU", g.dim[0], g.dim[1], g.dim[2], ms);
        if (buf) {
            float dist = 0.0f;
            CHECK(!sdf_buffer_sample(buf, v3(0, 0, 0), &dist, NULL, NULL, NULL), "um alvo não é colisor");
            uint32_t seed = 3;
            int wrong_sign = 0, bad_dist = 0, bad_dir = 0, n = 0;
            float worst = 0.0f;
            for (int k = 0; k < 3000; k++) {
                vec3 p = v3(-0.95f + 1.9f * sdc_rand01(&seed), -0.95f + 1.9f * sdc_rand01(&seed), -0.95f + 1.9f * sdc_rand01(&seed));
                vec3 nrm;
                if (!sdf_buffer_sample_kind(buf, SDF_KIND_TARGET, p, &dist, NULL, &nrm, NULL)) {
                    bad_dist++;
                    continue;
                }
                n++;
                vec3 wp = v3_add(p, v3(0, 0, 0));
                bool in = sd_in_letter(wp, SD_AT, SD_W, SD_H, SD_T, SD_D, -0.03f), out = !sd_in_letter(wp, SD_AT, SD_W, SD_H, SD_T, SD_D, 0.03f);
                if ((in && dist > 0.0f) || (out && dist < 0.0f)) wrong_sign++;
                if (!out) continue;
                // the exact distance to the letter (its triangles moved to SD_AT)
                float exact = 1e30f;
                for (uint32_t t = 0; t < m->tri_count; t++) {
                    float e = sdc_tri_dist(v3_sub(wp, SD_AT), m->co[tris[3 * t]], m->co[tris[3 * t + 1]], m->co[tris[3 * t + 2]]);
                    if (e < exact) exact = e;
                }
                float err = fabsf(dist - exact) / fmaxf(exact, 0.08f);
                if (err > worst) worst = err;
                if (err > 0.25f) bad_dist++;
                // going down the gradient gets closer to the letter
                vec3 q = v3_sub(wp, v3_scale(nrm, 0.05f));
                float exact2 = 1e30f;
                for (uint32_t t = 0; t < m->tri_count; t++) {
                    float e = sdc_tri_dist(v3_sub(q, SD_AT), m->co[tris[3 * t]], m->co[tris[3 * t + 1]], m->co[tris[3 * t + 2]]);
                    if (e < exact2) exact2 = e;
                }
                if (exact > 0.1f && exact2 > exact - 0.02f) bad_dir++;
            }
            printf("  %d amostras: sinal errado %d, distância fora de 25%% em %d (pior erro relativo %.2f), gradiente que não aproxima em %d\n", n,
                   wrong_sign, bad_dist, worst, bad_dir);
            CHECK(n > 2500 && wrong_sign == 0, "sinal certo em todo o domínio (%d errados)", wrong_sign);
            CHECK(bad_dist < n / 100, "distância propagada dentro de 25%% da exata (%d de %d fora)", bad_dist, n);
            CHECK(bad_dir < n / 50, "descer o gradiente leva para a letra (%d de %d não)", bad_dir, n);
            free(buf);
        }
    }
    if (d) {
        sdf_set_free(d, set);
        sdf_points_free(d, pts);
        sdf_mesh_free(d, sm);
        sdf_device_destroy(d);
    }
    free(tris);
    scene_clear(&s);
}

// The same through the scene glue (what the smoke domain asks for): the letter as a target over the domain's box.
static void test_simdir_glue(void) {
    printf("-- forma-alvo: a grade pedida pelo domínio (cola com a cena)\n");
    static Scene s;
    scene_init_empty(&s);
    int letter = sd_letter_t(&s, SD_AT, SD_W, SD_H, SD_T, SD_D);
    scene_update_world(&s);
    SimColClient* c = simcol_client_create();
    SimColObject t = { letter, 0.0f, 0.0f };
    t.kind = SDF_KIND_TARGET, t.spread = true, t.use_box = true;
    t.box_lo = v3(-1, -1, 0), t.box_hi = v3(1, 1, 2);
    float* buf = NULL;
    int found = 0, toward = 0, inside_ok = 0;
    for (int pass = 0; pass < 2 && c; pass++) { // twice: the second update keeps the static grid
        SdfSet* set = simcol_client_update(c, &s, &t, 1, 0.04f, 1.0f / 24.0f, pass == 0, NULL);
        free(buf);
        buf = set ? sdf_set_read(simcol_device(), set) : NULL;
        found = toward = inside_ok = 0;
        for (int k = 0; buf && k < 200; k++) {
            vec3 p = v3(-0.9f + 0.009f * (float)k, 0.3f, 0.1f + 0.002f * (float)k); // low in the domain, under the letter
            float dist;
            vec3 n;
            if (!sdf_buffer_sample_kind(buf, SDF_KIND_TARGET, p, &dist, NULL, &n, NULL)) continue;
            found++;
            if (dist > 0.1f && dist < 3.0f && n.z < -0.2f) toward++; // the letter is above: the way to it goes up
        }
        float dist = 1.0f;
        if (buf && sdf_buffer_sample_kind(buf, SDF_KIND_TARGET, v3(0, 0, 1.0f), &dist, NULL, NULL, NULL) && dist < 0.0f) inside_ok++;
        if (buf && sdf_buffer_sample_kind(buf, SDF_KIND_TARGET, v3(0.4f, 0, 1.6f), &dist, NULL, NULL, NULL) && dist < 0.0f) inside_ok++;
        printf("  atualização %d: %d de 200 pontos na grade, %d com o caminho subindo para a letra, %d de 2 pontos dentro da letra\n", pass + 1, found,
               toward, inside_ok);
    }
    CHECK(buf && found == 200 && toward >= 190 && inside_ok == 2,
          "a grade cobre o domínio e aponta para a letra, também depois de mantida (%d na grade, %d subindo, %d dentro)", found, toward, inside_ok);
    CHECK(c && !simcol_client_has(c, letter), "o alvo não conta como colisor");
    free(buf);
    simcol_client_free(c);
    scene_clear(&s);
}

static void test_simdir_weight(void) {
    printf("-- simulação dirigida: o peso do alvo no tempo e o quadro seguro\n");
    SmokeDomain d;
    smoke_domain_defaults(&d);
    CHECK(smoke_target_weight(&d, 10.0f) == 0.0f && smoke_hold_step(&d, 10.0f, 1) == 0.0f, "padrão: sem alvo e sem segurar");
    snprintf(d.target_object, sizeof d.target_object, "Letra");
    d.target_start = 10, d.target_full = 20, d.target_release = 40;
    CHECK(smoke_target_weight(&d, 5.0f) == 0.0f && fabsf(smoke_target_weight(&d, 15.0f) - 0.5f) < 1e-6f && smoke_target_weight(&d, 20.0f) == 1.0f &&
              smoke_target_weight(&d, 39.0f) == 1.0f && smoke_target_weight(&d, 40.0f) == 0.0f,
          "peso do alvo: 0 antes do início, sobe até o quadro cheio, 1 até soltar, 0 depois");
    d.hold_frame = 30, d.hold_amount = 1.0f;
    CHECK(smoke_hold_step(&d, 29.0f, 1) == 1.0f && smoke_hold_step(&d, 30.0f, 1) == 0.0f, "segurar: até o quadro 29, solto no 30");
    d.hold_amount = 0.75f;
    float per = smoke_hold_step(&d, 10.0f, 4);
    CHECK(fabsf(powf(1.0f - per, 4.0f) - 0.25f) < 1e-5f, "segurar em 4 subpassos tira o mesmo do quadro (%.4f por subpasso)", per);
    char buf[4096];
    smoke_domain_params(&d, buf, sizeof buf);
    SmokeDomain r;
    smoke_domain_defaults(&r);
    smoke_domain_set_params(&r, buf);
    CHECK(!strcmp(r.target_object, "Letra") && r.target_start == 10 && r.target_full == 20 && r.target_release == 40 && r.hold_frame == 30 &&
              r.hold_amount == 0.75f,
          "os ajustes novos vão e voltam pelos parâmetros do domínio (.tlend)");
}

static void test_simdir_hold(void) {
    printf("-- simulação dirigida: segurar o quadro\n");
    float z[2][3]; // free / held: centroid z at frames 12, 24 and 40
    for (int held = 0; held < 2; held++) {
        static Scene s;
        int dom = sd_scene(&s);
        VolumeData* v = object_volume(&s, &s.objects[dom]);
        Object* e = &s.objects[dom + 1];
        e->smoke.frame_start = 1, e->smoke.frame_end = 10; // a puff: nothing is emitted while it is held
        if (held) v->smoke.hold_frame = 25, v->smoke.hold_amount = 1.0f;
        for (int f = 1; f <= 40; f++) {
            sd_goto(&s, f);
            SdSmoke m;
            if (f == 12 || f == 24 || f == 40) {
                sd_measure(&s, dom, &m);
                z[held][f == 12 ? 0 : f == 24 ? 1 : 2] = m.centroid.z;
            }
        }
        scene_clear(&s);
    }
    printf("  altura do centro da fumaça nos quadros 12, 24 e 40: livre %.3f %.3f %.3f; segura até o 25: %.3f %.3f %.3f\n", z[0][0], z[0][1], z[0][2],
           z[1][0], z[1][1], z[1][2]);
    CHECK(z[0][1] - z[0][0] > 0.15f, "livre, a fumaça sobe entre os quadros 12 e 24 (%.3f m)", z[0][1] - z[0][0]);
    CHECK(fabsf(z[1][1] - z[1][0]) < 0.02f, "segura, ela fica parada entre os quadros 12 e 24 (%.3f m)", z[1][1] - z[1][0]);
    CHECK(z[1][2] - z[1][1] > 0.1f, "solta no quadro 25, ela sobe até o 40 (%.3f m)", z[1][2] - z[1][1]);
}

static void test_simdir_stroke(void) {
    printf("-- pincel de velocidade: o traço\n");
    SimStroke st = { 0 };
    for (int i = 0; i <= 20; i++) sim_stroke_add(&st, v3(0.1f * (float)i, 0, 1.0f), 5.0f + (float)i, 0.01f); // 2 m along x over frames 5..25
    int f0, f1;
    vec3 p, d;
    bool ok = sim_stroke_range(&st, 12, &f0, &f1) && f0 == 5 && f1 == 25 && sim_stroke_at(&st, 12, 15.0f, &p, &d);
    CHECK(ok && fabsf(p.x - 1.0f) < 1e-5f && fabsf(d.x - 1.0f) < 1e-5f && fabsf(sim_stroke_length(&st) - 2.0f) < 1e-5f,
          "traço pintado tocando: quadros 5 a 25, no quadro 15 está no meio e aponta para +x");
    sim_stroke_clear(&st);
    for (int i = 0; i <= 10; i++) sim_stroke_add(&st, v3(0, 0.2f * (float)i, 1.0f), 7.0f, 0.01f); // painted with the timeline stopped
    sim_stroke_add(&st, v3(0, 2.0f, 1.0f), 7.0f, 0.01f); // (too close to the last one: left out)
    ok = st.count == 11 && sim_stroke_range(&st, 12, &f0, &f1) && f0 == 7 && f1 == 18 && sim_stroke_at(&st, 12, 18.0f, &p, &d);
    CHECK(ok && fabsf(p.y - 2.0f) < 1e-4f && fabsf(d.y - 1.0f) < 1e-4f, "traço pintado parado: espalhado em 12 quadros pelo comprimento");
    // the force: an Empty with a Wind field and keys
    static Scene s;
    scene_init_empty(&s);
    s.frame_current = 9;
    SimBrushSettings b;
    sim_brush_defaults(&b);
    int before = s.object_count;
    int obj = sim_stroke_to_force(&s, &st, &b);
    CHECK(obj >= 0 && s.object_count == before + 1 && s.objects[obj].field.type == FIELD_WIND && s.objects[obj].field.strength == b.strength &&
              s.objects[obj].field.use_max_distance && s.objects[obj].field.distance_max == b.radius,
          "o traço vira um Empty com campo de vento (força %.0f, alcance %.2f m)", b.strength, b.radius);
    if (obj >= 0) {
        bool keyed = true, moves = true;
        for (int f = 7; f <= 18; f++) {
            anim_evaluate_scene(&s, (float)f);
            sim_stroke_at(&st, 12, (float)f, &p, &d);
            const Object* o = &s.objects[obj];
            keyed = keyed && v3_len(v3_sub(o->loc, p)) < 1e-4f && fabsf(o->scale.x - 1.0f) < 1e-4f;
            scene_update_world(&s);
            mat4 m = object_matrix(o);
            moves = moves && v3_dot(v3_norm(v3(m.m[8], m.m[9], m.m[10])), d) > 0.999f;
        }
        CHECK(keyed && moves, "keys por quadro: o Empty anda pelo traço com o +Z dele na direção do traço");
        // the wind acts on the stroke's frames only
        float fin = 0.0f, fout_before = 0.0f, fout_after = 0.0f;
        for (int k = 0; k < 3; k++) {
            int f = k == 0 ? 12 : k == 1 ? 6 : 19;
            s.frame_current = f;
            anim_evaluate_scene(&s, (float)f);
            scene_update_world(&s);
            PhysWorld w;
            memset(&w, 0, sizeof w);
            PhysWeights pw;
            phys_weights_defaults(&pw);
            phys_world_build(&w, &s, (float)f, PHYS_WORLD_FIELDS);
            sim_stroke_at(&st, 12, 12.0f, &p, &d);
            vec3 force = phys_world_force(&w, &pw, v3_add(p, v3(0.05f, 0, 0)), v3(0, 0, 0), 0.0f, 0.0f, 0, f);
            float along = v3_dot(force, d);
            if (k == 0) fin = along;
            else if (k == 1) fout_before = v3_len(force);
            else fout_after = v3_len(force);
            phys_world_free(&w);
        }
        CHECK(fin > 1.0f && fout_before == 0.0f && fout_after == 0.0f,
              "o vento sopra ao longo do traço nos quadros dele (%.2f m/s²) e some antes e depois (%.2f, %.2f)", fin, fout_before, fout_after);
        s.frame_current = 9;
        anim_evaluate_scene(&s, 9.0f);
    }
    SimStroke empty = { 0 };
    CHECK(sim_stroke_to_force(&s, &empty, &b) == -1, "traço vazio não cria nada");
    sim_stroke_free(&st);
    scene_clear(&s);
}

// The acceptance: a stroke painted over the playing smoke becomes an animated force, and simulating again follows it.
static void test_simdir_brush_resim(void) {
    printf("-- pincel de velocidade: a resimulação segue o traço\n");
    static Scene s;
    int dom = sd_scene(&s);
    SdSmoke before, after;
    for (int f = 1; f <= 36; f++) sd_goto(&s, f);
    sd_measure(&s, dom, &before);
    // the stroke: from over the emitter out to +x and up, painted while frames 6..30 played
    SimStroke st = { 0 };
    for (int i = 0; i <= 24; i++) sim_stroke_add(&st, v3(-0.1f + 0.7f * (float)i / 24.0f, 0, 0.5f + 0.5f * (float)i / 24.0f), 6.0f + (float)i, 0.005f);
    SimBrushSettings b;
    sim_brush_defaults(&b);
    int obj = sim_stroke_to_force(&s, &st, &b);
    CHECK(obj >= 0, "o traço virou força animada");
    const SimType* t = sim_type_find("SMOKE");
    if (t && t->reset) t->reset(&s, 0);
    for (int f = 1; f <= 36; f++) sd_goto(&s, f);
    sd_measure(&s, dom, &after);
    printf("  centro da fumaça no quadro 36: antes x %.3f z %.3f; depois do traço x %.3f z %.3f\n", before.centroid.x, before.centroid.z,
           after.centroid.x, after.centroid.z);
    CHECK(fabsf(before.centroid.x) < 0.05f, "sem o traço a fumaça sobe reta (x %.3f)", before.centroid.x);
    CHECK(after.centroid.x > before.centroid.x + 0.12f, "resimulada, a fumaça vai para o lado do traço (x %.3f, antes %.3f)", after.centroid.x,
          before.centroid.x);
    sim_stroke_free(&st);
    scene_clear(&s);
}

// tlender_tests bench-simdir: S29's reference scene (smoke forming a letter; a painted stroke becoming a force).
static int bench_simdir(void) {
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    SmokeGpu* sg = g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err) : NULL;
    if (!sg || !simcol_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family)) {
        printf("bench-simdir: sem GPU (%s)\n", err);
        return 1;
    }
    printf("bench-simdir: %s\n", g_gpu.name);
    smoke_gpu_set_default(sg);
    smoke_sim_force_cpu(false);
    SdSmoke free_run, shaped;
    double sdf_ms = 0.0;
    sd_run_target(false, 70, &free_run, NULL);
    sd_run_target(true, 70, &shaped, &sdf_ms);
    smoke_gpu_set_default(NULL);
    smoke_gpu_destroy(sg);
    simcol_detach();
    printf("fumaça 50³ com a letra T como forma-alvo, 70 quadros (emissor nos 30 primeiros): passo %.2f ms (sem alvo %.2f ms), grade do alvo %.2f ms por quadro\n", shaped.step_ms,
           free_run.step_ms, sdf_ms);
    printf("fumaça dentro da letra no quadro 70 = %.1f %% (sem alvo %.1f %%); letra preenchida %.1f %%\n", 100.0 * shaped.in_letter / fmax(shaped.total, 1e-9),
           100.0 * free_run.in_letter / fmax(free_run.total, 1e-9), 100.0 * shaped.filled);
    return 0;
}

static void test_f2_simdir_all(void) {
    printf("\n== Simulação dirigida (S29) ==\n");
    test_simdir_weight();
    test_simdir_stroke();
    char err[256] = "";
    bool own = !g_gpu_ok;
    if (own) g_gpu_ok = test_gpu_device(err, sizeof err);
    SmokeGpu* sg = g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err) : NULL;
    if (!sg) {
        printf("  sem GPU (%s): a forma-alvo e a resimulação ficam de fora\n", err);
    } else {
        smoke_gpu_set_default(sg);
        smoke_sim_force_cpu(false);
        bool col = simcol_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
        CHECK(col, "grades da GPU disponíveis para a forma-alvo");
        test_simdir_grid();
        if (col) test_simdir_glue();
        if (col) test_simdir_target();
        test_simdir_hold();
        test_simdir_brush_resim();
        if (col) simcol_detach();
        smoke_gpu_set_default(NULL);
        smoke_gpu_destroy(sg);
    }
    (void)own; // (the device stays for the tests after this one)
}
