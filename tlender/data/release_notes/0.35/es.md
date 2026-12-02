# Tlender 0.35
@date 2026-11-20
@summary La interfaz vuelve a la última guardada en las preferencias al abrir y en Archivo > Nuevo, como en Blender; y la pestaña Mocap empieza vacía en un archivo nuevo, con la lista de vídeos de cada archivo y una forma visible de quitar vídeos; Limpiar mapa y el IK del personaje apagado por defecto en el Retarget.

Estas son las notas de la versión 0.35: la interfaz guardada y la pestaña Mocap que sigue al archivo.

## La interfaz guardada, como en Blender {#interface-salva}
@kind correcao
Cambiar pestañas y áreas ya no guarda solo las preferencias. La interfaz queda cuando usa **Guardar preferencias**
(Archivo > Predeterminados o el pie de las Preferencias; con un cambio sin guardar muestra "*"). Al abrir Tlender y
en **Archivo > Nuevo** vuelve la última interfaz guardada.

## La pestaña Mocap sigue al archivo {#mocap-arquivo}
@kind correcao
**Archivo > Nuevo** deja la pestaña Mocap vacía: sin vídeo, personas ni resultado. La lista de vídeos ahora es de cada
archivo: abrir un .tlend trae sus vídeos, y un archivo nuevo empieza sin ninguno. Cada vídeo de la lista tiene una
**papelera** junto al selector de papel (la "x" antigua quedaba escondida), el clic derecho tiene Mostrar y Quitar, y
**Vaciar la lista** los quita todos. Los resultados quedan en el disco y las armatures en la escena.

## Limpiar el mapa del Retarget {#retarget-limpar}
@kind novo
**Limpiar mapa** en cada lado del Retarget (origen y destino) quita el hueso de todos los papeles, para rehacer el enlace
entre las armatures desde cero (Ctrl+Z lo deshace). En la parte Cara, **Limpiar todo** quita todos los enlaces de las
expresiones, con "Deshacer limpieza" al lado.

## El IK del personaje apagado en el Retarget {#retarget-ik}
@kind melhoria
Por defecto el Retarget pasa a FK los miembros que el rig del personaje tiene en IK (manteniendo la pose), en cualquier
rig: todas las articulaciones reciben el movimiento y ningún polo gira la rodilla. **Usar el IK del rig** en las opciones
enciende el IK de nuevo (el movimiento va por los controles de IK); un perfil guardado guarda la elección.
