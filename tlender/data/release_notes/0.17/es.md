# Tlender 0.17
@date 2026-11-04
@summary La F del Modo Edición como la de Blender, aristas sin cara que se seleccionan, la opción de recibir las versiones Beta, R y S en el Graph Editor y los reportes del 3/11.

Estas son las notas de la versión 0.17, hecha a partir de los reportes y sugerencias que enviaron el 3/11. ¡Gracias a
todos los que los enviaron!

## La F rellena como en Blender {#fill}
@kind melhoria
El reporte "El Modo Edición no admite F para rellenar" y el pedido de que la F funcione como la de Blender.
- Una arista de borde: la F hace la cara con las aristas vecinas del borde y deja seleccionada la arista de enfrente,
  para que la siguiente F siga cerrando el agujero (como la F2 de Blender).
- Varios bucles cerrados a la vez: una cara en cada uno (varios agujeros con una sola F).
- Dos aristas o cadenas separadas: la cara entre ellas, uniendo sus extremos sin cruzar. Una cadena y un vértice fuera
  de ella: la cara pasa por el vértice.
- Redes de aristas con ramas: una cara en cada espacio cerrado, sin cubrir el contorno de afuera, todas hacia el mismo
  lado.
- Dos o más caras seleccionadas se vuelven una sola, y la F ya no crea una cara encima de otra que ya existe.

## Aristas sin cara en el Modo Edición {#loose-edges}
@kind melhoria
Las aristas que no forman parte de ninguna cara (hechas con la F en dos vértices o extruyendo vértices) ahora se editan
como las demás.
- Selecciónelas con clic, caja, L y Alt+clic (que toma la cadena entera de aristas sueltas).
- Toman el color de selección cuando están seleccionadas, y la F las usa para hacer caras.

## Usar la versión Beta de Tlender {#beta-channel}
@kind novo
En Preferencias > Interfaz, la opción Usar la versión Beta de Tlender.
- Marcada: Tlender ofrece también las versiones Beta (las que terminan en _b) cuando sean más nuevas que la suya.
- Desmarcada: solo las versiones Release. Si está en una Beta, ofrece volver a la Release.
- Al cambiar la opción, busca de nuevo en el momento.

## Girar y escalar keys en el Graph Editor {#graph-rotate-scale}
@kind novo
El reporte "R en el Graph Editor": R gira y S escala las keys y los manejadores seleccionados, como en Blender,
alrededor del pivote elegido en la cabecera (centro de la caja, cursor 2D o centros individuales). Clic o Enter
confirma; clic derecho o Esc cancela.

## GG en un vértice desliza hacia cualquier lado {#vertex-slide}
@kind melhoria
El reporte sobre GG en el vértice: solo deslizaba por la primera arista. Ahora la arista sigue la dirección del ratón,
como el Vertex Slide de Blender.

## Cabeceras con desplazamiento {#header-scroll}
@kind melhoria
En pantallas pequeñas, una cabecera más ancha que su área se desplaza de lado con la rueda o el botón del medio del
ratón, como en Blender.

## Correcciones {#fixes}
@kind correcao
- Arrastrar una key por encima de otra borraba la de abajo; ahora las dos quedan mientras arrastra y solo la que soltó
  ocupa el cuadro (Timeline, Dope Sheet y Graph Editor).
- El programa podía cerrarse en la pestaña Texturing (selección por ID).
