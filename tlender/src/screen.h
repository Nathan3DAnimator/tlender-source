// Areas of a workspace, like Blender's screens: a binary tree of splits whose leaves are areas, each showing one
// editor. Pure data (no ImGui): the UI lays it out every frame, resizes splits by their borders, splits, joins and
// changes the editor of an area. Saved as a short text in userpref.ini ([layout]).
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum EditorType {
    ED_VIEW3D = 0, ED_SHADER, ED_TIMELINE, ED_OUTLINER, ED_PROPERTIES, ED_UV,
    ED_DOPESHEET, ED_GRAPH, ED_ANIMGRAPH, ED_ANIMLAYERS, ED_PICKER, ED_MANUAL, ED_IMAGE, ED_ASSETS,
    ED_TEX2D, ED_TEXLAYERS, ED_TEXPROPS, ED_TEXSHELF, // the Texturing workspace (ui_texpaint.c)
    ED_LIGHTS, // the Light Editor (ui_lighting.c)
    ED_COMPOSITOR, // the Compositing workspace's node editor (node_editor.c over the scene's compositing tree)
    ED_SEQUENCER,  // the Video Sequencer (sound and picture strips; ui_sequencer.c)
    ED_FACECTRL,   // the face controls board (joysticks and sliders of a face rig; ui_face.c)
    ED_ANIM_TIMELINE, // the Animation Timeline: the timeline with the animator's tools (ui_anim_timeline.c)
    ED_SIMNODES,   // the Simulation workspace's node editor (node_editor.c over the scene's simulation nodes, simnodes.h)
    ED_CLIP,       // the Movie Clip Editor (trackers and the camera solve; clip_editor.c)
    ED_ROTO,       // the Rotoscoping editor (masks over a clip; ui_roto.c)
    ED_CROWDNODES, // the Crowd workspace's node editor (node_editor.c over the scene's crowd nodes, crowd.h)
    ED_SEQ_PREVIEW, // the Sequencer's Preview (Blender's view type Preview: the edit's frame, seq_render.h; ui_sequencer.c)
    ED_POSELIB,    // the Pose Library: the stored poses of the file or of the selected character (ui_poselib.c)
    ED_TEXT,       // the Text Editor: scripts in Python (ui_text_editor.c)
    ED_CONSOLE,    // the Python Console (ui_console.c)
    ED_NLA,        // the NLA editor: tracks and strips of actions (ui_nla.c)
    ED_GEONODES,   // the Geometry Node Editor (node_editor.c over the active Geometry Nodes modifier's group, geonodes.h)
    ED_SPREADSHEET, // the Spreadsheet: the evaluated geometry's attributes per domain (ui_spreadsheet.c, spreadsheet.h)
    ED_TEXGRAPH,   // the Texture Graph: procedural textures by nodes (node_editor.c over the scene's active graph, texgraph.h)
    ED_MOCAP,      // the Mocap tab's assistant: video mocap in six steps (ui_mocap.c, mocap_wizard.h; plan item MC11)
    ED_RETARGET,   // the Retarget window as an editor: a motion onto a character (ui_retarget_window.c; plan RG7)
    ED_COUNT
} EditorType;
// SPLIT_COLS: the children side by side (a vertical border between them); SPLIT_ROWS: one over the other.
typedef enum SplitKind { SPLIT_NONE = 0, SPLIT_COLS, SPLIT_ROWS } SplitKind;

#define SCREEN_MAX_NODES 63 // up to 32 areas

typedef struct ScreenNode {
    bool used;
    int split;       // SplitKind; SPLIT_NONE: an area
    float ratio;     // split: share of the first child (left or top)
    int child[2], parent;
    int editor;      // area: EditorType
    int area_id;     // area: stable id (ImGui windows, per-area state); unique across workspaces
    float x, y, w, h; // computed by screen_layout (UI pixels); 0 x 0 when hidden by a maximized area
    bool stacked;    // runtime (screen_layout): a column split laid out as rows, its narrow side too narrow on a tall
                     // screen (the phone held upright); borders and drags follow it
} ScreenNode;

typedef struct Screen {
    ScreenNode n[SCREEN_MAX_NODES];
    int root;
    int id_base, next_id; // area ids are id_base + 1, 2, ...
} Screen;

const char* editor_type_name(int editor); // UI name (msgid)
const char* editor_type_code(int editor); // file name ("VIEW_3D"), as Blender's space types
int editor_type_from_code(const char* code); // -1 when unknown

// The groups of the editor type menu: Blender's columns (General, Data, Animation) split finer, with the editors
// Tlender has. The menu lays them out in EDG_MENU_COLUMNS columns, row by row.
typedef enum EditorGroup {
    EDG_GENERAL = 0, EDG_DATA, EDG_NODES, EDG_ANIMATION, EDG_VIDEO, EDG_TEXTURING, EDG_HELP, EDG_COUNT
} EditorGroup;
#define EDG_MENU_COLUMNS 4
const char* editor_group_name(int group);                 // msgid
int editor_group_editors(int group, int* out, int cap);   // editors of the column, in menu order
int editor_type_group(int editor);
// Blender's Shift+F-key editor switch (screen.space_type_set_or_cycle): the editor an area becomes when the key for
// `editor` is pressed over an area showing `current` (Shift+F10 cycles Image / UV, Shift+F12 Dope Sheet / Timeline).
int editor_type_cycle(int editor, int current);

void screen_init_empty(Screen* s, int id_base); // one area: the 3D viewport
void screen_init_layout(Screen* s, int id_base);  // Blender's Layout: 3D view over the timeline | Outliner over Properties
void screen_init_shading(Screen* s, int id_base); // Shading: 3D view over the Shader Editor | Outliner over Properties
// UV Editing: UV Editor beside the 3D view | Outliner over Properties
void screen_init_uv(Screen* s, int id_base);
// Animation: 3D view over the Dope Sheet | Graph Editor and the timeline | animation layers, picker, Properties
void screen_init_animation(Screen* s, int id_base);
// AnimGraph: 3D view over the timeline | the AnimGraph editor
void screen_init_animgraph(Screen* s, int id_base);
void screen_init_hardsurface(Screen* s, int id_base); // Hard Surface: 3D viewport | Outliner over Properties
void screen_init_sculpt(Screen* s, int id_base);      // Sculpting: 3D viewport | Outliner over Properties
void screen_init_retopo(Screen* s, int id_base);      // Retopology: 3D viewport | Outliner over Properties
// Texturing (Substance Painter): 3D viewport | 2D view over the shelf | Layers over the texturing Properties
void screen_init_texturing(Screen* s, int id_base);
void screen_init_lighting(Screen* s, int id_base); // Lighting: 3D view (Rendered) over the Light Editor | Outliner over Properties
// Compositing: the Compositor (with the backdrop) over the timeline | the Image Editor (Viewer) over Properties
void screen_init_compositing(Screen* s, int id_base);
// Video Editing: the 3D view (the camera) beside Properties over the Sequencer and the timeline
void screen_init_video(Screen* s, int id_base);
// Rigging: the 3D view (the rig panel in its sidebar) over the timeline | Outliner, the face controls over Properties
void screen_init_rigging(Screen* s, int id_base);
void screen_init_simulation(Screen* s, int id_base);
void screen_init_tracking(Screen* s, int id_base);
void screen_init_roto(Screen* s, int id_base); // Rotoscoping: the Rotoscoping editor over the timeline | Compositor over Image Editor
// Crowd: the 3D view over the crowd nodes beside the AnimGraph editor and the timeline | Outliner over Properties
void screen_init_crowd(Screen* s, int id_base);
void screen_init_lookdev(Screen* s, int id_base); // I43
// 2D Animation (Blender's template): a big 3D view (through the camera) over the Dope Sheet (the layers' keys) | Outliner
// over Properties (the layers and materials of the Grease Pencil)
void screen_init_anim2d(Screen* s, int id_base);
void screen_init_mocap(Screen* s, int id_base);   // MC11: the Mocap assistant | the 3D viewport over the Outliner

// Rectangles of every node inside (x, y, w, h), with gap pixels between areas. maximized_area (an area id, or -1)
// fills everything alone. Ratios are kept, but no area gets smaller than min_size where the space allows.
void screen_layout(Screen* s, float x, float y, float w, float h, float gap, float min_size, int maximized_area);
// Responsive layout (Tlender Mobile, sugestão do usuário): a column split whose narrow side would be under stack_w
// pixels, in a node taller than wide, is laid out as rows (Outliner and Properties under the viewport on a phone held
// upright). 0 turns it off. Kept until changed (ui_screen.c sets it from the interface scale).
void screen_set_stack_width(float stack_w);
// Tlender Mobile: side by side, a column under the stacking width grows to it (a phone held sideways) when the split
// has three times that width. Off on the PC, where a dragged border stays where it was put.
void screen_set_min_side(bool on);
// The split lays its children side by side this frame (SPLIT_COLS not stacked): borders, gaps and cursors follow it.
bool screen_split_cols(const ScreenNode* n);

int screen_area_at(const Screen* s, float px, float py); // node of the visible area at a point, -1
int screen_find_area(const Screen* s, int area_id);     // node index, -1
int screen_first_editor(const Screen* s, int editor);   // node of the first area showing it, -1
int screen_area_count(const Screen* s);
// Split node whose border (the gap between its children) is within tol pixels of the point, -1.
int screen_border_at(const Screen* s, float px, float py, float tol);
// Moves a split's border to the point (ratio clamped so both sides keep min_size where possible).
void screen_drag_border(Screen* s, int split, float px, float py, float min_size);

// Splits an area in two (kind: SPLIT_COLS / SPLIT_ROWS, the new area to the right or below, same editor). Returns the
// new area's node, -1 when the tree is full.
int screen_split(Screen* s, int area, int kind);
// Removes an area: its sibling takes the parent's place. False for the last area.
bool screen_close(Screen* s, int area);
// Joins the two sides of a split: child keep (0 or 1) takes the split's place, the other side's areas go away.
bool screen_join(Screen* s, int split, int keep);
void screen_swap_children(Screen* s, int split);

// --- Corner action zones (Blender's AZONE_AREA): dragging from an area's corner splits, joins or swaps areas ---
// The area node whose corner zone holds the point: a quarter disc of radius `size` pixels inside each corner of the
// area. *corner gets 0 top-left, 1 top-right, 2 bottom-left, 3 bottom-right. -1 when none.
int screen_corner_at(const Screen* s, float px, float py, float size, int* corner);
// Splits at a position: kind SPLIT_COLS puts the border at x = px, SPLIT_ROWS at y = py (both sides keep min_size,
// else -1). The new area takes the side of `corner` (the part the drag pulls out of it). Returns the new area node.
int screen_split_at(Screen* s, int area, int kind, float px, float py, float gap, float min_size, int corner);
// Where target lies from area (0 left, 1 right, 2 above, 3 below) when they touch along an edge and area's edge fits
// inside target's (so area can grow over target); -1 otherwise.
int screen_join_dir(const Screen* s, int area, int target, float gap);
// Blender's area join: `area` grows over `target`, which goes away. When target's edge is longer than area's, target
// is first split so its part beside area lines up (Blender 4.3+); the rest keeps target's editor (a second remainder
// gets a new id). The tree under their common ancestor is rebuilt from the rectangles. False when they can't join.
bool screen_join_areas(Screen* s, int area, int target, float gap);
// Swaps two areas' contents (editor and id, so every per-area state follows): Ctrl+drag from a corner.
bool screen_swap_areas(Screen* s, int a, int b);

// Text form: C0.8000(R0.8600(VIEW_3D)(TIMELINE))(R0.3200(OUTLINER)(PROPERTIES)). Parse keeps s unchanged on error.
bool screen_to_text(const Screen* s, char* out, size_t cap);
bool screen_from_text(Screen* s, const char* text, int id_base);
