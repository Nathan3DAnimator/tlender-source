// The rain and the snow, wave 0.11 (rain.h, rain_obj.h, kernel/kernel_rain.h): a character under the rain in the same
// frame (the map's moving objects' layer: no update in place or rebuild for it), its own wetness that stays when it
// leaves the rain and dries slowly (deterministic over jumps on the timeline), the drops on it with gravity and inertia,
// the splashes shaped by the surface and the drop's angle, the Wet and Snow nodes (CPU x GPU), the snow's flakes and
// cover, the force fields on the drops, the .tlend v87. Included by test_core.c after test_rain.c (its helpers), run
// by test_rain_all (`tlender_tests rain`).

#include "rain_obj.h"
// kernel_rain.h's splashes are called directly (rain_impacts_on); its triangle reads aren't (no scene here)
static inline KTriangle fetch_triangle(const KernelGlobals* kg, int prim) {
    (void)kg, (void)prim;
    KTriangle t;
    memset(&t, 0, sizeof t);
    return t;
}
#include "kernel/kernel_rain.h"

// A character's stand-in: a column 0.5 m across and 1.8 m high (rings of 4 quads) on a two-bone armature at `at`
// (the armature object moves it; the upper bone bends it). *arm, *upper: the armature object and the upper bone.
static int rain_char(Scene* s, vec3 at, int rings, int* arm, int* upper) {
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    for (int i = 0; i <= rings; i++) {
        float z = 1.8f * (float)i / (float)rings;
        mesh_add_vert(m, v3(-0.25f, -0.25f, z));
        mesh_add_vert(m, v3(0.25f, -0.25f, z));
        mesh_add_vert(m, v3(0.25f, 0.25f, z));
        mesh_add_vert(m, v3(-0.25f, 0.25f, z));
    }
    for (int i = 0; i < rings; i++)
        for (int k = 0; k < 4; k++) {
            uint32_t a = (uint32_t)(i * 4 + k), b = (uint32_t)(i * 4 + (k + 1) % 4);
            uint32_t f[4] = { a, b, b + 4, a + 4 };
            mesh_add_face(m, f, 4);
        }
    uint32_t bottom[4] = { 3, 2, 1, 0 }, top[4] = { (uint32_t)rings * 4, (uint32_t)rings * 4 + 1, (uint32_t)rings * 4 + 2, (uint32_t)rings * 4 + 3 };
    mesh_add_face(m, bottom, 4);
    mesh_add_face(m, top, 4);
    mesh_rebuild(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Personagem", at);
    o->mesh = mi;
    int col = s->object_count - 1;
    int a = scene_add_armature(s, at);
    Armature* am = object_armature(s, &s->objects[a]);
    am->bones[0].tail = v3(0, 0, 0.9f);
    int b1 = armature_add_bone(am, "Upper", v3(0, 0, 0.9f), v3(0, 0, 1.8f));
    armature_set_bone_parent(am, b1, 0, true);
    armature_update(am);
    s->active = a;
    scene_set_parent(s, col, a, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s->objects[col].deform_modifier = true;
    s->objects[col].deform_armature = a;
    armature_create_weights(am, mat4_identity(), &s->meshes[mi], WEIGHTS_AUTO); // the mesh where the armature is
    scene_update_world(s);
    if (arm) *arm = a;
    if (upper) *upper = b1;
    return col;
}

static void rain2_eval(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// The column's top center in the world (its evaluated mesh: the deformed one).
static vec3 rain2_top(const Scene* s, int col) {
    const Mesh* me = object_eval_mesh(s, &s->objects[col]);
    mat4 w = object_matrix(&s->objects[col]);
    vec3 c = v3(0, 0, 0);
    int n = (int)me->vert_count;
    for (int k = n - 4; k < n; k++) c = v3_add(c, mat4_mul_point(w, me->co[k]));
    return v3_scale(c, 0.25f);
}

static float rain2_avg(const float* v, int a, int b) {
    double s = 0.0;
    for (int i = a; i < b; i++) s += v[i];
    return b > a ? (float)(s / (b - a)) : 0.0f;
}

static void rain2_ground(Scene* s) { rain_grid(s, -10, -10, 10, 10, 0.0f, 4, 4, NULL); }

static void rain2_key_x(Scene* s, int obj, float frame, float x) {
    s->objects[obj].loc.x = x;
    anim_key_object(s, obj, frame, KEY_LOC, 0, 0);
}

// 3. The character moves under the rain: the map has it where it is in the same frame (its layer of moving objects),
// with no full build while it walks (the old map on a worker meanwhile was the lag) and no update in place of the
// static map for it.
static void test_rain_char_sync(void) {
    printf("rain: personagem animado na chuva, no mesmo quadro (camada dos objetos que se movem)\n");
    static Scene s;
    empty_scene(&s);
    rain_settings_default(&s.rain);
    s.rain.enabled = true;
    s.rain.wind_speed = 0.0f;
    s.rain.resolution = 512;
    s.frame_start = 1, s.frame_end = 60;
    rain2_ground(&s);
    int arm, upper;
    int col = rain_char(&s, v3(-4, 0, 0), 8, &arm, &upper);
    rain2_key_x(&s, arm, 1, -4.0f);
    rain2_key_x(&s, arm, 49, 4.0f);
    rain2_eval(&s, 1);
    rain_map_get(&s);
    const RainMap* m = rain_map_peek(&s);
    int builds = 0, bad = 0, updates0 = m ? m->updates : 0;
    double seconds0 = m ? m->seconds : 0.0, worst = 0.0;
    vec3 prev = rain2_top(&s, col);
    for (int f = 2; f <= 49; f++) {
        Armature* am = object_armature(&s, &s.objects[arm]);
        float ang = 0.5f * sinf((float)f * 0.3f); // the upper body sways
        float q[4] = { cosf(ang * 0.5f), sinf(ang * 0.5f), 0, 0 };
        memcpy(am->bones[upper].quat, q, sizeof q);
        double t0 = tl_time_seconds();
        rain2_eval(&s, f);
        m = rain_map_get_live(&s); // as the viewport
        double ms = (tl_time_seconds() - t0) * 1000.0;
        if (ms > worst) worst = ms;
        builds += rain_map_building(&s) || (m && m->seconds != seconds0);
        vec3 top = rain2_top(&s, col);
        float h = rain_map_height(m, v3(top.x, top.y, top.z - 0.3f));
        float tol = m ? 2.5f * m->cell + 0.05f : 1.0f;
        float h_behind = rain_map_height(m, v3(top.x - 0.6f, top.y, 0.5f)); // where it was a few frames ago: the ground
        if (fabsf(h - top.z) > tol || h_behind > 0.2f) bad++;
        prev = top;
    }
    m = rain_map_peek(&s);
    CHECK(rain_map_object_moving(&s, col), "o personagem é um objeto que se move (armature)");
    CHECK(bad == 0, "48 quadros andando: o topo dele no mapa no mesmo quadro, nada onde ele estava (%d quadros errados)", bad);
    CHECK(builds == 0 && m && m->updates == updates0, "nenhum mapa refeito nem atualização no lugar por ele (%d, %d)", builds,
          m ? m->updates - updates0 : -1);
    printf("  pior quadro (cena + chuva + molhado): %.1f ms\n", worst);
    CHECK(worst < 250.0, "rápido o bastante para reproduzir (pior %.1f ms)", worst);
    scene_clear(&s);
}

// 4. Out from under a shelter into the rain and back: wet where the rain reached it, still wet back under the roof,
// drying slowly; a denser rain wets faster; the same frames however they are reached (playing, a jump, back).
static void rain2_shelter_scene(Scene* s, float intensity, int* col_out, int* arm_out) {
    empty_scene(s);
    rain_settings_default(&s->rain);
    s->rain.enabled = true;
    s->rain.intensity = intensity;
    s->rain.wind_speed = 0.0f;
    s->rain.resolution = 512;
    s->rain.area = 20.0f;
    s->frame_start = 1, s->frame_end = 240;
    rain2_ground(s);
    rain_grid(s, -7, -3, 0, 3, 3.0f, 2, 2, NULL); // the shelter's roof over x < 0
    int arm;
    int col = rain_char(s, v3(-3, 0, 0), 8, &arm, NULL);
    s->objects[col].rain.dry_time = 6.0f;
    rain2_key_x(s, arm, 1, -3.0f);
    rain2_key_x(s, arm, 24, -3.0f);
    rain2_key_x(s, arm, 48, 3.0f);
    rain2_key_x(s, arm, 96, 3.0f);
    rain2_key_x(s, arm, 120, -3.0f);
    rain2_key_x(s, arm, 240, -3.0f);
    *col_out = col;
    if (arm_out) *arm_out = arm;
}

static void test_rain_persist(void) {
    printf("rain: molhado persistente (sair do abrigo, voltar, secar aos poucos; determinístico)\n");
    static Scene s;
    int col;
    rain2_shelter_scene(&s, 20.0f, &col, NULL);
    float w24 = 0, w96 = 0, w121 = 0, w240 = 0, w60 = -1;
    int nv = 0, falling = 0;
    static uint8_t keep60[4096], keep200[4096];
    for (int f = 1; f <= 240; f++) {
        rain2_eval(&s, f);
        const float* w = rain_obj_wetness(&s, col, &nv);
        if (!w) continue;
        float top = rain2_avg(w, nv - 4, nv); // the top ring: facing up
        if (f == 24) w24 = top;
        if (f == 96) {
            w96 = top;
            printf("  anéis (de baixo para cima) no quadro 96:");
            for (int k = 0; k + 4 <= nv; k += 4) printf(" %.2f", rain2_avg(w, k, k + 4));
            printf("\n");
        }
        if (f == 121) w121 = top;
        if (f == 240) w240 = top;
        if (f == 60) w60 = top;
        if ((f == 60 || f == 200) && nv <= 4096)
            for (int v = 0; v < nv; v++) (f == 60 ? keep60 : keep200)[v] = (uint8_t)(w[v] * 255.0f + 0.5f);
        RainObjInfo info[4];
        if (f > 100 && rain_obj_info(&s, info, 4) > 0) falling = info[0].falling > falling ? info[0].falling : falling;
    }
    printf("  topo: sob o abrigo %.2f, na chuva %.2f, de volta %.2f, 5 s depois %.2f; caindo dele %d\n", w24, w96, w121, w240, falling);
    CHECK(nv > 0, "o personagem tem o próprio molhado");
    CHECK(w24 < 0.05f, "sob o abrigo: seco (%.2f)", w24);
    CHECK(w96 > 0.6f, "na chuva: molhado (%.2f)", w96);
    CHECK(w121 > 0.85f * w96, "de volta ao abrigo: continua molhado (%.2f)", w121);
    CHECK(w240 < w121 - 0.1f && w240 > 0.05f, "seca aos poucos (%.2f depois de 5 s)", w240);
    CHECK(falling > 0, "molhado, ele pinga fora da chuva (%d gotas caindo)", falling);
    // the same frames again: back on the timeline (kept), and from scratch with a jump (catch up simulates the middle)
    rain2_eval(&s, 60);
    const float* w = rain_obj_wetness(&s, col, &nv);
    bool same = w != NULL && nv <= 4096;
    for (int v = 0; same && v < nv; v++) same = (uint8_t)(w[v] * 255.0f + 0.5f) == keep60[v];
    CHECK(same, "voltar ao quadro 60: o mesmo molhado");
    static Scene s2;
    int col2;
    rain2_shelter_scene(&s2, 20.0f, &col2, NULL);
    rain2_eval(&s2, 1);
    int stepped = sim_catch_up(&s2, 200);
    rain2_eval(&s2, 200);
    w = rain_obj_wetness(&s2, col2, &nv);
    same = w != NULL && nv <= 4096;
    for (int v = 0; same && v < nv; v++) same = (uint8_t)(w[v] * 255.0f + 0.5f) == keep200[v];
    CHECK(same && stepped > 0, "pular do 1 para o 200 (%d quadros simulados no meio): o mesmo molhado que tocando", stepped);
    scene_clear(&s2);
    // a denser rain wets faster
    float fast[2];
    for (int k = 0; k < 2; k++) {
        rain2_shelter_scene(&s2, k ? 60.0f : 5.0f, &col2, NULL);
        for (int f = 1; f <= 60; f++) rain2_eval(&s2, f);
        w = rain_obj_wetness(&s2, col2, &nv);
        fast[k] = w ? rain2_avg(w, nv - 4, nv) : 0.0f;
        scene_clear(&s2);
    }
    CHECK(fast[1] > fast[0] + 0.05f, "chuva mais densa molha mais rápido (5 mm/h %.2f, 60 mm/h %.2f)", fast[0], fast[1]);
    (void)w60;
    scene_clear(&s);
}

// 2. The drops on a moving object: running down with gravity, left behind when it speeds up, thrown forward when it
// stops (the surface's acceleration taken the other way).
static void test_rain_inertia(void) {
    printf("rain: gotas com inércia num objeto que acelera e freia\n");
    static Scene s;
    empty_scene(&s);
    rain_settings_default(&s.rain);
    s.rain.enabled = true;
    s.rain.intensity = 60.0f;
    s.rain.wind_speed = 0.0f;
    s.rain.resolution = 256;
    s.rain.area = 40.0f;
    s.frame_start = 1, s.frame_end = 200;
    rain2_ground(&s);
    int col = rain_char(&s, v3(-15, 0, 0), 12, NULL, NULL);
    int arm = s.objects[col].parent;
    // standing in the rain: drops gather and some run down
    int f = 1;
    double vz = 0.0;
    int nrun = 0;
    static RainObjDrop d[256];
    for (; f <= 72; f++) {
        rain2_eval(&s, f);
        if (f > 48) {
            int n = rain_obj_drops(&s, col, d, 256);
            for (int k = 0; k < n; k++)
                if (d[k].running) vz += d[k].vel[2], nrun++;
        }
    }
    CHECK(nrun > 0 && vz / (nrun ? nrun : 1) < -0.005, "parado: as gotas que escorrem descem (%d, vz %.3f m/s)", nrun, nrun ? vz / nrun : 0.0);
    // speeding up along +X at 9 m/s^2 for 0.5 s, then braking as hard
    float x = -15.0f, v = 0.0f, fps = 24.0f;
    double ax_acc = 0.0, ax_brake = 0.0;
    int n_acc = 0, n_brake = 0;
    for (int k = 0; k < 24; k++, f++) {
        float a = k < 12 ? 9.0f : -9.0f;
        v += a / fps;
        x += v / fps;
        s.objects[arm].loc.x = x;
        s.frame_current = f;
        scene_update_world(&s);
        scene_evaluate(&s, -1);
        int n = rain_obj_drops(&s, col, d, 256);
        for (int q = 0; q < n; q++) {
            if (!d[q].running) continue;
            if (k >= 3 && k < 12) ax_acc += d[q].vel[0], n_acc++;
            if (k >= 15) ax_brake += d[q].vel[0], n_brake++;
        }
    }
    ax_acc /= n_acc ? n_acc : 1;
    ax_brake /= n_brake ? n_brake : 1;
    printf("  acelerando: vx das gotas %.3f m/s (%d), freando: %.3f m/s (%d)\n", ax_acc, n_acc, ax_brake, n_brake);
    CHECK(n_acc > 0 && ax_acc < -0.01, "acelerando para +X as gotas ficam para trás (escorrem para -X)");
    CHECK(n_brake > 0 && ax_brake > 0.01, "freando elas são jogadas para a frente (+X)");
    scene_clear(&s);
}

// The moving object's wetness in the render: still wet back under the shelter while the ground there is dry, CPU x GPU
// (the "tl_rain" attribute and the objects' section of the block), and the Wet node.
static void test_rain_obj_render(void) {
    printf("rain: o molhado próprio no render (CPU x GPU) e o node Molhado\n");
    static Scene s;
    int col;
    rain2_shelter_scene(&s, 20.0f, &col, NULL);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    // the column and the ground show the rain's wetness (Rain Info as emission); the roof invisible
    rain_emit_mat(&s, col, NODE_RAIN_INFO, 0, "Molhado do personagem");
    rain_emit_mat(&s, 0, NODE_RAIN_INFO, 0, "Molhado do chão");
    rain_clear_mat(&s, 1);
    for (int f = 1; f <= 121; f++) rain2_eval(&s, f);
    RenderCamera cam = cam_look(v3(-3, -4, 1.0f), v3(0, 1, 0), 1.2f, 64, 48);
    float* a = cpu_image(&s, &cam, 4);
    float* b = gpu_image(&s, &cam, 4, NULL);
    RenderCamera nc = cam_look(v3(-3, -4, 0.9f), v3(0, 1, 0), 0.04f, 16, 16); // narrow: only the column's middle
    float* cn = cpu_image(&s, &nc, 4);
    if (a && cn) {
        float c[3], g[3];
        region_mean(cn, 16, 4, 4, 12, 12, c);
        region_mean(a, 64, 2, 44, 10, 48, g); // the ground under the roof, near the camera
        printf("  CPU: personagem %.3f, chão sob o abrigo %.3f\n", c[0], g[0]);
        CHECK(c[0] > 0.4f && g[0] < 0.05f, "o personagem molhado sob o abrigo, o chão ali seco");
    }
    free(cn);
    if (a && b) {
        double ma = rt_mean(a, 64 * 48), mb = rt_mean(b, 64 * 48), be = rt_block_error(a, b, 64, 48, 8, 0.02);
        printf("  CPU %.4f, GPU %.4f, blocos %.2f%%\n", ma, mb, be * 100.0);
        CHECK(fabs(ma - mb) < 0.03 * ma + 1e-3 && be < 0.06, "molhado próprio: CPU x GPU");
    }
    free(a), free(b);
    scene_clear(&s);
}

// 5. The Wet node at the end of a chain: the Shader that comes in made wet, nothing else of the material; Factor alone
// without the rain; its Mask; CPU x GPU.
static void test_rain_wet_node(void) {
    printf("rain: node Molhado (CPU x GPU, sem mexer nos outros nodes)\n");
    static Scene s;
    float red[2][2], grn[2][2], mask[2] = { -1, -1 };
    for (int k = 0; k < 2; k++) {
        empty_scene(&s);
        s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
        rain_grid(&s, -2, -2, 2, 2, 0.0f, 1, 1, NULL);
        int m = mat_new(&s, "Molhado");
        NodeTree* t = s.materials[m].tree;
        int df = nadd(t, NODE_BSDF_DIFFUSE), wet = nadd(t, NODE_WET_SHADER), em = nadd(t, NODE_EMISSION), mix = nadd(t, NODE_MIX_SHADER);
        int o = nadd(t, NODE_OUTPUT_MATERIAL);
        nset(t, df, 0, 0.8f, 0.05f, 0.05f);
        nset(t, em, 0, 0.0f, 0.3f, 0.0f);
        nset(t, wet, 1, k ? 1.0f : 0.0f, 0, 0); // Factor
        nset(t, wet, 5, 0.0f, 0, 0);            // no drops on the flat ground anyway
        nset(t, mix, 0, 0.5f, 0, 0);
        nlink(t, df, 0, wet, 0);
        nlink(t, wet, 0, mix, 1);
        nlink(t, em, 0, mix, 2);
        nlink(t, mix, 0, o, 0);
        object_set_material(&s.objects[0], m);
        scene_evaluate(&s, -1);
        RenderCamera cam = cam_down(v3(0, 0, 5), 1.5f, 32, 32);
        for (int dev = 0; dev < 2; dev++) {
            float* img = dev ? gpu_image(&s, &cam, 16, NULL) : cpu_image(&s, &cam, 16);
            if (!img) {
                red[k][dev] = grn[k][dev] = -1;
                continue;
            }
            float c[3];
            region_mean(img, 32, 4, 4, 28, 28, c);
            red[k][dev] = c[0], grn[k][dev] = c[1];
            free(img);
        }
        if (k == 1) { // the Mask as the emission
            nodetree_init(t);
            int w2 = nadd(t, NODE_WET_SHADER), d2 = nadd(t, NODE_BSDF_DIFFUSE), e2 = nadd(t, NODE_EMISSION), o2 = nadd(t, NODE_OUTPUT_MATERIAL);
            nset(t, w2, 1, 0.7f, 0, 0);
            nlink(t, d2, 0, w2, 0);
            nlink(t, w2, 1, e2, 1);
            nset(t, e2, 0, 1, 1, 1);
            nlink(t, e2, 0, o2, 0);
            s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
            float* img = cpu_image(&s, &cam, 4);
            if (img) {
                float c[3];
                region_mean(img, 32, 4, 4, 28, 28, c);
                mask[0] = c[0];
                free(img);
            }
        }
        scene_clear(&s);
    }
    printf("  seco: vermelho %.3f / verde %.3f; molhado: vermelho %.3f / verde %.3f (CPU); GPU molhado %.3f / %.3f; máscara %.3f\n",
           red[0][0], grn[0][0], red[1][0], grn[1][0], red[1][1], grn[1][1], mask[0]);
    CHECK(red[1][0] < 0.85f * red[0][0], "o difuso molhado escurece");
    CHECK(fabsf(grn[1][0] - grn[0][0]) < 0.03f * grn[0][0] + 0.01f, "a Emissão do outro ramo da mistura não muda");
    CHECK(fabsf(mask[0] - 0.7f) < 0.05f, "a Máscara é o Fator sem a chuva (%.3f)", mask[0]);
    if (red[1][1] >= 0.0f)
        CHECK(fabsf(red[1][1] - red[1][0]) < 0.04f * red[1][0] + 0.01f && fabsf(grn[1][1] - grn[1][0]) < 0.04f * grn[1][0] + 0.01f,
              "node Molhado: CPU x GPU");
}

// 1. The splashes take the surface and the drop's angle: round and centered on flat ground hit straight, stretched along
// and thrown forward on a slope hit slanted.
static void rain2_splash_moments(vec3 N, vec3 dir, double* asym, double* stretch) {
    vec3 fw = v3_sub(dir, v3_scale(N, v3_dot(dir, N)));
    float fl = v3_len(fw);
    fw = fl > 1e-3f ? v3_scale(fw, 1.0f / fl) : v3_norm(v3_cross(N, v3(0, 1, 0)));
    vec3 side = v3_cross(N, fw);
    vec3 a = v3_norm(v3_cross(N, fabsf(N.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0))), b = v3_cross(N, a);
    double gf = 0.0, gg = 0.0, ff = 0.0, ss = 0.0;
    for (int t = 0; t < 12; t++)
        for (int j = 0; j < 120; j++)
            for (int i = 0; i < 120; i++) {
                vec3 P = v3_add(v3_scale(a, (i - 60) * 0.004f), v3_scale(b, (j - 60) * 0.004f));
                RainImpact r = rain_impacts_on(P, N, dir, 0.03f + 0.05f * t, 3.0f, 1.0f, 0.0f, false);
                double gw = v3_dot(r.g, fw), gs = v3_dot(r.g, side);
                gf += gw, gg += v3_len(r.g);
                ff += gw * gw, ss += gs * gs;
            }
    *asym = gg > 0.0 ? fabs(gf) / gg : 0.0;
    *stretch = ff > 0.0 ? ss / ff : 1.0; // a crown stretched along fw: gentler slopes that way
}

static void test_rain_splash_shape(void) {
    printf("rain: respingos pela superfície e pelo ângulo da gota\n");
    double a0, s0, a1, s1;
    rain2_splash_moments(v3(0, 0, 1), v3(0, 0, -1), &a0, &s0);
    vec3 slope = v3_norm(v3(0.6f, 0.0f, 0.8f)), wind = v3_norm(v3(0.5f, 0.0f, -1.0f));
    rain2_splash_moments(slope, wind, &a1, &s1);
    printf("  chão plano, chuva reta: assimetria %.3f, alongamento %.2f; rampa, chuva inclinada: %.3f, %.2f\n", a0, s0, a1, s1);
    CHECK(a0 < 0.05 && fabs(s0 - 1.0) < 0.15, "no chão com a chuva reta: coroas redondas e centradas");
    CHECK(a1 > 3.0 * a0 + 0.02 && s1 > 1.2, "na rampa com a chuva inclinada: esticadas e jogadas para a frente");
    RainImpact none = rain_impacts_on(v3(0, 0, 0), v3(0, 0, -1), v3(0, 0, -1), 0.1f, 3.0f, 1.0f, 0.0f, true);
    CHECK(v3_len(none.g) == 0.0f && none.dot == 0.0f, "nada embaixo de um teto (a chuva não chega nesse lado)");
}

// 7. Snow: slow fluttering flakes, the cover gathering on what faces up with time (the Snow node's Mask), none on a
// wall; snow on every material CPU x GPU.
static void test_rain_snow(void) {
    printf("rain: neve (flocos oscilando, acúmulo nas superfícies, node Neve, CPU x GPU)\n");
    static Scene s;
    empty_scene(&s);
    rain_preset_settings(RAIN_PRESET_SNOW, &s.rain);
    s.rain.start_frame = 1;
    s.rain.cover_time = 20.0f;
    s.rain.wind_speed = 0.0f;
    s.rain.resolution = 256;
    s.rain.area = 10.0f;
    CHECK(rain_particle_speed(&s.rain) > 0.5f && rain_particle_speed(&s.rain) < 1.6f, "flocos caem a ~1 m/s (%.2f)", rain_particle_speed(&s.rain));
    // the flakes: fluttering (away from the straight fall) and smooth in time
    double off = 0.0, jump = 0.0;
    RainSettings keep = s.rain;
    for (int i = 0; i < 500; i++) {
        s.rain.sway = 0.0f;
        vec3 p0 = rain_particle_at(&s, i, 3.0f, v3(0, 0, 2), NULL);
        s.rain.sway = 1.0f;
        vec3 p1 = rain_particle_at(&s, i, 3.0f, v3(0, 0, 2), NULL), p2 = rain_particle_at(&s, i, 3.0f + 1.0f / 240.0f, v3(0, 0, 2), NULL);
        off += sqrt((p1.x - p0.x) * (p1.x - p0.x) + (p1.y - p0.y) * (p1.y - p0.y));
        double d = v3_len(v3_sub(p2, p1));
        if (d < 1.0) jump += d; // the wrap at the box's top is not a move
    }
    s.rain = keep;
    printf("  oscilação média %.3f m, passo de 1/240 s %.4f m\n", off / 500, jump / 500);
    CHECK(off / 500 > 0.05 && jump / 500 < 0.02, "os flocos oscilam, contínuos no tempo");
    // the cover: ground in the open and under a roof, a wall
    rain_grid(&s, -4, -4, 4, 4, 0.0f, 2, 2, NULL);
    rain_grid(&s, -4, -4, 0, 4, 2.5f, 1, 1, NULL); // roof over x < 0
    int wall = rain_wall(&s, 1.0f, 3.0f, 0.0f, 2.0f, 2.0f, 1, 1);
    int m = mat_new(&s, "Neve");
    NodeTree* t = s.materials[m].tree;
    int sn = nadd(t, NODE_SNOW_SHADER), df = nadd(t, NODE_BSDF_DIFFUSE), em = nadd(t, NODE_EMISSION), o = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, df, 0, sn, 0);
    nlink(t, sn, 1, em, 1);
    nset(t, em, 0, 1, 1, 1);
    nlink(t, em, 0, o, 0);
    object_set_material(&s.objects[0], m);
    object_set_material(&s.objects[wall], m);
    rain_clear_mat(&s, 1);
    s.rain.enabled = true;
    s.rain.snow_all = false;
    float cover[2][2];
    RenderCamera cam = cam_down(v3(0, 0, 10), 4.0f, 32, 32);
    for (int k = 0; k < 2; k++) {
        s.frame_current = k ? 1 + 24 * 30 : 1; // the start, 30 s later
        scene_evaluate(&s, -1);
        rain_map_get(&s);
        float* img = cpu_image(&s, &cam, 4);
        if (!img) continue;
        float c[3];
        region_mean(img, 32, 20, 4, 30, 12, c); // open ground, x > 0 (away from the wall)
        cover[k][0] = c[0];
        region_mean(img, 32, 2, 4, 12, 28, c); // under the roof
        cover[k][1] = c[0];
        free(img);
    }
    printf("  aberto: %.2f -> %.2f, sob o telhado: %.2f -> %.2f\n", cover[0][0], cover[1][0], cover[0][1], cover[1][1]);
    CHECK(cover[0][0] < 0.05f && cover[1][0] > 0.7f, "a neve junta com o tempo no chão aberto");
    CHECK(cover[1][1] < 0.05f, "nada sob o telhado");
    // the wall seen from the front: no snow on it
    RenderCamera wc = cam_look(v3(2.0f, -2.0f, 1.0f), v3(0, 1, 0), 0.5f, 16, 16);
    float* wi = cpu_image(&s, &wc, 4);
    if (wi) {
        float c[3];
        region_mean(wi, 16, 4, 4, 12, 12, c);
        CHECK(c[0] < 0.05f, "nenhuma neve na parede (%.3f)", c[0]);
        free(wi);
    }
    // snow on every material: CPU x GPU
    nodetree_default_material(t);
    s.rain.snow_all = true;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    float* a = cpu_image(&s, &cam, 16);
    float* b = gpu_image(&s, &cam, 16, NULL);
    if (a && b) {
        double ma = rt_mean(a, 32 * 32), mb = rt_mean(b, 32 * 32), be = rt_block_error(a, b, 32, 32, 8, 0.02);
        printf("  nevar em todos os materiais: CPU %.4f, GPU %.4f, blocos %.2f%%\n", ma, mb, be * 100.0);
        CHECK(fabs(ma - mb) < 0.03 * ma && be < 0.06, "neve em todos os materiais: CPU x GPU");
    }
    free(a), free(b);
    scene_clear(&s);
}

// 6. The force fields carry the drops: a wind field blowing to +X moves them that way (the drift integrated along the fall).
static void test_rain_fields(void) {
    printf("rain: campos de força na chuva\n");
    static Scene s;
    empty_scene(&s);
    rain_settings_default(&s.rain);
    s.rain.enabled = true;
    s.rain.wind_speed = 0.0f;
    Object* f = scene_new_object(&s, OBJ_EMPTY, "Vento", v3(0, 0, 0));
    phys_field_defaults(&f->field, FIELD_WIND);
    f->field.strength = 6.0f;
    f->rot = v3(0.0f, 1.5707963f, 0.0f); // its +Z to +X
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    // each drop's move, wrapped into the box around the eye (the box wraps: the mean position doesn't move)
    static vec3 p0[400];
    double dx = 0.0, dy = 0.0, hw = fmaxf(s.rain.radius, 2.0f);
    for (int pass = 0; pass < 2; pass++) {
        s.rain.use_fields = pass == 1;
        rain_fields_begin(&s);
        for (int i = 0; i < 400; i++) {
            vec3 p = rain_particle_at(&s, i, 2.0f, v3(0, 0, 2), NULL);
            if (!pass) {
                p0[i] = p;
                continue;
            }
            double ex = p.x - p0[i].x, ey = p.y - p0[i].y;
            ex -= 2.0 * hw * floor((ex + hw) / (2.0 * hw)), ey -= 2.0 * hw * floor((ey + hw) / (2.0 * hw));
            dx += ex, dy += ey;
        }
    }
    dx /= 400, dy /= 400;
    printf("  deslocamento médio pelo vento: x %.2f m, y %.2f m\n", dx, dy);
    CHECK(dx > 0.3 && fabs(dy) < 0.5 * dx, "o vento do campo leva as gotas para +X");
    int nf = 0;
    uint64_t key = 0;
    CHECK(rain_fields_buffer(&s, &nf, &key) != NULL && nf > 0 && key != 0, "os campos para a GPU (%d floats)", nf);
    scene_clear(&s);
}

static void test_rain_file3(void) {
    printf("rain: .tlend v87 (neve, campos, respingos, objetos)\n");
    static Scene s, r;
    empty_scene(&s);
    rain_preset_apply(&s, RAIN_PRESET_BLIZZARD);
    s.rain.use_fields = true;
    s.rain.field_weight = 2.5f;
    s.rain.cover_angle = 0.7f;
    s.rain.splash_scale = 1.7f;
    s.rain.drop_physics = 0.4f;
    s.rain.own_wet = false;
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    s.objects[o].rain.mode = OBJ_RAIN_DRY;
    s.objects[o].rain.dry_time = 12.0f;
    s.objects[o].rain.porosity = 0.8f;
    char path[64] = "tlender_test_rain3.tlend", err[256] = "";
    static View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&r, &v, path, err, sizeof err);
    CHECK(ok, "gravar e abrir: %s", err);
    if (ok) {
        CHECK(r.rain.kind == RAIN_KIND_SNOW && r.rain.use_fields && fabsf(r.rain.field_weight - 2.5f) < 1e-5f &&
                  fabsf(r.rain.cover_angle - 0.7f) < 1e-5f && fabsf(r.rain.splash_scale - 1.7f) < 1e-5f &&
                  fabsf(r.rain.drop_physics - 0.4f) < 1e-5f && !r.rain.own_wet,
              "os ajustes da neve e dos campos voltam iguais");
        int ro = rain_find(&r, s.objects[o].name);
        CHECK(ro >= 0 && r.objects[ro].rain.mode == OBJ_RAIN_DRY && fabsf(r.objects[ro].rain.dry_time - 12.0f) < 1e-5f &&
                  fabsf(r.objects[ro].rain.porosity - 0.8f) < 1e-5f,
              "a chuva no objeto volta igual");
        scene_clear(&r);
    }
    remove(path);
    scene_clear(&s);
}

static void test_rain2_all(void) {
    test_rain_splash_shape();
    test_rain_fields();
    test_rain_file3();
    test_rain_char_sync();
    test_rain_persist();
    test_rain_inertia();
    test_rain_obj_render();
    test_rain_wet_node();
    test_rain_snow();
}

// `tlender_tests rain-char <out.tlend> [file.blend] [frames]`: the scene of the 0.08/0.09 crash reports (tlender-reports
// issue 6: a rigged character imported from a .blend, keys on a bone, "Ligar a chuva" and Play): the .blend's
// armatures (or the column of the tests) keyed at frames 1, 40 and 71 on their bones, the rain turned on as the panel's
// header does, played in the Real-Time engine with frames in flight (as the app) and the viewport's map; then saved
// (to open in the app and play in the views). Prints each step; a lost device stops it with an error.
static int rain_char_file(int argc, char** argv) {
    static Scene s;
    static View3D v;
    char err[256] = "";
    empty_scene(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.05f;
    s.frame_start = 1, s.frame_end = 90;
    rain_grid(&s, -10, -10, 10, 10, 0.0f, 4, 4, NULL);
    int arms = 0;
    if (argc > 3 && argv[3][0]) {
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        BlendImport imp;
        memset(&imp, 0, sizeof imp);
        if (!blend_import_file(&s, argv[3], &opt, &imp, err, sizeof err)) {
            printf("erro ao importar: %s\n", err);
            return 1;
        }
        blend_import_free(&imp);
    } else {
        rain_char(&s, v3(0, 0, 0), 12, NULL, NULL);
    }
    scene_update_world(&s);
    // keys on every armature's bones: rotations back and forth (the user's keys at 1, 40 and 71)
    for (int i = 0; i < s.object_count; i++) {
        if (s.objects[i].type != OBJ_ARMATURE) continue;
        Armature* a = object_armature(&s, &s.objects[i]);
        if (!a) continue;
        arms++;
        for (int b = 0; b < a->bone_count && b < 24; b++) {
            const float frames[3] = { 1.0f, 40.0f, 71.0f };
            for (int k = 0; k < 3; k++) {
                float ang = k == 1 ? 0.6f : (k == 2 ? -0.3f : 0.0f);
                float q[4] = { cosf(ang * 0.5f), sinf(ang * 0.5f), 0, 0 };
                memcpy(a->bones[b].quat, q, sizeof q);
                anim_key_bone(&s, i, b, frames[k], KEY_ROT, 0, 0);
            }
        }
    }
    // "Ligar a chuva" (ui_sky.c's panel header)
    rain_settings_default(&s.rain);
    s.rain.start_frame = (float)s.frame_start;
    s.rain.enabled = !(argc > 5 && strcmp(argv[5], "semchuva") == 0);
    if (argc > 5 && strcmp(argv[5], "semproprio") == 0) s.rain.own_wet = false;
    rain_map_invalidate(&s);
    rain2_eval(&s, 1);
    printf("cena: %d objetos, %d armatures; chuva ligada\n", s.object_count, arms);
    int frames = argc > 4 ? atoi(argv[4]) : 90;
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (g_gpu_ok) {
        rt_test_device();
        rt_wait_modules();
        view3d_init(&v);
        v.eye = v3(0, -6, 1.6f);
        RenderCamera cam = cam_look(v3(0, -6, 1.6f), v3(0, 1, -0.1f), 0.6f, 640, 360);
        RtFrameParams fp;
        memset(&fp, 0, sizeof fp);
        fp.cam = cam;
        fp.set = s.render.rt;
        fp.view = render_color_view(&s.render);
        fp.scene = &s;
        RtView* rv = rt_view_create(&g_gpu, err, sizeof err);
        if (!rv || !rt_view_set_scene(rv, &s, &cam, err, sizeof err)) {
            printf("erro: %s\n", err);
            return 1;
        }
        int conv = 0;
        double worst = 0.0;
        for (int f = 1; f <= frames; f++) {
            double t0 = tl_time_seconds();
            rain2_eval(&s, f);
            rain_map_get_live(&s);
            RtSyncInfo si;
            if (!rt_view_sync(rv, &s, &cam, &si, err, sizeof err)) {
                printf("quadro %d: erro na sincronia: %s\n", f, err);
                break;
            }
            conv += si.rebuilt;
            if (si.rebuilt && getenv("TLENDER_RAIN_TRACE")) printf("  quadro %d: convertida (%.0f ms)\n", f, si.ms);
            if (!rt_view_frame(rv, &fp)) {
                printf("quadro %d: o quadro falhou\n", f);
                break;
            }
            double ms = (tl_time_seconds() - t0) * 1000.0;
            if (ms > worst) worst = ms;
        }
        rt_view_wait(rv);
        RainObjInfo info[8];
        int n = rain_obj_info(&s, info, 8);
        printf("Tempo real: %d quadros tocados com a chuva, %d conversões, pior %.1f ms; %d objetos com molhado próprio", frames, conv,
               worst, n);
        for (int k = 0; k < n; k++) printf(" (%d vértices, molhado %.0f%%, %d gotas)", info[k].verts, info[k].wet_avg * 100.0f, info[k].drops);
        printf("\n");
        rt_view_free(rv);
        rt_device_release(&g_gpu);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    rain2_eval(&s, 1);
    s.render.engine = RENDER_ENGINE_REALTIME;
    view3d_init(&v);
    v.target = v3(0, 0, 1.0f);
    v.dist = 7.0f;
    if (!scene_save_file(&s, &v, argv[2], err, sizeof err)) {
        printf("erro ao gravar: %s\n", err);
        return 1;
    }
    printf("gravado: %s\n", argv[2]);
    char rt_path[512];
    snprintf(rt_path, sizeof rt_path, "%.*s_rt.tlend", (int)(strlen(argv[2]) > 6 ? strlen(argv[2]) - 6 : strlen(argv[2])), argv[2]);
    v.shading = VP_RENDERED; // the same in Rendered (the Real-Time engine)
    if (scene_save_file(&s, &v, rt_path, err, sizeof err)) printf("gravado: %s\n", rt_path);
    scene_clear(&s);
    return 0;
}

static int test_rain2_main(void) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_rain2_all();
    if (g_gpu_ok) {
        rt_device_release(&g_gpu);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
