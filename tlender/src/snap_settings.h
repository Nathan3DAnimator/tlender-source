// Blender's snapping settings (Shift+Tab, the magnet popover), kept on the scene (Scene.snap, .tlend v29); the search
// is in snap.h.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum SnapElement {
    SNAP_INCREMENT = 1, SNAP_VERTEX = 2, SNAP_EDGE = 4, SNAP_EDGE_MID = 8, SNAP_FACE = 16, SNAP_PERP = 32
} SnapElement;
typedef enum SnapTarget { SNAP_CLOSEST = 0, SNAP_CENTER, SNAP_MEDIAN, SNAP_ACTIVE } SnapTarget;
typedef struct SnapSettings {
    bool on;           // Shift+Tab (Ctrl during a transform inverts it)
    uint8_t elements;  // SnapElement bits (Blender's default: Increment)
    uint8_t target;    // SnapTarget: which point of the selection goes to the target (Blender's "Snap Base")
    bool align_rot;    // rotate objects to the target face's normal
    bool backface;     // skip faces seen from behind
    bool self;         // Edit Mode: snap to the edited mesh's own other elements (Blender's Snap to Same Target)
    float increment;   // grid step of Increment (meters)
} SnapSettings;
void snap_settings_default(SnapSettings* s);
