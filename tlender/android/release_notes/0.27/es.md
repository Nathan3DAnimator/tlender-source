# Tlender Mobile 0.27
@date 2026-11-22
@summary Denoise temporal en el render de animación, drivers de encendido/apagado iguales a Blender, color del pelaje en la vista, Tiempo real nítido sin DLSS y huesos con Visible y Seleccionable.

Estas son las notas de la versión 0.27 de Tlender Mobile, las mismas de Tlender 0.45 para PC.

## Denoise temporal en el render de animación {#tdenoise}
@kind novo
En el render de animación (Ctrl+F12), cada cuadro se limpiaba con el denoiser por separado y el ruido que quedaba
parpadeaba de un cuadro a otro. Con la nueva opción Render > Denoise temporal en la animación (activada por defecto), cada
cuadro continúa el denoise del anterior, llevado por el movimiento de los objetos, los personajes y la cámara. En Tiempo
real los historiales del motor siguen de un cuadro a otro; en Ray Tracing y Render X la imagen del denoiser (Open Image
Denoise o DLSS) se estabiliza con el pase Vector. Lo que cambia de verdad (una sombra que se movió, una luz que se encendió)
no se queda atrás, y un corte de cámara empieza de nuevo. En las pruebas, el parpadeo en los píxeles quietos bajó a menos
de la mitad, sin estela en lo que se mueve. En el celular vale para el Tiempo real (Open Image Denoise no existe en Android).

## Drivers de encendido/apagado iguales a Blender {#drivers}
@kind correcao
Rigs con huesos que funcionan como interruptores (llevar el hueso al límite enciende o apaga ojos, accesorios, IK/FK) no
cambiaban en el límite en algunos personajes. Un driver que escribe en una propiedad de encendido/apagado ahora solo la
enciende cerca de 1 y los enteros se truncan, como en Blender; la curva del driver toma el valor de la clave solo muy cerca
de ella; el interruptor "enabled" de las restricciones, los drivers de entradas de grupos de nodos (el brillo del iris) y
la visibilidad de las colecciones de huesos ahora se importan. Comprobado en los rigs FNAF 2 de NovaBandit contra Blender
5.3.

## Pelaje con el color del material en la vista {#fur}
@kind melhoria
El pelaje con material propio solo mostraba el color en el render: en la vista aparecía gris cuando el color venía de una
textura. Ahora cada pelo toma el color del material en la raíz, con la textura por el UV de la superficie, en Material
Preview y en Sólido > Textura; en Sólido > Material queda el color del material, como en la malla.

## Tiempo real nítido sin DLSS {#nitido}
@kind melhoria
Sin DLSS, la resolución Automática del Tiempo real bajaba hasta la mitad en escenas pesadas y la vista quedaba borrosa (el
TSR no recupera el detalle de una imagen menor). Con la vista quieta, la resolución vuelve a la completa; al moverse, baja
de nuevo para mantener la fluidez.

## Huesos con Visible y Seleccionable {#ossos}
@kind novo
El panel del hueso tiene Visible y Seleccionable, y el Outliner muestra en cada hueso el ojo y la flecha (Shift en el ojo:
también los huesos de abajo). Un hueso no seleccionable sigue a la vista, pero los clics, las cajas y Seleccionar todo lo
ignoran. Los dos van y vienen en el .blend, como en Blender.
