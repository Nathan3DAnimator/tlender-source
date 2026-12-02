// Ready-made materials (material_presets.h).
#include "material_presets.h"

#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "material_layers.h"
#include "particles.h"
#include "scene.h"

static const char* const NAMES[MATPRESET_COUNT] = {
    N_("Água realista"),       N_("Água estilizada"), N_("Gota de chuva"),   N_("Faísca"),
    N_("Cabelo castanho"),     N_("Cabelo loiro"),    N_("Cabelo ruivo"),    N_("Pelo de animal"),
    N_("Cabelo anime (toon)"), N_("Cabelo pintado (estilizado)"),
    N_("Espuma"),              N_("Água com espuma"),
    N_("Oceano"),              N_("Lago calmo"),      N_("Água toon"),       N_("Algodão"),
    N_("Jeans"),               N_("Seda"),            N_("Veludo"),          N_("Lã"),
    N_("Terra"),               N_("Lama"),            N_("Areia"),           N_("Neve"),
    N_("Gelo"),                N_("Rocha"),           N_("Lava"),            N_("Casca de árvore"),
    N_("Folha"),               N_("Parede de tijolos"), N_("Calçada de pedras"), N_("Superfície molhada"),
    N_("Asfalto na chuva"), N_("Telhado de fibrocimento"), N_("Concreto na chuva"), N_("Piso de pedra na chuva"),
    N_("Vidro com gotas de chuva"), N_("Parede com gotas de chuva"),
    N_("Plástico"), N_("Plástico fosco"), N_("Borracha"), N_("Cerâmica"), N_("Pintura automotiva"), N_("Madeira"),
    N_("Mármore"), N_("Concreto"), N_("Neon"), N_("Argila"),
    N_("Ouro"), N_("Prata"), N_("Cobre"), N_("Alumínio"), N_("Cromado"), N_("Aço escovado"), N_("Ferro enferrujado"),
    N_("Vidro"), N_("Vidro fosco"), N_("Vidro colorido"), N_("Diamante"),
    N_("Pele clara"), N_("Pele escura"), N_("Cera"), N_("Jade"),
    N_("Toon"), N_("Toon com contorno"), N_("Holograma"),
};
static const char* const TIPS[MATPRESET_COUNT] = {
    N_("Vidro com o IOR da água (1,333), absorção de volume que tinge a profundidade e ondas em relevo"),
    N_("Faixas de cor pelo ângulo da vista, uma faixa de brilho de Fresnel e espuma de Voronoi"),
    N_("Vidro de água para partículas Esfera; as sombras atravessam a gota (sem gotas escuras)"),
    N_("Emissão de corpo negro que esfria e se apaga com a idade da partícula (Informações da partícula)"),
    N_("BSDF Hair Principled (Chiang) com melanina castanha"),
    N_("BSDF Hair Principled (Chiang) com pouca melanina"),
    N_("BSDF Hair Principled (Chiang) com melanina avermelhada"),
    N_("BSDF Hair Principled (Huang) com fibra elíptica, para pelos curtos"),
    N_("BSDF Hair Toon: duas faixas, brilho em anel deslocado e borda"),
    N_("BSDF Hair Toon: três faixas suaves e borda forte, com cores de pintura"),
    N_("Espuma do whitewater: branca, fosca e com um pouco de luz passando por dentro"),
    N_("Água realista que vira espuma onde o líquido tem o atributo foam (whitewater perto da superfície, ou a espuma do oceano)"),
    N_("Node Água: ondas de oceano agitadas, espuma nas cristas e absorção pela saída Volume"),
    N_("Node Água: ondas baixas e marolas, água transparente esverdeada"),
    N_("Node Água estilizada: faixas de cor, espuma em células e brilho"),
    N_("Node Tecido (algodão): trama em tela, fosco e com penugem"),
    N_("Node Tecido (jeans): sarja azul com a trama branca"),
    N_("Node Tecido (seda): cetim liso, anisotrópico e brilhante"),
    N_("Node Tecido (veludo): aveludado forte na cor do tecido"),
    N_("Node Tecido (lã): trama em cesta, fibras grossas e penugem"),
    N_("Node Terra: duas cores, pedrinhas espalhadas e umidade"),
    N_("Node Lama: molhada, poças brilhantes e rachaduras ao secar"),
    N_("Node Areia: grãos com cintilação e ondulações do vento"),
    N_("Node Neve: subsuperfície, relevo suave e cintilação"),
    N_("Node Gelo: transmissão clara, geada e rachaduras finas"),
    N_("Node Rocha: duas cores, estratos e rachaduras"),
    N_("Node Lava: crosta escura sobre rachaduras incandescentes (corpo negro)"),
    N_("Node Casca de árvore: fibras e rachaduras ao longo do tronco"),
    N_("Node Folha: nervuras pelo mapa UV, translúcida dos dois lados"),
    N_("Textura de tijolos do Blender na cor e no relevo"),
    N_("Textura de pedras: calçada arredondada com argamassa"),
    N_("Node Molhado sobre tijolos: mais escuros, lisos e com uma camada de água"),
    N_("Asfalto com pedrisco que a chuva molha: escurece, brilha, junta poças com ondulações"),
    N_("Telha ondulada de fibrocimento (brasilit) com manchas: a água escorre pelas calhas e pinga nas pontas"),
    N_("Concreto com manchas que a chuva molha, com poças nas partes baixas"),
    N_("Lajotas de pedra com rejunte: molhadas, poças e água escorrendo"),
    N_("Vidro de janela com gotas que ficam e gotas que escorrem com rastro (node Gotas escorrendo na normal do vidro)"),
    N_("Reboco com gotas escorrendo: mais escuro e brilhante onde há água (node Gotas escorrendo no revestimento)"),
    N_("Plástico brilhante vermelho: dielétrico liso (troque a cor base)"),
    N_("Plástico branco fosco, de brinquedo ou de eletrodoméstico"),
    N_("Borracha preta: muito áspera, quase sem reflexo"),
    N_("Cerâmica esmaltada: branca com um verniz por cima"),
    N_("Pintura de carro: base metálica azul sob um verniz liso"),
    N_("Madeira pelos anéis (Textura de ondas): veios, cor e relevo"),
    N_("Mármore branco com veios cinzentos e verniz leve"),
    N_("Concreto cinza com manchas de ruído e relevo"),
    N_("Tubo de neon: emissão forte rosa (o objeto ilumina a cena)"),
    N_("Argila cinza-quente fosca: para ver a forma (escultura, lookdev)"),
    N_("Ouro polido: metal com a cor do ouro"),
    N_("Prata polida"),
    N_("Cobre polido, avermelhado"),
    N_("Alumínio fosco"),
    N_("Cromado: espelho quase perfeito"),
    N_("Aço escovado: reflexo esticado pela anisotropia"),
    N_("Duas camadas: ferro por baixo e ferrugem por cima em manchas de ruído (painel Camadas)"),
    N_("Vidro claro: transmissão total, IOR 1,45"),
    N_("Vidro jateado: transmissão com rugosidade (desfoca o que está atrás)"),
    N_("Vidro verde de garrafa (troque a cor base)"),
    N_("Diamante: IOR 2,42, muito brilho por dentro"),
    N_("Pele clara com subsuperfície (luz passando pelas orelhas e dedos)"),
    N_("Pele escura com subsuperfície"),
    N_("Cera de vela: subsuperfície funda, amarelada"),
    N_("Jade: pedra verde translúcida com verniz"),
    N_("Faixas de cor chapadas pelo ângulo da vista (não depende das luzes)"),
    N_("Toon com uma borda clara nas silhuetas"),
    N_("Holograma: bordas que brilham, linhas de varredura e o meio transparente"),
};

const char* material_preset_name(int p) { return p >= 0 && p < MATPRESET_COUNT ? NAMES[p] : ""; }
const char* material_preset_tip(int p) { return p >= 0 && p < MATPRESET_COUNT ? TIPS[p] : ""; }
bool material_preset_is_hair(int p) { return p >= MATPRESET_HAIR_BROWN && p <= MATPRESET_HAIR_PAINTED; }

int material_preset_category(int p) {
    if (material_preset_is_hair(p)) return 1;
    if (p >= MATPRESET_OCEAN && p <= MATPRESET_WATER_TOON_NODE) return 2;
    if (p == MATPRESET_FOAM || p == MATPRESET_WATER_FOAM) return 2;
    if (p >= MATPRESET_COTTON && p <= MATPRESET_WOOL) return 3;
    if (p >= MATPRESET_SOIL && p <= MATPRESET_LAVA) return 4;
    if (p >= MATPRESET_BARK && p <= MATPRESET_RAIN_WALL) return 5;
    if (p >= MATPRESET_PLASTIC && p <= MATPRESET_CLAY) return 6;
    if (p >= MATPRESET_GOLD && p <= MATPRESET_RUSTY_IRON) return 7;
    if (p >= MATPRESET_GLASS && p <= MATPRESET_DIAMOND) return 8;
    if (p >= MATPRESET_SKIN_LIGHT && p <= MATPRESET_JADE) return 9;
    if (p >= MATPRESET_TOON && p <= MATPRESET_HOLOGRAM) return 10;
    return 0;
}

const char* material_preset_category_name(int c) {
    static const char* const N[MATPRESET_CATEGORIES] = { N_("Efeitos"), N_("Hair"), N_("Líquidos"), N_("Tecidos"),
                                                         N_("Terreno"), N_("Natureza e construção"), N_("Básicos"),
                                                         N_("Metais"), N_("Vidros"), N_("Pele e orgânicos"),
                                                         N_("Estilizados") };
    return c >= 0 && c < MATPRESET_CATEGORIES ? N[c] : "";
}

int material_preset_category_at(int pos) {
    static const int ORDER[MATPRESET_CATEGORIES] = { 6, 7, 8, 9, 10, 3, 2, 4, 5, 1, 0 };
    return pos >= 0 && pos < MATPRESET_CATEGORIES ? ORDER[pos] : 0;
}

const char* material_preset_tags(int p) {
    switch (p) {
    case MATPRESET_PLASTIC: case MATPRESET_PLASTIC_MATTE: return N_("plástico brinquedo dielétrico");
    case MATPRESET_CAR_PAINT: return N_("carro verniz metálico");
    case MATPRESET_GOLD: case MATPRESET_SILVER: case MATPRESET_COPPER: return N_("metal joia polido");
    case MATPRESET_ALUMINUM: case MATPRESET_CHROME: case MATPRESET_BRUSHED_STEEL: return N_("metal espelho");
    case MATPRESET_RUSTY_IRON: return N_("metal ferrugem camadas sujo velho");
    case MATPRESET_GLASS: case MATPRESET_FROSTED_GLASS: case MATPRESET_TINTED_GLASS: case MATPRESET_DIAMOND:
        return N_("transparente refração janela");
    case MATPRESET_SKIN_LIGHT: case MATPRESET_SKIN_DARK: return N_("pele personagem subsuperfície humano");
    case MATPRESET_WAX: case MATPRESET_JADE: return N_("subsuperfície translúcido");
    case MATPRESET_TOON: case MATPRESET_TOON_RIM: return N_("anime cartoon estilizado desenho");
    case MATPRESET_HOLOGRAM: return N_("ficção científica brilho transparente");
    case MATPRESET_NEON: return N_("luz emissão brilho");
    default: return "";
    }
}

static int add(NodeTree* t, int type, float x, float y) { return nodetree_add_node(t, type, x, y); }
static int concrete_or_wave(int preset) { return preset == MATPRESET_CONCRETE ? NODE_TEX_NOISE : NODE_TEX_WAVE; }
static void set3(NodeTree* t, int n, int in, float a, float b, float c) {
    t->nodes[n].in[in][0] = a;
    t->nodes[n].in[in][1] = b;
    t->nodes[n].in[in][2] = c;
}
static void set1(NodeTree* t, int n, int in, float v) { t->nodes[n].in[in][0] = v; }
static void ramp(NodeTree* t, int n, int interp, int count, const float (*stops)[5]) {
    Node* nd = &t->nodes[n];
    nd->prop[0] = interp;
    nd->ramp_count = count;
    for (int i = 0; i < count; i++) memcpy(nd->ramp[i], stops[i], sizeof nd->ramp[i]);
}
static void link(NodeTree* t, int a, int as, int b, int bs) { nodetree_link(t, a, as, b, bs); }

// A dry material through the rain'"'"'s Wet Surface (rain.h) into a Principled BSDF: color, roughness and normal made wet, the
// water coat and the puddles'"'"' ripples as the coat
static void build_rain_surface(NodeTree* t, int preset) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 980, 0);
    int coord = add(t, NODE_TEX_COORD, -720, 0);
    int p = add(t, NODE_BSDF_PRINCIPLED, 720, 0);
    int wet = add(t, NODE_WET_SURFACE, 420, 0);
    int bump = add(t, NODE_BUMP, 160, -260);
    set1(t, bump, 0, 0.5f);
    set1(t, bump, 1, 0.01f);
    int col = add(t, NODE_COLOR_RAMP, 160, 40);
    int tex = add(t, NODE_TEX_NOISE, -420, 0);
    set1(t, tex, 1, 6.0f);
    set1(t, tex, 2, 8.0f);
    link(t, coord, 3, tex, 0);
    float rough = 0.7f, poro = 0.6f;
    if (preset == MATPRESET_RAIN_ASPHALT) {
        static const float R[3][5] = { { 0.3f, 0.035f, 0.035f, 0.037f, 1 }, { 0.6f, 0.07f, 0.068f, 0.065f, 1 }, { 0.8f, 0.14f, 0.13f, 0.12f, 1 } };
        ramp(t, col, RAMP_LINEAR, 3, R);
        set1(t, tex, 1, 40.0f);
        rough = 0.85f, poro = 0.7f;
        link(t, tex, 0, col, 0);
        link(t, tex, 0, bump, 2);
    } else if (preset == MATPRESET_RAIN_ROOF) {
        // corrugated sheet: the waves along X in the bump (model the corrugation in the mesh for the water to run in it)
        int wave = add(t, NODE_TEX_WAVE, -180, -300);
        t->nodes[wave].prop[1] = 0; // along X
        set1(t, wave, 1, 5.5f);
        set1(t, wave, 2, 0.0f);
        link(t, coord, 3, wave, 0);
        link(t, wave, 1, bump, 2);
        set1(t, bump, 0, 0.8f);
        set1(t, bump, 1, 0.03f);
        static const float R[3][5] = { { 0.25f, 0.30f, 0.30f, 0.28f, 1 }, { 0.55f, 0.52f, 0.52f, 0.50f, 1 }, { 0.85f, 0.42f, 0.44f, 0.36f, 1 } };
        ramp(t, col, RAMP_LINEAR, 3, R);
        set1(t, tex, 1, 3.0f);
        rough = 0.75f, poro = 0.5f;
        link(t, tex, 0, col, 0);
    } else if (preset == MATPRESET_RAIN_CONCRETE) {
        static const float R[2][5] = { { 0.3f, 0.33f, 0.32f, 0.30f, 1 }, { 0.75f, 0.55f, 0.54f, 0.51f, 1 } };
        ramp(t, col, RAMP_LINEAR, 2, R);
        set1(t, tex, 1, 4.0f);
        rough = 0.8f, poro = 0.65f;
        link(t, tex, 0, col, 0);
        link(t, tex, 0, bump, 2);
        set1(t, bump, 0, 0.2f);
    } else { // pavers
        int st = add(t, NODE_TEX_STONES, -180, -120);
        set1(t, st, 1, 3.0f);
        set1(t, st, 2, 0.05f);
        set1(t, st, 3, 0.25f);
        link(t, coord, 3, st, 0);
        static const float R[2][5] = { { 0.0f, 0.30f, 0.27f, 0.24f, 1 }, { 1.0f, 0.52f, 0.48f, 0.42f, 1 } };
        ramp(t, col, RAMP_LINEAR, 2, R);
        link(t, st, 2, col, 0);
        link(t, st, 1, bump, 2);
        set1(t, bump, 0, 0.6f);
        set1(t, bump, 1, 0.02f);
        rough = 0.65f, poro = 0.55f;
    }
    set1(t, wet, 1, rough);
    set1(t, wet, 3, poro);
    link(t, col, 0, wet, 0);
    link(t, bump, 0, wet, 2);
    link(t, wet, 0, p, 0);  // Base Color
    link(t, wet, 1, p, 2);  // Roughness
    link(t, wet, 2, p, 5);  // Normal
    link(t, wet, 3, p, 18); // Coat Weight
    link(t, wet, 4, p, 19); // Coat Roughness
    link(t, wet, 5, p, 22); // Coat Normal
    set1(t, p, 20, 1.333f); // Coat IOR: water
    link(t, p, 0, out, 0);
}

// Glass with water's IOR over a blue-green absorption, its normal from two noises (waves and ripples) through a Bump
// S16: the foam: a white rough surface with a little subsurface (light goes into the bubbles and comes out soft)
static int foam_bsdf(NodeTree* t, float x, float y) {
    int p = add(t, NODE_BSDF_PRINCIPLED, x, y);
    set3(t, p, 0, 0.92f, 0.94f, 0.95f);
    set1(t, p, 2, 0.6f);
    set1(t, p, 7, 0.5f);           // Subsurface Weight
    set3(t, p, 8, 1.0f, 1.0f, 1.0f);
    set1(t, p, 9, 0.02f);          // Subsurface Scale (m)
    return p;
}

static void build_foam(NodeTree* t) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 360, 0);
    link(t, foam_bsdf(t, 40, 0), 0, out, 0);
}

static void build_water_core(NodeTree* t, bool foam);
static void build_water(NodeTree* t) { build_water_core(t, false); }

// The water mixed with the foam by the surface's "foam" attribute (liquid.c writes it per vertex, the ocean too):
// a little foam reads as streaks, 0.6 and up is white
static void build_water_core(NodeTree* t, bool foam) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 760, 0);
    int glass = add(t, NODE_BSDF_GLASS, 500, -40);
    set3(t, glass, 0, 1.0f, 1.0f, 1.0f);
    set1(t, glass, 1, 0.02f);
    set1(t, glass, 2, 1.333f);
    int absorb = add(t, NODE_VOLUME_ABSORPTION, 500, 220);
    set3(t, absorb, 0, 0.55f, 0.85f, 0.88f);
    set1(t, absorb, 1, 0.6f);
    int coord = add(t, NODE_TEX_COORD, -460, 0);
    int waves = add(t, NODE_TEX_WAVE, -220, -120);
    set1(t, waves, 1, 2.0f);  // scale
    set1(t, waves, 2, 4.0f);  // distortion
    set1(t, waves, 3, 3.0f);  // detail
    int ripples = add(t, NODE_TEX_NOISE, -220, 140);
    set1(t, ripples, 2, 12.0f); // scale
    set1(t, ripples, 3, 6.0f);  // detail
    set1(t, ripples, 4, 0.55f); // roughness
    int mixh = add(t, NODE_MATH, 20, 0);
    t->nodes[mixh].prop[0] = MATH_MULTIPLY_ADD; // waves * 0.7 + ripples
    set1(t, mixh, 1, 0.7f);
    int bump = add(t, NODE_BUMP, 250, 40);
    set1(t, bump, 0, 0.25f);
    set1(t, bump, 1, 0.05f);
    link(t, coord, 3, waves, 0);
    link(t, coord, 3, ripples, 0);
    link(t, waves, 1, mixh, 0);
    link(t, ripples, 0, mixh, 2);
    link(t, mixh, 0, bump, 2);
    link(t, bump, 0, glass, 3);
    link(t, absorb, 0, out, 1);
    if (!foam) {
        link(t, glass, 0, out, 0);
        return;
    }
    int attr = add(t, NODE_ATTRIBUTE, 20, 360);
    snprintf(t->nodes[attr].image, sizeof t->nodes[attr].image, "%s", "foam");
    int range = add(t, NODE_MAP_RANGE, 250, 360);
    set1(t, range, 1, 0.05f);
    set1(t, range, 2, 0.6f);
    int fb = foam_bsdf(t, 250, -320);
    link(t, bump, 0, fb, 5);
    int mix = add(t, NODE_MIX_SHADER, 620, 0);
    link(t, attr, 2, range, 0);
    link(t, range, 0, mix, 0);
    link(t, glass, 0, mix, 1);
    link(t, fb, 0, mix, 2);
    link(t, mix, 0, out, 0);
}

// Toon water: deep and shallow colors by the view angle (constant ramp), Voronoi foam on top, a crisp fresnel highlight
static void build_water_toon(NodeTree* t) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 980, 0);
    int lw = add(t, NODE_LAYER_WEIGHT, -460, -160);
    set1(t, lw, 0, 0.35f);
    int bands = add(t, NODE_COLOR_RAMP, -220, -160);
    static const float BAND[3][5] = { { 0.0f, 0.02f, 0.18f, 0.42f, 1 }, { 0.45f, 0.05f, 0.42f, 0.66f, 1 }, { 0.8f, 0.30f, 0.78f, 0.85f, 1 } };
    ramp(t, bands, RAMP_CONSTANT, 3, BAND);
    int coord = add(t, NODE_TEX_COORD, -700, 160);
    int warp = add(t, NODE_TEX_NOISE, -460, 200);
    set1(t, warp, 2, 3.0f);
    set1(t, warp, 8, 0.6f); // distortion
    int vor = add(t, NODE_TEX_VORONOI, -220, 160);
    t->nodes[vor].prop[0] = VORONOI_F1;
    set1(t, vor, 1, 7.0f);
    int foam = add(t, NODE_COLOR_RAMP, 20, 160);
    static const float FOAM[2][5] = { { 0.0f, 1, 1, 1, 1 }, { 0.12f, 0, 0, 0, 1 } };
    ramp(t, foam, RAMP_CONSTANT, 2, FOAM);
    int mix = add(t, NODE_MIX, 260, -40);
    t->nodes[mix].prop[0] = MIX_DATA_COLOR;
    set3(t, mix, 6, 0.95f, 0.98f, 1.0f); // B: the foam's white
    int emit = add(t, NODE_EMISSION, 500, -40);
    set1(t, emit, 1, 1.0f);
    int fres = add(t, NODE_FRESNEL, 260, 220);
    set1(t, fres, 0, 1.333f);
    int hl = add(t, NODE_COLOR_RAMP, 500, 220);
    static const float HL[2][5] = { { 0.0f, 0, 0, 0, 1 }, { 0.32f, 1, 1, 1, 1 } };
    ramp(t, hl, RAMP_CONSTANT, 2, HL);
    int gloss = add(t, NODE_BSDF_GLOSSY, 500, 60);
    set3(t, gloss, 0, 1.0f, 1.0f, 1.0f);
    set1(t, gloss, 1, 0.08f);
    int mshader = add(t, NODE_MIX_SHADER, 760, 0);
    link(t, lw, 1, bands, 0);
    link(t, coord, 3, warp, 0);
    link(t, warp, 1, vor, 0);
    link(t, vor, 0, foam, 0);
    link(t, foam, 0, mix, 0);
    link(t, bands, 0, mix, 5);
    link(t, mix, 2, emit, 0);
    link(t, fres, 0, hl, 0);
    link(t, hl, 0, mshader, 0);
    link(t, emit, 0, mshader, 1);
    link(t, gloss, 0, mshader, 2);
    link(t, mshader, 0, out, 0);
}

// A raindrop: smooth water glass, and shadow rays see it as transparent (a drop casts no dark shadow)
static void build_raindrop(NodeTree* t) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 520, 0);
    int glass = add(t, NODE_BSDF_GLASS, 40, -60);
    set3(t, glass, 0, 0.97f, 0.99f, 1.0f);
    set1(t, glass, 1, 0.0f);
    set1(t, glass, 2, 1.333f);
    int clear = add(t, NODE_BSDF_TRANSPARENT, 40, 120);
    int lp = add(t, NODE_LIGHT_PATH, -240, -40);
    int mix = add(t, NODE_MIX_SHADER, 300, 0);
    link(t, lp, 1, mix, 0); // Is Shadow Ray
    link(t, glass, 0, mix, 1);
    link(t, clear, 0, mix, 2);
    link(t, mix, 0, out, 0);
}

// A spark: the age as a fraction of the life drives a blackbody from 5500 K down to 1000 K, the strength from 30 down to
// 1, and over the last 30 % of its life it fades to transparent
static void build_spark(NodeTree* t) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 980, 0);
    int info = add(t, NODE_PARTICLE_INFO, -520, 0);
    int frac = add(t, NODE_MATH, -280, 0);
    t->nodes[frac].prop[0] = MATH_DIVIDE;
    t->nodes[frac].prop[1] = 1; // clamped
    int temp = add(t, NODE_MAP_RANGE, -40, -160);
    set1(t, temp, 3, 5500.0f);
    set1(t, temp, 4, 1000.0f);
    int bb = add(t, NODE_BLACKBODY, 200, -160);
    int strength = add(t, NODE_MAP_RANGE, -40, 60);
    set1(t, strength, 3, 30.0f);
    set1(t, strength, 4, 1.0f);
    int fade = add(t, NODE_MAP_RANGE, -40, 280);
    set1(t, fade, 1, 0.7f);
    set1(t, fade, 2, 1.0f);
    int emit = add(t, NODE_EMISSION, 440, -60);
    int clear = add(t, NODE_BSDF_TRANSPARENT, 440, 140);
    int mix = add(t, NODE_MIX_SHADER, 720, 0);
    link(t, info, 2, frac, 0); // Age
    link(t, info, 3, frac, 1); // Lifetime
    link(t, frac, 0, temp, 0);
    link(t, frac, 0, strength, 0);
    link(t, frac, 0, fade, 0);
    link(t, temp, 0, bb, 0);
    link(t, bb, 0, emit, 0);
    link(t, strength, 0, emit, 1);
    link(t, fade, 0, mix, 0);
    link(t, emit, 0, mix, 1);
    link(t, clear, 0, mix, 2);
    link(t, mix, 0, out, 0);
}

static void build_hair(NodeTree* t, int preset) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 360, 0);
    if (preset == MATPRESET_HAIR_ANIME || preset == MATPRESET_HAIR_PAINTED) {
        int toon = add(t, NODE_BSDF_HAIR_TOON, 40, 0);
        if (preset == MATPRESET_HAIR_PAINTED) { // painted (Arcane-like): warm darks, soft bands, a strong rim
            set3(t, toon, 0, 0.16f, 0.06f, 0.05f);
            set3(t, toon, 1, 0.62f, 0.30f, 0.16f);
            set1(t, toon, 2, 0.7f);
            set1(t, toon, 3, 3.0f);
            set1(t, toon, 4, 0.45f);
            set3(t, toon, 7, 1.0f, 0.78f, 0.55f);
            set1(t, toon, 9, 0.12f);
            set3(t, toon, 10, 0.75f, 0.45f, 0.30f);
            set1(t, toon, 12, 0.3f);
            set3(t, toon, 13, 1.0f, 0.62f, 0.42f);
            set1(t, toon, 14, 0.8f);
            set1(t, toon, 15, 0.35f);
        }
        link(t, toon, 0, out, 0);
        return;
    }
    int ph = add(t, NODE_BSDF_HAIR_PRINCIPLED, 40, 0);
    Node* n = &t->nodes[ph];
    n->prop[1] = HAIR_PARAM_MELANIN;
    switch (preset) {
    case MATPRESET_HAIR_BROWN: n->in[1][0] = 0.8f, n->in[2][0] = 0.4f; break;
    case MATPRESET_HAIR_BLOND: n->in[1][0] = 0.25f, n->in[2][0] = 0.35f, n->in[6][0] = 0.25f; break;
    case MATPRESET_HAIR_RED: n->in[1][0] = 0.55f, n->in[2][0] = 1.0f; break;
    case MATPRESET_FUR: // Huang: elliptical, rougher, a little random color per strand
        n->prop[0] = HAIR_MODEL_HUANG;
        n->in[1][0] = 0.6f, n->in[2][0] = 0.5f, n->in[5][0] = 0.85f, n->in[6][0] = 0.4f, n->in[11][0] = 0.15f;
        break;
    default: break;
    }
    n->in[11][0] = preset == MATPRESET_FUR ? 0.15f : 0.1f; // Random Color
    n->in[12][0] = 0.1f;                                    // Random Roughness
    link(t, ph, 0, out, 0);
}

// One simulation shader node into the output (water: its Volume output too); returns the node
static int build_sim_shader(NodeTree* t, int type) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 360, 0);
    int n = add(t, type, 40, 0);
    link(t, n, 0, out, 0);
    if (type == NODE_SIM_WATER) link(t, n, 1, out, 1);
    return n;
}

// The Rain Drops node (rain.h): on window glass its normal into the Glass BSDF (seen through the drops); on a wall a
// darker, glossier plaster where the water is, the drops' normal on the coat
static void build_rain_drops(NodeTree* t, int preset) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 760, 0);
    int drops = add(t, NODE_TEX_RAIN_DROPS, -60, 0);
    if (preset == MATPRESET_RAIN_GLASS) {
        int glass = add(t, NODE_BSDF_GLASS, 380, 0);
        set1(t, glass, 1, 0.0f);
        set1(t, glass, 2, 1.52f);
        link(t, drops, 4, glass, 3); // Normal
        link(t, glass, 0, out, 0);
        return;
    }
    set1(t, drops, 1, 0.012f);
    set1(t, drops, 2, 0.35f);
    set1(t, drops, 3, 0.6f);
    int p = add(t, NODE_BSDF_PRINCIPLED, 480, 0);
    int col = add(t, NODE_COLOR_RAMP, 200, 160);
    static const float C[2][5] = { { 0.0f, 0.62f, 0.58f, 0.52f, 1 }, { 1.0f, 0.36f, 0.33f, 0.29f, 1 } };
    ramp(t, col, RAMP_LINEAR, 2, C);
    int rough = add(t, NODE_MAP_RANGE, 200, -80);
    set1(t, rough, 3, 0.75f);
    set1(t, rough, 4, 0.12f);
    link(t, drops, 3, col, 0);   // Wetness
    link(t, drops, 3, rough, 0);
    link(t, col, 0, p, 0);       // Base Color
    link(t, rough, 0, p, 2);     // Roughness
    link(t, drops, 3, p, 18);    // Coat Weight
    link(t, drops, 4, p, 22);    // Coat Normal
    link(t, p, 0, out, 0);
}

static void build_sim(NodeTree* t, int preset) {
    int n;
    switch (preset) {
    case MATPRESET_OCEAN:
        n = build_sim_shader(t, NODE_SIM_WATER);
        set3(t, n, 0, 0.35f, 0.72f, 0.78f); // deeper blue-green
        set1(t, n, 1, 0.9f);
        set1(t, n, 6, 0.45f);  // wave height
        set1(t, n, 10, 0.6f);  // foam on the crests
        break;
    case MATPRESET_LAKE:
        n = build_sim_shader(t, NODE_SIM_WATER);
        set3(t, n, 0, 0.62f, 0.82f, 0.7f);
        set1(t, n, 1, 0.4f);
        set1(t, n, 5, 1.0f);   // longer waves
        set1(t, n, 6, 0.12f);
        set1(t, n, 7, 0.7f);   // ripples
        break;
    case MATPRESET_WATER_TOON_NODE: build_sim_shader(t, NODE_SIM_WATER_TOON); break;
    case MATPRESET_COTTON:
    case MATPRESET_DENIM:
    case MATPRESET_SILK:
    case MATPRESET_VELVET:
    case MATPRESET_WOOL: {
        static const float C[5][2][3] = {
            { { 0.72f, 0.70f, 0.64f }, { 0.68f, 0.66f, 0.6f } },  // cotton: off-white
            { { 0.07f, 0.13f, 0.30f }, { 0.78f, 0.76f, 0.70f } }, // denim: indigo warp, white weft
            { { 0.55f, 0.06f, 0.12f }, { 0.50f, 0.05f, 0.10f } }, // silk: crimson
            { { 0.18f, 0.03f, 0.10f }, { 0.16f, 0.03f, 0.09f } }, // velvet: deep wine
            { { 0.55f, 0.45f, 0.32f }, { 0.48f, 0.40f, 0.28f } }, // wool: camel
        };
        int ty = preset - MATPRESET_COTTON;
        n = build_sim_shader(t, NODE_SIM_FABRIC);
        t->nodes[n].prop[0] = ty;
        set3(t, n, 0, C[ty][0][0], C[ty][0][1], C[ty][0][2]);
        set3(t, n, 1, C[ty][1][0], C[ty][1][1], C[ty][1][2]);
        if (preset == MATPRESET_WOOL) set1(t, n, 2, 40.0f), set1(t, n, 4, 0.8f);
        if (preset == MATPRESET_SILK) set1(t, n, 4, 0.2f), set1(t, n, 5, 0.2f);
        break;
    }
    case MATPRESET_SOIL: build_sim_shader(t, NODE_SIM_SOIL); break;
    case MATPRESET_MUD: build_sim_shader(t, NODE_SIM_MUD); break;
    case MATPRESET_SAND: build_sim_shader(t, NODE_SIM_SAND); break;
    case MATPRESET_SNOW: build_sim_shader(t, NODE_SIM_SNOW); break;
    case MATPRESET_ICE: build_sim_shader(t, NODE_SIM_ICE); break;
    case MATPRESET_ROCK: build_sim_shader(t, NODE_SIM_ROCK); break;
    case MATPRESET_LAVA: build_sim_shader(t, NODE_SIM_LAVA); break;
    case MATPRESET_BARK: build_sim_shader(t, NODE_SIM_BARK); break;
    case MATPRESET_LEAF: build_sim_shader(t, NODE_SIM_LEAF); break;
    case MATPRESET_BRICK_WALL:
    case MATPRESET_WET_SURFACE: { // Brick Texture -> color and bump of a Principled BSDF (wet: through Wetness)
        int out = add(t, NODE_OUTPUT_MATERIAL, 760, 0);
        int coord = add(t, NODE_TEX_COORD, -480, 0);
        int brick = add(t, NODE_TEX_BRICK, -240, 0);
        set3(t, brick, 1, 0.55f, 0.20f, 0.12f);
        set3(t, brick, 2, 0.38f, 0.13f, 0.08f);
        set3(t, brick, 3, 0.55f, 0.53f, 0.50f);
        set1(t, brick, 4, 4.0f);
        set1(t, brick, 7, 0.15f); // bias
        int bump = add(t, NODE_BUMP, 260, 200);
        set1(t, bump, 0, 0.6f);
        set1(t, bump, 1, 0.02f);
        t->nodes[bump].prop[0] = 1; // mortar (fac 1) lower
        int p = add(t, NODE_BSDF_PRINCIPLED, 500, 0);
        set1(t, p, 2, 0.8f);
        link(t, coord, 3, brick, 0);
        link(t, brick, 1, bump, 2);
        link(t, bump, 0, p, 5);
        if (preset == MATPRESET_WET_SURFACE) {
            int wet = add(t, NODE_SIM_WETNESS, 140, -80);
            set1(t, wet, 1, 0.8f);
            set1(t, wet, 2, 0.8f);
            set1(t, wet, 3, 0.6f);
            link(t, brick, 0, wet, 0);
            link(t, wet, 0, p, 0);
            link(t, wet, 1, p, 2);
            link(t, wet, 2, p, 18); // Coat Weight
        } else {
            link(t, brick, 0, p, 0);
        }
        link(t, p, 0, out, 0);
        break;
    }
    case MATPRESET_COBBLESTONE: { // Stones: per-stone gray tone, dark mortar, rounded bump
        int out = add(t, NODE_OUTPUT_MATERIAL, 760, 0);
        int coord = add(t, NODE_TEX_COORD, -480, 0);
        int st = add(t, NODE_TEX_STONES, -240, 0);
        set1(t, st, 1, 6.0f);
        int tone = add(t, NODE_COLOR_RAMP, 20, -120);
        static const float R[2][5] = { { 0.0f, 0.22f, 0.21f, 0.2f, 1 }, { 1.0f, 0.5f, 0.47f, 0.42f, 1 } };
        ramp(t, tone, RAMP_LINEAR, 2, R);
        int mix = add(t, NODE_MIX, 260, -100);
        t->nodes[mix].prop[0] = MIX_DATA_COLOR;
        set3(t, mix, 6, 0.08f, 0.075f, 0.07f); // the mortar
        int bump = add(t, NODE_BUMP, 260, 200);
        set1(t, bump, 0, 0.8f);
        set1(t, bump, 1, 0.05f);
        int p = add(t, NODE_BSDF_PRINCIPLED, 500, 0);
        set1(t, p, 2, 0.75f);
        link(t, coord, 3, st, 0);
        link(t, st, 2, tone, 0);
        link(t, tone, 0, mix, 5);
        link(t, st, 0, mix, 0);
        link(t, mix, 2, p, 0);
        link(t, st, 1, bump, 2);
        link(t, bump, 0, p, 5);
        link(t, p, 0, out, 0);
        break;
    }
    case MATPRESET_RAIN_ASPHALT:
    case MATPRESET_RAIN_ROOF:
    case MATPRESET_RAIN_CONCRETE:
    case MATPRESET_RAIN_PAVERS: build_rain_surface(t, preset); break;
    case MATPRESET_RAIN_GLASS:
    case MATPRESET_RAIN_WALL: build_rain_drops(t, preset); break;
    default: nodetree_default_material(t); break;
    }
}

// --- The everyday looks (the materials wave of 2026-11-14) --------------------------------------------------------

static int pin(const NodeTree* t, int n, const char* name) {
    const NodeDef* d = node_def(t->nodes[n].type);
    for (int i = 0; d && i < d->nin; i++)
        if (!strcmp(d->in[i].name, name)) return i;
    return 0;
}
static void pset(NodeTree* t, int n, const char* name, float a, float b, float c) { set3(t, n, pin(t, n, name), a, b, c); }
static void pval(NodeTree* t, int n, const char* name, float v) { set1(t, n, pin(t, n, name), v); }

// A Principled BSDF on the Surface; its index
static int look_principled(NodeTree* t, float r, float g, float b, float metallic, float rough) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 400, 0);
    int p = add(t, NODE_BSDF_PRINCIPLED, 60, 0);
    pset(t, p, "Base Color", r, g, b);
    pval(t, p, "Metallic", metallic);
    pval(t, p, "Roughness", rough);
    link(t, p, 0, out, 0);
    return p;
}

// Toon: flat bands by the view angle into an Emission (optional rim at the silhouette)
static void build_toon(NodeTree* t, bool rim) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 760, 0);
    int lw = add(t, NODE_LAYER_WEIGHT, -460, 0);
    set1(t, lw, 0, 0.45f);
    int bands = add(t, NODE_COLOR_RAMP, -220, 0);
    static const float B[3][5] = { { 0.0f, 0.95f, 0.55f, 0.45f, 1 }, { 0.5f, 0.75f, 0.33f, 0.3f, 1 }, { 0.82f, 0.42f, 0.16f, 0.2f, 1 } };
    ramp(t, bands, RAMP_CONSTANT, 3, B);
    link(t, lw, 1, bands, 0);
    int color = bands, color_sock = 0;
    if (rim) {
        int fr = add(t, NODE_FRESNEL, -220, 240);
        set1(t, fr, 0, 1.25f);
        int edge = add(t, NODE_COLOR_RAMP, 20, 240);
        static const float E[2][5] = { { 0.0f, 0, 0, 0, 1 }, { 0.55f, 1, 1, 1, 1 } };
        ramp(t, edge, RAMP_CONSTANT, 2, E);
        int mix = add(t, NODE_MIX, 260, 0);
        t->nodes[mix].prop[0] = MIX_DATA_COLOR;
        set3(t, mix, 6, 1.0f, 0.93f, 0.85f); // B: the rim's color
        link(t, fr, 0, edge, 0);
        link(t, edge, 0, mix, 0);
        link(t, bands, 0, mix, 5);
        color = mix, color_sock = 2;
    }
    int emit = add(t, NODE_EMISSION, 500, 0);
    set1(t, emit, 1, 1.0f);
    link(t, color, color_sock, emit, 0);
    link(t, emit, 0, out, 0);
}

static void build_hologram(NodeTree* t) {
    int out = add(t, NODE_OUTPUT_MATERIAL, 900, 0);
    int lw = add(t, NODE_LAYER_WEIGHT, -460, 0);
    set1(t, lw, 0, 0.3f);
    int edge = add(t, NODE_COLOR_RAMP, -220, 0);
    static const float E[2][5] = { { 0.05f, 0.08f, 0.08f, 0.08f, 1 }, { 0.6f, 1, 1, 1, 1 } };
    ramp(t, edge, RAMP_EASE, 2, E);
    int coord = add(t, NODE_TEX_COORD, -700, 260);
    int scan = add(t, NODE_TEX_WAVE, -460, 260);
    t->nodes[scan].prop[1] = 2; // along Z
    set1(t, scan, 1, 40.0f);
    int strength = add(t, NODE_MATH, -220, 260);
    t->nodes[strength].prop[0] = MATH_MULTIPLY_ADD; // scan * 2 + 1.5
    set1(t, strength, 1, 2.0f);
    set1(t, strength, 2, 1.5f);
    int emit = add(t, NODE_EMISSION, 260, 120);
    set3(t, emit, 0, 0.15f, 0.8f, 1.0f);
    int clear = add(t, NODE_BSDF_TRANSPARENT, 260, -80);
    int mix = add(t, NODE_MIX_SHADER, 600, 0);
    link(t, lw, 0, edge, 0);
    link(t, coord, 3, scan, 0);
    link(t, scan, 1, strength, 0);
    link(t, strength, 0, emit, 1);
    link(t, edge, 0, mix, 0);
    link(t, clear, 0, mix, 1);
    link(t, emit, 0, mix, 2);
    link(t, mix, 0, out, 0);
}

static void build_look(NodeTree* t, int preset) {
    int p = -1;
    switch (preset) {
    case MATPRESET_PLASTIC: p = look_principled(t, 0.6f, 0.04f, 0.03f, 0, 0.3f); break;
    case MATPRESET_PLASTIC_MATTE: p = look_principled(t, 0.8f, 0.8f, 0.78f, 0, 0.7f); break;
    case MATPRESET_RUBBER: p = look_principled(t, 0.03f, 0.03f, 0.03f, 0, 0.85f); break;
    case MATPRESET_CERAMIC:
        p = look_principled(t, 0.9f, 0.88f, 0.84f, 0, 0.3f);
        pval(t, p, "Coat Weight", 0.6f);
        break;
    case MATPRESET_CAR_PAINT:
        p = look_principled(t, 0.05f, 0.12f, 0.45f, 0.6f, 0.4f);
        pval(t, p, "Coat Weight", 1.0f);
        pval(t, p, "Coat Roughness", 0.02f);
        break;
    case MATPRESET_CLAY: p = look_principled(t, 0.6f, 0.55f, 0.5f, 0, 0.75f); break;
    case MATPRESET_NEON:
        p = look_principled(t, 0.05f, 0.02f, 0.04f, 0, 0.4f);
        pset(t, p, "Emission Color", 1.0f, 0.2f, 0.6f);
        pval(t, p, "Emission Strength", 8.0f);
        break;
    case MATPRESET_WOOD:
    case MATPRESET_MARBLE:
    case MATPRESET_CONCRETE: {
        bool wood = preset == MATPRESET_WOOD, marble = preset == MATPRESET_MARBLE;
        p = look_principled(t, 0.5f, 0.5f, 0.5f, 0, wood ? 0.45f : marble ? 0.15f : 0.9f);
        if (marble) pval(t, p, "Coat Weight", 0.4f);
        int coord = add(t, NODE_TEX_COORD, -900, 0);
        int tex = add(t, concrete_or_wave(preset), -660, 0);
        int col = add(t, NODE_COLOR_RAMP, -400, 0);
        int bump = add(t, NODE_BUMP, -160, 240);
        set1(t, bump, 0, wood ? 0.15f : marble ? 0.05f : 0.3f);
        link(t, coord, 3, tex, 0);
        if (wood) {
            t->nodes[tex].prop[0] = WAVE_RINGS;
            set1(t, tex, 1, 2.5f); // scale
            set1(t, tex, 2, 7.0f); // distortion
            set1(t, tex, 3, 3.0f); // detail
            static const float R[3][5] = { { 0.2f, 0.45f, 0.26f, 0.12f, 1 }, { 0.55f, 0.3f, 0.15f, 0.06f, 1 }, { 0.9f, 0.55f, 0.34f, 0.17f, 1 } };
            ramp(t, col, RAMP_LINEAR, 3, R);
            link(t, tex, 1, col, 0);
            link(t, tex, 1, bump, 2);
        } else if (marble) {
            set1(t, tex, 1, 1.5f);
            set1(t, tex, 2, 14.0f);
            set1(t, tex, 3, 6.0f);
            set1(t, tex, 4, 1.5f);
            static const float R[4][5] = { { 0.0f, 0.9f, 0.9f, 0.88f, 1 }, { 0.44f, 0.86f, 0.86f, 0.84f, 1 },
                                           { 0.5f, 0.32f, 0.33f, 0.35f, 1 }, { 0.56f, 0.88f, 0.88f, 0.86f, 1 } };
            ramp(t, col, RAMP_LINEAR, 4, R);
            link(t, tex, 1, col, 0);
            link(t, tex, 1, bump, 2);
        } else {
            set1(t, tex, 2, 8.0f);  // scale
            set1(t, tex, 3, 8.0f);  // detail
            static const float R[2][5] = { { 0.3f, 0.3f, 0.3f, 0.29f, 1 }, { 0.75f, 0.58f, 0.57f, 0.55f, 1 } };
            ramp(t, col, RAMP_LINEAR, 2, R);
            link(t, tex, 0, col, 0);
            link(t, tex, 0, bump, 2);
        }
        link(t, col, 0, p, pin(t, p, "Base Color"));
        link(t, bump, 0, p, pin(t, p, "Normal"));
        break;
    }
    case MATPRESET_GOLD: p = look_principled(t, 1.0f, 0.766f, 0.336f, 1, 0.2f); break;
    case MATPRESET_SILVER: p = look_principled(t, 0.972f, 0.96f, 0.915f, 1, 0.15f); break;
    case MATPRESET_COPPER: p = look_principled(t, 0.955f, 0.638f, 0.538f, 1, 0.3f); break;
    case MATPRESET_ALUMINUM: p = look_principled(t, 0.913f, 0.922f, 0.924f, 1, 0.35f); break;
    case MATPRESET_CHROME: p = look_principled(t, 0.55f, 0.556f, 0.554f, 1, 0.02f); break;
    case MATPRESET_BRUSHED_STEEL:
        p = look_principled(t, 0.56f, 0.57f, 0.58f, 1, 0.35f);
        pval(t, p, "Anisotropic", 0.7f);
        break;
    case MATPRESET_RUSTY_IRON: {
        p = look_principled(t, 0.53f, 0.51f, 0.49f, 1, 0.45f);
        snprintf(t->nodes[p].label, sizeof t->nodes[p].label, "%s", TR("Ferro"));
        int layer = matlayer_add(t, NODE_BSDF_PRINCIPLED);
        MatLayer ls[MATLAYER_MAX];
        if (layer < 1 || matlayer_list(t, ls, MATLAYER_MAX) <= layer) break;
        int r = ls[layer].shader;
        pset(t, r, "Base Color", 0.32f, 0.1f, 0.04f);
        pval(t, r, "Roughness", 0.9f);
        snprintf(t->nodes[ls[layer].mix].label, sizeof t->nodes[0].label, "%s", TR("Ferrugem"));
        matlayer_set_mask(t, layer, MATMASK_NOISE);
        matlayer_set_mask_shape(t, layer, 0.52f, 0.12f, false);
        return;
    }
    case MATPRESET_GLASS:
    case MATPRESET_FROSTED_GLASS:
    case MATPRESET_TINTED_GLASS:
    case MATPRESET_DIAMOND:
        p = preset == MATPRESET_TINTED_GLASS ? look_principled(t, 0.25f, 0.65f, 0.35f, 0, 0.0f) : look_principled(t, 1, 1, 1, 0, 0.0f);
        pval(t, p, "Transmission Weight", 1.0f);
        pval(t, p, "IOR", preset == MATPRESET_DIAMOND ? 2.42f : 1.45f);
        if (preset == MATPRESET_FROSTED_GLASS) pval(t, p, "Roughness", 0.3f);
        break;
    case MATPRESET_SKIN_LIGHT:
    case MATPRESET_SKIN_DARK:
        p = preset == MATPRESET_SKIN_LIGHT ? look_principled(t, 0.8f, 0.57f, 0.47f, 0, 0.45f) : look_principled(t, 0.38f, 0.22f, 0.15f, 0, 0.45f);
        pval(t, p, "Subsurface Weight", 1.0f);
        pset(t, p, "Subsurface Radius", 1.0f, 0.35f, 0.2f);
        pval(t, p, "Subsurface Scale", 0.02f);
        break;
    case MATPRESET_WAX:
        p = look_principled(t, 0.9f, 0.75f, 0.45f, 0, 0.35f);
        pval(t, p, "Subsurface Weight", 1.0f);
        pset(t, p, "Subsurface Radius", 1.0f, 0.8f, 0.5f);
        pval(t, p, "Subsurface Scale", 0.05f);
        break;
    case MATPRESET_JADE:
        p = look_principled(t, 0.2f, 0.6f, 0.35f, 0, 0.15f);
        pval(t, p, "Subsurface Weight", 1.0f);
        pset(t, p, "Subsurface Radius", 0.3f, 1.0f, 0.5f);
        pval(t, p, "Subsurface Scale", 0.05f);
        pval(t, p, "Coat Weight", 0.5f);
        break;
    case MATPRESET_TOON: build_toon(t, false); return;
    case MATPRESET_TOON_RIM: build_toon(t, true); return;
    case MATPRESET_HOLOGRAM: build_hologram(t); return;
    default: nodetree_default_material(t); return;
    }
    (void)p;
}

void material_preset_build(NodeTree* t, int preset) {
    nodetree_init(t);
    if (preset >= MATPRESET_PLASTIC && preset < MATPRESET_COUNT) {
        build_look(t, preset);
        t->active = -1;
        return;
    }
    switch (preset) {
    case MATPRESET_WATER: build_water(t); break;
    case MATPRESET_WATER_TOON: build_water_toon(t); break;
    case MATPRESET_RAINDROP: build_raindrop(t); break;
    case MATPRESET_SPARK: build_spark(t); break;
    case MATPRESET_FOAM: build_foam(t); break;
    case MATPRESET_WATER_FOAM: build_water_core(t, true); break;
    default:
        if (preset >= MATPRESET_OCEAN && preset <= MATPRESET_RAIN_WALL) {
            build_sim(t, preset);
            break;
        }
        if (material_preset_is_hair(preset)) build_hair(t, preset);
        else nodetree_default_material(t);
        break;
    }
    t->active = -1;
}

int scene_add_material_preset(Scene* s, int preset) {
    if (preset < 0 || preset >= MATPRESET_COUNT) return -1;
    int m = scene_add_material(s, TR(material_preset_name(preset)));
    if (m < 0) return -1;
    material_preset_build(s->materials[m].tree, preset);
    return m;
}

int material_preset_for_particles(Scene* s, int system, int preset) {
    if (system < 0 || system >= s->particles.count) return -1;
    ParticleSystem* sys = &s->particles.systems[system];
    if (sys->object < 0 || sys->object >= s->object_count) return -1;
    const char* name = TR(material_preset_name(preset));
    int m = -1;
    for (int i = 0; i < s->material_count && m < 0; i++)
        if (strcmp(s->materials[i].name, name) == 0) m = i;
    if (m < 0) m = scene_add_material_preset(s, preset);
    if (m < 0) return -1;
    Object* em = &s->objects[sys->object];
    int slot = -1;
    for (int k = 0; k < em->slot_count && slot < 0; k++)
        if (em->mat_slots[k] == m) slot = k;
    if (slot < 0) {
        int active = em->active_slot;
        if (em->slot_count == 0) { // the emitter's own faces keep Cycles' default: a first empty slot
            object_add_slot(em);
            em->mat_slots[0] = -1;
        }
        if (!object_add_slot(em)) return -1;
        slot = em->slot_count - 1;
        em->mat_slots[slot] = m;
        em->active_slot = active < 0 ? 0 : active;
    }
    s->particles.settings[sys->settings].material_slot = slot + 1;
    return m;
}
