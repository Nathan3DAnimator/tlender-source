# Tlender Mobile 0.16
@date 2026-11-20
@summary Retarget a cualquier personaje: el movimiento y la cara del mocap (del FBX de RGB MoCap o de otro clip) yendo a shape keys o huesos, con perfiles guardados por rig, y el retarget correcto en rigs reales.

Estas son las notas de la versión 0.16 de Tlender Mobile: el movimiento de mocap en cualquier personaje.

## Importar el FBX de RGB MoCap {#fbx-rgbmocap}
@kind novo
El FBX exportado por RGB MoCap entra con el esqueleto reconocido y el mapa listo, el reposo T o A, el fotograma de
referencia y los fps correctos. La animación de la cara (.txt ARKit o CSV de Live Link Face) va a las shape keys en
Archivo > Importar.

## Retarget a cualquier personaje {#retarget}
@kind novo
**Retarget** se abre solo al importar un movimiento, desde el menú Animación y como editor en el menú de editores. Origen y
destino lado a lado con las partes del cuerpo en siluetas (verde, amarillo, rojo), toque para corregir, vista previa igual
al horneado, "En el sitio", ajuste por hueso y hornear en acción o capa. La **cara** liga cada una de las 52 expresiones a
una shape key o a un hueso/control, con "probar" y mapa automático. Los **perfiles** guardan cuerpo, cara y opciones por
rig y se aplican solos al próximo personaje con el mismo rig.

## Retarget correcto en rigs reales {#retarget-rigs}
@kind correcao
El cálculo del retarget ahora es el de RGB MoCap (1,4 cm de su resultado en un personaje Mixamo; antes 13 cm). Rigs que no
funcionaban pasan a funcionar: Auto-Rig Pro en FBX, rigs con vestido, rigs de juego, piernas en IK con polo (la rodilla ya
no salta con la pierna estirada) y rigs que estiran los miembros (pasan a FK solos).

## Correcciones {#fixes}
@kind correcao
- La ventana Episodio ya no cierra la app al abrir la lista de episodios.
- El actualizador consulta las versiones por un servidor propio con caché: el límite de consultas de GitHub ya no molesta.
