// Plan item I37 (`tlender_tests takes`): the Take System (takes.h). The list's operations, capture and apply, the
// round trip in the .tlend; three takes with different cameras and materials rendered by the queue (--takes), one take
// by name (--take) and shots that name their takes. Included by test_core.c after test_shots.c (its helpers).
#include "takes.h"

// A material whose Principled BSDF has this base colour
static int takes_material(Scene* s, const char* name, float r, float g, float b) {
    int mi = scene_add_material(s, name);
    if (mi < 0) return -1;
    NodeTree* t = s->materials[mi].tree;
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    int in = -1;
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, "Base Color") == 0) in = i;
    for (int n = 0; t && in >= 0 && n < t->node_count; n++)
        if (t->nodes[n].type == NODE_BSDF_PRINCIPLED) t->nodes[n].in[in][0] = r, t->nodes[n].in[in][1] = g, t->nodes[n].in[in][2] = b;
    return mi;
}

// Mean colour of the pixels of an image that are not the background's (the top-left corner's), and how many they are
static bool takes_image_stats(const char* path, float rgb[3], int* covered, uint8_t** mask, int* w, int* h) {
    TlImage im;
    memset(&im, 0, sizeof im);
    rgb[0] = rgb[1] = rgb[2] = 0.0f;
    *covered = 0;
    if (!image_load_file(&im, path) || !im.texels) {
        image_data_free(&im);
        return false;
    }
    size_t n = (size_t)im.width * im.height;
    uint32_t bg = im.texels[(size_t)(im.height - 1) * im.width];
    if (mask) *mask = calloc(n, 1);
    double sum[3] = { 0, 0, 0 };
    for (size_t i = 0; i < n; i++) {
        int d = 0, c[3];
        for (int k = 0; k < 3; k++) c[k] = (int)((im.texels[i] >> (8 * k)) & 255), d += abs(c[k] - (int)((bg >> (8 * k)) & 255));
        if (d <= 24) continue;
        (*covered)++;
        if (mask && *mask) (*mask)[i] = 1;
        for (int k = 0; k < 3; k++) sum[k] += c[k];
    }
    for (int k = 0; k < 3; k++) rgb[k] = *covered ? (float)(sum[k] / (*covered * 255.0)) : 0.0f;
    if (w) *w = im.width;
    if (h) *h = im.height;
    image_data_free(&im);
    return true;
}

static void test_takes_list(void) {
    printf("I37: takes (lista, capturar, aplicar, arquivo)\n");
    static Scene s, back;
    scene_init_default(&s);
    int cube = -1, cam_a = -1;
    for (int i = 0; i < s.object_count; i++) {
        if (s.objects[i].type == OBJ_MESH) cube = i;
        if (s.objects[i].type == OBJ_CAMERA) cam_a = i;
    }
    int cam_b = scene_add_camera(&s, v3(5, 5, 2), v3(1.3f, 0, 2.3f));
    scene_rename_object(&s, cam_b, "CamB");
    int red = takes_material(&s, "Vermelho", 0.8f, 0.05f, 0.05f), blue = takes_material(&s, "Azul", 0.05f, 0.05f, 0.8f);
    int base_mat = s.objects[cube].mat_slots[0];
    CHECK(s.takes == NULL && red >= 0 && blue >= 0, "cena sem takes: nada é criado");
    int t1 = take_add(&s, ""), t2 = take_add(&s, "Noite"), t3 = take_add(&s, "Noite");
    CHECK(t1 == 0 && t2 == 1 && t3 == 2 && strcmp(s.takes->takes[0].name, "Take 1") == 0 && strcmp(s.takes->takes[2].name, "Noite.001") == 0 && take_find(&s, "Noite") == 1 &&
              s.takes->applied == -1,
          "3 takes com nomes únicos (%s, %s, %s)", s.takes->takes[0].name, s.takes->takes[1].name, s.takes->takes[2].name);
    // capture: the cube red and hidden from the render, filmed by CamB
    scene_select_only(&s, cube);
    object_set_material(&s.objects[cube], red);
    s.objects[cube].hide_render = true;
    int n1 = take_capture(&s, t2, cam_b, false);
    // back to the base, another take: blue, shown, the usual camera
    object_set_material(&s.objects[cube], blue);
    s.objects[cube].hide_render = false;
    int n2 = take_capture(&s, t3, cam_a, false);
    object_set_material(&s.objects[cube], base_mat);
    CHECK(n1 == 2 && n2 == 2 && strcmp(s.takes->takes[t2].camera, "CamB") == 0 && s.takes->takes[t2].ov[0].kind == TAKE_OV_MATERIAL &&
              strcmp(s.takes->takes[t2].ov[0].material, "Vermelho") == 0 && s.takes->takes[t2].ov[1].kind == TAKE_OV_HIDE_RENDER && s.takes->takes[t2].ov[1].hide,
          "capturar guarda do objeto selecionado o material por slot e a visibilidade no render, e a câmera (%d e %d ajustes)", n1, n2);
    TakeBase* base = takes_base_capture(&s);
    int def_cam = render_find_camera(&s); // the scene's usual camera, with no take applied
    int miss = -1;
    bool ap = take_apply(&s, t2, &miss);
    bool red_on = s.objects[cube].mat_slots[0] == red && s.objects[cube].hide_render && render_find_camera(&s) == cam_b && s.takes->applied == t2;
    take_apply(&s, t3, NULL);
    bool blue_on = s.objects[cube].mat_slots[0] == blue && !s.objects[cube].hide_render && render_find_camera(&s) == cam_a;
    takes_base_restore(&s, base);
    bool restored = s.objects[cube].mat_slots[0] == base_mat && !s.objects[cube].hide_render && s.takes->applied == -1 && render_find_camera(&s) == def_cam;
    takes_base_free(base);
    CHECK(ap && miss == 0 && red_on && blue_on && restored, "aplicar troca material, visibilidade e câmera; o estado da cena volta depois");
    // samples / percentage of a take, a missing material, renames
    s.takes->takes[t1].samples = 7;
    s.takes->takes[t1].percent = 33;
    int keep_s = s.render.samples, keep_p = s.render.res_percent;
    take_apply(&s, t1, NULL);
    bool own = s.render.samples == 7 && s.render.res_percent == 33;
    s.render.samples = keep_s, s.render.res_percent = keep_p;
    scene_rename_object(&s, cube, "Caixa");
    scene_rename_object(&s, cam_b, "Lateral");
    takes_material_renamed(&s, "Vermelho", "Rubro");
    snprintf(s.materials[red].name, sizeof s.materials[red].name, "Rubro");
    take_apply(&s, t2, &miss);
    bool renamed = miss == 0 && strcmp(s.takes->takes[t2].ov[0].object, "Caixa") == 0 && strcmp(s.takes->takes[t2].camera, "Lateral") == 0 && s.objects[cube].mat_slots[0] == red;
    snprintf(s.takes->takes[t3].ov[0].material, sizeof s.takes->takes[t3].ov[0].material, "NaoExiste");
    take_apply(&s, t3, &miss);
    CHECK(own && renamed && miss == 1, "amostras e porcentagem do take; objeto, câmera e material renomeados acompanham; material que não existe é pulado e contado");
    // file
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "test_takes.tlend";
    bool saved = scene_save_file(&s, &v, path, err, sizeof err), loaded = saved && scene_load_file(&back, NULL, path, err, sizeof err);
    bool same = loaded && back.takes && back.takes->count == 3 && back.takes->applied == -1;
    for (int i = 0; same && i < 3; i++) {
        const Take* x = &back.takes->takes[i];
        const Take* y = &s.takes->takes[i];
        same = strcmp(x->name, y->name) == 0 && strcmp(x->camera, y->camera) == 0 && x->samples == y->samples && x->percent == y->percent && x->ov_count == y->ov_count &&
               x->enabled == y->enabled;
        for (int k = 0; same && k < x->ov_count; k++)
            same = x->ov[k].kind == y->ov[k].kind && x->ov[k].slot == y->ov[k].slot && x->ov[k].hide == y->ov[k].hide && strcmp(x->ov[k].object, y->ov[k].object) == 0 &&
                   strcmp(x->ov[k].material, y->ov[k].material) == 0;
    }
    CHECK(same, "salvar e abrir: os takes voltam iguais%s%s", err[0] ? ": " : "", err);
    if (loaded) scene_clear(&back);
    take_remove(&s, 0);
    CHECK(s.takes->count == 2 && strcmp(s.takes->takes[0].name, "Noite") == 0, "remover um take");
    remove(path);
    scene_clear(&s);
}

static void test_takes_queue(void) {
    printf("I37: 3 takes com câmeras e materiais diferentes renderizados em fila\n");
    char dir[900], scene[1000], queue[1000], path[1200], err[300] = "";
    const char* tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s/tlender_takes_teste", tmp ? tmp : ".");
    for (char* q = dir; *q; q++)
        if (*q == '\\') *q = '/';
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    snprintf(scene, sizeof scene, "%s/cena.tlend", dir);
    static Scene s;
    scene_init_default(&s);
    s.render.res_percent = 10;
    s.render.samples = 8;
    s.render.device = RENDER_CPU;
    s.render.denoise = false;
    s.frame_start = 1;
    s.frame_end = 2;
    s.frame_current = 1;
    snprintf(s.render.out.filepath, sizeof s.render.out.filepath, "//quadros/f_####");
    int cube = -1, cam_a = -1;
    for (int i = 0; i < s.object_count; i++) {
        if (s.objects[i].type == OBJ_MESH) cube = i;
        if (s.objects[i].type == OBJ_CAMERA) cam_a = i;
    }
    int cam_b = scene_add_camera(&s, v3(-3.0f, 2.5f, 1.0f), v3(1.45f, 0.0f, -2.27f));
    scene_rename_object(&s, cam_b, "CamB");
    int red = takes_material(&s, "Vermelho", 0.9f, 0.02f, 0.02f), green = takes_material(&s, "Verde", 0.02f, 0.9f, 0.02f), blue = takes_material(&s, "Azul", 0.02f, 0.02f, 0.9f);
    int base_mat = s.objects[cube].mat_slots[0];
    scene_select_only(&s, cube);
    static const char* const names[3] = { "Vermelho", "Verde", "Azul" };
    int mats[3] = { red, green, blue };
    int cams[3] = { cam_a, cam_b, cam_a };
    for (int k = 0; k < 3; k++) {
        int t = take_add(&s, names[k]);
        object_set_material(&s.objects[cube], mats[k]);
        take_capture(&s, t, cams[k], false);
    }
    object_set_material(&s.objects[cube], base_mat);
    shot_add(&s, "sh010", 1, 1, cam_a);
    shot_add(&s, "sh020", 2, 2, cam_a);
    snprintf(s.shots->shots[0].take, sizeof s.shots->shots[0].take, "Vermelho");
    snprintf(s.shots->shots[1].take, sizeof s.shots->shots[1].take, "Azul");
    s.shots->use = false; // the takes' cameras decide in this test
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, scene, err, sizeof err), "cena gravada: um cubo, 2 câmeras, 3 materiais e 3 takes: %s", err);
    scene_clear(&s);
    snprintf(queue, sizeof queue, "%s/fila.txt", dir);
    FILE* f = tl_fopen(queue, "w");
    fprintf(f, "--render \"%s\" --takes --frame 1\n", scene);
    fclose(f);
    cli_stop_after(1);
    CliStats st;
    memset(&st, 0, sizeof st);
    int r1 = cli_queue_run(queue, &st);
    bool stopped = r1 == CLI_STOPPED && st.rendered == 1;
    cli_stop_after(-1);
    memset(&st, 0, sizeof st);
    double t0 = tl_time_seconds();
    int r2 = cli_queue_run(queue, &st);
    double secs = tl_time_seconds() - t0;
    CHECK(stopped && r2 == CLI_OK && st.rendered == 2 && st.skipped == 1 && st.takes == 3, "a fila parada depois de 1 take continua: %d renderizados, %d já feito, %d takes completos (%.1f s)",
          st.rendered, st.skipped, st.takes, secs);
    float rgb[3][3];
    int cov[3] = { 0, 0, 0 }, w = 0, h = 0;
    uint8_t* mask[3] = { NULL, NULL, NULL };
    bool read = true;
    for (int k = 0; k < 3; k++) {
        snprintf(path, sizeof path, "%s/quadros/%s/%s_0001.png", dir, names[k], names[k]);
        read = read && takes_image_stats(path, rgb[k], &cov[k], &mask[k], &w, &h);
    }
    // the camera: the same picture area for the first and third takes, another for the second
    int diff_ac = 0, diff_ab = 0;
    for (size_t i = 0; read && i < (size_t)w * h; i++) diff_ac += mask[0][i] != mask[2][i], diff_ab += mask[0][i] != mask[1][i];
    for (int k = 0; k < 3; k++) free(mask[k]);
    printf("  medida: cor média do cubo: take Vermelho (%.2f %.2f %.2f), Verde (%.2f %.2f %.2f), Azul (%.2f %.2f %.2f); pixels do cubo: %d, %d, %d de %d; a silhueta difere em %d "
           "pixels entre o primeiro e o terceiro take (mesma câmera) e em %d entre o primeiro e o segundo (outra câmera)\n",
           rgb[0][0], rgb[0][1], rgb[0][2], rgb[1][0], rgb[1][1], rgb[1][2], rgb[2][0], rgb[2][1], rgb[2][2], cov[0], cov[1], cov[2], w * h, diff_ac, diff_ab);
    bool colours = read && rgb[0][0] > rgb[0][1] * 2.0f && rgb[0][0] > rgb[0][2] * 2.0f && rgb[1][1] > rgb[1][0] * 2.0f && rgb[1][1] > rgb[1][2] * 2.0f &&
                   rgb[2][2] > rgb[2][0] * 2.0f && rgb[2][2] > rgb[2][1] * 2.0f;
    CHECK(read && colours, "cada take saiu na pasta dele com o material dele (vermelho, verde, azul)");
    CHECK(read && cov[0] > 50 && diff_ab > 10 * (diff_ac + 5), "e com a câmera dele: a silhueta muda no take da outra câmera (%d pixels) e não entre os da mesma (%d)", diff_ab, diff_ac);
    // one take by name
    CliJob j;
    cli_job_default(&j);
    snprintf(j.scene, sizeof j.scene, "%s", scene);
    snprintf(j.take, sizeof j.take, "Verde");
    snprintf(j.output, sizeof j.output, "//um/v_####");
    j.frames_given = true;
    j.frame_start = j.frame_end = 1;
    memset(&st, 0, sizeof st);
    int r3 = cli_render_job(&j, NULL, 0, &st);
    snprintf(path, sizeof path, "%s/um/v_0001.png", dir);
    float one[3];
    int cov1 = 0;
    bool ok3 = r3 == CLI_OK && takes_image_stats(path, one, &cov1, NULL, NULL, NULL) && one[1] > one[0] * 2.0f && cov1 == cov[1];
    snprintf(j.take, sizeof j.take, "NaoExiste");
    memset(&st, 0, sizeof st);
    CHECK(ok3 && cli_render_job(&j, NULL, 0, &st) == CLI_FAILED, "--take Verde renderiza só esse take (mesma imagem); um take que não existe é recusado");
    // shots that name their takes
    cli_job_default(&j);
    snprintf(j.scene, sizeof j.scene, "%s", scene);
    j.shots = true;
    memset(&st, 0, sizeof st);
    int r4 = cli_render_job(&j, NULL, 0, &st);
    float sh1[3], sh2[3];
    int c1 = 0, c2 = 0;
    snprintf(path, sizeof path, "%s/quadros/sh010/sh010_0001.png", dir);
    bool a = takes_image_stats(path, sh1, &c1, NULL, NULL, NULL);
    snprintf(path, sizeof path, "%s/quadros/sh020/sh020_0002.png", dir);
    bool b = takes_image_stats(path, sh2, &c2, NULL, NULL, NULL);
    CHECK(r4 == CLI_OK && a && b && sh1[0] > sh1[2] * 2.0f && sh2[2] > sh2[0] * 2.0f, "shots com take: o sh010 sai vermelho e o sh020 azul");
    char* p1[] = { "--render", "a.tlend", "--takes", "--take", "X" };
    char* p2[] = { "--render", "a.tlend", "--take", "Noite" };
    char* p3[] = { "--bake", "a.tlend", "--takes" };
    bool e1 = !cli_job_parse(5, p1, &j, err, sizeof err), ok2 = cli_job_parse(4, p2, &j, err, sizeof err) && !strcmp(j.take, "Noite") && !j.takes,
         e3 = !cli_job_parse(3, p3, &j, err, sizeof err);
    CHECK(e1 && ok2 && e3, "--take e --takes são lidos; juntos ou com --bake, recusados");
    tl_remove_tree(dir);
}

static void test_takes_all(void) {
    test_takes_list();
    test_takes_queue();
}
