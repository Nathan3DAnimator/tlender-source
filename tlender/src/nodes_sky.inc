// Node types of the sky and the rain (included by nodes.c, which provides def_begin, add_in, in_*, out, prop, panel):
// Blender's Sky Texture (its node properties as settings) and Tlender's Sky (sky.h), and the rain's surface nodes
// (rain.h). Settings never take links (SOCKF_NO_LINK / SOCKF_BOOL): the sky is baked from their values.

static const char* const SKY_TYPES[] = { "Espalhamento único", "Espalhamento múltiplo", "Preetham", "Hosek / Wilkie" };
static const char* const SKY_SCATTERING[] = { "Único", "Múltiplo" };
static const char* const SKY_SUN_MODES[] = { "Manual", "Hora do dia", "Objeto" };
static const char* const SKY_QUALITIES[] = { "Baixa", "Média", "Alta", "Ultra" };

static void set_f(NodeDef* d, const char* name, const char* label, float v, float lo, float hi, int flags) {
    add_in(d, name, label, SOCK_FLOAT, v, 0, 0, lo, hi, SOCKF_NO_LINK | flags);
}
static void set_b(NodeDef* d, const char* name, const char* label, bool v) {
    add_in(d, name, label, SOCK_FLOAT, v ? 1.0f : 0.0f, 0, 0, 0, 1, SOCKF_BOOL);
}

static void build_sky_defs(void) {
    NodeDef* d;
    // Blender's Sky Texture (ShaderNodeTexSky): the order of its node properties (TSKY_*, sky.h)
    d = def_begin(NODE_TEX_SKY, "ShaderNodeTexSky", "Textura de céu", NODECAT_TEXTURE, 190);
    prop(d, "Tipo do céu", SKY_TYPES, 4, 1);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_POSITION);
    set_b(d, "Sun Disc", "Disco do sol", true);
    set_f(d, "Sun Size", "Tamanho do sol", 0.009512044f, 0.0f, 1.5707964f, SOCKF_ANGLE);
    set_f(d, "Sun Intensity", "Intensidade do sol", 1.0f, 0.0f, 1000.0f, 0);
    set_f(d, "Sun Elevation", "Elevação do sol", 0.2617994f, -1.5707964f, 1.5707964f, SOCKF_ANGLE);
    set_f(d, "Sun Rotation", "Rotação do sol", 0.0f, -BIG, BIG, SOCKF_ANGLE);
    set_f(d, "Altitude", "Altitude", 100.0f, 0.0f, 100000.0f, 0);
    set_f(d, "Air", "Ar", 1.0f, 0.0f, 1000.0f, 0);
    set_f(d, "Aerosol Density", "Aerossóis", 1.0f, 0.0f, 1000.0f, 0);
    set_f(d, "Ozone", "Ozônio", 1.0f, 0.0f, 1000.0f, 0);
    set_f(d, "Turbidity", "Turbidez", 2.2f, 1.0f, 10.0f, 0);
    set_f(d, "Ground Albedo", "Albedo do solo", 0.3f, 0.0f, 1.0f, SOCKF_FACTOR);
    out(d, "Color", "Cor", SOCK_COLOR);

    // Tlender's Sky: the time of day, the moon, the stars, the night and volumetric clouds (SKYIN_*, sky.h)
    d = def_begin(NODE_SKY, "TlShaderNodeSky", "Céu", NODECAT_TEXTURE, 230);
    prop(d, "Espalhamento", SKY_SCATTERING, 2, 1);
    prop(d, "Posição do sol", SKY_SUN_MODES, 3, 1);
    prop(d, "Qualidade das nuvens", SKY_QUALITIES, 4, 1);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_POSITION);
    panel(d, "Sol");
    set_f(d, "Sun Elevation", "Elevação do sol", 0.2617994f, -1.5707964f, 1.5707964f, SOCKF_ANGLE);
    set_f(d, "Sun Rotation", "Rotação do sol", 0.0f, -BIG, BIG, SOCKF_ANGLE);
    set_f(d, "Time of Day", "Hora do dia", 12.0f, 0.0f, 24.0f, 0);
    set_f(d, "Day of Year", "Dia do ano", 172.0f, 1.0f, 365.0f, 0);
    set_f(d, "Latitude", "Latitude", -0.4110f, -1.5707964f, 1.5707964f, SOCKF_ANGLE);
    set_f(d, "North", "Direção do norte", 0.0f, -BIG, BIG, SOCKF_ANGLE);
    set_f(d, "Time Speed", "Velocidade do tempo (h/s)", 0.0f, -1000.0f, 1000.0f, 0);
    set_b(d, "Sun Disc", "Disco do sol", true);
    set_f(d, "Sun Size", "Tamanho do sol", 0.009512044f, 0.0f, 1.5707964f, SOCKF_ANGLE);
    set_f(d, "Sun Intensity", "Intensidade do sol", 1.0f, 0.0f, 1000.0f, 0);
    panel(d, "Atmosfera");
    set_f(d, "Altitude", "Altitude", 100.0f, 0.0f, 100000.0f, 0);
    set_f(d, "Air", "Ar", 1.0f, 0.0f, 1000.0f, 0);
    set_f(d, "Aerosol Density", "Aerossóis", 1.0f, 0.0f, 1000.0f, 0);
    set_f(d, "Ozone", "Ozônio", 1.0f, 0.0f, 1000.0f, 0);
    panel(d, "Lua e noite");
    set_b(d, "Moon", "Lua", true);
    set_f(d, "Moon Phase", "Fase da lua", 0.5f, 0.0f, 1.0f, SOCKF_FACTOR);
    set_f(d, "Moon Size", "Tamanho da lua", 0.0175f, 0.0f, 0.5f, SOCKF_ANGLE);
    set_f(d, "Moon Intensity", "Intensidade da lua", 1.0f, 0.0f, 1000.0f, 0);
    set_f(d, "Stars", "Estrelas", 1.0f, 0.0f, 100.0f, 0);
    set_f(d, "Star Density", "Densidade das estrelas", 0.5f, 0.0f, 1.0f, SOCKF_FACTOR);
    set_f(d, "Night Brightness", "Brilho da noite", 1.0f, 0.0f, 1000.0f, 0);
    panel(d, "Nuvens");
    set_b(d, "Clouds", "Nuvens", false);
    set_f(d, "Coverage", "Cobertura", 0.45f, 0.0f, 1.0f, SOCKF_FACTOR);
    set_f(d, "Cloud Density", "Densidade das nuvens", 1.0f, 0.0f, 100.0f, 0);
    set_f(d, "Cloud Altitude", "Altitude das nuvens", 1500.0f, 0.0f, 20000.0f, 0);
    set_f(d, "Cloud Thickness", "Espessura das nuvens", 2500.0f, 10.0f, 20000.0f, 0);
    set_f(d, "Cloud Scale", "Escala das nuvens", 1.0f, 0.01f, 100.0f, 0);
    set_f(d, "Cloud Detail", "Detalhe das nuvens", 0.6f, 0.0f, 1.0f, SOCKF_FACTOR);
    set_f(d, "Wind Direction", "Direção do vento", 0.0f, -BIG, BIG, SOCKF_ANGLE);
    set_f(d, "Wind Speed", "Velocidade do vento (m/s)", 10.0f, 0.0f, 1000.0f, 0);
    set_f(d, "Cloud Albedo", "Brancura das nuvens", 0.9f, 0.0f, 1.0f, SOCKF_FACTOR);
    out(d, "Color", "Cor", SOCK_COLOR);
}

// Inputs shown for the node's settings (sky.h's indices)
static bool sky_input_available(const Node* n, int sock) {
    if (n->type == NODE_TEX_SKY) {
        bool physical = n->prop[0] < 2; // Single / Multiple Scattering
        if (sock == TSKY_TURBIDITY) return !physical;
        if (sock == TSKY_GROUND_ALBEDO) return n->prop[0] == 3 || n->prop[0] == 1;
        if (sock >= TSKY_SUN_DISC && sock <= TSKY_SUN_INTENSITY) return physical;
        if (sock >= TSKY_ALTITUDE && sock <= TSKY_OZONE) return physical;
        return true;
    }
    if (n->type == NODE_SKY) {
        int mode = n->prop[1];
        if (sock == SKYIN_SUN_ELEVATION || sock == SKYIN_SUN_ROTATION) return mode == SKY_SUN_MANUAL;
        if (sock >= SKYIN_HOURS && sock <= SKYIN_TIME_SPEED) return mode == SKY_SUN_TIME;
        bool clouds = n->in[SKYIN_CLOUDS][0] != 0.0f;
        if (sock > SKYIN_CLOUDS && sock <= SKYIN_CLOUD_ALBEDO) return clouds;
        bool moon = n->in[SKYIN_MOON][0] != 0.0f;
        if (sock > SKYIN_MOON && sock <= SKYIN_MOON_INTENSITY) return moon;
        return true;
    }
    return true;
}

static void build_rain_defs(void) {
    NodeDef* d;
    // The rain at the point (rain.h, kernel/kernel_rain.h)
    d = def_begin(NODE_RAIN_INFO, "TlShaderNodeRainInfo", "Informações da chuva", NODECAT_INPUT, 170);
    in_normal(d, "Normal", "Normal");
    out(d, "Wetness", "Molhado", SOCK_FLOAT);
    out(d, "Puddle", "Poça", SOCK_FLOAT);
    out(d, "Flow", "Fluxo de água", SOCK_FLOAT);
    out(d, "Streaks", "Escorrimento", SOCK_FLOAT);
    out(d, "Exposed", "Exposto à chuva", SOCK_FLOAT);
    out(d, "Normal", "Normal", SOCK_VECTOR);

    // A dry material made wet by the rain: plug its outputs into the Principled BSDF
    d = def_begin(NODE_WET_SURFACE, "TlShaderNodeWetSurface", "Superfície molhada", NODECAT_CONVERTER, 190);
    in_color(d, "Color", "Cor", 0.8f, 0.8f, 0.8f);
    in_fac(d, "Roughness", "Rugosidade", 0.5f);
    in_normal(d, "Normal", "Normal");
    in_fac(d, "Porosity", "Porosidade", 0.5f);
    in_fac(d, "Wetness", "Molhado extra", 0.0f);
    out(d, "Color", "Cor", SOCK_COLOR);
    out(d, "Roughness", "Rugosidade", SOCK_FLOAT);
    out(d, "Normal", "Normal", SOCK_VECTOR);
    out(d, "Coat", "Revestimento", SOCK_FLOAT);
    out(d, "Coat Roughness", "Rugosidade do revestimento", SOCK_FLOAT);
    out(d, "Coat Normal", "Normal do revestimento", SOCK_VECTOR);
    out(d, "Wetness", "Molhado", SOCK_FLOAT);
    out(d, "Puddle", "Poça", SOCK_FLOAT);

    d = def_begin(NODE_TEX_RAIN_RIPPLES, "TlShaderNodeTexRainRipples", "Ondulações da chuva", NODECAT_TEXTURE, 170);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_POSITION);
    in_normal(d, "Normal", "Normal");
    in_float(d, "Scale", "Escala", 1.0f, 0.01f, 100.0f, 0);
    in_float(d, "Intensity", "Intensidade da chuva", 1.0f, 0.0f, 10.0f, 0);
    in_float(d, "Strength", "Força", 1.0f, 0.0f, 10.0f, 0);
    out(d, "Height", "Altura", SOCK_FLOAT);
    out(d, "Normal", "Normal", SOCK_VECTOR);

    // Drops on a surface (a window, a wall): small ones that stay, bigger ones running down in the world (wave 0.10)
    d = def_begin(NODE_TEX_RAIN_DROPS, "TlShaderNodeTexRainDrops", "Gotas escorrendo", NODECAT_TEXTURE, 170);
    in_normal(d, "Normal", "Normal");
    in_float(d, "Size", "Tamanho", 0.008f, 0.0005f, 1.0f, 0);
    in_fac(d, "Density", "Densidade", 0.5f);
    in_fac(d, "Running", "Gotas que escorrem", 0.5f);
    in_float(d, "Speed", "Velocidade", 1.0f, 0.0f, 20.0f, 0);
    in_fac(d, "Trail", "Rastro", 1.0f);
    in_float(d, "Strength", "Força", 1.0f, 0.0f, 10.0f, 0);
    in_float(d, "Time", "Deslocamento no tempo", 0.0f, -BIG, BIG, 0);
    in_fac(d, "Factor", "Fator", 1.0f);
    out(d, "Height", "Altura", SOCK_FLOAT);
    out(d, "Drops", "Gotas", SOCK_FLOAT);
    out(d, "Trail", "Rastro", SOCK_FLOAT);
    out(d, "Wetness", "Molhado", SOCK_FLOAT);
    out(d, "Normal", "Normal", SOCK_VECTOR);

    // wave 0.11: at the end of a shader chain, the Shader that comes in made wet (or snowed on), nothing else changed
    d = def_begin(NODE_WET_SHADER, "TlShaderNodeWetShader", "Shader molhado", NODECAT_SHADER, 190);
    in_shader(d, "Shader", "Shader");
    in_fac(d, "Factor", "Fator", 1.0f);
    in_fac(d, "Porosity", "Porosidade", 0.5f);
    in_fac(d, "Wet Roughness", "Rugosidade molhada", 0.05f);
    in_fac(d, "Water Film", "Filme d'água", 1.0f);
    in_fac(d, "Drops", "Gotas", 0.5f);
    in_float(d, "Drop Size", "Tamanho das gotas", 0.008f, 0.0005f, 1.0f, 0);
    out(d, "Shader", "Shader", SOCK_SHADER);
    out(d, "Mask", "Máscara", SOCK_FLOAT);
    prop_bool(d, "Pela chuva", 1);

    d = def_begin(NODE_SNOW_SHADER, "TlShaderNodeSnowShader", "Shader com neve", NODECAT_SHADER, 190);
    in_shader(d, "Shader", "Shader");
    in_fac(d, "Factor", "Fator", 1.0f);
    in_color(d, "Color", "Cor", 0.9f, 0.92f, 0.95f);
    in_float(d, "Angle", "Ângulo", 0.9599311f, 0.0f, 1.5707963f, SOCKF_ANGLE); // 55°: steeper surfaces keep no snow
    out(d, "Shader", "Shader", SOCK_SHADER);
    out(d, "Mask", "Máscara", SOCK_FLOAT);
    prop_bool(d, "Pela neve", 1);
}
