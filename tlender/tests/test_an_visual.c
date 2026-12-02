// Tests of the animator's visualization and physics help (item AN-D of the animation review; drawover.h,
// anim_visual.h; included by test_core.c, `tlender_tests an-visual` runs only these): the 2D drawings by frame (keys,
// holds, layers, the eraser, the onion neighbors, the .tlend round trip, the playblast's raster), the ghosts only on
// keyed frames and in a range, the arc tracker's positions against the deformed mesh, the spacing chart changing the
// handles as expected, and the ballistic path the trajectory fix makes the center of mass follow.
#include "anim_visual.h"
#include "drawover.h"

static void anv_line(Drawover* d, int key, float x0, float y0, float x1, float y1) {
    const float col[4] = { 1, 0, 0, 1 };
    float p[4] = { x0, y0, x1, y1 };
    drawover_stroke_add(d, key, DRAW_LINE, DRAW_SPACE_CAMERA, col, 0.01f, p, NULL, 2, NULL);
}

static void test_anv_drawover(void) {
    printf("AN-D: desenho 2D por quadro\n");
    Drawover d;
    drawover_init(&d);
    CHECK(d.layer_count == 1 && drawover_empty(&d) && drawover_key_visible(&d, 0, 1) < 0, "começa com uma camada e sem desenho");
    // a stroke at frame 5 makes a key there (until the next key); another at 10
    int k5 = drawover_key_for_drawing(&d, 0, 5, 0);
    anv_line(&d, k5, 0.1f, 0.1f, 0.9f, 0.9f);
    int k10 = drawover_key_for_drawing(&d, 0, 10, 0);
    anv_line(&d, k10, 0.2f, 0.2f, 0.3f, 0.3f);
    anv_line(&d, k10, 0.5f, 0.5f, 0.6f, 0.6f);
    CHECK(d.key_count == 2 && d.stroke_count == 3, "duas keys, três traços (%d, %d)", d.key_count, d.stroke_count);
    CHECK(drawover_visible_count(&d, 4) == 0 && drawover_visible_count(&d, 5) == 1 && drawover_visible_count(&d, 9) == 1 &&
              drawover_visible_count(&d, 10) == 2 && drawover_visible_count(&d, 500) == 2,
          "antes da primeira key nada; a key vale até a próxima (4:%d 5:%d 9:%d 10:%d 500:%d)", drawover_visible_count(&d, 4),
          drawover_visible_count(&d, 5), drawover_visible_count(&d, 9), drawover_visible_count(&d, 10), drawover_visible_count(&d, 500));
    // a hold: the key of 10 shows only 3 frames; drawing inside the interval goes into it, after it makes a new key
    k10 = drawover_key_find(&d, 0, 10);
    d.keys[k10].hold = 3;
    CHECK(drawover_visible_count(&d, 12) == 2 && drawover_visible_count(&d, 13) == 0, "intervalo de 3 quadros: 12 mostra, 13 não");
    CHECK(drawover_key_for_drawing(&d, 0, 11, 0) == k10 && d.key_count == 2, "desenhar dentro do intervalo vai para a mesma key");
    int k15 = drawover_key_for_drawing(&d, 0, 15, 1);
    CHECK(k15 >= 0 && d.key_count == 3 && d.keys[k15].frame == 15 && d.keys[k15].hold == 1, "fora do intervalo: key nova no quadro");
    // one frame only (hold 1) with a drawing; the empty key at 15 then shows nothing
    anv_line(&d, drawover_key_find(&d, 0, 15), 0, 0, 1, 1);
    CHECK(drawover_visible_count(&d, 15) == 1 && drawover_visible_count(&d, 16) == 0, "key de um quadro só");
    // neighbors (the onion)
    int fr[4];
    int nb = drawover_key_neighbors(&d, 0, 15, -1, fr, 4);
    int na = drawover_key_neighbors(&d, 0, 5, 1, fr + 2, 2);
    CHECK(nb == 2 && fr[0] == 10 && fr[1] == 5 && na == 2 && fr[2] == 10 && fr[3] == 15, "vizinhas para o onion: antes 10, 5; depois 10, 15");
    // layers: a second layer has its own keys; hiding it hides its drawing
    int l1 = drawover_layer_add(&d, "Notas");
    int kl = drawover_key_for_drawing(&d, l1, 1, 0);
    const float blue[4] = { 0, 0, 1, 0.5f };
    float tp[2] = { 0.4f, 0.4f };
    drawover_stroke_add(&d, kl, DRAW_TEXT, DRAW_SPACE_VIEW, blue, 0.03f, tp, NULL, 1, "arco aqui");
    CHECK(l1 == 1 && drawover_visible_count(&d, 6) == 2, "camada 2 soma o texto dela (%d)", drawover_visible_count(&d, 6));
    d.layers[l1].hide = true;
    CHECK(drawover_visible_count(&d, 6) == 1, "camada oculta não aparece");
    d.layers[l1].hide = false;
    // the eraser: a freehand stroke split in two by erasing its middle; a line under the eraser goes whole
    int k20 = drawover_key_for_drawing(&d, 0, 20, 0);
    float pts[22];
    float prs[11];
    for (int i = 0; i < 11; i++) pts[i * 2] = 0.1f + 0.08f * (float)i, pts[i * 2 + 1] = 0.5f, prs[i] = 0.5f + 0.05f * (float)i;
    const float red[4] = { 1, 0, 0, 1 };
    drawover_stroke_add(&d, k20, DRAW_FREEHAND, DRAW_SPACE_CAMERA, red, 0.005f, pts, prs, 11, NULL);
    anv_line(&d, k20, 0.1f, 0.9f, 0.9f, 0.9f);
    int before = drawover_visible_count(&d, 20);
    int changed = drawover_erase(&d, 0, 20, 0.5f, 0.5f, 0.05f, 1.0f);
    int after = drawover_visible_count(&d, 20);
    int pieces = 0, total_pts = 0;
    for (int i = 0; i < d.stroke_count; i++)
        if (d.strokes[i].frame == 20 && d.strokes[i].kind == DRAW_FREEHAND) pieces++, total_pts += d.strokes[i].count;
    CHECK(changed == 1 && pieces == 2 && total_pts == 10 && after == before + 1, "borracha no meio: o traço vira dois (%d pedaços, %d pontos)", pieces,
          total_pts);
    changed = drawover_erase(&d, 0, 20, 0.5f, 0.9f, 0.02f, 1.0f);
    CHECK(changed == 1 && drawover_visible_count(&d, 20) == after - 1, "borracha sobre a linha: ela sai inteira");
    d.layers[0].lock = true;
    CHECK(drawover_erase(&d, 0, 20, 0.2f, 0.5f, 0.2f, 1.0f) == 0, "camada travada: a borracha não apaga");
    d.layers[0].lock = false;
    // moving and removing keys
    CHECK(drawover_key_move(&d, drawover_key_find(&d, 0, 5), 3) && drawover_key_stroke_count(&d, drawover_key_find(&d, 0, 3)) == 1 &&
              drawover_key_find(&d, 0, 5) < 0,
          "mover a key leva os traços");
    CHECK(!drawover_key_move(&d, drawover_key_find(&d, 0, 3), 10), "não move por cima de outra key");
    // the file: a scene with the drawings saved and read back
    Scene s;
    scene_init_empty(&s);
    s.drawover = malloc(sizeof *s.drawover);
    CHECK(s.drawover && drawover_copy(s.drawover, &d), "cópia profunda (o desfazer usa)");
    if (s.drawover) s.drawover->onion = true, s.drawover->onion_before = 2, s.drawover->in_playblast = false;
    char path[64] = "tlender_test_anvisual.tlend", err[256] = "";
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    Scene l;
    ok = ok && scene_load_file(&l, &v, path, err, sizeof err);
    CHECK(ok && l.drawover, "salvo e lido com os desenhos (%s)", err);
    if (ok && l.drawover) {
        const Drawover* a = s.drawover;
        const Drawover* b = l.drawover;
        bool same = a->layer_count == b->layer_count && a->key_count == b->key_count && a->stroke_count == b->stroke_count &&
                    b->onion && b->onion_before == 2 && !b->in_playblast && strcmp(b->layers[1].name, "Notas") == 0;
        float worst = 0.0f;
        for (int k = 0; same && k < a->key_count; k++)
            same = a->keys[k].layer == b->keys[k].layer && a->keys[k].frame == b->keys[k].frame && a->keys[k].hold == b->keys[k].hold;
        for (int i = 0; same && i < a->stroke_count; i++) {
            const DrawStroke *x = &a->strokes[i], *y = &b->strokes[i];
            same = x->layer == y->layer && x->frame == y->frame && x->kind == y->kind && x->space == y->space && x->count == y->count &&
                   (x->pressure != NULL) == (y->pressure != NULL) && strcmp(x->text, y->text) == 0;
            for (int p = 0; same && p < x->count * 2; p++) worst = fmaxf(worst, fabsf(x->pts[p] - y->pts[p]));
            for (int p = 0; same && x->pressure && p < x->count; p++) worst = fmaxf(worst, fabsf(x->pressure[p] - y->pressure[p]));
            for (int c = 0; same && c < 4; c++) worst = fmaxf(worst, fabsf(x->color[c] - y->color[c]));
        }
        CHECK(same && worst < 1e-6f, "ida e volta: camadas, keys, intervalos, traços, pressão e texto iguais (erro %g)", worst);
        for (int f = 0; f <= 25; f++)
            if (drawover_visible_count(a, f) != drawover_visible_count(b, f)) same = false;
        CHECK(same, "o mesmo desenho em cada quadro depois de ler");
        scene_clear(&l);
    }
    // a scene without drawings writes nothing new
    Scene e;
    scene_init_empty(&e);
    ok = scene_save_file(&e, &v, path, err, sizeof err);
    FILE* f = ok ? fopen(path, "rb") : NULL;
    bool has = false;
    char line[256];
    while (f && fgets(line, sizeof line, f)) has = has || strncmp(line, "drawover", 8) == 0;
    if (f) fclose(f);
    CHECK(ok && !has, "cena sem desenho: o arquivo não ganha a linha");
    scene_clear(&e);
    remove(path);
    // the playblast's raster: the line of frame 10 over a black image
    int W = 64, H = 64;
    uint8_t* img = calloc((size_t)W * H * 4, 1);
    int painted = img ? drawover_render_rgba(&d, 10, img, W, H) : 0;
    // the two lines of the key of 10 and the text of the second layer; the stroke from (0.2, 0.2) to (0.3, 0.3): the
    // pixel at 0.25 is red, a corner stays black
    int cx = (int)(0.25f * W), cy = (int)(0.25f * H);
    CHECK(img && painted == 3 && img[(cy * W + cx) * 4] > 200 && img[(cy * W + cx) * 4 + 1] < 40 && img[(2 * W + 60) * 4] == 0,
          "o playblast pinta os traços do quadro (%d traços, pixel %d)", painted, img ? img[(cy * W + cx) * 4] : -1);
    free(img);
    scene_clear(&s);
    drawover_free(&d);
}

static void test_anv_ghosts(void) {
    printf("AN-D: fantasmas só nos quadros com key, passo e intervalo\n");
    Scene s;
    scene_init_empty(&s);
    int e = scene_add_empty(&s, v3(0, 0, 0));
    const int keys[4] = { 1, 5, 9, 20 };
    for (int i = 0; i < 4; i++) {
        s.objects[e].loc = v3((float)i, 0, 0);
        anim_key_object(&s, e, (float)keys[i], KEY_LOC, 0, 0);
    }
    GhostSettings g;
    memset(&g, 0, sizeof g);
    g.mode = GHOST_STEP, g.before = 2, g.after = 2, g.step = 2;
    int fr[64];
    float off[64];
    int n = ghost_frames_compute(&s, e, &g, 10, fr, off, 64);
    CHECK(n == 4 && fr[0] == 6 && fr[1] == 8 && fr[2] == 12 && fr[3] == 14 && off[0] == -4.0f && off[3] == 4.0f, "passo 2: 6, 8, 12, 14");
    g.only_keys = true;
    n = ghost_frames_compute(&s, e, &g, 10, fr, off, 64);
    CHECK(n == 3 && fr[0] == 5 && fr[1] == 9 && fr[2] == 20 && off[2] == 10.0f, "só keys: 5, 9 antes e 20 depois (%d)", n);
    g.mode = GHOST_RANGE, g.range_start = 1, g.range_end = 12, g.step = 1;
    n = ghost_frames_compute(&s, e, &g, 9, fr, off, 64);
    CHECK(n == 2 && fr[0] == 1 && fr[1] == 5, "intervalo 1 a 12, só keys, o quadro atual (9) fora: 1, 5 (%d)", n);
    g.only_keys = false, g.step = 4;
    n = ghost_frames_compute(&s, e, &g, 9, fr, off, 64);
    CHECK(n == 2 && fr[0] == 1 && fr[1] == 5, "intervalo a cada 4: 1, 5 (o 9 é o quadro atual) (%d)", n);
    g.only_keys = true; // only keys with a step > 1 still takes every key of the range
    n = ghost_frames_compute(&s, e, &g, 2, fr, off, 64);
    CHECK(n == 3 && fr[0] == 1 && fr[1] == 5 && fr[2] == 9, "intervalo, só keys, passo 4: todas as keys do intervalo");
    scene_clear(&s);
}

// An armature whose bone moves 2 up from frame 1 to 11 (linear), a plane deformed by it, and a mesh parented to nothing.
static void anv_rig_scene(Scene* s, int* arm, int* plane) {
    scene_init_empty(s);
    *arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[*arm]);
    *plane = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    Object* po = &s->objects[*plane];
    Mesh* m = &s->meshes[po->mesh];
    int g = mesh_vgroup_add(m, a->bones[0].name);
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, g, v, 1.0f);
    mesh_weights_changed(m);
    po->deform_modifier = true;
    po->deform_armature = *arm;
    a = object_armature(s, &s->objects[*arm]);
    a->bones[0].loc = v3(0, 0, 0);
    anim_key_bone(s, *arm, 0, 1.0f, KEY_LOC, 0, 0);
    a->bones[0].loc = v3(0, 0, 2);
    anim_key_bone(s, *arm, 0, 11.0f, KEY_LOC, 0, 0);
    Action* act = anim_object_action(s, *arm, 0, false);
    for (int c = 0; c < act->curve_count; c++)
        for (int k = 0; k < act->curves[c].count; k++) act->curves[c].keys[k].interp = INTERP_LINEAR;
    s->frame_current = 6;
    anim_evaluate_scene(s, 6.0f);
    scene_evaluate(s, -1);
}

static void test_anv_arc(void) {
    printf("AN-D: rastreador de arcos (vértice da malha deformada)\n");
    Scene s;
    int arm, plane;
    anv_rig_scene(&s, &arm, &plane);
    vec3 track[11];
    bool ok = arc_vertex_track(&s, plane, 2, 1, 11, -1, track);
    CHECK(ok, "trilha do vértice 2 nos quadros 1 a 11");
    // against the deformed mesh evaluated frame by frame
    float worst = 0.0f;
    for (int f = 1; ok && f <= 11; f++) {
        anim_evaluate_scene(&s, (float)f);
        scene_evaluate(&s, -1);
        const Mesh* m = object_eval_mesh(&s, &s.objects[plane]);
        vec3 p = mat4_mul_point(object_matrix(&s.objects[plane]), m->co[2]);
        worst = fmaxf(worst, v3_len(v3_sub(p, track[f - 1])));
    }
    anim_evaluate_scene(&s, 6.0f);
    scene_evaluate(&s, -1);
    CHECK(ok && worst < 1e-5f, "as posições da trilha são as da malha deformada em cada quadro (erro %g)", worst);
    // linear keys: equal spacing, 0.2 per frame
    float d0 = v3_len(v3_sub(track[1], track[0])), d9 = v3_len(v3_sub(track[10], track[9])), whole = v3_len(v3_sub(track[10], track[0]));
    CHECK(nearf(d0, 0.2f, 1e-4f) && nearf(d9, 0.2f, 1e-4f) && nearf(whole, 2.0f, 1e-4f), "espaçamento igual nas keys lineares (%g, %g, %g)", d0, d9, whole);
    int target = -1, bone = -2;
    CHECK(arc_vertex_driver(&s, plane, 2, &target, &bone) && target == arm && bone == 0, "o vértice é movido pelo osso 0 da armature");
    const Mesh* em = object_eval_mesh(&s, &s.objects[plane]);
    vec3 p3 = mat4_mul_point(object_matrix(&s.objects[plane]), em->co[3]);
    CHECK(arc_nearest_vertex(&s, plane, v3_add(p3, v3(0.01f, 0, 0))) == 3, "o vértice mais perto do clique");
    // dragging the key of frame 11 (what the interface does): the bone moves by the same amount, the vertex follows
    vec3 drv = motion_trail_point(&s, arm, 0);
    anim_evaluate_scene(&s, 11.0f);
    scene_update_world(&s);
    drv = motion_trail_point(&s, arm, 0);
    anim_evaluate_scene(&s, 6.0f);
    scene_update_world(&s);
    vec3 delta = v3(0.5f, 0, 0);
    motion_trail_move_key(&s, arm, 0, 11, v3_add(drv, delta), 0);
    vec3 track2[11];
    ok = arc_vertex_track(&s, plane, 2, 1, 11, -1, track2);
    CHECK(ok && v3_len(v3_sub(track2[10], v3_add(track[10], delta))) < 1e-4f && v3_len(v3_sub(track2[0], track[0])) < 1e-5f,
          "mover a key do arco: o vértice do quadro 11 vai junto, o do quadro 1 fica (erro %g)", v3_len(v3_sub(track2[10], v3_add(track[10], delta))));
    scene_clear(&s);
}

static void test_anv_spacing(void) {
    printf("AN-D: gráfico de espaçamento\n");
    FCurve c;
    fcurve_init(&c, "", CH_LOC_X, NULL);
    fcurve_insert(&c, 1.0f, 0.0f);
    fcurve_insert(&c, 11.0f, 10.0f);
    float fr[32], u[32];
    int n = spacing_marks(&c, 0, fr, u, 32);
    CHECK(n == 9 && fr[0] == 2.0f && fr[8] == 10.0f, "9 quadros entre as keys 1 e 11 (%d)", n);
    // linear: the marks evenly spaced
    spacing_set_ease(&c, 0, 0.0f, 0.0f);
    n = spacing_marks(&c, 0, fr, u, 32);
    float worst = 0.0f;
    for (int i = 0; i < n; i++) worst = fmaxf(worst, fabsf(u[i] - (float)(i + 1) / 10.0f));
    float eo, ei;
    spacing_get_ease(&c, 0, &eo, &ei);
    CHECK(worst < 1e-4f && nearf(eo, 0.0f, 1e-4f) && nearf(ei, 0.0f, 1e-4f), "ease 0: marcas iguais (erro %g) e o ease lido de volta", worst);
    // ease in / out: slow at both ends, symmetric, the middle at half the way
    spacing_set_ease(&c, 0, 1.0f, 1.0f);
    n = spacing_marks(&c, 0, fr, u, 32);
    CHECK(u[0] < 0.06f && u[8] > 0.94f && nearf(u[4], 0.5f, 1e-3f) && nearf(u[0], 1.0f - u[8], 1e-3f),
          "ease 1 nas duas: marcas juntas nas pontas (%.3f, %.3f, meio %.3f)", u[0], u[8], u[4]);
    CHECK(c.keys[0].hr == HANDLE_FREE && c.keys[1].hl == HANDLE_FREE && nearf(c.keys[0].ry, 0.0f, 1e-5f) && nearf(c.keys[1].ly, 10.0f, 1e-5f),
          "as alças viram livres e planas (%.3f, %.3f)", c.keys[0].ry, c.keys[1].ly);
    // dragging the mark of frame 3 back toward the first key: a stronger ease out, the ease in untouched
    spacing_set_ease(&c, 0, 0.0f, 0.0f);
    float got = spacing_drag_mark(&c, 0, 3.0f, 0.08f);
    spacing_get_ease(&c, 0, &eo, &ei);
    float at3 = (fcurve_eval(&c, 3.0f) - 0.0f) / 10.0f;
    CHECK(nearf(got, 0.08f, 2e-3f) && nearf(at3, 0.08f, 2e-3f) && eo > 0.3f && nearf(ei, 0.0f, 1e-4f),
          "arrastar a marca do quadro 3 para 8%%: a curva passa lá (%.4f), mais ease de saída (%.2f), chegada igual (%.2f)", at3, eo, ei);
    CHECK(c.keys[0].ry > c.keys[0].value - 1e-5f && c.keys[0].ry < 10.0f / 3.0f, "a alça de saída ficou mais baixa que a reta (%.3f)", c.keys[0].ry);
    // the mark of frame 9 pushed toward the end: the ease in grows
    got = spacing_drag_mark(&c, 0, 9.0f, 0.9f);
    float eo2, ei2;
    spacing_get_ease(&c, 0, &eo2, &ei2);
    CHECK(nearf(got, 0.9f, 2e-3f) && ei2 > 0.3f && nearf(eo2, eo, 1e-4f), "a marca do quadro 9 para 90%%: chegou a %.3f, mais ease de chegada (%.2f), saída igual", got, ei2);
    // the value at the keys never changes
    CHECK(fcurve_eval(&c, 1.0f) == 0.0f && fcurve_eval(&c, 11.0f) == 10.0f, "as keys ficam onde estavam");
    // out of reach: clamped, the curve stays monotonic
    got = spacing_drag_mark(&c, 0, 2.0f, -5.0f);
    CHECK(!isnan(got) && got > -0.5f, "pedido impossível: fica no limite (%.3f)", got);
    CHECK(isnan(spacing_drag_mark(&c, 0, 1.0f, 0.5f)), "a própria key não é marca");
    fcurve_free(&c);
}

static void test_anv_physics(void) {
    printf("AN-D: centro de massa e trajetória balística\n");
    // the formula
    vec3 g = v3(0, 0, -9.81f), p0 = v3(0, 0, 1), p1 = v3(2, 0, 1);
    float T = 0.8f;
    vec3 a0 = phys_ballistic(p0, p1, T, g, 0.0f), a1 = phys_ballistic(p0, p1, T, g, T);
    vec3 m0 = phys_ballistic(p0, p1, T, g, 0.3f), m1 = phys_ballistic(p0, p1, T, g, 0.4f), m2 = phys_ballistic(p0, p1, T, g, 0.5f);
    float acc = (m0.z - 2.0f * m1.z + m2.z) / (0.1f * 0.1f);
    CHECK(v3_len(v3_sub(a0, p0)) < 1e-6f && v3_len(v3_sub(a1, p1)) < 1e-5f && nearf(acc, -9.81f, 1e-2f) && nearf(m1.x, 1.0f, 1e-5f),
          "parábola: passa nas pontas, aceleração g (%.3f), x uniforme", acc);
    // a character: a hips bone and a leg under it, jumping with a triangle (wrong) height curve
    Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    s.frame_start = 1, s.frame_end = 30;
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[0].head = v3(0, 0, 1.0f);
    a->bones[0].tail = v3(0, 0, 1.4f);
    int leg = armature_add_bone(a, "leg", v3(0, 0, 1.0f), v3(0, 0, 0.0f));
    armature_set_bone_parent(a, leg, 0, false);
    int ctrl = armature_add_bone(a, "root", v3(0, 0, 0), v3(0, -0.5f, 0));
    a->bones[ctrl].deform = false; // a control on the floor: not weighed, not the support
    armature_update(a);
    CHECK(phys_root_bone(&s, arm) == 0, "a raiz que move o corpo: o quadril (%d)", phys_root_bone(&s, arm));
    // hips location along the bone's Y (world Z): 0 at 1, 0.6 at 13 (linear up and down), 0 at 25
    struct { float f, h; } kf[3] = { { 1, 0 }, { 13, 0.6f }, { 25, 0 } };
    for (int i = 0; i < 3; i++) {
        a = object_armature(&s, &s.objects[arm]);
        a->bones[0].loc = v3(0, kf[i].h, 0);
        anim_key_bone(&s, arm, 0, kf[i].f, KEY_LOC, 0, 0);
    }
    Action* act = anim_object_action(&s, arm, 0, false);
    for (int c = 0; act && c < act->curve_count; c++)
        for (int k = 0; k < act->curves[c].count; k++) act->curves[c].keys[k].interp = INTERP_LINEAR;
    s.frame_current = 1;
    anim_evaluate_scene(&s, 1.0f);
    scene_evaluate(&s, -1);
    PhysSample smp[30];
    bool ok = phys_sample_range(&s, arm, 1, 30, -1, smp);
    CHECK(ok && smp[0].source == PHYS_COM_BONES && nearf(smp[0].lowest.z, 0.0f, 1e-4f) && nearf(smp[12].lowest.z, 0.6f, 1e-3f),
          "amostras: centro pelos ossos, ponto mais baixo no pé (%.3f no quadro 1, %.3f no 13)", smp[0].lowest.z, smp[12].lowest.z);
    // bones by length: hips 0.4 (middle 1.2) and leg 1.0 (middle 0.5): (0.4 * 1.2 + 1 * 0.5) / 1.4
    CHECK(ok && nearf(smp[0].com.z, (0.4f * 1.2f + 1.0f * 0.5f) / 1.4f, 1e-3f), "centro de massa pelos ossos (%.4f)", smp[0].com.z);
    uint8_t contact[30];
    float floor_z = phys_contacts(smp, 30, 0.01f, contact);
    int jumps[8];
    int nj = phys_air_intervals(contact, 30, 1, jumps, 4);
    CHECK(nearf(floor_z, 0.0f, 1e-4f) && nj == 1 && jumps[0] == 1 && jumps[1] == 25, "um salto: decola no 1, pousa no 25 (%d: %d-%d)", nj,
          nj ? jumps[0] : -1, nj ? jumps[1] : -1);
    // the fix: the center of mass follows the parabola with the scene's gravity; the leg keeps its pose
    a = object_armature(&s, &s.objects[arm]);
    float leg_q[4];
    memcpy(leg_q, a->bones[leg].quat, sizeof leg_q);
    int keyed = phys_fix_trajectory(&s, arm, 1, 25, 0, -1);
    CHECK(keyed == 23, "quadros 2 a 24 com key (%d)", keyed);
    ok = phys_sample_range(&s, arm, 1, 30, -1, smp);
    vec3 grav = phys_gravity(&s);
    float worst = 0.0f;
    for (int f = 1; ok && f <= 25; f++) {
        vec3 want = phys_ballistic(smp[0].com, smp[24].com, 24.0f / 24.0f, grav, (float)(f - 1) / 24.0f);
        worst = fmaxf(worst, v3_len(v3_sub(smp[f - 1].com, want)));
    }
    printf("  medido: maior distância à parábola depois de corrigir: %.6f m; altura no meio %.3f m (g %.2f)\n", worst, smp[12].com.z - smp[0].com.z,
           grav.z);
    CHECK(ok && worst < 1e-3f, "o centro de massa segue a parábola (erro %.5f m)", worst);
    // a 1 s jump under -9.81 rises g T^2 / 8 = 1.226 m at the middle
    CHECK(nearf(smp[12].com.z - smp[0].com.z, 9.81f / 8.0f, 2e-3f), "altura do ápice = g T²/8 (%.4f)", smp[12].com.z - smp[0].com.z);
    // the frames outside the jump did not move
    CHECK(nearf(smp[26].com.z, smp[0].com.z, 1e-4f) && nearf(smp[29].com.z, smp[0].com.z, 1e-4f), "depois do pouso fica igual");
    a = object_armature(&s, &s.objects[arm]);
    CHECK(memcmp(leg_q, a->bones[leg].quat, sizeof leg_q) == 0, "a pose da perna não mudou");
    // a scene with its gravity changed: the Moon's
    s.gravity = v3(0, 0, -1.62f);
    CHECK(nearf(phys_gravity(&s).z, -1.62f, 1e-6f), "a gravidade da cena");
    s.use_gravity = false;
    CHECK(nearf(phys_gravity(&s).z, -9.81f, 1e-6f), "gravidade desligada: a da Terra para o salto");
    scene_clear(&s);
}

static void test_an_visual_all(void) {
    test_anv_drawover();
    test_anv_ghosts();
    test_anv_arc();
    test_anv_spacing();
    test_anv_physics();
}
