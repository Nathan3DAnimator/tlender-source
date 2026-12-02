# Tlender 0.31
@date 2026-11-20
@summary Mocap en tus personajes: Aplicar prepara cualquier rig humano solo, el personaje queda firme (sin temblar ni andar por el mundo), las caras de rigs Auto-Rig Pro van por sus controles, se detecta la lengua y el polish tiene su propia capa. También: sin giros del cuerpo, rastreo 3 veces más rápido, verificar con Claude y dos cámaras (webcam y celular). Desde la beta: pies en el piso sin saltitos, piernas fuera del cuadro que ya no tiran y (en PC) el cuerpo por FlowHMR.

Estas son las notas de la versión 0.31: el mocap por vídeo aplicado a un personaje de verdad (un rig Auto-Rig Pro), corregido donde fallaba.

## Aplicar en cualquier personaje {#mocap-any-rig}
@kind melhoria
Un personaje recién importado (un .blend con Auto-Rig Pro, por ejemplo) ya aparece en el paso Aplicar como "rig humano" y
se prepara al aplicar, sin pasar antes por Pose > Preparar personaje.

## Personaje firme {#mocap-steady}
@kind correcao
Con una sola cámara, la cadera del personaje andaba decenas de metros estando quieto y el cuerpo temblaba de cuadro a
cuadro. Ahora el lugar en el suelo solo sigue el vídeo cuando se ven la cadera y una pierna, y un filtro sin retraso
quita el temblor y los saltos de un cuadro, manteniendo los gestos (unas 8 veces menos temblor). La columna ya no se dobla
para alcanzar las manos del vídeo y, cuando se ve la cara, la cabeza sigue el rastreo de la cara.

## Caras en rigs Auto-Rig Pro {#mocap-arp-face}
@kind correcao
La cara iba a los huesos por un ajuste de puntos que torcía la boca y fruncía las cejas en rigs Auto-Rig Pro. Ahora las
52 expresiones van directo a los controles de la cara (mandíbula, labios, comisuras, párpados, cejas, mejillas, ojos y
lengua), y aplicar la cara tarda cerca de 1 segundo.

## Lengua {#mocap-tongue}
@kind novo
El mocap de la cara ahora detecta la lengua afuera (tongueOut) por la imagen de la boca y la lleva a los huesos de la
lengua del personaje. Es aproximado: funciona mejor con la boca abierta y buena luz.

## Dos capas para el polish {#mocap-layers}
@kind novo
Aplicar crea la capa del mocap (la base, editable: crea o borra claves en ella) y, encima, una capa de ajustes vacía y ya
activa, para cambiar poses sin estropear el mocap. La base puede tener menos claves (solo donde el movimiento lo pide, sin
el temblor del vídeo), lo que facilita editarla.

## Sin giros del cuerpo {#mocap-no-spin}
@kind correcao
Con una sola cámara, el personaje a veces daba una vuelta entera con el cuerpo o torcía el torso durante algunos
cuadros (sobre todo cuando el actor se acercaba a la cámara y solo se veían la cara y los hombros). Ahora esos giros que
van y vienen se deshacen, la columna se dobla como una columna de verdad y los brazos ya no saltan entre un cuadro y otro
del video. Una pierna que aparece en medio de la imagen (sentado en la silla con la pierna levantada, por ejemplo) ahora
se sigue.

## Rastreo 3 veces más rápido {#mocap-faster}
@kind melhoria
La cara se rastrea al mismo tiempo que el cuerpo, leyendo el video una sola vez, y la búsqueda de la cara en los cuadros
donde se pierde ahora es liviana: un video de 35 segundos que tardaba cerca de un minuto y medio ahora sale en unos 30
segundos. Los videos 4K se leen más de dos veces más rápido.

## Verificar con Claude {#mocap-claude}
@kind novo
En el paso Rastrear, con una cámara, la opción **Verificar con Claude** envía hasta 96 cuadros reducidos del video a
Claude (Anthropic), que dice hacia dónde mira el actor y qué partes del cuerpo aparecen. El mocap lo usa para no poner al
personaje de espaldas y para no inventar miembros fuera del cuadro. Necesita internet y tu clave de la API de Claude (el
campo aparece en la pestaña; se cobra en tu cuenta de Anthropic).

## Dos cámaras: webcam y celular {#mocap-two-cams}
@kind correcao
Los videos de celular grabados en vertical llegaban acostados; ahora entran en la posición correcta. Dos cámaras sin
sonido útil (el micrófono de la webcam apagado) se sincronizan por el movimiento del actor, la calibración funciona
aunque una de las cámaras no muestre los pies, y una pierna que ve una sola cámara sigue a esa cámara en lugar de quedar
suelta.

## Pies en el piso sin saltitos {#mocap-feet}
@kind melhoria
La limpieza del mocap ahora usa las ideas de contacto de RGBMocap, cada una medida antes de entrar: la altura de la
cadera sigue una curva suave que deja los pies quietos en el piso (en la prueba de una cámara, la cadera que andaba
4,4 m parado de pie pasó a andar 2,8 m), la entrada y la salida de cada pie trabado ocurren fuera del apoyo y sin
tirón, y un salto de verdad (los dos pies en el aire) queda como está, sin volverse contacto.

## Piernas fuera del cuadro ya no tiran {#mocap-guess}
@kind correcao
Con una cámara, la red 3D adivina dónde están las rodillas y los pies aunque estén fuera de la imagen, y esas
adivinanzas tiraban de las piernas hacia cualquier lado. Ahora la estimación 3D de un hueso solo cuenta cuando la red
dice que lo ve de verdad.

## Cuerpo por FlowHMR (externo) {#mocap-flowhmr}
@kind novo
El paso Rastrear, con una cámara, puede usar FlowHMR: un modelo temporal de cuerpo entero (Apache 2.0) que mira todo el
video de una vez y tiembla mucho menos que las redes cuadro a cuadro. Corre fuera de Tlender, en un entorno Python tuyo
con PyTorch y una placa NVIDIA: el script `tools/flowhmr_setup.ps1` instala lo que es público y explica lo que necesita
registro (SAM 3D Body y el modelo SMPL-H). Después basta indicar la carpeta en Preferencias > IA > FlowHMR y marcar
"Cuerpo por FlowHMR (externo)" en la pestaña Mocap. Tarda unos minutos por video. Solo en PC.
