# Tlender 0.14
@date 2026-10-30
@summary The 3D Viewport menus in its header, as in Blender: View, Select, Add, Object and those of each mode.

These are the release notes of version 0.14: the 3D view's menus left the top bar for the view's header, next to the
mode selector, and they change with the mode.

## Menus in the 3D Viewport header {#viewport-menus}
@kind novo
As in Blender, each 3D Viewport has its menus right after the mode selector. Click to open one; with one open, moving the
mouse over another switches to it, and clicking the open one closes it.
- Object Mode: View, Select, Add, Object.
- A mesh's Edit Mode: the vertex, edge and face buttons, then View, Select, Add, Mesh, Vertex, Edge, Face and UV.
- Armature: Armature in Edit Mode and Pose in Pose Mode. Curve: Curve, Control Points and Segments.
- Sculpt Mode: Sculpt, Mask and Face Sets. Texture Paint: Texturing.
- In a narrow view (a floating window, for instance) the menus gather into one ≡ button, each one a submenu.
- The top bar is like Blender's: File, Edit, Window, Render and Help.
- F3 finds the items of these menus, and they can go to Quick Favorites (Q).
![The Object menu in the view's header](menu_objeto.png)
![Edit Mode: View, Select, Add, Mesh, Vertex, Edge, Face and UV](menu_edicao.png)

## Select menu {#select-menu}
@kind melhoria
- Object Mode: Select All by Type, Select Active Camera and Select Grouped (children, immediate children, parent, type,
  collection), as in Blender.
- Edit Mode: Select More and Less, Select Linked, Select Similar, Select Loops, sharp edges, linked flat faces and
  Checker Deselect, in one place.
- Pose and armature Edit Mode: Select Mirror.

## Fuller View, Object and Edge menus {#more-items}
@kind melhoria
- View: Toolbar (T), Sidebar (N), Cameras, Viewpoint, Navigation (orbit, walk) and Area.
- Object: Transform, Duplicate Objects, Asset, Collection (move, link, new) and Animation, besides what it had.
- Edge: Bevel Edges and Loop Cut and Slide.
