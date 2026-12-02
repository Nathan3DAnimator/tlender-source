// The project's health report (health.h).
#include "health.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

void health_init(HealthReport* r, const char* version, const char* date, const char* machine) {
    memset(r, 0, sizeof *r);
    snprintf(r->version, sizeof r->version, "%s", version ? version : "");
    snprintf(r->date, sizeof r->date, "%s", date ? date : "");
    snprintf(r->machine, sizeof r->machine, "%s", machine ? machine : "");
}

static bool id_ok(const char* id) {
    if (!id || !id[0]) return false;
    for (const char* p = id; *p; p++)
        if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') return false;
    return true;
}

bool health_add(HealthReport* r, const char* id, const char* label, const char* unit, bool higher_better, double limit, double value) {
    if (r->count >= HEALTH_METRICS_MAX || !id_ok(id) || !id_ok(unit) || health_find(r, id)) return false;
    HealthMetric* m = &r->m[r->count++];
    snprintf(m->id, sizeof m->id, "%s", id);
    snprintf(m->label, sizeof m->label, "%s", label ? label : id);
    for (char* p = m->label; *p; p++)
        if (*p == '\n' || *p == '\r') *p = ' ';
    snprintf(m->unit, sizeof m->unit, "%s", unit);
    m->higher_better = higher_better;
    m->limit = limit < 0 ? 0 : limit;
    m->value = value;
    return true;
}

const HealthMetric* health_find(const HealthReport* r, const char* id) {
    for (int i = 0; i < r->count; i++)
        if (strcmp(r->m[i].id, id) == 0) return &r->m[i];
    return NULL;
}

bool health_write(const HealthReport* r, const char* path) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "tlender-health 1\nversion %s\ndate %s\nmachine %s\n", r->version, r->date, r->machine);
    for (int i = 0; i < r->count; i++) {
        const HealthMetric* m = &r->m[i];
        fprintf(f, "metric %s %s %s %.4g %.6g %s\n", m->id, m->unit, m->higher_better ? "higher" : "lower", m->limit, m->value, m->label);
    }
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}

static void rest_of_line(const char* p, char* out, size_t cap) {
    while (*p == ' ') p++;
    size_t n = strcspn(p, "\r\n");
    if (n >= cap) n = cap - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

bool health_read(HealthReport* r, const char* path, char* err, size_t cap) {
    memset(r, 0, sizeof *r);
    if (err && cap) err[0] = '\0';
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        if (err) snprintf(err, cap, "não foi possível abrir %s", path);
        return false;
    }
    char line[512];
    bool header = false;
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        n++;
        if (n == 1) {
            int ver = 0;
            header = sscanf(line, "tlender-health %d", &ver) == 1 && ver == 1;
            if (!header) break;
        } else if (!strncmp(line, "version ", 8)) rest_of_line(line + 8, r->version, sizeof r->version);
        else if (!strncmp(line, "date ", 5)) rest_of_line(line + 5, r->date, sizeof r->date);
        else if (!strncmp(line, "machine ", 8)) rest_of_line(line + 8, r->machine, sizeof r->machine);
        else if (!strncmp(line, "metric ", 7)) {
            char id[48], unit[12], dir[12];
            double limit, value;
            int used = 0;
            if (sscanf(line + 7, "%47s %11s %11s %lf %lf%n", id, unit, dir, &limit, &value, &used) != 5 ||
                (strcmp(dir, "higher") && strcmp(dir, "lower"))) {
                if (err) snprintf(err, cap, "%s: linha %d não é uma medida", path, n);
                fclose(f);
                return false;
            }
            char label[96];
            rest_of_line(line + 7 + used, label, sizeof label);
            health_add(r, id, label[0] ? label : id, unit, !strcmp(dir, "higher"), limit, value);
        }
    }
    fclose(f);
    if (!header && err) snprintf(err, cap, "%s não é um relatório de saúde do Tlender", path);
    return header;
}

int health_compare(const HealthReport* before, const HealthReport* now, HealthChange* out, int cap, int* regressions, bool* comparable) {
    int n = 0, bad = 0;
    bool same = strcmp(before->machine, now->machine) == 0;
    if (comparable) *comparable = same;
    for (int i = 0; same && i < now->count; i++) {
        const HealthMetric* m = &now->m[i];
        const HealthMetric* b = health_find(before, m->id);
        if (!b || b->value <= 0.0 || m->value < 0.0) continue; // a new measure, or one that could not be taken
        // how much worse, as a fraction of the value before: a time that grew, a rate that fell
        double worse = m->higher_better ? (b->value - m->value) / b->value : (m->value - b->value) / b->value;
        bool reg = worse > m->limit;
        bad += reg ? 1 : 0;
        if (n < cap) out[n] = (HealthChange){ m, b->value, worse, reg };
        n++;
    }
    if (regressions) *regressions = bad;
    return n < cap ? n : cap;
}

size_t health_markdown(const HealthReport* now, const HealthReport* before, char* out, size_t cap) {
    size_t n = 0;
#define ADD(...) (n += (size_t)snprintf(out + (n < cap ? n : cap - 1), n < cap ? cap - n : 1, __VA_ARGS__))
    if (!cap) return 0;
    out[0] = '\0';
    ADD("## Tlender %s (%s)\n\nMáquina: %s\n\n", now->version, now->date, now->machine);
    HealthChange ch[HEALTH_METRICS_MAX];
    int regs = 0, nc = 0;
    bool comparable = false;
    if (before) nc = health_compare(before, now, ch, HEALTH_METRICS_MAX, &regs, &comparable);
    if (before && comparable) ADD("| Medida | Valor | Antes (%s) | Mudança | Limite | |\n|---|---|---|---|---|---|\n", before->version);
    else ADD("| Medida | Valor |\n|---|---|\n");
    for (int i = 0; i < now->count; i++) {
        const HealthMetric* m = &now->m[i];
        const HealthChange* c = NULL;
        for (int k = 0; k < nc && !c; k++)
            if (ch[k].now == m) c = &ch[k];
        if (before && comparable) {
            if (c)
                ADD("| %s | %.4g %s | %.4g %s | %+.1f %% (%s) | %.0f %% | %s |\n", m->label, m->value, m->unit, c->before, m->unit,
                    (m->higher_better ? -c->worse : c->worse) * 100.0, c->worse > 0.005 ? "pior" : c->worse < -0.005 ? "melhor" : "igual",
                    m->limit * 100.0, c->regression ? "**PIOROU ALÉM DO LIMITE**" : "");
            else ADD("| %s | %.4g %s | (nova) | | %.0f %% | |\n", m->label, m->value, m->unit, m->limit * 100.0);
        } else ADD("| %s | %.4g %s |\n", m->label, m->value, m->unit);
    }
    if (before && !comparable) ADD("\nO relatório anterior (%s) é de outra máquina: os números não foram comparados.\n", before->version);
    else if (before) ADD("\n%d medida(s) pioraram além do limite.\n", regs);
#undef ADD
    return n < cap ? n : cap - 1;
}

static int cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

double health_median(double* v, int n) {
    if (n <= 0) return 0.0;
    qsort(v, (size_t)n, sizeof *v, cmp_double);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}
