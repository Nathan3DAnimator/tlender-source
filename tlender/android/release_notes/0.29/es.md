# Tlender Mobile 0.29
@date 2026-11-25
@summary Recorte inteligente con pines, sin pantalla verde, con mapas PBR y plano físico ante la cámara; tracking como el de RealScan.

Estas son las notas de la versión 0.29 de Tlender Mobile, las mismas de Tlender 0.48 del PC. En el móvil el recorte y los mapas PBR usan el camino propio (SAM, ViTMatte, MoGe-2 y Marigold solo están en el PC).

## Recorte inteligente con pines {#key}
@kind novo
La rotoscopia ahora separa a una persona o un objeto del fondo, sobre todo sin pantalla verde o azul. Haz clic con
círculos (pines) en lo que se queda y en lo que sale; SAM 2.1 hace la máscara y sigue el objeto por el vídeo, y
ViTMatte refina el borde, el pelo y las partes finas. Cada pin se puede mover, borrar o cambiar de lado, y la máscara
responde al instante. Los modelos los descarga una vez el propio Tlender (con la licencia y la suma de cada uno
comprobadas); sin ellos, un camino propio hace el recorte. El recorte sale en PNG de 16 bits o EXR.

| Prueba sintética | Antes | Ahora |
|---|---|---|
| Error en el pelo (SAD) | 14,9 | 2,5 |
| Error en el borde (SAD) | 1,9 | 0,45 |

## Borde limpio en vídeo {#borda}
@kind melhoria
El color del borde sale sin el color del fondo (en el pelo, el error de color bajó de 0,015 a 0,002), con despill y la
ayuda de la pantalla verde o azul cuando la hay. El recorte queda estable de un fotograma al otro.

## El recorte en la escena 3D {#plano}
@kind novo
**Recorte → plano en la cámara** pone el recorte como un plano físico delante de la cámara del tracking: la luz y las
sombras del 3D caen sobre él. Las áreas dibujadas y fijadas en la escena (por ejemplo el suelo) también quedan
visibles y siguen el movimiento de la cámara.

## Mapas PBR del recorte {#pbr}
@kind novo
Del recorte salen Albedo, Normal, Roughness y Metal, y un material listo para la luz 3D. La normal usa MoGe-2; el albedo
y la rugosidad usan Marigold, convertido en tu máquina la primera vez (su metálico es opcional). Sin los modelos, un
camino propio genera los mapas.

## Tracking como el de RealScan {#tracking}
@kind melhoria
El solve de la cámara ahora corrige el rolling shutter y la lente completa (con p1 y p2) y da el mismo resultado en cada
ejecución. En una toma del Galaxy S23 la focal coincide con la de RealScan al 0,08%. El rastreo es unas 100 veces más
rápido (un pasillo en 4K: de 81 min a 50 s), y hay un modo denso opcional, con miles de puntos.

## Calidad del tracking {#qualidade}
@kind novo
Un gráfico muestra el error de cada fotograma; se puede excluir un tramo, excluir los puntos por encima de un error y
ver los puntos coloreados por el error. Una cámara quieta (trípode) recibe un aviso: su focal no se puede medir.

## Tomas con ARCore {#arcore}
@kind novo
Tlender Mobile graba la toma con ARCore (pose, lente, planos, profundidad y luz), en el formato de RealScan, y la envía
al PC por Wi-Fi (solo en la red local, con límites de tamaño al recibir). En el PC la toma se convierte en la cámara, el
suelo, la malla de referencia y la luz de la escena.

## Correcciones {#correcoes}
@kind correcao
Una máscara que salía por el lateral del fotograma dibujaba mal el borde. Un .blend con un pelo inválido cerraba
Tlender al abrirlo.
