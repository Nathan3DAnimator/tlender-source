# Tlender Mobile 0.17
@date 2026-11-20
@summary La interfaz vuelve a la última guardada en las preferencias al abrir y en Archivo > Nuevo, como en Blender; Limpiar mapa y el IK del personaje apagado por defecto en el Retarget.

Estas son las notas de la versión 0.17 de Tlender Mobile: la interfaz guardada.

## La interfaz guardada, como en Blender {#interface-salva}
@kind correcao
Cambiar pestañas y áreas ya no guarda solo las preferencias. La interfaz queda cuando usa **Guardar preferencias**
(Archivo > Predeterminados o el pie de las Preferencias; con un cambio sin guardar muestra "*"). Al abrir la app
y en **Archivo > Nuevo** vuelve la última interfaz guardada.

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
