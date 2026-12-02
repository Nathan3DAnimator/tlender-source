// Destruction and foliage in the app (app_destruction.h): operations, the "break here" tool, presets, quick effects.
#include "app_destruction.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "app_sim.h"
#include "i18n.h"
#include "icons.h"
#include "renderer.h"
#include "rigidbody.h"
#include "rigidbody_ops.h"
#include "sim.h"
#include "tasks.h"

void app_destruction_free_meshes(App* app) {
    int freed[256];
    for (;;) {
        int n = destruction_take_freed_meshes(&app->scene, freed, 256);
        for (int i = 0; i < n; i++) {
            Mesh* m = &app->scene.meshes[freed[i]];
            renderer_release_mesh(&app->renderer, &app->vk, m);
            mesh_free(m);
        }
        if (n < 256) break;
    }
}

typedef struct FractureJob {
    int object;
    FractureSettings fs;
    DestrGlue glue;
    int result;
    char err[160];
} FractureJob;

static void fracture_run(App* app, void* user) {
    FractureJob* j = user;
    j->result = destruction_fracture(&app->scene, j->object, &j->fs, &j->glue, NULL, 0, task_busy_id(), j->err, sizeof j->err);
}

void app_destruction_fracture(App* app, int object, const FractureSettings* fs, const DestrGlue* glue) {
    FractureJob j;
    memset(&j, 0, sizeof j);
    j.object = object;
    j.fs = *fs;
    j.glue = *glue;
    j.result = -1;
    app_busy_run(app, N_("Fraturando"), NULL, TASK_CANCELLABLE, fracture_run, &j);
    app_destruction_free_meshes(app);
    if (j.result < 0) {
        app_set_status(app, "%s: %s", TR("Fratura"), j.err[0] ? TR(j.err) : TR("falhou"));
        return;
    }
    const Destructible* t = destruction_get(&app->scene, j.result);
    sim_reset_all(&app->scene);
    app_set_status(app, TR("%d peças, %d colas em %.0f ms"), t->piece_count, t->glue_count, t->fracture_ms);
    undo_push(app, N_("Fraturar"));
}

void app_destruction_remove(App* app, int index, bool keep_pieces) {
    destruction_remove(&app->scene, index, keep_pieces);
    app_destruction_free_meshes(app);
    sim_reset_all(&app->scene);
    undo_push(app, N_("Remover a fratura"));
}

void app_destruction_apply_glue(App* app, int index) {
    destruction_apply_glue(&app->scene, index);
    sim_reset_all(&app->scene);
    undo_push(app, N_("Cola"));
}

// --- Break here ---------------------------------------------------------------------------------------------------------

static int g_break_object = -1; // the object waiting for the click (-1: off)

void app_destruction_break_here(App* app, int object) {
    g_break_object = object;
    app_set_status(app, "%s", TR("Clique na superfície do objeto para quebrar ali (Esc cancela)"));
}

bool app_destruction_break_armed(const App* app) {
    (void)app;
    return g_break_object >= 0;
}

bool app_destruction_input(App* app, float mx, float my, bool hover) {
    if (g_break_object < 0) return false;
    Scene* s = &app->scene;
    if (g_break_object >= s->object_count || app->view.modal != MODAL_NONE) {
        g_break_object = -1;
        return false;
    }
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
        g_break_object = -1;
        app_set_status(app, "%s", TR("Quebrar aqui cancelado"));
        return true;
    }
    ImGuiIO* io = igGetIO_Nil();
    bool nav = io->KeyAlt && app->prefs.emulate_3button;
    if (!hover || nav || !igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) return false;
    // the source object (a piece's destructible: its source)
    int obj = g_break_object;
    int di = destruction_find_object(s, obj);
    const Destructible* t = di >= 0 ? destruction_get(s, di) : NULL;
    int src = obj;
    if (t)
        for (int i = 0; i < s->object_count; i++)
            if (strcmp(s->objects[i].name, t->object) == 0) src = i;
    // the hit: on the source when visible, else on the pieces (the place, in the source's space)
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    float best = FLT_MAX;
    vec3 hit = v3(0, 0, 0), nrm = v3(0, 0, 1);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        bool mine = i == src || (t && o->rigid.cluster == t->id);
        if (!mine || !o->visible || o->type != OBJ_MESH) continue;
        uint32_t face;
        float d = object_ray_hit(s, o, ro, rd, &face);
        if (d < 0 || d >= best) continue;
        best = d;
        hit = v3_add(ro, v3_scale(rd, d));
        nrm = v3_scale(rd, -1.0f);
    }
    if (best == FLT_MAX) {
        app_set_status(app, "%s", TR("Clique na superfície do objeto"));
        return true;
    }
    g_break_object = -1;
    mat4 inv;
    if (!mat4_inverse(object_matrix(&s->objects[src]), &inv)) inv = mat4_identity();
    FractureSettings fs;
    DestrGlue gl;
    if (t) {
        fs = t->fracture;
        gl = t->glue;
    } else {
        fracture_settings_defaults(&fs);
        destr_glue_defaults(&gl);
    }
    fs.use_impact = true;
    fs.impact = mat4_mul_point(inv, hit);
    fs.impact_normal = v3_norm(mat4_mul_dir(inv, nrm));
    if (fs.pattern == FRAC_PAT_STONE || fs.pattern == FRAC_PAT_PLAIN || fs.pattern == FRAC_PAT_WOOD) fs.source = FRAC_SRC_IMPACT;
    app_destruction_fracture(app, src, &fs, &gl);
    return true;
}

// --- Foliage -------------------------------------------------------------------------------------------------------------

void app_foliage_make(App* app, int object) {
    int p = foliage_make_plant(&app->scene, object, NULL, 0.0f);
    if (p < 0) {
        app_set_status(app, "%s", TR("Não foi possível detectar o esqueleto da malha"));
        return;
    }
    const FoliagePlant* fp = foliage_get(&app->scene, p);
    app_set_status(app, TR("Planta com %d segmentos detectados"), fp->seg_count);
    undo_push(app, N_("Tornar planta"));
}

void app_foliage_regenerate(App* app, int index) {
    const FoliagePlant* p = foliage_get(&app->scene, index);
    if (!p) return;
    for (int i = 0; i < app->scene.object_count; i++)
        if (strcmp(app->scene.objects[i].name, p->object) == 0 && app->scene.objects[i].mesh >= 0)
            renderer_release_mesh(&app->renderer, &app->vk, &app->scene.meshes[app->scene.objects[i].mesh]);
    foliage_regenerate(&app->scene, index);
    sim_reset_all(&app->scene);
    undo_push(app, N_("Gerar planta"));
}

void app_foliage_destroy(App* app, int index) {
    foliage_destroy(&app->scene, index);
    app_set_status(app, "%s", TR("A planta quebra no próximo quadro simulado (toque a timeline)"));
}

void app_foliage_remove(App* app, int index) {
    foliage_remove(&app->scene, index);
    undo_push(app, N_("Remover a planta"));
}

// --- Presets -------------------------------------------------------------------------------------------------------------

// A passive ground plane for the pieces when the scene has none.
static void ensure_ground(Scene* s) {
    for (int i = 0; i < s->object_count; i++)
        if ((s->objects[i].rigid.type == RB_PASSIVE && !s->objects[i].rigid.cluster) || strcmp(s->objects[i].name, "Chão") == 0) return;
    // a thick box (top at the cursor): thin shards tunnel through a plane
    int o = scene_add_primitive(s, PRIM_CUBE, v3(s->cursor.x, s->cursor.y, s->cursor.z - 0.25f));
    if (o < 0) return;
    Object* g = &s->objects[o];
    scene_rename_object(s, o, "Chão");
    g->scale = v3(15, 15, 0.25f);
    rigid_body_defaults(&g->rigid, RB_PASSIVE);
    g->rigid.shape = RB_SHAPE_BOX;
    g->collision.use = true;
}

enum {
    PRE_BRICKS = 0, PRE_CONCRETE, PRE_GLASS, PRE_WOOD, PRE_METAL, PRE_TREE_WIND, PRE_TREE_BREAK, PRE_BUSHES, PRE_GRASS, PRE_GROVE,
    QUICK_FRACTURE, QUICK_EXPLODE, QUICK_SHATTER, QUICK_SPLINTER, QUICK_PLANT, PRE_WALL_BALL, PRE_GLASS_BALL, PRE_TREE_BALL, PRE_COUNT
};

static int add_wind(Scene* s, vec3 at, float strength) {
    int e = scene_add_empty(s, at);
    if (e < 0) return -1;
    Object* o = &s->objects[e];
    scene_rename_object(s, e, "Vento");
    phys_field_defaults(&o->field, FIELD_WIND);
    o->field.strength = strength;
    o->field.noise = 0.2f;
    o->rot = v3(0, 1.5707963f, 0.35f); // blowing along +X, a little across
    return e;
}

static int add_box(Scene* s, vec3 at, vec3 size, const char* name) {
    int o = scene_add_primitive(s, PRIM_CUBE, at);
    if (o < 0) return -1;
    scene_rename_object(s, o, name);
    Mesh* m = &s->meshes[s->objects[o].mesh];
    for (uint32_t i = 0; i < m->vert_count; i++) m->co[i] = v3(m->co[i].x * size.x * 0.5f, m->co[i].y * size.y * 0.5f, m->co[i].z * size.z * 0.5f);
    mesh_rebuild(m);
    return o;
}

// A ball on a rope (the rigid bodies' chain) from a passive arm, let go `angle` out so that at the bottom of its
// swing, moving along `dir` (horizontal), its centre passes through `target`. Returns the ball.
static int add_wrecking_ball(Scene* s, vec3 target, vec3 dir, float rope, float radius, float mass, float angle_deg) {
    vec3 pivot = v3_add(target, v3(0, 0, rope));
    int arm = scene_add_primitive(s, PRIM_CUBE, pivot);
    if (arm < 0) return -1;
    scene_rename_object(s, arm, "Braço");
    s->objects[arm].scale = v3(0.15f, 0.15f, 0.15f);
    rigid_body_defaults(&s->objects[arm].rigid, RB_PASSIVE);
    s->objects[arm].rigid.shape = RB_SHAPE_BOX;
    float a = angle_deg * (float)TL_PI / 180.0f;
    vec3 bp = v3_add(pivot, v3_add(v3_scale(dir, -rope * sinf(a)), v3(0, 0, -rope * cosf(a))));
    int ball = scene_add_uv_sphere(s, 32, 16, radius, bp);
    if (ball < 0) return -1;
    Object* ob = &s->objects[ball];
    scene_rename_object(s, ball, "Bola");
    rigid_body_defaults(&ob->rigid, RB_ACTIVE);
    ob->rigid.shape = RB_SHAPE_SPHERE;
    ob->rigid.mass = mass;
    ob->collision.use = true; // it also pushes plants (physics.h colliders)
    ob->color[0] = ob->color[1] = ob->color[2] = 0.15f;
    RigidChainSettings c;
    rigid_chain_defaults(&c);
    c.from = pivot;
    c.to = v3_add(bp, v3_scale(v3_norm(v3_sub(pivot, bp)), radius));
    c.link_length = rope / 12.0f;
    c.thickness = radius * 0.12f;
    c.mass = rigid_chain_link_mass(c.link_length, c.thickness, 7860.0f); // steel: light links stretched under a heavy ball
    c.interlocked = false;
    c.anchor_a = arm;
    c.anchor_b = ball;
    c.pin_end = true;
    rigid_ops_add_chain(s, &c);
    return ball;
}

static void preset_apply(App* app, const SimPreset* pr) {
    Scene* s = &app->scene;
    vec3 c = s->cursor;
    FractureSettings fs;
    DestrGlue gl;
    fracture_settings_defaults(&fs);
    destr_glue_defaults(&gl);
    switch (pr->index) {
    case PRE_BRICKS: {
        ensure_ground(s);
        gl.anchor_height = 0.05f;
        gl.strength = 400.0f;
        int d = destruction_add_bricks(s, c, 3.0f, 2.0f, 0.2f, 0.4f, 0.13f, &gl);
        app_destruction_free_meshes(app);
        if (d >= 0) {
            const Destructible* t = destruction_get(s, d);
            app_set_status(app, TR("%d tijolos, %d colas"), t->piece_count, t->glue_count);
        }
        sim_reset_all(s);
        undo_push(app, N_("Parede de tijolos"));
        return;
    }
    case PRE_WALL_BALL: {
        ensure_ground(s);
        gl.anchor_height = 0.05f;
        gl.strength = 400.0f;
        int d = destruction_add_bricks(s, c, 3.0f, 2.0f, 0.2f, 0.4f, 0.13f, &gl);
        app_destruction_free_meshes(app);
        add_wrecking_ball(s, v3_add(c, v3(0, -0.4f, 1.0f)), v3(0, 1, 0), 5.0f, 0.45f, 600.0f, 55.0f);
        if (d >= 0) {
            const Destructible* t = destruction_get(s, d);
            app_set_status(app, TR("%d tijolos, %d colas"), t->piece_count, t->glue_count);
        }
        sim_reset_all(s);
        undo_push(app, pr->name);
        return;
    }
    case PRE_GLASS_BALL: {
        ensure_ground(s);
        int o = add_box(s, v3_add(c, v3(0, 0, 0.75f)), v3(1.6f, 0.012f, 1.5f), "Vidraça");
        fracture_settings_pattern(&fs, FRAC_PAT_GLASS);
        fs.impact = v3(0, 0, 0.1f);
        fs.impact_normal = v3(0, 1, 0);
        destr_glue_pattern(&gl, FRAC_PAT_GLASS);
        gl.anchor_height = 0.05f;
        // the indices move when the pieces are added: the ball after the fracture
        app_destruction_fracture(app, o, &fs, &gl);
        add_wrecking_ball(s, v3_add(c, v3(0, -0.13f, 0.85f)), v3(0, 1, 0), 2.5f, 0.12f, 8.0f, 50.0f);
        sim_reset_all(s);
        undo_push(app, pr->name);
        return;
    }
    case PRE_TREE_BALL: {
        ensure_ground(s);
        FoliageGen g;
        FoliagePhys ph;
        foliage_gen_defaults(&g, PLANT_TREE);
        foliage_phys_defaults(&ph, PLANT_TREE);
        ph.breakable = true;
        ph.strength = 8.0f;
        ph.hit_impulse = 40.0f;
        ph.leaf_hold = 1.0f;
        g.seed = (int)(c.x * 10.0f);
        int o = foliage_add_plant(s, &g, &ph, c);
        add_wrecking_ball(s, v3_add(c, v3(0, -0.45f, 1.4f)), v3(0, 1, 0), 4.0f, 0.35f, 300.0f, 60.0f);
        if (o >= 0) scene_select_only(s, o);
        sim_reset_all(s);
        undo_push(app, pr->name);
        return;
    }
    case PRE_CONCRETE: {
        ensure_ground(s);
        int o = add_box(s, v3_add(c, v3(0, 0, 1.25f)), v3(3.0f, 0.25f, 2.5f), "Parede de concreto");
        fracture_settings_pattern(&fs, FRAC_PAT_STONE);
        fs.count = 120;
        fs.recursion = 1;
        fs.recursion_chance = 0.3f;
        gl.anchor_height = 0.1f;
        gl.clusters = 12;
        app_destruction_fracture(app, o, &fs, &gl);
        return;
    }
    case PRE_GLASS: {
        ensure_ground(s);
        int o = add_box(s, v3_add(c, v3(0, 0, 1.2f)), v3(1.6f, 0.012f, 1.2f), "Vidro");
        fracture_settings_pattern(&fs, FRAC_PAT_GLASS);
        fs.impact = v3(0.15f, 0, 0.1f);
        fs.impact_normal = v3(0, 1, 0);
        destr_glue_pattern(&gl, FRAC_PAT_GLASS);
        gl.dynamic = true;
        gl.dynamic_impulse = 2.0f;
        app_destruction_fracture(app, o, &fs, &gl);
        return;
    }
    case PRE_WOOD: {
        ensure_ground(s);
        int o = scene_add_primitive(s, PRIM_CYLINDER, v3_add(c, v3(0, 0, 1.0f)));
        if (o < 0) return;
        scene_rename_object(s, o, "Tronco");
        s->objects[o].scale = v3(0.22f, 0.22f, 1.0f);
        fracture_settings_pattern(&fs, FRAC_PAT_WOOD);
        fs.grain = v3(0, 0, 1);
        destr_glue_pattern(&gl, FRAC_PAT_WOOD);
        gl.anchor_height = 0.05f;
        app_destruction_fracture(app, o, &fs, &gl);
        return;
    }
    case PRE_METAL: {
        ensure_ground(s);
        int o = add_box(s, v3_add(c, v3(0, 0, 1.0f)), v3(1.4f, 0.02f, 1.0f), "Placa de metal");
        fracture_settings_pattern(&fs, FRAC_PAT_METAL);
        fs.impact = v3(0, 0, 0.1f);
        fs.impact_normal = v3(0, 1, 0);
        destr_glue_pattern(&gl, FRAC_PAT_METAL);
        app_destruction_fracture(app, o, &fs, &gl);
        return;
    }
    case PRE_TREE_WIND:
    case PRE_TREE_BREAK:
    case PRE_BUSHES:
    case PRE_GRASS:
    case PRE_GROVE: {
        FoliageGen g;
        FoliagePhys ph;
        int shape = pr->index == PRE_BUSHES ? PLANT_BUSH : (pr->index == PRE_GRASS ? PLANT_GRASS : PLANT_TREE);
        foliage_gen_defaults(&g, shape);
        foliage_phys_defaults(&ph, shape);
        if (pr->index == PRE_TREE_BREAK) {
            ph.breakable = true;
            ph.strength = 8.0f;
            ph.hit_impulse = 40.0f;
            ph.leaf_hold = 1.0f;
        }
        int n = pr->index == PRE_BUSHES ? 5 : (pr->index == PRE_GROVE ? 25 : 1);
        int first = -1;
        for (int k = 0; k < n; k++) {
            g.seed = k * 31 + (int)(c.x * 10.0f);
            vec3 at = c;
            if (pr->index == PRE_BUSHES) at = v3_add(c, v3((float)(k % 3) * 1.6f - 1.6f, (float)(k / 3) * 1.6f, 0));
            if (pr->index == PRE_GROVE) at = v3_add(c, v3((float)(k % 5) * 6.0f - 12.0f, (float)(k / 5) * 6.0f - 12.0f, 0));
            int o = foliage_add_plant(s, &g, &ph, at);
            if (first < 0) first = o;
        }
        if (pr->index != PRE_BUSHES) add_wind(s, v3_add(c, v3(-8, 0, 2)), pr->index == PRE_GRASS ? 5.0f : 8.0f);
        if (first >= 0) scene_select_only(s, first);
        sim_reset_all(s);
        undo_push(app, pr->name);
        return;
    }
    default: break;
    }
    // quick effects: the selected mesh objects
    int done = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected || s->objects[i].type != OBJ_MESH) continue;
        if (pr->index == QUICK_PLANT) {
            done += foliage_make_plant(s, i, NULL, 0.0f) >= 0;
            continue;
        }
        if (destruction_find_object(s, i) >= 0 && destruction_find_source(s, i) < 0) continue; // a piece
        fracture_settings_defaults(&fs);
        destr_glue_defaults(&gl);
        switch (pr->index) {
        case QUICK_EXPLODE:
            fracture_settings_pattern(&fs, FRAC_PAT_STONE);
            fs.count = 80;
            gl.strength = 0.0f;
            gl.activate_on_hit = false;
            gl.explode_speed = 6.0f;
            break;
        case QUICK_SHATTER:
            fracture_settings_pattern(&fs, FRAC_PAT_GLASS);
            destr_glue_pattern(&gl, FRAC_PAT_GLASS);
            break;
        case QUICK_SPLINTER:
            fracture_settings_pattern(&fs, FRAC_PAT_WOOD);
            destr_glue_pattern(&gl, FRAC_PAT_WOOD);
            break;
        default: fracture_settings_pattern(&fs, FRAC_PAT_STONE); break;
        }
        ensure_ground(s);
        // the indices move when pieces are added: fracture by name
        char name[TL_NAME_LEN];
        snprintf(name, sizeof name, "%s", s->objects[i].name);
        app_destruction_fracture(app, i, &fs, &gl);
        done++;
        for (int k = 0; k < s->object_count; k++)
            if (strcmp(s->objects[k].name, name) == 0) i = k;
    }
    if (pr->index == QUICK_PLANT && done) undo_push(app, N_("Tornar planta"));
    if (!done) app_set_status(app, "%s", TR("Selecione objetos de malha"));
}

void ui_destruction_presets_register(void);
void ui_destruction_presets_register(void) {
    static const struct {
        const char* cat;
        const char* name;
        const char* hint;
        int icon;
        bool quick;
        int index;
    } P[] = {
        { N_("Destruição"), N_("Parede de tijolos"), N_("Tijolos colados pela área de contato, a base ancorada"), ICON_DS_GLUE, false, PRE_BRICKS },
        { N_("Destruição"), N_("Parede e bola de demolição"), N_("A parede de tijolos e uma bola na corrente que a atinge"),
          ICON_DS_GLUE, false, PRE_WALL_BALL },
        { N_("Destruição"), N_("Vidraça e bola"), N_("Uma vidraça em pé e uma bola pequena que a estilhaça"), ICON_DS_GLASS, false,
          PRE_GLASS_BALL },
        { N_("Vegetação"), N_("Árvore e bola de demolição"), N_("Uma árvore destrutível que a bola atinge no tronco"), ICON_FL_TREE,
          false, PRE_TREE_BALL },
        { N_("Destruição"), N_("Parede de concreto"), N_("Concreto com ruído nas faces internas, clusters que quebram em pedaços menores"),
          ICON_DS_FRACTURE, false, PRE_CONCRETE },
        { N_("Destruição"), N_("Vidro"), N_("Uma vidraça inteira até o impacto, então estilhaços radiais e anéis"), ICON_DS_GLASS, false, PRE_GLASS },
        { N_("Destruição"), N_("Tronco de madeira"), N_("Lascas ao longo da fibra"), ICON_DS_WOOD, false, PRE_WOOD },
        { N_("Destruição"), N_("Placa de metal"), N_("Poucos pedaços, rasgos e um amassado no impacto"), ICON_DS_FRACTURE, false, PRE_METAL },
        { N_("Vegetação"), N_("Árvore com vento"), N_("Uma árvore e um campo de vento com rajadas"), ICON_FL_TREE, false, PRE_TREE_WIND },
        { N_("Vegetação"), N_("Árvore destrutível"), N_("Galhos quebram com o vento forte ou com um impacto"), ICON_FL_TREE, false, PRE_TREE_BREAK },
        { N_("Vegetação"), N_("Arbustos"), N_("Cinco arbustos que os colisores empurram"), ICON_FL_BUSH, false, PRE_BUSHES },
        { N_("Vegetação"), N_("Canteiro de grama com física"),
          N_("Poucas lâminas de malha que balançam, os colisores empurram e quebram (pesado: para áreas grandes, Grama)"), ICON_FL_GRASS,
          false, PRE_GRASS },
        { N_("Vegetação"), N_("Bosque"), N_("25 árvores ao vento"), ICON_FL_TREE, false, PRE_GROVE },
        { N_("Destruição"), N_("Fraturar"), N_("Os objetos selecionados em pedaços de pedra colados"), ICON_DS_FRACTURE, true, QUICK_FRACTURE },
        { N_("Destruição"), N_("Explodir"), N_("Os objetos selecionados em pedaços que voam para fora"), ICON_DS_EXPLODE, true, QUICK_EXPLODE },
        { N_("Destruição"), N_("Estilhaçar"), N_("Os objetos selecionados como vidro"), ICON_DS_GLASS, true, QUICK_SHATTER },
        { N_("Destruição"), N_("Lascar"), N_("Os objetos selecionados como madeira"), ICON_DS_WOOD, true, QUICK_SPLINTER },
        { N_("Vegetação"), N_("Tornar planta"), N_("O esqueleto das malhas selecionadas detectado: elas balançam ao vento"), ICON_FL_TREE, true,
          QUICK_PLANT },
    };
    for (size_t i = 0; i < sizeof P / sizeof *P; i++) {
        SimPreset p;
        memset(&p, 0, sizeof p);
        p.category = P[i].cat;
        p.name = P[i].name;
        p.hint = P[i].hint;
        p.icon = P[i].icon;
        p.quick = P[i].quick;
        p.apply = preset_apply;
        p.index = P[i].index;
        app_sim_preset_register(&p);
    }
}
