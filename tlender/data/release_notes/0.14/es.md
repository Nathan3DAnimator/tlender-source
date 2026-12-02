# Tlender 0.14
@date 2026-10-30
@summary Los menús de la Vista 3D en su cabecera, como en Blender: Vista, Seleccionar, Añadir, Objeto y los de cada modo.

Estas son las notas de la versión 0.14: los menús de la vista 3D salieron de la barra superior y pasaron a la cabecera
de la vista, junto al selector de modo, y cambian según el modo.

## Menús en la cabecera de la Vista 3D {#viewport-menus}
@kind novo
Como en Blender, cada Vista 3D tiene sus menús justo después del selector de modo. Haga clic para abrir uno; con uno
abierto, pasar el ratón sobre otro cambia de menú, y hacer clic en el abierto lo cierra.
- Modo Objeto: Vista, Seleccionar, Añadir, Objeto.
- Modo Edición de una malla: los botones de vértice, arista y cara, después Vista, Seleccionar, Añadir, Malla, Vértice,
  Arista, Cara y UV.
- Armature: Armature en el Modo Edición y Pose en el Modo Pose. Curva: Curva, Puntos de control y Segmentos.
- Modo Sculpt: Sculpt, Máscara y Face sets. Pintura de textura: Texturizado.
- En una vista estrecha (una ventana flotante, por ejemplo) los menús se juntan en un botón ≡, cada uno como submenú.
- La barra superior queda como la de Blender: Archivo, Editar, Ventana, Render y Ayuda.
- F3 encuentra los elementos de estos menús, y pueden ir a los Favoritos rápidos (Q).
![El menú Objeto en la cabecera de la vista](menu_objeto.png)
![Modo Edición: Vista, Seleccionar, Añadir, Malla, Vértice, Arista, Cara y UV](menu_edicao.png)

## Menú Seleccionar {#select-menu}
@kind melhoria
- Modo Objeto: Seleccionar todo por tipo, Seleccionar cámara activa y Seleccionar agrupados (hijos, hijos inmediatos,
  padre, tipo, colección), como en Blender.
- Modo Edición: Aumentar y Reducir selección, Seleccionar vinculados, Seleccionar similares, Seleccionar loops, aristas
  vivas, caras planas vinculadas y Deseleccionar alternados, en un solo lugar.
- Pose y Edición de armature: Seleccionar espejo.

## Menús Vista, Objeto y Arista más completos {#more-items}
@kind melhoria
- Vista: Barra de herramientas (T), Panel lateral (N), Cámaras, Punto de vista, Navegación (orbitar, primera persona) y
  Área.
- Objeto: Transformar, Duplicar objetos, Asset, Colección (mover, vincular, nueva) y Animación, además de lo que ya tenía.
- Arista: Biselar aristas y Loop Cut y deslizar.
