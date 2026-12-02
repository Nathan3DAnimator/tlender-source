// Plan item I49 (`tlender_tests episode`): the episode panel's data (episode.h). An episode's folder made by the test
// with the series' layout is read into scenes and states; the notes go to another folder; and, when the series' real
// folder is on this machine, a real episode is listed and its folders are the same before and after (nothing is
// written there). Included by test_core.c after test_takes.c.
#include "episode.h"
#include "platform_files.h"

typedef struct EpSum {
    unsigned hash;
    int files;
    uint64_t bytes;
} EpSum;

static void ep_sum_fn(void* user, const TlDirEntry* d) {
    EpSum* s = user;
    for (const char* p = d->name; *p; p++) s->hash = (s->hash ^ (unsigned char)*p) * 16777619u;
    s->hash = (s->hash ^ (unsigned)d->size) * 16777619u;
    s->hash = (s->hash ^ (unsigned)(d->size >> 32)) * 16777619u;
    s->hash = (s->hash ^ (unsigned)d->mtime) * 16777619u;
    s->hash = (s->hash ^ (d->is_dir ? 1u : 0u)) * 16777619u;
    s->files++;
    s->bytes += d->size;
}

// Names, sizes and times of everything in the episode's folder and its seven sub-folders
static EpSum ep_sum(const char* ep) {
    EpSum s = { 2166136261u, 0, 0 };
    static const char* const sub[7] = { "", "/Shots", "/Preview", "/Animacao", "/Characters", "/Maps", "/Audios" };
    for (int k = 0; k < 7; k++) {
        char dir[1300];
        snprintf(dir, sizeof dir, "%s%s", ep, sub[k]);
        tl_dir_walk(dir, ep_sum_fn, &s);
    }
    return s;
}

static void ep_touch(const char* dir, const char* name) {
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE* f = tl_fopen(path, "wb");
    if (f) fputs("x", f), fclose(f);
}

static void test_episode_scan(void) {
    printf("I49: pastas de um episódio lidas em cenas e estados\n");
    char root[900], ep[1100], dir[1300], notes[1100], err[200] = "";
    const char* tmp = getenv("TEMP");
    snprintf(root, sizeof root, "%s/tlender_episodio_teste", tmp ? tmp : ".");
    for (char* q = root; *q; q++)
        if (*q == '\\') *q = '/';
    tl_remove_tree(root);
    snprintf(ep, sizeof ep, "%s/Serie/2026/5", root);
    snprintf(dir, sizeof dir, "%s/Shots", ep), tl_make_dirs(dir);
    ep_touch(dir, "Base.blend"), ep_touch(dir, "Scene_00.blend"), ep_touch(dir, "Scene_01.blend"), ep_touch(dir, "Scene_01.blend1"), ep_touch(dir, "Scene_02.blend");
    ep_touch(dir, "Scene_03.blend"), ep_touch(dir, "Scene_05.blend"), ep_touch(dir, "anotacoes.txt");
    snprintf(dir, sizeof dir, "%s/Shots/Scene_01_textures", ep), tl_make_dirs(dir);
    snprintf(dir, sizeof dir, "%s/Preview", ep), tl_make_dirs(dir);
    ep_touch(dir, "Scene_00.mp4"), ep_touch(dir, "Scene_01.mp4"), ep_touch(dir, "Scene_02.mp4"), ep_touch(dir, "Scene_04.mp4"), ep_touch(dir, "05_Layout.mp4");
    ep_touch(dir, "Sequence_01_Layout.mp4"), ep_touch(dir, "leia.txt");
    snprintf(dir, sizeof dir, "%s/Animacao", ep), tl_make_dirs(dir);
    ep_touch(dir, "Scene_01_v02.blend"), ep_touch(dir, "Scene_01_v02.blend1"), ep_touch(dir, "Scene_01_v02_playblast_166-2616.mp4"), ep_touch(dir, "Scene_01_v03.blend");
    ep_touch(dir, "Scene_01_v03_playblast_completo.mp4"), ep_touch(dir, "Scene_01_v04.blend"), ep_touch(dir, "Scene_01_v04_playblast_completo.mp4");
    ep_touch(dir, "Scene_02_v01.blend"), ep_touch(dir, "Scene_03_v02.blend"), ep_touch(dir, "Scene_03_v01_playblast.mp4"), ep_touch(dir, "Scene_03_v01.blend");
    snprintf(dir, sizeof dir, "%s/Characters", ep), tl_make_dirs(dir);
    ep_touch(dir, "Policial.blend"), ep_touch(dir, "Carro.blend");
    snprintf(dir, sizeof dir, "%s/Audios", ep), tl_make_dirs(dir);
    ep_touch(dir, "fala1.wav"), ep_touch(dir, "fala2.wav"), ep_touch(dir, "fala3.mp3");
    ep_touch(ep, "05_Roteiro.docx");
    snprintf(dir, sizeof dir, "%s/Serie/2026/3", root), tl_make_dirs(dir);
    snprintf(dir, sizeof dir, "%s/Serie/2026/Ex", root), tl_make_dirs(dir);
    snprintf(dir, sizeof dir, "%s/Serie/2025", root), tl_make_dirs(dir);
    snprintf(dir, sizeof dir, "%s/Serie/Arquivos", root), tl_make_dirs(dir);
    int years[8], eps[8];
    snprintf(dir, sizeof dir, "%s/Serie", root);
    int ny = episode_numbered_dirs(dir, years, 8);
    snprintf(dir, sizeof dir, "%s/Serie/2026", root);
    int ne = episode_numbered_dirs(dir, eps, 8);
    CHECK(ny == 2 && years[0] == 2025 && years[1] == 2026 && ne == 2 && eps[0] == 3 && eps[1] == 5, "anos e episódios são as pastas de número (%d anos, %d episódios)", ny, ne);
    EpSum before = ep_sum(ep);
    Episode e;
    bool ok = episode_scan(ep, &e, err, sizeof err);
    EpSum after = ep_sum(ep);
    CHECK(ok && e.count == 6 && strcmp(e.script, "05_Roteiro.docx") == 0 && e.characters == 2 && e.maps == 0 && e.audios == 3 && e.movie_count == 2,
          "o episódio de teste: %d cenas, roteiro %s, %d personagens, %d áudios, %d vídeos do episódio", e.count, e.script, e.characters, e.audios, e.movie_count);
    const EpisodeShot* s0 = ok ? &e.shots[0] : NULL;
    const EpisodeShot* s1 = ok && e.count > 1 ? &e.shots[1] : NULL;
    const EpisodeShot* s2 = ok && e.count > 2 ? &e.shots[2] : NULL;
    const EpisodeShot* s3 = ok && e.count > 3 ? &e.shots[3] : NULL;
    const EpisodeShot* s4 = ok && e.count > 4 ? &e.shots[4] : NULL;
    const EpisodeShot* s5 = ok && e.count > 5 ? &e.shots[5] : NULL;
    CHECK(s0 && s0->number == 0 && s0->state == EP_STATE_PREVIEW && strcmp(s0->layout, "Scene_00.blend") == 0 && strcmp(s0->preview, "Scene_00.mp4") == 0,
          "Scene_00: layout e prévia (estado %s)", s0 ? episode_state_label(s0->state) : "?");
    CHECK(s1 && s1->state == EP_STATE_PLAYBLAST && s1->anim_version == 4 && s1->anim_versions == 3 && strcmp(s1->anim, "Scene_01_v04.blend") == 0 &&
              strcmp(s1->playblast, "Scene_01_v04_playblast_completo.mp4") == 0 && s1->playblast_version == 4,
          "Scene_01: 3 versões de animação, a última é a v04 e tem playblast (%s)", s1 ? s1->playblast : "?");
    CHECK(s2 && s2->state == EP_STATE_ANIMATION && s2->anim_version == 1 && !s2->playblast[0], "Scene_02: em animação (v01), sem playblast");
    CHECK(s3 && s3->state == EP_STATE_ANIMATION && s3->anim_version == 2 && s3->playblast_version == 1 && strcmp(s3->playblast, "Scene_03_v01_playblast.mp4") == 0,
          "Scene_03: a última versão é a v02 e o playblast mais novo é da v01: o estado é animação, não playblast");
    CHECK(s4 && s4->number == 4 && s4->state == EP_STATE_PREVIEW && !s4->layout[0] && s5 && s5->number == 5 && s5->state == EP_STATE_LAYOUT,
          "Scene_04 só tem prévia; Scene_05 só tem layout; backups (.blend1), Base.blend e outros arquivos não viram cenas");
    CHECK(after.files == before.files && after.hash == before.hash, "ler o episódio não muda a pasta dele (%d itens, mesmos nomes, tamanhos e datas)", after.files);
    // notes: in another folder, per scene, kept apart per episode
    snprintf(notes, sizeof notes, "%s/config/episodios", root);
    char text[512] = "";
    bool n1 = episode_note_save(notes, ep, "Scene_01", "falta o braço na pose 3\n@ arrumar a boca");
    bool n2 = episode_note_save(notes, ep, "Scene_03", "aprovada");
    bool n3 = episode_note_save(notes, "outro/episodio", "Scene_01", "de outro episódio");
    episode_note_load(notes, ep, "Scene_01", text, sizeof text);
    bool r1 = strcmp(text, "falta o braço na pose 3\n@ arrumar a boca") == 0;
    episode_note_load(notes, ep, "Scene_03", text, sizeof text);
    bool r2 = strcmp(text, "aprovada") == 0;
    episode_note_load(notes, ep, "Scene_02", text, sizeof text);
    bool r3 = text[0] == '\0';
    episode_note_save(notes, ep, "Scene_01", "refeito");
    episode_note_load(notes, ep, "Scene_01", text, sizeof text);
    bool r4 = strcmp(text, "refeito") == 0;
    episode_note_load(notes, ep, "Scene_03", text, sizeof text);
    bool r5 = strcmp(text, "aprovada") == 0;
    episode_note_save(notes, ep, "Scene_03", "");
    episode_note_load(notes, ep, "Scene_03", text, sizeof text);
    bool r6 = text[0] == '\0';
    EpSum after_notes = ep_sum(ep);
    CHECK(n1 && n2 && n3 && r1 && r2 && r3 && r4 && r5 && r6 && after_notes.hash == before.hash && after_notes.files == before.files,
          "notas por cena: gravadas, lidas, trocadas e apagadas na pasta de configurações; a pasta do episódio continua igual");
    episode_free(&e);
    CHECK(!episode_scan("Z:/pasta/que/nao/existe", &e, err, sizeof err) && err[0], "pasta que não existe: recusada com o motivo");
    episode_free(&e);
    tl_remove_tree(root);
}

static void test_episode_real(void) {
    printf("I49: um episódio real da série (só leitura)\n");
    static char serie_env[4096]; // UTF-8 (paths with accents)
    const char* serie = tl_getenv_utf8("TLENDER_EPISODE_SERIE", serie_env, sizeof serie_env) ? serie_env : NULL; // the series folder of this machine
    if (!serie || !serie[0]) {
        printf("  TLENDER_EPISODE_SERIE vazio: parte não testada\n");
        return;
    }
    int years[32], eps[128];
    int ny = episode_numbered_dirs(serie, years, 32);
    if (!ny) {
        printf("  a pasta da série não está nesta máquina (%s): parte não testada\n", serie);
        return;
    }
    // the newest year that has episodes, its last episode with scenes
    char ep[1200] = "";
    Episode e;
    memset(&e, 0, sizeof e);
    char err[200] = "";
    bool found = false;
    EpSum before = { 0, 0, 0 };
    for (int y = ny - 1; y >= 0 && !found; y--) {
        char ydir[1100];
        snprintf(ydir, sizeof ydir, "%s/%d", serie, years[y]);
        int ne = episode_numbered_dirs(ydir, eps, 128);
        for (int k = ne - 1; k >= 0 && !found; k--) {
            snprintf(ep, sizeof ep, "%s/%d", ydir, eps[k]);
            before = ep_sum(ep);
            if (episode_scan(ep, &e, err, sizeof err) && e.count > 0) found = true;
            else episode_free(&e);
        }
    }
    if (!found) {
        printf("  nenhum episódio com cenas em %s: parte não testada\n", serie);
        return;
    }
    EpSum after = ep_sum(ep);
    int by_state[EP_STATE_COUNT] = { 0 }, blasts = 0;
    for (int i = 0; i < e.count; i++) by_state[e.shots[i].state]++, blasts += e.shots[i].playblast[0] ? 1 : 0;
    printf("  medida: %s: %d cenas (%d layout, %d prévia, %d animação, %d playblast da última versão; %d com algum playblast), roteiro %s, %d personagens, %d cenários, %d "
           "áudios, %d vídeos do episódio; a pasta tem %d itens (%.1f MB) antes e depois\n",
           ep, e.count, by_state[EP_STATE_LAYOUT], by_state[EP_STATE_PREVIEW], by_state[EP_STATE_ANIMATION], by_state[EP_STATE_PLAYBLAST], blasts, e.script[0] ? e.script : "(sem)",
           e.characters, e.maps, e.audios, e.movie_count, after.files, (double)after.bytes / (1024.0 * 1024.0));
    for (int i = 0; i < e.count && i < 8; i++)
        printf("    %s: %s%s%s\n", e.shots[i].name, episode_state_label(e.shots[i].state), e.shots[i].playblast[0] ? ", playblast " : "", e.shots[i].playblast);
    CHECK(e.count > 0 && blasts > 0, "o episódio real é listado com estado e playblast (%d cenas, %d com playblast)", e.count, blasts);
    CHECK(after.files == before.files && after.hash == before.hash && after.bytes == before.bytes,
          "nada foi gravado na pasta do cliente: os mesmos %d itens, com os mesmos nomes, tamanhos e datas", after.files);
    episode_free(&e);
}

static void test_episode_all(void) {
    test_episode_scan();
    test_episode_real();
}
