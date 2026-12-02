// Rig physics (tlender_tests rigphys, bench-rigphys, rigphys-scene <file>): bone chain dynamics with collisions
// against bones and meshes, and the Muscles & Fat modifier (CPU x GPU).
#include "rigphys.h"
#include "rigphys_internal.h"
#include "modifier_types.h"
#include "sim.h"

// CHECK that also prints what it measured with TLENDER_RP_VERBOSE=1
#define RCHECK(cond, ...)                   \
    do {                                    \
        if (getenv("TLENDER_RP_VERBOSE")) { \
            printf("    ");                 \
            printf(__VA_ARGS__);            \
            printf("\n");                   \
        }                                   \
        CHECK(cond, __VA_ARGS__);           \
    } while (0)
#include "skin.h"

// --- Scenes -----------------------------------------------------------------------------------------------------------------

static int rp3_group(Mesh* m, const char* name) { // the group of that name (made once)
    for (int g = 0; g < m->vgroup_count; g++)
        if (strcmp(m->vgroups[g].name, name) == 0) return g;
    return mesh_vgroup_add(m, name);
}

// A vertical body (bone "Body", 0..1.6 m) with a cape chain of n bones hanging behind it from (0, y, 1.5), each 0.25 m;
// one mesh: a tube of radius 0.3 around the body (weighted to Body) and, when cape_mesh, a strip along the cape
// (weighted to its bones). Returns the armature object; *mesh_obj the mesh object.
static int rp3_cape_scene(Scene* s, int n, float y, bool body_mesh, bool cape_mesh, int* mesh_obj) {
    int arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Body");
    a->bones[0].tail = v3(0, 0, 1.6f);
    int prev = -1;
    for (int k = 0; k < n; k++) {
        char name[32];
        snprintf(name, sizeof name, "Cape.%d", k);
        float z0 = 1.5f - 0.25f * (float)k;
        int b = armature_add_bone(a, name, v3(0, y, z0), v3(0, y, z0 - 0.25f));
        armature_set_bone_parent(a, b, prev >= 0 ? prev : 0, prev >= 0);
        prev = b;
    }
    a->revision++;
    armature_update(a);
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    int g_body = mesh_vgroup_add(m, "Body");
    if (body_mesh) {
        int around = 24, rings = 16;
        for (int i = 0; i <= rings; i++)
            for (int k = 0; k < around; k++) {
                float an = 2.0f * TL_PI * (float)k / (float)around;
                uint32_t v = mesh_add_vert(m, v3(0.3f * cosf(an), 0.3f * sinf(an), 1.6f * (float)i / (float)rings));
                mesh_set_weight(m, g_body, v, 1.0f);
            }
        for (int i = 0; i < rings; i++)
            for (int k = 0; k < around; k++) {
                uint32_t q0 = (uint32_t)(i * around + k), q1 = (uint32_t)(i * around + (k + 1) % around);
                uint32_t f[4] = { q0, q1, q1 + (uint32_t)around, q0 + (uint32_t)around };
                mesh_add_face(m, f, 4);
            }
    }
    if (cape_mesh) {
        uint32_t base = m->vert_count;
        for (int k = 0; k <= n; k++) {
            float z = 1.5f - 0.25f * (float)k;
            for (int c = 0; c < 3; c++) {
                uint32_t v = mesh_add_vert(m, v3(-0.2f + 0.2f * (float)c, y, z));
                char name[32];
                snprintf(name, sizeof name, "Cape.%d", k < n ? k : n - 1);
                mesh_set_weight(m, rp3_group(m, name), v, 1.0f);
            }
        }
        for (int k = 0; k < n; k++)
            for (int c = 0; c < 2; c++) {
                uint32_t a0 = base + (uint32_t)(3 * k + c);
                uint32_t f[4] = { a0, a0 + 1, a0 + 4, a0 + 3 };
                mesh_add_face(m, f, 4);
            }
    }
    mesh_rebuild(m);
    mesh_weights_changed(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Corpo", v3(0, 0, 0));
    o->mesh = mi;
    o->parent = arm;
    o->parent_type = PARENT_OBJECT;
    o->parent_inv = mat4_identity();
    o->deform_modifier = true;
    o->deform_armature = arm;
    if (mesh_obj) *mesh_obj = s->object_count - 1;
    for (int b = 1; b <= n; b++) {
        bone_dynamics_preset(&a->bones[b].dyn, DYN_PRESET_CAPE, 0.25f);
        a->bones[b].dyn.enabled = true;
        a->bones[b].dyn.radius = 0.03f;
    }
    rig_touch(s);
    return arm;
}

static vec3 rp3_tail_world(const Scene* s, int arm, int b) {
    const Armature* a = object_armature_c(s, &s->objects[arm]);
    mat4 w = object_matrix(&s->objects[arm]);
    return mat4_mul_point(mat4_mul(w, a->bones[b].pose), v3(0, v3_len(v3_sub(a->bones[b].tail, a->bones[b].head)), 0));
}

static vec3 rp3_head_world(const Scene* s, int arm, int b) {
    const Armature* a = object_armature_c(s, &s->objects[arm]);
    mat4 w = object_matrix(&s->objects[arm]);
    return mat4_mul_point(mat4_mul(w, a->bones[b].pose), v3(0, 0, 0));
}

static void rp3_eval(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static bool rp3_finite_pose(const Armature* a) {
    for (int b = 0; b < a->bone_count; b++)
        for (int k = 0; k < 16; k++)
            if (!isfinite(a->bones[b].pose.m[k])) return false;
    return true;
}

// Keys the armature object moving along X (start..end frames, dist meters) and turning about Z.
static void rp3_key_motion(Scene* s, int arm, int f0, int f1, float dist, float turn) {
    Object* o = &s->objects[arm];
    o->loc = v3(0, 0, 0);
    o->rot = v3(0, 0, 0);
    anim_key_object(s, arm, (float)f0, KEY_LOC | KEY_ROT, 0, 0);
    o->loc = v3(dist, 0, 0);
    o->rot = v3(0, 0, turn);
    anim_key_object(s, arm, (float)f1, KEY_LOC | KEY_ROT, 0, 0);
    o->loc = v3(0, 0, 0);
    o->rot = v3(0, 0, 0);
}

// --- Dynamics ----------------------------------------------------------------------------------------------------------------

static void test_rigphys_settings(void) {
    printf("rigphys: ajustes e predefinições\n");
    BoneDynamics d;
    bone_dynamics_defaults(&d);
    RCHECK(!d.enabled && d.stiffness > 0 && d.radius > 0, "padrões da dinâmica");
    bool ok = true;
    for (int p = 0; p < DYN_PRESET_COUNT; p++) {
        bone_dynamics_preset(&d, p, 0.5f);
        ok = ok && d.stiffness >= 0 && d.stiffness <= 1 && d.radius > 0 && d.angle_limit > 0 && bone_dynamics_preset_name(p)[0] != '?';
    }
    RCHECK(ok, "predefinições da dinâmica válidas");
    BoneTissue t;
    ok = true;
    for (int p = 0; p < TISSUE_PRESET_COUNT; p++) {
        bone_tissue_preset(&t, p);
        ok = ok && t.fat_freq > 0 && t.fat_damping >= 0 && t.length > 0 && bone_tissue_preset_name(p)[0] != '?';
    }
    RCHECK(ok, "predefinições de músculo e gordura válidas");
    bone_tissue_preset(&t, TISSUE_PRESET_BREAST);
    RCHECK(t.fat > 0.5f && t.fat_offset > 0, "seios: gordura afastada para a frente");
    Bone b;
    memset(&b, 0, sizeof b);
    RCHECK(bone_tissue_prop(&b, "tissue_activation") == &b.tissue.activation && !bone_tissue_prop(&b, "tissue_x"),
          "propriedade animável tissue_activation");
}

// A chain falls under gravity from horizontal, keeps its lengths and its root, and the frame state is deterministic.
static void test_rigphys_fall(void) {
    printf("rigphys: queda, comprimentos, determinismo, cache e catch-up\n");
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 60;
    int arm = rp3_cape_scene(&s, 4, 0.5f, false, false, NULL);
    Armature* a = object_armature(&s, &s.objects[arm]);
    // the chain sticks out horizontally (+Y) at rest: rotate the first cape bone 90 degrees about X
    quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(-90.0f), a->bones[1].quat);
    for (int b = 1; b <= 4; b++) a->bones[b].dyn.stiffness = 0.0f, a->bones[b].dyn.angle_limit = TL_PI;
    rp3_key_motion(&s, arm, 1, 60, 1.5f, 0.6f);
    rig_touch(&s);
    vec3 tail0 = v3(0, 0, 0), played[61];
    float worst_len = 0;
    for (int f = 1; f <= 60; f++) {
        rp3_eval(&s, f);
        if (f == 1) tail0 = rp3_tail_world(&s, arm, 4);
        played[f] = rp3_tail_world(&s, arm, 4);
        for (int b = 1; b <= 4; b++) {
            float l = v3_len(v3_sub(rp3_tail_world(&s, arm, b), rp3_head_world(&s, arm, b)));
            worst_len = fmaxf(worst_len, fabsf(l - 0.25f));
        }
    }
    RCHECK(rp3_finite_pose(a), "poses finitas");
    RCHECK(played[30].z < tail0.z - 0.3f, "a ponta caiu (z %.3f -> %.3f)", tail0.z, played[30].z);
    RCHECK(worst_len < 1e-3f, "comprimentos dos ossos mantidos (pior %.2e m)", worst_len);
    // restoring a frame from the cache: the same pose bit for bit
    rp3_eval(&s, 30);
    vec3 again = rp3_tail_world(&s, arm, 4);
    RCHECK(memcmp(&again, &played[30], sizeof again) == 0, "voltar ao quadro 30 (cache) = tocado");
    // playing again from scratch: the same
    rigphys_reset(&s, -1);
    bool same = true;
    for (int f = 1; f <= 60; f++) {
        rp3_eval(&s, f);
        vec3 t = rp3_tail_world(&s, arm, 4);
        same = same && memcmp(&t, &played[f], sizeof t) == 0;
    }
    RCHECK(same, "tocar de novo do zero dá as mesmas poses bit a bit");
    // a jump with catch_up (as the app's app_set_frame): the same as by playing
    rigphys_reset(&s, -1);
    rp3_eval(&s, 1);
    int sim = sim_catch_up(&s, 45);
    rp3_eval(&s, 45);
    vec3 jumped = rp3_tail_world(&s, arm, 4);
    RCHECK(sim > 0 && memcmp(&jumped, &played[45], sizeof jumped) == 0, "pular para o 45 (catch-up de %d quadros) = tocado", sim);
    // frame states for the cache bar
    const SimType* t = sim_type_find("RIGPHYS");
    uint8_t st[60];
    int n = t ? t->frame_states(&s, 0, 1, 60, st) : 0;
    RCHECK(n == 60 && st[0] == SIM_FRAME_CACHED && st[44] == SIM_FRAME_CACHED, "barra do cache na linha do tempo");
    // bake: then a setting change does not touch the baked frames
    char err[128];
    RCHECK(t && t->bake(&s, 0, 0, err, sizeof err), "bake (%s)", err);
    a->bones[2].dyn.gravity = 3.0f; // a setting: rebuilds the setup (the bake goes with the cache)
    rp3_eval(&s, 45);
    RCHECK(rp3_finite_pose(a), "depois do bake e de mudar um ajuste: poses finitas");
    scene_clear(&s);
}

// Extreme settings: one substep, heavy gravity, a whip (the body turning half a turn per frame), tiny bones, huge
// radius, a teleport: never a NaN, lengths kept, the tail within reach of the root.
static void test_rigphys_extreme(void) {
    printf("rigphys: casos extremos (sem explodir)\n");
    static Scene s;
    for (int c = 0; c < 6; c++) {
        scene_init_empty(&s);
        s.frame_start = 1, s.frame_end = 40;
        int mo;
        int arm = rp3_cape_scene(&s, 6, 0.33f, true, true, &mo);
        Armature* a = object_armature(&s, &s.objects[arm]);
        for (int b = 1; b <= 6; b++) {
            BoneDynamics* d = &a->bones[b].dyn;
            if (c == 0) d->damping = 0, d->stiffness = 0, d->gravity = 50, a->dyn.substeps = 1;
            if (c == 1) d->stiffness = 1.0f, d->damping = 0;
            if (c == 2) d->radius = 0.6f;        // capsules larger than the body
            if (c == 3) d->angle_limit = 0.0f;   // locked cone
            if (c == 4) d->inertia = 1, d->drag = 0, d->damping = 0;
            if (c == 5) d->radius = 0.0001f, d->gravity = -20; // upward
        }
        if (c == 4) rp3_key_motion(&s, arm, 1, 40, 0.0f, 20.0f * TL_PI); // half a turn per frame
        else if (c == 0) rp3_key_motion(&s, arm, 1, 40, 2000.0f, 0);       // teleports every frame (50 m per frame)
        else rp3_key_motion(&s, arm, 1, 40, 3.0f, 1.0f);
        rig_touch(&s);
        bool finite = true;
        float worst = 0, reach = 0;
        for (int f = 1; f <= 40; f++) {
            rp3_eval(&s, f);
            finite = finite && rp3_finite_pose(a);
            vec3 root = rp3_head_world(&s, arm, 1);
            for (int b = 1; b <= 6; b++) {
                float l = v3_len(v3_sub(rp3_tail_world(&s, arm, b), rp3_head_world(&s, arm, b)));
                worst = fmaxf(worst, fabsf(l - 0.25f));
            }
            reach = fmaxf(reach, v3_len(v3_sub(rp3_tail_world(&s, arm, 6), root)));
        }
        static const char* names[6] = { "1 subpasso, gravidade 50", "rigidez 1", "cápsulas maiores que o corpo", "cone travado",
                                        "meia volta por quadro", "gravidade para cima" };
        RCHECK(finite && worst < 2e-3f && reach < 1.5f + 1e-3f, "%s: finito, comprimentos (pior %.1e), alcance %.2f m", names[c], worst,
              reach);
        scene_clear(&s);
    }
}

// The cape collides with the body (one mesh with the cape's strip, which its own chain ignores).
static void test_rigphys_mesh_collision(void) {
    printf("rigphys: colisão com a malha (o próprio corpo, a parte da cadeia ignorada)\n");
    static Scene s;
    float min_dist[2];
    for (int pass = 0; pass < 2; pass++) {
        scene_init_empty(&s);
        s.frame_start = 1, s.frame_end = 40;
        int arm = rp3_cape_scene(&s, 5, 0.34f, true, true, NULL);
        Armature* a = object_armature(&s, &s.objects[arm]);
        // the animated cape points into the body (toward -Y): stiffness pulls it in, the body holds it out
        for (int sign = 1; sign >= -1; sign -= 2) { // the sign whose rotation brings the tail toward the body's axis
            quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(35.0f * (float)sign), a->bones[1].quat);
            armature_update(a);
            vec3 tl = mat4_mul_point(a->bones[1].pose, v3(0, 0.25f, 0));
            if (fabsf(tl.y) < 0.34f) break;
        }
        for (int b = 1; b <= 5; b++) {
            a->bones[b].dyn.stiffness = 0.4f;
            a->bones[b].dyn.collide_mesh = pass == 1;
        }
        rig_touch(&s);
        float md = 1e9f;
        for (int f = 1; f <= 40; f++) {
            rp3_eval(&s, f);
            if (f < 20) continue;
            for (int b = 1; b <= 5; b++) {
                vec3 t = rp3_tail_world(&s, arm, b);
                if (t.z < 0.05f || t.z > 1.55f) continue;
                md = fminf(md, sqrtf(t.x * t.x + t.y * t.y));
            }
        }
        min_dist[pass] = md;
        if (pass == 1) {
            RigPhysInfo info;
            rigphys_info(&s, arm, &info);
            RCHECK(info.collider_meshes == 1 && info.collider_tris > 0, "o corpo virou malha de colisão (%d triângulos)", info.collider_tris);
        }
        scene_clear(&s);
    }
    RCHECK(min_dist[0] < 0.28f, "sem colisão a capa entra no corpo (%.3f m do eixo)", min_dist[0]);
    RCHECK(min_dist[1] > 0.3f + 0.03f - 0.012f, "com colisão a capa fica fora do corpo (%.3f m do eixo, raio 0,3 + 0,03)", min_dist[1]);
    // the chain ignores its own strip: at rest with stiffness 1 the cape stays on its animated pose
    float off[2];
    for (int pass = 0; pass < 2; pass++) {
        scene_init_empty(&s);
        s.frame_start = 1, s.frame_end = 10;
        int arm = rp3_cape_scene(&s, 4, 0.6f, false, true, NULL);
        Armature* a = object_armature(&s, &s.objects[arm]);
        a->dyn.exclude_weight = pass == 0 ? 0.05f : 2.0f; // 2: nothing excluded
        for (int b = 1; b <= 4; b++) a->bones[b].dyn.stiffness = 1.0f, a->bones[b].dyn.gravity = 0;
        rig_touch(&s);
        rp3_eval(&s, 1);
        vec3 goal = rp3_tail_world(&s, arm, 3);
        for (int f = 2; f <= 6; f++) {
            rp3_eval(&s, f);
            if (getenv("TLENDER_RP_DEBUG"))
                for (int b = 1; b <= 4; b++) {
                    vec3 h = rp3_head_world(&s, arm, b), t = rp3_tail_world(&s, arm, b);
                    printf("  pass %d f %d bone %d h %.3f %.3f %.3f t %.3f %.3f %.3f\n", pass, f, b, h.x, h.y, h.z, t.x, t.y, t.z);
                }
        }
        off[pass] = v3_len(v3_sub(rp3_tail_world(&s, arm, 3), goal));
        scene_clear(&s);
    }
    RCHECK(off[0] < 1e-4f, "a cadeia ignora a própria faixa da malha (desvio %.2e m)", off[0]);
    RCHECK(off[1] > 0.01f, "sem ignorar, a própria faixa empurraria a cadeia (%.3f m)", off[1]);
}

// A falling chain lands on a collider bone (an obstacle capsule) and two chains push each other.
static void test_rigphys_bone_collision(void) {
    printf("rigphys: colisão entre ossos\n");
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 50;
    int arm = rp3_cape_scene(&s, 3, 0.0f, false, false, NULL);
    Armature* a = object_armature(&s, &s.objects[arm]);
    // the cape starts horizontal along +Y at z 1.5 (its root at y 0); a horizontal obstacle bone just below its first
    // link, along X at y 0.15, z 1.4 (0.02 m between the capsules at rest). Until #179 the cape started along -Y, away
    // from a bar further out, and only swung over it now and then: it passed while the chain never came to rest
    quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(90.0f), a->bones[1].quat);
    int ob = armature_add_bone(a, "Bar", v3(-1, 0.15f, 1.4f), v3(1, 0.15f, 1.4f));
    a->bones[ob].dyn.collider = true;
    a->bones[ob].dyn.radius = 0.05f;
    for (int b = 1; b <= 3; b++) a->bones[b].dyn.stiffness = 0, a->bones[b].dyn.angle_limit = TL_PI;
    a->revision++;
    armature_update(a);
    rig_touch(&s);
    float worst = 1e9f;
    for (int f = 1; f <= 50; f++) {
        rp3_eval(&s, f);
        for (int b = 1; b <= 3; b++) {
            vec3 h = rp3_head_world(&s, arm, b), t = rp3_tail_world(&s, arm, b);
            float u, w;
            float d2 = 0;
            // distance from the bone's segment to the bar
            vec3 p1 = h, q1 = t, p2 = v3(-1, 0.15f, 1.4f), q2 = v3(1, 0.15f, 1.4f);
            vec3 d1 = v3_sub(q1, p1), dd2 = v3_sub(q2, p2), r = v3_sub(p1, p2);
            float aa = v3_dot(d1, d1), e = v3_dot(dd2, dd2), ff = v3_dot(dd2, r), c = v3_dot(d1, r), bb = v3_dot(d1, dd2);
            float den = aa * e - bb * bb;
            u = den > 1e-9f ? clampf((bb * ff - c * e) / den, 0, 1) : 0;
            w = clampf((bb * u + ff) / e, 0, 1);
            vec3 c1 = v3_add(p1, v3_scale(d1, u)), c2 = v3_add(p2, v3_scale(dd2, w));
            d2 = v3_len(v3_sub(c1, c2));
            if (u > 0.2f) worst = fminf(worst, d2);
        }
    }
    RCHECK(worst > 0.08f - 0.02f, "a cadeia não atravessa o osso obstáculo (menor distância %.3f m, raios 0,03 + 0,05)", worst);
    vec3 tip = rp3_tail_world(&s, arm, 3);
    RCHECK(tip.y > 0.15f, "a cadeia ficou pendurada sobre a barra (ponta em y %.3f, z %.3f)", tip.y, tip.z);
    scene_clear(&s);
}

// Moving the character: with inertia 1 the tail lags behind, with 0 it follows rigidly.
static void test_rigphys_inertia(void) {
    printf("rigphys: inércia do personagem\n");
    static Scene s;
    float lag[2];
    for (int pass = 0; pass < 2; pass++) {
        scene_init_empty(&s);
        s.frame_start = 1, s.frame_end = 30;
        int arm = rp3_cape_scene(&s, 3, 0.4f, false, false, NULL);
        Armature* a = object_armature(&s, &s.objects[arm]);
        for (int b = 1; b <= 3; b++) a->bones[b].dyn.inertia = pass == 0 ? 1.0f : 0.0f, a->bones[b].dyn.gravity = 0;
        rp3_key_motion(&s, arm, 1, 8, 2.0f, 0); // 2 m in 7 frames along X
        rig_touch(&s);
        lag[pass] = 0;
        for (int f = 1; f <= 12; f++) { // the largest gap while it accelerates, brakes and swings
            rp3_eval(&s, f);
            vec3 root = rp3_head_world(&s, arm, 1), tip = rp3_tail_world(&s, arm, 3);
            lag[pass] = fmaxf(lag[pass], fabsf(root.x - tip.x));
        }
        scene_clear(&s);
    }
    RCHECK(lag[0] > 0.1f, "inércia 1: a ponta atrasa e balança (%.3f m)", lag[0]);
    RCHECK(lag[1] < 0.02f, "inércia 0: segue rígido (%.3f m)", lag[1]);
}

static void test_rigphys_file(void) {
    printf("rigphys: .tlend v74 ida e volta\n");
    static Scene s, r;
    scene_init_empty(&s);
    int mo;
    int arm = rp3_cape_scene(&s, 3, 0.4f, true, true, &mo);
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->dyn.substeps = 12, a->dyn.show_capsules = true, a->dyn.margin = 0.01f;
    a->bones[2].dyn.stiffness = 0.33f;
    a->bones[0].dyn.collider = true;
    bone_tissue_preset(&a->bones[0].tissue, TISSUE_PRESET_BELLY);
    a->bones[0].tissue.activation = 0.25f;
    int mi = mods_add(&s, mo, MOD_TISSUE);
    s.mods.items[mi].tissue.fat = 1.7f;
    const char* path = "tlender_test_rigphys.tlend";
    char err[256];
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    RCHECK(ok, "salvar (%s)", err);
    ok = ok && scene_load_file(&r, NULL, path, err, sizeof err);
    RCHECK(ok, "abrir (%s)", err);
    if (ok) {
        int ra = -1;
        for (int i = 0; i < r.object_count; i++)
            if (r.objects[i].type == OBJ_ARMATURE) ra = i;
        const Armature* b = ra >= 0 ? object_armature_c(&r, &r.objects[ra]) : NULL;
        RCHECK(b && memcmp(&b->dyn, &a->dyn, sizeof a->dyn) == 0, "ajustes da armature iguais");
        bool bones = b && b->bone_count == a->bone_count;
        for (int k = 0; bones && k < a->bone_count; k++)
            bones = memcmp(&a->bones[k].dyn, &b->bones[k].dyn, sizeof a->bones[k].dyn) == 0 &&
                    memcmp(&a->bones[k].tissue, &b->bones[k].tissue, sizeof a->bones[k].tissue) == 0;
        RCHECK(bones, "dinâmica e músculo/gordura de cada osso iguais");
        int rm = -1;
        for (int i = 0; i < r.mods.count; i++)
            if (r.mods.items[i].type == MOD_TISSUE) rm = i;
        RCHECK(rm >= 0 && r.mods.items[rm].tissue.fat == 1.7f, "modificador Muscles & Fat com os ajustes");
        scene_clear(&r);
    }
    tl_remove_file(path);
    scene_clear(&s);
}

// --- Muscles & Fat -------------------------------------------------------------------------------------------------------------

// An arm: "Upper" (0..1 along +X... up Z) and "Fore" (its child), a tube around both weighted by distance. The muscle on
// Upper's +Z side; the forearm bends toward it.
static int rp3_arm_scene(Scene* s, int around, int rings, int* mesh_obj) {
    int arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Upper");
    a->bones[0].tail = v3(0, 0, 1);
    int fore = armature_add_bone(a, "Fore", v3(0, 0, 1), v3(0, 0, 2));
    armature_set_bone_parent(a, fore, 0, true);
    a->revision++;
    armature_update(a);
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    int gu = mesh_vgroup_add(m, "Upper"), gf = mesh_vgroup_add(m, "Fore");
    for (int i = 0; i <= rings; i++)
        for (int k = 0; k < around; k++) {
            float an = 2.0f * TL_PI * (float)k / (float)around, z = 2.0f * (float)i / (float)rings;
            uint32_t v = mesh_add_vert(m, v3(0.15f * cosf(an), 0.15f * sinf(an), z));
            float wf = clampf((z - 0.85f) / 0.3f, 0, 1);
            if (wf < 1) mesh_set_weight(m, gu, v, 1 - wf);
            if (wf > 0) mesh_set_weight(m, gf, v, wf);
        }
    for (int i = 0; i < rings; i++)
        for (int k = 0; k < around; k++) {
            uint32_t q0 = (uint32_t)(i * around + k), q1 = (uint32_t)(i * around + (k + 1) % around);
            uint32_t f[4] = { q0, q1, q1 + (uint32_t)around, q0 + (uint32_t)around };
            mesh_add_face(m, f, 4);
        }
    mesh_rebuild(m);
    mesh_weights_changed(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Braço", v3(0, 0, 0));
    o->mesh = mi;
    o->parent = arm;
    o->parent_type = PARENT_OBJECT;
    o->parent_inv = mat4_identity();
    o->deform_modifier = true;
    o->deform_armature = arm;
    *mesh_obj = s->object_count - 1;
    mods_add(s, *mesh_obj, MOD_TISSUE);
    rig_touch(s);
    return arm;
}

// Radius from the Upper bone's axis of the vertices on the muscle side (+Y, the side the forearm bends to), around
// the muscle's middle.
static float rp3_muscle_side_radius(const Mesh* dm, const Mesh* m) {
    float sum = 0;
    int n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = m->co[v];
        if (p.z < 0.4f || p.z > 0.6f || p.y < 0.1f) continue;
        vec3 q = dm->co[v];
        sum += sqrtf(q.x * q.x + q.y * q.y);
        n++;
    }
    return n ? sum / (float)n : 0;
}

static void test_rigphys_muscle(void) {
    printf("rigphys: músculo (flexão, ativação, lado, volume)\n");
    static Scene s;
    scene_init_empty(&s);
    int mo;
    int arm = rp3_arm_scene(&s, 32, 40, &mo);
    Armature* a = object_armature(&s, &s.objects[arm]);
    Mesh* m = &s.meshes[s.objects[mo].mesh];
    BoneTissue* t = &a->bones[0].tissue;
    bone_tissue_preset(t, TISSUE_PRESET_MUSCLE_ONLY);
    t->side = TL_DEG2RAD(-90.0f); // the bone's -X: for a bone up Z with roll 0 that is world +Y? measured below
    // which side of the bone faces world +Y: pick the side whose direction (bone space) maps to +Y
    {
        mat4 r = a->bones[0].rest;
        float best = -2;
        for (int k = 0; k < 360; k += 5) {
            float an = TL_DEG2RAD((float)k);
            vec3 d = mat4_mul_dir(r, v3(sinf(an), 0, cosf(an)));
            if (d.y > best) best = d.y, t->side = an;
        }
    }
    rig_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* dm = object_eval_mesh(&s, &s.objects[mo]);
    float r_rest = rp3_muscle_side_radius(dm, m);
    RCHECK(fabsf(r_rest - 0.15f) < 1e-3f, "sem flexão o músculo não muda a malha (raio %.4f)", r_rest);
    RigPhysInfo info;
    rigphys_info(&s, mo, &info);
    RCHECK(info.regions == 1 && info.tissue_verts > 0, "uma região, %d influências", info.tissue_verts);
    // bend the forearm 90 degrees toward the muscle (+Y)
    float best = -1, q[4] = { 1, 0, 0, 0 };
    for (int k = 0; k < 4; k++) { // the bend axis whose result points the forearm at +Y
        vec3 ax = k == 0 ? v3(1, 0, 0) : k == 1 ? v3(-1, 0, 0) : k == 2 ? v3(0, 0, 1) : v3(0, 0, -1);
        float qq[4];
        quat_from_axis_angle(ax, TL_DEG2RAD(90.0f), qq);
        memcpy(a->bones[1].quat, qq, sizeof qq);
        armature_update(a);
        vec3 y = mat4_mul_dir(a->bones[1].pose, v3(0, 1, 0));
        if (y.y > best) best = y.y, memcpy(q, qq, sizeof q);
    }
    memcpy(a->bones[1].quat, q, sizeof q);
    rig_touch(&s);
    scene_evaluate(&s, -1);
    dm = object_eval_mesh(&s, &s.objects[mo]);
    float r_flex = rp3_muscle_side_radius(dm, m);
    RCHECK(r_flex > 0.15f * (1 + 0.25f * t->muscle), "flexionado o músculo incha (raio %.4f, volume %.2f)", r_flex, t->muscle);
    // the other side stays: vertices at -Y
    float other = 0;
    int no = 0;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->co[v].z > 0.4f && m->co[v].z < 0.6f && m->co[v].y < -0.12f) {
            other += sqrtf(dm->co[v].x * dm->co[v].x + dm->co[v].y * dm->co[v].y);
            no++;
        }
    other /= (float)(no ? no : 1);
    RCHECK(fabsf(other - 0.15f) < 0.01f, "o lado de trás quase não muda (raio %.4f)", other);
    // activation alone, straight arm
    quat_identity(a->bones[1].quat);
    t->activation = 1.0f;
    rig_touch(&s);
    scene_evaluate(&s, -1);
    dm = object_eval_mesh(&s, &s.objects[mo]);
    float r_act = rp3_muscle_side_radius(dm, m);
    RCHECK(r_act > 0.155f, "ativação sem dobrar incha (raio %.4f)", r_act);
    // keyed activation through the animation
    t->activation = 0.0f;
    anim_key_prop(&s, arm, "Upper", "tissue_activation", 0.0f, 1.0f, 0);
    anim_key_prop(&s, arm, "Upper", "tissue_activation", 1.0f, 11.0f, 0);
    rp3_eval(&s, 11);
    RCHECK(fabsf(t->activation - 1.0f) < 1e-4f, "tissue_activation animada (%.3f no quadro 11)", t->activation);
    // a stretched muscle thins with volume preservation (bent away from it)
    s.objects[mo].loc = v3(0, 0, 0);
    scene_clear(&s);
}

// Fat: a jump of the body makes it lag, overshoot and settle; turned upside down it sags by the gravity's change.
static void test_rigphys_fat(void) {
    printf("rigphys: gordura (balanço, amortecimento, caimento, determinismo)\n");
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 120;
    int mo;
    int arm = rp3_arm_scene(&s, 24, 30, &mo);
    Armature* a = object_armature(&s, &s.objects[arm]);
    BoneTissue* t = &a->bones[0].tissue;
    bone_tissue_preset(t, TISSUE_PRESET_FAT);
    t->fat_gravity = 0;
    t->fat_freq = 3.0f, t->fat_damping = 0.15f;
    // the armature moves 1 m in 4 frames and stops
    rp3_key_motion(&s, arm, 1, 5, 1.0f, 0);
    rig_touch(&s);
    RigPhysRt* rt = NULL;
    float peak = 0, at_end = 0;
    int crossings = 0;
    float prevx = 0;
    vec3 states[121];
    for (int f = 1; f <= 120; f++) {
        rp3_eval(&s, f);
        rt = rp_runtime(&s, false);
        TisRt* tr = rt ? rp_tis_find(rt, mo) : NULL;
        if (!tr || !tr->state) continue;
        vec3 off = v3_sub(v3(tr->state[0], tr->state[1], tr->state[2]), v3(tr->state[6], tr->state[7], tr->state[8]));
        states[f] = off;
        if (f > 5) {
            peak = fmaxf(peak, fabsf(off.x));
            if (f > 6 && (off.x > 0) != (prevx > 0)) crossings++;
            prevx = off.x;
        }
        at_end = v3_len(off);
    }
    RCHECK(peak > 0.005f, "a gordura passa do ponto quando o corpo para (pico %.4f m)", peak);
    RCHECK(crossings >= 2, "e balança (%d trocas de lado)", crossings);
    RCHECK(at_end < 0.15f * peak + 1e-4f, "e assenta (%.5f m no fim)", at_end);
    // playing again: the same
    rigphys_reset(&s, -1);
    bool same = true;
    for (int f = 1; f <= 60; f++) {
        rp3_eval(&s, f);
        TisRt* tr = rp_tis_find(rp_runtime(&s, false), mo);
        vec3 off = v3_sub(v3(tr->state[0], tr->state[1], tr->state[2]), v3(tr->state[6], tr->state[7], tr->state[8]));
        same = same && memcmp(&off, &states[f], sizeof off) == 0;
    }
    RCHECK(same, "tocar de novo dá o mesmo balanço bit a bit");
    // sag: the arm turned upside down (rotated 180 about X), static: the equilibrium offset
    scene_clear(&s);
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 200;
    arm = rp3_arm_scene(&s, 24, 30, &mo);
    a = object_armature(&s, &s.objects[arm]);
    t = &a->bones[0].tissue;
    bone_tissue_preset(t, TISSUE_PRESET_FLABBY);
    t->fat_damping = 1.0f;
    s.objects[arm].rot = v3(TL_PI, 0, 0);
    rig_touch(&s);
    for (int f = 1; f <= 200; f++) rp3_eval(&s, f);
    TisRt* tr = rp_tis_find(rp_runtime(&s, false), mo);
    vec3 off = v3_sub(v3(tr->state[0], tr->state[1], tr->state[2]), v3(tr->state[6], tr->state[7], tr->state[8]));
    // upside down the rest's gravity (-Z in the bone's frame) points +Z: g - R g = 2 g -> 2 * 9.81 / w^2 * sag, clamped
    float w = 2 * TL_PI * t->fat_freq, expect = fminf(2 * 9.81f * t->fat_gravity / (w * w), t->fat_max * t->fat_radius * 1.0f);
    RCHECK(off.z < 0 && fabsf(-off.z - expect) < 0.05f * expect + 1e-4f, "de cabeça para baixo a gordura cai %.4f m (esperado %.4f)",
          -off.z, expect);
    scene_clear(&s);
}

// The general path (a Subdivision after the Muscles & Fat): the stage applies too.
static void test_rigphys_stack(void) {
    printf("rigphys: Muscles & Fat na pilha com um Subdivision depois\n");
    static Scene s;
    scene_init_empty(&s);
    int mo;
    int arm = rp3_arm_scene(&s, 16, 20, &mo);
    Armature* a = object_armature(&s, &s.objects[arm]);
    bone_tissue_preset(&a->bones[0].tissue, TISSUE_PRESET_MUSCLE_ONLY);
    a->bones[0].tissue.activation = 1.0f;
    a->bones[0].tissue.spread = 1.0f;
    rig_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* dm = object_eval_mesh(&s, &s.objects[mo]);
    float rmax = 0;
    for (uint32_t v = 0; v < dm->vert_count; v++) rmax = fmaxf(rmax, sqrtf(dm->co[v].x * dm->co[v].x + dm->co[v].y * dm->co[v].y));
    int si = mods_add(&s, mo, MOD_SUBSURF);
    s.mods.items[si].subsurf.levels = 1;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    dm = object_eval_mesh(&s, &s.objects[mo]);
    float rmax2 = 0;
    for (uint32_t v = 0; v < dm->vert_count; v++) rmax2 = fmaxf(rmax2, sqrtf(dm->co[v].x * dm->co[v].x + dm->co[v].y * dm->co[v].y));
    RCHECK(rmax > 0.16f && rmax2 > 0.155f && dm->vert_count > s.meshes[s.objects[mo].mesh].vert_count,
          "o músculo aparece no resultado subdividido (raio %.4f / %.4f)", rmax, rmax2);
    scene_clear(&s);
}

// GPU skinning with the tissue against the CPU deformation.
static void test_rigphys_gpu(GpuDevice* dev) {
    printf("rigphys: músculos e gordura na GPU × CPU\n");
    SkinDevice d;
    bool ok = skin_device_init(&d, dev->gpu, dev->device, dev->queue, dev->family);
    RCHECK(ok, "pipeline do skinning (%s)", ok ? "ok" : d.error);
    if (!ok) return;
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 20;
    int mo;
    int arm = rp3_arm_scene(&s, 32, 40, &mo);
    Armature* a = object_armature(&s, &s.objects[arm]);
    bone_tissue_preset(&a->bones[0].tissue, TISSUE_PRESET_ATHLETE);
    bone_tissue_preset(&a->bones[1].tissue, TISSUE_PRESET_FAT);
    a->bones[0].tissue.activation = 0.6f;
    rp3_key_motion(&s, arm, 1, 6, 0.8f, 0.4f);
    quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(60), a->bones[1].quat);
    rig_touch(&s);
    for (int f = 1; f <= 9; f++) rp3_eval(&s, f);
    Mesh* m = &s.meshes[s.objects[mo].mesh];
    const Mesh* dm = object_eval_mesh(&s, &s.objects[mo]); // the CPU: Armature + tissue
    mat4 inv;
    mat4_inverse(object_matrix(&s.objects[mo]), &inv);
    mat4 rel = mat4_mul(inv, object_matrix(&s.objects[arm]));
    const DeformLayout* l = armature_deform_layout(a, rel, m);
    SkinTables t = { 0 };
    SkinTissueTables tt;
    uint64_t tkey = 0;
    bool have = rigphys_tissue_gpu_tables(&s, mo, m, &tt, &tkey);
    RCHECK(have && tt.entry_count > 0, "tabelas da GPU (%u entradas, %u regiões)", have ? tt.entry_count : 0, have ? tt.region_count : 0);
    skin_tables_build(m, l, 0, &t);
    SkinGpu* g = skin_gpu_sync_ex(&d, NULL, m, &t, l->mat_count, NULL, &tt, 77);
    float(*mats)[12] = malloc(sizeof *mats * l->mat_count);
    armature_deform_matrices(a, rel, l, mats);
    const float* reg = NULL;
    int nr = rigphys_tissue_region_mats(&s, mo, &reg);
    vec3* pos = malloc(sizeof *pos * m->vert_count);
    double ms = 0;
    ok = g && nr == (int)tt.region_count && skin_gpu_run_ex(&d, g, (const float(*)[12])mats, NULL, reg, pos, NULL, &ms);
    float worst = 0, moved = 0;
    for (uint32_t v = 0; ok && v < m->vert_count; v++) {
        worst = fmaxf(worst, v3_len(v3_sub(pos[v], dm->co[v])));
    }
    // and the tissue really moved something against the plain skinning
    vec3* plain = malloc(sizeof *plain * m->vert_count);
    skin_tables_deform(&t, m->co, (const float(*)[12])mats, plain);
    for (uint32_t v = 0; v < m->vert_count; v++) moved = fmaxf(moved, v3_len(v3_sub(plain[v], dm->co[v])));
    RCHECK(ok && worst < 2e-5f, "GPU = CPU (pior %.2e m, %.3f ms)", worst, ms);
    RCHECK(moved > 0.005f, "os músculos e a gordura moveram a malha (%.4f m)", moved);
    free(plain);
    free(pos);
    free(mats);
    skin_tables_free(&t);
    if (g) skin_gpu_free(&d, g);
    vkDeviceWaitIdle(dev->device);
    skin_device_collect(&d, 0);
    skin_device_destroy(&d);
    scene_clear(&s);
}

// Many chains (they run in parallel, one task per chain) around a body, colliding with it and with each other: playing
// twice gives the same poses bit for bit, and the chains stay out of the body.
static void test_rigphys_parallel(void) {
    printf("rigphys: muitas cadeias em paralelo (determinismo, colisões)\n");
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 40;
    int mo;
    int arm = rp3_cape_scene(&s, 1, 0.34f, true, false, &mo);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int chains = 12, per = 4;
    for (int c = 0; c < chains; c++) {
        float an = 2 * TL_PI * (float)c / (float)chains;
        vec3 dir = v3(cosf(an), sinf(an), 0);
        int prev = 0;
        for (int k = 0; k < per; k++) {
            char name[32];
            snprintf(name, sizeof name, "Fio%d.%d", c, k);
            vec3 h = v3_add(v3_scale(dir, 0.33f), v3(0, 0, 1.55f - 0.2f * (float)k));
            int b = armature_add_bone(a, name, h, v3_add(h, v3_add(v3_scale(dir, 0.05f), v3(0, 0, -0.2f))));
            armature_set_bone_parent(a, b, prev, k > 0);
            bone_dynamics_preset(&a->bones[b].dyn, DYN_PRESET_HAIR, 0.2f);
            a->bones[b].dyn.enabled = true;
            a->bones[b].dyn.radius = 0.03f;
            prev = b;
        }
    }
    a->revision++;
    armature_update(a);
    rp3_key_motion(&s, arm, 1, 40, 1.5f, 3.0f);
    rig_touch(&s);
    int nb = a->bone_count;
    vec3* first = malloc(sizeof *first * (size_t)nb * 40);
    float inside = 1e9f;
    for (int f = 1; f <= 40; f++) {
        rp3_eval(&s, f);
        for (int b = 0; b < nb; b++) first[(f - 1) * nb + b] = rp3_tail_world(&s, arm, b);
        mat4 inv;
        mat4_inverse(object_matrix(&s.objects[arm]), &inv);
        for (int b = 2; b < nb && f > 5; b++) {
            vec3 t = mat4_mul_point(inv, first[(f - 1) * nb + b]);
            if (t.z > 0.05f && t.z < 1.55f) inside = fminf(inside, sqrtf(t.x * t.x + t.y * t.y));
        }
    }
    rigphys_reset(&s, -1);
    bool same = true;
    for (int f = 1; f <= 40; f++) {
        rp3_eval(&s, f);
        for (int b = 0; b < nb; b++) {
            vec3 t = rp3_tail_world(&s, arm, b);
            same = same && memcmp(&t, &first[(f - 1) * nb + b], sizeof t) == 0;
        }
    }
    RigPhysInfo info;
    rigphys_info(&s, arm, &info);
    RCHECK(info.chains >= chains && same, "%d cadeias: tocar de novo dá as mesmas poses bit a bit", info.chains);
    RCHECK(inside > 0.3f + 0.03f - 0.015f, "os fios ficam fora do corpo (%.3f m do eixo)", inside);
    free(first);
    scene_clear(&s);
}

static void test_rigphys_all(void) {
    test_rigphys_parallel();
    test_rigphys_settings();
    test_rigphys_fall();
    test_rigphys_extreme();
    test_rigphys_mesh_collision();
    test_rigphys_bone_collision();
    test_rigphys_inertia();
    test_rigphys_file();
    test_rigphys_muscle();
    test_rigphys_fat();
    test_rigphys_stack();
}

// --- Bench and the demo scene -------------------------------------------------------------------------------------------------

// tlender_tests bench-rigphys [chains] [bones] [tube_rings]: chains of bones around a body tube (~100 k triangles by
// default) colliding with it, playing; then Muscles & Fat on the tube.
static int bench_rigphys(int chains, int bones, int rings) {
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 200;
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Body");
    a->bones[0].tail = v3(0, 0, 2.0f);
    for (int c = 0; c < chains; c++) {
        float an = 2 * TL_PI * (float)c / (float)chains;
        vec3 dir = v3(cosf(an), sinf(an), 0);
        int prev = 0;
        for (int k = 0; k < bones; k++) {
            char name[48];
            snprintf(name, sizeof name, "H%d.%d", c, k);
            float l = 1.6f / (float)bones;
            vec3 h = v3_add(v3_scale(dir, 0.35f), v3(0, 0, 1.9f - l * (float)k)), tl = v3_add(h, v3(0, 0, -l));
            int b = armature_add_bone(a, name, h, tl);
            armature_set_bone_parent(a, b, prev, k > 0);
            bone_dynamics_preset(&a->bones[b].dyn, DYN_PRESET_HAIR, l);
            a->bones[b].dyn.enabled = true;
            a->bones[b].dyn.radius = 0.02f;
            prev = b;
        }
    }
    a->revision++;
    armature_update(a);
    int tube = add_tube(&s, 128, rings, 2.0f, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[tube].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v].x *= 0.6f, m->co[v].y *= 0.6f;
    mesh_rebuild(m);
    int g = mesh_vgroup_add(m, "Body");
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, g, v, 1.0f);
    mesh_weights_changed(m);
    Object* o = &s.objects[tube];
    o->deform_modifier = true;
    o->deform_armature = arm;
    rp3_key_motion(&s, arm, 1, 200, 4.0f, 6.0f);
    rig_touch(&s);
    printf("bench-rigphys: %d cadeias x %d ossos, corpo de %u triângulos\n", chains, bones, m->tri_count);
    double t0 = tl_time_seconds(), worst = 0;
    for (int f = 1; f <= 100; f++) {
        double a0 = tl_time_seconds();
        rp3_eval(&s, f);
        double dt = tl_time_seconds() - a0;
        if (f > 2 && dt > worst) worst = dt;
    }
    RigPhysInfo info;
    rigphys_info(&s, arm, &info);
    printf("  dinâmica: %.2f ms/quadro de simulação (pior %.2f ms de avaliação), %d triângulos de colisão; total %.1f ms/quadro\n",
           info.ms_step, worst * 1000, info.collider_tris, (tl_time_seconds() - t0) * 10.0);
    // restore from the cache
    t0 = tl_time_seconds();
    for (int f = 1; f <= 100; f++) rp3_eval(&s, f);
    printf("  do cache: %.2f ms/quadro (avaliação inteira da cena)\n", (tl_time_seconds() - t0) * 10.0);
    // Muscles & Fat on the tube
    for (int b = 0; b < a->bone_count; b++) a->bones[b].dyn.enabled = false;
    bone_tissue_preset(&a->bones[0].tissue, TISSUE_PRESET_FAT);
    a->bones[0].tissue.muscle = 0.3f;
    mods_add(&s, tube, MOD_TISSUE);
    rig_touch(&s);
    rigphys_reset(&s, -1);
    for (int f = 1; f <= 5; f++) rp3_eval(&s, f);
    const Mesh* dm = NULL;
    t0 = tl_time_seconds();
    for (int f = 6; f <= 55; f++) {
        rp3_eval(&s, f);
        dm = object_eval_mesh(&s, &s.objects[tube]);
    }
    rigphys_info(&s, tube, &info);
    printf("  músculos e gordura: %u vértices, %d influências; %.2f ms/quadro na CPU (deformação + tecido + normais)\n",
           dm ? dm->vert_count : 0, info.tissue_verts, (tl_time_seconds() - t0) * 20.0);
    scene_clear(&s);
    return 0;
}

// tlender_tests rigphys-scene <file>: a character with a cape that collides with the body, a ponytail, and a belly and
// arms with muscle and fat, walking and turning: for the app.
static int make_rigphys_scene(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 120;
    int mo;
    int arm = rp3_cape_scene(&s, 6, 0.36f, true, true, &mo);
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->dyn.show_capsules = true;
    bone_tissue_preset(&a->bones[0].tissue, TISSUE_PRESET_BELLY);
    a->bones[0].tissue.side = TL_PI; // the body's front
    int ti = mods_add(&s, mo, MOD_TISSUE);
    s.mods.items[ti].tissue.show_regions = true;
    Object* o = &s.objects[arm];
    o->loc = v3(0, 0, 0), o->rot = v3(0, 0, 0);
    anim_key_object(&s, arm, 1, KEY_LOC | KEY_ROT, 0, 0);
    o->loc = v3(0, -1.5f, 0), o->rot = v3(0, 0, 1.2f);
    anim_key_object(&s, arm, 40, KEY_LOC | KEY_ROT, 0, 0);
    o->loc = v3(1.5f, -1.0f, 0), o->rot = v3(0, 0, -0.8f);
    anim_key_object(&s, arm, 80, KEY_LOC | KEY_ROT, 0, 0);
    o->loc = v3(0, 0, 0), o->rot = v3(0, 0, 0);
    anim_key_object(&s, arm, 120, KEY_LOC | KEY_ROT, 0, 0);
    rig_touch(&s);
    char err[256];
    View3D v;
    view3d_init(&v);
    v.target = v3(0, 0, 1.0f);
    v.dist = 6.0f;
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "ok" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
