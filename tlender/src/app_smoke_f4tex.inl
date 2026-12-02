// The phases of the F4-4 block's second part (S12, I33, I34), included at the end of app_smoke.c: in the running
// program by the functions the menus and the panels call (no system input). The last line of each says "<fase>: OK" or
// "<fase>: FALHOU".
//
// TLENDER_SMOKE=f4s12 (S12): Add > Simulation > the Candle preset, File > Export > OpenVDB with the variant "Flipbook EXR
// (vetores e six-way)" over 12 frames: the color, vectors and six-way EXRs and the .json written, with vectors (the solver
// simulated again for them); File > Import > OpenVDB of the .json: a plane standing up with the frames as an image
// sequence, which follows the timeline. Undo returns to the scene before.
//
// TLENDER_SMOKE=f4i33 (I33): the Texture Graph editor opened in a floating window, New (the canvas' button function), the
// graph made Perlin -> Levels -> Blend (multiply, over bricks) -> Output (and a Normal from height -> second Output); the
// editor draws it for a few frames (the nodes' thumbnails made), Ctrl+Shift+click's preview on the Blend, the header's
// Export into a folder: both maps written; undo removes the graph.
#include "flipbook.h"
#include "imagelib.h"
#include "smoke_presets.h"
#include "texgraph.h"
#include "ui_texgraph.h"

static void f4t_app_dir(char* out, size_t cap) {
    const char* t = getenv("TEMP");
    snprintf(out, cap, "%s/tlender_smoke_f4tex", t && t[0] ? t : ".");
}

static bool f4t_app_exists(const char* dir, const char* name) {
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE* f = tl_fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static bool f4s12_step(App* app, int step) {
    Scene* s = &app->scene;
    (void)step;
    int bad = 0;
    sm_back_to_object(app);
    int base_pos = app->undo_pos, objs0 = s->object_count;
    int dom = smoke_preset_apply(s, smoke_preset_find("candle_flame"), v3(0, 0, 0), NULL);
    if (dom >= 0) undo_push(app, "f4s12: Vela");
    sm_log("f4s12: Adicionar > Simulação > Vela: domínio %d%s", dom, dom >= 0 ? "" : "  ERRADO");
    if (dom < 0) bad++;
    char dir[1024], out[1100], rep[512] = "";
    f4t_app_dir(dir, sizeof dir);
    io_make_dir(dir);
    if (dom >= 0) {
        scene_select_only(s, dom);
        s->active = dom;
        IoExportOptions o;
        io_format_defaults(io_format(IO_FMT_VDB), NULL, &o);
        o.variant = 4;
        o.animation = true;
        o.selected_only = true;
        o.frame_start = 1, o.frame_end = 12, o.frame_step = 1;
        snprintf(out, sizeof out, "%s/vela.vdb", dir);
        IoReport r;
        memset(&r, 0, sizeof r);
        double t0 = tl_time_seconds();
        bool wrote = app_export_format(app, IO_FMT_VDB, out, &o, &r, rep, sizeof rep);
        bool files = f4t_app_exists(dir, "vela.exr") && f4t_app_exists(dir, "vela_mv.exr") && f4t_app_exists(dir, "vela_6way_a.exr") &&
                     f4t_app_exists(dir, "vela_6way_b.exr") && f4t_app_exists(dir, "vela.json");
        bool ok = wrote && files && r.images == 5 && !r.warnings[0];
        if (!ok) bad++;
        sm_log("f4s12: Exportar > OpenVDB > Flipbook EXR (12 quadros): %d arquivos, com vetores, %.1f s%s %s", r.images,
               tl_time_seconds() - t0, ok ? "" : "  ERRADO", ok ? "" : rep);
        // what an engine reads: the vectors there and the smoke going up
        Flipbook fb;
        char jp[1100], err[256] = "";
        snprintf(jp, sizeof jp, "%s/vela.json", dir);
        bool rd = flipbook_read(jp, &fb, err, sizeof err);
        double up = 0.0;
        long n = 0;
        for (size_t i = 0; rd && fb.motion && i < (size_t)fb.w * fb.h; i++)
            if (fb.color[i * 4 + 3] > 0.05f) up += fb.motion[i * 4 + 1], n++;
        bool ok2 = rd && fb.motion && fb.sixway[0] && fb.frames == 12 && n > 0 && up / (double)n > 0.0;
        if (!ok2) bad++;
        sm_log("f4s12: o .json lido como uma engine lê: %d x %d tiles, vetor vertical médio %.4f tiles por quadro%s", rd ? fb.cols : 0,
               rd ? fb.rows : 0, n ? up / (double)n : 0.0, ok2 ? "" : "  ERRADO");
        if (rd) flipbook_free(&fb);
        // File > Import of the .json
        int before = s->object_count;
        bool imp = app_import_format(app, IO_FMT_VDB, jp, NULL, NULL, rep, sizeof rep) && s->object_count == before + 1;
        const Object* pl = imp ? &s->objects[s->object_count - 1] : NULL;
        int img = -1;
        for (int i = 0; i < s->image_count; i++)
            if (strstr(s->images[i].path, "vela_quadros")) img = i;
        bool ok3 = pl && pl->type == OBJ_MESH && object_material(pl, 0) >= 0 && img >= 0 && s->images[img].source == IMAGE_SOURCE_SEQUENCE;
        int f5 = -1;
        if (ok3) {
            app_set_frame(app, s->frame_start + 4);
            app_evaluate(app);
            f5 = imagelib_frame_at(&s->images[img], s->frame_current);
            ok3 = f5 == 5;
        }
        if (!ok3) bad++;
        sm_log("f4s12: Importar > OpenVDB do .json: plano com material e a sequência (no quadro %d mostra o %d)%s %s", s->frame_current, f5,
               ok3 ? "" : "  ERRADO", ok3 ? "" : rep);
    }
    app_undo_goto(app, base_pos);
    app_set_frame(app, s->frame_start);
    if (s->object_count != objs0) bad++;
    sm_log(bad ? "f4s12: FALHOU (%d coisa(s) fora do esperado)" : "f4s12: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

static bool f4i33_step(App* app, int step) {
    static int bad, base_pos, flt, mul;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0, flt = -1;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        float r[4] = { 60, 90, 1200, 520 };
        flt = app_float_open(app, ED_TEXGRAPH, NULL, r);
        int g = texgraph_new(s, "Parede");
        if (g >= 0) undo_push(app, "f4i33: novo grafo");
        TexGraph* tg = texgraph_active(s);
        NodeTree* t = tg ? tg->tree : NULL;
        bool ok = flt >= 0 && t && t->node_count == 2;
        if (ok) {
            nodetree_init(t);
            int pe = nodetree_add_node(t, texnode_kernel_type("perlin_noise"), -700, 0);
            int br = nodetree_add_node(t, texnode_kernel_type("pattern_bricks"), -700, 320);
            int lv = nodetree_add_node(t, texnode_kernel_type("levels"), -450, 0);
            mul = nodetree_add_node(t, TEXG_NODE_BLEND, -200, 150);
            int nm = nodetree_add_node(t, texnode_kernel_type("normal_from_height"), 50, 320);
            int o1 = nodetree_add_node(t, TEXG_NODE_OUTPUT, 300, 0);
            int o2 = nodetree_add_node(t, TEXG_NODE_OUTPUT, 300, 320);
            t->nodes[mul].in[3][0] = TGBL_MULTIPLY;
            t->nodes[o1].in[1][0] = TEXG_USE_HEIGHT;
            t->nodes[o2].in[1][0] = TEXG_USE_NORMAL;
            ok = pe >= 0 && br >= 0 && lv >= 0 && mul >= 0 && nm >= 0 && o1 >= 0 && o2 >= 0 && nodetree_link(t, pe, 0, lv, 0) &&
                 nodetree_link(t, lv, 0, mul, 0) && nodetree_link(t, br, 0, mul, 1) && nodetree_link(t, mul, 0, o1, 0) &&
                 nodetree_link(t, mul, 0, nm, 0) && nodetree_link(t, nm, 0, o2, 0);
            undo_push(app, "f4i33: nodes");
        }
        if (!ok) bad++;
        sm_log("f4i33: editor Grafo de texturas aberto, Novo, 7 nodes ligados%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 3) ui_texgraph_preview(app, mul); // Ctrl+Shift+click on the Blend
    if (step < 8) return true; // the editor draws the graph (the thumbnails) for a few frames
    TexGraph* tg = texgraph_active(s);
    int thumbs = 0;
    for (int i = 0; tg && i < tg->tree->node_count; i++) thumbs += ui_texgraph_thumb(app, tg->tree, i) != NULL;
    bool ok = tg && thumbs == tg->tree->node_count && !ui_texgraph_status()[0];
    if (!ok) bad++;
    sm_log("f4i33: miniaturas de %d de %d nodes, sem erro%s %s", thumbs, tg ? tg->tree->node_count : 0, ok ? "" : "  ERRADO", ui_texgraph_status());
    char dir[1024], msg[256] = "";
    f4t_app_dir(dir, sizeof dir);
    strncat(dir, "/grafo", sizeof dir - strlen(dir) - 1);
    if (tg) tg->size = 512, tg->format = TEXG_FORMAT_EXR16;
    double t0 = tl_time_seconds();
    bool ex = tg && ui_texgraph_export(app, dir, msg, sizeof msg) && f4t_app_exists(dir, "Parede_height.exr") && f4t_app_exists(dir, "Parede_normal.exr");
    if (!ex) bad++;
    sm_log("f4i33: Exportar... (512 px, EXR half): %s, %.2f s%s", msg, tl_time_seconds() - t0, ex ? "" : "  ERRADO");
    ui_texgraph_preview(app, mul); // off
    if (flt >= 0 && flt < TL_MAX_FLOATS) app->floats[flt].used = false;
    app_undo_goto(app, base_pos);
    if (texgraph_count(s) != 0) bad++;
    sm_log(bad ? "f4i33: FALHOU (%d coisa(s) fora do esperado)" : "f4i33: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f4i34 (I34): a cube in Texture Paint, its mesh maps baked (Position, 128 px); Auto Rebake on and a
// vertex moved: the maps are baked again by themselves once the change rests; Paint the Cage makes the "Gaiola" group and
// opens Weight Paint; back in Texture Paint, a second UV map (a corner attribute) and Transfer to another UV map: it
// becomes the mesh's map, undo brings the old one back. Undo returns to the scene before.
#include "app_texpaint.h"
#include "mesh_attr.h"
#include "textransfer.h"

static bool f4i34_step(App* app, int step) {
    static int bad, base_pos, stage, waited, cube;
    static double t0;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0, stage = 0, waited = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_CUBE);
        cube = s->object_count - 1;
        bool ok = app_set_mode(app, MODE_TEXTURE_PAINT) && app_texpaint_project(app);
        TexPaintApp* tp = app_texpaint(app);
        if (ok && tp) {
            tp->bake_res = 128;
            tp->bake_mask = 1 << MESHMAP_POSITION;
            app_texpaint_bake(app);
        }
        TexSet* t = app_texpaint_set(app);
        ok = ok && t && t->maps && t->maps->mesh_key == app_texpaint_bake_key(app);
        if (!ok) bad++;
        sm_log("f4i34: cubo na Pintura de textura, mapas assados (Posição, 128 px)%s", ok ? "" : "  ERRADO");
        if (!ok) stage = 9;
        else {
            tp->auto_rebake = true;
            tp->rebakes = 0;
            Mesh* m = &s->meshes[s->objects[cube].mesh];
            m->co[0].z += 0.3f; // a vertex moved (as a tool would)
            mesh_rebuild(m);
            undo_push(app, "f4i34: vértice movido");
            t0 = tl_time_seconds();
            stage = 1;
        }
        return true;
    }
    TexPaintApp* tp = app_texpaint(app);
    if (stage == 1) { // Auto Rebake: the change rests 0.6 s, then the maps are baked again
        TexSet* t = app_texpaint_set(app);
        bool done = tp && tp->rebakes > 0 && t && t->maps && t->maps->mesh_key == app_texpaint_bake_key(app);
        if (!done && tl_time_seconds() - t0 < 10.0) return true;
        if (!done) bad++;
        sm_log("f4i34: Assar de novo quando a malha mudar: refeito sozinho %.1f s depois do vértice movido (%d vez)%s", tl_time_seconds() - t0,
               tp ? tp->rebakes : 0, done ? "" : "  ERRADO");
        tp->auto_rebake = false;
        app_texpaint_paint_cage(app);
        Mesh* m = &s->meshes[s->objects[cube].mesh];
        bool ok = app->mode == MODE_WEIGHT_PAINT && tp->bake_cage_group[0] && mesh_vgroup_find(m, tp->bake_cage_group) == m->vgroup_active;
        if (!ok) bad++;
        sm_log("f4i34: Pintar a gaiola: grupo \"%s\" ativo no Weight Paint%s", tp->bake_cage_group, ok ? "" : "  ERRADO");
        app_set_mode(app, MODE_TEXTURE_PAINT);
        stage = 2;
        return true;
    }
    if (stage == 2) { // Transfer to another UV map
        Mesh* m = &s->meshes[s->objects[cube].mesh];
        float (*old)[2] = malloc(sizeof *old * m->loop_count);
        float* a = old ? mesh_attr_ensure(m, "UVNovo", MESH_ATTR_CORNER, 2, false) : NULL;
        bool ok = a != NULL;
        if (ok) {
            memcpy(old, m->uv, sizeof *old * m->loop_count);
            for (uint32_t i = 0; i < m->loop_count; i++) a[i * 2] = m->uv[i][0] * 0.5f + 0.25f, a[i * 2 + 1] = m->uv[i][1] * 0.5f + 0.25f;
            mesh_attr_changed(m, "UVNovo");
            undo_push(app, "f4i34: segundo mapa UV");
            int before = app->undo_pos;
            ok = app_texpaint_transfer_uv(app, "UVNovo") && fabsf(m->uv[0][0] - (old[0][0] * 0.5f + 0.25f)) < 1e-6f && app->undo_pos == before + 1;
            sm_log("f4i34: Transferir para outro mapa UV: o mapa novo virou o da malha%s", ok ? "" : "  ERRADO");
            if (ok) {
                app_undo_goto(app, before);
                m = &s->meshes[s->objects[cube].mesh];
                bool back = memcmp(m->uv, old, sizeof *old * m->loop_count) == 0;
                if (!back) ok = false;
                sm_log("f4i34: desfazer a transferência devolve o mapa UV de antes%s", back ? "" : "  ERRADO");
            }
        }
        if (!ok) bad++;
        free(old);
        stage = 9;
    }
    app_set_mode(app, MODE_OBJECT);
    app_undo_goto(app, base_pos);
    sm_log(bad ? "f4i34: FALHOU (%d coisa(s) fora do esperado)" : "f4i34: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
