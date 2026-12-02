// Grease Pencil materials (Blender's Material.grease_pencil, MaterialGPencilStyle; plan F7, notas-dev/grease-pencil.md).
// A Grease Pencil material is an ordinary Material (material.h) with is_gpencil set and this POD style embedded: it lives
// in Scene.materials, goes in the object's slots, is copied by material_copy and by undo's struct copy, and is saved on
// the material's "gpmat" line (.tlend v106). Its node tree is kept (every Material has one) but nothing reads it for
// strokes. Owner: the Material (no pointers here, nothing to free).
//
// Core only: solid stroke (Line) and solid fill. Blender's Dots / Squares, textures, gradients and holdout are out.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct Scene;

typedef enum GpStrokeMode { GP_STROKE_LINE = 0 } GpStrokeMode; // Blender's mode LINE (DOTS / BOX out of the core)

typedef struct MaterialGpStyle {
    bool show_stroke;      // Blender's show_stroke (true)
    bool show_fill;        // Blender's show_fill (false)
    uint8_t stroke_mode;   // GpStrokeMode
    float stroke_rgba[4];  // linear, straight alpha (0, 0, 0, 1)
    float fill_rgba[4];    // linear, straight alpha (0.8, 0.8, 0.8, 1)
} MaterialGpStyle;

void material_gp_style_default(MaterialGpStyle* st);
// A new Grease Pencil material named after base (unique), stroke / fill as given (fill NULL: Blender's default, hidden).
// Index in Scene.materials, -1 when full.
int scene_add_gp_material(struct Scene* s, const char* base, const float stroke_rgba[4], const float* fill_rgba);
// The scene's Grease Pencil material with that exact name, -1.
int scene_find_gp_material(const struct Scene* s, const char* name);
