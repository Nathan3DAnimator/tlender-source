# Tlender 0.51
@date 2026-12-01
@summary Grease Pencil para dibujar y animar en 2D, muchas más herramientas para IA por MCP, grupos de nodos y Pointiness, y correcciones de bloqueos.

Estas son las notas de la versión 0.51, con lo que cambió desde la 0.50.

## Atención: formato de archivo nuevo {#formato}
@kind melhoria
> Los archivos .tlend guardados en esta versión usan el formato 108. Las versiones anteriores de Tlender (como la 0.50
y la 0.48) no abren esos archivos: avisan que son de una versión más nueva. Esto pesa sobre todo en las escenas con
Grease Pencil o grupos de nodos, que las versiones anteriores no tienen. Los archivos antiguos siguen abriendo
normalmente en esta versión. Si todavía usas una versión anterior en otra computadora, guarda una copia antes de guardar.

## Grease Pencil: dibujar y animar en 2D {#grease-pencil}
@kind novo
En **Añadir > Grease Pencil > En blanco**, en la **pestaña 2D Animation** (junto a Animation: **Crear proyecto 2D**
prepara en la escena actual cámara frontal, fondo blanco, capas y materiales, como el 2D Animation de Blender) o con
**Animación 2D** en la pantalla de inicio, puedes dibujar directamente en la escena.
- **Modo Dibujo** con lápiz sensible a la presión, estabilizador y suavizado, y borrador por punto, por trazo o por
  caja (**B**). La punta de borrador del lápiz borra.
- **Capas** con opacidad, ocultar y bloquear, y **onion skin** para ver los fotogramas vecinos.
- **Fotogramas clave** en la Línea de tiempo y en el Dope Sheet: duplicar (Shift+D), copiar y pegar.
- **Cubo de relleno**, con la opción de cierre de huecos.
- **Formas**: rectángulo, círculo, línea, polilínea, arco y curva.
- **Modo Edición** por trazo: seleccionar, mover, rotar y escalar (G, R, S), eliminar, duplicar y cambiar el material.
- **Interpolar** entre dos claves (Ctrl+E) o en secuencia (Ctrl+Shift+E).
- El dibujo aparece en el render (**F12** y `--render`), sobre la escena, en todos los motores.
- En el celular y en el táctil, la barra táctil tiene las herramientas del Grease Pencil: dibujar, borrar,
  rellenar, formas, caja e interpolar.

## Más herramientas para IA (MCP) {#mcp}
@kind novo
Una IA conectada por MCP (Preferencias > IA) ahora puede hacer mucho más por sí sola:
- **Modelado**: crear mallas por vértices y caras, seleccionar y operar en la malla (extruir, inset, bevel, loop cut,
  subdividir, fusionar por distancia, bisect, triangular y otras), desplegar UVs, duplicar, unir y separar objetos,
  esculpir por puntos, pintar texturas, aplicar calcomanías y medir y probar superficies.
- **Rig y animación**: crear huesos, vincular la malla con pesos automáticos, ajustar pesos, posar, crear y editar
  claves, shape keys, restricciones (IK incluida), drivers y propiedades personalizadas.
- **Shading**: leer y escribir los valores de los nodos, editar el World y el cielo, crear imágenes dentro del archivo
  y hornear mapas.
- **Render**: la IA puede renderizar desde la cámara de la escena o desde otro ángulo, en un fotograma elegido, en una
  región y con resolución y denoise propios, para revisar su propio trabajo.
- **Weighted Normal** por la IA, para dejar correctas las normales de objetos biselados.

## Grupos de nodos y Pointiness {#nos}
@kind novo
- **Grupos de nodos** de shader: un grupo puede usarse en varios materiales y en el World, y se guarda en el archivo.
  Por ahora los crea y edita la IA (MCP); todavía no hay editor visual para ellos.
- El nodo **Geometría** tiene la salida **Pointiness** (como en Cycles), útil para el desgaste en las aristas, en todos
  los motores de render y en la Vista previa de material.

## Correcciones {#correcoes}
@kind correcao
- Tlender podía cerrarse solo al reconstruir la vista **Renderizada** (el crash de la 0.50 Beta).
- **Deshacer más seguro**: un paso que no cabe en la memoria se descarta con un aviso, en vez de colgar el programa. El
  límite de memoria del deshacer ahora cuenta todo lo que guarda, y el valor automático es un cuarto de la memoria de la
  computadora.
- Cuando la pantalla se queda congelada mucho tiempo, Tlender graba un registro del bloqueo solo en tu computadora
  (nunca se envía), para ayudar a encontrar la causa.
- **Ray Tracing**: importar y borrar varias veces el mismo modelo ya no rehace toda la escena, con muchos menos tirones.
- Descartar las copias empaquetadas ya no borra las imágenes que solo existen dentro del .tlend.
- El manual ahora muestra la **negrita** en vez de los asteriscos.
- **Privacidad**: el paquete ya no lleva el archivo de símbolos (.pdb) ni rutas de carpetas de la computadora en que se
  generó.
- **Mocap**: Tlender busca la instalación de RGB MoCap en todos los discos. Si no la encuentra por sí solo, la primera
  vez puede pedir la carpeta en Preferencias > IA.

## Lo que todavía no está listo {#pendente}
@kind melhoria
- Los nodos **AO**, **Bevel** y **Wireframe** todavía no tienen efecto en el render.
- Los grupos de nodos todavía no tienen editor visual.
- El Grease Pencil todavía no se probó con lápiz en todos los dispositivos.
