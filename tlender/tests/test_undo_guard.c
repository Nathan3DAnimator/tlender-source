// The undo history without memory and its memory limit (undo_guard.h, mesh_undo.h, prefs.h): a state is kept whole or
// not at all (an allocation made to fail on purpose never leaves a state missing a mesh), the limit counts the
// attributes and shape keys of the snapshots, the automatic limit follows the RAM, and the old preference files come
// to Automatic while a chosen size stays. Included by test_core.c (`tlender_tests undo`).
#include "mesh_attr.h"
#include "mesh_undo.h"
#include "nodes.h"
#include "prefs.h"
#include "shapekey.h"
#include "undo_guard.h"

// A 3 x 1 strip of quads (8 vertices), moved by dx
static void ug_strip(Mesh* m, float dx) {
    memset(m, 0, sizeof *m);
    mesh_reset(m);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 4; x++) mesh_add_vert(m, v3((float)x + dx, (float)y, 0.0f));
    for (uint32_t x = 0; x < 3; x++) {
        uint32_t q[4] = { x, x + 1, x + 5, x + 4 };
        mesh_add_face(m, q, 4);
    }
    mesh_rebuild(m);
}

static void test_undo_guard_alloc(void) {
    printf("desfazer: gancho de falha de alocação\n");
    undo_guard_fail_after(0);
    void* a = undo_guard_malloc(16);
    CHECK(a != NULL, "desligado: a alocação vale");
    free(a);
    undo_guard_fail_after(2);
    void* b = undo_guard_malloc(16);
    void* c = undo_guard_calloc(4, 4);
    void* d = undo_guard_malloc(16);
    CHECK(b && !c && d, "só a segunda alocação falha (uma vez)");
    free(b);
    free(d);
    CHECK(!undo_guard_fail(), "depois da falha o gancho fica desligado");
    undo_guard_fail_after(0);
}

// Every used mesh or none: the failed state frees what it made and leaves no NULL slot of a used mesh behind
static void test_undo_meshes_all_or_nothing(void) {
    printf("desfazer: malhas do passo, tudo ou nada sem memória\n");
    enum { N = 4 };
    Mesh* meshes = calloc(N, sizeof *meshes);
    if (!meshes) return;
    ug_strip(&meshes[0], 0.0f);
    ug_strip(&meshes[1], 10.0f);
    // slot 2 unused
    ug_strip(&meshes[3], 20.0f);
    size_t base = mesh_snap_memory();
    MeshSnap* s0[N];
    MeshSnap* s1[N];
    memset(s0, 0, sizeof s0);
    memset(s1, 0, sizeof s1);
    // the second used mesh's copy fails: nothing is kept
    undo_guard_fail_after(2);
    bool ok = undo_meshes_capture(s0, meshes, N, NULL, 0);
    undo_guard_fail_after(0);
    bool none = true;
    for (int i = 0; i < N; i++) none = none && s0[i] == NULL;
    CHECK(!ok, "a cópia de uma malha falhou: o passo é recusado");
    CHECK(none, "nenhum slot fica com uma cópia pela metade (o desfazer apagaria a malha que os objetos usam)");
    CHECK(mesh_snap_memory() == base, "o que foi copiado antes da falha é solto (%zu, era %zu)", mesh_snap_memory(), base);
    // with memory: every used slot has its snapshot, the unused one none
    ok = undo_meshes_capture(s0, meshes, N, NULL, 0);
    CHECK(ok && s0[0] && s0[1] && !s0[2] && s0[3], "com memória: todas as malhas usadas, nenhuma no slot livre");
    size_t after0 = mesh_snap_memory();
    // the next state, sharing blocks: a failure on its last mesh leaves the state before untouched
    meshes[1].co[0].x += 1.0f;
    undo_guard_fail_after(3);
    ok = undo_meshes_capture(s1, meshes, N, s0, N);
    undo_guard_fail_after(0);
    none = true;
    for (int i = 0; i < N; i++) none = none && s1[i] == NULL;
    CHECK(!ok && none && mesh_snap_memory() == after0, "o segundo passo falha inteiro e o primeiro fica como estava");
    // the state before still restores every mesh
    Mesh r;
    memset(&r, 0, sizeof r);
    mesh_reset(&r);
    int bits = mesh_snap_restore(&r, s0[1]);
    CHECK(bits >= 0 && r.vert_count == 8 && fabsf(r.co[0].x - 10.0f) < 1e-6f, "o passo anterior ainda devolve a malha (%d, %u)", bits, r.vert_count);
    mesh_free(&r);
    for (int i = 0; i < N; i++) {
        mesh_snap_free(s0[i]);
        mesh_snap_free(s1[i]);
    }
    CHECK(mesh_snap_memory() == base, "tudo solto no fim");
    for (int i = 0; i < N; i++)
        if (meshes[i].used) mesh_free(&meshes[i]);
    free(meshes);
}

// The memory of the snapshots counts the named attributes and the shape keys (not only the blocks)
static void test_undo_memory_counts(void) {
    printf("desfazer: a memória conta atributos e shape keys\n");
    Mesh a, b;
    ug_strip(&a, 0.0f);
    ug_strip(&b, 0.0f);
    float* w = mesh_attr_ensure(&b, "wetness", MESH_ATTR_POINT, 1, false);
    float* c = mesh_attr_ensure(&b, "Col", MESH_ATTR_CORNER, 4, true);
    CHECK(w && c, "atributos criados");
    size_t m0 = mesh_snap_memory();
    MeshSnap* sa = mesh_snap_capture(&a, NULL);
    size_t da = mesh_snap_memory() - m0;
    size_t m1 = mesh_snap_memory();
    MeshSnap* sb = mesh_snap_capture(&b, NULL);
    size_t db = mesh_snap_memory() - m1;
    size_t attr_data = sizeof(float) * (8 * 1 + (size_t)b.loop_count * 4);
    CHECK(sa && sb && db >= da + attr_data, "os atributos entram na conta (%zu com, %zu sem, dados %zu)", db, da, attr_data);
    // equal attributes in the next snapshot are shared: not counted again
    size_t m2 = mesh_snap_memory();
    MeshSnap* sb2 = mesh_snap_capture(&b, sb);
    CHECK(sb2 && mesh_snap_memory() - m2 < attr_data, "atributos iguais são compartilhados (%zu)", mesh_snap_memory() - m2);
    mesh_snap_free(sb2);
    mesh_snap_free(sb);
    CHECK(mesh_snap_memory() == m1, "soltar devolve os bytes dos atributos");
    // shape keys: each snapshot holds its list
    Mesh k;
    ug_strip(&k, 0.0f);
    CHECK(shapekey_add(&k, "Basis", false) >= 0 && shapekey_add(&k, "Key 1", false) >= 0, "shape keys criadas");
    size_t m3 = mesh_snap_memory();
    MeshSnap* sk = mesh_snap_capture(&k, sa);
    size_t dk = mesh_snap_memory() - m3;
    CHECK(sk && dk >= sizeof(ShapeKeys) + 2 * sizeof(ShapeKey), "as shape keys entram na conta (%zu)", dk);
    mesh_snap_free(sk);
    CHECK(mesh_snap_memory() == m3, "soltar devolve os bytes das shape keys");
    mesh_snap_free(sa);
    CHECK(mesh_snap_memory() == m0, "tudo solto");
    mesh_free(&a);
    mesh_free(&b);
    mesh_free(&k);
    // the other parts of a state
    NodeTree* t = calloc(1, sizeof *t);
    if (t) {
        size_t e = undo_bytes_nodetree(t);
        t->node_count = 3;
        t->link_count = 2;
        size_t f = undo_bytes_nodetree(t);
        CHECK(e < sizeof *t && f == e + 3 * sizeof(Node) + 2 * sizeof(NodeLink), "árvore: só a parte usada (%zu, %zu)", e, f);
        free(t);
    }
    CHECK(undo_bytes_nodetree(NULL) == 0 && undo_bytes_armature(NULL) == 0 && undo_bytes_curve(NULL) == 0 && undo_bytes_hair(NULL) == 0,
          "nada para NULL");
}

static void test_undo_memory_limit(void) {
    printf("desfazer: limite de memória padrão\n");
    const uint64_t GB = 1024ull * 1024 * 1024;
    CHECK(undo_memory_default_mb(32 * GB) == 4096 && undo_memory_default_mb(8 * GB) == 2048 && undo_memory_default_mb(2 * GB) == 512 &&
              undo_memory_default_mb(GB / 2) == 256 && undo_memory_default_mb(0) == 256,
          "um quarto da RAM, de 256 MB a 4 GB (%d, %d, %d)", undo_memory_default_mb(32 * GB), undo_memory_default_mb(8 * GB),
          undo_memory_default_mb(2 * GB));
    CHECK(undo_memory_limit_bytes(-1, 8 * GB) == (size_t)2048 << 20 && undo_memory_limit_bytes(0, 8 * GB) == 0 &&
              undo_memory_limit_bytes(100, 8 * GB) == (size_t)100 << 20,
          "automático, sem limite e escolhido");
    CHECK(undo_physical_ram() > 0, "a RAM da máquina é lida (%.1f GB)", (double)undo_physical_ram() / (double)GB);
    CHECK(undo_over_limit(2, 1, 10) && !undo_over_limit(2, 1, UNDO_MIN_STATES) && !undo_over_limit(2, 0, 10) && !undo_over_limit(1, 1, 10),
          "solta o mais antigo só acima do limite e mantendo pelo menos %d estados", UNDO_MIN_STATES);
}

static bool ug_write(const char* path, const char* text) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    fputs(text, f);
    fclose(f);
    return true;
}

static void test_undo_memory_prefs(void) {
    printf("desfazer: preferência do limite (automático, migração)\n");
    const char* path = "test_undo_userpref.ini";
    Prefs* p = calloc(1, sizeof *p);
    if (!p) return;
    prefs_default(p);
    CHECK(p->undo_memory_mb == -1, "padrão novo: automático");
    prefs_default(p);
    CHECK(ug_write(path, "[save_load]\nundo_steps = 32\nundo_memory_mb = 0\n") && prefs_load(p, path) && p->undo_memory_mb == -1,
          "arquivo antigo com o 0 de fábrica: vira automático (%d)", p->undo_memory_mb);
    prefs_default(p);
    CHECK(ug_write(path, "[save_load]\nundo_memory_mb = 512\n") && prefs_load(p, path) && p->undo_memory_mb == 512,
          "arquivo antigo com um valor escolhido: fica (%d)", p->undo_memory_mb);
    prefs_default(p);
    CHECK(ug_write(path, "[save_load]\nundo_memory_mb = 0\nundo_memory_rev = 1\n") && prefs_load(p, path) && p->undo_memory_mb == 0,
          "arquivo novo com sem limite: fica (%d)", p->undo_memory_mb);
    prefs_default(p);
    p->undo_memory_mb = 0;
    Prefs* q = calloc(1, sizeof *q);
    if (q) {
        prefs_default(q);
        CHECK(prefs_save(p, path) && prefs_load(q, path) && q->undo_memory_mb == 0, "sem limite salvo e aberto: fica");
        p->undo_memory_mb = -1;
        prefs_default(q);
        q->undo_memory_mb = 77;
        CHECK(prefs_save(p, path) && prefs_load(q, path) && q->undo_memory_mb == -1, "automático salvo e aberto: fica");
        free(q);
    }
    remove(path);
    free(p);
}

static void test_undo_guard_all(void) {
    test_undo_guard_alloc();
    test_undo_meshes_all_or_nothing();
    test_undo_memory_counts();
    test_undo_memory_limit();
    test_undo_memory_prefs();
}
