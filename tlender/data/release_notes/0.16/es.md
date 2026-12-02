# Tlender 0.16
@date 2026-11-03
@summary Los informes del 2/11: cierres corregidos, selección por la malla por el control del rig, tablero de la cara de cualquier rig, multitudes que esquivan objetos animados y links de Blender.

Estas son las notas de la versión 0.16, hecha a partir de los informes y sugerencias que enviaron el 2/11. ¡Gracias a
todos los que los enviaron!

## Selección por la malla por el control del rig {#mesh-pick-controls}
@kind melhoria
El informe "Botón mesh picking": un clic en la malla seleccionaba el hueso unido a ella, no el control que la anima.
- Sin un control elegido por el rigger, Tlender lo encuentra en el propio rig: el IK activo lleva al control del IK, el
  switch IK/FK elige la cadena en uso, las restricciones y los padres llevan del hueso de deformación al control, y los
  huesos auxiliares ocultos suben hasta el control visible (nunca hasta el root).
- Cambiar el switch IK/FK cambia lo que el clic selecciona. En Propiedades > Armature > Selección por la malla, cada
  hueso muestra "Automático (control actual)".
- Probado en un rig de Auto-Rig Pro: brazo, mano, cabeza, dedos, columna y pie llevan a los controles correctos.

## Tablero de la cara de cualquier rig {#face-board}
@kind novo
El informe "Problemas en el facial rig": el editor Controles faciales solo funcionaba con rigs generados en Tlender.
- Con cualquier armature activa, Detectar del rig pone en el tablero los controles visibles bajo la cabeza, donde están
  en la cara vista de frente; Añadir seleccionados pone los huesos seleccionados en el Modo Pose.
- Editar: clic selecciona (Shift suma), arrastrar mueve y Quitar los saca del tablero. El tablero se guarda en el archivo.

## Multitudes y objetos animados {#crowd-moving}
@kind melhoria
El informe "Crowd no reacciona a animaciones": los agentes atravesaban objetos que se mueven en el escenario.
- Las mallas animadas (con action, o hijas de algo animado) se vuelven obstáculos que se mueven: los agentes prevén su
  camino, esquivan, frenan o esperan en el borde hasta que el objeto pasa, y luego siguen.
- Funciona incluso sin los nodes Esquivar y Paredes; el objeto ya no queda atrapado como una pared quieta donde empezó.

## Links de Blender {#blend-links}
@kind novo
El informe y la sugerencia sobre escenas armadas con assets vinculados: la casa venía sin los muebles.
- Las colecciones vinculadas de otros .blend ahora vienen de sus bibliotecas y aparecen en cada instancia.
- Si una biblioteca cambió de lugar, Tlender la busca por el nombre en la carpeta del archivo y en la de arriba. Al
  importar, la nueva Carpeta de las bibliotecas (como el Find Missing Files de Blender) dice dónde más buscar, también
  en subcarpetas.
- Lo que no se encuentra aparece en el informe de la importación con el nombre del archivo.

## Asignar material a partes del objeto {#material-assign}
@kind novo
El informe "No hay botón para asignar material": en el Modo Edición, bajo las ranuras de material, Asignar (las caras
seleccionadas usan la ranura activa), Seleccionar y Deseleccionar (las caras de la ranura), como en Blender.

## Correcciones {#fixes}
@kind correcao
- El programa se cerraba al mostrar la pestaña Modificadores de un objeto con un modificador plegado (y también las
  restricciones plegadas).
- El programa podía cerrarse al salir después de usar las vistas previas de los nodes en el Shader Editor (heap dañado).
- Los informes de cierre de todos los usuarios ahora van a los desarrolladores sin preguntar (solo el texto y el
  minidump, nunca la escena); se puede apagar en Preferencias.
- El Selector de personaje ya no dibuja el rig encima de sus botones y de la Biblioteca de poses.
