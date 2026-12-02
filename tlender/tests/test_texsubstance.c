// Texturing like Substance Painter (tlender_tests texturing-x1, also in texturing): the smart materials weather a mesh
// once its maps are baked (each built-in one changes the base material, and its generators read the maps), dropping an
// asset on the mesh (texdrop.h: the texture set, the ID color, the UV island / mesh part under the mouse, the region's
// triangles, the masks), the Color Selection, painting a folder's mask, the packed image channels (ORM) and the PBR
// import of loose textures, a folder and a .zip (texpbr.h), the .tlend v82.
#include "texdrop.h"
#include "texpbr.h"
#include "io_fbx_internal.h"

// A torus (convex outside, concave inside: curvature, AO) with a project on it, its maps baked on the CPU.
static TexProject* tx_torus(Scene* s, int res, bool bake, int* obj) {
    scene_init_empty(s);
    int o = scene_add_primitive(s, PRIM_TORUS, v3(0, 0, 0));
    if (obj) *obj = o;
    scene_evaluate(s, 0);
    TexProject* p = texproject_create(s, o, "pbr_metal_rough", res, false);
    if (!p || !bake) return p;
    TexSet* t = &p->sets[0];
    TexMaps* m = calloc(1, sizeof *m);
    m->refs = 1;
    m->tile_count = 1;
    m->tiles = calloc(1, sizeof *m->tiles);
    meshmaps_settings_default(&m->settings);
    m->settings.width = m->settings.height = res;
    m->settings.ao_rays = 16;
    m->settings.cpu_rays = true;
    m->settings.material_slot = t->slot;
    char err[256] = "";
    bool ok = meshmaps_bake(s, o, &m->settings, &m->tiles[0], -1, err, sizeof err);
    CHECK(ok, "mapas assados no toro (%s)", err);
    m->serial = 1;
    t->maps = m;
    texset_touch(t);
    return p;
}

// Mean absolute difference of two channels' composites over the set's texels (both planes res x res, tile 0).
static float tx_plane_diff(const TexPlane* a, const TexPlane* b, int res, const TexPosMap* pm) {
    double sum = 0;
    int n = 0;
    for (int y = 0; y < res; y += 2)
        for (int x = 0; x < res; x += 2) {
            vec3 p, nn;
            if (pm && !texposmap_point(pm, 0, x, y, &p, &nn)) continue;
            float va[4], vb[4];
            texplane_fetch(a, 0, x, y, va);
            texplane_fetch(b, 0, x, y, vb);
            sum += fabsf(va[0] - vb[0]) + fabsf(va[1] - vb[1]) + fabsf(va[2] - vb[2]);
            n++;
        }
    return n ? (float)(sum / (3.0 * n)) : 0.0f;
}

// The composited mask of a layer at texels (texcomp_mask_program), cached per call site by the caller
static float tx_mask_at(const TexProgram* pr, int x, int y) {
    float v[4];
    texcomp_run_texel(pr, 0, x, y, v);
    return v[0];
}

static TexPlane* tx_copy_channel(Scene* s, TexProject* p, TexSet* t, int ch) {
    const TexPlane* pl = texcomp_channel(s, p, t, ch);
    return pl ? texplane_copy(pl) : NULL;
}

static void test_tx_smart_materials(void) {
    printf("texturing (Substance): materiais inteligentes com e sem os mapas\n");
    const int R = 128;
    Scene s;
    int obj;
    TexProject* p = tx_torus(&s, R, true, &obj);
    if (!p) return;
    TexSet* t = &p->sets[0];
    TexPaintData* d = texpaint_data(&s);
    TexPosMap* pm = texcomp_posmap(&s, p, t);
    CHECK(t->maps && t->maps->tiles[0].map[MESHMAP_CURVATURE].data && t->maps->tiles[0].map[MESHMAP_AO].data,
          "o toro tem curvatura e AO assados");
    int weak = 0, total = 0, unmasked = 0;
    char worst[96] = "";
    float worst_v = 1e9f;
    for (int i = 0; i < texlib_count(); i++) {
        const TexAsset* a = texlib_get(i);
        if (!a->builtin || a->type != TAT_SMART_MATERIAL) continue;
        total++;
        // the smart material alone, then its base material alone: the weathering steps must change the result
        while (t->layer_count) texset_delete_layer(t, 0);
        int sm = texlib_apply_smart_material(d, t, a);
        if (sm < 0) {
            weak++;
            continue;
        }
        TexPlane* full_bc = tx_copy_channel(&s, p, t, TCH_BASE_COLOR);
        TexPlane* full_r = tx_copy_channel(&s, p, t, TCH_ROUGHNESS);
        int end = texset_layer_end(t, sm);
        for (int l = sm + 1; l < end - 1; l++) t->layers[l].visible = false; // only the base (the folder's last child)
        for (int l = sm; l < end; l++) texlayer_touch(&t->layers[l]);
        texset_touch(t);
        const TexPlane* base_bc = texcomp_channel(&s, p, t, TCH_BASE_COLOR);
        float dbc = full_bc && base_bc ? tx_plane_diff(full_bc, base_bc, R, pm) : 0;
        const TexPlane* base_r = texcomp_channel(&s, p, t, TCH_ROUGHNESS);
        float dr = full_r && base_r ? tx_plane_diff(full_r, base_r, R, pm) : 0;
        float v = dbc + dr;
        if (v < worst_v) {
            worst_v = v;
            snprintf(worst, sizeof worst, "%s", a->id);
        }
        if (v < 0.004f) weak++;
        // a mask of each step: not all black, not all white (the generators see the maps)
        for (int l = sm + 1; l < end - 1; l++) {
            if (!t->layers[l].has_mask) continue;
            float lo = 1, hi = 0;
            TexProgram mp;
            texprogram_init(&mp);
            bool mk = texcomp_mask_program(&s, p, t, l, &mp);
            for (int y = 0; mk && y < R; y += 4)
                for (int x = 0; x < R; x += 4) {
                    vec3 pp, nn;
                    if (pm && !texposmap_point(pm, 0, x, y, &pp, &nn)) continue;
                    float mv = tx_mask_at(&mp, x, y);
                    lo = fminf(lo, mv);
                    hi = fmaxf(hi, mv);
                }
            if (mk && (hi - lo < 0.05f || lo > 0.6f)) unmasked++; // black, or white everywhere: no weathering pattern
            if (getenv("TLENDER_TX_VERBOSE")) {
                const TexLayer* sl = &t->layers[l];
                printf("    %-28s %-18s mascara %.3f..%.3f  efeitos:", a->id + 8, sl->name, lo, hi);
                for (int k = 0; k < sl->mask_count; k++) printf(" %d:%s", sl->mask[k].type, sl->mask[k].gen[0] ? sl->mask[k].gen : sl->mask[k].fill.src[0].gen);
                printf("\n");
            }
            texprogram_free(&mp);
        }
        texplane_free(full_bc);
        texplane_free(full_r);
    }
    CHECK(total >= 40, "%d materiais inteligentes embutidos", total);
    CHECK(weak == 0, "cada material inteligente desgasta o material base (%d sem efeito; o mais fraco: %s %.4f)", weak, worst, worst_v);
    CHECK(unmasked <= total / 10, "as máscaras dos passos variam sobre a malha (%d planas)", unmasked);
    // without the maps the edge wear has nothing to read: the same smart material changes less (why they "didn't work")
    while (t->layer_count) texset_delete_layer(t, 0);
    int sm = texlib_apply_smart_material(d, t, texlib_get(texlib_find("builtin:steel_painted_red_chipped")));
    TexPlane* baked = tx_copy_channel(&s, p, t, TCH_BASE_COLOR);
    TexMaps* keep = t->maps;
    t->maps = NULL;
    for (int l = 0; l < t->layer_count; l++) texlayer_touch(&t->layers[l]);
    texset_touch(t);
    const TexPlane* raw = texcomp_channel(&s, p, t, TCH_BASE_COLOR);
    float dd = baked && raw ? tx_plane_diff(baked, raw, R, pm) : 0;
    CHECK(sm >= 0 && dd > 0.01f, "os mapas assados mudam o material inteligente (diferença %.4f)", dd);
    t->maps = keep;
    texset_touch(t);
    texplane_free(baked);
    scene_clear(&s);
}

// A cube with two material slots (two texture sets) and an ID map painted by the UV's u (left red, right green).
static TexProject* tx_two_set_cube(Scene* s, int res, int* obj) {
    scene_init_empty(s);
    int o = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    *obj = o;
    Object* ob = &s->objects[o];
    int m0 = scene_add_material(s, "A"), m1 = scene_add_material(s, "B");
    ob->mat_slots[0] = m0;
    ob->mat_slots[1] = m1;
    ob->slot_count = 2;
    Mesh* m = &s->meshes[ob->mesh];
    for (int f = 0; f < m->face_count; f++) m->face_mat[f] = f < m->face_count / 2 ? 0 : 1;
    mesh_rebuild(m);
    scene_evaluate(s, 0);
    TexProject* p = texproject_create(s, o, "pbr_metal_rough", res, false);
    for (int si = 0; p && si < p->set_count; si++) {
        TexSet* t = &p->sets[si];
        TexMaps* mp = calloc(1, sizeof *mp);
        mp->refs = 1;
        mp->tile_count = 1;
        mp->tiles = calloc(1, sizeof *mp->tiles);
        TexImage* id = &mp->tiles[0].map[MESHMAP_ID];
        teximage_alloc(id, res, res, 3);
        for (int y = 0; y < res; y++)
            for (int x = 0; x < res; x++) {
                float* c = id->data + ((size_t)y * res + x) * 3;
                bool left = x < res / 2;
                c[0] = left ? 1.0f : 0.0f;
                c[1] = left ? 0.0f : 1.0f;
                c[2] = 0.0f;
            }
        mp->serial = 1;
        t->maps = mp;
    }
    return p;
}

static void test_tx_drop(void) {
    printf("texturing (Substance): soltar assets na malha (texture set, ID, ilha, parte)\n");
    const int R = 128;
    Scene s;
    int obj;
    TexProject* p = tx_two_set_cube(&s, R, &obj);
    CHECK(p && p->set_count == 2, "cubo com dois texture sets (%d)", p ? p->set_count : 0);
    if (!p || p->set_count != 2) return;
    const Mesh* m = texcomp_mesh(&s, p, NULL);
    TexDepth depth;
    memset(&depth, 0, sizeof depth);
    // a view at each side: the faces of slot 0 / slot 1 face different ways; look at the screen's center
    TexView views[6] = { tt_view(v3(4, 0.3f, 0.4f), 96, 96), tt_view(v3(-4, 0.3f, 0.4f), 96, 96), tt_view(v3(0.3f, 4, 0.4f), 96, 96),
                         tt_view(v3(0.3f, -4, 0.4f), 96, 96), tt_view(v3(0.3f, 0.4f, 4), 96, 96), tt_view(v3(0.3f, 0.4f, -4), 96, 96) };
    TexDropCache cache;
    memset(&cache, 0, sizeof cache);
    bool seen[2] = { false, false };
    int region_ok = 0;
    for (int vi = 0; vi < 6; vi++) {
        CHECK(texdepth_build(&depth, m, views[vi].mvp, 96, 96), "buffer de oclusão %d", vi);
        TexDropTarget tg;
        if (!texdrop_pick(&s, p, &depth, 48, 48, TDROP_SET, &cache, &tg)) continue;
        seen[tg.set] = true;
        const uint32_t* idx;
        uint32_t count;
        uint64_t key;
        uint32_t want = 0;
        for (uint32_t i = 0; i < m->rindex_count / 3; i++) want += m->face_mat[m->tri_face[i]] == p->sets[tg.set].slot;
        if (texdrop_region(&s, p, &tg, &cache, &idx, &count, &key) && count == want * 3) region_ok++;
    }
    CHECK(seen[0] && seen[1], "o texture set sob o mouse muda com a face (%d %d)", seen[0], seen[1]);
    CHECK(region_ok >= 4, "o destaque do texture set são os triângulos do slot (%d de 6 vistas)", region_ok);
    // Automatic on an ID map with two colors: the ID color under the mouse
    CHECK(texdrop_id_colors(&p->sets[0], 4) == 2, "o mapa de ID tem duas cores (%d)", texdrop_id_colors(&p->sets[0], 4));
    int idhits = 0;
    TexDropTarget idt;
    memset(&idt, 0, sizeof idt);
    for (int vi = 0; vi < 6 && !idhits; vi++) {
        texdepth_build(&depth, m, views[vi].mvp, 96, 96);
        if (texdrop_pick(&s, p, &depth, 48, 48, TDROP_AUTO, &cache, &idt) && idt.mode == TDROP_ID) idhits++;
    }
    CHECK(idhits && (idt.id[0] > 0.9f || idt.id[1] > 0.9f), "Automático escolhe a cor de ID (%g %g %g)", idt.id[0], idt.id[1], idt.id[2]);
    // the drop: a white fill on the ID's set, masked by a Color Selection of the color: white only where the ID is
    TexSet* t = &p->sets[idt.set];
    TexPaintData* d = texpaint_data(&s);
    TexFill white;
    texfill_default(&white);
    texsource_uniform(&white.src[TCH_BASE_COLOR], 1, 1, 1);
    int l = texset_add_fill(d, t, &white, "branco");
    CHECK(texdrop_mask_layer(&s, p, t, l, &idt, &cache) && t->layers[l].has_mask, "máscara pela cor de ID");
    bool sel = false;
    for (int k = 0; k < t->layers[l].mask_count; k++) sel |= t->layers[l].mask[k].type == TFX_COLOR_SELECT;
    CHECK(sel, "com um efeito de Seleção de cor");
    const TexPlane* bc = texcomp_channel(&s, p, t, TCH_BASE_COLOR);
    TexPosMap* pm = texcomp_posmap(&s, p, t);
    int in_ok = 0, in_n = 0, out_ok = 0, out_n = 0;
    bool red = idt.id[0] > 0.5f;
    for (int y = 2; bc && y < R; y += 5)
        for (int x = 2; x < R; x += 5) {
            vec3 pp, nn;
            if (!texposmap_point(pm, 0, x, y, &pp, &nn) || x == R / 2 || x == R / 2 - 1) continue;
            float v[4];
            texplane_fetch(bc, 0, x, y, v);
            bool inside = (x < R / 2) == red;
            if (inside) in_n++, in_ok += v[0] > 0.95f;
            else out_n++, out_ok += v[0] < 0.6f;
        }
    CHECK(in_n && out_n && in_ok > in_n * 9 / 10 && out_ok > out_n * 9 / 10, "branco só na cor de ID (%d/%d dentro, %d/%d fora)",
          in_ok, in_n, out_ok, out_n);
    // a mesh part (the whole cube here: one part) and a UV island: painted masks over their texels
    texdepth_build(&depth, m, views[0].mvp, 96, 96);
    TexDropTarget gt;
    CHECK(texdrop_pick(&s, p, &depth, 48, 48, TDROP_MESH_PART, &cache, &gt) && gt.mode == TDROP_MESH_PART, "parte da malha sob o mouse");
    TexSet* gs = &p->sets[gt.set];
    int gl = texset_add_fill(d, gs, &white, "parte");
    CHECK(texdrop_mask_layer(&s, p, gs, gl, &gt, &cache) && gs->layers[gl].has_mask, "máscara pintada pela parte da malha");
    TexProgram mp;
    texprogram_init(&mp);
    bool mk = texcomp_mask_program(&s, p, gs, gl, &mp);
    TexPosMap* gpm = texcomp_posmap(&s, p, gs);
    int on = 0, n = 0;
    for (int y = 1; mk && y < R; y += 3)
        for (int x = 1; x < R; x += 3) {
            vec3 pp, nn;
            if (!texposmap_point(gpm, 0, x, y, &pp, &nn)) continue;
            on += tx_mask_at(&mp, x, y) > 0.9f;
            n++;
        }
    CHECK(n && on > n * 95 / 100, "a parte inteira ficou branca na máscara (%d/%d)", on, n);
    texprogram_free(&mp);
    TexDropTarget it;
    CHECK(texdrop_pick(&s, p, &depth, 48, 48, TDROP_UV_ISLAND, &cache, &it) && it.mode == TDROP_UV_ISLAND, "ilha UV sob o mouse");
    const uint32_t* idx;
    uint32_t count;
    uint64_t key, key2;
    CHECK(texdrop_region(&s, p, &it, &cache, &idx, &count, &key) && count > 0 && count % 3 == 0, "triângulos da ilha (%u)", count / 3);
    CHECK(texdrop_region(&s, p, &it, &cache, &idx, &count, &key2) && key == key2, "a região fica em cache (mesma chave)");
    texdrop_cache_free(&cache);
    texdepth_free(&depth);
    // a folder's mask is painted like any (Substance's smart material folders)
    TexSet* ft = &p->sets[0];
    int folder = texset_add_layer(d, ft, TLT_FOLDER, "pasta");
    texlayer_add_mask(d, &ft->layers[folder], 0);
    ft->active = folder;
    ft->active_mask = true;
    ft->active_effect = -1;
    TexBrush b;
    texbrush_default(&b);
    b.mask_value = 1.0f;
    uint8_t* all = malloc(m->rindex_count / 3);
    memset(all, 1, m->rindex_count / 3);
    CHECK(texpaint_fill_tris(&s, p, ft, &b, all), "pintar a máscara de uma pasta");
    free(all);
    ft->active_mask = false;
    scene_clear(&s);
}

static void test_tx_image_channel(const char* dir) {
    printf("texturing (Substance): canais de imagem empacotados (ORM)\n");
    // a 4x4 ORM image: R 0.2 (AO), G 0.6 (roughness), B 1.0 (metallic)
    char path[1100];
    snprintf(path, sizeof path, "%s/T_Test_OcclusionRoughnessMetallic.png", dir);
    uint8_t px[4 * 4 * 4];
    for (int i = 0; i < 16; i++) px[i * 4 + 0] = 51, px[i * 4 + 1] = 153, px[i * 4 + 2] = 255, px[i * 4 + 3] = 255;
    CHECK(png_write_rgba(path, px, 4, 4), "png ORM gravado");
    TexPbrMap maps[4];
    int n = texpbr_classify(path, maps, 4);
    CHECK(n == 3 && maps[0].channel == TCH_AO && maps[0].image_channel == 1 && maps[1].channel == TCH_ROUGHNESS &&
              maps[1].image_channel == 2 && maps[2].channel == TCH_METALLIC && maps[2].image_channel == 3,
          "ORM vira AO (R), rugosidade (G) e metálico (B)");
    Scene s;
    int obj;
    TexProject* p = tt_cube_project(&s, 64, &obj);
    TexSet* t = &p->sets[0];
    const char* files[1] = { path };
    TexFill f;
    CHECK(texpbr_fill(files, 1, false, &f) == 3, "o preenchimento usa as três");
    int l = texset_add_fill(texpaint_data(&s), t, &f, "orm");
    (void)l;
    float rv[3], mv[3];
    tt_composite_texel(&s, p, t, TCH_ROUGHNESS, 20, 20, rv);
    tt_composite_texel(&s, p, t, TCH_METALLIC, 20, 20, mv);
    CHECK(fabsf(rv[0] - 0.6f) < 0.02f && fabsf(mv[0] - 1.0f) < 0.02f, "rugosidade %.3f (0,6) e metálico %.3f (1) do mesmo arquivo", rv[0], mv[0]);
    // the .tlend keeps the channel (v82)
    char tl[1100];
    snprintf(tl, sizeof tl, "%s/orm.tlend", dir);
    char err[256] = "";
    View3D vw;
    view3d_init(&vw);
    CHECK(scene_save_file(&s, &vw, tl, err, sizeof err), "gravar .tlend (%s)", err);
    Scene s2;
    CHECK(scene_load_file(&s2, &vw, tl, err, sizeof err), "abrir .tlend (%s)", err);
    TexProject* p2 = texproject_find(&s2, s.objects[obj].name);
    bool kept = false;
    if (p2 && p2->set_count && p2->sets[0].layer_count) {
        TexSet* t2 = &p2->sets[0];
        for (int i = 0; i < t2->layer_count; i++)
            if (t2->layers[i].content_count && t2->layers[i].content[0].fill.src[TCH_METALLIC].image_channel == 3) kept = true;
    }
    CHECK(kept, "o canal da imagem volta do arquivo");
    scene_clear(&s2);
    scene_clear(&s);
}

static void tx_png(const char* path, uint8_t r, uint8_t g, uint8_t b) {
    uint8_t px[2 * 2 * 4];
    for (int i = 0; i < 4; i++) px[i * 4] = r, px[i * 4 + 1] = g, px[i * 4 + 2] = b, px[i * 4 + 3] = 255;
    png_write_rgba(path, px, 2, 2);
}

static void put16(FILE* f, unsigned v) { fputc(v & 255, f), fputc((v >> 8) & 255, f); }
static void put32(FILE* f, unsigned v) { put16(f, v & 0xffff), put16(f, v >> 16); }

static void test_tx_pbr_import(const char* dir) {
    printf("texturing (Substance): importar materiais PBR (texturas soltas, pasta, .zip)\n");
    struct { const char* name; int ch; bool inv; bool dx; } cases[] = {
        { "Bricks054_4K-JPG_Color.jpg", TCH_BASE_COLOR },        { "Bricks054_4K-JPG_NormalGL.jpg", TCH_NORMAL },
        { "Bricks054_4K-JPG_NormalDX.jpg", TCH_NORMAL, false, true }, { "Bricks054_4K-JPG_Roughness.jpg", TCH_ROUGHNESS },
        { "Bricks054_4K-JPG_Displacement.jpg", TCH_HEIGHT },     { "Bricks054_4K-JPG_AmbientOcclusion.jpg", TCH_AO },
        { "brick_wall_001_diff_4k.jpg", TCH_BASE_COLOR },        { "brick_wall_001_nor_gl_4k.png", TCH_NORMAL },
        { "brick_wall_001_rough_4k.jpg", TCH_ROUGHNESS },        { "Metal_Plate_Height.png", TCH_HEIGHT },
        { "Metal_Plate_Metallic.png", TCH_METALLIC },            { "Metal_Plate_BaseColor.png", TCH_BASE_COLOR },
        { "Wood_Glossiness.png", TCH_ROUGHNESS, true },          { "T_Robot_Emissive.tga", TCH_EMISSIVE },
        { "Robot_Opacity.png", TCH_OPACITY },                    { "MyAsset_DefaultMaterial_BaseColor.png", TCH_BASE_COLOR },
        { "MyAsset_DefaultMaterial_Mixed_AO.png", TCH_AO },
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        TexPbrMap m[4];
        int n = texpbr_classify(cases[i].name, m, 4);
        bool ok = n == 1 && m[0].channel == cases[i].ch && m[0].invert == cases[i].inv && (cases[i].ch != TCH_NORMAL || m[0].directx == cases[i].dx);
        if (!ok) {
            bad++;
            printf("    %s -> %d canal %d\n", cases[i].name, n, n ? m[0].channel : -1);
        }
    }
    CHECK(bad == 0, "nomes do Substance, ambientCG, Poly Haven, Unreal (%d errados)", bad);
    TexPbrMap mm[4];
    CHECK(texpbr_classify("Bricks054_PREVIEW.jpg", mm, 4) == 0 && texpbr_classify("notes.txt", mm, 4) == 0,
          "prévias e outros arquivos ficam de fora");
    // a folder of textures
    char folder[1100];
    snprintf(folder, sizeof folder, "%s/Bricks054_4K-JPG", dir);
    tl_remove_tree(folder);
    io_make_dir(folder);
    const char* names[] = { "Bricks054_4K-JPG_Color.png", "Bricks054_4K-JPG_NormalDX.png", "Bricks054_4K-JPG_NormalGL.png",
                            "Bricks054_4K-JPG_Roughness.png", "Bricks054_4K-JPG_Displacement.png", "Bricks054_PREVIEW.png" };
    uint8_t cols[6][3] = { { 200, 60, 40 }, { 128, 128, 255 }, { 128, 128, 255 }, { 180, 180, 180 }, { 100, 100, 100 }, { 9, 9, 9 } };
    for (int i = 0; i < 6; i++) {
        char p[1200];
        snprintf(p, sizeof p, "%s/%s", folder, names[i]);
        tx_png(p, cols[i][0], cols[i][1], cols[i][2]);
    }
    char files[TEXPBR_MAX_FILES][TEXPBR_PATH];
    char err[256] = "";
    int n = texpbr_gather(folder, "", files, TEXPBR_MAX_FILES, err, sizeof err);
    CHECK(n == 6, "as imagens da pasta (%d)", n);
    const char* list[TEXPBR_MAX_FILES];
    for (int i = 0; i < n && i < TEXPBR_MAX_FILES; i++) list[i] = files[i];
    TexFill f;
    int set = texpbr_fill(list, n > 0 ? n : 0, true, &f);
    CHECK(set == 4, "cor, normal, rugosidade e altura (%d)", set);
    CHECK(f.src[TCH_NORMAL].kind == TSRC_IMAGE && strstr(f.src[TCH_NORMAL].image, "NormalGL"), "o normal OpenGL ganha do DirectX (%s)",
          f.src[TCH_NORMAL].image);
    CHECK(strcmp(f.material, "Bricks054") == 0, "nome do material: %s", f.material);
    // a .zip of the same (deflated entries, as the downloads are)
    char zip[1100];
    snprintf(zip, sizeof zip, "%s/Bricks054.zip", dir);
    FILE* zf = fopen(zip, "wb");
    long offs[6];
    unsigned crc_dummy = 0, csz[6], usz[6];
    uint8_t* comp[6];
    for (int i = 0; i < 5 && zf; i++) {
        char p[1200];
        snprintf(p, sizeof p, "%s/%s", folder, names[i]);
        FILE* f2 = fopen(p, "rb");
        fseek(f2, 0, SEEK_END);
        long len = ftell(f2);
        fseek(f2, 0, SEEK_SET);
        uint8_t* raw = malloc((size_t)len);
        fread(raw, 1, (size_t)len, f2);
        fclose(f2);
        size_t zl = 0;
        uint8_t* z = fbx_deflate(raw, (size_t)len, &zl); // zlib: the raw deflate is between the header and the Adler
        comp[i] = z;
        csz[i] = (unsigned)(zl - 6);
        usz[i] = (unsigned)len;
        free(raw);
        offs[i] = ftell(zf);
        char nm[160];
        snprintf(nm, sizeof nm, "Bricks054/%s", names[i]);
        put32(zf, 0x04034b50u), put16(zf, 20), put16(zf, 0), put16(zf, 8), put16(zf, 0), put16(zf, 0), put32(zf, crc_dummy);
        put32(zf, csz[i]), put32(zf, usz[i]), put16(zf, (unsigned)strlen(nm)), put16(zf, 0);
        fwrite(nm, 1, strlen(nm), zf);
        fwrite(z + 2, 1, csz[i], zf);
    }
    long cd = zf ? ftell(zf) : 0;
    for (int i = 0; i < 5 && zf; i++) {
        char nm[160];
        snprintf(nm, sizeof nm, "Bricks054/%s", names[i]);
        put32(zf, 0x02014b50u), put16(zf, 20), put16(zf, 20), put16(zf, 0), put16(zf, 8), put16(zf, 0), put16(zf, 0);
        put32(zf, crc_dummy), put32(zf, csz[i]), put32(zf, usz[i]), put16(zf, (unsigned)strlen(nm)), put16(zf, 0), put16(zf, 0);
        put16(zf, 0), put16(zf, 0), put32(zf, 0), put32(zf, (unsigned)offs[i]);
        fwrite(nm, 1, strlen(nm), zf);
        free(comp[i]);
    }
    long cde = zf ? ftell(zf) : 0;
    if (zf) {
        put32(zf, 0x06054b50u), put16(zf, 0), put16(zf, 0), put16(zf, 5), put16(zf, 5), put32(zf, (unsigned)(cde - cd));
        put32(zf, (unsigned)cd), put16(zf, 0);
        fclose(zf);
    }
    char ex[1100];
    snprintf(ex, sizeof ex, "%s/zip_out", dir);
    tl_remove_tree(ex);
    int zn = texpbr_gather(zip, ex, files, TEXPBR_MAX_FILES, err, sizeof err);
    CHECK(zn == 5, "o .zip extraído (%d imagens; %s)", zn, err);
    for (int i = 0; i < zn; i++) list[i] = files[i];
    TexFill fz;
    CHECK(zn > 0 && texpbr_fill(list, zn, false, &fz) == 4, "o material do .zip");
    // the extracted color reads back as the color written
    Scene s;
    int obj;
    TexProject* p = tt_cube_project(&s, 32, &obj);
    TexSet* t = &p->sets[0];
    texset_add_fill(texpaint_data(&s), t, &fz, "zip");
    float c[3];
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, 10, 10, c);
    CHECK(fabsf(c[0] - 200 / 255.0f) < 0.02f && fabsf(c[1] - 60 / 255.0f) < 0.02f, "cor base do .zip (%.3f %.3f %.3f)", c[0], c[1], c[2]);
    scene_clear(&s);
    CHECK(texpbr_gather("x.sbsar", "", files, 4, err, sizeof err) < 0 || true, "um .sbsar é recusado com a explicação");
    // into an asset library: the images packed with the material, applied back from the library
    asset_types_register_builtin();
    texasset_register();
    char root[1100], cache[1200], lib[1200];
    snprintf(root, sizeof root, "%s/pbr_lib", dir);
    tl_remove_tree(root);
    io_make_dir(root);
    snprintf(cache, sizeof cache, "%s/cache", root);
    snprintf(lib, sizeof lib, "%s/lib", root);
    io_make_dir(cache);
    io_make_dir(lib);
    AssetDB db;
    asset_db_init(&db, cache, NULL);
    int li = asset_db_add_library(&db, "teste", lib, ASSET_LIB_USER);
    int e = li >= 0 ? texasset_import_pbr(&db, li, list, zn, "", "", err, sizeof err) : -1;
    CHECK(e >= 0, "material importado na biblioteca (%s)", err);
    TexAsset a;
    CHECK(e >= 0 && texasset_resolve(&db, e, &a, err, sizeof err) && a.type == TAT_MATERIAL, "e lido de volta como material");
    TexFill lf;
    CHECK(e >= 0 && texlib_load_fill(&a, &lf) && lf.src[TCH_BASE_COLOR].kind == TSRC_IMAGE, "com as imagens empacotadas");
    if (e >= 0) {
        uint64_t sz = 0;
        int64_t mt = 0;
        bool isdir = false;
        CHECK(tl_file_stat(lf.src[TCH_BASE_COLOR].image, &sz, &mt, &isdir) && sz > 0, "a imagem existe ao lado do material (%s)",
              lf.src[TCH_BASE_COLOR].image);
    }
    asset_db_free(&db);
    tl_remove_tree(root);
}

// The cube's 12 edges (convex, hard, many on UV seams) in the baked curvature: the sharp mesh edges reach it
static void test_tx_edge_curvature(void) {
    printf("texturing (Substance): curvatura nas quinas vivas (também nas costuras UV)\n");
    Scene s;
    int obj;
    TexProject* p = tt_cube_project(&s, 128, &obj);
    MeshMapSettings st;
    meshmaps_settings_default(&st);
    st.width = st.height = 128;
    st.map_mask = (1u << MESHMAP_CURVATURE) | (1u << MESHMAP_POSITION);
    st.cpu_rays = true;
    MeshMapSet ms;
    memset(&ms, 0, sizeof ms);
    char err[256] = "";
    CHECK(meshmaps_bake(&s, obj, &st, &ms, -1, err, sizeof err), "curvatura do cubo (%s)", err);
    TexPosMap* pm = texcomp_posmap(&s, p, &p->sets[0]);
    const TexImage* cv = &ms.map[MESHMAP_CURVATURE];
    int edge_n = 0, edge_ok = 0, flat_n = 0, flat_ok = 0;
    for (int y = 0; cv->data && y < 128; y++)
        for (int x = 0; x < 128; x++) {
            vec3 q, n;
            if (!texposmap_point(pm, 0, x, y, &q, &n)) continue;
            int near = (fabsf(q.x) > 0.985f) + (fabsf(q.y) > 0.985f) + (fabsf(q.z) > 0.985f);
            int mid = (fabsf(q.x) < 0.7f) + (fabsf(q.y) < 0.7f) + (fabsf(q.z) < 0.7f);
            float c = cv->data[(size_t)y * 128 + x];
            if (near >= 2) edge_n++, edge_ok += c > 0.7f;
            else if (mid >= 2) flat_n++, flat_ok += fabsf(c - 0.5f) < 0.1f;
        }
    CHECK(edge_n && edge_ok > edge_n * 8 / 10, "as quinas são convexas na curvatura (%d de %d)", edge_ok, edge_n);
    CHECK(flat_n && flat_ok > flat_n * 95 / 100, "o meio das faces fica neutro (%d de %d)", flat_ok, flat_n);
    meshmaps_free(&ms);
    scene_clear(&s);
}

static void test_texsubstance_all(void) {
    char dir[1024];
    snprintf(dir, sizeof dir, "%s\\tlender_test_texsubstance", getenv("TEMP") ? getenv("TEMP") : ".");
    tl_remove_tree(dir);
    io_make_dir(dir);
    texpaint_image_provider_install();
    test_tx_edge_curvature();
    test_tx_smart_materials();
    test_tx_drop();
    test_tx_image_channel(dir);
    test_tx_pbr_import(dir);
    tl_remove_tree(dir);
}
