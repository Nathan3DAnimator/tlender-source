// Interface (tlender_tests interface): box selection, workspace tabs and their preferences, the Outliner's operations,
// the pies, area corners (split / join / swap), the editor type menu's columns and the
// Shift+F-keys, the Add Modifier menu's table, Quick Favorites in userpref.ini, the keys added to each editor and the
// reverse translation used by favorites.
#include "app.h"
#include "constraint_stack.h"
#include "icons_raster.h"
#include "modifier_types.h"
#include "hair.h"
#include "physics.h"
#include "type_icons.h"
#include "ui_drag.h"
#include "ui_toolbar_layout.h"
#include "prefs.h"
#include "workspace.h"

// Every visible area of a screen covers the rectangle without overlaps (minus the gaps).
static bool screen_tiles(const Screen* s, float w, float h) {
    float area = 0.0f;
    for (int i = 0; i < SCREEN_MAX_NODES; i++) {
        const ScreenNode* a = &s->n[i];
        if (!a->used || a->split != SPLIT_NONE) continue;
        area += a->w * a->h;
        for (int j = i + 1; j < SCREEN_MAX_NODES; j++) {
            const ScreenNode* b = &s->n[j];
            if (!b->used || b->split != SPLIT_NONE) continue;
            if (a->x < b->x + b->w - 0.5f && b->x < a->x + a->w - 0.5f && a->y < b->y + b->h - 0.5f && b->y < a->y + a->h - 0.5f)
                return false;
        }
    }
    return area <= w * h && area > w * h * 0.97f;
}

static int area_by_editor(const Screen* s, int editor, int skip_id) {
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (s->n[i].used && s->n[i].split == SPLIT_NONE && s->n[i].editor == editor && s->n[i].area_id != skip_id) return i;
    return -1;
}

static void test_area_corners(void) {
    printf("áreas: cantos (dividir, juntar, trocar)\n");
    static Screen s;
    const float W = 1600, H = 900, gap = 4, minsz = 30;
    screen_init_layout(&s, 1000);
    screen_layout(&s, 0, 0, W, H, gap, minsz, -1);
    int view = screen_first_editor(&s, ED_VIEW3D);
    const ScreenNode* v = &s.n[view];
    int corner = -1;
    CHECK(screen_corner_at(&s, v->x + 2, v->y + 2, 9, &corner) == view && corner == 0, "canto superior esquerdo da vista 3D");
    CHECK(screen_corner_at(&s, v->x + v->w - 3, v->y + v->h - 3, 9, &corner) == view && corner == 3, "canto inferior direito");
    CHECK(screen_corner_at(&s, v->x + 8, v->y + 8, 9, NULL) < 0, "fora do quarto de círculo (o botão do editor fica livre)");
    CHECK(screen_corner_at(&s, v->x + v->w * 0.5f, v->y + v->h * 0.5f, 9, NULL) < 0, "meio da área não é canto");

    // Split from the top-left corner dragging right: a vertical border at the mouse, the new area on the corner's side.
    int id = v->area_id;
    float at = v->x + 500;
    int b = screen_split_at(&s, view, SPLIT_COLS, at, 0, gap, minsz, 0);
    screen_layout(&s, 0, 0, W, H, gap, minsz, -1);
    view = screen_find_area(&s, id);
    CHECK(b >= 0 && s.n[b].editor == ED_VIEW3D && s.n[b].x < s.n[view].x, "dividir pelo canto esquerdo: área nova à esquerda");
    CHECK(fabsf(s.n[b].x + s.n[b].w + gap * 0.5f - at) < 1.5f, "a borda fica onde o mouse soltou (%.1f)", s.n[b].x + s.n[b].w);
    CHECK(screen_tiles(&s, W, H), "as áreas continuam cobrindo a janela");
    // Bottom-right corner dragging up: a horizontal border, the new area below.
    int b2 = screen_split_at(&s, view, SPLIT_ROWS, 0, s.n[view].y + 200, gap, minsz, 3);
    screen_layout(&s, 0, 0, W, H, gap, minsz, -1);
    view = screen_find_area(&s, id);
    CHECK(b2 >= 0 && s.n[b2].y > s.n[view].y, "dividir pelo canto inferior: área nova embaixo");
    CHECK(screen_split_at(&s, view, SPLIT_ROWS, 0, s.n[view].y + 5, gap, minsz, 0) < 0, "sem espaço mínimo: não divide");
    int areas = screen_area_count(&s);

    // Join siblings: view grows over b2 (below it).
    CHECK(screen_join_dir(&s, view, b2, gap) == 3, "a área de baixo é vizinha (direção 3)");
    int b2_id = s.n[b2].area_id;
    CHECK(screen_join_areas(&s, view, b2, gap) && screen_area_count(&s) == areas - 1 && screen_find_area(&s, b2_id) < 0,
          "juntar irmãs: a de baixo some");
    screen_layout(&s, 0, 0, W, H, gap, minsz, -1);
    view = screen_find_area(&s, id);
    CHECK(screen_tiles(&s, W, H), "juntar: as áreas cobrem a janela");

    // Not siblings but aligned: (Timeline over (b | view)) ... join the left part b into the timeline? The timeline
    // runs under both, so b (shorter edge) can grow into it only by splitting the timeline (Blender 4.3+).
    int tl = screen_first_editor(&s, ED_TIMELINE), bid = s.n[b].area_id;
    b = screen_find_area(&s, bid);
    CHECK(screen_join_dir(&s, b, tl, gap) == 3, "a linha do tempo fica embaixo da área nova");
    CHECK(screen_join_dir(&s, tl, b, gap) < 0, "a linha do tempo (borda maior) não cresce sobre a área menor");
    int tl_id = s.n[tl].area_id;
    float b_x = s.n[b].x, b_w = s.n[b].w, tl_y = s.n[tl].y, tl_h = s.n[tl].h;
    areas = screen_area_count(&s);
    CHECK(screen_join_areas(&s, b, tl, gap), "juntar com a linha do tempo mais larga");
    screen_layout(&s, 0, 0, W, H, gap, minsz, -1);
    b = screen_find_area(&s, bid);
    tl = screen_find_area(&s, tl_id);
    CHECK(screen_area_count(&s) == areas && tl >= 0 && s.n[tl].editor == ED_TIMELINE,
          "a linha do tempo fica com o resto (mesma contagem de áreas)");
    CHECK(fabsf(s.n[b].x - b_x) < 1.5f && fabsf(s.n[b].w - b_w) < 1.5f && fabsf(s.n[b].y + s.n[b].h - (tl_y + tl_h)) < 1.5f,
          "a área cresce até o fim da linha do tempo, na mesma largura");
    CHECK(s.n[tl].x > s.n[b].x + s.n[b].w - 1.0f && fabsf(s.n[tl].y - tl_y) < 1.5f, "o resto da linha do tempo fica ao lado");
    CHECK(screen_tiles(&s, W, H), "depois de dividir e juntar, as áreas cobrem a janela");
    char text[512];
    static Screen t;
    CHECK(screen_to_text(&s, text, sizeof text) && screen_from_text(&t, text, 3000), "layout novo em texto e lido de volta");

    // A target in the middle of a longer edge leaves two remainders: the second gets a new id, same editor.
    screen_init_empty(&s, 4000);
    int right = screen_split(&s, s.root, SPLIT_COLS);
    int left = screen_find_area(&s, 4001);
    s.n[right].editor = ED_PROPERTIES;
    screen_split(&s, left, SPLIT_ROWS);
    left = screen_find_area(&s, 4001);
    int lb = screen_split(&s, left, SPLIT_ROWS); // left column: three rows, the middle one is `left`
    screen_layout(&s, 0, 0, W, H, gap, minsz, -1);
    (void)lb;
    int mid = -1;
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (s.n[i].used && s.n[i].split == SPLIT_NONE && s.n[i].editor == ED_VIEW3D && s.n[i].y > 10 && s.n[i].y + s.n[i].h < H - 10)
            mid = i;
    right = area_by_editor(&s, ED_PROPERTIES, -1);
    areas = screen_area_count(&s);
    CHECK(mid >= 0 && screen_join_dir(&s, mid, right, gap) == 1, "a área do meio encosta nas Propriedades");
    CHECK(screen_join_areas(&s, mid, right, gap) && screen_area_count(&s) == areas + 1, "juntar no meio: duas sobras");
    screen_layout(&s, 0, 0, W, H, gap, minsz, -1);
    int props = 0;
    for (int i = 0; i < SCREEN_MAX_NODES; i++) props += s.n[i].used && s.n[i].split == SPLIT_NONE && s.n[i].editor == ED_PROPERTIES;
    CHECK(props == 2 && screen_tiles(&s, W, H), "as sobras continuam Propriedades e tudo coberto");

    // Not neighbors: refused, nothing changes.
    screen_init_layout(&s, 5000);
    screen_layout(&s, 0, 0, W, H, gap, minsz, -1);
    int ol = screen_first_editor(&s, ED_OUTLINER);
    tl = screen_first_editor(&s, ED_TIMELINE);
    screen_to_text(&s, text, sizeof text);
    char after[512];
    CHECK(!screen_join_areas(&s, tl, ol, gap) && screen_to_text(&s, after, sizeof after) && strcmp(text, after) == 0,
          "áreas que não encostam não juntam");

    // Ctrl+drag swaps contents (ids go with the editors, so their views follow).
    view = screen_first_editor(&s, ED_VIEW3D);
    int vid = s.n[view].area_id, oid = s.n[ol].area_id;
    CHECK(screen_swap_areas(&s, view, ol) && s.n[view].editor == ED_OUTLINER && s.n[view].area_id == oid &&
              s.n[ol].editor == ED_VIEW3D && s.n[ol].area_id == vid,
          "trocar áreas troca editor e id");
    CHECK(!screen_swap_areas(&s, view, view), "trocar com ela mesma: nada");
}

static void test_editor_menu(void) {
    printf("menu de tipo de editor e Shift+F\n");
    int seen[ED_COUNT] = { 0 };
    for (int g = 0; g < EDG_COUNT; g++) {
        int eds[ED_COUNT];
        int n = editor_group_editors(g, eds, ED_COUNT);
        CHECK(n > 0 && i18n_has(editor_group_name(g)), "coluna %d com editores e título traduzido", g);
        for (int k = 0; k < n; k++) {
            seen[eds[k]]++;
            CHECK(editor_type_group(eds[k]) == g, "grupo do editor %s", editor_type_code(eds[k]));
        }
    }
    bool once = true;
    for (int e = 0; e < ED_COUNT; e++) once &= seen[e] == 1;
    CHECK(once, "todo editor aparece em uma coluna só");
    int eds[ED_COUNT];
    editor_group_editors(EDG_GENERAL, eds, ED_COUNT);
    CHECK(eds[0] == ED_VIEW3D, "Geral começa pelo Viewport 3D, como no Blender");
    editor_group_editors(EDG_DATA, eds, ED_COUNT);
    CHECK(eds[0] == ED_OUTLINER && eds[1] == ED_PROPERTIES, "Dados: Outliner e Propriedades");
    CHECK(editor_type_cycle(ED_IMAGE, ED_IMAGE) == ED_UV && editor_type_cycle(ED_IMAGE, ED_UV) == ED_IMAGE &&
              editor_type_cycle(ED_IMAGE, ED_VIEW3D) == ED_IMAGE,
          "Shift+F10 alterna imagem e UV");
    CHECK(editor_type_cycle(ED_DOPESHEET, ED_DOPESHEET) == ED_TIMELINE && editor_type_cycle(ED_VIEW3D, ED_VIEW3D) == ED_VIEW3D,
          "Shift+F12 alterna Dope Sheet e linha do tempo; Shift+F5 fica na vista 3D");
    CHECK(editor_type_from_code("OUTLINER") == ED_OUTLINER && editor_type_from_code("NADA") < 0, "editor pelo código");
    // The new keys: Blender's defaults and no conflicts.
    Keymap km;
    keymap_default(&km);
    static const int added[] = { KM_QUICK_FAVORITES, KM_SEARCH_MENU, KM_AREA_TYPE_VIEW3D, KM_AREA_TYPE_SHADER,
                                 KM_AREA_TYPE_GRAPH,  KM_AREA_TYPE_PROPERTIES, KM_AREA_TYPE_OUTLINER, KM_AREA_TYPE_IMAGE,
                                 KM_AREA_TYPE_DOPESHEET, KM_TOOLBAR, KM_OUTLINER_HIDE, KM_OUTLINER_UNHIDE,
                                 KM_OUTLINER_SHOW_ACTIVE, KM_OUTLINER_SHOW_ALL, KM_PROPS_TAB_NEXT, KM_PROPS_TAB_PREV };
    bool free_of_conflicts = true;
    for (size_t k = 0; k < sizeof added / sizeof added[0]; k++)
        for (int slot = 0; slot < KM_SLOTS; slot++) free_of_conflicts &= keymap_conflict(&km, (KmAction)added[k], slot, NULL) < 0;
    CHECK(free_of_conflicts, "atalhos novos sem conflito");
    CHECK(km.chord[KM_QUICK_FAVORITES][0].key == ImGuiKey_Q && km.chord[KM_SEARCH_MENU][0].key == ImGuiKey_F3 &&
              km.chord[KM_AREA_TYPE_VIEW3D][0].key == ImGuiKey_F5 && km.chord[KM_AREA_TYPE_VIEW3D][0].mods == KM_MOD_SHIFT &&
              km.chord[KM_PROPS_TAB_NEXT][0].key == ImGuiKey_Tab && km.chord[KM_PROPS_TAB_NEXT][0].mods == KM_MOD_CTRL,
          "Q, F3, Shift+F5 e Ctrl+Tab como no Blender");
    CHECK(keymap_action_context(KM_PROPS_TAB_NEXT) == KMC_PROPERTIES &&
              !keymap_contexts_overlap(KMC_PROPERTIES, KMC_VIEW3D) && keymap_contexts_overlap(KMC_PROPERTIES, KMC_WINDOW),
          "Ctrl+Tab das Propriedades não briga com o Ctrl+Tab da vista 3D");
}

static void test_modifier_table(void) {
    printf("menu Adicionar modificador\n");
    int total = 0;
    for (int g = 0; g < MODG_COUNT; g++) {
        int types[MOD_TYPE_COUNT];
        int n = modifier_group_types(g, types, MOD_TYPE_COUNT);
        total += n;
        CHECK(i18n_has(modifier_group_name(g)) || i18n_language() == LANG_PT_BR, "grupo %d com nome", g);
        for (int k = 0; k < n; k++) CHECK(modifier_type_info(types[k])->group == g, "tipo no grupo certo");
    }
    CHECK(total == MOD_TYPE_COUNT, "todo tipo em um grupo (%d de %d)", total, MOD_TYPE_COUNT);
    bool complete = true;
    for (int t = 0; t < MOD_TYPE_COUNT; t++) {
        const ModifierTypeInfo* m = modifier_type_info(t);
        complete &= m && m->id && m->label && m->tip && m->icon > ICON_NONE && m->group >= 0 && m->group < MODG_COUNT;
    }
    CHECK(complete && modifier_type_info(MOD_TYPE_COUNT) == NULL, "tabela completa");
    CHECK(modifier_type_info(MOD_ARMATURE)->group == MODG_DEFORM && modifier_type_info(MOD_MESH_SEQUENCE_CACHE)->group == MODG_EDIT,
          "Armature em Deformar e Mesh Sequence Cache em Editar, como no Blender");
    Object o;
    memset(&o, 0, sizeof o);
    o.type = OBJ_MESH;
    CHECK(modifier_type_allowed(MOD_ARMATURE, &o) && !modifier_present(MOD_ARMATURE, &o), "malha sem modificador");
    o.deform_modifier = true;
    o.cache_modifier = true;
    CHECK(modifier_present(MOD_ARMATURE, &o) && modifier_present(MOD_MESH_SEQUENCE_CACHE, &o), "modificadores presentes");
    o.type = OBJ_CAMERA;
    CHECK(!modifier_type_allowed(MOD_ARMATURE, &o), "câmera não tem modificadores");
}

static void test_favorites_prefs(void) {
    printf("favoritos rápidos (userpref.ini)\n");
    static Prefs a, b;
    prefs_default(&a);
    CHECK(a.favorite_count == 0, "sem favoritos por padrão");
    CHECK(prefs_favorite_add(&a, "VIEW_3D:objectmode", 'a', "GRAB"), "ação");
    CHECK(prefs_favorite_add(&a, "VIEW_3D:objectmode", 'i', "add|Malha|Cubo"), "item de menu (com caminho)");
    CHECK(prefs_favorite_add(&a, "VIEW_3D:objectmode", 'm', "uv"), "menu inteiro");
    CHECK(prefs_favorite_add(&a, "VIEW_3D:mesh_edit", 'i', "snap|Seleção para o cursor (manter deslocamento)"),
          "outro modo, item com espaços e parênteses");
    CHECK(prefs_favorite_add(&a, "OUTLINER", 'a', "OUTLINER_HIDE"), "outro editor");
    CHECK(!prefs_favorite_add(&a, "VIEW_3D:objectmode", 'a', "GRAB"), "repetido recusado");
    CHECK(!prefs_favorite_add(&a, "VIEW 3D", 'a', "GRAB") && !prefs_favorite_add(&a, "VIEW_3D", 'x', "GRAB") &&
              !prefs_favorite_add(&a, "VIEW_3D", 'a', ""),
          "espaço com espaço, tipo ou dado inválidos recusados");
    CHECK(prefs_favorite_find(&a, "VIEW_3D:objectmode", 'm', "uv") == 2, "achar");
    // Moving stays within the space: the Outliner's entry doesn't count as a neighbor.
    CHECK(prefs_favorite_move(&a, 2, -1) && strcmp(a.favorites[1].data, "uv") == 0 && strcmp(a.favorites[2].data, "add|Malha|Cubo") == 0,
          "subir troca com o anterior do mesmo editor");
    CHECK(!prefs_favorite_move(&a, 0, -1), "o primeiro não sobe");
    CHECK(!prefs_favorite_move(&a, 3, 1), "o último do modo de edição não desce para o Outliner");
    const char* path = "test_userpref_favorites.ini";
    CHECK(prefs_save(&a, path), "salvar");
    prefs_default(&b);
    CHECK(prefs_load(&b, path) && b.favorite_count == a.favorite_count, "abrir: %d favoritos", b.favorite_count);
    bool same = true;
    for (int i = 0; i < a.favorite_count && i < b.favorite_count; i++)
        same &= strcmp(a.favorites[i].space, b.favorites[i].space) == 0 && a.favorites[i].kind == b.favorites[i].kind &&
                strcmp(a.favorites[i].data, b.favorites[i].data) == 0;
    CHECK(same, "favoritos lidos de volta na mesma ordem");
    CHECK(prefs_favorite_remove(&b, 0) && b.favorite_count == a.favorite_count - 1 && !prefs_favorite_remove(&b, 99), "remover");
    FILE* f = tl_fopen(path, "wb");
    fprintf(f, "favorite = VIEW_3D:objectmode a SCALE\nfavorite = semtipo\nfavorite = X q nada\nfavorite = OUTLINER i  \n");
    fclose(f);
    prefs_default(&b);
    CHECK(prefs_load(&b, path) && b.favorite_count == 1 && strcmp(b.favorites[0].data, "SCALE") == 0, "linhas inválidas ignoradas");
    tl_remove_file(path);
    for (int i = 0; i < PREFS_FAVORITES + 4; i++) {
        char d[16];
        snprintf(d, sizeof d, "X%d", i);
        prefs_favorite_add(&b, "IMAGE", 'a', d);
    }
    CHECK(b.favorite_count == PREFS_FAVORITES, "no máximo %d favoritos", PREFS_FAVORITES);
}


// The number-drag cursor lock (ui_input.c) and the corner zones at a crossing of areas (ui_screen.c).
static void test_drag_rules(void) {
    printf("arraste: cursor preso só nos campos numéricos, cantos na interseção das áreas\n");
    NumberDragProbe num = { .active = true, .from_mouse = true, .uses_left_right = true, .mouse_down = true,
                            .drag_dist_sq = 100.0f, .drag_threshold = 10.0f };
    CHECK(ui_number_drag_locks(&num), "campo numérico arrastado: o cursor fica preso");
    NumberDragProbe p = num;
    p.drag_dist_sq = 4.0f;
    CHECK(!ui_number_drag_locks(&p), "antes de andar meio limiar: livre (um clique digita o valor)");
    p = num;
    p.uses_all_keys = true; // what ImGui does for a click on a window's empty space (node canvas, AnimGraph...)
    CHECK(!ui_number_drag_locks(&p), "clique no vazio de uma janela (todas as teclas): livre — o node não treme");
    p = num;
    p.window_move = true;
    CHECK(!ui_number_drag_locks(&p), "id de mover a janela: livre");
    p = num;
    p.text_input = true;
    CHECK(!ui_number_drag_locks(&p), "digitando no campo: livre");
    p = num;
    p.uses_left_right = false; // a plain button / InvisibleButton (node, socket, corner, Color Ramp band)
    CHECK(!ui_number_drag_locks(&p), "botão invisível (node, socket, faixa da rampa): livre");
    p = num;
    p.from_mouse = false;
    CHECK(!ui_number_drag_locks(&p), "ativado pelo teclado: livre");
    p = num;
    p.mouse_down = false;
    CHECK(!ui_number_drag_locks(&p), "botão solto: livre");

    // Four areas meeting at a point: each corner zone belongs to the area that holds the point, the nearest corner.
    static Screen s;
    const float W = 1600, H = 900, gap = 4, minsz = 30;
    screen_init_layout(&s, 3000);
    screen_layout(&s, 0, 0, W, H, gap, minsz, -1);
    int view = screen_first_editor(&s, ED_VIEW3D);
    int b = screen_split_at(&s, view, SPLIT_COLS, s.n[view].x + s.n[view].w * 0.5f, 0, gap, minsz, 0);
    screen_layout(&s, 0, 0, W, H, gap, minsz, -1);
    CHECK(b >= 0, "dividir a vista em duas colunas");
    const ScreenNode* l = &s.n[b];
    const ScreenNode* r = &s.n[view];
    float r0 = ui_corner_zone_radius(1.0f);
    CHECK(r0 >= 12.0f && r0 <= 20.0f, "raio do canto perto do do Blender (%.0f px)", r0);
    int c = -1;
    float jx = l->x + l->w, jy = l->y + l->h; // the junction under the two columns (the gap starts here)
    CHECK(screen_corner_at(&s, jx - 3, jy - 3, r0, &c) == b && c == 3, "interseção: canto inferior direito da esquerda");
    CHECK(screen_corner_at(&s, r->x + 3, r->y + r->h - 3, r0, &c) == view && c == 2,
          "interseção: canto inferior esquerdo da direita");
    CHECK(screen_corner_at(&s, jx + gap * 0.5f, jy - 3, r0, NULL) < 0, "na fresta: nenhum canto (é a borda)");
    int below = screen_area_at(&s, jx - 3, jy + gap + 3);
    CHECK(below >= 0 && below != b && screen_corner_at(&s, jx - 3, jy + gap + 3, r0, NULL) < 0,
          "junção em T: a área de baixo (que passa sob as duas) não tem canto ali");
    CHECK(screen_corner_at(&s, l->x + 9, l->y + 9, r0, &c) == b && c == 0, "dentro do raio maior (9, 9)");
    CHECK(screen_corner_at(&s, l->x + 17, l->y + 8, r0, NULL) < 0, "o botão do editor (17, 8) fica livre");
    // A small area where two zones overlap: the nearest corner.
    ScreenNode* tiny = &s.n[b];
    float sw = tiny->w, sh = tiny->h;
    tiny->w = 20.0f;
    tiny->h = 20.0f;
    CHECK(screen_corner_at(&s, tiny->x + 6, tiny->y + 13, 30.0f, &c) == b && c == 2, "área pequena: o canto mais perto");
    tiny->w = sw;
    tiny->h = sh;
}
static void test_i18n_reverse(void) {
    printf("tradução reversa (favoritos guardam o msgid)\n");
    int lang = i18n_language();
    i18n_set_language(LANG_EN);
    const char* en = tr("Encaixar");
    CHECK(strcmp(i18n_msgid(en), "Encaixar") == 0, "inglês -> msgid (%s)", en);
    CHECK(strcmp(i18n_msgid("Texto que não existe"), "Texto que não existe") == 0, "sem tradução: o próprio texto");
    i18n_set_language(LANG_ES);
    CHECK(strcmp(i18n_msgid(tr("Favoritos rápidos")), "Favoritos rápidos") == 0, "espanhol -> msgid");
    i18n_set_language(LANG_PT_BR);
    CHECK(strcmp(i18n_msgid("Cubo"), "Cubo") == 0, "português: o próprio texto");
    i18n_set_language(lang);
}

// --- The icons of the Add menu and of the constraint types (type_icons.c) -----------------------------------------------

static int ti_raster(IconId id, int px) {
    static uint8_t buf[64 * 64];
    return icon_rasterize(id, px, buf, px);
}

static void test_type_icons(void) {
    printf("ícones das primitivas, curvas, luzes, hair, campos de força e restrições\n");
    IconId seen[64];
    int nseen = 0, bad = 0, dup = 0;
    // every type the Add menu creates has its own icon, drawn (not empty, not a filled square) at 16 and 32 px
    for (int i = 0; i < 6; i++) {
        int count = i == 0 ? PRIM_COUNT : i == 1 ? CURVE_PRIM_COUNT : i == 2 ? 4 : i == 3 ? HAIR_PRESET_COUNT : i == 4 ? 9 : 0;
        static const int fields[9] = { FIELD_FORCE, FIELD_WIND, FIELD_VORTEX, FIELD_MAGNET, FIELD_HARMONIC, FIELD_CHARGE,
                                       FIELD_LENNARDJ, FIELD_TURBULENCE, FIELD_DRAG };
        for (int k = 0; k < count; k++) {
            IconId id = i == 0 ? icon_mesh_primitive(k) : i == 1 ? icon_curve_primitive(k) : i == 2 ? icon_light_type(k)
                        : i == 3 ? icon_hair_preset(k) : icon_force_field(fields[k]);
            int f16 = ti_raster(id, 16), f32 = ti_raster(id, 32);
            if (id <= ICON_NONE || id >= ICON_COUNT || f16 < 12 || f16 > 16 * 16 - 8 || f32 < 40) bad++;
            for (int j = 0; j < nseen; j++) dup += seen[j] == id;
            if (nseen < 64) seen[nseen++] = id;
        }
    }
    CHECK(bad == 0, "toda primitiva / curva / luz / hair / campo tem um ícone desenhado (%d sem)", bad);
    CHECK(dup == 0, "um ícone diferente por tipo do menu Adicionar (%d repetidos)", dup);
    CHECK(icon_mesh_primitive(PRIM_CUBE) == ICON_PRIM_CUBE && icon_mesh_primitive(PRIM_COUNT) == ICON_MESH &&
              icon_light_type(LIGHT_SPOT) == ICON_LIGHT_SPOT && icon_curve_primitive(CURVE_PRIM_PATH) == ICON_CURVE_PATH,
          "tabela: Cubo, Holofote, Caminho; fora da faixa: o genérico");
    // the constraint types: each has one (Damped Track shares Track To's, as in Blender); no generic one left
    int con_bad = 0, generic = 0;
    for (int t = CON_NONE + 1; t < CON_COUNT; t++) {
        IconId id = icon_constraint(t);
        generic += id == ICON_CONSTRAINT;
        con_bad += ti_raster(id, 16) < 12;
    }
    CHECK(con_bad == 0 && generic == 0, "cada tipo de restrição tem o seu ícone (%d vazios, %d genéricos)", con_bad, generic);
    // the new icons are distinct drawings (no two programs give the same bitmap)
    static uint8_t a[24 * 24], b[24 * 24];
    int same = 0;
    for (int i = ICON_PRIM_PLANE; i < ICON_COUNT; i++) {
        icon_rasterize((IconId)i, 24, a, 24);
        for (int j = ICON_PRIM_PLANE; j < i; j++) {
            icon_rasterize((IconId)j, 24, b, 24);
            if (memcmp(a, b, sizeof a) == 0) {
                same++;
                printf("  ícones iguais: %d e %d\n", i, j);
            }
        }
    }
    CHECK(same == 0, "os ícones novos são desenhos diferentes (%d iguais)", same);
    // the Outliner: lights by type, an empty that is a force field by the field's type
    Object o;
    memset(&o, 0, sizeof o);
    o.type = OBJ_LIGHT;
    o.light_type = LIGHT_SUN;
    CHECK(icon_object(&o) == ICON_LIGHT_SUN, "Outliner: luz pelo tipo");
    o.type = OBJ_EMPTY;
    CHECK(icon_object(&o) == ICON_EMPTY, "Outliner: empty");
    o.field.type = FIELD_VORTEX;
    CHECK(icon_object(&o) == ICON_FORCE_VORTEX, "Outliner: campo de força pelo tipo");
    o.type = OBJ_MESH;
    CHECK(icon_object(&o) == ICON_MESH, "Outliner: malha");
}

// Writes the icons from first on (16, 24 and 48 px, light on dark and dark on light) into a PNG, to look at them.
static void test_icons_png(const char* path, int first) {
    const int sizes[3] = { 16, 24, 48 }, cell = 52, cols = 8;
    int n = ICON_COUNT - first, rows = (n + cols - 1) / cols;
    int W = cols * (cell * 3 + 8), H = rows * cell * 2;
    uint8_t* img = malloc((size_t)W * H * 4);
    static uint8_t alpha[48 * 48];
    for (int i = 0; i < W * H; i++) {
        int y = i / W;
        uint8_t bg = (y / cell) % 2 ? 196 : 48;
        img[i * 4] = img[i * 4 + 1] = img[i * 4 + 2] = bg;
        img[i * 4 + 3] = 255;
    }
    for (int k = 0; k < n; k++) {
        int cx = (k % cols) * (cell * 3 + 8), cy = (k / cols) * cell * 2;
        for (int band = 0; band < 2; band++)
            for (int s = 0; s < 3; s++) {
                int px = sizes[s];
                icon_rasterize((IconId)(first + k), px, alpha, px);
                for (int y = 0; y < px; y++)
                    for (int x = 0; x < px; x++) {
                        int X = cx + s * cell + 2 + x, Y = cy + band * cell + 2 + y;
                        uint8_t* d = img + ((size_t)Y * W + X) * 4;
                        float al = alpha[y * px + x] / 255.0f, ink = band ? 20.0f : 230.0f;
                        for (int c = 0; c < 3; c++) d[c] = (uint8_t)(d[c] + (ink - d[c]) * al);
                    }
            }
    }
    png_write_rgba(path, img, W, H);
    free(img);
    printf("ícones %d..%d em %s\n", first, ICON_COUNT - 1, path);
}

// --- Tool shelves (ui_toolbar_layout.c) ---------------------------------------------------------------------------------

static void test_toolbar_layout(void) {
    printf("barras de ferramentas: grupos, colunas, rolagem\n");
    TbMetrics m = tb_metrics(1.0f);
    TbLayout L;
    float x, y, line = -1;
    // one column: 2 buttons | 3 buttons, a group before the first and two in a row count once
    tb_layout_begin(&L, m, 1);
    tb_layout_group(&L);
    bool d0 = tb_layout_item(&L, &x, &y, &line);
    CHECK(!d0 && x == 0 && y == 0, "o primeiro botão no topo, sem divisor antes");
    tb_layout_item(&L, &x, &y, &line);
    CHECK(fabsf(y - (m.button + m.gap)) < 1e-4f, "o segundo logo abaixo, com o espaço (%.1f)", y);
    tb_layout_group(&L);
    tb_layout_group(&L);
    bool d2 = tb_layout_item(&L, &x, &y, &line);
    float bottom2 = 2 * m.button + m.gap;
    CHECK(d2 && fabsf(line - (bottom2 + m.group_gap)) < 1e-4f && fabsf(y - (line + m.group_gap)) < 1e-4f,
          "grupo novo: divisor no meio do espaço (%.1f), o botão depois dele (%.1f)", line, y);
    tb_layout_item(&L, &x, &y, &line);
    tb_layout_item(&L, &x, &y, &line);
    tb_layout_group(&L); // nothing after it: no divider at the end
    float w, h;
    tb_layout_size(&L, &w, &h);
    CHECK(L.dividers == 1 && fabsf(h - (y + m.button)) < 1e-4f && fabsf(w - m.button) < 1e-4f,
          "um divisor, altura até o último botão (%.1f), largura de um botão", h);
    // two columns (Sculpt): rows of two, a group starts a new row on the left
    tb_layout_begin(&L, m, 2);
    float xs[5], ys[5];
    for (int i = 0; i < 3; i++) tb_layout_item(&L, &xs[i], &ys[i], &line);
    tb_layout_group(&L);
    for (int i = 3; i < 5; i++) tb_layout_item(&L, &xs[i], &ys[i], &line);
    CHECK(xs[0] == 0 && fabsf(xs[1] - (m.button + m.gap)) < 1e-4f && ys[1] == ys[0] && xs[2] == 0 && ys[2] > ys[1],
          "duas colunas: lado a lado, a terceira na linha de baixo");
    CHECK(xs[3] == 0 && ys[3] > ys[2] + m.button && ys[4] == ys[3], "o grupo começa uma linha nova à esquerda");
    tb_layout_size(&L, &w, &h);
    CHECK(fabsf(w - (2 * m.button + m.gap)) < 1e-4f, "largura de duas colunas");
    // scrolling: the panel never passes the view; the offset stays inside the content
    CHECK(tb_view_height(&m, 300, 500) == 300, "cabe: a altura do conteúdo");
    CHECK(tb_view_height(&m, 900, 500) == 500, "não cabe: a altura da vista (rola)");
    CHECK(tb_view_height(&m, 900, 5) == m.button, "vista minúscula: pelo menos um botão");
    CHECK(tb_scroll_clamp(-20, 900, 500) == 0 && tb_scroll_clamp(1000, 900, 500) == 400 && tb_scroll_clamp(50, 300, 500) == 0,
          "rolagem presa entre 0 e conteúdo - vista");
    CHECK(fabsf(tb_next_shelf_x(&m, 10, 38) - (48 + m.shelf_gap)) < 1e-4f, "a barra seguinte depois do espaço entre barras");
    TbMetrics m2 = tb_metrics(2.0f);
    CHECK(fabsf(m2.button - 2 * m.button) < 1e-4f && fabsf(m2.group_gap - 2 * m.group_gap) < 1e-4f, "escala 2x: tudo dobra");
}

// --- The categories of a shelf side by side (ui_toolbar_layout.h) and the status bar's modifier keys -----------------------

static bool tbc_same(const TbColumns* a, const TbColumns* b) {
    if (a->ncols != b->ncols) return false;
    for (int c = 0; c < a->ncols; c++) {
        if (a->len[c] != b->len[c]) return false;
        for (int i = 0; i < a->len[c]; i++)
            if (a->g[c][i] != b->g[c][i]) return false;
    }
    return true;
}

static void test_toolbar_columns(void) {
    printf("barras: categorias em colunas, arrastar para o lado, padrão de 3\n");
    TbMetrics m = tb_metrics(1.0f);
    // the Edit Mode bar: Select | Transform | 5 categories
    char keys[7][48] = { "Selecionar", "Transformar", "Extrudar e criar", "Cortar", "Arestas e bordas", "Deformar", "Limpar e juntar" };
    int counts[7] = { 1, 4, 3, 2, 3, 3, 3 };
    TbColumns c;
    CHECK(!tb_columns_from_text(NULL, &m, 1, (const char(*)[48])keys, counts, 7, &c) && c.ncols == 3, "padrão: 3 colunas (%d)", c.ncols);
    int seen = 0, last = -1;
    bool in_order = true;
    for (int a = 0; a < c.ncols; a++)
        for (int b = 0; b < c.len[a]; b++) in_order &= c.g[a][b] == last + 1, last = c.g[a][b], seen++;
    CHECK(seen == 7 && in_order, "as 7 categorias, uma vez cada, na ordem da barra");
    float gx[TB_GROUPS_MAX], gy[TB_GROUPS_MAX], gh[TB_GROUPS_MAX], w, h;
    tb_columns_place(&m, 1, counts, &c, gx, gy, gh, &w, &h);
    float one = 0;
    for (int i = 0; i < 7; i++) one += tb_group_height(&m, 1, counts[i]) + (i ? m.group_gap : 0);
    CHECK(h < one * 0.45f && fabsf(w - (3 * m.button + 2 * tb_column_gap(&m))) < 0.01f, "3 colunas: menos da metade da altura (%.0f de %.0f)", h, one);
    bool apart = true;
    for (int i = 0; i < 7; i++)
        for (int j = i + 1; j < 7; j++)
            if (gx[i] == gx[j]) apart &= gy[i] + gh[i] < gy[j] || gy[j] + gh[j] < gy[i];
    CHECK(apart, "categorias da mesma coluna sem se sobrepor");
    // drag "Cortar" to a new column on the right, then into the first column on top
    char text[512];
    CHECK(tb_columns_move(&c, 3, c.ncols, 0, true) && c.ncols == 4 && c.len[3] == 1 && c.g[3][0] == 3, "arrastar para o lado: coluna nova");
    tb_columns_to_text(&c, (const char(*)[48])keys, text, sizeof text);
    TbColumns back;
    CHECK(tb_columns_from_text(text, &m, 1, (const char(*)[48])keys, counts, 7, &back) && tbc_same(&back, &c),
          "o arranjo salvo volta igual (%s)", text);
    CHECK(tb_columns_move(&c, 3, 0, 0, false) && c.ncols == 3 && c.g[0][0] == 3, "arrastar para o alto da 1ª coluna: a coluna vazia some");
    CHECK(!tb_columns_move(&c, 3, 0, 0, false), "soltar no mesmo lugar: nada muda");
    // a category the text does not know (new) goes after the one before it; unknown keys are ignored
    char keys8[8][48] = { "Selecionar", "Transformar", "Extrudar e criar", "Cortar", "Arestas e bordas", "Deformar", "Limpar e juntar", "Nova" };
    int counts8[8] = { 1, 4, 3, 2, 3, 3, 3, 2 };
    tb_columns_from_text("Selecionar,Transformar;Limpar e juntar;Sumiu,Deformar", &m, 1, (const char(*)[48])keys8, counts8, 8, &back);
    int col = -1, pos = -1;
    CHECK(tb_columns_find(&back, 7, &col, &pos) && col == 1 && pos == 1, "a categoria nova depois da anterior (coluna %d, lugar %d)", col, pos);
    CHECK(tb_columns_find(&back, 2, &col, &pos) && col == 0 && pos == 2, "as não listadas seguem a anterior na ordem da barra");
    tb_columns_from_text("#1", &m, 1, (const char(*)[48])keys, counts, 7, &back);
    CHECK(back.ncols == 1 && back.len[0] == 7, "\"#1\": uma coluna só");
    int empty[7] = { 1, 0, 3, 2, 3, 3, 3 };
    tb_columns_from_text(NULL, &m, 1, (const char(*)[48])keys, empty, 7, &back);
    CHECK(!tb_columns_find(&back, 1, NULL, NULL), "grupo vazio fica de fora");
    // where a drag lands
    tb_columns_from_text(NULL, &m, 1, (const char(*)[48])keys, counts, 7, &c);
    tb_columns_place(&m, 1, counts, &c, gx, gy, gh, &w, &h);
    bool nc = false;
    tb_columns_drop(&m, 1, counts, &c, -10, 10, &col, &pos, &nc);
    CHECK(nc && col == 0, "à esquerda da 1ª coluna: coluna nova no começo");
    tb_columns_drop(&m, 1, counts, &c, w + 10, 10, &col, &pos, &nc);
    CHECK(nc && col == c.ncols, "depois da última: coluna nova no fim");
    float cx = m.button + tb_column_gap(&m) + m.button * 0.5f; // the middle of the 2nd column
    tb_columns_drop(&m, 1, counts, &c, cx, -5, &col, &pos, &nc);
    CHECK(!nc && col == 1 && pos == 0, "no alto da 2ª coluna: antes da primeira categoria dela");
    tb_columns_drop(&m, 1, counts, &c, cx, h + 50, &col, &pos, &nc);
    CHECK(!nc && col == 1 && pos == c.len[1], "embaixo da 2ª coluna: no fim dela");
    tb_columns_drop(&m, 1, counts, &c, m.button + tb_column_gap(&m) * 0.5f, 10, &col, &pos, &nc);
    CHECK(nc && col == 1, "entre a 1ª e a 2ª: coluna nova entre elas");
}

static bool tsm_node(void* u, int a) {
    (void)u;
    int c = keymap_action_context((KmAction)a);
    return c == KMC_NODE || c == KMC_WINDOW;
}
static bool tsm_view(void* u, int a) {
    (void)u;
    int c = keymap_action_context((KmAction)a);
    return c == KMC_WINDOW || c == KMC_VIEW3D || c == KMC_OBJECT;
}

static void test_status_modifiers(void) {
    printf("barra de status: os atalhos de Shift, Ctrl e Alt segurados\n");
    Keymap km;
    keymap_default(&km);
    int acts[64], slots[64];
    int n = keymap_modifier_actions(&km, KM_MOD_ALT, tsm_node, NULL, acts, slots, 64);
    bool has_swap = false, has_desel = false, only_alt = true, has_add = false;
    for (int i = 0; i < n; i++) {
        has_swap |= acts[i] == KM_NW_SWAP_LINKS;
        has_desel |= acts[i] == KM_NODE_DESELECT_ALL;
        has_add |= acts[i] == KM_NODE_ADD;
        only_alt &= km.chord[acts[i]][slots[i]].mods == KM_MOD_ALT;
    }
    CHECK(n > 3 && has_swap && has_desel && !has_add && only_alt, "Alt nos nodes: Alt+S, Alt+A... (%d), só os de Alt", n);
    n = keymap_modifier_actions(&km, KM_MOD_SHIFT, tsm_node, NULL, acts, slots, 64);
    bool arrange = false;
    for (int i = 0; i < n; i++) arrange |= acts[i] == KM_NODE_ARRANGE_ALL;
    CHECK(arrange, "Shift nos nodes: Shift+O organizar");
    n = keymap_modifier_actions(&km, KM_MOD_ALT, tsm_view, NULL, acts, slots, 64);
    bool order = n > 0;
    for (int i = 1; i < n; i++) {
        int c0 = keymap_action_context((KmAction)acts[i - 1]), c1 = keymap_action_context((KmAction)acts[i]);
        int r0 = c0 == KMC_WINDOW ? 2 : c0 == KMC_VIEW3D ? 1 : 0, r1 = c1 == KMC_WINDOW ? 2 : c1 == KMC_VIEW3D ? 1 : 0;
        order &= r0 <= r1;
    }
    CHECK(order, "Alt na vista 3D: os do modo, depois os da vista, os da janela por último (%d)", n);
    n = keymap_modifier_actions(&km, KM_MOD_CTRL | KM_MOD_SHIFT, NULL, NULL, acts, slots, 64);
    bool dup = false;
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) {
            KmChord a = km.chord[acts[i]][slots[i]], b = km.chord[acts[j]][slots[j]];
            dup |= a.key == b.key && a.mods == b.mods;
        }
    CHECK(n > 0 && !dup, "Ctrl+Shift: cada combinação uma vez (%d)", n);
    CHECK(keymap_modifier_actions(&km, KM_MOD_ALT, tsm_node, NULL, acts, slots, 2) == 2, "respeita o limite");
}

// --- Side panels (N) of the editors (ui_sidebar.c's measures) -------------------------------------------------------------

static void test_side_panel_layout(void) {
    printf("painel lateral (N): alça, largura, arrastar para abrir, abas verticais\n");
    SbMetrics m = sb_metrics(1.0f);
    CHECK(m.handle_w >= 12 && m.handle_h >= 2 * m.handle_w && m.tabs_w >= 18, "a alça fechada e a faixa de abas têm tamanho para o clique");
    CHECK(sb_clamp_width(&m, 50, 1600) == m.min_w, "largura mínima");
    CHECK(fabsf(sb_clamp_width(&m, 5000, 1600) - (1600 * 0.7f - m.tabs_w)) < 1e-3f, "no máximo 70%% da área");
    CHECK(sb_clamp_width(&m, 5000, 100) == m.min_w, "área estreita: ainda a mínima");
    CHECK(sb_clamp_width(&m, 320, 1600) == 320, "largura dentro da faixa fica");
    CHECK(sb_drag_open_width(&m, 1000, 1000 - m.drag_open * 0.5f, 1600) == 0.0f, "arrasto curto não abre (é um clique)");
    float w = sb_drag_open_width(&m, 1000, 600, 1600);
    CHECK(fabsf(w - (400 - m.tabs_w)) < 1e-3f, "arrastar a alça 400 px abre com essa largura (%.0f)", w);
    CHECK(sb_drag_open_width(&m, 1000, -5000, 1600) == sb_clamp_width(&m, 1e9f, 1600), "arrasto longo: a largura máxima");
    CHECK(sb_panel_width(&m, false, 300, 1600) == 0.0f && fabsf(sb_panel_width(&m, true, 300, 1600) - (300 + m.tabs_w)) < 1e-3f,
          "fechado não cobre nada; aberto cobre o conteúdo e as abas");
    float lw[3] = { 30, 60, 45 }, y0[3], y1[3];
    sb_tab_rects(&m, lw, 3, 100, y0, y1);
    CHECK(y0[0] == 100 && y1[0] - y0[0] == 30 + m.tabs_w && y0[1] > y1[0] && y0[2] > y1[1] && y1[1] - y0[1] == 60 + m.tabs_w,
          "abas verticais empilhadas do topo, altura pelo rótulo");
    SbMetrics m2 = sb_metrics(2.0f);
    CHECK(m2.default_w == 2 * m.default_w && m2.handle_h == 2 * m.handle_h, "escala 2x");
    // every 3D view starts with the panel closed (the "+" handle shows), the default tab Item
    View3D v;
    view3d_init(&v);
    CHECK(!v.side.open && v.side.tab == SIDE_ITEM && v.side.width == 0.0f, "vista 3D nova: painel fechado, aba Item");
}

// --- Constraint stacks (constraint_stack.c) -------------------------------------------------------------------------------

static int cs_types(Scene* s, ConOwnerRef o, int* out) {
    int n = con_stack_count(s, o);
    for (int i = 0; i < n; i++) out[i] = con_stack_get(s, o, i)->type;
    return n;
}

static void test_constraint_stack(void) {
    printf("pilhas de restrições: menu agrupado, aplicar, duplicar, mover, copiar para selecionados, colar\n");
    // the Add Constraint menu: every type in exactly one of Blender's columns; objects without the IK ones
    int missing = 0, twice = 0;
    for (int t = CON_NONE + 1; t < CON_COUNT; t++) {
        int found = 0;
        for (int g = 0; g < CONG_COUNT; g++) {
            int types[16];
            int n = constraint_group_types(g, false, types, 16);
            for (int k = 0; k < n; k++) found += types[k] == t;
            if (t == CON_CAMERA_SOLVER) { // objects only: in the objects' menu
                n = constraint_group_types(g, true, types, 16);
                for (int k = 0; k < n; k++) found += types[k] == t;
            }
        }
        missing += found == 0;
        twice += found > 1;
    }
    CHECK(missing == 0 && twice == 0, "menu Adicionar restrição: cada tipo numa coluna (%d faltando, %d repetidos)", missing, twice);
    int ot[16];
    int on = constraint_group_types(CONG_TRACKING, true, ot, 16), ik = 0;
    for (int k = 0; k < on; k++) ik += ot[k] == CON_IK || ot[k] == CON_SPLINE_IK;
    CHECK(on > 0 && ik == 0 && constraint_group_of(CON_CHILD_OF) == CONG_RELATIONSHIP && constraint_group_of(CON_IK) == CONG_TRACKING &&
              constraint_group_of(CON_LIMIT_SCALE) == CONG_TRANSFORM && constraint_group_types(CONG_MOTION_TRACKING, false, ot, 16) == 0,
          "colunas do Blender: Child Of em Relação, IK em Rastreamento, limites em Transformação; objetos sem IK");

    static Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    int hl = armature_add_bone(a, "hand.L", v3(1, 0, 1), v3(1.5f, 0, 1));
    int hr = armature_add_bone(a, "hand.R", v3(-1, 0, 1), v3(-1.5f, 0, 1));
    a->bones[hl].loc = v3(0.2f, 0.1f, 0.3f);
    scene_update_world(&s);
    ConOwnerRef R = { arm, hr };
    int tps[TL_BONE_MAX_CONSTRAINTS];
    // Apply: hand.R copies hand.L's place; applying keeps the bone there with the constraint gone (and the other one on)
    int lim = con_stack_add(&s, R, CON_LIMIT_SCALE);
    int cl = con_stack_add(&s, R, CON_COPY_LOCATION);
    snprintf(con_stack_get(&s, R, cl)->target, sizeof con_stack_get(&s, R, cl)->target, "%s", "hand.L");
    con_stack_get(&s, R, lim)->enabled = false;
    rig_touch(&s);
    scene_update_world(&s);
    armature_update(a);
    vec3 want = v3(a->bones[hl].pose.m[12], a->bones[hl].pose.m[13], a->bones[hl].pose.m[14]);
    vec3 had = v3(a->bones[hr].pose.m[12], a->bones[hr].pose.m[13], a->bones[hr].pose.m[14]);
    CHECK(v3_len(v3_sub(had, want)) < 1e-4f, "Copy Location leva hand.R para hand.L");
    CHECK(con_stack_op(&s, R, cl, CONOP_APPLY, 0) == 1 && con_stack_count(&s, R) == 1, "aplicar tira a restrição da pilha");
    vec3 now = v3(a->bones[hr].pose.m[12], a->bones[hr].pose.m[13], a->bones[hr].pose.m[14]);
    CHECK(v3_len(v3_sub(now, want)) < 1e-4f, "aplicar: o osso fica onde a restrição o punha (%.4f)", v3_len(v3_sub(now, want)));
    CHECK(!con_stack_get(&s, R, 0)->enabled && con_stack_get(&s, R, 0)->type == CON_LIMIT_SCALE,
          "a outra restrição continua, desligada como estava");
    // Duplicate (right after, unique name), Move to first / last / a place, Delete
    int ikp = con_stack_add(&s, R, CON_DAMPED_TRACK);
    CHECK(con_stack_op(&s, R, ikp, CONOP_DUPLICATE, 0) == ikp + 1 && con_stack_count(&s, R) == 3 &&
              strcmp(con_stack_get(&s, R, ikp + 1)->name, con_stack_get(&s, R, ikp)->name) != 0,
          "duplicar: a cópia logo depois, com outro nome (%s)", con_stack_get(&s, R, ikp + 1)->name);
    CHECK(con_stack_op(&s, R, 2, CONOP_MOVE_FIRST, 0) == 0, "mover para o primeiro");
    cs_types(&s, R, tps);
    CHECK(tps[0] == CON_DAMPED_TRACK && tps[1] == CON_LIMIT_SCALE && tps[2] == CON_DAMPED_TRACK, "ordem depois de mover para o primeiro");
    CHECK(con_stack_op(&s, R, 1, CONOP_MOVE_LAST, 0) == 2, "mover para o último");
    cs_types(&s, R, tps);
    CHECK(tps[2] == CON_LIMIT_SCALE, "o Limit Scale no fim");
    CHECK(con_stack_op(&s, R, 2, CONOP_MOVE_TO, 1) == 1 && con_stack_get(&s, R, 1)->type == CON_LIMIT_SCALE,
          "arrastar para o meio (mover para a posição 1)");
    CHECK(con_stack_rename(&s, R, 1, con_stack_get(&s, R, 0)->name) && strcmp(con_stack_get(&s, R, 1)->name, con_stack_get(&s, R, 0)->name) != 0,
          "renomear para um nome em uso dá um nome único (%s)", con_stack_get(&s, R, 1)->name);
    // Copy to Selected: the selected bones of the armature (not the owner)
    for (int i = 0; i < a->bone_count; i++) a->bones[i].select = false;
    a->bones[hl].select = a->bones[0].select = true;
    CHECK(con_stack_op(&s, R, 1, CONOP_COPY_TO_SELECTED, 0) == 2 && a->bones[hl].con_count == 1 && a->bones[0].con_count == 1 &&
              a->bones[hl].cons[0].type == CON_LIMIT_SCALE,
          "copiar para os ossos selecionados");
    // Copy / Paste and Delete
    CHECK(con_stack_op(&s, R, 0, CONOP_COPY, 0) == 1 && con_clipboard_ready(), "copiar para a área de transferência");
    ConOwnerRef L = { arm, hl };
    CHECK(con_stack_op(&s, L, -1, CONOP_PASTE, 0) == 1 && a->bones[hl].cons[1].type == CON_DAMPED_TRACK, "colar no fim de outro osso");
    int before = con_stack_count(&s, R);
    CHECK(con_stack_op(&s, R, 0, CONOP_DELETE, 0) == 1 && con_stack_count(&s, R) == before - 1, "remover");
    CHECK(con_stack_op(&s, R, 9, CONOP_DUPLICATE, 0) == -1, "fora da pilha: nada");
    while (con_stack_count(&s, R) < TL_BONE_MAX_CONSTRAINTS) con_stack_add(&s, R, CON_LIMIT_ROTATION);
    CHECK(con_stack_op(&s, R, 0, CONOP_DUPLICATE, 0) == -1 && con_stack_add(&s, R, CON_IK) == -1, "pilha cheia: não duplica nem adiciona");

    // Object constraints: an empty follows another; applying keeps it there
    int ea = scene_add_empty(&s, v3(2, 3, 4));
    int eb = scene_add_empty(&s, v3(0, 0, 0));
    ConOwnerRef B = { eb, -1 };
    CHECK(con_stack_add(&s, B, CON_IK) == -1, "objeto não aceita IK");
    int oc = con_stack_add(&s, B, CON_COPY_LOCATION);
    snprintf(con_stack_get(&s, B, oc)->target_obj, sizeof con_stack_get(&s, B, oc)->target_obj, "%s", s.objects[ea].name);
    rig_touch(&s);
    scene_update_world(&s);
    vec3 pb = object_world_pos(&s.objects[eb]);
    CHECK(v3_len(v3_sub(pb, v3(2, 3, 4))) < 1e-4f, "Copy Location de objeto");
    CHECK(con_stack_op(&s, B, oc, CONOP_DUPLICATE, 0) == 1 && con_stack_count(&s, B) == 2, "duplicar restrição de objeto");
    CHECK(con_stack_op(&s, B, 1, CONOP_MOVE_FIRST, 0) == 0, "mover restrição de objeto");
    CHECK(con_stack_op(&s, B, 1, CONOP_DELETE, 0) == 1 && con_stack_count(&s, B) == 1, "remover restrição de objeto");
    CHECK(con_stack_op(&s, B, 0, CONOP_APPLY, 0) == 1 && con_stack_count(&s, B) == 0, "aplicar restrição de objeto");
    scene_update_world(&s);
    CHECK(v3_len(v3_sub(object_world_pos(&s.objects[eb]), v3(2, 3, 4))) < 1e-4f && v3_len(v3_sub(s.objects[eb].loc, v3(2, 3, 4))) < 1e-4f,
          "o empty fica onde a restrição o punha, na própria localização");
    // Copy to Selected among objects
    int ec = scene_add_empty(&s, v3(0, 0, 0));
    oc = con_stack_add(&s, B, CON_LIMIT_DISTANCE);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == ec || i == ea;
    CHECK(con_stack_op(&s, B, oc, CONOP_COPY_TO_SELECTED, 0) == 2 && con_stack_count(&s, (ConOwnerRef){ ec, -1 }) == 1 &&
              con_stack_count(&s, (ConOwnerRef){ ea, -1 }) == 1,
          "copiar para os objetos selecionados");
    scene_clear(&s);
}

// A scene for the UI: an armature whose active bone has three constraints (one without its target: the red header) and
// two empties, the second following the first with object constraints.
static int make_constraints_scene(const char* path) {
    static Scene s;
    scene_init_default(&s);
    int arm = scene_add_armature(&s, v3(3, 0, 0));
    snprintf(s.objects[arm].name, sizeof s.objects[arm].name, "Rig");
    Armature* a = object_armature(&s, &s.objects[arm]);
    int t = armature_add_bone(a, "Target", v3(1, 0, 1), v3(1, 0, 1.5f));
    ConOwnerRef o = { arm, 0 };
    int c = con_stack_add(&s, o, CON_DAMPED_TRACK);
    snprintf(con_stack_get(&s, o, c)->target, sizeof con_stack_get(&s, o, c)->target, "%s", a->bones[t].name);
    con_stack_add(&s, o, CON_LIMIT_ROTATION);
    con_stack_add(&s, o, CON_COPY_LOCATION); // no target: red
    a->active = 0;
    a->bones[0].select = true;
    int ea = scene_add_empty(&s, v3(-3, 0, 0));
    int eb = scene_add_empty(&s, v3(-3, 2, 0));
    ConOwnerRef ob = { eb, -1 };
    c = con_stack_add(&s, ob, CON_TRACK_TO);
    snprintf(con_stack_get(&s, ob, c)->target_obj, sizeof con_stack_get(&s, ob, c)->target_obj, "%s", s.objects[ea].name);
    con_stack_add(&s, ob, CON_LIMIT_DISTANCE);
    scene_select_only(&s, arm);
    scene_update_world(&s);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena de restrições gravada em %s\n" : "falhou: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// --- Session A of the interface wave: box selection, workspace tabs, preferences, Outliner, pies ---------------------

static void test_select_box(void) {
    printf("caixa de seleção: qualquer direção, presa à faixa\n");
    float r[4];
    ui_select_box_rect(10, 20, 50, 80, 0, 0, r);
    CHECK(r[0] == 10 && r[1] == 20 && r[2] == 50 && r[3] == 80, "para baixo e para a direita");
    ui_select_box_rect(50, 80, 10, 20, 0, 0, r);
    CHECK(r[0] == 10 && r[1] == 20 && r[2] == 50 && r[3] == 80, "para cima e para a esquerda (a ordem não importa)");
    // the timeline's case: pressed below the ruler, dragged upward into it. The old code gave this box no height.
    ui_select_box_rect(300, 140, 900, 60, 100, 200, r);
    CHECK(r[1] == 100 && r[3] == 140 && r[3] - r[1] > 0, "timeline arrastando para cima: altura %.0f (presa sob a régua)", r[3] - r[1]);
    ui_select_box_rect(300, 120, 900, 260, 100, 200, r);
    CHECK(r[1] == 120 && r[3] == 200, "presa embaixo também");
}

// The 3D view header's Select menu in Object Mode (ui_view3d_menus.c): Select All by Type, Select Active Camera and
// Select Grouped, as Blender's (grouped deselects the rest first; Parent makes the parent active).
static void test_select_menu(void) {
    printf("menu Selecionar da vista 3D: por tipo, câmera ativa, agrupados\n");
    App* app = calloc(1, sizeof *app);
    if (!app) return;
    scene_init_empty(&app->scene);
    app->edit_object = -1;
    Scene* s = &app->scene;
    int root = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    int kid = scene_add_primitive(s, PRIM_UV_SPHERE, v3(2, 0, 0));
    int grandkid = scene_add_empty(s, v3(3, 0, 0));
    int other = scene_add_primitive(s, PRIM_PLANE, v3(-3, 0, 0));
    int cam = scene_add_camera(s, v3(0, -8, 2), v3(1.4f, 0, 0));
    scene_set_parent(s, kid, root, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    scene_set_parent(s, grandkid, kid, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);

    scene_select_only(s, cam);
    CHECK(app_select_by_type(app, OBJ_MESH) == 4 && s->objects[cam].selected && s->objects[other].selected &&
              !s->objects[grandkid].selected,
          "por tipo: as 3 malhas entram na seleção (a câmera continua)");
    s->objects[other].visible = false;
    scene_select_only(s, root);
    s->objects[root].selected = false;
    CHECK(app_select_by_type(app, OBJ_MESH) == 2 && !s->objects[other].selected, "por tipo: um objeto oculto fica de fora");
    s->objects[other].visible = true;
    CHECK(app_select_active_camera(app) == 1 && s->active == cam && s->objects[cam].selected, "câmera ativa: só ela, ativa");

    scene_select_only(s, root);
    CHECK(app_select_grouped(app, SELGROUP_CHILDREN) == 2 && s->objects[kid].selected && s->objects[grandkid].selected &&
              !s->objects[root].selected && s->active == root,
          "agrupados, filhos: a descendência toda, o ativo continua ativo e sai da seleção");
    scene_select_only(s, root);
    CHECK(app_select_grouped(app, SELGROUP_CHILDREN_IMMEDIATE) == 1 && s->objects[kid].selected && !s->objects[grandkid].selected,
          "agrupados, filhos imediatos: só o primeiro nível");
    scene_select_only(s, grandkid);
    CHECK(app_select_grouped(app, SELGROUP_PARENT) == 1 && s->active == kid && s->objects[kid].selected &&
              !s->objects[grandkid].selected,
          "agrupados, pai: o pai selecionado e ativo");
    scene_select_only(s, other);
    CHECK(app_select_grouped(app, SELGROUP_TYPE) == 3 && !s->objects[cam].selected && !s->objects[grandkid].selected,
          "agrupados, tipo: as malhas, com o ativo");
    scene_select_only(s, root);
    CHECK(app_select_grouped(app, SELGROUP_PARENT) == 1 && s->active == root, "agrupados, pai sem pai: nada muda");
    scene_select_only(s, other);
    CHECK(app_select_grouped(app, SELGROUP_COLLECTION) == s->object_count, "agrupados, coleção: todos na mesma coleção");
    app->mode = MODE_EDIT;
    scene_select_only(s, root);
    CHECK(app_select_by_type(app, OBJ_CAMERA) == 1 && !s->objects[cam].selected, "fora do Modo Objeto não mexe nos objetos");
    scene_clear(s);
    free(app);
}

static bool ids_unique(const WorkspaceList* l) {
    for (int a = 0; a < l->count; a++)
        for (int i = 0; i < SCREEN_MAX_NODES; i++) {
            const ScreenNode* n = &l->tabs[a].screen.n[i];
            if (!n->used || n->split != SPLIT_NONE) continue;
            if (n->area_id >= 900000000) return false; // TL_FLOAT_ID_BASE: the floating windows
            for (int b = 0; b < l->count; b++)
                for (int j = 0; j < SCREEN_MAX_NODES; j++) {
                    const ScreenNode* m = &l->tabs[b].screen.n[j];
                    if ((a != b || i != j) && m->used && m->split == SPLIT_NONE && m->area_id == n->area_id) return false;
                }
        }
    return true;
}

static void test_workspace_tabs(void) {
    printf("abas de espaço de trabalho: padrão, adicionar, duplicar, renomear, mover, excluir, texto\n");
    static WorkspaceList l;
    memset(&l, 0, sizeof l);
    workspace_list_default(&l);
    int defaults = 0;
    for (int i = 0; i < workspace_template_count(); i++) defaults += workspace_template(i)->default_tab;
    CHECK(l.count == defaults && l.count >= 9, "abas de fábrica: %d", l.count);
    CHECK(strcmp(l.tabs[0].name, "Layout") == 0 && l.tabs[0].kind == WS_LAYOUT && l.tabs[1].kind == WS_SHADING &&
              workspace_find_kind(&l, WS_TEXTURING) == 9,
          "na ordem do Blender (Layout, Shading..., Texturing na 10ª)");
    { // the 2D Animation tab: right after Animation, a factory tab, a big view over the Dope Sheet
        int an = workspace_find_kind(&l, WS_ANIMATION), a2 = workspace_find_kind(&l, WS_ANIM2D);
        const WorkspaceTemplate* t2 = workspace_template_find(WS_ANIM2D);
        CHECK(t2 && t2->default_tab && strcmp(t2->name, "2D Animation") == 0 && strcmp(t2->code, "ANIMATION_2D") == 0 &&
                  workspace_kind_from_code("ANIMATION_2D") == WS_ANIM2D,
              "aba 2D Animation registrada (código ANIMATION_2D, de fábrica)");
        CHECK(an >= 0 && a2 == an + 1 && strcmp(l.tabs[a2].name, "2D Animation") == 0, "2D Animation logo depois de Animation (%d, %d)",
              an, a2);
        int eds[ED_COUNT] = { 0 };
        const Screen* sc2 = a2 >= 0 ? &l.tabs[a2].screen : NULL;
        for (int n = 0; sc2 && n < SCREEN_MAX_NODES; n++)
            if (sc2->n[n].used && sc2->n[n].split == SPLIT_NONE && sc2->n[n].editor >= 0 && sc2->n[n].editor < ED_COUNT)
                eds[sc2->n[n].editor]++;
        CHECK(eds[ED_VIEW3D] == 1 && eds[ED_DOPESHEET] == 1 && eds[ED_PROPERTIES] == 1 && eds[ED_OUTLINER] == 1 &&
                  eds[ED_TIMELINE] == 1,
              "áreas: vista, Dope Sheet (camadas), Timeline, Outliner e Propriedades");
    }
    CHECK(WS_LIGHTING == 9 && WS_COMPOSITING == 10 && WS_VIDEO == 11 && WS_RIGGING == 12 && WS_SIMULATION == 13 && WS_TRACKING == 14 && WS_ROTO == 15 && WS_COUNT >= 16,
          "ids 9, 10, 11 e 13 reservados para Lighting, Compositing, Video Editing e Simulation (12: Rigging)");
    CHECK(workspace_template_find(WS_LIGHTING) == NULL || workspace_template_find(WS_LIGHTING)->init != NULL,
          "uma aba pronta registrada tem a função das áreas");
    CHECK(workspace_kind_from_code("SCULPT") == WS_SCULPT && workspace_kind_from_code("NADA") == -1 &&
              strcmp(workspace_kind_code(WS_RETOPO), "RETOPO") == 0,
          "códigos dos tipos");
    CHECK(ids_unique(&l), "ids de área únicos entre as abas e abaixo das janelas flutuantes");
    { // every factory tab through its text and back (an area code starting with C or R is not a split)
        int round = 0;
        static WorkspaceTab back;
        for (int i = 0; i < l.count; i++) {
            char txt[PREFS_TAB_LEN];
            round += workspace_to_text(&l.tabs[i], txt, sizeof txt) && workspace_from_text(&back, txt, 900000) &&
                     back.kind == l.tabs[i].kind;
        }
        CHECK(round == l.count, "todas as abas de fábrica voltam do texto (%d de %d)", round, l.count);
    }
    // add: a unique name, at the asked place
    int a = workspace_add(&l, WS_LAYOUT, NULL, 1);
    CHECK(a == 1 && strcmp(l.tabs[1].name, "Layout.001") == 0 && l.tabs[1].kind == WS_LAYOUT && l.tabs[2].kind == WS_SHADING,
          "nova aba do Layout na posição 1: %s", a >= 0 ? l.tabs[a].name : "?");
    int b = workspace_add(&l, WS_LAYOUT, "Layout.001", -1);
    CHECK(b == l.count - 1 && strcmp(l.tabs[b].name, "Layout.002") == 0, "nome pedido em uso vira .002 (%s)", l.tabs[b].name);
    CHECK(workspace_add(&l, WS_COUNT + 3, NULL, -1) == -1, "tipo desconhecido recusado");
    // duplicate: same kind and areas, new ids
    char t0[900], t1[900];
    int sh = workspace_find_kind(&l, WS_SHADING);
    int d = workspace_duplicate(&l, sh);
    CHECK(d == sh + 1 && l.tabs[d].kind == WS_SHADING && strcmp(l.tabs[d].name, "Shading.001") == 0, "duplicar logo depois");
    screen_to_text(&l.tabs[sh].screen, t0, sizeof t0);
    screen_to_text(&l.tabs[d].screen, t1, sizeof t1);
    CHECK(strcmp(t0, t1) == 0, "a cópia tem as mesmas áreas");
    CHECK(ids_unique(&l), "e ids novos");
    // rename
    CHECK(workspace_rename(&l, d, "  Meu Shading  ") && strcmp(l.tabs[d].name, "Meu Shading") == 0, "renomear apara os espaços");
    CHECK(workspace_rename(&l, d, "Layout") && strcmp(l.tabs[d].name, "Layout.003") == 0, "nome de outra aba vira único (%s)", l.tabs[d].name);
    CHECK(workspace_rename(&l, d, "Layout.003") && strcmp(l.tabs[d].name, "Layout.003") == 0, "o próprio nome fica");
    CHECK(!workspace_rename(&l, d, "   ") && strcmp(l.tabs[d].name, "Layout.003") == 0, "nome vazio recusado");
    CHECK(workspace_rename(&l, d, "a|b") && strchr(l.tabs[d].name, '|') == NULL, "'|' (separador do texto) trocado");
    // move: the active tab follows
    int active = d;
    char moved[TL_WORKSPACE_NAME_LEN];
    snprintf(moved, sizeof moved, "%s", l.tabs[d].name);
    CHECK(workspace_move(&l, d, 0, &active) && active == 0 && strcmp(l.tabs[0].name, moved) == 0, "mover para o início (a ativa segue)");
    active = 3;
    char third[TL_WORKSPACE_NAME_LEN];
    snprintf(third, sizeof third, "%s", l.tabs[3].name);
    workspace_move(&l, 0, l.count - 1, &active);
    CHECK(strcmp(l.tabs[l.count - 1].name, moved) == 0 && strcmp(l.tabs[active].name, third) == 0, "mover para o fim: a ativa (outra) segue o seu lugar");
    // remove
    int n0 = l.count;
    active = l.count - 1;
    CHECK(workspace_remove(&l, l.count - 1, &active) && l.count == n0 - 1 && active == l.count - 1, "excluir a ativa: mostra a anterior");
    active = 5;
    snprintf(third, sizeof third, "%s", l.tabs[5].name);
    workspace_remove(&l, 0, &active);
    CHECK(strcmp(l.tabs[active].name, third) == 0, "excluir antes da ativa: ela continua a mesma");
    static WorkspaceList one;
    memset(&one, 0, sizeof one);
    workspace_add(&one, WS_SCULPT, NULL, -1);
    CHECK(!workspace_remove(&one, 0, NULL) && one.count == 1, "a última aba fica");
    // reset: back to the template's areas
    int leaf = 0;
    while (leaf < SCREEN_MAX_NODES && !(l.tabs[0].screen.n[leaf].used && l.tabs[0].screen.n[leaf].split == SPLIT_NONE)) leaf++;
    screen_split(&l.tabs[0].screen, leaf, SPLIT_COLS);
    int before = screen_area_count(&l.tabs[0].screen);
    workspace_reset(&l, 0);
    static Screen ref;
    workspace_template_find(l.tabs[0].kind)->init(&ref, 1);
    CHECK(before == screen_area_count(&ref) + 1 && screen_area_count(&l.tabs[0].screen) == screen_area_count(&ref), "restaurar áreas padrão");
    // text
    static WorkspaceTab w, back;
    w = l.tabs[workspace_find_kind(&l, WS_ANIMATION)];
    snprintf(w.name, sizeof w.name, "Animação 2");
    char text[1000];
    CHECK(workspace_to_text(&w, text, sizeof text) && strncmp(text, "ANIMATION|Animação 2|", 21) == 0, "texto: %.40s...", text);
    CHECK(workspace_from_text(&back, text, 77000) && back.kind == WS_ANIMATION && strcmp(back.name, "Animação 2") == 0 &&
              screen_area_count(&back.screen) == screen_area_count(&w.screen),
          "lido de volta");
    CHECK(!workspace_from_text(&back, "NADA|x|(VIEW_3D)", 1) && !workspace_from_text(&back, "LAYOUT|x", 1) &&
              !workspace_from_text(&back, "LAYOUT||(VIEW_3D)", 1) && !workspace_from_text(&back, "LAYOUT|x|(NADA)", 1),
          "textos inválidos recusados");
    // full: at most TL_MAX_WORKSPACES
    while (workspace_add(&l, WS_UV, NULL, -1) >= 0) {}
    CHECK(l.count == TL_MAX_WORKSPACES && workspace_duplicate(&l, 0) == -1, "no máximo %d abas", TL_MAX_WORKSPACES);
    CHECK(ids_unique(&l), "ids únicos com a lista cheia");
    char u[TL_WORKSPACE_NAME_LEN];
    workspace_unique_name(&l, "UV Editing.004", -1, u, sizeof u);
    CHECK(strncmp(u, "UV Editing.", 11) == 0 && workspace_find_name(&l, u) < 0, "nome único a partir de um com número: %s", u);
}

// The 2D Animation tab out of the File menu: the File menu's items (ui.c) no longer ask for a new 2D file; the splash keeps
// its "New File > 2D Animation" (ui_splash.c). tlender_tests does not link the UI: the sources are read.
static char* read_source(const char* name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/src/%s", TLENDER_SOURCE_DIR, name);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* t = n > 0 ? malloc((size_t)n + 1) : NULL;
    size_t got = t ? fread(t, 1, (size_t)n, f) : 0;
    fclose(f);
    if (t) t[got] = 0;
    return t;
}

static void test_anim2d_out_of_file_menu(void) {
    printf("2D Animation: aba, fora do menu Arquivo, a tela de abertura mantém o seu\n");
    char* ui = read_source("ui.c");
    char* splash = read_source("ui_splash.c");
    const char* fm = ui ? strstr(ui, "static void file_menu_items(App* app) {") : NULL;
    const char* end = fm ? strstr(fm, "\n}") : NULL;
    bool in_file = false;
    for (const char* c = fm; c && end && c < end; c++)
        if (strncmp(c, "PENDING_NEW_2D", 14) == 0 || strncmp(c, "Novo: Animação 2D", 18) == 0) in_file = true;
    CHECK(fm && end && !in_file, "o menu Arquivo não tem mais Novo: Animação 2D");
    CHECK(splash && strstr(splash, "PENDING_NEW_2D") != NULL, "a tela de abertura mantém Novo arquivo > Animação 2D");
    free(ui);
    free(splash);
}

// Saved tabs of an older version (no tabs_rev): they get the 2D Animation tab after Animation and keep theirs.
static void test_workspace_migrate(void) {
    printf("preferências: abas salvas por uma versão antiga ganham a 2D Animation\n");
    static WorkspaceList l;
    memset(&l, 0, sizeof l);
    workspace_add(&l, WS_LAYOUT, "Meu Layout", -1);
    workspace_add(&l, WS_ANIMATION, NULL, -1);
    workspace_add(&l, WS_SCULPT, "Escultura", -1);
    int leaf = 0;
    while (leaf < SCREEN_MAX_NODES && !(l.tabs[2].screen.n[leaf].used && l.tabs[2].screen.n[leaf].split == SPLIT_NONE)) leaf++;
    screen_split(&l.tabs[2].screen, leaf, SPLIT_COLS); // a layout of the user's
    static char texts[3][PREFS_TAB_LEN];
    for (int t = 0; t < 3; t++) workspace_to_text(&l.tabs[t], texts[t], PREFS_TAB_LEN);
    const char* path = "test_userpref_tabs_old.ini";
    FILE* f = tl_fopen(path, "wb");
    CHECK(f != NULL, "arquivo antigo");
    if (!f) return;
    fprintf(f, "[workspaces]\nactive_tab = 2\n");
    for (int t = 0; t < 3; t++) fprintf(f, "tab = %s\n", texts[t]);
    fclose(f);
    static Prefs p, q;
    prefs_default(&p);
    CHECK(prefs_load(&p, path), "abrir o arquivo antigo");
    static WorkspaceTab w;
    CHECK(p.tab_count == 4, "uma aba a mais (%d)", p.tab_count);
    CHECK(p.tab_count == 4 && strcmp(p.tabs[0], texts[0]) == 0 && strcmp(p.tabs[1], texts[1]) == 0 && strcmp(p.tabs[3], texts[2]) == 0,
          "as abas e os layouts do usuário ficam iguais e na ordem");
    CHECK(workspace_from_text(&w, p.tabs[2], 5000) && w.kind == WS_ANIM2D && strcmp(w.name, "2D Animation") == 0,
          "2D Animation logo depois de Animation");
    CHECK(p.tab_active == 3, "a aba ativa continua a mesma (Escultura: %d)", p.tab_active);
    // saved again: the revision goes with it, and a tab removed by the user does not come back
    CHECK(prefs_save(&p, path), "salvar");
    prefs_default(&q);
    CHECK(prefs_load(&q, path) && q.tab_count == 4, "lido de novo sem outra aba (%d)", q.tab_count);
    q.tab_count = 3;
    memmove(q.tabs[2], q.tabs[3], PREFS_TAB_LEN); // the user removed 2D Animation
    q.tab_active = 0;
    CHECK(prefs_save(&q, path), "salvar sem a aba");
    prefs_default(&p);
    CHECK(prefs_load(&p, path) && p.tab_count == 3, "a aba excluída não volta (%d)", p.tab_count);
    // a tab of that kind already there (renamed): nothing added; one named "2D Animation" of another kind keeps its name
    workspace_rename(&l, 2, "2D Animation");
    workspace_add(&l, WS_ANIM2D, "Meu 2D", -1);
    int n = 0, active = 0;
    static char t2[4][PREFS_TAB_LEN];
    for (int t = 0; t < l.count && t < 4; t++) workspace_to_text(&l.tabs[t], t2[n++], PREFS_TAB_LEN);
    CHECK(!workspace_tabs_migrate(&t2[0][0], PREFS_TAB_LEN, &n, 4, &active, 0) && n == 4, "já tem uma 2D Animation: nada muda");
    n = 3;
    CHECK(workspace_tabs_migrate(&t2[0][0], PREFS_TAB_LEN, &n, 4, &active, 0) && n == 4 &&
              workspace_from_text(&w, t2[2], 6000) && w.kind == WS_ANIM2D && strcmp(w.name, "2D Animation.001") == 0,
          "nome em uso por outra aba: a nova ganha .001 (%s)", w.name);
    n = 4;
    CHECK(!workspace_tabs_migrate(&t2[0][0], PREFS_TAB_LEN, &n, 4, &active, 1), "revisão atual: nada muda");
    // the factory tabs (no tab lines): only the shown index moves past the new tab
    n = 0;
    active = 5;
    CHECK(workspace_tabs_migrate(&t2[0][0], PREFS_TAB_LEN, &n, 4, &active, 0) && n == 0 && active == 6,
          "abas de fábrica: a ativa passa da nova (%d)", active);
    tl_remove_file(path);
}

static void test_workspace_prefs(void) {
    printf("preferências: abas, aba ativa, salvar automaticamente, passos de desfazer\n");
    static Prefs a, b;
    prefs_default(&a);
    CHECK(a.tab_count == 0 && a.tab_active == 0 && a.autosave_prefs, "padrão: sem abas (as de fábrica), salvar automaticamente");
    static WorkspaceList l;
    memset(&l, 0, sizeof l);
    workspace_list_default(&l);
    workspace_rename(&l, 2, "Minhas UVs");
    workspace_duplicate(&l, 0);
    for (int t = 0; t < l.count; t++) workspace_to_text(&l.tabs[t], a.tabs[a.tab_count++], PREFS_TAB_LEN);
    a.tab_active = 3;
    a.autosave_prefs = false;
    a.undo_steps = 77;
    a.undo_memory_mb = 512;
    const char* path = "test_userpref_tabs.ini";
    CHECK(prefs_save(&a, path), "salvar");
    prefs_default(&b);
    CHECK(prefs_load(&b, path), "abrir");
    bool same = b.tab_count == a.tab_count;
    for (int t = 0; t < a.tab_count && same; t++) same = strcmp(a.tabs[t], b.tabs[t]) == 0;
    CHECK(same, "as %d abas voltam iguais e na ordem", b.tab_count);
    CHECK(b.tab_active == 3 && !b.autosave_prefs && b.undo_steps == 77 && b.undo_memory_mb == 512,
          "aba ativa, salvar automaticamente e desfazer gravados (antes os passos de desfazer não eram salvos)");
    static WorkspaceTab w;
    CHECK(workspace_from_text(&w, b.tabs[3], 1000) && strcmp(w.name, "Minhas UVs") == 0 && w.kind == WS_UV, "aba renomeada lida");
    // the old format (workspaceN = layout by kind) is still read
    FILE* f = tl_fopen(path, "wb");
    fprintf(f, "[layout]\nworkspace1 = C0.5000(VIEW_3D)(NODE_EDITOR)\nactive_tab = 99\n");
    fclose(f);
    prefs_default(&b);
    CHECK(prefs_load(&b, path) && b.tab_count == 0 && strcmp(b.layout[1], "C0.5000(VIEW_3D)(NODE_EDITOR)") == 0 && b.tab_active == 0,
          "formato antigo lido (sem abas: as de fábrica com esse layout); aba ativa fora do intervalo volta a 0");
    tl_remove_file(path);
    char sp[1024];
    CHECK(prefs_startup_path(sp, sizeof sp) && strstr(sp, "startup.ini") != NULL, "padrão do usuário em startup.ini");
}

static void test_outliner_ops(void) {
    printf("Outliner: duplicar coleção, isolar, aplicar aos filhos, expandir, selecionar, busca\n");
    static Scene s;
    scene_init_empty(&s);
    scene_colls_ensure(&s);
    int A = scene_coll_new(&s, 0, "Personagem");
    int A1 = scene_coll_new(&s, A, "Roupas");
    int B = scene_coll_new(&s, 0, "Cenário");
    int o1 = scene_add_empty(&s, v3(0, 0, 0)), o2 = scene_add_empty(&s, v3(1, 0, 0)), o3 = scene_add_empty(&s, v3(2, 0, 0));
    scene_coll_move_object(&s, o1, A);
    scene_coll_move_object(&s, o2, A1);
    scene_coll_move_object(&s, o3, B);
    s.colls.items[A].color = 3;
    s.colls.items[A1].hide_render = true;
    int D = scene_coll_duplicate_linked(&s, A);
    CHECK(D > 0 && strcmp(scene_coll_name(&s, D), "Personagem.001") == 0, "duplicar ligada: %s", scene_coll_name(&s, D));
    int kids[8], nk = scene_coll_children(&s, 0, kids, 8);
    CHECK(nk == 3 && kids[0] == scene_coll_find(&s, "Personagem") && kids[1] == D && kids[2] == scene_coll_find(&s, "Cenário"),
          "logo depois da original entre as irmãs");
    int dk[4], nd = scene_coll_children(&s, D, dk, 4);
    CHECK(nd == 1 && strcmp(scene_coll_name(&s, dk[0]), "Roupas.001") == 0 && s.colls.items[dk[0]].hide_render &&
              s.colls.items[D].color == 3,
          "com os filhos, a cor e as restrições");
    CHECK(scene_coll_has(&s, D, o1) && scene_coll_has(&s, dk[0], o2) && scene_coll_has(&s, scene_coll_find(&s, "Personagem"), o1),
          "os mesmos objetos nas duas");
    A = scene_coll_find(&s, "Personagem");
    A1 = scene_coll_find(&s, "Roupas");
    B = scene_coll_find(&s, "Cenário");
    // Shift+click: with the children
    scene_coll_restrict_recursive(&s, A, COLLR_HIDE, true);
    CHECK(s.colls.items[A].hide && s.colls.items[A1].hide && !s.colls.items[B].hide && (scene_coll_flags(&s, A1) & COLLF_HIDDEN) &&
              s.objects[o1].visible && s.objects[o3].visible,
          "ocultar com os filhos (os objetos seguem visíveis pela cópia ligada, como no Blender)");
    scene_coll_restrict_recursive(&s, A, COLLR_HIDE, false);
    // Ctrl+click: isolate (the family stays, everything else restricted), again: all back
    int ch = scene_coll_restrict_isolate(&s, A1, COLLR_HIDE);
    CHECK(ch > 0 && !s.colls.items[A1].hide && !s.colls.items[A].hide && s.colls.items[B].hide && s.colls.items[D].hide,
          "isolar Roupas: o pai fica, as outras somem");
    CHECK(s.objects[o2].visible && !s.objects[o3].visible, "visibilidade dos objetos segue");
    scene_coll_restrict_isolate(&s, A1, COLLR_HIDE);
    bool all = true;
    for (int c = 1; c < s.colls.count; c++) all &= !s.colls.items[c].hide;
    CHECK(all, "isolar de novo mostra tudo");
    scene_coll_restrict_isolate(&s, B, COLLR_RENDER);
    CHECK(!s.colls.items[B].hide_render && s.colls.items[A].hide_render && s.colls.items[A1].hide_render, "isolar no render");
    CHECK(coll_restrict_flag(&s.colls.items[B], COLLR_VIEWPORT) == &s.colls.items[B].hide_viewport && !coll_restrict_flag(&s.colls.items[B], 9),
          "colunas de restrição");
    // object isolate
    for (int c = 1; c < s.colls.count; c++) s.colls.items[c].hide = false;
    scene_colls_update(&s);
    CHECK(scene_object_isolate(&s, o3) > 0 && s.objects[o1].hide && s.objects[o2].hide && !s.objects[o3].hide, "isolar um objeto");
    scene_object_isolate(&s, o3);
    CHECK(!s.objects[o1].hide && !s.objects[o2].hide, "de novo: todos voltam");
    // expand
    scene_coll_expand(&s, 0, false, true);
    CHECK(!s.colls.items[A].expanded && !s.colls.items[A1].expanded, "recolher tudo");
    scene_coll_expand(&s, A, true, true);
    CHECK(s.colls.items[A].expanded && s.colls.items[A1].expanded && !s.colls.items[B].expanded, "Shift+clique na seta: só a hierarquia");
    // selection
    scene_coll_select_all(&s, true);
    CHECK(scene_coll_selected_count(&s) == s.colls.count - 1 && !s.colls.items[0].selected, "selecionar todas (não a Scene Collection)");
    scene_coll_select_all(&s, false);
    CHECK(scene_coll_selected_count(&s) == 0, "desmarcar");
    // search
    CHECK(coll_name_matches("Personagem.001", "pers") && coll_name_matches("Roupas", "") && coll_name_matches("Cube.001", "cu 001") &&
              !coll_name_matches("Cube", "cubo") && !coll_name_matches("Light", "ig x"),
          "busca: palavras, sem caixa");
    scene_clear(&s);
}

static void test_pie_slots(void) {
    printf("pie (Z, Ctrl+Tab): direções na ordem do Blender\n");
    CHECK(ui_pie_hover(100, 100, 102, 101, 12, 6) == -1, "zona morta no centro");
    CHECK(ui_pie_hover(100, 100, 20, 100, 12, 6) == 0 && ui_pie_hover(100, 100, 180, 100, 12, 6) == 1 &&
              ui_pie_hover(100, 100, 100, 180, 12, 6) == 2 && ui_pie_hover(100, 100, 100, 20, 12, 6) == 3,
          "oeste, leste, sul, norte");
    CHECK(ui_pie_hover(100, 100, 40, 40, 12, 6) == 4 && ui_pie_hover(100, 100, 160, 40, 12, 6) == 5, "noroeste, nordeste");
    CHECK(ui_pie_hover(100, 100, 40, 160, 12, 3) == 2 || ui_pie_hover(100, 100, 40, 160, 12, 3) == 0, "com 3 itens, só os 3 primeiros");
    CHECK(ui_pie_hover(100, 100, 40, 160, 12, 8) == 6, "sudoeste com 8");
}

// Tlender Mobile: the Layout's side column goes under the viewport on a phone held upright, and gets wide enough
// for the Properties held sideways; the borders follow the direction they are laid out in.
static void test_screen_responsive(void) {
    printf("áreas: layout responsivo (celular em pé e deitado)\n");
    static Screen s;
    const float gap = 4, minsz = 30;
    screen_init_layout(&s, 3000);
    int root = s.root;
    screen_set_stack_width(600);
    screen_layout(&s, 0, 0, 1080, 2100, gap, minsz, -1); // upright
    int view = screen_first_editor(&s, ED_VIEW3D), props = screen_first_editor(&s, ED_PROPERTIES);
    CHECK(s.n[root].stacked && !screen_split_cols(&s.n[root]), "em pé: a coluna lateral vai para baixo");
    CHECK(s.n[props].y > s.n[view].y + s.n[view].h && s.n[props].w > 1000, "Propriedades embaixo da vista 3D, na largura toda");
    float bx = s.n[root].x + s.n[root].w * 0.5f, by = s.n[view].y + s.n[view].h + gap * 0.5f;
    CHECK(screen_border_at(&s, bx, by, 6) >= 0, "a borda entre as duas fica na horizontal");
    screen_layout(&s, 0, 0, 2400, 900, gap, minsz, -1); // sideways, PC behavior: the saved ratio
    props = screen_first_editor(&s, ED_PROPERTIES);
    CHECK(!s.n[root].stacked && s.n[props].x > 1500, "deitado: lado a lado");
    float pc_w = s.n[props].w;
    screen_set_min_side(true);
    screen_layout(&s, 0, 0, 2400, 900, gap, minsz, -1);
    CHECK(s.n[props].w >= 1.3f * 600 - 1 && s.n[props].w > pc_w, "deitado no celular: a coluna lateral alarga (%.0f px)", s.n[props].w);
    screen_layout(&s, 0, 0, 1600, 900, gap, minsz, -1);
    CHECK(s.n[props].w < 1.3f * 600 - 1, "tela estreita demais para alargar: mantém a proporção");
    screen_set_min_side(false);
    screen_set_stack_width(0);
    screen_layout(&s, 0, 0, 1080, 2100, gap, minsz, -1);
    CHECK(!s.n[root].stacked, "desligado (PC): nunca empilha");
}

static void test_interface_all(void) {
    test_select_box();
    test_select_menu();
    test_workspace_tabs();
    test_workspace_prefs();
    test_workspace_migrate();
    test_anim2d_out_of_file_menu();
    test_outliner_ops();
    test_pie_slots();
    test_type_icons();
    test_toolbar_layout();
    test_toolbar_columns();
    test_status_modifiers();
    test_side_panel_layout();
    test_constraint_stack();
    test_area_corners();
    test_screen_responsive();
    test_editor_menu();
    test_modifier_table();
    test_favorites_prefs();
    test_i18n_reverse();
    test_drag_rules();
}
