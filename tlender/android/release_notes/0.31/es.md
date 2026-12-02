# Tlender Mobile 0.31
@date 2026-11-27
@summary Rotoscopia más simple, menos tropiezos para quien empieza, tutorial con ejemplos y correcciones en el intercambio de archivos.

Estas son las notas de la versión 0.31 de Tlender Mobile, con lo que cambió desde la 0.29.

## Pestaña Recortar guiada {#recortar}
@kind melhoria
La rotoscopia tiene la pestaña **Recortar**, con cinco pasos marcados a medida que avanzas: abrir el video, marcar con
pins, propagar, elegir la calidad y usar el resultado. Abrir el video ya lleva a los pins, y **Objeto** o **Fondo** en
la barra indican si el toque marca lo que queda o lo que sale. La caja ya no borra los pins. La calidad ahora es solo
**Rápida**, **Buena** o **Máxima**, y el **Plano en la cámara** está en el propio editor. En el móvil el recorte usa el
método propio (sin SAM 2 y sin ViTMatte).

## Propagar y exportar sin congelar {#exportar}
@kind melhoria
Propagar y exportar el recorte ya no detienen la interfaz y se pueden cancelar. La exportación tiene la opción de PNG
RGBA de 16 bits, sigue el intervalo del video y avisa si falta recortar algún fotograma.

## Menos tropiezos para quien empieza {#facilidade}
@kind melhoria
- La pantalla de render dice cuántos fotogramas se van a grabar y dónde. Android no graba MP4: Tlender ahora lo avisa
  y ofrece el botón **Usar AVI**.
- Después de grabar un video, **Guardar una copia...** en la ventana de render saca el archivo de la carpeta interna de
  la app.
- Si fallan los pesos automáticos, el mensaje dice el motivo.
- Al emparentar con el orden de selección invertido, las opciones de deformación aparecen desactivadas, con el orden
  correcto escrito.
- El menú de la línea de tiempo ahora tiene **Extrapolación**, para repetir un ciclo de animación.

## Primeros pasos, imágenes en el manual y proyectos de ejemplo {#aprender}
@kind novo
El manual tiene el tutorial **Primeros pasos**, capturas (hechas en Tlender para PC) y enlaces entre páginas. La
pantalla inicial tiene el área **Aprender**, con el tutorial y dos proyectos de ejemplo (una taza y una pelota que
rebota), que se abren sin nombre para que guardes tu copia.

## IA (MCP) {#automacao}
@kind melhoria
Por MCP ahora se puede salir del Modo Edición, varias acciones de teclado en la misma llamada entran en una cola, y hay
comandos para crear huesos, emparentar con pesos, posar, cambiar materiales y ajustar el render.

## Intercambio con otros programas {#pipeline}
@kind correcao
- Alembic: al exportar ya no se pierde la animación de shape keys de una malla sin armature.
- glTF: al importar ya no se descarta la animación de shape keys de una malla con armature.
- Los materiales con un factor que multiplica la textura conservan la textura al exportar a otros formatos; el factor
  en sí no se exporta.

## Correcciones {#correcoes}
@kind correcao
El recorte fino de la rotoscopia podía quedarse colgado a mitad del video sin poder cancelar. El clic que cierra la
pantalla inicial ya no se convierte en un pin. La interpolación de las claves que informaba el MCP tenía los nombres
cambiados. Traducciones de la rotoscopia corregidas.
