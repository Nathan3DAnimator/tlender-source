// Preferences > AI > Mocap (plan RG3, notas-dev/mocap-motor-embutido.md): the RGB MoCap installation the mocap engine
// uses (mocap_engine.h), found by itself when the preference is empty; the engine folder and its state; the model manager
// (RGB MoCap's Model Manager: the files of mocap/models.py grouped by motion model, ready or not, "Download" through its
// worker's `download` stage, "Import file..." through `import_model`); and "Install engine" for who has no RGB MoCap (its
// install.cmd, run from the code inside Tlender copied into a chosen folder, which becomes the source).
//
// No ImGui here (ui_mocap_manager.c draws it): the tests drive the same calls. One background thread for the slow part
// (mount + check + --info, seconds) and at most one job (a process) at a time, pumped by mocap_manager_poll each frame.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "io_json.h"
#include "mocap_engine.h"

// --- The installation ----------------------------------------------------------------------------------------------------
// The first RGB MoCap installation (mocap_engine_is_install) among: hint (the old flowhmr_dir, may be NULL), and
// <drive>:\toyxyz_RGBMocap, <drive>:\Mocap\toyxyz_RGBMocap (and the same with RGBMocap) of every fixed drive, from C:.
// TLENDER_MOCAP_SEARCH (tests): only that folder list (';' between them) instead of the usual ones.
bool mocap_manager_find_source(const char* hint, char* out, size_t cap);
// Free bytes on the drive of path (the nearest existing folder); -1 when unknown.
int64_t mocap_manager_free_bytes(const char* path);
// What RGB MoCap's installer asks free for a fresh install (installer/runtime-lock.json: fresh_free_bytes_required,
// ~32 GiB), read from the code inside Tlender; 0 when unknown.
int64_t mocap_manager_install_bytes(void);
// The suggested install folder: <the fixed drive with the most free space>:\Mocap\toyxyz_RGBMocap.
void mocap_manager_default_install_dir(char* out, size_t cap);

// --- The model catalog (from mocap_engine_info) --------------------------------------------------------------------------
typedef struct MocapCatModel {
    char key[48], name[128], relative[256];
    char url[512], page[512]; // the project page; the file's download page (manual_download_page)
    char sha256[72];          // the pinned SHA-256 ("" when RGB MoCap pins none)
    char* instructions;       // MANUAL_INSTRUCTIONS (malloc'd, "" when none)
    char stages[256];         // the stages that use it ("track, people")
    bool ready, manual, downloadable, importable;
    double bytes, minimum_bytes; // size on disk (0 when missing); the size it must reach
} MocapCatModel;

#define MOCAP_CAT_GROUP_MODELS 64
#define MOCAP_CAT_GROUPS 12
typedef struct MocapCatGroup {
    char key[24], label[64];   // "exmr", "ExMR"; "" key: the files no motion model lists ("Outros")
    int models[MOCAP_CAT_GROUP_MODELS]; // indices into MocapCatalog.models
    int count, ready;
    double bytes_ready, bytes_missing; // on disk; what is missing at least (minimum_bytes)
    bool runtime;              // its Python runtime is installed (runtime_mamma, runtime_prompthmr, runtime_gemx...)
} MocapCatGroup;

typedef struct MocapCatalog {
    MocapCatModel* models;
    int model_count;
    MocapCatGroup groups[MOCAP_CAT_GROUPS];
    int group_count;
    int ready;
} MocapCatalog;

// Builds the catalog from `--info`'s JSON: groups in the order ExMR, FlowHMR, GVHMR, MAMMA, PromptHMR, GEM-X, PEAR
// (then any other), each with the files its stages use ("workflows" of the info, RGB MoCap's workflow_catalog; without
// it: the tool's stages through stage_requirements). False when the JSON has no model list.
bool mocap_catalog_build(const JsonValue* info, MocapCatalog* c);
void mocap_catalog_free(MocapCatalog* c);
int mocap_catalog_find(const MocapCatalog* c, const char* key); // -1 when missing

// --- The manager ---------------------------------------------------------------------------------------------------------
typedef enum MocapJobKind { MJOB_NONE = 0, MJOB_DOWNLOAD, MJOB_IMPORT, MJOB_INSTALL } MocapJobKind;

// What a refresh found (written by its thread into MocapManager.next, shown from MocapManager.now)
typedef struct MocapRefresh {
    bool mounted;          // the home is mounted and up to date
    bool opened, checked;  // mocap_engine_open / mocap_engine_check succeeded
    char open_err[512], check_err[512], info_err[512];
    double seconds;
    MocapEngine engine;
    MocapCatalog cat;
} MocapRefresh;

typedef struct MocapManager {
    // the folders of the last refresh
    char source[1024], home[1024];
    // background refresh (mount if needed + check + --info)
    struct TlThread* thread;
    volatile int32_t busy; // 1 while the thread runs
    bool mount;            // this refresh may mount (otherwise only an already mounted home is read)
    bool refreshed;        // a refresh ended: `now` holds it
    MocapRefresh now, next;
    // one job
    MocapJobKind job_kind;
    struct MocapJob* job;
    char job_key[48], job_label[192];
    double job_current, job_total, job_t0;
    char job_message[512];
    char job_error[512];   // the job's "failed"/"blocked"/"error" message
    bool job_success;      // the job said it ended well ("downloaded", the installer's "complete")
    // the last job's end
    MocapJobKind last_kind;
    bool last_ok, last_cancelled;
    char last_key[48], last_message[768];
    char log[16384];       // the job's console (install: the installer's lines)
    bool cancel_requested;
} MocapManager;

// Starts a refresh of source/home ("" home: the default). mount: mount or update the home when needed; otherwise a home
// never mounted is only reported as such. False while one runs.
bool mocap_manager_refresh(MocapManager* m, const char* source, const char* home, bool mount);
// Each frame: ends the refresh (swaps the catalog), reads the job's output; true when something ended (refresh or job).
bool mocap_manager_poll(MocapManager* m);
bool mocap_manager_refreshing(const MocapManager* m);
bool mocap_manager_job_running(const MocapManager* m);
// Downloads one file of the catalog (`download --model key`), into the home's models/ (a junction to the source's:
// shared with RGB MoCap's own app). False with the reason.
bool mocap_manager_download(MocapManager* m, const char* key, char* err, size_t cap);
// Imports a file downloaded by hand (`import_model --model key --video file`: RGB MoCap checks it and registers it).
bool mocap_manager_import(MocapManager* m, const char* key, const char* file, char* err, size_t cap);
// Installs RGB MoCap into dest: copies the code inside Tlender there and runs its installer (tools/git_bootstrap.ps1:
// uv, private CPython, the pinned runtimes, FFmpeg, Blender 4.5, ~32 GiB free). dest then is an installation (source).
bool mocap_manager_install(MocapManager* m, const char* dest, char* err, size_t cap);
void mocap_manager_cancel(MocapManager* m);
// Waits for the refresh thread, kills the job, frees the catalogs.
void mocap_manager_free(MocapManager* m);

// One line of the installer's output: "@@SETUP@@{...}" (RGB MoCap's installer engine) or "Downloading X: a/b MiB"
// (its pinned downloads). Fills message/current/total and returns true when the line says progress.
bool mocap_manager_parse_install_line(const char* line, char* message, size_t cap, double* current, double* total);
