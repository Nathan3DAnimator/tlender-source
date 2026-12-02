# Tlender 0.10
@date 2026-10-29
@summary Multitudes con nodos, simulación por hueso, cielos y niebla del World corregidos, DLSS sin pantalla negra, lluvia más ligera y un aviso de versión nueva que no pasa desapercibido.

Estas son las notas de la versión 0.10. Cada elemento dice qué cambió y, en las optimizaciones, los números de antes y de ahora.

## Multitudes: la pestaña Crowd {#crowd}
@kind novo
Una pestaña nueva, **Crowd**, crea multitudes con nodos. Cada tipo de agente puede ser un personaje con sus animaciones o
un objeto, con pesos y variación de escala, color y tiempo. Los agentes se distribuyen en un área, en una malla o a lo
largo de una curva, con espaciado mínimo, y quedan sobre el suelo siguiendo el relieve. Van hacia un objetivo, siguen un
camino, avanzan en una dirección o vagan, caminando o corriendo.
- Cada tipo tiene su anim graph: quieto, caminando y corriendo según la velocidad, con mezclas entre ellos.
- El root motion de las animaciones mueve a los agentes sin volver atrás cuando el ciclo se repite, y la reproducción
  sigue la velocidad para que los pies no se deslicen.
- Los agentes se desvían entre sí, de los repelentes (que también marcan dónde no aparecer) y de las paredes.
- Miles de agentes se reproducen en tiempo real en la viewport, con caché y bake, y se renderizan en CPU, GPU y Tiempo
  real.
- La plantilla Demostración trae una escena lista.

| Agentes | Paso de la simulación |
|---|---|
| 1 000 | 0,77 ms |
| 5 000 | 1,93 ms |
| 10 000 | 3,67 ms |

## Simulación por hueso {#bone-sim}
@kind novo
Nueva pestaña **Simulación del hueso** en Propiedades. Cada hueso tiene su propia simulación: resorte/jiggle para grasa,
barriga y pecho; cadena para colas, pelo, cuerdas y orejas; colgante para pendientes y bolsos; o solo colisionador. Hay
preajustes, colisión con el cuerpo y límites de ángulo.
- Copia la física entre huesos: Copiar/Pegar, Copiar a los seleccionados y el espejo X.
- La simulación corre encima de la capa **Animated** (las claves): anima primero y activa la simulación después.
- Influencia animable, opción de ver solo la animación, bake a claves en una capa propia y deshacer el bake.
- La simulación se reinicia al inicio de la línea de tiempo y da el mismo resultado al arrastrar el tiempo.

## Lluvia: mojado en tiempo real y gotas que escurren {#rain}
@kind novo
Lo mojado por la lluvia aparece en cada fotograma en Tiempo real y en la viewport renderizada. Lo que entra en la lluvia
se moja de a poco, lo que queda cubierto se seca (Tiempo para secar) y las gotas que caen dejan salpicaduras. Vidrios y
paredes tienen gotas que se quedan y gotas que escurren hacia abajo dejando un rastro, y el vidrio se ve a través de
ellas. Las gotas vienen de la propia lluvia o del nodo nuevo Gotas de lluvia. Hay dos preajustes de material nuevos:
Vidrio con gotas de lluvia y Pared con gotas de lluvia.

## Mover y animar con la lluvia activada {#rain-move}
@kind desempenho
Mover objetos, animar y reproducir con la lluvia activada ya no se traba. El mapa de la lluvia se actualiza solo donde
cambió, en un hilo, y Tiempo real ya no convierte la escena en cada movimiento.

| Con la lluvia activada | Antes | Ahora |
|---|---|---|
| Mover una caja | 459 ms | 2,4 ms |
| Mover en Tiempo real | 649 ms | 8,5 ms |
| Reproducir en Tiempo real, por fotograma | 680 ms | 5,6 ms |
| Reproducir con el cielo de un ajuste de lluvia (nubes con viento), por fotograma | 461 ms | 8,5 ms |

## Cielos del World corregidos {#sky}
@kind correcao
Los ajustes predefinidos de cielo ahora muestran nubes de verdad, de pocas nubes a cielo cubierto. La tormenta y la
lluvia son oscuras, las nubes aparecen hasta cerca del horizonte y el ciclo de día y noche empieza de día. El resultado es
el mismo en Ray Tracing (CPU y GPU) y en Tiempo real. La Vista previa del material muestra el cielo del mundo y activa el
Mundo de la escena al elegir un ajuste.

| Cielo sobre 20° con nubes | Antes | Ahora |
|---|---|---|
| Mediodía | 0% | 25% |
| Atardecer | 5% | 28% |
| Parcialmente nublado | 100% (liso) | 61% |

## Niebla volumétrica ligera en Tiempo real {#fog}
@kind desempenho
El Volumen del mundo se convierte en una niebla volumétrica por froxels en Tiempo real, al estilo de Unreal, con las
luces y las sombras. Antes ese motor lo ignoraba. La Vista previa del material muestra la niebla de altura. La niebla
cuesta 2,3 ms por fotograma a 1080p y 0,3 ms a 640×360.

## DLSS y TSR sin pantalla negra {#dlss}
@kind correcao
El DLSS (Super Resolution y Ray Reconstruction) en el motor Tiempo real ya no deja la imagen negra. La vista indica qué
escalador se usa y, si el DLSS no puede ejecutarse, dice por qué y pasa al TSR.

## Menos estelas al mover la cámara {#ghosting}
@kind melhoria
Con la cámara en movimiento, la imagen tiene menos estelas y un aspecto menos "facetado", sobre todo cerca de las luces.
La luz difusa conserva su historial cuando solo se mueve la cámara y los reflejos ya no se arrastran. La tabla muestra el
error por fotograma frente a una imagen de referencia.

| Cámara en movimiento | Antes | Ahora |
|---|---|---|
| Nativo | 4,5% | 3,4% |
| TSR al 50% | 4,9% | 3,8% |
| Resolución automática cambiando | 6,0% | 3,5% |
| DLSS SR | negro | 3,6% |
| Solo la luz indirecta | 23,8% | 9,4% |

## Bloqueo de la GPU con lluvia {#device-lost}
@kind correcao
Girar un objeto con la lluvia activada podía bloquear la tarjeta gráfica (VK_ERROR_DEVICE_LOST): la lluvia liberaba
búferes de un fotograma que la GPU todavía iba a usar. Esto está corregido.

## Sin la ventana de la consola {#console}
@kind melhoria
Tlender abre sin la ventana de la consola. El registro va a `logs/tlender.log`, junto a la carpeta `crashes`. Para
depurar, `tlender.exe --console` muestra la consola.

## Animación de apertura más tranquila {#intro}
@kind melhoria
La animación de apertura es más tranquila y dura unos 5,9 segundos. Cada etapa (simulación, modelado, texturizado y
animación) tiene su tiempo y su nombre debajo del símbolo. El pincel pinta la T trazo a trazo, con nubes de pintura, y el
color solo aparece donde pasa. El programa sigue cargando detrás, y un clic o una tecla salta la animación.

## Aviso de versión nueva destacado {#update}
@kind melhoria
Cuando hay una versión nueva, la pantalla de inicio muestra una tarjeta del color de acento con la versión, un resumen de
las novedades y los botones Actualizar y Después. Una insignia queda en la barra de estado hasta que actualices u omitas
esa versión.
