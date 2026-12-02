# Tlender 0.13
@date 2026-10-30
@summary Kernels de la GPU hasta 6× más rápidos de compilar, abrir un archivo y pulsar F12 en segundos, un editor de vídeo como el de Blender y Recalcular normales hacia dentro.

Estas son las notas de la versión 0.13: la compilación de los kernels de la GPU rehecha para quien solo quiere abrir y
renderizar, el editor de vídeo y la sugerencia 15 enviada desde el programa.

## Kernels de la GPU mucho más rápidos {#kernels}
@kind desempenho
El driver de la tarjeta gráfica compilaba el kernel entero, incluidas las partes que la escena no usa, y el kernel de
una escena con nodos tardaba decenas de segundos (minutos en las variantes más grandes). Ahora Tlender quita esas partes
antes de entregar el kernel al driver, y el intérprete de nodos ya no se copia en tres lugares cuando la escena no lo
necesita.
- Al abrir un archivo, el kernel de esa escena empieza a compilar enseguida; cuando pulsas F12 ya está listo o casi.
- El calentamiento al abrir el programa compila solo los kernels sin nodos (segundos), y se pausa mientras compila el
  kernel que estás esperando.
- Los kernels de las escenas que usas quedan guardados: después de una actualización se rehacen al abrir el programa.

| Compilar un kernel en frío (RTX 3060) | Antes | Ahora |
|---|---|---|
| Material con Principled, imagen, Mapping y Math | 26,4 s | 5,8 s |
| Solo un Principled | 12,8 s | 3,8 s |
| Escena sin nodos | 2,8 s | 1,6 s |
| Kernel con todos los nodos | 737 s | 118 s |

| Abrir un .blend y pulsar F12 | Antes | Ahora |
|---|---|---|
| Primera muestra, primera vez (kernels en frío) | 31,5 s | 20 s |
| Primera muestra, segunda vez | — | 1,9 s |

## Editor de vídeo {#video-editing}
@kind novo
El Secuenciador ahora edita vídeo como el Video Sequencer de Blender: películas (con su sonido), imágenes, secuencias de
imágenes, colores, textos, capas de ajuste, transiciones (Cruzar, Cruzar con gamma, Barrido) y efectos (Sumar, Restar,
Multiplicar, Alpha Over, Alpha Under, Mezcla de color, Resplandor, Desenfoque gaussiano, Control de velocidad, Selector
multicámara).
- Cada strip tiene los 26 modos de mezcla de Blender, opacidad con fotogramas clave y fundidos, posición, escala,
  rotación, origen, reflejo, recorte, saturación y multiplicar.
- La pestaña Video Editing muestra la Vista previa del secuenciador con el fotograma de la edición.
- Con strips de imagen y Posprocesado > Secuenciador activado, F12 muestra el fotograma de la edición y Ctrl+F12 graba el
  vídeo con su sonido.
- Los proyectos del VSE de Blender se importan del .blend, y el resultado coincide con el render de Blender 5.3 (más de 50
  casos comparados píxel a píxel).

## Recalcular normales hacia dentro y el menú Normales {#normals}
@kind melhoria
Malla > Normales está directamente en el menú Malla (antes estaba escondido en Hard surface) y se abre con Alt+N, como en
Blender: Invertir, Recalcular hacia fuera (Shift+N) y Recalcular hacia dentro (Shift+Ctrl+N, nuevo).
