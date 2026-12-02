# Tlender 0.12
@date 2026-10-29
@summary Rigs de Auto Rig Pro iguales a Blender, la armature seleccionada por las formas de los huesos, Propiedades de vuelta en la lista de editores y kernels compilando en más hilos.

Estas son las notas de la versión 0.12, con las correcciones de los reportes y sugerencias enviados desde el programa.

## Rigs de Auto Rig Pro iguales a Blender {#arp}
@kind correcao
Las piernas y los brazos de los rigs de Auto Rig Pro se doblaban hacia el lado equivocado en cuanto movías los
controles. Auto Rig Pro gira el polo de la IK con un driver, y ese driver no se importaba. Ahora sí, y los rigs probados
coinciden con Blender en cualquier pose.

| Rig (Auto Rig Pro) | Antes | Ahora |
|---|---|---|
| Woman-3: mayor diferencia en una pose | 36 cm | 0,4 mm |
| Tiger: mayor diferencia en una pose | 37 cm | 0,36 mm |

## Seleccionar la armature por las formas de los huesos {#armature-pick}
@kind melhoria
En el Modo Objeto, hacer clic en cualquier forma de hueso selecciona la armature: las custom shapes, los controles y el
cuerpo del hueso. Antes había que hacer clic justo sobre la línea del hueso, y el clic casi siempre tomaba la malla. Un
hueso dentro del cuerpo sigue detrás de la malla, como en Blender.

## Propiedades de vuelta en la lista de editores {#editor-menu}
@kind correcao
El menú de tipo de editor abierto en un área de la derecha quedaba cortado, y la columna con el Outliner y Propiedades
quedaba fuera de la pantalla. Ahora el menú siempre cabe en la ventana, y los editores están separados en grupos más
pequeños: General, Datos, Nodos, Animación, Video, Texturizado y Ayuda.

## Orbitar alrededor de la selección en el Modo Edición {#orbit}
@kind correcao
En el Modo Edición de un personaje con rig, orbitar alrededor de la selección y encuadrar la selección usan los
vértices donde la vista los muestra (deformados por el rig), y no la malla sin deformar.

## Kernels de la GPU compilando en más hilos {#kernels}
@kind melhoria
La compilación de los kernels de la GPU, que ocurre en la primera apertura después de una actualización, ahora usa de 3
a 8 hilos según la CPU y la memoria libre. Antes eran siempre 3. En PCs con muchos núcleos, la primera apertura debería ser más
corta.
