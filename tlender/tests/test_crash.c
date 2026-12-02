// Crash and bug reports (tlender_tests crash-test): the log ring, unique names, the bug report folder with its images,
// and child processes that crash on purpose in every way the handler catches (crash-child <kind> <folder>): each must
// leave a new Tlender_crash_<date>.txt with the kind, the stack with the function names (from the .pdb), the log, the
// actions, the app's state and the emergency save, and a minidump. Included by test_core.c.
#include "bugreport.h"
#include "crashlog.h"

void crash_test_cpp_throw(void); // tests/test_crash_cpp.cpp: an unhandled C++ exception (std::runtime_error)
// tests/test_crash_proc.c (Win32 in a unit of its own)
bool test_run_self(const char* args, int timeout_ms, uint32_t* exit_code);
bool test_temp_folder(const char* name, char* out, size_t cap);
void test_make_folder(const char* path);
long test_file_size(const char* path);
void test_remove_tree(const char* dir);
void* test_message_window_create(void);
void test_message_window_destroy(void* hwnd);
void test_pump_messages_for(double seconds);

static char* read_text_file(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* s = malloc((size_t)n + 1);
    if (s) {
        size_t got = fread(s, 1, (size_t)n, f);
        s[got] = 0;
        if (len) *len = got;
    }
    fclose(f);
    return s;
}

static void test_crash_log_ring(void) {
    printf("relatórios: anel do log e das ações\n");
    tl_log_clear();
    for (int i = 0; i < CRASH_LOG_LINES + 40; i++) tl_log_text(TL_LOG_INFO, "linha", (size_t)-1);
    tl_log_text(TL_LOG_ERROR, "a última\nduas linhas", (size_t)-1);
    static char dump[CRASH_LOG_LINES * 400];
    tl_log_dump(dump, sizeof dump, 200);
    int lines = 0;
    for (char* c = dump; *c; c++) lines += *c == '\n';
    CHECK(lines == 200, "o log mostra as últimas 200 linhas (%d)", lines);
    CHECK(strstr(dump, "erro ") && strstr(dump, "a última duas linhas"), "nível e texto da última linha");
    CHECK(tl_log_count() == CRASH_LOG_LINES + 41, "contagem total (%d)", tl_log_count());
    tl_log_dump(dump, 64, -1); // small buffer: cut, still terminated
    CHECK(strlen(dump) < 64, "buffer pequeno cortado sem estourar");
    for (int i = 0; i < CRASH_ACTIONS + 10; i++) tl_log_action("ação %d\ncom dica", i);
    tl_log_actions_dump(dump, sizeof dump, 50);
    lines = 0;
    for (char* c = dump; *c; c++) lines += *c == '\n';
    char last[32];
    snprintf(last, sizeof last, "ação %d\n", CRASH_ACTIONS + 9);
    CHECK(lines == 50 && strstr(dump, last) && !strstr(dump, "com dica"), "últimas 50 ações, só a primeira linha (%d)",
          lines);
    static char ctx[256 * 1024];
    size_t n = crash_context_markdown(ctx, sizeof ctx, CRASH_CTX_ALL);
    CHECK(n > 0 && strstr(ctx, "## Programa e sistema") && strstr(ctx, "## Últimas ações") && strstr(ctx, "## Log") &&
              strstr(ctx, "**Versão**") && strstr(ctx, "**Memória livre**"),
          "contexto em Markdown com as seções");
}

static void test_crash_unique_names(const char* dir) {
    printf("relatórios: nomes únicos (nunca sobrescreve)\n");
    char p1[1100], p2[1100], p3[1100];
    bool a = crash_create_unique(dir, "Tlender_crash", "2026-10-24_15-30-05", ".txt", p1, sizeof p1);
    FILE* f = tl_fopen(p1, "wb");
    if (f) {
        fputs("conteúdo do primeiro", f);
        fclose(f);
    }
    bool b = crash_create_unique(dir, "Tlender_crash", "2026-10-24_15-30-05", ".txt", p2, sizeof p2);
    bool c = crash_create_unique(dir, "Tlender_crash", "2026-10-24_15-30-05", ".txt", p3, sizeof p3);
    CHECK(a && b && c, "três arquivos criados");
    CHECK(strstr(p1, "Tlender_crash_2026-10-24_15-30-05.txt") && strstr(p2, "Tlender_crash_2026-10-24_15-30-05_2.txt") &&
              strstr(p3, "Tlender_crash_2026-10-24_15-30-05_3.txt"),
          "sequência: sem número, _2, _3 (%s)", p3);
    char* s = read_text_file(p1, NULL);
    CHECK(s && !strcmp(s, "conteúdo do primeiro"), "o primeiro não foi sobrescrito");
    free(s);
    char stamp[64];
    crash_timestamp(stamp, sizeof stamp);
    CHECK(strlen(stamp) == 19 && stamp[4] == '-' && stamp[10] == '_' && stamp[13] == '-', "data no nome: %s", stamp);
    CHECK(!crash_create_unique("Z:/nao/existe/pasta", "x", stamp, ".txt", p1, sizeof p1), "pasta que não existe: falso");
}

static void test_bugreport_slug(void) {
    printf("relatórios: nome da pasta do bug\n");
    char s[64];
    bugreport_slug("Erro ao renderizar: ção!", s, sizeof s);
    CHECK(!strcmp(s, "erro-ao-renderizar-cao"), "acentos e pontuação: %s", s);
    bugreport_slug("   ", s, sizeof s);
    CHECK(!strcmp(s, "bug"), "vazio vira bug: %s", s);
    bugreport_slug("Viewport travada no Modo Sculpt com 5 M de triângulos e o dyntopo ligado no máximo", s, sizeof s);
    CHECK(strlen(s) <= 48 && s[strlen(s) - 1] != '-', "no máximo 48 caracteres, sem traço no fim: %s", s);
    bugreport_slug("日本 test", s, sizeof s);
    CHECK(!strcmp(s, "test"), "caracteres fora do latim saem: %s", s);
}

static uint8_t* gradient_image(int w, int h, int seed) {
    uint8_t* p = malloc((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t* q = p + ((size_t)y * w + x) * 4;
            q[0] = (uint8_t)(x * 255 / (w - 1));
            q[1] = (uint8_t)(y * 255 / (h - 1));
            q[2] = (uint8_t)(seed * 40);
            q[3] = 255;
        }
    return p;
}

static void test_bugreport_save(const char* base) {
    printf("relatórios: bug report com imagens\n");
    tl_log(TL_LOG_WARN, "linha do log para o bug report");
    tl_log_action("ação antes do bug report");
    BugImage imgs[2];
    memset(imgs, 0, sizeof imgs);
    imgs[0].rgba = gradient_image(64, 40, 1);
    imgs[0].width = 64;
    imgs[0].height = 40;
    snprintf(imgs[0].label, sizeof imgs[0].label, "Captura da janela");
    imgs[1].rgba = gradient_image(17, 9, 3);
    imgs[1].width = 17;
    imgs[1].height = 9;
    snprintf(imgs[1].label, sizeof imgs[1].label, "foto.png");
    BugReportData r = { "Viewport pisca: ção", "A viewport pisca ao girar.\nSegunda linha.", "1. Abrir\n2. Girar", imgs, 2, true };
    char dir1[1100], file1[1100], dir2[1100], file2[1100], err[300];
    bool ok1 = bugreport_save(&r, base, dir1, sizeof dir1, file1, sizeof file1, err, sizeof err);
    bool ok2 = bugreport_save(&r, base, dir2, sizeof dir2, file2, sizeof file2, err, sizeof err);
    CHECK(ok1 && ok2, "dois relatórios salvos (%s)", err);
    CHECK(strcmp(dir1, dir2) != 0, "duas pastas diferentes no mesmo segundo: %s / %s", dir1, dir2);
    CHECK(strstr(dir1, "bugReport") && strstr(dir1, "viewport-pisca-cao_2"), "pasta bugReport/<título>_<data>: %s", dir1);
    size_t len = 0;
    char* md = read_text_file(file1, &len);
    CHECK(md && strstr(md, "# Bug: Viewport pisca: ção") && strstr(md, "A viewport pisca ao girar.\nSegunda linha.") &&
              strstr(md, "1. Abrir\n2. Girar"),
          "título, descrição e passos no report.md");
    CHECK(md && strstr(md, "![Captura da janela](imagem_01.png)") && strstr(md, "![foto.png](imagem_02.png)"),
          "imagens referenciadas no Markdown");
    CHECK(md && strstr(md, "## Programa e sistema") && strstr(md, "linha do log para o bug report") &&
              strstr(md, "ação antes do bug report"),
          "sistema, log e ações no relatório");
    free(md);
    char png[1200];
    snprintf(png, sizeof png, "%s/imagem_02.png", dir1);
    int w = 0, h = 0;
    char perr[200];
    uint8_t* back = png_read_rgba(png, &w, &h, perr, sizeof perr);
    CHECK(back && w == 17 && h == 9 && !memcmp(back, imgs[1].rgba, (size_t)17 * 9 * 4), "PNG igual à imagem (%dx%d)", w, h);
    free(back);
    // Without context and without images
    BugReportData r2 = { "", "só texto", "", NULL, 0, false };
    char dir3[1100], file3[1100];
    bool ok3 = bugreport_save(&r2, base, dir3, sizeof dir3, file3, sizeof file3, err, sizeof err);
    md = ok3 ? read_text_file(file3, NULL) : NULL;
    CHECK(ok3 && strstr(dir3, "bugReport") && strstr(dir3, "bug_2") && md && strstr(md, "só texto") && !strstr(md, "## Log"),
          "sem título (pasta bug_...), sem contexto");
    free(md);
    int tw = 0, th = 0;
    uint8_t* small = bugreport_downscale(imgs[0].rgba, 64, 40, 16, &tw, &th);
    CHECK(small && tw == 16 && th == 10, "miniatura 16x10 (%dx%d)", tw, th);
    free(small);
    free(imgs[0].rgba);
    free(imgs[1].rgba);
}

#ifdef _WIN32
// The child: the handler with a test state and save, a log line and an action, then the crash.
static bool child_state_called;
static void child_state(char* out, size_t cap, void* user) {
    (void)user;
    child_state_called = true;
    snprintf(out, cap, "- **Estado de teste**: ok-123\n");
}
static bool child_save(const char* path, void* user) {
    (void)user;
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    fputs("TLENDER cena de teste\n", f);
    fclose(f);
    return true;
}

static volatile int g_child_after; // written after the crash call: no tail call, crash_child_run stays in the stack
static __declspec(noinline) void crash_child_run(const char* kind) {
    if (!strcmp(kind, "cpp")) crash_test_cpp_throw();
    else crash_test(kind);
    g_child_after++;
}

static int crash_child_main(const char* kind, const char* dir) {
    CrashConfig cfg = { dir, false, true };
    crash_install(&cfg);
    CrashHooks hooks = { child_state, child_save, NULL };
    crash_set_hooks(&hooks);
    crash_set_gpu("GPU de teste", 0x10DE, (591u << 22) | (59u << 14), (1u << 22) | (3u << 12), 12ull << 30);
    crash_set_app_memory(2ull << 30, 11ull << 30, 9, 45ull << 20);
    tl_log(TL_LOG_INFO, "linha de log de teste 4711");
    tl_log_action("ação de teste 42");
    crash_child_run(kind);
    return 0; // an unknown kind
}

typedef struct CrashCase {
    const char* kind;
    const char* expect[4]; // all must be in the report ("a|b": either)
} CrashCase;

static bool has_any(const char* text, const char* alts) {
    char buf[256];
    snprintf(buf, sizeof buf, "%s", alts);
    for (char* t = strtok(buf, "|"); t; t = strtok(NULL, "|"))
        if (strstr(text, t)) return true;
    return false;
}

typedef struct DirList {
    char names[64][256];
    int count;
} DirList;
static void list_add(void* user, const char* name) {
    DirList* l = user;
    if (l->count < 64 && !strncmp(name, "Tlender_crash_", 14) && strstr(name, ".txt") && !strstr(name, "_cena"))
        snprintf(l->names[l->count++], sizeof l->names[0], "%s", name);
}

static bool name_pattern_ok(const char* n) {
    // Tlender_crash_YYYY-MM-DD_HH-MM-SS[_k].txt
    const char* d = n + 14;
    if (strlen(d) < 23) return false;
    for (int i = 0; i < 19; i++) {
        char c = d[i];
        bool sep = i == 4 || i == 7 || i == 13 || i == 16;
        if (i == 10) {
            if (c != '_') return false;
        } else if (sep ? c != '-' : (c < '0' || c > '9')) return false;
    }
    return !strcmp(d + 19, ".txt") || (d[19] == '_' && strstr(d + 19, ".txt"));
}

static void test_crash_children(const char* base) {
    printf("relatórios: processos que travam (um relatório por crash)\n");
    static const CrashCase cases[] = {
        { "acesso", { "Violação de acesso", "crash_test_access_violation", "escrita no endereço 0x0000000000000010" } },
        { "divisao", { "Divisão inteira por zero", "crash_test_divide", "EXCEPTION_INT_DIVIDE_BY_ZERO" } },
        { "abort", { "abort() foi chamado", "crash_child_run", "**Onde**: `crash_child_run" } },
        { "pilha", { "Estouro de pilha", "crash_test_recurse", "repetido" } },
        { "parametro", { "Parâmetro inválido", "crash_test_invalid_parameter", NULL } },
        { "purecall", { "virtual pura", "crash_child_run", NULL } },
        { "heap", { "Heap corrompido|Violação de acesso", "crash_test", "No código do Tlender|**Onde**: `crash_test" } },
        { "thread", { "Violação de acesso", "crash_test_thread_main", NULL } },
        { "pool", { "Violação de acesso", "crash_test_pool_item|crash_test_thread_main", NULL } },
        { "imgui", { "Assert do ImGui", "assert de teste", "crash_child_run" } },
        { "gpu", { "VK_ERROR_DEVICE_LOST", "A GPU parou de responder", NULL } },
        { "cpp", { "Exceção C++ não tratada", "std::runtime_error", "exceção C++ de teste", "No código do Tlender**: `crash_test_cpp_throw" } },
    };
    char crash_dir[1100];
    snprintf(crash_dir, sizeof crash_dir, "%s/crashes", base);
    DirList before = { 0 };
    tl_list_dir(crash_dir, list_add, &before);
    int n_cases = (int)(sizeof cases / sizeof cases[0]);
    for (int ci = 0; ci < n_cases; ci++) {
        const CrashCase* cc = &cases[ci];
        int failed_before = g_failed;
        char args[1400];
        snprintf(args, sizeof args, "crash-child %s \"%s\"", cc->kind, base);
        double t0 = tl_time_seconds();
        uint32_t code = 0;
        bool ended = test_run_self(args, 180000, &code);
        CHECK(ended && code != 0, "%s: o processo terminou com erro (código 0x%08X, %.1f s)", cc->kind, code,
              tl_time_seconds() - t0);
        printf("  %s: código 0x%08X, %.1f s\n", cc->kind, code, tl_time_seconds() - t0);
        // The new report: in the folder now and not before
        DirList after = { 0 };
        tl_list_dir(crash_dir, list_add, &after);
        const char* fresh = NULL;
        int fresh_count = 0;
        for (int i = 0; i < after.count; i++) {
            bool old = false;
            for (int j = 0; j < before.count; j++) old |= !strcmp(after.names[i], before.names[j]);
            if (!old) {
                fresh = after.names[i];
                fresh_count++;
            }
        }
        CHECK(fresh_count == 1, "%s: um relatório novo (%d)", cc->kind, fresh_count);
        if (!fresh) continue;
        CHECK(name_pattern_ok(fresh), "%s: nome Tlender_crash_<data>.txt (%s)", cc->kind, fresh);
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", crash_dir, fresh);
        char* text = read_text_file(path, NULL);
        CHECK(text && strstr(text, "# Tlender: relatório de crash"), "%s: relatório legível", cc->kind);
        if (text) {
            for (int e = 0; e < 4; e++)
                if (cc->expect[e]) CHECK(has_any(text, cc->expect[e]), "%s: o relatório diz \"%s\"", cc->kind, cc->expect[e]);
            CHECK(strstr(text, "## Pilha da thread que travou") && strstr(text, ".c:"), "%s: pilha com arquivo e linha",
                  cc->kind);
            CHECK(strstr(text, "linha de log de teste 4711") && strstr(text, "ação de teste 42"), "%s: log e ações",
                  cc->kind);
            CHECK(strstr(text, "Estado de teste**: ok-123"), "%s: estado do app", cc->kind);
            CHECK(strstr(text, "GPU de teste") && strstr(text, "driver 591.59"), "%s: GPU e driver", cc->kind);
            CHECK(strstr(text, "**VRAM**: 2.00 GB em uso de 11.00 GB") && strstr(text, "**Memória do desfazer**: 9 passos, 45.0 MB"),
                  "%s: VRAM e tamanho do desfazer", cc->kind);
            CHECK(strstr(text, "## Outras threads") && strstr(text, "## Módulos carregados"), "%s: threads e módulos",
                  cc->kind);
            CHECK(strstr(text, "A cena foi salva em"), "%s: salvamento de emergência", cc->kind);
        }
        if (text && g_failed != failed_before) { // the report of a failing case, for the log
            const char* st = strstr(text, "## Pilha da thread que travou");
            printf("%.2500s\n", st ? st : text);
        }
        free(text);
        // The minidump and the saved scene next to it
        char dmp[1400], scene[1400];
        snprintf(dmp, sizeof dmp, "%s", path);
        memcpy(dmp + strlen(dmp) - 4, ".dmp", 4);
        snprintf(scene, sizeof scene, "%.*s_cena.tlend", (int)(strlen(path) - 4), path);
        long dsize = test_file_size(dmp);
        CHECK(dsize > 4096, "%s: minidump com o mesmo nome (%ld bytes)", cc->kind, dsize);
        char* sc = read_text_file(scene, NULL);
        CHECK(sc && strstr(sc, "TLENDER cena de teste"), "%s: cena salva ao lado", cc->kind);
        free(sc);
        // The marker for the next start points to this report
        char marker[1200];
        snprintf(marker, sizeof marker, "%s/ultimo_crash.txt", crash_dir);
        char* mk = read_text_file(marker, NULL);
        CHECK(mk && strstr(mk, fresh), "%s: aviso para a próxima abertura", cc->kind);
        free(mk);
        // and the offer the next start makes from it: when it crashed, and the scene saved then, with date and time
        RecoveryOffer ro;
        recovery_offer_build(path, NULL, &ro);
        char rhead[200], rtext[300];
        int64_t rnow = (int64_t)time(NULL);
        recovery_crash_headline(&ro, rhead, sizeof rhead);
        recovery_describe(&ro, RECOVERY_CRASH_SCENE, rnow, rtext, sizeof rtext);
        CHECK(ro.crashed && ro.best == RECOVERY_CRASH_SCENE && ro.crash_time > rnow - 900 && ro.crash_time <= rnow + 5 && strchr(rhead, ':') &&
              strchr(rtext, ':') && strstr(rtext, TR("Cena salva no travamento")),
              "%s: oferta de recuperação com data e hora (%s | %s)", cc->kind, rhead, rtext);
        before = after;
    }
    // Every name distinct (several crashes in the same second get _2, _3...)
    DirList all = { 0 };
    tl_list_dir(crash_dir, list_add, &all);
    bool distinct = true;
    for (int i = 0; i < all.count; i++)
        for (int j = i + 1; j < all.count; j++) distinct &= strcmp(all.names[i], all.names[j]) != 0;
    CHECK(all.count >= n_cases && distinct, "%d relatórios com nomes distintos", all.count);
}
#endif

// What can be recovered after a crash (recovery.h, N3b): the offer with its dates and times.
static void test_recovery_offer(const char* base) {
    printf("relatórios: oferta de recuperação com data e hora\n");
    char report[1300], scene[1300], autosave[1300], none[1300];
    snprintf(report, sizeof report, "%s/crashes/Tlender_crash_2026-11-11_10-00-00.txt", base);
    snprintf(scene, sizeof scene, "%s/crashes/Tlender_crash_2026-11-11_10-00-00_cena.tlend", base);
    snprintf(autosave, sizeof autosave, "%s/autosave_teste.tlend", base);
    snprintf(none, sizeof none, "%s/nao_existe.tlend", base);
    RecoveryOffer o;
    recovery_offer_build(NULL, none, &o);
    char text[300];
    recovery_describe(&o, RECOVERY_AUTOSAVE, 0, text, sizeof text);
    CHECK(!o.crashed && o.best == RECOVERY_NONE && !recovery_path(&o, RECOVERY_AUTOSAVE, NULL) && text[0] == '\0',
          "fechou normal e sem autossalvamento: nada a oferecer");
    FILE* f = tl_fopen(autosave, "wb");
    if (f) {
        fputs("TLENDER autossalvamento de teste", f);
        fclose(f);
    }
    int64_t now = (int64_t)time(NULL);
    recovery_offer_build(NULL, autosave, &o);
    recovery_describe(&o, RECOVERY_AUTOSAVE, now, text, sizeof text);
    char year[8];
    time_t tt = (time_t)now;
    strftime(year, sizeof year, "%Y", localtime(&tt));
    CHECK(!o.crashed && o.best == RECOVERY_AUTOSAVE && o.autosave_time > now - 600 && o.autosave_time <= now + 5 && strstr(text, year) &&
          strchr(text, ':') && strstr(text, TR("Autossalvamento")),
          "só o autossalvamento: oferecido com a data e a hora (%s)", text);
    // a crash: the report and the scene saved with it
    f = tl_fopen(report, "wb");
    if (f) {
        fputs("# Tlender: relatório de crash", f);
        fclose(f);
    }
    recovery_offer_build(report, autosave, &o);
    char head[200];
    recovery_crash_headline(&o, head, sizeof head);
    CHECK(o.crashed && !o.crash_scene[0] && o.best == RECOVERY_AUTOSAVE && strstr(head, year) && strchr(head, ':'),
          "crash sem cena salva: a oferta é o autossalvamento, e o aviso diz quando foi (%s)", head);
    f = tl_fopen(scene, "wb");
    if (f) {
        fputs("TLENDER cena de teste", f);
        fclose(f);
    }
    recovery_offer_build(report, autosave, &o);
    recovery_describe(&o, RECOVERY_CRASH_SCENE, now, text, sizeof text);
    int64_t t = 0;
    CHECK(o.crash_scene[0] && o.best == RECOVERY_CRASH_SCENE && recovery_path(&o, RECOVERY_CRASH_SCENE, &t) && t >= o.autosave_time &&
          strstr(text, TR("Cena salva no travamento")) && strstr(text, year),
          "crash com cena salva depois do autossalvamento: ela é a mais recente (%s)", text);
    recovery_offer_build(report, none, &o);
    CHECK(o.best == RECOVERY_CRASH_SCENE && !o.autosave[0], "crash sem autossalvamento: a cena do crash");
    // the words for "how long ago", and a date written the same way every time
    char ago[64], when[64];
    recovery_format_ago(1000, 1030, ago, sizeof ago);
    bool a1 = !strcmp(ago, TR("agora há pouco"));
    recovery_format_ago(1000, 1000 + 5 * 60 + 3, ago, sizeof ago);
    bool a2 = strstr(ago, "5") != NULL;
    recovery_format_ago(1000, 1000 + 3 * 3600 + 5, ago, sizeof ago);
    bool a3 = strstr(ago, "3") != NULL;
    recovery_format_ago(1000, 1000 + 4 * 86400, ago, sizeof ago);
    bool a4 = strstr(ago, "4") != NULL;
    recovery_format_ago(2000, 1000, ago, sizeof ago);
    recovery_format_time(0, when, sizeof when);
    CHECK(a1 && a2 && a3 && a4 && ago[0] == '\0' && when[0] == '\0', "há pouco, minutos, horas, dias; data desconhecida fica vazia");
    recovery_format_time(now, when, sizeof when);
    CHECK(strlen(when) == 16 && strstr(when, year), "data e hora com 16 caracteres (%s)", when);
    tl_remove_file(report);
    tl_remove_file(scene);
    tl_remove_file(autosave);
}

static void test_crash_all_in(bool children) {
#ifdef _WIN32
    char base[1100], crashes[1200];
    if (!test_temp_folder("tlender_relatórios", base, sizeof base)) {
        CHECK(false, "pasta temporária");
        return;
    }
    snprintf(crashes, sizeof crashes, "%s/crashes", base);
    test_make_folder(crashes);
    test_crash_log_ring();
    test_crash_unique_names(crashes);
    test_bugreport_slug();
    test_bugreport_save(base);
    test_recovery_offer(base);
    if (children) test_crash_children(base);
    if (!getenv("TLENDER_CRASH_KEEP")) test_remove_tree(base);
    else printf("  (relatórios mantidos em %s)\n", base);
#else
    (void)children;
    test_crash_log_ring();
    test_bugreport_slug();
#endif
}

static void test_crash_all(void) { test_crash_all_in(true); }

// --- The main thread's watchdog (crashlog.h, tl_watchdog_*): a "main" thread of the test that hangs, one that pumps
// (a long operation with the progress bar beats) and one in a modal loop (a window answering messages, no beat) ---
#ifdef _WIN32
typedef struct WatchCase {
    int mode; // 0 hangs 1.8 s, 1 beats for 2 s, 2 pumps a window's messages for 2 s without beating
    const char* dir;
    bool started;
} WatchCase;
static volatile int g_watch_sink;
static __declspec(noinline) void watchdog_test_blocked(double seconds) {
    tl_sleep_seconds(seconds); // what a hung main thread does: nothing the loop sees
    g_watch_sink++;
}
static void watch_beat_for(double seconds) {
    double t0 = tl_time_seconds();
    while (tl_time_seconds() - t0 < seconds) {
        tl_watchdog_beat();
        tl_sleep_seconds(0.02);
    }
}
static int watch_thread(void* arg) {
    WatchCase* c = arg;
    void* hwnd = c->mode == 2 ? test_message_window_create() : NULL;
    TlWatchdogConfig cfg = { 0.4, 1.0, hwnd, c->dir };
    c->started = tl_watchdog_start(&cfg);
    watch_beat_for(0.3);
    if (c->mode == 0) {
        watchdog_test_blocked(1.8);
        watch_beat_for(0.8); // it comes back: the watchdog notes after how long
    } else if (c->mode == 1) {
        watch_beat_for(2.0);
    } else {
        test_pump_messages_for(2.0); // a modal dialog's loop: messages answered, the app's loop stopped
    }
    test_message_window_destroy(hwnd);
    return 0;
}

static void test_watchdog_in(const char* base) {
    printf("vigia da thread principal: travada simulada, operação que bombeia, laço modal\n");
    char dir[1200];
    snprintf(dir, sizeof dir, "%s/travadas", base);
    test_make_folder(dir);
    crash_set_app_memory(3ull << 30, 12ull << 30, 17, 123ull << 20);
    tl_log_action("ação antes da travada 77");
    char line[512];
    crash_memory_line(line, sizeof line);
    CHECK(strstr(line, "privada") && strstr(line, "VRAM 3.00 de 12.00 GB") && strstr(line, "desfazer 17 passos, 123.0 MB"),
          "linha de memória com RAM, VRAM e desfazer (%s)", line);
    static const char* const names[] = { "travada de 1,8 s", "operação que bombeia", "laço modal (janela responde)" };
    for (int mode = 0; mode < 3; mode++) {
        TlWatchdogStats s0, s;
        int failed_before = g_failed;
        tl_watchdog_stats(&s0);
        WatchCase c = { mode, dir, false };
        tl_thread_join(tl_thread_start(watch_thread, &c));
        tl_watchdog_stop();
        tl_watchdog_stats(&s);
        CHECK(c.started, "%s: o vigia começou", names[mode]);
        if (mode != 0) {
            CHECK(s.warnings == s0.warnings && s.reports == s0.reports, "%s: nenhuma travada (avisos %d, relatórios %d)",
                  names[mode], s.warnings - s0.warnings, s.reports - s0.reports);
            continue;
        }
        CHECK(s.warnings == s0.warnings + 1 && s.reports == s0.reports + 1 && s.recoveries == s0.recoveries + 1,
              "%s: um aviso, um relatório, uma volta (%d, %d, %d)", names[mode], s.warnings - s0.warnings,
              s.reports - s0.reports, s.recoveries - s0.recoveries);
        CHECK(s.last_hang_seconds > 1.2 && s.last_hang_seconds < 4.0, "%s: duração medida %.2f s", names[mode],
              s.last_hang_seconds);
        char* text = s.last_report[0] ? read_text_file(s.last_report, NULL) : NULL;
        CHECK(text && strstr(text, "# Tlender: relatório de travada") && strstr(s.last_report, "Tlender_travada_"),
              "%s: relatório de travada em travadas/ (%s)", names[mode], s.last_report);
        if (text) {
            CHECK(strstr(text, "## Pilha da thread principal") && strstr(text, "watchdog_test_blocked"),
                  "%s: a pilha da thread parada com a função", names[mode]);
            CHECK(strstr(text, "VRAM") && strstr(text, "17 passos"), "%s: VRAM e desfazer no relatório", names[mode]);
            CHECK(strstr(text, "ação antes da travada 77"), "%s: últimas ações", names[mode]);
            CHECK(strstr(text, "voltou a responder"), "%s: o relatório diz que voltou", names[mode]);
            if (g_failed != failed_before) printf("%.3000s\n", text);
        }
        free(text);
        static char dump[CRASH_LOG_LINES * (CRASH_LOG_LINE_LEN + 32)];
        tl_log_dump(dump, sizeof dump, CRASH_LOG_LINES);
        CHECK(strstr(dump, "travada: a thread principal não responde") && strstr(dump, "watchdog_test_blocked") &&
                  strstr(dump, "voltou a responder"),
              "%s: linhas no log (aviso com a pilha e a volta)", names[mode]);
    }
}
#endif

static void test_watchdog_all(void) {
#ifdef _WIN32
    char base[1100];
    if (!test_temp_folder("tlender_travadas", base, sizeof base)) {
        CHECK(false, "pasta temporária");
        return;
    }
    test_watchdog_in(base);
    if (!getenv("TLENDER_CRASH_KEEP")) test_remove_tree(base);
    else printf("  (relatórios mantidos em %s)\n", base);
#else
    TlWatchdogConfig cfg = { 0 };
    CHECK(!tl_watchdog_start(&cfg), "vigia desligado fora do Windows");
#endif
}
