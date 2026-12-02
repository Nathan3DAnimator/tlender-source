# Tlender 0.11
@date 2026-10-29
@summary Tormentas con rayos, lluvia y nieve que acompañan todo, tracking en segundo plano, multitudes completas, Tiempo real en ~1 s por cuadro y rigs de Blender como en Blender.

Estas son las notas de la versión 0.11. Cada elemento dice qué cambió y, en las optimizaciones, los números de antes y de ahora.

## Tormentas y rayos en el World {#storm}
@kind novo
El World ahora tiene tormentas de verdad: cumulonimbos con base plana y oscura, torres definidas, yunque extendido por
el viento de arriba, tope sobresaliente, nube estante, mammatus y cortinas de lluvia a lo lejos. Funcionan de día y de
noche y se mueven con el viento, que ahora tiene ráfagas y cambia con la altura.
- Rayos realistas, al azar o marcados en un fotograma: el canal ramificado baja como líder escalonado y parpadea con las
  descargas de retorno, o se queda dentro de la nube, solo con el destello.
- Los rayos iluminan las nubes y la escena de verdad en los tres renderizadores, con las sombras en la dirección del
  rayo.
- Controlas todo: frecuencia, semilla, área, ramificación, duración, retornos, brillo en las nubes y en la escena.
- El panel World quedó en secciones (Cielo, Nubes, Viento, Tormenta, Rayos, Lluvia) con preajustes de clima: Cielo
  despejado, Tormenta de día, de noche y al atardecer, Supercélula a lo lejos y Línea de tormentas.

## Cielo: horizonte corregido {#sky-edge}
@kind correcao
Corregida la franja borrosa de nubes en el horizonte, en los bordes del mundo, durante la reproducción. El cielo nublado
ganó relieve en su base.

## Lluvia y nieve que acompañan todo {#rain-snow}
@kind novo
- Un personaje animado en la lluvia lleva las gotas y el agua en el mismo cuadro. Antes se quedaban atrás y tardaban en
  resincronizar.
- Quien sale de un refugio sigue mojado, gotea y se seca de a poco, con secado y porosidad por objeto y según la
  densidad de la lluvia.
- Las gotas se pegan al objeto, escurren con la gravedad y con la inercia del movimiento y caen cuando se sueltan.
- Las salpicaduras toman la forma de la superficie y el ángulo de la gota.
- Nodos nuevos: **Shader mojado** (va al final de la cadena de shaders, con salida de la máscara) y **Shader con nieve**.
- La lluvia sigue los campos de fuerza.
- Nieve: copos que oscilan, viento, acumulación en las superficies y los preajustes Nieve débil, Nieve y Ventisca.

## Motion tracking en segundo plano {#tracking}
@kind melhoria
Todo automático, el seguimiento, la solución de la cámara y la reconstrucción de la escena corren en segundo plano. El
programa sigue libre, el progreso aparece en la cabecera y se puede cancelar.
- La reconstrucción de la escena es mucho más fiel: mapas de profundidad densos, una malla completa con los agujeros
  pequeños cerrados y los colores del video (tres veces más superficie). Calidad de Borrador a Máxima en Escena >
  Reconstrucción.
- La focal desconocida también se encuentra en videos de celular en vertical.

## Tracking: cámara, fondo y orientación corregidos {#tracking-fix}
@kind correcao
- La cámara ya no se queda quieta al principio del clip cuando los buenos tracks solo empiezan a la mitad. El solver
  resuelve el clip entero, y los fotogramas que no se pueden resolver aparecen en Resolver con el motivo.
- La filmación en el fondo de la cámara coincide con el 3D: sin la distorsión de la lente y en el fotograma correcto.
- En la vista Renderizada, en cualquier motor, el fondo queda nítido, sin pasar por el DLSS/TSR ni por el denoiser.
- La escena montada queda de pie como en Blender: el suelo en el plano XY, Z hacia arriba y la cámara mirando al frente.

## Multitudes completas {#crowd}
@kind novo
- Navmesh con campos de flujo: los agentes llegan a uno o varios objetivos rodeando paredes, laberintos y colinas,
  evitando o prohibiendo áreas.
- Desvío ORCA (RVO2) entre los agentes.
- IK de los pies: los pies pisan rampas y escalones y la cadera baja.
- Colores por material que varían por agente (tonos de piel, cabello, paletas) en la viewport y en todos los
  renderizadores.
- Sombras en el modo Sólido, LOD de malla e impostores para decenas de miles de agentes con la viewport fluida.
- Bake en disco (abre sin simular) y exportación de la multitud a Alembic y USD.
- La multitud ahora anda en la viewport del Tiempo real.

## Tiempo real en ~1 s por cuadro {#realtime}
@kind desempenho
El F12 y cada cuadro del Ctrl+F12 en Tiempo real tardan cerca de 1 segundo, con el ajuste nuevo **Tiempo del render
final** (1 s por defecto; 0 = sin límite). El render ajusta solo la resolución interna y la cantidad de cuadros al
tiempo, conserva la escena y la caché de luz entre los cuadros de la animación y guarda los archivos en segundo plano.

| Tiempo real | Antes | Ahora |
|---|---|---|
| F12 y cada cuadro del Ctrl+F12 | 8 a 13 s | ~1 s |

## DLSS sin puntos blancos {#dlss}
@kind correcao
El DLSS Ray Reconstruction en la viewport del Tiempo real ya no muestra los puntos blancos y de colores (luciérnagas):
cerca de 85% menos con la cámara quieta y 65% menos en movimiento.

## Rigs de Blender como en Blender {#blend-rigs}
@kind melhoria
- Drivers con modificador Generator (el interruptor IK/FK de Rigify), los modos de herencia de los huesos (escala,
  Hinge, Ubicación local, Emparentado relativo), órdenes de Euler y modos de mezcla de las restricciones.
- Stretch To exacto y Preserve Volume (cuaterniones duales, también en la GPU): los rigs que explotaban al importar
  quedan bien.
- Los rigs de Rigify y Auto Rig Pro coinciden con Blender a menos de 0,3 mm.
- Las shape keys funcionan en mallas con Mirror o Subdivision antes del Armature, con drivers y animación.

| Personaje con rig importado de Blender | Antes | Ahora |
|---|---|---|
| Evaluación por cuadro | 47 ms | 15 ms |

## Simulación del hueso: VRM y colisión {#bone-sim}
@kind melhoria
- Spring bones de **VRM**: abrir un .vrm (o un glTF con VRMC_springBone, VRM 1.0 y 0.x) trae el pelo, la ropa y los
  accesorios con la Simulación del hueso lista y los colisionadores del cuerpo. La simulación vuelve a glTF/VRM al
  exportar.
- El resorte (jiggle) colisiona con el hueso entero, no solo con la punta.
- Tras el bake, las restricciones de los huesos ya no se suman encima de las claves.
- Seleccionar huesos en la vista es un paso de deshacer, como en Blender: deshacer el bake ya no cambia el hueso activo.

## Campos numéricos como en Blender {#limits}
@kind melhoria
El deslizador y el arrastre llegan al límite de siempre, pero escribiendo (o con una cuenta, o pegando) lo pasas: 200000
muestras, resolución de 250 %, 10 niveles de subdivisión. Solo quedan los límites que no tiene sentido pasar
(cantidades negativas, radios negativos, factores de 0 a 1). Los valores más allá del deslizador se guardan y se abren
de nuevo.

## Bloqueo de la GPU con lluvia confirmado corregido {#device-lost}
@kind correcao
El bloqueo de la tarjeta gráfica (VK_ERROR_DEVICE_LOST) al activar la lluvia con un personaje animado, reportado en las
versiones 0.08 y 0.09, ya no ocurre.
