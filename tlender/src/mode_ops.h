// The operations behind the header menus of Weight Paint (Weights) and Sculpt Curves (Select, Curves): plan item M7c.
// Pure scene / mesh operations: the caller pushes the undo step and evaluates.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "hair.h"
#include "mesh.h"
#include "scene.h"

// --- Weights (Blender's Weight Paint > Weights; each on one vertex group, returns how many vertices changed) ------
// Normalize: the group's largest weight becomes 1 (the others in proportion).
uint32_t weights_normalize_group(Mesh* m, int group);
// Invert: every vertex's weight w becomes 1 - w (a vertex out of the group gets 1).
uint32_t weights_invert(Mesh* m, int group);
// Clean: the weights at or under `limit` leave the group (group -1: every group).
uint32_t weights_clean(Mesh* m, int group, float limit);
// Quantize: the weights rounded to `steps` levels (1..100).
uint32_t weights_quantize(Mesh* m, int group, int steps);
// Levels: w = (w + offset) * gain, kept in 0..1.
uint32_t weights_levels(Mesh* m, int group, float offset, float gain);
// Smooth: each weight goes `factor` of the way to the mean of its edge neighbours, `iterations` times.
uint32_t weights_smooth(Mesh* m, int group, float factor, int iterations);
// Mirror across X: the group's weights go to the mirrored vertices (found by position within tol). flip_names: into
// the group of the other side's name ("arm.L" <-> "arm.R", made when missing) and that one's come here. *other (may be
// NULL): the other group, `group` itself when the name has no side. unmatched (may be NULL): vertices without a mirror.
uint32_t weights_mirror(Mesh* m, int group, bool flip_names, float tol, int* other, uint32_t* unmatched);
// Set Weight (Blender's paint.weight_set): every vertex gets w.
uint32_t weights_fill(Mesh* m, int group, float w);

// The mesh the Weights operators work on: the active object's, with an active vertex group. NULL otherwise.
Mesh* weights_active_mesh(Scene* s, int* group);

// --- Sculpt Curves (the hair guides' selection, the mask of the grooming brushes) ------------------------------
// action 0 select all, 1 none, 2 invert. Returns how many guides changed.
uint32_t hair_select_all(Hair* h, int action);
// Each guide selected with the chance `ratio`, the others deselected; the same seed gives the same guides.
uint32_t hair_select_random(Hair* h, float ratio, uint32_t seed);
uint32_t hair_selected_count(const Hair* h);
// The active object's hair, NULL.
Hair* hair_active(Scene* s);
