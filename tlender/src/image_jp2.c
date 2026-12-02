// JPEG 2000 in (image_read.h): JP2 files (the boxes of Annex I: ihdr, colr with sRGB / grey / sYCC, pclr + cmap, cdef)
// and bare J2K codestreams, ITU-T T.800 Part 1: tiles and tile-parts, COD / COC / QCD / QCC / RGN / POC in the main and
// tile headers, the five progression orders (and POC volumes), precincts, quality layers, SOP / EPH, every code-block
// style (bypass, reset, terminate each pass, vertically causal, segmentation symbols), EBCOT tier-1 with the MQ decoder,
// the reversible 5/3 and irreversible 9/7 wavelets (Annex F lifting with symmetric extension), scalar quantization
// (derived and expounded), the max-shift ROI, RCT / ICT, component subsampling. Code blocks decode in parallel.
// Not supported: PPM / PPT (packed headers), HTJ2K code blocks (Part 15), Part 2 extensions.
#include "image_read.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

enum { PRG_LRCP = 0, PRG_RLCP, PRG_RPCL, PRG_PCRL, PRG_CPRL };
enum { CB_LAZY = 1, CB_RESET = 2, CB_TERMALL = 4, CB_VSC = 8, CB_PTERM = 16, CB_SEGSYM = 32, CB_HT = 64 };

static int64_t cdiv(int64_t a, int64_t b) { return a >= 0 ? (a + b - 1) / b : -((-a) / b); }
static int64_t fdiv(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
static int floorlog2(int v) {
    int l = 0;
    while (v > 1) v >>= 1, l++;
    return l;
}

// --- Byte reader -----------------------------------------------------------------------------------------------------
typedef struct Rd {
    const uint8_t* d;
    size_t n, p;
    bool bad;
} Rd;
static int r8(Rd* r) {
    if (r->p >= r->n) {
        r->bad = true;
        return 0;
    }
    return r->d[r->p++];
}
static int r16(Rd* r) {
    int a = r8(r);
    return a << 8 | r8(r);
}
static uint32_t r32(Rd* r) {
    uint32_t a = (uint32_t)r16(r);
    return a << 16 | (uint32_t)r16(r);
}

// --- Coding parameters -----------------------------------------------------------------------------------------------
typedef struct TccP {
    int levels, xcb, ycb, cbsty, rev, prec_custom;
    uint8_t ppx[33], ppy[33];
    int qsty, guard;
    uint16_t expn[97], mant[97];
    int roishift;
} TccP;

typedef struct Poc {
    int rs, cs, lye, re, ce, prg;
} Poc;

typedef struct Tcp {
    int prg, layers, mct, scod;
    TccP* tccp;
    uint8_t *coc_set, *qcc_set;
    bool cod_set, qcd_set;
    Poc poc[32];
    int npoc;
    uint8_t* data;
    size_t n, cap;
    bool used;
} Tcp;

typedef struct Comp {
    int prec, sgnd, dx, dy;
} Comp;

typedef struct Dec {
    int x0, y0, x1, y1, tx0, ty0, tw, th, ntx, nty, nc;
    Comp* comp;
    Tcp main;
    Tcp* tile;
    char* err;
    size_t cap;
} Dec;

static void cod_apply(TccP* t, Rd* r, int prec_flag) {
    t->levels = r8(r);
    t->xcb = r8(r) + 2;
    t->ycb = r8(r) + 2;
    t->cbsty = r8(r);
    t->rev = r8(r);
    t->prec_custom = prec_flag;
    for (int i = 0; i < 33; i++) t->ppx[i] = t->ppy[i] = 15;
    if (prec_flag)
        for (int i = 0; i <= t->levels && i < 33; i++) {
            int v = r8(r);
            t->ppx[i] = (uint8_t)(v & 15);
            t->ppy[i] = (uint8_t)(v >> 4);
        }
}

static void qcd_apply(TccP* t, Rd* r, size_t end) {
    int s = r8(r);
    t->qsty = s & 31;
    t->guard = s >> 5;
    int i = 0;
    if (t->qsty == 0) {
        while (r->p < end && i < 97) {
            int v = r8(r);
            t->expn[i] = (uint16_t)(v >> 3);
            t->mant[i++] = 0;
        }
    } else {
        while (r->p + 2 <= end && i < 97) {
            int v = r16(r);
            t->expn[i] = (uint16_t)(v >> 11);
            t->mant[i++] = (uint16_t)(v & 0x7ff);
        }
    }
}

static bool tcp_alloc(Tcp* t, int nc) {
    t->tccp = calloc((size_t)nc, sizeof(TccP));
    t->coc_set = calloc((size_t)nc, 1);
    t->qcc_set = calloc((size_t)nc, 1);
    return t->tccp && t->coc_set && t->qcc_set;
}

static void tcp_free(Tcp* t) {
    free(t->tccp), free(t->coc_set), free(t->qcc_set), free(t->data);
    memset(t, 0, sizeof *t);
}

// One marker segment of a header (the main one or a tile-part's); r points after Lseg.
static bool header_marker(Dec* D, Tcp* t, int marker, Rd* r, size_t end) {
    int nc = D->nc;
    switch (marker) {
    case 0xFF52: { // COD
        int scod = r8(r);
        t->scod = scod;
        t->prg = r8(r);
        t->layers = r16(r);
        t->mct = r8(r);
        size_t sp = r->p;
        TccP tmp;
        memset(&tmp, 0, sizeof tmp);
        cod_apply(&tmp, r, scod & 1);
        for (int c = 0; c < nc; c++)
            if (!t->coc_set[c]) {
                TccP* q = &t->tccp[c];
                Rd rr = { r->d, r->n, sp, false };
                cod_apply(q, &rr, scod & 1);
            }
        t->cod_set = true;
        break;
    }
    case 0xFF53: { // COC
        int c = nc < 257 ? r8(r) : r16(r);
        int s = r8(r);
        if (c >= nc) return false;
        cod_apply(&t->tccp[c], r, s & 1);
        t->coc_set[c] = 1;
        break;
    }
    case 0xFF5C: { // QCD
        size_t sp = r->p;
        for (int c = 0; c < nc; c++)
            if (!t->qcc_set[c]) {
                Rd rr = { r->d, r->n, sp, false };
                qcd_apply(&t->tccp[c], &rr, end);
            }
        r->p = end;
        t->qcd_set = true;
        break;
    }
    case 0xFF5D: { // QCC
        int c = nc < 257 ? r8(r) : r16(r);
        if (c >= nc) return false;
        qcd_apply(&t->tccp[c], r, end);
        t->qcc_set[c] = 1;
        break;
    }
    case 0xFF5E: { // RGN
        int c = nc < 257 ? r8(r) : r16(r);
        r8(r); // Srgn: max-shift
        int s = r8(r);
        if (c < nc) t->tccp[c].roishift = s;
        break;
    }
    case 0xFF5F: { // POC
        t->npoc = 0;
        while (r->p < end && t->npoc < 32) {
            Poc* p = &t->poc[t->npoc++];
            p->rs = r8(r);
            p->cs = nc < 257 ? r8(r) : r16(r);
            p->lye = r16(r);
            p->re = r8(r);
            p->ce = nc < 257 ? r8(r) : r16(r);
            if (p->ce == 0) p->ce = 256;
            p->prg = r8(r);
        }
        break;
    }
    case 0xFF60: // PPM
    case 0xFF61: // PPT
        imgr_err(D->err, D->cap, N_("JPEG 2000 com cabeçalhos de pacote agrupados (PPM / PPT) não é suportado."));
        return false;
    default: break; // TLM, PLM, PLT, CRG, COM, CAP...: nothing to do
    }
    return !r->bad;
}

// --- Geometry --------------------------------------------------------------------------------------------------------
typedef struct TagNode {
    int value, low, parent;
} TagNode;
typedef struct TagT {
    TagNode* n;
} TagT;

static bool tag_init(TagT* t, int w, int h) {
    int total = 0, lw = w, lh = h;
    for (;;) {
        total += lw * lh;
        if (lw * lh <= 1) break;
        lw = (lw + 1) / 2;
        lh = (lh + 1) / 2;
    }
    t->n = malloc(sizeof(TagNode) * (size_t)total);
    if (!t->n) return false;
    int base = 0, pw = w, ph = h;
    while (pw * ph > 1) {
        int nw = (pw + 1) / 2, nh = (ph + 1) / 2, nbase = base + pw * ph;
        for (int y = 0; y < ph; y++)
            for (int x = 0; x < pw; x++) t->n[base + y * pw + x].parent = nbase + (y / 2) * nw + x / 2;
        base = nbase, pw = nw, ph = nh;
    }
    t->n[total - 1].parent = -1;
    for (int i = 0; i < total; i++) t->n[i].value = 9999, t->n[i].low = 0;
    return true;
}

typedef struct Seg {
    int maxp, passes, newp;
    uint32_t len, newlen;
} Seg;

typedef struct Cblk {
    int x0, y0, x1, y1;
    int numbps, lblock, nseg, segcap, newfirst;
    bool incl;
    Seg* seg;
    uint8_t* data;
    size_t len, cap;
} Cblk;

typedef struct PrecBand {
    int cw, ch;
    TagT incl, imsb;
    Cblk* cb;
} PrecBand;

typedef struct Prec {
    PrecBand b[3];
} Prec;

typedef struct Band {
    int x0, y0, x1, y1, orient, mb;
    float step;
    float* buf; // the decoded coefficients (integers for 5/3)
} Band;

typedef struct Res {
    int x0, y0, x1, y1, ppx, ppy, pw, ph, px0, py0, nb;
    Band band[3];
    Prec* prec;
    int* done; // per precinct: the layers already read
} Res;

typedef struct TComp {
    int x0, y0, x1, y1, numres;
    TccP* p;
    Res res[33];
} TComp;

typedef struct Tile {
    int x0, y0, x1, y1;
    TComp* tc;
} Tile;

static void seg_add(Cblk* cb, int cbsty) {
    if (cb->nseg == cb->segcap) {
        int nc = cb->segcap ? cb->segcap * 2 : 4;
        Seg* s = realloc(cb->seg, sizeof(Seg) * (size_t)nc);
        if (!s) return;
        cb->seg = s, cb->segcap = nc;
    }
    Seg* s = &cb->seg[cb->nseg++];
    memset(s, 0, sizeof *s);
    if (cbsty & CB_TERMALL) s->maxp = 1;
    else if (cbsty & CB_LAZY) {
        if (cb->nseg == 1) s->maxp = 10;
        else {
            int pm = cb->seg[cb->nseg - 2].maxp;
            s->maxp = (pm == 1 || pm == 10) ? 2 : 1;
        }
    } else s->maxp = 109;
}

static void tile_free(Tile* T, int nc) {
    if (!T->tc) return;
    for (int c = 0; c < nc; c++) {
        TComp* tc = &T->tc[c];
        for (int r = 0; r < tc->numres; r++) {
            Res* R = &tc->res[r];
            for (int b = 0; b < R->nb; b++) free(R->band[b].buf);
            if (R->prec)
                for (int p = 0; p < R->pw * R->ph; p++)
                    for (int b = 0; b < R->nb; b++) {
                        PrecBand* pb = &R->prec[p].b[b];
                        for (int k = 0; k < pb->cw * pb->ch; k++) free(pb->cb[k].seg), free(pb->cb[k].data);
                        free(pb->cb), free(pb->incl.n), free(pb->imsb.n);
                    }
            free(R->prec);
            free(R->done);
        }
    }
    free(T->tc);
    T->tc = NULL;
}

static bool tile_build(Dec* D, Tcp* tcp, int ti, Tile* T) {
    int p = ti % D->ntx, q = ti / D->ntx;
    int64_t tx0 = (int64_t)D->tx0 + (int64_t)p * D->tw, ty0 = (int64_t)D->ty0 + (int64_t)q * D->th;
    T->x0 = (int)(tx0 > D->x0 ? tx0 : D->x0);
    T->y0 = (int)(ty0 > D->y0 ? ty0 : D->y0);
    T->x1 = (int)(tx0 + D->tw < D->x1 ? tx0 + D->tw : D->x1);
    T->y1 = (int)(ty0 + D->th < D->y1 ? ty0 + D->th : D->y1);
    T->tc = calloc((size_t)D->nc, sizeof(TComp));
    if (!T->tc) return false;
    for (int c = 0; c < D->nc; c++) {
        TComp* tc = &T->tc[c];
        TccP* tp = &tcp->tccp[c];
        if (tp->levels > 32 || tp->xcb > 10 || tp->ycb > 10 || tp->xcb + tp->ycb > 12) return false;
        if (tp->cbsty & CB_HT) {
            imgr_err(D->err, D->cap, N_("JPEG 2000 de alta taxa (HTJ2K) não é suportado."));
            return false;
        }
        tc->p = tp;
        const Comp* cp = &D->comp[c];
        tc->x0 = (int)cdiv(T->x0, cp->dx), tc->y0 = (int)cdiv(T->y0, cp->dy);
        tc->x1 = (int)cdiv(T->x1, cp->dx), tc->y1 = (int)cdiv(T->y1, cp->dy);
        tc->numres = tp->levels + 1;
        int nl = tp->levels;
        for (int r = 0; r < tc->numres; r++) {
            Res* R = &tc->res[r];
            int lv = nl - r;
            int64_t s = (int64_t)1 << lv;
            R->x0 = (int)cdiv(tc->x0, s), R->y0 = (int)cdiv(tc->y0, s);
            R->x1 = (int)cdiv(tc->x1, s), R->y1 = (int)cdiv(tc->y1, s);
            R->ppx = tp->ppx[r], R->ppy = tp->ppy[r];
            if (r > 0 && (R->ppx == 0 || R->ppy == 0)) return false;
            if (R->x1 > R->x0) {
                R->px0 = (int)(R->x0 >> R->ppx);
                R->pw = (int)(cdiv(R->x1, (int64_t)1 << R->ppx) - R->px0);
            }
            if (R->y1 > R->y0) {
                R->py0 = (int)(R->y0 >> R->ppy);
                R->ph = (int)(cdiv(R->y1, (int64_t)1 << R->ppy) - R->py0);
            }
            R->nb = r == 0 ? 1 : 3;
            for (int b = 0; b < R->nb; b++) {
                Band* B = &R->band[b];
                int orient = r == 0 ? 0 : b + 1, xo = orient & 1, yo = orient >> 1;
                int nb = r == 0 ? nl : lv + 1;
                int64_t sb = (int64_t)1 << nb, off = nb > 0 ? (int64_t)1 << (nb - 1) : 0;
                B->orient = orient;
                B->x0 = (int)cdiv(tc->x0 - off * xo, sb), B->y0 = (int)cdiv(tc->y0 - off * yo, sb);
                B->x1 = (int)cdiv(tc->x1 - off * xo, sb), B->y1 = (int)cdiv(tc->y1 - off * yo, sb);
                int bi = r == 0 ? 0 : 3 * (r - 1) + 1 + b, gain = orient == 0 ? 0 : orient == 3 ? 2 : 1;
                int expn, mant;
                if (tp->qsty == 1) { // derived from the LL band's step
                    expn = tp->expn[0] - nl + nb;
                    mant = tp->mant[0];
                } else {
                    expn = tp->expn[bi < 97 ? bi : 96];
                    mant = tp->mant[bi < 97 ? bi : 96];
                }
                if (expn < 0) expn = 0;
                B->mb = tp->guard + expn - 1;
                int rb = D->comp[c].prec + gain;
                B->step = (float)((1.0 + mant / 2048.0) * ldexp(1.0, rb - expn));
                size_t bw = (size_t)(B->x1 > B->x0 ? B->x1 - B->x0 : 0), bh = (size_t)(B->y1 > B->y0 ? B->y1 - B->y0 : 0);
                B->buf = calloc(bw * bh + 1, sizeof(float));
                if (!B->buf) return false;
            }
            int np = R->pw * R->ph;
            R->prec = calloc((size_t)np + 1, sizeof(Prec));
            R->done = calloc((size_t)np + 1, sizeof(int));
            if (!R->prec || !R->done) return false;
            int xcb = tp->xcb, ycb = tp->ycb;
            int pbx = r > 0 ? R->ppx - 1 : R->ppx, pby = r > 0 ? R->ppy - 1 : R->ppy;
            if (xcb > pbx) xcb = pbx;
            if (ycb > pby) ycb = pby;
            for (int pi = 0; pi < np; pi++) {
                int i = pi % R->pw, j = pi / R->pw;
                for (int b = 0; b < R->nb; b++) {
                    Band* B = &R->band[b];
                    PrecBand* pb = &R->prec[pi].b[b];
                    int64_t qx0 = (int64_t)(R->px0 + i) << pbx, qy0 = (int64_t)(R->py0 + j) << pby;
                    int64_t qx1 = qx0 + ((int64_t)1 << pbx), qy1 = qy0 + ((int64_t)1 << pby);
                    if (qx0 < B->x0) qx0 = B->x0;
                    if (qy0 < B->y0) qy0 = B->y0;
                    if (qx1 > B->x1) qx1 = B->x1;
                    if (qy1 > B->y1) qy1 = B->y1;
                    if (qx1 <= qx0 || qy1 <= qy0) continue;
                    int cx0 = (int)(qx0 >> xcb), cy0 = (int)(qy0 >> ycb);
                    pb->cw = (int)(cdiv(qx1, (int64_t)1 << xcb) - cx0);
                    pb->ch = (int)(cdiv(qy1, (int64_t)1 << ycb) - cy0);
                    pb->cb = calloc((size_t)pb->cw * pb->ch, sizeof(Cblk));
                    if (!pb->cb || !tag_init(&pb->incl, pb->cw, pb->ch) || !tag_init(&pb->imsb, pb->cw, pb->ch)) return false;
                    for (int k = 0; k < pb->cw * pb->ch; k++) {
                        Cblk* cb = &pb->cb[k];
                        int64_t x0 = (int64_t)(cx0 + k % pb->cw) << xcb, y0 = (int64_t)(cy0 + k / pb->cw) << ycb;
                        int64_t x1 = x0 + ((int64_t)1 << xcb), y1 = y0 + ((int64_t)1 << ycb);
                        cb->x0 = (int)(x0 > qx0 ? x0 : qx0), cb->y0 = (int)(y0 > qy0 ? y0 : qy0);
                        cb->x1 = (int)(x1 < qx1 ? x1 : qx1), cb->y1 = (int)(y1 < qy1 ? y1 : qy1);
                    }
                }
            }
        }
    }
    return true;
}

// --- Tier-2 ----------------------------------------------------------------------------------------------------------
typedef struct Bio {
    const uint8_t *p, *end;
    uint32_t buf;
    int ct;
    bool over;
} Bio;

static void bio_in(Bio* b) {
    b->buf = (b->buf << 8) & 0xffff;
    b->ct = b->buf == 0xff00 ? 7 : 8;
    if (b->p < b->end) b->buf |= *b->p++;
    else b->over = true;
}
static int bio_bit(Bio* b) {
    if (b->ct == 0) bio_in(b);
    b->ct--;
    return (int)((b->buf >> b->ct) & 1);
}
static uint32_t bio_bits(Bio* b, int n) {
    uint32_t v = 0;
    while (n-- > 0) v = v << 1 | (uint32_t)bio_bit(b);
    return v;
}

static int tag_decode(TagT* t, Bio* b, int leaf, int threshold) {
    int stack[64], sp = 0, i = leaf;
    while (t->n[i].parent >= 0 && sp < 64) stack[sp++] = i, i = t->n[i].parent;
    int low = 0;
    for (;;) {
        TagNode* nd = &t->n[i];
        if (low > nd->low) nd->low = low;
        else low = nd->low;
        while (low < threshold && low < nd->value) {
            if (bio_bit(b)) nd->value = low;
            else low++;
            if (b->over) return 0;
        }
        nd->low = low;
        if (sp == 0) break;
        i = stack[--sp];
    }
    return t->n[i].value < threshold;
}

static int num_passes(Bio* b) {
    if (!bio_bit(b)) return 1;
    if (!bio_bit(b)) return 2;
    int n = (int)bio_bits(b, 2);
    if (n != 3) return 3 + n;
    n = (int)bio_bits(b, 5);
    if (n != 31) return 6 + n;
    return 37 + (int)bio_bits(b, 7);
}

typedef struct Strm {
    const uint8_t* d;
    size_t n, p;
} Strm;

// One packet (layer l, resolution r, component c, precinct pi); false when the data ran out.
static bool read_packet(const Tcp* tcp, Tile* T, Strm* s, int c, int r, int pi, int l) {
    TComp* tc = &T->tc[c];
    Res* R = &tc->res[r];
    Prec* P = &R->prec[pi];
    int sty = tc->p->cbsty;
    size_t pos = s->p;
    if (pos >= s->n) return false;
    if ((tcp->scod & 2) && pos + 6 <= s->n && s->d[pos] == 0xFF && s->d[pos + 1] == 0x91) pos += 6;
    Bio b = { s->d + pos, s->d + s->n, 0, 0, false };
    int present = bio_bit(&b);
    for (int bi = 0; bi < R->nb; bi++)
        for (int k = 0; k < P->b[bi].cw * P->b[bi].ch; k++) P->b[bi].cb[k].newfirst = P->b[bi].cb[k].nseg;
    if (present) {
        for (int bi = 0; bi < R->nb && !b.over; bi++) {
            PrecBand* pb = &P->b[bi];
            const Band* B = &R->band[bi];
            for (int k = 0; k < pb->cw * pb->ch && !b.over; k++) {
                Cblk* cb = &pb->cb[k];
                int inc = cb->incl ? bio_bit(&b) : tag_decode(&pb->incl, &b, k, l + 1);
                if (!inc) continue;
                if (!cb->incl) {
                    int i = 0;
                    while (i < 80 && !tag_decode(&pb->imsb, &b, k, i) && !b.over) i++;
                    cb->numbps = B->mb + 1 - i;
                    cb->lblock = 3;
                    cb->incl = true;
                }
                int n = num_passes(&b);
                while (bio_bit(&b) && !b.over) cb->lblock++;
                if (cb->lblock > 32) return false;
                if (cb->nseg == 0 || cb->seg[cb->nseg - 1].passes == cb->seg[cb->nseg - 1].maxp) seg_add(cb, sty);
                cb->newfirst = cb->nseg - 1;
                while (n > 0) {
                    Seg* sg = &cb->seg[cb->nseg - 1];
                    int take = sg->maxp - sg->passes;
                    if (take > n) take = n;
                    sg->newp = take;
                    sg->newlen = bio_bits(&b, cb->lblock + floorlog2(take));
                    sg->passes += take;
                    n -= take;
                    if (n > 0) {
                        int had = cb->nseg;
                        seg_add(cb, sty);
                        if (cb->nseg == had) return false;
                    }
                }
            }
        }
    }
    if (b.over) return false;
    if ((b.buf & 0xff) == 0xff) bio_in(&b); // align (a stuffed byte after a final 0xFF)
    pos = (size_t)(b.p - s->d);
    if ((tcp->scod & 4) && pos + 2 <= s->n && s->d[pos] == 0xFF && s->d[pos + 1] == 0x92) pos += 2;
    bool ok = true;
    for (int bi = 0; bi < R->nb; bi++) {
        PrecBand* pb = &P->b[bi];
        for (int k = 0; k < pb->cw * pb->ch; k++) {
            Cblk* cb = &pb->cb[k];
            for (int si = cb->newfirst; si < cb->nseg; si++) {
                Seg* sg = &cb->seg[si];
                size_t len = sg->newlen;
                if (len > s->n - pos) len = s->n - pos, ok = false;
                if (cb->len + len + 8 > cb->cap) {
                    size_t nc = (cb->len + len + 8) * 2;
                    uint8_t* nd = realloc(cb->data, nc);
                    if (!nd) return false;
                    cb->data = nd, cb->cap = nc;
                }
                memcpy(cb->data + cb->len, s->d + pos, len);
                cb->len += len;
                sg->len += (uint32_t)len;
                pos += len;
                sg->newlen = 0;
            }
            cb->newfirst = cb->nseg;
        }
    }
    s->p = pos;
    return ok;
}

static void try_packet(const Tcp* tcp, Tile* T, Strm* s, int c, int r, int pi, int l, bool* alive) {
    Res* R = &T->tc[c].res[r];
    if (!*alive || pi < 0 || pi >= R->pw * R->ph || R->done[pi] != l) return;
    R->done[pi]++;
    if (!read_packet(tcp, T, s, c, r, pi, l)) *alive = false;
}

// The precinct of (c, r) whose top-left is at x, y on the reference grid (-1 if none starts there).
static int prec_at(const Dec* D, const Tile* T, int c, int r, int64_t x, int64_t y) {
    const TComp* tc = &T->tc[c];
    const Res* R = &tc->res[r];
    int lv = tc->numres - 1 - r;
    int64_t dx = (int64_t)D->comp[c].dx << lv, dy = (int64_t)D->comp[c].dy << lv;
    int rpx = R->ppx + lv, rpy = R->ppy + lv;
    if (rpx > 62 || rpy > 62) return -1;
    if (!(y % (D->comp[c].dy * ((int64_t)1 << rpy)) == 0 || (y == T->y0 && (((int64_t)R->y0 << lv) % ((int64_t)1 << rpy)))))
        return -1;
    if (!(x % (D->comp[c].dx * ((int64_t)1 << rpx)) == 0 || (x == T->x0 && (((int64_t)R->x0 << lv) % ((int64_t)1 << rpx)))))
        return -1;
    if (R->pw == 0 || R->ph == 0 || R->x0 == R->x1 || R->y0 == R->y1) return -1;
    int pci = (int)(fdiv(cdiv(x, dx), (int64_t)1 << R->ppx) - fdiv(R->x0, (int64_t)1 << R->ppx));
    int pcj = (int)(fdiv(cdiv(y, dy), (int64_t)1 << R->ppy) - fdiv(R->y0, (int64_t)1 << R->ppy));
    if (pci < 0 || pcj < 0 || pci >= R->pw || pcj >= R->ph) return -1;
    return pci + pcj * R->pw;
}

static void decode_packets(const Dec* D, const Tcp* tcp, Tile* T) {
    Strm s = { tcp->data, tcp->n, 0 };
    bool alive = true;
    int maxres = 0;
    for (int c = 0; c < D->nc; c++)
        if (T->tc[c].numres > maxres) maxres = T->tc[c].numres;
    Poc vols[33];
    int nv = 0;
    if (tcp->npoc)
        for (int i = 0; i < tcp->npoc; i++) vols[nv++] = tcp->poc[i];
    vols[nv++] = (Poc){ 0, 0, tcp->layers, maxres, D->nc, tcp->prg }; // what the POC left out, in the default order
    for (int v = 0; v < nv && alive; v++) {
        Poc V = vols[v];
        if (V.ce > D->nc) V.ce = D->nc;
        if (V.re > maxres) V.re = maxres;
        if (V.lye > tcp->layers) V.lye = tcp->layers;
        if (V.prg <= PRG_RLCP) {
            bool lr = V.prg == PRG_LRCP;
            int na = lr ? V.lye : V.re, nb2 = lr ? V.re : V.lye;
            for (int a = lr ? 0 : V.rs; a < na && alive; a++)
                for (int bb = lr ? V.rs : 0; bb < nb2 && alive; bb++) {
                    int l = lr ? a : bb, r = lr ? bb : a;
                    for (int c = V.cs; c < V.ce && alive; c++) {
                        if (r >= T->tc[c].numres) continue;
                        Res* R = &T->tc[c].res[r];
                        for (int pi = 0; pi < R->pw * R->ph; pi++) try_packet(tcp, T, &s, c, r, pi, l, &alive);
                    }
                }
            continue;
        }
        // position-driven orders: the steps over the reference grid
        int64_t dx = 0, dy = 0;
        for (int c = V.cs; c < V.ce; c++)
            for (int r = V.rs; r < V.re && r < T->tc[c].numres; r++) {
                const Res* R = &T->tc[c].res[r];
                int lv = T->tc[c].numres - 1 - r;
                if (R->ppx + lv > 40 || R->ppy + lv > 40) continue;
                int64_t sx = (int64_t)D->comp[c].dx << (R->ppx + lv), sy = (int64_t)D->comp[c].dy << (R->ppy + lv);
                if (!dx || sx < dx) dx = sx;
                if (!dy || sy < dy) dy = sy;
            }
        if (!dx || !dy) continue;
#define FOR_Y for (int64_t y = T->y0; y < T->y1 && alive; y += dy - (y % dy))
#define FOR_X for (int64_t x = T->x0; x < T->x1 && alive; x += dx - (x % dx))
#define LAYERS(c, r)                                                                                                   \
    do {                                                                                                               \
        if ((r) < T->tc[c].numres) {                                                                                   \
            int pi_ = prec_at(D, T, c, r, x, y);                                                                       \
            if (pi_ >= 0)                                                                                              \
                for (int l = 0; l < V.lye && alive; l++) try_packet(tcp, T, &s, c, r, pi_, l, &alive);                \
        }                                                                                                              \
    } while (0)
        if (V.prg == PRG_RPCL) {
            for (int r = V.rs; r < V.re && alive; r++) FOR_Y FOR_X for (int c = V.cs; c < V.ce; c++) LAYERS(c, r);
        } else if (V.prg == PRG_PCRL) {
            FOR_Y FOR_X for (int c = V.cs; c < V.ce; c++) for (int r = V.rs; r < V.re; r++) LAYERS(c, r);
        } else if (V.prg == PRG_CPRL) {
            for (int c = V.cs; c < V.ce && alive; c++) FOR_Y FOR_X for (int r = V.rs; r < V.re; r++) LAYERS(c, r);
        }
#undef FOR_Y
#undef FOR_X
#undef LAYERS
    }
}

// --- Tier-1 ----------------------------------------------------------------------------------------------------------
static const struct {
    uint16_t qe;
    uint8_t nmps, nlps, sw;
} MQ[47] = {
    { 0x5601, 1, 1, 1 },   { 0x3401, 2, 6, 0 },   { 0x1801, 3, 9, 0 },   { 0x0AC1, 4, 12, 0 },  { 0x0521, 5, 29, 0 },
    { 0x0221, 38, 33, 0 }, { 0x5601, 7, 6, 1 },   { 0x5401, 8, 14, 0 },  { 0x4801, 9, 14, 0 },  { 0x3801, 10, 14, 0 },
    { 0x3001, 11, 17, 0 }, { 0x2401, 12, 18, 0 }, { 0x1C01, 13, 20, 0 }, { 0x1601, 29, 21, 0 }, { 0x5601, 15, 14, 1 },
    { 0x5401, 16, 14, 0 }, { 0x5101, 17, 15, 0 }, { 0x4801, 18, 16, 0 }, { 0x3801, 19, 17, 0 }, { 0x3401, 20, 18, 0 },
    { 0x3001, 21, 19, 0 }, { 0x2801, 22, 19, 0 }, { 0x2401, 23, 20, 0 }, { 0x2201, 24, 21, 0 }, { 0x1C01, 25, 22, 0 },
    { 0x1801, 26, 23, 0 }, { 0x1601, 27, 24, 0 }, { 0x1401, 28, 25, 0 }, { 0x1201, 29, 26, 0 }, { 0x1101, 30, 27, 0 },
    { 0x0AC1, 31, 28, 0 }, { 0x09C1, 32, 29, 0 }, { 0x08A1, 33, 30, 0 }, { 0x0521, 34, 31, 0 }, { 0x0441, 35, 32, 0 },
    { 0x02A1, 36, 33, 0 }, { 0x0221, 37, 34, 0 }, { 0x0141, 38, 35, 0 }, { 0x0111, 39, 36, 0 }, { 0x0085, 40, 37, 0 },
    { 0x0049, 41, 38, 0 }, { 0x0025, 42, 39, 0 }, { 0x0015, 43, 40, 0 }, { 0x0009, 44, 41, 0 }, { 0x0005, 45, 42, 0 },
    { 0x0001, 45, 43, 0 }, { 0x5601, 46, 46, 0 },
};

enum { CX_ZC = 0, CX_SC = 9, CX_MR = 14, CX_RL = 17, CX_UNI = 18, CX_COUNT = 19 };
enum { F_SIG = 1, F_NEG = 2, F_PI = 4, F_REF = 8 };

typedef struct Mqd {
    const uint8_t *bp, *end;
    uint32_t a, c;
    int ct;
    uint8_t st[CX_COUNT], mps[CX_COUNT];
} Mqd;

static void mq_reset(Mqd* m) {
    memset(m->st, 0, sizeof m->st);
    memset(m->mps, 0, sizeof m->mps);
    m->st[CX_ZC] = 4;
    m->st[CX_RL] = 3;
    m->st[CX_UNI] = 46;
}

static void mq_bytein(Mqd* m) {
    uint32_t next = m->bp + 1 < m->end ? m->bp[1] : 0xFF;
    if (*m->bp == 0xFF) {
        if (next > 0x8F) m->c += 0xFF00, m->ct = 8;
        else m->bp++, m->c += next << 9, m->ct = 7;
    } else {
        m->bp++;
        m->c += next << 8;
        m->ct = 8;
    }
}

// buf holds len bytes followed by at least two 0xFF.
static void mq_init(Mqd* m, const uint8_t* buf, size_t len) {
    m->bp = buf;
    m->end = buf + len + 2;
    m->c = (uint32_t)buf[0] << 16;
    mq_bytein(m);
    m->c <<= 7;
    m->ct -= 7;
    m->a = 0x8000;
}

static int mq_dec(Mqd* m, int cx) {
    int s = m->st[cx], d;
    uint32_t qe = MQ[s].qe;
    m->a -= qe;
    if ((m->c >> 16) < qe) {
        if (m->a < qe) {
            m->a = qe;
            d = m->mps[cx];
            m->st[cx] = MQ[s].nmps;
        } else {
            m->a = qe;
            d = !m->mps[cx];
            if (MQ[s].sw) m->mps[cx] ^= 1;
            m->st[cx] = MQ[s].nlps;
        }
    } else {
        m->c -= qe << 16;
        if (m->a & 0x8000) return m->mps[cx];
        if (m->a < qe) {
            d = !m->mps[cx];
            if (MQ[s].sw) m->mps[cx] ^= 1;
            m->st[cx] = MQ[s].nlps;
        } else {
            d = m->mps[cx];
            m->st[cx] = MQ[s].nmps;
        }
    }
    do {
        if (m->ct == 0) mq_bytein(m);
        m->a <<= 1;
        m->c <<= 1;
        m->ct--;
    } while (m->a < 0x8000);
    return d;
}

typedef struct Raw {
    const uint8_t *bp, *end;
    uint32_t c;
    int ct;
} Raw;

static int raw_dec(Raw* r) {
    if (r->ct == 0) {
        uint32_t b = r->bp < r->end ? *r->bp : 0xFF;
        if (r->c == 0xFF) {
            if (b > 0x8F) r->c = 0xFF, r->ct = 8;
            else r->c = b, r->bp++, r->ct = 7;
        } else {
            r->c = b;
            r->bp++;
            r->ct = 8;
        }
    }
    r->ct--;
    return (int)((r->c >> r->ct) & 1);
}

typedef struct T1 {
    int w, h, fs, orient;
    bool vsc;
    uint32_t* mag;
    uint8_t* f;
    Mqd m;
    Raw r;
    bool raw;
} T1;

static int zc_ctx(int orient, const uint8_t* p, int fs, bool cut) {
    int h = (p[-1] & F_SIG) + (p[1] & F_SIG);
    int v = (p[-fs] & F_SIG) + (cut ? 0 : (p[fs] & F_SIG));
    int d = (p[-fs - 1] & F_SIG) + (p[-fs + 1] & F_SIG) + (cut ? 0 : (p[fs - 1] & F_SIG) + (p[fs + 1] & F_SIG));
    if (orient == 3) {
        int hv = h + v;
        if (d >= 3) return 8;
        if (d == 2) return hv >= 1 ? 7 : 6;
        if (d == 1) return hv >= 2 ? 5 : hv == 1 ? 4 : 3;
        return hv >= 2 ? 2 : hv == 1 ? 1 : 0;
    }
    if (orient == 1) {
        int t = h;
        h = v;
        v = t;
    }
    if (h == 2) return 8;
    if (h == 1) return v >= 1 ? 7 : d >= 1 ? 6 : 5;
    if (v == 2) return 4;
    if (v == 1) return 3;
    return d >= 2 ? 2 : d == 1 ? 1 : 0;
}

static bool any_sig(const uint8_t* p, int fs, bool cut) {
    uint8_t o = p[-1] | p[1] | p[-fs] | p[-fs - 1] | p[-fs + 1];
    if (!cut) o |= p[fs] | p[fs - 1] | p[fs + 1];
    return (o & F_SIG) != 0;
}

static int dec_bit(T1* t, int cx) { return t->raw ? raw_dec(&t->r) : mq_dec(&t->m, cx); }

static int dec_sign(T1* t, const uint8_t* p, bool cut) {
    if (t->raw) return raw_dec(&t->r);
    int fs = t->fs;
#define CONTRIB(q) (((q) & F_SIG) ? (((q) & F_NEG) ? -1 : 1) : 0)
    int H = CONTRIB(p[-1]) + CONTRIB(p[1]);
    int V = CONTRIB(p[-fs]) + (cut ? 0 : CONTRIB(p[fs]));
#undef CONTRIB
    H = H > 1 ? 1 : H < -1 ? -1 : H;
    V = V > 1 ? 1 : V < -1 ? -1 : V;
    int cx, xorbit = 0;
    if (H == 1) cx = V == 1 ? 13 : V == 0 ? 12 : 11;
    else if (H == 0) {
        cx = V == 0 ? 9 : 10;
        xorbit = V == -1;
    } else {
        cx = V == 1 ? 11 : V == 0 ? 12 : 13;
        xorbit = 1;
    }
    return mq_dec(&t->m, cx) ^ xorbit;
}

#define FP(t, x, y) (&(t)->f[((y) + 1) * (t)->fs + (x) + 1])

static void become_sig(T1* t, uint8_t* p, int x, int y, int bp, bool cut) {
    int neg = dec_sign(t, p, cut);
    *p |= (uint8_t)(F_SIG | (neg ? F_NEG : 0));
    t->mag[y * t->w + x] = 3u << bp;
}

static void pass_sig(T1* t, int bp) {
    for (int y0 = 0; y0 < t->h; y0 += 4)
        for (int x = 0; x < t->w; x++)
            for (int y = y0; y < y0 + 4 && y < t->h; y++) {
                uint8_t* p = FP(t, x, y);
                bool cut = t->vsc && (y & 3) == 3;
                if ((*p & F_SIG) || !any_sig(p, t->fs, cut)) continue;
                int v = dec_bit(t, CX_ZC + zc_ctx(t->orient, p, t->fs, cut));
                *p |= F_PI;
                if (v) become_sig(t, p, x, y, bp, cut);
            }
}

static void pass_ref(T1* t, int bp) {
    for (int y0 = 0; y0 < t->h; y0 += 4)
        for (int x = 0; x < t->w; x++)
            for (int y = y0; y < y0 + 4 && y < t->h; y++) {
                uint8_t* p = FP(t, x, y);
                if ((*p & (F_SIG | F_PI)) != F_SIG) continue;
                bool cut = t->vsc && (y & 3) == 3;
                int cx = (*p & F_REF) ? 16 : any_sig(p, t->fs, cut) ? 15 : 14;
                int v = dec_bit(t, cx);
                uint32_t* m = &t->mag[y * t->w + x];
                if (v) *m += 1u << bp;
                else *m -= 1u << bp;
                *p |= F_REF;
            }
}

static void pass_cln(T1* t, int bp, bool segsym) {
    int fs = t->fs;
    for (int y0 = 0; y0 < t->h; y0 += 4)
        for (int x = 0; x < t->w; x++) {
            int y = y0;
            if (y0 + 3 < t->h) {
                bool rl = true;
                for (int k = 0; k < 4 && rl; k++) {
                    const uint8_t* p = FP(t, x, y0 + k);
                    rl = !(*p & (F_SIG | F_PI)) && !any_sig(p, fs, t->vsc && k == 3);
                }
                if (rl) {
                    if (!mq_dec(&t->m, CX_RL)) continue;
                    int first = mq_dec(&t->m, CX_UNI) << 1;
                    first |= mq_dec(&t->m, CX_UNI);
                    y = y0 + first;
                    become_sig(t, FP(t, x, y), x, y, bp, t->vsc && (y & 3) == 3);
                    y++;
                }
            }
            for (; y < y0 + 4 && y < t->h; y++) {
                uint8_t* p = FP(t, x, y);
                if (*p & (F_SIG | F_PI)) continue;
                bool cut = t->vsc && (y & 3) == 3;
                if (mq_dec(&t->m, CX_ZC + zc_ctx(t->orient, p, fs, cut))) become_sig(t, p, x, y, bp, cut);
            }
        }
    if (segsym)
        for (int i = 0; i < 4; i++) mq_dec(&t->m, CX_UNI);
    for (int y = 0; y < t->h; y++)
        for (int x = 0; x < t->w; x++) *FP(t, x, y) &= (uint8_t)~F_PI;
}

typedef struct T1Job {
    Cblk* cb;
    Band* band;
    int cbsty, roishift, rev;
} T1Job;

static void t1_decode(void* arg, int index) {
    T1Job* j = &((T1Job*)arg)[index];
    Cblk* cb = j->cb;
    Band* B = j->band;
    int w = cb->x1 - cb->x0, h = cb->y1 - cb->y0;
    if (w <= 0 || h <= 0 || cb->nseg == 0) return;
    int planes = cb->numbps + j->roishift;
    if (planes <= 0 || planes > 31) return;
    T1 t;
    memset(&t, 0, sizeof t);
    t.w = w, t.h = h, t.fs = w + 2, t.orient = B->orient, t.vsc = (j->cbsty & CB_VSC) != 0;
    t.mag = calloc((size_t)w * h, sizeof(uint32_t));
    t.f = calloc((size_t)(w + 2) * (h + 2), 1);
    uint8_t* seg = malloc(cb->len + 8);
    if (!t.mag || !t.f || !seg) {
        free(t.mag), free(t.f), free(seg);
        return;
    }
    mq_reset(&t.m);
    int bp = planes - 1, ptype = 2; // the first pass is a cleanup
    size_t off = 0;
    for (int si = 0; si < cb->nseg && bp >= 0; si++) {
        Seg* sg = &cb->seg[si];
        size_t len = sg->len;
        if (off + len > cb->len) len = cb->len - off;
        memcpy(seg, cb->data + off, len);
        memset(seg + len, 0xFF, 8);
        off += len;
        t.raw = (j->cbsty & CB_LAZY) && bp + 1 <= planes - 4 && ptype < 2;
        if (t.raw) {
            t.r.bp = seg, t.r.end = seg + len, t.r.c = 0, t.r.ct = 0;
        } else mq_init(&t.m, seg, len);
        for (int pass = 0; pass < sg->passes && bp >= 0; pass++) {
            if (ptype == 0) pass_sig(&t, bp);
            else if (ptype == 1) pass_ref(&t, bp);
            else pass_cln(&t, bp, (j->cbsty & CB_SEGSYM) != 0);
            if ((j->cbsty & CB_RESET) && !t.raw) mq_reset(&t.m);
            if (++ptype == 3) ptype = 0, bp--;
        }
    }
    free(seg);
    // ROI, then the coefficients into the band
    uint32_t thresh = j->roishift ? 1u << (j->roishift + 1) : 0;
    int bw = B->x1 - B->x0;
    for (int y = 0; y < h; y++) {
        float* o = B->buf + (size_t)(cb->y0 - B->y0 + y) * bw + (cb->x0 - B->x0);
        for (int x = 0; x < w; x++) {
            uint32_t m = t.mag[y * w + x];
            if (thresh && m >= thresh) m >>= j->roishift;
            float v = j->rev ? (float)(m >> 1) : (float)m * 0.5f * B->step;
            o[x] = (*FP(&t, x, y) & F_NEG) ? -v : v;
        }
    }
    free(t.mag), free(t.f);
}

// --- Inverse wavelet -------------------------------------------------------------------------------------------------
// One line of n samples whose first absolute index is i0, interleaved in place (low at even absolute indices).
static void idwt_line(float* x, int n, int i0, bool rev, float* ext) {
    if (n == 1) {
        if (i0 & 1) x[0] = rev ? (float)((int)x[0] / 2) : x[0] * 0.5f;
        return;
    }
    if (n < 1) return;
    const int E = 4;
    float* e = ext + E;
    int period = 2 * (n - 1);
    for (int k = -E; k < n + E; k++) {
        int m = k;
        if (m < 0 || m >= n) {
            m %= period;
            if (m < 0) m += period;
            if (m >= n) m = period - m;
        }
        e[k] = x[m];
    }
    int par = i0 & 1; // relative index k is even absolute when (k + par) even
    if (rev) {
        for (int k = -3; k < n + 3; k++)
            if (((k + par) & 1) == 0) {
                int a = (int)e[k - 1], b = (int)e[k + 1];
                e[k] = (float)((int)e[k] - ((a + b + 2) >> 2));
            }
        for (int k = -2; k < n + 2; k++)
            if ((k + par) & 1) {
                int a = (int)e[k - 1], b = (int)e[k + 1];
                e[k] = (float)((int)e[k] + ((a + b) >> 1));
            }
    } else {
        const float K = 1.230174104914001f, A = -1.586134342059924f, Bt = -0.052980118572961f, G = 0.882911075530934f,
                    Dl = 0.443506852043971f;
        for (int k = -E; k < n + E; k++) e[k] *= ((k + par) & 1) ? 1.0f / K : K;
        for (int k = -3; k < n + 3; k++)
            if (!((k + par) & 1)) e[k] -= Dl * (e[k - 1] + e[k + 1]);
        for (int k = -3; k < n + 3; k++)
            if ((k + par) & 1) e[k] -= G * (e[k - 1] + e[k + 1]);
        for (int k = -2; k < n + 2; k++)
            if (!((k + par) & 1)) e[k] -= Bt * (e[k - 1] + e[k + 1]);
        for (int k = -1; k < n + 1; k++)
            if ((k + par) & 1) e[k] -= A * (e[k - 1] + e[k + 1]);
    }
    memcpy(x, e, sizeof(float) * (size_t)n);
}

// The tile-component's samples (malloc'd), from its bands.
static float* tc_reconstruct(TComp* tc) {
    bool rev = tc->p->rev == 1;
    Res* R0 = &tc->res[0];
    int w = R0->x1 - R0->x0, h = R0->y1 - R0->y0;
    float* cur = malloc(sizeof(float) * ((size_t)(w > 0 ? w : 0) * (h > 0 ? h : 0) + 1));
    if (!cur) return NULL;
    if (w > 0 && h > 0) memcpy(cur, R0->band[0].buf, sizeof(float) * (size_t)w * h);
    int maxd = 1;
    for (int r = 0; r < tc->numres; r++) {
        int a = tc->res[r].x1 - tc->res[r].x0, b = tc->res[r].y1 - tc->res[r].y0;
        if (a > maxd) maxd = a;
        if (b > maxd) maxd = b;
    }
    float* ext = malloc(sizeof(float) * (size_t)(maxd + 16));
    float* col = malloc(sizeof(float) * (size_t)(maxd + 16));
    if (!ext || !col) {
        free(cur), free(ext), free(col);
        return NULL;
    }
    for (int r = 1; r < tc->numres; r++) {
        Res* R = &tc->res[r];
        int rw = R->x1 - R->x0, rh = R->y1 - R->y0;
        int lw = (int)(cdiv(R->x1, 2) - cdiv(R->x0, 2)), lh = (int)(cdiv(R->y1, 2) - cdiv(R->y0, 2));
        float* nx = malloc(sizeof(float) * ((size_t)(rw > 0 ? rw : 0) * (rh > 0 ? rh : 0) + 1));
        if (!nx) {
            free(cur), free(ext), free(col);
            return NULL;
        }
        if (rw > 0 && rh > 0) {
            const Band *HL = &R->band[0], *LH = &R->band[1], *HH = &R->band[2];
            int hw = HL->x1 - HL->x0, hh = LH->y1 - LH->y0;
            (void)hh;
            int lx0 = (int)cdiv(R->x0, 2), ly0 = (int)cdiv(R->y0, 2), hx0 = (int)fdiv(R->x0, 2), hy0 = (int)fdiv(R->y0, 2);
            for (int y = 0; y < rh; y++) {
                int ay = R->y0 + y;
                bool low_y = !(ay & 1);
                int sy = low_y ? (ay >> 1) - ly0 : ((ay - 1) >> 1) - hy0;
                float* o = nx + (size_t)y * rw;
                for (int x = 0; x < rw; x++) {
                    int ax = R->x0 + x;
                    bool low_x = !(ax & 1);
                    int sx = low_x ? (ax >> 1) - lx0 : ((ax - 1) >> 1) - hx0;
                    float v;
                    if (low_y) v = low_x ? cur[(size_t)sy * lw + sx] : HL->buf[(size_t)sy * hw + sx];
                    else v = low_x ? LH->buf[(size_t)sy * lw + sx] : HH->buf[(size_t)sy * hw + sx];
                    o[x] = v;
                }
            }
            (void)lh;
            for (int y = 0; y < rh; y++) idwt_line(nx + (size_t)y * rw, rw, R->x0, rev, ext);
            for (int x = 0; x < rw; x++) {
                for (int y = 0; y < rh; y++) col[y] = nx[(size_t)y * rw + x];
                idwt_line(col, rh, R->y0, rev, ext);
                for (int y = 0; y < rh; y++) nx[(size_t)y * rw + x] = col[y];
            }
        }
        free(cur);
        cur = nx;
    }
    free(ext), free(col);
    return cur;
}

// --- Driver ----------------------------------------------------------------------------------------------------------
typedef struct Jp2Info {
    bool have_colr;
    int colr_enum;
    int ncdef;
    int cdef[16][3];
    int pclr_ne, pclr_npc;
    int pclr_bits[16];
    int32_t* pclr;
    int ncmap;
    int cmap[16][3]; // component, type (0 direct, 1 palette), palette column
} Jp2Info;

static bool parse_boxes(const uint8_t* d, size_t n, Jp2Info* ji, const uint8_t** cs, size_t* csn, int depth) {
    size_t p = 0;
    while (p + 8 <= n) {
        uint64_t len = (uint64_t)d[p] << 24 | (uint64_t)d[p + 1] << 16 | (uint64_t)d[p + 2] << 8 | d[p + 3];
        const uint8_t* type = d + p + 4;
        size_t hl = 8;
        if (len == 1) {
            if (p + 16 > n) return false;
            len = 0;
            for (int i = 0; i < 8; i++) len = len << 8 | d[p + 8 + i];
            hl = 16;
        } else if (len == 0) len = n - p;
        if (len < hl || len > n - p) len = n - p;
        const uint8_t* b = d + p + hl;
        size_t bn = (size_t)len - hl;
        if (!memcmp(type, "jp2c", 4) && !*cs) *cs = b, *csn = bn;
        else if (!memcmp(type, "jp2h", 4) && depth == 0) parse_boxes(b, bn, ji, cs, csn, 1);
        else if (!memcmp(type, "colr", 4) && bn >= 7 && !ji->have_colr) {
            ji->have_colr = true;
            ji->colr_enum = b[0] == 1 ? (int)((uint32_t)b[3] << 24 | (uint32_t)b[4] << 16 | (uint32_t)b[5] << 8 | b[6]) : 0;
        } else if (!memcmp(type, "cdef", 4) && bn >= 2) {
            int nn = b[0] << 8 | b[1];
            for (int i = 0; i < nn && i < 16 && 2 + i * 6 + 6 <= (int)bn; i++) {
                const uint8_t* q = b + 2 + i * 6;
                ji->cdef[i][0] = q[0] << 8 | q[1];
                ji->cdef[i][1] = q[2] << 8 | q[3];
                ji->cdef[i][2] = q[4] << 8 | q[5];
                ji->ncdef = i + 1;
            }
        } else if (!memcmp(type, "pclr", 4) && bn >= 3 && !ji->pclr) {
            int ne = b[0] << 8 | b[1], npc = b[2];
            if (npc > 16 || ne > 1024 || 3 + npc > (int)bn) return false;
            ji->pclr = calloc((size_t)ne * npc + 1, sizeof(int32_t));
            if (!ji->pclr) return false;
            size_t q = 3 + (size_t)npc;
            for (int c = 0; c < npc; c++) ji->pclr_bits[c] = (b[3 + c] & 0x7f) + 1;
            for (int e = 0; e < ne; e++)
                for (int c = 0; c < npc; c++) {
                    int nb = (ji->pclr_bits[c] + 7) / 8;
                    int32_t v = 0;
                    for (int k = 0; k < nb && q < bn; k++) v = v << 8 | b[q++];
                    ji->pclr[e * npc + c] = v;
                }
            ji->pclr_ne = ne, ji->pclr_npc = npc;
        } else if (!memcmp(type, "cmap", 4)) {
            for (int i = 0; i < 16 && (size_t)i * 4 + 4 <= bn; i++) {
                const uint8_t* q = b + i * 4;
                ji->cmap[i][0] = q[0] << 8 | q[1];
                ji->cmap[i][1] = q[2];
                ji->cmap[i][2] = q[3];
                ji->ncmap = i + 1;
            }
        }
        p += (size_t)len;
    }
    return true;
}

bool image_decode_jp2(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    Jp2Info ji;
    memset(&ji, 0, sizeof ji);
    const uint8_t* cs = NULL;
    size_t csn = 0;
    if (n >= 12 && !memcmp(d + 4, "jP  ", 4)) {
        if (!parse_boxes(d, n, &ji, &cs, &csn, 0) || !cs) {
            free(ji.pclr);
            imgr_err(err, cap, N_("Arquivo JPEG 2000 danificado."));
            return false;
        }
    } else cs = d, csn = n;
    Dec D;
    memset(&D, 0, sizeof D);
    D.err = err, D.cap = cap;
    Rd r = { cs, csn, 0, false };
    bool ok = false;
    float** planes = NULL;
    if (r16(&r) != 0xFF4F || r16(&r) != 0xFF51) goto done;
    {
        int lsiz = r16(&r);
        size_t end = r.p + (size_t)lsiz - 2;
        r16(&r); // Rsiz
        D.x1 = (int)r32(&r), D.y1 = (int)r32(&r), D.x0 = (int)r32(&r), D.y0 = (int)r32(&r);
        D.tw = (int)r32(&r), D.th = (int)r32(&r), D.tx0 = (int)r32(&r), D.ty0 = (int)r32(&r);
        D.nc = r16(&r);
        if (r.bad || D.x1 <= D.x0 || D.y1 <= D.y0 || D.tw <= 0 || D.th <= 0 || D.nc < 1 || D.nc > 16384 || D.tx0 > D.x0 ||
            D.ty0 > D.y0 || (int64_t)D.x1 - D.x0 > 65536 || (int64_t)D.y1 - D.y0 > 65536)
            goto done;
        D.comp = calloc((size_t)D.nc, sizeof(Comp));
        if (!D.comp) goto done;
        for (int c = 0; c < D.nc; c++) {
            int s = r8(&r);
            D.comp[c].prec = (s & 0x7f) + 1;
            D.comp[c].sgnd = s >> 7;
            D.comp[c].dx = r8(&r);
            D.comp[c].dy = r8(&r);
            if (D.comp[c].dx < 1 || D.comp[c].dy < 1 || D.comp[c].prec > 31) goto done;
        }
        r.p = end;
        D.ntx = (int)cdiv((int64_t)D.x1 - D.tx0, D.tw);
        D.nty = (int)cdiv((int64_t)D.y1 - D.ty0, D.th);
        if (D.ntx <= 0 || D.nty <= 0 || (int64_t)D.ntx * D.nty > 65535) goto done;
    }
    if (!tcp_alloc(&D.main, D.nc)) goto done;
    D.main.layers = 1;
    // the main header
    for (;;) {
        if (r.p + 4 > r.n) goto done;
        int m = r16(&r);
        if (m == 0xFF90) {
            r.p -= 2;
            break;
        }
        int l = r16(&r);
        if (l < 2 || r.p + (size_t)l - 2 > r.n) goto done;
        size_t end = r.p + (size_t)l - 2;
        Rd seg = { r.d, end, r.p, false };
        if (!header_marker(&D, &D.main, m, &seg, end)) goto done;
        r.p = end;
    }
    if (!D.main.cod_set || !D.main.qcd_set) goto done;
    int nt = D.ntx * D.nty;
    D.tile = calloc((size_t)nt, sizeof(Tcp));
    if (!D.tile) goto done;
    // the tile-parts
    while (r.p + 12 <= r.n) {
        size_t sot = r.p;
        int m = r16(&r);
        if (m == 0xFFD9) break;
        if (m != 0xFF90) break;
        r16(&r);
        int ti = r16(&r);
        uint32_t psot = r32(&r);
        r8(&r), r8(&r);
        size_t tend = psot ? sot + psot : r.n;
        if (tend > r.n) tend = r.n;
        if (ti >= nt) {
            r.p = tend;
            continue;
        }
        Tcp* t = &D.tile[ti];
        if (!t->used) {
            t->used = true;
            if (!tcp_alloc(t, D.nc)) goto done;
            memcpy(t->tccp, D.main.tccp, sizeof(TccP) * (size_t)D.nc);
            t->prg = D.main.prg, t->layers = D.main.layers, t->mct = D.main.mct, t->scod = D.main.scod;
            t->npoc = D.main.npoc;
            memcpy(t->poc, D.main.poc, sizeof t->poc);
        }
        for (;;) {
            if (r.p + 2 > tend) goto done;
            int mk = r16(&r);
            if (mk == 0xFF93) break;
            int l = r16(&r);
            if (l < 2 || r.p + (size_t)l - 2 > tend) goto done;
            size_t end = r.p + (size_t)l - 2;
            Rd seg = { r.d, end, r.p, false };
            if (!header_marker(&D, t, mk, &seg, end)) goto done;
            r.p = end;
        }
        size_t body = tend - r.p;
        if (t->n + body > t->cap) {
            size_t ncap = (t->n + body) * 2 + 64;
            uint8_t* nd = realloc(t->data, ncap);
            if (!nd) goto done;
            t->data = nd, t->cap = ncap;
        }
        memcpy(t->data + t->n, r.d + r.p, body);
        t->n += body;
        r.p = tend;
    }
    // every component of the whole image
    int W = D.x1 - D.x0, H = D.y1 - D.y0;
    planes = calloc((size_t)D.nc, sizeof(float*));
    if (!planes) goto done;
    int* cw = calloc((size_t)D.nc * 2, sizeof(int));
    if (!cw) goto done;
    for (int c = 0; c < D.nc; c++) {
        int pw = (int)(cdiv(D.x1, D.comp[c].dx) - cdiv(D.x0, D.comp[c].dx)), ph = (int)(cdiv(D.y1, D.comp[c].dy) - cdiv(D.y0, D.comp[c].dy));
        cw[c * 2] = pw, cw[c * 2 + 1] = ph;
        planes[c] = calloc((size_t)pw * ph + 1, sizeof(float));
        if (!planes[c]) {
            free(cw);
            goto done;
        }
    }
    for (int ti = 0; ti < nt; ti++) {
        Tcp* t = &D.tile[ti];
        if (!t->used) continue;
        Tile T;
        memset(&T, 0, sizeof T);
        if (!tile_build(&D, t, ti, &T)) {
            tile_free(&T, D.nc);
            free(cw);
            goto done;
        }
        decode_packets(&D, t, &T);
        // tier-1, in parallel
        int nj = 0;
        for (int c = 0; c < D.nc; c++)
            for (int rr = 0; rr < T.tc[c].numres; rr++) {
                Res* R = &T.tc[c].res[rr];
                for (int pi = 0; pi < R->pw * R->ph; pi++)
                    for (int b = 0; b < R->nb; b++) nj += R->prec[pi].b[b].cw * R->prec[pi].b[b].ch;
            }
        T1Job* jobs = malloc(sizeof(T1Job) * (size_t)(nj + 1));
        if (!jobs) {
            tile_free(&T, D.nc);
            free(cw);
            goto done;
        }
        int k = 0;
        for (int c = 0; c < D.nc; c++)
            for (int rr = 0; rr < T.tc[c].numres; rr++) {
                Res* R = &T.tc[c].res[rr];
                for (int pi = 0; pi < R->pw * R->ph; pi++)
                    for (int b = 0; b < R->nb; b++) {
                        PrecBand* pb = &R->prec[pi].b[b];
                        for (int q = 0; q < pb->cw * pb->ch; q++)
                            if (pb->cb[q].nseg)
                                jobs[k++] = (T1Job){ &pb->cb[q], &R->band[b], T.tc[c].p->cbsty, T.tc[c].p->roishift,
                                                     T.tc[c].p->rev == 1 };
                    }
            }
        tl_parallel_for(k, t1_decode, jobs);
        free(jobs);
        float** rec = calloc((size_t)D.nc, sizeof(float*));
        bool fail = !rec;
        for (int c = 0; c < D.nc && !fail; c++) {
            rec[c] = tc_reconstruct(&T.tc[c]);
            if (!rec[c]) fail = true;
        }
        if (!fail && t->mct && D.nc >= 3) {
            TComp *a = &T.tc[0], *b1 = &T.tc[1], *b2 = &T.tc[2];
            bool same = a->x0 == b1->x0 && a->x0 == b2->x0 && a->x1 == b1->x1 && a->x1 == b2->x1 && a->y0 == b1->y0 &&
                        a->y0 == b2->y0 && a->y1 == b1->y1 && a->y1 == b2->y1;
            if (same) {
                size_t cnt = (size_t)(a->x1 - a->x0) * (a->y1 - a->y0);
                if (a->p->rev == 1)
                    for (size_t i = 0; i < cnt; i++) {
                        int y0 = (int)rec[0][i], y1 = (int)rec[1][i], y2 = (int)rec[2][i];
                        int g = y0 - ((y2 + y1) >> 2);
                        rec[0][i] = (float)(y2 + g), rec[1][i] = (float)g, rec[2][i] = (float)(y1 + g);
                    }
                else
                    for (size_t i = 0; i < cnt; i++) {
                        float y0 = rec[0][i], y1 = rec[1][i], y2 = rec[2][i];
                        rec[0][i] = y0 + 1.402f * y2;
                        rec[1][i] = y0 - 0.34413f * y1 - 0.71414f * y2;
                        rec[2][i] = y0 + 1.772f * y1;
                    }
            }
        }
        for (int c = 0; c < D.nc && !fail; c++) {
            TComp* tc = &T.tc[c];
            int ox = (int)cdiv(D.x0, D.comp[c].dx), oy = (int)cdiv(D.y0, D.comp[c].dy), tw = tc->x1 - tc->x0;
            float shift = (float)(1 << (D.comp[c].prec - 1)); // signed samples are shown around the middle
            for (int y = tc->y0; y < tc->y1; y++)
                for (int x = tc->x0; x < tc->x1; x++) {
                    float v = rec[c][(size_t)(y - tc->y0) * tw + (x - tc->x0)];
                    if (tc->p->rev != 1) v = (float)lrintf(v);
                    planes[c][(size_t)(y - oy) * cw[c * 2] + (x - ox)] = v + shift;
                }
        }
        if (rec)
            for (int c = 0; c < D.nc; c++) free(rec[c]);
        free(rec);
        tile_free(&T, D.nc);
        if (fail) {
            free(cw);
            goto done;
        }
    }
    // the channels: palette, cdef, color space
    {
        int nch = D.nc;
        float* chan[16] = { 0 };
        int chprec[16], chsg[16], chdx[16], chdy[16], chw[16];
        bool owned[16] = { 0 };
        if (ji.pclr && ji.ncmap) {
            nch = ji.ncmap;
            for (int i = 0; i < nch; i++) {
                int c = ji.cmap[i][0];
                if (c >= D.nc) {
                    free(cw);
                    goto done;
                }
                chdx[i] = D.comp[c].dx, chdy[i] = D.comp[c].dy, chw[i] = cw[c * 2];
                if (ji.cmap[i][1] == 1) {
                    int col = ji.cmap[i][2] < ji.pclr_npc ? ji.cmap[i][2] : 0;
                    size_t cnt = (size_t)cw[c * 2] * cw[c * 2 + 1];
                    chan[i] = malloc(sizeof(float) * (cnt + 1));
                    if (!chan[i]) continue;
                    owned[i] = true;
                    for (size_t q = 0; q < cnt; q++) {
                        int idx = (int)planes[c][q];
                        idx = idx < 0 ? 0 : idx >= ji.pclr_ne ? ji.pclr_ne - 1 : idx;
                        chan[i][q] = (float)ji.pclr[idx * ji.pclr_npc + col];
                    }
                    chprec[i] = ji.pclr_bits[col], chsg[i] = 0;
                } else {
                    chan[i] = planes[c];
                    chprec[i] = D.comp[c].prec, chsg[i] = 0;
                }
            }
        } else {
            if (nch > 16) nch = 16;
            for (int i = 0; i < nch; i++)
                chan[i] = planes[i], chprec[i] = D.comp[i].prec, chsg[i] = 0, chdx[i] = D.comp[i].dx, chdy[i] = D.comp[i].dy,
                chw[i] = cw[i * 2];
        }
        (void)chsg;
        // channel roles: 0..2 color, 3 alpha
        int role[16];
        bool premul = false;
        for (int i = 0; i < 16; i++) role[i] = -1;
        if (ji.ncdef) {
            for (int i = 0; i < ji.ncdef; i++) {
                int cn = ji.cdef[i][0], typ = ji.cdef[i][1], asoc = ji.cdef[i][2];
                if (cn >= nch) continue;
                if (typ == 0 && asoc >= 1 && asoc <= 3) role[cn] = asoc - 1;
                else if (typ == 1 || typ == 2) role[cn] = 3, premul |= typ == 2;
            }
        } else {
            if (nch <= 2) {
                role[0] = 0;
                if (nch == 2) role[1] = 3;
            } else
                for (int i = 0; i < nch && i < 4; i++) role[i] = i;
        }
        int src[4] = { -1, -1, -1, -1 };
        for (int i = 0; i < nch; i++)
            if (role[i] >= 0 && src[role[i]] < 0) src[role[i]] = i;
        bool grey = src[1] < 0 || src[2] < 0;
        if (src[0] < 0) {
            free(cw);
            goto done;
        }
        bool sycc = ji.colr_enum == 18 && !grey; // also after the MCT (what Blender writes for YCC)
        if (!imgr_alloc8(out, W, H, err, cap)) {
            for (int i = 0; i < 16; i++)
                if (owned[i]) free(chan[i]);
            free(cw);
            goto done;
        }
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                float v[4] = { 0, 0, 0, 255 };
                for (int k = 0; k < 4; k++) {
                    int i = src[k];
                    if (i < 0) continue;
                    int sx = (int)(fdiv((int64_t)D.x0 + x, chdx[i]) - cdiv(D.x0, chdx[i]));
                    int sy = (int)(fdiv((int64_t)D.y0 + y, chdy[i]) - cdiv(D.y0, chdy[i]));
                    if (sx < 0) sx = 0;
                    if (sy < 0) sy = 0;
                    float s = chan[i][(size_t)sy * chw[i] + sx];
                    float mx = (float)((1u << chprec[i]) - 1);
                    s = s < 0 ? 0 : s > mx ? mx : s;
                    v[k] = chprec[i] == 8 ? s : s * 255.0f / mx;
                }
                if (grey) v[1] = v[2] = v[0];
                else if (sycc) { // OpenJPEG's sycc_to_rgb (truncating)
                    int Y = (int)v[0], cb = (int)v[1] - 128, cr = (int)v[2] - 128;
                    v[0] = (float)(Y + (int)(1.402 * (float)cr));
                    v[1] = (float)(Y - (int)(0.344 * (float)cb + 0.714 * (float)cr));
                    v[2] = (float)(Y + (int)(1.772 * (float)cb));
                }
                if (premul && v[3] > 0)
                    for (int k = 0; k < 3; k++) v[k] = v[k] * 255.0f / v[3];
                uint8_t* o = out->rgba8 + ((size_t)y * W + x) * 4;
                for (int k = 0; k < 4; k++) {
                    float q = v[k] + 0.5f;
                    o[k] = (uint8_t)(q < 0 ? 0 : q > 255 ? 255 : (int)q);
                }
            }
        for (int i = 0; i < 16; i++)
            if (owned[i]) free(chan[i]);
        ok = true;
    }
    free(cw);
done:
    if (planes)
        for (int c = 0; c < D.nc; c++) free(planes[c]);
    free(planes);
    if (D.tile)
        for (int i = 0; i < D.ntx * D.nty; i++) tcp_free(&D.tile[i]);
    free(D.tile);
    tcp_free(&D.main);
    free(D.comp);
    free(ji.pclr);
    if (!ok && err && cap && !err[0]) imgr_err(err, cap, N_("Arquivo JPEG 2000 danificado."));
    return ok;
}
