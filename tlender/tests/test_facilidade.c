// F2 Facilidade (notas-dev/f2-facilidade.md): the regression tests of traps 1-5 and 7 (easy_flow.h, videoout.h,
// armature.h). Mode: tlender_tests facilidade. Included by test_core.c.
#include "easy_flow.h"

static void test_facil_render_plan(void) {
    printf("trava 1: antes de gravar, quantos quadros e onde\n");
    static Scene s;
    scene_init_empty(&s);
    char before[sizeof s.render.out];
    memcpy(before, &s.render.out, sizeof before);
    RenderPlan p;
    render_plan(&s, "C:\\cenas", &p);
    char text[2048];
    render_plan_text(&s, &p, text, sizeof text);
    CHECK(p.frames == s.frame_end - s.frame_start + 1 && !p.video, "padrão: %d quadros em imagens (%d)",
          s.frame_end - s.frame_start + 1, p.frames);
    CHECK(strstr(text, "250") && strstr(text, "PNG") && strstr(text, "render"), "o resumo diz quantos, o formato e a pasta: %s",
          text);
    size_t n = strlen(p.path);
    CHECK(n > 0 && !strstr(p.path, ".png"), "imagens: o resumo mostra a pasta, não um arquivo (%s)", p.path);
    CHECK(memcmp(before, &s.render.out, sizeof before) == 0, "o resumo não muda a saída da cena");
    // The video button: Windows MP4, Android (no Media Foundation, no ffmpeg) AVI
    render_set_video(&s.render.out, VPLAT_WINDOWS, false);
    CHECK(s.render.out.file_format == IMF_FFMPEG && s.render.out.video_container == VID_MPEG4 &&
          s.render.out.video_codec == VCODEC_H264, "no PC o botão escolhe MP4 H.264");
    render_plan(&s, "C:\\cenas", &p);
    render_plan_text(&s, &p, text, sizeof text);
    CHECK(p.video && strstr(p.path, ".mp4") && strstr(text, ".mp4") && strstr(text, "250"), "vídeo: o resumo mostra o arquivo: %s",
          text);
    render_set_video(&s.render.out, VPLAT_ANDROID, false);
    CHECK(video_backend_on(VPLAT_ANDROID, false, s.render.out.video_container, s.render.out.video_codec, NULL) == VBACK_AVI &&
          s.render.out.file_format == IMF_FFMPEG, "no Android o botão escolhe um vídeo que o aparelho grava (AVI)");
    CHECK(s.frame_start == 1 && s.frame_end == 250, "os quadros da cena não mudam");
    scene_clear(&s);
}

static void test_facil_mobile_video(void) {
    printf("trava 2: no Android o vídeo que não grava diz o que fazer\n");
    const char* why = NULL;
    VideoBackend be = video_backend_on(VPLAT_ANDROID, false, VID_MPEG4, VCODEC_H264, &why);
    CHECK(be == VBACK_NONE && why, "o MP4 não é gravado no Android");
    CHECK(why && !strstr(why, "ffmpeg") && strstr(why, "AVI"), "a mensagem não pede o ffmpeg.exe e indica o AVI: %s",
          why ? why : "");
    CHECK(video_backend_on(VPLAT_ANDROID, false, VID_AVI, VCODEC_MJPEG, NULL) == VBACK_AVI, "AVI Motion JPEG grava no Android");
    why = NULL;
    video_backend_on(VPLAT_WINDOWS, false, VID_WEBM, VCODEC_VP9, &why);
    CHECK(why && strstr(why, "ffmpeg.exe"), "no PC a mensagem continua pedindo o ffmpeg.exe");
}

static void test_facil_weights(void) {
    printf("trava 3: pesos automáticos que falham não passam por sucesso\n");
    static Scene s;
    scene_init_empty(&s);
    int tube = add_tube(&s, 12, 10, 4.0f, v3(0, 0, 0));
    int arm = add_chain(&s, 2, 4.0f, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    Mesh* m = &s.meshes[s.objects[tube].mesh];
    for (int b = 0; b < a->bone_count; b++) a->bones[b].deform = false;
    WeightJob* j = weight_job_start(a, mat4_identity(), m);
    while (j && !weight_job_done(j)) tl_sleep_seconds(0.001);
    int filled = weight_job_apply(j, m);
    WeightOutcome o = weight_job_outcome(j, filled, false);
    CHECK(filled == 0 && o == WEIGHT_OUTCOME_NO_DEFORM_BONE, "sem osso que deforma: a causa é essa (%d)", (int)o);
    const char* msg = weight_outcome_msg(o);
    CHECK(msg && strstr(msg, "Deformar") && !strstr(msg, "a malha mudou"), "a mensagem diz o que fazer: %s", msg ? msg : "(sucesso)");
    CHECK(weight_job_outcome(j, 0, true) == WEIGHT_OUTCOME_MESH_CHANGED, "malha editada durante o cálculo: 'a malha mudou'");
    weight_job_free(j);
    for (int b = 0; b < a->bone_count; b++) a->bones[b].deform = true;
    Mesh empty;
    mesh_reset(&empty);
    j = weight_job_start(a, mat4_identity(), &empty);
    while (j && !weight_job_done(j)) tl_sleep_seconds(0.001);
    o = weight_job_outcome(j, weight_job_apply(j, &empty), false);
    CHECK(o == WEIGHT_OUTCOME_NO_VERTS && weight_outcome_msg(o), "malha sem vértices: a causa é essa (%d)", (int)o);
    weight_job_free(j);
    mesh_free(&empty);
    j = weight_job_start(a, mat4_identity(), m);
    while (j && !weight_job_done(j)) tl_sleep_seconds(0.001);
    o = weight_job_outcome(j, weight_job_apply(j, m), false);
    CHECK(o == WEIGHT_OUTCOME_OK && !weight_outcome_msg(o), "quando dá certo continua sucesso (%d)", (int)o);
    weight_job_free(j);
    scene_clear(&s);
}

static void test_facil_parent_menu(void) {
    printf("trava 4: Ctrl+P na ordem errada mostra as opções desativadas\n");
    static Scene s;
    scene_init_empty(&s);
    int tube = add_tube(&s, 8, 4, 4.0f, v3(0, 0, 0));
    int other = add_tube(&s, 8, 4, 4.0f, v3(3, 0, 0));
    int arm = add_chain(&s, 2, 4.0f, v3(0, 0, 0));
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = false;
    s.objects[tube].selected = s.objects[arm].selected = true;
    s.active = arm;
    CHECK(parent_arm_menu(&s) == PARENT_ARM_ENABLED, "armature ativa: opções ligadas");
    s.active = tube;
    CHECK(parent_arm_menu(&s) == PARENT_ARM_WRONG_ORDER, "malha ativa e armature selecionada: desativadas, com o motivo");
    s.objects[arm].selected = false;
    s.objects[other].selected = true;
    CHECK(parent_arm_menu(&s) == PARENT_ARM_HIDDEN, "sem armature na seleção: como antes");
    scene_clear(&s);
}

static void test_facil_cycle(void) {
    printf("trava 5: fechar o ciclo pelo menu da linha do tempo\n");
    int n = 0;
    const KeyMenuKind* kinds = timeline_key_submenus(&n);
    bool extrap = false, interp = false, easing = false, type = false;
    for (int i = 0; i < n; i++) {
        extrap |= kinds[i] == KEYMENU_EXTRAP;
        interp |= kinds[i] == KEYMENU_INTERP;
        easing |= kinds[i] == KEYMENU_EASING;
        type |= kinds[i] == KEYMENU_TYPE;
    }
    CHECK(extrap, "o menu da linha do tempo tem Extrapolação");
    CHECK(interp && easing && type, "e continua com Interpolação, Easing e Tipo de keyframe");
}

static void test_facil_render_done(void) {
    printf("trava 7: o caminho do que foi gravado fica guardado\n");
    RenderDone d;
    memset(&d, 0, sizeof d);
    render_done_set(&d, "C:\\cenas\\render\\0001-0250.mp4", 250, true);
    CHECK(d.valid && d.video && d.frames == 250 && !strcmp(d.path, "C:\\cenas\\render\\0001-0250.mp4"), "vídeo guardado (%s)",
          d.path);
    char dir[EASY_PATH_MAX];
    render_done_folder(&d, dir, sizeof dir);
    CHECK(!strcmp(dir, "C:\\cenas\\render"), "a pasta do vídeo (%s)", dir);
    render_done_set(&d, "./render/0250.png", 250, false);
    render_done_folder(&d, dir, sizeof dir);
    CHECK(d.valid && !d.video && !strcmp(dir, "./render"), "imagens: a pasta delas (%s)", dir);
    // "Save a copy" (Android: the app's folder is out of reach)
    FILE* f = tl_fopen("facil_video.bin", "wb");
    if (f) {
        fputs("video", f);
        fclose(f);
    }
    render_done_set(&d, "facil_video.bin", 3, true);
    CHECK(!strcmp(render_done_name(&d), "facil_video.bin"), "o nome do arquivo (%s)", render_done_name(&d));
    CHECK(!render_done_copy(&d, "facil_video.bin"), "copiar sobre o próprio arquivo é recusado");
    char got[16] = "";
    CHECK(render_done_copy(&d, "facil_copia.bin"), "salvar uma cópia");
    f = tl_fopen("facil_copia.bin", "rb");
    size_t n = f ? fread(got, 1, sizeof got - 1, f) : 0;
    if (f) fclose(f);
    CHECK(n == 5 && !strcmp(got, "video"), "a cópia é igual (%s)", got);
    tl_remove_file("facil_video.bin");
    tl_remove_file("facil_copia.bin");
    render_done_set(&d, "./render/0001.png", 0, false);
    CHECK(!d.valid, "nada gravado: nada a abrir");
}

static void test_facilidade_all(void) {
    test_facil_render_plan();
    test_facil_mobile_video();
    test_facil_weights();
    test_facil_parent_menu();
    test_facil_cycle();
    test_facil_render_done();
}
