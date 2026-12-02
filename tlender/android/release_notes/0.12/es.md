# Tlender Mobile 0.12
@date 2026-11-14
@summary Sin esperar los kernels de la GPU: imagen al instante en F12 y en la vista Renderizada, compilación en segundo plano, caché por kernel y una barra de progreso real. Se retiraron los portales.

Estas son las notas de la versión 0.12 de Tlender Mobile: las novedades del PC 0.28, con el mismo código.

## Imagen al instante {#kernels-preview}
@kind desempenho
F12 y la vista Renderizada muestran la imagen casi al instante (en la escena de prueba, de 34,8 s a 0,6 s) con una vista
previa de materiales simplificados mientras termina el kernel completo, y cambian solos a él, sin pantalla negra. La
imagen final es la misma que si hubieras esperado.

## Kernels en segundo plano y guardados {#kernels-cache}
@kind desempenho
Los kernels compilan en segundo plano sin bloquear nada, empezando por lo que usa la escena abierta. Se guardan uno a
uno: la segunda apertura tiene todo listo en 0,3 s, y después de una actualización solo se recompila lo que cambió. La
caché ocupa menos (118 MB en lugar de 296 MB) y se limpia sola. En la primera apertura de esta versión se borra la caché
antigua y todo compila una vez, en segundo plano.

## Tiempo real compila más rápido {#kernels-realtime}
@kind desempenho
Tiempo real compila solo los grupos de nodos que usa la escena: del F12 a la imagen, de 128 s a 56 s en una escena con
muchos nodos.

## Una barra de progreso real {#kernels-bar}
@kind correcao
La barra "Compilando los kernels de la GPU" se quedaba quieta. Ahora avanza con el tiempo real y dice qué está
compilando y cuánto falta (por ejemplo, "kernel de la escena: 86%, faltan ~2 s").

## Portales retirados {#portals-removed}
@kind melhoria
Se retiraron los portales entre escenas de la 0.27. Los archivos guardados con portales siguen abriendo: el portal
desaparece, con un aviso. Las varias escenas, las View Layers y la escena dentro de escena se mantienen.
