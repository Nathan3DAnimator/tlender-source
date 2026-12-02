// The Retarget window's profiles (onda RG 3; PC and Mobile; the work is retarget_profile.c): the bar on top of the
// window. "Save profile..." keeps what ties the mocap to this rig (the body's map, the options, the face's map) in the
// library (<settings>/retarget/perfis); choosing a target that a profile fits applies it by itself, with a notice
// ("Perfil 'Meu Rig' aplicado"); the list "Perfis" picks another; Export / Import carry a profile to another PC.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "retarget_face.h"
#include "retarget_job.h"
#include "retarget_profile.h"
#include "ui.h"

#define UPF_MAX 128

static struct {
    RtProfInfo list[UPF_MAX];
    int n;
    bool listed;
    int listed_for;        // the target the scores were measured on
    char applied[64];      // the profile applied to the current target ("": none)
    int applied_to;
    char name[64];         // the name being typed in "Save profile"
    bool open_save;
    char dir_override[1024]; // the in-app test's library
} g_pf = { .listed_for = -2, .applied_to = -1 };

void ui_retarget_profile_set_dir(const char* dir) { snprintf(g_pf.dir_override, sizeof g_pf.dir_override, "%s", dir ? dir : ""), g_pf.listed = false; }

static bool lib_dir(char* out, size_t cap) {
    if (g_pf.dir_override[0]) {
        snprintf(out, cap, "%s", g_pf.dir_override);
        return true;
    }
    return rtprof_library_dir(out, cap);
}

static int target_of(App* app) {
    RetargetJob* j = ui_retarget_job(app);
    return j->dst >= 0 ? j->dst : ui_retarget_face(app)->dst;
}

static void refresh(App* app) {
    char dir[1100];
    int t = target_of(app);
    g_pf.n = lib_dir(dir, sizeof dir) ? rtprof_list(dir, &app->scene, t, g_pf.list, UPF_MAX) : 0;
    g_pf.listed = true;
    g_pf.listed_for = t;
}

const char* ui_retarget_profile_applied(void) { return g_pf.applied; }

// The profile in a file onto the current target. quiet: no undo step of its own (the target's choice has one)
static bool apply_path(App* app, const char* path, bool quiet) {
    Scene* s = &app->scene;
    int t = target_of(app);
    if (t < 0) {
        app_set_status(app, "%s", TR("Retarget: escolha o destino antes de aplicar um perfil"));
        return false;
    }
    RtProfile p;
    rtprof_init(&p);
    char err[256] = "";
    if (!rtprof_load(&p, path, err, sizeof err)) {
        app_set_status(app, "%s", err);
        rtprof_free(&p);
        return false;
    }
    RetargetJob* j = ui_retarget_job(app);
    bool was = ui_retarget_preview_on();
    if (was) ui_retarget_preview(app, ui_retarget_preview_target(), false);
    int roles = rtprof_apply(&p, s, t, j, ui_retarget_face(app));
    if (roles < 0) {
        app_set_status(app, TR("Perfil '%s': nada a aplicar neste personagem"), p.name);
        rtprof_free(&p);
        return false;
    }
    snprintf(g_pf.applied, sizeof g_pf.applied, "%s", p.name);
    g_pf.applied_to = t;
    if (!quiet) undo_push(app, N_("Aplicar perfil de retarget"));
    app_set_status(app, TR("Perfil '%s' aplicado"), p.name);
    rtprof_free(&p);
    if (was) ui_retarget_preview(app, j->dst, true);
    else ui_retarget_preview_refresh(app, false);
    return true;
}

bool ui_retarget_profile_apply_file(App* app, const char* path) { return apply_path(app, path, false); }

// The target was chosen: the library's profile that fits it, applied by itself
bool ui_retarget_profile_auto(App* app) {
    int t = target_of(app);
    g_pf.applied[0] = 0;
    g_pf.applied_to = -1;
    g_pf.listed = false;
    if (t < 0) return false;
    char dir[1100];
    RtProfInfo best;
    if (!lib_dir(dir, sizeof dir) || !rtprof_find(dir, &app->scene, t, &best)) return false;
    return apply_path(app, best.path, true);
}

bool ui_retarget_profile_save(App* app, const char* name) {
    char dir[1100], path[1200], err[256] = "";
    RtProfile p;
    rtprof_init(&p);
    bool ok = lib_dir(dir, sizeof dir) && rtprof_capture(&p, name, &app->scene, ui_retarget_job(app), ui_retarget_face(app));
    if (ok) {
        rtprof_path(dir, p.name, path, sizeof path);
        ok = rtprof_save(&p, path, err, sizeof err);
    } else snprintf(err, sizeof err, "%s", TR("Retarget: escolha o destino antes de salvar um perfil"));
    if (ok) {
        snprintf(g_pf.applied, sizeof g_pf.applied, "%s", p.name);
        g_pf.applied_to = target_of(app);
        app_set_status(app, TR("Perfil '%s' salvo: vale para todo personagem com este rig"), p.name);
    } else app_set_status(app, "%s", err);
    rtprof_free(&p);
    g_pf.listed = false;
    return ok;
}

bool ui_retarget_profile_export(App* app, const char* path) {
    char err[256] = "";
    RtProfile p;
    rtprof_init(&p);
    const char* nm = g_pf.applied[0] && g_pf.applied_to == target_of(app) ? g_pf.applied : NULL;
    bool ok = rtprof_capture(&p, nm, &app->scene, ui_retarget_job(app), ui_retarget_face(app)) && rtprof_save(&p, path, err, sizeof err);
    if (ok) app_set_status(app, TR("Perfil exportado: %s"), path);
    else app_set_status(app, "%s", err[0] ? err : TR("Retarget: escolha o destino antes de salvar um perfil"));
    rtprof_free(&p);
    return ok;
}

// A profile from a file: copied into the library (under its own name) and applied
bool ui_retarget_profile_import(App* app, const char* path) {
    char dir[1100], dst[1200], err[256] = "";
    RtProfile p;
    rtprof_init(&p);
    bool ok = rtprof_load(&p, path, err, sizeof err) && lib_dir(dir, sizeof dir);
    if (ok) {
        rtprof_path(dir, p.name, dst, sizeof dst);
        ok = rtprof_save(&p, dst, err, sizeof err);
    }
    if (!ok) app_set_status(app, "%s", err);
    rtprof_free(&p);
    g_pf.listed = false;
    if (ok && target_of(app) >= 0) apply_path(app, dst, false);
    else if (ok) app_set_status(app, TR("Perfil importado para a biblioteca: %s"), dst);
    return ok;
}

void ui_retarget_profile_bar(App* app, bool touch) {
    Scene* s = &app->scene;
    float sc = ui_s(), h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
    int t = target_of(app);
    if (!g_pf.listed || g_pf.listed_for != t) refresh(app);
    if (g_pf.applied_to != t) g_pf.applied[0] = 0;
    igAlignTextToFramePadding();
    igTextUnformatted(TR("Perfil:"), NULL);
    igSameLine(0, -1);
    char shown[96];
    snprintf(shown, sizeof shown, "%s", g_pf.applied[0] ? g_pf.applied : TR("(nenhum)"));
    float bw_save = igCalcTextSize(TR("Salvar perfil..."), NULL, false, -1).x + 2.0f * igGetStyle()->FramePadding.x;
    float bw_more = igCalcTextSize(TR("Exportar / Importar..."), NULL, false, -1).x + 2.0f * igGetStyle()->FramePadding.x;
    float cw = fmaxf(120.0f * sc, fminf(300.0f * sc, igGetContentRegionAvail().x - bw_save - bw_more - 3.0f * igGetStyle()->ItemSpacing.x));
    igSetNextItemWidth(cw);
    if (igBeginCombo("##rwprofile", shown, 0)) {
        if (igIsWindowAppearing()) refresh(app);
        if (g_pf.n == 0) igTextDisabled("%s", TR("Nenhum perfil salvo ainda."));
        for (int i = 0; i < g_pf.n; i++) {
            char row[160];
            bool fits = g_pf.list[i].score >= RTPROF_MATCH;
            snprintf(row, sizeof row, fits ? TR("%s  (serve neste rig)") : "%s", g_pf.list[i].name);
            igPushID_Int(i);
            if (!fits) igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
            if (igSelectable_Bool(row, strcmp(g_pf.list[i].name, g_pf.applied) == 0, 0, V2(0, touch ? igGetFrameHeight() : 0))) apply_path(app, g_pf.list[i].path, false);
            if (!fits) igPopStyleColor(1);
            igSetItemTooltip("%s", fits ? TR("Os ossos e as shape keys deste personagem batem com os do rig do perfil.")
                                         : TR("Outro rig: só os ossos com o mesmo nome recebem o mapa."));
            igPopID();
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Os perfis salvos (o mapa do corpo, as opções e o mapa do rosto de um rig). Um perfil que serve no destino é aplicado sozinho."));
    igSameLine(0, -1);
    igBeginDisabled(t < 0);
    if (igButton(TR("Salvar perfil..."), V2(bw_save, h))) {
        snprintf(g_pf.name, sizeof g_pf.name, "%s", g_pf.applied[0] ? g_pf.applied : (t >= 0 && t < s->object_count ? s->objects[t].name : ""));
        igOpenPopup_Str("##rwprofsave", 0);
    }
    igEndDisabled();
    igSetItemTooltip("%s", TR("Guarda tudo o que liga o mocap a este personagem: o mapa do corpo, os ajustes por osso, as opções e o mapa do rosto. Vale para o rig: outro personagem com os mesmos ossos usa o mesmo perfil."));
    igSameLine(0, -1);
    if (igButton(TR("Exportar / Importar..."), V2(bw_more, h))) igOpenPopup_Str("##rwprofmore", 0);
    if (igBeginPopup("##rwprofsave", 0)) {
        igTextUnformatted(TR("Nome do perfil"), NULL);
        if (igIsWindowAppearing()) igSetKeyboardFocusHere(0);
        igSetNextItemWidth(260.0f * sc);
        bool enter = igInputText("##rwprofname", g_pf.name, sizeof g_pf.name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL);
        bool exists = false;
        for (int i = 0; i < g_pf.n && !exists; i++) exists = strcmp(g_pf.list[i].name, g_pf.name) == 0;
        if (exists) igTextDisabled("%s", TR("Já existe: será substituído."));
        igBeginDisabled(!g_pf.name[0]);
        if (igButton(TR("Salvar"), V2(120.0f * sc, h)) || (enter && g_pf.name[0])) {
            ui_retarget_profile_save(app, g_pf.name);
            igCloseCurrentPopup();
        }
        igEndDisabled();
        igSameLine(0, -1);
        if (igButton(TR("Cancelar"), V2(120.0f * sc, h))) igCloseCurrentPopup();
        igEndPopup();
    }
    if (igBeginPopup("##rwprofmore", 0)) {
        if (igSelectable_Bool(TR("Exportar perfil para um arquivo..."), false, 0, V2(0, 0)) && t >= 0) {
            char path[TL_PATH_MAX] = "";
            if (platform_file_dialog_ext(app->window, true, TR("Perfil de retarget"), RTPROF_EXT, path, sizeof path)) ui_retarget_profile_export(app, path);
        }
        if (igSelectable_Bool(TR("Importar perfil de um arquivo..."), false, 0, V2(0, 0))) {
            char path[TL_PATH_MAX] = "";
            if (platform_file_dialog_ext(app->window, false, TR("Perfil de retarget"), RTPROF_EXT, path, sizeof path)) ui_retarget_profile_import(app, path);
        }
        igBeginDisabled(!g_pf.applied[0]);
        if (igSelectable_Bool(TR("Apagar o perfil aplicado da biblioteca"), false, 0, V2(0, 0))) {
            for (int i = 0; i < g_pf.n; i++)
                if (strcmp(g_pf.list[i].name, g_pf.applied) == 0) {
                    rtprof_delete(g_pf.list[i].path);
                    app_set_status(app, TR("Perfil '%s' apagado da biblioteca"), g_pf.applied);
                    g_pf.applied[0] = 0;
                    break;
                }
            g_pf.listed = false;
        }
        igEndDisabled();
        igEndPopup();
    }
    if (g_pf.applied[0]) {
        igSameLine(0, 12.0f * sc);
        igTextColored((ImVec4_c){ 0.35f, 0.78f, 0.43f, 1.0f }, TR("Perfil '%s' aplicado"), g_pf.applied);
    }
}
