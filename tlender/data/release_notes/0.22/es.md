# Tlender 0.22
@date 2026-11-10
@summary Líquidos y gases en vóxeles, estilo Minecraft, y Tlender se cierra al instante, sin congelarse.

Estas son las notas de la versión 0.22: la simulación de fluidos en vóxeles y una corrección al cerrar el programa en el PC.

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

## Cerrar sin congelarse {#close-no-freeze}
@kind correcao
Después de una actualización, Tlender prepara en segundo plano los kernels de la GPU del Tiempo real, y el controlador
puede tardar minutos en ello. Si cerrabas el programa mientras tanto, la ventana se quedaba parada en "No responde" hasta
un minuto y medio, esperando a que el controlador terminara. Ahora la ventana desaparece en cuanto la cierras y el
programa sale en pocos segundos. Los kernels ya preparados quedan guardados, y el resto se prepara la próxima vez que lo
abras.
