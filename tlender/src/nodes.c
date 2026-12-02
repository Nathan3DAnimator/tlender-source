#include "nodes.h"

#include "comp_nodes.h"
#include "crowd.h"
#include "geonodes.h"
#include "shgroup.h"
#include "texgraph.h"
#include "simnodes.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Node type table, built on first use with Blender's sockets, order and defaults
// ---------------------------------------------------------------------------

static NodeDef g_defs[NODE_TYPE_COUNT];
static bool g_defs_ready;
static int g_order[NODE_TYPE_COUNT]; // Add menu order
static int g_order_count;

static NodeDef* def_begin(int type, const char* idname, const char* label, int category, float width) {
    NodeDef* d = &g_defs[type];
    memset(d, 0, sizeof *d);
    d->type = type;
    d->idname = idname;
    d->label = label;
    d->category = category;
    d->width = width;
    g_order[g_order_count++] = type;
    return d;
}

static SocketDef* add_in(NodeDef* d, const char* name, const char* label, int type, float a, float b, float c, float lo,
                         float hi, int flags) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->label = label;
    s->type = (uint8_t)type;
    s->flags = (uint16_t)flags;
    s->def[0] = a;
    s->def[1] = b;
    s->def[2] = c;
    s->def[3] = 1.0f;
    s->min = lo;
    s->max = hi;
    s->panel = (uint8_t)d->npanels; // sockets added after a panel() call belong to it
    return s;
}

#define BIG 1e9f
static void in_float(NodeDef* d, const char* name, const char* label, float v, float lo, float hi, int flags) {
    add_in(d, name, label, SOCK_FLOAT, v, 0, 0, lo, hi, flags);
}
static void in_fac(NodeDef* d, const char* name, const char* label, float v) {
    add_in(d, name, label, SOCK_FLOAT, v, 0, 0, 0.0f, 1.0f, SOCKF_FACTOR);
}
static void in_color(NodeDef* d, const char* name, const char* label, float r, float g, float b) {
    add_in(d, name, label, SOCK_COLOR, r, g, b, 0.0f, 1.0f, 0);
}
static void in_vector(NodeDef* d, const char* name, const char* label, float x, float y, float z, int flags) {
    add_in(d, name, label, SOCK_VECTOR, x, y, z, -BIG, BIG, flags);
}
static void in_normal(NodeDef* d, const char* name, const char* label) {
    add_in(d, name, label, SOCK_VECTOR, 0, 0, 0, -1, 1, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_NORMAL);
}
static void in_shader(NodeDef* d, const char* name, const char* label) {
    add_in(d, name, label, SOCK_SHADER, 0, 0, 0, 0, 0, SOCKF_HIDE_VALUE);
}
static void out(NodeDef* d, const char* name, const char* label, int type) {
    SocketDef* s = &d->out[d->nout++];
    s->name = name;
    s->label = label;
    s->type = (uint8_t)type;
}
static void panel(NodeDef* d, const char* label) { d->panels[d->npanels++] = label; }
static void end_panels(NodeDef* d) { (void)d; }
static void prop(NodeDef* d, const char* label, const char* const* items, int count, int def) {
    PropDef* p = &d->props[d->nprops++];
    p->label = label;
    p->items = items;
    p->count = count;
    p->def = def;
}
static void prop_bool(NodeDef* d, const char* label, int def) { prop(d, label, NULL, 2, def); }

static const char* const DISTRIBUTIONS[] = { "Multiscatter GGX", "GGX" };
static const char* const OUTPUT_EMITS[] = { "Ilumina a cena", "Só aparece", "Só aparece, com sombra" };
static const char* const GRADIENTS[] = { "Linear", "Quadrático", "Suavizado", "Diagonal", "Esférico", "Esfera quadrática",
                                         "Radial" };
static const char* const WAVE_TYPES[] = { "Faixas", "Anéis" };
static const char* const WAVE_DIRS[] = { "X", "Y", "Z", "Diagonal / Esférico" };
static const char* const WAVE_PROFILES[] = { "Seno", "Serra", "Triângulo" };
static const char* const NOISE_DIMS[] = { "1D", "2D", "3D", "4D" };
// Noise Texture types in Blender's DNA order (prop index = NOISE_*)
static const char* const NOISE_TYPES[] = { "Multifractal", "fBM", "Multifractal híbrido", "Multifractal com cristas",
                                           "Terreno heterogêneo" };
static const char* const SSS_METHODS[] = { "Random Walk", "Random Walk (Skin)", "Christensen-Burley" }; // SSS_*
static const char* const TOON_COMPONENTS[] = { "Difuso", "Brilhante" };            // TOON_* (Blender's custom1)
static const char* const METAL_FRESNEL[] = { "Condutor físico", "Tonalidade F82" }; // METAL_* (Blender's custom2)
static const char* const VORONOI_FEATURES[] = { "F1", "F2" };
static const char* const VORONOI_METRICS[] = { "Euclidiana", "Manhattan", "Chebychev" };
static const char* const MIX_TYPES[] = { "Float", "Vetor", "Cor" };
static const char* const BLEND_TYPES[BLEND_COUNT] = { "Mistura", "Adicionar", "Multiplicar", "Subtrair", "Tela",
                                                      "Dividir", "Diferença", "Escurecer", "Clarear", "Sobrepor",
                                                      "Subexposição de cor", "Superexposição de cor", "Matiz",
                                                      "Saturação", "Valor", "Cor", "Luz suave", "Luz linear",
                                                      "Exclusão" };
static const char* const RAMP_INTERP[] = { "Linear", "Suave", "Constante", "B-Spline", "Cardinal" };
static const char* const MATH_OPS[MATH_COUNT] = {
    "Adicionar", "Subtrair", "Multiplicar", "Dividir", "Seno", "Cosseno", "Tangente", "Arco seno", "Arco cosseno",
    "Arco tangente", "Potência", "Logaritmo", "Mínimo", "Máximo", "Arredondar", "Menor que", "Maior que", "Módulo",
    "Absoluto", "Arctan2", "Piso", "Teto", "Fração", "Raiz quadrada", "Raiz quadrada inversa", "Sinal", "Exponencial",
    "Para radianos", "Para graus", "Seno hiperbólico", "Cosseno hiperbólico", "Tangente hiperbólica", "Truncar",
    "Encaixar", "Envolver", "Comparar", "Multiplicar e somar", "Pingue-pongue", "Mínimo suave", "Máximo suave",
    "Módulo arredondado para baixo"
};
static const char* const VMATH_OPS[VMATH_COUNT] = {
    "Adicionar", "Subtrair", "Multiplicar", "Dividir", "Produto vetorial", "Projetar", "Refletir", "Produto escalar",
    "Distância", "Comprimento", "Escalar", "Normalizar", "Encaixar", "Piso", "Teto", "Módulo", "Fração", "Absoluto",
    "Mínimo", "Máximo", "Envolver", "Seno", "Cosseno", "Tangente", "Refratar", "Virar para frente", "Multiplicar e somar"
};
static const char* const MAP_RANGE_TYPES[] = { "Linear", "Em degraus", "Smooth step", "Smoother step" };
static const char* const CLAMP_TYPES[] = { "Mín Máx", "Intervalo" };
static const char* const COLOR_MODES[] = { "RGB", "HSV", "HSL" };
static const char* const MAPPING_TYPES[] = { "Ponto", "Textura", "Vetor", "Normal" };
static const char* const IMAGE_INTERP[] = { "Linear", "Mais próximo" };
static const char* const IMAGE_EXTENSIONS[] = { "Repetir", "Estender", "Recortar", "Espelhar" };
static const char* const IMAGE_COLORSPACES[] = { "sRGB", "Non-Color" };
static const char* const IMAGE_ALPHA_MODES[] = { "Direto", "Pré-multiplicado", "Canais empacotados", "Nenhum" };
static const char* const NMAP_SPACES[] = { "Espaço tangente", "Espaço do objeto", "Espaço do mundo", "Objeto do Blender",
                                           "Mundo do Blender" };
static const char* const NMAP_CONVENTIONS[] = { "OpenGL", "DirectX" };
static const char* const FIRE_COLORS[] = { "Natural", "Quente", "Explosão", "Azul", "Verde", "Roxo" }; // SmokeFireColor
static const char* const DISP_SPACES[] = { "Espaço tangente", "Espaço do objeto", "Espaço do mundo" };
static const char* const VROT_TYPES[] = { "Eixo e ângulo", "Eixo X", "Eixo Y", "Eixo Z", "Euler XYZ" };
static const char* const CURVE_EXTEND[] = { "Estender horizontal", "Estender extrapolado" };
static const char* const ATTR_SOURCES[] = { "Pelo nome", "Mapa UV" };
static const char* const HAIR_MODELS[] = { "Chiang", "Huang" };
static const char* const HAIR_PARAMS[] = { "Coloração direta", "Concentração de melanina", "Coeficiente de absorção" };
static const char* const HAIR_COMPONENTS[] = { "Reflexão", "Transmissão" };
// Environment Texture: Blender's interpolations (Cubic and Smart read as Linear) and projections
static const char* const ENV_INTERP[] = { "Linear", "Mais próximo", "Cúbica", "Inteligente" };
static const char* const ENV_PROJECTIONS[] = { "Equirretangular", "Bola espelhada" };

#include "nodes_sim.inc"
#include "nodes_layer.inc"
#include "sky.h"
#include "nodes_sky.inc"

static void build_defs(void) {
    NodeDef* d;
    g_order_count = 0;

    // --- Input ---
    d = def_begin(NODE_TEX_COORD, "ShaderNodeTexCoord", "Coordenadas de textura", NODECAT_INPUT, 150);
    out(d, "Generated", "Gerado", SOCK_VECTOR);
    out(d, "Normal", "Normal", SOCK_VECTOR);
    out(d, "UV", "UV", SOCK_VECTOR);
    out(d, "Object", "Objeto", SOCK_VECTOR);
    out(d, "Camera", "Câmera", SOCK_VECTOR);
    out(d, "Window", "Janela", SOCK_VECTOR);
    out(d, "Reflection", "Reflexão", SOCK_VECTOR);

    d = def_begin(NODE_GEOMETRY, "ShaderNodeNewGeometry", "Geometria", NODECAT_INPUT, 150);
    out(d, "Position", "Posição", SOCK_VECTOR);
    out(d, "Normal", "Normal", SOCK_VECTOR);
    out(d, "Tangent", "Tangente", SOCK_VECTOR);
    out(d, "True Normal", "Normal verdadeira", SOCK_VECTOR);
    out(d, "Incoming", "Incidente", SOCK_VECTOR);
    out(d, "Backfacing", "Face de trás", SOCK_FLOAT);
    out(d, "Pointiness", "Pontudez", SOCK_FLOAT); // index 6 (GEOMETRY_OUT_POINTINESS): a mesh attribute, not NOUT_GEOMETRY's

    d = def_begin(NODE_OBJECT_INFO, "ShaderNodeObjectInfo", "Informações do objeto", NODECAT_INPUT, 150);
    out(d, "Location", "Localização", SOCK_VECTOR);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Object Index", "Índice do objeto", SOCK_FLOAT);
    out(d, "Random", "Aleatório", SOCK_FLOAT);

    d = def_begin(NODE_LIGHT_PATH, "ShaderNodeLightPath", "Caminho de luz", NODECAT_INPUT, 160);
    out(d, "Is Camera Ray", "É raio da câmera", SOCK_FLOAT);
    out(d, "Is Shadow Ray", "É raio de sombra", SOCK_FLOAT);
    out(d, "Is Diffuse Ray", "É raio difuso", SOCK_FLOAT);
    out(d, "Is Glossy Ray", "É raio brilhante", SOCK_FLOAT);
    out(d, "Is Singular Ray", "É raio singular", SOCK_FLOAT);
    out(d, "Is Reflection Ray", "É raio de reflexão", SOCK_FLOAT);
    out(d, "Is Transmission Ray", "É raio de transmissão", SOCK_FLOAT);
    out(d, "Ray Length", "Comprimento do raio", SOCK_FLOAT);
    out(d, "Ray Depth", "Profundidade do raio", SOCK_FLOAT);
    out(d, "Diffuse Depth", "Profundidade difusa", SOCK_FLOAT);
    out(d, "Glossy Depth", "Profundidade brilhante", SOCK_FLOAT);
    out(d, "Transparent Depth", "Profundidade transparente", SOCK_FLOAT);
    out(d, "Transmission Depth", "Profundidade de transmissão", SOCK_FLOAT);

    d = def_begin(NODE_FRESNEL, "ShaderNodeFresnel", "Fresnel", NODECAT_INPUT, 140);
    in_float(d, "IOR", "IOR", 1.5f, 0.0f, 1000.0f, 0);
    in_normal(d, "Normal", "Normal");
    out(d, "Fac", "Fator", SOCK_FLOAT);

    d = def_begin(NODE_LAYER_WEIGHT, "ShaderNodeLayerWeight", "Peso de camada", NODECAT_INPUT, 140);
    in_fac(d, "Blend", "Mistura", 0.5f);
    in_normal(d, "Normal", "Normal");
    out(d, "Fresnel", "Fresnel", SOCK_FLOAT);
    out(d, "Facing", "Frontal", SOCK_FLOAT);

    d = def_begin(NODE_RGB, "ShaderNodeRGB", "RGB", NODECAT_INPUT, 140);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(NODE_VALUE, "ShaderNodeValue", "Valor", NODECAT_INPUT, 140);
    out(d, "Value", "Valor", SOCK_FLOAT);

    // Tlender meshes have one UV map; the Attribute node reads it, or a mesh attribute / vertex group by name (Node.image:
    // mesh_attr.h, what the simulations write); a missing one reads as Cycles' missing attribute (zeros)
    d = def_begin(NODE_UV_MAP, "ShaderNodeUVMap", "Mapa UV", NODECAT_INPUT, 150);
    out(d, "UV", "UV", SOCK_VECTOR);

    d = def_begin(NODE_ATTRIBUTE, "ShaderNodeAttribute", "Atributo", NODECAT_INPUT, 150);
    prop(d, "Fonte", ATTR_SOURCES, 2, 0);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Vector", "Vetor", SOCK_VECTOR);
    out(d, "Fac", "Fator", SOCK_FLOAT);
    out(d, "Alpha", "Alfa", SOCK_FLOAT);

    d = def_begin(NODE_COLOR_ATTRIBUTE, "ShaderNodeVertexColor", "Atributo de cor", NODECAT_INPUT, 150);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Alpha", "Alfa", SOCK_FLOAT);

    // Ambient Occlusion and Bevel are approximated (no rays from the shader): AO 1 (unoccluded), the normal as is
    d = def_begin(NODE_AMBIENT_OCCLUSION, "ShaderNodeAmbientOcclusion", "Oclusão de ambiente", NODECAT_INPUT, 150);
    prop_bool(d, "Interior", 0);
    prop_bool(d, "Só local", 0);
    in_color(d, "Color", "Cor", 1.0f, 1.0f, 1.0f);
    in_float(d, "Distance", "Distância", 1.0f, 0.0f, 1000.0f, 0);
    in_normal(d, "Normal", "Normal");
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "AO", "AO", SOCK_FLOAT);

    d = def_begin(NODE_BEVEL, "ShaderNodeBevel", "Chanfro", NODECAT_INPUT, 140);
    in_float(d, "Radius", "Raio", 0.05f, 0.0f, 1000.0f, 0);
    in_normal(d, "Normal", "Normal");
    out(d, "Normal", "Normal", SOCK_VECTOR);

    d = def_begin(NODE_WIREFRAME, "ShaderNodeWireframe", "Aramado", NODECAT_INPUT, 140);
    prop_bool(d, "Tamanho em pixels", 0);
    in_float(d, "Size", "Tamanho", 0.01f, 0.0f, 100.0f, 0);
    out(d, "Fac", "Fator", SOCK_FLOAT);

    // --- Shader ---
    d = def_begin(NODE_BSDF_PRINCIPLED, "ShaderNodeBsdfPrincipled", "BSDF Principled", NODECAT_SHADER, 240);
    prop(d, "Distribuição", DISTRIBUTIONS, 2, DIST_MULTI_GGX);
    prop(d, "Método da subsuperfície", SSS_METHODS, 3, SSS_RANDOM_WALK);
    in_color(d, "Base Color", "Cor base", 0.8f, 0.8f, 0.8f);
    in_fac(d, "Metallic", "Metálico", 0.0f);
    in_fac(d, "Roughness", "Rugosidade", 0.5f);
    in_float(d, "IOR", "IOR", 1.5f, 1.0f, 1000.0f, 0);
    in_fac(d, "Alpha", "Alfa", 1.0f);
    in_normal(d, "Normal", "Normal");
    in_fac(d, "Diffuse Roughness", "Rugosidade difusa", 0.0f);
    panel(d, "Subsuperfície");
    in_fac(d, "Subsurface Weight", "Peso", 0.0f);
    in_vector(d, "Subsurface Radius", "Raio", 1.0f, 0.2f, 0.1f, 0);
    in_float(d, "Subsurface Scale", "Escala", 0.05f, 0.0f, BIG, 0);
    in_float(d, "Subsurface IOR", "IOR", 1.4f, 1.01f, 3.8f, 0);
    in_float(d, "Subsurface Anisotropy", "Anisotropia", 0.0f, 0.0f, 1.0f, SOCKF_FACTOR);
    panel(d, "Especular");
    in_float(d, "Specular IOR Level", "Nível do IOR", 0.5f, 0.0f, 1.0f, SOCKF_FACTOR);
    in_color(d, "Specular Tint", "Tonalidade", 1.0f, 1.0f, 1.0f);
    in_fac(d, "Anisotropic", "Anisotrópico", 0.0f);
    in_fac(d, "Anisotropic Rotation", "Rotação anisotrópica", 0.0f);
    add_in(d, "Tangent", "Tangente", SOCK_VECTOR, 0, 0, 0, -1, 1, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_TANGENT);
    panel(d, "Transmissão");
    in_fac(d, "Transmission Weight", "Peso", 0.0f);
    panel(d, "Revestimento");
    in_fac(d, "Coat Weight", "Peso", 0.0f);
    in_fac(d, "Coat Roughness", "Rugosidade", 0.03f);
    in_float(d, "Coat IOR", "IOR", 1.5f, 1.0f, 4.0f, 0);
    in_color(d, "Coat Tint", "Tonalidade", 1.0f, 1.0f, 1.0f);
    in_normal(d, "Coat Normal", "Normal");
    panel(d, "Aveludado");
    in_fac(d, "Sheen Weight", "Peso", 0.0f);
    in_fac(d, "Sheen Roughness", "Rugosidade", 0.5f);
    in_color(d, "Sheen Tint", "Tonalidade", 1.0f, 1.0f, 1.0f);
    panel(d, "Emissão");
    in_color(d, "Emission Color", "Cor", 1.0f, 1.0f, 1.0f);
    in_float(d, "Emission Strength", "Intensidade", 0.0f, 0.0f, 1000000.0f, 0);
    panel(d, "Película fina");
    in_float(d, "Thin Film Thickness", "Espessura", 0.0f, 0.0f, 100000.0f, 0);
    in_float(d, "Thin Film IOR", "IOR", 1.33f, 1.0f, 1000.0f, 0);
    // Transmission Dispersion (Blender 5.x, OpenPBR): appended so that the saved inputs keep their indices; in the
    // Transmission panel (3)
    add_in(d, "Transmission Dispersion Scale", "Escala da dispersão", SOCK_FLOAT, 0.0f, 0, 0, 0.0f, 1.0f, SOCKF_FACTOR)->panel = 3;
    add_in(d, "Transmission Dispersion Abbe Number", "Número de Abbe", SOCK_FLOAT, 20.0f, 0, 0, 0.0f, 10000.0f, 0)->panel = 3;
    end_panels(d);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_BSDF_DIFFUSE, "ShaderNodeBsdfDiffuse", "BSDF Difuso", NODECAT_SHADER, 150);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_fac(d, "Roughness", "Rugosidade", 0.0f);
    in_normal(d, "Normal", "Normal");
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_BSDF_GLOSSY, "ShaderNodeBsdfAnisotropic", "BSDF Brilhante", NODECAT_SHADER, 160);
    prop(d, "Distribuição", DISTRIBUTIONS, 2, DIST_MULTI_GGX);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_fac(d, "Roughness", "Rugosidade", 0.5f);
    in_fac(d, "Anisotropy", "Anisotropia", 0.0f);
    in_fac(d, "Rotation", "Rotação", 0.0f);
    in_normal(d, "Normal", "Normal");
    add_in(d, "Tangent", "Tangente", SOCK_VECTOR, 0, 0, 0, -1, 1, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_TANGENT);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_BSDF_GLASS, "ShaderNodeBsdfGlass", "BSDF Vidro", NODECAT_SHADER, 150);
    prop(d, "Distribuição", DISTRIBUTIONS, 2, DIST_MULTI_GGX);
    in_color(d, "Color", "Cor", 1.0f, 1.0f, 1.0f);
    in_fac(d, "Roughness", "Rugosidade", 0.0f);
    in_float(d, "IOR", "IOR", 1.5f, 0.0f, 1000.0f, 0);
    in_normal(d, "Normal", "Normal");
    // Blender 5.x (appended: the saved inputs keep their indices)
    in_fac(d, "Anisotropy", "Anisotropia", 0.0f);
    in_fac(d, "Rotation", "Rotação", 0.0f);
    add_in(d, "Tangent", "Tangente", SOCK_VECTOR, 0, 0, 0, -1, 1, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_TANGENT);
    panel(d, "Película fina");
    in_float(d, "Thin Film Thickness", "Espessura", 0.0f, 0.0f, 100000.0f, 0);
    in_float(d, "Thin Film IOR", "IOR", 1.33f, 1.0f, 1000.0f, 0);
    end_panels(d);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    // Blender's Refraction BSDF: the glass's refraction alone, no Fresnel (Cycles); GGX (Blender's Beckmann reads as GGX)
    d = def_begin(NODE_BSDF_REFRACTION, "ShaderNodeBsdfRefraction", "BSDF Refração", NODECAT_SHADER, 150);
    in_color(d, "Color", "Cor", 1.0f, 1.0f, 1.0f);
    in_fac(d, "Roughness", "Rugosidade", 0.0f);
    in_float(d, "IOR", "IOR", 1.45f, 0.0f, 1000.0f, 0);
    in_normal(d, "Normal", "Normal");
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    // Blender's Toon BSDF (Cycles' bsdf_toon): light inside a cone of Size x 90 degrees, fading over Smooth x 90 degrees
    d = def_begin(NODE_BSDF_TOON, "ShaderNodeBsdfToon", "BSDF Toon", NODECAT_SHADER, 150);
    prop(d, "Componente", TOON_COMPONENTS, 2, TOON_DIFFUSE);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_fac(d, "Size", "Tamanho", 0.5f);
    in_fac(d, "Smooth", "Suave", 0.0f);
    in_normal(d, "Normal", "Normal");
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    // Blender's Metallic BSDF (4.2+): F82 Tint or a physical conductor (complex IOR); Cycles' defaults
    d = def_begin(NODE_BSDF_METALLIC, "ShaderNodeBsdfMetallic", "BSDF Metálico", NODECAT_SHADER, 170);
    prop(d, "Distribuição", DISTRIBUTIONS, 2, DIST_MULTI_GGX);
    prop(d, "Fresnel", METAL_FRESNEL, 2, METAL_F82);
    in_color(d, "Base Color", "Cor base", 0.617f, 0.577f, 0.540f);
    in_color(d, "Edge Tint", "Cor da borda", 0.695f, 0.726f, 0.770f);
    in_vector(d, "IOR", "IOR", 2.757f, 2.513f, 2.231f, 0);
    in_vector(d, "Extinction", "Extinção", 3.867f, 3.404f, 3.009f, 0);
    in_fac(d, "Roughness", "Rugosidade", 0.5f);
    in_fac(d, "Anisotropy", "Anisotropia", 0.0f);
    in_fac(d, "Rotation", "Rotação", 0.0f);
    in_normal(d, "Normal", "Normal");
    add_in(d, "Tangent", "Tangente", SOCK_VECTOR, 0, 0, 0, -1, 1, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_TANGENT);
    panel(d, "Película fina");
    in_float(d, "Thin Film Thickness", "Espessura", 0.0f, 0.0f, 100000.0f, 0);
    in_float(d, "Thin Film IOR", "IOR", 1.33f, 1.0f, 1000.0f, 0);
    end_panels(d);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    // Blender's Subsurface Scattering (BSSRDF): a random walk under the surface with Color as the albedo
    d = def_begin(NODE_SUBSURFACE_SCATTERING, "ShaderNodeSubsurfaceScattering", "Espalhamento subsuperficial", NODECAT_SHADER, 170);
    prop(d, "Método", SSS_METHODS, 3, SSS_RANDOM_WALK);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_float(d, "Scale", "Escala", 0.05f, 0.0f, BIG, 0);
    in_vector(d, "Radius", "Raio", 1.0f, 0.2f, 0.1f, 0);
    in_float(d, "IOR", "IOR", 1.4f, 1.01f, 3.8f, 0);
    in_fac(d, "Roughness", "Rugosidade", 1.0f);
    in_float(d, "Anisotropy", "Anisotropia", 0.0f, 0.0f, 1.0f, SOCKF_FACTOR);
    in_normal(d, "Normal", "Normal");
    out(d, "BSSRDF", "BSSRDF", SOCK_SHADER);

    d = def_begin(NODE_BSDF_TRANSLUCENT, "ShaderNodeBsdfTranslucent", "BSDF Translúcido", NODECAT_SHADER, 150);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_normal(d, "Normal", "Normal");
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_BSDF_TRANSPARENT, "ShaderNodeBsdfTransparent", "BSDF Transparente", NODECAT_SHADER, 150);
    in_color(d, "Color", "Cor", 1.0f, 1.0f, 1.0f);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_BSDF_SHEEN, "ShaderNodeBsdfSheen", "BSDF Aveludado", NODECAT_SHADER, 150);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_fac(d, "Roughness", "Rugosidade", 0.5f);
    in_normal(d, "Normal", "Normal");
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_EMISSION, "ShaderNodeEmission", "Emissão", NODECAT_SHADER, 140);
    in_color(d, "Color", "Cor", 1.0f, 1.0f, 1.0f);
    in_float(d, "Strength", "Intensidade", 1.0f, 0.0f, 1000000.0f, 0);
    out(d, "Emission", "Emissão", SOCK_SHADER);

    d = def_begin(NODE_MIX_SHADER, "ShaderNodeMixShader", "Misturar shader", NODECAT_SHADER, 140);
    in_fac(d, "Fac", "Fator", 0.5f);
    in_shader(d, "Shader", "Shader");
    in_shader(d, "Shader_001", "Shader");
    out(d, "Shader", "Shader", SOCK_SHADER);

    d = def_begin(NODE_ADD_SHADER, "ShaderNodeAddShader", "Somar shader", NODECAT_SHADER, 140);
    in_shader(d, "Shader", "Shader");
    in_shader(d, "Shader_001", "Shader");
    out(d, "Shader", "Shader", SOCK_SHADER);

    // Tlender's Layer Shader (MaterialX's layer): the top shader over the bottom one, which gets the light the top lets
    // through (energy conserving: a clear coat, sheen or film over anything; an opaque top hides the bottom by Coverage)
    d = def_begin(NODE_LAYER_SHADER, "TlShaderNodeLayer", "Camada de shader", NODECAT_SHADER, 150);
    in_fac(d, "Coverage", "Cobertura", 1.0f);
    in_shader(d, "Top", "Shader de cima");
    in_shader(d, "Bottom", "Shader de baixo");
    out(d, "Shader", "Shader", SOCK_SHADER);

    d = def_begin(NODE_PRINCIPLED_VOLUME, "ShaderNodeVolumePrincipled", "Volume Principled", NODECAT_SHADER, 190);
    in_color(d, "Color", "Cor", 0.5f, 0.5f, 0.5f);
    in_float(d, "Density", "Densidade", 1.0f, 0.0f, 1000000.0f, 0);
    in_float(d, "Anisotropy", "Anisotropia", 0.0f, -1.0f, 1.0f, SOCKF_FACTOR);
    in_color(d, "Absorption Color", "Cor de absorção", 0.0f, 0.0f, 0.0f);
    in_float(d, "Emission Strength", "Intensidade da emissão", 0.0f, 0.0f, 1000000.0f, 0);
    in_color(d, "Emission Color", "Cor da emissão", 1.0f, 1.0f, 1.0f);
    in_fac(d, "Blackbody Intensity", "Intensidade do corpo negro", 0.0f);
    in_color(d, "Blackbody Tint", "Tonalidade do corpo negro", 1.0f, 1.0f, 1.0f);
    in_float(d, "Temperature", "Temperatura", 1000.0f, 0.0f, 6500000.0f, 0);
    out(d, "Volume", "Volume", SOCK_SHADER);

    d = def_begin(NODE_VOLUME_ABSORPTION, "ShaderNodeVolumeAbsorption", "Absorção de volume", NODECAT_SHADER, 150);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_float(d, "Density", "Densidade", 1.0f, 0.0f, 1000000.0f, 0);
    out(d, "Volume", "Volume", SOCK_SHADER);

    d = def_begin(NODE_VOLUME_SCATTER, "ShaderNodeVolumeScatter", "Dispersão de volume", NODECAT_SHADER, 150);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_float(d, "Density", "Densidade", 1.0f, 0.0f, 1000000.0f, 0);
    in_float(d, "Anisotropy", "Anisotropia", 0.0f, -1.0f, 1.0f, SOCKF_FACTOR);
    out(d, "Volume", "Volume", SOCK_SHADER);

    // --- Texture ---
    d = def_begin(NODE_TEX_IMAGE, "ShaderNodeTexImage", "Textura de imagem", NODECAT_TEXTURE, 220);
    prop(d, "Interpolação", IMAGE_INTERP, 2, IMAGE_INTERP_LINEAR);
    prop(d, "Extensão", IMAGE_EXTENSIONS, 4, IMAGE_EXT_REPEAT);
    prop(d, "Espaço de cor", IMAGE_COLORSPACES, 2, IMAGE_COLORSPACE_SRGB);
    prop(d, "Modo do alfa", IMAGE_ALPHA_MODES, 4, IMAGE_ALPHA_STRAIGHT);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_UV);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Alpha", "Alfa", SOCK_FLOAT);

    // Blender's Noise Texture (the Musgrave of 4.0 and before is its types): W in 1D and 4D, Offset and Gain by type
    d = def_begin(NODE_TEX_NOISE, "ShaderNodeTexNoise", "Textura de ruído", NODECAT_TEXTURE, 160);
    prop(d, "Dimensões", NOISE_DIMS, 4, 2);
    prop(d, "Tipo", NOISE_TYPES, 5, NOISE_FBM);
    prop_bool(d, "Normalizar", 1);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_float(d, "W", "W", 0.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Scale", "Escala", 5.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Detail", "Detalhe", 2.0f, 0.0f, 15.0f, 0);
    in_fac(d, "Roughness", "Rugosidade", 0.5f);
    in_float(d, "Lacunarity", "Lacunaridade", 2.0f, 0.0f, 1000.0f, 0);
    in_float(d, "Offset", "Deslocamento", 0.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Gain", "Ganho", 1.0f, 0.0f, 1000.0f, 0);
    in_float(d, "Distortion", "Distorção", 0.0f, -1000.0f, 1000.0f, 0);
    out(d, "Fac", "Fator", SOCK_FLOAT);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(NODE_TEX_VORONOI, "ShaderNodeTexVoronoi", "Textura Voronoi", NODECAT_TEXTURE, 150);
    prop(d, "Característica", VORONOI_FEATURES, 2, VORONOI_F1);
    prop(d, "Métrica", VORONOI_METRICS, 3, VORONOI_EUCLIDEAN);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_float(d, "Scale", "Escala", 5.0f, -1000.0f, 1000.0f, 0);
    in_fac(d, "Randomness", "Aleatoriedade", 1.0f);
    out(d, "Distance", "Distância", SOCK_FLOAT);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Position", "Posição", SOCK_VECTOR);

    d = def_begin(NODE_TEX_CHECKER, "ShaderNodeTexChecker", "Textura xadrez", NODECAT_TEXTURE, 150);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_color(d, "Color1", "Cor 1", 0.8f, 0.8f, 0.8f);
    in_color(d, "Color2", "Cor 2", 0.2f, 0.2f, 0.2f);
    in_float(d, "Scale", "Escala", 5.0f, -1000.0f, 1000.0f, 0);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Fac", "Fator", SOCK_FLOAT);

    d = def_begin(NODE_TEX_GRADIENT, "ShaderNodeTexGradient", "Textura de gradiente", NODECAT_TEXTURE, 150);
    prop(d, "Tipo", GRADIENTS, 7, GRADIENT_LINEAR);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Fac", "Fator", SOCK_FLOAT);

    d = def_begin(NODE_TEX_WAVE, "ShaderNodeTexWave", "Textura de ondas", NODECAT_TEXTURE, 160);
    prop(d, "Tipo", WAVE_TYPES, 2, WAVE_BANDS);
    prop(d, "Direção", WAVE_DIRS, 4, 0);
    prop(d, "Perfil", WAVE_PROFILES, 3, WAVE_PROFILE_SIN);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_float(d, "Scale", "Escala", 5.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Distortion", "Distorção", 0.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Detail", "Detalhe", 2.0f, 0.0f, 15.0f, 0);
    in_float(d, "Detail Scale", "Escala do detalhe", 1.0f, -1000.0f, 1000.0f, 0);
    in_fac(d, "Detail Roughness", "Rugosidade do detalhe", 0.5f);
    in_float(d, "Phase Offset", "Deslocamento de fase", 0.0f, -1000.0f, 1000.0f, 0);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Fac", "Fator", SOCK_FLOAT);

    d = def_begin(NODE_TEX_WHITE_NOISE, "ShaderNodeTexWhiteNoise", "Textura de ruído branco", NODECAT_TEXTURE, 150);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "Value", "Valor", SOCK_FLOAT);
    out(d, "Color", "Cor", SOCK_COLOR);

    // --- Color ---
    d = def_begin(NODE_MIX, "ShaderNodeMix", "Misturar", NODECAT_COLOR, 150);
    prop(d, "Tipo de dado", MIX_TYPES, 3, MIX_DATA_COLOR);
    prop(d, "Modo", BLEND_TYPES, BLEND_COUNT, BLEND_MIX);
    prop_bool(d, "Limitar fator", 1);
    prop_bool(d, "Limitar resultado", 0);
    in_fac(d, "Factor", "Fator", 0.5f);
    in_float(d, "A_Float", "A", 0.0f, -BIG, BIG, 0);
    in_float(d, "B_Float", "B", 0.0f, -BIG, BIG, 0);
    in_vector(d, "A_Vector", "A", 0, 0, 0, 0);
    in_vector(d, "B_Vector", "B", 0, 0, 0, 0);
    in_color(d, "A_Color", "A", 0.5f, 0.5f, 0.5f);
    in_color(d, "B_Color", "B", 0.5f, 0.5f, 0.5f);
    out(d, "Result_Float", "Resultado", SOCK_FLOAT);
    out(d, "Result_Vector", "Resultado", SOCK_VECTOR);
    out(d, "Result_Color", "Resultado", SOCK_COLOR);

    d = def_begin(NODE_INVERT, "ShaderNodeInvert", "Inverter cor", NODECAT_COLOR, 140);
    in_fac(d, "Fac", "Fator", 1.0f);
    in_color(d, "Color", "Cor", 0.0f, 0.0f, 0.0f);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(NODE_HUE_SAT, "ShaderNodeHueSaturation", "Matiz/Saturação/Valor", NODECAT_COLOR, 150);
    in_fac(d, "Hue", "Matiz", 0.5f);
    in_float(d, "Saturation", "Saturação", 1.0f, 0.0f, 2.0f, SOCKF_FACTOR);
    in_float(d, "Value", "Valor", 1.0f, 0.0f, 2.0f, SOCKF_FACTOR);
    in_fac(d, "Fac", "Fator", 1.0f);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(NODE_BRIGHT_CONTRAST, "ShaderNodeBrightContrast", "Brilho/Contraste", NODECAT_COLOR, 140);
    in_color(d, "Color", "Cor", 1.0f, 1.0f, 1.0f);
    in_float(d, "Bright", "Brilho", 0.0f, -100.0f, 100.0f, 0);
    in_float(d, "Contrast", "Contraste", 0.0f, -100.0f, 100.0f, 0);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(NODE_GAMMA, "ShaderNodeGamma", "Gama", NODECAT_COLOR, 140);
    in_color(d, "Color", "Cor", 1.0f, 1.0f, 1.0f);
    in_float(d, "Gamma", "Gama", 1.0f, 0.001f, 10.0f, 0);
    out(d, "Color", "Cor", SOCK_COLOR);

    // Curves: control points in Node.ramp (x, y, curve, handle, 0); curve 0..2 = R, G, B (X, Y, Z), 3 = combined
    d = def_begin(NODE_RGB_CURVE, "ShaderNodeRGBCurve", "Curvas RGB", NODECAT_COLOR, 220);
    prop(d, "Extensão", CURVE_EXTEND, 2, 1);
    in_fac(d, "Fac", "Fator", 1.0f);
    in_color(d, "Color", "Cor", 1.0f, 1.0f, 1.0f);
    out(d, "Color", "Cor", SOCK_COLOR);

    // --- Vector ---
    d = def_begin(NODE_MAPPING, "ShaderNodeMapping", "Mapeamento", NODECAT_VECTOR, 150);
    prop(d, "Tipo", MAPPING_TYPES, 4, MAPPING_POINT);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_vector(d, "Location", "Localização", 0, 0, 0, 0);
    in_vector(d, "Rotation", "Rotação", 0, 0, 0, SOCKF_ANGLE);
    in_vector(d, "Scale", "Escala", 1, 1, 1, 0);
    out(d, "Vector", "Vetor", SOCK_VECTOR);

    d = def_begin(NODE_BUMP, "ShaderNodeBump", "Relevo", NODECAT_VECTOR, 150);
    prop_bool(d, "Inverter", 0);
    in_fac(d, "Strength", "Força", 1.0f);
    in_float(d, "Distance", "Distância", 1.0f, 0.0f, 1000.0f, 0);
    in_float(d, "Height", "Altura", 1.0f, -1000.0f, 1000.0f, SOCKF_HIDE_VALUE);
    in_normal(d, "Normal", "Normal");
    // Blender 4.1+ (after Distance there): the offset of the bump samples in pixels; older files render with 1
    in_float(d, "Filter Width", "Largura do filtro", 0.1f, 0.0f, 10.0f, 0);
    out(d, "Normal", "Normal", SOCK_VECTOR);

    d = def_begin(NODE_NORMAL_MAP, "ShaderNodeNormalMap", "Mapa normal", NODECAT_VECTOR, 150);
    prop(d, "Espaço", NMAP_SPACES, 5, NMAP_TANGENT);
    prop(d, "Convenção", NMAP_CONVENTIONS, 2, 0); // Blender 5.1+: DirectX maps have green pointing down
    in_float(d, "Strength", "Força", 1.0f, 0.0f, 10.0f, 0);
    in_color(d, "Color", "Cor", 0.5f, 0.5f, 1.0f);
    out(d, "Normal", "Normal", SOCK_VECTOR);

    // Displacement: the Material Output's Displacement input is rendered as bump ("Bump Only", Blender's default)
    d = def_begin(NODE_DISPLACEMENT, "ShaderNodeDisplacement", "Deslocamento", NODECAT_VECTOR, 150);
    prop(d, "Espaço", DISP_SPACES + 1, 2, 0); // 0 object, 1 world
    in_float(d, "Height", "Altura", 0.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Midlevel", "Nível médio", 0.5f, 0.0f, 1000.0f, 0);
    in_float(d, "Scale", "Escala", 1.0f, 0.0f, 1000.0f, 0);
    in_normal(d, "Normal", "Normal");
    out(d, "Displacement", "Deslocamento", SOCK_VECTOR);

    d = def_begin(NODE_VECTOR_DISPLACEMENT, "ShaderNodeVectorDisplacement", "Deslocamento vetorial", NODECAT_VECTOR, 160);
    prop(d, "Espaço", DISP_SPACES, 3, NMAP_TANGENT);
    add_in(d, "Vector", "Vetor", SOCK_COLOR, 0, 0, 0, 0, 1, SOCKF_HIDE_VALUE);
    in_float(d, "Midlevel", "Nível médio", 0.0f, 0.0f, 1000.0f, 0);
    in_float(d, "Scale", "Escala", 1.0f, 0.0f, 1000.0f, 0);
    out(d, "Displacement", "Deslocamento", SOCK_VECTOR);

    // Normal: the direction is Node.value (Blender keeps it in the output's value)
    d = def_begin(NODE_NORMAL, "ShaderNodeNormal", "Normal", NODECAT_VECTOR, 140);
    in_vector(d, "Normal", "Normal", 0.0f, 0.0f, 1.0f, 0);
    out(d, "Normal", "Normal", SOCK_VECTOR);
    out(d, "Dot", "Produto escalar", SOCK_FLOAT);

    d = def_begin(NODE_VECTOR_ROTATE, "ShaderNodeVectorRotate", "Rotação vetorial", NODECAT_VECTOR, 150);
    prop(d, "Tipo", VROT_TYPES, 5, VROT_AXIS);
    prop_bool(d, "Inverter", 0);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, 0);
    in_vector(d, "Center", "Centro", 0, 0, 0, 0);
    in_vector(d, "Axis", "Eixo", 0, 0, 1, 0);
    in_float(d, "Angle", "Ângulo", 0.0f, -BIG, BIG, SOCKF_ANGLE);
    in_vector(d, "Rotation", "Rotação", 0, 0, 0, SOCKF_ANGLE);
    out(d, "Vector", "Vetor", SOCK_VECTOR);

    d = def_begin(NODE_VECTOR_CURVE, "ShaderNodeVectorCurve", "Curvas vetoriais", NODECAT_VECTOR, 220);
    prop(d, "Extensão", CURVE_EXTEND, 2, 1);
    in_fac(d, "Fac", "Fator", 1.0f);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, 0);
    out(d, "Vector", "Vetor", SOCK_VECTOR);

    // --- Converter ---
    d = def_begin(NODE_COLOR_RAMP, "ShaderNodeValToRGB", "Rampa de cor", NODECAT_CONVERTER, 220);
    prop(d, "Interpolação", RAMP_INTERP, 5, RAMP_LINEAR);
    in_fac(d, "Fac", "Fator", 0.5f);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Alpha", "Alfa", SOCK_FLOAT);

    d = def_begin(NODE_MATH, "ShaderNodeMath", "Matemática", NODECAT_CONVERTER, 150);
    prop(d, "Operação", MATH_OPS, MATH_COUNT, MATH_ADD);
    prop_bool(d, "Limitar", 0);
    in_float(d, "Value", "Valor", 0.5f, -BIG, BIG, 0);
    in_float(d, "Value_001", "Valor", 0.5f, -BIG, BIG, 0);
    in_float(d, "Value_002", "Valor", 0.5f, -BIG, BIG, 0);
    out(d, "Value", "Valor", SOCK_FLOAT);

    d = def_begin(NODE_VECTOR_MATH, "ShaderNodeVectorMath", "Matemática vetorial", NODECAT_CONVERTER, 150);
    prop(d, "Operação", VMATH_OPS, VMATH_COUNT, VMATH_ADD);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, 0);
    in_vector(d, "Vector_001", "Vetor", 0, 0, 0, 0);
    in_vector(d, "Vector_002", "Vetor", 0, 0, 0, 0);
    in_float(d, "Scale", "Escala", 1.0f, -BIG, BIG, 0);
    out(d, "Vector", "Vetor", SOCK_VECTOR);
    out(d, "Value", "Valor", SOCK_FLOAT);

    d = def_begin(NODE_MAP_RANGE, "ShaderNodeMapRange", "Mapear intervalo", NODECAT_CONVERTER, 150);
    prop(d, "Interpolação", MAP_RANGE_TYPES, 4, MAP_RANGE_LINEAR);
    prop_bool(d, "Limitar", 1);
    in_float(d, "Value", "Valor", 1.0f, -BIG, BIG, 0);
    in_float(d, "From Min", "De mín.", 0.0f, -BIG, BIG, 0);
    in_float(d, "From Max", "De máx.", 1.0f, -BIG, BIG, 0);
    in_float(d, "To Min", "Para mín.", 0.0f, -BIG, BIG, 0);
    in_float(d, "To Max", "Para máx.", 1.0f, -BIG, BIG, 0);
    in_float(d, "Steps", "Degraus", 4.0f, 0.0f, BIG, 0);
    out(d, "Result", "Resultado", SOCK_FLOAT);

    d = def_begin(NODE_CLAMP, "ShaderNodeClamp", "Limitar", NODECAT_CONVERTER, 140);
    prop(d, "Tipo", CLAMP_TYPES, 2, CLAMP_MINMAX);
    in_float(d, "Value", "Valor", 1.0f, -BIG, BIG, 0);
    in_float(d, "Min", "Mín.", 0.0f, -BIG, BIG, 0);
    in_float(d, "Max", "Máx.", 1.0f, -BIG, BIG, 0);
    out(d, "Result", "Resultado", SOCK_FLOAT);

    d = def_begin(NODE_SEPARATE_XYZ, "ShaderNodeSeparateXYZ", "Separar XYZ", NODECAT_CONVERTER, 140);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, 0);
    out(d, "X", "X", SOCK_FLOAT);
    out(d, "Y", "Y", SOCK_FLOAT);
    out(d, "Z", "Z", SOCK_FLOAT);

    d = def_begin(NODE_COMBINE_XYZ, "ShaderNodeCombineXYZ", "Combinar XYZ", NODECAT_CONVERTER, 140);
    in_float(d, "X", "X", 0.0f, -BIG, BIG, 0);
    in_float(d, "Y", "Y", 0.0f, -BIG, BIG, 0);
    in_float(d, "Z", "Z", 0.0f, -BIG, BIG, 0);
    out(d, "Vector", "Vetor", SOCK_VECTOR);

    d = def_begin(NODE_SEPARATE_COLOR, "ShaderNodeSeparateColor", "Separar cor", NODECAT_CONVERTER, 140);
    prop(d, "Modo", COLOR_MODES, 3, COLOR_MODE_RGB);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    out(d, "Red", "Vermelho", SOCK_FLOAT);
    out(d, "Green", "Verde", SOCK_FLOAT);
    out(d, "Blue", "Azul", SOCK_FLOAT);

    d = def_begin(NODE_COMBINE_COLOR, "ShaderNodeCombineColor", "Combinar cor", NODECAT_CONVERTER, 140);
    prop(d, "Modo", COLOR_MODES, 3, COLOR_MODE_RGB);
    in_fac(d, "Red", "Vermelho", 0.0f);
    in_fac(d, "Green", "Verde", 0.0f);
    in_fac(d, "Blue", "Azul", 0.0f);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(NODE_RGB_TO_BW, "ShaderNodeRGBToBW", "RGB para P&B", NODECAT_CONVERTER, 140);
    in_color(d, "Color", "Cor", 0.5f, 0.5f, 0.5f);
    out(d, "Val", "Valor", SOCK_FLOAT);

    d = def_begin(NODE_BLACKBODY, "ShaderNodeBlackbody", "Corpo negro", NODECAT_CONVERTER, 140);
    in_float(d, "Temperature", "Temperatura", 1500.0f, 800.0f, 12000.0f, 0);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(NODE_FLOAT_CURVE, "ShaderNodeFloatCurve", "Curva de valor", NODECAT_CONVERTER, 220);
    prop(d, "Extensão", CURVE_EXTEND, 2, 1);
    in_fac(d, "Factor", "Fator", 1.0f);
    in_float(d, "Value", "Valor", 1.0f, -BIG, BIG, 0);
    out(d, "Value", "Valor", SOCK_FLOAT);

    // --- Output ---
    d = def_begin(NODE_OUTPUT_MATERIAL, "ShaderNodeOutputMaterial", "Saída do material", NODECAT_OUTPUT, 140);
    in_shader(d, "Surface", "Superfície");
    in_shader(d, "Volume", "Volume");
    add_in(d, "Displacement", "Deslocamento", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE);
    in_float(d, "Thickness", "Espessura", 0.0f, 0.0f, BIG, SOCKF_HIDE_VALUE); // EEVEE's (Blender 4.2+)
    prop(d, "Emissão", OUTPUT_EMITS, 3, OUTPUT_EMIT_LIGHTS); // Tlender's (NODE_OUTPUT_EMIT_PROP): the key plane's footage

    // --- World (world.h) ---
    d = def_begin(NODE_OUTPUT_WORLD, "ShaderNodeOutputWorld", "Saída do mundo", NODECAT_OUTPUT, 140);
    in_shader(d, "Surface", "Superfície");
    in_shader(d, "Volume", "Volume");

    d = def_begin(NODE_BACKGROUND, "ShaderNodeBackground", "Fundo", NODECAT_SHADER, 140);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_float(d, "Strength", "Intensidade", 1.0f, 0.0f, 1000000.0f, 0);
    out(d, "Background", "Fundo", SOCK_SHADER);

    d = def_begin(NODE_TEX_ENVIRONMENT, "ShaderNodeTexEnvironment", "Textura de ambiente", NODECAT_TEXTURE, 220);
    prop(d, "Interpolação", ENV_INTERP, 4, IMAGE_INTERP_LINEAR);
    prop(d, "Projeção", ENV_PROJECTIONS, 2, ENV_EQUIRECTANGULAR);
    prop(d, "Espaço de cor", IMAGE_COLORSPACES, 2, IMAGE_COLORSPACE_SRGB);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_POSITION);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Alpha", "Alfa", SOCK_FLOAT);

    // --- Hair and particles (kernel_hair.h) ---
    d = def_begin(NODE_BSDF_HAIR_PRINCIPLED, "ShaderNodeBsdfHairPrincipled", "BSDF Hair Principled", NODECAT_SHADER, 220);
    prop(d, "Modelo", HAIR_MODELS, 2, HAIR_MODEL_CHIANG);
    prop(d, "Parametrização", HAIR_PARAMS, 3, HAIR_PARAM_COLOR);
    in_color(d, "Color", "Cor", 0.017513f, 0.005763f, 0.002059f);
    in_fac(d, "Melanin", "Melanina", 0.8f);
    in_fac(d, "Melanin Redness", "Vermelhidão da melanina", 1.0f);
    in_color(d, "Tint", "Tonalidade", 1.0f, 1.0f, 1.0f);
    in_vector(d, "Absorption Coefficient", "Coeficiente de absorção", 0.245531f, 0.52f, 1.365f, 0);
    in_float(d, "Aspect Ratio", "Proporção", 0.85f, 0.0f, 1.0f, SOCKF_FACTOR);
    in_fac(d, "Roughness", "Rugosidade", 0.3f);
    in_fac(d, "Radial Roughness", "Rugosidade radial", 0.3f);
    in_fac(d, "Coat", "Revestimento", 0.0f);
    in_float(d, "IOR", "IOR", 1.55f, 0.0f, 1000.0f, 0);
    in_float(d, "Offset", "Deslocamento", 0.034906585f, -1.5707963f, 1.5707963f, SOCKF_ANGLE);
    in_fac(d, "Random Color", "Cor aleatória", 0.0f);
    in_fac(d, "Random Roughness", "Rugosidade aleatória", 0.0f);
    in_float(d, "Random", "Aleatório", 0.0f, 0.0f, 1.0f, SOCKF_HIDE_VALUE); // unlinked: the strand's random number
    in_float(d, "R lobe", "Reflexão", 1.0f, 0.0f, 1.0f, SOCKF_FACTOR);
    in_float(d, "TT lobe", "Transmissão", 1.0f, 0.0f, 1.0f, SOCKF_FACTOR);
    in_float(d, "TRT lobe", "Reflexão secundária", 1.0f, 0.0f, 1.0f, SOCKF_FACTOR);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_BSDF_HAIR, "ShaderNodeBsdfHair", "BSDF Hair", NODECAT_SHADER, 160);
    prop(d, "Componente", HAIR_COMPONENTS, 2, 0);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_float(d, "Offset", "Deslocamento", 0.0f, -1.5707963f, 1.5707963f, SOCKF_ANGLE);
    in_fac(d, "RoughnessU", "Rugosidade U", 0.1f);
    in_fac(d, "RoughnessV", "Rugosidade V", 1.0f);
    add_in(d, "Tangent", "Tangente", SOCK_VECTOR, 0, 0, 0, -1, 1, SOCKF_HIDE_VALUE); // unlinked: the fiber
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    // Tlender's stylized hair (anime / cel): banded diffuse with a root-to-tip ramp, two shifted highlight bands and a
    // rim glow
    d = def_begin(NODE_BSDF_HAIR_TOON, "TlShaderNodeBsdfHairToon", "BSDF Hair Toon", NODECAT_SHADER, 220);
    in_color(d, "Root Color", "Cor da raiz", 0.10f, 0.045f, 0.025f);
    in_color(d, "Tip Color", "Cor da ponta", 0.36f, 0.19f, 0.09f);
    in_float(d, "Gradient", "Gradiente", 1.0f, 0.0f, 10.0f, 0);
    in_float(d, "Bands", "Faixas", 2.0f, 1.0f, 8.0f, 0);
    in_fac(d, "Softness", "Suavidade", 0.1f);
    in_normal(d, "Normal", "Normal");
    add_in(d, "Tangent", "Tangente", SOCK_VECTOR, 0, 0, 0, -1, 1, SOCKF_HIDE_VALUE);
    panel(d, "Brilho");
    in_color(d, "Highlight Color", "Cor", 0.95f, 0.8f, 0.62f);
    in_float(d, "Highlight Shift", "Deslocamento", -0.1f, -1.0f, 1.0f, SOCKF_FACTOR);
    in_fac(d, "Highlight Width", "Largura", 0.08f);
    in_color(d, "Secondary Color", "Cor secundária", 0.55f, 0.36f, 0.24f);
    in_float(d, "Secondary Shift", "Deslocamento secundário", 0.2f, -1.0f, 1.0f, SOCKF_FACTOR);
    in_fac(d, "Secondary Width", "Largura secundária", 0.2f);
    panel(d, "Borda");
    in_color(d, "Rim Color", "Cor", 1.0f, 0.92f, 0.82f);
    in_float(d, "Rim Strength", "Intensidade", 0.3f, 0.0f, 100.0f, 0);
    in_fac(d, "Rim Width", "Largura", 0.3f);
    end_panels(d);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    // Blender 5.x calls it Curves Info; Root UV and Surface Color are Tlender's
    d = def_begin(NODE_HAIR_INFO, "ShaderNodeHairInfo", "Informações do hair", NODECAT_INPUT, 160);
    out(d, "Is Strand", "É fio", SOCK_FLOAT);
    out(d, "Intercept", "Interceptação", SOCK_FLOAT);
    out(d, "Length", "Comprimento", SOCK_FLOAT);
    out(d, "Thickness", "Espessura", SOCK_FLOAT);
    out(d, "Tangent Normal", "Normal tangente", SOCK_VECTOR);
    out(d, "Random", "Aleatório", SOCK_FLOAT);
    out(d, "Root UV", "UV da raiz", SOCK_VECTOR);
    out(d, "Surface Color", "Cor da superfície", SOCK_COLOR);

    d = def_begin(NODE_PARTICLE_INFO, "ShaderNodeParticleInfo", "Informações da partícula", NODECAT_INPUT, 160);
    out(d, "Index", "Índice", SOCK_FLOAT);
    out(d, "Random", "Aleatório", SOCK_FLOAT);
    out(d, "Age", "Idade", SOCK_FLOAT);
    out(d, "Lifetime", "Tempo de vida", SOCK_FLOAT);
    out(d, "Location", "Localização", SOCK_VECTOR);
    out(d, "Size", "Tamanho", SOCK_FLOAT);
    out(d, "Velocity", "Velocidade", SOCK_VECTOR);
    out(d, "Angular Velocity", "Velocidade angular", SOCK_VECTOR);
    out(d, "Color", "Cor", SOCK_COLOR); // Tlender: Color over Life (the particle's color), else the object's

    // Volumes of volume objects (smoke simulations, OpenVDB files): Blender's Volume Info, and Tlender's Fire, Smoke and
    // Explosion (one instruction; the same sockets, other defaults)
    d = def_begin(NODE_VOLUME_INFO, "ShaderNodeVolumeInfo", "Informações do volume", NODECAT_INPUT, 150);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Density", "Densidade", SOCK_FLOAT);
    out(d, "Flame", "Chama", SOCK_FLOAT);
    out(d, "Temperature", "Temperatura", SOCK_FLOAT);
    for (int kind = 0; kind < 3; kind++) {
        static const int types[3] = { NODE_VOLUME_FIRE, NODE_VOLUME_SMOKE, NODE_VOLUME_EXPLOSION };
        static const char* const ids[3] = { "TlShaderNodeVolumeFire", "TlShaderNodeVolumeSmoke", "TlShaderNodeVolumeExplosion" };
        static const char* const labels[3] = { "Fogo", "Fumaça", "Explosão" };
        // density, smoke gray, anisotropy, flame strength, temperatures (K), glow, color preset
        static const float dens[3] = { 2.0f, 5.0f, 6.0f }, gray[3] = { 0.18f, 0.6f, 0.12f }, aniso[3] = { 0.2f, 0.3f, 0.25f };
        static const float flame[3] = { 25.0f, 0.0f, 40.0f }, tmin[3] = { 1300.0f, 800.0f, 1400.0f }, tmax[3] = { 2800.0f, 1500.0f, 3200.0f };
        static const float glow[3] = { 0.03f, 0.0f, 0.3f };
        static const float shadow[3] = { 0.3f, 0.3f, 0.4f }, heat_smoke[3] = { 0.4f, 0.0f, 0.4f };
        static const int preset[3] = { 0, 0, 2 };
        d = def_begin(types[kind], ids[kind], labels[kind], NODECAT_SHADER, 190);
        prop(d, "Cor do fogo", FIRE_COLORS, 6, preset[kind]);
        in_float(d, "Density", "Densidade", dens[kind], 0.0f, 1000000.0f, 0);
        in_color(d, "Smoke Color", "Cor da fumaça", gray[kind], gray[kind], gray[kind]);
        in_float(d, "Anisotropy", "Anisotropia", aniso[kind], -1.0f, 1.0f, SOCKF_FACTOR);
        in_color(d, "Absorption Color", "Cor de absorção", 0.0f, 0.0f, 0.0f);
        in_float(d, "Flame Strength", "Intensidade da chama", flame[kind], 0.0f, 1000000.0f, 0);
        in_color(d, "Flame Tint", "Tonalidade da chama", 1.0f, 1.0f, 1.0f);
        in_float(d, "Temperature Min", "Temperatura mínima", tmin[kind], 0.0f, 100000.0f, 0);
        in_float(d, "Temperature Max", "Temperatura máxima", tmax[kind], 0.0f, 100000.0f, 0);
        in_float(d, "Smoke Glow", "Brilho da fumaça", glow[kind], 0.0f, 1000.0f, 0);
        // the smoke of the flames (wave 0.08): darkness of its shadow, its own light (for night scenes), and hot air
        // shown as smoke where the simulation made little of it
        in_fac(d, "Smoke Shadow", "Sombra da fumaça", shadow[kind]);
        in_float(d, "Smoke Ambient", "Luz própria da fumaça", 0.0f, 0.0f, 100.0f, 0);
        in_float(d, "Smoke From Heat", "Fumaça do calor", heat_smoke[kind], 0.0f, 100.0f, 0);
        out(d, "Volume", "Volume", SOCK_SHADER);
    }
    build_sim_defs();
    build_layer_defs();
    build_sky_defs();
    build_rain_defs();
}

static void ensure_defs(void) {
    if (g_defs_ready) return;
    build_defs();
    g_defs_ready = true;
}

const NodeDef* node_def(int type) {
    ensure_defs();
    if (node_type_is_shgroup(type)) return shgroup_node_def(type);
    if (type >= TEX_NODE_FIRST) return texnode_def(type);
    if (type >= GEO_NODE_FIRST) return geonode_def(type);
    if (type >= CROWD_NODE_FIRST) return crowdnode_def(type);
    if (type >= SIM_NODE_FIRST) return simnode_def(type);
    if (type >= CMP_NODE_FIRST) return cmp_node_def(type);
    if (type <= 0 || type >= NODE_TYPE_COUNT || !g_defs[type].idname) return NULL;
    return &g_defs[type];
}

const NodeDef* node_def_by_idname(const char* idname) {
    ensure_defs();
    for (int i = 0; i < g_order_count; i++)
        if (strcmp(g_defs[g_order[i]].idname, idname) == 0) return &g_defs[g_order[i]];
    const NodeDef* c = cmp_node_def_by_idname(idname);
    if (!c) c = simnode_def_by_idname(idname);
    if (!c) c = crowdnode_def_by_idname(idname);
    if (!c) c = geonode_def_by_idname(idname);
    return c ? c : texnode_def_by_idname(idname);
}

int node_def_list(const NodeDef** out_defs, int cap) {
    ensure_defs();
    int n = 0;
    for (int i = 0; i < g_order_count && n < cap; i++) out_defs[n++] = &g_defs[g_order[i]];
    return n;
}

const char* node_category_label(int category) {
    static const char* const labels[NODECAT_ALL_COUNT] = { "Entrada", "Shader", "Textura", "Cor", "Vetor", "Conversor",
                                                           "Saída", "Filtro", "Recorte", "Máscara", "Transformação",
                                                           "Utilidades", "Formas", "Emissores", "Forças",
                                                           "Colisores", "Modificadores", "Simulações", "Saída da simulação", "Tracking",
                                                           "Agentes", "Distribuição", "Comportamentos", "Multidão",
                                                           "Entrada", "Saída", "Geometria", "Atributo", "Malha", "Curva",
                                                           "Ponto", "Instâncias", "Utilidades",
                                                           "Entrada", "Procedurais", "Geradores", "Filtros", "Misturar", "Saída" };
    return category >= 0 && category < NODECAT_ALL_COUNT ? labels[category] : "";
}

#define RGBA32(r, g, b) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | 0xFF000000u)

uint32_t node_category_color(int category) {
    switch (category) {
    case NODECAT_INPUT: return RGBA32(131, 39, 51);
    case NODECAT_SHADER: return RGBA32(36, 98, 61);
    case NODECAT_TEXTURE: return RGBA32(121, 70, 29);
    case NODECAT_COLOR: return RGBA32(108, 105, 30);
    case NODECAT_VECTOR: return RGBA32(59, 50, 125);
    case NODECAT_CONVERTER: return RGBA32(36, 87, 120);
    case NODECAT_CMP_FILTER: return RGBA32(84, 51, 125);
    case NODECAT_CMP_KEYING: return RGBA32(53, 104, 98);
    case NODECAT_CMP_MASK: return RGBA32(96, 96, 96);
    case NODECAT_CMP_TRANSFORM: return RGBA32(48, 92, 110);
    case NODECAT_CMP_UTILITY: return RGBA32(68, 68, 68);
    case NODECAT_SIM_SHAPE: return RGBA32(92, 64, 128);
    case NODECAT_SIM_EMITTER: return RGBA32(140, 76, 30);
    case NODECAT_SIM_FORCE: return RGBA32(38, 100, 116);
    case NODECAT_SIM_COLLIDER: return RGBA32(80, 80, 80);
    case NODECAT_SIM_MODIFIER: return RGBA32(120, 52, 52);
    case NODECAT_SIM_SOLVER: return RGBA32(36, 104, 66);
    case NODECAT_SIM_OUTPUT: return RGBA32(100, 22, 32);
    case NODECAT_CMP_CLIP: return RGBA32(60, 74, 104);
    case NODECAT_CROWD_AGENT: return RGBA32(44, 96, 132);
    case NODECAT_CROWD_PLACE: return RGBA32(104, 84, 40);
    case NODECAT_CROWD_BEHAVIOR: return RGBA32(70, 112, 52);
    case NODECAT_CROWD_SOLVER: return RGBA32(116, 48, 92);
    case NODECAT_GEO_INPUT: return RGBA32(131, 39, 51);
    case NODECAT_GEO_OUTPUT: return RGBA32(100, 22, 32);
    case NODECAT_GEO_GEOMETRY: return RGBA32(29, 114, 92);
    case NODECAT_GEO_ATTRIBUTE: return RGBA32(29, 114, 92);
    case NODECAT_GEO_MESH: return RGBA32(29, 114, 92);
    case NODECAT_GEO_CURVE: return RGBA32(29, 114, 92);
    case NODECAT_GEO_POINT: return RGBA32(29, 114, 92);
    case NODECAT_GEO_INSTANCES: return RGBA32(29, 114, 92);
    case NODECAT_GEO_UTILITIES: return RGBA32(60, 60, 60);
    case NODECAT_TEX_INPUT: return RGBA32(131, 39, 51);
    case NODECAT_TEX_PROCEDURAL: return RGBA32(121, 72, 34);
    case NODECAT_TEX_GENERATOR: return RGBA32(70, 112, 52);
    case NODECAT_TEX_FILTER: return RGBA32(45, 70, 120);
    case NODECAT_TEX_BLEND: return RGBA32(60, 60, 60);
    case NODECAT_TEX_OUTPUT: return RGBA32(100, 22, 32);
    default: return RGBA32(100, 22, 32);
    }
}

uint32_t node_socket_type_color(int type) {
    switch (type) {
    case SOCK_VECTOR: return RGBA32(99, 99, 199);
    case SOCK_COLOR: return RGBA32(199, 199, 41);
    case SOCK_SHADER: return RGBA32(99, 199, 99);
    default: return RGBA32(161, 161, 161);
    }
}

// ---------------------------------------------------------------------------
// Trees
// ---------------------------------------------------------------------------

void nodetree_init(NodeTree* t) {
    memset(t, 0, sizeof *t);
    t->active = -1;
    t->zoom = 1.0f;
}

static void node_set_defaults(Node* n, const NodeDef* d) {
    memset(n, 0, sizeof *n);
    n->type = d->type;
    for (int i = 0; i < d->nin; i++) memcpy(n->in[i], d->in[i].def, sizeof n->in[i]);
    for (int i = 0; i < d->nprops; i++) n->prop[i] = d->props[i].def;
    if (d->type == NODE_RGB) {
        n->value[0] = n->value[1] = n->value[2] = 0.5f;
        n->value[3] = 1.0f;
    }
    if (d->type == NODE_VALUE) n->value[0] = 0.5f;
    if (d->type == NODE_COLOR_RAMP) { // black to white, like Blender
        n->ramp_count = 2;
        float r[2][5] = { { 0.0f, 0.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f } };
        memcpy(n->ramp, r, sizeof r);
    }
    if (d->type == NODE_NORMAL) n->value[2] = 1.0f;
    if (node_is_curves(d->type)) {
        // Blender's: straight lines over [0, 1] (C, R, G, B) or [-1, 1] (X, Y, Z)
        int curves = node_is_rgb_curves(d->type) ? 4 : d->type == NODE_VECTOR_CURVE ? 3 : 1;
        float lo = d->type == NODE_VECTOR_CURVE ? -1.0f : 0.0f;
        n->ramp_count = 0;
        for (int c = 0; c < curves; c++)
            for (int k = 0; k < 2; k++) {
                float* p = n->ramp[n->ramp_count++];
                p[0] = p[1] = k ? 1.0f : lo;
                p[2] = (float)c;
                p[3] = p[4] = 0.0f;
            }
    }
    if (node_type_is_shgroup(d->type)) return; // the interface's defaults (above)
    if (d->type >= TEX_NODE_FIRST) texnode_init_defaults(n);
    else if (d->type >= GEO_NODE_FIRST) geonode_init_defaults(n);
    else if (d->type >= CROWD_NODE_FIRST) crowdnode_init_defaults(n);
    else if (d->type >= SIM_NODE_FIRST) simnode_init_defaults(n);
    else if (d->type >= CMP_NODE_FIRST) cmp_node_init_defaults(n);
}

bool node_is_rgb_curves(int type) { return type == NODE_RGB_CURVE || type == CMP_NODE_CURVE_RGB; }
bool node_is_curves(int type) {
    return node_is_rgb_curves(type) || type == NODE_VECTOR_CURVE || type == NODE_FLOAT_CURVE;
}

// ---------------------------------------------------------------------------
// Curves: Blender's CurveMapping (curvemap_make_table / curvemap_evaluateF in BKE colortools)
// ---------------------------------------------------------------------------

#define CM_RESOL 32
#define CM_TABLE 256

typedef struct CurveTable {
    float x[CM_TABLE + 1], y[CM_TABLE + 1];
    float ext_in[2], ext_out[2];
    float min, range; // table x = min + i * range
    bool extrapolate;
} CurveTable;

typedef struct CurveBez {
    float v[3][2]; // left handle, point, right handle
    int h;
} CurveBez;

static float len2(float x, float y) { return sqrtf(x * x + y * y); }

static void curve_calchandle(CurveBez* b, const CurveBez* prev, const CurveBez* next) {
    float* p2 = b->v[1];
    float pt[2];
    const float *p1, *p3;
    if (!prev) {
        p3 = next->v[1];
        pt[0] = 2.0f * p2[0] - p3[0];
        pt[1] = 2.0f * p2[1] - p3[1];
        p1 = pt;
    } else {
        p1 = prev->v[1];
    }
    if (!next) {
        p1 = prev->v[1];
        pt[0] = 2.0f * p2[0] - p1[0];
        pt[1] = 2.0f * p2[1] - p1[1];
        p3 = pt;
    } else {
        p3 = next->v[1];
    }
    float da[2] = { p2[0] - p1[0], p2[1] - p1[1] }, db[2] = { p3[0] - p2[0], p3[1] - p2[1] };
    float la = len2(da[0], da[1]), lb = len2(db[0], db[1]);
    if (la == 0.0f) la = 1.0f;
    if (lb == 0.0f) lb = 1.0f;
    if (b->h == CURVE_HANDLE_AUTO || b->h == CURVE_HANDLE_AUTO_ANIM) {
        float t[2] = { db[0] / lb + da[0] / la, db[1] / lb + da[1] / la };
        float len = len2(t[0], t[1]) * 2.5614f;
        if (len != 0.0f) {
            float a = la / len, c = lb / len;
            b->v[0][0] = p2[0] - t[0] * a;
            b->v[0][1] = p2[1] - t[1] * a;
            b->v[2][0] = p2[0] + t[0] * c;
            b->v[2][1] = p2[1] + t[1] * c;
            if (b->h == CURVE_HANDLE_AUTO_ANIM && next && prev) { // horizontal at extremes, not past the neighbors
                float y1 = prev->v[1][1] - p2[1], y2 = next->v[1][1] - p2[1];
                if ((y1 <= 0.0f && y2 <= 0.0f) || (y1 >= 0.0f && y2 >= 0.0f)) {
                    b->v[0][1] = b->v[2][1] = p2[1];
                } else if (y1 <= 0.0f) {
                    if (prev->v[1][1] > b->v[0][1]) b->v[0][1] = prev->v[1][1];
                    if (next->v[1][1] < b->v[2][1]) b->v[2][1] = next->v[1][1];
                } else {
                    if (prev->v[1][1] < b->v[0][1]) b->v[0][1] = prev->v[1][1];
                    if (next->v[1][1] > b->v[2][1]) b->v[2][1] = next->v[1][1];
                }
            }
        }
    }
    if (b->h == CURVE_HANDLE_VECTOR) {
        b->v[0][0] = p2[0] - da[0] / 3.0f;
        b->v[0][1] = p2[1] - da[1] / 3.0f;
        b->v[2][0] = p2[0] + db[0] / 3.0f;
        b->v[2][1] = p2[1] + db[1] / 3.0f;
    }
}

static void correct_bezpart(const float* v1, float* v2, float* v3, const float* v4) {
    float h1[2] = { v1[0] - v2[0], v1[1] - v2[1] }, h2[2] = { v4[0] - v3[0], v4[1] - v3[1] };
    float len = v4[0] - v1[0], l1 = fabsf(h1[0]), l2 = fabsf(h2[0]);
    if (l1 + l2 == 0.0f || l1 + l2 <= len) return;
    float f = len / (l1 + l2);
    v2[0] = v1[0] - f * h1[0];
    v2[1] = v1[1] - f * h1[1];
    v3[0] = v4[0] - f * h2[0];
    v3[1] = v4[1] - f * h2[1];
}

static void forward_diff_bezier(float q0, float q1, float q2, float q3, float* p, int it, int stride) {
    float f = (float)it;
    float r0 = q0, r1 = 3.0f * (q1 - q0) / f;
    f *= f;
    float r2 = 3.0f * (q0 - 2.0f * q1 + q2) / f;
    f *= (float)it;
    float r3 = (q3 - q0 + 3.0f * (q1 - q2)) / f;
    q0 = r0;
    q1 = r1 + r2 + r3;
    q2 = 2.0f * r2 + 6.0f * r3;
    q3 = 6.0f * r3;
    for (int a = 0; a <= it; a++) {
        *p = q0;
        p += stride;
        q0 += q1;
        q1 += q2;
        q2 += q3;
    }
}

static float curve_extend(const CurveTable* t, float x, const float* first, const float* last) {
    if (x <= first[0]) {
        if (!t->extrapolate) return first[1];
        if (t->ext_in[0] == 0.0f) return first[1] + t->ext_in[1] * 10000.0f;
        return first[1] + t->ext_in[1] * (x - first[0]) / t->ext_in[0];
    }
    if (x >= last[0]) {
        if (!t->extrapolate) return last[1];
        if (t->ext_out[0] == 0.0f) return last[1] - t->ext_out[1] * 10000.0f;
        return last[1] + t->ext_out[1] * (x - last[0]) / t->ext_out[0];
    }
    return 0.0f;
}

// Table of curve c (points sorted by x). False without points.
static bool curve_table(const Node* n, int c, CurveTable* t) {
    CurveBez bez[CURVES_MAX_POINTS];
    int np = 0;
    float clip_lo = n->type == NODE_VECTOR_CURVE ? -1.0f : 0.0f;
    t->min = clip_lo;
    float max = 1.0f;
    for (int i = 0; i < n->ramp_count && np < CURVES_MAX_POINTS; i++) {
        if ((int)n->ramp[i][2] != c) continue;
        CurveBez* b = &bez[np++];
        memset(b, 0, sizeof *b);
        b->v[1][0] = n->ramp[i][0];
        b->v[1][1] = n->ramp[i][1];
        b->h = (int)n->ramp[i][3];
        if (b->v[1][0] < t->min) t->min = b->v[1][0];
        if (b->v[1][0] > max) max = b->v[1][0];
    }
    t->extrapolate = n->prop[0] != 0;
    if (np == 0) return false;
    if (np == 1) { // a single point: a constant
        for (int a = 0; a <= CM_TABLE; a++) {
            t->x[a] = t->min + (float)a * (max - t->min) / CM_TABLE;
            t->y[a] = bez[0].v[1][1];
        }
        t->range = (max - t->min) / CM_TABLE;
        t->ext_in[0] = t->ext_out[0] = 1.0f;
        t->ext_in[1] = t->ext_out[1] = 0.0f;
        return true;
    }
    for (int a = 0; a < np; a++) curve_calchandle(&bez[a], a ? &bez[a - 1] : NULL, a < np - 1 ? &bez[a + 1] : NULL);
    // The first and last handles point to the closest handle instead of the next point's center
    if (np > 2) {
        if (bez[0].h == CURVE_HANDLE_AUTO) {
            float hl = len2(bez[0].v[2][0] - bez[0].v[1][0], bez[0].v[2][1] - bez[0].v[1][1]);
            float v[2] = { bez[1].v[0][0], bez[1].v[0][1] };
            if (v[0] < bez[0].v[1][0]) v[0] = bez[0].v[1][0];
            v[0] -= bez[0].v[1][0];
            v[1] -= bez[0].v[1][1];
            float nl = len2(v[0], v[1]);
            if (nl > 1.1920929e-7f) {
                v[0] *= hl / nl;
                v[1] *= hl / nl;
                bez[0].v[2][0] = bez[0].v[1][0] + v[0];
                bez[0].v[2][1] = bez[0].v[1][1] + v[1];
                bez[0].v[0][0] = bez[0].v[1][0] - v[0];
                bez[0].v[0][1] = bez[0].v[1][1] - v[1];
            }
        }
        int a = np - 1;
        if (bez[a].h == CURVE_HANDLE_AUTO) {
            float hl = len2(bez[a].v[0][0] - bez[a].v[1][0], bez[a].v[0][1] - bez[a].v[1][1]);
            float v[2] = { bez[a - 1].v[2][0], bez[a - 1].v[2][1] };
            if (v[0] > bez[a].v[1][0]) v[0] = bez[a].v[1][0];
            v[0] -= bez[a].v[1][0];
            v[1] -= bez[a].v[1][1];
            float nl = len2(v[0], v[1]);
            if (nl > 1.1920929e-7f) {
                v[0] *= hl / nl;
                v[1] *= hl / nl;
                bez[a].v[0][0] = bez[a].v[1][0] + v[0];
                bez[a].v[0][1] = bez[a].v[1][1] + v[1];
                bez[a].v[2][0] = bez[a].v[1][0] - v[0];
                bez[a].v[2][1] = bez[a].v[1][1] - v[1];
            }
        }
    }
    static __declspec(thread) float all[(CURVES_MAX_POINTS - 1) * CM_RESOL * 2]; // the compositor has its own thread
    int total = (np - 1) * CM_RESOL;
    for (int a = 0; a < np - 1; a++) {
        float* p = all + a * 2 * CM_RESOL;
        correct_bezpart(bez[a].v[1], bez[a].v[2], bez[a + 1].v[0], bez[a + 1].v[1]);
        forward_diff_bezier(bez[a].v[1][0], bez[a].v[2][0], bez[a + 1].v[0][0], bez[a + 1].v[1][0], p, CM_RESOL - 1, 2);
        forward_diff_bezier(bez[a].v[1][1], bez[a].v[2][1], bez[a + 1].v[0][1], bez[a + 1].v[1][1], p + 1, CM_RESOL - 1, 2);
    }
    // First and last handles, unit length, for the extrapolation
    t->ext_in[0] = bez[0].v[0][0] - bez[0].v[1][0];
    t->ext_in[1] = bez[0].v[0][1] - bez[0].v[1][1];
    float l = len2(t->ext_in[0], t->ext_in[1]);
    if (l > 0.0f) t->ext_in[0] /= l, t->ext_in[1] /= l;
    t->ext_out[0] = bez[np - 1].v[1][0] - bez[np - 1].v[2][0];
    t->ext_out[1] = bez[np - 1].v[1][1] - bez[np - 1].v[2][1];
    l = len2(t->ext_out[0], t->ext_out[1]);
    if (l > 0.0f) t->ext_out[0] /= l, t->ext_out[1] /= l;
    // Equal x steps over [min, max]
    t->range = (max - t->min) / CM_TABLE;
    const float* first = all;
    const float* last = all + 2 * (total - 1);
    const float* p = all;
    for (int a = 0; a <= CM_TABLE; a++) {
        float x = t->min + (float)a * t->range;
        t->x[a] = x;
        while (x >= p[0] && p != last) p += 2;
        if (p == first || (p == last && x >= p[0])) {
            if (fabsf(x - p[0]) <= 1e-6f) t->y[a] = p[1];
            else t->y[a] = curve_extend(t, x, first, last);
        } else {
            float f1 = p[0] - p[-2], f2 = p[0] - x;
            f1 = f1 > 1.1920929e-7f ? f2 / f1 : 0.0f;
            t->y[a] = f1 * p[-1] + (1.0f - f1) * p[1];
        }
    }
    return true;
}

static float curve_table_eval(const CurveTable* t, float x) {
    float fi = t->range > 0.0f ? (x - t->min) / t->range : 0.0f;
    if (fi < 0.0f || fi > CM_TABLE) {
        float first[2] = { t->x[0], t->y[0] }, last[2] = { t->x[CM_TABLE], t->y[CM_TABLE] };
        return curve_extend(t, x, first, last);
    }
    int i = (int)fi;
    if (i < 0) return t->y[0];
    if (i >= CM_TABLE) return t->y[CM_TABLE];
    fi -= (float)i;
    return (1.0f - fi) * t->y[i] + fi * t->y[i + 1];
}

float node_curve_eval(const Node* n, int c, float x) {
    static __declspec(thread) CurveTable t; // the compositor evaluates curves on its own thread
    // RGB: the combined curve first, then the channel's (Cycles' curvemapping_color_to_array)
    if (node_is_rgb_curves(n->type) && c != 3 && curve_table(n, 3, &t)) x = curve_table_eval(&t, x);
    if (!curve_table(n, c, &t)) return x;
    return curve_table_eval(&t, x);
}

int nodetree_add_node(NodeTree* t, int type, float x, float y) {
    const NodeDef* d = node_def(type);
    if (!d || t->node_count >= NT_MAX_NODES) return -1;
    Node* n = &t->nodes[t->node_count];
    node_set_defaults(n, d);
    n->x = x;
    n->y = y;
    return t->node_count++;
}

void nodetree_default_material(NodeTree* t) {
    nodetree_init(t);
    int bsdf = nodetree_add_node(t, NODE_BSDF_PRINCIPLED, -200.0f, -40.0f);
    int outn = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 120.0f, -40.0f);
    nodetree_link(t, bsdf, 0, outn, 0);
    t->active = outn;
    t->view_x = -260.0f;
    t->view_y = -80.0f;
}

void nodetree_remove_node(NodeTree* t, int index) {
    if (index < 0 || index >= t->node_count) return;
    int k = 0;
    for (int i = 0; i < t->link_count; i++) {
        NodeLink l = t->links[i];
        if (l.from == index || l.to == index) continue;
        if (l.from > index) l.from--;
        if (l.to > index) l.to--;
        t->links[k++] = l;
    }
    t->link_count = k;
    memmove(&t->nodes[index], &t->nodes[index + 1], sizeof(Node) * (size_t)(t->node_count - index - 1));
    t->node_count--;
    if (t->active == index) t->active = -1;
    else if (t->active > index) t->active--;
}

int nodetree_input_link(const NodeTree* t, int to, int to_sock) {
    for (int i = 0; i < t->link_count; i++)
        if (t->links[i].to == to && t->links[i].to_sock == to_sock) return i;
    return -1;
}

void nodetree_unlink_input(NodeTree* t, int to, int to_sock) {
    int i = nodetree_input_link(t, to, to_sock);
    if (i < 0) return;
    t->links[i] = t->links[t->link_count - 1];
    t->link_count--;
}

void nodetree_remove_link(NodeTree* t, int link) {
    if (link < 0 || link >= t->link_count) return;
    t->links[link] = t->links[t->link_count - 1];
    t->link_count--;
}

bool nodetree_depends_on(const NodeTree* t, int to, int from) {
    // Is `from` reachable upstream of `to`? Iterative search over the links.
    if (to == from) return true;
    bool seen[NT_MAX_NODES] = { 0 };
    int stack[NT_MAX_NODES], sp = 0;
    stack[sp++] = to;
    seen[to] = true;
    while (sp > 0) {
        int n = stack[--sp];
        for (int i = 0; i < t->link_count; i++) {
            if (t->links[i].to != n) continue;
            int up = t->links[i].from;
            if (up == from) return true;
            if (!seen[up]) {
                seen[up] = true;
                stack[sp++] = up;
            }
        }
    }
    return false;
}

bool nodetree_link(NodeTree* t, int from, int from_sock, int to, int to_sock) {
    if (from < 0 || from >= t->node_count || to < 0 || to >= t->node_count || from == to) return false;
    const NodeDef* fd = node_def(t->nodes[from].type);
    const NodeDef* td = node_def(t->nodes[to].type);
    if (!fd || !td || from_sock < 0 || from_sock >= fd->nout || to_sock < 0 || to_sock >= td->nin) return false;
    if (fd->out[from_sock].type == SOCK_SHADER && td->in[to_sock].type != SOCK_SHADER) return false;
    if (!socket_linkable(&td->in[to_sock])) return false; // a menu, a boolean or a setting
    // simulation flows: only sockets of the same kind (simnodes.h SimFlowKind)
    if (fd->out[from_sock].kind && td->in[to_sock].kind && fd->out[from_sock].kind != td->in[to_sock].kind) return false;
    // geometry (geonodes.h): a geometry socket joins only another geometry socket
    if ((fd->out[from_sock].kind == GEOF_GEOMETRY) != (td->in[to_sock].kind == GEOF_GEOMETRY)) return false;
    // texture graph images (texgraph.h): an image socket joins only another image socket
    if ((fd->out[from_sock].kind == TEXF_IMAGE) != (td->in[to_sock].kind == TEXF_IMAGE)) return false;
    if (nodetree_depends_on(t, from, to)) return false; // to is upstream of from: a cycle
    if (td->in[to_sock].flags & SOCKF_MULTI) { // many links: the same one twice is nothing new
        for (int i = 0; i < t->link_count; i++)
            if (t->links[i].from == from && t->links[i].from_sock == from_sock && t->links[i].to == to &&
                t->links[i].to_sock == to_sock)
                return true;
    } else {
        nodetree_unlink_input(t, to, to_sock);
    }
    if (t->link_count >= NT_MAX_LINKS) return false;
    NodeLink l = { (int16_t)from, (int16_t)from_sock, (int16_t)to, (int16_t)to_sock };
    t->links[t->link_count++] = l;
    return true;
}

int nodetree_output_node(const NodeTree* t) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == NODE_OUTPUT_MATERIAL || t->nodes[i].type == NODE_OUTPUT_WORLD) return i; // a world tree's
    return -1;
}

int nodetree_surface_principled(const NodeTree* t) {
    int o = nodetree_output_node(t);
    if (o < 0) return -1;
    int l = nodetree_input_link(t, o, 0);
    if (l < 0) return -1;
    int n = t->links[l].from;
    return t->nodes[n].type == NODE_BSDF_PRINCIPLED ? n : -1;
}

bool node_input_available(const Node* n, int sock) {
    if (node_type_is_shgroup(n->type)) return true;
    if (n->type >= TEX_NODE_FIRST) return true;
    if (n->type >= GEO_NODE_FIRST) return geonode_input_available(n, sock);
    if (n->type >= CROWD_NODE_FIRST) return crowdnode_input_available(n, sock);
    if (n->type >= SIM_NODE_FIRST) return simnode_input_available(n, sock);
    if (n->type >= CMP_NODE_FIRST) return cmp_input_available(n, sock);
    if (n->type == NODE_TEX_SKY || n->type == NODE_SKY) return sky_input_available(n, sock);
    if (n->type == NODE_MIX) {
        if (sock == 0) return true;
        int kind = (sock - 1) / 2; // 0 float, 1 vector, 2 color
        return kind == n->prop[0];
    }
    if (n->type == NODE_TEX_NOISE) { // as Blender: Vector from 2D up, W in 1D and 4D, Offset and Gain by type
        int dims = n->prop[0] + 1, type = n->prop[1];
        if (sock == 0) return dims >= 2;
        if (sock == 1) return dims == 1 || dims == 4;
        if (sock == 6) return type != NOISE_FBM && type != NOISE_MULTIFRACTAL;
        if (sock == 7) return type == NOISE_HYBRID_MULTIFRACTAL || type == NOISE_RIDGED_MULTIFRACTAL;
    }
    if (n->type == NODE_BSDF_PRINCIPLED && sock == 10) return n->prop[1] == SSS_RANDOM_WALK_SKIN; // Subsurface IOR
    if (n->type == NODE_SUBSURFACE_SCATTERING && sock == 3) return n->prop[0] == SSS_RANDOM_WALK_SKIN; // IOR
    if (n->type == NODE_SUBSURFACE_SCATTERING && sock == 4) return n->prop[0] != SSS_BURLEY; // Roughness
    if (n->type == NODE_BSDF_HAIR_PRINCIPLED) { // as Blender: by parametrization and model
        int param = n->prop[1];
        bool huang = n->prop[0] == HAIR_MODEL_HUANG;
        if (sock == 0) return param == HAIR_PARAM_COLOR;
        if (sock == 1 || sock == 2 || sock == 3 || sock == 11) return param == HAIR_PARAM_MELANIN;
        if (sock == 4) return param == HAIR_PARAM_ABSORPTION;
        if (sock == 5 || sock >= 14) return huang;
        if (sock == 7 || sock == 8) return !huang;
    }
    return true;
}

bool node_output_available(const Node* n, int sock) {
    if (node_type_is_shgroup(n->type)) return true;
    if (n->type == NODE_MIX) return sock == n->prop[0];
    if (n->type == GEO_NODE_NAMED_ATTRIBUTE && sock < 2) return (sock == 1) == (n->prop[0] == 3 || n->prop[0] == 4); // by type
    if (n->type >= GEO_NODE_FIRST) return geonode_output_available(n, sock);
    return true;
}

void node_ramp_sort(Node* n) {
    for (int i = 1; i < n->ramp_count; i++)
        for (int j = i; j > 0 && n->ramp[j][0] < n->ramp[j - 1][0]; j--) {
            float tmp[5];
            memcpy(tmp, n->ramp[j], sizeof tmp);
            memcpy(n->ramp[j], n->ramp[j - 1], sizeof tmp);
            memcpy(n->ramp[j - 1], tmp, sizeof tmp);
        }
}

// --- Color Ramp stops (Blender's ColorBand: BKE_colorband_*) -------------------------------------------------

static float ramp_sat(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

void node_ramp_eval(const Node* nd, float f, float rgba[4]) {
    int n = nd->ramp_count;
    if (n <= 0) {
        rgba[0] = rgba[1] = rgba[2] = rgba[3] = 0.0f;
        return;
    }
    int a = n; // first stop past f, n when none (as the kernel's NODE_COLOR_RAMP)
    for (int i = 0; i < n; i++)
        if (f < nd->ramp[i][0]) {
            a = i;
            break;
        }
    if (nd->prop[0] >= RAMP_BSPLINE && n > 1) { // svm_ramp_spline
        int i1 = a < n - 1 ? a : n - 1, i2 = a - 1 > 0 ? a - 1 : 0;
        int i0 = a >= n - 1 ? i1 : a + 1, i3 = a < 2 ? i2 : a - 2;
        float p1 = a == n ? 1.0f : nd->ramp[i1][0], p2 = a == 0 ? 0.0f : nd->ramp[i2][0];
        float t = ramp_sat(p2 != p1 ? (f - p1) / (p2 - p1) : (a != n ? 0.0f : 1.0f));
        float t2 = t * t, t3 = t2 * t, w[4];
        if (nd->prop[0] == RAMP_CARDINAL) {
            float fc = 0.71f;
            w[0] = -fc * t3 + 2.0f * fc * t2 - fc * t;
            w[1] = (2.0f - fc) * t3 + (fc - 3.0f) * t2 + 1.0f;
            w[2] = (fc - 2.0f) * t3 + (3.0f - 2.0f * fc) * t2 + fc * t;
            w[3] = fc * t3 - fc * t2;
        } else {
            w[0] = -0.16666666f * t3 + 0.5f * t2 - 0.5f * t + 0.16666666f;
            w[1] = 0.5f * t3 - t2 + 0.66666666f;
            w[2] = -0.5f * t3 + 0.5f * t2 + 0.5f * t + 0.16666666f;
            w[3] = 0.16666666f * t3;
        }
        int idx[4] = { i0, i1, i2, i3 };
        for (int c = 0; c < 4; c++) {
            float v = 0.0f;
            for (int k = 0; k < 4; k++) v += w[k] * nd->ramp[idx[k]][c + 1];
            rgba[c] = ramp_sat(v);
        }
        return;
    }
    int lo = a - 1 > 0 ? a - 1 : 0, hi = a < n - 1 ? a : n - 1;
    float t = 0.0f, plo = nd->ramp[lo][0], phi = nd->ramp[hi][0];
    if (hi != lo && phi > plo) t = ramp_sat((f - plo) / (phi - plo));
    if (nd->prop[0] == RAMP_CONSTANT) t = 0.0f;
    else if (nd->prop[0] == RAMP_EASE) t = t * t * (3.0f - 2.0f * t);
    for (int c = 0; c < 4; c++) rgba[c] = nd->ramp[lo][c + 1] + (nd->ramp[hi][c + 1] - nd->ramp[lo][c + 1]) * t;
}

int node_ramp_active(const Node* n) {
    int a = n->prop[NODE_RAMP_ACTIVE];
    return a >= 0 && a < n->ramp_count ? a : 0;
}

// Places stop i at its sorted position (stable: past the stops at the same position going right, before them going
// left) and returns its new index.
static int ramp_resort(Node* n, int i) {
    float s[5];
    memcpy(s, n->ramp[i], sizeof s);
    while (i > 0 && n->ramp[i - 1][0] > s[0]) {
        memcpy(n->ramp[i], n->ramp[i - 1], sizeof s);
        i--;
    }
    while (i + 1 < n->ramp_count && n->ramp[i + 1][0] < s[0]) {
        memcpy(n->ramp[i], n->ramp[i + 1], sizeof s);
        i++;
    }
    memcpy(n->ramp[i], s, sizeof s);
    return i;
}

int node_ramp_add(Node* n, float pos) {
    if (n->ramp_count >= RAMP_MAX_STOPS) return -1;
    pos = ramp_sat(pos);
    float c[4];
    node_ramp_eval(n, pos, c); // the new stop doesn't change the ramp (BKE_colorband_element_add)
    float* s = n->ramp[n->ramp_count];
    s[0] = pos;
    memcpy(&s[1], c, sizeof c);
    int i = ramp_resort(n, n->ramp_count++);
    n->prop[NODE_RAMP_ACTIVE] = i;
    return i;
}

int node_ramp_add_button(Node* n) {
    // Blender's "+": halfway between the active stop and the one before it (after it for the first), else 0.5.
    float pos = 0.5f;
    int cur = node_ramp_active(n);
    if (n->ramp_count > 1) {
        int other = cur > 0 ? cur - 1 : cur + 1;
        pos = 0.5f * (n->ramp[cur][0] + n->ramp[other][0]);
    }
    return node_ramp_add(n, pos);
}

bool node_ramp_remove(Node* n, int index) {
    if (n->ramp_count <= 1 || index < 0 || index >= n->ramp_count) return false;
    for (int k = index; k + 1 < n->ramp_count; k++) memcpy(n->ramp[k], n->ramp[k + 1], sizeof n->ramp[k]);
    n->ramp_count--;
    int a = n->prop[NODE_RAMP_ACTIVE];
    if (a >= index && a > 0) a--; // BKE_colorband_element_remove: the stop before becomes active
    n->prop[NODE_RAMP_ACTIVE] = a < n->ramp_count ? a : n->ramp_count - 1;
    return true;
}

int node_ramp_move(Node* n, int i, float pos) {
    if (i < 0 || i >= n->ramp_count) return i;
    n->ramp[i][0] = ramp_sat(pos);
    i = ramp_resort(n, i);
    n->prop[NODE_RAMP_ACTIVE] = i;
    return i;
}

void node_ramp_flip(Node* n) {
    int c = n->ramp_count;
    for (int k = 0; k < c / 2; k++) {
        float tmp[5];
        memcpy(tmp, n->ramp[k], sizeof tmp);
        memcpy(n->ramp[k], n->ramp[c - 1 - k], sizeof tmp);
        memcpy(n->ramp[c - 1 - k], tmp, sizeof tmp);
    }
    for (int k = 0; k < c; k++) n->ramp[k][0] = 1.0f - n->ramp[k][0];
    n->prop[NODE_RAMP_ACTIVE] = c - 1 - node_ramp_active(n);
}

void node_ramp_distribute(Node* n, bool evenly) {
    int c = n->ramp_count;
    if (c < 2) return;
    float gap = evenly ? 1.0f / (float)(c - 1) : 1.0f / (float)c;
    for (int k = 0; k < c; k++) n->ramp[k][0] = (float)k * gap;
}

void node_ramp_reset(Node* n) {
    Node d;
    node_init(&d, NODE_COLOR_RAMP);
    n->ramp_count = d.ramp_count;
    memcpy(n->ramp, d.ramp, sizeof n->ramp);
    n->prop[NODE_RAMP_ACTIVE] = 0;
}

void* nodetree_pack(const NodeTree* t) {
    size_t head = offsetof(NodeTree, nodes), nodes = sizeof(Node) * (size_t)t->node_count;
    size_t links = sizeof(NodeLink) * (size_t)t->link_count, tail = sizeof *t - offsetof(NodeTree, active);
    uint8_t* p = malloc(head + nodes + links + tail);
    if (!p) return NULL;
    memcpy(p, t, head);
    memcpy(p + head, t->nodes, nodes);
    memcpy(p + head + nodes, t->links, links);
    memcpy(p + head + nodes + links, &t->active, tail);
    return p;
}

void nodetree_unpack(const void* packed, NodeTree* t) {
    const uint8_t* p = packed;
    size_t head = offsetof(NodeTree, nodes), tail = sizeof *t - offsetof(NodeTree, active);
    nodetree_init(t);
    memcpy(t, p, head);
    size_t nodes = sizeof(Node) * (size_t)t->node_count, links = sizeof(NodeLink) * (size_t)t->link_count;
    memcpy(t->nodes, p + head, nodes);
    memcpy(t->links, p + head + nodes, links);
    memcpy(&t->active, p + head + nodes + links, tail);
}

void node_init(Node* n, int type) {
    const NodeDef* d = node_def(type);
    if (d) node_set_defaults(n, d);
    else memset(n, 0, sizeof *n);
}

float node_curve_eval_channel(const Node* n, int c, float x) {
    static __declspec(thread) CurveTable t;
    if (!curve_table(n, c, &t)) return x;
    return curve_table_eval(&t, x);
}
