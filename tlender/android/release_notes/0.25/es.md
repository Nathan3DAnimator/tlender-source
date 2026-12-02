# Tlender Mobile 0.25
@date 2026-11-22
@summary El render del Tiempo real siempre en la mejor calidad, el Playblast por el Tiempo real, la reproducción de personajes pesados mucho más rápida, el Sync to Audio al ritmo de la escena, una vista de cámara que ya no cambia de cámara sola y la cámara virtual desde el celular.

Estas son las notas de la versión 0.25 de Tlender Mobile: el reporte de bug #166, la sugerencia #167 y el foco en los motores de render para animación, las mismas de Tlender 0.43 del PC.

## Render del Tiempo real en la mejor calidad {#render-final}
@kind melhoria
F12 y Ctrl+F12 con el motor Tiempo real ahora siempre renderizan en la calidad máxima: la malla entera (sin los niveles de
detalle de los clusters), las imágenes enteras (sin texturas virtuales) y sin límite de tiempo por fotograma (todos los
fotogramas del render final, la luz indirecta en cada píxel y la resolución completa). Antes el render salía peor que la
viewport. En animaciones, la malla de los personajes ya no parpadea de un fotograma a otro por los niveles de detalle. Si
quieres un render rápido todavía puedes elegir un tiempo en Render > Tiempo real > Tiempo del render final.

## Playblast por el Tiempo real {#playblast}
@kind novo
Con la vista en Renderizado y el motor Tiempo real, el Playblast graba la imagen del propio Tiempo real (luces, sombras,
reflejos y el desenfoque de movimiento de la escena), en video o en imágenes. Los otros motores siguen por la Vista previa del
material.

## Cámara virtual desde el celular {#vcam}
@kind novo
El celular con Tlender Mobile controla la cámara que está filmando la escena del PC, como la cámara virtual de Unreal: girar
el aparato gira la cámara, los joysticks en pantalla la mueven, la suben y la giran, y una barra cambia el zoom. La imagen de
la cámara aparece en el celular, detrás de los controles. Sigue los cortes de cámara del Ctrl+B (o una cámara elegida), graba
keys durante la reproducción y Esc deja todo como estaba. Con ARCore de Google el celular también manda su posición: caminar
con él mueve la cámara. Los controles, sus tamaños, lo que hace cada joystick y botones extra (foco, apertura, desenfoque,
fotograma a fotograma, siguiente cámara) están en Preferencias > Cámara virtual. En el PC: Ventana > Cámara virtual (celular)
> Esperar el celular; en el celular: Ventana > Cámara virtual (celular) > Controlar la cámara del PC.

## Reproducción mucho más rápida en personajes pesados {#play}
@kind desempenho
En una escena de personaje con ropa subdividida, cabello, muchos materiales y mocap, la reproducción pasó de 36 a más de 300
fotogramas por segundo en pantalla, sin los tirones: las normales suaves usan todos los núcleos, el índice de cada material ya
no se rehace en cada fotograma y los videos que quedaron en la lista de imágenes (sin ningún material que los use) ya no se
leen durante la reproducción.

## Sync to Audio al ritmo de la escena {#sync}
@kind correcao
Con la reproducción en "Sincronizar con el audio", la línea de tiempo avanza a los FPS de la escena aunque el programa dibuje
menos fotogramas por segundo: se saltan fotogramas, como en Blender. Antes, con sonido en la escena y el programa lento, el
sonido se volvía atrás en cada fotograma y la reproducción iba más lenta. "Reproducir todos los fotogramas" ahora viene de la
escena (una elección hecha en otro archivo ya no queda activa).

## Sliders y campos numéricos sin temblar {#sliders}
@kind correcao
Arrastrar un slider o un campo numérico hacía que el valor temblara y volviera atrás, y a veces avanzara el doble de lo que
se movió el ratón (sobre todo ahora que la pantalla pasa de 300 fotogramas por segundo). El arrastre ahora lee el cursor del
propio sistema en cada fotograma y el valor sigue al ratón exactamente.

## Desenfoque de la vista con MSAA {#dof-msaa}
@kind correcao
Con el antialiasing de la ventana activado (MSAA 4x), activar el desenfoque de la cámara en la viewport podía tumbar la
tarjeta de video y cerrar el programa. Ahora el desenfoque funciona con cualquier MSAA.

## La vista de cámara ya no cambia de cámara {#camera}
@kind correcao
Con dos cámaras en la escena, añadir o mover un objeto mirando por la cámara cambiaba la vista a la otra cámara (reporte #166).
La escena ahora guarda su cámara, como en Blender: Vista > Cámaras > Cámara activa con una cámara seleccionada y el nuevo Establecer
objeto activo como cámara (en el mismo menú) la eligen, y seleccionar o añadir otros objetos ya no cambia nada.

## La app ya no se cierra cuando Android la vuelve a abrir {#reabrir}
@kind correcao
Justo después de actualizar, o cuando Android recreaba la pantalla de la app por un cambio en el sistema, Tlender Mobile
podía iniciarse dos veces a la vez y cerrarse solo (reporte #170). Ahora lo detecta y se vuelve a abrir limpio, una sola vez.

## Archivos guardados en esta versión {#formato}
@kind melhoria
Los .tlend guardados en la 0.25 guardan la cámara de la escena y no se abren en las versiones anteriores de Tlender Mobile. Los
archivos antiguos siguen abriéndose.
