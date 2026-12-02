# Tlender Mobile 0.22
@date 2026-11-21
@summary Rigs de animatrónicos y de otros programas iguales que en Blender: pistones, cables que se arrastran al reproducir, ojos con driver; el Retarget reconoce muchos más personajes (Valorant, FNAF, Poppy, Mario, Woody); 5 archivos que cerraban el programa ahora se abren; cámaras y luces de área fáciles de seleccionar.

Estas son las notas de la versión 0.22 de Tlender Mobile: rigs de terceros funcionando como en Blender.

## Rigs de animatrónicos iguales que en Blender {#rigs-blender}
@kind correcao
De los 15 personajes del FNAF 2 de NovaBandit, 14 ahora se mueven exactamente como en Blender en cualquier pose (antes 4). Las
piezas sujetas a los pistones (que usan IK uno hacia el otro) quedaban hasta 2,5 m fuera de lugar; los cables en los que cada
hueso apunta al siguiente se torcían hasta 0,7 m; el segundo modificador Armature de una malla se ignoraba cuando el primero
estaba vacío; los ojos cambiaban de tamaño mal porque la curva del driver usaba una regla antigua de las asas Bezier (ahora la de
Blender actual, en toda curva de animación); y un driver que apunta a un hueso que no existe ahora se ejecuta una vez y luego deja
el valor, como en Blender. En la Puppet, las dos IK del mismo brazo se resuelven una después de la otra, como en Blender (de 88 cm
a 2 cm).

## Cables que se arrastran al reproducir {#fios-play}
@kind melhoria
En los rigs con "física" de cables (cada hueso del cable apuntando al siguiente, activada por el control WirePhysics), el cable se
queda atrás de la mano mientras se reproduce la animación, como en Blender; detenido o al mover la línea de tiempo, queda donde se
asienta.

## El Retarget reconoce más personajes {#retarget-personagens}
@kind melhoria
El esqueleto se reconoce en muchos más rigs: los agentes de Valorant (huesos importados sin su largo real), los FNAF 1 en los que
el "Shoulder" es el brazo, los humanos del FNAF 2, Mario, Woody (de pie con la Y hacia arriba), Kissy Missy y Withered Huggy
(piernas en muchos trozos), BoxyBoo, Pianosaurus, Roxanne, Mimic, Plushtrap y los animatrónicos con muslos de otro nombre o la
cadera al lado de la columna. Los cables ya no se confunden con piernas ni dedos, y los bichos que andan en cuatro patas (CatNap,
Yarnaby) conservan las patas delanteras como patas. En un relevamiento de 254 rigs, 56 mejoraron.

## Archivos que cerraban el programa {#crashes-abrir}
@kind correcao
Cinco rigs cerraban Tlender al abrirlos (propiedades personalizadas en listas de grupos y actions de bibliotecas leídas antes de
los objetos), y el rig de Einar se trababa al abrir (un Surface Deform cuyo objetivo también tiene Surface Deform): ahora todos se
abren.

## Cámaras y luces fáciles de seleccionar {#selecionar-luzes}
@kind correcao
Una luz de área solo se seleccionaba cerca del centro, aun con el cuadrado (o disco) dibujado mucho más grande, y la cámara por un
marco fijo que no era el que se ve. Ahora el clic vale en las mismas líneas que se ven: el cuadrado o disco de la luz de área y su
interior, el cono del spot, la línea del sol y el marco de la cámara según la lente, el sensor y el tamaño de visualización.
