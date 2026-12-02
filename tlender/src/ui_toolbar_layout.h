// Layout of the tool shelves (the toolbars left of the 3D view, Blender 5.x's): buttons in one or more columns, groups
// separated by a thin divider, the shelf's height capped by the view (it scrolls), shelves side by side with a gap.
// Plain functions, so the tests can check them without ImGui; ui_theme.c's ui_toolbar_* draw with them.
#pragma once
#include <stdbool.h>

typedef struct TbMetrics {
    float button;    // a button's side
    float gap;       // between buttons (both directions)
    float group_gap; // above and below a group's divider
    float pad;       // inside the shelf's panel, around the buttons
    float shelf_gap; // between two shelves
} TbMetrics;

// The metrics for a UI scale (the same for every shelf, so they line up).
TbMetrics tb_metrics(float ui_scale);

typedef struct TbLayout {
    TbMetrics m;
    int columns;
    int col;             // column of the next button
    float y;             // top of the current row (relative to the shelf's content)
    float bottom;        // bottom of the last row placed
    bool any;            // a button was placed
    bool group_pending;  // a group ended: the next button starts a new group (after a divider)
    int dividers;
} TbLayout;

void tb_layout_begin(TbLayout* L, TbMetrics m, int columns);
// The top-left of the next button. True when a divider goes before it, at height *divider_y (the middle of the gap).
bool tb_layout_item(TbLayout* L, float* x, float* y, float* divider_y);
// Ends the current group: the next button starts a new row after a divider (nothing when no button follows, nor at the
// start, nor twice in a row).
void tb_layout_group(TbLayout* L);
// The content's size (buttons only, no padding).
void tb_layout_size(const TbLayout* L, float* w, float* h);

// The visible height of a shelf whose content is content_h, in avail_h (the view's height left under the shelf's top):
// the whole content when it fits, else what fits (at least one button).
float tb_view_height(const TbMetrics* m, float content_h, float avail_h);
// A scroll offset kept inside 0..content_h - view_h.
float tb_scroll_clamp(float scroll, float content_h, float view_h);
// The x of the next shelf after one whose panel is width w at x.
float tb_next_shelf_x(const TbMetrics* m, float x, float w);

// --- Side panels (the N panel of an editor: ui_sidebar.c) -------------------------------------------------------------
// Closed: a handle on the region's right edge under the header; open: the panel (content | vertical tabs) docked right.
typedef struct SbMetrics {
    float handle_w, handle_h; // the closed handle ("+" tab)
    float handle_top;         // its distance below the region's top
    float tabs_w;             // the strip of vertical tabs at the right edge
    float min_w, default_w;   // the content's width
    float edge;               // the grab zone of the resize border
    float drag_open;          // dragging the handle this far opens the panel
} SbMetrics;
SbMetrics sb_metrics(float ui_scale);
// The state an editor keeps for its side panel (per area: View3D.side, the image editor's view...).
typedef struct SidePanelState {
    bool open;
    float width; // the content's width in pixels at scale 1 (0: the default)
    int tab;     // the id of the tab shown (the editor's own enum)
    int opened_for; // the editor opened it by itself for this tab + 1 (a mode that has its settings there), 0
} SidePanelState;
// The content's width kept between the minimum and 70% of the region (and at least the minimum).
float sb_clamp_width(const SbMetrics* m, float w, float region_w);
// Dragging the closed handle from x0 to x (leftwards): the width it opens with (0: not far enough, it stays closed).
float sb_drag_open_width(const SbMetrics* m, float x0, float x, float region_w);
// The whole panel's width (content + tabs) when open, 0 when closed: what it covers of the region's right side.
float sb_panel_width(const SbMetrics* m, bool open, float content_w, float region_w);
// The vertical tabs: tab i's top and height from the label widths (text width + padding), stacked from top.
void sb_tab_rects(const SbMetrics* m, const float* label_w, int n, float top, float* y0, float* y1);

// --- Categories in columns (the groups of a shelf side by side) -------------------------------------------------------
// A shelf can lay its groups (categories) out in columns: each column a stack of groups, a grip strip on top of each
// group (dragging it moves the group to another place or column, like docking the UI's windows), columns side by side.
// The default splits the groups, in call order, into TB_COLUMNS_DEFAULT columns of about the same height. The user's
// arrangement is saved as text: group keys by column, "a,b;c;d,e" (',' between groups, ';' between columns), or "#N"
// for the default split into N columns.
#define TB_GROUPS_MAX 32
#define TB_COLS_MAX 6
#define TB_COLUMNS_DEFAULT 3
typedef struct TbColumns {
    int ncols;
    int len[TB_COLS_MAX];
    int g[TB_COLS_MAX][TB_GROUPS_MAX]; // group indices, top to bottom
} TbColumns;

float tb_grip_height(const TbMetrics* m);
// A group's height: its grip and its rows of `inner` buttons (0 when it has no button).
float tb_group_height(const TbMetrics* m, int inner, int count);
// The default split of n groups (counts: buttons per group; empty groups are left out) into at most `want` columns.
void tb_columns_default(const TbMetrics* m, int inner, const int* counts, int n, int want, TbColumns* out);
// A saved arrangement applied to the groups now (keys: one per group): listed groups in their place, the others right
// after the group before them in call order (or on top of the first column); empty groups and columns are dropped.
// NULL, "" or "#N" give the default split (into N columns); false then.
bool tb_columns_from_text(const char* text, const TbMetrics* m, int inner, const char keys[][48], const int* counts, int n,
                          TbColumns* out);
void tb_columns_to_text(const TbColumns* c, const char keys[][48], char* out, int cap);
// The column and the place in it of group g (false when it isn't placed).
bool tb_columns_find(const TbColumns* c, int g, int* col, int* pos);
// Moves group g: into column `col` before position `pos` (pos = len: at the bottom), or, with new_col, into a new
// column inserted at index `col`. Columns left empty are removed. False when nothing changes or it can't.
bool tb_columns_move(TbColumns* c, int g, int col, int pos, bool new_col);
// Positions (relative to the shelf's content): each group's top-left (its grip) and height, and the content's size.
float tb_column_width(const TbMetrics* m, int inner);
float tb_column_gap(const TbMetrics* m);
void tb_columns_place(const TbMetrics* m, int inner, const int* counts, const TbColumns* c, float* gx, float* gy, float* gh,
                      float* w, float* h);
// Where a group dragged to (x, y) (relative to the content) drops: *col and *pos for an insertion in a column, or
// *new_col with *col the index of the new column (near a column's side, or past the first / last column).
void tb_columns_drop(const TbMetrics* m, int inner, const int* counts, const TbColumns* c, float x, float y, int* col, int* pos,
                     bool* new_col);
