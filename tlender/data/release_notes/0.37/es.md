# Tlender 0.37
@date 2026-11-21
@summary Retarget a todos los auto-rigs y rigs propios, en IK y FK de manos y pies, con Configurar rig; cara modular en shape keys y huesos (panel de sliders); la física de los huesos en la malla al reproducir y el horneado en la línea de tiempo; el vídeo del mocap en el Image Editor.

Estas son las notas de la versión 0.37: el Retarget en cualquier rig y la física de los huesos con la animación.

## Retarget en todos los auto-rigs {#retarget-autorigs}
@kind novo
El Retarget reconoce y mapea solo Auto-Rig Pro, Rigify (el nuevo, el legado y el FBX), Mixamo, MetaHuman, el Mannequin de Unreal, Character Creator / iClone / AccuRIG, Daz Genesis 8 y 9, VRoid / VRM, HumanIK de Maya y los nombres del Humanoid de Unity. Rigs propios de estudio también: miembros en partes numeradas (`Arm1`,
`Arm2`, `Leg1`, `Leg2`), nombres en portugués y español, y los accesorios (sombrero, pelo, ropa, alas, armas) nunca se toman
por brazo o pierna.

## IK y FK de manos y pies {#retarget-ikfk}
@kind novo
Manos y pies van por el IK (el control de IK y el polo) o por el FK, cada miembro a su manera (ej.: pies en IK, manos en
FK). Un rig solo con IK, en que la mano es el propio objetivo del IK, va siempre por el IK. Un cambio de espacio
("IK Parent") ya no se toma por interruptor IK/FK.

## Configurar rig {#configurar-rig}
@kind novo
Para un rig de ningún auto-rig, la parte **Configurar rig** del Retarget: por miembro, el modo (automático, FK o IK), los
huesos FK, el control de IK, el polo y el interruptor IK/FK, y el control del cuerpo. "Rellenar automático" encuentra lo
que puede; todo va al perfil y se aplica solo al próximo personaje del mismo rig.

## Cara modular {#rosto-modular}
@kind novo
Expresiones propias además de las 52 de ARKit (una oreja, un hocico, una cara no humana), en grupos, ligadas a shape keys y
huesos; cada expresión del origen mueve una o varias del personaje, con peso (muchos a muchos). Shape keys en portugués
(boca, olho, sobrancelha, sorriso...) entran en el mapa automático, con el predefinido "Personajes de estudio (portugués)".
Cuando un driver mueve la shape key desde un slider en un panel junto a la cabeza, la cara va por el slider.

## La física de los huesos con la animación {#fisica-ossos}
@kind correcao
La física de los huesos llegaba a la malla solo después del horneado (los huesos de deformación que copian un control con
física quedaban en la pose animada). Ahora sigue al reproducir. En Modo Pose con la línea de tiempo parada el hueso con
física muestra su animación, para posar y animar; al reproducir, la física sigue esas keys. **Hornear a keys** graba en la
acción de la línea de tiempo (una key por fotograma), con Deshacer horneado; "Capa nueva" sigue.

## Vídeos y el mocap en el Image Editor {#videos}
@kind melhoria
Los vídeos y secuencias de imágenes solo se decodifican al reproducir cuando están a la vista (un Image Editor o una vista
con textura): sin el lag de antes. En la pestaña Mocap, **Ver el vídeo en el Image Editor** muestra el vídeo siguiendo la
línea de tiempo, para comparar al pulir.
