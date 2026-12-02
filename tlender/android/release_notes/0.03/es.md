# Tlender Mobile 0.03
@date 2026-11-04
@summary Informes de fallos en el móvil, informes de error guardados, zoom con dos dedos en las ventanas y ventanas que caben en la pantalla.

Estas son las notas de Tlender Mobile 0.03: correcciones del envío de informes y de la interfaz en el móvil.

## Informes de error en el móvil {#mobile-report-save}
@kind correcao
Guardar o enviar un informe de error fallaba con "No se pudo guardar: no se pudo escribir ./bugReport/.../report.md": la
carpeta del informe no se creaba en el móvil. Ahora se crea y el informe lleva la fecha y la hora en el nombre, como en
el PC.

## Un informe cuando la app se cierra {#mobile-crash}
@kind novo
Si Tlender Mobile se cierra por un fallo, guarda un informe (el error, dónde en el código, las últimas acciones y el
log) y, al abrirlo de nuevo, muestra "Tlender falló la última vez" para enviarlo a los desarrolladores, como en el
PC. Antes el móvil no guardaba nada de un fallo.

## Zoom en las ventanas {#window-zoom}
@kind novo
Juntar o separar dos dedos sobre una ventana (Propiedades, Outliner, Línea de tiempo, Preferencias, la ventana del
informe...) reduce o agranda su texto y sus botones, del 50% al 250%. La vista 3D y los editores de nodos mantienen su
propio zoom.

## Ventanas dentro de la pantalla {#mobile-windows}
@kind correcao
Las ventanas hechas para la pantalla del PC (Reportar un error, Preferencias, opciones de exportar...) se abrían más
anchas que el móvil y quedaban cortadas a un lado. Ahora se ajustan a la pantalla.
