# Tlender 0.51
@date 2026-12-01
@summary Grease Pencil for 2D drawing and animation, many more AI tools through MCP, node groups and Pointiness, and freeze fixes.

These are the notes for version 0.51, with what changed since 0.50.

## Heads up: new file format {#formato}
@kind melhoria
> .tlend files saved in this version use format 108. Earlier versions of Tlender (such as 0.50 and 0.48) can't open
them: they say the file is from a newer version. This matters most for scenes with Grease Pencil or node groups, which
earlier versions don't have. Old files still open normally in this version. If you still use an earlier version on
another computer, keep a copy before saving.

## Grease Pencil: 2D drawing and animation {#grease-pencil}
@kind novo
With **Add > Grease Pencil > Blank**, in the **2D Animation tab** (next to Animation: **Create 2D Project** sets up a
front camera, white background, layers and materials in the current scene, like Blender's 2D Animation) or with **2D
Animation** on the splash screen, you can draw right in the scene.
- **Draw Mode** with a pressure-sensitive pencil, stabilizer and smoothing, and an eraser by point, by stroke or by
  box (**B**). The pen's eraser tip erases.
- **Layers** with opacity, hide and lock, and **onion skin** to see the neighboring frames.
- **Keyframes** in the Timeline and the Dope Sheet: duplicate (Shift+D), copy and paste.
- **Fill bucket**, with the gap closure option.
- **Shapes**: rectangle, circle, line, polyline, arc and curve.
- Stroke **Edit Mode**: select, move, rotate and scale (G, R, S), delete, duplicate and change the material.
- **Interpolate** between two keys (Ctrl+E) or as a sequence (Ctrl+Shift+E).
- The drawing shows in the render (**F12** and `--render`), over the scene, in every engine.
- On the phone and on touch, the touch bar has the Grease Pencil tools: draw, erase, fill, shapes, box and
  interpolate.

## More tools for AI (MCP) {#mcp}
@kind novo
An AI connected through MCP (Preferences > AI) can now do much more on its own:
- **Modeling**: create meshes from vertices and faces, select and run mesh operations (extrude, inset, bevel, loop
  cut, subdivide, merge by distance, bisect, triangulate and more), unwrap UVs, duplicate, join and separate objects,
  sculpt by points, paint textures, apply decals, and measure and probe surfaces.
- **Rigging and animation**: create bones, bind the mesh with automatic weights, adjust weights, pose, create and edit
  keys, shape keys, constraints (IK included), drivers and custom properties.
- **Shading**: read and write node values, edit the World and the sky, create images inside the file and bake maps.
- **Render**: the AI can render from the scene camera or another angle, at a chosen frame, in a region and with its own
  resolution and denoise, to check its own work.
- **Weighted Normal** through the AI, for correct normals on beveled objects.

## Node groups and Pointiness {#nos}
@kind novo
- Shader **node groups**: one group can be used in several materials and in the World, and it is saved in the file.
  For now they are created and edited by the AI (MCP); there is no visual editor for them yet.
- The **Geometry** node has the **Pointiness** output (as in Cycles), handy for wear on edges, in every render engine
  and in Material Preview.

## Fixes {#correcoes}
@kind correcao
- Tlender could close by itself while rebuilding the **Rendered** view (the 0.50 Beta crash).
- **Safer undo**: a step that doesn't fit in memory is dropped with a warning instead of crashing the program. The undo
  memory limit now counts everything it keeps, and the automatic default is a quarter of the computer's memory.
- When the screen stays frozen for a long time, Tlender writes a freeze log only on your computer (it is never sent),
  to help find the cause.
- **Ray Tracing**: importing and deleting the same model over and over no longer rebuilds the whole scene, with far
  fewer stalls.
- Discarding the packed copies no longer deletes the images that only exist inside the .tlend.
- The manual now shows **bold** text instead of the asterisks.
- **Privacy**: the package no longer carries the symbols file (.pdb) or folder paths from the computer that built it.
- **Mocap**: Tlender looks for the RGB MoCap installation on every drive. If it can't find it by itself, the first
  time it may ask for the folder in Preferences > AI.

## Not ready yet {#pendente}
@kind melhoria
- The **AO**, **Bevel** and **Wireframe** nodes have no effect on the render yet.
- Node groups have no visual editor yet.
- Grease Pencil hasn't been tested with a pen on every device yet.
