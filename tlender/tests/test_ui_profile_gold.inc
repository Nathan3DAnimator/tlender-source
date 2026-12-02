// The interface presets as they were fixed in C in src/interface_preset.c until Tlender 0.22 (commit c8b2d29).
// Reference of tests/test_ui_profile.c: the profiles read from data/interface_profiles give the same result.
// Do not update this file with the JSON: a wanted change to a preset is made in the JSON and in here by hand.
// Changes since 0.22: APPLY_MENU without a key in Maya and Unreal (their Ctrl+A selects all; M7a, 2026-11-11);
// Maya: Space left AREA_MAXIMIZE for the tap x hold key, the held snap keys and 6 more shortcuts (MI20, 2026-11-11);
// Maya, SFM and Unreal: the modeling pie (MESH_PIE) on Alt+Q, their Shift+Q is Quick Favorites (MR-B, 2026-11-13).
// Maya: Insert and D held edit the pivot (affect only origins) instead of opening the pivot menu (MI22, 2026-11-11).
// Unreal: the animator's pie on Shift+Alt+K (its Alt+K is the right view; subchat AN-B, 2026-11-13).
// Maya: align nodes in a column on Ctrl+Shift+Alt+V (its Shift+Alt+V is the first frame; 2026-11-13).
typedef struct GoldTab {
    int kind;           // WS_*: the behavior (Sculpting enters Sculpt Mode...)
    const char* name;   // the tab's name in that program
    const char* layout; // screen.h text form, NULL: the kind's default areas
} GoldTab;

typedef struct GoldDef {
    const char* code;
    const char* name;  // msgid
    const char* about; // msgid
    int theme, nav;
    const KeymapBinding* keys;
    int key_count;
    const GoldTab* tabs;
    int tab_count;
} GoldDef;

#define K(a, c0, c1) { KM_##a, { c0, c1 } }

// Maya: Q/W/E/R tools, F/A frame, S keys, Space maximizes the panel, Alt+V plays, 4-7 the shading modes, F8 the
// component mode, Ctrl+D duplicates, P parents, Z / Shift+Z undo / redo.
static const KeymapBinding GOLD_MAYA_KEYS[] = {
    K(TOOL_SELECT, "Q", ""), K(TOOL_MOVE, "W", ""), K(TOOL_ROTATE, "E", ""), K(TOOL_SCALE, "R", ""),
    K(QUICK_FAVORITES, "Shift+Q", ""), K(MESH_PIE, "Alt+Q", ""), K(GRAB, "", ""), K(ROTATE, "", ""), K(SCALE, "", ""),
    K(EXTRUDE, "Ctrl+E", ""), K(EDGE_MENU, "Ctrl+Shift+E", ""),
    K(VIEW_SELECTED, "F", "KeypadDecimal"), K(VIEW_ALL, "A", "Home"), K(MESH_FILL, "Alt+F", ""), K(CURVE_MAKE_SEGMENT, "Alt+F", ""),
    K(SELECT_ALL, "Ctrl+A", ""), K(APPLY_MENU, "", ""), K(DESELECT_ALL, "Ctrl+Shift+A", ""), K(SELECT_INVERT, "Ctrl+Shift+I", ""),
    K(DUPLICATE, "Ctrl+D", ""), K(EDIT_DUPLICATE, "Ctrl+D", ""),
    K(HIDE, "Ctrl+H", ""), K(UNHIDE, "Ctrl+Shift+H", ""), K(HIDE_UNSELECTED, "Alt+H", ""),
    K(PARENT_SET, "P", ""), K(PARENT_CLEAR, "Shift+P", ""), K(COLL_NEW, "", ""), K(GROUP, "Ctrl+G", ""),
    K(INSERT_KEY, "S", ""), K(POSE_INSERT_KEY, "S", ""), K(TL_INSERT_KEY, "S", ""),
    K(TOGGLE_EDIT, "F8", "Tab"), K(SELECT_VERTEX, "F9", "1"), K(SELECT_EDGE, "F10", "2"), K(SELECT_FACE, "F11", "3"),
    K(RENDER_VIEW, "Ctrl+F11", ""), K(MESH_REDO_PANEL, "Ctrl+F9", ""),
    K(PLAY, "Alt+V", ""), K(AREA_MAXIMIZE, "", ""), K(FRAME_PREV, "Alt+Comma", "LeftArrow"),
    K(FRAME_NEXT, "Alt+Period", "RightArrow"), K(KEY_PREV, "Comma", "DownArrow"), K(KEY_NEXT, "Period", "UpArrow"),
    K(FRAME_START, "Shift+Alt+V", "Shift+LeftArrow"), K(NODE_ALIGN_COLUMN, "Ctrl+Shift+Alt+V", ""), K(PIVOT_MENU, "", ""), K(AFFECT_ORIGINS, "Insert", ""), K(DELETE_HISTORY, "Shift+Alt+D", ""), K(HOLD_AFFECT_ORIGINS, "D", ""), K(ORIENT_MENU, "", ""),
    K(UNDO, "Ctrl+Z", "Z"), K(REDO, "Ctrl+Y", "Shift+Z"), K(SHADING_PIE, "", ""), K(SHADING_WIRE_TOGGLE, "", ""),
    K(ROTO_OVERLAY, "Shift+O", ""),
    K(SHADING_WIREFRAME, "4", ""), K(SHADING_SOLID, "5", ""), K(SHADING_MATERIAL, "6", ""), K(SHADING_RENDERED, "7", ""),
    // MI20 (2026-11-11): the held snap keys, the commands that exist for more of Maya's shortcuts
    K(HOLD_SNAP_GRID, "X", "J"), K(HOLD_SNAP_VERTEX, "V", ""), K(HOLD_SNAP_EDGE, "C", ""), K(DELETE, "Delete", ""), K(SELECT_CIRCLE, "", ""),
    K(MESH_RIP, "", ""), K(CURVE_HANDLE_MENU, "", ""), K(MESH_TRIANGULATE, "", ""), K(CURVE_TILT, "", ""), K(TL_DELETE_KEYS, "Delete", ""), K(OUTLINER_DELETE, "Delete", ""), K(AE_DELETE, "Delete", ""),
    K(TOOL_TRANSFORM, "Ctrl+T", ""), K(LOCAL_VIEW, "Ctrl+1", "KeypadDivide"), K(MESH_SELECT_LESS, "Shift+Comma", "Ctrl+KeypadSubtract"),
    K(MESH_SELECT_MORE, "Shift+Period", "Ctrl+KeypadAdd"), K(MESH_KNIFE, "Ctrl+Shift+X", "K"), K(TL_MARKER_ADD, "Alt+T", "M"),
    K(TOOL_LAST, "Y", ""), K(MESH_SPLIT, "", ""), K(MESH_CONNECT, "", ""), K(GIZMO_BIGGER, "Equal", "KeypadAdd"), K(GIZMO_SMALLER, "Minus", "KeypadSubtract"),
    K(INSERT_KEY_LOC, "Shift+W", ""), K(INSERT_KEY_ROT, "Shift+E", ""), K(INSERT_KEY_SCALE, "Shift+R", ""),
    K(AE_FRAME_ALL, "A", "Home"), K(AE_FRAME_SELECTED, "F", "KeypadDecimal"), K(AE_SELECT_ALL, "Ctrl+A", ""), K(AE_INSERT_KEY, "Alt+I", "I"),
    K(REPEAT_LAST, "G", ""), K(VIEW_UNDO, "LeftBracket", ""), K(VIEW_REDO, "RightBracket", ""), // MI27
    K(MENU_SET_1, "F2", ""), K(MENU_SET_2, "F3", ""), K(MENU_SET_3, "F4", ""), K(MENU_SET_4, "F5", ""), K(MENU_SET_5, "F6", ""), // MI21
    K(RENAME, "Alt+F2", ""), K(SEARCH_MENU, "Ctrl+F3", ""),
};

// Unreal Engine: Q/W/E/R, F focuses, G the game view, Alt+2/3/4/5 the view modes, Alt+G/H/J/K the views, F11 the
// immersive view, Ctrl+Space the Content Drawer, Ctrl+D / Ctrl+W duplicate, H / Ctrl+H hide and show.
static const KeymapBinding GOLD_UNREAL_KEYS[] = {
    K(TOOL_SELECT, "Q", ""), K(TOOL_MOVE, "W", ""), K(TOOL_ROTATE, "E", ""), K(TOOL_SCALE, "R", ""),
    K(QUICK_FAVORITES, "Shift+Q", ""), K(MESH_PIE, "Alt+Q", ""), K(GRAB, "", ""), K(ROTATE, "", ""), K(SCALE, "", ""),
    K(EXTRUDE, "Ctrl+E", ""), K(EDGE_MENU, "Ctrl+Shift+E", ""),
    K(VIEW_SELECTED, "F", "KeypadDecimal"), K(MESH_FILL, "Alt+F", ""), K(CURVE_MAKE_SEGMENT, "Alt+F", ""), K(OVERLAYS_TOGGLE, "G", "Shift+Alt+Z"),
    K(SELECT_ALL, "Ctrl+A", ""), K(APPLY_MENU, "", ""), K(DESELECT_ALL, "Ctrl+Shift+A", ""), K(SELECT_INVERT, "Ctrl+Shift+I", ""),
    K(DUPLICATE, "Ctrl+D", "Ctrl+W"), K(EDIT_DUPLICATE, "Ctrl+D", ""),
    K(HIDE, "H", ""), K(UNHIDE, "Ctrl+H", ""), K(HIDE_UNSELECTED, "Shift+H", ""), K(EDIT_REVEAL, "Ctrl+H", ""),
    K(POSE_UNHIDE, "Ctrl+H", ""),
    K(SHADING_WIREFRAME, "Alt+2", ""), K(SHADING_SOLID, "Alt+3", ""), K(SHADING_RENDERED, "Alt+4", ""),
    K(SHADING_MATERIAL, "Alt+5", ""),
    K(VIEW_PERSP_ORTHO, "Alt+G", "Keypad5"), K(VIEW_FRONT, "Alt+H", "Keypad1"), K(VIEW_TOP, "Alt+J", "Keypad7"),
    K(VIEW_RIGHT, "Alt+K", "Keypad3"), K(ANIM_PIE, "Shift+Alt+K", ""), K(CLEAR_LOCATION, "", ""), K(POSE_CLEAR_LOCATION, "", ""), K(MESH_TRIS_TO_QUADS, "", ""),
    K(AREA_MAXIMIZE, "F11", "Ctrl+Shift+F11"), K(RENDER_VIEW, "Ctrl+F11", ""), K(ASSET_DRAWER, "Ctrl+Space", ""),
    K(PLAY, "Space", ""), K(PARENT_CLEAR, "Shift+P", ""),
    K(REDO, "Ctrl+Y", "Ctrl+Shift+Z"), K(INSERT_KEY, "S", ""), K(POSE_INSERT_KEY, "S", ""),
};

// Cinema 4D: E/R/T move, rotate, scale; 9 the selection; D extrudes; S / O frame the selection, H the scene;
// F1-F4 the views; Shift+C the Commander; Shift+R renders; F8 plays; F9 records a key; Alt+G groups.
static const KeymapBinding GOLD_CINEMA4D_KEYS[] = {
    K(TOOL_SELECT, "9", ""), K(TOOL_MOVE, "E", ""), K(TOOL_ROTATE, "R", ""), K(TOOL_SCALE, "T", ""),
    K(GRAB, "", ""), K(ROTATE, "", ""), K(SCALE, "", ""), K(TOOLBAR, "", ""), K(EXTRUDE, "D", ""),
    K(VIEW_SELECTED, "S", "O"), K(MESH_PROPORTIONAL, "", ""), K(VIEW_ALL, "H", "Home"), K(HIDE, "Ctrl+H", ""), K(POSE_HIDE, "Ctrl+H", ""),
    K(VIEW_PERSP_ORTHO, "F1", "Keypad5"), K(VIEW_TOP, "F2", "Keypad7"), K(VIEW_RIGHT, "F3", "Keypad3"),
    K(VIEW_FRONT, "F4", "Keypad1"), K(HELP, "Ctrl+F1", ""), K(RENAME, "Ctrl+F2", ""),
    K(SEARCH_MENU, "Shift+C", ""), K(CURSOR_RESET, "", ""), K(RENDER_IMAGE, "F12", ""), K(SCULPT_CREASE, "", ""), K(TP_MATERIAL_VIEW, "", ""), K(EDIT_HIDE, "Ctrl+H", ""),
    K(PLAY, "F8", "Space"), K(INSERT_KEY, "F9", ""), K(POSE_INSERT_KEY, "F9", ""), K(TL_INSERT_KEY, "F9", "I"),
    K(COLL_NEW, "Alt+G", ""), K(CLEAR_LOCATION, "", ""), K(DELETE, "Delete", "Backspace"),
    K(REDO, "Ctrl+Y", "Ctrl+Shift+Z"),
};

// Houdini: S/T/R/E select, move, rotate, scale; H home, G frames the selection; Tab the Tab menu; W wireframe;
// Space or Alt + mouse navigates (Space no longer plays: Ctrl+Up does).
static const KeymapBinding GOLD_HOUDINI_KEYS[] = {
    K(TOOL_SELECT, "S", ""), K(TOOL_MOVE, "T", ""), K(TOOL_ROTATE, "R", ""), K(TOOL_SCALE, "E", ""),
    K(GRAB, "", ""), K(ROTATE, "", ""), K(SCALE, "", ""), K(TOOLBAR, "", ""),
    K(EXTRUDE, "Ctrl+E", ""), K(EDGE_MENU, "Ctrl+Shift+E", ""),
    K(VIEW_ALL, "H", "Home"), K(VIEW_SELECTED, "G", "KeypadDecimal"), K(HIDE, "Ctrl+H", ""), K(POSE_HIDE, "Ctrl+H", ""), K(EDIT_HIDE, "Ctrl+H", ""),
    K(ADD_MENU, "Tab", "Shift+A"), K(TOGGLE_EDIT, "F8", ""), K(SHADING_WIRE_TOGGLE, "W", "Shift+Z"),
    K(PLAY, "Ctrl+UpArrow", ""), K(REDO, "Ctrl+Y", "Ctrl+Shift+Z"),
};

// Source Filmmaker: Q/W/E/R, F frames the selection, F2 / F3 the Motion Editor (Dope Sheet) and the Graph Editor,
// Space plays, the right button flies.
static const KeymapBinding GOLD_SFM_KEYS[] = {
    K(TOOL_SELECT, "Q", ""), K(TOOL_MOVE, "W", ""), K(TOOL_ROTATE, "E", ""), K(TOOL_SCALE, "R", ""),
    K(QUICK_FAVORITES, "Shift+Q", ""), K(MESH_PIE, "Alt+Q", ""), K(GRAB, "", ""), K(ROTATE, "", ""), K(SCALE, "", ""),
    K(EXTRUDE, "Ctrl+E", ""), K(EDGE_MENU, "Ctrl+Shift+E", ""),
    K(VIEW_SELECTED, "F", "KeypadDecimal"), K(MESH_FILL, "Alt+F", ""), K(CURVE_MAKE_SEGMENT, "Alt+F", ""),
    K(AREA_TYPE_DOPESHEET, "F2", "Shift+F12"), K(AREA_TYPE_GRAPH, "F3", "Shift+F6"), K(RENAME, "Ctrl+F2", ""),
    K(SEARCH_MENU, "Ctrl+F3", ""), K(REDO, "Ctrl+Y", "Ctrl+Shift+Z"),
};
#undef K

// The tabs. Maya's main window: the Outliner on the left, the Attribute Editor (Properties) on the right, the Time
// Slider along the bottom.
static const GoldTab GOLD_MAYA_TABS[] = {
    { WS_LAYOUT, "Modeling", "R0.93(C0.16(OUTLINER)(C0.8(VIEW_3D)(PROPERTIES)))(TIMELINE)" },
    { WS_ANIMATION, "Animation", "R0.62(C0.16(OUTLINER)(C0.8(VIEW_3D)(PROPERTIES)))(R0.85(GRAPH_EDITOR)(TIMELINE))" },
    { WS_ANIMGRAPH, "Rigging", NULL },
    { WS_SCULPT, "Sculpting", NULL },
    { WS_UV, "UV Editor", NULL },
    { WS_SHADING, "Hypershade", NULL },
    { WS_LIGHTING, "Rendering", NULL },
    { WS_TEXTURING, "Texturing", NULL },
    { WS_RETOPO, "Retopology", NULL },
    { WS_HARDSURFACE, "Hard Surface", NULL },
    { WS_COMPOSITING, "Compositing", NULL },
    { WS_VIDEO, "Video Editing", NULL },
};

// Unreal's Level Editor: the viewport over the Content Browser, the Outliner over the Details panel on the right.
static const GoldTab GOLD_UNREAL_TABS[] = {
    { WS_LAYOUT, "Level Editor", "C0.78(R0.7(VIEW_3D)(ASSET_BROWSER))(R0.42(OUTLINER)(PROPERTIES))" },
    { WS_HARDSURFACE, "Modeling", NULL },
    { WS_SHADING, "Material Editor", "C0.78(R0.5(VIEW_3D)(C0.7(NODE_EDITOR)(ASSET_BROWSER)))(R0.42(OUTLINER)(PROPERTIES))" },
    { WS_ANIMATION, "Sequencer", "C0.78(R0.6(VIEW_3D)(R0.8(DOPESHEET_EDITOR)(TIMELINE)))(R0.42(OUTLINER)(PROPERTIES))" },
    { WS_ANIMGRAPH, "Animation Blueprint", NULL },
    { WS_SCULPT, "Sculpt", NULL },
    { WS_TEXTURING, "Texturing", NULL },
    { WS_LIGHTING, "Lighting", NULL },
    { WS_UV, "UV Editor", NULL },
    { WS_RETOPO, "Retopology", NULL },
    { WS_COMPOSITING, "Compositing", NULL },
    { WS_VIDEO, "Movie Render", NULL },
};

// Cinema 4D's Standard layout: the viewport over the Timeline and the Material Manager, the Object Manager over the
// Attribute Manager on the right.
static const GoldTab GOLD_CINEMA4D_TABS[] = {
    { WS_LAYOUT, "Standard", "C0.74(R0.72(VIEW_3D)(R0.4(TIMELINE)(ASSET_BROWSER)))(R0.45(OUTLINER)(PROPERTIES))" },
    { WS_HARDSURFACE, "Model", NULL },
    { WS_SCULPT, "Sculpt", NULL },
    { WS_UV, "UV Edit", NULL },
    { WS_TEXTURING, "BodyPaint 3D", NULL },
    { WS_ANIMATION, "Animate", "C0.74(R0.55(VIEW_3D)(R0.85(GRAPH_EDITOR)(TIMELINE)))(R0.45(OUTLINER)(PROPERTIES))" },
    { WS_SHADING, "Node Space", NULL },
    { WS_LIGHTING, "Lighting", NULL },
    { WS_RETOPO, "Retopology", NULL },
    { WS_ANIMGRAPH, "Rigging", NULL },
    { WS_COMPOSITING, "Compositing", NULL },
    { WS_VIDEO, "Video Editing", NULL },
};

// Houdini's Build desktop: the Scene View on the left, the Parameters over the Network (the Outliner) on the right,
// the playbar along the bottom.
static const GoldTab GOLD_HOUDINI_TABS[] = {
    { WS_LAYOUT, "Build", "R0.94(C0.6(VIEW_3D)(R0.48(PROPERTIES)(OUTLINER)))(TIMELINE)" },
    { WS_HARDSURFACE, "Modeling", NULL },
    { WS_ANIMATION, "Animate", NULL },
    { WS_SHADING, "Material Network", "R0.94(C0.6(VIEW_3D)(R0.48(PROPERTIES)(NODE_EDITOR)))(TIMELINE)" },
    { WS_LIGHTING, "Solaris", NULL },
    { WS_SCULPT, "Sculpt", NULL },
    { WS_UV, "UV", NULL },
    { WS_TEXTURING, "Texturing", NULL },
    { WS_RETOPO, "Retopology", NULL },
    { WS_ANIMGRAPH, "KineFX", NULL },
    { WS_COMPOSITING, "Copernicus", NULL },
    { WS_VIDEO, "Video Editing", NULL },
};

// Source Filmmaker: the viewport above, the Animation Set Editor (Outliner) on the left and the Element Viewer
// (Properties) on the right, the timeline below (the Motion Editor: a Dope Sheet).
static const GoldTab GOLD_SFM_TABS[] = {
    { WS_ANIMATION, "Motion Editor", "R0.6(C0.18(OUTLINER)(C0.78(VIEW_3D)(PROPERTIES)))(R0.82(DOPESHEET_EDITOR)(TIMELINE))" },
    { WS_ANIMATION, "Graph Editor", "R0.6(C0.18(OUTLINER)(C0.78(VIEW_3D)(PROPERTIES)))(R0.82(GRAPH_EDITOR)(TIMELINE))" },
    { WS_VIDEO, "Clip Editor", NULL },
    { WS_LAYOUT, "Layout", NULL },
    { WS_LIGHTING, "Lighting", NULL },
    { WS_SHADING, "Shading", NULL },
    { WS_ANIMGRAPH, "AnimGraph", NULL },
    { WS_SCULPT, "Sculpting", NULL },
    { WS_COMPOSITING, "Compositing", NULL },
};

#define GOLD_N(a) ((int)(sizeof(a) / sizeof((a)[0])))
static const GoldDef GOLD_PRESETS[UIP_COUNT] = {
    { "BLENDER", N_("Blender (padrão)"), N_("Os atalhos, as abas e a navegação do Blender (botão do meio orbita)."),
      THEME_BLENDER_DARK, NAV_STYLE_BLENDER, NULL, 0, NULL, 0 },
    { "MAYA", "Maya", N_("Q/W/E/R ferramentas, F/A enquadrar, S keyframe, Alt + mouse navega, 4–7 sombreamento."),
      THEME_MAYA, NAV_STYLE_ALT, GOLD_MAYA_KEYS, GOLD_N(GOLD_MAYA_KEYS), GOLD_MAYA_TABS, GOLD_N(GOLD_MAYA_TABS) },
    { "UNREAL", "Unreal Engine", N_("Q/W/E/R ferramentas, F focar, botão direito + W/A/S/D voa, Alt+2/3/4 modos de vista."),
      THEME_UNREAL, NAV_STYLE_FLY, GOLD_UNREAL_KEYS, GOLD_N(GOLD_UNREAL_KEYS), GOLD_UNREAL_TABS, GOLD_N(GOLD_UNREAL_TABS) },
    { "CINEMA4D", "Cinema 4D", N_("E/R/T mover, rotacionar, escalar; F1–F4 vistas; Shift+C comandos; Alt + mouse navega."),
      THEME_CINEMA4D, NAV_STYLE_ALT, GOLD_CINEMA4D_KEYS, GOLD_N(GOLD_CINEMA4D_KEYS), GOLD_CINEMA4D_TABS, GOLD_N(GOLD_CINEMA4D_TABS) },
    { "HOUDINI", "Houdini", N_("S/T/R/E ferramentas, H/G enquadrar, Tab adiciona, Espaço ou Alt + mouse navega."),
      THEME_HOUDINI, NAV_STYLE_HOUDINI, GOLD_HOUDINI_KEYS, GOLD_N(GOLD_HOUDINI_KEYS), GOLD_HOUDINI_TABS, GOLD_N(GOLD_HOUDINI_TABS) },
    { "SFM", "Source Filmmaker", N_("Q/W/E/R ferramentas, F2/F3 editores de animação, botão direito + W/A/S/D voa."),
      THEME_SFM, NAV_STYLE_FLY, GOLD_SFM_KEYS, GOLD_N(GOLD_SFM_KEYS), GOLD_SFM_TABS, GOLD_N(GOLD_SFM_TABS) },
};

