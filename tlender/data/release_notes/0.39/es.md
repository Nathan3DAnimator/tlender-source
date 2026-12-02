# Tlender 0.39
@date 2026-11-21
@summary Escenas pesadas de animación 4 veces más rápidas en reproducción, sin trabas del autoguardado ni del deshacer; G y R por la cámara y G/S con X e Y en el Graph Editor como en Blender; en el mocap, pies que no se deslizan, dedos correctos y pelvis sin tirones.

Estas son las notas de la versión 0.39: escenas pesadas de animación rápidas y el mocap más limpio.

## Reproducción rápida en escenas pesadas {#play-rapido}
@kind desempenho
Una escena con un personaje lleno de modificadores y un mocap grabado cuadro a cuadro se reproducía a 8 cuadros por segundo y ahora
a 33. El video de fondo de una cámara solo se lee cuando alguna vista mira por ella (antes la reproducción esperaba el video en
cada cuadro); las tareas repartidas entre los núcleos ya no esperan a los núcleos que no tienen nada que hacer; y el Mirror antes
del Armature (un cuerpo con shape keys de rostro) solo actualiza las posiciones, 12 veces más rápido.

## Sin trabas al trabajar {#sem-travadas}
@kind desempenho
Guardar una escena con más de un millón de keys tardaba 3,3 segundos y el autoguardado trababa el programa ese tiempo cada 2
minutos: ahora tarda 0,45 segundo, el archivo sale igual, y el autoguardado espera un segundo en que no estás moviendo nada. Cada
paso del deshacer copiaba todas las keys de la escena (de 80 a 400 ms en cada acción y gigabytes de memoria en una sesión larga):
ahora los pasos comparten las curvas que no cambiaron.

## G y R por la cámara {#camera-g-r}
@kind correcao
Mirando por la cámara (Numpad 0) con la cámara seleccionada, G mueve la cámara siguiendo el ratón y R la gira alrededor del centro
de la vista, como en Blender (antes G casi no se movía y R no giraba). G y luego Z Z avanza y retrocede. Las otras vistas 3D que
miran por la cámara la siguen cuando se mueve en otra vista o por la animación.

## X e Y en el Graph Editor {#graph-x-y}
@kind melhoria
En el Graph Editor, G X mueve las keys solo en el tiempo y G Y solo en el valor; S X escala solo en el tiempo y S Y solo en el
valor, como en Blender (una línea roja o verde muestra el eje). Durante G, R o S, la X ya no borra las keys.

## Pies que no se deslizan en el mocap {#pes-mocap}
@kind correcao
Cuando el mocap de un video anda unos centímetros por encima del suelo, el Retarget no encontraba ningún pie apoyado y el personaje
se deslizaba con él (de 30 a 50 cm en cada paso). Ahora todo el take se pone en su suelo y el apoyo se reconoce aunque el pie del
video se deslice despacio: el pie queda quieto en el apoyo (unos 2 cm) y anda entero en los pasos.

## Dedos correctos en el Retarget {#dedos-retarget}
@kind correcao
En rigs en que las falanges suman la rotación de otro hueso (una falange que copia un control de curvar el dedo, la punta que copia
la falange del medio), el Retarget grababa las falanges en el control, que gira el dedo entero, y la punta se doblaba hasta 100
grados de más. Ahora cada falange recibe su rotación, descontando lo que suma la restricción, y los controles entre la mano y el
dedo vuelven al reposo.

## Pelvis sin tirones en el mocap {#pelve-mocap}
@kind melhoria
Un cuadro (o hasta tres) en que la pelvis del mocap salta hacia abajo, hacia arriba o hacia un lado y vuelve se corrige cuando el
resultado entra en la escena, y todo el cuerpo la acompaña; los movimientos rápidos de verdad, como un giro o una sentadilla, no se
tocan.

## Cierre al abrir un video en el mocap {#crash-video-mocap}
@kind correcao
El programa podía cerrarse cuando la pestaña Mocap miraba la rotación de un video mientras la vista mostraba el mismo video.

## Retarget en personajes de piezas rígidas {#retarget-pecas}
@kind melhoria
Los personajes hechos de piezas colgadas de los huesos (como los animatrónicos, en que cada pieza de la malla es hija de un hueso y
solo los cables tienen pesos) ahora tienen su esqueleto reconocido por el Retarget: antes veía solo los cables y no encontraba ni
la cadera. De los 15 personajes de FNAF 2 de NovaBandit, los 15 se reconocen (antes 9).
