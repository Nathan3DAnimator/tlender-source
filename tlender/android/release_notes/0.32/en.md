# Tlender Mobile 0.32
@date 2026-12-01
@summary Grease Pencil for 2D drawing and animation with a finger or a pen, node groups and Pointiness, and fixes.

These are the notes for Tlender Mobile 0.32, with what changed since 0.31.

## Heads up: new file format {#formato}
@kind melhoria
> .tlend files saved in this version use format 108. Earlier versions of Tlender and Tlender Mobile can't open them:
they say the file is from a newer version. This matters most for scenes with Grease Pencil or node groups, which
earlier versions don't have. Old files still open normally in this version. If you open the same files in an earlier
version (on the PC or another device), keep a copy before saving.

## Grease Pencil: 2D drawing and animation {#grease-pencil}
@kind novo
With **Add > Grease Pencil > Blank**, in the **2D Animation tab** (next to Animation: **Create 2D Project** sets up a
front camera, white background, layers and materials in the current scene) or with **2D Animation** on the splash
screen, you can draw right in the scene.
- **Draw Mode** with a finger or a pen (the pen's pressure is read), stabilizer and smoothing, and an eraser by point,
  by stroke or by box.
- The touch bar has the Grease Pencil tools: draw, erase, fill, shapes, box and interpolate. Two fingers still orbit
  the view without drawing.
- **Layers** with opacity, hide and lock, and **onion skin** to see the neighboring frames.
- **Keyframes** in the Timeline and the Dope Sheet: duplicate, copy and paste.
- **Fill bucket**, with the gap closure option.
- **Shapes**: rectangle, circle, line, polyline, arc and curve.
- Stroke **Edit Mode**: select, move, rotate and scale, delete, duplicate and change the material.
- **Interpolate** between two keys or as a sequence.
- The drawing shows in the render, over the scene.

## Node groups and Pointiness {#nos}
@kind novo
- Files with shader **node groups** (created by the AI in Tlender for PC) also open on the phone. There is no visual
  editor for them yet.
- The **Geometry** node has the **Pointiness** output (as in Cycles), handy for wear on edges.
- This version's new AI tools (MCP) were made and tested in Tlender for PC.

## Fixes {#correcoes}
@kind correcao
- The app could close by itself while rebuilding the **Rendered** view.
- **Safer undo**: a step that doesn't fit in memory is dropped with a warning instead of closing the app. The undo
  memory limit now counts everything it keeps.
- The crash report now says how much video memory and undo memory were in use.
- Discarding the packed copies no longer deletes the images that only exist inside the .tlend.
- The manual now shows **bold** text instead of the asterisks.
- **Privacy**: the app no longer carries folder paths from the computer that built it.

## Not ready yet {#pendente}
@kind melhoria
- The **AO**, **Bevel** and **Wireframe** nodes have no effect on the render yet.
- Node groups have no visual editor yet.
- Grease Pencil hasn't been tested with a pen on a real device yet; let us know if something doesn't respond.
