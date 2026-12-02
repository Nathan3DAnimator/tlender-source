// The camera's UI (camera.h, app_camera.h): its Properties panels as Blender 5.x's Camera data (Lens, Camera with the
// sensor presets, Depth of Field with the eyedroppers and the sharp range, Viewport Display with the composition guides
// and safe areas), the camera view's 2D overlays (passepartout, guides, safe areas, name, the focus handle and the
// depth of field's numbers) and its rows in the Overlays and Gizmos popovers.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "app_camera.h"
#include "camera_view.h"
#include "i18n.h"
#include "overlay.h"
#include "shots.h"
#include "ui.h"

#define CAM_DEG (180.0f / 3.14159265358979f)

static void edited(App* app, const char* label) {
    if (ui_prop_edited()) undo_push(app, label);
}

static const char* const k_types[3] = { N_("Perspectiva"), N_("Ortográfica"), N_("Panorâmica") };
static const char* const k_fits[3] = { N_("Automático"), N_("Horizontal"), N_("Vertical") };
static const char* const k_panos[CAM_PANO_COUNT] = { N_("Equirretangular"), N_("Olho de peixe equidistante"),
                                                     N_("Olho de peixe equissólido"), N_("Bola espelhada"),
                                                     N_("Olho de peixe polinomial"), N_("Face de cubemap equiangular"),
                                                     N_("Cilíndrica central") };
static const char* const k_units[2] = { N_("Milímetros"), N_("Campo de visão") };

static bool combo_tr(const char* label, int* v, const char* const* items, int n) {
    const char* labels[8];
    for (int i = 0; i < n && i < 8; i++) labels[i] = TR(items[i]);
    return ui_prop_combo(label, v, labels, n);
}

// A focus object combo: the scene's objects (not the camera), none = the distance.
static bool focus_object_combo(App* app, Object* cam) {
    Scene* s = &app->scene;
    bool changed = false;
    ui_prop_label(TR("Objeto de foco"));
    float bw = igGetFrameHeight();
    igSetNextItemWidth(igGetContentRegionAvail().x - bw - igGetStyle()->ItemSpacing.x);
    if (igBeginCombo("##camfocusobj", cam->cam.focus_object[0] ? cam->cam.focus_object : TR("Nenhum (a distância)"), 0)) {
        if (igSelectable_Bool(TR("Nenhum (a distância)"), !cam->cam.focus_object[0], 0, V2(0, 0))) {
            cam->cam.focus_object[0] = 0;
            changed = true;
        }
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (o == cam) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(o->name, strcmp(o->name, cam->cam.focus_object) == 0, 0, V2(0, 0))) {
                snprintf(cam->cam.focus_object, sizeof cam->cam.focus_object, "%s", o->name);
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    igSameLine(0.0f, -1.0f);
    if (ui_icon_button("##pickfocusobj", ICON_CAM_EYEDROPPER, app->cam_pick == CAM_PICK_OBJECT,
                       TR("Conta-gotas: clique no objeto que fica em foco")))
        app_camera_pick_begin(app, CAM_PICK_OBJECT);
    return changed;
}

void ui_camera_properties(App* app, Object* o) {
    Scene* s = &app->scene;
    CameraSettings* c = &o->cam;
    const RenderSettings* rs = &s->render;
    int rw = rs->res_x * rs->res_percent / 100, rh = rs->res_y * rs->res_percent / 100;
    float aspect = rh > 0 ? (float)rw / (float)rh : 1.0f;

    if (ui_panel_begin("##cam_lens", TR("Lente"), true, NULL)) {
        if (combo_tr(TR("Tipo"), &c->type, k_types, 3)) undo_push(app, N_("Tipo de câmera"));
        if (c->type == CAM_PERSP) {
            if (combo_tr(TR("Unidade da lente"), &c->lens_unit, k_units, 2)) undo_push(app, N_("Unidade da lente"));
            float sensor = camera_sensor_size(c);
            if (c->lens_unit == CAM_LENS_FOV) {
                float fov = camera_fov_from_lens(o->cam_lens_mm, sensor) * CAM_DEG;
                if (ui_prop_float(TR("Campo de visão"), &fov, 0.2f, 0.37f, 175.0f, "%.1f°"))
                    o->cam_lens_mm = camera_lens_from_fov(fov / CAM_DEG, sensor);
                edited(app, N_("Campo de visão"));
            } else {
                ui_prop_float(TR("Distância focal"), &o->cam_lens_mm, 0.5f, 1.0f, 5000.0f, "%.1f mm");
                edited(app, N_("Distância focal"));
            }
        } else if (c->type == CAM_ORTHO) {
            ui_prop_float(TR("Escala ortográfica"), &c->ortho_scale, 0.02f, 0.001f, 100000.0f, "%.3f m");
            edited(app, N_("Escala ortográfica"));
        } else {
            if (combo_tr(TR("Projeção"), &c->pano_type, k_panos, CAM_PANO_COUNT)) undo_push(app, N_("Projeção panorâmica"));
            if (c->pano_type == CAM_PANO_FISHEYE_EQUIDISTANT || c->pano_type == CAM_PANO_FISHEYE_EQUISOLID) {
                float fov = c->fisheye_fov * CAM_DEG;
                ui_next_limits(UI_HARD_RANGE); // Blender: 10..360
                if (ui_prop_float(TR("Campo de visão"), &fov, 0.5f, 10.0f, 360.0f, "%.1f°")) c->fisheye_fov = fov / CAM_DEG;
                edited(app, N_("Campo de visão do olho de peixe"));
                if (c->pano_type == CAM_PANO_FISHEYE_EQUISOLID) {
                    ui_prop_float(TR("Lente do olho de peixe"), &c->fisheye_lens, 0.1f, 0.01f, 100.0f, "%.2f mm");
                    edited(app, N_("Lente do olho de peixe"));
                }
            } else if (c->pano_type == CAM_PANO_FISHEYE_POLYNOMIAL) { // Blender's k0..k4 (theta from r in mm)
                static const char* const kn[5] = { "k0", "k1", "k2", "k3", "k4" };
                for (int i = 0; i < 5; i++) {
                    ui_prop_float(kn[i], &c->poly_k[i], i == 0 ? 1e-4f : 1e-6f, -1e6f, 1e6f, "%.8g");
                    edited(app, N_("Coeficientes do olho de peixe"));
                }
            } else if (c->pano_type == CAM_PANO_CENTRAL_CYLINDRICAL) {
                float v[4] = { c->cyl_u_min * CAM_DEG, c->cyl_u_max * CAM_DEG, c->cyl_v_min, c->cyl_v_max };
                const char* names[4] = { TR("Azimute mín."), TR("Azimute máx."), TR("Altura mín."), TR("Altura máx.") };
                for (int i = 0; i < 4; i++) {
                    if (ui_prop_float(names[i], &v[i], i < 2 ? 0.5f : 0.01f, i < 2 ? -180.0f : -1e4f, i < 2 ? 180.0f : 1e4f, i < 2 ? "%.1f°" : "%.3f")) {
                        c->cyl_u_min = v[0] / CAM_DEG, c->cyl_u_max = v[1] / CAM_DEG;
                        c->cyl_v_min = v[2], c->cyl_v_max = v[3];
                    }
                    edited(app, N_("Intervalo da panorâmica"));
                }
                ui_prop_float(TR("Raio do cilindro"), &c->cyl_radius, 0.01f, 0.001f, 1e4f, "%.3f");
                edited(app, N_("Raio do cilindro"));
            } else if (c->pano_type == CAM_PANO_EQUIRECT) {
                float v[4] = { c->lat_min * CAM_DEG, c->lat_max * CAM_DEG, c->lon_min * CAM_DEG, c->lon_max * CAM_DEG };
                const char* names[4] = { TR("Latitude mín."), TR("Latitude máx."), TR("Longitude mín."), TR("Longitude máx.") };
                for (int i = 0; i < 4; i++) {
                    float lim = i < 2 ? 90.0f : 180.0f;
                    if (ui_prop_float(names[i], &v[i], 0.5f, -lim, lim, "%.1f°")) {
                        c->lat_min = v[0] / CAM_DEG, c->lat_max = v[1] / CAM_DEG;
                        c->lon_min = v[2] / CAM_DEG, c->lon_max = v[3] / CAM_DEG;
                    }
                    edited(app, N_("Intervalo da panorâmica"));
                }
            }
        }
        ui_prop_float(TR("Deslocamento da lente X"), &c->shift_x, 0.005f, -10.0f, 10.0f, "%.3f");
        edited(app, N_("Deslocamento da câmera"));
        ui_prop_float(TR("Y"), &c->shift_y, 0.005f, -10.0f, 10.0f, "%.3f");
        edited(app, N_("Deslocamento da câmera"));
        ui_prop_float(TR("Recorte início"), &c->clip_start, 0.01f, 1e-6f, 100000.0f, "%.3f m");
        edited(app, N_("Recorte da câmera"));
        ui_prop_float(TR("Fim"), &c->clip_end, 1.0f, 1e-5f, 1e9f, "%.1f m");
        edited(app, N_("Recorte da câmera"));
        if (c->clip_end <= c->clip_start) c->clip_end = c->clip_start * 1.001f + 1e-5f;
    }
    ui_panel_end();

    if (ui_panel_begin("##cam_camera", TR("Câmera"), true, NULL)) {
        int preset = camera_preset_find(c->sensor_w, c->sensor_h);
        ui_prop_label(TR("Predefinição"));
        if (igBeginCombo("##campreset", preset >= 0 ? camera_preset(preset)->name : TR("Personalizado"), 0)) {
            for (int i = 0; i < camera_preset_count(); i++) {
                const CameraPreset* p = camera_preset(i);
                char label[96];
                snprintf(label, sizeof label, "%s  (%.4g x %.4g mm)", p->name, p->w, p->h);
                if (igSelectable_Bool(label, i == preset, 0, V2(0, 0))) {
                    c->sensor_w = p->w;
                    c->sensor_h = p->h;
                    c->sensor_fit = CAM_FIT_HORIZONTAL; // as Blender's presets
                    undo_push(app, N_("Predefinição de câmera"));
                }
            }
            igEndCombo();
        }
        if (combo_tr(TR("Ajuste do sensor"), &c->sensor_fit, k_fits, 3)) undo_push(app, N_("Ajuste do sensor"));
        if (c->sensor_fit == CAM_FIT_AUTO) {
            ui_prop_float(TR("Tamanho"), &c->sensor_w, 0.1f, 1.0f, 1000.0f, "%.2f mm");
            edited(app, N_("Sensor"));
        } else {
            ui_prop_float(TR("Largura"), &c->sensor_w, 0.1f, 1.0f, 1000.0f, "%.2f mm");
            edited(app, N_("Sensor"));
            ui_prop_float(TR("Altura"), &c->sensor_h, 0.1f, 1.0f, 1000.0f, "%.2f mm");
            edited(app, N_("Sensor"));
        }
        if (c->type == CAM_PERSP) {
            bool fit_h = camera_fit_horizontal(c, aspect);
            float s0 = camera_sensor_size(c);
            float hf = camera_fov_from_lens(o->cam_lens_mm, s0) * CAM_DEG;
            float other = 2.0f * atanf((fit_h ? 1.0f / aspect : aspect) * tanf(0.5f * hf / CAM_DEG)) * CAM_DEG;
            igTextDisabled(TR("Campo de visão %.1f° x %.1f° no quadro de %d x %d"), fit_h ? hf : other, fit_h ? other : hf, rw, rh);
        }
    }
    ui_panel_end();

    bool dof = c->use_dof;
    if (ui_panel_begin("##cam_dof", TR("Profundidade de campo"), false, &dof)) {
        if (focus_object_combo(app, o)) undo_push(app, N_("Objeto de foco"));
        int fo = -1; // an armature in focus: one of its bones (Blender's Focus Bone)
        for (int i = 0; c->focus_object[0] && i < s->object_count && fo < 0; i++)
            if (strcmp(s->objects[i].name, c->focus_object) == 0) fo = i;
        if (fo >= 0 && s->objects[fo].type == OBJ_ARMATURE && s->objects[fo].armature >= 0) {
            const Armature* a = &s->armatures[s->objects[fo].armature];
            ui_prop_label(TR("Osso de foco"));
            igSetNextItemWidth(-1.0f);
            if (igBeginCombo("##camfocusbone", c->focus_bone[0] ? c->focus_bone : TR("Nenhum (a origem)"), 0)) {
                if (igSelectable_Bool(TR("Nenhum (a origem)"), !c->focus_bone[0], 0, V2(0, 0))) {
                    c->focus_bone[0] = 0;
                    undo_push(app, N_("Osso de foco"));
                }
                for (int b = 0; b < a->bone_count; b++) {
                    igPushID_Int(b);
                    if (igSelectable_Bool(a->bones[b].name, strcmp(a->bones[b].name, c->focus_bone) == 0, 0, V2(0, 0))) {
                        snprintf(c->focus_bone, sizeof c->focus_bone, "%s", a->bones[b].name);
                        undo_push(app, N_("Osso de foco"));
                    }
                    igPopID();
                }
                igEndCombo();
            }
        }
        igBeginDisabled(c->focus_object[0] != 0);
        ui_panel_push_pad(igGetFrameHeight() + igGetStyle()->ItemSpacing.x);
        ui_prop_float(TR("Distância do foco"), &c->focus_distance, 0.02f, 0.0f, 100000.0f, "%.3f m");
        edited(app, N_("Distância do foco"));
        ui_panel_pop_pad(igGetFrameHeight() + igGetStyle()->ItemSpacing.x);
        igSameLine(0.0f, -1.0f);
        if (ui_icon_button("##pickfocus", ICON_CAM_EYEDROPPER, app->cam_pick == CAM_PICK_DISTANCE,
                           TR("Conta-gotas: clique numa superfície da vista para focar nela")))
            app_camera_pick_begin(app, CAM_PICK_DISTANCE);
        igEndDisabled();
        igSeparatorText(TR("Abertura"));
        ui_prop_float(TR("F-stop"), &c->fstop, 0.02f, 0.1f, 128.0f, "f/%.2f");
        edited(app, N_("F-stop"));
        ui_prop_int(TR("Lâminas"), &c->blades, 0.1f, 0, 16, "%d");
        edited(app, N_("Lâminas da abertura"));
        float rot = c->blade_rotation * CAM_DEG;
        if (ui_prop_float(TR("Rotação"), &rot, 0.5f, -180.0f, 180.0f, "%.1f°")) c->blade_rotation = rot / CAM_DEG;
        edited(app, N_("Rotação da abertura"));
        ui_prop_float(TR("Proporção"), &c->aperture_ratio, 0.01f, 0.01f, 10.0f, "%.3f");
        ui_tooltip(TR("Proporção acima de 1: bokeh oval de lente anamórfica"), -1);
        edited(app, N_("Proporção da abertura"));
        // The sharp range (the acceptable circle of confusion) and the blur
        float f = scene_camera_focus(s, o), nr, fr;
        camera_dof_limits(c, o->cam_lens_mm, f, &nr, &fr);
        if (c->type == CAM_PANO) igTextDisabled(TR("Foco %.2f m"), f);
        else if (isinf(fr)) igTextDisabled(TR("Nítido de %.2f m ao infinito (foco %.2f m)"), nr, f);
        else igTextDisabled(TR("Nítido de %.2f a %.2f m (foco %.2f m)"), nr, fr, f);
        ui_prop_float(TR("Círculo de confusão"), &c->coc_mm, 0.001f, 0.0f, 1.0f, c->coc_mm > 0.0f ? "%.3f mm" : TR("auto"));
        edited(app, N_("Círculo de confusão"));
        ui_tooltip(TR("O desfoque que ainda parece nítido, para os limites da profundidade de campo na vista (0: a "
                      "diagonal do sensor / 1442, 0,03 mm no full frame)"),
                   -1);
    }
    ui_panel_end();
    if (dof != c->use_dof) {
        c->use_dof = dof;
        undo_push(app, N_("Profundidade de campo"));
    }

    if (ui_panel_begin("##cam_display", TR("Exibição na viewport"), false, NULL)) {
        ui_prop_float(TR("Tamanho"), &c->display_size, 0.01f, 0.01f, 1000.0f, "%.2f m");
        edited(app, N_("Tamanho da câmera"));
        static const struct { uint32_t bit; const char* label; } flags[] = {
            { CAM_SHOW_LIMITS, N_("Limites") },          { CAM_SHOW_NAME, N_("Nome") },
            { CAM_SHOW_FOCUS_PLANE, N_("Plano de foco") }, { CAM_SHOW_DOF_LIMITS, N_("Limites da profundidade de campo") },
            { CAM_SHOW_SAFE, N_("Áreas seguras") },       { CAM_SHOW_SAFE_CENTER, N_("Áreas seguras 4:3") },
            { CAM_SHOW_PASSEPARTOUT, N_("Passepartout") },
        };
        for (size_t i = 0; i < sizeof flags / sizeof flags[0]; i++) {
            bool on = (c->flags & flags[i].bit) != 0;
            if (ui_prop_check(TR(flags[i].label), &on)) {
                c->flags = on ? c->flags | flags[i].bit : c->flags & ~flags[i].bit;
                undo_push(app, N_("Exibição da câmera"));
            }
        }
        if (c->flags & CAM_SHOW_PASSEPARTOUT) {
            ui_prop_slider_float(TR("Opacidade"), &c->passepartout_alpha, 0.0f, 1.0f, "%.2f");
            edited(app, N_("Passepartout"));
        }
        igSeparatorText(TR("Guias de composição"));
        static const struct { uint32_t bit; const char* label; } guides[] = {
            { CAM_GUIDE_THIRDS, N_("Terços") },
            { CAM_GUIDE_GOLDEN, N_("Proporção áurea") },
            { CAM_GUIDE_GOLDEN_TRI_A, N_("Triângulo áureo A") },
            { CAM_GUIDE_GOLDEN_TRI_B, N_("Triângulo áureo B") },
            { CAM_GUIDE_HARMONY_TRI_A, N_("Triângulo harmônico A") },
            { CAM_GUIDE_HARMONY_TRI_B, N_("Triângulo harmônico B") },
            { CAM_GUIDE_CENTER, N_("Centro") },
            { CAM_GUIDE_CENTER_DIAG, N_("Diagonais") },
        };
        for (size_t i = 0; i < sizeof guides / sizeof guides[0]; i++) {
            bool on = (c->guides & guides[i].bit) != 0;
            if (ui_prop_check(TR(guides[i].label), &on)) {
                c->guides = on ? c->guides | guides[i].bit : c->guides & ~guides[i].bit;
                undo_push(app, N_("Guias de composição"));
            }
        }
        if (c->flags & (CAM_SHOW_SAFE | CAM_SHOW_SAFE_CENTER)) {
            igSeparatorText(TR("Áreas seguras (da cena)"));
            SafeAreas* sa = &s->safe_areas;
            ui_prop_float(TR("Título X"), &sa->title[0], 0.002f, 0.0f, 1.0f, "%.3f");
            edited(app, N_("Áreas seguras"));
            ui_prop_float(TR("Título Y"), &sa->title[1], 0.002f, 0.0f, 1.0f, "%.3f");
            edited(app, N_("Áreas seguras"));
            ui_prop_float(TR("Ação X"), &sa->action[0], 0.002f, 0.0f, 1.0f, "%.3f");
            edited(app, N_("Áreas seguras"));
            ui_prop_float(TR("Ação Y"), &sa->action[1], 0.002f, 0.0f, 1.0f, "%.3f");
            edited(app, N_("Áreas seguras"));
        }
    }
    ui_panel_end();
    igSpacing();
    if (igButton(TR("Ver pela câmera (Numpad 0)"), V2(-1, 0))) app_view_camera_key(app);
    if (igButton(TR("Alinhar câmera à vista (Ctrl+Alt+Numpad 0)"), V2(-1, 0))) app_camera_to_view(app);
    int rc = render_find_camera(s);
    if (rc != s->active && rc >= 0 && rc == markers_camera_at(s, s->frame_current) && shots_camera_at(s, s->frame_current) < 0)
        igTextDisabled(TR("Neste quadro a cena filma pela câmera %s (marcador da linha do tempo)."), s->objects[rc].name);
    else if (rc != s->active) igTextDisabled(TR("A renderização usa outra câmera (a primeira da cena)."));
}

// --- The camera view's overlays -----------------------------------------------------------------------------------

static void safe_rect(ImDrawList* dl, float x0, float y0, float x1, float y1, const float m[2], ImU32 col, float th) {
    float hx = (x1 - x0) * 0.5f, hy = (y1 - y0) * 0.5f;
    ImDrawList_AddRect(dl, V2(x0 + m[0] * hx, y0 + m[1] * hy), V2(x1 - m[0] * hx, y1 - m[1] * hy), col, 0.0f, th, 0);
}

void ui_camera_view_overlay(App* app, ImDrawList* dl, const OverlayVis* vis) {
    View3D* v = &app->view;
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    int ci = app_camera_of_view(app);
    if (v->camera_view && v->frame_w > 1.0f && v->frame_h > 1.0f && ci >= 0) {
        const Object* co = &s->objects[ci];
        const CameraSettings* c = &co->cam;
        float cx = v->frame_cx, cy = v->frame_cy; // the frame's center (the camera view's zoom and pan move it)
        float x0 = floorf(cx - v->frame_w * 0.5f + 0.5f), x1 = floorf(cx + v->frame_w * 0.5f + 0.5f);
        float y0 = floorf(cy - v->frame_h * 0.5f + 0.5f), y1 = floorf(cy + v->frame_h * 0.5f + 0.5f);
        // Passepartout: darkens outside the render frame (Blender's passepartout alpha)
        if (c->flags & CAM_SHOW_PASSEPARTOUT) {
            ImU32 shade = COL32(0, 0, 0, (int)(255.0f * fminf(fmaxf(c->passepartout_alpha, 0.0f), 1.0f)));
            // clamped to the view: zoomed in through the camera the frame can be larger than the view
            float vx0 = v->x, vy0 = v->y, vx1 = v->x + v->w, vy1 = v->y + v->h;
            float cy0 = fminf(fmaxf(y0, vy0), vy1), cy1 = fminf(fmaxf(y1, vy0), vy1);
            float cx0 = fminf(fmaxf(x0, vx0), vx1), cx1 = fminf(fmaxf(x1, vx0), vx1);
            if (cy0 > vy0) ImDrawList_AddRectFilled(dl, V2(vx0, vy0), V2(vx1, cy0), shade, 0.0f, 0);
            if (cy1 < vy1) ImDrawList_AddRectFilled(dl, V2(vx0, cy1), V2(vx1, vy1), shade, 0.0f, 0);
            if (cx0 > vx0 && cy1 > cy0) ImDrawList_AddRectFilled(dl, V2(vx0, cy0), V2(cx0, cy1), shade, 0.0f, 0);
            if (cx1 < vx1 && cy1 > cy0) ImDrawList_AddRectFilled(dl, V2(cx1, cy0), V2(vx1, cy1), shade, 0.0f, 0);
        }
        ImDrawList_AddRect(dl, V2(x0, y0), V2(x1, y1), COL32(20, 20, 20, 255), 0.0f, 1.5f * sc, 0);
        if (vis && vis->camera_guides) {
            ImU32 gcol = COL32(230, 230, 230, 150);
            float seg[24][4];
            int n = camera_guide_lines(c->guides, (x1 - x0) / fmaxf(y1 - y0, 1.0f), seg, 24);
            for (int i = 0; i < n; i++)
                ImDrawList_AddLine(dl, V2(x0 + seg[i][0] * (x1 - x0), y0 + seg[i][1] * (y1 - y0)),
                                   V2(x0 + seg[i][2] * (x1 - x0), y0 + seg[i][3] * (y1 - y0)), gcol, 1.0f * sc);
            ImU32 scol = COL32(255, 255, 255, 110);
            if (c->flags & CAM_SHOW_SAFE) {
                safe_rect(dl, x0, y0, x1, y1, s->safe_areas.title, scol, 1.0f * sc);
                safe_rect(dl, x0, y0, x1, y1, s->safe_areas.action, scol, 1.0f * sc);
            }
            if ((c->flags & CAM_SHOW_SAFE_CENTER) && (x1 - x0) > (y1 - y0) * 4.0f / 3.0f) {
                float w43 = (y1 - y0) * 4.0f / 3.0f, mx = (x0 + x1) * 0.5f;
                ImU32 ccol = COL32(255, 200, 120, 110);
                safe_rect(dl, mx - w43 * 0.5f, y0, mx + w43 * 0.5f, y1, s->safe_areas.title_center, ccol, 1.0f * sc);
                safe_rect(dl, mx - w43 * 0.5f, y0, mx + w43 * 0.5f, y1, s->safe_areas.action_center, ccol, 1.0f * sc);
            }
            if (c->flags & CAM_SHOW_NAME)
                ImDrawList_AddText_Vec2(dl, V2(x0 + 4.0f * sc, y0 - igGetTextLineHeight() - 3.0f * sc), g_theme.viewport_text,
                                        co->name, NULL);
            if (c->use_dof) { // the depth of field's numbers in the frame's corner
                float f = scene_camera_focus(s, co), nr, fr;
                camera_dof_limits(c, co->cam_lens_mm, f, &nr, &fr);
                char txt[160];
                if (c->type == CAM_ORTHO) snprintf(txt, sizeof txt, TR("f/%.1f   foco %.2f m"), c->fstop, f);
                else if (isinf(fr)) snprintf(txt, sizeof txt, TR("%.0f mm  f/%.1f   foco %.2f m   nítido %.2f m – ∞"), co->cam_lens_mm, c->fstop, f, nr);
                else snprintf(txt, sizeof txt, TR("%.0f mm  f/%.1f   foco %.2f m   nítido %.2f – %.2f m"), co->cam_lens_mm, c->fstop, f, nr, fr);
                ImDrawList_AddText_Vec2(dl, V2(x0 + 4.0f * sc, y1 + 3.0f * sc), g_theme.viewport_text, txt, NULL);
            }
        }
    }
    // The focus handle (dragged along the camera's axis; app_camera.c)
    float hx, hy;
    if (ci >= 0 && app_camera_focus_handle(app, ci, &hx, &hy)) {
        ImGuiIO* io = igGetIO_Nil();
        bool hot = app->cam_focus_drag || (fabsf(io->MousePos.x - hx) < 9.0f * sc && fabsf(io->MousePos.y - hy) < 9.0f * sc);
        ImU32 col = hot ? COL32(220, 150, 255, 255) : COL32(180, 90, 240, 230);
        float r = (hot ? 7.5f : 6.0f) * sc;
        ImDrawList_AddCircleFilled(dl, V2(hx, hy), r, COL32(40, 10, 60, 160), 24);
        ImDrawList_AddCircle(dl, V2(hx, hy), r, col, 24, 2.0f * sc);
        ImDrawList_AddLine(dl, V2(hx - r * 0.5f, hy), V2(hx + r * 0.5f, hy), col, 1.5f * sc);
        ImDrawList_AddLine(dl, V2(hx, hy - r * 0.5f), V2(hx, hy + r * 0.5f), col, 1.5f * sc);
        if (hot || app->cam_focus_drag) {
            char txt[64];
            snprintf(txt, sizeof txt, TR("Foco %.2f m"), scene_camera_focus(s, &s->objects[ci]));
            ImDrawList_AddText_Vec2(dl, V2(hx + r + 4.0f * sc, hy - igGetTextLineHeight() * 0.5f), col, txt, NULL);
            if (!app->cam_focus_drag) ui_tooltip(TR("Arraste para mover o foco (Ctrl: 0,1 m; Shift: fino)"), -1);
        }
    }
}

// Rows of the Overlays popover's Camera section and the Gizmos popover (ui_overlays.c).
void ui_camera_overlay_rows(App* app, View3D* v) {
    (void)app;
    igCheckbox(TR("Plano de foco"), &v->ov.camera_focus);
    ui_tooltip(TR("O plano roxo na distância do foco das câmeras com profundidade de campo: mostra onde a imagem fica nítida"), -1);
    igCheckbox(TR("Limites da profundidade de campo"), &v->ov.camera_dof_limits);
    ui_tooltip(TR("Onde o desfoque passa do círculo de confusão aceitável, perto e longe do foco"), -1);
    igCheckbox(TR("Guias da câmera"), &v->ov.camera_guides);
    ui_tooltip(TR("Guias de composição, áreas seguras e nome da câmera ao olhar por ela"), -1);
}

void ui_camera_gizmo_rows(App* app, View3D* v) {
    (void)app;
    igCheckbox(TR("Foco"), &v->gz.camera_focus);
    ui_tooltip(TR("Arraste o foco da câmera ao longo do eixo dela na vista"), -1);
}
