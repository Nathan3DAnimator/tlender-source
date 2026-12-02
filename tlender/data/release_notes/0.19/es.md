# Tlender 0.19
@date 2026-11-04
@summary La Línea de tiempo de animación reorganizada: herramientas en grupos de colores con iconos y una columna de nombres.

Estas son las notas de la versión 0.19. ¡Gracias a todos los que enviaron informes y sugerencias!

## Línea de tiempo de animación organizada {#animtl-groups}
@kind melhoria
Las herramientas de la Línea de tiempo de animación estaban todas mezcladas en tres filas de botones. Ahora están en
una sola fila, en grupos con color y nombre: Mezcla (violeta), Claves (azul), Tiempo (naranja), Pose (verde), Tipo
(rosa), Vista (cian), Marcadores (amarillo) y Salida (rojo, el Playblast). Cada herramienta pasó a ser un icono del color
de su grupo, y los interruptores activados se rellenan con ese color. Los campos y casillas sueltos (fotogramas del
Retime, del Escalonar y del Overlap, tolerancia del reductor, claves cada N fotogramas, Escalonado, Ciclo...) pasaron al
menú ▾ de cada grupo, y el tooltip de cada herramienta muestra el valor que va a usar. En áreas estrechas los nombres de
los grupos se ocultan y cada grupo pasa entero a la fila de abajo. (Sugerencia #85.)

## Columna de nombres junto a las claves {#animtl-names}
@kind melhoria
A la izquierda de las claves hay ahora una columna con el fotograma actual, la fila Resumen, cada hueso u objeto animado
con su icono y los Marcadores. Antes el nombre se dibujaba encima de las claves. Hacer clic en un nombre selecciona todas
las claves de ese hueso u objeto (Shift suma); hacer clic en Resumen las selecciona todas.
