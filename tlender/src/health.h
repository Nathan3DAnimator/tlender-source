// The project's health report (plan item P9): a few measures of each version (opening time, evaluation, render time,
// memory) written to a small text file, compared with the report of the version before on the same machine. A measure
// that got worse by more than its limit is a regression: `tlender_tests health` then fails. Pure (no ImGui, no
// measuring here: tests/test_health.c measures).
//
// The file (one per version, in tlender/saude/):
//   tlender-health 1
//   version 0.23_b
//   date 2026-11-11 15:02
//   machine <processor> | 16 threads
//   metric <id> <unit> <lower|higher> <limit> <value> <label, the rest of the line>
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define HEALTH_METRICS_MAX 48

typedef struct HealthMetric {
    char id[48];        // stable: what the comparison matches
    char label[96];     // for people (Portuguese, as the notes)
    char unit[12];      // "ms", "MB", "qps"
    bool higher_better; // frames per second; false for times and memory
    double limit;       // how much worse it may get before it is a regression (0.30 = 30 %)
    double value;
} HealthMetric;

typedef struct HealthReport {
    char version[32];
    char date[24];      // "2026-11-11 15:02"
    char machine[200];  // reports of different machines are not compared
    HealthMetric m[HEALTH_METRICS_MAX];
    int count;
} HealthReport;

void health_init(HealthReport* r, const char* version, const char* date, const char* machine);
bool health_add(HealthReport* r, const char* id, const char* label, const char* unit, bool higher_better, double limit, double value);
const HealthMetric* health_find(const HealthReport* r, const char* id);
bool health_write(const HealthReport* r, const char* path);
bool health_read(HealthReport* r, const char* path, char* err, size_t cap);

typedef struct HealthChange {
    const HealthMetric* now;
    double before;
    double worse;      // fraction it got worse by (negative: better)
    bool regression;   // worse than the measure's limit
} HealthChange;
// The measures both reports have, in the order of `now`. Returns how many; *regressions how many passed their limit.
// Reports of different machines give 0 (and *comparable false): their numbers say nothing about each other.
int health_compare(const HealthReport* before, const HealthReport* now, HealthChange* out, int cap, int* regressions, bool* comparable);
// A Markdown table of the report, with the change against `before` when given (NULL: alone).
size_t health_markdown(const HealthReport* now, const HealthReport* before, char* out, size_t cap);
// The median of n values (the array is sorted in place). 0 when n is 0.
double health_median(double* v, int n);
