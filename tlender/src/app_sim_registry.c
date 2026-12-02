// The UI entry points of the simulations (app_sim.h): one register call per simulation. Each session of the physics
// wave adds its line here (and nothing else in this file), so merges only append lines.
#include "app_sim.h"

void ui_cloth_register(void); // app_cloth.h
void ui_destruction_register(void);

void app_sim_register_builtin(void) {
    void ui_rigidbody_register(void); ui_rigidbody_register(); // corpos rígidos, restrições e correntes
    ui_destruction_register(); // destruição e vegetação (ui_destruction.c)
    // ui_foliage_register();     // vegetação
    ui_cloth_register();          // tecidos, corpos macios e cordas
    void ui_smoke_register(void); ui_smoke_register(); // fogo, fumaça e explosões (ui_smoke.c)
    void ui_liquid_register(void); ui_liquid_register(); // líquidos
    void ui_granular_register(void); ui_granular_register(); // areia, terra, lama e neve
    void ui_grass_register(void); ui_grass_register(); // campos de grama (ui_grass.c)
    void ui_rigphys_register(void); ui_rigphys_register(); // física dos ossos, músculos e gordura (ui_rigphys.c)
    void ui_burn_register(void); ui_burn_register(); // queimar e a camada molhada (ui_burn.c, S4)
    void ui_sky_register(void); ui_sky_register(); // céu e chuva (ui_sky.c)
    void ui_voxel_register(void); ui_voxel_register(); // líquidos e gases em voxels (ui_voxel_fluid.c)
    void ui_vfx_recipes_register(void); ui_vfx_recipes_register(); // receitas de VFX de um clique (ui_vfx_recipes.c, S32)
}
