// Animatable properties tests (included by test_core.c; `tlender_tests animprop` runs only these): the paths of every
// kind of property (float, bool, enum, color, a material's node input, a modifier, a camera, a light, the scene and
// the World), the field's address back to its path, keys (constant for booleans and enums) and drivers on each kind
// (typed outputs, a typed source read by another driver, a driver owned by the scene), and the round trips through the
// .tlend and the .blend (every export target): the same curves, drivers and values afterwards.
#include "animprop.h"
#include "blend_export.h"
#include "blend_import.h"
#include "fileio.h"
#include "material.h"
#include "modifier.h"
#include "modifier_types.h"
#include "nodes.h"
#include "world.h"

typedef struct ApScene {
    int cube, cam, light, mod;
    char mod_path[96]; // modifiers["<name>"].
} ApScene;

static int ap_first(const Scene* s, int type) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == type) return i;
    return -1;
}

static int ap_named(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static bool ap_setup(Scene* s, ApScene* a) {
    scene_init_default(s);
    a->cube = ap_first(s, OBJ_MESH);
    a->cam = ap_first(s, OBJ_CAMERA);
    a->light = ap_first(s, OBJ_LIGHT);
    a->mod = a->cube >= 0 ? mods_add(s, a->cube, MOD_SUBSURF) : -1;
    if (a->mod >= 0) snprintf(a->mod_path, sizeof a->mod_path, "modifiers[\"%s\"].", s->mods.items[a->mod].name);
    if (!s->world.tree) world_ensure_tree(&s->world, &s->render);
    return a->cube >= 0 && a->cam >= 0 && a->light >= 0 && a->mod >= 0 && s->world.tree;
}

static float ap_value(Scene* s, int owner, const char* path) {
    AnimPropRef r;
    return animprop_resolve(s, owner, path, &r) ? animprop_get(&r) : NAN;
}

static bool ap_set(Scene* s, int owner, const char* path, float v) {
    AnimPropRef r;
    if (!animprop_resolve(s, owner, path, &r)) return false;
    animprop_set(s, &r, v);
    return true;
}

// Sets the value and keys it at frame (every element of an array path given without its element)
static bool ap_key(Scene* s, int owner, const char* path, float v, float frame) {
    if (!ap_set(s, owner, path, v)) return false;
    return animprop_key(s, owner, path, 1, -1, frame, 0) == 1;
}

#define AP_PRINCIPLED "material_slots[0].material.node_tree.nodes[\"Principled BSDF\"].inputs[\"Base Color\"].default_value"
#define AP_BACKGROUND "world.node_tree.nodes[\"Background\"].inputs[\"Strength\"].default_value"

// --- Paths and the field's address -----------------------------------------------------------------------------------
static void test_animprop_paths(void) {
    static Scene s;
    ApScene a;
    if (!ap_setup(&s, &a)) {
        CHECK(false, "animprop: cena de teste");
        scene_clear(&s);
        return;
    }
    Object* L = &s.objects[a.light];
    Object* C = &s.objects[a.cam];
    Object* B = &s.objects[a.cube];
    Modifier* md = &s.mods.items[a.mod];
    char mp[160];
    struct {
        int owner;
        const char* path;
        const void* ptr;
        uint32_t mask;
        int kind;
    } cases[] = {
        { a.light, "data.energy", &L->light_power_w, 0, APK_FLOAT },
        { a.light, "data.color[1]", &L->light_color[1], 0, APK_FLOAT },
        { a.light, "data.type", &L->light_type, 0, APK_ENUM },
        { a.light, "data.use_shadow", &L->lx.cast_shadow, 0, APK_BOOL },
        { a.cube, "hide_render", &B->hide_render, 0, APK_BOOL },
        { a.cube, "display_type", &B->display_type, 0, APK_ENUM },
        { a.cube, "color[2]", &B->color[2], 0, APK_FLOAT },
        { a.cam, "data.lens", &C->cam_lens_mm, 0, APK_FLOAT },
        { a.cam, "data.dof.use_dof", &C->cam.use_dof, 0, APK_BOOL },
        { a.cam, "data.show_passepartout", &C->cam.flags, CAM_SHOW_PASSEPARTOUT, APK_BOOL },
        { TL_OWNER_SCENE, "render.film_transparent", &s.render.film_transparent, 0, APK_BOOL },
        { TL_OWNER_SCENE, "cycles.samples", &s.render.samples, 0, APK_INT },
        { TL_OWNER_SCENE, "gravity[2]", &s.gravity.z, 0, APK_FLOAT },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        AnimPropRef r;
        bool ok = animprop_resolve(&s, cases[i].owner, cases[i].path, &r);
        CHECK(ok && r.ptr == cases[i].ptr && r.kind == cases[i].kind && (!cases[i].mask || r.mask == cases[i].mask),
              "animprop: %s resolve no valor certo (tipo %d)", cases[i].path, ok ? r.kind : -1);
        AnimPropAt at;
        char ep[TL_CURVE_PROP_LEN];
        ok = animprop_find(&s, a.cube, cases[i].ptr, cases[i].mask, &at);
        int k = animprop_path_elem(cases[i].path, NULL);
        if (ok) animprop_elem_path(&at, k < 0 ? 0 : k, ep, sizeof ep);
        CHECK(ok && at.owner == cases[i].owner && strcmp(ep, cases[i].path) == 0, "animprop: o campo de %s acha o caminho (%s)",
              cases[i].path, ok ? ep : "nada");
    }
    // Modifier: an int and a bit of the flags
    snprintf(mp, sizeof mp, "%slevels", a.mod_path);
    AnimPropRef r;
    CHECK(animprop_resolve(&s, a.cube, mp, &r) && r.ptr == &md->subsurf.levels && r.kind == APK_INT, "animprop: %s", mp);
    AnimPropAt at;
    CHECK(animprop_find(&s, a.cube, &md->subsurf.levels, 0, &at) && at.owner == a.cube && strcmp(at.path, mp) == 0,
          "animprop: o campo dos níveis acha %s", mp);
    snprintf(mp, sizeof mp, "%sshow_viewport", a.mod_path);
    CHECK(animprop_find(&s, a.cube, &md->flags, MODF_VIEWPORT, &at) && strcmp(at.path, mp) == 0, "animprop: bit %s", mp);
    // Material node input (a color of 4) and the World's
    NodeTree* mt = s.materials[s.objects[a.cube].mat_slots[0]].tree;
    int pn = nodetree_surface_principled(mt);
    const NodeDef* pd = node_def(NODE_BSDF_PRINCIPLED);
    int bc = -1;
    for (int k = 0; pd && k < pd->nin; k++)
        if (strcmp(pd->in[k].name, "Base Color") == 0) bc = k;
    CHECK(pn >= 0 && bc >= 0 && animprop_find(&s, a.cube, &mt->nodes[pn].in[bc][2], 0, &at) && at.owner == a.cube &&
              at.count == 4 && at.first == 2 && strcmp(at.path, AP_PRINCIPLED) == 0,
          "animprop: Base Color do material acha o caminho do Blender (%s)", at.path);
    CHECK(animprop_resolve(&s, a.cube, AP_PRINCIPLED "[2]", &r) && pn >= 0 && bc >= 0 && r.ptr == &mt->nodes[pn].in[bc][2],
          "animprop: o caminho do material resolve na entrada do node");
    CHECK(animprop_resolve(&s, TL_OWNER_SCENE, AP_BACKGROUND, &r) && r.kind == APK_FLOAT, "animprop: força do Mundo");
    // Nothing for unknown paths, arrays without their element, elements past the end
    CHECK(!animprop_resolve(&s, a.light, "data.nada", &r) && !animprop_resolve(&s, a.light, "data.color", &r) &&
              !animprop_resolve(&s, a.light, "data.color[3]", &r) && !animprop_resolve(&s, a.cube, "data.lens", &r),
          "animprop: caminhos inválidos não resolvem");
    // Values are kept in their type: rounding, booleans, ranges, enums
    ap_set(&s, a.cube, mp, 0.0f);
    CHECK(!(md->flags & MODF_VIEWPORT), "animprop: bit desligado pelo valor 0");
    ap_set(&s, a.light, "data.type", 2.4f);
    CHECK(L->light_type == LIGHT_SPOT, "animprop: enum arredondado (%d)", L->light_type);
    ap_set(&s, a.light, "data.spot_blend", 3.0f);
    CHECK(L->light_spot_blend == 1.0f, "animprop: valor preso no intervalo (%g)", L->light_spot_blend);
    char label[200];
    CHECK(animprop_label(&s, a.light, "data.energy", label, sizeof label) && strstr(label, L->name), "animprop: rótulo (%s)", label);
    scene_clear(&s);
}

// --- Keys --------------------------------------------------------------------------------------------------------------
static void ap_build_keys(Scene* s, const ApScene* a) {
    char lv[160], sv[160];
    snprintf(lv, sizeof lv, "%slevels", a->mod_path);
    snprintf(sv, sizeof sv, "%sshow_viewport", a->mod_path);
    ap_key(s, a->light, "data.energy", 1000.0f, 1.0f);
    ap_key(s, a->light, "data.energy", 2000.0f, 11.0f);
    ap_key(s, a->cube, "hide_render", 0.0f, 1.0f);
    ap_key(s, a->cube, "hide_render", 1.0f, 10.0f);
    ap_key(s, a->light, "data.type", LIGHT_POINT, 1.0f);
    ap_key(s, a->light, "data.type", LIGHT_SPOT, 10.0f);
    ap_key(s, a->cube, "display_type", DISPLAY_SOLID, 1.0f);
    ap_key(s, a->cube, "display_type", DISPLAY_WIRE, 10.0f);
    for (int k = 0; k < 3; k++) {
        char p[64];
        snprintf(p, sizeof p, "data.color[%d]", k);
        ap_key(s, a->light, p, 0.0f, 1.0f);
        ap_key(s, a->light, p, 1.0f, 11.0f);
    }
    for (int k = 0; k < 4; k++) {
        char p[TL_CURVE_PROP_LEN];
        snprintf(p, sizeof p, AP_PRINCIPLED "[%d]", k);
        ap_key(s, a->cube, p, k == 3 ? 1.0f : 0.2f, 1.0f);
        ap_key(s, a->cube, p, k == 3 ? 1.0f : 0.8f, 11.0f);
    }
    ap_key(s, a->cube, lv, 1.0f, 1.0f);
    ap_key(s, a->cube, lv, 3.0f, 11.0f);
    ap_key(s, a->cube, sv, 1.0f, 1.0f);
    ap_key(s, a->cube, sv, 0.0f, 5.0f);
    ap_key(s, a->cam, "data.lens", 50.0f, 1.0f);
    ap_key(s, a->cam, "data.lens", 100.0f, 11.0f);
    ap_key(s, a->cam, "data.dof.use_dof", 0.0f, 1.0f);
    ap_key(s, a->cam, "data.dof.use_dof", 1.0f, 6.0f);
    ap_key(s, TL_OWNER_SCENE, "render.film_transparent", 0.0f, 1.0f);
    ap_key(s, TL_OWNER_SCENE, "render.film_transparent", 1.0f, 8.0f);
    ap_key(s, TL_OWNER_SCENE, "cycles.samples", 16.0f, 1.0f);
    ap_key(s, TL_OWNER_SCENE, "cycles.samples", 116.0f, 11.0f);
    ap_key(s, TL_OWNER_SCENE, AP_BACKGROUND, 0.5f, 1.0f);
    ap_key(s, TL_OWNER_SCENE, AP_BACKGROUND, 1.5f, 11.0f);
}

// The values the keys of ap_build_keys give at frames 1, 6 and 10 (owner, path, value at each)
typedef struct ApExpect {
    int which; // 0 cube, 1 camera, 2 light, 3 scene
    const char* path;
    float v[3];
    float tol;
} ApExpect;

// Frames 1 and 11 are keys, 6 is halfway (an ease of two keys passes the middle value there)
static const ApExpect AP_KEYED[] = {
    { 2, "data.energy", { 1000.0f, 1500.0f, 2000.0f }, 0.01f },
    { 0, "hide_render", { 0.0f, 0.0f, 1.0f }, 0.0f },
    { 2, "data.type", { LIGHT_POINT, LIGHT_POINT, LIGHT_SPOT }, 0.0f },
    { 0, "display_type", { DISPLAY_SOLID, DISPLAY_SOLID, DISPLAY_WIRE }, 0.0f },
    { 2, "data.color[0]", { 0.0f, 0.5f, 1.0f }, 1e-5f },
    { 0, AP_PRINCIPLED "[1]", { 0.2f, 0.5f, 0.8f }, 1e-5f },
    { 1, "data.lens", { 50.0f, 75.0f, 100.0f }, 1e-3f },
    { 1, "data.dof.use_dof", { 0.0f, 1.0f, 1.0f }, 0.0f },
    { 3, "render.film_transparent", { 0.0f, 0.0f, 1.0f }, 0.0f },
    { 3, "cycles.samples", { 16.0f, 66.0f, 116.0f }, 0.0f },
    { 3, AP_BACKGROUND, { 0.5f, 1.0f, 1.5f }, 1e-5f },
};

static int ap_owner(const ApScene* a, int which) {
    return which == 0 ? a->cube : which == 1 ? a->cam : which == 2 ? a->light : TL_OWNER_SCENE;
}

static void ap_check_keyed(Scene* s, const ApScene* a, const char* what) {
    static const float frames[3] = { 1.0f, 6.0f, 11.0f };
    char lv[160], sv[160];
    snprintf(lv, sizeof lv, "%slevels", a->mod_path);
    snprintf(sv, sizeof sv, "%sshow_viewport", a->mod_path);
    for (int f = 0; f < 3; f++) {
        s->frame_current = (int)frames[f];
        anim_evaluate_scene(s, frames[f]);
        for (size_t i = 0; i < sizeof AP_KEYED / sizeof AP_KEYED[0]; i++) {
            const ApExpect* x = &AP_KEYED[i];
            float v = ap_value(s, ap_owner(a, x->which), x->path);
            CHECK(fabsf(v - x->v[f]) <= x->tol, "animprop %s: %s no quadro %g = %g (esperado %g)", what, x->path, frames[f], v, x->v[f]);
        }
        float levels = ap_value(s, a->cube, lv), vis = ap_value(s, a->cube, sv);
        static const float want_l[3] = { 1, 2, 3 }, want_v[3] = { 1, 0, 0 };
        CHECK(levels == want_l[f] && vis == want_v[f], "animprop %s: modificador no quadro %g: níveis %g, viewport %g", what,
              frames[f], levels, vis);
    }
}

static void test_animprop_keys(void) {
    static Scene s;
    ApScene a;
    if (!ap_setup(&s, &a)) {
        CHECK(false, "animprop: cena de teste");
        scene_clear(&s);
        return;
    }
    ap_build_keys(&s, &a);
    // Discrete properties get constant keys; the curves live in their owners' actions
    FCurve* hr = animprop_curve(&s, a.cube, "hide_render", 0, false);
    FCurve* ty = animprop_curve(&s, a.light, "data.type", 0, false);
    FCurve* en = animprop_curve(&s, a.light, "data.energy", 0, false);
    CHECK(hr && hr->count == 2 && hr->keys[0].interp == INTERP_CONSTANT && ty && ty->keys[0].interp == INTERP_CONSTANT &&
              en && en->keys[0].interp == INTERP_BEZIER,
          "animprop: chaves constantes no booleano e no enum, Bézier no número");
    CHECK(animprop_curve(&s, TL_OWNER_SCENE, "cycles.samples", 0, false) && s.scene_anim_action >= 0,
          "animprop: as curvas da cena na ação da cena");
    int st = animprop_state(&s, a.light, "data.color", 3, -1, 11.0f, 0);
    CHECK(st == (APS_ANIMATED | APS_KEYED), "animprop: estado da cor no quadro com chave (%d)", st);
    st = animprop_state(&s, a.light, "data.color", 3, -1, 5.0f, 0);
    CHECK(st == APS_ANIMATED, "animprop: estado da cor entre as chaves (%d)", st);
    ap_check_keyed(&s, &a, "chaves");
    // Delete and clear
    CHECK(animprop_unkey(&s, a.light, "data.color", 3, -1, 11.0f, 0) == 3, "animprop: apagar a chave da cor (3 curvas)");
    CHECK(animprop_clear(&s, a.light, "data.color", 3, 0, 0) == 1 && !animprop_curve(&s, a.light, "data.color[0]", 0, false) &&
              animprop_curve(&s, a.light, "data.color[1]", 0, false),
          "animprop: limpar só o elemento pedido");
    scene_clear(&s);
}

// --- Drivers ---------------------------------------------------------------------------------------------------------
static int ap_driver_expr(Scene* s, int owner, const char* path, const char* expr) {
    int d = rig_driver_add(s, owner, "", CH_PROP, path);
    if (d < 0) return -1;
    Driver* dr = &s->rig.drivers[d];
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "%s", expr);
    dr->var_count = 0;
    rig_touch(s);
    return d;
}

// A driver reading one property (var) through an expression
static int ap_driver_var(Scene* s, int owner, const char* path, int src_owner, const char* src_path, const char* expr) {
    int d = ap_driver_expr(s, owner, path, expr);
    if (d < 0) return -1;
    Driver* dr = &s->rig.drivers[d];
    memset(&dr->vars[0], 0, sizeof dr->vars[0]);
    snprintf(dr->vars[0].name, sizeof dr->vars[0].name, "var");
    dr->vars[0].type = DVAR_SINGLE_PROP;
    dr->vars[0].t[0].object = src_owner;
    dr->vars[0].t[0].channel = CH_PROP;
    snprintf(dr->vars[0].t[0].prop, sizeof dr->vars[0].t[0].prop, "%s", src_path);
    dr->vars[0].t[1] = dr->vars[0].t[0];
    dr->var_count = 1;
    rig_touch(s);
    return d;
}

static void ap_build_drivers(Scene* s, const ApScene* a) {
    char lv[160];
    snprintf(lv, sizeof lv, "%slevels", a->mod_path);
    ap_driver_expr(s, a->light, "data.energy", "frame * 10");
    ap_driver_var(s, a->cube, "hide_render", a->light, "data.energy", "var > 50");   // a bool from a typed source
    ap_driver_expr(s, a->light, "data.type", "2 if frame > 5 else 0");               // an enum
    ap_driver_expr(s, a->light, "data.color[1]", "0.25");                             // a color element
    ap_driver_expr(s, a->cube, AP_PRINCIPLED "[0]", "frame / 20");                    // a material's node input
    ap_driver_expr(s, a->cube, lv, "frame // 2");                                     // a modifier's int
    ap_driver_var(s, a->cam, "data.lens", TL_OWNER_SCENE, "cycles.samples", "var");  // a camera, reading the scene
    ap_driver_expr(s, TL_OWNER_SCENE, "render.resolution_percentage", "50 + frame"); // owned by the scene
    ap_driver_var(s, TL_OWNER_SCENE, AP_BACKGROUND, a->cam, "data.lens", "var / 100"); // the World, reading a camera
}

static void ap_check_drivers(Scene* s, const ApScene* a, const char* what) {
    char lv[160];
    snprintf(lv, sizeof lv, "%slevels", a->mod_path);
    ap_set(s, TL_OWNER_SCENE, "cycles.samples", 64.0f);
    for (int f = 3; f <= 7; f += 4) {
        s->frame_current = f; // drivers read `frame` from the scene (app_set_frame sets it)
        anim_evaluate_scene(s, (float)f);
        anim_evaluate_scene(s, (float)f); // the hashes see the sources settled
        float e = ap_value(s, a->light, "data.energy");
        CHECK(e == 10.0f * f, "animprop %s: driver na potência no quadro %d = %g", what, f, e);
        CHECK(ap_value(s, a->cube, "hide_render") == (10.0f * f > 50.0f ? 1.0f : 0.0f), "animprop %s: driver booleano lendo outro driver (quadro %d)", what, f);
        CHECK(ap_value(s, a->light, "data.type") == (f > 5 ? LIGHT_SPOT : LIGHT_POINT), "animprop %s: driver no enum (quadro %d)", what, f);
        CHECK(ap_value(s, a->light, "data.color[1]") == 0.25f, "animprop %s: driver na cor", what);
        CHECK(fabsf(ap_value(s, a->cube, AP_PRINCIPLED "[0]") - (float)f / 20.0f) < 1e-6f, "animprop %s: driver na entrada do material (quadro %d)", what, f);
        CHECK(ap_value(s, a->cube, lv) == (float)(f / 2), "animprop %s: driver nos níveis do modificador (quadro %d) = %g", what, f,
              ap_value(s, a->cube, lv));
        CHECK(ap_value(s, a->cam, "data.lens") == 64.0f, "animprop %s: driver na lente lendo a cena = %g", what, ap_value(s, a->cam, "data.lens"));
        CHECK(ap_value(s, TL_OWNER_SCENE, "render.resolution_percentage") == 50.0f + f, "animprop %s: driver da cena (quadro %d)", what, f);
        CHECK(fabsf(ap_value(s, TL_OWNER_SCENE, AP_BACKGROUND) - 0.64f) < 1e-6f, "animprop %s: driver no Mundo lendo a câmera = %g", what,
              ap_value(s, TL_OWNER_SCENE, AP_BACKGROUND));
    }
    int errors = 0;
    for (int d = 0; d < s->rig.driver_count; d++) errors += rig_driver_error(s, d) != NULL;
    CHECK(errors == 0 && s->rig.driver_count == 9, "animprop %s: %d drivers, %d com erro", what, s->rig.driver_count, errors);
}

static void test_animprop_drivers(void) {
    static Scene s;
    ApScene a;
    if (!ap_setup(&s, &a)) {
        CHECK(false, "animprop: cena de teste");
        scene_clear(&s);
        return;
    }
    ap_build_drivers(&s, &a);
    ap_check_drivers(&s, &a, "drivers");
    scene_clear(&s);
}

// A driver's value written as Blender writes it (animprop_quantize_driven), measured in Blender 5.3: booleans true
// only above 1 - FLT_EPSILON, ints and enums cut toward zero. The "switch" bones of the FNAF 2 rigs (NovaBandit) drive
// hide with `1 - location*2` and stop at 0.219: 0.562, shown in Blender (it stayed hidden with the keys' > 0.5).
static void test_animprop_driven_values(void) {
    AnimPropRef b = { .kind = APK_BOOL, .lo = 0.0f, .hi = 1.0f };
    AnimPropRef i = { .kind = APK_INT, .lo = 1.0f, .hi = 0.0f };
    AnimPropRef e = { .kind = APK_ENUM, .lo = 1.0f, .hi = 0.0f, .enum_count = 6 };
    static const float bools[][2] = { { -2.7f, 0 }, { -1, 0 }, { 0, 0 }, { 0.5f, 0 }, { 0.562f, 0 }, { 0.9f, 0 }, { 0.9999f, 0 },
                                      { 0.99999994f, 1 }, { 1, 1 }, { 1.5f, 1 }, { 2.7f, 1 } };
    static const float ints[][2] = { { -2.7f, -2 }, { -1.5f, -1 }, { -0.7f, 0 }, { 0.5f, 0 }, { 0.7f, 0 }, { 1.5f, 1 },
                                     { 1.9999f, 1 }, { 2.5f, 2 }, { 2.7f, 2 }, { 3.2f, 3 }, { 99.99999f, 99 } };
    int bad = 0;
    for (int k = 0; k < (int)(sizeof bools / sizeof bools[0]); k++) bad += animprop_quantize_driven(&b, bools[k][0]) != bools[k][1];
    for (int k = 0; k < (int)(sizeof ints / sizeof ints[0]); k++) bad += animprop_quantize_driven(&i, ints[k][0]) != ints[k][1];
    CHECK(bad == 0, "animprop: valor de driver em bool/int como o Blender (%d diferentes)", bad);
    CHECK(animprop_quantize_driven(&e, 1.5f) == 1.0f && animprop_quantize_driven(&e, 2.7f) == 2.0f, "animprop: driver no enum cortado");
    CHECK(animprop_quantize(&b, 0.562f) == 1.0f && animprop_quantize(&i, 2.7f) == 3.0f, "animprop: as keys continuam arredondando");
    // A curve read near a key: on it only within 0.0001 (Blender's evaluation), not the 0.005 of inserting keys (the
    // balloon of the FNAF 2 Balloon Boy: location*5 = 0.9975 through a (0,0)-(1,1) mapping curve, shown in Blender)
    FCurve cu;
    fcurve_init(&cu, "", CH_LOC_X, NULL);
    fcurve_insert_ex(&cu, 0.0f, 0.0f, INTERP_LINEAR, 0);
    fcurve_insert_ex(&cu, 1.0f, 10.0f, INTERP_LINEAR, 0);
    float c1 = fcurve_eval(&cu, 0.9975f), c2 = fcurve_eval(&cu, 0.9999f), c3 = fcurve_eval(&cu, 0.99995f), c4 = fcurve_eval(&cu, 0.0001f);
    CHECK(fabsf(c1 - 9.975f) < 1e-4f && fabsf(c2 - 9.999f) < 1e-3f && c3 == 10.0f && c4 == 0.0f,
          "animprop: curva perto da chave como o Blender (%g %g %g %g; o Blender 9.975 9.999 10 0)", c1, c2, c3, c4);
    fcurve_free(&cu);

    static Scene s;
    ApScene a;
    if (!ap_setup(&s, &a)) {
        CHECK(false, "animprop: cena de teste");
        scene_clear(&s);
        return;
    }
    char lv[160];
    snprintf(lv, sizeof lv, "%slevels", a.mod_path);
    ap_driver_expr(&s, a.cube, "hide_render", "1 - frame * 0.0876"); // quadro 5: 0.562
    ap_driver_expr(&s, a.cube, lv, "frame * 0.54");                  // quadro 5: 2.7
    s.frame_current = 5;
    anim_evaluate_scene(&s, 5.0f);
    anim_evaluate_scene(&s, 5.0f);
    CHECK(ap_value(&s, a.cube, "hide_render") == 0.0f, "animprop: driver com 0,562 num bool mostra (o Blender)");
    CHECK(ap_value(&s, a.cube, lv) == 2.0f, "animprop: driver com 2,7 num int dá 2 = %g", ap_value(&s, a.cube, lv));
    // An int group input that the importer expanded into float inputs (Driver.round; the "Iris" IntFactor 0..1 of the
    // FNAF 2 eyes: location*2 = 0.96 gives 0, 1.32 gives 1), kept through the .tlend
    ap_driver_expr(&s, a.cube, AP_PRINCIPLED "[1]", "frame * 0.192"); // quadro 5: 0.96
    int rd = rig_driver_find(&s, a.cube, "", CH_PROP, AP_PRINCIPLED "[1]");
    if (rd >= 0) s.rig.drivers[rd].round = DROUND_INT, s.rig.drivers[rd].round_lo = 0.0f, s.rig.drivers[rd].round_hi = 1.0f;
    anim_evaluate_scene(&s, 5.0f);
    anim_evaluate_scene(&s, 5.0f);
    float r5 = ap_value(&s, a.cube, AP_PRINCIPLED "[1]");
    s.frame_current = 7; // 1.344: 1
    anim_evaluate_scene(&s, 7.0f);
    anim_evaluate_scene(&s, 7.0f);
    float r7 = ap_value(&s, a.cube, AP_PRINCIPLED "[1]");
    CHECK(rd >= 0 && r5 == 0.0f && r7 == 1.0f, "animprop: driver cortado como a entrada int do grupo (%g, %g; o Blender 0, 1)", r5, r7);
    const char* tdir = getenv("TEMP");
    char err[256] = "", path[1100];
    snprintf(path, sizeof path, "%s/tlender_animprop_round.tlend", tdir && tdir[0] ? tdir : ".");
    View3D v;
    view3d_init(&v);
    static Scene t;
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    scene_init_empty(&t);
    ok = ok && scene_load_file(&t, &v, path, err, sizeof err);
    int td = -1;
    for (int d = 0; ok && d < t.rig.driver_count; d++)
        if (strcmp(t.rig.drivers[d].prop, AP_PRINCIPLED "[1]") == 0) td = d;
    CHECK(td >= 0 && t.rig.drivers[td].round == DROUND_INT && t.rig.drivers[td].round_hi == 1.0f, "animprop: Driver.round no .tlend (%s)", err);
    scene_clear(&t);
    scene_clear(&s);
}

// --- .tlend and .blend round trips ----------------------------------------------------------------------------------------
static bool ap_find_again(const Scene* s, ApScene* a, const char* cube, const char* cam, const char* light, const char* mod_path) {
    a->cube = ap_named(s, cube);
    a->cam = ap_named(s, cam);
    a->light = ap_named(s, light);
    snprintf(a->mod_path, sizeof a->mod_path, "%s", mod_path);
    return a->cube >= 0 && a->cam >= 0 && a->light >= 0;
}

// Every curve of both scenes (by owner name and path) has the same keys
static int ap_compare_curves(const Scene* x, const Scene* y, char* first_bad, size_t cap) {
    int bad = 0;
    for (int pass = 0; pass < 2; pass++) {
        const Scene* s = pass ? y : x;
        const Scene* o = pass ? x : y;
        for (int i = -1; i < s->object_count; i++) {
            const Action* act = scene_action_c(s, i < 0 ? s->scene_anim_action : s->objects[i].layer_action[0]);
            int j = i < 0 ? -1 : ap_named(o, s->objects[i].name);
            const Action* oact = scene_action_c(o, i < 0 ? o->scene_anim_action : (j >= 0 ? o->objects[j].layer_action[0] : -1));
            for (int c = 0; act && c < act->curve_count; c++) {
                const FCurve* cu = &act->curves[c];
                if (cu->channel != CH_PROP || cu->bone[0]) continue;
                AnimPropRef r;
                if (!animprop_resolve((Scene*)s, i < 0 ? TL_OWNER_SCENE : i, cu->prop, &r)) continue;
                const FCurve* oc = oact ? action_find_curve_c(oact, "", CH_PROP, cu->prop) : NULL;
                bool same = oc && oc->count == cu->count;
                for (int k = 0; same && k < cu->count; k++)
                    same = fabsf(oc->keys[k].frame - cu->keys[k].frame) < 1e-4f && fabsf(oc->keys[k].value - cu->keys[k].value) < 1e-4f &&
                           oc->keys[k].interp == cu->keys[k].interp;
                if (!same) {
                    if (!bad) snprintf(first_bad, cap, "%s %s", i < 0 ? "cena" : s->objects[i].name, cu->prop);
                    bad++;
                }
            }
        }
    }
    return bad;
}

static int ap_compare_drivers(const Scene* x, const Scene* y, char* first_bad, size_t cap) {
    int bad = 0;
    for (int d = 0; d < x->rig.driver_count; d++) {
        const Driver* a = &x->rig.drivers[d];
        int owner = a->object < 0 ? a->object : ap_named(y, x->objects[a->object].name);
        int k = owner == -1 ? -1 : rig_driver_find(y, owner, a->bone, a->channel, a->prop);
        const Driver* b = k >= 0 ? &y->rig.drivers[k] : NULL;
        bool same = b && b->type == a->type && strcmp(b->expr, a->expr) == 0 && b->var_count == a->var_count;
        for (int v = 0; same && v < a->var_count; v++) {
            const DriverTarget* ta = &a->vars[v].t[0];
            const DriverTarget* tb = &b->vars[v].t[0];
            int to = ta->object < 0 ? ta->object : ap_named(y, x->objects[ta->object].name);
            same = b->vars[v].type == a->vars[v].type && tb->object == to && strcmp(tb->prop, ta->prop) == 0;
        }
        if (!same) {
            if (!bad) snprintf(first_bad, cap, "%s", a->prop);
            bad++;
        }
    }
    return bad + abs(x->rig.driver_count - y->rig.driver_count);
}

static void test_animprop_files(void) {
    static Scene s, t;
    ApScene a;
    if (!ap_setup(&s, &a)) {
        CHECK(false, "animprop: cena de teste");
        scene_clear(&s);
        return;
    }
    ap_build_keys(&s, &a);
    char cube[TL_NAME_LEN], cam[TL_NAME_LEN], light[TL_NAME_LEN];
    snprintf(cube, sizeof cube, "%s", s.objects[a.cube].name);
    snprintf(cam, sizeof cam, "%s", s.objects[a.cam].name);
    snprintf(light, sizeof light, "%s", s.objects[a.light].name);
    // A second scene with the drivers (keys and drivers on one property would hide each other)
    static Scene sd;
    ApScene ad;
    ap_setup(&sd, &ad);
    ap_build_drivers(&sd, &ad);
    const char* tdir = getenv("TEMP");
    char err[256] = "", path[1100];
    View3D v;
    view3d_init(&v);
    // .tlend
    for (int k = 0; k < 2; k++) {
        Scene* src = k ? &sd : &s;
        snprintf(path, sizeof path, "%s/tlender_animprop_%d.tlend", tdir && tdir[0] ? tdir : ".", k);
        bool ok = scene_save_file(src, &v, path, err, sizeof err);
        scene_init_empty(&t);
        ok = ok && scene_load_file(&t, &v, path, err, sizeof err);
        CHECK(ok, "animprop: .tlend gravado e lido (%s)", err);
        ApScene b;
        if (ok && ap_find_again(&t, &b, cube, cam, light, a.mod_path)) {
            char bad[200] = "";
            int n = ap_compare_curves(src, &t, bad, sizeof bad);
            CHECK(n == 0, "animprop: .tlend: %d curvas diferentes (%s)", n, bad);
            n = ap_compare_drivers(src, &t, bad, sizeof bad);
            CHECK(n == 0, "animprop: .tlend: %d drivers diferentes (%s)", n, bad);
            if (k) ap_check_drivers(&t, &b, ".tlend");
            else ap_check_keyed(&t, &b, ".tlend");
        }
        scene_clear(&t);
        tl_remove_file(path);
    }
    // .blend, every target version: export, import, the same curves, drivers and values
    for (int ti = 0; ti < blend_export_target_count(); ti++) {
        const BlendTarget* tg = blend_export_target(ti);
        for (int k = 0; k < 2; k++) {
            Scene* src = k ? &sd : &s;
            snprintf(path, sizeof path, "%s/tlender_animprop_%d_%d.blend", tdir && tdir[0] ? tdir : ".", tg->version, k);
            BlendExportOptions eo;
            blend_export_options_default(&eo);
            eo.target_version = tg->version;
            BlendExportReport rep;
            bool ok = blend_export_file(src, path, &eo, &rep, err, sizeof err);
            CHECK(ok, "animprop: exportar .blend %d (%s)", tg->version, err);
            if (!ok) continue;
            BlendImportOptions io;
            blend_import_options_default(&io);
            io.append = false;
            BlendImport imp;
            scene_init_empty(&t);
            ok = blend_import_file(&t, path, &io, &imp, err, sizeof err);
            CHECK(ok, "animprop: .blend %d lido de volta (%s)", tg->version, err);
            ApScene b;
            if (ok) {
                blend_import_free(&imp);
                if (ap_find_again(&t, &b, cube, cam, light, a.mod_path)) {
                    char bad[200] = "";
                    int n = ap_compare_curves(src, &t, bad, sizeof bad);
                    CHECK(n == 0, "animprop: .blend %d: %d curvas diferentes (%s)", tg->version, n, bad);
                    n = ap_compare_drivers(src, &t, bad, sizeof bad);
                    CHECK(n == 0, "animprop: .blend %d: %d drivers diferentes (%s)", tg->version, n, bad);
                    char what[32];
                    snprintf(what, sizeof what, ".blend %d", tg->version);
                    if (k) ap_check_drivers(&t, &b, what);
                    else ap_check_keyed(&t, &b, what);
                } else {
                    CHECK(false, "animprop: .blend %d: objetos com os mesmos nomes", tg->version);
                }
            }
            scene_clear(&t);
            if (!getenv("TLENDER_ANIMPROP_KEEP")) tl_remove_file(path);
        }
    }
    scene_clear(&sd);
    scene_clear(&s);
}

static void test_animprop_all(void) {
    test_animprop_paths();
    test_animprop_keys();
    test_animprop_drivers();
    test_animprop_driven_values();
    test_animprop_files();
}
