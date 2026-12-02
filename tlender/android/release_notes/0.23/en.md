# Tlender Mobile 0.23
@date 2026-11-22
@summary Much faster with characters full of modifiers and with scenes of thousands of objects: a character with six modifiers over its skeleton plays back 15 times faster, a scene of 10,000 objects 10 times; the Outliner and the viewport no longer slow down with many objects.

These are the notes for Tlender Mobile 0.23: performance in animation, modifiers and the viewport (the numbers were measured on a PC).

## Modifiers over the skeleton {#mods-esqueleto}
@kind desempenho
On a character with Mirror, Armature, Delta Mush, Subdivision, Solidify and Displace (240 thousand vertices at the end) an
animation frame went from 134 ms to 9 ms on average: playback went from 7 to over 100 frames per second in the viewport.
Displace, Delta Mush, Lattice, Shrinkwrap, Surface Deform and the other deformers now only move the previous frame's vertices,
without copying the whole mesh; so does the Solidify after them; the stages in the middle of the stack no longer recompute shading
nobody sees; and the subdivided clothes are no longer stuck on a single processor core. The result is the same as before.

## Scenes with many separate objects {#muitos-objetos}
@kind desempenho
With 10,000 objects the scene played at 4 frames per second and now plays at 37; idle, the evaluation went from 69 ms to 5 ms.
Several parts of the program searched, for each object, through every modifier or link in the scene (physics, deformations,
sending the meshes to the graphics card): now each object finds its own directly.

## The viewport draws only what shows {#recorte-vista}
@kind desempenho
Objects outside the view's frame are no longer drawn (before, everything was drawn and discarded by the graphics card).
Characters deformed on the graphics card and the shadows stay complete.

## The Outliner with thousands of objects {#outliner}
@kind desempenho
The Outliner took 60 ms a frame in a scene of 10,000 objects and now takes under 1 ms: rows outside the visible area only keep
their space, and the Scene Collection's list is built in one go.

## Spline Wrap with the right shading {#spline-wrap}
@kind correcao
After bending the mesh along the curve, Spline Wrap kept the straight mesh's shading; now it follows the new shape.
