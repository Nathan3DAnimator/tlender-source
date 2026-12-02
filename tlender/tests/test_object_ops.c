// Object Mode operators on the selection (object_ops.h, plan item M7a): Apply, Set Origin, Select Random and Select
// Mirror. Included by test_core.c.
#include "object_ops.h"
#include "edit.h"
#include "modifier.h"
#include "shapekey.h"
#include "channel_box.h"
#include "data_api.h"
#include "op_registry.h"
#include "time_slider.h"
#include "view_history.h"

// The world position of every vertex of an object's mesh (malloc).
static vec3* oo_world(const Scene* s, int obj, uint32_t* count) {
    const Object* o = &s->objects[obj];
    const Mesh* m = &s->meshes[o->mesh];
    mat4 w = object_matrix(o);
    vec3* out = malloc((m->vert_count + 1) * sizeof *out);
    for (uint32_t v = 0; v < m->vert_count; v++) out[v] = mat4_mul_point(w, m->co[v]);
    *count = m->vert_count;
    return out;
}

static float oo_max_diff(const vec3* a, const vec3* b, uint32_t n) {
    float d = 0.0f;
    for (uint32_t i = 0; i < n; i++) d = fmaxf(d, v3_len(v3_sub(a[i], b[i])));
    return d;
}

static float oo_mat_diff(mat4 a, mat4 b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b.m[i]));
    return d;
}

// The signed volume of a mesh in the world (positive: the faces point out).
static double oo_volume(const Scene* s, int obj) {
    const Object* o = &s->objects[obj];
    const Mesh* m = &s->meshes[o->mesh];
    mat4 w = object_matrix(o);
    double vol = 0.0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t st = m->face_start[f], n = m->face_size[f];
        vec3 a = mat4_mul_point(w, m->co[m->loops[st]]);
        for (uint32_t k = 1; k + 1 < n; k++) {
            vec3 b = mat4_mul_point(w, m->co[m->loops[st + k]]), c = mat4_mul_point(w, m->co[m->loops[st + k + 1]]);
            vol += v3_dot(a, v3_cross(b, c)) / 6.0;
        }
    }
    return vol;
}

static void oo_scene(Scene* s, int* cube, int* child) {
    scene_init_empty(s);
    *cube = scene_add_primitive(s, PRIM_CUBE, v3(1, 2, 3));
    s->objects[*cube].rot = v3(0.3f, 0.5f, -0.7f);
    s->objects[*cube].scale = v3(2.0f, 1.0f, 0.5f);
    *child = scene_add_primitive(s, PRIM_UV_SPHERE, v3(4, 0, 1));
    s->objects[*child].rot = v3(0.2f, 0, 0.4f);
    scene_update_world(s);
    scene_set_parent(s, *child, *cube, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    scene_update_world(s);
    scene_select_only(s, *cube);
}

static void test_object_apply(void) {
    printf("Objeto > Aplicar: a transformação vai para a malha e nada sai do lugar\n");
    static Scene s;
    static const char* const names[8] = { "", "localização", "rotação", "localização e rotação", "escala", "localização e escala",
                                          "rotação e escala", "tudo" };
    for (int parts = 1; parts <= OBJ_APPLY_ALL; parts++) {
        int cube, child;
        oo_scene(&s, &cube, &child);
        uint32_t n, nc;
        vec3* before = oo_world(&s, cube, &n);
        vec3* cbefore = oo_world(&s, child, &nc);
        mat4 child_world = object_matrix(&s.objects[child]);
        Object was = s.objects[cube];
        int skipped = -1, done = object_apply_transform(&s, parts, &skipped);
        vec3* after = oo_world(&s, cube, &n);
        vec3* cafter = oo_world(&s, child, &nc);
        const Object* o = &s.objects[cube];
        bool reset = (parts & OBJ_APPLY_LOC ? v3_len(o->loc) == 0.0f : v3_len(v3_sub(o->loc, was.loc)) == 0.0f) &&
                     (parts & OBJ_APPLY_ROT ? v3_len(o->rot) == 0.0f : v3_len(v3_sub(o->rot, was.rot)) == 0.0f) &&
                     (parts & OBJ_APPLY_SCALE ? v3_len(v3_sub(o->scale, v3(1, 1, 1))) == 0.0f : v3_len(v3_sub(o->scale, was.scale)) == 0.0f);
        CHECK(done == 1 && skipped == 0 && reset, "%s: o que foi aplicado zera no objeto, o resto fica", names[parts]);
        CHECK(oo_max_diff(before, after, n) < 1e-4f, "%s: os vértices não saem do lugar no mundo (%g)", names[parts], oo_max_diff(before, after, n));
        CHECK(oo_max_diff(cbefore, cafter, nc) < 1e-4f && oo_mat_diff(child_world, object_matrix(&s.objects[child])) < 1e-4f,
              "%s: o filho fica onde estava (%g)", names[parts], oo_max_diff(cbefore, cafter, nc));
        free(before), free(after), free(cbefore), free(cafter);
        scene_clear(&s);
    }
    // a mirror (negative scale): the faces turn over, the normals keep pointing out
    int cube, child;
    oo_scene(&s, &cube, &child);
    s.objects[cube].scale = v3(-2.0f, 1.0f, 0.5f);
    scene_update_world(&s);
    uint32_t n;
    vec3* before = oo_world(&s, cube, &n);
    double vol_before = oo_volume(&s, cube); // negative: the object's matrix mirrors the mesh
    object_apply_transform(&s, OBJ_APPLY_ALL, NULL);
    vec3* after = oo_world(&s, cube, &n);
    double vol_after = oo_volume(&s, cube);
    CHECK(vol_before < 0.0 && vol_after > 0.0 && fabs(vol_after + vol_before) < 1e-3 && oo_max_diff(before, after, n) < 1e-4f,
          "escala negativa: as faces viram e o volume fica positivo (%.3f -> %.3f)", vol_before, vol_after);
    free(before), free(after);
    // what is left alone: a mesh with another user, an object that is not a mesh, the unselected
    int light = scene_add_light(&s, v3(0, 0, 5));
    s.objects[light].selected = true;
    s.objects[child].selected = true;
    s.objects[cube].selected = true;
    s.meshes[s.objects[child].mesh].refcount = 2;
    s.objects[cube].loc = v3(7, 0, 0);
    vec3 child_loc = s.objects[child].loc;
    int skipped = 0, done = object_apply_transform(&s, OBJ_APPLY_ALL, &skipped);
    CHECK(done == 1 && skipped == 2 && v3_len(v3_sub(s.objects[child].loc, child_loc)) == 0.0f && v3_len(s.objects[light].loc) > 4.0f,
          "malha com outro usuário e luz ficam como estavam (%d aplicado, %d pulados)", done, skipped);
    s.meshes[s.objects[child].mesh].refcount = 1;
    scene_select_only(&s, light);
    CHECK(object_apply_transform(&s, OBJ_APPLY_ALL, &skipped) == 0 && skipped == 1, "só a luz selecionada: nada aplicado");
    scene_clear(&s);
}

static void test_object_origin(void) {
    printf("Objeto > Definir origem\n");
    static Scene s;
    int cube, child;
    oo_scene(&s, &cube, &child);
    Mesh* m = &s.meshes[s.objects[cube].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v] = v3(m->co[v].x + 5.0f, m->co[v].y * (m->co[v].z > 0 ? 0.5f : 1.0f), m->co[v].z - 1.0f);
    mesh_rebuild(m);
    scene_update_world(&s);
    vec3 med = mesh_center_median(m), bnd = mesh_center_bounds(m), srf = mesh_center_surface(m), vol = mesh_center_volume(m);
    CHECK(fabsf(med.x - 5.0f) < 1e-5f && fabsf(bnd.x - 5.0f) < 1e-5f && fabsf(med.z + 1.0f) < 1e-5f && fabsf(vol.x - 5.0f) < 1e-4f &&
              vol.z < med.z - 0.01f && srf.z < med.z - 0.01f,
          "centros da malha: mediana e caixa em x = 5, z = -1; a massa pende para a base larga (volume z %.3f, superfície z %.3f)", vol.z, srf.z);

    static const int modes[4] = { OBJ_ORIGIN_TO_GEOMETRY, OBJ_ORIGIN_TO_CURSOR, OBJ_ORIGIN_TO_MASS_SURFACE, OBJ_ORIGIN_TO_MASS_VOLUME };
    static const char* const names[4] = { "origem para a geometria", "origem para o cursor", "centro de massa (superfície)", "centro de massa (volume)" };
    for (int k = 0; k < 4; k++) {
        scene_clear(&s);
        oo_scene(&s, &cube, &child);
        m = &s.meshes[s.objects[cube].mesh];
        for (uint32_t v = 0; v < m->vert_count; v++) m->co[v] = v3(m->co[v].x + 5.0f, m->co[v].y * (m->co[v].z > 0 ? 0.5f : 1.0f), m->co[v].z - 1.0f);
        mesh_rebuild(m);
        scene_update_world(&s);
        s.cursor = v3(-3, 4, 2);
        uint32_t n, nc;
        vec3* before = oo_world(&s, cube, &n);
        vec3* cbefore = oo_world(&s, child, &nc);
        vec3 want = k == 1 ? s.cursor
                           : mat4_mul_point(object_matrix(&s.objects[cube]), k == 0 ? mesh_center_median(m) : k == 2 ? mesh_center_surface(m) : mesh_center_volume(m));
        vec3 rot = s.objects[cube].rot, scale = s.objects[cube].scale;
        int skipped = -1, done = object_set_origin(&s, modes[k], OBJ_CENTER_MEDIAN, &skipped);
        vec3* after = oo_world(&s, cube, &n);
        vec3* cafter = oo_world(&s, child, &nc);
        vec3 origin = object_world_pos(&s.objects[cube]);
        CHECK(done == 1 && skipped == 0 && v3_len(v3_sub(origin, want)) < 1e-4f && v3_len(v3_sub(s.objects[cube].rot, rot)) == 0.0f &&
                  v3_len(v3_sub(s.objects[cube].scale, scale)) == 0.0f,
              "%s: a origem vai para o ponto (erro %g), rotação e escala ficam", names[k], v3_len(v3_sub(origin, want)));
        CHECK(oo_max_diff(before, after, n) < 1e-4f && oo_max_diff(cbefore, cafter, nc) < 1e-4f, "%s: a malha e o filho não saem do lugar (%g, %g)",
              names[k], oo_max_diff(before, after, n), oo_max_diff(cbefore, cafter, nc));
        free(before), free(after), free(cbefore), free(cafter);
    }
    // origin to geometry by the bounds; geometry to origin
    scene_clear(&s);
    oo_scene(&s, &cube, &child);
    m = &s.meshes[s.objects[cube].mesh];
    m->co[0] = v3(m->co[0].x + 6.0f, m->co[0].y, m->co[0].z); // one vertex far: the median and the box differ
    mesh_rebuild(m);
    vec3 c_bounds = mat4_mul_point(object_matrix(&s.objects[cube]), mesh_center_bounds(m));
    vec3 c_median = mat4_mul_point(object_matrix(&s.objects[cube]), mesh_center_median(m));
    object_set_origin(&s, OBJ_ORIGIN_TO_GEOMETRY, OBJ_CENTER_BOUNDS, NULL);
    CHECK(v3_len(v3_sub(object_world_pos(&s.objects[cube]), c_bounds)) < 1e-4f && v3_len(v3_sub(c_bounds, c_median)) > 0.5f &&
              v3_len(mesh_center_bounds(m)) < 1e-4f,
          "origem para a geometria pelo centro da caixa (não a mediana)");
    vec3 loc = s.objects[cube].loc;
    uint32_t n;
    vec3* before = oo_world(&s, cube, &n);
    int done = object_set_origin(&s, OBJ_ORIGIN_GEOMETRY_TO_ORIGIN, OBJ_CENTER_MEDIAN, NULL);
    vec3* after = oo_world(&s, cube, &n);
    CHECK(done == 1 && v3_len(v3_sub(s.objects[cube].loc, loc)) == 0.0f && v3_len(mesh_center_median(m)) < 1e-4f && oo_max_diff(before, after, n) > 0.1f,
          "geometria para a origem: o objeto fica, a malha vem para a origem dele");
    free(before), free(after);
    s.meshes[s.objects[cube].mesh].refcount = 2;
    int skipped = 0;
    CHECK(object_set_origin(&s, OBJ_ORIGIN_TO_CURSOR, OBJ_CENTER_MEDIAN, &skipped) == 0 && skipped == 1, "malha com outro usuário: fica como está");
    s.meshes[s.objects[cube].mesh].refcount = 1;
    scene_clear(&s);
}

// The world position of every control point and handle of a curve object (malloc).
static vec3* oo_curve_world(const Scene* s, int obj, int* count) {
    const Object* o = &s->objects[obj];
    const Curve* cu = &s->curves[o->curve];
    mat4 w = object_matrix(o);
    int n = 0;
    for (int i = 0; i < cu->spline_count; i++) n += cu->splines[i].count * 3;
    vec3* out = malloc((size_t)(n + 1) * sizeof *out);
    n = 0;
    for (int i = 0; i < cu->spline_count; i++)
        for (int j = 0; j < cu->splines[i].count; j++) {
            const CurvePoint* pt = &cu->splines[i].pts[j];
            out[n++] = mat4_mul_point(w, pt->co), out[n++] = mat4_mul_point(w, pt->h1), out[n++] = mat4_mul_point(w, pt->h2);
        }
    *count = n;
    return out;
}

// M7a, what was left: Apply and Set Origin on curves, Apply with shape keys.
static void test_object_apply_curves(void) {
    printf("Objeto > Aplicar e Definir origem em curvas; Aplicar com shape keys\n");
    static Scene s;
    scene_init_empty(&s);
    int cv = scene_add_curve(&s, CURVE_PRIM_BEZIER, v3(1, -2, 0.5f));
    Object* o = &s.objects[cv];
    Curve* cu = &s.curves[o->curve];
    o->rot = v3(0.4f, -0.2f, 0.9f);
    o->scale = v3(2, 2, 2);
    cu->bevel_depth = 0.1f;
    cu->extrude = 0.05f;
    int child = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    scene_update_world(&s);
    scene_set_parent(&s, child, cv, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    scene_update_world(&s);
    scene_select_only(&s, cv);
    int n, skipped = -1;
    vec3* before = oo_curve_world(&s, cv, &n);
    mat4 child_world = object_matrix(&s.objects[child]);
    float r0 = cu->splines[0].pts[0].radius;
    uint32_t rev = cu->revision;
    int done = object_apply_transform(&s, OBJ_APPLY_ALL, &skipped);
    o = &s.objects[cv];
    vec3* after = oo_curve_world(&s, cv, &n);
    CHECK(done == 1 && skipped == 0 && v3_len(o->loc) == 0.0f && v3_len(o->rot) == 0.0f && v3_len(v3_sub(o->scale, v3(1, 1, 1))) == 0.0f,
          "curva: Aplicar tudo zera a transformação do objeto");
    CHECK(oo_max_diff(before, after, (uint32_t)n) < 1e-4f, "curva: pontos e alças não saem do lugar no mundo (%g)", oo_max_diff(before, after, (uint32_t)n));
    CHECK(fabsf(cu->splines[0].pts[0].radius - 2.0f * r0) < 1e-5f && fabsf(cu->bevel_depth - 0.2f) < 1e-6f && fabsf(cu->extrude - 0.1f) < 1e-6f,
          "curva: raio, bisel e extrusão seguem a escala (raio %g, bisel %g, extrusão %g)", cu->splines[0].pts[0].radius, cu->bevel_depth, cu->extrude);
    CHECK(cu->revision != rev, "curva: a avaliação é refeita (revisão muda)");
    CHECK(oo_mat_diff(child_world, object_matrix(&s.objects[child])) < 1e-4f, "curva: o filho fica onde estava");
    free(before), free(after);

    // Set Origin: to the geometry (median of the points and handles), to the cursor, geometry to origin
    o->rot = v3(0.1f, 0.2f, 0.3f);
    scene_update_world(&s);
    child_world = object_matrix(&s.objects[child]); // the parent turned: where the child is now
    before = oo_curve_world(&s, cv, &n);
    done = object_set_origin(&s, OBJ_ORIGIN_TO_GEOMETRY, OBJ_CENTER_MEDIAN, &skipped);
    after = oo_curve_world(&s, cv, &n);
    vec3 med = curve_center_median(cu);
    CHECK(done == 1 && skipped == 0 && v3_len(med) < 1e-4f && oo_max_diff(before, after, (uint32_t)n) < 1e-4f,
          "curva: Origem para a geometria põe a mediana na origem sem mover a curva (mediana %g, desvio %g)", v3_len(med),
          oo_max_diff(before, after, (uint32_t)n));
    CHECK(oo_mat_diff(child_world, object_matrix(&s.objects[child])) < 1e-4f, "curva: o filho fica onde estava depois da origem");
    free(before), free(after);
    s.cursor = v3(-1, 4, 0);
    before = oo_curve_world(&s, cv, &n);
    done = object_set_origin(&s, OBJ_ORIGIN_TO_CURSOR, OBJ_CENTER_MEDIAN, NULL);
    after = oo_curve_world(&s, cv, &n);
    mat4 w = object_matrix(&s.objects[cv]);
    vec3 origin = mat4_mul_point(w, v3(0, 0, 0));
    // the Bezier primitive is a 2D-capable curve only when is_3d is off; here it is 3D, so the origin is the cursor
    CHECK(done == 1 && (cu->is_3d ? v3_len(v3_sub(origin, s.cursor)) < 1e-4f : true) && oo_max_diff(before, after, (uint32_t)n) < 1e-4f,
          "curva: Origem para o cursor 3D (a %g do cursor, desvio %g)", v3_len(v3_sub(origin, s.cursor)), oo_max_diff(before, after, (uint32_t)n));
    free(before), free(after);
    vec3 loc = s.objects[cv].loc;
    done = object_set_origin(&s, OBJ_ORIGIN_GEOMETRY_TO_ORIGIN, OBJ_CENTER_BOUNDS, NULL);
    CHECK(done == 1 && v3_len(curve_center_bounds(cu)) < 1e-4f && v3_len(v3_sub(s.objects[cv].loc, loc)) == 0.0f,
          "curva: Geometria para a origem centra a caixa e o objeto não se move");
    // a curve with another user is left alone
    cu->refcount = 2;
    CHECK(object_apply_transform(&s, OBJ_APPLY_ALL, &skipped) == 0 && skipped == 1, "curva com outro usuário: nada aplicado");
    cu->refcount = 1;
    scene_clear(&s);

    // Apply with shape keys: every key's shape stays where it was in the world
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(1, 2, 3));
    s.objects[cube].rot = v3(0.3f, 0.5f, -0.7f);
    s.objects[cube].scale = v3(2.0f, 1.0f, 0.5f);
    scene_update_world(&s);
    scene_select_only(&s, cube);
    Mesh* m = &s.meshes[s.objects[cube].mesh];
    shapekey_add(m, "", false); // Basis
    int k = shapekey_add(m, "Inchar", false);
    vec3* pos = malloc(m->vert_count * sizeof *pos);
    vec3* kb = malloc(m->vert_count * sizeof *kb);
    vec3* ka = malloc(m->vert_count * sizeof *ka);
    for (uint32_t v = 0; v < m->vert_count; v++) pos[v] = v3(m->co[v].x * 1.5f, m->co[v].y + 0.25f, m->co[v].z * (v & 1 ? 2.0f : 1.0f));
    bool set = shapekey_set_positions(m, k, pos);
    shapekey_positions(m, k, pos);
    mat4 wb = object_matrix(&s.objects[cube]);
    for (uint32_t v = 0; v < m->vert_count; v++) kb[v] = mat4_mul_point(wb, pos[v]);
    done = object_apply_transform(&s, OBJ_APPLY_ALL, NULL);
    m = &s.meshes[s.objects[cube].mesh];
    shapekey_positions(m, k, pos);
    mat4 wa = object_matrix(&s.objects[cube]);
    for (uint32_t v = 0; v < m->vert_count; v++) ka[v] = mat4_mul_point(wa, pos[v]);
    CHECK(set && done == 1 && oo_max_diff(kb, ka, m->vert_count) < 1e-4f, "shape key: a forma da chave não sai do lugar no mundo depois de Aplicar (%g)",
          oo_max_diff(kb, ka, m->vert_count));
    free(pos), free(kb), free(ka);
    scene_clear(&s);
}

static void test_object_select(void) {
    printf("Selecionar > aleatório e espelho (objetos)\n");
    static Scene s;
    scene_init_empty(&s);
    for (int i = 0; i < 40; i++) scene_add_empty(&s, v3((float)i, 0, 0));
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = false;
    s.objects[39].visible = false;
    s.active = -1;
    CHECK(object_select_random(&s, 0.0f, 1, true) == 0 && scene_selected_count(&s) == 0, "chance 0: nada");
    int n = object_select_random(&s, 0.5f, 7, true);
    bool first[40];
    for (int i = 0; i < 40; i++) first[i] = s.objects[i].selected;
    CHECK(n >= 8 && n <= 31 && scene_selected_count(&s) == n && !s.objects[39].selected && s.active == -1,
          "chance 0,5: cerca da metade dos 39 visíveis (%d), o oculto fica fora, o ativo não muda", n);
    for (int i = 0; i < 40; i++) s.objects[i].selected = false;
    object_select_random(&s, 0.5f, 7, true);
    bool same = true;
    for (int i = 0; i < 40; i++) same = same && first[i] == s.objects[i].selected;
    for (int i = 0; i < 40; i++) s.objects[i].selected = false;
    object_select_random(&s, 0.5f, 8, true);
    bool other = false;
    for (int i = 0; i < 40; i++) other = other || first[i] != s.objects[i].selected;
    CHECK(same && other, "a mesma semente dá os mesmos objetos; outra semente, outros");
    CHECK(object_select_random(&s, 1.0f, 3, true) + scene_selected_count(&s) >= 39 && scene_selected_count(&s) == 39, "chance 1: todos os visíveis");
    CHECK(object_select_random(&s, 1.0f, 3, false) == 39 && scene_selected_count(&s) == 0, "desmarcar com chance 1: nenhum");
    scene_clear(&s);

    scene_init_empty(&s);
    int l = scene_add_empty(&s, v3(1, 0, 0)), r = scene_add_empty(&s, v3(-1, 0, 0)), mid = scene_add_empty(&s, v3(0, 0, 0));
    int ll = scene_add_empty(&s, v3(2, 0, 0));
    snprintf(s.objects[l].name, sizeof s.objects[l].name, "sword.L");
    snprintf(s.objects[r].name, sizeof s.objects[r].name, "sword.R");
    snprintf(s.objects[mid].name, sizeof s.objects[mid].name, "shield");
    snprintf(s.objects[ll].name, sizeof s.objects[ll].name, "glove.L"); // no glove.R in the scene
    scene_select_only(&s, l);
    CHECK(object_select_mirror(&s, false) == 1 && s.objects[r].selected && !s.objects[l].selected && s.active == r,
          "sword.L -> sword.R: o espelho vira a seleção e o ativo");
    CHECK(object_select_mirror(&s, true) == 1 && s.objects[r].selected && s.objects[l].selected && s.active == l, "estender: os dois lados");
    scene_select_only(&s, mid);
    s.objects[ll].selected = true;
    CHECK(object_select_mirror(&s, false) == 0 && s.objects[mid].selected && s.objects[ll].selected && s.active == mid,
          "sem lado no nome, ou sem o outro lado na cena: a seleção não muda");
    scene_clear(&s);
}

// The lasso: a square of side 2 * r around a screen point.
static void oo_square(float (*pts)[2], float x, float y, float r) {
    pts[0][0] = x - r, pts[0][1] = y - r;
    pts[1][0] = x + r, pts[1][1] = y - r;
    pts[2][0] = x + r, pts[2][1] = y + r;
    pts[3][0] = x - r, pts[3][1] = y + r;
}

static void test_object_lasso(void) {
    printf("Seleção por laço na vista 3D\n");
    // an L: the point in the notch is outside, the ones in the arms inside
    static const float L[6][2] = { { 0, 0 }, { 10, 0 }, { 10, 4 }, { 4, 4 }, { 4, 10 }, { 0, 10 } };
    CHECK(edit_point_in_lasso(L, 6, 2, 8) && edit_point_in_lasso(L, 6, 8, 2) && edit_point_in_lasso(L, 6, 2, 2) &&
              !edit_point_in_lasso(L, 6, 8, 8) && !edit_point_in_lasso(L, 6, -1, 5) && !edit_point_in_lasso(L, 6, 5, 11),
          "ponto dentro de um laço em L (côncavo): os braços sim, o vão não");
    static Scene s;
    scene_init_empty(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(-3, 0, 0)), b = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int c = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    scene_update_world(&s);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 1000, 800, 1, 1);
    view3d_update(&v);
    float ax, ay, bx, by, cx, cy;
    bool seen = view3d_project(&v, object_world_pos(&s.objects[a]), &ax, &ay) && view3d_project(&v, object_world_pos(&s.objects[b]), &bx, &by) &&
                view3d_project(&v, object_world_pos(&s.objects[c]), &cx, &cy);
    CHECK(seen && fabsf(ax - bx) > 30.0f && fabsf(cx - bx) > 30.0f, "os três cubos aparecem separados na vista (%g, %g, %g)", ax, bx, cx);
    float r = fminf(fabsf(ax - bx), fabsf(cx - bx)) * 0.3f, sq[4][2];
    scene_deselect_all(&s);
    oo_square(sq, ax, ay, r);
    object_lasso_select(&v, &s, (const float (*)[2])sq, 4, SELOP_SET);
    CHECK(s.objects[a].selected && !s.objects[b].selected && !s.objects[c].selected && s.active == a, "laço em volta do primeiro: só ele, e vira o ativo");
    oo_square(sq, cx, cy, r);
    object_lasso_select(&v, &s, (const float (*)[2])sq, 4, SELOP_ADD);
    CHECK(s.objects[a].selected && !s.objects[b].selected && s.objects[c].selected, "com Shift: soma o terceiro");
    oo_square(sq, ax, ay, r);
    object_lasso_select(&v, &s, (const float (*)[2])sq, 4, SELOP_SUB);
    CHECK(!s.objects[a].selected && s.objects[c].selected, "com Ctrl: tira o primeiro");
    // Maya's Shift + drag: what is inside changes state
    oo_square(sq, cx, cy, r);
    object_lasso_select(&v, &s, (const float (*)[2])sq, 4, SELOP_TOGGLE);
    bool off = !s.objects[c].selected;
    object_box_select(&v, &s, cx - r, cy - r, cx + r, cy + r, SELOP_TOGGLE);
    CHECK(off && s.objects[c].selected && !s.objects[a].selected, "alternar: o laço desmarca o terceiro, a caixa marca de novo; os de fora não mudam");
    float big[4][2] = { { 0, 0 }, { 1000, 0 }, { 1000, 800 }, { 0, 800 } };
    object_lasso_select(&v, &s, (const float (*)[2])big, 4, SELOP_SET);
    CHECK(s.objects[a].selected && s.objects[b].selected && s.objects[c].selected, "laço na vista inteira: todos");
    object_lasso_select(&v, &s, (const float (*)[2])big, 2, SELOP_SET);
    CHECK(scene_selected_count(&s) == 3, "laço com menos de 3 pontos não muda nada");
    // bug #139: a box over a part of a mesh, without its pivot, takes it (Blender's rule); one hidden behind it does not
    // (in X-ray it does). The box covers a strip right of the middle cube's pivot, inside its front face.
    {
        float half = fabsf(cx - bx) / 6.0f;
        scene_deselect_all(&s);
        object_box_select(&v, &s, bx + half * 0.5f, by - 3.0f, bx + half * 1.5f, by + 3.0f, SELOP_SET);
        CHECK(s.objects[b].selected && !s.objects[a].selected && !s.objects[c].selected && s.active == b,
              "caixa só sobre a borda do cubo, sem o pivô: seleciona (bug #139)");
        vec3 ro, rd; // a cube 6 m further along the eye's ray through the middle one: hidden behind it
        view3d_ray(&v, bx, by, &ro, &rd);
        float tb = v3_dot(v3_sub(object_world_pos(&s.objects[b]), ro), rd);
        int behind = scene_add_primitive(&s, PRIM_CUBE, v3_add(ro, v3_scale(rd, tb + 6.0f)));
        scene_update_world(&s);
        float hx, hy;
        bool hseen = view3d_project(&v, object_world_pos(&s.objects[behind]), &hx, &hy);
        scene_deselect_all(&s);
        object_box_select(&v, &s, hx - 2.0f, hy - 2.0f, hx + 2.0f, hy + 2.0f, SELOP_SET);
        bool solid_ok = hseen && s.objects[b].selected && !s.objects[behind].selected;
        v.xray = true;
        scene_deselect_all(&s);
        object_box_select(&v, &s, hx - 2.0f, hy - 2.0f, hx + 2.0f, hy + 2.0f, SELOP_SET);
        bool xray_ok = s.objects[b].selected && s.objects[behind].selected;
        v.xray = false;
        CHECK(solid_ok && xray_ok, "o cubo escondido atrás: não no sólido, sim no raio X (%d, %d)", solid_ok, xray_ok);
        s.objects[behind].visible = false; // out of the tests below
    }
    // Edit Mode: the vertices inside the lasso, by the box's rules
    Object* o = &s.objects[b];
    Mesh* m = &s.meshes[o->mesh];
    mesh_select_all(m, false);
    float vx, vy;
    view3d_project(&v, mat4_mul_point(object_matrix(o), m->co[0]), &vx, &vy);
    oo_square(sq, vx, vy, 3.0f);
    edit_lasso_select(&v, o, m, SELECT_VERTEX, (const float (*)[2])sq, 4, SELOP_SET);
    uint32_t nsel = 0;
    for (uint32_t i = 0; i < m->vert_count; i++) nsel += m->vsel[i];
    static Mesh* same;
    same = m;
    bool by_box;
    {
        bool* lasso_sel = malloc(m->vert_count);
        memcpy(lasso_sel, m->vsel, m->vert_count);
        edit_box_select(&v, o, m, SELECT_VERTEX, vx - 3.0f, vy - 3.0f, vx + 3.0f, vy + 3.0f, SELOP_SET);
        by_box = memcmp(lasso_sel, same->vsel, m->vert_count) == 0;
        free(lasso_sel);
    }
    CHECK(nsel >= 1 && nsel < m->vert_count && by_box, "Modo Edição: um laço quadrado seleciona os mesmos vértices que a caixa (%u)", nsel);
    // toggle in Edit Mode: twice gives the selection back, in the three select modes
    static const SelectMode modes[3] = { SELECT_VERTEX, SELECT_EDGE, SELECT_FACE };
    bool back = true, changed = true;
    for (int k = 0; k < 3; k++) {
        mesh_select_all(m, false);
        m->vsel[0] = m->vsel[1] = true;
        bool* was = malloc(m->vert_count);
        memcpy(was, m->vsel, m->vert_count);
        edit_box_select(&v, o, m, modes[k], 0, 0, 1000, 800, SELOP_TOGGLE);
        changed = changed && memcmp(was, m->vsel, m->vert_count) != 0;
        edit_box_select(&v, o, m, modes[k], 0, 0, 1000, 800, SELOP_TOGGLE);
        if (k == 0) back = back && memcmp(was, m->vsel, m->vert_count) == 0;
        free(was);
    }
    CHECK(changed && back, "Modo Edição: alternar muda a seleção nos três modos; por vértices, duas vezes volta ao que era");
    scene_clear(&s);
}

// MI22: the Maya transforms over the operators above, and the pivot edited by moving the object.
static void test_object_pivot(void) {
    printf("Afetar só as origens (editar o pivô), Freeze, Center Pivot e Reset\n");
    static Scene s;
    int cube, child;
    oo_scene(&s, &cube, &child);
    Object* o = &s.objects[cube];
    uint32_t n, nc;
    vec3* before = oo_world(&s, cube, &n);
    vec3* cbefore = oo_world(&s, child, &nc);
    mat4 local = mat4_trs(o->loc, o->rot, o->scale);
    // the user drags, turns and scales the object with Affect Only Origins on
    o->loc = v3(-4.0f, 1.5f, 0.25f);
    o->rot = v3(1.1f, -0.2f, 0.6f);
    o->scale = v3(0.5f, 3.0f, 1.25f);
    scene_update_world(&s);
    vec3 want = object_world_pos(o);
    bool ok = object_origin_follow(&s, cube, local);
    vec3* after = oo_world(&s, cube, &n);
    vec3* cafter = oo_world(&s, child, &nc);
    CHECK(ok && oo_max_diff(before, after, n) < 2e-4f && oo_max_diff(cbefore, cafter, nc) < 2e-4f, "a malha e o filho ficam onde estavam (%g, %g)",
          oo_max_diff(before, after, n), oo_max_diff(cbefore, cafter, nc));
    CHECK(v3_len(v3_sub(object_world_pos(o), want)) < 1e-5f && fabsf(o->rot.x - 1.1f) < 1e-6f && fabsf(o->scale.y - 3.0f) < 1e-6f,
          "a origem (e a rotação e a escala do objeto) ficam onde o usuário pôs");
    free(before), free(after), free(cbefore), free(cafter);
    int light = scene_add_light(&s, v3(0, 0, 5));
    CHECK(!object_origin_follow(&s, light, mat4_trs(v3(0, 0, 0), v3(0, 0, 0), v3(1, 1, 1))) && !object_origin_follow(&s, 99, local),
          "o que não é malha (ou não existe) fica como foi movido");

    // Freeze Transformations = Apply all; Center Pivot = origin to the bounds center; Reset = everything cleared
    scene_select_only(&s, cube);
    before = oo_world(&s, cube, &n);
    object_apply_transform(&s, OBJ_APPLY_ALL, NULL);
    after = oo_world(&s, cube, &n);
    CHECK(v3_len(o->loc) == 0.0f && v3_len(o->rot) == 0.0f && v3_len(v3_sub(o->scale, v3(1, 1, 1))) == 0.0f && oo_max_diff(before, after, n) < 2e-4f,
          "Freeze Transformations: translate e rotate em 0, scale em 1, nada sai do lugar");
    free(before), free(after);
    Mesh* m = &s.meshes[o->mesh];
    vec3 bounds = mat4_mul_point(object_matrix(o), mesh_center_bounds(m));
    before = oo_world(&s, cube, &n);
    object_set_origin(&s, OBJ_ORIGIN_TO_GEOMETRY, OBJ_CENTER_BOUNDS, NULL);
    after = oo_world(&s, cube, &n);
    CHECK(v3_len(v3_sub(object_world_pos(o), bounds)) < 1e-4f && oo_max_diff(before, after, n) < 2e-4f,
          "Center Pivot: o pivô vai para o centro da caixa, a malha não sai do lugar");
    free(before), free(after);
    scene_clear(&s);
}

// MI23: Maya's Delete History over the modifier stack.
static int oo_has_mod(const Scene* s, int obj, int type) { return mods_find(s, obj, type) >= 0; }

static void oo_history_scene(Scene* s, int* cube) {
    scene_init_empty(s);
    *cube = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[*cube].mesh];
    shapekey_add(m, "Basis", false);
    int smile = shapekey_add(m, "Sorriso", false);
    vec3 d[8] = { { 0 } };
    d[0] = v3(0, 0, 1.5f); // the key pulls one corner
    shapekey_set_offsets(m, smile, d);
    shapekey_set_value(m, smile, 0.0f);
    mods_add(s, *cube, MOD_BEVEL);
    mods_add(s, *cube, MOD_ARMATURE);
    mods_add(s, *cube, MOD_SUBSURF);
    mods_add(s, *cube, MOD_TRIANGULATE);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static void test_object_history(void) {
    printf("Excluir histórico (Delete History): os modificadores vão para a malha\n");
    static Scene s;
    int cube;
    oo_history_scene(&s, &cube);
    const Mesh* m = &s.meshes[s.objects[cube].mesh];
    uint32_t verts0 = m->vert_count;
    int keys0 = m->sk ? m->sk->count : 0;
    CHECK(mods_count_of(&s, cube) == 4 && verts0 == 8 && keys0 == 2, "malha com 3 modificadores, o Armature e 2 shape keys (%d, %u vértices, %d keys)",
          mods_count_of(&s, cube), verts0, keys0);
    char err[160];
    int gone = mods_delete_history(&s, cube, true, err, sizeof err);
    m = &s.meshes[s.objects[cube].mesh];
    CHECK(gone == 3 && mods_count_of(&s, cube) == 1 && oo_has_mod(&s, cube, MOD_ARMATURE) && !oo_has_mod(&s, cube, MOD_SUBSURF) &&
              !oo_has_mod(&s, cube, MOD_BEVEL) && !oo_has_mod(&s, cube, MOD_TRIANGULATE),
          "manter deformadores: os 3 saem da pilha, o Armature fica (%d saíram, %s)", gone, err);
    bool tris = m->face_count > 0;
    for (uint32_t f = 0; f < m->face_count; f++) tris = tris && m->face_size[f] == 3;
    CHECK(m->vert_count > verts0 && tris, "a malha ficou com o resultado deles: %u vértices, só triângulos", m->vert_count);
    int keys1 = m->sk ? m->sk->count : 0;
    CHECK(keys1 == keys0 && keys1 == 2 && strcmp(m->sk->keys[1].name, "Sorriso") == 0 && m->sk->keys[0].n == 0,
          "as shape keys ficam, com os nomes (%d de %d)", keys1, keys0);
    float far = 0.0f;
    uint32_t moved = keys1 == 2 ? m->sk->keys[1].n : 0;
    for (uint32_t i = 0; i < moved; i++) far = fmaxf(far, v3_len(m->sk->keys[1].d[i]));
    CHECK(moved > 0 && moved < m->vert_count && far > 0.3f && far < 1.6f,
          "a key continua puxando o canto na malha nova (%u vértices movidos de %u, até %.2f)", moved, m->vert_count, far);
    CHECK(mods_delete_history(&s, cube, true, NULL, 0) == 0, "de novo: nada a fazer");
    gone = mods_delete_history(&s, cube, false, err, sizeof err);
    CHECK(gone == 1 && mods_count_of(&s, cube) == 0, "Excluir histórico inteiro: o Armature também sai (%d)", gone);
    scene_clear(&s);
    // the whole history at once, and a disabled modifier is dropped
    oo_history_scene(&s, &cube);
    s.mods.items[mods_find(&s, cube, MOD_SUBSURF)].flags &= ~MODF_VIEWPORT;
    gone = mods_delete_history(&s, cube, false, NULL, 0);
    m = &s.meshes[s.objects[cube].mesh];
    CHECK(gone == 4 && mods_count_of(&s, cube) == 0 && m->vert_count > 8 && m->vert_count < 200,
          "histórico inteiro com o Subdivision desligado: tudo sai, o desligado sem aplicar (%u vértices)", m->vert_count);
    int light = scene_add_light(&s, v3(0, 0, 3));
    CHECK(mods_delete_history(&s, light, false, NULL, 0) == 0 && mods_delete_history(&s, 99, false, NULL, 0) == 0, "objeto sem modificadores ou inexistente: nada");
    scene_clear(&s);
}

// MI24: the names of new objects as in Maya, Group and Ungroup.
static void test_object_group_names(void) {
    printf("Nomes do Maya, Agrupar e Desagrupar\n");
    static Scene s;
    scene_init_empty(&s);
    scene_set_name_style(SCENE_NAMES_BLENDER);
    int b0 = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0)), b1 = scene_add_primitive(&s, PRIM_CUBE, v3(1, 0, 0));
    CHECK(strcmp(s.objects[b0].name, "Cube") == 0 && strcmp(s.objects[b1].name, "Cube.001") == 0 && scene_name_style() == SCENE_NAMES_BLENDER,
          "nomes do Blender (o padrão): Cube, Cube.001");
    scene_clear(&s);
    scene_init_empty(&s);
    scene_set_name_style(SCENE_NAMES_MAYA);
    int c1 = scene_add_primitive(&s, PRIM_CUBE, v3(2, 0, 0)), c2 = scene_add_primitive(&s, PRIM_CUBE, v3(4, 1, 0));
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 3, 0)), cy = scene_add_primitive(&s, PRIM_CYLINDER, v3(0, 0, 2));
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0)), co = scene_add_primitive(&s, PRIM_CONE, v3(0, 0, 0));
    int to = scene_add_primitive(&s, PRIM_TORUS, v3(0, 0, 0)), em = scene_add_empty(&s, v3(0, 0, 0));
    int cam = scene_add_camera(&s, v3(0, -8, 2), v3(1.4f, 0, 0)), li = scene_add_light(&s, v3(0, 0, 4));
    CHECK(strcmp(s.objects[c1].name, "pCube1") == 0 && strcmp(s.objects[c2].name, "pCube2") == 0 && strcmp(s.objects[sp].name, "pSphere1") == 0 &&
              strcmp(s.objects[cy].name, "pCylinder1") == 0 && strcmp(s.objects[pl].name, "pPlane1") == 0 && strcmp(s.objects[co].name, "pCone1") == 0 &&
              strcmp(s.objects[to].name, "pTorus1") == 0,
          "nomes do Maya: pCube1, pCube2, pSphere1, pCylinder1, pPlane1, pCone1, pTorus1 (%s, %s, %s)", s.objects[c1].name, s.objects[c2].name, s.objects[sp].name);
    CHECK(strcmp(s.objects[em].name, "locator1") == 0 && strcmp(s.objects[cam].name, "camera1") == 0 && strcmp(s.objects[li].name, "pointLight1") == 0,
          "locator1, camera1, pointLight1 (%s, %s, %s)", s.objects[em].name, s.objects[cam].name, s.objects[li].name);
    char name[TL_NAME_LEN];
    scene_unique_object_name(&s, "pCube1", name);
    bool copy = strcmp(name, "pCube3") == 0;
    scene_unique_object_name(&s, "Parede", name);
    CHECK(copy && strcmp(name, "Parede1") == 0, "a cópia de pCube1 é pCube3; um nome sem troca ganha o número (%s)", name);
    scene_rename_object(&s, c2, "heroi");
    scene_rename_object(&s, sp, "heroi");
    scene_unique_object_name(&s, "Cube", name);
    CHECK(strcmp(s.objects[c2].name, "heroi") == 0 && strcmp(s.objects[sp].name, "heroi1") == 0 && strcmp(name, "pCube2") == 0,
          "renomear para um nome usado numera; o número que vagou volta a ser usado (%s, %s)", s.objects[sp].name, name);

    // Group: an empty "group1" at the origin, the selection under it, nothing moves
    scene_update_world(&s);
    scene_set_parent(&s, cy, c1, PARENT_OBJECT, NULL, PARENT_SET_OBJECT); // the cylinder is a child of the first cube
    scene_update_world(&s);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = false;
    s.objects[c1].selected = s.objects[c2].selected = s.objects[cy].selected = true;
    mat4 w1 = object_matrix(&s.objects[c1]), w2 = object_matrix(&s.objects[c2]), wc = object_matrix(&s.objects[cy]);
    int count0 = s.object_count, g = object_group(&s);
    CHECK(g >= 0 && s.object_count == count0 + 1 && strcmp(s.objects[g].name, "group1") == 0 && s.objects[g].type == OBJ_EMPTY &&
              v3_len(s.objects[g].loc) == 0.0f && scene_selected_count(&s) == 1 && s.objects[g].selected && s.active == g,
          "Agrupar: o vazio group1 na origem, selecionado (%s)", g >= 0 ? s.objects[g].name : "?");
    CHECK(s.objects[c1].parent == g && s.objects[c2].parent == g && s.objects[cy].parent == c1 && s.objects[sp].parent < 0,
          "os selecionados do topo ficam sob o grupo; o filho de um selecionado vai junto com o pai; os outros ficam fora");
    CHECK(oo_mat_diff(w1, object_matrix(&s.objects[c1])) < 1e-5f && oo_mat_diff(w2, object_matrix(&s.objects[c2])) < 1e-5f &&
              oo_mat_diff(wc, object_matrix(&s.objects[cy])) < 1e-5f,
          "nada sai do lugar ao agrupar");
    // the group moved and turned, then Ungroup: the children stay where the group left them
    s.objects[g].loc = v3(5, -2, 1);
    s.objects[g].rot = v3(0, 0, 0.7f);
    scene_update_world(&s);
    w1 = object_matrix(&s.objects[c1]), w2 = object_matrix(&s.objects[c2]), wc = object_matrix(&s.objects[cy]);
    char n1[TL_NAME_LEN], n2[TL_NAME_LEN], nc[TL_NAME_LEN];
    snprintf(n1, sizeof n1, "%s", s.objects[c1].name);
    snprintf(n2, sizeof n2, "%s", s.objects[c2].name);
    snprintf(nc, sizeof nc, "%s", s.objects[cy].name);
    int removed = object_ungroup(&s);
    int i1 = -1, i2 = -1, ic = -1, ig = -1;
    for (int i = 0; i < s.object_count; i++) {
        if (strcmp(s.objects[i].name, n1) == 0) i1 = i;
        if (strcmp(s.objects[i].name, n2) == 0) i2 = i;
        if (strcmp(s.objects[i].name, nc) == 0) ic = i;
        if (strcmp(s.objects[i].name, "group1") == 0) ig = i;
    }
    CHECK(removed == 1 && s.object_count == count0 && ig < 0 && i1 >= 0 && i2 >= 0 && ic >= 0 && s.objects[i1].parent < 0 && s.objects[i2].parent < 0 &&
              s.objects[ic].parent == i1,
          "Desagrupar: o grupo some, os dois cubos ficam sem pai, o cilindro continua filho do cubo");
    CHECK(i1 >= 0 && i2 >= 0 && ic >= 0 && oo_mat_diff(w1, object_matrix(&s.objects[i1])) < 1e-4f && oo_mat_diff(w2, object_matrix(&s.objects[i2])) < 1e-4f &&
              oo_mat_diff(wc, object_matrix(&s.objects[ic])) < 1e-4f && s.objects[i1].selected && s.objects[i2].selected && scene_selected_count(&s) == 2,
          "os filhos ficam onde o grupo os deixou e viram a seleção");
    CHECK(object_ungroup(&s) == 0 && s.object_count == count0, "sem grupo selecionado: nada");
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = false;
    CHECK(object_group(&s) == -1 && s.object_count == count0, "Agrupar sem seleção: nada");
    scene_set_name_style(SCENE_NAMES_BLENDER);
    scene_select_only(&s, i1);
    g = object_group(&s);
    CHECK(g >= 0 && strcmp(s.objects[g].name, "Group") == 0, "no estilo do Blender o grupo se chama Group (%s)", g >= 0 ? s.objects[g].name : "?");
    scene_clear(&s);
}

// MI27: the view's own undo and the next name of a file.
static void test_view_history(void) {
    printf("Desfazer de vista e Salvar incremental\n");
    static ViewHistory h;
    view_history_clear(&h);
    ViewState a = { { 0, 0, 0 }, 10.0f, 0.5f, 0.3f, false }, b = a, c = a, out;
    b.yaw = 1.5f;
    c.dist = 4.0f;
    c.ortho = true;
    CHECK(!view_history_undo(&h, &out) && !view_history_redo(&h, &out), "lista vazia: nada a voltar nem a avançar");
    CHECK(view_history_push(&h, &a) && !view_history_push(&h, &a) && view_history_push(&h, &b) && view_history_push(&h, &c) && h.count == 3 && h.at == 2,
          "três vistas guardadas; a mesma vista não entra duas vezes");
    bool u1 = view_history_undo(&h, &out) && view_state_same(&out, &b);
    bool u2 = view_history_undo(&h, &out) && view_state_same(&out, &a);
    bool u3 = !view_history_undo(&h, &out);
    CHECK(u1 && u2 && u3, "voltar: a segunda, a primeira, e para no começo");
    bool r1 = view_history_redo(&h, &out) && view_state_same(&out, &b);
    CHECK(r1 && h.at == 1, "avançar: a segunda de novo");
    ViewState d = a;
    d.pitch = -0.9f;
    bool pushed = view_history_push(&h, &d);
    CHECK(pushed && h.count == 3 && !view_history_redo(&h, &out) && view_history_undo(&h, &out) && view_state_same(&out, &b),
          "uma vista nova depois de voltar descarta o que estava à frente");
    view_history_clear(&h);
    for (int i = 0; i < VIEW_HISTORY_MAX + 10; i++) {
        ViewState s = a;
        s.yaw = (float)i;
        view_history_push(&h, &s);
    }
    CHECK(h.count == VIEW_HISTORY_MAX && h.items[0].yaw == 10.0f && h.items[h.at].yaw == (float)(VIEW_HISTORY_MAX + 9),
          "a lista guarda as %d últimas vistas", VIEW_HISTORY_MAX);

    static const char* const cases[][2] = {
        { "cena.tlend", "cena_001.tlend" },           { "cena_001.tlend", "cena_002.tlend" },   { "cena_099.tlend", "cena_100.tlend" },
        { "v9.tlend", "v10.tlend" },                  { "C:\\filme 2\\tomada.tlend", "C:\\filme 2\\tomada_001.tlend" },
        { "/home/a.b/shot12.tlend", "/home/a.b/shot13.tlend" }, { "semext", "semext_001" },     { "pasta.v2/cena", "pasta.v2/cena_001" },
        { "cena_999.tlend", "cena_1000.tlend" },      { "take007", "take008" },
    };
    int wrong = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char next[256];
        path_increment(cases[i][0], next, sizeof next);
        if (strcmp(next, cases[i][1]) != 0) {
            wrong++;
            printf("    %s -> %s (esperado %s)\n", cases[i][0], next, cases[i][1]);
        }
    }
    CHECK(wrong == 0, "o próximo nome do arquivo em %d casos (número no fim cresce com os mesmos dígitos; sem número ganha _001)",
          (int)(sizeof cases / sizeof cases[0]));
}

// MI14: the Outliner without collections and the drag that reparents.
static void test_outliner_flat(void) {
    printf("Outliner estilo Maya: sem coleções, câmeras no topo, arrastar reparenta\n");
    static Scene s;
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0)), light = scene_add_light(&s, v3(0, 0, 4));
    int cam1 = scene_add_camera(&s, v3(0, -8, 2), v3(1.4f, 0, 0)), ball = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(3, 0, 0));
    int cam2 = scene_add_camera(&s, v3(5, -8, 2), v3(1.4f, 0, 0)), empty = scene_add_empty(&s, v3(1, 1, 1));
    int list[16];
    int n = object_outliner_flat(&s, true, list, 16);
    CHECK(n == 6 && list[0] == cam1 && list[1] == cam2 && list[2] == cube && list[3] == light && list[4] == ball && list[5] == empty,
          "todos os objetos numa lista só: as câmeras no topo, o resto na ordem da cena");
    CHECK(object_outliner_flat(&s, true, NULL, 0) == 6 && object_outliner_flat(&s, true, list, 2) == 6 && list[1] == cam2,
          "contar sem lista, e uma lista curta não estoura");
    // dragging the ball onto the cube: it goes under it and stays where it was in the world
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = false;
    bool cycle = true;
    s.objects[cube].loc = v3(-2, 1, 0.5f); // the parent is somewhere else: the child must not jump there
    scene_evaluate(&s, 1);
    vec3 before = object_world_pos(&s.objects[ball]);
    int changed = object_reparent_drag(&s, ball, cube, &cycle);
    scene_evaluate(&s, 1);
    float moved = v3_len(v3_sub(object_world_pos(&s.objects[ball]), before));
    CHECK(changed == 1 && !cycle && s.objects[ball].parent == cube && moved < 1e-4f, "arrastar a esfera para o cubo: filha dele, no mesmo lugar (%g)", moved);
    n = object_outliner_flat(&s, true, list, 16);
    CHECK(n == 5 && list[2] == cube && list[3] == light && list[4] == empty && object_outliner_flat(&s, false, list, 16) == 6,
          "a filha sai da lista das raízes (fica sob o pai); sem a hierarquia, os seis");
    // the selection goes along; the camera can be a child too
    s.objects[light].selected = s.objects[empty].selected = true;
    changed = object_reparent_drag(&s, light, cam1, &cycle);
    CHECK(changed == 2 && s.objects[light].parent == cam1 && s.objects[empty].parent == cam1, "arrastar um selecionado leva os outros selecionados");
    // a loop is refused: the cube under its own child
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = false;
    changed = object_reparent_drag(&s, cube, ball, &cycle);
    CHECK(changed == 0 && cycle && s.objects[cube].parent < 0, "o pai embaixo da própria filha é recusado (ciclo)");
    // the empty space clears the parent
    changed = object_reparent_drag(&s, ball, -1, &cycle);
    CHECK(changed == 1 && !cycle && s.objects[ball].parent < 0 && object_reparent_drag(&s, ball, -1, NULL) == 0 &&
              object_reparent_drag(&s, 99, cube, NULL) == 0 && object_reparent_drag(&s, cube, cube, NULL) == 0,
          "soltar no vazio limpa o pai; índices errados e o próprio objeto não fazem nada");
    scene_clear(&s);
}

// MI15: the Time Slider's geometry and the keys of an interval, moved and scaled.
static int ts_frames(Scene* s, const AnimFilter* f, int start, int end, int* out, int cap) {
    static uint8_t marks[512];
    int n = 0;
    if (end - start + 1 > (int)sizeof marks) return 0;
    ts_key_marks(s, f, start, end, marks);
    for (int i = 0; i <= end - start; i++)
        if (marks[i] && n < cap) out[n++] = start + i;
    return n;
}

static void test_time_slider(void) {
    printf("Time Slider e Range Slider: intervalo, mover e escalar keys\n");
    CHECK(ts_frame_x(0, 100, 1, 10, 1) == 5.0f && ts_frame_x(0, 100, 1, 10, 10) == 95.0f && fabsf(ts_x_frame(0, 100, 1, 10, 5) - 1.0f) < 1e-5f &&
              fabsf(ts_x_frame(0, 100, 1, 10, 95) - 10.0f) < 1e-5f && ts_x_frame(0, 0, 1, 10, 50) == 1.0f,
          "cada quadro é uma célula: do quadro ao x do meio dela e de volta");
    CHECK(ts_tick_step(1000, 1, 10, 44) == 1 && ts_tick_step(1000, 1, 250, 44) == 20 && ts_tick_step(100, 1, 250, 46) == 200 &&
              ts_tick_step(1000, 1, 100000, 44) == 5000,
          "o passo dos números da régua: 1, 2, 5, 10, 20, 50... conforme o espaço");
    TimeRange r = { 0 };
    CHECK(ts_range_hit(&r, 0, 100, 1, 10, 30, 4) == TS_HIT_NONE, "sem intervalo nada é pego");
    ts_range_set(&r, 5.2f, 2.8f);
    CHECK(r.on && r.f0 == 3.0f && r.f1 == 5.0f, "o intervalo fica em ordem e em quadros inteiros (%g a %g)", r.f0, r.f1);
    CHECK(ts_range_hit(&r, 0, 100, 1, 10, 21, 4) == TS_HIT_LEFT && ts_range_hit(&r, 0, 100, 1, 10, 49, 4) == TS_HIT_RIGHT &&
              ts_range_hit(&r, 0, 100, 1, 10, 35, 4) == TS_HIT_MIDDLE && ts_range_hit(&r, 0, 100, 1, 10, 19, 4) == TS_HIT_NONE &&
              ts_range_hit(&r, 0, 100, 1, 10, 60, 4) == TS_HIT_NONE,
          "as pontas do intervalo escalam, o meio move, fora dele nada");
    ts_range_set(&r, 4, 4);
    CHECK(ts_range_hit(&r, 0, 100, 1, 10, 35, 8) == TS_HIT_MIDDLE, "um intervalo estreito ainda tem meio");

    static Scene s;
    scene_init_default(&s);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == 0;
    s.active = 0;
    Object* o = &s.objects[0];
    static const int key_frames[3] = { 1, 10, 20 };
    for (int k = 0; k < 3; k++) {
        o->loc.x = (float)k * 5.0f;
        anim_key_object(&s, 0, (float)key_frames[k], KEY_LOC, 0, 0);
    }
    AnimFilter f = anim_filter_timeline(&s);
    int fr[16];
    int n = ts_frames(&s, &f, 1, 60, fr, 16);
    CHECK(n == 3 && fr[0] == 1 && fr[1] == 10 && fr[2] == 20, "as keys do objeto selecionado marcadas: 1, 10 e 20");
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = false;
    AnimFilter none = anim_filter_timeline(&s);
    int n_none = ts_frames(&s, &none, 1, 60, fr, 16);
    s.objects[0].selected = true;
    CHECK(n_none == 0, "sem seleção não há marcas");

    // the interval 5..25: its keys (10 and 20) move 3 frames; the key at 1 stays
    ts_range_set(&r, 5, 25);
    int picked = ts_range_select(&s, &f, &r);
    bool moved = ts_range_move(&s, &f, &r, 3.0f);
    n = ts_frames(&s, &f, 1, 60, fr, 16);
    CHECK(picked > 0 && moved && n == 3 && fr[0] == 1 && fr[1] == 13 && fr[2] == 23 && r.f0 == 8.0f && r.f1 == 28.0f && !ts_range_move(&s, &f, &r, 0.0f),
          "mover o intervalo 3 quadros: keys em 1, 13 e 23, intervalo 8 a 28 (%d keys pegas)", picked);
    // the right end from 28 to 48: twice as long about frame 8
    bool scaled = ts_range_scale(&s, &f, &r, false, 48.0f);
    ts_range_finish(&s, &f, &r);
    n = ts_frames(&s, &f, 1, 60, fr, 16);
    CHECK(scaled && n == 3 && fr[0] == 1 && fr[1] == 18 && fr[2] == 38 && r.f0 == 8.0f && r.f1 == 48.0f,
          "escalar pela ponta direita (28 -> 48): keys em 1, 18 e 38");
    // the left end from 8 to 28: half as long about frame 48
    scaled = ts_range_scale(&s, &f, &r, true, 28.0f);
    ts_range_finish(&s, &f, &r);
    n = ts_frames(&s, &f, 1, 60, fr, 16);
    CHECK(scaled && n == 3 && fr[0] == 1 && fr[1] == 33 && fr[2] == 43 && r.f0 == 28.0f && r.f1 == 48.0f,
          "escalar pela ponta esquerda (8 -> 28): keys em 1, 33 e 43");
    // an end never crosses the other; an interval of one frame has nothing to scale
    scaled = ts_range_scale(&s, &f, &r, true, 90.0f);
    CHECK(scaled && r.f0 == 47.0f && r.f1 == 48.0f, "a ponta para a um quadro da outra (%g a %g)", r.f0, r.f1);
    ts_range_set(&r, 30, 30);
    CHECK(!ts_range_scale(&s, &f, &r, false, 40.0f), "intervalo de um quadro não escala");
    // moving onto another key: the moved one stays, one key on the frame
    ts_range_set(&r, 40, 60);
    ts_range_select(&s, &f, &r);
    int before = anim_keys_selected_count(&s, &f);
    ts_range_finish(&s, &f, &r);
    CHECK(before > 0, "as keys que a escala juntou ficam selecionadas no intervalo");

    // the Range Slider: the playback range inside the animation
    s.frame_start = 1, s.frame_end = 250, s.use_preview = false;
    int a = 0, b = 0;
    ts_play_range(&s, &a, &b);
    bool whole = a == 1 && b == 250;
    ts_set_play_range(&s, 50, 10);
    ts_play_range(&s, &a, &b);
    bool part = s.use_preview && a == 10 && b == 50;
    ts_set_play_range(&s, -5, 999);
    ts_play_range(&s, &a, &b);
    CHECK(whole && part && !s.use_preview && a == 1 && b == 250, "intervalo de reprodução: a animação inteira desliga a prévia; fora dos limites é cortado");
    ts_set_play_range(&s, 300, 400);
    ts_play_range(&s, &a, &b);
    CHECK(a == 250 && b == 250 && s.use_preview, "um intervalo além do fim fica no último quadro");
    scene_clear(&s);
}

// MI12: the Channel Box: the channels of the selected objects, the batch edits, the states, the key on a channel.
static void test_channel_box(void) {
    printf("Channel Box: canais dos selecionados, edição em lote, estados e key por canal\n");
    static Scene s;
    scene_init_default(&s);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = false;
    int c0 = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0)), c1 = scene_add_primitive(&s, PRIM_CUBE, v3(1, 0, 0));
    int c2 = scene_add_primitive(&s, PRIM_CUBE, v3(2, 0, 0));
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == c0 || i == c1 || i == c2;
    s.active = c1;
    int list[8];
    CHECK(cb_objects(&s, list, 8) == 3 && list[0] == c1 && list[1] == c0 && list[2] == c2 && cb_objects(&s, NULL, 0) == 3,
          "os três selecionados, o ativo primeiro");
    CHECK(strcmp(cb_label(CB_TX), "Localização X") == 0 && strcmp(cb_label(CB_VIS), "Visibilidade") == 0 && cb_label(99)[0] == '\0' &&
              cb_anim_channel(CB_TX) == CH_LOC_X && cb_anim_channel(CB_RZ) == CH_ROT_Z && cb_anim_channel(CB_SY) == CH_SCALE_Y &&
              cb_anim_channel(CB_VIS) == -1 && cb_is_angle(CB_RY) && !cb_is_angle(CB_SX),
          "dez canais: localização, rotação (em graus), escala e visibilidade");
    CHECK(cb_get(&s, c1, CB_TX) == 1.0f && cb_get(&s, c2, CB_SX) == 1.0f && cb_mixed(&s, CB_TX) && !cb_mixed(&s, CB_SY) && cb_get(&s, 999, CB_TX) == 0.0f,
          "o valor de cada um; a localização X difere entre eles, a escala não");
    // editing Translate of the three objects at once
    int changed = cb_set_selected(&s, CB_TX, 5.0f);
    CHECK(changed == 3 && s.objects[c0].loc.x == 5.0f && s.objects[c1].loc.x == 5.0f && s.objects[c2].loc.x == 5.0f && !cb_mixed(&s, CB_TX) &&
              cb_set_selected(&s, CB_TX, 5.0f) == 0,
          "um valor digitado vale para os três de uma vez (e de novo o mesmo valor não muda nada)");
    cb_set(&s, c0, CB_RZ, 90.0f);
    CHECK(fabsf(s.objects[c0].rot.z - TL_PI * 0.5f) < 1e-5f && fabsf(cb_get(&s, c0, CB_RZ) - 90.0f) < 1e-3f, "a rotação entra e sai em graus");
    changed = cb_add_selected(&s, (1u << CB_TX) | (1u << CB_TY) | (1u << CB_VIS), 0.5f);
    CHECK(changed == 6 && s.objects[c0].loc.x == 5.5f && s.objects[c2].loc.y == 0.5f && cb_get(&s, c1, CB_VIS) == 1.0f && cb_add_selected(&s, CB_ALL, 0.0f) == 0,
          "o slider virtual soma o mesmo tanto nos canais escolhidos de cada objeto (a visibilidade não entra)");
    // hiding takes the object out of the selection (Tlender's rule for a hidden object): the box is left without them
    changed = cb_set_selected(&s, CB_VIS, 0.0f);
    bool hidden = s.objects[c0].hide && s.objects[c1].hide && s.objects[c2].hide && cb_get(&s, c1, CB_VIS) == 0.0f;
    bool emptied = cb_objects(&s, NULL, 0) == 0 && cb_set_selected(&s, CB_VIS, 1.0f) == 0;
    cb_set(&s, c0, CB_VIS, 1.0f);
    cb_set(&s, c1, CB_VIS, 1.0f);
    cb_set(&s, c2, CB_VIS, 1.0f);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == c0 || i == c1 || i == c2;
    CHECK(changed == 3 && hidden && emptied && !s.objects[c0].hide && cb_get(&s, c2, CB_VIS) == 1.0f,
          "a visibilidade esconde os três de uma vez (escondidos saem da seleção) e mostra cada um");

    // the states: a key on one channel only
    s.frame_current = 10;
    CHECK(cb_state(&s, c0, CB_TX, 10) == CB_STATE_STATIC && cb_state_selected(&s, CB_TX, 10) == CB_STATE_STATIC, "sem animação o canal é estático");
    int keyed = cb_key_selected(&s, 1u << CB_TX, 10.0f);
    CHECK(keyed == 3 && cb_state(&s, c0, CB_TX, 10) == CB_STATE_KEYED && cb_state(&s, c0, CB_TY, 10) == CB_STATE_STATIC &&
              cb_state(&s, c2, CB_TX, 11) == CB_STATE_ANIMATED && cb_state(&s, c0, CB_VIS, 10) == CB_STATE_STATIC,
          "key só na Localização X dos três: com key neste quadro, animado nos outros quadros, os outros canais estáticos");
    s.objects[c2].selected = false;
    int removed = cb_unkey_selected(&s, 1u << CB_TX, 10.0f);
    CHECK(removed == 2 && cb_state_selected(&s, CB_TX, 10) == CB_STATE_STATIC && cb_state(&s, c2, CB_TX, 10) == CB_STATE_KEYED,
          "tirar a key vale para os selecionados (o que saiu da seleção fica com a dele)");
    // every channel at once (what the Insert Keyframe key does over the box with nothing selected in it)
    keyed = cb_key_selected(&s, CB_ALL, 12.0f);
    int all_keyed = 0;
    for (int ch = 0; ch < CB_VIS; ch++) all_keyed += cb_state_selected(&s, ch, 12) == CB_STATE_KEYED ? 1 : 0;
    CHECK(keyed == 18 && all_keyed == 9 && cb_state_selected(&s, CB_VIS, 12) == CB_STATE_STATIC && cb_key_selected(&s, 1u << CB_VIS, 12.0f) == 0,
          "key em todos os canais: 9 curvas em cada um dos dois selecionados (%d); a visibilidade não tem curva", keyed);
    // the keyed value is the value shown: moving to another frame and back gives it again
    s.objects[c0].loc.y = 7.0f;
    cb_key_selected(&s, 1u << CB_TY, 20.0f);
    const Action* act = anim_object_action(&s, c0, s.layer_active, false);
    const FCurve* cy = act ? action_find_curve_c(act, "", CH_LOC_Y, NULL) : NULL;
    CHECK(cy && cy->count == 2 && fabsf(fcurve_eval(cy, 20.0f) - 7.0f) < 1e-4f && fabsf(fcurve_eval(cy, 12.0f) - 0.5f) < 1e-4f,
          "a key guarda o valor do canal no quadro (0,5 no 12, 7 no 20)");
    scene_clear(&s);
}

// MI26: the keys of Maya's keying commands, by what its manual says each one keys.
static int curves_of(Scene* s, int object) {
    const Action* act = anim_object_action(s, object, s->layer_active, false);
    return act ? act->curve_count : 0;
}

static void select_only(Scene* s, int object) {
    for (int i = 0; i < s->object_count; i++) s->objects[i].selected = i == object;
    s->active = object;
}

static void test_maya_keying(void) {
    printf("Keyframe do Maya: S, Shift+W / E / R, Key Selected, Auto Key só nos canais animados\n");
    static Scene s;
    scene_init_default(&s);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = false;
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0)), b = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    int c = scene_add_primitive(&s, PRIM_CUBE, v3(6, 0, 0)), d = scene_add_primitive(&s, PRIM_CUBE, v3(9, 0, 0));
    // S (Set Key): every keyable transform channel
    select_only(&s, a);
    int keyed = cb_key_selected(&s, CB_ALL, 1.0f);
    CHECK(keyed == 9 && curves_of(&s, a) == 9, "S: key nos nove canais de transformação (%d curvas)", curves_of(&s, a));
    // Shift+W / E / R: only translate, only rotate, only scale
    select_only(&s, b);
    int w = anim_key_object(&s, b, 1.0f, KEY_LOC, s.layer_active, 0);
    bool only_loc = cb_state(&s, b, CB_TX, 1) == CB_STATE_KEYED && cb_state(&s, b, CB_TZ, 1) == CB_STATE_KEYED && cb_state(&s, b, CB_RX, 1) == CB_STATE_STATIC &&
                    cb_state(&s, b, CB_SX, 1) == CB_STATE_STATIC;
    int e = anim_key_object(&s, b, 1.0f, KEY_ROT, s.layer_active, 0);
    int r = anim_key_object(&s, b, 1.0f, KEY_SCALE, s.layer_active, 0);
    CHECK(w == 3 && only_loc && e == 3 && r == 3 && curves_of(&s, b) == 9, "Shift+W: só a translação (3 curvas); Shift+E e Shift+R: rotação e escala");
    // Key Selected: only the channels picked in the Channel Box
    select_only(&s, c);
    keyed = cb_key_selected(&s, (1u << CB_TX) | (1u << CB_RZ), 1.0f);
    CHECK(keyed == 2 && curves_of(&s, c) == 2 && cb_state(&s, c, CB_TX, 1) == CB_STATE_KEYED && cb_state(&s, c, CB_RZ, 1) == CB_STATE_KEYED &&
              cb_state(&s, c, CB_TY, 1) == CB_STATE_STATIC,
          "Key Selected: só a Localização X e a Rotação Z");
    // Auto Key: moving the object on another frame keys only what is already animated
    s.objects[c].loc = v3(8, 2, 1);
    s.objects[c].scale = v3(2, 2, 2);
    int auto_keys = anim_key_object(&s, c, 10.0f, KEY_ALL, s.layer_active, KEYF_AVAILABLE);
    CHECK(auto_keys == 2 && curves_of(&s, c) == 2 && cb_state(&s, c, CB_TX, 10) == CB_STATE_KEYED && cb_state(&s, c, CB_TY, 10) == CB_STATE_STATIC &&
              cb_state(&s, c, CB_SX, 10) == CB_STATE_STATIC,
          "Auto Key: key só nos dois canais que já tinham animação; os outros não ganham curva");
    // and an object without animation gets none
    s.objects[d].loc.x = 12.0f;
    CHECK(anim_key_object(&s, d, 10.0f, KEY_ALL, s.layer_active, KEYF_AVAILABLE) == 0 && curves_of(&s, d) == 0, "Auto Key num objeto sem animação não cria keys");
    // the keyed values are the channels' values on those frames
    const Action* act = anim_object_action(&s, c, s.layer_active, false);
    const FCurve* cx = act ? action_find_curve_c(act, "", CH_LOC_X, NULL) : NULL;
    CHECK(cx && cx->count == 2 && fabsf(fcurve_eval(cx, 1.0f) - 6.0f) < 1e-4f && fabsf(fcurve_eval(cx, 10.0f) - 8.0f) < 1e-4f, "a curva de X vai de 6 (quadro 1) a 8 (quadro 10)");
    // Delete Selected of the Channel Box: the animation of the picked channels goes, the value stays
    int removed = cb_delete_anim_selected(&s, 1u << CB_TX);
    CHECK(removed == 1 && curves_of(&s, c) == 1 && cb_state(&s, c, CB_TX, 10) == CB_STATE_STATIC && cb_state(&s, c, CB_RZ, 1) == CB_STATE_KEYED &&
              s.objects[c].loc.x == 8.0f && cb_delete_anim_selected(&s, 1u << CB_VIS) == 0,
          "excluir a animação de um canal tira a curva dele e deixa o valor");
    scene_clear(&s);
}

// MI9: the selection masks of the Status Line: a kind of object a click or a box doesn't select.
static void test_select_mask(void) {
    printf("Máscaras de seleção: o clique e a caixa deixam de fora os tipos desligados\n");
    static Scene s;
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0)), empty = scene_add_empty(&s, v3(3, 0, 0));
    scene_update_world(&s);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 1000, 800, 1, 1);
    view3d_update(&v);
    float cx, cy;
    bool seen = view3d_project(&v, object_world_pos(&s.objects[cube]), &cx, &cy);
    view3d_set_select_mask(0);
    CHECK(seen && view3d_select_mask() == 0 && view3d_type_selectable(OBJ_MESH) && view3d_type_selectable(OBJ_EMPTY) && view3d_pick(&v, &s, cx, cy) == cube,
          "sem máscara tudo é selecionável: o clique no cubo pega o cubo");
    object_box_select(&v, &s, 0, 0, 1000, 800, SELOP_SET);
    bool all = s.objects[cube].selected && s.objects[empty].selected;
    view3d_set_select_mask(1u << OBJ_MESH);
    int hit = view3d_pick(&v, &s, cx, cy);
    object_box_select(&v, &s, 0, 0, 1000, 800, SELOP_SET);
    CHECK(all && !view3d_type_selectable(OBJ_MESH) && view3d_type_selectable(OBJ_EMPTY) && hit != cube && !s.objects[cube].selected &&
              s.objects[empty].selected,
          "com as malhas desligadas: o clique não pega o cubo e a caixa seleciona só o empty");
    view3d_set_select_mask((1u << OBJ_MESH) | (1u << OBJ_EMPTY));
    object_box_select(&v, &s, 0, 0, 1000, 800, SELOP_SET);
    CHECK(!s.objects[cube].selected && !s.objects[empty].selected && view3d_type_selectable(-1) && view3d_type_selectable(99),
          "malhas e empties desligados: a caixa não seleciona nada");
    view3d_set_select_mask(0);
    scene_clear(&s);
}

// M1a: the operator registry (every command callable by name, with arguments and an undo step) and the Data API.
static int s_op_actions[4], s_op_action_n, s_op_undo;
static char s_op_undo_label[64];
static bool op_test_run_action(void* app, int action) {
    (void)app;
    if (s_op_action_n < 4) s_op_actions[s_op_action_n] = action;
    s_op_action_n++;
    return true;
}
static void op_test_undo(void* app, const char* label) {
    (void)app;
    s_op_undo++;
    snprintf(s_op_undo_label, sizeof s_op_undo_label, "%s", label ? label : "");
}

static void test_operators(void) {
    printf("registro de operadores: todo comando chamável pelo nome, com argumentos e desfazer\n");
    i18n_set_language(LANG_PT_BR);
    static Scene s;
    scene_init_empty(&s);
    OpContext c = { &s, NULL, op_test_run_action, NULL, op_test_undo, "" };
    char err[240];
    // every keymap action is an operator under its id, and a call by name reaches the action
    int listed = 0, reached = 0;
    for (int a = 0; a < KM_ACTION_COUNT; a++) {
        const OpDef* d = op_find(keymap_action_id((KmAction)a));
        if (d && d->action == a && op_at(a) == d && op_label(d)[0]) listed++;
        s_op_action_n = 0;
        int r = op_call(&c, keymap_action_id((KmAction)a), "", err, sizeof err);
        if (r == OP_NOTHING && s_op_action_n == 1 && s_op_actions[0] == a) reached++;
    }
    CHECK(listed == KM_ACTION_COUNT && reached == KM_ACTION_COUNT && op_count() > KM_ACTION_COUNT + 15,
          "os %d comandos do keymap estão no registro e cada um é chamado pelo nome (%d operadores ao todo)", KM_ACTION_COUNT, op_count());
    OpContext headless = { &s, NULL, NULL, NULL, NULL, "" };
    CHECK(op_call(&headless, "GROUP", "", err, sizeof err) == OP_REFUSED && err[0] && !op_can_run(&headless, "GROUP") && op_can_run(&c, "group") &&
              op_call(&c, "NAO_EXISTE", "", err, sizeof err) == OP_UNKNOWN && strstr(err, "NAO_EXISTE"),
          "sem a janela um comando de tecla é recusado com o motivo; id desconhecido diz qual (%s)", err);
    // the operators on the data: arguments, defaults, an undo step each
    s_op_undo = 0;
    int r = op_call(&c, "object.add", "type=cube x=1 z=2", err, sizeof err);
    int cube = s.active;
    CHECK(r == OP_DONE && s.object_count == 1 && s.objects[cube].loc.x == 1.0f && s.objects[cube].loc.y == 0.0f && s.objects[cube].loc.z == 2.0f &&
              s.objects[cube].selected && s_op_undo == 1 && strcmp(c.message, s.objects[cube].name) == 0,
          "object.add type=cube x=1 z=2: um cubo em (1, 0, 2), selecionado, um passo de desfazer (%s)", c.message);
    r = op_call_line(&c, "object.translate x=2 y=-1", err, sizeof err);
    int r2 = op_call(&c, "object.rotate", "z=90", err, sizeof err);
    int r3 = op_call(&c, "object.scale", "x=2", err, sizeof err);
    CHECK(r == OP_DONE && r2 == OP_DONE && r3 == OP_DONE && s.objects[cube].loc.x == 3.0f && s.objects[cube].loc.y == -1.0f &&
              fabsf(s.objects[cube].rot.z - TL_PI * 0.5f) < 1e-5f && s.objects[cube].scale.x == 2.0f && s.objects[cube].scale.y == 1.0f && s_op_undo == 4 &&
              strcmp(s_op_undo_label, "Escalar") == 0,
          "mover, girar (graus) e escalar pelo nome, cada um com o passo de desfazer dele");
    r = op_call(&c, "object.apply", "what=scale", err, sizeof err);
    CHECK(r == OP_DONE && s.objects[cube].scale.x == 1.0f && s_op_undo == 5, "object.apply what=scale: a escala volta a 1");
    op_call(&c, "object.add", "type=empty x=5", err, sizeof err);
    int empty = s.active;
    char line[160];
    snprintf(line, sizeof line, "object.parent_set parent=%s", s.objects[cube].name);
    r = op_call_line(&c, line, err, sizeof err);
    r2 = op_call(&c, "object.parent_clear", "", err, sizeof err);
    CHECK(r == OP_DONE && r2 == OP_DONE && s.objects[empty].parent < 0, "definir pai pelo nome do objeto e limpar o pai");
    snprintf(line, sizeof line, "name=\"%s\" extend=true", s.objects[cube].name);
    r = op_call(&c, "object.select", line, err, sizeof err);
    r2 = op_call(&c, "object.group", "", err, sizeof err);
    CHECK(r == OP_DONE && r2 == OP_DONE && s.object_count == 3 && scene_selected_count(&s) >= 1, "selecionar pelo nome (com espaços entre aspas) e agrupar: 3 objetos");
    r = op_call(&c, "object.select_all", "action=deselect", err, sizeof err);
    int undo_before = s_op_undo;
    r2 = op_call(&c, "object.delete", "", err, sizeof err);
    CHECK(r == OP_DONE && scene_selected_count(&s) == 0 && r2 == OP_REFUSED && s_op_undo == undo_before && s.object_count == 3,
          "sem seleção, excluir não pode rodar e não gera passo de desfazer");
    // arguments: what is refused, and why
    int bad1 = op_call(&c, "object.add", "tipo=cube", err, sizeof err);
    bool why1 = strstr(err, "tipo") != NULL;
    int bad2 = op_call(&c, "object.translate", "x=muito", err, sizeof err);
    bool why2 = strstr(err, "muito") != NULL;
    int bad3 = op_call(&c, "object.parent_set", "", err, sizeof err);
    bool why3 = strstr(err, "parent") != NULL;
    int bad4 = op_call(&c, "object.add", "type=dragao", err, sizeof err);
    bool why4 = strstr(err, "dragao") != NULL;
    int bad5 = op_call(&c, "object.add", "type", err, sizeof err);
    CHECK(bad1 == OP_BAD_ARGS && why1 && bad2 == OP_BAD_ARGS && why2 && bad3 == OP_BAD_ARGS && why3 && bad4 == OP_REFUSED && why4 && bad5 == OP_BAD_ARGS &&
              s.object_count == 3,
          "argumento desconhecido, valor que não é número, argumento que falta e valor fora da lista: recusados com o motivo, nada muda");
    // keyframes and the frame
    op_call(&c, "object.select", line, err, sizeof err);
    r = op_call(&c, "anim.keyframe_insert", "channels=location frame=5", err, sizeof err);
    r2 = op_call(&c, "scene.frame_set", "frame=5", err, sizeof err);
    CHECK(r == OP_DONE && strcmp(c.message, "") == 0 && r2 == OP_NOTHING && s.frame_current == 5 && cb_state(&s, cube, CB_TX, 5) == CB_STATE_KEYED &&
              cb_state(&s, cube, CB_RX, 5) == CB_STATE_STATIC,
          "anim.keyframe_insert channels=location frame=5: key só na localização; scene.frame_set não é passo de desfazer");
    // one more operator, registered from outside (what a script or an extension does)
    static const OpDef extra = { "teste.nada", NULL, NULL, NULL, NULL, 0, NULL, -1 };
    static const OpDef dup = { "object.add", NULL, NULL, NULL, NULL, 0, NULL, -1 };
    CHECK(!op_register(&extra) && !op_register(&dup) && !op_register(NULL), "registro recusa operador sem função, id repetido e nada");
    scene_clear(&s);
}

static void test_data_api(void) {
    printf("Data API: propriedades lidas e gravadas por caminho em cinco tipos de dado\n");
    i18n_set_language(LANG_PT_BR);
    static Scene s;
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(1, 2, 3));
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    int mat = scene_add_material(&s, "Tinta");
    s.objects[cube].selected = true;
    s.active = cube;
    anim_key_object(&s, cube, 1.0f, KEY_LOC, 0, 0);
    DataValue v;
    char err[240], path[200];
    // 1. objects
    snprintf(path, sizeof path, "objects[\"%s\"].location", s.objects[cube].name);
    bool got = data_get(&s, path, &v, err, sizeof err) && v.type == 'v' && v.n == 3 && v.num[0] == 1.0 && v.num[2] == 3.0;
    DataValue seven = data_number(7.5);
    snprintf(path, sizeof path, "objects[%d].location[1]", cube);
    bool set = data_set(&s, path, &seven, err, sizeof err) && s.objects[cube].loc.y == 7.5f;
    DataValue vec = data_vec3(0.5, 0.25, 2);
    snprintf(path, sizeof path, "objects[%d].scale", cube);
    set = set && data_set(&s, path, &vec, err, sizeof err) && s.objects[cube].scale.z == 2.0f;
    DataValue name = data_text("Caixa");
    snprintf(path, sizeof path, "objects[%d].name", cube);
    set = set && data_set(&s, path, &name, err, sizeof err) && strcmp(s.objects[cube].name, "Caixa") == 0;
    bool type = data_get(&s, "objects[\"Caixa\"].type", &v, err, sizeof err) && v.type == 's' && strcmp(v.text, "MESH") == 0;
    CHECK(got && set && type, "objeto: ler a localização, gravar um componente, a escala inteira e o nome; o tipo pelo nome novo");
    // 2. meshes
    int mesh = s.objects[cube].mesh;
    snprintf(path, sizeof path, "meshes[%d].vertex_count", mesh);
    bool count = data_get(&s, path, &v, err, sizeof err) && v.num[0] == 8.0;
    snprintf(path, sizeof path, "meshes[%d].vertices[0].co", mesh);
    DataValue corner = data_vec3(-9, -9, -9);
    bool moved = data_set(&s, path, &corner, err, sizeof err) && s.meshes[mesh].co[0].x == -9.0f && data_get(&s, path, &v, err, sizeof err) && v.num[2] == -9.0;
    snprintf(path, sizeof path, "meshes[%d].vertex_count", mesh);
    bool ro = !data_set(&s, path, &seven, err, sizeof err) && strstr(err, "leitura");
    CHECK(count && moved && ro, "malha: 8 vértices, mover um vértice pelo caminho; a contagem é só de leitura (%s)", err);
    // 3. materials
    bool mname = data_get(&s, "materials[\"Tinta\"].name", &v, err, sizeof err) && strcmp(v.text, "Tinta") == 0;
    DataValue verniz = data_text("Verniz");
    snprintf(path, sizeof path, "materials[%d].name", mat);
    bool mset = data_set(&s, path, &verniz, err, sizeof err) && strcmp(s.materials[mat].name, "Verniz") == 0;
    bool color = data_get(&s, "materials[\"Verniz\"].base_color", &v, err, sizeof err) && v.type == 'v' && v.n == 3 && v.num[0] > 0.0;
    CHECK(mname && mset && color, "material: ler e gravar o nome, ler a cor base");
    // 4. actions
    int action = -1;
    for (int i = 0; i < s.action_cap; i++)
        if (s.actions[i].used) action = i;
    snprintf(path, sizeof path, "actions[%d].curve_count", action);
    bool curves = action >= 0 && data_get(&s, path, &v, err, sizeof err) && v.num[0] == 3.0;
    DataValue yes = data_bool(true);
    snprintf(path, sizeof path, "actions[%d].cyclic", action);
    bool cyc = action >= 0 && data_set(&s, path, &yes, err, sizeof err) && s.actions[action].cyclic;
    snprintf(path, sizeof path, "actions[\"%s\"].name", action >= 0 ? s.actions[action].name : "");
    DataValue walk = data_text("Andar");
    bool aname = action >= 0 && data_set(&s, path, &walk, err, sizeof err) && strcmp(s.actions[action].name, "Andar") == 0;
    CHECK(curves && cyc && aname, "ação: 3 curvas, ligar o cíclico e renomear pelo nome antigo");
    // 5. armatures and their bones
    int a_index = s.objects[arm].armature;
    snprintf(path, sizeof path, "armatures[%d].bone_count", a_index);
    bool bones = data_get(&s, path, &v, err, sizeof err) && v.num[0] >= 1.0;
    snprintf(path, sizeof path, "armatures[%d].bones[0].tail", a_index);
    DataValue tail = data_vec3(0, 0, 3);
    bool bset = data_set(&s, path, &tail, err, sizeof err) && s.armatures[a_index].bones[0].tail.z == 3.0f;
    snprintf(path, sizeof path, "armatures[%d].bones[\"%s\"].roll", a_index, s.armatures[a_index].bones[0].name);
    DataValue roll = data_number(0.5);
    bset = bset && data_set(&s, path, &roll, err, sizeof err) && s.armatures[a_index].bones[0].roll == 0.5f;
    CHECK(bones && bset, "armature: os ossos, a ponta de um osso pelo índice e o roll pelo nome do osso");
    // the scene, and what is refused
    DataValue f12 = data_number(12);
    bool frame = data_set(&s, "scene.frame_current", &f12, err, sizeof err) && s.frame_current == 12 && data_get(&s, "scene.fps", &v, err, sizeof err) && v.num[0] > 0.0;
    static const char* const bad[] = { "", "objetos[0].name", "objects[99].name", "objects[\"Ninguem\"].name", "objects[0].peso", "objects[0].location[5]",
                                       "objects[0].location.x", "objects[0", "meshes[0].vertices[999].co", "scene.nada" };
    int refused = 0;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        if (!data_get(&s, bad[i], &v, err, sizeof err) && err[0]) refused++;
    DataValue text = data_text("x");
    snprintf(path, sizeof path, "objects[%d].location", cube);
    bool kind = !data_set(&s, path, &text, err, sizeof err) && !data_set(&s, "scene.frame_current", &text, err, sizeof err);
    CHECK(frame && refused == (int)(sizeof bad / sizeof bad[0]) && kind, "a cena (quadro atual, fps); %d caminhos errados recusados com o motivo; valor de outro tipo recusado", refused);
    // values from text and back
    DataValue p1 = data_parse("1.5"), p2 = data_parse("true"), p3 = data_parse("(1, 2, 3)"), p4 = data_parse("\"dois nomes\""), p5 = data_parse("4 5");
    char out[64];
    data_format(&p3, out, sizeof out);
    const char* props[96];
    CHECK(p1.type == 'n' && p1.num[0] == 1.5 && p2.type == 'b' && p3.type == 'v' && p3.n == 3 && p3.num[2] == 3.0 && p4.type == 's' &&
              strcmp(p4.text, "dois nomes") == 0 && p5.type == 'v' && p5.n == 2 && strcmp(out, "(1, 2, 3)") == 0 && data_properties("objects", props, 96) == 71 && strcmp(props[0], "name") == 0 && strcmp(props[2], "location") == 0 &&
              strcmp(props[70], "data.volumetric.soft (lights)") == 0 &&
              data_properties("bones", NULL, 0) == 7 && data_properties("nada", props, 96) == 0,
          "valores a partir de texto (número, verdadeiro, vetor, texto entre aspas) e de volta; a lista de propriedades de cada tipo");
    // the same through the operators: data.set and data.get by name
    OpContext c = { &s, NULL, NULL, NULL, op_test_undo, "" };
    s_op_undo = 0;
    int r = op_call(&c, "data.set", "path=objects[\"Caixa\"].location value=(4,5,6)", err, sizeof err);
    int r2 = op_call(&c, "data.get", "path=objects[\"Caixa\"].location[2]", err, sizeof err);
    CHECK(r == OP_DONE && s.objects[cube].loc.x == 4.0f && s_op_undo == 1 && r2 == OP_NOTHING && strcmp(c.message, "6") == 0 &&
              op_call(&c, "data.set", "path=objects[\"Caixa\"].type value=x", err, sizeof err) == OP_REFUSED && strstr(err, "leitura"),
          "data.set e data.get como operadores: gravar é um passo de desfazer, ler responde o valor (%s)", c.message);
    scene_clear(&s);
}

// F3-3 / F3-5 / F3-6: a character rigged, weighted and posed by operators only (no window, no Edit or Pose Mode)
static int rig_op(OpContext* c, const char* line) {
    char err[240] = "";
    int r = op_call_line(c, line, err, sizeof err);
    if (r < 0) printf("    (%s -> %s)\n", line, err);
    return r;
}

static void test_rig_script(void) {
    printf("rig por script: ossos, pesos, parentesco, pose; material e render pela Data API\n");
    static Scene s;
    scene_init_empty(&s);
    OpContext c = { &s, NULL, NULL, NULL, op_test_undo, "" };
    char err[240] = "";
    rig_op(&c, "object.add type=cube name=Corpo");
    int body = s.active;
    rig_op(&c, "object.add type=armature name=Rig");
    int rig = s.active;
    Armature* arm = object_armature(&s, &s.objects[rig]);
    bool made = rig_op(&c, "armature.bone_delete name=Bone") == OP_DONE &&
                rig_op(&c, "armature.bone_add name=Baixo head=\"(0,0,-1)\" tail=\"(0,0,0)\"") == OP_DONE &&
                rig_op(&c, "armature.bone_add name=Cima tail=\"(0,0,1)\" parent=Baixo connected=true") == OP_DONE;
    arm = object_armature(&s, &s.objects[rig]);
    CHECK(made && arm && arm->bone_count == 2 && arm->bones[1].parent == 0 && arm->bones[1].connected && arm->bones[1].head.z == 0.0f &&
              arm->bones[1].tail.z == 1.0f,
          "armature.bone_delete e armature.bone_add: dois ossos ligados");
    CHECK(op_call(&c, "armature.bone_add", "name=Nulo tail=\"(0,0,0)\"", err, sizeof err) == OP_REFUSED && err[0] &&
              op_call(&c, "armature.bone_add", "name=Orfao tail=\"(0,0,2)\" parent=Nada", err, sizeof err) == OP_REFUSED && strstr(err, "Nada"),
          "osso sem comprimento ou com pai que não existe: recusado com o motivo (%s)", err);
    // parent with automatic weights
    scene_select_only(&s, body);
    int before = op_call(&c, "object.parent_set", "parent=Rig bone=Nada", err, sizeof err);
    bool bad = before == OP_REFUSED && s.objects[body].parent < 0 &&
               op_call(&c, "object.parent_set", "parent=Rig weights=magico", err, sizeof err) == OP_REFUSED && s.objects[body].parent < 0;
    int r = rig_op(&c, "object.parent_set parent=Rig weights=auto");
    Mesh* m = &s.meshes[s.objects[body].mesh];
    int g = mesh_vgroup_find(m, "Cima");
    CHECK(bad && r == OP_DONE && s.objects[body].parent == rig && s.objects[body].deform_modifier && s.objects[body].deform_armature == rig &&
              g >= 0 && mesh_vgroup_vert_count(m, g) > 0,
          "object.parent_set weights=auto: modificador Armature e grupos com pesos (osso ou modo errado: recusado sem mudar)");
    // weights by index
    char line[200];
    int top[8], nt = 0;
    for (uint32_t v = 0; v < m->vert_count && nt < 8; v++)
        if (m->co[v].z > 0.0f) top[nt++] = (int)v;
    bool assigned = nt == 4 && rig_op(&c, "object.vertex_group_assign object=Corpo group=Baixo weight=1") == OP_DONE;
    snprintf(line, sizeof line, "object.vertex_group_assign object=Corpo group=Cima weight=1 replace=true verts=%d,%d,%d,%d", top[0], top[1],
             top[2], top[3]);
    assigned = assigned && rig_op(&c, line) == OP_DONE;
    for (int k = 0; k < nt; k++) {
        snprintf(line, sizeof line, "object.vertex_group_assign object=Corpo group=Baixo weight=0 verts=%d", top[k]);
        assigned = assigned && rig_op(&c, line) == OP_DONE;
    }
    m = &s.meshes[s.objects[body].mesh];
    g = mesh_vgroup_find(m, "Cima");
    CHECK(assigned && mesh_vgroup_vert_count(m, g) == 4 &&
              op_call(&c, "object.vertex_group_assign", "object=Corpo group=Cima verts=0-99", err, sizeof err) == OP_REFUSED &&
              op_call(&c, "object.vertex_group_assign", "object=Corpo group=Cima verts=1,x", err, sizeof err) == OP_REFUSED &&
              mesh_vgroup_vert_count(m, g) == 4 && rig_op(&c, "paint.weight_set weight=1") != OP_REFUSED,
          "object.vertex_group_assign: índices e intervalos; lista errada não muda nada; o grupo vira o ativo");
    rig_op(&c, line);
    snprintf(line, sizeof line, "object.vertex_group_assign object=Corpo group=Cima weight=1 replace=true verts=%d,%d,%d,%d", top[0], top[1],
             top[2], top[3]);
    rig_op(&c, line);
    // a value too long is refused, not cut
    char big[600] = "object.vertex_group_assign object=Corpo group=Cima verts=";
    for (int k = 0; k < 100; k++) strcat(big, "0,");
    CHECK(op_call_line(&c, big, err, sizeof err) == OP_BAD_ARGS && err[0], "argumento longo demais: recusado em vez de cortado (%s)", err);
    // pose, keyed
    scene_select_only(&s, rig);
    s.frame_start = 1, s.frame_end = 24;
    r = rig_op(&c, "pose.bone_set bone=Cima rotation=\"(0,0,0)\" key=true frame=1");
    int r2 = rig_op(&c, "pose.bone_set bone=Cima rotation=\"(90,0,0)\" key=true frame=11");
    anim_evaluate_scene(&s, 11);
    scene_evaluate(&s, -1);
    const Mesh* ev = object_eval_mesh(&s, &s.objects[body]);
    const vec3* d = ev ? ev->co : NULL;
    float moved = 0.0f, still = 0.0f;
    m = &s.meshes[s.objects[body].mesh];
    for (uint32_t v = 0; d && v < m->vert_count && v < ev->vert_count; v++) {
        float dx = fabsf(d[v].x - m->co[v].x) + fabsf(d[v].y - m->co[v].y) + fabsf(d[v].z - m->co[v].z);
        if (m->co[v].z > 0.0f) moved = dx > moved ? dx : moved;
        else still = dx > still ? dx : still;
    }
    arm = object_armature(&s, &s.objects[rig]);
    CHECK(r == OP_DONE && r2 == OP_DONE && fabsf(arm->bones[1].quat[1] - 0.70710678f) < 1e-4f && moved > 0.5f && still < 1e-4f,
          "pose.bone_set com key: os vértices do osso de cima acompanham a pose (%.3f), os de baixo não (%.5f)", moved, still);
    r = rig_op(&c, "anim.extrapolation mode=cycle");
    int cyc = 0;
    for (int i = 0; i < s.action_cap; i++)
        for (int k = 0; s.actions[i].used && k < s.actions[i].curve_count; k++)
            cyc += s.actions[i].curves[k].post == EXTRAP_CYCLE;
    scene_select_only(&s, body);
    int sm = rig_op(&c, "object.shade_smooth");
    CHECK(r == OP_DONE && cyc > 0 && sm == OP_DONE && mesh_face_smooth(&s.meshes[s.objects[body].mesh], 0),
          "anim.extrapolation mode=cycle e object.shade_smooth");
    // material and render settings by path
    int mat = scene_add_material(&s, "Pele");
    bool set = rig_op(&c, "data.set path=materials[\"Pele\"].base_color value=(0.8,0.4,0.2)") == OP_DONE &&
               rig_op(&c, "data.set path=materials[\"Pele\"].roughness value=0.9") == OP_DONE &&
               rig_op(&c, "data.set path=materials[\"Pele\"].metallic value=0.25") == OP_DONE;
    float col[3] = { 0 }, metal = 0, rough = 0;
    if (mat >= 0) material_viewport_pbr(&s.materials[mat], col, &metal, &rough);
    CHECK(set && fabsf(col[0] - 0.8f) < 1e-4f && fabsf(col[2] - 0.2f) < 1e-4f && rough == 0.9f && metal == 0.25f &&
              op_call(&c, "data.set", "path=materials[\"Pele\"].roughness value=3", err, sizeof err) == OP_REFUSED,
          "data.set base_color, roughness e metallic escrevem no Principled BSDF (%s)", err);
    bool rs = rig_op(&c, "data.set path=scene.render.resolution_x value=960") == OP_DONE &&
              rig_op(&c, "data.set path=scene.render.samples value=48") == OP_DONE &&
              rig_op(&c, "data.set path=scene.render.engine value=REAL_TIME") == OP_DONE &&
              rig_op(&c, "data.set path=scene.render.world_color value=(0.2,0.4,0.8)") == OP_DONE;
    CHECK(rs && s.render.res_x == 960 && s.render.samples == 48 && s.render.engine == RENDER_ENGINE_REALTIME && s.render.world_color[2] == 0.8f &&
              op_call(&c, "data.set", "path=scene.render.engine value=EEVEE", err, sizeof err) == OP_REFUSED,
          "scene.render.*: resolução, amostras, motor e cor do mundo");
    scene_clear(&s);
}

// F3-4: two key actions called by name in a row both run, in order (before: one slot, the first was lost)
static void test_action_queue(void) {
    static OpActionQueue q;
    int slot = -1;
    bool a = false, b = false;
    bool ok = op_action_post(&q, &slot, KM_JOIN, &a) && op_action_post(&q, &slot, KM_GROUP, &b);
    bool first = ok && a && !b && slot == KM_JOIN && !op_action_feed(&q, &slot);
    slot = -1; // the program took it
    bool second = op_action_feed(&q, &slot) && slot == KM_GROUP;
    slot = -1;
    bool done = !op_action_feed(&q, &slot) && slot == -1;
    int posted = 0;
    slot = KM_JOIN;
    for (int i = 0; i < OP_ACTION_QUEUE_MAX + 3; i++) posted += op_action_post(&q, &slot, KM_GROUP, &a);
    q.count = 0;
    CHECK(first && second && done && posted == OP_ACTION_QUEUE_MAX, "fila das ações chamadas pelo nome: JOIN e GROUP rodam em ordem; cheia é recusada");
}

static void test_object_ops_all(void) {
    test_operators();
    test_data_api();
    test_rig_script();
    test_action_queue();
    test_select_mask();
    test_maya_keying();
    test_channel_box();
    test_time_slider();
    test_outliner_flat();
    test_view_history();
    test_object_group_names();
    test_object_history();
    test_object_pivot();
    test_object_lasso();
    test_object_apply();
    test_object_origin();
    test_object_apply_curves();
    test_object_select();
}
