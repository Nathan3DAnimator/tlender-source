# Tlender Mobile 0.02
@date 2026-11-04
@summary Biblioteca de poses, selección circular, fondo transparente, antialiasing, rigs mecánicos, silueta en el selector, links del .blend y Gaussian splats.

Estas son las notas de Tlender Mobile 0.02: las novedades de la 0.20 del PC y el video en las texturas. ¡Gracias por las sugerencias!

## Selección circular (C) {#circle-select}
@kind novo
Como en Blender: C en la vista muestra un círculo que pinta la selección al arrastrar con el botón izquierdo; Shift o el
botón del medio borran, la rueda o +/- cambian el tamaño y el botón derecho, Esc o Enter salen. Vale para vértices,
aristas y caras (todos los objetos en el Modo Edición), huesos (el círculo toma el cuerpo del hueso) y objetos. También
en Seleccionar > Selección circular. (Sugerencia #106.)

## Fondo transparente {#film-transparent}
@kind novo
Render > Película y píxeles > Transparente, igual al Film > Transparent de Blender: el World sigue iluminando la escena,
pero no aparece detrás de ella. Funciona en Ray Tracing, Render X y Tiempo real, en el render final y en la vista
Renderizada; la ventana del render muestra un tablero detrás, y PNG, EXR, TIFF y WebP en RGBA guardan el alfa. Los
archivos de Blender con la opción activada abren con ella. (Sugerencia #90.)

## Antialiasing de la vista {#viewport-aa}
@kind melhoria
Los bordes de la vista y de la interfaz ahora se suavizan (multisampling 4x por defecto). En Preferencias > Vista >
Calidad > Antialiasing se puede elegir Desactivado, 2x, 4x u 8x; el cambio vale al abrir Tlender de nuevo.
(Sugerencias #79 y #80.)

## Biblioteca de poses {#pose-library}
@kind novo
Un editor nuevo, en la pestaña Animation junto al Editor de gráficos (y en Animación en el menú de editores): las poses
guardadas como miniaturas por la cámara de la escena. Muestra todas las poses del archivo o solo las del personaje
seleccionado, filtra por el origen (Animación, de un plano, o Rigging, entregada con el rig) y por el nombre, y aplica con
mezcla, reflejada y solo en los huesos seleccionados. El botón derecho selecciona los huesos de la pose, renombra, cambia
el origen y vincula la pose al personaje. (Sugerencia #102.)

## Silueta en el selector de personaje {#picker-silhouette}
@kind melhoria
El Character Picker muestra la silueta del personaje detrás de los botones (de frente y de lado) y una línea fina de cada
botón hasta el hueso que mueve. El botón Mostrar activa y desactiva las dos y cambia el color de la silueta, y eso queda
guardado con el rig. Los botones ganaron las formas Triángulo y Hexágono. El tablero de los Controles faciales muestra la
cabeza real en lugar de la elipse. (Sugerencia #101.)

## Rigs mecánicos listos {#mech-rigs}
@kind novo
Añadir > Armature > Mecánico: Pistón (cilindro y vástago que se estiran y giran entre dos controles), Engranajes (girar el
primero gira los otros en la proporción de sus dientes), Cadena (eslabones a lo largo de una curva con cuatro controles) y
Cable (un tubo flexible con tres controles). Todo hecho con restricciones y drivers comunes, para que el rigger los edite.
(Sugerencia #92.)

## Menú de editores organizado {#editor-menu}
@kind melhoria
Preferencias > Personalizar > Menú de editores: el menú de tipos de editor puede quedar como siempre, por función
(Animadores, Modelado, Texturizado, VFX, Simulación, General) o a su manera, con sus grupos, nombres y orden. Un editor
que quede fuera de todos los grupos aparece en Otros, para que nada desaparezca. (Sugerencia #81.)

## Links del .blend: objetos y overrides {#blend-links}
@kind melhoria
Las escenas de Blender con objetos vinculados directamente de otro .blend ahora traen esos objetos, y los personajes con
Library Override (el rig vinculado y posado en la escena) llegan con la malla y la armature de la biblioteca y con la
pose, el lugar y la animación hechos en la escena. Las bibliotecas se buscan como las colecciones vinculadas de la 0.16.
(Sugerencia #82.)

## Gaussian splats {#gaussian-splats}
@kind novo
Importar > PLY lee archivos de Gaussian Splatting (3DGS): cada punto se vuelve un splat con su color, opacidad, tamaño y
rotación, dibujado en la vista de atrás hacia adelante y mezclado con las mallas por la profundidad. Propiedades del
objeto > Gaussian splats los activa, desactiva y cambia su tamaño. El color que cambia con el ángulo de vista todavía
queda fuera, y el render final todavía no muestra los splats. (Sugerencia #73.)

## Video en las texturas {#mobile-video}
@kind novo
El node Image Texture, las imágenes de referencia y el Editor de imagen ahora reproducen videos también en Android (MP4,
MOV, MKV, WebM... lo que el dispositivo decodifique), junto con la línea de tiempo, como en el PC. (Sugerencia #77.)

## Selección circular en la Barra táctil {#mobile-circle}
@kind novo
El botón C de la Barra táctil activa la selección circular: el dedo pinta la selección, Shift (en la barra) borra y Esc
sale.

## Origen de los reportes {#report-origin}
@kind melhoria
Las ventanas de envío de bug, crash y sugerencia ahora avisan que junto con el envío van el estado y el país donde usted
está, aproximados (sin la IP ni la ciudad).

## Animación más rápida con texturas {#anim-speed}
@kind desempenho
Reproducir la línea de tiempo y mover los controles del rig es mucho más ligero, sobre todo con la vista en Sólido >
Textura: el personaje deformado ahora usa el skinning en la GPU también con las texturas. La Línea de tiempo de animación,
la Dope Sheet, el Editor de gráficos y el Selector de personaje también son mucho más rápidos con rigs grandes.
(Reporte #107.)

## FPS con el dispositivo acostado {#mobile-fps}
@kind desempenho
Con el celular o la tablet acostados, Tlender rehacía las imágenes de la pantalla en cada cuadro y los FPS bajaban mucho
(en el emulador, de 60 a 9). Ahora es igual que de pie. (FPS bajo en el S23 Ultra.)

## Envío de reportes y actualización automática {#mobile-net}
@kind correcao
Enviar un bug, un crash o una sugerencia desde Tlender Mobile daba error: ahora se envía como en la PC. Y la actualización
automática funciona: Tlender Mobile encuentra la versión nueva, la descarga, verifica la firma y abre el instalador de
Android (la primera vez Android pide permitir instalar apps desde Tlender).

## La interfaz en el celular {#mobile-ui}
@kind melhoria
La interfaz se ajusta a la pantalla pequeña: de pie, el Outliner y las Propiedades van debajo de la vista (antes quedaban
apretados al lado); acostado, la columna lateral es lo bastante ancha para los números de las Propiedades. Las pestañas de
espacios de trabajo que no caben se vuelven un botón con la lista, la pantalla de inicio cabe en la pantalla (con los
botones en dos filas cuando hace falta) y los botones con texto largo ya no invaden a los vecinos.

## Tiempo real cerca del modelo {#rt-near}
@kind correcao
Al acercarse a un personaje en la vista Renderizada del Tiempo real, los FPS bajaban mucho: cada píxel cubierto traza su
propia luz. La Resolución del viewport Automática ahora baja la resolución interna de una vez (antes tardaba unos 2
segundos) y la vuelve a subir cuando uno se aleja (antes podía quedarse en la mitad). Con una resolución fija que la GPU
no aguanta, el panel del Tiempo real lo avisa y ofrece el botón Usar Automática. La iluminación indirecta también quedó
un poco más ligera. (Reporte #88.)
