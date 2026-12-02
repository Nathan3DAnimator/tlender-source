// The Maya mode, block F2-11 part A (plan items MI7, MI7a, MI13, MI18, MI19): `tlender_tests maya2`. Included by
// test_core.c after test_ui_profile.c.
#include "icon_pack.h"
#include "svg_raster.h"
#include "app_meshtool.h"
#include "attr_editor.h"
#include "hotbox.h"
#include "nodes.h"
#include "op_registry.h"
#include "modifier.h"

static int svg_count_full(const uint8_t* rgba, int size) {
    int n = 0;
    for (int i = 0; i < size * size; i++) n += rgba[i * 4 + 3] == 255;
    return n;
}

static bool svg_try(const char* text, char* err, size_t cap) {
    SvgImage img;
    bool ok = svg_parse(text, strlen(text), &img, err, cap);
    if (ok) svg_free(&img);
    return ok;
}

// MI7: the SVG reader and rasterizer of our own
static void test_maya2_svg(void) {
    printf("\n-- MI7: SVG próprio (leitor e rasterizador) --\n");
    char err[200];
    SvgImage img;
    const char* square = "<svg viewBox=\"0 0 16 16\"><rect x=\"4\" y=\"4\" width=\"8\" height=\"8\" fill=\"currentColor\"/></svg>";
    bool ok = svg_parse(square, strlen(square), &img, err, sizeof err);
    static uint8_t px[64 * 64 * 4];
    int filled = ok ? svg_rasterize(&img, 16, px, 16 * 4) : 0;
    CHECK(ok && img.count == 1 && !img.uses_color && filled == 64 && svg_count_full(px, 16) == 64 && px[(5 * 16 + 5) * 4] == 255,
          "quadrado 8x8 numa caixa 16: %d pixels cheios, currentColor = branco tingível (%s)", filled, err);
    // twice the size: 4x the pixels
    filled = ok ? svg_rasterize(&img, 32, px, 32 * 4) : 0;
    CHECK(filled == 256 && svg_count_full(px, 32) == 256, "o mesmo quadrado a 32 px: %d pixels", filled);
    if (ok) svg_free(&img);
    // a color of its own, a hole by evenodd, a stroke
    const char* ring = "<svg viewBox='0 0 16 16'><!-- anel --><title>x</title>"
                       "<path d='M2 2 H14 V14 H2 Z M6 6 v4 h4 v-4 z' fill='#ff0000' fill-rule='evenodd'/></svg>";
    ok = svg_parse(ring, strlen(ring), &img, err, sizeof err);
    filled = ok ? svg_rasterize(&img, 16, px, 16 * 4) : 0;
    CHECK(ok && img.uses_color && filled == 144 - 16 && px[(3 * 16 + 3) * 4 + 0] == 255 && px[(3 * 16 + 3) * 4 + 1] == 0 &&
              px[(8 * 16 + 8) * 4 + 3] == 0,
          "evenodd com furo: %d pixels (128), vermelho próprio, o furo vazio (%s)", filled, err);
    if (ok) svg_free(&img);
    const char* stroke = "<svg width='16' height='16'><g stroke='#00ff00' stroke-width='2' fill='none'>"
                         "<line x1='0' y1='8' x2='16' y2='8'/></g></svg>";
    ok = svg_parse(stroke, strlen(stroke), &img, err, sizeof err);
    filled = ok ? svg_rasterize(&img, 16, px, 16 * 4) : 0;
    CHECK(ok && filled == 32 && px[(7 * 16 + 3) * 4 + 1] == 255 && px[(7 * 16 + 3) * 4 + 3] == 255,
          "traço de 2 de largura herdado do grupo: %d pixels (32) (%s)", filled, err);
    if (ok) svg_free(&img);
    const char* curves = "<svg viewBox='0 0 32 32'><path d='M4 16 C4 4 28 4 28 16 S4 28 4 16 Z' fill='#123456' opacity='0.5'/>"
                         "<circle cx='16' cy='16' r='3' fill='white'/><polygon points='1,1 5,1 3,4'/><ellipse cx='8' cy='8' rx='2' ry='1'/></svg>";
    ok = svg_parse(curves, strlen(curves), &img, err, sizeof err);
    filled = ok ? svg_rasterize(&img, 24, px, 24 * 4) : 0;
    CHECK(ok && img.count == 4 && filled > 100 && px[(12 * 24 + 12) * 4 + 3] == 255, "curvas C e S, opacidade, círculo, polígono, elipse (%d px; %s)",
          filled, err);
    if (ok) svg_free(&img);
    // what it does not understand is refused with the reason
    static const char* const bad[][2] = {
        { "<svg viewBox='0 0 16 16'><rect width='4' height='4' transform='rotate(4)'/></svg>", "transform" },
        { "<svg viewBox='0 0 16 16'><path d='M0 0 A4 4 0 0 1 8 8'/></svg>", "comando" },
        { "<svg viewBox='0 0 16 16'><text>a</text></svg>", "não suportado" },
        { "<svg viewBox='0 0 16 16'><rect width='4' height='4' fill='red'/></svg>", "cor" },
        { "<svg viewBox='0 0 16 16'><rect width='4' height='4' style='fill:#fff'/></svg>", "style" },
        { "<svg viewBox='0 0 16 16'><rect width='4' height='4'/>", "</svg>" },
        { "<rect width='4' height='4'/>", "fora de <svg>" },
        { "<svg viewBox='0 0 16 16'></svg>", "vazio" },
        { "<svg viewBox='0 0 16 16'><linearGradient/></svg>", "não suportado" },
        { "<svg viewBox='0 0 16 16'><rect width='4mm' height='4'/></svg>", "unidade" },
        { "<svg viewBox='0 0 16 16'><polygon points='1 2 3'/></svg>", "ímpar" },
        { "<svg><rect width='4' height='4'/></svg>", "viewBox" },
    };
    int refused = 0;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err[0] = 0;
        bool r = !svg_try(bad[i][0], err, sizeof err) && strstr(err, bad[i][1]);
        if (r) refused++;
        else printf("    não recusou com o motivo \"%s\": %s\n", bad[i][1], err);
    }
    CHECK(refused == (int)(sizeof bad / sizeof bad[0]), "%d de %d SVGs fora do subconjunto recusados com o motivo", refused,
          (int)(sizeof bad / sizeof bad[0]));
}

// MI7: the icon pack of each profile, the fallback to the program's icons, the profile's checks
static void test_maya2_icon_profile(void) {
    printf("\n-- MI7: ícones por perfil --\n");
    int maya = icon_pack_find("maya"), n = 0;
    const IconPackFile* files = icon_pack_files(maya, &n);
    CHECK(maya >= 0 && files && n > 0 && icon_pack_find("blender") < 0, "o pacote do Maya está embutido (%d desenhos); o Blender não tem pacote", n);
    const JsonValue* lm = interface_preset_icons(UIP_MAYA);
    bool others_none = true;
    for (int p = 0; p < UIP_COUNT; p++)
        if (p != UIP_MAYA && interface_preset_icons(p)) others_none = false;
    CHECK(lm && strcmp(json_get_str(lm, "pacote", ""), "maya") == 0 && others_none,
          "o perfil Maya pede o pacote \"maya\"; Blender e os outros perfis ficam com os ícones do Tlender");
    IconPackSet set;
    icon_pack_set_load(&set, lm);
    CHECK(set.pack == maya && set.errors == 0 && set.from_pack >= 5, "o pacote carrega: %d ícones do pacote, %d com erro (%s)", set.from_pack,
          set.errors, set.first_error);
    CHECK(set.img[ICON_TOOL_MOVE].count > 0 && set.img[ICON_TOOL_MOVE].uses_color && set.img[ICON_BUG].count == 0,
          "Mover tem desenho próprio colorido; um ícone sem arquivo (BUG) fica com o do Tlender");
    // every drawing of the pack: a name of an icon (or a lower-case drawing of the profile only, MI7a), reads, draws
    // something at 16 and 24 px
    int named = 0, drawn = 0;
    static uint8_t px[24 * 24 * 4];
    for (int i = 0; i < n; i++) {
        IconId id = icon_id_from_name(files[i].name);
        if (id != ICON_NONE || icon_pack_name_is_extra(files[i].name)) named++;
        else printf("    %s.svg não é o nome de um ícone\n", files[i].name);
        SvgImage img;
        char err[200] = "";
        if (svg_parse(files[i].text, files[i].len, &img, err, sizeof err)) {
            int a = svg_rasterize(&img, 16, px, 16 * 4), b = svg_rasterize(&img, 24, px, 24 * 4);
            if (a > 16 && b > 36) drawn++;
            else printf("    %s.svg quase vazio (%d, %d pixels)\n", files[i].name, a, b);
            svg_free(&img);
        } else {
            printf("    %s.svg: %s\n", files[i].name, err);
        }
    }
    CHECK(named == n && drawn == n, "os %d arquivos têm nome de ícone (%d) e desenham a 16 e 24 px (%d)", n, named, drawn);
    icon_pack_set_free(&set);
    icon_pack_set_load(&set, NULL);
    CHECK(set.pack < 0 && set.from_pack == 0, "sem camada: nenhum ícone do pacote");
    icon_pack_set_free(&set);
    // "mapa": one drawing for another icon
    JsonDoc doc;
    char perr[160];
    const char* mapped = "{ \"pacote\": \"maya\", \"mapa\": { \"BUG\": \"TOOL_MOVE\" } }";
    bool parsed = json_parse(mapped, strlen(mapped), &doc, perr, sizeof perr);
    char err[200] = "";
    bool checked = parsed && icon_pack_layer_check(&doc.root, err, sizeof err);
    if (parsed) icon_pack_set_load(&set, &doc.root);
    CHECK(checked && set.img[ICON_BUG].count > 0 && set.img[ICON_BUG].count == set.img[ICON_TOOL_MOVE].count,
          "\"mapa\" põe o desenho de Mover no ícone BUG (%s)", err);
    if (parsed) {
        icon_pack_set_free(&set);
        json_free(&doc);
    }
    // the profile reader refuses a pack or a map that does not exist
    static const char* const wrong[][2] = {
        { "{ \"codigo\": \"x\", \"nome\": \"X\", \"herda\": \"blender\", \"icones\": { \"pacote\": \"nada\" } }", "pacote desconhecido" },
        { "{ \"codigo\": \"x\", \"nome\": \"X\", \"herda\": \"blender\", \"icones\": { \"pacote\": \"maya\", \"mapa\": { \"NAO_EXISTE\": \"TOOL_MOVE\" } } }",
          "ícone desconhecido" },
        { "{ \"codigo\": \"x\", \"nome\": \"X\", \"herda\": \"blender\", \"icones\": { \"pacote\": \"maya\", \"mapa\": { \"BUG\": \"nada\" } } }",
          "não tem" },
        { "{ \"codigo\": \"x\", \"nome\": \"X\", \"herda\": \"blender\", \"icones\": { \"pacote\": \"maya\", \"mapa\": [] } }", "objeto" },
    };
    int refused = 0;
    for (size_t i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        UiProfile p;
        UiProfileLog log = { 0 };
        bool r = !ui_profile_parse(&p, wrong[i][0], strlen(wrong[i][0]), "x", &log) && log.count && strstr(log.line[0], wrong[i][1]);
        if (r) refused++;
        else printf("    não recusou \"%s\": %s\n", wrong[i][1], log.count ? log.line[0] : "(nada)");
    }
    CHECK(refused == 4, "%d de 4 camadas de ícones erradas recusadas com o motivo", refused);
    UiProfile p;
    UiProfileLog log = { 0 };
    const char* good = "{ \"codigo\": \"x\", \"nome\": \"X\", \"herda\": \"blender\", \"icones\": { \"pacote\": \"maya\", \"mapa\": { \"BUG\": \"TOOL_MOVE\" } } }";
    bool read = ui_profile_parse(&p, good, strlen(good), "x", &log);
    CHECK(read && log.errors == 0 && log.warnings == 0, "um perfil do usuário com pacote e mapa lê sem aviso");
    if (read) ui_profile_free(&p);
}

// MI7a: the Maya-style pack covers every button of the Shelf and of the Tool Box; every drawing is ours
static void test_maya2_icon_pack(void) {
    printf("\n-- MI7a: pacote de ícones estilo Maya --\n");
    int maya = icon_pack_find("maya"), n = 0;
    const IconPackFile* files = icon_pack_files(maya, &n);
    // every drawing: made by tools/gen_maya_icons.py (the provenance line), upper case = an icon of the program
    int ours = 0, extras = 0, program = 0;
    for (int i = 0; i < n; i++) {
        if (strstr(files[i].text, "desenho próprio, tools/gen_maya_icons.py")) ours++;
        else printf("    %s.svg sem a linha de origem\n", files[i].name);
        if (icon_pack_name_is_extra(files[i].name)) extras++;
        else if (icon_id_from_name(files[i].name) != ICON_NONE) program++;
    }
    CHECK(n >= 100 && ours == n && extras + program == n, "%d desenhos, todos feitos pelo gerador do projeto (%d); %d ícones do programa e %d só do perfil", n,
          ours, program, extras);
    // the Shelf: every button of every tab of the profile has a drawing in the pack
    StripLayout layout;
    interface_preset_strips(UIP_MAYA, &layout);
    const Strip* shelf = NULL;
    for (int i = 0; i < layout.count && !shelf; i++)
        if (layout.items[i].kind == STRIP_SHELF) shelf = &layout.items[i];
    const JsonValue* map = shelf && shelf->data ? json_get(shelf->data, "icones") : NULL;
    const JsonValue* tabs = shelf && shelf->data ? json_get(shelf->data, "abas") : NULL;
    int buttons = 0, drawn = 0;
    for (size_t t = 0; t < json_len(tabs); t++) {
        const JsonValue* items = json_get(json_at(tabs, t), "itens");
        for (size_t k = 0; k < json_len(items); k++) {
            MenuItem it;
            char buf[160];
            if (!menus_item_read(json_at(items, k), &it) || it.kind == MENU_ITEM_SEPARATOR) continue;
            buttons++;
            const char* key = menus_item_key(&it, buf, sizeof buf);
            const char* name = key ? json_get_str(map, key, NULL) : NULL;
            if (name && icon_pack_file_find(maya, name) >= 0) drawn++;
            else printf("    botão do Shelf sem desenho: %s\n", key ? key : "?");
        }
    }
    CHECK(buttons > 50 && drawn == buttons, "Shelf: %d de %d botões com desenho do pacote", drawn, buttons);
    // every drawing only the profile uses is used by the Shelf (or by the hotbox and the Hypershade tab, MI18 / MI19)
    int used = 0;
    for (int i = 0; i < n; i++) {
        if (!icon_pack_name_is_extra(files[i].name)) continue;
        bool found = false;
        for (uint32_t k = 0; map && k < map->count && !found; k++) found = strcmp(json_str(&map->members[k].value, ""), files[i].name) == 0;
        static const char* const HYPERSHADE[] = { "mat_standard", "mat_lambert", "mat_blinn", "mat_phong" }; // ui_hypershade.c (MI19)
        for (size_t k = 0; k < sizeof HYPERSHADE / sizeof HYPERSHADE[0] && !found; k++) found = strcmp(HYPERSHADE[k], files[i].name) == 0;
        if (found) used++;
        else printf("    %s.svg não é usado\n", files[i].name);
    }
    CHECK(used == extras, "os %d desenhos só do perfil são usados", extras);
    // the Tool Box: the tools, the modeling tools of Edit Mode (meshtool_table.c), the sculpt brushes and gestures,
    // texture paint, the pose tool (the icons the toolbars of ui.c, ui_meshtool.c, ui_sculpt.c, ui_texpaint.c and
    // ui_pose_modes.c draw when the Tool Box holds them)
    static const IconId toolbox[] = {
        ICON_TOOL_SELECT, ICON_TOOL_MOVE, ICON_TOOL_ROTATE, ICON_TOOL_SCALE, ICON_TOOL_TRANSFORM, ICON_POSE, ICON_HAND,
        ICON_TOOL_EXTRUDE, ICON_MT_EXTRUDE_NORMALS, ICON_MT_EXTRUDE_INDIV, ICON_MT_EXTRUDE_CURSOR, ICON_HS_INSET, ICON_HS_BEVEL,
        ICON_HS_LOOPCUT, ICON_MT_OFFSET_LOOP, ICON_HS_KNIFE, ICON_HS_BISECT, ICON_MT_POLYBUILD, ICON_HS_SPIN, ICON_MT_SMOOTH,
        ICON_MT_RANDOMIZE, ICON_HS_SLIDE, ICON_MT_VERT_SLIDE, ICON_HS_SHRINK, ICON_MT_PUSH_PULL, ICON_MT_SHEAR, ICON_MT_TO_SPHERE,
        ICON_HS_RIP, ICON_MT_RIP_EDGE,
        ICON_SC_DRAW, ICON_SC_DRAW_SHARP, ICON_SC_CLAY, ICON_SC_CLAY_STRIPS, ICON_SC_CLAY_THUMB, ICON_SC_LAYER, ICON_SC_INFLATE,
        ICON_SC_BLOB, ICON_SC_CREASE, ICON_SC_SMOOTH, ICON_SC_FLATTEN, ICON_SC_FILL, ICON_SC_SCRAPE, ICON_SC_MULTIPLANE, ICON_SC_PINCH,
        ICON_SC_ELASTIC, ICON_SC_SNAKE_HOOK, ICON_SC_THUMB, ICON_SC_NUDGE, ICON_SC_SLIDE_RELAX, ICON_SC_BOUNDARY, ICON_SC_CLOTH,
        ICON_SC_SIMPLIFY, ICON_SC_MASK, ICON_SC_FACE_SETS, ICON_SC_DISP_ERASER, ICON_SC_DISP_SMEAR, ICON_SC_TOPOLOGY, ICON_SC_BOX,
        ICON_SC_LASSO, ICON_SC_HIDE, ICON_SC_TRIM, ICON_SC_LINE, ICON_SC_FILTER,
        ICON_TP_PAINT, ICON_TP_ERASER, ICON_TP_PROJECTION, ICON_TP_POLYFILL, ICON_TP_SMUDGE, ICON_TP_CLONE, ICON_TP_PICKER,
    };
    int count = (int)(sizeof toolbox / sizeof toolbox[0]), have = 0;
    for (int i = 0; i < count; i++) {
        if (icon_pack_file_find(maya, icon_name(toolbox[i])) >= 0) have++;
        else printf("    Tool Box sem desenho: %s\n", icon_name(toolbox[i]));
    }
    CHECK(have == count, "Tool Box: %d de %d ícones com desenho do pacote", have, count);
    // the mesh tools of the table: their icons are in the list above (a tool added later shows here)
    int missing = 0;
    for (int t = MTOOL_NONE + 1; t < MTOOL_COUNT; t++) {
        const MeshToolInfo* ti = mesh_tool_info(t);
        if (ti && icon_pack_file_find(maya, icon_name((IconId)ti->icon)) < 0) {
            missing++;
            printf("    ferramenta de malha sem desenho: %s\n", icon_name((IconId)ti->icon));
        }
    }
    CHECK(missing == 0, "todas as ferramentas de malha da tabela têm desenho (%d sem)", missing);
    // loaded as the program loads it: no drawing with an error, the extras found by name
    IconPackSet set;
    icon_pack_set_load(&set, interface_preset_icons(UIP_MAYA));
    CHECK(set.errors == 0 && set.extra_count == extras && icon_pack_set_extra(&set, "poly_combine") >= 0 && icon_pack_set_extra(&set, "nada") < 0,
          "carregado: %d ícones do programa e %d só do perfil, %d com erro (%s)", set.from_pack, set.extra_count, set.errors, set.first_error);
    icon_pack_set_free(&set);
}

// MI13: the Attribute Editor's nodes: transform, shape, inputs (the modifiers, the last to run first), materials
static void test_maya2_attr_editor(void) {
    printf("\n-- MI13: Attribute Editor --\n");
    static Scene s;
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int bevel = mods_add(&s, cube, MOD_BEVEL), subsurf = mods_add(&s, cube, MOD_SUBSURF);
    int red = scene_add_material(&s, "red"), blue = scene_add_material(&s, "blue");
    Object* o = &s.objects[cube];
    object_set_material(o, red);
    object_add_slot(o);
    o->active_slot = 1;
    object_set_material(o, blue);
    object_add_slot(o);
    o->active_slot = 2;
    object_set_material(o, red); // the same material twice: one node
    AeNode nodes[AE_NODES_MAX];
    int n = ae_nodes(&s, cube, nodes, AE_NODES_MAX);
    char shape[80];
    snprintf(shape, sizeof shape, "%sShape", o->name);
    bool order = n == 6 && nodes[0].kind == AE_TRANSFORM && strcmp(nodes[0].name, o->name) == 0 && nodes[1].kind == AE_SHAPE &&
                 strcmp(nodes[1].name, shape) == 0 && nodes[2].kind == AE_INPUT && nodes[2].index == subsurf && nodes[3].kind == AE_INPUT &&
                 nodes[3].index == bevel && nodes[4].kind == AE_MATERIAL && nodes[4].index == 0 && strcmp(nodes[4].name, "red") == 0 &&
                 nodes[5].kind == AE_MATERIAL && nodes[5].index == 1 && strcmp(nodes[5].name, "blue") == 0;
    CHECK(order, "cubo com Bevel e Subsurf e dois materiais em três slots: %d nós (transform, shape, Subsurf, Bevel, red, blue)", n);
    for (int i = 0; i < n; i++) printf("    %s: %s\n", ae_kind_label(nodes[i].kind), nodes[i].name);
    CHECK(strcmp(s.mods.items[nodes[2].index].name, nodes[2].name) == 0, "o nó de input tem o nome do modificador (%s)", nodes[2].name);
    // the same node after the list changes: a modifier removed, the tab of Bevel stays on Bevel
    int at = ae_find(nodes, n, AE_INPUT, bevel);
    CHECK(at == 3 && ae_find(nodes, n, AE_MATERIAL, 7) == 4 && ae_find(nodes, n, 99, 0) == 0,
          "achar o nó de novo: o mesmo, outro do mesmo tipo, ou o transform");
    // other objects: a camera has a transform and a shape; nothing for no object
    int cam = scene_add_camera(&s, v3(0, -5, 0), v3(0, 0, 0));
    int nc = cam >= 0 ? ae_nodes(&s, cam, nodes, AE_NODES_MAX) : -1;
    CHECK(nc == 2 && nodes[0].kind == AE_TRANSFORM && nodes[1].kind == AE_SHAPE && ae_nodes(&s, -1, nodes, AE_NODES_MAX) == 0 &&
              ae_nodes(&s, s.object_count, nodes, AE_NODES_MAX) == 0,
          "câmera: transform e shape; sem objeto: nada");
    // the profile: only the Maya one turns it on
    UiBehavior b;
    bool only_maya = true;
    for (int p = 0; p < UIP_COUNT; p++) {
        interface_preset_behavior(p, &b);
        if (b.attr_editor != (p == UIP_MAYA)) only_maya = false;
    }
    CHECK(only_maya, "só o perfil Maya liga o Attribute Editor");
    scene_clear(&s);
}

// MI18: the Hotbox's data: the zones, the key, the reader's checks
static void test_maya2_hotbox(void) {
    printf("\n-- MI18: Hotbox --\n");
    CHECK(hotbox_zone_at(0, 0, 40) == HB_C && hotbox_zone_at(30, -20, 40) == HB_C && hotbox_zone_at(5, -100, 40) == HB_N &&
              hotbox_zone_at(-5, 100, 40) == HB_S && hotbox_zone_at(100, 10, 40) == HB_E && hotbox_zone_at(-100, -10, 40) == HB_W &&
              hotbox_zone_at(80, -79, 40) == HB_E && hotbox_zone_at(79, -80, 40) == HB_N,
          "as zonas: o centro no raio, os lados pelas diagonais");
    const JsonValue* hb = interface_preset_menus(UIP_MAYA, "hotbox");
    int zones = 0, items = 0;
    for (int z = 0; z < HB_ZONES; z++) {
        const JsonValue* m = hotbox_zone_menu(hb, z);
        MmMenu mm;
        if (m && mm_menu_read(m, &mm)) zones++;
    }
    items = mm_count_items(hb);
    bool others = true;
    for (int p = 0; p < UIP_COUNT; p++)
        if (p != UIP_MAYA && interface_preset_menus(p, "hotbox")) others = false;
    CHECK(zones == HB_ZONES && items >= 20 && others, "perfil Maya: %d zonas com marking menu (%d itens); os outros perfis não têm Hotbox", zones, items);
    KmTapHold taps[UI_PROFILE_TAPS];
    int n = interface_preset_tap_holds(UIP_MAYA, taps, UI_PROFILE_TAPS);
    CHECK(n == 1 && taps[0].tap == KM_AREA_MAXIMIZE && taps[0].hold == KM_TAP_HOTBOX, "Espaço: toque maximiza, segurado abre o Hotbox");
    // held past the time: the Hotbox once; a tap: the maximize
    KmTapHold t = taps[0];
    int a0 = km_tap_hold_step(&t, true, 10.0), a1 = km_tap_hold_step(&t, true, 10.3), a2 = km_tap_hold_step(&t, true, 10.5),
        a3 = km_tap_hold_step(&t, false, 10.6), b0 = km_tap_hold_step(&t, true, 11.0), b1 = km_tap_hold_step(&t, false, 11.1);
    CHECK(a0 < 0 && a1 == KM_TAP_HOTBOX && a2 < 0 && a3 < 0 && b0 < 0 && b1 == KM_AREA_MAXIMIZE, "segurado 0,3 s: Hotbox uma vez; soltar não maximiza; um toque maximiza");
    // the reader refuses bad zones and a key with an unknown hold
    static const char* const wrong[][2] = {
        { "{ \"codigo\": \"x\", \"nome\": \"X\", \"herda\": \"blender\", \"menus\": { \"hotbox\": [ { \"zona\": \"NE\", \"radial\": { \"N\": \"UNDO\" } } ] } }", "zona desconhecida" },
        { "{ \"codigo\": \"x\", \"nome\": \"X\", \"herda\": \"blender\", \"menus\": { \"hotbox\": [ { \"zona\": \"N\", \"radial\": { \"N\": \"UNDO\" } },"
          " { \"zona\": \"N\", \"radial\": { \"N\": \"REDO\" } } ] } }", "duas vezes" },
        { "{ \"codigo\": \"x\", \"nome\": \"X\", \"herda\": \"blender\", \"menus\": { \"hotbox\": [ { \"zona\": \"S\", \"quando\": { \"botao\": \"direito\" },"
          " \"radial\": { \"N\": \"UNDO\" } } ] } }", "quando" },
        { "{ \"codigo\": \"x\", \"nome\": \"X\", \"herda\": \"blender\", \"menus\": { \"hotbox\": [ { \"zona\": \"C\", \"radial\": { \"N\": \"NADA\" } } ] } }", "desconhecid" },
        { "{ \"codigo\": \"x\", \"nome\": \"X\", \"herda\": \"blender\", \"teclas\": [[\"@toque_segurar:Space\", \"UNDO\", \"@outra\"]] }", "toque_segurar" },
    };
    int refused = 0;
    for (size_t i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        UiProfile p;
        UiProfileLog log = { 0 };
        bool r = !ui_profile_parse(&p, wrong[i][0], strlen(wrong[i][0]), "x", &log) && log.count && strstr(log.line[0], wrong[i][1]);
        if (r) refused++;
        else printf("    não recusou \"%s\": %s\n", wrong[i][1], log.count ? log.line[0] : "(nada)");
    }
    CHECK(refused == 5, "%d de 5 Hotbox ou teclas erradas recusados com o motivo", refused);
}

// MI19: the material operators of the Hypershade tab (by name, as its buttons and its marking menu call them)
static void m2_undo(void* app, const char* label) {
    (void)label;
    (*(int*)app)++;
}

static void test_maya2_materials(void) {
    printf("\n-- MI19: aba de materiais (Hypershade) --\n");
    static Scene s;
    scene_init_empty(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0)), b = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    int undos = 0;
    OpContext ctx = { &s, &undos, NULL, NULL, m2_undo, "" };
    char err[240] = "";
    scene_select_only(&s, a);
    int m0 = s.material_count;
    int r = op_call(&ctx, "material.new", "type=lambert assign=true", err, sizeof err);
    int lam = s.material_count - 1;
    const NodeTree* t = lam >= 0 ? s.materials[lam].tree : NULL;
    int p = t ? nodetree_surface_principled(t) : -1;
    const NodeDef* d = p >= 0 ? node_def(t->nodes[p].type) : NULL;
    float rough = -1, spec = -1;
    for (int i = 0; d && i < d->nin; i++) {
        if (strcmp(socket_ident(&d->in[i]), "Roughness") == 0) rough = t->nodes[p].in[i][0];
        if (strcmp(socket_ident(&d->in[i]), "Specular IOR Level") == 0) spec = t->nodes[p].in[i][0];
    }
    CHECK(r == OP_DONE && s.material_count == m0 + 1 && strncmp(s.materials[lam].name, "lambert", 7) == 0 && object_material(&s.objects[a], 0) == lam &&
              object_material(&s.objects[b], 0) != lam && rough == 1.0f && spec == 0.0f && undos == 1,
          "material.new type=lambert assign=true: \"%s\" no cubo selecionado, áspero e sem especular (%.2f, %.2f), um passo de desfazer",
          lam >= 0 ? s.materials[lam].name : "?", rough, spec);
    CHECK(op_call(&ctx, "material.new", "type=nada", err, sizeof err) == OP_REFUSED && s.material_count == m0 + 1, "tipo desconhecido recusado (%s)", err);
    r = op_call(&ctx, "material.new", "type=blinn", err, sizeof err);
    int bl = s.material_count - 1;
    CHECK(r == OP_DONE && object_material(&s.objects[a], 0) == lam, "material.new sem assign: \"%s\" criado, nada atribuído", s.materials[bl].name);
    // assign to the other cube, select by material, graph, duplicate
    scene_select_only(&s, b);
    char args[96];
    snprintf(args, sizeof args, "name=\"%s\"", s.materials[lam].name);
    r = op_call(&ctx, "material.assign", args, err, sizeof err);
    CHECK(r == OP_DONE && object_material(&s.objects[b], 0) == lam, "material.assign: o segundo cubo recebe o lambert");
    scene_deselect_all(&s);
    r = op_call(&ctx, "material.select", args, err, sizeof err);
    CHECK(r == OP_DONE && s.objects[a].selected && s.objects[b].selected && scene_selected_count(&s) == 2, "material.select: os dois cubos com ele");
    Object* o = &s.objects[a];
    object_add_slot(o);
    object_set_material(o, bl); // slot 1: blinn, active
    s.active = a;
    snprintf(args, sizeof args, "name=\"%s\"", s.materials[lam].name);
    r = op_call(&ctx, "material.graph", args, err, sizeof err);
    CHECK(r == OP_DONE && o->active_slot == 0, "material.graph: o slot do lambert vira o ativo (o Shader Editor mostra ele)");
    s.active = b;
    snprintf(args, sizeof args, "name=\"%s\"", s.materials[bl].name);
    CHECK(op_call(&ctx, "material.graph", args, err, sizeof err) == OP_NOTHING, "material.graph de um material que o ativo não tem: nada, com o motivo");
    int count = s.material_count;
    r = op_call(&ctx, "material.duplicate", args, err, sizeof err);
    CHECK(r == OP_DONE && s.material_count == count + 1 && strncmp(s.materials[count].name, "blinn", 5) == 0, "material.duplicate: \"%s\"",
          s.materials[count].name);
    CHECK(op_call(&ctx, "material.assign", "name=nada", err, sizeof err) == OP_NOTHING, "material que não existe: nada (%s)", err);
    CHECK(op_material_is("material.new") && !op_material_is("object.add"), "a busca F3 reconhece os operadores de material (só no perfil com a aba)");
    // the Maya profile: the Hypershade on, and the Object marking menu's "Assign New Material" with the four types
    UiBehavior beh;
    bool only_maya = true;
    for (int i = 0; i < UIP_COUNT; i++) {
        interface_preset_behavior(i, &beh);
        if (beh.hypershade != (i == UIP_MAYA)) only_maya = false;
    }
    const JsonValue* menu = mm_find(interface_preset_menus(UIP_MAYA, "marking"), MM_BUTTON_RIGHT, 0, MENU_MODE_OBJECT);
    int slots[1] = { MM_SE };
    const JsonValue* sub = menu ? mm_walk(menu, slots, 1) : NULL;
    MmMenu mm;
    int ops = 0;
    if (sub && mm_is_submenu(sub) && mm_menu_read(sub, &mm))
        for (int k = 0; k < MM_SLOTS; k++) {
            MenuItem it;
            if (mm.slot[k] && menus_item_read(mm.slot[k], &it) && it.kind == MENU_ITEM_OP && strcmp(it.op, "material.new") == 0) ops++;
        }
    CHECK(only_maya && ops == 4, "só o Maya liga a aba; o marking menu do objeto tem \"Atribuir material novo\" com os 4 tipos (%d)", ops);
    scene_clear(&s);
}

// `tlender_tests maya2-folha <arquivo.ppm>`: every drawing of the Maya pack rasterized by svg_raster at 32 and 16 px
// on the theme's dark grey, in a grid of 12 columns (to look at the pack; nothing is checked).
static bool test_maya2_sheet(const char* path) {
    int n = 0;
    const IconPackFile* files = icon_pack_files(icon_pack_find("maya"), &n);
    const int cell = 56, cols = 12, rows = (n + cols - 1) / cols, w = cols * cell, h = rows * cell;
    uint8_t* rgb = malloc((size_t)w * h * 3);
    static uint8_t px[32 * 32 * 4];
    if (!rgb) return false;
    for (int i = 0; i < w * h; i++) rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = (i / w) % cell < 2 || (i % w) % cell < 2 ? 30 : 68;
    for (int i = 0; i < n; i++) {
        SvgImage img;
        char err[200];
        if (!svg_parse(files[i].text, files[i].len, &img, err, sizeof err)) continue;
        for (int pass = 0; pass < 2; pass++) {
            int size = pass ? 16 : 32, ox = (i % cols) * cell + (pass ? 38 : 4), oy = (i / cols) * cell + (pass ? 38 : 4);
            svg_rasterize(&img, size, px, size * 4);
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++) {
                    const uint8_t* s = &px[(y * size + x) * 4];
                    uint8_t* d = &rgb[((size_t)(oy + y) * w + ox + x) * 3];
                    for (int c = 0; c < 3; c++) d[c] = (uint8_t)((s[c] * s[3] + d[c] * (255 - s[3])) / 255);
                }
        }
        svg_free(&img);
    }
    FILE* f = fopen(path, "wb");
    if (!f) return free(rgb), false;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    fwrite(rgb, 3, (size_t)w * h, f);
    fclose(f);
    free(rgb);
    printf("%d desenhos em %s\n", n, path);
    return true;
}

static void test_maya2_all(void) {
    test_maya2_svg();
    test_maya2_icon_profile();
    test_maya2_icon_pack();
    test_maya2_attr_editor();
    test_maya2_hotbox();
    test_maya2_materials();
}
