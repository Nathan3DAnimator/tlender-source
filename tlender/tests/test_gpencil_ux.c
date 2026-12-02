// Grease Pencil usability (gpencil_ux.h): the decisions app_gpencil.c, ui_gpencil.c, input.c and view3d.c call. Included
// by test_gpencil.c (mode gpencil-uso).
#include "gpencil_ux.h"
#include "gpencil_shape.h"
#include "keymap.h"
#include "platform.h"
#include "vpaint.h"

// One stroke of two points on the active layer at `frame`, from world a to world b
static void gpu_line(Scene* s, int o, const View3D* v, int frame, bool autokey, vec3 a, vec3 b) {
    GpLiveStroke ls;
    memset(&ls, 0, sizeof ls);
    ls.object = o;
    ls.mat = s->objects[o].active_slot;
    gpt_sample(&ls, v, s, scene_gp_tool(s), a, -1.0f);
    gpt_sample(&ls, v, s, scene_gp_tool(s), b, -1.0f);
    gp_stroke_commit(s, &ls, frame, autokey, false, NULL);
    gp_live_free(&ls);
}

static void test_gpencil_ux_session(void) {
    printf("grease pencil: uso (Esc, caneta, modo, teclas)\n");
    CHECK(gpx_cancel_request(GPP_DRAW, true, false) == GPX_DISCARD, "Esc descarta o traço");
    CHECK(gpx_cancel_request(GPP_DRAW, false, true) == GPX_DISCARD, "botão direito descarta o traço");
    CHECK(gpx_cancel_request(GPP_ERASE, true, false) == GPX_STOP_ERASE, "Esc para a borracha (o apagado fica)");
    CHECK(gpx_cancel_request(GPP_DRAW, false, false) == GPX_GO_ON && gpx_cancel_request(GPP_NONE, true, true) == GPX_GO_ON,
          "sem pedido ou sem contato: segue");
    CHECK(gpx_contact_phase(GPP_DRAW, PLATFORM_PTR_ERASER) == GPP_ERASE, "ponta de borracha apaga");
    CHECK(gpx_contact_phase(GPP_DRAW, PLATFORM_PTR_PEN) == GPP_DRAW && gpx_contact_phase(GPP_ERASE, PLATFORM_PTR_MOUSE) == GPP_ERASE,
          "caneta e mouse seguem a ferramenta");
    CHECK(gpx_toggle_draw_mode(MODE_OBJECT) == MODE_PAINT_GPENCIL && gpx_toggle_draw_mode(MODE_PAINT_GPENCIL) == MODE_OBJECT,
          "Ctrl+Tab no Grease Pencil");
    CHECK(gpx_lost_stroke_msgid(40, 0) && !gpx_lost_stroke_msgid(40, 3) && !gpx_lost_stroke_msgid(0, 0), "traço perdido");
    CHECK(gpx_scaled_radius(20.0f, false) == 18.0f && fabsf(gpx_scaled_radius(18.0f, true) - 20.0f) < 1e-4f &&
              gpx_scaled_radius(1.0f, false) == 1.0f && gpx_scaled_radius(499.0f, true) == 500.0f,
          "[ e ]");

    // the keys of Blender 4.5.2's Draw Mode (blender_default.py, "Grease Pencil Paint Mode"); B stays free (Box Erase)
    Keymap km;
    keymap_default(&km);
    static const struct { int action; const char* chord; } keys[] = {
        { KM_GP_BLANK_FRAME, "Shift+I" }, { KM_GP_KEY_MENU, "I" }, { KM_GP_STRENGTH, "Shift+F" }, { KM_GP_RADIUS, "F" },
        { KM_GP_ERASE, "E" }, { KM_GP_MATERIAL_MENU, "U" }, { KM_GP_LAYER_MENU, "Y" }, { KM_GP_DRAW, "" },
        { KM_GP_BOX_ERASE, "B" },
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        char text[64] = "";
        if (km.chord[keys[i].action][0].key) keymap_format_chord(km.chord[keys[i].action][0], text, sizeof text);
        CHECK(strcmp(text, keys[i].chord) == 0, "tecla %s: \"%s\" (esperado \"%s\")",
              keymap_action_id((KmAction)keys[i].action), text, keys[i].chord);
    }
    CHECK(km.chord[KM_GP_SMALLER][0].key && km.chord[KM_GP_BIGGER][0].key, "[ e ] ligadas");
    for (int a = 0; a < KM_ACTION_COUNT; a++)
        if (keymap_action_context((KmAction)a) == KMC_GPENCIL) {
            int slot = 0, other = km.chord[a][0].key ? keymap_conflict(&km, (KmAction)a, 0, &slot) : -1;
            CHECK(other < 0, "conflito de %s com %s", keymap_action_id((KmAction)a), keymap_action_id((KmAction)other));
        }
}

static void test_gpencil_ux_seen(void) {
    printf("grease pencil: uso (plano de lado, traço escondido, objeto vazio)\n");
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    scene_update_world(&s);
    GpToolSettings* t = scene_gp_tool(&s);
    View3D v;
    gpt_px_view(&v);
    CHECK(gpx_plane_facing(&v, &s, &s.objects[o], t) > 0.99f && !gpx_plane_edge_on(&v, &s, &s.objects[o], t), "de frente");
    t->plane = GP_PLANE_TOP;
    CHECK(gpx_plane_edge_on(&v, &s, &s.objects[o], t), "plano Topo na vista de frente: de lado");
    t->plane = GP_PLANE_VIEW;
    CHECK(gpx_plane_facing(&v, &s, &s.objects[o], t) > 0.99f, "plano da Vista nunca fica de lado");
    t->plane = GP_PLANE_FRONT;
    v.ortho = false;
    view3d_axis_view(&v, 7, false); // from the top
    view3d_update(&v);
    CHECK(gpx_plane_edge_on(&v, &s, &s.objects[o], t), "plano Frente visto de cima");

    // an empty object, and one with nothing at the frame
    gpt_px_view(&v);
    CHECK(gpx_object_shows_nothing(&s, &s.objects[o]), "vazio");
    float cx = 0, cy = 0;
    view3d_project(&v, v3(0, 0, 0), &cx, &cy);
    CHECK(view3d_pick(&v, &s, cx + 5.0f, cy + 3.0f) == o, "clique na origem seleciona o objeto vazio");
    CHECK(view3d_pick(&v, &s, cx + 200.0f, cy + 100.0f) < 0, "longe não");
    int all[4];
    CHECK(view3d_pick_all(&v, &s, cx, cy, 12.0f, all, 4) == 1 && all[0] == o, "na lista de quem está sob o ponteiro");
    s.frame_current = 5;
    gpu_line(&s, o, &v, 5, false, v3(1, 0, 1), v3(2, 0, 1));
    CHECK(!gpx_object_shows_nothing(&s, &s.objects[o]) && view3d_pick(&v, &s, cx, cy) < 0, "com traço longe da origem");
    s.frame_current = 1;
    CHECK(gpx_object_shows_nothing(&s, &s.objects[o]) && view3d_pick(&v, &s, cx, cy) == o, "antes da primeira chave");
    s.frame_current = 5;

    CHECK(gpx_hidden_samples(12, 500) == 32 && gpx_hidden_samples(12, 5) == 5 && gpx_hidden_samples(0, 500) == 0,
          "pontos olhados");
    CHECK(gpx_hidden_samples(1000000, 500) == 6 && gpx_hidden_samples(4000000, 500) == 0 && gpx_hidden_samples(4000000, 1) == 1,
          "orçamento de raios: o soltar não paga uma cena pesada");
    // hidden inside the startup cube; not when in front of it, in X-ray or with the cube hidden
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    scene_evaluate(&s, -1);
    GpPoint pts[40];
    memset(pts, 0, sizeof pts);
    for (int i = 0; i < 40; i++) pts[i].co = v3(-0.5f + (float)i / 39.0f, 0.0f, 0.1f), pts[i].radius = 0.01f;
    int by = -1;
    float share = gpx_hidden_fraction(&s, &v, o, pts, 40, &by);
    CHECK(share > 0.99f && by == cube, "dentro do cubo: %g por %d", share, by);
    for (int i = 0; i < 40; i++) pts[i].co.y = -2.0f; // in front of it (the view looks along +Y)
    CHECK(gpx_hidden_fraction(&s, &v, o, pts, 40, &by) == 0.0f && by == -1, "na frente do cubo");
    for (int i = 0; i < 40; i++) pts[i].co = v3(-3.0f + 6.0f * (float)i / 39.0f, 0.0f, 0.1f); // a third behind its faces
    share = gpx_hidden_fraction(&s, &v, o, pts, 40, NULL);
    CHECK(share > 0.2f && share < GPX_HIDDEN_SHARE, "só um pedaço: %g", share);
    for (int i = 0; i < 40; i++) pts[i].co = v3(0.0f, 0.0f, 0.1f);
    v.xray = true;
    CHECK(gpx_hidden_fraction(&s, &v, o, pts, 40, NULL) == 0.0f, "no Raio-X nada esconde");
    v.xray = false;
    s.objects[cube].visible = false;
    CHECK(gpx_hidden_fraction(&s, &v, o, pts, 40, NULL) == 0.0f, "cubo oculto não esconde");
    scene_clear(&s);
}

static void test_gpencil_ux_keys(void) {
    printf("grease pencil: uso (chaves, outra camada, materiais, cor)\n");
    int live0 = gp_debug_live_drawings();
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    scene_update_world(&s);
    View3D v;
    gpt_px_view(&v);
    GpData* g = object_gpencil(&s, &s.objects[o]);
    int key = -1;
    CHECK(!gpx_edits_other_key(g, 10, false, false, &key), "sem chave: nada a avisar");
    CHECK(gpx_duplicate_key(g, 10) == GPX_KEY_NOTHING && gpx_delete_key(g, 10) == GPX_KEY_NOTHING, "sem desenho");
    gpu_line(&s, o, &v, 1, false, v3(-1, 0, 0), v3(1, 0, 0));
    CHECK(!gpx_edits_other_key(g, 1, false, false, &key), "no quadro da própria chave");
    CHECK(gpx_edits_other_key(g, 10, false, false, &key) && key == 1, "sem Auto Key no quadro 10: muda a chave 1");
    CHECK(!gpx_edits_other_key(g, 10, true, false, &key), "com Auto Key o lápis faz chave nova");
    key = -1;
    CHECK(gpx_edits_other_key(g, 10, true, true, &key) && key == 1, "a borracha não faz chave");

    CHECK(gpx_duplicate_key(g, 10) == GPX_KEY_DONE && g->layers[0].frame_count == 2 &&
              g->layers[0].frames[1].drawing == g->layers[0].frames[0].drawing,
          "duplicar a chave ativa compartilha o desenho");
    CHECK(gpx_duplicate_key(g, 10) == GPX_KEY_EXISTS && gpx_blank_key(g, 10) == GPX_KEY_EXISTS, "já há chave");
    CHECK(gpx_blank_key(g, 20) == GPX_KEY_DONE && g->layers[0].frames[2].drawing->stroke_count == 0, "em branco");
    CHECK(gpx_delete_key(g, 25) == GPX_KEY_DONE && g->layers[0].frame_count == 2, "apaga a chave mostrada");
    g->layers[0].lock = true;
    CHECK(gpx_blank_key(g, 30) == GPX_KEY_LOCKED && gpx_delete_key(g, 10) == GPX_KEY_LOCKED, "travada");
    CHECK(!gpx_edits_other_key(g, 30, false, false, &key), "travada: o aviso é o da camada");
    g->layers[0].lock = false;
    for (int r = GPX_KEY_EXISTS; r <= GPX_KEY_MEMORY; r++) CHECK(gpx_key_msgid((GpxKey)r)[0], "texto %d", r);
    CHECK(!gpx_key_msgid(GPX_KEY_DONE)[0], "feito não tem texto");

    // the eraser on the wrong layer
    float x = 0, y = 0;
    view3d_project(&v, v3(0, 0, 0), &x, &y);
    CHECK(gpx_other_layer_at(&s, o, &v, 1, x, y, 10.0f) == -1, "a camada ativa não conta");
    gp_layer_add(g, "Cima");
    CHECK(gpx_other_layer_at(&s, o, &v, 1, x, y, 10.0f) == 0, "há traço na camada de baixo");
    CHECK(gpx_other_layer_at(&s, o, &v, 1, x, y + 80.0f, 10.0f) == -1, "longe do traço");
    g->layers[0].hide = true;
    CHECK(gpx_other_layer_at(&s, o, &v, 1, x, y, 10.0f) == -1, "camada oculta não conta");
    g->layers[0].hide = false;
    g->layer_active = 0;

    // a new color in one step: the strokes drawn keep theirs
    int black = object_active_material(&s, &s.objects[o]);
    int shown = gpx_material_strokes(&s, black);
    CHECK(shown >= 1, "traços do Black: %d", shown);
    s.materials[black].gp.stroke_rgba[0] = 0.25f;
    int m = gpx_new_material(&s, o, GPX_MAT_COPY);
    CHECK(m >= 0 && m != black && s.objects[o].slot_count == 2 && s.objects[o].active_slot == 1 &&
              object_active_material(&s, &s.objects[o]) == m && s.materials[m].is_gpencil &&
              s.materials[m].gp.stroke_rgba[0] == 0.25f,
          "material novo, copiado, no segundo slot");
    CHECK(gpx_material_strokes(&s, m) == 0 && gpx_material_strokes(&s, black) == shown, "os traços feitos ficam");
    gpu_line(&s, o, &v, 1, false, v3(-1, 0, 1), v3(1, 0, 1));
    CHECK(gpx_material_strokes(&s, m) == 1, "o próximo traço usa o novo");
    int fill = gpx_new_material(&s, o, GPX_MAT_FILL);
    CHECK(fill >= 0 && !s.materials[fill].gp.show_stroke && s.materials[fill].gp.show_fill, "só preenchimento");
    int line = gpx_new_material(&s, o, GPX_MAT_STROKE);
    CHECK(line >= 0 && s.materials[line].gp.show_stroke && !s.materials[line].gp.show_fill, "só traço");
    int slots = s.objects[o].slot_count;
    s.objects[o].mat_slots[s.objects[o].active_slot] = -1;
    CHECK(gpx_new_material(&s, o, GPX_MAT_COPY) >= 0 && s.objects[o].slot_count == slots, "slot vazio é ocupado");

    // colors: the picker shows what the stroke shows, and writing it back is exact
    float lin[3] = { 0.0f, 0.2140411f, 1.0f }, ui[3], back[3];
    gpx_color_to_ui(lin, ui);
    CHECK(fabsf(ui[1] - 0.5f) < 1e-4f && ui[0] == 0.0f && fabsf(ui[2] - 1.0f) < 1e-5f, "linear 0,214 aparece 0,5: %g", ui[1]);
    gpx_color_from_ui(ui, back);
    CHECK(fabsf(back[0]) < 1e-6f && fabsf(back[1] - lin[1]) < 1e-6f && fabsf(back[2] - 1.0f) < 1e-5f, "ida e volta");
    for (int i = 0; i < 256; i++) {
        float c[3] = { (float)i / 255.0f, 0, 0 }, l[3], c2[3];
        gpx_color_from_ui(c, l);
        gpx_color_to_ui(l, c2);
        if (fabsf(c2[0] - c[0]) > 1e-4f) CHECK(false, "ida e volta do hexadecimal %d: %g", i, c2[0] * 255.0f);
    }
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento");
}

static void test_gpencil_ux_template(void) {
    printf("grease pencil: uso (Animação 2D e Na frente)\n");
    int live0 = gp_debug_live_drawings();
    static Scene s;
    int o = gpx_scene_init_2d(&s);
    CHECK(o >= 0 && s.active == o && strcmp(s.objects[o].name, "Stroke") == 0, "objeto Stroke ativo");
    int meshes = 0, cameras = 0;
    for (int i = 0; i < s.object_count; i++) {
        meshes += object_has_mesh(&s.objects[i]);
        cameras += s.objects[i].type == OBJ_CAMERA;
    }
    int cam = render_find_camera(&s);
    CHECK(!meshes && cameras == 1 && cam >= 0, "sem cubo, uma câmera");
    CHECK(cam >= 0 && fabsf(s.objects[cam].loc.y + 12.0f) < 1e-4f && fabsf(s.objects[cam].rot.x - TL_DEG2RAD(90.0f)) < 1e-5f,
          "câmera de frente em (0, -12, 0)");
    CHECK(s.render.view_transform == VIEW_STANDARD && fabsf(s.render.world_color[0] - 0.951267f) < 1e-5f,
          "Standard e mundo branco");
    const GpData* g = object_gpencil_c(&s, &s.objects[o]);
    CHECK(g && g->layer_count == 2 && strcmp(g->layers[0].name, "Fills") == 0 && strcmp(g->layers[1].name, "Lines") == 0 &&
              g->layer_active == 1 && g->layers[1].frame_count == 1 && g->layers[1].frames[0].frame == 1 &&
              g->layers[0].frame_count == 1 && g->layers[1].use_onion,
          "camadas Fills e Lines (ativa), chave no quadro 1");
    const Object* ob = &s.objects[o];
    CHECK(ob->slot_count == 3 && ob->active_slot == 0 && s.material_count == 3, "três materiais: %d", s.material_count);
    CHECK(scene_find_gp_material(&s, "Solid Stroke") == ob->mat_slots[0] && scene_find_gp_material(&s, "Black") < 0 &&
              !s.materials[ob->mat_slots[2]].gp.show_stroke && s.materials[ob->mat_slots[2]].gp.show_fill,
          "Solid Stroke ativo e Solid Fill só preenchimento");
    View3D v;
    view3d_init(&v);
    gpx_view_2d(&v);
    CHECK(v.shading == VP_SOLID && v.shade.background == SHADING_BG_WORLD && !v.show_grid && v.show_gp_onion,
          "vista com o fundo do mundo, sem grade");

    // In Front goes to the file as a 4th field, only when on, and comes back
    GpData* gm = object_gpencil(&s, &s.objects[o]);
    for (int front = 0; front < 2; front++) {
        gm->in_front = front != 0;
        FILE* f = fopen("gpencil_in_front.txt", "wb+");
        CHECK(f != NULL, "arquivo");
        if (!f) break;
        gp_data_write_text(f, gm);
        rewind(f);
        char first[128] = "";
        CHECK(fgets(first, sizeof first, f) != NULL, "primeira linha");
        CHECK(strcmp(first, front ? "gpencil 2 1 0 1\n" : "gpencil 2 1 0\n") == 0, "linha: %s", first);
        rewind(f);
        GpData read;
        CHECK(gp_data_init(&read), "slot");
        read.in_front = !front;
        CHECK(gp_data_read_text(f, &read) && read.in_front == (front != 0), "Na frente de ida e volta (%d)", front);
        gp_data_free(&read);
        fclose(f);
    }
    remove("gpencil_in_front.txt");
    GpData copy;
    CHECK(gp_data_copy(&copy, gm) && copy.in_front, "undo guarda");
    gp_data_free(&copy);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento");
}

// The 2D Animation tab's "Criar projeto 2D" on a scene the user has: everything stays, the template's setup is added
static void test_gpencil_ux_project(void) {
    printf("grease pencil: uso (aba 2D Animation: Criar projeto 2D na cena atual)\n");
    int live0 = gp_debug_live_drawings();
    static Scene s;
    scene_init_default(&s); // the cube, the camera and the light
    s.frame_start = 5;
    int n0 = s.object_count, m0 = s.material_count;
    static char names[16][64];
    ObjectType types[16];
    vec3 locs[16];
    for (int i = 0; i < n0 && i < 16; i++) {
        snprintf(names[i], sizeof names[i], "%s", s.objects[i].name);
        types[i] = s.objects[i].type;
        locs[i] = s.objects[i].loc;
    }
    float world0[3];
    memcpy(world0, s.render.world_color, sizeof world0);
    int view0 = s.render.view_transform;
    CHECK(!gpx_scene_has_gpencil(&s), "cena padrão sem Grease Pencil: a aba oferece Criar projeto 2D");
    int o = gpx_scene_add_2d(&s);
    CHECK(o >= 0 && gpx_scene_has_gpencil(&s), "projeto criado");
    if (o < 0) {
        scene_clear(&s);
        return;
    }
    bool kept = s.object_count == n0 + 2;
    for (int i = 0; i < n0 && i < 16 && kept; i++)
        kept = strcmp(s.objects[i].name, names[i]) == 0 && s.objects[i].type == types[i] &&
               fabsf(s.objects[i].loc.x - locs[i].x) + fabsf(s.objects[i].loc.y - locs[i].y) + fabsf(s.objects[i].loc.z - locs[i].z) < 1e-6f;
    CHECK(kept, "os %d objetos do usuário ficam (nomes, tipos, posições); só 2 novos (%d)", n0, s.object_count);
    CHECK(memcmp(world0, s.render.world_color, sizeof world0) == 0 && s.render.view_transform == view0,
          "o mundo e a transformação de vista da cena não mudam");
    CHECK(s.active == o && s.objects[o].selected && strcmp(s.objects[o].name, "Stroke") == 0, "Stroke ativo e selecionado");
    int cam = scene_camera_object(&s);
    CHECK(cam >= n0 && strcmp(s.objects[cam].name, "Camera 2D") == 0 && fabsf(s.objects[cam].loc.y + 12.0f) < 1e-4f &&
              fabsf(s.objects[cam].rot.x - TL_DEG2RAD(90.0f)) < 1e-5f,
          "câmera de frente nova, a da cena");
    const GpData* g = object_gpencil_c(&s, &s.objects[o]);
    CHECK(g && g->layer_count == 2 && strcmp(g->layers[0].name, "Fills") == 0 && strcmp(g->layers[1].name, "Lines") == 0 &&
              g->layer_active == 1 && g->layers[1].frame_count == 1 && g->layers[1].frames[0].frame == 5,
          "camadas Fills e Lines (ativa), chave no primeiro quadro da cena");
    const Object* ob = &s.objects[o];
    CHECK(ob->slot_count == 3 && s.material_count == m0 + 3 && scene_find_gp_material(&s, "Black") < 0 &&
              ob->mat_slots[0] == scene_find_gp_material(&s, "Solid Stroke") && ob->mat_slots[1] == scene_find_gp_material(&s, "Red Stroke") &&
              ob->mat_slots[2] == scene_find_gp_material(&s, "Solid Fill") && !s.materials[ob->mat_slots[2]].gp.show_stroke,
          "três materiais novos, nenhum do usuário tocado (%d -> %d)", m0, s.material_count);
    const GpToolSettings* t = scene_gp_tool(&s);
    CHECK(t && t->plane == GP_PLANE_FRONT, "plano de desenho Frente");
    View3D v;
    view3d_init(&v);
    gpx_view_2d_paper(&v);
    CHECK(v.shading == VP_SOLID && v.shade.background == SHADING_BG_VIEWPORT && v.shade.background_color[0] > 0.9f && !v.show_grid,
          "papel branco da vista, sem grade");
    // once more (the user deleted the drawing and asked again): the materials of those names are reused
    int m1 = s.material_count;
    CHECK(gpx_scene_add_2d(&s) >= 0 && s.material_count == m1 && s.object_count == n0 + 4, "de novo: reaproveita os materiais");
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento");
}

static void test_gpencil_ux_bar(void) {
    printf("grease pencil: uso (barra de toque)\n");
    int n = 0, seen[GPX_BAR_COUNT] = { 0 };
    const GpxBar* bar = gpx_bar_layout(&n);
    for (int i = 0; i < n; i++) {
        seen[bar[i]]++;
        CHECK(bar[i] == GPX_BAR_GAP || (gpx_bar_label_msgid(bar[i])[0] && gpx_bar_tip_msgid(bar[i])[0]), "botão %d com texto",
              (int)bar[i]);
    }
    int ns = 0;
    const GpxBar* shape = gpx_shape_bar_layout(GP_SHAPE_LINE, &ns);
    for (int i = 0; i < ns; i++) {
        seen[shape[i]]++;
        CHECK(shape[i] == GPX_BAR_GAP || (gpx_bar_label_msgid(shape[i])[0] && gpx_bar_tip_msgid(shape[i])[0]),
              "botão %d da forma com texto", (int)shape[i]);
    }
    CHECK(ns == 6 && shape[0] == GPX_BAR_SHAPE_CONFIRM && shape[1] == GPX_BAR_SHAPE_CANCEL && shape[2] == GPX_BAR_SHAPE_EXTRUDE,
          "Confirmar, Cancelar e Estender primeiro");
    for (int k = 0; k < GP_SHAPE_COUNT; k++) {
        int nk = 0, extend = 0;
        const GpxBar* b = gpx_shape_bar_layout(k, &nk);
        for (int i = 0; i < nk; i++) extend += b[i] == GPX_BAR_SHAPE_EXTRUDE;
        int has = k == GP_SHAPE_LINE || k == GP_SHAPE_ARC || k == GP_SHAPE_CURVE; // a Polyline grows by tapping
        CHECK(extend == has && nk == 5 + has && b[0] == GPX_BAR_SHAPE_CONFIRM && b[nk - 1] == GPX_BAR_GAP,
              "barra da forma %d", k);
    }
    // while a shape waits, the view's keys confirm it and still move the view
    int nav = 0, found = 0;
    const int* acts = gpx_shape_nav_actions(&nav);
    static const int want[] = { KM_VIEW_FRONT, KM_VIEW_BACK, KM_VIEW_RIGHT, KM_VIEW_LEFT, KM_VIEW_TOP, KM_VIEW_BOTTOM,
                                KM_VIEW_PERSP_ORTHO, KM_VIEW_CAMERA, KM_VIEW_ORBIT_LEFT, KM_VIEW_ORBIT_RIGHT,
                                KM_VIEW_ORBIT_UP, KM_VIEW_ORBIT_DOWN, KM_VIEW_SELECTED, KM_VIEW_ALL, KM_LOCAL_VIEW };
    for (size_t w = 0; w < sizeof want / sizeof want[0]; w++)
        for (int i = 0; i < nav; i++)
            if (acts[i] == want[w]) { found++; break; }
    CHECK(found == (int)(sizeof want / sizeof want[0]) && nav == found, "teclas da vista: %d de %d", found, nav);
    // past the first piece the buttons stay while a point is being placed (they don't jump under the finger)
    static GpShape chained;
    gp_shape_begin(&chained, GP_SHAPE_POLYLINE, 0, 0);
    chained.chained = true;
    CHECK(gpx_shape_bar_shown(GPP_SHAPE, &chained), "os botões ficam");
    for (int b = GPX_BAR_COLOR; b < GPX_BAR_COUNT; b++) CHECK(seen[b] == 1, "botão %d uma vez: %d", b, seen[b]);
    GpToolSettings t;
    gp_tool_settings_default(&t);
    CHECK(gpx_bar_adjust(&t, GPX_BAR_RADIUS_UP) && t.radius_px > 20.0f && t.erase_radius_px == 30.0f, "raio do lápis");
    t.tool = GP_TOOL_ERASE;
    float pencil = t.radius_px;
    CHECK(gpx_bar_adjust(&t, GPX_BAR_RADIUS_DOWN) && fabsf(t.erase_radius_px - 27.0f) < 1e-4f && t.radius_px == pencil,
          "com a borracha, o raio dela");
    for (int i = 0; i < 12; i++) gpx_bar_adjust(&t, GPX_BAR_STRENGTH_UP);
    CHECK(t.strength == 1.0f, "força até 1");
    for (int i = 0; i < 12; i++) gpx_bar_adjust(&t, GPX_BAR_STRENGTH_DOWN);
    CHECK(t.strength == 0.0f, "força até 0");
    CHECK(!gpx_bar_adjust(&t, GPX_BAR_EXIT), "os outros não são do pincel");
}

// Slice E1: what a press may start, which keyframe an erase tells about, and the box eraser's gestures
static void test_gpencil_ux_erase(void) {
    printf("grease pencil: uso (borracha de caixa e camadas)\n");
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gp_layer_add(g, "Cima");
    g->layer_active = 1;
    g->layers[1].lock = true;
    CHECK(gpx_press_refusal(g, false, false) == GP_REFUSE_LOCKED, "lápis: camada ativa travada");
    CHECK(gpx_press_refusal(g, true, true) == GP_REFUSE_LOCKED, "borracha da camada ativa, travada");
    CHECK(gpx_press_refusal(g, true, false) == GP_OK, "borracha em todas: a trava da ativa não impede");
    g->layers[1].lock = false, g->layers[1].hide = true;
    CHECK(gpx_press_refusal(g, false, false) == GP_REFUSE_HIDDEN && gpx_press_refusal(g, true, false) == GP_OK, "oculta");
    // a press is judged by what the pointer is: the pen upside down is the eraser, whatever the tool ("Active Layer" off)
    for (int hidden = 0; hidden < 2; hidden++) {
        g->layers[1].lock = !hidden, g->layers[1].hide = hidden != 0;
        int why = -1;
        CHECK(gpx_contact_resolve(g, GPP_ERASE, false, PLATFORM_PTR_MOUSE, &why) == GPP_ERASE, "Ctrl apaga com a ativa %s",
              hidden ? "oculta" : "travada");
        CHECK(gpx_contact_resolve(g, GPP_DRAW, false, -1, &why) == GPP_NONE && why != GP_OK,
              "sem o tipo do ponteiro: o lápis é recusado");
        CHECK(gpx_contact_resolve(g, GPP_DRAW, false, PLATFORM_PTR_ERASER, &why) == GPP_ERASE && why == GP_OK,
              "a ponta de borracha apaga");
        CHECK(gpx_contact_resolve(g, GPP_SHAPE, false, PLATFORM_PTR_ERASER, &why) == GPP_ERASE, "também com uma forma");
        CHECK(gpx_contact_resolve(g, GPP_DRAW, false, PLATFORM_PTR_PEN, &why) == GPP_NONE &&
                  why == (hidden ? GP_REFUSE_HIDDEN : GP_REFUSE_LOCKED),
              "a ponta de escrever continua recusada");
        CHECK(gpx_contact_resolve(g, GPP_DRAW, true, PLATFORM_PTR_ERASER, &why) == GPP_NONE && why != GP_OK,
              "só a ativa: a borracha também é recusada");
    }
    g->layers[1].lock = g->layers[1].hide = false;
    int ok = -1;
    CHECK(gpx_contact_resolve(g, GPP_DRAW, false, PLATFORM_PTR_PEN, &ok) == GPP_DRAW && ok == GP_OK, "camada livre: desenha");
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    gp_layer_frame_insert(&g->layers[1], 5, GP_KEY_KEYFRAME, NULL);
    int key = -1;
    CHECK(!gpx_erased_other_key(g, 5, false, &key), "uma camada tem a chave do quadro: não se sabe qual mudou");
    CHECK(!gpx_erased_other_key(g, 9, false, &key), "chaves diferentes: nada a dizer");
    CHECK(gpx_erased_other_key(g, 9, true, &key) && key == 5, "só a ativa: %d", key);
    g->layers[1].lock = true;
    CHECK(gpx_erased_other_key(g, 9, false, &key) && key == 1, "só uma editável: %d", key);
    g->layers[1].lock = false;
    CHECK(gpx_cancel_request(GPP_BOX_ERASE, true, false) == GPX_DISCARD &&
              gpx_cancel_request(GPP_BOX_ERASE, false, true) == GPX_DISCARD,
          "Esc e botão direito cancelam a caixa");
    scene_clear(&s);
}

static void test_gpencil_ux(void) {
    test_gpencil_ux_erase();
    test_gpencil_ux_bar();
    test_gpencil_ux_session();
    test_gpencil_ux_seen();
    test_gpencil_ux_keys();
    test_gpencil_ux_template();
    test_gpencil_ux_project();
}
