// OpenVDB reader and writer (vdb.c) against the OpenVDB of Blender 5.1 and 4.2: tests/data/vdb holds files written by
// pyopenvdb (blosc, half, level set, tiles, every map type) and by Blender's smoke cache (zip, blosc, none; half and
// full), each with the dump of what OpenVDB itself reads from it (tools/vdb_ref.py).
//   tlender_tests vdb                 the tests
//   tlender_tests vdb-export <folder> writes Tlender's VDBs + their dumps; then
//   blender -b --factory-startup --python tools/vdb_ref.py -- check <folder>
#include "../src/vdb.h"

typedef struct VdbDumpVox {
    int i, j, k;
    float v[3];
} VdbDumpVox;

typedef struct VdbDumpGrid {
    char name[64], kind[16], cls[16];
    int half;
    float xform[16], bg[3];
    int count;
    VdbDumpVox* vox;
} VdbDumpGrid;

typedef struct VdbDump {
    int count;
    VdbDumpGrid grids[16];
} VdbDump;

static void vdb_dump_free(VdbDump* d) {
    for (int i = 0; i < d->count; i++) free(d->grids[i].vox);
    d->count = 0;
}

static bool vdb_dump_read(const char* path, VdbDump* d) {
    memset(d, 0, sizeof *d);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    char line[512];
    VdbDumpGrid* g = NULL;
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "grid ", 5) == 0 && d->count < 16) {
            g = &d->grids[d->count++];
            sscanf(line + 5, "%63s %15s %15s %d", g->name, g->kind, g->cls, &g->half);
        } else if (g && strncmp(line, "xform ", 6) == 0) {
            char* p = line + 6;
            for (int i = 0; i < 16; i++) g->xform[i] = strtof(p, &p);
        } else if (g && strncmp(line, "bg ", 3) == 0) {
            char* p = line + 3;
            for (int i = 0; i < 3; i++) g->bg[i] = strtof(p, &p);
        } else if (g && strncmp(line, "active ", 7) == 0) {
            g->count = atoi(line + 7);
            g->vox = calloc((size_t)(g->count ? g->count : 1), sizeof *g->vox);
            n = 0;
        } else if (g && line[0] == 'v' && line[1] == ' ' && g->vox && n < g->count) {
            VdbDumpVox* v = &g->vox[n++];
            char* p = line + 2;
            v->i = (int)strtol(p, &p, 10);
            v->j = (int)strtol(p, &p, 10);
            v->k = (int)strtol(p, &p, 10);
            for (int c = 0; c < 3; c++) v->v[c] = strtof(p, &p);
        }
    }
    fclose(f);
    return d->count > 0;
}

static const char* vdb_class_name(int c) {
    return c == VG_CLASS_FOG ? "fog" : c == VG_CLASS_LEVEL_SET ? "levelset" : c == VG_CLASS_STAGGERED ? "staggered" : "unknown";
}

static int vdb_cmp_vox(const void* a, const void* b) {
    const VdbDumpVox *x = a, *y = b;
    if (x->i != y->i) return x->i < y->i ? -1 : 1;
    if (x->j != y->j) return x->j < y->j ? -1 : 1;
    return x->k < y->k ? -1 : x->k > y->k;
}

// The active voxels of a grid, sorted (as the dump).
static VdbDumpVox* vdb_active_voxels(const VolumeGrid* g, int* count) {
    int n = 0, nc = volume_grid_components(g);
    for (int l = 0; l < g->leaf_count; l++)
        for (int w = 0; w < 8; w++) {
            uint64_t x = g->leaves[l].active[w];
            while (x) {
                x &= x - 1;
                n++;
            }
        }
    VdbDumpVox* v = calloc((size_t)(n ? n : 1), sizeof *v);
    int k = 0;
    for (int l = 0; l < g->leaf_count; l++) {
        const VolumeLeaf* lf = &g->leaves[l];
        for (int o = 0; o < VG_LEAF_VOXELS; o++) {
            if (!((lf->active[o >> 6] >> (o & 63)) & 1)) continue;
            VdbDumpVox* q = &v[k++];
            q->i = lf->origin[0] + (o & 7);
            q->j = lf->origin[1] + ((o >> 3) & 7);
            q->k = lf->origin[2] + (o >> 6);
            for (int c = 0; c < nc; c++) q->v[c] = lf->values[o * nc + c];
        }
    }
    qsort(v, (size_t)n, sizeof *v, vdb_cmp_vox);
    *count = n;
    return v;
}

// Compares a read set with the dump OpenVDB made of the same file; returns the worst value difference (or 1e30 when
// the structure differs) and prints the first difference.
static double vdb_compare(const VolumeGridSet* set, const VdbDump* d, const char* what) {
    double worst = 0.0;
    if (set->count != d->count) {
        printf("    %s: %d grades, esperado %d\n", what, set->count, d->count);
        return 1e30;
    }
    for (int gi = 0; gi < d->count; gi++) {
        const VdbDumpGrid* e = &d->grids[gi];
        const VolumeGrid* g = volume_set_find(set, e->name);
        if (!g) {
            printf("    %s: falta a grade %s\n", what, e->name);
            return 1e30;
        }
        int nc = volume_grid_components(g);
        if ((nc == 3) != (strcmp(e->kind, "vec3") == 0) || strcmp(vdb_class_name(g->grid_class), e->cls) != 0) {
            printf("    %s: %s tipo/classe %d/%s, esperado %s/%s\n", what, e->name, nc, vdb_class_name(g->grid_class), e->kind, e->cls);
            return 1e30;
        }
        for (int i = 0; i < 16; i++) {
            double df = fabs((double)g->xform.m[i] - e->xform[i]);
            if (df > 1e-6 * fmax(1.0, fabs(e->xform[i]))) {
                printf("    %s: %s xform[%d] %g, esperado %g\n", what, e->name, i, g->xform.m[i], e->xform[i]);
                return 1e30;
            }
        }
        for (int c = 0; c < nc; c++) worst = fmax(worst, fabs((double)g->background[c] - e->bg[c]));
        int n;
        VdbDumpVox* v = vdb_active_voxels(g, &n);
        if (n != e->count) {
            printf("    %s: %s %d voxels ativos, esperado %d\n", what, e->name, n, e->count);
            free(v);
            return 1e30;
        }
        for (int i = 0; i < n; i++) {
            const VdbDumpVox *a = &v[i], *b = &e->vox[i];
            if (a->i != b->i || a->j != b->j || a->k != b->k) {
                printf("    %s: %s voxel %d em (%d %d %d), esperado (%d %d %d)\n", what, e->name, i, a->i, a->j, a->k, b->i, b->j, b->k);
                free(v);
                return 1e30;
            }
            for (int c = 0; c < nc; c++) worst = fmax(worst, fabs((double)a->v[c] - b->v[c]) / fmax(1.0, fabs(b->v[c])));
        }
        free(v);
    }
    return worst;
}

static bool vdb_write_dump(const VolumeGridSet* set, const char* path, bool half) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "grids %d\n", set->count);
    int order[64];
    for (int i = 0; i < set->count && i < 64; i++) order[i] = i;
    for (int i = 0; i < set->count; i++) // by name, as the dump
        for (int j = i + 1; j < set->count; j++)
            if (strcmp(set->grids[order[j]].name, set->grids[order[i]].name) < 0) {
                int t = order[i];
                order[i] = order[j];
                order[j] = t;
            }
    for (int gi = 0; gi < set->count; gi++) {
        const VolumeGrid* g = &set->grids[order[gi]];
        int nc = volume_grid_components(g);
        fprintf(f, "grid %s %s %s %d\n", g->name, nc == 3 ? "vec3" : "float", vdb_class_name(g->grid_class), half ? 1 : 0);
        fprintf(f, "xform");
        for (int i = 0; i < 16; i++) fprintf(f, " %.9g", g->xform.m[i]);
        fprintf(f, "\nbg");
        for (int c = 0; c < nc; c++) fprintf(f, " %.9g", g->background[c]);
        int n;
        VdbDumpVox* v = vdb_active_voxels(g, &n);
        fprintf(f, "\nactive %d\n", n);
        for (int i = 0; i < n; i++) {
            fprintf(f, "v %d %d %d", v[i].i, v[i].j, v[i].k);
            for (int c = 0; c < nc; c++) fprintf(f, " %.9g", v[i].v[c]);
            fprintf(f, "\n");
        }
        free(v);
    }
    fclose(f);
    return true;
}

static const char* const VDB_REFS[] = {
    "py_fog_full", "py_half", "py_levelset", "blender51_smoke_zip_16", "blender51_smoke_zip_32", "blender51_smoke_none_16",
    "blender42_smoke_blosc_16", "blender42_smoke_blosc_32",
    // S40: OpenVDB 13.0.0 (Blender 5.3 beta: file format 225), its pyopenvdb files and its blosc smoke caches
    "ovdb13_py_fog_full", "ovdb13_py_half", "ovdb13_py_levelset", "blender53_smoke_blosc_16", "blender53_smoke_blosc_32",
};

// A set with every feature the writer has to get right: two grids far apart (several roots and internal nodes),
// partial leaves, inactive values that are not the background, a vec3 grid, a level set, a rotated transform.
static void vdb_make_test_set(VolumeGridSet* set) {
    memset(set, 0, sizeof *set);
    VolumeGrid* d = volume_set_add(set, "density", VG_FLOAT, 0.05f);
    d->grid_class = VG_CLASS_FOG;
    d->xform.m[12] = 1.0f, d->xform.m[13] = -2.0f, d->xform.m[14] = 0.25f;
    for (int i = -20; i < 20; i++)
        for (int j = -3; j < 9; j++)
            for (int k = 0; k < 17; k++) {
                float v = 0.5f + 0.25f * sinf(0.3f * (float)i + 0.7f * (float)j) * cosf(0.2f * (float)k);
                volume_grid_set(d, i, j, k, &v);
            }
    float far = 3.0f;
    volume_grid_set(d, 5000, -7000, 123, &far);
    volume_grid_set(d, -4097, 4096, 0, &far);
    VolumeGrid* t = volume_set_add(set, "temperature", VG_FLOAT, 0.1f);
    t->background[0] = 0.0f;
    // a rotated transform (AffineMap)
    t->xform = mat4_mul(mat4_translate(v3(0.5f, 0.0f, -1.0f)), mat4_mul(mat4_rot_z(0.6f), mat4_scale(v3(0.1f, 0.1f, 0.2f))));
    for (int i = 0; i < 30; i++) {
        float v = 300.0f + 7.5f * (float)i;
        volume_grid_set(t, i, i / 2, -i, &v);
    }
    // inactive values in the same leaves: one distinct value (one inactive value) and a second one (two values)
    VolumeLeaf* l = volume_grid_leaf(t, 0, 0, 0);
    l->values[1] = 7.0f;
    l->values[2] = 9.0f;
    VolumeGrid* v = volume_set_add(set, "velocity", VG_VEC3, 0.05f);
    for (int i = 0; i < 12; i++)
        for (int j = 0; j < 12; j++) {
            float vv[3] = { 0.1f * (float)i, -0.05f * (float)j, 1.0f + 0.01f * (float)(i * j) };
            volume_grid_set(v, i, j, 3, vv);
        }
    VolumeGrid* s = volume_set_add(set, "surface", VG_FLOAT, 0.1f);
    s->grid_class = VG_CLASS_LEVEL_SET;
    s->background[0] = 0.3f;
    for (int i = -12; i <= 12; i++)
        for (int j = -12; j <= 12; j++)
            for (int k = -12; k <= 12; k++) {
                float dist = sqrtf((float)(i * i + j * j + k * k)) * 0.1f - 0.8f;
                if (fabsf(dist) < 0.3f) volume_grid_set(s, i, j, k, &dist);
                else if (dist < 0.0f) { // inside: inactive -background (MASK_AND_NO_INACTIVE_VALS)
                    VolumeLeaf* lf = volume_grid_touch_leaf(s, i, j, k);
                    int o = (i - lf->origin[0]) + 8 * ((j - lf->origin[1]) + 8 * (k - lf->origin[2]));
                    lf->values[o] = -0.3f;
                }
            }
}

static void test_vdb_all(void) {
    printf("-- OpenVDB (vdb.c)\n");
    char path[1024], txt[1024], err[256];
    for (size_t r = 0; r < sizeof VDB_REFS / sizeof *VDB_REFS; r++) {
        snprintf(path, sizeof path, "%s/tests/data/vdb/%s.vdb", TLENDER_SOURCE_DIR, VDB_REFS[r]);
        snprintf(txt, sizeof txt, "%s/tests/data/vdb/%s.txt", TLENDER_SOURCE_DIR, VDB_REFS[r]);
        VdbDump dump;
        CHECK(vdb_dump_read(txt, &dump), "%s: dump do OpenVDB", VDB_REFS[r]);
        VdbInfo info;
        CHECK(vdb_probe(path, &info, err, sizeof err) && info.grid_count == dump.count, "%s: probe (%d grades) %s",
              VDB_REFS[r], info.grid_count, err);
        VolumeGridSet set;
        double t0 = tl_time_seconds();
        bool ok = vdb_read(path, &set, NULL, 0, err, sizeof err);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        CHECK(ok, "%s: leitura (%s)", VDB_REFS[r], err);
        if (ok) {
            double worst = vdb_compare(&set, &dump, VDB_REFS[r]);
            CHECK(worst < 1e-6, "%s: igual ao OpenVDB (%.2f ms, maior diferença %.2g)", VDB_REFS[r], ms, worst);
            // Round trip through the writer: full, half, zip
            for (int variant = 0; variant < 3; variant++) {
                VdbWriteOptions opt = { variant == 1, variant != 0 };
                char out[1024];
                snprintf(out, sizeof out, "vdb_roundtrip_%d.vdb", variant);
                VolumeGridSet back;
                bool wok = vdb_write(out, &set, &opt, err, sizeof err) && vdb_read(out, &back, NULL, 0, err, sizeof err);
                CHECK(wok, "%s: gravar e ler (variante %d) %s", VDB_REFS[r], variant, err);
                if (!wok) continue;
                // half: compare against the half-rounded values (relative 1e-3)
                double w2 = vdb_compare(&back, &dump, "ida e volta");
                CHECK(w2 < (variant == 1 ? 1e-3 : 1e-6), "%s: ida e volta igual (variante %d, %.2g)", VDB_REFS[r], variant, w2);
                volume_set_free(&back);
                remove(out);
            }
            volume_set_free(&set);
        }
        vdb_dump_free(&dump);
    }
    // Only some grids, by name
    snprintf(path, sizeof path, "%s/tests/data/vdb/blender51_smoke_zip_16.vdb", TLENDER_SOURCE_DIR);
    const char* only[] = { "flame", "velocity" };
    VolumeGridSet some;
    CHECK(vdb_read(path, &some, only, 2, err, sizeof err) && some.count == 2 && volume_set_find(&some, "flame") &&
              volume_set_find(&some, "velocity") && !volume_set_find(&some, "density"),
          "só as grades pedidas");
    volume_set_free(&some);

    // The writer's test set: every case of the mask compression
    VolumeGridSet ts;
    vdb_make_test_set(&ts);
    for (int variant = 0; variant < 3; variant++) {
        VdbWriteOptions opt = { variant == 1, variant == 2 };
        VolumeGridSet back;
        bool ok = vdb_write("vdb_test_set.vdb", &ts, &opt, err, sizeof err) && vdb_read("vdb_test_set.vdb", &back, NULL, 0, err, sizeof err);
        CHECK(ok && back.count == ts.count, "conjunto de teste gravado e lido (variante %d) %s", variant, err);
        if (!ok) continue;
        bool same = true;
        float worst = 0.0f;
        for (int gi = 0; gi < ts.count && same; gi++) {
            const VolumeGrid *a = &ts.grids[gi], *b = volume_set_find(&back, a->name);
            if (!b || b->grid_class != a->grid_class) {
                same = false;
                break;
            }
            int nc = volume_grid_components(a);
            for (int i = 0; i < 16; i++) same &= fabsf(a->xform.m[i] - b->xform.m[i]) < 1e-6f;
            for (int l = 0; l < a->leaf_count && same; l++) {
                const VolumeLeaf* la = &a->leaves[l];
                const VolumeLeaf* lb = volume_grid_leaf(b, la->origin[0], la->origin[1], la->origin[2]);
                if (!lb) {
                    same = false;
                    break;
                }
                same &= memcmp(la->active, lb->active, sizeof la->active) == 0;
                for (int v = 0; v < VG_LEAF_VOXELS * nc; v++) {
                    float d = fabsf(la->values[v] - lb->values[v]) / fmaxf(1.0f, fabsf(la->values[v]));
                    worst = fmaxf(worst, d);
                }
            }
        }
        CHECK(same && worst < (variant == 1 ? 1e-3f : 1e-7f), "conjunto de teste igual (variante %d, %.2g)", variant, worst);
        volume_set_free(&back);
    }
    // Damaged files: truncated and with bytes changed, never a crash
    {
        VdbWriteOptions opt = { false, true };
        vdb_write("vdb_test_set.vdb", &ts, &opt, err, sizeof err);
        FILE* f = tl_fopen("vdb_test_set.vdb", "rb");
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t* buf = malloc((size_t)n);
        fread(buf, 1, (size_t)n, f);
        fclose(f);
        int read_ok = 0, tries = 0;
        uint32_t rng = 12345;
        for (int t = 0; t < 120; t++) {
            uint8_t* cp = malloc((size_t)n);
            memcpy(cp, buf, (size_t)n);
            long len = n;
            if (t < 40) {
                len = (long)((double)n * (double)t / 40.0);
            } else {
                for (int b = 0; b < 1 + t % 7; b++) {
                    rng = rng * 1664525u + 1013904223u;
                    cp[(rng >> 8) % (uint32_t)n] ^= (uint8_t)(1 + (rng >> 3) % 255);
                }
            }
            FILE* o = tl_fopen("vdb_damaged.vdb", "wb");
            fwrite(cp, 1, (size_t)len, o);
            fclose(o);
            VolumeGridSet bad;
            if (vdb_read("vdb_damaged.vdb", &bad, NULL, 0, err, sizeof err)) {
                read_ok++;
                volume_set_free(&bad);
            }
            VdbInfo pi;
            vdb_probe("vdb_damaged.vdb", &pi, err, sizeof err);
            tries++;
            free(cp);
        }
        CHECK(tries == 120, "120 arquivos danificados sem falha (%d lidos)", read_ok);
        free(buf);
        remove("vdb_damaged.vdb");
        remove("vdb_test_set.vdb");
    }
    volume_set_free(&ts);
    VdbInfo pi;
    CHECK(!vdb_probe("nao_existe.vdb", &pi, err, sizeof err) && err[0], "arquivo que não existe: erro");
}

static int test_vdb_main(int argc, char** argv) {
    if (argc > 2 && strcmp(argv[1], "vdb-export") == 0) {
        // Tlender's files for Blender to check (tools/vdb_ref.py check)
        io_make_dir(argv[2]);
        VolumeGridSet ts;
        vdb_make_test_set(&ts);
        char err[256];
        const char* names[3] = { "tlender_full", "tlender_half", "tlender_zip" };
        for (int variant = 0; variant < 3; variant++) {
            VdbWriteOptions opt = { variant == 1, variant == 2 };
            char p[1024], t[1024];
            snprintf(p, sizeof p, "%s/%s.vdb", argv[2], names[variant]);
            snprintf(t, sizeof t, "%s/%s.txt", argv[2], names[variant]);
            VolumeGridSet back;
            if (!vdb_write(p, &ts, &opt, err, sizeof err) || !vdb_read(p, &back, NULL, 0, err, sizeof err)) {
                printf("falhou: %s\n", err);
                return 1;
            }
            vdb_write_dump(&back, t, variant == 1);
            volume_set_free(&back);
            printf("%s\n", p);
        }
        // the Blender smoke cache re-written by Tlender
        char src[1024], p[1024], t[1024];
        snprintf(src, sizeof src, "%s/tests/data/vdb/blender51_smoke_zip_16.vdb", TLENDER_SOURCE_DIR);
        VolumeGridSet sm, back;
        if (vdb_read(src, &sm, NULL, 0, err, sizeof err)) {
            VdbWriteOptions opt = { true, true };
            snprintf(p, sizeof p, "%s/tlender_smoke.vdb", argv[2]);
            snprintf(t, sizeof t, "%s/tlender_smoke.txt", argv[2]);
            if (vdb_write(p, &sm, &opt, err, sizeof err) && vdb_read(p, &back, NULL, 0, err, sizeof err)) {
                vdb_write_dump(&back, t, true);
                volume_set_free(&back);
            }
            volume_set_free(&sm);
        }
        volume_set_free(&ts);
        return 0;
    }
    test_vdb_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
