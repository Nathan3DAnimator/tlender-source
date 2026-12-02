// The sky nodes (included by svm_compile.c): Blender's Sky Texture and Tlender's Sky compile into one NODE_TEX_SKY
// instruction (kernel/kernel_sky.h) that reads the baked sky (sky.h: the "sky:" images, baked on the first request)
// and carries the discs' and the stars' data after its operands.
static int compile_sky(Ctx* x, int n) {
    const Node* nd = &x->t->nodes[n];
    SkyParams p;
    sky_params_from_node(nd, &p);
    SkyInstr si;
    sky_instr_make(&p, &si);
    int vec = compile_input(x, n, 0);
    int img = x->image_id ? x->image_id(x->image_user, si.key_sky, IMAGE_TEXELS_RAW) : -1;
    int imgc = si.key_clouds[0] && x->image_id ? x->image_id(x->image_user, si.key_clouds, IMAGE_TEXELS_RAW) : -1;
    int flags = imgc >= 0 ? si.flags : (si.flags & ~SKYF_CLOUDS);
    int out = alloc_slots(x, 3);
    emit_header(x, NODE_TEX_SKY, flags, img, imgc, si.lightning_n); // p3: the lightning's floats after the data
    emit_operand(x, vec);
    emit_out(x, out);
    for (int k = 0; k < SKYD_SIZE; k++) emit_float(x, si.data[k]);
    for (int k = 0; k < si.lightning_n; k++) emit_float(x, si.lightning[k]);
    return out;
}

// The Wet Surface's unlinked Wetness: the mesh's "wetness" attribute (what the other simulations write: liquids that
// wet what they touch), 0 without one.
static int wet_attr_op(Ctx* x) {
    if (!g_attr_fn) return const_f(x, 0.0f);
    int id = g_attr_fn(g_attr_user, "wetness", false);
    if (id < 0) return const_f(x, 0.0f);
    int c = alloc_slots(x, 3), v = alloc_slots(x, 3), f = alloc_slots(x, 1), a = alloc_slots(x, 1);
    emit_header(x, NODE_ATTRIBUTE_READ, id, 0, 0, 0);
    emit_out(x, c);
    emit_out(x, v);
    emit_out(x, f);
    emit_out(x, a);
    return f;
}

// The rain's "tl_rain" attribute (render_attr.h): a moving object's own wetness, snow and drops (rain_obj.h); -1
// where the compiler doesn't resolve attributes (the Material Preview).
static int rain_attr_id(Ctx* x) {
    if (!g_attr_fn || !rain_context_moving()) return -1;
    return g_attr_fn(g_attr_user, RAIN_OBJ_ATTR, false);
}

static void compile_closure(Ctx* x, int n, int i, int w);

// The Wet and Snow nodes (wave 0.11) as closures: the lobes their Shader input makes (compiled between a mark of the
// closure's lobe count and the node's instruction) get wet or snowed on, and nothing else of the material.
static void compile_weather_closure(Ctx* x, int f, int w) {
    const Node* fn = &x->t->nodes[f];
    int nin = fn->type == NODE_WET_SHADER ? NIN_WET_SHADER : NIN_SNOW_SHADER;
    x->position = true;
    int ops[NIN_WET_SHADER];
    for (int k = 1; k < nin; k++) ops[k] = compile_input(x, f, k);
    int mark = alloc_slots(x, 1);
    emit_header(x, SVM_OP_CLOSURE_MARK, 0, 0, 0, 0);
    emit_out(x, mark);
    compile_closure(x, f, 0, w);
    emit_header(x, fn->type, rain_attr_id(x), fn->prop[0], 0, 0);
    emit_operand(x, w);
    emit_operand(x, mark);
    for (int k = 1; k < nin; k++) emit_operand(x, ops[k]);
}

// Their Mask output alone (a value: SVM_OP_RAIN_MASK); the Shader output read as a value is nothing.
static void lower_weather_mask(Ctx* x, int n, int* outs) {
    const Node* nd = &x->t->nodes[n];
    bool wet = nd->type == NODE_WET_SHADER;
    int nin = wet ? NIN_WET_SHADER : NIN_SNOW_SHADER;
    x->position = true;
    int ops[NIN_WET_SHADER];
    for (int k = 1; k < nin; k++) ops[k] = compile_input(x, n, k);
    int out = alloc_slots(x, 1);
    emit_header(x, SVM_OP_RAIN_MASK, rain_attr_id(x), wet ? 0 : 1, nd->prop[0], 0);
    for (int k = 1; k < nin; k++) emit_operand(x, ops[k]);
    emit_out(x, out);
    outs[0] = const_f(x, 0.0f);
    outs[1] = out;
}
