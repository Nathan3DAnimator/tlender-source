// The dangers a crowd runs from (S28a of the plan): fire and water, read from the simulations that already exist
// through the sim.h registry (the instances of the "SMOKE" and "LIQUID" types: their domains' temperature grids and
// liquid levels). A grid over the dangers' ground keeps, per cell, how dangerous it is: 0 nothing, 1 at the edge of a
// dangerous place (the gas as hot as `temperature`, the water as deep as `depth`), growing inside it with the way to
// the nearest safe cell (2 a `distance` in), and fading to 0 over `distance` meters around it, so the agents see it
// coming and its gradient is always the way out. The crowd uses it twice (crowd_sim.c): as an extra cost
// in the navmesh (the paths go around the fire) and as the trigger and the direction of running away.
#pragma once
#include <stdbool.h>

#include "math3d.h"

struct Scene;

typedef struct CrowdHazardSettings {
    bool fire, water;
    float temperature; // the gas's temperature (the smoke solver's units, 1 = a flame) that is dangerous, 0.25
    float depth;       // m of water over the ground that is dangerous, 0.25
    float distance;    // m around the danger from where it is seen, 4
    float height;      // m above the ground the gas is read up to (an agent's height), 1.8
} CrowdHazardSettings;
void crowd_hazard_defaults(CrowdHazardSettings* h);

typedef struct CrowdHazardStats {
    int cells;                 // of the grid
    int fire_cells, water_cells; // at or over the thresholds this frame
    float max_temperature, max_depth;
    int gas_domains, liquid_domains; // simulations read
    double ms;                 // the last update (wall clock)
} CrowdHazardStats;

typedef struct CrowdHazard CrowdHazard;
// The box on the ground plane of the gas and liquid domains of the scene (the instances of the "SMOKE" and "LIQUID"
// types): where a danger can be. False when the scene has none.
bool crowd_hazard_domains_box(struct Scene* s, bool fire, bool water, float lo[2], float hi[2]);
// A grid over lo..hi (the ground plane, world) with cells of about `cell` m (larger when it would pass 512 per axis).
CrowdHazard* crowd_hazard_create(const float lo[2], const float hi[2], float cell);
void crowd_hazard_free(CrowdHazard* h);
// The dangers of the scene as its simulations are now (the scene evaluated at its current frame). ground(user, x, y):
// the ground's height there (NULL: 0).
void crowd_hazard_update(CrowdHazard* h, struct Scene* s, const CrowdHazardSettings* set, float (*ground)(void* user, float x, float y),
                         void* user);
// The danger at a point of the ground plane (bilinear) and its gradient (toward more danger; may be NULL).
float crowd_hazard_at(const CrowdHazard* h, float x, float y, float* gx, float* gy);
CrowdHazardStats crowd_hazard_stats(const CrowdHazard* h);
// Changes every time an update finds another set of dangerous cells (the navmesh's fields are made again then).
unsigned crowd_hazard_serial(const CrowdHazard* h);
// Tests: the danger of a cell set by hand (as if a simulation had put it there), then spread like an update does.
void crowd_hazard_set_test(CrowdHazard* h, float x, float y, float radius, float value, float distance);
