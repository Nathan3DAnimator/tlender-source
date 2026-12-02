# Tlender 0.18
@date 2026-11-04
@summary La F con aristas sin cara en el Modo Edición y actualizaciones que descargan solo los archivos que cambiaron.

Estas son las notas de la versión 0.18. ¡Gracias a todos los que enviaron reportes y sugerencias!

## F con aristas sin cara {#fill-loose}
@kind correcao
Extruir un vértice del cubo y presionar F con la arista nueva y una arista del cubo no hacía nada: las aristas sin
cara quedaban fuera de las herramientas del Modo Edición. Ahora la F hace la cara (aquí, el triángulo), y las demás
herramientas también ven las aristas sin cara seleccionadas.

## Actualizaciones más pequeñas {#delta-update}
@kind melhoria
Al actualizar, Tlender compara los archivos instalados con la lista firmada de la versión nueva y descarga solo los
que cambiaron y los nuevos, en lugar del paquete entero (lo que no cambia, como las bibliotecas de DLSS y los modelos
de SAM 2, se queda). Cada archivo se verifica; si algo no coincide, descarga el paquete entero como antes. Funciona a
partir de la siguiente actualización después de esta versión.
