# Tlender Mobile 0.32
@date 2026-12-01
@summary Grease Pencil para dibujar y animar en 2D con el dedo o el lápiz, grupos de nodos y Pointiness, y correcciones.

Estas son las notas de la versión 0.32 de Tlender Mobile, con lo que cambió desde la 0.31.

## Atención: formato de archivo nuevo {#formato}
@kind melhoria
> Los archivos .tlend guardados en esta versión usan el formato 108. Las versiones anteriores de Tlender y de Tlender
Mobile no abren esos archivos: avisan que son de una versión más nueva. Esto pesa sobre todo en las escenas con Grease
Pencil o grupos de nodos, que las versiones anteriores no tienen. Los archivos antiguos siguen abriendo normalmente en
esta versión. Si abres los mismos archivos en una versión anterior (en la PC o en otro dispositivo), guarda una copia
antes de guardar.

## Grease Pencil: dibujar y animar en 2D {#grease-pencil}
@kind novo
En **Añadir > Grease Pencil > En blanco**, en la **pestaña 2D Animation** (junto a Animation: **Crear proyecto 2D**
prepara en la escena actual cámara frontal, fondo blanco, capas y materiales) o con **Animación 2D** en la pantalla de
inicio, puedes dibujar directamente en la escena.
- **Modo Dibujo** con el dedo o el lápiz (se lee la presión del lápiz), estabilizador y suavizado, y borrador por
  punto, por trazo o por caja.
- La barra táctil tiene las herramientas del Grease Pencil: dibujar, borrar, rellenar, formas, caja e interpolar. Con
  dos dedos la vista sigue girando sin dibujar.
- **Capas** con opacidad, ocultar y bloquear, y **onion skin** para ver los fotogramas vecinos.
- **Fotogramas clave** en la Línea de tiempo y en el Dope Sheet: duplicar, copiar y pegar.
- **Cubo de relleno**, con la opción de cierre de huecos.
- **Formas**: rectángulo, círculo, línea, polilínea, arco y curva.
- **Modo Edición** por trazo: seleccionar, mover, rotar y escalar, eliminar, duplicar y cambiar el material.
- **Interpolar** entre dos claves o en secuencia.
- El dibujo aparece en el render, sobre la escena.

## Grupos de nodos y Pointiness {#nos}
@kind novo
- Los archivos con **grupos de nodos** de shader (creados por la IA en Tlender para PC) también abren en el celular.
  Todavía no hay editor visual para ellos.
- El nodo **Geometría** tiene la salida **Pointiness** (como en Cycles), útil para el desgaste en las aristas.
- Las herramientas nuevas de IA (MCP) de esta versión se hicieron y probaron en Tlender para PC.

## Correcciones {#correcoes}
@kind correcao
- La app podía cerrarse sola al reconstruir la vista **Renderizada**.
- **Deshacer más seguro**: un paso que no cabe en la memoria se descarta con un aviso, en vez de cerrar la app. El
  límite de memoria del deshacer ahora cuenta todo lo que guarda.
- El informe de crash ahora dice cuánta memoria de video y de deshacer estaba en uso.
- Descartar las copias empaquetadas ya no borra las imágenes que solo existen dentro del .tlend.
- El manual ahora muestra la **negrita** en vez de los asteriscos.
- **Privacidad**: la app ya no lleva rutas de carpetas de la computadora en que se generó.

## Lo que todavía no está listo {#pendente}
@kind melhoria
- Los nodos **AO**, **Bevel** y **Wireframe** todavía no tienen efecto en el render.
- Los grupos de nodos todavía no tienen editor visual.
- El Grease Pencil todavía no se probó con lápiz en un dispositivo real; avísanos si algo no responde.
