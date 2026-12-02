# Tlender 0.34
@date 2026-11-20
@summary Mocap rehecho sobre RGB MoCap, dentro de Tlender: varios vídeos y ángulos, personas, contactos, cara, muñeco 3D y root motion; y un Retarget nuevo, como editor, para llevar el cuerpo y la cara del mocap a cualquier personaje (shape keys o huesos), con perfiles guardados por rig.

Estas son las notas de la versión 0.34: el mocap por vídeo rehecho sobre RGB MoCap y el retarget a cualquier personaje.

## RGB MoCap dentro de Tlender {#mocap-engine}
@kind novo
El código de RGB MoCap (MIT) viene en el paquete y usa los runtimes y modelos de su instalación de RGB MoCap, sin
descargar de nuevo y sin cambiar esa instalación. En Preferencias > IA > Mocap: la instalación encontrada sola, el
gestor de modelos (descargar e importar los que piden registro) e "Instalar motor". Solo en el PC, con tarjeta NVIDIA.

## La nueva pestaña Mocap {#mocap-tab}
@kind novo
El flujo de RGB MoCap: abra uno o **varios vídeos** (cada uno como "Persona nueva" u "Otro ángulo de" otro vídeo, con la
sincronía automática), gire el vídeo si está de lado o al revés, elija el modelo (ExMR, FlowHMR, GVHMR), encuentre a las
personas y haga clic en Reconstruir 3D. La barra muestra la etapa, el porcentaje y el tiempo restante. La corrección de
contactos quita el deslizamiento de pies y manos (contactos editables en la línea de tiempo); la cara va a shape keys;
Exportar genera FBX o BVH. El resultado entra en la escena como el armature de RGB MoCap con un **muñeco 3D** del cuerpo
de la persona, y **Root motion** elige si anda por el mundo o se queda en el sitio (en la escena y en el Exportar).

## Más fiel {#mocap-quality}
@kind melhoria
"Ajustar a la imagen" recoloca el cuerpo en cada fotograma por los puntos de la imagen; con dos ángulos, las cámaras se
juntan. Medido en una toma de webcam + celular contra las dos cámaras: el error del cuerpo en el mundo bajó de 13,5 cm
(RGB MoCap) a 9 cm con la webcam y 7,1 cm con los dos ángulos juntos. La vista previa del vídeo sigue la escena en tiempo
real y dibuja los huesos encima.

## Importar el FBX de RGB MoCap {#fbx-rgbmocap}
@kind novo
El FBX exportado por RGB MoCap entra con el esqueleto reconocido y el mapa listo, el reposo T o A, el fotograma de
referencia y los fps correctos; la animación de la cara (.txt ARKit o CSV de Live Link Face) va a las shape keys.

## Retarget a cualquier personaje {#retarget}
@kind novo
**Retarget** ahora es un editor (en el menú de editores, grupo Animación, en un área o ventana suelta; también en Window >
Retarget... y en el botón de la pestaña Mocap). Origen y destino lado a lado con las partes del cuerpo en siluetas
(verde, amarillo, rojo), clic para corregir, vista previa igual al horneado, "En el sitio", ajuste por hueso y hornear en
acción o capa. La **cara** liga cada una de las 52 expresiones a una shape key o a un hueso/control, con "probar" y mapa
automático. Los **perfiles** guardan cuerpo, cara y opciones por rig y se aplican solos al próximo personaje con el mismo
rig.

## Retarget correcto en rigs reales {#retarget-rigs}
@kind correcao
El cálculo del retarget ahora es el de RGB MoCap (1,4 cm de su resultado en un personaje Mixamo; antes 13 cm). Rigs que no
funcionaban pasan a funcionar: Auto-Rig Pro en FBX, rigs con vestido, rigs de juego, rigs que copian otro rig, piernas en
IK con polo (la rodilla ya no salta con la pierna estirada) y rigs que estiran los miembros (pasan a FK solos).

## Correcciones {#fixes}
@kind correcao
- La ventana Episodio ya no cierra el programa al abrir la lista de episodios.
- El actualizador consulta las versiones por un servidor propio con caché: el límite de consultas de GitHub ya no molesta.
- La antigua pestaña de 6 pasos y el puente "Cuerpo por FlowHMR (externo)" salieron del PC (siguen en Tlender Mobile).
