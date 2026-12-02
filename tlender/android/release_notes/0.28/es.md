# Tlender Mobile 0.28
@date 2026-11-23
@summary Límites que detienen G/R/S, huesos seleccionados bien visibles, cadenas de física que no saltan al chocar y pelaje que sigue las manos.

Estas son las notas de la versión 0.28 de Tlender Mobile, las mismas de Tlender 0.46 de PC.

## Límites que detienen G, R, S y el manipulador {#limites}
@kind correcao
Con un Limit Location, Rotation o Scale en un hueso u objeto, arrastrar más allá del límite dejaba pasar el valor,
aunque el hueso se quedaba quieto en el límite; para volver había que arrastrar todo el exceso de vuelta. Ahora los tres
límites tienen la opción **Afectar transformación** (la Affect Transform de Blender), activada por defecto: G, R, S, el
manipulador y los valores escritos detienen el valor en el límite, y volver responde al instante. Una escena antigua con
el valor ya pasado del límite vuelve sin retraso en el primer arrastre, y el espejo en X respeta los límites del hueso
del otro lado. Desactivada, el valor pasa y solo se limita el resultado, como por defecto en Blender. La opción va y
viene con los archivos .blend.

## Huesos seleccionados bien visibles {#selecao}
@kind melhoria
No siempre se sabía qué hueso o control estaba seleccionado. En los Modos Pose y Edición los alambres de los
seleccionados son más gruesos (también en las formas de control personalizadas, que antes no cambiaban) y, con color de
tema, el seleccionado se ve más claro y el activo todavía más. Los alambres que se ven a través de las mallas también se
engrosan.

## Cadenas de física que no saltan al chocar {#colisao}
@kind correcao
Un cable en Cadena dinámica (Heavy Chain) chocando con mallas saltaba de un lado a otro y, al ser una cadena, toda la
cadena se descontrolaba; junto a una esfera quieta seguía girando a su alrededor sin parar. El empuje fuera de la malla
se volvía velocidad y rebotaba, y además azotaba el eslabón de arriba. Ahora el contacto quita la velocidad hacia lo que
chocó y tiene algo de fricción, la parte de un eslabón cerca de una cabeza ya pegada al cuerpo puede quedarse pegada, y
los eslabones largos y los movimientos rápidos se prueban en más puntos. En un personaje con dos cables chocando con el
cuerpo:

| Medida | Antes | Ahora |
|---|---|---|
| Eslabones que giran más de 60° de un cuadro al siguiente | 420 | 0 |
| Mayor giro de un eslabón en un cuadro | 175° | 55° |

La simulación cuesta lo mismo.

## Pelaje que sigue las manos {#fur}
@kind correcao
El pelaje de una malla con Subdivision antes del Armature (las manos de varios personajes del .blend) se quedaba donde
la malla descansa, en el aire, mientras la mano se movía. Ahora el pelaje sigue la pose de esa malla en la vista, en el
Tiempo real y en el render.

## Exportar a Rivora Engine {#rasset}
@kind correcao
Al exportar a Rivora Engine (.rasset), las piezas emparentadas a un hueso (Parent > Bone, directo o a través de objetos de
arriba) salen unidas al hueso, y las mallas desactivadas en el render y las formas de control del rig quedan fuera.
