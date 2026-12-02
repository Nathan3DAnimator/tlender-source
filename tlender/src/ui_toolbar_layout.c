#include "ui_toolbar_layout.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

TbMetrics tb_metrics(float s) {
    TbMetrics m;
    m.button = 30.0f * s;
    m.gap = 2.0f * s;
    m.group_gap = 5.0f * s;
    m.pad = 4.0f * s;
    m.shelf_gap = 5.0f * s;
    return m;
}

void tb_layout_begin(TbLayout* L, TbMetrics m, int columns) {
    L->m = m;
    L->columns = columns < 1 ? 1 : columns;
    L->col = 0;
    L->y = 0.0f;
    L->bottom = 0.0f;
    L->any = false;
    L->group_pending = false;
    L->dividers = 0;
}

bool tb_layout_item(TbLayout* L, float* x, float* y, float* divider_y) {
    bool divider = false;
    if (L->group_pending && L->any) { // a new row after the divider
        float line = L->bottom + L->m.group_gap;
        if (divider_y) *divider_y = line;
        L->y = line + L->m.group_gap;
        L->col = 0;
        L->dividers++;
        divider = true;
    } else if (L->any && L->col == 0) { // the row filled: the next one
        L->y = L->bottom + L->m.gap;
    }
    L->group_pending = false;
    *x = (float)L->col * (L->m.button + L->m.gap);
    *y = L->y;
    L->bottom = L->y + L->m.button;
    L->any = true;
    L->col = (L->col + 1) % L->columns;
    return divider;
}

void tb_layout_group(TbLayout* L) {
    if (L->any) L->group_pending = true;
}

void tb_layout_size(const TbLayout* L, float* w, float* h) {
    float cols = (float)L->columns;
    *w = cols * L->m.button + (cols - 1.0f) * L->m.gap;
    *h = L->any ? L->bottom : 0.0f;
}

float tb_view_height(const TbMetrics* m, float content_h, float avail_h) {
    if (content_h <= avail_h) return content_h;
    float min_h = m->button < content_h ? m->button : content_h;
    return avail_h > min_h ? avail_h : min_h;
}

float tb_scroll_clamp(float scroll, float content_h, float view_h) {
    float max = content_h - view_h;
    if (max < 0.0f) max = 0.0f;
    return scroll < 0.0f ? 0.0f : scroll > max ? max : scroll;
}

float tb_next_shelf_x(const TbMetrics* m, float x, float w) { return x + w + m->shelf_gap; }

SbMetrics sb_metrics(float s) {
    SbMetrics m;
    m.handle_w = 16.0f * s;
    m.handle_h = 40.0f * s;
    m.handle_top = 10.0f * s;
    m.tabs_w = 22.0f * s;
    m.min_w = 200.0f * s;
    m.default_w = 300.0f * s;
    m.edge = 6.0f * s;
    m.drag_open = 24.0f * s;
    return m;
}

float sb_clamp_width(const SbMetrics* m, float w, float region_w) {
    float max = region_w * 0.7f - m->tabs_w;
    if (max < m->min_w) max = m->min_w;
    return w < m->min_w ? m->min_w : w > max ? max : w;
}

float sb_drag_open_width(const SbMetrics* m, float x0, float x, float region_w) {
    float d = x0 - x;
    if (d < m->drag_open) return 0.0f;
    return sb_clamp_width(m, d - m->tabs_w, region_w);
}

float sb_panel_width(const SbMetrics* m, bool open, float content_w, float region_w) {
    return open ? sb_clamp_width(m, content_w, region_w) + m->tabs_w : 0.0f;
}

void sb_tab_rects(const SbMetrics* m, const float* label_w, int n, float top, float* y0, float* y1) {
    float y = top;
    for (int i = 0; i < n; i++) {
        float h = label_w[i] + m->tabs_w; // the label plus a margin at each end
        y0[i] = y;
        y1[i] = y + h;
        y = y1[i] + 2.0f * (m->tabs_w / 22.0f);
    }
}

// --- Categories in columns -------------------------------------------------------------------------------------------

float tb_grip_height(const TbMetrics* m) { return m->button * 0.27f; }

float tb_group_height(const TbMetrics* m, int inner, int count) {
    if (count <= 0) return 0.0f;
    if (inner < 1) inner = 1;
    int rows = (count + inner - 1) / inner;
    return tb_grip_height(m) + (float)rows * m->button + (float)(rows - 1) * m->gap;
}

static float column_height(const TbMetrics* m, int inner, const int* counts, const int* gs, int len) {
    float h = 0.0f;
    for (int i = 0; i < len; i++) h += tb_group_height(m, inner, counts[gs[i]]) + (i ? m->group_gap : 0.0f);
    return h;
}

void tb_columns_default(const TbMetrics* m, int inner, const int* counts, int n, int want, TbColumns* out) {
    memset(out, 0, sizeof *out);
    int gs[TB_GROUPS_MAX], k = 0;
    for (int i = 0; i < n && k < TB_GROUPS_MAX; i++)
        if (counts[i] > 0) gs[k++] = i;
    if (k == 0) return;
    if (want < 1) want = 1;
    if (want > TB_COLS_MAX) want = TB_COLS_MAX;
    if (want > k) want = k;
    // the contiguous split with the lowest tallest column (k <= 32, want <= 6: a small table)
    float best[TB_COLS_MAX + 1][TB_GROUPS_MAX + 1];
    int cut[TB_COLS_MAX + 1][TB_GROUPS_MAX + 1];
    for (int c = 0; c <= want; c++)
        for (int i = 0; i <= k; i++) best[c][i] = 1e30f, cut[c][i] = 0;
    best[0][0] = 0.0f;
    for (int c = 1; c <= want; c++)
        for (int i = 1; i <= k; i++)
            for (int j = c - 1; j < i; j++) {
                if (best[c - 1][j] >= 1e29f) continue;
                float h = column_height(m, inner, counts, gs + j, i - j), v = best[c - 1][j] > h ? best[c - 1][j] : h;
                if (v < best[c][i] - 0.01f) best[c][i] = v, cut[c][i] = j;
            }
    int ends[TB_COLS_MAX + 1];
    ends[want] = k;
    for (int c = want; c > 0; c--) ends[c - 1] = cut[c][ends[c]];
    out->ncols = want;
    for (int c = 0; c < want; c++)
        for (int i = ends[c]; i < ends[c + 1]; i++) out->g[c][out->len[c]++] = gs[i];
}

bool tb_columns_find(const TbColumns* c, int g, int* col, int* pos) {
    for (int a = 0; a < c->ncols; a++)
        for (int b = 0; b < c->len[a]; b++)
            if (c->g[a][b] == g) {
                if (col) *col = a;
                if (pos) *pos = b;
                return true;
            }
    return false;
}

static void drop_empty_columns(TbColumns* c) {
    int k = 0;
    for (int a = 0; a < c->ncols; a++) {
        if (c->len[a] == 0) continue;
        if (k != a) {
            c->len[k] = c->len[a];
            memcpy(c->g[k], c->g[a], sizeof c->g[0]);
        }
        k++;
    }
    for (int a = k; a < c->ncols; a++) c->len[a] = 0;
    c->ncols = k;
}

bool tb_columns_from_text(const char* text, const TbMetrics* m, int inner, const char keys[][48], const int* counts, int n,
                          TbColumns* out) {
    if (!text || !text[0] || text[0] == '#') {
        int want = text && text[0] == '#' ? atoi(text + 1) : TB_COLUMNS_DEFAULT;
        tb_columns_default(m, inner, counts, n, want, out);
        return false;
    }
    if (n > TB_GROUPS_MAX) n = TB_GROUPS_MAX;
    memset(out, 0, sizeof *out);
    bool placed[TB_GROUPS_MAX] = { 0 };
    int col = 0;
    out->ncols = 1;
    for (const char* s = text; *s;) {
        size_t len = strcspn(s, ",;");
        for (int i = 0; i < n; i++)
            if (!placed[i] && counts[i] > 0 && strlen(keys[i]) == len && strncmp(keys[i], s, len) == 0) {
                out->g[col][out->len[col]++] = i;
                placed[i] = true;
                break;
            }
        s += len;
        if (*s == ';' && out->ncols < TB_COLS_MAX) col = out->ncols++;
        if (*s) s++;
    }
    // the groups the text does not list: right after the group before them in call order
    for (int i = 0; i < n; i++) {
        if (placed[i] || counts[i] <= 0) continue;
        int prev = -1;
        for (int j = i - 1; j >= 0 && prev < 0; j--)
            if (placed[j]) prev = j;
        int c = 0, p = 0;
        if (prev >= 0 && tb_columns_find(out, prev, &c, &p)) p++;
        else c = p = 0;
        memmove(&out->g[c][p + 1], &out->g[c][p], sizeof(int) * (size_t)(out->len[c] - p));
        out->g[c][p] = i;
        out->len[c]++;
        placed[i] = true;
    }
    drop_empty_columns(out);
    return true;
}

void tb_columns_to_text(const TbColumns* c, const char keys[][48], char* out, int cap) {
    int len = 0;
    out[0] = '\0';
    for (int a = 0; a < c->ncols; a++)
        for (int b = 0; b < c->len[a] && len < cap; b++)
            len += snprintf(out + len, (size_t)(cap - len), "%s%s", a == 0 && b == 0 ? "" : b == 0 ? ";" : ",", keys[c->g[a][b]]);
}

bool tb_columns_move(TbColumns* c, int g, int col, int pos, bool new_col) {
    int from = -1, at = -1;
    if (!tb_columns_find(c, g, &from, &at)) return false;
    if (new_col) {
        if (col < 0) col = 0;
        if (col > c->ncols) col = c->ncols;
        if (c->len[from] == 1 && (col == from || col == from + 1)) return false; // alone already: the same place
        if (c->ncols >= TB_COLS_MAX) return false;
    } else {
        if (col < 0 || col >= c->ncols) return false;
        if (pos < 0) pos = 0;
        if (pos > c->len[col]) pos = c->len[col];
        if (col == from && (pos == at || pos == at + 1)) return false;
    }
    // take it out, then put it in (the columns keep their indices until the empty ones are dropped)
    memmove(&c->g[from][at], &c->g[from][at + 1], sizeof(int) * (size_t)(c->len[from] - at - 1));
    c->len[from]--;
    if (new_col) {
        memmove(&c->g[col + 1], &c->g[col], sizeof c->g[0] * (size_t)(c->ncols - col));
        memmove(&c->len[col + 1], &c->len[col], sizeof(int) * (size_t)(c->ncols - col));
        c->ncols++;
        c->len[col] = 1;
        c->g[col][0] = g;
    } else {
        if (col == from && pos > at) pos--;
        memmove(&c->g[col][pos + 1], &c->g[col][pos], sizeof(int) * (size_t)(c->len[col] - pos));
        c->g[col][pos] = g;
        c->len[col]++;
    }
    drop_empty_columns(c);
    return true;
}

float tb_column_width(const TbMetrics* m, int inner) {
    if (inner < 1) inner = 1;
    return (float)inner * m->button + (float)(inner - 1) * m->gap;
}

float tb_column_gap(const TbMetrics* m) { return m->group_gap; }

void tb_columns_place(const TbMetrics* m, int inner, const int* counts, const TbColumns* c, float* gx, float* gy, float* gh,
                      float* w, float* h) {
    float cw = tb_column_width(m, inner), cg = tb_column_gap(m), maxh = 0.0f;
    for (int a = 0; a < c->ncols; a++) {
        float y = 0.0f, x = (float)a * (cw + cg);
        for (int b = 0; b < c->len[a]; b++) {
            int g = c->g[a][b];
            float hh = tb_group_height(m, inner, counts[g]);
            gx[g] = x;
            gy[g] = y;
            gh[g] = hh;
            y += hh + m->group_gap;
        }
        float colh = y > 0.0f ? y - m->group_gap : 0.0f;
        if (colh > maxh) maxh = colh;
    }
    *w = c->ncols > 0 ? (float)c->ncols * cw + (float)(c->ncols - 1) * cg : 0.0f;
    *h = maxh;
}

void tb_columns_drop(const TbMetrics* m, int inner, const int* counts, const TbColumns* c, float x, float y, int* col, int* pos,
                     bool* new_col) {
    float cw = tb_column_width(m, inner), cg = tb_column_gap(m), side = cw * 0.22f;
    *new_col = false;
    *col = 0;
    *pos = 0;
    if (c->ncols == 0) {
        *new_col = true;
        return;
    }
    float right = (float)c->ncols * (cw + cg) - cg;
    if (x < side) { // left of (or at the left side of) the first column
        *new_col = true;
        return;
    }
    if (x > right - side) { // past the last one
        *new_col = true;
        *col = c->ncols;
        return;
    }
    for (int a = 1; a < c->ncols; a++) { // between two columns
        float mid = (float)a * (cw + cg) - cg * 0.5f;
        if (fabsf(x - mid) < side + cg * 0.5f) {
            *new_col = true;
            *col = a;
            return;
        }
    }
    int a = (int)(x / (cw + cg));
    if (a < 0) a = 0;
    if (a >= c->ncols) a = c->ncols - 1;
    *col = a;
    // before the first group whose middle is below the mouse
    float gy = 0.0f;
    int p = 0;
    for (; p < c->len[a]; p++) {
        float hh = tb_group_height(m, inner, counts[c->g[a][p]]);
        if (y < gy + hh * 0.5f) break;
        gy += hh + m->group_gap;
    }
    *pos = p;
}
