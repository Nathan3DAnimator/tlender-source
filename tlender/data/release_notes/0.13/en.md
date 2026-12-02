# Tlender 0.13
@date 2026-10-30
@summary GPU kernels up to 6× faster to compile, opening a file and pressing F12 in seconds, a video editor like Blender's and Recalculate Normals Inside.

These are the release notes of version 0.13: the GPU kernels' compilation redone for those who just want to open and
render, the video editor and suggestion 15 sent from the program.

## Much faster GPU kernels {#kernels}
@kind desempenho
The graphics driver compiled the whole kernel, including the parts the scene doesn't use, and the kernel of a scene
with nodes took tens of seconds (minutes for the biggest variants). Tlender now cuts those parts before handing the
kernel to the driver, and the node interpreter is no longer copied in three places when the scene doesn't need it.
- When a file is opened, that scene's kernel starts compiling at once; when you press F12 it is ready or nearly so.
- The warm-up when the program opens compiles only the kernels without nodes (seconds), and pauses while the kernel you
  are waiting for compiles.
- The kernels of the scenes you use are remembered: after an update they are rebuilt right when the program opens.

| Compiling a kernel cold (RTX 3060) | Before | Now |
|---|---|---|
| Material with Principled, image, Mapping and Math | 26.4 s | 5.8 s |
| A Principled only | 12.8 s | 3.8 s |
| Scene without nodes | 2.8 s | 1.6 s |
| Kernel with every node | 737 s | 118 s |

| Opening a .blend and pressing F12 | Before | Now |
|---|---|---|
| First sample, first time (cold kernels) | 31.5 s | 20 s |
| First sample, second time | — | 1.9 s |

## Video editor {#video-editing}
@kind novo
The Sequencer now edits video like Blender's Video Sequencer: movies (with their sound), images, image sequences,
colors, texts, adjustment layers, transitions (Cross, Gamma Cross, Wipe) and effects (Add, Subtract, Multiply, Alpha
Over, Alpha Under, Color Mix, Glow, Gaussian Blur, Speed Control, Multicam Selector).
- Each strip has Blender's 26 blend modes, opacity with keyframes and fades, position, scale, rotation, origin, mirror,
  crop, saturation and multiply.
- The Video Editing tab shows the Sequencer Preview with the edit's frame.
- With picture strips and Post Processing > Sequencer on, F12 shows the edit's frame and Ctrl+F12 writes the movie with
  its sound.
- Blender's VSE projects are imported from .blend, and the result matches Blender 5.3's render (over 50 cases compared pixel
  by pixel).

## Recalculate Normals Inside and the Normals menu {#normals}
@kind melhoria
Mesh > Normals is right in the Mesh menu (it was hidden under Hard surface) and opens with Alt+N, as in Blender: Flip,
Recalculate Outside (Shift+N) and Recalculate Inside (Shift+Ctrl+N, new).
