// Grease Pencil shapes (gpencil_shape.h, Onda 4 slices S1 / S2): Box, Circle, Line, Polyline, Arc, Curve and E as pure
// geometry and as the live stroke that gets committed. Included by test_gpencil.c (mode gpencil-formas).
#include "gpencil_shape.h"

static GpInputSample g_shs[GP_SHAPE_MAX_SAMPLES];

static GpShape* gpt_shape(int kind, float x0, float y0, float x1, float y1, bool shift, bool alt) {
    static GpShape sh;
    memset(&sh, 0, sizeof sh);
    gp_shape_begin(&sh, kind, x0, y0);
    gp_shape_update(&sh, x1, y1, shift, alt);
    gp_shape_release(&sh);
    return &sh;
}

static bool gpt_scr(const GpInputSample* s, float x, float y) { return fabsf(s->x - x) < 1e-3f && fabsf(s->y - y) < 1e-3f; }

static void test_gpencil_shape_geometry(void) {
    printf("grease pencil: formas (geometria)\n");
    bool cyc = false;
    GpShape* sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 300, 200, false, false);
    CHECK(sh->phase == GPS_WAIT && sh->subdiv == 3, "solta e espera, 3 subdivisões: %d %d", sh->phase, sh->subdiv);
    int n = gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc);
    CHECK(n == 16 && cyc, "caixa: 4 x (3 + 1) pontos, fechada: %d", n);
    CHECK(n == 16 && gpt_scr(&g_shs[0], 100, 100) && gpt_scr(&g_shs[1], 150, 100) && gpt_scr(&g_shs[4], 300, 100) &&
              gpt_scr(&g_shs[8], 300, 200) && gpt_scr(&g_shs[12], 100, 200) && gpt_scr(&g_shs[15], 100, 125),
          "caixa: os cantos, a partir de a, sem repetir o primeiro");
    CHECK(n == 16 && g_shs[7].pressure == 1.0f && g_shs[7].t == 0.0f, "pressão 1");

    sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 300, 150, true, false);
    CHECK(fabsf(sh->ctrl[1][0] - 300) < 1e-3f && fabsf(sh->ctrl[1][1] - 300) < 1e-3f, "Shift: quadrado %g %g",
          sh->ctrl[1][0], sh->ctrl[1][1]);
    sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 40, 90, true, false);
    CHECK(fabsf(sh->ctrl[1][0] - 40) < 1e-3f && fabsf(sh->ctrl[1][1] - 40) < 1e-3f, "Shift para o outro lado: %g %g",
          sh->ctrl[1][0], sh->ctrl[1][1]);
    sh = gpt_shape(GP_SHAPE_BOX, 200, 200, 260, 230, false, true);
    CHECK(fabsf(sh->ctrl[0][0] - 140) < 1e-3f && fabsf(sh->ctrl[0][1] - 170) < 1e-3f && fabsf(sh->ctrl[1][0] - 260) < 1e-3f,
          "Alt: do centro");

    sh = gpt_shape(GP_SHAPE_CIRCLE, 100, 100, 300, 200, false, false);
    n = gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc);
    CHECK(n == 95 && cyc, "círculo: 94 + 1 pontos, fechado: %d", n);
    float worst = 0.0f;
    for (int i = 0; i < n; i++) {
        float x = (g_shs[i].x - 200.0f) / 100.0f, y = (g_shs[i].y - 150.0f) / 50.0f;
        worst = fmaxf(worst, fabsf(x * x + y * y - 1.0f));
    }
    CHECK(n == 95 && worst < 1e-4f, "na elipse inscrita: %g", worst);
    CHECK(n == 95 && gpt_scr(&g_shs[0], 300, 150) && g_shs[1].y < 150.0f, "começa à direita, anti-horário na tela");
    gp_shape_subdiv(sh, -1000);
    CHECK(sh->subdiv == 0 && gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc) == 4, "mínimo: 0 e 4 pontos");
    gp_shape_subdiv(sh, 1000);
    CHECK(sh->subdiv == GP_SHAPE_SUBDIV_MAX && gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc) == 129, "teto 128");
    uint64_t serial = sh->serial;
    gp_shape_subdiv(sh, 5);
    CHECK(sh->serial == serial, "no teto, nada muda");
    gp_shape_subdiv(sh, -121);
    gp_shape_begin(sh, GP_SHAPE_BOX, 0, 0);
    CHECK(sh->subdiv == 3, "cada forma tem as suas");
    gp_shape_begin(sh, GP_SHAPE_CIRCLE, 0, 0);
    CHECK(sh->subdiv == 7 && sh->phase == GPS_DRAG && sh->ctrl_count == 2 && sh->angle == 0.0f, "lembradas na sessão: %d",
          sh->subdiv);
    gp_shape_subdiv(sh, -7);
    gp_shape_begin(sh, GP_SHAPE_CIRCLE, 0, 0);
    CHECK(sh->subdiv == 0, "0 também é lembrado: %d", sh->subdiv);

    sh = gpt_shape(GP_SHAPE_LINE, 100, 100, 170, 100, false, false);
    n = gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc);
    CHECK(n == 8 && !cyc && gpt_scr(&g_shs[0], 100, 100) && gpt_scr(&g_shs[1], 110, 100) && gpt_scr(&g_shs[7], 170, 100),
          "linha: 6 + 1 segmentos, aberta: %d", n);
    sh = gpt_shape(GP_SHAPE_LINE, 100, 100, 200, 190, true, false);
    float len = sqrtf(100.0f * 100.0f + 90.0f * 90.0f), d45 = len * 0.70710678f;
    CHECK(fabsf(sh->ctrl[1][0] - 100 - d45) < 1e-2f && fabsf(sh->ctrl[1][1] - 100 - d45) < 1e-2f, "Shift: 45 graus");
    sh = gpt_shape(GP_SHAPE_LINE, 100, 100, 200, 108, true, false);
    CHECK(fabsf(sh->ctrl[1][1] - 100) < 1e-3f, "Shift: horizontal");
    sh = gpt_shape(GP_SHAPE_LINE, 100, 100, 130, 100, false, true);
    CHECK(fabsf(sh->ctrl[0][0] - 70) < 1e-3f && fabsf(sh->ctrl[1][0] - 130) < 1e-3f, "linha do centro");

    // a small buffer is never passed
    sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 300, 200, false, false);
    g_shs[5].x = -7.0f;
    CHECK(gp_shape_samples(sh, g_shs, 5, &cyc) == 5 && g_shs[5].x == -7.0f, "respeita o tamanho do buffer");
    CHECK(strcmp(gp_shape_name_msgid(GP_SHAPE_BOX), "Retângulo") == 0 &&
              strcmp(gp_shape_name_msgid(GP_SHAPE_CIRCLE), "Círculo") == 0 &&
              strcmp(gp_shape_name_msgid(GP_SHAPE_LINE), "Linha") == 0,
          "nomes");
}

static void test_gpencil_shape_handles(void) {
    printf("grease pencil: formas (alças, G R S)\n");
    float xy[8][2];
    uint8_t kind[8];
    bool cyc = false;
    GpShape* sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 300, 200, false, false);
    int n = gp_shape_handles(sh, xy, kind, 8);
    CHECK(n == 2 && xy[0][0] == 100 && xy[1][1] == 200 && kind[0] == 0, "duas alças: os cantos");
    CHECK(!gp_shape_update(sh, 500, 500, false, false) && sh->ctrl[1][0] == 300, "esperando, o ponteiro não mexe");
    CHECK(gp_shape_press(sh, 200, 300, GP_SHAPE_HIT_PX) == 0 && sh->phase == GPS_WAIT, "longe das alças: 0");
    CHECK(gp_shape_press(sh, 310, 200, GP_SHAPE_HIT_PX) == 0, "10 px não pega com o mouse");
    CHECK(gp_shape_press(sh, 310, 200, GP_SHAPE_TOUCH_HIT_PX) == 1 && sh->phase == GPS_HANDLE && sh->handle == 1,
          "com o dedo pega");
    CHECK(!gp_shape_update(sh, 310, 200, false, false) && sh->ctrl[1][0] == 300, "sem pulo ao pegar");
    CHECK(gp_shape_update(sh, 360, 240, false, false) && fabsf(sh->ctrl[1][0] - 350) < 1e-3f &&
              fabsf(sh->ctrl[1][1] - 240) < 1e-3f && sh->ctrl[0][0] == 100,
          "a alça anda, o outro canto fica");
    gp_shape_update(sh, 360, 240, true, false);
    CHECK(fabsf(sh->ctrl[1][0] - 350) < 1e-3f && fabsf(sh->ctrl[1][1] - 350) < 1e-3f, "Shift na alça: quadrado");
    gp_shape_update(sh, 360, 240, false, true);
    CHECK(fabsf(sh->ctrl[0][0] - 50) < 1e-3f && fabsf(sh->ctrl[0][1] - 60) < 1e-3f, "Alt na alça: o centro fica");
    gp_shape_release(sh);
    CHECK(sh->phase == GPS_WAIT, "solta a alça");
    CHECK(gp_shape_press(sh, 51, 61, GP_SHAPE_HIT_PX) == 1 && sh->handle == 0, "a alça do começo");
    gp_shape_release(sh);

    // G
    sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 300, 200, false, false);
    gp_shape_transform(sh, GPS_GRAB, 500, 500);
    CHECK(sh->phase == GPS_GRAB && gp_shape_update(sh, 510, 480, false, false), "G segue o ponteiro");
    CHECK(sh->ctrl[0][0] == 110 && sh->ctrl[0][1] == 80 && sh->ctrl[1][0] == 310, "movida");
    gp_shape_update(sh, 520, 520, false, false);
    CHECK(sh->ctrl[0][0] == 120 && sh->ctrl[0][1] == 120, "do instantâneo, sem acumular");
    gp_shape_transform_cancel(sh);
    CHECK(sh->phase == GPS_WAIT && sh->ctrl[0][0] == 100 && sh->ctrl[1][1] == 200, "Esc volta");
    gp_shape_transform(sh, GPS_GRAB, 0, 0);
    gp_shape_update(sh, 5, 0, false, false);
    gp_shape_transform(sh, GPS_GRAB, 5, 0);
    CHECK(sh->phase == GPS_WAIT && sh->ctrl[0][0] == 105, "a mesma tecla termina e fica");
    // S about the center
    sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 300, 200, false, false);
    gp_shape_transform(sh, GPS_SCALE, 300, 150);
    gp_shape_update(sh, 400, 150, false, false);
    CHECK(fabsf(sh->ctrl[0][0] - 0) < 1e-3f && fabsf(sh->ctrl[0][1] - 50) < 1e-3f && fabsf(sh->ctrl[1][0] - 400) < 1e-3f,
          "escala pelo centro: %g %g", sh->ctrl[0][0], sh->ctrl[0][1]);
    gp_shape_transform_cancel(sh);
    // R: a quarter turn of a 200 x 100 box about (200, 150)
    gp_shape_transform(sh, GPS_ROTATE, 300, 150);
    gp_shape_update(sh, 200, 250, false, false);
    int m = gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc);
    CHECK(m == 16 && gpt_scr(&g_shs[0], 250, 50) && gpt_scr(&g_shs[4], 250, 250) && gpt_scr(&g_shs[8], 150, 250),
          "a caixa gira: (%g %g) (%g %g)", g_shs[0].x, g_shs[0].y, g_shs[4].x, g_shs[4].y);
    n = gp_shape_handles(sh, xy, kind, 8);
    CHECK(n == 2 && fabsf(xy[0][0] - 250) < 1e-3f && fabsf(xy[1][0] - 150) < 1e-3f && fabsf(xy[1][1] - 250) < 1e-3f,
          "as alças giram junto");
    gp_shape_transform(sh, GPS_ROTATE, 200, 250);
    // a handle of the turned box: it goes where the pointer goes and the other one stays
    CHECK(gp_shape_press(sh, 150, 250, GP_SHAPE_HIT_PX) == 1 && sh->handle == 1, "alça da girada");
    gp_shape_update(sh, 130, 270, false, false);
    gp_shape_release(sh);
    gp_shape_handles(sh, xy, kind, 8);
    CHECK(fabsf(xy[1][0] - 130) < 1e-2f && fabsf(xy[1][1] - 270) < 1e-2f && fabsf(xy[0][0] - 250) < 1e-2f &&
              fabsf(xy[0][1] - 50) < 1e-2f,
          "a puxada vai, a outra fica: %g %g / %g %g", xy[0][0], xy[0][1], xy[1][0], xy[1][1]);
    // R of a line turns its points
    sh = gpt_shape(GP_SHAPE_LINE, 100, 100, 200, 100, false, false);
    gp_shape_transform(sh, GPS_ROTATE, 250, 100);
    gp_shape_update(sh, 150, 200, false, false);
    CHECK(fabsf(sh->ctrl[0][0] - 150) < 1e-3f && fabsf(sh->ctrl[0][1] - 50) < 1e-3f && fabsf(sh->ctrl[1][1] - 150) < 1e-3f &&
              sh->angle == 0.0f,
          "a linha gira os pontos");
    for (int ph = GPS_DRAG; ph <= GPS_SCALE; ph++) {
        sh->phase = (uint8_t)ph;
        CHECK(gp_shape_status_msgid(sh)[0], "dica da fase %d", ph);
    }

    // a click makes nothing; the touch bar while the shape waits
    sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 101, 101, false, false);
    CHECK(gpx_shape_too_small(sh, 3.0f), "um clique não faz forma");
    sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 100, 140, false, false);
    CHECK(!gpx_shape_too_small(sh, 3.0f), "uma caixa fina vale");
    CHECK(gpx_shape_bar_shown(GPP_SHAPE, sh) && !gpx_shape_bar_shown(GPP_DRAW, sh) && !gpx_shape_bar_shown(GPP_SHAPE, NULL),
          "botões enquanto espera");
    gp_shape_begin(sh, GP_SHAPE_BOX, 0, 0);
    CHECK(!gpx_shape_bar_shown(GPP_SHAPE, sh), "não durante o primeiro arrasto");
    CHECK(gpx_cancel_request(GPP_SHAPE, true, false) == GPX_DISCARD, "Esc descarta a forma");
}

// S2: the quadratic / cubic Bezier at u
static float gpt_bez(const float* p, int degree, float u) {
    float v = 1.0f - u;
    return degree == 2 ? v * v * p[0] + 2 * v * u * p[1] + u * u * p[2]
                       : v * v * v * p[0] + 3 * v * v * u * p[1] + 3 * v * u * u * p[2] + u * u * u * p[3];
}

static bool gpt_pt(const GpShape* sh, int i, float x, float y) {
    return i < sh->ctrl_count && fabsf(sh->ctrl[i][0] - x) < 1e-3f && fabsf(sh->ctrl[i][1] - y) < 1e-3f;
}

static int gpt_count(const GpShape* sh) {
    bool cyc = false;
    return gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc);
}

static void test_gpencil_shape_polyline(void) {
    printf("grease pencil: formas (polilinha)\n");
    CHECK(gp_tool_shape(GP_TOOL_POLYLINE) == GP_SHAPE_POLYLINE && gp_tool_shape(GP_TOOL_ARC) == GP_SHAPE_ARC &&
              gp_tool_shape(GP_TOOL_CURVE) == GP_SHAPE_CURVE && gp_tool_shape(GP_TOOL_COUNT) == -1,
          "ferramentas");
    GpShape* sh = gpt_shape(GP_SHAPE_POLYLINE, 100, 100, 200, 100, false, false);
    CHECK(sh->phase == GPS_POLY && sh->chained && sh->ctrl_count == 3 && gpt_pt(sh, 1, 200, 100) && gpt_pt(sh, 2, 200, 100),
          "o primeiro arrasto: o próximo ponto segue o ponteiro (%d %d)", sh->phase, sh->ctrl_count);
    CHECK(sh->subdiv == 6 && gpt_count(sh) == 8, "parado em cima do último, o trecho solto não entra: %d", gpt_count(sh));
    CHECK(gp_shape_update(sh, 200, 200, false, false) && gpt_pt(sh, 2, 200, 200) && gpt_pt(sh, 1, 200, 100), "segue");
    bool cyc = true;
    int n = gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc);
    CHECK(n == 15 && !cyc && gpt_scr(&g_shs[7], 200, 100) && gpt_scr(&g_shs[14], 200, 200), "visto: 2 trechos, %d", n);
    CHECK(gp_shape_press(sh, 300, 300, GP_SHAPE_HIT_PX) == 2 && sh->phase == GPS_DRAG && gpt_pt(sh, 2, 300, 300),
          "cada clique põe um ponto");
    gp_shape_update(sh, 200, 220, false, false);
    CHECK(gpt_pt(sh, 2, 200, 220) && gpt_pt(sh, 0, 100, 100) && gpt_pt(sh, 1, 200, 100), "arrastando, ajusta só ele");
    gp_shape_release(sh);
    CHECK(sh->phase == GPS_POLY && sh->ctrl_count == 4, "posto: %d", sh->ctrl_count);
    gp_shape_update(sh, 300, 228, true, false);
    CHECK(gpt_pt(sh, 3, 200.0f + sqrtf(100.0f * 100.0f + 8.0f * 8.0f), 220), "Shift: 45 graus a partir do ponto anterior");
    // a point back on the first one closes the drawing, it is not "too small"
    gp_shape_press(sh, 100, 100, GP_SHAPE_HIT_PX);
    gp_shape_release(sh);
    CHECK(sh->ctrl_count == 5 && gpt_pt(sh, 3, 100, 100) && !gpx_shape_too_small(sh, 3.0f), "voltar ao começo vale");
    // the following piece goes when the confirm is not Enter
    gp_shape_update(sh, 500, 500, false, false);
    CHECK(gp_shape_drop_piece(sh) && sh->phase == GPS_WAIT && sh->ctrl_count == 4 && gpt_count(sh) == 22,
          "fica só o posto: %d %d", sh->ctrl_count, gpt_count(sh));
    CHECK(!gp_shape_drop_piece(sh) && sh->ctrl_count == 4, "uma vez");
    gp_shape_transform(sh, GPS_GRAB, 0, 0);
    CHECK(sh->phase == GPS_GRAB, "posta, aceita G R S");
    gp_shape_transform_cancel(sh);
    // click, click, click (no drag): the way a finger does it
    sh = gpt_shape(GP_SHAPE_POLYLINE, 100, 100, 100, 100, false, false);
    CHECK(sh->phase == GPS_POLY && sh->ctrl_count == 2 && gpx_shape_too_small(sh, 3.0f), "um clique começa a polilinha");
    gp_shape_press(sh, 150, 100, GP_SHAPE_HIT_PX);
    gp_shape_release(sh);
    CHECK(sh->ctrl_count == 3 && gpt_pt(sh, 1, 150, 100) && !gpx_shape_too_small(sh, 3.0f), "dois cliques");
    gp_shape_press(sh, 151, 101, GP_SHAPE_HIT_PX);
    gp_shape_release(sh);
    CHECK(sh->ctrl_count == 3 && gpt_pt(sh, 2, 150, 100), "clicar de novo no mesmo ponto não repete");
    // the finger that became a gesture: its point goes
    gp_shape_press(sh, 400, 400, GP_SHAPE_HIT_PX);
    CHECK(gp_shape_drop_piece(sh) && sh->ctrl_count == 2 && gpt_pt(sh, 1, 150, 100), "o ponto do dedo sai");
    sh = gpt_shape(GP_SHAPE_POLYLINE, 100, 100, 100, 100, false, false);
    CHECK(gp_shape_drop_piece(sh) && sh->ctrl_count == 1 && gpx_shape_too_small(sh, 3.0f), "um ponto só: nada a fazer");
    gp_shape_begin(sh, GP_SHAPE_POLYLINE, 0, 0);
    CHECK(!gp_shape_drop_piece(sh) && sh->ctrl_count == 2, "o primeiro arrasto não é um trecho solto");
    // E in a polyline places the point under the pointer
    sh = gpt_shape(GP_SHAPE_POLYLINE, 100, 100, 200, 100, false, false);
    CHECK(gp_shape_extrude(sh, 200, 300) && sh->ctrl_count == 4 && gpt_pt(sh, 2, 200, 300) && sh->phase == GPS_POLY, "E");
    // no room: it waits (the app confirms)
    sh = gpt_shape(GP_SHAPE_POLYLINE, 100, 100, 110, 100, false, false);
    for (int i = 0; i < 400 && sh->phase == GPS_POLY; i++) {
        gp_shape_press(sh, 100.0f + 4.0f * (float)(i % 100), 200.0f + 5.0f * (float)(i / 100), GP_SHAPE_HIT_PX);
        gp_shape_release(sh);
    }
    CHECK(sh->phase == GPS_WAIT && sh->ctrl_count == GP_SHAPE_MAX_CTRL && gp_shape_full(sh), "teto: %d", sh->ctrl_count);
    CHECK(!gp_shape_extrude(sh, 0, 0) && sh->ctrl_count == GP_SHAPE_MAX_CTRL, "cheia não estende");
    gp_shape_subdiv(sh, 1000);
    CHECK(gpt_count(sh) == 255 * 129 + 1, "a maior polilinha cabe: %d", gpt_count(sh));
    gp_shape_subdiv(sh, -122);
}

static void test_gpencil_shape_arc_curve(void) {
    printf("grease pencil: formas (arco, curva e E)\n");
    static float xy[GP_SHAPE_MAX_CTRL][2];
    static uint8_t kind[GP_SHAPE_MAX_CTRL];
    bool cyc = true;
    GpShape* sh = gpt_shape(GP_SHAPE_ARC, 100, 100, 200, 200, false, false);
    CHECK(sh->phase == GPS_WAIT && sh->subdiv == 62 && sh->ctrl_count == 3 && gpt_pt(sh, 0, 100, 100) &&
              gpt_pt(sh, 1, 100, 200) && gpt_pt(sh, 2, 200, 200),
          "arco: o controle no canto");
    int n = gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc);
    CHECK(n == 64 && !cyc, "arco: 62 + 1 segmentos, aberto: %d", n);
    float worst = 0.0f;
    const float ax[3] = { 100, 100, 200 }, ay[3] = { 100, 200, 200 };
    for (int i = 0; i < n && n == 64; i++) {
        float u = (float)i / 63.0f;
        worst = fmaxf(worst, fabsf(g_shs[i].x - gpt_bez(ax, 2, u)) + fabsf(g_shs[i].y - gpt_bez(ay, 2, u)));
    }
    CHECK(n == 64 && worst < 1e-3f, "na Bézier quadrática: %g", worst);
    CHECK(gp_shape_handles(sh, xy, kind, GP_SHAPE_MAX_CTRL) == 3 && !kind[0] && kind[1] == 1 && !kind[2], "3 alças");
    CHECK(gp_shape_press(sh, 101, 199, GP_SHAPE_HIT_PX) == 1 && sh->handle == 1, "a do controle");
    gp_shape_update(sh, 151, 149, false, false);
    CHECK(gpt_pt(sh, 1, 150, 150) && gpt_pt(sh, 0, 100, 100) && gpt_pt(sh, 2, 200, 200), "só o controle anda");
    gp_shape_release(sh);
    CHECK(gp_shape_press(sh, 200, 200, GP_SHAPE_HIT_PX) == 1 && sh->handle == 2, "a do fim");
    gp_shape_update(sh, 300, 110, true, false);
    CHECK(fabsf(sh->ctrl[2][1] - 100) < 1e-3f && gpt_pt(sh, 1, 150, 150), "Shift no fim: 45 graus a partir da outra ponta");
    gp_shape_release(sh);
    sh = gpt_shape(GP_SHAPE_ARC, 200, 200, 260, 230, false, true);
    CHECK(gpt_pt(sh, 0, 140, 170) && gpt_pt(sh, 1, 140, 230) && gpt_pt(sh, 2, 260, 230), "arco do centro");
    gp_shape_transform(sh, GPS_GRAB, 0, 0);
    gp_shape_update(sh, 10, 5, false, false);
    CHECK(gpt_pt(sh, 0, 150, 175) && gpt_pt(sh, 1, 150, 235) && gpt_pt(sh, 2, 270, 235), "G leva os três");
    gp_shape_transform_cancel(sh);
    sh = gpt_shape(GP_SHAPE_ARC, 100, 100, 200, 190, true, false);
    CHECK(fabsf(sh->ctrl[2][0] - sh->ctrl[2][1]) < 1e-2f, "Shift no arco: 45 graus");

    sh = gpt_shape(GP_SHAPE_CURVE, 100, 100, 400, 130, true, true); // Curve takes neither Shift nor Alt
    CHECK(sh->phase == GPS_WAIT && sh->subdiv == 62 && sh->ctrl_count == 4 && gpt_pt(sh, 0, 100, 100) &&
              gpt_pt(sh, 1, 200, 110) && gpt_pt(sh, 2, 300, 120) && gpt_pt(sh, 3, 400, 130),
          "curva: controles em 1/3 e 2/3");
    CHECK(gp_shape_handles(sh, xy, kind, GP_SHAPE_MAX_CTRL) == 4 && !kind[0] && kind[1] == 1 && kind[2] == 1 && !kind[3],
          "4 alças");
    gp_shape_press(sh, 200, 110, GP_SHAPE_HIT_PX);
    gp_shape_update(sh, 200, 0, true, true);
    gp_shape_release(sh);
    CHECK(gpt_pt(sh, 1, 200, 0) && gpt_pt(sh, 0, 100, 100) && gpt_pt(sh, 3, 400, 130), "só o controle, sem Shift/Alt");
    n = gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc);
    const float cx[4] = { 100, 200, 300, 400 }, cy[4] = { 100, 0, 120, 130 };
    worst = 0.0f;
    for (int i = 0; i < n && n == 64; i++) {
        float u = (float)i / 63.0f;
        worst = fmaxf(worst, fabsf(g_shs[i].x - gpt_bez(cx, 3, u)) + fabsf(g_shs[i].y - gpt_bez(cy, 3, u)));
    }
    CHECK(n == 64 && !cyc && worst < 1e-3f, "na Bézier cúbica: %d %g", n, worst);

    // E: Box and Circle have none
    sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 300, 200, false, false);
    CHECK(!gp_shape_extrude(sh, 500, 500) && sh->phase == GPS_WAIT && sh->ctrl_count == 2, "caixa não estende");
    sh = gpt_shape(GP_SHAPE_CIRCLE, 100, 100, 300, 200, false, false);
    CHECK(!gp_shape_extrude(sh, 500, 500) && sh->ctrl_count == 2, "círculo não estende");
    // E on a line
    sh = gpt_shape(GP_SHAPE_LINE, 100, 100, 200, 100, false, false);
    CHECK(gp_shape_extrude(sh, 300, 200) && sh->phase == GPS_POLY && sh->chained && sh->ctrl_count == 3 &&
              gpt_pt(sh, 2, 300, 200) && gpt_count(sh) == 15,
          "linha: novo trecho a partir do fim, seguindo o ponteiro");
    CHECK(gp_shape_update(sh, 320, 220, false, false) && gpt_pt(sh, 2, 320, 220) && gpt_pt(sh, 1, 200, 100), "segue");
    CHECK(gp_shape_press(sh, 330, 230, GP_SHAPE_HIT_PX) == 2 && sh->phase == GPS_DRAG, "o clique põe o fim");
    gp_shape_update(sh, 340, 240, false, false);
    gp_shape_release(sh);
    CHECK(sh->phase == GPS_WAIT && sh->ctrl_count == 3 && gpt_pt(sh, 2, 340, 240), "solto, espera");
    // a chain: a handle moves its point alone
    CHECK(gp_shape_press(sh, 200, 100, GP_SHAPE_HIT_PX) == 1 && sh->handle == 1, "a alça do meio");
    gp_shape_update(sh, 210, 90, false, false);
    gp_shape_release(sh);
    CHECK(gpt_pt(sh, 0, 100, 100) && gpt_pt(sh, 1, 210, 90) && gpt_pt(sh, 2, 340, 240), "só ela");
    // the touch bar's Extend: the piece begins collapsed at the end, to be placed with the finger
    CHECK(gp_shape_extrude(sh, 340, 240) && sh->ctrl_count == 4 && gpt_count(sh) == 15, "recolhido no fim: nada a mais");
    CHECK(!gp_shape_extrude(sh, 340, 240) && sh->ctrl_count == 4, "E de novo sem sair do lugar: nada");
    gp_shape_press(sh, 340, 240, GP_SHAPE_HIT_PX);
    gp_shape_release(sh);
    CHECK(sh->phase == GPS_WAIT && sh->ctrl_count == 3, "um clique no fim desiste do trecho: %d", sh->ctrl_count);
    gp_shape_extrude(sh, 500, 500);
    CHECK(gp_shape_drop_piece(sh) && sh->ctrl_count == 3 && gpt_pt(sh, 2, 340, 240), "trecho não posto sai");
    // E on an arc and on a curve: one more piece of the same kind, the shared point once
    for (int k = GP_SHAPE_ARC; k <= GP_SHAPE_CURVE; k++) {
        sh = gpt_shape(k, 100, 100, 200, 200, false, false);
        int piece = gp_shape_piece(k);
        CHECK(gp_shape_extrude(sh, 400, 260) && sh->ctrl_count == 1 + 2 * piece && gpt_pt(sh, 2 * piece, 400, 260),
              "E no %s: %d", gp_shape_name_msgid(k), sh->ctrl_count);
        if (k == GP_SHAPE_ARC) CHECK(gpt_pt(sh, 3, 200, 260), "o controle do novo arco no canto dele");
        else CHECK(gpt_pt(sh, 4, 200.0f + 200.0f / 3.0f, 220) && gpt_pt(sh, 5, 200.0f + 400.0f / 3.0f, 240), "terços");
        n = gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc);
        CHECK(n == 127 && gpt_scr(&g_shs[63], 200, 200) && !gpt_scr(&g_shs[62], 200, 200) && !gpt_scr(&g_shs[64], 200, 200) &&
                  gpt_scr(&g_shs[126], 400, 260),
              "dois trechos, o ponto comum uma vez: %d", n);
        int added = 1;
        for (int i = 0; i < 400 && gp_shape_extrude(sh, 100.0f + 7.0f * (float)i, 500.0f + (float)(i % 2) * 9.0f); i++) added++;
        CHECK(gp_shape_full(sh) && sh->ctrl_count <= GP_SHAPE_MAX_CTRL && (sh->ctrl_count - 1) % piece == 0 && added > 20,
              "a corrente para no teto: %d", sh->ctrl_count);
    }
    for (int k = 0; k < GP_SHAPE_COUNT; k++) {
        static GpShape one;
        gp_shape_begin(&one, k, 0, 0);
        CHECK((strstr(gp_shape_status_msgid(&one), "Shift") != NULL) == (k != GP_SHAPE_CURVE), "a Curva não fala em Shift %d", k);
        one.phase = GPS_POLY;
        CHECK(gp_shape_status_msgid(&one)[0] && gp_shape_name_msgid(k)[0], "dica e nome %d", k);
    }
}

// The live stroke of a shape and its commit
static void test_gpencil_shape_stroke(void) {
    printf("grease pencil: formas (traço ao vivo e confirmar)\n");
    int live0 = gp_debug_live_drawings();
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    scene_update_world(&s);
    View3D v;
    gpt_px_view(&v);
    GpToolSettings* t = scene_gp_tool(&s);
    GpLiveStroke ls;
    memset(&ls, 0, sizeof ls);
    ls.object = o;
    ls.mat = 0;
    GpShape* sh = gpt_shape(GP_SHAPE_BOX, 200, 150, 600, 450, false, false);
    CHECK(gp_live_shape(&ls, &v, &s, t, sh) && ls.count == 16 && ls.cyclic && ls.object == o, "ao vivo: %d", ls.count);
    uint64_t serial = ls.serial;
    float px = ls.count ? gp_radius_px_to_object(&v, &s.objects[o], ls.pts[0].co, t->radius_px) : 0.0f;
    CHECK(ls.count == 16 && fabsf(ls.pts[0].radius - px) < 1e-6f && fabsf(ls.pts[0].opacity - t->strength) < 1e-6f &&
              fabsf(ls.pts[0].co.y) < 1e-4f,
          "raio e força do lápis, no plano");
    float sx = 0, sy = 0;
    if (ls.count == 16) view3d_project(&v, ls.pts[8].co, &sx, &sy);
    CHECK(fabsf(sx - 600) < 0.01f && fabsf(sy - 450) < 0.01f, "na tela onde a forma está: %g %g", sx, sy);
    CHECK(gp_live_shape(&ls, &v, &s, t, sh) && ls.count == 16 && ls.serial != serial, "refeito, não somado");
    GpPoint kept[16];
    if (ls.count == 16) memcpy(kept, ls.pts, sizeof kept);
    int why = -1;
    int at = gp_stroke_commit(&s, &ls, 1, false, false, &why);
    CHECK(at == 0 && why == GP_OK && !ls.cyclic && !ls.count, "confirma e limpa");
    const GpDrawing* d = gpt_drawing(&s, o, 0);
    CHECK(d && d->stroke_count == 1 && gpt_s(d, 0)->cyclic && gpt_s(d, 0)->count == 16, "traço fechado no desenho");
    const GpPoint* pts = NULL;
    if (d && d->stroke_count == 1) gp_drawing_stroke(d, 0, &pts);
    CHECK(pts && memcmp(pts, kept, sizeof kept) == 0, "o resultado é a prévia");
    sh = gpt_shape(GP_SHAPE_LINE, 100, 100, 400, 100, false, false);
    CHECK(gp_live_shape(&ls, &v, &s, t, sh) && ls.count == 8 && !ls.cyclic, "linha aberta");
    gp_live_clear(&ls);
    ls.cyclic = true;
    gp_live_clear(&ls);
    CHECK(!ls.cyclic, "limpar tira o fechado");

    // S2: a chain of 8 curves is previewed open, within the live cost
    sh = gpt_shape(GP_SHAPE_CURVE, 100, 100, 150, 140, false, false);
    for (int i = 1; i < 8; i++) {
        gp_shape_extrude(sh, 150.0f + 60.0f * (float)i, 140.0f + (float)(i % 2) * 50.0f);
        gp_shape_press(sh, 150.0f + 60.0f * (float)i, 140.0f + (float)(i % 2) * 50.0f, GP_SHAPE_HIT_PX);
        gp_shape_release(sh);
    }
    double chain_ms = 1e9;
    for (int run = 0; run < 5; run++) {
        double t0 = tl_time_seconds();
        gp_live_shape(&ls, &v, &s, t, sh);
        double ms = (tl_time_seconds() - t0) * 1e3;
        chain_ms = ms < chain_ms ? ms : chain_ms;
    }
    CHECK(sh->ctrl_count == 25 && ls.count == 8 * 63 + 1 && !ls.cyclic, "8 curvas: %d %d", sh->ctrl_count, ls.count);
    printf("    custo: ao vivo de 8 curvas %.4f ms (505 pontos)\n", chain_ms);
    CHECK(chain_ms <= 0.2, "ao vivo da corrente <= 0,2 ms: %.4f", chain_ms);
    gp_live_clear(&ls);

    // costs: the samples, the live stroke per move, the commit on 10 thousand strokes
    sh = gpt_shape(GP_SHAPE_BOX, 100, 100, 700, 500, false, false);
    gp_shape_subdiv(sh, 1000);
    double samples_ms = 1e9, live_ms = 1e9, commit_ms = 1e9;
    for (int run = 0; run < 5; run++) {
        bool cyc = false;
        double t0 = tl_time_seconds();
        int n = gp_shape_samples(sh, g_shs, GP_SHAPE_MAX_SAMPLES, &cyc);
        double ms = (tl_time_seconds() - t0) * 1e3;
        samples_ms = ms < samples_ms ? ms : samples_ms;
        CHECK(n == 516, "o maior retângulo: %d", n);
        t0 = tl_time_seconds();
        gp_live_shape(&ls, &v, &s, t, sh);
        ms = (tl_time_seconds() - t0) * 1e3;
        live_ms = ms < live_ms ? ms : live_ms;
    }
    gp_shape_subdiv(sh, -125);
    GpData* g = object_gpencil(&s, &s.objects[o]);
    GpDrawing* big = gp_frame_drawing_mutable(&g->layers[0].frames[0]);
    for (int k = 0; big && k < 10000; k++) {
        GpPoint p[100];
        for (int i = 0; i < 100; i++) p[i] = (GpPoint){ v3(-2.0f + 0.0004f * (float)i, 0, -1.0f + 0.0002f * (float)k), 0.002f, 1.0f };
        gp_drawing_add_stroke(big, p, 100, 0, false);
    }
    for (int run = 0; run < 5; run++) {
        GpData copy; // the undo step of the shape before shares the drawing
        gp_data_copy(&copy, object_gpencil(&s, &s.objects[o]));
        gp_live_shape(&ls, &v, &s, t, sh);
        double t0 = tl_time_seconds();
        int k = gp_stroke_commit(&s, &ls, 1, false, false, &why);
        double ms = (tl_time_seconds() - t0) * 1e3;
        commit_ms = ms < commit_ms ? ms : commit_ms;
        CHECK(k >= 10001, "confirmado: %d", k);
        gp_data_free(&copy);
    }
    printf("    custo: amostras %.4f ms, ao vivo %.4f ms (516 pontos), confirmar em 10 mil %.3f ms\n", samples_ms, live_ms,
           commit_ms);
    CHECK(samples_ms <= 0.05, "amostras <= 0,05 ms: %.4f", samples_ms);
    CHECK(live_ms <= 0.2, "ao vivo por movimento <= 0,2 ms: %.4f", live_ms);
    CHECK(commit_ms <= 1.0, "confirmar em 10 mil <= 1 ms: %.3f", commit_ms);
    gp_live_free(&ls);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento");
}

static void test_gpencil_shapes(void) {
    test_gpencil_shape_geometry();
    test_gpencil_shape_handles();
    test_gpencil_shape_polyline();
    test_gpencil_shape_arc_curve();
    test_gpencil_shape_stroke();
}
