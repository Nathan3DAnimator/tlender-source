// The program's own services in the app (app_update.h): state, update check and install, uploads.
#include "app_update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "crashlog.h"
#include "endpoints.h"
#include "i18n.h"
#include "platform.h"
#include "platform_files.h"
#include "setup_wizard.h"
#include "tasks.h"
#include "usage.h"

static AppState g_state;
static char g_state_path[1100];

AppState* app_state(void) { return &g_state; }

void app_state_changed(void) {
    if (g_state_path[0]) appstate_save(&g_state, g_state_path);
}

void app_recent_add(const char* path) {
    appstate_recent_add(&g_state, path);
    app_state_changed();
}

// --- Update ------------------------------------------------------------------------------------------------------------

static struct {
    volatile int32_t status; // UpdateStatus
    UpdateInfo info;
    char message[300];
    bool manual, dialog_wanted;
    volatile int32_t progress_milli; // download 0..1000, -1 unknown
    volatile int32_t total_kb;       // what this download really fetches (only the changed files on a delta), 0 unknown
    volatile int32_t cancel;
    TlThread* thread;
    int task;
    UpdateStage stage;
    char url[512], pattern[160], pubkey[200], page[512], work[1100];
    bool install_on_exit;
    bool beta; // the channel of the check (g_state.update_beta copied for the thread)
    bool none_saved; // this check's "up to date" went into app_state (update_none_at)
} U;

UpdateStatus app_update_status(void) { return (UpdateStatus)tl_atomic_load(&U.status); }
const UpdateInfo* app_update_info(void) { return &U.info; }
const char* app_update_message(void) { return U.message; }
float app_update_progress(void) {
    int32_t p = tl_atomic_load(&U.progress_milli);
    return p < 0 ? -1.0f : p / 1000.0f;
}
double app_update_download_mb(void) { return tl_atomic_load(&U.total_kb) / 1024.0; }
bool app_update_configured(void) { return U.url[0] != 0; }
bool app_update_can_install(void) { return U.pubkey[0] != 0; }
bool app_update_dialog_wanted(void) { return U.dialog_wanted; }
void app_update_dialog_done(void) { U.dialog_wanted = false; }

static void join(void) {
    if (U.thread) {
        tl_thread_join(U.thread);
        U.thread = NULL;
    }
}

static int check_thread(void* arg) {
    (void)arg;
    UpdateInfo u;
    char err[300] = "";
    bool beta = U.beta; // the channel when the check started
    if (update_fetch_channel(U.url, U.pattern, beta, &u, err, sizeof err)) {
        update_info_free(&U.info);
        U.info = u;
        bool offer = update_is_offer_channel(&u, TLENDER_VERSION, beta);
        printf("[Tlender] verificação de atualização: última %s (%s), esta %s%s\n", u.version, u.asset_name[0] ? u.asset_name : "sem pacote",
               TLENDER_VERSION, offer ? ": oferecida" : "");
        tl_atomic_store(&U.status, offer ? UPD_AVAILABLE : UPD_NONE);
    } else {
        tl_log(TL_LOG_WARN, "verificação de atualização falhou: %s", err);
        snprintf(U.message, sizeof U.message, "%s", err);
        tl_atomic_store(&U.status, UPD_ERROR);
    }
    return 0;
}

void app_update_check(App* app, bool manual) {
    (void)app;
    UpdateStatus s = app_update_status();
    if (s == UPD_CHECKING || s == UPD_DOWNLOADING || s == UPD_READY) return;
    join();
    U.manual = manual;
    U.message[0] = 0;
    if (!U.url[0]) {
        snprintf(U.message, sizeof U.message, "%s", TR("A atualização automática ainda não foi configurada nesta build."));
        tl_atomic_store(&U.status, UPD_ERROR);
        if (manual) U.dialog_wanted = true;
        return;
    }
    tl_atomic_store(&U.status, UPD_CHECKING);
    U.none_saved = false;
    U.beta = g_state.update_beta;
    U.thread = tl_thread_start(check_thread, NULL);
    if (manual) U.dialog_wanted = true;
}

static bool download_progress(void* user, uint64_t done, uint64_t total) {
    (void)user;
    uint64_t t = total ? total : U.info.asset_size;
    tl_atomic_store(&U.progress_milli, t ? (int32_t)(done * 1000 / t) : -1);
    tl_atomic_store(&U.total_kb, (int32_t)((t + 1023) / 1024));
    if (U.task) task_set_progress(U.task, t ? (float)done / (float)t : -1.0f);
    return !tl_atomic_load(&U.cancel) && !(U.task && task_cancel_requested(U.task));
}

static int download_thread(void* arg) {
    (void)arg;
    char err[300] = "";
    char inst[1100] = ""; // the installation: only its changed files are downloaded when the release lists them
    update_exe_dir(inst, sizeof inst);
    if (update_download_and_stage_ex(&U.info, U.pubkey, U.work, inst, download_progress, NULL, &U.stage, err, sizeof err)) {
        tl_log(TL_LOG_INFO, "atualização %s: %s, %d arquivo(s), %.1f MB", U.stage.version,
               U.stage.delta ? "só os arquivos mudados" : "pacote inteiro", U.stage.files, U.stage.downloaded / 1048576.0);
        tl_atomic_store(&U.status, UPD_READY);
    } else {
        snprintf(U.message, sizeof U.message, "%s", err);
        tl_atomic_store(&U.status, UPD_FAILED);
    }
    return 0;
}

void app_update_download(App* app) {
    (void)app;
    if (app_update_status() != UPD_AVAILABLE && app_update_status() != UPD_FAILED) return;
    if (!U.pubkey[0] || !U.info.asset_url[0]) { // no way to check the package here: the release page
        app_update_open_page();
        return;
    }
    join();
    tl_atomic_store(&U.cancel, 0);
    tl_atomic_store(&U.progress_milli, 0);
    tl_atomic_store(&U.total_kb, 0);
    tl_atomic_store(&U.status, UPD_DOWNLOADING);
    U.task = task_begin(N_("Baixando a atualização"), TASK_CANCELLABLE);
    task_set_detail(U.task, U.info.version);
    tl_log(TL_LOG_INFO, "baixando a atualização %s", U.info.version);
    U.thread = tl_thread_start(download_thread, NULL);
}

void app_update_cancel(void) { tl_atomic_store(&U.cancel, 1); }

void app_update_restart(App* app) {
    if (app_update_status() != UPD_READY) return;
#ifdef __ANDROID__
    // Tlender Mobile: the system's installer opens over the app now (it closes the app when it installs); asking again
    // works after the "install unknown apps" permission was given
    char err[300] = "";
    if (!update_launch_installer(U.work, &U.stage, "", "", err, sizeof err)) {
        snprintf(U.message, sizeof U.message, "%s", err);
        tl_atomic_store(&U.status, UPD_FAILED);
    }
    (void)app;
    return;
#endif
    U.install_on_exit = true;
    app_request(app, PENDING_QUIT); // "save changes?" first; the installer starts on the way out
}

void app_update_open_page(void) {
    update_open_url(U.info.page_url[0] ? U.info.page_url : U.page);
}

// --- Uploads -----------------------------------------------------------------------------------------------------------

static struct {
    UploadTarget target;
    char outbox[1100], drafts[1100], rejected[1100];
    TlThread* thread;
    volatile int32_t running, pending;
    char last[400];
    double next_try;
} Q;

bool app_upload_enabled(void) { return upload_target_enabled(&Q.target); }
int app_upload_pending(void) { return tl_atomic_load(&Q.pending); }
const char* app_upload_last(void) { return Q.last; }

static int flush_thread(void* arg) {
    (void)arg;
    UploadResult r;
    upload_flush(Q.outbox, Q.rejected, &Q.target, &r);
    if (r.rejected) {
        snprintf(Q.last, sizeof Q.last, TR("O servidor recusou o envio (%s): ele não será enviado de novo"), r.last_error);
    } else if (r.sent) {
        if (r.last_id[0]) snprintf(Q.last, sizeof Q.last, TR("Enviado aos desenvolvedores (%s)"), r.last_id);
        else snprintf(Q.last, sizeof Q.last, TR("%d item(ns) enviado(s)"), r.sent);
    } else if (r.retry) {
        snprintf(Q.last, sizeof Q.last, TR("Não foi possível enviar agora (%s): fica na fila para a próxima vez"), r.last_error);
    }
    tl_log(TL_LOG_INFO, "fila de envio: %d enviado(s), %d para tentar de novo, %d recusado(s)", r.sent, r.retry, r.rejected);
    tl_atomic_store(&Q.pending, upload_outbox_count(Q.outbox));
    tl_atomic_store(&Q.running, 0);
    return 0;
}

static void kick_flush(void) {
    if (!Q.outbox[0] || !upload_target_enabled(&Q.target) || tl_atomic_load(&Q.running)) return;
    if (!upload_outbox_count(Q.outbox)) return;
    if (Q.thread) tl_thread_join(Q.thread);
    tl_atomic_store(&Q.running, 1);
    Q.thread = tl_thread_start(flush_thread, NULL);
    Q.next_try = tl_time_seconds() + 600.0; // what failed is tried again in 10 minutes
}

static bool not_configured(char* msg, size_t cap) {
    if (upload_target_enabled(&Q.target)) return false;
    snprintf(msg, cap, "%s", TR("O envio ao GitHub ainda não foi configurado nesta build: o relatório ficou só na pasta local."));
    return true;
}

bool app_upload_prepare(App* app, const UploadItem* item, char* draft, size_t draft_cap, char* msg, size_t cap) {
    (void)app;
    if (not_configured(msg, cap)) return false;
    char err[300] = "";
    if (!upload_enqueue(Q.drafts, item, draft, draft_cap, err, sizeof err)) {
        snprintf(msg, cap, TR("Não foi possível preparar o envio: %s"), err);
        return false;
    }
    return true;
}

bool app_upload_confirm(App* app, const char* draft, char* msg, size_t cap) {
    (void)app;
    char dir[1200];
    if (!upload_commit_draft(draft, Q.outbox, dir, sizeof dir)) {
        snprintf(msg, cap, TR("Não foi possível preparar o envio: %s"), draft);
        return false;
    }
    tl_log_action("enviar %s", dir);
    tl_atomic_store(&Q.pending, upload_outbox_count(Q.outbox));
    kick_flush();
    snprintf(msg, cap, "%s", TR("Enviando em segundo plano. Sem internet, ele fica na fila e vai na próxima vez."));
    return true;
}

void app_upload_discard(const char* draft) {
    if (draft && draft[0] && Q.drafts[0] && !strncmp(draft, Q.drafts, strlen(Q.drafts))) tl_remove_tree(draft);
}

bool app_upload_send(App* app, const UploadItem* item, char* msg, size_t cap) {
    (void)app;
    if (not_configured(msg, cap)) return false;
    char dir[1200], err[300] = "";
    if (!upload_enqueue(Q.outbox, item, dir, sizeof dir, err, sizeof err)) {
        snprintf(msg, cap, TR("Não foi possível preparar o envio: %s"), err);
        return false;
    }
    tl_log_action("enviar %s", upload_kind_id(item->kind));
    tl_atomic_store(&Q.pending, upload_outbox_count(Q.outbox));
    kick_flush();
    snprintf(msg, cap, "%s", TR("Enviando em segundo plano. Sem internet, ele fica na fila e vai na próxima vez."));
    return true;
}

// --- Anonymous usage (usage.h) ---------------------------------------------------------------------------------------

static struct {
    UsageTarget target;
    UsageSchedule sched;
    TlThread* thread;
    volatile int32_t running, sent;
    char json[400];
    bool off; // TLENDER_NO_USAGE_PING / TLENDER_NO_UPDATE_CHECK
} P;

static int usage_thread(void* arg) {
    (void)arg;
    int status = usage_send(&P.target, P.json, 15000);
    if (status >= 200 && status < 300) tl_atomic_add(&P.sent, 1);
    else tl_log(TL_LOG_INFO, "estatística de uso não enviada (%d)", status); // silent: only the log
    tl_atomic_store(&P.running, 0);
    return 0;
}

static void usage_tick(void) {
    if (P.off || !P.target.url[0]) return;
    bool allowed = g_state.usage_consent == USAGE_ALLOWED && usage_uuid_valid(g_state.usage_uuid);
    const char* ev = usage_due(&P.sched, tl_time_seconds(), allowed, tl_atomic_load(&P.running) != 0);
    if (!ev || !usage_ping_json(g_state.usage_uuid, usage_product(), usage_platform(), TLENDER_VERSION, ev, P.json,
                                sizeof P.json))
        return;
    if (P.thread) tl_thread_join(P.thread); // finished (running is 0)
    tl_atomic_store(&P.running, 1);
    P.thread = tl_thread_start(usage_thread, NULL);
    if (!P.thread) tl_atomic_store(&P.running, 0);
}

void app_usage_set_consent(int consent) {
    if (consent < USAGE_UNASKED || consent > USAGE_DECLINED) return;
    g_state.usage_consent = consent;
    if (usage_uuid_ensure(g_state.usage_uuid, sizeof g_state.usage_uuid)) tl_log(TL_LOG_INFO, "uuid de uso criado");
    tl_log_action(consent == USAGE_ALLOWED ? "estatísticas de uso: permitir" : "estatísticas de uso: agora não");
    app_state_changed();
}

bool app_usage_window_due(void) { return usage_should_ask(g_state.usage_consent, P.off); }
int app_usage_pings_sent(void) { return tl_atomic_load(&P.sent); }

// --- Lifetime ----------------------------------------------------------------------------------------------------------

void app_update_init(App* app) {
    (void)app;
    appstate_default(&g_state);
    if (appstate_path(g_state_path, sizeof g_state_path)) appstate_load(&g_state, g_state_path);
    // the configuration, read here once: the threads get copies
    update_endpoint_urls(endpoints_get("update", "releases_repo"), endpoints_get("update", "latest_url"), U.url, sizeof U.url,
                         U.page, sizeof U.page);
    const char* latest = endpoints_get("update", "latest_url");
    if (!(latest && latest[0])) { // the relay first (GitHub's 60 requests an hour per address do not count there)
        char relay[sizeof U.url];
        update_relay_url(endpoints_get("update", "releases_relay"), endpoints_get("update", "releases_repo"), relay, sizeof relay);
        if (relay[0]) snprintf(U.url, sizeof U.url, "%s", relay);
    }
    snprintf(U.pattern, sizeof U.pattern, "%s", endpoints_get("update", "asset"));
    snprintf(U.pubkey, sizeof U.pubkey, "%s", endpoints_get("update", "pubkey"));
    update_work_dir(U.work, sizeof U.work);
    // TLENDER_VERIFY_TEST=<package>: checks <package>.sig with this build's key, as the updater does, into the log (the
    // Mobile beta: "--es tlender_verify_test <path>"; the check the 0.03 always failed)
    const char* vt = getenv("TLENDER_VERIFY_TEST");
    if (vt && vt[0]) {
        char sig_path[1200], sig[512] = { 0 }, err[300] = { 0 };
        snprintf(sig_path, sizeof sig_path, "%s.sig", vt);
        FILE* f = tl_fopen(sig_path, "rb");
        if (f) {
            size_t n = fread(sig, 1, sizeof sig - 1, f);
            sig[n] = 0;
            fclose(f);
        }
        double t0 = tl_time_seconds();
        bool good = sig[0] && update_verify_file(vt, sig, U.pubkey, err, sizeof err);
        printf("[Tlender] teste da assinatura: %s %s (%.0f ms) %s\n", vt, good ? "CONFERE" : "NÃO CONFERE",
               (tl_time_seconds() - t0) * 1000, sig[0] ? err : "sem o .sig");
        fflush(stdout);
    }
    upload_target_load(&Q.target);
    upload_dir("outbox", Q.outbox, sizeof Q.outbox);
    upload_dir("outbox_rejected", Q.rejected, sizeof Q.rejected);
    if (upload_dir("outbox_draft", Q.drafts, sizeof Q.drafts)) { // drafts of a run that closed while asking: gone
        tl_remove_tree(Q.drafts);
        tl_make_dirs(Q.drafts);
    }
    tl_atomic_store(&Q.pending, upload_outbox_count(Q.outbox));
    // what the installer of the last update left
    bool ok = false;
    char text[300];
    if (U.work[0] && update_take_result(U.work, &ok, text, sizeof text)) {
        if (ok) snprintf(Q.last, sizeof Q.last, TR("Tlender atualizado para a versão %s."), text);
        else snprintf(Q.last, sizeof Q.last, TR("A atualização não foi instalada: %s"), text);
        tl_log(ok ? TL_LOG_INFO : TL_LOG_WARN, "atualização: %s %s", ok ? "instalada" : "falhou:", text);
    }
    // The quick setup (setup_wizard.h) opens by itself only on a fresh install; who already used Tlender never sees it
    // unasked (Help > Quick Setup has it). Not in the in-app test mode.
    if (!g_state.setup_done) {
        const char* smoke = getenv("TLENDER_SMOKE");
        if (setup_first_run(g_state.last_version, false)) {
            if (!(smoke && smoke[0])) ui_setup_open(app);
        } else {
            g_state.setup_done = true;
            app_state_changed();
        }
    }
    if (strcmp(g_state.last_version, TLENDER_VERSION) != 0) {
        snprintf(g_state.last_version, sizeof g_state.last_version, "%s", TLENDER_VERSION);
        app_state_changed();
    }
    // TLENDER_NO_UPDATE_CHECK=1: no network at start (the UI tests); the smokes never ask (they open the program dozens of
    // times: that used up GitHub's 60 requests an hour of the whole internet connection on 20/11/2026). After a check that
    // found nothing new, the next start asks again only an hour later (same channel); one that found an update asks at
    // every start, and the manual check always asks.
    const char* no = getenv("TLENDER_NO_UPDATE_CHECK");
    const char* smoke_run = getenv("TLENDER_SMOKE");
    long long since = (long long)tl_unix_time() - g_state.update_none_at;
    bool recent = g_state.update_none_at > 0 && since >= 0 && since < 3600 && g_state.update_none_beta == g_state.update_beta;
    if (app && app->safe_start) recent = false; // the last start closed: an update may be the fix
    if (g_state.update_check && U.url[0] && !(no && no[0] == '1') && !(smoke_run && smoke_run[0]) && !recent)
        app_update_check(app, false);
    kick_flush(); // what is waiting from earlier runs
    // the installation's random UUID, made once (sent only when the user allows)
    if (usage_uuid_ensure(g_state.usage_uuid, sizeof g_state.usage_uuid)) app_state_changed();
    usage_target_load(&P.target);
    P.off = usage_disabled_by_env();
}

void app_update_tick(App* app) {
    // a check that found nothing new: remembered, so the next start within the hour does not ask again
    if (tl_atomic_load(&U.status) == UPD_NONE && !U.none_saved) {
        U.none_saved = true;
        g_state.update_none_at = (long long)tl_unix_time();
        g_state.update_none_beta = U.beta;
        app_state_changed();
    }
    (void)app;
    UpdateStatus s = app_update_status();
    if (s == UPD_AVAILABLE && !U.manual && !U.dialog_wanted) { // found at start: asked once per version
        if (strcmp(g_state.update_skip, U.info.version) != 0) U.dialog_wanted = true;
        U.manual = true; // only once
    }
    if (U.task && s != UPD_DOWNLOADING) {
        task_end(U.task);
        U.task = 0;
        if (s == UPD_READY) {
            app_set_status(app, TR("Atualização %s pronta: instala ao fechar o Tlender"), U.stage.version);
            U.dialog_wanted = true;
        } else if (s == UPD_FAILED) {
            U.dialog_wanted = true;
        }
    }
    if (!tl_atomic_load(&Q.running) && Q.next_try > 0.0 && tl_time_seconds() > Q.next_try && app_upload_pending() > 0)
        kick_flush();
    usage_tick();
}

void app_update_on_exit(App* app) {
    (void)app;
    app_state_changed();
    if (!U.install_on_exit || app_update_status() != UPD_READY) return;
    char dir[1100], err[300] = "";
    if (!update_exe_dir(dir, sizeof dir) || !update_launch_installer(U.work, &U.stage, dir, "tlender.exe", err, sizeof err))
        tl_log(TL_LOG_ERROR, "o instalador da atualização não iniciou: %s", err);
    else
        tl_log(TL_LOG_INFO, "instalador da atualização %s iniciado", U.stage.version);
}

void app_update_shutdown(void) {
    // A check or an upload waiting on the network is not waited for (up to its timeout): the process ends under it, and
    // the outbox keeps whatever was not sent. A download stops at the cancel.
    tl_atomic_store(&U.cancel, 1);
    UpdateStatus s = app_update_status();
    if (s != UPD_CHECKING) {
        join();
        update_info_free(&U.info);
    }
    if (P.thread && !tl_atomic_load(&P.running)) { // a ping in flight is not waited for (the process ends under it)
        tl_thread_join(P.thread);
        P.thread = NULL;
    }
    if (Q.thread && !tl_atomic_load(&Q.running)) {
        tl_thread_join(Q.thread);
        Q.thread = NULL;
    }
}
