// TLENDER_SMOKE=mi44 (plan item MI44): the menus of the Blender profile against the frozen list
// (data/interface_profiles/blender/menus.txt, src/ui_menus_frozen.c). The program's own state first: the factory scene,
// Object Mode, nothing selected, the Blender profile's menus; every menu walked and listed; the list must be the frozen
// one, line for line. Then the test of the test: one item renamed in the list must be caught. With
// TLENDER_MI44_EXPORT=<file> the list is written there instead (a menu changed on purpose). Ends "mi44: OK" or
// "mi44: FALHOU".
char* ui_menus_snapshot(App* app, int* count);
const char* ui_menus_frozen_text(void);

static int mi44_diff(const char* a, const char* b, char* first, size_t cap) {
    int diff = 0;
    first[0] = '\0';
    while (*a || *b) {
        const char* ea = strchr(a, '\n');
        const char* eb = strchr(b, '\n');
        size_t la = ea ? (size_t)(ea - a) : strlen(a), lb = eb ? (size_t)(eb - b) : strlen(b);
        while (la && a[la - 1] == '\r') la--;
        while (lb && b[lb - 1] == '\r') lb--;
        if (la != lb || memcmp(a, b, la) != 0) {
            if (!diff) snprintf(first, cap, "agora \"%.*s\", congelado \"%.*s\"", (int)(la > 120 ? 120 : la), a, (int)(lb > 120 ? 120 : lb), b);
            diff++;
        }
        a = ea ? ea + 1 : a + la;
        b = eb ? eb + 1 : b + lb;
        if (!ea && !*a && !eb && !*b) break;
        if (!ea) a = a + strlen(a);
        if (!eb) b = b + strlen(b);
    }
    return diff;
}

static bool mi44_step(App* app, int step) {
    (void)step;
    static int stage, base_pos;
    Scene* s = &app->scene;
    if (stage == 0) {
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        undo_push(app, "mi44: antes");
        // the factory state: the default scene, nothing selected, Object Mode
        scene_clear(s);
        scene_init_default(s);
        scene_deselect_all(s);
        s->active = -1;
        stage = 1;
        return true;
    }
    if (stage == 1) {
        int n = 0;
        // the factory state has no recent files: the user's own list (it changes with every file opened) stays out
        AppState* st = app_state();
        int recent_n = st->recent_count;
        st->recent_count = 0;
        char* now = ui_menus_snapshot(app, &n);
        st->recent_count = recent_n;
        const char* exp = getenv("TLENDER_MI44_EXPORT");
        int bad = 0;
        if (exp && exp[0]) {
            FILE* f = tl_fopen(exp, "wb");
            bool ok = f && now && fwrite(now, 1, strlen(now), f) == strlen(now);
            if (f) ok = fclose(f) == 0 && ok;
            if (!ok) bad++;
            sm_log("mi44: %d itens de menu gravados em %s%s", n, exp, ok ? "" : "  ERRADO");
        } else {
            const char* frozen = ui_menus_frozen_text();
            char first[400];
            int d = now ? mi44_diff(now, frozen, first, sizeof first) : -1;
            if (d != 0) bad++;
            sm_log("mi44: %d itens nos menus do perfil Blender; %d linha(s) diferente(s) da lista congelada%s%s%s", n, d, d ? " (" : "", first, d ? ")  ERRADO" : "");
            // the test of the test: one item renamed must be caught
            char* changed = now ? malloc(strlen(now) + 8) : NULL;
            if (changed) {
                strcpy(changed, now);
                char* bar = strchr(changed, '|');
                if (bar && bar[1]) bar[1] = bar[1] == 'X' ? 'Y' : 'X';
                int d2 = mi44_diff(changed, frozen, first, sizeof first);
                if (d2 == 0) bad++;
                sm_log("mi44: um item mudado na lista: %d linha(s) acusada(s)%s", d2, d2 ? "" : "  ERRADO");
                free(changed);
            }
        }
        free(now);
        app_undo_goto(app, base_pos + 1);
        app_undo_goto(app, base_pos);
        sm_log(bad ? "mi44: FALHOU (%d coisa(s) fora do esperado)" : "mi44: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}
