# Tlender 0.24
@date 2026-11-13
@summary .blend uno a uno (drivers, hair, cámaras y cortes), el Grafo de texturas en vivo en los materiales, en 16 bits y en la GPU, Bake de texturas y "#frame" en cualquier campo.

Estas son las notas de la versión 0.24: abrir y guardar el .blend de Blender igual que él, y el Grafo de texturas directo
en los materiales.

## Drivers del .blend iguales a Blender {#blend-drivers}
@kind melhoria
Los drivers de un rig de Blender ahora llegan todos: los de los datos del Armature (el "rubber tweak" de Rigify), la
rotación Euler de hueso, ocultar hueso, desactivar restricción y cualquier propiedad de restricción, variables de
contexto, Use Self, hasta 16 variables, las funciones de math de las expresiones y los modificadores de la curva del
driver. En una escena real con 370 drivers, entran los 370 y evalúan como en Blender (antes entraban 146). La exportación
guarda los mismos drivers y Blender los lee válidos.

## Hair del .blend pelo a pelo {#blend-hair}
@kind melhoria
El hair por partículas de Blender sale igual, pelo a pelo: hijos Interpolados y Simples, clump, roughness (también la
aleatoria y la de las puntas), kink, twist, longitud, grupos de vértices y el radio de Cycles. El hair nuevo (Curves) con
Interpolate y Generate Hair Curves también. Y Tlender pasa a exportar hair al .blend, que abre igual en Blender 4.0 a 5.3.

## Cámaras y cortes de cámara del .blend {#blend-cameras}
@kind melhoria
Los cortes de cámara (marcadores ligados a cámaras) llegan de cualquier escena, también con cámaras en colecciones
excluidas o enlazadas, y los strips de Escena del Sequencer con cámara propia se vuelven shots. Las cámaras llegan
completas: las 7 panorámicas, desplazamiento, sensor, profundidad de campo con objeto o hueso de foco, Movie Clips y el
Camera Solver del tracking, y el cielo del Mundo. Todo va y vuelve por el .blend.

## El resto del .blend uno a uno {#blend-rest}
@kind melhoria
Las propiedades personalizadas de todo tipo van y vuelven (textos, listas, grupos, enlaces a otros datos), en objetos,
huesos, mallas, materiales y armatures. Las mallas traen todos los mapas UV, los atributos (colores y otros) y las
normales personalizadas; el modificador Edge Split, el espacio Custom de las restricciones, el Array ajustado a la curva y
los bloques de texto también. El informe de la importación dice elemento por elemento qué quedó fuera y por qué.

## El Grafo de texturas en vivo en los materiales {#texgraph-live}
@kind novo
Cada Salida de un Grafo de texturas aparece en el selector de imagen del nodo Image Texture (sección "Grafos de
texturas"): el material usa la textura directo, sin exportar, y cambia junto con el grafo. Los valores de los nodos del
grafo reciben keyframes y drivers, así que se pueden hacer texturas animadas.

## 16 bits y grafos pesados sin trabarse {#texgraph-16bit}
@kind novo
Las texturas del grafo y los PNG de 16 bits llegan al render con sus 16 bits (antes se volvían 8). El grafo corre en la
GPU: un grafo de 4096 animado se reproduce a 60 fotogramas por segundo; sin GPU se hace en segundo plano y el viewport
nunca espera. El tamaño en el viewport puede ser menor que el del render (Automático, hasta 2048).

## Bake de texturas {#texgraph-bake}
@kind novo
El botón Bake... del Grafo de texturas guarda las Salidas en archivos (PNG de 16 bits por defecto): estática, del
fotograma actual, o animada, una secuencia de imágenes en bucle. Los materiales que usaban el grafo pasan a usar los
archivos.

## Cuentas y "#frame" en cualquier campo {#field-expressions}
@kind melhoria
Escribir "#frame", "#sin(frame/10)" u otra expresión en cualquier campo animable le crea un driver, como en Blender (antes
solo en los campos de transformación). Las cuentas ("30+20", "1m + 30cm") siguen valiendo en todo campo.
