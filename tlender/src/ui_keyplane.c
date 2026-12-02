// The key's image plane in the interface (keyplane.h): the "Recorte na câmera" panel of the clip editor's Scene tab and
// its item in the Solve menu.
#include "ui_keyplane.h"

#include <stdio.h>
#include <string.h>

#include "key_pbr.h"
#include "keyplane.h"
#include "mask.h"
#include "ui.h"

static int s_mask = -1, s_layer = -1; // the panel's choice (-1: the active mask, every layer)

// The PBR maps' bake (A5): one frame per interface frame, so the app stays responsive between frames (a frame takes
// the networks' seconds). The parameters are the panel's (not saved, as the automatic roto's).
static KeyPbrParams s_pbr;
static bool s_pbr_init, s_pbr_exr;
static int s_pbr_f0 = 1, s_pbr_f1 = 1, s_pbr_step = 1;
static struct {
    bool on;
    int plane, f, f1, step, done, total;
    char plane_name[64];
    KeyPbrReport rep;
    char err[256];
} s_bake;

static void pbr_bake_step(App* app) {
    Scene* s = &app->scene;
    if (!s_bake.on) return;
    int pl = s_bake.plane;
    if (pl < 0 || pl >= s->object_count || strcmp(s->objects[pl].name, s_bake.plane_name) != 0 ||
        !object_is_keyplane(&s->objects[pl])) {
        s_bake.on = false;
        return;
    }
    int nb = keyplane_pbr_bake(s, pl, s_bake.f, s_bake.f, 1, &s_pbr, s_pbr_exr, NULL, NULL, &s_bake.rep, s_bake.err,
                               sizeof s_bake.err);
    if (nb != 1) {
        s_bake.on = false;
        app_set_status(app, "%s", s_bake.err);
        return;
    }
    s_bake.done++;
    s_bake.f += s_bake.step;
    if (s_bake.f > s_bake.f1) {
        s_bake.on = false;
        app_set_status(app, TR("Mapas PBR: %d quadro(s) em %s"), s_bake.done, s->objects[pl].keyplane.pbr_dir);
        if (s->objects[pl].keyplane.shading != KP_SHADE_PBR) {
            s->objects[pl].keyplane.shading = KP_SHADE_PBR;
            keyplane_build_material(s, pl);
            undo_push(app, N_("Mapas PBR do plano do recorte"));
        }
    }
}

static void pbr_panel(App* app, int pl) {
    Scene* s = &app->scene;
    KeyPlane* k = &s->objects[pl].keyplane;
    if (!s_pbr_init) {
        key_pbr_params_default(&s_pbr);
        s_pbr_init = true;
        s_pbr_f0 = s_pbr_f1 = s->frame_current;
    }
    igSeparator();
    igTextDisabled("%s", TR("Mapas PBR (albedo, normal, rugosidade, metálico):"));
    char why[256];
    bool moge = key_pbr_moge_available(s_pbr.normal_hq, why, sizeof why);
    bool mari = key_pbr_marigold_available(NULL, 0);
    const char* const nengines[KPBR_ENGINE_COUNT] = { TR("Automático"), "MoGe-2", TR("Próprio (silhueta)") };
    const char* const mengines[KPBR_ENGINE_COUNT] = { TR("Automático"), "Marigold", TR("Próprio (imagem ÷ luz)") };
    ui_prop_combo(TR("Normal"), &s_pbr.normal_engine, nengines, KPBR_ENGINE_COUNT);
    igSetItemTooltip("%s", moge ? TR("MoGe-2 instalado") : why);
    ui_prop_combo(TR("Albedo e material"), &s_pbr.material_engine, mengines, KPBR_ENGINE_COUNT);
    igSetItemTooltip("%s", mari ? TR("Marigold instalado") : TR("Marigold: só no PC, pelo tools/fetch_marigold.ps1"));
    bool own_mat = s_pbr.material_engine == KPBR_OWN || (s_pbr.material_engine == KPBR_AUTO && !mari);
    if (own_mat) ui_prop_float(TR("Rugosidade"), &s_pbr.roughness, 0.01f, 0.0f, 1.0f, "%.2f");
    if (!own_mat) {
        ui_prop_check(TR("Metálico do Marigold"), &s_pbr.metal_from_network);
        igSetItemTooltip("%s", TR("O mapa metálico da rede; desligado, o valor abaixo (a rede confunde plástico brilhante com metal)"));
    }
    if (own_mat || !s_pbr.metal_from_network) ui_prop_float(TR("Metálico"), &s_pbr.metallic, 0.01f, 0.0f, 1.0f, "%.2f");
    if (s_pbr.normal_engine == KPBR_OWN || (s_pbr.normal_engine == KPBR_AUTO && !moge)) {
        ui_prop_float(TR("Detalhe"), &s_pbr.detail, 0.01f, 0.0f, 1.0f, "%.2f");
        igSetItemTooltip("%s", TR("Quanto as sombras finas da imagem dobram as normais próprias"));
    }
    if (k->pbr_dir[0] == 0) keyplane_pbr_default_dir(app->filepath, s->objects[pl].name, k->pbr_dir, sizeof k->pbr_dir);
    ui_prop_text(TR("Pasta"), k->pbr_dir, (int)sizeof k->pbr_dir);
    ui_prop_int(TR("Início"), &s_pbr_f0, 1.0f, -100000, 100000, "%d");
    ui_prop_int(TR("Fim"), &s_pbr_f1, 1.0f, -100000, 100000, "%d");
    ui_prop_int(TR("A cada"), &s_pbr_step, 1.0f, 1, 1000, "%d");
    igSetItemTooltip("%s", TR("Gerar a cada N quadros: os quadros do meio usam os mapas do último gerado"));
    ui_prop_check(TR("Também em EXR"), &s_pbr_exr);
    if (s_bake.on) {
        igText(TR("Gerando %d de %d (quadro %d)"), s_bake.done + 1, s_bake.total, s_bake.f);
        if (ui_button(TR("Cancelar"), ICON_NONE, -1)) s_bake.on = false;
        pbr_bake_step(app);
    } else {
        if (ui_button(TR("Gerar mapas PBR"), ICON_NONE, -1)) {
            memset(&s_bake, 0, sizeof s_bake);
            s_bake.on = true;
            s_bake.plane = pl;
            snprintf(s_bake.plane_name, sizeof s_bake.plane_name, "%s", s->objects[pl].name);
            s_bake.f = s_pbr_f0 < s_pbr_f1 ? s_pbr_f0 : s_pbr_f1;
            s_bake.f1 = s_pbr_f0 < s_pbr_f1 ? s_pbr_f1 : s_pbr_f0;
            s_bake.step = s_pbr_step > 0 ? s_pbr_step : 1;
            s_bake.total = (s_bake.f1 - s_bake.f) / s_bake.step + 1;
        }
        igSetItemTooltip("%s", TR("Os mapas do recorte em PNG de 16 bits na pasta; o plano passa a ser iluminado pela cena com eles"));
        if (s_bake.rep.normal_model[0])
            igTextDisabled(TR("Último: normal %s (%s), material %s (%s)"), s_bake.rep.normal_model, s_bake.rep.normal_device,
                           s_bake.rep.material_model, s_bake.rep.material_device);
        if (s_bake.rep.why[0]) igTextColored(V4(0.95f, 0.6f, 0.3f, 1.0f), "%s", s_bake.rep.why);
    }
    if (k->shading == KP_SHADE_PBR) {
        if (ui_prop_float(TR("Força do normal"), &k->pbr_normal, 0.01f, 0.0f, 10.0f, "%.2f")) {
            keyplane_build_material(s, pl);
            undo_push(app, N_("Força do normal do plano do recorte"));
        }
        int bf = keyplane_pbr_frame(k->pbr_dir, s->frame_current);
        if (bf < 0) igTextColored(V4(0.95f, 0.6f, 0.3f, 1.0f), "%s", TR("Sem mapas na pasta: gere os mapas PBR"));
        else igTextDisabled(TR("Mapas do quadro %d"), bf);
    }
}

void app_keyplane_from_mask(App* app) {
    Scene* s = &app->scene;
    MaskSet* ms = scene_masks(s);
    int mi = s_mask >= 0 && ms && s_mask < ms->count ? s_mask : (ms ? ms->active : -1);
    char err[256] = "";
    int pl = keyplane_from_mask(s, mi, s_layer, -1, err, sizeof err);
    if (pl < 0) {
        app_set_status(app, "%s", err);
        return;
    }
    scene_select_only(s, pl);
    s->active = pl;
    undo_push(app, N_("Recorte -> plano na câmera"));
}

// The active object's plane: the object itself, or the plane of an active area.
static int active_plane(const Scene* s) {
    if (s->active < 0 || s->active >= s->object_count) return -1;
    const Object* o = &s->objects[s->active];
    if (object_is_keyplane(o)) return s->active;
    return keyplane_area_owner(s, o);
}

void ui_keyplane_panel(App* app) {
    Scene* s = &app->scene;
    if (!ui_panel_begin("clip_keyplane", TR("Recorte na câmera"), true, NULL)) {
        ui_panel_end();
        return;
    }
    MaskSet* ms = s->masks;
    if (!ms || ms->count == 0) {
        igTextDisabled("%s", TR("Faça o recorte na rotoscopia (pins) antes"));
    } else {
        if (s_mask >= ms->count) s_mask = -1;
        int mi = s_mask >= 0 ? s_mask : ms->active;
        if (mi < 0 || mi >= ms->count) mi = 0;
        igSetNextItemWidth(-1);
        if (igBeginCombo("##kpmask", ms->masks[mi].name, 0)) {
            for (int i = 0; i < ms->count; i++)
                if (igSelectable_Bool(ms->masks[i].name, i == mi, 0, V2(0, 0))) s_mask = i, s_layer = -1;
            igEndCombo();
        }
        const Mask* m = &ms->masks[mi];
        if (s_layer >= m->layer_count) s_layer = -1;
        igSetNextItemWidth(-1);
        if (igBeginCombo("##kplayer", s_layer < 0 ? TR("Todas as camadas") : m->layers[s_layer].name, 0)) {
            if (igSelectable_Bool(TR("Todas as camadas"), s_layer < 0, 0, V2(0, 0))) s_layer = -1;
            for (int i = 0; i < m->layer_count; i++) {
                char lab[96];
                snprintf(lab, sizeof lab, "%s##kpl%d", m->layers[i].name, i);
                if (igSelectable_Bool(lab, i == s_layer, 0, V2(0, 0))) s_layer = i;
            }
            igEndCombo();
        }
        if (ui_button(TR("Recorte -> plano na câmera"), ICON_OBJECT, -1)) app_keyplane_from_mask(app);
        igSetItemTooltip("%s", TR("Um plano preso à câmera do tracking com o vídeo recortado: recebe luz e sombra, aparece em reflexos"));
    }
    int pl = active_plane(s);
    if (pl >= 0) {
        Object* o = &s->objects[pl];
        KeyPlane* k = &o->keyplane;
        igSeparator();
        igText("%s", o->name);
        bool fit = false, mat = false;
        fit |= ui_prop_float(TR("Distância"), &k->distance, 0.01f, 0.05f, 1000.0f, "%.2f m");
        igSetItemTooltip("%s", TR("Da câmera até a pessoa: o que estiver mais perto da câmera passa na frente dela"));
        const char* const shades[KP_SHADE_COUNT] = { TR(keyplane_shading_name(KP_SHADE_LIT)),
                                                     TR(keyplane_shading_name(KP_SHADE_FOOTAGE)),
                                                     TR(keyplane_shading_name(KP_SHADE_PBR)) };
        int sh = k->shading;
        if (ui_prop_combo(TR("Sombreamento"), &sh, shades, KP_SHADE_COUNT)) k->shading = (uint8_t)sh, mat = true;
        mat |= ui_prop_check(TR("Projeta sombra"), &k->cast_shadow);
        if (k->shading == KP_SHADE_FOOTAGE) mat |= ui_prop_check(TR("Recebe sombra"), &k->receive_shadow);
        if (ui_button(TR("Distância pelo chão"), ICON_NONE, -1)) {
            int cam = keyplane_camera(s, pl);
            float d = cam >= 0 ? keyplane_floor_distance(s, pl, object_matrix(&s->objects[cam])) : 0.0f;
            if (d > 0.05f) k->distance = d, fit = true;
            else app_set_status(app, "%s", TR("O pé da pessoa não está sobre o chão do tracking neste quadro."));
        }
        igSetItemTooltip("%s", TR("Onde o ponto mais baixo do recorte toca o chão (z = 0) neste quadro"));
        if (fit) {
            keyplane_fit(s, pl);
            scene_update_world(s);
            undo_push(app, N_("Distância do plano do recorte"));
        }
        if (mat) {
            keyplane_build_material(s, pl);
            undo_push(app, N_("Sombreamento do plano do recorte"));
        }
        igSeparator();
        igTextDisabled("%s", TR("Áreas presas na cena (o chão também aparece):"));
        if (ui_button(TR("Adicionar área no chão"), ICON_NONE, -1)) {
            char err[160] = "";
            int a = keyplane_add_area(s, pl, err, sizeof err);
            if (a < 0) app_set_status(app, "%s", err);
            else {
                scene_select_only(s, a);
                s->active = a;
                undo_push(app, N_("Área do recorte"));
            }
        }
        igSetItemTooltip("%s", TR("Uma curva fechada no chão; edite os pontos no viewport 3D (Tab)"));
        const Object* act = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
        if (act && keyplane_area_owner(s, act) == pl && ui_button(TR("Encaixar a área no chão"), ICON_NONE, -1)) {
            keyplane_area_snap_floor(s, s->active);
            undo_push(app, N_("Encaixar a área no chão"));
        }
        int areas = 0;
        for (int i = 0; i < s->object_count; i++) areas += keyplane_area_owner(s, &s->objects[i]) == pl;
        igTextDisabled(TR("%d área(s)"), areas);
        pbr_panel(app, pl);
    }
    ui_panel_end();
}
