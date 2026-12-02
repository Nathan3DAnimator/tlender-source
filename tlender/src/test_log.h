// The test record (plan item MI50): optional and local. Off by default; when on, what the tester does is written
// as plain lines to a file on this machine: the commands run (and how: menu, key, command line), the keys pressed
// that did nothing, the searches that found nothing, and the time each task took (the tester says when a task
// begins and ends). The file is only ever written to disk: nothing here sends anything anywhere, and no report of
// the program includes it. Pure (no ImGui).
#pragma once
#include <stdbool.h>
#include <stddef.h>

// Turns the record on (appending to path) or off (path NULL or ""). Turning it on writes a header line.
bool test_log_start(const char* path);
void test_log_stop(void);
bool test_log_on(void);
const char* test_log_file(void); // "" when off
// The clock the lines are stamped with, in seconds (the program's; a test gives its own). NULL: back to the default.
void test_log_set_clock(double (*seconds)(void));

void test_log_command(char source, const char* id, const char* label); // 'm' menu or button, 'k' key, 'c' command line
void test_log_dead_key(const char* chord);                              // a key that ran nothing
void test_log_search_miss(const char* term);                            // a search that found nothing
void test_log_note(const char* text);
// A task: from begin to end, with what happened inside (commands, dead keys, missed searches). end returns its
// seconds (0 when none was open). Beginning one with another open ends that one first.
void test_log_task_begin(const char* name);
double test_log_task_end(void);
bool test_log_task_open(void);
int test_log_tasks_done(void);
// <settings>/registro_de_teste.txt
bool test_log_default_path(char* out, size_t cap);
