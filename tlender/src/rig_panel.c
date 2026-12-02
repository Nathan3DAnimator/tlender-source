// The rig panel's layout of bone collections (rig_panel.h).
//
// Every edit works on the reading order: the shown collections as a list of rows, changed, then written back by
// apply_rows (rows renumbered 1, 2...; the shown collections permuted into their slots so the order inside a row,
// which is the collection order, is the reading order). Hidden collections keep their slots.
#include "rig_panel.h"

#include <stdio.h>
#include <string.h>

#include "autorig.h"

int rig_panel_layout(const Armature* a, RigPanelLayout* out) {
    memset(out, 0, sizeof *out);
    int n = 0;
    for (int i = 0; i < a->collection_count; i++)
        if (a->collections[i].panel_show) out->items[n++] = i;
    for (int i = 1; i < n; i++) { // by row, stable (collection order inside a row)
        int v = out->items[i], j = i - 1;
        while (j >= 0 && a->collections[out->items[j]].panel_row > a->collections[v].panel_row) {
            out->items[j + 1] = out->items[j];
            j--;
        }
        out->items[j + 1] = v;
    }
    out->count = n;
    for (int k = 0; k < n; k++)
        if (k == 0 || a->collections[out->items[k]].panel_row != a->collections[out->items[k - 1]].panel_row)
            out->row_start[out->rows++] = k;
    out->row_start[out->rows] = n;
    return n;
}

// newc[i] = old[perm[i]]; the bones' bit perm[i] becomes bit i.
static void permute(Armature* a, const int* perm) {
    int n = a->collection_count;
    BoneCollection old[TL_MAX_BONE_COLLECTIONS];
    memcpy(old, a->collections, sizeof old);
    int where[TL_MAX_BONE_COLLECTIONS];
    for (int i = 0; i < n; i++) {
        a->collections[i] = old[perm[i]];
        where[perm[i]] = i;
    }
    for (int b = 0; b < a->bone_count; b++) {
        uint32_t m = a->bones[b].collections, bits = m & ~((n < 32 ? (1u << n) : 0u) - 1u);
        for (int i = 0; i < n; i++)
            if (m & (1u << i)) bits |= 1u << where[i];
        a->bones[b].collections = bits;
    }
    if (a->collection_active >= 0 && a->collection_active < n) a->collection_active = where[a->collection_active];
}

// items in reading order, row[k] the row of item k (non-decreasing, any numbers): rows become 1.. and the slots follow.
static void apply_rows(Armature* a, const int* items, const int* row, int count) {
    int slots[TL_MAX_BONE_COLLECTIONS], ns = 0;
    for (int i = 0; i < a->collection_count; i++)
        if (a->collections[i].panel_show) slots[ns++] = i;
    if (ns != count) return;
    int newrow[TL_MAX_BONE_COLLECTIONS], r = 0;
    for (int k = 0; k < count; k++) {
        if (k == 0 || row[k] != row[k - 1]) r++;
        newrow[k] = r;
    }
    int perm[TL_MAX_BONE_COLLECTIONS];
    for (int i = 0; i < a->collection_count; i++) perm[i] = i;
    for (int k = 0; k < count; k++) perm[slots[k]] = items[k];
    for (int k = 0; k < count; k++) a->collections[items[k]].panel_row = (int16_t)newrow[k];
    permute(a, perm);
}

static void layout_rows(const RigPanelLayout* L, int* row) {
    for (int r = 0; r < L->rows; r++)
        for (int k = L->row_start[r]; k < L->row_start[r + 1]; k++) row[k] = r;
}

void rig_panel_normalize(Armature* a) {
    RigPanelLayout L;
    int row[TL_MAX_BONE_COLLECTIONS];
    rig_panel_layout(a, &L);
    layout_rows(&L, row);
    apply_rows(a, L.items, row, L.count);
}

bool rig_panel_find(const Armature* a, int coll, int* row, int* pos) {
    RigPanelLayout L;
    rig_panel_layout(a, &L);
    for (int r = 0; r < L.rows; r++)
        for (int k = L.row_start[r]; k < L.row_start[r + 1]; k++)
            if (L.items[k] == coll) {
                if (row) *row = r;
                if (pos) *pos = k - L.row_start[r];
                return true;
            }
    return false;
}

static int item_of(const RigPanelLayout* L, int coll) {
    for (int k = 0; k < L->count; k++)
        if (L->items[k] == coll) return k;
    return -1;
}

bool rig_panel_move(Armature* a, int coll, int dir) {
    RigPanelLayout L;
    int row[TL_MAX_BONE_COLLECTIONS];
    rig_panel_layout(a, &L);
    layout_rows(&L, row);
    int k = item_of(&L, coll), j = k + (dir < 0 ? -1 : 1);
    if (k < 0 || j < 0 || j >= L.count) return false;
    int t = L.items[k]; // the rows stay where they are: the two items trade places
    L.items[k] = L.items[j];
    L.items[j] = t;
    apply_rows(a, L.items, row, L.count);
    return true;
}

bool rig_panel_move_row(Armature* a, int coll, int dir) {
    RigPanelLayout L;
    rig_panel_layout(a, &L);
    int k = item_of(&L, coll);
    if (k < 0) return false;
    int r = 0;
    while (r + 1 < L.rows && L.row_start[r + 1] <= k) r++;
    int o = r + (dir < 0 ? -1 : 1);
    if (o < 0 || o >= L.rows) return false;
    int lo = r < o ? r : o, hi = r < o ? o : r; // rows lo and hi trade places
    int items[TL_MAX_BONE_COLLECTIONS], row[TL_MAX_BONE_COLLECTIONS], n = 0;
    for (int q = 0; q < L.rows; q++) {
        int src = q == lo ? hi : q == hi ? lo : q;
        for (int i = L.row_start[src]; i < L.row_start[src + 1]; i++) {
            items[n] = L.items[i];
            row[n++] = q;
        }
    }
    apply_rows(a, items, row, n);
    return true;
}

bool rig_panel_is_beside(const Armature* a, int coll) {
    int pos = 0;
    return rig_panel_find(a, coll, NULL, &pos) && pos > 0;
}

bool rig_panel_set_beside(Armature* a, int coll, bool beside) {
    RigPanelLayout L;
    int row[TL_MAX_BONE_COLLECTIONS];
    rig_panel_layout(a, &L);
    layout_rows(&L, row);
    int k = item_of(&L, coll);
    if (k < 0) return false;
    bool first = k == 0 || row[k - 1] != row[k];
    if (beside) {
        if (!first || k == 0) return false; // already beside one, or nothing before it
        row[k] = row[k - 1];                // it joins the end of the previous row; the rest of its row stays
    } else {
        if (first) return false;
        // a new row from k to the end of its old row: every row doubled, the split part one above
        int r = row[k];
        for (int i = 0; i < L.count; i++) row[i] = row[i] * 2 + (row[i] == r && i >= k ? 1 : 0);
    }
    apply_rows(a, L.items, row, L.count);
    return true;
}

void rig_panel_set_shown(Armature* a, int coll, bool show) {
    if (coll < 0 || coll >= a->collection_count) return;
    BoneCollection* c = &a->collections[coll];
    if (c->panel_show == show) return;
    if (show) {
        int row = 0;
        for (int i = 0; i < a->collection_count; i++)
            if (a->collections[i].panel_show && a->collections[i].panel_row > row) row = a->collections[i].panel_row;
        c->panel_row = (int16_t)(row + 1);
    }
    c->panel_show = show;
    if (show) { // last in reading order: move it to the end of the shown slots
        int last = -1;
        for (int i = 0; i < a->collection_count; i++)
            if (a->collections[i].panel_show && i != coll) last = i;
        if (last > coll) armature_collection_move_to(a, coll, last);
    }
    rig_panel_normalize(a);
}

void armature_collection_swap(Armature* a, int i, int j) {
    if (i == j || i < 0 || j < 0 || i >= a->collection_count || j >= a->collection_count) return;
    int perm[TL_MAX_BONE_COLLECTIONS];
    for (int k = 0; k < a->collection_count; k++) perm[k] = k;
    perm[i] = j;
    perm[j] = i;
    permute(a, perm);
}

void armature_collection_move_to(Armature* a, int from, int to) {
    int n = a->collection_count;
    if (from == to || from < 0 || to < 0 || from >= n || to >= n) return;
    int perm[TL_MAX_BONE_COLLECTIONS], k = 0;
    for (int i = 0; i < n; i++) { // the order without `from`, with it inserted at `to`
        if (i == from) continue;
        if (k == to) perm[k++] = from;
        perm[k++] = i;
    }
    if (k == to) perm[k++] = from;
    permute(a, perm);
}

bool armature_collection_rename(Armature* a, int coll, const char* name) {
    if (coll < 0 || coll >= a->collection_count || !name) return false;
    while (*name == ' ') name++;
    if (!name[0]) return false;
    char base[TL_BONE_NAME_LEN], out[TL_BONE_NAME_LEN];
    snprintf(base, sizeof base, "%s", name);
    snprintf(out, sizeof out, "%s", base);
    for (int n = 1; n < 1000; n++) {
        bool taken = false;
        for (int i = 0; i < a->collection_count && !taken; i++) taken = i != coll && strcmp(a->collections[i].name, out) == 0;
        if (!taken) break;
        snprintf(out, sizeof out, "%.58s.%03d", base, n);
    }
    snprintf(a->collections[coll].name, sizeof a->collections[coll].name, "%s", out);
    return true;
}

int rig_panel_select(Armature* a, int coll, bool extend) {
    if (coll < 0 || coll >= a->collection_count) return 0;
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) {
        Bone* x = &a->bones[b];
        bool in = (x->collections & (1u << coll)) != 0;
        if (!extend && !in) x->select = false;
        if (in && armature_bone_visible(a, b)) {
            x->select = true;
            if (n++ == 0 && (!extend || a->active < 0)) a->active = b;
        }
    }
    if (n && a->active >= 0 && !(a->bones[a->active].collections & (1u << coll)) && !extend) a->active = -1;
    return n;
}

void rig_panel_solo(Armature* a, int coll) {
    if (coll < 0 || coll >= a->collection_count) return;
    bool only = a->collections[coll].visible;
    for (int i = 0; i < a->collection_count && only; i++) only = i == coll || !a->collections[i].visible;
    for (int i = 0; i < a->collection_count; i++) a->collections[i].visible = only || i == coll;
}

// "Braço.L (IK)" -> "Braço.R (IK)"; false when the name has no side.
static bool side_twin(const char* name, char* out, size_t cap, bool* left) {
    snprintf(out, cap, "%s", name);
    for (char* p = out; p[0] && p[1]; p++)
        if (p[0] == '.' && (p[1] == 'L' || p[1] == 'R') && (p[2] == '\0' || p[2] == ' ')) {
            *left = p[1] == 'L';
            p[1] = p[1] == 'L' ? 'R' : 'L';
            return true;
        }
    return false;
}

void rig_panel_auto_layout(Armature* a) {
    int n = a->collection_count;
    bool mech[TL_MAX_BONE_COLLECTIONS], root[TL_MAX_BONE_COLLECTIONS], any[TL_MAX_BONE_COLLECTIONS];
    for (int i = 0; i < n; i++) mech[i] = true, root[i] = false, any[i] = false;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* x = &a->bones[b];
        for (int i = 0; i < n; i++)
            if (x->collections & (1u << i)) {
                any[i] = true;
                if (x->rig_role == RROLE_CTRL || x->rig_role == RROLE_NONE) mech[i] = false;
                if (x->rig_kind == RK_ROOT) root[i] = true;
            }
    }
    int row = 0, rowof[TL_MAX_BONE_COLLECTIONS];
    for (int i = 0; i < n; i++) rowof[i] = 0;
    for (int pass = 0; pass < 2; pass++) // the root's row last
        for (int i = 0; i < n; i++) {
            BoneCollection* c = &a->collections[i];
            c->panel_show = !(any[i] && mech[i]) && strcmp(c->name, "DEF") != 0 && strcmp(c->name, "MCH") != 0;
            if (!c->panel_show || rowof[i] || root[i] != (pass == 1)) continue;
            rowof[i] = ++row;
            char tw[TL_BONE_NAME_LEN];
            bool left = false;
            if (side_twin(c->name, tw, sizeof tw, &left))
                for (int j = 0; j < n; j++)
                    if (j != i && !rowof[j] && strcmp(a->collections[j].name, tw) == 0) rowof[j] = row;
        }
    for (int i = 0; i < n; i++) a->collections[i].panel_row = (int16_t)rowof[i];
    // the left twin before the right one in each row (the order inside a row is the collection order)
    for (int i = 0; i < n; i++) {
        char tw[TL_BONE_NAME_LEN];
        bool left = false;
        if (!a->collections[i].panel_show || !side_twin(a->collections[i].name, tw, sizeof tw, &left) || left) continue;
        for (int j = i + 1; j < n; j++)
            if (strcmp(a->collections[j].name, tw) == 0 && a->collections[j].panel_row == a->collections[i].panel_row) {
                armature_collection_swap(a, i, j);
                break;
            }
    }
    rig_panel_normalize(a);
}
