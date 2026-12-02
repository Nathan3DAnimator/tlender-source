// Block F4-4 of the plan, second part (S12 flipbooks for game engines, I33 the texture graph, I34 texture transfer and
// export presets per engine). Included by test_core.c; mode "f4tex" runs every item, "f4tex-s12"... one of them.
//
// S12: a blob of smoke moving at a known velocity (a VDB sequence with its velocity grid) as a flipbook: the vectors
// are that velocity in tiles per frame, the "test engine" (flipbook_sample: what an engine's material does) rebuilds
// the frames left out of a flipbook of every other frame closer with the vectors than by cross-fading, and worse with
// the vectors flipped; the six-way maps are lit on the side of their light; a simulated fire gets its vectors from the
// solver; the files (EXR, .json) are read back the same; importing a flipbook gives a plane playing its frames.
#include "flipbook.h"
#include "imagelib.h"
#include "image_read.h"
#include "texgen.h"
#include "texgraph.h"
#include "textransfer.h"

static const char* const F4T_DIR = "f4tex_tmp";

// CHECK that also prints what passed (the measures go to the notes)
#define F4T_CHECK(cond, ...)                \
    do {                                    \
        bool f4t_ok_ = (cond);              \
        CHECK(f4t_ok_, __VA_ARGS__);        \
        if (f4t_ok_) {                      \
            printf("  ok: ");               \
            printf(__VA_ARGS__);            \
            printf("\n");                   \
        }                                   \
    } while (0)

static void f4t_path(char* out, size_t cap, const char* name) { snprintf(out, cap, "%s/%s", F4T_DIR, name); }

static bool f4t_exists(const char* p) {
    FILE* f = tl_fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}

// A blob of density (gaussian, radius r voxels) at (cx, cy, cz) with a constant velocity grid, voxel h.
static bool f4t_blob_vdb(const char* path, float cx, float cy, float cz, float r, float h, vec3 vel) {
    VolumeGridSet set;
    memset(&set, 0, sizeof set);
    VolumeGrid* d = volume_set_add(&set, "density", VG_FLOAT, h);
    VolumeGrid* v = volume_set_add(&set, "velocity", VG_VEC3, h);
    if (!d || !v) return false;
    d = &set.grids[0];
    int R = (int)ceilf(r * 2.5f);
    for (int k = (int)cz - R; k <= (int)cz + R; k++)
        for (int j = (int)cy - R; j <= (int)cy + R; j++)
            for (int i = (int)cx - R; i <= (int)cx + R; i++) {
                float dx = (float)i - cx, dy = (float)j - cy, dz = (float)k - cz;
                float den = 2.0f * expf(-(dx * dx + dy * dy + dz * dz) / (r * r));
                if (den < 0.01f) continue;
                volume_grid_set(&set.grids[0], i, j, k, &den);
                float vv[3] = { vel.x, vel.y, vel.z };
                volume_grid_set(&set.grids[1], i, j, k, vv);
            }
    VdbWriteOptions wo = { false, true };
    char err[256];
    bool ok = vdb_write(path, &set, &wo, err, sizeof err);
    volume_set_free(&set);
    return ok;
}

// The mean absolute difference (premultiplied RGBA) between a tile of `truth` and what the engine samples from `fb`
// at time t over the tile.
static double f4t_tile_error(const Flipbook* truth, int frame, const Flipbook* fb, float t, bool vectors) {
    int x0, y0;
    flipbook_tile_origin(truth, frame, &x0, &y0);
    double e = 0.0;
    for (int y = 0; y < truth->tile_h; y++)
        for (int x = 0; x < truth->tile_w; x++) {
            const float* c = &truth->color[((size_t)(y0 + y) * truth->w + (size_t)(x0 + x)) * 4];
            float ref[4] = { c[0] * c[3], c[1] * c[3], c[2] * c[3], c[3] };
            float s[4];
            flipbook_sample(fb, ((float)x + 0.5f) / (float)truth->tile_w, 1.0f - ((float)y + 0.5f) / (float)truth->tile_h, t, vectors, s);
            for (int k = 0; k < 4; k++) e += fabs((double)s[k] - (double)ref[k]);
        }
    return e / ((double)truth->tile_w * truth->tile_h * 4.0);
}

// Frames 2, 4, ... of `full` rebuilt from `half` (frames 1, 3, ...): the mean error with vectors and cross-faded.
static void f4t_inbetween(const Flipbook* full, const Flipbook* half, double* with, double* without) {
    *with = *without = 0.0;
    int n = 0;
    for (int f = 1; f + 1 < full->frames; f += 2) {
        float t = (float)(f - 1) / 2.0f + 0.5f;
        *with += f4t_tile_error(full, f, half, t, true);
        *without += f4t_tile_error(full, f, half, t, false);
        n++;
    }
    if (n) *with /= n, *without /= n;
}

// The mean of a channel over the covered texels of a tile's region (x and y in 0..1 of the tile, y down).
static double f4t_region(const Flipbook* fb, const float* img, int frame, int ch, float x0f, float x1f, float y0f, float y1f) {
    int x0, y0;
    flipbook_tile_origin(fb, frame, &x0, &y0);
    double sum = 0.0;
    int n = 0;
    for (int y = (int)(y0f * fb->tile_h); y < (int)(y1f * fb->tile_h); y++)
        for (int x = (int)(x0f * fb->tile_w); x < (int)(x1f * fb->tile_w); x++) {
            size_t o = ((size_t)(y0 + y) * fb->w + (size_t)(x0 + x)) * 4;
            if (fb->color[o + 3] < 0.2f) continue;
            sum += img[o + ch];
            n++;
        }
    return n ? sum / n : 0.0;
}

static double f4t_s12_blob(bool quiet);

// The vectors: mean over the covered texels of every frame.
static void f4t_mean_vector(const Flipbook* fb, double* mx, double* my) {
    double sx = 0, sy = 0;
    long n = 0;
    for (size_t i = 0; i < (size_t)fb->w * fb->h; i++)
        if (fb->color[i * 4 + 3] > 0.05f) {
            sx += fb->motion[i * 4];
            sy += fb->motion[i * 4 + 1];
            n++;
        }
    *mx = n ? sx / n : 0.0, *my = n ? sy / n : 0.0;
}

// The blob scene: 9 frames moving 2 voxels per frame along +X and 1 along +Z (whole voxels: a frame in between is the same blob moved) (voxel 0.1 m, 24 fps). Returns the error
// of the in-betweens with vectors as a percentage of the cross-faded one (the health report's measure).
static double f4t_s12_blob(bool quiet) {
    io_make_dir(F4T_DIR);
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    const float h = 0.1f;
    vec3 vel = v3(2.0f * h * 24.0f, 0.0f, 1.0f * h * 24.0f); // m/s
    char p[512], first[512], err[256] = "";
    bool files = true;
    for (int f = 1; f <= 9; f++) {
        char name[64];
        snprintf(name, sizeof name, "blob_%04d.vdb", f);
        f4t_path(p, sizeof p, name);
        if (f == 1) snprintf(first, sizeof first, "%s", p);
        files &= f4t_blob_vdb(p, 10.0f + 2.0f * (float)(f - 1), 8.0f, 10.0f + (float)(f - 1), 3.0f, h, vel);
    }
    IoImportOptions io;
    IoExportOptions eo;
    io_format_defaults(&g_io_vdb, &io, &eo);
    IoReport rep;
    bool imp = files && vdb_import_file(&s, first, &io, &rep, err, sizeof err);
    if (!quiet) F4T_CHECK(imp && s.object_count == 1 && rep.frames == 9, "S12: sequência do blob (9 quadros com velocidade) importada (%s)", err);
    if (!imp) return -1.0;
    FlipbookOptions o = { 0 };
    o.start = 1, o.end = 9, o.step = 1, o.tile = 64, o.vectors = true, o.sixway = true;
    Flipbook full, half;
    bool ok = flipbook_render(&s, 0, &o, &full, err, sizeof err);
    if (!quiet) F4T_CHECK(ok && full.cols == 3 && full.rows == 3 && full.vector_source == FBV_FILE && full.vector_frames == 9,
                      "S12: flipbook 3 x 3 com vetores da grade velocity do arquivo (%d quadros com velocidade; %s)", full.vector_frames, err);
    if (!ok) return -1.0;
    // the expected vectors: cells per frame / cells of a tile's side
    int bn = full.box_hi[0] - full.box_lo[0] + 1, bz = full.box_hi[2] - full.box_lo[2] + 1;
    double side = (double)(bn > bz ? bn : bz);
    double mx, my;
    f4t_mean_vector(&full, &mx, &my);
    double ex = 2.0 / side, ey = 1.0 / side;
    if (!quiet)
        F4T_CHECK(fabs(mx - ex) < 0.02 * ex && fabs(my - ey) < 0.02 * ey,
              "S12: vetores = a velocidade em tiles por quadro: (%.5f, %.5f), esperado (%.5f, %.5f)", mx, my, ex, ey);
    // every other frame, framed like the full one
    o.step = 2, o.fixed_box = true;
    memcpy(o.box_lo, full.box_lo, sizeof o.box_lo);
    memcpy(o.box_hi, full.box_hi, sizeof o.box_hi);
    ok = flipbook_render(&s, 0, &o, &half, err, sizeof err);
    double with = 0, without = 0, pct = -1.0;
    if (ok) {
        // written and read back: what an engine gets
        f4t_path(p, sizeof p, "blob_meio.exr");
        int nfiles = 0;
        bool wr = flipbook_write(&half, p, &nfiles, err, sizeof err);
        Flipbook back;
        f4t_path(p, sizeof p, "blob_meio.json");
        bool rd = wr && flipbook_read(p, &back, err, sizeof err);
        if (!quiet) {
            F4T_CHECK(wr && nfiles == 5, "S12: gravados color, vetores, six-way A e B e o .json (%d arquivos; %s)", nfiles, err);
            bool same = rd && back.cols == half.cols && back.rows == half.rows && back.frames == half.frames && back.motion &&
                        back.sixway[0] && back.sixway[1] && fabsf(back.fps - 12.0f) < 1e-4f;
            double dc = 0, dm = 0;
            for (size_t i = 0; same && i < (size_t)half.w * half.h * 4; i++) {
                dc = fmax(dc, fabs(back.color[i] - half.color[i]));
                dm = fmax(dm, fabs(back.motion[i] - half.motion[i]));
            }
            F4T_CHECK(same && dc < 2e-3 && dm == 0.0, "S12: lido de volta pelo .json: grade, 12 qps, cor (half, dif. %.1g) e vetores (float, dif. %.1g)", dc, dm);
        }
        f4t_inbetween(&full, rd ? &back : &half, &with, &without);
        pct = without > 0 ? 100.0 * with / without : -1.0;
        if (!quiet)
            F4T_CHECK(rd && with < 0.5 * without, "S12: quadros do meio refeitos pela engine de teste: erro %.5f com vetores x %.5f misturando (%.1f%%)",
                  with, without, pct);
        // the vectors flipped: worse than the right ones
        if (rd && !quiet) {
            for (size_t i = 0; i < (size_t)back.w * back.h; i++) back.motion[i * 4] = -back.motion[i * 4], back.motion[i * 4 + 1] = -back.motion[i * 4 + 1];
            double flipped, cross;
            f4t_inbetween(&full, &back, &flipped, &cross);
            F4T_CHECK(flipped > 2.0 * with, "S12: com os vetores trocados de sinal o erro piora (%.5f x %.5f)", flipped, with);
        }
        if (rd) flipbook_free(&back);
        // six-way: the blob lit on the side of each map (frame 4, the middle)
        if (!quiet) {
            const float* A = full.sixway[0];
            const float* B = full.sixway[1];
            double rr = f4t_region(&full, A, 4, 0, 0.5f, 1.0f, 0, 1), rl = f4t_region(&full, A, 4, 0, 0, 0.5f, 0, 1);
            double lr = f4t_region(&full, B, 4, 0, 0.5f, 1.0f, 0, 1), ll = f4t_region(&full, B, 4, 0, 0, 0.5f, 0, 1);
            double tt = f4t_region(&full, A, 4, 1, 0, 1, 0, 0.5f), tb = f4t_region(&full, A, 4, 1, 0, 1, 0.5f, 1);
            double bt = f4t_region(&full, B, 4, 1, 0, 1, 0, 0.5f), bb = f4t_region(&full, B, 4, 1, 0, 1, 0.5f, 1);
            double back_ = f4t_region(&full, A, 4, 2, 0, 1, 0, 1), front = f4t_region(&full, B, 4, 2, 0, 1, 0, 1);
            F4T_CHECK(rr > rl && ll > lr && tt > tb && bb > bt && front > back_,
                  "S12: six-way: direita %.2f>%.2f, esquerda %.2f>%.2f, cima %.2f>%.2f, baixo %.2f>%.2f, frente %.2f > trás %.2f",
                  rr, rl, ll, lr, tt, tb, bb, bt, front, back_);
            bool alpha = true;
            for (size_t i = 0; i < (size_t)full.w * full.h; i++) alpha &= full.sixway[0][i * 4 + 3] == full.color[i * 4 + 3];
            F4T_CHECK(alpha, "S12: o alfa do six-way A é o do flipbook");
        }
        flipbook_free(&half);
    }
    flipbook_free(&full);
    scene_clear(&s);
    return pct;
}

static void test_f4_s12(void) {
    printf("S12: flipbooks para jogos\n");
    f4t_s12_blob(false);
    char p[512], err[256] = "";
    // a simulated fire: the vectors from the solver (simulated again), the smoke going up
    smoke_sim_force_cpu(true);
    static Scene s;
    scene_init_empty(&s);
    int dom = scene_add_volume_object(&s, VOL_SOURCE_SIM, NULL, v3(0, 0, 1.0f), v3(2, 2, 2));
    VolumeData* v = object_volume(&s, &s.objects[dom]);
    v->smoke.voxel_size = 0.0625f;
    v->smoke.frame_start = 1;
    v->smoke.frame_end = 40;
    v->smoke.noise_strength = 0.0f;
    Object* e = scene_new_object(&s, OBJ_EMPTY, "Emitter", v3(0, 0, 0.3f));
    e->scale = v3(0.2f, 0.2f, 0.2f);
    smoke_object_defaults(&e->smoke);
    e->smoke.emit = true;
    e->smoke.shape = SMOKE_SHAPE_SPHERE;
    e->smoke.fuel = 1.0f;
    e->smoke.density = 0.0f;
    FlipbookOptions o = { 0 };
    o.start = 6, o.end = 22, o.step = 1, o.tile = 48, o.vectors = true;
    Flipbook full, half;
    bool ok = flipbook_render(&s, dom, &o, &full, err, sizeof err);
    F4T_CHECK(ok && full.vector_source == FBV_SIM && full.vector_frames == full.frames && s.frame_current == 1,
          "S12: fogo simulado: vetores do solver em %d de %d quadros, a cena volta ao quadro 1 (%s)", full.vector_frames, full.frames, err);
    if (ok) {
        double mx, my;
        f4t_mean_vector(&full, &mx, &my);
        F4T_CHECK(my > 0.002 && fabs(mx) < 0.5 * my, "S12: o fogo sobe: vetor médio (%.4f, %.4f) tiles por quadro", mx, my);
        o.step = 2, o.fixed_box = true;
        memcpy(o.box_lo, full.box_lo, sizeof o.box_lo);
        memcpy(o.box_hi, full.box_hi, sizeof o.box_hi);
        if (flipbook_render(&s, dom, &o, &half, err, sizeof err)) {
            double with, without;
            f4t_inbetween(&full, &half, &with, &without);
            F4T_CHECK(with < without, "S12: fogo: quadros do meio com vetores %.5f x misturando %.5f (%.1f%%)", with, without,
                  without > 0 ? 100.0 * with / without : 0.0);
            flipbook_free(&half);
        }
        flipbook_free(&full);
    }
    // File > Export > OpenVDB > Flipbook EXR, then File > Import of its .json
    IoImportOptions io;
    IoExportOptions eo;
    io_format_defaults(&g_io_vdb, &io, &eo);
    eo.variant = 4, eo.animation = true, eo.frame_start = 5, eo.frame_end = 12, eo.frame_step = 1;
    IoReport rep;
    f4t_path(p, sizeof p, "fogo.vdb");
    bool ex = vdb_export_file(&s, p, &eo, &rep, err, sizeof err);
    char q[512];
    bool all = ex;
    static const char* const outs[] = { "fogo.exr", "fogo_mv.exr", "fogo_6way_a.exr", "fogo_6way_b.exr", "fogo.json" };
    for (int i = 0; i < 5; i++) {
        f4t_path(q, sizeof q, outs[i]);
        all &= f4t_exists(q);
    }
    F4T_CHECK(all && rep.images == 5 && !rep.warnings[0], "S12: Exportar > OpenVDB > Flipbook EXR grava os 5 arquivos (%s)", err);
    scene_clear(&s);
    smoke_sim_force_cpu(false);
    scene_init_empty(&s);
    f4t_path(p, sizeof p, "fogo.json");
    bool imp = vdb_import_file(&s, p, &io, &rep, err, sizeof err);
    int img = s.image_count > 0 ? 0 : -1;
    bool seq = img >= 0 && s.images[img].source == IMAGE_SOURCE_SEQUENCE && s.images[img].user.frames == 8 && s.images[img].user.cyclic;
    f4t_path(q, sizeof q, "fogo_quadros/fogo_0008.exr");
    const Object* ob = imp && s.object_count == 1 ? &s.objects[0] : NULL;
    int mat = ob ? object_material(ob, 0) : -1;
    F4T_CHECK(ob && ob->type == OBJ_MESH && mat >= 0 && seq && f4t_exists(q) && fabsf(ob->rot.x - 1.5707963f) < 1e-5f,
          "S12: importar o .json dá um plano de pé com material e a sequência de 8 quadros (%s)", err);
    // the material: the image's color into the emission, its alpha into the alpha
    if (mat >= 0) {
        const NodeTree* t = s.materials[mat].tree;
        int links = 0;
        for (int i = 0; i < t->link_count; i++)
            if (t->nodes[t->links[i].from].type == NODE_TEX_IMAGE) links++;
        F4T_CHECK(links == 2, "S12: cor e alfa da imagem ligados ao Principled (%d ligações)", links);
    }
    scene_clear(&s);
    // an atlas without a .json: the grid from its name
    scene_init_empty(&s);
    uint8_t px[8 * 4 * 4 * 2 * 4];
    for (size_t i = 0; i < sizeof px; i++) px[i] = (uint8_t)(i * 7);
    f4t_path(p, sizeof p, "solto_4x2.png");
    png_write_rgba(p, px, 16, 8);
    Flipbook n;
    bool rd = flipbook_read(p, &n, err, sizeof err);
    F4T_CHECK(rd && n.cols == 4 && n.rows == 2 && n.frames == 8 && n.tile_w == 4 && n.tile_h == 4 && !n.motion,
          "S12: atlas sem .json com a grade no nome (solto_4x2.png): 4 x 2 tiles de 4 px (%s)", err);
    if (rd) flipbook_free(&n);
    f4t_path(p, sizeof p, "sem_grade.png");
    png_write_rgba(p, px, 16, 8);
    F4T_CHECK(!flipbook_read(p, &n, err, sizeof err), "S12: atlas sem grade recusado com aviso (%s)", err);
    scene_clear(&s);
}

// --- I33: the texture graph ------------------------------------------------------------------------------------------

static void f4t_set(NodeTree* t, int node, const char* param, float v) {
    int sock = texnode_param_socket(t->nodes[node].type, param);
    if (sock >= 0) t->nodes[node].in[sock][0] = v;
}

static bool f4t_kernel(const char* id, const float* params, const TexImage* src, unsigned seed, int size, TexImage* out) {
    const TexGenDef* d = texgen_find(id);
    TexGenInput in;
    memset(&in, 0, sizeof in);
    MeshMapSet none;
    memset(&none, 0, sizeof none);
    in.width = in.height = size, in.maps = &none, in.src = src, in.seed = seed, in.uv_scale = 1.0f;
    memset(out, 0, sizeof *out);
    char err[128];
    return d && texgen_eval(d, params, &in, out, err, sizeof err);
}

static double f4t_img_diff(const TexImage* a, const TexImage* b) {
    if (!a->data || !b->data || a->width != b->width || a->height != b->height || a->channels != b->channels) return 1e9;
    double d = 0;
    for (size_t i = 0; i < (size_t)a->width * a->height * a->channels; i++) d = fmax(d, fabs(a->data[i] - b->data[i]));
    return d;
}

// A blend as the graph's Blend node makes it (the reference, written apart from texgraph.c's loop)
static void f4t_blend_ref(const TexImage* fg, const TexImage* bg, const TexImage* mask, int mode, float op, TexImage* out) {
    int ch = fg->channels > bg->channels ? fg->channels : bg->channels;
    if (ch == 3) ch = 4;
    teximage_alloc(out, bg->width, bg->height, ch);
    for (size_t i = 0; i < (size_t)bg->width * bg->height; i++) {
        float f[4], b[4];
        for (int k = 0; k < 2; k++) {
            const TexImage* im = k ? bg : fg;
            float* c = k ? b : f;
            const float* p = im->data + i * im->channels;
            if (im->channels == 1) c[0] = c[1] = c[2] = p[0], c[3] = 1;
            else c[0] = p[0], c[1] = p[1], c[2] = p[2], c[3] = im->channels >= 4 ? p[3] : 1;
        }
        float w = op * (mask ? mask->data[i * mask->channels] : 1.0f);
        float* o = out->data + i * ch;
        if (ch == 1) o[0] = b[0] + (texgraph_blend(mode, f[0], b[0]) - b[0]) * w;
        else {
            for (int c = 0; c < 3; c++) o[c] = b[c] + (texgraph_blend(mode, f[c], b[c]) - b[c]) * w;
            o[3] = b[3];
        }
    }
}

static void test_f4_i33(void) {
    printf("I33: grafo de texturas\n");
    io_make_dir(F4T_DIR);
    static Scene s;
    scene_init_empty(&s);
    int gi = texgraph_new(&s, "Parede");
    TexGraph* g = texgraph_at(&s, gi);
    F4T_CHECK(g && texgraph_output_count(g->tree) == 1 && g->tree->node_count == 2, "I33: grafo novo: cor uniforme -> Saída (%d nodes)",
              g ? g->tree->node_count : 0);
    if (!g) return;
    // the 10 nodes: Perlin, bricks, levels, blur, blend (multiply), normal from height, uniform color, blend (copy by a
    // mask), two outputs
    NodeTree* t = g->tree;
    nodetree_init(t);
    int perlin = nodetree_add_node(t, texnode_kernel_type("perlin_noise"), -800, 0);
    int bricks = nodetree_add_node(t, texnode_kernel_type("pattern_bricks"), -800, 300);
    int levels = nodetree_add_node(t, texnode_kernel_type("levels"), -550, 0);
    int blur = nodetree_add_node(t, texnode_kernel_type("blur"), -550, 300);
    int mul = nodetree_add_node(t, TEXG_NODE_BLEND, -300, 150);
    int nrm = nodetree_add_node(t, texnode_kernel_type("normal_from_height"), -50, 300);
    int uni = nodetree_add_node(t, TEXG_NODE_UNIFORM, -300, -200);
    int mix = nodetree_add_node(t, TEXG_NODE_BLEND, -50, 0);
    int out_c = nodetree_add_node(t, TEXG_NODE_OUTPUT, 200, 0);
    int out_n = nodetree_add_node(t, TEXG_NODE_OUTPUT, 200, 300);
    bool made = perlin >= 0 && bricks >= 0 && levels >= 0 && blur >= 0 && mul >= 0 && nrm >= 0 && uni >= 0 && mix >= 0 && out_c >= 0 && out_n >= 0;
    f4t_set(t, perlin, "scale", 6.0f);
    int ps = texnode_param_socket(t->nodes[perlin].type, "seed");
    if (ps >= 0) t->nodes[perlin].in[ps][0] = 3.0f;
    f4t_set(t, levels, "in_low", 0.2f);
    f4t_set(t, levels, "in_high", 0.8f);
    f4t_set(t, blur, "radius", 2.0f);
    t->nodes[mul].in[3][0] = TGBL_MULTIPLY, t->nodes[mul].in[4][0] = 0.8f;
    t->nodes[uni].in[0][0] = 1.0f; // RGBA
    t->nodes[uni].in[1][0] = 0.55f, t->nodes[uni].in[1][1] = 0.30f, t->nodes[uni].in[1][2] = 0.20f, t->nodes[uni].in[1][3] = 1.0f;
    t->nodes[mix].in[3][0] = TGBL_COPY, t->nodes[mix].in[4][0] = 1.0f;
    t->nodes[out_c].in[1][0] = TEXG_USE_BASECOLOR;
    t->nodes[out_n].in[1][0] = TEXG_USE_NORMAL;
    bool linked = made && nodetree_link(t, perlin, 0, levels, 0) && nodetree_link(t, bricks, 0, blur, 0) && nodetree_link(t, levels, 0, mul, 0) &&
                  nodetree_link(t, blur, 0, mul, 1) && nodetree_link(t, mul, 0, nrm, 0) && nodetree_link(t, uni, 0, mix, 0) &&
                  nodetree_link(t, mul, 0, mix, 1) && nodetree_link(t, levels, 0, mix, 2) && nodetree_link(t, mix, 0, out_c, 0) &&
                  nodetree_link(t, nrm, 0, out_n, 0);
    F4T_CHECK(made && linked && t->node_count == 10, "I33: grafo de 10 nodes montado e ligado (%d nodes, %d ligações)", t->node_count, t->link_count);
    // an image never goes into a value (the parameters are fields), nor a value-only socket into an image
    F4T_CHECK(!nodetree_link(t, perlin, 0, out_c, 1) && !nodetree_link(t, perlin, 0, blur, 1), "I33: imagem não liga em parâmetro");
    // the reference: the same kernels called directly
    const int N = 256;
    TexGraphCtx ctx = { N, N, NULL, 10 };
    TexImage r_perlin, r_bricks, r_levels, r_blur, r_mul, r_nrm, r_uni, r_mix;
    float p[4 * 32];
    texgen_params_default(texgen_find("perlin_noise"), p);
    p[texgen_param_index(texgen_find("perlin_noise"), "scale") * 4] = 6.0f;
    bool ok = f4t_kernel("perlin_noise", p, NULL, 10 + 3, N, &r_perlin);
    texgen_params_default(texgen_find("pattern_bricks"), p);
    ok = ok && f4t_kernel("pattern_bricks", p, NULL, 10, N, &r_bricks);
    texgen_params_default(texgen_find("levels"), p);
    p[texgen_param_index(texgen_find("levels"), "in_low") * 4] = 0.2f;
    p[texgen_param_index(texgen_find("levels"), "in_high") * 4] = 0.8f;
    ok = ok && f4t_kernel("levels", p, &r_perlin, 10, N, &r_levels);
    texgen_params_default(texgen_find("blur"), p);
    p[0] = 2.0f;
    ok = ok && f4t_kernel("blur", p, &r_bricks, 10, N, &r_blur);
    memset(&r_mul, 0, sizeof r_mul);
    memset(&r_mix, 0, sizeof r_mix);
    if (ok) f4t_blend_ref(&r_levels, &r_blur, NULL, TGBL_MULTIPLY, 0.8f, &r_mul);
    texgen_params_default(texgen_find("normal_from_height"), p);
    ok = ok && f4t_kernel("normal_from_height", p, &r_mul, 10, N, &r_nrm);
    memset(&r_uni, 0, sizeof r_uni); // teximage_alloc frees what it held
    teximage_alloc(&r_uni, N, N, 4);
    for (int i = 0; i < N * N; i++) r_uni.data[i * 4] = 0.55f, r_uni.data[i * 4 + 1] = 0.30f, r_uni.data[i * 4 + 2] = 0.20f, r_uni.data[i * 4 + 3] = 1.0f;
    if (ok) f4t_blend_ref(&r_uni, &r_mul, &r_levels, TGBL_COPY, 1.0f, &r_mix);
    F4T_CHECK(ok, "I33: referência pelo texgen chamado direto");
    TexImage gc, gn;
    char err[256] = "";
    bool ec = texgraph_eval_node(t, out_c, &ctx, &gc, err, sizeof err);
    bool en = ec && texgraph_eval_node(t, out_n, &ctx, &gn, err, sizeof err);
    double dc = ec ? f4t_img_diff(&gc, &r_mix) : 1e9, dn = en ? f4t_img_diff(&gn, &r_nrm) : 1e9;
    F4T_CHECK(ec && en && dc == 0.0 && dn == 0.0, "I33: as saídas do grafo = o texgen direto (cor %dx%dx%d dif. %g; normal dif. %g; %s)", gc.width,
              gc.height, gc.channels, dc, dn, err);
    // every node at once (the editor's thumbnails) gives the same
    TexImage all[10];
    int made_all = texgraph_eval_all(t, &ctx, all, err, sizeof err);
    double da = made_all == 10 ? fmax(f4t_img_diff(&all[out_c], &r_mix), f4t_img_diff(&all[levels], &r_levels)) : 1e9;
    F4T_CHECK(made_all == 10 && da == 0.0, "I33: todos os nodes de uma vez (miniaturas): %d de 10, iguais", made_all);
    for (int i = 0; i < 10 && made_all; i++) teximage_free(&all[i]);
    // a filter without its image: the reason, not a crash
    nodetree_unlink_input(t, nrm, 0);
    TexImage tmp;
    F4T_CHECK(!texgraph_eval_node(t, out_n, &ctx, &tmp, err, sizeof err) && err[0], "I33: filtro sem imagem avisa (%s)", err);
    nodetree_link(t, mul, 0, nrm, 0);
    // export: PNG 8 bits, EXR float
    char folder[512];
    int files = 0;
    snprintf(folder, sizeof folder, "%s/grafo_png", F4T_DIR);
    bool w1 = texgraph_export(t, "Parede", &ctx, folder, TEXG_FORMAT_PNG8, &files, err, sizeof err);
    char path[700];
    ImageDecoded dec;
    memset(&dec, 0, sizeof dec);
    snprintf(path, sizeof path, "%s/Parede_basecolor.png", folder);
    bool r1 = w1 && files == 2 && image_read_file(path, &dec, err, sizeof err);
    double d8 = 0;
    for (int y = 0; r1 && y < N; y++) // the file's top row is the image's last
        for (int x = 0; x < N; x++)
            for (int c = 0; c < 3; c++)
                d8 = fmax(d8, fabs(dec.rgba8[((size_t)y * N + x) * 4 + c] / 255.0 - fmin(fmax(r_mix.data[((size_t)(N - 1 - y) * N + x) * 4 + c], 0), 1)));
    image_decoded_free(&dec);
    F4T_CHECK(r1 && d8 <= 0.5 / 255.0 + 1e-6, "I33: exportado em PNG 8 bits (2 mapas; cor base igual a menos de meio degrau: %.5f)", d8);
    snprintf(folder, sizeof folder, "%s/grafo_exr", F4T_DIR);
    bool w2 = texgraph_export(t, "Parede", &ctx, folder, TEXG_FORMAT_EXR32, &files, err, sizeof err);
    snprintf(path, sizeof path, "%s/Parede_normal.exr", folder);
    bool r2 = w2 && image_read_file(path, &dec, err, sizeof err) && dec.rgbaf;
    double d32 = 0;
    for (int y = 0; r2 && y < N; y++)
        for (int x = 0; x < N; x++)
            for (int c = 0; c < 3; c++)
                d32 = fmax(d32, fabs(dec.rgbaf[((size_t)y * N + x) * 4 + c] - r_nrm.data[((size_t)(N - 1 - y) * N + x) * r_nrm.channels + c]));
    image_decoded_free(&dec);
    snprintf(path, sizeof path, "%s/Parede_basecolor.exr", folder);
    bool r3 = w2 && image_read_file(path, &dec, err, sizeof err) && dec.rgbaf;
    double dl = 0;
    for (int i = 0; r3 && i < N * N; i++) {
        int y = i / N, x = i % N;
        float v = r_mix.data[((size_t)(N - 1 - y) * N + x) * 4];
        float lin = v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
        dl = fmax(dl, fabs(dec.rgbaf[(size_t)i * 4] - lin));
    }
    image_decoded_free(&dec);
    F4T_CHECK(r2 && r3 && d32 == 0.0 && dl < 1e-6, "I33: exportado em EXR float: normal igual (dif. %g), cor base linearizada (dif. %.2g)", d32, dl);
    // the .tlend and undo keep the graph
    View3D view;
    view3d_init(&view);
    char tp[600];
    snprintf(tp, sizeof tp, "%s/grafo.tlend", F4T_DIR);
    g->size = 512, g->seed = 10, g->format = TEXG_FORMAT_EXR16;
    uint64_t h0 = texgraph_hash(t);
    static Scene s2;
    bool sv = scene_save_file(&s, &view, tp, err, sizeof err);
    bool ld = sv && scene_load_file(&s2, &view, tp, err, sizeof err);
    TexGraph* g2 = ld ? texgraph_at(&s2, 0) : NULL;
    TexImage back;
    bool same = g2 && texgraph_hash(g2->tree) == h0 && g2->size == 512 && g2->seed == 10 && g2->format == TEXG_FORMAT_EXR16 &&
                strcmp(g2->name, "Parede") == 0 && texgraph_eval_node(g2->tree, out_c, &ctx, &back, err, sizeof err);
    double db = same ? f4t_img_diff(&back, &r_mix) : 1e9;
    if (same) teximage_free(&back);
    F4T_CHECK(same && db == 0.0, "I33: o grafo volta igual do .tlend (nome, tamanho, semente, formato, nodes; %s)", err);
    if (ld) scene_clear(&s2);
    void* pk = texgraphs_pack(&s);
    texgraph_new(&s, "Outro");
    texgraphs_unpack(&s, pk);
    texgraphs_pack_free(pk);
    F4T_CHECK(texgraph_count(&s) == 1 && texgraph_hash(texgraph_at(&s, 0)->tree) == h0, "I33: desfazer guarda e devolve os grafos");
    int dup = texgraph_duplicate(&s, 0);
    F4T_CHECK(dup == 1 && strcmp(texgraph_at(&s, 1)->name, "Parede.001") == 0, "I33: duplicar dá Parede.001");
    // every kernel of texgen is a node type
    int kinds = 0;
    for (int i = 0; i < texgen_count(); i++) kinds += texnode_kernel_type(texgen_def(i)->id) >= 0 && node_def(texnode_kernel_type(texgen_def(i)->id)) != NULL;
    F4T_CHECK(kinds == texgen_count(), "I33: os %d kernels do texgen viraram nodes (%d)", texgen_count(), kinds);
    teximage_free(&gc);
    teximage_free(&gn);
    TexImage* frees[] = { &r_perlin, &r_bricks, &r_levels, &r_blur, &r_mul, &r_nrm, &r_uni, &r_mix };
    for (int i = 0; i < 8; i++) teximage_free(frees[i]);
    scene_clear(&s);
}

// --- I34: texture transfer between UV maps, the paintable cage, Auto Rebake, export presets per engine ------------------

// A smooth color of the surface (what was painted), from the 3D position.
static void f4t_paint(vec3 p, float out[3]) {
    out[0] = 0.5f + 0.4f * sinf(2.1f * p.x + 0.3f) * cosf(1.7f * p.y);
    out[1] = 0.5f + 0.4f * sinf(1.3f * p.z + 1.1f * p.x);
    out[2] = 0.5f + 0.3f * cosf(2.5f * p.y - p.z);
}

// The painted color rasterized in a layout (texel centers inside the triangles), the rest 0; cov per texel.
static void f4t_bake_paint(const Mesh* m, const float (*uv)[2], int w, int h, float* img, uint8_t* cov) {
    memset(img, 0, sizeof(float) * 4 * (size_t)w * h);
    memset(cov, 0, (size_t)w * h);
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t fs = m->face_start[f], n = m->face_size[f];
        for (uint32_t k = 1; k + 1 < n; k++) {
            uint32_t c[3] = { fs, fs + k, fs + k + 1 };
            float px[3], py[3];
            for (int i = 0; i < 3; i++) px[i] = uv[c[i]][0] * w, py[i] = uv[c[i]][1] * h;
            float d = (px[1] - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (py[1] - py[0]);
            if (fabsf(d) < 1e-12f) continue;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    float cx = x + 0.5f, cy = y + 0.5f;
                    float b1 = ((cx - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (cy - py[0])) / d;
                    float b2 = ((px[1] - px[0]) * (cy - py[0]) - (cx - px[0]) * (py[1] - py[0])) / d, b0 = 1 - b1 - b2;
                    if (b0 < -1e-5f || b1 < -1e-5f || b2 < -1e-5f) continue;
                    vec3 p = v3_add(v3_add(v3_scale(m->co[m->loops[c[0]]], b0), v3_scale(m->co[m->loops[c[1]]], b1)),
                                    v3_scale(m->co[m->loops[c[2]]], b2));
                    float col[3];
                    f4t_paint(p, col);
                    float* o = &img[((size_t)y * w + x) * 4];
                    o[0] = col[0], o[1] = col[1], o[2] = col[2], o[3] = 1.0f;
                    cov[(size_t)y * w + x] = 1;
                }
        }
    }
}

// Another layout: every face its own island in a grid, turned by the face's index (all the old seams move).
static float (*f4t_grid_layout(const Mesh* m))[2] {
    float (*uv)[2] = calloc(m->loop_count, sizeof *uv);
    int g = (int)ceilf(sqrtf((float)m->face_count));
    float cell = 1.0f / (float)g, margin = cell * 0.12f;
    for (uint32_t f = 0; uv && f < m->face_count; f++) {
        float x0 = (float)(f % (uint32_t)g) * cell + margin, y0 = (float)(f / (uint32_t)g) * cell + margin, sz = cell - 2 * margin;
        float sq[4][2] = { { x0, y0 }, { x0 + sz, y0 }, { x0 + sz, y0 + sz }, { x0, y0 + sz } };
        uint32_t n = m->face_size[f];
        for (uint32_t k = 0; k < n && k < 4; k++) {
            int q = (int)((k + f) % (n < 4 ? n : 4));
            if (n == 3) q = (int)((k + f) % 3); // a triangle: three corners of the square
            uv[m->face_start[f] + k][0] = sq[q][0], uv[m->face_start[f] + k][1] = sq[q][1];
        }
    }
    return uv;
}

static void f4t_bilinear(const float* img, int w, int h, float u, float v, float out[3]) {
    float x = fminf(fmaxf(u * w - 0.5f, 0.0f), w - 1.0f), y = fminf(fmaxf(v * h - 0.5f, 0.0f), h - 1.0f);
    int ix = (int)x, iy = (int)y, jx = ix + 1 < w ? ix + 1 : ix, jy = iy + 1 < h ? iy + 1 : iy;
    float fx = x - ix, fy = y - iy;
    for (int k = 0; k < 3; k++)
        out[k] = (img[((size_t)iy * w + ix) * 4 + k] * (1 - fx) + img[((size_t)iy * w + jx) * 4 + k] * fx) * (1 - fy) +
                 (img[((size_t)jy * w + ix) * 4 + k] * (1 - fx) + img[((size_t)jy * w + jx) * 4 + k] * fx) * fy;
}

// The image read on the surface: the worst difference from the painted color over points inside every triangle, and the
// worst jump across the layout's seams (the same edge point read from the faces on both sides).
static void f4t_surface_error(const Mesh* m, const float (*uv)[2], const float* img, int w, int h, double* worst, double* mean,
                              double* seam) {
    *worst = *mean = *seam = 0;
    long n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t fs = m->face_start[f], fn = m->face_size[f];
        for (uint32_t k = 1; k + 1 < fn; k++) {
            uint32_t c[3] = { fs, fs + k, fs + k + 1 };
            for (int s1 = 1; s1 < 6; s1++)
                for (int s2 = 1; s1 + s2 < 6; s2++) {
                    float b1 = s1 / 6.0f, b2 = s2 / 6.0f, b0 = 1 - b1 - b2;
                    vec3 p = v3_add(v3_add(v3_scale(m->co[m->loops[c[0]]], b0), v3_scale(m->co[m->loops[c[1]]], b1)),
                                    v3_scale(m->co[m->loops[c[2]]], b2));
                    float e[3], got[3];
                    f4t_paint(p, e);
                    f4t_bilinear(img, w, h, uv[c[0]][0] * b0 + uv[c[1]][0] * b1 + uv[c[2]][0] * b2,
                                 uv[c[0]][1] * b0 + uv[c[1]][1] * b1 + uv[c[2]][1] * b2, got);
                    for (int q = 0; q < 3; q++) {
                        double d = fabs(got[q] - e[q]);
                        *worst = fmax(*worst, d);
                        *mean += d;
                        n++;
                    }
                }
        }
    }
    *mean /= n ? n : 1;
    // seams: every edge shared by two faces whose UVs there differ
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            uint32_t la = m->face_start[f] + k, lb = m->face_start[f] + (k + 1) % m->face_size[f];
            uint32_t va = m->loops[la], vb = m->loops[lb];
            for (uint32_t g = f + 1; g < m->face_count; g++)
                for (uint32_t q = 0; q < m->face_size[g]; q++) {
                    uint32_t ma = m->face_start[g] + q, mb = m->face_start[g] + (q + 1) % m->face_size[g];
                    if (!(m->loops[ma] == vb && m->loops[mb] == va)) continue;
                    if (fabsf(uv[la][0] - uv[mb][0]) + fabsf(uv[la][1] - uv[mb][1]) < 1e-6f) continue; // not a seam
                    for (int t = 1; t < 10; t++) {
                        float a = t / 10.0f, c1[3], c2[3];
                        f4t_bilinear(img, w, h, uv[la][0] + (uv[lb][0] - uv[la][0]) * a, uv[la][1] + (uv[lb][1] - uv[la][1]) * a, c1);
                        f4t_bilinear(img, w, h, uv[mb][0] + (uv[ma][0] - uv[mb][0]) * a, uv[mb][1] + (uv[ma][1] - uv[mb][1]) * a, c2);
                        for (int z = 0; z < 3; z++) *seam = fmax(*seam, fabs(c1[z] - c2[z]));
                    }
                }
        }
}

// The texture's own step: the biggest difference between two neighboring texels inside the islands (a seam no bigger
// than this does not show: it is what moving one texel does anywhere).
static double f4t_texel_step(const float* img, const uint8_t* cov, int w, int h) {
    double d = 0;
    for (int y = 0; y + 1 < h; y++)
        for (int x = 0; x + 1 < w; x++) {
            size_t i = (size_t)y * w + x;
            if (!cov[i]) continue;
            for (int k = 0; k < 2; k++) {
                size_t j = k ? i + 1 : i + (size_t)w;
                if (!cov[j]) continue;
                for (int c = 0; c < 3; c++) d = fmax(d, fabs(img[i * 4 + c] - img[j * 4 + c]));
            }
        }
    return d;
}

static void test_f4_i34(void) {
    printf("I34: transferência entre UVs, gaiola pintável, Auto Rebake, predefinições por engine\n");
    static Scene s;
    scene_init_empty(&s);
    int sph = scene_add_uv_sphere(&s, 24, 12, 1.0f, v3(0, 0, 0));
    Mesh* m = sph >= 0 ? &s.meshes[s.objects[sph].mesh] : NULL;
    const int W = 512;
    float* src = malloc(sizeof(float) * 4 * W * W);
    float* dst = malloc(sizeof(float) * 4 * W * W);
    float* raw = malloc(sizeof(float) * 4 * W * W);
    uint8_t* cov = malloc((size_t)W * W);
    float (*uvb)[2] = m ? f4t_grid_layout(m) : NULL;
    bool ready = m && m->uv && src && dst && raw && cov && uvb;
    if (ready) {
        f4t_bake_paint(m, (const float (*)[2])m->uv, W, W, src, cov);
        double sw, sm, ss;
        f4t_surface_error(m, (const float (*)[2])m->uv, src, W, W, &sw, &sm, &ss);
        // the source as painted (no spread): its own seams
        texexport_dilate(src, W, W, 4, cov, -1);
        double sw2, sm2, ss2;
        f4t_surface_error(m, (const float (*)[2])m->uv, src, W, W, &sw2, &sm2, &ss2);
        f4t_bake_paint(m, (const float (*)[2])m->uv, W, W, src, cov); // back to the painted texels only
        double step = f4t_texel_step(src, cov, W, W);
        bool ok = textransfer_image(m, -1, (const float (*)[2])m->uv, (const float (*)[2])uvb, src, W, W, 4, dst, W, W, -1);
        double tw, tm, ts;
        f4t_surface_error(m, (const float (*)[2])uvb, dst, W, W, &tw, &tm, &ts);
        bool ok2 = textransfer_image(m, -1, (const float (*)[2])m->uv, (const float (*)[2])uvb, src, W, W, 4, raw, W, W, 0);
        double rw, rm, rs;
        f4t_surface_error(m, (const float (*)[2])uvb, raw, W, W, &rw, &rm, &rs);
        printf("  esfera 24x12, %d px, UV de origem (%u faces) -> uma ilha por face em grade:\n", W, m->face_count);
        printf("    origem pintada: pior %.4f, média %.5f, costura %.4f (com as ilhas espalhadas: %.4f)\n", sw, sm, ss, ss2);
        printf("    transferida: pior %.4f, média %.5f, costura %.4f; sem espalhar no destino: costura %.4f; passo entre texels %.4f\n",
               tw, tm, ts, rs, step);
        F4T_CHECK(ok && ok2 && ts <= step && ts <= ss2 * 1.25 + 1e-4 && tm < 3.0 * sm2 + 1e-3,
                  "I34: textura passada de um UV a outro sem costura visível (salto na costura %.4f: menor que o passo entre texels %.4f e "
                  "do tamanho do da própria origem %.4f; erro médio %.5f)",
                  ts, step, ss2, tm);
        F4T_CHECK(rs > 10.0 * ts, "I34: sem espalhar além das ilhas a costura aparece (%.4f x %.4f)", rs, ts);
    } else F4T_CHECK(false, "I34: esfera com UV para a transferência");
    free(src);
    free(dst);
    free(raw);
    free(cov);
    free(uvb);
    scene_clear(&s);

    // the project: a painted layer moved to another UV map of the cube, which becomes the mesh's; again: back
    int obj;
    TexProject* p = tt_cube_project(&s, 256, &obj);
    if (p) {
        TexSet* t = &p->sets[0];
        TexPaintData* d = texpaint_data(&s);
        int li = texset_add_layer(d, t, TLT_PAINT, "Pintura");
        TexPlane* bc = texlayer_paint_plane(&t->layers[li], t, false, -1, TCH_BASE_COLOR);
        Mesh* cm = &s.meshes[s.objects[obj].mesh];
        const int R = 256;
        float* img = malloc(sizeof(float) * 4 * R * R);
        float* back = malloc(sizeof(float) * 4 * R * R);
        uint8_t* cv = malloc((size_t)R * R);
        float (*grid)[2] = f4t_grid_layout(cm);
        float (*orig)[2] = malloc(sizeof *orig * cm->loop_count);
        bool ok = bc && img && back && cv && grid && orig;
        if (ok) {
            memcpy(orig, cm->uv, sizeof *orig * cm->loop_count);
            f4t_bake_paint(cm, (const float (*)[2])cm->uv, R, R, img, cv);
            for (int i = 0; i < R * R; i++)
                if (cv[i]) texplane_store(bc, 0, i % R, i / R, &img[(size_t)i * 4]);
            float* a = mesh_attr_ensure(cm, "UVNovo", MESH_ATTR_CORNER, 2, false);
            if (a) memcpy(a, grid, sizeof *grid * cm->loop_count);
            mesh_attr_changed(cm, "UVNovo");
            int planes = 0;
            char err[256] = "";
            bool tr = a && textransfer_project(&s, obj, p, "UVNovo", &planes, err, sizeof err);
            const MeshAttr* at = mesh_attr_find(cm, "UVNovo");
            bool swapped = tr && memcmp(cm->uv, grid, sizeof *grid * cm->loop_count) == 0 && at &&
                           memcmp(at->data, orig, sizeof *orig * cm->loop_count) == 0;
            double w = 9, mn = 9, sm = 9;
            if (tr) {
                texplane_read_dense(bc, 0, back);
                f4t_surface_error(cm, (const float (*)[2])cm->uv, back, R, R, &w, &mn, &sm);
            }
            F4T_CHECK(tr && planes == 1 && swapped && !t->maps, "I34: Transferir para outro mapa UV: %d plano, o UV novo virou o da malha e o antigo foi para o atributo (%s)",
                      planes, err);
            textransfer_coverage(cm, (const float (*)[2])cm->uv, -1, R, R, cv); // the new layout: islands apart, one per face
            double cstep = tr ? f4t_texel_step(back, cv, R, R) : 0;
            f4t_bake_paint(cm, (const float (*)[2])orig, R, R, img, cv); // the old layout's coverage again (the round trip)
            F4T_CHECK(tr && mn < 0.01 && sm <= cstep, "I34: a pintura no UV novo do cubo: erro médio %.5f, pior %.4f, costura %.4f (passo entre texels %.4f)",
                      mn, w, sm, cstep);
            bool tr2 = textransfer_project(&s, obj, p, "UVNovo", &planes, err, sizeof err);
            double rt = 0;
            int n = 0;
            if (tr2) {
                texplane_read_dense(bc, 0, back);
                for (int i = 0; i < R * R; i++)
                    if (cv[i])
                        for (int k = 0; k < 3; k++) rt += fabs(back[(size_t)i * 4 + k] - img[(size_t)i * 4 + k]), n++;
            }
            F4T_CHECK(tr2 && memcmp(cm->uv, orig, sizeof *orig * cm->loop_count) == 0 && rt / (n ? n : 1) < 0.01,
                      "I34: de novo volta ao UV de antes, pintura com erro médio %.5f na ida e volta", rt / (n ? n : 1));
            char e2[128];
            F4T_CHECK(!textransfer_project(&s, obj, p, "naoexiste", &planes, e2, sizeof e2), "I34: UV que não existe recusado (%s)", e2);
        }
        free(img);
        free(back);
        free(cv);
        free(grid);
        free(orig);
    }
    scene_clear(&s);

    // the paintable cage: the high poly 0,15 m above a low plane of 2 m (rays reach 0,028 m): only where the cage group
    // has weight (x < 1) the rays reach it
    empty_scene(&s);
    int lo = mm_grid(&s, "Low", 8, 0.0f, 2.0f, NULL, NULL);
    int hi = mm_grid(&s, "High", 8, -0.1f, 2.2f, NULL, NULL);
    if (lo >= 0 && hi >= 0) {
        s.objects[hi].loc.z = 0.15f;
        scene_update_world(&s);
        Mesh* lm = &s.meshes[s.objects[lo].mesh];
        int g = mesh_vgroup_add(lm, "Gaiola");
        for (uint32_t v = 0; g >= 0 && v < lm->vert_count; v++) lm->vgroups[g].w[v] = lm->co[v].x < 0.99f ? 1.0f : 0.0f;
        MeshMapSettings set;
        meshmaps_settings_default(&set);
        set.width = set.height = 64;
        set.high_objects[0] = hi;
        set.high_count = 1;
        set.map_mask = 1u << MESHMAP_HEIGHT;
        float frac[2][2] = { { 0, 0 }, { 0, 0 } }; // [with cage][left, right]
        for (int with = 0; with < 2; with++) {
            if (with) snprintf(set.cage_group, sizeof set.cage_group, "Gaiola"), set.cage_reach = 8.0f;
            MeshMapSet maps = { 0 };
            char err[256] = "";
            if (!meshmaps_bake(&s, lo, &set, &maps, 0, err, sizeof err)) continue;
            int n[2] = { 0, 0 };
            for (int y = 4; y < 60; y++)
                for (int x = 4; x < 60; x++) {
                    if (x >= 23 && x < 33) continue; // the weights' ramp between x 0,75 and 1 (texels 24 to 32)
                    int side = x < 32 ? 0 : 1;
                    frac[with][side] += *mm_px(&maps.map[MESHMAP_HEIGHT], x, y) > 0.75f;
                    n[side]++;
                }
            for (int k = 0; k < 2; k++) frac[with][k] /= n[k] ? n[k] : 1;
            meshmaps_free(&maps);
        }
        F4T_CHECK(frac[0][0] == 0 && frac[0][1] == 0 && frac[1][0] == 1 && frac[1][1] == 0,
                  "I34: gaiola pintada: sem ela 0%% dos raios acham o high; com ela %.0f%% onde foi pintada e %.0f%% fora", frac[1][0] * 100,
                  frac[1][1] * 100);
    }
    scene_clear(&s);

    // the export presets: Unreal's ORM and the Rivora Engine's map, texel by texel against the channels
    p = tt_cube_project(&s, 128, &obj);
    if (p) {
        TexSet* t = &p->sets[0];
        texset_channel_add(t, TCH_AO, -1);
        TexFill* f = &t->layers[0].content[0].fill;
        const char* gens[3] = { "perlin_noise", "pattern_checker", "clouds" };
        int chans[3] = { TCH_ROUGHNESS, TCH_METALLIC, TCH_AO };
        for (int k = 0; k < 3; k++) {
            f->src[chans[k]].kind = TSRC_PROCEDURAL;
            snprintf(f->src[chans[k]].gen, sizeof f->src[chans[k]].gen, "%s", gens[k]);
            texgen_params_default(texgen_find(gens[k]), &f->src[chans[k]].params[0][0]);
        }
        texlayer_touch(&t->layers[0]);
        const TexExportPreset* ue = texexport_preset_find("unreal_packed");
        const TexExportPreset* re = texexport_preset_find("realengine");
        float *orm = NULL, *nrm = NULL;
        int w = 0, h = 0;
        bool e1 = ue && texexport_map_image(&s, p, t, 0, &ue->maps[1], 0, 0, &orm, &w, &h);
        bool e2 = re && texexport_map_image(&s, p, t, 0, &re->maps[1], 0, 0, &nrm, &w, &h);
        const TexPlane* rough = texcomp_channel(&s, p, t, TCH_ROUGHNESS);
        const TexPlane* metal = texcomp_channel(&s, p, t, TCH_METALLIC);
        const TexPlane* ao = texcomp_channel(&s, p, t, TCH_AO);
        const TexPlane* nf = texcomp_normal_final(&s, p, t);
        TexPosMap* pm = texcomp_posmap(&s, p, t);
        double d_ue = 0, d_re = 0, var[3] = { 0, 0, 0 };
        int checked = 0;
        for (int y = 0; e1 && e2 && pm && y < h; y++)
            for (int x = 0; x < w; x++) {
                if (!texposmap_point(pm, 0, x, y, NULL, NULL)) continue;
                float r[4], mt[4], a[4], n[4];
                texplane_fetch(rough, 0, x, y, r);
                texplane_fetch(metal, 0, x, y, mt);
                texplane_fetch(ao, 0, x, y, a);
                texplane_fetch(nf, 0, x, y, n);
                const float* o = &orm[((size_t)y * w + x) * 3];
                const float* q = &nrm[((size_t)y * w + x) * 4];
                d_ue = fmax(d_ue, fmax(fabs(o[0] - a[0]), fmax(fabs(o[1] - r[0]), fabs(o[2] - mt[0]))));
                d_re = fmax(d_re, fmax(fmax(fabs(q[0] - n[0]), fabs(q[1] - n[1])), fmax(fabs(q[2] - r[0]), fabs(q[3] - mt[0]))));
                var[0] += fabs(r[0] - 0.5), var[1] += fabs(mt[0] - 0.5), var[2] += fabs(a[0] - 1.0);
                checked++;
            }
        F4T_CHECK(checked > 1000 && var[0] > 1 && var[1] > 1 && var[2] > 1 && d_ue < 1e-6,
                  "I34: predefinição Unreal: ORM = oclusão, rugosidade, metálico em %d texels (dif. %.2g)", checked, d_ue);
        F4T_CHECK(checked > 1000 && d_re < 1e-6 && re && re->count == 3,
                  "I34: predefinição Rivora Engine: normal XY, rugosidade e metálico num RGBA, como o bake da engine (dif. %.2g)", d_re);
        bool all = texexport_preset_find("unity_hdrp") && texexport_preset_find("unity_urp") && texexport_preset_find("gltf") && ue && re;
        F4T_CHECK(all, "I34: predefinições Unreal, Unity (HDRP, URP), Rivora Engine e glTF");
        free(orm);
        free(nrm);
    }
    scene_clear(&s);
}

// The I33 wall (10 nodes: Perlin, bricks, levels, blur, multiply, normal from height, uniform, blend by a mask, two
// outputs) into t; the output nodes in *oc / *on. Also the live images' benchmark.
static bool f4t_build_wall(NodeTree* t, int* oc, int* on) {
    nodetree_init(t);
    int perlin = nodetree_add_node(t, texnode_kernel_type("perlin_noise"), -800, 0);
    int bricks = nodetree_add_node(t, texnode_kernel_type("pattern_bricks"), -800, 300);
    int levels = nodetree_add_node(t, texnode_kernel_type("levels"), -550, 0);
    int blur = nodetree_add_node(t, texnode_kernel_type("blur"), -550, 300);
    int mul = nodetree_add_node(t, TEXG_NODE_BLEND, -300, 150);
    int nrm = nodetree_add_node(t, texnode_kernel_type("normal_from_height"), -50, 300);
    int uni = nodetree_add_node(t, TEXG_NODE_UNIFORM, -300, -200);
    int mix = nodetree_add_node(t, TEXG_NODE_BLEND, -50, 0);
    int out_c = nodetree_add_node(t, TEXG_NODE_OUTPUT, 200, 0);
    int out_n = nodetree_add_node(t, TEXG_NODE_OUTPUT, 200, 300);
    if (perlin < 0 || bricks < 0 || levels < 0 || blur < 0 || mul < 0 || nrm < 0 || uni < 0 || mix < 0 || out_c < 0 || out_n < 0) return false;
    f4t_set(t, perlin, "scale", 6.0f);
    f4t_set(t, levels, "in_low", 0.2f);
    f4t_set(t, levels, "in_high", 0.8f);
    f4t_set(t, blur, "radius", 2.0f);
    t->nodes[mul].in[3][0] = TGBL_MULTIPLY, t->nodes[mul].in[4][0] = 0.8f;
    t->nodes[uni].in[0][0] = 1.0f;
    t->nodes[uni].in[1][0] = 0.55f, t->nodes[uni].in[1][1] = 0.30f, t->nodes[uni].in[1][2] = 0.20f, t->nodes[uni].in[1][3] = 1.0f;
    t->nodes[mix].in[3][0] = TGBL_COPY, t->nodes[mix].in[4][0] = 1.0f;
    t->nodes[out_c].in[1][0] = TEXG_USE_BASECOLOR;
    t->nodes[out_n].in[1][0] = TEXG_USE_NORMAL;
    *oc = out_c, *on = out_n;
    return nodetree_link(t, perlin, 0, levels, 0) && nodetree_link(t, bricks, 0, blur, 0) && nodetree_link(t, levels, 0, mul, 0) &&
           nodetree_link(t, blur, 0, mul, 1) && nodetree_link(t, mul, 0, nrm, 0) && nodetree_link(t, uni, 0, mix, 0) &&
           nodetree_link(t, mul, 0, mix, 1) && nodetree_link(t, levels, 0, mix, 2) && nodetree_link(t, mix, 0, out_c, 0) &&
           nodetree_link(t, nrm, 0, out_n, 0);
}

// tlender_tests bench-texgraph [tamanho...]: the wall evaluated whole (every node once), per size
static int bench_texgraph(int argc, char** argv) {
    static NodeTree t;
    int oc, on;
    if (!f4t_build_wall(&t, &oc, &on)) return 1;
    int sizes[8] = { 1024, 2048, 4096, 8192 }, ns = 4;
    if (argc > 2) {
        ns = 0;
        for (int i = 2; i < argc && ns < 8; i++) sizes[ns++] = atoi(argv[i]);
    }
    for (int k = 0; k < ns; k++) {
        TexGraphCtx ctx = { sizes[k], sizes[k], NULL, 0 };
        TexImage* imgs = calloc((size_t)t.node_count, sizeof *imgs);
        char err[256] = "";
        double t0 = tl_time_seconds();
        int made = texgraph_eval_all(&t, &ctx, imgs, err, sizeof err);
        double dt = tl_time_seconds() - t0;
        printf("bench-texgraph: %d x %d, %d nodes: %.1f ms (%s)\n", sizes[k], sizes[k], made, dt * 1000.0, err);
        for (int i = 0; i < t.node_count; i++) teximage_free(&imgs[i]);
        free(imgs);
    }
    return 0;
}

// A Texture Graph output used live by an Image Texture node ("texgraph:<graph>/<output>"), animated by keys and by a
// `frame` driver, renamed, saved in the .tlend (texgraph.h, live images)
static float f4t_live_red(const char* key) {
    const TlImage* im = image_cache_get(key);
    return im && im->texels ? (float)(im->texels[0] & 0xFF) / 255.0f : -1.0f;
}

static void test_f4_live(void) {
    printf("I33: saída do grafo ao vivo no material e animada\n");
    static Scene s;
    scene_init_empty(&s);
    texgraph_live_install(&s);
    int gi = texgraph_new(&s, "Parede");
    TexGraph* g = texgraph_at(&s, gi);
    if (!g) {
        CHECK(false, "live: grafo criado");
        return;
    }
    g->size = 32;
    NodeTree* t = g->tree; // Cor uniforme (0) -> Saída (1), Cor base
    t->nodes[0].in[0][0] = 1.0f; // RGBA
    t->nodes[0].in[1][0] = 0.2f, t->nodes[0].in[1][1] = 0.4f, t->nodes[0].in[1][2] = 0.6f, t->nodes[0].in[1][3] = 1.0f;
    char id[64], key[TL_IMAGE_PATH_LEN];
    texgraph_output_id(t, 1, id, sizeof id);
    texgraph_image_key(g->name, id, key, sizeof key);
    F4T_CHECK(strcmp(key, "texgraph:Parede/basecolor") == 0 && texgraph_key_usage(&s, key) == TEXG_USE_BASECOLOR,
              "live: chave da saída %s", key);
    // the material's Image Texture node reads it
    int mi = scene_add_material(&s, "Mat");
    NodeTree* mt = mi >= 0 ? s.materials[mi].tree : NULL;
    int tn = mt ? nodetree_add_node(mt, NODE_TEX_IMAGE, -300, 0) : -1;
    if (tn >= 0) snprintf(mt->nodes[tn].image, sizeof mt->nodes[tn].image, "%s", key);
    imagelib_sync(&s);
    const TlImage* im = image_cache_get(key);
    F4T_CHECK(tn >= 0 && im && im->texels && im->width == 32 && im->height == 32 && imagelib_find(&s, key) >= 0,
              "live: o node Image Texture lê a saída sem exportar (%dx%d)", im ? im->width : 0, im ? im->height : 0);
    F4T_CHECK(fabsf(f4t_live_red(key) - 0.2f) < 1.0f / 255.0f + 1e-6f, "live: pixel igual ao grafo (R %.3f)", f4t_live_red(key));
    // 16 bits: a value 8 bits can't hold (0.5003: 8 bits give 0.502), in the cache and through the renderers' lookup
    t->nodes[0].in[1][1] = 0.5003f;
    image_cache_reload(key);
    im = image_cache_get(key);
    int kfmt = -1;
    const uint32_t* kt = im ? image_kernel_texels(im, IMAGE_TEXELS_ASSOCIATED, &kfmt) : NULL;
    float g16 = kt && kfmt == 2 ? (float)(kt[0] >> 16) / 65535.0f : -1.0f;
    F4T_CHECK(kfmt == 2 && fabsf(g16 - 0.5003f) < 2e-5f && image_kernel_words(im) == (size_t)32 * 32 * 2,
              "live: 16 bits nos texels dos renderizadores (formato %d, verde %.5f)", kfmt, g16);
    int ii = imagelib_find(&s, key);
    if (ii >= 0) imagelib_set_colorspace(&s, ii, IMAGE_COLORSPACE_NONCOLOR);
    float rgb[3] = { -1, -1, -1 };
    RenderShaderEval* ev = tn >= 0 ? render_shader_eval_new(mt, RSE_PREVIEW, tn, 0, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1)) : NULL;
    if (ev) {
        render_shader_eval_shade(ev, v3(0, 0, 0), v3(0, 0, 1), v3(0, 0, 1), 0.5f, 0.5f, rgb);
        render_shader_eval_free(ev);
    }
    F4T_CHECK(fabsf(rgb[1] - 0.5003f) < 1e-4f, "live: o render lê o verde em 16 bits (%.5f; em 8 bits seria 0.50196)", rgb[1]);
    t->nodes[0].in[1][1] = 0.4f;
    int rev0 = im ? im->revision : 0;
    texgraph_live_refresh(&s); // first call: takes the hash
    rev0 = image_cache_get(key)->revision;
    F4T_CHECK(texgraph_live_refresh(&s) == 0 && image_cache_get(key)->revision == rev0, "live: grafo parado não refaz a imagem");
    // an edit shows at once
    t->nodes[0].in[1][0] = 0.8f;
    texgraph_live_refresh(&s);
    F4T_CHECK(image_cache_get(key)->revision != rev0 && fabsf(f4t_live_red(key) - 0.8f) < 1.0f / 255.0f + 1e-6f,
              "live: editar o grafo refaz a imagem do material (R %.3f)", f4t_live_red(key));
    // keys on the color: an animated texture
    AnimPropAt at;
    bool found = animprop_find(&s, -1, &t->nodes[0].in[1][0], 0, &at);
    F4T_CHECK(found && at.owner == TL_OWNER_SCENE && strstr(at.path, "tex_graphs[\"Parede\"].node_tree.nodes[") == at.path && at.count == 4,
              "live: o valor do node do grafo é animável (%s)", found ? at.path : "-");
    t->nodes[0].in[1][0] = 0.1f;
    animprop_key(&s, TL_OWNER_SCENE, at.path, at.count, 0, 1.0f, s.layer_active);
    t->nodes[0].in[1][0] = 0.9f;
    animprop_key(&s, TL_OWNER_SCENE, at.path, at.count, 0, 11.0f, s.layer_active);
    float reds[3];
    int frames[3] = { 1, 6, 11 };
    for (int k = 0; k < 3; k++) {
        s.frame_current = frames[k];
        anim_evaluate_scene(&s, (float)frames[k]);
        texgraph_live_refresh(&s);
        reds[k] = f4t_live_red(key);
    }
    F4T_CHECK(fabsf(reds[0] - 0.1f) < 0.01f && fabsf(reds[2] - 0.9f) < 0.01f && reds[1] > 0.2f && reds[1] < 0.8f,
              "live: textura animada por keys: R %.3f / %.3f / %.3f nos quadros 1, 6, 11", reds[0], reds[1], reds[2]);
    animprop_clear(&s, TL_OWNER_SCENE, at.path, at.count, -1, s.layer_active);
    // a `frame` driver (what typing "#frame/100" makes) on the green
    char ep[TL_CURVE_PROP_LEN];
    animprop_elem_path(&at, 1, ep, sizeof ep);
    int d = rig_driver_add(&s, TL_OWNER_SCENE, "", CH_PROP, ep);
    if (d >= 0) {
        s.rig.drivers[d].type = DRIVER_EXPR;
        snprintf(s.rig.drivers[d].expr, sizeof s.rig.drivers[d].expr, "frame / 100");
        s.rig.drivers[d].var_count = 0;
        rig_touch(&s);
    }
    float greens[2];
    for (int k = 0; k < 2; k++) {
        int f = k ? 70 : 30;
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        anim_evaluate_scene(&s, (float)f);
        texgraph_live_refresh(&s);
        const TlImage* gi2 = image_cache_get(key);
        greens[k] = gi2 && gi2->texels ? (float)((gi2->texels[0] >> 8) & 0xFF) / 255.0f : -1.0f;
    }
    F4T_CHECK(d >= 0 && fabsf(greens[0] - 0.3f) < 0.01f && fabsf(greens[1] - 0.7f) < 0.01f,
              "live: driver frame / 100 no verde: %.3f no quadro 30, %.3f no 70", greens[0], greens[1]);
    // renaming the graph takes the node's key and the driver's path along
    texgraph_rename(&s, gi, "Muro");
    char key2[TL_IMAGE_PATH_LEN];
    texgraph_image_key("Muro", id, key2, sizeof key2);
    bool node_ok = tn >= 0 && strcmp(mt->nodes[tn].image, key2) == 0;
    bool drv_ok = d >= 0 && strstr(s.rig.drivers[d].prop, "tex_graphs[\"Muro\"]") == s.rig.drivers[d].prop;
    texgraph_live_refresh(&s);
    F4T_CHECK(node_ok && drv_ok && f4t_live_red(key2) >= 0.0f, "live: renomear o grafo leva o node (%s) e o driver (%s)",
              tn >= 0 ? mt->nodes[tn].image : "-", d >= 0 ? s.rig.drivers[d].prop : "-");
    // .tlend: the node's key, the graph and the driver come back and still drive the texture
    const char* tdir = getenv("TEMP");
    char path[1100], err[256] = "";
    snprintf(path, sizeof path, "%s/tlender_texgraph_live.tlend", tdir && tdir[0] ? tdir : ".");
    View3D v;
    view3d_init(&v);
    static Scene r;
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    scene_init_empty(&r);
    ok = ok && scene_load_file(&r, &v, path, err, sizeof err);
    bool back = false;
    float green_back = -1.0f;
    if (ok) {
        texgraph_live_install(&r);
        int rm = -1;
        for (int i = 0; i < r.material_count; i++)
            if (strcmp(r.materials[i].name, "Mat") == 0) rm = i;
        const NodeTree* rt = rm >= 0 ? r.materials[rm].tree : NULL;
        for (int i = 0; rt && i < rt->node_count; i++)
            if (rt->nodes[i].type == NODE_TEX_IMAGE && strcmp(rt->nodes[i].image, key2) == 0) back = true;
        r.frame_current = 50;
        anim_evaluate_scene(&r, 50.0f);
        anim_evaluate_scene(&r, 50.0f);
        texgraph_live_refresh(&r);
        image_cache_reload(key2);
        const TlImage* bi = image_cache_get(key2);
        green_back = bi && bi->texels ? (float)((bi->texels[0] >> 8) & 0xFF) / 255.0f : -1.0f;
    }
    F4T_CHECK(ok && back && fabsf(green_back - 0.5f) < 0.01f, "live: .tlend com a chave no node e o driver (verde %.3f no quadro 50; %s)",
              green_back, err);
    texgraph_live_install(NULL);
    scene_clear(&r);
    scene_clear(&s);
}

// A main-thread frame's worth of parallel work (what skinning or a modifier does), to see the pool stays free
static void f4t_busy_row(void* arg, int i) {
    float* v = arg;
    float a = (float)i;
    for (int k = 0; k < 20000; k++) a = a * 1.0000001f + 0.5f;
    v[i] = a;
}
static double f4t_frame_work(void) {
    static float v[256];
    double t0 = tl_time_seconds();
    tl_parallel_for(256, f4t_busy_row, v);
    return tl_time_seconds() - t0;
}

// tlender_tests bench-texgraph-live [tamanho]: the wall made live in the background at that size (the viewport size
// "igual"), the main thread's frames meanwhile: the worst refresh, a parallel loop idle and during the job
static int bench_texgraph_live(int argc, char** argv) {
    int size = argc > 2 ? atoi(argv[2]) : 8192;
    static Scene s;
    scene_init_empty(&s);
    texgraph_live_install(&s);
    texgraph_live_set_async(true);
    int gi = texgraph_new(&s, "Pesado");
    TexGraph* g = texgraph_at(&s, gi);
    int oc, on;
    if (!g || !f4t_build_wall(g->tree, &oc, &on)) return 1;
    g->size = size;
    g->view_size = -1;
    char id[64], key[TL_IMAGE_PATH_LEN];
    texgraph_output_id(g->tree, oc, id, sizeof id);
    texgraph_image_key(g->name, id, key, sizeof key);
    double idle = 0;
    for (int k = 0; k < 5; k++) idle += f4t_frame_work();
    idle /= 5;
    image_cache_get(key);
    double worst = 0, busy = 0, start = tl_time_seconds();
    int frames = 0;
    while (tl_time_seconds() - start < 120.0) {
        double a = tl_time_seconds();
        texgraph_live_refresh(&s);
        double d = tl_time_seconds() - a;
        if (d > worst) worst = d;
        if (texgraph_live_busy()) busy += f4t_frame_work(), frames++;
        if (image_cache_get(key)->width == size && !texgraph_live_busy()) break;
        tl_sleep_seconds(0.010);
    }
    printf("bench-texgraph-live: %d px pronto em %.2f s; refresh: pior %.2f ms; laço paralelo da thread principal %.2f ms parado, %.2f ms durante (%d quadros)\n",
           size, tl_time_seconds() - start, worst * 1000.0, idle * 1000.0, frames ? busy / frames * 1000.0 : 0.0, frames);
    texgraph_live_set_async(false);
    texgraph_live_install(NULL);
    scene_clear(&s);
    return 0;
}

// The program's way: the live images made on a thread of their own (the frame never waits), the viewport size, the
// renders' full size (texgraph_live_sync), and the bake (one 16-bit image, a looping sequence)
static void test_f4_live_async(void) {
    printf("I33: grafo ao vivo em segundo plano e bake\n");
    static Scene s;
    scene_init_empty(&s);
    texgraph_live_install(&s);
    texgraph_live_set_async(true);
    int gi = texgraph_new(&s, "Pesado");
    TexGraph* g = texgraph_at(&s, gi);
    int oc = -1, on = -1;
    bool built = g && f4t_build_wall(g->tree, &oc, &on);
    if (!built) {
        CHECK(false, "async: grafo da parede montado");
        texgraph_live_set_async(false);
        return;
    }
    g->size = 2048;
    char id[64], key[TL_IMAGE_PATH_LEN];
    texgraph_output_id(g->tree, oc, id, sizeof id);
    texgraph_image_key(g->name, id, key, sizeof key);
    double t0 = tl_time_seconds();
    const TlImage* im = image_cache_get(key);
    double first = tl_time_seconds() - t0;
    F4T_CHECK(im && im->width == 128 && first < 0.2, "async: o primeiro pedido recebe na hora uma prévia de %d px (%.1f ms)",
              im ? im->width : 0, first * 1000.0);
    // the frames go on while the job runs: every refresh returns at once
    double worst = 0.0, start = tl_time_seconds();
    int frames = 0;
    while (tl_time_seconds() - start < 120.0) {
        double a = tl_time_seconds();
        texgraph_live_refresh(&s);
        double d = tl_time_seconds() - a;
        if (d > worst) worst = d;
        frames++;
        if (image_cache_get(key)->width == 2048 && !texgraph_live_busy()) break;
        tl_sleep_seconds(0.004);
    }
    double took = tl_time_seconds() - start;
    im = image_cache_get(key);
    F4T_CHECK(im->width == 2048 && im->tex16 && worst < 0.03,
              "async: 2048 px pronto em %.0f ms sem segurar o quadro (%d quadros, o pior %.2f ms dentro do refresh)", took * 1000.0, frames,
              worst * 1000.0);
    // the viewport size while editing, the full size for a render
    g->view_size = 512;
    for (int k = 0; k < 2000 && (image_cache_get(key)->width != 512 || texgraph_live_busy()); k++) {
        texgraph_live_refresh(&s);
        tl_sleep_seconds(0.002);
    }
    int vw = image_cache_get(key)->width;
    texgraph_live_sync(&s);
    int fw = image_cache_get(key)->width;
    F4T_CHECK(vw == 512 && fw == 2048, "async: viewport em %d px, o render (live_sync) em %d px", vw, fw);
    texgraph_live_sync(&s);
    texgraph_live_set_async(false);
    // the bake: a material using the live output, then one 16-bit image
    int mi = scene_add_material(&s, "MatBake");
    NodeTree* mt = mi >= 0 ? s.materials[mi].tree : NULL;
    int tn = mt ? nodetree_add_node(mt, NODE_TEX_IMAGE, -300, 0) : -1;
    if (tn >= 0) snprintf(mt->nodes[tn].image, sizeof mt->nodes[tn].image, "%s", key);
    imagelib_sync(&s);
    g->size = 256;
    char folder[512];
    snprintf(folder, sizeof folder, "%s/bake", F4T_DIR);
    TexGraphBake b;
    texgraph_bake_default(&s, &b);
    b.folder = folder;
    TexGraphBakeResult r;
    char err[256] = "";
    bool ok = texgraph_bake(&s, gi, &b, &r, err, sizeof err);
    char want[700];
    snprintf(want, sizeof want, "%s/Pesado_basecolor.png", folder);
    const TlImage* bi = ok && tn >= 0 ? image_cache_get(mt->nodes[tn].image) : NULL;
    F4T_CHECK(ok && r.files == 2 && r.relinked == 1 && tn >= 0 && strcmp(mt->nodes[tn].image, want) == 0 && f4t_exists(want) && bi && bi->tex16 &&
                  bi->width == 256,
              "bake estático: %d arquivos PNG 16 bits, o node ligado ao arquivo (%s; %s)", r.files, tn >= 0 ? mt->nodes[tn].image : "-", err);
    // animated: the uniform color keyed on frames 1 and 5, baked 1..5, a looping sequence
    if (tn >= 0) snprintf(mt->nodes[tn].image, sizeof mt->nodes[tn].image, "%s", key);
    int uni = -1;
    for (int i = 0; i < g->tree->node_count; i++)
        if (g->tree->nodes[i].type == TEXG_NODE_UNIFORM) uni = i;
    AnimPropAt at;
    bool found = uni >= 0 && animprop_find(&s, -1, &g->tree->nodes[uni].in[1][0], 0, &at);
    if (found) {
        g->tree->nodes[uni].in[1][0] = 0.0f;
        animprop_key(&s, TL_OWNER_SCENE, at.path, at.count, 0, 1.0f, s.layer_active);
        g->tree->nodes[uni].in[1][0] = 1.0f;
        animprop_key(&s, TL_OWNER_SCENE, at.path, at.count, 0, 5.0f, s.layer_active);
    }
    s.frame_current = 3;
    b.animated = true;
    b.frame_start = 1, b.frame_end = 5;
    ok = found && texgraph_bake(&s, gi, &b, &r, err, sizeof err);
    char f1[700], f5[700];
    snprintf(f1, sizeof f1, "%s/Pesado_basecolor.0001.png", folder);
    snprintf(f5, sizeof f5, "%s/Pesado_basecolor.0005.png", folder);
    int ii = ok && tn >= 0 ? imagelib_find(&s, mt->nodes[tn].image) : -1;
    const SceneImage* si = ii >= 0 ? &s.images[ii] : NULL;
    F4T_CHECK(ok && r.frames == 5 && r.files == 10 && f4t_exists(f1) && f4t_exists(f5) && si && imagelib_source(si) == IMAGE_SOURCE_SEQUENCE &&
                  si->user.cyclic && si->user.frames == 5 && si->user.start == 1 && s.frame_current == 3,
              "bake animado: 5 quadros, sequência em loop (fonte %d, %d quadros do %d, cíclica %d), a cena volta ao quadro %d (%s)",
              si ? imagelib_source(si) : -1, si ? si->user.frames : 0, si ? si->user.start : 0, si ? si->user.cyclic : 0, s.frame_current, err);
    int at6 = si ? image_user_frame(&si->user, 6) : -1, at7 = si ? image_user_frame(&si->user, 7) : -1;
    F4T_CHECK(at6 == 1 && at7 == 2, "bake animado: em loop, o quadro 6 mostra o arquivo %d e o 7 o %d", at6, at7);
    ImageDecoded d1, d5;
    memset(&d1, 0, sizeof d1);
    memset(&d5, 0, sizeof d5);
    bool r1 = image_read_file(f1, &d1, err, sizeof err), r5 = image_read_file(f5, &d5, err, sizeof err);
    F4T_CHECK(r1 && r5 && d1.rgba16 && d5.rgba16 && d5.rgba16[0] > d1.rgba16[0],
              "bake animado: os quadros mudam com as keys (R %u no 1, %u no 5, 16 bits)", r1 && d1.rgba16 ? d1.rgba16[0] : 0,
              r5 && d5.rgba16 ? d5.rgba16[0] : 0);
    image_decoded_free(&d1);
    image_decoded_free(&d5);
    texgraph_live_install(NULL);
    scene_clear(&s);
}

#include "test_f4_texgpu.c" // the graph on the GPU (texgraph_gpu.h)

static void test_f4_tex_all(void) {
    test_f4_s12();
    test_f4_i33();
    test_f4_i34();
    test_f4_live();
    test_f4_gpu();
    test_f4_live_async();
}

// tlender_tests bench-flipbook: S12's reference scene (the health panel's k_vfx)
static int bench_flipbook(void) {
    double pct = f4t_s12_blob(true);
    printf("S12: erro com vetores = %.1f %% do cross-fade\n", pct);
    return pct < 0 ? 1 : 0;
}

static int test_f4_tex_main(int argc, char** argv) {
    const char* m = argv[1];
    if (strcmp(m, "f4tex") == 0) test_f4_tex_all();
    else if (strcmp(m, "f4tex-s12") == 0) test_f4_s12();
    else if (strcmp(m, "f4tex-i33") == 0) test_f4_i33();
    else if (strcmp(m, "f4tex-i34") == 0) test_f4_i34();
    else if (strcmp(m, "f4tex-live") == 0) {
        test_f4_live();
        test_f4_live_async();
    }
    else if (strcmp(m, "bench-texgraph") == 0) return bench_texgraph(argc, argv);
    else if (strcmp(m, "f4tex-gpu") == 0) test_f4_gpu();
    else if (strcmp(m, "bench-texgraph-gpu") == 0) return bench_texgraph_gpu(argc, argv);
    else if (strcmp(m, "bench-texgraph-live") == 0) return bench_texgraph_live(argc, argv);
    else {
        printf("modos: f4tex, f4tex-s12, f4tex-i33, f4tex-i34, f4tex-live\n");
        return 2;
    }
    (void)argc;
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
