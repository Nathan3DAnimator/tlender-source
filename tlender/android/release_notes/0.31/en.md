# Tlender Mobile 0.31
@date 2026-11-27
@summary Simpler rotoscoping, fewer stumbling blocks for beginners, a tutorial with examples and file exchange fixes.

These are the notes for Tlender Mobile 0.31, with what changed since 0.29.

## Guided Clip tab {#recortar}
@kind melhoria
Rotoscoping has a new **Clip** tab with five steps checked off as you go: open the video, mark with pins, propagate,
choose the quality and use the result. Opening the video takes you straight to the pins, and **Object** or
**Background** on the bar say whether a touch marks what stays or what goes. The box no longer deletes the pins.
Quality is now just **Fast**, **Good** or **Maximum**, and **Plane on camera** is in the editor itself. On the phone the
cut uses Tlender's own method (no SAM 2 and no ViTMatte).

## Propagate and export without freezing {#exportar}
@kind melhoria
Propagating and exporting the cut no longer stop the interface and can be cancelled. Exporting has a 16-bit RGBA PNG
option, follows the video's range and warns if some frames are not cut yet.

## Fewer stumbling blocks for beginners {#facilidade}
@kind melhoria
- The render screen says how many frames will be written and where. Android does not record MP4: Tlender now says so
  and offers a **Use AVI** button.
- After recording a movie, **Save a Copy...** in the render window takes the file out of the app's internal folder.
- When automatic weights fail, the message says why.
- When setting the parent with the selection order swapped, the deform options show up disabled, with the right order
  written out.
- The timeline menu now has **Extrapolation**, to repeat an animation cycle.

## Getting started, manual pictures and example projects {#aprender}
@kind novo
The manual has a new **Getting Started** tutorial, screenshots (taken in Tlender for PC) and links between pages. The
start screen has a **Learn** area, with the tutorial and two example projects (a mug and a bouncing ball), which open
without a name so you save your own copy.

## AI (MCP) {#automacao}
@kind melhoria
Through MCP you can now leave Edit Mode, several key actions in the same call go into a queue, and there are commands to
add bones, parent with weights, pose, change materials and adjust the render.

## Exchange with other programs {#pipeline}
@kind correcao
- Alembic: exporting no longer loses the shape key animation of a mesh without an armature.
- glTF: importing no longer drops the shape key animation of a mesh with an armature.
- Materials with a factor multiplying the texture keep the texture when exported to other formats; the factor itself
  does not go along.

## Fixes {#correcoes}
@kind correcao
The fine rotoscoping cut could hang midway through the video with no way to cancel. The click that closes the start
screen no longer becomes a pin. The key interpolation reported by MCP had its names swapped. Rotoscoping translations
fixed.
