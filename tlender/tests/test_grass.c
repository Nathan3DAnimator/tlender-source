// Grass field tests (tlender_tests grass; included by test_core.c): the roots (density, masks, tiles, ranks,
// determinism), the blades' shape (length kept, never below the ground), the wind (the breeze and a force field),
// objects that pass bend and flatten it and it stands back up, the level of detail and the plan (culling, budget), the
// render (the blades as hair primitives, CPU x GPU), the .tlend; bench-grass measures a 100 x 100 m field against the
// mesh grass of the foliage (foliage.c).
#include "grass.h"
#include "grass_render.h"

static int gr_field(Scene* s, float size, float density) {
    scene_init_empty(s);
    GrassSettings g;
    grass_settings_defaults(&g);
    g.density = density;
    g.dry = 0.0f;
    g.clumping = 0.0f; // the density exact (the clumps move it around)
    g.lod_distance = 10.0f; // the plan test's distances
    int o = grass_add_field(s, v3(0, 0, 0), size, 0.0f, &g);
    s->frame_current = 1;
    anim_evaluate_scene(s, 1.0f);
    scene_evaluate(s, -1);
    return o;
}

static void gr_eval(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_evaluate(s, -1);
}

static void test_grass_roots(void) {
    printf("Grama: raízes, máscaras e blocos\n");
    static Scene s;
    int o = gr_field(&s, 10.0f, 100.0f);
    GrassField* f = grass_field_of_object(&s, o);
    CHECK(f && f->root_count > 0, "campo com raízes (%u)", f ? f->root_count : 0);
    if (!f) {
        scene_clear(&s);
        return;
    }
    // the clumps keep the mean density: 100 per m^2 over 100 m^2
    CHECK(fabs((double)f->root_count - 10000.0) < 600.0, "densidade: %u raízes em 100 m² (esperado ~10000)", f->root_count);
    bool inside = true, up = true;
    for (uint32_t i = 0; i < f->root_count; i++) {
        const float* r = f->roots + (size_t)i * 4;
        inside = inside && fabsf(r[0]) <= 5.0001f && fabsf(r[1]) <= 5.0001f && fabsf(r[2]) < 1e-5f;
        uint32_t w;
        memcpy(&w, &r[3], sizeof w);
        vec3 n = grass_root_normal(w);
        up = up && n.z > 0.98f;
    }
    CHECK(inside && up, "raízes na superfície, normais para cima");
    // tiles: every root in exactly one, in its bounds, ranks rising from 0
    uint32_t sum = 0;
    bool in_tile = true, ranks = true;
    for (int t = 0; t < f->tile_count; t++) {
        const GrassTile* tl = &f->tiles[t];
        sum += tl->count;
        for (uint32_t k = 0; k < tl->count; k++) {
            const float* r = f->roots + (size_t)(tl->first + k) * 4;
            in_tile = in_tile && r[0] >= tl->lo.x - 1e-5f && r[0] <= tl->hi.x + 1e-5f && r[1] >= tl->lo.y - 1e-5f && r[1] <= tl->hi.y + 1e-5f;
            uint32_t w;
            memcpy(&w, &r[3], sizeof w);
            float u = grass_root_rank(w);
            ranks = ranks && fabsf(u - ((float)k + 0.5f) / (float)tl->count) < 1.0f / (float)tl->count + 2.0f / 65536.0f;
        }
    }
    CHECK(sum == f->root_count && in_tile && ranks, "blocos: %d, as raízes nos seus, posto 0..1 em ordem (%u)", f->tile_count, sum);
    // a uniform share: the first half of each tile covers the whole tile (the LOD's prefix), not one corner
    double cx = 0, cy = 0;
    int nh = 0;
    for (int t = 0; t < f->tile_count; t++) {
        const GrassTile* tl = &f->tiles[t];
        for (uint32_t k = 0; k < tl->count / 2; k++) {
            const float* r = f->roots + (size_t)(tl->first + k) * 4;
            cx += r[0] - 0.5 * (tl->lo.x + tl->hi.x);
            cy += r[1] - 0.5 * (tl->lo.y + tl->hi.y);
            nh++;
        }
    }
    CHECK(nh > 0 && fabs(cx / nh) < 0.05 && fabs(cy / nh) < 0.05, "metade de cada bloco espalhada pelo bloco (%.3f, %.3f)", nh ? cx / nh : 0, nh ? cy / nh : 0);
    // determinism: the same settings, the same roots
    float* copy = malloc(sizeof(float) * 4 * f->root_count);
    uint32_t n0 = f->root_count;
    memcpy(copy, f->roots, sizeof(float) * 4 * n0);
    GrassSettings* g = grass_settings_of(&s, o);
    g->seed = 1;
    gr_eval(&s, 1);
    f = grass_field_of_object(&s, o);
    bool differs = f->root_count != n0 || memcmp(copy, f->roots, sizeof(float) * 4 * n0) != 0;
    g->seed = 0;
    gr_eval(&s, 1);
    f = grass_field_of_object(&s, o);
    bool same = f->root_count == n0 && memcmp(copy, f->roots, sizeof(float) * 4 * n0) == 0;
    CHECK(differs && same, "determinístico (outra semente, outras raízes; a mesma de novo, iguais)");
    free(copy);
    // a vertex group: weight 1 on x < 0, 0 on x > 0
    Mesh* m = &s.meshes[s.objects[o].mesh];
    int vg = mesh_vgroup_add(m, "Grama");
    for (uint32_t v = 0; v < m->vert_count; v++) m->vgroups[vg].w[v] = m->co[v].x < -0.01f ? 1.0f : 0.0f;
    m->weight_revision++;
    snprintf(g->vgroup, sizeof g->vgroup, "Grama");
    gr_eval(&s, 1);
    f = grass_field_of_object(&s, o);
    int right = 0;
    for (uint32_t i = 0; i < f->root_count; i++) right += f->roots[(size_t)i * 4] > 0.35f; // past the weight's ramp
    CHECK(f->root_count > 3500 && f->root_count < 6500 && right == 0, "grupo de vértices: só a metade com peso (%u, %d do outro lado)",
          f->root_count, right);
    g->invert_mask = true;
    gr_eval(&s, 1);
    f = grass_field_of_object(&s, o);
    int left = 0;
    for (uint32_t i = 0; i < f->root_count; i++) left += f->roots[(size_t)i * 4] < -0.35f;
    CHECK(left == 0 && f->root_count > 3500, "invertido: a outra metade (%u)", f->root_count);
    g->vgroup[0] = '\0';
    g->invert_mask = false;
    // the settings by name (the .tlend line)
    char buf[4096];
    Modifier* md = &s.mods.items[mods_find(&s, o, MOD_GRASS)];
    md->grass.height = 0.42f;
    md->grass.interact = GRASS_INTERACT_COLLIDERS;
    snprintf(md->grass.material, sizeof md->grass.material, "Capim");
    modifier_params(md, buf, sizeof buf);
    Modifier back;
    modifier_defaults(&back, MOD_GRASS);
    modifier_set_params(&back, buf);
    CHECK(fabsf(back.grass.height - 0.42f) < 1e-6f && back.grass.interact == GRASS_INTERACT_COLLIDERS &&
              strcmp(back.grass.material, "Capim") == 0 && back.grass.uid == md->grass.uid,
          "ajustes por nome ida e volta");
    scene_clear(&s);
}

// A blade's points (object space) of root i with 5 segments
static bool blade(const GrassField* f, uint32_t i, vec3* pts) { return grass_blade_points(f, i, 5, 1.0f, pts, NULL, NULL); }

static float blade_len(const vec3* pts) {
    float l = 0;
    for (int k = 0; k < 5; k++) {
        vec3 a = v3_scale(v3_add(pts[k * 2], pts[k * 2 + 1]), 0.5f), b = v3_scale(v3_add(pts[k * 2 + 2], pts[k * 2 + 3]), 0.5f);
        l += v3_len(v3_sub(b, a));
    }
    return l;
}

static void test_grass_blades(void) {
    printf("Grama: lâminas, vento e interação\n");
    static Scene s;
    int o = gr_field(&s, 8.0f, 60.0f);
    GrassSettings* g = grass_settings_of(&s, o);
    // still air, no lean: upright blades of the field's heights
    g->wind_speed = 0.0f;
    g->sway = 0.0f;
    g->bend = 0.0f;
    g->bend_random = 0.0f;
    g->height_random = 0.0f;
    g->clumping = 0.0f;
    gr_eval(&s, 1);
    GrassField* f = grass_field_of_object(&s, o);
    vec3 pts[12];
    bool upright = true;
    for (uint32_t i = 0; i < 200 && i < f->root_count; i++) {
        blade(f, i, pts);
        vec3 root = v3_scale(v3_add(pts[0], pts[1]), 0.5f), tip = pts[10];
        upright = upright && fabsf(tip.x - root.x) < 1e-4f && fabsf(tip.y - root.y) < 1e-4f && fabsf(tip.z - g->height) < 0.002f;
    }
    CHECK(upright, "sem vento nem inclinação: lâminas retas da altura do campo");
    // a lean and a breeze: the length is kept (Jahrmann's correction) and the tips stay above the ground
    g->bend = 0.4f;
    g->bend_random = 0.6f;
    g->wind_speed = 6.0f;
    g->wind_direction = 0.0f; // +X
    g->gust = 0.0f;
    gr_eval(&s, 1);
    f = grass_field_of_object(&s, o);
    float worst = 0.0f;
    bool above = true;
    double dx = 0.0;
    for (uint32_t i = 0; i < 500 && i < f->root_count; i++) {
        blade(f, i, pts);
        float l = blade_len(pts);
        worst = fmaxf(worst, fabsf(l - g->height) / g->height);
        for (int k = 0; k < 12; k++) above = above && pts[k].z > -1e-4f;
        dx += pts[10].x - pts[0].x;
    }
    CHECK(worst < 0.08f && above, "inclinadas e ao vento: comprimento mantido (pior %.1f%%), acima do chão", worst * 100.0f);
    CHECK(dx / 500.0 > 0.05 * g->height, "a brisa leva as pontas para +X (%.3f m em média)", dx / 500.0);
    // a force field: the wind grid, the tips along the field's wind
    g->wind_speed = 0.0f;
    int e = scene_add_empty(&s, v3(0, -6, 0.5f));
    Object* w = &s.objects[e];
    phys_field_defaults(&w->field, FIELD_WIND);
    w->field.strength = 8.0f;
    w->field.noise = 0.0f;
    w->field.flow = 0.0f;
    w->rot = v3(-TL_PI * 0.5f, 0, 0); // its Z along +Y
    gr_eval(&s, 2);
    f = grass_field_of_object(&s, o);
    double dy = 0.0;
    for (uint32_t i = 0; i < 500 && i < f->root_count; i++) {
        blade(f, i, pts);
        dy += pts[10].y - pts[0].y;
    }
    GrassStats st;
    grass_stats(&s, o, &st);
    CHECK(st.wind_fields && dy / 500.0 > 0.04 * g->height, "um campo de vento (+Y) move as pontas (%.3f m)", dy / 500.0);
    s.objects[e].field.type = FIELD_NONE;
    // an object passes: it flattens the grass under it, which then stands back up
    g->bend = 0.0f;
    g->bend_random = 0.0f;
    g->recover = 0.5f;
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0.3f));
    s.objects[cube].scale = v3(0.5f, 0.5f, 0.5f);
    gr_eval(&s, 3);
    f = grass_field_of_object(&s, o);
    float under = 0.0f, away = 0.0f;
    int nu = 0, na = 0;
    for (uint32_t i = 0; i < f->root_count; i++) {
        const float* r = f->roots + (size_t)i * 4;
        float d = sqrtf(r[0] * r[0] + r[1] * r[1]);
        if (d > 0.3f && d < 2.5f) continue;
        blade(f, i, pts);
        if (d <= 0.3f) under += pts[10].z, nu++;
        else away += pts[10].z, na++;
    }
    under /= nu ? (float)nu : 1.0f;
    away /= na ? (float)na : 1.0f;
    grass_stats(&s, o, &st);
    CHECK(st.trampled && nu > 0 && under < 0.5f * away, "um cubo sobre a grama a deita (pontas a %.3f m sob ele, %.3f m longe)", under, away);
    s.objects[cube].loc = v3(30, 30, 30); // gone
    float last = under;
    for (int fr = 4; fr <= 40; fr++) gr_eval(&s, fr);
    f = grass_field_of_object(&s, o);
    under = 0.0f;
    nu = 0;
    for (uint32_t i = 0; i < f->root_count; i++) {
        const float* r = f->roots + (size_t)i * 4;
        if (r[0] * r[0] + r[1] * r[1] > 0.09f) continue;
        blade(f, i, pts);
        under += pts[10].z, nu++;
    }
    under /= nu ? (float)nu : 1.0f;
    CHECK(under > 0.9f * away && under > last, "o cubo sai e a grama se levanta (%.3f m)", under);
    scene_clear(&s);
}

static void test_grass_plan(void) {
    printf("Grama: nível de detalhe e plano da vista\n");
    static Scene s;
    int o = gr_field(&s, 100.0f, 50.0f);
    GrassField* f = grass_field_of_object(&s, o);
    CHECK(f && f->root_count > 400000, "campo de 100 x 100 m (%u raízes, %d blocos, %.0f ms)", f ? f->root_count : 0,
          f ? f->tile_count : 0, f ? f->ms_roots : 0.0);
    if (!f) {
        scene_clear(&s);
        return;
    }
    float lod = f->set.lod_distance;
    CHECK(grass_keep(f, lod * 0.5f, 1.0f) == 1.0f && fabsf(grass_keep(f, lod * 2.0f, 1.0f) - 0.5f) < 1e-4f,
          "densidade mantida: 1 até %.0f m, metade no dobro", lod);
    // a camera at the field's edge looking along +X: only the tiles in front, fewer blades far
    mat4 view = mat4_look_at(v3(-50, 0, 1.7f), v3(0, 0, 0), v3(0, 0, 1));
    mat4 proj = mat4_perspective(1.0f, 16.0f / 9.0f, 0.05f, 1000.0f);
    GrassView gv;
    grass_view_from_viewproj(&gv, mat4_mul(proj, view), v3(-50, 0, 1.7f));
    GrassDraw* d = malloc(sizeof *d * (size_t)f->tile_count);
    float scale;
    double bl, tr;
    int n = grass_plan(f, object_matrix(&s.objects[o]), &gv, d, f->tile_count, &scale, &bl, &tr);
    bool front = true;
    double near_share = 0, far_share = 0;
    int nn = 0, nf = 0;
    for (int k = 0; k < n; k++) {
        // the tile of the draw (its first root's)
        const float* r = f->roots + (size_t)d[k].first * 4;
        front = front && r[0] > -52.0f;
        int t = -1;
        for (int q = 0; q < f->tile_count && t < 0; q++)
            if (f->tiles[q].first == d[k].first) t = q;
        double share = t >= 0 && f->tiles[t].count ? (double)d[k].count / f->tiles[t].count : 0.0;
        if (r[0] < -45.0f && fabsf(r[1]) < 3.0f) near_share += share, nn++;
        if (r[0] > 30.0f && fabsf(r[1]) < 10.0f) far_share += share, nf++;
    }
    CHECK(n > 0 && n < f->tile_count && front, "só os blocos no enquadramento (%d de %d)", n, f->tile_count);
    CHECK(nn > 0 && nf > 0 && near_share / nn > 0.9 && far_share / nf < 0.2, "perto inteiros (%.2f), longe uma fração (%.2f)",
          nn ? near_share / nn : 0, nf ? far_share / nf : 0);
    // a budget: the plan scales the density to it
    gv.max_blades = bl * 0.25;
    double bl2, tr2;
    grass_plan(f, object_matrix(&s.objects[o]), &gv, d, f->tile_count, &scale, &bl2, &tr2);
    CHECK(scale < 0.3f && bl2 <= gv.max_blades * 1.05 + n, "orçamento: escala %.2f, %.0f lâminas (máx. %.0f)", scale, bl2, gv.max_blades);
    free(d);
    scene_clear(&s);
}

static void test_grass_render(void) {
    printf("Grama no render: lâminas como hair, CPU x GPU\n");
    static Scene s;
    empty_scene(&s);
    s.render.max_bounces = 1;
    GrassSettings g;
    grass_settings_defaults(&g);
    g.density = 1500.0f;
    g.height = 0.3f;
    g.width = 0.012f;
    g.wind_speed = 0.0f;
    g.sway = 0.0f;
    int o = grass_add_field(&s, v3(0, 0, 0), 2.0f, 0.0f, &g);
    int sun = scene_add_light_type(&s, v3(0, 0, 4), LIGHT_SUN);
    s.objects[sun].light_power_w = 3.0f;
    s.objects[sun].rot = v3(0.9f, 0.0f, 0.6f); // low from the side
    s.render.world_color[0] = 0.18f, s.render.world_color[1] = 0.2f, s.render.world_color[2] = 0.24f;
    gr_eval(&s, 1);
    RenderCamera cam; // low, from the side: the blades stand up (from above one sees mostly the ground)
    memset(&cam, 0, sizeof cam);
    cam.pos = v3(0, -2.2f, 0.35f);
    cam.fwd = v3_norm(v3(0, 1.0f, -0.12f));
    cam.right = v3(1, 0, 0);
    cam.up = v3_cross(cam.right, cam.fwd);
    cam.half_w = cam.half_h = 0.35f;
    cam.ortho = false;
    cam.width = cam.height = 48;
    GrassRender gr;
    CHECK(grass_render_begin(&s, &cam, &gr) && gr.count == 1 && gr.tris > 0, "grama no render: %u triângulos", gr.tris);
    uint32_t tris = gr.tris;
    if (getenv("TLENDER_GRASS_PNG") && gr.count) { // the blades' height in the render
        float* vv = malloc(sizeof(float) * 9 * gr.tris);
        float* aa = malloc(sizeof(float) * RENDER_TRI_ATTR * gr.tris);
        float* ii = malloc(sizeof(float) * gr.info_floats + 4);
        grass_render_emit(&s, &gr, 0, vv, aa, 0, 0, ii, 0);
        float zmax = 0, zsum = 0;
        for (uint32_t t = 0; t < gr.tris * 3; t++) zmax = fmaxf(zmax, vv[t * 3 + 2]), zsum += vv[t * 3 + 2];
        printf("  render: %u lâminas, z máx %.3f, médio %.3f, 1o tri %.3f %.3f %.3f / %.3f %.3f %.3f / %.3f %.3f %.3f\n", gr.fl[0].blades, zmax,
               zsum / (gr.tris * 3), vv[0], vv[1], vv[2], vv[3], vv[4], vv[5], vv[6], vv[7], vv[8]);
        free(vv), free(aa), free(ii);
    }
    grass_render_free(&gr);
    RenderScene rs;
    char err[256] = "";
    bool ok = render_scene_build_ex(&s, &cam, 1, &rs, err, sizeof err);
    int hair = 0;
    for (uint32_t t = 0; ok && t < rs.ntris; t++) {
        int kind;
        memcpy(&kind, &rs.tri_attr[(size_t)t * RENDER_TRI_ATTR + 19], sizeof kind);
        hair += kind == KPRIM_HAIR;
    }
    CHECK(ok && (uint32_t)hair == tris, "cena do render: %d triângulos de lâmina (hair) %s", hair, err);
    if (ok) render_scene_free(&rs);
    // the field's own material: green, root darker than the tips
    float* a = cpu_image(&s, &cam, 16);
    float* b = gpu_image(&s, &cam, 16, NULL);
    if (getenv("TLENDER_GRASS_PNG")) { // a larger look at it
        RenderCamera big = cam;
        big.width = big.height = 400;
        float* c = gpu_image(&s, &big, 32, NULL);
        if (!c) c = cpu_image(&s, &big, 16);
        if (c) save_png(c, 400, 400, "grass_render.png");
        free(c);
    }
    if (a) { // greener than the same view without the grass
        Modifier* gm = &s.mods.items[mods_find(&s, o, MOD_GRASS)];
        gm->flags &= ~(uint32_t)MODF_RENDER;
        float* n = cpu_image(&s, &cam, 16);
        gm->flags |= MODF_RENDER;
        double ga = 0, gn = 0, ta = 0, tn = 0;
        for (int k = 0; n && k < 48 * 48; k++) {
            ga += a[k * 3 + 1], ta += a[k * 3] + a[k * 3 + 1] + a[k * 3 + 2];
            gn += n[k * 3 + 1], tn += n[k * 3] + n[k * 3 + 1] + n[k * 3 + 2];
        }
        CHECK(n && ga / ta > gn / tn + 0.01, "a grama deixa a imagem verde (fração de verde %.3f, sem grama %.3f)", ga / ta, n ? gn / tn : 0.0);
        free(n);
    }
    if (a && b) {
        double diff = 0;
        for (int k = 0; k < 48 * 48 * 3; k++) diff += fabs((double)a[k] - b[k]);
        diff /= 48.0 * 48.0 * 3.0;
        CHECK(diff < 0.03, "grama: CPU x GPU, diferença média %.4f", diff);
    }
    free(a), free(b);
    // the budget caps the triangles
    grass_settings_of(&s, o)->render_budget = 0.002f; // 2000
    gr_eval(&s, 1);
    grass_render_begin(&s, &cam, &gr);
    CHECK(gr.tris <= 2100 && gr.tris > 0, "orçamento do render: %u triângulos (máx. 2000)", gr.tris);
    grass_render_free(&gr);
    scene_clear(&s);
}

static void test_grass_file(void) {
    printf("Grama: .tlend e cena\n");
    static Scene s;
    int o = gr_field(&s, 4.0f, 200.0f);
    GrassSettings* g = grass_settings_of(&s, o);
    g->height = 0.61f;
    g->dry = 0.4f;
    snprintf(g->vgroup, sizeof g->vgroup, "Musgo");
    uint32_t uid = g->uid;
    char path[512];
    snprintf(path, sizeof path, "%s", "test_grass.tlend");
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    static Scene t;
    ok = ok && scene_load_file(&t, &v, path, err, sizeof err);
    int to = -1;
    for (int i = 0; ok && i < t.object_count; i++)
        if (grass_settings_of(&t, i)) to = i;
    GrassSettings* tg = to >= 0 ? grass_settings_of(&t, to) : NULL;
    CHECK(ok && tg && fabsf(tg->height - 0.61f) < 1e-6f && fabsf(tg->dry - 0.4f) < 1e-6f && strcmp(tg->vgroup, "Musgo") == 0 &&
              tg->uid == uid,
          "modificador Campo de grama ida e volta (%s)", err);
    // duplicated object: its own field (a uid of its own), the same roots
    scene_select_only(&s, o);
    scene_duplicate_selected(&s);
    gr_eval(&s, 1);
    int fields = grass_field_count(&s);
    CHECK(fields == 2, "duplicado: dois campos (%d)", fields);
    remove(path);
    if (ok) scene_clear(&t);
    scene_clear(&s);
    CHECK(grass_field_count(&s) == 0, "cena limpa: nenhum campo");
}

static void test_grass_all(void) {
    test_grass_roots();
    test_grass_blades();
    test_grass_plan();
    test_grass_file();
}

static void test_grass_gpu(void) { test_grass_render(); }

// bench-grass [size] [density]: a field of size x size m; the roots, the plan of a camera on the ground and one above,
// the render's blades; and the foliage's mesh grass (foliage.c) at the same density for comparison.
static int bench_grass(float size, float density) {
    static Scene s;
    double t0 = tl_time_seconds();
    int o = gr_field(&s, size, density);
    double t1 = tl_time_seconds();
    GrassField* f = grass_field_of_object(&s, o);
    if (!f) return 1;
    printf("campo %.0f x %.0f m, %.0f lâminas/m²: %.2f milhões de raízes, %d blocos; raízes %.0f ms (avaliar %.0f ms), %.0f MB\n",
           size, size, density, f->root_count / 1e6, f->tile_count, f->ms_roots, (t1 - t0) * 1e3, f->root_count * 16.0 / 1048576.0);
    // a frame of the field (wind, trample with a cube, parameters)
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0.4f));
    s.objects[cube].scale = v3(0.4f, 0.4f, 0.4f);
    double tf = tl_time_seconds();
    for (int fr = 2; fr < 22; fr++) {
        s.objects[cube].loc.x = (float)fr * 0.2f;
        gr_eval(&s, fr);
    }
    f = grass_field_of_object(&s, o);
    printf("  quadro (vento, objeto passando): %.3f ms (grama %.3f ms)\n", (tl_time_seconds() - tf) * 1e3 / 20.0, f->ms_frame);
    GrassDraw* d = malloc(sizeof *d * (size_t)f->tile_count);
    struct {
        const char* name;
        vec3 eye, at;
    } cams[2] = { { "no chão", v3(-size * 0.5f, 0, 1.7f), v3(0, 0, 0) }, { "do alto", v3(-size * 0.6f, -size * 0.6f, size * 0.5f), v3(0, 0, 0) } };
    for (int c = 0; c < 2; c++) {
        GrassView gv;
        mat4 vp = mat4_mul(mat4_perspective(0.9f, 16.0f / 9.0f, 0.05f, 2000.0f), mat4_look_at(cams[c].eye, cams[c].at, v3(0, 0, 1)));
        grass_view_from_viewproj(&gv, vp, cams[c].eye);
        float scale;
        double bl, tr;
        double tp = tl_time_seconds();
        int n = 0;
        for (int k = 0; k < 20; k++) n = grass_plan(f, object_matrix(&s.objects[o]), &gv, d, f->tile_count, &scale, &bl, &tr);
        printf("  vista %s: %d blocos, %.2f milhões de lâminas, %.1f milhões de triângulos (escala %.2f), plano %.3f ms\n", cams[c].name, n,
               bl / 1e6, tr / 1e6, scale, (tl_time_seconds() - tp) * 1e3 / 20.0);
        RenderCamera rc;
        memset(&rc, 0, sizeof rc);
        rc.pos = cams[c].eye;
        rc.fwd = v3_norm(v3_sub(cams[c].at, cams[c].eye));
        rc.right = v3_norm(v3_cross(rc.fwd, v3(0, 0, 1)));
        rc.up = v3_cross(rc.right, rc.fwd);
        rc.half_w = tanf(0.45f) * 16.0f / 9.0f, rc.half_h = tanf(0.45f);
        rc.ortho = false;
        rc.width = 1920, rc.height = 1080;
        GrassRender gr;
        double tr0 = tl_time_seconds();
        grass_render_begin(&s, &rc, &gr);
        size_t nt = gr.tris;
        float* verts = malloc(sizeof(float) * 9 * (nt ? nt : 1));
        float* attr = malloc(sizeof(float) * RENDER_TRI_ATTR * (nt ? nt : 1));
        float* info = malloc(sizeof(float) * (gr.info_floats ? gr.info_floats : 1));
        double tr1 = tl_time_seconds();
        if (verts && attr && info && gr.count) grass_render_emit(&s, &gr, 0, verts, attr, 0, 0, info, 0);
        double tr2 = tl_time_seconds();
        printf("  render %s: %.2f milhões de lâminas, %.2f milhões de triângulos (%.0f MB): plano %.0f ms, triângulos %.0f ms\n",
               cams[c].name, gr.count ? gr.fl[0].blades / 1e6 : 0.0, nt / 1e6, nt * (9.0 + RENDER_TRI_ATTR) * 4.0 / 1048576.0,
               (tr1 - tr0) * 1e3, (tr2 - tr1) * 1e3);
        free(verts), free(attr), free(info);
        grass_render_free(&gr);
    }
    free(d);
    scene_clear(&s);
    // the foliage's mesh grass (the old Grass): blades as a mesh deformed on the CPU, at the same density on 2 x 2 m
    for (int k = 0; k < 2; k++) {
        float area = k ? 4.0f : 2.0f;
        scene_init_empty(&s);
        FoliageGen gg;
        foliage_gen_defaults(&gg, PLANT_GRASS);
        gg.area = area;
        gg.count = (int)(density * area * area);
        double g0 = tl_time_seconds();
        foliage_add_plant(&s, &gg, NULL, v3(0, 0, 0));
        double g1 = tl_time_seconds();
        int e = scene_add_empty(&s, v3(-5, 0, 1));
        phys_field_defaults(&s.objects[e].field, FIELD_WIND);
        s.objects[e].field.strength = 5.0f;
        s.objects[e].rot = v3(0, TL_PI * 0.5f, 0);
        double ts = tl_time_seconds();
        for (int fr = 1; fr <= 10; fr++) gr_eval(&s, fr);
        double ms = (tl_time_seconds() - ts) * 1e3 / 10.0;
        printf("folhagem (a Grama antiga): %.0f x %.0f m, %d lâminas: gerar %.0f ms, %.2f ms/quadro = %.4f ms por lâmina "
               "(o campo de %.0f m inteiro: ~%.0f s/quadro)\n",
               area, area, gg.count, (g1 - g0) * 1e3, ms, ms / gg.count, size, ms / gg.count * density * size * size / 1000.0);
        scene_clear(&s);
    }
    return 0;
}

// grass-scene <file> [size] [density]: the Grass Field preset (size x size m with hills), a sphere rolling through it
// (keys), a wind field, a camera and a sun, for the app.
static int grass_scene(const char* path, float size, float density) {
    static Scene s;
    scene_init_default(&s); // the cube, a light and a camera
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) s.objects[i].loc = v3(3.0f, 2.0f, 1.0f);
    GrassSettings g;
    grass_settings_defaults(&g);
    g.density = density;
    int o = grass_add_field(&s, v3(0, 0, 0), size, size > 20.0f ? 2.5f : 0.0f, &g);
    int ball = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(-6, 0, 0.5f));
    s.objects[ball].scale = v3(0.5f, 0.5f, 0.5f);
    s.objects[ball].loc = v3(-6, -1, 0.5f);
    anim_key_object(&s, ball, 1, KEY_LOC, 0, 0);
    s.objects[ball].loc = v3(6, 1, 0.5f);
    anim_key_object(&s, ball, 120, KEY_LOC, 0, 0);
    int e = scene_add_empty(&s, v3(-10, 0, 1));
    phys_field_defaults(&s.objects[e].field, FIELD_WIND);
    s.objects[e].field.strength = 3.0f;
    s.objects[e].rot = v3(0, TL_PI * 0.5f, 0);
    int sun = scene_add_light_type(&s, v3(0, 0, 10), LIGHT_SUN);
    s.objects[sun].rot = v3(0.7f, 0.2f, 0.4f);
    s.objects[sun].light_power_w = 4.0f;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_CAMERA) {
            s.objects[i].loc = v3(-9.0f, -9.0f, 2.5f);
            s.objects[i].rot = v3(1.35f, 0.0f, -0.785f);
        }
    s.frame_end = 120;
    scene_select_only(&s, o);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// grass-old-scene <file> [side] [density]: the foliage's mesh grass (the old Grass preset) over side x side m with a wind
// field, to measure it in the app against the grass field.
static int grass_old_scene(const char* path, float side, float density) {
    static Scene s;
    scene_init_default(&s);
    FoliageGen gg;
    foliage_gen_defaults(&gg, PLANT_GRASS);
    gg.area = side;
    gg.count = (int)(density * side * side);
    int o = foliage_add_plant(&s, &gg, NULL, v3(0, 0, 0));
    int e = scene_add_empty(&s, v3(-8, 0, 2));
    phys_field_defaults(&s.objects[e].field, FIELD_WIND);
    s.objects[e].field.strength = 5.0f;
    s.objects[e].rot = v3(0, TL_PI * 0.5f, 0);
    if (o >= 0) scene_select_only(&s, o);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = o >= 0 && scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s (%d lâminas)\n", path, ok ? "gravado" : err, gg.count);
    scene_clear(&s);
    return ok ? 0 : 1;
}

int test_grass_main(int argc, char** argv) {
    if (strcmp(argv[1], "grass-old-scene") == 0 && argc > 2)
        return grass_old_scene(argv[2], argc > 3 ? (float)atof(argv[3]) : 10.0f, argc > 4 ? (float)atof(argv[4]) : 800.0f);
    if (strcmp(argv[1], "grass-scene") == 0) {
        if (argc < 3) {
            printf("uso: grass-scene <arquivo> [tamanho] [densidade]\n");
            return 1;
        }
        return grass_scene(argv[2], argc > 3 ? (float)atof(argv[3]) : 100.0f, argc > 4 ? (float)atof(argv[4]) : 800.0f);
    }
    if (strcmp(argv[1], "bench-grass") == 0)
        return bench_grass(argc > 2 ? (float)atof(argv[2]) : 100.0f, argc > 3 ? (float)atof(argv[3]) : 800.0f);
    test_grass_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    test_grass_gpu();
    if (g_gpu_ok) {
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
