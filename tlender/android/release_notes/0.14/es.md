# Tlender Mobile 0.14
@date 2026-11-19
@summary Mocap con vídeos de verdad: lo que no aparece en el vídeo se queda quieto en lugar de agitarse, y la cara ganó una vista previa 3D y la malla sobre el vídeo.

Estas son las notas de la versión 0.14 de Tlender Mobile: correcciones del mocap por vídeo hechas con grabaciones reales de webcam.

## Lo que no aparece en el vídeo se queda quieto {#mocap-presence}
@kind correcao
En una webcam que muestra solo el torso, las piernas (y a veces un brazo) quedan fuera del cuadro, y las redes neuronales
inventaban esas partes en el borde de la imagen: el esqueleto se agitaba. Ahora cada parte sigue el vídeo solo mientras
aparece de verdad. Una parte que nunca aparece queda en pose T (piernas rectas, pies en el suelo). Si sale por poco tiempo
(hasta 2 s), se queda en la última pose vista (o, antes de aparecer, en la primera). Si sale por más tiempo, vuelve suave
a la pose T. En Rastrear > Ajuste fino > "Partes fuera del cuadro" se puede elegir sostener siempre la pose vista o
siempre la pose T.

## Vídeo de torso y brazos reconocido {#mocap-role}
@kind correcao
Un vídeo de webcam con la cara grande y los brazos en acción se tomaba como "solo cara", y el cuerpo ni se rastreaba.
Ahora pasa a "Los dos": cuerpo y cara.

## Vista previa 3D de la cara {#mocap-face-preview}
@kind novo
El paso Rastrear muestra una cabeza 3D con las 52 expresiones ARKit movidas por lo rastreado, girando como la cabeza del
vídeo ("Cabeza quieta" lo desactiva). "Malla en el vídeo" dibuja los ojos, los iris, las cejas, los labios y el contorno
de la cara sobre el vídeo, para ver al momento si el rastreo encaja. En un vídeo solo de cara la vista previa aparece
grande.

## Líneas del cuerpo más honestas {#mocap-overlay}
@kind melhoria
Sobre el vídeo, las líneas del cuerpo que no cuentan como vistas (puntos que la red adivinó fuera del cuadro) quedan
tenues, y en un vídeo solo de cara no aparecen.
