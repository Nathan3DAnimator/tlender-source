# Tlender Mobile 0.29
@date 2026-11-25
@summary Smart cutout with pins, no green screen needed, with PBR maps and a physical plane in front of the camera; tracking like RealScan's.

These are the release notes for Tlender Mobile 0.29, the same as Tlender 0.48 on the PC. On the phone the cutout and the PBR maps use Tlender's own path (SAM, ViTMatte, MoGe-2 and Marigold are PC only).

## Smart cutout with pins {#key}
@kind novo
Rotoscoping now separates a person or an object from the background, mainly without a green or blue screen. Click
circles (pins) on what stays and what goes; SAM 2.1 makes the mask and follows the object through the video, and
ViTMatte refines the edge, the hair and the thin parts. Each pin can be moved, deleted or switched to the other side,
and the mask updates right away. The models are downloaded once by Tlender itself (each one's license and checksum
checked); without them, Tlender's own path makes the cutout. The cutout is saved as 16-bit PNG or EXR.

| Synthetic test | Before | Now |
|---|---|---|
| Hair error (SAD) | 14.9 | 2.5 |
| Edge error (SAD) | 1.9 | 0.45 |

## Clean edges in video {#borda}
@kind melhoria
The edge color comes out without the background's color (in hair, the color error dropped from 0.015 to 0.002), with
despill and help from the green or blue screen when there is one. The cutout stays steady from one frame to the next.

## The cutout in the 3D scene {#plano}
@kind novo
**Cutout → plane on camera** puts the cutout as a physical plane in front of the tracked camera: the 3D lights and
shadows fall on it. Areas drawn and pinned to the scene (the floor, for example) stay visible too and follow the camera
move.

## PBR maps from the cutout {#pbr}
@kind novo
Albedo, Normal, Roughness and Metal come out of the cutout, plus a material ready for the 3D lights. The normal uses
MoGe-2; albedo and roughness use Marigold, converted on your machine the first time (its metallic map is optional).
Without the models, Tlender's own path makes the maps.

## Tracking like RealScan's {#tracking}
@kind melhoria
The camera solve now corrects rolling shutter and the full lens (with p1 and p2) and gives the same result every run.
On a Galaxy S23 take the focal length matches RealScan's within 0.08%. Tracking got about 100 times faster (a 4K
hallway: from 81 min to 50 s), and there is an optional dense mode with thousands of points.

## Tracking quality {#qualidade}
@kind novo
A graph shows each frame's error; you can exclude a range, exclude the points above an error and see the points colored
by error. A still camera (tripod) gets a warning: its focal length can't be measured.

## ARCore takes {#arcore}
@kind novo
Tlender Mobile records the take with ARCore (pose, lens, planes, depth and light) in RealScan's format and sends it to
the PC over Wi-Fi (local network only, with size limits on receiving). On the PC the take becomes the scene's camera,
floor, reference mesh and light.

## Fixes {#correcoes}
@kind correcao
A mask leaving the frame through its side drew the wrong edge. A .blend with an invalid hair strand closed Tlender on
opening.
