# Tlender 0.09
@date 2026-10-29
@summary Animación de apertura, Tlender abre casi el doble de rápido, el cierre del compositor con Motion Tracking corregido y el progreso del Todo automático.

Estas son las notas de la versión 0.09. Cada punto dice qué cambió y, en las optimizaciones, los números de antes y de ahora.

## Animación de apertura {#intro}
@kind novo
Mientras el programa carga, el símbolo de Tlender se forma en la pantalla, sin fondo, contando lo que hace el programa:
partículas vuelan y se convierten en los vértices (simulación), las aristas se unen en una malla de alambre que gira
hacia el frente (modelado), arcilla sube por la T y un pincel pinta sus colores (texturizado), y el anillo se dibuja a
lo largo de su camino con keyframes y una línea de tiempo (animación), soltando chispas. Luego un brillo y aparece el
programa.
- Un clic salta la animación.
- Preferencias > Interfaz > Animación de apertura la activa y desactiva.
![Las fases de la animación de apertura](abertura.png)

## Tlender abre más rápido {#startup}
@kind desempenho
El tiempo hasta la primera pantalla bajó casi a la mitad. DLSS ahora se inicia en segundo plano (hasta que esté listo,
el denoiser de la vista es OIDN), los iconos se dibujan en paralelo, los pipelines de la vista quedan en una caché en
disco, el dispositivo de GPU del humo solo se crea cuando corre una simulación de humo, y las tablas del render se
construyen mientras la tarjeta gráfica inicia. La ventana principal solo aparece con su primer cuadro listo.

| Etapa | Antes | Ahora |
|---|---|---|
| Hasta la primera pantalla | 4,3 s | 2,5 s |
| Iconos | 202 ms | 27 ms |
| Vista de volúmenes y humo | 190 ms | 1,5 ms |
| Primer cuadro | 290 ms | 60 ms |

## Cierre del compositor con Motion Tracking {#compositor-crash}
@kind correcao
Después del Todo automático de Motion Tracking, desplazar la línea de tiempo podía cerrar el programa: el compositor aún
leía los cuadros del clip en un hilo mientras la línea de tiempo los cambiaba. Ahora el cambio solo cancela la
composición en curso, que empieza de nuevo con los cuadros nuevos.

## Todo automático con progreso {#tracking-progress}
@kind melhoria
El Todo automático de Motion Tracking muestra su barra de progreso avanzando todo el tiempo, con la etapa en la que está
("2 de 5: resolviendo la cámara y la lente"), y la ventana ya no se congela mientras se resuelve la cámara. Esc cancela.

## Manual de los nodos de simulación {#sim-manual}
@kind melhoria
La referencia de nodos del manual ganó la familia Simulación: los 24 nodos de la pestaña Simulation, cada uno con todas
las entradas explicadas y un ejemplo. F1 sobre un nodo en el editor abre su página.

## Archivos de audio Ogg dañados {#ogg}
@kind correcao
Un archivo Ogg dañado podía tardar de 5 a 10 segundos en ser rechazado por el decodificador de Windows. Tlender ahora
revisa primero las páginas del archivo: usa solo la parte buena y rechaza al instante un archivo sin ninguna.

## Volúmenes VDB dispersos {#vdb}
@kind correcao
Una rejilla VDB con partes muy lejos unas de otras (un trozo suelto lejano, por ejemplo) quedaba fuera del render. Ahora
se renderiza normalmente, en la CPU y en la GPU.
