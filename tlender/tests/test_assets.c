// Assets (2026-10-23): the pack (write, read, dedup, compaction, crash recovery, damaged and truncated files), the
// library index and the search (Unreal's syntax, filters, folders, sorting), loose files, favorites and collections,
// the registered types (apply objects, materials, images, poses, actions, models, HDRIs; capture), thumbnails and the
// 100 k asset bench (bench-assets). Included by test_core.c; works in ./assets_test (removed first).
#include "asset.h"
#include "asset_internal.h"
#include "asset_pack.h"
#include "asset_types.h"
#include "platform_files.h"

#define AT_DIR "assets_test"

static void at_reset_dir(void) {
    tl_remove_tree(AT_DIR);
    tl_make_dirs(AT_DIR);
}

static void at_fill(uint8_t* d, size_t n, uint32_t seed) {
    uint32_t x = seed * 2654435761u + 1;
    for (size_t i = 0; i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        d[i] = (uint8_t)(x >> 3);
    }
}

static bool at_write(const char* path, const void* d, size_t n) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(d, 1, n, f) == n;
    fclose(f);
    return ok;
}

static uint8_t* at_read(const char* path, size_t* n) {
    uint64_t sz = 0;
    if (!tl_file_stat(path, &sz, NULL, NULL)) return NULL;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    uint8_t* d = malloc(sz ? (size_t)sz : 1);
    size_t got = fread(d, 1, (size_t)sz, f);
    fclose(f);
    *n = got;
    return d;
}

static void test_assets_pack(void) {
    printf("\n[assets: pacote]\n");
    at_reset_dir();
    const char* path = AT_DIR "/p.tlpack";
    char err[160] = "";
    AssetPack* p = asset_pack_open(path, true, err, sizeof err);
    CHECK(p != NULL, "cria o pacote (%s)", err);
    if (!p) return;
    // A file of 2.5 chunks of noise (stored), a compressible one, and the noise again in another asset (dedup)
    size_t big = ASSET_PACK_CHUNK * 5 / 2;
    uint8_t* noise = malloc(big);
    at_fill(noise, big, 7);
    uint8_t* text = malloc(300000);
    for (size_t i = 0; i < 300000; i++) text[i] = (uint8_t)("abcdefgh\n"[i % 9]);
    AssetHash ida = asset_hash128("a", 1, 0), idb = asset_hash128("b", 1, 0), idc = asset_hash128("c", 1, 0);
    int a = asset_pack_add_asset(p, ida, "image", "Ruído");
    int b = asset_pack_add_asset(p, idb, "material", "Texto");
    int c = asset_pack_add_asset(p, idc, "image", "Cópia");
    CHECK(a == 0 && b == 1 && c == 2 && asset_pack_add_asset(p, ida, "x", "y") < 0, "assets e id repetido recusado");
    CHECK(asset_pack_add_file(p, a, "noise.bin", noise, big, true), "arquivo de 2,5 blocos");
    CHECK(asset_pack_add_file(p, b, "text.txt", text, 300000, true), "arquivo compressível");
    CHECK(asset_pack_add_file(p, c, "same.bin", noise, big, true), "mesmo conteúdo em outro asset");
    CHECK(p->block_count == 4, "dedup: 3 blocos do ruído + 1 do texto (%u)", p->block_count);
    CHECK(p->blocks[3].codec == PACK_DEFLATE && p->blocks[3].stored < 20000, "texto comprimido (%llu bytes)",
          (unsigned long long)p->blocks[3].stored);
    CHECK(p->blocks[0].codec == PACK_STORED, "ruído guardado sem compressão (não ganha 5%%)");
    asset_pack_set_str(p, a, &p->assets[a].catalog, "Materiais/Metal");
    asset_pack_set_str(p, a, &p->assets[a].tags, "metal, brilho");
    asset_pack_set_meta(p, a, "width", "1024");
    asset_pack_set_meta(p, a, "width", "2048");
    asset_pack_set_deps(p, b, &ida, 1);
    uint8_t thumb[64];
    at_fill(thumb, 64, 3);
    asset_pack_set_thumb(p, b, thumb, 64);
    asset_pack_add_folder(p, "Vazia/Sub");
    asset_pack_add_redirect(p, asset_hash128("old", 3, 0), idc);
    CHECK(asset_pack_commit(p, err, sizeof err), "commit (%s)", err);
    uint64_t gen = p->generation;
    asset_pack_close(p);

    p = asset_pack_open(path, false, err, sizeof err);
    CHECK(p && p->asset_count == 3 && p->generation == gen, "reabre só leitura (%s)", err);
    if (p) {
        size_t n = 0;
        uint8_t* back = asset_pack_read_file(p, asset_pack_find(p, idc), 0, &n);
        CHECK(back && n == big && !memcmp(back, noise, big), "conteúdo do ruído igual");
        free(back);
        back = asset_pack_read_file(p, asset_pack_find(p, idb), 0, &n);
        CHECK(back && n == 300000 && !memcmp(back, text, n), "texto descomprimido igual");
        free(back);
        int k = asset_pack_find(p, ida);
        CHECK(k >= 0 && !strcmp(pack_str(p, p->assets[k].catalog), "Materiais/Metal") &&
                  !strcmp(asset_pack_meta(p, k, "width"), "2048"),
              "catálogo e metadado substituído");
        k = asset_pack_find(p, idb);
        CHECK(k >= 0 && p->assets[k].dep_count == 1 && asset_hash_eq(p->deps[p->assets[k].dep_first], ida), "dependência");
        size_t tn;
        uint8_t* tb = k >= 0 && p->assets[k].thumb >= 0 ? asset_pack_read_block(p, (uint32_t)p->assets[k].thumb, &tn) : NULL;
        CHECK(tb && tn == 64 && !memcmp(tb, thumb, 64), "miniatura");
        free(tb);
        CHECK(p->folder_count == 1 && asset_hash_eq(asset_pack_resolve(p, asset_hash128("old", 3, 0)), idc),
              "pasta vazia e redirecionador");
        uint32_t bad = 0;
        CHECK(asset_pack_verify(p, &bad), "todos os blocos conferem");
        asset_pack_close(p);
    }

    // Delete + compact: the noise stays (the copy uses it), the text goes
    p = asset_pack_open(path, true, err, sizeof err);
    PackStats st0;
    asset_pack_stats(p, &st0);
    asset_pack_delete(p, asset_pack_find(p, ida));
    asset_pack_delete(p, asset_pack_find(p, idb));
    asset_pack_commit(p, err, sizeof err);
    uint64_t saved = 0;
    CHECK(asset_pack_compact(p, &saved, err, sizeof err), "compactar (%s)", err);
    PackStats st1;
    asset_pack_stats(p, &st1);
    CHECK(st1.assets == 1 && st1.live_blocks == 3 && saved > 0 && st1.file_size < st0.file_size,
          "compactado: 1 asset, 3 blocos, %llu bytes a menos", (unsigned long long)saved);
    size_t n = 0;
    uint8_t* back = asset_pack_read_file(p, asset_pack_find(p, idc), 0, &n);
    CHECK(back && n == big && !memcmp(back, noise, big), "conteúdo depois de compactar");
    free(back);
    // Re-adding a deleted id works
    CHECK(asset_pack_add_asset(p, ida, "image", "De volta") >= 0, "id apagado pode voltar");
    asset_pack_commit(p, err, sizeof err);
    // A crash before the header: blocks written, no commit -> the old generation opens
    uint64_t g = p->generation;
    int d = asset_pack_add_asset(p, asset_hash128("d", 1, 0), "image", "Perdido");
    asset_pack_add_file(p, d, "x.bin", text, 1000, false);
    fflush(p->wf);
    asset_pack_close(p);
    p = asset_pack_open(path, true, err, sizeof err);
    CHECK(p && p->generation == g && asset_pack_find(p, asset_hash128("d", 1, 0)) < 0, "sem commit: a geração anterior");
    asset_pack_close(p);

    // Damaged copies: header bytes, index bytes, block bytes, truncation; none crashes
    size_t fn;
    uint8_t* file = at_read(path, &fn);
    int opened = 0, refused = 0, blocks_bad = 0;
    for (int trial = 0; trial < 60 && file; trial++) {
        uint8_t* cp = malloc(fn);
        memcpy(cp, file, fn);
        size_t len = fn;
        if (trial < 20) cp[(size_t)trial * 7 % 256] ^= 0x5A; // headers
        else if (trial < 40) cp[4096 + ((size_t)trial * 7919) % (fn - 4096)] ^= 0xFF; // blocks / index
        else len = (size_t)((double)fn * (trial - 40) / 20.0);                     // truncated
        at_write(AT_DIR "/bad.tlpack", cp, len);
        AssetPack* q = asset_pack_open(AT_DIR "/bad.tlpack", false, err, sizeof err);
        if (q) {
            opened++;
            for (uint32_t i = 0; i < q->asset_count; i++)
                for (uint32_t f = 0; f < q->assets[i].file_count; f++) {
                    size_t rn;
                    uint8_t* r = asset_pack_read_file(q, (int)i, f, &rn);
                    if (!r) blocks_bad++;
                    free(r);
                }
            asset_pack_close(q);
        } else refused++;
        free(cp);
    }
    CHECK(opened + refused == 60 && refused > 0, "danificados: %d abriram (%d arquivos ruins detectados), %d recusados",
          opened, blocks_bad, refused);
    free(file);
    // Bytes that aren't a pack
    CHECK(!asset_pack_open_bytes("not a pack at all", 17, err, sizeof err), "bytes quaisquer recusados");
    // Memory pack round trip
    AssetPack* m = asset_pack_new_memory();
    int ma = asset_pack_add_asset(m, ida, "image", "Mem");
    asset_pack_add_file(m, ma, "t.txt", text, 5000, true);
    asset_pack_commit(m, err, sizeof err);
    size_t bn;
    const uint8_t* bytes = asset_pack_bytes(m, &bn);
    AssetPack* m2 = asset_pack_open_bytes(bytes, bn, err, sizeof err);
    uint8_t* mt = m2 ? asset_pack_read_file(m2, 0, 0, &n) : NULL;
    CHECK(mt && n == 5000 && !memcmp(mt, text, 5000), "pacote em memória ida e volta");
    free(mt);
    asset_pack_close(m2);
    asset_pack_close(m);
    free(noise);
    free(text);
}

// --- Library index and search ---------------------------------------------------------------------------------------

static int at_search(AssetDB* db, const char* text, int* out, int cap) {
    AssetQuery q;
    asset_query_default(&q);
    q.text = text;
    char err[160];
    return asset_search(db, &q, out, cap, err, sizeof err);
}

static int at_find_name(AssetDB* db, const char* name) {
    asset_db_index(db);
    for (int i = 0; i < db->entry_count; i++)
        if (!strcmp(asset_str(db, db->entries[i].name), name)) return i;
    return -1;
}

static void at_png(const char* path, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    uint8_t* px = malloc((size_t)w * h * 4);
    for (int i = 0; i < w * h; i++) {
        px[i * 4] = r;
        px[i * 4 + 1] = (uint8_t)(g + (i % w) * 50 / w);
        px[i * 4 + 2] = b;
        px[i * 4 + 3] = 255;
    }
    png_write_rgba(path, px, w, h);
    free(px);
}

static void test_assets_index(void) {
    printf("\n[assets: índice e busca]\n");
    at_reset_dir();
    tl_make_dirs(AT_DIR "/lib/Texturas/Madeira");
    tl_make_dirs(AT_DIR "/lib/Modelos");
    tl_make_dirs(AT_DIR "/lib/Vazia");
    at_png(AT_DIR "/lib/Texturas/Madeira/carvalho.png", 64, 32, 120, 80, 40);
    at_png(AT_DIR "/lib/Texturas/tijolo.png", 16, 16, 150, 40, 30);
    const char* obj = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    at_write(AT_DIR "/lib/Modelos/triangulo.obj", obj, strlen(obj));
    at_write(AT_DIR "/lib/leia-me.txt", "x", 1); // no type: not an asset
    AssetDB db;
    asset_db_init(&db, AT_DIR "/cache", AT_DIR "/user_state.txt");
    int lib = asset_db_add_library(&db, "Minha", AT_DIR "/lib", ASSET_LIB_USER);
    CHECK(lib == 0 && db.libs[0].writable && db.libs[0].loose_count == 3, "3 arquivos soltos (%d)", db.libs[0].loose_count);
    // Packed assets
    char err[160];
    const char* names[] = { "Metal escovado", "Aço inox", "Ouro velho", "Plástico azul", "Madeira clara" };
    const char* tags[] = { "metal,brushed", "metal,steel", "metal,gold", "plastic", "wood" };
    const char* cats[] = { "Materiais/Metal", "Materiais/Metal", "Materiais/Metal", "Materiais", "Materiais/Madeira" };
    for (int i = 0; i < 5; i++) {
        uint8_t data[100];
        at_fill(data, sizeof data, (uint32_t)i);
        AssetFileIn f = { "material.tlend", data, sizeof data, true };
        AssetMetaList meta = { 0 };
        asset_meta_add(&meta, "nodes", "%d", i * 3);
        AssetNew a = { 0 };
        a.type = ASSET_TYPE_MATERIAL;
        a.name = names[i];
        a.catalog = cats[i];
        a.tags = tags[i];
        a.author = i == 2 ? "Fulano" : "Ciclano";
        a.files = &f;
        a.file_count = 1;
        a.meta = &meta;
        CHECK(asset_add(&db, lib, &a, NULL, err, sizeof err) >= 0, "adiciona %s (%s)", names[i], err);
    }
    asset_db_index(&db);
    CHECK(db.entry_count == 8, "8 assets (%d)", db.entry_count);
    int out[64];
    CHECK(at_search(&db, "", out, 64) == 8, "busca vazia: tudo");
    CHECK(at_search(&db, "metal", out, 64) == 3, "palavra nas tags");
    CHECK(at_search(&db, "ACO", out, 64) == 1, "sem acento e caixa (aço)");
    CHECK(at_search(&db, "metal -ouro", out, 64) == 2, "-palavra");
    CHECK(at_search(&db, "metal NOT ouro", out, 64) == 2, "NOT");
    CHECK(at_search(&db, "ouro | plastico", out, 64) == 2, "OR");
    CHECK(at_search(&db, "(ouro OR aco) metal", out, 64) == 2, "parênteses");
    CHECK(at_search(&db, "Type=Material", out, 64) == 5, "Type=");
    CHECK(at_search(&db, "type=textura", out, 64) == 2, "type pelo nome traduzido");
    CHECK(at_search(&db, "Type!=Material", out, 64) == 3, "Type!=");
    CHECK(at_search(&db, "Tag=gold", out, 64) == 1, "Tag=");
    CHECK(at_search(&db, "Tag=+metal", out, 64) == 0, "Tag=+ exige o valor inteiro (o campo é a lista)");
    CHECK(at_search(&db, "+metal", out, 64) == 0, "+palavra: campo inteiro igual");
    CHECK(at_search(&db, "+\"ouro velho\"", out, 64) == 1, "+\"frase\" igual ao nome");
    CHECK(at_search(&db, "Name=ou...", out, 64) == 1, "começa com (...)");
    CHECK(at_search(&db, "Name=...azul", out, 64) == 1, "termina com (...)");
    CHECK(at_search(&db, "\"metal escovado\"", out, 64) == 1, "frase entre aspas");
    CHECK(at_search(&db, "Path=Madeira", out, 64) == 2, "Path= (pasta solta e catálogo)");
    CHECK(at_search(&db, "Author=fulano", out, 64) == 1, "Author=");
    CHECK(at_search(&db, "nodes>=6", out, 64) == 3, "metadado numérico");
    CHECK(at_search(&db, "width>=64", out, 64) == 0, "metadado ausente não casa");
    CHECK(at_search(&db, "size>50", out, 64) == 7, "size> (bytes)");
    CHECK(at_search(&db, "size<1KB", out, 64) >= 5, "size< com unidade");
    CHECK(at_search(&db, "ext=obj", out, 64) == 1, "ext=");
    CHECK(at_search(&db, "(metal", out, 64) == -1 && at_search(&db, "metal)", out, 64) == -1, "erros de sintaxe");
    CHECK(at_search(&db, "size>abc", out, 64) == -1, "comparação sem número");
    // Sorting
    AssetQuery q;
    asset_query_default(&q);
    q.text = "Type=Material";
    q.sort = ASSET_SORT_NAME;
    int n = asset_search(&db, &q, out, 64, err, sizeof err);
    CHECK(n == 5 && !strcmp(asset_str(&db, db.entries[out[0]].name), "Aço inox") &&
              !strcmp(asset_str(&db, db.entries[out[4]].name), "Plástico azul"),
          "ordem por nome (sem acento)");
    q.descending = true;
    asset_search(&db, &q, out, 64, err, sizeof err);
    CHECK(!strcmp(asset_str(&db, db.entries[out[0]].name), "Plástico azul"), "ordem invertida");
    // Folders
    int fm = asset_db_folder_find(&db, lib, "Materiais");
    int fmm = asset_db_folder_find(&db, lib, "Materiais/Metal");
    int fv = asset_db_folder_find(&db, lib, "Vazia");
    CHECK(fm >= 0 && fmm >= 0 && fv >= 0 && db.folders[fmm].parent == fm, "árvore de pastas (pasta vazia do disco também)");
    CHECK(fm >= 0 && db.folders[fm].count == 1 && db.folders[fm].total == 5, "contagens da pasta (%d, %d)",
          fm >= 0 ? db.folders[fm].count : -1, fm >= 0 ? db.folders[fm].total : -1);
    asset_query_default(&q);
    q.folder = fm;
    q.recursive = false;
    CHECK(asset_search(&db, &q, out, 64, err, sizeof err) == 1, "só a pasta");
    q.recursive = true;
    CHECK(asset_search(&db, &q, out, 64, err, sizeof err) == 5, "pasta e subpastas");
    // Type filter + category
    asset_query_default(&q);
    q.category = "textures";
    CHECK(asset_search(&db, &q, out, 64, err, sizeof err) == 2, "categoria Texturas (Shelf)");
    q.category = NULL;
    q.type_mask = 1ull << asset_type_find(ASSET_TYPE_MODEL);
    CHECK(asset_search(&db, &q, out, 64, err, sizeof err) == 1, "filtro de tipo");
    // Favorites and collections, saved and loaded
    int gold = at_find_name(&db, "Ouro velho");
    asset_set_favorite(&db, db.entries[gold].id, true);
    CHECK(at_search(&db, "fav=1", out, 64) == 1 && (db.entries[gold].flags & ASSET_FAVORITE), "favorito");
    int col = asset_collection_add(&db, "Metais bons");
    asset_collection_set(&db, col, db.entries[gold].id, true);
    asset_collection_set(&db, col, db.entries[at_find_name(&db, "Aço inox")].id, true);
    asset_query_default(&q);
    q.collection = col;
    CHECK(asset_search(&db, &q, out, 64, err, sizeof err) == 2, "coleção");
    CHECK(at_search(&db, "Collection=bons", out, 64) == 2, "Collection= pelo nome");
    AssetId gold_id = db.entries[gold].id;
    CHECK(asset_db_flush(&db, err, sizeof err), "flush (%s)", err);
    // Renames and tags update the index in place: every sort order equals one made from scratch
    for (int k = 0; k < ASSET_SORT_COUNT; k++) asset_db_sorted(&db, k);
    asset_rename(&db, at_find_name(&db, "Aço inox"), "Zinco", err, sizeof err);
    asset_set_tags(&db, at_find_name(&db, "Metal escovado"), "aaa", err, sizeof err);
    asset_rename(&db, at_find_name(&db, "Plástico azul"), "Aaa primeiro", err, sizeof err);
    bool same = !db.index_dirty;
    int* kept[ASSET_SORT_COUNT];
    for (int k = 0; k < ASSET_SORT_COUNT; k++) {
        kept[k] = malloc(sizeof(int) * (size_t)db.entry_count);
        memcpy(kept[k], asset_db_sorted(&db, k), sizeof(int) * (size_t)db.entry_count);
    }
    AssetId order[64];
    for (int k = 0; k < ASSET_SORT_COUNT && same; k++) {
        for (int i = 0; i < db.entry_count; i++) order[i] = db.entries[kept[k][i]].id;
        db.index_dirty = true;
        asset_db_index(&db);
        const int* fresh = asset_db_sorted(&db, k);
        for (int i = 0; i < db.entry_count && same; i++) same = asset_hash_eq(order[i], db.entries[fresh[i]].id);
    }
    for (int k = 0; k < ASSET_SORT_COUNT; k++) free(kept[k]);
    CHECK(same, "renomear e tags sem refazer o índice: ordens iguais às refeitas");
    CHECK(at_search(&db, "Name=zinco", out, 64) == 1 && at_search(&db, "Tag=aaa", out, 64) == 1, "busca vê a mudança");
    asset_rename(&db, at_find_name(&db, "Zinco"), "Aço inox", err, sizeof err);
    asset_set_tags(&db, at_find_name(&db, "Metal escovado"), "metal,brushed", err, sizeof err);
    asset_rename(&db, at_find_name(&db, "Aaa primeiro"), "Plástico azul", err, sizeof err);
    // Rename / move / tags of a packed asset
    CHECK(asset_rename(&db, gold, "Ouro novo", err, sizeof err) && at_find_name(&db, "Ouro novo") >= 0, "renomear");
    CHECK(asset_db_find(&db, gold_id) == at_find_name(&db, "Ouro novo"), "id estável ao renomear");
    CHECK(asset_move(&db, at_find_name(&db, "Ouro novo"), "Favoritos/Ouro", err, sizeof err) &&
              asset_db_folder_find(&db, lib, "Favoritos/Ouro") >= 0,
          "mover para outra pasta");
    CHECK(asset_set_tags(&db, at_find_name(&db, "Ouro novo"), "ouro,precioso", err, sizeof err) &&
              at_search(&db, "precioso", out, 64) == 1,
          "tags");
    // Loose: tags (sidecar), rename on disk with a redirect, move, delete (Recycle Bin)
    int wood = at_find_name(&db, "carvalho");
    AssetId wood_id = db.entries[wood].id;
    CHECK(wood >= 0 && (db.entries[wood].flags & ASSET_LOOSE), "solto");
    CHECK(asset_set_tags(&db, wood, "madeira,natural", err, sizeof err) && at_search(&db, "natural", out, 64) == 1,
          "tags num arquivo solto (sidecar no pacote)");
    CHECK(asset_rename(&db, at_find_name(&db, "carvalho"), "carvalho_claro", err, sizeof err) &&
              tl_file_stat(AT_DIR "/lib/Texturas/Madeira/carvalho_claro.png", NULL, NULL, NULL),
          "renomear o arquivo (%s)", err);
    int moved = asset_db_find(&db, wood_id);
    CHECK(moved >= 0 && !strcmp(asset_str(&db, db.entries[moved].name), "carvalho_claro"), "redirecionador acha o novo id");
    CHECK(moved >= 0 && at_search(&db, "natural", out, 64) == 1, "o sidecar seguiu o arquivo");
    CHECK(asset_move(&db, moved, "Modelos", err, sizeof err) && tl_file_stat(AT_DIR "/lib/Modelos/carvalho_claro.png", NULL, NULL, NULL),
          "mover o arquivo");
    CHECK(asset_db_flush(&db, err, sizeof err), "flush");
    // Reopen: everything comes back from disk
    asset_db_free(&db);
    asset_db_init(&db, AT_DIR "/cache", AT_DIR "/user_state.txt");
    lib = asset_db_add_library(&db, "Minha", AT_DIR "/lib", ASSET_LIB_USER);
    asset_db_index(&db);
    CHECK(db.entry_count == 8 && db.favorite_count == 1 && db.collection_count == 1 && db.collections[0].count == 2,
          "reaberto: assets, favoritos e coleções (%d %d %d)", db.entry_count, db.favorite_count, db.collection_count);
    CHECK(at_search(&db, "precioso", out, 64) == 1 && at_search(&db, "natural", out, 64) == 1, "tags guardadas");
    CHECK(asset_db_find(&db, wood_id) >= 0, "redirecionador guardado");
    // Folders: rename (packed and on disk), delete
    CHECK(asset_folder_rename(&db, lib, "Materiais", "Mats", err, sizeof err) && at_search(&db, "Path=Mats", out, 64) == 4,
          "renomear pasta de catálogo (%s)", err);
    CHECK(asset_folder_rename(&db, lib, "Texturas", "Tex", err, sizeof err) &&
              tl_file_stat(AT_DIR "/lib/Tex/tijolo.png", NULL, NULL, NULL),
          "renomear pasta do disco");
    CHECK(asset_folder_add(&db, lib, "Nova/Pasta", err, sizeof err) && asset_db_folder_find(&db, lib, "Nova/Pasta") >= 0,
          "pasta nova vazia");
    int before = (asset_db_index(&db), db.entry_count);
    CHECK(asset_folder_delete(&db, lib, "Mats", err, sizeof err) && (asset_db_index(&db), db.entry_count) == before - 4,
          "apagar pasta com o que tem dentro");
    // Delete a loose file (to the Recycle Bin): not in this test, the tests don't fill the user's bin.
    // Migrate to another library with dependencies
    tl_make_dirs(AT_DIR "/lib2");
    int lib2 = asset_db_add_library(&db, "Outra", AT_DIR "/lib2", ASSET_LIB_CUSTOM);
    asset_db_index(&db);
    uint8_t dd[10] = { 1, 2, 3 };
    AssetFileIn f = { "t.png", dd, 10, false };
    AssetNew na = { 0 };
    na.type = ASSET_TYPE_IMAGE;
    na.name = "Dep";
    na.files = &f;
    na.file_count = 1;
    AssetId dep_id;
    asset_add(&db, lib, &na, &dep_id, err, sizeof err);
    na.type = ASSET_TYPE_MATERIAL;
    na.name = "UsaDep";
    na.deps = &dep_id;
    na.dep_count = 1;
    int user = asset_add(&db, lib, &na, NULL, err, sizeof err);
    int refs[4];
    CHECK(asset_entry_referencers(&db, &db.entries[asset_db_find(&db, dep_id)], refs, 4) == 1, "referências (quem usa)");
    user = at_find_name(&db, "UsaDep");
    CHECK(asset_migrate(&db, &user, 1, lib2, true, err, sizeof err) == 2, "migrar com dependências");
    asset_query_default(&q);
    q.library_mask = 1u << lib2;
    CHECK(asset_search(&db, &q, out, 64, err, sizeof err) == 2, "filtro de biblioteca");
    uint64_t saved;
    CHECK(asset_library_compact(&db, lib, &saved, err, sizeof err), "compactar a biblioteca");
    asset_db_flush(&db, err, sizeof err);
    asset_db_free(&db);
}

// --- Types: capture and apply ----------------------------------------------------------------------------------------

static void test_assets_types(void) {
    printf("\n[assets: tipos, capturar e aplicar]\n");
    at_reset_dir();
    tl_make_dirs(AT_DIR "/lib");
    AssetDB db;
    asset_db_init(&db, AT_DIR "/cache", NULL);
    int bi = asset_db_add_library(&db, "Embutida", NULL, ASSET_LIB_BUILTIN);
    int lib = asset_db_add_library(&db, "Usuário", AT_DIR "/lib", ASSET_LIB_USER);
    asset_db_index(&db);
    CHECK(bi == 0 && db.entry_count >= 20 && !asset_library_writable(&db, bi), "biblioteca embutida (%d assets)", db.entry_count);
    char err[256] = "";
    // Object asset: the built-in cube dropped at a point
    Scene s;
    scene_init_empty(&s);
    int cube = at_find_name(&db, "Cube");
    AssetApplyCtx c = { 0 };
    c.scene = &s;
    c.target = ASSET_TARGET_SCENE;
    c.object = c.slot = -1;
    c.has_location = true;
    c.location[0] = 3;
    c.location[1] = 2;
    c.location[2] = 1;
    AssetApplyResult r;
    CHECK(cube >= 0 && asset_apply(&db, cube, &c, &r, err, sizeof err) && r.objects_added == 1 && s.object_count == 1,
          "cubo aplicado (%s)", err);
    if (s.object_count == 1) {
        vec3 lo, hi;
        scene_update_world(&s);
        object_world_bounds(&s, &s.objects[0], &lo, &hi);
        CHECK(fabsf(lo.z - 1.0f) < 1e-4f && fabsf(0.5f * (lo.x + hi.x) - 3) < 1e-4f, "base no ponto (z %.3f)", lo.z);
    }
    // Material: built-in gold on the cube
    int gold = at_find_name(&db, TR("Ouro"));
    c.target = ASSET_TARGET_OBJECT;
    c.object = 0;
    c.has_location = false;
    CHECK(gold >= 0 && asset_apply(&db, gold, &c, &r, err, sizeof err) && r.material >= 0 &&
              object_material(&s.objects[0], 0) == r.material,
          "material no objeto (%s)", err);
    int mats = s.material_count;
    asset_apply(&db, gold, &c, &r, err, sizeof err);
    CHECK(s.material_count == mats, "o mesmo material é reaproveitado (Append Reuse Data)");
    // Capture: an object with a material using an image file
    at_png(AT_DIR "/brick.png", 8, 8, 200, 50, 20);
    int mi = scene_add_material(&s, "Tijolo");
    NodeTree* t = s.materials[mi].tree;
    int img = nodetree_add_node(t, NODE_TEX_IMAGE, -300, 0);
    snprintf(t->nodes[img].image, sizeof t->nodes[img].image, "%s", AT_DIR "/brick.png");
    object_set_material(&s.objects[0], mi);
    s.objects[0].selected = true;
    snprintf(s.objects[0].name, sizeof s.objects[0].name, "Bloco");
    int e = asset_capture_objects(&db, lib, &s, NULL, NULL, "Props", err, sizeof err);
    CHECK(e >= 0 && !strcmp(asset_str(&db, db.entries[e].name), "Bloco"), "capturar objeto (%s)", err);
    if (e >= 0) {
        CHECK(asset_file_count(&db, &db.entries[e]) == 2 && !strcmp(asset_file_name(&db, &db.entries[e], 1), "tex/brick.png"),
              "a imagem vai junto");
        AssetId deps[4];
        int nd = asset_entry_dependencies(&db, &db.entries[e], deps, 4);
        int di = nd == 1 ? asset_db_find(&db, deps[0]) : -1;
        CHECK(di >= 0 && db.entries[di].type == asset_type_find(ASSET_TYPE_IMAGE), "asset de imagem como dependência");
        CHECK(asset_entry_meta(&db, &db.entries[e], "triangles") && !strcmp(asset_entry_meta(&db, &db.entries[e], "triangles"), "12"),
              "metadado de triângulos");
        // Apply into an empty scene
        Scene s2;
        scene_init_empty(&s2);
        AssetApplyCtx c2 = { 0 };
        c2.scene = &s2;
        c2.object = c2.slot = -1;
        CHECK(asset_apply(&db, e, &c2, &r, err, sizeof err) && s2.object_count == 1, "aplicar o capturado (%s)", err);
        int m2 = s2.object_count ? object_material(&s2.objects[0], 0) : -1;
        const char* ip = "";
        for (int k = 0; m2 >= 0 && k < s2.materials[m2].tree->node_count; k++)
            if (s2.materials[m2].tree->nodes[k].image[0]) ip = s2.materials[m2].tree->nodes[k].image;
        CHECK(ip[0] && tl_file_stat(ip, NULL, NULL, NULL) && strstr(ip, "/files/"), "imagem extraída no cache (%s)", ip);
        scene_clear(&s2);
    }
    // Material capture and apply into another scene on an object
    int me = asset_capture_material(&db, lib, &s, mi, "Mats", err, sizeof err);
    CHECK(me >= 0, "capturar material (%s)", err);
    Scene s3;
    scene_init_empty(&s3);
    int o3 = scene_add_primitive(&s3, PRIM_UV_SPHERE, v3(0, 0, 0));
    AssetApplyCtx c3 = { 0 };
    c3.scene = &s3;
    c3.target = ASSET_TARGET_SLOT;
    c3.object = o3;
    c3.slot = 2;
    CHECK(me >= 0 && asset_apply(&db, me, &c3, &r, err, sizeof err) && s3.objects[o3].slot_count == 3 &&
              s3.objects[o3].mat_slots[2] == r.material && !strcmp(s3.materials[r.material].name, "Tijolo"),
          "material num slot (%s)", err);
    // Image asset into the Shader Editor and onto an object
    int ie = asset_capture_image(&db, lib, AT_DIR "/brick.png", "Tex", err, sizeof err);
    CHECK(ie >= 0, "capturar imagem (%s)", err);
    int ma = scene_add_material(&s3, "Vazio");
    c3.target = ASSET_TARGET_NODES;
    c3.nodes = s3.materials[ma].tree;
    c3.node_pos[0] = 10;
    int before_nodes = c3.nodes->node_count;
    CHECK(ie >= 0 && asset_apply(&db, ie, &c3, &r, err, sizeof err) && c3.nodes->node_count == before_nodes + 1 &&
              c3.nodes->nodes[before_nodes].type == NODE_TEX_IMAGE,
          "imagem vira node Textura de imagem (%s)", err);
    int o4 = scene_add_primitive(&s3, PRIM_CUBE, v3(0, 0, 0));
    c3.target = ASSET_TARGET_OBJECT;
    c3.object = o4;
    c3.nodes = NULL;
    CHECK(ie >= 0 && asset_apply(&db, ie, &c3, &r, err, sizeof err) && r.material >= 0, "imagem no objeto: material novo");
    if (r.material >= 0) {
        const NodeTree* tt = s3.materials[r.material].tree;
        int p = nodetree_surface_principled(tt);
        CHECK(p >= 0 && nodetree_input_link(tt, p, 0) >= 0, "ligada à Cor base");
    }
    // Pose and action
    int arm = scene_add_armature(&s3, v3(0, 0, 0));
    Armature* a = object_armature(&s3, &s3.objects[arm]);
    if (a && a->bone_count) {
        a->bones[0].loc = v3(0.5f, 0, 0);
        int pe = asset_capture_pose(&db, lib, &s3, arm, "Pose A", "Poses", err, sizeof err);
        CHECK(pe >= 0, "capturar pose (%s)", err);
        a->bones[0].loc = v3(0, 0, 0);
        c3.object = arm;
        CHECK(pe >= 0 && asset_apply(&db, pe, &c3, &r, err, sizeof err) && fabsf(a->bones[0].loc.x - 0.5f) < 1e-5f,
              "aplicar pose (%s)", err);
        int ai = scene_add_action(&s3, "Andar");
        int ae = asset_capture_action(&db, lib, &s3, ai, false, "Anim", err, sizeof err);
        CHECK(ae >= 0 && db.entries[ae].type == asset_type_find(ASSET_TYPE_ACTION), "capturar action");
        CHECK(ae >= 0 && asset_apply(&db, ae, &c3, &r, err, sizeof err) && s3.objects[arm].layer_action[0] == r.action,
              "aplicar action (%s)", err);
    }
    // Model: an OBJ with its .mtl and texture, imported into the pack and applied
    tl_make_dirs(AT_DIR "/src");
    const char* objt = "mtllib tri.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nusemtl M\nf 1/1 2/2 3/3\n";
    const char* mtl = "newmtl M\nKd 1 0 0\nmap_Kd tri.png\n";
    at_write(AT_DIR "/src/tri.obj", objt, strlen(objt));
    at_write(AT_DIR "/src/tri.mtl", mtl, strlen(mtl));
    at_png(AT_DIR "/src/tri.png", 4, 4, 10, 200, 10);
    const char* paths[1] = { AT_DIR "/src" };
    CHECK(asset_import_paths(&db, lib, paths, 1, "", err, sizeof err) == 2, "importar pasta (obj + png)");
    int te = at_find_name(&db, "tri");
    while (te >= 0 && db.entries[te].type != asset_type_find(ASSET_TYPE_MODEL)) te = -1; // the .obj one
    for (int i = 0; i < db.entry_count && te < 0; i++)
        if (!strcmp(asset_str(&db, db.entries[i].name), "tri") && db.entries[i].type == asset_type_find(ASSET_TYPE_MODEL)) te = i;
    CHECK(te >= 0 && asset_file_count(&db, &db.entries[te]) == 3, "obj com .mtl e textura (%d)",
          te >= 0 ? asset_file_count(&db, &db.entries[te]) : -1);
    Scene s4;
    scene_init_empty(&s4);
    AssetApplyCtx c4 = { 0 };
    c4.scene = &s4;
    c4.object = c4.slot = -1;
    c4.has_location = true;
    c4.location[2] = 5;
    CHECK(te >= 0 && asset_apply(&db, te, &c4, &r, err, sizeof err) && r.objects_added == 1, "modelo importado (%s)", err);
    if (s4.object_count) {
        int m4 = object_material(&s4.objects[0], 0);
        CHECK(m4 >= 0, "material do .mtl");
    }
    // HDRI: the studio one sets the world color
    int he = at_find_name(&db, TR("Estúdio suave"));
    float wc = s4.render.world_color[0];
    CHECK(he >= 0 && asset_apply(&db, he, &c4, &r, err, sizeof err) && s4.render.world_color[0] != wc, "HDRI no mundo (%s)", err);
    // HDR decoder: the flat file of the built-in library
    if (he >= 0) {
        size_t hn;
        uint8_t* hd = asset_read_file(&db, &db.entries[he], 0, &hn);
        int w = 0, h = 0;
        float* px = hd ? asset_hdr_decode(hd, hn, &w, &h) : NULL;
        CHECK(px && w == 256 && h == 128 && px[0] > 0.1f, "decodifica .hdr (%dx%d)", w, h);
        free(px);
        free(hd);
    }
    scene_clear(&s4);
    scene_clear(&s3);
    scene_clear(&s);
    asset_db_flush(&db, err, sizeof err);
    asset_db_free(&db);
}

// --- Thumbnails ---------------------------------------------------------------------------------------------------------

static bool at_thumb_varies(const uint8_t* rgba) {
    int lo = 255, hi = 0;
    for (int i = 0; i < ASSET_THUMB_SIZE * ASSET_THUMB_SIZE; i++) {
        int v = rgba[i * 4 + 1];
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    return hi - lo > 20;
}

static void test_assets_thumbs(void) {
    printf("\n[assets: miniaturas]\n");
    at_reset_dir();
    tl_make_dirs(AT_DIR "/lib");
    at_png(AT_DIR "/lib/wide.png", 200, 50, 255, 0, 0);
    AssetDB db;
    asset_db_init(&db, AT_DIR "/cache", NULL);
    asset_db_add_library(&db, "Embutida", NULL, ASSET_LIB_BUILTIN);
    int lib = asset_db_add_library(&db, "Usuário", AT_DIR "/lib", ASSET_LIB_USER);
    asset_db_index(&db);
    uint8_t* rgba = malloc(ASSET_THUMB_SIZE * ASSET_THUMB_SIZE * 4);
    char err[160];
    int wide = at_find_name(&db, "wide");
    CHECK(wide >= 0 && asset_thumb_make(&db, wide, 0, rgba, err, sizeof err), "miniatura de imagem (%s)", err);
    // 200 x 50 fit: a quarter as tall as wide, centered, transparent above and below
    const int ctr = (ASSET_THUMB_SIZE / 2) * ASSET_THUMB_SIZE + ASSET_THUMB_SIZE / 2;
    CHECK(rgba[3] == 0 && rgba[ctr * 4 + 3] == 255 && rgba[ctr * 4] > 200,
          "encaixe com margens transparentes");
    CHECK(asset_thumb_store(&db, &db.entries[wide], rgba), "guardar (sidecar do arquivo solto)");
    size_t n;
    uint8_t* png = asset_thumb_png(&db, &db.entries[wide], &n);
    int w = 0, h = 0;
    uint8_t* back = png ? png_decode_rgba(png, n, &w, &h, NULL, 0) : NULL;
    CHECK(back && w == ASSET_THUMB_SIZE && !memcmp(back, rgba, (size_t)w * h * 4), "relida igual");
    free(back);
    free(png);
    // A material rendered (the built-in gold), stored in the cache pack (the built-in library is read-only)
    int gold = at_find_name(&db, TR("Ouro"));
    double t0 = tl_time_seconds();
    bool ok = gold >= 0 && asset_thumb_make(&db, gold, 4, rgba, err, sizeof err);
    double ms = (tl_time_seconds() - t0) * 1e3;
    CHECK(ok && at_thumb_varies(rgba), "material renderizado (%.0f ms; %s)", ms, ok ? "" : err);
    CHECK(gold >= 0 && asset_thumb_store(&db, &db.entries[gold], rgba) && asset_has_thumb(&db, &db.entries[gold]),
          "guardada no cache");
    int cube = at_find_name(&db, "Cube");
    ok = cube >= 0 && asset_thumb_make(&db, cube, 4, rgba, err, sizeof err);
    CHECK(ok && at_thumb_varies(rgba), "objeto renderizado (%s)", ok ? "" : err);
    int hdri = at_find_name(&db, TR("Estúdio suave"));
    CHECK(hdri >= 0 && asset_thumb_make(&db, hdri, 0, rgba, err, sizeof err), "miniatura do HDRI");
    int pose = -1;
    (void)pose;
    asset_db_flush(&db, err, sizeof err);
    asset_db_free(&db);
    // The cache survives: a new db finds the gold thumbnail
    asset_db_init(&db, AT_DIR "/cache", NULL);
    asset_db_add_library(&db, "Embutida", NULL, ASSET_LIB_BUILTIN);
    asset_db_index(&db);
    gold = at_find_name(&db, TR("Ouro"));
    CHECK(gold >= 0 && asset_has_thumb(&db, &db.entries[gold]), "cache de miniaturas entre sessões (ids estáveis)");
    asset_db_free(&db);
    (void)lib;
    free(rgba);
}

static void test_assets_all(void) {
    asset_types_register_builtin();
    test_assets_pack();
    test_assets_index();
    test_assets_types();
    test_assets_thumbs();
    tl_remove_tree(AT_DIR);
}

// --- Bench -------------------------------------------------------------------------------------------------------------

static int bench_assets(int count) {
    asset_types_register_builtin();
    at_reset_dir();
    const char* words[] = { "metal", "madeira", "pedra", "tecido", "plastico", "vidro", "couro", "tijolo", "areia", "grama",
                            "concreto", "ferrugem", "ouro", "prata", "cobre", "marmore" };
    const char* types[] = { ASSET_TYPE_MATERIAL, ASSET_TYPE_IMAGE, ASSET_TYPE_OBJECT, ASSET_TYPE_MODEL };
    double t0 = tl_time_seconds();
    char err[160];
    AssetPack* p = asset_pack_open(AT_DIR "/bench.tlpack", true, err, sizeof err);
    if (!p) {
        printf("erro: %s\n", err);
        return 1;
    }
    uint8_t data[256];
    for (int i = 0; i < count; i++) {
        char name[64], tags[64], cat[64];
        snprintf(name, sizeof name, "%s %s %d", words[i % 16], words[(i / 16) % 16], i);
        snprintf(tags, sizeof tags, "%s,%s", words[(i * 7) % 16], words[(i * 3 + 1) % 16]);
        snprintf(cat, sizeof cat, "Pasta%d/Sub%d", i % 40, (i / 40) % 25);
        AssetHash id = asset_hash128(&i, sizeof i, 99);
        int a = asset_pack_add_asset(p, id, types[i % 4], name);
        asset_pack_set_str(p, a, &p->assets[a].catalog, cat);
        asset_pack_set_str(p, a, &p->assets[a].tags, tags);
        at_fill(data, sizeof data, (uint32_t)(i % 5000)); // 5000 different contents: the rest dedups
        asset_pack_add_file(p, a, "f.bin", data, sizeof data, false);
        char w[16];
        snprintf(w, sizeof w, "%d", 256 << (i % 5));
        asset_pack_set_meta(p, a, "width", w);
    }
    double t_add = tl_time_seconds() - t0;
    t0 = tl_time_seconds();
    asset_pack_commit(p, err, sizeof err);
    double t_commit = tl_time_seconds() - t0;
    PackStats st;
    asset_pack_stats(p, &st);
    asset_pack_close(p);
    t0 = tl_time_seconds();
    AssetDB db;
    asset_db_init(&db, AT_DIR "/cache", NULL);
    p = asset_pack_open(AT_DIR "/bench.tlpack", false, err, sizeof err);
    asset_db_add_pack_library(&db, "Bench", p, ASSET_LIB_CUSTOM);
    double t_open = tl_time_seconds() - t0;
    t0 = tl_time_seconds();
    asset_db_index(&db);
    double t_index = tl_time_seconds() - t0;
    t0 = tl_time_seconds();
    asset_db_sorted(&db, ASSET_SORT_NAME);
    double t_sort = tl_time_seconds() - t0;
    printf("%d assets: adicionar %.0f ms, commit %.0f ms (pacote %.1f MB, %u blocos), abrir %.0f ms, índice %.0f ms, "
           "ordenar %.0f ms\n",
           count, t_add * 1e3, t_commit * 1e3, st.file_size / 1048576.0, st.live_blocks, t_open * 1e3, t_index * 1e3, t_sort * 1e3);
    for (int k = 0; k < ASSET_SORT_COUNT; k++) asset_db_sorted(&db, k);
    db.libs[0].writable = true; // the bench pack was opened read-only: only the index is measured
    db.libs[0].pack->writable = true;
    t0 = tl_time_seconds();
    for (int r = 0; r < 20; r++) asset_rename(&db, r * 997 % count, r & 1 ? "aaa renomeado" : "zzz renomeado", err, sizeof err);
    printf("  renomear (índice no lugar, 4 ordens): %.3f ms por asset%s\n", (tl_time_seconds() - t0) * 1e3 / 20,
           db.index_dirty ? " (índice refeito)" : "");
    int* out = malloc(sizeof(int) * (size_t)count);
    const char* queries[] = { "", "metal", "metal pedra", "Type=Material", "Tag=ouro -prata", "(vidro | couro) 123",
                              "width>=2048 Type=Textura", "Path=Pasta7/Sub3", "\"marmore cobre\"", "Name=...99" };
    for (int k = 0; k < 10; k++) {
        AssetQuery q;
        asset_query_default(&q);
        q.text = queries[k];
        int n = 0;
        double best = 1e9;
        for (int rep = 0; rep < 5; rep++) {
            t0 = tl_time_seconds();
            n = asset_search(&db, &q, out, count, err, sizeof err);
            double dt = tl_time_seconds() - t0;
            if (dt < best) best = dt;
        }
        printf("  busca %-28s %6d resultados  %.2f ms\n", queries[k][0] ? queries[k] : "(vazia)", n, best * 1e3);
    }
    free(out);
    asset_db_free(&db);
    tl_remove_tree(AT_DIR);
    return 0;
}

// A library folder for the app (assets-library <folder> [count]): count packed image assets in folders, each with its
// own thumbnail (a color swatch with a band), plus a few loose PNGs, to try the browser with a big library.
static int assets_library_scene(const char* folder, int count) {
    asset_types_register_builtin();
    tl_make_dirs(folder);
    char path[1100], err[160];
    snprintf(path, sizeof path, "%s/%s", folder, ASSET_PACK_NAME);
    tl_remove_file(path);
    AssetPack* p = asset_pack_open(path, true, err, sizeof err);
    if (!p) {
        printf("erro: %s\n", err);
        return 1;
    }
    const char* words[] = { "metal", "madeira", "pedra", "tecido", "plastico", "vidro", "couro", "tijolo", "areia", "grama",
                            "concreto", "ferrugem", "ouro", "prata", "cobre", "marmore" };
    uint8_t* rgba = malloc(ASSET_THUMB_SIZE * ASSET_THUMB_SIZE * 4);
    double t0 = tl_time_seconds();
    for (int i = 0; i < count; i++) {
        char name[64], cat[64], tags[64];
        snprintf(name, sizeof name, "%s %s %05d", words[i % 16], words[(i / 16) % 16], i);
        snprintf(cat, sizeof cat, "Pasta %02d/Sub %02d", i % 20, (i / 20) % 25);
        snprintf(tags, sizeof tags, "%s,%s", words[(i * 7) % 16], words[(i * 3 + 1) % 16]);
        AssetHash id = asset_hash128(&i, sizeof i, 1234);
        int a = asset_pack_add_asset(p, id, ASSET_TYPE_MATERIAL, name);
        asset_pack_set_str(p, a, &p->assets[a].catalog, cat);
        asset_pack_set_str(p, a, &p->assets[a].tags, tags);
        uint8_t data[64];
        at_fill(data, sizeof data, (uint32_t)i);
        asset_pack_add_file(p, a, "material.tlend", data, sizeof data, false);
        uint32_t c = (uint32_t)i * 2654435761u;
        for (int y = 0; y < ASSET_THUMB_SIZE; y++)
            for (int x = 0; x < ASSET_THUMB_SIZE; x++) {
                uint8_t* o = rgba + ((size_t)y * ASSET_THUMB_SIZE + x) * 4;
                bool band = y > ASSET_THUMB_SIZE * 2 / 3;
                o[0] = band ? 30 : (uint8_t)(c >> 8);
                o[1] = band ? 30 : (uint8_t)(c >> 16);
                o[2] = band ? 30 : (uint8_t)(c >> 24);
                o[3] = 255;
            }
        size_t n;
        uint8_t* png = png_encode(rgba, ASSET_THUMB_SIZE, ASSET_THUMB_SIZE, 4, 8, 90, &n);
        asset_pack_set_thumb(p, a, png, n);
        free(png);
        asset_pack_add_folder(p, cat);
    }
    bool ok = asset_pack_commit(p, err, sizeof err);
    PackStats st;
    asset_pack_stats(p, &st);
    asset_pack_close(p);
    free(rgba);
    tl_make_dirs(folder);
    char sub[1100];
    snprintf(sub, sizeof sub, "%s/Soltos", folder);
    tl_make_dirs(sub);
    for (int i = 0; i < 6; i++) {
        snprintf(path, sizeof path, "%s/Soltos/textura_%d.png", folder, i);
        at_png(path, 64, 64, (uint8_t)(40 * i), (uint8_t)(200 - 30 * i), 120);
    }
    printf("%s: %d assets, %.1f MB, %.1f s (%s)\n", folder, count, st.file_size / 1048576.0, tl_time_seconds() - t0, ok ? "ok" : err);
    return ok ? 0 : 1;
}
