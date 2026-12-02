// Exports a Tlender scene to a Blender .blend file written for a chosen Blender version.
//
// Each target version is written in that version's own native layout (its SDNA, header format, mesh/action/node
// storage), so the file opens in that Blender without versioning. Data Blender has no place for (animation layers,
// AnimGraph, auto-rig marks...) is baked or kept as custom properties, and counted in the report.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "scene.h"

typedef struct BlendTarget {
    int version;       // BLENDER_FILE_VERSION of the target: 503 = Blender 5.3
    const char* label; // "Blender 5.3"
    bool lts;          // Long Term Support release
    const char* notes; // msgid (Portuguese, shown through TR) on what this target changes or cannot hold; "" if nothing
} BlendTarget;

// Supported targets, newest first.
int blend_export_target_count(void);
const BlendTarget* blend_export_target(int index);
int blend_export_target_find(int version); // index, or -1
int blend_export_default_target(void);     // index of the default target (the newest stable one)

typedef struct BlendExportOptions {
    int target_version;    // BlendTarget.version
    bool selected_only;    // only the selected objects (plus the armatures their modifiers use)
    bool materials;        // materials with their node trees, and image paths
    bool animation;        // actions, F-curves, drivers, timeline markers
    bool bake_layers;      // animation layers and AnimGraph baked into one action per object
    bool relative_paths;   // image paths relative to the .blend ("//textures/a.png")
    bool scene_settings;   // render, world, frame range, active camera
} BlendExportOptions;

void blend_export_options_default(BlendExportOptions* o);

typedef struct BlendExportReport {
    int target_version;
    int objects, meshes, materials, images, armatures, bones, actions, fcurves, cameras, lights;
    int baked_objects;     // objects whose layers/AnimGraph were baked
    int nla_strips;        // NLA strips written (the tracks' and the layers written as strips)
    int clips;             // movie clips written with their tracking and solved cameras
    int approx_cameras;    // panoramas the target version doesn't have (Central Cylindrical before 4.2: equirectangular)
    int shot_markers;      // the shots' cut written as markers bound to cameras (Blender has no shots)
    int shape_keys;        // shape keys written (Key blocks of the meshes)
    int skipped;           // items the target cannot hold (see warnings)
    char warnings[1024];   // translated text, one item per line ("" if none)
    double seconds;
    int curves;
    int rigid_bodies, rigid_constraints; // the Rigid Body World (blend_export_rigid.c)
    int hair_systems;      // hairs written as Hair particle systems (blend_export_hair.c)
} BlendExportReport;

// Writes `path` (atomically). The scene may be evaluated while baking but is left as it was. Returns false with a
// translated message in err.
bool blend_export_file(Scene* s, const char* path, const BlendExportOptions* opt, BlendExportReport* rep, char* err,
                       size_t err_cap);
