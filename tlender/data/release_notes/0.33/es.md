# Tlender 0.33
@date 2026-11-20
@summary Mocap rehecho sobre RGB MoCap: su código vive dentro de Tlender y la pestaña Mocap es su flujo (ExMR, FlowHMR, GVHMR, varias personas, contactos, cara, exportar), con el cuerpo ajustado a la imagen. También: importar el FBX de RGB MoCap y una ventana Retarget para pasar el movimiento a cualquier personaje.

Estas son las notas de la versión 0.33: el mocap por vídeo rehecho sobre RGB MoCap y el retarget a cualquier personaje.

## RGB MoCap dentro de Tlender {#mocap-engine}
@kind novo
El código de RGB MoCap (MIT) viene en el paquete de Tlender. Usa los runtimes y los modelos de su instalación de RGB
MoCap, sin descargar nada de nuevo y sin cambiar esa instalación: Tlender monta una carpeta del motor a su lado. En
Preferencias > IA > Mocap la instalación se encuentra sola; allí están el estado, el gestor de modelos (descargar,
importar los que piden registro) e "Instalar motor" para quien aún no tiene RGB MoCap. Solo en el PC, con tarjeta NVIDIA.

## La nueva pestaña Mocap {#mocap-tab}
@kind novo
El mismo flujo de RGB MoCap: abra un vídeo, elija el tramo y el modelo (ExMR, FlowHMR o GVHMR, con sus opciones),
encuentre a las personas (una o varias, marcando quién entra) y haga clic en Reconstruir 3D. La corrección de contactos
quita el deslizamiento de pies y manos; los contactos aparecen en la línea de tiempo y se pueden editar antes de
"Aplicar corrección". La cara se puede rastrear y va a las shape keys de una malla. El resultado entra en la escena como
el mismo armature del FBX de RGB MoCap (uno por persona), y Exportar genera FBX o BVH como él.

## Cuerpo ajustado a la imagen {#mocap-fit}
@kind melhoria
"Ajustar a la imagen" (activado) recoloca el cuerpo en cada fotograma por los puntos del cuerpo en la imagen, manteniendo
la pose del modelo. Medido en un vídeo de webcam contra la captura de dos cámaras: el error del cuerpo en el mundo bajó
de 13,5 cm (el resultado de RGB MoCap) a 9 cm. La vista previa de la cámara dibuja los huesos sobre el vídeo, y "Cámara en
la escena" crea la cámara del vídeo con él de fondo.

## Importar el FBX de RGB MoCap {#fbx-rgbmocap}
@kind novo
El FBX exportado por RGB MoCap entra con el esqueleto reconocido y el mapa de personaje listo, el reposo T o A, el
fotograma de referencia y los fps correctos. La animación de la cara (.txt ARKit o CSV de Live Link Face) va a las shape
keys en Archivo > Importar.

## Ventana Retarget {#retarget-window}
@kind novo
Archivo > Importar de un FBX o BVH de mocap abre sola la ventana Retarget: el origen y el destino lado a lado, cada parte
del cuerpo en una silueta (verde asignada, amarilla dudosa, roja faltante), clic para corregir, vista previa en vivo igual
al horneado, "En el sitio", ajuste por hueso y hornear en una acción nueva o una capa, de una acción o varias. El cálculo
del retarget ahora es el de RGB MoCap: en el mismo personaje Mixamo queda a 1,4 cm de su resultado (antes 13 cm).

## Eliminado {#mocap-old}
@kind melhoria
La antigua pestaña de 6 pasos y el puente "Cuerpo por FlowHMR (externo)" salieron del PC (la pestaña antigua sigue en
Tlender Mobile).
