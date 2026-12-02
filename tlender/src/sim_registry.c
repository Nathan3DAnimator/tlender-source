// The simulations of the scene (sim.h): one register call per simulation. Each session of the physics wave adds its
// line here (and nothing else in this file), so merges only append lines.
#include "sim.h"
#include "smoke_sim.h"

void liquid_sim_register(void);
void destruction_sim_register(void);
void foliage_sim_register(void);

void cloth_sim_register(void); // cloth.h

void sim_register_builtin(void) {
    void rigidbody_sim_register(void); rigidbody_sim_register(); // corpos rígidos, restrições e correntes (rigidbody.c)
    destruction_sim_register(); // destruição (destruction.c)
    foliage_sim_register();     // vegetação (foliage.c)
    cloth_sim_register();          // tecidos, corpos macios e cordas (cloth.c)
    smoke_sim_register();          // fogo, fumaça e explosões (smoke_sim.c)
    liquid_sim_register();         // líquidos (liquid.c)
    void granular_sim_register(void); granular_sim_register(); // areia, terra, lama e neve (granular*.c)
    void grass_sim_register(void); grass_sim_register(); // campos de grama (grass.c)
    void hair_sim_register(void); hair_sim_register(); // dinâmica do hair (hair_scene.c)
    void rigphys_sim_register(void); rigphys_sim_register(); // física dos ossos, músculos e gordura (rigphys_scene.c)
    void burn_register(void); burn_register(); // queimar e a camada molhada (burn.c, S4)
    void crowd_sim_register(void); crowd_sim_register(); // multidões (crowd_sim.c, onda 0.10)
    void rain_obj_register(void); rain_obj_register(); // chuva e neve nos objetos que se movem (rain_obj.c, onda 0.11)
    void vox_sim_register(void); vox_sim_register(); // líquidos e gases em voxels, estilo Minecraft (voxel_fluid.c)
    void geonodes_sim_register(void); geonodes_sim_register(); // as zonas de simulação dos Geometry Nodes (geonodes_eval.c, M2d)
}
