# Tlender 0.25
@date 2026-11-13
@summary Modelado y animación revisados: una barra por categorías, herramientas nuevas del mercado, barras del animador por etapa, espacios en el mundo, dibujo 2D, física e iconos nuevos en dos tonos.

Estas son las notas de la versión 0.25: el modelado y la animación revisados para ser más profesionales y más fáciles de
entender, con lo mejor de otros programas e iconos nuevos.

## Una barra de modelado por categorías {#modeling-bar}
@kind melhoria
En el Modo Edición las dos barras se volvieron una, sin herramientas repetidas, dividida en Extruir y crear, Cortar,
Aristas y bordes, Deformar y Limpiar y unir. En el Modo Objeto el grupo Modelado (booleanos, corte dibujado,
modificadores rápidos, unir) aparece en todas las pestañas. La ayuda de cada herramienta dice qué hace y cómo usarla, la
barra de estado muestra el paso siguiente, el valor escrito aparece en la vista y Mayús+Q abre el menú circular de
modelado.

## Herramientas de corte y topología {#modeling-cut}
@kind novo
Multi-Cut (cortar punto a punto e insertar loops, con ajuste cada 1/4), Connect, Smart Extrude (hacia fuera se funde,
hacia dentro corta), Cerrar agujero pasando el ratón sobre él, Coser dos bordes abiertos y Soldar en el objetivo
arrastrando un vértice sobre otro.

## Chaflanes y deformación {#modeling-bevel}
@kind novo
Press Pull (la acción cambia según la selección), Cambiar el bisel ya hecho (ancho, chaflán o redondeo, Quad Chamfer),
Deshacer bisel, falloff lineal con Twist y Taper, y el centro de la acción elegido con un clic en la malla.

## Animación organizada por etapa {#anim-stages}
@kind melhoria
Las barras de animación siguen el trabajo del animador: Bloquear, Spline y Pulir, con la etapa en la barra de estado.
Las herramientas de personaje están a la vista, las ayudas explican cada herramienta, los deslizadores muestran el valor
en la vista y Alt+K abre el menú circular del animador.

## Espacios y transformación en el mundo {#anim-spaces}
@kind novo
Cambiar el espacio de un control sin salto, espacio temporal de ida y vuelta, copiar y pegar la posición en el mundo
(también en espejo), fijar en el mundo (pie en el suelo, mano en la mesa), grupos de keys y smart bake solo en las keys.

## Ver mejor el movimiento {#anim-visual}
@kind novo
Dibujo 2D por fotograma sobre la vista (lápiz, flechas y texto, que pueden salir en el playblast), editor de fantasmas,
rastreador de arcos de cualquier punto de la malla, gráfico de espaciado y ayuda de física con el centro de masa y la
parábola de los saltos.

## Iconos nuevos {#icons}
@kind melhoria
Los iconos del modelado y de la animación se redibujaron en dos tonos: cada herramienta tiene su propio dibujo, con lo
que cambia (el vértice, la arista, la cara, la key, la curva) en naranja.
