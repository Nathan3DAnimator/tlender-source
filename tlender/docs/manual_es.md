# Introducción {#intro}
Tlender es un editor 3D inspirado en Blender, centrado en modelado básico, rigging, animación y render rápido. Este capítulo muestra la interfaz, los archivos y cómo configurar el programa.

## Bienvenido a Tlender {#welcome}
@tags inicio empezar acerca
Tlender sigue las convenciones de Blender: el mismo mapa de teclas, los mismos valores por defecto (unidades en metros, Z hacia arriba, primitivas del mismo tamaño) y las mismas convenciones de luz de Cycles. Quien ya usa Blender se siente en casa; quien empieza puede leer este manual en orden.
Qué se puede hacer:
- Modelar con primitivas, Modo Edición y extrusión, y desplegar UVs (a mano o automáticamente).
- Crear materiales con los nodos de Blender y renderizar en la GPU o en la CPU, con denoiser.
- Hacer rigging con armatures, influencias automáticas, Pintura de influencias y restricciones de hueso (IK, copiar, limitar).
- Animar con claves, la Dope Sheet, el Editor de gráficas, capas de animación al estilo de Maya y un AnimGraph con máquinas de estados.
¿Recién llegas? Sigue los [primeros pasos](#start-here).
> Pulsa {key:HELP} sobre cualquier editor para abrir su página en este manual.
@see manual interface viewport-navigation

## Cómo usar este manual {#manual}
@tags ayuda documentacion busqueda buscar f1
El manual está dentro del programa: Ayuda > Manual, o {key:HELP} con el ratón sobre un editor (abre la página de ese editor; en el Viewport 3D, la del modo actual).
- La columna izquierda muestra los capítulos y temas. Haz clic en un capítulo para ver su resumen o en su flecha para abrir la lista.
- El campo de búsqueda ({key:DOC_SEARCH}) busca en títulos, textos y atajos, sin importar acentos ni mayúsculas. Varias palabras encuentran las páginas que las tienen todas. Al hacer clic en un resultado, la página se abre en el fragmento encontrado, resaltado en amarillo.
- {key:DOC_BACK} y {key:DOC_FORWARD} (o los botones de flecha y los botones laterales del ratón) retroceden y avanzan en el historial.
- A- y A+ cambian el tamaño del texto. La barra entre las columnas se puede arrastrar.
- El Manual es un editor como los demás: se puede poner en un área de cualquier espacio de trabajo (botón de tipo de editor) o en una ventana flotante.
> Los atajos citados en el manual son los de tu mapa de teclas: si cambias un atajo en las Preferencias, el manual muestra el nuevo.
@see shortcuts preferences

## La interfaz {#interface}
@tags ventana menus barra superior espacios de trabajo workspace estado
Arriba están la barra de menús (Archivo, Editar, Ventana, Render, Ayuda) y las pestañas de los espacios de trabajo. Los menús de la Vista 3D están en su cabecera, junto al selector de modo, y cambian con el modo: Vista, Seleccionar, Añadir y Objeto en el Modo Objeto; Malla, Vértice, Arista, Cara y UV en el Modo Edición de una malla; Armature, Pose, Curva, Sculpt (con Máscara y Face sets) y Texturizado en los otros modos. En una vista estrecha se juntan en un solo botón (≡). Cada espacio de trabajo es una disposición de áreas pensada para una tarea:
| Espacio de trabajo | Para qué sirve |
|---|---|
| Layout | Modelar y montar la escena: Viewport 3D, Outliner, Propiedades y Línea de tiempo. |
| Shading | Materiales: Editor de shaders junto a una vista en Vista previa del material. |
| UV Editing | Editor UV junto al Viewport 3D (entra en Modo Edición). |
| Animation | Dope Sheet, Editor de gráficas, Capas de animación y Selector de personaje. |
| AnimGraph | El editor de AnimGraph para construir la lógica de animación. |
Las pestañas se pueden crear, renombrar, reordenar y eliminar (ver Pestañas de espacio de trabajo). {key:WORKSPACE_NEXT} y {key:WORKSPACE_PREV} cambian de espacio de trabajo. Abajo, la barra de estado muestra, como en Blender, qué hace cada botón del ratón y las teclas principales en el editor bajo el ratón (cambia al pasar de un editor a otro, al mantener Shift, Ctrl o Alt y durante G/R/S, la navegación en primera persona y el arrastre de una esquina de área), y a la derecha las estadísticas de la escena (objetos, vértices, caras, triángulos y FPS). Lo que corre en segundo plano (compilar los kernels de la GPU, pesos automáticos, el denoiser) aparece ahí también, junto a las estadísticas: el nombre, la barra de progreso, una X para cancelar cuando se puede y "(+N)" cuando hay más tareas; haz clic para ver la lista de todas. Nada flota sobre los editores.
En todo el programa, como en Blender: mantener Shift mientras arrastra hace el movimiento 10 veces más fino (campos numéricos, deslizadores, ruedas de color, G/R/S y los manipuladores, nodos, fotogramas clave, UVs, F/Shift+F de los pinceles), desde donde lo pulsó, sin saltar; el botón central del ratón mueve la vista de todo editor 2D (Ctrl + central arrastrando hace zoom) y desplaza las listas (Outliner, Propiedades, Manual, Navegador de assets); y en cualquier menú o lista desplegable abierta basta escribir para buscar sus elementos (los submenús entran en la búsqueda), con Arriba/Abajo, Enter y Esc.
Manteniendo Shift, Ctrl o Alt (o varios), la barra de estado lista los atajos del keymap en uso con exactamente esos modificadores que valen en el editor y el modo bajo el ratón (los del editor o del modo primero, después los de la vista y los de la ventana), como hace Blender.
@see areas workspaces

## Campos numéricos y cuentas {#number-fields}
@tags cuentas expresion unidades suma multiplicacion driver frame cursor continuo arrastrar casillas
Como en Blender, todo campo numérico (un clic escribe el valor; arrastrar lo cambia) acepta cuentas:
| Escriba | Resultado |
|---|---|
| 2*3, 10 - 2.5, 90/4, 2**3 | 6, 7,5, 22,5, 8 |
| sqrt(2), sin(pi/2), max(1, 4), round(2.6) | las funciones de Python: min, max, abs, floor, ceil, round, sqrt, pow, exp, log, sin, cos, tan, asin, acos, atan, atan2, radians, degrees, clamp, lerp... |
| 1m + 30cm, 1m 30cm, 1ft 6in | 1,3 m y 0,4572 m (las cantidades juntas se suman) |
| 2cm (en un campo en mm) | 20 mm: un número sin unidad queda en la unidad del campo |
| 45d, 45°, pi/2 rad | grados; rad convierte radianes |
| 1min 30s, 500ms, 2lb, 36km/h | tiempo, masa y velocidad en los campos de esas magnitudes |
| frame * 2 | el fotograma actual |
Una cuenta inválida (división por cero, unidad de otro tipo) deja el valor como estaba y muestra el error en la barra de estado.
- **Drivers rápidos**: escribir # y una expresión en un campo animable (ubicación, rotación, escala, influencia, propiedad, shape key) crea un driver con ella, como en Blender: #frame sigue el fotograma, #frame/24 los segundos, #sin(frame/10) oscila. El campo se vuelve morado; el driver se edita en el Editor de drivers.
- **Arrastrar sobre casillas**: pulsar una casilla (o el ojo, la cámara, la flecha del Outliner, los botones de encender y apagar) y arrastrar sobre las demás les da a todas el estado de la primera.
- **Cursor continuo**: arrastrando (G/R/S, los manipuladores, la navegación, nodos, keyframes, UVs), el ratón que llega al borde del área vuelve por el lado opuesto y el movimiento sigue. Se apaga en Preferencias > Navegación > Teclado y ratón > Cursor continuo.
@see transform drivers preferences

## Áreas y ventanas flotantes {#areas}
@tags dividir unir maximizar layout editor tipo ventana flotante
La pantalla se divide en áreas, y cada área muestra un editor. Todo se puede reorganizar:
- Arrastra el borde entre dos áreas para redimensionarlas.
- El botón de tipo de editor (a la izquierda de cada cabecera) cambia el editor del área y tiene las opciones de dividir, maximizar, cerrar y restaurar el layout por defecto.
- Haz clic derecho en el borde para unir las dos áreas o intercambiar su contenido.
- Las esquinas de cada área son zonas de acción, como en Blender: sobre una esquina el cursor se vuelve una cruz. Arrastra desde la esquina hacia dentro del área para dividirla (la línea sigue al ratón; arrastrar en horizontal hace una división vertical y viceversa) o hacia el área vecina para unir las dos (la vecina se oscurece con una flecha y desaparece). Si el borde de la vecina es más largo, primero se divide para alinearlas.
- Shift+arrastrar una esquina copia el área en una ventana flotante nueva; Ctrl+arrastrar intercambia el contenido del área con el área donde se suelta el ratón. Clic derecho o Esc cancela.
- El menú de tipo de editor se organiza en columnas, como en Blender: General, Animación, Scripting y Datos. Con el ratón sobre un área, {key:AREA_TYPE_VIEW3D} (Vista 3D), {key:AREA_TYPE_SHADER} (shaders), {key:AREA_TYPE_GRAPH} (gráficos), {key:AREA_TYPE_PROPERTIES} (Propiedades), {key:AREA_TYPE_OUTLINER} (Outliner), {key:AREA_TYPE_IMAGE} (imagen / UV) y {key:AREA_TYPE_DOPESHEET} (Dope Sheet / línea de tiempo) cambian su editor.
- {key:AREA_MAXIMIZE} maximiza el área bajo el ratón (otra vez: restaura).
- Ventana > Nueva ventana flotante abre cualquier editor en una ventana que flota sobre las áreas, en todos los espacios de trabajo. "Duplicar área en ventana nueva" (en el menú del editor) copia el área actual. Las ventanas se mueven por su barra de título.
- Los menús, popovers y listas desplegables se cierran con cualquier botón del ratón fuera de ellos (también el central y los laterales) y cuando el ratón se aleja de ellos.
El layout de cada espacio de trabajo se guarda en las preferencias y vuelve igual la próxima vez.
@see interface quick-favorites

## Pestañas de espacio de trabajo {#workspaces}
@tags pestanas tabs espacios de trabajo workspace nueva pestana renombrar duplicar reordenar eliminar layout
Las pestañas de arriba son espacios de trabajo, como en Blender, y todas se pueden cambiar:
- El + al final de las pestañas crea una pestaña nueva: una copia de la actual (Duplicar la actual) o una de las pestañas listas (Layout, Shading, UV Editing, Animation, 2D Animation, AnimGraph, Hard Surface, Sculpting, Retopology, Texturing, Lighting, Compositing, Video Editing, Rigging). La nueva entra justo después de la actual.
- Doble clic en una pestaña la renombra (Enter confirma, Esc cancela). Los nombres repetidos reciben .001, como en Blender.
- Arrastra una pestaña sobre otra para cambiarla de lugar.
- Clic derecho en una pestaña: Duplicar, Renombrar, Restaurar áreas predeterminadas, Añadir pestaña, Mover al principio, a la izquierda, a la derecha o al final, y Eliminar (la última pestaña se queda).
- Cada pestaña guarda el tipo de la pestaña lista de la que salió: una copia de Sculpting entra en el Modo Escultura como ella, una copia de Retopology activa las herramientas de retopología.
- {key:WORKSPACE_NEXT} y {key:WORKSPACE_PREV} pasan de una pestaña a otra.
- {key:MODE_POSE_TOGGLE} en la vista 3D abre la rueda de modos del objeto activo (Objeto, Edición, Pose, Escultura, Pintura de influencias, Pintura de textura: los que tiene), como en Blender: un toque deja la rueda abierta para un clic; mantener, apuntar y soltar elige. En Modo Pose vuelve al Modo Objeto.
Las pestañas, sus áreas y la pestaña activa son parte de las preferencias (userpref.ini), no del .tlend.
@see interface areas interface-defaults

## Guardar y restaurar la interfaz {#interface-defaults}
@tags guardar preferencias predeterminados fabrica restaurar startup layout tema interfaz autoguardar
La interfaz (pestañas, áreas, tema, escala, atajos y el resto de las preferencias) se guarda aparte de la escena, como en Blender. Archivo > Predeterminados (y el menú al pie de las Preferencias):
- Guardar preferencias: escribe ahora en userpref.ini. Con Guardar preferencias automáticamente activo (el predeterminado) cada cambio se guarda solo; desactivado, los cambios esperan hasta que guardes (el botón muestra * cuando hay algo sin guardar).
- Restaurar preferencias guardadas: descarta lo no guardado y vuelve a userpref.ini.
- Guardar predeterminados del usuario: la interfaz actual pasa a ser tu predeterminado (startup.ini, junto a userpref.ini).
- Cargar predeterminados del usuario: vuelve al predeterminado que guardaste.
- Cargar configuración de fábrica: vuelve a las pestañas, el tema y las preferencias originales de Tlender, tras confirmar. Como en Blender, userpref.ini solo cambia cuando guardas las preferencias.
Estos comandos nunca cambian la escena ni el archivo .tlend.
@see preferences workspaces

## Favoritos rápidos y búsqueda de comandos {#quick-favorites}
@tags favoritos q atajos menu buscar comandos f3 operador
Como en Blender, {key:QUICK_FAVORITES} abre los favoritos rápidos del editor bajo el ratón. Cada editor tiene su lista, y la Vista 3D tiene una por modo (Objeto, Edición de malla, Edición de armature, Pose, Pintura de pesos).
- Para añadir: clic derecho en un elemento de cualquier menú (o en un botón con atajo) > Añadir a Favoritos rápidos. En un elemento de un menú como Añadir, UV, Ajustar o Arista también se puede añadir el menú entero, que aparece como submenú.
- Para quitar: clic derecho en el elemento dentro del menú de favoritos > Quitar de Favoritos rápidos.
- Preferencias > Favoritos muestra todas las listas, con botones para subir, bajar y quitar. Las listas se guardan en userpref.ini.
{key:SEARCH_MENU} busca todos los comandos: los atajos que valen en el editor bajo el ratón y los elementos de los menús. Escribe parte del nombre y Enter lo ejecuta; clic derecho en un resultado lo añade a los favoritos.
@see areas shortcuts preferences

## Archivos, autoguardado y recuperación {#files}
@tags guardar abrir nuevo tlend archivo recuperar autosave
Las escenas se guardan en el formato .tlend (texto). Los archivos de versiones antiguas siguen abriéndose.
| Atajo | Acción |
|---|---|
| {key:FILE_NEW} | Escena nueva (pregunta si quieres guardar los cambios). |
| {key:FILE_OPEN} | Abrir un archivo .tlend. También se puede arrastrar el archivo sobre el ejecutable. |
| {key:FILE_SAVE} | Guardar. La escritura es atómica: un fallo a mitad no estropea el archivo. |
| {key:FILE_SAVE_AS} | Guardar con otro nombre. |
El autoguardado graba la escena cada cierto tiempo en autosave.tlend (el intervalo está en las Preferencias). Después de un fallo, usa Archivo > Recuperar.
@see undo preferences file-format import-export

## Pipeline: vincular archivos por departamento {#pipeline}
@tags pipeline vincular link anexar append library override estudio departamento modelado textura rig animación fx iluminación render recargar versión proxy capa referencia asset
Archivo > Vincular... (Ctrl+Alt+O) vincula un .tlend de otro departamento a este archivo, como el Link + Library Overrides de Blender: los objetos vienen de allí y siguen los cambios del archivo de origen. Archivo > Anexar... copia los objetos sin vínculo (el Append).
- Cada archivo tiene un departamento (Archivo > Pipeline: Modelado, Texturizado, Rigging, Animación, FX y simulación, Iluminación, Render y composición, o General). Decide qué puede sobrescribir el archivo en los objetos vinculados; la tabla de permisos se puede cambiar a mano.
| Departamento | Sobrescribe |
|---|---|
| Modelado | geometría, UVs, materiales, transformación, modificadores |
| Texturizado | UVs, materiales |
| Rigging | pesos, shape keys, modificadores (Armature), emparentado, propiedades, pose |
| Animación | transformación, pose, actions, propiedades del rigger |
| FX y simulación | modificadores, física |
| Iluminación | materiales, luces, cámaras |
| Render y composición | materiales, luces, cámaras, modificadores |
- El flujo típico: Modelado > Textura y Rig (en paralelo, cada uno vincula el modelo) > Animación (vincula el rig) > FX > Iluminación (vincula la animación, y la textura como capa) > Render. Cada departamento trabaja en su archivo y el resultado se junta al final.
- Al guardar, el archivo guarda solo lo suyo: las mallas vinculadas sin sobrescritura se vuelven esbozos vacíos (el archivo de animación de un personaje pesado queda pequeño) y las sobrescrituras (pose, actions, UVs, pesos, materiales...) quedan en el archivo. Al abrir, las bibliotecas se leen de nuevo y las sobrescrituras vuelven encima.
- Cuando el archivo de origen cambia (el modelador tocó la malla), el vínculo queda Desactualizado; Recargar lo lee de nuevo manteniendo las sobrescrituras. Con la misma topología, UVs, pesos, shape keys y materiales de cara pasan exactamente; con otra topología, por el punto más cercano de la superficie (el Data Transfer de Blender), sin rehacer el trabajo. Un cambio grande (la mitad de los vértices, una parte que se movió mucho) marca Conflicto: revise el objeto.
- Los cambios que no son del departamento (la UV cambiada en el archivo de animación) no se guardan: vuelven a los de la biblioteca en la próxima recarga.
- Como capa: los objetos que ya existen (de otro vínculo) reciben solo lo que trae el papel del archivo (textura: UVs y materiales; rig: pesos y shape keys; animación: pose, transformación y actions); los demás entran nuevos.
- Proxy liviano (por defecto cuando la animación vincula un rig o un modelo): mallas reducidas (con los pesos y las shape keys, la deformación sigue en la GPU) y materiales simples; la malla completa sigue en el archivo de origen para la iluminación y el render.
- Ruta relativa: el vínculo graba //carpeta/archivo.tlend relativo a este archivo (guárdelo antes); la ruta absoluta queda de reserva.
- Archivo > Pipeline: el departamento y los permisos, las etapas del pipeline, los archivos vinculados (papel, estado Actualizado / Desactualizado / Conflicto / No encontrado, versión, objetos; Recargar, Cambiar archivo, Hacer local, Quitar), Recargar todo, Recargar solo y, del objeto activo, lo que sobrescribe con Devolver (vuelve a lo del archivo de origen).
- Los archivos vinculados se vigilan (también sus bibliotecas: el rig vinculado al modelo): guardar uno avisa en la barra de estado, o recarga solo.
- Un objeto vinculado solo entra en los modos que el departamento permite (Modo Pose para la animación, Weight Paint para el rig, Modo Edición para las UVs de la textura); los huesos vinculados se editan en el archivo de rig.
> Los vínculos en ciclo (a vincula b, b vincula a) se rechazan. Los archivos sin pipeline abren como antes.
@see files import-export collections
## Pantalla de inicio y archivos recientes {#splash}
@tags splash inicio arranque recientes nuevo abrir recuperar versión
Al abrir, Tlender muestra la pantalla de inicio, como la de Blender: la imagen con la versión, Archivo nuevo, Abrir y Recuperar la última sesión a la izquierda, los archivos recientes a la derecha y, abajo, las notas de la versión, el manual, el informe de errores y las sugerencias. Un clic fuera de ella o Esc la cierra.
- Ayuda > Pantalla de inicio la abre de nuevo. La casilla "Mostrar al abrir Tlender" (también en Preferencias > Interfaz > Inicio, actualizaciones e informes) la desactiva.
- Abrir un archivo desde la línea de comandos (o arrastrándolo al ejecutable) omite la pantalla, como en Blender.
- Archivo > Abrir reciente lista los últimos 10 archivos abiertos o guardados; Vaciar la lista la vacía. Un archivo que ya no existe aparece atenuado en la pantalla de inicio.
- Cuando una versión nueva se abre por primera vez, aparece un aviso encima de la pantalla de inicio con Ver las notas y una X para cerrarlo; no vuelve en esa versión.
@see release-notes files updates

## Notas de la versión {#release-notes}
@tags novedades changelog versión actualización qué cambió notas
Ayuda > Notas de la versión muestra qué cambió en cada versión: las versiones a la izquierda (la que usas tiene un punto) y la página a la derecha, con el resumen, el recuento por tipo (Nuevo, Mejora, Rendimiento, Corrección) y cada elemento con textos e imágenes de la interfaz.
- Haz clic en una imagen para verla en su tamaño original.
- En las optimizaciones, las tablas con las columnas Antes y Ahora ganan la columna Ganancia (cuántas veces mejor o peor).
- Las notas siguen el idioma de la interfaz (sin la traducción, las en portugués).
> Las notas están en la carpeta data/release_notes junto al programa, una carpeta por versión.
@see splash updates

## Actualizaciones {#updates}
@tags actualizar update versión nueva github release descarga instalar
Al abrir, Tlender busca una versión nueva en las releases de GitHub del proyecto (solo las versiones Release; con **Usar la versión Beta de Tlender** marcado en Preferencias > Interfaz, también las Beta, que terminan en _b, cuando sean más nuevas que la suya; desmarcado en una Beta, ofrece volver a la Release). Si encuentra una, una tarjeta en el color de acento del tema aparece en la pantalla de inicio (la versión, un resumen de lo que cambió y los botones) y una insignia "Tlender X disponible" queda en la barra de estado hasta actualizar u omitir esa versión (clic: la ventana de actualización; la x: omite la versión). Sin la pantalla de inicio, la ventana pregunta:
| Botón | Qué hace |
|---|---|
| Actualizar | Descarga el paquete (con la barra de progreso), verifica la firma del proyecto y lo instala cuando Tlender se cierra; se abre de nuevo en la versión nueva. |
| Después | La cierra por ahora; la insignia de la barra de estado sigue. |
| Omitir esta versión | No avisa más de esa versión (solo de una más nueva). |
| No avisar nunca | Deja de buscar al abrir. |
- Ayuda > Buscar actualizaciones busca al momento; con una versión nueva, el elemento pasa a "Actualizar a Tlender X...".
- Una vez descargada, "Reiniciar ahora" cierra Tlender (preguntando si quieres guardar) y la instala.
- Los archivos reemplazados se guardan hasta que la instalación termina: si algo falla (un archivo en uso), todo vuelve como estaba y el aviso aparece la próxima vez.
> Un paquete cuya firma no coincide nunca se instala. Sin la clave del proyecto en la build, Actualizar abre la página de la release para descargarla a mano.
@see release-notes reports preferences

## Informes de errores, de fallos y sugerencias {#reports}
@tags bug crash error informe sugerencia github enviar privacidad
Ayuda > Reportar un error abre una ventana con un título, qué pasó, los pasos e imágenes (la captura de la ventana entra sola; pega con Ctrl+V o arrastra archivos). El informe se guarda en la carpeta bugReport junto al programa. Cuando Tlender falla, un informe va a la carpeta crashes y, la próxima vez, un aviso muestra dónde está.
- Con el envío configurado, "Enviar también a los desarrolladores (GitHub)" envía el informe; en el aviso del fallo, "Enviar el informe a los desarrolladores" envía el texto del fallo. Marca "Incluir el minidump (.dmp)" (solo hasta 3 MB) e "Incluir la escena guardada en el fallo" (solo si puedes compartirla) para enviarlos también. "Enviar siempre" envía las próximas veces el texto y el minidump sin preguntar, nunca la escena.
- Ayuda > Enviar sugerencia envía una idea con tu nombre.
- Antes de enviar, la ventana Enviar a los desarrolladores muestra exactamente lo que va: el texto, los archivos con su tamaño y lo que queda fuera por los límites del servidor. Nada sale hasta que haces clic en Enviar.
- El texto pierde tu nombre de usuario, la carpeta personal (pasa a %USERPROFILE%), el nombre del equipo y los correos. El envío pasa por un servidor del proyecto: no se usa ninguna clave tuya.
- Sin internet (o con el servidor ocupado), el elemento espera en una cola y se envía la próxima vez (Preferencias > Interfaz muestra cuántos esperan). Un envío que el servidor rechaza no se intenta de nuevo y se muestra el error.
@see updates preferences

## Importar y exportar {#import-export}
@tags importar exportar blend blender fbx obj gltf usd alembic ply stl convertir versión
Archivo > Importar y Archivo > Exportar tienen dos grupos de formatos: los estándar (formatos de intercambio que cualquier programa 3D lee, FBX, glTF, USD, Alembic, OBJ, PLY y STL; vea el tema de cada uno) y los especiales (el archivo nativo de un programa específico: el .blend de Blender).
- Importar > Importadores especiales > Blender (.blend): elige el archivo; la ventana muestra la versión de Blender que lo guardó (detectada en el propio archivo), lo que contiene y las opciones (materiales y nodos, animación, esqueletos, seleccionar los importados). La escena de Blender entra en la escena actual, convertida a Tlender; los nombres repetidos reciben .001. Es un paso de deshacer.
  - Los archivos de Blender 2.70 a 2.79 también se abren: las 20 capas se convierten en colecciones "Collection N" (las que la escena no mostraba quedan ocultas), los grupos en colecciones, las lámparas de Cycles toman la fuerza y el color del nodo Emission (Hemi pasa a Sol) y los materiales de Blender Internal pasan a un Principled aproximado: color, especular, dureza como rugosidad, espejo como metálico, transparencia (alfa o vidrio con IOR), emisión y las texturas de imagen ligadas al color (las texturas procedurales de Blender Internal quedan fuera). Las luces siguen la conversión del propio Blender (Blender Internal ×100, área ×π/4, tamaño del sol como ángulo). El informe dice qué se convirtió o descartó. Los archivos anteriores a 2.70 siguen rechazados.
  - Los datos enlazados de otros .blend (Link de Blender) se leen de las bibliotecas: colecciones instanciadas, objetos sueltos, overrides de biblioteca (la malla sigue al rig del override por su padre o por el modificador Armature) y materiales y actions enlazados solos. La biblioteca se busca en la ruta guardada, por nombre en la Carpeta de bibliotecas de la ventana y cerca del archivo; las que faltan aparecen en el informe.
- Exportar > Exportadores especiales > Blender (.blend): la ventana pide el archivo, la versión de destino de Blender y qué incluir. El archivo se escribe en el formato nativo de esa versión; la ventana avisa lo que esa versión no guarda.
- Importar, abrir y exportar un archivo grande muestran la barra de progreso en la esquina. Importar y abrir tienen el botón de cancelar (o Esc): cancelar deja la escena como estaba, sin paso de deshacer.
- Los formatos estándar abren una ventana con las opciones que el formato usa (escala, ejes, materiales, armatures, animación, intervalo de fotogramas, rutas de las imágenes...), con los valores por defecto de Blender para él. Importar entra en la escena actual y es un paso de deshacer.
- Las capas de animación y el AnimGraph no existen en Blender: con "Hacer bake de las capas y del AnimGraph" el resultado se vuelve una acción por objeto.
> Abre el archivo exportado en la versión elegida o en una más nueva. Una versión más antigua de Blender puede no abrirlo.
- After Effects (.jsx), en Archivo > Exportar > formatos especiales: un script que, ejecutado en After Effects (Archivo > Scripts > Ejecutar archivo de script), crea una composición del tamaño, fps e intervalo del render, con la cámara del render (posición, punto de interés, giro y zoom por la lente) y un null 3D por objeto seleccionado (posición), con una key por cuadro. Escala: 100 px por metro; x a la derecha, y hacia abajo y z hacia dentro de la pantalla.
- OpenTimelineIO (.otio), en Archivo > Importar y Exportar > formatos especiales: la línea de tiempo del secuenciador para editores de video (Resolve, Premiere, Avid, Hiero). Cada canal con películas, imágenes o sonidos se vuelve una pista (Video o Audio) de clips y huecos, con el punto de entrada y el archivo de cada clip; los strips sin archivo (efectos, color, texto) quedan fuera. Importar pone los clips en canales nuevos encima de los usados.
@see files bake anim-layers import-fbx import-gltf import-usd import-abc import-obj blend-materials

## FBX {#import-fbx}
@tags fbx autodesk maya 3ds max unity unreal motionbuilder importar exportar ascii binario skin cluster bind pose mixamo
Archivo > Importar / Exportar > Importadores estándar > FBX (.fbx): el formato de intercambio de Autodesk (Maya, 3ds Max, MotionBuilder) que leen Unity, Unreal y casi cualquier programa 3D. Tlender lee y escribe FBX 7.x como lo hace Blender: un archivo abierto en los dos programas da los mismos objetos, huesos y animación.
### Importar
- Binario (7.1 a 7.7, arrays comprimidos) y ASCII. Unidad y ejes vienen del propio archivo (desactive la opción de los ejes del archivo para elegir frente y arriba); la escala multiplica la del archivo.
- Objetos con la jerarquía y la transformación completa del FBX (pivotes, pre y post rotación, orden de rotación); mallas con n-gons, el primer mapa UV, material por cara y suavizado (por la capa de suavizado o por las normales: Tlender suaviza por objeto).
- Los materiales Phong/Lambert se convierten en Principled BSDF (color, rugosidad por el brillo, metálico, alfa, emisión) con sus texturas; las imágenes incrustadas se extraen en la carpeta archivo.fbm, junto al archivo.
- Cámaras (lente y película), luces puntual, sol y foco (área se vuelve puntual, como en Blender).
- Armatures: los huesos salen de los LimbNodes y de la pose de bind de los clusters (cabeza, cola y giro como los arma el importador de Blender), los clusters se vuelven grupos de vértices y la malla recibe el modificador Armature.
- Animación: una action por pila, capa y objeto (nombre Objeto|Pila), con una key lineal en cada key del archivo; la velocidad de fotogramas de la escena pasa a ser la del archivo.
- El informe enumera lo que Tlender no tiene: blend shapes, colores de vértice, luces de área, curvas de otras propiedades.
### Exportar
- Binario 7.4 (predeterminado) o ASCII. Ejes predeterminados -Z al frente e Y arriba, centímetros con la escala en los objetos raíz (el "All Local" de Blender).
- Solo seleccionados / solo visibles, materiales y texturas (rutas Automático, Absoluto, Relativo, Copiar o Incrustar dentro del archivo), cámaras, luces, triangular.
- Armatures: un nodo por hueso, la pose de bind y un Skin con un cluster por hueso en cada malla deformada. Aplicar la deformación escribe la malla ya deformada, sin skin.
- Animación: la transformación de cada objeto y hueso en cada fotograma del intervalo (capas, AnimGraph, restricciones y drivers incluidos); sin bake, solo en los fotogramas con keys.
> FBX no tiene B-Bones, restricciones ni drivers: la pose exportada es la calculada. Las restricciones que estiran huesos con escala no uniforme (Spline IK) quedan aproximadas.
@see import-export bake anim-layers

## glTF 2.0 {#import-gltf}
@tags gltf glb khronos web three babylon godot unity jpeg importar exportar vrm vroid spring bones
Archivo > Importar / Exportar > Importadores estándar > glTF 2.0 (.glb/.gltf/.vrm). Sigue el importador y el exportador glTF de Blender, con los mismos valores por defecto: glTF tiene la Y hacia arriba y Tlender la Z, y la conversión es la de Blender.
- Importar: .glb, .gltf con .bin y texturas separados y .gltf con todo incrustado. Entran nodos y jerarquía, mallas (una cara por triángulo; las primitivas pasan a slots de material), UVs, materiales metallic-roughness (rugosidad en el verde y metálico en el azul de la misma textura, KHR_texture_transform, samplers, alfa opaco/recorte/mezcla, emisión con fuerza, transmisión, IOR, capa, terciopelo y especular), cámaras, luces (KHR_lights_punctual, 683 lm/W como Blender), skins (armatures reconstruidas como lo hace Blender, pesos en grupos de vértices y modificador Armature) y animaciones (una action por animación y objeto; STEP, LINEAR y CUBICSPLINE con sus tangentes).
- Las imágenes incrustadas (en el .glb o en data URI) se extraen a la carpeta "<archivo>_textures" junto al archivo (o a la carpeta de Tlender en %APPDATA% cuando no se puede escribir allí). Tlender lee PNG y JPEG (baseline y progresivo).
- "Unir vértices repetidos" (desactivado, como en Blender) une los vértices con la misma posición, normal y pesos (glTF los separa por guardar la UV por vértice). "Suavizar según las normales del archivo" deja suave el objeto cuyas normales son suaves.
- La primera animación se reproduce; un objeto que ella no mueve reproduce la primera que lo mueve. Las demás quedan en la lista de actions (Action Editor).
- Exportar: Binario (.glb, por defecto), Separado (.gltf + .bin + texturas) o Incrustado (.gltf). Las armatures van con los huesos en la pose de reposo (o en la pose actual cuando nada las anima), las mallas con skin en espacio del mundo con hasta 4 pesos por vértice, las texturas copiadas o incrustadas según "Rutas de las imágenes". Cámaras y luces están desactivadas, como en Blender: actívelas en la ventana.
- La animación se muestrea en cada fotograma (LINEAR), una animación glTF por action, en el intervalo de la action. Con "Hacer bake" entran también las capas y el AnimGraph; restricciones y drivers siempre entran (glTF no los tiene).
- VRM (.vrm, un .glb): los spring bones (VRMC_springBone de VRM 1.0 y secondaryAnimation de VRM 0.x) pasan a la Simulación del hueso: cada articulación es una Cadena dinámica con la rigidez, la gravedad, el arrastre y el radio convertidos (el mismo equilibrio y la misma frecuencia a 60 fotogramas por segundo); la última articulación de un resorte es solo la punta. Los colisionadores (esferas y cápsulas) pasan a huesos colisionadores: el propio hueso cuando la forma es su cápsula, si no un hueso "<hueso>_collider" debajo de él. Al exportar, los huesos simulados vuelven como VRMC_springBone (un resorte por cadena, una articulación "<hueso>_end" en la punta cuando falta) y los huesos colisionadores como cápsulas; el Resorte (jiggle) va como cadena (VRM no tiene el resorte de la cabeza).
> glTF no tiene B-Bones, luces de área, shape keys ni cizallamiento: los B-Bones pasan a huesos comunes, las luces de área quedan fuera y un padre con escala desigual no pasa exacto a sus hijos. La ventana avisa lo que quedó fuera.
@see import-export files bake anim-layers

## Rivora Engine (.rasset) {#export-rasset}
@tags real engine rasset juego motor exportar esqueleto animación
Archivo > Exportar > Exportadores especiales > Rivora Engine (.rasset): el formato de intercambio con el Rivora Engine (versión 1). Un solo archivo, leído en su lugar por el motor, con todo lo que tiene la escena (o solo los seleccionados / visibles):
- Nodos: cada objeto con su padre y su transformación local; mallas en triángulos separados por material, con normales, UVs y el vértice de origen de cada uno.
- Esqueletos: cada armature con los huesos en la pose de reposo; la malla que deforma lleva hasta 4 pesos por vértice (solo los huesos que deforman). Aplicar la deformación guarda la malla ya deformada, sin piel.
- Materiales metallic-roughness (los valores del Principled BSDF) con las imágenes dentro del archivo, luces (potencia en W) y cámaras (lente, sensor, recorte, profundidad de campo).
- Animación: la transformación de cada objeto y hueso en cada fotograma del intervalo, reproducida en orden (capas, AnimGraph, muelles, restricciones y drivers incluidos). Lo que no cambia guarda un solo fotograma.
- Ejes y unidades del Tlender: Z hacia arriba, metros, colores lineales. La descripción completa del formato está en las notas del proyecto (formato-rasset).
> La versión 1 no tiene shape keys ni B-Bones (pasan a huesos comunes), y un padre con escala desigual no pasa exacto a los hijos. La ventana avisa de lo que quedó fuera.
@see import-export import-gltf bake

## USD {#import-usd}
@tags usd usda usdc usdz pixar omniverse houdini nvidia apple ar importar exportar skel
Archivo > Importar / Exportar > Importadores estándar > Universal Scene Description (.usd*): el formato de Pixar, en texto (.usda), binario (.usdc) o paquete con las texturas (.usdz). El .usd se lee por su contenido. Leído y escrito por el propio Tlender, sin la biblioteca de Pixar, como el importador y el exportador de Blender.
- Importar: la escena compuesta del archivo entra en la escena actual. Se siguen las subcapas, referencias y payloads a archivos locales (también dentro del .usdz), los inherits y las variantes seleccionadas en el archivo; las instancias se vuelven copias normales. Con "Usar los ejes y la unidad del archivo", el upAxis (Y pasa a Z) y el metersPerUnit (sin él, centímetros, como en USD) van a los objetos superiores.
- Cada Xform se vuelve un vacío y cada malla, cámara, luz o esqueleto un objeto; un Xform con un solo hijo de esos (sin transformación propia) se vuelve ese objeto, con el nombre del hijo, como en Blender. Las transformaciones animadas (timeSamples) se vuelven claves.
- Mallas: polígonos, la UV (st, por esquina, vértice o cara, con índices), suave o facetada según las normales y un slot por material de los GeomSubsets. Los materiales UsdPreviewSurface con texturas UsdUVTexture (canales, UsdTransform2d, color o dato) se vuelven Principled BSDF. Las formas (Cube, Sphere, Cylinder, Cone, Plane) se vuelven mallas.
- Luces: esfera (puntual; foco con el ShapingAPI), disco, rectángulo y distante, con la potencia como en Blender (intensidad x pi, sol x 4) por 2^exposure. Cámaras por la distancia focal y la apertura.
- UsdSkel: el Skeleton se vuelve una armature (huesos por los bindTransforms), los pesos se vuelven grupos de vértices con el modificador Armature y el SkelAnimation una action.
- Exportar: Z hacia arriba y metros como Blender ("/root" con un Xform por objeto y la malla, cámara, luz o esqueleto dentro). La variante elige el archivo (Binario .usdc, el predeterminado, Texto .usda o Paquete .usdz, con las imágenes dentro); una extensión .usda/.usdc/.usdz distinta se cambia.
- Los materiales se vuelven UsdPreviewSurface con las texturas (copiadas junto al archivo, o dentro del .usdz); las armatures se vuelven un Skeleton con los pesos (solo deformación lineal: sin B-Bones), o la malla ya deformada con "Aplicar la deformación de las armatures".
- Con Animación, cada fotograma del intervalo se vuelve una muestra: capas, AnimGraph, restricciones y drivers salen en el resultado.
- El informe dice lo que se aproximó o se ignoró (otros shaders, PointInstancers, mallas con animación de vértices, prims invisibles...).
- Atributos de la malla: colores (color3f/color4f, también displayColor), otros mapas UV (texCoord2f en las esquinas), floats y vectores van y vuelven como primvars (vértice, esquina o cara). Los objetos que comparten la malla (Alt+D) graban la malla una vez y los otros referencian su prim; al importar, un prim que referencia a otro comparte su malla.
- Cachés (tela, cuerpo blando, cuerda, líquido, partículas): con Animación y "Aplicar la deformación", cada cuadro graba los puntos de la malla simulada (y la topología, cuando cambia, como en un líquido); las partículas se vuelven un prim Points por emisor (anchos = diámetros). Al importar con Animación, una malla o Points con puntos animados recibe el modificador Mesh Sequence Cache, que lee el archivo USD en cada cuadro, como en Alembic.
> Las formas de control, restricciones, drivers y el selector de personaje no existen en USD: solo el resultado evaluado va al archivo.
@see import-export bake usd-layers

## USD en capas y MaterialX {#usd-layers}
@tags usd capas layers sublayers over edición no destructiva materialx mtlx standard surface openpbr hydra omniverse
Una escena importada de un archivo USD sigue vinculada a él: Tlender recuerda de qué prim vino cada objeto y cada material. Así se puede editar la escena y grabar solo las ediciones, como en el pipeline de un estudio, sin aplanar el stage.
- Archivo > Exportar > USD con "Solo las ediciones, en una capa sobre el archivo de origen" (aparece cuando la escena vino de un USD) graba una capa nueva cuyos subLayers apuntan al archivo de origen. El archivo de origen y sus capas no se reescriben.
- La capa dice lo que cambió con `over`: objetos movidos (xformOp:transform), ocultos (visibility), borrados (active = false), otro material del stage en el objeto (material:binding) y los valores editados de un material UsdPreviewSurface o MaterialX. Los objetos nuevos van a una capa propia ("_novos1"), también listada en los subLayers.
- Grabar de nuevo en la misma capa junta las ediciones nuevas con las de antes. Grabar encima del archivo de origen se rechaza. La ventana muestra cuántas ediciones hay de cada tipo.
- No van a la capa (el informe dice cuántos): transformaciones animadas, un padre nuevo, el cambio de material en objetos con varios slots y los materiales nuevos. El vínculo se guarda en el .tlend; sigue a los objetos por el nombre.
- MaterialX: en Propiedades > Material, "Exportar .mtlx..." graba el material del slot activo como un documento MaterialX (Standard Surface), con las imágenes (canal, mapa de normales, transformación de UV), e "Importar .mtlx..." lee los materiales de un documento y pone el primero en el slot activo. Cada entrada del Principled BSDF tiene la suya en el modelo, así el material va y vuelve igual.
- Exportar USD con "MaterialX (además de UsdPreviewSurface)" pone en cada material también la red MaterialX (outputs:mtlx:surface), que leen Hydra, Houdini y Omniverse. Al importar, un material que solo tiene la red MaterialX se convierte en Principled BSDF a partir de ella.
- OpenPBR (la opción "OpenPBR" junto a "Exportar .mtlx..." y en la exportación USD con MaterialX): el modelo de material de intercambio de la industria (open_pbr_surface). El Principled BSDF sigue a OpenPBR de cerca: el aterciopelado pasa a fuzz, la película fina en nanómetros pasa a micrómetros con thin_film_weight, Specular IOR Level x 2 pasa a specular_weight. La rotación anisotrópica no tiene entrada en OpenPBR (el informe dice "aproximado"). Un material exportado y leído de vuelta se renderiza igual.
@see import-usd import-export

## Alembic {#import-abc}
@tags alembic abc cache caché ogawa houdini maya simulación personaje mesh sequence cache modificador importar exportar
Archivo > Importar / Exportar > Importadores estándar > Alembic (.abc). Alembic guarda cachés de animación: la jerarquía de transformaciones, mallas con los vértices de cada fotograma y cámaras. Tlender lee y escribe archivos Ogawa (el formato actual); los HDF5 antiguos se rechazan con un mensaje (conviértalos con abcconvert).
- Importar sigue al importador de Blender: cada Xform con una malla o cámara dentro se vuelve un objeto con el nombre del Xform; un Xform sin geometría se vuelve un Empty. Los ejes del archivo (Y hacia arriba por defecto) y la escala de la ventana pasan a los de Tlender. Las transformaciones animadas se vuelven claves lineales en cada muestra (una acción por objeto) y la escena reproduce el intervalo del archivo.
- Mallas: caras en el orden de Blender, el mapa UV "uv", sombreado suave salvo que las normales del archivo sean facetadas, y los face sets se vuelven ranuras con materiales vacíos con el nombre de cada uno (nombres iguales comparten material). SubD entra como malla suave. Puntos, curvas y luces quedan fuera (el informe dice cuántos).
- Las mallas con vértices o topología animados (simulaciones, personajes exportados como caché) reciben el modificador Mesh Sequence Cache: la malla se lee del archivo en cada fotograma, con el archivo abierto y mapeado en memoria. Solo se leen los vértices mientras la topología no cambia; donde cambia (fluidos, Build) se arma la malla entera del fotograma. Entre dos muestras los vértices se interpolan.
- El modificador está en la pestaña Modificadores del editor de Propiedades: activar/desactivar (casilla de la cabecera), archivo (Examinar), el objeto del archivo, Interpolar vértices y cuántas muestras hay. Se guarda en el .tlend; si el archivo .abc desaparece, se ve la malla guardada. Con la caché activada, un modificador Armature en el mismo objeto espera.
- Exportar escribe un Xform por objeto (dentro del de su padre cuando el padre también se escribe) con su malla o cámara dentro, todos los fotogramas del intervalo (tiempo = fotograma / fps; el paso también vale). Las mallas deformadas por un esqueleto (o por una caché) se graban en cada fotograma con "Aplicar la deformación"; las demás, una vez. UVs, normales de las mallas facetadas, face sets con el nombre de los materiales y Triangular son opciones. Esqueletos y luces van como transformaciones, como en Blender.
- Atributos de la malla (colores rgb/rgba, otros mapas UV, floats y vectores) van y vuelven como parámetros de geometría (.arbGeomParams). Las shape keys relativas a la Basis van en parámetros propios de Tlender (la Basis y el desplazamiento de cada una, con el nombre y el valor) y vuelven como shape keys en una malla quieta; en una malla animada quedan en el caché.
- Cachés de las simulaciones: tela, cuerpo blando, cuerda y líquido salen en cada cuadro (la malla simulada); las partículas se vuelven un objeto Points por emisor (P, id y el radio). Importar un Points da una nube de puntos con el Mesh Sequence Cache; su panel también abre archivos USD.
> Blender convierte el tiempo del archivo en fotogramas con la velocidad de la escena: use la misma (fps) en los dos lados.
@see import-export timeline armatures properties

## OBJ, PLY y STL {#import-obj}
@tags obj mtl wavefront ply stl impresión 3d malla importar exportar escáner textura
Archivo > Importar / Exportar > Importadores estándar > Wavefront (.obj), Stanford PLY (.ply) y STL (.stl). Los tres traen solo mallas; los valores por defecto son los de Blender (OBJ con -Z hacia adelante e Y hacia arriba; PLY y STL con Y y Z), y la rotación de los ejes y la escala van en el objeto, como en Blender.
### Wavefront OBJ (.obj + .mtl)
- Importar: un objeto por "o" (Variante: también por "g", todo en un solo objeto, o los grupos "g" como grupos de vértices). Cada objeto lleva solo los vértices que usa, en el orden del archivo; se leen n-gonos, índices negativos y líneas continuadas con \. Las caras con vértices repetidos se corrigen y las caras duplicadas se eliminan, como en Validar mallas de Blender.
- Materiales: una ranura por "usemtl", en orden de aparición; el .mtl se convierte en Principled BSDF como lo convierte Blender (Kd, Ks, Ns, Ni, d/Tr, Ke, illum y la extensión PBR Pr, Pm, Ps, Pc, Pcr, aniso). Texturas map_Kd, map_Pr/map_Ns, map_Pm/map_refl, map_d, map_Ke y map_Bump/bump/norm, con -o, -s y -bm; rutas con espacios. Los mapas de datos entran como No-color.
- Sombreado: por las normales "vn" del archivo cuando las caras las tienen (lo que muestra Blender), si no por "s"; Tlender suaviza por objeto, según la mayoría de las caras.
- Exportar: un "o" por objeto, vértices en el espacio del mundo con los ejes y la escala, normales (de las caras en los objetos planos, de los vértices en los suaves) y UV sin repetir, caras agrupadas por material, "s 0/1". El .mtl va junto (Variante: materiales estándar con Ns/Ka o PBR con Pr/Pm...), con las rutas de las imágenes según el modo elegido (Copiar pone las imágenes al lado). Triangular, solo seleccionados y animación (un archivo por fotograma: nombre1.obj, nombre2.obj...) son opciones.
### Stanford PLY (.ply)
- Importar: ASCII y binario (little y big endian), de cualquier tipo de número; x/y/z, normales nx/ny/nz (sombreado), UV (s/t, u/v, texture_u/v o una lista "texcoord" por cara). Las caras con vértices repetidos o fuera del archivo se descartan, como en Blender. Unir vértices repetidos: el Merge by Distance de Blender (0,0001).
- Exportar: una sola malla con todos los objetos en el espacio del mundo; los vértices se separan donde cambian la UV o la normal. Variante: binario (por defecto) o ASCII.
### STL (.stl)
- Importar: binario o ASCII, detectado por el tamaño del archivo (un binario cuya cabecera empieza con "solid" también se lee como binario). Los vértices iguales se sueldan (Unir vértices repetidos desactivado deja los triángulos sueltos) y los triángulos degenerados se descartan. Todas las partes "solid" de un ASCII entran en el mismo objeto.
- Exportar: los triángulos de todos los objetos en un archivo, con la normal de cada faceta. Variante: binario (por defecto) o ASCII.
> Tlender no guarda colores de vértice ni aristas sueltas: el informe dice cuántos quedaron fuera (líneas "l" del OBJ, elementos "edge" del PLY, colores del PLY y del OBJ).
@see import-export shading uv-editor

## Deshacer y rehacer {#undo}
@tags ctrl z historial deshacer rehacer
{key:UNDO} deshace y {key:REDO} rehace. Se guardan hasta 64 pasos, cada uno con la escena entera (objetos, mallas, materiales, armatures, animaciones, capas, AnimGraphs y el modo). La barra de estado muestra el nombre del paso deshecho.
Los clics que no cambian nada (un clic en un manipulador sin arrastrar, por ejemplo) no crean pasos.

## Duplicar, copiar y pegar {#duplicate-copy}
@tags shift d alt d ctrl c ctrl v duplicar copiar pegar copybuffer clonar vinculado instancia campo valor
Como en Blender, Shift+D duplica en el editor bajo el ratón y empieza a mover la copia enseguida: un clic o Enter confirma, Esc o el botón derecho cancela solo el movimiento (la copia se queda). Ctrl+C y Ctrl+V copian y pegan. Cada operación es un paso de deshacer.
| Dónde | Shift+D | Ctrl+C / Ctrl+V |
|---|---|---|
| Vista 3D, modo Objeto | {key:DUPLICATE} duplica los objetos (malla, armature y actions copiadas; los hijos de un padre duplicado con ellos siguen a la copia). {key:DUPLICATE_LINKED} duplica vinculado: la copia usa la misma malla. | {key:COPY_OBJECTS} / {key:PASTE_OBJECTS}: los objetos seleccionados van a un búfer (copybuffer.tlend en la carpeta de preferencias), así que pegar también funciona en otro Tlender abierto. Los pegados quedan en el mismo lugar, con nombres .001. |
| Modo Edición de la malla | {key:EDIT_DUPLICATE}: los vértices, aristas y caras seleccionados, con UVs, pesos, costuras y slots. | — |
| Modo Edición de la armature | {key:EDIT_DUPLICATE}: los huesos seleccionados ("Bone.001"); un par .L/.R recibe el mismo número y sigue el espejo X. | — |
| Modo Pose | — | {key:POSE_COPY} / {key:POSE_PASTE}; {key:POSE_PASTE_FLIPPED} pega reflejado. |
| Outliner | — | {key:OUTLINER_COPY} / {key:OUTLINER_PASTE}: el mismo búfer de objetos. |
| Editor de shaders | {key:NODE_DUPLICATE}; {key:NODE_DUPLICATE_KEEP_INPUTS} mantiene las conexiones de entrada. | {key:NODE_COPY} / {key:NODE_PASTE}: entre materiales, pegados en el ratón. |
| AnimGraph | {key:AGE_DUPLICATE} | {key:AGE_COPY} / {key:AGE_PASTE}: entre grafos (los parámetros van por nombre). |
| Dope Sheet, editor de gráficos, línea de tiempo | {key:AE_DUPLICATE} duplica los fotogramas clave y los mueve (en el editor de gráficos, tiempo y valor). Sobre la franja de marcadores duplica los marcadores. | {key:AE_COPY} / {key:AE_PASTE} en el fotograma actual; {key:AE_PASTE_FLIPPED} pega reflejado. |
| Editor UV | — | {key:UVE_COPY} / {key:UVE_PASTE}: las UVs de las islas seleccionadas van a las islas con las mismas caras. |
| Selector de personaje | {key:PKR_DUPLICATE} | — |
| Propiedades, restricciones | {key:PROPS_CON_DUPLICATE} con el ratón sobre el panel duplica la restricción. La flecha de la cabecera tiene Duplicar y Copiar a seleccionados. | — |
Campos de propiedades: con el ratón sobre un número, Ctrl+C copia el valor como texto y Ctrl+V lo pega (desde cualquier programa); Ctrl+Alt+C y Ctrl+Alt+V copian y pegan el vector entero ("[1, 2, 3]"). Sobre un color, Ctrl+C copia "[r, g, b, a]". Materiales: la flecha junto a los slots tiene Copiar material, Pegar material y Copiar material a seleccionados.
@see undo outliner edit-mode bones-edit shader-editor animgraph-editor graph-editor uv-editor

## Navegador de assets {#asset-browser}
@tags asset assets biblioteca content browser shelf substance unreal favoritos colecciones miniatura arrastrar importar
@keymap ASSETS
El Navegador de assets (botón de editor de cualquier área, {key:AREA_TYPE_ASSETS}, o el cajón {key:ASSET_DRAWER}) muestra los assets de las bibliotecas, como el Content Browser de Unreal. En el espacio Shading está junto al Editor de shader.
- A la izquierda, las fuentes: Favoritos, las bibliotecas con sus carpetas (arrastrar un asset a una carpeta lo mueve; a otra biblioteca, lo copia) y las Colecciones (+ crea una; soltar un asset en una colección lo añade).
- Arriba: Añadir (nueva carpeta, importar archivos, marcar la selección, el material activo o la pose como asset), Importar, Guardar todo, atrás / adelante / carpeta superior y la ruta con clic.
- Filtros elige los tipos (cada tipo activo es un chip; un clic en el chip lo quita); la búsqueda acepta palabras sin tilde ni mayúsculas y la sintaxis de Unreal: -palabra, "frase", A | B, paréntesis, NOT, Type=Material, Tag=metal, Name=, Path=, Author=, Lib=, Ext=, Fav=1, Collection=, +exacto, inicio..., ...fin y comparaciones como Size>2MB, width>=2048 o triangles<5000. Con texto, la búsqueda cubre la carpeta y sus subcarpetas.
- La cuadrícula (o la lista) muestra primero las subcarpetas y los assets con su miniatura, la franja de color del tipo y el nombre. Ctrl+rueda o el control del pie cambian el tamaño. Un clic selecciona, Ctrl alterna, Shift selecciona un intervalo; la estrella marca favorito; dejar el ratón quieto muestra los detalles (tipo, ruta, tamaño, fecha, etiquetas, metadatos).
- Doble clic o Enter aplica: objetos y modelos van al cursor 3D, materiales al objeto activo, imágenes se vuelven textura del material. Arrastrar al Viewport 3D suelta sobre la superficie bajo el ratón (sobre un objeto: el material, la imagen o la pose van a él), al Editor de shader crea el node (imagen) o aplica el material, a un slot de material o una fila del Outliner aplica allí.
- El clic derecho abre Aplicar, Renombrar ({key:RENAME}), favorito, colecciones, Copiar a otra biblioteca (con sus dependencias), Regenerar miniatura, Dependencias y referencias, Mostrar en la carpeta y Eliminar.
- Arrastrar archivos de Windows al navegador los importa en la carpeta abierta; arrastrar un objeto del Outliner a la cuadrícula lo marca como asset.
- El estilo Shelf (botón Configuración, o el del propio Shelf para volver) muestra el navegador como el estante de Substance Painter: categorías a la izquierda (Materiales, Materiales inteligentes, Máscaras inteligentes, Pinceles, Alphas, Texturas, Procedurales, Filtros, Entornos, Modelos, Animación, las que tienen algún tipo), la biblioteca, el filtro de tipo, la búsqueda y una cuadrícula compacta.
@see asset-libraries duplicate-copy import-export

## Bibliotecas y paquetes de assets {#asset-libraries}
@tags asset biblioteca paquete tlpack proyecto usuario integrada marcar compactar migrar
Una biblioteca es una carpeta. Sus assets están en un paquete (library.tlpack): los archivos se guardan en bloques con hash, y un bloque igual se guarda una vez (la misma textura en cien materiales ocupa lo de una), comprimidos cuando conviene. Las escrituras son incrementales y atómicas: un fallo a mitad deja la versión anterior. Los archivos sueltos de la carpeta (imágenes, modelos, .tlend) aparecen también como assets, y sus subcarpetas como carpetas.
- Proyecto: la carpeta Assets junto al .tlend abierto (se crea con el primer asset guardado).
- Biblioteca del usuario: la carpeta Library de la configuración de Tlender, u otra en Preferencias > Guardar y cargar > Bibliotecas de assets, donde también se añaden más carpetas.
- Integrada: primitivas, materiales listos (plásticos, metales, vidrio, procedurales) y un HDRI de estudio, de solo lectura.
- Marcar como asset (menú Editar, menús contextuales del viewport y del Outliner, menú del slot de material, biblioteca de poses, action del Dope Sheet) guarda la selección, el material, la pose o la action en la carpeta abierta en el navegador (o en la biblioteca del usuario). Las imágenes de los materiales van con ellos y se vuelven assets de textura (dependencias).
- Tipos: Objeto, Material, Textura, HDRI, Action, Pose y Modelo 3D (.blend, FBX, glTF, USD, Alembic, OBJ, PLY, STL; un .gltf lleva su .bin y texturas, un .obj su .mtl y mapas). Otros módulos registran sus tipos.
- Las miniaturas se hacen en segundo plano (imágenes leídas en un hilo, objetos y materiales renderizados por el path tracer, los materiales del texturizado por el renderizador propio de las miniaturas) y se guardan en el paquete; las de bibliotecas de solo lectura van a la caché.
- Los ids son estables: renombrar o mover mantiene el id, y un archivo suelto movido deja un redirector. Copiar a otra biblioteca (migrar) lleva las dependencias.
- Favoritos y colecciones son del usuario y valen para todas las bibliotecas. El menú de una biblioteca en el árbol muestra el tamaño del paquete y Compactar el paquete (libera el espacio de assets eliminados).
@see asset-browser preferences

## Preferencias {#preferences}
@tags configuracion tema idioma escala atajos teclado mapa navegacion fps vsync
Editar > Preferencias ({key:PREFERENCES}). Todo se guarda en %APPDATA%\Tlender\userpref.ini.
- Interfaz: escala, tema, consejos y el idioma (Português, English, Español), que cambia al instante. Tema y Personalizar: el editor de colores y los preajustes de otros programas (ver Temas y preajustes de interfaz).
- Viewport: cuadrícula, FPS en pantalla, V-Sync y límite de fotogramas por segundo, tamaño del manipulador, tamaño del píxel del viewport renderizado (Calidad), skinning en la GPU e influencias por vértice.
- Navegación: sensibilidad, invertir el zoom, orbitar alrededor de la selección, zoom en la posición del ratón, emular el teclado numérico y el ratón de 3 botones, y el cursor continuo (durante un arrastre el ratón que llega al borde vuelve por el otro lado).
- Mapa de teclas: todos los atajos, con búsqueda, aviso de conflictos y botón para restaurar el valor por defecto.
- Favoritos: las listas de favoritos rápidos de cada editor, para reordenar y quitar.
- Autoguardado: activarlo y elegir el intervalo.
- Preferencias e interfaz: Guardar preferencias automáticamente y los predeterminados del usuario y de fábrica (ver Guardar y restaurar la interfaz). El menú al pie de la ventana tiene los mismos comandos.
@see shortcuts files

## Temas y preajustes de interfaz {#themes}
@tags tema colores maya unreal houdini cinema 4d c4d sfm source filmmaker modo xsi keymap atajos diseño personalizar ocultar cuentagotas xml
Preferencias > Tema y Preferencias > Personalizar dejan a Tlender con el aspecto, los atajos y las pestañas que quieras.
- Temas incluidos: Blender Oscuro (predeterminado), Blender Claro, Oscuro profundo, Blender 2.7x, Oscuro mínimo, Blanco (para imprimir), Alto contraste, y los de otros programas: Maya, Unreal Engine, Houdini, Cinema 4D, Source Filmmaker, Modo y Softimage XSI. Los colores aproximan la interfaz oscura predeterminada de cada programa (fondos, campos, texto, el color de selección y los colores de selección de la vista).
- Editor de tema: todos los colores, en grupos (Interfaz, Paneles y listas, Botones y campos, Iconos, Línea de tiempo y animación, Editor de nodos, Vista 3D), con búsqueda. Cada color tiene el selector (con alfa), el cuentagotas (clic en cualquier lugar de la ventana para tomar el color; Esc cancela) y un botón para volver al color del preajuste. Los colores cambiados se resaltan y se guardan como ediciones sobre el preajuste.
- Tema claro: la base del estilo (texto oscuro sobre fondos claros).
- Importar tema de Blender (.xml): lee un tema exportado por Blender (Preferencias > Temas) y guarda una copia en la carpeta de temas de Tlender (%APPDATA%\Tlender\themes), que aparece en Tus temas. Exportar tema escribe un .xml que Blender también abre. Guardar como tema guarda el tema actual con un nombre.
- Preajustes de interfaz (Personalizar): Blender (predeterminado), Maya, Unreal Engine, Cinema 4D, Houdini y Source Filmmaker. Elige qué aplicar (Tema, Atajos, Navegación, Pestañas y áreas) y pulsa Aplicar. Una ventana pregunta si lo mantienes: sin respuesta en 20 segundos vuelve la interfaz anterior. Blender (predeterminado) vuelve al original. En Atajos, Keymap de... cambia solo los atajos y la navegación.
- Navegación (Preferencias > Navegación > Estilo de navegación): Blender (botón central), Alt + ratón (Maya, Cinema 4D: Alt + izquierdo orbita, Alt + central desplaza, Alt + derecho hace zoom), Espacio o Alt + ratón (Houdini), y Vuelo con el botón derecho (Unreal, SFM: mantén el botón derecho y vuela con W/A/S/D, E/Q sube y baja, Mayús más rápido; un clic sin mover abre el menú contextual).
- Maya: Q/W/E/R seleccionar, mover, rotar, escalar; F encuadra la selección y A todo; S inserta un keyframe; Espacio maximiza el área; Alt+V reproduce; coma y punto van de keyframe en keyframe; 4/5/6/7 alambre, sólido, material, renderizado; F8 Modo Edición; F9/F10/F11 vértice, arista, cara; Ctrl+D duplica; P emparenta; Z y Mayús+Z deshacen y rehacen.
- Unreal Engine: Q/W/E/R; F enfoca; G vista de juego (superposiciones); Alt+2/3/4/5 alambre, sólido, renderizado, material; Alt+G/H/J/K perspectiva, frente, arriba, lado; F11 maximiza; Ctrl+Espacio el cajón de assets; Ctrl+D o Ctrl+W duplica; H oculta y Ctrl+H muestra.
- Cinema 4D: E/R/T mover, rotar, escalar; 9 seleccionar; D extruir; S u O encuadra la selección, H la escena; F1–F4 perspectiva, arriba, derecha, frente; Mayús+C los comandos (F3); Mayús+R renderiza; F8 reproduce; F9 keyframe; Alt+G agrupa en una colección.
- Houdini: S/T/R/E seleccionar, mover, rotar, escalar; H encuadra todo y G la selección; Tab añade; W alterna el alambre; Espacio o Alt + ratón navega (Ctrl+↑ reproduce).
- Source Filmmaker: Q/W/E/R; F encuadra la selección; F2/F3 cambian el área al Dope Sheet (Motion Editor) y al Editor de gráficos; Espacio reproduce; el botón derecho vuela.
- Los atajos de todos los preajustes se comprueban sin conflictos. Las acciones que un preajuste quita de una tecla siguen en los menús, la búsqueda (F3) y Preferencias > Atajos.
- Editar la interfaz: con el Modo de edición de la interfaz activado (Personalizar), los elementos ocultos se ven atenuados y una franja abajo de la ventana lo avisa. Un clic derecho en un elemento de menú lo oculta o lo muestra (también fuera del modo), un clic derecho en un botón de las barras de herramientas lo oculta o lo mueve dentro de su grupo, y el ojo en la cabecera de un panel lo oculta. Elementos ocultos lista todo lo escondido, con Mostrar y Mostrar todo. Barras de herramientas lista cada barra ya vista, con el ojo y flechas para reordenar. Pestañas renombra, reordena, elimina y añade pestañas.
- Tus preajustes: Guardar la interfaz actual guarda el tema, los atajos, la navegación, las pestañas y la personalización en un archivo (%APPDATA%\Tlender\presets\interface); Aplicar vuelve a ella, con la misma confirmación.
@see preferences interface-defaults workspaces viewport-navigation shortcuts

## Modo Maya {#maya-mode}
@tags maya modo perfil iconos shelf tool box attribute editor hotbox hypershade
El perfil Maya (el selector arriba, a la derecha de la barra de menús) hace que Tlender se parezca a Maya. Lo que trae además del tema, los atajos y las franjas de la ventana:
- Iconos del perfil: el Shelf, la Tool Box y las herramientas usan dibujos propios en el estilo colorido de Maya (hechos para Tlender, ninguno copiado). Un icono que el perfil no dibujó queda con el de Tlender. Preferencias > Personalizar > Iconos del perfil los activa y desactiva y dice cuántos iconos vienen del perfil. Los otros perfiles, el de Blender incluido, usan los iconos de siempre.
- El Shelf muestra sus botones como iconos (el nombre aparece al pasar el ratón); los dibujos del perfil cubren todos los botones del Shelf y de la Tool Box, incluidas las herramientas de malla, de escultura y de pintura.
- Attribute Editor: las Propiedades muestran el objeto activo en pestañas por nodo, como en Maya: el transform (el objeto), el shape (sus datos), un input por modificador (el último en ejecutarse primero) y un material por material de los slots. Cada pestaña usa los mismos campos de las Propiedades. "Pestañas de Tlender", abajo, vuelve a las pestañas de siempre en ese panel (Render, Escena, Mundo...); "Volver al Attribute Editor" regresa.
- Hotbox: mantén Espacio (un toque sigue maximizando el panel). Alrededor del ratón aparecen los menús de la barra, los del conjunto de menús activo (su nombre en el centro) y los otros conjuntos. Abre un menú, quédate sobre un elemento y suelta Espacio: el elemento se ejecuta. Fuera de los menús hay cinco zonas (Views arriba, Show a la derecha, Panels abajo, Selection a la izquierda, Shading en el centro): pulsar el botón izquierdo en una abre su marking menu. Esc cierra sin ejecutar nada.
- Pestaña de materiales (Hypershade): el Shader Editor tiene a su izquierda el navegador de materiales. Crear hace un material de un tipo (Superficie estándar, Lambert, Blinn, Phong; todos sobre el Principled BSDF) y lo deja elegido; cada material de la escena es una muestra (un clic muestra sus nodos cuando el objeto activo lo tiene). El botón derecho en una muestra abre el marking menu del material: hacia arriba lo asigna a la selección, a la derecha muestra los nodos, hacia abajo selecciona los objetos que lo usan, a la izquierda lo duplica. Todo sin salir de la pestaña. En el marking menu del objeto (botón derecho en la vista), la dirección sudeste es Asignar material nuevo, con los cuatro tipos.
@see themes workspaces

## Barra lateral (N) {#sidebar}
@tags barra lateral panel lateral sidebar n pestañas elemento herramienta vista propiedades redimensionar
La vista 3D, el Editor de imagen, el Editor de UV, el Shader Editor y el Graph Editor tienen la misma barra lateral a la derecha, como Blender:
- Cerrada, un pequeño + en el borde derecho, justo debajo de la cabecera, muestra que existe: haga clic para abrirla, o arrástrelo hacia dentro y se abre con el ancho arrastrado. {key:SIDEBAR} (y la N de cada editor) la abre y la cierra.
- Abierta, tiene el título de la pestaña, una X para cerrarla, el contenido (se desplaza con la rueda) y las pestañas verticales en el borde derecho. Arrastre el borde izquierdo para cambiar el ancho.
- Vista 3D: Item (la transformación del objeto activo, del hueso activo en el Modo Pose o la mediana de la selección en el Modo Edición, y las dimensiones), Herramienta (la herramienta activa, pivote, orientación, ajuste y Auto Merge) y Vista (campo de visión, distancia, objetivo y el cursor 3D). Los modos que guardan ajustes aquí van primero: Sculpt (el pincel), Retopo (objetivo, overlay y retopología automática) y Rig (las propiedades y módulos del rig). En el Modo Sculpt y en la pestaña Retopology la barra se abre sola en la pestaña del modo.
- El gizmo de navegación queda a la izquierda de la barra abierta.
- Editor de imagen: Imagen. Editor de UV: Imagen (el selector, el fondo y la cuadrícula UDIM) y UV (la mediana de las UV seleccionadas, editable). Shader Editor: Nodo (la etiqueta y los ajustes del nodo activo). Graph Editor: Curva-F (la extrapolación de la curva activa y el fotograma, valor, interpolación, easing, manijas y tipo del fotograma clave activo).
@see areas interface viewport-navigation

# Primeros pasos {#first-steps}
Un tutorial corto con las cinco tareas de quien empieza: modelar, poner un material, crear un rig, animar un ciclo y renderizar un vídeo. Hazlas en orden o ve directo a la que necesites.

## Empieza aquí {#start-here}
@tags tutorial principiante primero empezar ejemplo proyecto aprender
![La pantalla al abrir: la vista 3D en el centro, la lista de objetos y las Propiedades a la derecha y la línea de tiempo abajo.](inicio-tela.png)
- Vista 3D: donde ves y editas la escena. Una escena nueva tiene un cubo, una cámara y una luz.
- Lista de objetos (arriba a la derecha): todo lo que hay en la escena. Al hacer clic en un nombre se selecciona el objeto.
- Propiedades (debajo de la lista): pestañas con iconos; deja el ratón sobre un icono para leer el nombre de la pestaña.
- Línea de tiempo (abajo): los fotogramas de la animación.
Los atajos funcionan con el ratón sobre la vista 3D. {key:UNDO} deshace.
Para ver un resultado terminado, abre un proyecto de ejemplo (la pantalla de inicio también tiene estos dos). Se abren sin nombre: usa Guardar como para conservar tu copia, y el original no cambia.
- [Abrir el ejemplo: taza](example:mug), con modelo, material, luz y cámara.
- [Abrir el ejemplo: pelota que rebota](example:bounce), un ciclo de animación.
Las cinco tareas: [modelar](#start-model), [material](#start-material), [rig](#start-rig), [animar](#start-animate) y [renderizar un vídeo](#start-render).
@see interface viewport-navigation selection transform

## 1. Modelar una taza {#start-model}
@tags tutorial modelar taza cilindro toroide solidify grosor principiante
![El cilindro sin la tapa, el modificador Solidify dando el grosor y el toroide como asa.](inicio-modelar.png)
- Haz clic en el cubo y pulsa {key:DELETE}.
- {key:ADD_MENU} > Malla > Cilindro.
- {key:TOGGLE_EDIT} entra en el Modo Edición. {key:SELECT_FACE} selecciona caras: haz clic en la tapa de arriba y pulsa {key:DELETE}, que borra la cara. {key:TOGGLE_EDIT} vuelve.
- En las Propiedades, pestaña Modificadores > Añadir modificador > Generar > Solidify. En Grosor pon 0,12.
- Asa: {key:ADD_MENU} > Malla > Toroide. Con el ratón sobre la vista, escribe en orden y confirma cada uno con Enter: {key:SCALE} 0.6; {key:ROTATE} X 90; {key:GRAB} X 1.55.
> El asa puede quedar como un objeto aparte. Para unir los dos en uno, primero aplica el Solidify (Aplicar, en el menú del modificador), haz clic en el asa, Shift + clic en el cuerpo de la taza y pulsa {key:JOIN}.
Siguiente tarea: [poner un material](#start-material).
@see edit-mode transform selection

## 2. Poner un material {#start-material}
@tags tutorial material color textura asignar principiante
![La pestaña Material con el Color base cambiado y la vista en Vista previa del material.](inicio-material.png)
- Haz clic en el objeto y abre la pestaña Material de las Propiedades.
- Si no hay material, haz clic en Nuevo.
- En Superficie, cambia el Color base.
- Para ver rugosidad y metal, haz clic en Vista previa del material, entre los botones de sombreado de la parte superior de la vista 3D.
Un segundo color en algunas caras:
- En la pestaña Material, haz clic en + (nueva ranura) y luego en Nuevo; elige el otro Color base.
- {key:TOGGLE_EDIT}, luego {key:SELECT_FACE}; haz clic en las caras (Shift suma).
- Haz clic en Asignar y vuelve con {key:TOGGLE_EDIT}. El botón Asignar solo aparece en el Modo Edición.
Siguiente tarea: [crear un rig](#start-rig).
@see viewport-shading edit-mode

## 3. Crear un rig {#start-rig}
@tags tutorial rig esqueleto armature auto rig humano pesos automaticos pose principiante
![El meta-rig Humano con Delante activado, para ver los huesos a través de la malla.](inicio-rig.png)
Ten un personaje de una sola malla, de pie en el origen del mundo, mirando hacia -Y.
- {key:ADD_MENU} > Esqueleto > Humano.
- En la pestaña Datos de las Propiedades, activa Delante para ver los huesos a través de la malla.
- {key:TOGGLE_EDIT}: selecciona las puntas de los huesos y muévelas con {key:GRAB} a las articulaciones del personaje. {key:TOGGLE_EDIT} vuelve.
- En la pestaña Datos, haz clic en Generar rig.
- Haz clic en la malla, luego Shift + clic en el rig generado (el orden importa: el rig al final).
- {key:PARENT_SET} > Con pesos automáticos. La barra de estado dice si funcionó o qué falta.
- Con el rig seleccionado, {key:MODE_POSE_TOGGLE} > Modo Pose. Selecciona un control y gíralo con {key:ROTATE}: la malla lo sigue.
Siguiente tarea: [animar un ciclo](#start-animate).
@see bones-edit pose-mode weight-paint

## 4. Animar un ciclo corto {#start-animate}
@tags tutorial animar ciclo repetir bucle fotograma clave rebote extrapolacion principiante
![La línea de tiempo con los fotogramas clave del cubo que sube y baja.](inicio-animar.png)
Este ciclo hace que un objeto suba y baje sin parar (con una pose los pasos son los mismos, en el Modo Pose).
- En la línea de tiempo, pon Fin = 25.
- Ve al fotograma 1, selecciona el objeto y, con el ratón sobre la vista 3D, pulsa {key:INSERT_KEY}.
- Ve al fotograma 13, mueve con {key:GRAB} Z 2 y Enter, y pulsa {key:INSERT_KEY}.
- En la línea de tiempo, haz clic en la clave del fotograma 1 para seleccionarla; clic derecho > Copiar.
- Ve al fotograma 25; clic derecho > Pegar.
- En la línea de tiempo, clic derecho > Seleccionar todos; clic derecho > Extrapolación > Ciclo.
- Vuelve a poner Fin en 24 y pulsa {key:PLAY} para reproducir. El fotograma 25 repite el 1, por eso queda fuera del intervalo.
> La línea de tiempo solo llega hasta Fin: por eso se queda en 25 mientras pegas la última clave.
Míralo hecho: [abrir el ejemplo: pelota que rebota](example:bounce). Siguiente tarea: [renderizar un vídeo](#start-render).
@see timeline keyframes interpolation

## 5. Renderizar un vídeo {#start-render}
@tags tutorial render renderizar video mp4 avi animacion grabar carpeta principiante
![La pestaña Render: el resumen de lo que se va a grabar y el botón para grabar un vídeo.](inicio-render.png)
- Abre la pestaña Render de las Propiedades. Debajo de los botones hay un resumen: cuántos fotogramas, en qué formato y dónde. Una escena nueva graba imágenes PNG, una por fotograma.
- Haz clic en Grabar un vídeo MP4 (en Android el botón graba AVI).
- En la pestaña Salida, revisa la carpeta, el Inicio, el Fin y la resolución.
- Menú Renderizar > Renderizar animación..., revisa el resumen y haz clic en Renderizar. {key:RENDER_ANIMATION} empieza directo, sin preguntar. Esc detiene el render.
- Al terminar, la ventana del render muestra lo que se grabó: en Windows, el botón Abrir la carpeta; en Android, Guardar una copia...
Para practicar sin montar la escena: [abrir el ejemplo: pelota que rebota](example:bounce).
@see camera-view welcome

# Viewport 3D {#viewport}
El Viewport 3D es donde se ve y se edita la escena. Este capítulo cubre la navegación, la selección y las transformaciones.

## Navegar por la vista {#viewport-navigation}
@tags orbitar zoom desplazar vista numpad camara navegacion raton
| Ratón o tecla | Acción |
|---|---|
| Botón central | Orbitar. |
| Shift + botón central | Desplazar la vista. |
| Rueda | Zoom. |
| {key:VIEW_FRONT} / {key:VIEW_RIGHT} / {key:VIEW_TOP} | Vistas frontal, derecha y superior (con Ctrl: trasera, izquierda, inferior). |
| {key:VIEW_PERSP_ORTHO} | Alterna perspectiva y ortográfica. |
| {key:VIEW_ORBIT_LEFT} / {key:VIEW_ORBIT_RIGHT} / {key:VIEW_ORBIT_UP} / {key:VIEW_ORBIT_DOWN} | Orbita por pasos. |
| {key:VIEW_SELECTED} | Encuadra la selección. |
| {key:VIEW_ALL} | Encuadra todo. |
| {key:VIEW_CAMERA} | Mira por la cámara. |
El gizmo de ejes de la esquina superior derecha también gira la vista (clic en un eje para alinear). Los botones de debajo hacen zoom y desplazan arrastrando. Sin teclado numérico o sin botón central, activa las emulaciones en Preferencias > Navegación.
@see walk camera-view selection

## Navegación en primera persona {#walk}
@tags walk wasd caminar volar primera persona
{key:WALK} (el Walk de Blender; en un teclado ABNT2, Shift + la tecla a la izquierda del 1) captura el ratón y recorre la escena como en un juego:
| Tecla | Acción |
|---|---|
| Ratón | Mirar alrededor. |
| W / A / S / D | Avanzar, izquierda, retroceder y derecha (volando hacia donde miras). |
| E o Espacio / Q | Subir / bajar. |
| Shift / Alt | Correr / andar despacio. |
| Rueda | Cambia la velocidad. |
| Clic o Enter | Confirma la nueva vista. |
| Clic derecho o Esc | Vuelve a la vista anterior. |
Mirando por la cámara ({key:VIEW_CAMERA}), el Walk mueve la propia cámara. Al confirmar, la inserción automática graba la posición y el cambio se convierte en un paso de deshacer.
@see viewport-navigation camera-view

## Seleccionar {#selection}
@tags clic caja seleccionar todo invertir ciclar rayos x
- El clic selecciona; Shift + clic añade o quita de la selección.
- Arrastra en un espacio vacío (herramienta Seleccionar) para seleccionar por caja.
- Ctrl + botón derecho arrastrando dibuja un lazo y suma a la selección lo que queda dentro; con Shift, lo quita (objetos, malla y huesos). Un clic sin arrastrar sigue siendo Extruir hasta el cursor en la malla en edición.
- {key:SELECT_ALL} selecciona todo, {key:DESELECT_ALL} deselecciona y {key:SELECT_INVERT} invierte.
- Hacer clic otra vez en el mismo punto pasa al objeto de detrás (útil con objetos superpuestos o huesos dentro de la malla).
- Con los rayos X activados ({key:XRAY}) las mallas se vuelven transparentes y lo que está oculto detrás se puede seleccionar.
El objeto activo (el último clicado) se ve en un naranja más claro: es el que muestran las Propiedades.
@see transform outliner

## Mover, rotar y escalar {#transform}
@tags g r s transformar eje plano ajustar snap trackball limpiar
{key:GRAB} mueve, {key:ROTATE} rota y {key:SCALE} escala la selección siguiendo el ratón. Durante la transformación:
| Tecla | Acción |
|---|---|
| {key:MODAL_AXIS_X} / {key:MODAL_AXIS_Y} / {key:MODAL_AXIS_Z} | Restringe a un eje de la orientación elegida (otra vez: Global, o Local si la elegida es Global; otra vez: libre). |
| {key:MODAL_PLANE_X} / {key:MODAL_PLANE_Y} / {key:MODAL_PLANE_Z} | Restringe al plano de los otros dos ejes. |
| Ctrl | Ajusta: 0,1 m, 5° o 0,1 de escala. |
| Números (0-9, ., -) | Escribe el valor: G 2 mueve 2 m, R 90 gira 90° más, S 0.5 escala a la mitad; - cambia el signo y / lo invierte (1/x). Con un eje, el valor va en él; libre, Tab pasa a Y y Z. El ratón deja de contar mientras hay números. |
| Tab / Ctrl+Tab | El valor siguiente o el anterior. |
| Retroceso / Ctrl+Retroceso | Borra un carácter / el valor entero (todo borrado: el ratón vuelve a contar). |
| = o un operador (+ * ( ) | Modo expresión: la cuenta entera con unidades (=1m+30cm, 90*2, sqrt(2)); X, Y y Z pasan a ser letras. |
| G / R / S | Cambia de transformación a mitad; R R pasa a trackball. |
| Clic o {key:MODAL_CONFIRM} | Confirma. |
| Clic derecho o {key:MODAL_CANCEL} | Cancela. |
{key:CLEAR_LOCATION}, {key:CLEAR_ROTATION} y {key:CLEAR_SCALE} reinician ubicación, rotación y escala. Los hijos de un objeto seleccionado se mueven con su padre.
@see manipulators pivot cursor3d

## Manipuladores {#manipulators}
@tags gizmo herramienta mover rotar escalar transformar global local
La barra de herramientas a la izquierda de la vista tiene Seleccionar, Mover, Rotar, Escalar y Transformar (las tres juntas). Con una de ellas activa, el manipulador aparece en el centro de la selección:
- Mover: flechas (un eje), cuadrados (un plano) y la bola central (libre, en el plano de la vista).
- Rotar: un anillo por eje, el anillo blanco (alrededor de la dirección de la vista) y el interior (trackball).
- Escalar: ejes con cajas, planos, bola central y anillo exterior (uniforme).
Ctrl ajusta mientras arrastras. Shift + arrastrar una flecha o caja usa su plano. Durante el arrastre solo se ve el asa activa, con el ángulo o la distancia.
El manipulador queda en el punto de pivote y usa la orientación elegida en la cabecera (vea Punto de pivote y orientaciones). El tamaño está en Preferencias > Viewport > Tamaño del manipulador.
@see transform pivot preferences

## Punto de pivote y orientaciones {#pivot}
@tags pivote centro origen individual medio caja delimitadora cursor activo orientación global local normal gimbal vista padre ejes solo posiciones
El punto de pivote es el centro de las rotaciones y escalas. Elíjalo en el botón junto a la orientación, en la cabecera de la vista, o con {key:PIVOT_MENU} (menú en el ratón):
| Pivote | Rota y escala alrededor de |
|---|---|
| Centro de la caja delimitadora | El centro de la caja que envuelve la selección. |
| Cursor 3D | El cursor 3D. |
| Orígenes individuales | El origen de cada objeto; en el Modo Edición, el centro de cada isla de caras (o aristas) seleccionadas; en los huesos, la cabeza de cada uno. |
| Punto medio | La media de los elementos seleccionados (el predeterminado). |
| Elemento activo | El objeto, hueso o elemento activo (en el Modo Edición, el último en que se hizo clic). |
"Solo posiciones" (Modo Objeto y Pose) hace que rotar y escalar muevan solo las posiciones: objetos y huesos mantienen su rotación y escala.
La orientación elige los ejes de los manipuladores y de {key:MODAL_AXIS_X} / {key:MODAL_AXIS_Y} / {key:MODAL_AXIS_Z}. Elíjala en el menú de la cabecera o con {key:ORIENT_MENU}:
| Orientación | Ejes |
|---|---|
| Global | Los del mundo. |
| Local | Los del objeto activo; con varios objetos (o huesos en Pose), cada uno usa los suyos. |
| Normal | En el Modo Edición, los de la selección (normal de la cara, dirección de la arista); en los huesos, su dirección; en el Modo Objeto, los del objeto activo. Con Orígenes individuales, cada isla usa su propia normal. |
| Gimbal | Los ejes de la rotación Euler XYZ del objeto (girar en uno no cambia los otros ángulos). |
| Vista | Derecha, arriba y hacia quien mira. |
| Cursor | La rotación del cursor 3D. |
| Padre | Los del padre del objeto (o del hueso activo); sin padre, los del mundo. |
El Editor de UV tiene su propio pivote en la cabecera: caja delimitadora (predeterminado), punto medio u orígenes individuales (cada isla de UV).
@see transform manipulators cursor3d

## Pivote separado del origen (estilo Maya) {#pivot-maya}
@tags pivote maya center pivot centrar hornear bake insert origen rotación escala separado axis cinema 4d
Cada objeto puede tener un pivote de rotación y un pivote de escala separados del origen, como el rotatePivot y el scalePivot de Maya. Sin pivote (lo predeterminado), todo funciona como antes.
- **Objeto > Pivote > Centrar pivote** pone los dos pivotes en el centro de la caja de la geometría. El origen, la malla y los valores de posición, rotación y escala no cambian (a diferencia de Definir origen, que mueve el origen).
- Con un solo objeto (pivote Punto medio, Caja o Elemento activo) o con Orígenes individuales, {key:ROTATE} gira alrededor del pivote de rotación y {key:SCALE} escala desde el pivote de escala; el origen no se mueve. Con el pivote Cursor 3D gira alrededor del cursor como siempre.
- **Afectar solo los pivotes** (en el mismo menú): {key:GRAB} y el manipulador mueven los pivotes a donde sueltes, y el objeto vuelve a su lugar. Uno u otro: activar este desactiva "Afectar solo los orígenes".
- **Hornear pivote** pasa las compensaciones del pivote a la posición del objeto; **Restablecer pivote** devuelve los pivotes al origen. En ambos, el objeto no se mueve.
- Aplicar transformación y Definir origen en un objeto con pivote dejan los pivotes en el mismo lugar del mundo.
Los pivotes se guardan en el .tlend en un bloque opcional al final del archivo, solo cuando algún objeto tiene uno: un Tlender más antiguo abre el resto del archivo y los ignora.
@see pivot transform

## Historial de construcción (estilo Maya) {#construction-history}
@tags historial construcción maya inputs polycylinder paramétrico nodos rehacer radio delete history eliminar cinema 4d
Con el historial de construcción una malla guarda cómo fue hecha y sus parámetros siguen editables, como el INPUTS de Maya. Desactivado por defecto: nada cambia hasta que lo actives.
- **Objeto > Historial de construcción > Grabar historial de construcción** activa la grabación. Desde entonces cada primitiva nueva (Añadir > Malla) recibe el nodo generador (polyCylinder1, polyCube1...) y las operaciones del Modo Edición hechas en ella (Bevel, Inset, Extruir a lo largo de las normales, Loop Cut, Subdividir, Perforar, Triangular y las demás del Modo Edición, menos Cuchillo y Rasgar) se vuelven nodos (polyBevel1, polyExtrudeFace1...). Mover vértices con G / R / S se vuelve un nodo polyTweak.
- **Nodos del historial...** abre la ventana con los nodos del objeto activo. Cambiar el radio, la altura o los segmentos del generador o el ajuste de un nodo (ancho del Bevel, grosor del Inset, distancia del Extruir) rehace la malla entera: las operaciones siguientes acompañan la forma nueva. Cada cambio es un paso de deshacer.
- **Eliminar nodo** quita un nodo y rehace el resto. Si un nodo posterior deja de encajar (cambia el número de vértices, por ejemplo al cambiar los segmentos con operaciones después), el cambio se rechaza y nada cambia.
- Una operación que no entra en el historial y cambia la topología (Cuchillo, Unir, borrar...) detiene el historial: los nodos quedan solo para consulta. Una malla con shape keys o grupos de vértices no se rehace (se perderían).
- **Eliminar historial** (Objeto > Eliminar historial) quita el historial de construcción y aplica los modificadores; la malla queda como está.
El historial se guarda en el .tlend en un bloque opcional al final del archivo, solo cuando alguna malla tiene uno: un Tlender más antiguo abre la malla como está.
@see pivot-maya

## Cursor 3D {#cursor3d}
@tags cursor ajustar snap shift s origen
El cursor 3D (el anillo rojo y blanco) marca dónde nacen los objetos nuevos.
- Shift + clic derecho coloca el cursor en la superficie bajo el ratón, girado como la vista (la orientación Cursor usa esa rotación).
- {key:SNAP_MENU} abre el menú Ajustar: cursor a la selección, al activo o al origen; selección al cursor (con o sin mantener el desplazamiento).
- {key:CURSOR_RESET} devuelve el cursor al origen y encuadra todo.
En Modo Edición, {key:ADD_MENU} añade la primitiva dentro de la malla editada, en el cursor.
@see add-objects

## Sombreado del viewport {#viewport-shading}
@tags solido renderizado alambrico wireframe vista previa material matcap estudio plana cavidad sombra contorno rayos x color fondo hdri circular
Los cuatro botones a la derecha de la cabecera de la vista eligen el sombreado, como en Blender (cada vista 3D tiene el suyo):
| Modo | Qué muestra |
|---|---|
| Alámbrico | Solo las aristas. Con rayos X (por defecto) nada oculta las aristas de detrás. |
| Sólido | Las mallas con iluminación de estudio, un MatCap o plana, sin materiales. |
| Vista previa del material | El resultado de la salida de cada material, como en el render (mezclas de shaders, texturas procedurales y de imagen, emisión, vidrio, transparencia con tramado, mapas normales y relieve: el mismo programa de nodos, por píxel en la GPU) con la luz de un HDRI, rasterizado: rápido, sin path tracing. La primera vez los materiales se compilan en segundo plano (unos segundos) y hasta entonces aparecen colores simples. |
| Renderizado | El renderizador de verdad, refinando mientras dejas de moverte. |
- {key:SHADING_PIE} abre el menú circular de sombreado en el ratón: arrastra hacia un elemento y suelta la tecla, o haz clic. Los elementos: los cuatro modos, alternar rayos X y alternar superposiciones.
- {key:SHADING_WIRE_TOGGLE} alterna entre el alámbrico y el sombreado anterior.
- {key:XRAY} activa los rayos X del modo actual (el Alámbrico tiene los suyos).
La flecha a la derecha de los botones abre las opciones del modo:
- Iluminación (Sólido): Estudio (cinco luces fijas a la cámara, con brillo especular según el metálico y la rugosidad de los materiales), MatCap (una esfera pintada leída por la normal en pantalla; Invertir la refleja) o Plana (solo el color). Las miniaturas eligen la luz o el MatCap.
- Color (Sólido): Material (el color base de cada slot), Objeto, Atributo (el primer atributo de color de la malla, el que escriben las simulaciones; blanco sin ninguno), Único, Aleatorio (del nombre del objeto), Textura y Cuadrícula UV.
- Textura (Sólido): Alfa de la imagen como en Blender — Recorte (no dibuja por debajo del Umbral, 0,1), Punteado o Ninguno (opaca) — y Canal: en lugar de la imagen, lo que llega a una entrada del shader principal, leído del árbol de nodos (Color base, Metálico, Rugosidad, Normal, Emisión, Alfa, AO, Especular, Transmisión, Revestimiento, Subsuperficie, Altura), con texturas, procedurales y mezclas; los datos (metálico, rugosidad) aparecen sin la curva de color.
- Fondo: Tema, Mundo (el color del mundo) o Viewport (un color propio).
- Opciones: ocultar caras traseras, rayos X con opacidad, sombra (de una luz direccional), cavidad (Mundo oscurece las hendiduras, Pantalla usa la curvatura de las normales, o ambos), contorno de los objetos (con su color) y brillo especular.
- Profundidad de campo (Sólido): mirando por la cámara, su desenfoque, el mismo del render final.
- Vista previa del material: el HDRI (Bosque, Estudio, Ciudad, Patio, Interior, Noche, Amanecer y Atardecer), rotación, intensidad, opacidad del mundo detrás de los objetos y desenfoque.
- Vista previa del material > Mundo de la escena: ilumina con el mundo de la escena (pestaña Mundo) en lugar del HDRI (el mundo se evalúa en una rejilla y se vuelve el degradado y los lóbulos de luz de la vista previa). Los materiales solo de volumen aparecen como volúmenes.
> Las opciones de cada vista se guardan en el archivo (.tlend) con la vista guardada.
@see viewport-overlays viewport-gizmos rendered-viewport texture-view smooth-shading

## Superposiciones del viewport {#viewport-overlays}
@tags superposicion overlay contorno outline seleccion rejilla suelo ejes estadisticas origenes extras relacion alambrico orientacion caras normales pliegue costura
El botón con dos círculos activa y desactiva todas las superposiciones ({key:OVERLAYS_TOGGLE}); la flecha de al lado abre el popover, como el Viewport Overlays de Blender:
- Guías: suelo, ejes X, Y y Z, información de texto, estadísticas (objetos, vértices, aristas, caras y triángulos; en Modo Edición, la selección de la malla) y el cursor 3D.
- Objetos: extras (cámaras, luces y vacíos), líneas de relación, contorno de la selección y orígenes (de los seleccionados o de todos).
- Contorno de la selección: los objetos seleccionados reciben un contorno naranja alrededor de su silueta (el activo más claro), dibujado en espacio de pantalla y más transparente donde otro objeto está delante. La lista elige Solo contorno (por defecto), Aristas (todas las aristas del objeto, el aspecto anterior) o ambos. El ancho está en Preferencias > Viewport > Ancho del contorno.
- Geometría: alámbrico sobre el sombreado (con umbral: por debajo de 1 oculta las aristas entre caras casi planas, también en el sombreado Alámbrico; y opacidad), atenuar geometría inactiva (Modo Edición) y orientación de las caras (las vistas por detrás en rojo).
- Huesos y Modo Pose: las opciones de las superposiciones de huesos.
- Modo Edición de la malla: caras y centros, las marcas de las aristas (costuras, afiladas, pliegue y peso del bisel, en los colores de Blender) y las normales de vértice, de esquina y de cara con su tamaño.
Con las superposiciones desactivadas la vista muestra solo el sombreado (ni los huesos ni la malla del Modo Edición), como en Blender. En el viewport renderizado las superposiciones quedan sobre la imagen y se ocultan detrás de las superficies.
@see viewport-shading viewport-gizmos bone-overlays edit-mode

## Gizmos del viewport {#viewport-gizmos}
@tags gizmo manipulador navegacion mover rotar escalar luz camara lente tamaño
El botón con los ejes activa y desactiva todos los gizmos; la flecha abre el popover:
- Navegar: el gizmo de navegación y los botones de zoom, desplazar, cámara y perspectiva.
- Herramientas activas: el manipulador de la herramienta Mover, Rotar, Escalar o Transformar.
- Objeto activo: los gizmos de la luz y la cámara activas. Tamaño de la luz: arrastra el anillo amarillo alrededor de la luz (el radio de la puntual y del foco, el tamaño de la de área). Lente: arrastra el rombo encima del marco de la cámara (la distancia focal). Ctrl redondea, clic derecho o Esc cancela.
- Gizmos de objeto: Mover, Rotar y Escalar muestran el manipulador incluso con la herramienta Seleccionar.
@see viewport-overlays manipulators

## La cámara {#camera-view}
@tags camara lente distancia focal encuadrar vista sensor desplazamiento ortografica panoramica ojo de pez equirrectangular recorte passepartout guias tercios aurea areas seguras
- {key:VIEW_CAMERA} mira por la cámara de la escena (con su giro, desplazamiento y proyección); el borde del encuadre selecciona la cámara.
- Mirando por la cámara, la rueda del ratón (y Ctrl + botón central arrastrando) acerca o aleja el encuadre sin salir de la cámara ni moverla, y Mayús + botón central mueve el encuadre en la vista; {key:VIEW_ALL} hace que el encuadre quepa de nuevo. Orbitar sale de la cámara, como en Blender.
- {key:CAMERA_TO_VIEW} coloca la cámara en la vista actual.
- La navegación en primera persona dentro de la cámara mueve la cámara.
En las Propiedades (pestaña Datos de la cámara), como en Blender:
- Lente: Tipo (Perspectiva, Ortográfica, Panorámica), distancia focal en mm o campo de visión, escala ortográfica, Desplazamiento X/Y y el Recorte (inicio y fin: lo que queda fuera no aparece para la cámara).
- Panorámica: Equirrectangular (con el intervalo de latitud y longitud), Ojo de pez equidistante, Ojo de pez equisólido y Bola espejada, iguales a las de Cycles.
- Cámara: los preajustes de sensores y cámaras de Blender (Full frame, APS-C, Super 35, Alexa, RED...), el Ajuste del sensor (Automático, Horizontal, Vertical) y el tamaño.
- Visualización en el viewport: tamaño, límites, nombre, passepartout (opacidad), áreas seguras y las guías de composición (tercios, proporción áurea, triángulos áureos y armónicos, centro, diagonales).
| Dónde | Qué activa |
|---|---|
| Superposiciones > Cámara | guías, áreas seguras y nombre; plano de foco y límites |
| Gizmos > Cámara > Foco | arrastrar el foco en la vista |
El render usa la cámara de la escena; sin cámara, añade una con {key:ADD_MENU} > Cámara.
@see camera-dof render-settings walk

## Profundidad de campo {#camera-dof}
@tags dof foco desenfoque bokeh apertura fstop f-stop laminas anamorfico plano de foco morado cuentagotas hiperfocal circulo de confusion
Activa Profundidad de campo en las Propiedades de la cámara (el encabezado del panel):
- Objeto de foco: la cámara enfoca a su distancia a lo largo del eje; sin objeto, la Distancia de foco.
- El cuentagotas junto a la distancia: haz clic en una superficie de la vista y queda enfocada. El del objeto elige el objeto de foco.
- F-stop: cuanto menor, más desenfoque (la apertura es la lente / (2 × f-stop), como en Cycles).
- Láminas y Rotación: la forma del bokeh (0 = redondo); Proporción mayor que 1: bokeh ovalado de lente anamórfica.
- El panel muestra el intervalo nítido (donde el desenfoque queda bajo el Círculo de confusión; 0,03 mm en full frame).
En el viewport, la cámara seleccionada (o la de la vista de cámara) muestra el plano de foco morado y translúcido a la distancia de foco: corta los objetos donde la imagen queda nítida. Los límites cerca y lejos de la profundidad de campo aparecen en lila.
- Arrastra el punto morado (en el eje de la cámara) para mover el foco; Ctrl avanza de 0,1 m, Shift es fino, clic derecho o Esc cancela.
- Superposiciones > Cámara activa y desactiva el plano y los límites; Gizmos > Cámara > Foco, el punto.
- El viewport renderizado muestra el desenfoque al mirar por la cámara.
- La vista Sólido muestra el mismo desenfoque mirando por la cámara con la opción Profundidad de campo (popover del sombreado), y la Vista previa del material siempre: calculado en la GPU con el círculo de confusión de la cámara, a media resolución y compuesto con la imagen nítida (sin rayos X).
> El desenfoque es el de Cycles en la CPU y la GPU, también en las cámaras ortográfica y panorámica.
@see camera-view rendered-viewport

# Objetos y modelado {#modeling}
Cómo crear objetos, organizar la escena y editar mallas.

## Añadir y organizar objetos {#add-objects}
@tags anadir primitiva cubo esfera duplicar borrar ocultar renombrar
{key:ADD_MENU} abre el menú Añadir, con búsqueda (basta con escribir): mallas (plano, cubo, esfera UV, icoesfera, cilindro, cono y toroide), curvas, cámara, luces, armature, empty y lattice (la jaula del modificador Lattice). Todo nace en el cursor 3D.
| Atajo | Acción |
|---|---|
| {key:DUPLICATE} | Duplica y empieza a mover. |
| {key:DELETE} | Borra la selección. |
| {key:HIDE} / {key:UNHIDE} | Oculta la selección / muestra todo de nuevo. |
| {key:RENAME} | Renombra el elemento activo (objeto, hueso o nodo) en un campo junto al ratón. |
Los nombres repetidos reciben .001, .002..., como en Blender.
@see outliner parenting cursor3d curves

## Outliner {#outliner}
@tags arbol lista jerarquia coleccion visibilidad buscar filtro aislar duplicar renombrar
El Outliner lista las colecciones y, dentro de ellas, los objetos en árbol: los hijos quedan dentro del padre y los huesos dentro de la armature.
- Cabecera: el campo Buscar (Ctrl+F) muestra solo lo que tiene las palabras en el nombre (las colecciones y los padres de lo encontrado se abren solos); el embudo abre el filtro; el botón de al lado crea una colección nueva dentro de la colección activa.
- Filtro: las columnas de restricción que se ven (Excluir de la capa, Seleccionable, Ocultar en la vista, Desactivar en las vistas, Desactivar en el render), los hijos de los objetos, los huesos y los tipos de objeto (mallas, armatures, empties, luces, cámaras, otros). Cada Outliner tiene el suyo.
- Clic selecciona (en una colección, pasa a ser la colección activa, donde entran los objetos nuevos), Ctrl+clic suma o quita, Mayús+clic selecciona los objetos entre el último pulsado (o el activo) y este, también los ocultos y desactivados; Ctrl+Mayús+clic suma el intervalo a la selección.
- Doble clic o {key:RENAME} renombra (objetos, huesos y colecciones).
- Columnas: clic activa o desactiva; Ctrl+clic aísla (solo esa colección, sus padres y sus hijos quedan; otra vez: todo vuelve); Mayús+clic aplica también a los hijos. En el ojo de un objeto, Ctrl+clic aísla el objeto. Pulsar una columna y arrastrar sobre las demás filas les da a todas el mismo estado (el drag toggle de Blender).
- Mayús+clic en la flecha de una colección abre o cierra todo lo de dentro.
- Arrastrar un objeto sobre otro define el padre; soltarlo en una colección lo mueve allí (con Ctrl, también lo vincula); soltarlo en el espacio vacío quita el padre. Si el objeto arrastrado está seleccionado, los otros seleccionados van con él. Arrastrar una colección sobre otra la pone dentro (con las otras colecciones seleccionadas). Arrastrar cerca del borde desplaza la lista.
- Clic derecho en una colección: Nueva colección, Duplicar colección (con copias de los objetos), Duplicar vinculada (los mismos objetos), Renombrar, Eliminar, Eliminar jerarquía, Seleccionar/Deseleccionar objetos, Expandir/Contraer todo, Instanciar en la escena, Definir color, Visibilidad (aislar, mostrar u ocultar con los hijos, render) y Excluir de la capa.
- Clic derecho en un objeto: Seleccionar, Seleccionar jerarquía, Deseleccionar, Duplicar, Duplicar vinculado, Copiar, Pegar, Renombrar, Eliminar, Eliminar jerarquía, Ocultar/Mostrar, Aislar, Mover a colección, Vincular a colección y Marcar como asset. En el espacio vacío: Nueva colección, Pegar, Mostrar todo y Expandir/Contraer todo.
- Con el ratón encima: {key:OUTLINER_SELECT_ALL} selecciona todo, {key:OUTLINER_DESELECT_ALL} deselecciona, {key:OUTLINER_DELETE} elimina los objetos y colecciones seleccionados (los objetos de una colección eliminada pasan a la de arriba) y {key:OUTLINER_COLL_NEW} crea una colección.
- {key:OUTLINER_HIDE} oculta los seleccionados y {key:OUTLINER_UNHIDE} muestra todo; {key:OUTLINER_SHOW_ACTIVE} desplaza hasta el objeto activo y {key:OUTLINER_SHOW_ALL} vuelve arriba. Todo se puede deshacer.
- Selección por caja: arrastre en el espacio vacío debajo de las filas, o pulse {key:OUTLINER_BOX_SELECT} y arrastre en cualquier lugar de la lista (clic derecho o Esc cancela). Toma objetos y colecciones; Shift suma, Ctrl quita, sin tecla reemplaza la selección.
@see parenting properties collections

## Colecciones {#collections}
@tags coleccion collection grupo capa view layer excluir instancia instance collection mover vincular color
Las colecciones agrupan objetos como en Blender: un árbol que empieza en la Scene Collection, con colecciones dentro de colecciones. Un objeto puede estar en varias a la vez; un objeto en ninguna queda en la Scene Collection.
| Atajo | Acción |
|---|---|
| {key:COLL_MOVE} | Mueve los objetos seleccionados a una colección (o a una nueva). En el Modo Edición, M sigue siendo Fusionar. |
| {key:COLL_LINK} | Vincula también los seleccionados a una colección, sin quitarlos de las otras. |
| {key:COLL_NEW} | Crea una colección nueva con los seleccionados. |
- Visibilidad (en el Outliner): excluir de la capa quita la colección de toda la escena (nada aparece ni se renderiza); ocultar vale solo en el viewport; desactivar en el render la quita solo del render; no seleccionable impide el clic. Valen para las colecciones de dentro.
- Propiedades > Objeto > Colecciones: las colecciones del objeto, + para vincularlo a otra y X para quitarlo de una.
- Instancia de colección: Añadir > Instancia de colección crea un empty que muestra y renderiza los objetos de una colección (Blender: Instancing > Collection). En cualquier empty: Propiedades > Objeto > Instanciado, con el Desplazamiento de la instancia (el punto de la colección que queda en el origen del empty). Una colección dentro de otra instanciada también aparece (hasta 8 niveles).
- Las partículas y el hair pueden esparcir los objetos de una colección (Propiedades > Partículas > Render > Colección; hair > Objetos esparcidos > Colección).
- El .blend importa y exporta el árbol (colores, visibilidad, instancias) en las 6 versiones; el .tlend lo guarda todo desde la v40 (los archivos antiguos abren con todo en Collection).
@see outliner particles hair

## Propiedades {#properties}
@tags pestanas render escena objeto modificadores datos hueso material
El editor Propiedades muestra los ajustes en pestañas en la columna de iconos de la izquierda: Render y Escena arriba; después Objeto, Modificadores, Datos (malla, cámara, luz, armature o empty), Hueso, Restricciones de hueso y Material. Las pestañas que el objeto activo no usa no aparecen.
- Campos numéricos: un clic escribe el valor; pulsar y arrastrar lo cambia. Mientras arrastras, el cursor se oculta y se queda quieto (nunca choca con el borde de la pantalla), el campo se oscurece y, al soltar, el cursor vuelve donde estaba.
- Los campos verdes están animados; los amarillos tienen una clave en el fotograma actual.
- La ruta de arriba ("Cube > Datos") muestra lo que se está editando.
- Con el ratón sobre el editor, {key:PROPS_TAB_NEXT} y {key:PROPS_TAB_PREV} pasan a la pestaña siguiente o a la anterior.
- En la pestaña Modificadores, "Añadir modificador" abre el menú de Blender agrupado por tipo (Editar, Generar, Deformar, Normales, Física), con búsqueda al escribir.
@see keyframes bone-constraints render-settings

## Modo Edición {#edit-mode}
@tags editar vertice arista cara extruir malla tab modelado
{key:TOGGLE_EDIT} entra y sale del Modo Edición de la malla activa.
| Atajo | Acción |
|---|---|
| {key:SELECT_VERTEX} / {key:SELECT_EDGE} / {key:SELECT_FACE} | Selección por vértice, arista o cara. |
| {key:EXTRUDE} | Extruir la selección (y mover): caras como región, aristas en caras, vértices en aristas sueltas. |
| {key:GRAB} / {key:ROTATE} / {key:SCALE} | Transformar la selección. |
| {key:ADD_MENU} | Añadir una primitiva dentro de esta malla. |
| {key:EDGE_MENU} | Menú Arista: marcar y limpiar costuras y aristas vivas. |
| {key:UV_MENU} | Menú UV: desplegar y proyecciones. |
| {key:SELECT_LINKED_PICK} / {key:DESELECT_LINKED_PICK} | Selecciona (o deselecciona) la parte vinculada bajo el ratón; las costuras separan las partes. |
| {key:SELECT_LINKED} | Selecciona todo lo vinculado a la selección. |
Las mallas admiten n-gons. Los grupos de vértices reciben los vértices seleccionados desde el panel Datos > Grupos de vértices.
@see mesh-tools uv-unwrap vertex-groups smooth-shading loop-select

## Editar varios objetos {#multi-edit}
@tags varios objetos multiobjeto edicion tab seleccionados juntos mallas curvas armatures
Con varias mallas seleccionadas (o curvas, o armatures), {key:TOGGLE_EDIT} pone todas en el Modo Edición, como en Blender 2.8+. El objeto activo sigue siendo el activo; los demás entran con él y muestran el overlay de edición.
- Un clic selecciona el elemento más cercano en cualquiera de los objetos (ese objeto pasa a ser el activo); un clic sin Shift limpia la selección de los demás. La caja, {key:SELECT_ALL}, {key:SELECT_LINKED} y los loops valen en todos.
- {key:GRAB} / {key:ROTATE} / {key:SCALE} y los manipuladores transforman la selección de todos alrededor de un solo pivote (Orígenes individuales: cada isla en su propio centro).
- {key:EXTRUDE}, {key:EDIT_DUPLICATE}, {key:DELETE}, Bevel, Inset, Fusionar, Desplegar UV, seams, sombreado y los operadores de hard surface se ejecutan en cada objeto con selección; Loop Cut, Cuchillo y Poly Build trabajan en el objeto bajo el ratón.
- Un {key:UNDO} deshace la operación en todos; la barra de estado suma los recuentos de las mallas; salir del modo los saca a todos.
- Una malla usada por dos objetos (Duplicar vinculado) entra una vez.
@see edit-mode mesh-tools hide-isolate

## Ocultar y aislar {#hide-isolate}
@tags ocultar mostrar esconder aislar vista local local view numpad barra h alt shift
Las formas de Blender de mirar una parte sola:
| Atajo | Dónde | Qué hace |
|---|---|---|
| {key:LOCAL_VIEW} | Cualquier modo | Vista local: solo los objetos seleccionados (en el Modo Edición, los que están en él) en esta vista 3D, encuadrados. Otra vez: todo y la vista vuelven. Solo cambia esta vista. |
| {key:EDIT_HIDE} / {key:EDIT_HIDE_UNSELECTED} / {key:EDIT_REVEAL} | Modo Edición | Oculta la selección / el resto / muestra todo (seleccionado): vértices, aristas y caras de mallas, puntos de curvas y huesos, en todos los objetos del modo. |
| {key:HIDE} / {key:HIDE_UNSELECTED} / {key:UNHIDE} | Modo Objeto | Oculta los objetos seleccionados / los demás / muestra todos. |
| {key:POSE_HIDE} / {key:POSE_HIDE_OTHERS} / {key:POSE_UNHIDE} | Modo Pose | Los huesos. |
| {key:SCULPT_HIDE_FSET} / {key:SCULPT_ISOLATE_FSET} | Sculpt | Ocultar o aislar el face set. |
- Lo que está oculto en el Modo Edición no aparece ni se selecciona; los operadores no lo tocan. El Modo Objeto muestra la malla entera. El ocultar se guarda en el archivo y en deshacer, y las caras ocultas son las mismas del Sculpt (como en Blender).
- En el Outliner, Ctrl+clic en el ojo aísla una colección o un objeto; en el Graph Editor, Shift+H aísla las curvas; en el Editor de luces, Solo aísla luces.
- También en Ver > Vista local y en los menús Objeto / Malla / Curva / Armature > Mostrar/Ocultar.
@see multi-edit outliner sculpt-mask

## Herramientas del Modo Edición {#mesh-tools}
@tags barra de herramientas herramienta activa manipulador gizmo asa extruir region normales individual cursor insertar bisel corte de bucle desplazado cuchillo bisecar poly build spin girar suavizar aleatorizar deslizar aristas vertice encoger inflar empujar tirar cizallar esfera rasgar rip edge extender vertices
En el Modo Edición de una malla, en cualquier espacio de trabajo (Layout, UV Editing, Hard Surface...), la barra de herramientas de la vista 3D recibe, debajo de Seleccionar / Mover / Rotar / Escalar / Transformar, las herramientas de modelado de Blender. La herramienta elegida queda activa y muestra su manipulador, como en Blender: arrastrar el manipulador hace la operación con vista previa en vivo y soltar el botón confirma (el panel Ajustar última operación sigue valiendo). Hacer clic o arrastrar fuera del manipulador selecciona.
- Los botones con un triángulo en la esquina guardan un grupo (Extruir, Corte de bucle, Cuchillo, Suavizar, Deslizar, Encoger, Cizallar, Rasgar): clic derecho, o mantener el botón, muestra las otras herramientas del grupo. Los ajustes de la herramienta activa están en una franja arriba de la vista.
- Las categorías de la barra (Seleccionar, Transformar, Extruir y crear, Cortar, Aristas y bordes, Deformar, Limpiar y unir; en el Modo Objeto, las de Modelado) quedan lado a lado en columnas, 3 por defecto. Cada categoría tiene un asa (un trazo) arriba: arrástrela a otro lugar de la columna o al lado de una columna (abre una columna nueva), y una línea muestra dónde caerá, como al acoplar las áreas. Clic derecho en el asa elige de 1 a 4 columnas o vuelve al valor por defecto. La disposición queda en las preferencias.
| Herramienta | Manipulador | Cómo usar |
|---|---|---|
| Extruir región | Un + en la normal (o tres en X/Y/Z) | Arrastra el +: extruye y mueve a lo largo de él. Los vértices se vuelven aristas, las aristas caras. |
| Extruir por normales / individual | Asa en la normal | Arrastra el asa: extruye y empuja por las normales (cada cara por separado en individual). |
| Extruir hasta el cursor | — | Clic: la selección se extruye hasta el ratón (sin selección: un vértice nuevo). También Ctrl+clic derecho. |
| Insertar caras | Anillo alrededor de la selección | Arrastra el anillo. |
| Bisel | Asa en la normal | Arrastra el asa; la rueda cambia los segmentos. |
| Corte de bucle / Corte de bucle desplazado | El anillo bajo el ratón | Clic y arrastra para cortar y deslizar; el desplazado: arrastra para abrir un bucle a cada lado de las aristas seleccionadas. |
| Cuchillo / Bisecar | — | Cuchillo: clics; Bisecar: arrastra una línea (corta las caras seleccionadas por su plano). |
| Poly Build | El elemento bajo el ratón | Arrastra un vértice (lo mueve) o una arista (la extruye); Ctrl+clic crea caras y vértices; Mayús+clic borra. |
| Girar (Spin) | Disco en el cursor 3D con dos + | Arrastra un +: el ángulo sigue al ratón alrededor del cursor (Ctrl: de 5 en 5°). Pasos y ejes en la franja de la herramienta. |
| Suavizar / Aleatorizar | Asa en la normal | Arrastra a la derecha. |
| Deslizar aristas / vértice | Asa / anillo | Arrastra: las aristas se deslizan sobre las caras vecinas; el vértice, por la arista hacia donde va el ratón. |
| Encoger-inflar / Empujar-tirar | Asa en la normal | Por las normales; o hacia el centro de la selección. |
| Cizallar / A esfera | Cuatro barras / — | Arrastra una barra (cizalla en la vista); A esfera: arrastra a la derecha. |
| Rasgar región / arista | Anillo | Arrastra: las caras del lado del ratón se sueltan; o los vértices se extienden por la arista más cercana ({key:MESH_RIP_EDGE}). |
- {key:EXTRUDE} sigue el modo de selección, como en Blender: en modo vértice, un vértice (o vértices sin arista entre ellos) se vuelve una arista suelta; con aristas y caras, las caras se extruyen juntas como región, las aristas fuera de ellas se vuelven caras y los vértices sueltos aristas. Extruir una hoja entera (sin bordes con caras no seleccionadas) cierra una cáscara: la original queda, invertida.
- El espacio de trabajo Hard Surface mantiene su columna de extras al lado (Puente, Relleno en rejilla, Pinchar, Subdividir, Pliegue, LoopTools, Unir...).
- Las barras de la izquierda (la común, la del Modo Edición, la de los extras de modelado, la de Sculpt y la de Retopología) quedan lado a lado y separadas, con los grupos de herramientas divididos por una línea fina; una barra más alta que la vista se desplaza con la rueda del ratón. {key:TOOLBAR} oculta las barras.
@see edit-mode hard-surface merge

## Seleccionar bucles {#loop-select}
@tags bucle loop anillo ring alt clic seleccionar borde region caras polo
Como en Blender, en Modo Edición:
| Atajo | Acción |
|---|---|
| Alt+clic | Selecciona el bucle de aristas de la arista bajo el ratón (en modo cara, el bucle de caras). |
| Shift+Alt+clic | Añade el bucle; sobre un bucle seleccionado, lo quita. |
| Ctrl+Alt+clic | Selecciona el anillo de aristas (las aristas paralelas a través de los quads). |
| Shift+Ctrl+Alt+clic | Añade o quita el anillo. |
- El bucle atraviesa vértices de 4 aristas y se detiene en los polos (3, 5 o más aristas), en n-gonos y triángulos; en un borde sigue el borde hasta las esquinas. Volver a hacer clic en una arista de borde con el bucle entero seleccionado selecciona todo el borde (y el clic siguiente vuelve al lado). Una arista de un n-gono (la tapa de un cilindro) selecciona su contorno.
- El anillo atraviesa solo quads y se detiene en los bordes y en los n-gonos.
- Con Emular ratón de 3 botones en las Preferencias, Alt+clic navega: los bucles pasan al doble clic (Shift añade, Alt quita, Ctrl es el anillo), como en Blender.
- Malla > Seleccionar bucles (también Editar y el menú contextual): Bucles de aristas y Anillos de aristas (desde las aristas seleccionadas), Seleccionar la región dentro del bucle (las caras encerradas por las aristas seleccionadas, el lado menor) y Seleccionar el bucle del borde (las aristas alrededor de las caras seleccionadas; el modo cara pasa a modo arista).
> La selección de Tlender vive en los vértices: un anillo en modo arista también muestra las aristas que unen las aristas del anillo.
@see edit-mode

## Sombreado suave {#smooth-shading}
@tags shade smooth flat facetado suave automatico angulo arista viva sharp normales auto smooth
El sombreado suave es de cada cara de la malla, como en Blender: una cara suave interpola las normales de sus esquinas (la malla se ve lisa), una cara plana muestra su propia normal. Vale en la viewport (Sólido, rayos X, Textura, Pintura de pesos, Modo Edición, la malla deformada por la armature) y en el render.
| Comando | Dónde | Qué hace |
|---|---|---|
| Sombreado suave / plano | Objeto (y el menú contextual) | Todas las caras de los objetos seleccionados. |
| Sombreado suave automático | Objeto | Caras suaves, pero las aristas entre caras más separadas que el ángulo (30° como en Blender) quedan vivas, también mientras la malla se mueve. |
| Sombreado suave por ángulo | Objeto, Cara | Caras suaves y las aristas por encima del ángulo marcadas como vivas (de una vez). |
| Sombreado suave / plano | Modo Edición > Malla > Cara | Solo las caras seleccionadas. |
| Marcar / Limpiar arista viva | {key:EDGE_MENU} (Arista) | El suavizado no cruza la arista. |
- En Propiedades > Objeto > Visualización en la viewport: Sombreado (Facetado, Suave o Mixto), Suave automático y el ángulo.
- Normales como las de Blender: cada esquina suave recibe la media de las caras suaves alrededor del vértice, ponderadas por el ángulo de la esquina, separadas por caras planas y aristas vivas. Una arista viva sola en medio de una región suave no cambia nada; tiene que cerrar un camino.
- En el render, la luz que llega por debajo del triángulo plano cerca del terminador aún ilumina la cara suave y el rayo de sombra sale de la superficie lisa (el Shadow Terminator Geometry Offset de Cycles): el terminador sale liso, sin escalones oscuros.
- Importar: el .blend trae las caras suaves, las aristas vivas y el Auto Smooth (de la malla en 4.0, del modificador Smooth by Angle en 4.1+); FBX, glTF, OBJ y PLY deciden cara por cara por las normales del archivo.
> Los archivos .tlend antiguos abren con todas las caras de un objeto suave como suaves.
@see edit-mode viewport-shading weighted-normal

## Weighted Normal {#weighted-normal}
@tags weighted normal normales ponderadas hard surface bisel modificador area angulo fuerza cara
El modificador Weighted Normal de Blender, para modelado hard surface: cada esquina recibe una normal hecha de las caras alrededor de su vértice, ponderadas por el área (y/o el ángulo de la esquina). Las caras grandes quedan planas y los biseles estrechos suaves, sin las manchas del sombreado suave común.
- Objeto > Weighted Normal (justo debajo de Sombreado suave, también en el menú contextual) lo activa o desactiva en los objetos seleccionados, con los valores de Blender. Los ajustes están en Propiedades > Modificadores > WeightedNormal; Objeto > Visualización en la vista también tiene la casilla.
| Ajuste | Qué hace |
|---|---|
| Modo de peso | Área de la cara, Ángulo de la esquina, o Área de la cara y ángulo. |
| Peso | 50: promedio simple por el valor; por encima, los valores mayores dominan (100: solo la cara más grande); por debajo, lo contrario. |
| Umbral | Valores más cercanos que esto cuentan como iguales (el mismo peso). |
| Mantener aristas vivas | Las aristas vivas y las caras planas siguen separando el sombreado (pesos por abanico). |
| Influencia de la cara | Solo cuentan las caras más fuertes alrededor del vértice: Modo Edición > Malla > Cara > Fuerza de la cara (Débil, Media, Fuerte). |
- Funciona con caras planas o suaves (las normales valen para todas las esquinas), en la vista, en Modo Edición, en la malla deformada por la armature (calculado en la CPU) y en el render.
- .blend: importa y exporta el modificador (el 4.0 recibe el Auto Smooth que exige) y la fuerza de las caras.
> Flujo común: biselar las aristas, Sombreado suave automático y luego Weighted Normal.
@see smooth-shading edit-mode

## Shape keys {#shape-keys}
@tags shape key blend shape morph correctiva basis relativa absoluta expresion facial mezclar propagar
Las shape keys guardan formas alternativas de la misma malla (expresiones, correctivas), como en Blender. La primera clave (Basis) es la referencia; en modo Relativo cada otra suma valor × peso del grupo × (clave − clave relativa).
| Comando | Dónde | Qué hace |
|---|---|---|
| + / − | Propiedades > Datos > Shape keys | El primer + crea la Basis; los siguientes, claves con la forma de la Basis (valor 1, como en Blender 5). |
| Valor, rango, grupo, Relativa a | Debajo de la lista | El valor queda dentro del rango; el grupo de vértices pesa la clave; Relativa a elige desde dónde se mide. |
| Nueva combinada, Duplicar, Reflejar, Convertir en Basis, Aplicar a la Basis, Aplicar / Borrar todas, Copiar de objetos | Flecha de la lista | Los operadores de Blender. |
| Bloqueo de shape key (alfiler) | Junto a Relativo | Muestra solo la clave activa. |
| Mezclar desde la shape key, Propagar | Modo Edición > Malla > Shape keys | Los vértices seleccionados van hacia otra clave, o quedan donde están en todas. |
- En el Modo Edición editas la clave activa; al salir, las claves relativas a ella siguen el cambio (si no se creó ningún vértice). El candado de una clave impide editarla.
- Los valores son animables: {key:INSERT_KEY} con el ratón sobre el valor (o el rombo) crea la key en la ruta de Blender key_blocks["nombre"].value; el Dope Sheet tiene el modo Editor de shape keys y el Graph Editor muestra las curvas.
- Drivers: clic derecho en el valor > Añadir driver (la correctiva dirigida por la rotación de un hueso es el caso típico); las variables de otros drivers pueden leer los valores.
- Rendimiento: cada clave guarda solo los vértices que cambia; la mezcla corre en la GPU con el skinning; deshacer no copia las claves. Medido en 2 M de vértices con 50 claves: cambiar un valor cuesta 0,001 ms de CPU.
- Duplicar (Shift+D), copiar y pegar geometría llevan las claves; el modo Absoluto interpola las claves por el Tiempo de evaluación (Lineal, Cardinal, B-Spline, Catmull-Rom).
@see edit-mode drivers dope-sheet skinning

## Curvas {#curves}
@tags curva spline bezier nurbs poly trayectoria circulo bisel extrusion tubo cable afilar taper perfil rellenar convertir
Objetos curva como los de Blender: splines Bézier, Poly y NURBS, evaluadas en una malla que se ve en la vista, el render, la selección y los exportadores. {key:ADD_MENU} > Curva: Bézier, Círculo, Curva NURBS, Círculo NURBS y Trayectoria, con los valores de Blender, en el cursor 3D.
| Panel (Propiedades > Datos) | Ajustes |
|---|---|
| Forma | Dimensiones 2D/3D, resolución de vista previa y de render, relleno (2D: Ninguno, Atrás, Frente, Ambos; 3D: Completo, Atrás, Frente, Mitad), método de torsión (Mínima, Tangente, Z arriba) y suavizado de torsión. |
| Geometría | Desplazamiento, extrusión, objeto de afilado (modo Reemplazar, Multiplicar o Sumar) y mapear afilado. |
| Bisel | Redondo (profundidad y resolución) u Objeto (el perfil es otra curva), y rellenar extremos. |
| Spline activa | Tipo, cíclica, orden y extremos (endpoint) de la NURBS, resolución, suave, interpolación de la inclinación y del radio. |
- El radio de cada punto engrosa el bisel y la inclinación gira el perfil alrededor de la curva ({key:CURVE_TILT} y {key:CLEAR_SCALE} en el Modo Edición).
- Objeto > Convertir: Convertir en malla (la malla evaluada pasa a ser un objeto malla) y Convertir en curva (las aristas sueltas y los bordes de las caras pasan a splines Poly).
- Rápido en escenas grandes: cada spline se evalúa en un hilo y se guarda; editar un punto rehace solo su spline y, si el número de vértices no cambia, la malla se actualiza en su lugar.
- Duplicar ({key:DUPLICATE}) copia los datos de la curva.
- .tlend guarda las curvas; .blend importa y exporta los objetos curva (Blender 4.0 a 5.3), con bisel y afilado por objeto y los materiales; FBX, glTF, USD, Alembic, OBJ, PLY y STL exportan la malla evaluada, como Blender.
> El perfil de bisel personalizado (Profile) de Blender entra como Redondo; los nodos NURBS personalizados se recalculan.
@see curve-edit add-objects

## Editar curvas {#curve-edit}
@tags modo edicion curva asa manija vector alineada libre automatica extruir subdividir segmento ciclica inclinacion radio tilt
{key:TOGGLE_EDIT} en una curva entra en su Modo Edición: los puntos, las asas de las Bézier (coloreadas por tipo, como en Blender) y el polígono de control de las NURBS.
| Atajo | Acción |
|---|---|
| Clic / {key:SELECT_ALL} / caja | Selecciona puntos y asas. |
| {key:SELECT_LINKED_PICK} / {key:SELECT_LINKED} | Selecciona la spline bajo el ratón / las splines con algo seleccionado ({key:DESELECT_LINKED_PICK} deselecciona). |
| {key:GRAB} / {key:ROTATE} / {key:SCALE} | Mueve, gira y escala los puntos (con sus asas) y las asas solas. |
| {key:EXTRUDE} | Alarga el extremo seleccionado con un punto nuevo y empieza a moverlo. |
| Ctrl+clic derecho | Un punto nuevo después del extremo seleccionado (o una spline nueva). |
| {key:EDIT_DUPLICATE} | Duplica los puntos seleccionados en una spline nueva y empieza a mover. |
| {key:CURVE_HANDLE_MENU} | Tipo de asa: Automática, Vector, Alineada, Libre, Automática limitada, alternar libre/alineada. |
| {key:CURVE_CYCLIC} | Cierra o abre la spline. |
| {key:CURVE_MAKE_SEGMENT} | Une los extremos de dos splines (o cierra una). |
| {key:CURVE_TILT} / {key:CLEAR_SCALE} | Inclinación / radio de los puntos, arrastrando (Ctrl ajusta). |
| {key:DELETE} | Eliminar vértices o segmentos. |
- Menús Curva, Puntos de control y Segmentos: Subdividir, Invertir dirección, Tipo de spline (convierte entre Poly, Bézier y NURBS como Blender), Suavizar, Mostrar asas y Mostrar normales.
@see curves edit-mode transform

## Grease Pencil {#grease-pencil}
@tags grease pencil lapiz dibujo 2d formas rectangulo caja circulo elipse linea recta polilinea poligono arco curva bezier trazos capas fotogramas clave onion skin borrador presion bote cubo rellenar relleno colorear pintar area
Dibujo 2D en el espacio 3D, animado por fotogramas clave de dibujo (como el Grease Pencil de Blender).

**Para empezar a dibujar** hay dos caminos:
- La **pestaña 2D Animation** (junto a Animation), como la de la plantilla 2D Animation de Blender: vista grande, Dope Sheet con las capas abajo, Outliner y Propiedades a la derecha. Al entrar, un Grease Pencil activo pasa al modo Dibujo. En una escena sin Grease Pencil, la vista muestra **Crear proyecto 2D**: un clic prepara, **en la escena actual** (nada se borra ni se reemplaza y no pregunta si quieres guardar), la cámara frontal "Camera 2D" (pasa a ser la cámara de la escena), el fondo blanco en la vista (el mundo de la escena queda igual), el objeto "Stroke" con las capas "Fills" y "Lines", los materiales "Solid Stroke", "Red Stroke" y "Solid Fill", Auto Key activado y el modo Dibujo. Un {key:UNDO} lo deshace todo. Para empezar de cero, **Animación 2D** en la pantalla de inicio abre un archivo nuevo igual a la plantilla de Blender (sin cubo y con el mundo blanco). Quien ya tenía pestañas guardadas recibe la nueva sin perder las suyas.
- En cualquier escena, {key:ADD_MENU} > Grease Pencil > En blanco crea el objeto "GPencil" en el cursor 3D y sigue en el modo Objeto (como en Blender). Haz clic en el botón **Entrar en el modo Dibujo**, abajo en la vista (o {key:MODE_POSE_TOGGLE}, el botón derecho o el selector de modo). {key:TOGGLE_EDIT} entra en el **modo Edición**, para seleccionar trazos.

Un objeto sin nada dibujado en el fotograma actual se ve como una marca con un lápiz en su origen; un clic en ella lo selecciona.

| Acción | Cómo |
|---|---|
| Dibujar | Arrastra con el botón izquierdo, el lápiz o un dedo. |
| Cancelar el trazo | {key:MODAL_CANCEL} o el botón derecho mientras dibujas. Con el borrador detienen el arrastre (lo borrado queda; deshaz para recuperarlo). |
| Borrar | {key:GP_ERASE} (otra vez vuelve a dibujar), Ctrl mientras dibujas, o la punta de borrar del lápiz. El modo **Punto** corta el trazo en el círculo; **Trazo** borra el trazo entero. Borra en todas las capas sin bloquear y visibles; con **Capa activa** activado (en la cabecera, con el borrador, o en el menú del botón derecho), solo en ella. |
| Borrar en caja | {key:GP_BOX_ERASE} y arrastra un rectángulo; {key:MODAL_CANCEL} o el botón derecho cancelan. En el modo **Punto** salen los puntos de dentro y el trazo se divide (no se crea un punto en el borde; un trazo cerrado se abre); en el modo **Trazo** sale entero todo trazo con un punto dentro. La misma regla de capas, un paso de deshacer. |
| Rectángulo, Círculo, Línea, Polilínea, Arco y Curva | En la barra izquierda, el botón de formas (mantenlo o usa el botón derecho sobre él para elegir; también en el clic derecho de la vista). Arrastra: **Shift** hace un cuadrado o un círculo y ajusta línea, arco y polilínea a 45°; **Alt** dibuja desde el centro (Rectángulo, Círculo, Línea y Arco). La Curva no usa ninguno. Al soltar, la forma **espera**: arrastra los tiradores (en el Arco, el del medio; en la Curva, los dos del medio); **G** mueve, **R** rota y **S** escala (clic, Enter o la misma tecla lo fijan; Esc deshace solo ese ajuste); las flechas arriba y abajo cambian las subdivisiones (también en la cabecera); {key:GP_RADIUS} y {key:GP_STRENGTH} cambian el radio y la fuerza. **Polilínea:** cada clic pone un punto (arrastra antes de soltar para ajustarlo) y el último tramo sigue al puntero. **E** (Línea, Arco, Curva y Polilínea) empieza un tramo más al final: haz clic donde termina. **Enter** y el botón central confirman lo que ves, incluido el tramo que sigue al puntero. También confirman, dejando solo lo ya puesto: un clic fuera de los tiradores (que empieza otra forma; en la Polilínea pone un punto), cambiar de herramienta o de cuadro y navegar en la vista, que sigue navegando (rueda, teclas de vista del Numpad, Home, Shift o Ctrl + botón central, el gizmo de navegación). **Esc**, **Q** o el botón derecho cancelan. Un clic sin arrastrar no hace nada (en la Polilínea es el primer punto). El trazo sale como en la vista previa (Rectángulo y Círculo cerrados), con un paso de deshacer por forma. |
| Rellenar (bote) | La herramienta **Rellenar** (bote, en la barra izquierda o en el clic derecho) crea, con un clic dentro de un área rodeada de trazos, **un trazo cerrado** con el material activo, en el plano de dibujo, con un paso de deshacer. El material necesita **Relleno**: si no, la vista ofrece **Nuevo material de relleno**. Forman el contorno los trazos cuyo material muestra el **Trazo**, en las capas elegidas en **Capas** (Visibles, Activa, Capa superior, Capa inferior, Todas las superiores, Todas las inferiores; una capa oculta nunca cuenta). Usa lo que se ve en la vista: el área entera debe estar visible. **Precisión** sube la resolución; **Dilatar** (1 px) lleva el color bajo las líneas (negativo deja un margen); **Grosor** es el radio de línea del trazo creado (también con {key:GP_RADIUS} y los corchetes {key:GP_SMALLER} {key:GP_BIGGER}); **Simplificar** quita puntos. El estado dice por qué no se rellenó: clic sobre una línea, área abierta, área demasiado pequeña, plano de lado o capa bloqueada u oculta. Las islas dentro del área quedan cubiertas (sin agujeros). El trazo nuevo va a la capa activa, sobre los que ya tiene: para que el color quede bajo las líneas, rellena en una capa inferior (la "Fills" del proyecto 2D). Con Auto Key en un cuadro sin clave, la clave nueva empieza vacía salvo con **Dibujo aditivo**. Esc o el botón derecho, antes de soltar el clic, cancelan. |
| Cierre de huecos | Para un contorno con aberturas. Cuando el bote encuentra el área abierta, el botón **Cerrar huecos en 10 px y rellenar** aparece abajo en la vista y repite el mismo clic (20, 40, 80 y 100 px si hace falta). En **Opciones de relleno** (o el clic derecho), **Cierre de huecos** tiene el **Tamaño** en píxeles de la vista (0 lo desactiva; no cambia con el zoom), el modo **Extender** (prolonga cada extremo suelto en su dirección) o **Radio** (une cada extremo suelto al extremo más cercano dentro del tamaño), **Colisión con trazos** (la extensión se detiene en el primer trazo que encuentra) y **Ayudas visuales**: las líneas de cierre se ven en cian mientras el bote está elegido; el primer clic abre el ajuste (rueda o RePág / AvPág cambian el tamaño, **S** alterna Extender / Radio, **D** la colisión) y el clic siguiente rellena; Esc, el botón derecho o **Cancelar** salen sin rellenar. Las líneas de cierre no se añaden al dibujo. |
| Radio / fuerza | {key:GP_RADIUS} / {key:GP_STRENGTH}: mueve el ratón y haz clic. {key:GP_SMALLER} y {key:GP_BIGGER} reducen y aumentan el radio. |
| Color y material | {key:GP_MATERIAL_MENU}, o la muestra de la cabecera. |
| Capa | {key:GP_LAYER_MENU}, o la caja de la cabecera. |
| Menú de fotogramas clave | {key:GP_KEY_MENU}: insertar en blanco, duplicar o eliminar el activo. |
| Insertar fotograma clave en blanco | {key:GP_BLANK_FRAME} |
| Menú del botón derecho | Radio, fuerza, herramienta, color, capa, fotogramas clave y **Salir del modo Dibujo** (nada que borre o mueva el objeto). |

- Los atajos son los de Blender. Como en Blender, **B** es el borrador de caja y la herramienta Dibujar no tiene tecla (usa la barra izquierda o {key:GP_ERASE} otra vez). Borrar con **E** es un extra de Tlender.
- **Cabecera del modo Dibujo**: color y material, radio, fuerza (con el borrador, el modo), capa activa, **Plano de dibujo** y **Posición del trazo**, **Auto Key** y el menú **Pincel**. La barra izquierda tiene Dibujar, Borrar, Rellenar, el botón de las formas e Interpolar. Con el bote, la cabecera muestra el color, el Grosor, las Capas y **Opciones de relleno**. Abajo en la vista: la capa activa y el fotograma clave al que irá el próximo trazo.
- **Color**: la muestra enseña el color tal como se ve el trazo. Cambiar el color de un material repinta **todos** los trazos hechos con él (el menú dice cuántos). Para otro color sin cambiar lo hecho, usa **Nuevo color (material nuevo)**; también hay un **material solo de relleno**.
- **Avisos**: con el plano de dibujo de canto, un aviso ofrece **Mirar de frente al plano** o **Dibujar en el plano de la vista**. Si un trazo queda oculto detrás de una malla, **Mostrar en frente** activa **Delante** en el objeto (también en Propiedades > Datos): los trazos se ven sobre las mallas en la vista. Con **Capa activa** activado, el borrador avisa cuando los trazos están en otra capa. Sin Auto Key, el estado dice cuándo el trazo o el borrador cambió el fotograma clave de otro fotograma.
- En pantalla táctil (Tlender Mobile), el modo Dibujo tiene su propia barra táctil: **Dibujar**, **Borrar**, **Rellenar** (toca dentro del área: se rellena al levantar el dedo; dos dedos navegan sin rellenar; **Radio -/+** cambia el Grosor), **Rectángulo**, **Círculo**, **Línea**, **Polilínea**, **Arco** y **Curva** (un dedo o el lápiz arrastra la forma y sus tiradores, más grandes con el dedo; en la Polilínea cada toque pone un punto, y puedes arrastrar antes de levantar para ajustarlo; mientras la forma espera, **Confirmar**, **Cancelar** y **Subdiv -/+** aparecen al principio de la barra, con **Extender** en Línea, Arco y Curva: tócalo y después donde termina el tramo nuevo; Shift y Alt de la barra valen en el arrastre; dos dedos confirman lo ya puesto y navegan), **Caja** (tócalo y arrastra el rectángulo con un dedo o el lápiz; toca **Caja** otra vez para desistir; con dos o tres dedos se navega y la caja sigue armada), el color, **Radio -/+**, **Fuerza -/+**, **Capa**, **< Fotograma** y **Fotograma >**, **En blanco**, **Duplicar**, **Fotogramas clave** y **Salir del modo**; después Esc, Ctrl (borra mientras se mantiene), Deshacer, Rehacer y las vistas. Las teclas que no hacen nada en el modo no aparecen.
- La presión del lápiz cambia el radio y la fuerza (menú Pincel). Con dos o tres dedos se navega la vista y se descarta el trazo empezado. Un paso de deshacer por trazo.
- **Trazo** (menú Pincel, como en Blender): el dibujo usa todas las muestras del lápiz, del dedo y del ratón, no solo una por fotograma de pantalla. **Estabilizar el trazo** (desactivado; Radio 40 px, Factor 0,9) hace que el trazo siga al puntero con retraso; **Suavizado activo** (0,35) alisa la punta mientras dibujas; **Posprocesado** (activado), al soltar, aplica **Suavizar** (0) en sus **Iteraciones** y **Simplificar** (0,4 px) quita los puntos que no cambian la forma ni la presión. El estabilizador no tiene atajo.
- **Plano de dibujo**: Vista, Frente X-Z (el predeterminado), Lado, Superior o Cursor, por el origen del objeto o por el cursor 3D.
- **Fotogramas**: sin fotograma clave hasta el fotograma actual, el primer trazo crea uno. Con Auto Key, dibujar en otro fotograma crea un fotograma clave nuevo (en blanco, o una copia con **Dibujo aditivo**); sin él, el trazo va al mostrado. Cada uno dura hasta el siguiente. Sin reproducción, el onion skin muestra el anterior (verde) y el siguiente (morado).
- **Render**: los trazos se componen sobre la imagen de todos los motores (F12, Ctrl+F12 y --render), sin onion skin; con película transparente el alfa acompaña. Las cámaras panorámicas no muestran los trazos.
- **Línea de tiempo y Dope Sheet**: los fotogramas clave de Grease Pencil aparecen con los demás (el Dope Sheet tiene una fila por objeto y una por capa, la de arriba primero; el candado bloquea y el ojo oculta la capa). Clic selecciona (Shift suma), arrastrar o {key:AE_GRAB} mueve, {key:AE_DELETE} elimina; el botón derecho tiene el **Tipo de clave**, **Insertar fotograma clave en blanco** y **Duplicar el fotograma clave activo**. En el modo Dibujo, {key:GP_KEY_MENU} y {key:GP_BLANK_FRAME} sobre la línea de tiempo valen para el dibujo. Una clave soltada sobre otra la reemplaza; las claves de una capa bloqueada no cambian. Las flechas arriba y abajo también saltan por ellas. El Editor de action, el Editor de gráficos y los conjuntos de canales no las muestran; escalar claves todavía no vale para ellas.
- **Duplicar, copiar y pegar claves** (línea de tiempo y Dope Sheet): {key:AE_DUPLICATE} duplica las claves seleccionadas y las copias siguen el ratón (clic o Enter confirma; Esc o el botón derecho cancelan). {key:AE_COPY} copia y {key:AE_PASTE} pega con la primera clave copiada en el fotograma actual, manteniendo la separación; la clave que ya esté en un fotograma de destino se reemplaza. **Copiar** y **Pegar** también están en el menú del botón derecho. Las claves copiadas de **una** capa van a la **capa activa** del objeto activo; de **dos o más**, cada una va a la capa del mismo nombre en el objeto de origen (o en el activo, si el de origen no se muestra), y lo que no tiene destino queda fuera, con aviso. Las capas bloqueadas se pueden copiar, pero no reciben copias. Las claves pegadas quedan sin seleccionar. Copiar solo claves de curvas (ninguna de Grease Pencil) olvida las de Grease Pencil copiadas antes. La copia comparte el dibujo con la original hasta que se edita una de las dos, y se olvida al crear o abrir otro archivo.
- **Modo Edición (seleccionar trazos enteros)**: {key:TOGGLE_EDIT} entra y sale (desde el modo Dibujo, vuelve al modo Dibujo); también están el botón **Modo Edición** abajo en la vista, el botón derecho y el selector de modo. {key:MODE_POSE_TOGGLE} va al modo Dibujo. Un **clic** en un trazo lo selecciona solo; **Shift** + clic suma o quita; un clic en el vacío deselecciona todo. **Arrastrar** hace una caja (también {key:SELECT_BOX}): un trazo con cualquier punto dentro se selecciona entero; **Shift** suma y **Ctrl** quita. {key:SELECT_ALL} selecciona todo, {key:DESELECT_ALL} deselecciona y {key:SELECT_INVERT} invierte. Cuentan los trazos del fotograma actual en las capas visibles y sin bloquear. Los seleccionados reciben una línea naranja (en un relleno sin trazo, su contorno) y abajo en la vista aparece cuántos son. Cada cambio de selección es un paso de deshacer. Con el tacto: toca un trazo, arrastra un dedo para la caja y navega con dos dedos; en la barra, **Shift** suma, **A** selecciona todo, están **Desmarcar todo**, **Invertir** y **Dibujar**, y **Tab** sale. **Mover, rotar y escalar**: {key:GRAB}, {key:ROTATE} y {key:SCALE} transforman los trazos seleccionados alrededor de su punto mediano (el Mover libre va en el plano de la vista: en la vista frontal, el plano de dibujo Frontal). Como con los objetos: X, Y y Z fijan un eje (otra vez: el otro conjunto de ejes; una más: libre), Shift + eje fija el plano, se puede escribir el valor, Ctrl avanza en pasos y el imán funciona con Mover, llevando el punto mediano al objetivo. Un clic o Enter confirma (un paso de deshacer); Esc o el botón derecho devuelve todo exactamente como estaba. El grosor de los trazos no cambia, y otro fotograma clave que compartía el mismo dibujo queda como estaba. Los tres están también en el menú del botón derecho. Con el tacto: selecciona, toca **G**, **R** o **S** en la barra, arrastra un dedo (mueve como un panel táctil) y levántalo para confirmar; **Esc** en la barra cancela. Duplicar y eliminar trazos aún no está disponible; tampoco la selección de puntos y segmentos.
- **Eliminar, duplicar y material (modo Edición)**: {key:GPE_DELETE_MENU} abre el menú **Eliminar** con **Eliminar trazos** (los seleccionados) y **Eliminar fotograma activo** (el fotograma clave de dibujo que muestra la capa activa, con todos sus trazos). {key:GPE_DUPLICATE} **duplica** los trazos seleccionados y las copias siguen al ratón, como con {key:GRAB}: el clic o Enter confirma; Esc o el botón derecho dejan las copias en el lugar de los originales. Las copias quedan seleccionadas, encima de los originales. Para **cambiar el material** de los trazos seleccionados: en **Propiedades > Material**, elige el slot y haz clic en **Asignar** (**Seleccionar** y **Deseleccionar** marcan o desmarcan los trazos de ese material); o botón derecho > **Asignar material**. Duplicar, Eliminar y Asignar material también están en el botón derecho. Cada acción es un paso de deshacer, y las capas bloqueadas u ocultas quedan fuera. En el móvil, la barra táctil tiene **Duplicar** (arrastra un dedo para mover las copias y levántalo para confirmar), **Material** (elige el material y toca Asignar) y **X** (el menú Eliminar).
- **Interpolar (intermedio)**: en un fotograma **entre dos claves** de la capa, {key:GP_INTERPOLATE} en el Modo de dibujo muestra al instante el dibujo intermedio en una clave **Breakdown**. Mueve el ratón hacia los lados (media anchura de la vista = 100%) o usa la rueda (1% por paso) para cambiar el **Desplazamiento**; el texto bajo la vista muestra el desplazamiento y la posición entre las dos claves. Clic, **Enter** o **Confirmar** lo aplican (un paso de deshacer, "Interpolar"); **Esc**, el botón derecho o **Cancelar** lo dejan todo como estaba. La herramienta **Interpolar** (barra izquierda o botón derecho) hace lo mismo arrastrando, y al soltar confirma; desde un menú el intermedio espera y solo un arrastre cambia el desplazamiento. En el **Modo de edición**, {key:GPE_INTERPOLATE} usa solo los trazos **seleccionados en las dos claves** (ve a cada una y selecciona). Los trazos se emparejan **por orden** (el 1º con el 1º); el trazo con menos puntos se redistribuye; se interpolan posición, radio, opacidad, suavidad y opacidad del relleno; material y cerrado vienen de la clave anterior. Los trazos de más de la clave **anterior** se copian sin cambios y los de más de la **siguiente** quedan fuera (el estado dice cuántos). Repetirlo en una Breakdown la rehace; otra clave en el fotograma no se sustituye. **Opciones de interpolar** (cabecera con la herramienta, o botón derecho): **Capa activa** o **Todas las capas** (las bloqueadas y ocultas quedan fuera), **Invertir** (automático evita trazos cruzados), **Excluir Breakdowns**, **Suavizar** e **Iteraciones**. Si no hay una clave antes y otra después, o solo las tiene otra capa, el estado dice qué hacer. En el móvil, toca **Interpolar** en la barra, arrastra un dedo hacia los lados y toca **Confirmar** o **Cancelar**.
- **Interpolar secuencia (varios fotogramas a la vez)**: {key:GP_INTERP_SEQ} en el Modo de dibujo, o {key:GPE_INTERP_SEQ} en el Modo de edición (solo los trazos seleccionados en las dos claves), crea de una vez claves **Breakdown** entre las dos claves vecinas, a ritmo **lineal**, sin ajustar el desplazamiento. La clave **anterior** es la que se muestra en el fotograma actual (también vale estando encima de ella; los fotogramas anteriores no cambian) y la **siguiente** es la primera después. **Paso de la secuencia** (en **Opciones de interpolar**) pone una clave cada tantos fotogramas, contados desde la anterior (1 = todos). Las demás opciones (capas, invertir, excluir Breakdowns, suavizar) funcionan como en el intermedio de un fotograma, y cada clave sale como saldría allí. Con **Excluir Breakdowns**, las Breakdowns ignoradas que caigan en un fotograma del paso se sustituyen y las otras se quedan. Todo es un paso de deshacer, "Interpolar secuencia". Si las dos claves están en fotogramas vecinos (como justo después de una secuencia) o el Paso es mayor que el intervalo, no cambia nada y el estado lo avisa. También está en el botón derecho, en la barra izquierda del Modo de edición, en la cabecera con la herramienta **Interpolar** y, en el móvil, en el botón **Secuencia** de la barra táctil (un intermedio en espera se descarta antes).
- **Propiedades > Datos**: **Delante**; la lista de **Capas** (añadir, quitar, subir y bajar; iconos de onion skin, candado y ojo), el nombre, la opacidad y, en **Ajustes de la capa**, **Color del tinte** y **Factor del tinte** (un color mezclado sobre los trazos; no es el color del lápiz, y con factor 0 no cambia nada); y el **Onion skin** (modo Fotogramas, Fotogramas clave o Seleccionados, cuántos antes y después, opacidad, desvanecer, colores y filtro por tipo de clave). El menú de superposiciones de la vista activa y desactiva el onion skin en la vista.
- **Propiedades > Material**: **Trazo** y **Relleno**, cada uno con mostrar y color (con alfa), el aviso de cuántos trazos pinta el material y **Nuevo material para los próximos trazos**.
- Todavía no hay: en el modo Edición, copiar y pegar trazos ni la edición de puntos; escultura de trazos, modificadores ni importación o exportación (los exportadores saltan el objeto).
@see add-objects viewport-overlays

## Pelo y esparcir objetos {#hair}
@tags pelo cabello pelaje hebras guias hijos curves interpolar agrupar clump encrespar frizz rizar curl ruido noise trenza braid recortar trim esparcir scatter instancias piedras arboles densidad poisson dinamica fisica
Un objeto de pelo crece en una malla (la superficie): {key:ADD_MENU} > Pelo con la malla activa: Pelo vacío, Pelaje, Pelo largo y Esparcir objetos (los objetos seleccionados junto con la superficie son los esparcidos). El pelo queda hijo de la superficie y sigue su deformación (armature, shape keys).
- **Guías**: pocas curvas editables fijadas a triángulos de la superficie (peinadas en el Modo Esculpir). **Hebras generadas**: millones de hijos repartidos en la superficie, cada uno interpolando las 4 guías más cercanas (como el Interpolate Hair Curves de Blender), hechos en la GPU en cada cambio y dibujados como líneas; el render usa las mismas hebras, como cintas orientadas a la cámara.
| Panel (Propiedades > Datos) | Ajustes |
|---|---|
| Superficie | La malla, Volver a fijar las guías (después de editar la malla) y Generar: Hebras u Objetos (esparcir). |
| Distribución | Cantidad o Densidad (por m²), distancia mínima (Poisson disk), semilla, máscara por grupo de vértices o por el rojo de una imagen en las UV, invertir. |
| Hebras | Generar hijos (desactivado: las guías son el pelo), radio en la raíz y en la punta, segmentos en la viewport y en el render, Mostrar en la viewport (la parte dibujada), nivel de detalle, mostrar guías y color. |
| Guías | Crecer guías a lo largo de las normales y Borrar guías. |
| Modificadores de pelo | La pila, en orden: Longitud, Agrupar (clump), Encrespar (frizz), Rizar (curl), Ruido, Trenza y Recortar, cada uno activo en la viewport y en el render. |
| Objetos esparcidos | Los objetos (uno sorteado por punto), escala y escala aleatoria, inclinación aleatoria, alinear a la normal y giro aleatorio. |
| Dinámica | Solver Hebras realistas (GPU), el predeterminado, Hebras (inercia) o Muelle; rigidez, flexión, inercia, fricción entre hebras, volumen, colisión con la superficie y con la escena, caché y horneado (tema Dinámica del pelo). |
- Rendimiento: la tabla de los hijos (raíces, guías y pesos, 64 bytes por hebra) se hace una vez por cambio; en cada fotograma solo la GPU rehace los puntos (1 millón de hebras de 9 puntos en pocos milisegundos), leyendo la superficie ya deformada por el skinning en la GPU. Quieto, no se rehace nada. Usa Mostrar en la viewport y el nivel de detalle en escenas con decenas de millones.
- Material del pelo (panel Hebras): Propio (el material del slot del pelo; sin material: el color del pelo), De la superficie (cada hebra usa el material de la cara donde nace) o Color de la superficie (el material del pelo con el color de la superficie en la raíz). Tema Materiales de pelo.
- .tlend guarda el pelo (guías, ajustes, modificadores, objetos esparcidos y dinámica); la dinámica usa la física de las partículas (campos y colisión) y tiene una interfaz de solvers para la física avanzada que vendrá.
> Las cintas del render son triángulos (2 por segmento): 1 millón de hebras de 6 segmentos ocupan cerca de 1,3 GB.
@see hair-sculpt hair-dynamics hair-shading curves skinning force-fields collision

## Peinar el pelo (Modo Esculpir) {#hair-sculpt}
@tags esculpir grooming peinar borrar anadir densidad gancho snake hook crecer encoger pellizcar inflar suavizar deslizar simetria pincel
{key:TOGGLE_EDIT} (o el selector de modo) en un objeto de pelo entra en su Modo Esculpir: las guías aparecen sobre las hebras y los pinceles de la cabecera actúan donde se ve el pelo, en la superficie posada.
| Pincel | Qué hace |
|---|---|
| Peinar | Arrastra los puntos con el ratón, manteniendo la longitud. |
| Borrar | Quita las guías bajo el pincel. |
| Añadir | Guías nuevas en la superficie bajo el ratón, con la longitud y la forma de las vecinas (Interpolar) o rectas. |
| Densidad | Añade guías sin bajar de la distancia mínima; con Ctrl quita las demasiado cercanas. |
| Gancho | Tira de la punta y el resto la sigue (Snake Hook). |
| Crecer/Encoger | Alarga (Ctrl: acorta) las guías. |
| Pellizcar | Junta las guías en el centro del pincel (Ctrl: separa). |
| Inflar | Levanta las guías en la dirección de la normal (Ctrl: las acuesta). |
| Suavizar | Quita dobleces. |
| Deslizar | Mueve las raíces por la superficie. |
- {key:BRUSH_RADIUS} / {key:BRUSH_STRENGTH}: radio y fuerza con el ratón; el botón de Simetría X repite el pincel del otro lado (el círculo reflejado aparece tenue).
- Cada trazo es un paso de deshacer; mientras un trazo añade o borra guías, las hebras generadas esperan a que termine.
- Menús del encabezado: Seleccionar (Todo, Nada, Invertir, Aleatorio) elige las guías que mueven los pinceles; Curvas tiene Ajustar a la superficie más cercana (sujeta las raíces de nuevo después de cambiar la malla), la lista de pinceles y Borrar guías.
@see hair weight-paint

## Dinámica del pelo {#hair-dynamics}
@tags dinamica fisica pelo cabello simulacion gpu tiempo real horneado cache colision volumen friccion viento inercia rigidez hebras realistas tressfx
Activa el panel Dinámica (Propiedades > Datos del pelo) y reproduce: las guías se simulan en cada fotograma y las hebras generadas siguen las guías simuladas.
| Solver | Cómo es |
|---|---|
| Hebras realistas (GPU) | El predeterminado. En la GPU (con la referencia en la CPU, el mismo código): hebras de puntos con su forma de reposo (fuerte en la raíz), flexión y torsión mantenidas en el marco que viene de la raíz (los rizos conservan su forma), longitud fija, fricción entre hebras y preservación de volumen en una rejilla (las hebras no se amontonan), colisión con la propia superficie mediante un campo de distancia de la malla deformada en cada fotograma y con los objetos con Colisión, los campos de fuerza de la escena y la resistencia del aire. Estable con pasos grandes. |
| Hebras (inercia) | El anterior, en la CPU: inercia, flexión, colisión con la superficie y con la escena. |
| Muelle (simple) | Archivos antiguos: sin inercia. |
- Ajustes: Rigidez (vuelve a la forma de reposo), Rigidez en la punta (la de la punta respecto a la raíz), Flexión, Inercia (1: el pelo se retrasa y se balancea al girar la cabeza; 0: acompaña rígido), Amortiguación, Gravedad, Iteraciones, Subpasos, Estiramiento máx., Fricción entre hebras, Volumen, Resistencia del aire, Colisionar con la superficie (distancia y fricción) y Simular en la GPU.
- Tiempo real: cada fotograma reproducido se guarda en la caché (la barra de la línea de tiempo); volver a un fotograma guardado no simula de nuevo, y saltar hacia adelante simula los fotogramas intermedios. Cuando el siguiente fotograma no está en la caché, la reproducción muestra todos los fotogramas (como Blender) sin saltar.
- **Horneado**: simula el intervalo de la escena desde el primer fotograma y guarda todos (en memoria, o en disco con Hornear en disco: un archivo por fotograma en `<archivo>_hair/<objeto>/`); después el pelo reproduce el horneado y los ajustes quedan bloqueados hasta Liberar bake. También está en Física > Simulaciones de la escena (Hornear todo).
- El panel muestra dónde se ejecutó el último fotograma (GPU o CPU) y cuánto tardó.
@see hair hair-sculpt force-fields collision

## Materiales de pelo y predefinidos {#hair-shading}
@tags pelo cabello hair material shader principled hair chiang huang melanina toon anime estilizado hair info particle info agua gota lluvia chispa predefinido preset color de la superficie
Las hebras renderizadas son cintas con la coordenada a lo largo y a través de la hebra; los nodos de pelo del Editor de shaders ({key:ADD_MENU} > Shader / Entrada) la usan como Cycles usa las curvas.
| Nodo | Qué hace |
|---|---|
| BSDF de cabello Principled | El de Cycles: modelo Chiang (fibra redonda, R/TT/TRT con rugosidad longitudinal y azimutal, recubrimiento, IOR, desplazamiento de las cutículas) o Huang (fibra elíptica con la relación de aspecto, pesos de cada lóbulo, campo cercano o lejano). Parametrización: Coloración directa, Concentración de melanina (con la rojez y el tinte) o Coeficiente de absorción; Color aleatorio y Rugosidad aleatoria por hebra. Coincide con Cycles 5.1 a ~2% (Chiang) y ~1% (Huang). |
| BSDF de cabello | El Hair BSDF antiguo de Cycles (Kajiya-Kay): Reflexión o Transmisión, con rugosidad U/V y desplazamiento. |
| BSDF de cabello toon | Estilizado (solo de Tlender): color de la raíz a la punta, franjas con suavidad, un brillo en anillo desplazado (el "angel ring" del anime) y un segundo, y borde. |
| Información del cabello | Es hebra, Intercepción (0 en la raíz, 1 en la punta), Longitud, Grosor, Normal tangente, Aleatorio, UV de la raíz y Color de la superficie (el color del material de la superficie en la raíz). |
| Información de partícula | Índice, Aleatorio, Edad, Tiempo de vida, Ubicación, Tamaño, Velocidad y Velocidad angular de las partículas Esfera (en el render y en la vista renderizada). |
- **Material del pelo**: Propio, De la superficie o Color de la superficie (panel Hebras del pelo). En la vista cada hebra aparece con el color de su material (Sombreado > Color Material).
- **Predefinidos** (Propiedades > Material > Predefinido... o el menú junto a los slots, y el botón Predefinido... del Editor de shaders): Agua realista, Agua estilizada, Gota de lluvia, Chispa y los cabellos (castaño, rubio, pelirrojo, pelaje animal, anime, pintado). Los predefinidos de partículas Lluvia y Chispas ya usan la gota y la chispa.
- .blend: Principled Hair, Hair BSDF, Hair Info y Particle Info se importan y exportan (4.0 a 5.3); el BSDF de cabello toon es propio de Tlender.
@see hair hair-sculpt particles shader-editor

## Pelaje animado y pelo de Blender {#hair-fur}
@tags pelaje pelo fur personaje animado armature skinning tiempo real renderizado viewport rendimiento millones hebras importar blender curves particulas emisor legado
Un personaje con pelaje (pelo en una malla deformada por una armature) se reproduce en todas las vistas sin pasar las hebras por la CPU:
- **Sólido / Vista previa del material**: las hebras se hacen en la GPU a partir del skinning en la GPU de la superficie; quieto, solo el dibujo.
- **Tiempo real**: el pelo es un objeto dinámico del motor, con nivel de aceleración propio. En cada fotograma en que cambian el cuerpo, las guías o la cámara, la GPU hace las hebras y las cintas orientadas a la cámara y reajusta el nivel: nada se convierte de nuevo (antes, cada fotograma convertía la escena entera). Hasta 2 M de triángulos por pelo: con más hebras, las primeras (una muestra uniforme), más anchas. Con el LOD del pelo activado, lejos de la cámara (más de 3 m) queda solo una parte de las hebras, más anchas. Las cintas reciben y proyectan sombras por los rayos.
- **Renderizado (Ray Tracing, Render X)**: la viewport usa hasta 4 M de triángulos de cintas por pelo (1 M durante la reproducción, cuando cada fotograma monta la escena de nuevo); F12 usa todas las hebras.
- **Dinámica** (el solver de hebras realistas en la GPU) funciona en la reproducción junto con la armature.
### Importar de Blender
Archivo > Importar > Blender (.blend):
- **Objetos Curves** (el pelo nuevo de Blender 3.3+): las curvas guía, sujetas a la superficie (el objeto Surface del Curves), con el radio de la raíz y la punta. Los grupos de nodos de pelo de Blender se vuelven los ajustes del pelo: Interpolate Hair Curves (hijos, densidad, cantidad en la viewport, semilla), Generate Hair Curves (guías crecidas, aproximado), Clump, Frizz, Curl, Noise, Trim y Braid Hair Curves (modificadores de pelo) y Set Hair Curve Profile (radio). Surface Deform y Attach Hair Curves to Surface no hacen falta: el pelo sigue la superficie solo. Otros grupos aparecen en el informe.
- **Sistemas de partículas** (los heredados): Hair se vuelve un objeto de pelo en la malla emisora con cada hebra padre como guía (en el mismo lugar que en Blender), los hijos (Interpolado; Simple queda aproximado), clump, kink (Curl, Braid; los demás aproximados), roughness, radio, pasos de visualización y de render y el material del slot. Emisor se vuelve un sistema de partículas con sus ajustes (cantidad, inicio, fin, vida, velocidades, física, tamaño, masa, arrastre, renderizar como objeto).
- Anexar una escena (importar o pegar) trae sus sistemas de partículas.
@see hair hair-dynamics realtime import-export particles

## Modelado hard surface {#hard-surface}
@tags hard surface bisel inset insertar corte de bucle cuchillo bisecar puente rellenar rejilla disolver rasgar dividir separar extruir spin pinchar triangular subdividir pliegue peso de bisel looptools edge flow ajuste snapping ajustar ultima operacion f9
El espacio de trabajo Hard Surface (arriba, junto a AnimGraph) abre una vista 3D grande en Modo Edición. La barra habitual tiene las herramientas de Blender con manipuladores (Extruir, Insertar, Bisel, Corte de bucle, Cuchillo, Spin, Deslizar, Encoger...; tema Herramientas del Modo Edición, en todos los espacios de trabajo) y a su lado está la columna de extras, también en el Modo Edición de todos: Puente, Relleno en rejilla, Pinchar, Subdividir, Disolución limitada, Pliegue, Peso de bisel, LoopTools y Flujo de aristas. Las mismas herramientas están en Malla > Hard surface, en el menú Arista ({key:EDGE_MENU}) y en el menú contextual.
- En Modo Edición la barra también tiene Unir ({key:MERGE_MENU}), Unir por distancia interactivo, Soldar al objetivo y Auto Merge. En Modo Objeto muestra los booleanos no destructivos (diferencia {key:BOOL_DIFFERENCE}, unión, intersección), el corte dibujado ({key:BOXCUT}), los modificadores más usados (Mirror, Bevel, Solidify, Array, Subdivision Surface, Weighted Normal), Juntar ({key:JOIN}), Fusionar mallas y Añadir curva Bézier.
- **Ajustar última operación** ({key:MESH_REDO_PANEL}): el panel abajo a la izquierda de la vista muestra los ajustes de la última operación (segmentos, ancho, perfil, cortes...); cambiar un valor la rehace al instante. Vale hasta el próximo cambio en la escena.
- Las operaciones trabajan solo en la región de la selección: en una malla de millones de triángulos cuestan lo que cuesta la región (más una reconstrucción de la malla), y el panel guarda solo esa región.
| Herramienta | Atajo | Mientras corre |
|---|---|---|
| Biselar aristas / vértices | {key:MESH_BEVEL} / {key:MESH_BEVEL_VERTS} | Ratón: ancho. Rueda: segmentos. P: perfil. M: tipo de ancho. C: limitar superposición. H: endurecer normales. V: vértices. Shift: lento, Ctrl: pasos. |
| Insertar | {key:MESH_INSET} | Ratón: grosor (Ctrl: profundidad). I: individual. B: borde. O: hacia fuera. E: grosor uniforme. |
| Corte de bucle y deslizar | {key:MESH_LOOPCUT} | Pasa el ratón: el corte aparece en amarillo. Rueda: número de cortes. El clic corta y el ratón desliza el bucle (E uniforme, F invertir); el clic derecho lo deja centrado. |
| Cuchillo | {key:MESH_KNIFE} | Los clics añaden puntos, con ajuste a vértices (verde) y aristas (rojo; Ctrl: el centro, cian). Z: atravesar. C: ángulos de 45°. Hacer clic en el primer punto cierra el corte (un lazo dentro de una cara crea una cara). Enter corta. |
| Deslizar aristas / vértice | {key:GRAB} dos veces | Aristas: se deslizan sobre las caras vecinas. Un vértice: se desliza por la arista más cercana al ratón. |
| Encoger/inflar | {key:MESH_SHRINK_FATTEN} | A lo largo de las normales con grosor uniforme (Alt: no uniforme). |
| Pliegue / Peso de bisel | {key:MESH_CREASE} | El valor por arista (0 a 1) que usan la Subdivisión y el modificador Bisel. |
| Rellenar | {key:MESH_FILL} | Una cara sobre el bucle seleccionado (o una arista entre dos vértices). |
| Conectar camino de vértices | {key:MESH_CONNECT} | Corta las caras entre los vértices seleccionados. |
| Rasgar | {key:MESH_RIP} | Separa las caras del lado del ratón y las mueve. |
| Dividir / Separar | {key:MESH_SPLIT} / {key:MESH_SEPARATE} | Dividir: las caras reciben vértices propios. Separar: selección, por material o por partes sueltas. |
| Menús Vértice, Cara, Extruir | {key:MESH_VERTEX_MENU}, {key:MESH_FACE_MENU}, {key:MESH_EXTRUDE_MENU} | Extruir a lo largo de las normales y caras individuales, Pinchar, Triangular, Rejilla... |
- También: Puentear bucles de aristas (dos bucles, o dos caras opuestas: se vuelven un túnel), Relleno en rejilla, Disolver vértices/aristas/caras/limitado ({key:MESH_DISSOLVE} según el modo de selección), Triangular ({key:MESH_TRIANGULATE}), Triángulos a quads ({key:MESH_TRIS_TO_QUADS}), Subdividir, Spin (en el cursor 3D, eje de la vista), Pinchar, Duplicar ({key:EDIT_DUPLICATE}), Bisecar. Malla > Normales ({key:MESH_NORMALS_MENU}): Invertir (las caras seleccionadas pasan al otro lado), Recalcular hacia fuera ({key:MESH_NORMALS}) y hacia dentro ({key:MESH_NORMALS_INSIDE}): cada parte conectada de la selección queda con las caras en el mismo sentido, hacia fuera o hacia dentro de su volumen.
- LoopTools y Set Edge Flow (los complementos favoritos del modelado hard surface): Círculo, Relajar, Espaciar, Aplanar y Flujo de aristas; Conectar anillo (el Swift Loop de 3ds Max / Maya) corta un bucle por las aristas seleccionadas de un anillo.
- Selección: {key:MESH_SELECT_SIMILAR} (similares por normal, área, material, longitud, pliegue...), {key:MESH_SELECT_MORE} / {key:MESH_SELECT_LESS}, {key:SELECT_LINKED} y {key:SELECT_LINKED_PICK} (se detienen en las costuras), aristas vivas, caras planas conectadas, deseleccionar alternos.
- **Ajuste (snapping)** ({key:SNAP_TOGGLE}, el imán arriba de la vista): al mover (G), la selección se ajusta al vértice, arista, centro de arista, cara o perpendicular bajo el ratón (Incremento: los pasos de Ctrl); el punto que se ajusta puede ser el más cercano, el centro, la mediana o el activo; Alinear rotación al objetivo gira los objetos por la normal de la cara. Ctrl durante la transformación invierte el ajuste. Los ajustes se guardan en el archivo.
> Atajos como en Blender; Alt+S en Modo Edición es Encoger/inflar (limpiar escala sigue en los Modos Objeto y Pose).
@keymap MESH
@see weighted-normal edit-mode smooth-shading

## Modificadores {#modifiers}
@tags modificadores pila modifier stack mirror espejo bevel bisel solidify array subdivision weld triangulate screw displace aplicar no destructivo
Cada objeto tiene una pila de modificadores, como en Blender: la malla guardada no cambia, y cada modificador actúa sobre el resultado del anterior, de arriba abajo. La pila está en Propiedades > Modificadores.
| Modificador | Qué hace |
|---|---|
| Mirror | Refleja en X/Y/Z (por el objeto o por otro objeto), con corte (bisect), fusión en la unión, recorte y grupos .L/.R intercambiados. |
| Bevel | Bisela aristas (todas, por ángulo o por el peso del bisel), con segmentos, perfil, límite de superposición y Harden Normals. |
| Boolean | Diferencia, unión o intersección con otro objeto; solvers Exacto y Rápido. Smart Bevel (como el de Maya y el de 3ds Max 2027): un Ancho del bisel mayor que 0 bisela justo después del corte las aristas donde el corte se encuentra con el objeto, con Segmentos, Perfil y Endurecer normales; antes, las aristas muy cortas de la costura (menos de medio ancho) se juntan, para que el bisel no haga caras sin área. |
| Solidify | Da grosor, con borde, solo el borde, desplazamiento y normales de calidad. |
| Array | Copias por desplazamiento relativo, constante o de un objeto; cantidad o longitud; fusión y tapas. |
| Subdivision Surface | Catmull-Clark como el OpenSubdiv de Blender (niveles de la vista y del render, pliegues, superficie límite) o Simple. |
| Weld | Fusiona vértices cercanos (todos o solo los conectados). |
| Triangulate | Quads y n-gons en triángulos (métodos de Blender, mínimo de vértices). |
| Screw | Gira el perfil alrededor de un eje, con paso, iteraciones y fusión. |
| Displace | Desplaza por la normal o por X/Y/Z, con fuerza, nivel medio y grupo de vértices. |
| Mask | Muestra solo los vértices de un grupo (o de los grupos de los huesos seleccionados de una armature), con umbral e invertir. |
| Surface Deform | La malla sigue la superficie de otro objeto (ropa sobre el cuerpo): Vincular guarda el lugar de cada vértice en las caras más cercanas del objetivo en reposo; Atenuación, Fuerza y grupo de vértices. |
| Mesh Deform | Una jaula cerrada deforma la malla de dentro: Vincular guarda los pesos de cada vértice en los vértices de la jaula (coordenadas de valor medio). |
| Decimate | Reduce las caras manteniendo la forma. Colapso: Proporción (0,5 deja la mitad de los triángulos; Triangular deja todo en triángulos); Deshacer subdivisión: cada dos Iteraciones deshacen un nivel; Planar: une caras y aristas por debajo del Límite de ángulo. El panel muestra el número de caras. |
| Remesh | Rehace la malla en quads sobre el volumen. Vóxel (Tamaño del vóxel), Bloques y Suave (Profundidad del octree y Escala; Quitar partes sueltas con Umbral); Sombreado suave. Los UV y los grupos no pasan: es una superficie nueva. |
| Shrinkwrap | Lleva los vértices al Objetivo: Punto más cercano de la superficie, Proyectar (por la normal o por los ejes marcados, Positivo/Negativo, Límite, Descartar caras) o Vértice más cercano. Desplazamiento con el Modo de ajuste (En la superficie, Dentro, Fuera, Fuera de la superficie, Sobre la superficie) y grupo de vértices. |
| Lattice | Deforma la malla con la jaula de un objeto Lattice ({key:ADD_MENU} > Lattice, o "Crear un lattice alrededor del objeto" en el panel). Los puntos de la jaula se mueven en el Modo Edición del objeto Lattice; Resolución U/V/W e Interpolación (Lineal, Cardinal, B-Spline) están en el panel, con Fuerza y grupo de vértices. |
| Nonlinear | Seis deformaciones a lo largo de un eje en un solo modificador (Modo): Curvar (Curvatura es el ángulo entre los dos límites; el eje se vuelve un arco de la misma longitud), Torcer (Ángulo inicial y final), Abocinar (Apertura inicial y final de la sección, más Curva para una barriga o una cintura), Aplastar y estirar (un Factor positivo estira y afina, uno negativo aplasta y engorda manteniendo el volumen del medio; Expansión y Posición de la expansión máxima), Senoide y Onda (Amplitud, Longitud de onda, Fase, Atenuación; la Onda es circular y usa Radio mínimo y máximo). Límite inferior y superior dicen dónde actúa a lo largo del eje; fuera de ellos la malla sigue rígida. Asa: un objeto (un Empty, por ejemplo) cuyos ejes y origen usa el deformador; mover, girar o escalar el asa cambia la deformación. Envoltura y un grupo de vértices dosifican el efecto. Con los ajustes por defecto nada se mueve. |
| Cluster | Los vértices de un grupo siguen un asa (otro objeto) según el peso de cada uno: mueva, gire o escale el asa y van con ella. "Crear asa" pone un Empty en el medio de los vértices del grupo, ya vinculado; elegir un objeto en el campo Asa lo vincula como está. "Vincular de nuevo como está" hace de la posición actual del asa el reposo (la malla vuelve a la forma de entrada). Envoltura dosifica el efecto. |
| Soft Mod | El asa tira de la malla alrededor del Centro de la atenuación, con la fuerza cayendo hasta el Radio de la atenuación según la Curva de la atenuación (Suave, Lineal, Esfera, Raíz, Agudo, Constante), sin necesitar grupo de vértices: bueno para ajustes de silueta. El centro nace en el origen del asa. Envoltura y un grupo de vértices dosifican el efecto. |
| Delta Mush | Suaviza lo que hicieron los modificadores de arriba (un Armature con pesos duros, por ejemplo) y devuelve encima el detalle de la malla en reposo: los pliegues y las torsiones salen limpios sin que la malla pierda la forma. Iteraciones de suavizado y Paso del suavizado dicen cuánto suaviza; Detalle devuelto 1 trae todo el detalle (0 deja la malla solo suavizada); Fijar los vértices de borde sujeta los bordes abiertos. Póngalo después del Armature; necesita los mismos vértices de la malla del objeto (nada que cree vértices antes de él). Una malla sin deformación, o solo movida rígida, sale como entró. |
| Wire | Una curva tira de la malla cerca de ella (cejas, labios, pliegues de ropa). Curva: el objeto de curva que usted edita o anima; Curva base: otra curva con las mismas splines y puntos, que guarda la forma en reposo ("Crear curva base" copia la curva y oculta la copia). Cada vértice a menos de la Distancia de atenuación de la curva base acompaña al punto más cercano de la curva: se mueve con él, gira con la dirección de la curva (Rotación) y puede alejarse o acercarse (Escala); la fuerza cae según la Curva de la atenuación. Envoltura y un grupo de vértices dosifican el efecto. |
| Proximity Wrap | La malla sigue la superficie de otra malla (la Malla conductora) por proximidad, sin pintar pesos y sin datos de vínculo: ropa y accesorios sobre el cuerpo. Elegir la conductora la vincula como está; "Vincular de nuevo como está" rehace el reposo. Modo: Mantener la distancia (cada vértice guarda la distancia y el lado de la superficie), Apoyar (va a la superficie) y Rígido por pieza (cada parte conectada de la malla se mueve entera, sin deformarse: botones, placas). Distancia de atenuación limita el alcance (0: toda la malla sigue); Iteraciones de suavizado alisan el movimiento. La conductora debe mantener los vértices de su propia malla (Armature, shape keys y deformadores sirven; un Subdivision en ella, no). |
| Tension | Graba, como atributos de vértice, cuánto se encoge o se estira la malla respecto al reposo (la idea del dgaTension de Maya): "tension" (encogido positivo, estirado negativo), "tension_squash" y "tension_stretch" (0 a 1), para arrugas y desgaste con el node Atributo en el material. Fuerza, Suavizar y grupo de vértices. Úselo después de los deformadores (Armature, Nonlinear...): la malla tiene que llegar con los vértices del objeto. Está en Editar. |
- Añadir modificador abre el menú agrupado de Blender. Cada panel tiene los botones Modo Edición, Vista y Render, el menú (Aplicar, Duplicar, Copiar a los seleccionados, Mover al principio/final) y la X. Armature, Mesh Sequence Cache y Weighted Normal también están en la pila.
- Con el ratón sobre un panel: {key:MOD_APPLY} aplica, {key:PROPS_CON_DUPLICATE} duplica, {key:MOD_DELETE} elimina, {key:MOD_COPY} copia y {key:MOD_PASTE} pega (también en otro objeto).
- Desactivado en el render: F12 usa los niveles de render de la Subdivisión e ignora lo que está desactivado allí.
- Los pliegues y pesos del bisel están en las aristas: {key:EDGE_MENU} > Pliegue / Peso del bisel en Modo Edición.
- Rápido en mallas grandes: cada etapa de la pila guarda su resultado; cambiar el 3.er modificador no rehace el 1.º y el 2.º, y mover el objeto (o la cámara) no evalúa nada. Solo se rehace lo que lee un objeto movido (Boolean, Mirror y Array por objeto).
- Exportar FBX, glTF, USD, Alembic, OBJ, PLY y STL: "Aplicar modificadores" (activado, como en Blender) graba la malla evaluada. El .blend guarda la pila entera, e importar un .blend de Blender trae los mismos modificadores con sus ajustes.
> Duplicar un objeto lleva su pila; un cortador de Boolean duplicado con el objetivo sigue cortando la copia.
- Arrastre el asa de puntos a la derecha de la cabecera para cambiar el orden del modificador en la pila.
- En la jaula (el primer botón de la cabecera, en los modificadores que conservan los vértices de la entrada: Subdivision, Mirror, Array, Solidify, Displace, Triangulate, Armature, Shrinkwrap, Lattice, Nonlinear, Cluster, Soft Mod, Delta Mush, Wire, Proximity Wrap): en el Modo Edición los vértices, aristas y caras se muestran y se seleccionan sobre el resultado del modificador, como en Blender. Activa también el Modo Edición; un modificador anterior que no conserva los vértices (Bevel, Boolean) desactiva la jaula.
- Los campos numéricos tienen las flechas < > de Blender en los extremos (con el ratón encima): un clic suma o quita un paso (enteros de 1 en 1).
- Solo en la selección (como la selección de subobjeto que sube por la pila en 3ds Max): los deformadores de la pila (Displace, Shrinkwrap, Lattice, Surface/Mesh Deform y los de estudio) y el Bevel pueden actuar solo en un grupo de vértices, elegido al final del panel; cada vértice se desplaza según su peso en el grupo (el Bevel bisela solo las aristas con los dos extremos en el grupo) y <-> lo invierte. "Usar la selección del Modo Edición" guarda los vértices seleccionados en el grupo del modificador (creado con el nombre del modificador y " Sel"). El Armature y la Subdivisión no tienen esta opción.
- Modificador instanciado (3ds Max): en el menú del panel, "Copiar como instancia a los seleccionados" pone el mismo modificador en las otras mallas seleccionadas con los ajustes compartidos: cambiar uno cambia todos (el nombre, los botones de Modo Edición/Viewport/Render y la selección quedan de cada objeto). "Hacer único" saca uno de la instancia. Duplicar, Copiar y Copiar a los seleccionados hacen copias independientes; las simulaciones (Tela, Cuerpo blando, Cuerda...) y los modificadores con vínculo por objeto (Cluster, Soft Mod, Proximity Wrap) no se instancian. La selección y las instancias se guardan en el .tlend.
@see booleans weighted-normal smooth-shading

## Booleanos y corte dibujado {#booleans}
@tags booleano boolean bool tool boxcutter corte dibujado diferencia union interseccion rebanar slice incrustar inset cortador hard surface
Objeto > Booleano reúne el Bool Tool y un corte dibujado como el de BoxCutter. El objeto activo es el objetivo y los otros seleccionados son los cortadores.
| Comando | Atajo | Qué hace |
|---|---|---|
| Diferencia / Unión / Intersección / Rebanar (pincel) | {key:BOOL_DIFFERENCE}, {key:BOOL_UNION}, {key:BOOL_INTERSECT}, {key:BOOL_SLICE} | Pone un modificador Boolean en el objetivo; los cortadores quedan en alambre y fuera del render, editables. |
| Diferencia / Unión / Intersección / Rebanar (automático) | {key:BOOL_AUTO_DIFFERENCE}, {key:BOOL_AUTO_UNION}, {key:BOOL_AUTO_INTERSECT}, {key:BOOL_AUTO_SLICE} | Corta y aplica en el acto; los cortadores se eliminan. |
| Corte dibujado | {key:BOXCUT} | Dibuja el corte en la superficie. |
- Corte dibujado: clic en la superficie (el plano del corte), arrastre el rectángulo o el círculo (en el polígono, un clic por punto y Enter), luego mueva el ratón para la profundidad y haga clic. Tab cambia el modo (Diferencia, Unión, Rebanar, Incrustar), 1/2/3 la forma, Ctrl ajusta, clic derecho cancela.
- El cortador se vuelve un objeto hijo del objetivo: muévalo, gírelo o edítelo y el corte lo sigue. Mientras se ajusta la profundidad el corte usa el solver Rápido y, al soltar, el Exacto.
- Rebanar duplica el objetivo con una Intersección (la rebanada queda como objeto propio); Incrustar da grosor al cortador (Solidify).
- El solver Exacto usa aritmética exacta en las intersecciones y solo pasa por el corte las caras cerca del cortador: en una malla de 1 millón de triángulos con un cortador pequeño, ~0,1 s.
@see modifiers

## Emparentar {#parenting}
@tags padre hijo ctrl p alt p jerarquia
Selecciona los hijos y por último el padre (el activo) y pulsa {key:PARENT_SET}:
- Objeto: el hijo sigue al padre, manteniendo su posición actual.
- Objeto (mantener transformación) y Objeto (sin inversa).
- Hueso: el hijo sigue al hueso activo de la armature.
- Deformar con armature: con grupos vacíos, influencias de envolvente o influencias automáticas (ver Skinning).
{key:PARENT_CLEAR} quita el padre (o mantiene la transformación, o solo quita la inversa). También se puede emparentar arrastrando en el Outliner. Los ciclos se rechazan.
@see skinning outliner

## Luces {#lights}
@tags luz puntual sol foco area potencia vatios sombra
Las luces siguen las convenciones de Cycles, así la misma escena tiene el mismo brillo:
- Puntual y Foco: potencia en W; el radio suaviza las sombras. El foco tiene ángulo y suavizado del cono.
- Sol: intensidad en W/m²; solo importa la dirección, y el ángulo suaviza las sombras.
- Área: cuadrado, rectángulo, disco o elipse, emitiendo solo por delante (-Z local).
Las mallas con material emisivo también iluminan la escena. Las luces no son visibles para los rayos de cámara, como en Blender.
@see render-engines shader-editor

## Fusionar vértices y mallas {#merge}
@tags fusionar unir soldar objetivo eliminar duplicados distancia centro cursor colapsar primero último auto merge join ctrl j costura bordes
En el Modo Edición, {key:MERGE_MENU} abre el menú Fusionar (también en Malla > Fusionar y en el menú contextual):
| Opción | Qué hace |
|---|---|
| En el centro | Los vértices seleccionados pasan a ser uno, en su promedio. |
| En el cursor | Uno, en el cursor 3D. |
| Colapsar | Cada isla de aristas seleccionadas pasa a ser un vértice en su centro. |
| En el primero / En el último | Uno, donde está el primer (o el último) vértice pulsado. Necesita vértices seleccionados con clics (el historial de selección). |
| Por distancia | Une los vértices seleccionados más cercanos que la distancia (el Merge by Distance de Blender: los mismos supervivientes, en el centro de cada grupo). |
| Por distancia (interactivo) | Lo mismo como herramienta ({key:MERGE_DISTANCE}): mover el ratón a la derecha aumenta la distancia (Shift: fino; rueda: escala; Ctrl: 1-2-5), cada vértice que se unirá aparece ligado a su destino y la cabecera muestra "N vértices → M". U alterna No seleccionados, C alterna Al centro; clic o Intro confirma, Esc cancela. |
| Soldar al objetivo | Arrastre un vértice sobre otro (en modo arista, una arista sobre otra) y suelte: se une en el objetivo, que se queda donde está ({key:TARGET_WELD}). Sigue activa hasta Esc o clic derecho; la navegación funciona mientras tanto. |
Las caras que quedan con menos de 3 esquinas, o que pasan a ser copia de otra, desaparecen, como en Blender; las aristas sin cara quedan como aristas sueltas. Tras cada operación, el panel de la esquina inferior izquierda de la vista (Ajustar última operación) cambia el tipo y las opciones y la rehace:
- UVs: Mantener (cada esquina la suya, el valor de Blender), Media (la opción UVs de Blender) o Corregir (cada esquina lee el mapa UV de su cara en el lugar nuevo: las costuras siguen).
- Promediar pesos (los grupos de vértices quedan con la media; Blender mantiene los del superviviente), Aristas marcadas (una costura entre caras sombreadas por separado queda marcada), Marcar costuras (las aristas soldadas pasan a ser costuras), No seleccionados (unir también en los no seleccionados).
Auto fusionar: el botón de la esquina superior derecha de la cabecera del Modo Edición (y Fusionar > Auto Merge). Tras mover, girar o escalar, los vértices seleccionados se unen a los que queden cerca (la distancia está en el menú del botón). Con Dividir aristas y caras, un vértice que cae sobre una arista la divide y una arista que cruza una cara la corta. Se guarda con la escena.
En el Modo Objeto, {key:JOIN} (Unir) une las mallas seleccionadas en la activa, como en Blender: los vértices en el espacio de la activa, materiales añadidos a sus ranuras (un objeto sin materiales trae una ranura vacía), mapas UV y grupos por nombre, los hijos pasan a la activa. En el panel, Soldar bordes suelda los bordes abiertos que se tocan. Fusionar mallas ({key:MERGE_MESHES}) hace lo mismo con vista previa: las costuras que se soldarán aparecen ligadas; B alterna Solo bordes, N limita por el ángulo de la normal (no suelda superficies de espaldas), S marca costuras, C suelda en el medio.
> Todo funciona en paralelo: fusionar por distancia una malla de 1 millón de vértices tarda cerca de 0,2 s, y la vista previa de la herramienta interactiva se actualiza en cada fotograma.
@see edit-mode smooth-shading

## Retopología {#retopology}
@tags retopo retopologia quad draw poly build polypen polystrips tiras contornos trazos strokes parches patches ajustar relajar guias objetivo high poly low poly superposicion proyectar superficie espejo simetria retopoflow topogun 3d coat
El espacio de trabajo Retopology (arriba, después de Hard Surface) rehace la malla de un modelo denso (una escultura, un escaneo) con quads limpios. Seleccione el modelo y abra el espacio: se vuelve el **objetivo**. **Nueva malla de retopo** (en el panel Retopología, a la derecha de la vista) crea un objeto vacío sobre el objetivo, ya en Modo Edición, con la herramienta Dibujar activa. Todo lo que cree o mueva cae en la superficie del objetivo (o de cualquier objeto visible, con Dibujar en todos los objetos visibles).
- **Superposición de retopología**: la malla editada se ve sobre el objetivo, con caras translúcidas (Opacidad) y adelantada hacia la cámara (Desplazamiento), como la superposición Retopology de Blender.
- **Proyectar en la superficie**: mover con {key:GRAB}, {key:ROTATE} o {key:SCALE} mantiene los vértices sobre el objetivo (el Face Project de Blender). **Espejo X** mantiene los vértices cerca de X = 0 sobre el plano y pone un modificador Mirror con recorte en la malla.
| Herramienta | Cómo usarla |
|---|---|
| Dibujar quads | Clic en la superficie: un punto, unido al anterior. Cerca de un borde: la vista previa cian muestra el quad que el clic extiende hasta el ratón (las esquinas se sueldan a vértices cercanos). Mayús+clic: el quad (o triángulo) de los puntos alrededor. Ctrl+clic en una arista: inserta un bucle. Ctrl+Mayús+clic: borra el vértice o la cara. Arrastre un vértice: se mueve en la superficie y se suelda si cae sobre otro. Mayús+arrastrar: relaja. |
| Tiras (PolyStrips) | Arrastre: una tira de quads sigue el trazo, del ancho del círculo; las puntas se sueldan a una tira existente. |
| Contornos | Arrastre a través de una parte cilíndrica (brazo, pierna, dedo): un anillo a su alrededor. Con un anillo seleccionado, el siguiente se une a él con quads. Ctrl+rueda: vértices del anillo. |
| Trazos (Strokes) | Sin nada seleccionado el trazo se vuelve una cadena de vértices; con una cadena o borde seleccionado, hace la rejilla de quads hasta el nuevo trazo (el borde nuevo queda seleccionado para el siguiente). |
| Ajustar / Relajar | Pinceles: arrastran o espacian por igual los vértices bajo el círculo, siempre en la superficie. |
| Parche (Patches) | Cierra el bucle de borde seleccionado con quads: rejilla cuando los 4 lados opuestos son iguales; si no, anillos y una escalera (un triángulo si la cantidad es impar). |
| Proyectar / Relajar la selección | Llevan la selección (o todo) a la superficie, o la relajan sobre ella. |
- Los tamaños (radio del pincel, ancho de la tira, espaciado del trazo, soldadura) son en píxeles de pantalla: el tamaño en el mundo sigue el zoom. Esc sale de la herramienta (vuelven las herramientas comunes del Modo Edición).
> Inspirado en las herramientas preferidas de quienes hacen retopo: Poly Build y la superposición Retopology de Blender, RetopoFlow (Contours, PolyStrips, Strokes, Patches, PolyPen, Tweak, Relax), Quad Draw de Maya (Auto-weld, Mayús para rellenar, Ctrl para bucles), TopoGun y 3D-Coat.
@see auto-retopology hard-surface edit-mode merge

## Retopología automática {#auto-retopology}
@tags retopologia automatica remesh quadriflow instant meshes zremesher quad remesher quads guias densidad adaptativa aristas vivas simetria materiales seams
**Retopologizar** (en el panel Retopología o en la barra del espacio) hace una malla nueva solo de quads sobre el objetivo, en segundo plano: el aviso en la esquina muestra el progreso y puede cancelar. El resultado se vuelve el objeto "<objetivo>_auto" y el panel muestra el informe: caras, porcentaje de quads, vértices irregulares (valencia distinta de 4), desvío de los ángulos rectos y distancia al objetivo.
- **Caras objetivo**: cuántas caras debe tener el resultado (una segunda pasada corrige si se desvía más del 10%).
- **Densidad adaptativa**: 0 deja los quads del mismo tamaño; más hace quads menores donde la superficie se curva.
- **Solo quads**: desactivado, quedan algunos triángulos y pentágonos (quad dominante), con menos vértices irregulares.
- **Detectar aristas vivas** (y el Ángulo), **Mantener los bordes**, **Respetar seams** y **Respetar materiales**: esas líneas se vuelven bucles de aristas del resultado (las esquinas quedan fijas).
- **Simetría** X, Y y Z: el resultado sale reflejado en el eje del objeto.
- **Seguir la curvatura**: el flujo de aristas sigue las direcciones de curvatura (alrededor de brazos y cilindros).
- **Guías**: con la herramienta Guías, dibuje curvas sobre el objetivo; el flujo de aristas las sigue (como las de ZRemesher). Fuerza de las guías regula cuánto. Deshacer guía y Limpiar están en el panel; las guías se guardan en el archivo.
- **Suavizado**: pasadas de relajación del resultado sobre la superficie.
> El método es el de Instant Meshes / QuadriFlow: campos de direcciones y de posiciones suavizados en una jerarquía, la rejilla de quads sacada de ellos, pares de triángulos y pentágonos deshechos, una división Catmull-Clark para quedar solo con quads y la relajación final. Usa todos los núcleos: una escultura de 1 millón de triángulos tarda pocos segundos.
@see retopology
# Escultura {#sculpt}
Esculpe mallas como arcilla digital: los pinceles de Blender 5.x, máscaras, face sets, remallado por vóxeles (el DynaMesh de ZBrush), topología dinámica y niveles de multires, rápidos en mallas de millones de triángulos.

## Modo Escultura y la pestaña Sculpting {#sculpt-mode}
@tags sculpt escultura esculpir zbrush modo pestana pincel lapiz presion tableta
Con una malla activa, elige Modo Escultura en el selector de modo de la cabecera, en Objeto > Modo Escultura o en la rueda de modos de {key:MODE_POSE_TOGGLE}. La pestaña Sculpting entra en el modo sola.
- Arrastra con el botón izquierdo para esculpir. Ctrl invierte el pincel (hunde en vez de levantar) y Shift suaviza con el tamaño del pincel actual.
- {key:SCULPT_RADIUS} cambia el radio y {key:SCULPT_STRENGTH} la fuerza: mueve el ratón y haz clic (el botón derecho cancela).
- La navegación sigue igual: el botón central orbita, Shift desplaza, la rueda hace zoom.
- Con un lápiz (Windows Ink) la presión cambia el radio y la fuerza; actívala o desactívala con los botones junto al radio y la fuerza.
- La barra de herramientas de la izquierda tiene todos los pinceles, los gestos y el filtro de malla. El panel lateral ({key:SIDEBAR}) muestra los ajustes del pincel, la simetría, el remallado y el multires.
- Simetría X/Y/Z en la cabecera (X activada por defecto, como en Blender) y simetría radial en el panel.
- Cada trazo es un paso de deshacer, que guarda solo las partes de la malla que cambiaron.
@keymap SCULPT
@see sculpt-brushes sculpt-mask sculpt-remesh

## Pinceles {#sculpt-brushes}
@tags pincel dibujar arcilla tiras capa inflar pliegue suavizar aplanar raspar pellizcar agarrar serpiente pulgar pose girar tela borde
| Pincel | Qué hace |
|---|---|
| Dibujar / Dibujar nítido | Levanta (o hunde) la superficie; el nítido hace cortes y pliegues finos. |
| Arcilla / Tiras de arcilla / Pulgar de arcilla | Añade arcilla en capas planas; las tiras son el pincel más usado para dar volumen (punta cuadrada, como en Blender 5.x: Sumar levanta, Ctrl o Restar cava). |
| Capa | Una capa de altura fija que no la supera en el mismo trazo. |
| Inflar / Burbuja | Infla a lo largo de las normales; la burbuja hace formas esféricas. |
| Pliegue | Hunde y pellizca a la vez: pliegues de piel y ropa. |
| Suavizar | Suaviza (también con Shift en cualquier pincel). |
| Aplanar / Rellenar / Raspar / Raspar en planos | Llevan la superficie al plano medio, rellenan los valles, raspan los picos o cortan aristas duras. |
| Pellizcar | Atrae los vértices al centro: aristas vivas. |
| Agarrar / Deformación elástica / Gancho de serpiente / Pulgar / Empujar / Girar | Mueven partes de la malla: agarrar arrastra, el elástico conserva el volumen, el gancho tira de cuernos y tentáculos. |
| Pose | Posa la parte de la malla desde el punto pulsado, como un hueso. |
| Deslizar / relajar, Mover topológico | Deslizan vértices sobre la superficie o arrastran solo la parte conectada. |
| Borde | Deforma los bordes abiertos de la malla. |
| Tela | Simula tela bajo el pincel: pliegues y arrastres. |
| Simplificar | Une triángulos con la topología dinámica. |
| Máscara / Dibujar face sets | Pintan la máscara o un face set nuevo. |
| Borrar / Esparcir desplazamiento | Trabajan en el detalle de los niveles de multires. |
Atajos de los más usados: {key:SCULPT_DRAW} Dibujar, {key:SCULPT_CLAY_STRIPS} Tiras de arcilla, {key:SCULPT_GRAB} Agarrar, {key:SCULPT_SMOOTH} Suavizar, {key:SCULPT_MASK} Máscara.
@see sculpt-stroke sculpt-mode

## Trazo, caída y textura {#sculpt-stroke}
@tags trazo espaciado estabilizar aerografo anclado linea caida curva textura alfa mascara automatica
En el panel lateral:
- Trazo: Espaciado (una pincelada cada porcentaje del diámetro), Puntos, Arrastrar punto, Aerógrafo, Anclado (el radio sigue la distancia al primer punto) y Línea. Estabilizar el trazo deja la pincelada detrás del ratón, para líneas limpias.
- Caída: las curvas de Blender (Suave, Esfera, Aguda, Constante...) o una Personalizada, con puntos arrastrables; Dureza empieza la caída más lejos del centro.
- Textura (alfa): una imagen PNG/JPEG o un ruido, anillos o puntos, mapeados en el plano de la vista, del área, repetidos o aleatorios.
- Máscara automática: solo la parte conectada, el face set del inicio, lejos de los bordes, por cavidad o por la normal.
- Radio en la escena: el radio en metros en vez de píxeles (no cambia con el zoom).
@see sculpt-brushes

## Máscara, face sets y visibilidad {#sculpt-mask}
@tags mascara face set polygroup ocultar aislar expandir grupo
La máscara protege lo que no debe cambiar (se ve oscura) y los face sets son grupos de caras de colores, como los polygroups de ZBrush.
- {key:SCULPT_MASK_MENU} abre el menú Máscara: invertir ({key:SCULPT_MASK_INVERT}), borrar ({key:SCULPT_MASK_CLEAR}), suavizar, afilar, ampliar, reducir, contraste, por cavidad y por face set.
- {key:SCULPT_FSET_MENU} abre el menú Face sets: desde la máscara ({key:SCULPT_FSET_FROM_MASK}), desde lo visible, desde la selección del Modo Edición, por partes sueltas, normales, materiales, costuras o aristas vivas.
- {key:SCULPT_HIDE_FSET} oculta el face set bajo el ratón, {key:SCULPT_ISOLATE_FSET} lo aísla y {key:SCULPT_SHOW_ALL} muestra todo.
- {key:SCULPT_MASK_EXPAND} y {key:SCULPT_FSET_EXPAND}: la máscara o el face set crecen por la superficie desde el ratón; mueve el ratón, F cambia la caída, Ctrl invierte, clic confirma.
- La opacidad de la máscara y de los face sets está en Superposiciones, en el panel.
@see sculpt-tools

## Gestos y filtros {#sculpt-tools}
@tags caja lazo box lasso trim recorte linea proyectar filtro malla inflar suavizar escalar esfera aleatorio
Las herramientas de abajo de la barra trabajan con formas dibujadas en la pantalla:
- Máscara, Ocultar y Face set con caja o con lazo ({key:SCULPT_BOX_MASK} es la máscara de caja). Ctrl al soltar deshace el efecto (desenmascara, muestra).
- Recorte de caja o de lazo: un prisma de la forma se quita de la malla (o se suma) con el booleano exacto.
- Proyección de línea: un lado de la línea se aplana hasta ella.
- Filtro de malla: arrastra hacia los lados para aplicar el filtro a toda la malla (inflar, suavizar, escalar, esfera, aleatorio, relajar, nitidez, realzar detalles...). La máscara protege.
@see sculpt-mask sculpt-remesh

## Remallado y topología dinámica {#sculpt-remesh}
@tags remesh remallado voxel dynamesh dyntopo topologia dinamica detalle triangulos
- Remallado por vóxeles ({key:SCULPT_REMESH}): rehace la malla con quads uniformes del tamaño del vóxel, manteniendo el volumen, la máscara y los face sets. {key:SCULPT_VOXEL_SIZE} ajusta el tamaño con el ratón sobre una rejilla en la superficie. Es el DynaMesh de ZBrush: después de estirar mucho la malla, un remallado reparte los polígonos de nuevo.
- Topología dinámica ({key:SCULPT_DYNTOPO}): el pincel divide las aristas largas y une las cortas mientras esculpe, así el detalle aparece donde pintas. El detalle es relativo a la pantalla (píxeles), constante (en metros) o por el tamaño del pincel; {key:SCULPT_DETAIL_SIZE} lo ajusta con el ratón. Rellenar detalle lleva toda la malla al detalle constante.
- La topología dinámica triangula la malla y no funciona con shape keys ni multires.
@see sculpt-multires

## Multires {#sculpt-multires}
@tags multires subdivision niveles zbrush subdiv reconstruir detalle
Los niveles de subdivisión de ZBrush y el modificador Multiresolution de Blender: cada nivel guarda su detalle.
- Subdividir añade un nivel Catmull-Clark (o Simple, o Lineal) sobre el más alto.
- {key:SCULPT_MULTIRES_DOWN} baja de nivel para cambiar la forma grande; {key:SCULPT_MULTIRES_UP} sube de nuevo con el detalle guardado.
- Reconstruir subdivisiones encuentra los niveles inferiores de una malla que ya vino subdividida.
- Aplicar a la base, Borrar arriba, Borrar abajo y Aplicar el nivel actual están en el panel Multires.
@see sculpt-remesh

## Capas de escultura {#sculpt-layers}
@tags capas layers escultura sculpt zbrush 3d layers peso grabar rec unir
Como las 3D Layers de ZBrush: cada capa guarda lo que se esculpió en ella, y su peso dice cuánto de eso se ve.
- Panel Capas de escultura (barra lateral del Modo Sculpt): Nueva capa crea una capa y ya graba en ella; los trazos siguientes van a ella.
- En cada fila: la casilla enciende o apaga la capa (apagada, la forma vuelve a ser la de antes de ella), REC elige la capa que graba (clic de nuevo para esculpir la malla por debajo de las capas) y el control cambia el peso de 0 a 1 (escribiendo, de -10 a 10).
- Unir a la malla deja la forma de la capa en la malla y saca la capa de la lista; Borrar saca la capa y su forma.
- Deshacer devuelve los pesos y la forma juntos. Las capas van en el .tlend; cambiar la cantidad de vértices (topología dinámica, remesh) las descarta.
@see sculpt-multires

## Polypaint y conjuntos de selección {#sculpt-polypaint}
@tags polypaint pintar color vertice sculpt zbrush conjunto seleccion selection sets visibles mascara
Como el Polypaint y los conjuntos de selección de ZBrush.
- El pincel Pintar (Polypaint), en la barra de pinceles del Modo Sculpt, pinta el color por vértice sobre la escultura con el Color del panel del pincel, con el radio, la fuerza y la caída de los otros pinceles; Ctrl vuelve al blanco. Pinta el atributo de color activo cuando es por vértice; si no, crea el atributo "Color" (blanco) y lo deja activo. La forma no cambia.
- Superposiciones > Mostrar el color (Polypaint) muestra el color en la escultura (se enciende solo al elegir el pincel Pintar). Fuera del Sculpt el color aparece como cualquier atributo de color (Vertex Paint, node Atributo de color).
- Conjuntos de selección: oculte lo que no interesa (gestos y menús de visibilidad), dé un nombre y use Guardar los visibles. Después, Mostrar deja visibles solo esas caras y Enmascarar el resto enmascara todo fuera de ellas. Cada conjunto es un atributo de cara "selset_<nombre>", así que va en el deshacer y en el .tlend.
@see sculpt-mask

# UV y texturas {#uv}
Desplegar mallas para aplicar texturas.

## Costuras y desplegado {#uv-unwrap}
@tags uv costura desplegar unwrap proyeccion menu u
En Modo Edición, selecciona las caras y pulsa {key:UV_MENU}:
- Desplegar: abre la malla por las costuras (LSCM conforme, o con menos estiramiento). Las opciones están en el submenú.
- Desplegado automático: elige las costuras por sí solo (ver el tema siguiente).
- Proyección UV inteligente: el Smart UV Project de Blender, por ángulo.
- Proyecciones cúbica, cilíndrica, esférica y desde la vista; Restablecer UVs.
- Costuras desde islas: marca costuras en los bordes de las islas actuales.
{key:EDGE_MENU} marca y limpia costuras en las aristas seleccionadas (dibujadas en rojo). Cada operación es un paso de deshacer, y la barra de estado muestra islas, costuras, distorsión y tiempo.
@see uv-auto uv-editor uv-maps

## Mapas UV {#uv-maps}
@tags mapa uv uvmap añadir quitar sin uv costura marcar limpiar
Propiedades > Datos > Mapas UV muestra el mapa UV de la malla (uno por malla, "UVMap" por defecto; doble clic renombra):
- Quitar (papelera): la malla queda sin mapa UV. Las UVs, los pines y la selección de UV se van; las costuras siguen en la malla. El render y la vista Textura usan UV cero, los exportadores (FBX, glTF, USD, Alembic, OBJ, PLY, .blend) no escriben UVs y el Editor de UV avisa que no hay mapa.
- Añadir (+): crea el mapa con cada cara en el cuadrado entero, como Blender. Desplegar ({key:UV_MENU}) una malla sin mapa también lo crea.
- Marcar costura / Limpiar costura: en el menú {key:UV_MENU}, en {key:EDGE_MENU}, en el menú contextual del Modo Edición (aristas seleccionadas) y en el menú UV del Editor de UV (las aristas UV con las dos esquinas seleccionadas), junto a Costuras desde islas.
@see uv-unwrap uv-editor

## Desplegado automático {#uv-auto}
@tags automatico costuras inteligente distorsion
El Desplegado automático corta la malla en islas limpias: las costuras siguen los bucles de aristas, quedan ocultas (detrás y abajo, en pliegues) y los bordes salen rectos. Cada isla solo se acepta si se abre sin pliegues, sin superposición y con distorsión por debajo del límite.
Opciones (submenú): ángulo de pliegue, distorsión máxima, margen, mantener las costuras que ya marcaste y enderezar cuadrículas de quads. Funciona solo en las caras seleccionadas.
> Marca algunas costuras a mano donde importan y activa "Mantener costuras marcadas": el automático completa el resto.
@see uv-unwrap

## Editor UV {#uv-editor}
@tags editor uv isla pin empaquetar estiramiento seleccion
El espacio de trabajo UV Editing muestra el Editor UV junto a la vista 3D (entra en Modo Edición). Muestra las caras seleccionadas en la vista.
| Atajo | Acción |
|---|---|
| Rueda / botón central | Zoom / desplazar. {key:UVE_FRAME_ALL} encuadra el cuadrado 0–1, {key:UVE_FRAME_SELECTED} la selección. |
| Clic / arrastrar | Selecciona / caja (Shift añade, Ctrl quita). |
| {key:UVE_GRAB} / {key:UVE_ROTATE} / {key:UVE_SCALE} | Transforma (X/Y restringen, Ctrl ajusta). |
| {key:UVE_SELECT_LINKED_PICK} / {key:UVE_SELECT_LINKED} | Selecciona la isla bajo el ratón / las islas conectadas. |
| {key:UVE_PIN} / {key:UVE_UNPIN} | Fijar / soltar (los pins sujetan la isla en el próximo desplegado). |
| {key:UVE_PACK} | Empaqueta las islas. |
| {key:UVE_AVERAGE} | Iguala la escala de las islas. |
| {key:UVE_MINIMIZE} | Minimiza el estiramiento. |
| {key:UVE_UNWRAP_MENU} | Menú desplegar. |
La cabecera tiene los modos de selección (vértice, arista, cara, isla), el menú Imagen (fondo sin imagen, la imagen del material, Cuadrícula UV o la imagen elegida; Usar en el material del objeto activo) y la visualización del estiramiento por área o ángulo.
El selector de imagen de la cabecera, como en Blender, elige cualquier imagen de la escena (flecha con la lista y búsqueda), crea una nueva o abre un archivo. La imagen elegida queda fijada en el editor y el material no cambia; para ponerla en el nodo Image Texture del material, usa Imagen > Usar en el material del objeto activo.
- Live Unwrap (menú UV > Live Unwrap): con la opción activada, mover, girar o escalar un UV fijado (pin) desenvuelve de nuevo su isla al instante, con los pines donde están; las islas sin pin y las que no tuvieron un pin movido quedan como estaban. Soltar confirma (un paso de deshacer); el botón derecho o Esc devuelve la isla entera. Fije dos o más puntos y arrastre uno para estirar, girar o enderezar la isla.
- Más atajos iguales a los de Blender: {key:UVE_MARK_SEAM} marca una costura en las aristas seleccionadas, {key:UVE_SELECT_PINNED} selecciona los UV fijados, {key:UVE_DESELECT_LINKED_PICK} deselecciona la isla bajo el ratón, {key:UVE_MODE_VERTEX} / {key:UVE_MODE_EDGE} / {key:UVE_MODE_FACE} / {key:UVE_MODE_ISLAND} cambian el modo de selección, {key:UVE_MERGE_MENU} abre Fusionar (En el centro), {key:UVE_ALIGN_MENU} Alinear y {key:UVE_MIRROR_MENU} Reflejar.
@see uv-unwrap texture-view image-editor

## Ver texturas en el viewport {#texture-view}
@tags textura cuadricula uv solido color
En el sombreado Sólido, el popover Color (flecha junto a los botones de sombreado) elige:
- Objeto: el color del objeto.
- Textura: la imagen del material (el nodo Image Texture activo); sin imagen, el color del material; un archivo que falta aparece en magenta.
- Cuadrícula UV: un damero con etiquetas A1–H8 para revisar el estiramiento y la orientación de las islas.
Cada vista 3D tiene su propio ajuste.
@see viewport-shading uv-editor

## Editor de imágenes y lista de imágenes {#image-editor}
@tags imagen textura biblioteca lista nueva abrir generada cuadricula canal alfa pixel
@keymap IMAGE
La escena guarda una lista de imágenes (como bpy.data.images de Blender): toda imagen que usa un nodo Image Texture entra sola (también las que traen los importadores), y también las abiertas o creadas aquí. Cada imagen tiene un nombre único (brick.png, brick.png.001), un archivo, un espacio de color y su número de usuarios (los nodos que la usan).
El Editor de imágenes (elígelo en el botón de editor de cualquier área o en Ventana > Nueva ventana flotante) muestra una imagen de la lista:
- El selector de la cabecera: la flecha abre la lista con búsqueda y miniaturas; el campo renombra la imagen; los botones crean una Nueva imagen, Abren un archivo (PNG o JPEG) o quitan la imagen del editor (X).
- Nueva imagen, como en Blender: nombre, ancho, alto, color, alfa y tipo generado (Vacía, Cuadrícula UV, Cuadrícula de colores). Las imágenes generadas no tienen archivo y se guardan en la escena; Imagen > Guardar como PNG graba la imagen y pasa a usar el archivo.
- Canales: color y alfa (sobre un damero), solo el color, solo el alfa o un canal.
- El pie muestra el tamaño, el zoom y el píxel bajo el ratón (X desde la izquierda, Y desde abajo, RGBA).
- Imagen > Reemplazar cambia el archivo (los nodos lo siguen), Recargar lo lee de nuevo, Usar en el material del objeto activo pone la imagen en el nodo Image Texture activo, Borrar imagen la quita de los nodos, Borrar imágenes sin uso limpia la lista.
- El panel lateral ({key:IME_SIDEBAR}) muestra nombre, origen, archivo, espacio de color (vale para todos los nodos de la imagen), usuarios y resolución.
@see image-textures uv-editor texture-view udim

## Formatos de imagen {#image-formats}
@tags abrir formatos png jpeg tga targa bmp tiff tif psd photoshop dds bc7 bc6h dxt webp jpeg 2000 jp2 j2k exr openexr dwaa b44 pxr24 hdr radiance dpx cineon iris sgi avif heif gif
Las imágenes se abren en los mismos formatos de Blender, con lectores propios de Tlender (sin bibliotecas), en todo lugar que pide una imagen: el node Textura de imagen, el Editor de imágenes, las referencias, el texturizado, los gobos y las secuencias.
| Formato | Qué lee |
|---|---|
| PNG, JPEG | todas las profundidades, paleta, PNG de 16 bits |
| Targa, BMP, Iris / SGI | con y sin RLE, 8 y 16 bits, gris, paleta, alfa |
| TIFF | sin compresión, LZW, Deflate, PackBits, JPEG; predictores; 8, 16 y 32 bits, float; tiles; CMYK |
| Photoshop (PSD, PSB) | la imagen compuesta (8, 16 y 32 bits; RLE) |
| DDS | BC1 a BC7 (BC6H en float), sin compresión; la primera cara y el primer mipmap |
| WebP | con pérdida (VP8) y sin pérdida (VP8L), con alfa; el primer fotograma de una animación |
| JPEG 2000 (JP2, J2K) | la Parte 1 entera: tiles, capas, precincts, 5/3 y 9/7, RCT/ICT, sYCC, paleta |
| OpenEXR | scanline y tiles, varias partes y capas; NONE, RLE, ZIPS, ZIP, PIZ, PXR24, B44, B44A, DWAA y DWAB |
| Radiance HDR, DPX, Cineon | en float, como Blender los muestra |
| AVIF, HEIF, GIF, ICO, JPEG XR | con los códecs de Windows (AVIF y HEIF piden las extensiones HEIF y AV1 de la Microsoft Store) |
- Los diálogos de abrir muestran todas esas extensiones.
- Las imágenes de 16 bits enteros pasan a 8 bits; EXR, HDR, TIFF float, DPX, Cineon y BC6H quedan en float (luz de la escena).
> Los píxeles se comprueban contra los que Blender 5.1 y su OpenImageIO leen de los mismos archivos.
@see image-editor image-textures udim

## Imágenes UDIM (tiles) {#udim}
@tags udim tile tiles uvtile 1001 textura cuadrícula empaquetar
Una imagen UDIM (origen Tiles UDIM, como en Blender) es un conjunto de imágenes, una por tile: el tile 1001 cubre las UV de 0 a 1, el 1002 de 1 a 2 en U, el 1011 de 1 a 2 en V (número = 1001 + columna + 10 × fila; hasta 10 columnas y 1000 tiles). La ruta tiene un marcador en lugar del número: nombre.<UDIM>.png (1001, 1002...) o nombre_<UVTILE>.png (u1_v1, u2_v1...).
- Abrir un archivo como piel.1001.png detecta los otros tiles de la carpeta y crea la imagen piel.<UDIM>.png, como en Blender (un archivo con número fuera de 1001–2000 en la carpeta desactiva la detección).
- Nueva imagen con En tiles (UDIM) crea una imagen generada solo con el tile 1001.
- En el Editor de imagen, los tiles aparecen lado a lado en la posición de sus UV, con el número (o la etiqueta) de cada uno; el pie dice el tile y el píxel bajo el ratón. En el panel lateral ({key:IME_SIDEBAR}): Origen cambia entre Imagen única y Tiles UDIM, y el panel Tiles UDIM lista los tiles (un clic elige el activo), añade (número, cantidad, etiqueta y relleno: Vacía, Cuadrícula UV o Cuadrícula de colores, color, tamaño), quita, rellena el tile activo y edita la etiqueta.
- Imagen > Guardar como PNG graba un archivo por tile (nombre.1001.png, nombre.1002.png...); un nombre sin número recibe .<UDIM>.
- En el render (CPU y GPU) el Image Texture lee el tile bajo las UV con la interpolación y la extensión dentro del tile, como Cycles: fuera de los tiles de la imagen sale magenta; las UV entre -1 y 0 leen la primera columna/fila (Cycles trunca).
- La vista con el color Textura y la vista renderizada muestran todos los tiles.
- En el Editor de UV, cada tile de la imagen aparece en su cuadrado, con el borde y el número (el tile activo resaltado). Sin imagen UDIM, Ver > Cuadrícula UDIM muestra una cuadrícula de columnas × filas. UV > Empaquetar en: UDIM más cercano (el tile más próximo al centro de las islas) o UDIM activo.
- Formatos: el .blend importa y exporta la lista de tiles y las etiquetas (los tiles empaquetados se graban junto al archivo); USD lee y graba <UDIM> en la ruta de la textura (en el .usdz va un archivo por tile); FBX, glTF y OBJ usan el tile 1001.
@see image-editor uv-editor image-textures

## Vídeos y secuencias de imágenes {#video-images}
@tags vídeo película movie mp4 mov avi mkv secuencia cuadros frames offset desplazamiento cíclico referencia fondo background empty imagen rotoscopia
Una imagen puede ser un vídeo o una secuencia de imágenes (Origen Vídeo / Secuencia de imágenes, como en Blender): el cuadro mostrado sigue la línea de tiempo en el viewport (Sólido con el color Textura, Vista previa del material, Renderizado), en el Editor de imagen y en el render (F12; Ctrl+F12 renderiza el cuadro correcto de cada cuadro de la animación).
- Abrir (en el selector de imagen, el nodo Image Texture o el Editor de imagen) acepta vídeos (MP4, MOV, AVI, MKV, WebM... lo que Windows decodifique: H.264, H.265, Motion JPEG...) y el primer archivo de una secuencia (shot_0001.png con vecinos numerados en la carpeta se vuelve Secuencia de imágenes). PNG, JPEG, EXR y HDR sirven de cuadros.
- Cuadros, Cuadro inicial, Desplazamiento, Cíclico y Actualizar solo (el panel del nodo de Blender): el cuadro de la escena Cuadro inicial muestra el cuadro 1 del vídeo; Desplazamiento suma al número del cuadro; Cíclico repite los Cuadros. Igualar al vídeo / a la secuencia pone los cuadros del archivo.
- En una secuencia con huecos, un número que falta muestra el archivo anterior.
- Los cuadros se decodifican en un hilo por archivo y se guardan en una caché (1 GB); durante la reproducción los siguientes cuadros ya están decodificados, y arrastrar el cabezal no congela la interfaz (la imagen anterior queda hasta que llega la nueva).
- Referencias para animar y modelar: Añadir > Imagen > Referencia pone un empty con la imagen o el vídeo alineado a la vista (opacidad, profundidad Predeterminada / Delante / Detrás, lado, solo en ortográfica o perspectiva, solo alineada al eje); Fondo queda detrás de todo y solo aparece en las vistas ortográficas alineadas a él. En una cámara, Propiedades > Datos > Imágenes de fondo muestra imágenes o vídeos vistos por la cámara ({key:VIEW_CAMERA}), detrás o delante de la escena, con opacidad, ajuste al cuadro (Estirar / Encajar / Recortar), desplazamiento, rotación, escala y espejo. Cada referencia tiene sus Cuadros y Desplazamiento. Las referencias no entran en el render.
- Formatos: el .tlend guarda el origen y los cuadros; el .blend importa y exporta el origen (Movie / Image Sequence), el ImageUser del nodo, el empty de imagen y las imágenes de fondo de la cámara.
@see image-editor image-textures camera-view

# Texturizado {#texturing}
Pintar las texturas de un modelo en capas, como en Substance 3D Painter: texture sets por material, canales PBR, capas de pintura y de relleno con máscaras y efectos, materiales y máscaras inteligentes, y la exportación a los motores de juego y de render.

## Modo Pintura de textura y la pestaña Texturing {#texture-paint}
@tags texturizar texturizado substance painter pintura textura pincel capa canal texture set pestana texturing
Con una malla activa, la pestaña Texturing entra en el Modo Pintura de textura (también en el selector de modo y en la rueda de modos de {key:MODE_POSE_TOGGLE}). La primera vez el objeto recibe un proyecto: un texture set por ranura de material (2048 px, los canales del PBR Metálico/Rugosidad) y una capa de relleno abajo. Los materiales reciben nodos Image Texture conectados al Principled BSDF, así el render, la Vista previa del material y los exportadores ven la pintura.
- La pestaña tiene la vista 3D y la vista 2D lado a lado, el Estante abajo y, a la derecha, las Capas (con la lista de texture sets) sobre las Propiedades.
- Las herramientas están en la barra de la izquierda: Pintar ({key:TP_TOOL_PAINT}), Borrar ({key:TP_TOOL_ERASER}), Proyección ({key:TP_TOOL_PROJECTION}), Relleno de polígonos ({key:TP_TOOL_POLYFILL}), Difuminar ({key:TP_TOOL_SMUDGE}), Clonar ({key:TP_TOOL_CLONE}) y el Cuentagotas ({key:TP_TOOL_PICKER}).
- El pincel pinta todos los canales activos a la vez (el material del pincel, en las Propiedades) y cruza las costuras UV sin marcas.
- {key:TP_SIZE} cambia el tamaño y {key:TP_FLOW} el flujo con el ratón; {key:TP_SIZE_DOWN} y {key:TP_SIZE_UP} lo reducen y lo aumentan. Con un lápiz, la presión cambia el tamaño y/o el flujo.
- Mayús+clic traza una línea recta desde el final del último trazo. {key:TP_SYMMETRY} activa la simetría en X.
- {key:TP_CHANNEL_CYCLE} muestra un canal a la vez (y vuelve al material), {key:TP_MATERIAL_VIEW} vuelve al material y {key:TP_MASK_VIEW} muestra la máscara de la capa activa.
- Cada trazo es un paso de deshacer, que guarda solo los bloques de la textura que cambiaron.
@keymap TEXPAINT
@see texture-layers texture-shelf texture-export

## Herramientas y pinceles {#texture-tools}
@tags pincel flujo opacidad dureza espaciado alpha esténcil proyección relleno polígono difuminar clonar cuentagotas oclusión
- El flujo es cuánto deposita cada toque y la opacidad del trazo es lo máximo que alcanza un trazo (como en Substance): pasar otra vez por el mismo trazo no oscurece más allá de ella.
- Dureza, espaciado, ángulo (o seguir el camino) y las variaciones de tamaño, flujo, ángulo y posición están en las Propiedades.
- Solo lo que la vista ve: el pincel no atraviesa la malla. Pintar caras traseras y Atenuar por ángulo cambian eso.
- Alpha: la forma del pincel, elegida en el Estante (doble clic en un alpha lo pone en el pincel).
- Proyección: una imagen fija en la pantalla (el esténcil) se pinta sobre la malla; S + arrastrar mueve el esténcil, la escala y la rotación están en las Propiedades.
- Relleno de polígonos: un clic rellena el triángulo, el polígono, la isla UV, la parte de la malla o el texture set entero.
- Clonar: Ctrl+clic marca la fuente; el trazo copia desde allí con el mismo desplazamiento.
- Cuentagotas: toma para el pincel los valores de todos los canales bajo el clic.
@see texture-paint

## Capas, máscaras y efectos {#texture-layers}
@tags capa relleno pintura carpeta instancia máscara efecto generador filtro niveles selección color ancla mezcla opacidad
La pila de capas de cada texture set, de arriba abajo, como en Substance.
- Capa de pintura ({key:TP_ADD_PAINT_LAYER}): guarda lo pintado. Capa de relleno ({key:TP_ADD_FILL_LAYER}): valores, imágenes o procedurales en todos los canales, con proyección UV, triplanar, planar, esférica o cilíndrica. Las carpetas agrupan capas ({key:TP_GROUP_LAYERS}) y las instancias repiten otra capa.
- Cada canal de cada capa tiene su modo de mezcla (los de Substance: Multiplicar, Superponer, Luz suave, Combinar mapas normales...) y su opacidad.
- Máscaras: negra (oculta todo) o blanca (muestra todo). Haga clic en el icono de la máscara para pintar en ella; el blanco revela la capa.
- Efectos en el contenido o en la máscara: relleno, pintura, generador (desgaste de bordes, suciedad, polvo... a partir de los mapas de la malla), filtro, niveles, selección de color (por el mapa de ID) y punto de anclaje.
- Arrastre las capas para reordenarlas (sobre el centro de una carpeta: dentro de ella). El botón derecho en una capa crea un material inteligente o una máscara inteligente con ella.
- {key:TP_DUPLICATE_LAYER} duplica y {key:TP_DELETE_LAYER} elimina la capa activa.
- Selección de color: Elegir color en la malla y luego un clic toma el color de ID bajo el ratón (Sumar color añade otro); el clic derecho en una capa tiene Añadir máscara con selección de color, que arma el cuentagotas. Shift+clic en el icono de la máscara la apaga y enciende, Alt+clic muestra solo la máscara. Las carpetas también tienen máscara (la de un material inteligente), pintada como las demás.
@see texture-shelf texture-bake texture-drop

## Estante y biblioteca {#texture-shelf}
@tags estante biblioteca material inteligente máscara inteligente alpha pincel procedural filtro generador textura importar
El Estante es el Navegador de assets en el estilo Shelf, solo con los tipos del texturizado: materiales, materiales inteligentes, máscaras inteligentes, pinceles, alphas, texturas (las imágenes de las bibliotecas), generadores, procedurales y filtros, con la biblioteca "Texturizado (integrado)" y las suyas. Tiene búsqueda, categorías y miniaturas hechas en segundo plano.
- Las miniaturas de los materiales son como las de Substance: una esfera de cerca para los materiales y un cubo redondeado con una ranura y un rebaje para los materiales y máscaras inteligentes (el desgaste de las aristas y la suciedad de las cavidades se ven), en un estudio de luces suaves hecho por código, con altura, normal, oclusión, rugosidad y metálico en los reflejos. Cada una tarda unos 100 a 300 ms en un hilo de trabajo, sin ruido.
- Arrastre un elemento a la lista de capas o a la vista 3D, o haga doble clic: un material se vuelve una capa de relleno, un material inteligente una carpeta de capas, una máscara inteligente va a la capa activa, un alpha o pincel va al pincel, un generador o filtro se vuelve un efecto de la máscara.
- Importar alpha... pone una imagen en la biblioteca de destino del Navegador de assets (o en la del usuario). Crear material inteligente, Crear máscara inteligente, Guardar como material y Guardar pincel también escriben allí, como assets.
@see texture-layers asset-browser asset-libraries

## Arrastrar assets a la malla e IDs {#texture-drop}
@tags arrastrar soltar drag drop asset material inteligente id color seleccion mascara isla uv parte resaltado importar pbr zip sbsar spsm
Arrastrar un material, un material inteligente o una textura de la Estante (o del Navegador de assets) a la malla en el Modo Pintura de textura lo aplica bajo el ratón, sin salir del modo, como en Substance. Mientras se arrastra, la región que lo recibirá se resalta en naranja y la etiqueta junto al ratón dice dónde ("Soltar en: ...").
- Soltar en (en la cabecera de la vista 3D) elige la región: Automático (el color de ID bajo el ratón cuando el mapa de ID tiene varios colores, si no el texture set), Texture set (el slot de material bajo el ratón, que pasa a ser el activo), Color de ID, Isla UV o Parte de la malla.
- Con Color de ID la capa nueva recibe una máscara con Selección de color de ese color (el "Add mask with color selection" de Substance); con Isla UV o Parte de la malla, una máscara negra pintada de blanco en la región (como el Relleno de polígonos).
- Las máscaras inteligentes, generadores y filtros van a la capa activa; los alphas y pinceles al pincel.
- Los materiales inteligentes, las máscaras inteligentes y los generadores leen los mapas de la malla: si el texture set aún no los tiene, se hornean solos (opción Hornear solo cuando falten, en la ventana de horneado).
- Importar material... (en la Estante) trae un material PBR descargado: las imágenes de los canales (BaseColor/Albedo/Diffuse, Roughness o Gloss invertido, Metallic, Normal OpenGL o DirectX, Height/Displacement, AO, Emissive, Opacity), los mapas empaquetados (ORM de Unreal y de Substance, ARM de Poly Haven, MaskMap de Unity), su carpeta (elija una sola imagen) o el .zip de la descarga (ambientCG, Poly Haven, Quixel, texturas exportadas de Substance). El material va a la biblioteca con las imágenes dentro y al texture set activo.
- Los archivos .sbsar, .spsm y .spmsk de Substance necesitan el Substance Engine de Adobe, que Tlender no tiene: exporte desde Substance las texturas del material e importe la carpeta.
@see texture-shelf texture-layers texture-bake

## Vista 2D {#texture-2d-view}
@tags vista 2d uv textura tiles udim pintar plana
La textura del texture set activo en el espacio UV, con el alambre de las UV. Muestra el material (el color base), un canal o la máscara, como la vista 3D.
- La rueda hace zoom en el ratón y el botón central desplaza; Encuadrar muestra todos los tiles.
- Pintar en la vista 2D pinta directamente en los texels (sin oclusión ni simetría).
- Los texture sets con tiles UDIM muestran cada tile en su lugar.
@see texture-paint

## Hornear los mapas de la malla {#texture-bake}
@tags hornear bake mapas malla normal oclusión curvatura posición grosor id high poly
Texturizado > Hornear los mapas de la malla (o el botón en el panel del texture set) genera los mapas que usan los generadores, los materiales inteligentes y la selección de color: normal, normal en espacio del objeto, ID, oclusión ambiental, curvatura, posición, grosor, altura, normal curvada y opacidad. Un objeto high poly opcional da los detalles de la normal y de la altura. Sin mapas horneados los generadores usan valores neutros.
- El estado queda a la vista: el botón Hornear mapas en la cabecera de la vista 3D (naranja mientras el texture set no tiene mapas), un aviso arriba de la vista con Hornear ahora, una marca en cada texture set de la lista de capas (confirmación o aviso, clic para hornear) y el panel Mapas de la malla en las Propiedades (primero de la columna mientras faltan), con los mapas que existen, la resolución, el high poly y el tiempo del último horneado.
- La ventana elige los mapas (Todos/Ninguno; los ya horneados tienen una marca), la resolución, el antialiasing, los rayos de AO, el high poly y si hornea solo el texture set activo.
- El horneado corre en un hilo: la barra de progreso muestra el texture set y el tile en curso, y Esc cancela (los texture sets que terminaron se quedan con los mapas nuevos).
- Resolución: Del texture set (la suya, hasta 4096) o fija. Con high poly, Distancia frontal y Distancia trasera dicen hasta dónde buscan los rayos fuera y dentro de la malla baja (el Max Frontal / Rear de Substance). Colores del ID: Automático (los colores de los materiales del high poly, o las partes sueltas de la propia malla), color del material, objeto, face set o parte suelta.
- La curvatura detecta las aristas vivas de la malla también en las costuras UV (el ángulo entre las caras), así el desgaste de borde aparece en piezas hard surface horneadas sin high poly.
- Jaula pintada (como la de Substance Painter): con high poly, el campo Jaula pintada (grupo) indica un grupo de vértices del low poly; donde tiene peso los rayos llegan más lejos, hasta el Alcance de la jaula (4 veces por defecto) con peso 1. Pintar la jaula crea el grupo "Jaula" si falta y abre el Weight Paint en él.
- Hornear de nuevo cuando la malla cambie (Auto Rebake): los mapas se rehacen solos un instante después de que cambien el low poly, el high poly, los UV o la jaula (solo los texture sets que ya tenían mapas).
@see texture-layers

## Transferir a otro mapa UV {#texture-transfer}
@tags transferir uv mapa rehacer layout costura mari pintura capas
Texturizado > Transferir a otro mapa UV pasa toda la pintura del proyecto (las capas y las máscaras pintadas de todos los texture sets) del mapa UV actual a otro mapa UV de la malla (un atributo de esquina de 2 componentes, como los que traen USD y Alembic). El otro mapa se vuelve el mapa UV de la malla y el actual queda guardado en su lugar: transferir otra vez vuelve atrás.
- Cada texel del mapa nuevo encuentra el mismo punto de la superficie en el mapa viejo y lee la pintura allí solo con los texels de la misma isla; cerca de los bordes la superficie sigue un texel y medio y el resto se extiende más allá de las islas. Así no aparece ninguna costura nueva (el salto en una costura queda por debajo de la diferencia entre dos texels vecinos).
- Rellenos, generadores y filtros siguen al mapa nuevo solos. Los mapas de la malla horneados son del mapa viejo: hornee de nuevo (o deje el Auto Rebake encendido). Los texture sets UDIM aún no se transfieren.
@see texture-bake

## Exportar texturas {#texture-export}
@tags exportar texturas preajuste unreal unity gltf blender arnold redshift vray godot exr empaquetar dilatación udim realengine
Texturizado > Exportar texturas ({key:TP_EXPORT}) guarda los mapas de todos los texture sets con un preajuste: PBR Metálico/Rugosidad, Blender, Unreal (canales empaquetados), Unity HDRP y URP, glTF, Arnold, Redshift, V-Ray, Especular/Brillo, Godot, EXR lineal y los mapas de la malla.
- Los nombres siguen el patrón del preajuste ($mesh_$textureSet_BaseColor), con el número del tile UDIM cuando hay tiles.
- La dilatación extiende los colores más allá de las islas UV (ninguna, 8 o 16 texels, o infinita) para que no aparezcan costuras en los mipmaps.
- La resolución puede ser la del texture set u otra.
- Rivora Engine (empaquetado): el color base con el alfa, y un RGBA con la X y la Y de la normal (OpenGL), la rugosidad y el metálico, el mismo arreglo en que la Rivora Engine hornea sus materiales; y la emisión.
@see import-export

## Grafo de texturas {#texture-graph}
@tags grafo texturas procedural nodos designer generador filtro mezclar salida exportar png exr semilla miniatura
El editor Grafo de texturas (grupo Nodos; Shift+F3 pasa por él) hace texturas procedurales con nodos, como un programa de autoría de materiales. Cada nodo da una imagen entera y muestra su miniatura encima; los nodos son los mismos procedurales, generadores y filtros de las capas de la Texturización, con los mismos parámetros, más Color uniforme, Mezclar y Salida.
- Los grafos son de la escena: el selector de la cabecera elige uno, Nuevo crea uno (un color uniforme conectado a una Salida de color base), Duplicar lo copia, el campo de al lado lo renombra. Van en el archivo .tlend y en deshacer.
- Las conexiones llevan imágenes: una salida de imagen solo se conecta a una entrada de imagen. Los parámetros son campos del nodo. Los filtros necesitan una imagen conectada; los generadores usan mapas de malla neutros.
- Mezclar pone el primer plano sobre el fondo por un modo (copiar, sumar, restar, multiplicar, máximo, mínimo, trama, superponer), con la opacidad y la máscara (su primer canal).
- Salida: el uso (color base, normal, rugosidad, metálico, altura, oclusión, emisión, opacidad, otro) da el nombre del archivo, <grafo>_<uso>; un nombre dado al nodo (F2) vale en lugar del uso.
- Cabecera: tamaño de los mapas (256 a 4096), semilla (sumada a la de cada nodo), formato (PNG 8 o 16 bits, OpenEXR half o float) y Exportar..., que pide la carpeta y graba cada Salida. En EXR el color base y la emisión salen linealizados; los otros mapas salen como están.
- Ctrl+Shift+clic en un nodo muestra su imagen grande en la esquina del editor (otra vez: desaparece).
@see texture-layers texture-export

# Materiales {#shading}
Materiales con los nodos de Blender.

## Editor de shaders {#shader-editor}
@tags nodos material principled bsdf shader conexion busqueda recientes historial
El Editor de shaders (espacio de trabajo Shading) edita el árbol de nodos del material activo. Están los 61 tipos de nodo de Blender: Principled BSDF, Emission, Mix Shader, texturas, Color Ramp, Math, Mapping, volúmenes y más.
- {key:NODE_ADD} abre el menú Añadir con búsqueda de nodos. Sin nada escrito, los 6 nodos usados por último quedan arriba; al escribir, los recientes van primero entre los resultados.
- Arrastra de un socket a otro para conectar. Soltar un cable en el vacío abre la búsqueda ya filtrada y crea el nodo conectado. Sin nada escrito, arriba aparecen 3 nodos recientes que aceptan el cable y 3 que mejor se conectan a él (mismo tipo primero, luego conversión).
- El historial de la búsqueda se guarda en userpref.ini (sección [node_editor]).
- Arrastra el fondo para seleccionar por caja; {key:NODE_DELETE} borra, {key:NODE_DELETE_RECONNECT} borra reconectando; {key:NODE_DUPLICATE} duplica; doble clic en la cabecera de un nodo lo renombra.
- La cabecera tiene los menús Vista, Añadir y Nodo (con Node Wrangler), el tipo de shader (Objeto: el material del objeto activo, también de hair, curvas y objetos Volumen; Mundo: el árbol del mundo) y elige el slot y el material (Nuevo, Duplicar).
- Previsualizaciones sobre los nodos: panel lateral, pestaña Opciones.
- Organizar (botón en la cabecera de todo editor de nodos: Shader, Compositor, Simulación, Multitud, Geometry Nodes y Texture Graph; también en Nodo > Organizar y en la flecha junto al botón) ordena el gráfico entero de forma legible: cada nodo en una columna según sus conexiones (la salida a la derecha), menos cruces, alineados con los sockets que alimentan, sin superponerse; los grafos separados quedan uno debajo del otro y los nodos sueltos en una fila abajo. {key:NODE_ARRANGE_ALL} organiza todo, {key:NODE_ARRANGE_SELECTED} solo los seleccionados. Para los seleccionados: {key:NODE_ALIGN_ROW} los alinea en fila, {key:NODE_ALIGN_COLUMN} en columna, {key:NODE_DISTRIBUTE_X} y {key:NODE_DISTRIBUTE_Y} los distribuyen con el mismo espacio en horizontal y en vertical, {key:NODE_STACK} los junta unos con otros. Cada uno es un paso de deshacer.
@see material-library node-navigation node-previews color-ramp node-wrangler image-textures world world-volumes node-reference

## Crear materiales: biblioteca, capas, parámetros e instancias {#material-library}
@tags biblioteca materiales preajustes miniaturas busqueda capas mascara opacidad parametros instancias substance unreal soltar texturas consejos
La forma rápida de hacer cualquier material sin conectar nodos a mano (todo sigue editable en el Editor de shaders):
- **Biblioteca de materiales** (botón Biblioteca del Editor de shaders, Biblioteca... en la pestaña Material, menú de la ranura): los materiales listos con una esfera renderizada, por grupos (Básicos, Metales, Vidrios, Piel y orgánicos, Estilizados, Telas, Líquidos, Terreno, Naturaleza y construcción, Hair, Efectos) y una búsqueda que ignora los acentos (metal, vidrio, piel, toon...). Un clic pone el material en la ranura activa; la ventana queda abierta para probar otro.
- **Capas** (pestaña Material > Superficie): el material es una pila de capas, cada una sobre las de abajo, como en Substance. "+ Capa" pone un shader nuevo; "De la biblioteca" pone un material listo (óxido, barniz, nieve...). Cada capa tiene su shader y sus campos, la máscara (Ruido, Manchas, Imagen, Mirando hacia arriba, Por altura, Por el ángulo de la vista, Atributo de color), la opacidad, el umbral, la suavidad y el invertir de la máscara, la escala; las flechas suben y bajan, la X quita. Por debajo son nodos Mezclar shader comunes (renderizan igual y van al .blend); cualquier árbol hecho de Mezclar shader aparece como capas.
- **Parámetros**: clic derecho en una entrada (en el nodo o en la pestaña Material) > Exponer como parámetro. Entra un nodo Valor/RGB con el nombre de la entrada y su valor aparece en la sección Parámetros de la pestaña Material: el panel simple de un material complejo.
- **Instancias** (pestaña Material > Crear instancia): un material nuevo que sigue al material base. Cambiar los nodos del base cambia todas las instancias; cada instancia solo cambia los parámetros marcados (la casilla al lado de cada uno). Hacer independiente suelta la instancia. Variaciones de un mismo aspecto sin copiar el árbol, como las Material Instances de Unreal.
- **Soltar texturas**: arrastra imágenes del Explorador al Editor de shaders. Los nombres que dicen qué son (albedo, roughness, normal, height...) van al BSDF Principled como el Principled Texture Setup del Node Wrangler; una imagen con un nombre desconocido va al Color base.
- **Consejos**: dejar el ratón sobre la cabecera de un nodo, una entrada o una salida (o un campo de la pestaña Material) muestra la explicación del manual.
@see shader-editor node-wrangler node-reference image-textures

## Navegar en el editor de nodos {#node-navigation}
@tags navegar zoom desplazar lapiz tactil touchpad trackpad pellizco rueda raton encuadrar
Como en View2D de Blender:
| Acción | Entrada |
|---|---|
| Desplazar la vista | botón central arrastrando, o Shift+central |
| Zoom | rueda del ratón; Ctrl+central arrastrando (derecha/arriba acerca) |
| Desplazar a los lados | Ctrl+rueda, o la rueda horizontal |
| Desplazar arriba/abajo | Shift+rueda |
| Touchpad | dos dedos desplazan; pellizco hace zoom |
| Pantalla táctil | un dedo es el ratón; dos dedos desplazan; pellizco hace zoom |
| Encuadrar todo / selección | {key:NODE_FRAME_ALL} / {key:NODE_FRAME_SELECTED} |
| Acercar / alejar | {key:NODE_ZOOM_IN} / {key:NODE_ZOOM_OUT} |
- Valen las Preferencias de navegación: Emular ratón de 3 botones (Alt+izquierdo hace de botón central: Alt+arrastrar desplaza, Ctrl+Alt+arrastrar hace zoom — la forma de navegar con lápiz), Invertir dirección del zoom, Zoom en la posición del ratón (desactivado, el zoom es en el centro del editor, como en Blender) y Sensibilidad del zoom (al arrastrar).
- Lápiz: tocar hace clic, arrastrar arrastra, el botón lateral hace clic derecho.
@see shader-editor preferences

## Rampa de color {#color-ramp}
@tags color ramp rampa paradas degradado arrastrar invertir distribuir
El nodo Rampa de color (Color Ramp), en el nodo y en la pestaña Material de Propiedades:
- Clic en la franja elige la parada más cercana (hasta 50 px); arrastrar mueve la parada (pasa a las otras); Ctrl+clic añade una parada en ese punto, con el color que la rampa tenía ahí. Cada arrastre es un paso de deshacer.
- + añade entre la parada activa y la vecina; − quita la activa (queda al menos una); la flecha abre Invertir rampa de color, Distribuir paradas desde la izquierda, Distribuir paradas uniformemente y Restablecer rampa de color.
- Debajo de la franja: el índice y la posición de la parada activa, y el color (con alfa; clic para el selector).
- Interpolación: Lineal, Suave, Constante, B-Spline y Cardinal (hasta 16 paradas).
@see shader-editor

## Node Wrangler {#node-wrangler}
@tags node wrangler ctrl t textura mapeo principled combinar merge lazy connect previsualizar intercambiar
Los operadores más usados del complemento Node Wrangler de Blender, con los mismos atajos (menú: {key:NW_MENU}, o Nodo > Node Wrangler):
- Ctrl+Shift+clic en un nodo: lo previsualiza (conecta su salida a un nodo Emisión "Emission Viewer" en la Superficie de la Salida de material; otro clic pasa a la siguiente salida; un shader va directo y el visor desaparece).
- {key:NW_TEXTURE_SETUP}: Imagen + Mapeo + Coordenadas de textura en la primera entrada libre de los nodos seleccionados (en una textura procedural, solo Mapeo con Generado).
- {key:NW_PRINCIPLED_SETUP}: elige varias imágenes; por los nombres de los archivos (color/diffuse/albedo, rough/gloss, metal, normal (OpenGL), bump, disp/height, spec, emission, alpha, ao) van a las entradas del BSDF Principled activo, con Mapa de normales, Relieve, Desplazamiento en la salida y un Mapeo para todas.
- Alt+arrastrar con el derecho de un nodo a otro: conecta la salida y la entrada más probables; Shift+Alt: eligiendo los sockets; Ctrl+Shift: mezcla los dos.
- {key:NW_MERGE_MIX}, {key:NW_MERGE_ADD}, {key:NW_MERGE_MULTIPLY}, {key:NW_MERGE_SUBTRACT}, {key:NW_MERGE_DIVIDE}: combinan los seleccionados (colores con Mezclar, valores con Matemáticas, shaders con Mezclar/Sumar shader). Con Ctrl+Alt siempre Mezclar; con Ctrl+Shift siempre Matemáticas.
- {key:NW_SWAP_LINKS} intercambia vínculos; {key:NW_DETACH_OUTPUTS} separa las salidas; {key:NW_DELETE_UNUSED} borra los nodos sin uso; {key:NW_LINK_ACTIVE} vincula el activo a los seleccionados; Alt+flechas cambian el factor de mezcla; {key:NW_CLEAR_LABEL} borra etiquetas; {key:NW_RESET_NODES} restablece los valores.
@keymap NODE
@see shader-editor image-textures

## Texturas de imagen {#image-textures}
@tags imagen png jpeg textura image texture srgb lista selector
El nodo Image Texture lee archivos PNG y JPEG. El campo de la imagen es el selector de Blender: la flecha muestra las imágenes de la escena (con búsqueda) para ponerlas en el nodo; el nombre renombra la imagen; los botones crean una nueva, abren un archivo o desconectan la imagen (X). Ajustes: interpolación Linear o Closest; extensión Repeat, Extend, Clip o Mirror; espacio de color sRGB o Non-Color (para mapas de normales y rugosidad); alfa asociado. La imagen aparece en el viewport con el color Textura, en el Editor de imágenes y en el fondo del Editor UV.
@see image-editor texture-view shader-editor

## Mapas de normales, relieve y desplazamiento {#normal-maps}
@tags normal map mapa de normales relieve bump desplazamiento displacement tangente altura
- Mapa de normales (Normal Map): conecta una Image Texture en Non-Color a Color y la salida a la Normal del Principled BSDF. Espacio tangente (el predeterminado: sigue la UV del objeto), del objeto, del mundo y los espacios "de Blender" (Y y Z invertidos). Fuerza 0 mantiene la normal de la superficie, 1 es el mapa entero. La convención DirectX (Blender 5.1+) invierte el verde.
- Relieve (Bump): la Altura se vuelve una normal; Distancia escala el efecto; Ancho del filtro (0,1 como en Blender 4.1+) es la distancia, en píxeles, entre las muestras de la altura.
- Desplazamiento: conecta un nodo Desplazamiento (Altura, Nivel medio, Escala) o Desplazamiento vectorial a la entrada Desplazamiento de la Salida de material. Como el predeterminado de Blender ("Solo relieve"), la superficie no se mueve: el desplazamiento se vuelve la normal de sombreado de todo el material.
- Normal, Rotación vectorial y las Curvas (RGB, vectoriales y de valor) funcionan como en Blender. Bisel y Oclusión ambiental son aproximados (la normal de entrada; oclusión 1).
@see image-textures shader-editor blend-materials

## Materiales importados de Blender {#blend-materials}
@tags blend importar materiales texturas empaquetadas grupos nodos pack unpack ruta imagen faltante
Al importar un .blend (Archivo > Importar > Importadores especiales > Blender) cada material llega con su árbol entero, conectado como en Blender:
- Las imágenes empaquetadas en el .blend se escriben en la carpeta <archivo>_textures junto al .blend (sin permiso de escritura: en %APPDATA%\Tlender\textures); importar de nuevo reutiliza los archivos.
- Las rutas relativas (//) se resuelven desde la carpeta del .blend. Una imagen que no está en la ruta guardada (los modelos descargados guardan la ruta del autor) se busca por nombre junto al .blend y en una carpeta textures; el informe cuenta las encontradas y las que faltan (esas se ven en magenta, como en Blender).
- Los grupos de nodos se expanden dentro del material (también los anidados), con los valores de cada instancia. Los nodos silenciados se quitan y sus enlaces pasan por ellos; los reroutes y marcos no se vuelven nodos.
- Hasta 256 nodos por material: lo que llega a la Salida de material entra primero.
- El modo alfa de cada imagen llega también (Directo, Premultiplicado, Canales empaquetados, Ninguno, en el nodo Textura de imagen) y el color sale como en Cycles: solo las imágenes de color con alfa Directo tienen el color multiplicado por el alfa; Non-Color y Canales empaquetados dan el color del archivo (máscaras guardadas en PNG con transparencia).
- El Atributo de color y los atributos que no son la UV dan cero (las mallas de Tlender aún no tienen atributos de color), como un atributo ausente en Cycles.
@see import-export normal-maps image-textures

## Mundo {#world}
@tags mundo world fondo background hdri hdr exr entorno environment textura de entorno equirrectangular bola de espejo muestreo mapa importancia luz cielo
La pestaña Mundo de las Propiedades (el globo, después de Escena) muestra el mundo de la escena como en Blender: un árbol de nodos cuya Salida del mundo da la luz que llega de todas las direcciones (Superficie) y el medio que llena el espacio (Volumen).
- Superficie: Fondo (color e intensidad), Emisión, Mezclar y Sumar shader. Conecte texturas al color: Textura de entorno (una imagen HDRI .hdr o .exr, equirrectangular o bola de espejo), Degradado, Ruido, Coordenadas de textura (Generado es la dirección), Mapeo (para girar el HDRI), Ruta de luz (un color para la cámara y otro para la luz) y los demás.
- Editar en el Editor de shaders (o el selector Objeto / Mundo en la cabecera del Editor de shaders) muestra el árbol entero; el menú Añadir ofrece solo los nodos del mundo.
- Ajustes > Muestreo: Automático (predeterminado) o Manual (Resolución del mapa) muestrean el mundo como una luz por su mapa de importancia, como Cycles: un HDRI con sol queda sin ruido; Ninguno solo lo ve por los rayos que salen de la escena.
- Visualización en la vista > Color: el fondo Mundo de la vista Sólido.
- Imágenes HDR: .hdr (Radiance) y OpenEXR (sin compresión, RLE, ZIP, ZIPS y PIZ) se leen en coma flotante; el render las guarda en RGBE (0,4% de precisión).
- Un archivo antiguo (solo con el color del mundo) se abre con el árbol predeterminado: Fondo con el color y la intensidad de antes.
> Un mundo de un solo color renderiza como antes, sin coste; un mundo de nodos usa el kernel con nodos.
@see world-volumes shader-editor viewport-shading render-settings

## Subsuperficie {#subsurface}
@tags subsuperficie subsurface sss piel cera marmol leche jade random walk skin burley bssrdf radio dispersion translucido
La luz que entra en el material, se dispersa dentro de él y sale en otro punto (piel, cera, mármol, leche, hojas): el random walk de Cycles 5.x, igual en la CPU, en la GPU y en Render X.
- En el BSDF Principled: Subsurface Weight lo activa (0 = desactivado, 1 = toda la parte difusa se vuelve subsuperficie), Radio (la distancia media por canal: el rojo mayor que el azul en la piel), Escala (multiplica el radio: en metros a la escala de la escena), IOR (solo en Random Walk (Skin)) y Anisotropía. El color es el Color base. Método (en el nodo): Random Walk (el predeterminado de Blender: entra por la superficie rugosa y camina dentro de la malla), Random Walk (Skin) (la mitad de la luz entra directo, como la piel; el radio vale como en el dipolo de Blender) y Christensen-Burley.
- El nodo Dispersión subsuperficial (Añadir > Shader) hace solo la subsuperficie (salida BSSRDF), con Color, Escala, Radio, IOR, Rugosidad, Anisotropía y Normal, para mezclar con otros shaders.
- La malla tiene que ser cerrada y tener el tamaño correcto: la luz camina dentro de ella. Las mallas finas dejan pasar la luz (orejas, hojas contra el sol); otras mallas dentro no bloquean el camino.
- Solo cuesta en las escenas que la usan: el kernel de la GPU tiene una variante con la subsuperficie, compilada la primera vez que una escena la pide.
- En la Vista previa del material la subsuperficie aparece como el color difuso (sin la luz atravesando); en la pestaña Texturing el canal Scattering es el Subsurface Weight, y el panel del texture set tiene el método, el radio, la escala, el IOR y la anisotropía del material.
@see shader-editor noise-texture texture-layers

## Textura de ruido {#noise-texture}
@tags ruido noise textura 4d w animar fbm multifractal hibrido crestas ridged terreno heterogeneo hetero musgrave detalle rugosidad lacunaridad ganancia distorsion
La Textura de ruido de Blender 4.1+: el ruido de Perlin en fractal, con las mismas salidas que Cycles.
- Dimensiones: 1D (solo W), 2D (X e Y del vector), 3D (el predeterminado) y 4D (el vector y W). En 4D, animar W cambia el ruido sin que se mueva en el espacio (humo, agua, fuego).
- Tipo: fBM (el predeterminado), Multifractal, Multifractal híbrido, Multifractal con crestas y Terreno heterogéneo (el antiguo nodo Musgrave, que entra así cuando un .blend antiguo lo tiene). Desplazamiento solo aparece en los tres últimos, Ganancia en los de crestas e híbrido.
- Detalle (octavas, también fraccionarias), Rugosidad, Lacunaridad, Distorsión y Normalizar (fBM en 0 a 1).
- Los archivos .tlend de antes (el ruido 3D fBM) abren iguales.
@see shader-editor subsurface

## Previsualizaciones de nodos {#node-previews}
@tags previsualizacion preview miniatura nodo esfera plano segundo plano
En el panel lateral del Editor de shaders ({key:NODE_SIDEBAR}), pestaña Opciones: Mostrar previsualizaciones hace que cada nodo muestre una miniatura de su salida encima, como en Blender 4.x. El Tamaño (en píxeles) y la forma de los shaders de superficie (Esfera o Plano) están ahí.
- Cada tipo de nodo muestra lo que tiene sentido: las texturas (Textura de imagen, de ruido...), la Rampa de color, los colores, valores, vectores y conversores aparecen como una imagen plana en las coordenadas del plano; los shaders de superficie (BSDF Principled, Difuso, Vidrio, Mezclar shader...) en una esfera iluminada por una luz principal y una de relleno; los shaders de volumen (Volumen Principled, Absorción, Dispersión, Fuego, Humo, Explosión, o una mezcla de ellos) como una caja con el volumen dentro; y los nodos del Mundo como un panorama de todas las direcciones.
- Las previsualizaciones quedan detrás de los nodos (nunca ocultan a un vecino) y Encuadrar todo ({key:NODE_FRAME_ALL}) las incluye.
- Las previsualizaciones se hacen en segundo plano en la CPU (un círculo girando en la esquina mientras tanto) y se guardan por lo que entra al nodo: cambiar un valor rehace solo las previsualizaciones a las que llega; mover o renombrar nodos no rehace nada.
@see shader-editor

## Mundo y volúmenes {#world-volumes}
@tags mundo world volumen niebla humo densidad vista previa del material
La Salida del mundo también tiene Volumen: un Volumen Principled (o Absorción, Dispersión) conectado llena la escena de niebla (pestaña Mundo).
Volúmenes en mallas: Principled Volume, Volume Scatter y Volume Absorption. La densidad constante se calcula de forma analítica; la densidad con texturas usa ray marching (Pasos máx. en los ajustes de render).
En la Vista previa del material, una malla cuyo material solo tiene Volumen aparece como volumen (el material se evalúa en una rejilla sobre la caja del objeto, con texturas, y se recorre en la vista, sobre las mallas y detrás de ellas); los objetos Volumen y los dominios de humo también aparecen.
@see world render-settings

## Cielo {#sky}
@tags cielo sky atmosfera nishita hillaire dispersion rayleigh mie sol luna estrellas noche dia hora del dia latitud nubes volumetricas viento cobertura amanecer atardecer crepusculo nublado tormenta preajuste unreal
El cielo físico de Tlender, como el Sky Atmosphere y las Volumetric Clouds de Unreal: la atmósfera de la Tierra (dispersión de Rayleigh y Mie, ozono) iluminada por el sol y la luna, las estrellas y una capa de nubes volumétricas, en un nodo de Mundo. Funciona en los tres motores (Ray Tracing, Render X y Tiempo real) y en la Vista previa del material.
- Pestaña Mundo > Cielo: los preajustes (Amanecer, Mañana, Mediodía, Tarde, Puesta de sol, Crepúsculo, Noche estrellada, Luna llena, Parcialmente nublado, Nublado, Tormenta, Lluvia y Ciclo de día y noche) arman el árbol Cielo > Fondo > Salida del mundo. También en Agregar > Simulación > Cielo.
- Nodo Cielo: dispersión Única (el modelo Nishita de Blender) o Múltiple (la luz que se dispersa varias veces: horizonte y crepúsculo más claros). Posición del sol: Manual (elevación y rotación), Hora del día (hora, día del año, latitud y la dirección del norte; Velocidad del tiempo en horas por segundo anima el día durante la reproducción) u Objeto (el cielo sigue una luz Sol: gire la luz para mover el sol).
- Sol: un disco con oscurecimiento en el borde, tamaño e intensidad. Con Posición del sol: Objeto, la luz Sol recibe el color de la atmósfera (naranja cerca del horizonte, apagada de noche) y el disco solo lo ve la cámara (sin sol doble). Crear sol que sigue el cielo hace esa luz.
- Luna y noche: la luna es una esfera iluminada por el sol, así que la fase sale de su posición (Fase de la luna 0 nueva, 0,5 llena); ilumina el cielo nocturno. Las estrellas (brillo y densidad) aparecen cuando el sol baja; Brillo de la noche controla la luna, las estrellas y el brillo del cielo nocturno.
- Nubes: una capa volumétrica (ruidos de Perlin y Worley, como los motores de juegos) con Cobertura, Densidad, Altitud, Espesor, Escala, Detalle, Blancura (las nubes de tormenta son oscuras) y el viento (dirección y velocidad): se mueven con la línea de tiempo. Iluminadas por el sol y la luna con dispersión múltiple; las lejanas se pierden en la bruma del horizonte; ocultan el sol, la luna y las estrellas detrás. Calidad: Baja a Ultra (la resolución del cielo y los pasos del raymarch).
- Textura de cielo: el nodo de Blender (dispersión Única / Múltiple; Preetham y Hosek / Wilkie pasan a Múltiple), con los mismos parámetros y el mismo brillo que Cycles; se abre desde archivos .blend.
> El cielo se calcula una vez en una imagen (unos milisegundos sin nubes, ~0,1 a 1 s con nubes) y se rehace solo cuando algo cambia: el sol, la hora o las nubes con viento. El disco del sol, la luna y las estrellas se dibujan al momento (nítidos con cualquier zoom).
@see world rain storm render-settings

## Tormenta y rayos {#storm}
@tags tormenta cumulonimbo yunque nube estante mammatus cortinas de lluvia virga rayo relampago tormenta electrica destello viento rafaga cizalladura clima preajuste noche
El clima del Mundo: viento con ráfagas y cizalladura, nubes de tormenta de verdad y rayos que iluminan el cielo y la escena. Funciona con el nodo Cielo en los tres motores (Ray Tracing CPU y GPU, Render X y Tiempo real) y en la vista renderizada.
- Pestaña Mundo > Preajustes del cielo y del clima: en Clima, Cielo despejado, Parcialmente nublado, Nublado, Lluvia, Tormenta, Tormenta de día, Tormenta de noche, Tormenta al atardecer, Supercélula a lo lejos y Línea de tormentas. Las tormentas cercanas también activan la Lluvia.
- Viento: la dirección y la velocidad del nodo Cielo mueven las nubes y las tormentas; Ráfagas e Intervalo de las ráfagas varían el viento cerca del suelo; Cizalladura (cuánto más fuerte es el viento a 10 km) y Giro con la altura hacen que las capas altas se muevan distinto, inclinan las torres y extienden los yunques.
- Tormenta (se activa en el encabezado): células de cumulonimbo a la Distancia y Dirección elegidas (una o una línea de células), con base plana y oscura, torre de bordes definidos (Definición), Tope en la tropopausa, Intensidad y Oscuridad de la base. Yunque (alcance, espesor, tope sobresaliente), Nube estante en el frente de ráfagas, Mammatus bajo el yunque y Cortinas de lluvia bajo la base (densidad, ancho, Virga: la lluvia que se evapora antes del suelo). Las células se mueven con el viento (Movimiento).
- Rayos de la tormenta (se activa en el encabezado): al azar por la Frecuencia y la Semilla alrededor de las células, o marcados a mano en un fotograma (Rayo en el fotograma actual: dirección, distancia, intensidad, tipo). Nube-suelo: el canal ramificado baja como líder escalonado y parpadea con las Descargas de retorno; Dentro de la nube: solo el destello iluminando la nube por dentro. Intensidad, Color, Ramificación, Duración, Ancho del canal, Brillo en las nubes y Tamaño del destello.
- Iluminar la escena: las luces Raio.1 a Raio.4 siguen los rayos e iluminan los objetos de verdad; la dirección del rayo da la de las sombras. Brillo en la escena: la irradiancia en el pico, como la fuerza de un sol.
> Las nubes de tormenta se hornean con el cielo (como las otras nubes); los rayos los dibuja el kernel en el tiempo de la escena, así que reproducir no vuelve a hornear el cielo. En la vista los rayos de cada intervalo de 20 s entran de una vez. La lluvia y otros sistemas leen el viento, las ráfagas y la intensidad de la tormenta por la API del clima.
@see sky rain world

## Lluvia {#rain}
@tags lluvia rain mojado charco salpicadura gotera gota escurrir agua techo chapa ondulada fibrocemento clima tormenta easy rain unreal ondas
La lluvia de Tlender, como el Easy Rain de Unreal: gotas cayendo alrededor de la cámara que chocan con las superficies y salpican, el suelo que se moja donde la lluvia llega (bajo un techo sigue seco), charcos donde el agua realmente se junta, agua escurriendo por las rampas y goteando de los bordes (las goteras de un techo ondulado de fibrocemento), ondas en los charcos. En tiempo real en todas las vistas y en el render final.
- Pestaña Mundo > Lluvia: actívela en el encabezado del panel. Preajustes: Llovizna, Lluvia débil, Lluvia moderada, Lluvia fuerte y Tormenta de lluvia (cada uno pone también un cielo de lluvia). También en Agregar > Simulación > Clima.
- Gotas: Intensidad (mm/h), Tamaño de las gotas (las mayores caen más rápido), viento (dirección y velocidad: inclina la lluvia y moja las paredes del lado del viento), Radio de las gotas alrededor de la cámara, Brillo, Largo de las estelas, Salpicaduras y Goteras.
- Superficies: Mojar todos los materiales (todo material se oscurece, brilla y recibe charcos y ondas) o solo los que usan los nodos de la lluvia; Mojado y Tiempo para mojarse, Charcos y Tiempo para llenarse (contados desde el Fotograma inicial), Profundidad de los charcos y Escala del relieve (dónde se forman charcos en suelo plano), Agua escurriendo y Ondas.
- Mapa: la lluvia "ve" la escena desde arriba, en la dirección en que cae, en un mapa de alturas sobre el Área (0: las mallas visibles); de él salen los charcos (las depresiones llenas), el flujo del agua y las goteras (donde mucha agua sale de un borde). Se rehace cuando la escena cambia; Mapa estático solo al pedirlo (Rehacer el mapa).
- Nodos: Información de la lluvia (Mojado, Charco, Flujo de agua, Escurrimiento, Expuesto a la lluvia, Normal con las ondas), Superficie mojada (un color, rugosidad y normal secos pasan a mojados, con la capa de agua: conéctelo al BSDF Principled; el Mojado extra lee el atributo "wetness" de las mallas) y Ondas de la lluvia (la textura de los anillos).
- Materiales: Preajuste > Asfalto bajo la lluvia, Techo de fibrocemento, Hormigón bajo la lluvia y Piso de piedra bajo la lluvia, Vidrio con gotas de lluvia y Pared con gotas de lluvia.
- Con todo moviéndose: mover objetos, animar y reproducir con la lluvia encendida no se traba. El mapa se actualiza solo alrededor de lo que cambió (unos milisegundos); un cambio grande (el Área, el viento, la calle entera) se rehace en segundo plano mientras el mapa de antes sigue valiendo. En Tiempo real y en el viewport renderizado la lluvia se actualiza en cada cuadro sin convertir la escena.
- Mojar y secar con el tiempo: durante la reproducción, lo que entra en la lluvia se moja de a poco (Tiempo para mojarse) y lo que ella deja de alcanzar (un techo que pasa por encima) se seca en Tiempo para secar; las salpicaduras de las gotas dejan puntos mojados que se desvanecen. Editar sin reproducir muestra la escena como si siempre hubiera estado así.
- Gotas en paredes y ventanas: con Mojar todos los materiales, los vidrios y paredes que alcanza la lluvia tienen gotas que se quedan y gotas que escurren por el mundo dejando un rastro (el vidrio se ve a través de ellas). El nodo Gotas de lluvia hace lo mismo en cualquier material, sin la lluvia.
- Objetos que se mueven (Mojado propio): un personaje con armature o algo animado lleva su propio mojado: se moja donde lo alcanza la lluvia (más rápido en una lluvia densa y si es poroso), sale de la lluvia mojado y goteando y se seca de a poco (el Secado del objeto, o el Tiempo para secar de la lluvia; más despacio si es poroso, más rápido mientras se mueve). Las gotas en él se pegan, crecen y escurren con la gravedad y con su aceleración (quien empieza a correr deja las gotas atrás, quien se detiene las lanza hacia adelante), dejando un rastro; las que se sueltan caen. Todo sigue la malla deformada en el mismo cuadro y se simula cuadro a cuadro: saltar en la línea de tiempo simula los cuadros intermedios, volver muestra lo ya hecho. Cada objeto elige (panel Lluvia, el objeto activo): Automático, Mojado propio, Por el mapa o Nunca se moja, y la Porosidad.
- Salpicaduras por la superficie: las coronas toman la forma del suelo y el ángulo de la gota: redondas donde cae recta, estiradas y lanzadas hacia adelante en una rampa o una pared golpeada inclinada, más grandes en el agua (Tamaño de las salpicaduras).
- Campos de fuerza: con Campos de fuerza encendido, la lluvia y la nieve siguen los campos de la escena (viento, turbulencia, vórtice...), integrados a lo largo de la caída.
- Nieve (Tipo: Nieve, o los preajustes Nieve débil, Nieve, Ventisca): copos que caen a ~1 m/s oscilando (Oscilación), llevados por el viento; la nieve se junta en las superficies que alcanza mirando hacia arriba (Acumulación, Tiempo para cubrir, Ángulo máximo, Altura mínima), con Nevar en todos los materiales o con el nodo Shader con nieve. En los objetos que se mueven se junta en sus partes de arriba y cae con una sacudida.
- Nodos Shader mojado y Shader con nieve: ponlos al final de la cadena de shaders (entra el Shader, sale mojado o con nieve, con una salida Máscara); sin la lluvia, el Factor hace el efecto (Vista previa del material).
> Para las goteras de un techo ondulado, modele la ondulación en la malla: el agua corre por los valles y gotea en sus puntas.
@see sky world

## Materiales de simulación {#sim-materials}
@tags agua oceano lago ola espuma tela tejido algodon denim seda terciopelo lana trama tierra suelo barro charco arena grano destello nieve hielo roca corteza arbol hoja nervadura lava grieta mojado humedad ladrillo piedra adoquin fibra magica atributo simulacion
Nodos para los materiales de las simulaciones y de la naturaleza ({key:NODE_ADD} > Shader, Textura y Color). Los shaders están hechos de los BSDF que ya existen (Principled, Vidrio, Brillante, Translúcido, Emisión) con su propia textura y su propio relieve: entradas simples, buenos valores por defecto, la misma imagen en la CPU y en la GPU, y ningún costo en el render de quien no los usa.
| Shader | Qué hace |
|---|---|
| Agua | Vidrio con el IOR del agua (1,333), olas de océano y ondulaciones en el relieve (Escala, Altura, Dirección, Tiempo para animar), espuma en las crestas (Cantidad) o por una máscara (conecte un atributo de espuma). La salida Volumen absorbe por la profundidad; sin ella, el propio vidrio tiñe lo que se ve a través. |
| Agua estilizada | Franjas de color de la poco profunda a la profunda por el ángulo de la vista, espuma en celdas que se mueven con el Tiempo, un brillo de Fresnel. |
| Tela | Algodón, Denim, Seda, Terciopelo o Lana: la trama (tafetán, sarga, satén, cesta) colorea los hilos y da el relieve, la pelusa es el terciopelo del Principled, la seda es anisotrópica, la Translucidez deja pasar la luz. |
| Tierra | Dos colores, piedritas dispersas y Humedad. |
| Barro | Mojado (más oscuro y brillante), charcos lisos donde está más mojado y grietas de placas secas al secarse. |
| Arena | Granos de colores variados, ondulaciones del viento, destellos (granos que son espejos) y Humedad. |
| Nieve | Subsuperficie, relieve suave y destellos. |
| Hielo | Transmisión clara, manchas de escarcha y grietas finas. |
| Roca | Dos colores, estratos y grietas. |
| Corteza de árbol | Fibras y grietas a lo largo del eje del tronco. |
| Hoja | Nervaduras por el mapa UV, translúcida por los dos lados. |
| Lava | Costra oscura sobre grietas incandescentes (cuerpo negro por la Temperatura); el Calor extiende el brillo y el Flujo lo anima. Ilumina el render. |
- Texturas: Ladrillos y Mágica (las de Blender, iguales a Cycles), Trama, Grietas, Piedras, Granos (con la Faceta para los destellos), Océano (olas de cresta aguda; Repetible se repite cada 1 / Escala) y Fibras.
- Mojado (Color): oscurece, alisa y cubre de agua cualquier color: conecte Color, Rugosidad y Recubrimiento a un Principled.
- Atributos de las simulaciones: el nodo Atributo lee por el nombre un atributo de la malla (humedad, espuma, velocidad, edad... escritos por las simulaciones) o un grupo de vértices; Atributo de color lee un atributo de color (vacío: el primero). Conecte el resultado a la Humedad, a la Máscara de la espuma, etc.
- Ajustes preestablecidos: Material > Preestablecido... (grupos Líquidos, Telas, Terreno, Naturaleza y construcción).
- .blend: Ladrillos y Mágica entran y salen; los otros son de Tlender (quedan fuera de la exportación, como el Hair Toon).
@see shader-editor hair-shading world-volumes

## Referencia de nodos {#node-reference}
@tags nodos referencia lista todos explicacion ejemplo shader mundo compositor animgraph entradas salidas
Todos los nodos de todos los editores de nodos de Tlender (Shader, Mundo, Compositor y AnimGraph), dibujados como en el editor y agrupados por categoría. Haz clic en un nodo para abrir la explicación: qué hace, cada entrada, salida y propiedad (con el valor por defecto), consejos y un ejemplo de uso dibujado. En los shaders y texturas aparece la vista previa renderizada del nodo y del resultado del ejemplo.
- Las pestañas eligen el editor; el campo Filtrar nodos busca por el nombre, el nombre de Blender (idname) y las palabras de la explicación.
- La búsqueda del manual también encuentra nodos: aparecen debajo de los temas.
- {key:HELP} con el ratón sobre un nodo en el Editor de shaders, el Compositor o el AnimGraph abre su explicación aquí.
- Haz clic de nuevo en un nodo abierto para cerrarlo; Contraer todos los cierra todos.
> La lista viene de las tablas de nodos del programa: un nodo nuevo aparece solo (su texto está en docs/nodes_pt.md, nodes_en.md y nodes_es.md).
@see shader-editor compositor-nodes animgraph-editor sim-materials world

# Iluminación {#lighting}
Herramientas para quien ilumina escenas: el espacio Lighting, el Editor de luces, colocar luces en superficies, linking, grupos de luces con remezcla en vivo, IES, gobos, portales y rigs listos.

## El espacio Lighting {#lighting-tab}
@tags lighting iluminación espacio luces viewport renderizada exposición color falso heatmap
El espacio Lighting abre una vista 3D grande ya en sombreado Renderizado, el Editor de luces debajo y el Outliner y las Propiedades a la derecha.
- La barra de herramientas de la vista tiene Colocar brillo, Colocar por la normal, Apuntar y Orbitar luz (ver Colocar luces), Luz desde la vista, Apuntar selección y Color falso.
- Color falso cambia la transformación de vista al Color falso de la gestión de color (una escala de exposición) y muestra la leyenda; púlselo de nuevo para volver.
- El panel lateral (N) tiene la pestaña Iluminación con la luz activa: tipo, potencia en la unidad elegida, temperatura, exposición, grupo y linking.
- La viewport renderizada muestra la contribución de cada luz: con Solo activado en alguna luz, solo brillan las que están en solo.
@see light-editor light-placement rendered-viewport color-management

## Editor de luces {#light-editor}
@tags editor de luces tabla light editor mezclador lote solo temperatura kelvin lúmenes lux ev candela unidad
El Editor de luces es una tabla con todas las luces de la escena (también como editor en cualquier área: Editor de luces, en el grupo Datos).
- Columnas: activada, solo, nombre, tipo, color, temperatura en K, intensidad, exposición, tamaño y grupo.
- La intensidad se muestra en la unidad elegida en la cabecera: vatios, lúmenes (683 lm/W), candelas o EV. El valor siempre se guarda en vatios, como en Blender.
- Seleccione varias filas (Ctrl y Shift) y cambiar un campo cambia todas las seleccionadas a la vez.
- El filtro busca por nombre; el botón + añade luces, preajustes y rigs.
- La pestaña Grupos y mezclador lista los grupos de luces con ganancia (exposición), tinte, silencio y solo; la pestaña Linking muestra qué ilumina cada luz y quién hace sombra.
@see light-groups light-linking lighting-tab

## Colocar luces {#light-placement}
@tags brillo highlight difuso diffuse apuntar aim orbitar orbit superficie reflejo colocar luz
Las herramientas de colocación mueven la luz activa haciendo clic en la superficie de un objeto:
- Colocar brillo: la luz va donde aparece el brillo especular en el punto, visto desde la cámara (la vista reflejada por la normal).
- Colocar por la normal: la luz sale a lo largo de la normal del punto, a la misma distancia, y apunta hacia él.
- Apuntar: la luz se queda donde está y apunta al punto (el objetivo se guarda).
- Orbitar luz: arrastrar gira la luz alrededor del objetivo, manteniendo la distancia.
Arrastrar muestra la vista previa; soltar confirma en un paso de deshacer, clic derecho o Esc cancela. Apuntar selección apunta las luces seleccionadas al objeto activo (o al cursor 3D); Luz desde la vista pone la luz activa en el lugar de la vista, mirando hacia donde mira.
@see lighting-tab transform

## Temperatura, unidades y dispersión {#light-temperature}
@tags temperatura kelvin cuerpo negro blackbody exposición normalizar spread dispersión área sombra
- Temperatura: con Usar temperatura, el color de la luz viene del cuerpo negro a la temperatura en K (la curva de Blender, luminancia 1) por el color.
- Exposición: multiplica la potencia por 2^exposición.
- Normalizar (área, puntual con radio, sol): desactivado, la potencia no se divide por el tamaño de la luz (el Normalize de Blender 4.2+).
- Dispersión (luz de área): estrecha el cono de emisión como una rejilla de softbox. El muestreo solo elige la parte de la luz que alcanza el punto, como Cycles.
- Proyectar sombras: desactivado, la luz ilumina a través de todo.
@see lights light-editor

## Light linking y shadow linking {#light-linking}
@tags light linking shadow linking receptores bloqueadores incluir excluir colección sombra
Como en Cycles 4.0+, cada luz (o malla emisiva) puede elegir qué ilumina y qué hace sombra de ella:
- Receptores: una colección. Incluir = la luz solo ilumina sus objetos; Excluir = ilumina todo menos ellos.
- Bloqueadores: una colección. Incluir = solo sus objetos hacen sombra de esta luz; Excluir = todos menos ellos.
- En la pestaña Objeto de la luz (Iluminación) o en Editor de luces > Linking; Iluminar solo la selección y Sombras solo de la selección crean una colección con los objetos seleccionados y la usan.
El kernel guarda hasta 32 combinaciones distintas de linking en la escena; la CPU y la GPU dan la misma imagen.
@see light-editor collections

## Grupos de luces y remezcla {#light-groups}
@tags grupos de luces light groups aov pases remezcla mezclador ganancia tinte en vivo contribución canal
Los grupos de luces (los Light Groups de Cycles) separan la imagen en canales, uno por grupo (o uno por luz), para remezclar después sin renderizar de nuevo:
- Cree los grupos en Editor de luces > Grupos y mezclador y elija el grupo de cada luz (y del mundo).
- Modo del mezclador: Desactivado, Un canal por grupo o Un canal por luz (hasta 16 canales).
- La ganancia en EV, el tinte, el silencio y el solo de cada canal cambian la imagen al instante, en la viewport renderizada y en la ventana de render (F12), sin reiniciar las muestras.
- En vivo (en el espacio Lighting): en la viewport renderizada cada luz es un canal, así que cambiar el color, la potencia o la temperatura de una luz, o encenderla y apagarla, también solo remezcla.
La suma de los canales más el resto (lo que no está en ningún grupo) es la imagen original. La sesión de compositor usa los mismos canales.
@see light-editor rendered-viewport render-output

## IES, gobos y portales {#light-ies}
@tags ies perfil fotométrico gobo cookie máscara ventana persiana hojas portal mundo cielo
- Perfil IES: elija un archivo .ies (LM-63) en la luz puntual, foco o área. La intensidad sigue el perfil (interpolación bicúbica, como Cycles); Normalizar IES divide por el máximo.
- Gobo: una imagen que recorta la luz (foco, área y sol). Hay patrones listos (ventana, persiana, hojas, puntos, anillo, softbox, rayas) o cualquier imagen; escala y rotación.
- Portal: una luz de área marcada como portal no emite: guía las muestras de la luz del mundo por una ventana o una puerta, para interiores con menos ruido.
@see lights world-volumes

## Preajustes y rigs {#light-rigs}
@tags rig tres puntos rembrandt mariposa split loop producto retrato exterior softbox stripbox octabox anillo fresnel ventana práctica sol
Añadir > Luz (y el botón + del espacio Lighting) tiene:
- Preajustes: Softbox, Stripbox, Octabox, Anillo, Fresnel, Ventana, Luz práctica, Sol dorado, Sol del mediodía y Portal del cielo.
- Rigs de estudio, montados alrededor de los objetos seleccionados (o del cursor) y mirando a la vista: Tres puntos, Rembrandt, Mariposa, Split, Loop, Producto, Retrato y Exterior. Cada rig se vuelve una colección, y las luces de cada papel (principal, relleno, contra...) van a su propio grupo de luces.
@see light-groups add-objects

# Render {#render}
Renderizar imágenes y animaciones.

## Motores de render {#render-engines}
@tags ray tracing render x cycles redshift motor gpu cpu
Motor de render (pestaña Render):
- Ray Tracing: path tracing sin sesgo, con las convenciones de Cycles. La referencia de calidad.
- Render X: inspirado en Redshift. Usa una caché de irradiancia para la luz indirecta, muestreo adaptativo y filtro gaussiano: mucho más rápido en interiores, con un pequeño sesgo.
- Tiempo real: inspirado en Unreal Engine 5. Renderiza en milisegundos en la GPU (luz indirecta por caché de radiancia, eliminador de ruido y TSR): para el viewport y renders rápidos.
Ray Tracing y Render X funcionan en la GPU (con ray tracing por hardware) o en la CPU y dan la misma imagen en ambas.
> La primera vez que un tipo de material se renderiza en la GPU, el kernel se compila (aparece "Compilando el kernel de la GPU"). Ocurre en segundo plano y queda guardado: la próxima vez es inmediato.
@see render-settings render-x realtime

## Ajustes de render {#render-settings}
@tags muestras resolucion denoiser exposicion filmic rebotes
En la pestaña Render:
- Dispositivo (GPU o CPU), Muestras y Muestras del viewport.
- Trayectorias de luz: número de rebotes.
- Denoiser (Open Image Denoise): elimina el ruido al final del render.
- Gestión de color: transformación de vista (AgX, Filmic...), aspecto, exposición y gamma (ajustable con la imagen lista).
- Resolución X, Y y el porcentaje (100% como en Blender).
- Película: el filtro de píxel de Cycles (Blackman-Harris de 1,5 px, Gaussiano o Caja) y su ancho; vale para Ray Tracing y Render X.
- Prefiltro del denoiser: Preciso (el predeterminado de Blender: limpia las guías de albedo y normal antes y conserva el detalle de las texturas), Rápido o Ninguno.
- Ventana de render: la rueda hace zoom, el botón central mueve, Inicio ajusta y Numpad 1 muestra a 1:1 (píxeles nítidos).
@see color-management render-output render-x

## Render X {#render-x}
@tags cache irradiancia adaptativo ruido umbral
Ajustes del Render X:
- Muestras mín. y Umbral de ruido: cada píxel deja de muestrear cuando su ruido baja del umbral (0 lo desactiva).
- Caché de irradiancia: Radio de la caché (tamaño de las celdas en pantalla) y Pasadas de la caché (más pasadas, más celdas listas y render más rápido).
La caché se desactiva en escenas con volúmenes.
@see render-engines

## Tiempo real {#realtime}
@tags tiempo real realtime unreal lumen nanite tsr bloom exposicion viewport rapido juego megalights restir texturas virtuales animacion luces ghosting rastro
El motor Tiempo real renderiza la escena entera en pocos milisegundos en la GPU (necesita ray tracing por hardware), inspirado en Unreal Engine 5. Es el motor para el viewport renderizado y para renders rápidos de animación.
- Visibilidad: los triángulos se agrupan en clusters, y la GPU descarta los que están fuera de la pantalla u ocultos detrás de otros (Hi-Z), sin nada en la CPU.
- Materiales: todos los materiales de nodos de la escena en un solo shader, compilado una vez y guardado. Nada se precalcula por escena: abrir un archivo o cambiar un material aparece en el cuadro siguiente.
- Luz directa de todas las luces con sombras por rayos; luz indirecta (iluminación global) por un camino por píxel y una caché de radiancia en el espacio del mundo, como Lumen; los reflejos nítidos y el vidrio siguen el camino.
- Eliminador de ruido temporal y espacial, TSR (una resolución interna menor reconstruida a la de la pantalla, con antialiasing), bloom y exposición automática; la gestión de color (AgX, looks) es la de la escena.
Ajustes (pestaña Render, con el motor Tiempo real):
- Iluminación global, Sombras por ray tracing, Eliminador de ruido en tiempo real.
- Resolución del viewport: 0 = automática (mantiene ~60 FPS); 50–100% fija la resolución interna.
- Cuadros del render final: cuántos cuadros acumulan F12 y cada cuadro de Ctrl+F12 (más: menos ruido).
- Tiempo del render final (1 s): F12 y cada cuadro de Ctrl+F12 dejan de acumular en este tiempo (al menos 8 cuadros, la luz indirecta por bloques de 2x2 y, si hace falta, una resolución interna menor que el TSR reconstruye); 0 = todos los cuadros.
- Rebotes especulares y Rugosidad de los reflejos: hasta dónde sigue el camino por vidrios y espejos antes de usar la caché.
- Bloom, Exposición automática y su velocidad.
- Trazos en pantalla: mientras la vista cambia, el primer rebote de la luz indirecta lee la imagen del cuadro anterior (respuesta inmediata); quieta, la caché toma el relevo.
- MegaLights (Automático: a partir de 9 luces; Desactivado; Siempre) y Candidatas: cada píxel sortea luces, reutiliza las del cuadro anterior y de sus vecinos (ReSTIR) y traza una sola sombra, así que decenas de luces cuestan casi lo mismo que pocas.
- Texturas virtuales y el Pool: las imágenes de 1 megapíxel o más quedan en la RAM y solo los bloques de 128 x 128 que la cámara ve van a la GPU, a un pool de tamaño fijo; un bloque que aún no llegó aparece en una versión reducida.
Escena que se mueve: mover objetos, reproducir la animación (personajes con armature y shape keys se deforman en la GPU, mallas editadas y simuladas por la CPU), mover y cambiar luces, añadir, borrar y ocultar objetos actualizan solo lo que cambió, en el cuadro siguiente, sin convertir la escena de nuevo. Los vectores de movimiento de cada objeto y el historial más corto de lo que se mueve dejan menos rastro. Cambiar materiales, partículas, hair, volúmenes o los ajustes del render convierte la escena de nuevo (segundos en una escena pesada).
> La primera vez, el shader con nodos se compila en segundo plano (hasta 2 minutos); mientras tanto el viewport muestra los materiales simplificados. Después queda guardado.
> Volúmenes, niebla volumétrica, luces volumétricas, profundidad de campo y desenfoque de movimiento: vea Niebla volumétrica y luces volumétricas.
@see render-engines rendered-viewport render-output

## Desenfoque de movimiento {#motion-blur}
@tags motion blur desenfoque movimiento obturador shutter rolling vector pasos
Render > Desenfoque de movimiento (pestaña Render), como el Motion Blur de Blender con las opciones de Cycles:
- Posición: el obturador abre en el fotograma (Inicio), alrededor de él (Centrado, el valor por defecto) o cierra en él (Final).
- Obturador: cuántos fotogramas permanece abierto (0,5 = medio fotograma).
- Pasos de movimiento: posiciones evaluadas a lo largo del obturador (1 = 3 posiciones, 2 = 5, 3 = 7). Más pasos siguen curvas y deformaciones rápidas.
- Curva del obturador: cómo abre y cierra (arrastre los puntos o use los preajustes Suave, Esfera, Raíz, Agudo, Lineal, Máximo).
- Rolling shutter: las filas de la imagen se leen de arriba abajo, como en las cámaras de teléfono; Duración lo mezcla con el desenfoque normal.
- Lectura del sensor (sin el Desenfoque de movimiento): el rolling shutter de la filmación, sin desenfocar. Es el tiempo que tarda el sensor en leer la imagen, en fotogramas, y el Sentido de la lectura (de arriba abajo con el móvil tumbado; por las columnas con el móvil de pie). Cada línea del render ve la escena en el instante en que se leyó, y el 3D encaja en la filmación línea a línea. Importar RealScan y Montar escena del tracking rellenan los dos con los valores de la toma.
Se desenfocan: la cámara, la transformación de los objetos (también los giros: un objeto que gira mantiene su forma) y las deformaciones de la pose (armature, shape keys). Las simulaciones no se evalúan entre fotogramas: los líquidos usan la velocidad de la superficie; los demás objetos simulados quedan nítidos.
- Simulaciones e instancias (apagada por defecto): desenfoca también lo que mueve una simulación o un instanciador. El pelo en una superficie que se mueve (los mechones se rehacen en cada posición del obturador); las partículas, tanto las esferas como los objetos instanciados, por la velocidad de cada una; las instancias de colección, que acompañan al Empty y al objeto; la espuma de los líquidos se queda donde está. En los volúmenes el gas se lee de donde estaba: necesita una rejilla de velocidad, que el humo y el fuego de Tlender dan en el fotograma recién simulado (un fotograma leído de la caché o de un bake sale sin desenfoque) y que los archivos VDB traen como "velocity". En Tiempo real vale para el render final (F12): la escena se convierte de nuevo en el instante de cada fotograma acumulado, lo que hace el F12 más lento.
Funciona en Ray Tracing y Render X, en la GPU y la CPU, en el render final y en el viewport renderizado; para Tiempo real, vea Niebla volumétrica y luces volumétricas.
> Pase Vector: el movimiento de cada píxel en píxeles por fotograma (para el Vector Blur del compositor). Como en Cycles, solo con el desenfoque de movimiento apagado.
@see render-settings render-output

## Niebla volumétrica y luces volumétricas {#volumetrics}
@tags niebla volumetrica fog bruma volumetric light haz god rays luz visible cinema 4d unreal froxels volumenes humo fuego tiempo real dof profundidad desenfoque
La niebla volumétrica (pestaña Mundo > Niebla volumétrica) es un medio que llena la escena, como la Exponential Height Fog con Volumetric Fog de Unreal: dispersa la luz de las lámparas (con sombras: los haces entre las rendijas) y del mundo, y oscurece lo que está lejos. Funciona en Ray Tracing, Render X y Tiempo real.
- Densidad: la extinción por metro en la altura base; Altura y Caída con la altura: la niebla se aclara al subir (0: la misma en toda altura).
- Color (albedo), Anisotropía (positiva: halos alrededor de las luces) y Emisión.
- Inicio y Distancia: sin niebla más cerca que el Inicio ni más lejos que la Distancia, medidos desde la cámara.
- Ruido, Escala del ruido y Viento: jirones que se mueven con el viento.
Luz volumétrica (propiedades de la luz, como las luces visibles de Cinema 4D):
- En la niebla: cuánto de la luz de esta lámpara dispersa la niebla (0 saca la lámpara de la niebla).
- Volumen propio: un haz visible solo de esta luz, sin necesitar niebla: una esfera del Alcance; en un foco, dentro del cono; en una luz de área, delante de ella. Intensidad, Suavidad del borde, Anisotropía, Ruido y Sombras volumétricas (los objetos cortan el haz). Suma luz y no oscurece lo que hay detrás.
En los path tracers la niebla es un medio de verdad (muestreado sin ray marching) y respeta los Rebotes de volumen; los volúmenes propios de las luces usan una muestra equiangular y una sombra por rayo de cámara y de espejos.
En Tiempo real (Render > Volúmenes, niebla, DOF y motion blur):
- Niebla por froxels (celdas alineadas con la vista y reproyectadas en el tiempo, como las de Unreal): Froxels (4, 8 o 16 px), Cortes y Alcance de la niebla (más allá, la niebla sin sombras).
- Volúmenes: objetos Volumen, VDB, humo y fuego de la simulación y mallas con Principled Volume, por ray marching con sombra propia y la luz del mundo. Muestras y Resolución. Hasta 8 volúmenes (los más cercanos a la cámara); cada uno lo iluminan sus 3 luces más fuertes.
- Profundidad de campo: la de la cámara; en el viewport por gather con tiles de círculo de confusión, en el render final por muestras de la lente (como los path tracers).
- Desenfoque de movimiento: el de la escena (Render > Desenfoque de movimiento); en el viewport mientras la animación se reproduce, por tiles de velocidad; en el render final, la escena evaluada en el tiempo de cada fotograma acumulado (como los path tracers).
> La primera vez, el shader de los volúmenes con nodos se compila en segundo plano; mientras tanto los volúmenes usan los valores constantes de los materiales.
@see world realtime motion-blur camera-dof smoke volume-objects

## Viewport renderizado {#rendered-viewport}
@tags renderizado viewport progresivo vista previa
En el sombreado Renderizado, la vista muestra el render de verdad. Cada cambio empieza con píxeles grandes y refina hasta la resolución completa; la imagen anterior queda en pantalla hasta que la nueva tiene una muestra, así nada parpadea al navegar. Mover solo la cámara reaprovecha la escena.
- Las luces (potencia, color, tamaño, lugar, temperatura, linking), los valores de los materiales (colores, rugosidad, la escala de una textura), el color del mundo, los rebotes y el filtro de píxel solo reescriben los datos del render en la GPU: nada se convierte otra vez, ni en una escena pesada. Mover una lámpara, el sol, una cámara o un empty también.
- Un cambio que pide la escena de nuevo (mallas, objetos con geometría, una conexión nueva en un material, el motor) se rehace al momento en una escena ligera; en una pesada, mientras se arrastra un slider o una transformación, la imagen se pone al día cada tanto y otra vez al soltar, y la interfaz no se congela. Cuando rehacerla tarda, aparece la barra de carga.
- Cambiar el tamaño de un área (arrastrar su borde, maximizar) no rehace la escena: solo la imagen.
- Los kernels de la GPU de todos los motores (Ray Tracing, Render X, Tiempo real, Vista previa del material) se compilan al abrir el programa, en segundo plano, y se guardan en el disco: la próxima vez cargan en un instante. Mientras el kernel exacto de una escena compila, se renderiza con un kernel listo que tiene todo lo que usa.
- La resolución viene de Preferencias > Viewport > Calidad > Tamaño del píxel (Automático: cada píxel; 2x en una pantalla con escala de 175% o más). La exposición y la vista de color solo rehacen el tonemap.
@see viewport-shading

## Renderizar imágenes y animaciones {#render-output}
@tags f12 renderizar imagen animacion png secuencia guardar video mp4 ruta salida
| Atajo | Acción |
|---|---|
| {key:RENDER_IMAGE} | Renderiza la imagen por la cámara de la escena. |
| {key:RENDER_VIEW} | Muestra u oculta la ventana del resultado. |
| {key:RENDER_ANIMATION} | Renderiza la animación en el formato de la pestaña Salida: una imagen por fotograma o un video. |
| Propiedades > Render | Los botones Renderizar imagen y Renderizar animación, uno al lado del otro. |
| {key:IME_SAVE_AS} | Con el ratón sobre la ventana del resultado: Guardar imagen, con el formato y sus opciones. |
Esc detiene el render. La pestaña Salida (Propiedades) tiene la resolución, el rango de fotogramas, la ruta y el formato del archivo, como en Blender:
- Ruta: // es la carpeta del archivo .tlend (Documentos en una escena sin guardar); la última secuencia de # se vuelve el número del fotograma (//render/#### = render/0001.png). Sin #, el número va al final.
- El botón ... junto a la ruta elige la carpeta donde se guardan los fotogramas (el prefijo del nombre queda; dentro de la carpeta del .tlend la ruta queda relativa, //...).
- Extensiones de archivo agrega .png, .exr...; con Sobrescribir desactivado se omiten los fotogramas cuyo archivo ya existe.
- Video: //render/ se vuelve render/0001-0250.mp4.
Encima del aviso de la cámara, la pestaña Render dice cuántos cuadros graba la animación y dónde; con salida en imágenes, el botón Grabar un vídeo MP4 cambia el formato (AVI en Android). Desde el menú, Renderizar animación muestra el mismo resumen y pide confirmación (Cancelar o Esc no graba nada); {key:RENDER_ANIMATION} y el botón de la pestaña empiezan directamente. Al terminar, la ventana del resultado muestra la ruta, con Abrir la carpeta en el PC y Guardar una copia (vídeos) en Android.
@see output-formats color-management render-settings

## Formatos de salida {#output-formats}
@tags deep cryptomatte png jpeg exr openexr multicapa tiff bmp targa hdr iris dpx cineon jpeg2000 webp ffmpeg mp4 h264 avi video
Los formatos de imagen de Blender, todos escritos por el propio Tlender:
| Formato | Opciones |
|---|---|
| PNG | BN/RGB/RGBA, 8 o 16 bits, compresión |
| JPEG | BN/RGB, calidad |
| BMP, Targa, Targa Raw, Iris | 8 bits |
| TIFF | 8 o 16 bits; sin compresión, Deflate, LZW, Pack Bits |
| OpenEXR, OpenEXR multicapa | media precisión o float; códecs Ninguno, RLE, ZIPS, ZIP, PIZ |
| Radiance HDR | float (RGBE) |
| DPX, Cineon | 8 a 16 bits (DPX), log (Cineon) |
| JPEG 2000 | JP2 o J2K, 8/12/16 bits; calidad 100 = sin pérdidas |
| WebP | sin pérdidas |
Con OpenEXR u OpenEXR multicapa, **Deep EXR** en Salida graba junto a cada imagen un archivo `_deep.exr`: cada píxel guarda una muestra por objeto que ve, con la profundidad (Z), para unir renders por profundidad y recortar objetos en la composición (Nuke y otros lo leen). Aplanado, el deep da la misma imagen del render. El color de un píxel se reparte entre las muestras por la cobertura (cada objeto aún no tiene su color propio) y los volúmenes entran como una sola muestra.
Con OpenEXR multicapa aparece **Cryptomatte** en Salida: marque Objeto, Material o Asset para grabar en el archivo los pases de ID (cada píxel guarda los objetos que lo cubren, con la cobertura), en el formato abierto que leen Blender y Nuke. Niveles es cuántos objetos guarda cada píxel (6 basta para casi cualquier escena). En el Compositor, el nodo Cryptomatte usa los mismos pases del render. Curvas, pelo, partículas, volúmenes e instancias de colección aún no entran en los pases.
PNG, JPEG, TIFF y los otros de 8-16 bits guardan la imagen como se ve (con la transformación de vista); EXR, HDR, DPX y Cineon guardan los valores lineales de la escena, como Blender.
FFmpeg Video escribe una película: MPEG-4 con H.264 o H.265 (por Media Foundation de Windows) y AVI con Motion JPEG, PNG o sin compresión funcionan siempre; los otros contenedores y códecs (Matroska, WebM, QuickTime, Ogg, AV1, VP9, ProRes...) necesitan un ffmpeg.exe en el PATH. Calidad (sin pérdidas hasta mínima, o tasa de bits constante), velocidad e intervalo de fotogramas clave.
> H.265 necesita las Extensiones de vídeo HEVC de Windows.
@see render-output

## Gestión de color {#color-management}
@tags aces agx filmic khronos pbr neutral raw estandar aspecto contraste punchy exposicion gamma tonemap ocio
Pestaña Render > Gestión de color (también en la ventana del resultado):
- Transformación de vista: AgX (el predeterminado de Blender 4+ y de las escenas nuevas), Filmic, Khronos PBR Neutral, Estándar, Sin procesar, Filmic Log, Color falso, ACES 1.3 y ACES 2.0. Son las de Blender (las LUT de su configuración OCIO), con el mismo resultado. Las dos ACES son las transformaciones de salida oficiales de ACES para monitor sRGB, como en Blender 5: no tienen looks, y los colores muy saturados pueden diferir de Blender en hasta 3 niveles de 255.
- Aspecto: los contrastes de AgX (Punchy, Escala de grises, Contraste muy alto... muy bajo, Contraste base) o de Filmic (para las otras vistas).
- Exposición (en stops, antes de la vista) y Gamma (después).
Cambiar la vista no vuelve a renderizar: solo rehace la imagen mostrada.
@see render-settings rendered-viewport

## Composición {#compositor}
@tags compositing compositor composicion post render posprocesado nodos visor viewer fondo backdrop salida de archivo
La pestaña Compositing es el posrender de Blender: la imagen renderizada pasa por un árbol de nodos de la escena (Capas de render > ... > Salida del grupo) antes de mostrarse y guardarse.
- Abra la pestaña Compositing (un Compositor grande, la línea de tiempo, el Editor de imágenes con el Visor y las Propiedades) y haga clic en Usar nodos: aparece el árbol predeterminado, Capas de render conectada a la Salida del grupo y a un Visor.
- {key:RENDER_IMAGE} renderiza y compone; {key:RENDER_ANIMATION} guarda cada fotograma ya compuesto (y los nodos Salida de archivo guardan sus imágenes). Propiedades > Salida > Posprocesado > Composición lo activa y desactiva.
- Cambiar un valor recalcula solo lo que depende de él (cada nodo guarda su resultado), sin volver a renderizar; el tiempo de la última evaluación está en la cabecera.
- El fondo del Compositor y el Editor de imágenes (Imagen > Visor de la composición) muestran el nodo Visor. Ctrl+Mayús+clic en un nodo conecta su salida al Visor (otra vez: la siguiente salida).
- La edición es la del Editor de shaders: {key:NODE_ADD} añade (Entrada, Salida, Color, Filtro, Recorte, Máscara, Transformación, Utilidades...), Node Wrangler, F2 renombra, N muestra el panel del nodo activo.
- Abrir un .blend (4.2 a 5.x) trae el árbol de composición de la escena; el archivo .tlend lo guarda.
@see compositor-nodes render-output color-management shader-editor

## Nodos de composición {#compositor-nodes}
@tags glare bloom fog glow streaks ghosts color balance lift gamma gain cdl defocus bokeh blur lens distortion vignette denoise keying chroma kuwahara pixelate dilate erode transform crop alpha over curves
Los nodos del compositor de Blender 5.x, con los mismos nombres, entradas y resultados:
| Grupo | Nodos |
|---|---|
| Entrada | Capas de render (Imagen, Alfa, Profundidad, Normal, Albedo, Con ruido, Vector), Imagen, Color, Valor, Imagen de bokeh |
| Salida | Salida del grupo, Compuesto, Visor, Salida de archivo |
| Color | Mezcla, Superposición alfa, Curvas RGB, Balance de color (Lift/Gamma/Gain, ASC-CDL, punto blanco), Tono/Saturación/Valor, Brillo/Contraste, Exposición, Gamma, Invertir, Rampa de color, RGB a B/N, Posterizar, Definir alfa, Mapeo de tonos |
| Filtro | Desenfoque, Desenfoque bokeh, Desenfoque de lente (por profundidad), Destello (Bloom, Fog Glow, Streaks, Ghosts, Estrella, Rayos de sol), Eliminar ruido (OIDN), Filtro, Dilatar/Erosionar, Kuwahara, Pixelar, Desenfoque vectorial |
| Recorte y máscara | Keying, Chroma key, Máscara elíptica, Máscara rectangular |
| Transformación | Transformar, Escala, Mover, Rotar, Recortar, Voltear, Distorsión de lente |
| Utilidades | Matemáticas, Separar/Combinar color, Combinar por profundidad, Alternar, Dividir, Normalizar, Map Range, Clamp |
- Viñeta: Máscara elíptica + Desenfoque, multiplicada sobre la imagen.
- El Desenfoque vectorial usa el pase de vectores cuando el render lo tiene; sin él, la imagen pasa.
@see compositor

## Motion tracking {#motion-tracking}
@tags tracking seguimiento camara tracker match move solver clip pelicula video marcador klt resolver reconstruccion suelo orientacion lente distorsion focal syntheyes pftrack 3dequalizer estabilizacion objeto
El Editor de clip ({key:AREA_TYPE_CLIP}, pestaña Motion Tracking) sigue un video y recrea su cámara, como el Movie Clip Editor de Blender, para que el 3D se mezcle con el video.
- Clip > Abrir clip ({key:CLIP_OPEN}): un video (MP4, MOV, MKV, AVI...) o una secuencia de imágenes. La escena toma los fotogramas, la tasa y la resolución del clip.
- **Todo automático** (en la cabecera): sigue, resuelve la cámara, encuentra el suelo, monta la escena (cámara, clip de fondo, claves), crea el plano del suelo (shadow catcher), reconstruye el entorno, estima la luz y prepara la composición. Corre en segundo plano: el programa sigue libre, la cabecera y el aviso de la esquina muestran la etapa y el progreso, y Cancelar lo detiene. El resultado entra en la escena de una vez (un paso de deshacer). El seguimiento automático, Resolver y Reconstruir la escena también corren en segundo plano.
- Trackers a mano: Ctrl+clic crea un tracker, clic selecciona (Shift suma), arrastrar mueve el marcador (una clave en ese fotograma), arrastrar en el vacío o {key:CLIP_BOX_SELECT} hace una caja. {key:CLIP_TRACK_FORWARD} / {key:CLIP_TRACK_BACKWARD} siguen la selección, {key:CLIP_TRACK_STEP_FWD} / {key:CLIP_TRACK_STEP_BACK} un fotograma, {key:CLIP_CLEAR_AFTER} / {key:CLIP_CLEAR_BEFORE} limpian el camino, {key:CLIP_JOIN} une, {key:CLIP_HIDE} oculta, {key:CLIP_LOCK} bloquea, {key:CLIP_DELETE} borra.
- Seguimiento automático: detecta buenas esquinas (Shi-Tomasi) repartidas por el fotograma y sigue el clip entero con el modelo afín, reponiendo las que se pierden y siguiendo hacia atrás las que nacen después.
- **Seguimiento denso** (pestaña Seguir, junto a Seguimiento automático): en lugar de los trackers con patrón, miles de puntos pequeños (unos 1.500 vivos en una rejilla) seguidos cuadro a cuadro como en RealScan: cada punto va y vuelve (sale si no vuelve a 0,35 px de donde estaba) y se compara con un ancla (el patrón de un cuadro anterior), que quita la deriva. Da una cámara más precisa (en un vídeo sintético, de 0,16% a 0,09% del recorrido solo por la imagen); Resolver tarda más con tantos puntos.
- **Toma de tracking (ARCore)** (Ventana > Toma de tracking (ARCore)...): en Tlender Mobile, Abrir la cámara (ARCore) muestra la calidad en vivo (seguimiento, puntos de ARCore, cuadros por segundo, desenfoque de movimiento, velocidad, brillo; verde bien, naranja regular, rojo mal) y Grabar graba la toma en el formato de RealScan: el vídeo H.264 de la imagen de ARCore, la pose, la lente y el rolling shutter de cada cuadro, el IMU, la profundidad (en los móviles que la tienen) y los planos. Enviar al PC manda la toma por Wi-Fi al PC que esté en Recibir tomas del móvil (misma ventana, en el PC; solo acepta móviles de la red local, muestra la IP de quien envía, rechaza tomas por encima del Límite por toma (8 GB por defecto) y deja de recibir al cerrar la ventana). En el PC, Abrir como clip (o Clip > Abrir clip... y el tomada.json o el vídeo de una toma) pone la lente y el rolling shutter, y Resolver parte de las poses de ARCore: la cámara sale en metros, con la gravedad correcta.
- **Escena de ARCore** (pestaña Escena del editor de clips, en un clip abierto de una toma de ARCore y ya resuelto): el suelo que encontró ARCore define el mundo (el eje hacia arriba, el origen y los metros: 1 unidad = 1 metro); el suelo, las paredes y las mesas se vuelven shadow catchers (Suelo de ARCore, Paredes de ARCore, Mesas de ARCore); y, cuando la toma trae la estimación de luz (luz.bin, como la graba el RealScan), un Sol de ARCore con la dirección, el color y la fuerza de la luz principal y el mundo con el HDRI de ARCore. En Reconstrucción, Profundidad de ARCore (activado) hace la malla con la profundidad de la toma, métrica y densa donde el vídeo tiene poca textura. Todo automático usa el suelo, los planos y la luz de la toma solo.
- El tracker: Lucas-Kanade en pirámide con los modelos de Blender (Loc, Loc y escala, Loc y rot, Loc rot y escala, Afín, Perspectiva), correlación normalizada (se detiene bajo la mínima) y un prepaso para movimientos grandes.
- Resolver ({key:CLIP_SOLVE}): reconstrucción incremental (matriz esencial, triangulación, bundle adjustment) que refina la focal y la distorsión radial; con la focal desconocida (0 mm) el solver la busca. Se detecta una cámara quieta que gira (trípode). El punto de cada tracker es su punto 3D reproyectado: verde por debajo de 0,5 px, cian por debajo de 1, naranja por debajo de 2 y rojo por encima (el error del tracker). Los trackers que derivan salen de la solución solos. El solver empieza por un par de fotogramas y crece fotograma a fotograma hacia atrás y hacia adelante hasta cubrir el clip entero; los fotogramas que no se pueden resolver (pocos trackers, o trackers que no llegan a la parte resuelta) aparecen en Resolver como "Fotogramas sin solución" con el motivo, y la cámara se queda quieta en ellos.
- Cámara quieta o que solo gira: el solver entra en modo trípode (sin paralaje: los puntos no tienen profundidad) y lo dice en el mensaje y en Resolver, con el giro. Si gira menos de 5°, o si el paralaje es demasiado débil para la focal (el barrido de focales da casi el mismo error en todas), la focal no se estima: queda la que tenía el clip (la indicada en Cámara; desconocida sigue desconocida, y el solver usa 35 mm como suposición). Indica la focal del móvil o del objetivo en Cámara, o filma moviendo la cámara.
- Rolling shutter y objetivo (como en el RealScan): el móvil lee el sensor línea a línea, y con la cámara girando cada línea ve la escena en su propio instante. El solver usa el tiempo de lectura del clip (Cámara > rolling shutter, que viene del RealScan) en cada punto, en la línea donde cayó; sin él, el solver prueba tiempos de 8 a 33 ms en los cuatro sentidos de lectura (móvil tumbado: de arriba abajo; de pie: las columnas del vídeo) y se queda con el que encaja claramente mejor, guardado en el clip y dicho en el mensaje (el render usa el mismo, ver el rolling shutter de la filmación). Con el objetivo Brown, el solver usa la distorsión tangencial p1 p2 del clip en cada punto (y refina k1 k2 k3); p1 p2 quedan como están, porque solo con la imagen se confunden con la focal.
- Calidad de la solución (como en el RealScan): el gráfico del error por fotograma queda debajo del clip (Vista > Gráfico del error), una barra por fotograma resuelto, verde por debajo de 0,5 px, cian por debajo de 1, naranja por debajo de 2 y rojo por encima, con la línea de 0,5 px; los fotogramas sin cámara tienen una marca roja y los excluidos un fondo rojo oscuro. Haz clic o arrastra en él para ir al fotograma; Mayús+arrastrar marca el tramo In-Out. Los puntos 3D reproyectados en el clip usan los mismos colores. En Resolver > Calidad de la solución: el peor fotograma, cuántos pasan de 0,5 px, In y Out (o In en el fotograma / Out en el fotograma), **Excluir tramo In-Out** (los fotogramas quedan fuera de la solución y la cámara pasa por ellos interpolada; resuelve de nuevo), Incluir tramo In-Out, Incluir todos los fotogramas, y **Excluir puntos por encima del límite** (oculta los trackers con error medio por encima de N px y resuelve de nuevo; {key:CLIP_REVEAL} los muestra). Los tramos excluidos se guardan en el archivo.
- Objetos: en Resolver > Objetos, un objeto nuevo recibe sus trackers y resuelve su movimiento visto por la cámara.
- Orientación: Automática (como en Blender, Z hacia arriba y el suelo en el plano XY: el "arriba" sale de lo que es horizontal en la filmación, la derecha de la cámara y su camino, y la primera cámara mira al frente, hacia +Y; el suelo, cuando tiene puntos, da el origen y la altura, con la cámara a 1,6 m), o Suelo (3+ trackers seleccionados), Origen, Eje X / Y.
- La cámara montada muestra el video como imagen de fondo sin la distorsión de la lente (Imágenes de fondo > Sin distorsión), en el fotograma correcto, y también en la vista Renderizada (En el renderizado): nítido en la resolución de la vista, detrás del render donde solo hay shadow catchers o nada, después del upscaler y del denoiser.
- La pestaña Escena del panel ({key:CLIP_SIDEBAR}): Montar la escena, Plano del suelo, Reconstruir la escena (una malla densa de las superficies con los colores del video; ver abajo), Luz del video (sol por la dirección de las sombras, cielo como HDRI, grano, desenfoque y balance de color) y Composición.
- Reconstrucción (pestaña Escena > Reconstrucción): mapas de profundidad en fotogramas clave repartidos por la solución, cada uno comparado con vecinos elegidos entre todos los fotogramas resueltos (unos grados de base), por plane sweep con correlación normalizada y agregación semiglobal (las partes lisas heredan la profundidad de alrededor); solo quedan las profundidades que otros mapas confirman (la nube densa), fundidas en una rejilla de distancia (TSDF) con los agujeros pequeños cerrados, la superficie extraída, los pedazos sueltos quitados y los colores mezclados de las vistas que ven cada punto. Calidad (Borrador, Media, Alta, Máxima) llena Fotogramas clave (densidad), Ancho del mapa, Planos de profundidad, Vecinos y Resolución de la malla; Suavizado, Cerrar agujeros, Limpieza de ruido, Vistas que confirman y Correlación mínima ajustan el resto.
@see render-layers compositor

## Capas de render {#render-layers}
@tags view layer capa de render holdout shadow catcher sombra solo la sombra solo los personajes oclusion ao pases composicion tracking
Las capas de render (pestaña Escena del Editor de clip, o el árbol de composición del tracking) separan el render: Todo, Solo los objetos (los personajes sin el suelo), Solo la sombra (la sombra que hacen en el suelo) y Oclusión.
- Objeto > Visibilidad: Shadow catcher (solo recibe sombras: el suelo del video) y Holdout (abre un hueco en el render, lo que está delante en el video).
- Los pases van al nodo Capas de render del compositor: Máscara de los objetos, Máscara del catcher, Sombra y AO.
- El nodo Mezclar con el clip (categoría Clip) pone el render sobre el video: lo distorsiona por la lente del clip, aplica el desenfoque y el grano del video, iguala el color y oscurece el video por la sombra. Los nodos Clip de película, Distorsión de película y Estabilización 2D también están ahí.
@see motion-tracking compositor-nodes
## Recorte en la cámara {#keyplane}
@tags image plane plano de imagen recorte key metraje camara tracking luz sombra reflejo suelo area spline matte composicion card pbr albedo normal roughness metallic moge marigold
El recorte de la rotoscopia (los pins, ver Rotoscopia automática) se convierte en un plano físico delante de la cámara del tracking: la persona filmada entra en la escena 3D, la luz 3D la ilumina, proyecta y recibe sombra, aparece en reflejos, y los objetos 3D pasan por delante o por detrás según la distancia.
- Editor de clip > pestaña Escena > **Recorte en la cámara** (o Resolver > Recorte -> plano en la cámara): elige la máscara y la capa (Todas las capas: la máscara entera) y haz clic en Recorte -> plano en la cámara. El plano queda sujeto a la cámara del tracking (hijo de ella), llena el encuadre y muestra el video del clip de la máscara cuadro a cuadro, sin la distorsión de la lente (como el fondo de la cámara), con el alfa de la máscara.
- **Distancia**: de la cámara a la persona; lo que esté más cerca pasa por delante. La distancia inicial viene del suelo: donde el punto más bajo del recorte (el pie) toca el suelo del tracking (z = 0); **Distancia por el suelo** la calcula de nuevo en el cuadro actual.
- **Sombreado**: Iluminado (Principled: la luz 3D ilumina el metraje, que ya tiene la luz del lugar) o Color del metraje (sin sombreado: la cámara y los reflejos ven los colores del video, la luz no cuenta dos veces). **Recibe sombra** (Color del metraje): las sombras de los objetos 3D oscurecen el video. **Proyecta sombra**: la silueta de la persona hace sombra en los objetos 3D y en el suelo.
- **Áreas fijas en la escena**: Añadir área en el suelo crea una curva cerrada en el suelo (donde la cámara lo ve) que suma al alfa del plano, así el suelo del video también aparece. La curva queda quieta en el mundo y la cámara resuelta la proyecta en cada cuadro; edita los puntos en el viewport 3D (Tab) y usa Encajar el área en el suelo para devolverlos a z = 0. Las áreas no entran en el render.
- El video del plano es la imagen "keyplane:<objeto>" del material (Textura de imagen); la Salida del material tiene la propiedad Emisión (Ilumina la escena, Solo se ve, Solo se ve, con sombra), que cualquier material puede usar.
- **Mapas PBR** (Iluminado por la escena): el recorte se vuelve un material de verdad, con Albedo (el color sin la luz del metraje), Normal (la dirección de la superficie en cada píxel), Rugosidad y Metálico. En Mapas PBR elige los motores: Normal = MoGe-2 (descargado en Preferencias > IA > Modelos del recorte; también en el móvil) o Propio (la silueta inflada); Materiales (el albedo y el material) = Marigold (solo en el PC: ejecuta tools/fetch_marigold.ps1, que descarga los pesos oficiales y los exporta, e instala la carpeta en Preferencias > IA) o Propio (la imagen dividida por la luz estimada en las normales, con Rugosidad y Metálico constantes). El metálico de Marigold es opcional (Metálico de Marigold): confunde plástico brillante con metal, así que por defecto se usa el valor Metálico. Elige la Carpeta, el intervalo (Inicio, Fin, Cada N fotogramas: los del medio usan los mapas del último generado) y haz clic en Generar mapas PBR: cada fotograma graba f<fotograma>_albedo/_normal/_roughness/_metallic.png (16 bits; También en EXR) y el plano pasa a Iluminado por la escena (mapas PBR), un Principled con los mapas (la normal por un Mapa normal, con la Fuerza de la normal) y el alfa de la máscara, que las luces 3D vuelven a iluminar.
- El archivo .tlend guarda el plano y las áreas (v104) y la carpeta de los mapas PBR (v105).
@see roto-auto motion-tracking render-layers
## Rotoscopia {#rotoscoping}
@tags roto rotoscopia mascara mask spline bezier b-spline pluma feather capa mezcla keyframe forma punto rastreo planar mocha silhouette nuke roto brush homografia clip video corner pin
El editor Rotoscopia (pestaña Rotoscoping) dibuja máscaras sobre un clip: elija en la cabecera un video, una secuencia de imágenes o una imagen (Abrir), y la máscara sigue el fotograma de la línea de tiempo. Las máscaras son las de Blender (Mask), con lo que Silhouette, Mocha y el Roto de Nuke añaden. {key:ROTO_SIDEBAR} abre el panel lateral (pestañas Recortar, Máscara, Forma y Rastreo; abre en Recortar).
- Herramientas (barra a la izquierda): Seleccionar ({key:ROTO_TOOL_SELECT}), Dibujar Bézier ({key:ROTO_TOOL_BEZIER}: los clics añaden puntos, arrastrar tira de las asas, clic en el primer punto cierra la forma, Enter o clic derecho la termina abierta), Dibujar B-spline ({key:ROTO_TOOL_BSPLINE}: puntos de control de una curva suave), Pluma ({key:ROTO_TOOL_FEATHER}: arrastre desde un punto hacia fuera o hacia dentro) y Automática ({key:ROTO_TOOL_AUTO}).
- Seleccionar: clic en un punto (Shift suma), arrastrar mueve; arrastrar en el vacío hace una caja (Shift suma, Ctrl quita; {key:ROTO_BOX_SELECT}); Ctrl+clic sobre una forma inserta un punto sin cambiar la curva, lejos de ella añade un punto a la forma activa; Shift+arrastrar un punto seleccionado ajusta su pluma (como en Blender). Los puntos seleccionados muestran sus asas: arrastrar un asa la deja Alineada.
- {key:ROTO_GRAB} / {key:ROTO_ROTATE} / {key:ROTO_SCALE} transforman la selección (clic o Enter confirma, clic derecho o Esc cancela); {key:ROTO_FEATHER_SCALE} escala la pluma; {key:ROTO_DELETE} elimina; {key:ROTO_CYCLIC} cierra o abre la forma; {key:ROTO_HANDLE_TYPE} cambia el tipo de asa (Libre, Automática, Vector, Alineada); {key:ROTO_SELECT_ALL} / {key:ROTO_DESELECT_ALL} / {key:ROTO_SELECT_INVERT} / {key:ROTO_SELECT_LINKED} seleccionan.
- Pluma variable: cada punto tiene su anchura (positiva suaviza hacia fuera, negativa hacia dentro), interpolada suavemente a lo largo de la curva; la Caída de la capa (Suave, Esfera, Raíz, Cuadrado inverso, Aguda, Lineal, Constante) da la forma del degradado.
- Animación: {key:ROTO_KEY_SHAPE} graba el keyframe de la forma (todos los puntos de la capa activa), {key:ROTO_KEY_POINTS} solo de los puntos seleccionados, {key:ROTO_KEY_CLEAR} lo borra. Un punto animado graba la key solo al editarlo. Las keys interpolan suaves (Catmull-Rom); el pie muestra los keyframes de la capa, los fotogramas rastreados (azul) y las máscaras automáticas (verde), y arrastrar en él cambia de fotograma.
- Capas (pestaña Máscara): formas o automática, con opacidad, mezcla (Unir sumar, Unir restar, Sumar, Restar, Aclarar, Oscurecer, Multiplicar, Reemplazar, Diferencia, como en Blender), Invertir, Agujeros (las formas de la capa que se superponen abren un agujero), color, visible en la vista y en el render, bloquear.
- Visualización ({key:ROTO_OVERLAY}): solo los contornos, los contornos con la máscara coloreada encima, o la máscara en blanco y negro.
- Rastreo planar (menú Rastrear, pestaña Rastreo): {key:ROTO_TRACK_FWD} sigue hacia delante el plano dentro de las formas de la capa activa (como Mocha), {key:ROTO_TRACK_BACK} hacia atrás, {key:ROTO_TRACK_STEP} un fotograma. Cada fotograma recibe una homografía (perspectiva, rotación, escala, posición) y las formas de la capa la siguen; los cambios de luz y las oclusiones parciales se toleran, y cada fotograma se comprueba contra el fotograma de referencia para no deslizarse. Corrija la forma en un fotograma y rastree de nuevo desde ahí. Referencia aquí cambia el fotograma en que se guardan las formas sin moverlas.
- Composición: el nodo Máscara (Añadir > Máscara en el Compositor) elige la máscara y la rasteriza al tamaño del render (o a un tamaño fijo), con pluma y desenfoque de movimiento (muestras y obturador). Conecte un nodo Imagen con el clip y use Fijar alfa o Mezcla con la máscara como factor.
- Exportar (Recortar > Usar el recorte, o pestaña Máscara > Exportar; Elegir la carpeta... abre el navegador; el predeterminado es el recorte RGBA en PNG de 16 bits): la máscara en PNG de 8 o 16 bits u OpenEXR (float), un archivo por fotograma del intervalo de la máscara (# se vuelve el número del fotograma).
- El archivo .tlend guarda las máscaras (v81); las máscaras automáticas van a un archivo .tlroto al lado.
@see roto-auto compositor-nodes

## Rotoscopia automática {#roto-auto}
@tags automatica roto brush segmentacion grabcut propagar flujo optico matting cabello sam varita objeto seleccionar recorte key pin pins trimap vitmatte alfa sin pantalla verde
La herramienta Recortar con pines ({key:ROTO_TOOL_AUTO}, la predeterminada del editor) recorta un objeto sola, como el Roto Brush de After Effects:
- **Recortar** (el panel lateral abre en él) lleva en cinco pasos, cada uno marcado cuando está hecho, y la línea arriba de la vista dice el siguiente: 1. **Vídeo**: Abrir vídeo... (crea la máscara, la capa automática y elige los pines); 2. **Marcar el objeto**: haga clic en el objeto (el botón derecho marca el fondo o borra el pin bajo el ratón; Objeto / Fondo elige lo que marca el clic, en el móvil también en la barra de herramientas), Tamaño del pin, Borrar los pines de este cuadro; una caja nueva cambia solo la caja, los pines se quedan; 3. **Propagar por el vídeo** (<< y >>, con cuántos cuadros ya están recortados); 4. **Calidad**: Rápida (solo la segmentación y el borde suave), Buena (el borde fino con ViTMatte-S, la predeterminada) o Máxima (con ViTMatte-B); si falta el modelo, el aviso dice cuál, con Descargar y Usar la Rápida; 5. **Usar el recorte**: Exportar el recorte y el Recorte en la cámara (el plano sujeto a la cámara, el mismo panel del Editor de clip). Avanzado guarda la segmentación, el borde fino y los ajustes; Forma a partir del recorte convierte en forma animada.
- Arrastre una caja alrededor del objeto: la máscara del fotograma se calcula al momento (en una capa automática, creada si falta). Haga clic en el objeto para incluir una parte que quedó fuera; Ctrl+clic (o Alt+clic) marca el fondo. También se puede empezar solo con clics, sin la caja.
- {key:ROTO_AUTO_FWD} propaga la máscara hacia delante hasta el final del intervalo de la máscara, {key:ROTO_AUTO_BACK} hacia atrás; la barra de progreso permite cancelar (Esc). Corrija un fotograma con más clics y propague de nuevo desde ahí.
- Cómo funciona (sin descargar modelos): GrabCut con corte de grafo (modelos de color del objeto y del fondo) a una resolución de trabajo y de nuevo a resolución completa cerca del borde; el borde se vuelve un alfa suave mediante un filtro guiado por la imagen (cabello, pelo, desenfoque); de un fotograma al otro, el flujo óptico lleva la máscara y un corte de grafo en una franja alrededor de ella encuentra el borde nuevo.
- Con SAM 2 (Meta, un modelo de segmentación de video) instalado, él hace la segmentación y la propagación: sigue el objeto por la memoria de los fotogramas anteriores (forma, color, qué es el objeto), atraviesa oclusiones (el fotograma donde el objeto desaparece queda vacío y vuelve cuando el objeto reaparece) y el borde pasa por el mismo filtro de bordes suaves. Un fotograma más adelante con una caja o clics nuevos se vuelve otra referencia (corrección). Funciona en la GPU (DirectML, cualquier tarjeta con DirectX 12) o en la CPU; se carga una vez (unos segundos).
- Recortar > Avanzado > Segmentación: Automático (SAM 2 cuando está instalado, si no el camino propio), SAM 2 o Propio. La línea de abajo dice el modelo y dónde funciona, o lo que falta. Los archivos (ONNX Runtime, DirectML y el modelo, ~220 MB) vienen del script tools/fetch_sam2.ps1 y quedan en la carpeta sam2 junto al programa.
- Recortar > Avanzado (los campos del camino propio solo aparecen cuando se usa): resolución de trabajo, iteraciones, suavidad del borde, peso del fotograma anterior, las franjas de búsqueda y de refinado, el radio y el detalle de los bordes suaves.
- **Pins** (el key sin pantalla verde): cada clic es un círculo que incluye todo lo que hay dentro (botón derecho o Ctrl+clic: excluye, el fondo; en el móvil, Objeto / Fondo en la barra de herramientas); cuenta el círculo entero, no solo el centro. Ctrl+rueda del ratón cambia el radio (del pin bajo el ratón, o de los siguientes; también en Radio del pin), arrastrar un pin lo mueve y Mayús+clic lo borra; el fotograma se calcula de nuevo al momento.
- **Borde fino** (Recortar > Calidad; Avanzado > Borde fino): después de la segmentación, una franja de incertidumbre (trimap) alrededor del borde, estrecha en un borde limpio y ancha donde hay cabello, pelo o donde la segmentación quedó en duda, y dentro de ella el alfa continuo, guardado en 16 bits. Automático usa ViTMatte (una red de matting, Apache 2.0) cuando está instalado, si no el camino propio (los colores del objeto y del fondo llevados a la franja y el filtro guiado); Desactivado deja el borde suave de antes. ViTMatte (~100 MB; el B, de alta calidad, ~370 MB) se descarga con el botón de la pestaña o en Preferencias > IA > Modelos del recorte (key), solo de la fuente oficial y verificado por el SHA-256; en el móvil el recorte usa el camino propio. En Calidad: el ancho de la franja y el alcance del detalle.
- Convertir en forma animada transforma las máscaras en una forma Bézier con keyframes en cada fotograma (los puntos emparejados de un fotograma al otro), para ajustarla a mano como cualquier forma.
@see rotoscoping

# Rigging {#rigging}
Armatures, influencias y restricciones: todo lo que necesita un personaje para moverse.

## Armatures {#armatures}
@tags armature esqueleto huesos anadir rig
{key:ADD_MENU} > Armature crea una armature con un hueso en el cursor 3D. Una armature es un objeto con huesos; cada hueso tiene cabeza, cola y alabeo.
En Modo Objeto, la pestaña Datos de la armature tiene: posición de pose o de reposo, mostrar como Octaédrico, Varilla o B-Bone, nombres, ejes, "Delante" y las Colecciones de huesos.
@see bones-edit pose-mode skinning

## Editar huesos {#bones-edit}
@tags extruir hueso modo edicion armature conectado alabeo
Con la armature activa, {key:TOGGLE_EDIT} entra en su Modo Edición:
| Atajo | Acción |
|---|---|
| {key:EXTRUDE} | Extruye un hueso nuevo desde la cola seleccionada. |
| {key:ADD_MENU} | Añade un hueso en el cursor. |
| {key:DELETE} | Borra los huesos seleccionados. |
| {key:BONE_PARENT_SET} | Define el hueso padre (conectado o manteniendo el desplazamiento). |
| {key:BONE_PARENT_CLEAR} | Quita el hueso padre. |
| {key:GRAB} / {key:ROTATE} / {key:SCALE} | Mueve articulaciones; rotar gira el alabeo. |
Usa nombres terminados en .L y .R (Brazo.L, Brazo.R): las herramientas de espejo (pegar reflejado, seleccionar espejo) usan esos nombres. Renombrar un hueso renombra los grupos de vértices y las restricciones que lo usan.
@see armatures pose-mode mirror

## Skinning {#skinning}
@tags influencias automaticas deformar malla ctrl p armature modificador envolvente
Para que la malla siga a la armature: selecciona la malla, después la armature (activa), y pulsa {key:PARENT_SET} > Deformar con armature:
- Con grupos vacíos: crea un grupo por hueso, sin influencias.
- Con influencias de envolvente: según la envolvente de cada hueso.
- Con influencias automáticas: el método "heat" de Blender. Las piezas sueltas (ojos, botones) van al hueso más cercano y las influencias suman 1 en cada vértice.
En mallas grandes las influencias automáticas se calculan en segundo plano: un aviso en la esquina inferior derecha muestra el progreso y permite cancelar. La malla recibe el modificador Armature (pestaña Modificadores).
Si la malla está activa en lugar de la armature, las opciones de deformar aparecen desactivadas con el aviso del orden. Si fallan los pesos automáticos, la barra de estado dice el motivo (ningún hueso con Deformar, malla sin vértices).
@see weight-paint vertex-groups parenting rig-performance

## Grupos de vértices {#vertex-groups}
@tags grupo vertices influencia asignar quitar
Pestaña Datos > Grupos de vértices de una malla. Cada hueso de deformación usa el grupo con su nombre.
- Búsqueda por nombre, doble clic para renombrar, un menú para quitar vértices y borrar todos los grupos.
- En Modo Edición: Asignar y Quitar (los vértices seleccionados, con la influencia elegida), Seleccionar y Deseleccionar.
- El número de vértices de cada grupo aparece en la lista.
@see weight-paint skinning

## Pintura de influencias {#weight-paint}
@tags weight paint pincel influencia peso pintar
Con la malla deformada activa, {key:MODE_POSE_TOGGLE} abre la rueda de modos (Pintura de influencias). Los colores van del azul (0) al rojo (1).
- Arrastra para pintar en el grupo activo. Modos del pincel: Mix, Add, Subtract y Blur.
- {key:BRUSH_RADIUS} cambia el radio y {key:BRUSH_STRENGTH} la fuerza (mueve el ratón y haz clic).
- Ctrl + clic en un hueso selecciona el hueso y su grupo.
- Ctrl + clic derecho toma la influencia de la superficie.
- Normalizar automáticamente mantiene la suma en 1 entre los huesos de deformación; Solo frente pinta solo los vértices orientados a la vista.
- Pesos (en la cabecera): Limitar total deja cada vértice con sus mayores pesos (hasta el límite, 4 por defecto) y Normalizar todo hace que los pesos sumen 1; activa Solo grupos de huesos de deformación para no tocar los demás grupos.
La deformación se actualiza al instante: pinta con el personaje en pose para ver el resultado.
- Menú Pesos (en el encabezado de la vista, junto a Ver), como en Blender, sobre el grupo activo: Normalizar todo, Normalizar (el mayor peso pasa a 1), Reflejar (al otro lado de X, en el grupo de nombre reflejado .L / .R), Invertir, Limpiar (quita los pesos hasta el límite), Cuantizar, Niveles (desplazamiento y ganancia), Suavizar, Limitar total, Definir peso (el del pincel en todos los vértices) y Pesos automáticos por los huesos. Cada elemento es un paso de deshacer; los mismos comandos existen por nombre (`paint.weight_normalize`, `paint.weight_mirror`...).
@see vertex-groups pose-mode

## Lip sync {#lip-sync}
@tags lip sync labial voz visema fonema doblaje boca guion portugués
Pestaña Datos de la malla de la cara > Lip sync. La frase grabada y su texto pasan a ser keys en las shape keys de la boca. Es el único motor de lip sync del programa y funciona en portugués de Brasil.
- Sonido de la voz: el archivo de audio de la frase (hasta 2 minutos; una frase cada vez da el mejor resultado). Texto de la frase: lo que se dice, como está en el guion. Escribe los números con letras; las comas y los puntos marcan las pausas.
- Fotograma inicial: el fotograma de la escena en el que empieza el sonido (el mismo de la tira de sonido en el secuenciador). Fuerza multiplica la apertura.
- Generar keys de los visemas: el texto pasa a fonemas por las reglas de pronunciación, los fonemas se colocan en el sonido (el programa mide el sonido cada 10 ms y encuentra dónde cabe cada fonema, aprendiendo de la propia grabación) y cada fonema pasa a su forma de boca (visema).
- Las keys son keyframes comunes en el valor de las shape keys, en la capa de animación activa: aparecen en la Dope Sheet y en el Graph Editor y se pueden mover, borrar y ajustar como cualquier animación.
- En qué shape keys: en las de visema de la malla, si las hay (viseme_PP, viseme_FF, viseme_DD, viseme_kk, viseme_CH, viseme_SS, viseme_nn, viseme_RR, viseme_aa, viseme_E, viseme_ih, viseme_oh, viseme_ou); si no, en las shapes ARKit de la cara (jawOpen, mouthPucker, mouthFunnel...), cada visema como una mezcla de ellas; sin ninguna de las dos, las claves de visema se crean vacías para que modeles la boca de cada una, y las keys ya quedan en ellas.
- Los labios que deben cerrarse (p, b, m, f, v) ya están cerrados cuando empieza el sonido; las vocales se abren más cuando la voz es más fuerte.
El alineamiento se midió contra los tiempos de una voz sintética de Windows en portugués (error medio de 33 ms al inicio de cada fonema); con voz grabada, ruido o música de fondo el error puede ser mayor.
@see shape-keys pose-correctives

## Captura en vivo {#live-capture}
@tags captura en vivo mocap cara cuerpo vmc osc arkit 52 formas webcam móvil rastreador toma grabar latencia retarget
Ventana > Captura en vivo... Recibe el protocolo VMC (mensajes OSC por UDP), lo que envían los rastreadores de cara y de cuerpo: VSeeFace, XR Animator, Warudo y las apps de móvil que hablan VMC. La cara llega como las 52 formas de ARKit (jawOpen, eyeBlinkLeft...) y el cuerpo como huesos humanoides.
- Puerto UDP (39539, el habitual de VMC) y Conectar: solo entonces se abre el puerto. En el rastreador, envíe a la IP de este ordenador y ese puerto. Desconectar cierra el puerto.
- Con el primer paquete con cuerpo aparece el objeto "Captura en vivo": el esqueleto de quien envía, en pose T, con la definición de personaje.
- Personaje (cuerpo): un esqueleto con definición de personaje (Pose y movimiento); sigue en vivo por el retarget por roles. Cara: una malla con shape keys con los nombres de ARKit; los valores siguen en vivo.
- Grabar guarda cada fotograma que llega; Detener y crear claves hace claves comunes en una capa de animación nueva, desde el fotograma actual: en el esqueleto de origen, en el personaje y en las shape keys de la cara. Deshacer vuelve.
- El retardo mostrado es la parte de Tlender, de la llegada del paquete hasta la pose; el retardo del rastreador y de la red no entra.
- Tlender no rastrea la imagen de la webcam por sí solo: use un rastreador que envíe VMC.
@see lip-sync retarget

## Correctivas por pose {#pose-correctives}
@tags correctiva pose corrective shape key pose interpolator rbf esculpir en la pose codo hombro
Pestaña Datos de una malla > Correctivas por pose. Una correctiva es una shape key que arregla la deformación en una pose (el codo que se afina, el hombro que se hunde) y solo debe activarse en esa pose.
- Esculpir en la pose: pon el personaje en la pose y, en Modo Objeto con su malla activa, usa Copia para esculpir en la pose. La copia (nombre.pose) es la malla como está ahora, con la pose, las shape keys y los modificadores aplicados. Esculpe o edita en ella cómo debe quedar la pose, sin crear ni borrar vértices.
- Aplicar como correctiva: selecciona la copia esculpida, por último el personaje (activo), todavía en la misma pose. La diferencia pasa a ser una shape key del personaje. Como la clave actúa antes del modificador Armature, el programa deshace la deformación de la pose en cada vértice: con la clave en 1 en esa pose la malla queda igual a la esculpida (también con Preservar volumen).
- Interpolador de pose: enlaza claves con poses. Nuevo interpolador de pose, después Añadir el hueso activo para cada hueso cuya rotación define la pose (el antebrazo para el codo; hasta 8 huesos). Pose neutra guarda la pose en la que nada debe activarse (el reposo). Pose de la clave activa guarda la pose de ahora para la shape key activa.
- En cada fotograma el programa compara la rotación de esos huesos con las poses guardadas (funciones de base radial): cada clave vale 1 en su pose y 0 en las otras, y pasa suave entre ellas. Doblar hacia el otro lado o en otro eje no activa la correctiva.
- Radio: hasta dónde alrededor de la pose la clave queda activa. El número junto a cada pose es su valor ahora. La flecha actualiza la pose con los huesos como están.
- Si el personaje ya tiene un interpolador con huesos, Aplicar como correctiva guarda la pose para la clave nueva (y crea la pose neutra de reposo, si no hay).
El interpolador escribe el valor de las claves que controla; las claves fuera de él siguen con sus keys y drivers.
@see shape-keys weight-layers

## Capas de pesos {#weight-layers}
@tags capas de pesos skin layers skinning bloquear grupo transferir pesos copiar pesos voxel bind geodesic espejar
Pestaña Datos de una malla > Capas de pesos. Sin activar nada, los pesos funcionan como siempre.
- Usar capas: los pesos actuales pasan a la capa Base. Cada capa tiene sus pesos, un interruptor, una opacidad y una máscara opcional. Las capas de arriba cubren a las de abajo donde tienen peso: una capa con peso 1 en un vértice toma el vértice entero; con peso 0,4, quedan 0,6 para las capas de abajo; sin peso, se ve la de abajo. Los grupos de vértices guardan siempre el resultado (lo que deforma, lo que va al archivo y a los exportadores).
- La lista muestra primero la capa de arriba. Haz clic para elegir la capa activa, doble clic para renombrar; al lado, la opacidad. Los botones crean una capa vacía encima de la activa, quitan, duplican y mueven.
- El pincel de la Pintura de influencias y todo el menú Pesos (Espejar, Suavizar, Normalizar, Limpiar, Niveles, Limitar total, Pesos automáticos) actúan sobre la capa activa. Espejar en una capa crea en ella el grupo del otro lado, sin tocar las otras.
- Máscara de la capa activa: Del grupo activo (la capa solo actúa donde ese grupo tiene peso), De la selección (solo en los vértices seleccionados) o Sin máscara. Una capa con máscara aparece con [M] en la lista.
- Desactivar Usar capas lo aplana todo: las capas desaparecen y los grupos conservan el resultado.
- Bloquear grupo (el candado junto a la lista de Grupos de vértices): el pincel y las herramientas de pesos no tocan un grupo bloqueado; con Normalizar automáticamente, los otros grupos solo llenan lo que el bloqueado deja.
- Transferir desde la otra malla: con dos mallas seleccionadas, los pesos de la otra pasan a la activa por el punto más cercano de su superficie, con los grupos emparejados por nombre (los que faltan se crean). Sirve para pasar los pesos de un cuerpo a su ropa o a otra resolución de la malla.
- Copiar vértice y Pegar en los seleccionados (Modo Edición): con un solo vértice seleccionado, Copiar guarda sus pesos; Pegar da esos pesos a los vértices seleccionados.
- Voxel bind por los huesos (también en Pesos, en la cabecera de la Pintura de influencias, y en Definir padre > Con voxel bind): rehace los pesos midiendo la distancia de cada hueso por dentro de la malla, en una rejilla de vóxeles. Un hueso no alcanza una superficie que solo ve a través del vacío: la otra pierna, el brazo apoyado en el cuerpo. Resolución de los vóxeles (64 por defecto; más vóxeles separan partes más cercanas), Caída y Máximo de influencias. En una malla abierta solo se usa la cáscara.
Si la malla gana o pierde vértices (Modo Edición), los grupos la siguen como siempre y las capas se rehacen como una sola capa Base con el resultado.
@see vertex-groups weight-paint

## Pintura de vértices {#vertex-paint}
@tags vertex paint color vertice atributo de color pintar pincel color attribute
Con una malla activa, {key:MODE_POSE_TOGGLE} abre la rueda de modos (Modo Pintura de vértices). El pincel pinta el atributo de color activo de la malla (Propiedades > Datos de la malla > Atributos de color); sin ninguno, el modo crea "Color", blanco en las esquinas.
- Herramientas: Dibujar (modos Mezclar, Añadir, Restar, Multiplicar, Aclarar, Oscurecer, Borrar alfa, Añadir alfa), Desenfocar, Promedio y Difuminar.
- {key:BRUSH_RADIUS} cambia el radio y {key:BRUSH_STRENGTH} la fuerza; {key:PAINT_SAMPLE} o Ctrl + clic derecho toma el color de la superficie; {key:VPAINT_SET_COLOR} rellena todo con el color.
- Solo frente pinta solo lo que mira a la vista; Máscara de caras pinta solo las caras seleccionadas en Modo Edición; Acumular suma los toques del mismo trazo.
- Los colores llegan a los materiales por el nodo Atributo de color (vacío: el atributo activo) y se ven en Sólido > Color > Atributo, en la Vista previa del material y en el render. Los modificadores (Mirror, Subdivision, Solidify...) llevan los colores.
- Los atributos de color de los archivos .blend (pintados en el Vertex Paint de Blender) entran al importar.
@see viewport-shading modifiers blend-materials

## Modo Pose {#pose-mode}
@tags pose huesos animar rotar posar
Con la armature activa, {key:MODE_POSE_TOGGLE} abre la rueda de modos con el Modo Pose; en Modo Pose vuelve al Modo Objeto (en Modo Edición, {key:TOGGLE_EDIT} vuelve a Pose).
- El clic selecciona huesos; los alambres de los huesos se ven a través de la malla.
- {key:GRAB}, {key:ROTATE}, {key:SCALE}: solo se transforman los huesos sin un ancestro seleccionado.
- {key:CLEAR_LOCATION} / {key:CLEAR_ROTATION} / {key:CLEAR_SCALE} vuelven al reposo.
- {key:POSE_INSERT_KEY} inserta claves, {key:POSE_DELETE_KEY} las quita, {key:POSE_KEY_MENU} abre el menú de inserción.
- Los Bloqueos de transformación (pestaña Hueso) impiden que un eje cambie.
@see keyframes pose-tools bone-constraints bone-display mirror mesh-pick

## Restricciones de hueso {#bone-constraints}
@tags restriccion ik copiar limitar damped track stretch constraint polo cadena child of hijo armature transformacion action volumen distancia espacio
Pestaña Restricciones de hueso (en Modo Pose, para el hueso activo) > Añadir restricción de hueso:
| Restricción | Qué hace |
|---|---|
| Inverse Kinematics | La cadena (Longitud de la cadena, 2 por defecto) alcanza el objetivo; el Objetivo del polo y el Ángulo del polo orientan la rodilla o el codo. |
| Spline IK | La cadena sigue una curva que pasa por los huesos de control (columna, cuello, cola). |
| Copy Location / Rotation / Scale / Transforms | Copia del objetivo, por eje, con desplazamiento opcional. |
| Child Of | El objetivo pasa a ser un padre: Definir inverso deja el hueso donde está y desde ahí sigue al objetivo (el cambio de espacio). Canales de ubicación, rotación y escala a elegir. |
| Armature | Varios huesos padre con peso (el promedio de sus deformaciones, como en un vértice). |
| Transformation | Mapea un rango de un canal del objetivo (ubicación, rotación o escala) en un rango de un canal del dueño. |
| Action | Un canal del objetivo elige un fotograma de una action, cuya pose se mezcla con la del hueso. |
| Damped Track / Track To / Locked Track | Apunta un eje al objetivo (Track To con un eje hacia arriba; Locked Track gira solo alrededor del eje bloqueado). |
| Stretch To | Apunta y se estira hasta el objetivo, conservando el volumen. |
| Limit Location / Rotation / Scale | Limita por eje (nacen sin límites; activa cada eje). |
| Limit Distance | Mantiene al dueño dentro, fuera o en la superficie de una esfera alrededor del objetivo. |
| Maintain Volume | Los otros dos ejes escalan al revés que el eje libre. |
- El objetivo puede ser un hueso de esta armature, de otra armature o un objeto (Objeto objetivo).
- Espacio del dueño y Espacio del objetivo, como en Blender: Mundo, Pose, Local con padre y Local. Las restricciones nuevas nacen con los valores de Blender; los límites nacen en Local.
- Cada restricción tiene Influencia (con botón de clave, y puede tener driver), se puede desactivar y reordenar.
- Inverse Kinematics tiene dos solvers: Standard, el de Blender (por defecto, y con el que se importan los archivos .blend: el polo gira la cadena para que los ejes X/Z del hueso raíz, por el Ángulo del polo, apunten a él; Iteraciones 500; Posición y Rotación con pesos), y FABRIK, el anterior de Tlender (polo por la flexión de la cadena; los archivos antiguos abren con él). Con Standard, la pestaña Hueso > Cinemática inversa de cada hueso de la cadena tiene Bloquear IK por eje, Rigidez, Limitar (mínimo y máximo) y Estiramiento IK (un hueso solo se estira con Estirar activado en la restricción y Estiramiento IK por encima de cero), como en Blender. Una cadena perfectamente recta no se dobla sin polo (como en Blender).
- La pila funciona como la de los modificadores: Añadir restricción de hueso abre el menú agrupado de Blender (Transformación, Seguimiento, Relación, con búsqueda); cada panel tiene la flecha, el icono del tipo, el nombre editable, el ojo (activar/desactivar), el menú (Aplicar, Duplicar, Copiar, Copiar a seleccionados, Mover al primero/último, Eliminar), la X y el asa de puntos a la derecha para arrastrar el panel a otro lugar de la pila. La Influencia queda al final del panel, como en Blender, y la cabecera se pone roja cuando falta el objetivo.
- Con el ratón sobre un panel: {key:MOD_APPLY} aplica (el efecto pasa a los canales del hueso y la restricción se va), {key:PROPS_CON_DUPLICATE} duplica, {key:MOD_DELETE} elimina, {key:MOD_COPY} copia y {key:MOD_PASTE} pega (en otro hueso u objeto).
@see ik-fk object-constraints spline-ik drivers rig-evaluation pose-mode

## Restricciones de objeto {#object-constraints}
@tags restriccion objeto child of hijo cambio de espacio copiar rastrear limitar
Pestaña Restricciones de objeto (el icono debajo de Modificadores) > Añadir restricción de objeto: los mismos tipos de las restricciones de hueso que sirven para objetos enteros (Child Of, Copy, Transformation, Action, Track To, Locked Track, Damped Track, Stretch To, los límites, Limit Distance y Maintain Volume).
- El objetivo es un objeto o un hueso de una armature (elija la armature en Objeto objetivo y luego el hueso).
- Espacios: Mundo o Local (respecto al padre).
- Un accesorio que cambia de mano: Child Of de la mano derecha y Child Of de la izquierda, alternando las influencias con claves o drivers, y Definir inverso en cada cambio.
- Los paneles son los mismos de las restricciones de hueso: menú Añadir agrupado, ojo, menú (Aplicar, Duplicar, Copiar, Copiar a seleccionados, Mover), X, arrastrar por el asa y los atajos sobre el panel. Copiar a seleccionados copia a los objetos seleccionados.
@see bone-constraints parenting

## Spline IK {#spline-ik}
@tags spline ik curva columna cuello cola controles twist volumen
Restricción en el último hueso de una cadena (columna, cuello, cola). En lugar de un objeto curva, la curva es una Bézier que pasa por la cabeza de los huesos de control de la lista (de la raíz a la punta, hasta 8).
- Longitud de la cadena: cuántos huesos, de la punta hacia arriba.
- Tangentes y twist de los controles: el eje Y de cada control da la dirección de la curva, y girar un control en Y tuerce la cadena poco a poco. Desactivado, la curva pasa suavemente por los controles, sin twist.
- Modo de escala Y: Ajustar a la curva (los huesos se estiran para cubrir la curva), Ninguna u Original del hueso. Divisiones iguales reparte la curva por igual.
- Modo de escala X/Z: Ninguna, Original del hueso, Inversa o Preservar volumen (el hueso se adelgaza al estirarse).
- Los controles normalmente no deforman y son hijos de un hueso raíz; la cadena de deformación es hija de ellos o de la raíz.
@see bone-constraints rig-evaluation

## Propiedades personalizadas {#custom-properties}
@tags propiedad personalizada custom property ik fk switch cambio control animador
Propiedades con nombre en objetos y huesos, como las de Blender: Propiedades > Objeto (o Hueso, en Modo Pose) > Propiedades personalizadas > Nueva propiedad.
- Tipo decimal, entero o booleano; valor por defecto, mín./máx. (el valor queda limitado a ellos), mín./máx. suaves (el rango del deslizador) y descripción (aparece en la ayuda). El engranaje edita, la X quita.
- Son animables: claves como las de cualquier canal (con el autokey, cambiar el valor graba una clave).
- Sirven de control para el animador: un driver lee la propiedad y mueve la influencia de una restricción (cambio IK/FK, cambio de espacio) o un canal.
- El panel lateral de la vista ({key:SIDEBAR}) muestra las propiedades de los huesos seleccionados en Modo Pose (y las del objeto), para que el animador las use sin abrir las pestañas.
- Los nombres con0, con1... son de las influencias de las restricciones.
@see drivers ik-fk keyframes

## Drivers {#drivers}
@tags driver variable propiedad transformacion distancia rotacion correctivo
Un driver calcula el valor de un canal a partir de otros, como en Blender (sin Python). Clic derecho en cualquier campo animable (ubicación, rotación, escala de objetos y huesos, influencia de restricción, peso del Armature, propiedad personalizada):
- Añadir driver (todos los ejes o uno), Quitar driver, Abrir en el editor de drivers.
- Copiar como nuevo driver y luego Pegar driver en otro campo: el segundo campo sigue al primero.
- Los campos con driver se ven morados.
- Escribir # y una expresión en el campo (#frame, #frame/24, #sin(frame/10)) crea un driver de expresión en él (vea Campos numéricos y cuentas).
El editor está en el Editor de gráficos, modo Drivers: la lista a la izquierda y, a la derecha, el tipo (Promedio, Suma, Mínimo, Máximo o Expresión), las variables y la curva.
| Variable | Lee |
|---|---|
| Propiedad única | Un canal o propiedad de un objeto o hueso (el valor como está en las claves). |
| Canal de transformación | Ubicación, rotación (Euler XYZ, cuaternión o swing y twist Y) o escala, en espacio Mundo, Transformación (los canales), Local o Pose. |
| Diferencia de rotación | El ángulo entre las rotaciones de dos objetivos. |
| Distancia | La distancia entre dos objetivos. |
Mapear por la curva: la curva del driver lleva el valor de las variables (x) al resultado (y); Ctrl+clic añade puntos. Los errores (canal que no existe, expresión no válida) se ven en rojo y el canal queda como estaba.
@see driver-expressions custom-properties rig-evaluation

## Expresiones de driver {#driver-expressions}
@tags expresion formula python operador funcion frame pi error
El tipo Expresión acepta las "expresiones simples" de Blender, compiladas una vez (no se lee texto en cada fotograma):
- Números, los nombres de las variables, frame (el fotograma actual), pi, True y False.
- Operadores con la precedencia de Python: ** (antes del menos unario: -2 ** 2 = -4), * / // %, + -, comparaciones encadenadas (a < b < c), not, and, or y a if cond else b.
- Funciones: min, max, abs, floor, ceil, trunc, int, round, sqrt, pow, exp, log, sin, cos, tan, asin, acos, atan, atan2, radians, degrees, fmod, sign, clamp(x, mín, máx), lerp(a, b, t) y smoothstep(a, b, x).
- El error muestra la columna: "Variable desconocida 'x' (columna 3)". Una división por cero en la rama elegida es un error; en la otra rama de un if, no (1 / x if x else 0 funciona).
@see drivers

## Orden de evaluación y ciclos {#rig-evaluation}
@tags orden evaluacion dependencia ciclo circular rendimiento grafo
Objetos, huesos y drivers se evalúan en un solo orden, calculado cuando cambia la estructura del rig (padres, objetivos, polos, cadenas, drivers) y guardado. Una cadena de IK o Spline IK se evalúa de una vez.
- Solo se vuelve a evaluar lo que cambió: mover un control reevalúa ese control y lo que depende de él; sin cambios, no se calcula nada.
- Los drivers que solo leen propiedades se evalúan primero, en lote.
- Una dependencia circular (dos huesos que se siguen, drivers que se leen entre sí) no bloquea: aparece en rojo en la pestaña Restricciones de hueso, el editor de drivers y el panel lateral, y el ciclo se corta.
@see bone-constraints drivers tips

## IK y FK {#ik-fk}
@tags ik fk cambiar switch visual aplicar
Pestaña Hueso > Herramientas de pose:
- IK a FK: la pose resuelta por la IK pasa a los canales de los huesos y la IK se desactiva.
- FK a IK: el objetivo de la IK va a la punta de la cadena y la IK se activa.
- Aplicar transformación visual: la pose con las restricciones pasa a los canales de los huesos seleccionados.
Para cambiar IK/FK a mitad de la animación, pon claves en la Influencia de la restricción.
@see bone-constraints bake

## Visualización de los huesos {#bone-display}
@tags color forma control coleccion ocultar huesos personalizada widget rigify alambre tema
- Pestaña Hueso > Visualización en el viewport: Color del hueso y, en Modo Pose, Color del hueso en pose (como en Blender 4: uno de los 20 temas o Personalizado, con los colores normal, seleccionado y activo; fuera del Modo Edición el color de la pose gana al del hueso).
- Forma de control: las formas listas de Tlender (círculo, cuadrado, rombo, flechas...), con Tamaño de la forma y "Solo la forma".
- Forma personalizada (la de Blender): Objeto elige una malla o un vacío que se dibuja en lugar del hueso en los Modos Pose y Objeto. El objeto suele estar oculto y se dibuja igual (los widgets de Rigify). Sustituir transformación dibuja la forma en la pose de otro hueso; Traslación, Rotación y Escala la desplazan; "Escalar a la longitud del hueso" mide la forma por la longitud del hueso; Alambre dibuja solo las aristas (si no, las caras sólidas con el contorno); Ancho del alambre engrosa las líneas.
- Las mallas solo de aristas (aristas sueltas) sirven de forma y se dibujan como alambres.
- Las formas también sirven para hacer clic: el hueso se selecciona por su forma dibujada (por las líneas y, en las sólidas, por las caras).
- Simetrizar usa el objeto reflejado (WGT-mano.L para WGT-mano.R) cuando existe; renombrar el objeto lleva las formas consigo y borrarlo quita la forma de los huesos.
- Colecciones de huesos (pestaña Datos de la armature): agrupa huesos y muestra u oculta cada colección.
- En Modo Pose: {key:POSE_HIDE} oculta los seleccionados, {key:POSE_HIDE_OTHERS} oculta los demás, {key:POSE_UNHIDE} muestra todos.
@see armatures picker bbones import-export

## Bendy Bones {#bbones}
@tags b-bone bbone curvar segmentos curva ease manija columna brazo torsion mapeo
Un hueso con más de 1 segmento es un Bendy Bone (B-Bone): se curva a lo largo de una Bézier de la cabeza a la cola y la malla se deforma con él, segmento por segmento. Mantiene lisas columnas, brazos, colas y bocas con pocos huesos de control.
- Pestaña Hueso > Bendy Bones: Segmentos (1 a 32), Tamaño de visualización, Mapeo de vértices (Recto o Curvo, para huesos muy curvos) y la forma.
- La forma tiene Curva de entrada/salida X y Z, Alabeo de entrada/salida, Escala de entrada/salida (X y Z engrosan, Y cambia el largo de los segmentos), Ease de entrada/salida y las opciones Heredar alabeo del final y Escala en el ease.
- En Modo Edición estos valores son los de reposo; en Modo Pose son los de pose, sumados a los de reposo (las escalas multiplican). Los de pose aceptan keyframes (Insertar keyframe de la forma, o autokey).
- Manijas: Automática usa el padre conectado (inicio) y el hijo conectado (final), como una cadena lisa. Absoluta, Relativa y Tangente usan un hueso de manija elegido; "Usar escala" multiplica la escala y el ease por la escala local de la manija.
- Armature > Mostrar como B-Bone dibuja una caja por segmento, ya curvada en la pose y en Modo Edición; el clic selecciona por la forma curvada. Las formas de control de un B-Bone siguen la curva.
- {key:POSE_BBONE_SIZE} en Modo Pose (y {key:BONE_BBONE_SIZE} en Modo Edición) cambia el tamaño de visualización de los huesos seleccionados.
> Los valores, las matrices de los segmentos y la deformación son los mismos de Blender. La posición de cada vértice en el hueso queda en caché: en cada fotograma solo se mezclan los dos segmentos vecinos.
@see bone-display skinning pose-mode

## Simetría X (espejo) {#mirror}
@tags espejo simetria simetrizar x mirror izquierda derecha l r nombres automaticos invertir extruir bifurcado relativo
Los huesos forman pares por el nombre: "Brazo.L" y "Brazo.R" (también _L/_R, -L/-R, Left/Right). Los huesos sin lado en el nombre (Columna, Cabeza) son centrales y no tienen par. Con una armature en Modo Edición o Pose, el botón de espejo en la esquina superior derecha de la cabecera de la vista activa la simetría X; la flecha de al lado abre las opciones.
En Modo Edición (Espejo X de la armature, {key:ARM_MIRROR_X}):
- {key:GRAB}, {key:ROTATE}, {key:SCALE} y los manipuladores mueven también el hueso del otro lado, con el giro invertido. Si se mueven los dos lados, manda el hueso activo.
- {key:EXTRUDE} extruye los dos lados; {key:BONE_EXTRUDE_FORKED} (Extruir bifurcado) crea un par "_L"/"_R" desde cualquier punta, incluso con el espejo apagado.
- {key:ADD_MENU} fuera del eje X crea un par "Bone.L"/"Bone.R"; {key:DELETE} elimina los pares juntos; {key:BONE_PARENT_SET} y {key:BONE_PARENT_CLEAR} valen para el par (el reflejo del hijo va bajo el reflejo del padre, o bajo el mismo padre central); renombrar un hueso renombra su par.
- Los campos Cabeza, Cola y Giro de la pestaña Hueso también actualizan el par.
En Modo Pose (Espejo X de la pose, {key:POSE_MIRROR_X}):
- Transformar un hueso da la pose reflejada a su par en el mismo movimiento (un paso de deshacer). {key:POSE_INSERT_KEY}, el autokey y {key:CLEAR_LOCATION}/{key:CLEAR_ROTATION}/{key:CLEAR_SCALE} valen para los dos.
- Relativo: el par recibe solo el cambio, desde la pose que ya tenía (útil cuando los lados no son iguales).
- La cuenta es exacta aunque los reposos del par no sean imágenes reflejadas (el mismo giro en los dos, por ejemplo): el espejo pasa por el reposo de cada hueso.
Herramientas (menú Armature, menú Pose y la flecha del botón):
| Herramienta | Qué hace |
|---|---|
| Simetrizar ({key:ARM_SYMMETRIZE}) | Crea o actualiza el lado opuesto de los huesos seleccionados: posición, giro, padre, conexión, deformación, restricciones (objetivos y polos reflejados, límites invertidos, ángulo del polo), forma, color, colecciones y bloqueos. Con los dos lados seleccionados copia de -X a +X. |
| Nombres automáticos Izquierda/Derecha | Añade .L (lado +X) o .R (lado -X) a los huesos seleccionados, por la cabeza (por la cola si la cabeza está en el eje). |
| Invertir nombres | Los seleccionados cambian .L por .R; los grupos de vértices y las curvas de animación los siguen. |
> En Tlender el personaje mira hacia -Y, como en Blender: el lado +X es su izquierda.
@see bones-edit pose-mode mirror-animation pose-tools

## Superposiciones de huesos {#bone-overlays}
@tags superposicion overlay huesos encima frente rayos x atenuar fade geometria transparente
La sección Huesos del popover Superposiciones (el botón con dos círculos en la esquina superior derecha del viewport) tiene las superposiciones de huesos, por vista 3D:
- Mostrar huesos: desactivado, las armatures desaparecen de la vista y no reciben clics (en el Modo Edición de la armature siguen apareciendo).
- Huesos sobre la malla: los huesos se ven a través de las mallas, con las partes ocultas más transparentes (Opacidad oculta), y ganan el clic, como el "Al frente" de cada armature, pero sin cambiar el rig. Vale en los modos Objeto, Pose, Pintura de pesos y Edición de la armature.
- Atenuar geometría: en Modo Pose, las mallas se atenúan hacia el fondo y los huesos destacan.
> El "Al frente" de la pestaña Datos de la armature sigue existiendo: dibuja los huesos enteros encima, en todas las vistas.
@see viewport-overlays bone-display mesh-pick pose-mode

## Selección por malla {#mesh-pick}
@tags seleccionar malla clic cuerpo control hueso picking rig animador resaltado region detectar
En Modo Pose, hacer clic en la malla selecciona el hueso de control que mueve esa parte del cuerpo, sin buscar el hueso.
- Al pasar el ratón, la región del hueso se resalta en azul.
- Shift + clic añade a la selección; hacer clic de nuevo en el mismo punto pasa al siguiente hueso que mueve esa cara.
- Si hay un hueso visible bajo el ratón (delante de la malla, o con Al frente / Huesos sobre la malla activados), gana el hueso.
- Arrastrar la región con la herramienta Mover, Rotar o Escalar selecciona el control y ya lo transforma.
- El botón de malla en la cabecera del Modo Pose (o {key:POSE_MESH_PICK}) activa y desactiva la selección por malla para el animador.
### Preparar el rig
En la pestaña Datos de la armature, panel Selección por malla:
- Seleccionar huesos haciendo clic en la malla: activa la función en este rig (se guarda en el archivo).
- Cada cara va al hueso de deformación de mayor peso sumado en sus vértices; las mallas hijas de un hueso van enteras a él.
- Hueso de control: el hueso que selecciona un clic en la región de cada hueso de deformación ("(él mismo)" selecciona el propio hueso).
- Detectar controles: sigue Copy Transforms, Copy Rotation, Child Of y los padres que no deforman (DEF > MCH > CTRL) y rellena los controles.
- Para corregir una región a mano: en el Modo Edición de la malla, selecciona las caras y, en la pestaña Datos de la malla, elige el hueso y haz clic en Asignar (Automático devuelve las caras al peso).
@see bone-overlays pose-mode skinning bone-constraints

## Rendimiento del rig {#rig-performance}
@tags lento lag rapido gpu skinning profiler verificar rig validador influencias limite proxy animador fps pesado
Los rigs grandes y las mallas pesadas funcionan sin trabarse:
- Skinning en la GPU: la viewport deforma las mallas en la tarjeta gráfica y solo las matrices de los huesos suben en cada fotograma. La copia deformada en la CPU (selección por la malla, render, pintura) se calcula solo cuando algo la pide. Preferencias > Viewport > Deformación por armature la enciende y apaga y elige las influencias por vértice (4, 8 o todas).
- En la GPU cada vértice sigue solo sus mayores pesos, renormalizados; el render y la selección usan todos. Verificar rig señala los vértices por encima del límite.
- El rig se reevalúa solo donde algo cambió: quieto, no se rehace nada; mover un control rehace solo lo que depende de él, y la malla solo se vuelve a deformar cuando cambia un hueso de deformación. Con varios personajes, la reproducción evalúa el grafo en paralelo.
### Profiler del rig
Pestaña Datos de la armature > Profiler del rig: con el panel abierto, se mide cada hueso (FK), restricción y driver. La lista muestra los más caros primero (ms por evaluación y cuántas veces se ejecutó); haz clic en una fila para seleccionar el hueso o abrir el driver. Reiniciar vuelve a empezar la medición.
### Verificar rig
Pestaña Datos de la armature > Verificar rig busca: ciclos de dependencia, restricciones sin objetivo, drivers con error, controles deformando la malla, huesos de deformación sin pesos, escala no uniforme en huesos de deformación, vértices por encima del límite de influencias, pesos que no suman 1 y grupos sin hueso de deformación.
- Errores en rojo, avisos en amarillo. Haz clic en el elemento para seleccionar el hueso, abrir el driver o seleccionar los vértices.
- Corregir (y Corregir todo): limita y normaliza los pesos, quita la deformación de controles y de huesos sin pesos, elimina grupos sin hueso. Cada corrección es un paso de deshacer.
### Para el animador
En el botón de huesos de la cabecera de la vista, Al animar:
- Malla completa, Malla reducida (cerca de 1/8 de los triángulos) o Solo los huesos: lo que esta vista muestra de las mallas deformadas durante la reproducción y las transformaciones en el Modo Pose.
- Omitir deformación al arrastrar: las mallas quedan quietas mientras arrastras huesos y se actualizan al soltar.
@see skinning weight-paint rig-evaluation bone-overlays preferences

## Física de los huesos {#bone-dynamics}
@tags dinamica huesos jiggle muelle spring wiggle capa pelo cola cadena colision capsula balanceo inercia fisica rig
Los huesos con Dinámica (pestaña Simulación del hueso, junto a Restricciones de hueso) se balancean solos: la cola del hueso se simula en el mundo mientras la cabeza sigue al padre, como los Wiggle Bones y Spring Magic. Úsala en capas, pelo, colas, orejas, antenas y cadenas.
- Rigidez lleva el hueso de vuelta a la pose animada (1 sigue la animación, 0 cuelga suelto como una cadena); Amortiguación y Resistencia del aire quitan la velocidad; Gravedad y Viento (campos de fuerza) empujan; Límite de ángulo es el cono alrededor de la dirección animada.
- Inercia: 1 guarda el movimiento en el mundo, así que cuando el personaje anda, salta o gira la capa se retrasa y se balancea; 0 sigue al padre rígido.
- Colisión: cada hueso dinámico es una cápsula (Radio). Colisionar con huesos choca con las cápsulas de los otros huesos (los que ya se tocan en reposo, como el padre, se ignoran); Obstáculo da una cápsula a un hueso sin dinámica (cuerpo, piernas, cabeza). Colisionar con mallas choca con el propio cuerpo (las mallas que la armature deforma, incluso cuando la capa es la misma malla que el cuerpo: cada cadena ignora los triángulos con peso de sus huesos) y con los objetos con Colisión.
- Preajuste: Suave, Capa, Pelo, Cola, Antena (muelle) y Cadena pesada, en los huesos seleccionados.
- Propiedades > Física, con la armature activa: Física de los huesos la activa en los huesos seleccionados y muestra Subpasos (más = más estable), Iteraciones de colisión, Gravedad, Viento, Escala de tiempo, con qué colisiona, el Margen, el Peso ignorado, Mostrar cápsulas, los preajustes y la lista de huesos dinámicos.
- Caché y bake como las otras simulaciones: cada fotograma reproducido queda en la caché (reproducir, volver y saltar dan la misma pose), Bake congela el intervalo. Un salto muy grande (teletransporte) reinicia la cadena en la pose animada, y nada explota: un hueso nunca se mueve más de medio largo por subpaso y guarda su largo.
> Las restricciones en huesos dinámicos (menos en el primero de cada cadena) no se aplican: la simulación parte de las curvas del hueso sobre el padre.
@see bone-simulation muscles-fat rig-performance collision force-fields rigid-bodies

## Músculos y grasa {#muscles-fat}
@tags musculo grasa tejido blando jiggle flexion biceps senos barriga flacido atleta volumen deslizamiento piel ziva
El modificador Muscles & Fat (Deformar, después del Armature; o Propiedades > Física > Músculos y grasa en la malla) hace músculos que se hinchan al flexionar y grasa que se balancea, con los huesos de la armature. Corre en la GPU junto con el skinning.
- Cada hueso de deformación tiene Músculo y grasa en la pestaña Simulación del hueso. Músculo: Volumen (cuánto se hincha contraído), Flexión (cuánto lo contrae el hueso hijo al doblarse hacia el lado del músculo), Activación (tensión sin doblar, animable: Insertar keyframe de la activación, o I con el ratón encima), Preservar volumen (estirado adelgaza, contraído se acorta), Deslizamiento de la piel, Centro, Largo, Lado (alrededor del hueso) y Apertura.
- Grasa: Balanceo, Frecuencia (alta es firme, baja es blanda), Amortiguación, Caída (cuánto cae cuando el cuerpo se acuesta o se pone boca abajo), Desplazamiento máximo, y la región: Centro, Radio y Separación hacia el lado. La grasa se retrasa cuando el hueso acelera, se pasa del punto y se asienta.
- Preajustes: Atleta, Grasa, Flácido, Senos, Barriga y Solo músculo, en los huesos seleccionados (o en todos los que deforman). El modificador tiene los factores generales (Músculos, Grasa, Deslizamiento de la piel), los Subpasos de la grasa y Mostrar regiones.
- La grasa se simula con caché y bake como las otras simulaciones.
@see bone-dynamics skinning rig-performance

## Simulación del hueso {#bone-simulation}
@tags simulacion hueso jiggle resorte grasa barriga pecho cadena cola pelo cuerda orejas antena colgante pendiente bolso colisionador influencia animated capa bake claves copiar espejo
La pestaña Simulación del hueso (Propiedades, junto a Hueso y Restricciones de hueso) muestra la simulación del hueso activo. Cada hueso tiene la suya: huesos distintos del mismo rig simulan cosas distintas a la vez.
- Simula: Ninguna, Resorte (jiggle), Cadena dinámica, Colgante o Solo colisionador. El Resorte pone también la cabeza del hueso en un resorte alrededor de la cabeza animada (Frecuencia, Amortiguación del resorte, Alcance, Caída): se retrasa, se pasa y se asienta, para grasa, barriga y pecho. La Cadena y el Colgante simulan la cola con la cabeza fija al padre (cola, pelo, cuerda, orejas, antena; pendiente, bolso, colgante). Solo colisionador da al hueso una cápsula que empuja a los demás.
- Preajuste: los del tipo elegido (Resorte: Grasa, Barriga, Pecho, Resorte firme; Cadena: Suave, Cola, Pelo, Cuerda, Orejas, Antena, Capa, Cadena pesada; Colgante: Pendiente, Bolso, Dije). Movimiento, Colisión (con el cuerpo y los colisionadores) y Límite de ángulo como en Física de los huesos; Músculo y grasa está en la misma pestaña.
- Copiar la física: Copiar / Pegar / Pegar reflejado, Copiar a los seleccionados (el Copy to Selected de Blender: del hueso activo a los otros seleccionados; con También en los espejos X el par .L/.R de cada uno recibe los ajustes reflejados) y Al lado reflejado. Elige Todo, Solo la simulación o Solo músculo y grasa. La influencia de cada hueso no se copia (es de la animación).
- Capas: Animated es la base, las claves. La simulación corre encima: la pose animada es el objetivo y el reposo de los resortes. Simular la enciende y apaga sin tocar las claves; Influencia (animable: I encima o el botón de clave) mezcla animada y simulada en toda la armature, y cada hueso tiene la suya (Influencia, animable, arriba). El ojo de la Simulación, o Solo Animated, muestra solo las claves para animar con calma (la caché se guarda).
- Bake a claves: simula el rango de la escena desde el primer fotograma y graba la pose de los huesos simulados (y de los que están debajo) como claves en una capa de animación nueva ("Simulación: <armature>", Override en cuaterniones); Animated no cambia y el solucionador queda apagado. El peso de la capa es la influencia del bake; Deshacer bake borra la capa y vuelve a simular. Las claves ya guardan la pose después de las restricciones: las restricciones de esos huesos no se suman de nuevo encima de ellas (con la capa a medio peso valen la mitad; con la capa apagada, enteras, como en la Animated).
- La simulación recomienza desde la pose animada en el primer fotograma de la escena; reproducir, arrastrar la línea de tiempo o saltar dan siempre las mismas poses (caché por fotograma). Reiniciar olvida la caché. Solucionador (armature) tiene los subpasos, la gravedad, las colisiones y la caché.
- Los spring bones de VRM (.vrm y glTF con VRMC_springBone) entran como Cadena dinámica y salen de vuelta con el exportador glTF (vea glTF 2.0).
@see bone-dynamics muscles-fat anim-layers mirror import-gltf

## Auto-rig: meta-rig y Generar rig {#autorig}
@tags autorig auto rig rigify mgear meta-rig metarig modulo generar regenerar guia humano cuadrupedo brazo pierna columna dedo cola ojo
El auto-rig arma un rig completo a partir de un esqueleto guía, el meta-rig, como el Rigify de Blender y el mGear de Maya.
- Añadir > Esqueleto trae meta-rigs listos: Humano, Humano simple, Cuadrúpedo, Brazo, Pierna, Columna, Cola / tentáculo, Huesos básicos, Cara y Humano con cara (vea Rig facial). Ajusta los huesos al personaje en el Modo Edición (el espejo X ayuda).
- Cada hueso puede tener un módulo (pestaña Hueso > Módulo del rig). El módulo cubre el hueso y su cadena de hijos conectados; los huesos sin módulo se vuelven controles simples.
| Módulo | Qué genera |
|---|---|
| Columna | Torso, cadera y pecho en el pivote, un Spline IK por ellos, controles FK (IK_FK cambia), B-Bones. |
| Cuello y cabeza | Controles FK; Isolate deja la cabeza seguir la raíz en lugar del cuello. |
| Brazo / Pierna | IK/FK con snap, polo, IK elástico con límite (IK_Stretch), cambio de espacio, torsión por B-Bones o huesos de torsión; la pierna tiene giro del pie (Roll, Heel, Tip, Ball). |
| Dedo | FK con Curl (dobla todo el dedo); IK opcional. |
| Cola / tentáculo | FK y un Spline IK por tres controles. |
| Hueso simple | Un control y su hueso DEF. |
| Ojo / mira | El ojo mira un objetivo, bajo un objetivo común ("eyes"). |
- En el Modo Edición del meta-rig, el viewport pinta cada cadena del color de su módulo con su nombre y muestra avisos: cadena demasiado corta, alabeo que no sigue el pliegue (Corregir alabeo lo arregla), codo o rodilla rectos sin polo deducible.
- Generar rig: pestaña Datos del esqueleto (panel Auto-rig) o los menús Objeto / Esqueleto / Pose. Crea el esqueleto "RIG-<meta-rig>" con controles (sin prefijo), DEF- (los que deforman) y MCH- (mecanismo), colecciones por módulo y lado ("Brazo.L (IK)", "Dedos", "Torso"...), colores por lado y formas de control. El lado R se genera del L con Simetrizar.
- Los huesos DEF hacen el papel de los ORG de Rigify: mezclan IK y FK y en ellos se sujetan los módulos hijos (un hueso menos por hueso del meta-rig). Cada MCH tiene un motivo (la lista está en el código).
- Regenerar mantiene el objeto del rig: las mallas siguen ligadas (modificador y padres), los grupos de los huesos DEF guardan los pesos, las actions de los controles guardan las keys (por los nombres), y se mantienen la pose, los valores de las propiedades y los botones del selector que moviste. Sin cambios, no se reemplaza nada.
- Después de generar: selecciona la malla, luego el rig, y {key:PARENT_SET} > Con pesos automáticos. La selección por malla ya viene activada con los controles correctos.
> Los módulos con Spline IK (columna, cola) ponen las articulaciones DEF en divisiones iguales de la curva: con las proporciones del meta-rig la pose de reposo no sería exacta.
@see autorig-animator mirror bbones mesh-pick drivers skinning

## Auto-rig: herramientas del animador {#autorig-animator}
@tags ik fk snap cambio de espacio space switch curl rodar pie roll estirar stretch aislar selector panel n sidebar rig
En un rig generado, el panel lateral ({key:SIDEBAR}, Modo Pose) muestra las opciones del módulo de los controles seleccionados.
- IK / FK: 0 es IK, 1 es FK (animable). IK -> FK pone los controles FK en la pose actual y pasa a FK; FK -> IK pone el control IK y el polo en la pose FK (poniendo a cero el giro del pie) y pasa a IK. Ninguno hace saltar la pose.
- Snap: Solo cambiar, Cambiar + key en el fotograma o Cambiar + key en el intervalo (un fotograma a la vez, como Rigify). La propiedad IK_FK recibe keys constantes.
- Espacio del IK / del polo: Mundo, Raíz, Torso, Pecho, Cabeza (brazo), Cadera (pierna), Mano / Pie (polo). Con Mantener la posición, el control queda donde está en la pantalla; con auto keying, graba el espacio y la pose anteriores en el fotograma anterior y los nuevos en el actual.
- Estiramiento del IK, Curl, Aislar rotación y el giro del pie (Rodar el pie: negativo en el talón, hasta 30° en la planta, después en la punta; Talón, Punta del pie y Planta del pie suman) son propiedades animables.
- Seleccionar los controles del módulo, o los del lado izquierdo / centro / derecho (Shift suma), y la visibilidad de las colecciones.
- El Selector de personaje muestra solo los controles del rig, donde se ven los huesos de frente. Activa Editar para ordenar los botones (ver Selector de personaje); Datos del esqueleto > Reposicionar el selector los devuelve y descarta la disposición editada.
@see autorig picker pose-mode custom-properties

## Panel de rig {#rig-panel}
@tags panel de rig rig layers rigify colecciones de huesos bone collections visibilidad filas lado a lado ik fk n sidebar rigging
El panel de rig (panel lateral {key:SIDEBAR} de la vista 3D > pestaña Panel de rig) muestra las colecciones de huesos de la armature en filas, como el Rig Layers de Rigify, y debajo el cambio IK / FK.
- Cada colección es un botón: clic muestra u oculta sus huesos; Shift + clic deja solo ella visible (otra vez: todas); Ctrl + clic selecciona sus huesos (Shift añade); doble clic renombra; clic derecho abre el menú (renombrar, seleccionar, aislar, al lado de la anterior, mover, quitar del panel).
- Qué colecciones aparecen: Propiedades > Datos de la armature > Colecciones de huesos, el icono del panel en cada fila o "Mostrar en el panel de rig" de la colección activa (con "Al lado de la anterior").
- Editar el layout (el icono arriba del panel): flechas para mover en el orden de lectura y la fila entera arriba o abajo, "al lado de la anterior" (apagado: la colección empieza una fila nueva), quitar del panel; abajo, las colecciones fuera del panel para volver a ponerlas y Nueva colección.
- Layout automático: una fila por grupo, .L al lado del .R, DEF y MCH fuera, la raíz al final (el layout de un rig generado).
- Abajo: en un rig del auto-rig, las opciones de los módulos de los controles seleccionados (IK / FK con snap, estiramiento, espacios, parpadeo, labios pegajosos...); en otros rigs, las propiedades de los huesos seleccionados (la IK_FK de un Rigify importado).
- El layout va en el .tlend (v73) y en el .blend como el rigify_ui_row de Rigify (0 = fuera del panel); regenerar el rig lo mantiene.
@see autorig-animator rigging-workspace custom-properties

## Rig facial {#face-rig}
@tags cara rostro facial parpados labios boca mandibula lengua ceja mejilla nariz ojos parpadeo blink sticky zip cremallera marcadores landmarks arkit facs shape keys correctivas pesos faceit rigify advanced skeleton mgear
El auto-rig tiene módulos de cara (Añadir > Armature > Cara o Humano con cara; o Cara > Añadir guías de la cara en un meta-rig existente).
| Módulo | Qué genera |
|---|---|
| Mandíbula | El control (el círculo en el mentón) y el hueso DEF. |
| Labios | En el hueso de la boca: las cadenas lip.T / lip.B de los dos lados (del medio a la comisura). El labio de arriba queda con la cabeza, el de abajo sigue la mandíbula, las comisuras la mitad. Sticky (los labios se pegan al abrir la mandíbula, el medio se suelta primero) y Zip (cierra de la comisura al medio, por lado). |
| Párpados | El de arriba (del lagrimal al canto externo) y el de abajo (el mismo nombre con .B). Blink cierra el ojo girando los párpados alrededor del centro del ojo: siguen la curva del ojo. Blink_Line dice dónde se encuentran; Follow hace que sigan la rotación del ojo. |
| Ceja, Mejilla, Nariz | Un maestro y un ajuste por punto; los puntos siguen al maestro, menos en las puntas. La mejilla sigue la comisura. |
| Lengua | FK con Curl. |
Cada punto de la cara tiene un control de ajuste (colección "Cara (ajustes)"); los huesos DEF van de un punto al otro, así la piel lo sigue todo sin escalones.
- Colocar por marcadores (panel lateral > Cara, o Datos de la armature > Cara): haga clic en 13 puntos de la malla (mentón, articulación de la mandíbula, medio de los labios, comisura, nariz, ojo izquierdo: esquinas y centro, ceja, mejilla). Las guías se ajustan a ellos (el lado derecho se refleja) y las de la piel se pegan a la superficie. Backspace vuelve un marcador, Esc cancela.
- Reflejar guías: el lado derecho pasa a ser el reflejo del izquierdo.
- Pesos de la cara: los huesos DEF de la cara por la distancia, con los labios y los párpados de arriba y de abajo separados por la línea donde se encuentran (la boca se abre sin estirar el labio de arriba); dentro del ojo, el hueso del ojo. La cabeza cede el lugar.
- Reflejar pesos: los vértices de la derecha reciben los pesos de la izquierda (.L a .R), el Mirror Vertex Group de Blender.
- Generar shape keys ARKit: las 52 shape keys de ARKit (FACS) a partir de las poses del rig de la cara, con valor 0. Con drivers, cada una tiene una propiedad con su nombre en el objeto de la malla. La lista muestra cada pose en el rig.
- Correctiva: una shape key vacía dirigida por la rotación del hueso activo (eje y ángulo): 0 en reposo, 1 en el ángulo. Esculpa la forma en el Modo Edición con la shape key activa.
@see autorig face-controls shape-keys drivers rig-panel

## Controles faciales {#face-controls}
@tags controles faciales tablero joystick bonnie gui panel 2d sliders cara arkit
El editor Controles faciales (la pestaña Rigging, o Animación en el menú de editores) muestra los controles de la cara en un tablero, como los joysticks de Bonnie o de Joystick 'n Sliders:
- Pestaña Rig: un joystick por control (cejas, mirada, mejillas, nariz, comisuras y medio de los labios, boca, mandíbula) y sliders (parpadeo, lengua, labios pegajosos, cremallera). Arrastre el control (Ctrl: pasos de 0,1); doble clic vuelve al reposo. Con auto keying, soltar graba la key. Poner la cara a cero e Insertar keyframe valen para todos.
- Pestaña Shape keys ARKit: las 52 shape keys de la malla por región, como sliders (la propiedad que dirige cada una, cuando tiene).
@see face-rig rigging-workspace keyframes

## Biblioteca de poses {#pose-library}
@tags biblioteca de poses pose library poses guardadas miniatura aplicar reflejada huesos seleccionados pipeline rigger animador
El editor Biblioteca de poses (pestaña Animation, o Animación en el menú de editores) muestra las poses guardadas en el archivo como miniaturas vistas por la cámara de la escena:
- Guardar pose: en el Modo Pose, la pose de los huesos seleccionados (todos, si ninguno) se vuelve una pose de la biblioteca, con el personaje dueño y el origen: Animación (pose de un plano, hecha por el animador) o Rigging (pose del personaje, entregada con el rig).
- Mostrar: Todas del archivo, o Del seleccionado (solo las poses del personaje activo: las guardadas en él o las que nombran sus huesos). El filtro de origen y la búsqueda por nombre ayudan en bibliotecas grandes.
- Aplicar: clic en la miniatura. Mezcla, Reflejada y Solo huesos seleccionados (cuando hay huesos seleccionados, solo ellos reciben la pose).
- Clic derecho: aplicar reflejada, seleccionar los huesos de la pose, renombrar, cambiar el origen, actualizar la miniatura, eliminar.
@see picker face-controls keyframes

## Pestaña Rigging {#rigging-workspace}
@tags pestana rigging workspace rigger espacio de trabajo
La pestaña Rigging reúne lo que usa el rigger: la vista 3D con el panel de rig abierto en el panel lateral, la Línea de tiempo, el Outliner, los Controles faciales y las Propiedades. Al entrar, el panel lateral se abre en el Panel de rig.
@see rig-panel face-rig face-controls workspaces

# Animación {#animation}
Claves, editores de animación, capas y herramientas para animar más rápido.

## Claves {#keyframes}
@tags clave keyframe insertar quitar insercion automatica menu k grabar
| Atajo | Acción |
|---|---|
| {key:INSERT_KEY} | Clave de ubicación, rotación y escala de los objetos seleccionados (en Modo Pose: {key:POSE_INSERT_KEY}, de los huesos). |
| {key:DELETE_KEY} | Quita las claves del fotograma actual. |
| {key:KEY_MENU} | Menú de inserción: solo ubicación, rotación o escala, todo, solo los canales ya animados o visual (con restricciones). |
| {key:KEY_NEXT} / {key:KEY_PREV} | Clave siguiente / anterior. |
| {key:FRAME_NEXT} / {key:FRAME_PREV} | Fotograma siguiente / anterior. |
| {key:PLAY} | Reproduce y pausa. |
Inserción automática (el botón redondo de la Línea de tiempo): cada transformación graba claves. En sus opciones, "Solo canales ya animados" graba solo curvas que ya existen.
Las claves van a la capa activa (ver Capas de animación).
@see timeline dope-sheet anim-layers

## Animar cualquier propiedad {#animate-properties}
@tags animar propiedad campo casilla checkbox desplegable lista enum color material nodo modificador camara luz mundo render driver amarillo verde morado naranja ruta data path
Todo campo con valor se puede animar y recibir un driver, como en Blender: números, casillas, listas (desplegables), colores, las entradas de los nodos de los materiales y del Mundo, los modificadores, la cámara, la luz y las opciones del render.
| Sobre el campo | Acción |
|---|---|
| I | Inserta un fotograma clave (todos los elementos de un vector o color). |
| Alt+I | Borra el fotograma clave del fotograma actual. |
| Shift+Alt+I | Limpia los fotogramas clave (borra las curvas). |
| Ctrl+D | Añade un driver y abre el editor de drivers. |
| Ctrl+Alt+D | Quita el driver. |
| Botón derecho | Insertar fotogramas clave / fotograma clave único, Borrar, Limpiar, Añadir driver, Abrir en el editor de drivers, Quitar driver, Copiar como driver nuevo, Pegar driver y Copiar ruta de datos. |
- El color del campo dice su estado: amarillo en un fotograma con clave, verde animado, naranja cuando el valor cambió y aún no tiene clave, morado con driver.
- Las casillas y las listas reciben claves constantes (el valor cambia de una vez en el fotograma de la clave), como en Blender.
- Con el Auto-keying activado, cambiar el campo graba la clave solo.
- Las curvas aparecen en el Dope Sheet y en el Graph Editor con el nombre de la propiedad; las de la cámara, la luz, los modificadores y los materiales quedan en el objeto, las del render y del Mundo en una fila "Escena".
- Cada curva guarda la ruta de datos de Blender (data.energy, hide_render, modifiers["Subdivision"].levels, material_slots[0].material.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value...). Exportar e importar .blend lleva las curvas y los drivers al lugar correcto en Blender (cámara, luz, árbol del material, escena, Mundo).
- En el editor de drivers, la variable Propiedad única acepta la Escena como objetivo y una Ruta escrita: pega lo que copió "Copiar ruta de datos".
> Una variable de driver que lee una lista recibe el número del elemento de Tlender; Blender numera algunos elementos de otra forma (el tipo de luz, la forma del área, Mostrar como).
@see keyframes drivers dope-sheet

## Línea de tiempo {#timeline}
@tags timeline reproducir fotograma marcador corte camara vincular ctrl+b vista previa velocidad ping pong cabezal caja seleccion segundos seguir
La Línea de tiempo muestra los fotogramas clave de los objetos y huesos seleccionados, en una fila justo debajo de la regla.
- La regla de arriba (la franja más oscura con los números) controla el cabezal: haz clic o arrastra allí para cambiar de fotograma.
- Caché de reproducción: la línea verde fina bajo la regla marca los fotogramas cuyos rigs ya están calculados. Con el programa parado se llena sola; reproducir esos fotogramas no recalcula IK ni restricciones (solo se guardan las matrices de los huesos, la malla se deforma como siempre). Cambiar una clave borra la línea y solo se calculan de nuevo los fotogramas que la clave alcanza. Se desactiva en Preferencias > Animación > Caché de reproducción.
- En la parte de abajo, haz clic en un rombo para seleccionar las claves de ese fotograma (Shift suma o quita, Ctrl + clic fuera de las claves selecciona todo antes o después del cabezal); clic en el vacío deselecciona. Arrastrar desde una clave mueve la selección; arrastrar en el vacío hace una caja de selección (Shift suma, Ctrl quita).
- {key:AE_GRAB} / {key:AE_SCALE} mueven y escalan, {key:AE_DUPLICATE} duplica, {key:AE_COPY} / {key:AE_PASTE} copian y pegan, {key:TL_DELETE_KEYS} elimina, {key:AE_SELECT_LEFT} / {key:AE_SELECT_RIGHT} seleccionan antes / después del fotograma actual; clic derecho cambia la interpolación y el tipo.
- El botón con el icono de repetición activa el rango de vista previa; Inicio y Fin muestran entonces el de la vista previa. FPS y los botones de reproducción ({key:FRAME_START}, {key:FRAME_END}).
- {key:TL_MARKER_ADD} añade un marcador (arrastra para mover; clic derecho para renombrar, ir o eliminar).
- Cortes de cámara (como el Bind Camera to Markers de Blender): con el ratón sobre la línea de tiempo, el Dope Sheet, el editor de gráficos o el NLA, {key:AE_MARKER_CAMERA} vincula la cámara activa (o la cámara seleccionada, o la de la escena) al marcador del fotograma actual; si no hay marcador allí, se crea uno. El marcador muestra el icono de cámara y su nombre. Desde ese fotograma la escena filma con esa cámara hasta el siguiente marcador con cámara (antes del primero, vale la cámara del primero): al reproducir, al arrastrar el cabezal, en la vista de cámara (Numpad 0), en F12 y en el render de animación. Mover, renombrar y eliminar funcionan como en cualquier marcador. Menú Marcador: Añadir, Mover, Eliminar, Renombrar, Vincular cámara a los marcadores y Desvincular cámara de los marcadores (los seleccionados quedan sin cámara). Una cámara oculta para el render queda fuera del corte; los shots (Salida > Shots) van antes que los marcadores. Va y vuelve en el .blend (TimeMarker.camera).
- Menú Vista (casillas como en Blender): Mostrar marcadores, Mostrar segundos ({key:AE_TOGGLE_SECONDS}: regla en segundos + fotogramas), Sincronizar rango visible (los editores de animación con la opción muestran los mismos fotogramas), Solo claves de los canales seleccionados (apagado: las claves de todos los objetos; también vale para saltar de clave) y los encuadres.
- Menú Reproducción: Sincronización (Sincronizar con el audio, Saltar fotogramas o Reproducir todos los fotogramas), Audio (volumen, silencio, scrubbing), Limitar al rango de fotogramas (el cabezal no sale de la vista previa), Seguir el fotograma actual (los editores pasan de página con el cabezal), repetir / ping-pong / una vez, velocidad, rango de vista previa, vista previa escalonada (blocking) y Definir inicio / fin en el fotograma actual.
- La flecha junto al botón de grabar (auto-keying): Añadir y reemplazar o Reemplazar (solo cambia claves que ya hay en el fotograma), Solo canales ya animados y Solo claves necesarias.
- Navegación, como en Blender: la rueda hace zoom en el tiempo alrededor del ratón (el fotograma bajo el ratón queda en su lugar), Ctrl + rueda desplaza en el tiempo; el botón central mueve la vista y Ctrl + botón central arrastrando hace zoom.
@see keyframes dope-sheet

## Línea de tiempo de animación {#anim-timeline}
@tags animation timeline animbot tween machine breakdown slider empujar intermedio inbetween retime stagger escalonar overlap follow through reductor key reducer smart key localizador mira aim space switch pivote temporal marcador personaje colores
La Línea de tiempo de animación (el editor del espacio de trabajo Animation) es la línea de tiempo con las herramientas que los animadores más usan en AnimBot, aTools y Tween Machine de Maya y en Animaide de Blender, en una barra justo debajo del encabezado. Debajo de la fila de keys de siempre hay una fila por objetivo animado (los objetos o huesos seleccionados): clic en una key selecciona las de ese objetivo en el cuadro y arrastrar las mueve.
Las herramientas trabajan en las keys seleccionadas; sin selección, en las keys del cuadro actual (el slider crea una key en el cuadro donde la curva no tiene).
- Slider de mezcla: elija el modo y arrastre la barra (un clic fija un valor; Ctrl avanza de 10 en 10%; clic derecho o Esc cancela; pasar de 100% exagera). Tween (entre la key anterior y la siguiente, como Tween Machine), Mezclar a los vecinos, Mezclar al valor por defecto (el reposo), Empujar / tirar (respecto a la recta entre las vecinas), Suavizar (ease: curva en S entre las vecinas), Desplazar en el tiempo (los valores de la propia curva antes o después) y Escalar desde el promedio.
- Keys: < y > empujan las keys N cuadros ({key:ATL_NUDGE_LEFT} / {key:ATL_NUDGE_RIGHT} con el ratón en la línea de tiempo); +Intermedio y −Intermedio insertan o quitan cuadros después del actual ({key:ATL_INBETWEEN_ADD} / {key:ATL_INBETWEEN_REMOVE}; quitar solo usa cuadros libres); Smart key ({key:ATL_SMART_KEY}) pone una key en cada curva animada sin cambiar su forma; Reducir quita las keys que la curva puede perder dentro de la tolerancia (porcentaje del rango de cada curva); En 2s rehace las keys cada N cuadros (Escalonadas: constantes, para el blocking); Euler quita los saltos de 360°.
- Tiempo: Retime estira o encoge el rango de las keys seleccionadas (Empujar el resto lleva las keys de después); Escalonar hace que cada objetivo empiece N cuadros después del anterior (en actions cíclicas las keys dan la vuelta en el ciclo); Overlap retrasa la rotación de cada hueso de la cadena respecto al padre (follow-through rápido).
- Poses: copiar, pegar y pegar reflejada (en el Modo Pose) y Reflejar animación.
- Colores de las keys: los rombos son los tipos de keyframe de Blender (keyframe, breakdown, hold, extremo, jitter). Un clic da el color a las keys; Shift + clic selecciona las keys de ese color.
- Vista: onion skin, trayectorias de movimiento y el pivote temporal (rota y escala alrededor del cursor 3D, puesto en la selección; Shift + clic derecho mueve el cursor; un clic de nuevo vuelve el pivote).
- Localizador: el hueso activo (o el objeto) sigue un localizador (un empty "LOC_...") horneado en el espacio del mundo en todo el rango de reproducción: mueva el localizador para animar en el espacio del mundo (cambio de espacio rápido). Mira crea un localizador delante del hueso y el hueso apunta a él. Hornear de vuelta graba el movimiento final en las keys del propio objetivo y borra el localizador.
- Marcadores: Marcador (para todos) o Del personaje (solo del personaje activo, en verde); Solo del personaje muestra solo los generales y los del personaje activo.
- Playblast: graba la vista sin overlays en video o imágenes (vea el tema Playblast).
@see timeline playblast pose-tools picker

## Playblast {#playblast}
@tags playblast viewport render animation video vista previa mp4 png salida
El Playblast (Renderizar > Playblast..., Vista > Playblast... o el botón en la Línea de tiempo de animación) graba la animación como la dibuja la vista 3D, sin overlays ni gizmos, cuadro a cuadro: el Viewport Render Animation de Blender.
- Formato: el de la pestaña Salida (imágenes o video), Video (MPEG-4 H.264, con el sonido de la escena) o Imágenes PNG. Los archivos van a la ruta de la pestaña Salida.
- Por la cámara de la escena: la imagen es el cuadro de la cámara en la resolución de Salida (por el porcentaje); sin cámara, la vista tal como está.
- Rango de vista previa (cuando está activo) y Abrir al terminar (abre el video o la primera imagen en el programa del sistema).
- Sólido, Alambre y Vista previa del material graban como se ven; la vista Renderizada graba como Vista previa del material. Esc cancela.
@see anim-timeline render-output

## Secuenciador y audio {#sequencer}
@tags sonido audio secuenciador vse clip forma de onda cortar mezclador volumen paneo fundido scrub sincronia lip sync mp3 wav flac canal solo silencio edicion de video
El Secuenciador ({key:AREA_TYPE_SEQUENCER}, el espacio de trabajo Video Editing) pone sonidos en la línea de tiempo, como el Video Sequencer de Blender: canales de abajo hacia arriba, la regla arriba (haga clic o arrastre para cambiar de fotograma, oyendo el sonido) y los clips de sonido con su nombre, duración y forma de onda.
- Añadir > Sonido ({key:SEQ_ADD_SOUND}) o arrastre archivos de audio a la ventana: WAV, FLAC, MP3, AAC (.m4a/.aac), WMA y, con las Extensiones de medios web de Windows, Ogg Vorbis y Opus. El sonido entra en el fotograma actual, en un canal libre.
- Un clic selecciona (Shift añade), arrastrar mueve (fotogramas enteros; los bordes de los otros clips y el fotograma actual se ajustan a 10 px, Ctrl invierte, {key:SEQ_SNAP_TOGGLE} activa o desactiva el ajuste), arrastrar una manija (los extremos del clip) recorta, arrastrar en el vacío hace una caja. Los solapamientos suben al siguiente canal libre.
- {key:SEQ_CUT} corta en el fotograma actual (suave: las dos mitades todavía alcanzan todo el sonido por las manijas), {key:SEQ_CUT_HARD} corta duro (cada mitad solo guarda su lado). Las dos mitades suenan exactamente como el clip entero.
- {key:SEQ_GRAB} mueve, {key:SEQ_DUPLICATE} duplica y mueve, {key:SEQ_DELETE} elimina, {key:SEQ_MUTE} / {key:SEQ_UNMUTE} / {key:SEQ_MUTE_UNSELECTED} silencian, {key:SEQ_LOCK} / {key:SEQ_UNLOCK} bloquean, {key:SEQ_SELECT_ALL} / {key:SEQ_DESELECT_ALL} / {key:SEQ_SELECT_INVERT} seleccionan, {key:SEQ_BOX_SELECT} hace una caja, {key:SEQ_FRAME_ALL} encuadra todo.
- La rueda hace zoom en los fotogramas, Ctrl+rueda desplaza a los lados, Shift+rueda sube y baja los canales, el botón central arrastra la vista y Ctrl+botón central hace zoom.
- Los iconos de cada canal: silenciar, bloquear y solo (con algún canal en solo, solo suenan los canales en solo).
- El panel lateral ({key:SEQ_SIDEBAR}): en la pestaña Clip, nombre, canal, tiempo y recortes, Volumen y Paneo con fotogramas clave (el rombo al lado; {key:SEQ_INSERT_KEY} graba el volumen de los seleccionados en el fotograma actual), fundidos de entrada y salida ({key:SEQ_FADE}: medio segundo), desplazamiento del sonido y el archivo. En la pestaña Audio, el volumen, el silencio, el scrubbing y la sincronía de la escena, el dispositivo de salida con sus medidores y la mezcla.
- Reproducción: Sincronizar con el audio (por defecto: el fotograma sigue al sonido y salta fotogramas si la escena es pesada), Saltar fotogramas o Reproducir todos los fotogramas (menú Reproducción de la línea de tiempo). Con Scrubbing, arrastrar el cabezal (o avanzar con las flechas) reproduce un fotograma de sonido.
- La línea de tiempo muestra la forma de onda de los sonidos abajo, para sincronizar la boca (lip sync); desactívela en Ver > Forma de onda en la línea de tiempo del Secuenciador o en el menú Reproducción de la línea de tiempo.
@see timeline audio-export

## Edición de vídeo {#video-editing}
@tags video editor vse pelicula imagen secuencia color texto efecto transicion cruzar barrido fundido opacidad mezcla alpha over transformar recortar capa de ajuste vista previa render mp4 edicion
El Secuenciador también edita vídeo, como el Video Sequencer de Blender: películas, imágenes, colores, textos y efectos en canales, con la Vista previa del secuenciador (pestaña Video Editing) mostrando el fotograma de la edición.
- Añadir ({key:SEQ_ADD_SOUND} en el Secuenciador): Película (el sonido del vídeo entra como un strip en el canal de arriba), Imagen, Secuencia de imágenes (los archivos numerados), Color, Texto y Capa de ajuste. Películas e imágenes entran ajustadas al cuadro de la escena (Ajustar: la escala de la transformación, como en Blender).
- Strips de meta y de escena: Strip > Hacer meta junta los strips de imagen seleccionados en uno (los efectos llevan sus entradas; los sonidos quedan fuera); mover la meta mueve sus strips, y Strip > Separar la meta los devuelve donde se ven. Añadir > Escena pone la escena vista por una cámara (la de la escena u otra) o por el secuenciador; la vista previa aún no dibuja la escena. Metas y escenas entran y salen del .blend y quedan en el .tlend.
- Transición (Cruzar, Cruzar con gamma, Barrido) y Efecto (Sumar, Restar, Multiplicar, Alpha Over, Alpha Under, Mezcla de color, con dos strips seleccionados; Resplandor, Desenfoque gaussiano, Control de velocidad, con uno; Selector multicámara muestra un canal). El efecto sigue a sus entradas: ocupa la parte donde se superponen y se mueve con ellas.
- Cada strip tiene, en el panel lateral ({key:SEQ_SIDEBAR}): Composición (el modo de mezcla, los 26 de Blender, y la Opacidad con fotogramas clave; los fundidos de {key:SEQ_FADE} desvanecen la imagen), Transformación (posición en píxeles, escala, rotación, origen, reflejar; Ajustar al cuadro rehace la escala), Recortar (píxeles de cada borde), Color (saturación, multiplicar, invertir fotogramas) y los ajustes del tipo (el color, el texto con tamaño, posición, ancla, ajuste de línea, sombra y caja, las entradas y el factor del efecto, el tipo y el ángulo del barrido...).
- Como en Blender, lo que está debajo de un strip que mezcla en Reemplazar no se ve, y las entradas de un efecto se ven solo a través del efecto. La imagen queda en el espacio de color del secuenciador (sRGB), sin la transformación de vista.
- La Vista previa del secuenciador (cambia el editor de un área, o usa la pestaña Video Editing) muestra el fotograma actual al 100%, 50% o 25% del tamaño; mientras un vídeo se decodifica, muestra el fotograma que ya tiene.
- Renderizar: con strips de imagen y Posprocesado > Secuenciador activado (pestaña Salida), {key:RENDER_IMAGE} muestra el fotograma de la edición y {key:RENDER_ANIMATION} graba la edición (imágenes o un vídeo con el sonido de los strips), sin necesitar cámara.
- El archivo .tlend lo guarda todo (rutas relativas a él).
@see sequencer audio-export render-output

## Exportar el sonido {#audio-export}
@tags mezcla wav exportar audio video mp4 aac pcm ffmpeg blend
- Renderizar > Renderizar audio graba la mezcla del intervalo de la escena en un WAV (frecuencia y canales de la pestaña Salida).
- El vídeo de {key:RENDER_ANIMATION} lleva el sonido: en la pestaña Salida, FFmpeg Video > Audio elige el códec (AAC por defecto), los canales, la frecuencia y la tasa de bits. El MP4 de Media Foundation graba AAC (44100 o 48000 Hz), el AVI de Tlender graba PCM y ffmpeg.exe, cuando está en el PATH, graba los demás.
- El archivo .tlend guarda los sonidos con la ruta relativa a él (//sonidos/voz.wav). Importar y exportar .blend llevan los clips de sonido, los sonidos, los canales y el audio de la escena.
@see sequencer render-output

## Actions {#actions}
@tags action clip editor de action ciclica
Las claves de un objeto están en una action. Cada objeto tiene una action por capa de animación, elegida en Propiedades > Objeto > Animación.
En la Dope Sheet, el modo Editor de action muestra una sola action: cambia de action, crea una Nueva (copia de la actual) o desvincúlala. Marca Cíclica para que el clip se repita en el AnimGraph y usa Rango manual para definir el inicio y el fin.
Las actions son los clips del AnimGraph: Reposo, Caminar, Correr...
@see dope-sheet animgraph-overview

## Dope Sheet {#dope-sheet}
@tags dope sheet canales claves mover escalar copiar pegar
La Dope Sheet muestra las claves de cada canal en una cuadrícula de tiempo: la fila Resumen, los objetos, los huesos y cada curva.
| Atajo | Acción |
|---|---|
| Clic / arrastrar | Selecciona / caja (Shift añade). |
| {key:AE_GRAB} / {key:AE_SCALE} | Mueve / escala en el tiempo. |
| {key:AE_DUPLICATE} | Duplica. |
| {key:AE_COPY} / {key:AE_PASTE} / {key:AE_PASTE_FLIPPED} | Copiar / pegar / pegar reflejado (.L ↔ .R). |
| {key:AE_MIRROR} | Refleja en el fotograma actual. |
| {key:AE_INTERP_MENU} / {key:AE_HANDLE_MENU} / {key:AE_KEYTYPE_MENU} | Interpolación / tipo de manija / tipo de clave. |
| {key:AE_EASING_MENU} / {key:AE_EXTRAP_MENU} | Suavizado / extrapolación. |
| {key:AE_SNAP} | Ajusta al fotograma entero. |
| {key:AE_SMOOTH} / {key:AE_CLEAN} | Suaviza / limpia claves redundantes. |
| {key:AE_FRAME_ALL} / {key:AE_FRAME_SELECTED} | Encuadra todo / la selección. |
"Solo seleccionados" muestra solo los objetos y huesos seleccionados; "Todas las capas" muestra las claves de todas las capas. La regla de arriba mueve el cabezal; Ctrl + clic fuera de las claves selecciona todo antes o después de él. Los botones a la derecha de cada canal silencian (mute) y bloquean (lock); la lista de canales es la misma del Editor de gráficas.
- Navegación, como en Blender: la rueda hace zoom en el tiempo alrededor del ratón, Ctrl + rueda desplaza en el tiempo, Shift + rueda (o la rueda sobre la lista de la izquierda) desplaza los canales; el botón central mueve el tiempo y los canales, Ctrl + botón central arrastrando hace zoom.
@see graph-editor interpolation actions

## Canales de animación {#anim-channels}
@tags canales lista curvas seleccionar ocultar visibilidad renombrar eliminar grupo hueso
La lista a la izquierda del Dope Sheet y del Editor de gráficas tiene una fila por objeto, hueso (el grupo de Blender) y curva, con el color de la curva.
| Gesto | Acción |
|---|---|
| Clic | Selecciona solo ese canal (en un hueso, también el hueso cuando "Solo seleccionados" está apagado; en un objeto, el objeto). |
| Ctrl + clic | Suma o quita el canal de la selección. |
| Shift + clic | Selecciona desde el canal activo hasta este. |
| Ctrl + Shift + clic | En un hueso: selecciona solo sus curvas. |
| Doble clic | Selecciona las claves del canal (Shift suma); en objetos y huesos, renombra. |
| Arrastrar | Caja sobre los canales (Shift suma, Ctrl quita). |
| {key:AE_SELECT_ALL} / {key:AE_DESELECT_ALL} / {key:AE_SELECT_INVERT} | Selecciona, deselecciona o invierte los canales (con el ratón sobre la lista). |
| {key:AE_DELETE} | Elimina las curvas seleccionadas (con el ratón sobre la lista). |
| {key:AE_HIDE} / {key:AE_HIDE_UNSELECTED} / {key:AE_REVEAL} | Editor de gráficas: oculta las seleccionadas / las demás / muestra todas. |
La flecha abre o cierra el objeto o el hueso. En el Editor de gráficas la casilla de la izquierda muestra u oculta la curva en la gráfica (en un hueso u objeto, todas las suyas); a la derecha, M silencia y L bloquea la curva. La visibilidad se guarda en el archivo.
@see graph-editor dope-sheet

## Editor de gráficas {#graph-editor}
@tags graph curvas f-curve manijas tween bufer normalizar seleccion ocultar visibilidad
El Editor de gráficas muestra las curvas de animación (valor × tiempo). La regla de arriba mueve el cabezal.
- Navegación: la rueda hace zoom en el tiempo y el valor; Ctrl + rueda desplaza en el tiempo; Shift + rueda desplaza el valor; el botón central mueve la vista; Ctrl + botón central arrastrando hace zoom (en horizontal el tiempo, en vertical el valor).
- Haz clic en un fotograma clave o una manija para seleccionarlo; el objetivo bajo el ratón recibe un contorno antes del clic. Las claves y manijas tienen prioridad sobre la curva, con un margen generoso.
- Clic en la curva (sin arrastrar) selecciona la curva entera; arrastrar desde ella hace una caja. La caja y el mover solo empiezan tras unos píxeles de arrastre, así que un clic tembloroso sigue siendo un clic.
- Arrastra una clave o manija seleccionada para moverla (Shift bloquea la dirección). Ctrl + clic en una curva crea una clave allí.
- La lista de la izquierda selecciona las curvas por su nombre y tiene una casilla de visibilidad por curva, hueso y objeto (ver Canales de animación). {key:AE_HIDE} oculta las curvas seleccionadas, {key:AE_HIDE_UNSELECTED} oculta las demás (deja solo la seleccionada) y {key:AE_REVEAL} vuelve a mostrarlas todas, como en Blender.
- Solo curvas seleccionadas: dibuja solo las curvas seleccionadas (clic en una curva, una clave o el canal). Sin ninguna seleccionada, dibuja todas.
- Normalizar muestra cada curva en -1..1 como Blender: el rango de la curva (con lo que las curvas Bézier y Back pasan de las claves) se escala y se centra, así que curvas con valores distintos suben y bajan al mismo lugar. Mientras arrastras claves la escala queda congelada (la clave sigue al ratón) y se recalcula al soltar; apaga Auto para dejarla congelada. Con el rango de vista previa activado, solo cuentan las claves dentro de él.
- Manijas muestra las manijas de las claves seleccionadas.
- Tween: lleva las claves seleccionadas entre el vecino anterior (0) y el siguiente (1); fuera de eso exagera.
- Guardar búfer e Intercambiar: guarda una copia de las curvas (en gris) para comparar e intercambiar, como las buffer curves de Maya.
- Menú Curvas (o clic derecho): interpolación, easing, manijas, tipo, extrapolación, suavizar, diezmar, limpiar, filtro de Euler, ajustar, reflejar y ruido (temblor de cámara). El menú Vista tiene las opciones de la Línea de tiempo y Ocultar / Mostrar curvas.
Los atajos del Dope Sheet también valen aquí.
- Hornear sonido en F-curves... (menú Curvas, o clic derecho sobre las curvas): el volumen de una banda de frecuencia de un archivo de sonido se vuelve keys, una por cuadro, en un canal de ubicación, rotación o escala del objeto activo, del primer al último cuadro de la escena (como el Bake Sound to F-Curves de Blender y el Sound Effector de Cinema 4D). Frecuencia baja y alta (un pasa banda), Ataque y Liberación (cuánto tarda el envolvente en subir y caer), Amplitud, Desplazamiento y Sumar al valor actual. Hornear de nuevo reemplaza las keys del intervalo.
@see interpolation dope-sheet anim-channels

## Interpolación, manijas y extrapolación {#interpolation}
@tags bezier lineal constante suavizado easing manija extrapolacion ciclo tipo de clave
- Interpolación: Bézier, Lineal, Constante y los suavizados de Robert Penner (Seno, Cuadrática, Cúbica, Cuártica, Quíntica, Exponencial, Circular, Back, Bounce, Elastic), cada uno con entrada, salida o ambas.
- Tipo de manija: Automática limitada (por defecto, sin sobrepasar los valores), Automática, Vector, Alineada y Libre.
- Tipo de clave: Clave, Intermedia, Pausa en movimiento, Extremo y Jitter (solo cambian el color y el tamaño).
- Extrapolación: Constante, Lineal, Ciclos, Ciclos con desplazamiento (un paseo que avanza) y Ping-pong.
- Animar un ciclo: pon Fin = 25 en la línea de tiempo, graba la pose en los cuadros 1 y 13, copia las keys del cuadro 1 al 25 (clic derecho > Copiar y, en el cuadro 25, Pegar), selecciona las keys y elige clic derecho > Extrapolación > Ciclo (en la línea de tiempo, el Dope Sheet o el Graph Editor); después vuelve a poner Fin en 24. La casilla Cíclica de la action solo afecta al AnimGraph. Paso a paso: [animar un ciclo corto](#start-animate).
@see graph-editor dope-sheet

## Capas de animación {#anim-layers}
@tags capa aditiva reemplazo override peso mute solo maya combinar extraer
Como las anim layers de Maya. El editor Capas de animación (espacio de trabajo Animation) muestra la pila:
- BaseAnimation: la capa de abajo.
- Aditiva: suma desplazamientos a la animación de abajo (corregir un brazo sin tocar las claves originales).
- Reemplazo (override): sustituye la animación de abajo según el peso.
- Peso: de 0 a 1, con botón de clave (el peso es animable).
- M / S / L: silenciar, solo y bloquear (una capa bloqueada no recibe claves).
- Rotación por componente o por cuaternión; escala multiplicativa o aditiva.
- Miembros: Añadir seleccionados, Quitar seleccionados y Seleccionar miembros.
- Combinar une la capa activa con la de abajo; Extraer mueve las curvas de la selección a una capa nueva.
Las claves van a la capa activa, y el valor grabado ya tiene en cuenta las otras capas: el hueso queda exactamente donde lo pusiste.
@see keyframes actions

## Editor NLA {#nla-editor}
@tags nla no lineal pista tira clip accion push down empujar mezclar reemplazar combinar sumar restar multiplicar repetir escala influencia solo silenciar time warp inercializacion emparejar hueso sonido
El editor NLA (menú de editores, grupo Animación) arma la animación de un objeto con clips: cada pista es una fila, cada tira reproduce una acción en un tramo de fotogramas. Las pistas forman una pila, la de arriba al final, y toda la pila queda debajo de las capas de animación: la acción activa del objeto (fila naranja) vale por encima.
- Empujar hacia abajo: la acción de la capa activa pasa a ser una tira en una pista nueva y el objeto queda libre para recibir otra acción. Una capa aditiva pasa a ser una tira Combinar o Sumar, una Override pasa a Sustituir, con el peso de la capa como influencia.
- Pista y Tira: crean una pista vacía y una tira de una acción en el fotograma actual.
- Clic selecciona la tira, arrastrar la mueve en el tiempo (se detiene en las vecinas) y soltarla sobre otra pista del mismo objeto la cambia de pista. Clic derecho: Duplicar, Dividir en el fotograma actual, Editar en la capa base (la acción vuelve a ser la activa para editar sus keys) y Eliminar.
- En cada pista: nombre, silenciar, solo, bloquear, subir, bajar y eliminar.
- En el panel de la tira: acción, inicio, tramo de la acción, Escala (más lenta o más rápida), Repetir, Invertida y Silenciada.
- Mezcla: Sustituir, Combinar (la posición suma, la escala multiplica, la rotación gira), Sumar, Restar y Multiplicar.
- Extrapolación: fuera de la tira mantiene el primer y el último fotograma, solo el último, o nada.
- Entrada de la mezcla y Salida de la mezcla: fotogramas en que la influencia sube y baja sola. Con Influencia animada defines el valor y puedes ponerle keys.
- Clip de estudio: Tipo de entrada Inercialización (la tira entra entera y la diferencia con la pose anterior se desvanece a lo largo de la Entrada de la mezcla, sin mezclar dos poses), Time Warp (una curva dice qué fotograma de la acción se reproduce en cada fotograma de la escena), Emparejar hueso (el clip se desplaza para que el hueso elegido, por ejemplo el pie, empiece donde lo dejó el clip anterior) y Sonido (un archivo de sonido que suena con el clip).
Los archivos .blend con NLA se importan y se exportan con sus pistas y tiras.
@see anim-layers actions keyframes

## Herramientas de pose {#pose-tools}
@tags copiar pegar reflejar intermedia empujar relajar tween pose
En Modo Pose:
| Atajo | Acción |
|---|---|
| {key:POSE_COPY} / {key:POSE_PASTE} | Copia / pega la pose de los huesos seleccionados. |
| {key:POSE_PASTE_FLIPPED} | Pega reflejado (.L ↔ .R). |
| {key:POSE_BREAKDOWN} | Intermedia: mueve el ratón desde la pose anterior (0) a la siguiente (1). |
| {key:POSE_PUSH} | Empujar: exagera la pose respecto a sus vecinas. |
| {key:POSE_RELAX} | Relajar: acerca la pose a la media de sus vecinas. |
| {key:POSE_SELECT_MIRROR} | Selecciona los huesos reflejados. |
En las herramientas deslizantes, Ctrl avanza en pasos del 10%, el clic confirma y el clic derecho cancela. El menú Pose tiene también copiar/pegar, IK/FK, aplicar transformación visual y hornear.
@see picker anim-layers

## Reflejar animación {#mirror-animation}
@tags reflejar espejo animacion action entera izquierda derecha medio ciclo caminar correr loop desplazamiento mirror flip
Refleja una action entera de una vez (pegar reflejado hace una sola pose): Pose > Animación > Reflejar animación, el menú del clic derecho del Dope Sheet, o la flecha junto a la action en el Action Editor. Trabaja en la action de la capa activa.
- Las curvas de los huesos .L pasan a los .R y viceversa; los canales que cambian de signo del otro lado (ubicación X, cuaternión Y y Z) se invierten, con las asas. Los huesos centrales solo se invierten.
- Interpolaciones, easings, tipos de key, extrapolación y el modificador de ruido se mantienen. Las propiedades (influencia de restricción, parámetros del AnimGraph) solo cambian de lado.
- Reflejar dos veces devuelve la animación original.
Opciones:
| Opción | Qué hace |
|---|---|
| Todos / Solo los seleccionados | Todos los huesos, o solo los seleccionados y sus reflejos. |
| Incluir el objeto y la raíz | El movimiento del propio objeto y de los huesos raíz centrales también se refleja. |
| Nueva action / Cambiar esta action | Crea "Nombre.reflejado" (y la pone en la capa si la original estaba en ella) o cambia la action en su lugar. |
| Desplazamiento | Fotogramas sumados a todas las keys, con vuelta dentro del rango de la action. "Medio ciclo" usa la mitad del rango: en un ciclo de caminar o correr, el paso izquierdo pasa a ser el derecho. |
> Los huesos cuyo reposo no es la imagen reflejada del de su par (por ejemplo, el mismo giro en los dos lados) se remuestrean en cada fotograma con la cuenta exacta; la barra de estado avisa cuántos.
@see pose-tools mirror actions

## Selector de personaje y biblioteca de poses {#picker}
@tags picker selector biblioteca de poses botones
El Selector de personaje dibuja los huesos de la armature como botones: el clic selecciona (Shift añade) y entra en Modo Pose. Vistas Frente y Lado, Todos, Espejo y Clave (clave en los seleccionados).
La Biblioteca de poses, debajo: Guardar pose guarda la pose de los huesos seleccionados; elige una pose, ajusta Mezcla (0–1) y Reflejada y aplícala a los huesos seleccionados. Las poses aparecen como miniaturas cuadradas vistas en la dirección de la cámara de la escena (de la vista 3D cuando no hay cámara) con el personaje encuadrado, hechas en segundo plano: clic aplica, la flecha en la esquina (o el botón de actualizar arriba, para todas) rehace la miniatura, y el clic derecho tiene Aplicar reflejada, Actualizar miniatura y Eliminar.
### Editar la disposición
Activa Editar (en cualquier rig, generado o no): la disposición automática se vuelve botones que puedes ordenar, y se guarda en el archivo .tlend.
- Haz clic en un botón para seleccionarlo (Shift añade); arrastra en el vacío para seleccionar por caja. Arrastra un botón seleccionado para mover todos los seleccionados; el cuadradito en la esquina del botón activo lo redimensiona. Con Cuadrícula activada, posiciones y tamaños se ajustan a la cuadrícula (el paso está al lado).
- Botón crea un botón que selecciona todos los huesos seleccionados; Uno por hueso crea uno para cada uno; Etiqueta crea un texto.
- Debajo, el botón activo: Etiqueta, Forma (redondeado, rectángulo, círculo, rombo o solo la etiqueta), Tamaño, Color propio (si no, el del lado del hueso) y sus huesos (quitar uno, Añadir los seleccionados, Reemplazar por los seleccionados).
- Eliminar, Reflejar (.L / .R: el botón del otro lado recibe la posición reflejada, el tamaño, la forma y la etiqueta; se crea si falta), Alinear (izquierda, centro, derecha, arriba, medio, abajo) y Distribuir (espacios iguales). Frente y Lado tienen botones propios.
- Restablecer vuelve a la disposición automática. Cada cambio es un paso de deshacer; renombrar un hueso lo renombra en los botones.
@keymap PICKER
@see pose-tools

## Papel cebolla y trayectorias {#onion-motion}
@tags papel cebolla onion skin fantasma trayectoria motion path
El botón de superposiciones de animación en la cabecera de la vista 3D:
- Papel cebolla (fantasmas): dibuja la armature en fotogramas antes y después (cuántos, cada cuántos fotogramas, o en las claves vecinas), con opacidad ajustable.
- Trayectorias: el recorrido de los objetos o huesos seleccionados, con un punto en cada fotograma (más grandes en las claves).
- Con las herramientas de pose activadas (Preferencias > Animación > Pose y movimiento) y Editar trayectorias activado, el mismo botón muestra tres herramientas más. Pincel de suavizar: arrastrar sobre la trayectoria suaviza los puntos de keyframe bajo el pincel (cada punto va hacia el medio de sus vecinos, con la Fuerza elegida) y la key de ese fotograma cambia en la capa activa; el primer y el último keyframe se quedan; cada pincelada es un paso de deshacer. Asa de tiempo: Alt + arrastrar un punto de keyframe hacia los lados lleva la key a un fotograma antes o después (un fotograma cada 10 píxeles), sin pasar las keys vecinas; clic derecho o Esc cancela. Zoótropo: las poses del personaje en los fotogramas vecinos dibujadas lado a lado (cuántas Poses, cada cuántos fotogramas y la Distancia entre ellas), para leer el espaciado del movimiento.
@see viewport-shading

## Hornear animación {#bake}
@tags bake hornear restricciones visual claves
El menú Pose > Hornear animación graba una clave en cada fotograma a partir del resultado visual: restricciones, IK y AnimGraph se convierten en claves normales. Elige el rango de fotogramas, el paso, solo los huesos seleccionados o todos, y si se quitan las restricciones. Las claves van a la capa activa.
@see ik-fk anim-layers

## Definición de personaje {#character-definition}
@tags definicion personaje charmap roles huesos mapa tlmap analizar rig humanoide cuadrupedo cadenas cola vrm mixamo rigify retarget pose por arrastre opcional pose t pose a pose de referencia limites articulaciones rodilla codo masas centro de masa
Herramienta opcional: solo aparece con Preferencias > Animación > Pose y movimiento > Herramientas de personaje activado. Desactivado, nada de ella aparece ni se ejecuta, y la animación de siempre (keyframes, Graph Editor, Dope Sheet, NLA, IK y FK del rig) queda exactamente como es.
La definición de personaje dice qué es cada hueso de un rig (cadera, columna, brazo, espinilla...), sea cual sea el nombre que el rig le dé. Es la base de las herramientas que trabajan sobre "un personaje" en cualquier rig. Está en la pestaña Datos de la armature, en el panel Definición de personaje:
- Analizar rig: descubre los roles por sí solo. Primero por los nombres (auto-rig de Tlender, Rigify, Mixamo, maniquí de Unreal, VRoid, Character Creator, Biped de 3ds Max, Daz, SMPL y palabras comunes), después por la forma del esqueleto (la cadera es donde se encuentran dos piernas reflejadas y la columna, el pecho donde salen los brazos, la mano donde se abren los dedos) y por la pose de reposo (el lado por la X; una columna acostada es un cuadrúpedo).
- En un rig de control (auto-rig de Tlender, Rigify) el rol queda en el hueso de deformación y el control FK que lo mueve queda anotado con él.
- Sistemas de rig reconocidos: el Tlender descubre de dónde vino el rig por los huesos que solo ese sistema hace y sabe cómo posarlo: auto-rig del Tlender, Rigify y Auto-Rig Pro (add-ons de Blender), AdvancedSkeleton (Maya), Mixamo y HumanIK (Maya, MotionBuilder, Rokoko y otras capturas), maniquí de Unreal y MetaHuman, VRoid / VRM, Character Creator / iClone / AccuRig, Daz Genesis, Biped y CAT (3ds Max), SMPL, Valve / Source y MakeHuman / MPFB. El panel muestra el Sistema de rig. En un rig de control (Auto-Rig Pro, Rigify, AdvancedSkeleton) la pose va a sus controles FK, el cuerpo se mueve por el control que lo lleva todo, y un miembro en IK (por el interruptor IK/FK del propio rig, como el ik_fk_switch de Auto-Rig Pro) se mueve por su control de IK y su polo. Un rig de control de otro sistema se encuentra por sus restricciones: el Tlender sigue las restricciones del hueso de deformación hasta el control que lo anima.
- Definir paso a paso (en la pantalla de correspondencia y en la pestaña Pose por arrastre): para un rig que no fue reconocido. La pantalla pide un hueso por vez (cadera, pecho, cabeza, brazo, mano, muslo y pie de un lado): haz clic en él en la vista 3D (Modo Pose) o en la lista. Los huesos entre los elegidos (columna, cuello, clavícula, antebrazo, espinilla y las torsiones), el otro lado por el espejo y los dedos los completa el Tlender. Saltar este deja un paso sin hueso; Cancelar guía vuelve al mapa de antes. Preparar personaje abre la guía solo cuando faltan roles principales.
- El informe muestra la clase (humanoide, casi humano, cuadrúpedo, no humano o mecánico), cómo se encontró, cuántos de los 15 roles principales tienen hueso y cuáles faltan. En Roles y huesos aparece la lista, con la confianza de cada uno.
- La clase dice para qué movimiento sirve el rig. Humanoide: tiene todos los roles principales, proporciones de persona y ningún miembro de más; el movimiento de persona sirve directo. Casi humano: un bípedo al que le falta algo (manos, cabeza), con miembros de más (cuatro brazos, cola, alas) o con brazos y piernas fuera de las proporciones de una persona; sirve con ajustes. Cuadrúpedo: columna en horizontal y patas delante y detrás. No humano: tres o más pares de patas (araña, insecto) o solo cadenas (serpiente, tentáculos); las patas pasan a ser las cadenas leg_1, leg_2... de delante hacia atrás. Mecánico: huesos con nombres de piezas de máquina (pistón, engranaje, cadena, cable).
- Verificar rig: en el panel Verificar rig de la armature aparece también la sección Definición de personaje, con la clase, su motivo y la lista de lo que conviene revisar: rol principal que falta (con el motivo y el hueso candidato), hueso que ya no existe, rol en duda, rol solo de un lado, pose de reposo que no es T ni A, manos sin dedos, miembros de más y mapa sin límites de articulación. Hacer clic en un elemento selecciona el hueso. Quitar del mapa los huesos que no existen corrige los roles que apuntan a huesos borrados.
- Lo que sobra en cadenas largas se vuelve una cadena genérica con nombre: cola, patas delanteras de un cuadrúpedo, tentáculos, alas, orejas.
- Guardar mapa y Cargar mapa escriben y leen un archivo .tlmap, para reutilizarlo en rigs con los mismos nombres. Quitar definición borra el mapa.
- Pantalla de correspondencia (botón en el panel): abre una ventana con la silueta del personaje (de persona, vista de frente, o de cuadrúpedo, vista de lado) y un punto por rol, en el color de su confianza: verde es seguro, amarillo es duda, rojo es un rol principal sin hueso, gris es un rol opcional sin hueso. Los dedos están en dos manos al lado del cuerpo. Para corregir un rol, arrastra un hueso de la lista de la derecha encima del punto, o haz clic en el punto y usa Usar hueso activo (el hueso seleccionado en la vista 3D o en la lista); dos clics en un hueso de la lista también dan el hueso al rol seleccionado. Limpiar rol quita el hueso. Un rol elegido así queda marcado como elegido a mano y no cambia cuando el rig se analiza de nuevo.
- En la misma pantalla: Reflejar I > D y Reflejar D > I copian los roles de un lado al otro (por el nombre del hueso o, sin lado en el nombre, por su lugar), Poner en T-pose, Guardar mapa y Cargar mapa, y Recordar para rigs con los mismos nombres, que guarda el mapa en la carpeta de configuración: un rig sin mapa que tenga los mismos nombres de huesos recibe ese mapa al analizarse, en cualquier proyecto.
- Esqueletos conocidos: Tlender conoce las articulaciones de los esqueletos en los que suele venir el movimiento: Kimodo SOMA (30 articulaciones), SMPL y SMPL-X, Mixamo, el maniquí de Unreal Engine 5 y los BVH del CMU. Cuando un rig sin mapa es uno de ellos, Analizar rig usa el mapa listo del esqueleto en vez de adivinar (en SOMA, LeftLeg es el muslo; en Mixamo, es la pantorrilla). En la pantalla de correspondencia, Esqueleto conocido y Aplicar dan el mapa listo a mano, para un rig con huesos de más. Son solo tablas de nombres: ningún archivo de esos esqueletos viene con Tlender, y SMPL y SMPL-X, que tienen licencia de investigación, solo sirven para leer archivos que ya tienes.
- Vista previa con movimiento de prueba (en la pantalla de correspondencia y en el panel Retarget): pone al lado del personaje un muñeco con el esqueleto SOMA dando un paso en el sitio, lo convierte en la fuente del retarget y enciende la vista previa. Reproduce la animación y mira al personaje copiar el muñeco: un rol cambiado se ve al instante. El muñeco es un objeto común, que borras cuando quieras, y la vista previa se apaga en el panel Retarget.
- Un VRM importado con la opción activada llega con el mapa humanoid del archivo.
- Pose de referencia: el panel dice en qué pose descansa el rig (T, A u otra, por el ángulo de los brazos) y guarda, para cada rol, la orientación del hueso en la pose T. Poner en pose T posa los huesos del mapa con los brazos rectos en horizontal y las piernas rectas hacia abajo; Poner en pose A hace lo mismo con los brazos 45 grados por debajo. En un rig de control son los controles FK los que reciben la pose (un miembro en IK no la sigue; pásalo a FK antes). Es una pose común: se puede deshacer, poner keys y editar.
- Límites de las articulaciones: Límites humanos da a cada rol el rango de movimiento de una persona, medido contra la pose T en tres ángulos (flexión, abducción y torsión): rodilla y codo solo se doblan hacia un lado, de 0 a 150 grados. Con un hueso con rol activo, el rango de su articulación aparece para editar, con el ángulo actual al lado. El panel dice cuántas articulaciones están fuera del límite, y Limitar la pose las lleva dentro sin tocar el resto. Los límites no actúan solos: la pose solo cambia cuando lo pides. Los límites de IK del hueso siguen aparte.
- Masas y centro de masa: Masas estándar da a cada parte del cuerpo su fracción de la masa (tablas de medidas del cuerpo humano); Masas por la malla la mide por el volumen de la malla que deforman los huesos. Con masas, el panel muestra el centro de masa de la pose actual, en el espacio de la armature.
El mapa se guarda en el .tlend junto con la armature. Es solo información: no cambia la evaluación del rig, las keys ni el archivo de quien no lo usa.
@see autorig pose-tools picker pose-drag retarget

## Pose por arrastre {#pose-drag}
@tags pose por arrastre asas fijaciones cuerpo entero ik fbik pies en el suelo espejo restablecer region dedos puno arrastrar mano pie cadera pecho cabeza codo rodilla opcional auto key
Herramienta opcional: solo aparece con Preferencias > Animación > Pose y movimiento > Herramientas de personaje activado. Desactivado, no hay pestaña, asa ni atajo de ella, y el Modo Pose queda exactamente como siempre fue.
Con ella posas al personaje arrastrando la mano, el pie, la cadera, el pecho o la cabeza, y el cuerpo entero acompaña. Lo que sale es una pose común: rotaciones en los huesos (y la posición de la cadera), como la que harías girando hueso por hueso, y con Auto Key activado fotogramas clave comunes en la capa activa, editables en el Graph Editor, el Dope Sheet y el NLA.
- Entra en el Modo Pose y abre la pestaña Pose por arrastre del panel lateral de la vista 3D (N). Si el rig aún no tiene definición de personaje, Preparar personaje analiza el rig y pone los límites humanos y las masas predeterminadas (una vez; queda en el rig).
- Marca Pose por arrastre: las asas aparecen sobre el personaje. El lado izquierdo en tono cálido, el derecho en tono frío, el centro en amarillo. Las asas más pequeñas son las pistas de codo y rodilla.
- Arrastrar un asa mueve esa parte y el cuerpo cede lo necesario. Alt + arrastrar gira el asa en su lugar (la mano, el pie, la cabeza para mirar, la cadera). Botón derecho o Esc cancela y la pose vuelve. Cada arrastre es un paso de deshacer.
- Hacer clic en un asa la fija o la libera (se vuelve un cuadrado). Un asa fijada no se mueve mientras se arrastran las otras; la mano, el pie y la cabeza fijados también mantienen la orientación. Fijar los dos pies y Liberar todo están en la pestaña.
- Pista de codo o de rodilla: arrástrala para elegir hacia dónde se dobla el miembro; la mano o el pie queda donde está.
- Pies en el suelo (activado): el pie que está en el suelo queda plantado mientras se arrastra otra parte, la cadera baja si la pierna no alcanza y ningún pie pasa por debajo de la Altura del suelo.
- Torso firme (activado): arrastrando un pie o una mano, la cadera y el pecho mantienen la dirección que tenían y el miembro se dobla; un pie que pasa del alcance de la pierna se detiene en su límite en lugar de girar el cuerpo, y una mano solo gira el torso lo que necesite para llegar. Con el rig de control la herramienta también es más ligera: todo el rig solo se recalcula cuando un control depende de lo que se acaba de escribir.
- Espejo en vivo: el asa del otro lado acompaña, reflejada en X.
- Límites de las articulaciones (activado): valen los límites de la Definición de personaje. Con el pie plantado y los límites activados, agacharse recto hacia abajo se detiene cuando el tobillo llega a su límite, como en una persona; lleva la cadera un poco hacia atrás o desactiva los límites.
- Equilibrio: mantiene el centro de masa sobre los pies plantados. Los dedos acompañan: los dedos también ceden cuando se arrastra la mano.
- Reflejar la pose: copia un lado al otro o invierte la pose entera.
- Restablecer por región (todo el cuerpo, brazo, pierna, columna, cuello y cabeza, los dedos de cada mano): a la pose de Referencia (pose T), al Reposo del rig o a la Clave anterior (la pose del último fotograma clave antes del fotograma actual).
- Dedos: Mano abierta, Relajada, Puño, Señalar, Pinza y Agarrar, para una mano o las dos, con Peso (0,5 de Puño es medio puño).
- En un rig de control (el auto-rig de Tlender, un Rigify importado) la pose va a los controles, y las claves de Auto Key también: los controles FK del miembro que está en FK, el control de IK y el polo del miembro que está en IK, el torso para la cadera. Los huesos internos del rig no reciben claves. La sección Rig de control de la pestaña tiene: Respetar el IK del rig (activado: el miembro en IK sigue en IK y la herramienta mueve el control de IK y el polo, sin cambiar el modo del rig), Hornear en los huesos (los huesos de deformación también reciben la pose y las claves, para que la pose valga sin el rig) y Pasar miembros a FK (pone en FK lo que el rig tiene en IK, manteniendo la pose). En el auto-rig, la columna que está en la curva (IK_FK 0 en el torso) queda como está y el cuerpo se ajusta por el torso, los brazos y las piernas; con la columna en FK también cede. En Rigify, Auto-Rig Pro y AdvancedSkeleton el miembro en IK se mueve por el control de IK del propio rig (foot_ik.L, c_foot_ik.l, IKLeg_L...) y por el polo.
- Selector de personaje y Panel de rig: con la herramienta activada, Alt + clic en un botón del Selector de personaje fija o libera el asa de ese control (un control FK, el control de IK de la mano o del pie, el polo, el torso) y el botón fijado recibe un marco oscuro; el clic sin Alt selecciona como siempre. La pestaña Panel de rig tiene la casilla Asas de pose por arrastre y, en un rig de control, Respetar el IK del rig. Las asas aparecen con el color que el rig da al control.
- Dónde aparece la herramienta en cada modo de interfaz (solo con las herramientas de pose activadas y una armature en el Modo Pose): un botón en la barra de herramientas de la vista 3D (T), que en el perfil Maya es la Tool Box; en el perfil Maya, botones al final de la pestaña Animation de la Shelf (Pose por arrastre, Fijar los dos pies, Liberar todo) y, en el Channel Box, el asa elegida (cuál es, Fijado, y su posición); una entrada al final del menú Pose; y, en cualquier perfil, el botón derecho sobre un asa abre su menú (Fijar o Liberar, Reflejar este lado al otro, Volver la región a la pose de referencia, Fijar los dos pies, Liberar todo). Los menús, botones y atajos de animación que ya existían quedan donde estaban.
- Bloqueos en el tiempo (en la misma pestaña): elige el pie o la mano en Fijar, el Inicio, el Fin y la Transición, y Bloquear en el intervalo sujeta esa parte donde está en el fotograma de Inicio hasta el de Fin, con el cuerpo ajustándose fotograma a fotograma (los límites de las articulaciones valen); un pie que resbalaba queda quieto. Alcance: después de arrastrar la mano o el pie en un fotograma, Alcance lleva ese cambio a los fotogramas de alrededor, disminuyendo suavemente hasta el Radio. Los dos graban keys comunes en una capa aditiva llamada Bloqueos, creada cuando no existe: el peso de la capa mezcla la corrección con la animación de abajo, que no cambia, y borrar la capa la deshace. En un rig de control las keys van a los controles.
El rostro queda fuera: la mandíbula y los ojos no entran, la cabeza solo gira. Las fijaciones y las opciones valen para la sesión y no van al archivo.
@see character-definition pose-tools anim-layers keyframes

## Retarget {#retarget}
@tags retarget retargetear animacion otro personaje mocap captura fuente destino roles cadenas escala cadera pies manos contacto de pie resbalar capa vista previa opcional
Herramienta opcional: solo aparece con Preferencias > Animación > Pose y movimiento > Herramientas de personaje activado. Apagado, el panel no existe y nada de ella se ejecuta.
El retarget pasa la animación de un personaje a otro, aunque los rigs tengan nombres de huesos, orientaciones de huesos, proporciones y números de huesos distintos. Los dos necesitan una definición de personaje (Analizar rig). El panel Retarget está en la pestaña Datos de la armature, debajo de Definición de personaje; la armature del panel es el destino.
- Fuente: elige la armature que tiene el movimiento (un clip importado, otro personaje). Si no tiene definición de personaje, Analizar la fuente lo resuelve.
- Cómo funciona: cada hueso del destino recibe el giro que hizo el hueso del mismo rol de la fuente desde la pose T, así que la pose de reposo de cada rig (T o A) y el roll de los huesos no importan. La columna, el cuello y las cadenas con el mismo nombre (una cola) funcionan con números de huesos distintos: el giro se reparte a lo largo de la cadena. La cadera se desplaza en proporción a la altura de la cadera de cada uno.
- Pies por alcance (activado): después de las rotaciones, los pies van exactamente adonde están los pies de la fuente, a la escala del destino, y las piernas se ajustan. Es lo que mantiene los pies en su sitio cuando las piernas tienen otra proporción.
- Manos: Como las deje la rotación; Alcance desde el hombro (por defecto: la mano queda en la misma dirección y a la misma fracción del alcance del brazo que en la fuente); Lugar en el espacio (para manos que tocan el suelo o un objeto).
- Sujetar pies en contacto (activado): un pie bajo y quieto queda sujeto donde pisó mientras dura el contacto, y no resbala. Al dejar el suelo, lo que queda desaparece en pocos fotogramas.
- No atravesar el suelo (activado): ningún tobillo baja de la altura que tiene con el pie en el suelo.
- Dedos: retargetea los dedos cuando los dos rigs los tienen. Límites de las articulaciones: hace valer los límites del destino al ajustar los pies y las manos (apagado por defecto, para que el clip entre como es).
- Vista previa: muestra el destino en la pose retargeteada del fotograma actual, sin keys; cambia de fotograma o reproduce la animación para verla. Apagarla devuelve la pose de antes. Poner la fuente al lado mueve el objeto de la fuente al lado del destino, para ver los dos juntos.
- Pasar el rig a FK (solo en un rig de control): antes de grabar, pasa a FK los miembros y la columna que el rig tiene en IK, manteniendo la pose, para que todas las articulaciones reciban el movimiento. Apagado, el rig queda como está: los miembros en IK se llevan por sus controles de IK, y lo que el rig no deja posar (la columna del auto-rig en su modo de curva) queda como estaba; el informe del panel dice cuántas articulaciones quedaron fuera.
- Retargetear a una capa nueva: graba el tramo de Inicio a Fin (cada Paso fotogramas) en una capa de animación nueva con el nombre de la fuente. Son keys comunes de rotación (y de posición en la cadera), editables en el Graph Editor y el Dope Sheet; el peso de la capa mezcla el resultado con lo que hay debajo, y borrar la capa lo deshace todo. En un rig de control (auto-rig de Tlender, Rigify) las keys van a los controles.
Con proporciones iguales el resultado es el de la fuente, articulación por articulación. Con proporciones distintas los pies y las manos quedan en sus destinos y las articulaciones intermedias (rodillas, codos) quedan donde lo permite la longitud de los huesos del destino.
@see character-definition pose-drag anim-layers keyframes bvh

## BVH (captura de movimiento) {#bvh}
@tags bvh mocap captura de movimiento importar exportar clip json contactos pies retarget arrastrar archivo opcional
Herramienta opcional: solo aparece con Preferencias > Animación > Pose y movimiento > Herramientas de personaje activado. Apagado, las entradas de BVH no existen.
BVH es el formato de texto de los clips de captura de movimiento: un esqueleto y una línea de números por fotograma. Con las herramientas activadas, Archivo > Importar y Archivo > Exportar reciben la entrada Captura de movimiento BVH (.bvh), el panel Retarget recibe Importar BVH y Exportar BVH, y se puede soltar un archivo .bvh en la ventana.
- Importar: el clip pasa a ser una armature nueva, con el nombre del archivo, un hueso por articulación y keys comunes (rotación en toda articulación, posición en las que tienen canales de posición). El archivo suele venir en centímetros y con Y hacia arriba; Tlender lo convierte a metros y Z hacia arriba (la escala se adivina por el tamaño del esqueleto).
- Con un personaje con definición de personaje como destino (la armature activa, o la del panel Retarget): si el clip es de otro rig, la armature del clip se analiza, pasa a ser la fuente del retarget y el clip se retargetea al personaje en una capa nueva; si el clip es del mismo rig (las articulaciones tienen los nombres de los huesos del personaje), las keys van directo a él, en una capa nueva. Todo es un paso de deshacer.
- JSON al lado: un archivo con el mismo nombre y extensión .json trae lo que el BVH no lleva: fps, número de fotogramas, esqueleto de origen y los contactos de los pies por fotograma. Cuando existe, el retarget usa esos contactos para sujetar los pies.
- Exportar: graba la animación de la armature en el intervalo de la escena, una articulación por hueso (en un rig de control, solo los huesos de deformación), en centímetros y Y hacia arriba, con el JSON al lado. Leerlo de vuelta da las mismas articulaciones en los mismos lugares.
El BVH guarda solo las articulaciones y los giros: la punta y el roll de cada hueso no van en el archivo, y los huesos de la armature importada apuntan a la articulación hija.
@see retarget character-definition anim-layers motion-check

## Mocap por video (pestaña Mocap) {#mocap}
@tags mocap captura de movimiento video webcam celular movil drone camara sincronizar calibrar rastrear limpiar aplicar cara cuerpo dedos manos qr code take tlmocap esqueleto retarget arkit
La pestaña Mocap saca el movimiento del cuerpo, de los dedos y de la cara de videos comunes: archivos, la webcam del PC y celulares con Tlender Mobile, uno o varios a la vez (más cámaras, mejor). Un asistente de 6 pasos está en la barra de arriba; el número de cada paso se pone verde cuando está listo, azul mientras corre, amarillo cuando un paso anterior cambió y rojo cuando falló. Por defecto lo hace todo solo: un paso corre la primera vez que se abre, y Hacer todo corre desde el principio hasta la limpieza. Cada paso se puede rehacer sin perder los demás; el ajuste fino queda plegado.
- 1. Fuentes: arrastre videos a la pestaña o use Agregar videos. Webcam abre la cámara del aparato y Grabar graba; Celulares muestra un código QR: apunte la cámara del celular hacia él (Tlender Mobile se abre y se vuelve cámara de este PC por Wi-Fi, ya con el mismo reloj). Cada fuente es una tarjeta con miniatura y el papel Cuerpo, Cara o Los dos, sugerido solo (cara grande = Cara). La primera vez se descargan las redes de IA (Descargar modelos); nunca vienen en el paquete.
- 2. Sincronizar: las fuentes en una línea de tiempo con la forma de onda del sonido y el movimiento de la persona, alineadas por el sonido, por la luz (un flash) y por el movimiento, con la confianza de cada una. Arrastrar una fuente corrige a mano; Marcar palmada las alinea todas en el instante del cursor (una palmada, una claqueta).
- 3. Calibrar: con 2 o más cámaras fijas, se encuentran por el propio cuerpo del actor, sin tablero; la vista 3D muestra las cámaras alrededor de él. La altura del actor da la escala (automática: 1,75 m). Con una sola cámara, el suelo y la profundidad salen del rastreo.
- 4. Rastrear: el esqueleto sobre cada video y en 3D, los dedos (varias cámaras) y las formas ARKit de la cara. La barra de abajo pinta cada tramo de verde (bueno), amarillo (regular) o rojo (malo), y el motivo aparece al pasar el ratón: oclusión, fuera de cuadro, desenfocado u oscuro, nadie en el cuadro, pocas cámaras.
- 5. Limpieza: suaviza sin borrar los golpes, fija los pies en el suelo y las manos quietas y no deja que nada atraviese el suelo. Para un tramo malo, arrastre en la barra con Shift (en táctil, solo arrastre) y use Rehacer solo este tramo, Puente sobre el tramo o Suavizar el tramo. Antes y después muestra los dos.
- 6. Aplicar: el cuerpo en el esqueleto listo Mocap Tlender o en un personaje con definición de personaje (retarget), la cara en una malla con las formas ARKit, en una capa de animación nueva. Guardar el take guarda el original (.tlmocap: fuentes, sincronía y resultados) para aplicarlo de nuevo a otro personaje.
- En Tlender Mobile es la misma pestaña, adaptada al tacto: el celular graba, se vuelve cámara de un PC (por el código QR o por la dirección) y corre los mismos pasos.
@see retarget character-definition live-capture anim-layers

## Motion Check {#motion-check}
@tags motion check verificar movimiento pie resbalando articulacion saltando pie atravesando el suelo limite superado corregir capa correccion ir al fotograma opcional
Herramienta opcional: solo aparece con Preferencias > Animación > Pose y movimiento > Herramientas de personaje activado. Apagado, el panel no existe.
El panel Motion Check está en la pestaña Datos de la armature, debajo de Retarget. Verificar movimiento reproduce el intervalo de la escena por la definición de personaje y lista lo que parece mal:
- Pie resbalando: un pie en el suelo que se mueve a lo largo de él (cm/s). Un paso dado bajo y rápido no cuenta.
- Articulación saltando: una articulación que gira mucho en un solo fotograma y vuelve, o cuyo cuaternión cambia de signo (la misma pose escrita con el signo opuesto, que hace que la interpolación dé la vuelta larga).
- Pie atravesando el suelo: el tobillo por debajo de la altura que tiene con el pie en el suelo (cm).
- Límite de articulación superado: una articulación más allá de su límite de la Definición de personaje (grados), por ejemplo la rodilla doblándose hacia atrás.
Hacer clic en un elemento va a su peor fotograma y selecciona el hueso. Corregir (en cada elemento) y Corregir todo graban la corrección como keys comunes en una capa aditiva llamada Corrección, creada cuando no existe: el pie que resbala queda sujeto donde pisó mientras sigue en el suelo, el pie que atraviesa el suelo sube (el cuerpo sube con él), la articulación que salta pasa del fotograma de antes al de después sin el salto, y la articulación más allá del límite vuelve dentro de él. La animación de abajo no cambia; quitar el peso de la capa o borrarla deshace las correcciones.
@see character-definition retarget anim-layers

# AnimGraph {#animgraph}
El AnimGraph construye la animación a partir de clips y reglas, como los grafos de animación de los motores de juego.

## Qué es el AnimGraph {#animgraph-overview}
@tags animgraph grafo estados logica locomocion
Un AnimGraph es un grafo de nodos que calcula la pose de una armature en cada fotograma: reproduce clips (actions), mezcla, cambia de estado según parámetros y aplica IK, mirar a y resortes.
- Créalo en Propiedades > Objeto > Animación > AnimGraph (+) y activa "AnimGraph activo".
- En la línea de tiempo el resultado es determinista: saltar a un fotograma da la misma pose que reproducir hasta él. Los parámetros pueden tener claves.
- En la vista previa en vivo, el grafo corre en tiempo real y cambias los parámetros con controles y teclas.
Desactivar "AnimGraph activo" devuelve la armature al reposo más sus propias claves.
@see animgraph-editor animgraph-nodes

## Editor de AnimGraph {#animgraph-editor}
@tags editor nodos conectar anadir animgraph
El espacio de trabajo AnimGraph muestra el editor. A la izquierda están las pestañas Parámetros y Detalles; el grafo está en el centro.
| Atajo | Acción |
|---|---|
| {key:AGE_ADD} o clic derecho | Añade un nodo (con búsqueda). |
| {key:AGE_DELETE} | Borra los nodos seleccionados. |
| {key:AGE_DUPLICATE} | Duplica. |
| {key:AGE_SELECT_ALL} | Selecciona todo. |
| {key:AGE_FRAME_ALL} | Encuadra el grafo (o la máquina de estados). |
| {key:AGE_ENTER} | Entra o sale de la máquina de estados activa. |
Arrastra de una salida a una entrada para conectar; conecta la pose final a la Pose de salida. Durante la reproducción cada nodo muestra su peso y su tiempo actuales y las conexiones activas se iluminan.
@see animgraph-nodes state-machines animgraph-params

## Nodos del AnimGraph {#animgraph-nodes}
@tags clip blend space mezcla aditivo espejo ik mirar resorte valor
| Grupo | Nodos |
|---|---|
| Fuentes de pose | Reproducir clip, Clip en el tiempo, Clip aleatorio, Blend space 1D y 2D (clips sincronizados por fase), Animación con claves, Pose de reposo. |
| Mezclas | Mezclar poses, por booleano, por índice, Mezcla por huesos (un brazo saludando sobre la carrera), Crear aditivo y Aplicar aditivo, Máquina de estados. |
| Procedural | Reflejar pose, Velocidad del tiempo, IK de dos huesos, Mirar a, Transformar hueso, Resorte (jiggle, en el espacio del mundo). |
| Valores | Parámetro, Matemáticas, Mapear rango, Comparar, Lógica, Tiempo del grafo, Suavizar valor, Oscilador. |
El panel Detalles muestra los ajustes del nodo activo (clip, huesos, ejes, velocidad, repetir, reflejar...).
@see state-machines animgraph-params

## Máquinas de estados {#state-machines}
@tags estado transicion condicion crossfade inercializacion cualquier estado
Una Máquina de estados cambia de pose según reglas. Entra en ella con {key:AGE_ENTER} o doble clic.
- Cada estado tiene un clip (o la entrada del nodo con el mismo nombre) y una velocidad. Uno de ellos es el Estado de entrada.
- Las transiciones conectan estados: condiciones sobre parámetros (todas deben cumplirse), tiempo de salida, duración de la mezcla y si se puede interrumpir.
- Cualquier estado: transiciones que salen desde cualquier estado (saltar, morir...).
- Mezcla: crossfade (se evalúan las dos poses) o inercialización (solo el estado nuevo, y la diferencia decae: más barato y sin pies deslizándose).
Durante la reproducción, el estado activo se ilumina y la transición en curso muestra su progreso.
@see animgraph-params animgraph-editor

## Parámetros y vista previa en vivo {#animgraph-params}
@tags parametro float int booleano disparador tecla vivo grabar
Pestaña Parámetros: crea parámetros Decimal, Entero, Booleano o Disparador y úsalos en los nodos (nodo Parámetro) y en las condiciones.
- El valor de un parámetro puede tener claves (botón al lado): el grafo sigue la línea de tiempo. Un valor animado aparece en verde, y cambiarlo graba una clave en el fotograma actual.
- Ajustes: rango (mín./máx.) y las teclas + y - para controlarlo en vivo.
- El botón de reproducir de la cabecera activa la vista previa en vivo: el grafo corre en tiempo real y las teclas cambian los parámetros.
- El botón de grabar, con la línea de tiempo reproduciéndose, convierte los valores en vivo en claves.
@see animgraph-overview state-machines

# Partículas y física {#physics}
Sistemas de partículas, campos de fuerza y colisión.

## Sistemas de partículas {#particles}
@tags particulas particles sistema emisor emitter lluvia chispas polvo explosion humo enjambre nieve fuente preajuste millones gpu
Un sistema de partículas emite puntos desde una malla (el emisor), como el sistema de partículas de Blender. Cada sistema es un elemento Particle System en la pila de modificadores del emisor, y sus ajustes están en Propiedades > Partículas.
- Añadir > Partículas crea un emisor listo para un efecto: Lluvia, Chispas, Polvo, Explosión, Humo (puntos), Enjambre, Nieve y Fuente. En un objeto existente: pestaña Partículas > + y elija el Preajuste.
- Emisión: número de partículas, fotogramas de inicio y fin, vida y vida aleatoria. La partícula n nace en inicio + (fin - inicio) x n / número, siempre en el mismo lugar y a la misma hora: la simulación es determinista.
- Fuente: vértices, caras (por el área, con Distribución uniforme) o volumen; Jittered las reparte por igual, Aleatoria las sortea.
- Velocidad: por la normal, por la tangente, alineada a los ejes del objeto, por la velocidad del emisor y aleatoria (m/s).
- Física Newtoniana: masa, tamaño, arrastre, browniano, amortiguación, carga y el integrador (Euler, Punto medio, RK4, Verlet); Paso de tiempo (0,04 s por fotograma, como en Blender) y subfotogramas. Ninguna: las partículas siguen al emisor. Enjambre: reglas de separación, alineación, cohesión, objetivo y depredador.
- Rotación: orientación inicial, aleatoria, fase y velocidad angular.
- Visualización en el viewport: Punto, Renderizado (lo que muestra el render), Círculo, Cruz, Ejes, Esfera (del tamaño de la partícula) y Objeto (el objeto o la colección del render, aunque el render sea otro); color por el material, la velocidad o la edad; porcentaje mostrado. Los objetos se instancian en la GPU; por encima del Límite de triángulos el viewport muestra solo una parte de las partículas.
- Render: Esferas (Halo, del tamaño de la partícula, con el material del slot elegido), Objeto (una copia del objeto en cada partícula) o Colección (un objeto de la colección en cada partícula: en secuencia, Elegir al azar, o Usar recuento con cuántas veces entra cada objeto; Colección entera pone toda la colección en cada partícula). Rotación del objeto y Escala del objeto mantienen la rotación y la escala del propio objeto, como en Blender. Desactive Mostrar el emisor para ver solo las partículas en el render.
- Colisión entre partículas: las partículas se empujan (tema de abajo).
- Simular en la GPU (activado): el viewport simula y dibuja millones de partículas en la tarjeta gráfica, sin pasar por la CPU. El enjambre y la expresión corren en la CPU.
| Física | Qué es |
|---|---|
| Newtoniana | Gravedad de la escena, campos de fuerza, arrastre y colisiones. |
| Ninguna | Quedan pegadas al emisor. |
| Enjambre | Vuelan en bandada (boids), evitando colisiones. |
> Los números coinciden con los de Blender 5.1 en las mismas condiciones (gravedad, integradores, campos, rebotes).
@see particle-modules force-fields particle-cache collision

## Módulos y expresión {#particle-modules}
@tags modulos niagara turbulencia curl ruido vortice atractor viento arrastre limite velocidad suelo caja matar tamano color vida expresion wrangle houdini
Los módulos son fuerzas y reglas solo de este sistema, en orden, como los módulos de Niagara: Propiedades > Partículas > Módulos > Añadir módulo. Las posiciones están en el espacio del emisor.
| Módulo | Qué hace |
|---|---|
| Turbulencia | Ruido curl (remolinos sin fuentes ni sumideros): fuerza, escala, velocidad y octavas. |
| Vórtice | Gira alrededor de un eje y tira hacia él. |
| Atractor | Tira hacia un punto, con radio. |
| Viento | Arrastra hacia la velocidad del viento, con ráfagas. |
| Arrastre | Frena (lineal y cuadrático). |
| Limitar velocidad | Máxima y mínima. |
| Suelo | Un plano en Z que rebota, con fricción, o mata. |
| Caja que mata | Mata dentro o fuera de una caja. |
| Tamaño / Color a lo largo de la vida | Del nacimiento a la muerte, en todo modo de visualización y en el render: las esferas y los objetos instanciados sin material toman el color del módulo; en un material, Información de la partícula > Color o Información del objeto > Color lo leen. |
| Expresión | Activa el panel Expresión. |
- Expresión: una asignación por línea, como el POP Wrangle de Houdini: `vz = vz + 2 * sin(t)`. Escribe px py pz vx vy vz size y lee también age, life, id, t y rand. Corre en la CPU después de cada paso.
@see particles

## Campos de fuerza {#force-fields}
@tags campo de fuerza force field viento wind vortice vortex magnetico armonico carga lennard jones turbulencia arrastre drag caida falloff gravedad
Añadir > Campo de fuerza crea un empty con un campo, como en Blender; en cualquier objeto, Propiedades > Física > Campo de fuerza.
| Tipo | Qué hace |
|---|---|
| Fuerza | Empuja (fuerza positiva) o atrae (negativa) desde el centro; con 1/r² como la gravitación. |
| Viento | Sopla a lo largo del Z del objeto, desde su plano. |
| Vórtice | Gira alrededor del Z del objeto. |
| Magnético | Desvía las partículas en movimiento. |
| Armónico | Un resorte hasta el centro, con amortiguación y longitud en reposo. |
| Carga | Atrae o repele por la carga de las partículas. |
| Lennard-Jones | Repulsión de cerca, atracción de lejos. |
| Turbulencia | Ruido con tamaño. |
| Arrastre | Frena, lineal y cuadrático. |
- Caída: Esfera, Tubo o Cono, potencia, distancias mínima y máxima, dirección Z (ambos lados, solo +Z o solo -Z), ruido y flujo.
- Los pesos de cada tipo están en el sistema: Partículas > Pesos de los campos (la gravedad también).
- La gravedad de la escena (-9,81 m/s² en Z) está en Física > Gravedad de la escena.
@see collision particles

## Colisión {#collision}
@tags colision collision rebotar rebote amortiguacion friccion permeabilidad adherencia matar colisionador
Una malla con el modificador Collision (Propiedades > Física > Colisión) hace que las partículas reboten en ella.
- Amortiguación (0: rebote perfecto), fricción, sus versiones aleatorias, permeabilidad (probabilidad de atravesar), adherencia y Mata las partículas.
- En el sistema: Integración y colisión > Colisionar con los objetos de colisión, Colisionar por el tamaño (el radio es el tamaño de la partícula) y Morir al colisionar.
- La malla cuenta tal como está en el fotograma (deformada, animada).
@see force-fields particles particle-collision

## Colisión entre partículas {#particle-collision}
@tags colision entre particulas self collision apilar pila esfera radio forma objeto elasticidad friccion adherencia dem pbd
Con Propiedades > Partículas > Colisión entre partículas activado, las partículas del sistema se empujan unas a otras y se apilan. Es un solver de contactos por posición (como FleX y los contactos de Houdini) en una cuadrícula rehecha en cada subpaso, igual en la CPU y en la GPU, y determinista.
- Forma Esfera: el radio es el tamaño de la partícula por un factor, o un Radio personalizado.
- Forma del objeto: la partícula colisiona por la forma del objeto instanciado (o de un Objeto de la forma elegido; en una colección, cada partícula por la de su objeto). La forma se vuelve un conjunto de esferas (Esferas por forma, hasta 64): más esferas siguen mejor la superficie y cuestan más. El panel muestra el error medio de las formas. Con Rotación activada, las partículas giran con los contactos.
- Elasticidad (0: se paran, 1: rebote completo), Fricción, Amortiguación, Adherencia (las partículas quedan juntas) e Iteraciones (más = pilas más firmes).
- Colisionar con los sistemas: los sistemas anteriores en la lista se vuelven obstáculos de este (ellos no sienten este). Con ellos la simulación corre en la CPU.
- Funciona con los colisionadores de malla, la caché y el bake, en la CPU y en la GPU.
@see particles collision particle-cache

## Caché y bake {#particle-cache}
@tags cache bake memoria disco fotogramas saltar determinismo checkpoint
El estado de cada fotograma queda guardado: volver en la línea de tiempo no simula de nuevo. Con muchas partículas, la memoria (Caché > Memoria) guarda un fotograma cada tanto y los del medio se simulan de nuevo desde el anterior: el resultado es idéntico.
- Cambiar un ajuste, el emisor, un campo o un colisionador limpia la caché: el siguiente fotograma mostrado simula de nuevo.
- Bake congela el sistema: todos los fotogramas del intervalo de la caché, en la memoria o en una carpeta (Caché en disco: junto al archivo .tlend, en <archivo>_particles). Liberar bake vuelve a simular.
- En la GPU, el estado y sus puntos de retorno quedan en la tarjeta; el render (F12) lee el fotograma de la GPU.
@see particles

## Líquidos {#liquids}
@tags liquido agua fluido flip apic mantaflow liquigen dominio emisor colisionador whitewater espuma spray burbujas viscosidad miel lava tension superficial presa
Agua y otros líquidos simulados en tiempo real (FLIP/APIC en la GPU, o en la CPU), como el Fluid de Blender de tipo Liquid. Una malla se vuelve **Dominio** (la caja donde vive el líquido; su malla pasa a ser la superficie del líquido en cada fotograma), **Flujo** (de donde sale el líquido o por donde se va) o **Efector** (un obstáculo, que puede moverse o ser un personaje con armature).
- Física > Líquido lo activa en una malla: la primera de la escena se vuelve Dominio, las siguientes Flujos; el tipo cambia en el panel.
- Añadir > Simulación > Líquidos tiene escenas listas (rotura de presa, gota, salpicadura, cascada, fuente, miel, lava, mercurio, pasta de dientes, baba, piscina con cáusticas, estela de barco, chorros cruzados, salpicón en la pared, llenar el cubo, olas). Objeto > Efectos rápidos > Líquido rápido convierte las mallas seleccionadas en agua dentro de un dominio.
- Reproduce la línea de tiempo (Espacio): cada fotograma se simula y queda en la caché; volver muestra la caché, saltar hacia adelante simula los fotogramas intermedios. Cambiar un ajuste deja la caché desactualizada hasta simular de nuevo. Hornear guarda todos los fotogramas (memoria o disco).
- El bake en disco graba cada fotograma en cuanto se simula (en un hilo, mientras se simulan los siguientes), sin guardar todo el bake en memoria hasta el final; en la GPU, el comienzo de cada subpaso y el primer lote del gradiente conjugado van en un solo envío (menos esperas en una GPU ocupada).
- Flujo: Geometría llena una vez en el fotograma inicial, Entrada emite en cada paso (con velocidad inicial, por la normal o el movimiento del objeto), Salida drena. Efector: Invertir lo vuelve un recipiente; Plano para objetos finos; Flota para un cuerpo rígido activo (el empuje vuelve a él).
- Tipo de líquido (Agua, Aceite, Miel, Baba, Lava, Pasta de dientes, Mercurio) ajusta viscosidad, tensión superficial y FLIP/APIC de una vez.
- Whitewater: spray, espuma y burbujas nacen donde queda aire atrapado, en las crestas de las olas y donde hay energía; se ven como puntos blancos en la vista y salen en el PLY.
- Visualización muestra la malla, las partículas (color por velocidad, viscosidad o edad) o ambas.
- Exportar e importar: partículas y whitewater en PLY (posición, velocidad y tipo), la superficie como OpenVDB (level set + velocidad), secuencias del rango de la caché; la malla de cada fotograma sale con Archivo > Exportar > Alembic. Importar partículas (PLY) pone los puntos como el líquido del fotograma inicial; Importar VDB como malla hace una malla de un level set o densidad.
- Mover el dominio, un flujo o un efector (G/R/S o el manipulador) no simula en medio del arrastre: el cuadro actual va junto con el dominio. Al soltar, el líquido se simula de nuevo por partes entre los cuadros de la interfaz (la tarea Simulando aparece en la esquina), sin trabarse. Después del bake el líquido queda unido a su dominio: mover o girar el dominio lleva el bake con él, sin simular.
- Efector > Adhesión: el líquido cerca del objeto se pega a él, acompaña su movimiento y escurre despacio. El objeto recibe el atributo "wetness" (1 donde el agua lo toca, secándose en el Tiempo de secado), que el material lee con el nodo Atributo; cada cuadro de la caché guarda el suyo.
- Con un objeto seleccionado, Añadir > Simulación > Líquidos arma la escena donde está (la base del dominio en la base del objeto).
> La resolución es el número de celdas en el lado mayor del dominio. 64 es rápido para probar; 128 a 256 da salpicaduras finas (millones de partículas en la GPU).
@see physics collision force-fields particle-cache
## Fluidos en vóxeles {#voxel-fluids}
@tags voxel vóxeles bloques minecraft agua lava gas humo vapor fuente infinita niveles masa autómata celular cubos
Líquidos y gases simulados bloque a bloque, como en Minecraft. Una malla se vuelve el **Dominio** (la caja de bloques; su malla se vuelve los bloques de cada fotograma, dibujados como el agua de Minecraft: superficie inclinada, las caras entre bloques del mismo fluido ocultas), una **Fuente** (pone o quita fluido donde está) o un **Obstáculo** (bloques sólidos).
- Física > Vóxeles lo activa en una malla: la primera de la escena se vuelve el Dominio, las siguientes Fuentes; cambia el tipo en el panel.
- Añadir > Simulación > Vóxeles tiene escenas listas (cascada de bloques, estanque llenándose, lava en bloques, humo en bloques, gas pesado, fuente termal, agua infinita). Objeto > Efectos rápidos > Líquido/Gas en vóxeles rápido convierte las mallas seleccionadas en fuentes dentro de un dominio.
- Mundo de bloques: Tamaño del bloque en metros (Bloques como máximo limita el lado mayor). Con **Toda malla es sólida**, toda malla visible dentro del dominio se vuelve bloques sólidos (el centro del bloque dentro de ella; las partes más finas que un bloque, como planos y paredes finas, también sujetan el fluido). Paredes: los lados abiertos dejan salir el fluido (el gas sale por arriba).
- Líquido, regla **Niveles (Minecraft)**: la fuente nunca se agota; cada bloque que fluye pierde un nivel por bloque (Alcance: agua 7, lava 3), cae recto y solo se esparce a los lados sobre algo sólido, yendo hacia la bajada más cercana (Búsqueda de bajadas: agua 4, lava 2). Fuentes infinitas: un bloque entre dos fuentes, sobre el suelo, se vuelve fuente. Quitar la fuente seca el agua.
- Líquido, regla **Masa**: cada bloque guarda una cantidad que cae, se nivela con los vecinos y sube cuando está apretada: el volumen se mantiene y una cuenca se llena a nivel.
- Gas: una densidad por bloque que sube (Flotabilidad positiva: humo, vapor) o baja (negativa: gas pesado), se esparce y desaparece (Disipación por segundo). Los sólidos y el líquido sujetan el gas; el líquido que entra en un bloque empuja su gas hacia arriba.
- Actualizaciones por segundo: el ritmo del líquido y del gas (el agua de Minecraft: 4; lava 2/3). Cada actualización es entera y determinista: el mismo resultado en cualquier máquina.
- Fuente: Produce líquido o gas; Siempre (bloques fuente que nunca se agotan donde está el objeto, también animado), Llenar una vez (en el fotograma inicial: con Niveles, un lago de fuentes) o Drenaje (vacía los bloques).
- Materiales: el 1.º del dominio es el del líquido, el 2.º el del gas. El atributo "density" (nodo Atributo) tiene la altura del líquido y la densidad del gas: los preajustes conectan a él el alfa del gas.
- Reproduce la línea de tiempo (Espacio): cada fotograma se simula y queda en la caché (exacto); volver muestra la caché, saltar adelante simula los fotogramas intermedios, cambiar un ajuste la desactualiza. Hornear congela todos los fotogramas.
> Bloques de 0,25 m en un dominio de unos metros se simulan al instante; 64³ bloques se reproducen a ~10 ms por fotograma.
@see liquids smoke physics
## Cuerpos rígidos {#rigid-bodies}
@tags cuerpo rigido rigid body fisica caer pila domino rebotar friccion masa densidad pasivo activo animado colision forma mundo cache bake
Objetos que caen, rebotan, se apilan y se empujan. Objeto > Cuerpo rígido > Añadir activo (o Propiedades > Física > Cuerpo rígido) y un suelo con Añadir pasivo; pulsa Espacio. Los ajustes y los números son los de Blender (Rigid Body World y el panel Rigid Body), en un solver propio hecho para muchos cuerpos.
- Tipo: Activo (lo mueve la simulación) o Pasivo (quieto, o Animado: sigue su propia animación o la armature y empuja a los activos). Dinámico apagado deja un activo quieto hasta que se encienda en la animación.
- Forma: Caja, Esfera, Cápsula, Cilindro, Cono, Envolvente convexa, Malla (para pasivos con formas cóncavas; Deformando sigue la malla deformada) y Compuesto (los hijos con cuerpo rígido, o la malla en piezas convexas).
- Fricción y Rebote (combinados por multiplicación, como en Bullet), Margen, Colecciones de colisión (solo colisionan cuerpos con una colección en común), Desactivación y Amortiguación.
- Calcular masa: la masa por el volumen de la forma y una densidad de la tabla de Blender (Hormigón, Acero, Madera...).
- Mundo de cuerpos rígidos (en el panel): Subpasos por fotograma (10, como Blender), Iteraciones, Velocidad, rango de fotogramas, Dormir en reposo (los quietos no cuestan nada), Inercia con la escala, memoria de la caché y las superposiciones Mostrar formas de colisión y Mostrar contactos.
- Cada fotograma reproducido queda en la caché: volver en la línea de tiempo no simula de nuevo y saltar hacia delante simula los fotogramas intermedios. Hornear guarda todos los fotogramas (en memoria o en una carpeta, con Hornear en disco); Hornear a fotogramas clave (Objeto > Cuerpo rígido) cambia la simulación por claves.
- Aplicar transformación deja los objetos donde la simulación los puso.
- Añadir > Simulación > Cuerpos rígidos tiene escenas listas: Dominós, Pila de cajas, Esferas cayendo, Demolición, Cadena colgante y Cadena. Objeto > Efectos rápidos > Caer con física hace caer los seleccionados sobre un suelo.
@see rigid-constraints collision

## Restricciones de cuerpos rígidos y cadenas {#rigid-constraints}
@tags restriccion rigid body constraint junta bisagra hinge punto slider piston resorte spring motor romper break pegar cadena chain eslabon
Una restricción une dos cuerpos rígidos: Propiedades > Física > Restricción de cuerpo rígido en un vacío (u Objeto > Cuerpo rígido > Conectar con los cuerpos seleccionados, que crea los vacíos).
- Tipos de Blender: Fija, Punto, Bisagra (gira en Z), Deslizante (se mueve en X), Pistón, Genérica (límites por eje), Genérica con resorte (resortes por eje, Blender 2.7 o 2.8) y Motor (velocidad objetivo lineal y angular con impulso máximo).
- Límites en metros y grados en el espacio del vacío; Desactivar colisiones entre los dos cuerpos.
- Rompible: la restricción se suelta cuando el impulso pasa del Umbral. Efectos rápidos > Pegar con rotura une los seleccionados así.
- Conectar: Seleccionados al activo, o Cadena por distancia (cada cuerpo al más cercano).
- Cadena (Objeto > Cuerpo rígido > Cadena): eslabones desde el cursor hacia abajo, entre dos objetos seleccionados (sujeta a ellos si tienen cuerpo rígido, cortada en sus superficies) o a lo largo de una curva seleccionada. Cada eslabón queda a 90° del vecino, con la punta dentro de su agujero: la junta de eslabón deja que la punta corra en el agujero, limita la torsión y la inclinación y tiene la fricción del metal, así que la cadena no gira sola, no se suelta y no se atraviesa; los eslabones pesan como acero por su tamaño y su grosor.
@see rigid-bodies
## Terreno deformable {#deformable-terrain}
@tags terreno arena tierra barro lodo nieve grava granular mpm huella pisada surco hundir criatura heightfield deformable
Con Propiedades > Física > Terreno deformable (o Añadir > Simulación > Terreno), una malla se vuelve un terreno de arena, arena mojada, tierra, barro, nieve o grava que se hunde, fluye y guarda las marcas de lo que lo toca: objetos con Colisión, cuerpos rígidos y personajes deformados por una armature.
- El terreno sigue siendo un heightfield (una altura por columna sobre la malla, que se deforma con ella). Donde algo lo toca, la capa de arriba (Profundidad activa) despierta como partículas (MLS-MPM en la GPU, o en la CPU), en bloques de 8×8 columnas; cuando lo que despertó deja de moverse, vuelve al heightfield. La masa se conserva: los granos se vuelven altura donde cayeron.
- Materiales: arena (Drucker-Prager), tierra y arena mojada (con cohesión), barro (viscoplástico: fluye despacio y conserva los surcos), nieve (se compacta y se parte) y grava. Fricción, Cohesión y Humedad cambian el comportamiento; Tamaño del grano es la resolución (granos más chicos = más partículas).
- Modo Huellas (ligero): sin partículas; lo que presiona hunde el terreno hasta su fondo, una parte del volumen va al borde (Compactación), el resto se compacta, y la Elasticidad devuelve una parte al soltar. Bueno para pisadas y ruedas en escenas grandes.
- Visualización: los granos sueltos aparecen sobre el terreno (Sueltos, Todos o Ninguno); en el render (F12) son esferas con el material del terreno.
- El material del terreno lee la imagen de atributos "granular:<objeto>:attrs" (R perturbación, G profundidad de la huella, B edad, A humedad) con un nodo Textura de imagen en No-color; el preset ya arma con ella el color removido, la humedad y el relieve.
- Simula mientras la línea de tiempo avanza y guarda los fotogramas en la caché (Caché > Memoria); un salto simula los fotogramas intermedios. El bake graba todos los fotogramas (en memoria, o junto al .tlend en <archivo>_granular).
- Los cuerpos rígidos dinámicos que caen o se apoyan en el terreno reciben el empuje de la arena de vuelta (en ambos sentidos): el peso de la arena sobre ellos y su apoyo debajo.
- Criatura saliendo de la tierra: el preset arma un terreno y una criatura con esqueleto que sube desde dentro.
- Adhesión: el barro (0,7), la tierra mojada y la nieve se pegan a los objetos que entran y salen de ellos, quedan en su superficie y caen poco a poco; la arena seca y la grava no se pegan.
- Mover el terreno o un colisionador no simula en medio del arrastre; al soltar, el terreno se rehace y se simula por partes, sin trabarse. Un terreno con bake lleva su bake con él al moverlo. Con un objeto seleccionado, Añadir > Simulación > Terreno crea el terreno debajo de él (más grande que el objeto).
- Salpicaduras: lo que cae rápido en el terreno lanza material hacia arriba y a los lados (Salpicaduras, desde la Velocidad mínima del salpicado); en el modo Rastros son terrones que vuelan y vuelven a caer, sumándose al suelo donde caen (la masa se conserva); en el modo Partículas los granos junto al impacto los lanza la propia simulación.
- Límite de picos: la superficie del terreno no sube más que esto sobre su vecindad. El material que sube pegado a un objeto que sale de la tierra (barro pegado a una criatura) o que vuela aparece como granos sueltos y montones encima, sin estirar la malla del terreno en una columna; al caer vuelve a ser suelo.
@see collision particle-cache
## Quemar y capa mojada {#burn-wet}
@tags quemar fuego llama brasa carbon carbonizar papel consumir ceniza mojado humedad agua secar capa material lluvia
Propiedades > Física > Quemar (o Objeto > Efectos rápidos > Quemar / Quemar como papel, o Añadir > Simulación > Quemar y mojar) pone el modificador Burn en una malla: un frente de fuego recorre la superficie desde donde empieza.
- Ignición: cerca de un objeto (un empty, una antorcha: enciende todo dentro del Radio por donde pasa), un grupo de vértices (peso mayor que la mitad enciende al inicio), las llamas de las simulaciones de fuego (lo que la llama toca se enciende, sobre el Umbral de la llama) y las brasas de otros objetos que arden (dentro de la Distancia para prenderse: el fuego pasa de un objeto al otro).
- El frente avanza a la Velocidad (m/s), más rápido hacia arriba (Subida), con un Ruido que lo hace irregular; cada punto arde durante el Combustible (segundos; el Grupo del combustible da la cantidad por vértice, 0 no arde). Lo mojado (el atributo de humedad de los líquidos o la capa mojada) arde despacio o no arde (Resistencia de la humedad).
- Carbonizar: un anillo chamuscado oscurece delante del frente, la brasa brilla blanca y naranja en el frente (Ancho de la brasa, Temperatura de la brasa: cuerpo negro) y lo quemado queda negro, manteniendo la forma. Consumir como papel: un anillo oscurece, el borde incandescente come el objeto (Retraso para consumir), el borde se Enrolla hacia arriba y las caras consumidas salen de la malla hasta que no queda nada.
- Apariencia: con Capa quemada sobre los materiales, el nodo Quemado se pone sobre todos los materiales del objeto (colores del carbón y del chamuscado, intensidad de la brasa, ruido del borde); en el render, el viewport renderizado y el Tiempo real. Los atributos "char", "ember", "burn" y "temperature" quedan en la malla para sus propios materiales (nodo Información de quema).
- Fuego y humo: con Alimentar el fuego, el frente emite combustible, calor y llama en los dominios de humo de la escena; Dominio de fuego alrededor crea uno. Los presets Papel ardiendo y Tronco carbonizándose ya traen el dominio.
- El estado es un tiempo de ignición por vértice: volver en la línea de tiempo muestra los fotogramas anteriores sin rehacer nada; cambiar los ajustes empieza de nuevo.
- Capa mojada (Propiedades > Física > Capa mojada, u Objeto > Efectos rápidos > Capa mojada / Empapar): donde la superficie está mojada (el Atributo, "wetness" de los líquidos), un Material mojado que usted elige se mezcla sobre los materiales, o la película de agua: oscurece (Oscurecer), brilla (Rugosidad) y puede tener Tonalidad (agua barrosa). Se seca en el Tiempo para secar después de que el agua sale; Mojado en todo deja el objeto entero mojado. Borde y Ruido rompen el borde de la mancha.
- Nodos: Capa mojada (un shader sobre otro por la humedad), Quemado (el shader con carbón, brasas y la parte consumida) e Información de quema (los atributos).
@see liquids smoke deformable-terrain
## Destrucción {#destruction}
@tags destruccion fractura voronoi cell fracture romper piezas union dano grupo vidrio madera hormigon piedra metal ladrillos escombros explotar dinamica
Propiedades > Física > Fractura rompe una malla en piezas de Voronoi (como el Cell Fracture de Blender, cientos de veces más rápido) y une las piezas con restricciones que se rompen por impulso. Las piezas se vuelven objetos con cuerpo rígido en una colección propia; el objeto entero queda oculto.
- Material: Piedra / hormigón (ruido en las caras y aristas interiores), Vidrio (astillas radiales y anillos alrededor del impacto), Madera (astillas a lo largo de la Veta), Metal (pocas piezas y una abolladura en el impacto) y Simple (celdas planas).
- Puntos: Volumen (dentro de la malla), Caja delimitadora, Vértices o Impacto (concentrados en el punto de impacto). Piezas, Semilla, Ruido de los puntos y Margen (la holgura entre las piezas). La Recursión rompe de nuevo las mayores (o las menores, o las cercanas al impacto).
- Las caras interiores usan la ranura Interior con un material propio (piedra, vidrio, madera o metal) y UV planas. Las mallas abiertas se cierran antes; una lámina (un plano) recibe un grosor.
- Romper aquí: haga clic en un punto de la superficie y el objeto se fractura desde él (el impacto queda ahí).
- Unión y conexiones: Resistencia (impulso por m² de contacto), Grupos (trozos grandes que se sueltan primero; dentro de ellos la unión es Fuerza del grupo veces más fuerte), Daño que se propaga y Daño del impacto (la unión alrededor de una rotura se debilita), Dormir hasta el impacto (las piezas solo se vuelven dinámicas cuando algo las toca), Ancla en la base (las piezas de abajo quedan pasivas), Fractura dinámica (el objeto queda entero hasta un impacto por encima del Impulso que rompe; luego las piezas toman su lugar con su velocidad) y Escombros (esquirlas lanzadas en cada rotura).
- La simulación avanza con la línea de tiempo, guarda cada fotograma en la caché y un salto simula los fotogramas intermedios. Los eventos de rotura son públicos para el humo y las partículas.
- Añadir > Simulación > Destrucción: Pared de ladrillos, Pared de hormigón, Vidrio, Tronco de madera, Placa de metal, y con una bola en una cadena que ya los golpea: Pared y bola de demolición, Ventana y bola (en Vegetación: Árbol y bola de demolición). Objeto > Efectos rápidos: Fracturar, Explotar, Hacer añicos, Astillar.
@see foliage particle-cache

## Vegetación {#foliage}
@tags vegetacion arbol arbusto hierba planta viento rama hoja mecer romper rafaga colision bosque
Añadir > Simulación > Vegetación crea árboles, arbustos y hierba que se mecen con el viento. Cualquier malla se vuelve planta en Propiedades > Física > Vegetación (su esqueleto se detecta por la forma: franjas de altura desde su parte baja).
- Cada rama es una vara con el resorte de flexión de la madera (Elasticidad y Rigidez: tronco firme, puntas blandas), la inercia de lo que está encima y Amortiguación. Las hojas son tarjetas que aletean (Aleteo de las hojas).
- El viento viene de los campos de fuerza de la escena (Viento, Turbulencia...), con Ráfagas. Los colisionadores empujan las ramas (un personaje que atraviesa un arbusto).
- Las ramas se rompen: una rama cuyo momento flector supera la Resistencia de la madera se suelta y cae. Las hojas se sueltan con viento fuerte (Fuerza que suelta la hoja) y caen flotando. Destruir suelta todas las ramas a la vez; Impacto que destruye lo hace cuando un cuerpo rígido golpea la planta, y Tronco destructible cuando la fractura dinámica de ese objeto se rompe.
- Generador: Altura, Radio, Niveles, Ramas, Ángulo, Longitud, Afinamiento, Hojas por rama, Tamaño de la hoja, Tortuosidad y Semilla (la misma semilla da la misma planta).
- Para bosques cada planta se simula en paralelo; Distancia del LOD simula las plantas lejos de la cámara con menos detalle.
@see destruction force-fields
## Campos de hierba {#grass-field}
@tags hierba grass campo cesped pasto hoja blade gpu viento rafaga pisar doblar lod densidad millones area grande sombra
Añadir > Simulación > Vegetación > Hierba (10 x 10 m) o Campo de hierba (100 x 100 m con colinas) crea un suelo con el modificador Campo de hierba; Césped, Hierba alta e Hierba seca son otros aspectos. Objeto > Efectos rápidos > Hierba en los seleccionados cubre cualquier malla, y Propiedades > Física > Campo de hierba lo activa o desactiva en una malla.
- Las hojas se crean y animan en la GPU en cada fotograma: millones de ellas en áreas grandes. Cerca, todas y con 5 segmentos; más lejos, una parte de ellas (Distancia del detalle y Caída del detalle), más anchas para cubrir el suelo y con menos segmentos; solo se dibujan los bloques que ve la cámara, hasta el Máximo en la vista.
- Densidad (hojas por m²), Altura, Ancho, Inclinación y sus variaciones; Matas agrupa la densidad en manchas. Densidad por máscara: un Grupo de vértices o el canal rojo de una Imagen por las UV (Invertir).
- Color: de la raíz a la punta, Variación del color por hoja y Manchas secas en el Color seco.
- Viento: la Brisa del propio campo (velocidad y Dirección) más los campos de fuerza de la escena (Viento, Vórtice, Turbulencia...) por la Respuesta a los campos, con Ráfagas que avanzan con el viento y el Balanceo de cada hoja.
- Interacción: los objetos que pasan por la hierba la empujan y la tumban (Todos los objetos o Solo colisionadores); se levanta en Tiempo para levantarse.
- Sombras en la vista: las hojas proyectan y reciben la sombra del Sólido. En el render (F12, vista Renderizada) las hojas que ve la cámara se vuelven triángulos con el mismo nivel de detalle (Detalle en el render), hasta el Presupuesto del render; cada hoja es un pelo de hair (Información del hair: Intercepción, Aleatorio, Color de la superficie = el color de la hoja). Material del render: vacío usa los colores de los ajustes.
@see foliage force-fields
## Fuego, humo y explosiones {#smoke}
@tags fuego humo explosion fire smoke embergen dominio emisor colisionador combustible llama vorticidad turbulencia gpu
Un objeto Volumen que simula es el dominio: el humo solo existe dentro de su caja. Cualquier malla, empty o curva puede emitir (Propiedades > Física > Emisor de humo) o bloquear el gas (Colisionador de humo). La simulación corre en la GPU cuando hay una (igual que la de la CPU) y avanza con la línea de tiempo: cada fotograma reproducido queda en la caché, saltar hacia adelante simula los fotogramas del medio.
- Añadir > Simulación > Fuego y humo: los ajustes predefinidos (vela, antorcha, chorro de fuego, llama de cocina, fogata, fuego en el suelo, incendio de petróleo, fuego de juego, fuego mágico, explosiones aérea, de artillería, de juego, mágica y de gas, fogonazo, hielo seco, chimenea, humo ligero, chorro de vapor, polvo de impacto, erupción volcánica, nebulosa), creados en el cursor 3D con el dominio, el emisor y el material.
- Objeto > Efectos rápidos > Humo rápido, Fuego rápido, Explosión rápida: los objetos seleccionados se vuelven emisores y el dominio se crea a su alrededor.
- El panel Fuego y humo del dominio tiene los cuatro controles de EmberGen (Detalle, Combustión, Turbulencia, Disipación), el color del fuego y el del humo; los paneles siguientes tienen todos los ajustes: vóxel, dominio adaptativo (la rejilla sigue al humo), paredes cerradas, combustión (ignición, quema, calor, llama, humo, expansión del gas), flotación, enfriamiento y disipación, vorticidad y ruido.
- El emisor: la forma (la malla, una primitiva exacta, las partículas del objeto o la curva), lo que suelta (densidad, temperatura, combustible, llama), la velocidad (por la normal, del movimiento, inicial), ruido y cuándo (fotogramas y ráfagas). El combustible por encima de la temperatura de ignición se quema en llama, calor, humo y expansión (las explosiones).
- Caché: el rango de fotogramas y la memoria. Bake graba un OpenVDB por fotograma (densidad, temperatura, combustible, llama; 16 bits por defecto) junto al archivo, y la escena lee de ahí hasta Liberar bake. Exportar el fotograma como VDB graba solo el fotograma actual.
- Escenas pesadas (una casa en llamas, con paredes, puertas y ventanas): las paredes quietas se voxelizan una vez y se juntan en un solo colisionador, la caja adaptativa crece con holgura (se realoca pocas veces, reutilizando la memoria de la GPU) y el bake graba los VDB en varios hilos mientras la GPU simula los fotogramas siguientes. La casa de prueba (4,8 millones de celdas, 250 fotogramas) hace el bake en ~30 s en una RTX 3060.
- Los nodos de volumen Fuego, Humo y Explosión (Editor de shaders > Añadir > Shader) dan el aspecto listo: la densidad, el color del humo, la llama como cuerpo negro (o azul, verde, morado) y el brillo del humo caliente. La llama va del rojo en el borde al naranja y amarillo en el medio (1300 K a 2800 K en Fuego). El humo de las llamas tiene tres opciones: Sombra del humo (cuánto oscurece y hace sombra), Luz propia del humo (para que aparezca en una escena oscura) y Humo del calor (el aire caliente sobre las llamas se vuelve humo aunque la simulación haya hecho poco). Información del volumen lee las rejillas.
- Mover un emisor o el dominio no simula en medio del arrastre: el cuadro actual se queda (con el dominio) y al soltar el humo se simula de nuevo por partes entre los cuadros de la interfaz. El bake vive en el espacio del dominio: moverlo lo lleva con él. Con un objeto seleccionado, Añadir > Simulación > Fuego y humo arma el efecto donde está.
@see volume-objects force-fields particles

## Objetos Volumen y OpenVDB {#volume-objects}
@tags volumen vdb openvdb rejilla grid secuencia embergen importar exportar densidad flipbook sixway juegos
Un objeto Volumen muestra un archivo OpenVDB (.vdb, o una secuencia: un archivo por fotograma, como los graban EmberGen y Blender) o el resultado de una simulación de humo. En la pestaña Física, Archivo OpenVDB elige el archivo; Secuencia, fotograma inicial, desplazamiento y modo (recortar, extender, repetir, ida y vuelta) siguen las reglas de Blender.
- Las rejillas se leen por nombre (density, temperature, flame o flames, fuel); cualquier otra queda disponible para el nodo Atributo (por nombre) en el render.
- En la vista 3D el volumen se dibuja en tiempo real (sombra propia, la luz de la escena, los objetos dentro lo cortan); en Renderizado y con F12 el trazador de rutas muestrea las rejillas dispersas (igual en la CPU y en la GPU).
- El material del volumen usa los nodos de volumen: Principled Volume multiplica la densidad y la temperatura por las rejillas, como Cycles.
- NanoVDB: Archivo > Exportar > OpenVDB con la variante "NanoVDB (.nvdb)" graba cada cuadro en el formato plano que leen los renderizadores de GPU, con las rejillas de float y de vector. Los archivos de OpenVDB 13 (el de Blender 5.3) se leen como los anteriores.
- Flipbooks para juegos: la variante "Flipbook EXR (vectores y six-way)" graba, por objeto, el atlas de los cuadros vistos de frente (<nombre>.exr, color lineal sin premultiplicar y alfa), los vectores de movimiento (<nombre>_mv.exr: la velocidad del gas vista de frente, en tiles por cuadro, x a la derecha e y hacia arriba, extendida un poco más allá del humo), las dos texturas six-way de Unity (<nombre>_6way_a.exr: R derecha, G arriba, B atrás, A alfa; <nombre>_6way_b.exr: R izquierda, G abajo, B frente, A emisión) y un <nombre>.json con la cuadrícula, los cuadros y los fps. Un motor mezcla dos cuadros moviendo cada uno por los vectores en lugar de solo fundirlos. Los vectores de una simulación vienen del solver: se simula otra vez desde el inicio para ello; un bake o un archivo sin la rejilla velocity sale sin vectores (el informe lo avisa). La variante "Flipbook (atlas PNG)" sigue igual.
- Importar flipbooks: Archivo > Importar > OpenVDB también abre un flipbook (el .json, o un atlas .exr/.png cuyo nombre diga la cuadrícula, como humo_8x8.png). Los cuadros se vuelven una secuencia de imágenes en una carpeta <nombre>_quadros al lado y van en un plano de pie mirando a -Y, con un material que muestra el color como emisión y usa el alfa; el plano reproduce un tile por cuadro de la escena, en bucle, desde el inicio de la escena.
@see smoke

## Nodos de simulación y la pestaña Simulation {#simulation-nodes}
@tags simulacion nodos embergen liquigen gas fuego humo liquido agua terreno arena lodo particulas emisor fuerza colisionador plantilla
La pestaña Simulation arma simulaciones con nodos, como EmberGen y LiquiGen: la vista 3D (Vista previa del material), los Nodos de simulación, la línea de tiempo con la caché y las Propiedades. El árbol no es un solver nuevo: crea y mantiene los objetos que las simulaciones ya usan (el dominio Volumen del gas, la caja del líquido, el plano del terreno, los emisores, los vacíos de los campos de fuerza y los materiales).
- Empiece por una plantilla (encabezado > Plantillas, o los botones Fuego, Líquido, Terreno y Partículas del árbol vacío): los ajustes predefinidos de Fuego y humo, Líquidos y Terreno se vuelven árboles con los mismos objetos y ajustes; Importar de la escena crea los nodos de las simulaciones que la escena ya tiene.
- El flujo: las Formas (Forma primitiva, Objeto, Partículas) entran en los Emisores (Emisor de gas, Emisor de líquido, Drenaje, Emisor de partículas), que entran en una Simulación (gas, líquido, terreno deformable, partículas); Fuerzas, Colisionadores y Modificadores (Combustión, Disipación, Turbulencia, Whitewater, Superficie del líquido) también entran; la Simulación sale al Material y a Exportar.
- Cada tipo de conexión tiene un color y solo se conecta al tipo correcto (un emisor de líquido no entra en el gas); las entradas Formas, Emisores, Fuerzas, Colisionadores y Modificadores aceptan varias conexiones (el socket alargado).
- Los nodos guardan el "qué" (los ajustes) y los objetos el "dónde": mueva, gire y escale las formas, el dominio y los campos en la vista 3D. Hacer clic en un nodo selecciona su objeto, y seleccionar el objeto activa el nodo. Borrar un nodo que creó un objeto borra el objeto.
- Vista previa en vivo: cambiar un valor cambia el objeto al instante; la caché queda atrás y la simulación se rehace en segundo plano, cuadro a cuadro, como en la pestaña Física. Un ajuste cambiado en las Propiedades vuelve al nodo; lo que ningún nodo muestra queda como lo tienen las Propiedades.
- El nodo de la simulación muestra su estado (elementos, cuadros en la caché, memoria, GPU) y tiene Bake, Liberar, Limpiar y Física (selecciona el dominio para la pestaña Física). Bake de todo, en el encabezado, hace todas las simulaciones de la escena.
- Material: elige el material del dominio (el gas o la superficie del líquido); Nuevo crea uno listo (fuego, agua, arena) y Editar abre el Editor de shaders en él, donde los nodos Fuego, Humo, Explosión, Agua y los demás dan el aspecto.
- Exportar: graba cada cuadro del intervalo de la escena en OpenVDB (gas, superficie del líquido) o PLY (partículas del líquido, con o sin whitewater) en la ruta del nodo (// = la carpeta del .tlend, # = los dígitos del cuadro).
- Las fuerzas son campos de fuerza de la escena: una fuerza conectada a una simulación empuja todas las simulaciones y partículas de la escena; suelta, no empuja nada.
- El archivo .tlend guarda el árbol (v76); {key:NODE_ADD} añade nodos por categoría, N muestra los ajustes del nodo activo y pasar el ratón por el título de un nodo dice lo que hace.
@see smoke liquids deformable-terrain particles force-fields shader-editor

## Multitudes y la pestaña Crowd {#crowd-nodes}
@tags multitud crowd agentes personajes gente caminar correr quieto desviar repelente paredes camino objetivo root motion anim graph nodos
La pestaña Crowd arma multitudes con nodos: la vista 3D, los Nodos de multitud junto al editor AnimGraph, la línea de tiempo con la caché y las Propiedades. Una multitud se hace a partir de los personajes y objetos de la escena, sin copiar nada: cada agente reproduce las animaciones de su tipo, camina por el suelo y se desvía de los demás, de los repelentes y de las paredes.
- Empiece por la Demostración (el árbol vacío, o cabecera > Plantillas): una escena con terreno, muros, una fuente, un objetivo y un camino, dos personajes con Idle, Walk y Run y dos multitudes. Las otras plantillas crean solo los nodos, con el objeto activo como agente.
- El flujo: Tipos de agente (cada uno con su Anim graph de multitud), Distribuir, Suelo y los comportamientos (Movimiento, Desviarse de los demás, Repelente, Paredes y obstáculos) entran en una Simulación de multitud. Cada simulación es una multitud; varias pueden compartir los mismos personajes.
- Tipos de agente: un personaje es una armature con las mallas que deforma o que son sus hijas; un objeto (una maleta, un carrito) camina sin animación. El peso es la parte de cada tipo; escala, color, matiz y un tiempo aleatorio varían cada agente. Los ejes hacia adelante (+X) y hacia arriba (+Z) dicen cómo está el personaje en el archivo.
- Anim graph de multitud: el AnimGraph de Tlender ejecutado por agente, con los parámetros speed, moving, turn y random. Nuevo crea Quieto <-> Locomoción por la velocidad con un blend space 1D de caminar y correr; Editar abre el grafo en el editor AnimGraph de al lado.
- Root motion: el hueso raíz que camina en los clips se reconoce y se mide su velocidad; el clip se reproduce en el lugar y el desplazamiento mueve al agente, sumado ciclo a ciclo: al repetir la animación el agente nunca vuelve atrás. Con Seguir la velocidad la reproducción se acelera o desacelera hasta la velocidad real del agente, y los pies no se deslizan.
- Desvío: cada agente anticipa el encuentro con los vecinos y se desvía antes; los repelentes (esfera o caja, también animados) no dejan que nadie nazca ni entre; las paredes se ven con rayos hacia adelante y el agente se desliza por ellas sin atravesarlas. El Suelo mantiene a los agentes sobre el terreno, siguiendo el relieve.
- Reproducir: la multitud se simula con la línea de tiempo (cada fotograma queda en la caché, la barra de la línea de tiempo lo muestra), salta a cualquier fotograma y es igual cada vez que se ejecuta. Bake guarda el intervalo y congela la multitud hasta Liberar. En la viewport miles de agentes se dibujan en la GPU a partir de la caché de poses de los tipos; el render (CPU, GPU y Tiempo real) usa las mismas poses.
- El archivo .tlend guarda el árbol (v86); la multitud se simula de nuevo al abrirlo.
@see animgraph-overview animgraph-editor simulation-nodes

## Telas {#cloth}
@tags tela ropa cloth bandera cortina mantel costura presion cojin fijar autocolision viento gpu
El modificador Cloth simula la malla como tela, con los ajustes del Cloth de Blender (Propiedades > Física > Tela). Se ejecuta en la GPU cuando hay una (Vertex Block Descent, el mismo método en la CPU) y sigue la línea de tiempo: cada fotograma reproducido queda en la caché; volver muestra la caché, saltar hacia adelante simula los fotogramas intermedios.
- Preajuste: Algodón, Jean, Cuero, Goma y Seda (los de Blender) y Lana, Lona, Chifón, Punto, Nailon, Terciopelo y Cojín.
- Rigidez y Amortiguación: tensión, compresión, cizalla y flexión, como en Blender; Trama / urdimbre hace la tela más blanda en una dirección del mapa UV (camisetas de punto).
- Forma: el Grupo de fijación sujeta los vértices pintados (Weight Paint) a la animación de la malla (personajes, mástiles); Costura junta las aristas sueltas de la malla (los patrones de una prenda); Encoger encoge o infla; Amarres de largo alcance no dejan que la tela colgada se estire más que su material.
- Colisiones: los objetos con Colisión (las mallas del personaje, deformadas por la armadura) empujan la tela hacia afuera por la Distancia; el panel Colisión del colisionador tiene el grosor, la fricción y la amortiguación para telas. Autocolisión impide que los pliegues se atraviesen. Ninguna arista se estira más del 35% (límite de estiramiento), aun con la tela sujeta por la fricción a un colisionador; en las esquinas de mesas y cajas la tela resbala sin estirarse.
- Presión: infla una tela cerrada (cojines, globos).
- Caché: el intervalo, Bake (todo el intervalo, bloquea los ajustes hasta Liberar bake), Limpiar caché y Aplicar la forma actual (la forma simulada se vuelve la malla: congela la pose).
- Añadir > Simulación > Telas: Bandera (con viento), Cortina (con pliegues), Mantel y Tela sobre el objeto; Objeto > Efectos rápidos > Ropa en el personaje (seleccione las prendas y, por último, el cuerpo).
@see soft-bodies ropes collision force-fields

## Cuerpos blandos {#soft-bodies}
@tags cuerpo blando soft body gelatina goma carne globo espuma volumen meta
El modificador Soft Body hace la malla blanda y elástica: Gelatina, Goma, Carne, Globo de agua y Espuma (Preajuste). Los ajustes siguen el Soft Body de Blender (masa, fricción, meta, aristas) más el Volumen de Tlender: Mantener la forma (grupos de ajuste de forma que devuelven la malla a su forma) y Mantener el volumen (presión interna).
- Meta: con el grupo de vértices, la malla sigue la animación con la fuerza pintada (carne sujeta a los huesos).
- Colisiones: con los objetos que tienen Colisión, y autocolisión.
- Añadir > Simulación > Cuerpos blandos crea una gelatina o una pelota sobre un suelo; Efectos rápidos > Cuerpo blando en los seleccionados.
@see cloth collision

## Cuerdas, cables y mangueras {#ropes}
@tags cuerda cable manguera cordel rope hilo linea curva
El modificador Rope simula las aristas sueltas de la malla como cuerdas y muestra un tubo alrededor (Lados del tubo 0: solo las líneas). Cuerda, Cable, Manguera y Cordel cambian la rigidez de estiramiento, flexión y torsión, el radio y la masa por metro.
- Fijación: el grupo de vértices sujeta puntos; Inicio sujeto a / Final sujeto a hacen que los extremos sigan a otros objetos.
- Colisiones: con los objetos que tienen Colisión, por el radio de la cuerda. La cuerda se estira como mucho un 5% y resiste doblarse ya recta (un cable o una manguera quedan firmes, no se balancean como un cordel); el tubo sigue a la cuerda sin girar de golpe.
- Añadir > Simulación > Cuerdas crea una cuerda en el cursor 3D sujeta por un extremo; Efectos rápidos > Cuerda desde la curva convierte la línea de cada curva seleccionada en una cuerda.
@see cloth collision

# Referencia {#reference}
Tablas y detalles para consultar.

## Editor de texto {#text-editor}
@tags editor de texto script python ejecutar alt+p colores de sintaxis completar texto automatizacion
El Editor de texto (menú de editores, grupo Ayuda) escribe y ejecuta scripts en Python. Necesita un Python 3.10 o más nuevo instalado en el ordenador; sin él el editor abre y edita, pero no ejecuta.
- Nuevo (Alt+N), Abrir (Alt+O), Guardar (Alt+S), Guardar como y Cerrar. Los textos son archivos .py en el disco; no entran en el archivo de la escena.
- Ejecutar script (Alt+P): ejecuta el texto. Lo que imprima aparece en la Consola de Python; si hay un error, la línea queda marcada en rojo y el programa sigue normal.
- Colores de sintaxis, números de línea, sangría automática después de dos puntos, Tab se vuelve cuatro espacios.
- Ctrl+Espacio completa la palabra antes del cursor (por ejemplo tlender.ops.obj).
- Dentro del script, import tlender da acceso a los comandos (tlender.ops), a los datos de la escena (tlender.data), a eventos (tlender.handlers) y a menús y paneles propios (tlender.ui).
- Un script atrapado en un bucle sin fin se detiene manteniendo Esc un segundo.
- **Ejemplos** abre los scripts que vienen con el programa (escalera a medida, renombrar en lote, distribuir objetos, pelota que rebota, informe de la escena), como copias: los que crean un panel lo ponen en la barra lateral (N), pestaña Scripts.
- Los paneles de script (tlender.ui.panel) tienen texto, botón de comando, botón de función, propiedad, control deslizante (slider), separador y campos propios: número (number), casilla (checkbox), texto (text_field) y lista de opciones (choice), leídos con value("clave"). same_line() pone el siguiente elemento en la misma línea y tlender.ui.language() dice el idioma de la interfaz.
@see python-console shortcuts

## Extensiones {#extensions}
@tags extension extensiones addon plugin instalar zip carpeta manifiesto activar desactivar eliminar python seguridad ejemplo
Una extensión es un script de Python que se instala y queda en el programa. En Preferencias > Extensiones:
- **Instalar .zip...** o **Instalar carpeta...**: la extensión se comprueba y se copia. Instalar no ejecuta nada y llega **desactivada**. No se descarga nada de internet.
- Para activarla, marca la casilla y confirma el aviso: **activarla ejecuta el código de la extensión en tu computadora**, que puede leer, cambiar y borrar archivos, usar la red y abrir programas. Activa solo lo que venga de alguien en quien confíes. Mientras esté activada, se ejecuta cada vez que se abre Tlender.
- Desmarcar la casilla la desactiva: salen sus menús, paneles y eventos. **Eliminar** borra la carpeta instalada.
- Abrir un archivo de escena nunca activa una extensión. Una extensión que cierre el programa mientras carga se desactiva en la siguiente apertura. La variable TLENDER_EXTENSIONS=none abre sin ninguna.
- El paquete tiene en la raíz (o dentro de una sola carpeta, en el zip) el archivo tlender_extension.json con los campos name, version y author; description, id y main (por defecto main.py) son opcionales. La función unregister(), si existe, se llama al desactivarla.
- Los paquetes con rutas fuera de su carpeta, con enlaces de carpeta, con más de 500 archivos, un archivo de más de 16 MB, más de 48 MB descomprimidos o un zip de más de 24 MB se rechazan enteros.
- Hay una extensión de ejemplo en la carpeta data/script_examples/extensao_exemplo, junto al programa.
- En Tlender Mobile los scripts de Python todavía no funcionan.
@see text-editor python-console

## Consola de Python {#python-console}
@tags consola python linea de comandos interactivo tab completar historial resultado script
La Consola de Python (menú de editores, grupo Ayuda) ejecuta una línea de Python a la vez y muestra el resultado.
- Escribe y pulsa Enter. Una expresión muestra su valor; las variables se guardan entre las líneas.
- El módulo tlender ya está disponible: tlender.ops.object.add(type="cube"), tlender.data.objects[0].location.
- Tab completa; las flechas arriba y abajo traen las líneas anteriores.
- Los bloques (for, def, if) siguen en las líneas siguientes con el aviso "..."; una línea vacía termina el bloque.
- Limpiar borra lo que está en pantalla; Reiniciar olvida las variables.
- La salida de los scripts ejecutados desde el Editor de texto también aparece aquí.
@see text-editor shortcuts

## Horneados de las simulaciones: cola, segundo plano y caché en disco {#sim-bakes}
@tags hornear bake cola segundo plano cache disco tlsim simulacion reanudar continuar interrumpido memoria presupuesto tela cuerpo blando cuerda
El horneado guarda todos los cuadros de una simulación para que no se simule otra vez. En Física > Simulaciones de la escena:
- **Hornear en segundo plano** pone el horneado de todas las simulaciones en la cola; **A la cola**, al lado de cada simulación, pone solo el suyo. La cola corre un poco en cada cuadro de la interfaz: la ventana sigue respondiendo, la escena queda en el cuadro en que estás y el avance aparece en la esquina (con cancelar). **Parar la cola** la interrumpe.
- Telas, cuerpos blandos y cuerdas guardan cada cuadro, en cuanto termina, en un archivo **.tlsim** en `<archivo>_sim/<TIPO>/<objeto>.<modificador>.tlsim`, al lado del .tlend. Si el horneado se interrumpe (Parar la cola, cancelar, cerrar el programa, un corte de luz), pedir el horneado de nuevo **continúa desde el último cuadro entero**, sin simular otra vez lo que ya está en el archivo, y el resultado es el mismo de un horneado sin parar. Cambiar un ajuste, la malla o lo que la simulación recibe (un colisionador movido) hace que el horneado empiece de nuevo.
- Al abrir la escena otra vez, un horneado entero en el .tlsim se muestra directo del archivo: no se simula nada, en la vista y en el render (también con `tlender.exe --render`). Un horneado a medias no vale como horneado; solo sirve para continuar.
- Escena que todavía no se guardó: el horneado queda en una carpeta temporal y va a `<archivo>_sim/` cuando la escena se guarda por primera vez. Renombrar el objeto o el modificador después del horneado hace que el archivo ya no se encuentre al reabrir.
- **Liberar bake** (y Liberar horneados) borra el archivo junto con el horneado.
- Los cuadros leídos de los archivos quedan en memoria dentro de un límite único para todo el programa (Preferencias > Guardar y cargar > Horneados de simulación > Memoria de los horneados, 1024 MB): los mostrados hace más tiempo salen primero y se leen otra vez del disco cuando vuelven. La línea "Horneados en memoria" del panel muestra el uso.
- Las otras simulaciones (humo, líquidos, terreno, pelo, cuerpos rígidos, multitudes, partículas) entran en la cola con el horneado de una sola vez, con la barra de progreso, y siguen guardando en su propio formato.
- Sin abrir la ventana: `tlender.exe --bake escena.tlend` hornea todas las simulaciones que guardan .tlsim (ver Renderizar desde la línea de comandos). Un horneado hecho así aparece listo cuando la escena se abre en el programa.
@see cloth soft-bodies ropes command-line

## Colisionadores por SDF en la GPU {#sim-gpu-colliders}
@tags colisionador colisionadores sdf gpu distancia rejilla personaje skinning humo liquido hair cabello obstaculo simulacion
En Física > Simulaciones de la escena, la casilla **Colisionadores por SDF en la GPU** hace que el humo, el líquido y el hair (los solvers de la GPU) reciban los colisionadores como rejillas de distancia con signo hechas en la GPU, en vez de que cada simulación voxelice la malla en la CPU.
- Un personaje deformado solo por el modificador Armature sale del skinning de la GPU directo a la rejilla: solo las matrices de los huesos suben en cada fotograma y la malla deformada no se calcula en la CPU. La rejilla trae también la velocidad de la superficie, así que un brazo que se mueve empuja el humo y el agua.
- Objeto rígido: los vértices suben una vez y después solo la matriz. Malla con otros modificadores, shape keys, Preservar volumen o Músculos y grasa: los vértices que la CPU deformó suben en cada fotograma y la rejilla se sigue haciendo en la GPU.
- Humo: los objetos con Colisionar y forma Malla. Líquido: los Obstáculos comunes (los invertidos, los planos finos, los pegajosos y los cuerpos que flotan siguen en la CPU). Hair: los objetos con Colisión, cuando todos los cabellos simulados usan el solver realista en la GPU.
- Malla abierta: donde no cierra, se vuelve una cáscara con el grosor de una celda (en el líquido, el Grosor de la superficie del obstáculo).
- Hasta 8 colisionadores por simulación se vuelven rejilla; los demás siguen en la CPU. El terreno deformable todavía voxeliza sus colisionadores en la CPU.
- Apagada (el valor por defecto), nada cambia: cada simulación voxeliza los colisionadores en la CPU como antes. La opción se guarda con la escena.
@see smoke liquids hair-dynamics sim-bakes

## Simulación dirigida: forma objetivo, sujetar el fotograma y pincel de velocidad {#sim-directed}
@tags simulacion dirigida forma objetivo letra logotipo humo sujetar fotograma pincel velocidad trazo fuerza viento keys direccion de arte
En el panel del dominio de humo (Física), la sección **Simulación dirigida** permite dirigir el humo en vez de solo esperar lo que hace la física. Funciona con el solver de la GPU.
- **Forma objetivo**: elija una malla (una letra, un rostro, un logotipo). El humo que está fuera es llevado dentro de la forma, se reparte por toda ella y se queda allí. **Velocidad de reunir** indica a qué velocidad es llevado (como máximo cerca de una celda por paso); **Pegar a la forma** quita la velocidad del gas dentro de la forma y en la superficie (por debajo de 0,8 el humo escapa y vuelve, y la cantidad crece). **Empieza en el fotograma** y **Peso completo en el fotograma** hacen que la forma entre poco a poco; **Suelta en el fotograma** hace que la forma suelte el humo (0: nunca).
- El humo no se crea ni se pierde al reunirse: lo que soltó el emisor es lo que llena la forma. Para que la forma aparezca, emita durante algunos fotogramas y deje que se reúna.
- **Sujetar el fotograma**: hasta el fotograma elegido el movimiento del humo queda bloqueado (el emisor sigue emitiendo); en ese fotograma se suelta y sigue la física. **Cuánto sujeta** en 1 bloquea del todo; menor, solo frena.
- **Pincel de velocidad**: haga clic en **Pintar el rumbo en la Vista 3D** y arrastre con el botón izquierdo en la vista, mejor con la línea de tiempo reproduciéndose. El trazo queda en el plano de frente a la vista que pasa por el centro del dominio. Al soltar, se vuelve una fuerza animada: un Empty llamado "Traço de velocidade" con un campo de Viento que recorre el trazo, con una key de posición, rotación y escala por fotograma. La simulación corre de nuevo y sigue el trazo. Con la línea de tiempo parada, el trazo se reparte por los **Fotogramas con la línea de tiempo parada**. Esc o el botón derecho descartan el trazo; un Ctrl+Z deshace la fuerza.
- Las keys del trazo son animación común: se pueden mover, borrar y ajustar en el Dope Sheet y el Graph Editor, y cambiar la **Fuerza del trazo** y el **Alcance del trazo** en el campo de fuerza del Empty. Fuera de los fotogramas del trazo la escala del Empty es cero, y un campo de fuerza con escala cero no actúa.
@see smoke sim-gpu-colliders

## Tela de producción: rasgar, cortar y muelles internos {#cloth-tear}
@tags tela pano rasgar rasgado cortar corte cuchillo curva camino soldadura muelles internos cojin produccion
En el panel de Tela (Física) hay dos secciones para ropa y tela de producción.
- **Rasgar y cortar**: elija en **Curva del rasgado** una curva (o cualquier objeto con aristas) puesta sobre la tela; las aristas de la tela debajo de ella se vuelven el camino. También sirve un **Grupo del rasgado**: las aristas entre los vértices del grupo. Nada cambia en la tela mientras está entera.
- **Abertura que rasga**: un punto del camino se abre cuando sus dos lados son separados más que esta distancia; el rasgado corre por el camino a medida que llega la fuerza. Un valor menor rasga más fácil; 0 no rasga por la fuerza.
- **Cortar en el fotograma**: a partir de ese fotograma el camino entero se corta de una vez, como con un cuchillo. Úselo con la abertura en 0 para un corte limpio en el fotograma correcto.
- El rasgado funciona con la línea de tiempo reproduciéndose, con el personaje animado, en la CPU y en la GPU, y queda guardado en la caché: volver a un fotograma anterior muestra la tela entera y avanzar muestra el rasgado otra vez. La línea debajo de los campos dice cuántos puntos tiene el camino y cuántos están abiertos.
- El camino se toma de donde la curva está sobre la tela; mover la curva reinicia la simulación. Un camino que termina en medio de la tela deja la punta de dentro entera.
- **Muelles internos** (como los de Blender): en una malla cerrada, cada vértice se une con un muelle al vértice del otro lado del volumen, y la pieza mantiene el cuerpo sin usar presión. **Longitud máxima** limita la distancia (0: sin límite), **Desvío máximo** es el ángulo alrededor de la normal hacia dentro en el que se busca el otro lado, **Rigidez interna** es la fuerza de los muelles, en la misma unidad que la Tensión.
@see cloth sim-bakes

## La multitud huye del fuego y del agua {#crowd-flee}
@tags multitud huir fuego agua ola peligro humo liquido navmesh panico predefinicion huye
El node **Huir del peligro** (Nodes de multitud > Añadir > Comportamiento) une la multitud a las simulaciones de la escena: lee la temperatura de los dominios de fuego y humo y el nivel de los dominios de líquido, sin nada que montar a mano.
- Conecte el node a Comportamientos de la Simulación de multitud. Con una **Navmesh**, el peligro encarece el camino y la multitud rodea el fuego antes de llegar a él (**Coste en la navmesh**). Cerca del peligro (**Distancia de reacción** y **Sensibilidad**), el agente corre lejos (**Velocidad de huida**) y sigue un tiempo después de que queda atrás (**Tiempo para calmarse**); luego vuelve a lo que estaba haciendo.
- **Temperatura peligrosa** y **Profundidad peligrosa** dicen qué cuenta como peligro. Funciona con la multitud parada, sin node de Movimiento.
- Dos predefiniciones en Templates: **La multitud huye del fuego** (la multitud va hasta la salida con una hoguera en el camino) y **La multitud huye de la ola** (la multitud parada en seco y una ola que viene). Usan el personaje activo como agente (o crean uno) y montan también el dominio de humo o de líquido.
- La lectura ocurre en cada fotograma simulado y cuesta cerca de 1 ms; el líquido se lee del último fotograma que guardó (un fotograma de retraso). Al saltar fotogramas en la línea de tiempo, la multitud lee las simulaciones del fotograma en que está la escena.
@see crowd-nodes smoke liquids

## Shots y cola de render del episodio {#shots}
@tags shots corte cámaras episodio cola de render movie render queue acumulación motion blur vídeo final secuenciador
Pestaña Salida > Shots. Un shot es un tramo de la escena (primer y último fotograma) filmado por una cámara: la lista de shots es el corte del episodio. Una escena sin shots funciona como siempre, con una sola cámara.
- Nuevo shot crea un shot después del último, filmado por la cámara activa. En cada fila: el interruptor (entra en la cola de render), el nombre (también el nombre de la carpeta y de los archivos), los fotogramas, la cámara, ir al shot y quitar.
- El corte sigue los shots: en cada fotograma, la cámara del render (F12, animación, línea de comandos) y de la vista de cámara es la del shot que contiene el fotograma. Fuera de los shots vale la cámara de siempre.
- Renderizar los shots en cola: graba la cola junto a la escena guardada (escena.fila.txt) y la ejecuta en otro proceso, sin ocupar el programa. Cada shot va a su carpeta (<carpeta de salida>/<shot>/<shot>_0001.png...). Si el render se detiene (se cierra el programa, se va la luz), ejecutarla de nuevo continúa desde el fotograma en que se detuvo.
- Subfotogramas por fotograma (acumulación): cada fotograma es la media de varios renders repartidos por el obturador del Desenfoque de movimiento. Da motion blur y anti-aliasing en el tiempo con cualquier motor; cada subfotograma es un render entero, así que el tiempo se multiplica.
- Vídeo final (.mp4): cuando todos los fotogramas estén listos, los shots se unen en el orden del corte en un vídeo junto a la escena (sin sonido: añade el sonido en el Secuenciador).
- Shots renderizados al secuenciador: cada shot con fotogramas listos pasa a ser una tira de secuencia de imágenes en el Secuenciador, en el fotograma en que empieza, para editar el episodio con sonido y transiciones.
- Por la línea de comandos: `tlender.exe --render escena.tlend --shots --accum 8 --video "//episodio.mp4"` (o la misma línea en un archivo de cola, con `--queue`).
@see command-line motion-blur

## Takes {#takes}
@tags takes take system variaciones cámara materiales visibilidad render cinema 4d
Pestaña Salida > Takes. Un take es una variación de la misma escena: otra cámara, otros materiales, objetos ocultos o visibles en el render y, si se quiere, otras muestras y otro porcentaje de resolución. La escena como está es la versión principal; nada cambia en ella mientras no se aplique un take.
- Nuevo take guarda lo que la escena muestra ahora: la cámara de ahora y, de los objetos seleccionados (todos, sin selección), el material de cada slot y la visibilidad en el render. Monta la variación (cambia materiales, oculta objetos, elige la cámara), haz clic en Nuevo take y devuelve la escena a como estaba con Deshacer.
- En cada take: el interruptor (entra en la cola de todos los takes), el nombre (también la carpeta y los archivos), la cámara, Aplicar (los ajustes del take pasan a valer en la escena, en un paso de deshacer), Capturar (regraba el take con lo que la escena muestra ahora) y quitar; debajo, muestras y porcentaje solo del take (0 usa los de la escena).
- En la cola de render: `tlender.exe --render escena.tlend --takes` renderiza cada take activo en su carpeta (<carpeta de salida>/<take>/<take>_0001.png...) y continúa desde donde se detuvo; `--take "nombre"` renderiza la escena con un solo take.
- Un shot puede elegir su take (en la fila del shot, en Shots): el shot se renderiza con los materiales y la visibilidad de ese take.
Los ajustes guardan los nombres del objeto y del material: renombrar los sigue; un objeto o material borrado se salta con aviso.
@see shots command-line

## Lookdev: turntable, variantes y A/B {#lookdev}
@tags lookdev turntable girar camara variantes takes comparar a/b snapshot render lado a lado
La pestaña Lookdev (en el + de las pestañas; no está entre las pestañas por defecto) junta lo que se usa para aprobar un material o un modelo: la vista 3D con la línea de tiempo, el Editor de imagen y las Propiedades. La barra lateral de la vista abre en la pestaña Lookdev:
- Turntable: con el objeto activo, Crear turntable pone un Empty "Turntable <objeto>" en su centro, con la rotación Z yendo de 0 a 360 grados en línea recta en Cuadros (desde el primer cuadro de la escena), y una cámara hija de él que encuadra el objeto desde la Elevación. El intervalo de la escena pasa a ser la vuelta. Para renderizar: deje activa la cámara del turntable y use Renderizar animación. Crear de nuevo reaprovecha el Empty y la cámara.
- Variantes: los takes de la escena (panel Takes: material por slot, cámara, visibilidad); un clic aplica la variante.
- Comparar A/B: después de un render (F12), Guardar el render como A (o B) guarda la imagen con el nombre del take aplicado. División elige dónde termina A; Comparar lado a lado graba A a la izquierda y B a la derecha, con una línea blanca entre ellas, en un PNG de la carpeta temporal y lo abre en el Editor de imagen; la diferencia media aparece en el panel. Las imágenes A y B no van en el .tlend.
@see takes

## Panel del episodio {#episode}
@tags episodio serie escenas shots estado playblast vista previa notas guion carpetas solo lectura
Ventana > Episodio... Lista las escenas de un episodio de la serie a partir de sus carpetas, solo para lectura: el programa no graba, no mueve ni borra nada en esas carpetas.
- Carpeta de la serie: donde están los años (por ejemplo D:/Projetos/.../Serie). Elige el Año y el Episodio; Actualizar lee las carpetas de nuevo.
- El programa espera, en la carpeta del episodio: el guion (NN_Roteiro.docx), Shots/Scene_XX.blend (el layout de cada escena), Preview/Scene_XX.mp4 (la vista previa), Animacao/Scene_XX_vNN.blend y Scene_XX_vNN_playblast_....mp4 (las versiones de la animación y los playblasts), y las carpetas Characters, Maps y Audios.
- Para cada escena: el estado (Layout, Vista previa, Animación vNN, Playblast vNN: hasta dónde llegó la escena), el archivo de layout, la vista previa, la última versión de la animación con el número de versiones, y el playblast. Ver abre el vídeo en el reproductor del sistema. Si el playblast más nuevo es de una versión anterior, el panel lo avisa.
- Notas: haz clic en una escena y escribe. Las notas quedan en la carpeta de configuración del programa (una por episodio), no en la carpeta de la serie.
- Arriba: cuántas escenas hay en cada estado, el guion y cuántos personajes, escenarios y audios tiene el episodio. Abajo: los otros vídeos de la carpeta Preview (layout y animación del episodio).
@see shots

## Referencias con namespaces {#references}
@tags referencia namespace enlace personaje dos veces edición local override proxy maya references
Archivo > Enlazar... La referencia es un enlace a otro archivo .tlend: sus objetos, materiales y acciones entran en la escena y siguen viniendo del archivo de origen (ver Pipeline).
- Namespace: el prefijo de los nombres de la referencia. Con el namespace heroe, el objeto Cuerpo del archivo entra como heroe:Cuerpo, el material Piel como heroe:Piel. Sugerir rellena un namespace libre a partir del nombre del archivo.
- El mismo archivo se puede referenciar más de una vez, cada vez con un namespace diferente: dos del mismo personaje en la escena, cada uno con su rig, su malla y sus ediciones. Sin namespace, un archivo solo se puede enlazar una vez.
- Ediciones grabadas: lo que cambias en una referencia (posición, pose, animación, materiales, según el departamento del archivo) queda guardado como diferencia respecto al archivo de origen. Cuando el archivo de origen se guarda de nuevo, Recargar trae el personaje nuevo y vuelve a aplicar tus ediciones, en cada referencia por separado.
- Proxy ligero: la referencia entra con mallas reducidas y materiales simples para animar ligero; el archivo de origen conserva la malla completa.
- Quitar una referencia no toca las otras del mismo archivo.
@see pipeline
## Modelado del gas y aspecto posterior a la simulación {#smoke-shaping}
@tags perturbacion disturbance desgarro shredding explosion frente turbulento detalle aspecto posterior simulacion ganancia contraste erosion humo fuego
En el panel del dominio de fuego y humo (Física), dos grupos de ajustes dan forma al gas. Todos nacen apagados: una escena antigua se simula y se renderiza como antes.
- **Perturbación** (panel Turbulencia): pequeños empujones aleatorios que rompen la superficie lisa del gas sin cambiar hacia dónde va. Es lo que vuelve turbulento el frente de una explosión en lugar de una bola lisa. **Tamaño de la perturbación** es el tamaño de los bloques del empujón (use de 2 a 4 vóxeles); **Solo en el frente** en 1 limita el efecto al borde del gas que avanza hacia el aire limpio (la cáscara de la explosión) y en 0 lo reparte por todo el gas. El valor es una aceleración en m/s²: para una explosión empiece en 10. El frente turbulento se mezcla con el aire y la bola crece un poco (del 16 al 21% en la prueba de referencia).
- **Desgarro** (panel Turbulencia): empuja el gas a lo largo del cambio de calor, juntando donde el borde es nítido y estirando donde es suave. Tira de las llamas y del humo caliente en lenguas. También en m/s²: empiece en 20.
- Los dos valen en el solver de la GPU y en el de la CPU, con el mismo resultado, y cambiarlos simula de nuevo.
- **Aspecto posterior a la simulación** (panel propio): cambia lo que leen los renders, sin simular de nuevo. **Ganancia del humo** y **Ganancia de la llama** multiplican la densidad y la llama; **Contraste del humo** por encima de 1 hace que el humo ralo desaparezca primero y deja el núcleo denso; **Erosión** quita humo con un ruido del **Tamaño de la erosión**, dejando los bordes recortados. Las ganancias se ven también en la vista Sólido; el contraste y la erosión, en los renders (Ray Tracing, Render X y Tiempo real).
@see smoke sim-directed

## El fuego como fuente de luz y volúmenes con varias luces en la vista {#fire-light}
@tags fuego hoguera luz iluminar escena personaje tiempo real volumen vista luces varias explosion emision
- **Ray Tracing y Render X**: el fuego ya ilumina la escena por sí solo. Lo que emite el volumen llega a las superficies por los rebotes de la luz, sin ninguna opción.
- **Tiempo real**: active **Luz del fuego > Iluminar la escena** en el panel del volumen (el dominio de fuego y humo o un archivo OpenVDB). Lo que emite el volumen se resume en unas pocas luces (**Luces del fuego**, de 1 a 8; 4 por defecto) puestas donde está la llama, con su color y su fuerza, descontando lo que absorbe el humo de alrededor. Esas luces iluminan al personaje, el suelo, la niebla y el propio humo, con sombra. El valor es una ganancia: 1 es lo que emite el volumen; 0 lo apaga (el valor por defecto).
- Las luces se rehacen cuando la escena se convierte, así que siguen la simulación fotograma a fotograma. Más luces siguen mejor la forma del fuego.
- Medido en la escena de prueba (una sala oscura iluminada solo por el fuego): con un fuego que solo emite, la luz en el personaje queda a un 14% de la de Ray Tracing; con el preajuste Hoguera simulado, Tiempo real sale cerca de un 60% más claro, porque la absorción del humo es una estimación. Baje la ganancia si necesita igualar los dos motores.
- **Volúmenes en la vista** (Sólido y Vista previa del material): el humo pasa a ser iluminado por hasta cuatro luces de la escena, cada una con su sombra dentro del volumen. La primera luz visible sigue como antes; las siguientes entran por la fuerza con que llegan al volumen.
@see smoke volume-objects realtime

## Estilizado y mágico: volumen toon, estela mágica y luz divina {#stylized-vfx}
@tags toon cartoon dibujo bandas volumen fuego humo estilizado magico estela magia luz divina god rays haces rayos crepusculares
Tres recursos para efectos estilizados. Ninguno cambia una escena que ya existe.
- **Volumen toon**: en el dominio de fuego y humo, panel **Aspecto posterior a la simulación**, **Bandas toon** (de 2 a 8; 0 lo apaga). El humo, la llama y la temperatura pasan a tener solo ese número de niveles, en bandas planas como en un dibujo animado. Vale en la vista, en Tiempo real y en los renders, y no simula de nuevo: se puede cambiar el número de bandas con la simulación hecha. Con pocas bandas (2 o 3) y el color del fuego Morado, Azul o Verde, queda un fuego de juego o de anime.
- **Estela mágica**: seleccione un objeto animado (malla o curva) y use Objeto > Efectos rápidos > **Estela mágica** (o Añadir > Simulación > Fuego y humo). El objeto se vuelve emisor de un fuego frío que desaparece en cerca de un segundo, y el dominio se crea alrededor de todo el camino de la animación (del primer fotograma de la escena al último). Reproduzca la línea de tiempo: el objeto deja la estela por donde pasa. El color es el del fuego mágico (Morado); cámbielo en Color del fuego. Para que la estela ilumine la escena en Tiempo real, active Luz del fuego.
- **Luz divina**: en la pestaña Lighting, en Preajustes de luz, **Luz divina** añade un foco cálido que pasa por hojas (gobo) y tiene su propio volumen de luz activado: los haces se ven en el aire sin necesidad de niebla, y los objetos cortan los haces. Ajuste la densidad, el alcance y el ruido en el panel Luz volumétrica de la luz.
@see smoke smoke-shaping fire-light lighting

## Texto 3D, Loft y Spline Wrap {#text3d}
@tags texto 3d letras fuente extrusión bevel chaflán loft secciones superficie spline wrap doblar a lo largo de la curva cinema 4d
Tres herramientas de motion graphics, en el menú Añadir > Curva (Modo Objeto):
- Texto 3D: una curva con los contornos de un texto en una fuente del sistema (Arial en Windows, por defecto), ya con 0,1 m de profundidad y un chaflán pequeño. En la pestaña Datos, el panel Texto cambia el texto (varias líneas), la fuente (un archivo .ttf u .otf), el tamaño, el espacio entre letras y entre líneas y la alineación. La profundidad y el chaflán son los de cualquier curva: Geometría > Extrusión y Bevel. Convertir > Malla deja el texto como malla.
- Loft por las curvas seleccionadas: selecciona dos o más curvas (las secciones), en orden, con la última activa; nace una malla "Loft" que pasa por todas ellas, suave entre una y otra. Las secciones cerradas (círculos) reciben tapas en los extremos.
- Spline Wrap: dobla la malla a lo largo de una curva. Selecciona la curva, después la malla (activa) y usa Spline Wrap en la malla activa, o añade el modificador Spline Wrap (grupo Deformar). Ajustes: la curva, el eje de la malla que sigue la curva, Mantener la longitud (la malla recorre la curva con su tamaño) o estirar la malla entre De y Hasta, el desplazamiento a lo largo de la curva (anímalo para que la malla corra por la curva), envelope y grupo de vértices.
@see modifiers

## Whitewater en la GPU y shader de espuma {#liquid-whitewater-gpu}
@tags whitewater espuma spray burbujas gpu liquido agua shader material atributo foam presa ola
- **Whitewater en la GPU** (dominio del líquido, panel Whitewater): hace el spray, la espuma y las burbujas en la GPU, donde ya están las partículas del líquido. Sin la opción, en cada fotograma las partículas vuelven de la GPU a la CPU para hacer allí el whitewater; con ella, nada del líquido vuelve: solo el resultado (la posición y el tipo de cada partícula de whitewater, ya comprimidos para la caché). El método es el mismo que en la CPU (aire atrapado, crestas y energía), y el whitewater sale igual. Empieza apagada; vale cuando el solver del líquido está en la GPU.
- Las estadísticas del panel Caché muestran dónde se hizo el whitewater y su tiempo en el último fotograma.
- **Shader de espuma** (mismo panel): cambia el material del dominio por **Agua con espuma**, que se vuelve espuma blanca donde la superficie tiene el atributo `foam` (el whitewater cerca de ella), y pone el material **Espuma** en una slot nuevo del dominio, con el que se renderizan las esferas del whitewater. Los dos materiales están también en Propiedades > Material > Predefinido..., en el grupo Líquidos. Pulsarlo otra vez reutiliza los materiales y el slot.
@see liquids sim-gpu-colliders

## Océano FFT, estela del barco y tanque FLIP {#ocean}
@tags oceano mar olas fft tessendorf espectro phillips pierson moskowitz jonswap viento espuma horizonte lod barco estela kelvin tanque flip
- **Añadir > Simulación > Líquidos > Océano**: un plano se convierte en un mar que llega al horizonte. Las olas son las de un espectro de viento (Pierson-Moskowitz por defecto; JONSWAP para un mar con fetch corto; Phillips, el clásico), con la dispersión de la profundidad, crestas encrespadas y espuma donde la superficie se pliega. El tipo del modificador Líquido es **Océano**; no se simula nada: cada fotograma se calcula al momento, en pocos milisegundos.
- **Panel Océano**: Espectro, Viento (m/s) y Dirección del viento, Fetch (JONSWAP), Profundidad, Olas encrespadas, Amplitud, Cortar olas menores que, Espuma y Cobertura de la espuma, **Repetir cada** (el mar se repite exactamente después de ese tiempo: bueno para bucles) y Semilla.
- **Bloque y horizonte**: las olas vienen de un bloque que se repite (Tamaño del bloque, Resolución de la FFT). La malla es un disco alrededor de la cámara de la escena (**Seguir la cámara**) con anillos cada vez más espaciados hasta el **Radio hasta el horizonte**: cerca tiene detalle; lejos, las olas menores que el espaciado se suavizan en lugar de volverse ruido.
- **Estela**: todo colisionador del líquido que se mueve a la altura del mar deja la estela de Kelvin (la cuña de 19,5° detrás del barco, con las olas transversales y las divergentes; sigue el camino, incluso en curva) y una franja de espuma. Ajústala en Altura de la estela y Duración de la estela.
- La malla tiene el atributo `foam` (la espuma de las crestas y de la estela): con el material **Agua con espuma** (el del Océano por defecto) la espuma aparece en los renders.
- **Barco en el océano** y **Barco en el océano con tanque FLIP** (mismo menú): el barco cruza el mar a 8 m/s. En la versión con tanque, un dominio de líquido aplanado (30 x 12 m) queda en su camino con **Tanque en el océano** activado (panel Avanzado del dominio): el océano abre un hueco para él y queda plano cerca de los bordes, y dentro del tanque el agua del FLIP salpica alrededor del casco, con whitewater y el shader de espuma. El tanque está en calma: las olas del océano no entran en él.
@see liquids liquid-whitewater-gpu

## Recetas de VFX de un clic {#vfx-recipes}
@tags receta vfx un clic explosion escombros edificio derrumbe demolicion mar se abre moises columna de fuego barco oceano escena lista
En **Añadir > Simulación > Recetas de VFX**, cada elemento monta una escena entera con lo que el programa ya tiene: el efecto, el suelo cuando lo necesita, una luz si la escena no tiene, la cámara de la escena encuadrando el efecto (la primera cámara se mueve; se crea una si no hay) y el intervalo de fotogramas. Solo hay que reproducir la línea de tiempo y renderizar.
- **Explosión con escombros**: una explosión en el suelo (con el frente turbulento y la Luz del fuego) lanza un bloque de hormigón fracturado en pedazos, con astillas en cada rotura.
- **Edificio derrumbándose**: un edificio fracturado cuyo pegamento no aguanta su propio peso; los pisos caen y un anillo de polvo se extiende por el suelo.
- **El mar se abre**: dos paredes invisibles salen del centro de una piscina y empujan el agua hacia los lados, abriendo un pasillo seco; con spray, espuma y burbujas (whitewater en la GPU) y el shader de espuma.
- **Columna de fuego**: un chorro de fuego de 9 m con el frente turbulento y la Luz del fuego.
- **Barco en el océano**: el océano hasta el horizonte y un barco que lo cruza dejando su estela.
- Explosión con escombros y Edificio derrumbándose son las versiones de esta fase: la fractura por material, la fractura en el impacto y los escombros y el polvo automáticos de la destrucción llegan después y completarán estas dos recetas.
@see smoke liquids ocean destruction

## Nodes de geometría (Geometry Nodes) {#geometry-nodes}
@tags geometry nodes nodes de geometria procedural modificador grupo de nodes arbol entrada salida
Modelado procedural con nodes, como los Geometry Nodes de Blender: un grupo de nodes de tipo Geometría recibe la malla del objeto y devuelve otra.
- El modificador Geometry Nodes (Propiedades > Modificadores > Añadir > Generar) evalúa un grupo. Nuevo crea un grupo con la Entrada del grupo conectada a la Salida del grupo: la malla pasa como llegó. Duplicar hace una copia solo para este modificador; el selector cambia de grupo (el número entre paréntesis dice cuántos modificadores usan el grupo). Editar nodes abre el editor.
- El editor Nodes de geometría (menú de editores, grupo Nodes; Shift+F3 desde el Editor de shader) muestra el grupo del modificador activo del objeto activo. Sin modificador, Nuevo añade uno con un grupo nuevo.
- La geometría corre por los sockets verde agua y solo se conecta a otro socket de geometría. Sin nada conectado a la Salida del grupo, el resultado es una malla vacía; un problema en el árbol deja pasar la malla y el panel del modificador dice el motivo.
- Los grupos quedan en el archivo .tlend (y en deshacer) aunque ningún modificador los use; borrar un grupo deja vacíos sus modificadores.
- La geometría que corre por el árbol tiene componentes: malla, curvas, nube de puntos, instancias y volumen. Cada uno tiene atributos con nombre en sus dominios (punto, arista, cara y esquina de cara en la malla; punto y spline en las curvas; punto en la nube; instancia en las instancias), de los tipos Float, Entero, Booleano, Vector y Color. Leído en otro dominio, el valor es el promedio de sus vecinos (un booleano enciende una cara o arista solo cuando todos sus puntos están encendidos, y un punto cuando cualquier cara suya lo está). En la salida todo se vuelve una malla: instancias realizadas, curvas como aristas sueltas, puntos como vértices sueltos, y los atributos de punto, esquina y cara van a la malla (los de arista no).
- Hornear (en el panel del modificador) guarda el resultado entero, con todos los componentes y atributos, en el archivo .tlend: el árbol deja de evaluarse hasta que hagas clic en Borrar el horneado.
- Hoja de cálculo (menú de editores, grupo Datos): los valores de la geometría evaluada del objeto activo, como la Spreadsheet de Blender. A la izquierda los componentes y dominios con cuántos elementos tiene cada uno; a la derecha la tabla con el índice, la posición y cada atributo del dominio elegido. Muestra lo que dio el último modificador Geometry Nodes del objeto (o el Visor, cuando está encendido); sin él, la malla evaluada.
- Vista previa por node: Ctrl+Mayús+clic en un node del editor Nodes de geometría conecta su salida de geometría a un node Visor; el viewport y la Hoja de cálculo pasan a mostrar esa geometría (el render sigue con la Salida del grupo). Ctrl+Mayús+clic en otro node cambia la vista previa; en el propio Visor, lo enciende y apaga.
- Campos: Posición, Índice, Normal y Atributo con nombre (y Matemática, Matemática vectorial, Textura de ruido, Combinar XYZ, Separar XYZ y Valor, los mismos nodes del Editor de shader) son funciones evaluadas en cada elemento de la geometría que los lee. Establecer posición mueve los puntos por un campo; Guardar atributo con nombre guarda un campo como atributo (que el node Atributo de los materiales lee por el nombre). La Textura de ruido sin nada en Vector usa la posición. Los campos corren en paralelo en todos los núcleos.
- Evaluación perezosa: solo corre el node que pide la salida (o el Visor); cada node de geometría guarda el resultado con un hash de todo lo que necesita, y un cambio recalcula solo lo que viene después de él.
- Wrangle (expresión): un node que ejecuta una expresión corta en cada punto (o arista, cara, esquina, spline, instancia), como @P.z += noise(@P * 4) - 0.5. Lee y escribe @P y atributos (@nombre), lee @N, @index, @count y las entradas A, B y V; la expresión se compila y corre en bloques en todos los núcleos (un millón de puntos con ruido en decenas de milisegundos). Un error muestra la columna en el panel del modificador.
- Primitivas: Rejilla, Cubo, Esfera UV, Icoesfera, Cilindro, Cono, Línea de malla, Círculo de malla, Línea de curva y Círculo de curva crean geometría de la nada (el Cono queda con la base en z = 0, como en Blender). Curva a malla barre un perfil a lo largo de las curvas; Extruir malla (vértices, aristas, caras una a una o en regiones, con los campos Arriba y Lado), Subdividir malla, Superficie de subdivisión y Booleano de malla cambian la malla.
- Instancias y puntos: Instanciar en puntos pone una geometría en cada punto (rotación y escala por punto, sin copiar la geometría); Realizar instancias cambia las instancias por copias reales; Distribuir puntos en caras esparce puntos al azar según la Densidad (la misma Semilla da los mismos puntos).
- Interruptor elige entre dos valores (números y vectores por elemento; geometría, evaluando solo la elegida). Capturar atributo guarda el valor de un campo en la geometría para leerlo después, aunque cambie.
- Zona de repetición (Entrada y Salida de la repetición, que entran juntas por el menú Añadir): los nodes entre las dos corren Iteraciones veces, la geometría de una vuelta entrando en la siguiente; la salida Iteración cuenta las vueltas.
- Zona de simulación (Entrada y Salida de la simulación): el estado pasa de un fotograma al siguiente, desde el fotograma inicial de la escena (Tiempo delta: el tiempo entre fotogramas). Los fotogramas calculados se guardan y aparecen en la pestaña Simulación, en Simulaciones de la escena; Limpiar cachés (o cambiar el árbol) empieza de nuevo desde el primer fotograma, y Saltar deja el estado como estaba.
- Diez grafos de referencia (tools/geonodes_ref.py) se montaron en Blender 5.3 y en Tlender: los conteos, la caja, el centro, el área, el volumen y un atributo guardado dan el mismo resultado.
- Archivos .blend: Importar .blend lee los grupos de nodes de geometría de los modificadores Geometry Nodes (los nodes que Tlender tiene, con valores, propiedades, conexiones y zonas); un node sin equivalente queda fuera y aparece en el informe de la importación por su nombre. Exportar .blend (Blender 5.3) graba los grupos y los modificadores; el Wrangle, que es solo de Tlender, queda fuera con un aviso. Los diez grafos de referencia hacen el viaje completo: hechos en Blender, importados, exportados de nuevo y abiertos en Blender dan los mismos números.
@see modifiers

## Renderizar desde la línea de comandos {#command-line}
@tags linea de comandos render sin ventana cola batch terminal exportar hornear bake simulacion --render --bake --queue --export automatizar
Tlender renderiza y exporta sin abrir la ventana, desde un terminal o un archivo .bat:
- tlender.exe --render escena.tlend renderiza el fotograma actual de la escena en su ruta de salida (panel Salida).
- --frame 12 elige un fotograma; --frames 1-48 un intervalo; --anim el intervalo de la escena.
- --output "//salida/plano_####" cambia la ruta de salida (// es la carpeta del archivo; # se vuelve el número del fotograma). --samples y --percent cambian las muestras y el porcentaje de la resolución. --device cpu o gpu cambia el dispositivo.
- --keep salta los fotogramas que ya tienen archivo; --overwrite los rehace. Sin ninguno de los dos vale la opción Sobrescribir de la escena.
- tlender.exe --bake escena.tlend hornea las simulaciones que guardan .tlsim (telas, cuerpos blandos y cuerdas), cada cuadro en el archivo en cuanto termina. --sim CLOTH elige un tipo (CLOTH, SOFTBODY, ROPE; los otros tipos, como SMOKE, LIQUID o RIGID, solo entran cuando se piden con --sim y guardan en su propio formato); --name "Paño > Cloth" elige una simulación por el nombre que aparece en Física > Simulaciones de la escena; --free borra los horneados en vez de hacerlos. Interrumpido, ejecutar el mismo comando de nuevo continúa desde el último cuadro entero.
- tlender.exe --queue cola.txt ejecuta varios trabajos, uno por línea (--render o --bake), con las mismas opciones. Los fotogramas renderizados quedan anotados en cola.txt.feito y los cuadros simulados quedan en los .tlsim: si la cola se interrumpe, ejecutar el mismo comando de nuevo continúa donde paró.
- tlender.exe --export escena.tlend salida.glb exporta la escena (.glb .gltf .fbx .obj .ply .stl .usd .usda .usdc .abc).
- --log archivo.txt graba el avance en un archivo. El programa termina con 0 cuando salió bien, 1 cuando algo falló, 2 cuando la línea de comandos está mal y 3 cuando paró antes del final.
- La salida tiene que ser una imagen por fotograma (no un vídeo), y el Denoiser de la escena no se aplica por aquí.
@see shortcuts text-editor sim-bakes

## IA mediante MCP (Claude Code, Claude Desktop) {#mcp}
@tags ia inteligencia artificial mcp model context protocol claude asistente servidor token api referencia automatizar chat agente
Tlender puede ser usado por un programa de IA (Claude Code, Claude Desktop, un editor de código con IA) mediante MCP, el Model Context Protocol: la IA lee la escena, crea y edita objetos, materiales, modificadores y claves, ejecuta operadores, renderiza y mira la vista.
- Actívalo en Preferencias > IA > Activar el servidor MCP. Queda desactivado hasta que lo actives, escucha solo en este equipo (127.0.0.1, puerto 47823) y pide un token en cada petición.
- La IA puede: Solo leer la escena (por defecto) o Leer y editar. Cada acción de la IA es un paso de deshacer llamado "AI: ...", así que Ctrl+Z deshace lo que hizo. Las ediciones solo ocurren en el Modo Objeto.
- Modelado por la IA: crea mallas con vértices y caras, extruye, inserta, bisela y corta, despliega los UV, cambia el color, la fuerza y el cielo del Mundo y fotografía su propio trabajo desde varios ángulos para comprobarlo, con un paso de deshacer por acción. Las herramientas del Mundo de la IA no abren archivos: para un HDRI, carga primero la imagen en la escena. Un preajuste de cielo también cambia la exposición, y deshacer no recupera la exposición ni el fondo transparente.
- Permitir scripts de Python habilita la herramienta run_python (código Python dentro de Tlender): actívalo solo si confías en el programa de IA.
- Claude Code: en Conectar un cliente de IA, Copiar comando de Claude Code y pégalo en una terminal (claude mcp add --transport http tlender http://127.0.0.1:47823/mcp --header "Authorization: Bearer <token>").
- Claude Desktop y los demás que solo abren un programa: Copiar configuración (stdio) y pégala en el archivo de configuración del cliente. tlender_mcp.exe, junto a Tlender, conecta el cliente al servidor y lee el puerto y el token de las preferencias.
- Aceptar conexiones de la red local deja que otro dispositivo de tu red se conecte (siempre con el token). Generar token nuevo invalida el anterior.
- La referencia de la API (operadores con sus argumentos, acciones del teclado, rutas de datos, nodos con sus entradas, modificadores con sus ajustes, formatos y ejemplos) sale del propio programa: la IA busca con la herramienta search_api antes de actuar. Guardar la referencia de la API guarda tlender_api.md y tlender_api.json; desde la línea de comandos, tlender.exe --api-reference carpeta.
- Lo que hizo la IA aparece en el registro de la sección (y en mcp_log.txt en la carpeta de configuración, si está marcado).
@see command-line text-editor

## Atajos de teclado {#shortcuts}
@tags atajos teclas keymap lista todos
Todos los atajos del programa, de tu mapa de teclas actual (cámbialos en Preferencias > Mapa de teclas). La búsqueda del manual también encuentra atajos por nombre o tecla.
@keymap ALL

## El formato .tlend {#file-format}
@tags archivo formato version tlend
Un .tlend es un archivo de texto con la escena entera: objetos, mallas (con UVs, costuras y grupos de vértices), materiales y nodos, armatures, actions, capas de animación, AnimGraphs, marcadores, propiedades personalizadas, drivers, restricciones de objeto y ajustes de render. La versión actual es la 14; los archivos de las versiones 1 a 13 se abren con normalidad (las claves antiguas se convierten en actions).
@see files

## Consejos de rendimiento {#tips}
@tags lento rapido rendimiento performance gpu
- El primer render de un tipo de material en la GPU compila el kernel; después queda en caché.
- En el viewport renderizado, mover la cámara es barato; mover objetos reinicia el render.
- Las influencias automáticas en mallas grandes se calculan en segundo plano: sigue trabajando.
- Rig pesado: deja el skinning en la GPU encendido, ejecuta Verificar rig antes de entregarlo y usa Malla reducida o Solo los huesos en la vista mientras animas.
- El Render X es mucho más rápido en interiores (luz indirecta); el Ray Tracing es la referencia sin sesgo.
- Usa la vista previa escalonada y el rango de vista previa para revisar el blocking sin esperar a toda la escena.
@see render-engines rendered-viewport rig-performance

## Lo que todavía falta {#limitations}
@tags falta limitaciones futuro
Algunas funciones de Blender todavía no existen: NLA, drivers, retarget entre rigs, Spline IK y restricciones de objeto, subsurface (se renderiza como difuso), JPEG/EXR, importar .blend y modificadores aparte del Armature. Tlender crece con cada versión.
