# Tlender Mobile 0.13
@date 2026-11-19
@summary Mocap por video: cuerpo, manos y cara a partir de videos, la webcam, el celular o varias cámaras a la vez, aplicados en cualquier personaje. Exportar al Rivora Engine, selección por caja como en Blender y texturas que se actualizan solas.

Estas son las notas de la versión 0.13 del Tlender Mobile: las novedades del PC de la 0.29, con el mismo código.

## Mocap por video {#mocap}
@kind novo
La nueva pestaña **Mocap** lleva del video a la animación en 6 pasos: Fuentes, Sincronizar, Calibrar, Rastrear, Limpiar
y Aplicar. "Hacer todo" ejecuta los seis seguidos; cada paso se puede rehacer sin perder los demás. Cuerpo, manos y cara
funcionan juntos o por separado. Las redes neuronales (todas con licencia comercial) se descargan en el primer uso.

## Varias cámaras, el celular y un dron {#mocap-sources}
@kind novo
Arrastre videos a la pestaña, use la webcam o filme con el celular: el celular se vuelve una cámara del PC por Wi-Fi,
leyendo un código QR. Varios ángulos a la vez (celulares, cámaras, un dron volando) se sincronizan solos por el sonido, la
luz y el movimiento, y las cámaras se calibran por el propio cuerpo del actor. Con 4 cámaras y un dron, el error del
esqueleto queda en unos 2,3 cm. Una sola cámara también funciona, incluso en vivo (unos 80 cuadros por segundo).

## Cara en shape keys, huesos o controles {#mocap-face}
@kind novo
La cara sale en las 52 expresiones ARKit y va al personaje como fue hecho: shape keys (nombres ARKit u otros), huesos
reales de la cara, rigs mixtos y rigs con controles. El tipo se detecta solo y el mapa se puede ajustar con curvas por
expresión.

## Manos y dedos {#mocap-hands}
@kind novo
Los dedos se rastrean con la mano, por una o varias cámaras, y pasan a los dedos del personaje.

## Limpieza y aplicación en cualquier personaje {#mocap-apply}
@kind novo
La limpieza guarda los golpes rápidos, fija los pies en el suelo (el pie se desliza 9 veces menos), corrige el equilibrio
y hace un puente sobre un tramo malo. Aplicar graba en una capa de animación nueva, en el esqueleto listo "Mocap Tlender" o
en cualquier personaje con definición de personaje (Mixamo, Unreal, CC, auto-rig, Rigify), respetando las proporciones y
los contactos de los pies.

## Exportar al Rivora Engine (.tlend) {#tlend-engine}
@kind novo
Archivo > Exportar > Rivora Engine (.tlend) graba el archivo con lo que el Rivora Engine no rehace por sí solo: las mallas con
los modificadores aplicados (Bevel, Boolean, Geometry Nodes...), y los nodos que dependen de la malla (AO, Bevel, Alambre)
y los materiales propios del Tlender (Agua, Tierra, Lava...) horneados en imágenes.

## Selección por caja como en Blender {#box-select}
@kind correcao
La selección por caja, lazo o círculo solo tomaba un objeto cuando pasaba por su pivote. Ahora cuenta cualquier parte
visible del objeto; un objeto escondido detrás de otro solo entra con los Rayos X activados.

## Texturas que se actualizan solas {#texture-reload}
@kind melhoria
Una textura exportada de nuevo por otro programa (Substance, Photoshop...) se actualiza sola en el Tlender, sin reabrir el
archivo.

## Colores de los huesos solo en el Modo Pose {#bone-colors}
@kind melhoria
En el Modo Objeto el rig aparece en el color neutro, y se ve el modo de un vistazo. Para ver los colores fuera del Modo
Pose, active "Colores de los huesos fuera del Modo Pose" en las superposiciones de los huesos.

## Abrir sin "no responde" {#startup}
@kind correcao
En la primera apertura después de actualizar, el aparato pasaba unos 19 s compilando los módulos de la GPU sin leer los
toques, y Android avisaba que la app no respondía. Ahora el simulador de líquido se arma en segundo plano, los módulos
quedan guardados en el aparato justo después de abrir y los toques se leen durante la apertura.
