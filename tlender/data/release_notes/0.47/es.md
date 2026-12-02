# Tlender 0.47
@date 2026-11-24
@summary El código de Tlender ahora es abierto (GPL v3) y el editor de episodios empieza sin carpeta elegida.

Estas son las notas de la versión 0.47.

## Código abierto {#codigo-aberto}
@kind novo
El código de Tlender ahora es público, en github.com/Nathan3DAnimator/tlender-source, bajo la licencia GPL-3.0-or-later
(la misma familia que Blender), con un permiso adicional para NVIDIA DLSS, DirectML y ARCore. Cualquiera puede leer,
compilar y estudiar el programa. El SDK de DLSS no puede ir incluido (la licencia de NVIDIA no lo permite), así que un
script descarga sus archivos directamente del repositorio de NVIDIA al compilar. Una copia compilada del código público
no envía informes ni datos de uso; las actualizaciones siguen llegando solo de las releases oficiales, firmadas por el
autor.

## Editor de episodios sin carpeta elegida {#episodios}
@kind correcao
El editor de episodios se abría apuntando a una carpeta que solo existía en el ordenador del autor, y mostraba "no se
encontró la carpeta de la serie". Ahora empieza sin carpeta: elige la carpeta de la serie una vez y queda recordada en la
configuración del programa.

