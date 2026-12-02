# Tlender Mobile 0.23
@date 2026-11-22
@summary Mucho más rápido con personajes llenos de modificadores y con escenas de miles de objetos: un personaje con seis modificadores sobre el esqueleto reproduce la animación 15 veces más rápido, una escena de 10 mil objetos 10 veces; el Outliner y el viewport ya no se vuelven lentos con muchos objetos.

Estas son las notas de Tlender Mobile 0.23: rendimiento en la animación, los modificadores y el viewport (los números se midieron en un PC).

## Modificadores sobre el esqueleto {#mods-esqueleto}
@kind desempenho
En un personaje con Mirror, Armature, Delta Mush, Subdivisión, Solidify y Displace (240 mil vértices al final) un cuadro de la
animación bajó de 134 ms a 9 ms en promedio: la reproducción pasó de 7 a más de 100 cuadros por segundo en el viewport.
Displace, Delta Mush, Lattice, Shrinkwrap, Surface Deform y los demás deformadores ahora solo mueven los vértices del cuadro
anterior, sin copiar toda la malla; lo mismo el Solidify después de ellos; las etapas del medio de la pila ya no recalculan el
sombreado que nadie ve; y la ropa subdividida ya no queda atada a un solo núcleo del procesador. El resultado es el mismo de antes.

## Escenas con muchos objetos separados {#muitos-objetos}
@kind desempenho
Con 10 mil objetos la escena se reproducía a 4 cuadros por segundo y ahora a 37; en reposo, la evaluación bajó de 69 ms a 5 ms.
Varias partes del programa buscaban, para cada objeto, en todos los modificadores o vínculos de la escena (física, deformaciones,
envío de las mallas a la tarjeta de video): ahora cada objeto encuentra los suyos directamente.

## El viewport dibuja solo lo que aparece {#recorte-vista}
@kind desempenho
Los objetos fuera del encuadre de la vista ya no se dibujan (antes se dibujaba todo y la tarjeta de video lo descartaba).
Los personajes deformados en la tarjeta de video y las sombras siguen completos.

## El Outliner con miles de objetos {#outliner}
@kind desempenho
El Outliner tardaba 60 ms por cuadro en una escena de 10 mil objetos y ahora menos de 1 ms: las filas fuera del área visible
solo reservan su espacio, y la lista de la Scene Collection se arma de una vez.

## Spline Wrap con el sombreado correcto {#spline-wrap}
@kind correcao
Después de doblar la malla por la curva, Spline Wrap mantenía el sombreado de la malla recta; ahora sigue la forma nueva.
