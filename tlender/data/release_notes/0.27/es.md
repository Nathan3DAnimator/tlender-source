# Tlender 0.27
@date 2026-11-14
@summary Materiales de cualquier tipo con una biblioteca y capas, nuevos shaders (Toon, Metálico, Refracción, película fina, dispersión), varias escenas por archivo, portales entre escenas y MCP para conectar Tlender a una IA.

Estas son las notas de la versión 0.27: materiales más completos y más fáciles de crear, varias escenas en el mismo
archivo con portales entre ellas y la conexión con asistentes de IA.

## Nuevos shaders {#shaders}
@kind novo
Toon BSDF, Metálico (con el color del borde F82 o un metal físico de verdad) y Refracción. El Vidrio ganó anisotropía y
película fina (el arcoíris de las pompas de jabón y de las lentes tratadas), el Principled ganó dispersión (el arcoíris
del diamante) y la Capa de shader apila materiales como en MaterialX. Funcionan en los tres renderizadores, y las
escenas que no los usan no se vuelven más lentas.

## Biblioteca de materiales {#mat-library}
@kind novo
Materiales listos con miniatura y búsqueda (metales, vidrio, piel, tela, toon y otros): un clic pone el material en el
objeto o como una capa sobre el material actual.

## Materiales en capas {#mat-layers}
@kind novo
Monta un material como una pila de capas con máscaras, como en Substance: Tlender genera los nodos por debajo, que
siguen editables en el Shader Editor.

## Parámetros e instancias de material {#mat-instances}
@kind novo
Expón los valores que importan de un material y crea instancias de él: variaciones que siguen al material base sin
duplicar los nodos. Arrastrar una imagen al editor crea el nodo de textura correcto, y cada entrada tiene un consejo que
explica lo que hace.

## Varias escenas por archivo {#scenes}
@kind novo
Crea escenas nuevas, copia la configuración, haz una Copia vinculada (los mismos objetos) o una Copia completa y cambia
desde el selector de arriba. La escena que no está a la vista no calcula ni ocupa la tarjeta gráfica, así que no pesa.
Cada escena tiene sus View Layers, y las escenas van y vuelven en el .blend.

## Escena dentro de escena {#scene-embed}
@kind novo
Incorpora una escena en otra como superposición (una interfaz encima), como shadow catcher para componer o como una
instancia con transformación.

## Portales entre escenas {#portals}
@kind novo
Un portal une dos escenas por una superficie de cualquier forma, que existe en los dos lados. Por el portal se ve la
otra escena en Ray Tracing, Render X y Tiempo real; un objeto que lo atraviesa aparece cortado en los dos lados, sin
saltos; y la cámara de la vista pasa de una escena a la otra. Por ahora, la física de un objeto no sigue simulando
después de cruzar.

## Conexión con IA (MCP) {#mcp}
@kind novo
En Preferencias > IA, Tlender puede recibir un asistente de IA por MCP: lee la escena, crea y edita objetos y
materiales, ejecuta comandos y renderiza para ver el resultado. Viene desactivado; solo acepta conexiones del mismo
ordenador, con una clave; eliges si la IA solo lee o también edita, y cada acción suya entra en deshacer. Una referencia
de la API generada del propio programa ayuda a la IA a encontrar el comando correcto a la primera.
