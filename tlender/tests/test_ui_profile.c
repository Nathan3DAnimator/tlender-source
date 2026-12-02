// Interface profiles as data (ui_profile.h, plan item MI1): the six presets read from data/interface_profiles give the
// same result as the tables that were fixed in C (test_ui_profile_gold.inc), JSON with comments, inheritance and the
// reader's checks. Included by test_core.c after test_themes.c (keymap_same).
#include "interface_preset.h"
#include "io_json.h"
#include "ui_profile.h"
#include "edit.h"
#include "cmd_line.h"
#include "test_log.h"
#include "shortcut_sheet.h"
#include "setup_wizard.h"
#include "marking_menu.h"
#include "ui_menus.h"
#include "ui_strips.h"
#include "appstate.h"
#include "cmd_alias.h"

#include "test_ui_profile_gold.inc"

// A profile of a set against a fixed preset: name, text, theme, navigation, bindings (in order) and tabs.
static bool profile_matches_gold(const UiProfileSet* set, int index, const GoldDef* g, char* why, size_t cap) {
    why[0] = '\0';
    if (index < 0) return snprintf(why, cap, "perfil ausente"), false;
    const UiProfile* p = &set->items[index];
    if (strcmp(p->name, g->name) != 0 || strcmp(p->about, g->about) != 0) return snprintf(why, cap, "nome ou texto"), false;
    if (ui_profile_theme(set, index) != g->theme || ui_profile_nav(set, index) != g->nav)
        return snprintf(why, cap, "tema ou navegação"), false;
    static KeymapBinding keys[KM_ACTION_COUNT];
    int n = ui_profile_keys(set, index, keys, KM_ACTION_COUNT);
    if (n != g->key_count) return snprintf(why, cap, "%d atalhos, esperado %d", n, g->key_count), false;
    for (int i = 0; i < n; i++)
        if (keys[i].action != g->keys[i].action || strcmp(keys[i].chord[0], g->keys[i].chord[0]) != 0 ||
            strcmp(keys[i].chord[1], g->keys[i].chord[1]) != 0)
            return snprintf(why, cap, "atalho %d (%s)", i, keymap_action_id((KmAction)g->keys[i].action)), false;
    const UiProfileTab* tabs;
    int nt = ui_profile_tabs(set, index, &tabs);
    if (nt != g->tab_count) return snprintf(why, cap, "%d abas, esperado %d", nt, g->tab_count), false;
    for (int i = 0; i < nt; i++) {
        const char* a = tabs[i].layout ? tabs[i].layout : "";
        const char* b = g->tabs[i].layout ? g->tabs[i].layout : "";
        if (tabs[i].kind != g->tabs[i].kind || strcmp(tabs[i].name, g->tabs[i].name) != 0 || strcmp(a, b) != 0 ||
            !tabs[i].layout != !g->tabs[i].layout)
            return snprintf(why, cap, "aba %d (%s)", i, g->tabs[i].name), false;
    }
    return true;
}

// The preferences a fixed preset gave (the code of interface_preset.c until 0.22, over the tables of the .inc).
static void gold_apply(Prefs* p, int preset) {
    const GoldDef* g = &GOLD_PRESETS[preset];
    p->theme = g->theme;
    theme_overrides_clear(&p->theme_over);
    p->theme_name[0] = '\0';
    keymap_default(&p->keymap);
    for (int i = 0; i < g->key_count; i++)
        for (int s = 0; s < KM_SLOTS; s++) {
            KmChord c = { 0, 0 };
            keymap_parse_chord(g->keys[i].chord[s], &c);
            p->keymap.chord[g->keys[i].action][s] = c;
        }
    p->keymap_preset = preset;
    p->nav_style = g->nav;
    WorkspaceList* l = calloc(1, sizeof *l);
    if (!g->tab_count) workspace_list_default(l);
    for (int i = 0; i < g->tab_count; i++) {
        int at = workspace_add(l, g->tabs[i].kind, g->tabs[i].name, -1);
        if (at < 0 || !g->tabs[i].layout) continue;
        Screen s;
        if (screen_from_text(&s, g->tabs[i].layout, workspace_new_base(l))) l->tabs[at].screen = s;
    }
    p->tab_count = 0;
    for (int i = 0; i < l->count && i < PREFS_TABS; i++)
        if (workspace_to_text(&l->tabs[i], p->tabs[p->tab_count], PREFS_TAB_LEN)) p->tab_count++;
    p->tab_active = 0;
    free(l);
    p->ui_preset = preset;
}

static void test_profiles_builtin(void) {
    printf("perfis de interface: os 6 do programa lidos do JSON = as tabelas fixas\n");
    const UiProfileLog* log = NULL;
    const UiProfileSet* set = ui_profiles_builtin(&log);
    CHECK(set->count == UIP_COUNT && log && log->errors == 0 && log->warnings == 0, "6 perfis sem erro nem aviso (%d, %d erros, %d avisos)",
          set->count, log ? log->errors : -1, log ? log->warnings : -1);
    for (int i = 0; log && i < log->count; i++) printf("    %s\n", log->line[i]);
    Prefs* a = malloc(sizeof *a);
    Prefs* b = malloc(sizeof *b);
    for (int preset = 0; preset < UIP_COUNT; preset++) {
        const GoldDef* g = &GOLD_PRESETS[preset];
        char why[128];
        bool same = profile_matches_gold(set, ui_profile_find(set, g->code), g, why, sizeof why);
        CHECK(same, "%s: o perfil é igual à tabela fixa (%s)", g->code, why);
        // the API of interface_preset.h answers the same
        const KeymapBinding* kb;
        CHECK(strcmp(interface_preset_code(preset), g->code) == 0 && strcmp(interface_preset_name(preset), g->name) == 0 &&
                  strcmp(interface_preset_about(preset), g->about) == 0 && interface_preset_theme(preset) == g->theme &&
                  interface_preset_nav(preset) == g->nav && keymap_preset_bindings(preset, &kb) == g->key_count,
              "%s: código, nome, texto, tema, navegação e número de atalhos pela API", g->code);
        CHECK(i18n_has(interface_preset_about(preset)), "%s: o texto do cartão está na tabela de tradução", g->code);
        // and the preferences it applies are the same, tabs as text included
        prefs_default(a);
        prefs_default(b);
        interface_preset_apply(a, preset, UIP_PART_ALL);
        gold_apply(b, preset);
        bool tabs = a->tab_count == b->tab_count;
        for (int i = 0; tabs && i < a->tab_count; i++) tabs = strcmp(a->tabs[i], b->tabs[i]) == 0;
        CHECK(a->theme == b->theme && a->nav_style == b->nav_style && a->ui_preset == b->ui_preset &&
                  a->keymap_preset == b->keymap_preset && keymap_same(&a->keymap, &b->keymap),
              "%s: tema, navegação e atalhos aplicados iguais", g->code);
        CHECK(tabs, "%s: as %d abas aplicadas iguais (texto)", g->code, a->tab_count);
    }
    free(a);
    free(b);

    // The test of the test: one binding changed in the file and the comparison fails.
    size_t len = 0;
    const char* maya = ui_profile_builtin_text("maya", &len);
    char* edit = maya ? malloc(len + 1) : NULL;
    CHECK(edit != NULL, "o texto do perfil Maya embutido");
    if (edit) {
        memcpy(edit, maya, len);
        edit[len] = '\0';
        char* w = strstr(edit, "[\"TOOL_MOVE\", \"W\"]");
        CHECK(w != NULL, "o W do Maya no arquivo");
        if (w) w[strlen("[\"TOOL_MOVE\", \"")] = 'T'; // W -> T: still a valid chord, with no conflict that matters here
        static UiProfileSet s2;
        UiProfileLog l2 = { 0 };
        size_t bl = 0;
        const char* blender = ui_profile_builtin_text("blender", &bl);
        ui_profile_set_add(&s2, blender, bl, "blender", &l2);
        int at = ui_profile_set_add(&s2, edit, len, "maya", &l2);
        ui_profile_set_link(&s2, &l2);
        char why[128];
        CHECK(at >= 0 && !profile_matches_gold(&s2, at, &GOLD_PRESETS[UIP_MAYA], why, sizeof why) && strstr(why, "TOOL_MOVE"),
              "um atalho mudado no arquivo faz a comparação falhar (%s)", why);
        ui_profile_set_free(&s2);
        free(edit);
    }
}

static void test_profiles_json_comments(void) {
    printf("perfis de interface: JSON com comentários\n");
    const char* text = "// cabeçalho\n{ \"a\": 1, /* no meio */ \"b\": \"x // não é comentário\", // fim da linha\n \"c\": [1, /* dentro */ 2] }\n// fim";
    JsonDoc doc;
    char err[128];
    CHECK(!json_parse(text, strlen(text), &doc, err, sizeof err), "o leitor comum recusa comentários (glTF e os outros formatos)");
    bool ok = json_parse_ex(text, strlen(text), JSON_COMMENTS, &doc, err, sizeof err);
    CHECK(ok && json_get_int(&doc.root, "a", 0) == 1 && strcmp(json_get_str(&doc.root, "b", ""), "x // não é comentário") == 0 &&
              json_len(json_get(&doc.root, "c")) == 2,
          "com JSON_COMMENTS: // e /* */ são espaço, dentro de texto não (%s)", err);
    if (ok) json_free(&doc);
    const char* open = "{ \"a\": 1 /* sem fechar }";
    CHECK(!json_parse_ex(open, strlen(open), JSON_COMMENTS, &doc, err, sizeof err), "comentário sem fechar: erro");
    const char* slash = "{ \"a\": / 1 }";
    CHECK(!json_parse_ex(slash, strlen(slash), JSON_COMMENTS, &doc, err, sizeof err), "uma barra sozinha: erro");
}

static int profile_add(UiProfileSet* set, const char* text, UiProfileLog* log) {
    return ui_profile_set_add(set, text, strlen(text), "teste", log);
}

static void test_profiles_inherit(void) {
    printf("perfis de interface: herança\n");
    static UiProfileSet set;
    UiProfileLog log = { 0 };
    size_t len = 0;
    const char* t = ui_profile_builtin_text("blender", &len);
    ui_profile_set_add(&set, t, len, "blender", &log);
    t = ui_profile_builtin_text("maya", &len);
    ui_profile_set_add(&set, t, len, "maya", &log);
    // the son comes before the father in the set: the order of the files doesn't matter
    int neto = profile_add(&set, "{ \"codigo\": \"neto\", \"nome\": \"Neto\", \"herda\": \"filho\","
                                 " \"teclas\": [[\"TOOL_MOVE\", \"G\"]], \"termos\": { \"Empty\": \"Null\" } }", &log);
    int filho = profile_add(&set, "{ \"codigo\": \"filho\", \"nome\": \"Filho\", \"herda\": \"maya\", \"mouse\": { \"base\": \"voo\" },"
                                  " \"teclas\": [[\"TOOL_MOVE\", \"T\", \"Shift+T\"], [\"HELP\", \"F1\"]],"
                                  " \"menus\": { \"barra\": [\"@file\"] }, \"termos\": { \"Empty\": \"Locator\" } }", &log);
    bool linked = ui_profile_set_link(&set, &log);
    CHECK(linked && neto >= 0 && filho >= 0 && log.errors == 0, "blender <- maya <- filho <- neto carregam (%d erros)", log.errors);
    for (int i = 0; i < log.count; i++) printf("    %s\n", log.line[i]);
    int maya = ui_profile_find(&set, "MAYA");
    CHECK(maya >= 0 && ui_profile_find(&set, "Maya") == maya && ui_profile_find(&set, "nada") < 0, "achar pelo código, sem ligar para maiúsculas");
    CHECK(ui_profile_theme(&set, neto) == THEME_MAYA && ui_profile_nav(&set, neto) == NAV_STYLE_FLY && ui_profile_nav(&set, maya) == NAV_STYLE_ALT,
          "o tema vem do Maya, a navegação do filho");
    static KeymapBinding km[KM_ACTION_COUNT], kf[KM_ACTION_COUNT], kn[KM_ACTION_COUNT];
    int nm = ui_profile_keys(&set, maya, km, KM_ACTION_COUNT);
    int nf = ui_profile_keys(&set, filho, kf, KM_ACTION_COUNT);
    int nn = ui_profile_keys(&set, neto, kn, KM_ACTION_COUNT);
    const KeymapBinding *move_f = NULL, *move_n = NULL, *help_n = NULL, *undo_n = NULL;
    for (int i = 0; i < nf; i++) if (kf[i].action == KM_TOOL_MOVE) move_f = &kf[i];
    for (int i = 0; i < nn; i++) {
        if (kn[i].action == KM_TOOL_MOVE) move_n = &kn[i];
        if (kn[i].action == KM_HELP) help_n = &kn[i];
        if (kn[i].action == KM_UNDO) undo_n = &kn[i];
    }
    CHECK(nf == nm + 1 && nn == nf, "os atalhos somam: Maya %d, filho %d (um novo), neto %d (troca um)", nm, nf, nn);
    CHECK(move_f && strcmp(move_f->chord[0], "T") == 0 && strcmp(move_f->chord[1], "Shift+T") == 0, "o filho troca o W do Maya por T");
    CHECK(move_n && strcmp(move_n->chord[0], "G") == 0 && strcmp(move_n->chord[1], "") == 0, "o neto troca por G (e o segundo atalho some)");
    CHECK(help_n && strcmp(help_n->chord[0], "F1") == 0 && undo_n && strcmp(undo_n->chord[1], "Z") == 0,
          "o neto mantém o F1 do filho e o Z do Maya");
    const UiProfileTab *tm, *tn;
    CHECK(ui_profile_tabs(&set, neto, &tn) == ui_profile_tabs(&set, maya, &tm) && tn == tm && tn && strcmp(tn[0].name, "Modeling") == 0,
          "as abas vêm do Maya");
    const UiProfileTab* tb;
    CHECK(ui_profile_tabs(&set, ui_profile_find(&set, "blender"), &tb) == 0, "o Blender não tem abas próprias (as do programa)");
    const JsonValue* menus = ui_profile_layer(&set, neto, UIPL_MENUS);
    const JsonValue* terms = ui_profile_layer(&set, neto, UIPL_TERMS);
    CHECK(menus && json_len(json_get(menus, "barra")) == 1 && terms && strcmp(json_get_str(terms, "Empty", ""), "Null") == 0 &&
              json_len(json_get(ui_profile_layer(&set, maya, UIPL_MENUS), "barra")) > 1 && !ui_profile_layer(&set, neto, UIPL_NEW_SCENE) && ui_profile_layer(&set, neto, UIPL_HELP) == ui_profile_layer(&set, maya, UIPL_HELP) &&
              ui_profile_layer(&set, neto, UIPL_ICONS) == ui_profile_layer(&set, maya, UIPL_ICONS), // the icons (MI7): the Maya's, inherited
          "camadas guardadas: menus do filho, termos do neto, nada onde ninguém escreveu");
    CHECK(ui_profile_theme(&set, -1) == THEME_BLENDER_DARK && ui_profile_nav(&set, 99) == NAV_STYLE_BLENDER &&
              ui_profile_keys(&set, -1, kn, KM_ACTION_COUNT) == 0,
          "índice inválido responde como o Blender");
    ui_profile_set_free(&set);
}

// One bad file: it is refused and the log says `expect`.
static void profile_refused(const char* what, const char* text, const char* expect) {
    static UiProfile p;
    UiProfileLog log = { 0 };
    bool ok = ui_profile_parse(&p, text, strlen(text), "teste", &log);
    bool said = false;
    for (int i = 0; i < log.count; i++) said |= strstr(log.line[i], expect) != NULL;
    CHECK(!ok && log.errors > 0 && said, "recusado: %s (%s)", what, log.count ? log.line[0] : "sem mensagem");
    if (ok) ui_profile_free(&p);
}

static void test_profiles_validation(void) {
    printf("perfis de interface: validação\n");
    i18n_set_language(LANG_PT_BR);
#define HEAD "\"codigo\": \"t\", \"nome\": \"T\", \"herda\": \"blender\""
    profile_refused("JSON quebrado", "{ \"codigo\": ", "JSON inválido");
    profile_refused("uma lista no lugar do objeto", "[1, 2]", "precisa ser um objeto");
    profile_refused("sem código", "{ \"nome\": \"T\" }", "\"codigo\"");
    profile_refused("código com maiúscula", "{ \"codigo\": \"Maya\", \"nome\": \"T\" }", "\"codigo\"");
    profile_refused("sem nome", "{ \"codigo\": \"t\" }", "\"nome\"");
    profile_refused("versão mais nova", "{ " HEAD ", \"versao\": 99 }", "versão 99");
    profile_refused("herda que não é texto", "{ \"codigo\": \"t\", \"nome\": \"T\", \"herda\": 3 }", "\"herda\"");
    profile_refused("tema que não é objeto", "{ " HEAD ", \"tema\": \"MAYA\" }", "\"tema\" precisa ser um objeto");
    profile_refused("teclas que não é lista", "{ " HEAD ", \"teclas\": {} }", "\"teclas\" precisa ser uma lista");
    profile_refused("tema desconhecido", "{ " HEAD ", \"tema\": { \"preset\": \"ROSA\" } }", "ROSA");
    profile_refused("navegação desconhecida", "{ " HEAD ", \"mouse\": { \"base\": \"trackball\" } }", "trackball");
    profile_refused("atalho mal formado", "{ " HEAD ", \"teclas\": [[\"TOOL_MOVE\"]] }", "teclas[0]");
    profile_refused("ação desconhecida", "{ " HEAD ", \"teclas\": [[\"UNDO\", \"Z\"], [\"VOAR\", \"W\"]] }", "teclas[1]: ação desconhecida \"VOAR\"");
    profile_refused("atalho que não lê", "{ " HEAD ", \"teclas\": [[\"UNDO\", \"Ctrl+Banana\"]] }", "Ctrl+Banana");
    profile_refused("ação repetida", "{ " HEAD ", \"teclas\": [[\"UNDO\", \"Z\"], [\"UNDO\", \"Y\"]] }", "duas vezes");
    profile_refused("layouts que não é lista", "{ " HEAD ", \"janela\": { \"layouts\": {} } }", "janela.layouts");
    profile_refused("tipo de aba desconhecido", "{ " HEAD ", \"janela\": { \"layouts\": [{ \"tipo\": \"NADA\", \"nome\": \"A\" }] } }", "NADA");
    profile_refused("aba sem nome", "{ " HEAD ", \"janela\": { \"layouts\": [{ \"tipo\": \"LAYOUT\" }] } }", "\"nome\"");
    profile_refused("áreas que não leem", "{ " HEAD ", \"janela\": { \"layouts\": [{ \"tipo\": \"LAYOUT\", \"nome\": \"A\", \"areas\": \"R0.5(VIEW_3D\" }] } }",
                    "\"areas\"");

    // Warnings: the profile loads
    static UiProfile p;
    UiProfileLog log = { 0 };
    const char* warn = "{ " HEAD ", \"temas\": {}, \"teclas\": [[\"@segurar:SNAP_GRID\", \"X\"], [\"UNDO\", \"Z\"]],"
                       " \"janela\": { \"topo\": [\"barra_menus\"], \"layouts\": [] }, \"comportamentos\": { \"selecao\": \"maya\" } }";
    bool ok = ui_profile_parse(&p, warn, strlen(warn), "teste", &log);
    CHECK(ok && log.errors == 0 && log.warnings == 2 && strstr(log.line[0], "temas") && strstr(log.line[1], "@segurar"),
          "chave desconhecida e tecla segurada: 2 avisos, o perfil carrega (%d erros, %d avisos)", log.errors, log.warnings);
    CHECK(ok && p.key_count == 1 && p.keys[0].action == KM_UNDO && p.has_tabs && p.tab_count == 0 && p.layer[UIPL_BEHAVIOR] &&
              p.layer[UIPL_WINDOW] && !p.layer[UIPL_THEME] && p.theme < 0,
          "o que foi lido: 1 atalho, lista de abas vazia, camadas guardadas");
    if (ok) ui_profile_free(&p);

    // The set: repeated code, missing base, loop, base without theme; the ones that inherit a dropped profile go too
    static UiProfileSet set;
    memset(&log, 0, sizeof log);
    size_t len = 0;
    const char* t = ui_profile_builtin_text("blender", &len);
    ui_profile_set_add(&set, t, len, "blender", &log);
    CHECK(profile_add(&set, "{ \"codigo\": \"blender\", \"nome\": \"Outro\", \"tema\": { \"preset\": \"MAYA\" }, \"mouse\": { \"base\": \"alt\" } }", &log) < 0 &&
              log.errors == 1 && strstr(log.line[0], "repetido"),
          "código repetido: recusado");
    profile_add(&set, "{ \"codigo\": \"orfao\", \"nome\": \"O\", \"herda\": \"sumiu\" }", &log);
    profile_add(&set, "{ \"codigo\": \"filho_do_orfao\", \"nome\": \"F\", \"herda\": \"orfao\" }", &log);
    profile_add(&set, "{ \"codigo\": \"a\", \"nome\": \"A\", \"herda\": \"b\" }", &log);
    profile_add(&set, "{ \"codigo\": \"b\", \"nome\": \"B\", \"herda\": \"a\" }", &log);
    profile_add(&set, "{ \"codigo\": \"raiz_vazia\", \"nome\": \"R\" }", &log);
    profile_add(&set, "{ \"codigo\": \"bom\", \"nome\": \"Bom\", \"herda\": \"blender\" }", &log);
    int before = log.errors;
    bool linked = ui_profile_set_link(&set, &log);
    CHECK(!linked && set.count == 2 && ui_profile_find(&set, "blender") >= 0 && ui_profile_find(&set, "bom") >= 0 && log.errors == before + 5,
          "base que não existe, quem herda dela, laço e base sem tema saem; os bons ficam (%d perfis, %d erros novos)", set.count,
          log.errors - before);
    bool base_ok = set.count == 2 && set.items[ui_profile_find(&set, "bom")].base_index == ui_profile_find(&set, "blender");
    CHECK(base_ok, "o perfil bom continua ligado à base depois da limpeza");
    for (int i = 0; i < log.count; i++) printf("    %s\n", log.line[i]);
    ui_profile_set_free(&set);
#undef HEAD
}

// --- MI44: the Blender profile frozen ---------------------------------------------------------------------------------

static bool same_text_no_cr(const char* a, const char* b) {
    for (;;) {
        while (*a == '\r') a++;
        while (*b == '\r') b++;
        if (*a != *b) return false;
        if (!*a) return true;
        a++, b++;
    }
}

static const char* profile_blender_path(char* out, size_t cap) {
    snprintf(out, cap, "%s/data/interface_profiles/blender/perfil.json", TLENDER_SOURCE_DIR);
    return out;
}

// tlender_tests profiles-export: the file written again from the code (after a default changed on purpose).
static bool profile_export_blender(void) {
    char path[1024];
    char* text = ui_profile_blender_text();
    FILE* f = text ? tl_fopen(profile_blender_path(path, sizeof path), "wb") : NULL;
    bool ok = f && fwrite(text, 1, strlen(text), f) == strlen(text);
    if (f) ok = fclose(f) == 0 && ok;
    printf("%s: %s\n", ok ? "gravado" : "NÃO gravado", path);
    free(text);
    return ok;
}

static void test_profiles_blender_golden(void) {
    printf("perfil Blender congelado (teste dourado): tema, atalhos e abas de fábrica\n");
    char* now = ui_profile_blender_text();
    const char* frozen = ui_profile_builtin_text("blender", NULL);
    CHECK(now && frozen && same_text_no_cr(now, frozen),
          "o perfil Blender do código é igual ao arquivo congelado (mudou um padrão de propósito? tlender_tests profiles-export)");
    // the file on disk is the embedded one (a build that forgot to embed again)
    char path[1024];
    FILE* f = tl_fopen(profile_blender_path(path, sizeof path), "rb");
    char* disk = NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        disk = malloc((size_t)n + 1);
        disk[fread(disk, 1, (size_t)n, f)] = '\0';
        fclose(f);
    }
    CHECK(disk && frozen && same_text_no_cr(disk, frozen), "o arquivo em data/interface_profiles é o embutido");
    free(disk);

    // The test of the test: one default changed and the text is another.
    Keymap* km = malloc(sizeof *km);
    Theme* th = malloc(sizeof *th);
    WorkspaceList* tabs = calloc(1, sizeof *tabs);
    keymap_default(km);
    theme_fill(THEME_BLENDER_DARK, th);
    workspace_list_default(tabs);
    char* base = ui_profile_blender_text_from(km, th, tabs);
    CHECK(base && now && strcmp(base, now) == 0, "com os padrões, o texto é o mesmo");
    keymap_parse_chord("Ctrl+Alt+F7", &km->chord[KM_UNDO][1]);
    char* t1 = ui_profile_blender_text_from(km, th, tabs);
    keymap_default(km);
    theme_set(th, 0, theme_get(th, 0) ^ 0x00010000u);
    char* t2 = ui_profile_blender_text_from(km, th, tabs);
    theme_fill(THEME_BLENDER_DARK, th);
    tabs->count--;
    char* t3 = ui_profile_blender_text_from(km, th, tabs);
    workspace_list_default(tabs);
    snprintf(tabs->tabs[0].name, sizeof tabs->tabs[0].name, "Outro");
    char* t4 = ui_profile_blender_text_from(km, th, tabs);
    CHECK(t1 && frozen && !same_text_no_cr(t1, frozen), "um atalho padrão mudado: o teste dourado falharia");
    CHECK(t2 && frozen && !same_text_no_cr(t2, frozen), "uma cor do tema mudada: falharia");
    CHECK(t3 && t4 && frozen && !same_text_no_cr(t3, frozen) && !same_text_no_cr(t4, frozen), "uma aba a menos ou com outro nome: falharia");
    free(base), free(t1), free(t2), free(t3), free(t4), free(now);
    free(km), free(th), free(tabs);

    // and the file still reads as a profile, with nothing of the frozen part leaking into what the others inherit
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    int b = ui_profile_find(set, "blender");
    static KeymapBinding keys[KM_ACTION_COUNT];
    const UiProfileTab* pt;
    CHECK(b >= 0 && ui_profile_keys(set, b, keys, KM_ACTION_COUNT) == 0 && ui_profile_tabs(set, b, &pt) == 0 &&
              json_len(json_get(json_get(&set->items[b].doc.root, "congelado"), "teclas")) == (size_t)KM_ACTION_COUNT,
          "o perfil lê: %d ações congeladas, nenhuma herdada pelos outros perfis", KM_ACTION_COUNT);
}

// --- MI1: the user's presets as profiles -------------------------------------------------------------------------------

static void test_profiles_user(void) {
    printf("perfis de interface: predefinições do usuário em JSON\n");
    static Prefs a, by_ini, by_json;
    char dir[1100], ini[1300], path[1300];
    bool have_dir = interface_preset_user_dir(dir, sizeof dir);
    CHECK(have_dir, "a pasta das predefinições do usuário");
    if (!have_dir) return;
    const char* name = "tlender_teste_perfil";
    for (int preset = 0; preset < UIP_COUNT; preset++) {
        // a preset with every kind of change the user can make on top of it
        prefs_default(&a);
        interface_preset_apply(&a, preset, UIP_PART_ALL);
        a.keymap_preset = (preset + 1) % UIP_COUNT;
        keymap_parse_chord("Ctrl+Alt+F7", &a.keymap.chord[KM_UNDO][1]);
        keymap_parse_chord("", &a.keymap.chord[KM_REDO][0]);
        a.theme_over.light = preset & 1;
        a.theme_over.set[2] = 1;
        a.theme_over.color[2] = 0x80112233u + (uint32_t)preset;
        snprintf(a.theme_name, sizeof a.theme_name, "Tema \"do\" teste \\ %d", preset);
        a.tab_active = 1;
        a.editor_menu_style = 2;
        snprintf(a.editor_menu_custom, sizeof a.editor_menu_custom, "Meu=VIEW_3D,GRAPH_EDITOR;Outro=POSE_LIBRARY");
        prefs_ui_set_hidden(&a, "p:modifiers", true);
        prefs_ui_set_hidden(&a, "Objeto|Rotacionar", true);
        prefs_ui_set_order(&a, "toolbar", "mover,girar,escalar");
        // the old way (.ini) and the new one (profile), each read over other preferences
        snprintf(ini, sizeof ini, "%s/tlender_teste_perfil_ref.ini.txt", dir);
        bool wrote = prefs_save_interface(&a, ini) && interface_preset_save_user(&a, name);
        prefs_default(&by_ini);
        prefs_default(&by_json);
        by_ini.undo_steps = by_json.undo_steps = 77;
        prefs_ui_set_hidden(&by_json, "p:outra", true);
        bool r1 = interface_preset_load_user_file(&by_ini, ini);
        bool r2 = interface_preset_load_user(&by_json, name);
        tl_remove_file(ini);
        CHECK(wrote && r1 && r2 && interface_preset_same(&by_ini, &by_json) && interface_preset_same(&a, &by_json),
              "%s com mudanças: o perfil JSON dá a mesma interface que o .ini", interface_preset_code(preset));
        CHECK(by_json.undo_steps == 77 && !prefs_ui_hidden(&by_json, "p:outra") && by_json.keymap_preset == (preset + 1) % UIP_COUNT &&
                  by_json.ui_preset == preset,
              "%s: o resto das preferências fica; a predefinição de origem e a das teclas voltam", interface_preset_code(preset));
    }
    // the file says only what changed over the preset
    snprintf(path, sizeof path, "%s/%s/perfil.json", dir, name);
    FILE* f = tl_fopen(path, "rb");
    static char text[65536];
    size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    if (f) fclose(f);
    text[n] = '\0';
    int rows = 0;
    for (const char* s = strstr(text, "\"teclas\""); s && (s = strstr(s, "\n    [")) != NULL; s++) rows++;
    CHECK(strstr(text, "\"herda\": \"sfm\"") && strstr(text, "[\"UNDO\", \"Ctrl+Z\", \"Ctrl+Alt+F7\"]") && rows == 2,
          "o arquivo herda do SFM e lista só os 2 atalhos mudados (%d)", rows);
    char names[32][64];
    int count = interface_preset_user_list(names, 32), found = 0;
    for (int i = 0; i < count; i++) found += strcmp(names[i], name) == 0;
    CHECK(found == 1, "listado uma vez");

    // an .ini of Tlender up to 0.22 becomes a profile: the same interface, the .ini kept in ini_antigos
    const char* old = "tlender_teste_ini";
    prefs_default(&a);
    interface_preset_apply(&a, UIP_MAYA, UIP_PART_ALL);
    prefs_ui_set_hidden(&a, "p:modifiers", true);
    snprintf(ini, sizeof ini, "%s/%s.ini", dir, old);
    snprintf(path, sizeof path, "%s/ini_antigos/%s.ini", dir, old);
    tl_remove_file(path);
    interface_preset_delete_user(old);
    bool saved = prefs_save_interface(&a, ini);
    prefs_default(&by_ini);
    bool read_ini = interface_preset_load_user(&by_ini, old); // before converting it still reads
    count = interface_preset_user_list(names, 32), found = 0;
    for (int i = 0; i < count; i++) found += strcmp(names[i], old) == 0;
    CHECK(saved && read_ini && found == 1 && interface_preset_same(&a, &by_ini), "o .ini antigo continua lido e listado");
    bool conv = interface_preset_convert_ini_one(old);
    FILE* moved = tl_fopen(path, "rb");
    FILE* stays = tl_fopen(ini, "rb");
    prefs_default(&by_json);
    bool read_json = interface_preset_load_user(&by_json, old);
    CHECK(conv && moved && !stays && read_json && interface_preset_same(&a, &by_json),
          "convertido: perfil.json igual, o .ini guardado em ini_antigos (nada apagado)");
    if (moved) fclose(moved);
    if (stays) fclose(stays);
    CHECK(!interface_preset_convert_ini_one(old), "converter de novo não faz nada");
    count = interface_preset_user_list(names, 32), found = 0;
    for (int i = 0; i < count; i++) found += strcmp(names[i], old) == 0 || strcmp(names[i], "ini_antigos") == 0;
    CHECK(found == 1, "listado uma vez depois de convertido (e a pasta ini_antigos não aparece)");
    tl_remove_file(path);
    snprintf(path, sizeof path, "%s/ini_antigos", dir);
    tl_remove_empty_dir(path); // only when this test made it (the user's converted files keep it)
    CHECK(interface_preset_delete_user(old) && interface_preset_delete_user(name) && !interface_preset_load_user(&by_json, name),
          "excluir tira os dois perfis de teste");
    count = interface_preset_user_list(names, 32), found = 0;
    for (int i = 0; i < count; i++) found += strncmp(names[i], "tlender_teste", 13) == 0;
    snprintf(path, sizeof path, "%s/%s/perfil.json.tmp", dir, name);
    FILE* gone = tl_fopen(path, "wb"); // the folder went with its file: nothing can be created in it
    CHECK(found == 0 && !gone, "nenhum perfil nem pasta de teste fica para trás");
    if (gone) fclose(gone), tl_remove_file(path);

    // a profile written by hand: inherits the Maya preset and changes one key
    snprintf(path, sizeof path, "%s/tlender_teste_mao.json", dir);
    f = tl_fopen(path, "wb");
    const char* hand = "// feito à mão\n{ \"codigo\": \"meu\", \"nome\": \"Meu\", \"herda\": \"maya\", \"teclas\": [[\"TOOL_MOVE\", \"T\"]] }\n";
    if (f) {
        fwrite(hand, 1, strlen(hand), f);
        fclose(f);
    }
    static Prefs maya;
    prefs_default(&maya);
    interface_preset_apply(&maya, UIP_MAYA, UIP_PART_ALL);
    prefs_default(&by_json);
    bool hand_ok = interface_preset_load_user_file(&by_json, path);
    char chord[64];
    keymap_format_chord(by_json.keymap.chord[KM_TOOL_MOVE][0], chord, sizeof chord);
    bool tabs = by_json.tab_count == maya.tab_count;
    for (int i = 0; tabs && i < maya.tab_count; i++) tabs = strcmp(by_json.tabs[i], maya.tabs[i]) == 0;
    CHECK(hand_ok && by_json.theme == THEME_MAYA && by_json.nav_style == NAV_STYLE_ALT && by_json.ui_preset == UIP_MAYA &&
              strcmp(chord, "T") == 0 && by_json.keymap.chord[KM_UNDO][1].key == maya.keymap.chord[KM_UNDO][1].key,
          "perfil feito à mão: herda o Maya e troca o W por T (%s)", chord);
    CHECK(tabs, "perfil feito à mão: as abas do Maya iguais às da predefinição");
    // a broken one changes nothing
    f = tl_fopen(path, "wb");
    const char* broken = "{ \"codigo\": \"meu\", \"nome\": \"Meu\", \"herda\": \"nao_existe\" }";
    if (f) {
        fwrite(broken, 1, strlen(broken), f);
        fclose(f);
    }
    prefs_default(&by_json);
    by_json.theme = THEME_HOUDINI;
    CHECK(!interface_preset_load_user_file(&by_json, path) && by_json.theme == THEME_HOUDINI, "perfil que herda de quem não existe: recusado, nada muda");
    tl_remove_file(path);
}

// --- MI2: the selector at the top: the memory of each profile, the scene untouched ----------------------------------

// The memory files go to a folder of the test, not to the user's settings.
static void profile_test_root(bool on) {
    interface_preset_set_user_root(on ? "tlender_teste_perfis" : NULL);
    if (on) return;
    interface_preset_set_user_root("tlender_teste_perfis");
    for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
    interface_preset_set_user_root(NULL);
    tl_remove_empty_dir("tlender_teste_perfis/presets/interface_memoria");
    tl_remove_empty_dir("tlender_teste_perfis/presets/interface");
    tl_remove_empty_dir("tlender_teste_perfis/presets");
    tl_remove_empty_dir("tlender_teste_perfis");
}

static void test_profiles_switch(void) {
    printf("seletor de perfil: cada perfil lembra o que o usuário mudou nele\n");
    profile_test_root(true);
    for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
    static Prefs p, blender, maya, factory;
    prefs_default(&p);
    interface_preset_apply(&p, UIP_BLENDER, UIP_PART_ALL);
    // the user's Blender: one item hidden, one shortcut, one color, the second tab active
    prefs_ui_set_hidden(&p, "p:modifiers", true);
    keymap_parse_chord("Ctrl+Alt+F7", &p.keymap.chord[KM_UNDO][1]);
    p.theme_over.set[1] = 1;
    p.theme_over.color[1] = 0xff102030u;
    p.tab_active = 1;
    p.undo_steps = 77; // not interface: stays through every switch
    blender = p;
    CHECK(!interface_preset_switch(&p, UIP_BLENDER) && !interface_preset_switch(&p, 99) && !interface_preset_memory_has(UIP_BLENDER),
          "trocar para o perfil atual (ou um inválido) não faz nada");
    prefs_default(&factory);
    interface_preset_apply(&factory, UIP_MAYA, UIP_PART_ALL);
    bool sw = interface_preset_switch(&p, UIP_MAYA);
    CHECK(sw && interface_preset_same(&p, &factory) && p.undo_steps == 77 && interface_preset_memory_has(UIP_BLENDER) &&
              !interface_preset_memory_has(UIP_MAYA),
          "primeira vez no Maya: o perfil do programa; o Blender do usuário ficou guardado");
    prefs_ui_set_hidden(&p, "Objeto|Rotacionar", true);
    keymap_parse_chord("T", &p.keymap.chord[KM_TOOL_MOVE][0]);
    maya = p;
    sw = interface_preset_switch(&p, UIP_BLENDER);
    CHECK(sw && interface_preset_same(&p, &blender) && p.undo_steps == 77, "de volta ao Blender: igual ao que era (oculto, atalho, cor, aba ativa)");
    sw = interface_preset_switch(&p, UIP_MAYA);
    CHECK(sw && interface_preset_same(&p, &maya), "de volta ao Maya: o Maya do usuário (item oculto e o T)");
    // every profile in turn, many times: nothing drifts
    bool steady = true;
    for (int i = 0; i < 100; i++) {
        int to = (p.ui_preset + 1 + i % 4) % UIP_COUNT;
        if (to == p.ui_preset) to = (to + 1) % UIP_COUNT;
        steady = interface_preset_switch(&p, to) && p.ui_preset == to && steady;
    }
    if (p.ui_preset != UIP_MAYA) interface_preset_switch(&p, UIP_MAYA);
    bool maya_same = interface_preset_same(&p, &maya);
    interface_preset_switch(&p, UIP_BLENDER);
    CHECK(steady && maya_same && interface_preset_same(&p, &blender), "100 trocas entre os 6 perfis: o Blender e o Maya do usuário iguais no fim");
    // restoring: the memory goes and the profile is the program's again
    interface_preset_memory_clear(UIP_MAYA);
    interface_preset_switch(&p, UIP_MAYA);
    CHECK(interface_preset_same(&p, &factory) && !interface_preset_memory_has(UIP_MAYA), "memória apagada: o Maya volta a ser o do programa");
    profile_test_root(false);
    FILE* left = tl_fopen("tlender_teste_perfis/presets/x.tmp", "wb");
    CHECK(!left, "a pasta de teste da memória não fica para trás");
    if (left) fclose(left);
}

// The 100 switches with a scene open (its hash, the undo stack, the mode) run in the app itself: TLENDER_SMOKE=profiles
// (src/app_smoke.c); this program does not link the app.

// --- MI3: the glossary of the profile in the tr() funnel ------------------------------------------------------------

// Seconds of `calls` tr() over the msgids of the translation table (the median of 5 rounds).
static double tr_cost_ns(int calls) {
    int count = 0;
    const I18nEntry* table = i18n_table(&count);
    double rounds[5];
    volatile size_t sink = 0;
    for (int r = 0; r < 5; r++) {
        double t0 = tl_time_seconds();
        for (int i = 0; i < calls; i++) sink += (size_t)tr(table[(i * 7) % count].msgid)[0];
        rounds[r] = tl_time_seconds() - t0;
    }
    for (int i = 0; i < 5; i++)
        for (int j = i + 1; j < 5; j++)
            if (rounds[j] < rounds[i]) {
                double x = rounds[i];
                rounds[i] = rounds[j];
                rounds[j] = x;
            }
    (void)sink;
    return rounds[2] * 1e9 / calls;
}

static void test_profiles_glossary(void) {
    printf("glossário do perfil no tr(): os nomes do programa por cima da tradução\n");
    const char* apply = "Aplicar transformação";
    i18n_set_language(LANG_PT_BR);
    CHECK(interface_preset_glossary(UIP_BLENDER, UIP_TERMS_PROFILE) == 0 && i18n_glossary_count() == 0 && tr(apply) == apply,
          "perfil Blender: nenhum glossário, o tr() devolve o próprio texto");
    i18n_set_language(LANG_EN);
    const char* apply_en = tr(apply);
    const char* file_en = tr("Arquivo");
    CHECK(strcmp(apply_en, apply) != 0 && tr_plain(apply) == apply_en, "em inglês sem glossário: a tradução da tabela (\"%s\")", apply_en);

    int n = interface_preset_glossary(UIP_MAYA, UIP_TERMS_PROFILE);
    CHECK(n >= 20 && i18n_glossary_count() == n, "perfil Maya: %d nomes", n);
    bool every = true;
    for (int lang = 0; lang < LANG_COUNT; lang++) {
        i18n_set_language(lang);
        every = every && strcmp(tr(apply), "Freeze Transformations") == 0 && strcmp(tr("Empty"), "Locator") == 0 &&
                strcmp(tr("Aplicar transformação##menu"), "Freeze Transformations##menu") == 0 &&
                strcmp(tr_id(apply), "Freeze Transformations###Aplicar transformação") == 0;
    }
    CHECK(every, "\"Aplicar transformação\" aparece como \"Freeze Transformations\" em pt, en e es (também com ## e ###)");
    i18n_set_language(LANG_EN);
    CHECK(tr("Arquivo") == file_en && strcmp(tr("Arquivo##x"), "File##x") == 0, "o que o perfil não renomeia segue a tradução");
    CHECK(tr_plain(apply) == apply_en && tr_origin("Freeze Transformations") == apply_en && !tr_origin(file_en) && !tr_origin(NULL),
          "a dica acha o nome do Tlender (\"%s\"); texto não renomeado não tem dica", tr_origin("Freeze Transformations"));
    CHECK(strcmp(i18n_msgid("Freeze Transformations"), apply) == 0 && strcmp(i18n_msgid(file_en), "Arquivo") == 0,
          "do nome do perfil de volta ao texto do código (favoritos, F3 e o caminho dos menus)");
    i18n_set_language(LANG_PT_BR);
    CHECK(tr_origin("Freeze Transformations") && strcmp(tr_origin("Freeze Transformations"), apply) == 0 && strcmp(i18n_msgid("Locator"), "Empty") == 0 && tr("Arquivo")[0] == 'A',
          "em português: a dica dá \"%s\"", apply);

    // the user's choice
    interface_preset_glossary(UIP_MAYA, UIP_TERMS_LANGUAGE);
    bool pt_plain = tr(apply) == apply && strcmp(tr("Aplicar transformação##menu"), "Aplicar transformação##menu") == 0;
    i18n_set_language(LANG_EN);
    CHECK(pt_plain && strcmp(tr(apply), "Freeze Transformations") == 0, "\"no idioma da interface\": em português o do Tlender, em inglês o do Maya");
    CHECK(interface_preset_glossary(UIP_MAYA, UIP_TERMS_OFF) == 0 && tr(apply) == apply_en, "\"os do Tlender\": sem glossário");
    interface_preset_glossary(UIP_BLENDER, UIP_TERMS_ENGLISH);
    CHECK(i18n_glossary_count() == 0 && tr(apply) == apply_en, "o Blender não tem nomes para trocar, em qualquer opção");
    interface_preset_glossary(UIP_CINEMA4D, UIP_TERMS_PROFILE);
    CHECK(strcmp(tr("Empty"), "Null") == 0 && strcmp(tr(apply), "Freeze Transformation") == 0 && strcmp(tr("Linha do tempo"), "Timeline") == 0,
          "perfil Cinema 4D: Null, Freeze Transformation; o que ele não diz fica com a tradução");
    // a term per language, and a profile's term over its base's
    static const I18nTerm own[] = { { "Empty", { "Localizador", "Locator", NULL } }, { "", { NULL, NULL, NULL } } };
    i18n_set_glossary(own, 2);
    i18n_set_language(LANG_PT_BR);
    bool pt_own = strcmp(tr("Empty"), "Localizador") == 0;
    i18n_set_language(LANG_ES);
    bool es_plain = tr("Empty") == tr_plain("Empty");
    CHECK(pt_own && es_plain, "termo por idioma: \"Localizador\" em português, a tradução em espanhol");
    i18n_set_glossary(NULL, 0);
    i18n_set_language(LANG_PT_BR);
    CHECK(tr(apply) == apply && strcmp(tr("Aplicar transformação##menu"), "Aplicar transformação##menu") == 0,
          "glossário tirado: os rótulos montados antes não ficam com o nome antigo");

    // the cost of the funnel (the Blender profile must cost what it did)
    const int calls = 2000000;
    double pt0 = tr_cost_ns(calls);
    i18n_set_language(LANG_EN);
    double en0 = tr_cost_ns(calls);
    interface_preset_glossary(UIP_MAYA, UIP_TERMS_PROFILE);
    double en1 = tr_cost_ns(calls);
    i18n_set_language(LANG_PT_BR);
    double pt1 = tr_cost_ns(calls);
    interface_preset_glossary(UIP_BLENDER, UIP_TERMS_PROFILE);
    printf("    custo por tr(): Blender pt %.1f ns, en %.1f ns; Maya pt %.1f ns, en %.1f ns (10 000 textos por quadro: +%.3f ms em inglês)\n",
           pt0, en0, pt1, en1, (en1 - en0) * 1e-2);
    CHECK(en1 < 1000.0 && pt1 < 1000.0, "com glossário o tr() fica abaixo de 1 µs (pt %.1f ns, en %.1f ns)", pt1, en1);
    CHECK(i18n_glossary_count() == 0, "de volta ao Blender: sem glossário");
}

// --- MI4: the command search by other programs' names ------------------------------------------------------------

static bool alias_is(const char* msgid, const char* query, const char* alias, const char* source) {
    const char *a = NULL, *s = NULL;
    if (!cmd_alias_find(msgid, query, &a, &s)) return alias == NULL;
    return alias && strcmp(a, alias) == 0 && strcmp(s, source) == 0;
}

static void test_cmd_alias(void) {
    printf("busca de comandos pelo nome de outros programas\n");
    i18n_set_language(LANG_PT_BR);
    interface_preset_glossary(UIP_BLENDER, UIP_TERMS_PROFILE);
    const CmdAlias* list;
    int n = cmd_aliases(&list), unknown = 0;
    for (int i = 0; i < n; i++)
        if (!i18n_has(list[i].msgid) || !list[i].alias[0]) {
            unknown++;
            printf("    apelido de um texto que não existe: %s\n", list[i].msgid);
        }
    CHECK(n >= 40 && unknown == 0, "%d apelidos, todos de textos que existem no Tlender", n);
    const char* apply = "Aplicar transformação";
    CHECK(alias_is(apply, "Freeze", "Freeze Transformations", "Maya"), "no perfil Blender, \"Freeze\" acha \"Aplicar transformação\" (Maya)");
    CHECK(alias_is(apply, "transf FREEZE", "Freeze Transformations", "Maya") && alias_is(apply, "reset xform", "Reset XForm", "3ds Max") &&
              alias_is(apply, "apply transformation", "Apply Transformation", "English"),
          "palavras em qualquer ordem e caixa; o nome do 3ds Max; o inglês da interface");
    CHECK(alias_is("Empty", "locator", "Locator", "Maya") && alias_is("Empty", "null", "Null", "Cinema 4D") && alias_is("Empty", "vazio", "Vazio", "") &&
              alias_is("Propriedades", "attribute manager", "Attribute Manager", "Cinema 4D"),
          "Empty: Locator (Maya), Null (Cinema 4D), Vazio (sinônimo); Attribute Manager acha Propriedades");
    CHECK(alias_is(apply, "banana", NULL, NULL) && alias_is("Empty", "empty", NULL, NULL) && alias_is("Arquivo", "arquivo", NULL, NULL) &&
              alias_is("", "x", NULL, NULL) && alias_is(apply, "", NULL, NULL),
          "o que não é apelido não aparece (nem o próprio texto mostrado)");
    char folded[64];
    cmd_fold("Aplicar Transformação##menu", folded, sizeof folded);
    CHECK(strcmp(folded, "aplicar transformacao") == 0 && cmd_words_match("Aplicar transformação", "TRANSFORMACAO aplic") &&
              !cmd_words_match("Aplicar transformação", "aplicar tudo") && !cmd_words_match("Aplicar", "   "),
          "texto dobrado: sem acento, sem caixa, sem o ## (\"%s\")", folded);
    // with the Maya profile on, the item shows the Maya name: Tlender's own name and the other programs' still find it
    interface_preset_glossary(UIP_MAYA, UIP_TERMS_PROFILE);
    CHECK(alias_is(apply, "aplicar", "Aplicar transformação", "Tlender") && alias_is(apply, "xform", "Reset XForm", "3ds Max") &&
              alias_is("Empty", "null", "Null", "Cinema 4D") && alias_is("Empty", "locator", NULL, NULL),
          "no perfil Maya: o nome do Tlender e os dos outros programas acham; o do Maya já é o texto mostrado");
    i18n_set_language(LANG_EN);
    CHECK(alias_is(apply, "apply", "Apply Transformation", "Tlender") && alias_is(apply, "aplicar", NULL, NULL),
          "perfil Maya em inglês: o nome do Tlender é o da tradução");
    interface_preset_glossary(UIP_BLENDER, UIP_TERMS_PROFILE);
    i18n_set_language(LANG_PT_BR);

    // the searches that found nothing
    const char* path = "tlender_teste_busca_sem_resultado.txt";
    tl_remove_file(path);
    CHECK(!cmd_miss_record(path, "ab") && !cmd_miss_record(path, "   ") && cmd_miss_record(path, "  Banana Split ") &&
              cmd_miss_record(path, "Hypershade") && cmd_miss_record(path, "BANANA split"),
          "termos sem resultado: curtos demais recusados, os outros gravados");
    char text[8192];
    FILE* f = tl_fopen(path, "rb");
    size_t got = f ? fread(text, 1, sizeof text - 1, f) : 0;
    if (f) fclose(f);
    text[got] = '\0';
    CHECK(strcmp(text, "hypershade\nbanana split\n") == 0, "dobrados, uma vez cada, o último no fim");
    for (int i = 0; i < CMD_MISS_MAX + 5; i++) {
        char term[32];
        snprintf(term, sizeof term, "termo %03d", i);
        cmd_miss_record(path, term);
    }
    f = tl_fopen(path, "rb");
    int lines = 0;
    char line[128], first[128] = "", last[128] = "";
    while (f && fgets(line, sizeof line, f)) {
        if (!lines) snprintf(first, sizeof first, "%s", line);
        snprintf(last, sizeof last, "%s", line);
        lines++;
    }
    if (f) fclose(f);
    CHECK(lines == CMD_MISS_MAX && strcmp(first, "termo 005\n") == 0 && strcmp(last, "termo 204\n") == 0,
          "a lista guarda os %d últimos (%d linhas, de \"termo 005\" a \"termo 204\")", CMD_MISS_MAX, lines);
    tl_remove_file(path);

    // the last commands picked, kept between runs
    static AppState st, back;
    appstate_default(&st);
    appstate_search_add(&st, "a UNDO");
    appstate_search_add(&st, "i object|Aplicar|Aplicar transformação");
    appstate_search_add(&st, "a UNDO");
    CHECK(st.search_count == 2 && strcmp(st.searches[0], "a UNDO") == 0 && strcmp(st.searches[1], "i object|Aplicar|Aplicar transformação") == 0,
          "histórico da busca: o mais novo primeiro, sem repetir");
    for (int i = 0; i < 12; i++) {
        char e[32];
        snprintf(e, sizeof e, "a ACAO_%d", i);
        appstate_search_add(&st, e);
    }
    CHECK(st.search_count == APPSTATE_SEARCHES && strcmp(st.searches[0], "a ACAO_11") == 0 && strcmp(st.searches[APPSTATE_SEARCHES - 1], "a ACAO_4") == 0,
          "histórico da busca: os %d últimos", APPSTATE_SEARCHES);
    const char* sp = "tlender_teste_appstate_busca.ini";
    bool saved = appstate_save(&st, sp) && appstate_load(&back, sp);
    bool same = saved && back.search_count == st.search_count;
    for (int i = 0; same && i < st.search_count; i++) same = strcmp(back.searches[i], st.searches[i]) == 0;
    CHECK(same, "histórico da busca gravado e lido");
    tl_remove_file(sp);
}

// --- MI6: the measures of a theme's style ---------------------------------------------------------------------------

static bool metrics_same(const ThemeMetrics* a, const ThemeMetrics* b) {
    return a->rounding == b->rounding && a->font_px == b->font_px && a->spacing[0] == b->spacing[0] && a->spacing[1] == b->spacing[1] &&
           a->frame_pad[0] == b->frame_pad[0] && a->frame_pad[1] == b->frame_pad[1] && a->border == b->border && a->toolbar_px == b->toolbar_px;
}

static void test_theme_metrics(void) {
    printf("medidas do tema: cantos, fonte, espaçamento e botões das barras\n");
    ThemeMetrics def, m;
    theme_metrics_default(&def);
    // what ui_setup_style had fixed until 0.22
    CHECK(def.rounding == 4.0f && def.font_px == 15.0f && def.spacing[0] == 6.0f && def.spacing[1] == 3.0f && def.frame_pad[0] == 6.0f &&
              def.frame_pad[1] == 3.0f && def.border == 0.0f && def.toolbar_px == 30.0f,
          "as medidas do programa são as que estavam fixas no código");
    int same = 0, own = 0;
    for (int t = 0; t < THEME_COUNT; t++) {
        interface_theme_metrics(t, &m);
        if (metrics_same(&m, &def)) same++;
        else {
            own++;
            printf("    %s: cantos %g, fonte %g px, espaço %g x %g, campo %g x %g, borda %g, barra %g px\n", theme_preset_code(t), m.rounding,
                   m.font_px, m.spacing[0], m.spacing[1], m.frame_pad[0], m.frame_pad[1], m.border, m.toolbar_px);
        }
    }
    interface_theme_metrics(THEME_BLENDER_DARK, &m);
    bool dark = metrics_same(&m, &def);
    interface_theme_metrics(THEME_BLENDER_LIGHT, &m);
    CHECK(dark && metrics_same(&m, &def) && own == 2 && same == THEME_COUNT - 2, "os temas do Blender e os sem medidas próprias não mudam (%d iguais, %d com medidas)",
          same, own);
    interface_theme_metrics(THEME_MAYA, &m);
    CHECK(m.rounding <= 1.0f && m.font_px < def.font_px && m.toolbar_px > def.toolbar_px && m.border == def.border,
          "tema Maya: cantos retos (%g) e fonte menor (%g px), o que ele não diz fica igual", m.rounding, m.font_px);
    interface_theme_metrics(-1, &m);
    CHECK(metrics_same(&m, &def), "tema inválido: as medidas do programa");
    // a key through the bases: the son says only the font, the corners come from the father
    static UiProfileSet set;
    UiProfileLog log = { 0 };
    profile_add(&set, "{ \"codigo\": \"pai\", \"nome\": \"Pai\", \"tema\": { \"preset\": \"MAYA\", \"cantos\": 0, \"espaco\": [4, 2] }, \"mouse\": { \"base\": \"alt\" } }", &log);
    int son = profile_add(&set, "{ \"codigo\": \"filho\", \"nome\": \"Filho\", \"herda\": \"pai\", \"tema\": { \"fonte_px\": 12 } }", &log);
    ui_profile_set_link(&set, &log);
    const JsonValue* corners = ui_profile_layer_value(&set, son, UIPL_THEME, "cantos");
    const JsonValue* font = ui_profile_layer_value(&set, son, UIPL_THEME, "fonte_px");
    CHECK(log.errors == 0 && corners && json_num(corners, -1) == 0 && font && json_num(font, -1) == 12 && ui_profile_theme(&set, son) == THEME_MAYA &&
              !ui_profile_layer_value(&set, son, UIPL_THEME, "borda") && json_len(ui_profile_layer_value(&set, son, UIPL_THEME, "espaco")) == 2,
          "chave por chave pela herança: a fonte do filho, os cantos e o espaço do pai");
    ui_profile_set_free(&set);
    i18n_set_language(LANG_PT_BR);
#define HEAD "\"codigo\": \"t\", \"nome\": \"T\", \"herda\": \"blender\""
    profile_refused("cantos fora do limite", "{ " HEAD ", \"tema\": { \"cantos\": 40 } }", "tema.cantos");
    profile_refused("fonte que não é número", "{ " HEAD ", \"tema\": { \"fonte_px\": \"13\" } }", "tema.fonte_px");
    profile_refused("espaço com um número só", "{ " HEAD ", \"tema\": { \"espaco\": 5 } }", "tema.espaco");
    profile_refused("margem com um valor fora", "{ " HEAD ", \"tema\": { \"margem_campo\": [5, 99] } }", "tema.margem_campo");
#undef HEAD
}

// --- MI8: the window's strips -------------------------------------------------------------------------------------------

static bool rect_is(const float* r, float x, float y, float w, float h) { return r[0] == x && r[1] == y && r[2] == w && r[3] == h; }

static void test_strips(void) {
    printf("faixas da janela: fora da árvore de áreas, pelo perfil\n");
    static StripLayout l;
    int with = 0;
    for (int preset = 0; preset < UIP_COUNT; preset++) {
        interface_preset_strips(preset, &l);
        if (l.count) with++;
    }
    interface_preset_strips(UIP_BLENDER, &l);
    int blender = l.count;
    interface_preset_strips(UIP_MAYA, &l);
    CHECK(blender == 0 && with == 1, "o perfil Blender não tem faixas novas (só o Maya tem: %d perfil com faixas)", with);
    static const int maya_kinds[8] = { STRIP_STATUS_LINE, STRIP_SHELF, STRIP_TIME_SLIDER, STRIP_RANGE_SLIDER, STRIP_COMMAND_LINE, STRIP_HELP, STRIP_TOOL_BOX,
                                       STRIP_CHANNEL_BOX };
    static const int maya_sides[8] = { STRIP_TOP, STRIP_TOP, STRIP_BOTTOM, STRIP_BOTTOM, STRIP_BOTTOM, STRIP_BOTTOM, STRIP_LEFT, STRIP_RIGHT };
    int strips_ok = 0;
    for (int i = 0; i < 8 && i < l.count; i++) strips_ok += l.items[i].kind == maya_kinds[i] && l.items[i].side == maya_sides[i] ? 1 : 0;
    CHECK(l.count == 8 && strips_ok == 8 && strip_kind_drawn(STRIP_STATUS_LINE) && strip_kind_from_code("status_line") == STRIP_STATUS_LINE,
          "perfil Maya: a Status Line e o Shelf no topo; na base o Time Slider, o Range Slider, a linha de comando e as dicas; a Tool Box à esquerda, "
          "o Channel Box à direita");
    // the Shelf's tabs come in the strip's own item of the file
    const JsonValue* shelf_tabs = l.items[1].data ? json_get(l.items[1].data, "abas") : NULL;
    MenuItem shelf_it;
    bool cube_button = json_len(shelf_tabs) == 8 && strcmp(json_get_str(json_at(shelf_tabs, 0), "nome", ""), "Poly Modeling") == 0 &&
                       menus_item_read(json_at(json_get(json_at(shelf_tabs, 0), "itens"), 0), &shelf_it) && shelf_it.kind == MENU_ITEM_PATH &&
                       strcmp(shelf_it.path, "add_mesh|Cubo") == 0 && strcmp(shelf_it.name, "Cube") == 0;
    CHECK(cube_button && strcmp(json_get_str(json_at(shelf_tabs, 7), "nome", ""), "FX") == 0 && !l.items[0].data && strip_kind_drawn(STRIP_SHELF) &&
              strip_kind_on_side(STRIP_SHELF, STRIP_BOTTOM) && !strip_kind_on_side(STRIP_SHELF, STRIP_LEFT),
          "Shelf do Maya: 8 abas (Poly Modeling ... FX), o primeiro botão cria o cubo");
    CHECK(strip_kind_drawn(STRIP_TIME_SLIDER) && strip_kind_drawn(STRIP_RANGE_SLIDER) && strip_kind_on_side(STRIP_TIME_SLIDER, STRIP_TOP) &&
              !strip_kind_on_side(STRIP_TIME_SLIDER, STRIP_LEFT) && !strip_kind_on_side(STRIP_RANGE_SLIDER, STRIP_RIGHT) &&
              strip_kind_from_code("time_slider") == STRIP_TIME_SLIDER && strip_kind_from_code("range_slider") == STRIP_RANGE_SLIDER &&
              strip_kind_from_code("tool_box") == STRIP_TOOL_BOX && strip_kind_from_code("shelf") == STRIP_SHELF &&
              strip_kind_from_code("linha_comando") == STRIP_COMMAND_LINE && strip_kind_drawn(STRIP_COMMAND_LINE) &&
              strip_kind_from_code("channel_box") == STRIP_CHANNEL_BOX && strip_kind_drawn(STRIP_CHANNEL_BOX) &&
              strip_kind_on_side(STRIP_CHANNEL_BOX, STRIP_RIGHT) && !strip_kind_on_side(STRIP_CHANNEL_BOX, STRIP_BOTTOM),
          "o Time Slider e o Range Slider têm conteúdo e só ficam em cima ou embaixo; os códigos batem com os tipos");
    char box_key[64];
    strip_collapse_key(&l, 6, box_key, sizeof box_key);
    CHECK(strcmp(box_key, "faixa:esquerda:0:tool_box") == 0 && strip_kind_drawn(STRIP_TOOL_BOX) && strip_kind_on_side(STRIP_TOOL_BOX, STRIP_RIGHT) &&
              !strip_kind_on_side(STRIP_TOOL_BOX, STRIP_TOP) && !strip_kind_on_side(STRIP_TOOL_BOX, STRIP_BOTTOM),
          "a Tool Box tem conteúdo e só fica nas laterais (%s)", box_key);
    char key[64];
    strip_collapse_key(&l, 5, key, sizeof key);
    CHECK(strcmp(key, "faixa:base:3:ajuda") == 0, "a chave de recolher (%s)", key);

    // the geometry: the window's free rectangle is 1000 x 700 at (0, 20)
    float rect[4] = { 0, 20, 1000, 700 }, out[STRIP_MAX][4], thick[STRIP_MAX] = { 0 };
    memset(&l, 0, sizeof l);
    strips_place(&l, thick, rect, out);
    CHECK(rect_is(rect, 0, 20, 1000, 700), "sem faixas o retângulo das áreas não muda");
    static const int sides[7] = { STRIP_TOP, STRIP_TOP, STRIP_BOTTOM, STRIP_BOTTOM, STRIP_LEFT, STRIP_RIGHT, STRIP_TOP };
    static const float sizes[7] = { 30, 20, 25, 15, 100, 50, 0 };
    l.count = 7;
    for (int i = 0; i < 7; i++) {
        l.items[i].side = sides[i];
        l.items[i].kind = STRIP_ACTIONS;
        thick[i] = sizes[i];
    }
    strips_place(&l, thick, rect, out);
    CHECK(rect_is(out[0], 0, 20, 1000, 30) && rect_is(out[1], 0, 50, 1000, 20), "topo: de cima para baixo, na largura inteira");
    CHECK(rect_is(out[2], 0, 680, 1000, 25) && rect_is(out[3], 0, 705, 1000, 15), "base: a última encosta na borda de baixo");
    CHECK(rect_is(out[4], 0, 70, 100, 610) && rect_is(out[5], 950, 70, 50, 610), "lados: entre o topo e a base");
    CHECK(rect_is(out[6], 0, 0, 0, 0) && rect_is(rect, 100, 70, 850, 610), "faixa sem espessura não ocupa nada; o que sobra é das áreas");
    float small[4] = { 0, 0, 200, 40 };
    strips_place(&l, thick, small, out);
    CHECK(small[2] >= 1.0f && small[3] >= 1.0f && out[0][3] <= 40.0f, "janela pequena demais: as áreas nunca ficam com menos de 1 pixel");

    // through the bases, side by side
    static UiProfileSet set;
    UiProfileLog log = { 0 };
    profile_add(&set, "{ \"codigo\": \"pai\", \"nome\": \"Pai\", \"tema\": { \"preset\": \"MAYA\" }, \"mouse\": { \"base\": \"alt\" },"
                      " \"janela\": { \"topo\": [\"barra_menus\", { \"tipo\": \"acoes\", \"acoes\": [\"UNDO\"], \"altura\": 28 }, \"shelf\"],"
                      " \"base\": [\"ajuda\", \"barra_status\"] } }", &log);
    int son = profile_add(&set, "{ \"codigo\": \"filho\", \"nome\": \"Filho\", \"herda\": \"pai\","
                                " \"janela\": { \"base\": [], \"esquerda\": [{ \"tipo\": \"acoes\", \"acoes\": [\"REDO\", \"UNDO\"] }] } }", &log);
    ui_profile_set_link(&set, &log);
    strips_of_profile(&set, ui_profile_find(&set, "pai"), &l);
    CHECK(log.errors == 0 && log.warnings == 0 && l.count == 3 && l.items[0].size == 28.0f && l.items[1].kind == STRIP_SHELF && !l.items[1].data &&
              l.items[2].kind == STRIP_HELP,
          "pai: a faixa de ações, um shelf sem abas (só a Custom) e a de dicas; as duas barras fixas não entram na lista");
    strips_of_profile(&set, son, &l);
    CHECK(l.count == 3 && l.items[0].side == STRIP_TOP && l.items[0].actions[0] == KM_UNDO && l.items[1].kind == STRIP_SHELF && l.items[2].side == STRIP_LEFT &&
              l.items[2].action_count == 2 && l.items[2].actions[0] == KM_REDO,
          "filho: o topo vem do pai, a base esvaziada e a esquerda são dele");
    ui_profile_set_free(&set);

    i18n_set_language(LANG_PT_BR);
#define HEAD "\"codigo\": \"t\", \"nome\": \"T\", \"herda\": \"blender\""
    profile_refused("tipo de faixa desconhecido", "{ " HEAD ", \"janela\": { \"topo\": [\"gaveta\"] } }", "gaveta");
    profile_refused("lado que não é lista", "{ " HEAD ", \"janela\": { \"base\": \"ajuda\" } }", "\"base\"");
    profile_refused("dicas na lateral", "{ " HEAD ", \"janela\": { \"esquerda\": [\"ajuda\"] } }", "não pode ficar aí");
    profile_refused("Outliner sem coleções que não é sim ou não", "{ " HEAD ", \"comportamentos\": { \"outliner_sem_colecoes\": \"maya\" } }",
                    "outliner_sem_colecoes");
    profile_refused("shelf com aba sem nome", "{ " HEAD ", \"janela\": { \"topo\": [{ \"tipo\": \"shelf\", \"abas\": [{ \"itens\": [\"UNDO\"] }] }] } }", "aba 0");
    profile_refused("shelf com item desconhecido", "{ " HEAD ", \"janela\": { \"topo\": [{ \"tipo\": \"shelf\", \"abas\": [{ \"nome\": \"A\", \"itens\": [\"VOAR\"] }] }] } }",
                    "item 0");
    profile_refused("shelf com abas que não são lista", "{ " HEAD ", \"janela\": { \"topo\": [{ \"tipo\": \"shelf\", \"abas\": \"A\" }] } }", "abas");
    profile_refused("Tool Box no topo", "{ " HEAD ", \"janela\": { \"topo\": [\"tool_box\"] } }", "não pode ficar aí");
    profile_refused("barra de menus fora do lugar", "{ " HEAD ", \"janela\": { \"topo\": [\"ajuda\", \"barra_menus\"] } }", "barra_menus");
    profile_refused("barra de status no topo", "{ " HEAD ", \"janela\": { \"topo\": [\"barra_status\"] } }", "barra_status");
    profile_refused("ações sem ações", "{ " HEAD ", \"janela\": { \"topo\": [\"acoes\"] } }", "\"acoes\"");
    profile_refused("ação desconhecida", "{ " HEAD ", \"janela\": { \"topo\": [{ \"tipo\": \"acoes\", \"acoes\": [\"UNDO\", \"VOAR\"] }] } }", "VOAR");
    profile_refused("altura fora", "{ " HEAD ", \"janela\": { \"topo\": [{ \"tipo\": \"ajuda\", \"altura\": 900 }] } }", "altura");
    profile_refused("faixas demais", "{ " HEAD ", \"janela\": { \"topo\": [\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\","
                    "\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\",\"ajuda\"] } }", "demais");
#undef HEAD
}

// --- MI20: the held keys and the tap x hold keys of a profile -----------------------------------------------------------

static void test_profile_keys(void) {
    printf("teclas do perfil: seguradas e toque x segurar\n");
    // the state machine: a tap, a hold, a hold released, nothing while up
    KmTapHold t = { { 0, 0 }, 10, 20, 0.0, false, false };
    int a0 = km_tap_hold_step(&t, false, 0.00), a1 = km_tap_hold_step(&t, true, 1.00), a2 = km_tap_hold_step(&t, true, 1.10);
    int a3 = km_tap_hold_step(&t, false, 1.15);
    CHECK(a0 == -1 && a1 == -1 && a2 == -1 && a3 == 10, "toque (solta antes de %.2f s): roda a ação do toque ao soltar", KM_HOLD_SECONDS);
    int b1 = km_tap_hold_step(&t, true, 2.00), b2 = km_tap_hold_step(&t, true, 2.20), b3 = km_tap_hold_step(&t, true, 2.26);
    int b4 = km_tap_hold_step(&t, true, 3.00), b5 = km_tap_hold_step(&t, false, 3.10), b6 = km_tap_hold_step(&t, false, 3.20);
    CHECK(b1 == -1 && b2 == -1 && b3 == 20 && b4 == -1 && b5 == -1 && b6 == -1,
          "segurar: a ação de segurar uma vez quando o tempo passa, nada ao soltar nem depois");
    // the Maya profile: Space, and the key is not bound to anything else there
    KmTapHold taps[UI_PROFILE_TAPS];
    int n = interface_preset_tap_holds(UIP_MAYA, taps, UI_PROFILE_TAPS);
    char key[32] = "";
    if (n) keymap_format_chord(taps[0].chord, key, sizeof key);
    static Keymap km;
    keymap_preset_apply(&km, UIP_MAYA);
    int bound = 0;
    for (int a = 0; n && a < KM_ACTION_COUNT; a++)
        for (int s = 0; s < KM_SLOTS; s++)
            bound += km.chord[a][s].key == taps[0].chord.key && km.chord[a][s].mods == taps[0].chord.mods &&
                     keymap_contexts_overlap(keymap_action_context((KmAction)a), KMC_VIEW3D);
    CHECK(n == 1 && strcmp(key, "Space") == 0 && taps[0].tap == KM_AREA_MAXIMIZE && taps[0].hold == KM_TAP_HOTBOX && bound == 0,
          "perfil Maya: Espaço maximiza no toque e abre o Hotbox segurado (MI18); a tecla não tem outro atalho (%d)", bound);
    CHECK(interface_preset_tap_holds(UIP_BLENDER, taps, UI_PROFILE_TAPS) == 0 && interface_preset_tap_holds(UIP_CINEMA4D, taps, UI_PROFILE_TAPS) == 0,
          "os outros perfis não têm tecla de toque x segurar");
    char x[32], v[32], c[32], del[32];
    keymap_format_chord(km.chord[KM_HOLD_SNAP_GRID][0], x, sizeof x);
    keymap_format_chord(km.chord[KM_HOLD_SNAP_VERTEX][0], v, sizeof v);
    keymap_format_chord(km.chord[KM_HOLD_SNAP_EDGE][0], c, sizeof c);
    keymap_format_chord(km.chord[KM_DELETE][0], del, sizeof del);
    static Keymap def;
    keymap_default(&def);
    CHECK(strcmp(x, "X") == 0 && strcmp(v, "V") == 0 && strcmp(c, "C") == 0 && strcmp(del, "Delete") == 0 && !def.chord[KM_HOLD_SNAP_GRID][0].key,
          "perfil Maya: X, V e C segurados encaixam; Delete exclui; no Blender as teclas seguradas não têm atalho");
    // the mouse map (MI28): what the modifiers do in a region selection
    MouseMap mm;
    interface_preset_mouse(UIP_MAYA, &mm);
    int maya_style = mm.select_style;
    interface_preset_mouse(UIP_BLENDER, &mm);
    int blender_style = mm.select_style;
    interface_preset_mouse(UIP_CINEMA4D, &mm);
    CHECK(maya_style == MOUSE_SELECT_MAYA && blender_style == MOUSE_SELECT_BLENDER && mm.select_style == MOUSE_SELECT_BLENDER,
          "mapa do mouse: só o perfil Maya seleciona como o Maya");
    CHECK(mouse_select_op(MOUSE_SELECT_BLENDER, false, false) == MOUSE_OP_SET && mouse_select_op(MOUSE_SELECT_BLENDER, true, false) == MOUSE_OP_ADD &&
              mouse_select_op(MOUSE_SELECT_BLENDER, false, true) == MOUSE_OP_SUB && mouse_select_op(MOUSE_SELECT_BLENDER, true, true) == MOUSE_OP_ADD,
          "Blender: nada define, Shift soma, Ctrl tira (como era)");
    CHECK(mouse_select_op(MOUSE_SELECT_MAYA, false, false) == MOUSE_OP_SET && mouse_select_op(MOUSE_SELECT_MAYA, true, false) == MOUSE_OP_TOGGLE &&
              mouse_select_op(MOUSE_SELECT_MAYA, false, true) == MOUSE_OP_SUB && mouse_select_op(MOUSE_SELECT_MAYA, true, true) == MOUSE_OP_ADD,
          "Maya: nada define, Shift alterna, Ctrl tira, Ctrl+Shift soma");
    const int sel_ops[4] = { SELOP_SET, SELOP_ADD, SELOP_SUB, SELOP_TOGGLE }, mouse_ops[4] = { MOUSE_OP_SET, MOUSE_OP_ADD, MOUSE_OP_SUB, MOUSE_OP_TOGGLE };
    CHECK(memcmp(sel_ops, mouse_ops, sizeof sel_ops) == 0,
          "os códigos do mapa do mouse são os da seleção");
    // the behaviors (MI24): only the Maya profile names its objects as Maya and parents with P at once
    UiBehavior ub;
    interface_preset_behavior(UIP_MAYA, &ub);
    bool maya_b = ub.maya_names && ub.parent_direct && ub.component_direct && ub.pose_direct && ub.outliner_flat && ub.autokey_animated;
    interface_preset_behavior(UIP_BLENDER, &ub);
    bool blender_b = !ub.maya_names && !ub.parent_direct && !ub.component_direct && !ub.pose_direct && !ub.outliner_flat && !ub.autokey_animated;
    interface_preset_behavior(UIP_HOUDINI, &ub);
    CHECK(maya_b && blender_b && !ub.maya_names && !ub.parent_direct && !ub.component_direct && !ub.pose_direct,
          "comportamentos: nomes do Maya, P direto, componentes e pose diretos só no perfil Maya");
    // through the bases and the reader's checks
    static UiProfileSet set;
    UiProfileLog log = { 0 };
    size_t len = 0;
    const char* text = ui_profile_builtin_text("blender", &len);
    ui_profile_set_add(&set, text, len, "blender", &log);
    text = ui_profile_builtin_text("maya", &len);
    ui_profile_set_add(&set, text, len, "maya", &log);
    int son = profile_add(&set, "{ \"codigo\": \"filho\", \"nome\": \"Filho\", \"herda\": \"maya\","
                                " \"teclas\": [[\"@toque_segurar:Space\", \"PLAY\", \"SEARCH_MENU\"], [\"@toque_segurar:Ctrl+Q\", \"UNDO\", \"REDO\"]] }", &log);
    ui_profile_set_link(&set, &log);
    UiProfileTap pt[UI_PROFILE_TAPS];
    int np = ui_profile_taps(&set, son, pt, UI_PROFILE_TAPS);
    CHECK(log.errors == 0 && np == 2 && pt[0].tap == KM_PLAY && pt[0].hold == KM_SEARCH_MENU && strcmp(pt[1].key, "Ctrl+Q") == 0,
          "pela herança: o filho troca o Espaço do Maya e soma outra tecla (%d)", np);
    ui_profile_set_free(&set);
    i18n_set_language(LANG_PT_BR);
#define HEAD "\"codigo\": \"t\", \"nome\": \"T\", \"herda\": \"blender\""
    profile_refused("nomes novos desconhecidos", "{ " HEAD ", \"comportamentos\": { \"nomes_novos\": \"max\" } }", "nomes_novos");
    profile_refused("pose direta que não é sim ou não", "{ " HEAD ", \"comportamentos\": { \"pose_direta\": \"sim\" } }", "pose_direta");
    profile_refused("pai direto que não é sim ou não", "{ " HEAD ", \"comportamentos\": { \"pai_direto\": 1 } }", "pai_direto");
    profile_refused("seleção do mouse desconhecida", "{ " HEAD ", \"mouse\": { \"selecao\": \"max\" } }", "mouse.selecao");
    profile_refused("botão direito desconhecido", "{ " HEAD ", \"mouse\": { \"direito\": \"nada\" } }", "mouse.direito");
    {
        static UiProfile mp;
        UiProfileLog ml = { 0 };
        const char* mk = "{ " HEAD ", \"mouse\": { \"selecao\": \"maya\", \"direito\": \"marking_menu\" } }";
        bool mok = ui_profile_parse(&mp, mk, strlen(mk), "teste", &ml);
        CHECK(mok && ml.errors == 0 && ml.warnings == 0, "marking menu pedido no botão direito: carrega sem aviso");
        if (mok) ui_profile_free(&mp);
    }
    profile_refused("toque x segurar sem a segunda ação", "{ " HEAD ", \"teclas\": [[\"@toque_segurar:Space\", \"PLAY\"]] }", "@toque_segurar");
    profile_refused("toque x segurar com ação desconhecida", "{ " HEAD ", \"teclas\": [[\"@toque_segurar:Space\", \"PLAY\", \"VOAR\"]] }", "@toque_segurar");
    profile_refused("toque x segurar com tecla que não lê", "{ " HEAD ", \"teclas\": [[\"@toque_segurar:Banana\", \"PLAY\", \"UNDO\"]] }", "@toque_segurar");
#undef HEAD
}

// --- MI5a: the menus as data ---------------------------------------------------------------------------------------------

static void test_menus_data(void) {
    printf("menus por dados: a barra, os conjuntos e o cabeçalho do perfil\n");
    int with = 0;
    for (int preset = 0; preset < UIP_COUNT; preset++)
        if (interface_preset_menus(preset, "barra") || interface_preset_menus(preset, "cabecalho") || interface_preset_menus(preset, "conjuntos")) with++;
    CHECK(!interface_preset_menus(UIP_BLENDER, "barra") && !interface_preset_menus(UIP_BLENDER, "cabecalho") && with == 1,
          "o perfil Blender não descreve menus (os de sempre); só o Maya descreve (%d perfil)", with);
    const JsonValue* bar = interface_preset_menus(UIP_MAYA, "barra");
    const JsonValue* sets = interface_preset_menus(UIP_MAYA, "conjuntos");
    const JsonValue* header = interface_preset_menus(UIP_MAYA, "cabecalho");
    MenuDesc d;
    bool file = menus_menu_read(json_at(bar, 0), &d) && d.kind == MENU_DATA && strcmp(d.name, "File") == 0 && d.modes == MENU_MODE_ALL;
    MenuItem it;
    bool first = file && menus_item_read(json_at(d.items, 0), &it) && it.kind == MENU_ITEM_ACTION && it.action == KM_FILE_NEW;
    bool recent = file && menus_item_read(json_at(d.items, 2), &it) && it.kind == MENU_ITEM_MENU && it.menu == menus_reg_find("@recent") &&
                  strcmp(it.name, "Recent Files") == 0;
    bool sep = file && menus_item_read(json_at(d.items, 3), &it) && it.kind == MENU_ITEM_SEPARATOR;
    CHECK(json_len(bar) == 9 && first && recent && sep, "barra do Maya: 9 entradas; File começa em Novo, tem os recentes como submenu e separadores");
    bool create = menus_menu_read(json_at(bar, 2), &d) && d.kind == MENU_REGISTERED && d.menu == menus_reg_find("add") && strcmp(d.name, "Create") == 0;
    bool slot = menus_menu_read(json_at(bar, 7), &d) && d.kind == MENU_SET_SLOT;
    bool help = menus_menu_read(json_at(bar, 8), &d) && d.kind == MENU_REGISTERED && d.menu == menus_reg_find("help") && !d.name;
    CHECK(create && slot && help, "Create é o menu Adicionar com outro nome; o lugar do conjunto antes da Ajuda");
    bool modify = menus_menu_read(json_at(bar, 4), &d) && strcmp(d.name, "Modify") == 0 && menus_item_read(json_at(d.items, 5), &it) &&
                  it.kind == MENU_ITEM_PATH && strcmp(it.path, "object|Aplicar|Todas as transformações") == 0 &&
                  strcmp(it.name, "Freeze Transformations") == 0;
    bool windows = menus_menu_read(json_at(bar, 6), &d) && menus_item_read(json_at(d.items, 0), &it) && it.kind == MENU_ITEM_INLINE &&
                   it.menu == menus_reg_find("window") && menus_item_read(json_at(d.items, 2), &it) && it.kind == MENU_ITEM_SUB &&
                   json_len(it.items) == 10;
    CHECK(modify && windows, "um item de um menu registrado pelo caminho (Freeze Transformations), itens de um menu no lugar e um submenu");
    static const char* const set_names[5] = { "Modeling", "Rigging", "Animation", "FX", "Rendering" };
    static const int set_menus[5] = { 6, 4, 4, 4, 2 };
    int sets_ok = 0, differ = 0;
    for (int i = 0; i < 5 && i < menus_set_count(sets); i++) {
        if (strcmp(menus_set_name(sets, i), set_names[i]) == 0 && (int)json_len(menus_set_menus(sets, i)) == set_menus[i]) sets_ok++;
        // trocar de conjunto troca os menus: o primeiro menu de cada conjunto é outro
        MenuDesc a, b;
        if (i > 0 && menus_menu_read(json_at(menus_set_menus(sets, i), 0), &a) && menus_menu_read(json_at(menus_set_menus(sets, i - 1), 0), &b) &&
            strcmp(a.name ? a.name : "", b.name ? b.name : "") != 0)
            differ++;
    }
    CHECK(menus_set_count(sets) == 5 && sets_ok == 5 && differ == 4,
          "cinco conjuntos de menus (Modeling, Rigging, Animation, FX, Rendering), cada um com os menus dele");
    static KeymapBinding mk[KM_ACTION_COUNT];
    const UiProfileSet* built = ui_profiles_builtin(NULL);
    int nk = ui_profile_keys(built, ui_profile_find(built, "maya"), mk, KM_ACTION_COUNT), fkeys = 0;
    static const char* const fk[5] = { "F2", "F3", "F4", "F5", "F6" };
    for (int i = 0; i < nk; i++) {
        int at = (int)mk[i].action - (int)KM_MENU_SET_1;
        if (at >= 0 && at < 5 && strcmp(mk[i].chord[0], fk[at]) == 0) fkeys++;
    }
    CHECK(fkeys == 5, "no Maya F2..F6 escolhem o conjunto de menus");
    bool mode = menus_menu_read(json_at(header, json_len(header) - 1), &d) && d.kind == MENU_MODE_SLOT;
    CHECK(json_len(header) == 4 && mode && menus_menu_read(json_at(header, 0), &d) && d.menu == menus_reg_find("view"),
          "cabeçalho do Maya: View, Shading, Show e os menus do modo");
    int items = menus_count_items(bar);
    for (int i = 0; i < menus_set_count(sets); i++) items += menus_count_items(menus_set_menus(sets, i));
    items += menus_count_items(header);
    CHECK(items > 100, "%d itens nos menus do Maya, todos lidos", items);
    CHECK(menus_reg_find("@add") == 0 && menus_reg_find("add") == 0 && menus_reg_find("@nada") < 0 && menus_reg_count() == 30 &&
              menus_mode_from_code("edicao") == MENU_MODE_EDIT && menus_mode_from_code("x") == 0,
          "os menus registrados pelo id, com e sem @; os modos pelo código");

    // the reader: what it accepts and what it refuses, with the reason
#define MHEAD "\"codigo\": \"t\", \"nome\": \"T\", \"herda\": \"blender\""
    static UiProfile prof;
    UiProfileLog log = { 0 };
    const char* good = "{ " MHEAD ", \"menus\": { \"barra\": [ \"@file\", { \"nome\": \"Meu\", \"modos\": [\"objeto\", \"pose\"], \"itens\": "
                       "[ \"GROUP\", \"-\", \"@add\", { \"acao\": \"UNDO\", \"nome\": \"Voltar\" }, { \"itens_de\": \"@help\" }, "
                       "{ \"nome\": \"Sub\", \"itens\": [ \"REDO\" ] } ] }, \"@conjunto\" ], "
                       "\"conjuntos\": [ { \"nome\": \"A\", \"menus\": [ \"@uv\" ] } ], \"cabecalho\": [ \"@view\", \"@modo\" ] } }";
    // M1a / MI5b: an item that calls an operator of the registry with arguments
    {
        static UiProfile opp;
        UiProfileLog ol = { 0 };
        const char* with_op = "{ " MHEAD ", \"menus\": { \"barra\": [ { \"nome\": \"M\", \"itens\": [ "
                              "{ \"op\": \"object.apply\", \"args\": \"what=scale\", \"nome\": \"Freeze Scale\" }, { \"op\": \"object.group\" } ] } ] } }";
        bool oko = ui_profile_parse(&opp, with_op, strlen(with_op), "teste", &ol);
        const JsonValue* items = oko ? json_get(json_at(json_get(opp.layer[UIPL_MENUS], "barra"), 0), "itens") : NULL;
        MenuItem oi;
        bool read = oko && menus_item_read(json_at(items, 0), &oi) && oi.kind == MENU_ITEM_OP && strcmp(oi.op, "object.apply") == 0 &&
                    strcmp(oi.args, "what=scale") == 0 && strcmp(oi.name, "Freeze Scale") == 0 && menus_item_read(json_at(items, 1), &oi) &&
                    oi.kind == MENU_ITEM_OP && oi.args[0] == '\0';
        CHECK(read && ol.errors == 0, "um item de menu que chama um operador do registro com argumentos (%d erros)", ol.errors);
        if (oko) ui_profile_free(&opp);
    }
    bool ok = ui_profile_parse(&prof, good, strlen(good), "teste", &log);
    const JsonValue* mine = ok ? json_get(prof.layer[UIPL_MENUS], "barra") : NULL;
    bool modes = ok && menus_menu_read(json_at(mine, 1), &d) && d.modes == (MENU_MODE_OBJECT | MENU_MODE_POSE);
    bool renamed = modes && menus_item_read(json_at(d.items, 3), &it) && it.kind == MENU_ITEM_ACTION && it.action == KM_UNDO &&
                   strcmp(it.name, "Voltar") == 0;
    CHECK(ok && log.errors == 0 && json_len(mine) == 3 && modes && renamed && menus_count_items(mine) == 6,
          "um perfil com menus próprios carrega (%d erros): modos, ação com outro nome, 6 itens", log.errors);
    if (ok) ui_profile_free(&prof);
    static const char* const bad[][2] = {
        { "\"barra\": [ { \"nome\": \"M\", \"itens\": [ \"NAO_EXISTE\" ] } ]", "NAO_EXISTE" },
        { "\"barra\": [ \"@nada\" ]", "@nada" },
        { "\"barra\": [ { \"nome\": \"M\", \"itens\": [ { \"op\": \"objeto.voar\" } ] } ]", "objeto.voar" },
        { "\"barra\": [ { \"nome\": \"M\", \"itens\": [ { \"op\": \"object.apply\", \"args\": \"quanto=tudo\" } ] } ]", "object.apply" },
        { "\"barra\": [ { \"itens\": [ \"UNDO\" ] } ]", "menu 0" },
        { "\"barra\": [ { \"nome\": \"M\", \"itens\": [ { \"item\": \"semraiz\" } ] } ]", "semraiz" },
        { "\"barra\": [ { \"nome\": \"M\", \"modos\": [\"lua\"], \"itens\": [] } ]", "menu 0" },
        { "\"barra\": [ \"@modo\" ]", "@modo" },
        { "\"cabecalho\": [ \"@conjunto\" ]", "@conjunto" },
        { "\"barra\": \"File\"", "barra" },
        { "\"conjuntos\": [ { \"menus\": [] } ]", "conjuntos[0]" },
        { "\"barra\": [ { \"nome\": \"M\", \"itens\": [ { \"nome\": \"a\", \"itens\": [ { \"nome\": \"b\", \"itens\": [ { \"nome\": \"c\", \"itens\": "
          "[ { \"nome\": \"d\", \"itens\": [ \"UNDO\" ] } ] } ] } ] } ] } ]", "submenus" },
    };
    int refused = 0;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        char text[900];
        snprintf(text, sizeof text, "{ " MHEAD ", \"menus\": { %s } }", bad[i][0]);
        UiProfileLog blog = { 0 };
        bool added = ui_profile_parse(&prof, text, strlen(text), "teste", &blog);
        bool said = false;
        for (int k = 0; k < blog.count; k++)
            if (strstr(blog.line[k], bad[i][1])) said = true;
        if (!added && blog.errors > 0 && said) refused++;
        else printf("    aceito ou sem motivo: %s\n", bad[i][0]);
        if (added) ui_profile_free(&prof);
    }
    CHECK(refused == (int)(sizeof bad / sizeof bad[0]), "%d menus errados recusados com o motivo (ação, menu, nome, caminho, modo, lugar, forma, fundo demais)",
          refused);
#undef MHEAD
}

// --- MI16: the command line and the command history --------------------------------------------------------------------

static void test_cmd_line(void) {
    printf("linha de comando: o texto digitado vira um comando; histórico de comandos\n");
    i18n_set_language(LANG_PT_BR);
    interface_preset_glossary(UIP_BLENDER, UIP_TERMS_PROFILE);
    CHECK(cmd_line_resolve("GROUP", NULL) == KM_GROUP && cmd_line_resolve("group", NULL) == KM_GROUP && cmd_line_resolve("file save", NULL) == KM_FILE_SAVE &&
              cmd_line_resolve("  File_Save_As ", NULL) == KM_FILE_SAVE_AS,
          "pelo id, em qualquer caixa, com _ ou espaço");
    CHECK(cmd_line_resolve("Agrupar objetos", NULL) == KM_GROUP && cmd_line_resolve("agrupar OBJETOS", NULL) == KM_GROUP &&
              cmd_line_resolve("salvar", NULL) == KM_FILE_SAVE,
          "pelo nome na interface; o nome inteiro ganha de quem só o contém (\"salvar\" é Salvar, não Salvar como)");
    CHECK(cmd_line_resolve("Freeze Transformations", NULL) == KM_APPLY_MENU && cmd_line_resolve("freeze", NULL) == KM_APPLY_MENU &&
              cmd_line_resolve("Center Pivot", NULL) == KM_ORIGIN_CENTER && cmd_line_resolve("apply transformation", NULL) == KM_APPLY_MENU,
          "pelo nome de outro programa (Maya) e pelo inglês da interface, como a busca F3");
    CmdMatch m;
    int r = cmd_line_resolve("conjunto de menus", &m);
    CHECK(r == CMD_RESOLVE_AMBIGUOUS && m.count == 5 && m.candidates[0] == KM_MENU_SET_1 && m.candidates[4] == KM_MENU_SET_5,
          "um texto que serve a vários comandos não roda nenhum: lista os %d", m.count);
    r = cmd_line_resolve("xyzzy plugh", &m);
    CHECK(r == CMD_RESOLVE_NONE && m.count == 0 && cmd_line_resolve("", NULL) == CMD_RESOLVE_NONE && cmd_line_resolve("   ", NULL) == CMD_RESOLVE_NONE &&
              cmd_line_resolve(NULL, NULL) == CMD_RESOLVE_NONE,
          "o que não é comando não acha nada");
    CHECK(cmd_line_resolve("OUTLINER_DELETE", NULL) == CMD_RESOLVE_NONE && !cmd_line_action_ok(KM_OUTLINER_DELETE) && cmd_line_action_ok(KM_GROUP) &&
              cmd_line_action_ok(KM_FILE_SAVE) && !cmd_line_action_ok(-1) && !cmd_line_action_ok(KM_ACTION_COUNT),
          "só os comandos da vista 3D e os da janela (os de outro editor precisam do mouse nele)");
    // with the Maya profile the names are Maya's, and Tlender's own still work
    interface_preset_glossary(UIP_MAYA, UIP_TERMS_PROFILE);
    CHECK(cmd_line_resolve("Group", NULL) == KM_GROUP && cmd_line_resolve("Agrupar objetos", NULL) == KM_GROUP &&
              cmd_line_resolve("Reset Transformations", NULL) == KM_CLEAR_ALL_TRANSFORMS && cmd_line_resolve("GROUP", NULL) == KM_GROUP,
          "no perfil Maya: Group, Reset Transformations e o nome do Tlender");
    interface_preset_glossary(UIP_BLENDER, UIP_TERMS_PROFILE);

    cmd_history_clear();
    unsigned serial = cmd_history_serial();
    cmd_history_add('m', "GROUP", "Agrupar objetos");
    cmd_history_add('c', "FILE_SAVE", "Salvar");
    cmd_history_add('k', "UNDO", "");
    cmd_history_add('m', "", "nada");
    CHECK(cmd_history_count() == 3 && strstr(cmd_history_line(0), "GROUP") && strstr(cmd_history_line(0), "Agrupar objetos") &&
              strstr(cmd_history_line(0), "[menu]") && strstr(cmd_history_line(1), "[comando] FILE_SAVE") && strstr(cmd_history_line(2), "[tecla] UNDO") &&
              cmd_history_line(3)[0] == '\0' && cmd_history_line(-1)[0] == '\0' && cmd_history_serial() == serial + 3,
          "o histórico lista os comandos na ordem, com de onde vieram (%s)", cmd_history_line(0));
    for (int i = 0; i < CMD_HISTORY_MAX + 20; i++) {
        char id[32];
        snprintf(id, sizeof id, "CMD_%d", i);
        cmd_history_add('m', id, "");
    }
    CHECK(cmd_history_count() == CMD_HISTORY_MAX && strstr(cmd_history_line(0), "CMD_20") && strstr(cmd_history_line(CMD_HISTORY_MAX - 1), "CMD_219"),
          "guarda os %d últimos (o mais velho sai)", CMD_HISTORY_MAX);
    cmd_history_clear();
    CHECK(cmd_history_count() == 0 && cmd_history_line(0)[0] == '\0', "limpar esvazia");
}

// --- MI17: marking menus --------------------------------------------------------------------------------------------------

static void test_marking_menus(void) {
    printf("marking menus: direções, traço rápido, submenus e os menus do perfil\n");
    CHECK(mm_slot(0, -50, 10) == MM_N && mm_slot(50, 0, 10) == MM_E && mm_slot(0, 50, 10) == MM_S && mm_slot(-50, 0, 10) == MM_W &&
              mm_slot(40, -40, 10) == MM_NE && mm_slot(40, 40, 10) == MM_SE && mm_slot(-40, 40, 10) == MM_SW && mm_slot(-40, -40, 10) == MM_NW,
          "as oito direções (o y da tela cresce para baixo: N é para cima)");
    CHECK(mm_slot(3, -4, 10) == -1 && mm_slot(0, 0, 0) == -1 && mm_slot(10, -50, 10) == MM_N && mm_slot(30, -50, 10) == MM_NE,
          "dentro da zona morta nada; cada direção pega a fatia em volta dela");
    float dx, dy;
    mm_slot_dir(MM_NE, &dx, &dy);
    CHECK(strcmp(mm_slot_key(MM_SW), "SW") == 0 && mm_slot_from_key("NW") == MM_NW && mm_slot_from_key("X") == -1 && dx > 0.7f && dy < -0.7f,
          "os nomes das direções");
    int slots[8];
    static const float up[5][2] = { { 500, 400 }, { 500, 385 }, { 501, 370 }, { 500, 352 }, { 499, 335 } };
    static const float tiny[3][2] = { { 500, 400 }, { 502, 401 }, { 503, 399 } };
    static const float corner[9][2] = { { 500, 400 }, { 512, 388 }, { 524, 376 }, { 536, 364 }, { 548, 352 }, // NE
                                        { 548, 336 }, { 549, 320 }, { 548, 304 }, { 548, 288 } };             // then N
    static const float shaky[7][2] = { { 500, 400 }, { 516, 400 }, { 532, 401 }, { 546, 387 }, { 562, 388 }, { 578, 388 }, { 594, 389 } };
    static const float back[7][2] = { { 500, 400 }, { 520, 400 }, { 540, 400 }, { 560, 400 }, { 540, 400 }, { 520, 400 }, { 500, 401 } };
    int n = mm_stroke(up, 5, 14, slots, 8);
    CHECK(n == 1 && slots[0] == MM_N, "um traço para cima: N");
    CHECK(mm_stroke(tiny, 3, 14, slots, 8) == 0 && mm_stroke(up, 1, 14, slots, 8) == 0, "um clique sem traço não escolhe nada");
    n = mm_stroke(corner, 9, 14, slots, 8);
    CHECK(n == 2 && slots[0] == MM_NE && slots[1] == MM_N, "um traço com canto (NE e depois N): dois trechos");
    n = mm_stroke(shaky, 7, 14, slots, 8);
    CHECK(n == 1 && slots[0] == MM_E, "um passo torto no meio do traço é a mão tremendo: continua E");
    n = mm_stroke(back, 7, 14, slots, 8);
    CHECK(n == 2 && slots[0] == MM_E && slots[1] == MM_W, "ir e voltar: E e depois W");
    static const float two[2][2] = { { 0, 0 }, { 30, 30 } };
    n = mm_stroke(two, 2, 14, slots, 8);
    CHECK(n == 1 && slots[0] == MM_SE, "traço curto: a direção do primeiro ponto ao último");

    // the Maya profile's menus
    const JsonValue* marking = interface_preset_menus(UIP_MAYA, "marking");
    int with = 0;
    for (int preset = 0; preset < UIP_COUNT; preset++) with += interface_preset_marking(preset) ? 1 : 0;
    CHECK(json_len(marking) == 5 && interface_preset_marking(UIP_MAYA) && !interface_preset_marking(UIP_BLENDER) && with == 1 &&
              !interface_preset_menus(UIP_BLENDER, "marking"),
          "só o perfil Maya abre marking menus no botão direito (%d menus)", (int)json_len(marking));
    const JsonValue* obj = mm_find(marking, MM_BUTTON_RIGHT, 0, MENU_MODE_OBJECT);
    const JsonValue* comp = mm_find(marking, MM_BUTTON_RIGHT, 0, MENU_MODE_EDIT);
    const JsonValue* create = mm_find(marking, MM_BUTTON_RIGHT, MM_MOD_SHIFT, MENU_MODE_OBJECT);
    const JsonValue* sel = mm_find(marking, MM_BUTTON_RIGHT, MM_MOD_CTRL, MENU_MODE_EDIT);
    CHECK(obj && comp && create && sel && obj != comp && strcmp(json_get_str(obj, "nome", ""), "Object") == 0 &&
              strcmp(json_get_str(sel, "nome", ""), "Select") == 0 && !mm_find(marking, MM_BUTTON_RIGHT, MM_MOD_CTRL, MENU_MODE_OBJECT) &&
              !mm_find(marking, MM_BUTTON_LEFT, 0, MENU_MODE_OBJECT) && !mm_find(marking, MM_BUTTON_RIGHT, 0, MENU_MODE_SCULPT),
          "o menu do momento: pelo botão, pelos modificadores e pelo modo");
    MmMenu m;
    MenuItem it;
    bool read = mm_menu_read(obj, &m) && m.slot[MM_N] && m.slot[MM_W] && !m.slot[MM_SW] && json_len(m.list) == 11 &&
                menus_item_read(m.slot[MM_N], &it) && it.action == KM_SELECT_EDGE && mm_is_submenu(m.slot[MM_NE]) && !mm_is_submenu(m.slot[MM_N]);
    CHECK(read, "menu do objeto: aresta em cima, vértice à esquerda, Create é um submenu radial, 11 linhas na lista");
    int one[1] = { MM_S }, two_slots[2] = { MM_NE, MM_N }, wrong[2] = { MM_N, MM_E }, empty[1] = { MM_SW };
    const JsonValue* face = mm_walk(obj, one, 1);
    const JsonValue* cube = mm_walk(obj, two_slots, 2);
    bool walk = face && menus_item_read(face, &it) && it.action == KM_SELECT_FACE && cube && menus_item_read(cube, &it) &&
                it.kind == MENU_ITEM_PATH && strcmp(it.path, "add_mesh|Cubo") == 0 && !mm_walk(obj, wrong, 2) && !mm_walk(obj, empty, 1) &&
                !mm_walk(obj, one, 0);
    CHECK(walk, "o traço S chega à face; NE e depois N chega ao cubo pelo submenu; traço além de um item ou para um lugar vazio não acha nada");
    CHECK(mm_count_items(marking) > 40, "%d itens nos marking menus do Maya", mm_count_items(marking));

    // the reader refuses what it doesn't understand
    i18n_set_language(LANG_PT_BR);
#define MHEAD "\"codigo\": \"t\", \"nome\": \"T\", \"herda\": \"blender\""
    profile_refused("marking que não é lista", "{ " MHEAD ", \"menus\": { \"marking\": { \"radial\": {} } } }", "menus.marking");
    profile_refused("marking sem radial", "{ " MHEAD ", \"menus\": { \"marking\": [ { \"nome\": \"A\", \"lista\": [] } ] } }", "radial");
    profile_refused("direção desconhecida", "{ " MHEAD ", \"menus\": { \"marking\": [ { \"nome\": \"A\", \"radial\": { \"NNE\": \"UNDO\" } } ] } }", "NNE");
    profile_refused("item desconhecido na direção", "{ " MHEAD ", \"menus\": { \"marking\": [ { \"nome\": \"A\", \"radial\": { \"N\": \"VOAR\" } } ] } }", "direção N");
    profile_refused("item desconhecido na lista", "{ " MHEAD ", \"menus\": { \"marking\": [ { \"nome\": \"A\", \"radial\": {}, \"lista\": [\"VOAR\"] } ] } }", "lista");
    profile_refused("botão desconhecido", "{ " MHEAD ", \"menus\": { \"marking\": [ { \"nome\": \"A\", \"quando\": { \"botao\": \"quarto\" }, \"radial\": {} } ] } }", "quando");
    profile_refused("submenu sem nome", "{ " MHEAD ", \"menus\": { \"marking\": [ { \"nome\": \"A\", \"radial\": { \"N\": { \"radial\": {} } } } ] } }", "nome");
    profile_refused("radiais demais", "{ " MHEAD ", \"menus\": { \"marking\": [ { \"nome\": \"A\", \"radial\": { \"N\": { \"nome\": \"b\", \"radial\": { \"N\": "
                    "{ \"nome\": \"c\", \"radial\": { \"N\": { \"nome\": \"d\", \"radial\": {} } } } } } } } ] } }", "demais");
#undef MHEAD
}

// --- MI47: the quick setup ----------------------------------------------------------------------------------------------

static void test_setup_wizard(void) {
    printf("configuração rápida: de qual programa você vem, e o tour\n");
    CHECK(setup_first_run("", false) && setup_first_run(NULL, false) && !setup_first_run("0.22", false) && !setup_first_run("", true),
          "abre sozinha só numa instalação nova que ainda não a viu");
    int presets = 0;
    for (int i = 0; i < setup_program_count(); i++) presets |= 1 << setup_program_preset(i);
    CHECK(setup_program_count() == 7 && presets == (1 << UIP_COUNT) - 1 && strcmp(setup_program_name(1), "Maya") == 0 &&
              setup_program_preset(1) == UIP_MAYA && setup_program_preset(6) == UIP_BLENDER && setup_program_preset(99) == UIP_BLENDER &&
              setup_program_of_preset(UIP_HOUDINI) == 4 && setup_program_name(-1)[0] == '\0',
          "sete respostas: os seis perfis e \"nenhum\" (que fica no Blender)");
    SetupWizard w = { 0 };
    setup_open(&w, UIP_BLENDER);
    CHECK(w.stage == SETUP_CHOOSE && w.program == 0 && !setup_next(&w) && !setup_back(&w) && w.stage == SETUP_CHOOSE, "abre na pergunta, no programa do perfil em uso");
    int preset = setup_choose(&w, 1);
    CHECK(preset == UIP_MAYA && w.stage == SETUP_TOUR && w.step == 0 && w.program == 1, "escolher Maya liga o perfil Maya e começa o tour");
    int steps = 1;
    bool back_first = setup_back(&w);
    while (setup_next(&w)) steps++;
    CHECK(!back_first && steps == SETUP_TOUR_STEPS && w.stage == SETUP_CLOSED, "o tour tem %d passos e fecha depois do último", steps);
    setup_open(&w, UIP_MAYA);
    bool opened_on_maya = w.program == 1;
    setup_skip(&w);
    CHECK(opened_on_maya && w.stage == SETUP_CLOSED && !setup_next(&w), "pular fecha sem escolher nada");
    setup_open(&w, UIP_BLENDER);
    setup_choose(&w, 3);
    setup_next(&w);
    setup_next(&w);
    bool went_back = setup_back(&w) && w.step == 1;
    i18n_set_language(LANG_PT_BR);
    int titled = 0;
    for (int i = 0; i < SETUP_TOUR_STEPS; i++) titled += setup_step_title(i)[0] && i18n_has(setup_step_title(i)) ? 1 : 0;
    CHECK(went_back && titled == SETUP_TOUR_STEPS && setup_step_title(9)[0] == '\0', "voltar um passo; os cinco passos têm título");
}

// --- MI48: the printable shortcut sheet ------------------------------------------------------------------------------------

static bool has_bytes(const char* data, size_t len, const char* needle) {
    size_t n = strlen(needle);
    for (size_t i = 0; n && i + n <= len; i++)
        if (memcmp(data + i, needle, n) == 0) return true;
    return false;
}

static void test_shortcut_sheet(void) {
    printf("folha de atalhos: PDF A4 do perfil, com o teclado e a tabela\n");
    i18n_set_language(LANG_PT_BR);
    interface_preset_glossary(UIP_BLENDER, UIP_TERMS_PROFILE);
    static Prefs p;
    prefs_default(&p);
    interface_preset_apply(&p, UIP_MAYA, UIP_PART_ALL);
    Keymap base;
    keymap_default(&base);
    static int actions[KM_ACTION_COUNT];
    int n = shortcut_sheet_actions(&p.keymap, &base, actions, KM_ACTION_COUNT), n_one = shortcut_sheet_actions(&p.keymap, NULL, NULL, 0);
    bool has_group = false, has_outliner = false;
    for (int i = 0; i < n; i++) {
        has_group |= actions[i] == KM_GROUP;
        has_outliner |= actions[i] == KM_OUTLINER_DELETE;
    }
    CHECK(n > 100 && n_one > 80 && n_one <= n && has_group && !has_outliner, "%d comandos com tecla na folha (os da vista 3D e os da janela; %d só no perfil)", n, n_one);
    KmChord w, f9, zero = { 0, 0 };
    keymap_parse_chord("W", &w);
    keymap_parse_chord("F9", &f9);
    CHECK(shortcut_sheet_key_action(&p.keymap, w.key) == KM_TOOL_MOVE && shortcut_sheet_key_action(&p.keymap, f9.key) == KM_SELECT_VERTEX &&
              shortcut_sheet_key_action(&base, w.key) != KM_TOOL_MOVE && shortcut_sheet_key_action(&p.keymap, zero.key) == -1,
          "no teclado: W é Mover e F9 é Vértice no Maya (no Tlender o W é outro)");
    const char* path = "tlender_test_atalhos.pdf";
    char err[160];
    bool ok = shortcut_sheet_pdf(path, "Maya", &p.keymap, &base, err, sizeof err);
    size_t len = 0;
    char* data = NULL;
    FILE* f = ok ? tl_fopen(path, "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        len = (size_t)ftell(f);
        fseek(f, 0, SEEK_SET);
        data = malloc(len + 1);
        if (data && fread(data, 1, len, f) != len) len = 0;
        fclose(f);
    }
    bool pdf = data && len > 4000 && memcmp(data, "%PDF-1.4", 8) == 0 && has_bytes(data, len, "%%EOF") && has_bytes(data, len, "/MediaBox [0 0 595 842]") &&
               has_bytes(data, len, "/Helvetica");
    // the xref points at the objects: "startxref N" and the word xref at N
    unsigned xref = 0;
    for (size_t i = 0; data && i + 9 < len; i++)
        if (memcmp(data + i, "startxref", 9) == 0) xref = (unsigned)strtoul(data + i + 9, NULL, 10);
    bool table = xref > 0 && xref + 4 < len && memcmp(data + xref, "xref", 4) == 0;
    CHECK(ok && pdf && table, "PDF gravado: A4, fontes padrão, tabela de objetos no lugar (%u bytes)", (unsigned)len);
    char here[96], there[96], row[260];
    keymap_display_action(&p.keymap, KM_TOOL_MOVE, here, sizeof here);
    keymap_display_action(&base, KM_TOOL_MOVE, there, sizeof there);
    snprintf(row, sizeof row, "(%s) Tj", here);
    bool move_keys = data && has_bytes(data, len, row) && strcmp(here, there) != 0;
    snprintf(row, sizeof row, "(%s) Tj", there);
    move_keys = move_keys && (!there[0] || has_bytes(data, len, row));
    CHECK(move_keys && has_bytes(data, len, "(No Maya) Tj") && has_bytes(data, len, "(No Tlender) Tj") && has_bytes(data, len, "(Agrupar objetos) Tj") &&
              has_bytes(data, len, "(Ctrl+G) Tj") && has_bytes(data, len, "Tlender: atalhos do perfil Maya"),
          "os atalhos certos: Mover com a tecla do Maya (%s) e a do Tlender (%s); Agrupar objetos com Ctrl+G; as colunas No Maya e No Tlender", here, there);
    CHECK(data && has_bytes(data, len, "\\347") && !has_bytes(data, len, "\xC3\xA7"), "os acentos vão no código da fonte padrão (ç = \\347), não em UTF-8");
    free(data);
    // one column for Tlender's own profile; a path that can't be written says so
    ok = shortcut_sheet_pdf(path, "Tlender", &base, NULL, err, sizeof err);
    f = ok ? tl_fopen(path, "rb") : NULL;
    char head[9] = "";
    if (f) {
        if (fread(head, 1, 8, f) != 8) head[0] = '\0';
        fclose(f);
    }
    bool refused = !shortcut_sheet_pdf("pasta_que_nao_existe_tlender/x.pdf", "Maya", &p.keymap, &base, err, sizeof err) && err[0];
    CHECK(ok && strcmp(head, "%PDF-1.4") == 0 && refused, "uma coluna no perfil do Tlender; pasta que não existe: erro com o motivo (%s)", err);
    tl_remove_file(path);
}

// --- MI49: the Help Line's text by profile ---------------------------------------------------------------------------------

static void test_help_line(void) {
    printf("linha de ajuda: uma frase do perfil por modo\n");
    const char* obj = interface_preset_help_line(UIP_MAYA, "objeto");
    const char* edit = interface_preset_help_line(UIP_MAYA, "edicao");
    int with = 0;
    for (int preset = 0; preset < UIP_COUNT; preset++) with += interface_preset_help_line(preset, "objeto") ? 1 : 0;
    CHECK(obj && strstr(obj, "marking menu") && edit && strcmp(obj, edit) != 0 && !interface_preset_help_line(UIP_MAYA, "escultura") &&
              !interface_preset_help_line(UIP_BLENDER, "objeto") && !interface_preset_help_line(UIP_MAYA, NULL) && !interface_preset_help_line(-1, "objeto") &&
              with == 1,
          "o perfil Maya tem a frase do Modo Objeto e a do Modo Edição; o Blender não tem (as dicas de sempre)");
}

// --- MI50: the test record ----------------------------------------------------------------------------------------------

static double s_fake_clock;
static double fake_clock(void) { return s_fake_clock; }

static char* read_all(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    *len = 0;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* data = malloc((size_t)n + 1);
    if (data) {
        *len = fread(data, 1, (size_t)n, f);
        data[*len] = '\0';
    }
    fclose(f);
    return data;
}

static void test_test_log(void) {
    printf("registro de teste: local, opcional, desligado por padrão\n");
    i18n_set_language(LANG_PT_BR);
    interface_preset_glossary(UIP_BLENDER, UIP_TERMS_PROFILE);
    const char* path = "tlender_test_registro.txt";
    tl_remove_file(path);
    static Prefs p;
    prefs_default(&p);
    // off: nothing is written, whatever happens
    test_log_stop();
    test_log_command('m', "GROUP", "Agrupar objetos");
    test_log_dead_key("Ctrl+K");
    test_log_search_miss("banana");
    test_log_task_begin("1");
    cmd_history_add('m', "UNDO", "Desfazer");
    size_t len = 0;
    char* data = read_all(path, &len);
    CHECK(!p.test_log && !test_log_on() && test_log_file()[0] == '\0' && !data && !test_log_task_open() && test_log_task_end() == 0.0,
          "desligado por padrão: nada é gravado e nenhum arquivo aparece");
    free(data);
    // on: a readable file
    s_fake_clock = 100.0;
    test_log_set_clock(fake_clock);
    bool started = test_log_start(path);
    s_fake_clock = 101.5;
    cmd_history_add('m', "GROUP", "Agrupar objetos"); // what every menu, button and the command line call
    test_log_task_begin("1");
    s_fake_clock = 103.0;
    test_log_command('k', "UNDO", "Desfazer");
    test_log_dead_key("Ctrl+K");
    test_log_search_miss("banana");
    s_fake_clock = 113.5;
    double seconds = test_log_task_end();
    test_log_note("observação do testador");
    int done = test_log_tasks_done();
    test_log_stop();
    data = read_all(path, &len);
    bool lines = data && strstr(data, "Registro de teste do Tlender (local, não é enviado):") && strstr(data, "[     1.5 s] comando: GROUP (Agrupar objetos) [menu]") &&
                 strstr(data, "tarefa começou: 1") && strstr(data, "comando: UNDO (Desfazer) [tecla]") && strstr(data, "tecla sem ação: Ctrl+K") &&
                 strstr(data, "busca sem resultado: banana") && strstr(data, "observação do testador") && strstr(data, "fim do registro");
    bool task = data && strstr(data, "tarefa terminou: 1: 12.0 s, 1 comando(s), 1 tecla(s) sem ação, 1 busca(s) sem resultado");
    CHECK(started && lines && task && fabs(seconds - 12.0) < 1e-9 && done == 1 && !test_log_on(),
          "ligado: um arquivo de texto com os comandos (e como foram feitos), a tecla sem ação, a busca sem resultado e a tarefa com o tempo (%.1f s)", seconds);
    // text only: every byte is a printable character, a line break or part of a UTF-8 letter
    bool plain = data != NULL;
    for (size_t i = 0; plain && i < len; i++) plain = (unsigned char)data[i] >= 0x20 || data[i] == '\n' || data[i] == '\r';
    CHECK(plain && len > 200 && len < 2000, "o arquivo é texto legível (%u bytes)", (unsigned)len);
    free(data);
    // a second session appends; a task left open is closed by the stop
    s_fake_clock = 200.0;
    test_log_start(path);
    test_log_task_begin("2");
    test_log_task_begin("3");
    s_fake_clock = 205.0;
    test_log_stop();
    data = read_all(path, &len);
    int sessions = 0, ended = 0;
    for (const char* q = data; q && (q = strstr(q, "=== Registro")) != NULL; q++) sessions++;
    for (const char* q = data; q && (q = strstr(q, "tarefa terminou")) != NULL; q++) ended++;
    CHECK(sessions == 2 && ended == 3 && !test_log_start("pasta_que_nao_existe_tlender/x.txt") && !test_log_on(),
          "uma sessão nova continua o arquivo; tarefa aberta fecha ao começar outra e ao desligar; caminho que não dá para gravar fica desligado");
    free(data);
    test_log_set_clock(NULL);
    tl_remove_file(path);
    char def[1100] = "";
    CHECK(test_log_default_path(def, sizeof def) && strstr(def, "registro_de_teste.txt"), "o arquivo padrão fica na pasta de configuração");
}

static void test_ui_profile_all(void) {
    test_test_log();
    test_help_line();
    test_shortcut_sheet();
    test_setup_wizard();
    test_marking_menus();
    test_cmd_line();
    test_menus_data();
    test_profiles_builtin();
    test_profile_keys();
    test_strips();
    test_theme_metrics();
    test_cmd_alias();
    test_profiles_glossary();
    test_profiles_switch();
    test_profiles_blender_golden();
    test_profiles_user();
    test_profiles_json_comments();
    test_profiles_inherit();
    test_profiles_validation();
}
