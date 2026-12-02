// The test record (test_log.h): lines appended to a local file. Nothing here opens a socket or calls the upload code.
#include "test_log.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "i18n.h"
#include "platform.h"

static struct {
    bool on;
    char path[1100];
    double (*clock)(void);
    double t0;
    bool task;
    char task_name[96];
    double task_t0;
    int task_commands, task_dead, task_miss, tasks_done;
} g;

static double now(void) { return g.clock ? g.clock() : tl_time_seconds(); }

static void line(const char* text) {
    if (!g.on) return;
    FILE* f = tl_fopen(g.path, "ab");
    if (!f) return;
    fprintf(f, "[%8.1f s] %s\n", now() - g.t0, text);
    fclose(f);
}

bool test_log_start(const char* path) {
    test_log_stop();
    if (!path || !path[0]) return false;
    snprintf(g.path, sizeof g.path, "%s", path);
    FILE* f = tl_fopen(g.path, "ab");
    if (!f) return false;
    char stamp[64] = "";
    time_t t = time(NULL);
    struct tm* lt = localtime(&t);
    if (lt) strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M", lt);
    fprintf(f, "\n=== %s %s ===\n", TR("Registro de teste do Tlender (local, não é enviado):"), stamp);
    fclose(f);
    g.on = true;
    g.t0 = now();
    g.task = false;
    g.tasks_done = 0;
    return true;
}

void test_log_stop(void) {
    if (!g.on) return;
    if (g.task) test_log_task_end();
    line(TR("fim do registro"));
    g.on = false;
    g.path[0] = '\0';
}

bool test_log_on(void) { return g.on; }
const char* test_log_file(void) { return g.on ? g.path : ""; }
void test_log_set_clock(double (*seconds)(void)) { g.clock = seconds; }

void test_log_command(char source, const char* id, const char* label) {
    if (!g.on || !id || !id[0]) return;
    char text[400];
    const char* how = source == 'k' ? TR("tecla") : source == 'c' ? TR("comando") : TR("menu");
    snprintf(text, sizeof text, "%s: %s (%s) [%s]", TR("comando"), id, label ? label : "", how);
    line(text);
    if (g.task) g.task_commands++;
}

void test_log_dead_key(const char* chord) {
    if (!g.on || !chord || !chord[0]) return;
    char text[160];
    snprintf(text, sizeof text, "%s: %s", TR("tecla sem ação"), chord);
    line(text);
    if (g.task) g.task_dead++;
}

void test_log_search_miss(const char* term) {
    if (!g.on || !term || !term[0]) return;
    char text[200];
    snprintf(text, sizeof text, "%s: %s", TR("busca sem resultado"), term);
    line(text);
    if (g.task) g.task_miss++;
}

void test_log_note(const char* text) {
    if (g.on && text && text[0]) line(text);
}

void test_log_task_begin(const char* name) {
    if (!g.on) return;
    if (g.task) test_log_task_end();
    snprintf(g.task_name, sizeof g.task_name, "%s", name && name[0] ? name : "?");
    g.task = true;
    g.task_t0 = now();
    g.task_commands = g.task_dead = g.task_miss = 0;
    char text[200];
    snprintf(text, sizeof text, "%s: %s", TR("tarefa começou"), g.task_name);
    line(text);
}

double test_log_task_end(void) {
    if (!g.on || !g.task) return 0.0;
    double seconds = now() - g.task_t0;
    char text[320];
    snprintf(text, sizeof text, TR("tarefa terminou: %s: %.1f s, %d comando(s), %d tecla(s) sem ação, %d busca(s) sem resultado"), g.task_name, seconds,
             g.task_commands, g.task_dead, g.task_miss);
    line(text);
    g.task = false;
    g.tasks_done++;
    return seconds;
}

bool test_log_task_open(void) { return g.on && g.task; }
int test_log_tasks_done(void) { return g.tasks_done; }

bool test_log_default_path(char* out, size_t cap) {
    char dir[1024];
    if (!tl_config_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/registro_de_teste.txt", dir);
    return true;
}
