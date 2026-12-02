// The texturing's library: built-in assets, the user's folder, loading, applying and saving (texlib.h).
#include "texlib.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_common.h"
#include "platform.h"
#include "texgen.h"
#include "texio.h"
#include "texthumb.h"

// --- Built-in materials -------------------------------------------------------------------------------------------
// A source: a texgen id (alternatives with '|', the first texgen_find knows) and its parameters ("scale=8 contrast=.4");
// NULL: a uniform value.

typedef struct SrcDef {
    const char* gen;
    const char* params;
} SrcDef;

typedef struct MatDef {
    const char* id;
    const char* name;
    const char* cat;
    const char* tags;
    float c1[3], c2[3]; // base color (sRGB) and the ramp's second color
    SrcDef csrc;
    float metal;
    float r1, r2;       // roughness and the ramp's second value
    SrcDef rsrc;
    float hamp;         // height detail amplitude (0: none)
    SrcDef hsrc;
    float scale;        // the fill's UV repetitions
    float emis[3];
    float coat, sheen, sss, opacity, trans;
    uint8_t tri;        // triplanar projection
} MatDef;

#define NOSRC { NULL, NULL }
#define S(g, p) { g, p }
#define C3(r, g, b) { r, g, b }
#define Z3 { 0, 0, 0 }

// clang-format off
static const MatDef MATS[] = {
    // Metal
    { "steel_brushed", N_("Aço escovado"), N_("Metal"), "steel brushed aço escovado", C3(.56f,.57f,.58f), C3(.64f,.64f,.66f), S("wood_fibers|noise_perlin", "scale=32 contrast=.1"), 1, .32f, .46f, S("wood_fibers|noise_perlin", "scale=32 contrast=.3"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "steel_polished", N_("Aço polido"), N_("Metal"), "steel polished aço polido", C3(.62f,.62f,.62f), Z3, NOSRC, 1, .12f, .18f, S("noise_fbm", "scale=8 contrast=.2"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "iron_raw", N_("Ferro bruto"), N_("Metal"), "iron raw ferro", C3(.46f,.45f,.44f), C3(.35f,.34f,.33f), S("noise_fbm", "scale=6 contrast=.3"), 1, .55f, .72f, S("grunge_dirt|noise_fbm", "scale=6"), .01f, S("noise_fbm", "scale=16"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "iron_cast", N_("Ferro fundido"), N_("Metal"), "iron cast ferro fundido", C3(.33f,.32f,.31f), C3(.26f,.25f,.25f), S("grunge_concrete|noise_cellular", "scale=12"), 1, .65f, .8f, S("grunge_concrete|noise_fbm", "scale=12"), .02f, S("grunge_concrete|noise_cellular", "scale=12"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "aluminium", N_("Alumínio"), N_("Metal"), "aluminium aluminum alumínio", C3(.91f,.92f,.92f), Z3, NOSRC, 1, .25f, .32f, S("noise_fbm", "scale=8"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "aluminium_anodized_red", N_("Alumínio anodizado vermelho"), N_("Metal"), "anodized red anodizado vermelho", C3(.78f,.12f,.12f), Z3, NOSRC, 1, .3f, .3f, NOSRC, 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "aluminium_anodized_blue", N_("Alumínio anodizado azul"), N_("Metal"), "anodized blue anodizado azul", C3(.14f,.32f,.78f), Z3, NOSRC, 1, .3f, .3f, NOSRC, 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "aluminium_anodized_black", N_("Alumínio anodizado preto"), N_("Metal"), "anodized black anodizado preto", C3(.1f,.1f,.11f), Z3, NOSRC, 1, .32f, .32f, NOSRC, 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "aluminium_anodized_gold", N_("Alumínio anodizado dourado"), N_("Metal"), "anodized gold anodizado dourado", C3(.85f,.62f,.25f), Z3, NOSRC, 1, .3f, .3f, NOSRC, 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "gold", N_("Ouro"), N_("Metal"), "gold ouro", C3(1.0f,.86f,.57f), Z3, NOSRC, 1, .18f, .24f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "gold_rough", N_("Ouro áspero"), N_("Metal"), "gold rough ouro áspero", C3(.98f,.82f,.52f), Z3, NOSRC, 1, .42f, .55f, S("noise_fbm", "scale=10"), .005f, S("noise_fbm", "scale=24"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "silver", N_("Prata"), N_("Metal"), "silver prata", C3(.97f,.96f,.91f), Z3, NOSRC, 1, .14f, .2f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "copper", N_("Cobre"), N_("Metal"), "copper cobre", C3(.98f,.82f,.76f), C3(.92f,.7f,.6f), S("noise_fbm", "scale=6 contrast=.2"), 1, .25f, .34f, S("noise_fbm", "scale=8"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "brass", N_("Latão"), N_("Metal"), "brass latão", C3(.96f,.88f,.6f), Z3, NOSRC, 1, .28f, .36f, S("noise_fbm", "scale=8"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "bronze", N_("Bronze"), N_("Metal"), "bronze", C3(.8f,.58f,.38f), C3(.7f,.48f,.3f), S("noise_fbm", "scale=6"), 1, .35f, .45f, S("noise_fbm", "scale=8"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "chrome", N_("Cromo"), N_("Metal"), "chrome cromo", C3(.78f,.78f,.79f), Z3, NOSRC, 1, .04f, .06f, NOSRC, 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "titanium", N_("Titânio"), N_("Metal"), "titanium titânio", C3(.76f,.73f,.69f), Z3, NOSRC, 1, .3f, .38f, S("noise_fbm", "scale=8"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "galvanized", N_("Metal galvanizado"), N_("Metal"), "galvanized galvanizado zinc zinco", C3(.72f,.73f,.74f), C3(.55f,.56f,.58f), S("noise_cellular", "scale=10 contrast=.4"), 1, .35f, .55f, S("noise_cellular", "scale=10"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "metal_diamond_plate", N_("Chapa xadrez"), N_("Metal"), "diamond plate chapa xadrez", C3(.6f,.6f,.61f), Z3, NOSRC, 1, .35f, .45f, S("noise_fbm", "scale=8"), .05f, S("pattern_dots", "scale=12 contrast=.6"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "metal_sandblasted", N_("Metal jateado"), N_("Metal"), "sandblasted jateado", C3(.6f,.6f,.6f), Z3, NOSRC, 1, .6f, .68f, S("noise_white", "scale=64"), .003f, S("noise_white", "scale=64"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "metal_hammered", N_("Metal martelado"), N_("Metal"), "hammered martelado", C3(.66f,.64f,.62f), Z3, NOSRC, 1, .3f, .4f, S("noise_cellular", "scale=14"), .04f, S("noise_cellular", "scale=14"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "metal_foil", N_("Folha metálica"), N_("Metal"), "foil folha", C3(.86f,.86f,.87f), Z3, NOSRC, 1, .14f, .25f, S("noise_perlin", "scale=12"), .03f, S("noise_perlin", "scale=12"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "gun_metal", N_("Metal de arma"), N_("Metal"), "gun metal arma", C3(.25f,.26f,.28f), Z3, NOSRC, 1, .38f, .46f, S("noise_fbm", "scale=8"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "carbon_fiber", N_("Fibra de carbono"), N_("Metal"), "carbon fiber fibra carbono", C3(.06f,.06f,.07f), C3(.13f,.13f,.14f), S("fabric_weave", "scale=32"), 0, .25f, .32f, S("fabric_weave", "scale=32"), .008f, S("fabric_weave", "scale=32"), 1, Z3, 1, 0, 0, 1, 0, 0 },
    // Plastic
    { "plastic_glossy_white", N_("Plástico brilhante branco"), N_("Plástico"), "plastic glossy white plástico branco", C3(.9f,.9f,.88f), Z3, NOSRC, 0, .14f, .2f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "plastic_glossy_red", N_("Plástico brilhante vermelho"), N_("Plástico"), "plastic glossy red vermelho", C3(.75f,.08f,.06f), Z3, NOSRC, 0, .14f, .2f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "plastic_glossy_blue", N_("Plástico brilhante azul"), N_("Plástico"), "plastic glossy blue azul", C3(.08f,.25f,.7f), Z3, NOSRC, 0, .14f, .2f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "plastic_glossy_yellow", N_("Plástico brilhante amarelo"), N_("Plástico"), "plastic glossy yellow amarelo", C3(.95f,.75f,.08f), Z3, NOSRC, 0, .14f, .2f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "plastic_glossy_green", N_("Plástico brilhante verde"), N_("Plástico"), "plastic glossy green verde", C3(.1f,.55f,.15f), Z3, NOSRC, 0, .14f, .2f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "plastic_glossy_black", N_("Plástico brilhante preto"), N_("Plástico"), "plastic glossy black preto", C3(.04f,.04f,.04f), Z3, NOSRC, 0, .16f, .22f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "plastic_matte", N_("Plástico fosco"), N_("Plástico"), "plastic matte fosco", C3(.6f,.6f,.6f), Z3, NOSRC, 0, .58f, .66f, S("noise_fbm", "scale=8"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "plastic_grain", N_("Plástico granulado"), N_("Plástico"), "plastic grain granulado", C3(.3f,.31f,.33f), Z3, NOSRC, 0, .45f, .56f, S("leather_grain|noise_cellular", "scale=40"), .006f, S("leather_grain|noise_cellular", "scale=40"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "plastic_hexagon", N_("Plástico hexagonal"), N_("Plástico"), "plastic hexagon hexágono", C3(.2f,.21f,.22f), Z3, NOSRC, 0, .35f, .4f, NOSRC, .02f, S("pattern_hexagon", "scale=16"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "rubber_black", N_("Borracha preta"), N_("Plástico"), "rubber black borracha", C3(.05f,.05f,.05f), Z3, NOSRC, 0, .82f, .9f, S("noise_fbm", "scale=8"), .002f, S("noise_white", "scale=64"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "rubber_tire", N_("Borracha de pneu"), N_("Plástico"), "tire pneu rubber borracha", C3(.07f,.07f,.07f), Z3, NOSRC, 0, .75f, .88f, S("noise_fbm", "scale=8"), .03f, S("pattern_stripes", "scale=24"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "silicone", N_("Silicone"), N_("Plástico"), "silicone", C3(.85f,.82f,.78f), Z3, NOSRC, 0, .35f, .4f, NOSRC, 0, NOSRC, 1, Z3, 0, 0, .3f, 1, 0, 0 },
    // Wood
    { "wood_oak", N_("Carvalho"), N_("Madeira"), "wood oak madeira carvalho", C3(.62f,.45f,.28f), C3(.46f,.31f,.17f), S("wood_fibers", "scale=6"), 0, .5f, .7f, S("wood_fibers", "scale=6"), .006f, S("wood_fibers", "scale=6"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_walnut", N_("Nogueira"), N_("Madeira"), "wood walnut madeira nogueira", C3(.36f,.24f,.15f), C3(.22f,.14f,.08f), S("wood_fibers", "scale=6"), 0, .45f, .62f, S("wood_fibers", "scale=6"), .006f, S("wood_fibers", "scale=6"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_pine", N_("Pinho"), N_("Madeira"), "wood pine madeira pinho", C3(.84f,.68f,.46f), C3(.7f,.52f,.31f), S("wood_fibers", "scale=5"), 0, .55f, .7f, S("wood_fibers", "scale=5"), .005f, S("wood_fibers", "scale=5"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_maple", N_("Bordo"), N_("Madeira"), "wood maple madeira bordo", C3(.88f,.75f,.58f), C3(.77f,.62f,.44f), S("wood_fibers", "scale=7"), 0, .5f, .62f, S("wood_fibers", "scale=7"), .004f, S("wood_fibers", "scale=7"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_mahogany", N_("Mogno"), N_("Madeira"), "wood mahogany madeira mogno", C3(.52f,.25f,.15f), C3(.37f,.15f,.08f), S("wood_fibers", "scale=6"), 0, .4f, .55f, S("wood_fibers", "scale=6"), .005f, S("wood_fibers", "scale=6"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_ebony", N_("Ébano"), N_("Madeira"), "wood ebony madeira ébano", C3(.13f,.1f,.08f), C3(.06f,.05f,.04f), S("wood_fibers", "scale=8"), 0, .35f, .5f, S("wood_fibers", "scale=8"), .004f, S("wood_fibers", "scale=8"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_birch", N_("Bétula"), N_("Madeira"), "wood birch madeira bétula", C3(.9f,.82f,.68f), C3(.79f,.69f,.54f), S("wood_fibers", "scale=7"), 0, .55f, .66f, S("wood_fibers", "scale=7"), .004f, S("wood_fibers", "scale=7"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_cherry", N_("Cerejeira"), N_("Madeira"), "wood cherry madeira cerejeira", C3(.65f,.36f,.22f), C3(.51f,.25f,.14f), S("wood_fibers", "scale=6"), 0, .45f, .58f, S("wood_fibers", "scale=6"), .005f, S("wood_fibers", "scale=6"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_varnished", N_("Madeira envernizada"), N_("Madeira"), "wood varnished verniz", C3(.55f,.33f,.18f), C3(.4f,.22f,.11f), S("wood_fibers", "scale=6"), 0, .18f, .24f, S("noise_fbm", "scale=6"), .003f, S("wood_fibers", "scale=6"), 1, Z3, .8f, 0, 0, 1, 0, 0 },
    { "wood_planks", N_("Tábuas"), N_("Madeira"), "wood planks tábuas assoalho floor", C3(.3f,.2f,.12f), C3(.6f,.43f,.27f), S("pattern_tiles|pattern_stripes", "scale=4"), 0, .55f, .7f, S("wood_fibers", "scale=6"), .02f, S("pattern_tiles|pattern_stripes", "scale=4"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_bark", N_("Casca de árvore"), N_("Madeira"), "bark casca árvore", C3(.35f,.28f,.22f), C3(.19f,.14f,.1f), S("noise_cellular", "scale=6"), 0, .85f, .95f, S("noise_cellular", "scale=6"), .06f, S("noise_cellular", "scale=6"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_bamboo", N_("Bambu"), N_("Madeira"), "bamboo bambu", C3(.8f,.72f,.45f), C3(.66f,.56f,.3f), S("wood_fibers", "scale=10"), 0, .4f, .5f, S("wood_fibers", "scale=10"), .004f, S("wood_fibers", "scale=10"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wood_painted", N_("Madeira pintada"), N_("Madeira"), "wood painted pintada", C3(.85f,.85f,.8f), C3(.78f,.78f,.72f), S("wood_fibers", "scale=6 contrast=.1"), 0, .55f, .62f, S("noise_fbm", "scale=6"), .004f, S("wood_fibers", "scale=6"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    // Stone
    { "concrete", N_("Concreto"), N_("Pedra"), "concrete concreto cement cimento", C3(.56f,.55f,.53f), C3(.44f,.43f,.41f), S("grunge_concrete|noise_fbm", "scale=6"), 0, .85f, .95f, S("grunge_concrete|noise_fbm", "scale=6"), .015f, S("grunge_concrete|noise_fbm", "scale=6"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "concrete_rough", N_("Concreto áspero"), N_("Pedra"), "concrete rough concreto áspero", C3(.5f,.49f,.47f), C3(.36f,.35f,.33f), S("grunge_concrete|noise_cellular", "scale=8"), 0, .9f, 1, S("grunge_concrete|noise_cellular", "scale=8"), .04f, S("grunge_concrete|noise_cellular", "scale=8"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "asphalt", N_("Asfalto"), N_("Pedra"), "asphalt asfalto road estrada", C3(.22f,.22f,.22f), C3(.13f,.13f,.13f), S("noise_white", "scale=64"), 0, .8f, .92f, S("noise_white", "scale=64"), .01f, S("noise_cellular", "scale=48"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "marble_white", N_("Mármore branco"), N_("Pedra"), "marble white mármore branco", C3(.93f,.93f,.91f), C3(.68f,.68f,.7f), S("marble_veins", "scale=3"), 0, .1f, .2f, S("marble_veins", "scale=3"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "marble_black", N_("Mármore preto"), N_("Pedra"), "marble black mármore preto", C3(.07f,.07f,.08f), C3(.6f,.6f,.62f), S("marble_veins", "scale=3 contrast=.8"), 0, .1f, .18f, S("marble_veins", "scale=3"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "marble_green", N_("Mármore verde"), N_("Pedra"), "marble green mármore verde", C3(.15f,.32f,.24f), C3(.6f,.72f,.64f), S("marble_veins", "scale=3"), 0, .12f, .2f, S("marble_veins", "scale=3"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "granite", N_("Granito"), N_("Pedra"), "granite granito", C3(.62f,.57f,.54f), C3(.22f,.2f,.18f), S("noise_cellular", "scale=48 contrast=.6"), 0, .3f, .45f, S("noise_cellular", "scale=48"), .002f, S("noise_white", "scale=64"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "slate", N_("Ardósia"), N_("Pedra"), "slate ardósia", C3(.26f,.28f,.31f), C3(.18f,.2f,.22f), S("noise_fbm", "scale=6"), 0, .65f, .8f, S("noise_fbm", "scale=6"), .02f, S("noise_fbm", "scale=4"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "sandstone", N_("Arenito"), N_("Pedra"), "sandstone arenito", C3(.8f,.67f,.49f), C3(.67f,.54f,.37f), S("noise_fbm", "scale=4"), 0, .85f, .95f, S("noise_white", "scale=64"), .02f, S("noise_fbm", "scale=8"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "cobblestone", N_("Paralelepípedo"), N_("Pedra"), "cobblestone paralelepípedo calçamento", C3(.32f,.31f,.3f), C3(.55f,.53f,.5f), S("noise_cellular", "scale=6"), 0, .7f, .9f, S("noise_cellular", "scale=6"), .08f, S("noise_cellular", "scale=6"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "bricks_red", N_("Tijolos vermelhos"), N_("Pedra"), "bricks tijolos red vermelho wall parede", C3(.68f,.66f,.6f), C3(.56f,.25f,.17f), S("pattern_bricks", "scale=4"), 0, .9f, .82f, S("pattern_bricks", "scale=4"), .04f, S("pattern_bricks", "scale=4"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "tiles_white", N_("Azulejos brancos"), N_("Pedra"), "tiles azulejos white branco bathroom banheiro", C3(.42f,.42f,.4f), C3(.92f,.92f,.9f), S("pattern_tiles", "scale=6"), 0, .8f, .12f, S("pattern_tiles", "scale=6"), .02f, S("pattern_tiles", "scale=6"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "terrazzo", N_("Granilite"), N_("Pedra"), "terrazzo granilite", C3(.85f,.83f,.78f), C3(.35f,.32f,.3f), S("noise_cellular", "scale=24 contrast=.7"), 0, .25f, .35f, S("noise_fbm", "scale=8"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "travertine", N_("Travertino"), N_("Pedra"), "travertine travertino", C3(.86f,.79f,.66f), C3(.72f,.63f,.5f), S("noise_fbm", "scale=3 contrast=.4"), 0, .45f, .6f, S("noise_fbm", "scale=6"), .01f, S("noise_cellular", "scale=16"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    // Fabric
    { "fabric_cotton", N_("Algodão"), N_("Tecido"), "fabric cotton tecido algodão", C3(.86f,.85f,.82f), C3(.78f,.77f,.74f), S("fabric_weave", "scale=48"), 0, .85f, .95f, S("fabric_weave", "scale=48"), .003f, S("fabric_weave", "scale=48"), 1, Z3, 0, .5f, 0, 1, 0, 0 },
    { "fabric_denim", N_("Jeans"), N_("Tecido"), "fabric denim jeans tecido", C3(.13f,.2f,.38f), C3(.27f,.37f,.56f), S("fabric_weave", "scale=40"), 0, .8f, .92f, S("fabric_weave", "scale=40"), .004f, S("fabric_weave", "scale=40"), 1, Z3, 0, .4f, 0, 1, 0, 0 },
    { "fabric_linen", N_("Linho"), N_("Tecido"), "fabric linen linho", C3(.82f,.78f,.7f), C3(.72f,.67f,.58f), S("fabric_weave", "scale=32"), 0, .85f, .95f, S("fabric_weave", "scale=32"), .004f, S("fabric_weave", "scale=32"), 1, Z3, 0, .4f, 0, 1, 0, 0 },
    { "fabric_wool", N_("Lã"), N_("Tecido"), "fabric wool lã", C3(.55f,.42f,.35f), C3(.45f,.33f,.27f), S("noise_fbm", "scale=24"), 0, .9f, 1, S("noise_fbm", "scale=24"), .006f, S("noise_fbm", "scale=32"), 1, Z3, 0, .8f, 0, 1, 0, 0 },
    { "fabric_felt", N_("Feltro"), N_("Tecido"), "fabric felt feltro", C3(.52f,.1f,.1f), C3(.45f,.08f,.08f), S("noise_white", "scale=64"), 0, .95f, 1, NOSRC, .002f, S("noise_white", "scale=64"), 1, Z3, 0, .7f, 0, 1, 0, 0 },
    { "fabric_canvas", N_("Lona"), N_("Tecido"), "fabric canvas lona", C3(.72f,.68f,.58f), C3(.6f,.56f,.46f), S("fabric_weave", "scale=24"), 0, .85f, .95f, S("fabric_weave", "scale=24"), .006f, S("fabric_weave", "scale=24"), 1, Z3, 0, .3f, 0, 1, 0, 0 },
    { "fabric_velvet", N_("Veludo"), N_("Tecido"), "fabric velvet veludo", C3(.45f,.05f,.12f), Z3, NOSRC, 0, .75f, .85f, S("noise_fbm", "scale=16"), 0, NOSRC, 1, Z3, 0, 1, 0, 1, 0, 0 },
    { "fabric_nylon", N_("Náilon"), N_("Tecido"), "fabric nylon náilon", C3(.15f,.35f,.6f), C3(.12f,.3f,.52f), S("fabric_weave", "scale=56"), 0, .42f, .52f, S("fabric_weave", "scale=56"), .002f, S("fabric_weave", "scale=56"), 1, Z3, 0, .3f, 0, 1, 0, 0 },
    { "leather_brown", N_("Couro marrom"), N_("Tecido"), "leather couro brown marrom", C3(.4f,.24f,.14f), C3(.29f,.16f,.09f), S("leather_grain|noise_cellular", "scale=24"), 0, .48f, .65f, S("leather_grain|noise_cellular", "scale=24"), .012f, S("leather_grain|noise_cellular", "scale=24"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "leather_black", N_("Couro preto"), N_("Tecido"), "leather couro black preto", C3(.07f,.065f,.06f), C3(.04f,.04f,.035f), S("leather_grain|noise_cellular", "scale=24"), 0, .42f, .6f, S("leather_grain|noise_cellular", "scale=24"), .012f, S("leather_grain|noise_cellular", "scale=24"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "suede", N_("Camurça"), N_("Tecido"), "suede camurça", C3(.55f,.4f,.28f), C3(.48f,.34f,.23f), S("noise_fbm", "scale=24"), 0, .92f, 1, NOSRC, .002f, S("noise_white", "scale=64"), 1, Z3, 0, .6f, 0, 1, 0, 0 },
    // Ground
    { "ground_mud", N_("Lama"), N_("Terreno"), "mud lama ground terreno", C3(.3f,.22f,.15f), C3(.2f,.14f,.09f), S("noise_fbm", "scale=4"), 0, .45f, .9f, S("grunge_spots|noise_fbm", "scale=4"), .03f, S("noise_fbm", "scale=4"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "ground_sand", N_("Areia"), N_("Terreno"), "sand areia beach praia", C3(.86f,.76f,.56f), C3(.74f,.64f,.44f), S("noise_white", "scale=64"), 0, .9f, 1, NOSRC, .01f, S("noise_perlin", "scale=6"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "ground_soil", N_("Terra"), N_("Terreno"), "soil terra dirt", C3(.33f,.25f,.18f), C3(.22f,.16f,.11f), S("noise_cellular", "scale=16"), 0, .9f, 1, NOSRC, .02f, S("noise_cellular", "scale=16"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "ground_gravel", N_("Cascalho"), N_("Terreno"), "gravel cascalho brita", C3(.55f,.53f,.5f), C3(.32f,.3f,.28f), S("noise_cellular", "scale=24"), 0, .8f, .95f, S("noise_cellular", "scale=24"), .03f, S("noise_cellular", "scale=24"), 1, Z3, 0, 0, 0, 1, 0, 1 },
    { "snow", N_("Neve"), N_("Terreno"), "snow neve", C3(.95f,.96f,.98f), C3(.88f,.9f,.94f), S("noise_fbm", "scale=6"), 0, .55f, .7f, S("noise_white", "scale=64"), .01f, S("noise_fbm", "scale=6"), 1, Z3, 0, 0, .4f, 1, 0, 1 },
    { "ice", N_("Gelo"), N_("Terreno"), "ice gelo", C3(.76f,.86f,.93f), C3(.9f,.95f,.98f), S("noise_cellular", "scale=8"), 0, .05f, .2f, S("noise_cellular", "scale=8"), .004f, S("noise_cellular", "scale=8"), 1, Z3, 0, 0, 0, 1, .6f, 1 },
    { "moss", N_("Musgo"), N_("Terreno"), "moss musgo", C3(.25f,.38f,.12f), C3(.14f,.24f,.06f), S("noise_fbm", "scale=12"), 0, .85f, 1, NOSRC, .02f, S("noise_fbm", "scale=24"), 1, Z3, 0, .5f, 0, 1, 0, 1 },
    // Organic
    { "skin_light", N_("Pele clara"), N_("Orgânico"), "skin pele light clara human humano", C3(.86f,.66f,.55f), C3(.8f,.56f,.46f), S("noise_perlin", "scale=24"), 0, .42f, .52f, S("noise_perlin", "scale=32"), .002f, S("noise_cellular", "scale=64"), 1, Z3, 0, 0, .6f, 1, 0, 0 },
    { "skin_dark", N_("Pele escura"), N_("Orgânico"), "skin pele dark escura human humano", C3(.42f,.27f,.18f), C3(.35f,.21f,.13f), S("noise_perlin", "scale=24"), 0, .4f, .5f, S("noise_perlin", "scale=32"), .002f, S("noise_cellular", "scale=64"), 1, Z3, 0, 0, .6f, 1, 0, 0 },
    { "bone", N_("Osso"), N_("Orgânico"), "bone osso", C3(.88f,.84f,.72f), C3(.74f,.69f,.57f), S("noise_fbm", "scale=6"), 0, .55f, .7f, S("noise_fbm", "scale=8"), .01f, S("noise_cellular", "scale=24"), 1, Z3, 0, 0, .2f, 1, 0, 0 },
    { "flesh", N_("Carne"), N_("Orgânico"), "flesh carne", C3(.62f,.16f,.13f), C3(.48f,.08f,.07f), S("noise_fbm", "scale=8"), 0, .25f, .4f, S("noise_fbm", "scale=8"), .02f, S("noise_fbm", "scale=8"), 1, Z3, 0, 0, .8f, 1, 0, 0 },
    { "scales", N_("Escamas"), N_("Orgânico"), "scales escamas reptile réptil", C3(.25f,.32f,.15f), C3(.45f,.5f,.25f), S("pattern_hexagon|noise_cellular", "scale=20"), 0, .35f, .55f, S("pattern_hexagon|noise_cellular", "scale=20"), .02f, S("pattern_hexagon|noise_cellular", "scale=20"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "leaf", N_("Folha"), N_("Orgânico"), "leaf folha plant planta", C3(.2f,.45f,.1f), C3(.3f,.55f,.15f), S("noise_fbm", "scale=6"), 0, .45f, .55f, NOSRC, 0, NOSRC, 1, Z3, 0, 0, .4f, 1, 0, 0 },
    // Paint
    { "paint_glossy_red", N_("Tinta brilhante vermelha"), N_("Tinta"), "paint glossy red tinta vermelha", C3(.7f,.1f,.08f), Z3, NOSRC, 0, .15f, .2f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "paint_matte_gray", N_("Tinta fosca cinza"), N_("Tinta"), "paint matte gray tinta fosca cinza", C3(.42f,.46f,.5f), Z3, NOSRC, 0, .65f, .72f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "paint_car_blue", N_("Pintura automotiva azul"), N_("Tinta"), "car paint pintura automotiva azul metallic", C3(.1f,.2f,.6f), Z3, NOSRC, .5f, .3f, .35f, S("noise_white", "scale=64"), 0, NOSRC, 1, Z3, 1, 0, 0, 1, 0, 0 },
    { "paint_military_green", N_("Tinta verde militar"), N_("Tinta"), "paint military green tinta verde militar army", C3(.27f,.32f,.2f), Z3, NOSRC, 0, .6f, .7f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "paint_hazard_yellow", N_("Tinta amarela de alerta"), N_("Tinta"), "paint hazard yellow tinta amarela alerta", C3(.95f,.75f,.05f), Z3, NOSRC, 0, .4f, .5f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "paint_hazard_stripes", N_("Listras de alerta"), N_("Tinta"), "hazard stripes listras alerta", C3(.05f,.05f,.05f), C3(.95f,.75f,.05f), S("pattern_stripes", "scale=6"), 0, .45f, .45f, NOSRC, 0, NOSRC, 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "paint_chalk_white", N_("Tinta de giz branca"), N_("Tinta"), "chalk paint giz branca", C3(.88f,.87f,.84f), Z3, NOSRC, 0, .9f, .95f, S("noise_white", "scale=64"), .002f, S("noise_fbm", "scale=16"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    // Misc
    { "ceramic", N_("Cerâmica"), N_("Diversos"), "ceramic cerâmica", C3(.92f,.9f,.86f), Z3, NOSRC, 0, .1f, .14f, NOSRC, 0, NOSRC, 1, Z3, .5f, 0, 0, 1, 0, 0 },
    { "porcelain", N_("Porcelana"), N_("Diversos"), "porcelain porcelana", C3(.95f,.95f,.94f), Z3, NOSRC, 0, .05f, .08f, NOSRC, 0, NOSRC, 1, Z3, .5f, 0, .2f, 1, 0, 0 },
    { "paper", N_("Papel"), N_("Diversos"), "paper papel", C3(.93f,.91f,.86f), C3(.86f,.84f,.79f), S("noise_fbm", "scale=8"), 0, .85f, .95f, S("noise_white", "scale=64"), .002f, S("noise_fbm", "scale=24"), 1, Z3, 0, 0, .3f, 1, 0, 0 },
    { "cardboard", N_("Papelão"), N_("Diversos"), "cardboard papelão box caixa", C3(.66f,.51f,.33f), C3(.58f,.44f,.27f), S("noise_fbm", "scale=6"), 0, .82f, .92f, S("noise_fbm", "scale=8"), .004f, S("pattern_stripes", "scale=32"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "cork", N_("Cortiça"), N_("Diversos"), "cork cortiça", C3(.66f,.48f,.31f), C3(.48f,.33f,.19f), S("noise_cellular", "scale=40"), 0, .85f, .95f, NOSRC, .01f, S("noise_cellular", "scale=40"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "wax", N_("Cera"), N_("Diversos"), "wax cera candle vela", C3(.9f,.85f,.7f), Z3, NOSRC, 0, .38f, .45f, S("noise_fbm", "scale=6"), 0, NOSRC, 1, Z3, 0, 0, .7f, 1, 0, 0 },
    { "clay", N_("Argila"), N_("Diversos"), "clay argila terracota terracotta", C3(.72f,.45f,.32f), C3(.64f,.38f,.26f), S("noise_fbm", "scale=6"), 0, .8f, .92f, NOSRC, .004f, S("noise_fbm", "scale=24"), 1, Z3, 0, 0, 0, 1, 0, 0 },
    { "glass_clear", N_("Vidro transparente"), N_("Diversos"), "glass vidro clear transparente", C3(.95f,.97f,.97f), Z3, NOSRC, 0, .03f, .05f, NOSRC, 0, NOSRC, 1, Z3, 0, 0, 0, 1, 1, 0 },
    { "glass_frosted", N_("Vidro fosco"), N_("Diversos"), "glass frosted vidro fosco", C3(.92f,.94f,.94f), Z3, NOSRC, 0, .35f, .45f, S("noise_white", "scale=64"), 0, NOSRC, 1, Z3, 0, 0, 0, 1, 1, 0 },
    { "emissive_neon_cyan", N_("Neon ciano"), N_("Diversos"), "neon emissive emissão ciano light luz", C3(.1f,.1f,.12f), Z3, NOSRC, 0, .3f, .3f, NOSRC, 0, NOSRC, 1, C3(.1f,.9f,1.0f), 0, 0, 0, 1, 0, 0 },
    { "emissive_panel", N_("Painel luminoso"), N_("Diversos"), "emissive panel painel luminoso light luz", C3(.9f,.9f,.88f), Z3, NOSRC, 0, .2f, .2f, NOSRC, 0, NOSRC, 1, C3(1.0f,.95f,.85f), 0, 0, 0, 1, 0, 0 },
};
// clang-format on
#define MAT_COUNT ((int)(sizeof MATS / sizeof MATS[0]))

// --- Built-in smart materials ---------------------------------------------------------------------------------------

typedef enum StepKind {
    SK_WEAR = 0,   // edge wear revealing `mat` (metal under paint)
    SK_DIRT,       // dark rough dirt in the cavities
    SK_DUST,       // light dust from above
    SK_RUST,       // rust in the cavities, broken by a grunge
    SK_GRIME,      // dark grime from the ambient occlusion
    SK_SCRATCHES,  // light scratches over the surface
    SK_LEAKS,      // drips down
    SK_MOSS,       // moss from the top
    SK_PATINA,     // copper patina in the cavities
    SK_STAINS,     // spots of a color
    SK_PAINT,      // a paint layer over the base, chipped at the edges (mat: the paint)
} StepKind;

typedef struct StepDef {
    uint8_t kind;
    const char* mat;   // SK_WEAR / SK_PAINT: the material; others: NULL
    float amount;      // 0..1
    float color[3];    // the color it brings (sRGB; 0,0,0: the kind's own)
} StepDef;

typedef struct SmartDef {
    const char* id;
    const char* name;
    const char* cat;
    const char* tags;
    const char* base;  // material id
    StepDef steps[5];
    int nsteps;
} SmartDef;

#define ST(k, m, a) { k, m, a, { 0, 0, 0 } }
#define STC(k, a, r, g, b) { k, NULL, a, { r, g, b } }

// clang-format off
static const SmartDef SMARTS[] = {
    { "steel_painted_worn", N_("Aço pintado gasto"), N_("Metal"), "steel painted worn aço pintado gasto", "steel_polished", { ST(SK_PAINT, "paint_matte_gray", .6f), ST(SK_DIRT, NULL, .4f), ST(SK_DUST, NULL, .3f) }, 3 },
    { "steel_painted_red_chipped", N_("Aço pintado vermelho lascado"), N_("Metal"), "steel painted red chipped lascado", "steel_polished", { ST(SK_PAINT, "paint_glossy_red", .65f), ST(SK_DIRT, NULL, .35f) }, 2 },
    { "steel_painted_military", N_("Aço pintado militar"), N_("Metal"), "military army militar painted pintado", "steel_polished", { ST(SK_PAINT, "paint_military_green", .6f), ST(SK_DIRT, NULL, .5f), ST(SK_DUST, NULL, .4f) }, 3 },
    { "steel_painted_hazard", N_("Aço com listras de alerta gasto"), N_("Metal"), "hazard stripes alerta listras worn gasto", "steel_polished", { ST(SK_PAINT, "paint_hazard_stripes", .6f), ST(SK_DIRT, NULL, .45f) }, 2 },
    { "steel_rusty", N_("Aço enferrujado"), N_("Metal"), "steel rusty aço enferrujado rust ferrugem", "steel_brushed", { ST(SK_RUST, NULL, .6f), ST(SK_DIRT, NULL, .3f) }, 2 },
    { "steel_rust_heavy", N_("Ferrugem pesada"), N_("Metal"), "rust heavy ferrugem pesada", "iron_raw", { ST(SK_RUST, NULL, .85f), ST(SK_LEAKS, NULL, .5f), ST(SK_DIRT, NULL, .4f) }, 3 },
    { "steel_scratched", N_("Aço arranhado"), N_("Metal"), "steel scratched aço arranhado", "steel_brushed", { ST(SK_SCRATCHES, NULL, .6f), ST(SK_DIRT, NULL, .25f) }, 2 },
    { "steel_dark_aged", N_("Aço escuro envelhecido"), N_("Metal"), "steel dark aged aço escuro velho", "gun_metal", { ST(SK_GRIME, NULL, .5f), ST(SK_WEAR, "steel_polished", .4f), ST(SK_DUST, NULL, .25f) }, 3 },
    { "iron_old", N_("Ferro velho"), N_("Metal"), "iron old ferro velho", "iron_cast", { ST(SK_RUST, NULL, .45f), ST(SK_GRIME, NULL, .4f), ST(SK_DUST, NULL, .3f) }, 3 },
    { "iron_forged", N_("Ferro forjado"), N_("Metal"), "iron forged ferro forjado", "iron_raw", { ST(SK_WEAR, "steel_polished", .5f), ST(SK_GRIME, NULL, .5f) }, 2 },
    { "copper_worn", N_("Cobre gasto"), N_("Metal"), "copper worn cobre gasto", "copper", { ST(SK_GRIME, NULL, .4f), ST(SK_WEAR, "copper", .4f), ST(SK_DUST, NULL, .2f) }, 3 },
    { "copper_oxidized", N_("Cobre oxidado"), N_("Metal"), "copper oxidized cobre oxidado patina pátina", "copper", { ST(SK_PATINA, NULL, .7f), ST(SK_DIRT, NULL, .25f) }, 2 },
    { "bronze_patina", N_("Bronze com pátina"), N_("Metal"), "bronze patina pátina statue estátua", "bronze", { ST(SK_PATINA, NULL, .55f), ST(SK_WEAR, "brass", .35f) }, 2 },
    { "bronze_corroded", N_("Bronze corroído"), N_("Metal"), "bronze corroded corroído", "bronze", { ST(SK_PATINA, NULL, .8f), ST(SK_GRIME, NULL, .4f), ST(SK_STAINS, NULL, .3f) }, 3 },
    { "gold_worn", N_("Ouro gasto"), N_("Metal"), "gold worn ouro gasto", "gold", { ST(SK_GRIME, NULL, .35f), ST(SK_SCRATCHES, NULL, .3f) }, 2 },
    { "gold_armor", N_("Armadura de ouro"), N_("Metal"), "gold armor armadura ouro", "gold", { ST(SK_WEAR, "gold", .5f), ST(SK_GRIME, NULL, .45f), ST(SK_SCRATCHES, NULL, .35f) }, 3 },
    { "silver_armor", N_("Armadura de prata"), N_("Metal"), "silver armor armadura prata", "silver", { ST(SK_GRIME, NULL, .45f), ST(SK_SCRATCHES, NULL, .4f) }, 2 },
    { "brass_worn", N_("Latão gasto"), N_("Metal"), "brass worn latão gasto", "brass", { ST(SK_GRIME, NULL, .45f), ST(SK_WEAR, "brass", .3f) }, 2 },
    { "aluminium_dusty", N_("Alumínio empoeirado"), N_("Metal"), "aluminium dusty alumínio empoeirado", "aluminium", { ST(SK_DUST, NULL, .55f), ST(SK_DIRT, NULL, .25f) }, 2 },
    { "aluminium_brushed_worn", N_("Alumínio escovado gasto"), N_("Metal"), "aluminium brushed worn alumínio escovado gasto", "aluminium", { ST(SK_SCRATCHES, NULL, .45f), ST(SK_GRIME, NULL, .3f) }, 2 },
    { "chrome_scratched", N_("Cromo arranhado"), N_("Metal"), "chrome scratched cromo arranhado", "chrome", { ST(SK_SCRATCHES, NULL, .55f), ST(SK_DUST, NULL, .15f) }, 2 },
    { "galvanized_dirty", N_("Galvanizado sujo"), N_("Metal"), "galvanized dirty galvanizado sujo", "galvanized", { ST(SK_DIRT, NULL, .5f), ST(SK_STAINS, NULL, .35f) }, 2 },
    { "machinery", N_("Maquinário"), N_("Metal"), "machinery maquinário machine máquina", "steel_polished", { ST(SK_PAINT, "paint_hazard_yellow", .55f), ST(SK_GRIME, NULL, .6f), ST(SK_LEAKS, NULL, .4f), ST(SK_DIRT, NULL, .4f) }, 4 },
    { "gun_matte", N_("Arma fosca"), N_("Metal"), "gun matte arma fosca", "gun_metal", { ST(SK_WEAR, "steel_polished", .35f), ST(SK_GRIME, NULL, .3f) }, 2 },
    { "hull_damaged", N_("Casco danificado"), N_("Metal"), "hull damaged casco danificado ship nave", "steel_brushed", { ST(SK_PAINT, "paint_matte_gray", .7f), ST(SK_RUST, NULL, .4f), ST(SK_LEAKS, NULL, .45f), ST(SK_DIRT, NULL, .4f) }, 4 },
    // Plastic
    { "plastic_dirty", N_("Plástico sujo"), N_("Plástico"), "plastic dirty plástico sujo", "plastic_matte", { ST(SK_DIRT, NULL, .55f), ST(SK_DUST, NULL, .3f) }, 2 },
    { "plastic_scratched", N_("Plástico arranhado"), N_("Plástico"), "plastic scratched plástico arranhado", "plastic_glossy_black", { ST(SK_SCRATCHES, NULL, .6f), ST(SK_DUST, NULL, .2f) }, 2 },
    { "plastic_dusty", N_("Plástico empoeirado"), N_("Plástico"), "plastic dusty plástico empoeirado", "plastic_glossy_white", { ST(SK_DUST, NULL, .6f) }, 1 },
    { "plastic_used", N_("Plástico usado"), N_("Plástico"), "plastic used plástico usado", "plastic_glossy_blue", { ST(SK_SCRATCHES, NULL, .4f), ST(SK_GRIME, NULL, .35f), ST(SK_DUST, NULL, .25f) }, 3 },
    { "plastic_armor", N_("Armadura de plástico"), N_("Plástico"), "plastic armor armadura plástico sci-fi", "plastic_glossy_white", { ST(SK_WEAR, "plastic_glossy_black", .35f), ST(SK_GRIME, NULL, .35f) }, 2 },
    { "plastic_toy_worn", N_("Brinquedo de plástico gasto"), N_("Plástico"), "toy brinquedo plastic worn gasto", "plastic_glossy_yellow", { ST(SK_SCRATCHES, NULL, .3f), ST(SK_DIRT, NULL, .35f) }, 2 },
    { "rubber_worn", N_("Borracha gasta"), N_("Plástico"), "rubber worn borracha gasta", "rubber_black", { ST(SK_DUST, NULL, .4f), ST(SK_SCRATCHES, NULL, .3f) }, 2 },
    { "rubber_tire_dirty", N_("Pneu sujo"), N_("Plástico"), "tire dirty pneu sujo mud lama", "rubber_tire", { ST(SK_DIRT, NULL, .6f), STC(SK_STAINS, .4f, .3f, .22f, .15f) }, 2 },
    // Wood
    { "wood_varnished_worn", N_("Madeira envernizada gasta"), N_("Madeira"), "wood varnished worn madeira envernizada gasta", "wood_varnished", { ST(SK_WEAR, "wood_oak", .4f), ST(SK_GRIME, NULL, .4f), ST(SK_DUST, NULL, .3f) }, 3 },
    { "wood_old", N_("Madeira velha"), N_("Madeira"), "wood old madeira velha", "wood_pine", { ST(SK_GRIME, NULL, .55f), ST(SK_DUST, NULL, .4f), ST(SK_STAINS, NULL, .3f) }, 3 },
    { "wood_painted_chipped", N_("Madeira pintada lascada"), N_("Madeira"), "wood painted chipped madeira pintada lascada", "wood_pine", { ST(SK_PAINT, "wood_painted", .6f), ST(SK_DIRT, NULL, .4f) }, 2 },
    { "wood_ship_hull", N_("Casco de navio de madeira"), N_("Madeira"), "ship hull navio casco wood madeira", "wood_planks", { ST(SK_MOSS, NULL, .3f), ST(SK_GRIME, NULL, .5f), STC(SK_STAINS, .4f, .8f, .82f, .8f) }, 3 },
    { "wood_chest_stylized", N_("Baú de madeira"), N_("Madeira"), "chest baú wood madeira stylized estilizado", "wood_planks", { ST(SK_WEAR, "wood_birch", .45f), ST(SK_GRIME, NULL, .45f) }, 2 },
    // Fabric
    { "leather_worn", N_("Couro gasto"), N_("Tecido"), "leather worn couro gasto", "leather_brown", { ST(SK_WEAR, "suede", .45f), ST(SK_GRIME, NULL, .35f) }, 2 },
    { "leather_dirty", N_("Couro sujo"), N_("Tecido"), "leather dirty couro sujo", "leather_black", { ST(SK_DIRT, NULL, .5f), ST(SK_DUST, NULL, .3f) }, 2 },
    { "leather_seat_old", N_("Banco de couro velho"), N_("Tecido"), "leather seat old banco couro velho", "leather_brown", { ST(SK_WEAR, "leather_brown", .4f), ST(SK_DIRT, NULL, .45f), ST(SK_STAINS, NULL, .35f) }, 3 },
    { "fabric_dirty", N_("Tecido sujo"), N_("Tecido"), "fabric dirty tecido sujo", "fabric_cotton", { ST(SK_DIRT, NULL, .55f), ST(SK_STAINS, NULL, .4f) }, 2 },
    { "fabric_dusty", N_("Tecido empoeirado"), N_("Tecido"), "fabric dusty tecido empoeirado", "fabric_canvas", { ST(SK_DUST, NULL, .55f) }, 1 },
    { "denim_washed", N_("Jeans desbotado"), N_("Tecido"), "denim washed jeans desbotado", "fabric_denim", { STC(SK_WEAR, .5f, .55f, .65f, .78f), ST(SK_DUST, NULL, .2f) }, 2 },
    { "fabric_camouflage", N_("Tecido camuflado"), N_("Tecido"), "camouflage camuflagem fabric tecido military militar", "fabric_canvas", { STC(SK_STAINS, .55f, .25f, .3f, .15f), STC(SK_STAINS, .4f, .4f, .32f, .2f), ST(SK_DIRT, NULL, .3f) }, 3 },
    // Stone
    { "concrete_dirty", N_("Concreto sujo"), N_("Pedra"), "concrete dirty concreto sujo", "concrete", { ST(SK_DIRT, NULL, .55f), ST(SK_LEAKS, NULL, .4f) }, 2 },
    { "concrete_mossy", N_("Concreto com musgo"), N_("Pedra"), "concrete mossy concreto musgo", "concrete_rough", { ST(SK_MOSS, NULL, .5f), ST(SK_GRIME, NULL, .4f) }, 2 },
    { "stone_mossy", N_("Pedra com musgo"), N_("Pedra"), "stone mossy pedra musgo", "slate", { ST(SK_MOSS, NULL, .6f), ST(SK_DIRT, NULL, .35f) }, 2 },
    { "bricks_old", N_("Tijolos velhos"), N_("Pedra"), "bricks old tijolos velhos", "bricks_red", { ST(SK_GRIME, NULL, .5f), ST(SK_MOSS, NULL, .25f), ST(SK_LEAKS, NULL, .3f) }, 3 },
    { "marble_aged", N_("Mármore envelhecido"), N_("Pedra"), "marble aged mármore envelhecido", "marble_white", { ST(SK_GRIME, NULL, .35f), STC(SK_STAINS, .3f, .7f, .62f, .48f) }, 2 },
    // Organic
    { "skin_dirty", N_("Pele suja"), N_("Orgânico"), "skin dirty pele suja", "skin_light", { ST(SK_DIRT, NULL, .4f), STC(SK_STAINS, .3f, .65f, .35f, .3f) }, 2 },
    { "skin_feverish", N_("Pele febril"), N_("Orgânico"), "skin feverish pele febril red vermelha", "skin_light", { STC(SK_STAINS, .5f, .85f, .4f, .38f) }, 1 },
    { "bone_old", N_("Osso velho"), N_("Orgânico"), "bone old osso velho", "bone", { ST(SK_GRIME, NULL, .55f), ST(SK_DIRT, NULL, .35f) }, 2 },
    { "creature_skin", N_("Pele de criatura"), N_("Orgânico"), "creature skin pele criatura alien monster monstro", "scales", { ST(SK_GRIME, NULL, .45f), STC(SK_STAINS, .4f, .55f, .2f, .35f) }, 2 },
    // Misc
    { "ceramic_cracked", N_("Cerâmica rachada"), N_("Diversos"), "ceramic cracked cerâmica rachada", "ceramic", { ST(SK_GRIME, NULL, .45f), ST(SK_SCRATCHES, NULL, .35f) }, 2 },
    { "car_paint_dusty", N_("Pintura automotiva empoeirada"), N_("Diversos"), "car paint dusty pintura automotiva empoeirada", "paint_car_blue", { ST(SK_DUST, NULL, .45f), ST(SK_DIRT, NULL, .3f) }, 2 },
    { "glass_dirty", N_("Vidro sujo"), N_("Diversos"), "glass dirty vidro sujo", "glass_clear", { ST(SK_DUST, NULL, .4f), ST(SK_STAINS, NULL, .3f) }, 2 },
    { "wax_candle", N_("Vela de cera"), N_("Diversos"), "wax candle vela cera", "wax", { ST(SK_LEAKS, NULL, .4f), ST(SK_DUST, NULL, .2f) }, 2 },
    { "cardboard_wet", N_("Papelão molhado"), N_("Diversos"), "cardboard wet papelão molhado", "cardboard", { STC(SK_STAINS, .5f, .45f, .33f, .2f), ST(SK_DIRT, NULL, .35f) }, 2 },
};
// clang-format on
#define SMART_COUNT ((int)(sizeof SMARTS / sizeof SMARTS[0]))

// --- Built-in smart masks -----------------------------------------------------------------------------------------

typedef struct MaskDef {
    const char* id;
    const char* name;
    const char* cat;
    const char* tags;
    SrcDef gen;        // the generator (NULL: none)
    SrcDef proc;       // a procedural breaking it up (NULL: none)
    uint8_t proc_blend;
    float lo, hi;      // levels on the result (0 1: none)
    bool invert;
} MaskDef;

// clang-format off
static const MaskDef MASKS[] = {
    { "edges_worn", N_("Bordas gastas"), N_("Bordas"), "edges worn bordas gastas", S("metal_edge_wear", "amount=.5 contrast=.3"), S("grunge_scratches|noise_fbm", "scale=6"), TBM_MULTIPLY, 0, 1, false },
    { "edges_strong", N_("Bordas fortes"), N_("Bordas"), "edges strong bordas fortes", S("metal_edge_wear", "amount=.7 contrast=.5"), NOSRC, TBM_NORMAL, 0, 1, false },
    { "edges_subtle", N_("Bordas sutis"), N_("Bordas"), "edges subtle bordas sutis", S("metal_edge_wear", "amount=.3 contrast=.2"), S("noise_fbm", "scale=8"), TBM_MULTIPLY, 0, 1, false },
    { "edges_chipped", N_("Bordas lascadas"), N_("Bordas"), "edges chipped bordas lascadas", S("metal_edge_wear", "amount=.6 contrast=.8"), S("noise_cellular", "scale=10"), TBM_MULTIPLY, .3f, .6f, false },
    { "edges_dusty", N_("Bordas empoeiradas"), N_("Bordas"), "edges dusty bordas empoeiradas", S("curvature", "amount=.5"), S("noise_fbm", "scale=6"), TBM_MULTIPLY, 0, 1, false },
    { "edges_blur", N_("Bordas suaves"), N_("Bordas"), "edges blur bordas suaves", S("curvature", "amount=.4 contrast=.1"), NOSRC, TBM_NORMAL, 0, 1, false },
    { "dirt_cavities", N_("Sujeira nas cavidades"), N_("Sujeira"), "dirt cavities sujeira cavidades", S("dirt", "amount=.5 contrast=.3"), S("grunge_dirt|noise_fbm", "scale=6"), TBM_MULTIPLY, 0, 1, false },
    { "dirt_heavy", N_("Sujeira pesada"), N_("Sujeira"), "dirt heavy sujeira pesada", S("dirt", "amount=.8 contrast=.4"), S("grunge_dirt|noise_fbm", "scale=4"), TBM_MULTIPLY, 0, 1, false },
    { "dirt_soft", N_("Sujeira suave"), N_("Sujeira"), "dirt soft sujeira suave", S("dirt", "amount=.35 contrast=.1"), NOSRC, TBM_NORMAL, 0, 1, false },
    { "dirt_spots", N_("Manchas de sujeira"), N_("Sujeira"), "dirt spots manchas sujeira", S("dirt", "amount=.5"), S("grunge_spots|noise_cellular", "scale=6"), TBM_MULTIPLY, .2f, .8f, false },
    { "dirt_ground", N_("Sujeira do chão"), N_("Sujeira"), "ground dirt chão sujeira bottom baixo", S("position_gradient", "axis=2 offset=-.3 contrast=.4"), S("noise_fbm", "scale=6"), TBM_MULTIPLY, 0, 1, true },
    { "dirt_splashes", N_("Respingos de sujeira"), N_("Sujeira"), "dirt splashes respingos", S("position_gradient", "axis=2 offset=-.2 contrast=.6"), S("grunge_spots|noise_white", "scale=8"), TBM_MULTIPLY, .3f, .7f, true },
    { "dust_top", N_("Poeira por cima"), N_("Poeira"), "dust top poeira cima", S("dust", "amount=.5 contrast=.3"), S("noise_fbm", "scale=8"), TBM_MULTIPLY, 0, 1, false },
    { "dust_soft", N_("Poeira suave"), N_("Poeira"), "dust soft poeira suave", S("dust", "amount=.3 contrast=.1"), NOSRC, TBM_NORMAL, 0, 1, false },
    { "dust_occlusion", N_("Poeira na oclusão"), N_("Poeira"), "dust occlusion poeira oclusão", S("ao", "amount=.5"), S("noise_fbm", "scale=8"), TBM_MULTIPLY, 0, 1, false },
    { "dust_surface", N_("Poeira na superfície"), N_("Poeira"), "dust surface poeira superfície", NOSRC, S("noise_fbm", "scale=6 contrast=.4"), TBM_NORMAL, .3f, .9f, false },
    { "rust_cavities", N_("Ferrugem nas cavidades"), N_("Ferrugem"), "rust cavities ferrugem cavidades", S("dirt", "amount=.6 contrast=.3"), S("grunge_rust|noise_fbm", "scale=6"), TBM_MULTIPLY, 0, 1, false },
    { "rust_drips", N_("Escorridos de ferrugem"), N_("Ferrugem"), "rust drips escorridos ferrugem leaks", S("rust_drips", "amount=.6"), S("grunge_leaks|noise_fbm", "scale=4"), TBM_MULTIPLY, 0, 1, false },
    { "rust_surface", N_("Ferrugem na superfície"), N_("Ferrugem"), "rust surface ferrugem superfície", NOSRC, S("grunge_rust|noise_cellular", "scale=6 contrast=.5"), TBM_NORMAL, .35f, .75f, false },
    { "rust_edges", N_("Ferrugem nas bordas"), N_("Ferrugem"), "rust edges ferrugem bordas", S("metal_edge_wear", "amount=.6"), S("grunge_rust|noise_fbm", "scale=6"), TBM_MULTIPLY, 0, 1, false },
    { "moss_from_top", N_("Musgo de cima"), N_("Orgânico"), "moss top musgo cima", S("position_gradient", "axis=2 offset=.2 contrast=.5"), S("noise_fbm", "scale=6"), TBM_MULTIPLY, .2f, .8f, false },
    { "moss_cavities", N_("Musgo nas cavidades"), N_("Orgânico"), "moss cavities musgo cavidades", S("ao", "amount=.6"), S("noise_cellular", "scale=8"), TBM_MULTIPLY, 0, 1, false },
    { "leaks", N_("Vazamentos"), N_("Desgaste"), "leaks vazamentos drips escorridos", NOSRC, S("grunge_leaks|noise_fbm", "scale=4 contrast=.5"), TBM_NORMAL, .3f, .8f, false },
    { "water_drips", N_("Pingos de água"), N_("Desgaste"), "water drips pingos água", S("rust_drips", "amount=.4"), NOSRC, TBM_NORMAL, 0, 1, false },
    { "scratches_surface", N_("Arranhões na superfície"), N_("Desgaste"), "scratches surface arranhões", NOSRC, S("grunge_scratches|noise_perlin", "scale=6 contrast=.6"), TBM_NORMAL, .4f, .9f, false },
    { "scratches_subtle", N_("Arranhões sutis"), N_("Desgaste"), "scratches subtle arranhões sutis", NOSRC, S("grunge_scratches|noise_perlin", "scale=10 contrast=.3"), TBM_NORMAL, .5f, 1, false },
    { "paint_old", N_("Tinta velha"), N_("Desgaste"), "paint old tinta velha", S("metal_edge_wear", "amount=.55"), S("noise_cellular", "scale=8"), TBM_LINEAR_DODGE, .2f, .7f, true },
    { "paint_damaged", N_("Tinta danificada"), N_("Desgaste"), "paint damaged tinta danificada", S("metal_edge_wear", "amount=.7"), S("grunge_spots|noise_cellular", "scale=6"), TBM_LINEAR_DODGE, .25f, .6f, true },
    { "surface_worn", N_("Superfície gasta"), N_("Desgaste"), "surface worn superfície gasta", S("mask_builder", "amount=.5"), S("noise_fbm", "scale=6"), TBM_MULTIPLY, 0, 1, false },
    { "spots", N_("Manchas"), N_("Desgaste"), "spots manchas", NOSRC, S("grunge_spots|noise_cellular", "scale=6 contrast=.6"), TBM_NORMAL, .4f, .8f, false },
    { "stains", N_("Nódoas"), N_("Desgaste"), "stains nódoas", NOSRC, S("grunge_dirt|noise_fbm", "scale=3 contrast=.5"), TBM_NORMAL, .45f, .8f, false },
    { "occlusion_strong", N_("Oclusão forte"), N_("Geral"), "occlusion strong oclusão forte ao", S("ao", "amount=.9 contrast=.5"), NOSRC, TBM_NORMAL, 0, 1, false },
    { "curvature_sharp", N_("Curvatura acentuada"), N_("Geral"), "curvature sharp curvatura acentuada", S("curvature", "amount=.6 contrast=.8"), NOSRC, TBM_NORMAL, 0, 1, false },
    { "light_top", N_("Luz de cima"), N_("Geral"), "light top luz cima", S("light", "angle=45 height=70 contrast=.4"), NOSRC, TBM_NORMAL, 0, 1, false },
    { "gradient_bottom", N_("Gradiente de baixo"), N_("Geral"), "gradient bottom gradiente baixo", S("position_gradient", "axis=2 contrast=.2"), NOSRC, TBM_NORMAL, 0, 1, true },
    { "gradient_top", N_("Gradiente de cima"), N_("Geral"), "gradient top gradiente cima", S("position_gradient", "axis=2 contrast=.2"), NOSRC, TBM_NORMAL, 0, 1, false },
    { "sand_cavities", N_("Areia nas cavidades"), N_("Poeira"), "sand cavities areia cavidades", S("dirt", "amount=.45"), S("noise_white", "scale=32"), TBM_MULTIPLY, 0, 1, false },
    { "oxidation", N_("Oxidação"), N_("Ferrugem"), "oxidation oxidação", S("ao", "amount=.5"), S("grunge_rust|noise_fbm", "scale=4"), TBM_MULTIPLY, .1f, .9f, false },
    { "fibers", N_("Fibras"), N_("Geral"), "fibers fibras", NOSRC, S("wood_fibers|noise_perlin", "scale=12 contrast=.5"), TBM_NORMAL, .4f, .9f, false },
    { "crumples", N_("Amassados"), N_("Geral"), "crumples amassados", NOSRC, S("noise_perlin", "scale=6 contrast=.5"), TBM_NORMAL, .3f, .8f, false },
};
// clang-format on
#define MASK_COUNT ((int)(sizeof MASKS / sizeof MASKS[0]))

// --- Built-in brushes ---------------------------------------------------------------------------------------------

typedef struct BrushDef {
    const char* id;
    const char* name;
    const char* cat;
    const char* tags;
    float size, flow, opacity, hardness, spacing;
    const char* alpha; // built-in alpha id ("" round)
    float size_j, flow_j, angle_j, pos_j;
    bool follow;
} BrushDef;

// clang-format off
static const BrushDef BRUSHES[] = {
    { "basic_hard", N_("Básico duro"), N_("Básico"), "basic hard básico duro", 30, 1, 1, .95f, .1f, "", 0, 0, 0, 0, false },
    { "basic_soft", N_("Básico suave"), N_("Básico"), "basic soft básico suave", 40, 1, 1, .1f, .1f, "", 0, 0, 0, 0, false },
    { "airbrush", N_("Aerógrafo"), N_("Básico"), "airbrush aerógrafo spray", 60, .08f, 1, 0, .05f, "", 0, 0, 0, 0, false },
    { "basic_square", N_("Quadrado"), N_("Básico"), "square quadrado", 30, 1, 1, 1, .15f, "square", 0, 0, 0, 0, false },
    { "dots", N_("Pontos"), N_("Básico"), "dots pontos", 12, 1, 1, .9f, 2.0f, "", .4f, .3f, 0, 1.5f, false },
    { "spray_dirt", N_("Spray de sujeira"), N_("Sujeira"), "spray dirt sujeira", 60, .5f, 1, .5f, .3f, "spray_1", .3f, .4f, 1, .2f, false },
    { "grunge_dirt", N_("Grunge de sujeira"), N_("Sujeira"), "grunge dirt sujeira", 80, .6f, 1, .5f, .4f, "grunge_1", .2f, .3f, 1, .1f, false },
    { "stain_soft", N_("Mancha suave"), N_("Sujeira"), "stain mancha", 90, .4f, 1, .3f, .5f, "stain_1", .3f, .2f, 1, .1f, false },
    { "splatter", N_("Respingos"), N_("Sujeira"), "splatter respingos splat", 70, 1, 1, .8f, .8f, "splat_1", .5f, .2f, 1, .5f, false },
    { "scratches", N_("Arranhões"), N_("Desgaste"), "scratches arranhões", 60, .8f, 1, .8f, .6f, "scratch_1", .3f, .2f, .3f, .2f, false },
    { "cracks", N_("Rachaduras"), N_("Desgaste"), "cracks rachaduras", 80, 1, 1, .9f, 1.0f, "crack_1", .3f, 0, 1, .2f, false },
    { "chalk", N_("Giz"), N_("Artístico"), "chalk giz", 25, .7f, 1, .6f, .08f, "chalk_1", .1f, .3f, .5f, .05f, false },
    { "brush_bristles", N_("Cerdas"), N_("Artístico"), "bristles cerdas paint pintura", 35, .8f, 1, .6f, .05f, "bristles_1", 0, .2f, 0, 0, true },
    { "pencil", N_("Lápis"), N_("Artístico"), "pencil lápis", 4, 1, 1, .9f, .05f, "", 0, 0, 0, 0, false },
    { "marker", N_("Marcador"), N_("Artístico"), "marker marcador", 14, .9f, .8f, .8f, .05f, "square", 0, 0, 0, 0, true },
    { "stitches", N_("Costuras"), N_("Padrão"), "stitches costuras seam", 10, 1, 1, .9f, 1.6f, "stitch", 0, 0, 0, 0, true },
    { "rivets", N_("Rebites"), N_("Padrão"), "rivets rebites bolts parafusos", 10, 1, 1, .95f, 3.0f, "bolt", 0, 0, 0, 0, false },
    { "star_stamp", N_("Carimbo de estrela"), N_("Padrão"), "star estrela stamp carimbo", 30, 1, 1, 1, 2.0f, "star_5", 0, 0, 0, 0, false },
    { "hexagons", N_("Hexágonos"), N_("Padrão"), "hexagon hexágono", 20, 1, 1, 1, 1.2f, "hexagon", 0, 0, 0, 0, false },
    { "leaks", N_("Escorridos"), N_("Desgaste"), "leaks escorridos drip", 40, .7f, 1, .5f, .3f, "drip_1", .2f, .2f, 0, 0, false },
    { "fingerprint", N_("Digitais"), N_("Orgânico"), "fingerprint digital", 30, .8f, 1, .7f, 2.0f, "fingerprint", .2f, 0, 1, .5f, false },
    { "skin_pores", N_("Poros"), N_("Orgânico"), "pores poros skin pele", 50, .5f, 1, .4f, .4f, "pores_1", .2f, .2f, 1, .2f, false },
    { "rope", N_("Corda"), N_("Padrão"), "rope corda", 16, 1, 1, .9f, .5f, "rope", 0, 0, 0, 0, true },
    { "noise_breakup", N_("Quebra com ruído"), N_("Básico"), "noise ruído breakup quebra", 70, .6f, 1, .4f, .3f, "noise_1", .2f, .3f, 1, .1f, false },
    { "dry_brush", N_("Pincel seco"), N_("Artístico"), "dry brush pincel seco", 40, .5f, 1, .5f, .05f, "bristles_2", 0, .3f, 0, 0, true },
};
// clang-format on
#define BRUSH_COUNT ((int)(sizeof BRUSHES / sizeof BRUSHES[0]))

// --- Alphas (made by code: texlib_alpha.c) ---
int texlib_alpha_count(void);
const char* texlib_alpha_id(int i);
const char* texlib_alpha_name(int i);
const char* texlib_alpha_category(int i);
const char* texlib_alpha_tags(int i);
bool texlib_alpha_make(int i, TexImage* out);
int texlib_alpha_find(const char* id);

// --- The list -----------------------------------------------------------------------------------------------------

static TexAsset* g_assets;
static int g_count, g_cap;
static bool g_ready;
static char g_user_dir[1024];
static TexImage* g_alpha_cache; // per asset (alphas)
static bool* g_alpha_made;
static int g_alpha_cap;

static const char* TYPE_NAMES[TAT_COUNT] = { N_("Materiais"), N_("Materiais inteligentes"), N_("Máscaras inteligentes"),
                                             N_("Alphas"), N_("Pincéis"), N_("Geradores"), N_("Procedurais"),
                                             N_("Filtros"), N_("Texturas") };
const char* texasset_type_name(int type) { return type >= 0 && type < TAT_COUNT ? TYPE_NAMES[type] : ""; }

static const char* TYPE_DIRS[TAT_COUNT] = { "materials", "smart-materials", "smart-masks", "alphas", "brushes", "", "", "", "textures" };
static const char* TYPE_EXT[TAT_COUNT] = { ".tlmat", ".tlsmat", ".tlsmask", "", ".tlbrush", "", "", "", "" };

static TexAsset* push(void) {
    if (g_count == g_cap) {
        int c = g_cap ? g_cap * 2 : 512;
        TexAsset* n = realloc(g_assets, sizeof *n * (size_t)c);
        if (!n) return NULL;
        g_assets = n;
        g_cap = c;
    }
    TexAsset* a = &g_assets[g_count++];
    memset(a, 0, sizeof *a);
    return a;
}

static void add_builtin(int type, const char* id, const char* name, const char* cat, const char* tags, int def) {
    TexAsset* a = push();
    if (!a) return;
    snprintf(a->id, sizeof a->id, "builtin:%s", id);
    snprintf(a->name, sizeof a->name, "%s", name);
    snprintf(a->category, sizeof a->category, "%s", cat);
    snprintf(a->tags, sizeof a->tags, "%s", tags ? tags : "");
    a->type = (uint8_t)type;
    a->builtin = true;
    a->def = def;
}

// The folder's path (made only when something is saved there: reading a missing folder lists nothing)
const char* texlib_user_dir(void) {
    if (!g_user_dir[0]) {
        char base[900];
        if (tl_config_dir(base, sizeof base)) snprintf(g_user_dir, sizeof g_user_dir, "%s\\Library\\Texturing", base);
    }
    return g_user_dir;
}

static const char* ensure_user_dir(void) {
    const char* dir = texlib_user_dir();
    if (!dir[0]) return dir;
    char parent[1024];
    snprintf(parent, sizeof parent, "%s", dir);
    char* sep = strrchr(parent, '\\');
    if (sep) {
        *sep = '\0';
        io_make_dir(parent); // ...\Library
    }
    io_make_dir(dir);
    for (int t = 0; t < TAT_COUNT; t++) {
        if (!TYPE_DIRS[t][0]) continue;
        char d[1100];
        snprintf(d, sizeof d, "%s\\%s", dir, TYPE_DIRS[t]);
        io_make_dir(d);
    }
    return dir;
}

typedef struct ScanCtx {
    int type;
    const char* dir;
} ScanCtx;

static bool ends_with(const char* s, const char* e) {
    size_t n = strlen(s), m = strlen(e);
    if (m > n) return false;
    for (size_t i = 0; i < m; i++)
        if (tolower((unsigned char)s[n - m + i]) != tolower((unsigned char)e[i])) return false;
    return true;
}

static void scan_file(void* user, const char* name) {
    ScanCtx* c = user;
    bool image = c->type == TAT_ALPHA || c->type == TAT_TEXTURE;
    if (image ? !(ends_with(name, ".png") || ends_with(name, ".jpg") || ends_with(name, ".jpeg"))
              : !ends_with(name, TYPE_EXT[c->type]))
        return;
    TexAsset* a = push();
    if (!a) return;
    snprintf(a->id, sizeof a->id, "user:%s/%s", TYPE_DIRS[c->type], name);
    snprintf(a->name, sizeof a->name, "%s", name);
    char* dot = strrchr(a->name, '.');
    if (dot) *dot = '\0';
    snprintf(a->category, sizeof a->category, "%s", N_("Do usuário"));
    snprintf(a->tags, sizeof a->tags, "%s user usuário", a->name);
    snprintf(a->path, sizeof a->path, "%s\\%s", c->dir, name);
    a->type = (uint8_t)c->type;
    a->builtin = false;
}

void texlib_refresh(void) {
    g_count = 0;
    for (int i = 0; i < MAT_COUNT; i++) add_builtin(TAT_MATERIAL, MATS[i].id, MATS[i].name, MATS[i].cat, MATS[i].tags, i);
    for (int i = 0; i < SMART_COUNT; i++)
        add_builtin(TAT_SMART_MATERIAL, SMARTS[i].id, SMARTS[i].name, SMARTS[i].cat, SMARTS[i].tags, i);
    for (int i = 0; i < MASK_COUNT; i++) add_builtin(TAT_SMART_MASK, MASKS[i].id, MASKS[i].name, MASKS[i].cat, MASKS[i].tags, i);
    for (int i = 0; i < texlib_alpha_count(); i++)
        add_builtin(TAT_ALPHA, texlib_alpha_id(i), texlib_alpha_name(i), texlib_alpha_category(i), texlib_alpha_tags(i), i);
    for (int i = 0; i < BRUSH_COUNT; i++) add_builtin(TAT_BRUSH, BRUSHES[i].id, BRUSHES[i].name, BRUSHES[i].cat, BRUSHES[i].tags, i);
    for (int i = 0; i < texgen_count(); i++) {
        const TexGenDef* d = texgen_def(i);
        if (!d) continue;
        int type = d->kind == TEXGEN_GENERATOR ? TAT_GENERATOR : d->kind == TEXGEN_PROCEDURAL ? TAT_PROCEDURAL : TAT_FILTER;
        TexAsset* a = push();
        if (!a) break;
        snprintf(a->id, sizeof a->id, "texgen:%s", d->id);
        snprintf(a->name, sizeof a->name, "%s", d->name_msgid);
        snprintf(a->category, sizeof a->category, "%s", d->category ? d->category : "");
        snprintf(a->tags, sizeof a->tags, "%s", d->id);
        a->type = (uint8_t)type;
        a->builtin = true;
        a->def = i;
    }
    const char* dir = texlib_user_dir();
    for (int t = 0; dir[0] && t < TAT_COUNT; t++) {
        if (!TYPE_DIRS[t][0]) continue;
        char d[1100];
        snprintf(d, sizeof d, "%s\\%s", dir, TYPE_DIRS[t]);
        ScanCtx c = { t, d };
        tl_list_dir(d, scan_file, &c);
    }
    // the alpha images' cache follows the list
    free(g_alpha_cache);
    free(g_alpha_made);
    g_alpha_cache = calloc((size_t)(g_count ? g_count : 1), sizeof *g_alpha_cache);
    g_alpha_made = calloc((size_t)(g_count ? g_count : 1), sizeof *g_alpha_made);
    g_alpha_cap = g_count;
    g_ready = true;
}

static void ensure(void) {
    if (!g_ready) texlib_refresh();
}

int texlib_count(void) {
    ensure();
    return g_count;
}

const TexAsset* texlib_get(int i) {
    ensure();
    return i >= 0 && i < g_count ? &g_assets[i] : NULL;
}

int texlib_find(const char* id) {
    ensure();
    for (int i = 0; id && i < g_count; i++)
        if (strcmp(g_assets[i].id, id) == 0) return i;
    return -1;
}

int texlib_builtin_count(int type) {
    ensure();
    int n = 0;
    for (int i = 0; i < g_count; i++) n += g_assets[i].builtin && g_assets[i].type == type;
    return n;
}

static char fold(unsigned char c) {
    return (char)tolower(c);
}

// Lowercase ASCII with the common accents of pt/es dropped (UTF-8 two-byte sequences of Latin-1).
static void normalize(const char* s, char* out, size_t cap) {
    size_t k = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p && k + 1 < cap; p++) {
        unsigned char c = *p;
        if (c == 0xC3 && p[1]) {
            unsigned char d = p[1] | 0x20;
            char m = 0;
            if (d >= 0xa0 && d <= 0xa5) m = 'a';
            else if (d == 0xa7) m = 'c';
            else if (d >= 0xa8 && d <= 0xab) m = 'e';
            else if (d >= 0xac && d <= 0xaf) m = 'i';
            else if (d == 0xb1) m = 'n';
            else if (d >= 0xb2 && d <= 0xb6) m = 'o';
            else if (d >= 0xb9 && d <= 0xbc) m = 'u';
            if (m) {
                out[k++] = m;
                p++;
                continue;
            }
        }
        out[k++] = fold(c);
    }
    out[k] = '\0';
}

bool texlib_match(const TexAsset* a, const char* search, int type, const char* category) {
    if (type >= 0 && a->type != type) return false;
    if (category && category[0] && strcmp(a->category, category) != 0) return false;
    if (!search || !search[0]) return true;
    char hay[512], q[256];
    char nm[200];
    snprintf(nm, sizeof nm, "%s %s %s %s", tr(a->name), a->name, tr(a->category), a->tags);
    normalize(nm, hay, sizeof hay);
    normalize(search, q, sizeof q);
    for (char* w = strtok(q, " "); w; w = strtok(NULL, " "))
        if (!strstr(hay, w)) return false;
    return true;
}

int texlib_categories(int type, const char** out, int cap) {
    ensure();
    int n = 0;
    for (int i = 0; i < g_count; i++) {
        if (g_assets[i].type != type) continue;
        bool have = false;
        for (int k = 0; k < n && !have; k++) have = strcmp(out[k], g_assets[i].category) == 0;
        if (!have && n < cap) out[n++] = g_assets[i].category;
    }
    return n;
}

// --- Sources ------------------------------------------------------------------------------------------------------

// The first id of "a|b|c" texgen knows (NULL: none).
static const TexGenDef* pick_gen(const char* ids) {
    if (!ids) return NULL;
    char buf[160];
    snprintf(buf, sizeof buf, "%s", ids);
    for (char* t = strtok(buf, "|"); t; t = strtok(NULL, "|")) {
        const TexGenDef* d = texpaint_gen_find(t);
        if (d) return d;
    }
    return texgen_find("fractal_sum");
}

static void apply_params(const TexGenDef* d, float params[][4], const char* spec) {
    float flat[TEX_MAX_PARAMS * 4];
    memset(flat, 0, sizeof flat);
    if (d->param_count <= TEX_MAX_PARAMS) texgen_params_default(d, flat);
    memcpy(params, flat, sizeof flat);
    if (!spec) return;
    char buf[200];
    snprintf(buf, sizeof buf, "%s", spec);
    for (char* t = strtok(buf, " "); t; t = strtok(NULL, " ")) {
        char* eq = strchr(t, '=');
        if (!eq) continue;
        *eq = '\0';
        // the recipes' names, then what texgen.c calls them ("amount" is a generator's "level" or a grunge's
        // "coverage", "axis" the dust's "direction"...)
        static const char* const ALIAS[][3] = { { "amount", "level", "coverage" }, { "axis", "direction", NULL },
                                                { "height", "elevation", NULL },   { "angle", "azimuth", NULL } };
        const char* names[3] = { t, NULL, NULL };
        for (size_t a = 0; a < sizeof ALIAS / sizeof ALIAS[0]; a++)
            if (strcmp(t, ALIAS[a][0]) == 0) {
                names[1] = ALIAS[a][1];
                names[2] = ALIAS[a][2];
            }
        int at = -1;
        for (int k = 0; k < 3 && at < 0 && names[k]; k++) at = texgen_param_index(d, names[k]);
        if (at >= 0 && at < TEX_MAX_PARAMS) params[at][0] = strtof(eq + 1, NULL);
    }
}

static void texsource_tint_white(TexSource* s) { s->value[0] = s->value[1] = s->value[2] = 1.0f; }

static void set_proc(TexSource* s, const SrcDef* sd, unsigned seed) {
    const TexGenDef* d = pick_gen(sd->gen);
    if (!d) {
        s->kind = TSRC_UNIFORM;
        return;
    }
    s->kind = TSRC_PROCEDURAL;
    snprintf(s->gen, sizeof s->gen, "%s", d->id);
    apply_params(d, s->params, sd->params);
    s->seed = seed;
}

static void mat_fill(const MatDef* m, TexFill* f) {
    texfill_default(f);
    f->projection = m->tri ? TPROJ_TRIPLANAR : TPROJ_UV;
    f->scale[0] = f->scale[1] = m->scale > 0 ? m->scale : 1.0f;
    snprintf(f->material, sizeof f->material, "builtin:%s", m->id);
    unsigned seed = 7;
    for (const char* p = m->id; *p; p++) seed = seed * 31u + (unsigned char)*p;
    TexSource* bc = &f->src[TCH_BASE_COLOR];
    texsource_uniform(bc, m->c1[0], m->c1[1], m->c1[2]);
    if (m->csrc.gen) {
        set_proc(bc, &m->csrc, seed);
        bc->ramp = true;
        memcpy(bc->value, m->c1, sizeof m->c1);
        memcpy(bc->value2, m->c2, sizeof m->c2);
    }
    texsource_uniform(&f->src[TCH_METALLIC], m->metal, m->metal, m->metal);
    TexSource* r = &f->src[TCH_ROUGHNESS];
    texsource_uniform(r, m->r1, m->r1, m->r1);
    if (m->rsrc.gen) {
        set_proc(r, &m->rsrc, seed + 1);
        r->ramp = true;
        r->value[0] = r->value[1] = r->value[2] = m->r1;
        r->value2[0] = r->value2[1] = r->value2[2] = m->r2;
    }
    if (m->hamp > 0 && m->hsrc.gen) {
        TexSource* h = &f->src[TCH_HEIGHT];
        texsource_uniform(h, 0, 0, 0);
        set_proc(h, &m->hsrc, seed + 2);
        h->ramp = true;
        h->value[0] = h->value[1] = h->value[2] = -m->hamp * 0.5f;
        h->value2[0] = h->value2[1] = h->value2[2] = m->hamp * 0.5f;
    } else {
        texsource_uniform(&f->src[TCH_HEIGHT], 0, 0, 0);
    }
    if (m->emis[0] > 0 || m->emis[1] > 0 || m->emis[2] > 0) texsource_uniform(&f->src[TCH_EMISSIVE], m->emis[0], m->emis[1], m->emis[2]);
    else texsource_uniform(&f->src[TCH_EMISSIVE], 0, 0, 0);
    if (m->coat > 0) {
        texsource_uniform(&f->src[TCH_COAT], m->coat, m->coat, m->coat);
        texsource_uniform(&f->src[TCH_COAT_ROUGHNESS], 0.05f, 0.05f, 0.05f);
    }
    if (m->sheen > 0) {
        texsource_uniform(&f->src[TCH_SHEEN], m->sheen, m->sheen, m->sheen);
        texsource_uniform(&f->src[TCH_SHEEN_COLOR], 1, 1, 1);
    }
    if (m->sss > 0) texsource_uniform(&f->src[TCH_SCATTERING], m->sss, m->sss, m->sss);
    if (m->trans > 0) texsource_uniform(&f->src[TCH_TRANSMISSION], m->trans, m->trans, m->trans);
    texsource_uniform(&f->src[TCH_OPACITY], m->opacity, m->opacity, m->opacity);
    texsource_uniform(&f->src[TCH_AO], 1, 1, 1);
    texsource_uniform(&f->src[TCH_SPECULAR], 0.5f, 0.5f, 0.5f);
}

static const MatDef* mat_find(const char* id) {
    for (int i = 0; id && i < MAT_COUNT; i++)
        if (strcmp(MATS[i].id, id) == 0) return &MATS[i];
    return &MATS[0];
}

// --- Loading ------------------------------------------------------------------------------------------------------

static FILE* open_user(const TexAsset* a, int type) {
    FILE* f = tl_fopen(a->path, "rb");
    if (!f) return NULL;
    char head[64] = "";
    if (!fgets(head, sizeof head, f)) {
        fclose(f);
        return NULL;
    }
    int t = -1, v = 0;
    if (sscanf(head, "TLTEXLIB %d %d", &t, &v) != 2 || t != type || v != 1) {
        fclose(f);
        return NULL;
    }
    return f;
}

bool texlib_load_fill(const TexAsset* a, TexFill* out) {
    if (!a || a->type != TAT_MATERIAL) return false;
    if (a->builtin) {
        mat_fill(&MATS[a->def], out);
        return true;
    }
    FILE* f = open_user(a, TAT_MATERIAL);
    if (!f) return false;
    char* line = NULL;
    size_t cap = 0;
    TexEffect* fx = NULL;
    int n = 0;
    bool ok = texio_read_effects(f, &line, &cap, &fx, &n) && n == 1 && fx[0].type == TFX_FILL;
    if (ok) *out = fx[0].fill;
    // images packed with the material (an imported PBR material, texpbr.h) are named by file alone: next to it
    for (int c = 0; ok && c < TCH_COUNT; c++) {
        TexSource* s = &out->src[c];
        if (s->kind != TSRC_IMAGE || !s->image[0] || strchr(s->image, '/') || strchr(s->image, '\\') || strchr(s->image, ':'))
            continue;
        char dir[1024];
        snprintf(dir, sizeof dir, "%s", a->path);
        char* cut = NULL;
        for (char* q = dir; *q; q++)
            if (*q == '/' || *q == '\\') cut = q;
        if (!cut) continue;
        cut[1] = '\0';
        char full[TL_IMAGE_PATH_LEN];
        snprintf(full, sizeof full, "%s%s", dir, s->image);
        snprintf(s->image, sizeof s->image, "%s", full);
    }
    for (int i = 0; i < n; i++) texeffect_free(&fx[i]);
    free(fx);
    free(line);
    fclose(f);
    return ok;
}

// A layer filled with a material (by id) and a mask stack built for a weathering step.
static void step_layer(TexPaintData* d, TexLayer* l, const StepDef* st, int k) {
    static const char* NAMES[] = { N_("Desgaste de borda"), N_("Sujeira"), N_("Poeira"), N_("Ferrugem"), N_("Encardido"),
                                   N_("Arranhões"), N_("Escorridos"), N_("Musgo"), N_("Pátina"), N_("Manchas"), N_("Tinta") };
    texlayer_init(l, TLT_FILL, texpaint_new_uid(d), tr(NAMES[st->kind < 11 ? st->kind : 0]));
    l->depth = 1;
    l->content = calloc(1, sizeof *l->content);
    if (!l->content) return;
    l->content_count = 1;
    TexEffect* e = &l->content[0];
    texeffect_init(e, TFX_FILL, texpaint_new_uid(d));
    TexFill* f = &e->fill;
    bool custom = st->color[0] > 0 || st->color[1] > 0 || st->color[2] > 0;
    const char* mat = st->mat;
    float col[3] = { 0, 0, 0 }, rough = 0.8f, metal = 0.0f, height = 0.0f;
    switch (st->kind) {
    case SK_DIRT: col[0] = .2f, col[1] = .16f, col[2] = .12f, rough = .9f; break;
    case SK_DUST: col[0] = .7f, col[1] = .68f, col[2] = .63f, rough = .95f; break;
    case SK_RUST: mat = "iron_raw", col[0] = .42f, col[1] = .2f, col[2] = .09f, rough = .9f, height = .01f; break;
    case SK_GRIME: col[0] = .08f, col[1] = .07f, col[2] = .06f, rough = .7f; break;
    case SK_SCRATCHES: col[0] = col[1] = col[2] = .8f, rough = .25f, metal = 1.0f; break;
    case SK_LEAKS: col[0] = .3f, col[1] = .22f, col[2] = .14f, rough = .6f; break;
    case SK_MOSS: mat = "moss"; break;
    case SK_PATINA: col[0] = .35f, col[1] = .62f, col[2] = .5f, rough = .75f; break;
    case SK_STAINS: col[0] = .3f, col[1] = .25f, col[2] = .2f, rough = .6f; break;
    default: break;
    }
    if (mat && st->kind != SK_RUST) mat_fill(mat_find(mat), f);
    else {
        texfill_default(f);
        if (custom) memcpy(col, st->color, sizeof col);
        TexSource* bc = &f->src[TCH_BASE_COLOR];
        texsource_uniform(bc, col[0], col[1], col[2]);
        if (st->kind == SK_RUST) { // rust: two browns by a grunge
            SrcDef sd = { "grunge_rust|noise_fbm", "scale=6" };
            set_proc(bc, &sd, 101u + (unsigned)k);
            bc->ramp = true;
            bc->value[0] = .45f, bc->value[1] = .22f, bc->value[2] = .1f;
            bc->value2[0] = .25f, bc->value2[1] = .1f, bc->value2[2] = .04f;
        }
        texsource_uniform(&f->src[TCH_ROUGHNESS], rough, rough, rough);
        texsource_uniform(&f->src[TCH_METALLIC], metal, metal, metal);
        if (height != 0) texsource_uniform(&f->src[TCH_HEIGHT], height, height, height);
    }
    if (custom && mat) texsource_uniform(&f->src[TCH_BASE_COLOR], st->color[0], st->color[1], st->color[2]);
    // the mask: a generator and a procedural breaking it up, levels from the amount
    l->has_mask = true;
    l->mask_on = true;
    l->mask_bg = 0;
    int nm = 0;
    TexEffect fx[4];
    SrcDef gen = NOSRC, proc = NOSRC;
    bool invert = false;
    switch (st->kind) {
    case SK_WEAR: gen = (SrcDef){ "metal_edge_wear", "amount=.6 contrast=.4" }, proc = (SrcDef){ "grunge_scratches|noise_fbm", "scale=6" }; break;
    case SK_PAINT: gen = (SrcDef){ "metal_edge_wear", "amount=.6 contrast=.6" }, proc = (SrcDef){ "noise_cellular", "scale=8" }, invert = true; break;
    case SK_DIRT: gen = (SrcDef){ "dirt", "amount=.5 contrast=.3" }, proc = (SrcDef){ "grunge_dirt|noise_fbm", "scale=6" }; break;
    case SK_DUST: gen = (SrcDef){ "dust", "amount=.5" }, proc = (SrcDef){ "noise_fbm", "scale=8" }; break;
    case SK_RUST: gen = (SrcDef){ "dirt", "amount=.6" }, proc = (SrcDef){ "grunge_rust|noise_cellular", "scale=6" }; break;
    case SK_GRIME: gen = (SrcDef){ "ao", "amount=.6" }, proc = (SrcDef){ "grunge_dirt|noise_fbm", "scale=4" }; break;
    case SK_SCRATCHES: proc = (SrcDef){ "grunge_scratches|noise_perlin", "scale=6 contrast=.6" }; break;
    case SK_LEAKS: gen = (SrcDef){ "rust_drips", "amount=.6" }, proc = (SrcDef){ "grunge_leaks|noise_fbm", "scale=4" }; break;
    case SK_MOSS: gen = (SrcDef){ "position_gradient", "axis=2 offset=.2 contrast=.5" }, proc = (SrcDef){ "noise_fbm", "scale=6" }; break;
    case SK_PATINA: gen = (SrcDef){ "dirt", "amount=.6" }, proc = (SrcDef){ "noise_fbm", "scale=6" }; break;
    case SK_STAINS: proc = (SrcDef){ "grunge_spots|noise_cellular", "scale=4 contrast=.5" }; break;
    default: break;
    }
    // the step's amount drives one threshold, the generator's level (Substance's smart materials expose it the same way):
    // a fixed level followed by a cutting Levels left the masks black on meshes without deep cavities
    float a = st->amount <= 0 ? 0.5f : st->amount;
    if (gen.gen) {
        texeffect_init(&fx[nm], TFX_GENERATOR, texpaint_new_uid(d));
        const TexGenDef* gd = pick_gen(gen.gen);
        if (gd) {
            snprintf(fx[nm].gen, sizeof fx[nm].gen, "%s", gd->id);
            apply_params(gd, fx[nm].params, gen.params);
            int li = texgen_param_index(gd, "level");
            if (li >= 0 && li < TEX_MAX_PARAMS) fx[nm].params[li][0] = fminf(0.95f, 0.45f + 0.5f * a);
        }
        fx[nm].seed = 11u + (unsigned)k;
        nm++;
    }
    if (proc.gen) {
        texeffect_init(&fx[nm], TFX_FILL, texpaint_new_uid(d));
        set_proc(&fx[nm].fill.src[0], &proc, 23u + (unsigned)k);
        texsource_tint_white(&fx[nm].fill.src[0]); // a mask's fill reads its first source: the gray of the default fill halved it
        fx[nm].blend = gen.gen ? TBM_MULTIPLY : TBM_NORMAL;
        // rust, patina, dirt and grime also come as patches on the open surface (Substance's smart materials do):
        // the grunge lightens the cavities' mask instead of only breaking it up
        float patches = st->kind == SK_RUST ? 0.6f : st->kind == SK_PATINA ? 0.55f : st->kind == SK_DIRT ? 0.4f
                      : st->kind == SK_GRIME ? 0.4f : 0.0f;
        if (gen.gen && patches > 0.0f) {
            fx[nm].blend = TBM_LIGHTEN;
            fx[nm].opacity = patches;
        }
        nm++;
    }
    // amount: levels bring the mask up (more amount: more of the surface)
    texeffect_init(&fx[nm], TFX_LEVELS, texpaint_new_uid(d));
    fx[nm].levels[0] = 0.0f;
    fx[nm].levels[1] = fmaxf(0.3f, 1.0f - 0.55f * a);
    nm++;
    if (invert) {
        texeffect_init(&fx[nm], TFX_LEVELS, texpaint_new_uid(d));
        fx[nm].levels[3] = 1.0f;
        fx[nm].levels[4] = 0.0f; // out range flipped: an inversion
        nm++;
    }
    l->mask = calloc((size_t)nm, sizeof *l->mask);
    if (l->mask) {
        memcpy(l->mask, fx, sizeof fx[0] * (size_t)nm);
        l->mask_count = nm;
    }
}

bool texlib_load_layers(const TexAsset* a, TexPaintData* d, TexLayer** layers, int* count) {
    *layers = NULL;
    *count = 0;
    if (!a || a->type != TAT_SMART_MATERIAL) return false;
    if (a->builtin) {
        const SmartDef* sm = &SMARTS[a->def];
        int n = 2 + sm->nsteps; // folder, base, steps
        TexLayer* l = calloc((size_t)n, sizeof *l);
        if (!l) return false;
        texlayer_init(&l[0], TLT_FOLDER, texpaint_new_uid(d), tr(sm->name));
        snprintf(l[0].source, sizeof l[0].source, "%s", a->id);
        // the outline lists the top first: steps from the last to the first, then the base
        for (int s = 0; s < sm->nsteps; s++) step_layer(d, &l[1 + (sm->nsteps - 1 - s)], &sm->steps[s], s);
        TexLayer* base = &l[n - 1];
        texlayer_init(base, TLT_FILL, texpaint_new_uid(d), tr(mat_find(sm->base)->name));
        base->depth = 1;
        base->content = calloc(1, sizeof *base->content);
        if (base->content) {
            base->content_count = 1;
            texeffect_init(&base->content[0], TFX_FILL, texpaint_new_uid(d));
            mat_fill(mat_find(sm->base), &base->content[0].fill);
        }
        *layers = l;
        *count = n;
        return true;
    }
    FILE* f = open_user(a, TAT_SMART_MATERIAL);
    if (!f) return false;
    char* line = NULL;
    size_t cap = 0;
    bool ok = texio_read_layers(f, &line, &cap, layers, count);
    free(line);
    fclose(f);
    if (!ok) return false;
    // new uids (a smart material can be put many times)
    for (int i = 0; i < *count; i++) {
        TexLayer* l = &(*layers)[i];
        l->uid = texpaint_new_uid(d);
        for (int e = 0; e < l->content_count; e++) l->content[e].uid = texpaint_new_uid(d);
        for (int e = 0; e < l->mask_count; e++) l->mask[e].uid = texpaint_new_uid(d);
    }
    return true;
}

bool texlib_load_mask(const TexAsset* a, TexPaintData* d, TexEffect** fx, int* count, int* bg) {
    *fx = NULL;
    *count = 0;
    *bg = 0;
    if (!a || a->type != TAT_SMART_MASK) return false;
    if (a->builtin) {
        const MaskDef* m = &MASKS[a->def];
        TexEffect* e = calloc(4, sizeof *e);
        if (!e) return false;
        int n = 0;
        if (m->gen.gen) {
            texeffect_init(&e[n], TFX_GENERATOR, texpaint_new_uid(d));
            const TexGenDef* gd = pick_gen(m->gen.gen);
            if (gd) {
                snprintf(e[n].gen, sizeof e[n].gen, "%s", gd->id);
                apply_params(gd, e[n].params, m->gen.params);
            }
            n++;
        }
        if (m->proc.gen) {
            texeffect_init(&e[n], TFX_FILL, texpaint_new_uid(d));
            set_proc(&e[n].fill.src[0], &m->proc, 5u + (unsigned)a->def);
            texsource_tint_white(&e[n].fill.src[0]);
            e[n].blend = m->gen.gen ? m->proc_blend : TBM_NORMAL;
            n++;
        }
        if (m->lo != 0 || m->hi != 1 || m->invert) {
            texeffect_init(&e[n], TFX_LEVELS, texpaint_new_uid(d));
            e[n].levels[0] = m->lo;
            e[n].levels[1] = m->hi;
            if (m->invert) {
                e[n].levels[3] = 1.0f;
                e[n].levels[4] = 0.0f;
            }
            n++;
        }
        *fx = e;
        *count = n;
        return true;
    }
    FILE* f = open_user(a, TAT_SMART_MASK);
    if (!f) return false;
    char* line = NULL;
    size_t cap = 0;
    if (fscanf(f, "bg %d\n", bg) != 1) *bg = 0;
    bool ok = texio_read_effects(f, &line, &cap, fx, count);
    free(line);
    fclose(f);
    for (int i = 0; ok && i < *count; i++) (*fx)[i].uid = texpaint_new_uid(d);
    return ok;
}

const TexImage* texlib_alpha_image(const TexAsset* a) {
    if (!a || a->type != TAT_ALPHA) return NULL;
    int i;
    if (a >= g_assets && a < g_assets + g_count) i = (int)(a - g_assets);
    else { // a copy (the asset database resolves into its own TexAsset): the list's entry by id
        i = texlib_find(a->id);
        if (i < 0) return NULL;
        a = &g_assets[i];
    }
    if (i < 0 || i >= g_alpha_cap) return NULL;
    if (g_alpha_made[i]) return g_alpha_cache[i].data ? &g_alpha_cache[i] : NULL;
    g_alpha_made[i] = true;
    if (a->builtin) {
        texlib_alpha_make(a->def, &g_alpha_cache[i]);
    } else {
        int w = 0, h = 0;
        char err[128];
        uint8_t* rgba = png_read_rgba(a->path, &w, &h, err, sizeof err);
        if (rgba && teximage_alloc(&g_alpha_cache[i], w, h, 1))
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) { // the luminance (top row first in the file: flipped to row 0 at the bottom)
                    const uint8_t* p = rgba + ((size_t)(h - 1 - y) * w + x) * 4;
                    float l = (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.0f;
                    g_alpha_cache[i].data[(size_t)y * w + x] = l * p[3] / 255.0f;
                }
        free(rgba);
    }
    return g_alpha_cache[i].data ? &g_alpha_cache[i] : NULL;
}

// Alphas that are image files (the asset database's), cached by path
#define ALPHA_FILES 32
static struct { char path[1024]; TexImage im; bool ok; } g_alpha_files[ALPHA_FILES];
static int g_alpha_next;

const TexImage* texlib_alpha_file(const char* path) {
    if (!path || !path[0]) return NULL;
    for (int i = 0; i < ALPHA_FILES; i++)
        if (g_alpha_files[i].path[0] && strcmp(g_alpha_files[i].path, path) == 0) return g_alpha_files[i].ok ? &g_alpha_files[i].im : NULL;
    int k = g_alpha_next++ % ALPHA_FILES;
    teximage_free(&g_alpha_files[k].im);
    snprintf(g_alpha_files[k].path, sizeof g_alpha_files[k].path, "%s", path);
    g_alpha_files[k].ok = false;
    int w = 0, h = 0;
    char err[128];
    uint8_t* rgba = png_read_rgba(path, &w, &h, err, sizeof err);
    if (rgba && teximage_alloc(&g_alpha_files[k].im, w, h, 1)) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) { // the luminance (top row first in the file: row 0 at the bottom here)
                const uint8_t* p = rgba + ((size_t)(h - 1 - y) * w + x) * 4;
                float l = (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.0f;
                g_alpha_files[k].im.data[(size_t)y * w + x] = l * p[3] / 255.0f;
            }
        g_alpha_files[k].ok = true;
    }
    free(rgba);
    return g_alpha_files[k].ok ? &g_alpha_files[k].im : NULL;
}

bool texlib_load_brush(const TexAsset* a, TexBrush* out) {
    if (!a || a->type != TAT_BRUSH) return false;
    if (a->builtin) {
        const BrushDef* b = &BRUSHES[a->def];
        out->size = b->size;
        out->flow = b->flow;
        out->opacity = b->opacity;
        out->hardness = b->hardness;
        out->spacing = b->spacing;
        out->size_jitter = b->size_j;
        out->flow_jitter = b->flow_j;
        out->angle_jitter = b->angle_j;
        out->pos_jitter = b->pos_j;
        out->follow_path = b->follow;
        if (b->alpha[0]) snprintf(out->alpha, sizeof out->alpha, "builtin:%s", b->alpha);
        else out->alpha[0] = '\0';
        int ai = out->alpha[0] ? texlib_find(out->alpha) : -1;
        out->alpha_img = ai >= 0 ? texlib_alpha_image(texlib_get(ai)) : NULL;
        return true;
    }
    FILE* f = open_user(a, TAT_BRUSH);
    if (!f) return false;
    char alpha[128] = "";
    int follow = 0;
    int n = fscanf(f, "brush %f %f %f %f %f %f %f %f %f %d %127s", &out->size, &out->flow, &out->opacity, &out->hardness,
                   &out->spacing, &out->size_jitter, &out->flow_jitter, &out->angle_jitter, &out->pos_jitter, &follow, alpha);
    fclose(f);
    if (n < 10) return false;
    out->follow_path = follow != 0;
    snprintf(out->alpha, sizeof out->alpha, "%s", n == 11 && strcmp(alpha, "-") != 0 ? alpha : "");
    int ai = out->alpha[0] ? texlib_find(out->alpha) : -1;
    out->alpha_img = ai >= 0 ? texlib_alpha_image(texlib_get(ai)) : NULL;
    return true;
}

// --- Applying -----------------------------------------------------------------------------------------------------

int texlib_apply_material(TexPaintData* d, TexSet* t, const TexAsset* a) {
    TexFill f;
    if (!texlib_load_fill(a, &f)) return -1;
    if (!a->builtin) snprintf(f.material, sizeof f.material, "%s", a->id);
    return texset_add_fill(d, t, &f, tr(a->name));
}

int texlib_apply_smart_material(TexPaintData* d, TexSet* t, const TexAsset* a) {
    TexLayer* l = NULL;
    int n = 0;
    if (!texlib_load_layers(a, d, &l, &n) || n < 1) return -1;
    // the folder goes where a new layer would (above the active one, in its folder)
    int at = texset_add_layer(d, t, TLT_FOLDER, tr(a->name));
    if (at < 0) {
        for (int i = 0; i < n; i++) texlayer_free(&l[i]);
        free(l);
        return -1;
    }
    int depth = t->layers[at].depth;
    texlayer_free(&t->layers[at]);
    // make room for the rest after the folder
    if (n > 1) {
        TexLayer* grown = realloc(t->layers, sizeof *grown * (size_t)(t->layer_count + n - 1));
        if (!grown) {
            for (int i = 0; i < n; i++) texlayer_free(&l[i]);
            free(l);
            return -1;
        }
        t->layers = grown;
        t->layer_cap = t->layer_count + n - 1;
        memmove(&t->layers[at + n], &t->layers[at + 1], sizeof *grown * (size_t)(t->layer_count - at - 1));
    }
    int base_depth = l[0].depth;
    for (int i = 0; i < n; i++) {
        l[i].depth = (uint8_t)(depth + (l[i].depth - base_depth));
        t->layers[at + i] = l[i];
    }
    t->layer_count += n - 1;
    free(l);
    t->active = at;
    texset_touch(t);
    return at;
}

bool texlib_apply_smart_mask(TexPaintData* d, TexSet* t, int layer, const TexAsset* a) {
    if (layer < 0 || layer >= t->layer_count) return false;
    TexEffect* fx = NULL;
    int n = 0, bg = 0;
    if (!texlib_load_mask(a, d, &fx, &n, &bg)) return false;
    TexLayer* l = &t->layers[layer];
    texlayer_remove_mask(l);
    l->has_mask = true;
    l->mask_on = true;
    l->mask_bg = (uint8_t)bg;
    l->mask = fx;
    l->mask_count = n;
    snprintf(l->source, sizeof l->source, "%s", a->id);
    texlayer_touch(l);
    texset_touch(t);
    return true;
}

// --- Saving -------------------------------------------------------------------------------------------------------

static void safe_name(const char* name, char* out, size_t cap) {
    size_t k = 0;
    for (const char* p = name; *p && k + 1 < cap; p++) {
        char c = *p;
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
        out[k++] = c;
    }
    out[k] = '\0';
    if (!k) snprintf(out, cap, "asset");
}

static char g_save_to[1024]; // texlib_save_target: the next save's file (the asset database takes its bytes)

void texlib_save_target(const char* path) { snprintf(g_save_to, sizeof g_save_to, "%s", path ? path : ""); }

static FILE* create_user(int type, const char* name, const char* ext, char* path, size_t cap, char* err, size_t err_cap) {
    if (g_save_to[0]) { // one save into the given file
        snprintf(path, cap, "%s", g_save_to);
        g_save_to[0] = '\0';
        FILE* f = tl_fopen(path, "wb");
        if (!f) {
            snprintf(err, err_cap, "%s", tr("Não foi possível gravar na biblioteca."));
            return NULL;
        }
        fprintf(f, "TLTEXLIB %d 1\n", type);
        return f;
    }
    const char* dir = ensure_user_dir();
    if (!dir[0]) {
        snprintf(err, err_cap, "%s", tr("A pasta da biblioteca não pôde ser criada."));
        return NULL;
    }
    char nm[200];
    safe_name(name, nm, sizeof nm);
    snprintf(path, cap, "%s\\%s\\%s%s", dir, TYPE_DIRS[type], nm, ext);
    FILE* f = tl_fopen(path, "wb");
    if (!f) {
        snprintf(err, err_cap, "%s", tr("Não foi possível gravar na biblioteca."));
        return NULL;
    }
    fprintf(f, "TLTEXLIB %d 1\n", type);
    return f;
}

bool texlib_save_smart_material(const TexSet* t, int layer, const char* name, char* err, size_t err_cap) {
    if (layer < 0 || layer >= t->layer_count) return false;
    char path[1400];
    FILE* f = create_user(TAT_SMART_MATERIAL, name, TYPE_EXT[TAT_SMART_MATERIAL], path, sizeof path, err, err_cap);
    if (!f) return false;
    int end = texset_layer_end(t, layer);
    // a single layer becomes a folder holding it (Substance does the same)
    bool ok;
    if (t->layers[layer].type == TLT_FOLDER) {
        ok = texio_write_layers(f, &t->layers[layer], end - layer);
    } else {
        TexLayer pair[2];
        texlayer_init(&pair[0], TLT_FOLDER, 1, name);
        pair[0].depth = t->layers[layer].depth;
        pair[1] = t->layers[layer];
        pair[1].depth = (uint8_t)(pair[0].depth + 1);
        ok = texio_write_layers(f, pair, 2);
    }
    ok = fclose(f) == 0 && ok;
    texlib_refresh();
    if (!ok) snprintf(err, err_cap, "%s", tr("Não foi possível gravar na biblioteca."));
    return ok;
}

bool texlib_save_smart_mask(const TexLayer* l, const char* name, char* err, size_t err_cap) {
    if (!l->has_mask) {
        snprintf(err, err_cap, "%s", tr("A camada não tem máscara."));
        return false;
    }
    char path[1400];
    FILE* f = create_user(TAT_SMART_MASK, name, TYPE_EXT[TAT_SMART_MASK], path, sizeof path, err, err_cap);
    if (!f) return false;
    fprintf(f, "bg %d\n", l->mask_bg);
    bool ok = texio_write_effects(f, l->mask, l->mask_count);
    ok = fclose(f) == 0 && ok;
    texlib_refresh();
    return ok;
}

bool texlib_save_material(const TexFill* fill, const char* name, char* err, size_t err_cap) {
    char path[1400];
    FILE* f = create_user(TAT_MATERIAL, name, TYPE_EXT[TAT_MATERIAL], path, sizeof path, err, err_cap);
    if (!f) return false;
    TexEffect e;
    texeffect_init(&e, TFX_FILL, 1);
    e.fill = *fill;
    bool ok = texio_write_effects(f, &e, 1);
    ok = fclose(f) == 0 && ok;
    texlib_refresh();
    return ok;
}

bool texlib_save_brush(const TexBrush* b, const char* name, char* err, size_t err_cap) {
    char path[1400];
    FILE* f = create_user(TAT_BRUSH, name, TYPE_EXT[TAT_BRUSH], path, sizeof path, err, err_cap);
    if (!f) return false;
    fprintf(f, "brush %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %s\n", b->size, b->flow, b->opacity, b->hardness, b->spacing,
            b->size_jitter, b->flow_jitter, b->angle_jitter, b->pos_jitter, b->follow_path ? 1 : 0, b->alpha[0] ? b->alpha : "-");
    bool ok = fclose(f) == 0;
    texlib_refresh();
    return ok;
}

bool texlib_import_image(const char* path, int type, char* err, size_t err_cap) {
    if (type != TAT_ALPHA && type != TAT_TEXTURE) return false;
    const char* dir = ensure_user_dir();
    const char* nm = strrchr(path, '\\');
    const char* nm2 = strrchr(path, '/');
    if (nm2 > nm) nm = nm2;
    nm = nm ? nm + 1 : path;
    char dst[1400];
    snprintf(dst, sizeof dst, "%s\\%s\\%s", dir, TYPE_DIRS[type], nm);
    FILE* in = tl_fopen(path, "rb");
    FILE* out = in ? tl_fopen(dst, "wb") : NULL;
    bool ok = in && out;
    char buf[65536];
    size_t n;
    while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0) ok = fwrite(buf, 1, n, out) == n;
    if (in) fclose(in);
    if (out && fclose(out) != 0) ok = false;
    if (!ok) snprintf(err, err_cap, "%s", tr("Não foi possível gravar na biblioteca."));
    texlib_refresh();
    return ok;
}

bool texlib_delete(const TexAsset* a) {
    if (!a || a->builtin || !a->path[0]) return false;
    tl_remove_file(a->path);
    texlib_refresh();
    return true;
}

void texlib_shutdown(void) {
    for (int i = 0; i < g_alpha_cap; i++) teximage_free(&g_alpha_cache[i]);
    free(g_alpha_cache);
    free(g_alpha_made);
    g_alpha_cache = NULL;
    g_alpha_made = NULL;
    g_alpha_cap = 0;
    for (int i = 0; i < ALPHA_FILES; i++) {
        teximage_free(&g_alpha_files[i].im);
        g_alpha_files[i].path[0] = 0;
    }
    free(g_assets);
    g_assets = NULL;
    g_count = g_cap = 0;
    g_ready = false;
    texlib_thumbs_free();
    texthumb_shutdown();
}

void texlib_set_user_dir(const char* dir) {
    if (dir && dir[0]) {
        snprintf(g_user_dir, sizeof g_user_dir, "%s", dir);
        io_make_dir(g_user_dir);
        for (int t = 0; t < TAT_COUNT; t++) {
            if (!TYPE_DIRS[t][0]) continue;
            char d[1100];
            snprintf(d, sizeof d, "%s\\%s", g_user_dir, TYPE_DIRS[t]);
            io_make_dir(d);
        }
    } else {
        g_user_dir[0] = '\0';
    }
    texlib_refresh();
}
