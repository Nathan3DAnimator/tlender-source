// Colliders as signed distance grids made on the GPU from the skinning (plan item S2, sdf_gpu.h): the grid against the
// exact distances computed here, the velocity of a moving surface, a skinned mesh whose vertices never leave the GPU
// against the CPU deformation, open meshes, and the milliseconds. `tlender_tests sdfcol`.

// The exact distance from p to triangle abc.
static float sdc_tri_dist(vec3 p, vec3 a, vec3 b, vec3 c) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    vec3 q;
    if (d1 <= 0.0f && d2 <= 0.0f) q = a;
    else {
        vec3 bp = v3_sub(p, b);
        float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
        vec3 cp = v3_sub(p, c);
        float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
        float vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
        if (d3 >= 0.0f && d4 <= d3) q = b;
        else if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) q = v3_add(a, v3_scale(ab, d1 / (d1 - d3)));
        else if (d6 >= 0.0f && d5 <= d6) q = c;
        else if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) q = v3_add(a, v3_scale(ac, d2 / (d2 - d6)));
        else if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
            q = v3_add(b, v3_scale(v3_sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
        else {
            float den = 1.0f / (va + vb + vc);
            q = v3_add(a, v3_add(v3_scale(ab, vb * den), v3_scale(ac, vc * den)));
        }
    }
    return v3_len(v3_sub(p, q));
}

static float sdc_mesh_dist(vec3 p, const vec3* pos, const uint32_t* tris, uint32_t ntris) {
    float best = 1e30f;
    for (uint32_t t = 0; t < ntris; t++) {
        float d = sdc_tri_dist(p, pos[tris[3 * t]], pos[tris[3 * t + 1]], pos[tris[3 * t + 2]]);
        if (d < best) best = d;
    }
    return best;
}

// The triangles of a mesh as indices of its vertices (rindices index the face corners).
static uint32_t* sdc_mesh_tris(const Mesh* m) {
    uint32_t* corner = malloc(sizeof *corner * (m->rvert_count ? m->rvert_count : 1));
    uint32_t* tris = malloc(sizeof *tris * 3 * (m->tri_count ? m->tri_count : 1));
    for (uint32_t f = 0, c = 0; f < m->face_count; f++)
        for (uint32_t k = 0; k < m->face_size[f] && c < m->rvert_count; k++) corner[c++] = m->loops[m->face_start[f] + k];
    for (uint32_t i = 0; i < 3 * m->tri_count; i++) tris[i] = corner[m->rindices[i]];
    free(corner);
    return tris;
}

typedef struct SdcJob {
    SdfDevice* d;
    SdfSet* set;
    SdfMesh* mesh[SDF_MAX_COLLIDERS];
    VkBuffer pos[SDF_MAX_COLLIDERS];
    float world[SDF_MAX_COLLIDERS][12];
    float dt;
    // a skinning recorded before the grids (NULL: none)
    SkinDevice* skin;
    SkinGpu* sg;
    const float (*mats)[12];
} SdcJob;

static void sdc_record(VkCommandBuffer cmd, void* user) {
    SdcJob* j = user;
    if (j->skin) skin_gpu_record(j->skin, j->sg, cmd, 0, j->mats, NULL, false, false);
    for (int i = 0; i < sdf_set_count(j->set); i++) sdf_set_record(j->d, j->set, cmd, i, j->mesh[i], j->pos[i], j->world[i], j->dt);
    sdf_set_finish(j->d, j->set, cmd);
}

static const float k_sdc_identity[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };

static uint32_t sdc_rand(uint32_t* s) {
    *s = *s * 1664525u + 1013904223u;
    return *s >> 8;
}
static float sdc_rand01(uint32_t* s) { return (float)sdc_rand(s) / 16777216.0f; }

static void test_sdfcol_sphere(SdfDevice* d) {
    printf("-- SDF na GPU: esfera contra a distância exata, velocidade, malha aberta\n");
    static Scene s;
    scene_init_empty(&s);
    int oi = scene_add_uv_sphere(&s, 48, 24, 1.0f, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    uint32_t* tris = sdc_mesh_tris(m);
    SdfMesh* sm = sdf_mesh_create(d, tris, m->tri_count, m->vert_count);
    SdfPoints* pts = sdf_points_create(d, m->co, m->vert_count);
    SdfSet* set = sdf_set_create(d);
    CHECK(sm && pts && set, "malha, pontos e conjunto criados na GPU (%u triângulos)", m->tri_count);
    if (!sm || !pts || !set) goto done;
    {
        float* empty = sdf_set_read(d, set);
        float dist = 0.0f;
        CHECK(empty && !sdf_buffer_sample(empty, v3(0, 0, 0), &dist, NULL, NULL, NULL) && dist > 1e20f, "conjunto vazio: nada por perto");
        free(empty);
    }
    SdfGridDesc g = { 0 };
    // moved and scaled by the matrix: center (0.5, -0.25, 2), radius 1.5
    float world[12] = { 1.5f, 0, 0, 0.5f, 0, 1.5f, 0, -0.25f, 0, 0, 1.5f, 2.0f };
    vec3 ctr = v3(0.5f, -0.25f, 2.0f);
    sdf_grid_fit(v3(-1.0f, -1.75f, 0.5f), v3(2.0f, 1.25f, 3.5f), 0.05f, 96, 3, &g);
    g.object = oi;
    g.friction = 0.25f;
    SdcJob job = { d, set };
    job.mesh[0] = sm, job.pos[0] = sdf_points_buffer(pts), job.dt = 1.0f / 24.0f;
    memcpy(job.world[0], world, sizeof world);
    double ms = 0.0;
    bool ok = sdf_set_layout(d, set, &g, 1) && sdf_device_run(d, sdc_record, &job, &ms);
    float* buf = ok ? sdf_set_read(d, set) : NULL;
    CHECK(buf != NULL, "grade %d x %d x %d (célula %.3f m) feita em %.2f ms de GPU", g.dim[0], g.dim[1], g.dim[2], g.cell, ms);
    if (buf) {
        // world positions of the vertices for the exact distances
        vec3* wp = malloc(sizeof *wp * m->vert_count);
        for (uint32_t v = 0; v < m->vert_count; v++) wp[v] = v3_add(v3_scale(m->co[v], 1.5f), ctr);
        uint32_t seed = 7;
        float worst = 0.0f, worst_n = 0.0f, worst_cell = 0.0f;
        int wrong_sign = 0, near = 0, far_wrong = 0, vel_wrong = 0;
        for (int k = 0; k < 4000; k++) {
            vec3 dir = v3_norm(v3(sdc_rand01(&seed) - 0.5f, sdc_rand01(&seed) - 0.5f, sdc_rand01(&seed) - 0.5f));
            float r = 1.5f + (sdc_rand01(&seed) - 0.5f) * 0.36f; // within the band (0.15 m) and a little beyond, inside the grid
            vec3 p = v3_add(ctr, v3_scale(dir, r));
            float dist;
            vec3 vel, n;
            if (!sdf_buffer_sample(buf, p, &dist, &vel, &n, NULL)) {
                far_wrong++;
                continue;
            }
            float exact = sdc_mesh_dist(p, wp, tris, m->tri_count);
            bool inside = r < 1.5f - 0.02f, outside = r > 1.5f + 0.02f; // the polygon sphere is inside the true one
            if ((inside && dist > 0.0f) || (outside && dist < 0.0f)) wrong_sign++;
            if (fabsf(vel.x) + fabsf(vel.y) + fabsf(vel.z) > 0.0f) vel_wrong++;
            if (exact < g.band - g.cell) {
                near++;
                float e = fabsf(fabsf(dist) - exact);
                if (e > worst) worst = e;
                if (exact > 2.0f * g.cell) { // the gradient is the direction to the surface away from it
                    float dn = 1.0f - v3_dot(n, dir);
                    if (dn > worst_n) worst_n = dn;
                }
            } else if (fabsf(dist) < g.band - 2.8f * g.cell) far_wrong++; // (a corner of the sample's cell may be 1.73 cells closer)
        }
        // at the cells themselves the distance is exact (no interpolation)
        for (int k = 0; k < 2000; k++) {
            int x = (int)(sdc_rand(&seed) % (uint32_t)g.dim[0]), y = (int)(sdc_rand(&seed) % (uint32_t)g.dim[1]),
                z = (int)(sdc_rand(&seed) % (uint32_t)g.dim[2]);
            vec3 p = v3(g.lo.x + (float)x * g.cell, g.lo.y + (float)y * g.cell, g.lo.z + (float)z * g.cell);
            float exact = sdc_mesh_dist(p, wp, tris, m->tri_count);
            float got = fabsf(buf[SDF_HEADER_FLOATS + 4 * (x + g.dim[0] * (y + g.dim[1] * z)) + 3]);
            if (exact < g.band * 0.95f && fabsf(got - exact) > worst_cell) worst_cell = fabsf(got - exact);
        }
        printf("  esfera: %d amostras na faixa, erro máx. da distância %.4f m (interpolada), %.2e m nas células, normal 1-cos %.4f\n", near,
               worst, worst_cell, worst_n);
        CHECK(near > 1000 && worst < 0.25f * g.cell, "distância interpolada: erro máx. %.4f m (célula %.3f m)", worst, g.cell);
        CHECK(worst_cell < 2e-4f, "distância nas células igual à exata: erro máx. %.2e m", worst_cell);
        CHECK(wrong_sign == 0, "sinal: dentro negativo e fora positivo (%d errados)", wrong_sign);
        CHECK(far_wrong == 0, "fora da faixa a distância fica na faixa, e toda amostra cai na grade (%d erradas)", far_wrong);
        CHECK(worst_n < 0.02f, "gradiente aponta para fora (1 - cos máx. %.4f)", worst_n);
        CHECK(vel_wrong == 0, "primeiro quadro sem velocidade");
        float h9 = buf[SDF_HDR + 9];
        int hobj;
        memcpy(&hobj, &buf[SDF_HDR + 10], 4);
        CHECK(h9 == 0.25f && hobj == oi, "cabeçalho: atrito e objeto do colisor");
        free(buf);
        // the same sphere 0.1 m further along x a frame later: every surface cell moves at 2.4 m/s
        world[3] += 0.1f;
        memcpy(job.world[0], world, sizeof world);
        ok = sdf_device_run(d, sdc_record, &job, &ms);
        buf = ok ? sdf_set_read(d, set) : NULL;
        float worst_v = 0.0f;
        int nv = 0;
        for (int k = 0; buf && k < 500; k++) {
            vec3 dir = v3_norm(v3(sdc_rand01(&seed) - 0.5f, sdc_rand01(&seed) - 0.5f, sdc_rand01(&seed) - 0.5f));
            vec3 p = v3_add(v3_add(ctr, v3(0.1f, 0, 0)), v3_scale(dir, 1.5f));
            float dist;
            vec3 vel;
            if (!sdf_buffer_sample(buf, p, &dist, &vel, NULL, NULL)) continue;
            nv++;
            float e = v3_len(v3_sub(vel, v3(2.4f, 0, 0)));
            if (e > worst_v) worst_v = e;
        }
        CHECK(buf && nv > 400 && worst_v < 0.01f, "velocidade da superfície que anda 0,1 m por quadro: 2,4 m/s (erro máx. %.4f)", worst_v);
        free(buf);
        free(wp);
    }
    // an open mesh (the sphere without its top faces): no inside where the rows do not close, a shell of the thickness
    {
        uint32_t keep = 0;
        uint32_t* open = malloc(sizeof *open * 3 * m->tri_count);
        for (uint32_t t = 0; t < m->tri_count; t++) {
            vec3 a = m->co[tris[3 * t]], b = m->co[tris[3 * t + 1]], c = m->co[tris[3 * t + 2]];
            if (a.x > 0.6f && b.x > 0.6f && c.x > 0.6f) continue; // a hole on the +x side: the rows along x through it stay open
            memcpy(&open[3 * keep], &tris[3 * t], sizeof(uint32_t) * 3);
            keep++;
        }
        SdfMesh* om = sdf_mesh_create(d, open, keep, m->vert_count);
        SdfGridDesc go = { 0 };
        sdf_grid_fit(v3(-1, -1, -1), v3(1, 1, 1), 0.05f, 96, 3, &go);
        go.thickness = 0.06f;
        SdcJob oj = { d, set };
        oj.mesh[0] = om, oj.pos[0] = sdf_points_buffer(pts);
        memcpy(oj.world[0], k_sdc_identity, sizeof k_sdc_identity);
        ok = om && sdf_set_layout(d, set, &go, 1) && sdf_device_run(d, sdc_record, &oj, NULL);
        buf = ok ? sdf_set_read(d, set) : NULL;
        float center = 0.0f, shell = 0.0f, closed_in = 0.0f;
        bool s1 = buf && sdf_buffer_sample(buf, v3(0, 0, 0), &center, NULL, NULL, NULL);       // its row leaves through the hole
        bool s2 = buf && sdf_buffer_sample(buf, v3(-1.0f, 0, 0), &shell, NULL, NULL, NULL);    // on the surface, same row
        bool s3 = buf && sdf_buffer_sample(buf, v3(0, 0.9f, 0), &closed_in, NULL, NULL, NULL); // a row that closes (|y| > hole)
        CHECK(s1 && s2 && s3 && center > 0.0f && shell < 0.0f && shell > -0.07f && closed_in < 0.0f,
              "malha aberta: fileira aberta sem dentro (%.3f), casca da espessura na superfície (%.3f), fileira fechada com dentro (%.3f)",
              center, shell, closed_in);
        free(buf);
        free(open);
        sdf_mesh_free(d, om);
    }
done:
    sdf_set_free(d, set);
    sdf_points_free(d, pts);
    sdf_mesh_free(d, sm);
    free(tris);
    scene_clear(&s);
}

// A skinned tube: the vertices go from skin.comp to sdf_build.comp in the same command buffer; the CPU deformation is
// computed here only to check the result.
static void test_sdfcol_skinned(GpuDevice* dev, SdfDevice* d) {
    printf("-- SDF na GPU a partir do skinning da GPU (os vértices não passam pela CPU)\n");
    SkinDevice skin;
    bool ok = skin_device_init(&skin, dev->gpu, dev->device, dev->queue, dev->family);
    CHECK(ok, "pipeline do skinning");
    if (!ok) return;
    static Scene s;
    scene_init_empty(&s);
    int mo;
    int arm = rp_small_scene(&s, false, 4, &mo);
    Object* o = &s.objects[mo];
    Mesh* m = &s.meshes[o->mesh];
    scene_evaluate(&s, -1);
    const Mesh* cpu = object_eval_mesh(&s, o);
    const Armature* a = object_armature_c(&s, &s.objects[arm]);
    const DeformLayout* l = armature_deform_layout(a, m->deform_rel, m);
    SkinTables t = { 0 };
    ok = cpu != m && l && skin_tables_build(m, l, 0, &t);
    SkinGpu* sg = ok ? skin_gpu_sync(&skin, NULL, m, &t, l->mat_count, NULL, 1) : NULL;
    float(*mats)[12] = l ? malloc(sizeof *mats * l->mat_count) : NULL;
    if (mats) armature_deform_matrices(a, m->deform_rel, l, mats);
    uint32_t* tris = sdc_mesh_tris(m);
    SdfMesh* sm = sdf_mesh_create(d, tris, m->tri_count, m->vert_count);
    SdfSet* set = sdf_set_create(d);
    CHECK(sg && sm && set && mats, "tubo com esqueleto: %u vértices, %u triângulos", m->vert_count, m->tri_count);
    if (sg && sm && set && mats) {
        vec3 lo = cpu->co[0], hi = cpu->co[0];
        for (uint32_t v = 0; v < m->vert_count; v++) lo = v3_min(lo, cpu->co[v]), hi = v3_max(hi, cpu->co[v]);
        SdfGridDesc g = { 0 };
        sdf_grid_fit(lo, hi, 0.03f, 128, 3, &g);
        SdcJob job = { d, set };
        job.mesh[0] = sm, job.pos[0] = skin_gpu_positions(sg), job.dt = 1.0f / 24.0f;
        memcpy(job.world[0], k_sdc_identity, sizeof k_sdc_identity);
        job.skin = &skin, job.sg = sg, job.mats = (const float(*)[12])mats;
        double ms = 0.0;
        ok = sdf_set_layout(d, set, &g, 1) && sdf_device_run(d, sdc_record, &job, &ms);
        float* buf = ok ? sdf_set_read(d, set) : NULL;
        CHECK(buf != NULL, "skinning + grade %d x %d x %d num só envio: %.2f ms de GPU", g.dim[0], g.dim[1], g.dim[2], ms);
        if (buf) {
            uint32_t seed = 99;
            float worst = 0.0f;
            int n = 0;
            for (int k = 0; k < 3000; k++) {
                int x = (int)(sdc_rand(&seed) % (uint32_t)g.dim[0]), y = (int)(sdc_rand(&seed) % (uint32_t)g.dim[1]),
                    z = (int)(sdc_rand(&seed) % (uint32_t)g.dim[2]);
                vec3 p = v3(g.lo.x + (float)x * g.cell, g.lo.y + (float)y * g.cell, g.lo.z + (float)z * g.cell);
                float exact = sdc_mesh_dist(p, cpu->co, tris, m->tri_count);
                if (exact >= g.band * 0.95f) continue;
                n++;
                float got = fabsf(buf[SDF_HEADER_FLOATS + 4 * (x + g.dim[0] * (y + g.dim[1] * z)) + 3]);
                if (fabsf(got - exact) > worst) worst = fabsf(got - exact);
            }
            CHECK(n > 300 && worst < 2e-4f, "grade do skinning da GPU × deformação da CPU: erro máx. %.2e m em %d células", worst, n);
            // inside: the middle of every ring of the deformed tube; outside: well away from it
            int inside_ok = 0, rings = 0;
            for (uint32_t r = 2; r + 2 < 61; r += 4) {
                vec3 c = v3(0, 0, 0);
                for (uint32_t k = 0; k < 24; k++) c = v3_add(c, cpu->co[r * 24 + k]);
                c = v3_scale(c, 1.0f / 24.0f);
                float dist;
                rings++;
                if (sdf_buffer_sample(buf, c, &dist, NULL, NULL, NULL) && dist < 0.0f) inside_ok++;
            }
            float dout = 0.0f;
            bool out_ok = sdf_buffer_sample(buf, v3(lo.x - 0.05f, lo.y - 0.05f, lo.z - 0.05f), &dout, NULL, NULL, NULL) && dout > 0.0f;
            CHECK(inside_ok == rings && out_ok, "sinal no tubo deformado: %d de %d centros dos anéis dentro, canto da caixa fora", inside_ok, rings);
            free(buf);
            // the pose changes: only the matrices go to the GPU; the velocity is the vertices' motion
            for (int b = 1; b < 6; b++) quat_from_axis_angle(v3(1, 0.3f * b, 0), TL_DEG2RAD(14.0f * b), ((Armature*)a)->bones[b].quat);
            armature_update((Armature*)a);
            armature_deform_matrices(a, m->deform_rel, l, mats);
            vec3* now = malloc(sizeof *now * m->vert_count);
            skin_tables_deform(&t, m->co, (const float(*)[12])mats, now); // the shader's math on the CPU: where the surface is now
            ok = sdf_device_run(d, sdc_record, &job, &ms);
            buf = ok ? sdf_set_read(d, set) : NULL;
            float max_v = 0.0f, worst_d = 0.0f;
            int nvel = 0;
            for (uint32_t v = 0; buf && v < m->vert_count; v += 7) {
                float dist;
                vec3 vel;
                if (!sdf_buffer_sample(buf, now[v], &dist, &vel, NULL, NULL)) continue;
                nvel++;
                if (v3_len(vel) > max_v) max_v = v3_len(vel);
                if (fabsf(dist) > worst_d) worst_d = fabsf(dist);
            }
            CHECK(buf && nvel > 100 && max_v > 0.5f && worst_d < g.cell,
                  "pose nova (só as matrizes sobem): a grade segue a superfície (distância máx. nos vértices %.4f m) e traz a velocidade (máx. %.2f m/s)",
                  worst_d, max_v);
            free(buf);
            free(now);
            // timing: the median of 20 frames (skinning + grid)
            double tms[20];
            for (int k = 0; k < 20; k++) sdf_device_run(d, sdc_record, &job, &tms[k]);
            for (int i = 0; i < 20; i++)
                for (int j = i + 1; j < 20; j++)
                    if (tms[j] < tms[i]) {
                        double x = tms[i];
                        tms[i] = tms[j], tms[j] = x;
                    }
            printf("  skinning + SDF (%u triângulos, %d x %d x %d): mediana %.3f ms de GPU, pior %.3f ms\n", m->tri_count, g.dim[0], g.dim[1],
                   g.dim[2], tms[10], tms[19]);
            CHECK(tms[10] < 20.0, "mediana do skinning + SDF abaixo de 20 ms (%.3f ms)", tms[10]);
        }
    }
    vkDeviceWaitIdle(dev->device);
    sdf_set_free(d, set);
    sdf_mesh_free(d, sm);
    if (sg) skin_gpu_free(&skin, sg);
    skin_tables_free(&t);
    free(mats);
    free(tris);
    scene_clear(&s);
    skin_device_destroy(&skin);
}

// --- The solvers with an animated character as the collider -----------------------------------------------------------

// A "character": a tube of 1464 vertices skinned to a chain of 6 bones, lying along +x from `at` (length `len`, radius
// len / 6). Returns the mesh object; *arm_out the armature.
static int g_sdc_around = 24, g_sdc_rings = 60; // the tube's resolution (the bench makes it a production size)
static int sdc_character(Scene* s, vec3 at, float len, int* arm_out) {
    int arm = add_chain(s, 6, 3.0f, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    int mo = add_tube(s, g_sdc_around, g_sdc_rings, 3.0f, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[mo].mesh];
    rp_weight_mesh(m, a, v3(0, 0, 0), 4);
    Object* o = &s->objects[mo];
    o->parent = arm;
    o->parent_type = PARENT_OBJECT;
    o->parent_inv = mat4_identity();
    o->deform_modifier = true;
    o->deform_armature = arm;
    Object* ao = &s->objects[arm];
    ao->loc = at;
    ao->rot = v3(0, TL_DEG2RAD(90.0f), 0);
    ao->scale = v3(len / 3.0f, len / 3.0f, len / 3.0f);
    *arm_out = arm;
    return mo;
}

// The character's pose at frame f: the chain waves (every bone a little more than its parent).
static bool g_sdc_still; // the character holds its first pose (the CPU voxelization has no surface velocity to compare)
static void sdc_pose(Scene* s, int arm, int f) {
    Armature* a = object_armature(s, &s->objects[arm]);
    float t = sinf((float)(g_sdc_still ? 3 : f) * 0.35f);
    for (int b = 1; b < 6; b++) quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(9.0f) * t, a->bones[b].quat);
}

// The character slides from g_sdc_from to g_sdc_to between frames 4 and 30 (when g_sdc_slide).
static bool g_sdc_slide;
static vec3 g_sdc_from, g_sdc_to;
static void sdc_goto(Scene* s, int arm, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    if (arm >= 0) sdc_pose(s, arm, f);
    if (arm >= 0 && g_sdc_slide) {
        float t = f <= 4 ? 0.0f : f >= 30 ? 1.0f : (float)(f - 4) / 26.0f;
        s->objects[arm].loc = v3_add(g_sdc_from, v3_scale(v3_sub(g_sdc_to, g_sdc_from), t));
    }
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// World positions of the centers of the character's rings (its deformed mesh, computed on the CPU here: test only).
static int sdc_ring_centers(Scene* s, int mo, vec3* out, int cap) {
    const Object* o = &s->objects[mo];
    const Mesh* me = object_eval_mesh(s, o);
    mat4 w = object_matrix(o);
    int n = 0;
    uint32_t around = (uint32_t)g_sdc_around, rings = (uint32_t)g_sdc_rings, step = rings / 15;
    for (uint32_t r = step; r + step <= rings && n < cap; r += step) {
        vec3 c = v3(0, 0, 0);
        for (uint32_t k = 0; k < around; k++) c = v3_add(c, me->co[r * around + k]);
        out[n++] = mat4_mul_point(w, v3_scale(c, 1.0f / (float)around));
    }
    return n;
}

// The density of a smoke domain at a world point (the domain's grids are in its object's space).
static float sdc_density_at(Scene* s, int dom, const VolumeGrid* dens, vec3 world) {
    mat4 inv;
    if (!dens || !mat4_inverse(object_matrix(&s->objects[dom]), &inv)) return 0.0f;
    float d = 0.0f;
    volume_grid_sample(dens, mat4_mul_point(inv, world), &d);
    return d;
}

typedef struct SdcSmokeRun {
    double total, inside;   // density of the whole domain at the last frame; the largest inside the character
    double below;           // density below the character's height (a lattice of samples)
    int cpu_deforms;        // frames in which the character's deformed mesh was computed on the CPU
    int sdf_frames;         // frames whose colliders were GPU grids
    double sdf_ms, sdf_gpu_ms, step_ms;
} SdcSmokeRun;

// mode 0: no collider; 1: the CPU voxelization (the scene's option off); 2: the GPU grids.
static void sdc_smoke_run(int mode, SdcSmokeRun* out) {
    memset(out, 0, sizeof *out);
    static Scene s;
    int dom = smoke_test_scene(&s, false);
    VolumeData* v = object_volume(&s, &s.objects[dom]);
    v->smoke.frame_end = 60;
    int arm;
    int mo = sdc_character(&s, v3(-0.7f, 0, 0.95f), 1.4f, &arm);
    smoke_object_defaults(&s.objects[mo].smoke);
    s.objects[mo].smoke.collide = mode != 0;
    s.objects[mo].smoke.shape = SMOKE_SHAPE_MESH;
    s.sim_gpu_colliders = mode == 2;
    s.gpu_skinning = true; // as in the app: the deformed mesh is computed on the CPU only when something reads it
    const Mesh* m = &s.meshes[s.objects[mo].mesh];
    double ms = 0.0, gms = 0.0, step = 0.0;
    for (int f = 1; f <= 36; f++) {
        sdc_goto(&s, arm, f);
        if (m->deform_on && m->deformed && !m->deform_pending) out->cpu_deforms++;
        int count = 0;
        double w = 0.0, g = 0.0;
        if (smoke_sim_sdf_stats(&s, dom, &count, &w, &g) && count > 0) out->sdf_frames++, ms += w, gms += g;
        SimStats st;
        smoke_sim_domain_stats(&s, dom, &st);
        step += st.ms_step;
    }
    out->sdf_ms = out->sdf_frames ? ms / out->sdf_frames : 0.0;
    out->sdf_gpu_ms = out->sdf_frames ? gms / out->sdf_frames : 0.0;
    out->step_ms = step / 36.0;
    const VolumeGridSet* set = volume_object_grids(&s, dom);
    const VolumeGrid* dens = set ? volume_set_find(set, "density") : NULL;
    out->total = grids_total(set, "density");
    if (dens) {
        vec3 c[16];
        int n = sdc_ring_centers(&s, mo, c, 16);
        for (int i = 0; i < n; i++) {
            float d = sdc_density_at(&s, dom, dens, c[i]);
            if (d > out->inside) out->inside = d;
        }
        for (int k = 0; k < 20 * 20 * 7; k++) { // a lattice below the character
            out->below += sdc_density_at(&s, dom, dens, v3(-0.95f + 0.1f * (float)(k % 20), -0.95f + 0.1f * (float)((k / 20) % 20), 0.05f + 0.1f * (float)(k / 400)));
        }
    }
    scene_clear(&s);
}

static void test_sdfcol_smoke(void) {
    printf("-- fumaça: personagem animado como colisor (grade na GPU × voxelização na CPU × sem colisor)\n");
    char err[256] = "";
    SmokeGpu* sg = smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err);
    CHECK(sg != NULL, "solver da fumaça na GPU (%s)", err);
    if (!sg) return;
    smoke_gpu_set_default(sg);
    smoke_sim_force_cpu(false);
    SdcSmokeRun none, cpu, gpu, cpu_still, gpu_still;
    sdc_smoke_run(0, &none);
    sdc_smoke_run(1, &cpu);
    sdc_smoke_run(2, &gpu);
    g_sdc_still = true;
    sdc_smoke_run(1, &cpu_still);
    sdc_smoke_run(2, &gpu_still);
    g_sdc_still = false;
    printf("  sem colisor: densidade total %.0f, dentro do personagem %.3f, abaixo dele %.1f\n", none.total, none.inside, none.below);
    printf("  CPU: total %.0f, dentro %.3f, abaixo %.1f; malha deformada na CPU em %d de 36 quadros; passo %.2f ms\n", cpu.total, cpu.inside,
           cpu.below, cpu.cpu_deforms, cpu.step_ms);
    printf("  GPU: total %.0f, dentro %.3f, abaixo %.1f; malha deformada na CPU em %d de 36 quadros; grade %.2f ms (GPU %.2f ms); passo %.2f ms\n",
           gpu.total, gpu.inside, gpu.below, gpu.cpu_deforms, gpu.sdf_ms, gpu.sdf_gpu_ms, gpu.step_ms);
    printf("  personagem parado: CPU total %.0f, abaixo %.1f; GPU total %.0f, abaixo %.1f\n", cpu_still.total, cpu_still.below, gpu_still.total,
           gpu_still.below);
    CHECK(none.inside > 0.05, "sem colisor a fumaça passa por dentro do personagem (%.3f)", none.inside);
    CHECK(gpu.sdf_frames == 36, "com a opção, os 36 quadros usam a grade da GPU (%d)", gpu.sdf_frames);
    CHECK(gpu.inside < 0.02 * none.inside + 1e-4, "grade da GPU: sem fumaça dentro do personagem (%.4f; sem colisor %.3f)", gpu.inside,
          none.inside);
    CHECK(gpu.below > 1.05 * none.below, "o personagem barra a fumaça: ela se acumula abaixo dele (%.1f × %.1f sem colisor)", gpu.below, none.below);
    CHECK(gpu.cpu_deforms == 0, "a malha deformada do personagem não foi calculada na CPU em nenhum quadro (%d)", gpu.cpu_deforms);
    CHECK(cpu.cpu_deforms == 36, "sem a opção a CPU deforma a malha a cada quadro (%d de 36)", cpu.cpu_deforms);
    double rel = fabs(gpu_still.below - cpu_still.below) / fmax(cpu_still.below, 1e-6),
           relt = fabs(gpu_still.total - cpu_still.total) / fmax(cpu_still.total, 1e-6);
    CHECK(rel < 0.15 && relt < 0.15, "personagem parado, GPU × CPU: fumaça abaixo dele difere %.1f%%, total %.1f%%", rel * 100.0, relt * 100.0);
    smoke_gpu_set_default(NULL);
    smoke_gpu_destroy(sg);
}

typedef struct SdcLiquidRun {
    int particles, inside;  // at the last frame; inside the character
    double mean_z;
    int cpu_deforms, sdf_frames;
    double sdf_ms, sdf_gpu_ms, step_ms;
} SdcLiquidRun;

static void sdc_liquid_run(int mode, SdcLiquidRun* out) {
    memset(out, 0, sizeof *out);
    static Scene s;
    scene_init_default(&s);
    s.frame_start = 1, s.frame_end = 40;
    int dom = 0; // the default cube (2 m)
    int md = liquid_add(&s, dom, LIQ_DOMAIN);
    s.mods.items[md].liquid.resolution = 32;
    s.mods.items[md].liquid.frame_end = 40;
    s.mods.items[md].liquid.mesh_on = false;
    s.mods.items[md].liquid.display = LIQ_SHOW_PARTICLES;
    int sph = scene_add_uv_sphere(&s, 24, 12, 0.8f, v3(0, 0, 0.0f)); // ~0.5 m of water over the floor once it settles
    liquid_add(&s, sph, LIQ_FLOW);
    int arm;
    int mo = sdc_character(&s, v3(-0.8f, 0, -0.72f), 1.6f, &arm); // radius 0.27 m, lying under the settled water
    if (mode != 0) liquid_add(&s, mo, LIQ_EFFECTOR);
    s.sim_gpu_colliders = mode == 2;
    s.gpu_skinning = true;
    const Mesh* m = &s.meshes[s.objects[mo].mesh];
    double ms = 0.0, gms = 0.0, step = 0.0;
    for (int f = 1; f <= 30; f++) {
        sdc_goto(&s, arm, f);
        if (m->deform_on && m->deformed && !m->deform_pending) out->cpu_deforms++;
        int count = 0;
        double w = 0.0, g = 0.0;
        if (liquid_sdf_stats(&s, dom, &count, &w, &g) && count > 0) out->sdf_frames++, ms += w, gms += g;
        LiquidStats ls;
        if (liquid_stats(&s, dom, &ls)) step += ls.ms_step;
    }
    out->sdf_ms = out->sdf_frames ? ms / out->sdf_frames : 0.0;
    out->sdf_gpu_ms = out->sdf_frames ? gms / out->sdf_frames : 0.0;
    out->step_ms = step / 30.0;
    LiquidDisplayData dd;
    if (liquid_display(&s, dom, &dd) && dd.count > 0) {
        // inside the character: closer to its axis (the ring centers' polyline) than 70% of its radius
        vec3 c[16];
        int n = sdc_ring_centers(&s, mo, c, 16);
        float rad = 0.7f * 1.6f / 6.0f;
        out->particles = dd.count;
        for (int i = 0; i < dd.count; i++) {
            vec3 p = v3(dd.pos[3 * i], dd.pos[3 * i + 1], dd.pos[3 * i + 2]);
            out->mean_z += p.z;
            float best = 1e9f;
            for (int k = 0; k + 1 < n; k++) {
                vec3 ab = v3_sub(c[k + 1], c[k]);
                float t = v3_dot(v3_sub(p, c[k]), ab) / fmaxf(v3_dot(ab, ab), 1e-12f);
                t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
                float dd2 = v3_len(v3_sub(p, v3_add(c[k], v3_scale(ab, t))));
                if (dd2 < best) best = dd2;
            }
            if (best < rad) out->inside++;
        }
        out->mean_z /= dd.count;
    }
    scene_clear(&s);
}

static void test_sdfcol_liquid(void) {
    printf("-- líquido: personagem animado como obstáculo (grade na GPU × voxelização na CPU × sem obstáculo)\n");
    LiquidGpu* lg = lqt_gpu();
    CHECK(lg != NULL, "solver do líquido na GPU");
    if (!lg) return;
    liquid_set_gpu(lg);
    SdcLiquidRun none, cpu, gpu;
    sdc_liquid_run(0, &none);
    sdc_liquid_run(1, &cpu);
    sdc_liquid_run(2, &gpu);
    printf("  sem obstáculo: %d partículas, %d dentro do personagem, altura média %.3f\n", none.particles, none.inside, none.mean_z);
    printf("  CPU: %d partículas, %d dentro, altura média %.3f; malha deformada na CPU em %d de 30 quadros; passo %.2f ms\n", cpu.particles,
           cpu.inside, cpu.mean_z, cpu.cpu_deforms, cpu.step_ms);
    printf("  GPU: %d partículas, %d dentro, altura média %.3f; malha deformada na CPU em %d de 30 quadros; grade %.2f ms (GPU %.2f ms); passo %.2f ms\n",
           gpu.particles, gpu.inside, gpu.mean_z, gpu.cpu_deforms, gpu.sdf_ms, gpu.sdf_gpu_ms, gpu.step_ms);
    CHECK(none.particles > 1000 && none.inside > none.particles / 50, "sem obstáculo a água ocupa o lugar do personagem (%d de %d partículas)",
          none.inside, none.particles);
    CHECK(gpu.sdf_frames >= 29, "com a opção, os quadros simulados usam a grade da GPU (%d)", gpu.sdf_frames);
    CHECK(gpu.particles == none.particles && gpu.inside <= gpu.particles / 200, "grade da GPU: a água fica fora do personagem (%d de %d dentro)",
          gpu.inside, gpu.particles);
    CHECK(gpu.cpu_deforms == 0, "a malha deformada do personagem não foi calculada na CPU em nenhum quadro (%d)", gpu.cpu_deforms);
    CHECK(gpu.mean_z > none.mean_z + 0.02, "o personagem desloca a água para cima (altura média %.3f × %.3f)", gpu.mean_z, none.mean_z);
    CHECK(fabs(gpu.mean_z - cpu.mean_z) < 0.03 && cpu.inside <= cpu.particles / 200, "GPU × CPU: altura média %.3f × %.3f", gpu.mean_z, cpu.mean_z);
    liquid_set_gpu(NULL);
}

typedef struct SdcHairRun {
    int points, inside; // simulated points at the last frame; inside the character
    int cpu_deforms, sdf_frames;
    double sdf_ms, sdf_gpu_ms, sim_ms;
    bool finite;
} SdcHairRun;

// A head with long hair over a character lying under it (the "shoulders"): the strands that fall on the sides rest on
// the character instead of crossing it. mode 0: the character is not a collider; 1: the physics world's triangles
// (CPU); 2: the GPU grids.
static void sdc_hair_run(int mode, SdcHairRun* out) {
    memset(out, 0, sizeof *out);
    static Scene s;
    scene_init_empty(&s);
    int head, ho;
    Hair* h = th_head(&s, &head, &ho, 300, 0.9f, 12, 1.2f, true);
    int arm;
    // radius 0.3 m; it starts out of the hair's reach and slides in beside the head, across the strands that grow that way
    g_sdc_from = v3(-0.9f, 2.0f, 0.45f), g_sdc_to = v3(-0.9f, 0.8f, 0.45f);
    g_sdc_slide = true;
    int mo = sdc_character(&s, g_sdc_from, 1.8f, &arm);
    h = object_hair(&s, &s.objects[ho]); // (the objects moved)
    phys_collision_defaults(&s.objects[mo].collision);
    s.objects[mo].collision.use = mode != 0;
    s.sim_gpu_colliders = mode == 2;
    s.gpu_skinning = true;
    const Mesh* m = &s.meshes[s.objects[mo].mesh];
    double ms = 0.0, gms = 0.0, sim = 0.0;
    for (int f = 1; f <= 40; f++) {
        scene_hair_catch_up(&s, f);
        sdc_goto(&s, arm, f);
        if (m->deform_on && m->deformed && !m->deform_pending) out->cpu_deforms++;
        double w = 0.0, g = 0.0;
        if (hair_sdf_stats(&w, &g) > 0) out->sdf_frames++, ms += w, gms += g;
        sim += hair_eval_profile()->sim_ms;
    }
    g_sdc_slide = false;
    out->sdf_ms = out->sdf_frames ? ms / out->sdf_frames : 0.0;
    out->sdf_gpu_ms = out->sdf_frames ? gms / out->sdf_frames : 0.0;
    out->sim_ms = sim / 40.0;
    vec3 c[16];
    int n = sdc_ring_centers(&s, mo, c, 16);
    float rad = 0.8f * 1.8f / 6.0f;
    const vec3* p = th_points(h);
    out->finite = p != NULL;
    for (uint32_t g = 0; p && g < h->guides.count; g++)
        for (uint32_t i = h->guides.start[g] + 1; i < h->guides.start[g + 1]; i++) {
            if (!(fabsf(p[i].x) < 1e6f && fabsf(p[i].y) < 1e6f && fabsf(p[i].z) < 1e6f)) out->finite = false;
            out->points++;
            float best = 1e9f;
            for (int k = 0; k + 1 < n; k++) {
                vec3 ab = v3_sub(c[k + 1], c[k]);
                float t = v3_dot(v3_sub(p[i], c[k]), ab) / fmaxf(v3_dot(ab, ab), 1e-12f);
                t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
                float d = v3_len(v3_sub(p[i], v3_add(c[k], v3_scale(ab, t))));
                if (d < best) best = d;
            }
            if (best < rad) out->inside++;
        }
    scene_clear(&s);
}

static void test_sdfcol_hair(void) {
    printf("-- hair: personagem animado como colisor (grade na GPU × triângulos na CPU × sem colisor)\n");
    hair_sim_gpu_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    SdcHairRun none, cpu, gpu;
    sdc_hair_run(0, &none);
    sdc_hair_run(1, &cpu);
    sdc_hair_run(2, &gpu);
    printf("  sem colisor: %d pontos, %d dentro do personagem\n", none.points, none.inside);
    printf("  CPU: %d dentro; malha deformada na CPU em %d de 40 quadros; simulação %.2f ms\n", cpu.inside, cpu.cpu_deforms, cpu.sim_ms);
    printf("  GPU: %d dentro; malha deformada na CPU em %d de 40 quadros; grade %.2f ms (GPU %.2f ms); simulação %.2f ms\n", gpu.inside,
           gpu.cpu_deforms, gpu.sdf_ms, gpu.sdf_gpu_ms, gpu.sim_ms);
    CHECK(none.finite && none.inside > none.points / 50, "sem colisor os fios atravessam o personagem (%d de %d pontos)", none.inside, none.points);
    CHECK(gpu.sdf_frames >= 39, "com a opção, os quadros simulados usam a grade da GPU (%d)", gpu.sdf_frames);
    CHECK(gpu.finite && gpu.inside <= none.inside / 8, "grade da GPU: os fios saem do personagem (%d pontos ainda dentro, presos pela forma; sem colisor %d)", gpu.inside,
          none.inside);
    CHECK(gpu.cpu_deforms == 0, "a malha deformada do personagem não foi calculada na CPU em nenhum quadro (%d)", gpu.cpu_deforms);
    CHECK(cpu.cpu_deforms >= 39, "sem a opção a CPU deforma a malha a cada quadro (%d de 40)", cpu.cpu_deforms);
    hair_sim_gpu_detach();
}

// tlender_tests bench-sdfcol: the reference scene of S2 (the health panel's k_vfx): a character of production size
// (51 thousand triangles, skinned to 6 bones) animated through the smoke, the liquid and the hair, its collider made
// as signed distance grids on the GPU. The line the health panel reads is the last one.
static int bench_sdfcol(void) {
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("bench-sdfcol: sem GPU (%s)\n", err);
        return 1;
    }
    printf("bench-sdfcol: %s\n", g_gpu.name);
    if (!simcol_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family)) {
        printf("bench-sdfcol: os colisores da GPU não iniciaram\n");
        return 1;
    }
    g_sdc_around = 160, g_sdc_rings = 160; // 25 760 vertices, 51 516 triangles
    SmokeGpu* sg = smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err);
    SdcSmokeRun smoke_cpu = { 0 }, smoke_gpu = { 0 };
    if (sg) {
        smoke_gpu_set_default(sg);
        smoke_sim_force_cpu(false);
        sdc_smoke_run(1, &smoke_cpu);
        sdc_smoke_run(2, &smoke_gpu);
        smoke_gpu_set_default(NULL);
        smoke_gpu_destroy(sg);
    }
    SdcLiquidRun liq_cpu = { 0 }, liq_gpu = { 0 };
    LiquidGpu* lg = lqt_gpu();
    if (lg) {
        liquid_set_gpu(lg);
        sdc_liquid_run(1, &liq_cpu);
        sdc_liquid_run(2, &liq_gpu);
        liquid_set_gpu(NULL);
    }
    SdcHairRun hair_cpu = { 0 }, hair_gpu = { 0 };
    hair_sim_gpu_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    sdc_hair_run(1, &hair_cpu);
    sdc_hair_run(2, &hair_gpu);
    hair_sim_gpu_detach();
    g_sdc_around = 24, g_sdc_rings = 60;
    simcol_detach();
    printf("personagem de 51516 triângulos (25760 vértices, 6 ossos), animado; tempos por quadro, média dos quadros simulados\n");
    printf("  fumaça 32³:   grade na GPU %.2f ms (GPU %.2f ms), malha deformada na CPU em %d quadros (sem a opção: %d)\n", smoke_gpu.sdf_ms,
           smoke_gpu.sdf_gpu_ms, smoke_gpu.cpu_deforms, smoke_cpu.cpu_deforms);
    printf("  líquido 32³:  grade na GPU %.2f ms (GPU %.2f ms), malha deformada na CPU em %d quadros (sem a opção: %d)\n", liq_gpu.sdf_ms,
           liq_gpu.sdf_gpu_ms, liq_gpu.cpu_deforms, liq_cpu.cpu_deforms);
    printf("  hair 300 fios: grade na GPU %.2f ms (GPU %.2f ms), malha deformada na CPU em %d quadros (sem a opção: %d)\n", hair_gpu.sdf_ms,
           hair_gpu.sdf_gpu_ms, hair_gpu.cpu_deforms, hair_cpu.cpu_deforms);
    printf("  terreno: ainda não usa a grade da GPU (colisores voxelizados na CPU)\n");
    int n = (smoke_gpu.sdf_frames > 0) + (liq_gpu.sdf_frames > 0) + (hair_gpu.sdf_frames > 0);
    double worst = fmax(smoke_gpu.sdf_ms, fmax(liq_gpu.sdf_ms, hair_gpu.sdf_ms));
    printf("SDF dos colisores na GPU, %d de 4 solvers, pior caso = %.2f ms por quadro\n", n, worst);
    return n == 3 ? 0 : 1;
}

static void test_sdfcol_fit(void) {
    printf("-- SDF na GPU: ajuste da grade\n");
    SdfGridDesc g = { 0 };
    sdf_grid_fit(v3(0, 0, 0), v3(1, 2, 0.5f), 0.01f, 64, 3, &g);
    bool fits = g.dim[0] <= 64 && g.dim[1] <= 64 && g.dim[2] <= 64 && g.cell > 0.01f;
    bool covers = g.lo.x <= -g.band && g.lo.x + (float)(g.dim[0] - 1) * g.cell >= 1.0f + g.band &&
                  g.lo.y + (float)(g.dim[1] - 1) * g.cell >= 2.0f + g.band && g.lo.z + (float)(g.dim[2] - 1) * g.cell >= 0.5f + g.band;
    CHECK(fits && covers, "caixa grande: célula cresce até caber em 64 por eixo (%.4f m, %d x %d x %d) e cobre a caixa com a faixa", g.cell,
          g.dim[0], g.dim[1], g.dim[2]);
    sdf_grid_fit(v3(0, 0, 0), v3(40, 40, 40), 0.01f, 4096, 2, &g);
    CHECK((double)g.dim[0] * g.dim[1] * g.dim[2] <= (double)SDF_MAX_CELLS, "o total de células respeita o teto (%d x %d x %d)", g.dim[0], g.dim[1],
          g.dim[2]);
}

// The scene's option goes to the .tlend as an optional line (no version bump) and comes back.
static void test_sdfcol_file(void) {
    static Scene s, r;
    scene_init_default(&s);
    char path[900], err[256] = "";
    sc_dir(path, sizeof path, "tlender_sdfcol_teste.tlend");
    View3D v;
    view3d_init(&v);
    bool saved_off = scene_save_file(&s, &v, path, err, sizeof err);
    bool loaded_off = saved_off && scene_load_file(&r, NULL, path, err, sizeof err);
    bool off = loaded_off && !r.sim_gpu_colliders;
    if (loaded_off) scene_clear(&r);
    s.sim_gpu_colliders = true;
    bool saved_on = scene_save_file(&s, &v, path, err, sizeof err);
    bool loaded_on = saved_on && scene_load_file(&r, NULL, path, err, sizeof err);
    bool on = loaded_on && r.sim_gpu_colliders;
    if (loaded_on) scene_clear(&r);
    CHECK(off && on, "a opção da cena vai e volta no .tlend (desligada: %d, ligada: %d) %s", off, on, err);
    scene_clear(&s);
    remove(path);
}

static void test_f2_sdfcol_all(void) {
    printf("\n== Colisores por SDF na GPU (S2) ==\n");
    test_sdfcol_fit();
    test_sdfcol_file();
    char err[256] = "";
    bool own = !g_gpu_ok;
    if (own) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("  sem GPU (%s): os testes do SDF na GPU ficam de fora\n", err);
        return;
    }
    SdfDevice* d = sdf_device_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    CHECK(d != NULL, "pipeline do SDF");
    if (d) {
        test_sdfcol_sphere(d);
        test_sdfcol_skinned(&g_gpu, d);
        sdf_device_destroy(d);
    }
    // the solvers: the scene glue on the same device
    bool col = simcol_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    CHECK(col && simcol_available(), "colisores da cena na GPU (sim_sdf)");
    if (col) {
        test_sdfcol_smoke();
        test_sdfcol_liquid();
        test_sdfcol_hair();
        simcol_detach();
    }
    (void)own; // (the device stays for the tests after this one: the liquid's GPU solver lives on it)
}
