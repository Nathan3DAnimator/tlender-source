# Tlender Mobile 0.06
@date 2026-11-10
@summary Líquidos y gases en vóxeles, estilo Minecraft.

Estas son las notas de la versión 0.06 de Tlender Mobile: la simulación de fluidos en vóxeles, la misma del PC.

## Líquidos y gases en vóxeles, estilo Minecraft {#voxel-fluids}
@kind novo
Una simulación nueva en la pestaña Física, **Vóxeles**: agua, lava, humo y gases simulados bloque a bloque, como en
Minecraft. Una caja se vuelve el mundo de bloques (su malla muestra los bloques de cada fotograma, con la superficie
inclinada del agua de Minecraft), otras mallas se vuelven fuentes, y toda malla visible dentro de la caja es sólida. El
agua sigue las reglas de Minecraft: la fuente nunca se agota, cada bloque que fluye pierde un nivel hasta 7 bloques,
cae recto, busca la bajada más cercana y dos fuentes forman una tercera (agua infinita). La regla por masa conserva el
volumen y llena una cuenca a nivel. El gas sube (o baja, si es pesado), se esparce y desaparece. Todo es determinista,
se reproduce en tiempo real (64³ bloques a ~10 ms por fotograma), queda en la caché y se puede hornear. Listos en
Añadir > Simulación > Vóxeles (cascada, estanque, lava, humo, gas pesado, fuente termal, agua infinita) y en Objeto >
Efectos rápidos.
