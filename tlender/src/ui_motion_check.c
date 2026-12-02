// The interface of Motion Check (plan item AM8, motion_check.h): the Motion Check panel in an armature's Data tab,
// below Retarget. "Check" plays the scene's range through the character definition and lists what looks wrong; a
// click on an item goes to its frame and selects its bone; "Fix" keys the correction on an additive layer named
// "Correção" (made when missing), so the animation below stays as it is.
//
// One of the optional pose tools (rule 15.0 of the plan): the panel only exists with them on. Every action is a
// function the in-app test calls.
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "charmap.h"
#include "motion_check.h"
#include "ui.h"

#define MC_MAX 96
static struct {
    MotionIssue issues[MC_MAX];
    int count, object;
    bool checked;
    int draws;
} g_mc = { .object = -1 };

int ui_motion_check_panel_draw_count(void) { return g_mc.draws; }
int ui_motion_check_count(void) { return g_mc.checked ? g_mc.count : 0; }
const MotionIssue* ui_motion_check_issue(int i) { return g_mc.checked && i >= 0 && i < g_mc.count ? &g_mc.issues[i] : NULL; }

// Checks the armature object's animation over the scene's range. Returns how many issues (-1: nothing to check).
int ui_motion_check_run(App* app, int object) {
    Scene* s = &app->scene;
    Armature* a = object >= 0 && object < s->object_count ? object_armature(s, &s->objects[object]) : NULL;
    g_mc.checked = false;
    if (!posemotion_enabled() || !a || !a->charmap) {
        app_set_status(app, "%s", TR("Motion Check: o personagem precisa de uma definição de personagem"));
        return -1;
    }
    int n = motion_check(s, object, s->frame_start, s->frame_end, NULL, g_mc.issues, MC_MAX);
    g_mc.count = n < MC_MAX ? n : MC_MAX;
    g_mc.object = object;
    g_mc.checked = true;
    app_set_status(app, TR("Motion Check: %d problema(s) nos quadros %d a %d"), n, s->frame_start, s->frame_end);
    return g_mc.count;
}

// "Go to the frame": the timeline goes to the worst frame of the issue and its bone becomes the active bone.
bool ui_motion_check_goto(App* app, int i) {
    const MotionIssue* is = ui_motion_check_issue(i);
    Scene* s = &app->scene;
    if (!is || g_mc.object < 0 || g_mc.object >= s->object_count) return false;
    app_set_frame(app, is->worst_frame);
    Armature* a = object_armature(s, &s->objects[g_mc.object]);
    int b = a && a->charmap ? charmap_control(a, a->charmap, is->role) : -1;
    if (b >= 0) app_pose_select_bone(app, g_mc.object, b);
    return true;
}

// The layer the fixes go to: the additive layer "Correção", made on top when there is none (the active layer stays).
static int fix_layer(Scene* s) {
    const char* name = TR("Correção");
    for (int l = 1; l < s->layer_count; l++)
        if (strcmp(s->layers[l].name, name) == 0 && s->layers[l].mode == LAYER_ADDITIVE && !s->layers[l].lock) return l;
    int active = s->layer_active;
    int l = anim_layer_add(s, name, LAYER_ADDITIVE);
    s->layer_active = active;
    return l;
}

// "Fix": the correction of issue i keyed on the Correção layer, one undo step; the check runs again. Returns the
// frames keyed (0: nothing changed).
int ui_motion_check_fix(App* app, int i) {
    const MotionIssue* is = ui_motion_check_issue(i);
    Scene* s = &app->scene;
    if (!is || !posemotion_enabled()) return 0;
    int object = g_mc.object, layers = s->layer_count;
    int layer = fix_layer(s);
    if (layer < 0) {
        app_set_status(app, "%s", TR("Motion Check: não há mais camadas de animação livres"));
        return 0;
    }
    MotionIssue copy = *is;
    int frames = motion_check_fix(s, object, &copy, NULL, layer);
    if (!frames) {
        if (s->layer_count > layers) anim_layer_remove(s, layer);
        app_set_status(app, "%s", TR("Motion Check: nada foi corrigido"));
        return 0;
    }
    app_evaluate(app);
    undo_push(app, N_("Corrigir movimento"));
    char text[256];
    motion_check_text(&copy, text, sizeof text);
    ui_motion_check_run(app, object);
    app_set_status(app, TR("Corrigido em %d quadros, na camada %s: %s"), frames, s->layers[layer].name, text);
    return frames;
}

// Every issue fixed, the first of the list each time (a fix can make another issue go away). Returns how many fixes.
int ui_motion_check_fix_all(App* app) {
    int done = 0;
    for (int guard = 0; guard < MC_MAX && g_mc.checked && g_mc.count > 0; guard++) {
        int before = g_mc.count, at = 0;
        MotionIssue first = g_mc.issues[0];
        while (at < g_mc.count && !ui_motion_check_fix(app, at)) at++; // an issue that cannot be fixed is passed over
        if (at >= before) break;
        done++;
        // the same issue still first: its fix did not remove it, stop instead of going round
        if (g_mc.count >= before && g_mc.count > 0 && memcmp(&first, &g_mc.issues[0], sizeof first) == 0 && at == 0) break;
    }
    return done;
}

void ui_motion_check_armature_panel(App* app, int object, Armature* a) {
    if (!posemotion_enabled() || !a) return;
    g_mc.draws++;
    if (!ui_panel_begin("motioncheck", TR("Motion Check"), false, NULL)) {
        ui_panel_end();
        return;
    }
    Scene* s = &app->scene;
    igPushTextWrapPos(0.0f);
    igTextDisabled("%s", TR("Procura no intervalo da cena pé deslizando, junta estourando, pé atravessando o chão e limite de junta violado."));
    igPopTextWrapPos();
    float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
    bool mine = g_mc.checked && g_mc.object == object;
    if (igButton(TR("Verificar movimento"), V2(mine && g_mc.count ? bw : -1.0f, 0))) ui_motion_check_run(app, object);
    mine = g_mc.checked && g_mc.object == object;
    if (mine && g_mc.count) {
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Corrigir tudo"), V2(bw, 0))) ui_motion_check_fix_all(app);
        igSetItemTooltip("%s", TR("Corrige um problema de cada vez, na camada aditiva Correção: trava o pé que desliza, levanta o pé que atravessa o "
                                  "chão, suaviza a junta que estoura e traz para dentro do limite a junta que passou dele. A animação de baixo não muda."));
    }
    if (!a->charmap) igTextColored((ImVec4_c){ 1.0f, 0.75f, 0.3f, 1.0f }, "%s", TR("Este rig não tem definição de personagem (Analisar rig, acima)."));
    if (mine && g_mc.count == 0) igTextColored((ImVec4_c){ 0.5f, 0.85f, 0.5f, 1.0f }, "%s", TR("Nenhum problema encontrado."));
    for (int i = 0; mine && i < g_mc.count; i++) {
        char text[256];
        motion_check_text(&g_mc.issues[i], text, sizeof text);
        igPushID_Int(i);
        float fix_w = igCalcTextSize(TR("Corrigir"), NULL, false, -1.0f).x + 16.0f * ui_s();
        igPushStyleColor_Vec4(ImGuiCol_Text, (ImVec4_c){ 1.0f, 0.75f, 0.3f, 1.0f });
        bool click = igSelectable_Bool(text, false, 0, V2(igGetContentRegionAvail().x - fix_w, 0));
        igPopStyleColor(1);
        igSetItemTooltip("%s", TR("Clique para ir ao quadro"));
        if (click) ui_motion_check_goto(app, i);
        igSameLine(0.0f, 4.0f * ui_s());
        bool fixed = igSmallButton(TR("Corrigir")) && ui_motion_check_fix(app, i);
        igPopID();
        if (fixed) break; // the list was checked again
    }
    (void)s;
    ui_panel_end();
}
