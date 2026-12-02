// Node types of the simulation materials (included by nodes.c, which provides def_begin, add_in, in_*, out, prop):
// Blender's Brick and Magic textures, Tlender's procedural textures (weave, cracks, stones, grains, ocean, fibers) and
// the surface shaders of water, fabric, soil, mud, sand, snow, ice, rock, bark, leaf and lava, and the wetness
// converter. Blender's nodes keep its identifiers and defaults; Tlender's are TlShaderNode* (not exported to .blend).

static const char* const FREQUENCIES[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "10" };
static const char* const MAGIC_DEPTHS[] = { "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10" };
static const char* const WEAVE_PATTERN_ITEMS[WEAVE_PATTERNS] = { "Tafetá", "Sarja", "Cetim", "Cesta" };
static const char* const FIBER_AXES[] = { "X", "Y", "Z" };
static const char* const FABRIC_TYPES[] = { "Algodão", "Jeans", "Seda", "Veludo", "Lã" };

static void build_sim_defs(void) {
    NodeDef* d;

    // --- Textures ---
    d = def_begin(NODE_TEX_BRICK, "ShaderNodeTexBrick", "Textura de tijolos", NODECAT_TEXTURE, 170);
    prop(d, "Frequência do deslocamento", FREQUENCIES, 10, 1); // the value is the item's index + 1
    prop(d, "Frequência do achatamento", FREQUENCIES, 10, 1);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_color(d, "Color1", "Cor 1", 0.8f, 0.8f, 0.8f);
    in_color(d, "Color2", "Cor 2", 0.2f, 0.2f, 0.2f);
    in_color(d, "Mortar", "Argamassa", 0.0f, 0.0f, 0.0f);
    in_float(d, "Scale", "Escala", 5.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Mortar Size", "Tamanho da argamassa", 0.02f, 0.0f, 0.125f, 0);
    in_fac(d, "Mortar Smooth", "Suavidade da argamassa", 0.1f);
    in_float(d, "Bias", "Viés", 0.0f, -1.0f, 1.0f, SOCKF_FACTOR);
    in_float(d, "Brick Width", "Largura do tijolo", 0.5f, 0.01f, 100.0f, 0);
    in_float(d, "Row Height", "Altura da fileira", 0.25f, 0.01f, 100.0f, 0);
    in_fac(d, "Offset", "Deslocamento da fileira", 0.5f);                   // Blender's node property offset
    in_float(d, "Squash", "Achatamento", 1.0f, 0.0f, 99.0f, 0); // and squash
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Fac", "Fator", SOCK_FLOAT);

    d = def_begin(NODE_TEX_MAGIC, "ShaderNodeTexMagic", "Textura mágica", NODECAT_TEXTURE, 150);
    prop(d, "Profundidade", MAGIC_DEPTHS, 11, 2);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_float(d, "Scale", "Escala", 5.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Distortion", "Distorção", 1.0f, -1000.0f, 1000.0f, 0);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Fac", "Fator", SOCK_FLOAT);

    d = def_begin(NODE_TEX_WEAVE, "TlShaderNodeTexWeave", "Textura de trama", NODECAT_TEXTURE, 170);
    prop(d, "Padrão da trama", WEAVE_PATTERN_ITEMS, WEAVE_PATTERNS, WEAVE_PLAIN);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_UV);
    in_float(d, "Scale", "Escala", 60.0f, 0.0f, 10000.0f, 0);
    in_fac(d, "Thread Width", "Largura do fio", 0.85f);
    in_color(d, "Warp Color", "Cor da urdidura", 0.62f, 0.62f, 0.62f);
    in_color(d, "Weft Color", "Cor da trama", 0.8f, 0.8f, 0.8f);
    in_fac(d, "Fibers", "Fibras", 0.5f);
    in_fac(d, "Randomness", "Aleatoriedade", 0.15f);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Height", "Altura", SOCK_FLOAT);
    out(d, "Warp", "Urdidura", SOCK_FLOAT);

    d = def_begin(NODE_TEX_CRACKS, "TlShaderNodeTexCracks", "Textura de rachaduras", NODECAT_TEXTURE, 160);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_float(d, "Scale", "Escala", 5.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Width", "Largura", 0.05f, 0.0f, 1.0f, SOCKF_FACTOR);
    in_float(d, "Distortion", "Distorção", 0.4f, 0.0f, 10.0f, 0);
    in_fac(d, "Detail", "Detalhe", 0.5f);
    in_fac(d, "Curl", "Curvatura das placas", 0.5f);
    in_fac(d, "Randomness", "Aleatoriedade", 1.0f);
    out(d, "Fac", "Fator", SOCK_FLOAT);
    out(d, "Height", "Altura", SOCK_FLOAT);
    out(d, "Random", "Aleatório", SOCK_FLOAT);
    out(d, "Distance", "Distância", SOCK_FLOAT);

    d = def_begin(NODE_TEX_STONES, "TlShaderNodeTexStones", "Textura de pedras", NODECAT_TEXTURE, 160);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_float(d, "Scale", "Escala", 5.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Mortar Size", "Tamanho da argamassa", 0.08f, 0.0f, 1.0f, SOCKF_FACTOR);
    in_fac(d, "Roundness", "Arredondamento", 0.6f);
    in_float(d, "Distortion", "Distorção", 0.15f, 0.0f, 10.0f, 0);
    in_fac(d, "Randomness", "Aleatoriedade", 1.0f);
    out(d, "Fac", "Fator", SOCK_FLOAT); // the mortar
    out(d, "Height", "Altura", SOCK_FLOAT);
    out(d, "Random", "Aleatório", SOCK_FLOAT);
    out(d, "Color", "Cor", SOCK_COLOR);

    d = def_begin(NODE_TEX_GRAINS, "TlShaderNodeTexGrains", "Textura de grãos", NODECAT_TEXTURE, 160);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_float(d, "Scale", "Escala", 150.0f, -100000.0f, 100000.0f, 0);
    in_fac(d, "Grain Size", "Tamanho do grão", 0.9f);
    in_fac(d, "Randomness", "Aleatoriedade", 1.0f);
    out(d, "Height", "Altura", SOCK_FLOAT);
    out(d, "Random", "Aleatório", SOCK_FLOAT);
    out(d, "Facet", "Faceta", SOCK_VECTOR); // per grain, components in [-1, 1]: tilt a normal with it for sparkles
    out(d, "Gap", "Vão", SOCK_FLOAT);

    d = def_begin(NODE_TEX_OCEAN, "TlShaderNodeTexOcean", "Textura de oceano", NODECAT_TEXTURE, 170);
    prop_bool(d, "Repetível", 0);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_float(d, "Scale", "Escala", 2.0f, 0.0f, 1000.0f, 0);
    in_float(d, "Direction", "Direção", 0.0f, -BIG, BIG, SOCKF_ANGLE);
    in_fac(d, "Spread", "Espalhamento", 0.5f);
    in_fac(d, "Choppiness", "Agitação", 0.5f);
    in_float(d, "Waves", "Ondas", 8.0f, 1.0f, 16.0f, 0);
    in_float(d, "Time", "Tempo", 0.0f, -BIG, BIG, 0);
    out(d, "Height", "Altura", SOCK_FLOAT);
    out(d, "Foam", "Espuma", SOCK_FLOAT);

    d = def_begin(NODE_TEX_FIBERS, "TlShaderNodeTexFibers", "Textura de fibras", NODECAT_TEXTURE, 160);
    prop(d, "Eixo", FIBER_AXES, 3, 2);
    in_vector(d, "Vector", "Vetor", 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    in_float(d, "Scale", "Escala", 5.0f, -1000.0f, 1000.0f, 0);
    in_float(d, "Stretch", "Alongamento", 8.0f, 1.0f, 1000.0f, 0);
    in_float(d, "Detail", "Detalhe", 4.0f, 0.0f, 15.0f, 0);
    in_fac(d, "Roughness", "Rugosidade", 0.55f);
    in_float(d, "Distortion", "Distorção", 0.3f, 0.0f, 10.0f, 0);
    out(d, "Fac", "Fator", SOCK_FLOAT);
    out(d, "Ridges", "Cristas", SOCK_FLOAT);

    // --- Surface shaders ---
    d = def_begin(NODE_SIM_WATER, "TlShaderNodeWater", "Água", NODECAT_SHADER, 200);
    in_color(d, "Color", "Cor", 0.55f, 0.85f, 0.88f);
    in_float(d, "Density", "Densidade", 0.6f, 0.0f, 1000.0f, 0);
    in_fac(d, "Roughness", "Rugosidade", 0.02f);
    in_float(d, "IOR", "IOR", 1.333f, 1.0f, 4.0f, 0);
    in_normal(d, "Normal", "Normal");
    panel(d, "Ondas");
    in_float(d, "Wave Scale", "Escala", 2.0f, 0.0f, 1000.0f, 0);
    in_fac(d, "Wave Height", "Altura", 0.3f);
    in_fac(d, "Ripples", "Marolas", 0.4f);
    in_float(d, "Wave Direction", "Direção", 0.0f, -BIG, BIG, SOCKF_ANGLE);
    in_float(d, "Time", "Tempo", 0.0f, -BIG, BIG, 0);
    panel(d, "Espuma");
    in_fac(d, "Foam", "Cobertura", 0.0f);
    in_color(d, "Foam Color", "Cor", 0.95f, 0.97f, 1.0f);
    in_float(d, "Foam Mask", "Máscara", 0.0f, 0.0f, 1.0f, SOCKF_FACTOR); // link a foam attribute here
    end_panels(d);
    out(d, "BSDF", "BSDF", SOCK_SHADER);
    out(d, "Volume", "Volume", SOCK_SHADER);

    d = def_begin(NODE_SIM_WATER_TOON, "TlShaderNodeWaterToon", "Água estilizada", NODECAT_SHADER, 200);
    in_color(d, "Shallow Color", "Cor rasa", 0.30f, 0.78f, 0.85f);
    in_color(d, "Deep Color", "Cor funda", 0.02f, 0.18f, 0.42f);
    in_float(d, "Bands", "Faixas", 3.0f, 1.0f, 8.0f, 0);
    in_fac(d, "Highlight", "Realce", 0.3f);
    in_normal(d, "Normal", "Normal");
    panel(d, "Espuma");
    in_color(d, "Foam Color", "Cor", 0.95f, 0.98f, 1.0f);
    in_fac(d, "Foam", "Cobertura", 0.3f);
    in_float(d, "Foam Scale", "Escala", 7.0f, 0.0f, 1000.0f, 0);
    in_float(d, "Foam Mask", "Máscara", 0.0f, 0.0f, 1.0f, SOCKF_FACTOR);
    in_float(d, "Time", "Tempo", 0.0f, -BIG, BIG, 0);
    end_panels(d);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_SIM_FABRIC, "TlShaderNodeFabric", "Tecido", NODECAT_SHADER, 200);
    prop(d, "Tipo", FABRIC_TYPES, 5, 0);
    in_color(d, "Color", "Cor", 0.6f, 0.16f, 0.14f);
    in_color(d, "Secondary Color", "Cor secundária", 0.5f, 0.12f, 0.11f); // the weft (denim: the white threads)
    in_float(d, "Weave Scale", "Escala da trama", 80.0f, 0.0f, 10000.0f, 0);
    in_fac(d, "Weave Strength", "Relevo da trama", 0.5f);
    in_fac(d, "Fuzz", "Penugem", 0.5f);
    in_fac(d, "Translucency", "Translucidez", 0.1f);
    in_normal(d, "Normal", "Normal");
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_UV);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_SIM_SOIL, "TlShaderNodeSoil", "Terra", NODECAT_SHADER, 200);
    in_color(d, "Color", "Cor", 0.28f, 0.20f, 0.13f);
    in_color(d, "Color 2", "Cor 2", 0.42f, 0.32f, 0.22f);
    in_float(d, "Scale", "Escala", 3.0f, 0.0f, 1000.0f, 0);
    in_fac(d, "Wetness", "Umidade", 0.0f);
    in_fac(d, "Roughness", "Rugosidade", 0.9f);
    in_fac(d, "Bump", "Relevo", 0.4f);
    in_normal(d, "Normal", "Normal");
    panel(d, "Pedrinhas");
    in_fac(d, "Pebbles", "Cobertura", 0.35f);
    in_float(d, "Pebble Scale", "Escala", 30.0f, 0.0f, 10000.0f, 0);
    in_color(d, "Pebble Color", "Cor", 0.34f, 0.31f, 0.28f);
    end_panels(d);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_SIM_MUD, "TlShaderNodeMud", "Lama", NODECAT_SHADER, 200);
    in_color(d, "Color", "Cor", 0.25f, 0.18f, 0.11f);
    in_fac(d, "Wetness", "Umidade", 0.45f);
    in_float(d, "Scale", "Escala", 3.0f, 0.0f, 1000.0f, 0);
    in_fac(d, "Bump", "Relevo", 0.5f);
    in_normal(d, "Normal", "Normal");
    panel(d, "Poças");
    in_fac(d, "Puddles", "Cobertura", 0.3f);
    in_float(d, "Puddle Scale", "Escala", 1.5f, 0.0f, 1000.0f, 0);
    panel(d, "Rachaduras");
    in_fac(d, "Cracks", "Cobertura", 0.6f); // shows as the mud dries
    in_float(d, "Crack Scale", "Escala", 4.0f, 0.0f, 1000.0f, 0);
    end_panels(d);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_SIM_SAND, "TlShaderNodeSand", "Areia", NODECAT_SHADER, 200);
    in_color(d, "Color", "Cor", 0.76f, 0.62f, 0.42f);
    in_fac(d, "Color Variation", "Variação de cor", 0.15f);
    in_float(d, "Grain Scale", "Escala dos grãos", 300.0f, 0.0f, 100000.0f, 0);
    in_fac(d, "Sparkle", "Cintilação", 0.3f);
    in_fac(d, "Wetness", "Umidade", 0.0f);
    in_fac(d, "Bump", "Relevo", 0.3f);
    in_normal(d, "Normal", "Normal");
    panel(d, "Ondulações");
    in_fac(d, "Ripples", "Intensidade", 0.5f);
    in_float(d, "Ripple Scale", "Escala", 4.0f, 0.0f, 1000.0f, 0);
    in_float(d, "Ripple Direction", "Direção", 0.0f, -BIG, BIG, SOCKF_ANGLE);
    end_panels(d);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_SIM_SNOW, "TlShaderNodeSnow", "Neve", NODECAT_SHADER, 200);
    in_color(d, "Color", "Cor", 0.92f, 0.94f, 0.97f);
    in_fac(d, "Subsurface", "Subsuperfície", 0.6f);
    in_float(d, "Subsurface Scale", "Escala da subsuperfície", 0.05f, 0.0f, 100.0f, 0);
    in_fac(d, "Sparkle", "Cintilação", 0.3f);
    in_float(d, "Grain Scale", "Escala dos grãos", 400.0f, 0.0f, 100000.0f, 0);
    in_fac(d, "Roughness", "Rugosidade", 0.6f);
    in_fac(d, "Bump", "Relevo", 0.2f);
    in_float(d, "Scale", "Escala", 3.0f, 0.0f, 1000.0f, 0);
    in_normal(d, "Normal", "Normal");
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_SIM_ICE, "TlShaderNodeIce", "Gelo", NODECAT_SHADER, 200);
    in_color(d, "Color", "Cor", 0.85f, 0.95f, 1.0f);
    in_fac(d, "Roughness", "Rugosidade", 0.05f);
    in_float(d, "IOR", "IOR", 1.31f, 1.0f, 4.0f, 0);
    in_fac(d, "Frost", "Geada", 0.2f);
    in_fac(d, "Cracks", "Rachaduras", 0.3f);
    in_float(d, "Scale", "Escala", 3.0f, 0.0f, 1000.0f, 0);
    in_fac(d, "Bump", "Relevo", 0.2f);
    in_normal(d, "Normal", "Normal");
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_SIM_ROCK, "TlShaderNodeRock", "Rocha", NODECAT_SHADER, 200);
    in_color(d, "Color", "Cor", 0.38f, 0.36f, 0.33f);
    in_color(d, "Color 2", "Cor 2", 0.55f, 0.52f, 0.47f);
    in_float(d, "Scale", "Escala", 2.0f, 0.0f, 1000.0f, 0);
    in_float(d, "Detail", "Detalhe", 6.0f, 0.0f, 15.0f, 0);
    in_fac(d, "Strata", "Estratos", 0.3f);
    in_fac(d, "Cracks", "Rachaduras", 0.3f);
    in_fac(d, "Roughness", "Rugosidade", 0.8f);
    in_fac(d, "Bump", "Relevo", 0.6f);
    in_normal(d, "Normal", "Normal");
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_SIM_BARK, "TlShaderNodeBark", "Casca de árvore", NODECAT_SHADER, 200);
    prop(d, "Eixo", FIBER_AXES, 3, 2);
    in_color(d, "Color", "Cor", 0.26f, 0.18f, 0.12f);
    in_color(d, "Color 2", "Cor 2", 0.42f, 0.33f, 0.24f);
    in_float(d, "Scale", "Escala", 3.0f, 0.0f, 1000.0f, 0);
    in_float(d, "Stretch", "Alongamento", 6.0f, 1.0f, 1000.0f, 0);
    in_fac(d, "Cracks", "Rachaduras", 0.6f);
    in_fac(d, "Roughness", "Rugosidade", 0.85f);
    in_fac(d, "Bump", "Relevo", 0.8f);
    in_normal(d, "Normal", "Normal");
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_SIM_LEAF, "TlShaderNodeLeaf", "Folha", NODECAT_SHADER, 200);
    in_color(d, "Color", "Cor", 0.18f, 0.42f, 0.08f);
    in_color(d, "Translucent Color", "Cor translúcida", 0.35f, 0.62f, 0.10f);
    in_fac(d, "Translucency", "Translucidez", 0.4f);
    in_fac(d, "Veins", "Nervuras", 0.5f);
    in_float(d, "Vein Scale", "Escala das nervuras", 6.0f, 0.0f, 1000.0f, 0);
    in_fac(d, "Roughness", "Rugosidade", 0.45f);
    in_normal(d, "Normal", "Normal");
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_UV);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    d = def_begin(NODE_SIM_LAVA, "TlShaderNodeLava", "Lava", NODECAT_SHADER, 200);
    in_color(d, "Crust Color", "Cor da crosta", 0.05f, 0.045f, 0.04f);
    in_float(d, "Temperature", "Temperatura", 1400.0f, 800.0f, 12000.0f, 0);
    in_fac(d, "Heat", "Calor", 0.5f);
    in_float(d, "Strength", "Intensidade", 8.0f, 0.0f, 100000.0f, 0);
    in_float(d, "Scale", "Escala", 3.0f, 0.0f, 1000.0f, 0);
    in_float(d, "Crack Width", "Largura das rachaduras", 0.08f, 0.0f, 1.0f, SOCKF_FACTOR);
    in_float(d, "Flow", "Fluxo", 0.0f, -BIG, BIG, 0); // animate it (the time)
    in_fac(d, "Bump", "Relevo", 0.6f);
    in_normal(d, "Normal", "Normal");
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "BSDF", "BSDF", SOCK_SHADER);

    // --- Color ---
    d = def_begin(NODE_SIM_WETNESS, "TlShaderNodeWetness", "Molhado", NODECAT_COLOR, 160);
    in_color(d, "Color", "Cor", 0.5f, 0.4f, 0.3f);
    in_fac(d, "Roughness", "Rugosidade", 0.7f);
    in_fac(d, "Wetness", "Umidade", 0.5f);
    in_fac(d, "Porosity", "Porosidade", 0.5f);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Roughness", "Rugosidade", SOCK_FLOAT);
    out(d, "Coat", "Revestimento", SOCK_FLOAT);
}
