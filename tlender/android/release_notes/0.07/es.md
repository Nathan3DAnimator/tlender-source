# Tlender Mobile 0.07
@date 2026-11-12
@summary Pose por arrastre natural en cualquier rig, todo animable con drivers, cortes de cámara y la línea de tiempo fluida en escenas pesadas.

Estas son las notas de la versión 0.07 de Tlender Mobile: las novedades del PC desde la 0.06, con el mismo código.

## Pose por arrastre natural, en cualquier rig {#pose-drag}
@kind novo
Arrastre la mano, el pie, la cadera o la cabeza y todo el cuerpo acompaña. Tlender reconoce de dónde viene el rig
(Auto-Rig Pro, Rigify, Mixamo, Unreal/MetaHuman, VRoid, Character Creator, Daz y otros) y posa con los controles del
propio rig, incluidos los miembros en IK. La pierna y el brazo giran en la cadera y en el hombro, el pie plantado deja
subir el talón y arrastrar la cadera agacha sin girar el cuerpo: sin torsiones irreales ni rodillas que se vuelven.

## Todo animable, con drivers {#animate-everything}
@kind novo
Cualquier campo con valor recibe keyframe y driver: números, casillas, listas, colores, entradas de los nodos de los
materiales y del Mundo, modificadores, cámara, luz y render. En el móvil, un toque largo en el campo abre el menú con
Insertar keyframe y Añadir driver. Las curvas aparecen en el Dope Sheet y en el Editor de gráficas y van y vuelven por el
.blend.

## Cortes de cámara {#camera-cuts}
@kind novo
El menú Marcador de la línea de tiempo (o Ctrl+B con teclado) vincula la cámara activa al marcador del cuadro actual. La
escena cambia de cámara en los marcadores al reproducir, al arrastrar la aguja, en la vista de cámara y en el render,
como en Blender.

## Línea de tiempo fluida en escenas pesadas {#smooth-timeline}
@kind desempenho
Arrastrar la aguja ya no deja partes del personaje sueltas, las pilas de modificadores son mucho más rápidas y las
texturas de una escena se leen juntas al abrirla.

## Más del PC {#more}
@kind novo
Perfiles de interfaz (Maya, Unreal Engine, Cinema 4D, Houdini, Source Filmmaker), definición de personaje y Retarget,
shots y takes, Geometry Nodes con Wrangle y zonas, Texto 3D, deformadores de estudio, nuevas simulaciones (océano,
whitewater, recetas de VFX, tela que se rasga), USD en capas, ACES, Deep EXR y Cryptomatte.

## Correcciones {#fixes}
@kind correcao
Borrar el meta-rig después de generar el rig ya no cierra el programa, y deshacer ahora restaura las shape keys. La
aplicación lleva las licencias de las bibliotecas usadas.
