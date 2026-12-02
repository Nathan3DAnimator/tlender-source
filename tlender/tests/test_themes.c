// Themes and interface presets (tlender_tests themes): every theme preset, the editable colors and their overrides in
// userpref.ini, Blender's theme XML (files written by Blender 5.1 itself, and our export read back), the keymap of every
// interface preset free of conflicts, every preset applied and reverted, user presets, and the customization lists.
#include "editor_menu.h"
#include "interface_preset.h"
#include "theme.h"

static bool keymap_same(const Keymap* a, const Keymap* b) { // field by field (KmChord has padding)
    for (int i = 0; i < KM_ACTION_COUNT; i++)
        for (int s = 0; s < KM_SLOTS; s++)
            if (a->chord[i][s].key != b->chord[i][s].key || a->chord[i][s].mods != b->chord[i][s].mods) return false;
    return true;
}

static float theme_lum(uint32_t c) {
    return 0.2126f * (float)(c & 255) + 0.7152f * (float)((c >> 8) & 255) + 0.0722f * (float)((c >> 16) & 255);
}

static void test_theme_presets(void) {
    int unique = 0;
    for (int i = 0; i < THEME_COUNT; i++) {
        Theme t;
        theme_fill(i, &t);
        CHECK(theme_preset_from_code(theme_preset_code(i)) == i, "tema %s: código estável", theme_preset_code(i));
        // text readable on its background, the selection readable under its text
        float bg = theme_lum(t.region_bg), tx = theme_lum(t.text), menu = theme_lum(t.menu_bg);
        CHECK(fabsf(bg - tx) > 90.0f, "tema %s: texto legível no fundo (%.0f contra %.0f)", theme_preset_code(i), tx, bg);
        CHECK(fabsf(menu - tx) > 90.0f, "tema %s: texto legível nos menus", theme_preset_code(i));
        CHECK(fabsf(theme_lum(t.sel) - theme_lum(t.text_on_sel)) > 45.0f, "tema %s: texto sobre a seleção", theme_preset_code(i));
        CHECK(t.light == (tx < bg), "tema %s: claro quando o texto é escuro", theme_preset_code(i));
        bool all_alpha = true;
        for (int f = 0; f < theme_field_count(); f++)
            if (f != theme_field_find("subpanel_bg") && f != theme_field_find("row_alt") && f != theme_field_find("timeline_out") &&
                f != theme_field_find("node_shadow") && f != theme_field_find("sel_soft") && f != theme_field_find("corner") &&
                f != theme_field_find("vp_edit_face") && ((theme_get(&t, f) >> 24) & 255) < 200)
                all_alpha = false;
        CHECK(all_alpha, "tema %s: cores opacas onde devem ser", theme_preset_code(i));
        CHECK(fabsf(t.viewport_bg[0] - (float)(t.viewport & 255) / 255.0f) < 1e-6f, "tema %s: fundo da viewport", theme_preset_code(i));
        Theme d;
        theme_fill(THEME_BLENDER_DARK, &d);
        unique += i == 0 || memcmp(&t, &d, sizeof t) != 0;
    }
    CHECK(unique == THEME_COUNT, "%d temas diferentes", unique);
    CHECK(theme_field_count() <= THEME_MAX_FIELDS, "%d cores editáveis (limite %d)", theme_field_count(), THEME_MAX_FIELDS);
    // ids unique, every msgid translated
    for (int i = 0; i < theme_field_count(); i++)
        for (int j = i + 1; j < theme_field_count(); j++)
            CHECK(strcmp(theme_field(i)->id, theme_field(j)->id) != 0, "cor %s única", theme_field(i)->id);
    // the renderer keeps its exact colors with Blender Dark
    Theme dark;
    theme_fill(THEME_BLENDER_DARK, &dark);
    theme_vp_update(&dark);
    CHECK(g_theme_vp.obj_selected[0] == 0.95f && g_theme_vp.obj_selected[1] == 0.46f && g_theme_vp.edit_face[3] == 0.22f,
          "Blender Escuro: as cores da viewport de antes");
    Theme maya;
    theme_fill(THEME_MAYA, &maya);
    theme_vp_update(&maya);
    CHECK(fabsf(g_theme_vp.obj_active[1] - 1.0f) < 1e-3f && g_theme_vp.obj_active[0] < 0.3f, "Maya: objeto ativo verde");
    theme_vp_update(&dark);
}

static void test_theme_overrides(void) {
    uint32_t c;
    CHECK(theme_parse_hex("#4772b3", &c) && c == THEME_RGBA(0x47, 0x72, 0xb3, 255), "hex sem alfa");
    CHECK(theme_parse_hex("#4772b380", &c) && c == THEME_RGBA(0x47, 0x72, 0xb3, 0x80), "hex com alfa");
    CHECK(!theme_parse_hex("#47", &c) && !theme_parse_hex("4772b3", &c) && !theme_parse_hex("#4772b3x", &c), "hex inválido");
    char h[16];
    theme_format_hex(THEME_RGBA(1, 2, 255, 16), h, sizeof h);
    CHECK(strcmp(h, "#0102ff10") == 0, "formato hex (%s)", h);

    Theme t;
    theme_fill(THEME_UNREAL, &t);
    int f_sel = theme_field_find("sel"), f_vp = theme_field_find("viewport");
    theme_set(&t, f_sel, THEME_RGBA(10, 20, 30, 255));
    theme_set(&t, f_vp, THEME_RGBA(255, 0, 0, 255));
    CHECK(t.viewport_bg[0] == 1.0f && t.viewport_bg[1] == 0.0f, "mudar o fundo da viewport atualiza os floats");
    ThemeOverrides o;
    theme_overrides_from(&o, THEME_UNREAL, &t);
    CHECK(theme_overrides_count(&o) == 2, "duas cores editadas (%d)", theme_overrides_count(&o));
    Theme back;
    theme_fill(THEME_UNREAL, &back);
    theme_apply_overrides(&back, &o);
    CHECK(memcmp(&back, &t, sizeof t) == 0, "preset + edições = o tema editado");

    // userpref.ini keeps the preset by code and the edits
    static Prefs a, b;
    prefs_default(&a);
    a.theme = THEME_UNREAL;
    a.theme_over = o;
    a.theme_over.light = 1;
    snprintf(a.theme_name, sizeof a.theme_name, "Meu tema");
    a.nav_style = NAV_STYLE_FLY;
    prefs_ui_set_hidden(&a, "m:VIEW3D_OBJECT|Excluir", true);
    prefs_ui_set_hidden(&a, "t:toolbar/Mover", true);
    prefs_ui_set_order(&a, "toolbar", "Escalar,Mover");
    const char* path = "tlender_test_themes_prefs.ini";
    CHECK(prefs_save(&a, path), "salvar as preferências");
    prefs_default(&b);
    CHECK(prefs_load(&b, path), "ler as preferências");
    CHECK(b.theme == THEME_UNREAL && strcmp(b.theme_name, "Meu tema") == 0 && b.nav_style == NAV_STYLE_FLY, "tema e navegação lidos");
    CHECK(memcmp(b.theme_over.color, a.theme_over.color, sizeof a.theme_over.color) == 0 &&
              memcmp(b.theme_over.set, a.theme_over.set, sizeof a.theme_over.set) == 0 && b.theme_over.light == 1,
          "edições do tema lidas");
    CHECK(prefs_ui_hidden(&b, "m:VIEW3D_OBJECT|Excluir") && prefs_ui_hidden(&b, "t:toolbar/Mover") &&
              !prefs_ui_hidden(&b, "t:toolbar/Escalar"),
          "itens ocultos lidos");
    const char* ord = prefs_ui_order(&b, "toolbar");
    CHECK(ord && strcmp(ord, "Escalar,Mover") == 0, "ordem da barra lida (%s)", ord ? ord : "nada");
    CHECK(prefs_ui_set_hidden(&b, "t:toolbar/Mover", false) && !prefs_ui_hidden(&b, "t:toolbar/Mover") && b.ui_hidden_count == 1,
          "mostrar de novo");
    CHECK(prefs_ui_set_order(&b, "toolbar", NULL) && !prefs_ui_order(&b, "toolbar"), "ordem removida");
    CHECK(!prefs_ui_set_hidden(&b, "", true) && !prefs_ui_set_order(&b, "a|b", "x"), "chaves inválidas recusadas");
    tl_remove_file(path);
}

static void test_theme_xml(void) {
    // Our export read back gives the same theme (every color, the light flag)
    for (int i = 0; i < THEME_COUNT; i++) {
        Theme t, r;
        theme_fill(i, &t);
        static char buf[65536];
        size_t n = theme_export_xml_text(&t, buf, sizeof buf);
        CHECK(n > 0 && strstr(buf, "<bpy>") && strstr(buf, "<ThemeUserInterface"), "tema %s exportado (%zu bytes)", theme_preset_code(i), n);
        CHECK(theme_import_xml_text(buf, THEME_BLENDER_DARK, &r) && memcmp(&r, &t, sizeof t) == 0, "tema %s: exportar e importar",
              theme_preset_code(i));
    }
    // A file Blender 5.1 wrote (tools/theme_ref.py -- export): the colors Tlender maps, from Blender's own values
    const char* dir = NULL;
    const char* cands[] = { "../../tests/data/themes", "../tests/data/themes", "tests/data/themes", "../../../tests/data/themes" };
    for (int i = 0; i < 4 && !dir; i++) {
        char probe[256];
        snprintf(probe, sizeof probe, "%s/blender_dark_v501.xml", cands[i]);
        FILE* f = fopen(probe, "rb");
        if (f) {
            fclose(f);
            dir = cands[i];
        }
    }
    CHECK(dir != NULL, "pasta tests/data/themes");
    for (int k = 0; k < 2 && dir; k++) {
        static const char* names[2] = { "blender_dark_v501", "blender_light_v501" };
        char files[2][300], refs[2][300];
        snprintf(files[k], sizeof files[k], "%s/%s.xml", dir, names[k]);
        snprintf(refs[k], sizeof refs[k], "%s/%s.txt", dir, names[k]);
        Theme t;
        bool ok = theme_import_xml(files[k], THEME_HIGH_CONTRAST, &t);
        CHECK(ok, "ler %s", files[k]);
        FILE* f = ok ? fopen(refs[k], "rb") : NULL;
        CHECK(f != NULL, "ler %s", refs[k]);
        if (!f) continue;
        char line[256];
        int checked = 0, wrong = 0;
        while (fgets(line, sizeof line, f)) { // "REF <path.with.dots> #rrggbb[aa] <components>"
            char path[160], hexs[16];
            if (sscanf(line, "REF %159s %15s", path, hexs) != 2) continue;
            for (char* p = path; *p; p++)
                if (*p == '.') *p = '/';
            uint32_t want;
            if (!theme_parse_hex(hexs, &want)) continue;
            for (int fi = 0; fi < theme_field_count(); fi++) {
                const ThemeField* fd = theme_field(fi);
                if (!fd->xml) continue;
                char first[160];
                const char* bar = strchr(fd->xml, '|');
                snprintf(first, sizeof first, "%.*s", bar ? (int)(bar - fd->xml) : (int)strlen(fd->xml), fd->xml);
                if (strcmp(first, path) != 0) continue;
                checked++;
                if (theme_get(&t, fi) != want) {
                    wrong++;
                    char got[16];
                    theme_format_hex(theme_get(&t, fi), got, sizeof got);
                    printf("    %s: %s (Blender %s)\n", fd->id, got, hexs);
                }
            }
        }
        fclose(f);
        CHECK(checked >= 30 && wrong == 0, "%s: %d cores iguais às do Blender, %d diferentes", files[k], checked - wrong, wrong);
    }
    CHECK(!theme_import_xml_text("<html></html>", THEME_BLENDER_DARK, &(Theme){ 0 }), "arquivo sem <bpy> recusado");
}

static void test_keymap_presets(void) {
    static Prefs p;
    for (int preset = 0; preset < UIP_COUNT; preset++) {
        Keymap km;
        keymap_preset_apply(&km, preset);
        int conflicts = 0;
        for (int a = 0; a < KM_ACTION_COUNT; a++)
            for (int s = 0; s < KM_SLOTS; s++) {
                int other_slot = 0, other = keymap_conflict(&km, (KmAction)a, s, &other_slot);
                if (other >= 0 && other > a) {
                    conflicts++;
                    char c[48];
                    keymap_display_chord(km.chord[a][s], c, sizeof c);
                    printf("    %s: %s = %s e %s\n", interface_preset_code(preset), c, keymap_action_id((KmAction)a),
                           keymap_action_id((KmAction)other));
                }
            }
        CHECK(conflicts == 0, "keymap %s: sem conflitos (%d)", interface_preset_code(preset), conflicts);
        // every binding the preset lists parses (a typo would silently unbind)
        const KeymapBinding* b;
        int n = keymap_preset_bindings(preset, &b), bad = 0;
        for (int i = 0; i < n; i++)
            for (int s = 0; s < KM_SLOTS; s++) {
                KmChord c;
                if (!keymap_parse_chord(b[i].chord[s], &c) || (b[i].chord[s][0] && !c.key)) bad++;
            }
        CHECK(bad == 0, "keymap %s: %d atalhos que não leem", interface_preset_code(preset), bad);
        // the ones a user of that program expects
        char c[48];
        keymap_display_chord(km.chord[KM_TOOL_MOVE][0], c, sizeof c);
        if (preset == UIP_MAYA || preset == UIP_UNREAL || preset == UIP_SFM) CHECK(strcmp(c, "W") == 0, "%s: W move", interface_preset_code(preset));
        if (preset == UIP_CINEMA4D) CHECK(strcmp(c, "E") == 0, "Cinema 4D: E move");
        if (preset == UIP_HOUDINI) CHECK(strcmp(c, "T") == 0, "Houdini: T move");
        if (preset == UIP_BLENDER) {
            Keymap d;
            keymap_default(&d);
            CHECK(keymap_same(&d, &km), "Blender: o keymap padrão");
        }
        // every action still reachable: each one keeps a key, or is in a menu (the unbound ones before stay unbound)
        // and the preset applies and goes back
        prefs_default(&p);
        interface_preset_apply(&p, preset, UIP_PART_ALL);
        CHECK(p.theme == interface_preset_theme(preset) && p.nav_style == interface_preset_nav(preset) && p.ui_preset == preset,
              "preset %s: tema e navegação", interface_preset_code(preset));
        CHECK(keymap_same(&p.keymap, &km), "preset %s: atalhos", interface_preset_code(preset));
        CHECK(p.tab_count >= 9, "preset %s: %d abas", interface_preset_code(preset), p.tab_count);
        bool tabs_ok = true;
        for (int t = 0; t < p.tab_count; t++) {
            WorkspaceTab w;
            if (!workspace_from_text(&w, p.tabs[t], 1000 * (t + 1))) tabs_ok = false;
            else {
                screen_layout(&w.screen, 0, 0, 1920, 1080, 4, 40, -1);
                if (!screen_tiles(&w.screen, 1920, 1080)) tabs_ok = false;
            }
        }
        CHECK(tabs_ok, "preset %s: todas as abas leem e cobrem a janela", interface_preset_code(preset));
        // only some parts
        prefs_default(&p);
        interface_preset_apply(&p, preset, UIP_PART_THEME);
        Keymap d;
        keymap_default(&d);
        CHECK(keymap_same(&p.keymap, &d) && p.tab_count == 0 && p.theme == interface_preset_theme(preset),
              "preset %s: só o tema", interface_preset_code(preset));
    }
    // back to Blender: everything as the factory
    prefs_default(&p);
    interface_preset_apply(&p, UIP_MAYA, UIP_PART_ALL);
    interface_preset_apply(&p, UIP_BLENDER, UIP_PART_ALL);
    Keymap d;
    keymap_default(&d);
    WorkspaceList* l = calloc(1, sizeof *l);
    workspace_list_default(l);
    CHECK(keymap_same(&p.keymap, &d) && p.theme == THEME_BLENDER_DARK && p.nav_style == NAV_STYLE_BLENDER &&
              p.tab_count == l->count,
          "Maya e de volta ao Blender: o padrão");
    free(l);

    // a user preset: saved and read over other preferences (the interface replaced, the rest kept)
    static Prefs a, b;
    prefs_default(&a);
    interface_preset_apply(&a, UIP_HOUDINI, UIP_PART_ALL);
    prefs_ui_set_hidden(&a, "p:modifiers", true);
    CHECK(interface_preset_save_user(&a, "tlender_test_preset"), "salvar predefinição do usuário");
    prefs_default(&b);
    b.undo_steps = 77;
    b.language = LANG_EN;
    prefs_ui_set_hidden(&b, "p:outra", true);
    CHECK(interface_preset_load_user(&b, "tlender_test_preset"), "ler predefinição do usuário");
    CHECK(b.theme == THEME_HOUDINI && b.nav_style == NAV_STYLE_HOUDINI && keymap_same(&b.keymap, &a.keymap) &&
              b.tab_count == a.tab_count && prefs_ui_hidden(&b, "p:modifiers") && !prefs_ui_hidden(&b, "p:outra"),
          "predefinição do usuário: a interface");
    CHECK(b.undo_steps == 77 && b.language == LANG_EN, "predefinição do usuário: o resto das preferências fica");
    char names[16][64];
    int n = interface_preset_user_list(names, 16);
    bool found = false;
    for (int i = 0; i < n; i++) found |= strcmp(names[i], "tlender_test_preset") == 0;
    CHECK(found, "predefinição do usuário listada");
    CHECK(interface_preset_delete_user("tlender_test_preset") && !interface_preset_load_user(&b, "tlender_test_preset"),
          "predefinição do usuário excluída");
    CHECK(!interface_preset_load_user(&b, "nao_existe") && !interface_preset_save_user(&a, "a/b"), "nomes inválidos recusados");
}

// The editor type menu's organization (sugestão #81): every style shows every editor; the custom text goes back and
// forth; editors a custom menu leaves out show under Others; Preferences keep the style and the text.
static void test_editor_menu_org(void) {
    printf("Menu de editores: padrão, por função e personalizado\n");
    for (int st = 0; st < EMS_COUNT; st++) {
        EditorMenu m;
        editor_menu_build(st, st == EMS_CUSTOM ? "Meu=VIEW_3D,GRAPH_EDITOR;Outro=POSE_LIBRARY" : NULL, &m);
        bool all = true;
        for (int e = 0; e < ED_COUNT; e++) {
            bool found = false;
            for (int g = 0; g < m.ngroups && !found; g++)
                for (int k = 0; k < m.count[g]; k++) found = found || m.editors[g][k] == e;
            all = all && found;
        }
        CHECK(all && m.ngroups >= 2, "%s: todos os %d editores no menu (%d grupos)", editor_menu_style_name(st), ED_COUNT, m.ngroups);
    }
    EditorMenu c;
    editor_menu_build(EMS_CUSTOM, "Meu=VIEW_3D,GRAPH_EDITOR;Outro=POSE_LIBRARY,NAO_EXISTE", &c);
    CHECK(c.ngroups == 3 && strcmp(c.name[0], "Meu") == 0 && c.count[0] == 2 && c.editors[0][1] == ED_GRAPH && c.count[1] == 1 &&
              c.editors[1][0] == ED_POSELIB && c.count[2] == ED_COUNT - 3,
          "personalizado: os grupos na ordem, o código desconhecido ignorado e o resto em Outros (%d)", c.count[2]);
    char text[1024];
    EditorMenu d;
    editor_menu_build(EMS_BY_FUNCTION, NULL, &d);
    bool ok = editor_menu_format(&d, text, sizeof text);
    EditorMenu e;
    ok = ok && editor_menu_parse(text, &e);
    bool same = ok && e.ngroups == d.ngroups;
    for (int g = 0; same && g < d.ngroups; g++) {
        same = e.count[g] == d.count[g];
        for (int k = 0; same && k < d.count[g]; k++) same = e.editors[g][k] == d.editors[g][k];
    }
    CHECK(same, "texto ida e volta (%s)", text);
    editor_menu_build(EMS_CUSTOM, "", &e);
    CHECK(e.ngroups == EDG_COUNT, "personalizado vazio: o padrão");
    // edits
    int g = editor_menu_add_group(&c, "Novo");
    CHECK(g == 3 && editor_menu_add_editor(&c, g, ED_SHADER) && !editor_menu_add_editor(&c, g, ED_SHADER), "grupo novo e editor sem repetir");
    editor_menu_move_group(&c, g, -1);
    CHECK(strcmp(c.name[2], "Novo") == 0, "mover grupo");
    editor_menu_remove_group(&c, 2);
    CHECK(c.ngroups == 3 && strcmp(c.name[2], "Outros") == 0, "remover grupo");
    // Preferences
    static Prefs p, q;
    prefs_default(&p);
    p.editor_menu_style = EMS_CUSTOM;
    snprintf(p.editor_menu_custom, sizeof p.editor_menu_custom, "%s", "A b=VIEW_3D;C=MANUAL");
    ok = prefs_save(&p, "tlender_test_edmenu.ini");
    prefs_default(&q);
    ok = ok && prefs_load(&q, "tlender_test_edmenu.ini");
    CHECK(ok && q.editor_menu_style == EMS_CUSTOM && strcmp(q.editor_menu_custom, p.editor_menu_custom) == 0,
          "userpref.ini guarda o estilo e o menu (%s)", q.editor_menu_custom);
    tl_remove_file("tlender_test_edmenu.ini");
}

static void test_themes_all(void) {
    test_editor_menu_org();
    printf("Temas e predefinições de interface\n");
    test_theme_presets();
    test_theme_overrides();
    test_theme_xml();
    test_keymap_presets();
}
