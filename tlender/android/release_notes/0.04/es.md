# Tlender Mobile 0.04
@date 2026-11-04
@summary Actualizar desde la app funciona, la animación de apertura llegó al móvil y el texto de los nodos cabe en sus cajas.

Estas son las notas de la versión 0.04 de Tlender Mobile: la actualización desde la propia app, la apertura animada y
los nodos legibles en el móvil.

## Actualizar desde la app {#mobile-update}
@kind correcao
Actualizar desde Tlender Mobile daba "La actualización no se descargó: no se pudo leer el paquete": el móvil no sabía
comprobar la firma del paquete descargado. Ahora lo descarga, lo comprueba y abre el instalador de Android (la primera
vez Android pide permiso para instalar apps de esta fuente). Si tienes la 0.03 o anterior, instala esta versión una vez
desde la página de la release; las siguientes llegan por la app.

## Animación de apertura {#mobile-intro}
@kind novo
La animación del símbolo de Tlender que abre el programa en el PC (las partículas, la malla, la pintura y el anillo, con
el nombre de cada etapa) ahora también aparece al abrir Tlender Mobile, a pantalla completa mientras la app carga. Un
toque la salta.

## Texto de los nodos del tamaño correcto {#node-text-scale}
@kind correcao
En el móvil el texto de los nodos (materiales, mundo, compositor, simulación, multitudes, AnimGraph) salía unas tres
veces más grande que sus cajas y rompía el dibujo de los nodos. Ahora el texto sigue el zoom del editor, del tamaño de
las cajas y los campos.
