# Tlender 0.26
@date 2026-11-14
@summary Render más limpio y más rápido: vista nítida sin DLSS, árbol de luces, Tiempo real sin puntos blancos, ojos de vidrio y pelaje del .blend; barras en columnas, atajos de los modificadores y organizar nodos.

Estas son las notas de la versión 0.26: los tres renderizadores con menos ruido y una imagen más fiel, el pelaje de los
personajes de Blender y una interfaz más fácil de organizar.

## Vista Renderizada nítida sin DLSS {#pt-sharp}
@kind correcao
Sin DLSS, Ray Tracing y Render X mostraban la vista borrosa: la preferencia Tamaño del píxel podía quedar en 8 (1/8 de
la resolución). Vuelve a Automático, que ahora renderiza cada píxel como Blender, las opciones dicen lo que hacen y la
vista avisa cuando está en resolución reducida. La imagen muestra el ruido fino que se va limpiando, como en otros
programas.

## Árbol de luces {#pt-lighttree}
@kind desempenho
Las escenas con muchas luces salen mucho más limpias: con 257 luces, el ruido baja 4,5× con 64 muestras, por un 10% más
de tiempo aproximadamente. Vale para Ray Tracing y Render X.

## Tiempo real sin puntos blancos {#rt-fireflies}
@kind correcao
Con DLSS o TSR, las escenas con muchas luces pequeñas se llenaban de puntos blancos, sobre todo con la cámara en
movimiento. La luz directa ahora pasa por el filtro del motor antes del DLSS Ray Reconstruction, que también recibe la
distancia de cada rayo: en una escena de prueba los puntos bajaron de 1937 a 50 por fotograma con la cámara en
movimiento, y de 123 a 16 con la cámara quieta.

## Ojos de vidrio y emisión en Tiempo real {#rt-glass}
@kind correcao
Detrás de un vidrio (la córnea de un ojo), Tiempo real ahora sigue el rayo como Ray Tracing: el iris aparece con sus
colores y estrías reales, en lugar de un disco negro. Los reflejos y refracciones muestran la emisión procedural real.

## Pelaje del .blend {#blend-fur}
@kind novo
Los personajes con pelaje de partículas de Blender (como Foxy) llegan con su pelo: la misma cantidad de fibras, longitud
y color, el Subdivision aplicado antes de las partículas y los drivers del pelo yendo y volviendo en el .blend. En Tiempo
real las fibras ahora se reparten por todo el cuerpo, en lugar de quedarse en una parte.

## Barras en columnas {#ui-columns}
@kind melhoria
Las categorías de las barras de herramientas pueden quedar una al lado de otra: arrastra una categoría junto a otra y se
reorganizan, como las ventanas. Por defecto hay 3 columnas, y se puede volver al diseño por defecto.

## Atajos de Shift, Ctrl y Alt en la barra de estado {#ui-modifiers}
@kind novo
Manteniendo Shift, Ctrl, Alt (o una combinación), la barra de estado muestra lo que se puede hacer con ellos en el editor
y el modo bajo el ratón, según el perfil de atajos activo.

## Organizar nodos {#nodes-arrange}
@kind novo
En todos los editores de nodos, el botón Organizar deja el gráfico legible de una vez (columnas por el orden de los
nodos, sin cruzar conexiones), con deshacer. Teclas para los seleccionados: Shift+O organizar todo, Ctrl+Shift+O los
seleccionados, Shift+Alt+H en fila, Shift+Alt+V en columna (Ctrl+Shift+Alt+V en el perfil Maya), Ctrl+Alt+H/V distribuir
y Shift+Alt+J juntar.

## Datos de uso anónimos {#usage}
@kind novo
En la primera apertura, una ventana pide permiso para enviar datos de uso anónimos: solo el país y el estado donde se
abre el programa, con un identificador aleatorio creado en el dispositivo. No se guarda ninguna IP ni dato personal. Los
botones Permitir y Ahora no tienen el mismo peso, y la elección se cambia en Preferencias > Interfaz. Sin permiso, no se
envía nada.

## Tamaño de la actualización {#update-size}
@kind correcao
Al descargar una actualización, la ventana mostraba siempre el tamaño del paquete entero. Ahora muestra el tamaño de lo
que realmente se descarga (solo los archivos que cambiaron).
