#include "comp_nodes.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// Blender 5.1's compositor node declarations (dumped from the running Blender: names, identifiers, defaults, menus).

static NodeDef g_cdefs[CMP_NODE_TYPE_COUNT];
static bool g_ready;

static NodeDef* def_begin(int type, const char* idname, const char* label, int category, float width) {
    NodeDef* d = &g_cdefs[type - CMP_NODE_FIRST];
    memset(d, 0, sizeof *d);
    d->type = type;
    d->idname = idname;
    d->label = label;
    d->category = category;
    d->width = width;
    return d;
}

#define BIG 1e9f
static SocketDef* add_in(NodeDef* d, const char* name, const char* ident, const char* label, int type, float a, float b,
                         float c, float lo, float hi, int flags) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->ident = ident;
    s->label = label;
    s->type = (uint8_t)type;
    s->flags = (uint16_t)flags;
    s->def[0] = a;
    s->def[1] = b;
    s->def[2] = c;
    s->def[3] = 1.0f;
    s->min = lo;
    s->max = hi;
    s->panel = (uint8_t)d->npanels;
    return s;
}
// Image inputs: no value shown (hide_value in Blender)
static void in_image(NodeDef* d, const char* name, const char* label, float v) {
    add_in(d, name, NULL, label, SOCK_COLOR, v, v, v, 0, 1, SOCKF_HIDE_VALUE);
}
static void in_color(NodeDef* d, const char* name, const char* ident, const char* label, float r, float g, float b) {
    add_in(d, name, ident, label, SOCK_COLOR, r, g, b, 0, 1, 0);
}
static void in_float(NodeDef* d, const char* name, const char* ident, const char* label, float v, float lo, float hi) {
    add_in(d, name, ident, label, SOCK_FLOAT, v, 0, 0, lo, hi, 0);
}
static void in_fac(NodeDef* d, const char* name, const char* ident, const char* label, float v) {
    add_in(d, name, ident, label, SOCK_FLOAT, v, 0, 0, 0, 1, SOCKF_FACTOR);
}
static void in_angle(NodeDef* d, const char* name, const char* ident, const char* label, float v, float lo, float hi) {
    add_in(d, name, ident, label, SOCK_FLOAT, v, 0, 0, lo, hi, SOCKF_ANGLE);
}
static void in_int(NodeDef* d, const char* name, const char* ident, const char* label, int v, int lo, int hi) {
    add_in(d, name, ident, label, SOCK_FLOAT, (float)v, 0, 0, (float)lo, (float)hi, SOCKF_INT);
}
static void in_vec2(NodeDef* d, const char* name, const char* label, float x, float y, float lo, float hi) {
    add_in(d, name, NULL, label, SOCK_VECTOR, x, y, 0, lo, hi, SOCKF_VEC2);
}
static void in_bool(NodeDef* d, const char* name, const char* label, bool v) {
    add_in(d, name, NULL, label, SOCK_FLOAT, v ? 1.0f : 0.0f, 0, 0, 0, 1, SOCKF_BOOL);
}
static void in_menu(NodeDef* d, const char* name, const char* label, const char* const* items, const int* values, int n,
                    int def) {
    SocketDef* s = add_in(d, name, NULL, label, SOCK_FLOAT, (float)def, 0, 0, 0, 0, SOCKF_MENU);
    s->items = items;
    s->item_values = values;
    s->nitems = n;
}
// A node setting kept as a socket value (Blender keeps it as a node property): never linked.
static void setting_float(NodeDef* d, const char* name, const char* label, float v, float lo, float hi, int flags) {
    add_in(d, name, NULL, label, SOCK_FLOAT, v, 0, 0, lo, hi, flags | SOCKF_NO_LINK);
}
static void out(NodeDef* d, const char* name, const char* label, int type) {
    SocketDef* s = &d->out[d->nout++];
    s->name = name;
    s->label = label;
    s->type = (uint8_t)type;
}
static void panel(NodeDef* d, const char* label) { d->panels[d->npanels++] = label; }
static void prop(NodeDef* d, const char* label, const char* const* items, int count, int def) {
    PropDef* p = &d->props[d->nprops++];
    p->label = label;
    p->items = items;
    p->count = count;
    p->def = def;
}

#define N_ITEMS(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const char* const CURVE_EXTEND_ITEMS[] = { "Estender horizontal", "Estender extrapolado" };

static const char* const BLUR_TYPES[] = { "Plano", "Tenda", "Quadrático", "Cúbico", "Gaussiano", "Gaussiano rápido",
                                          "Catrom", "Mitch" };
static const int BLUR_VALUES[] = { 0, 1, 2, 3, 5, 7, 4, 6 };
static const char* const GLARE_TYPES[] = { "Bloom", "Fantasmas", "Riscos", "Brilho de névoa", "Estrela simples",
                                           "Raios de sol" };
static const int GLARE_VALUES[] = { 4, 3, 2, 1, 0, 5 };
static const char* const QUALITIES[] = { "Alta", "Média", "Baixa" };
static const char* const ALPHA_OVER_TYPES[] = { "Sobre", "Sobre disjunto", "Sobre conjunto" };
static const char* const BALANCE_TYPES[] = { "Lift/Gamma/Gain", "Offset/Power/Slope (ASC-CDL)", "Ponto branco" };
static const char* const SET_ALPHA_TYPES[] = { "Aplicar máscara", "Substituir alfa" };
static const char* const FILTER_TYPES[] = { "Suavizar", "Nitidez em caixa", "Nitidez em losango", "Laplace", "Sobel",
                                            "Prewitt", "Kirsch", "Sombra" };
static const int FILTER_VALUES[] = { 0, 1, 7, 2, 3, 4, 5, 6 };
static const char* const DILATE_TYPES[] = { "Passos", "Limiar", "Distância", "Pluma" };
static const char* const FALLOFFS[] = { "Suave", "Esfera", "Raiz", "Quadrado inverso", "Aguda", "Linear" };
static const int FALLOFF_VALUES[] = { 0, 1, 2, 7, 3, 4 };
static const char* const LENS_TYPES[] = { "Radial", "Horizontal" };
static const char* const SCALE_TYPES[] = { "Relativo", "Absoluto", "Tamanho da cena", "Tamanho do render" };
static const char* const FRAME_TYPES[] = { "Esticar", "Ajustar", "Cortar" };
static const char* const INTERPOLATIONS[] = { "Mais próximo", "Bilinear", "Bicúbica", "Anisotrópica" };
static const char* const EXTENSIONS[] = { "Recortar", "Estender", "Repetir" };
static const char* const KUWAHARA_TYPES[] = { "Clássico", "Anisotrópico" };
static const char* const DISTORTION_TYPES[] = { "Remover distorção", "Distorcer" };
static const char* const MASK_OPS[] = { "Adicionar", "Subtrair", "Multiplicar", "Não" };
static const char* const DENOISE_PREFILTERS[] = { "Nenhum", "Rápido", "Preciso" };
static const int DENOISE_PREFILTER_VALUES[] = { 1, 0, 2 };
static const char* const DENOISE_QUALITIES[] = { "Seguir a cena", "Alta", "Equilibrada", "Rápida" };
static const char* const COLOR_MODES[] = { "RGB", "HSV", "HSL", "YCbCr", "YUV" };
static const char* const YCC_MODES[] = { "ITU 601", "ITU 709", "JPEG" };
static const char* const TONEMAP_TYPES[] = { "R/D Fotorreceptor", "Rh Simples" };
static const int TONEMAP_VALUES[] = { 1, 0 };
static const char* const BOKEH_TYPES[] = { "Octógono", "Heptágono", "Hexágono", "Pentágono", "Quadrado", "Triângulo",
                                           "Círculo" };
static const int BOKEH_VALUES[] = { 8, 7, 6, 5, 4, 3, 0 };

// Interpolation and the X / Y extension of the transform nodes.
static void realization_menus(NodeDef* d) {
    in_menu(d, "Interpolation", "Interpolação", INTERPOLATIONS, NULL, N_ITEMS(INTERPOLATIONS), CMP_INTERP_BILINEAR);
    in_menu(d, "Extension X", "Extensão X", EXTENSIONS, NULL, N_ITEMS(EXTENSIONS), CMP_EXT_CLIP);
    in_menu(d, "Extension Y", "Extensão Y", EXTENSIONS, NULL, N_ITEMS(EXTENSIONS), CMP_EXT_CLIP);
}

static void build(void) {
    NodeDef* d;
    // --- Input ---
    d = def_begin(CMP_NODE_RLAYERS, "CompositorNodeRLayers", "Camadas de render", NODECAT_INPUT, 200);
    out(d, "Image", "Imagem", SOCK_COLOR);
    out(d, "Alpha", "Alfa", SOCK_FLOAT);
    out(d, "Depth", "Profundidade", SOCK_FLOAT);
    out(d, "Normal", "Normal", SOCK_VECTOR);
    out(d, "DiffCol", "Cor difusa", SOCK_COLOR);
    out(d, "Noisy Image", "Imagem com ruído", SOCK_COLOR);
    out(d, "Vector", "Vetor", SOCK_VECTOR);
    out(d, "Denoising Normal", "Normal do denoiser", SOCK_VECTOR);
    out(d, "Denoising Albedo", "Albedo do denoiser", SOCK_COLOR);
    out(d, "AO", "AO", SOCK_FLOAT);
    out(d, "Shadow Catcher", "Sombra (shadow catcher)", SOCK_FLOAT);
    out(d, "TlObjectMatte", "Máscara dos objetos", SOCK_FLOAT);
    out(d, "TlCatcherMatte", "Máscara do shadow catcher", SOCK_FLOAT);
    out(d, "TlVolume", "Volume", SOCK_COLOR);

    d = def_begin(CMP_NODE_IMAGE, "CompositorNodeImage", "Imagem", NODECAT_INPUT, 170);
    out(d, "Image", "Imagem", SOCK_COLOR);
    out(d, "Alpha", "Alfa", SOCK_FLOAT);

    d = def_begin(CMP_NODE_RGB, "CompositorNodeRGB", "Cor", NODECAT_INPUT, 140);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(CMP_NODE_GROUP_INPUT, "NodeGroupInput", "Entrada do grupo", NODECAT_INPUT, 140);

    d = def_begin(CMP_NODE_BOKEH_IMAGE, "CompositorNodeBokehImage", "Imagem de bokeh", NODECAT_INPUT, 160);
    in_int(d, "Flaps", NULL, "Lâminas", 5, 3, 24);
    in_angle(d, "Angle", NULL, "Ângulo", 0.0f, -BIG, BIG);
    in_fac(d, "Roundness", NULL, "Arredondamento", 0.0f);
    in_fac(d, "Catadioptric Size", NULL, "Tamanho catadióptrico", 0.0f);
    in_float(d, "Color Shift", NULL, "Desvio de cor", 0.0f, -1.0f, 1.0f);
    out(d, "Image", "Imagem", SOCK_COLOR);

    // --- Output ---
    d = def_begin(CMP_NODE_GROUP_OUTPUT, "NodeGroupOutput", "Saída do grupo", NODECAT_OUTPUT, 140);
    add_in(d, "Image", NULL, "Imagem", SOCK_COLOR, 0, 0, 0, 0, 1, 0);

    d = def_begin(CMP_NODE_COMPOSITE, "CompositorNodeComposite", "Composto", NODECAT_OUTPUT, 140);
    add_in(d, "Image", NULL, "Imagem", SOCK_COLOR, 0, 0, 0, 0, 1, 0);

    d = def_begin(CMP_NODE_VIEWER, "CompositorNodeViewer", "Visualizador", NODECAT_OUTPUT, 140);
    add_in(d, "Image", NULL, "Imagem", SOCK_COLOR, 0, 0, 0, 0, 1, 0);

    d = def_begin(CMP_NODE_FILE_OUTPUT, "CompositorNodeOutputFile", "Saída de arquivo", NODECAT_OUTPUT, 200);
    add_in(d, "Image", NULL, "Imagem", SOCK_COLOR, 0, 0, 0, 0, 1, 0);

    // --- Color ---
    d = def_begin(CMP_NODE_ALPHA_OVER, "CompositorNodeAlphaOver", "Sobreposição alfa", NODECAT_COLOR, 160);
    in_color(d, "Background", NULL, "Fundo", 1, 1, 1);
    in_color(d, "Foreground", NULL, "Frente", 1, 1, 1);
    in_fac(d, "Factor", "Fac", "Fator", 1.0f);
    in_menu(d, "Type", "Tipo", ALPHA_OVER_TYPES, NULL, N_ITEMS(ALPHA_OVER_TYPES), CMP_ALPHAOVER_OVER);
    in_bool(d, "Straight Alpha", "Alfa direto", false);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_CURVE_RGB, "CompositorNodeCurveRGB", "Curvas RGB", NODECAT_COLOR, 220);
    add_in(d, "Image", NULL, "Imagem", SOCK_COLOR, 1, 1, 1, 0, 1, 0);
    in_fac(d, "Factor", "Fac", "Fator", 1.0f);
    in_color(d, "Black Level", NULL, "Nível de preto", 0, 0, 0);
    in_color(d, "White Level", NULL, "Nível de branco", 1, 1, 1);
    out(d, "Image", "Imagem", SOCK_COLOR);
    prop(d, "Extensão", CURVE_EXTEND_ITEMS, 2, 1);

    d = def_begin(CMP_NODE_COLOR_BALANCE, "CompositorNodeColorBalance", "Balanço de cor", NODECAT_COLOR, 180);
    in_image(d, "Image", "Imagem", 1.0f);
    in_fac(d, "Factor", "Fac", "Fator", 1.0f);
    in_menu(d, "Type", "Tipo", BALANCE_TYPES, NULL, N_ITEMS(BALANCE_TYPES), CMP_BALANCE_LGG);
    panel(d, "Lift");
    add_in(d, "Lift", "Base Lift", "Lift", SOCK_FLOAT, 0, 0, 0, -1.0f, 1.0f, SOCKF_FACTOR);
    in_color(d, "Lift", "Color Lift", "Cor do lift", 1, 1, 1);
    panel(d, "Gamma");
    add_in(d, "Gamma", "Base Gamma", "Gamma", SOCK_FLOAT, 1, 0, 0, 0.0f, 2.0f, SOCKF_FACTOR);
    in_color(d, "Gamma", "Color Gamma", "Cor do gamma", 1, 1, 1);
    panel(d, "Gain");
    add_in(d, "Gain", "Base Gain", "Gain", SOCK_FLOAT, 1, 0, 0, 0.0f, 2.0f, SOCKF_FACTOR);
    in_color(d, "Gain", "Color Gain", "Cor do gain", 1, 1, 1);
    panel(d, "Offset");
    add_in(d, "Offset", "Base Offset", "Offset", SOCK_FLOAT, 0, 0, 0, -1.0f, 1.0f, SOCKF_FACTOR);
    in_color(d, "Offset", "Color Offset", "Cor do offset", 0, 0, 0);
    panel(d, "Power");
    add_in(d, "Power", "Base Power", "Power", SOCK_FLOAT, 1, 0, 0, 0.0f, 2.0f, SOCKF_FACTOR);
    in_color(d, "Power", "Color Power", "Cor do power", 1, 1, 1);
    panel(d, "Slope");
    add_in(d, "Slope", "Base Slope", "Slope", SOCK_FLOAT, 1, 0, 0, 0.0f, 2.0f, SOCKF_FACTOR);
    in_color(d, "Slope", "Color Slope", "Cor do slope", 1, 1, 1);
    panel(d, "Ponto branco");
    in_float(d, "Temperature", "Input Temperature", "Temperatura de entrada", 6500.0f, 1800.0f, 100000.0f);
    in_float(d, "Tint", "Input Tint", "Tinta de entrada", 10.0f, -150.0f, 150.0f);
    in_float(d, "Temperature", "Output Temperature", "Temperatura de saída", 6500.0f, 1800.0f, 100000.0f);
    in_float(d, "Tint", "Output Tint", "Tinta de saída", 10.0f, -150.0f, 150.0f);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_HUE_SAT, "CompositorNodeHueSat", "Matiz/Saturação/Valor", NODECAT_COLOR, 160);
    in_image(d, "Image", "Imagem", 1.0f);
    in_fac(d, "Hue", NULL, "Matiz", 0.5f);
    add_in(d, "Saturation", NULL, "Saturação", SOCK_FLOAT, 1, 0, 0, 0, 2, SOCKF_FACTOR);
    add_in(d, "Value", NULL, "Valor", SOCK_FLOAT, 1, 0, 0, 0, 2, SOCKF_FACTOR);
    in_fac(d, "Factor", "Fac", "Fator", 1.0f);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_BRIGHT_CONTRAST, "CompositorNodeBrightContrast", "Brilho/Contraste", NODECAT_COLOR, 150);
    in_image(d, "Image", "Imagem", 1.0f);
    in_float(d, "Brightness", "Bright", "Brilho", 0.0f, -100.0f, 100.0f);
    in_float(d, "Contrast", NULL, "Contraste", 0.0f, -100.0f, 100.0f);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_EXPOSURE, "CompositorNodeExposure", "Exposição", NODECAT_COLOR, 140);
    in_image(d, "Image", "Imagem", 1.0f);
    in_float(d, "Exposure", NULL, "Exposição", 0.0f, -10.0f, 10.0f);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_INVERT, "CompositorNodeInvert", "Inverter cor", NODECAT_COLOR, 140);
    in_image(d, "Color", "Cor", 1.0f);
    in_fac(d, "Factor", "Fac", "Fator", 1.0f);
    in_bool(d, "Invert Color", "Inverter cor", true);
    in_bool(d, "Invert Alpha", "Inverter alfa", false);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(CMP_NODE_RGB_TO_BW, "CompositorNodeRGBToBW", "RGB para P&B", NODECAT_COLOR, 140);
    add_in(d, "Image", NULL, "Imagem", SOCK_COLOR, 0.8f, 0.8f, 0.8f, 0, 1, 0);
    out(d, "Val", "Valor", SOCK_FLOAT);

    d = def_begin(CMP_NODE_POSTERIZE, "CompositorNodePosterize", "Posterizar", NODECAT_COLOR, 140);
    in_image(d, "Image", "Imagem", 1.0f);
    in_float(d, "Steps", NULL, "Passos", 8.0f, 2.0f, 1024.0f);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_SET_ALPHA, "CompositorNodeSetAlpha", "Definir alfa", NODECAT_COLOR, 140);
    in_image(d, "Image", "Imagem", 1.0f);
    in_float(d, "Alpha", NULL, "Alfa", 1.0f, 0.0f, 1.0f);
    in_menu(d, "Type", "Tipo", SET_ALPHA_TYPES, NULL, N_ITEMS(SET_ALPHA_TYPES), CMP_SETALPHA_APPLY);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_TONEMAP, "CompositorNodeTonemap", "Mapeamento de tons", NODECAT_COLOR, 170);
    in_image(d, "Image", "Imagem", 1.0f);
    in_menu(d, "Type", "Tipo", TONEMAP_TYPES, TONEMAP_VALUES, N_ITEMS(TONEMAP_TYPES), CMP_TONEMAP_PHOTORECEPTOR);
    in_float(d, "Key", NULL, "Chave", 0.18f, 0.0f, 1.0f);
    in_float(d, "Balance", NULL, "Equilíbrio", 1.0f, 0.001f, 10.0f);
    in_float(d, "Gamma", NULL, "Gama", 1.0f, 0.001f, 3.0f);
    in_float(d, "Intensity", NULL, "Intensidade", 0.0f, -8.0f, 8.0f);
    in_float(d, "Contrast", NULL, "Contraste", 0.0f, 0.0f, 1.0f);
    in_fac(d, "Light Adaptation", NULL, "Adaptação à luz", 0.0f);
    in_fac(d, "Chromatic Adaptation", NULL, "Adaptação cromática", 0.0f);
    out(d, "Image", "Imagem", SOCK_COLOR);

    // --- Filter ---
    d = def_begin(CMP_NODE_BLUR, "CompositorNodeBlur", "Desfoque", NODECAT_CMP_FILTER, 160);
    in_image(d, "Image", "Imagem", 1.0f);
    in_vec2(d, "Size", "Tamanho", 0.0f, 0.0f, 0.0f, 2048.0f);
    in_menu(d, "Type", "Tipo", BLUR_TYPES, BLUR_VALUES, N_ITEMS(BLUR_TYPES), CMP_BLUR_GAUSS);
    in_bool(d, "Extend Bounds", "Estender os limites", false);
    in_bool(d, "Separable", "Separável", true);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_BOKEH_BLUR, "CompositorNodeBokehBlur", "Desfoque bokeh", NODECAT_CMP_FILTER, 160);
    in_image(d, "Image", "Imagem", 0.8f);
    add_in(d, "Bokeh", NULL, "Bokeh", SOCK_COLOR, 1, 1, 1, 0, 1, 0);
    in_float(d, "Size", NULL, "Tamanho", 0.0f, 0.0f, 1000.0f);
    in_float(d, "Mask", NULL, "Máscara", 1.0f, 0.0f, 1.0f);
    in_bool(d, "Extend Bounds", "Estender os limites", false);
    out(d, "Image", "Imagem", SOCK_COLOR);

    // Defocus keeps its settings as node properties in Blender (NodeDefocus): settings here.
    d = def_begin(CMP_NODE_DEFOCUS, "CompositorNodeDefocus", "Desfoque de lente", NODECAT_CMP_FILTER, 170);
    add_in(d, "Image", NULL, "Imagem", SOCK_COLOR, 1, 1, 1, 0, 1, 0);
    in_float(d, "Z", NULL, "Z", 1.0f, 0.0f, BIG);
    in_menu(d, "bokeh", "Bokeh", BOKEH_TYPES, BOKEH_VALUES, N_ITEMS(BOKEH_TYPES), CMP_DEFOCUS_CIRCLE);
    setting_float(d, "angle", "Ângulo", 0.0f, 0.0f, 1.5707964f, SOCKF_ANGLE);
    setting_float(d, "f_stop", "F-stop", 128.0f, 0.0f, 128.0f, 0);
    setting_float(d, "blur_max", "Desfoque máximo", 16.0f, 0.0f, 10000.0f, 0);
    add_in(d, "use_zbuffer", NULL, "Usar a profundidade (Z)", SOCK_FLOAT, 0, 0, 0, 0, 1, SOCKF_BOOL);
    setting_float(d, "z_scale", "Escala do Z", 1.0f, 0.0f, 1000.0f, 0);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_GLARE, "CompositorNodeGlare", "Brilho", NODECAT_CMP_FILTER, 180);
    in_image(d, "Image", "Imagem", 1.0f);
    in_menu(d, "Type", "Tipo", GLARE_TYPES, GLARE_VALUES, N_ITEMS(GLARE_TYPES), CMP_GLARE_STREAKS);
    in_menu(d, "Quality", "Qualidade", QUALITIES, NULL, N_ITEMS(QUALITIES), CMP_GLARE_QUALITY_MEDIUM);
    panel(d, "Realces");
    in_float(d, "Threshold", "Highlights Threshold", "Limiar", 1.0f, 0.0f, BIG);
    in_fac(d, "Smoothness", "Highlights Smoothness", "Suavidade", 0.1f);
    in_bool(d, "Clamp", "Clamp Highlights", false);
    d->in[d->nin - 1].ident = "Clamp Highlights";
    d->in[d->nin - 1].label = "Limitar";
    in_float(d, "Maximum", "Maximum Highlights", "Máximo", 10.0f, 0.0f, BIG);
    panel(d, "Ajustar");
    in_fac(d, "Strength", NULL, "Força", 1.0f);
    in_fac(d, "Saturation", NULL, "Saturação", 1.0f);
    in_color(d, "Tint", NULL, "Tinta", 1, 1, 1);
    panel(d, "Brilho");
    in_fac(d, "Size", NULL, "Tamanho", 0.5f);
    in_int(d, "Streaks", NULL, "Riscos", 4, 1, 16);
    in_angle(d, "Streaks Angle", NULL, "Ângulo dos riscos", 0.0f, -BIG, BIG);
    in_int(d, "Iterations", NULL, "Iterações", 3, 2, 5);
    in_fac(d, "Fade", NULL, "Esmaecer", 0.9f);
    in_fac(d, "Color Modulation", NULL, "Modulação de cor", 0.25f);
    in_bool(d, "Diagonal", "Diagonal", true);
    d->in[d->nin - 1].ident = "Diagonal Star";
    add_in(d, "Sun Position", NULL, "Posição do sol", SOCK_VECTOR, 0.5f, 0.5f, 0, 0, 1, SOCKF_VEC2);
    in_fac(d, "Jitter", NULL, "Variação", 0.0f);
    out(d, "Image", "Imagem", SOCK_COLOR);
    out(d, "Glare", "Brilho", SOCK_COLOR);
    out(d, "Highlights", "Realces", SOCK_COLOR);

    d = def_begin(CMP_NODE_DENOISE, "CompositorNodeDenoise", "Remover ruído", NODECAT_CMP_FILTER, 170);
    in_image(d, "Image", "Imagem", 1.0f);
    add_in(d, "Albedo", NULL, "Albedo", SOCK_COLOR, 1, 1, 1, 0, 1, SOCKF_HIDE_VALUE);
    add_in(d, "Normal", NULL, "Normal", SOCK_VECTOR, 0, 0, 0, -1, 1, SOCKF_HIDE_VALUE);
    in_bool(d, "HDR", "HDR", true);
    in_menu(d, "Prefilter", "Pré-filtro", DENOISE_PREFILTERS, DENOISE_PREFILTER_VALUES, N_ITEMS(DENOISE_PREFILTERS),
            CMP_DENOISE_PREFILTER_ACCURATE);
    in_menu(d, "Quality", "Qualidade", DENOISE_QUALITIES, NULL, N_ITEMS(DENOISE_QUALITIES), CMP_DENOISE_QUALITY_SCENE);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_FILTER, "CompositorNodeFilter", "Filtro", NODECAT_CMP_FILTER, 150);
    in_image(d, "Image", "Imagem", 1.0f);
    in_fac(d, "Factor", "Fac", "Fator", 1.0f);
    in_menu(d, "Type", "Tipo", FILTER_TYPES, FILTER_VALUES, N_ITEMS(FILTER_TYPES), CMP_FILTER_SOFT);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_DILATE_ERODE, "CompositorNodeDilateErode", "Dilatar/Erodir", NODECAT_CMP_FILTER, 160);
    in_float(d, "Mask", NULL, "Máscara", 0.0f, 0.0f, 1.0f);
    in_int(d, "Size", NULL, "Tamanho", 0, -5000, 5000);
    in_menu(d, "Type", "Tipo", DILATE_TYPES, NULL, N_ITEMS(DILATE_TYPES), CMP_DILATE_STEP);
    in_float(d, "Falloff Size", NULL, "Tamanho do decaimento", 0.0f, 0.0f, BIG);
    in_menu(d, "Falloff", "Decaimento", FALLOFFS, FALLOFF_VALUES, N_ITEMS(FALLOFFS), CMP_FALLOFF_SMOOTH);
    out(d, "Mask", "Máscara", SOCK_FLOAT);

    d = def_begin(CMP_NODE_KUWAHARA, "CompositorNodeKuwahara", "Kuwahara", NODECAT_CMP_FILTER, 160);
    in_image(d, "Image", "Imagem", 1.0f);
    in_float(d, "Size", NULL, "Tamanho", 6.0f, 0.0f, BIG);
    in_menu(d, "Type", "Tipo", KUWAHARA_TYPES, NULL, N_ITEMS(KUWAHARA_TYPES), CMP_KUWAHARA_ANISOTROPIC);
    in_int(d, "Uniformity", NULL, "Uniformidade", 4, 0, 50);
    in_fac(d, "Sharpness", NULL, "Nitidez", 1.0f);
    add_in(d, "Eccentricity", NULL, "Excentricidade", SOCK_FLOAT, 1, 0, 0, 0, 2, SOCKF_FACTOR);
    in_bool(d, "High Precision", "Alta precisão", false);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_PIXELATE, "CompositorNodePixelate", "Pixelizar", NODECAT_CMP_FILTER, 140);
    in_image(d, "Color", "Cor", 0.8f);
    in_int(d, "Size", NULL, "Tamanho", 1, 1, 4096);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(CMP_NODE_VECTOR_BLUR, "CompositorNodeVecBlur", "Desfoque vetorial", NODECAT_CMP_FILTER, 160);
    in_image(d, "Image", "Imagem", 1.0f);
    add_in(d, "Speed", NULL, "Velocidade", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE);
    add_in(d, "Depth", "Z", "Profundidade", SOCK_FLOAT, 0, 0, 0, 0, BIG, SOCKF_HIDE_VALUE);
    in_int(d, "Samples", NULL, "Amostras", 32, 1, 256);
    in_float(d, "Shutter", NULL, "Obturador", 0.5f, 0.0f, BIG);
    out(d, "Image", "Imagem", SOCK_COLOR);

    // --- Keying ---
    d = def_begin(CMP_NODE_KEYING, "CompositorNodeKeying", "Keying", NODECAT_CMP_KEYING, 175);
    in_image(d, "Image", "Imagem", 0.8f);
    in_color(d, "Key Color", NULL, "Cor do fundo", 1, 1, 1);
    panel(d, "Pré-processamento");
    in_int(d, "Blur Size", "Preprocess Blur Size", "Desfoque", 0, 0, 2048);
    panel(d, "Chave");
    in_fac(d, "Balance", "Key Balance", "Equilíbrio", 0.5f);
    panel(d, "Ajuste");
    in_fac(d, "Black Level", NULL, "Nível de preto", 0.0f);
    in_fac(d, "White Level", NULL, "Nível de branco", 1.0f);
    panel(d, "Bordas");
    in_int(d, "Size", "Edge Search Size", "Tamanho", 3, 0, 100);
    in_fac(d, "Tolerance", "Edge Tolerance", "Tolerância", 0.1f);
    panel(d, "Máscaras");
    in_fac(d, "Garbage Matte", NULL, "Máscara de lixo", 0.0f);
    in_fac(d, "Core Matte", NULL, "Máscara do núcleo", 0.0f);
    panel(d, "Pós-processamento");
    in_int(d, "Blur Size", "Postprocess Blur Size", "Desfoque", 0, 0, 2048);
    in_int(d, "Dilate Size", "Postprocess Dilate Size", "Dilatar", 0, -100, 100);
    in_int(d, "Feather Size", "Postprocess Feather Size", "Pluma", 0, -100, 100);
    in_menu(d, "Feather Falloff", "Decaimento da pluma", FALLOFFS, FALLOFF_VALUES, N_ITEMS(FALLOFFS), CMP_FALLOFF_SMOOTH);
    panel(d, "Remover reflexo");
    in_fac(d, "Strength", "Despill Strength", "Força", 1.0f);
    in_fac(d, "Balance", "Despill Balance", "Equilíbrio", 0.5f);
    out(d, "Image", "Imagem", SOCK_COLOR);
    out(d, "Matte", "Máscara", SOCK_FLOAT);
    out(d, "Edges", "Bordas", SOCK_FLOAT);

    d = def_begin(CMP_NODE_CHROMA_MATTE, "CompositorNodeChromaMatte", "Chroma key", NODECAT_CMP_KEYING, 160);
    in_image(d, "Image", "Imagem", 1.0f);
    in_color(d, "Key Color", NULL, "Cor do fundo", 1, 1, 1);
    in_angle(d, "Minimum", NULL, "Mínimo", 0.17453292f, 0.0f, 3.1415927f);
    in_angle(d, "Maximum", NULL, "Máximo", 0.5235988f, 0.0f, 3.1415927f);
    in_fac(d, "Falloff", NULL, "Decaimento", 1.0f);
    out(d, "Image", "Imagem", SOCK_COLOR);
    out(d, "Matte", "Máscara", SOCK_FLOAT);

    // --- Mask ---
    d = def_begin(CMP_NODE_ELLIPSE_MASK, "CompositorNodeEllipseMask", "Máscara elíptica", NODECAT_CMP_MASK, 160);
    in_menu(d, "Operation", "Operação", MASK_OPS, NULL, N_ITEMS(MASK_OPS), CMP_MASK_ADD);
    in_fac(d, "Mask", NULL, "Máscara", 0.0f);
    in_fac(d, "Value", NULL, "Valor", 1.0f);
    add_in(d, "Position", NULL, "Posição", SOCK_VECTOR, 0.5f, 0.5f, 0, 0, 1, SOCKF_VEC2);
    add_in(d, "Size", NULL, "Tamanho", SOCK_VECTOR, 0.2f, 0.1f, 0, 0, 1, SOCKF_VEC2);
    in_angle(d, "Rotation", NULL, "Rotação", 0.0f, -BIG, BIG);
    out(d, "Mask", "Máscara", SOCK_FLOAT);

    d = def_begin(CMP_NODE_BOX_MASK, "CompositorNodeBoxMask", "Máscara retangular", NODECAT_CMP_MASK, 160);
    in_menu(d, "Operation", "Operação", MASK_OPS, NULL, N_ITEMS(MASK_OPS), CMP_MASK_ADD);
    in_fac(d, "Mask", NULL, "Máscara", 0.0f);
    in_fac(d, "Value", NULL, "Valor", 1.0f);
    add_in(d, "Position", NULL, "Posição", SOCK_VECTOR, 0.5f, 0.5f, 0, 0, 1, SOCKF_VEC2);
    add_in(d, "Size", NULL, "Tamanho", SOCK_VECTOR, 0.2f, 0.1f, 0, 0, 1, SOCKF_VEC2);
    in_angle(d, "Rotation", NULL, "Rotação", 0.0f, -BIG, BIG);
    out(d, "Mask", "Máscara", SOCK_FLOAT);

    // --- Transform ---
    d = def_begin(CMP_NODE_TRANSFORM, "CompositorNodeTransform", "Transformar", NODECAT_CMP_TRANSFORM, 160);
    in_image(d, "Image", "Imagem", 0.8f);
    in_float(d, "X", NULL, "X", 0.0f, -BIG, BIG);
    in_float(d, "Y", NULL, "Y", 0.0f, -BIG, BIG);
    in_angle(d, "Angle", NULL, "Ângulo", 0.0f, -BIG, BIG);
    in_float(d, "Scale", NULL, "Escala", 1.0f, 0.0001f, BIG);
    realization_menus(d);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_SCALE, "CompositorNodeScale", "Escala", NODECAT_CMP_TRANSFORM, 160);
    in_image(d, "Image", "Imagem", 1.0f);
    in_menu(d, "Type", "Tipo", SCALE_TYPES, NULL, N_ITEMS(SCALE_TYPES), CMP_SCALE_RELATIVE);
    in_float(d, "X", NULL, "X", 1.0f, 0.0001f, BIG);
    in_float(d, "Y", NULL, "Y", 1.0f, 0.0001f, BIG);
    in_menu(d, "Frame Type", "Enquadramento", FRAME_TYPES, NULL, N_ITEMS(FRAME_TYPES), CMP_SCALE_STRETCH);
    realization_menus(d);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_TRANSLATE, "CompositorNodeTranslate", "Mover", NODECAT_CMP_TRANSFORM, 160);
    in_image(d, "Image", "Imagem", 1.0f);
    in_float(d, "X", NULL, "X", 0.0f, -BIG, BIG);
    in_float(d, "Y", NULL, "Y", 0.0f, -BIG, BIG);
    realization_menus(d);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_ROTATE, "CompositorNodeRotate", "Girar", NODECAT_CMP_TRANSFORM, 160);
    in_image(d, "Image", "Imagem", 1.0f);
    in_angle(d, "Angle", NULL, "Ângulo", 0.0f, -BIG, BIG);
    realization_menus(d);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_CROP, "CompositorNodeCrop", "Recortar", NODECAT_CMP_TRANSFORM, 150);
    in_image(d, "Image", "Imagem", 1.0f);
    in_int(d, "X", NULL, "X", 0, 0, 1 << 30);
    in_int(d, "Y", NULL, "Y", 0, 0, 1 << 30);
    in_int(d, "Width", NULL, "Largura", 1920, 0, 1 << 30);
    in_int(d, "Height", NULL, "Altura", 1080, 0, 1 << 30);
    in_bool(d, "Alpha Crop", "Recortar pelo alfa", false);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_FLIP, "CompositorNodeFlip", "Espelhar", NODECAT_CMP_TRANSFORM, 140);
    in_image(d, "Image", "Imagem", 1.0f);
    in_bool(d, "Flip X", "Espelhar X", false);
    in_bool(d, "Flip Y", "Espelhar Y", false);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_LENS_DIST, "CompositorNodeLensdist", "Distorção de lente", NODECAT_CMP_TRANSFORM, 160);
    in_image(d, "Image", "Imagem", 1.0f);
    in_menu(d, "Type", "Tipo", LENS_TYPES, NULL, N_ITEMS(LENS_TYPES), CMP_LENS_RADIAL);
    add_in(d, "Distortion", NULL, "Distorção", SOCK_FLOAT, 0, 0, 0, -0.999f, 1.0f, SOCKF_FACTOR);
    in_fac(d, "Dispersion", NULL, "Dispersão", 0.0f);
    in_bool(d, "Jitter", "Variação", false);
    in_bool(d, "Fit", "Ajustar", false);
    out(d, "Image", "Imagem", SOCK_COLOR);

    // --- Utilities / converter ---
    d = def_begin(CMP_NODE_SEPARATE_COLOR, "CompositorNodeSeparateColor", "Separar cor", NODECAT_CONVERTER, 140);
    prop(d, "Modo", COLOR_MODES, N_ITEMS(COLOR_MODES), CMP_COLOR_RGB);
    prop(d, "Modo YCbCr", YCC_MODES, N_ITEMS(YCC_MODES), CMP_YCC_ITU709);
    add_in(d, "Image", NULL, "Imagem", SOCK_COLOR, 1, 1, 1, 0, 1, 0);
    out(d, "Red", "Vermelho", SOCK_FLOAT);
    out(d, "Green", "Verde", SOCK_FLOAT);
    out(d, "Blue", "Azul", SOCK_FLOAT);
    out(d, "Alpha", "Alfa", SOCK_FLOAT);

    d = def_begin(CMP_NODE_COMBINE_COLOR, "CompositorNodeCombineColor", "Combinar cor", NODECAT_CONVERTER, 140);
    prop(d, "Modo", COLOR_MODES, N_ITEMS(COLOR_MODES), CMP_COLOR_RGB);
    prop(d, "Modo YCbCr", YCC_MODES, N_ITEMS(YCC_MODES), CMP_YCC_ITU709);
    in_fac(d, "Red", NULL, "Vermelho", 0.0f);
    in_fac(d, "Green", NULL, "Verde", 0.0f);
    in_fac(d, "Blue", NULL, "Azul", 0.0f);
    in_fac(d, "Alpha", NULL, "Alfa", 1.0f);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_Z_COMBINE, "CompositorNodeZcombine", "Combinar por profundidade", NODECAT_CMP_UTILITY, 170);
    in_color(d, "A", NULL, "A", 1, 1, 1);
    in_float(d, "Depth A", NULL, "Profundidade A", 1.0f, 0.0f, BIG);
    in_color(d, "B", NULL, "B", 1, 1, 1);
    in_float(d, "Depth B", NULL, "Profundidade B", 1.0f, 0.0f, BIG);
    in_bool(d, "Use Alpha", "Usar alfa", false);
    in_bool(d, "Anti-Alias", "Suavizar serrilhado", true);
    out(d, "Result", "Resultado", SOCK_COLOR);
    out(d, "Depth", "Profundidade", SOCK_FLOAT);

    d = def_begin(CMP_NODE_SWITCH, "CompositorNodeSwitch", "Alternar", NODECAT_CMP_UTILITY, 140);
    in_bool(d, "Switch", "Alternar", false);
    in_color(d, "Off", NULL, "Desligado", 0.8f, 0.8f, 0.8f);
    in_color(d, "On", NULL, "Ligado", 0.8f, 0.8f, 0.8f);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_SPLIT, "CompositorNodeSplit", "Dividir", NODECAT_CMP_UTILITY, 150);
    add_in(d, "Position", NULL, "Posição", SOCK_VECTOR, 0.5f, 0.5f, 0, 0, 1, SOCKF_VEC2);
    in_angle(d, "Rotation", NULL, "Rotação", 0.7853982f, -BIG, BIG);
    in_color(d, "Image", NULL, "Imagem", 0.8f, 0.8f, 0.8f);
    in_color(d, "Image", "Image_001", "Imagem", 0.8f, 0.8f, 0.8f);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_NORMALIZE, "CompositorNodeNormalize", "Normalizar", NODECAT_CMP_UTILITY, 140);
    in_float(d, "Value", NULL, "Valor", 1.0f, -BIG, BIG);
    out(d, "Value", "Valor", SOCK_FLOAT);

    // --- Tracking (the movie clips: movieclip.h, comp_tracking.c) ---
    d = def_begin(CMP_NODE_MOVIECLIP, "CompositorNodeMovieClip", "Clipe de filme", NODECAT_CMP_CLIP, 170);
    out(d, "Image", "Imagem", SOCK_COLOR);
    out(d, "Alpha", "Alfa", SOCK_FLOAT);
    out(d, "Offset X", "Deslocamento X", SOCK_FLOAT);
    out(d, "Offset Y", "Deslocamento Y", SOCK_FLOAT);
    out(d, "Scale", "Escala", SOCK_FLOAT);
    out(d, "Angle", "Ângulo", SOCK_FLOAT);

    d = def_begin(CMP_NODE_MOVIE_DISTORTION, "CompositorNodeMovieDistortion", "Distorção do filme", NODECAT_CMP_CLIP,
                  170);
    in_image(d, "Image", "Imagem", 0.8f);
    in_menu(d, "Type", "Tipo", DISTORTION_TYPES, NULL, N_ITEMS(DISTORTION_TYPES), 0);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_STABILIZE, "CompositorNodeStabilize", "Estabilização 2D", NODECAT_CMP_CLIP, 170);
    in_image(d, "Image", "Imagem", 0.8f);
    in_menu(d, "Interpolation", "Interpolação", INTERPOLATIONS, NULL, 3, CMP_INTERP_BILINEAR);
    in_bool(d, "Invert", "Inverter", false);
    out(d, "Image", "Imagem", SOCK_COLOR);

    d = def_begin(CMP_NODE_TRACK_COMPOSITE, "TlCompositorNodeTrackComposite", "Mesclar com o clipe", NODECAT_CMP_CLIP,
                  210);
    in_image(d, "Image", "Imagem do render", 0.0f);
    in_float(d, "Matte", NULL, "Máscara dos objetos", 1.0f, 0.0f, 1.0f);
    in_float(d, "Shadow", NULL, "Sombra", 1.0f, 0.0f, 1.0f);
    in_image(d, "Plate", "Clipe (fundo)", 0.0f);
    in_fac(d, "Shadow Strength", NULL, "Força da sombra", 1.0f);
    in_float(d, "Grain", NULL, "Grão", 1.0f, 0.0f, 4.0f);
    in_float(d, "Blur", NULL, "Desfoque", 1.0f, 0.0f, 4.0f);
    in_fac(d, "Color Match", NULL, "Igualar a cor", 1.0f);
    in_bool(d, "Distort", "Distorção da lente", true);
    out(d, "Image", "Imagem", SOCK_COLOR);
    // Mask (Blender's CompositorNodeMask: the mask datablock, Node.image holds its name)
    static const char* const MASK_SIZES[] = { "Cena", "Fixo", "Fixo (cena)" };
    d = def_begin(CMP_NODE_MASK, "CompositorNodeMask", "Máscara", NODECAT_CMP_MASK, 170);
    in_menu(d, "Size Source", "Tamanho", MASK_SIZES, NULL, N_ITEMS(MASK_SIZES), CMP_MASK_SIZE_SCENE);
    in_int(d, "Size X", NULL, "Largura", 256, 1, 16384);
    in_int(d, "Size Y", NULL, "Altura", 256, 1, 16384);
    in_bool(d, "Feather", "Pluma", true);
    in_bool(d, "Motion Blur", "Desfoque de movimento", false);
    in_int(d, "Motion Blur Samples", NULL, "Amostras", 16, 1, 64);
    in_float(d, "Motion Blur Shutter", NULL, "Obturador", 0.5f, 0.0f, 1.0f);
    out(d, "Mask", "Máscara", SOCK_FLOAT);

    // Cryptomatte (Blender's CompositorNodeCryptomatteV2 with the render as its source; Node.image: the matte's names)
    static const char* const CRYPTO_LAYERS[] = { "Objeto", "Material", "Asset" };
    d = def_begin(CMP_NODE_CRYPTOMATTE, "CompositorNodeCryptomatteV2", "Cryptomatte", NODECAT_CMP_KEYING, 220);
    in_image(d, "Image", "Imagem", 1.0f);
    in_menu(d, "Layer", "Camada", CRYPTO_LAYERS, NULL, N_ITEMS(CRYPTO_LAYERS), 0);
    out(d, "Image", "Imagem", SOCK_COLOR);
    out(d, "Matte", "Matte", SOCK_FLOAT);
    out(d, "Pick", "Seleção", SOCK_COLOR);
}

static void ensure(void) {
    if (g_ready) return;
    build();
    g_ready = true;
}

const NodeDef* cmp_node_def(int type) {
    ensure();
    if (type < CMP_NODE_FIRST || type >= CMP_NODE_END || !g_cdefs[type - CMP_NODE_FIRST].idname) return NULL;
    return &g_cdefs[type - CMP_NODE_FIRST];
}

const NodeDef* cmp_node_def_by_idname(const char* idname) {
    ensure();
    for (int i = 0; i < CMP_NODE_TYPE_COUNT; i++)
        if (g_cdefs[i].idname && strcmp(g_cdefs[i].idname, idname) == 0) return &g_cdefs[i];
    return NULL;
}

// The shader nodes Blender 5.x offers in the compositor (and the Shader Editor has).
static const int SHARED_TYPES[] = { NODE_VALUE, NODE_MIX, NODE_COLOR_RAMP, NODE_GAMMA, NODE_MATH, NODE_VECTOR_MATH,
                                    NODE_MAP_RANGE, NODE_CLAMP, NODE_SEPARATE_XYZ, NODE_COMBINE_XYZ };

int cmp_node_add_list(const NodeDef** out_defs, int cap) {
    ensure();
    int n = 0;
    for (int i = 0; i < CMP_NODE_TYPE_COUNT && n < cap; i++)
        if (g_cdefs[i].idname && g_cdefs[i].type != CMP_NODE_COMPOSITE && g_cdefs[i].type != CMP_NODE_GROUP_INPUT)
            out_defs[n++] = &g_cdefs[i];
    for (int i = 0; i < N_ITEMS(SHARED_TYPES) && n < cap; i++) {
        const NodeDef* d = node_def(SHARED_TYPES[i]);
        if (d) out_defs[n++] = d;
    }
    return n;
}

bool cmp_node_type_supported(int type) {
    if (type >= CMP_NODE_FIRST) return cmp_node_def(type) != NULL;
    for (int i = 0; i < N_ITEMS(SHARED_TYPES); i++)
        if (SHARED_TYPES[i] == type) return true;
    return type == NODE_RGB_CURVE || type == NODE_INVERT || type == NODE_BRIGHT_CONTRAST || type == NODE_RGB_TO_BW ||
           type == NODE_RGB;
}

bool cmp_node_is_output(int type) {
    return type == CMP_NODE_GROUP_OUTPUT || type == CMP_NODE_COMPOSITE || type == CMP_NODE_VIEWER ||
           type == CMP_NODE_FILE_OUTPUT;
}

void cmp_node_init_defaults(Node* n) {
    if (n->type == CMP_NODE_RGB) {
        n->value[0] = n->value[1] = n->value[2] = 0.5f;
        n->value[3] = 1.0f;
    }
    if (n->type == CMP_NODE_FILE_OUTPUT) snprintf(n->image, sizeof n->image, "%s", "//compositor/frame_####");
}

int cmp_node_input_index(const NodeDef* d, const char* ident) {
    for (int i = 0; i < d->nin; i++)
        if (strcmp(socket_ident(&d->in[i]), ident) == 0) return i;
    return -1;
}

int cmp_node_output_index(const NodeDef* d, const char* ident) {
    for (int i = 0; i < d->nout; i++)
        if (strcmp(socket_ident(&d->out[i]), ident) == 0) return i;
    return -1;
}

int cmp_menu_index(const SocketDef* s, int value) {
    for (int i = 0; i < s->nitems; i++)
        if ((s->item_values ? s->item_values[i] : i) == value) return i;
    return -1;
}

int cmp_menu_value(const SocketDef* s, int index) {
    if (index < 0 || index >= s->nitems) index = 0;
    return s->item_values ? s->item_values[index] : index;
}

// The inputs a node shows with its current menus (Blender 5.x hides the inputs the chosen type doesn't use:
// usage_by_menu). Linked inputs stay shown by the editor anyway.
bool cmp_input_available(const Node* n, int sock) {
    const NodeDef* d = cmp_node_def(n->type);
    if (!d || sock < 0 || sock >= d->nin) return true;
    const char* id = socket_ident(&d->in[sock]);
#define MENU(i) ((int)lroundf(n->in[i][0]))
#define IS(s) (strcmp(id, s) == 0)
    switch (n->type) {
    case CMP_NODE_MASK:
        if (sock == 1 || sock == 2) return MENU(0) != CMP_MASK_SIZE_SCENE;
        if (sock == 5 || sock == 6) return n->in[4][0] != 0.0f;
        return true;
    case CMP_NODE_COLOR_BALANCE: {
        int t = MENU(2);
        if (sock >= 3 && sock <= 8) return t == CMP_BALANCE_LGG;
        if (sock >= 9 && sock <= 14) return t == CMP_BALANCE_CDL;
        if (sock >= 15) return t == CMP_BALANCE_WHITEPOINT;
        return true;
    }
    case CMP_NODE_GLARE: {
        int t = MENU(1);
        if (IS("Maximum Highlights")) return n->in[5][0] != 0.0f;
        if (IS("Size")) return t == CMP_GLARE_BLOOM || t == CMP_GLARE_FOG_GLOW;
        if (IS("Streaks") || IS("Streaks Angle")) return t == CMP_GLARE_STREAKS;
        if (IS("Iterations")) return t == CMP_GLARE_STREAKS || t == CMP_GLARE_GHOST || t == CMP_GLARE_SIMPLE_STAR;
        if (IS("Fade")) return t == CMP_GLARE_STREAKS || t == CMP_GLARE_SIMPLE_STAR;
        if (IS("Color Modulation")) return t == CMP_GLARE_STREAKS || t == CMP_GLARE_GHOST;
        if (IS("Diagonal Star")) return t == CMP_GLARE_SIMPLE_STAR;
        if (IS("Sun Position") || IS("Jitter")) return t == CMP_GLARE_SUN_BEAMS;
        return true;
    }
    case CMP_NODE_DILATE_ERODE: {
        int t = MENU(2);
        if (IS("Falloff Size")) return t == CMP_DILATE_THRESHOLD;
        if (IS("Falloff")) return t == CMP_DILATE_FEATHER;
        return true;
    }
    case CMP_NODE_KUWAHARA: {
        bool classic = MENU(2) == CMP_KUWAHARA_CLASSIC;
        if (IS("High Precision")) return classic;
        if (IS("Uniformity") || IS("Sharpness") || IS("Eccentricity")) return !classic;
        return true;
    }
    case CMP_NODE_TONEMAP: {
        bool simple = MENU(1) == CMP_TONEMAP_SIMPLE;
        if (IS("Key") || IS("Balance") || IS("Gamma")) return simple;
        if (IS("Intensity") || IS("Contrast") || IS("Light Adaptation") || IS("Chromatic Adaptation")) return !simple;
        return true;
    }
    case CMP_NODE_SCALE: {
        int t = MENU(1);
        if (IS("X") || IS("Y")) return t == CMP_SCALE_RELATIVE || t == CMP_SCALE_ABSOLUTE;
        if (IS("Frame Type")) return t == CMP_SCALE_RENDER_SIZE;
        return true;
    }
    case CMP_NODE_LENS_DIST: {
        bool radial = MENU(1) == CMP_LENS_RADIAL;
        if (IS("Distortion") || IS("Jitter") || IS("Fit")) return radial;
        return true;
    }
    case CMP_NODE_DEFOCUS:
        if (IS("z_scale")) return n->in[cmp_node_input_index(d, "use_zbuffer")][0] == 0.0f;
        return true;
    default: return true;
    }
#undef MENU
#undef IS
}
