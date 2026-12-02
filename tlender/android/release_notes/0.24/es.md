# Tlender Mobile 0.24
@date 2026-11-22
@summary Texturas, sonidos y videos dentro del .tlend, rutas relativas (//) para enviar la carpeta del proyecto, una búsqueda inteligente cuando falta un archivo, el aviso de "Guardado" al guardar y archivos de Blender 2.79.

Estas son las notas de la versión 0.24 de Tlender Mobile: las sugerencias de los usuarios (#159, #160, #165 y #83), las mismas del Tlender 0.42 del PC.

## Empaquetar los archivos dentro del .tlend {#empacotar}
@kind novo
Archivo > Datos externos > Empaquetar recursos guarda dentro del .tlend una copia de cada textura, sonido, video, volumen y
fuente que usa la escena: el archivo se abre en otra computadora sin las carpetas. Desempaquetar recursos los saca de nuevo con
las opciones de Blender (en la carpeta del archivo, en //textures, //sounds, //videos..., o en la ubicación original, creando
o sobrescribiendo, o solo descartando la copia). "Empaquetar automáticamente" empaqueta todo cada vez que guarda. En el Editor
de imagen: Imagen > Empaquetar.

## Rutas relativas (//) {#relativos}
@kind novo
Los archivos dentro de la carpeta del .tlend ahora se guardan como //carpeta/archivo, como en Blender: se puede mover o enviar
la carpeta entera del proyecto y todo sigue encontrando sus texturas. Los que están fuera de la carpeta mantienen la ruta
completa. Archivo > Datos externos > Hacer rutas absolutas vuelve a lo de antes.

## Búsqueda inteligente de archivos que faltan {#procura}
@kind novo
Cuando abre una escena y una textura, sonido o video no está en esta computadora, la ventana Datos externos se abre y busca
sola: por el contenido (encuentra el archivo aunque esté renombrado, por la firma que graba el .tlend), por las carpetas del
proyecto (la carpeta movida a otro disco), por el nombre, por otra extensión (un .png que pasó a .jpg) y por nombres parecidos
("Pele Final" y "pele_final (2)"). Los encontrados con certeza ya vienen marcados; "Usar los encontrados" los cambia todos de
una vez (y se puede deshacer). También en Archivo > Datos externos > Buscar archivos que faltan, con "Buscar en otra carpeta".

## Aviso de "Guardado" {#salvo}
@kind melhoria
Al guardar (Ctrl+S o el botón) aparece abajo de la pantalla un aviso "Guardado: archivo.tlend" con una marca de verificación (roja cuando no
se pudo guardar).

## Archivos de Blender 2.79 {#blender-279}
@kind novo
Los archivos .blend de Blender 2.79 se abren: las capas y los grupos pasan a colecciones, los materiales de Blender Internal pasan
a Principled aproximados (especular, dureza, espejo, vidrio, alfa, emisión y texturas) y las luces llegan con la fuerza correcta.
Los archivos de Blender 2.80 a 3.6 se compararon con esos mismos Blenders; las luces de área de archivos anteriores a 4.0 ahora
tienen la fuerza que les da Blender 4.

## Archivos guardados con esta versión {#formato}
@kind melhoria
Los .tlend guardados con la 0.24 de Mobile (y la 0.42 del PC) no se abren en versiones anteriores de Tlender (el formato ganó las rutas relativas y los
archivos empaquetados). Los archivos antiguos siguen abriéndose.
