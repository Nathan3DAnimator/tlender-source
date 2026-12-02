// Interaction U1 (tlender_tests contas): math with units in number fields (num_expr.h), the values typed during
// G / R / S (numinput.h and view3d_modal_numinput), the continuous grab's wrap, the drag toggle's path, the Outliner's
// Shift+click range, the camera view's zoom and pan, the output path's folder and the Continuous Grab preference.
#include "collection.h"
#include "imageout.h"
#include "manip.h"
#include "num_expr.h"
#include "numinput.h"
#include "prefs.h"
#include "ui_drag.h"
#include "view3d.h"

static bool near_d(double a, double b, double eps) { return fabs(a - b) <= eps * (1.0 + fabs(b)); }

static double eval_in(const char* text, NumUnit u, bool* ok) {
    double v = 0.0;
    char err[200];
    *ok = num_expr_eval(text, u, 10.0f, &v, err, sizeof err);
    return v;
}

static void check_eval(const char* text, const char* fmt, double expect, const char* what) {
    bool ok;
    double v = eval_in(text, num_unit_from_format(fmt), &ok);
    char msg[256];
    snprintf(msg, sizeof msg, "%s: \"%s\" em \"%s\" = %g (deu %g)", what, text, fmt, expect, v);
    CHECK(ok && near_d(v, expect, 2e-6), msg);
}

static void check_fail(const char* text, const char* fmt, const char* what) {
    bool ok;
    eval_in(text, num_unit_from_format(fmt), &ok);
    char msg[256];
    snprintf(msg, sizeof msg, "%s: \"%s\" em \"%s\" é recusado", what, text, fmt);
    CHECK(!ok, msg);
}

static void test_num_units(void) {
    printf("Contas nos campos: unidades do formato\n");
    NumUnit u = num_unit_from_format("%.3f m");
    CHECK(u.kind == NUMU_LENGTH && u.scale == 1.0, "\"%.3f m\": metros");
    u = num_unit_from_format("%.2f mm");
    CHECK(u.kind == NUMU_LENGTH && near_d(u.scale, 0.001, 1e-12), "\"%.2f mm\": milímetros");
    u = num_unit_from_format("%.1f\xC2\xB0");
    CHECK(u.kind == NUMU_ANGLE, "\"%.1f°\": graus");
    CHECK(num_unit_from_format("%.1f ms").kind == NUMU_TIME && num_unit_from_format("%.3f s").kind == NUMU_TIME, "tempo");
    CHECK(num_unit_from_format("%.3f kg").kind == NUMU_MASS, "massa");
    CHECK(num_unit_from_format("%.3f m/s").kind == NUMU_VELOCITY, "velocidade");
    CHECK(num_unit_from_format("%.1f %%").kind == NUMU_NONE && num_unit_from_format("%d").kind == NUMU_NONE &&
              num_unit_from_format("%.0f px").kind == NUMU_NONE && num_unit_from_format(NULL).kind == NUMU_NONE,
          "porcentagem, inteiros e pixels: sem unidade");
    CHECK(num_unit_from_format("Quadro %d").kind == NUMU_NONE, "texto antes do número");
}

static void test_num_expr(void) {
    printf("Contas nos campos: expressões (como o Blender)\n");
    check_eval("2*3", "%.3f", 6, "multiplicação");
    check_eval("10 - 2.5", "%.3f", 7.5, "subtração");
    check_eval("90/4", "%.1f\xC2\xB0", 22.5, "divisão");
    check_eval("1 + 2 * 3", "%.3f", 7, "precedência");
    check_eval("(1 + 2) * 3", "%.3f", 9, "parênteses");
    check_eval("2**3", "%.3f", 8, "potência");
    check_eval("-2**2", "%.3f", -4, "menos unário abaixo da potência (Python)");
    check_eval("7 // 2", "%d", 3, "divisão inteira");
    check_eval("7 % 4", "%d", 3, "resto");
    check_eval("sqrt(2)", "%.4f", 1.41421356, "sqrt");
    check_eval("sin(pi/2)", "%.4f", 1, "sin e pi");
    check_eval("max(1, 4, 2) + min(3, 5)", "%.3f", 7, "max e min");
    check_eval("frame * 2", "%.3f", 20, "frame (o quadro atual)");
    check_eval("1e3", "%.3f", 1000, "expoente");
    check_eval(".5", "%.3f", 0.5, "ponto sem zero");
    // units
    check_eval("1m + 30cm", "%.3f m", 1.3, "metros + centímetros");
    check_eval("1m 30cm", "%.3f m", 1.3, "lado a lado somam (Blender)");
    check_eval("1m30cm", "%.3f m", 1.3, "sem espaço");
    check_eval("2cm", "%.2f mm", 20, "campo em mm: 2 cm = 20 mm");
    check_eval("2", "%.2f mm", 2, "número puro: a unidade do campo");
    check_eval("1ft 6in", "%.4f m", 0.4572, "pés e polegadas");
    check_eval("3'", "%.4f m", 0.9144, "pés com apóstrofo");
    check_eval("2km/4", "%.3f m", 500, "unidade e divisão");
    check_eval("-3cm", "%.3f m", -0.03, "negativo");
    check_eval("(1+2)m", "%.3f m", 3, "unidade depois do parêntese");
    check_eval("max(1m, 50cm)", "%.3f m", 1, "unidades dentro de função");
    check_eval("10mm * 3", "%.3f m", 0.03, "mm num campo em m");
    check_eval("45d", "%.1f\xC2\xB0", 45, "graus (d)");
    check_eval("45\xC2\xB0 + 45\xC2\xB0", "%.1f\xC2\xB0", 90, "graus (°)");
    check_eval("pi/2 rad", "%.1f\xC2\xB0", 90, "radianos convertidos");
    check_eval("1rad", "%.1f\xC2\xB0", 57.29577951, "1 rad");
    check_eval("1min 30s", "%.3f s", 90, "minutos e segundos");
    check_eval("500ms", "%.3f s", 0.5, "milissegundos num campo em s");
    check_eval("2lb", "%.3f kg", 0.90718474, "libras");
    check_eval("500g", "%.3f kg", 0.5, "gramas");
    check_eval("36km/h", "%.3f m/s", 10, "km/h");
    check_eval("2mm", "%.3f m", 0.002, "mm não é confundido com m");
    check_fail("2 max(1,3)", "%.3f m", "\"m\" de \"max\" não é metro");
    check_fail("2kg", "%.3f m", "unidade de outro tipo");
    check_fail("2m", "%.1f %%", "unidade num campo sem unidade");
    check_fail("1/0", "%.3f", "divisão por zero");
    check_fail("sqrt(-1)", "%.3f", "fora do domínio");
    check_fail("2 +", "%.3f", "expressão incompleta");
    check_fail("", "%.3f", "vazio");
    check_fail("abc", "%.3f", "nome desconhecido");
    check_fail("2zz", "%.3f m", "unidade desconhecida");
    const char* e = NULL;
    CHECK(num_expr_is_driver("#frame", &e) && strcmp(e, "frame") == 0, "\"#frame\": driver");
    CHECK(num_expr_is_driver("  # frame / 24", &e) && strcmp(e, "frame / 24") == 0, "espaços antes e depois do #");
    CHECK(!num_expr_is_driver("frame", &e) && !num_expr_is_driver("2#", &e), "sem # no começo: conta normal");
}

static void test_numinput(void) {
    printf("Números digitados no modal (NumInput)\n");
    NumInput n;
    numinput_reset(&n, 3, num_unit(NUMU_LENGTH, 1.0));
    double v;
    CHECK(!n.active && !numinput_value(&n, 0, &v, NULL, 0), "nada digitado: o mouse manda");
    numinput_char(&n, '2');
    CHECK(n.active && numinput_value(&n, 0, &v, NULL, 0) && v == 2.0, "2");
    numinput_char(&n, '.');
    numinput_char(&n, '5');
    CHECK(numinput_value(&n, 0, &v, NULL, 0) && v == 2.5, "2.5");
    numinput_char(&n, '-');
    CHECK(numinput_value(&n, 0, &v, NULL, 0) && v == -2.5, "'-' troca o sinal");
    char t[96];
    numinput_text(&n, 0, t, sizeof t);
    CHECK(strcmp(t, "[-2.5|]") == 0, "o cabeçalho mostra [-2.5|]");
    numinput_char(&n, '-');
    numinput_tab(&n, false);
    CHECK(n.idx == 1 && !numinput_typed(&n, 1), "Tab: o próximo valor");
    numinput_char(&n, '3');
    CHECK(numinput_value(&n, 1, &v, NULL, 0) && v == 3.0 && numinput_value(&n, 0, &v, NULL, 0) && v == 2.5, "Y = 3, X = 2.5");
    numinput_text(&n, 0, t, sizeof t);
    CHECK(strcmp(t, "2.5") == 0, "o que não está sendo digitado aparece sem cursor");
    numinput_tab(&n, true);
    CHECK(n.idx == 0, "Ctrl+Tab: o anterior");
    CHECK(!numinput_char(&n, 'x') && !numinput_char(&n, 'Z'), "no modo simples, X / Y / Z ficam com o modal");
    numinput_backspace(&n, false);
    numinput_backspace(&n, false);
    CHECK(numinput_value(&n, 0, &v, NULL, 0) && v == 2.0, "Backspace apaga um caractere");
    numinput_backspace(&n, true);
    CHECK(!numinput_typed(&n, 0) && n.active, "Ctrl+Backspace limpa o valor (o Y continua)");
    numinput_tab(&n, false);
    numinput_backspace(&n, false);
    CHECK(!n.active, "tudo apagado: o mouse volta a mandar");
    // the expression mode
    numinput_reset(&n, 3, num_unit(NUMU_LENGTH, 1.0));
    CHECK(numinput_char(&n, '='), "'=' abre a expressão");
    const char* expr = "1m+30cm";
    for (const char* p = expr; *p; p++) numinput_char(&n, (unsigned char)*p);
    CHECK(numinput_wants_letters(&n) && numinput_value(&n, 0, &v, NULL, 0) && near_d(v, 1.3, 1e-6), "=1m+30cm: 1.3 m");
    numinput_reset(&n, 1, num_unit(NUMU_ANGLE, 1.0));
    numinput_char(&n, '9');
    numinput_char(&n, '0');
    numinput_char(&n, '*');
    numinput_char(&n, '2');
    CHECK(n.expr && numinput_value(&n, 0, &v, NULL, 0) && v == 180.0, "90*2: um operador vira expressão (180°)");
    numinput_reset(&n, 1, num_unit(NUMU_ANGLE, 1.0));
    numinput_char(&n, '-');
    numinput_char(&n, '4');
    numinput_char(&n, '5');
    numinput_char(&n, '+');
    numinput_char(&n, '5');
    CHECK(numinput_value(&n, 0, &v, NULL, 0) && v == -40.0, "-45 depois +5: o sinal entra na expressão (-40)");
    numinput_reset(&n, 1, num_unit(NUMU_NONE, 1.0));
    numinput_char(&n, '4');
    numinput_char(&n, '/');
    CHECK(numinput_value(&n, 0, &v, NULL, 0) && v == 0.25, "'/' inverte (1/4)");
    numinput_reset(&n, 1, num_unit(NUMU_NONE, 1.0));
    numinput_char(&n, '=');
    for (const char* p = "2 +"; *p; p++) numinput_char(&n, (unsigned char)*p);
    char err[160] = "";
    CHECK(!numinput_value(&n, 0, &v, err, sizeof err) && err[0], "expressão incompleta: sem valor, com o erro");
    numinput_reset(&n, 1, num_unit(NUMU_NONE, 1.0));
    numinput_char(&n, ',');
    numinput_char(&n, '5');
    CHECK(numinput_value(&n, 0, &v, NULL, 0) && v == 0.5, "a vírgula do teclado vira ponto");
}

static void type_str(View3D* v, const char* s) {
    for (; *s; s++) numinput_char(&v->num, (unsigned char)*s);
}

static void test_modal_numinput(void) {
    printf("G / R / S com números digitados (view3d_modal_numinput)\n");
    static View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 800, 600, 1, 1);
    view3d_update(&v);
    vec3 p = v3(1, 0, 0);
    // G 2: two meters along X (no constraint: X, Y, Z of the orientation)
    view3d_modal_begin(&v, MODAL_GRAB, v3(0, 0, 0), 400, 300);
    view3d_modal_compute(&v, 450, 280, false);
    type_str(&v, "2");
    CHECK(view3d_modal_numinput(&v), "G 2: os números mandam");
    vec3 q = view3d_modal_apply_point(&v, p);
    CHECK(fabsf(q.x - 3) < 1e-5f && fabsf(q.y) < 1e-5f && fabsf(q.z) < 1e-5f, "G 2: X + 2 m (o mouse não conta)");
    numinput_tab(&v.num, false);
    type_str(&v, "-1");
    view3d_modal_numinput(&v);
    q = view3d_modal_apply_point(&v, p);
    CHECK(fabsf(q.x - 3) < 1e-5f && fabsf(q.y + 1) < 1e-5f, "Tab -1: Y - 1 m");
    CHECK(strstr(v.header, "[-1|]") != NULL, "o cabeçalho mostra o valor sendo digitado");
    // G Z 2
    view3d_modal_begin(&v, MODAL_GRAB, v3(0, 0, 0), 400, 300);
    view3d_modal_toggle_axis(&v, 2);
    type_str(&v, "2");
    view3d_modal_numinput(&v);
    q = view3d_modal_apply_point(&v, p);
    CHECK(fabsf(q.x - 1) < 1e-5f && fabsf(q.z - 2) < 1e-5f && v.num.count == 1, "G Z 2: só Z, um valor");
    // G Shift+Z: the XY plane takes two values
    view3d_modal_begin(&v, MODAL_GRAB, v3(0, 0, 0), 400, 300);
    view3d_modal_toggle_plane(&v, 2);
    type_str(&v, "1");
    numinput_tab(&v.num, false);
    type_str(&v, "2");
    view3d_modal_numinput(&v);
    q = view3d_modal_apply_point(&v, v3(0, 0, 0));
    CHECK(v.num.count == 2 && fabsf(q.x - 1) < 1e-5f && fabsf(q.y - 2) < 1e-5f && fabsf(q.z) < 1e-5f, "Shift+Z 1 Tab 2: X 1, Y 2");
    // R Z 90: X goes to Y
    view3d_modal_begin(&v, MODAL_ROTATE, v3(0, 0, 0), 400, 300);
    view3d_modal_toggle_axis(&v, 2);
    view3d_modal_compute(&v, 300, 200, false);
    type_str(&v, "90");
    view3d_modal_numinput(&v);
    q = view3d_modal_apply_point(&v, p);
    CHECK(fabsf(q.x) < 1e-5f && fabsf(q.y - 1) < 1e-5f, "R Z 90: +90° em volta de Z");
    type_str(&v, "-");
    view3d_modal_numinput(&v);
    q = view3d_modal_apply_point(&v, p);
    CHECK(fabsf(q.y + 1) < 1e-5f, "R Z 90 -: -90°");
    // R 90 without a constraint: about the view axis (into the screen)
    view3d_modal_begin(&v, MODAL_ROTATE, v3(0, 0, 0), 400, 300);
    type_str(&v, "90");
    view3d_modal_numinput(&v);
    vec3 r = view3d_modal_apply_point(&v, v.right);
    CHECK(fabsf(v3_dot(r, v.forward)) < 1e-4f && v3_len(v3_sub(r, v.right)) > 1.0f, "R 90: em volta do eixo da vista");
    // S 2, then per axis
    view3d_modal_begin(&v, MODAL_SCALE, v3(0, 0, 0), 400, 300);
    type_str(&v, "2");
    view3d_modal_numinput(&v);
    q = view3d_modal_apply_point(&v, v3(1, 1, 1));
    CHECK(fabsf(q.x - 2) < 1e-5f && fabsf(q.y - 2) < 1e-5f && fabsf(q.z - 2) < 1e-5f, "S 2: uniforme");
    numinput_tab(&v.num, false);
    type_str(&v, "3");
    view3d_modal_numinput(&v);
    q = view3d_modal_apply_point(&v, v3(1, 1, 1));
    CHECK(fabsf(q.x - 2) < 1e-5f && fabsf(q.y - 3) < 1e-5f && fabsf(q.z - 1) < 1e-5f, "S 2 Tab 3: X 2, Y 3, Z 1");
    view3d_modal_begin(&v, MODAL_SCALE, v3(0, 0, 0), 400, 300);
    view3d_modal_toggle_plane(&v, 2);
    type_str(&v, "=2*0.5+1");
    view3d_modal_numinput(&v);
    q = view3d_modal_apply_point(&v, v3(1, 1, 1));
    CHECK(fabsf(q.x - 2) < 1e-5f && fabsf(q.y - 2) < 1e-5f && fabsf(q.z - 1) < 1e-5f, "S Shift+Z =2*0.5+1: X e Y 2");
    view3d_modal_switch(&v, MODAL_GRAB, 400, 300);
    CHECK(!v.num.active, "trocar de G/R/S recomeça os números");
    view3d_modal_finish(&v);
    CHECK(!v.num.active, "terminar limpa");
    // a manipulator drag along Y takes the typed value along Y
    view3d_modal_begin(&v, MODAL_GRAB, v3(0, 0, 0), 400, 300);
    v.manip.part = MP_MOVE_Y;
    type_str(&v, "4");
    view3d_modal_numinput(&v);
    q = view3d_modal_apply_point(&v, v3(0, 0, 0));
    CHECK(v.num.count == 1 && fabsf(q.y - 4) < 1e-5f && fabsf(q.x) < 1e-5f, "manipulador Y + 4: Y 4 m");
    view3d_modal_finish(&v);
}

static void test_wrap(void) {
    printf("Cursor contínuo (wrap) e o caminho do arrastar\n");
    float r[4] = { 100, 50, 500, 350 }, x, y;
    ui_wrap_point(200, 100, r, 2, &x, &y);
    CHECK(x == 200 && y == 100, "dentro da área: o mesmo ponto");
    ui_wrap_point(520, 100, r, 2, &x, &y);
    CHECK(fabsf(x - (102 + 22)) < 1e-3f && y == 100, "passou da direita: volta pela esquerda (continua)");
    ui_wrap_point(90, 400, r, 2, &x, &y);
    CHECK(fabsf(x - (498 - 12)) < 1e-3f && fabsf(y - (52 + 52)) < 1e-3f, "esquerda e embaixo: voltam pelo outro lado");
    ui_wrap_point(100 + 3 * 396 + 50, 100, r, 2, &x, &y);
    CHECK(x >= 102 && x < 498, "várias voltas: sempre dentro");
    float tiny[4] = { 0, 0, 1, 1 };
    ui_wrap_point(5, 5, tiny, 2, &x, &y);
    CHECK(x == 5 && y == 5, "área minúscula: não dá a volta");
    float b[4] = { 10, 10, 20, 20 };
    CHECK(ui_segment_hits_rect(0, 15, 30, 15, b), "atravessa a caixa (mouse rápido)");
    CHECK(ui_segment_hits_rect(15, 15, 15, 15, b), "parado dentro");
    CHECK(!ui_segment_hits_rect(0, 0, 5, 30, b) && !ui_segment_hits_rect(0, 25, 30, 25, b), "passa ao lado");
    CHECK(ui_segment_hits_rect(25, 0, 0, 30, b), "na diagonal");
}

static void test_outliner_range(void) {
    printf("Outliner: Shift+clique (intervalo, inclusive os ocultos)\n");
    static Scene s;
    scene_init_empty(&s);
    for (int i = 0; i < 5; i++) {
        Object* ob = scene_new_object(&s, OBJ_EMPTY, "Empty", v3(0, 0, 0));
        if (!ob) return;
        ob->visible = true;
    }
    s.objects[1].visible = false;   // hidden
    s.objects[1].hide = true;
    s.objects[3].coll_hide_select = true; // not selectable in the view
    s.objects[0].selected = true;
    int rows[5] = { 0, 2, 1, 4, 3 }; // the display order
    CHECK(scene_outliner_range_select(&s, rows, 5, 2, 4, false), "âncora 2, clique em 4");
    CHECK(!s.objects[0].selected && s.objects[2].selected && s.objects[1].selected && s.objects[4].selected &&
              !s.objects[3].selected && s.active == 4,
          "seleciona 2, 1 (oculto) e 4, na ordem da lista; o resto sai; 4 ativo");
    s.objects[0].selected = true;
    scene_outliner_range_select(&s, rows, 5, 4, 3, true);
    CHECK(s.objects[0].selected && s.objects[3].selected && s.objects[4].selected, "Ctrl+Shift: soma (e o não selecionável)");
    CHECK(scene_outliner_range_select(&s, rows, 5, 3, 0, false) && s.objects[1].selected && s.objects[2].selected,
          "de baixo para cima");
    CHECK(!scene_outliner_range_select(&s, rows, 3, 3, 0, false), "âncora fora da lista: nada");
    scene_clear(&s);
}

static void test_camera_zoom(void) {
    printf("Vista da câmera: a roda dá zoom e não sai dela\n");
    static View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 800, 600, 1, 1);
    view3d_enter_camera_ex(&v, v3(0, -10, 0), v3(0, 1, 0), v3(0, 0, 1), 0.4f, 0.225f, 0, 0, false, 0.1f, 100);
    view3d_update(&v);
    float fw = v.frame_w, fh = v.frame_h;
    CHECK(fabsf(v.frame_cx - 400) < 0.5f && fabsf(v.frame_cy - 300) < 0.5f, "o quadro no meio da vista");
    view3d_camera_zoom(&v, 0.5f, 400, 300);
    CHECK(v.camera_view && fabsf(v.cam_zoom - 2) < 1e-5f, "zoom: continua na câmera");
    CHECK(fabsf(v.frame_w - 2 * fw) < 0.5f && fabsf(v.frame_h - 2 * fh) < 0.5f, "o quadro fica 2× maior");
    // zoom about a point: the scene point under it stays
    vec3 o, d;
    view3d_ray(&v, 600, 200, &o, &d);
    vec3 hit = v3_add(o, v3_scale(d, 10.0f / d.y));
    view3d_camera_zoom(&v, 0.8f, 600, 200);
    float sx, sy;
    view3d_project(&v, hit, &sx, &sy);
    CHECK(fabsf(sx - 600) < 0.5f && fabsf(sy - 200) < 0.5f, "zoom no mouse: o ponto sob o mouse fica");
    float cx0 = v.frame_cx;
    view3d_camera_pan(&v, 50, 0);
    CHECK(fabsf(v.frame_cx - (cx0 + 50)) < 0.5f && v.camera_view, "Shift+meio: o quadro anda 50 px, ainda na câmera");
    view3d_project(&v, v3(0, 0, 0), &sx, &sy);
    CHECK(fabsf(sx - v.frame_cx) < 0.5f && fabsf(sy - v.frame_cy) < 0.5f, "o centro da câmera cai no centro do quadro");
    view3d_camera_view_reset(&v);
    CHECK(fabsf(v.frame_w - fw) < 0.5f && fabsf(v.frame_cx - 400) < 0.5f, "Home: o quadro volta a caber");
    for (int i = 0; i < 60; i++) view3d_camera_zoom(&v, 0.5f, 400, 300);
    CHECK(v.cam_zoom <= 40.0f, "zoom limitado");
}

static void test_output_folder(void) {
    printf("Caminho de saída: o \"...\" escolhe a pasta\n");
    char out[512];
    output_path_with_folder("//render/", "C:\\Proj\\out", "C:\\proj", out, sizeof out);
    CHECK(strcmp(out, "//out/") == 0, "pasta dentro da do .tlend: relativa (//out/)");
    output_path_with_folder("//render/frame_####", "C:\\proj\\shots\\a\\", "C:\\proj\\", out, sizeof out);
    CHECK(strcmp(out, "//shots/a/frame_####") == 0, "o prefixo dos quadros fica");
    output_path_with_folder("C:\\x\\cena_", "D:\\renders", "C:\\proj", out, sizeof out);
    CHECK(strcmp(out, "D:\\renders\\cena_") == 0, "fora: caminho absoluto");
    output_path_with_folder("//render/", "C:\\proj", "C:\\proj", out, sizeof out);
    CHECK(strcmp(out, "//") == 0, "a própria pasta do .tlend");
    output_path_with_folder("//r/", "C:\\project2", "C:\\proj", out, sizeof out);
    CHECK(strcmp(out, "C:\\project2\\") == 0, "\"C:\\project2\" não está dentro de \"C:\\proj\"");
    output_path_with_folder("x_", "E:\\a", NULL, out, sizeof out);
    CHECK(strcmp(out, "E:\\a\\x_") == 0, "cena sem arquivo: absoluto");
}

static void test_continuous_grab_pref(void) {
    printf("Preferência: Cursor contínuo\n");
    static Prefs p, q;
    prefs_default(&p);
    CHECK(p.continuous_grab, "ligado por padrão (o do Blender)");
    p.continuous_grab = false;
    char path[512];
    snprintf(path, sizeof path, "tlender_test_u1_userpref.ini");
    CHECK(prefs_save(&p, path), "salva");
    prefs_default(&q);
    CHECK(prefs_load(&q, path) && !q.continuous_grab, "desligado volta do userpref.ini");
    remove(path);
}

static void test_quick_driver(void) {
    printf("#frame: driver de expressão sem variáveis\n");
    static Scene s;
    scene_init_empty(&s);
    Object* ob = scene_new_object(&s, OBJ_EMPTY, "Empty", v3(0, 0, 0));
    if (!ob) return;
    int d = rig_driver_add(&s, 0, "", CH_LOC_Z, NULL);
    CHECK(d >= 0, "driver no Z");
    Driver* dr = &s.rig.drivers[d];
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "frame/10");
    dr->var_count = 0; // what ui_expr.c makes for "#frame/10"
    rig_touch(&s);
    s.frame_current = 11;
    rig_evaluate(&s);
    CHECK(fabsf(s.objects[0].loc.z - 1.1f) < 1e-5f, "#frame/10 no quadro 11: Z = 1.1 (sem variáveis o driver vale)");
    s.frame_current = 25;
    rig_evaluate(&s);
    CHECK(fabsf(s.objects[0].loc.z - 2.5f) < 1e-5f, "quadro 25: 2.5");
    scene_clear(&s);
}

static void test_contas_all(void) {
    test_quick_driver();
    test_num_units();
    test_num_expr();
    test_numinput();
    test_modal_numinput();
    test_wrap();
    test_outliner_range();
    test_camera_zoom();
    test_output_folder();
    test_continuous_grab_pref();
}
