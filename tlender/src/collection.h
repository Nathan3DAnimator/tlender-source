// Collections (Blender's): a tree of named groups of objects in the scene. Item 0 is the Scene Collection (the root,
// Blender's master collection: no name to edit, can't be removed); every other collection has a parent and keeps the
// order of its siblings in the array. An object may be linked to any number of collections (CollLink, in link order:
// the order of a collection's objects). Each collection has the flags of its view layer (Exclude, the eye) and its own
// (Disable in Viewports, Disable in Renders, Disable Selection) and a color tag. An empty can instance a collection
// (Object.instance_collection): its objects are drawn and rendered at the empty, moved by the collection's instance
// offset.
//
// The data is plain arrays (copied by value for the undo). Object.visible is the viewport visibility every drawing and
// picking code reads: scene_colls_update makes it from the object's own eye (Object.hide) and its collections, so code
// that hides an object sets Object.hide (object_set_hidden), never Object.visible. Objects linked to no collection
// belong to the Scene Collection.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

struct Scene;

#define TL_COLL_NAME_LEN 64
#define TL_COLL_MAX_DEPTH 64
#define TL_COLL_INSTANCE_DEPTH 8 // collections instancing collections, at most this deep

// Blender's color_tag: NONE and COLOR_01..08
typedef enum CollColor { COLL_COLOR_NONE = -1, COLL_COLOR_COUNT = 8 } CollColor;

typedef struct Collection {
    char name[TL_COLL_NAME_LEN];
    int parent;           // index of the parent collection, -1 for the Scene Collection
    int8_t color;         // CollColor: -1 none, 0..7 Blender's COLOR_01..08
    bool exclude;         // the view layer's Exclude checkbox: out of the scene (not drawn, not rendered, not simulated)
    bool hide;            // the view layer's eye (Hide in Viewport): hidden in the viewport
    bool hide_viewport;   // Disable in Viewports (the monitor): hidden in every viewport
    bool hide_render;     // Disable in Renders (the camera)
    bool hide_select;     // Disable Selection (the arrow)
    bool expanded;        // open in the Outliner
    bool selected;        // selected in the Outliner (its operations: delete, duplicate, drag)
    vec3 instance_offset; // Blender's instance_offset: the point that lands on the instancing empty
} Collection;

typedef struct CollLink {
    int collection;
    int object;
} CollLink;

typedef struct SceneCollections {
    Collection* items;    // [0] = the Scene Collection (made on first use)
    int count, cap;
    CollLink* links;      // object memberships, in link order
    int link_count, link_cap;
    int active;           // where new objects go (Blender's active collection of the view layer)
    uint32_t revision;    // bumped by every change through these functions
} SceneCollections;

// Effective flags of one collection (its own and its parents'): scene_colls_flags
typedef enum CollFlag {
    COLLF_EXCLUDED = 1,     // excluded itself or under an excluded parent
    COLLF_HIDDEN = 2,       // hidden in the viewport (eye or monitor, own or of a parent)
    COLLF_NO_RENDER = 4,
    COLLF_NO_SELECT = 8,
} CollFlag;

// --- Data ------------------------------------------------------------------------------------------------------------
void colls_free(SceneCollections* c);
bool colls_copy(SceneCollections* dst, const SceneCollections* src); // deep (undo); false without memory
// The Scene Collection exists (an empty scene has none until used). False without memory.
bool scene_colls_ensure(struct Scene* s);
// The scene of a startup file: the Scene Collection and "Collection" (active) holding every object.
bool scene_colls_default(struct Scene* s);
// A new collection under parent (-1 or 0: the Scene Collection) named after base (unique, as Blender's "Collection",
// "Collection.001"). Returns its index, -1 without memory.
int scene_coll_new(struct Scene* s, int parent, const char* base);
// Blender's Delete: its objects that are in no other collection and its children move to its parent. The Scene
// Collection can't be removed.
void scene_coll_remove(struct Scene* s, int c);
// Blender's Delete Hierarchy: the collection, its children and every object only in them (the objects are selected
// for the caller to delete; returns how many were selected).
int scene_coll_select_hierarchy_objects(struct Scene* s, int c);
void scene_coll_rename(struct Scene* s, int c, const char* name);
int scene_coll_find(const struct Scene* s, const char* name); // index, -1
const char* scene_coll_name(const struct Scene* s, int c);     // "" when out of range
// Moves collection c under parent, before sibling `before` (-1: last). False when it would make a cycle.
bool scene_coll_move(struct Scene* s, int c, int parent, int before);
bool scene_coll_is_ancestor(const struct Scene* s, int ancestor, int c); // ancestor == c counts
int scene_coll_depth(const struct Scene* s, int c);
// Children of c in order: count (out may be NULL)
int scene_coll_children(const struct Scene* s, int c, int* out, int cap);

// --- Objects ---------------------------------------------------------------------------------------------------------
bool scene_coll_link(struct Scene* s, int c, int object);      // Link to Collection (Shift+M): no duplicates
void scene_coll_unlink(struct Scene* s, int c, int object);    // the object stays in the Scene Collection if in no other
bool scene_coll_move_object(struct Scene* s, int object, int c); // Move to Collection (M): only in c afterwards
bool scene_coll_has(const struct Scene* s, int c, int object); // linked directly
// Objects of c in link order (recursive: and of its children, depth first, each object once). Returns the count (out
// may be NULL, at most cap written).
int scene_coll_objects(const struct Scene* s, int c, bool recursive, int* out, int cap);
// The collections an object is linked to: count (out may be NULL). An object in none counts the Scene Collection.
int scene_object_colls(const struct Scene* s, int object, int* out, int cap);
// A new object goes to the active collection (scene_new_object calls it).
void scene_colls_object_added(struct Scene* s, int object);
// Upkeep: objects removed (remap old -> new, -1 gone) and duplicated (copy_of[old] = the copy, -1): the copies join
// their originals' collections.
void scene_colls_objects_removed(struct Scene* s, const int* remap, int old_count);
void scene_colls_objects_duplicated(struct Scene* s, const int* copy_of, int count);

// --- Visibility ------------------------------------------------------------------------------------------------------
uint8_t scene_coll_flags(const struct Scene* s, int c); // CollFlag
// Object.visible, Object.coll_hide_render and Object.coll_hide_select from the objects' own flags and their
// collections (an object is shown when one of its collections shows it). O(objects + links + collections); cheap
// enough every frame (scene_evaluate calls it).
void scene_colls_update(struct Scene* s);
// Hides or shows an object in the viewport (its own eye: Blender's hide_set) and updates the visibility.
void object_set_hidden(struct Scene* s, int object, bool hidden);
// The object is in the view layer (not only in excluded collections)
bool object_in_view_layer(const struct Scene* s, int object);

// --- Instancing (empties with instance_type = collection) -----------------------------------------------------------
typedef struct CollInstance {
    mat4 m;      // the instance's world matrix (object space -> world)
    int object;  // the instanced object (has a mesh)
    int owner;   // the instancing empty
} CollInstance;
// Every collection instance of the scene for the viewport (render false) or the render: the objects with a mesh of the
// instanced collections (and their children), nested instances followed up to TL_COLL_INSTANCE_DEPTH. The instancing
// empty must be visible (and renderable for the render); the instanced objects are drawn even when their collection is
// excluded or hidden (Blender's usual setup). *n gets the count; malloc'd array (NULL when none).
CollInstance* scene_coll_instances(const struct Scene* s, bool render, int* n);
// The instance matrices of one collection placed by `world` (the same rules), appended to *out (grown): count added.
int scene_coll_instance_into(const struct Scene* s, int c, mat4 world, bool render, CollInstance** out, int* n, int* cap,
                             int owner, int depth);
// The collection's objects bounds in its own space (minus the instance offset), for the empty's drawing. False if empty.
bool scene_coll_bounds(const struct Scene* s, int c, vec3* lo, vec3* hi);
// Upkeep of the collection references (Object.instance_collection, particles, hair) when collection c goes (remap old
// -> new; called by scene_coll_remove).
void scene_colls_removed(struct Scene* s, const int* remap, int old_count);

// The color of a tag (Blender's theme colors of the collection tags), rgb 0..1
void coll_color_rgb(int tag, float rgb[3]);

// Appends the collections of src (an imported scene, its objects already appended to dst from index base) under dst's
// active collection: the tree, the links of the objects (those only in src's Scene Collection stay in the active one)
// and the instancing empties' collections.
void scene_colls_merge(struct Scene* dst, const struct Scene* src, int base);

// --- Outliner operations ---------------------------------------------------------------------------------------------
// The restriction columns of the Outliner (Blender's): the view layer's Exclude and eye, and the collection's Disable
// Selection, Disable in Viewports and Disable in Renders. "Set" means restricted (excluded, hidden, disabled).
typedef enum CollRestrict { COLLR_EXCLUDE = 0, COLLR_SELECT, COLLR_HIDE, COLLR_VIEWPORT, COLLR_RENDER, COLLR_COUNT } CollRestrict;
bool* coll_restrict_flag(struct Collection* c, int r); // the field of a column (NULL out of range)
// Shift+click on a column: c and every collection under it get the value.
void scene_coll_restrict_recursive(struct Scene* s, int c, int r, bool value);
// Ctrl+click on a column (Blender's isolate): c, its parents and its children unrestricted, every other collection
// restricted. Clicking again on an isolated one (everything else restricted) unrestricts everything. Returns the
// collections changed.
int scene_coll_restrict_isolate(struct Scene* s, int c, int r);
// Ctrl+click on an object's eye: the other objects of the view layer hidden, this one shown (again: all shown).
int scene_object_isolate(struct Scene* s, int object);
// Blender's Duplicate Linked of a collection: a copy of c and of its children right after it (names made unique,
// flags and color copied) holding the same objects. Returns the copy's index, -1 without memory.
int scene_coll_duplicate_linked(struct Scene* s, int c);
// Opens or closes c and (recursive) every collection under it in the Outliner (Shift+click on the arrow).
void scene_coll_expand(struct Scene* s, int c, bool open, bool recursive);
// The Outliner's selection of collections (Collection.selected)
void scene_coll_select_all(struct Scene* s, bool select);
int scene_coll_selected_count(const struct Scene* s);
// The Outliner's search: every word of filter in name, ignoring case (empty filter: everything matches).
bool coll_name_matches(const char* name, const char* filter);

// Box selection in the Outliner (drag on the empty space, or B): the rows as drawn (an object or a collection and
// its vertical extent, any unit) and the box's vertical extent. COLL_BOX_SET replaces the selection (objects only
// with objects_ok: the Object Mode), ADD adds (Shift), SUB removes (Ctrl). The Scene Collection and objects that
// can't be selected (hidden, a collection not selectable) are left out. Returns how many rows the box touched.
typedef struct OutlinerBoxRow {
    int collection, object; // one of them is >= 0
    float y0, y1;
} OutlinerBoxRow;
enum { COLL_BOX_SET = 0, COLL_BOX_ADD, COLL_BOX_SUB };
int scene_outliner_box_select(struct Scene* s, const OutlinerBoxRow* rows, int n, float y0, float y1, int op,
                              bool objects_ok);
// Shift+click in the Outliner (Blender's range select): the object rows between the anchor and object, in display
// order (rows), become selected, hidden and unselectable ones too (the Outliner selects what it lists); extend
// (Ctrl+Shift) keeps the rest of the selection, else it is cleared. object becomes the active one. False when the
// anchor or the object isn't among the rows.
bool scene_outliner_range_select(struct Scene* s, const int* rows, int n, int anchor, int object, bool extend);
