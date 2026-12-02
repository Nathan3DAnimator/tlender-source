// Node types of the wet and burnt layers (included by nodes.c after nodes_sim.inc): Tlender's TlShaderNode* (not exported
// to .blend). The Wetness / Char / Ember / Burn inputs left unconnected read the mesh attributes the simulations write
// (the liquid's "wetness", the Burn modifier's "char", "ember", "burn"; Node.image names the wetness attribute, "" =
// "wetness"), at least the value set in the socket. The Burn and Wet Layer modifiers lay these nodes over the object's
// materials (surface_layers.c).

static void build_layer_defs(void) {
    NodeDef* d;

    d = def_begin(NODE_LAYER_WET, "TlShaderNodeWetLayer", "Camada molhada", NODECAT_SHADER, 200);
    in_shader(d, "Shader", "Shader");
    in_shader(d, "Wet Shader", "Shader molhado"); // unconnected: the built-in water film
    in_fac(d, "Wetness", "Umidade", 0.0f);
    in_float(d, "Strength", "Intensidade", 1.0f, 0.0f, 10.0f, 0);
    in_fac(d, "Darken", "Escurecer", 0.45f);
    in_fac(d, "Roughness", "Rugosidade", 0.06f);
    in_color(d, "Tint", "Tonalidade", 1.0f, 1.0f, 1.0f);
    in_fac(d, "Edge", "Borda", 0.15f);
    in_fac(d, "Noise", "Ruído", 0.35f);
    in_float(d, "Noise Scale", "Escala do ruído", 8.0f, 0.0f, 1000.0f, 0);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "Shader", "Shader", SOCK_SHADER);

    d = def_begin(NODE_LAYER_BURN, "TlShaderNodeBurnLayer", "Queimado", NODECAT_SHADER, 200);
    in_shader(d, "Shader", "Shader");
    in_fac(d, "Char", "Carvão", 0.0f);
    in_fac(d, "Ember", "Brasa", 0.0f);
    in_fac(d, "Burn", "Consumido", 0.0f);
    in_color(d, "Char Color", "Cor do carvão", 0.018f, 0.016f, 0.014f);
    in_color(d, "Scorch Color", "Cor do chamuscado", 0.20f, 0.09f, 0.03f);
    in_fac(d, "Char Roughness", "Rugosidade do carvão", 0.85f);
    in_float(d, "Ember Temperature", "Temperatura da brasa", 1450.0f, 600.0f, 12000.0f, 0);
    in_float(d, "Ember Strength", "Intensidade da brasa", 6.0f, 0.0f, 100000.0f, 0);
    in_fac(d, "Edge Noise", "Ruído da borda", 0.4f);
    in_float(d, "Noise Scale", "Escala do ruído", 12.0f, 0.0f, 1000.0f, 0);
    add_in(d, "Vector", "Vetor", SOCK_VECTOR, 0, 0, 0, -BIG, BIG, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_GENERATED);
    out(d, "Shader", "Shader", SOCK_SHADER);

    d = def_begin(NODE_BURN_INFO, "TlShaderNodeBurnInfo", "Informações de queima", NODECAT_INPUT, 160);
    out(d, "Char", "Carvão", SOCK_FLOAT);
    out(d, "Ember", "Brasa", SOCK_FLOAT);
    out(d, "Burn", "Consumido", SOCK_FLOAT);
    out(d, "Temperature", "Temperatura", SOCK_FLOAT);
    out(d, "Wetness", "Umidade", SOCK_FLOAT);
}
