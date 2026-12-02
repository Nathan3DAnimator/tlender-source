#include "svm_compile.h"
#include "shgroup.h"
#include "image.h"
#include "render_attr.h"
#include "kernel/kernel_grid.h"
#include "render_volume.h"
#include "sky.h"
#include "rain.h"
#include "kernel/kernel_rain_types.h"
#include "kernel/kernel_sky_types.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(NOUT_GEOMETRY == 6 && GEOMETRY_OUT_POINTINESS == NOUT_GEOMETRY,
               "the kernel advances past NOUT_GEOMETRY outputs; Pointiness is lowered apart");

#define UNSET INT_MIN
#define NONE INT_MIN // an absent operand of the emit_* helpers
#define MAX_DEPTH 256
#define MAX_BUMP_NEST 8

// Operands while compiling: >= 0 a stack slot, < 0 the constant at pool index -(op + 1).
typedef struct Ctx {
    const NodeTree* t;
    SvmCompiled* c;
    int next_slot;
    int memo[NT_MAX_NODES][NODE_MAX_OUT]; // operand of each node output in the current evaluation context
    int implicit[5];                      // shading normal, tangent, generated coordinates, UV, position
    int axis;                             // current bump offset (SVM_OP_BUMP_OFFSET)
    float bump_fw;                        // its filter width
    int depth;
    int bump_level;   // nesting of Bump nodes being compiled
    bool volume;      // compiling the volume program
    bool position;    // the program reads the position (a volume then varies in space)
    bool shadow_pass; // the surface can let shadow rays through
    bool hair;          // a hair closure or a simulation texture was emitted (KMAT_FLAG_HAIR: the extended module)
    bool sss;           // a subsurface lobe can be made (KMAT_FLAG_SSS: the random walk variant)
    int surface_color;  // unlinked shader colors read: 1 the strand's surface color (svm_compile_material_surface_color), 2 the
                        // particle's color (svm_compile_material_particle_color), 0 nothing
    int surf_slot;      // the surface color's slot, UNSET until read
    float tint_inv[3];  // surface_color 3 (a crowd agent's colors): 1 / the slot's own color
    int tint_slot;      // Particle Info's Color x tint_inv, UNSET until read
    SvmImageFn image_id; // index of an Image Texture's file in the render's image table (NULL: none)
    void* image_user;
    // Slots are virtual while compiling (each value its own); svm_reallocate_slots packs them by lifetime afterwards
    int instr;                  // code index of the instruction being emitted
    int* ref_at;                // code words holding a slot (operands and outputs)
    int* ref_instr;             // the instruction of each
    int nref, ref_cap;
    int* alloc_base;            // virtual allocations (base, size)
    int* alloc_size;
    int nalloc, alloc_cap;
} Ctx;

static void fail(Ctx* x, const char* msg) {
    if (x->c->ok) snprintf(x->c->error, sizeof x->c->error, "%s", msg);
    x->c->ok = false;
}

static void* grow(void* p, int* cap, int need, size_t elem) {
    if (need <= *cap) return p;
    int nc = *cap ? *cap * 2 : 256;
    while (nc < need) nc *= 2;
    void* q = realloc(p, (size_t)nc * elem);
    if (!q) return p;
    *cap = nc;
    return q;
}

static void emit(Ctx* x, int32_t w) {
    SvmCompiled* c = x->c;
    c->code = grow(c->code, &c->code_cap, c->code_len + 1, sizeof *c->code);
    if (c->code_len < c->code_cap) c->code[c->code_len++] = w;
}

static int float_bits(float f) {
    int32_t w;
    memcpy(&w, &f, sizeof w);
    return w;
}

static void emit_float(Ctx* x, float f) {
    int32_t w;
    memcpy(&w, &f, sizeof w);
    emit(x, w);
}

static void note_slot(Ctx* x, int s);

static void emit_operand(Ctx* x, int op) {
    SvmCompiled* c = x->c;
    if (op < 0) {
        c->reloc = grow(c->reloc, &c->reloc_cap, c->reloc_len + 1, sizeof *c->reloc);
        if (c->reloc_len < c->reloc_cap) c->reloc[c->reloc_len++] = c->code_len;
    }
    note_slot(x, op);
    emit(x, op);
}

static void emit_header(Ctx* x, int type, int p0, int p1, int p2, int p3) {
    x->instr = x->c->code_len;
    x->c->node_groups |= svm_op_group(type);
    emit(x, type);
    emit(x, p0);
    emit(x, p1);
    emit(x, p2);
    emit(x, p3);
}

static int pool_add(Ctx* x, const float* v, int n) {
    SvmCompiled* c = x->c;
    c->pool = grow(c->pool, &c->pool_cap, c->pool_len + n, sizeof *c->pool);
    if (c->pool_len + n > c->pool_cap) {
        fail(x, "Memória insuficiente.");
        return -1;
    }
    int at = c->pool_len;
    memcpy(c->pool + at, v, sizeof(float) * (size_t)n);
    c->pool_len += n;
    return -(at + 1);
}

static int const_f(Ctx* x, float v) { return pool_add(x, &v, 1); }
static int const_v(Ctx* x, const float* v) { return pool_add(x, v, 3); }

#define VIRTUAL_SLOTS (1 << 24) // values a program may make before its slots are packed

static int alloc_slots(Ctx* x, int n) {
    if (x->next_slot + n > VIRTUAL_SLOTS) {
        fail(x, "Árvore de nodes grande demais (pilha da VM cheia).");
        return 0;
    }
    int s = x->next_slot;
    x->next_slot += n;
    if (x->nalloc >= x->alloc_cap) {
        int nc = x->alloc_cap ? x->alloc_cap * 2 : 256;
        int* b = realloc(x->alloc_base, sizeof(int) * (size_t)nc);
        if (b) x->alloc_base = b;
        int* z = realloc(x->alloc_size, sizeof(int) * (size_t)nc);
        if (z) x->alloc_size = z;
        if (!b || !z) {
            fail(x, "Memória insuficiente.");
            return s;
        }
        x->alloc_cap = nc;
    }
    x->alloc_base[x->nalloc] = s;
    x->alloc_size[x->nalloc++] = n;
    return s;
}

// A code word holding slot `s` (an operand read or an output written by the current instruction).
static void note_slot(Ctx* x, int s) {
    if (s < 0) return;
    if (x->nref >= x->ref_cap) {
        int nc = x->ref_cap ? x->ref_cap * 2 : 1024;
        int* a = realloc(x->ref_at, sizeof(int) * (size_t)nc);
        if (a) x->ref_at = a;
        int* i = realloc(x->ref_instr, sizeof(int) * (size_t)nc);
        if (i) x->ref_instr = i;
        if (!a || !i) {
            fail(x, "Memória insuficiente.");
            return;
        }
        x->ref_cap = nc;
    }
    x->ref_at[x->nref] = x->c->code_len;
    x->ref_instr[x->nref++] = x->instr;
}

static void emit_out(Ctx* x, int s) {
    note_slot(x, s);
    emit(x, s);
}

static int cmp_int_by_key(const void* a, const void* b, const int* key) {
    int ka = key[*(const int*)a], kb = key[*(const int*)b];
    return ka < kb ? -1 : ka > kb;
}
static const int* g_sort_key;
static int cmp_start(const void* a, const void* b) { return cmp_int_by_key(a, b, g_sort_key); }

// Packs the virtual slots into the VM's stack by lifetime (the program is straight-line code: no jumps). An
// allocation lives from the first to the last instruction that names it; inputs and outputs of one instruction never
// share a slot. First fit on the stack, allocations taken by start.
static void reallocate_slots(Ctx* x) {
    SvmCompiled* c = x->c;
    int na = x->nalloc;
    if (!c->ok || na == 0) return;
    int* first = malloc(sizeof(int) * (size_t)na);
    int* last = malloc(sizeof(int) * (size_t)na);
    int* order = malloc(sizeof(int) * (size_t)na);
    int* where = malloc(sizeof(int) * (size_t)na);
    int* owner = malloc(sizeof(int) * (size_t)x->nref);
    int* busy_until = malloc(sizeof(int) * SVM_STACK_SIZE);
    if (!first || !last || !order || !where || !owner || !busy_until) {
        fail(x, "Memória insuficiente.");
        goto done;
    }
    for (int a = 0; a < na; a++) first[a] = INT_MAX, last[a] = -1, order[a] = a;
    // The allocation of each reference (allocations are in increasing base order)
    for (int r = 0; r < x->nref; r++) {
        int s = c->code[x->ref_at[r]];
        int lo = 0, hi = na - 1;
        while (lo < hi) {
            int mid = (lo + hi + 1) / 2;
            if (x->alloc_base[mid] <= s) lo = mid;
            else hi = mid - 1;
        }
        owner[r] = lo;
        if (x->ref_instr[r] < first[lo]) first[lo] = x->ref_instr[r];
        if (x->ref_instr[r] > last[lo]) last[lo] = x->ref_instr[r];
    }
    g_sort_key = first;
    qsort(order, (size_t)na, sizeof *order, cmp_start);
    for (int s = 0; s < SVM_STACK_SIZE; s++) busy_until[s] = -1;
    int peak = 0;
    for (int k = 0; k < na; k++) {
        int a = order[k], size = x->alloc_size[a];
        where[a] = 0;
        if (last[a] < 0) continue; // never named in the code
        int at = -1;
        for (int s = 0; s + size <= SVM_STACK_SIZE && at < 0; s++) {
            bool fits = true;
            for (int j = 0; j < size && fits; j++) fits = busy_until[s + j] < first[a];
            if (fits) at = s;
        }
        if (at < 0) {
            fail(x, "Árvore de nodes grande demais (pilha da VM cheia).");
            goto done;
        }
        for (int j = 0; j < size; j++) busy_until[at + j] = last[a];
        where[a] = at;
        if (at + size > peak) peak = at + size;
    }
    for (int r = 0; r < x->nref; r++) {
        int a = owner[r];
        c->code[x->ref_at[r]] = where[a] + (c->code[x->ref_at[r]] - x->alloc_base[a]);
    }
    c->stack_used = peak;
done:
    free(first);
    free(last);
    free(order);
    free(where);
    free(owner);
    free(busy_until);
}

static int sock_size(int type) { return type == SOCK_FLOAT ? 1 : 3; }

static void reset_context(Ctx* x) {
    for (int i = 0; i < NT_MAX_NODES; i++)
        for (int k = 0; k < NODE_MAX_OUT; k++) x->memo[i][k] = UNSET;
    for (int k = 0; k < 5; k++) x->implicit[k] = UNSET;
}

static int implicit_op(Ctx* x, int which) {
    if (x->implicit[which] != UNSET) return x->implicit[which];
    if (which == 4) { // the position: Geometry's first output
        x->position = true;
        int s = alloc_slots(x, 3);
        emit_header(x, NODE_GEOMETRY, 0, 0, 0, 0);
        for (int o = 0; o < NOUT_GEOMETRY; o++) emit_out(x, o == 0 ? s : -1);
        x->implicit[which] = s;
        return s;
    }
    static const int ops[4] = { SVM_OP_NORMAL, SVM_OP_TANGENT, SVM_OP_GENERATED, SVM_OP_UV };
    if (which == 2) x->position = true;
    int s = alloc_slots(x, 3);
    emit_header(x, ops[which], 0, 0, 0, 0);
    emit_out(x, s);
    x->implicit[which] = s;
    return s;
}

static int convert(Ctx* x, int op, int from_type, int to_type) {
    if (from_type == to_type || (from_type != SOCK_FLOAT && to_type != SOCK_FLOAT)) return op; // vector <-> color: same data
    int kind, size;
    if (to_type == SOCK_FLOAT) {
        kind = from_type == SOCK_COLOR ? SVM_CONVERT_COLOR_TO_FLOAT : SVM_CONVERT_VECTOR_TO_FLOAT;
        size = 1;
    } else {
        kind = SVM_CONVERT_FLOAT_TO_VECTOR;
        size = 3;
    }
    int s = alloc_slots(x, size);
    emit_header(x, SVM_OP_CONVERT, kind, 0, 0, 0);
    emit_operand(x, op);
    emit_out(x, s);
    return s;
}

static int compile_output(Ctx* x, int n, int sock);

static bool output_linked(const NodeTree* t, int n, int sock) {
    for (int i = 0; i < t->link_count; i++)
        if (t->links[i].from == n && t->links[i].from_sock == sock) return true;
    return false;
}

// Operand of a node input: its link (converted to the input's type), implicit data, or its value.
static int compile_input(Ctx* x, int n, int i) {
    const NodeTree* t = x->t;
    const Node* nd = &t->nodes[n];
    const SocketDef* s = &node_def(nd->type)->in[i];
    int l = nodetree_input_link(t, n, i);
    if (l >= 0) {
        const NodeLink* k = &t->links[l];
        const Node* from = &t->nodes[k->from];
        const NodeDef* fd = node_def(from->type);
        if (fd && k->from_sock < fd->nout && fd->out[k->from_sock].type != SOCK_SHADER &&
            node_output_available(from, k->from_sock)) {
            int op = compile_output(x, k->from, k->from_sock);
            return convert(x, op, fd->out[k->from_sock].type, s->type);
        }
    }
    if (s->flags & SOCKF_IMPLICIT_NORMAL) return implicit_op(x, 0);
    if (s->flags & SOCKF_IMPLICIT_TANGENT) return implicit_op(x, 1);
    if (s->flags & SOCKF_IMPLICIT_GENERATED) return implicit_op(x, 2);
    if (s->flags & SOCKF_IMPLICIT_UV) return implicit_op(x, 3);
    if (s->flags & SOCKF_IMPLICIT_POSITION) return implicit_op(x, 4);
    if (s->type == SOCK_FLOAT) return const_f(x, nd->in[i][0]);
    return const_v(x, nd->in[i]);
}

// Bump: the height input is evaluated three times, at the point and offset along the tangents.
static int compile_bump(Ctx* x, int n) {
    const Node* nd = &x->t->nodes[n];
    int strength = compile_input(x, n, 0), distance = compile_input(x, n, 1), normal = compile_input(x, n, 3);
    int l = nodetree_input_link(x->t, n, 2);
    if (l < 0) return normal; // no height: the normal passes through
    int h0 = compile_input(x, n, 2), hd[2];
    static int saved_memo[MAX_BUMP_NEST][NT_MAX_NODES][NODE_MAX_OUT];
    static int saved_implicit[MAX_BUMP_NEST][5];
    if (x->bump_level >= MAX_BUMP_NEST) {
        fail(x, "Nodes de relevo aninhados demais.");
        return normal;
    }
    int lvl = x->bump_level++;
    memcpy(saved_memo[lvl], x->memo, sizeof x->memo);
    memcpy(saved_implicit[lvl], x->implicit, sizeof x->implicit);
    int saved_axis = x->axis;
    float saved_fw = x->bump_fw, fw = node_def(nd->type)->nin > 4 ? nd->in[4][0] : 1.0f;
    for (int k = 0; k < 2; k++) {
        reset_context(x);
        x->axis = k + 1;
        x->bump_fw = fw;
        emit_header(x, SVM_OP_BUMP_OFFSET, x->axis, float_bits(fw), 0, 0);
        hd[k] = compile_input(x, n, 2);
    }
    x->axis = saved_axis;
    x->bump_fw = saved_fw;
    emit_header(x, SVM_OP_BUMP_OFFSET, saved_axis, float_bits(saved_fw), 0, 0);
    memcpy(x->memo, saved_memo[lvl], sizeof x->memo);
    memcpy(x->implicit, saved_implicit[lvl], sizeof x->implicit);
    x->bump_level--;
    int out = alloc_slots(x, 3);
    emit_header(x, NODE_BUMP, nd->prop[0], float_bits(fw), 0, 0);
    emit_operand(x, strength);
    emit_operand(x, distance);
    emit_operand(x, h0);
    emit_operand(x, normal);
    emit_out(x, out);
    emit_operand(x, hd[0]);
    emit_operand(x, hd[1]);
    return out;
}

// Math and Vector Math instructions on operands (nodes compiled as math, the displacement as bump).
static int emit_math(Ctx* x, int op, int a, int b) {
    int s = alloc_slots(x, 1);
    emit_header(x, NODE_MATH, op, 0, 0, 0);
    emit_operand(x, a);
    emit_operand(x, b);
    emit_operand(x, const_f(x, 0.0f));
    emit_out(x, s);
    return s;
}

static int emit_vmath(Ctx* x, int op, int a, int b, int scale, bool float_out) {
    int s = alloc_slots(x, float_out ? 1 : 3);
    float zero[3] = { 0, 0, 0 };
    emit_header(x, NODE_VECTOR_MATH, op, 0, 0, 0);
    emit_operand(x, a);
    emit_operand(x, b != NONE ? b : const_v(x, zero));
    emit_operand(x, const_v(x, zero));
    emit_operand(x, scale != NONE ? scale : const_f(x, 1.0f));
    emit_out(x, float_out ? -1 : s);
    emit_out(x, float_out ? s : -1);
    return s;
}

// Sum of three vectors scaled by the components of v: a * v.x + b * v.y + c * v.z.
static int emit_basis(Ctx* x, int v, int a, int b, int c) {
    int comp = alloc_slots(x, 3);
    emit_header(x, NODE_SEPARATE_XYZ, 0, 0, 0, 0);
    emit_operand(x, v);
    emit_out(x, comp);
    emit_out(x, comp + 1);
    emit_out(x, comp + 2);
    int r = emit_vmath(x, VMATH_SCALE, a, NONE, comp, false);
    r = emit_vmath(x, VMATH_ADD, r, emit_vmath(x, VMATH_SCALE, b, NONE, comp + 1, false), NONE, false);
    return emit_vmath(x, VMATH_ADD, r, emit_vmath(x, VMATH_SCALE, c, NONE, comp + 2, false), NONE, false);
}

// RGB / Vector / Float Curves: the curves sampled over the points' x range into a table (Cycles' RGBCurvesNode).
static int compile_curves(Ctx* x, int n, int fac, int in) {
    const Node* nd = &x->t->nodes[n];
    int kind = nd->type == NODE_RGB_CURVE ? CURVES_RGB : nd->type == NODE_VECTOR_CURVE ? CURVES_VECTOR : CURVES_FLOAT;
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < nd->ramp_count; i++) {
        if (kind != CURVES_RGB && (int)nd->ramp[i][2] > 2) continue;
        if (nd->ramp[i][0] < lo) lo = nd->ramp[i][0];
        if (nd->ramp[i][0] > hi) hi = nd->ramp[i][0];
    }
    if (!(hi > lo)) {
        lo = kind == CURVES_VECTOR ? -1.0f : 0.0f;
        hi = 1.0f;
    }
    int out = alloc_slots(x, kind == CURVES_FLOAT ? 1 : 3);
    emit_header(x, NODE_CURVES, kind, CURVES_TABLE_SIZE, nd->prop[0] != 0, 0);
    emit_operand(x, fac);
    emit_operand(x, in);
    emit_out(x, out);
    emit_float(x, lo);
    emit_float(x, hi);
    for (int i = 0; i < CURVES_TABLE_SIZE; i++) {
        float t = lo + (hi - lo) * (float)i / (float)(CURVES_TABLE_SIZE - 1);
        for (int c = 0; c < 3; c++) emit_float(x, kind == CURVES_FLOAT && c ? 0.0f : node_curve_eval(nd, c, t));
    }
    return out;
}

// A volume object's grid at the position: its color (vec3; scalar grids splat) and its value (vec3 grids: the mean).
static void volume_attr_op(Ctx* x, int id, int* color, int* fac) {
    x->position = true;
    *color = alloc_slots(x, 3);
    *fac = alloc_slots(x, 1);
    emit_header(x, SVM_OP_VOLUME_ATTR, id, 0, 0, 0);
    emit_out(x, *color);
    emit_out(x, *fac);
}

static void compile_closure(Ctx* x, int n, int i, int w); // below
static bool lower_layer_texture(Ctx* x, int n, int* outs); // svm_layer_nodes.inc
#include "svm_sim_nodes.inc"
#include "svm_layer_nodes.inc"
#include "svm_sky_nodes.inc"

// Nodes made of other instructions, implicit data or constants. Returns false for the other nodes.
static bool compile_lowered(Ctx* x, int n, int* outs) {
    const Node* nd = &x->t->nodes[n];
    float zero[3] = { 0, 0, 0 };
    switch (nd->type) {
    case NODE_UV_MAP: outs[0] = implicit_op(x, 3); return true;
    case NODE_WET_SHADER: case NODE_SNOW_SHADER: lower_weather_mask(x, n, outs); return true; // their Mask (svm_sky_nodes.inc)
    case NODE_ATTRIBUTE: // Color, Vector, Fac, Alpha; a missing attribute reads as zeros (alpha 1), as in Cycles
        // by name: on surfaces a mesh attribute (mesh_attr.h, render_attr.h), in volumes the volume object's grid
        if (!x->volume && lower_sim_attribute(x, n, outs)) return true;
        if (nd->prop[0] == 0 && nd->image[0]) { // by name: a volume object's grid (Node.image holds the name)
            volume_attr_op(x, kgrid_name_id(nd->image), &outs[0], &outs[2]);
            outs[1] = outs[0];
        } else if (nd->prop[0] == 1) {
            outs[0] = outs[1] = implicit_op(x, 3);
            outs[2] = convert(x, outs[0], SOCK_VECTOR, SOCK_FLOAT);
        } else {
            outs[0] = outs[1] = const_v(x, zero);
            outs[2] = const_f(x, 0.0f);
        }
        outs[3] = const_f(x, 1.0f);
        return true;
    case NODE_VOLUME_INFO: { // Color, Density, Flame, Temperature: the volume object's grids
        int unused;
        volume_attr_op(x, KGRID_ID_COLOR, &outs[0], &unused);
        volume_attr_op(x, KGRID_ID_DENSITY, &unused, &outs[1]);
        volume_attr_op(x, KGRID_ID_FLAME, &unused, &outs[2]);
        volume_attr_op(x, KGRID_ID_TEMPERATURE, &unused, &outs[3]);
        return true;
    }
    case NODE_COLOR_ATTRIBUTE: // no color attributes: Cycles' missing attribute
        if (lower_sim_attribute(x, n, outs)) return true;
        outs[0] = const_v(x, zero);
        outs[1] = const_f(x, 0.0f);
        return true;
    case NODE_AMBIENT_OCCLUSION: // unoccluded
        outs[0] = compile_input(x, n, 0);
        outs[1] = const_f(x, 1.0f);
        return true;
    case NODE_BEVEL: outs[0] = compile_input(x, n, 1); return true;
    case NODE_WIREFRAME: outs[0] = const_f(x, 0.0f); return true;
    case NODE_NORMAL: { // the node's direction, and its dot product with the normalized input
        float v[3] = { nd->value[0], nd->value[1], nd->value[2] };
        float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        for (int k = 0; k < 3; k++) v[k] = l > 0.0f ? v[k] / l : 0.0f;
        outs[0] = const_v(x, v);
        int in = emit_vmath(x, VMATH_NORMALIZE, compile_input(x, n, 0), NONE, NONE, false);
        outs[1] = emit_vmath(x, VMATH_DOT, in, outs[0], NONE, true);
        return true;
    }
    case NODE_DISPLACEMENT: { // normal * (height - midlevel) * scale (object scale ignored)
        int h = emit_math(x, MATH_SUBTRACT, compile_input(x, n, 0), compile_input(x, n, 1));
        h = emit_math(x, MATH_MULTIPLY, h, compile_input(x, n, 2));
        outs[0] = emit_vmath(x, VMATH_SCALE, compile_input(x, n, 3), NONE, h, false);
        return true;
    }
    case NODE_VECTOR_DISPLACEMENT: { // (vector - midlevel) * scale; tangent space: x tangent, y normal, z bitangent
        int mid = convert(x, compile_input(x, n, 1), SOCK_FLOAT, SOCK_VECTOR);
        int d = emit_vmath(x, VMATH_SUBTRACT, compile_input(x, n, 0), mid, NONE, false);
        d = emit_vmath(x, VMATH_SCALE, d, NONE, compile_input(x, n, 2), false);
        if (nd->prop[0] == NMAP_TANGENT) {
            int N = implicit_op(x, 0), T = implicit_op(x, 1);
            int B = emit_vmath(x, VMATH_NORMALIZE, emit_vmath(x, VMATH_CROSS, N, T, NONE, false), NONE, NONE, false);
            d = emit_basis(x, d, T, N, B);
        }
        outs[0] = d;
        return true;
    }
    case NODE_RGB_CURVE:
    case NODE_VECTOR_CURVE:
    case NODE_FLOAT_CURVE: outs[0] = compile_curves(x, n, compile_input(x, n, 0), compile_input(x, n, 1)); return true;
    default: return lower_sim_texture(x, n, outs);
    }
}

static int compile_output(Ctx* x, int n, int sock) {
    if (x->memo[n][sock] != UNSET) return x->memo[n][sock];
    if (++x->depth > MAX_DEPTH) {
        fail(x, "Ciclo ou cadeia longa demais na árvore de nodes.");
        x->depth--;
        return const_f(x, 0.0f);
    }
    const NodeTree* t = x->t;
    const Node* nd = &t->nodes[n];
    const NodeDef* d = node_def(nd->type);
    int result, lowered[NODE_MAX_OUT];
    if (nd->type == NODE_RGB) {
        result = const_v(x, nd->value);
    } else if (nd->type == NODE_VALUE) {
        result = const_f(x, nd->value[0]);
    } else if (nd->type == NODE_BUMP) {
        result = compile_bump(x, n);
    } else if (nd->type == NODE_TEX_SKY || nd->type == NODE_SKY) {
        result = compile_sky(x, n);
    } else if (nd->type == NODE_GEOMETRY && sock == GEOMETRY_OUT_POINTINESS) {
        result = pointiness_op(x);
    } else if (compile_lowered(x, n, lowered)) {
        for (int o = 0; o < d->nout; o++) x->memo[n][o] = lowered[o];
        result = lowered[sock];
    } else {
        if (nd->type == NODE_TEX_COORD || nd->type == NODE_GEOMETRY) x->position = true;
        int ops[NODE_MAX_IN], outs[NODE_MAX_OUT];
        int nout = nd->type == NODE_GEOMETRY ? NOUT_GEOMETRY : d->nout; // the instruction's outputs (not Pointiness)
        if (nd->type == NODE_RAIN_INFO || nd->type == NODE_WET_SURFACE || nd->type == NODE_TEX_RAIN_RIPPLES || nd->type == NODE_TEX_RAIN_DROPS)
            x->position = true;
        for (int i = 0; i < d->nin; i++)
            ops[i] = nd->type == NODE_WET_SURFACE && i == 4 && nodetree_input_link(t, n, 4) < 0 ? wet_attr_op(x) : compile_input(x, n, i);
        for (int o = 0; o < nout; o++)
            outs[o] = (o == sock || output_linked(t, n, o)) ? alloc_slots(x, sock_size(d->out[o].type)) : -1;
        int p1 = nd->type == NODE_COLOR_RAMP ? nd->ramp_count : nd->prop[1], p2 = nd->prop[2], p3 = nd->prop[3];
        if (nd->type == NODE_RAIN_INFO || nd->type == NODE_WET_SURFACE || nd->type == NODE_TEX_RAIN_DROPS) p3 = rain_attr_id(x); // moving objects
        if (nd->type == NODE_TEX_IMAGE) { // props: interpolation, extension, flags, image index
            // Cycles associates alpha only in Straight color images, and divides it back out (when Alpha is used)
            // in those and in Premultiplied ones: data images and Channel Packed keep the file's color.
            int am = nd->prop[3];
            const TlImage* im = nd->image[0] && !image_key_is_tiled(nd->image) ? image_cache_get(nd->image) : NULL;
            bool color = nd->prop[2] == IMAGE_COLORSPACE_SRGB && !(im && im->hdr); // float images are linear
            int kind = am == IMAGE_ALPHA_NONE                           ? IMAGE_TEXELS_OPAQUE
                       : color && am == IMAGE_ALPHA_STRAIGHT ? IMAGE_TEXELS_ASSOCIATED
                                                                        : IMAGE_TEXELS_RAW;
            bool unassociate = color && (am == IMAGE_ALPHA_STRAIGHT || am == IMAGE_ALPHA_PREMUL);
            p2 = (color ? IMAGE_FLAG_SRGB : 0) | (unassociate && output_linked(t, n, 1) ? IMAGE_FLAG_UNASSOCIATE : 0);
            p3 = x->image_id ? x->image_id(x->image_user, nd->image, kind) : -1;
        }
        int p0 = nd->prop[0];
        if (nd->type == NODE_TEX_ENVIRONMENT) { // props: interpolation, projection, flags, image index
            // Cubic and Smart read as Linear; float images (.hdr, .exr) are linear whatever the color space says
            const TlImage* im = nd->image[0] ? image_cache_get(nd->image) : NULL;
            p0 = nd->prop[0] == IMAGE_INTERP_CLOSEST ? IMAGE_INTERP_CLOSEST : IMAGE_INTERP_LINEAR;
            p2 = nd->prop[2] == IMAGE_COLORSPACE_SRGB && !(im && im->hdr) ? IMAGE_FLAG_SRGB : 0;
            p3 = x->image_id ? x->image_id(x->image_user, nd->image, IMAGE_TEXELS_RAW) : -1;
        }
        emit_header(x, nd->type, p0, p1, p2, p3);
        for (int i = 0; i < d->nin; i++) emit_operand(x, ops[i]);
        for (int o = 0; o < nout; o++) emit_out(x, outs[o]);
        if (nd->type == NODE_COLOR_RAMP)
            for (int k = 0; k < nd->ramp_count; k++)
                for (int j = 0; j < 5; j++) emit_float(x, nd->ramp[k][j]);
        for (int o = 0; o < nout; o++)
            if (outs[o] >= 0) x->memo[n][o] = outs[o];
        result = outs[sock];
    }
    x->memo[n][sock] = result;
    x->depth--;
    return result;
}

#define DISPLACEMENT_FILTER_WIDTH 0.1f // Cycles' Bump node default (Blender 4.1+), what 4.5+ uses for the displacement

// The Material Output's Displacement as bump (Cycles' "Bump Only", Blender's default displacement method): the height
// dot(displacement, N) at the point and at the two offsets into a Bump with distance 1, whose normal becomes the
// shading normal of the surface (Cycles' SetNormal: the unconnected Normal inputs, Geometry, Texture Coordinate...).
static void compile_displacement(Ctx* x, int o) {
    int N = implicit_op(x, 0);
    int h0 = emit_vmath(x, VMATH_DOT, compile_input(x, o, 2), N, NONE, true), hd[2];
    for (int k = 0; k < 2; k++) {
        reset_context(x);
        x->axis = k + 1;
        x->bump_fw = DISPLACEMENT_FILTER_WIDTH;
        emit_header(x, SVM_OP_BUMP_OFFSET, x->axis, float_bits(DISPLACEMENT_FILTER_WIDTH), 0, 0);
        hd[k] = emit_vmath(x, VMATH_DOT, compile_input(x, o, 2), implicit_op(x, 0), NONE, true);
    }
    x->axis = 0;
    emit_header(x, SVM_OP_BUMP_OFFSET, 0, 0, 0, 0);
    int out = alloc_slots(x, 3);
    emit_header(x, NODE_BUMP, 0, float_bits(DISPLACEMENT_FILTER_WIDTH), 0, 0);
    emit_operand(x, const_f(x, 1.0f));
    emit_operand(x, const_f(x, 1.0f));
    emit_operand(x, h0);
    emit_operand(x, N);
    emit_out(x, out);
    emit_operand(x, hd[0]);
    emit_operand(x, hd[1]);
    emit_header(x, SVM_OP_SET_NORMAL, 0, 0, 0, 0);
    emit_operand(x, out);
    reset_context(x); // what was evaluated so far saw the old normal
}

static bool is_volume_closure(int type) {
    return type == NODE_PRINCIPLED_VOLUME || type == NODE_VOLUME_ABSORPTION || type == NODE_VOLUME_SCATTER || type == NODE_VOLUME_FIRE ||
           type == NODE_VOLUME_SMOKE || type == NODE_VOLUME_EXPLOSION;
}

static float input_estimate(const Ctx* x, int n, int i, bool color) {
    if (nodetree_input_link(x->t, n, i) >= 0) return 1.0f;
    const float* v = x->t->nodes[n].in[i];
    return color ? 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2] : v[0];
}

bool svm_is_hair_closure(int type) {
    return type == NODE_BSDF_HAIR_PRINCIPLED || type == NODE_BSDF_HAIR || type == NODE_BSDF_HAIR_TOON;
}

// The color input of a shader node (the one the hair's surface color stands in for), -1 if it has none.
static int shader_color_input(int type) {
    switch (type) {
    case NODE_BSDF_PRINCIPLED:
    case NODE_BSDF_DIFFUSE:
    case NODE_BSDF_GLOSSY:
    case NODE_BSDF_GLASS:
    case NODE_BSDF_TRANSLUCENT:
    case NODE_BSDF_SHEEN:
    case NODE_SUBSURFACE_SCATTERING:
    case NODE_BSDF_TOON:
    case NODE_BSDF_METALLIC:
    case NODE_BSDF_REFRACTION:
    case NODE_EMISSION:
    case NODE_BSDF_HAIR:
    case NODE_BSDF_HAIR_PRINCIPLED:
    case NODE_BSDF_HAIR_TOON: return 0; // the Toon's Root Color
    default: return -1;
    }
}

// The strand's surface color (Hair Info's output), read once per program.
static int surface_color_op(Ctx* x) {
    if (x->surf_slot != UNSET) return x->surf_slot;
    int s = alloc_slots(x, 3);
    bool part = x->surface_color == 2 || x->surface_color == 3;
    int type = part ? NODE_PARTICLE_INFO : NODE_HAIR_INFO; // their color is the last output
    int nout = part ? NOUT_PARTICLE_INFO : NOUT_HAIR_INFO;
    emit_header(x, type, 0, 0, 0, 0);
    for (int o = 0; o < nout; o++) emit_out(x, o == nout - 1 ? s : -1);
    x->hair = true; // the info records are read by the extended module (KMAT_FLAG_HAIR)
    x->surf_slot = s;
    return s;
}

// A crowd agent's colors: what a shader's color becomes (times the agent's color over the slot's own), read once.
static int tint_factor(Ctx* x) {
    if (x->tint_slot != UNSET) return x->tint_slot;
    x->tint_slot = emit_vmath(x, VMATH_MULTIPLY, surface_color_op(x), const_v(x, x->tint_inv), NONE, false);
    return x->tint_slot;
}

// Adds the closures feeding shader input i of node n, with weight operand w.
static void compile_closure_from(Ctx* x, int f, int fs, int w);

static void compile_closure(Ctx* x, int n, int i, int w) {
    int l = nodetree_input_link(x->t, n, i);
    if (l >= 0) compile_closure_from(x, x->t->links[l].from, x->t->links[l].from_sock, w);
}

// The closures of output fs of node f (what a link from it into a shader input brings), with weight operand w.
static void compile_closure_from(Ctx* x, int f, int fs, int w) {
    if (++x->depth > MAX_DEPTH) {
        fail(x, "Ciclo ou cadeia longa demais na árvore de nodes.");
        x->depth--;
        return;
    }
    const NodeTree* t = x->t;
    const Node* fn = &t->nodes[f];
    const NodeDef* fd = node_def(fn->type);
    if (!fd || fs >= fd->nout || !node_output_available(fn, fs)) {
        x->depth--;
        return;
    }
    if (fd->out[fs].type != SOCK_SHADER) {
        // A color plugged into a shader input emits that color, as in Blender.
        int col = convert(x, compile_output(x, f, fs), fd->out[fs].type, SOCK_COLOR);
        emit_header(x, NODE_EMISSION, 0, 0, 0, 0);
        emit_operand(x, w);
        emit_operand(x, col);
        emit_operand(x, const_f(x, 1.0f));
        if (!x->volume) x->c->emission_estimate += 1.0f;
        x->depth--;
        return;
    }
    if (fn->type == NODE_MIX_SHADER) {
        int fac = compile_input(x, f, 0);
        int wa = alloc_slots(x, 1), wb = alloc_slots(x, 1);
        emit_header(x, SVM_OP_MIX_WEIGHT, 0, 0, 0, 0);
        emit_operand(x, w);
        emit_operand(x, fac);
        emit_out(x, wa);
        emit_out(x, wb);
        compile_closure(x, f, 1, wa);
        compile_closure(x, f, 2, wb);
    } else if (fn->type == NODE_ADD_SHADER) {
        compile_closure(x, f, 0, w);
        compile_closure(x, f, 1, w);
    } else if (fn->type == NODE_LAYER_SHADER) {
        // the top's lobes between two marks, then the bottom's, scaled by what the top lets through (closure_layer_apply)
        if (x->volume) { // a volume has no layers: both media
            compile_closure(x, f, 1, w);
            compile_closure(x, f, 2, w);
        } else {
            int wt = emit_math(x, MATH_MULTIPLY, w, emit_math(x, MATH_MINIMUM, emit_math(x, MATH_MAXIMUM, compile_input(x, f, 0),
                                                                                         const_f(x, 0.0f)), const_f(x, 1.0f)));
            int ma = alloc_slots(x, SVM_LAYER_MARK), mb = alloc_slots(x, SVM_LAYER_MARK);
            emit_header(x, SVM_OP_LAYER, 0, 0, 0, 0);
            emit_out(x, ma);
            compile_closure(x, f, 1, wt);
            emit_header(x, SVM_OP_LAYER, 0, 0, 0, 0);
            emit_out(x, mb);
            compile_closure(x, f, 2, w);
            emit_header(x, SVM_OP_LAYER, 1, 0, 0, 0);
            emit_operand(x, w);
            emit_operand(x, wt);
            emit_operand(x, ma);
            emit_operand(x, mb);
        }
    } else if (fn->type == NODE_WET_SHADER || fn->type == NODE_SNOW_SHADER) {
        compile_weather_closure(x, f, w); // the Wet and Snow nodes (svm_sky_nodes.inc)
    } else if (svm_is_layer_shader(fn->type)) {
        lower_layer_closure(x, f, fs, w);
    } else if (svm_is_sim_shader(fn->type)) {
        lower_sim_closure(x, f, fs, w);
    } else {
        int ftype = fn->type == NODE_BACKGROUND ? NODE_EMISSION : fn->type; // the World's Background emits
        bool vol = is_volume_closure(ftype);
        if ((x->volume && !vol && ftype != NODE_EMISSION) || (!x->volume && vol)) {
            x->depth--;
            return;
        }
        int ops[NODE_MAX_IN];
        int cin = x->surface_color ? shader_color_input(fn->type) : -1;
        for (int k = 0; k < fd->nin; k++)
            ops[k] = k == cin && x->surface_color == 3 ? emit_vmath(x, VMATH_MULTIPLY, compile_input(x, f, k), tint_factor(x), NONE, false)
                     : k == cin && nodetree_input_link(t, f, k) < 0 ? surface_color_op(x)
                                                                  : compile_input(x, f, k);
        int p1 = fn->prop[1], p2 = fn->prop[2];
        if (fn->type == NODE_BSDF_HAIR_PRINCIPLED) { // p2: Random is linked (else the strand's random number)
            p2 = nodetree_input_link(t, f, 13) >= 0;
            if (cin == 0 && x->surface_color != 3 && nodetree_input_link(t, f, 0) < 0) p1 = HAIR_PARAM_COLOR;
        }
        if (svm_is_hair_closure(fn->type)) x->hair = true;
        // the extended module (KMAT_FLAG_HAIR) has the Toon lobes, the physical conductor, the Refraction BSDF and the
        // dispersion (kernel_bsdf.h, kernel_closure.h)
        if (fn->type == NODE_BSDF_TOON || fn->type == NODE_BSDF_REFRACTION ||
            (fn->type == NODE_BSDF_METALLIC && fn->prop[1] == METAL_PHYSICAL) ||
            (fn->type == NODE_BSDF_PRINCIPLED && (nodetree_input_link(t, f, 30) >= 0 || fn->in[30][0] > 0.0f)))
            x->hair = true;
        if (fn->type == NODE_SUBSURFACE_SCATTERING || (fn->type == NODE_BSDF_PRINCIPLED && (nodetree_input_link(t, f, 7) >= 0 || fn->in[7][0] > 0.0f)))
            x->sss = true; // the random walk variant (KD_FLAG_SSS)
        if (fn->type == NODE_VOLUME_FIRE || fn->type == NODE_VOLUME_SMOKE || fn->type == NODE_VOLUME_EXPLOSION)
            x->position = true; // they read the volume object's grids at the position
        emit_header(x, ftype, fn->prop[0], p1, p2, fn->prop[3]);
        emit_operand(x, w);
        for (int k = 0; k < fd->nin; k++) emit_operand(x, ops[k]);
        if (!x->volume) {
            if (fn->type == NODE_BSDF_TRANSPARENT) x->shadow_pass = true;
            if (fn->type == NODE_BSDF_PRINCIPLED && (nodetree_input_link(t, f, 4) >= 0 || fn->in[4][0] < 1.0f))
                x->shadow_pass = true;
            if (ftype == NODE_EMISSION) x->c->emission_estimate += input_estimate(x, f, 0, true) * input_estimate(x, f, 1, false);
            if (fn->type == NODE_BSDF_PRINCIPLED)
                x->c->emission_estimate += input_estimate(x, f, 26, true) * input_estimate(x, f, 27, false);
        }
    }
    x->depth--;
}

// --- Constant material records -------------------------------------------------------------

static void put3(float* k, int at, const float* v) {
    k[at] = v[0];
    k[at + 1] = v[1];
    k[at + 2] = v[2];
}
static void put_int(float* k, int at, int v) { memcpy(&k[at], &v, sizeof v); }

static void pack_principled(const Node* n, float* k) {
    put3(k, KMAT_BASE_COLOR, n->in[0]);
    k[KMAT_METALLIC] = n->in[1][0];
    k[KMAT_ROUGHNESS] = n->in[2][0];
    k[KMAT_IOR] = n->in[3][0];
    k[KMAT_ALPHA] = n->in[4][0];
    k[KMAT_DIFFUSE_ROUGHNESS] = n->in[6][0];
    k[KMAT_SSS_WEIGHT] = n->in[7][0];
    put3(k, KMAT_SSS_RADIUS, n->in[8]);
    k[KMAT_SSS_SCALE] = n->in[9][0];
    k[KMAT_SSS_IOR] = n->in[10][0];
    k[KMAT_SSS_ANISOTROPY] = n->in[11][0];
    put_int(k, KMAT_SSS_METHOD, n->prop[1]);
    k[KMAT_SPECULAR_IOR_LEVEL] = n->in[12][0];
    put3(k, KMAT_SPECULAR_TINT, n->in[13]);
    k[KMAT_ANISOTROPIC] = n->in[14][0];
    k[KMAT_ANISOTROPIC_ROTATION] = n->in[15][0];
    k[KMAT_TRANSMISSION] = n->in[17][0];
    k[KMAT_COAT_WEIGHT] = n->in[18][0];
    k[KMAT_COAT_ROUGHNESS] = n->in[19][0];
    k[KMAT_COAT_IOR] = n->in[20][0];
    put3(k, KMAT_COAT_TINT, n->in[21]);
    k[KMAT_SHEEN_WEIGHT] = n->in[23][0];
    k[KMAT_SHEEN_ROUGHNESS] = n->in[24][0];
    put3(k, KMAT_SHEEN_TINT, n->in[25]);
    put3(k, KMAT_EMISSION_COLOR, n->in[26]);
    k[KMAT_EMISSION_STRENGTH] = n->in[27][0];
    k[KMAT_THIN_FILM_THICKNESS] = n->in[28][0];
    k[KMAT_THIN_FILM_IOR] = n->in[29][0];
    k[KMAT_DISPERSION_SCALE] = n->in[30][0];
    k[KMAT_DISPERSION_ABBE] = n->in[31][0];
}

static void pack_volume(const Node* n, float* k) {
    put3(k, KMAT_VOL_COLOR, n->in[0]);
    k[KMAT_VOL_DENSITY] = n->in[1][0];
    k[KMAT_VOL_ANISOTROPY] = n->in[2][0];
    put3(k, KMAT_VOL_ABSORPTION, n->in[3]);
    k[KMAT_VOL_EMISSION_STRENGTH] = n->in[4][0];
    put3(k, KMAT_VOL_EMISSION_COLOR, n->in[5]);
    k[KMAT_VOL_BLACKBODY] = n->in[6][0];
    put3(k, KMAT_VOL_BLACKBODY_TINT, n->in[7]);
    k[KMAT_VOL_TEMPERATURE] = n->in[8][0];
}

static bool node_has_input_links(const NodeTree* t, int n) {
    for (int i = 0; i < t->link_count; i++)
        if (t->links[i].to == n) return true;
    return false;
}

// Source node of an output input if it is `type` with no links of its own, else -1.
static int constant_source(const NodeTree* t, int out_node, int sock, int type) {
    int l = nodetree_input_link(t, out_node, sock);
    if (l < 0) return -1;
    int f = t->links[l].from;
    if (t->nodes[f].type != type || t->links[l].from_sock != 0 || node_has_input_links(t, f)) return -1;
    return f;
}

void svm_compile_material(const NodeTree* t, SvmCompiled* out, bool force_svm) {
    svm_compile_material_ex(t, out, force_svm, NULL, NULL);
}

static float g_tint_inv[3] = { 1, 1, 1 }; // svm_compile_material_tinted's, for compile_material

// tree_error: why the tree's node groups couldn't be flattened (t is NULL then): the program fails with it.
static void compile_flat_material(const NodeTree* t, SvmCompiled* out, bool force_svm, SvmImageFn image_id, void* user,
                                  int surface_color, const char* tree_error) {
    memset(out, 0, sizeof *out);
    out->ok = true;
    out->surface_entry = out->volume_entry = -1;
    float* k = out->kmat;
    // Defaults for the constant fields (also what a node program leaves untouched).
    Node def;
    node_init(&def, NODE_BSDF_PRINCIPLED);
    pack_principled(&def, k);
    node_init(&def, NODE_PRINCIPLED_VOLUME);
    pack_volume(&def, k);

    static Ctx x; // large (memo tables); the compiler runs on the main thread
    memset(&x, 0, sizeof x);
    x.t = t;
    x.c = out;
    x.image_id = image_id;
    x.image_user = user;
    x.surface_color = surface_color;
    x.surf_slot = UNSET;
    x.tint_slot = UNSET;
    for (int c = 0; c < 3; c++) x.tint_inv[c] = g_tint_inv[c];
    if (tree_error) fail(&x, tree_error);
    int flags = 0;
    int o = t ? nodetree_output_node(t) : -1;
    bool has_surface = o >= 0 && nodetree_input_link(t, o, 0) >= 0;
    bool has_volume = o >= 0 && nodetree_input_link(t, o, 1) >= 0;
    if (!has_surface && !has_volume) flags |= KMAT_FLAG_BLACK;

    bool has_disp = o >= 0 && nodetree_input_link(t, o, 2) >= 0;
    if (has_surface) {
        flags |= KMAT_FLAG_SURFACE;
        bool rain_wet = (surface_color == 0 || surface_color == 3) && (rain_context_wet_all() || rain_context_snow_all()); // the rain wets / snows on every material (rain.h)
        int p = force_svm || has_disp || rain_wet ? -1 : constant_source(t, o, 0, NODE_BSDF_PRINCIPLED);
        if (p >= 0) {
            const Node* pn = &t->nodes[p];
            pack_principled(pn, k);
            if (pn->prop[0] == DIST_MULTI_GGX) flags |= KMAT_FLAG_MULTISCATTER;
            if (pn->in[4][0] < 1.0f) flags |= KMAT_FLAG_SHADOW_PASS;
            if (pn->in[7][0] > 0.0f) flags |= KMAT_FLAG_SSS; // Subsurface Weight
            if (pn->in[30][0] > 0.0f) flags |= KMAT_FLAG_HAIR; // dispersion: the extended module
            out->emission_estimate = pn->in[27][0] * (0.2126f * pn->in[26][0] + 0.7152f * pn->in[26][1] + 0.0722f * pn->in[26][2]);
        } else {
            reset_context(&x);
            x.next_slot = 0;
            x.volume = false;
            out->surface_entry = out->code_len;
            if (has_disp) compile_displacement(&x, o);
            compile_closure(&x, o, 0, const_f(&x, 1.0f));
            if (rain_wet) emit_header(&x, SVM_OP_RAIN_WET, rain_attr_id(&x), 0, 0, 0);
            emit(&x, SVM_OP_END);
            if (x.shadow_pass) flags |= KMAT_FLAG_SHADOW_PASS;
            if (x.hair) flags |= KMAT_FLAG_HAIR;
            if (x.sss) flags |= KMAT_FLAG_SSS;
        }
    } else {
        flags |= KMAT_FLAG_SHADOW_PASS; // volume only: the surface is invisible
    }

    if (has_volume) {
        flags |= KMAT_FLAG_VOLUME;
        int p = force_svm ? -1 : constant_source(t, o, 1, NODE_PRINCIPLED_VOLUME);
        if (p >= 0) {
            pack_volume(&t->nodes[p], k);
        } else {
            reset_context(&x);
            x.volume = true;
            x.position = false;
            out->volume_entry = out->code_len;
            compile_closure(&x, o, 1, const_f(&x, 1.0f));
            emit(&x, SVM_OP_END);
            if (x.position) flags |= KMAT_FLAG_VOLUME_HETERO;
            if (x.hair) flags |= KMAT_FLAG_HAIR; // the simulation textures in a volume (the extended kernel module)
        }
    }

    reallocate_slots(&x);
    free(x.ref_at);
    free(x.ref_instr);
    free(x.alloc_base);
    free(x.alloc_size);
    x.ref_at = x.ref_instr = x.alloc_base = x.alloc_size = NULL;

    if (!out->ok) { // unusable program: Blender's magenta "missing shader" color
        out->surface_entry = out->volume_entry = -1;
        out->code_len = out->pool_len = out->reloc_len = 0;
        node_init(&def, NODE_BSDF_PRINCIPLED);
        def.in[0][0] = 1.0f;
        def.in[0][1] = 0.0f;
        def.in[0][2] = 1.0f;
        pack_principled(&def, k);
        flags = KMAT_FLAG_SURFACE | KMAT_FLAG_MULTISCATTER;
        out->emission_estimate = 0.0f;
    }
    // Material Output's Emission (NODE_OUTPUT_EMIT_PROP): footage that is seen but is no light, maybe shadowed
    int emit_mode = o >= 0 && t->nodes[o].type == NODE_OUTPUT_MATERIAL ? t->nodes[o].prop[NODE_OUTPUT_EMIT_PROP] : 0;
    if (out->ok && emit_mode != OUTPUT_EMIT_LIGHTS) {
        out->emission_estimate = 0.0f;
        if (emit_mode == OUTPUT_EMIT_SEEN_SHADOWED && (flags & KMAT_FLAG_SURFACE)) flags |= KMAT_FLAG_EMIT_SHADOWED;
    }
    if (out->emission_estimate > 0.0f && (flags & KMAT_FLAG_SURFACE)) flags |= KMAT_FLAG_EMISSIVE;
    put_int(k, KMAT_FLAGS, flags);
    put_int(k, KMAT_SVM_SURFACE, -1);
    put_int(k, KMAT_SVM_VOLUME, -1);
    k[KMAT_EMISSION_ESTIMATE] = out->emission_estimate;
}

// Every material and World program starts here: node groups are flattened into a temporary copy of the tree (shgroup.h;
// a tree without them is compiled as it is).
static void compile_material(const NodeTree* t, SvmCompiled* out, bool force_svm, SvmImageFn image_id, void* user,
                             int surface_color) {
    NodeTree* flat = NULL;
    char why[128] = "";
    bool ok = !t || shgroup_flatten(t, &flat, why, sizeof why);
    compile_flat_material(ok ? (flat ? flat : t) : NULL, out, force_svm, image_id, user, surface_color, ok ? NULL : why);
    free(flat);
}

void svm_compile_material_ex(const NodeTree* t, SvmCompiled* out, bool force_svm, SvmImageFn image_id, void* user) {
    compile_material(t, out, force_svm, image_id, user, 0);
}

void svm_compile_material_surface_color(const NodeTree* t, SvmCompiled* out, SvmImageFn image_id, void* user) {
    if (t) {
        compile_material(t, out, true, image_id, user, 1);
        return;
    }
    NodeTree* d = malloc(sizeof *d); // Cycles' default surface: a diffuse Principled BSDF, its color from the surface
    if (!d) {
        memset(out, 0, sizeof *out);
        return;
    }
    nodetree_default_material(d);
    int p = nodetree_surface_principled(d);
    if (p >= 0) d->nodes[p].in[12][0] = 0.0f;
    compile_material(d, out, true, image_id, user, 1);
    free(d);
}

void svm_compile_material_tinted(const NodeTree* t, const float base[3], SvmCompiled* out, SvmImageFn image_id, void* user) {
    for (int c = 0; c < 3; c++) g_tint_inv[c] = 1.0f / fmaxf(base ? base[c] : 1.0f, 1e-3f);
    NodeTree* d = t ? NULL : malloc(sizeof *d); // no tree: Cycles' default surface
    if (d) nodetree_default_material(d);
    compile_material(t ? t : d, out, true, image_id, user, 3);
    free(d);
    for (int c = 0; c < 3; c++) g_tint_inv[c] = 1.0f;
}

void svm_compile_material_particle_color(const float base_color[3], SvmCompiled* out) {
    NodeTree* d = malloc(sizeof *d); // the default surface (a diffuse Principled BSDF), its color the particle's
    if (!d) {
        memset(out, 0, sizeof *out);
        return;
    }
    nodetree_default_material(d);
    int p = nodetree_surface_principled(d);
    if (p >= 0) {
        d->nodes[p].in[12][0] = 0.0f;
        for (int c = 0; c < 3 && base_color; c++) d->nodes[p].in[0][c] = base_color[c];
    }
    compile_material(d, out, true, NULL, NULL, 2);
    free(d);
}

static bool compile_flat_base_color(const NodeTree* t, SvmCompiled* out, SvmImageFn image_id, void* user, float constant[3]) {
    memset(out, 0, sizeof *out);
    out->ok = true;
    out->surface_entry = out->volume_entry = -1;
    int o = t ? nodetree_output_node(t) : -1;
    int n = -1, l = o >= 0 ? nodetree_input_link(t, o, 0) : -1;
    for (int depth = 0; l >= 0 && depth < 64; depth++) { // through Mix / Add Shader: the first shader
        int f = t->links[l].from;
        int type = t->nodes[f].type;
        if (type == NODE_MIX_SHADER || type == NODE_ADD_SHADER || type == NODE_LAYER_SHADER) {
            int a = type == NODE_ADD_SHADER ? 0 : 1;
            l = nodetree_input_link(t, f, a);
            if (l < 0) l = nodetree_input_link(t, f, a + 1);
            continue;
        }
        n = shader_color_input(type) >= 0 ? f : -1;
        break;
    }
    if (n < 0) return false;
    // Principled Hair by Melanin / Absorption: no color input (material_viewport_color gives the fiber's albedo)
    if (t->nodes[n].type == NODE_BSDF_HAIR_PRINCIPLED && t->nodes[n].prop[1] != HAIR_PARAM_COLOR) return false;
    int cin = shader_color_input(t->nodes[n].type);
    if (nodetree_input_link(t, n, cin) < 0) {
        for (int c = 0; c < 3; c++) constant[c] = t->nodes[n].in[cin][c];
        return true;
    }
    static Ctx x;
    memset(&x, 0, sizeof x);
    x.t = t;
    x.c = out;
    x.image_id = image_id;
    x.image_user = user;
    x.surf_slot = UNSET;
    reset_context(&x);
    out->surface_entry = out->code_len;
    int col = compile_input(&x, n, cin);
    emit_header(&x, NODE_EMISSION, 0, 0, 0, 0);
    emit_operand(&x, const_f(&x, 1.0f));
    emit_operand(&x, col);
    emit_operand(&x, const_f(&x, 1.0f));
    emit(&x, SVM_OP_END);
    reallocate_slots(&x);
    free(x.ref_at);
    free(x.ref_instr);
    free(x.alloc_base);
    free(x.alloc_size);
    if (!out->ok) {
        svm_compiled_free(out);
        out->surface_entry = -1;
        constant[0] = 1.0f, constant[1] = 0.0f, constant[2] = 1.0f; // Blender's missing shader
    }
    int flags = KMAT_FLAG_SURFACE;
    memcpy(&out->kmat[KMAT_FLAGS], &flags, sizeof flags);
    int none = -1;
    memcpy(&out->kmat[KMAT_SVM_SURFACE], &none, sizeof none);
    memcpy(&out->kmat[KMAT_SVM_VOLUME], &none, sizeof none);
    return true;
}

bool svm_compile_base_color(const NodeTree* t, SvmCompiled* out, SvmImageFn image_id, void* user, float constant[3]) {
    NodeTree* flat = NULL;
    char why[128] = "";
    if (t && !shgroup_flatten(t, &flat, why, sizeof why)) {
        memset(out, 0, sizeof *out);
        out->surface_entry = out->volume_entry = -1;
        snprintf(out->error, sizeof out->error, "%s", why);
        constant[0] = 1.0f, constant[1] = 0.0f, constant[2] = 1.0f; // Blender's missing shader
        return true;
    }
    bool has = compile_flat_base_color(flat ? flat : t, out, image_id, user, constant);
    free(flat);
    return has;
}

void svm_compiled_free(SvmCompiled* c) {
    free(c->code);
    free(c->pool);
    free(c->reloc);
    c->code = NULL;
    c->pool = NULL;
    c->reloc = NULL;
    c->code_len = c->pool_len = c->reloc_len = 0;
    c->code_cap = c->pool_cap = c->reloc_cap = 0;
}

int svm_compiled_size(const SvmCompiled* c) {
    if (c->surface_entry < 0 && c->volume_entry < 0) return 0;
    return c->code_len + c->pool_len;
}

void svm_compiled_emit(const SvmCompiled* c, float* kfloats, int base, float* kmat_out) {
    memcpy(kmat_out, c->kmat, sizeof c->kmat);
    if (svm_compiled_size(c) == 0) return;
    memcpy(kfloats + base, c->code, sizeof(int32_t) * (size_t)c->code_len);
    memcpy(kfloats + base + c->code_len, c->pool, sizeof(float) * (size_t)c->pool_len);
    for (int i = 0; i < c->reloc_len; i++) {
        int at = c->reloc[i];
        int32_t w;
        memcpy(&w, &c->code[at], sizeof w);
        int32_t abs_addr = -(base + c->code_len + (-w - 1));
        memcpy(&kfloats[base + at], &abs_addr, sizeof abs_addr);
    }
    if (c->surface_entry >= 0) put_int(kmat_out, KMAT_SVM_SURFACE, base + c->surface_entry);
    if (c->volume_entry >= 0) put_int(kmat_out, KMAT_SVM_VOLUME, base + c->volume_entry);
}

// A volume object without a material: Blender's default Principled Volume (density 1, gray), the grids multiplying it.
void svm_default_volume(float* kmat) {
    NodeTree* t = malloc(sizeof *t);
    if (!t) return;
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 300, 0), pv = nodetree_add_node(t, NODE_PRINCIPLED_VOLUME, 0, 0);
    if (out >= 0 && pv >= 0) nodetree_link(t, pv, 0, out, 1);
    SvmCompiled c;
    svm_compile_material(t, &c, false);
    memcpy(kmat, c.kmat, sizeof c.kmat);
    svm_compiled_free(&c);
    free(t);
}

void svm_default_surface(const float color[3], float* kmat) {
    NodeTree* t = malloc(sizeof *t);
    if (!t) return;
    nodetree_default_material(t);
    int p = nodetree_surface_principled(t);
    for (int c = 0; c < 3; c++) t->nodes[p].in[0][c] = color[c] < 0.0f ? 0.0f : (color[c] > 1.0f ? 1.0f : color[c]);
    t->nodes[p].in[12][0] = 0.0f; // no specular layer: a plain diffuse BSDF
    SvmCompiled c;
    svm_compile_material(t, &c, false);
    memcpy(kmat, c.kmat, sizeof c.kmat);
    svm_compiled_free(&c);
    free(t);
}

void svm_compile_world(const NodeTree* t, SvmCompiled* out, SvmImageFn image_id, void* user) {
    compile_material(t, out, true, image_id, user, false);
}

static void compile_flat_preview(const NodeTree* t, int node, int sock, SvmCompiled* out, SvmImageFn image_id, void* user,
                                 const char* tree_error) {
    memset(out, 0, sizeof *out);
    out->ok = true;
    out->surface_entry = out->volume_entry = -1;
    float* k = out->kmat;
    Node def;
    node_init(&def, NODE_BSDF_PRINCIPLED);
    pack_principled(&def, k);
    node_init(&def, NODE_PRINCIPLED_VOLUME);
    pack_volume(&def, k);
    static Ctx x; // the compiler runs on the main thread
    memset(&x, 0, sizeof x);
    x.t = t;
    x.c = out;
    x.image_id = image_id;
    x.image_user = user;
    x.surf_slot = UNSET;
    if (tree_error) fail(&x, tree_error);
    int flags = KMAT_FLAG_SURFACE | KMAT_FLAG_MULTISCATTER;
    const NodeDef* d = t && node >= 0 && node < t->node_count ? node_def(t->nodes[node].type) : NULL;
    bool shader = d && sock >= 0 && sock < d->nout && d->out[sock].type == SOCK_SHADER;
    if (d && sock >= 0 && sock < d->nout) {
        for (int pass = 0; pass < (shader ? 2 : 1); pass++) { // a shader: its surface, then its volume
            reset_context(&x);
            x.volume = pass == 1;
            x.position = false;
            int entry = out->code_len;
            compile_closure_from(&x, node, sock, const_f(&x, 1.0f));
            emit(&x, SVM_OP_END);
            if (pass == 0) out->surface_entry = entry;
            else out->volume_entry = entry, flags |= KMAT_FLAG_VOLUME | KMAT_FLAG_VOLUME_HETERO;
            if (x.hair) flags |= KMAT_FLAG_HAIR;
            if (x.sss) flags |= KMAT_FLAG_SSS;
        }
    } else {
        out->ok = false;
    }
    reallocate_slots(&x);
    free(x.ref_at);
    free(x.ref_instr);
    free(x.alloc_base);
    free(x.alloc_size);
    if (!out->ok) {
        out->surface_entry = out->volume_entry = -1;
        out->code_len = out->pool_len = out->reloc_len = 0;
        node_init(&def, NODE_BSDF_PRINCIPLED);
        def.in[0][0] = 1.0f, def.in[0][1] = 0.0f, def.in[0][2] = 1.0f;
        pack_principled(&def, k);
        flags = KMAT_FLAG_SURFACE | KMAT_FLAG_MULTISCATTER;
    }
    put_int(k, KMAT_FLAGS, flags);
    put_int(k, KMAT_SVM_SURFACE, -1);
    put_int(k, KMAT_SVM_VOLUME, -1);
    k[KMAT_EMISSION_ESTIMATE] = out->emission_estimate;
}

// The closures of one node output: through the node groups, the preview follows the output to what feeds it.
void svm_compile_preview(const NodeTree* t, int node, int sock, SvmCompiled* out, SvmImageFn image_id, void* user) {
    NodeTree* flat = NULL;
    char why[128] = "";
    int n = node, k = sock;
    bool ok = !t || shgroup_flatten_view(t, node, sock, &flat, &n, &k, why, sizeof why);
    compile_flat_preview(ok ? (flat ? flat : t) : NULL, ok ? n : -1, k, out, image_id, user, ok ? NULL : why);
    free(flat);
}
