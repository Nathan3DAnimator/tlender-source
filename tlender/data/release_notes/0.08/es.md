# Tlender 0.08
@date 2026-10-29
@summary Tiempo real con Nanite, cielo y lluvia, tracking y rotoscopia, pestaña Rigging, pestaña Simulation, temas, actualización automática y mucho más.

Estas son las notas de la versión 0.08. Cada elemento dice qué cambió y, en las optimizaciones, los números de antes y de
ahora.

## Tiempo real: Nanite, F12 rápido y modos de visualización {#realtime}
@kind new
El motor Tiempo real ganó niveles de detalle por clusters, como Nanite: las mallas pesadas y los personajes con huesos
dibujan menos triángulos lejos de la cámara, sin costuras. El F12 reutiliza la escena que la vista ya tiene lista, y la
resolución del render final puede quedar por debajo del 100% con el TSR completando el resto.
- Modos de visualización como los de Unreal: Clusters, Triángulos, Niveles de detalle, Solo iluminación, Caché de
  radiancia, Complejidad de luces, MegaLights, Texturas virtuales y otros, en el popover del sombreado.
- DLSS y TSR en la vista y en el F12.

| Escena pesada (6,75 M triángulos) | Antes | Ahora |
|---|---|---|
| Triángulos dibujados | 3,94 M tri | 1,42 M tri |
| F12 de 64 fotogramas | 66,6 s | 9,1 s |

## Niebla volumétrica, luces volumétricas, DOF y desenfoque de movimiento en Tiempo real {#volumetrics}
@kind new
Una niebla de altura como la de Unreal, con densidad, color, ruido y viento, en los tres motores. Cada luz puede tener
su propio haz volumétrico (como las luces visibles de Cinema 4D), en la niebla o sola. El Tiempo real ahora muestra
volúmenes, humo y fuego, profundidad de campo y desenfoque de movimiento, en la vista y en el F12.
- Pestaña Mundo > Niebla volumétrica; propiedades de la luz > Luz volumétrica.

## Cielo y lluvia {#sky-rain}
@kind new
Un cielo completo con atmósfera, sol, luna, estrellas y nubes volumétricas, con la hora del día, las estaciones y el
viento, y 13 ajustes preestablecidos (amanecer, atardecer, noche estrellada, tormenta...). La lluvia reacciona a la
escena: moja solo lo que está expuesto (bajo un techo queda seco), junta charcos donde el agua realmente se detiene,
escurre y gotea desde los bordes de los techos, con salpicaduras y ondas en los charcos.
- Pestaña Mundo > Cielo y Lluvia; Agregar > Simulación > Cielo y clima.
- Nodos nuevos: Cielo, Textura de cielo, Información de lluvia, Superficie mojada y Ondas de lluvia.

## Motion tracking y reconstrucción de la escena {#tracking}
@kind new
Una pestaña Motion Tracking con el Editor de clips: hace el tracking del video, resuelve la cámara (también con la lente
desconocida), arma la escena 3D con la cámara animada, reconstruye una malla del entorno, estima el sol y el cielo del
video y arma la composición para que el 3D se mezcle con el video, con sombra, grano y desenfoque iguales.
- El botón Todo automático hace todo eso de una vez.
- Capas de render: renderiza solo los personajes, solo la sombra (shadow catcher) o la oclusión.

## Rotoscopia {#rotoscoping}
@kind new
Una pestaña Rotoscoping con máscaras por splines (Bézier y B-spline, pluma por punto, keys por forma y por punto, motion
blur), tracking planar como el de Mocha (para cuando algo pasa por delante) y una rotoscopia automática: una caja o
algunos clics en el objeto y queda recortado y seguido por el video. Con SAM 2.1 instalado, la automática usa el modelo
de Meta en la GPU.
- El nodo Máscara lleva la máscara al compositor; exporta en PNG o EXR.

## Animation Timeline y playblast {#animation}
@kind new
Una línea de tiempo dedicada a los animadores, con las herramientas de AnimBot: sliders de tween, ease y empujar, mover
keys, intervalos, stagger, overlap, reductor de keys, smart key, keys en 2s, colores de keys, locators y marcadores por
personaje. La biblioteca de poses muestra miniaturas cuadradas por la cámara. El playblast graba la vista en video o
imágenes, sin overlays.

| Playblast de 240 fotogramas en 1080p | Antes | Ahora |
|---|---|---|
| Video H.264 | 100 s | 6 s |

## Pestaña Rigging, panel de rig y rig facial {#rigging}
@kind new
Una pestaña Rigging. El Panel de rig muestra las colecciones de huesos en filas que organizas, con el cambio IK/FK
debajo. El auto-rig ganó módulos de rostro (mandíbula, labios con cierre, párpados que parpadean sobre el ojo, cejas,
mejillas, nariz, lengua), colocación por marcadores clicados en la malla, pesos del rostro y las 52 shape keys de ARKit.
- Editor nuevo Controles faciales, con joysticks y sliders.

## Física de huesos, músculos y grasa {#rig-physics}
@kind new
Huesos que se balancean y chocan con otros huesos y con la malla (una capa que golpea el cuerpo, ignorando la parte de
la malla que mueve el propio hueso), estables incluso en casos extremos. El modificador Muscles & Fat infla los músculos
al flexionar y hace que la grasa se mueva, con ajustes preestablecidos.

| 512 huesos dinámicos chocando | Antes | Ahora |
|---|---|---|
| Por fotograma | 389 ms | 47 ms |

## Pestaña Simulation con nodos {#simulation}
@kind new
Una pestaña Simulation como EmberGen y LiquiGen: arma gases, líquidos, terreno y partículas con nodos (formas,
emisores, fuerzas, colisionadores, combustión, whitewater) y ellos crean y mantienen los objetos de la simulación. 50
plantillas listas. El material del gas y del líquido se edita en el Editor de shaders.

## Simulaciones más rápidas en escenas grandes {#sim-performance}
@kind perf
Humo y líquidos en una casa entera con varias habitaciones, puertas y ventanas: las paredes se vuelven colisionadores
una sola vez, el dominio crece sin reasignar en cada paso y el bake graba los archivos en paralelo con la simulación.

| Casa en llamas, 4,8 M celdas, 250 fotogramas | Antes | Ahora |
|---|---|---|
| Bake en disco | 350 s | 28,7 s |
| Reproducir | 13,7 s | 6 s |

## Mojar y quemar; terreno con salpicaduras {#burn-wet}
@kind new
El modificador Quemar extiende el fuego por la malla: carboniza y deja negro, o consume como papel hasta desaparecer,
con el borde en brasa naranja y blanca, y alimenta el humo. La Capa mojada pone un material mojado encima de donde pasó
el líquido, secándose con el tiempo. El terreno deformable ya no se estira cuando algo sube y salpica tierra cuando algo
cae.

## Texturing como Substance Painter {#texturing}
@kind improved
Arrastra un material del estante a la malla sin salir del modo de pintura, con la región resaltada (texture set, ID de
color, isla UV o parte de la malla). Los materiales inteligentes funcionan (hornean los mapas de la malla solos cuando
faltan). Importa materiales PBR descargados de internet (imágenes, carpeta o .zip, con mapas ORM y ARM).

## Subsurface, Noise 4D y el fuego {#shading}
@kind new
Subsurface de verdad (random walk, como Cycles), en el Principled y en el nodo Dispersión subsuperficial, también en la
pestaña Texturing. La Textura de ruido ganó 1D, 2D y 4D y los tipos de Blender. El fuego de los shaders quedó naranja y
amarillo, y el humo de las llamas tiene sombra, luz propia y humo del calor ajustables.

## Fur animado y hair de Blender {#fur}
@kind perf
Los personajes con pelaje se animan en Tiempo real sin convertir la escena en cada fotograma, y el hair y las
partículas de archivos .blend (Curves y el sistema antiguo) se importan.

| Personaje con 1 M de hebras en Tiempo real | Antes | Ahora |
|---|---|---|
| Actualización por fotograma | 7,1 s | 0,3 ms |

## Pipeline: enlaces entre archivos {#pipeline}
@kind new
Archivo > Vincular y Pipeline: cada departamento trabaja en su archivo (Modelado, Textura, Rigging, Animación, FX,
Iluminación, Render) vinculado a los demás. Cuando el modelo cambia poco, las UV, los pesos y las shape keys se
transfieren; la animación puede usar una versión ligera de la malla.

## Vista Sólido: alfa, canales y DOF; formatos de imagen {#viewport-solid}
@kind new
En Sólido con Textura, el alfa de las imágenes recorta, y una caja muestra solo un canal del material (color base,
rugosidad, metálico, normal...). Por la cámara, la vista muestra la misma profundidad de campo del render. Tlender abre
todos los formatos de imagen de Blender: TIFF, OpenEXR (todos los códecs), WebP, JPEG 2000, DDS, PSD, TGA, BMP, Iris,
DPX, Cineon, HDR, y AVIF/HEIF a través de Windows.

## Fluidez: sin tirones y sin esperar kernels {#fluidity}
@kind perf
Cambiar una luz, el sol o un valor de material mientras se renderiza ya no rehace la escena: solo la parte que cambió va
a la GPU. Los kernels de todos los motores se compilan al abrir. El Render Animation volvió a funcionar con cualquier
motor y formato, y hay un botón junto a Renderizar imagen.

| Vista renderizada, escena de 1,59 M triángulos | Antes | Ahora |
|---|---|---|
| Arrastrar la intensidad del sol | 4 FPS | 120 FPS |
| Maximizar la vista (peor fotograma) | 435 ms | 38 ms |

## Interacción: cuentas, números en G/R/S y cursor continuo {#interaction}
@kind improved
Cuentas en cualquier campo (1m + 30cm, pi/2 rad); números escritos durante G/R/S (R Z 90); #frame en un campo crea un
driver; el ratón da la vuelta por el área durante un arrastre; Shift+clic selecciona un intervalo en el Outliner y
arrastrar sobre las casillas activa o desactiva varias; la rueda hace zoom dentro de la vista de cámara sin salir de
ella.

## Temas y ajustes de interfaz {#themes}
@kind new
14 temas (los de Blender y los de Maya, Unreal, Houdini, Cinema 4D, Source Filmmaker...) y ajustes preestablecidos que
cambian tema, atajos, navegación y pestañas para parecerse a esos programas. Un editor de temas y un modo de edición de
la interfaz para ocultar elementos y reordenar barras.

## Manual: referencia de todos los nodos {#node-manual}
@kind new
Ayuda > Manual > Nodos: todos los nodos del Editor de shaders, del Mundo, del Compositor y del AnimGraph, dibujados como
en el editor, con la explicación de cada entrada y salida, una vista previa y un ejemplo. F1 sobre un nodo abre su
página.

## Pantalla de inicio e icono nuevo {#splash}
@kind novo
Al abrir, Tlender muestra una pantalla de inicio como la de Blender: la imagen con la versión, Archivo nuevo, Abrir y
Recuperar la última sesión a la izquierda, los archivos recientes a la derecha y accesos a las notas, el manual, el
informe de errores y las sugerencias abajo. Un clic fuera de ella o Esc la cierra.
- Ayuda > Pantalla de inicio la abre de nuevo; la casilla "Mostrar al abrir Tlender" (y Preferencias > Interfaz) la
  desactiva.
- Archivo > Abrir reciente lista los últimos archivos abiertos o guardados.
- El programa tiene su propio icono en la ventana, la barra de tareas y el Explorador.

![La pantalla de inicio, con el aviso de la versión nueva arriba](splash.png)

## Notas de la versión {#release-notes}
@kind novo
Ayuda > Notas de la versión (debajo del Manual) muestra qué cambió en cada versión, con imágenes y textos. La primera vez
que se abre una versión nueva, la pantalla de inicio muestra un aviso encima de ella, con un botón a las notas y otro
para cerrarlo.
- En las optimizaciones, una tabla con Antes y Ahora muestra también la ganancia.
- Haz clic en una imagen para verla en su tamaño original.

## Actualización automática {#updater}
@kind novo
Al abrir, Tlender busca una versión nueva en las releases de GitHub (nunca las betas). Si encuentra una, pregunta:
Actualizar, Cerrar o No avisar nunca. Actualizar descarga el paquete, verifica la firma del proyecto y lo instala cuando
Tlender se cierra, abriendo la versión nueva. Ayuda > Buscar actualizaciones hace la misma búsqueda al momento.
> Un paquete que no coincide con la firma nunca se instala.

## Informes y sugerencias para los desarrolladores {#reports}
@kind novo
El informe de errores y el de fallos pueden ir directo al GitHub del proyecto, y Ayuda > Enviar sugerencia manda una
idea con tu nombre. Antes de salir del equipo, el texto pierde tu nombre de usuario, la carpeta personal, el nombre del
equipo y los correos; sin internet espera en una cola y se envía la próxima vez.

## Estabilidad {#stability}
@kind fix
Una revisión general con pruebas automáticas que hacen clic por la interfaz y abren archivos dañados encontró y corrigió
cierres y bloqueos: GPU sin memoria (terreno, hair, texturizado), F3 en el Modo Pose, archivos .blend, .usdc y glTF
dañados, deshacer en medio de un trazo de pintura, hair con dinámica después de editar el cuerpo y Conectar camino de
vértices (J) en una malla grande.
