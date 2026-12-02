// Background work with a progress bar (tlender_tests tasks): the task registry (tasks.h), the busy task's steps and
// their ranges, the estimate of steps the code can't measure, the progress of the GPU kernel compiles and the Render X
// prepass split into its own submissions (same image as in one batch). Included by test_core.c after test_renderx.c
// (build_room_scene, rx_settings, the GPU device).
#include "tasks.h"

static void test_task_registry(void) {
    printf("tarefas: registro, progresso, cancelar\n");
    int a = task_begin("Tarefa A", 0), b = task_begin("Tarefa B", TASK_CANCELLABLE);
    CHECK(a > 0 && b > 0 && a != b, "ids distintos (%d, %d)", a, b);
    TaskInfo t;
    CHECK(task_get(a, &t) && t.progress < 0.0f && strcmp(t.name, "Tarefa A") == 0, "começa com o progresso desconhecido");
    task_set_progress(a, 1.7f);
    task_get(a, &t);
    CHECK(t.progress == 1.0f, "progresso preso em 1 (%.2f)", t.progress);
    task_set_progress(a, NAN);
    task_get(a, &t);
    CHECK(t.progress < 0.0f, "NaN = desconhecido");
    task_set_detail(b, "Cubo");
    task_request_cancel(a);
    task_request_cancel(b);
    CHECK(!task_cancel_requested(a), "cancelar não vale para quem não pode parar");
    CHECK(task_cancel_requested(b), "cancelar pedido pela interface");
    TaskInfo list[TL_MAX_TASKS];
    int n = task_snapshot(list, TL_MAX_TASKS), ia = -1, ib = -1;
    for (int i = 0; i < n; i++) {
        if (list[i].id == a) ia = i;
        if (list[i].id == b) ib = i;
    }
    CHECK(ia >= 0 && ib > ia && strcmp(list[ib].detail, "Cubo") == 0, "lista em ordem de início, com o detalhe");
    CHECK(task_visible(&list[ia], list[ia].start + TASK_SHOW_DELAY + 0.01) && !task_visible(&list[ia], list[ia].start),
          "só aparece depois do atraso (nada pisca)");
    task_end(a);
    CHECK(!task_alive(a) && task_alive(b), "terminar uma não mexe na outra");
    task_end(b);
    task_end(b);  // twice: nothing
    task_set_progress(0, 0.5f); // id 0 (a full table): every call accepts it
    CHECK(!task_alive(0), "id 0 nunca vive");
    int ids[TL_MAX_TASKS + 2], made = 0;
    for (int i = 0; i < TL_MAX_TASKS + 2; i++) made += (ids[i] = task_begin("cheia", 0)) > 0;
    CHECK(made <= TL_MAX_TASKS && ids[TL_MAX_TASKS + 1] == 0, "tabela cheia: id 0 (%d criadas)", made);
    for (int i = 0; i < TL_MAX_TASKS + 2; i++) task_end(ids[i]);
    CHECK(task_count() == 0, "todas terminadas");
    // A slot reused by a new task: the old id no longer reaches it (progress and cancel are atomics on the slot).
    int old = task_begin("Velha", TASK_CANCELLABLE);
    task_end(old);
    int fresh = task_begin("Nova", TASK_CANCELLABLE);
    task_set_progress(old, 0.9f);
    task_request_cancel(old);
    task_end(old);
    TaskInfo nt;
    CHECK(fresh != old && task_get(fresh, &nt) && nt.progress < 0.0f && !nt.cancel_requested && task_alive(fresh),
          "id antigo não mexe na tarefa nova do mesmo lugar");
    task_end(fresh);
    TaskInfo none[TL_MAX_TASKS];
    CHECK(task_count() == 0 && task_snapshot(none, TL_MAX_TASKS) == 0, "nada rodando: a lista vem vazia (sem trava)");
}

static void test_task_estimate(void) {
    printf("tarefas: estimativa pelo tempo esperado\n");
    float prev = -1.0f;
    bool mono = true, below = true;
    for (int i = 0; i <= 400; i++) {
        float f = task_estimate((double)i * 0.05, 4.0, 0.97f);
        mono = mono && f >= prev;
        below = below && f < 0.97f;
        prev = f;
    }
    CHECK(mono, "nunca volta");
    CHECK(below, "nunca chega ao fim antes de acabar (teto 0,97)");
    CHECK(fabsf(task_estimate(4.0, 4.0, 1.0f) - 0.8f) < 1e-4f, "80%% no tempo esperado");
    CHECK(task_estimate(8.0, 4.0, 1.0f) > 0.94f, "perto do fim com o dobro do tempo (%.3f)", task_estimate(8.0, 4.0, 1.0f));
    CHECK(task_estimate(0.0, 4.0, 1.0f) == 0.0f, "começa em 0");
}

// The kernels' bar (tasks.h: TaskCompileBatch): seconds of work, the expected times scaled by the real ones, and what is
// left. The case of the report: 32 kernels expected at 2 s each, really ~20 s each (and one of 166 s).
static void test_task_compile_batch(void) {
    printf("tarefas: barra dos kernels pelo tempo real\n");
    // one compile running far past its time, alone: the bar keeps moving and the time left is never 0
    float prev = 0.0f, shown = 0.0f;
    double shown_t = 0.0, left = 0.0, over = -1.0;
    bool moves = true, below = true;
    for (int i = 1; i <= 200; i++) {
        TaskCompileBatch b = { 0 };
        for (int k = 0; k < 31; k++) task_compile_done(&b, 20.0, 2.0);
        task_compile_running(&b, i * 1.0, 2.0);
        float f = task_compile_shown(&shown, &shown_t, task_compile_fraction(&b, 7, &left), (double)i);
        moves = moves && f > prev;
        below = below && f < 0.996f && left > 0.0;
        prev = f;
        over = task_compile_overrun(&b);
    }
    CHECK(moves, "um kernel muito além do esperado: a barra sempre anda (%.4f no fim)", prev);
    CHECK(below, "e não chega ao fim nem diz que falta 0 enquanto ele não acaba (falta %.0f s)", left);
    CHECK(over > 199.0, "o texto pode dizer há quanto tempo ele compila (%.0f s)", over);
    // nothing finished yet, 7 running past their 2 s: the expected times of the waiting ones grow with them
    TaskCompileBatch a = { 0 };
    for (int k = 0; k < 7; k++) task_compile_running(&a, 10.0, 2.0);
    for (int k = 0; k < 25; k++) task_compile_waiting(&a, 2.0);
    double left_a = 0.0;
    float fa = task_compile_fraction(&a, 7, &left_a);
    CHECK(fa < 0.35f && left_a > 25.0 * 10.0 / 7.0 * 0.9,
          "antes de algum acabar, os que esperam contam como os que rodam (%.0f%%, falta %.0f s)", fa * 100.0f, left_a);
    // finished ones twice as slow as expected: the waiting ones expected twice as long
    TaskCompileBatch c = { 0 };
    for (int k = 0; k < 4; k++) task_compile_done(&c, 8.0, 4.0);
    for (int k = 0; k < 4; k++) task_compile_waiting(&c, 4.0);
    double left_c = 0.0;
    float fc = task_compile_fraction(&c, 1, &left_c);
    CHECK(fabs(left_c - 32.0) < 0.5 && fabsf(fc - 0.5f) < 0.01f, "o dobro do esperado: falta o dobro (%.1f s, %.0f%%)", left_c,
          fc * 100.0f);
    // cache hits (fast) say nothing about the cold ones
    TaskCompileBatch h = { 0 };
    for (int k = 0; k < 4; k++) task_compile_done(&h, 0.05, 4.0);
    task_compile_waiting(&h, 4.0);
    double left_h = 0.0;
    task_compile_fraction(&h, 1, &left_h);
    CHECK(fabs(left_h - 4.0) < 0.1, "kernels vindos do cache não encurtam a estimativa (%.1f s)", left_h);
    // what the bar shows: never back, and still moving while the estimate is below it
    shown = 0.0f;
    double t = 0.0;
    float s1 = task_compile_shown(&shown, &t, 0.6f, 100.0);
    float s2 = task_compile_shown(&shown, &t, 0.4f, 110.0);
    CHECK(s1 == 0.6f && s2 > 0.6f && s2 < 0.995f, "a barra não volta e segue andando (%.3f -> %.3f)", s1, s2);
    char txt[32];
    task_format_remaining(42.0, txt, sizeof txt);
    bool f1 = strcmp(txt, "~40 s") == 0;
    task_format_remaining(150.0, txt, sizeof txt);
    bool f2 = strcmp(txt, "~2 min 30 s") == 0;
    task_format_remaining(-1.0, txt, sizeof txt);
    CHECK(f1 && f2 && txt[0] == '\0', "o texto do tempo que falta (~40 s, ~2 min 30 s, vazio sem estimativa)");
}

typedef struct PumpCount {
    int calls;
    float last;
    int id;
} PumpCount;

static void count_pump(void* user) {
    PumpCount* p = user;
    TaskInfo t;
    p->calls++;
    if (task_get(p->id, &t)) p->last = t.progress;
}

static int step_from_thread(void* arg) {
    (void)arg;
    task_step(0.99f); // a worker inside the busy work: ignored
    task_step_push(0.0f, 0.1f);
    return 0;
}

static void test_task_busy_steps(void) {
    printf("tarefas: passos do trabalho que trava (faixas aninhadas, outra thread)\n");
    task_step(0.5f); // nothing busy: nothing happens
    int id = task_begin("Ocupada", 0);
    PumpCount pc = { 0, -1.0f, id };
    task_busy_begin(id, count_pump, &pc);
    task_step(0.5f);
    CHECK(pc.calls == 1 && fabsf(pc.last - 0.5f) < 1e-6f, "um passo chama a bomba com o progresso (%.2f)", pc.last);
    task_step_push(0.0f, 0.7f); // a render: the scene in 0..0.7
    task_step_push(0.5f, 1.0f); //   inside it, the second half
    task_step(0.5f);
    CHECK(fabsf(pc.last - 0.525f) < 1e-5f, "faixas aninhadas: 0,7 x (0,5 + 0,5 x 0,5) = 0,525 (%.4f)", pc.last);
    task_step_pop();
    task_step(1.0f);
    CHECK(fabsf(pc.last - 0.7f) < 1e-5f, "de volta à faixa da cena (%.4f)", pc.last);
    task_step_pop();
    task_step_pop(); // one too many: stays at the whole range
    task_step(0.9f);
    CHECK(fabsf(pc.last - 0.9f) < 1e-5f, "faixa inteira de novo (%.4f)", pc.last);
    int before = pc.calls;
    TlThread* th = tl_thread_start(step_from_thread, NULL);
    tl_thread_join(th);
    task_step(0.95f);
    CHECK(pc.calls == before + 1 && fabsf(pc.last - 0.95f) < 1e-5f,
          "passos de outra thread (o pool) não contam nem mudam a faixa (%.4f)", pc.last);
    task_step_detail("arquivo.fbx");
    TaskInfo t;
    CHECK(task_get(id, &t) && strcmp(t.detail, "arquivo.fbx") == 0, "detalhe do passo");
    task_busy_end();
    int calls = pc.calls;
    task_step(0.1f);
    CHECK(pc.calls == calls, "depois do fim, os passos não fazem nada");
    task_end(id);
}

// The kernels the app warms up: the batch's progress, weighted by each variant's expected compile time.
static void test_pipeline_progress(void) {
    printf("tarefas: progresso da compilação dos kernels da GPU\n");
    if (!g_gpu_ok) {
        printf("  (sem GPU com ray tracing: pulado)\n");
        return;
    }
    // (with one shading point nodes and nodes + volumes take about the same: only both against none)
    CHECK(gpu_device_pipeline_expected_seconds(&g_gpu, 3) > gpu_device_pipeline_expected_seconds(&g_gpu, 0) &&
              gpu_device_pipeline_expected_seconds(&g_gpu, 2) > gpu_device_pipeline_expected_seconds(&g_gpu, 0),
          "nodes + volumes e nodes demoram mais que nenhum (%.1f, %.1f, %.1f s)",
          gpu_device_pipeline_expected_seconds(&g_gpu, 3), gpu_device_pipeline_expected_seconds(&g_gpu, 2),
          gpu_device_pipeline_expected_seconds(&g_gpu, 0));
    GpuPipeProgress p;
    // Everything the earlier tests compiled is ready: the batch is the warm-up variants still to compile (every engine's:
    // gpu_device_warm_pipelines), the slots it moved out of "none".
    while (gpu_device_pipelines_progress(&g_gpu, &p)) tl_sleep_seconds(0.01);
    static int32_t before[GPU_PIPE_ALL];
    for (int i = 0; i < GPU_PIPE_ALL; i++) before[i] = tl_atomic_load(&g_gpu.pipe_state[i]);
    gpu_device_warm_pipelines(&g_gpu);
    int expected = 0;
    for (int i = 0; i < GPU_PIPE_ALL; i++) expected += before[i] == 0 && tl_atomic_load(&g_gpu.pipe_state[i]) != 0;
    bool any = gpu_device_pipelines_progress(&g_gpu, &p);
    int total = p.total;
    float last = p.fraction;
    bool mono = true;
    double t0 = tl_time_seconds();
    while (any && tl_time_seconds() - t0 < 3600.0) { // cold, the variants of every feature take minutes
        any = gpu_device_pipelines_progress(&g_gpu, &p);
        if (any) {
            if (!(p.fraction >= last - 1e-6f && p.done <= p.total && p.total == total))
                printf("  fração %.4f -> %.4f, %d de %d (lote %d)\n", last, p.fraction, p.done, p.total, total);
            mono = mono && p.fraction >= last - 1e-6f && p.done <= p.total && p.total == total;
            last = p.fraction;
        }
        tl_sleep_seconds(0.005);
    }
    // With the cache file every variant comes back at once: the batch may be over before the first look.
    CHECK(total == 0 || total == expected, "lote do aquecimento: as variantes que faltavam (%d de %d)", total, expected);
    CHECK(mono, "a fração só cresce e o total não muda");
    CHECK(!gpu_device_pipelines_progress(&g_gpu, &p), "fila vazia: nada a mostrar");
}

// Render X on the GPU: the app sends the prepass a few passes per submission; the image is the one of a single batch.
static void test_gpu_prepass_split(void) {
    printf("tarefas: pré-passe do Render X em várias submissões na GPU\n");
    if (!g_gpu_ok) {
        printf("  (sem GPU com ray tracing: pulado)\n");
        return;
    }
    static Scene s;
    build_room_scene(&s, 96, 64);
    rx_settings(&s, 8, 0.0f, true);
    s.render.x_cache_passes = 12;
    size_t px = 96 * 64;
    float* one = malloc(px * 12);
    float* split = malloc(px * 12);
    char err[256] = "";
    GpuRenderJob* job = gpu_render_start(&g_gpu, &s, err, sizeof err);
    RenderStatus st;
    if (job) {
        gpu_render_wait(job);
        gpu_render_get_status(job, &st);
        CHECK(st.prepass_total == 12 && st.prepass_done == 12 && st.prepass_fraction == 1.0f,
              "um lote: os 12 passes contados (%d de %d)", st.prepass_done, st.prepass_total);
        gpu_render_read(job, one, NULL, NULL);
        gpu_render_free(job);
    }
    g_gpu.async_pipelines = true; // what the app sets: the prepass goes 2 passes at a time, then by GPU time
    job = gpu_render_start(&g_gpu, &s, err, sizeof err);
    int seen = 0, steps = 0;
    bool mono = true;
    int last = 0;
    if (job) {
        while (gpu_render_step(job) && steps < 100000) {
            gpu_render_get_status(job, &st);
            if (st.prepass_done > 0 && st.prepass_done < st.prepass_total) seen++;
            mono = mono && st.prepass_done >= last;
            last = st.prepass_done;
            steps++;
            tl_sleep_seconds(0.0005);
        }
        gpu_render_read(job, split, NULL, NULL);
        gpu_render_free(job);
    }
    g_gpu.async_pipelines = false;
    CHECK(seen > 0, "o progresso do pré-passe aparece entre as submissões (%d vezes)", seen);
    CHECK(mono, "os passes prontos só crescem");
    float maxd = 0.0f;
    for (size_t i = 0; i < px * 3; i++) maxd = fmaxf(maxd, fabsf(one[i] - split[i]));
    // The cache (integer sums) is the same; the samples after it may come in batches of other sizes, which only regroups
    // the float sums (~1e-6).
    CHECK(job && maxd < 1e-4f, "mesma imagem que num lote só (diferença %.2g)", maxd);
    free(one);
    free(split);
    scene_clear(&s);
}

// Crash of 0.50_b (28/11): the Rendered viewport's rebuild ran as a busy task; it freed the job and kept the freed pointer
// in r->gpu while gpu_render_create built the scene, whose task_step drew the UI (busy_pump -> ui_draw_viewport ->
// gpu_render_get_status) through r->gpu: a read of freed memory in gpu_device_pipeline_expected_seconds. The pump here
// reads the field as the UI does; the freed job is told by its address (not read: the test itself stays defined).
typedef struct ReentryPump {
    GpuRenderJob** slot;
    GpuRenderJob* freed;
    int calls, saw_freed, read;
} ReentryPump;

static void reentry_pump(void* user) {
    ReentryPump* p = user;
    p->calls++;
    GpuRenderJob* j = *p->slot;
    if (j && j == p->freed) {
        p->saw_freed++;
        return;
    }
    if (j) { // what ui_draw_viewport does with a job in the field
        RenderStatus st;
        gpu_render_get_status(j, &st);
        p->read++;
    }
}

static void test_vp_rebuild_reentry(void) {
    printf("tarefas: a vista Renderizada reconstruída numa tarefa ocupada não deixa o job liberado à vista da interface\n");
    if (!g_gpu_ok) {
        printf("  (sem GPU com ray tracing: pulado)\n");
        return;
    }
    static Scene s;
    build_room_scene(&s, 48, 32);
    char err[256] = "";
    GpuRenderJob* slot = gpu_render_create(&g_gpu, &s, NULL, 4, err, sizeof err);
    CHECK(slot != NULL, "o primeiro job da vista: %s", err);
    if (!slot) {
        scene_clear(&s);
        return;
    }
    ReentryPump p = { &slot, slot, 0, 0, 0 };
    int id = task_begin("Atualizando a viewport renderizada", 0);
    task_busy_begin(id, reentry_pump, &p);
    GpuRenderJob* got = gpu_render_replace(&slot, &g_gpu, &s, NULL, 4, err, sizeof err);
    task_busy_end();
    task_end(id);
    CHECK(p.calls > 0, "a construção da cena desenhou a interface (%d vezes)", p.calls);
    CHECK(p.saw_freed == 0, "a interface nunca leu o job liberado (%d de %d vezes)", p.saw_freed, p.calls);
    CHECK(got != NULL && got == slot, "o campo fica com o job novo: %s", err);
    if (slot) {
        gpu_render_wait(slot);
        RenderStatus st;
        gpu_render_get_status(slot, &st);
        CHECK(st.finished && st.samples_done == 4, "o job novo renderiza (%d de 4 amostras)", st.samples_done);
    }
    gpu_render_free(slot);
    scene_clear(&s);
}

static void test_tasks_all(void) {
    test_vp_rebuild_reentry();
    test_task_registry();
    test_task_estimate();
    test_task_compile_batch();
    test_task_busy_steps();
    test_gpu_prepass_split();
    test_pipeline_progress();
}
