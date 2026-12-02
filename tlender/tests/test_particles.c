// Particle system tests (tlender_tests particles; included by test_core.c): trajectories against Blender 5.1's legacy
// particles (tests/particles_ref.inc, from tools/particles_ref.py: gravity, the four integrators, drag and damping,
// subframes and mass, timestep, the Force / Wind / Vortex / Harmonic / Magnetic / Drag fields with their falloffs and
// effector weights, collisions with damping, friction, kill and die-on-collision, a moving emitter, lifetimes), then
// determinism (jumping around the timeline, checkpoints, thread-independent), the cache and bakes (memory and disk),
// modules, the expression, boids, the data upkeep (modifier items, removing and duplicating emitters), .tlend and the
// GPU simulation against the CPU.
// Modes: particles (all), bench-particles [millions] [cpu], particles-scene <file> [preset].
#include "particles.h"
#include "physics.h"
#include "particles_gpu.h"
#include "kernel/particle_kernel.h"
#include "shape_spheres.h"

#include "particles_ref.inc"

static int pt_mesh_object(Scene* s, const char* name, const vec3* v, int nv, const uint32_t* faces, int nf, vec3 at) {
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    for (int i = 0; i < nv; i++) mesh_add_vert(m, v[i]);
    for (int f = 0; f < nf; f++) mesh_add_face(m, faces + f * 4, 4);
    mesh_rebuild(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, name, at);
    o->mesh = mi;
    return s->object_count - 1;
}

static int pt_empty_field(Scene* s, int type, vec3 at, vec3 rot) {
    Object* o = scene_new_object(s, OBJ_EMPTY, phys_field_type_id(type), at);
    o->rot = rot;
    phys_field_defaults(&o->field, type);
    return s->object_count - 1;
}

static int pt_ground(Scene* s, float z, float damping, float friction, bool kill) {
    vec3 v[4] = { { -20, -20, 0 }, { 20, -20, 0 }, { 20, 20, 0 }, { -20, 20, 0 } };
    uint32_t f[4] = { 0, 1, 2, 3 };
    int o = pt_mesh_object(s, "Ground", v, 4, f, 1, v3(0, 0, z));
    mods_add(s, o, MOD_COLLISION);
    s->objects[o].collision.damping = damping;
    s->objects[o].collision.friction = friction;
    s->objects[o].collision.kill = kill;
    return o;
}

static void pt_eval(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_evaluate(s, -1);
}

static ParticleSettings* pt_settings(Scene* s, int sys) { return &s->particles.settings[s->particles.systems[sys].settings]; }

// Blender's single-vertex emitter of tools/particles_ref.py
static int pt_ref_scene(Scene* s, const char* name) {
    scene_init_empty(s);
    vec3 v0 = v3(0, 0, 0);
    int em = pt_mesh_object(s, "Emitter", &v0, 1, NULL, 0, v3(0, 0, 0));
    int sys = particles_add_system(s, em);
    ParticleSettings* ps = pt_settings(s, sys);
    ps->count = 6;
    ps->frame_start = 1;
    ps->frame_end = 13;
    ps->lifetime = 40;
    ps->emit_from = PART_FROM_VERT;
    ps->use_emit_random = false;
    ps->normal_factor = 0.0f;
    ps->object_align_factor = v3(1.0f, 0.5f, 3.0f);
    if (strcmp(name, "euler") == 0) ps->integrator = PK_INT_EULER;
    if (strcmp(name, "rk4") == 0) ps->integrator = PK_INT_RK4;
    if (strcmp(name, "verlet") == 0) ps->integrator = PK_INT_VERLET;
    if (strcmp(name, "drag_damp") == 0) {
        ps->particle_size = 1.0f;
        ps->drag_factor = 0.3f;
        ps->damping = 0.05f;
    }
    if (strcmp(name, "subframes_mass") == 0) {
        ps->subframes = 3;
        ps->mass = 2.0f;
    }
    if (strcmp(name, "timestep") == 0) ps->timestep = 0.1f;
    if (strcmp(name, "force") == 0 || strcmp(name, "weights") == 0) {
        int f = pt_empty_field(s, FIELD_FORCE, v3(2, 0, 1), v3(0, 0, 0));
        s->objects[f].field.strength = -6.0f;
        s->objects[f].field.falloff_power = strcmp(name, "force") == 0 ? 1.0f : 0.0f;
        if (strcmp(name, "weights") == 0) {
            ps = pt_settings(s, sys);
            ps->weights.gravity = 0.5f;
            ps->weights.type[FIELD_FORCE] = 0.25f;
        }
    }
    if (strcmp(name, "force_maxdist") == 0) {
        int f = pt_empty_field(s, FIELD_FORCE, v3(1, 1, 2), v3(0, 0, 0));
        s->objects[f].field.strength = 4.0f;
        s->objects[f].field.use_max_distance = true;
        s->objects[f].field.distance_max = 3.0f;
    }
    if (strcmp(name, "wind") == 0) {
        int f = pt_empty_field(s, FIELD_WIND, v3(0, 0, 0), v3(0.4f, 1.2f, 0.3f));
        s->objects[f].field.strength = 5.0f;
        s->objects[f].field.flow = 0.0f;
    }
    if (strcmp(name, "wind_flow") == 0) {
        int f = pt_empty_field(s, FIELD_WIND, v3(0, 0, 0), v3(1.5708f, 0, 0));
        s->objects[f].field.strength = 2.0f;
        s->objects[f].field.flow = 0.5f;
    }
    if (strcmp(name, "vortex") == 0) {
        int f = pt_empty_field(s, FIELD_VORTEX, v3(0.5f, 0, 0), v3(0, 0, 0));
        s->objects[f].field.strength = 3.0f;
    }
    if (strcmp(name, "vortex_point") == 0) {
        int f = pt_empty_field(s, FIELD_VORTEX, v3(0.5f, 0.2f, 0), v3(0, 0, 0));
        s->objects[f].field.strength = 2.0f;
        s->objects[f].field.shape = FIELD_SHAPE_POINT;
    }
    if (strcmp(name, "harmonic") == 0) {
        int f = pt_empty_field(s, FIELD_HARMONIC, v3(0, 0, 3), v3(0, 0, 0));
        s->objects[f].field.strength = 4.0f;
        s->objects[f].field.damping = 0.3f;
    }
    if (strcmp(name, "magnet") == 0) {
        int f = pt_empty_field(s, FIELD_MAGNET, v3(1, 0, 2), v3(0, 0, 0));
        s->objects[f].field.strength = 3.0f;
    }
    if (strcmp(name, "drag_field") == 0) {
        int f = pt_empty_field(s, FIELD_DRAG, v3(0, 0, 0), v3(0, 0, 0));
        s->objects[f].field.strength = 0.8f; // linear_drag (f_strength)
        s->objects[f].field.damping = 0.3f;  // quadratic_drag (f_damp)
    }
    if (strcmp(name, "tube") == 0) {
        int f = pt_empty_field(s, FIELD_FORCE, v3(0, 0, 0), v3(0, 0, 0));
        PhysField* fd = &s->objects[f].field;
        fd->strength = 3.0f;
        fd->falloff = FIELD_FALL_TUBE;
        fd->falloff_power = 1.0f;
        fd->use_radial_max = true;
        fd->radial_max = 4.0f;
        fd->radial_falloff = 0.5f;
    }
    if (strcmp(name, "cone_zpos") == 0) {
        int f = pt_empty_field(s, FIELD_FORCE, v3(0, 0, 2), v3(0, 0, 0));
        s->objects[f].field.strength = 5.0f;
        s->objects[f].field.falloff = FIELD_FALL_CONE;
        s->objects[f].field.z_dir = FIELD_Z_POS;
    }
    if (strcmp(name, "bounce") == 0) pt_ground(s, -0.6f, 0.3f, 0.2f, false);
    if (strcmp(name, "bounce_kill") == 0) pt_ground(s, -0.6f, 0.0f, 0.0f, true);
    if (strcmp(name, "die_on_collision") == 0) {
        pt_ground(s, -0.6f, 0.0f, 0.0f, false);
        pt_settings(s, sys)->use_die_on_collision = true;
    }
    if (strcmp(name, "moving_emitter") == 0) {
        Object* o = &s->objects[em];
        o->loc = v3(0, 0, 0);
        anim_key_object(s, em, 1, KEY_LOC, 0, 0);
        o->loc = v3(3, 1, 0.5f);
        anim_key_object(s, em, 13, KEY_LOC, 0, 0);
        Action* a = scene_action(s, o->layer_action[0]);
        for (int c = 0; a && c < a->curve_count; c++)
            for (int k = 0; k < a->curves[c].count; k++) a->curves[c].keys[k].interp = INTERP_LINEAR;
        pt_settings(s, sys)->count = 5;
    }
    if (strcmp(name, "lifetime") == 0) {
        ps->lifetime = 7;
        ps->frame_end = 20;
    }
    particles_touch(s, sys);
    return sys;
}

static void test_particles_blender(void) {
    printf("Partículas contra o Blender 5.1\n");
    int ncases = (int)(sizeof PREF_CASES / sizeof PREF_CASES[0]);
    for (int c = 0; c < ncases; c++) {
        const PRefCase* rc = &PREF_CASES[c];
        Scene s;
        int sys = pt_ref_scene(&s, rc->name);
        // collisions: Blender follows the triangles by Newton-Raphson, here the segment against the plane
        bool coll = strncmp(rc->name, "bounce", 6) == 0 || strcmp(rc->name, "die_on_collision") == 0;
        float tol = coll ? 2e-3f : 2e-4f;
        float worst = 0.0f;
        int alive_bad = 0, last_frame = -1;
        for (int r = 0; r < rc->nrows; r++) {
            const float* row = rc->rows[r];
            int f = (int)row[0], p = (int)row[1];
            if (f != last_frame) {
                pt_eval(&s, f);
                last_frame = f;
            }
            const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
            if (!rt || !rt->pos) {
                alive_bad++;
                continue;
            }
            bool alive = particles_shown(pt_settings(&s, sys), rt, p);
            if (alive != (row[2] != 0.0f)) {
                alive_bad++;
                if (alive_bad < 4) printf("    %s: quadro %d partícula %d viva %d (Blender %d)\n", rc->name, f, p, alive, (int)row[2]);
                continue;
            }
            if (!alive) continue;
            const float* q = rt->pos + (size_t)p * 4;
            float d = fmaxf(fabsf(q[0] - row[3]), fmaxf(fabsf(q[1] - row[4]), fabsf(q[2] - row[5])));
            float scale = fmaxf(1.0f, fmaxf(fabsf(row[3]), fmaxf(fabsf(row[4]), fabsf(row[5]))));
            d /= scale;
            if (d > worst) {
                worst = d;
                if (d > tol && getenv("TLENDER_PART_VERBOSE"))
                    printf("    %s q%d p%d: (%.6f %.6f %.6f) Blender (%.6f %.6f %.6f)\n", rc->name, f, p, q[0], q[1], q[2], row[3], row[4], row[5]);
            }
        }
        CHECK(alive_bad == 0, "%s: %d estados vivo/morto diferentes do Blender", rc->name, alive_bad);
        CHECK(worst <= tol, "%s: posição a %.2e do Blender (limite %.0e)", rc->name, worst, tol);
        scene_clear(&s);
    }
}

// A cube emitter with randomness, turbulence, brownian motion and a collider: the state of a frame must not depend on
// how it was reached.
static int pt_rich_scene(Scene* s, int count) {
    scene_init_empty(s);
    vec3 v[8] = { { -1, -1, -1 }, { 1, -1, -1 }, { 1, 1, -1 }, { -1, 1, -1 }, { -1, -1, 1 }, { 1, -1, 1 }, { 1, 1, 1 }, { -1, 1, 1 } };
    uint32_t f[24] = { 0, 3, 2, 1, 4, 5, 6, 7, 0, 1, 5, 4, 1, 2, 6, 5, 2, 3, 7, 6, 3, 0, 4, 7 };
    int em = pt_mesh_object(s, "Cube", v, 8, f, 6, v3(0, 0, 2));
    int sys = particles_add_system(s, em);
    ParticleSettings* ps = pt_settings(s, sys);
    ps->count = count;
    ps->frame_end = 40;
    ps->lifetime = 30;
    ps->lifetime_random = 0.5f;
    ps->factor_random = 1.5f;
    ps->brownian_factor = 0.5f;
    ps->size_random = 0.5f;
    ps->use_rotations = true;
    ps->angular_velocity_mode = PK_AVE_RAND;
    ps->angular_velocity_factor = 2.0f;
    ParticleModule* m = &ps->modules[ps->module_count++];
    particle_module_defaults(m, PK_MOD_TURBULENCE);
    pt_ground(s, -1.0f, 0.4f, 0.1f, false);
    int fw = pt_empty_field(s, FIELD_WIND, v3(0, 0, 0), v3(1.2f, 0, 0));
    s->objects[fw].field.strength = 2.0f;
    s->objects[fw].field.noise = 0.5f;
    particles_touch(s, sys);
    return sys;
}

// The shown particles (born, not dead) of a state equal, bit for bit, the saved arrays (their death frames included).
static bool pt_same_state(const ParticleRuntime* a, const float* pos, const float* vel, int count, double* worst) {
    *worst = 0.0;
    if (!a || a->count != count) return false;
    int shown = 0;
    for (int p = 0; p < count; p++) {
        // the rich scene's births: 1 + 39 p / count (unborn slots keep whatever they held)
        float birth = 1.0f + 39.0f * ((float)p / (float)count);
        if (birth > a->frame) continue;
        bool sa = a->pos[(size_t)p * 4 + 3] > a->frame, sb = pos[(size_t)p * 4 + 3] > a->frame;
        if (sa != sb) {
            *worst = 1e30;
            return false;
        }
        if (!sa) continue;
        shown++;
        for (int k = 0; k < 4; k++) {
            double d = fabs((double)a->pos[(size_t)p * 4 + k] - pos[(size_t)p * 4 + k]);
            if (d > *worst) *worst = d;
            d = fabs((double)a->vel[(size_t)p * 4 + k] - vel[(size_t)p * 4 + k]);
            if (d > *worst) *worst = d;
        }
    }
    return shown > 0 && *worst == 0.0;
}

static void test_particles_determinism(void) {
    printf("Partículas: determinismo e cache\n");
    Scene s;
    int sys = pt_rich_scene(&s, 3000);
    // sequential frames up to 37
    for (int f = 1; f <= 37; f++) pt_eval(&s, f);
    const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
    CHECK(rt && rt->frame == 37.0f && rt->alive > 0, "quadro 37 sequencial (vivas %d)", rt ? rt->alive : -1);
    size_t n4 = (size_t)rt->count * 4;
    float* pos = malloc(sizeof *pos * n4);
    float* vel = malloc(sizeof *vel * n4);
    memcpy(pos, rt->pos, sizeof *pos * n4);
    memcpy(vel, rt->vel, sizeof *vel * n4);
    int alive37 = rt->alive;
    // back to 10 (from the cache) and to 37 again
    pt_eval(&s, 10);
    rt = particles_runtime_peek(&s, sys);
    CHECK(rt->frame == 10.0f, "voltou ao quadro 10 pelo cache");
    pt_eval(&s, 37);
    double worst;
    CHECK(pt_same_state(particles_runtime_peek(&s, sys), pos, vel, 3000, &worst), "10 -> 37 igual ao sequencial (%.3g)", worst);
    // from scratch, straight to 37
    particles_cache_clear(&s, sys);
    pt_eval(&s, 37);
    CHECK(pt_same_state(particles_runtime_peek(&s, sys), pos, vel, 3000, &worst), "direto ao 37 igual ao sequencial (%.3g)", worst);
    CHECK(particles_runtime_peek(&s, sys)->alive == alive37, "mesma contagem de vivas");
    // a tiny budget: checkpoints every few frames, the frame in between simulated again from the one before
    s.particles.systems[sys].cache.budget_mb = 1;
    particles_cache_clear(&s, sys);
    ParticleSettings* ps = pt_settings(&s, sys);
    (void)ps;
    for (int f = 1; f <= 37; f++) pt_eval(&s, f);
    rt = particles_runtime_peek(&s, sys);
    CHECK(rt->cache_every >= 1 && rt->cache_bytes <= 1024u * 1024u + 1, "orçamento do cache respeitado (%zu bytes, a cada %d)",
          rt->cache_bytes, rt->cache_every);
    pt_eval(&s, 5);
    pt_eval(&s, 37);
    CHECK(pt_same_state(particles_runtime_peek(&s, sys), pos, vel, 3000, &worst), "com checkpoints: igual (%.3g)", worst);
    // bake to memory: every frame stored, a baked frame shows as stored
    s.particles.systems[sys].cache.budget_mb = 512;
    char err[256] = "";
    CHECK(particles_bake(&s, sys, NULL, NULL, err, sizeof err), "bake na memória: %s", err);
    rt = particles_runtime_peek(&s, sys);
    CHECK(rt->frame_count == 250, "bake guarda todos os quadros (%d)", rt->frame_count);
    pt_eval(&s, 37);
    CHECK(pt_same_state(particles_runtime_peek(&s, sys), pos, vel, 3000, &worst), "quadro do bake igual (%.3g)", worst);
    // changing a setting doesn't touch a baked system
    pt_settings(&s, sys)->normal_factor = 5.0f;
    particles_touch(&s, sys);
    pt_eval(&s, 37);
    CHECK(pt_same_state(particles_runtime_peek(&s, sys), pos, vel, 3000, &worst), "bake congela o sistema (%.3g)", worst);
    particles_bake_free(&s, sys);
    pt_eval(&s, 37);
    CHECK(!pt_same_state(particles_runtime_peek(&s, sys), pos, vel, 3000, &worst), "sem o bake o ajuste novo vale");
    pt_settings(&s, sys)->normal_factor = 1.0f;
    particles_touch(&s, sys);
    // bake to disk, then the runtime dropped (as a file opened again) and the frames found on disk
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", "particles_test_cache");
    snprintf(s.particles.systems[sys].cache.path, sizeof s.particles.systems[sys].cache.path, "%s", dir);
    s.particles.systems[sys].cache.use_disk_cache = true;
    s.particles.systems[sys].cache.frame_end = 40;
    CHECK(particles_bake(&s, sys, NULL, NULL, err, sizeof err), "bake em disco: %s", err);
    rt = particles_runtime_peek(&s, sys);
    CHECK(rt->cache_bytes == 0, "bake em disco não fica na memória (%zu)", rt->cache_bytes);
    particles_runtime_free(&s);
    pt_eval(&s, 37);
    CHECK(pt_same_state(particles_runtime_peek(&s, sys), pos, vel, 3000, &worst), "quadro lido do disco igual (%.3g)", worst);
    particles_bake_free(&s, sys);
    char path[1300];
    snprintf(path, sizeof path, "%s/%s_%06d.tlpc", dir, s.particles.systems[sys].name, 37);
    FILE* fp = tl_fopen(path, "rb");
    CHECK(fp == NULL, "Liberar bake apaga os arquivos");
    if (fp) fclose(fp);
    free(pos);
    free(vel);
    scene_clear(&s);
}

static void test_particles_features(void) {
    printf("Partículas: módulos, expressão, enxame, dados\n");
    Scene s;
    int sys = pt_rich_scene(&s, 2000);
    ParticleSettings* ps = pt_settings(&s, sys);
    // a kill box below z = 0.5 and a speed limit
    ps->module_count = 0;
    ParticleModule* m = &ps->modules[ps->module_count++];
    particle_module_defaults(m, PK_MOD_KILL_BOX);
    m->p[0] = 1.0f;
    m->p[1] = -100, m->p[2] = -100, m->p[3] = -100, m->p[4] = 100, m->p[5] = 100, m->p[6] = 0.5f;
    m = &ps->modules[ps->module_count++];
    particle_module_defaults(m, PK_MOD_SPEED_LIMIT);
    m->p[0] = 2.0f;
    particles_touch(&s, sys);
    for (int f = 1; f <= 30; f++) pt_eval(&s, f);
    const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
    int below = 0, fast = 0;
    for (int p = 0; p < rt->count; p++) {
        if (!particles_shown(ps, rt, p)) continue;
        if (rt->pos[(size_t)p * 4 + 2] < 0.5f) below++;
        if (v3_len(v3(rt->vel[(size_t)p * 4], rt->vel[(size_t)p * 4 + 1], rt->vel[(size_t)p * 4 + 2])) > 2.0001f) fast++;
    }
    CHECK(rt->alive > 0 && below == 0, "caixa que mata: nenhuma viva abaixo de 0,5 (%d de %d)", below, rt->alive);
    CHECK(fast == 0, "limite de velocidade (%d acima)", fast);
    // expression (POP Wrangle): every living particle pinned to z = 3 with no vertical speed
    ps->module_count = 0;
    m = &ps->modules[ps->module_count++];
    particle_module_defaults(m, PK_MOD_EXPRESSION);
    snprintf(ps->expression, sizeof ps->expression, "pz = 3; vz = 0\nvx = vx * 0.5");
    char err[160];
    CHECK(particles_expression_check(ps->expression, err, sizeof err), "expressão compila: %s", err);
    CHECK(!particles_expression_check("age = 1", err, sizeof err), "age não pode ser escrito");
    CHECK(!particles_expression_check("pz = (1 +", err, sizeof err), "erro de sintaxe");
    particles_touch(&s, sys);
    pt_eval(&s, 20);
    rt = particles_runtime_peek(&s, sys);
    int off = 0;
    for (int p = 0; p < rt->count; p++)
        if (particles_shown(ps, rt, p) && fabsf(rt->pos[(size_t)p * 4 + 2] - 3.0f) > 1e-5f) off++;
    CHECK(rt->alive > 0 && off == 0, "expressão aplicada (%d fora)", off);
    // ground module with kill (rain)
    ps->module_count = 0;
    m = &ps->modules[ps->module_count++];
    particle_module_defaults(m, PK_MOD_GROUND);
    m->p[0] = 1.5f;
    m->p[3] = 1.0f;
    particles_touch(&s, sys);
    pt_eval(&s, 30);
    rt = particles_runtime_peek(&s, sys);
    below = 0;
    for (int p = 0; p < rt->count; p++)
        if (particles_shown(ps, rt, p) && rt->pos[(size_t)p * 4 + 2] < 1.5f) below++;
    CHECK(below == 0, "chão que mata (%d abaixo)", below);
    // presets: every one simulates and shows particles
    for (int pr = 0; pr < PART_PRESET_COUNT; pr++) {
        particles_apply_preset(&s, sys, pr);
        ps = pt_settings(&s, sys);
        if (ps->count > 20000) ps->count = 20000;
        particles_touch(&s, sys);
        pt_eval(&s, 1);
        pt_eval(&s, 25);
        rt = particles_runtime_peek(&s, sys);
        bool finite = true;
        for (int p = 0; rt && p < rt->count; p++)
            for (int k = 0; k < 3; k++) finite &= isfinite(rt->pos[(size_t)p * 4 + k]) != 0;
        CHECK(rt && rt->alive > 0 && finite, "predefinição %s: %d vivas", particle_preset_name(pr), rt ? rt->alive : -1);
    }
    // boids keep their speed within the limits and spread out
    particles_apply_preset(&s, sys, PART_PRESET_SWARM);
    particles_touch(&s, sys);
    for (int f = 1; f <= 40; f++) pt_eval(&s, f);
    rt = particles_runtime_peek(&s, sys);
    ps = pt_settings(&s, sys);
    int too_fast = 0;
    for (int p = 0; p < rt->count; p++)
        if (particles_shown(ps, rt, p) &&
            v3_len(v3(rt->vel[(size_t)p * 4], rt->vel[(size_t)p * 4 + 1], rt->vel[(size_t)p * 4 + 2])) > ps->boids.air_speed_max + 1e-3f)
            too_fast++;
    CHECK(rt->alive == ps->count && too_fast == 0, "enxame: %d vivos, %d acima da velocidade", rt->alive, too_fast);
    // params by name: every setting and module back as written
    char buf[8192];
    particle_settings_params(ps, buf, sizeof buf);
    ParticleSettings back;
    particle_settings_defaults(&back);
    particle_settings_set_params(&back, buf);
    memcpy(back.name, ps->name, sizeof back.name);
    back.used = ps->used;
    back.users = ps->users;
    memcpy(back.expression, ps->expression, sizeof back.expression);
    CHECK(memcmp(&back, ps, sizeof back) == 0, "ajustes por nome: ida e volta");
    // data upkeep: the modifier item, a second system, removing the emitter
    int em = s.particles.systems[sys].object;
    CHECK(mods_find(&s, em, MOD_PARTICLE_SYSTEM) >= 0, "o sistema tem o item na pilha de modificadores");
    int sys2 = particles_add_system(&s, em);
    CHECK(sys2 == 1 && strcmp(s.particles.systems[1].name, "ParticleSystem.001") == 0, "segundo sistema: %s", s.particles.systems[1].name);
    int mi = -1;
    for (int i = 0; i < s.mods.count; i++)
        if (s.mods.items[i].type == MOD_PARTICLE_SYSTEM && s.mods.items[i].psys.uid == s.particles.systems[1].uid) mi = i;
    mods_remove(&s, mi);
    CHECK(s.particles.count == 1, "remover o item remove o sistema");
    scene_select_only(&s, em);
    scene_duplicate_selected(&s);
    CHECK(s.particles.count == 2 && s.particles.systems[1].object == s.object_count - 1 &&
              s.particles.systems[1].settings == s.particles.systems[0].settings,
          "duplicar o emissor duplica o sistema (mesmos ajustes)");
    int nmod = 0;
    for (int i = 0; i < s.mods.count; i++)
        if (s.mods.items[i].type == MOD_PARTICLE_SYSTEM) nmod += particles_find_uid(&s, s.mods.items[i].psys.uid) >= 0;
    CHECK(nmod == 2, "cada sistema com o seu item (%d)", nmod);
    scene_select_only(&s, em);
    int freed[8];
    scene_delete_selected(&s, freed, 8);
    CHECK(s.particles.count == 1 && s.particles.systems[0].object == s.object_count - 1, "apagar o emissor apaga o sistema");
    mods_sync(&s);
    nmod = 0;
    for (int i = 0; i < s.mods.count; i++) nmod += s.mods.items[i].type == MOD_PARTICLE_SYSTEM;
    CHECK(nmod == 1, "pilha em dia depois de apagar (%d)", nmod);
    scene_clear(&s);
}

// Fields through the open interface: phys_world_force and the Newtonian solver step over bodies
static void test_particles_physics_api(void) {
    printf("Física: API aberta\n");
    Scene s;
    scene_init_empty(&s);
    int f = pt_empty_field(&s, FIELD_FORCE, v3(0, 0, 0), v3(0, 0, 0));
    s.objects[f].field.strength = 2.0f;
    pt_ground(&s, -1.0f, 0.0f, 0.0f, false);
    scene_update_world(&s);
    PhysWorld w = { 0 };
    CHECK(phys_world_build(&w, &s, 1.0f, PHYS_WORLD_ALL) && w.fields == 1 && w.colliders == 1 && w.tris == 2, "mundo: %d campos, %d tris",
          w.fields, w.tris);
    vec3 F = phys_world_force(&w, NULL, v3(3, 0, 0), v3(0, 0, 0), 0.05f, 0.0f, 0, 0);
    CHECK(fabsf(F.x - 2.0f) < 1e-5f && fabsf(F.y) < 1e-6f, "força de um campo Force a 3 m: (%g %g %g)", F.x, F.y, F.z);
    PhysHit h;
    CHECK(phys_world_raycast(&w, v3(0.3f, 0.2f, 0), v3(0.3f, 0.2f, -2), 0.0f, -1, &h) && fabsf(h.t - 0.5f) < 1e-5f && h.normal.z > 0.99f,
          "raio no chão: t %g", h.t);
    uint64_t key = w.key;
    CHECK(phys_world_build(&w, &s, 2.0f, PHYS_WORLD_ALL) && w.key == key, "mundo igual não é refeito");
    // the solver registry and a step of bodies falling onto the ground
    CHECK(phys_solver_find("NEWTON") != NULL && phys_solver_count() >= 1, "solver Newtoniano registrado");
    PhysSolver custom = { "TEST", "Teste", phys_newton_step };
    CHECK(phys_solver_register(&custom) && phys_solver_find("TEST") && !phys_solver_register(&custom), "registrar um solver novo");
    vec3 pos[2] = { { 0.1f, 0.1f, -0.9f }, { 5, 5, 5 } }, vel[2] = { { 0, 0, -5 }, { 0, 0, 0 } };
    PhysBodies b = { pos, vel, NULL, NULL, 2, 1 };
    PhysWeights wt;
    phys_weights_defaults(&wt);
    wt.type[FIELD_FORCE] = 0.0f;
    PhysStepContext ctx = { &w, &wt, 0.1f, 0, PHYS_INT_MIDPOINT, true, NULL };
    CHECK(phys_newton_step(&ctx, &b), "passo Newtoniano");
    CHECK(pos[0].z >= -1.0f && vel[0].z > 0.0f, "o corpo quica no chão (z %g, vz %g)", pos[0].z, vel[0].z);
    CHECK(fabsf(vel[1].z + 0.981f) < 1e-4f, "gravidade: vz %g", vel[1].z);
    phys_world_free(&w);
    // field settings by name
    PhysField pf, pb;
    phys_field_defaults(&pf, FIELD_TURBULENCE);
    pf.size = 0.7f;
    pf.use_max_distance = true;
    char buf[1024];
    phys_field_params(&pf, buf, sizeof buf);
    phys_field_defaults(&pb, FIELD_FORCE);
    phys_field_set_params(&pb, buf);
    CHECK(memcmp(&pf, &pb, sizeof pf) == 0, "campo por nome: ida e volta");
    scene_clear(&s);
}

// CPU x GPU: the same scene stepped by both (the GPU reading back through part_gpu_sync)
// allowed: the fraction of particles (per mille) farther than tol; tol_max bounds every particle.
static void pt_compare_gpu(PartGpuDevice* d, Scene* s, int sys, int frame, float tol, float tol_max, int allowed, const char* name) {
    ParticleRuntime* rt = particles_runtime_of(s, sys);
    particles_cache_clear(s, sys);
    pt_eval(s, frame);
    rt = particles_runtime_of(s, sys);
    size_t n4 = (size_t)rt->count * 4;
    float* pos = malloc(sizeof *pos * n4);
    memcpy(pos, rt->pos, sizeof *pos * n4);
    int alive = rt->alive, count = rt->count;
    double gms = 0.0;
    bool ok = part_gpu_sync(d, s, sys, (float)frame, &gms);
    CHECK(ok, "%s: GPU sincroniza", name);
    if (!ok) {
        free(pos);
        return;
    }
    rt = particles_runtime_of(s, sys);
    double worst = 0.0;
    int over = 0, compared = 0, state_bad = 0;
    for (int p = 0; p < count; p++) {
        bool a = pos[(size_t)p * 4 + 3] > (float)frame, b = rt->pos[(size_t)p * 4 + 3] > (float)frame;
        float birth = particles_settings_birth(pt_settings(s, sys), p);
        if (birth > (float)frame) continue;
        if (a != b) {
            state_bad++;
            continue;
        }
        if (!a) continue;
        compared++;
        double e = 0.0;
        for (int k = 0; k < 3; k++) e = fmax(e, fabs((double)pos[(size_t)p * 4 + k] - rt->pos[(size_t)p * 4 + k]));
        if (e > worst) worst = e;
        if (e > tol) over++;
    }
    printf("  %s: %d vivas, GPU %.1f ms, maior diferença %.2e, %d acima de %.0e, %d estados diferentes\n", name, compared, gms, worst,
           over, tol, state_bad);
    CHECK(compared > 0 && compared + state_bad == alive, "%s: mesmas vivas (%d + %d de %d)", name, compared, state_bad, alive);
    CHECK(over <= compared * allowed / 1000 && worst <= tol_max && state_bad <= compared / 1000, "%s: CPU x GPU (%.2e, %d acima)", name, worst, over);
    free(pos);
}

// Particles in the path tracer: Halo particles as spheres, Object particles as instanced meshes. An emissive material of
// strength 1 seen from above with an orthographic camera: the image mean is the covered fraction of the view, which
// comes from the particles' positions (the union of their discs, sampled finely).
static void test_particles_render(void) {
    printf("Partículas no render: esferas e instâncias, CPU x GPU\n");
    static Scene s;
    empty_scene(&s);
    s.render.max_bounces = 0;
    int em = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[em].hide_render = true; // the emitter stays out (Blender's Show Emitter off)
    int m = mat_new(&s, "Brilho");
    NodeTree* t = s.materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), e = nadd(t, NODE_EMISSION);
    t->nodes[e].in[1][0] = 1.0f;
    nlink(t, e, 0, o, 0);
    object_set_material(&s.objects[em], m);
    int sys = particles_add_system(&s, em);
    ParticleSettings* ps = pt_settings(&s, sys);
    ps->count = 150;
    ps->frame_start = ps->frame_end = 1.0f;
    ps->lifetime = 100.0f;
    ps->physics_type = PART_PHYS_NONE; // they stay where they are born
    ps->particle_size = 0.06f;
    particles_touch(&s, sys);
    pt_eval(&s, 3);
    const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
    CHECK(rt && rt->alive == 150, "150 partículas vivas (%d)", rt ? rt->alive : -1);
    RenderCamera cam = cam_down(v3(0, 0, 5), 1.2f, 96, 96);
    // the covered fraction: pixel centers of an 8x finer grid inside some disc
    int fine = 96 * 8, hit = 0;
    for (int y = 0; y < fine; y++)
        for (int x = 0; x < fine; x++) {
            float px = -1.2f + 2.4f * ((float)x + 0.5f) / (float)fine, py = -1.2f + 2.4f * ((float)y + 0.5f) / (float)fine;
            for (int p = 0; p < rt->count; p++) {
                float dx = px - rt->pos[(size_t)p * 4], dy = py - rt->pos[(size_t)p * 4 + 1], r = rt->vel[(size_t)p * 4 + 3];
                if (dx * dx + dy * dy < r * r) {
                    hit++;
                    break;
                }
            }
        }
    float expected = (float)hit / (float)(fine * fine);
    check_both(&s, &cam, 64, expected, 0.03f, "esferas emissivas: fração coberta");
    // CPU x GPU pixel by pixel
    float* a = cpu_image(&s, &cam, 64);
    float* b = gpu_image(&s, &cam, 64, NULL);
    if (a && b) {
        double diff = 0.0;
        for (size_t i = 0; i < (size_t)96 * 96 * 3; i++) diff += fabs((double)a[i] - b[i]);
        diff /= 96.0 * 96.0 * 3.0;
        CHECK(diff < 0.02, "esferas: CPU x GPU, diferença média %.4f", diff);
    }
    free(a);
    free(b);
    // lit spheres on a ground: shading and shadows the same on both
    s.objects[em].hide_render = false;
    int ground = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, -0.2f));
    s.objects[ground].scale = v3(5, 5, 1);
    int lamp = scene_add_light_type(&s, v3(1, 1, 4), LIGHT_SUN);
    s.objects[lamp].light_power_w = 3.0f;
    ParticleSettings* ps2 = pt_settings(&s, sys);
    ps2->material_slot = 2; // no material there: the emitter's color, diffuse
    particles_touch(&s, sys);
    pt_eval(&s, 3);
    a = cpu_image(&s, &cam, 64);
    b = gpu_image(&s, &cam, 64, NULL);
    if (a && b) {
        double diff = 0.0, ma = 0.0;
        for (size_t i = 0; i < (size_t)96 * 96 * 3; i++) {
            diff += fabs((double)a[i] - b[i]);
            ma += a[i];
        }
        diff /= 96.0 * 96.0 * 3.0;
        ma /= 96.0 * 96.0 * 3.0;
        CHECK(diff < 0.03 && ma > 0.01, "esferas iluminadas: CPU x GPU %.4f (média %.3f)", diff, ma);
    }
    free(a);
    free(b);
    // Object render: a small cube instanced at every particle
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(10, 0, 0));
    s.objects[cube].hide_render = true;
    s.objects[cube].scale = v3(0.5f, 0.5f, 0.5f);
    ps2 = pt_settings(&s, sys);
    ps2->render_type = PART_RENDER_OBJECT;
    ps2->instance_object = cube;
    ps2->instance_scale = 1.0f;
    particles_touch(&s, sys);
    pt_eval(&s, 3);
    int ninst = 0, dropped = 0;
    ParticleInstance* inst = particles_render_instances(&s, true, &ninst, 1000000, &dropped);
    CHECK(ninst == 150 && dropped == 0, "150 instâncias (%d, %d fora)", ninst, dropped);
    free(inst);
    inst = particles_render_instances(&s, true, &ninst, 12 * 10, &dropped);
    CHECK(ninst == 10 && dropped == 140, "limite de triângulos: %d dentro, %d fora", ninst, dropped);
    free(inst);
    a = cpu_image(&s, &cam, 32);
    b = gpu_image(&s, &cam, 32, NULL);
    if (a && b) {
        double diff = 0.0;
        for (size_t i = 0; i < (size_t)96 * 96 * 3; i++) diff += fabs((double)a[i] - b[i]);
        diff /= 96.0 * 96.0 * 3.0;
        CHECK(diff < 0.03, "instâncias: CPU x GPU %.4f", diff);
    }
    free(a);
    free(b);
    scene_clear(&s);
}

// Color over Life and Size over Life with every render: spheres and instanced meshes without a material take the
// module's color (the default surface with the particle's color), Particle Info's Color and Object Info's Color read
// it in a material; CPU and GPU. The Sparks preset with a sphere as the render object (the user's case).
static void test_particles_color_life(void) {
    printf("Partículas: Cor e Tamanho ao longo da vida no render\n");
    static Scene s;
    empty_scene(&s);
    s.render.max_bounces = 0;
    int em = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[em].hide_render = true;
    int sys = particles_add_system(&s, em);
    particles_apply_preset(&s, sys, PART_PRESET_SPARKS);
    s.objects[em].slot_count = 0; // no material on the emitter (Sparks gives it the Spark one)
    int sun = scene_add_light_type(&s, v3(0, 0, 5), LIGHT_SUN); // the diffuse default lit from above (the world black)
    s.objects[sun].light_power_w = 3.0f;
    ParticleSettings* ps = pt_settings(&s, sys);
    ps->count = 60;
    ps->frame_start = ps->frame_end = 1.0f;
    ps->lifetime = 10.0f;
    ps->lifetime_random = 0.0f;
    ps->physics_type = PART_PHYS_NONE; // they stay where they are born: age 0.5 at frame 6
    ps->emit_from = PART_FROM_FACE;
    ps->particle_size = 0.12f;
    ParticleModule* cm = NULL;
    for (int k = 0; k < ps->module_count; k++)
        if (ps->modules[k].type == PK_MOD_COLOR_LIFE) cm = &ps->modules[k];
    CHECK(cm != NULL, "Faíscas: tem Cor ao longo da vida");
    if (!cm) {
        scene_clear(&s);
        return;
    }
    cm->p[0] = 1.0f, cm->p[1] = 0.0f, cm->p[2] = 0.0f; // red at birth
    cm->p[3] = 0.0f, cm->p[4] = 0.0f, cm->p[5] = 1.0f; // blue at death
    int sphere = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(10, 0, 0));
    s.objects[sphere].hide_render = true;
    ps->render_type = PART_RENDER_OBJECT;
    ps->instance_object = sphere;
    ps->instance_scale = 1.0f;
    particles_touch(&s, sys);
    s.frame_current = 6;
    pt_eval(&s, 6);
    const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
    int n = 0, dropped = 0;
    ParticleInstance* inst = particles_render_instances(&s, true, &n, 1u << 30, &dropped);
    bool col_ok = n == 60, size_ok = n == 60;
    for (int i = 0; inst && i < n; i++) {
        col_ok = col_ok && inst[i].particle && inst[i].particle_color && fabsf(inst[i].info[KINFO_PART_COLOR] - 0.5f) < 1e-4f &&
                 fabsf(inst[i].info[KINFO_PART_COLOR + 1]) < 1e-4f && fabsf(inst[i].info[KINFO_PART_COLOR + 2] - 0.5f) < 1e-4f;
        // Size over Life (Sparks: 1 -> 0.2): 0.6 of the size at half the life; the sphere's radius 1
        float sx = v3_len(v3(inst[i].m.m[0], inst[i].m.m[1], inst[i].m.m[2]));
        size_ok = size_ok && fabsf(sx - rt->vel[(size_t)i * 4 + 3] * 0.6f) < 1e-4f;
    }
    CHECK(col_ok, "instâncias: a cor do módulo no registro da partícula (metade: roxo) (%d)", n);
    CHECK(size_ok, "instâncias: Tamanho ao longo da vida na escala");
    free(inst);
    RenderCamera cam = cam_down(v3(0, 0, 5), 1.2f, 64, 64);
    // the brightest pixels' color (a diffuse sphere under the white world: its base color times the light)
    for (int pass = 0; pass < 4; pass++) {
        const char* what = pass == 0 ? "sem material (padrão com a cor da partícula)"
                         : pass == 1 ? "Informações da partícula > Cor numa emissão"
                         : pass == 2 ? "Informações do objeto > Cor numa emissão"
                                     : "esferas (Halo) sem material";
        if (pass == 1 || pass == 2) {
            int m = mat_new(&s, pass == 1 ? "PCor" : "OCor");
            NodeTree* t = s.materials[m].tree;
            int o = nadd(t, NODE_OUTPUT_MATERIAL), e = nadd(t, NODE_EMISSION);
            int info = nadd(t, pass == 1 ? NODE_PARTICLE_INFO : NODE_OBJECT_INFO);
            nlink(t, info, pass == 1 ? 8 : 1, e, 0);
            t->nodes[e].in[1][0] = 1.0f;
            nlink(t, e, 0, o, 0);
            s.objects[sphere].slot_count = 0;
            object_set_material(&s.objects[sphere], m);
        }
        if (pass == 3) {
            ps = pt_settings(&s, sys);
            ps->render_type = PART_RENDER_HALO;
            ps->material_slot = 3; // nothing there
            particles_touch(&s, sys);
            pt_eval(&s, 6);
        }
        float* img[2] = { cpu_image(&s, &cam, 16), gpu_image(&s, &cam, 16, NULL) };
        for (int d = 0; d < 2; d++) {
            if (!img[d]) continue;
            double r = 0, g = 0, b = 0, rmax = 0;
            int lit = 0;
            for (int k = 0; k < 64 * 64; k++) {
                float* p = img[d] + k * 3;
                if (p[0] + p[2] < 0.05f) continue;
                r += p[0], g += p[1], b += p[2], lit++;
                rmax = fmax(rmax, p[0]);
            }
            bool ok = lit > 20 && fabs(r / lit - b / lit) < 0.04 * (r / lit) && g / lit < 0.02 * (r / lit);
            if (pass == 1 || pass == 2) ok = ok && fabs(rmax - 0.5) < 0.03; // emission strength 1: the color itself (inside)
            CHECK(ok, "%s %s: roxo (%.3f %.3f %.3f, %d px)", d ? "GPU" : "CPU", what, lit ? r / lit : 0, lit ? g / lit : 0,
                  lit ? b / lit : 0, lit);
        }
        free(img[0]), free(img[1]);
    }
    scene_clear(&s);
}

void test_particles_gpu(GpuDevice* dev) {
    printf("Partículas: CPU x GPU\n");
    PartGpuDevice d;
    if (!part_gpu_init(&d, dev->gpu, dev->device, dev->queue, dev->family)) {
        CHECK(false, "pipeline das partículas: %s", d.error);
        return;
    }
    Scene s;
    // gravity, drag, a force field and a wind: smooth, the two stay within float rounding
    int sys = pt_ref_scene(&s, "force");
    ParticleSettings* ps = pt_settings(&s, sys);
    ps->count = 20000;
    ps->emit_from = PART_FROM_VERT;
    ps->factor_random = 1.0f;
    ps->drag_factor = 0.5f;
    particles_touch(&s, sys);
    pt_compare_gpu(&d, &s, sys, 30, 1e-4f, 1e-3f, 0, "campos");
    scene_clear(&s);
    // the rich scene: faces, rotations, turbulence, noise, collisions (a few may bounce differently)
    sys = pt_rich_scene(&s, 20000);
    // collisions, rotations, noise, without the turbulence: as close as the fields
    ParticleSettings* rps = pt_settings(&s, sys);
    ParticleModule turb = rps->modules[0];
    rps->module_count = 0;
    particles_touch(&s, sys);
    pt_compare_gpu(&d, &s, sys, 30, 1e-4f, 1e-2f, 1, "colisões");
    // with the curl noise turbulence: a chaotic flow (nearby paths part exponentially), so a few particles drift apart
    // from float rounding; the rest stay together
    rps->modules[0] = turb;
    rps->module_count = 1;
    particles_touch(&s, sys);
    pt_compare_gpu(&d, &s, sys, 30, 1e-3f, 2.0f, 30, "turbulência");
    // GPU determinism: 30, back to 12 (checkpoint), 30 again
    ParticleRuntime* rt = particles_runtime_of(&s, sys);
    size_t n4 = (size_t)rt->count * 4;
    float* a = malloc(sizeof *a * n4);
    memcpy(a, rt->pos, sizeof *a * n4);
    part_gpu_sync(&d, &s, sys, 12.0f, NULL);
    part_gpu_sync(&d, &s, sys, 30.0f, NULL);
    rt = particles_runtime_of(&s, sys);
    CHECK(memcmp(a, rt->pos, sizeof *a * n4) == 0, "GPU: 30 -> 12 -> 30 igual");
    free(a);
    scene_clear(&s);
    // Collisions between particles: a column of spheres falling on the ground (smooth: within float rounding)
    {
        scene_init_empty(&s);
        vec3 col[10];
        for (int k = 0; k < 10; k++) col[k] = v3(0.0f, 0.0f, 0.3f + 0.21f * (float)k);
        int em = pt_mesh_object(&s, "Coluna", col, 10, NULL, 0, v3(0, 0, 0));
        pt_ground(&s, 0.0f, 0.0f, 0.5f, false);
        sys = particles_add_system(&s, em);
        ps = pt_settings(&s, sys);
        ps->count = 10;
        ps->frame_start = ps->frame_end = 1.0f;
        ps->lifetime = 500.0f;
        ps->emit_from = PART_FROM_VERT;
        ps->normal_factor = 0.0f;
        ps->particle_size = 0.1f;
        ps->subframes = 3;
        ps->use_self_collision = true;
        ps->pcol_iterations = 8;
        ps->pcol_restitution = 0.2f;
        s.particles.systems[sys].use_gpu = false; // the CPU reference first
        particles_touch(&s, sys);
        pt_compare_gpu(&d, &s, sys, 40, 1e-3f, 5e-3f, 0, "contatos: coluna sobre o chão");
        // the same column of cubes by their shapes (the pipeline with the shapes' code), turning
        int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, -5));
        s.objects[cube].scale = v3(0.08f, 0.08f, 0.08f);
        ps = pt_settings(&s, sys);
        ps->render_type = PART_RENDER_OBJECT;
        ps->instance_object = cube;
        ps->use_scale_instance = true;
        ps->use_rotations = true;
        ps->pcol_shape = PCOL_SHAPE_OBJECT;
        ps->pcol_spheres = 8;
        particles_touch(&s, sys);
        // a stack of cubes made of spheres amplifies the rounding (about 2x per frame once they touch): compared at
        // the first contacts
        pt_compare_gpu(&d, &s, sys, 10, 1e-3f, 1e-3f, 0, "contatos: coluna de cubos pela forma");
        scene_clear(&s);
    }
    // a crowd: the rich scene with its particles colliding. Thousands of contacts make it chaotic: the rounding
    // difference (3e-5 m at frame 4) grows tenfold every ~4 frames, so the two are compared while the contacts start
    // (frame 8) and the GPU against itself after
    sys = pt_rich_scene(&s, 20000);
    rps = pt_settings(&s, sys);
    rps->module_count = 0;
    rps->use_self_collision = true;
    rps->particle_size = 0.06f;
    rps->pcol_restitution = 0.3f;
    particles_touch(&s, sys);
    pt_compare_gpu(&d, &s, sys, 8, 1e-3f, 1e-3f, 0, "contatos: multidão");
    part_gpu_sync(&d, &s, sys, 30.0f, NULL);
    rt = particles_runtime_of(&s, sys);
    n4 = (size_t)rt->count * 4;
    a = malloc(sizeof *a * n4);
    memcpy(a, rt->pos, sizeof *a * n4);
    part_gpu_sync(&d, &s, sys, 12.0f, NULL);
    part_gpu_sync(&d, &s, sys, 30.0f, NULL);
    rt = particles_runtime_of(&s, sys);
    CHECK(memcmp(a, rt->pos, sizeof *a * n4) == 0, "GPU com contatos: 30 -> 12 -> 30 igual (determinístico)");
    free(a);
    scene_clear(&s);
    vkDeviceWaitIdle(dev->device);
    part_gpu_destroy(&d);
    test_particles_render();
    test_particles_color_life();
}

// .tlend v36: settings with modules and an expression, two systems (one of them on another emitter), a force field, a
// collider with its settings, the gravity; and the same state after loading (the simulation is made again).
#include "fileio.h"
static void test_particles_file(void) {
    printf("Partículas: .tlend v36\n");
    Scene s;
    int sys = pt_rich_scene(&s, 800);
    ParticleSettings* ps = pt_settings(&s, sys);
    ParticleModule* m = &ps->modules[ps->module_count++];
    particle_module_defaults(m, PK_MOD_EXPRESSION);
    snprintf(ps->expression, sizeof ps->expression, "vz = vz + 0.1\npx = px");
    ps->display_method = PART_DISPLAY_CROSS;
    s.particles.systems[sys].cache.frame_end = 120;
    s.particles.systems[sys].use_gpu = false;
    snprintf(s.particles.systems[sys].name, sizeof s.particles.systems[sys].name, "Faíscas");
    int other = pt_mesh_object(&s, "Outro", (vec3[]){ { 0, 0, 0 } }, 1, NULL, 0, v3(3, 0, 0));
    int sys2 = particles_add_system(&s, other);
    s.particles.systems[sys2].settings = s.particles.systems[sys].settings; // shared settings
    particles_count_users(&s);
    for (int i = 0; i < s.particles.settings_cap; i++)
        if (s.particles.settings[i].used && s.particles.settings[i].users == 0) s.particles.settings[i].used = false;
    s.gravity = v3(0.5f, 0, -3.7f);
    pt_eval(&s, 20);
    const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
    size_t n4 = (size_t)rt->count * 4;
    float* pos = malloc(sizeof *pos * n4);
    memcpy(pos, rt->pos, sizeof *pos * n4);
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, "particles_test.tlend", err, sizeof err), "salvar: %s", err);
    Scene b;
    scene_init_empty(&b);
    CHECK(scene_load_file(&b, NULL, "particles_test.tlend", err, sizeof err), "abrir: %s", err);
    CHECK(b.particles.count == 2, "2 sistemas (%d)", b.particles.count);
    int users = 0;
    for (int i = 0; i < b.particles.settings_cap; i++) users += b.particles.settings[i].used;
    CHECK(users == 1 && b.particles.count == 2 && b.particles.systems[0].settings == b.particles.systems[1].settings,
          "ajustes compartilhados: %d", users);
    if (b.particles.count == 2) {
        const ParticleSettings* a = &s.particles.settings[s.particles.systems[sys].settings];
        const ParticleSettings* c = &b.particles.settings[b.particles.systems[0].settings];
        ParticleSettings x = *a, y = *c;
        x.users = y.users = 0;
        CHECK(memcmp(&x, &y, sizeof x) == 0, "ajustes iguais (nome %s, expressão \"%s\")", c->name, c->expression);
        CHECK(strcmp(b.particles.systems[0].name, "Faíscas") == 0 && b.particles.systems[0].cache.frame_end == 120 &&
                  !b.particles.systems[0].use_gpu && b.particles.systems[0].uid == s.particles.systems[sys].uid,
              "sistema: %s", b.particles.systems[0].name);
    }
    CHECK(fabsf(b.gravity.x - 0.5f) < 1e-6f && fabsf(b.gravity.z + 3.7f) < 1e-6f, "gravidade");
    int nf = 0, nc = 0;
    for (int i = 0; i < b.object_count; i++) {
        if (b.objects[i].field.type != FIELD_NONE) {
            nf++;
            CHECK(memcmp(&b.objects[i].field, &s.objects[i].field, sizeof(PhysField)) == 0, "campo de força igual");
        }
        if (b.objects[i].collision.use) {
            nc++;
            CHECK(memcmp(&b.objects[i].collision, &s.objects[i].collision, sizeof(PhysCollision)) == 0, "colisão igual");
            CHECK(mods_find(&b, i, MOD_COLLISION) >= 0, "item Collision na pilha");
        }
    }
    CHECK(nf == 1 && nc == 1, "1 campo e 1 colisor (%d, %d)", nf, nc);
    mods_sync(&b);
    int items = 0;
    for (int i = 0; i < b.mods.count; i++) items += b.mods.items[i].type == MOD_PARTICLE_SYSTEM;
    CHECK(items == 2, "itens dos sistemas na pilha (%d)", items);
    pt_eval(&b, 20);
    double worst = 0.0;
    CHECK(pt_same_state(particles_runtime_peek(&b, 0), pos, particles_runtime_peek(&s, sys)->vel, 800, &worst),
          "a simulação depois de abrir é a mesma (%.3g)", worst);
    free(pos);
    scene_clear(&b);
    scene_clear(&s);
    // a file of the version before (no particle lines) opens with no particles and Blender's gravity
    Scene c;
    scene_init_default(&c);
    CHECK(scene_save_file(&c, &v, "particles_test.tlend", err, sizeof err), "salvar sem partículas");
    scene_clear(&c);
    scene_init_empty(&c);
    CHECK(scene_load_file(&c, NULL, "particles_test.tlend", err, sizeof err) && c.particles.count == 0 && c.use_gravity &&
              c.gravity.z == -9.81f,
          "arquivo sem partículas: %s", err);
    scene_clear(&c);
    tl_remove_file("particles_test.tlend");
}

// --- Collisions between particles (particles_collide.c, kernel/particle_contact.h) --------------------------------------

// A system of n particles born at frame 1 (one per vertex of an emitter of n points), simulated by hand: the state at
// frame 1, then the positions and velocities the test sets, then particles_step_frame.
static int pc_scene(Scene* s, int n, float size) {
    scene_init_empty(s);
    s->use_gravity = false;
    vec3* v = malloc(sizeof *v * (size_t)n);
    for (int i = 0; i < n; i++) v[i] = v3((float)i, 0, 0);
    int em = pt_mesh_object(s, "Emitter", v, n, NULL, 0, v3(0, 0, 0));
    free(v);
    int sys = particles_add_system(s, em);
    ParticleSettings* ps = pt_settings(s, sys);
    ps->count = n;
    ps->frame_start = ps->frame_end = 1.0f;
    ps->lifetime = 1000.0f;
    ps->emit_from = PART_FROM_VERT;
    ps->normal_factor = 0.0f;
    ps->integrator = PK_INT_EULER;
    ps->particle_size = size;
    ps->use_self_collision = true;
    ps->pcol_friction = 0.0f;
    ps->pcol_iterations = 4;
    s->particles.systems[sys].use_gpu = false;
    s->particles.systems[sys].cache.frame_end = 400;
    return sys;
}

static ParticleRuntime* pc_start(Scene* s, int sys) {
    pt_eval(s, 1);
    particles_state_at(s, sys, 1.0f);
    return particles_runtime_of(s, sys);
}

static void pc_set(ParticleRuntime* rt, int p, vec3 x, vec3 v) {
    float* a = rt->pos + (size_t)p * 4;
    float* b = rt->vel + (size_t)p * 4;
    a[0] = x.x, a[1] = x.y, a[2] = x.z;
    b[0] = v.x, b[1] = v.y, b[2] = v.z;
}
static vec3 pc_x(const ParticleRuntime* rt, int p) { return v3(rt->pos[p * 4], rt->pos[p * 4 + 1], rt->pos[p * 4 + 2]); }
static vec3 pc_v(const ParticleRuntime* rt, int p) { return v3(rt->vel[p * 4], rt->vel[p * 4 + 1], rt->vel[p * 4 + 2]); }

static double pc_energy(const ParticleRuntime* rt) {
    double e = 0.0;
    for (int p = 0; p < rt->count; p++) e += 0.5 * v3_dot(pc_v(rt, p), pc_v(rt, p));
    return e;
}

static void test_particles_collide_pair(void) {
    printf("Partículas: colisão entre duas esferas\n");
    for (int k = 0; k < 2; k++) {
        float e = k ? 0.0f : 1.0f;
        Scene s;
        int sys = pc_scene(&s, 2, 0.1f);
        pt_settings(&s, sys)->pcol_restitution = e;
        ParticleRuntime* rt = pc_start(&s, sys);
        pc_set(rt, 0, v3(-0.5f, 0, 0), v3(1, 0, 0));
        pc_set(rt, 1, v3(0.5f, 0, 0), v3(-1, 0, 0));
        double e0 = pc_energy(rt);
        float min_d = 1e9f;
        for (int f = 0; f < 30; f++) {
            particles_step_frame(&s, sys);
            rt = particles_runtime_of(&s, sys);
            min_d = fminf(min_d, v3_len(v3_sub(pc_x(rt, 0), pc_x(rt, 1))));
        }
        double e1 = pc_energy(rt);
        vec3 v0 = pc_v(rt, 0), v1 = pc_v(rt, 1);
        if (k == 0) {
            CHECK(fabs(e1 / e0 - 1.0) < 0.01 && v0.x < -0.98f && v1.x > 0.98f,
                  "elasticidade 1: as velocidades trocam (%.3f %.3f), energia %.4f", v0.x, v1.x, e1 / e0);
        } else {
            CHECK(e1 / e0 < 0.01 && fabsf(v0.x - v1.x) < 0.01f, "elasticidade 0: param juntas (%.3f %.3f), energia %.4f", v0.x, v1.x,
                  e1 / e0);
        }
        CHECK(min_d > 0.2f * 0.9f, "elasticidade %.0f: não se atravessam (menor distância %.3f, raios somam 0,2)", e, min_d);
        scene_clear(&s);
    }
    // a glancing contact: the momentum is kept, the spheres go off sideways
    Scene s;
    int sys = pc_scene(&s, 2, 0.1f);
    ParticleSettings* ps = pt_settings(&s, sys);
    ps->pcol_restitution = 1.0f;
    ParticleRuntime* rt = pc_start(&s, sys);
    pc_set(rt, 0, v3(-0.5f, 0.05f, 0), v3(1, 0, 0));
    pc_set(rt, 1, v3(0.5f, -0.05f, 0), v3(-1, 0, 0));
    vec3 p0 = v3_add(pc_v(rt, 0), pc_v(rt, 1));
    for (int f = 0; f < 30; f++) particles_step_frame(&s, sys);
    rt = particles_runtime_of(&s, sys);
    vec3 p1 = v3_add(pc_v(rt, 0), pc_v(rt, 1));
    CHECK(v3_len(v3_sub(p0, p1)) < 1e-4f && fabsf(pc_v(rt, 0).y) > 0.1f, "contato de raspão: momento conservado, desvio em Y (%.3f)",
          pc_v(rt, 0).y);
    scene_clear(&s);
}

// A column of spheres on a ground collider under gravity: it settles without the spheres going through each other or
// the ground.
static void test_particles_collide_stack(void) {
    printf("Partículas: pilha de esferas sobre um chão\n");
    Scene s;
    int sys = pc_scene(&s, 10, 0.1f);
    s.use_gravity = true;
    pt_ground(&s, 0.0f, 0.0f, 0.5f, false);
    ParticleSettings* ps = pt_settings(&s, sys);
    ps->subframes = 3;
    ps->pcol_iterations = 8;
    ps->pcol_restitution = 0.0f;
    ps->pcol_friction = 0.5f;
    ParticleRuntime* rt = pc_start(&s, sys);
    for (int p = 0; p < 10; p++) pc_set(rt, p, v3(0, 0, 0.1f + 0.21f * (float)p), v3(0, 0, 0)); // aligned: it stands
    float worst = 0.0f, low = 1e9f;
    for (int f = 0; f < 100; f++) {
        particles_step_frame(&s, sys);
        rt = particles_runtime_of(&s, sys);
        for (int a = 0; a < 10; a++) {
            low = fminf(low, pc_x(rt, a).z);
            for (int b = a + 1; b < 10; b++) worst = fmaxf(worst, 0.2f - v3_len(v3_sub(pc_x(rt, a), pc_x(rt, b))));
        }
    }
    float top = pc_x(rt, 9).z, speed = 0.0f; // at rest: slower than gravity gives in two substeps
    for (int p = 0; p < 10; p++) speed = fmaxf(speed, v3_len(pc_v(rt, p)));
    CHECK(worst < 0.2f * 0.05f, "a pilha não se atravessa (maior sobreposição %.4f m, 5%% dos diâmetros = 0,01)", worst);
    CHECK(low > 0.1f * 0.9f, "nem o chão (centro mais baixo %.4f, raio 0,1)", low);
    CHECK(top > 1.85f && top < 1.95f && speed < 2.0f * 9.81f * 0.01f, "a pilha fica em pé e parada (topo %.3f de 1,9, velocidade %.4f)", top,
          speed);
    scene_clear(&s);
}

// Object shapes: two cubes as particles stop at the cube's width (spheres of 0.1 would at 0.2), and the set of spheres
// of a few meshes against their surfaces.
static void test_particles_collide_shapes(void) {
    printf("Partículas: colisão pela forma do objeto\n");
    Scene s;
    int sys = pc_scene(&s, 2, 1.0f);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, -5));
    s.objects[cube].scale = v3(0.15f, 0.15f, 0.15f); // 0.3 m wide
    ParticleSettings* ps = pt_settings(&s, sys);
    ps->render_type = PART_RENDER_OBJECT;
    ps->instance_object = cube;
    ps->use_scale_instance = true;
    ps->pcol_shape = PCOL_SHAPE_OBJECT;
    ps->pcol_spheres = 16;
    ps->pcol_restitution = 0.0f;
    ParticleRuntime* rt = pc_start(&s, sys);
    pc_set(rt, 0, v3(-0.6f, 0, 0), v3(1, 0, 0));
    pc_set(rt, 1, v3(0.6f, 0, 0), v3(-1, 0, 0));
    for (int f = 0; f < 40; f++) {
        particles_step_frame(&s, sys);
        rt = particles_runtime_of(&s, sys);
    }
    rt = particles_runtime_of(&s, sys);
    float d = v3_len(v3_sub(pc_x(rt, 0), pc_x(rt, 1)));
    CHECK(fabsf(d - 0.3f) < 0.03f, "cubos de 0,3 m param a %.3f m um do outro (forma por %d esferas)", d,
          pks_int(&(PKGlobals){ rt->sys, NULL }, PKS_COL_SHAPES) ? 16 : 0);
    scene_clear(&s);
    // the sphere sets of a cube, a sphere and a torus
    static const int prims[3] = { PRIM_CUBE, PRIM_UV_SPHERE, PRIM_TORUS };
    static const char* names[3] = { "cubo", "esfera", "toro" };
    for (int k = 0; k < 3; k++) {
        Mesh m;
        memset(&m, 0, sizeof m);
        mesh_build_primitive(&m, prims[k]);
        vec3* tris = malloc(sizeof *tris * 3 * m.tri_count);
        for (uint32_t t = 0; t < m.tri_count; t++)
            for (int c = 0; c < 3; c++) {
                const float* p = m.rverts[m.rindices[t * 3 + c]].pos;
                tris[t * 3 + c] = v3(p[0], p[1], p[2]);
            }
        float err4 = 0, err16 = 0, cov16 = 0;
        for (int n = 4; n <= 32; n *= 2) {
            ShapeSpheres sh;
            double t0 = tl_time_seconds();
            shape_spheres_build(tris, (int)m.tri_count, n, 24, &sh);
            double ms = (tl_time_seconds() - t0) * 1e3;
            printf("  %s, %2d esferas: erro médio %.3f, pior %.3f, cobertura %.2f (%d esferas, %.1f ms)\n", names[k], n, sh.err_mean,
                   sh.err_max, sh.coverage, sh.count, ms);
            if (n == 4) err4 = sh.err_mean;
            if (n == 16) err16 = sh.err_mean, cov16 = sh.coverage;
        }
        CHECK(err16 <= err4 + 1e-4f && err16 < 0.15f && cov16 > 0.8f, "%s: 16 esferas cobrem (erro %.3f, cobertura %.2f)", names[k],
              err16, cov16);
        free(tris);
        mesh_free(&m);
    }
}

// Another system's particles as obstacles: a moving particle stops on a still one of another system, which doesn't move
static void test_particles_collide_others(void) {
    printf("Partículas: colisão com outro sistema\n");
    Scene s;
    int a = pc_scene(&s, 1, 0.1f);
    int em2 = pt_mesh_object(&s, "Outro", (vec3[]){ { 0, 0, 0 } }, 1, NULL, 0, v3(0, 0, 0));
    int b = particles_add_system(&s, em2);
    ParticleSettings* pb = pt_settings(&s, b);
    pb->count = 1;
    pb->frame_start = pb->frame_end = 1.0f;
    pb->lifetime = 1000.0f;
    pb->emit_from = PART_FROM_VERT;
    pb->normal_factor = 0.0f;
    pb->physics_type = PART_PHYS_NONE; // follows its emitter: still at the origin
    pb->particle_size = 0.1f;
    s.particles.systems[b].use_gpu = false;
    // b must come first (the systems a system collides with are earlier in the list)
    ParticleSystem tmp = s.particles.systems[a];
    s.particles.systems[a] = s.particles.systems[b];
    s.particles.systems[b] = tmp;
    int sa = b, sb = a;
    ParticleSystem* sys = &s.particles.systems[sa];
    sys->collide_with[0] = s.particles.systems[sb].uid;
    sys->collide_with_count = 1;
    ParticleSettings* ps = pt_settings(&s, sa);
    ps->use_self_collision = false;
    pt_eval(&s, 1);
    particles_state_at(&s, sb, 1.0f);
    ParticleRuntime* rt = pc_start(&s, sa);
    pc_set(rt, 0, v3(-0.6f, 0, 0), v3(1, 0, 0));
    for (int f = 0; f < 30; f++) {
        particles_step_frame(&s, sa);
        rt = particles_runtime_of(&s, sa);
    }
    vec3 x = pc_x(rt, 0);
    const ParticleRuntime* rb = particles_runtime_peek(&s, sb);
    CHECK(x.x < -0.18f && x.x > -0.25f && rb && fabsf(rb->pos[0]) < 1e-6f, "para no obstáculo (x %.3f; o outro em %.4f)", x.x,
          rb ? rb->pos[0] : 99.0f);
    scene_clear(&s);
}

// The cache: a frame reached step by step, from a checkpoint and from scratch is the same, bit for bit
static void test_particles_collide_determinism(void) {
    printf("Partículas: colisão determinística\n");
    Scene s;
    int sys = pt_rich_scene(&s, 3000);
    ParticleSettings* ps = pt_settings(&s, sys);
    ps->use_self_collision = true;
    ps->pcol_restitution = 0.4f;
    ps->particle_size = 0.08f;
    s.particles.systems[sys].use_gpu = false;
    pt_eval(&s, 40);
    const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
    size_t n4 = (size_t)rt->count * 4;
    float* pos = malloc(sizeof *pos * n4);
    float* vel = malloc(sizeof *vel * n4);
    memcpy(pos, rt->pos, sizeof *pos * n4);
    memcpy(vel, rt->vel, sizeof *vel * n4);
    pt_eval(&s, 10);
    pt_eval(&s, 40); // from the cache at 10 (or a checkpoint)
    rt = particles_runtime_peek(&s, sys);
    double w1 = 0, w2 = 0;
    bool same = pt_same_state(rt, pos, vel, rt->count, &w1);
    particles_cache_clear(&s, sys);
    pt_eval(&s, 40); // from scratch
    rt = particles_runtime_peek(&s, sys);
    same = pt_same_state(rt, pos, vel, rt->count, &w2) && same;
    CHECK(same, "quadro 40 igual passo a passo, do cache e do zero (%g %g)", w1, w2);
    free(pos);
    free(vel);
    scene_clear(&s);
}

// Particles instancing a collection (Blender's Render As Collection): the pick in turn, at random, by the counts, the
// whole collection; the instance matrix (Object Rotation / Scale, the particle size and rotation)
static void test_particles_collection(void) {
    printf("Partículas: instâncias de uma coleção\n");
    Scene s;
    int sys = pc_scene(&s, 3000, 0.1f);
    ParticleSettings* ps = pt_settings(&s, sys);
    ps->use_self_collision = false;
    ps->physics_type = PART_PHYS_NONE;
    scene_colls_ensure(&s);
    int k = scene_coll_new(&s, 0, "Pedras");
    int obj[3];
    for (int i = 0; i < 3; i++) {
        obj[i] = scene_add_primitive(&s, PRIM_CUBE, v3((float)i * 3.0f, 0, -10));
        scene_coll_move_object(&s, obj[i], k);
    }
    s.objects[obj[1]].rot = v3(0, 0, 0.7f);
    s.objects[obj[1]].scale = v3(2, 2, 2);
    s.colls.items[k].instance_offset = v3(3, 0, -10);
    ps->render_type = PART_RENDER_COLLECTION;
    ps->instance_collection = k;
    particles_settings_touch(&s, s.particles.systems[sys].settings);
    for (int mode = 0; mode < 4; mode++) {
        ps->use_collection_pick_random = mode == 1 || mode == 3;
        ps->use_collection_count = mode >= 2;
        ps->inst_weight_count = 0;
        if (mode >= 2) {
            ps->inst_weights[0] = (PartInstWeight){ obj[0], 1 };
            ps->inst_weights[1] = (PartInstWeight){ obj[1], 2 };
            ps->inst_weights[2] = (PartInstWeight){ obj[2], 0 };
            ps->inst_weight_count = 3;
        }
        particles_settings_touch(&s, s.particles.systems[sys].settings);
        pt_eval(&s, 2);
        int n = 0, dropped = 0;
        ParticleInstance* inst = particles_render_instances(&s, true, &n, 1u << 30, &dropped);
        int cnt[3] = { 0 };
        bool order = true;
        for (int i = 0; i < n; i++)
            for (int j = 0; j < 3; j++)
                if (inst[i].object == obj[j]) {
                    cnt[j]++;
                    if (mode == 0 && j != i % 3) order = false;
                }
        int again = 0;
        ParticleInstance* inst2 = particles_render_instances(&s, true, &again, 1u << 30, &dropped);
        bool same = again == n && memcmp(inst, inst2, sizeof *inst * (size_t)n) == 0;
        free(inst2);
        static const char* names[4] = { "em sequência", "aleatório", "contagens em sequência", "contagens aleatório" };
        if (mode == 0) CHECK(n == 3000 && order, "%s: p %% 3 (%d instâncias)", names[mode], n);
        if (mode == 1)
            CHECK(n == 3000 && abs(cnt[0] - 1000) < 120 && abs(cnt[1] - 1000) < 120 && abs(cnt[2] - 1000) < 120 && same,
                  "%s: um terço de cada, igual de novo (%d %d %d)", names[mode], cnt[0], cnt[1], cnt[2]);
        if (mode == 2) CHECK(cnt[0] == 1000 && cnt[1] == 2000 && cnt[2] == 0, "%s: 1:2:0 exato (%d %d %d)", names[mode], cnt[0], cnt[1], cnt[2]);
        if (mode == 3)
            CHECK(abs(cnt[1] - 2 * cnt[0]) < 200 && cnt[2] == 0 && same, "%s: ~1:2:0 (%d %d %d)", names[mode], cnt[0], cnt[1], cnt[2]);
        // the instance matrix: the particle at its place, Object Scale kept, Object Rotation dropped (Blender's defaults)
        if (mode == 0) {
            const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
            mat4 m = inst[1].m; // particle 1 shows obj[1] (scale 2, turned)
            float sz = rt->vel[4 + 3];
            vec3 x = v3(m.m[0], m.m[1], m.m[2]);
            CHECK(fabsf(m.m[12] - rt->pos[4]) < 1e-5f && fabsf(v3_len(x) - 2.0f * sz) < 1e-4f && fabsf(x.y) < 1e-5f,
                  "matriz: na partícula, escala do objeto x tamanho, sem a rotação do objeto");
            ps->use_rotation_instance = true;
            free(inst);
            inst = particles_render_instances(&s, true, &n, 1u << 30, &dropped);
            x = v3(inst[1].m.m[0], inst[1].m.m[1], inst[1].m.m[2]);
            CHECK(fabsf(x.y - 2.0f * sz * sinf(0.7f)) < 1e-4f, "Rotação do objeto: a do objeto (%.4f)", x.y);
            ps->use_rotation_instance = false;
        }
        free(inst);
    }
    // the whole collection: every object at each particle, where it is in the collection from the instance offset
    ps->use_whole_collection = true;
    particles_settings_touch(&s, s.particles.systems[sys].settings);
    pt_eval(&s, 2);
    int n = 0, dropped = 0;
    ParticleInstance* inst = particles_render_instances(&s, true, &n, 1u << 30, &dropped);
    const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
    float sz = rt->vel[3];
    CHECK(n == 9000 && fabsf(inst[2].m.m[12] - (rt->pos[0] + (6.0f - 3.0f) * sz)) < 1e-4f,
          "coleção inteira: 3 por partícula, a 3ª no seu lugar (%d)", n);
    free(inst);
    scene_clear(&s);
}

static void test_particles_collide_all(void) {
    test_particles_collide_pair();
    test_particles_collide_stack();
    test_particles_collide_shapes();
    test_particles_collide_others();
    test_particles_collide_determinism();
}

void test_particles_all(void) {
    test_particles_file();
    test_particles_blender();
    test_particles_determinism();
    test_particles_features();
    test_particles_physics_api();
    test_particles_collide_all();
    test_particles_collection();
}

// bench-particles [millions] [cpu]: one system of N million particles from a grid emitter with turbulence, a wind field
// and a ground collider; times the CPU steps (and the GPU's in test_particles_gpu).
static int bench_particles(double millions, const char* variant) {
    Scene s;
    int sys = pt_rich_scene(&s, (int)(millions * 1e6));
    ParticleSettings* ps = pt_settings(&s, sys);
    if (variant && strcmp(variant, "simple") == 0) { // gravity and drag only
        ps->module_count = 0;
        ps->brownian_factor = 0.0f;
        for (int i = 0; i < s.object_count; i++) {
            s.objects[i].field.type = FIELD_NONE;
            s.objects[i].collision.use = false;
        }
        mods_sync(&s);
    }
    if (variant && strstr(variant, "nocoll")) {
        for (int i = 0; i < s.object_count; i++) s.objects[i].collision.use = false;
        mods_sync(&s);
    }
    if (variant && strcmp(variant, "nonoise") == 0) ps->module_count = 0;
    if (variant && strstr(variant, "contact")) { // contact, gpu-contact: every particle collides with the others
        ps->module_count = 0;
        ps->use_self_collision = true;
        ps->particle_size = getenv("TLENDER_PSIZE") ? (float)atof(getenv("TLENDER_PSIZE")) : 0.004f;
        ps->size_random = 0.0f;
        ps->pcol_iterations = getenv("TLENDER_PITER") ? atoi(getenv("TLENDER_PITER")) : 4;
        ps->pcol_restitution = 0.3f;
    }
    ps->frame_end = 10.0f;
    ps->lifetime = 1000.0f;
    ps->use_rotations = false;
    particles_touch(&s, sys);
    printf("bench-particles: %.1f M partículas, %d threads\n", millions, tl_pool_threads());
    if (variant && strncmp(variant, "gpu", 3) == 0) { // gpu, gpu-simple: the steps on the GPU (blocking, no readback)
        char err[256] = "";
        if (strcmp(variant, "gpu-simple") == 0) {
            ps->module_count = 0;
            ps->brownian_factor = 0.0f;
            for (int i = 0; i < s.object_count; i++) {
                s.objects[i].field.type = FIELD_NONE;
                s.objects[i].collision.use = false;
            }
            mods_sync(&s);
            particles_touch(&s, sys);
        }
        if (!test_gpu_device(err, sizeof err)) {
            printf("  sem GPU: %s\n", err);
            return 1;
        }
        PartGpuDevice d;
        if (!part_gpu_init(&d, g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family)) return 1;
        pt_eval(&s, 1);
        double ms = 0.0, total = 0.0;
        part_gpu_sync_ex(&d, &s, sys, 1.0f, false, &ms);
        printf("  GPU início: %.1f ms\n", ms);
        for (int f = 2; f <= 30; f++) {
            part_gpu_sync_ex(&d, &s, sys, (float)f, false, &ms);
            if (f > 12) total += ms;
        }
        printf("  GPU: %.2f ms/quadro (passo + envio e espera)\n", total / 18.0);
        part_gpu_sync_ex(&d, &s, sys, 5.0f, false, &ms);
        printf("  GPU voltar ao quadro 5: %.1f ms\n", ms);
        part_gpu_sync_ex(&d, &s, sys, 29.0f, false, &ms);
        printf("  GPU ir ao quadro 29: %.1f ms\n", ms);
        double t = tl_time_seconds();
        part_gpu_sync(&d, &s, sys, 29.0f, &ms);
        printf("  ler o quadro na CPU: %.1f ms\n", (tl_time_seconds() - t) * 1000.0);
        vkDeviceWaitIdle(g_gpu.device);
        part_gpu_destroy(&d);
        gpu_device_destroy(&g_gpu);
        scene_clear(&s);
        return 0;
    }
    double t0 = tl_time_seconds();
    pt_eval(&s, 1);
    printf("  início (nascimento de todas): %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    double total = 0.0;
    for (int f = 2; f <= 30; f++) {
        double t = tl_time_seconds();
        pt_eval(&s, f);
        double dt = tl_time_seconds() - t;
        if (f > 12) total += dt;
    }
    const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
    printf("  CPU: %.2f ms/quadro (vivas %d, cache %.0f MB a cada %d quadros)\n", total * 1000.0 / 18.0, rt->alive,
           rt->cache_bytes / 1048576.0, rt->cache_every);
    double t = tl_time_seconds();
    pt_eval(&s, 5);
    printf("  voltar ao quadro 5: %.1f ms\n", (tl_time_seconds() - t) * 1000.0);
    t = tl_time_seconds();
    pt_eval(&s, 29);
    printf("  ir ao quadro 29: %.1f ms\n", (tl_time_seconds() - t) * 1000.0);
    scene_clear(&s);
    return 0;
}

// particles-scene <file> [millions] [preset]: the default scene (cube, camera, light) with a system on the cube (the
// fountain, or the preset by number), a ground plane that collides and a wind field, for trying in the app.
static int particles_scene(const char* path, double millions, int preset) {
    Scene s;
    scene_init_default(&s);
    int cube = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) cube = i;
    if (cube < 0) {
        printf("particles-scene: a cena padrão não tem malha\n");
        return 1;
    }
    s.objects[cube].scale = v3(0.3f, 0.3f, 0.3f);
    int sys = particles_add_system(&s, cube);
    particles_apply_preset(&s, sys, preset >= 0 && preset < PART_PRESET_COUNT ? preset : PART_PRESET_FOUNTAIN);
    ParticleSettings* ps = pt_settings(&s, sys);
    if (millions > 0.0) ps->count = (int)(millions * 1e6 + 0.5);
    pt_ground(&s, -1.0f, 0.4f, 0.1f, false);
    int fw = pt_empty_field(&s, FIELD_WIND, v3(-3, 0, 0), v3(0, 1.5708f, 0));
    s.objects[fw].field.strength = 1.5f;
    particles_touch(&s, sys);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("particles-scene: %s (%d partículas, %s) %s\n", path, ps->count, particle_preset_name(preset), ok ? "" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// collections-scene <file>: a collection "Pedras" (cube, ico sphere, cone; hidden in the viewport and the render) that a
// particle system on a plane scatters at random, the rocks colliding with each other by their shapes and with the
// ground, and an empty instancing the collection, for trying in the app.
static int collections_scene(const char* path) {
    Scene s;
    scene_init_default(&s);
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) s.objects[i].selected = true;
    int freed[8];
    scene_delete_selected(&s, freed, 8); // no default cube
    int rocks = scene_coll_new(&s, 0, "Pedras");
    static const PrimitiveType prims[3] = { PRIM_CUBE, PRIM_ICO_SPHERE, PRIM_CONE };
    static const char* const names[3] = { "Pedra.cubo", "Pedra.ico", "Pedra.cone" };
    for (int k = 0; k < 3; k++) {
        int o = scene_add_primitive(&s, prims[k], v3(-4.0f + 1.2f * (float)k, 4.0f, 0.0f));
        scene_rename_object(&s, o, names[k]);
        s.objects[o].scale = v3(0.5f, 0.5f, 0.5f);
        scene_coll_move_object(&s, o, rocks);
    }
    s.colls.items[rocks].hide = true;
    s.colls.items[rocks].hide_render = true;
    int em = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 3));
    scene_rename_object(&s, em, "Emissor");
    s.objects[em].scale = v3(1.5f, 1.5f, 1.0f);
    int sys = particles_add_system(&s, em);
    ParticleSettings* ps = pt_settings(&s, sys);
    ps->count = 600;
    ps->frame_start = 1.0f;
    ps->frame_end = 60.0f;
    ps->lifetime = 250.0f;
    ps->normal_factor = 0.0f;
    ps->factor_random = 0.5f;
    ps->particle_size = 0.12f;
    ps->size_random = 0.4f;
    ps->use_rotations = true;
    ps->rotation_factor_random = 1.0f;
    ps->render_type = PART_RENDER_COLLECTION;
    ps->display_method = PART_DISPLAY_OBJECT;
    ps->instance_collection = rocks;
    ps->use_collection_pick_random = true;
    ps->use_self_collision = true;
    ps->pcol_shape = PCOL_SHAPE_OBJECT;
    ps->pcol_spheres = 8;
    ps->pcol_restitution = 0.2f;
    ps->pcol_friction = 0.5f;
    ps->subframes = 1;
    pt_ground(&s, 0.0f, 0.4f, 0.5f, false);
    int inst = scene_add_empty(&s, v3(4.0f, 4.0f, 0.0f));
    scene_rename_object(&s, inst, "Pedras.instancia");
    s.objects[inst].instance_type = OBJ_INSTANCE_COLLECTION;
    s.objects[inst].instance_collection = rocks;
    s.active = em;
    particles_touch(&s, sys);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("collections-scene: %s %s\n", path, ok ? "" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

int test_particles_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-particles") == 0) return bench_particles(argc > 2 ? atof(argv[2]) : 1.0, argc > 3 ? argv[3] : NULL);
    if (strcmp(argv[1], "collections-scene") == 0) {
        if (argc < 3) {
            printf("uso: collections-scene <arquivo>\n");
            return 1;
        }
        return collections_scene(argv[2]);
    }
    if (strcmp(argv[1], "particles-scene") == 0) {
        if (argc < 3) {
            printf("uso: particles-scene <arquivo> [milhões] [predefinição]\n");
            return 1;
        }
        return particles_scene(argv[2], argc > 3 ? atof(argv[3]) : 0.0, argc > 4 ? atoi(argv[4]) : PART_PRESET_FOUNTAIN);
    }
    test_particles_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (g_gpu_ok) {
        test_particles_gpu(&g_gpu);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    } else {
        printf("  (sem GPU: %s)\n", err);
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
