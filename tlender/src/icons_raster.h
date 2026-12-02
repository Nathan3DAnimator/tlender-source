// Tlender's own vector icons (drawn for this project, no third-party artwork) and their rasterizer.
// Every icon is a tiny drawing program on a 16x16 grid; it is rasterized with 4x4 supersampling at the
// exact pixel size the UI needs, so icons stay sharp at any DPI or interface scale.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TL_ICON_LIST(X)                                                                                                \
    X(NONE) X(TLENDER) X(DISCLOSURE_RIGHT) X(DISCLOSURE_DOWN) X(DROPDOWN) X(CHECK) X(CLOSE) X(ADD) X(TRASH)            \
    X(DUPLICATE) X(UNDO) X(REDO) X(FILE_NEW) X(FILE_OPEN) X(FILE_SAVE) X(QUIT) X(PREFERENCES) X(RENDER)                \
    X(OUTPUT) X(SCENE) X(WORLD) X(OBJECT) X(MODIFIER) X(MESH) X(CAMERA) X(LIGHT) X(COLLECTION) X(EYE_OPEN)            \
    X(EYE_CLOSED) X(CURSOR) X(PLAY) X(PAUSE) X(JUMP_START) X(JUMP_END) X(PREV_KEY) X(NEXT_KEY) X(REC) X(KEYFRAME)      \
    X(KEYFRAME_FILLED) X(VERTEX_SEL) X(EDGE_SEL) X(FACE_SEL) X(EDIT_MODE) X(TOOL_SELECT) X(TOOL_MOVE)                  \
    X(TOOL_ROTATE) X(TOOL_SCALE) X(TOOL_TRANSFORM) X(TOOL_EXTRUDE) X(ZOOM) X(HAND) X(GRID) X(PERSPECTIVE) X(XRAY)      \
    X(SHADING_SOLID)                                                                                                   \
    X(SHADING_WIRE) X(SHADING_MATERIAL) X(SHADING_RENDERED) X(EDITOR_OUTLINER) X(EDITOR_PROPERTIES)                    \
    X(EDITOR_TIMELINE) X(EDITOR_NODE) X(EDITOR_IMAGE) X(MONITOR) X(WINDOW) X(KEYBOARD) X(MOUSE) X(MOUSE_LMB)           \
    X(MOUSE_MMB) X(MOUSE_RMB) X(HELP) X(INFO) X(FILM) X(STOP) X(FULLSCREEN) X(WARNING) X(LOOP) X(MATERIAL)             \
    X(PALETTE) X(VIEW_SELECTED) X(ARMATURE) X(BONE) X(EMPTY) X(VGROUP) X(SHAPEKEY) X(LOCKED) X(UNLOCKED) X(PIN)     \
    X(TRIA_UP) X(TRIA_DOWN) X(POSE) X(BRUSH) X(EDITOR_DOPESHEET)                                                      \
    X(EDITOR_GRAPH) X(EDITOR_ANIMGRAPH) X(ANIM_LAYERS) X(PICKER) X(CONSTRAINT) X(ONION) X(MOTION_PATH)                  \
    X(MIRROR_X) X(IMPORT) X(EXPORT) X(STAR) X(PIVOT_BOUNDS) X(PIVOT_INDIVIDUAL) X(PIVOT_MEDIAN) X(PIVOT_ACTIVE)                \
    X(ORIENT_GLOBAL) X(ORIENT_LOCAL) X(ORIENT_NORMAL) X(ORIENT_GIMBAL) X(ORIENT_PARENT) X(MERGE) X(AUTOMERGE) X(CURVE) \
    X(HS_BEVEL) X(HS_INSET) X(HS_LOOPCUT) X(HS_KNIFE) X(HS_BRIDGE) X(HS_SPIN) X(HS_POKE) X(HS_SLIDE) X(HS_SHRINK)         \
    X(HS_CREASE) X(HS_SNAP) X(HS_CIRCLE) X(HS_GRIDFILL) X(HS_DISSOLVE) X(HS_RIP) X(HS_BISECT) X(HS_SUBDIV)          \
    X(MT_EXTRUDE_NORMALS) X(MT_EXTRUDE_INDIV) X(MT_EXTRUDE_CURSOR) X(MT_OFFSET_LOOP) X(MT_POLYBUILD) X(MT_SMOOTH)      \
    X(MT_RANDOMIZE) X(MT_VERT_SLIDE) X(MT_PUSH_PULL) X(MT_SHEAR) X(MT_TO_SPHERE) X(MT_RIP_EDGE)                        \
    X(OVERLAY) X(GIZMO) X(PARTICLES) X(FORCE_FIELD) X(PHYSICS) X(WIND)                                                \
    X(RT_DRAW) X(RT_STRIPS) X(RT_CONTOURS) X(RT_STROKES) X(RT_TWEAK) X(RT_RELAX) X(RT_GUIDE) X(RT_PATCH) X(RT_AUTO)    \
    X(RT_PROJECT)                                                                                                     \
    X(SC_SCULPT) X(SC_DRAW) X(SC_DRAW_SHARP) X(SC_CLAY) X(SC_CLAY_STRIPS) X(SC_CLAY_THUMB) X(SC_LAYER) X(SC_INFLATE)   \
    X(SC_BLOB) X(SC_CREASE) X(SC_SMOOTH) X(SC_FLATTEN) X(SC_FILL) X(SC_SCRAPE) X(SC_MULTIPLANE) X(SC_PINCH)            \
    X(SC_ELASTIC) X(SC_SNAKE_HOOK) X(SC_THUMB) X(SC_NUDGE) X(SC_SLIDE_RELAX) X(SC_BOUNDARY) X(SC_CLOTH) X(SC_SIMPLIFY) \
    X(SC_MASK) X(SC_FACE_SETS) X(SC_DISP_ERASER) X(SC_DISP_SMEAR) X(SC_TOPOLOGY) X(SC_BOX) X(SC_LASSO) X(SC_HIDE)      \
    X(SC_TRIM) X(SC_LINE) X(SC_FILTER) X(SC_DYNTOPO) X(SC_REMESH) X(SC_MULTIRES)                                                       \
    X(HAIR) X(SCATTER) X(HB_COMB) X(HB_DELETE) X(HB_ADD) X(HB_DENSITY) X(HB_SNAKE) X(HB_GROW) X(HB_PINCH) X(HB_PUFF)      \
    X(HB_SMOOTH) X(HB_SLIDE)                                                                                          \
    X(PRIM_PLANE) X(PRIM_CUBE) X(PRIM_UVSPHERE) X(PRIM_ICOSPHERE) X(PRIM_CYLINDER) X(PRIM_CONE) X(PRIM_TORUS)          \
    X(CURVE_BEZIER) X(CURVE_BCIRCLE) X(CURVE_NURBS) X(CURVE_NCIRCLE) X(CURVE_PATH)                                      \
    X(LIGHT_POINT) X(LIGHT_SUN) X(LIGHT_SPOT) X(LIGHT_AREA) X(HAIR_FUR) X(HAIR_LONG)                                   \
    X(FORCE_VORTEX) X(FORCE_MAGNETIC) X(FORCE_HARMONIC) X(FORCE_CHARGE) X(FORCE_LENNARDJ) X(FORCE_TURBULENCE)         \
    X(FORCE_DRAG)                                                                                                     \
    X(CON_IK) X(CON_SPLINEIK) X(CON_LOCLIKE) X(CON_ROTLIKE) X(CON_SIZELIKE) X(CON_TRANSLIKE) X(CON_TRACKTO)            \
    X(CON_LOCKTRACK) X(CON_STRETCHTO) X(CON_LOCLIMIT) X(CON_ROTLIMIT) X(CON_SIZELIMIT) X(CON_DISTLIMIT) X(CON_SAMEVOL) \
    X(CON_CHILDOF) X(CON_TRANSFORM) X(CON_ACTION) \
    X(COLL_INSTANCE) X(CHECKBOX_ON) X(CHECKBOX_OFF) X(SELECT_ON) X(SELECT_OFF) X(RENDER_ON) X(RENDER_OFF) \
    X(COLLIDE) \
    X(AS_BROWSER) X(AS_FOLDER) X(AS_FOLDER_OPEN) X(AS_FILTER) X(AS_GRID) X(AS_LIST) X(AS_LIBRARY) X(AS_HDRI)                                \
    X(TP_TEXTURING) X(TP_PAINT) X(TP_ERASER) X(TP_PROJECTION) X(TP_POLYFILL) X(TP_SMUDGE) X(TP_CLONE) X(TP_PICKER)      \
    X(TP_LAYER_PAINT) X(TP_LAYER_FILL) X(TP_FOLDER) X(TP_INSTANCE) X(TP_MASK) X(TP_EFFECT) X(TP_GENERATOR) X(TP_FILTER) \
    X(TP_LEVELS) X(TP_COLOR_SELECT) X(TP_ANCHOR) X(TP_SMART_MATERIAL) X(TP_SMART_MASK) X(TP_ALPHA) X(TP_SHELF)          \
    X(TP_TEX2D) X(TP_BAKE) X(TP_EXPORT) X(TP_SYMMETRY) X(TP_TEXSET)                                                   \
    X(LIQUID) X(LQ_DOMAIN) X(LQ_FLOW) X(LQ_EFFECTOR) X(LQ_DRAIN) X(LQ_WAVE)                                         \
    X(RB_BODY) X(RB_PASSIVE) X(RB_CONSTRAINT) X(RB_CHAIN) X(RB_DOMINO) X(RB_WORLD) X(RB_BALL) \
    X(TERRAIN) X(TERRAIN_SAND) X(TERRAIN_MUD) X(TERRAIN_SNOW) X(TERRAIN_TRAIL) X(TERRAIN_CREATURE) \
    X(DS_FRACTURE) X(DS_GLASS) X(DS_WOOD) X(DS_GLUE) X(DS_BREAK_HERE) X(DS_EXPLODE) X(FL_TREE) X(FL_BUSH) X(FL_GRASS) \
    X(SIM_SMOKE) X(SIM_FIRE) X(SIM_EXPLOSION) X(VOLUME) X(SMOKE_DOMAIN) X(SMOKE_EMITTER) X(SMOKE_COLLIDER) \
    X(CLOTH) X(SOFTBODY) X(ROPE) \
    X(GRASS_FIELD) X(GRASS_WIND) \
    X(LT_LIGHTING) X(LT_HIGHLIGHT) X(LT_DIFFUSE) X(LT_AIM) X(LT_ORBIT) X(LT_SOLO) X(LT_RIG) X(LT_IES) X(LT_GOBO) X(LT_PORTAL) \
    X(LT_FALSECOLOR) X(LT_MIXER) X(LT_LINK) X(LT_SOFTBOX) X(LT_TEMPERATURE) \
    X(COMPOSITOR) \
    /* interface (the Outliner) */ X(MONITOR_OFF) X(COLL_NEW) \
    /* reports (session I) */ X(BUG) \
    /* audio and the sequencer (sequencer.h) */ X(SEQUENCER) X(SOUND) X(SPEAKER) X(SPEAKER_OFF) X(SEQ_CUT) X(WAVEFORM) X(SOLO) \
    /* camera (camera.h) */ X(CAM_FOCUS) X(CAM_APERTURE) X(CAM_EYEDROPPER) X(CAM_GUIDES) X(CAM_SENSOR) X(CAM_PANO) X(CAM_ORTHO) \
    /* rigging (session A2: the face, the rig panel) */ X(RIG_FACE) X(RIG_PANEL) X(FACE_CTRL) X(FACE_MARKER) X(FACE_KEYS) \
    /* animation timeline (A1) */ X(ANIM_TIMELINE) X(REFRESH) X(PLAYBLAST) \
    /* pipeline (P2, pipeline.h) */ X(PIPE_LINK) X(PIPE_RELOAD) X(PIPE_LAYERS) \
    /* burning, the wet layer and the terrain splashes (S4) */ X(BURN) X(BURN_PAPER) X(WET_LAYER) X(TERRAIN_SPLASH) \
    /* simulation nodes (S2, simnodes.h) */ X(SIMNODES) \
    /* motion tracking (T1, movieclip.h) */ X(CLIP) X(TRACKER) X(TRACK_SOLVE) X(TRACK_AUTO) X(TRACK_RECON) X(RENDER_LAYERS) \
    /* rotoscoping (T2, mask.h) */ X(ROTO) X(ROTO_BEZIER) X(ROTO_BSPLINE) X(ROTO_FEATHER) X(ROTO_TRACK) X(ROTO_AUTO) X(ROTO_KEY) \
    /* sky and rain (R3: sky.h, rain.h) */ X(SKY) X(SKY_SUN) X(SKY_MOON) X(SKY_CLOUDS) X(RAIN) X(RAIN_DROP) X(RAIN_PUDDLE) \
    /* bone simulation (0.10, rigphys.h) */ X(BONE_SIM) \
    /* the Animation Timeline's toolbar (0.19) */ X(ATL_NUDGE_L) X(ATL_NUDGE_R) X(ATL_SMART_KEY) X(ATL_INB_ADD) X(ATL_INB_REMOVE) \
    X(ATL_REDUCE) X(ATL_STEPS) X(ATL_EULER) X(ATL_RETIME) X(ATL_STAGGER) X(ATL_OVERLAP) X(POSE_PASTE) X(POSE_PASTE_MIRROR) \
    X(LOC_BAKE) X(MARKER) X(MARKER_CHAR) \
    /* voxel fluids (voxel_fluid.h) */ X(VOX_LIQUID) X(VOX_GAS) X(VOX_SOURCE) X(VOX_OBSTACLE) \
    /* modeling and topology in two tones (MR-A, icons_modeling.inc; modeling_icons.h maps the tools to them) */ \
    X(EDITOR_NLA) X(MT_EXTRUDE_VERTS) X(MT_BEVEL_VERTS) X(MT_BEVEL_WEIGHT) X(MT_RING_CONNECT) X(MT_VERT_CONNECT) X(MT_FILL) \
    X(MT_TRIANGULATE) X(MT_TRIS_TO_QUADS) X(MT_SPLIT) X(MT_DISSOLVE_VERTS) X(MT_DISSOLVE_EDGES) X(MT_DISSOLVE_FACES) \
    X(MT_LT_RELAX) X(MT_LT_SPACE) X(MT_LT_FLATTEN) X(MT_EDGE_FLOW) X(MT_NORMALS) X(MT_FLIP_NORMALS) X(MT_RECALC_OUT) \
    X(MT_RECALC_IN) X(MT_FACE_STRENGTH) X(MT_SEP_SELECTED) X(MT_SEP_MATERIAL) X(MT_SEP_LOOSE) X(MT_SEL_MORE) X(MT_SEL_LESS) \
    X(MT_SEL_LINKED) X(MT_SEL_SHARP) X(MT_SEL_FLAT) X(MT_SEL_CHECKER) X(MT_SEL_SIMILAR) X(MT_SEL_LOOP) X(MT_SEL_RING) \
    X(MT_SEL_REGION) X(MT_SEL_BOUNDARY) X(MT_SEAM) X(MT_SEAM_CLEAR) X(MT_SHARP) X(MT_SHARP_CLEAR) X(MT_SHADE_SMOOTH) \
    X(MT_SHADE_FLAT) X(MT_MERGE_CENTER) X(MT_MERGE_CURSOR) X(MT_MERGE_COLLAPSE) X(MT_MERGE_FIRST) X(MT_MERGE_LAST) \
    X(MT_MERGE_DISTANCE) X(MT_MERGE_DIST_LIVE) X(MT_JOIN) X(MT_MERGE_MESHES) X(MT_BOOL_DIFF) X(MT_BOOL_UNION) \
    X(MT_BOOL_INTERSECT) X(MT_BOOL_SLICE) X(MT_BOXCUT) X(MT_MOD_MIRROR) X(MT_MOD_BEVEL) X(MT_MOD_SOLIDIFY) X(MT_MOD_ARRAY) \
    X(MT_MOD_SUBSURF) X(MT_MOD_WNORMAL) X(RT_RELAX_SEL) X(RT_MIRROR) \
    /* the new tools of the modeling review (MR-C cuts and topology, MR-D chamfers and deformation), drawn by MR-A */ \
    X(MT_MULTICUT) X(MT_CLOSE_HOLE) X(MT_STITCH) X(MT_TARGET_WELD) X(MT_CONNECT) X(MT_SMART_EXTRUDE) X(MT_QUAD_CHAMFER) \
    X(MT_UNBEVEL) X(MT_FILLET) X(MT_PRESS_PULL) X(MT_FALLOFF_LINEAR) X(MT_FALLOFF_RADIAL) X(MT_TWIST) X(MT_TAPER) \
    X(MT_ACTION_CENTER) X(MT_PIE) \
    /* animation in two tones (MR-A, icons_animation.inc; anim_icons.h maps keys, interpolations... to them) */ \
    X(AN_PLAY) X(AN_PAUSE) X(AN_JUMP_START) X(AN_JUMP_END) X(AN_KEY_PREV) X(AN_KEY_NEXT) X(AN_AUTOKEY) \
    X(AN_PREVIEW_RANGE) X(AN_KEY_INSERT) X(AN_KEY_DELETE) X(AN_KT_KEYFRAME) X(AN_KT_BREAKDOWN) \
    X(AN_KT_MOVING_HOLD) X(AN_KT_EXTREME) X(AN_KT_JITTER) X(AN_KT_GENERATED) X(AN_IP_BEZIER) X(AN_IP_LINEAR) \
    X(AN_IP_CONSTANT) X(AN_IP_SINE) X(AN_IP_QUAD) X(AN_IP_CUBIC) X(AN_IP_QUART) X(AN_IP_QUINT) X(AN_IP_EXPO) \
    X(AN_IP_CIRC) X(AN_IP_BACK) X(AN_IP_BOUNCE) X(AN_IP_ELASTIC) X(AN_EASE_AUTO) X(AN_EASE_IN) X(AN_EASE_OUT) \
    X(AN_EASE_INOUT) X(AN_HD_AUTO_CLAMPED) X(AN_HD_AUTO) X(AN_HD_VECTOR) X(AN_HD_ALIGNED) X(AN_HD_FREE) \
    X(AN_HD_PLATEAU) X(AN_EX_CONSTANT) X(AN_EX_LINEAR) X(AN_EX_CYCLE) X(AN_EX_CYCLE_OFFSET) X(AN_EX_PINGPONG) \
    X(AN_TWEEN) X(AN_BLEND_NEIGHBOR) X(AN_PUSH_POSE) X(AN_EASE_SLIDER) X(AN_TIME_OFFSET) X(AN_POSE_COPY) \
    X(AN_MIRROR_ANIM) X(AN_TEMP_PIVOT) X(AN_LOCATOR) X(AN_AIM_LOCATOR) X(AN_MARKER_FILTER) X(AN_POSE_LIB) \
    X(AN_POSE_MIRROR) X(AN_CHANNEL_SET) \
    /* reserved for the animation review's subchats (AN-B, AN-C, AN-D), drawn by MR-A */ \
    X(AN_SPACE_SWITCH) X(AN_TEMP_SPACE) X(AN_COPY_WORLD) X(AN_PASTE_WORLD) X(AN_STICKY) X(AN_KEYING_GROUP) \
    X(AN_SMART_BAKE) X(AN_DRAWOVER) X(AN_GHOST) X(AN_ARC) X(AN_SPACING) X(AN_COM) X(AN_BALLISTIC) X(AN_PIE) \
    /* AN-D: the drawing tools of the drawover (provisional, one color) */ X(AN_ARROW) X(AN_TEXT) \
    /* the video mocap's tab (MC11, ui_mocap.c) */ X(MOCAP) X(MOCAP_SOURCES) X(MOCAP_SYNC) X(MOCAP_CALIB) X(MOCAP_TRACK) \
    X(MOCAP_CLEAN) X(MOCAP_APPLY) X(MOCAP_WEBCAM) X(MOCAP_PHONE)

#define TL_ICON_ENUM(name) ICON_##name,
typedef enum IconId { TL_ICON_LIST(TL_ICON_ENUM) ICON_COUNT } IconId;
#undef TL_ICON_ENUM

const char* icon_name(IconId id);
// Rasterizes one icon into an 8-bit coverage buffer (size x size pixels, row stride in bytes): both layers of a two-tone
// icon together. Returns the number of non-empty pixels.
int icon_rasterize(IconId id, int size, uint8_t* alpha, int stride);
// Two-tone icons (the modeling tools, icons_modeling.inc): a base layer in the caller's tint (the mesh, the arrows) and
// an accent layer drawn orange (the vertex / edge / face / loop the tool acts on); the base is cleared around the accent.
// icon_rasterize2 writes the two coverages apart (accent NULL: together, as icon_rasterize).
bool icon_has_accent(IconId id);
int icon_rasterize2(IconId id, int size, uint8_t* base, uint8_t* accent, int stride);
// The accent's color (ImGui ABGR) for an icon drawn with tint: orange on dark themes, deep orange on light ones, amber on
// a selected (white-tinted) button; the tint's alpha is kept.
uint32_t icon_accent_color(uint32_t tint);
