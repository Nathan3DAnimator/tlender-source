# Tlender 0.15
@date 2026-10-31
@summary Vertex Paint, vertex colors from Blender files and the Mask, Surface Deform and Mesh Deform modifiers.

These are the release notes of version 0.15: Vertex Paint mode, color attributes (imported from Blender, painted, read
by the materials and carried by the modifiers) and three new modifiers that Blender files use.

## Vertex Paint mode {#vertex-paint}
@kind novo
As in Blender: with a mesh active, Ctrl+Tab opens the mode pie with Vertex Paint (also in the header's mode selector).
The brush paints the active color attribute; without one, the mode makes "Color", white.
- Draw, Blur, Average and Smear tools; Draw blends with Mix, Add, Subtract, Multiply, Lighten, Darken, Erase Alpha and
  Add Alpha.
- Primary and secondary color (swap with <>), F changes the radius, Shift+F the strength, S or Ctrl+right-click samples
  the color from the surface, Shift+K fills the whole mesh.
- Front Faces Only, Face Mask (only the faces selected in Edit Mode) and Accumulate.
- In Solid the mesh shows the colors you paint; each stroke is one undo step.
![Painting the shirt in Vertex Paint mode](vertex_paint.png)

## Color attributes {#color-attributes}
@kind novo
- Properties > Mesh Data > Color Attributes: the mesh's list; click to make one active, double-click renames, + adds and
  the bin removes.
- The Color Attribute node (empty: the active one) and the Attribute node read the colors in the render, the Rendered
  view and now also in Material Preview.
- The modifiers carry the colors along: Mirror, Subdivision, Solidify, Array, Bevel, Boolean, Weld and the others.

## Blender models with vertex colors {#blend-colors}
@kind correcao
The report "Problema com esse modelo": the imported character came in gray because its materials take their color from
vertex colors (painted in Blender's Vertex Paint), which the importer did not read. Now color attributes come in on
import (byte colors converted as Blender does, the default attribute first) and the character matches Cycles.
- Objects hidden from the render in Blender (the rig's box, cutters) stay out of the render, and those displayed as Wire
  or Bounds come in that way.
![The report's model rendered in Tlender](policial.png)

## Mask, Surface Deform and Mesh Deform modifiers {#new-modifiers}
@kind novo
The suggestions for the missing modifiers, also in .blend import and export.
- Mask: shows only the vertices of a vertex group (or of the groups of an armature's selected bones), with threshold and
  invert.
- Surface Deform: the mesh follows another object's surface (clothes on a body). Bind keeps each vertex's place on the
  target's nearest faces at rest; Falloff, Strength and vertex group. On clothes over a rigged body, the result matches
  Blender's.
- Mesh Deform: a closed cage deforms the mesh inside it (mean value coordinates; Blender's are harmonic and come out very
  close).
