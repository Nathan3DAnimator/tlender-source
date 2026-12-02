# Tlender 0.32
@date 2026-11-20
@summary Mocap con RGB MoCap como motor: la pestaña Mocap corre FlowHMR o ExMR de una instalación de RGB MoCap y Tlender recoloca el cuerpo en cada fotograma por la imagen, con el lugar del cuerpo cerca de 40% más preciso que RGB MoCap con el mismo modelo.

Estas son las notas de la versión 0.32: el mocap de una cámara con modelos temporales de cuerpo entero.

## RGB MoCap como motor {#mocap-rgbmocap}
@kind novo
Si tienes RGB MoCap instalado (con los modelos descargados en su Model Manager), indica su carpeta en Preferencias > IA >
FlowHMR. En el paso Rastrear de la pestaña Mocap, con una cámara, marca "Cuerpo por FlowHMR (externo)" y elige el modelo
temporal: FlowHMR o ExMR. La pestaña corre el modelo por esa instalación, con cámara fija y, si quieres, su corrección de
contactos ("Posprocesar"). La primera vez un video de 30 segundos tarda unos minutos; las siguientes, menos de uno. Solo
en PC, con placa NVIDIA.

## Cuerpo recolocado por la imagen {#mocap-fit-picture}
@kind melhoria
Los modelos temporales aciertan la pose, pero el lugar y el giro del cuerpo en el mundo derivan a lo largo del video. Con
"Ajustar a la imagen" (activado), Tlender encuentra la cámara por los puntos del cuerpo en la imagen y recoloca el cuerpo
en cada fotograma, manteniendo la pose del modelo. Medido en un video de webcam contra una captura de dos cámaras: el
error del cuerpo en el mundo bajó de 16 cm (FlowHMR de RGB MoCap) a 9 cm, y de 14 cm (ExMR) a 10 cm, sin temblar más.
