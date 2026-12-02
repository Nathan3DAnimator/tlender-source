#include "tflite_onnx.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn_runtime.h"

// --- Flatbuffers (read only, bounds checked) ------------------------------------------------------------------------

typedef struct Fb {
    const uint8_t* p;
    size_t n;
    bool bad;
} Fb;

static uint32_t rd32(Fb* f, size_t at) {
    if (at + 4 > f->n) {
        f->bad = true;
        return 0;
    }
    return (uint32_t)f->p[at] | (uint32_t)f->p[at + 1] << 8 | (uint32_t)f->p[at + 2] << 16 | (uint32_t)f->p[at + 3] << 24;
}
static uint16_t rd16(Fb* f, size_t at) {
    if (at + 2 > f->n) {
        f->bad = true;
        return 0;
    }
    return (uint16_t)(f->p[at] | f->p[at + 1] << 8);
}
static uint8_t rd8(Fb* f, size_t at) {
    if (at >= f->n) {
        f->bad = true;
        return 0;
    }
    return f->p[at];
}

// The position of field i of the table at t (0: absent)
static size_t fb_field(Fb* f, size_t t, int i) {
    if (!t) return 0;
    int32_t so = (int32_t)rd32(f, t);
    size_t vt = (size_t)((int64_t)t - so);
    if ((int64_t)t - so < 0 || vt >= f->n) {
        f->bad = true;
        return 0;
    }
    uint16_t vts = rd16(f, vt);
    if ((size_t)(4 + 2 * i) >= vts) return 0;
    uint16_t off = rd16(f, vt + 4 + 2 * (size_t)i);
    return off ? t + off : 0;
}
static size_t fb_deref(Fb* f, size_t at) { return at ? at + rd32(f, at) : 0; }
static uint32_t fb_u32(Fb* f, size_t t, int i, uint32_t def) {
    size_t a = fb_field(f, t, i);
    return a ? rd32(f, a) : def;
}
static int32_t fb_i32(Fb* f, size_t t, int i, int32_t def) { return (int32_t)fb_u32(f, t, i, (uint32_t)def); }
static uint8_t fb_u8(Fb* f, size_t t, int i, uint8_t def) {
    size_t a = fb_field(f, t, i);
    return a ? rd8(f, a) : def;
}
// A vector field: its first element's position and the length
static size_t fb_vec(Fb* f, size_t t, int i, uint32_t* len) {
    size_t v = fb_deref(f, fb_field(f, t, i));
    *len = v ? rd32(f, v) : 0;
    if (v && v + 4 + (size_t)*len > f->n) { // at least one byte each
        f->bad = true;
        *len = 0;
    }
    return v ? v + 4 : 0;
}
static size_t fb_vec_table(Fb* f, size_t first, uint32_t j) { return fb_deref(f, first + 4 * (size_t)j); }

// --- Protobuf (write) ------------------------------------------------------------------------------------------------

typedef struct Pb {
    uint8_t* p;
    size_t n, cap;
    bool oom;
} Pb;

static void pb_raw(Pb* b, const void* d, size_t n) {
    if (b->oom) return;
    if (b->n + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 256;
        while (nc < b->n + n) nc *= 2;
        uint8_t* np = realloc(b->p, nc);
        if (!np) {
            b->oom = true;
            return;
        }
        b->p = np, b->cap = nc;
    }
    if (n) memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void pb_varint(Pb* b, uint64_t v) {
    uint8_t t[10];
    int k = 0;
    do {
        t[k] = (uint8_t)(v & 0x7f);
        v >>= 7;
        if (v) t[k] |= 0x80;
        k++;
    } while (v);
    pb_raw(b, t, (size_t)k);
}
static void pb_tag(Pb* b, int field, int wt) { pb_varint(b, (uint64_t)(field << 3 | wt)); }
static void pb_int(Pb* b, int f, int64_t v) {
    pb_tag(b, f, 0);
    pb_varint(b, (uint64_t)v);
}
static void pb_bytes(Pb* b, int f, const void* d, size_t n) {
    pb_tag(b, f, 2);
    pb_varint(b, n);
    pb_raw(b, d, n);
}
static void pb_str(Pb* b, int f, const char* s) { pb_bytes(b, f, s, strlen(s)); }
static void pb_free(Pb* b) {
    free(b->p);
    memset(b, 0, sizeof *b);
}
static void pb_msg(Pb* b, int f, Pb* m) { // m is consumed
    if (m->oom) b->oom = true;
    pb_bytes(b, f, m->p, m->n);
    pb_free(m);
}

// --- The converter ------------------------------------------------------------------------------------------------------

enum { // TFLite BuiltinOperator
    OP_ADD = 0, OP_AVERAGE_POOL_2D = 1, OP_CONCATENATION = 2, OP_CONV_2D = 3, OP_DEPTHWISE_CONV_2D = 4, OP_DEQUANTIZE = 6,
    OP_FULLY_CONNECTED = 9, OP_LOGISTIC = 14, OP_MAX_POOL_2D = 17, OP_MUL = 18, OP_RELU = 19, OP_RELU6 = 21,
    OP_RESHAPE = 22, OP_RESIZE_BILINEAR = 23, OP_TANH = 28,
    OP_PAD = 34, OP_TRANSPOSE = 39, OP_MEAN = 40, OP_SUB = 41, OP_DIV = 42, OP_STRIDED_SLICE = 45, OP_PRELU = 54,
    OP_NEG = 59, OP_SUM = 74, OP_SQRT = 75, OP_RSQRT = 76, OP_SQUARED_DIFFERENCE = 99, OP_HARD_SWISH = 117,
};
enum { TT_FLOAT32 = 0, TT_FLOAT16 = 1, TT_INT32 = 2, TT_INT64 = 4 };
enum { ONNX_FLOAT = 1, ONNX_INT64 = 7 };

typedef struct Ten {
    int shape[8];
    int nd;
    int type;
    const uint8_t* data; // the constant's bytes (NULL: computed)
    size_t bytes;
    float* deq;          // a DEQUANTIZE'd constant (FP32)
    int64_t deq_n;
    bool init_done;      // emitted as the initializer "t<i>"
    bool batch;          // its first dimension follows the batch (computed from the inputs)
} Ten;

typedef struct Cv {
    Fb f;
    Ten* t;
    int nt;
    Pb nodes, inits;
    int uid;
    char* err;
    size_t cap;
    bool failed;
} Cv;

static void fail(Cv* c, const char* fmt, ...) {
    if (c->failed) return;
    c->failed = true;
    va_list a;
    va_start(a, fmt);
    vsnprintf(c->err, c->cap, fmt, a);
    va_end(a);
}

static void tname(int i, char* out) { snprintf(out, 24, "t%d", i); }
static void uname(Cv* c, char* out, const char* tag) { snprintf(out, 32, "%s_%d", tag, c->uid++); }

static void init_tensor(Cv* c, const char* name, const int64_t* dims, int nd, int type, const void* data, size_t bytes) {
    Pb t = { 0 };
    for (int i = 0; i < nd; i++) pb_int(&t, 1, dims[i]);
    pb_int(&t, 2, type);
    pb_str(&t, 8, name);
    pb_bytes(&t, 9, data, bytes);
    pb_msg(&c->inits, 5, &t);
}
static void init_i64(Cv* c, const char* name, const int64_t* v, int n) {
    int64_t d = n;
    init_tensor(c, name, &d, 1, ONNX_INT64, v, sizeof(int64_t) * (size_t)n);
}

// Attributes: each one a field 5 of the node, gathered in a Pb
static void attr_int(Pb* a, const char* name, int64_t v) {
    Pb m = { 0 };
    pb_str(&m, 1, name);
    pb_int(&m, 3, v);
    pb_int(&m, 20, 2);
    pb_msg(a, 5, &m);
}
static void attr_str(Pb* a, const char* name, const char* v) {
    Pb m = { 0 };
    pb_str(&m, 1, name);
    pb_str(&m, 4, v);
    pb_int(&m, 20, 3);
    pb_msg(a, 5, &m);
}
static void attr_ints(Pb* a, const char* name, const int64_t* v, int n) {
    Pb m = { 0 };
    pb_str(&m, 1, name);
    for (int i = 0; i < n; i++) pb_int(&m, 8, v[i]);
    pb_int(&m, 20, 7);
    pb_msg(a, 5, &m);
}

static void node(Cv* c, const char* op, const char* const* in, int nin, const char* out, Pb* attrs) {
    Pb m = { 0 };
    for (int i = 0; i < nin; i++) pb_str(&m, 1, in[i] ? in[i] : "");
    pb_str(&m, 2, out);
    char nm[32];
    uname(c, nm, "n");
    pb_str(&m, 3, nm);
    pb_str(&m, 4, op);
    if (attrs) {
        if (attrs->oom) m.oom = true;
        pb_raw(&m, attrs->p, attrs->n);
        pb_free(attrs);
    }
    pb_msg(&c->nodes, 1, &m);
}
static void node1(Cv* c, const char* op, const char* in, const char* out, Pb* attrs) { node(c, op, &in, 1, out, attrs); }
static void node2(Cv* c, const char* op, const char* a, const char* b, const char* out) {
    const char* in[2] = { a, b };
    node(c, op, in, 2, out, NULL);
}

static bool is_const(Cv* c, int i) { return i >= 0 && i < c->nt && (c->t[i].data || c->t[i].deq); }

// A constant tensor as floats (malloc'd), n elements
static float* const_f32(Cv* c, int i, int64_t* n) {
    Ten* t = &c->t[i];
    if (t->deq) {
        float* r = malloc(sizeof(float) * (size_t)(t->deq_n ? t->deq_n : 1));
        if (r) memcpy(r, t->deq, sizeof(float) * (size_t)t->deq_n);
        *n = t->deq_n;
        return r;
    }
    if (!t->data) return NULL;
    int64_t cnt = t->type == TT_FLOAT16 ? (int64_t)(t->bytes / 2) : (int64_t)(t->bytes / 4);
    float* r = malloc(sizeof(float) * (size_t)(cnt ? cnt : 1));
    if (!r) return NULL;
    for (int64_t k = 0; k < cnt; k++) {
        if (t->type == TT_FLOAT16) {
            uint16_t h;
            memcpy(&h, t->data + 2 * k, 2);
            r[k] = nn_half_to_float(h);
        } else if (t->type == TT_FLOAT32) {
            memcpy(&r[k], t->data + 4 * k, 4);
        } else if (t->type == TT_INT32) {
            int32_t v;
            memcpy(&v, t->data + 4 * k, 4);
            r[k] = (float)v;
        } else {
            free(r);
            return NULL;
        }
    }
    *n = cnt;
    return r;
}

// A constant integer tensor (INT32 or INT64), up to max values; returns the count (-1: not a constant)
static int const_ints(Cv* c, int i, int64_t* out, int max) {
    if (i < 0 || i >= c->nt || !c->t[i].data) return -1;
    Ten* t = &c->t[i];
    int es = t->type == TT_INT64 ? 8 : (t->type == TT_INT32 ? 4 : 0);
    if (!es) return -1;
    int n = (int)(t->bytes / (size_t)es);
    if (n > max) n = max;
    for (int k = 0; k < n; k++) {
        if (es == 8) memcpy(&out[k], t->data + 8 * k, 8);
        else {
            int32_t v;
            memcpy(&v, t->data + 4 * k, 4);
            out[k] = v;
        }
    }
    return n;
}

// The ONNX name of a tensor used as an input: a constant is emitted as an FP32 initializer the first time
static void use(Cv* c, int i, char* name) {
    tname(i, name);
    if (i < 0 || i >= c->nt) {
        fail(c, "tensor %d", i);
        return;
    }
    Ten* t = &c->t[i];
    if (!is_const(c, i) || t->init_done) return;
    int64_t n = 0;
    float* d = const_f32(c, i, &n);
    if (!d) {
        fail(c, "constant %d (type %d)", i, t->type);
        return;
    }
    int64_t dims[8];
    for (int k = 0; k < t->nd; k++) dims[k] = t->shape[k];
    init_tensor(c, name, dims, t->nd, ONNX_FLOAT, d, sizeof(float) * (size_t)n);
    free(d);
    t->init_done = true;
}

// The fused activation on `in`, written to `out`
static void act(Cv* c, int fn, const char* in, const char* out) {
    if (fn == 0) {
        node1(c, "Identity", in, out, NULL);
        return;
    }
    if (fn == 1) {
        node1(c, "Relu", in, out, NULL);
        return;
    }
    if (fn == 4) {
        node1(c, "Tanh", in, out, NULL);
        return;
    }
    if (fn == 2 || fn == 3) {
        char lo[32], hi[32];
        uname(c, lo, "lo"), uname(c, hi, "hi");
        float l = fn == 2 ? -1.0f : 0.0f, h = fn == 2 ? 1.0f : 6.0f;
        init_tensor(c, lo, NULL, 0, ONNX_FLOAT, &l, 4);
        init_tensor(c, hi, NULL, 0, ONNX_FLOAT, &h, 4);
        const char* ins[3] = { in, lo, hi };
        node(c, "Clip", ins, 3, out, NULL);
        return;
    }
    fail(c, "fused activation %d", fn);
}

// TF's SAME padding along one axis: begin and end
static void same_pad(int in, int k, int stride, int dil, int64_t* b, int64_t* e) {
    int out = (in + stride - 1) / stride;
    int eff = (k - 1) * dil + 1;
    int total = (out - 1) * stride + eff - in;
    if (total < 0) total = 0;
    *b = total / 2, *e = total - total / 2;
}

static const int64_t k_to_nchw[4] = { 0, 3, 1, 2 }, k_to_nhwc[4] = { 0, 2, 3, 1 };

static void conv(Cv* c, size_t opt, const int* in, int nin, int out, bool depthwise) {
    Fb* f = &c->f;
    int padding = fb_u8(f, opt, 0, 0), sw = fb_i32(f, opt, 1, 1), sh = fb_i32(f, opt, 2, 1);
    int fn = fb_u8(f, opt, depthwise ? 4 : 3, 0);
    int dw = fb_i32(f, opt, depthwise ? 5 : 4, 1), dh = fb_i32(f, opt, depthwise ? 6 : 5, 1);
    Ten* x = &c->t[in[0]];
    Ten* w = &c->t[in[1]];
    if (x->nd != 4 || w->nd != 4 || !is_const(c, in[1])) {
        fail(c, "conv: shapes");
        return;
    }
    int H = x->shape[1], W = x->shape[2], C = x->shape[3];
    int64_t wn = 0;
    float* wd = const_f32(c, in[1], &wn);
    if (!wd) {
        fail(c, "conv: weights");
        return;
    }
    int O, KH = w->shape[1], KW = w->shape[2], I, group;
    float* wt;
    if (depthwise) { // [1, KH, KW, C*M] -> [C*M, 1, KH, KW]
        O = w->shape[3], I = 1, group = C;
        wt = malloc(sizeof(float) * (size_t)wn);
        for (int o = 0; wt && o < O; o++)
            for (int y = 0; y < KH; y++)
                for (int xx = 0; xx < KW; xx++) wt[((size_t)o * KH + y) * KW + xx] = wd[((size_t)y * KW + xx) * O + o];
    } else { // [O, KH, KW, I] -> [O, I, KH, KW]
        O = w->shape[0], I = w->shape[3], group = I > 0 ? C / I : 1;
        wt = malloc(sizeof(float) * (size_t)wn);
        for (int o = 0; wt && o < O; o++)
            for (int y = 0; y < KH; y++)
                for (int xx = 0; xx < KW; xx++)
                    for (int i = 0; i < I; i++)
                        wt[(((size_t)o * I + i) * KH + y) * KW + xx] = wd[(((size_t)o * KH + y) * KW + xx) * I + i];
    }
    free(wd);
    if (!wt) {
        fail(c, "conv: memory");
        return;
    }
    char wname[32], bname[32], xin[24], xa[32], ya[32], yb[32], on[24];
    uname(c, wname, "w"), uname(c, bname, "b");
    int64_t wdims[4] = { O, I, KH, KW };
    init_tensor(c, wname, wdims, 4, ONNX_FLOAT, wt, sizeof(float) * (size_t)O * I * KH * KW);
    free(wt);
    float* bias = calloc((size_t)O, sizeof(float));
    if (nin > 2 && in[2] >= 0 && is_const(c, in[2])) {
        int64_t bn = 0;
        float* bd = const_f32(c, in[2], &bn);
        if (bd && bn == O && bias) memcpy(bias, bd, sizeof(float) * (size_t)O);
        free(bd);
    }
    int64_t bd1 = O;
    init_tensor(c, bname, &bd1, 1, ONNX_FLOAT, bias, sizeof(float) * (size_t)O);
    free(bias);
    use(c, in[0], xin);
    uname(c, xa, "nchw"), uname(c, ya, "conv"), uname(c, yb, "act");
    Pb a = { 0 };
    attr_ints(&a, "perm", k_to_nchw, 4);
    node1(c, "Transpose", xin, xa, &a);
    int64_t pads[4], strides[2] = { sh, sw }, dil[2] = { dh, dw }, kshape[2] = { KH, KW };
    if (padding == 0) {
        same_pad(H, KH, sh, dh, &pads[0], &pads[2]);
        same_pad(W, KW, sw, dw, &pads[1], &pads[3]);
    } else {
        pads[0] = pads[1] = pads[2] = pads[3] = 0;
    }
    a = (Pb){ 0 };
    attr_ints(&a, "strides", strides, 2);
    attr_ints(&a, "dilations", dil, 2);
    attr_ints(&a, "pads", pads, 4);
    attr_ints(&a, "kernel_shape", kshape, 2);
    attr_int(&a, "group", group);
    const char* ci[3] = { xa, wname, bname };
    node(c, "Conv", ci, 3, ya, &a);
    act(c, fn, ya, yb);
    tname(out, on);
    a = (Pb){ 0 };
    attr_ints(&a, "perm", k_to_nhwc, 4);
    node1(c, "Transpose", yb, on, &a);
}

static void pool(Cv* c, size_t opt, int in, int out, bool maxp) {
    Fb* f = &c->f;
    int padding = fb_u8(f, opt, 0, 0), sw = fb_i32(f, opt, 1, 1), sh = fb_i32(f, opt, 2, 1);
    int fw = fb_i32(f, opt, 3, 1), fh = fb_i32(f, opt, 4, 1), fn = fb_u8(f, opt, 5, 0);
    Ten* x = &c->t[in];
    if (x->nd != 4) {
        fail(c, "pool: shape");
        return;
    }
    char xin[24], xa[32], ya[32], yb[32], on[24];
    use(c, in, xin);
    uname(c, xa, "nchw"), uname(c, ya, "pool"), uname(c, yb, "act");
    Pb a = { 0 };
    attr_ints(&a, "perm", k_to_nchw, 4);
    node1(c, "Transpose", xin, xa, &a);
    int64_t pads[4] = { 0, 0, 0, 0 }, strides[2] = { sh, sw }, k[2] = { fh, fw };
    if (padding == 0) {
        same_pad(x->shape[1], fh, sh, 1, &pads[0], &pads[2]);
        same_pad(x->shape[2], fw, sw, 1, &pads[1], &pads[3]);
    }
    a = (Pb){ 0 };
    attr_ints(&a, "kernel_shape", k, 2);
    attr_ints(&a, "strides", strides, 2);
    attr_ints(&a, "pads", pads, 4);
    if (!maxp) attr_int(&a, "count_include_pad", 0);
    node1(c, maxp ? "MaxPool" : "AveragePool", xa, ya, &a);
    act(c, fn, ya, yb);
    tname(out, on);
    a = (Pb){ 0 };
    attr_ints(&a, "perm", k_to_nhwc, 4);
    node1(c, "Transpose", yb, on, &a);
}

// A constant with batch 1 concatenated to a batched tensor: expanded to the batch of `like`
static void expand_batch(Cv* c, const char* cname, const Ten* ct, const char* like, char* out) {
    char shp[32], b[32], rest[32], full[32], st[32], en[32];
    uname(c, shp, "shape"), uname(c, b, "bdim"), uname(c, rest, "rest"), uname(c, full, "full"), uname(c, out, "exp");
    uname(c, st, "s0"), uname(c, en, "s1");
    node1(c, "Shape", like, shp, NULL);
    int64_t z = 0, one = 1;
    init_i64(c, st, &z, 1);
    init_i64(c, en, &one, 1);
    const char* si[3] = { shp, st, en };
    node(c, "Slice", si, 3, b, NULL);
    int64_t r[8];
    for (int k = 1; k < ct->nd; k++) r[k - 1] = ct->shape[k];
    init_i64(c, rest, r, ct->nd - 1);
    Pb a = { 0 };
    attr_int(&a, "axis", 0);
    const char* ci[2] = { b, rest };
    node(c, "Concat", ci, 2, full, &a);
    node2(c, "Expand", cname, full, out);
}

static void convert_op(Cv* c, size_t op, int code) {
    Fb* f = &c->f;
    uint32_t nin = 0, nout = 0;
    size_t vi = fb_vec(f, op, 1, &nin), vo = fb_vec(f, op, 2, &nout);
    int in[8], out = -1;
    if (nin > 8 || nout < 1) {
        fail(c, "op %d: inputs", code);
        return;
    }
    for (uint32_t k = 0; k < nin; k++) in[k] = (int32_t)rd32(f, vi + 4 * k);
    out = (int32_t)rd32(f, vo);
    if (out < 0 || out >= c->nt) {
        fail(c, "op %d: output", code);
        return;
    }
    for (uint32_t k = 0; k < nin; k++)
        if (in[k] >= c->nt) {
            fail(c, "op %d: input", code);
            return;
        }
    size_t opt = fb_deref(f, fb_field(f, op, 4));
    char a0[32], a1[32], on[24], tmp[32];
    tname(out, on);
    // the batch follows from the inputs
    for (uint32_t k = 0; k < nin; k++)
        if (in[k] >= 0 && c->t[in[k]].batch) c->t[out].batch = true;
    switch (code) {
    case OP_DEQUANTIZE: {
        Ten* t = &c->t[in[0]];
        if (!t->data) {
            fail(c, "DEQUANTIZE of a computed tensor");
            return;
        }
        int64_t n = 0;
        float* d = const_f32(c, in[0], &n);
        if (!d) {
            fail(c, "DEQUANTIZE (type %d)", t->type);
            return;
        }
        c->t[out].deq = d, c->t[out].deq_n = n, c->t[out].batch = false;
        return;
    }
    case OP_CONV_2D: conv(c, opt, in, (int)nin, out, false); return;
    case OP_DEPTHWISE_CONV_2D: conv(c, opt, in, (int)nin, out, true); return;
    case OP_MAX_POOL_2D: pool(c, opt, in[0], out, true); return;
    case OP_AVERAGE_POOL_2D: pool(c, opt, in[0], out, false); return;
    case OP_ADD:
    case OP_SUB:
    case OP_MUL:
    case OP_DIV: {
        const char* name = code == OP_ADD ? "Add" : code == OP_SUB ? "Sub" : code == OP_MUL ? "Mul" : "Div";
        int fn = fb_u8(f, opt, 0, 0);
        use(c, in[0], a0), use(c, in[1], a1);
        uname(c, tmp, "bin");
        node2(c, name, a0, a1, fn ? tmp : on);
        if (fn) act(c, fn, tmp, on);
        return;
    }
    case OP_SQUARED_DIFFERENCE:
        use(c, in[0], a0), use(c, in[1], a1);
        uname(c, tmp, "d");
        node2(c, "Sub", a0, a1, tmp);
        node2(c, "Mul", tmp, tmp, on);
        return;
    case OP_PRELU:
        use(c, in[0], a0), use(c, in[1], a1);
        node2(c, "PRelu", a0, a1, on);
        return;
    case OP_RESIZE_BILINEAR: { // NHWC -> NCHW, Resize by scales (the batch stays free), back to NHWC
        Ten* x = &c->t[in[0]];
        int64_t sz[2];
        if (x->nd != 4 || nin < 2 || const_ints(c, in[1], sz, 2) != 2 || x->shape[1] <= 0 || x->shape[2] <= 0) {
            fail(c, "RESIZE_BILINEAR: shapes");
            return;
        }
        bool align = fb_u8(f, opt, 2, 0) != 0, half = fb_u8(f, opt, 3, 0) != 0;
        char xa[32], ya[32], sc[32];
        use(c, in[0], a0);
        uname(c, xa, "nchw"), uname(c, ya, "rsz"), uname(c, sc, "scales");
        Pb a = { 0 };
        attr_ints(&a, "perm", k_to_nchw, 4);
        node1(c, "Transpose", a0, xa, &a);
        float s4[4] = { 1.0f, 1.0f, (float)sz[0] / (float)x->shape[1], (float)sz[1] / (float)x->shape[2] };
        int64_t d4 = 4;
        init_tensor(c, sc, &d4, 1, ONNX_FLOAT, s4, sizeof s4);
        a = (Pb){ 0 };
        attr_str(&a, "mode", "linear");
        attr_str(&a, "coordinate_transformation_mode", align ? "align_corners" : (half ? "half_pixel" : "asymmetric"));
        const char* ri[3] = { xa, "", sc };
        node(c, "Resize", ri, 3, ya, &a);
        a = (Pb){ 0 };
        attr_ints(&a, "perm", k_to_nhwc, 4);
        node1(c, "Transpose", ya, on, &a);
        return;
    }
    case OP_RELU: use(c, in[0], a0), act(c, 1, a0, on); return;
    case OP_RELU6: use(c, in[0], a0), act(c, 3, a0, on); return;
    case OP_LOGISTIC: use(c, in[0], a0), node1(c, "Sigmoid", a0, on, NULL); return;
    case OP_TANH: use(c, in[0], a0), node1(c, "Tanh", a0, on, NULL); return;
    case OP_NEG: use(c, in[0], a0), node1(c, "Neg", a0, on, NULL); return;
    case OP_SQRT: use(c, in[0], a0), node1(c, "Sqrt", a0, on, NULL); return;
    case OP_HARD_SWISH: use(c, in[0], a0), node1(c, "HardSwish", a0, on, NULL); return;
    case OP_RSQRT:
        use(c, in[0], a0);
        uname(c, tmp, "sqrt");
        node1(c, "Sqrt", a0, tmp, NULL);
        node1(c, "Reciprocal", tmp, on, NULL);
        return;
    case OP_PAD: {
        int64_t p[16], pads[16];
        int n = const_ints(c, in[1], p, 16);
        int r = n / 2;
        if (n < 2 || n % 2) {
            fail(c, "PAD: paddings");
            return;
        }
        for (int k = 0; k < r; k++) pads[k] = p[2 * k], pads[r + k] = p[2 * k + 1];
        use(c, in[0], a0);
        uname(c, a1, "pads");
        init_i64(c, a1, pads, 2 * r);
        node2(c, "Pad", a0, a1, on);
        return;
    }
    case OP_RESHAPE: {
        int64_t s[8];
        int n = nin > 1 ? const_ints(c, in[1], s, 8) : -1;
        if (n < 0 && opt) { // ReshapeOptions.new_shape
            uint32_t len = 0;
            size_t v = fb_vec(f, opt, 0, &len);
            n = len > 8 ? 8 : (int)len;
            for (int k = 0; k < n; k++) s[k] = (int32_t)rd32(f, v + 4 * (size_t)k);
        }
        if (n <= 0) { // the output tensor's own shape
            n = c->t[out].nd;
            for (int k = 0; k < n; k++) s[k] = c->t[out].shape[k];
        }
        if (c->t[in[0]].batch && c->t[in[0]].nd > 0 && c->t[in[0]].shape[0] == 1 && s[0] == 1) s[0] = 0; // the batch
        use(c, in[0], a0);
        uname(c, a1, "shape");
        init_i64(c, a1, s, n);
        node2(c, "Reshape", a0, a1, on);
        return;
    }
    case OP_TRANSPOSE: {
        int64_t p[8];
        int n = const_ints(c, in[1], p, 8);
        if (n <= 0) {
            fail(c, "TRANSPOSE: perm");
            return;
        }
        use(c, in[0], a0);
        Pb a = { 0 };
        attr_ints(&a, "perm", p, n);
        node1(c, "Transpose", a0, on, &a);
        return;
    }
    case OP_CONCATENATION: {
        int axis = fb_i32(f, opt, 0, 0), fn = fb_u8(f, opt, 1, 0);
        char names[8][32];
        const char* ins[8];
        int like = -1;
        for (uint32_t k = 0; k < nin; k++)
            if (!is_const(c, in[k]) && c->t[in[k]].batch) like = (int)k;
        for (uint32_t k = 0; k < nin; k++) {
            use(c, in[k], names[k]);
            if (like >= 0 && is_const(c, in[k]) && axis != 0 && c->t[in[k]].nd > 0 && c->t[in[k]].shape[0] == 1) {
                char e[32], ln[24];
                tname(in[like], ln);
                expand_batch(c, names[k], &c->t[in[k]], ln, e);
                snprintf(names[k], sizeof names[k], "%s", e);
            }
            ins[k] = names[k];
        }
        Pb a = { 0 };
        attr_int(&a, "axis", axis);
        uname(c, tmp, "cat");
        node(c, "Concat", ins, (int)nin, fn ? tmp : on, &a);
        if (fn) act(c, fn, tmp, on);
        return;
    }
    case OP_MEAN:
    case OP_SUM: {
        int64_t ax[8];
        int n = const_ints(c, in[1], ax, 8);
        bool keep = fb_u8(f, opt, 0, 0) != 0;
        if (n <= 0) {
            fail(c, "MEAN/SUM: axes");
            return;
        }
        use(c, in[0], a0);
        Pb a = { 0 };
        attr_int(&a, "keepdims", keep ? 1 : 0);
        if (code == OP_MEAN) {
            attr_ints(&a, "axes", ax, n); // opset 17: an attribute
            node1(c, "ReduceMean", a0, on, &a);
        } else {
            uname(c, a1, "axes");
            init_i64(c, a1, ax, n);
            const char* ri[2] = { a0, a1 };
            node(c, "ReduceSum", ri, 2, on, &a);
        }
        return;
    }
    case OP_STRIDED_SLICE: {
        int bm = fb_i32(f, opt, 0, 0), em = fb_i32(f, opt, 1, 0), el = fb_i32(f, opt, 2, 0), na = fb_i32(f, opt, 3, 0);
        int sm = fb_i32(f, opt, 4, 0);
        int64_t b[8], e[8], s[8];
        int nb = const_ints(c, in[1], b, 8), ne = const_ints(c, in[2], e, 8), ns = const_ints(c, in[3], s, 8);
        Ten* x = &c->t[in[0]];
        if (el || na || nb <= 0 || nb != ne || nb != ns || nb != x->nd) {
            fail(c, "STRIDED_SLICE (masks %d %d)", el, na);
            return;
        }
        int64_t st[8], en[8], ax[8], sp[8], sq[8];
        int n = 0, nsq = 0;
        for (int k = 0; k < nb; k++) {
            bool batch_axis = k == 0 && x->batch && x->shape[0] == 1;
            if (batch_axis) continue; // the whole batch (TFLite pinned it to 1)
            int64_t bb = (bm >> k) & 1 ? (s[k] > 0 ? 0 : INT64_MAX) : b[k];
            int64_t ee = (em >> k) & 1 ? (s[k] > 0 ? INT64_MAX : INT64_MIN) : e[k];
            if ((sm >> k) & 1) {
                ee = bb + 1;
                if (bb == -1) ee = INT64_MAX;
                sq[nsq++] = k;
            }
            st[n] = bb, en[n] = ee, ax[n] = k, sp[n] = s[k], n++;
        }
        use(c, in[0], a0);
        char sn[32], enn[32], an[32], spn[32], sl[32];
        if (n == 0) snprintf(sl, sizeof sl, "%s", a0);
        else {
            uname(c, sn, "st"), uname(c, enn, "en"), uname(c, an, "ax"), uname(c, spn, "sp");
            init_i64(c, sn, st, n), init_i64(c, enn, en, n), init_i64(c, an, ax, n), init_i64(c, spn, sp, n);
            uname(c, sl, "slice");
            const char* si[5] = { a0, sn, enn, an, spn };
            node(c, "Slice", si, 5, nsq ? sl : on, NULL);
        }
        if (nsq) {
            uname(c, an, "sq");
            init_i64(c, an, sq, nsq);
            node2(c, "Squeeze", sl, an, on);
        } else if (n == 0) {
            node1(c, "Identity", sl, on, NULL);
        }
        return;
    }
    case OP_FULLY_CONNECTED: { // MC8 (the hand's landmarks): y = x W^T + b, x flattened to [batch, in]
        int fn = fb_u8(f, opt, 0, 0), wf = fb_u8(f, opt, 1, 0);
        bool keep = fb_u8(f, opt, 2, 0) != 0;
        Ten* w = &c->t[in[1]];
        if (wf != 0 || keep || w->nd != 2 || !is_const(c, in[1])) {
            fail(c, "FULLY_CONNECTED (format %d, keep %d)", wf, (int)keep);
            return;
        }
        use(c, in[0], a0), use(c, in[1], a1);
        char flat[32], shp[32], b[24], g[32];
        uname(c, flat, "flat"), uname(c, shp, "shape"), uname(c, g, "gemm");
        int64_t s2[2] = { -1, w->shape[1] };
        init_i64(c, shp, s2, 2);
        node2(c, "Reshape", a0, shp, flat);
        bool bias = nin > 2 && in[2] >= 0;
        if (bias) use(c, in[2], b);
        const char* gi[3] = { flat, a1, bias ? b : "" };
        Pb a = { 0 };
        attr_int(&a, "transB", 1);
        node(c, "Gemm", gi, bias ? 3 : 2, fn ? g : on, &a);
        if (fn) act(c, fn, g, on);
        c->t[out].batch = c->t[in[0]].batch;
        return;
    }
    default: fail(c, "TFLite op %d not supported", code);
    }
}

static void value_info(Pb* g, int field, const char* name, const Ten* t, bool shape) {
    Pb vi = { 0 }, tp = { 0 }, tt = { 0 }, sh = { 0 };
    pb_str(&vi, 1, name);
    pb_int(&tt, 1, ONNX_FLOAT);
    if (shape) {
        for (int k = 0; k < t->nd; k++) {
            Pb d = { 0 };
            if (k == 0 && t->shape[0] == 1) pb_str(&d, 2, "N");
            else pb_int(&d, 1, t->shape[k]);
            pb_msg(&sh, 1, &d);
        }
        pb_msg(&tt, 2, &sh);
    }
    pb_msg(&tp, 1, &tt);
    pb_msg(&vi, 2, &tp);
    pb_msg(g, field, &vi);
}

bool tflite_to_onnx(const uint8_t* tfl, size_t n, uint8_t** out, size_t* out_n, char* err, size_t cap) {
    char tmp[64];
    if (!err) err = tmp, cap = sizeof tmp;
    *out = NULL, *out_n = 0;
    Cv c = { 0 };
    c.f.p = tfl, c.f.n = n, c.err = err, c.cap = cap;
    Fb* f = &c.f;
    if (n < 8 || memcmp(tfl + 4, "TFL3", 4) != 0) {
        snprintf(err, cap, "not a TFLite model");
        return false;
    }
    size_t model = rd32(f, 0); // the root table (fb_deref takes 0 as "absent")
    uint32_t nsub = 0, nbuf = 0, ncodes = 0;
    size_t subs = fb_vec(f, model, 2, &nsub), bufs = fb_vec(f, model, 4, &nbuf), codes = fb_vec(f, model, 1, &ncodes);
    if (f->bad || nsub < 1) {
        snprintf(err, cap, "TFLite: no subgraph");
        return false;
    }
    size_t sg = fb_vec_table(f, subs, 0);
    uint32_t nt = 0, nops = 0, ngi = 0, ngo = 0;
    size_t tens = fb_vec(f, sg, 0, &nt), ops = fb_vec(f, sg, 3, &nops), gin = fb_vec(f, sg, 1, &ngi), gout = fb_vec(f, sg, 2, &ngo);
    c.nt = (int)nt;
    c.t = calloc(nt ? nt : 1, sizeof(Ten));
    if (!c.t) return false;
    for (uint32_t i = 0; i < nt && !f->bad; i++) {
        size_t t = fb_vec_table(f, tens, i);
        uint32_t nd = 0;
        size_t sv = fb_vec(f, t, 0, &nd);
        c.t[i].nd = nd > 8 ? 8 : (int)nd;
        for (int k = 0; k < c.t[i].nd; k++) c.t[i].shape[k] = (int32_t)rd32(f, sv + 4 * (size_t)k);
        c.t[i].type = fb_u8(f, t, 1, 0);
        uint32_t b = fb_u32(f, t, 2, 0);
        if (b > 0 && b < nbuf) {
            size_t bt = fb_vec_table(f, bufs, b);
            uint32_t len = 0;
            size_t dv = fb_vec(f, bt, 0, &len);
            if (len) c.t[i].data = tfl + dv, c.t[i].bytes = len;
            else { // the large-model format: offset and size from the start of the file
                size_t oa = fb_field(f, bt, 1), sa = fb_field(f, bt, 2);
                uint64_t off = oa ? (uint64_t)rd32(f, oa) | (uint64_t)rd32(f, oa + 4) << 32 : 0;
                uint64_t sz = sa ? (uint64_t)rd32(f, sa) | (uint64_t)rd32(f, sa + 4) << 32 : 0;
                if (off > 1 && sz && off + sz <= n) c.t[i].data = tfl + off, c.t[i].bytes = (size_t)sz;
            }
        }
    }
    // the graph's inputs carry the batch
    Pb g = { 0 };
    for (uint32_t k = 0; k < ngi; k++) {
        int i = (int32_t)rd32(f, gin + 4 * k);
        if (i < 0 || i >= c.nt) continue;
        c.t[i].batch = c.t[i].nd > 0 && c.t[i].shape[0] == 1;
        char nm[24];
        tname(i, nm);
        value_info(&g, 11, nm, &c.t[i], true);
    }
    for (uint32_t k = 0; k < nops && !c.failed && !f->bad; k++) {
        size_t op = fb_vec_table(f, ops, k);
        uint32_t oc = fb_u32(f, op, 0, 0);
        if (oc >= ncodes) {
            fail(&c, "opcode %u", oc);
            break;
        }
        size_t code_t = fb_vec_table(f, codes, oc);
        int code = fb_i32(f, code_t, 3, 0), dep = (int8_t)fb_u8(f, code_t, 0, 0);
        if (dep > code) code = dep;
        convert_op(&c, op, code);
    }
    if (f->bad && !c.failed) fail(&c, "TFLite: damaged file");
    for (uint32_t k = 0; k < ngo && !c.failed; k++) {
        int i = (int32_t)rd32(f, gout + 4 * k);
        if (i < 0 || i >= c.nt) continue;
        char nm[24];
        tname(i, nm);
        value_info(&g, 12, nm, &c.t[i], false);
    }
    bool ok = !c.failed && !c.nodes.oom && !c.inits.oom && !g.oom;
    Pb model_pb = { 0 };
    if (ok) {
        Pb graph = { 0 };
        pb_raw(&graph, c.nodes.p, c.nodes.n);
        pb_str(&graph, 2, "tflite");
        pb_raw(&graph, c.inits.p, c.inits.n);
        pb_raw(&graph, g.p, g.n);
        pb_int(&model_pb, 1, 8); // IR version 8
        pb_str(&model_pb, 2, "tlender tflite_onnx");
        pb_msg(&model_pb, 7, &graph);
        Pb ops_pb = { 0 };
        pb_str(&ops_pb, 1, "");
        pb_int(&ops_pb, 2, 17);
        pb_msg(&model_pb, 8, &ops_pb);
        ok = !model_pb.oom;
    }
    for (int i = 0; i < c.nt; i++) free(c.t[i].deq);
    free(c.t);
    pb_free(&c.nodes), pb_free(&c.inits), pb_free(&g);
    if (!ok) {
        if (!c.failed) snprintf(err, cap, "out of memory");
        pb_free(&model_pb);
        return false;
    }
    *out = model_pb.p, *out_n = model_pb.n;
    return true;
}
