// The project's health report (health.h, plan item P9).
//   tlender_tests health [folder] [version]   measures this build, writes <folder>/<version>.health and RELATORIO.md,
//                                              compares with the newest report of another version from this machine,
//                                              and fails (exit 1) when a measure got worse than its limit
//   tlender_tests health-test                  the comparison's own tests (they also run in the whole suite)
// folder: tlender/saude by default (found from the build folder); version: the VERSION file's by default.

// --- Reference scenes of the simulation items (plan item S46) ----------------------------------------------------------
// Every S of the plan's Part 14 has its reference scene and its goal here, so the health report can say where each one
// stands. The ones whose scene already exists as a benchmark are measured by running that benchmark (`health ... vfx`):
// the first output line that has both `needle` and `prefix` gives the number after `prefix`.
typedef struct VfxScene {
    int s;               // the plan's item: S<s>
    const char* scene;   // the reference scene (Portuguese, as the notes)
    const char* goal;    // what the item must reach
    const char* bench;   // `tlender_tests <bench>` that measures it today; NULL: the scene comes with the item
    const char* needle;
    const char* prefix;
    const char* unit;
    bool higher_better;
    double goal_value;   // the goal as a number in `unit`, 0 when it is not one number
} VfxScene;

static const VfxScene k_vfx[] = {
    { 1, "Os solvers migrados para o núcleo comum, lado a lado com o motor antigo",
      "mesmo resultado de antes (paridade) com o motor antigo selecionável", NULL, NULL, NULL, NULL, false, 0.0 },
    { 2, "Personagem animado (51 mil triângulos) atravessando fumaça, líquido, hair e terreno (bench-sdfcol)",
      "colide sem passar pela CPU; ms medidos", "bench-sdfcol", "SDF dos colisores na GPU", " = ", "ms", false, 0.0 },
    { 3, "Bake de fumaça interrompido no meio e a cena reaberta",
      "o bake retoma; a cena reabre e renderiza sem resimular", NULL, NULL, NULL, NULL, false, 0.0 },
    { 4, "Explosão em prévia e o final em alta resolução guiado por ela",
      "o final segue o movimento grande da prévia (diferença medida)", NULL, NULL, NULL, NULL, false, 0.0 },
    { 5, "Tecido, rígidos, destruição e voxels montados por nodes",
      "cada solver montável por nodes; valor animado muda a simulação", NULL, NULL, NULL, NULL, false, 0.0 },
    { 6, "Três bakes em fila pela linha de comando",
      "3 bakes em fila, retomáveis", NULL, NULL, NULL, NULL, false, 0.0 },
    { 7, "Um campo pintado sobre fumaça e partículas",
      "o campo move fumaça e partículas igual", NULL, NULL, NULL, NULL, false, 0.0 },
    { 8, "Fogo e fumaça numa grade de 128³ (hoje: 6,9 ms por passo, contra 9,17 s do Mantaflow, medido na nota do fogo)",
      "256³ efetivos a 30 qps e 100 milhões de voxels ativos em bake na RTX 3060", NULL, NULL, NULL, NULL, false, 0.0 },
    { 9, "Explosão de referência (Explosão aérea, 64³) com frente turbulenta (bench-shaping)",
      "detalhe na frente da explosão (comparação visual registrada)", "bench-shaping", "S9: detalhe na frente", " = ", "vezes", true, 0.0 },
    { 10, "Fumaça em baixa resolução com upres",
      "detalhe de alta a custo medido menor que simular em alta", NULL, NULL, NULL, NULL, false, 0.0 },
    { 11, "Fogueira iluminando um personagem: luz no personagem, Tempo real x path tracer (bench-firelight)",
      "a fogueira ilumina o personagem nos dois motores com paridade medida", "bench-firelight", "S11: luz da fogueira", " = ", "% de diferença",
      false, 0.0 },
    { 12, "Flipbook de fumaça exportado para uma engine de teste",
      "flipbook importado com vetores certos", "bench-flipbook", "S12: erro com vetores", " = ", "% do cross-fade", false, 0.0 },
    { 13, "Represa quebrando (dam break)",
      "volume e energia conservados e tempo menor", NULL, NULL, NULL, NULL, false, 0.0 },
    { 14, "Represa em narrow band",
      "mesmo resultado com menos partículas (memória medida)", NULL, NULL, NULL, NULL, false, 0.0 },
    { 15, "Oceano até o horizonte com um barco (Barco no oceano: 82 mil vértices até 5 km, FFT 256²), render final do Tempo real 1280 x 720 (bench-ocean)",
      "oceano em tempo real com barco deixando rastro", "bench-ocean", "S15: oceano com barco", " = ", "ms", false, 41.7 },
    { 16, "Represa de 96 células com spray, espuma e bolhas: o whitewater feito na GPU (bench-ww)",
      "whitewater sem leitura para a CPU (ms medidos)", "bench-ww", "S16: whitewater na GPU", " = ", "ms", false, 0.0 },
    { 17, "Líquido com superfície anisotrópica",
      "superfície lisa sem bolhas de partícula; velocidade exportada", NULL, NULL, NULL, NULL, false, 0.0 },
    { 18, "Cera derretendo e solidificando",
      "a cera derrete e solidifica na cena de teste", NULL, NULL, NULL, NULL, false, 0.0 },
    { 19, "Tecido sobre uma caixa que cai",
      "tecido e caixa se empurram; paridade com o motor antigo desacoplado", NULL, NULL, NULL, NULL, false, 0.0 },
    { 20, "Pano de 100 mil vértices caindo numa esfera, com autocolisão (bench-cloth)",
      "100 mil vértices a 30 qps na RTX 3060; rasgo pela curva", "bench-cloth", "GPU + autocolis", " = ", "qps", true, 30.0 },
    { 21, "Corda torcida a passo grande",
      "corda torcida estável", NULL, NULL, NULL, NULL, false, 0.0 },
    { 22, "Músculos e gordura sobre um corpo de 51 mil vértices (bench-rigphys)",
      "músculo FEM sobre o rigphys com volume conservado", "bench-rigphys", "sculos e gordura", "influências; ", "ms", false, 0.0 },
    { 23, "Terreno MPM de 1 milhão de partículas (bench-granular)",
      "os 6 materiais (gelatina, metal, concreto, neve, areia, lama) na cena de teste", "bench-granular", "bench-granular 1.00 M", "média ", "ms", false, 0.0 },
    { 24, "Esfera de 99 mil triângulos fraturada como vidro (bench-fracture)",
      "o vidro quebra radial a partir do ponto de impacto", "bench-fracture", " ms", "Vidro", "ms", false, 0.0 },
    { 25, "Prédio de teste caindo",
      "cai com poeira e detritos sem montar à mão", NULL, NULL, NULL, NULL, false, 0.0 },
    { 26, "Pilha de 10 mil corpos rígidos (bench-rigid)",
      "meta de desempenho da nota batida; bala fina não atravessa", "bench-rigid", "bench-rigid stack", "média ", "ms", false, 0.0 },
    { 27, "1 milhão de partículas (bench-particles)",
      "mesma semente = mesmo resultado, com nascimento por evento", "bench-particles", "CPU: ", "CPU: ", "ms", false, 0.0 },
    { 28, "S28a: multidão desviando de uma fogueira e fugindo de uma onda (bench-crowdflee); S28b: virando ragdoll",
      "S28a: desvia do fogo e foge da onda em tempo real; S28b: agentes atingidos caem e levantam", "bench-crowdflee", "multidão foge do fogo e da onda", " = ", "ms", false, 41.7 },
    { 29, "Fumaça formando a letra T e um traço pintado virando força (bench-simdir); S29b: líquido seguindo uma curva-guia",
      "a fumaça forma a letra; a resimulação segue o traço; S29b: o líquido segue a curva", "bench-simdir", "fumaça dentro da letra", " = ", "%", true, 0.0 },
    { 30, "Cache de fumaça em loop e com retime de 50%",
      "loop sem salto; retime 50% suave", NULL, NULL, NULL, NULL, false, 0.0 },
    { 31, "Fogo toon: a Fogueira simulada com 3 faixas no render final do Tempo real, 1280 x 720 (bench-stylized)",
      "fogo toon na cena de teste em tempo real", "bench-stylized", "S31: fogo toon", " = ", "ms", false, 33.3 },
    { 32, "As receitas de um clique (explosão com destroços, prédio desabando, o mar se abre, coluna de fogo)",
      "cada receita gera uma cena que roda e renderiza sem ajuste", NULL, NULL, NULL, NULL, false, 0.0 },
    { 35, "Volume com velocidade e partículas com motion blur no F12 do Tempo real contra o path tracer (bench-mbsim)",
      "blur nos dois motores", "bench-mbsim", "S35 volume", " = ", "px", false, 0.0 },
    { 36, "Explosão composta a partir dos passes",
      "compor sem rerenderizar", NULL, NULL, NULL, NULL, false, 0.0 },
    { 37, "Personagem dentro da fumaça",
      "composto pelo deep", NULL, NULL, NULL, NULL, false, 0.0 },
    { 38, "Árvore de composição na GPU",
      "paridade com o compositor da CPU; tempo real medido", NULL, NULL, NULL, NULL, false, 0.0 },
    { 39, "Nuvem densa",
      "igual à referência com menos tempo", NULL, NULL, NULL, NULL, false, 0.0 },
    { 40, "Arquivo VDB 13 de teste",
      "VDB 13 lido; NanoVDB exportado", NULL, NULL, NULL, NULL, false, 0.0 },
    { 41, "Cada cache de simulação em Alembic e USD",
      "cada cache faz ida e volta", NULL, NULL, NULL, NULL, false, 0.0 },
    { 42, "VAT, destruição em ossos, Physics Asset, tecido e oceano",
      "os 5 tipos abrem na RealEngine", NULL, NULL, NULL, NULL, false, 0.0 },
    { 43, "Gaussian splats com física",
      "ganho medido contra o caminho sem o recurso", NULL, NULL, NULL, NULL, false, 0.0 },
    { 44, "Superfície neural, prévia neural-MPM e tecido aprendido",
      "ganho medido contra o caminho sem o recurso", NULL, NULL, NULL, NULL, false, 0.0 },
    { 45, "Simulação com LOD pela câmera",
      "ganho medido contra o caminho sem o recurso", NULL, NULL, NULL, NULL, false, 0.0 },
};
#define VFX_COUNT ((int)(sizeof k_vfx / sizeof k_vfx[0]))

// The number after `prefix` in the first line of `text` that has `needle` and `prefix`. False when there is none.
static bool vfx_parse(const char* text, const char* needle, const char* prefix, double* out) {
    const char* p = text;
    while (p && *p) {
        const char* e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char line[1024];
        if (n >= sizeof line) n = sizeof line - 1;
        memcpy(line, p, n);
        line[n] = '\0';
        const char* at = strstr(line, prefix);
        if (strstr(line, needle) && at) {
            at += strlen(prefix);
            while (*at == ' ') at++;
            char* end = NULL;
            double v = strtod(at, &end);
            if (end != at) {
                *out = v;
                return true;
            }
        }
        p = e ? e + 1 : NULL;
    }
    return false;
}

// Runs `<exe> <bench>` and returns what it printed (malloc), NULL when it could not start.
static char* vfx_run(const char* exe, const char* bench) {
    char cmd[1400];
#ifdef _WIN32
    snprintf(cmd, sizeof cmd, "\"\"%s\" %s 2>&1\"", exe, bench);
    FILE* f = _popen(cmd, "r");
#else
    snprintf(cmd, sizeof cmd, "\"%s\" %s 2>&1", exe, bench);
    FILE* f = popen(cmd, "r");
#endif
    if (!f) return NULL;
    size_t cap = 1 << 16, len = 0;
    char* out = malloc(cap);
    size_t got;
    while (out && (got = fread(out + len, 1, cap - len - 1, f)) > 0) {
        len += got;
        if (len + 1 >= cap) {
            char* grown = realloc(out, cap *= 2);
            if (!grown) break;
            out = grown;
        }
    }
    if (out) out[len] = '\0';
#ifdef _WIN32
    _pclose(f);
#else
    pclose(f);
#endif
    return out;
}

// Measures the scenes that have a benchmark and adds them to the report ("vfx_s20" ...).
static void vfx_measure(HealthReport* r, const char* exe) {
    for (int i = 0; i < VFX_COUNT; i++) {
        const VfxScene* v = &k_vfx[i];
        if (!v->bench) continue;
        printf("saúde: S%d, %s...\n", v->s, v->bench);
        fflush(stdout);
        char* text = vfx_run(exe, v->bench);
        double value = 0.0;
        char id[32], label[96];
        snprintf(id, sizeof id, "vfx_s%d", v->s);
        snprintf(label, sizeof label, "S%d: %.80s", v->s, v->scene);
        if (text && vfx_parse(text, v->needle, v->prefix, &value)) health_add(r, id, label, v->unit, v->higher_better, 0.50, value);
        else printf("  S%d: o bench não deu o número esperado (procurado: \"%s\" depois de \"%s\")\n", v->s, v->needle, v->prefix);
        free(text);
    }
}

// The table of every S for RELATORIO.md: scene, today's measure (when the report has it) and the goal.
static size_t vfx_markdown(const HealthReport* r, char* out, size_t cap) {
    size_t n = 0;
#define ADDV(...) (n += (size_t)snprintf(out + (n < cap ? n : cap - 1), n < cap ? cap - n : 1, __VA_ARGS__))
    ADDV("\n## Cenas de referência de VFX (S46)\n\nCada item S do plano com a cena e a meta. \"Hoje\" aparece nas cenas que já existem como bench "
         "(`tlender_tests health <pasta> <versão> vfx` mede).\n\n| Item | Cena de referência | Hoje | Meta |\n|---|---|---|---|\n");
    for (int i = 0; i < VFX_COUNT; i++) {
        const VfxScene* v = &k_vfx[i];
        char id[32], today[96] = "(a cena vem com o item)";
        snprintf(id, sizeof id, "vfx_s%d", v->s);
        const HealthMetric* m = r ? health_find(r, id) : NULL;
        if (m && v->goal_value > 0.0)
            snprintf(today, sizeof today, "%.4g %s (%s da meta de %.4g)", m->value, m->unit,
                     (v->higher_better ? m->value >= v->goal_value : m->value <= v->goal_value) ? "dentro" : "fora", v->goal_value);
        else if (m) snprintf(today, sizeof today, "%.4g %s", m->value, m->unit);
        else if (v->bench) snprintf(today, sizeof today, "(não medido nesta rodada)");
        ADDV("| S%d | %s | %s | %s |\n", v->s, v->scene, today, v->goal);
    }
#undef ADDV
    return n < cap ? n : cap - 1;
}

typedef struct HealthFiles {
    char names[64][64];
    int count;
} HealthFiles;

static void health_list_add(void* user, const TlDirEntry* e) {
    HealthFiles* l = user;
    size_t n = strlen(e->name);
    if (!e->is_dir && l->count < 64 && n > 7 && n < 64 && !strcmp(e->name + n - 7, ".health")) snprintf(l->names[l->count++], 64, "%s", e->name);
}

// Writes the report, finds the newest report of another version from the same machine, writes RELATORIO.md with
// the comparison and the last versions side by side. Returns how many measures passed their limit (-1: not written).
static int health_finish(const char* dir, const HealthReport* now, bool print) {
    char path[1200];
    tl_make_dirs(dir);
    snprintf(path, sizeof path, "%s/%s.health", dir, now->version);
    if (!health_write(now, path)) return -1;
    HealthFiles files = { 0 };
    tl_dir_walk(dir, health_list_add, &files);
    static HealthReport all[64];
    int n = 0, prev = -1;
    for (int i = 0; i < files.count; i++) {
        char err[300];
        snprintf(path, sizeof path, "%s/%s", dir, files.names[i]);
        if (!health_read(&all[n], path, err, sizeof err)) continue;
        if (strcmp(all[n].version, now->version) != 0 && strcmp(all[n].machine, now->machine) == 0 &&
            (prev < 0 || strcmp(all[n].date, all[prev].date) > 0))
            prev = n;
        n++;
    }
    static char md[32768];
    size_t len = health_markdown(now, prev >= 0 ? &all[prev] : NULL, md, sizeof md);
    HealthChange ch[HEALTH_METRICS_MAX];
    int regs = 0;
    bool comparable = false;
    if (prev >= 0) health_compare(&all[prev], now, ch, HEALTH_METRICS_MAX, &regs, &comparable);
    if (print) printf("%s", md);
    // the versions side by side, oldest first (by date)
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (strcmp(all[j].date, all[i].date) < 0) {
                HealthReport t = all[i];
                all[i] = all[j];
                all[j] = t;
            }
    int first = n > 6 ? n - 6 : 0;
    snprintf(path, sizeof path, "%s/RELATORIO.md", dir);
    FILE* f = tl_fopen(path, "wb");
    if (f) {
        fprintf(f, "# Saúde do projeto\n\nGerado por `tlender_tests health`. Um arquivo `.health` por versão nesta pasta.\n\n%.*s\n## Evolução\n\n| Medida |",
                (int)len, md);
        for (int i = first; i < n; i++) fprintf(f, " %s |", all[i].version);
        fprintf(f, "\n|---|");
        for (int i = first; i < n; i++) fprintf(f, "---|");
        fprintf(f, "\n");
        for (int k = 0; k < now->count; k++) {
            fprintf(f, "| %s (%s) |", now->m[k].label, now->m[k].unit);
            for (int i = first; i < n; i++) {
                const HealthMetric* m = health_find(&all[i], now->m[k].id);
                if (m && strcmp(all[i].machine, now->machine) == 0) fprintf(f, " %.4g |", m->value);
                else fprintf(f, " %s |", m ? "(outra máquina)" : "-");
            }
            fprintf(f, "\n");
        }
        static char vfx[24000];
        size_t vl = vfx_markdown(now, vfx, sizeof vfx);
        fwrite(vfx, 1, vl, f);
        fclose(f);
    }
    return regs;
}

static void test_health_logic(void) {
    printf("saúde: relatório por versão e comparação\n");
    HealthReport a, b, c;
    health_init(&a, "0.22", "2026-10-01 10:00", "CPU X | 16 threads");
    CHECK(health_add(&a, "open_ms", "Abrir a cena", "ms", false, 0.30, 100.0) && health_add(&a, "fps", "Reprodução", "qps", true, 0.20, 60.0) &&
          health_add(&a, "mem_mb", "Memória", "MB", false, 0.25, 800.0),
          "três medidas no relatório");
    CHECK(!health_add(&a, "open_ms", "de novo", "ms", false, 0.3, 1.0) && !health_add(&a, "com espaço", "x", "ms", false, 0.3, 1.0) && a.count == 3,
          "id repetido ou com espaço é recusado");
    char dir[900], path[1100], err[300];
    const char* tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s/tlender_saude_teste", tmp ? tmp : ".");
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    snprintf(path, sizeof path, "%s/0.22.health", dir);
    CHECK(health_write(&a, path) && health_read(&b, path, err, sizeof err) && b.count == 3 && !strcmp(b.version, "0.22") &&
          !strcmp(b.machine, a.machine) && !strcmp(b.date, a.date),
          "gravar e ler de volta: %s", err);
    const HealthMetric* m = health_find(&b, "fps");
    CHECK(m && m->higher_better && fabs(m->value - 60.0) < 1e-9 && fabs(m->limit - 0.20) < 1e-9 && !strcmp(m->label, "Reprodução") &&
          !strcmp(health_find(&b, "open_ms")->label, "Abrir a cena"),
          "valor, limite, sentido e nome com espaço voltam iguais");
    // a version within the limits: slower by 20 % (limit 30 %), fps down 10 % (limit 20 %), less memory, one new measure
    health_init(&c, "0.23", "2026-11-11 15:00", "CPU X | 16 threads");
    health_add(&c, "open_ms", "Abrir a cena", "ms", false, 0.30, 120.0);
    health_add(&c, "fps", "Reprodução", "qps", true, 0.20, 54.0);
    health_add(&c, "mem_mb", "Memória", "MB", false, 0.25, 700.0);
    health_add(&c, "novo_ms", "Medida nova", "ms", false, 0.30, 5.0);
    HealthChange ch[8];
    int regs = -1;
    bool comparable = false;
    int n = health_compare(&a, &c, ch, 8, &regs, &comparable);
    CHECK(n == 3 && regs == 0 && comparable && fabs(ch[0].worse - 0.20) < 1e-9 && fabs(ch[1].worse - 0.10) < 1e-9 && ch[2].worse < 0,
          "dentro do limite: nenhuma regressão (a medida nova não é comparada)");
    // past the limit, each in its direction
    c.m[0].value = 131.0; // +31 %
    n = health_compare(&a, &c, ch, 8, &regs, &comparable);
    CHECK(regs == 1 && ch[0].regression && !ch[1].regression, "tempo 31 %% pior com limite de 30 %%: regressão");
    c.m[0].value = 100.0;
    c.m[1].value = 47.0; // fps -21.7 %
    health_compare(&a, &c, ch, 8, &regs, &comparable);
    CHECK(regs == 1 && ch[1].regression, "quadros por segundo 21 %% abaixo com limite de 20 %%: regressão");
    c.m[1].value = 90.0; // much better is never a regression
    health_compare(&a, &c, ch, 8, &regs, &comparable);
    CHECK(regs == 0 && ch[1].worse < 0, "melhorar muito não é regressão");
    HealthReport other = c;
    snprintf(other.machine, sizeof other.machine, "CPU Y | 8 threads");
    other.m[0].value = 900.0;
    n = health_compare(&a, &other, ch, 8, &regs, &comparable);
    CHECK(n == 0 && regs == 0 && !comparable, "relatórios de máquinas diferentes não são comparados");
    // the command's ending: the report is written, compared with the version before, and counts what got worse
    c.m[0].value = 150.0;
    c.m[1].value = 60.0;
    int bad = health_finish(dir, &c, false);
    snprintf(path, sizeof path, "%s/0.23.health", dir);
    HealthReport back;
    bool wrote = health_read(&back, path, err, sizeof err) && back.count == 4;
    snprintf(path, sizeof path, "%s/RELATORIO.md", dir);
    FILE* f = tl_fopen(path, "rb");
    static char md[8192];
    size_t got = f ? fread(md, 1, sizeof md - 1, f) : 0;
    if (f) fclose(f);
    md[got] = '\0';
    CHECK(bad == 1 && wrote && strstr(md, "PIOROU ALÉM DO LIMITE") && strstr(md, "| 0.22 | 0.23 |") && strstr(md, "Abrir a cena"),
          "uma piora acima do limite é contada (o comando falha) e sai no RELATORIO.md");
    c.m[0].value = 105.0;
    CHECK(health_finish(dir, &c, false) == 0, "medido de novo dentro do limite: passa");
    health_init(&other, "0.24", "2026-12-01 09:00", "CPU Y | 8 threads");
    health_add(&other, "open_ms", "Abrir a cena", "ms", false, 0.30, 999.0);
    CHECK(health_finish(dir, &other, false) == 0, "primeiro relatório de outra máquina: nada com que comparar, passa");
    // a file that is not a report
    snprintf(path, sizeof path, "%s/lixo.health", dir);
    f = tl_fopen(path, "wb");
    if (f) {
        fputs("isto não é um relatório\n", f);
        fclose(f);
    }
    CHECK(!health_read(&back, path, err, sizeof err) && err[0] && health_finish(dir, &c, false) == 0, "arquivo estranho na pasta é ignorado: %s", err);
    // S46: every simulation item of the plan has its scene and goal; the benchmark lines are read
    bool every = true, texts = true, unique = true;
    for (int sid = 1; sid <= 45; sid++) {
        if (sid == 33 || sid == 34) continue; // removed with the Voxel section
        int found = 0;
        for (int i = 0; i < VFX_COUNT; i++) found += k_vfx[i].s == sid;
        every &= found == 1;
        unique &= found <= 1;
    }
    for (int i = 0; i < VFX_COUNT; i++) {
        texts &= k_vfx[i].scene[0] && k_vfx[i].goal[0];
        texts &= !k_vfx[i].bench || (k_vfx[i].needle && k_vfx[i].prefix && k_vfx[i].unit);
    }
    CHECK(every && unique && texts && VFX_COUNT == 43, "S46: os 43 itens S do plano têm cena de referência e meta (%d na tabela)", VFX_COUNT);
    double pv = 0.0;
    const char* sample = "  bench-cloth: pano de N vértices\n      99856 vértices, GPU: 47.23 ms/quadro = 21 qps\n"
                         "      99856 vértices, GPU + autocolisão: 86.07 ms/quadro (GPU 79.94) = 12 qps; 0 contatos\n";
    bool p1 = vfx_parse(sample, "GPU + autocolis", " = ", &pv) && pv == 12.0;
    bool p2 = vfx_parse("      Vidro   500 peças, falhas 0\n      Vidro              267.4 ms\n", " ms", "Vidro", &pv) && fabs(pv - 267.4) < 1e-9;
    bool p3 = !vfx_parse(sample, "nao tem", " = ", &pv) && !vfx_parse("x = abc\n", "x", " = ", &pv);
    CHECK(p1 && p2 && p3, "S46: o número é lido da linha certa do bench, e a falta dele é dita");
    HealthReport vr;
    health_init(&vr, "0.23", "2026-11-11 15:00", "CPU X | 16 threads");
    health_add(&vr, "vfx_s20", "S20", "qps", true, 0.5, 12.0);
    static char vmd[24000];
    vfx_markdown(&vr, vmd, sizeof vmd);
    CHECK(strstr(vmd, "| S20 |") && strstr(vmd, "12 qps (fora da meta de 30)") && strstr(vmd, "| S15 |") && strstr(vmd, "(a cena vem com o item)") &&
          strstr(vmd, "(não medido nesta rodada)"),
          "S46: a tabela do relatório diz a cena, a medida de hoje contra a meta e o que ainda não tem cena");
    double v[5] = { 9, 1, 5, 100, 3 }, w[4] = { 4, 1, 3, 2 };
    CHECK(health_median(v, 5) == 5.0 && health_median(w, 4) == 2.5 && health_median(v, 0) == 0.0, "mediana");
    tl_remove_tree(dir);
}

// --- Measuring -----------------------------------------------------------------------------------------------------

static double health_ms_since(double t0) { return (tl_time_seconds() - t0) * 1000.0; }

// Saves the scene and loads it `runs` times: the median loading time; *save_ms the saving time.
static double health_open_ms(const Scene* s, const char* path, int runs, double* save_ms) {
    View3D v;
    view3d_init(&v);
    char err[200] = "";
    double t0 = tl_time_seconds();
    if (!scene_save_file(s, &v, path, err, sizeof err)) return -1.0;
    if (save_ms) *save_ms = health_ms_since(t0);
    double times[8];
    static Scene loaded;
    for (int i = 0; i < runs && i < 8; i++) {
        t0 = tl_time_seconds();
        if (!scene_load_file(&loaded, NULL, path, err, sizeof err)) return -1.0;
        times[i] = health_ms_since(t0);
        scene_clear(&loaded);
    }
    tl_remove_file(path);
    return health_median(times, runs < 8 ? runs : 8);
}

static int health_main(int argc, char** argv) {
    char dir[1024], version[32] = "", stamp[24], machine[200], path[1200];
    bool with_vfx = false; // `health [folder] [version] vfx`: also the simulation scenes that have a benchmark (a few minutes)
    for (int i = 2; i < argc; i++)
        if (!strcmp(argv[i], "vfx")) {
            with_vfx = true;
            for (int k = i; k + 1 < argc; k++) argv[k] = argv[k + 1];
            argc--;
            break;
        }
    snprintf(dir, sizeof dir, "%s", argc > 2 ? argv[2] : "../../saude");
    if (argc > 3) snprintf(version, sizeof version, "%s", argv[3]);
    else {
        snprintf(path, sizeof path, "%s/../VERSION", dir);
        FILE* f = tl_fopen(path, "rb");
        if (f) {
            if (fgets(version, sizeof version, f)) version[strcspn(version, "\r\n ")] = '\0';
            fclose(f);
        }
    }
    if (!version[0]) {
        printf("uso: tlender_tests health <pasta> <versão>  (a versão não foi achada em %s/../VERSION)\n", dir);
        return 2;
    }
    time_t now = time(NULL);
    strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M", localtime(&now));
    const char* cpu = getenv("PROCESSOR_IDENTIFIER");
    snprintf(machine, sizeof machine, "%s | %d threads", cpu && cpu[0] ? cpu : "processador desconhecido", tl_pool_threads());
    static HealthReport r;
    health_init(&r, version, stamp, machine);
    printf("saúde: medindo o Tlender %s (%s)\n", version, machine);
    const char* tmp = getenv("TEMP");
    snprintf(path, sizeof path, "%s/tlender_saude_cena.tlend", tmp ? tmp : ".");
    static Scene s;

    // 1. the default scene: opening it and rendering it (CPU, a tenth of the size, 16 samples)
    scene_init_default(&s);
    scene_evaluate(&s, -1);
    double open_default = health_open_ms(&s, path, 7, NULL);
    s.render.res_percent = 10;
    s.render.samples = 16;
    double f12[5];
    int f12_ok = 0;
    for (int i = 0; i < 5; i++) {
        char err[200] = "";
        double t0 = tl_time_seconds();
        RenderJob* job = render_start(&s, 0, err, sizeof err);
        if (!job) break;
        RenderStatus st;
        wait_render(job, &st);
        f12[f12_ok++] = health_ms_since(t0);
        render_free(job);
    }
    scene_clear(&s);
    health_add(&r, "open_default_ms", "Abrir a cena padrão", "ms", false, 0.60, open_default);
    // the limits are wide on purpose: runs of the same build differ by up to a third in the short measures, and the
    // report is there to catch what got half as slow again, not noise
    if (f12_ok == 5) health_add(&r, "f12_cpu_default_ms", "F12 na CPU: cena padrão a 10 %, 16 amostras", "ms", false, 0.50, health_median(f12, 5));

    // 2. three characters (12 skinned meshes): the whole evaluation of a frame, and its deformation stage
    scene_init_empty(&s);
    int arms[3], mos[3][RP_CHAR_MESHES];
    for (int c = 0; c < 3; c++) arms[c] = rp_character(&s, 4.0f * (float)c, 48, 160, mos[c]);
    double deform[5], frame[5];
    for (int round = 0; round < 5; round++) {
        double sum = 0;
        deform[round] = rp_deform_ms(&s, arms, 3, 40, SCENE_PARALLEL_AUTO, NULL);
        for (int f = 1; f <= 40; f++) {
            for (int c = 0; c < 3; c++) rp_pose_character(&s, arms[c], (float)(f + 11 * c + round));
            double t0 = tl_time_seconds();
            scene_evaluate(&s, -1);
            sum += health_ms_since(t0);
        }
        frame[round] = sum / 40.0;
    }
    scene_clear(&s);
    double frame_ms = health_median(frame, 5);
    health_add(&r, "deform_3chars_ms", "Deformação de 3 personagens (12 malhas)", "ms", false, 0.50, health_median(deform, 5));
    health_add(&r, "playback_3chars_qps", "Avaliação de 3 personagens por segundo (sem desenho)", "qps", true, 0.35, frame_ms > 0 ? 1000.0 / frame_ms : 0.0);

    // 3. the large rig three times: the rig graph in playback
    scene_init_empty(&s);
    for (int c = 0; c < 3; c++) bench_rig_build(&s);
    anim_evaluate_scene(&s, 1.0f);
    double rig[7];
    for (int round = 0; round < 7; round++) {
        double t0 = tl_time_seconds();
        for (int f = 0; f < 120; f++) anim_evaluate_scene(&s, (float)(1 + f % 48));
        rig[round] = health_ms_since(t0) / 120.0;
    }
    scene_clear(&s);
    health_add(&r, "rig_eval_ms", "Avaliar 3 rigs grandes (900 ossos) por quadro", "ms", false, 0.60, health_median(rig, 7));

    // 4. a heavy character (205 thousand vertices on 300 bones): saving, opening and deforming it
    scene_init_empty(&s);
    int mo;
    int arm = rp_heavy_scene(&s, 128, 1600, 4, &mo);
    scene_evaluate(&s, -1);
    double save_heavy = 0;
    double open_heavy = health_open_ms(&s, path, 3, &save_heavy);
    Armature* a = object_armature(&s, &s.objects[arm]);
    double heavy[5];
    for (int i = 0; i < 5; i++) {
        for (int b = 0; b < a->bone_count; b++)
            if (a->bones[b].deform) quat_from_axis_angle(v3(1, 0, 0), 0.01f * (float)(i + 1), a->bones[b].quat);
        double t0 = tl_time_seconds();
        scene_evaluate(&s, -1);
        heavy[i] = health_ms_since(t0);
    }
    scene_clear(&s);
    health_add(&r, "save_heavy_ms", "Salvar um personagem de 205 mil vértices", "ms", false, 0.40, save_heavy);
    health_add(&r, "open_heavy_ms", "Abrir um personagem de 205 mil vértices", "ms", false, 0.40, open_heavy);
    health_add(&r, "deform_heavy_ms", "Avaliar o personagem de 205 mil vértices", "ms", false, 0.40, health_median(heavy, 5));

    // 5. the most memory the process held during all of the above
    double peak = tl_peak_memory_mb();
    if (peak > 0) health_add(&r, "memory_peak_mb", "Pico de memória nas medidas", "MB", false, 0.30, peak);

    if (with_vfx) vfx_measure(&r, argv[0]);
    else { // not measured now: the last numbers of this version stay in its report
        static HealthReport old;
        char err[300];
        snprintf(path, sizeof path, "%s/%s.health", dir, version);
        if (health_read(&old, path, err, sizeof err) && !strcmp(old.machine, r.machine))
            for (int i = 0; i < old.count; i++)
                if (!strncmp(old.m[i].id, "vfx_s", 5))
                    health_add(&r, old.m[i].id, old.m[i].label, old.m[i].unit, old.m[i].higher_better, old.m[i].limit, old.m[i].value);
    }
    int regs = health_finish(dir, &r, true);
    if (regs < 0) {
        printf("não foi possível gravar o relatório em %s\n", dir);
        return 2;
    }
    printf("\nrelatório: %s/%s.health e %s/RELATORIO.md\n", dir, version, dir);
    printf(regs ? "saúde: FALHOU (%d medida(s) pioraram além do limite)\n" : "saúde: OK (%d medida(s) além do limite)\n", regs);
    return regs ? 1 : 0;
}
