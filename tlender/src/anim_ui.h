// The animator's tools by workflow stage (subchat AN-B): where each tool of the animation editors lives, its stage
// (Block -> Spline -> Polish, the order animators work in), whether it is on the bar or in its group's flyout, and the
// rich tooltip text (what it does, how to use it, the shortcut). No UI here (the tests read it): the bars
// (ui_anim_timeline.c, ui_anim.c, ui_nla.c) draw from this table, and the layout test checks that no tool sits on two
// bars, that every stage has tools in sight and that every tool says what it does.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum AnimStage {
    ASTAGE_BLOCK = 0, // poses, keys, the pose library, mirroring
    ASTAGE_SPLINE,    // tween, interpolation, tangents, overlap, stagger
    ASTAGE_POLISH,    // reduce, smooth, retime, Motion Check
    ASTAGE_VIEW,      // what helps to see (ghosts, paths, pivot, locators): no stage of its own
    ASTAGE_REVIEW,    // markers and playblast
    ASTAGE_COUNT
} AnimStage;
#define ASTAGE_WORK_COUNT 3 // the three stages of the work (the stage chooser and the status bar)

typedef enum AnimBar {
    ABAR_ANIM_TIMELINE = 0, // the Animation Timeline's toolbar (ui_anim_timeline.c)
    ABAR_GRAPH,             // the Graph Editor's header (ui_anim.c)
    ABAR_DOPESHEET,         // the Dope Sheet's header (ui_anim.c)
    ABAR_NLA,               // the NLA's header (ui_nla.c)
    ABAR_PIE,               // the animator's pie (ui_overlays.c)
    ABAR_COUNT
} AnimBar;

typedef enum AnimToolKind {
    ATK_TOOL = 0, // does something to the animation (unique across every bar)
    ATK_OPTION,   // a view setting of one editor (each editor has its own, so the same name may repeat)
} AnimToolKind;

typedef struct AnimUiTool {
    const char* id;    // "spline.blend"
    int bar;           // AnimBar: its home
    int fallback_bar;  // -1, or the bar that shows it while its home is not on screen (the blend slider in the Graph)
    int stage;         // AnimStage
    int kind;          // AnimToolKind
    bool frequent;     // in sight on the bar (false: in its group's flyout)
    int icon;          // IconId
    int action;        // KmAction of its shortcut, -1 none
    const char* name;  // msgid
    const char* what;  // msgid: what it does
    const char* how;   // msgid: how to use it
} AnimUiTool;

int anim_ui_tool_count(void);
const AnimUiTool* anim_ui_tool(int i);
const AnimUiTool* anim_ui_find(const char* id); // NULL when unknown
int anim_ui_index(const char* id);              // -1 when unknown

const char* anim_ui_stage_name(int stage); // msgid
const char* anim_ui_stage_hint(int stage); // msgid: the stage in one line (the status bar)
unsigned anim_ui_stage_color(int stage);   // IM_COL32 (RGBA, alpha in the high byte)
const char* anim_ui_bar_name(int bar);     // msgid

// The stage the animator is in: picked on the Animation Timeline, and following the last tool used.
int anim_ui_stage(void);
void anim_ui_set_stage(int stage);
void anim_ui_used(const char* id); // a tool ran: the stage follows it (only the three stages of the work)

// The layout check (the test and the in-app check): problems written to err (one per line), returns how many.
// Checks: unique ids, a tool (ATK_TOOL) on one bar only and no tool name on two bars, every stage of the work with
// tools in sight on the Animation Timeline, texts present, ids starting with their stage's prefix.
int anim_ui_layout_check(char* err, size_t cap);

// What the bars drew (per frame): the in-app check that no tool is drawn on two different bars at once.
void anim_ui_frame_begin(int frame);                // starts a new frame's record (the previous one is kept)
void anim_ui_drawn(const char* id, int bar);        // a bar drew the tool
bool anim_ui_drawn_last_frame(const char* id, int bar); // drawn on that bar in the last finished frame
int anim_ui_frame_duplicates(char* err, size_t cap);    // last finished frame: tools drawn on two different bars

// The exact value typed during a blend slider (the HUD): digits, '-', ',' or '.', Backspace. Returns true when buf
// holds a number and writes it (in %) to percent.
bool anim_ui_typed_percent(const char* buf, float* percent);
