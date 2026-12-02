// Soft and hard ranges of the number fields (tlender_tests limites), as in Blender: the range a field is drawn with is
// the soft one (the drag stops there), a typed value goes past it up to the hard one (num_limits.h). The rules alone,
// then real ImGui fields driven with synthetic mouse and keys in a context with no window (DragScalar's typed value,
// the drag, the vector fields, the math), the step arrows, and values past the sliders kept by the .tlend.
#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "num_expr.h"
#include "num_limits.h"
#include "ui_numfield.h"

// ImGui's TempInputScalar hands the typed text here (src/ui_expr.c in the app): the math with units, as there.
int tl_imgui_temp_input_apply(const char* buf, int data_type, void* p_data, const char* format, float x0, float y0,
                              float x1, float y1) {
    (void)x0, (void)y0, (void)x1, (void)y1;
    double v = 0.0;
    char err[200];
    if (!num_expr_eval(buf, num_unit_from_format(format), 1.0f, &v, err, sizeof err) || v != v) return 0;
    if (data_type == ImGuiDataType_Float) *(float*)p_data = (float)fmax(-FLT_MAX, fmin(FLT_MAX, v));
    else if (data_type == ImGuiDataType_S32) *(int*)p_data = (int)fmax(-2147483648.0, fmin(2147483647.0, round(v)));
    else return -1;
    return 1;
}

static void test_limites_rules(void) {
    printf("Limites dos campos: as regras (limite suave e duro)\n");
    double lo, hi;
    num_limits_hard(0, 100, 0, &lo, &hi);
    CHECK(lo == 0 && hi == HUGE_VAL, "0..100: o mínimo vale, o máximo é só do arraste");
    num_limits_hard(1, 65536, 0, &lo, &hi);
    CHECK(lo == 1 && hi == HUGE_VAL, "1..65536 (amostras): mínimo 1, sem máximo");
    num_limits_hard(-10, 10, 0, &lo, &hi);
    CHECK(lo == -HUGE_VAL && hi == HUGE_VAL, "-10..10: sem limites ao digitar");
    num_limits_hard(0, 1, 0, &lo, &hi);
    CHECK(lo == 0 && hi == 1, "0..1 (fator): duro como o PROP_FACTOR do Blender");
    num_limits_hard(0, 1, UI_SOFT_MAX, &lo, &hi);
    CHECK(lo == 0 && hi == HUGE_VAL, "0..1 com UI_SOFT_MAX: passa de 1");
    num_limits_hard(0, 9, UI_HARD_RANGE, &lo, &hi);
    CHECK(lo == 0 && hi == 9, "UI_HARD_RANGE: o intervalo é o duro (índices)");
    num_limits_hard(0.5, 40, UI_SOFT_MIN, &lo, &hi);
    CHECK(lo == -HUGE_VAL && hi == HUGE_VAL, "UI_SOFT_MIN: abaixo do mínimo também");
    num_limits_hard(0, 0, 0, &lo, &hi);
    CHECK(lo == -HUGE_VAL && hi == HUGE_VAL, "sem intervalo: sem limites");
    CHECK(num_limits_clamp(1e40, 0, HUGE_VAL, false) == FLT_MAX, "1e40 num float: o maior float, não inf");
    CHECK(num_limits_clamp(5e9, 0, HUGE_VAL, true) == INT_MAX, "5e9 num inteiro: INT_MAX");
    CHECK(num_limits_clamp(-3, 0, HUGE_VAL, false) == 0 && num_limits_clamp(300, 0, HUGE_VAL, false) == 300,
          "o mínimo duro vale, o máximo suave não");
    CHECK(num_limits_clamp(NAN, 1, HUGE_VAL, false) == 1, "NaN: o mínimo");
    double dlo, dhi;
    num_limits_drag_range(0, 100, 300, 300, &dlo, &dhi);
    CHECK(dlo == 0 && dhi == 300, "arraste de um valor digitado além: a faixa vai até ele");
    num_limits_drag_range(0, 100, 280, 300, &dlo, &dhi);
    CHECK(dhi == 300, "e até o valor do começo do arraste");
    // the step arrows of ui_prop_float / ui_prop_int
    CHECK(ui_num_step_value(300, -1, 1, 0, 100, true) == 299 && ui_num_step_value(300, 1, 1, 0, 100, true) == 300,
          "setas num valor além do máximo: < desce 1, > fica (não volta para 100)");
    CHECK(ui_num_step_value(99, 1, 1, 0, 100, true) == 100 && ui_num_step_value(100, 1, 1, 0, 100, true) == 100,
          "setas param no máximo suave");
    CHECK(ui_num_step_value(-5, 1, 1, 0, 100, true) == -4, "abaixo do mínimo: sobe 1");
}

// --- Real ImGui fields ------------------------------------------------------------------------------------------
typedef enum { LF_FLOAT, LF_INT, LF_FLOAT3 } LimFieldKind;

static struct {
    LimFieldKind kind;
    void* v;
    float lo, hi, speed;
    int flags;
    int next_flags;          // ui_next_limits before the field
    bool next_range;         // ui_next_hard_range before the field
    double next_lo, next_hi;
    ImVec2_c min, max;       // the field's rectangle, after the frame
} s_lf;

static void lim_frame(void) {
    igNewFrame();
    igSetNextWindowPos((ImVec2_c){ 0, 0 }, ImGuiCond_Always, (ImVec2_c){ 0, 0 });
    igSetNextWindowSize((ImVec2_c){ 640, 200 }, ImGuiCond_Always);
    igBegin("limites", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    igSetCursorScreenPos((ImVec2_c){ 20, 40 });
    igSetNextItemWidth(600);
    if (s_lf.next_flags) ui_next_limits(s_lf.next_flags);
    if (s_lf.next_range) ui_next_hard_range(s_lf.next_lo, s_lf.next_hi);
    if (s_lf.kind == LF_FLOAT) igDragFloat("##f", (float*)s_lf.v, s_lf.speed, s_lf.lo, s_lf.hi, "%.3f", s_lf.flags);
    else if (s_lf.kind == LF_INT) igDragInt("##i", (int*)s_lf.v, s_lf.speed, (int)s_lf.lo, (int)s_lf.hi, "%d", s_lf.flags);
    else igDragFloat3("##v", (float*)s_lf.v, s_lf.speed, s_lf.lo, s_lf.hi, "%.3f", s_lf.flags);
    s_lf.min = igGetItemRectMin();
    s_lf.max = igGetItemRectMax();
    igEnd();
    igRender();
}

static void lim_frames(int n) {
    for (int i = 0; i < n; i++) lim_frame();
}

// The x of a component's middle (a vector's fields side by side).
static float lim_x(int component) {
    int n = s_lf.kind == LF_FLOAT3 ? 3 : 1;
    return s_lf.min.x + (s_lf.max.x - s_lf.min.x) * ((float)component + 0.5f) / (float)n;
}

// A click without moving types in the field (ConfigDragClickToInputText, as in the app), then the text and Enter.
static void lim_type(int component, const char* text) {
    ImGuiIO* io = igGetIO_Nil();
    float y = (s_lf.min.y + s_lf.max.y) * 0.5f;
    ImGuiIO_AddMousePosEvent(io, lim_x(component), y);
    lim_frames(30); // half a second: the click isn't the second of a double click
    ImGuiIO_AddMouseButtonEvent(io, 0, true);
    lim_frames(2);
    ImGuiIO_AddMouseButtonEvent(io, 0, false);
    lim_frames(3);
    ImGuiIO_AddInputCharactersUTF8(io, text);
    lim_frames(2);
    ImGuiIO_AddKeyEvent(io, ImGuiKey_Enter, true);
    lim_frames(2);
    ImGuiIO_AddKeyEvent(io, ImGuiKey_Enter, false);
    lim_frames(3);
}

// Press, move dx pixels in steps, release.
static void lim_drag(float dx) {
    ImGuiIO* io = igGetIO_Nil();
    float x = lim_x(0), y = (s_lf.min.y + s_lf.max.y) * 0.5f;
    ImGuiIO_AddMousePosEvent(io, x, y);
    lim_frames(30); // half a second: not a double click
    ImGuiIO_AddMouseButtonEvent(io, 0, true);
    lim_frames(2);
    int steps = (int)(fabsf(dx) / 10.0f) + 1;
    for (int i = 1; i <= steps; i++) {
        ImGuiIO_AddMousePosEvent(io, x + dx * (float)i / (float)steps, y);
        lim_frame();
    }
    ImGuiIO_AddMouseButtonEvent(io, 0, false);
    lim_frames(3);
    ImGuiIO_AddMousePosEvent(io, 5, 190); // away from the field
    lim_frames(2);
}

static void lim_field(LimFieldKind kind, void* v, float lo, float hi, float speed, int flags) {
    memset(&s_lf, 0, sizeof s_lf);
    s_lf.kind = kind;
    s_lf.v = v;
    s_lf.lo = lo;
    s_lf.hi = hi;
    s_lf.speed = speed;
    s_lf.flags = flags;
    lim_frames(2);
}

static void test_limites_imgui(void) {
    printf("Limites dos campos: campos do ImGui (digitar, arrastar, vetores, contas)\n");
    ImGuiContext* ctx = igCreateContext(NULL);
    ImGuiIO* io = igGetIO_Nil();
    io->DisplaySize = (ImVec2_c){ 640, 200 };
    io->DeltaTime = 1.0f / 60.0f;
    io->IniFilename = NULL;
    io->LogFilename = NULL;
    io->BackendFlags |= ImGuiBackendFlags_RendererHasTextures; // no renderer: the atlas' textures are never uploaded
    io->ConfigDragClickToInputText = true;                     // main.c's settings
    io->MouseDragThreshold = 10.0f;
    ImFontAtlas_AddFontDefault(io->Fonts, NULL);

    // A float field 0..100 (the old AlwaysClamp fields: ui_prop_float, the sliders, the node sockets)
    float f = 50.0f;
    lim_field(LF_FLOAT, &f, 0.0f, 100.0f, 1.0f, ImGuiSliderFlags_AlwaysClamp);
    lim_type(0, "300");
    CHECK(f == 300.0f, "digitar 300 num campo 0..100: fica 300 (deu %g)", f);
    lim_type(0, "-5");
    CHECK(f == 0.0f, "digitar -5: o mínimo duro 0 vale (deu %g)", f);
    lim_type(0, "2*200");
    CHECK(f == 400.0f, "a conta 2*200 também passa do máximo (deu %g)", f);
    f = 50.0f;
    lim_drag(2000.0f);
    CHECK(f == 100.0f, "arrastar para a direita para no máximo suave 100 (deu %g)", f);
    lim_drag(-2000.0f);
    CHECK(f == 0.0f, "e para a esquerda no mínimo 0 (deu %g)", f);
    f = 300.0f;
    lim_drag(-30.0f);
    CHECK(f > 250.0f && f < 300.0f, "arrastar a partir de 300 para a esquerda sai de 300, sem pular para 100 (deu %g)", f);
    float before = f;
    lim_drag(400.0f);
    CHECK(f == before, "e um arraste novo para a direita não passa de onde ele começou (deu %g)", f);

    // An integer field with a negative minimum: no limit when typing
    int i = 0;
    lim_field(LF_INT, &i, -10.0f, 10.0f, 0.2f, 0);
    lim_type(0, "-500");
    CHECK(i == -500, "inteiro -10..10: digitar -500 fica -500 (deu %d)", i);
    lim_type(0, "1e12");
    CHECK(i == INT_MAX, "1e12 num inteiro: INT_MAX, sem estourar (deu %d)", i);

    // A factor 0..1 stays 0..1, unless the field says the top is soft
    float fac = 0.5f;
    lim_field(LF_FLOAT, &fac, 0.0f, 1.0f, 0.01f, ImGuiSliderFlags_AlwaysClamp);
    lim_type(0, "2");
    CHECK(fac == 1.0f, "fator 0..1: digitar 2 dá 1 (deu %g)", fac);
    s_lf.next_flags = UI_SOFT_MAX;
    lim_type(0, "2");
    CHECK(fac == 2.0f, "fator com ui_next_limits(UI_SOFT_MAX): 2 (deu %g)", fac);

    // An index: UI_HARD_RANGE
    int idx = 3;
    lim_field(LF_INT, &idx, 0.0f, 9.0f, 0.1f, ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE);
    lim_type(0, "50");
    CHECK(idx == 9, "índice 0..9 com UI_HARD_RANGE: 50 dá 9 (deu %d)", idx);

    // ui_next_hard_range: a field drawn 1..10 that takes 0.5..1000
    float r = 2.0f;
    lim_field(LF_FLOAT, &r, 1.0f, 10.0f, 0.1f, ImGuiSliderFlags_AlwaysClamp);
    s_lf.next_range = true, s_lf.next_lo = 0.5, s_lf.next_hi = 1000.0;
    lim_type(0, "0.6");
    CHECK(fabsf(r - 0.6f) < 1e-6f, "ui_next_hard_range(0.5, 1000): 0,6 fica (deu %g)", r);
    lim_type(0, "5000");
    CHECK(r == 1000.0f, "e 5000 dá 1000 (deu %g)", r);
    s_lf.next_range = false;
    lim_type(0, "0.6");
    CHECK(r == 1.0f, "o ajuste vale só para um campo: sem ele, o mínimo 1 volta (deu %g)", r);

    // A vector: the next-field settings hold for each component
    float vec[3] = { 0, 0, 0 };
    lim_field(LF_FLOAT3, vec, -5.0f, 5.0f, 0.1f, 0);
    lim_type(2, "50");
    CHECK(vec[2] == 50.0f, "vetor -5..5: digitar 50 no Z fica 50 (deu %g)", vec[2]);
    s_lf.next_flags = UI_HARD_RANGE;
    lim_type(2, "50");
    CHECK(vec[2] == 5.0f, "vetor com ui_next_limits(UI_HARD_RANGE): o Z fica em 5 (deu %g)", vec[2]);
    lim_type(0, "-50");
    CHECK(vec[0] == -5.0f, "e o X em -5 (deu %g)", vec[0]);
    lim_drag(3000.0f);
    CHECK(vec[0] == 5.0f, "arrastar o X para no máximo suave 5 (deu %g)", vec[0]);

    igDestroyContext(ctx);
}

// Values past the sliders go through the .tlend and come back (the file used to refuse a resolution over 100 %, and
// to reset a filter wider than 10 px).
static void test_limites_file(void) {
    printf("Limites dos campos: valores além do slider no .tlend\n");
    static Scene a, b;
    scene_init_default(&a);
    RenderSettings* r = &a.render;
    r->res_percent = 250;
    r->samples = 200000;
    r->filter_width = 25.0f;
    r->mb_shutter = 250.0f;
    r->volume_max_steps = 100000;
    r->x_cache_passes = 1000;
    a.world.map_resolution = 8192;
    const char* path = "tlender_test_limites.tlend";
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&a, &v, path, err, sizeof err), "salvar: %s", err);
    bool ok = scene_load_file(&b, NULL, path, err, sizeof err);
    CHECK(ok, "abrir: %s", err);
    if (ok) {
        const RenderSettings* q = &b.render;
        CHECK(q->res_percent == 250, "resolução 250 %% (deu %d)", q->res_percent);
        CHECK(q->samples == 200000, "200000 amostras (deu %d)", q->samples);
        CHECK(q->filter_width == 25.0f, "filtro de 25 px (deu %g)", q->filter_width);
        CHECK(q->mb_shutter == 250.0f, "obturador de 250 quadros (deu %g)", q->mb_shutter);
        CHECK(q->volume_max_steps == 100000, "100000 passos de volume (deu %d)", q->volume_max_steps);
        CHECK(q->x_cache_passes == 1000, "1000 passadas do cache (deu %d)", q->x_cache_passes);
        CHECK(b.world.map_resolution == 8192, "mapa do World 8192 (deu %d)", b.world.map_resolution);
        scene_clear(&b);
    }
    scene_clear(&a);
    remove(path);
}

static void test_limites_all(void) {
    test_limites_rules();
    test_limites_imgui();
    test_limites_file();
}
