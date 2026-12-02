# Tlender Mobile 0.27
@date 2026-11-22
@summary Temporal denoise in animation renders, on/off drivers matching Blender, fur color in the viewport, a sharp Real-Time view without DLSS and bones with Visible and Selectable.

These are the notes of Tlender Mobile 0.27, the same as Tlender 0.45 for PC.

## Temporal denoise in animation renders {#tdenoise}
@kind novo
In animation renders (Ctrl+F12) each frame was cleaned by the denoiser on its own, and the noise left blinked from frame to
frame. With the new option Render > Temporal Denoise in Animations (on by default), each frame continues the denoise of the
one before, carried by the motion of objects, characters and the camera. In Real-Time the engine's histories go on from
frame to frame; in Ray Tracing and Render X the denoiser's image (Open Image Denoise or DLSS) is stabilized through the
Vector pass. What really changes (a shadow that moved, a light turned on) is not held back, and a camera cut starts over.
In the tests the blinking on still pixels dropped to less than half, without trails on what moves. On the phone it applies to Real-Time (Open Image Denoise is not available on Android).

## On/off drivers matching Blender {#drivers}
@kind correcao
Rigs with bones that work as switches (moving the bone to its limit turns eyes, props or IK/FK on and off) did not change
at the limit on some characters. A driver writing an on/off property now only turns it on near 1 and integers are
truncated, as in Blender; the driver's curve takes a key's value only very close to it; the constraints' "enabled" switch,
drivers on node group inputs (the iris glow) and bone collection visibility are now imported. Checked on NovaBandit's
FNAF 2 rigs against Blender 5.3.

## Fur with the material's color in the viewport {#fur}
@kind melhoria
Fur with its own material only showed its color in the render: the viewport drew it gray when the color came from a
texture. Each strand now takes the material's color at its root, with the texture through the surface's UV, in Material
Preview and in Solid > Texture; Solid > Material shows the material's color, as on meshes.

## A sharp Real-Time view without DLSS {#nitido}
@kind melhoria
Without DLSS the Real-Time engine's Automatic resolution dropped to half on heavy scenes and the view stayed blurred (the
TSR does not bring back the detail of a smaller image). With the view still, the resolution goes back to full; moving, it
drops again to keep the view smooth.

## Bones with Visible and Selectable {#ossos}
@kind novo
The bone panel has Visible and Selectable, and the Outliner shows the eye and the arrow on each bone (Shift on the eye: the
bones below too). An unselectable bone stays in sight, but clicks, boxes and Select All pass it by. Both go to and come
from .blend files, as in Blender.
