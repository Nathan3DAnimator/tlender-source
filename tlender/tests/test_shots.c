// Plan item P4 (`tlender_tests shots`): the cut list of a scene (shots.h) and the render queue that takes it
// (cli.h: --shots, --accum, --video). The list's operations and its round trip in the .tlend; the render camera that
// follows the cut; an episode of 3 shots and 2 cameras rendered by a queue that is interrupted and run again, then
// joined into a movie; a frame accumulated from sub-frames. Included by test_core.c after test_cli.c (its helpers).
#include "image.h"
#include "shots.h"
#include "videoout.h"

static void test_shots_list(void) {
    printf("P4: lista de shots (corte por câmera)\n");
    static Scene s, back;
    scene_init_default(&s);
    int cam_a = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_CAMERA) cam_a = i;
    int cam_b = scene_add_camera(&s, v3(6, -2, 3), v3(1.2f, 0, 1.0f));
    scene_rename_object(&s, cam_b, "CamB");
    int def = render_find_camera(&s);
    CHECK(s.shots == NULL && def >= 0, "cena sem shots: nada é criado e a câmera do render é a de sempre (%s)", def >= 0 ? s.objects[def].name : "?");
    int b = shot_add(&s, "", 11, 20, cam_b);
    int a = shot_add(&s, "", 1, 10, cam_a);
    int c = shot_add(&s, "final", 21, 30, cam_a);
    const ShotList* l = s.shots;
    CHECK(l && l->count == 3 && a == 0 && c == 2 && b >= 0 && l->shots[0].start == 1 && l->shots[1].start == 11 && strcmp(l->shots[1].name, "sh010") == 0 &&
              strcmp(l->shots[0].name, "sh020") == 0 && strcmp(l->shots[2].name, "final") == 0 && l->use,
          "3 shots ficam em ordem de início (%s, %s, %s)", l->shots[0].name, l->shots[1].name, l->shots[2].name);
    shot_rename(&s, 0, "sh010");
    CHECK(strcmp(l->shots[0].name, "sh010.001") == 0, "nome repetido ganha número (%s)", l->shots[0].name);
    shot_rename(&s, 0, "abertura");
    s.frame_current = 5;
    int at5 = render_find_camera(&s);
    s.frame_current = 15;
    int at15 = render_find_camera(&s);
    s.frame_current = 25;
    int at25 = render_find_camera(&s);
    s.frame_current = 99;
    int at99 = render_find_camera(&s);
    CHECK(at5 == cam_a && at15 == cam_b && at25 == cam_a && at99 == def && shot_at(&s, 15) == 1 && shot_at(&s, 99) == -1,
          "a câmera do render segue o corte: quadro 5 %s, 15 %s, 25 %s; fora dos shots, a de sempre", s.objects[at5].name, s.objects[at15].name, s.objects[at25].name);
    s.shots->use = false;
    s.frame_current = 15;
    CHECK(render_find_camera(&s) == def, "com o corte desligado a câmera é a de sempre");
    s.shots->use = true;
    scene_rename_object(&s, cam_b, "Lateral");
    CHECK(strcmp(l->shots[1].camera, "Lateral") == 0 && render_find_camera(&s) == cam_b, "câmera renomeada: o shot acompanha");
    int moved = shot_set_range(&s, 0, 40, 35);
    CHECK(moved == 2 && l->shots[2].start == 40 && l->shots[2].end == 40 && strcmp(l->shots[2].name, "abertura") == 0, "mudar o intervalo reordena a lista e não deixa o fim antes do começo");
    shot_set_range(&s, 2, 1, 10);
    char fname[64];
    Shot odd = l->shots[0];
    snprintf(odd.name, sizeof odd.name, "plano 1/a:b");
    shot_file_name(&odd, fname, sizeof fname);
    CHECK(strcmp(fname, "plano_1_a_b") == 0, "o nome do shot vira nome de pasta e de arquivo (%s)", fname);
    // file
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "test_shots.tlend";
    s.shots->shots[1].enabled = false;
    bool saved = scene_save_file(&s, &v, path, err, sizeof err), loaded = saved && scene_load_file(&back, NULL, path, err, sizeof err);
    bool same = loaded && back.shots && back.shots->count == 3 && back.shots->use && back.shots->active == s.shots->active;
    for (int i = 0; same && i < 3; i++) {
        const Shot* x = &back.shots->shots[i];
        const Shot* y = &s.shots->shots[i];
        same = strcmp(x->name, y->name) == 0 && strcmp(x->camera, y->camera) == 0 && strcmp(x->take, y->take) == 0 && x->start == y->start && x->end == y->end &&
               x->enabled == y->enabled;
    }
    CHECK(same, "salvar e abrir: os shots voltam iguais%s%s", err[0] ? ": " : "", err);
    if (loaded) scene_clear(&back);
    shot_remove(&s, 0);
    shot_remove(&s, 0);
    shot_remove(&s, 0);
    saved = scene_save_file(&s, &v, path, err, sizeof err);
    FILE* f = fopen(path, "rb");
    bool has = false;
    char line[512];
    while (f && fgets(line, sizeof line, f)) has = has || strncmp(line, "shots ", 6) == 0;
    if (f) fclose(f);
    CHECK(saved && !has && s.shots->count == 0, "sem shots o arquivo não ganha o bloco");
    remove(path);
    scene_clear(&s);
}

// Mean colour of an image file (0..1), and the mean absolute difference to another of the same size (-1: unreadable)
static float shots_image_diff(const char* a, const char* b, float* mean_a) {
    TlImage ia, ib;
    memset(&ia, 0, sizeof ia);
    memset(&ib, 0, sizeof ib);
    float diff = -1.0f;
    if (image_load_file(&ia, a) && ia.texels && image_load_file(&ib, b) && ib.texels && ia.width == ib.width && ia.height == ib.height) {
        double d = 0.0, m = 0.0;
        size_t n = (size_t)ia.width * ia.height;
        for (size_t i = 0; i < n; i++)
            for (int c = 0; c < 3; c++) {
                int x = (int)((ia.texels[i] >> (8 * c)) & 255), y = (int)((ib.texels[i] >> (8 * c)) & 255);
                d += abs(x - y), m += x;
            }
        diff = (float)(d / ((double)n * 3.0 * 255.0));
        if (mean_a) *mean_a = (float)(m / ((double)n * 3.0 * 255.0));
    }
    image_data_free(&ia);
    image_data_free(&ib);
    return diff;
}

static void test_shots_queue(void) {
    printf("P4: episódio de 3 shots e 2 câmeras em fila (interrompida e retomada) com o vídeo final\n");
    char dir[900], scene[1000], queue[1000], path[1200], path2[1200], err[300] = "";
    const char* tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s/tlender_shots_teste", tmp ? tmp : ".");
    for (char* q = dir; *q; q++)
        if (*q == '\\') *q = '/';
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    snprintf(scene, sizeof scene, "%s/episodio.tlend", dir);
    static Scene s;
    scene_init_default(&s);
    s.render.res_percent = 10;
    s.render.samples = 4;
    s.render.device = RENDER_CPU;
    s.render.denoise = false;
    s.frame_start = 1;
    s.frame_end = 8;
    snprintf(s.render.out.filepath, sizeof s.render.out.filepath, "//quadros/f_####");
    int cam_a = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_CAMERA) cam_a = i;
    // the second camera looks at the cube from the other side, close: another picture
    int cam_b = scene_add_camera(&s, v3(-3.0f, 2.5f, 1.0f), v3(1.45f, 0.0f, -2.27f));
    scene_rename_object(&s, cam_b, "CamB");
    shot_add(&s, "sh010", 1, 3, cam_a);
    shot_add(&s, "sh020", 4, 5, cam_b);
    shot_add(&s, "sh030", 6, 8, cam_a);
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, scene, err, sizeof err), "cena do episódio gravada (3 shots, câmeras %s e CamB): %s", s.objects[cam_a].name, err);
    scene_clear(&s);
    snprintf(queue, sizeof queue, "%s/fila.txt", dir);
    FILE* f = tl_fopen(queue, "w");
    fprintf(f, "# episódio de teste\n--render \"%s\" --shots --video \"//episodio.avi\"\n", scene);
    fclose(f);
    // first run: stopped after 4 frames, as closing the program would
    cli_stop_after(4);
    CliStats st;
    memset(&st, 0, sizeof st);
    double t0 = tl_time_seconds();
    int r1 = cli_queue_run(queue, &st);
    double s1 = tl_time_seconds() - t0;
    snprintf(path, sizeof path, "%s/episodio.avi", dir);
    CHECK(r1 == CLI_STOPPED && st.rendered == 4 && st.stopped && !cli_exists(path), "a fila parada depois de 4 quadros: %d renderizados, sem vídeo ainda (%.1f s)",
          st.rendered, s1);
    // second run: the rest, then the movie
    cli_stop_after(-1);
    memset(&st, 0, sizeof st);
    t0 = tl_time_seconds();
    int r2 = cli_queue_run(queue, &st);
    double s2 = tl_time_seconds() - t0;
    uint64_t vsize = 0;
    bool video = tl_file_stat(path, &vsize, NULL, NULL);
    CHECK(r2 == CLI_OK && st.rendered == 4 && st.skipped == 4 && st.shots == 3 && st.video_frames == 8 && video && vsize > 1000,
          "rodada de novo, a fila continua de onde parou: %d renderizados, %d já feitos, %d shots completos; vídeo de %d quadros (%llu bytes; %.1f s)", st.rendered,
          st.skipped, st.shots, st.video_frames, (unsigned long long)vsize, s2);
    printf("  medida: 8 quadros (192 x 108, 4 amostras, CPU) em duas rodadas: %.1f s e %.1f s; vídeo AVI de %llu bytes\n", s1, s2, (unsigned long long)vsize);
    // each shot's frames in its folder; the cut shows in the picture
    int found = 0;
    static const struct {
        const char* shot;
        int frame;
    } k[8] = { { "sh010", 1 }, { "sh010", 2 }, { "sh010", 3 }, { "sh020", 4 }, { "sh020", 5 }, { "sh030", 6 }, { "sh030", 7 }, { "sh030", 8 } };
    for (int i = 0; i < 8; i++) {
        snprintf(path, sizeof path, "%s/quadros/%s/%s_%04d.png", dir, k[i].shot, k[i].shot, k[i].frame);
        found += cli_exists(path) ? 1 : 0;
    }
    snprintf(path, sizeof path, "%s/quadros/sh010/sh010_0003.png", dir);
    snprintf(path2, sizeof path2, "%s/quadros/sh020/sh020_0004.png", dir);
    float cut = shots_image_diff(path, path2, NULL);
    snprintf(path2, sizeof path2, "%s/quadros/sh030/sh030_0006.png", dir);
    float same_cam = shots_image_diff(path, path2, NULL);
    printf("  medida: diferença média entre o último quadro do sh010 e o primeiro do sh020 (outra câmera): %.4f; entre o sh010 e o sh030 (mesma câmera): %.4f\n", cut,
           same_cam);
    CHECK(found == 8 && cut > 0.02f && same_cam >= 0.0f && same_cam < cut * 0.25f,
          "os 8 quadros estão nas pastas dos shots; o corte aparece na imagem (%.4f entre câmeras, %.4f na mesma câmera)", cut, same_cam);
    // third run: nothing to render, the movie is made again
    memset(&st, 0, sizeof st);
    int r3 = cli_queue_run(queue, &st);
    CHECK(r3 == CLI_OK && st.rendered == 0 && st.skipped == 8 && st.video_frames == 8, "terceira rodada: nada a renderizar (%d já feitos)", st.skipped);
    // an MP4 of the same frames, where the system can write one
    snprintf(queue, sizeof queue, "%s/fila_mp4.txt", dir);
    f = tl_fopen(queue, "w");
    fprintf(f, "--render \"%s\" --shots --keep --video \"//episodio.mp4\"\n", scene);
    fclose(f);
    OutputSettings o;
    memset(&o, 0, sizeof o);
    const char* why = NULL;
    if (video_backend(video_container_from_id("MPEG4"), video_codec_from_id("H264"), &why) != VBACK_NONE) {
        memset(&st, 0, sizeof st);
        int r4 = cli_queue_run(queue, &st);
        snprintf(path, sizeof path, "%s/episodio.mp4", dir);
        uint64_t msize = 0;
        bool mp4 = tl_file_stat(path, &msize, NULL, NULL);
        CHECK(r4 == CLI_OK && st.video_frames == 8 && mp4 && msize > 1000, "o mesmo episódio em MP4 (H.264): %d quadros, %llu bytes", st.video_frames,
              (unsigned long long)msize);
    } else printf("  MP4 não testado: %s\n", why ? why : "sem gravador");
    // --shots on a scene without shots is refused
    char plain[1000];
    snprintf(plain, sizeof plain, "%s/sem_shots.tlend", dir);
    scene_init_default(&s);
    s.render.res_percent = 10;
    s.render.samples = 1;
    s.render.device = RENDER_CPU;
    scene_save_file(&s, &v, plain, err, sizeof err);
    scene_clear(&s);
    CliJob j;
    cli_job_default(&j);
    snprintf(j.scene, sizeof j.scene, "%s", plain);
    j.shots = true;
    memset(&st, 0, sizeof st);
    CHECK(cli_render_job(&j, NULL, 0, &st) == CLI_FAILED && st.rendered == 0, "--shots numa cena sem shots: recusado");
    char* p1[] = { "--render", "a.tlend", "--shots", "--accum", "8", "--video", "//x.mp4" };
    char* p2[] = { "--bake", "a.tlend", "--shots" };
    char* p3[] = { "--render", "a.tlend", "--accum", "0" };
    bool ok1 = cli_job_parse(7, p1, &j, err, sizeof err) && j.shots && j.accum == 8 && !strcmp(j.video, "//x.mp4");
    bool ok2 = !cli_job_parse(3, p2, &j, err, sizeof err) && !cli_job_parse(4, p3, &j, err, sizeof err);
    CHECK(ok1 && ok2, "--shots, --accum e --video são lidos; com --bake ou com 0 sub-quadros, recusados");
    tl_remove_tree(dir);
}

static void test_shots_accum(void) {
    printf("P4: acumulação de sub-quadros (motion blur pela soma)\n");
    char dir[900], scene[1000], one[1200], acc[1200], err[300] = "";
    const char* tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s/tlender_accum_teste", tmp ? tmp : ".");
    for (char* q = dir; *q; q++)
        if (*q == '\\') *q = '/';
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    snprintf(scene, sizeof scene, "%s/movimento.tlend", dir);
    static Scene s;
    scene_init_default(&s);
    s.render.res_percent = 10;
    s.render.samples = 4;
    s.render.device = RENDER_CPU;
    s.render.denoise = false;
    s.render.mb_shutter = 1.0f;
    int cube = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) cube = i;
    // the cube crosses the picture fast: 3 m per frame around frame 3
    s.objects[cube].loc = v3(-6.0f, 0, 0);
    anim_key_object(&s, cube, 1.0f, KEY_LOC, 0, 0);
    s.objects[cube].loc = v3(6.0f, 0, 0);
    anim_key_object(&s, cube, 5.0f, KEY_LOC, 0, 0);
    View3D v;
    view3d_init(&v);
    bool saved = scene_save_file(&s, &v, scene, err, sizeof err);
    scene_clear(&s);
    CliJob j;
    cli_job_default(&j);
    snprintf(j.scene, sizeof j.scene, "%s", scene);
    j.frames_given = true;
    j.frame_start = j.frame_end = 3;
    snprintf(j.output, sizeof j.output, "//um/f_####");
    CliStats st;
    memset(&st, 0, sizeof st);
    double t0 = tl_time_seconds();
    int r1 = cli_render_job(&j, NULL, 0, &st);
    double s1 = tl_time_seconds() - t0;
    snprintf(j.output, sizeof j.output, "//soma/f_####");
    j.accum = 8;
    memset(&st, 0, sizeof st);
    t0 = tl_time_seconds();
    int r2 = cli_render_job(&j, NULL, 0, &st);
    double s2 = tl_time_seconds() - t0;
    snprintf(one, sizeof one, "%s/um/f_0003.png", dir);
    snprintf(acc, sizeof acc, "%s/soma/f_0003.png", dir);
    // how many columns of the picture the cube touches: the sharp one a few, the accumulated one a streak
    int cols_one = 0, cols_acc = 0, width = 0;
    for (int which = 0; which < 2; which++) {
        TlImage im;
        memset(&im, 0, sizeof im);
        if (image_load_file(&im, which ? acc : one) && im.texels) {
            width = im.width;
            // the background's colour: the top-left corner
            uint32_t bg = im.texels[(size_t)(im.height - 1) * im.width];
            for (int x = 0; x < im.width; x++) {
                bool touched = false;
                int y = im.height / 2;
                for (int dy = -2; dy <= 2 && !touched; dy++) {
                    uint32_t p = im.texels[(size_t)(y + dy) * im.width + x];
                    int d = 0;
                    for (int c = 0; c < 3; c++) d += abs((int)((p >> (8 * c)) & 255) - (int)((bg >> (8 * c)) & 255));
                    touched = d > 12;
                }
                if (which) cols_acc += touched;
                else cols_one += touched;
            }
        }
        image_data_free(&im);
    }
    printf("  medida: cubo a 3 m por quadro, obturador de 1 quadro: sem acumulação o cubo ocupa %d de %d colunas (%.1f s); com 8 sub-quadros, %d colunas (%.1f s)\n", cols_one,
           width, s1, cols_acc, s2);
    CHECK(saved && r1 == CLI_OK && r2 == CLI_OK && cols_one > 0 && cols_acc > cols_one * 3 / 2,
          "8 sub-quadros espalham o cubo pelo caminho dele: %d colunas contra %d num render só", cols_acc, cols_one);
    tl_remove_tree(dir);
}

static void test_shots_all(void) {
    test_shots_list();
    test_shots_queue();
    test_shots_accum();
}
