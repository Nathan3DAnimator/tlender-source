// Compiler of the wet and burnt layer nodes (included by svm_compile.c after svm_sim_nodes.inc: uses its Ctx, emit
// helpers and the sim_* emitters). Both are made of existing instructions (mix weights, Principled, Emission,
// Transparent, Noise, Blackbody, math), so they cost nothing in the kernel: the layered shader's closures are the
// base shader's with their weight scaled, plus the layer's own.
//   - Wet Layer: wf = smoothstep(0, edge, wetness * strength + breakup noise); the wet shader mixed over the base by wf,
//     or (no wet shader) the built-in water film: the base darkened by darken * wf (porous surfaces soak water) and a
//     clear dielectric coat (IOR 1.33, low roughness) of weight wf on top.
//   - Burnt: the burnt-away part (burn past one half, broken up by noise) is transparent; of the rest, char * a
//     charred Principled (scorch brown to black) and the base; the embers emit a blackbody of the ember temperature
//     (hotter where the ember is stronger) times ember^2, plus a glowing rim just before the burnt-away edge.

bool svm_is_layer_shader(int type) { return type >= NODE_LAYER_FIRST && type <= NODE_LAYER_LAST_SHADER; }

// The float of a mesh attribute by name through the render's resolver (render_attr.c), NONE when there is none
static int layer_attr_read(Ctx* x, const char* name) {
    if (!g_attr_fn || !name || !name[0]) return NONE;
    int id = g_attr_fn(g_attr_user, name, false);
    if (id < 0) return NONE;
    int c = alloc_slots(x, 3), v = alloc_slots(x, 3), f = alloc_slots(x, 1), a = alloc_slots(x, 1);
    emit_header(x, NODE_ATTRIBUTE_READ, id, 0, 0, 0);
    emit_out(x, c);
    emit_out(x, v);
    emit_out(x, f);
    emit_out(x, a);
    x->position = true;
    return f;
}

// Input `sock` of node n: linked, its value; unconnected, the attribute `name` (at least the socket's value)
static int layer_attr_or_input(Ctx* x, int n, int sock, const char* name) {
    int v = compile_input(x, n, sock);
    if (nodetree_input_link(x->t, n, sock) >= 0) return v;
    int a = layer_attr_read(x, name);
    return a == NONE ? v : emit_math(x, MATH_MAXIMUM, a, v);
}

enum { WL_SHADER, WL_WET_SHADER, WL_WETNESS, WL_STRENGTH, WL_DARKEN, WL_ROUGH, WL_TINT, WL_EDGE, WL_NOISE, WL_NSCALE, WL_VECTOR };
enum { BL_SHADER, BL_CHAR, BL_EMBER, BL_BURN, BL_CHAR_COLOR, BL_SCORCH, BL_CHAR_ROUGH, BL_TEMP, BL_STRENGTH, BL_NOISE,
       BL_NSCALE, BL_VECTOR };

static const char* wet_attr_name(const Node* nd) { return nd->image[0] ? nd->image : "wetness"; }

static void lower_wet_layer(Ctx* x, int n, int w) {
    if (x->volume) { // the layer is a surface one: the base's volume passes
        compile_closure(x, n, WL_SHADER, w);
        return;
    }
    const Node* nd = &x->t->nodes[n];
    int wet = sim_sat(x, sim_mul(x, layer_attr_or_input(x, n, WL_WETNESS, wet_attr_name(nd)), sim_in(x, n, WL_STRENGTH)));
    int nz = sim_noise(x, sim_in(x, n, WL_VECTOR), sim_in(x, n, WL_NSCALE), 3.0f, 0.55f, 0.0f);
    // the breakup only near the wet edge (a soaked surface is evenly wet): (nz - 0.5) * noise * min(1, 4 wet)
    int near = emit_math(x, MATH_MINIMUM, sim_mulk(x, wet, 4.0f), const_f(x, 1.0f));
    int v = sim_madd(x, sim_mul(x, sim_sub(x, nz, const_f(x, 0.5f)), sim_in(x, n, WL_NOISE)), near, wet);
    int wf = sim_smooth(x, v, const_f(x, 0.0f), emit_math(x, MATH_MAXIMUM, sim_in(x, n, WL_EDGE), const_f(x, 0.005f)));
    if (nodetree_input_link(x->t, n, WL_WET_SHADER) >= 0) {
        int wa, wb;
        sim_split(x, w, wf, &wa, &wb);
        compile_closure(x, n, WL_SHADER, wa);
        compile_closure(x, n, WL_WET_SHADER, wb);
        return;
    }
    // the base darkened, the film over it
    int wbase = sim_mul(x, w, sim_one_minus(x, sim_mul(x, sim_in(x, n, WL_DARKEN), wf)));
    compile_closure(x, n, WL_SHADER, wbase);
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = sim_scale3(x, sim_in(x, n, WL_TINT), const_f(x, 0.02f));
    p.op[PBR_ROUGH] = sim_in(x, n, WL_ROUGH);
    p.op[PBR_IOR] = const_f(x, 1.33f);
    p.op[PBR_SPEC] = const_f(x, 0.5f);
    sim_pbr_emit(x, &p, sim_mul(x, w, wf));
}

static void lower_burn_layer(Ctx* x, int n, int w) {
    if (x->volume) {
        compile_closure(x, n, BL_SHADER, w);
        return;
    }
    int chr = layer_attr_or_input(x, n, BL_CHAR, "char");
    int ember = layer_attr_or_input(x, n, BL_EMBER, "ember");
    int burn = layer_attr_or_input(x, n, BL_BURN, "burn");
    int vec = sim_in(x, n, BL_VECTOR), scale = sim_in(x, n, BL_NSCALE), amt = sim_in(x, n, BL_NOISE);
    int nz = sim_noise(x, vec, scale, 4.0f, 0.6f, 0.0f);
    int nz2 = sim_noise(x, vec, sim_mulk(x, scale, 4.0f), 2.0f, 0.5f, 0.0f);
    int jit = sim_mul(x, sim_sub(x, nz, const_f(x, 0.5f)), amt); // -amt/2 .. amt/2
    // burnt away: the hole where burn passes one half (its edge broken up)
    int bj = sim_add(x, burn, sim_mul(x, jit, emit_math(x, MATH_MINIMUM, sim_mulk(x, burn, 6.0f), const_f(x, 1.0f))));
    int cut = sim_smoothk(x, bj, 0.48f, 0.52f);
    int wkeep, wgone;
    sim_split(x, w, cut, &wkeep, &wgone);
    int white[1] = { sim_const3(x, 1.0f, 1.0f, 1.0f) };
    sim_closure(x, NODE_BSDF_TRANSPARENT, 0, wgone, white, 1);
    x->shadow_pass = true;
    // char, its edge broken up where it is partial
    int partial = sim_mulk(x, sim_mul(x, chr, sim_one_minus(x, chr)), 4.0f);
    int cf = sim_sat(x, sim_madd(x, sim_mulk(x, jit, 2.0f), partial, chr));
    int wbase, wchar;
    sim_split(x, wkeep, cf, &wbase, &wchar);
    compile_closure(x, n, BL_SHADER, wbase);
    SimPrincipled p;
    sim_pbr_init(x, &p);
    int tone = sim_madd(x, nz2, const_f(x, 0.6f), const_f(x, 0.7f));
    int col = sim_mix3(x, sim_smoothk(x, cf, 0.25f, 0.85f), sim_in(x, n, BL_SCORCH), sim_in(x, n, BL_CHAR_COLOR));
    p.op[PBR_BASE] = sim_scale3(x, col, tone);
    p.op[PBR_ROUGH] = sim_in(x, n, BL_CHAR_ROUGH);
    p.op[PBR_SPEC] = const_f(x, 0.2f);
    sim_pbr_emit(x, &p, wchar);
    // embers: the front's glow and a rim glowing just before the burnt-away edge
    int rim = sim_mul(x, sim_smoothk(x, bj, 0.22f, 0.47f), sim_one_minus(x, cut));
    int e = emit_math(x, MATH_MAXIMUM, ember, rim);
    e = sim_mul(x, e, sim_madd(x, nz2, const_f(x, 0.5f), const_f(x, 0.75f))); // flicker of the coals
    int temp = sim_mul(x, sim_in(x, n, BL_TEMP), sim_madd(x, emit_math(x, MATH_MINIMUM, e, const_f(x, 1.0f)), const_f(x, 0.45f),
                                                          const_f(x, 0.55f)));
    int bb = alloc_slots(x, 3);
    emit_header(x, NODE_BLACKBODY, 0, 0, 0, 0);
    emit_operand(x, temp);
    emit_out(x, bb);
    sim_emission(x, wkeep, bb, sim_mul(x, sim_in(x, n, BL_STRENGTH), sim_mul(x, e, e)));
    x->c->emission_estimate += nodetree_input_link(x->t, n, BL_STRENGTH) >= 0 ? 1.0f : 0.3f * sim_in_value(x, n, BL_STRENGTH);
}

static void lower_layer_closure(Ctx* x, int n, int fs, int w) {
    (void)fs;
    switch (x->t->nodes[n].type) {
    case NODE_LAYER_WET: lower_wet_layer(x, n, w); break;
    case NODE_LAYER_BURN: lower_burn_layer(x, n, w); break;
    default: break;
    }
}

// Burn Info's outputs (the attributes; zeros without them, 300 K)
static bool lower_layer_texture(Ctx* x, int n, int* outs) {
    if (x->t->nodes[n].type != NODE_BURN_INFO) return false;
    static const char* const names[5] = { "char", "ember", "burn", "temperature", "wet_layer" };
    for (int k = 0; k < 5; k++) {
        int a = layer_attr_read(x, names[k]);
        if (k == 4 && a == NONE) a = layer_attr_read(x, "wetness");
        outs[k] = a != NONE ? a : const_f(x, k == 3 ? 300.0f : 0.0f);
    }
    return true;
}
