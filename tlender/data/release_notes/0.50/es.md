# Tlender 0.50
@date 2026-11-27
@summary Rotoscopia más simple y rápida, menos tropiezos para quien empieza, extensiones, tutorial con ejemplos y correcciones en el intercambio de archivos.

Estas son las notas de la versión 0.50, con lo que cambió desde la 0.48.

## Pestaña Recortar guiada {#recortar}
@kind melhoria
La rotoscopia tiene la pestaña **Recortar**, con cinco pasos marcados a medida que avanzas: abrir el video, marcar con
pins, propagar, elegir la calidad y usar el resultado. Abrir el video ya lleva a los pins. Haz clic en lo que queda y
clic derecho en lo que sale. La caja ya no borra los pins. La calidad ahora es solo **Rápida**, **Buena** o
**Máxima**, y el **Plano en la cámara** está en el propio editor.

## Rotoscopia más rápida {#rapida}
@kind desempenho
Con SAM 2 instalado, el clic en un pin responde en unos 0,1 s una vez preparado el fotograma. Recortar el video ya no
detiene la interfaz: primero una vista previa que ya muestra el resultado y después, en las calidades Buena y Máxima,
el borde fino. Hay **Cancelar** (o Esc) en el panel, y repropagar se detiene solo cuando el resultado ya no cambia.

## Exportar recorte {#exportar}
@kind melhoria
La exportación (con opción de PNG RGBA de 16 bits) ya no congela la pantalla y tiene progreso y Cancelar. El intervalo
sigue al video, aparece un aviso si falta recortar algún fotograma y, al final, el panel dice dónde guardó, con el
botón **Abrir la carpeta**.

## Menos tropiezos para quien empieza {#facilidade}
@kind melhoria
- La pestaña de render dice cuántos fotogramas se van a grabar y dónde, con el botón **Grabar un vídeo MP4**. Desde el
  menú, renderizar la animación ahora pide confirmación con ese resumen; Ctrl+F12 sigue empezando directamente.
- Al terminar, la ventana de render muestra lo que se grabó y tiene **Abrir la carpeta**.
- Si fallan los pesos automáticos, el mensaje dice el motivo (por ejemplo, ningún hueso tiene Deformar).
- En Ctrl+P con el orden de selección invertido, las opciones de deformación aparecen desactivadas, con el orden
  correcto escrito.
- El menú de la línea de tiempo ahora tiene **Extrapolación**, para repetir un ciclo de animación.

## Scripts, línea de comandos e IA (MCP) {#automacao}
@kind melhoria
- `tlender.exe --python script.py [escena.tlend]` ejecuta un script de Python sin abrir la ventana. `--help` ahora
  muestra `--python` y `--video`.
- Por script o MCP se pueden crear y eliminar huesos, emparentar con pesos, pesar vértices, posar huesos, cambiar el
  color, el metálico y la rugosidad de los materiales, ajustar el render, activar el sombreado suave y repetir curvas
  en ciclo.
- Por MCP ahora se puede salir del Modo Edición; varias acciones de teclado en la misma llamada entran en una cola en
  vez de perderse.

## Extensiones y ejemplos de script {#extensoes}
@kind novo
En **Preferencias > Extensiones** se pueden instalar extensiones de Python desde un .zip o una carpeta. Instalar no
ejecuta nada: la extensión llega desactivada y solo se ejecuta después de que la actives y aceptes el aviso. **Una
extensión activada no está aislada: tiene el mismo acceso que tú a la computadora.** Activa solo lo que venga de
alguien en quien confíes; Tlender no revisa el código.

El Editor de texto tiene el botón **Ejemplos**, con scripts listos que se abren como copia, y los paneles hechos por
script ganaron deslizadores, campos de número y de texto, casillas y listas de opciones. Los scripts usan el Python
instalado en la computadora.

## Primeros pasos, imágenes en el manual y proyectos de ejemplo {#aprender}
@kind novo
El manual tiene el tutorial **Primeros pasos** (modelado, material, rig, animación y video), capturas del programa y
enlaces entre páginas. La pantalla inicial tiene el área **Aprender**, con el tutorial y dos proyectos de ejemplo (una
taza y una pelota que rebota). Se abren sin nombre, para que guardes tu copia.

## Intercambio con otros programas {#pipeline}
@kind correcao
- Alembic: al exportar ya no se pierde la animación de shape keys de una malla sin armature.
- glTF: al importar ya no se descarta la animación de shape keys de una malla con armature.
- Los materiales con un factor que multiplica la textura (común en glTF) conservan la textura al exportar a otros
  formatos; el factor en sí no se exporta.

## Correcciones {#correcoes}
@kind correcao
El recorte fino de la rotoscopia podía quedarse colgado a mitad del video sin poder cancelar. El clic que cierra la
pantalla inicial ya no se convierte en un pin. La interpolación de las claves que informaba el MCP tenía los nombres
cambiados. También se corrigieron un error de uso de Vulkan en DLSS, otro al cerrar la línea de comandos y
traducciones de la rotoscopia.
