// Anonymous usage statistics (usage.h; tlender_tests usage): the random UUID and its persistence in app_state.ini, the
// consent (nothing goes without "Allow", the window only while unanswered), the ping's JSON and its sending to a local
// server that imitates the relay's POST /ping, and the 5-minute heartbeat. Included by test_core.c.
#include "usage.h"

static int us_relay(const char* headers, const char* body, size_t len, char* reply, size_t cap) {
    (void)reply;
    (void)cap;
    // the relay's checks (worker.js): the key, the JSON fields
    if (!strstr(headers, "X-Tlender-Key: us-chave")) return 403;
    if (len > 1024 || !strstr(body, "\"uuid\":\"") || !strstr(body, "\"evento\":\"")) return 400;
    return 204;
}

static void test_usage_uuid(const char* tmp) {
    printf("uso anônimo: UUID v4\n");
    char a[40], b[40];
    CHECK(usage_uuid_new(a, sizeof a) && usage_uuid_new(b, sizeof b), "UUID gerado");
    CHECK(usage_uuid_valid(a) && usage_uuid_valid(b), "v4 válido: %s", a);
    CHECK(strcmp(a, b) != 0, "dois UUIDs diferentes");
    CHECK(strlen(a) == 36 && a[14] == '4' && strchr("89ab", a[19]), "versão 4 e variante: %s", a);
    char small[20];
    CHECK(!usage_uuid_new(small, sizeof small), "buffer pequeno recusado");
    // 200 UUIDs: all valid and different, every hex digit appears (not a fixed pattern)
    static char many[200][40];
    bool all_ok = true, all_diff = true;
    int seen[16] = { 0 };
    for (int i = 0; i < 200; i++) {
        all_ok &= usage_uuid_new(many[i], sizeof many[i]) && usage_uuid_valid(many[i]);
        for (int j = 0; j < i && all_diff; j++) all_diff &= strcmp(many[i], many[j]) != 0;
        for (const char* p = many[i]; *p; p++)
            if (*p != '-') seen[*p <= '9' ? *p - '0' : *p - 'a' + 10]++;
    }
    int digits = 0;
    for (int i = 0; i < 16; i++) digits += seen[i] > 0;
    CHECK(all_ok && all_diff && digits == 16, "200 UUIDs válidos e diferentes (%d dígitos)", digits);
    const char* bad[] = { "", "nao-e-uuid", "4a1b2c3d-0000-3000-8000-000000000001", "4a1b2c3d-0000-4000-c000-000000000001",
                          "4A1B2C3D-0000-4000-8000-000000000001", "4a1b2c3d00000-4000-8000-000000000001",
                          "4a1b2c3d-0000-4000-8000-0000000000012" };
    bool rejected = true;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) rejected &= !usage_uuid_valid(bad[i]);
    CHECK(rejected && !usage_uuid_valid(NULL), "UUIDs inválidos recusados (versão, variante, maiúsculas, tamanho)");
    // ensure: a valid one stays, anything else is replaced
    char keep[40];
    snprintf(keep, sizeof keep, "%s", a);
    CHECK(!usage_uuid_ensure(keep, sizeof keep) && !strcmp(keep, a), "UUID válido fica");
    char broken[40] = "abc";
    CHECK(usage_uuid_ensure(broken, sizeof broken) && usage_uuid_valid(broken), "UUID estragado trocado por um novo");

    // persistence in app_state.ini: a fresh file has no answer and no UUID; saved and read again, the same
    char path[1200];
    snprintf(path, sizeof path, "%s/usage_state.ini", tmp);
    AppState s;
    appstate_default(&s);
    CHECK(s.usage_consent == USAGE_UNASKED && !s.usage_uuid[0], "padrão: sem resposta e sem UUID");
    usage_uuid_ensure(s.usage_uuid, sizeof s.usage_uuid);
    s.usage_consent = USAGE_ALLOWED;
    CHECK(appstate_save(&s, path), "estado salvo");
    AppState r;
    CHECK(appstate_load(&r, path) && r.usage_consent == USAGE_ALLOWED && !strcmp(r.usage_uuid, s.usage_uuid),
          "UUID e resposta lidos de novo (%s)", r.usage_uuid);
    CHECK(!usage_uuid_ensure(r.usage_uuid, sizeof r.usage_uuid), "na abertura seguinte o UUID não muda");
    s.usage_consent = USAGE_DECLINED;
    appstate_save(&s, path);
    CHECK(appstate_load(&r, path) && r.usage_consent == USAGE_DECLINED, "\"Agora não\" fica guardado");
    // an app_state.ini of an older version (no usage lines) and a damaged value
    FILE* f = tl_fopen(path, "wb");
    if (f) {
        fprintf(f, "show_splash = 1\nlast_version = 0.25\n");
        fclose(f);
    }
    CHECK(appstate_load(&r, path) && r.usage_consent == USAGE_UNASKED && !r.usage_uuid[0], "arquivo antigo: pergunta");
    f = tl_fopen(path, "wb");
    if (f) {
        fprintf(f, "usage_consent = 7\nusage_uuid = 4a1b2c3d-0000-4000-8000-000000000001\n");
        fclose(f);
    }
    CHECK(appstate_load(&r, path) && r.usage_consent == USAGE_UNASKED, "valor estranho: pergunta de novo");
}

static void test_usage_consent(void) {
    printf("uso anônimo: permissão e janela\n");
    CHECK(usage_should_ask(USAGE_UNASKED, false), "sem resposta: a janela abre");
    CHECK(!usage_should_ask(USAGE_ALLOWED, false) && !usage_should_ask(USAGE_DECLINED, false), "respondida: não abre mais");
    CHECK(!usage_should_ask(USAGE_UNASKED, true), "testes (variável de ambiente): não abre");
    // nothing is due without permission, for an hour of frames
    UsageSchedule sc = { 0 };
    int due = 0;
    for (double t = 0; t < 3600; t += 0.5) due += usage_due(&sc, t, false, false) != NULL;
    CHECK(due == 0, "sem permissão nada é enviado (%d)", due);
}

static void test_usage_schedule(void) {
    printf("uso anônimo: open e heartbeat a cada 5 min\n");
    UsageSchedule sc = { 0 };
    const char* e = usage_due(&sc, 10.0, true, false);
    CHECK(e && !strcmp(e, "open"), "permitido: \"open\" na hora");
    CHECK(!usage_due(&sc, 10.1, true, false), "não repete no quadro seguinte");
    int beats = 0, opens = 0;
    double first = -1;
    for (double t = 10.0; t <= 10.0 + 3601.0; t += 1.0 / 60.0) { // an hour at 60 FPS
        const char* x = usage_due(&sc, t, true, false);
        if (x && !strcmp(x, "heartbeat")) {
            if (first < 0) first = t;
            beats++;
        } else if (x) {
            opens++;
        }
    }
    CHECK(opens == 0 && beats == 12, "uma hora: 12 heartbeats e nenhum open a mais (%d, %d)", beats, opens);
    CHECK(first >= 10.0 + USAGE_HEARTBEAT_S - 0.02 && first < 10.0 + USAGE_HEARTBEAT_S + 0.05, "o 1º heartbeat em 5 min (%.2f)", first);
    // a ping in flight holds the next one; it goes once when free, without a burst
    UsageSchedule b = { 0 };
    usage_due(&b, 0.0, true, false);
    CHECK(!usage_due(&b, 400.0, true, true), "ocupado: espera");
    const char* x = usage_due(&b, 401.0, true, false);
    CHECK(x && !strcmp(x, "heartbeat") && !usage_due(&b, 402.0, true, false), "livre: um heartbeat só");
    // after a long sleep (the computer suspended for an hour): one ping, not twelve
    int n = 0;
    for (double t = 5000.0; t < 5001.0; t += 0.1) n += usage_due(&b, t, true, false) != NULL;
    CHECK(n == 1, "depois de suspenso: um ping (%d)", n);
    // allowed in the middle of the run: "open" then
    UsageSchedule m = { 0 };
    usage_due(&m, 0.0, false, false);
    x = usage_due(&m, 30.0, true, false);
    CHECK(x && !strcmp(x, "open"), "permitido no meio: \"open\"");
    usage_due(&m, 31.0, false, false); // turned off
    CHECK(!usage_due(&m, 400.0, false, false), "desligado: nada");
}

static void test_usage_send(void) {
    printf("uso anônimo: o ping contra um relay local\n");
    char uuid[40], json[400];
    usage_uuid_new(uuid, sizeof uuid);
    size_t n = usage_ping_json(uuid, "tlender", "windows", "0.25_b", "open", json, sizeof json);
    char want[400];
    snprintf(want, sizeof want, "{\"uuid\":\"%s\",\"produto\":\"tlender\",\"plataforma\":\"windows\",\"versao\":\"0.25_b\","
                                "\"evento\":\"open\"}", uuid);
    CHECK(n > 0 && !strcmp(json, want), "JSON do contrato: %s", json);
    CHECK(n < 200, "leve: %zu bytes", n);
    CHECK(!usage_ping_json("x", "tlender", "windows", "0.25", "open", json, sizeof json), "UUID inválido: nada");
    CHECK(!usage_ping_json(uuid, "tlender", "windows", "0.25 \"x", "open", json, sizeof json), "versão com aspas: nada");
    CHECK(!usage_ping_json(uuid, "tlender", "windows", "0.25", "open", json, 40), "não cabe: nada");
    CHECK(!strcmp(usage_product(), "tlender") && !strcmp(usage_platform(), "windows"), "PC: tlender / windows");
    // the target from endpoints.ini
    UsageTarget t;
    endpoints_reload("[reports]\nreport_url = https://relay.example/\napp_key = abc\n");
    usage_target_load(&t);
    CHECK(!strcmp(t.url, "https://relay.example/ping") && !strcmp(t.key, "abc"), "destino: %s", t.url);
    endpoints_reload("[update]\nreleases_repo = o/r\n");
    usage_target_load(&t);
    CHECK(!t.url[0] && usage_send(&t, json, 1000) == 0, "sem relay configurado: nada sai");
    endpoints_reload(NULL);
    usage_target_load(&t);
    CHECK(strstr(t.url, "/ping") != NULL, "embutido: o relay do projeto (%s)", t.url);

    int port = test_http_start();
    CHECK(port > 0, "servidor local na porta %d", port);
    if (port <= 0) return;
    test_http_handler("/ping", us_relay);
    snprintf(t.url, sizeof t.url, "http://127.0.0.1:%d/ping", port);
    snprintf(t.key, sizeof t.key, "us-chave");
    usage_ping_json(uuid, "tlender", "windows", "0.25", "heartbeat", json, sizeof json);
    int hits0 = test_http_hits("/ping");
    CHECK(usage_send(&t, json, 5000) == 204, "ping aceito (204)");
    char headers[2048] = "";
    char* got = test_http_last("/ping", NULL, headers, sizeof headers);
    CHECK(got && !strcmp(got, json) && strstr(headers, "X-Tlender-Key: us-chave") && strstr(headers, "application/json"),
          "o relay recebeu o JSON exato com a chave");
    free(got);
    CHECK(test_http_hits("/ping") == hits0 + 1, "um pedido só");
    snprintf(t.key, sizeof t.key, "errada");
    CHECK(usage_send(&t, json, 5000) == 403, "chave errada: 403 (falha em silêncio)");
    // no server on that port: no answer, quickly, no crash
    UsageTarget off = t;
    snprintf(off.url, sizeof off.url, "http://127.0.0.1:1/ping");
    double t0 = tl_time_seconds();
    CHECK(usage_send(&off, json, 2000) == 0, "sem internet: 0, em silêncio");
    CHECK(tl_time_seconds() - t0 < 10.0, "sem internet: não trava (%.1f s)", tl_time_seconds() - t0);
}

static void test_usage_all(void) {
    char tmp[1100];
    test_temp_folder("tlender_usage", tmp, sizeof tmp);
    test_usage_uuid(tmp);
    test_usage_consent();
    test_usage_schedule();
    test_usage_send();
    test_http_stop();
    endpoints_reload(NULL);
    test_remove_tree(tmp);
}
