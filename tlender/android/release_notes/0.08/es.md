# Tlender Mobile 0.08
@date 2026-11-13
@summary .blend uno a uno (drivers, hair, cámaras y cortes), el Grafo de texturas en vivo en los materiales, en 16 bits, Bake de texturas y "#frame" en cualquier campo.

Estas son las notas de la versión 0.08 de Tlender Mobile: las novedades de la 0.24 del PC, con el mismo código.

## El .blend de Blender uno a uno {#blend}
@kind melhoria
Abrir y guardar el .blend queda igual que en Blender: todos los drivers de un rig (los de los datos del Armature, la
rotación Euler de hueso, ocultar hueso, propiedades de las restricciones, variables de contexto), el hair por partículas
pelo a pelo y el hair nuevo (Curves), los cortes de cámara de cualquier escena y los strips de Escena del Sequencer, las
cámaras completas (panorámicas, profundidad de campo, Movie Clips y Camera Solver), propiedades personalizadas de todo
tipo, todos los mapas UV, atributos y normales personalizadas. El hair también pasa a exportarse al .blend.

## El Grafo de texturas en vivo en los materiales, en 16 bits {#texgraph}
@kind novo
Cada Salida de un Grafo de texturas aparece en el selector de imagen del nodo Image Texture: el material usa la textura
directo, sin exportar, y cambia con el grafo, que se puede animar con keyframes y drivers. Las texturas del grafo y los PNG
de 16 bits llegan al render con sus 16 bits, y el grafo se hace sin trabar la pantalla.

## Bake de texturas {#texgraph-bake}
@kind novo
El botón Bake... del Grafo de texturas guarda las Salidas en archivos PNG de 16 bits: estática o animada en bucle.

## "#frame" en cualquier campo {#field-expressions}
@kind melhoria
Escribir "#frame" u otra expresión en cualquier campo animable le crea un driver, como en Blender.
