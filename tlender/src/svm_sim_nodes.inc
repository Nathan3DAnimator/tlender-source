// Compiler of the simulation materials' nodes (included by svm_compile.c: uses its Ctx and emit helpers). The
// textures Brick (Blender's properties as p0/p1) and Cracks / Stones / Grains (one instruction, NODE_TEX_CRACKS with
// the CELLS_* mode) are lowered here; Magic, Weave, Ocean and Fibers go through the generic path. The surface shaders
// (water, toon water, fabric, soil, mud, sand, snow, ice, rock, bark, leaf, lava) and the Wetness converter are made
// of the existing instructions: Principled / Glass / Glossy / Translucent / Emission closures mixed by weight, the
// textures above, math, and a bump of the shader's own height (evaluated again at the two bump offsets, as the Bump
// node does). So they cost nothing in the kernel and their energy is the closures' (at most 1).

bool svm_is_sim_shader(int type) { return type >= NODE_SIM_FIRST && type <= NODE_SIM_LAST_SHADER; }

// --- Mesh attributes by name (render_attr.c resolves the names while a render compiles its materials) ---

static SvmAttrFn g_attr_fn;
static void* g_attr_user;

void svm_set_attribute_resolver(SvmAttrFn fn, void* user) {
    g_attr_fn = fn;
    g_attr_user = user;
}

// The Attribute node (Node.image: the attribute's name; prop 1: the UV map) and the Color Attribute node (Node.image:
// the color attribute, "" the first one) read through the render's attribute table. False when there is none to read.
static bool lower_sim_attribute(Ctx* x, int n, int* outs) {
    const Node* nd = &x->t->nodes[n];
    bool color = nd->type == NODE_COLOR_ATTRIBUTE;
    if (!g_attr_fn || (!color && (nd->prop[0] == 1 || !nd->image[0]))) return false;
    int id = g_attr_fn(g_attr_user, nd->image, color);
    if (id < 0) return false;
    int c = alloc_slots(x, 3), v = alloc_slots(x, 3), f = alloc_slots(x, 1), a = alloc_slots(x, 1);
    emit_header(x, NODE_ATTRIBUTE_READ, id, 0, 0, 0);
    emit_out(x, c);
    emit_out(x, v);
    emit_out(x, f);
    emit_out(x, a);
    x->position = true; // varies over the surface (volumes too)
    if (color) {
        outs[0] = c;
        outs[1] = a;
    } else {
        outs[0] = c, outs[1] = v, outs[2] = f, outs[3] = a;
    }
    return true;
}

// The Geometry node's Pointiness: the mesh attribute the render computes (render_attr.c, mesh_pointiness.h). 0 in
// volumes and without a resolver (viewport colors), as Cycles' missing attribute.
static int pointiness_op(Ctx* x) {
    int id = !x->volume && g_attr_fn ? g_attr_fn(g_attr_user, RENDER_ATTR_POINTINESS, false) : -1;
    if (id < 0) return const_f(x, 0.0f);
    int c = alloc_slots(x, 3), v = alloc_slots(x, 3), f = alloc_slots(x, 1), a = alloc_slots(x, 1);
    emit_header(x, NODE_ATTRIBUTE_READ, id, 0, 0, 0);
    emit_out(x, c);
    emit_out(x, v);
    emit_out(x, f);
    emit_out(x, a);
    x->position = true;
    return f;
}

// --- Instruction emitters on operands ---

static int sim_const3(Ctx* x, float a, float b, float c) {
    float v[3] = { a, b, c };
    return const_v(x, v);
}

static int emit_math_c(Ctx* x, int op, int a, int b, int c, bool clamp) {
    int s = alloc_slots(x, 1);
    emit_header(x, NODE_MATH, op, clamp, 0, 0);
    emit_operand(x, a);
    emit_operand(x, b);
    emit_operand(x, c != NONE ? c : const_f(x, 0.0f));
    emit_out(x, s);
    return s;
}
static int sim_mul(Ctx* x, int a, int b) { return emit_math(x, MATH_MULTIPLY, a, b); }
static int sim_add(Ctx* x, int a, int b) { return emit_math(x, MATH_ADD, a, b); }
static int sim_sub(Ctx* x, int a, int b) { return emit_math(x, MATH_SUBTRACT, a, b); }
static int sim_madd(Ctx* x, int a, int b, int c) { return emit_math_c(x, MATH_MULTIPLY_ADD, a, b, c, false); } // a*b+c
static int sim_one_minus(Ctx* x, int a) { return emit_math(x, MATH_SUBTRACT, const_f(x, 1.0f), a); }
static int sim_sat(Ctx* x, int a) { return emit_math_c(x, MATH_ADD, a, const_f(x, 0.0f), NONE, true); }
static int sim_mulk(Ctx* x, int a, float k) { return emit_math(x, MATH_MULTIPLY, a, const_f(x, k)); }

// mapped smoothly from [lo, hi] to [0, 1] (clamped)
static int sim_smooth(Ctx* x, int v, int lo, int hi) {
    int s = alloc_slots(x, 1);
    emit_header(x, NODE_MAP_RANGE, MAP_RANGE_SMOOTHSTEP, 1, 0, 0);
    emit_operand(x, v);
    emit_operand(x, lo);
    emit_operand(x, hi);
    emit_operand(x, const_f(x, 0.0f));
    emit_operand(x, const_f(x, 1.0f));
    emit_operand(x, const_f(x, 4.0f));
    emit_out(x, s);
    return s;
}
static int sim_smoothk(Ctx* x, int v, float lo, float hi) { return sim_smooth(x, v, const_f(x, lo), const_f(x, hi)); }

// a + (b - a) * t on colors / vectors (Mix, Blend Mix, factor clamped)
static int sim_mix3(Ctx* x, int t, int a, int b) {
    int s = alloc_slots(x, 3);
    float zero[3] = { 0, 0, 0 };
    emit_header(x, NODE_MIX, MIX_DATA_COLOR, BLEND_MIX, 1, 0);
    emit_operand(x, t);
    emit_operand(x, const_f(x, 0.0f));
    emit_operand(x, const_f(x, 0.0f));
    emit_operand(x, const_v(x, zero));
    emit_operand(x, const_v(x, zero));
    emit_operand(x, a);
    emit_operand(x, b);
    emit_out(x, -1);
    emit_out(x, -1);
    emit_out(x, s);
    return s;
}
static int sim_mix1(Ctx* x, int t, int a, int b) { return sim_madd(x, sim_sub(x, b, a), t, a); }
static int sim_scale3(Ctx* x, int v, int s) { return emit_vmath(x, VMATH_SCALE, v, NONE, s, false); }

static int sim_combine(Ctx* x, int a, int b, int c) {
    int s = alloc_slots(x, 3);
    emit_header(x, NODE_COMBINE_XYZ, 0, 0, 0, 0);
    emit_operand(x, a);
    emit_operand(x, b);
    emit_operand(x, c);
    emit_out(x, s);
    return s;
}
// the three components (base, base + 1, base + 2)
static int sim_separate(Ctx* x, int v) {
    int s = alloc_slots(x, 3);
    emit_header(x, NODE_SEPARATE_XYZ, 0, 0, 0, 0);
    emit_operand(x, v);
    emit_out(x, s);
    emit_out(x, s + 1);
    emit_out(x, s + 2);
    return s;
}

// one output of a node instruction (all the others not written); NONE inputs are zeros
static int sim_instr(Ctx* x, int type, int p0, int p1, int p2, const int* ins, int nin, const int* out_sizes, int nout, int want) {
    int s = alloc_slots(x, out_sizes[want]);
    emit_header(x, type, p0, p1, p2, 0);
    for (int i = 0; i < nin; i++) emit_operand(x, ins[i]);
    for (int o = 0; o < nout; o++) emit_out(x, o == want ? s : -1);
    return s;
}

// Object coordinates (Texture Coordinate > Object): the textures of a shader follow the object, in its units
static int sim_object_coords(Ctx* x) {
    static const int sizes[NOUT_TEX_COORD] = { 3, 3, 3, 3, 3, 3, 3 };
    x->position = true;
    return sim_instr(x, NODE_TEX_COORD, 0, 0, 0, NULL, 0, sizes, NOUT_TEX_COORD, 3);
}

static int sim_noise(Ctx* x, int vec, int scale, float detail, float roughness, float distortion) {
    int ins[NIN_TEX_NOISE] = { vec, const_f(x, 0.0f), scale, const_f(x, detail), const_f(x, roughness), const_f(x, 2.0f),
                                const_f(x, 0.0f), const_f(x, 1.0f), const_f(x, distortion) };
    static const int sizes[NOUT_TEX_NOISE] = { 1, 3 };
    return sim_instr(x, NODE_TEX_NOISE, 2, NOISE_FBM, 1, ins, NIN_TEX_NOISE, sizes, NOUT_TEX_NOISE, 0);
}

typedef struct SimCells {
    int gap, height, random, dist, rvec;
} SimCells;

static SimCells sim_cells(Ctx* x, int mode, int vec, int scale, int width, int distortion, int detail, int randomness, int roundness) {
    SimCells c;
    x->hair = true; // the extended kernel module (kernel_svm.h: the simulation textures)
    c.gap = alloc_slots(x, 1);
    c.height = alloc_slots(x, 1);
    c.random = alloc_slots(x, 1);
    c.dist = alloc_slots(x, 1);
    c.rvec = alloc_slots(x, 3);
    emit_header(x, NODE_TEX_CRACKS, mode, 0, 0, 0);
    int ins[NIN_TEX_CELLS] = { vec, scale, width, distortion, detail, randomness, roundness };
    for (int i = 0; i < NIN_TEX_CELLS; i++) emit_operand(x, ins[i]);
    emit_out(x, c.gap);
    emit_out(x, c.height);
    emit_out(x, c.random);
    emit_out(x, c.dist);
    emit_out(x, c.rvec);
    return c;
}
static SimCells sim_cells_k(Ctx* x, int mode, int vec, int scale, float width, float distortion, float detail, float roundness) {
    return sim_cells(x, mode, vec, scale, const_f(x, width), const_f(x, distortion), const_f(x, detail), const_f(x, 1.0f),
                     const_f(x, roundness));
}

static int sim_ocean(Ctx* x, int vec, int scale, int direction, float spread, float chop, float waves, int time, int want) {
    x->hair = true;
    int ins[NIN_TEX_OCEAN] = { vec, scale, direction, const_f(x, spread), const_f(x, chop), const_f(x, waves), time };
    static const int sizes[NOUT_TEX_OCEAN] = { 1, 1 };
    return sim_instr(x, NODE_TEX_OCEAN, 0, 0, 0, ins, NIN_TEX_OCEAN, sizes, NOUT_TEX_OCEAN, want);
}

// --- Closure emitters (operand 0: the weight) ---

typedef struct SimPrincipled {
    int op[NIN_BSDF_PRINCIPLED];
} SimPrincipled;

// The Principled BSDF's defaults, its normals the shading normal and its tangent the surface's
static void sim_pbr_init(Ctx* x, SimPrincipled* p) {
    Node def;
    node_init(&def, NODE_BSDF_PRINCIPLED);
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    for (int i = 0; i < NIN_BSDF_PRINCIPLED; i++) {
        if (d->in[i].flags & SOCKF_IMPLICIT_NORMAL) p->op[i] = implicit_op(x, 0);
        else if (d->in[i].flags & SOCKF_IMPLICIT_TANGENT) p->op[i] = implicit_op(x, 1);
        else p->op[i] = d->in[i].type == SOCK_FLOAT ? const_f(x, def.in[i][0]) : const_v(x, def.in[i]);
    }
}
enum { PBR_BASE = 0, PBR_METALLIC = 1, PBR_ROUGH = 2, PBR_IOR = 3, PBR_NORMAL = 5, PBR_SSS = 7, PBR_SSS_RADIUS = 8,
       PBR_SSS_SCALE = 9, PBR_SPEC = 12, PBR_ANISO = 14, PBR_TRANSMISSION = 17, PBR_COAT = 18, PBR_COAT_ROUGH = 19,
       PBR_COAT_NORMAL = 22, PBR_SHEEN = 23, PBR_SHEEN_ROUGH = 24, PBR_SHEEN_TINT = 25, PBR_EMISSION = 26,
       PBR_EMISSION_STRENGTH = 27 };

static void sim_pbr_emit(Ctx* x, const SimPrincipled* p, int w) {
    emit_header(x, NODE_BSDF_PRINCIPLED, DIST_MULTI_GGX, 0, 0, 0);
    emit_operand(x, w);
    for (int i = 0; i < NIN_BSDF_PRINCIPLED; i++) emit_operand(x, p->op[i]);
}

static void sim_closure(Ctx* x, int type, int p0, int w, const int* ins, int nin) {
    emit_header(x, type, p0, 0, 0, 0);
    emit_operand(x, w);
    for (int i = 0; i < nin; i++) emit_operand(x, ins[i]);
}
static void sim_glass(Ctx* x, int w, int color, int rough, int ior, int N) {
    int ins[NIN_BSDF_GLASS] = { color, rough, ior, N };
    sim_closure(x, NODE_BSDF_GLASS, DIST_MULTI_GGX, w, ins, NIN_BSDF_GLASS);
}
static void sim_glossy(Ctx* x, int w, int color, int rough, int N) {
    int ins[NIN_BSDF_GLOSSY] = { color, rough, const_f(x, 0.0f), const_f(x, 0.0f), N, implicit_op(x, 1) };
    sim_closure(x, NODE_BSDF_GLOSSY, DIST_GGX, w, ins, NIN_BSDF_GLOSSY);
}
static void sim_diffuse(Ctx* x, int w, int color, int rough, int N) {
    int ins[NIN_BSDF_DIFFUSE] = { color, rough, N };
    sim_closure(x, NODE_BSDF_DIFFUSE, 0, w, ins, NIN_BSDF_DIFFUSE);
}
static void sim_translucent(Ctx* x, int w, int color, int N) {
    int ins[NIN_BSDF_TRANSLUCENT] = { color, N };
    sim_closure(x, NODE_BSDF_TRANSLUCENT, 0, w, ins, NIN_BSDF_TRANSLUCENT);
}
static void sim_emission(Ctx* x, int w, int color, int strength) {
    int ins[NIN_EMISSION] = { color, strength };
    sim_closure(x, NODE_EMISSION, 0, w, ins, NIN_EMISSION);
}
// the two branch weights of a mix by fac: w (1 - fac) and w fac
static void sim_split(Ctx* x, int w, int fac, int* wa, int* wb) {
    *wa = alloc_slots(x, 1);
    *wb = alloc_slots(x, 1);
    emit_header(x, SVM_OP_MIX_WEIGHT, 0, 0, 0, 0);
    emit_operand(x, w);
    emit_operand(x, fac);
    emit_out(x, *wa);
    emit_out(x, *wb);
}

// --- Inputs ---

static int sim_in(Ctx* x, int n, int i) { return compile_input(x, n, i); }
// an unlinked input whose value is at most `v` (a part of the shader that can be left out)
static bool sim_in_const_le(Ctx* x, int n, int i, float v) {
    return nodetree_input_link(x->t, n, i) < 0 && x->t->nodes[n].in[i][0] <= v;
}
static float sim_in_value(Ctx* x, int n, int i) { return x->t->nodes[n].in[i][0]; }

// --- The shader's own bump ---

typedef struct SimVals {
    int v[8]; // values a shader's height evaluation also makes for its color (only in the main context)
} SimVals;
typedef int (*SimHeightFn)(Ctx* x, int n, SimVals* vals); // vals NULL: only the height (at a bump offset)

// The shader's height at the point and at the two offsets into a Bump (as compile_bump): the new shading normal.
static int sim_bump(Ctx* x, int n, int strength, int distance, int normal, SimHeightFn fn, SimVals* vals) {
    static int saved_memo[MAX_BUMP_NEST][NT_MAX_NODES][NODE_MAX_OUT];
    static int saved_implicit[MAX_BUMP_NEST][4];
    int h0 = fn(x, n, vals), hd[2];
    if (x->bump_level >= MAX_BUMP_NEST) {
        fail(x, "Nodes de relevo aninhados demais.");
        return normal;
    }
    int lvl = x->bump_level++;
    memcpy(saved_memo[lvl], x->memo, sizeof x->memo);
    memcpy(saved_implicit[lvl], x->implicit, sizeof x->implicit);
    int saved_axis = x->axis;
    float saved_fw = x->bump_fw, fw = 0.1f;
    for (int k = 0; k < 2; k++) {
        reset_context(x);
        x->axis = k + 1;
        x->bump_fw = fw;
        emit_header(x, SVM_OP_BUMP_OFFSET, x->axis, float_bits(fw), 0, 0);
        hd[k] = fn(x, n, NULL);
    }
    x->axis = saved_axis;
    x->bump_fw = saved_fw;
    emit_header(x, SVM_OP_BUMP_OFFSET, saved_axis, float_bits(saved_fw), 0, 0);
    memcpy(x->memo, saved_memo[lvl], sizeof x->memo);
    memcpy(x->implicit, saved_implicit[lvl], sizeof x->implicit);
    x->bump_level--;
    int out = alloc_slots(x, 3);
    emit_header(x, NODE_BUMP, 0, float_bits(fw), 0, 0);
    emit_operand(x, strength);
    emit_operand(x, distance);
    emit_operand(x, h0);
    emit_operand(x, normal);
    emit_out(x, out);
    emit_operand(x, hd[0]);
    emit_operand(x, hd[1]);
    return out;
}

// bump distance for features 1 / scale apart: the slopes keep their look when the scale changes
static int sim_bump_dist(Ctx* x, int scale, float k) {
    int s = emit_math(x, MATH_MAXIMUM, scale, const_f(x, 1e-3f));
    return emit_math(x, MATH_DIVIDE, const_f(x, k), s);
}

// --- Wetness (also inside soil, mud and sand): darker (porous materials soak water), smoother, a water coat ---

static void sim_wet(Ctx* x, int color, int rough, int wet, int porosity, int* c_out, int* r_out, int* coat_out) {
    int k = sim_madd(x, sim_mul(x, porosity, wet), const_f(x, 1.5f), const_f(x, 1.0f)); // 1 + 1.5 p w
    int comp = sim_separate(x, color);
    int r = emit_math(x, MATH_POWER, emit_math(x, MATH_MAXIMUM, comp, const_f(x, 0.0f)), k);
    int g = emit_math(x, MATH_POWER, emit_math(x, MATH_MAXIMUM, comp + 1, const_f(x, 0.0f)), k);
    int b = emit_math(x, MATH_POWER, emit_math(x, MATH_MAXIMUM, comp + 2, const_f(x, 0.0f)), k);
    int dark = sim_one_minus(x, sim_mulk(x, sim_mul(x, porosity, wet), 0.35f));
    *c_out = sim_scale3(x, sim_combine(x, r, g, b), dark);
    *r_out = sim_mix1(x, wet, rough, const_f(x, 0.08f));
    *coat_out = sim_smoothk(x, wet, 0.35f, 1.0f);
}

// --- Textures ---

static bool lower_sim_texture(Ctx* x, int n, int* outs) {
    const Node* nd = &x->t->nodes[n];
    switch (nd->type) {
    case NODE_TEX_MAGIC:
    case NODE_TEX_WEAVE:
    case NODE_TEX_OCEAN:
    case NODE_TEX_FIBERS: { // the generic layout: every input, every output, prop 0
        const NodeDef* d = node_def(nd->type);
        int ins[NODE_MAX_IN];
        for (int i = 0; i < d->nin; i++) ins[i] = sim_in(x, n, i);
        for (int o = 0; o < d->nout; o++) outs[o] = alloc_slots(x, sock_size(d->out[o].type));
        x->hair = true;
        emit_header(x, nd->type, nd->prop[0], 0, 0, 0);
        for (int i = 0; i < d->nin; i++) emit_operand(x, ins[i]);
        for (int o = 0; o < d->nout; o++) emit_out(x, outs[o]);
        return true;
    }
    case NODE_TEX_BRICK: { // the frequencies are props (index + 1)
        x->hair = true;
        int ins[NIN_TEX_BRICK];
        for (int i = 0; i < NIN_TEX_BRICK; i++) ins[i] = sim_in(x, n, i);
        int c = alloc_slots(x, 3), f = alloc_slots(x, 1);
        emit_header(x, NODE_TEX_BRICK, nd->prop[0] + 1, nd->prop[1] + 1, 0, 0);
        for (int i = 0; i < NIN_TEX_BRICK; i++) emit_operand(x, ins[i]);
        emit_out(x, c);
        emit_out(x, f);
        outs[0] = c;
        outs[1] = f;
        return true;
    }
    case NODE_TEX_CRACKS: {
        SimCells c = sim_cells(x, CELLS_CRACKS, sim_in(x, n, 0), sim_in(x, n, 1), sim_in(x, n, 2), sim_in(x, n, 3),
                               sim_in(x, n, 4), sim_in(x, n, 6), sim_in(x, n, 5));
        outs[0] = c.gap, outs[1] = c.height, outs[2] = c.random, outs[3] = c.dist;
        return true;
    }
    case NODE_TEX_STONES: {
        SimCells c = sim_cells(x, CELLS_STONES, sim_in(x, n, 0), sim_in(x, n, 1), sim_in(x, n, 2), sim_in(x, n, 4),
                               const_f(x, 0.0f), sim_in(x, n, 5), sim_in(x, n, 3));
        outs[0] = c.gap, outs[1] = c.height, outs[2] = c.random;
        outs[3] = emit_vmath(x, VMATH_MULTIPLY_ADD, c.rvec, sim_const3(x, 0.5f, 0.5f, 0.5f), NONE, false); // to [0, 1]
        return true;
    }
    case NODE_TEX_GRAINS: {
        SimCells c = sim_cells(x, CELLS_GRAINS, sim_in(x, n, 0), sim_in(x, n, 1), sim_in(x, n, 2), const_f(x, 0.0f),
                               const_f(x, 0.0f), sim_in(x, n, 3), const_f(x, 0.0f));
        outs[0] = c.height, outs[1] = c.random, outs[2] = c.rvec, outs[3] = c.gap;
        return true;
    }
    case NODE_SIM_WETNESS: {
        int c, r, coat;
        sim_wet(x, sim_in(x, n, 0), sim_in(x, n, 1), sim_in(x, n, 2), sim_in(x, n, 3), &c, &r, &coat);
        outs[0] = c, outs[1] = r, outs[2] = coat;
        return true;
    }
    default: return lower_layer_texture(x, n, outs);
    }
}

// --- Surface shaders ---

// Water: the ocean texture plus ripples bump the glass; without the Volume output linked, the glass tints what is seen
// through it by the length travelled inside (backfacing hits: e^-(1 - color) density length).
enum { WA_COLOR, WA_DENSITY, WA_ROUGH, WA_IOR, WA_NORMAL, WA_SCALE, WA_HEIGHT, WA_RIPPLES, WA_DIR, WA_TIME, WA_FOAM,
       WA_FOAM_COLOR, WA_FOAM_MASK };

static int water_height(Ctx* x, int n, SimVals* v) {
    int co = sim_object_coords(x);
    int scale = sim_in(x, n, WA_SCALE);
    int h = sim_ocean(x, co, scale, sim_in(x, n, WA_DIR), 0.5f, 0.5f, 8.0f, sim_in(x, n, WA_TIME), 0);
    if (v) v->v[0] = sim_ocean(x, co, scale, sim_in(x, n, WA_DIR), 0.5f, 0.5f, 8.0f, sim_in(x, n, WA_TIME), 1);
    if (!sim_in_const_le(x, n, WA_RIPPLES, 0.0f)) {
        int r = sim_noise(x, co, sim_mulk(x, scale, 7.0f), 3.0f, 0.55f, 0.0f);
        h = sim_madd(x, sim_in(x, n, WA_RIPPLES), sim_mulk(x, r, 0.35f), h);
    }
    return h;
}

static void lower_water(Ctx* x, int n, int fs, int w) {
    if (x->volume) {
        if (fs != 1) return;
        int ins[NIN_VOLUME_ABSORPTION] = { sim_in(x, n, WA_COLOR), sim_in(x, n, WA_DENSITY) };
        sim_closure(x, NODE_VOLUME_ABSORPTION, 0, w, ins, NIN_VOLUME_ABSORPTION);
        return;
    }
    if (fs != 0) return;
    SimVals v;
    int scale = sim_in(x, n, WA_SCALE);
    int N = sim_bump(x, n, sim_in(x, n, WA_HEIGHT), sim_bump_dist(x, scale, 0.25f), sim_in(x, n, WA_NORMAL), water_height, &v);
    int color;
    if (output_linked(x->t, n, 1)) {
        color = sim_const3(x, 1.0f, 1.0f, 1.0f);
    } else {
        static const int gs[NOUT_GEOMETRY] = { 3, 3, 3, 3, 3, 1 };
        static const int ls[NOUT_LIGHT_PATH] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
        x->position = true;
        int back = sim_instr(x, NODE_GEOMETRY, 0, 0, 0, NULL, 0, gs, NOUT_GEOMETRY, 5);
        int len = sim_instr(x, NODE_LIGHT_PATH, 0, 0, 0, NULL, 0, ls, NOUT_LIGHT_PATH, 7);
        int d = sim_mul(x, sim_mul(x, back, emit_math(x, MATH_MINIMUM, len, const_f(x, 1e4f))), sim_in(x, n, WA_DENSITY));
        int comp = sim_separate(x, emit_vmath(x, VMATH_SUBTRACT, sim_const3(x, 1, 1, 1), sim_in(x, n, WA_COLOR), NONE, false));
        int e[3];
        for (int k = 0; k < 3; k++) e[k] = emit_math(x, MATH_EXPONENT, sim_mulk(x, sim_mul(x, comp + k, d), -1.0f), const_f(x, 0.0f));
        color = sim_combine(x, e[0], e[1], e[2]);
    }
    bool foam = !(sim_in_const_le(x, n, WA_FOAM, 0.0f) && sim_in_const_le(x, n, WA_FOAM_MASK, 0.0f));
    int wg = w, wf = NONE;
    if (foam) {
        int crest = sim_smoothk(x, v.v[0], 0.15f, 0.55f);
        int f = emit_math_c(x, MATH_MULTIPLY_ADD, sim_in(x, n, WA_FOAM), crest, sim_in(x, n, WA_FOAM_MASK), true);
        sim_split(x, w, f, &wg, &wf);
    }
    sim_glass(x, wg, color, sim_in(x, n, WA_ROUGH), sim_in(x, n, WA_IOR), N);
    if (foam) sim_diffuse(x, wf, sim_in(x, n, WA_FOAM_COLOR), const_f(x, 0.5f), N);
}

// Toon water: deep to shallow in bands by the view angle, foam cells drifting with the time, a crisp fresnel highlight
enum { WT_SHALLOW, WT_DEEP, WT_BANDS, WT_HIGHLIGHT, WT_NORMAL, WT_FOAM_COLOR, WT_FOAM, WT_FOAM_SCALE, WT_FOAM_MASK, WT_TIME };

static void lower_water_toon(Ctx* x, int n, int w) {
    int N = sim_in(x, n, WT_NORMAL);
    static const int lws[NOUT_LAYER_WEIGHT] = { 1, 1 };
    int lwi[NIN_LAYER_WEIGHT] = { const_f(x, 0.35f), N };
    int facing = sim_instr(x, NODE_LAYER_WEIGHT, 0, 0, 0, lwi, NIN_LAYER_WEIGHT, lws, NOUT_LAYER_WEIGHT, 1);
    int t = sim_one_minus(x, facing);
    int bands = emit_math(x, MATH_MAXIMUM, sim_in(x, n, WT_BANDS), const_f(x, 1.0f));
    int q = emit_math(x, MATH_FLOOR, emit_math(x, MATH_MINIMUM, sim_mul(x, t, bands), sim_sub(x, bands, const_f(x, 1e-4f))), const_f(x, 0.0f));
    q = emit_math_c(x, MATH_DIVIDE, q, emit_math(x, MATH_MAXIMUM, sim_sub(x, bands, const_f(x, 1.0f)), const_f(x, 1.0f)), NONE, true);
    int color = sim_mix3(x, q, sim_in(x, n, WT_DEEP), sim_in(x, n, WT_SHALLOW));
    if (!(sim_in_const_le(x, n, WT_FOAM, 0.0f) && sim_in_const_le(x, n, WT_FOAM_MASK, 0.0f))) {
        int time = sim_in(x, n, WT_TIME);
        int co = emit_vmath(x, VMATH_ADD, sim_object_coords(x), sim_scale3(x, sim_const3(x, 0.08f, 0.05f, 0.0f), time), NONE, false);
        static const int ns[NOUT_TEX_NOISE] = { 1, 3 };
        int ni[NIN_TEX_NOISE] = { co, const_f(x, 0.0f), const_f(x, 3.0f), const_f(x, 2.0f), const_f(x, 0.5f), const_f(x, 2.0f),
                                     const_f(x, 0.0f), const_f(x, 1.0f), const_f(x, 0.6f) };
        int warp = sim_instr(x, NODE_TEX_NOISE, 2, NOISE_FBM, 1, ni, NIN_TEX_NOISE, ns, NOUT_TEX_NOISE, 1);
        static const int vs[NOUT_TEX_VORONOI] = { 1, 3, 3 };
        int vi[NIN_TEX_VORONOI] = { warp, sim_in(x, n, WT_FOAM_SCALE), const_f(x, 1.0f) };
        int dist = sim_instr(x, NODE_TEX_VORONOI, VORONOI_F1, VORONOI_EUCLIDEAN, 0, vi, NIN_TEX_VORONOI, vs, NOUT_TEX_VORONOI, 0);
        int foam = emit_math(x, MATH_LESS_THAN, dist, sim_mulk(x, sim_in(x, n, WT_FOAM), 0.25f));
        foam = emit_math(x, MATH_MAXIMUM, foam, sim_in(x, n, WT_FOAM_MASK));
        color = sim_mix3(x, foam, color, sim_in(x, n, WT_FOAM_COLOR));
    }
    int we = w, wg = NONE;
    bool hl = !sim_in_const_le(x, n, WT_HIGHLIGHT, 0.0f);
    if (hl) {
        int fi[NIN_FRESNEL] = { const_f(x, 1.333f), N };
        static const int fsz[1] = { 1 };
        int fr = sim_instr(x, NODE_FRESNEL, 0, 0, 0, fi, NIN_FRESNEL, fsz, 1, 0);
        int thr = sim_madd(x, sim_in(x, n, WT_HIGHLIGHT), const_f(x, -0.5f), const_f(x, 0.6f));
        sim_split(x, w, emit_math(x, MATH_GREATER_THAN, fr, thr), &we, &wg);
    }
    sim_emission(x, we, color, const_f(x, 1.0f));
    if (hl) sim_glossy(x, wg, sim_const3(x, 1, 1, 1), const_f(x, 0.08f), N);
    x->c->emission_estimate += 1.0f;
}

// Fabric: a weave (pattern by type) colors the threads and bumps the surface; the Principled BSDF's sheen is the fuzz,
// silk is anisotropic and smoother; Translucency mixes in light passing through the cloth.
enum { FA_COLOR, FA_SECONDARY, FA_SCALE, FA_STRENGTH, FA_FUZZ, FA_TRANSLUCENCY, FA_NORMAL, FA_VECTOR };
enum { FABRIC_COTTON, FABRIC_DENIM, FABRIC_SILK, FABRIC_VELVET, FABRIC_WOOL };
static const int FABRIC_PATTERN[5] = { WEAVE_PLAIN, WEAVE_TWILL, WEAVE_SATIN, WEAVE_PLAIN, WEAVE_BASKET };
static const float FABRIC_WIDTH[5] = { 0.85f, 0.9f, 0.95f, 0.8f, 0.8f };
static const float FABRIC_FIBERS[5] = { 0.6f, 0.5f, 0.15f, 0.3f, 1.0f };
static const float FABRIC_ROUGH[5] = { 0.85f, 0.8f, 0.3f, 0.6f, 0.95f };
static const float FABRIC_SHEEN[5] = { 0.7f, 0.4f, 0.3f, 2.0f, 1.2f }; // times Fuzz
static const float FABRIC_SHEEN_ROUGH[5] = { 0.5f, 0.5f, 0.3f, 0.25f, 0.6f };
static const float FABRIC_SPEC[5] = { 0.3f, 0.3f, 0.6f, 0.25f, 0.2f };
static const float FABRIC_ANISO[5] = { 0.0f, 0.0f, 0.7f, 0.0f, 0.0f };
static const float FABRIC_BUMP[5] = { 1.0f, 1.0f, 0.5f, 0.15f, 1.2f };
static const float FABRIC_RANDOM[5] = { 0.15f, 0.25f, 0.05f, 0.05f, 0.2f };

static int fabric_type(Ctx* x, int n) {
    int t = x->t->nodes[n].prop[0];
    return t >= 0 && t < 5 ? t : 0;
}

static int fabric_height(Ctx* x, int n, SimVals* v) {
    int ty = fabric_type(x, n);
    int ins[NIN_TEX_WEAVE] = { sim_in(x, n, FA_VECTOR), sim_in(x, n, FA_SCALE), const_f(x, FABRIC_WIDTH[ty]), sim_in(x, n, FA_COLOR),
                               sim_in(x, n, FA_SECONDARY), const_f(x, FABRIC_FIBERS[ty]), const_f(x, FABRIC_RANDOM[ty]) };
    x->hair = true;
    int c = alloc_slots(x, 3), h = alloc_slots(x, 1);
    emit_header(x, NODE_TEX_WEAVE, FABRIC_PATTERN[ty], 0, 0, 0);
    for (int i = 0; i < NIN_TEX_WEAVE; i++) emit_operand(x, ins[i]);
    emit_out(x, v ? c : -1);
    emit_out(x, h);
    emit_out(x, -1);
    if (v) v->v[0] = c;
    return h;
}

static void lower_fabric(Ctx* x, int n, int w) {
    int ty = fabric_type(x, n);
    SimVals v;
    int strength = sim_mulk(x, sim_in(x, n, FA_STRENGTH), FABRIC_BUMP[ty]);
    int N = sim_bump(x, n, strength, sim_bump_dist(x, sim_in(x, n, FA_SCALE), 0.15f), sim_in(x, n, FA_NORMAL), fabric_height, &v);
    int base = ty == FABRIC_VELVET ? sim_in(x, n, FA_COLOR) : v.v[0];
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = base;
    p.op[PBR_ROUGH] = const_f(x, FABRIC_ROUGH[ty]);
    p.op[PBR_NORMAL] = p.op[PBR_COAT_NORMAL] = N;
    p.op[PBR_SPEC] = const_f(x, FABRIC_SPEC[ty]);
    p.op[PBR_ANISO] = const_f(x, FABRIC_ANISO[ty]);
    p.op[PBR_SHEEN] = sim_sat(x, sim_mulk(x, sim_in(x, n, FA_FUZZ), FABRIC_SHEEN[ty]));
    p.op[PBR_SHEEN_ROUGH] = const_f(x, FABRIC_SHEEN_ROUGH[ty]);
    // velvet's sheen takes the cloth's color (the fibers' tips glow in it)
    if (ty == FABRIC_VELVET) p.op[PBR_SHEEN_TINT] = sim_mix3(x, const_f(x, 0.5f), base, sim_const3(x, 1, 1, 1));
    int wp = w, wt = NONE;
    bool tr = !sim_in_const_le(x, n, FA_TRANSLUCENCY, 0.0f);
    if (tr) sim_split(x, w, sim_mulk(x, sim_in(x, n, FA_TRANSLUCENCY), 0.5f), &wp, &wt);
    sim_pbr_emit(x, &p, wp);
    if (tr) sim_translucent(x, wt, base, N);
}

// Soil: two-tone noise, scattered pebbles (grain cells, a fraction of them present), wetness
enum { SO_COLOR, SO_COLOR2, SO_SCALE, SO_WET, SO_ROUGH, SO_BUMP, SO_NORMAL, SO_PEBBLES, SO_PEBBLE_SCALE, SO_PEBBLE_COLOR, SO_VECTOR };

static int soil_height(Ctx* x, int n, SimVals* v) {
    int vec = sim_in(x, n, SO_VECTOR);
    int nz = sim_noise(x, vec, sim_in(x, n, SO_SCALE), 5.0f, 0.6f, 0.0f);
    SimCells c = sim_cells_k(x, CELLS_GRAINS, vec, sim_in(x, n, SO_PEBBLE_SCALE), 0.85f, 0.3f, 0.0f, 0.0f);
    int present = emit_math(x, MATH_LESS_THAN, c.random, sim_in(x, n, SO_PEBBLES));
    int pm = sim_mul(x, present, sim_one_minus(x, c.gap));
    if (v) {
        v->v[0] = nz;
        v->v[1] = pm;
        v->v[2] = c.random;
    }
    return sim_madd(x, sim_mul(x, present, c.height), const_f(x, 0.6f), sim_mulk(x, nz, 0.5f));
}

static void lower_soil(Ctx* x, int n, int w) {
    SimVals v;
    int N = sim_bump(x, n, sim_in(x, n, SO_BUMP), sim_bump_dist(x, sim_in(x, n, SO_SCALE), 0.2f), sim_in(x, n, SO_NORMAL),
                     soil_height, &v);
    int base = sim_mix3(x, sim_smoothk(x, v.v[0], 0.35f, 0.65f), sim_in(x, n, SO_COLOR), sim_in(x, n, SO_COLOR2));
    int pc = sim_scale3(x, sim_in(x, n, SO_PEBBLE_COLOR), sim_madd(x, v.v[2], const_f(x, 0.6f), const_f(x, 0.7f)));
    base = sim_mix3(x, v.v[1], base, pc);
    int c, r, coat;
    sim_wet(x, base, sim_in(x, n, SO_ROUGH), sim_in(x, n, SO_WET), const_f(x, 0.7f), &c, &r, &coat);
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = c;
    p.op[PBR_ROUGH] = r;
    p.op[PBR_SPEC] = const_f(x, 0.3f);
    p.op[PBR_COAT] = sim_mulk(x, coat, 0.6f);
    p.op[PBR_COAT_ROUGH] = const_f(x, 0.05f);
    p.op[PBR_NORMAL] = N;
    sim_pbr_emit(x, &p, w);
}

// Mud: dark wet soil, glossy flat puddles where it is wettest, cracks of dried plates as it dries
enum { MU_COLOR, MU_WET, MU_SCALE, MU_BUMP, MU_NORMAL, MU_PUDDLES, MU_PUDDLE_SCALE, MU_CRACKS, MU_CRACK_SCALE, MU_VECTOR };

static int mud_dryness(Ctx* x, int n) { return sim_smoothk(x, sim_in(x, n, MU_WET), 0.75f, 0.25f); }

static int mud_height(Ctx* x, int n, SimVals* v) {
    int vec = sim_in(x, n, MU_VECTOR);
    int nz = sim_noise(x, vec, sim_in(x, n, MU_SCALE), 4.0f, 0.55f, 0.0f);
    int h = sim_mulk(x, nz, 0.4f);
    int cr = const_f(x, 0.0f);
    if (!sim_in_const_le(x, n, MU_CRACKS, 0.0f)) {
        SimCells c = sim_cells_k(x, CELLS_CRACKS, vec, sim_in(x, n, MU_CRACK_SCALE), 0.06f, 0.4f, 0.6f, 0.5f);
        int amount = sim_mul(x, sim_in(x, n, MU_CRACKS), mud_dryness(x, n));
        cr = sim_mul(x, c.gap, amount);
        h = sim_madd(x, sim_mul(x, c.height, amount), const_f(x, 0.6f), h);
        h = sim_madd(x, cr, const_f(x, -0.4f), h);
    }
    if (v) {
        v->v[0] = nz;
        v->v[1] = cr;
    }
    return h;
}

static void lower_mud(Ctx* x, int n, int w) {
    int vec = sim_in(x, n, MU_VECTOR), wet = sim_in(x, n, MU_WET);
    int pud = const_f(x, 0.0f);
    if (!sim_in_const_le(x, n, MU_PUDDLES, 0.0f)) {
        int pn = sim_noise(x, vec, sim_in(x, n, MU_PUDDLE_SCALE), 2.0f, 0.5f, 0.0f);
        int thr = sim_one_minus(x, sim_mulk(x, sim_in(x, n, MU_PUDDLES), 0.5f));
        pud = sim_smooth(x, pn, thr, sim_add(x, thr, const_f(x, 0.04f)));
        pud = sim_mul(x, pud, sim_smoothk(x, wet, 0.2f, 0.7f));
    }
    SimVals v;
    int N = sim_bump(x, n, sim_mul(x, sim_in(x, n, MU_BUMP), sim_one_minus(x, pud)),
                     sim_bump_dist(x, sim_in(x, n, MU_SCALE), 0.2f), sim_in(x, n, MU_NORMAL), mud_height, &v);
    int base = sim_scale3(x, sim_in(x, n, MU_COLOR), sim_madd(x, v.v[0], const_f(x, 0.9f), const_f(x, 0.55f)));
    base = sim_scale3(x, base, sim_one_minus(x, sim_mulk(x, v.v[1], 0.6f)));
    int c, r, coat;
    sim_wet(x, base, const_f(x, 0.85f), wet, const_f(x, 0.8f), &c, &r, &coat);
    c = sim_scale3(x, c, sim_one_minus(x, sim_mulk(x, pud, 0.5f)));
    r = sim_mix1(x, pud, r, const_f(x, 0.02f));
    coat = emit_math(x, MATH_MAXIMUM, coat, pud);
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = c;
    p.op[PBR_ROUGH] = r;
    p.op[PBR_SPEC] = const_f(x, 0.35f);
    p.op[PBR_COAT] = coat;
    p.op[PBR_COAT_ROUGH] = const_f(x, 0.02f);
    p.op[PBR_NORMAL] = N;
    sim_pbr_emit(x, &p, w);
}

// Sparkles of sand and snow: some grains are flat mirrors tilted at random (their facet), a glossy lobe mixed in
static void sim_sparkle_split(Ctx* x, int w, int sparkle, int facet, int N, int* w_rest, int* w_spark, int* spark_N) {
    int comp = sim_separate(x, facet);
    int thr = sim_one_minus(x, sim_mulk(x, sparkle, 0.4f)); // facet.z is uniform in [-1, 1]
    int m = emit_math(x, MATH_GREATER_THAN, comp + 2, thr);
    sim_split(x, w, sim_mulk(x, m, 0.6f), w_rest, w_spark);
    *spark_N = emit_vmath(x, VMATH_NORMALIZE, emit_vmath(x, VMATH_ADD, N, sim_scale3(x, facet, const_f(x, 0.5f)), NONE, false),
                          NONE, NONE, false);
}

// Sand: grains of varied color, wind ripples (a few long ocean waves), sparkles, wetness
enum { SA_COLOR, SA_VARIATION, SA_GRAIN_SCALE, SA_SPARKLE, SA_WET, SA_BUMP, SA_NORMAL, SA_RIPPLES, SA_RIPPLE_SCALE,
       SA_RIPPLE_DIR, SA_VECTOR };

static int sand_height(Ctx* x, int n, SimVals* v) {
    int vec = sim_in(x, n, SA_VECTOR);
    SimCells c = sim_cells_k(x, CELLS_GRAINS, vec, sim_in(x, n, SA_GRAIN_SCALE), 0.95f, 0.0f, 0.0f, 0.0f);
    int h = sim_mulk(x, c.height, 0.1f);
    if (!sim_in_const_le(x, n, SA_RIPPLES, 0.0f)) {
        int rh = sim_ocean(x, vec, sim_in(x, n, SA_RIPPLE_SCALE), sim_in(x, n, SA_RIPPLE_DIR), 0.15f, 0.7f, 3.0f,
                           const_f(x, 0.0f), 0);
        h = sim_madd(x, sim_in(x, n, SA_RIPPLES), rh, h);
    }
    if (v) {
        v->v[0] = c.random;
        v->v[1] = c.rvec;
    }
    return h;
}

static void lower_sand(Ctx* x, int n, int w) {
    SimVals v;
    int N = sim_bump(x, n, sim_in(x, n, SA_BUMP), sim_bump_dist(x, sim_in(x, n, SA_RIPPLE_SCALE), 0.2f), sim_in(x, n, SA_NORMAL),
                     sand_height, &v);
    int var = sim_mul(x, sim_sub(x, v.v[0], const_f(x, 0.5f)), sim_mulk(x, sim_in(x, n, SA_VARIATION), 2.0f));
    int base = sim_scale3(x, sim_in(x, n, SA_COLOR), sim_add(x, const_f(x, 1.0f), var));
    int c, r, coat;
    sim_wet(x, base, const_f(x, 0.9f), sim_in(x, n, SA_WET), const_f(x, 0.6f), &c, &r, &coat);
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = c;
    p.op[PBR_ROUGH] = r;
    p.op[PBR_SPEC] = const_f(x, 0.3f);
    p.op[PBR_COAT] = sim_mulk(x, coat, 0.5f);
    p.op[PBR_COAT_ROUGH] = const_f(x, 0.05f);
    p.op[PBR_NORMAL] = N;
    if (sim_in_const_le(x, n, SA_SPARKLE, 0.0f)) {
        sim_pbr_emit(x, &p, w);
        return;
    }
    int wr, ws, sN;
    sim_sparkle_split(x, w, sim_mul(x, sim_in(x, n, SA_SPARKLE), sim_one_minus(x, coat)), v.v[1], N, &wr, &ws, &sN);
    sim_pbr_emit(x, &p, wr);
    sim_glossy(x, ws, sim_const3(x, 1, 1, 1), const_f(x, 0.04f), sN);
}

// Snow: subsurface scattering, soft noise bump, sparkles of ice grains
enum { SN_COLOR, SN_SSS, SN_SSS_SCALE, SN_SPARKLE, SN_GRAIN_SCALE, SN_ROUGH, SN_BUMP, SN_SCALE, SN_NORMAL, SN_VECTOR };

static int snow_height(Ctx* x, int n, SimVals* v) {
    int vec = sim_in(x, n, SN_VECTOR);
    int h = sim_noise(x, vec, sim_in(x, n, SN_SCALE), 4.0f, 0.55f, 0.0f);
    if (v) {
        SimCells c = sim_cells_k(x, CELLS_GRAINS, vec, sim_in(x, n, SN_GRAIN_SCALE), 0.9f, 0.0f, 0.0f, 0.0f);
        v->v[0] = c.rvec;
    }
    return h;
}

static void lower_snow(Ctx* x, int n, int w) {
    SimVals v;
    int N = sim_bump(x, n, sim_in(x, n, SN_BUMP), sim_bump_dist(x, sim_in(x, n, SN_SCALE), 0.25f), sim_in(x, n, SN_NORMAL),
                     snow_height, &v);
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = sim_in(x, n, SN_COLOR);
    p.op[PBR_ROUGH] = sim_in(x, n, SN_ROUGH);
    p.op[PBR_SSS] = sim_in(x, n, SN_SSS);
    if (!sim_in_const_le(x, n, SN_SSS, 0.0f)) x->sss = true;
    p.op[PBR_SSS_RADIUS] = sim_const3(x, 0.6f, 0.8f, 1.0f);
    p.op[PBR_SSS_SCALE] = sim_in(x, n, SN_SSS_SCALE);
    p.op[PBR_SPEC] = const_f(x, 0.4f);
    p.op[PBR_NORMAL] = N;
    if (sim_in_const_le(x, n, SN_SPARKLE, 0.0f)) {
        sim_pbr_emit(x, &p, w);
        return;
    }
    int wr, ws, sN;
    sim_sparkle_split(x, w, sim_in(x, n, SN_SPARKLE), v.v[0], N, &wr, &ws, &sN);
    sim_pbr_emit(x, &p, wr);
    sim_glossy(x, ws, sim_const3(x, 1, 1, 1), const_f(x, 0.03f), sN);
}

// Ice: clear Principled transmission, frost patches (rough white) and fine cracks inside
enum { IC_COLOR, IC_ROUGH, IC_IOR, IC_FROST, IC_CRACKS, IC_SCALE, IC_BUMP, IC_NORMAL, IC_VECTOR };

static int ice_height(Ctx* x, int n, SimVals* v) {
    int vec = sim_in(x, n, IC_VECTOR), scale = sim_in(x, n, IC_SCALE);
    int f = sim_noise(x, vec, sim_mulk(x, scale, 2.0f), 5.0f, 0.6f, 0.0f);
    int cm = const_f(x, 0.0f);
    if (!sim_in_const_le(x, n, IC_CRACKS, 0.0f)) {
        SimCells c = sim_cells_k(x, CELLS_CRACKS, vec, scale, 0.02f, 0.3f, 0.7f, 0.0f);
        cm = sim_mul(x, c.gap, sim_in(x, n, IC_CRACKS));
    }
    if (v) {
        v->v[0] = f;
        v->v[1] = cm;
    }
    return sim_madd(x, cm, const_f(x, -0.5f), sim_mulk(x, f, 0.3f));
}

static void lower_ice(Ctx* x, int n, int w) {
    SimVals v;
    int N = sim_bump(x, n, sim_in(x, n, IC_BUMP), sim_bump_dist(x, sim_in(x, n, IC_SCALE), 0.2f), sim_in(x, n, IC_NORMAL),
                     ice_height, &v);
    int thr = sim_one_minus(x, sim_in(x, n, IC_FROST));
    int fm = sim_smooth(x, v.v[0], sim_sub(x, thr, const_f(x, 0.1f)), sim_add(x, thr, const_f(x, 0.1f)));
    fm = sim_mul(x, fm, emit_math(x, MATH_GREATER_THAN, sim_in(x, n, IC_FROST), const_f(x, 0.0f)));
    int white = emit_math(x, MATH_MAXIMUM, fm, sim_mulk(x, v.v[1], 0.7f));
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = sim_mix3(x, fm, sim_in(x, n, IC_COLOR), sim_const3(x, 0.95f, 0.97f, 1.0f));
    p.op[PBR_ROUGH] = sim_mix1(x, white, sim_in(x, n, IC_ROUGH), const_f(x, 0.6f));
    p.op[PBR_IOR] = sim_in(x, n, IC_IOR);
    p.op[PBR_TRANSMISSION] = sim_sat(x, sim_one_minus(x, sim_madd(x, fm, const_f(x, 0.8f), sim_mulk(x, v.v[1], 0.5f))));
    p.op[PBR_NORMAL] = N;
    sim_pbr_emit(x, &p, w);
}

// Rock: two-tone fBm, sedimentary strata (distorted bands along Z), dark cracks
enum { RO_COLOR, RO_COLOR2, RO_SCALE, RO_DETAIL, RO_STRATA, RO_CRACKS, RO_ROUGH, RO_BUMP, RO_NORMAL, RO_VECTOR };

static int rock_height(Ctx* x, int n, SimVals* v) {
    int vec = sim_in(x, n, RO_VECTOR), scale = sim_in(x, n, RO_SCALE);
    int ni[NIN_TEX_NOISE] = { vec, const_f(x, 0.0f), scale, sim_in(x, n, RO_DETAIL), const_f(x, 0.55f), const_f(x, 2.0f),
                             const_f(x, 0.0f), const_f(x, 1.0f), const_f(x, 0.2f) };
    static const int ns[NOUT_TEX_NOISE] = { 1, 3 };
    int nz = sim_instr(x, NODE_TEX_NOISE, 2, NOISE_FBM, 1, ni, NIN_TEX_NOISE, ns, NOUT_TEX_NOISE, 0);
    int mf = nz, h = sim_mulk(x, nz, 0.6f);
    if (!sim_in_const_le(x, n, RO_STRATA, 0.0f)) {
        int wi[NIN_TEX_WAVE] = { vec, sim_mulk(x, scale, 0.5f), const_f(x, 6.0f), const_f(x, 3.0f), const_f(x, 1.0f),
                                 const_f(x, 0.5f), const_f(x, 0.0f) };
        static const int wsz[NOUT_TEX_WAVE] = { 3, 1 };
        int st = sim_instr(x, NODE_TEX_WAVE, WAVE_BANDS, 2, WAVE_PROFILE_SIN, wi, NIN_TEX_WAVE, wsz, NOUT_TEX_WAVE, 1);
        mf = sim_mix1(x, sim_in(x, n, RO_STRATA), nz, st);
        h = sim_madd(x, sim_mul(x, st, sim_in(x, n, RO_STRATA)), const_f(x, 0.3f), h);
    }
    int cr = const_f(x, 0.0f);
    if (!sim_in_const_le(x, n, RO_CRACKS, 0.0f)) {
        SimCells c = sim_cells_k(x, CELLS_CRACKS, vec, sim_mulk(x, scale, 1.5f), 0.03f, 0.5f, 0.5f, 0.0f);
        cr = sim_mul(x, c.gap, sim_in(x, n, RO_CRACKS));
        h = sim_madd(x, cr, const_f(x, -0.5f), h);
    }
    if (v) {
        v->v[0] = mf;
        v->v[1] = cr;
    }
    return h;
}

static void lower_rock(Ctx* x, int n, int w) {
    SimVals v;
    int N = sim_bump(x, n, sim_in(x, n, RO_BUMP), sim_bump_dist(x, sim_in(x, n, RO_SCALE), 0.25f), sim_in(x, n, RO_NORMAL),
                     rock_height, &v);
    int base = sim_mix3(x, sim_smoothk(x, v.v[0], 0.3f, 0.7f), sim_in(x, n, RO_COLOR), sim_in(x, n, RO_COLOR2));
    base = sim_scale3(x, base, sim_one_minus(x, sim_mulk(x, v.v[1], 0.7f)));
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = base;
    p.op[PBR_ROUGH] = sim_in(x, n, RO_ROUGH);
    p.op[PBR_SPEC] = const_f(x, 0.35f);
    p.op[PBR_NORMAL] = N;
    sim_pbr_emit(x, &p, w);
}

// Bark: fibers along the axis and deep cracks stretched the same way
enum { BA_COLOR, BA_COLOR2, BA_SCALE, BA_STRETCH, BA_CRACKS, BA_ROUGH, BA_BUMP, BA_NORMAL, BA_VECTOR };

static int bark_height(Ctx* x, int n, SimVals* v) {
    int axis = x->t->nodes[n].prop[0];
    if (axis < 0 || axis > 2) axis = 2;
    int vec = sim_in(x, n, BA_VECTOR), scale = sim_in(x, n, BA_SCALE), stretch = sim_in(x, n, BA_STRETCH);
    int fi[NIN_TEX_FIBERS] = { vec, scale, stretch, const_f(x, 5.0f), const_f(x, 0.6f), const_f(x, 0.4f) };
    x->hair = true;
    int fn = alloc_slots(x, 1), fr = alloc_slots(x, 1);
    emit_header(x, NODE_TEX_FIBERS, axis, 0, 0, 0);
    for (int i = 0; i < NIN_TEX_FIBERS; i++) emit_operand(x, fi[i]);
    emit_out(x, fn);
    emit_out(x, fr);
    int h = sim_madd(x, fr, const_f(x, 0.5f), sim_mulk(x, fn, 0.2f));
    int g = const_f(x, 0.0f);
    if (!sim_in_const_le(x, n, BA_CRACKS, 0.0f)) {
        int comp = sim_separate(x, vec), c[3] = { comp, comp + 1, comp + 2 };
        c[axis] = emit_math(x, MATH_DIVIDE, c[axis], emit_math(x, MATH_MAXIMUM, sim_mulk(x, stretch, 0.5f), const_f(x, 1.0f)));
        SimCells cc = sim_cells_k(x, CELLS_CRACKS, sim_combine(x, c[0], c[1], c[2]), sim_mulk(x, scale, 1.3f), 0.09f, 0.5f, 0.4f, 0.3f);
        g = sim_mul(x, cc.gap, sim_in(x, n, BA_CRACKS));
        h = sim_madd(x, g, const_f(x, -0.8f), h);
    }
    if (v) {
        v->v[0] = fr;
        v->v[1] = g;
    }
    return h;
}

static void lower_bark(Ctx* x, int n, int w) {
    SimVals v;
    int N = sim_bump(x, n, sim_in(x, n, BA_BUMP), sim_bump_dist(x, sim_in(x, n, BA_SCALE), 0.3f), sim_in(x, n, BA_NORMAL),
                     bark_height, &v);
    int base = sim_mix3(x, v.v[0], sim_in(x, n, BA_COLOR2), sim_in(x, n, BA_COLOR));
    base = sim_scale3(x, base, sim_one_minus(x, sim_mulk(x, v.v[1], 0.75f)));
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = base;
    p.op[PBR_ROUGH] = sim_in(x, n, BA_ROUGH);
    p.op[PBR_SPEC] = const_f(x, 0.3f);
    p.op[PBR_NORMAL] = N;
    sim_pbr_emit(x, &p, w);
}

// Leaf: veins from the UV map (a midrib along V at U = 0.5, side veins slanting from it), translucent on both sides
enum { LE_COLOR, LE_TRANSLUCENT, LE_TRANSLUCENCY, LE_VEINS, LE_VEIN_SCALE, LE_ROUGH, LE_NORMAL, LE_VECTOR };

static int leaf_height(Ctx* x, int n, SimVals* v) {
    int uv = sim_separate(x, sim_in(x, n, LE_VECTOR));
    int du = emit_math(x, MATH_ABSOLUTE, sim_sub(x, uv, const_f(x, 0.5f)), const_f(x, 0.0f));
    int mid = sim_one_minus(x, sim_smoothk(x, du, 0.004f, 0.014f));
    int s = emit_math(x, MATH_FRACTION, sim_mul(x, sim_in(x, n, LE_VEIN_SCALE), sim_madd(x, du, const_f(x, -0.8f), uv + 1)), const_f(x, 0.0f));
    int side = sim_smoothk(x, emit_math(x, MATH_ABSOLUTE, sim_sub(x, s, const_f(x, 0.5f)), const_f(x, 0.0f)), 0.44f, 0.5f);
    int veins = sim_mul(x, emit_math(x, MATH_MAXIMUM, mid, sim_mulk(x, side, 0.7f)), sim_in(x, n, LE_VEINS));
    if (v) v->v[0] = veins;
    return veins;
}

static void lower_leaf(Ctx* x, int n, int w) {
    SimVals v;
    int N = sim_bump(x, n, const_f(x, 0.3f), const_f(x, 0.005f), sim_in(x, n, LE_NORMAL), leaf_height, &v);
    int light = emit_vmath(x, VMATH_MINIMUM, sim_scale3(x, sim_in(x, n, LE_COLOR), const_f(x, 1.6f)), sim_const3(x, 1, 1, 1), NONE, false);
    int base = sim_mix3(x, v.v[0], sim_in(x, n, LE_COLOR), light);
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = base;
    p.op[PBR_ROUGH] = sim_in(x, n, LE_ROUGH);
    p.op[PBR_SPEC] = const_f(x, 0.4f);
    p.op[PBR_NORMAL] = N;
    int wp = w, wt = NONE;
    bool tr = !sim_in_const_le(x, n, LE_TRANSLUCENCY, 0.0f);
    if (tr) sim_split(x, w, sim_mulk(x, sim_in(x, n, LE_TRANSLUCENCY), 0.6f), &wp, &wt);
    sim_pbr_emit(x, &p, wp);
    if (tr) sim_translucent(x, wt, sim_in(x, n, LE_TRANSLUCENT), N);
}

// Lava: dark crust plates over glowing cracks; the glow (blackbody) spreads into the plates with the heat
enum { LA_CRUST, LA_TEMP, LA_HEAT, LA_STRENGTH, LA_SCALE, LA_WIDTH, LA_FLOW, LA_BUMP, LA_NORMAL, LA_VECTOR };

static int lava_height(Ctx* x, int n, SimVals* v) {
    int heat = sim_in(x, n, LA_HEAT);
    int vec = emit_vmath(x, VMATH_ADD, sim_in(x, n, LA_VECTOR), sim_scale3(x, sim_const3(x, 0.05f, 0.02f, 0.0f), sim_in(x, n, LA_FLOW)),
                         NONE, false);
    int width = sim_mul(x, sim_in(x, n, LA_WIDTH), sim_add(x, heat, const_f(x, 0.5f)));
    SimCells c = sim_cells(x, CELLS_CRACKS, vec, sim_in(x, n, LA_SCALE), width, const_f(x, 0.6f), const_f(x, 0.5f), const_f(x, 1.0f),
                           const_f(x, 0.4f));
    int glow = sim_one_minus(x, sim_smooth(x, c.dist, const_f(x, 0.0f), sim_madd(x, heat, const_f(x, 0.25f), const_f(x, 0.05f))));
    int molten = sim_sat(x, sim_madd(x, glow, heat, c.gap));
    if (v) {
        v->v[0] = molten;
        v->v[1] = sim_noise(x, vec, sim_mulk(x, sim_in(x, n, LA_SCALE), 4.0f), 3.0f, 0.6f, 0.0f);
    }
    return sim_mul(x, c.height, sim_one_minus(x, c.gap));
}

static void lower_lava(Ctx* x, int n, int w) {
    SimVals v;
    int N = sim_bump(x, n, sim_in(x, n, LA_BUMP), sim_bump_dist(x, sim_in(x, n, LA_SCALE), 0.2f), sim_in(x, n, LA_NORMAL),
                     lava_height, &v);
    int molten = v.v[0];
    int temp = sim_mul(x, sim_in(x, n, LA_TEMP), sim_madd(x, molten, const_f(x, 0.45f), const_f(x, 0.55f)));
    int bb = alloc_slots(x, 3);
    emit_header(x, NODE_BLACKBODY, 0, 0, 0, 0);
    emit_operand(x, temp);
    emit_out(x, bb);
    int crust = sim_scale3(x, sim_in(x, n, LA_CRUST), sim_madd(x, v.v[1], const_f(x, 0.6f), const_f(x, 0.7f)));
    SimPrincipled p;
    sim_pbr_init(x, &p);
    p.op[PBR_BASE] = sim_scale3(x, crust, sim_one_minus(x, sim_mulk(x, molten, 0.8f)));
    p.op[PBR_ROUGH] = const_f(x, 0.9f);
    p.op[PBR_SPEC] = const_f(x, 0.3f);
    p.op[PBR_EMISSION] = bb;
    p.op[PBR_EMISSION_STRENGTH] = sim_mul(x, sim_in(x, n, LA_STRENGTH), sim_mul(x, molten, molten));
    p.op[PBR_NORMAL] = N;
    sim_pbr_emit(x, &p, w);
    x->c->emission_estimate += nodetree_input_link(x->t, n, LA_STRENGTH) >= 0 ? 1.0f : 0.3f * sim_in_value(x, n, LA_STRENGTH);
}

// The closures of a simulation shader's output fs with weight w
static void lower_sim_closure(Ctx* x, int n, int fs, int w) {
    int type = x->t->nodes[n].type;
    if (type == NODE_SIM_WATER) {
        lower_water(x, n, fs, w);
        return;
    }
    if (x->volume || fs != 0) return; // the others are surfaces only
    switch (type) {
    case NODE_SIM_WATER_TOON: lower_water_toon(x, n, w); break;
    case NODE_SIM_FABRIC: lower_fabric(x, n, w); break;
    case NODE_SIM_SOIL: lower_soil(x, n, w); break;
    case NODE_SIM_MUD: lower_mud(x, n, w); break;
    case NODE_SIM_SAND: lower_sand(x, n, w); break;
    case NODE_SIM_SNOW: lower_snow(x, n, w); break;
    case NODE_SIM_ICE: lower_ice(x, n, w); break;
    case NODE_SIM_ROCK: lower_rock(x, n, w); break;
    case NODE_SIM_BARK: lower_bark(x, n, w); break;
    case NODE_SIM_LEAF: lower_leaf(x, n, w); break;
    case NODE_SIM_LAVA: lower_lava(x, n, w); break;
    default: break;
    }
}
