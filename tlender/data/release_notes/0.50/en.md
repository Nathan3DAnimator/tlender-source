# Tlender 0.50
@date 2026-11-27
@summary Simpler, faster rotoscoping, fewer stumbling blocks for beginners, extensions, a tutorial with examples and file exchange fixes.

These are the notes for version 0.50, with what changed since 0.48.

## Guided Clip tab {#recortar}
@kind melhoria
Rotoscoping has a new **Clip** tab with five steps checked off as you go: open the video, mark with pins, propagate,
choose the quality and use the result. Opening the video takes you straight to the pins. Click what stays and
right-click what goes. The box no longer deletes the pins. Quality is now just **Fast**, **Good** or **Maximum**, and
**Plane on camera** is in the editor itself.

## Faster rotoscoping {#rapida}
@kind desempenho
With SAM 2 installed, clicking a pin responds in about 0.1 s once the frame has been prepared. Cutting the video no
longer stops the interface: first a preview that already shows the result and then, in Good and Maximum, the fine edge.
There is **Cancel** (or Esc) in the panel, and repropagating stops by itself when the result no longer changes.

## Export cut {#exportar}
@kind melhoria
Exporting (with a 16-bit RGBA PNG option) no longer freezes the screen, and has progress and Cancel. The range follows
the video, a warning shows if some frames are not cut yet and, at the end, the panel says where it saved, with an
**Open Folder** button.

## Fewer stumbling blocks for beginners {#facilidade}
@kind melhoria
- The Render tab says how many frames will be written and where, with a **Record an MP4 Movie** button. From the menu,
  rendering the animation now asks for confirmation with that summary; Ctrl+F12 still starts right away.
- When it ends, the render window shows what was written and has **Open Folder**.
- When automatic weights fail, the message says why (for example, no bone has Deform).
- On Ctrl+P with the selection order swapped, the deform options show up disabled, with the right order written out.
- The timeline menu now has **Extrapolation**, to repeat an animation cycle.

## Scripts, command line and AI (MCP) {#automacao}
@kind melhoria
- `tlender.exe --python script.py [scene.tlend]` runs a Python script without opening the window. `--help` now lists
  `--python` and `--video`.
- By script or MCP you can add and delete bones, parent with weights, weight vertices, pose bones, change the color,
  metallic and roughness of materials, adjust the render, turn on smooth shading and repeat curves in a cycle.
- Through MCP you can now leave Edit Mode; several key actions in the same call go into a queue instead of being lost.

## Extensions and script examples {#extensoes}
@kind novo
In **Preferences > Extensions** you can install Python extensions from a .zip or a folder. Installing runs nothing: the
extension arrives turned off and only runs after you turn it on and accept the warning. **An extension that is on is
not sandboxed: it has the same access to your computer as you do.** Only turn on what comes from someone you trust;
Tlender does not check the code.

The Text editor has a new **Examples** button, with ready-made scripts that open as copies, and panels made by scripts
gained sliders, number and text fields, checkboxes and choice lists. Scripts use the Python installed on the computer.

## Getting started, manual pictures and example projects {#aprender}
@kind novo
The manual has a new **Getting Started** tutorial (modeling, material, rig, animation and video), screenshots of the
program and links between pages. The start screen has a **Learn** area, with the tutorial and two example projects (a
mug and a bouncing ball). They open without a name, so you save your own copy.

## Exchange with other programs {#pipeline}
@kind correcao
- Alembic: exporting no longer loses the shape key animation of a mesh without an armature.
- glTF: importing no longer drops the shape key animation of a mesh with an armature.
- Materials with a factor multiplying the texture (common in glTF) keep the texture when exported to other formats;
  the factor itself does not go along.

## Fixes {#correcoes}
@kind correcao
The fine rotoscoping cut could hang midway through the video with no way to cancel. The click that closes the start
screen no longer becomes a pin. The key interpolation reported by MCP had its names swapped. Also fixed: a Vulkan usage
error in DLSS, another one when the command line exits, and rotoscoping translations.
