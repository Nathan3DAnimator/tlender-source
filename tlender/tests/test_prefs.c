// Keymap, preferences file, camera/light picking and the transform manipulators (included by test_core.c).
#include "camera_view.h"
#include "keymap.h"
#include "manip.h"
#include "prefs.h"
#include "screen.h"

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

static void test_keymap(void) {
    printf("atalhos (keymap)\n");
    KmChord c;
    CHECK(keymap_parse_chord("Ctrl+Shift+Z", &c) && c.key == ImGuiKey_Z && c.mods == (KM_MOD_CTRL | KM_MOD_SHIFT),
          "Ctrl+Shift+Z lido (tecla %d, mods %d)", c.key, c.mods);
    CHECK(keymap_parse_chord("Ctrl+Alt+Keypad0", &c) && c.key == ImGuiKey_Keypad0 && c.mods == (KM_MOD_CTRL | KM_MOD_ALT),
          "Ctrl+Alt+Keypad0 lido");
    CHECK(keymap_parse_chord("Ctrl+Comma", &c) && c.key == ImGuiKey_Comma, "Ctrl+Comma lido");
    CHECK(!keymap_parse_chord("Ctrl+Nada", &c) && !keymap_parse_chord("Z+Ctrl", &c), "nomes inválidos recusados");
    CHECK(keymap_parse_chord("", &c) && c.key == 0, "vazio = sem atalho");
    char text[64];
    keymap_parse_chord("Shift+F12", &c);
    keymap_format_chord(c, text, sizeof text);
    CHECK(strcmp(text, "Shift+F12") == 0, "formato do arquivo (obtido \"%s\")", text);
    keymap_parse_chord("Keypad7", &c);
    keymap_display_chord(c, text, sizeof text);
    CHECK(strcmp(text, "Numpad 7") == 0, "nome na interface (obtido \"%s\")", text);

    Keymap km;
    keymap_default(&km);
    bool clean = true;
    for (int a = 0; a < KM_ACTION_COUNT; a++)
        for (int s = 0; s < KM_SLOTS; s++)
            if (keymap_conflict(&km, (KmAction)a, s, NULL) >= 0) {
                clean = false;
                printf("    conflito: %s\n", keymap_action_id((KmAction)a));
            }
    CHECK(clean, "atalhos padrão sem conflitos");
    CHECK(km.chord[KM_REDO][1].key == ImGuiKey_Y && km.chord[KM_REDO][1].mods == KM_MOD_CTRL, "Refazer tem Ctrl+Y no 2º slot");
    // X is Delete in the viewport and Delete Keys in the timeline: different contexts, no conflict.
    CHECK(km.chord[KM_DELETE][0].key == km.chord[KM_TL_DELETE_KEYS][0].key, "X na viewport e na linha do tempo");
    km.chord[KM_EXTRUDE][0] = km.chord[KM_GRAB][0]; // E -> G: both live in the viewport in Edit Mode
    int other_slot = -1;
    CHECK(keymap_conflict(&km, KM_EXTRUDE, 0, &other_slot) == KM_GRAB && other_slot == 0, "conflito detectado");
    CHECK(!keymap_is_default(&km, KM_EXTRUDE), "ação alterada não é padrão");
    keymap_reset_action(&km, KM_EXTRUDE);
    CHECK(keymap_is_default(&km, KM_EXTRUDE) && keymap_conflict(&km, KM_EXTRUDE, 0, NULL) < 0, "restaurar o padrão");
}

static void test_prefs_file(void) {
    printf("preferências (userpref.ini)\n");
    const char* path = "test_userpref.ini";
    Prefs a, b;
    prefs_default(&a);
    a.resolution_scale = 1.25f;
    a.theme = THEME_BLENDER_LIGHT;
    a.emulate_numpad = true;
    a.invert_zoom = true;
    a.autosave_minutes = 7;
    a.gizmo_size = 110.0f;
    keymap_parse_chord("Ctrl+Shift+E", &a.keymap.chord[KM_EXTRUDE][0]);
    keymap_parse_chord("Alt+E", &a.keymap.chord[KM_EXTRUDE][1]);
    a.keymap.chord[KM_HIDE][0].key = 0; // unbound
    CHECK(prefs_save(&a, path), "salvar");
    prefs_default(&b);
    CHECK(prefs_load(&b, path), "abrir");
    CHECK(fabsf(b.resolution_scale - 1.25f) < 1e-4f && b.theme == THEME_BLENDER_LIGHT && b.emulate_numpad && b.invert_zoom &&
              b.autosave_minutes == 7 && b.gizmo_size == 110.0f,
          "valores lidos de volta");
    bool same = true; // field by field: KmChord has padding bytes
    for (int k = 0; k < KM_ACTION_COUNT; k++)
        for (int s = 0; s < KM_SLOTS; s++)
            same &= a.keymap.chord[k][s].key == b.keymap.chord[k][s].key && a.keymap.chord[k][s].mods == b.keymap.chord[k][s].mods;
    CHECK(same, "atalhos lidos de volta (incluindo slot vazio e 2º slot)");

    // Values out of range are clamped; unknown keys and bad chords are ignored.
    FILE* f = tl_fopen(path, "wb");
    fprintf(f, "resolution_scale = 9\ntheme = 42\nfuture_option = 1\nkey.GRAB = Ctrl+Nada\nkey.NOT_AN_ACTION = A\n");
    fclose(f);
    prefs_default(&b);
    CHECK(prefs_load(&b, path), "abrir arquivo com erros");
    CHECK(b.resolution_scale == 3.0f && b.theme == THEME_BLENDER_DARK, "valores fora do intervalo corrigidos");
    CHECK(b.keymap.chord[KM_GRAB][0].key == ImGuiKey_G, "atalho inválido mantém o padrão");
    tl_remove_file(path);
    prefs_default(&b);
    CHECK(!prefs_load(&b, path) && b.resolution_scale == 1.0f, "arquivo ausente: padrões");
}

static void test_gizmo_picking(void) {
    printf("seleção de câmera e luz pelo desenho\n");
    static Scene s;
    scene_init_default(&s);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1920, 1080, 1, 1);
    view3d_update(&v);
    int cam = -1, light = -1;
    for (int i = 0; i < s.object_count; i++) {
        if (s.objects[i].type == OBJ_CAMERA) cam = i;
        if (s.objects[i].type == OBJ_LIGHT) light = i;
    }
    CHECK(cam >= 0 && light >= 0, "cena padrão tem câmera e luz");
    if (cam < 0 || light < 0) return;
    float sx, sy;
    CHECK(view3d_project(&v, s.objects[light].loc, &sx, &sy) && view3d_pick(&v, &s, sx, sy) == light, "luz pelo centro");
    // A point on the camera frame (the one drawn: lens, sensor, aspect, display size) and one just beside the wire.
    vec3 q[4], origin, tri[3];
    camera_display_shape(&s, cam, q, &origin, tri, NULL);
    vec3 corner = q[0], mid = v3_scale(v3_add(v3_add(q[0], q[1]), v3_add(q[2], q[3])), 0.25f);
    CHECK(view3d_project(&v, mid, &sx, &sy) && view3d_pick(&v, &s, sx, sy) == cam, "câmera pelo meio do quadro");
    CHECK(view3d_project(&v, corner, &sx, &sy) && view3d_pick_ex(&v, &s, sx + 8.0f, sy + 8.0f, 12.0f) == cam,
          "câmera perto do fio, dentro da tolerância");
    CHECK(view3d_pick_ex(&v, &s, sx + 40.0f, sy + 40.0f, 12.0f) != cam, "longe do fio não pega a câmera");
    // the middle of the line from the camera to a corner of its frame
    CHECK(view3d_project(&v, v3_scale(v3_add(origin, q[2]), 0.5f), &sx, &sy) && view3d_pick(&v, &s, sx, sy) == cam,
          "câmera pela linha até o quadro");
    // Lights by their drawn shape (tlender-reports #161: an area light was only picked near its center)
    Object* lo = &s.objects[light];
    vec3 keep = lo->loc;
    int keep_type = lo->light_type;
    lo->loc = v3(0.0f, 0.0f, 4.0f);
    lo->light_type = LIGHT_AREA;
    lo->light_shape = AREA_SQUARE;
    lo->light_size = 3.0f;
    vec3 edge = mat4_mul_point(object_matrix(lo), v3(1.5f, 0.0f, 0.0f)); // the middle of the square's right side
    CHECK(view3d_project(&v, edge, &sx, &sy) && view3d_pick(&v, &s, sx, sy) == light, "luz de área pela borda do quadrado");
    vec3 inside = mat4_mul_point(object_matrix(lo), v3(0.9f, 0.9f, 0.0f));
    CHECK(view3d_project(&v, inside, &sx, &sy) && view3d_pick(&v, &s, sx, sy) == light, "luz de área por dentro do quadrado");
    lo->light_type = LIGHT_SPOT;
    lo->light_spot_size = TL_DEG2RAD(45.0f);
    float r = 2.0f * tanf(TL_DEG2RAD(22.5f));
    vec3 rim = mat4_mul_point(object_matrix(lo), v3(r, 0.0f, -2.0f)); // the cone's base
    CHECK(view3d_project(&v, rim, &sx, &sy) && view3d_pick(&v, &s, sx, sy) == light, "spot pela base do cone");
    lo->light_type = LIGHT_SUN;
    vec3 dir = mat4_mul_point(object_matrix(lo), v3(0.0f, 0.0f, -2.5f));
    CHECK(view3d_project(&v, dir, &sx, &sy) && view3d_pick(&v, &s, sx, sy) == light, "sol pela linha de direção");
    lo->light_type = keep_type;
    lo->loc = keep;
    // Looking through the camera (Numpad 0): the camera's own frame covers the view but must not win the click.
    View3D cv = v;
    mat4 cm = object_matrix(&s.objects[cam]);
    vec3 fwd = v3_scale(v3_norm(v3(cm.m[8], cm.m[9], cm.m[10])), -1.0f);
    view3d_enter_camera(&cv, s.objects[cam].loc, fwd, 0.4f, 0.225f);
    view3d_update(&cv);
    CHECK(view3d_project(&cv, v3(0, 0, 0), &sx, &sy) && view3d_pick(&cv, &s, sx, sy) == 0,
          "vista da câmera: o cubo é escolhido (obtido %d)", view3d_pick(&cv, &s, sx, sy));
    CHECK(view3d_pick(&cv, &s, cv.x + 5.0f, cv.y + 5.0f) < 0, "vista da câmera: canto vazio não escolhe a câmera");
    int segs = view3d_gizmo_segments(OBJ_CAMERA, NULL, 0);
    CHECK(segs == 0, "contagem limitada pelo máximo");
    vec3 pts[2 * 96];
    CHECK(view3d_gizmo_segments(OBJ_CAMERA, pts, 96) == 11 && view3d_gizmo_segments(OBJ_LIGHT, pts, 96) == 72,
          "segmentos dos desenhos de câmera (11) e luz (72)");
    scene_clear(&s);
}

// Screen point of pivot + dir * t (world units).
static bool proj_along(const View3D* v, vec3 pivot, vec3 dir, float t, float* x, float* y) {
    return view3d_project(v, v3_add(pivot, v3_scale(dir, t)), x, y);
}

static void manip_drag(View3D* v, const Manip* g, ManipPart part, float x0, float y0, float x1, float y1, bool snap) {
    view3d_modal_begin(v, manip_part_mode(part), g->pivot, x0, y0);
    manip_drag_begin(v, g, part, x0, y0);
    manip_drag_update(v, x1, y1, snap);
}

static void test_manipulators(void) {
    printf("manipuladores (mover, rotacionar, escalar)\n");
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1920, 1080, 1, 1);
    view3d_update(&v);
    vec3 world[3] = { v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1) };
    vec3 pivot = v3(0.5f, -0.3f, 0.2f);
    Manip g;
    CHECK(manip_setup(&g, &v, MANIP_MOVE, pivot, world, 75.0f, 9.0f), "manipulador de mover montado");
    float x, y, x1, y1;
    CHECK(manip_hit(&g, &v, g.cx + 2.0f, g.cy - 3.0f) == MP_MOVE_VIEW, "bola central: mover livre");
    manip_point(&g, &v, 0.8f, 0, 0, &x, &y);
    CHECK(manip_hit(&g, &v, x + 4.0f, y + 4.0f) == MP_MOVE_X, "seta X perto do fio");
    manip_point(&g, &v, 0.42f, 0.42f, 0, &x, &y);
    CHECK(manip_hit(&g, &v, x, y) == MP_MOVE_XY, "quadrado do plano XY");
    CHECK(manip_hit(&g, &v, g.cx + 400.0f, g.cy) == MP_NONE, "longe não pega nada");

    // Arrow drag: the grabbed point stays under the mouse, only along X.
    proj_along(&v, pivot, world[0], 0.8f * g.unit, &x, &y);
    proj_along(&v, pivot, world[0], 0.8f * g.unit + 1.0f, &x1, &y1);
    manip_drag(&v, &g, MP_MOVE_X, x, y, x1 + 7.0f, y1 - 5.0f, false); // off the axis line: still only X
    CHECK(fabsf(v.xf_delta.x - 1.0f) < 0.08f && fabsf(v.xf_delta.y) < 1e-6f && fabsf(v.xf_delta.z) < 1e-6f,
          "seta X move só em X (%.3f %.3f %.3f)", v.xf_delta.x, v.xf_delta.y, v.xf_delta.z);
    manip_drag(&v, &g, MP_MOVE_X, x, y, x1 + 7.0f, y1 - 5.0f, true);
    CHECK(fabsf(v.xf_delta.x - roundf(v.xf_delta.x * 10.0f) / 10.0f) < 1e-5f, "Ctrl: incrementos de 0,1 m");
    view3d_modal_finish(&v);
    // Plane drag: exact ray/plane hit, Z untouched.
    manip_point(&g, &v, 0.42f, 0.42f, 0, &x, &y);
    manip_drag(&v, &g, MP_MOVE_XY, x, y, x + 60.0f, y + 25.0f, false);
    CHECK(fabsf(v.xf_delta.z) < 1e-5f && v3_len(v.xf_delta) > 0.1f, "plano XY não mexe em Z");
    view3d_modal_finish(&v);
    // Local orientation: the X arrow follows the object's X (here world Y).
    vec3 local[3] = { v3(0, 1, 0), v3(-1, 0, 0), v3(0, 0, 1) };
    manip_setup(&g, &v, MANIP_MOVE, pivot, local, 75.0f, 9.0f);
    proj_along(&v, pivot, local[0], 0.8f * g.unit, &x, &y);
    proj_along(&v, pivot, local[0], 0.8f * g.unit + 0.5f, &x1, &y1);
    CHECK(manip_hit(&g, &v, x, y) == MP_MOVE_X, "seta X local");
    manip_drag(&v, &g, MP_MOVE_X, x, y, x1, y1, false);
    CHECK(fabsf(v.xf_delta.y - 0.5f) < 0.05f && fabsf(v.xf_delta.x) < 1e-5f, "orientação local move no eixo do objeto");
    vec3 p = view3d_modal_apply_point(&v, pivot);
    CHECK(fabsf(p.y - (pivot.y + v.xf_delta.y)) < 1e-5f, "ponto movido pelo delta");
    view3d_modal_finish(&v);

    // Rotate: ring hit, a quarter turn about Z by dragging along the ring, trackball inside.
    CHECK(manip_setup(&g, &v, MANIP_ROTATE, pivot, world, 75.0f, 9.0f), "manipulador de rotação montado");
    vec3 d0 = v3_norm(v3(1, -1, 0)), d1 = v3_norm(v3(1, 1, 0));
    proj_along(&v, pivot, d0, g.unit, &x, &y);
    proj_along(&v, pivot, d1, g.unit, &x1, &y1);
    CHECK(manip_hit(&g, &v, x + 10.0f, y) == MP_ROT_Z, "anel Z com folga de 10 px");
    CHECK(manip_hit(&g, &v, g.cx, g.cy) == MP_ROT_TRACKBALL, "dentro dos anéis: trackball");
    CHECK(manip_hit(&g, &v, g.cx + g.lay.view_ring_r * g.size + 6.0f, g.cy) == MP_ROT_VIEW, "anel branco externo");
    manip_drag(&v, &g, MP_ROT_Z, x, y, x1, y1, false);
    vec3 r = mat4_mul_dir(v.xf_rot, v3(1, 0, 0));
    CHECK(fabsf(r.x) < 0.02f && fabsf(r.y - 1.0f) < 0.02f && fabsf(r.z) < 1e-4f, "anel Z: 90° (%.3f %.3f %.3f)", r.x, r.y,
          r.z);
    manip_drag_update(&v, x, y, false); // back to the start: no rotation left
    r = mat4_mul_dir(v.xf_rot, v3(1, 0, 0));
    CHECK(fabsf(r.x - 1.0f) < 1e-3f, "voltar ao início desfaz o giro");
    view3d_modal_finish(&v);
    manip_drag(&v, &g, MP_ROT_TRACKBALL, g.cx, g.cy, g.cx + 40.0f, g.cy, false);
    r = mat4_mul_dir(v.xf_rot, v3_scale(v.forward, -1.0f)); // the side facing the viewer moves right
    CHECK(v3_dot(r, v.right) > 0.3f, "trackball gira para o lado do mouse");
    view3d_modal_finish(&v);

    // Scale: the box follows the mouse, other axes stay.
    CHECK(manip_setup(&g, &v, MANIP_SCALE, pivot, world, 75.0f, 9.0f), "manipulador de escala montado");
    proj_along(&v, pivot, world[0], g.lay.box_at * g.unit, &x, &y);
    proj_along(&v, pivot, world[0], 2.0f * g.lay.box_at * g.unit, &x1, &y1);
    CHECK(manip_hit(&g, &v, x, y) == MP_SCALE_X, "caixa X");
    CHECK(manip_hit(&g, &v, g.cx, g.cy) == MP_SCALE_VIEW, "bola central: escala uniforme");
    manip_drag(&v, &g, MP_SCALE_X, x, y, x1, y1, false);
    vec3 sf = view3d_modal_scale_factors(&v);
    CHECK(sf.x > 1.8f && sf.x < 2.2f && sf.y == 1.0f && sf.z == 1.0f, "caixa X dobra só X (%.3f)", sf.x);
    p = view3d_modal_apply_point(&v, v3_add(pivot, v3(1, 1, 1)));
    CHECK(fabsf(p.x - (pivot.x + sf.x)) < 1e-4f && fabsf(p.y - (pivot.y + 1.0f)) < 1e-5f, "ponto escalado no eixo X");
    view3d_modal_finish(&v);

    // Top view: the Z arrow points at the viewer and hides; the XY square shows.
    view3d_axis_view(&v, 7, false);
    view3d_update(&v);
    manip_setup(&g, &v, MANIP_MOVE, pivot, world, 75.0f, 9.0f);
    CHECK(!manip_part_visible(&g, MP_MOVE_Z) && manip_part_visible(&g, MP_MOVE_XY) && !manip_part_visible(&g, MP_MOVE_YZ),
          "vista de topo: seta Z e plano YZ escondidos");
    CHECK(manip_setup(&g, &v, MANIP_ALL, pivot, world, 75.0f, 9.0f) && manip_part_visible(&g, MP_SCALE_X) &&
              !manip_part_visible(&g, MP_SCALE_VIEW),
          "Transformar: setas, anéis e caixas juntos");

    // R during a rotation (keyboard): trackball. 100 px to the right turn 1 rad around the view's up axis.
    view3d_modal_begin(&v, MODAL_ROTATE, pivot, 900, 500);
    view3d_modal_switch(&v, MODAL_ROTATE, 900, 500);
    CHECK(v.modal == MODAL_ROTATE && v.trackball, "R R: trackball");
    view3d_modal_compute(&v, 1000, 500, false);
    vec3 tb = mat4_mul_dir(v.xf_rot, v.right), expect = mat4_mul_dir(mat4_rot_axis(v.up, 1.0f), v.right);
    CHECK(v3_len(v3_sub(tb, expect)) < 1e-4f, "trackball: 100 px = 1 rad em torno do eixo de cima da vista");
    view3d_modal_switch(&v, MODAL_ROTATE, 1000, 500);
    CHECK(!v.trackball, "R de novo: rotação normal");
    view3d_modal_switch(&v, MODAL_SCALE, 1000, 500);
    CHECK(v.modal == MODAL_SCALE && !v.trackball, "S durante a rotação: escalar");
    view3d_modal_finish(&v);
}

// Areas of a workspace (screen.c): layout, split / close / join, borders and the text saved in userpref.ini.
static void test_screen(void) {
    printf("áreas (layout modular)\n");
    static Screen s;
    screen_init_layout(&s, 1000);
    CHECK(screen_area_count(&s) == 4, "Layout: 4 áreas (obtidas %d)", screen_area_count(&s));
    screen_layout(&s, 0, 30, 1600, 900, 4, 30, -1);
    float area = 0;
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (s.n[i].used && s.n[i].split == SPLIT_NONE) {
            area += s.n[i].w * s.n[i].h;
            for (int j = i + 1; j < SCREEN_MAX_NODES; j++) {
                const ScreenNode *a = &s.n[i], *b = &s.n[j];
                if (!b->used || b->split != SPLIT_NONE) continue;
                bool overlap = a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
                CHECK(!overlap, "áreas %d e %d não se sobrepõem", i, j);
            }
        }
    CHECK(area < 1600.0f * 900.0f && area > 1600.0f * 900.0f * 0.98f, "as áreas cobrem a janela menos as frestas");
    int view = screen_first_editor(&s, ED_VIEW3D), tl = screen_first_editor(&s, ED_TIMELINE);
    CHECK(view >= 0 && tl >= 0 && s.n[tl].y > s.n[view].y && fabsf(s.n[tl].x - s.n[view].x) < 0.5f,
          "linha do tempo embaixo da vista 3D");
    CHECK(screen_area_at(&s, s.n[view].x + 10, s.n[view].y + 10) == view, "área sob o mouse");

    // The gap right of the 3D view is the root's border; dragging it moves the split.
    float gx = s.n[view].x + s.n[view].w + 2, gy = s.n[view].y + 50;
    int b = screen_border_at(&s, gx, gy, 1.0f);
    CHECK(b == s.root, "fresta vertical: borda da divisão principal (obtida %d)", b);
    screen_drag_border(&s, b, 800, gy, 30);
    screen_layout(&s, 0, 30, 1600, 900, 4, 30, -1);
    CHECK(fabsf(s.n[view].x + s.n[view].w - 798.0f) < 1.5f, "arrastar a borda redimensiona (borda em %.1f)",
          s.n[view].x + s.n[view].w);
    CHECK(screen_border_at(&s, s.n[view].x + 10, s.n[view].y + 10, 1.0f) < 0, "dentro da área não há borda");

    // Text form round trip.
    char text[512], again[512];
    CHECK(screen_to_text(&s, text, sizeof text), "layout em texto: %s", text);
    static Screen t;
    CHECK(screen_from_text(&t, text, 2000) && screen_to_text(&t, again, sizeof again) && strcmp(text, again) == 0,
          "texto lido de volta igual: %s", again);
    CHECK(!screen_from_text(&t, "C0.5(VIEW_3D)", 2000) && !screen_from_text(&t, "C1.5(VIEW_3D)(OUTLINER)", 2000) &&
              !screen_from_text(&t, "(NADA)", 2000),
          "textos inválidos recusados");
    CHECK(screen_from_text(&t, "(OUTLINER)", 2000) && screen_area_count(&t) == 1 && t.n[t.root].editor == ED_OUTLINER,
          "uma área só");

    // Split, then close and join.
    int ids_before = s.n[view].area_id;
    int nb = screen_split(&s, view, SPLIT_COLS);
    CHECK(nb >= 0 && screen_area_count(&s) == 5 && s.n[nb].editor == ED_VIEW3D && s.n[nb].area_id != ids_before,
          "dividir: nova vista 3D ao lado");
    screen_layout(&s, 0, 30, 1600, 900, 4, 30, -1);
    CHECK(s.n[nb].x > s.n[view].x && fabsf(s.n[nb].y - s.n[view].y) < 0.5f, "a nova área fica à direita");
    CHECK(screen_close(&s, nb) && screen_area_count(&s) == 4 && screen_find_area(&s, ids_before) == view,
          "fechar devolve o espaço à vizinha");
    screen_layout(&s, 0, 30, 1600, 900, 4, 30, -1);
    CHECK(s.n[view].w > 700.0f, "a vizinha ocupa o lugar");
    int right = s.n[s.root].child[1];
    CHECK(screen_join(&s, s.root, 0) && screen_area_count(&s) == 2 && screen_first_editor(&s, ED_OUTLINER) < 0 &&
              !s.n[right].used,
          "juntar mantendo a esquerda remove o Outliner e as Propriedades");
    screen_layout(&s, 0, 30, 1600, 900, 4, 30, s.n[view].area_id);
    CHECK(s.n[view].w == 1600.0f && s.n[tl].w == 0.0f, "área maximizada ocupa tudo");
    int last = screen_first_editor(&s, ED_VIEW3D);
    CHECK(screen_close(&s, tl) && !screen_close(&s, last), "a última área não fecha");
}
