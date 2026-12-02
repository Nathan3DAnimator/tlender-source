// The physics wave contract (sim.h, volume_grid.h, vdb.h, rigidbody.h): registry, grids, rigid body data.
#include "../src/sim.h"
#include "../src/vdb.h"
#include "../src/volume_grid.h"

static int g_sim_test_evals[SIM_STAGE_COUNT];
static int sim_test_count(const struct Scene* s) { (void)s; return 1; }
static void sim_test_eval0(struct Scene* s) { (void)s; g_sim_test_evals[0]++; }
static void sim_test_eval2(struct Scene* s) { (void)s; g_sim_test_evals[2]++; }
static int sim_test_states(const struct Scene* s, int i, int start, int count, uint8_t* out) {
    (void)s, (void)i;
    for (int f = 0; f < count; f++) out[f] = (uint8_t)((start + f) <= 10 ? SIM_FRAME_CACHED : SIM_FRAME_NONE);
    return count;
}

static void test_sim_all(void) {
    printf("-- simulações: contrato\n");
    // Registry: order by stage and order, replace by id.
    int before = sim_type_count();
    SimType b = { .id = "TEST_B", .name = "B", .stage = SIM_STAGE_FIELDS, .order = 5, .count = sim_test_count,
                  .evaluate = sim_test_eval2, .frame_states = sim_test_states };
    SimType a = { .id = "TEST_A", .name = "A", .stage = SIM_STAGE_TRANSFORMS, .order = 99, .count = sim_test_count,
                  .evaluate = sim_test_eval0 };
    CHECK(sim_type_register(&b) && sim_type_register(&a), "registrar tipos");
    CHECK(sim_type_count() == before + 2, "dois tipos a mais");
    int ia = -1, ib = -1;
    for (int i = 0; i < sim_type_count(); i++) {
        if (strcmp(sim_type_at(i)->id, "TEST_A") == 0) ia = i;
        if (strcmp(sim_type_at(i)->id, "TEST_B") == 0) ib = i;
    }
    CHECK(ia >= 0 && ib > ia, "ordem por estágio (A antes de B)");
    a.order = 98;
    CHECK(sim_type_register(&a) && sim_type_count() == before + 2, "o mesmo id substitui");
    Scene s;
    scene_init_default(&s);
    memset(g_sim_test_evals, 0, sizeof g_sim_test_evals);
    scene_evaluate(&s, -1);
    CHECK(g_sim_test_evals[0] == 1 && g_sim_test_evals[2] == 1, "scene_evaluate chama os estágios TRANSFORMS e FIELDS");
    uint8_t st[20];
    CHECK(sim_type_find("TEST_B")->frame_states(&s, 0, 1, 20, st) == 20 && st[9] == SIM_FRAME_CACHED &&
              st[10] == SIM_FRAME_NONE,
          "estados dos quadros");

    // Grid: set/get, background, leaves, sample, bounds, copy.
    VolumeGrid g;
    volume_grid_init(&g, "density", VG_FLOAT, 0.5f);
    float one = 1.0f, out = -1.0f;
    for (int k = -3; k < 13; k++) volume_grid_set(&g, k, 2, -9, &one);
    volume_grid_get(&g, 5, 2, -9, &out);
    CHECK(out == 1.0f, "voxel gravado");
    volume_grid_get(&g, 5, 3, -9, &out);
    CHECK(out == 0.0f, "fundo fora do que foi gravado");
    volume_grid_get(&g, 500, 3, -9, &out);
    CHECK(out == 0.0f && g.leaf_count == 3, "3 folhas de 8³ (x de -8 a 15)");
    int lo[3], hi[3];
    CHECK(volume_grid_index_bounds(&g, lo, hi) && lo[0] == -8 && hi[0] == 15 && lo[2] == -16, "limites em índices");
    float smp;
    volume_grid_sample(&g, v3(2.5f, 1.0f, -4.5f), &smp);
    CHECK(fabsf(smp - 1.0f) < 1e-6f, "amostra no voxel (índice 5, 2, -9)");
    volume_grid_sample(&g, v3(2.5f, 1.25f, -4.5f), &smp);
    CHECK(fabsf(smp - 0.5f) < 1e-6f, "trilinear entre o voxel e o fundo");
    VolumeGrid c;
    CHECK(volume_grid_copy(&c, &g) && c.leaf_count == 3, "cópia");
    volume_grid_get(&c, 12, 2, -9, &out);
    CHECK(out == 1.0f && fabsf(volume_grid_voxel_size(&c) - 0.5f) < 1e-6f, "cópia com os valores e o voxel");
    volume_grid_free(&c);
    for (int i = 0; i < 20000; i++) volume_grid_set(&g, i * 8, 0, 0, &one);
    volume_grid_get(&g, 8 * 1234, 0, 0, &out);
    CHECK(out == 1.0f && g.leaf_count == 20003, "muitas folhas (hash)");
    volume_grid_free(&g);
    VolumeGridSet set = { 0 };
    volume_set_add(&set, "density", VG_FLOAT, 0.1f);
    volume_set_add(&set, "velocity", VG_VEC3, 0.1f);
    CHECK(volume_set_find(&set, "velocity") && volume_set_find(&set, "velocity")->type == VG_VEC3 &&
              !volume_set_find(&set, "flame"),
          "conjunto de grades");
    volume_set_free(&set);
    char path[128];
    vdb_sequence_path("C:/cache/fire_0001.vdb", 37, path, sizeof path);
    CHECK(strcmp(path, "C:/cache/fire_0037.vdb") == 0, "caminho de sequência VDB");

    // Rigid body data
    RigidBodySettings rb;
    rigid_body_defaults(&rb, RB_ACTIVE);
    CHECK(rb.mass == 1.0f && rb.friction == 0.5f && rb.shape == RB_SHAPE_CONVEXH && rb.enabled, "padrões do Blender (ativo)");
    char kv[1024];
    rb.mass = 2.5f;
    rigid_body_params(&rb, kv, sizeof kv);
    RigidBodySettings rb2;
    rigid_body_defaults(&rb2, RB_PASSIVE);
    rigid_body_set_params(&rb2, kv);
    CHECK(memcmp(&rb, &rb2, sizeof rb) == 0, "ajustes pelos nomes do RNA, ida e volta");
    int n0 = s.object_count;
    CHECK(n0 >= 3 && s.rigid.enabled && s.rigid.substeps == 10, "mundo dos corpos rígidos na cena");
    int c0 = rigid_constraint_add(&s, RBC_HINGE, 0, 1, mat4_identity());
    int c1 = rigid_constraint_add(&s, RBC_FIXED, 1, 2, mat4_identity());
    CHECK(c0 == 0 && c1 == 1 && s.rigid.constraints[0].breaking_threshold == 10.0f, "restrições adicionadas");
    RigidWorld copy;
    CHECK(rigid_world_copy(&copy, &s.rigid) && copy.constraint_count == 2 && copy.constraints != s.rigid.constraints,
          "cópia do mundo (desfazer)");
    rigid_world_free(&copy);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == 0;
    int freed[4];
    scene_delete_selected(&s, freed, 4);
    CHECK(s.rigid.constraint_count == 1 && s.rigid.constraints[0].object1 == 0 && s.rigid.constraints[0].object2 == 1,
          "apagar um objeto tira as restrições dele e remapeia as outras");
    scene_clear(&s);
}
