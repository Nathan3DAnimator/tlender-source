# Tlender 0.15
@date 2026-10-31
@summary Vertex Paint, los colores de vértice de los archivos de Blender y los modificadores Mask, Surface Deform y Mesh Deform.

Estas son las notas de la versión 0.15: el Modo Pintura de vértices, los atributos de color (importados de Blender,
pintados, leídos por los materiales y llevados por los modificadores) y tres modificadores nuevos que usan los archivos
de Blender.

## Modo Pintura de vértices {#vertex-paint}
@kind novo
Como en Blender: con una malla activa, Ctrl+Tab abre la rueda de modos con el Modo Pintura de vértices (también en el
selector de modo de la cabecera). El pincel pinta el atributo de color activo; sin ninguno, el modo crea "Color",
blanco.
- Herramientas Dibujar, Desenfocar, Promedio y Difuminar; Dibujar mezcla con Mezclar, Añadir, Restar, Multiplicar,
  Aclarar, Oscurecer, Borrar alfa y Añadir alfa.
- Color principal y segundo color (intercambiar con <>), F cambia el radio, Shift+F la fuerza, S o Ctrl+clic derecho
  toma el color de la superficie, Shift+K rellena toda la malla.
- Solo frente, Máscara de caras (solo las caras seleccionadas en Modo Edición) y Acumular.
- En Sólido la malla muestra los colores que pintas; cada trazo es un paso de deshacer.
![Pintando la camisa en el Modo Pintura de vértices](vertex_paint.png)

## Atributos de color {#color-attributes}
@kind novo
- Propiedades > Datos de la malla > Atributos de color: la lista de la malla; clic para dejar uno activo, doble clic
  renombra, + añade y la papelera quita.
- El nodo Atributo de color (vacío: el activo) y el nodo Atributo leen los colores en el render, en la vista Renderizada
  y ahora también en la Vista previa del material.
- Los modificadores llevan los colores: Mirror, Subdivision, Solidify, Array, Bevel, Boolean, Weld y los demás.

## Modelos de Blender con colores de vértice {#blend-colors}
@kind correcao
El reporte "Problema com esse modelo": el personaje importado llegaba gris porque sus materiales toman el color de los
colores de vértice (pintados en el Vertex Paint de Blender), que el importador no leía. Ahora los atributos de color
entran al importar (los colores en bytes convertidos como en Blender, el atributo por defecto primero) y el personaje
queda igual que en Cycles.
- Los objetos ocultos en el render en Blender (la caja del rig, cortadores) quedan fuera del render, y los mostrados como
  Alambre o Caja entran así.
![El modelo del reporte renderizado en Tlender](policial.png)

## Modificadores Mask, Surface Deform y Mesh Deform {#new-modifiers}
@kind novo
Las sugerencias de los modificadores que faltaban, también al importar y exportar .blend.
- Mask: muestra solo los vértices de un grupo de vértices (o de los grupos de los huesos seleccionados de una armature),
  con umbral e invertir.
- Surface Deform: la malla sigue la superficie de otro objeto (ropa sobre el cuerpo). Vincular guarda el lugar de cada
  vértice en las caras más cercanas del objetivo en reposo; Atenuación, Fuerza y grupo de vértices. En ropa sobre un
  cuerpo con rig, el resultado es igual al de Blender.
- Mesh Deform: una jaula cerrada deforma la malla de dentro (coordenadas de valor medio; las de Blender son armónicas y
  quedan muy cerca).
