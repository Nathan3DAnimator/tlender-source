// `tlender_tests mocap-manager [instalador]`: Preferences > AI > Mocap (mocap_manager.h, plan RG3).
// Without anything installed (also in the suite): the old flowhmr_dir migrated to mocap_source_dir only when it is an RGB
// MoCap installation, the new preferences saved and read, the installation found in a search list, the catalog grouped
// by motion model from a made-up --info (with RGB MoCap's workflows and without them), the installer's lines.
// With an RGB MoCap installation (TLENDER_MOCAP_SOURCE or the one found: tl_test_mocap_source): a test home whose models/ is a real
// folder (%TEMP%/tlender_mocap_manager_home; never the user's models), mounted by the manager; the real --info grouped
// (ExMR first, the seven motion models); person_reid (9 MB) downloaded for real, ready, its SHA-256 the pinned one; a
// download cancelled midway (handflow, 667 MB, from Hugging Face) and not ready; an import refused (too small) and one accepted.
// "instalador": "Instalar motor" into %TEMP%/tlender_mocap_install_test, cancelled when RGB MoCap's installer reaches its
// free space check (uv and the private Python, ~40 MB, before the gigabytes). Included by test_core.c.
#include "mocap_manager.h"
#include "platform_files.h"
#include "prefs.h"
#include "tl_crypto.h"

static void mmt_write(const char* path, const char* text) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static bool mmt_copy(const char* from, const char* to) {
    const uint8_t* data;
    uint64_t size;
    TlFileMap* m = tl_map_file(from, &data, &size);
    if (!m) return false;
    FILE* f = tl_fopen(to, "wb");
    bool ok = f && fwrite(data, 1, (size_t)size, f) == size;
    if (f) fclose(f);
    tl_unmap_file(m);
    return ok;
}

static void mmt_temp(char* out, size_t cap, const char* name) {
    const char* tmp = getenv("TEMP");
    snprintf(out, cap, "%s/%s", tmp && tmp[0] ? tmp : ".", name);
}

// A made-up installation: the three files mocap_engine_is_install looks for
static void mmt_fake_install(const char* dir) {
    char p[1200];
    snprintf(p, sizeof p, "%s/mocap", dir);
    tl_make_dirs(p);
    snprintf(p, sizeof p, "%s/runtime", dir);
    tl_make_dirs(p);
    snprintf(p, sizeof p, "%s/worker_boot.py", dir);
    mmt_write(p, "# falso\n");
    snprintf(p, sizeof p, "%s/mocap/worker.py", dir);
    mmt_write(p, "# falso\n");
    snprintf(p, sizeof p, "%s/runtime/python.exe", dir);
    mmt_write(p, "falso");
}

static void test_mocap_manager_prefs(void) {
    char base[1024], fake[1100], plain[1100], file[1100], text[4096];
    mmt_temp(base, sizeof base, "tlender_mocap_manager_prefs");
    snprintf(fake, sizeof fake, "%s/fake_RGBMocap", base);
    snprintf(plain, sizeof plain, "%s/so_uma_pasta", base);
    snprintf(file, sizeof file, "%s/userpref.ini", base);
    mmt_fake_install(fake);
    tl_make_dirs(plain);
    CHECK(mocap_engine_is_install(fake) && !mocap_engine_is_install(plain), "gestor: a instalação falsa é reconhecida");
    // the old folder is an installation: it becomes the source
    Prefs* p = (Prefs*)calloc(1, sizeof *p);
    prefs_default(p);
    snprintf(text, sizeof text, "[ai]\nmcp_enabled = 0\nflowhmr_dir = %s\n", fake);
    mmt_write(file, text);
    CHECK(prefs_load(p, file) && !strcmp(p->mocap_source_dir, fake), "gestor: flowhmr_dir de uma instalação migra (%s)", p->mocap_source_dir);
    CHECK(!strcmp(p->flowhmr_dir, fake), "gestor: flowhmr_dir continua (a aba antiga usa até o RG8)");
    // with the separator at the end (the user's file: "<drive>:\Mocap\toyxyz_RGBMocap\"): migrated without it
    prefs_default(p);
    snprintf(text, sizeof text, "[ai]\nflowhmr_dir = %s\\\n", fake);
    mmt_write(file, text);
    CHECK(prefs_load(p, file) && !strcmp(p->mocap_source_dir, fake), "gestor: barra no fim sai na migração (%s)", p->mocap_source_dir);
    // a plain FlowHMR folder (not RGB MoCap) does not
    prefs_default(p);
    snprintf(text, sizeof text, "[ai]\nflowhmr_dir = %s\n", plain);
    mmt_write(file, text);
    CHECK(prefs_load(p, file) && !p->mocap_source_dir[0], "gestor: flowhmr_dir que não é RGB MoCap não migra");
    // an explicit source stays; the home is read back; saving keeps both
    prefs_default(p);
    snprintf(text, sizeof text, "[ai]\nflowhmr_dir = %s\nmocap_source_dir = D:\\Outro\\RGB\nmocap_home_dir = D:\\Motor\n", fake);
    mmt_write(file, text);
    CHECK(prefs_load(p, file) && !strcmp(p->mocap_source_dir, "D:\\Outro\\RGB") && !strcmp(p->mocap_home_dir, "D:\\Motor"),
          "gestor: mocap_source_dir escolhido não é trocado (%s, %s)", p->mocap_source_dir, p->mocap_home_dir);
    prefs_default(p);
    snprintf(p->mocap_source_dir, sizeof p->mocap_source_dir, "%s", fake);
    snprintf(p->mocap_home_dir, sizeof p->mocap_home_dir, "%s/home", base);
    CHECK(prefs_save(p, file), "gestor: salva as preferências");
    Prefs* q = (Prefs*)calloc(1, sizeof *q);
    prefs_default(q);
    CHECK(prefs_load(q, file) && !strcmp(q->mocap_source_dir, fake) && !strcmp(q->mocap_home_dir, p->mocap_home_dir),
          "gestor: mocap_source_dir e mocap_home_dir voltam do arquivo");
    free(p);
    free(q);
    // the search: a list (the tests), the hint first
    char found[1024], list[2400];
    snprintf(list, sizeof list, "%s/nao_existe;%s;%s", base, plain, fake);
    _putenv_s("TLENDER_MOCAP_SEARCH", list);
    CHECK(mocap_manager_find_source(NULL, found, sizeof found) && !strcmp(found, fake), "gestor: acha a instalação na lista (%s)", found);
    CHECK(mocap_manager_find_source(fake, found, sizeof found) && !strcmp(found, fake), "gestor: a pasta antiga vem primeiro");
    snprintf(list, sizeof list, "%s/nao_existe;%s", base, plain);
    _putenv_s("TLENDER_MOCAP_SEARCH", list);
    CHECK(!mocap_manager_find_source(plain, found, sizeof found) && !found[0], "gestor: sem instalação, nada achado");
    _putenv_s("TLENDER_MOCAP_SEARCH", "");
    char dir[1024];
    mocap_manager_default_install_dir(dir, sizeof dir);
    int64_t dsz, dmt;
    CHECK(strlen(dir) > 3 && dir[1] == ':' && strstr(dir, "RGBMocap") && !tl_file_info(dir, &dsz, &dmt),
          "gestor: pasta sugerida para instalar não existe ainda (%s)", dir);
    // "Instalar motor" never over the user's installation nor into a folder with other things
    MocapManager* mm = (MocapManager*)calloc(1, sizeof *mm);
    char ierr[512], other[1100], f[1200];
    CHECK(!mocap_manager_install(mm, fake, ierr, sizeof ierr) && strstr(ierr, "install.cmd") && !mm->job,
          "gestor: instalar por cima de uma instalação do RGB MoCap é recusado (%s)", ierr);
    snprintf(other, sizeof other, "%s/ocupada", base);
    tl_make_dirs(other);
    snprintf(f, sizeof f, "%s/meu_arquivo.txt", other);
    mmt_write(f, "do usuário");
    CHECK(!mocap_manager_install(mm, other, ierr, sizeof ierr) && ierr[0] && !mm->job, "gestor: pasta com outras coisas é recusada (%s)", ierr);
    free(mm);
    int64_t need = mocap_manager_install_bytes();
    CHECK(need > 20LL * 1024 * 1024 * 1024, "gestor: espaço do instalador lido das travas dele (%.1f GiB)", need / 1073741824.0);
    CHECK(mocap_manager_free_bytes(base) > 0, "gestor: espaço livre do disco");
}

static int mmt_group(const MocapCatalog* c, const char* key) {
    for (int i = 0; i < c->group_count; i++)
        if (!strcmp(c->groups[i].key, key)) return i;
    return -1;
}

static bool mmt_in_group(const MocapCatalog* c, int g, const char* model) {
    if (g < 0) return false;
    for (int i = 0; i < c->groups[g].count; i++)
        if (!strcmp(c->models[c->groups[g].models[i]].key, model)) return true;
    return false;
}

static void test_mocap_manager_catalog(void) {
    const char* models =
        "\"models\": [{\"key\": \"yolo\", \"name\": \"YOLO\", \"relative\": \"yolo/y.pt\", \"ready\": true, \"bytes\": 100, \"minimum_bytes\": 50,"
        " \"downloadable\": true, \"manual\": false},"
        "{\"key\": \"exmr\", \"name\": \"ExMR\", \"relative\": \"exmr/e.st\", \"ready\": false, \"bytes\": 0, \"minimum_bytes\": 1000,"
        " \"downloadable\": true, \"manual\": true, \"instructions\": \"1. Abra\\n2. Baixe\", \"page\": \"https://x/p\", \"sha256\": \"ab\"},"
        "{\"key\": \"smplx\", \"name\": \"SMPL-X\", \"relative\": \"b/s.npz\", \"ready\": true, \"bytes\": 10, \"minimum_bytes\": 5,"
        " \"downloadable\": false, \"manual\": true, \"importable\": true},"
        "{\"key\": \"solto\", \"name\": \"Solto\", \"relative\": \"s\", \"ready\": false, \"minimum_bytes\": 7}],"
        "\"tools\": [{\"key\": \"pear\", \"label\": \"PEAR · Live\", \"stages\": []},"
        "{\"key\": \"gvhmr\", \"label\": \"GVHMR\", \"stages\": [\"track\", \"gvhmr\"]},"
        "{\"key\": \"exmr\", \"label\": \"ExMR\", \"stages\": [\"track\", \"exmr\"]}],"
        "\"stage_requirements\": {\"track\": [\"yolo\"], \"gvhmr\": [\"smplx\"], \"exmr\": [\"exmr\", \"smplx\"]},"
        "\"runtimes\": {\"runtime\": true, \"runtime_exmr\": true, \"runtime_pear\": false}";
    char text[4096];
    // with RGB MoCap's workflows (model_manager.workflow_catalog)
    snprintf(text, sizeof text,
             "{%s, \"workflows\": {\"pear\": {\"label\": \"PEAR\", \"models\": [\"yolo\"]}, \"gvhmr\": {\"label\": \"GVHMR\", \"models\": "
             "[\"smplx\", \"yolo\"]}, \"exmr\": {\"label\": \"ExMR\", \"models\": [\"exmr\", \"smplx\", \"yolo\"]}}}",
             models);
    JsonDoc d;
    char err[128];
    CHECK(json_parse(text, strlen(text), &d, err, sizeof err), "gestor: JSON de teste (%s)", err);
    MocapCatalog c;
    bool ok = mocap_catalog_build(&d.root, &c);
    CHECK(ok && c.model_count == 4 && c.ready == 2, "gestor: catálogo com 4 arquivos, 2 prontos");
    CHECK(c.group_count == 4 && !strcmp(c.groups[0].key, "exmr") && !strcmp(c.groups[1].key, "gvhmr") && !strcmp(c.groups[2].key, "pear") &&
              !c.groups[3].key[0],
          "gestor: grupos na ordem ExMR, GVHMR, PEAR e Outros (%d)", c.group_count);
    int ge = mmt_group(&c, "exmr");
    CHECK(ge >= 0 && c.groups[ge].count == 3 && c.groups[ge].ready == 2 && c.groups[ge].bytes_missing == 1000 && c.groups[ge].runtime,
          "gestor: ExMR com 3 arquivos, 2 prontos, falta 1000 B");
    CHECK(mmt_in_group(&c, 3, "solto") && c.groups[3].count == 1, "gestor: arquivo sem modelo de movimento vai para Outros");
    CHECK(!c.groups[mmt_group(&c, "pear")].runtime, "gestor: runtime do PEAR faltando é dito");
    int mi = mocap_catalog_find(&c, "smplx");
    CHECK(mi >= 0 && !strcmp(c.models[mi].stages, "gvhmr, exmr"), "gestor: etapas que usam o SMPL-X (%s)", mi >= 0 ? c.models[mi].stages : "");
    mi = mocap_catalog_find(&c, "exmr");
    CHECK(mi >= 0 && !strcmp(c.models[mi].instructions, "1. Abra\n2. Baixe") && !strcmp(c.models[mi].page, "https://x/p") &&
              c.models[mi].manual && c.models[mi].downloadable && !strcmp(c.models[mi].sha256, "ab"),
          "gestor: instruções, página e SHA-256 de um arquivo");
    mocap_catalog_free(&c);
    json_free(&d);
    // an older _tlender (no workflows): the tools' stages through stage_requirements
    snprintf(text, sizeof text, "{%s}", models);
    CHECK(json_parse(text, strlen(text), &d, err, sizeof err), "gestor: JSON sem workflows");
    ok = mocap_catalog_build(&d.root, &c);
    ge = mmt_group(&c, "exmr");
    int gg = mmt_group(&c, "gvhmr");
    CHECK(ok && ge == 0 && mmt_in_group(&c, ge, "exmr") && mmt_in_group(&c, ge, "yolo") && mmt_in_group(&c, gg, "smplx") &&
              !mmt_in_group(&c, gg, "exmr"),
          "gestor: sem workflows, os arquivos vêm das etapas de cada modelo");
    mocap_catalog_free(&c);
    json_free(&d);
    // the installer's lines
    char msg[256];
    double cur, tot;
    CHECK(mocap_manager_parse_install_line("@@SETUP@@{\"type\": \"progress\", \"message\": \"Installing the common runtime (1/6)\", "
                                           "\"phase\": \"install\", \"current\": 1, \"total\": 6}",
                                           msg, sizeof msg, &cur, &tot) &&
              !strcmp(msg, "Installing the common runtime (1/6)") && cur == 1 && tot == 6,
          "gestor: linha @@SETUP@@ do instalador");
    CHECK(mocap_manager_parse_install_line("Downloading blender-4.5.0: 12.5/381.4 MiB (3 s)", msg, sizeof msg, &cur, &tot) &&
              !strcmp(msg, "Downloading blender-4.5.0: 12.5/381.4 MiB") && cur == 12.5 * 1048576.0 && tot == 381.4 * 1048576.0,
          "gestor: linha de download do instalador (%s)", msg);
    CHECK(!mocap_manager_parse_install_line("Installed Python 3.10.22 in 4.50s", msg, sizeof msg, &cur, &tot), "gestor: linha comum");
}

// Polls until the refresh and the job end (or the time runs out); cancel_at: cancels once that many bytes came
static bool mmt_wait(MocapManager* m, double timeout, double cancel_at, double* max_current, double* max_total) {
    double t0 = tl_time_seconds();
    while (tl_time_seconds() - t0 < timeout) {
        mocap_manager_poll(m); // the last progress comes with the end: read it after the job too
        if (max_current && m->job_current > *max_current) *max_current = m->job_current;
        if (max_total && m->job_total > *max_total) *max_total = m->job_total;
        if (m->job && cancel_at > 0 && m->job_current >= cancel_at && !m->cancel_requested) mocap_manager_cancel(m);
        if (!m->job && !mocap_manager_refreshing(m) && !m->thread) return true;
        tl_sleep_seconds(0.05);
    }
    return false;
}

static void mmt_hex(const uint8_t* h, char* out) {
    for (int i = 0; i < TL_SHA256_LEN; i++) sprintf(out + i * 2, "%02x", h[i]);
}

static void test_mocap_manager_real(const char* source) {
    char home[1024], models[1100], marker[1200], err[1024];
    mmt_temp(home, sizeof home, "tlender_mocap_manager_home");
    snprintf(models, sizeof models, "%s/models", home);
    snprintf(marker, sizeof marker, "%s/.tlender_teste_models_proprio", models);
    // models/ must be this test's own folder (made before the mount: tlender_home.py never links over a real folder)
    if (!tl_file_info(home, &(int64_t){ 0 }, &(int64_t){ 0 })) {
        tl_make_dirs(models);
        mmt_write(marker, "pasta de modelos só do teste (não é junção para a instalação)\n");
    }
    int64_t sz, mt;
    if (!tl_file_info(marker, &sz, &mt)) {
        CHECK(false, "gestor: %s existe sem a pasta models própria do teste: apague a pasta e rode de novo", home);
        return;
    }
    char reid[1200], reid_receipt[1300];
    snprintf(reid, sizeof reid, "%s/reid/osnet_x0_25_msmt17.pth", models);
    snprintf(reid_receipt, sizeof reid_receipt, "%s.receipt.json", reid);
    tl_remove_file(reid);
    tl_remove_file(reid_receipt);

    MocapManager* m = (MocapManager*)calloc(1, sizeof *m);
    double t0 = tl_time_seconds();
    CHECK(mocap_manager_refresh(m, source, home, true), "gestor: começa a montar a home de teste");
    bool ended = mmt_wait(m, 180, 0, NULL, NULL);
    CHECK(ended && m->refreshed && m->now.opened && m->now.checked, "gestor: montada e conferida em %.1f s (%s%s)", tl_time_seconds() - t0,
          m->now.open_err, m->now.check_err);
    const MocapCatalog* c = &m->now.cat;
    CHECK(c->model_count > 50 && !m->now.info_err[0], "gestor: catálogo real com %d arquivos (%s)", c->model_count, m->now.info_err);
    const char* order[] = { "exmr", "flowhmr", "gvhmr", "mamma", "prompthmr", "gemx", "pear" };
    bool in_order = c->group_count >= 7;
    for (int i = 0; in_order && i < 7; i++) in_order = !strcmp(c->groups[i].key, order[i]);
    CHECK(in_order, "gestor: os 7 modelos de movimento na ordem ExMR, FlowHMR, GVHMR, MAMMA, PromptHMR, GEM-X, PEAR");
    int ge = mmt_group(c, "exmr"), gf = mmt_group(c, "flowhmr"), gg = mmt_group(c, "gvhmr");
    CHECK(mmt_in_group(c, ge, "exmr") && mmt_in_group(c, ge, "exmr_sapiens") && mmt_in_group(c, ge, "smplx") && !mmt_in_group(c, ge, "gvhmr"),
          "gestor: ExMR com os arquivos dele (exmr, Sapiens2, SMPL-X; sem o GVHMR)");
    CHECK(mmt_in_group(c, gf, "flow_vggt") && mmt_in_group(c, gf, "smplh") && mmt_in_group(c, gg, "gvhmr") && mmt_in_group(c, gg, "vitpose"),
          "gestor: FlowHMR (VGGT, SMPL-H) e GVHMR (gvhmr, ViTPose) agrupados");
    int ri = mocap_catalog_find(c, "person_reid"), si = mocap_catalog_find(c, "smplx");
    CHECK(ri >= 0 && !c->models[ri].ready && c->models[ri].downloadable && strstr(c->models[ri].stages, "people"),
          "gestor: person_reid falta na home de teste, baixável, usado por people");
    CHECK(si >= 0 && c->models[si].manual && !c->models[si].downloadable && c->models[si].importable && c->models[si].instructions[0] &&
              strstr(c->models[si].page, "smpl-x"),
          "gestor: SMPL-X pede cadastro, com instruções e página");
    printf("  gestor: %d de %d arquivos prontos na home de teste; %d grupos\n", c->ready, c->model_count, c->group_count);

    // download for real
    double cur = 0, tot = 0;
    t0 = tl_time_seconds();
    bool ok = mocap_manager_download(m, "person_reid", err, sizeof err);
    CHECK(ok, "gestor: começa a baixar person_reid (%s)", err);
    ended = ok && mmt_wait(m, 240, 0, &cur, &tot);
    CHECK(ended && m->last_kind == MJOB_DOWNLOAD && m->last_ok, "gestor: person_reid baixado em %.1f s (%s)", tl_time_seconds() - t0, m->last_message);
    CHECK(tot > 9e6 && cur > 0, "gestor: progresso em bytes (%.0f/%.0f; o tqdm dele nem sempre manda o 100%%)", cur, tot);
    ri = mocap_catalog_find(&m->now.cat, "person_reid");
    CHECK(ri >= 0 && m->now.cat.models[ri].ready && m->now.cat.models[ri].bytes == 9336983, "gestor: person_reid pronto na lista de novo");
    uint8_t h[TL_SHA256_LEN];
    char hex[TL_SHA256_LEN * 2 + 1] = "";
    if (tl_sha256_file(reid, h)) mmt_hex(h, hex);
    CHECK(ri >= 0 && !strcmp(hex, m->now.cat.models[ri].sha256) && !strcmp(hex, "cf55163d78fc44c62c82f85ab62d39f10438679b5abe8c698ae08cfa84aa6e18"),
          "gestor: SHA-256 do arquivo baixado é o fixado pelo RGB MoCap (%s)", hex);
    const uint8_t* data;
    uint64_t size;
    TlFileMap* f = tl_map_file(reid_receipt, &data, &size);
    CHECK(f && strstr((const char*)data, hex), "gestor: recibo com o SHA-256");
    if (f) tl_unmap_file(f);

    // import: a file too small is refused; the real one is accepted
    char small[1100], copy[1100];
    mmt_temp(small, sizeof small, "tlender_mocap_manager_pequeno.pth");
    mmt_write(small, "pequeno demais");
    ok = mocap_manager_import(m, "person_reid", small, err, sizeof err);
    ended = ok && mmt_wait(m, 120, 0, NULL, NULL);
    CHECK(ended && m->last_kind == MJOB_IMPORT && !m->last_ok && strstr(m->last_message, "too small"),
          "gestor: importar arquivo pequeno é recusado (%s)", m->last_message);
    mmt_temp(copy, sizeof copy, "tlender_mocap_manager_osnet_x0_25_msmt17.pth");
    tl_remove_file(copy);
    CHECK(mmt_copy(reid, copy), "gestor: cópia para importar");
    ok = mocap_manager_import(m, "person_reid", copy, err, sizeof err);
    ended = ok && mmt_wait(m, 120, 0, NULL, NULL);
    CHECK(ended && m->last_ok, "gestor: importar o arquivo certo funciona (%s)", m->last_message);

    // cancel midway (handflow, 667 MB from Hugging Face: Google Drive's files hit its download quota): not ready
    // afterwards, in seconds
    int yi = mocap_catalog_find(&m->now.cat, "handflow");
    if (yi >= 0 && !m->now.cat.models[yi].ready) {
        cur = tot = 0;
        ok = mocap_manager_download(m, "handflow", err, sizeof err);
        CHECK(ok, "gestor: começa a baixar handflow (%s)", err);
        t0 = tl_time_seconds();
        double tc = 0;
        while (ok && tl_time_seconds() - t0 < 120) {
            mocap_manager_poll(m);
            if (!m->job) break;
            if (m->job_current > 0 && !m->cancel_requested) {
                mocap_manager_cancel(m);
                tc = tl_time_seconds();
            }
            tl_sleep_seconds(0.05);
        }
        CHECK(tc > 0 && !m->job && m->last_cancelled && !m->last_ok && tl_time_seconds() - tc < 10,
              "gestor: cancelar no meio do download para em %.1f s (%s)", tc > 0 ? tl_time_seconds() - tc : -1.0, m->last_message);
        mmt_wait(m, 120, 0, NULL, NULL);
        yi = mocap_catalog_find(&m->now.cat, "handflow");
        CHECK(yi >= 0 && !m->now.cat.models[yi].ready, "gestor: handflow cancelado não fica pronto");
    } else printf("  (gestor: handflow já pronto na home de teste: cancelar pulado)\n");
    mocap_manager_free(m);
    free(m);
}

static void test_mocap_manager_installer(void) {
    char dest[1024], err[512];
    mmt_temp(dest, sizeof dest, "tlender_mocap_install_test");
    MocapManager* m = (MocapManager*)calloc(1, sizeof *m);
    double t0 = tl_time_seconds();
    bool ok = mocap_manager_install(m, dest, err, sizeof err);
    CHECK(ok, "gestor: instalador começa em %s (%s)", dest, err);
    bool free_line = false, copied = false;
    while (ok && m->job && tl_time_seconds() - t0 < 600) {
        mocap_manager_poll(m);
        if (strstr(m->log, "Free disk:") && !free_line) {
            free_line = true;
            mocap_manager_cancel(m); // before Blender, FFmpeg and the runtimes
        }
        copied |= strstr(m->job_message, "Rodando o instalador") != NULL;
        tl_sleep_seconds(0.05);
    }
    mmt_wait(m, 30, 0, NULL, NULL);
    printf("  gestor: instalador %.1f s; registro:\n%s\n", tl_time_seconds() - t0, m->log);
    char boot[1200], py[1300];
    snprintf(boot, sizeof boot, "%s/worker_boot.py", dest);
    snprintf(py, sizeof py, "%s/.setup/python/cpython-3.10.22-windows-x86_64-none/python.exe", dest);
    int64_t sz, mt;
    CHECK(tl_file_info(boot, &sz, &mt), "gestor: código copiado para a pasta");
    CHECK(tl_file_info(py, &sz, &mt), "gestor: o instalador dele pôs o Python privado (uv)");
    CHECK(free_line && m->last_cancelled, "gestor: chegou à conta de espaço livre e cancelou antes dos downloads grandes");
    CHECK(!mocap_engine_is_install(dest), "gestor: instalação cancelada não conta como instalada");
    // a second run continues in the same folder (its marker), it is not refused
    ok = mocap_manager_install(m, dest, err, sizeof err);
    CHECK(ok, "gestor: rodar de novo na mesma pasta continua (%s)", err);
    if (ok) mocap_manager_cancel(m), mmt_wait(m, 30, 0, NULL, NULL);
    mocap_manager_free(m);
    free(m);
}

static void test_mocap_manager_offline(void) {
    test_mocap_manager_prefs();
    test_mocap_manager_catalog();
}

static void test_mocap_manager(bool installer) {
    char code[1100];
    if (!getenv("TLENDER_MOCAP_ENGINE_CODE")) { // this checkout's engine code (its _tlender)
        snprintf(code, sizeof code, "%s/mocap_engine", TLENDER_SOURCE_DIR);
        _putenv_s("TLENDER_MOCAP_ENGINE_CODE", code);
    }
    test_mocap_manager_offline();
    char source[1024];
    if (!tl_test_mocap_source(source, sizeof source)) printf("  (gestor: sem instalação do RGB MoCap: home de teste e downloads pulados)\n");
    else test_mocap_manager_real(source);
    if (installer) test_mocap_manager_installer();
}
