// Rigid bodies (rb_engine.h, rigidbody.h): the solver on its own (shapes, collision, stacking, joints, determinism)
// and the scene side (cache, bake, files, operators), plus the comparisons with Blender's Bullet (tests/data/rigid).
#include "../src/rb_engine.h"
#include "../src/rigidbody_ops.h"

static RbBodyDesc rt_desc(int kind, RbShape* s, vec3 p, float mass) {
    RbBodyDesc d;
    memset(&d, 0, sizeof d);
    d.kind = kind;
    d.shape = s;
    d.xf = rbx_identity();
    d.xf.p = p;
    d.mass = mass;
    d.friction = 0.5f;
    d.restitution = 0.0f;
    d.lin_damping = 0.0f;
    d.ang_damping = 0.0f;
    d.collision_mask = 1;
    d.sleep_lin = 0.05f;
    d.sleep_ang = 0.05f;
    d.sleep_time = 0.5f;
    return d;
}

static void rt_run(RbWorld* w, const RbSettings* s, int frames, float fps) {
    for (int f = 0; f < frames; f++) rb_world_step(w, s, 1.0f / fps);
}

static void test_rigid_engine_shapes(void) {
    vec3 pts[8];
    for (int i = 0; i < 8; i++) pts[i] = v3(i & 1 ? 0.5f : -0.5f, i & 2 ? 1.0f : -1.0f, i & 4 ? 0.25f : -0.25f);
    RbShape* h = rb_shape_hull(pts, 8, 0.0f);
    CHECK(h && h->hull.vert_count == 8 && h->hull.face_count == 6 && h->hull.edge_count == 12,
          "casco de 8 cantos: 8 vértices, 6 faces (quads juntados), 12 arestas (%d %d %d)", h ? h->hull.vert_count : -1,
          h ? h->hull.face_count : -1, h ? h->hull.edge_count : -1);
    CHECK(h && fabsf(h->volume - 1.0f) < 1e-4f, "volume do casco = 1 (%.5f)", h ? h->volume : -1.0f);
    bool out = true;
    for (int f = 0; h && f < h->hull.face_count; f++) out &= h->hull.faces[f].d > 0.0f;
    CHECK(out, "normais das faces para fora");
    int bad = 0;
    for (int e = 0; h && e < h->hull.edge_count; e++) bad += h->hull.edge_faces[2 * e] < 0 || h->hull.edge_faces[2 * e + 1] < 0;
    CHECK(bad == 0, "cada aresta com as duas faces");
    rb_shape_free(h);
    // A sphere's points: hull with many vertices reduced
    vec3* sp = malloc(sizeof(vec3) * 2000);
    for (int i = 0; i < 2000; i++) {
        float z = 1.0f - 2.0f * ((float)i + 0.5f) / 2000.0f, r = sqrtf(1.0f - z * z), a = (float)i * 2.39996f;
        sp[i] = v3(r * cosf(a), r * sinf(a), z);
    }
    h = rb_shape_hull(sp, 2000, 0.0f);
    CHECK(h && h->hull.vert_count <= 128 && fabsf(h->volume - 4.18879f) < 0.25f, "casco de esfera reduzido (%d vértices, volume %.3f)",
          h ? h->hull.vert_count : -1, h ? h->volume : -1.0f);
    free(sp);
    rb_shape_free(h);
    RbShape* c = rb_shape_cylinder(0.5f, 1.0f, 24);
    CHECK(c && c->hull.face_count == 26 && c->hull.vert_count == 48, "cilindro: 24 lados + 2 tampas");
    rb_shape_free(c);
}

// Box vs box (closed form + face clipping) against the same boxes as generic hulls (SAT + Sutherland-Hodgman), in
// random poses around touching: the same deepest separation and normal, and every box point near a hull point.
static void test_rigid_box_box_vs_hulls(void) {
    vec3 ha = v3(0.25f, 0.4f, 0.3f), hb = v3(0.5f, 0.2f, 0.35f);
    RbShape* ba = rb_shape_box(ha);
    RbShape* bb = rb_shape_box(hb);
    vec3 pa[8], pb[8];
    for (int i = 0; i < 8; i++) {
        pa[i] = v3(i & 1 ? ha.x : -ha.x, i & 2 ? ha.y : -ha.y, i & 4 ? ha.z : -ha.z);
        pb[i] = v3(i & 1 ? hb.x : -hb.x, i & 2 ? hb.y : -hb.y, i & 4 ? hb.z : -hb.z);
    }
    RbShape* ga = rb_shape_hull(pa, 8, 0.0f);
    RbShape* gb = rb_shape_hull(pb, 8, 0.0f);
    uint32_t seed = 12345;
#define RNDF() ((seed = seed * 1664525u + 1013904223u), (float)(seed >> 8) / 16777216.0f)
    int cases = 0, bad_sep = 0, bad_n = 0, bad_pt = 0, bad_count = 0;
    float worst_sep = 0.0f;
    for (int it = 0; it < 4000; it++) {
        rbx xa = { .q = rbq_axis_angle(v3(RNDF() - 0.5f, RNDF() - 0.5f, RNDF() - 0.5f), RNDF() * 6.28f), .p = v3(0, 0, 0) };
        vec3 dir = v3_norm(v3(RNDF() - 0.5f, RNDF() - 0.5f, RNDF() - 0.5f));
        rbx xb = { .q = it % 3 == 0 ? xa.q : rbq_axis_angle(v3(RNDF() - 0.5f, RNDF() - 0.5f, RNDF() - 0.5f), RNDF() * 6.28f),
                   .p = v3_scale(dir, 0.35f + 0.6f * RNDF()) };
        RbManifoldOut m1, m2;
        int n1 = rb_collide(ba, xa, bb, xb, 0.02f, &m1), n2 = rb_collide(ga, xa, gb, xb, 0.02f, &m2);
        if (!n1 && !n2) continue;
        cases++;
        if (!n1 || !n2) {
            bad_count++;
            continue;
        }
        float s1 = 1e9f, s2 = 1e9f;
        vec3 n1v = v3(0, 0, 0), n2v = v3(0, 0, 0);
        for (int i = 0; i < n1; i++)
            if (m1.p[i].sep < s1) s1 = m1.p[i].sep, n1v = m1.p[i].n;
        for (int i = 0; i < n2; i++)
            if (m2.p[i].sep < s2) s2 = m2.p[i].sep, n2v = m2.p[i].n;
        if (fabsf(s1 - s2) > 1e-3f) bad_sep++, worst_sep = fmaxf(worst_sep, fabsf(s1 - s2));
        if (v3_dot(n1v, n2v) < 0.999f) bad_n++;
        for (int i = 0; i < n1; i++) {
            float bd = 1e9f;
            for (int j = 0; j < n2; j++) bd = fminf(bd, v3_len(v3_sub(m1.p[i].pa, m2.p[j].pa)));
            // a reduced manifold keeps 4 of up to 8 clipped points: the box's may be other corners of the same polygon
            if (bd > 0.25f) bad_pt++;
        }
    }
    // Sphere vs box (closed form) against sphere vs the hull (GJK): one point, the same separation and normal
    RbShape* ball = rb_shape_sphere(0.2f);
    int scases = 0, sbad = 0;
    for (int it = 0; it < 3000; it++) {
        rbx xb = { .q = rbq_axis_angle(v3(RNDF() - 0.5f, RNDF() - 0.5f, RNDF() - 0.5f), RNDF() * 6.28f), .p = v3(0, 0, 0) };
        rbx xs = { .q = rbq_identity(), .p = v3((RNDF() - 0.5f) * 1.6f, (RNDF() - 0.5f) * 1.2f, (RNDF() - 0.5f) * 1.2f) };
        if (it % 5 == 0) xs.p = v3_scale(xs.p, 0.2f); // centres inside
        for (int order = 0; order < 2; order++) {
            RbManifoldOut m1, m2;
            int n1 = order ? rb_collide(bb, xb, ball, xs, 0.02f, &m1) : rb_collide(ball, xs, bb, xb, 0.02f, &m1);
            int n2 = order ? rb_collide(gb, xb, ball, xs, 0.02f, &m2) : rb_collide(ball, xs, gb, xb, 0.02f, &m2);
            if (!n1 && !n2) continue;
            scases++;
            if (n1 != 1 || n2 < 1 || fabsf(m1.p[0].sep - m2.p[0].sep) > 1e-3f || v3_dot(m1.p[0].n, m2.p[0].n) < 0.999f)
                sbad++;
        }
    }
    rb_shape_free(ball);
    printf("   esfera x caixa contra esfera x casco: %d casos, %d diferentes\n", scases, sbad);
    CHECK(scases > 500 && sbad <= scases / 100, "esfera x caixa igual ao GJK (%d de %d)", sbad, scases);
#undef RNDF
    printf("   caixa x caixa contra cascos: %d casos, %d sem contato de um lado, %d separação (pior %.5f), %d normal, %d pontos\n",
           cases, bad_count, bad_sep, worst_sep, bad_n, bad_pt);
    CHECK(cases > 500, "caixa x caixa: casos com contato (%d)", cases);
    CHECK(bad_count <= cases / 200 && bad_sep <= cases / 100 && bad_n <= cases / 100 && bad_pt <= cases / 100,
          "caixa x caixa igual aos cascos (contato %d, separação %d, normal %d, pontos %d de %d)", bad_count, bad_sep, bad_n,
          bad_pt, cases);
    rb_shape_free(ba);
    rb_shape_free(bb);
    rb_shape_free(ga);
    rb_shape_free(gb);
}

static void test_rigid_engine_collide(void) {
    test_rigid_box_box_vs_hulls();
    RbShape* box = rb_shape_box(v3(0.5f, 0.5f, 0.5f));
    RbShape* ground = rb_shape_box(v3(5.0f, 5.0f, 0.5f));
    RbShape* ball = rb_shape_sphere(0.5f);
    RbShape* cap = rb_shape_capsule(0.25f, 0.5f);
    rbx g = rbx_identity(), b = rbx_identity();
    g.p = v3(0, 0, -0.5f);
    b.p = v3(0.2f, 0.1f, 0.49f);
    RbManifoldOut m;
    int n = rb_collide(box, b, ground, g, 0.02f, &m);
    bool ok = n == 4;
    for (int i = 0; i < n; i++) ok &= fabsf(m.p[i].sep + 0.01f) < 1e-4f && fabsf(m.p[i].n.z + 1.0f) < 1e-4f;
    CHECK(ok, "caixa sobre o chão: 4 pontos, 1 cm dentro, normal para baixo (%d)", n);
    // Separated beyond the margin: nothing
    b.p.z = 0.6f;
    CHECK(rb_collide(box, b, ground, g, 0.02f, &m) == 0, "caixa acima da margem: nenhum ponto");
    b.p.z = 0.51f;
    n = rb_collide(box, b, ground, g, 0.02f, &m);
    CHECK(n == 4 && fabsf(m.p[0].sep - 0.01f) < 1e-4f, "especulativo: 4 pontos a 1 cm (%d)", n);
    // Rotated box on an edge: 2 points
    b.q = rbq_axis_angle(v3(1, 0, 0), 0.3f);
    b.p.z = 0.5f * (cosf(0.3f) + sinf(0.3f)) - 0.005f;
    n = rb_collide(box, b, ground, g, 0.02f, &m);
    CHECK(n == 2, "caixa inclinada apoiada numa aresta: 2 pontos (%d)", n);
    // Sphere on the ground
    rbx s = rbx_identity();
    s.p = v3(0, 0, 0.495f);
    n = rb_collide(ball, s, ground, g, 0.02f, &m);
    CHECK(n == 1 && fabsf(m.p[0].sep + 0.005f) < 1e-4f, "esfera no chão: 1 ponto, 5 mm dentro (%.4f)", n ? m.p[0].sep : 9.0f);
    // Sphere vs sphere
    rbx s2 = rbx_identity();
    s2.p = v3(0.99f, 0, 0.495f);
    n = rb_collide(ball, s, ball, s2, 0.02f, &m);
    CHECK(n == 1 && fabsf(m.p[0].sep + 0.01f) < 1e-5f && fabsf(m.p[0].n.x - 1.0f) < 1e-5f, "esfera contra esfera");
    // Capsule lying on the ground: 2 points
    rbx c = rbx_identity();
    c.q = rbq_axis_angle(v3(0, 1, 0), TL_PI * 0.5f);
    c.p = v3(0, 0, 0.24f);
    n = rb_collide(cap, c, ground, g, 0.02f, &m);
    CHECK(n == 2, "cápsula deitada: 2 pontos (%d)", n);
    // Deep: sphere centre inside the box
    s.p = v3(0, 0, -0.3f);
    n = rb_collide(ball, s, ground, g, 0.02f, &m);
    CHECK(n == 1 && m.p[0].n.z < -0.99f && fabsf(m.p[0].sep + 0.8f) < 1e-4f, "esfera afundada: sai pela face de cima (%.3f)",
          n ? m.p[0].sep : 9.0f);
    // Mesh floor (two triangles) and a box on it
    vec3 mv[4] = { { -5, -5, 0 }, { 5, -5, 0 }, { 5, 5, 0 }, { -5, 5, 0 } };
    uint32_t mt[6] = { 0, 1, 2, 0, 2, 3 };
    RbShape* floor = rb_shape_mesh(mv, 4, mt, 2, 0.0f);
    b = rbx_identity();
    b.p = v3(0.1f, 0.05f, 0.495f);
    n = rb_collide(box, b, floor, rbx_identity(), 0.02f, &m);
    ok = n == 4;
    for (int i = 0; i < n; i++) ok &= fabsf(m.p[i].n.z + 1.0f) < 1e-3f && fabsf(m.p[i].sep + 0.005f) < 1e-3f;
    CHECK(ok, "caixa sobre uma malha (aresta interna): 4 pontos com a normal da face (%d)", n);
    rb_shape_free(floor);
    rb_shape_free(box);
    rb_shape_free(ground);
    rb_shape_free(ball);
    rb_shape_free(cap);
}

static void test_rigid_engine_dynamics(void) {
    RbSettings set;
    rb_settings_defaults(&set);
    // Free fall: z = z0 - g t^2 / 2 (semi-implicit Euler at 288 Hz: within a few mm after 1 s)
    RbWorld* w = rb_world_create();
    RbShape* ball = rb_shape_sphere(0.5f);
    RbBodyDesc d = rt_desc(RBB_DYNAMIC, ball, v3(0, 0, 10), 1.0f);
    rb_body_add(w, &d);
    rt_run(w, &set, 24, 24.0f);
    // Semi-implicit Euler at 240 Hz (10 substeps per frame, like Bullet in Blender): z0 - g h^2 N (N + 1) / 2
    float z = rb_body(w, 0)->xf.p.z, expect = 10.0f - 9.81f * 241.0f / 480.0f;
    printf("   queda livre: %.4f (esperado %.4f)\n", z, expect);
    CHECK(fabsf(z - expect) < 1e-3f, "queda livre 1 s: z %.4f (esperado %.4f)", z, expect);
    rb_world_free(w);
    // A box resting on the ground: settles at its height, no sinking or jitter
    w = rb_world_create();
    RbShape* box = rb_shape_box(v3(0.5f, 0.5f, 0.5f));
    RbShape* ground = rb_shape_box(v3(10, 10, 0.5f));
    RbBodyDesc gd = rt_desc(RBB_STATIC, ground, v3(0, 0, -0.5f), 0.0f);
    rb_body_add(w, &gd);
    d = rt_desc(RBB_DYNAMIC, box, v3(0, 0, 1.0f), 1.0f);
    rb_body_add(w, &d);
    rt_run(w, &set, 72, 24.0f);
    RbBody* bb = rb_body(w, 1);
    CHECK(fabsf(bb->xf.p.z - 0.5f) < 0.01f && v3_len(bb->v) < 0.02f, "caixa em repouso no chão: z %.4f, v %.4f", bb->xf.p.z, v3_len(bb->v));
    rb_world_free(w);
    // Stack of 10 boxes: still standing after 5 s
    w = rb_world_create();
    rb_body_add(w, &gd);
    for (int i = 0; i < 10; i++) {
        d = rt_desc(RBB_DYNAMIC, box, v3(0, 0, 0.5f + (float)i * 1.0f), 1.0f);
        rb_body_add(w, &d);
    }
    rt_run(w, &set, 120, 24.0f);
    float top = rb_body(w, 10)->xf.p.z, drift = 0.0f;
    for (int i = 1; i <= 10; i++) drift = rb_maxf(drift, fabsf(rb_body(w, i)->xf.p.x) + fabsf(rb_body(w, i)->xf.p.y));
    printf("   pilha de 10: topo %.4f, desvio %.5f\n", top, drift);
    CHECK(fabsf(top - 9.5f) < 0.06f && drift < 0.01f, "pilha de 10 caixas em pé após 5 s: topo %.3f, desvio %.4f", top, drift);
    rb_world_free(w);
    // Bounce: restitution 1 (both) from 2 m comes back near 2 m
    w = rb_world_create();
    gd.restitution = 1.0f;
    rb_body_add(w, &gd);
    d = rt_desc(RBB_DYNAMIC, ball, v3(0, 0, 2.5f), 1.0f);
    d.restitution = 1.0f;
    rb_body_add(w, &d);
    float peak = 0.0f;
    bool hit = false;
    for (int f = 0; f < 60; f++) {
        rb_world_step(w, &set, 1.0f / 24.0f);
        float zz = rb_body(w, 1)->xf.p.z;
        if (zz < 0.6f) hit = true;
        if (hit) peak = rb_maxf(peak, zz);
    }
    printf("   quique: pico %.4f\n", peak);
    CHECK(hit && peak > 2.3f && peak < 2.6f, "quique com ricochete 1: volta a %.3f m (de 2,5)", peak);
    rb_world_free(w);
    gd.restitution = 0.0f;
    rb_shape_free(ball);
    rb_shape_free(box);
    rb_shape_free(ground);
}

static void test_rigid_engine_determinism(void) {
    RbSettings set;
    rb_settings_defaults(&set);
    RbShape* box = rb_shape_box(v3(0.25f, 0.25f, 0.25f));
    RbShape* ground = rb_shape_box(v3(20, 20, 0.5f));
    float res[4][3];
    for (int run = 0; run < 4; run++) {
        set.parallel = run >= 1;
        RbWorld* w = rb_world_create();
        RbBodyDesc gd = rt_desc(RBB_STATIC, ground, v3(0, 0, -0.5f), 0.0f);
        rb_body_add(w, &gd);
        for (int i = 0; i < 2000; i++) {
            float x = (float)(i % 20) * 0.55f - 5.0f, y = (float)((i / 20) % 10) * 0.55f - 2.5f, z = 0.3f + (float)(i / 200) * 0.6f;
            RbBodyDesc d = rt_desc(RBB_DYNAMIC, box, v3(x + 0.01f * (float)(i % 7), y, z), 1.0f);
            d.xf.q = rbq_axis_angle(v3(0.3f, 1.0f, 0.2f), 0.1f * (float)(i % 5));
            rb_body_add(w, &d);
        }
        if (getenv("TLENDER_RB_DEBUG")) {
            for (int f = 0; f < 30; f++) {
                rb_world_step(w, &set, 1.0f / 24.0f);
                double hs = 0;
                for (int i = 0; i < rb_body_count(w); i++) hs += rb_body(w, i)->xf.p.x * (double)(i + 1) + rb_body(w, i)->xf.p.z;
                printf("run %d f %d hash %.9g contacts %d\n", run, f, hs, rb_world_stats(w)->contacts);
            }
        } else
        rt_run(w, &set, 30, 24.0f);
        res[run][0] = rb_body(w, 777)->xf.p.x;
        res[run][1] = rb_body(w, 1999)->xf.p.z;
        res[run][2] = rb_body(w, 1234)->xf.q.w;
        rb_world_free(w);
    }
    CHECK(memcmp(res[0], res[1], sizeof res[0]) == 0 && memcmp(res[1], res[2], sizeof res[0]) == 0 && memcmp(res[2], res[3], sizeof res[0]) == 0, "2000 caixas: em série e em paralelo dão o mesmo resultado bit a bit");
    rb_shape_free(box);
    rb_shape_free(ground);
}

static void test_rigid_engine_joints(void) {
    RbSettings set;
    rb_settings_defaults(&set);
    RbShape* ball = rb_shape_sphere(0.1f);
    // Pendulum: point joint to the world, small amplitude period 2 pi sqrt(L/g)
    RbWorld* w = rb_world_create();
    RbBodyDesc d = rt_desc(RBB_DYNAMIC, ball, v3(1.0f * sinf(0.1f), 0, -1.0f * cosf(0.1f)), 1.0f);
    rb_body_add(w, &d);
    RbJointDesc jd;
    memset(&jd, 0, sizeof jd);
    jd.type = RBJ_POINT;
    jd.a = -1;
    jd.b = 0;
    jd.frame_a = rbx_identity();
    jd.frame_b = rbx_identity();
    jd.frame_b.p = v3(-d.xf.p.x, 0, -d.xf.p.z); // the pivot (world origin) in the body's space
    rb_joint_add(w, &jd);
    float prev = rb_body(w, 0)->xf.p.x;
    int crossings = 0;
    float t_first = -1.0f, t_last = -1.0f;
    for (int f = 0; f < 24 * 10; f++) {
        rb_world_step(w, &set, 1.0f / 24.0f);
        float x = rb_body(w, 0)->xf.p.x;
        if (prev > 0.0f && x <= 0.0f) {
            float t = ((float)f + prev / (prev - x)) / 24.0f;
            if (t_first < 0.0f) t_first = t;
            t_last = t;
            crossings++;
        }
        prev = x;
    }
    float period = crossings > 1 ? (t_last - t_first) / (float)(crossings - 1) : 0.0f;
    float L = 1.0f, T = 2.0f * TL_PI * sqrtf(L / 9.81f);
    vec3 p = rb_body(w, 0)->xf.p;
    printf("   pêndulo: período %.4f (teórico %.4f), raio %.4f\n", period, T, v3_len(p));
    CHECK(fabsf(period - T) < 0.03f * T, "pêndulo: período %.4f s (teórico %.4f)", period, T);
    CHECK(fabsf(v3_len(p) - 1.0f) < 0.005f, "pêndulo: comprimento mantido (%.4f)", v3_len(p));
    rb_world_free(w);
    rb_shape_free(ball);
}

// --- Scene ---------------------------------------------------------------------------------------------------------------
// The scene at frame f as app_set_frame does (catch up, animation, world, evaluation).
static void rt_goto(Scene* s, int f) {
    sim_catch_up(s, f);
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// A big passive box ground (top at z = 0) and the default cube (2 m) as an active body at height z.
static int rt_scene(Scene* s, float z, int* ground) {
    scene_init_empty(s);
    int g = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, -1.0f));
    s->objects[g].scale = v3(10, 10, 1);
    rigid_body_defaults(&s->objects[g].rigid, RB_PASSIVE);
    s->objects[g].rigid.shape = RB_SHAPE_BOX;
    int c = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, z));
    rigid_body_defaults(&s->objects[c].rigid, RB_ACTIVE);
    s->objects[c].rigid.shape = RB_SHAPE_BOX;
    if (ground) *ground = g;
    scene_update_world(s);
    return c;
}

static void test_rigid_scene_basic(void) {
    Scene s;
    int c = rt_scene(&s, 5.0f, NULL);
    rt_goto(&s, 1);
    CHECK(fabsf(object_world_pos(&s.objects[c]).z - 5.0f) < 1e-5f, "quadro inicial: o cubo no lugar dele");
    rt_goto(&s, 60);
    vec3 p = mat4_mul_point(object_matrix(&s.objects[c]), v3(0, 0, 0));
    CHECK(fabsf(p.z - 1.0f) < 0.02f, "o cubo cai e para sobre o chão (z %.4f)", p.z);
    CHECK(fabsf(s.objects[c].loc.z - 5.0f) < 1e-6f, "loc do objeto guarda o estado inicial (%.3f)", s.objects[c].loc.z);
    CHECK(rigid_object_simulated(&s, c), "objeto movido pela simulação");
    // Back to the start: the override goes
    rt_goto(&s, 1);
    p = mat4_mul_point(object_matrix(&s.objects[c]), v3(0, 0, 0));
    CHECK(fabsf(p.z - 5.0f) < 1e-5f && !rigid_object_simulated(&s, c), "de volta ao início: o cubo no alto");
    // Cache: frame 20 shown from the cache equals frame 20 simulated (and a fresh jump to 20)
    rt_goto(&s, 20);
    mat4 cached = object_matrix(&s.objects[c]);
    RigidInfo info;
    rigid_info(&s, &info);
    CHECK(info.frames_cached >= 60 && info.live_frame == 60, "cache com %d quadros, o mundo no quadro %d", info.frames_cached,
          info.live_frame);
    rigid_reset_cache(&s);
    rt_goto(&s, 20);
    mat4 jumped = object_matrix(&s.objects[c]);
    rigid_reset_cache(&s);
    for (int f = 1; f <= 20; f++) rt_goto(&s, f);
    mat4 played = object_matrix(&s.objects[c]);
    CHECK(memcmp(&cached, &jumped, sizeof(mat4)) == 0 && memcmp(&played, &jumped, sizeof(mat4)) == 0,
          "cache = tocado = pulado no quadro 20 (bit a bit)");
    // A setting changes: the cache starts again
    s.objects[c].rigid.mass = 3.0f;
    rt_goto(&s, 21);
    rigid_info(&s, &info);
    CHECK(info.frames_cached <= 21, "mudar a massa limpa o cache (%d quadros)", info.frames_cached);
    // Contact events at the landing
    rigid_reset_cache(&s);
    s.objects[c].rigid.mass = 1.0f;
    bool landed = false;
    float imp = 0.0f, speed = 0.0f;
    for (int f = 1; f <= 40; f++) {
        rt_goto(&s, f);
        const RigidContact* ev;
        int n = rigid_frame_contacts(&s, &ev);
        for (int i = 0; i < n; i++)
            if ((ev[i].a == c || ev[i].b == c)) {
                landed = true;
                imp = rb_maxf(imp, ev[i].impulse);
                speed = rb_maxf(speed, ev[i].rel_speed);
            }
    }
    // Falling 4 m: ~8.9 m/s at the ground, impulse at least m v
    CHECK(landed && speed > 7.0f && imp > 8.0f, "evento de contato no pouso: velocidade %.2f m/s, impulso %.2f N s", speed, imp);
    vec3 lv, av;
    CHECK(rigid_body_velocity(&s, c, &lv, &av) && v3_len(lv) < 0.2f, "velocidade do corpo em repouso (%.3f)", v3_len(lv));
    // Bake in memory
    char err[128];
    CHECK(rigid_bake(&s, 0, err, sizeof err) && rigid_is_baked(&s), "bake na memória");
    rt_goto(&s, 30);
    mat4 baked30 = object_matrix(&s.objects[c]);
    s.objects[c].rigid.mass = 5.0f; // a baked world ignores changes
    rt_goto(&s, 31);
    rt_goto(&s, 30);
    mat4 again = object_matrix(&s.objects[c]);
    CHECK(memcmp(&again, &baked30, sizeof(mat4)) == 0, "bake: o quadro 30 não muda com os ajustes");
    rigid_free_bake(&s);
    CHECK(!rigid_is_baked(&s), "liberar o bake");
    scene_clear(&s);
}

static void test_rigid_scene_kinematic(void) {
    // An animated passive box sweeps along X and pushes an active cube
    Scene s;
    int g;
    int c = rt_scene(&s, 1.0f, &g);
    int pusher = scene_add_primitive(&s, PRIM_CUBE, v3(-4.0f, 0, 1.0f));
    rigid_body_defaults(&s.objects[pusher].rigid, RB_PASSIVE);
    s.objects[pusher].rigid.shape = RB_SHAPE_BOX;
    s.objects[pusher].rigid.kinematic = true;
    s.frame_current = 1;
    anim_key_object(&s, pusher, 1.0f, KEY_LOC, 0, 0);
    s.objects[pusher].loc.x = 2.0f;
    anim_key_object(&s, pusher, 49.0f, KEY_LOC, 0, 0);
    s.objects[pusher].loc.x = -4.0f;
    rt_goto(&s, 49);
    vec3 p = mat4_mul_point(object_matrix(&s.objects[c]), v3(0, 0, 0));
    vec3 pp = object_world_pos(&s.objects[pusher]);
    CHECK(fabsf(pp.x - 2.0f) < 1e-4f, "o empurrador animado chega a x = 2 (%.3f)", pp.x);
    CHECK(p.x > 3.5f, "o cubo foi empurrado pelo corpo animado (x %.3f)", p.x);
    scene_clear(&s);
}

// --- Against Blender (Bullet): tests/data/rigid/rigid_ref_v501.txt from tools/rigid_ref.py ---------------------------
typedef struct RefObj {
    char name[32];
    int n;
    float v[128][7]; // per frame (index frame - 1): x y z qw qx qy qz
} RefObj;
typedef struct RefCase {
    char name[32];
    int frames, nobj;
    RefObj obj[6];
} RefCase;

static RefCase* g_ref;
static int g_nref;

static bool ref_load(void) {
    if (g_ref) return true;
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/rigid/rigid_ref_v501.txt", TLENDER_SOURCE_DIR);
    FILE* f = tl_fopen(path, "r");
    if (!f) return false;
    g_ref = calloc(32, sizeof(RefCase));
    char line[512];
    RefCase* c = NULL;
    RefObj* o = NULL;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "case ", 5) == 0 && g_nref < 32) {
            c = &g_ref[g_nref++];
            sscanf(line + 5, "%31s %d", c->name, &c->frames);
        } else if (strncmp(line, "obj ", 4) == 0 && c && c->nobj < 6) {
            o = &c->obj[c->nobj++];
            sscanf(line + 4, "%31s", o->name);
        } else if (line[0] == 'f' && o) {
            int fr;
            float v[7];
            if (sscanf(line + 2, "%d %f %f %f %f %f %f %f", &fr, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]) == 8 && fr >= 1 &&
                fr <= 128) {
                memcpy(o->v[fr - 1], v, sizeof v);
                o->n = fr > o->n ? fr : o->n;
            }
        }
    }
    fclose(f);
    return true;
}

static const RefObj* ref_get(const char* cname, const char* oname) {
    for (int i = 0; i < g_nref; i++)
        if (strcmp(g_ref[i].name, cname) == 0)
            for (int k = 0; k < g_ref[i].nobj; k++)
                if (strcmp(g_ref[i].obj[k].name, oname) == 0) return &g_ref[i].obj[k];
    return NULL;
}

static void rb_scene(Scene* s) {
    scene_init_empty(s);
    s->fps = 24.0f;
}

// Blender's primitive_cube_add(size): the mesh of that size (Blender's inertia depends on the unscaled mesh).
static int rb_cube(Scene* s, vec3 loc, float size, vec3 scale, vec3 rot) {
    int o = scene_add_primitive(s, PRIM_CUBE, loc);
    Mesh* m = &s->meshes[s->objects[o].mesh];
    for (uint32_t i = 0; i < m->vert_count; i++) m->co[i] = v3_scale(m->co[i], 0.5f * size);
    mesh_rebuild(m);
    s->objects[o].scale = scale;
    s->objects[o].rot = rot;
    return o;
}

// Blender's cylinder / cone (radius, depth) and plane (size) primitives: the mesh at that size.
static int rb_prim(Scene* s, int prim, vec3 loc, float r, float depth) {
    int o = scene_add_primitive(s, prim, loc);
    Mesh* m = &s->meshes[s->objects[o].mesh];
    for (uint32_t i = 0; i < m->vert_count; i++) m->co[i] = v3_mul(m->co[i], v3(r, r, prim == PRIM_PLANE ? 1.0f : 0.5f * depth));
    mesh_rebuild(m);
    return o;
}

static RigidBodySettings* rb_on(Scene* s, int o, int type, int shape) {
    rigid_body_defaults(&s->objects[o].rigid, type);
    s->objects[o].rigid.shape = (uint8_t)shape;
    return &s->objects[o].rigid;
}

static int rb_ground(Scene* s, float restitution) {
    int g = rb_cube(s, v3(0, 0, -0.5f), 1.0f, v3(40, 40, 1), v3(0, 0, 0));
    rb_on(s, g, RB_PASSIVE, RB_SHAPE_BOX)->restitution = restitution;
    return g;
}

static RigidConstraint* rb_con(Scene* s, int type, int a, int b, vec3 loc, vec3 rot) {
    int k = rigid_constraint_add(s, type, a, b, mat4_trs(loc, rot, v3(1, 1, 1)));
    return k >= 0 ? &s->rigid.constraints[k] : NULL;
}

// Frames 1..n: world positions of up to 4 objects into pos[o][frame - 1].
static void rb_record(Scene* s, int frames, const int* objs, int nobj, vec3 pos[][128]) {
    for (int f = 1; f <= frames && f <= 128; f++) {
        rt_goto(s, f);
        for (int k = 0; k < nobj; k++) pos[k][f - 1] = mat4_mul_point(object_matrix(&s->objects[objs[k]]), v3(0, 0, 0));
    }
}

static float ref_dist(const RefObj* r, int f, vec3 p) { return v3_len(v3_sub(p, v3(r->v[f - 1][0], r->v[f - 1][1], r->v[f - 1][2]))); }

static void test_rigid_blender(void) {
    if (!ref_load() || g_nref == 0) {
        CHECK(false, "referência do Blender (tests/data/rigid/rigid_ref_v501.txt)");
        return;
    }
    Scene s;
    vec3 pos[4][128];
    // Free fall: the same integration (240 Hz semi-implicit Euler)
    rb_scene(&s);
    int c = rb_cube(&s, v3(0, 0, 10), 1.0f, v3(1, 1, 1), v3(0, 0, 0));
    RigidBodySettings* rb = rb_on(&s, c, RB_ACTIVE, RB_SHAPE_BOX);
    rb->linear_damping = rb->angular_damping = 0.0f;
    rb_record(&s, 48, &c, 1, pos);
    const RefObj* r = ref_get("fall", "Cube");
    float worst = 0.0f;
    for (int f = 1; r && f <= 48; f++) worst = rb_maxf(worst, ref_dist(r, f, pos[0][f - 1]));
    printf("   Blender queda livre: desvio máximo %.5f m\n", worst);
    CHECK(r && worst < 2e-3f, "queda livre igual à do Blender (%.5f m)", worst);
    scene_clear(&s);
    // Bounces: physical restitution (Bullet adds energy pushing out of the ground: restitution 1 rises to 3.5 m)
    float peaks[2], ref_peaks[2];
    for (int k = 0; k < 2; k++) {
        float e = k == 0 ? 1.0f : 0.5f;
        rb_scene(&s);
        rb_ground(&s, e);
        int b = scene_add_uv_sphere(&s, 32, 16, 0.5f, v3(0, 0, 3));
        rb = rb_on(&s, b, RB_ACTIVE, RB_SHAPE_SPHERE);
        rb->restitution = e;
        rb->linear_damping = rb->angular_damping = 0.0f;
        rb_record(&s, 72, &b, 1, pos);
        r = ref_get(k == 0 ? "bounce1" : "bounce05", "Ball");
        peaks[k] = ref_peaks[k] = 0.0f;
        for (int f = 20; f <= 72; f++) {
            peaks[k] = rb_maxf(peaks[k], pos[0][f - 1].z);
            if (r) ref_peaks[k] = rb_maxf(ref_peaks[k], r->v[f - 1][2]);
        }
        scene_clear(&s);
    }
    printf("   Blender quiques: Tlender %.3f / %.3f m, Blender %.3f / %.3f m (ricochete 1 e 0,25)\n", peaks[0], peaks[1], ref_peaks[0],
           ref_peaks[1]);
    CHECK(peaks[0] > 2.85f && peaks[0] < 3.1f, "ricochete 1 volta perto dos 3 m (%.3f)", peaks[0]);
    CHECK(peaks[1] > 0.6f && peaks[1] < 0.72f, "ricochete 0,25 (0,5 x 0,5, a combinação do Bullet): sobe ~0,16 m (%.3f)", peaks[1]);
    // Ramps: slides at 25 degrees (friction 0.25 combined), stays at 10
    for (int k = 0; k < 2; k++) {
        float deg = k == 0 ? 25.0f : 10.0f, a = TL_DEG2RAD(deg);
        rb_scene(&s);
        int ramp = rb_cube(&s, v3(0, 0, 0), 1.0f, v3(20, 4, 0.5f), v3(0, -a, 0));
        rb_on(&s, ramp, RB_PASSIVE, RB_SHAPE_BOX);
        int b = rb_cube(&s, v3(-sinf(a) * 0.75f, 0, cosf(a) * 0.75f), 1.0f, v3(1, 1, 1), v3(0, -a, 0));
        rb = rb_on(&s, b, RB_ACTIVE, RB_SHAPE_BOX);
        rb->linear_damping = rb->angular_damping = 0.0f;
        rb_record(&s, 36, &b, 1, pos);
        r = ref_get(k == 0 ? "ramp25" : "ramp10", "Box");
        float ours = v3_len(v3_sub(pos[0][35], pos[0][0]));
        float theirs = r ? v3_len(v3_sub(v3(r->v[35][0], r->v[35][1], r->v[35][2]), v3(r->v[0][0], r->v[0][1], r->v[0][2]))) : -1.0f;
        printf("   Blender rampa %.0f°: desliza %.4f m (Blender %.4f)\n", deg, ours, theirs);
        if (k == 0) CHECK(r && fabsf(ours - theirs) < 0.05f * theirs, "rampa de 25°: desliza como no Blender (%.3f, %.3f m)", ours, theirs);
        else CHECK(r && ours < 0.01f && theirs < 0.01f, "rampa de 10°: fica parada como no Blender (%.4f m)", ours);
        scene_clear(&s);
    }
    // Pendulum on a point constraint
    rb_scene(&s);
    float pa = TL_DEG2RAD(10.0f);
    int anchor = rb_cube(&s, v3(0, 0, 0), 0.1f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, anchor, RB_PASSIVE, RB_SHAPE_BOX);
    int bob = scene_add_uv_sphere(&s, 32, 16, 0.1f, v3(sinf(pa), 0, -cosf(pa)));
    rb = rb_on(&s, bob, RB_ACTIVE, RB_SHAPE_SPHERE);
    rb->linear_damping = rb->angular_damping = 0.0f;
    rb_con(&s, RBC_POINT, anchor, bob, v3(0, 0, 0), v3(0, 0, 0));
    rb_record(&s, 96, &bob, 1, pos);
    r = ref_get("pendulum", "Bob");
    float per[2] = { 0, 0 };
    for (int k = 0; k < 2; k++) {
        int n = 0;
        float t1 = 0, tl = 0, px = 0;
        for (int f = 1; f <= 96; f++) {
            float x = k == 0 ? pos[0][f - 1].x : (r ? r->v[f - 1][0] : 0.0f);
            if (f > 1 && px > 0.0f && x <= 0.0f) {
                float t = ((float)(f - 2) + px / (px - x)) / 24.0f;
                if (!n) t1 = t;
                tl = t;
                n++;
            }
            px = x;
        }
        per[k] = n > 1 ? (tl - t1) / (float)(n - 1) : 0.0f;
    }
    printf("   Blender pêndulo: período %.4f s (Blender %.4f s)\n", per[0], per[1]);
    CHECK(r && per[1] > 0.0f && fabsf(per[0] - per[1]) < 0.015f * per[1], "pêndulo: o período do Blender (%.4f, %.4f s)", per[0], per[1]);
    scene_clear(&s);
    // Hinges: free (a physical pendulum) and with limits [-20, 45] degrees
    for (int k = 0; k < 2; k++) {
        rb_scene(&s);
        anchor = rb_cube(&s, v3(0, 0, 0), 0.1f, v3(1, 1, 1), v3(0, 0, 0));
        rb_on(&s, anchor, RB_PASSIVE, RB_SHAPE_BOX);
        int bar = rb_cube(&s, v3(0.5f, 0, 0), 1.0f, v3(1.0f, 0.1f, 0.1f), v3(0, 0, 0));
        rb = rb_on(&s, bar, RB_ACTIVE, RB_SHAPE_BOX);
        rb->linear_damping = rb->angular_damping = 0.0f;
        RigidConstraint* h = rb_con(&s, RBC_HINGE, anchor, bar, v3(0, 0, 0), v3(TL_DEG2RAD(90.0f), 0, 0));
        if (k == 1 && h) {
            h->use_limit[RBC_AXIS_ANG_Z] = true;
            h->limit_lo[RBC_AXIS_ANG_Z] = TL_DEG2RAD(-20.0f);
            h->limit_hi[RBC_AXIS_ANG_Z] = TL_DEG2RAD(45.0f);
        }
        rb_record(&s, 48, &bar, 1, pos);
        r = ref_get(k == 0 ? "hinge_free" : "hinge_limit", "Bar");
        if (getenv("TLENDER_RB_VERBOSE") && r)
            for (int f = 1; f <= 48; f += 3)
                printf("      f %2d: %.4f %.4f | Blender %.4f %.4f\n", f, pos[0][f - 1].x, pos[0][f - 1].z, r->v[f - 1][0], r->v[f - 1][2]);
        worst = 0.0f;
        for (int f = 1; r && f <= 48; f++) worst = rb_maxf(worst, ref_dist(r, f, pos[0][f - 1]));
        printf("   Blender dobradiça %s: desvio máximo %.4f m (centro final %.3f %.3f, Blender %.3f %.3f)\n", k ? "com limites" : "livre", worst,
               pos[0][47].x, pos[0][47].z, r ? r->v[47][0] : 0.0f, r ? r->v[47][2] : 0.0f);
        CHECK(r && worst < (k ? 0.03f : 0.05f), "dobradiça %s como no Blender (%.4f m)", k ? "no limite de 45°" : "livre", worst);
        scene_clear(&s);
    }
    // Generic spring on Z: equilibrium mg/k and the period
    rb_scene(&s);
    anchor = rb_cube(&s, v3(0, 0, 0), 0.2f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, anchor, RB_PASSIVE, RB_SHAPE_BOX);
    int wt = rb_cube(&s, v3(0, 0, -1), 0.5f, v3(1, 1, 1), v3(0, 0, 0));
    rb = rb_on(&s, wt, RB_ACTIVE, RB_SHAPE_BOX);
    rb->linear_damping = rb->angular_damping = 0.0f;
    RigidConstraint* sp = rb_con(&s, RBC_GENERIC_SPRING, anchor, wt, v3(0, 0, -1), v3(0, 0, 0));
    if (sp) {
        sp->disable_collisions = true;
        for (int a = 0; a < RBC_AXES; a++) {
            sp->use_limit[a] = a != RBC_AXIS_LIN_Z;
            sp->limit_lo[a] = sp->limit_hi[a] = 0.0f;
        }
        sp->use_spring[RBC_AXIS_LIN_Z] = true;
        sp->spring_stiffness[RBC_AXIS_LIN_Z] = 50.0f;
        sp->spring_damping[RBC_AXIS_LIN_Z] = 0.0f;
    }
    rb_record(&s, 72, &wt, 1, pos);
    r = ref_get("spring", "Weight");
    if (getenv("TLENDER_RB_VERBOSE") && r)
        for (int f = 1; f <= 72; f += 3) printf("      f %2d: %.4f | Blender %.4f\n", f, pos[0][f - 1].z, r->v[f - 1][2]);
    worst = 0.0f;
    float lowest = 0.0f;
    for (int f = 1; f <= 72; f++) {
        lowest = rb_minf(lowest, pos[0][f - 1].z);
        if (r) worst = rb_maxf(worst, ref_dist(r, f, pos[0][f - 1]));
    }
    printf("   Blender mola: ponto mais baixo %.4f (Blender -1.3924), desvio máximo %.4f m\n", lowest, worst);
    CHECK(r && fabsf(lowest + 1.3924f) < 0.01f && worst < 0.03f, "mola genérica: a oscilação do Blender (%.4f, %.4f m)", lowest, worst);
    scene_clear(&s);
    // Breaking: the glue breaks when the hammer lands (Blender: frame 17)
    rb_scene(&s);
    rb_ground(&s, 0.0f);
    anchor = rb_cube(&s, v3(0, 0, 3), 0.2f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, anchor, RB_PASSIVE, RB_SHAPE_BOX);
    int held = rb_cube(&s, v3(0.6f, 0, 3), 1.0f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, held, RB_ACTIVE, RB_SHAPE_BOX);
    RigidConstraint* glue = rb_con(&s, RBC_FIXED, anchor, held, v3(0.2f, 0, 3), v3(0, 0, 0));
    if (glue) glue->breakable = true, glue->breaking_threshold = 2.0f;
    int hammer = rb_cube(&s, v3(0.6f, 0, 6), 1.0f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, hammer, RB_ACTIVE, RB_SHAPE_BOX)->mass = 10.0f;
    int broke = -1;
    float held_z = 0.0f;
    for (int f = 1; f <= 48; f++) {
        rt_goto(&s, f);
        const RigidBreak* br;
        if (rigid_frame_breaks(&s, &br) && broke < 0) broke = f;
        float hz = mat4_mul_point(object_matrix(&s.objects[held]), v3(0, 0, 0)).z;
        if (f == 48) held_z = hz; // fallen after the break (the end of the tumble is chaotic in both)
    }
    printf("   Blender quebra: quadro %d (Blender 17), caixa presa termina em z %.3f\n", broke, held_z);
    CHECK(broke >= 15 && broke <= 19 && held_z < 2.5f, "restrição quebra com a pancada, como no Blender (quadro %d)", broke);
    scene_clear(&s);
    // Stack of five: standing
    rb_scene(&s);
    rb_ground(&s, 0.0f);
    int boxes[5];
    for (int i = 0; i < 5; i++) {
        boxes[i] = rb_cube(&s, v3(0, 0, 0.5f + (float)i), 1.0f, v3(1, 1, 1), v3(0, 0, 0));
        rb_on(&s, boxes[i], RB_ACTIVE, RB_SHAPE_BOX);
    }
    rt_goto(&s, 96);
    float top = mat4_mul_point(object_matrix(&s.objects[boxes[4]]), v3(0, 0, 0)).z;
    r = ref_get("stack5", "Box4");
    printf("   Blender pilha de 5: topo %.4f (Blender %.4f)\n", top, r ? r->v[95][2] : 0.0f);
    CHECK(r && fabsf(top - r->v[95][2]) < 0.01f, "pilha de 5 em pé na altura do Blender (%.4f)", top);
    scene_clear(&s);
    // Resting heights: margins of meshes and cones, hulls and the other shapes
    rb_scene(&s);
    int pl = rb_prim(&s, PRIM_PLANE, v3(0, 0, 0), 20.0f, 0.0f);
    rb_on(&s, pl, RB_PASSIVE, RB_SHAPE_TRIMESH);
    int bx = rb_cube(&s, v3(0, 0, 1), 1.0f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, bx, RB_ACTIVE, RB_SHAPE_BOX);
    int hu = rb_cube(&s, v3(3, 0, 1), 1.0f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, hu, RB_ACTIVE, RB_SHAPE_CONVEXH);
    int two[2] = { bx, hu };
    rb_record(&s, 48, two, 2, pos);
    printf("   Blender sobre malha (margem 0,04): caixa %.4f, casco %.4f (Blender 0,54)\n", pos[0][47].z, pos[1][47].z);
    CHECK(fabsf(pos[0][47].z - 0.54f) < 0.006f && fabsf(pos[1][47].z - 0.54f) < 0.006f, "sobre uma malha passiva: a folga da margem (%.4f %.4f)",
          pos[0][47].z, pos[1][47].z);
    scene_clear(&s);
    rb_scene(&s);
    rb_ground(&s, 0.0f);
    int cap = rb_prim(&s, PRIM_CYLINDER, v3(0, 0, 1.5f), 0.25f, 2.0f);
    rb_on(&s, cap, RB_ACTIVE, RB_SHAPE_CAPSULE);
    int cyl = rb_prim(&s, PRIM_CYLINDER, v3(2, 0, 1.5f), 0.5f, 1.0f);
    rb_on(&s, cyl, RB_ACTIVE, RB_SHAPE_CYLINDER);
    int con = rb_prim(&s, PRIM_CONE, v3(4, 0, 1.5f), 0.5f, 1.0f);
    rb_on(&s, con, RB_ACTIVE, RB_SHAPE_CONE);
    int hb = scene_add_uv_sphere(&s, 32, 16, 0.5f, v3(6, 0, 1.5f));
    rb_on(&s, hb, RB_ACTIVE, RB_SHAPE_CONVEXH);
    int four[4] = { cap, cyl, con, hb };
    rb_record(&s, 48, four, 4, pos);
    const char* names[4] = { "Capsule", "Cylinder", "Cone", "HullBall" };
    for (int k = 0; k < 4; k++) {
        r = ref_get("shapes_rest", names[k]);
        printf("   Blender repouso %s: z %.4f (Blender %.4f)\n", names[k], pos[k][47].z, r ? r->v[47][2] : 0.0f);
        CHECK(r && fabsf(pos[k][47].z - r->v[47][2]) < 0.008f, "%s em repouso na altura do Blender (%.4f, %.4f)", names[k], pos[k][47].z,
              r ? r->v[47][2] : 0.0f);
    }
    scene_clear(&s);
}

static void test_rigid_file(void) {
    Scene s;
    int g;
    int c = rt_scene(&s, 3.0f, &g);
    RigidBodySettings* rb = &s.objects[c].rigid;
    rb->mass = 2.5f;
    rb->friction = 0.3f;
    rb->restitution = 0.7f;
    rb->use_deactivation = true;
    rb->collision_collections = 5u;
    s.rigid.substeps = 20;
    s.rigid.frame_end = 120;
    s.rigid.auto_sleep = false;
    snprintf(s.rigid.bake_dir, sizeof s.rigid.bake_dir, "C:/cache/rigid bake");
    int k = rigid_constraint_add(&s, RBC_GENERIC_SPRING, g, c, mat4_trs(v3(1, 2, 3), v3(0.1f, 0.2f, 0.3f), v3(1, 1, 1)));
    RigidConstraint* con = &s.rigid.constraints[k];
    con->breakable = true;
    con->breaking_threshold = 42.0f;
    con->use_limit[RBC_AXIS_ANG_Y] = true;
    con->limit_lo[RBC_AXIS_ANG_Y] = -0.25f;
    con->use_spring[RBC_AXIS_LIN_Z] = true;
    con->spring_stiffness[RBC_AXIS_LIN_Z] = 77.0f;
    RigidConstraint saved = *con;
    char path[512];
    snprintf(path, sizeof path, "%s/rigid_v42.tlend", ".");
    char err[256] = "";
    View3D view;
    view3d_init(&view);
    bool ok = scene_save_file(&s, &view, path, err, sizeof err);
    static Scene l;
    scene_init_empty(&l);
    ok = ok && scene_load_file(&l, NULL, path, err, sizeof err);
    CHECK(ok, ".tlend v42 gravado e lido (%s)", err);
    if (ok) {
        const RigidBodySettings* lb = &l.objects[c].rigid;
        CHECK(lb->type == RB_ACTIVE && lb->mass == 2.5f && lb->friction == 0.3f && lb->restitution == 0.7f && lb->use_deactivation &&
                  lb->collision_collections == 5u && l.objects[g].rigid.type == RB_PASSIVE,
              ".tlend: os ajustes dos corpos");
        CHECK(l.rigid.substeps == 20 && l.rigid.frame_end == 120 && !l.rigid.auto_sleep && strcmp(l.rigid.bake_dir, "C:/cache/rigid bake") == 0,
              ".tlend: o mundo");
        bool same = l.rigid.constraint_count == 1;
        if (same) {
            RigidConstraint a = l.rigid.constraints[0];
            same = a.type == saved.type && a.object1 == g && a.object2 == c && a.breakable && a.breaking_threshold == 42.0f &&
                   a.use_limit[RBC_AXIS_ANG_Y] && a.limit_lo[RBC_AXIS_ANG_Y] == -0.25f && a.use_spring[RBC_AXIS_LIN_Z] &&
                   a.spring_stiffness[RBC_AXIS_LIN_Z] == 77.0f && memcmp(&a.frame, &saved.frame, sizeof(mat4)) == 0;
        }
        CHECK(same, ".tlend: a restrição com o frame, limites, mola e quebra");
    }
    scene_clear(&l);
    // Delete an object: the constraints that pointed at it go; duplicate: the constraint between copies
    scene_select_only(&s, c);
    int freed[4];
    scene_delete_selected(&s, freed, 4);
    CHECK(s.rigid.constraint_count == 0, "apagar o corpo apaga a restrição dele");
    int a = rb_cube(&s, v3(0, 0, 2), 1.0f, v3(1, 1, 1), v3(0, 0, 0)), b = rb_cube(&s, v3(1, 0, 2), 1.0f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, a, RB_ACTIVE, RB_SHAPE_BOX);
    rb_on(&s, b, RB_ACTIVE, RB_SHAPE_BOX);
    rigid_constraint_add(&s, RBC_POINT, a, b, mat4_translate(v3(0.5f, 0, 2)));
    scene_deselect_all(&s);
    s.objects[a].selected = s.objects[b].selected = true;
    int before = s.object_count;
    scene_duplicate_selected(&s);
    CHECK(s.rigid.constraint_count == 2 && s.rigid.constraints[1].object1 >= before && s.rigid.constraints[1].object2 >= before,
          "duplicar os dois corpos duplica a restrição entre as cópias");
    tl_remove_file(path);
    scene_clear(&s);
}

static bool rt_finite_scene(const Scene* s) {
    for (int i = 0; i < s->object_count; i++) {
        mat4 m = object_matrix(&s->objects[i]);
        for (int k = 0; k < 16; k++)
            if (!isfinite(m.m[k]) || fabsf(m.m[k]) > 1e5f) return false;
    }
    return true;
}

static void test_rigid_ops(void) {
    Scene s;
    rb_scene(&s);
    int c = rb_cube(&s, v3(0, 0, 0), 1.0f, v3(1, 1, 1), v3(0, 0, 0));
    scene_select_only(&s, c);
    CHECK(rigid_ops_add(&s, RB_ACTIVE) == 1 && s.objects[c].rigid.type == RB_ACTIVE && s.objects[c].rigid.shape == RB_SHAPE_CONVEXH,
          "Adicionar ativo: casco convexo, como no Blender");
    // Calculate Mass against Blender's (a 1 m cube: concrete 2320; sphere 1214.75, cylinder 1822.12, cone 607.37 kg)
    float concrete = 0.0f;
    for (int i = 0; i < rigid_density_count(); i++)
        if (strcmp(rigid_density_name(i), "Concreto") == 0) concrete = rigid_density_value(i);
    const int shapes[4] = { RB_SHAPE_BOX, RB_SHAPE_SPHERE, RB_SHAPE_CYLINDER, RB_SHAPE_CONE };
    const float expect[4] = { 2320.0f, 1214.7491f, 1822.1238f, 607.3746f };
    bool ok = concrete == 2320.0f;
    for (int k = 0; k < 4; k++) {
        s.objects[c].rigid.shape = (uint8_t)shapes[k];
        rigid_ops_calc_mass(&s, concrete);
        ok &= fabsf(s.objects[c].rigid.mass - expect[k]) < 0.05f;
    }
    CHECK(ok, "Calcular massa igual ao Blender (concreto: caixa, esfera, cilindro, cone)");
    // Connect: one constraint on a new empty at the middle
    int d = rb_cube(&s, v3(2, 0, 0), 1.0f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, d, RB_ACTIVE, RB_SHAPE_BOX);
    s.objects[c].rigid.shape = RB_SHAPE_BOX;
    s.objects[c].rigid.mass = 1.0f;
    scene_deselect_all(&s);
    s.objects[c].selected = s.objects[d].selected = true;
    s.active = c;
    int n0 = s.object_count;
    CHECK(rigid_ops_connect(&s, RBC_FIXED, 0, 0) == 1 && s.object_count == n0 + 1 && s.rigid.constraint_count == 1 &&
              s.rigid.constraints[0].owner == n0 && fabsf(s.objects[n0].loc.x - 1.0f) < 1e-5f,
          "Conectar: uma restrição num vazio no meio");
    // The fixed pair falls together (rigid: the distance stays)
    int g = rb_ground(&s, 0.0f);
    (void)g;
    s.objects[c].loc.z = s.objects[d].loc.z = 3.0f;
    s.objects[n0].loc.z = 3.0f;
    rt_goto(&s, 40);
    vec3 pc = mat4_mul_point(object_matrix(&s.objects[c]), v3(0, 0, 0)), pd = mat4_mul_point(object_matrix(&s.objects[d]), v3(0, 0, 0));
    CHECK(fabsf(v3_len(v3_sub(pc, pd)) - 2.0f) < 0.01f && pc.z < 1.0f, "o par fixo cai junto (distância %.4f)", v3_len(v3_sub(pc, pd)));
    // Apply Transformation keeps them where they are
    mat4 before = object_matrix(&s.objects[c]);
    scene_deselect_all(&s);
    s.objects[c].selected = true;
    CHECK(rigid_ops_apply_transform(&s) == 1, "Aplicar transformação");
    scene_update_world(&s);
    mat4 after = object_matrix(&s.objects[c]);
    float dm = 0.0f;
    for (int k = 0; k < 16; k++) dm = rb_maxf(dm, fabsf(after.m[k] - before.m[k]));
    CHECK(dm < 1e-4f && fabsf(s.objects[c].loc.z - pc.z) < 1e-3f, "Aplicar transformação: o lugar da simulação vira o loc (%.5f)", dm);
    scene_clear(&s);
    // Bake To Keyframes: the keys play the simulation back without rigid bodies
    int ball = rt_scene(&s, 4.0f, NULL);
    rt_goto(&s, 30);
    mat4 sim30 = object_matrix(&s.objects[ball]);
    rt_goto(&s, 1);
    scene_select_only(&s, ball);
    CHECK(rigid_ops_bake_to_keys(&s, 1, 40, 1) == 1 && s.objects[ball].rigid.type == RB_NONE, "Bake para keyframes");
    rt_goto(&s, 30);
    mat4 key30 = object_matrix(&s.objects[ball]);
    dm = 0.0f;
    for (int k = 0; k < 16; k++) dm = rb_maxf(dm, fabsf(key30.m[k] - sim30.m[k]));
    CHECK(dm < 1e-3f, "as keys repetem a simulação no quadro 30 (%.5f)", dm);
    scene_clear(&s);
}

static void test_rigid_two_links(void) {
    // A static link and a link hanging from it, interlocked: the lower one stays in the upper one's hole
    Scene s;
    rb_scene(&s);
    RigidChainSettings c;
    rigid_chain_defaults(&c);
    c.from = v3(0, 0, 3);
    c.to = getenv("TLENDER_RB_HORIZ") ? v3(1, 0, 3) : v3(0, 0, 2);
    c.links = 2;
    c.pin_start = false;
    int first = rigid_ops_add_chain(&s, &c);
    s.objects[first].rigid.type = RB_PASSIVE; // the upper link held still
    s.objects[first].rigid.enabled = false;
    rt_goto(&s, 48);
    vec3 a = mat4_mul_point(object_matrix(&s.objects[first]), v3(0, 0, 0)), b = mat4_mul_point(object_matrix(&s.objects[first + 1]), v3(0, 0, 0));
    if (getenv("TLENDER_RB_VERBOSE")) for (int f = 2; f <= 48; f += 2) { rt_goto(&s, f); vec3 pa = mat4_mul_point(object_matrix(&s.objects[first]), v3(0, 0, 0)), pb = mat4_mul_point(object_matrix(&s.objects[first + 1]), v3(0, 0, 0)); printf("      f %d: %.3f (%.3f %.3f %.3f)\n", f, v3_len(v3_sub(pa, pb)), pb.x, pb.y, pb.z); }
    if (getenv("TLENDER_RB_VERBOSE")) printf("      dois elos: de cima %.3f %.3f %.3f, de baixo %.3f %.3f %.3f\n", a.x, a.y, a.z, b.x, b.y, b.z);
    CHECK(v3_len(v3_sub(a, b)) < 0.3f, "dois elos encaixados: o de baixo fica pendurado no de cima (%.3f m)", v3_len(v3_sub(a, b)));
    scene_clear(&s);
}

static void test_rigid_chains(void) {
    test_rigid_two_links();
    for (int mode = 0; mode < 2; mode++) {
        Scene s;
        rb_scene(&s);
        int mesh = -1;
        (void)mesh;
        int anchor = rb_cube(&s, v3(0, 0, 6), 0.3f, v3(1, 1, 1), v3(0, 0, 0));
        rb_on(&s, anchor, RB_PASSIVE, RB_SHAPE_BOX);
        RigidChainSettings c;
        rigid_chain_defaults(&c);
        c.from = v3(0, 0, 6);
        c.to = v3(3, 0, 6); // horizontal: it swings down
        c.links = 16;
        c.anchor_a = anchor;
        c.interlocked = mode == 0;
        if (getenv("TLENDER_RB_SUB")) s.rigid.substeps = atoi(getenv("TLENDER_RB_SUB"));
        int first = rigid_ops_add_chain(&s, &c);
        CHECK(first >= 0 && s.object_count == 17, "corrente %s: 16 elos", mode == 0 ? "de elos encaixados" : "com juntas");
        double t0 = tl_time_seconds();
        if (getenv("TLENDER_RB_VERBOSE"))
            for (int f = 1; f <= 72; f++) {
                rt_goto(&s, f);
                float g2 = 0.0f;
                int at = -1;
                for (int i = first; i + 1 < s.object_count; i++) {
                    vec3 a = mat4_mul_point(object_matrix(&s.objects[i]), v3(0, 0, 0)), b = mat4_mul_point(object_matrix(&s.objects[i + 1]), v3(0, 0, 0));
                    if (v3_len(v3_sub(a, b)) > g2) g2 = v3_len(v3_sub(a, b)), at = i - first;
                }
                vec3 a0 = mat4_mul_point(object_matrix(&s.objects[first]), v3(0, 0, 0));
                printf("      f %d: maior distância %.3f entre %d e %d; primeiro elo em %.3f %.3f %.3f\n", f, g2, at, at + 1, a0.x, a0.y, a0.z);
                if (f >= 8 && at >= 0) {
                    vec3 cp[16], cn[16];
                    float cs[16];
                    int nn = rigid_debug_pair(&s, first + at, first + at + 1, cp, cn, cs, 16);
                    for (int q = 0; q < nn; q++)
                        printf("         ponto %.3f %.3f %.3f normal %.2f %.2f %.2f sep %.4f\n", cp[q].x, cp[q].y, cp[q].z, cn[q].x, cn[q].y, cn[q].z, cs[q]);
                }
                if (g2 > 0.5f) break;
            }
        rt_goto(&s, 72);
        double ms = (tl_time_seconds() - t0) * 1000.0 / 71.0;
        float gap = 0.0f, lowest = 1e9f;
        for (int i = first; i + 1 < s.object_count; i++) {
            vec3 a = mat4_mul_point(object_matrix(&s.objects[i]), v3(0, 0, 0)), b = mat4_mul_point(object_matrix(&s.objects[i + 1]), v3(0, 0, 0));
            gap = rb_maxf(gap, v3_len(v3_sub(a, b)));
            lowest = rb_minf(lowest, b.z);
        }
        vec3 last = mat4_mul_point(object_matrix(&s.objects[s.object_count - 1]), v3(0, 0, 0));
        printf("   corrente %s: maior distância entre elos %.3f m, ponta em %.2f %.2f %.2f, %.2f ms/quadro\n", mode == 0 ? "encaixada" : "com juntas", gap,
               last.x, last.y, last.z, ms);
        CHECK(rt_finite_scene(&s) && gap < 0.45f && last.z < 4.0f && last.z > -1.0f,
              "corrente %s: cai pendurada sem se soltar (distância %.3f, ponta z %.2f)", mode == 0 ? "encaixada" : "com juntas", gap, last.z);
        scene_clear(&s);
    }
}

// --- Chain measures (the "linked correctly" of a chain of interlocked links) -----------------------------------------
// A link's centre line (rigid_chain_link_mesh): a stadium in its local XZ plane, half length a along Z, half width b.
typedef struct ChainGeo {
    float a, b, r, st, pitch;
} ChainGeo;

static ChainGeo chain_geo(const RigidChainSettings* c) {
    ChainGeo g;
    float L = c->link_length, t = fminf(fmaxf(c->thickness, 0.002f), 0.45f * L), w = 0.62f * L;
    g.r = 0.5f * t;
    g.a = 0.5f * (L - t);
    g.b = fmaxf(0.5f * (w - t), g.r);
    if (g.a < g.b) g.a = g.b;
    g.st = g.a - g.b;
    g.pitch = fmaxf(2.0f * g.a - 2.0f * g.r, 0.25f * L);
    return g;
}

// 32 points of the centre line in the link's space
static void chain_centre_line(const ChainGeo* g, vec3* out) {
    for (int k = 0; k < 32; k++) {
        float th = 2.0f * TL_PI * ((float)k + 0.5f) / 32.0f, dx = sinf(th), dz = cosf(th);
        float t = fabsf(dx) > 1e-6f ? g->b / fabsf(dx) : 1e9f;
        if (!(t * fabsf(dz) <= g->st)) {
            float cz = dz >= 0.0f ? g->st : -g->st, dc = dz * cz;
            t = dc + sqrtf(fmaxf(dc * dc - cz * cz + g->b * g->b, 0.0f));
        }
        out[k] = v3(t * dx, 0.0f, t * dz);
    }
}

static float stadium_dist(const ChainGeo* g, float x, float z) { // to the centre line's segment (inside: < b)
    float cz = fmaxf(-g->st, fminf(g->st, z));
    return sqrtf(x * x + (z - cz) * (z - cz));
}

static mat4 link_world(const Scene* s, int o) {
    mat4 m = object_matrix(&s->objects[o]);
    for (int c = 0; c < 3; c++) { // without the scale (the links are not scaled)
        vec3 col = v3_norm(v3(m.m[c * 4], m.m[c * 4 + 1], m.m[c * 4 + 2]));
        m.m[c * 4] = col.x, m.m[c * 4 + 1] = col.y, m.m[c * 4 + 2] = col.z;
    }
    return m;
}

// Loop B (world points) through the disk of loop A (frame ma): the crossings of A's plane inside its centre line.
// Odd: the two loops are linked (Gauss's linking number through a spanning disk).
static int chain_crossings(const ChainGeo* g, mat4 ma, const vec3* bw) {
    mat4 inv;
    if (!mat4_inverse(ma, &inv)) return 0;
    vec3 lp[32];
    for (int k = 0; k < 32; k++) lp[k] = mat4_mul_point(inv, bw[k]);
    int n = 0;
    for (int k = 0; k < 32; k++) {
        vec3 p = lp[k], q = lp[(k + 1) % 32];
        if ((p.y < 0.0f) == (q.y < 0.0f)) continue;
        float t = p.y / (p.y - q.y);
        float x = p.x + (q.x - p.x) * t, z = p.z + (q.z - p.z) * t;
        if (stadium_dist(g, x, z) < g->b) n++;
    }
    return n;
}

static float seg_seg_dist(vec3 p1, vec3 q1, vec3 p2, vec3 q2) {
    vec3 d1 = v3_sub(q1, p1), d2 = v3_sub(q2, p2), r = v3_sub(p1, p2);
    float a = v3_dot(d1, d1), e = v3_dot(d2, d2), f = v3_dot(d2, r), c = v3_dot(d1, r), b = v3_dot(d1, d2);
    float den = a * e - b * b, s = den > 1e-12f ? fmaxf(0.0f, fminf(1.0f, (b * f - c * e) / den)) : 0.0f;
    float t = e > 1e-12f ? (b * s + f) / e : 0.0f;
    if (t < 0.0f) t = 0.0f, s = a > 1e-12f ? fmaxf(0.0f, fminf(1.0f, -c / a)) : 0.0f;
    else if (t > 1.0f) t = 1.0f, s = a > 1e-12f ? fmaxf(0.0f, fminf(1.0f, (b - c) / a)) : 0.0f;
    return v3_len(v3_sub(v3_add(p1, v3_scale(d1, s)), v3_add(p2, v3_scale(d2, t))));
}

typedef struct ChainStats {
    int unlinked;      // consecutive pairs not linked
    float max_gap;     // largest centre distance / pitch
    float min_wire;    // smallest distance between the wires of a pair / wire diameter (< 1: interpenetrating)
    float max_cos;     // largest |cos| between the ring planes of a pair (0: perpendicular)
    float mean_cos;
    float min_z;       // lowest link centre
} ChainStats;

static ChainStats chain_stats(const Scene* s, const ChainGeo* g, int first, int count) {
    ChainStats st;
    memset(&st, 0, sizeof st);
    st.min_wire = 1e9f;
    st.min_z = 1e9f;
    vec3 loc[32];
    chain_centre_line(g, loc);
    for (int i = 0; i < count; i++) {
        mat4 ma = link_world(s, first + i);
        st.min_z = fminf(st.min_z, ma.m[14]);
        if (i + 1 >= count) break;
        mat4 mb = link_world(s, first + i + 1);
        vec3 aw[32], bw[32];
        for (int k = 0; k < 32; k++) aw[k] = mat4_mul_point(ma, loc[k]), bw[k] = mat4_mul_point(mb, loc[k]);
        int ca = chain_crossings(g, ma, bw), cb = chain_crossings(g, mb, aw);
        if (!(ca & 1) || !(cb & 1)) st.unlinked++;
        float gap = v3_len(v3_sub(v3(ma.m[12], ma.m[13], ma.m[14]), v3(mb.m[12], mb.m[13], mb.m[14]))) / g->pitch;
        st.max_gap = fmaxf(st.max_gap, gap);
        float wd = 1e9f;
        for (int k = 0; k < 32; k++)
            for (int q = 0; q < 32; q++) wd = fminf(wd, seg_seg_dist(aw[k], aw[(k + 1) % 32], bw[q], bw[(q + 1) % 32]));
        st.min_wire = fminf(st.min_wire, wd / (2.0f * g->r));
        if (getenv("TLENDER_RB_PAIRS") && wd / (2.0f * g->r) < 0.8f) {
            mat4 inv;
            mat4_inverse(ma, &inv);
            mat4 rel = mat4_mul(inv, mb);
            printf("         par %d: fio %.2f, centro de B em A (%.4f %.4f %.4f), X de B (%.2f %.2f %.2f), Z de B (%.2f %.2f %.2f)\n", i,
                   wd / (2.0f * g->r), rel.m[12], rel.m[13], rel.m[14], rel.m[0], rel.m[1], rel.m[2], rel.m[8], rel.m[9], rel.m[10]);
        }
        float c = fabsf(ma.m[4] * mb.m[4] + ma.m[5] * mb.m[5] + ma.m[6] * mb.m[6]); // the ring normals (local Y)
        st.max_cos = fmaxf(st.max_cos, c);
        st.mean_cos += c / (float)(count - 1);
    }
    return st;
}

// The angular speed (rad/s) of each link between two poses dt apart: the largest and the mean
static void chain_spin(const mat4* before, const Scene* s, int first, int count, float dt, float* max_w, float* mean_w) {
    *max_w = *mean_w = 0.0f;
    for (int i = 0; i < count; i++) {
        mat4 b = link_world(s, first + i), a = before[i];
        // R_rel = B A^T: its angle
        float tr = 0.0f;
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) tr += b.m[c * 4 + r] * a.m[c * 4 + r];
        float ang = acosf(fmaxf(-1.0f, fminf(1.0f, 0.5f * (tr - 1.0f))));
        if (getenv("TLENDER_RB_SPIN") && ang / dt > 0.3f) printf("         elo %d gira %.2f rad/s\n", i, ang / dt);
        *max_w = fmaxf(*max_w, ang / dt);
        *mean_w += ang / dt / (float)count;
    }
}

// The energy of the links: kinetic (centres, from two frames) + potential (gravity), J
static double chain_energy(const vec3* prev, const Scene* s, int first, int count, float mass, float dt) {
    double e = 0.0;
    for (int i = 0; i < count; i++) {
        mat4 m = object_matrix(&s->objects[first + i]);
        vec3 p = v3(m.m[12], m.m[13], m.m[14]), v = v3_scale(v3_sub(p, prev[i]), 1.0f / dt);
        e += 0.5 * mass * v3_dot(v, v) + mass * 9.81 * p.z;
    }
    return e;
}

static void chain_positions(const Scene* s, int first, int count, vec3* out, mat4* rot) {
    for (int i = 0; i < count; i++) {
        mat4 m = link_world(s, first + i);
        out[i] = v3(m.m[12], m.m[13], m.m[14]);
        if (rot) rot[i] = m;
    }
}

typedef struct ChainRun {
    ChainStats worst; // over the frames
    int unlinked_frames;
    float settled_max_w, settled_mean_w; // the last second
    double e0, e_max;  // energy at the start and the largest after (J)
    float ms;
} ChainRun;

static ChainRun chain_run(Scene* s, const ChainGeo* g, int first, int count, int frames, float mass, bool verbose) {
    ChainRun r;
    memset(&r, 0, sizeof r);
    r.worst.min_wire = 1e9f;
    r.worst.min_z = 1e9f;
    vec3* prev = malloc(sizeof *prev * (size_t)count);
    mat4* rot = malloc(sizeof *rot * (size_t)count);
    float dt = 1.0f / s->fps;
    rt_goto(s, s->rigid.frame_start);
    chain_positions(s, first, count, prev, rot);
    r.e0 = chain_energy(prev, s, first, count, mass, dt);
    r.e_max = r.e0;
    double t0 = tl_time_seconds();
    for (int f = s->rigid.frame_start + 1; f <= s->rigid.frame_start + frames; f++) {
        rt_goto(s, f);
        ChainStats st = chain_stats(s, g, first, count);
        double e = chain_energy(prev, s, first, count, mass, dt);
        r.e_max = fmax(r.e_max, e);
        float mw, aw;
        chain_spin(rot, s, first, count, dt, &mw, &aw);
        if (f > s->rigid.frame_start + frames - (int)s->fps) {
            r.settled_max_w = fmaxf(r.settled_max_w, mw);
            r.settled_mean_w = fmaxf(r.settled_mean_w, aw);
        }
        if (st.unlinked) r.unlinked_frames++;
        r.worst.unlinked = st.unlinked > r.worst.unlinked ? st.unlinked : r.worst.unlinked;
        r.worst.max_gap = fmaxf(r.worst.max_gap, st.max_gap);
        r.worst.min_wire = fminf(r.worst.min_wire, st.min_wire);
        r.worst.max_cos = fmaxf(r.worst.max_cos, st.max_cos);
        r.worst.mean_cos = fmaxf(r.worst.mean_cos, st.mean_cos);
        r.worst.min_z = fminf(r.worst.min_z, st.min_z);
        if (verbose)
            printf("      f %3d: soltos %d, maior distância %.3f passos, fio %.2f, cos máx %.2f (médio %.2f), giro máx %.1f médio %.2f rad/s, E %.2f J\n",
                   f, st.unlinked, st.max_gap, st.min_wire, st.max_cos, st.mean_cos, mw, aw, e);
        chain_positions(s, first, count, prev, rot);
    }
    r.ms = (float)((tl_time_seconds() - t0) * 1000.0 / frames);
    free(prev);
    free(rot);
    return r;
}

// Catenary sag of a chain of length L hanging between two points `span` apart at the same height
static float catenary_sag(float span, float L) {
    float lo = 1e-3f, hi = 1e4f; // 2 a sinh(span / 2a) = L, decreasing in a
    for (int it = 0; it < 200; it++) {
        float a = 0.5f * (lo + hi);
        if (2.0f * a * sinhf(span / (2.0f * a)) > L) lo = a;
        else hi = a;
    }
    float a = 0.5f * (lo + hi);
    return a * (coshf(span / (2.0f * a)) - 1.0f);
}

// The links of a chain made by rigid_ops_add_chain (the objects after `first` named ChainLink)
static int chain_count_links(const Scene* s, int first) {
    int count = 0;
    while (first >= 0 && first + count < s->object_count && strncmp(s->objects[first + count].name, "ChainLink", 9) == 0) count++;
    return count;
}

static void chain_report(const char* name, int count, const ChainRun* r) {
    printf("   %s: %d elos, soltos %d (%d quadros), maior distância %.3f passos, fio %.2f, cos máx %.2f, giro no fim %.2f rad/s (médio "
           "%.2f), E %.2f -> máx %.2f J, %.2f ms/quadro\n",
           name, count, r->worst.unlinked, r->unlinked_frames, r->worst.max_gap, r->worst.min_wire, r->worst.max_cos, r->settled_max_w,
           r->settled_mean_w, r->e0, r->e_max, r->ms);
}

// The checks every interlocked chain passes: linked in every frame, no pulling apart, no wires through each other
// (a bend of the joint at the hook overlaps the wires a little: up to 0.45 of their thickness), the planes of the
// links at 90 degrees within the twist limit, no energy from nowhere.
static void chain_checks(const char* name, int count, int want, const ChainRun* r, float max_cos) {
    CHECK(count == want && r->unlinked_frames == 0, "%s: os elos continuam encaixados em todos os quadros (%d elos)", name, count);
    CHECK(r->worst.max_gap < 1.06f, "%s: sem se esticar (maior distância %.3f passos)", name, r->worst.max_gap);
    CHECK(r->worst.min_wire > 0.55f, "%s: um fio não atravessa o outro (menor distância %.2f do diâmetro)", name, r->worst.min_wire);
    CHECK(r->worst.max_cos < max_cos, "%s: os elos seguem alternando 90 graus (cos máx %.2f)", name, r->worst.max_cos);
    CHECK(r->e_max < r->e0 + 0.02 * fabs(r->e0) + 0.5, "%s: sem ganhar energia (%.2f -> %.2f J)", name, r->e0, r->e_max);
}

// A curve object through the points (a poly spline), for the chains and ropes along curves
static int chain_curve(Scene* s, const vec3* pts, int n) {
    int o = scene_add_curve(s, CURVE_PRIM_BEZIER, v3(0, 0, 0));
    if (o < 0) return -1;
    Curve* cu = &s->curves[s->objects[o].curve];
    while (cu->spline_count) curve_remove_spline(cu, 0);
    CurveSpline* sp = curve_add_spline(cu, CURVE_POLY);
    for (int k = 0; sp && k < n; k++) {
        CurvePoint* p = spline_add_point(sp);
        if (p) p->co = pts[k];
    }
    curve_changed(cu);
    scene_update_world(s);
    return o;
}

static void test_rigid_chain_measures(bool verbose) {
    printf("-- correntes: elos encaixados\n");
    RigidChainSettings def;
    rigid_chain_defaults(&def);
    ChainGeo g = chain_geo(&def);
    // 1. The presets Corrente pendurada (released horizontally: it swings and whips) and Corrente (hanging still)
    for (int p = RIGID_PRESET_HANGING_CHAIN; p <= RIGID_PRESET_CHAIN; p++) {
        Scene s;
        rb_scene(&s);
        int first = rigid_preset_build(&s, p, v3(0, 0, 0));
        int count = chain_count_links(&s, first);
        ChainRun r = chain_run(&s, &g, first, count, 120, def.mass, verbose);
        chain_report(rigid_preset_name(p), count, &r);
        chain_checks(rigid_preset_name(p), count, 24, &r, p == RIGID_PRESET_CHAIN ? 0.2f : 0.5f);
        if (p == RIGID_PRESET_CHAIN) {
            CHECK(r.settled_max_w < 0.2f, "%s: pendurada fica parada, sem girar sozinha (%.2f rad/s)", rigid_preset_name(p), r.settled_max_w);
            RigidInfo ri;
            rigid_info(&s, &ri);
            CHECK(ri.awake == 0, "%s: a corrente parada dorme (%d acordados)", rigid_preset_name(p), ri.awake);
        }
        scene_clear(&s);
    }
    // 2. A chain between two anchors 4 m apart, along a curve that sags: it hangs as a catenary
    {
        Scene s;
        rb_scene(&s);
        int a = rb_cube(&s, v3(-2, 0, 5), 0.3f, v3(1, 1, 1), v3(0, 0, 0));
        int b = rb_cube(&s, v3(2, 0, 5), 0.3f, v3(1, 1, 1), v3(0, 0, 0));
        rb_on(&s, a, RB_PASSIVE, RB_SHAPE_BOX);
        rb_on(&s, b, RB_PASSIVE, RB_SHAPE_BOX);
        vec3 pts[33];
        for (int k = 0; k < 33; k++) {
            float x = -2.0f + 4.0f * (float)k / 32.0f;
            pts[k] = v3(x, 0, 5.0f - 1.2f * (1.0f - x * x / 4.0f));
        }
        int cv = chain_curve(&s, pts, 33);
        RigidChainSettings c = def;
        c.curve = cv;
        c.anchor_a = a;
        c.anchor_b = b;
        c.pin_end = true;
        int first = rigid_ops_add_chain(&s, &c);
        int count = chain_count_links(&s, first);
        // the pins' points: the span, and the chain's pulled length between them
        vec3 p0 = v3(0, 0, 0), p1 = v3(0, 0, 0);
        for (int k = 0; k < s.rigid.constraint_count; k++) {
            const RigidConstraint* rc = &s.rigid.constraints[k];
            if (rc->object1 == a) p0 = v3(rc->frame.m[12], rc->frame.m[13], rc->frame.m[14]);
            if (rc->object2 == b) p1 = v3(rc->frame.m[12], rc->frame.m[13], rc->frame.m[14]);
        }
        float span = v3_len(v3_sub(p1, p0)), length = (float)count * g.pitch;
        ChainRun r = chain_run(&s, &g, first, count, 240, def.mass, verbose);
        chain_report("catenária entre dois apoios", count, &r);
        chain_checks("catenária entre dois apoios", count, count, &r, 0.3f);
        // the sag: the lowest link centre below the pins (the chain's middle) against the catenary of that length
        float zmin = 1e9f;
        for (int i = 0; i < count; i++) zmin = fminf(zmin, link_world(&s, first + i).m[14]);
        float sag = 0.5f * (p0.z + p1.z) - zmin, want = catenary_sag(span, length);
        printf("      vão %.3f m, comprimento %.3f m: flecha %.3f m (catenária %.3f m)\n", span, length, sag, want);
        CHECK(fabsf(sag - want) < 0.06f * want, "catenária: a flecha da corrente parada é a da catenária (%.3f m, esperado %.3f)", sag, want);
        CHECK(r.settled_max_w < 0.2f, "catenária: parada no fim (%.2f rad/s)", r.settled_max_w);
        scene_clear(&s);
    }
    // 3. Between two selected objects, taut (the menu's Corrente between two objects), a weight of 5 kg at the end
    {
        Scene s;
        rb_scene(&s);
        int a = rb_cube(&s, v3(0, 0, 4), 0.3f, v3(1, 1, 1), v3(0, 0, 0));
        int b = rb_cube(&s, v3(2.5f, 0, 2.5f), 0.4f, v3(1, 1, 1), v3(0, 0, 0));
        rb_on(&s, a, RB_PASSIVE, RB_SHAPE_BOX);
        rb_on(&s, b, RB_ACTIVE, RB_SHAPE_BOX);
        s.objects[b].rigid.mass = 5.0f;
        RigidChainSettings c = def;
        c.from = v3(0, 0, 4);
        c.to = v3(2.5f, 0, 2.5f);
        c.anchor_a = a;
        c.anchor_b = b;
        c.pin_end = true;
        int first = rigid_ops_add_chain(&s, &c);
        int count = chain_count_links(&s, first);
        ChainRun r = chain_run(&s, &g, first, count, 144, def.mass, verbose);
        chain_report("corrente entre dois objetos (peso de 5 kg)", count, &r);
        chain_checks("corrente entre dois objetos", count, count, &r, 0.5f);
        mat4 mb = object_matrix(&s.objects[b]);
        CHECK(isfinite(mb.m[14]) && mb.m[14] < 2.5f, "corrente entre dois objetos: o peso balança pendurado (z %.2f)", mb.m[14]);
        scene_clear(&s);
    }
    // 4. Demolição: the wrecking ball's chain (400 kg on links of 2 kg)
    {
        Scene s;
        rb_scene(&s);
        rigid_preset_build(&s, RIGID_PRESET_DEMOLITION, v3(0, 0, 0));
        int ball = -1, arm = -1, first = -1;
        for (int i = 0; i < s.object_count; i++) {
            if (strcmp(s.objects[i].name, "WreckingBall") == 0) ball = i;
            if (strcmp(s.objects[i].name, "CraneArm") == 0) arm = i;
            if (first < 0 && strncmp(s.objects[i].name, "ChainLink", 9) == 0) first = i;
        }
        int count = chain_count_links(&s, first);
        RigidChainSettings c;
        rigid_chain_defaults(&c);
        c.link_length = 0.5f;
        c.thickness = 0.08f;
        ChainGeo dg = chain_geo(&c);
        vec3 pivot = mat4_mul_point(object_matrix(&s.objects[arm]), v3(0, 0, 0));
        float rope = v3_len(v3_sub(mat4_mul_point(object_matrix(&s.objects[ball]), v3(0, 0, 0)), pivot));
        float far = 0.0f;
        ChainRun r = chain_run(&s, &dg, first, count, 96, 2.0f, verbose);
        chain_report("Demolição (a corrente da bola)", count, &r);
        for (int f = 2; f <= 96; f++) {
            rt_goto(&s, f);
            far = fmaxf(far, v3_len(v3_sub(mat4_mul_point(object_matrix(&s.objects[ball]), v3(0, 0, 0)), pivot)));
        }
        printf("      bola a %.3f m do braço no começo, no máximo %.3f m (%+.1f%%)\n", rope, far, 100.0f * (far / rope - 1.0f));
        CHECK(count > 10 && r.unlinked_frames == 0 && r.worst.max_gap < 1.06f, "Demolição: a corrente segura a bola sem se soltar (%.3f passos)",
              r.worst.max_gap);
        CHECK(far < rope * 1.03f, "Demolição: a corrente da bola de 400 kg estica menos de 3%% (%.1f%%)", 100.0f * (far / rope - 1.0f));
        CHECK(r.worst.max_cos < 0.5f, "Demolição: os elos seguem alternando 90 graus (cos máx %.2f)", r.worst.max_cos);
        scene_clear(&s);
    }
}

static void test_rigid_presets(void) {
    for (int p = 0; p < RIGID_PRESET_COUNT; p++) {
        Scene s;
        rb_scene(&s);
        int r = rigid_preset_build(&s, p, v3(0, 0, 0));
        double t0 = tl_time_seconds();
        int frames = p == RIGID_PRESET_DOMINOES ? 240 : 96;
        rt_goto(&s, frames);
        double ms = (tl_time_seconds() - t0) * 1000.0 / (double)(frames - 1);
        RigidInfo info;
        rigid_info(&s, &info);
        printf("   predefinição %s: %d corpos, %.2f ms/quadro\n", rigid_preset_name(p), info.bodies, ms);
        CHECK(r >= 0 && info.bodies > 3 && rt_finite_scene(&s), "predefinição %s simula 4 s", rigid_preset_name(p));
        if (p == RIGID_PRESET_DOMINOES) {
            // The last domino fell (its Z axis far from vertical)
            if (getenv("TLENDER_RB_VERBOSE"))
                for (int i = 0; i < s.object_count; i++)
                    if (strncmp(s.objects[i].name, "Domino", 6) == 0) {
                        mat4 mm = object_matrix(&s.objects[i]);
                        printf("      %s z %.2f pos %.2f %.2f %.2f\n", s.objects[i].name, v3_norm(v3(mm.m[8], mm.m[9], mm.m[10])).z, mm.m[12], mm.m[13], mm.m[14]);
                    }
            int last = -1;
            for (int i = 0; i < s.object_count; i++)
                if (strncmp(s.objects[i].name, "Domino", 6) == 0) last = i;
            mat4 m = object_matrix(&s.objects[last]);
            vec3 z = v3_norm(v3(m.m[8], m.m[9], m.m[10]));
            CHECK(z.z < 0.6f, "dominós: o último também cai (eixo Z %.2f)", z.z);
        }
        scene_clear(&s);
    }
}


// --- .blend: tests/data/rigid/blend/vNNN.{blend,txt} from tools/rigid_blend_ref.py ------------------------------------
// The value of key in a "k=v;k=v" list ("" when missing).
static bool kv_get(const char* list, const char* key, char* out, size_t cap) {
    size_t kl = strlen(key);
    for (const char* q = list; q && *q;) {
        const char* end = strchr(q, ';');
        size_t len = end ? (size_t)(end - q) : strlen(q);
        if (len > kl && strncmp(q, key, kl) == 0 && q[kl] == '=') {
            size_t n = len - kl - 1 < cap - 1 ? len - kl - 1 : cap - 1;
            memcpy(out, q + kl + 1, n);
            out[n] = 0;
            return true;
        }
        q = end ? end + 1 : NULL;
    }
    out[0] = 0;
    return false;
}

static int obj_named(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// Every key of ref against got: numbers within tol, object keys (object1/object2) by name. Returns the mismatches.
static int kv_compare(const Scene* s, const char* ref, const char* got, const char* what, float tol) {
    int bad = 0;
    for (const char* q = ref; q && *q;) {
        const char* end = strchr(q, ';');
        char tok[128];
        size_t len = end ? (size_t)(end - q) : strlen(q);
        if (len >= sizeof tok) len = sizeof tok - 1;
        memcpy(tok, q, len);
        tok[len] = 0;
        q = end ? end + 1 : NULL;
        char* eq = strchr(tok, '=');
        if (!eq) continue;
        *eq = 0;
        char v[128];
        if (!kv_get(got, tok, v, sizeof v)) {
            CHECK(false, "%s: %s ausente", what, tok);
            bad++;
            continue;
        }
        bool ok;
        if (strcmp(tok, "object1") == 0 || strcmp(tok, "object2") == 0) {
            int o = atoi(v);
            const char* name = o >= 0 && o < s->object_count ? s->objects[o].name : "-";
            ok = strcmp(name, eq + 1) == 0;
            if (!ok) snprintf(v, sizeof v, "%s", name);
        } else
            ok = fabs(atof(v) - atof(eq + 1)) <= tol * (1.0 + fabs(atof(eq + 1)));
        if (!ok) {
            CHECK(false, "%s: %s = %s (Blender %s)", what, tok, v, eq + 1);
            bad++;
        }
    }
    return bad;
}

// The bodies, constraints and world of s against the lines of a reference (and the Drop cube simulated when sim).
static int rigid_blend_compare(Scene* s, const char* txt, const char* tag, bool sim) {
    FILE* f = fopen(txt, "rb");
    if (!f) {
        CHECK(false, "%s: %s", tag, txt);
        return 1;
    }
    static char line[8192], got[8192];
    char what[160];
    int bad = 0, lines = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char kind[16], name[96];
        int off = 0;
        if (sscanf(line, "%15s %95s %n", kind, name, &off) < 2) continue;
        const char* rest = line + off;
        lines++;
        if (strcmp(kind, "world") == 0) {
            rigid_world_params(&s->rigid, got, sizeof got);
            snprintf(what, sizeof what, "%s mundo", tag);
            bad += kv_compare(s, line + 6, got, what, 1e-5f);
            continue;
        }
        int o = obj_named(s, name);
        if (o < 0) {
            CHECK(false, "%s: objeto %s", tag, name);
            bad++;
            continue;
        }
        if (strcmp(kind, "body") == 0) {
            rigid_body_params(&s->objects[o].rigid, got, sizeof got);
            snprintf(what, sizeof what, "%s corpo %s", tag, name);
            bad += kv_compare(s, rest, got, what, 1e-5f);
        } else if (strcmp(kind, "con") == 0) {
            int k = rigid_constraint_of_owner(s, o);
            if (k < 0) {
                CHECK(false, "%s: restrição de %s", tag, name);
                bad++;
                continue;
            }
            rigid_constraint_params(&s->rigid.constraints[k], got, sizeof got);
            snprintf(what, sizeof what, "%s restrição %s", tag, name);
            bad += kv_compare(s, rest, got, what, 1e-5f);
        } else if (strcmp(kind, "pos") == 0 && sim) {
            int fr;
            float x, y, z;
            if (sscanf(rest, "%d %f %f %f", &fr, &x, &y, &z) != 4) continue;
            rt_goto(s, fr);
            mat4 m = object_matrix(&s->objects[o]);
            // Free fall within a few mm (7 Bullet substeps against 2 x 4 here); resting on the mesh ground within its margin
            float tol = fr <= 20 ? 0.01f : 0.03f;
            CHECK(fabsf(m.m[14] - z) < tol, "%s: Drop no quadro %d z = %.4f (Blender %.4f)", tag, fr, m.m[14], z);
            printf("   %s: Drop quadro %d z %.4f (Blender %.4f)\n", tag, fr, m.m[14], z);
        }
    }
    fclose(f);
    CHECK(lines > 10, "%s: linhas da referência (%d)", tag, lines);
    return bad;
}

static void test_rigid_blend(void) {
    static const int versions[] = { 400, 402, 405, 500, 501, 503 };
    static Scene s, back;
    char path[512], txt[512];
    for (int v = 0; v < 6; v++) {
        snprintf(path, sizeof path, "%s/tests/data/rigid/blend/v%d.blend", TLENDER_SOURCE_DIR, versions[v]);
        snprintf(txt, sizeof txt, "%s/tests/data/rigid/blend/v%d.txt", TLENDER_SOURCE_DIR, versions[v]);
        scene_init_empty(&s);
        BlendImportOptions io;
        blend_import_options_default(&io);
        io.append = false;
        BlendImport imp;
        char err[256] = "", tag[32];
        bool ok = blend_import_file(&s, path, &io, &imp, err, sizeof err);
        snprintf(tag, sizeof tag, ".blend %d", versions[v]);
        CHECK(ok, "%s: importar: %s", tag, err);
        if (!ok) continue;
        CHECK(imp.rigid_bodies == 9 && imp.rigid_constraints == 8, "%s: %d corpos, %d restrições", tag, imp.rigid_bodies,
              imp.rigid_constraints);
        blend_import_free(&imp);
        int bad = rigid_blend_compare(&s, txt, tag, versions[v] == 501);
        CHECK(bad == 0, "%s: %d diferença(s) contra o Blender", tag, bad);
        if (versions[v] != 501) {
            scene_clear(&s);
            continue;
        }
        // Export from the 5.1 import to every target and read back: the same settings
        const char* keep = getenv("TLENDER_RIGID_KEEP");
        for (int t = 0; t < blend_export_target_count(); t++) {
            const BlendTarget* bt = blend_export_target(t);
            char out[512];
            if (keep) snprintf(out, sizeof out, "%s/rigid_%d.blend", keep, bt->version);
            else snprintf(out, sizeof out, "tlender_test_rigid_%d.blend", bt->version);
            BlendExportOptions eo;
            blend_export_options_default(&eo);
            eo.target_version = bt->version;
            BlendExportReport rep;
            ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
            snprintf(tag, sizeof tag, "exportar %d", bt->version);
            CHECK(ok, "%s: %s", tag, err);
            if (!ok) continue;
            CHECK(rep.rigid_bodies == 9 && rep.rigid_constraints == 8, "%s: %d corpos, %d restrições", tag, rep.rigid_bodies,
                  rep.rigid_constraints);
            scene_init_empty(&back);
            ok = blend_import_file(&back, out, &io, &imp, err, sizeof err);
            CHECK(ok, "%s: ler de volta: %s", tag, err);
            if (!keep) tl_remove_file(out);
            if (!ok) continue;
            blend_import_free(&imp);
            bad = rigid_blend_compare(&back, txt, tag, false);
            CHECK(bad == 0, "%s: %d diferença(s) na volta", tag, bad);
            scene_clear(&back);
        }
        scene_clear(&s);
    }
    // Constraints without an owner (a chain's joints) go as hidden helper empties and come back owned by them
    rb_scene(&s);
    rigid_preset_build(&s, RIGID_PRESET_DEMOLITION, v3(0, 0, 0));
    int bodies = rigid_body_count(&s), cons = s.rigid.constraint_count;
    const char* keep = getenv("TLENDER_RIGID_KEEP");
    char out[512], err[256] = "";
    if (keep) snprintf(out, sizeof out, "%s/rigid_demolition.blend", keep);
    else snprintf(out, sizeof out, "tlender_test_rigid_demolition.blend");
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    BlendExportReport rep;
    bool ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
    CHECK(ok && rep.rigid_bodies == bodies && rep.rigid_constraints == cons, "demolição exportada: %d/%d corpos, %d/%d restrições (%s)",
          rep.rigid_bodies, bodies, rep.rigid_constraints, cons, err);
    scene_init_empty(&back);
    BlendImportOptions io;
    blend_import_options_default(&io);
    io.append = false;
    BlendImport imp;
    ok = ok && blend_import_file(&back, out, &io, &imp, err, sizeof err);
    if (!keep) tl_remove_file(out);
    CHECK(ok && rigid_body_count(&back) == bodies && back.rigid.constraint_count == cons,
          "demolição lida de volta: %d corpos, %d restrições", rigid_body_count(&back), back.rigid.constraint_count);
    if (ok) {
        blend_import_free(&imp);
        // The same simulation: the wrecking ball where it was after 30 frames
        int ball = obj_named(&s, "WreckingBall"), ball2 = obj_named(&back, "WreckingBall");
        CHECK(ball >= 0 && ball2 >= 0, "demolição: a bola");
        if (ball >= 0 && ball2 >= 0) {
            for (int f = s.rigid.frame_start; f <= 30; f++) {
                rt_goto(&s, f);
                rt_goto(&back, f);
            }
            mat4 a = object_matrix(&s.objects[ball]), b = object_matrix(&back.objects[ball2]);
            float d = sqrtf((a.m[12] - b.m[12]) * (a.m[12] - b.m[12]) + (a.m[13] - b.m[13]) * (a.m[13] - b.m[13]) +
                            (a.m[14] - b.m[14]) * (a.m[14] - b.m[14]));
            CHECK(d < 1e-3f, "demolição lida de volta: a bola no mesmo lugar no quadro 30 (%.5f m)", d);
            printf("   demolição pelo .blend: bola a %.5f m da original no quadro 30, em %.3f %.3f %.3f\n", d, a.m[12], a.m[13],
                   a.m[14]);
        }
    }
    scene_clear(&back);
    scene_clear(&s);
}

// Two-way coupling (rigid_body_add_force) and what the destruction changes between steps (fisica-destruicao.md).
static void test_rigid_coupling(void) {
    // A constant force on a free body (no gravity, no damping): v = F/m t, the force of frame f acting in step f + 1
    static Scene s;
    rb_scene(&s);
    s.use_gravity = false;
    int c = rb_cube(&s, v3(0, 0, 5), 1.0f, v3(1, 1, 1), v3(0, 0, 0));
    RigidBodySettings* rb = rb_on(&s, c, RB_ACTIVE, RB_SHAPE_BOX);
    rb->mass = 2.0f;
    rb->linear_damping = rb->angular_damping = 0.0f;
    rb->use_deactivation = false;
    int b = rb_cube(&s, v3(5, 0, 5), 1.0f, v3(1, 1, 1), v3(0, 0, 0)); // the same, pushed off its centre
    RigidBodySettings* rb2 = rb_on(&s, b, RB_ACTIVE, RB_SHAPE_BOX);
    rb2->mass = 2.0f;
    rb2->linear_damping = rb2->angular_damping = 0.0f;
    rb2->use_deactivation = false;
    int f0 = s.rigid.frame_start, n = 24;
    vec3 F = v3(10, 0, 0);
    for (int f = f0; f <= f0 + n; f++) {
        rt_goto(&s, f);
        mat4 m = object_matrix(&s.objects[c]), m2 = object_matrix(&s.objects[b]);
        rigid_body_add_force(&s, c, F, v3(m.m[12], m.m[13], m.m[14]));
        rigid_body_add_force(&s, b, F, v3(m2.m[12], m2.m[13], m2.m[14] + 0.5f));
    }
    vec3 v, w, v2, w2;
    bool ok = rigid_body_velocity(&s, c, &v, &w) && rigid_body_velocity(&s, b, &v2, &w2);
    float expect = F.x / 2.0f * (float)n / s.fps; // n steps with the force
    printf("   força constante: v %.4f m/s (F/m t = %.4f), giro pelo ponto deslocado %.3f rad/s em Y\n", v.x, expect, w2.y);
    CHECK(ok && fabsf(v.x - expect) < 1e-3f * expect && fabsf(v.y) < 1e-5f && fabsf(v.z) < 1e-5f && v3_len(w) < 1e-5f,
          "força constante: aceleração F/m (%.5f, esperado %.5f)", v.x, expect);
    // Off the centre: the same linear push and a turn about +Y (r x F = 0.5 z x 10 x)
    CHECK(ok && fabsf(v2.x - expect) < 2e-2f * expect && w2.y > 0.1f, "força fora do centro: torque (%.4f, %.4f)", v2.x, w2.y);
    // The cache keeps the steps with their forces: playing again with the same forces reads it; without them, simulates
    mat4 at = object_matrix(&s.objects[c]);
    for (int f = f0 + 10; f <= f0 + n; f++) {
        rt_goto(&s, f);
        mat4 m = object_matrix(&s.objects[c]);
        if (f < f0 + n) rigid_body_add_force(&s, c, F, v3(m.m[12], m.m[13], m.m[14]));
    }
    mat4 again = object_matrix(&s.objects[c]);
    CHECK(fabsf(at.m[12] - again.m[12]) < 1e-6f, "força: o cache guarda os passos (%.6f, %.6f)", at.m[12], again.m[12]);
    rt_goto(&s, f0 + 10);
    mat4 m10 = object_matrix(&s.objects[c]);
    rigid_body_add_force(&s, c, v3(30, 0, 0), v3(m10.m[12], m10.m[13], m10.m[14]));
    rt_goto(&s, f0 + 11); // another force this time: the cached step does not hold
    mat4 m11 = object_matrix(&s.objects[c]);
    // Semi-implicit over the 10 substeps: x += (v + a dt (n + 1) / 2n) dt
    float a11 = 30.0f / 2.0f, v10 = F.x * 10.0f / 2.0f / s.fps, dt = 1.0f / s.fps;
    float want = (v10 + a11 * dt * 11.0f / 20.0f) * dt, dx = m11.m[12] - m10.m[12];
    CHECK(fabsf(dx - want) < 1e-4f, "força: com outra força o passo é refeito (%.5f m, esperado %.5f)", dx, want);
    scene_clear(&s);

    // Destruction: a fracture piece (cluster) entering mid simulation and a glue threshold lowered keep the cache
    rb_scene(&s);
    rb_ground(&s, 0.0f);
    int anchor = rb_cube(&s, v3(0, 0, 3), 0.4f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, anchor, RB_PASSIVE, RB_SHAPE_BOX);
    int held = rb_cube(&s, v3(0.5f, 0, 3), 0.6f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, held, RB_ACTIVE, RB_SHAPE_BOX);
    RigidConstraint* glue = rb_con(&s, RBC_FIXED, anchor, held, v3(0.2f, 0, 3), v3(0, 0, 0));
    glue->breakable = true;
    glue->breaking_threshold = 1e6f;
    glue->group = (7u << 8) | 1u;
    int piece = rb_cube(&s, v3(3, 0, 2), 0.5f, v3(1, 1, 1), v3(0, 0, 0));
    rb_on(&s, piece, RB_ACTIVE, RB_SHAPE_BOX)->cluster = 7;
    s.objects[piece].rigid.type = RB_NONE; // not yet broken off
    for (int f = s.rigid.frame_start; f <= 10; f++) rt_goto(&s, f);
    RigidInfo info;
    rigid_info(&s, &info);
    int cached = info.frames_cached;
    float held_z = object_matrix(&s.objects[held]).m[14];
    // The destruction at frame 10: the piece becomes a body thrown sideways, the glue gets weak
    s.objects[piece].rigid.type = RB_ACTIVE;
    rigid_body_set_initial_velocity(&s, piece, v3(4, 0, 0), v3(0, 0, 0));
    s.rigid.constraints[0].breaking_threshold = 1e-4f;
    int broke = -1;
    for (int f = 11; f <= 24; f++) {
        rt_goto(&s, f);
        const RigidBreak* br;
        if (broke < 0 && rigid_frame_breaks(&s, &br)) broke = f;
    }
    rigid_info(&s, &info);
    float px = object_matrix(&s.objects[piece]).m[12], hz = object_matrix(&s.objects[held]).m[14];
    printf("   destruição: %d quadros guardados antes, %d depois; peça em x %.2f; cola quebrou no quadro %d, caixa em z %.2f\n",
           cached, info.frames_cached, px, broke, hz);
    CHECK(info.frames_cached >= cached + 14, "destruição: peça e cola mudadas sem recomeçar o cache (%d -> %d)", cached,
          info.frames_cached);
    CHECK(px > 3.5f && info.bodies >= 4, "destruição: a peça entra e voa com a velocidade dada (x %.2f, %d corpos)", px, info.bodies);
    CHECK(broke == 11 && hz < held_z - 0.3f, "destruição: a cola enfraquecida quebra no passo seguinte (quadro %d, z %.2f)", broke, hz);
    // The piece leaves again (merged back by the destruction): disabled, the cache stays
    s.objects[piece].rigid.type = RB_NONE;
    rt_goto(&s, 25);
    rigid_info(&s, &info);
    CHECK(info.frames_cached >= 25 - s.rigid.frame_start, "destruição: a peça sai sem recomeçar (%d quadros)", info.frames_cached);
    scene_clear(&s);
}

static void test_rigid_all(void) {
    printf("-- corpos rígidos: motor\n");
    test_rigid_engine_shapes();
    test_rigid_engine_collide();
    test_rigid_engine_dynamics();
    test_rigid_engine_joints();
    test_rigid_engine_determinism();
    printf("-- corpos rígidos: cena\n");
    test_rigid_scene_basic();
    test_rigid_scene_kinematic();
    test_rigid_blender();
    test_rigid_file();
    test_rigid_ops();
    test_rigid_chains();
    test_rigid_chain_measures(false);
    test_rigid_presets();
    test_rigid_blend();
    test_rigid_coupling();
}

// bench-rigid [corpos] [stack|loose|spheres]: frames of a pile of boxes falling into a pit (all touching), loose
// bodies falling on a floor, or spheres; ms per frame at 24 fps with the default steps (3 x 4 substeps).
static void rigid_bench(int n, const char* kind, int frames) {
    RbSettings set;
    rb_settings_defaults(&set);
    set.parallel = getenv("TLENDER_RB_SERIAL") == NULL;
    RbWorld* w = rb_world_create();
    RbShape* box = rb_shape_box(v3(0.25f, 0.25f, 0.25f));
    RbShape* ball = rb_shape_sphere(0.25f);
    RbShape* ground = rb_shape_box(v3(200, 200, 0.5f));
    RbShape* wall = rb_shape_box(v3(0.5f, 20, 20));
    RbShape* wall2 = rb_shape_box(v3(20, 0.5f, 20));
    bool loose = strcmp(kind, "loose") == 0, spheres = strcmp(kind, "spheres") == 0;
    RbBodyDesc gd = rt_desc(RBB_STATIC, ground, v3(0, 0, -0.5f), 0.0f);
    rb_body_add(w, &gd);
    int side = (int)ceilf(sqrtf((float)n / (loose ? 1.0f : 10.0f)));
    float pit = (float)side * 0.5f * 0.5f + 0.6f;
    if (!loose) {
        RbBodyDesc wd = rt_desc(RBB_STATIC, wall, v3(-pit - 0.5f, 0, 10), 0.0f);
        rb_body_add(w, &wd);
        wd.xf.p.x = pit + 0.5f;
        rb_body_add(w, &wd);
        wd = rt_desc(RBB_STATIC, wall2, v3(0, -pit - 0.5f, 10), 0.0f);
        rb_body_add(w, &wd);
        wd.xf.p.y = pit + 0.5f;
        rb_body_add(w, &wd);
    }
    for (int i = 0; i < n; i++) {
        float sp = loose ? 1.5f : 0.55f;
        int layer = i / (side * side), r = i % (side * side);
        vec3 p = v3(((float)(r % side) - 0.5f * (float)side) * sp, ((float)(r / side) - 0.5f * (float)side) * sp,
                    0.3f + (float)layer * (loose ? 2.0f : 0.6f) + (loose ? 1.0f : 0.0f));
        RbBodyDesc d = rt_desc(RBB_DYNAMIC, spheres ? ball : box, p, 1.0f);
        d.xf.q = rbq_axis_angle(v3(0.3f, 1.0f, 0.2f), 0.13f * (float)(i % 7));
        d.can_sleep = true;
        rb_body_add(w, &d);
    }
    double total = 0.0, worst = 0.0;
    RbStats acc;
    memset(&acc, 0, sizeof acc);
    for (int f = 0; f < frames; f++) {
        double t0 = tl_time_seconds();
        rb_world_step(w, &set, 1.0f / 24.0f);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        total += ms;
        worst = ms > worst ? ms : worst;
        const RbStats* st = rb_world_stats(w);
        acc.ms_broad += st->ms_broad, acc.ms_narrow += st->ms_narrow, acc.ms_solve += st->ms_solve;
        if (f % 24 == 23 || getenv("TLENDER_RB_EVERY"))
            printf("   quadro %3d: %.2f ms (broad %.2f, narrow %.2f, solve %.2f) acordados %d, contatos %d, pontos %d, cores %d (+%d), ilhas %d\n", f + 1,
                   ms, st->ms_broad, st->ms_narrow, st->ms_solve, st->awake, st->contacts, st->points, st->colors, st->overflow, st->islands);
        if ((f % 24 == 23 || getenv("TLENDER_RB_EVERY")) && getenv("TLENDER_RB_PARTS"))
            printf("      ilhas %.2f, corpos %.2f, preparar %.2f, cores %.2f, subpassos %.2f, fim %.2f, sono %.2f, eventos %.2f\n",
                   st->ms_part[0], st->ms_part[1], st->ms_part[2], st->ms_part[3], st->ms_part[4], st->ms_part[5], st->ms_part[6],
                   st->ms_part[7]);
        if ((f % 24 == 23 || getenv("TLENDER_RB_EVERY")) && getenv("TLENDER_RB_PARTS")) printf("      ajudantes %d, blocos dos ajudantes %d, do condutor %d\n", st->par_helpers, st->par_helper_blocks, st->par_driver_blocks);
    }
    printf("bench-rigid %s: %d corpos, %d quadros: média %.2f ms/quadro, pior %.2f ms (broad %.2f, narrow %.2f, solve %.2f), %d threads\n", kind,
           n, frames, total / frames, worst, acc.ms_broad / frames, acc.ms_narrow / frames, acc.ms_solve / frames, tl_pool_threads());
    rb_world_free(w);
    rb_shape_free(box);
    rb_shape_free(ball);
    rb_shape_free(ground);
    rb_shape_free(wall);
    rb_shape_free(wall2);
}

static int test_rigid_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-collide") == 0) { // the narrowphase of one pair, per call
        RbShape* box = rb_shape_box(v3(0.25f, 0.25f, 0.25f));
        RbShape* ball = rb_shape_sphere(0.25f);
        rbx xa = { .p = v3(0, 0, 0), .q = rbq_identity() };
        struct { const char* name; RbShape* b; rbx xb; } cases[] = {
            { "caixa sobre caixa", box, { .p = v3(0.03f, 0.02f, 0.495f), .q = rbq_axis_angle(v3(0.2f, 0.1f, 1.0f), 0.3f) } },
            { "caixa de quina", box, { .p = v3(0.3f, 0.2f, 0.45f), .q = rbq_axis_angle(v3(1.0f, 1.0f, 0.3f), 0.7f) } },
            { "esfera sobre caixa", ball, { .p = v3(0.05f, 0.0f, 0.495f), .q = rbq_identity() } },
        };
        for (int k = 0; k < 3; k++) {
            RbManifoldOut mo;
            int n = 0, iters = 2000000;
            double t0 = tl_time_seconds();
            for (int i = 0; i < iters; i++) n += rb_collide(box, xa, cases[k].b, cases[k].xb, 0.05f, &mo);
            double t = (tl_time_seconds() - t0) / iters * 1e9;
            printf("bench-collide %s: %.1f ns por par (%d pontos)\n", cases[k].name, t, n / iters);
        }
        rb_shape_free(box);
        rb_shape_free(ball);
        return 0;
    }
    if (strcmp(argv[1], "rigid-chains") == 0) {
        test_rigid_chain_measures(getenv("TLENDER_RB_VERBOSE") != NULL);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (strcmp(argv[1], "bench-rigid") == 0) {
        int n = argc > 2 ? atoi(argv[2]) : 10000;
        rigid_bench(n, argc > 3 ? argv[3] : "stack", argc > 4 ? atoi(argv[4]) : 120);
        return 0;
    }
    test_rigid_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
