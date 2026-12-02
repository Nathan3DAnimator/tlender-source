# Tlender Mobile 0.26
@date 2026-11-22
@summary Mover y girar huesos con Child Of sin saltos, cadenas de huesos de la simulación que ya no giran solas y el fin de un cierre del programa en el editor de drivers.

Estas son las notas de la versión 0.26 de Tlender Mobile: los reportes de bug #177, #178 y #179, las mismas de Tlender 0.44 del PC.

## G y R en huesos con restricciones {#childof}
@kind correcao
Mover (G) o girar (R) un hueso con Child Of en Modo Pose, como la cabeza de un rig con cambio de espacio, hacía que el hueso
saltara lejos del ratón cuando el objetivo del Child Of ya se había movido: las restricciones se sumaban dos veces. Ahora el
hueso queda debajo del ratón, como en Blender (reporte #178).

## Las cadenas de la simulación de huesos se asientan {#bonesim}
@kind correcao
Una cadena de muchos huesos cortos con Dynamic Chain y Heavy Chain (como cables en la cabeza de un personaje) giraba sin
parar, incluso con el personaje quieto, y algunos eslabones se volteaban de un cuadro al siguiente. La cadena ahora pierde la
energía que la simulación creaba sola, cae y se detiene; al balancearse hace el látigo esperado sin que los huesos giren
sobre sí mismos (reporte #179).

## Editor de drivers sin cerrar el programa {#drivers}
@kind correcao
Abrir el menú Añadir variable en el editor de drivers cerraba el programa: el tipo Propiedad de contexto no tenía nombre.
Ahora aparece en el menú y la variable de contexto muestra solo la ruta de la propiedad de la escena. En el editor de atajos,
el contexto Editor de clip también recibió el nombre que faltaba (reporte #177).
