# Tlender 0.23
@date 2026-11-12
@summary Pose por arrastre natural en cualquier rig, todo animable con drivers, cortes de cámara y la línea de tiempo fluida en escenas pesadas.

Estas son las notas de la versión 0.23, la más grande hasta ahora: todo lo que entró desde la 0.22.

## Pose por arrastre natural, en cualquier rig {#pose-drag}
@kind novo
Arrastre la mano, el pie, la cadera o la cabeza y todo el cuerpo acompaña. Tlender reconoce de dónde viene el rig
(Auto-Rig Pro, Rigify, AdvancedSkeleton, Mixamo/HumanIK, Unreal/MetaHuman, VRoid, Character Creator, Daz, Biped, CAT,
MakeHuman y otros) y posa con los controles del propio rig, incluidos los miembros en IK. La pierna y el brazo giran en
la cadera y en el hombro, el pie plantado deja subir el talón, arrastrar la cadera agacha sin girar el cuerpo y una
solución que daría un salto se rehace desde la pose anterior: sin torsiones irreales ni rodillas que se vuelven. Un rig
no reconocido se define en 7 clics (Definir paso a paso).

## Todo animable, con drivers {#animate-everything}
@kind novo
Cualquier campo con valor recibe keyframe y driver: números, casillas, listas, colores, entradas de los nodos de los
materiales y del Mundo, modificadores, cámara, luz y render. I inserta la key sobre el campo, Alt+I la borra, Ctrl+D
añade un driver, y el menú del botón derecho tiene el resto. Los campos toman los colores de Blender (amarillo, verde,
naranja, morado), las curvas aparecen en el Dope Sheet y en el Editor de gráficas y van y vuelven por el .blend con las
rutas de datos de Blender.

## Cortes de cámara {#camera-cuts}
@kind novo
Ctrl+B en la línea de tiempo (y en el Dope Sheet, el Editor de gráficas y el NLA) vincula la cámara activa al marcador
del cuadro actual. La escena cambia de cámara en los marcadores al reproducir, al arrastrar la aguja, en la vista de
cámara y en el render, como en Blender. Los cortes van y vuelven por el .blend.

## Línea de tiempo fluida en escenas pesadas {#smooth-timeline}
@kind desempenho
Arrastrar la aguja ya no deja partes del personaje sueltas: las mallas con modificadores avanzan en el mismo cuadro que
el rig. Las pilas de modificadores son mucho más rápidas (duplicados vinculados, Solidify, pila sin cambios), y una
escena animada pesada pasó de 17 a 55-72 cuadros por segundo. Abrir esa escena también es más rápido: las texturas de
los materiales se leen juntas, y el primer cuadro bajó de 25-31 s a 10-17 s.

## Perfiles de interfaz {#interface-profiles}
@kind novo
Tlender puede tomar las teclas, el ratón, los nombres, los menús y los paneles de otro programa (Blender, Maya, Unreal
Engine, Cinema 4D, Houdini, Source Filmmaker), cambiando en el selector de arriba de la ventana. El perfil Maya tiene
Shelf, Channel Box, Hotbox, marking menus, Attribute Editor, pivotes separados e historial de construcción. La búsqueda
de comandos encuentra por el nombre de otros programas, y la Configuración rápida pregunta de qué programa viene.

## Pose y movimiento {#motion}
@kind novo
Definición de personaje con analizador automático, pantalla de correspondencia, Retarget por roles, BVH, biblioteca de
esqueletos, Motion Check, bloqueos en el tiempo, trayectoria editable, captura en vivo de cara y cuerpo (VMC), lip sync en
portugués, correctivas por pose, capas de pesos, voxel bind y caché de reproducción de los rigs.

## Producción {#production}
@kind novo
Shots y takes con cola de render que continúa donde se detuvo, panel del episodio, referencias con namespaces y render
por línea de comandos (`--render`, `--queue`, `--shots`, `--bake`). Scripts en Python (con un Python instalado), Editor
de texto y Consola Python.

## Simulación y efectos {#sim-vfx}
@kind novo
Whitewater en la GPU, océano FFT con estela de barco, recetas de VFX de un clic, humo dirigido (forma objetivo y pincel de
velocidad), fuego como fuente de luz, tela que se rasga, multitud que huye del fuego y del agua, colisionadores por SDF
en la GPU y flipbooks de gases para juegos.

## Modelado y Geometry Nodes {#modeling}
@kind novo
Geometry Nodes con Hoja de cálculo, Wrangle, zonas de repetición y de simulación, e ida y vuelta en el .blend. Texto 3D,
Loft, Spline Wrap, deformadores de estudio (Nonlinear, Cluster, Soft Mod, Delta Mush, Wire), Decimate, Remesh,
Shrinkwrap, Lattice, capas de escultura, Polypaint, pestaña Lookdev y Grafo de texturas.

## Archivos {#files}
@kind melhoria
USD en capas, MaterialX y OpenPBR; Alembic y USD más completos; .blend de Blender 2.7x y .blend pesados más rápidos;
exportar a Rivora Engine (.rasset); After Effects y OpenTimelineIO.

## Render y color {#render}
@kind novo
Vistas ACES 1.3 y 2.0, Deep EXR, Cryptomatte, película fina del Principled BSDF, pase de volumen, motion blur de las
simulaciones y rolling shutter de la filmación.

## Correcciones {#fixes}
@kind correcao
Borrar el meta-rig después de generar el rig ya no cierra el programa. La franja "Escribiendo:" del móvil ya no aparece
en el PC. Se corrigieron arrastrar por varias casillas, el Editor de texto después de Ejecutar script, deshacer shape
keys, el Light Linking en Tiempo real y el alfa del Compositor. El paquete lleva las licencias de las bibliotecas usadas
en la carpeta `licenses`.
