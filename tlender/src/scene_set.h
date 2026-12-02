// Several scenes in one file (Blender's bpy.data.scenes, the Scene selector of the top bar).
//
// The live scene is the one being shown and edited (App.scene, or any Scene a test makes); it owns the SceneSet of
// its file (Scene.scenes, NULL while the file has one scene: such a file saves byte for byte as before). Every other
// scene of the file is *parked*: its whole data waits in memory, untouched. Nothing of a parked scene is evaluated,
// simulated, drawn or kept on the GPU (no meshes uploaded, no BVH, no render job): it costs only its CPU memory, and
// switching to it is moving a struct (scene_set_switch, a few ms whatever its size; the app then uploads what the
// view shows).
//
// A Linked Copy (Blender's Scene > New > Linked Copy) shares the objects, meshes, materials, collections and their
// animation with the scene it came from: only the scene's own settings are its own (SCENE_SETTINGS below: render,
// World, frame range, view layers, compositor, sequencer, markers, shots, takes, the 3D cursor, the rain and the
// embedded scenes). A Full Copy duplicates everything; New (empty) starts from nothing with the settings copied.
//
// Embedded scenes (scene_embed.h) refer to the scenes by uid, so renaming one never breaks them.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Scene;

#define TL_SCENE_NAME_LEN 64
#define TL_MAX_SCENES 64

typedef enum SceneNewKind {
    SCENE_NEW_EMPTY = 0,  // New: an empty scene, the settings copied (Blender's "New" copies the render settings)
    SCENE_NEW_SETTINGS,   // Copy Settings: empty, every setting copied (Blender's "Copy Settings")
    SCENE_NEW_LINKED,     // Linked Copy: the same objects, its own settings
    SCENE_NEW_FULL,       // Full Copy: a copy of everything
    SCENE_NEW_COUNT
} SceneNewKind;

typedef struct SceneSlot {
    char name[TL_SCENE_NAME_LEN];
    uint32_t uid;          // stable id (embeds, the file)
    uint32_t share;        // a Linked Copy: the uid of the scene whose data it shows (0: its own data)
    struct Scene* parked;  // while not live: its data (owner of its content) or only its settings (its content is
                           // live or owned by another slot); NULL for the live scene
    uint32_t switches;     // statistics: how many times it was entered
} SceneSlot;

typedef struct SceneSet {
    SceneSlot* slots;
    int count, cap;
    int active;            // the slot of the live scene
    uint32_t next_uid;
    // The last switch, measured (scene_set_switch): its time and how many objects / meshes moved in and out
    double switch_ms;
    int switch_objects_in, switch_meshes_in;
} SceneSet;

// --- The set of the live scene ---------------------------------------------------------------------------------------
// The live scene's set, made on first use with one slot ("Scene") for the live scene itself. NULL without memory.
SceneSet* scene_set_ensure(struct Scene* live);
void scene_set_free(SceneSet* set);         // every parked scene too (scene_clear of the live scene calls it)
int scene_set_count(const struct Scene* live); // 1 without a set
const char* scene_set_active_name(const struct Scene* live); // "Scene" without a set
int scene_set_find(const SceneSet* set, const char* name);   // slot index, -1
int scene_set_find_uid(const SceneSet* set, uint32_t uid);   // slot index, -1
uint32_t scene_set_active_uid(const struct Scene* live);     // 0 without a set
// The slot whose content a slot shows (itself, or the owner of a Linked Copy).
int scene_set_owner(const SceneSet* set, int slot);
// Two slots show the same objects (a scene and its Linked Copies).
bool scene_set_same_content(const SceneSet* set, int a, int b);
// The data of a slot as it is now, read only: the live scene for the active slot and for a slot sharing its content
// (with the live scene's settings), else the parked scene of its content's owner. NULL when out of range.
const struct Scene* scene_set_content(const struct Scene* live, int slot);
// A free name from a base ("Scene" -> "Scene.001"). out: TL_SCENE_NAME_LEN.
void scene_set_unique_name(const SceneSet* set, const char* base, char* out);

// --- Operations ------------------------------------------------------------------------------------------------------
// A new scene made from the live one (SceneNewKind), parked. Returns its slot, -1 without memory / at the limit.
// A Full Copy goes through the .tlend writer and reader (every kind of data, the same as saving and opening).
int scene_set_new(struct Scene* live, int kind, const char* name);
// Renames a slot (made unique). Embeds follow by uid.
void scene_set_rename(struct Scene* live, int slot, const char* name);
// Removes a parked slot: its data goes (a scene whose content Linked Copies share hands it to the first of them,
// which becomes its owner). The live scene can't be removed: switch first. False when it can't.
bool scene_set_remove(struct Scene* live, int slot);
// Makes `slot` the live scene: the live one is parked (its runtime caches, the ones kept apart by the scene's
// address, are dropped: unbaked simulations start again when it comes back) and the other one moves in. Between a scene
// and its Linked Copies only the settings move. The caller releases the GPU data of the scene going out first (the
// app: renderer_release_mesh of every mesh, the viewport renders) and evaluates the scene coming in. False when
// `slot` is the live one or out of range.
bool scene_set_switch(struct Scene* live, int slot);
// Moves a parked scene's slot in the list (the selector's order).
void scene_set_move(struct Scene* live, int from, int to);

// --- Settings -------------------------------------------------------------------------------------------------------
// Swaps the per-scene settings of two scenes (the fields a Linked Copy has of its own, listed at the top). Pointers
// move with them (each scene keeps owning what it holds after the swap).
void scene_settings_swap(struct Scene* a, struct Scene* b);
// Copies the settings of src into dst (deep: dst's previous settings are freed). False without memory (dst keeps
// what it could copy; every pointer stays valid).
bool scene_settings_copy(struct Scene* dst, const struct Scene* src);
// Frees what the settings own and resets them to a new scene's (scene_init_empty).
void scene_settings_free(struct Scene* s);
// The scene keeps only its settings: every object, mesh, material... freed (a Linked Copy's parked data).
void scene_strip_content(struct Scene* s);
// Drops the runtime kept apart by the scene's address (simulations, rain, crowds, volumes' files...): what a scene
// leaving that address must do. Its data stays.
void scene_runtime_drop(struct Scene* s);
// A deep copy of a scene through the .tlend writer and reader (a temporary file in the configuration folder; a
// missing folder: the system's temporary folder). The copy has no set. False with the reason in err.
bool scene_deep_copy(const struct Scene* src, struct Scene* dst, char* err, size_t err_cap);
// Moves another file's scenes into the live scene's file as parked scenes: `other` (a heap scene, its live one, named
// other_name) and every scene of its set; their Linked Copies and embeds follow the new uids. other is taken (freed or
// parked). Returns how many scenes came in (0: none, other freed).
int scene_set_adopt(struct Scene* live, struct Scene* other, const char* other_name);
