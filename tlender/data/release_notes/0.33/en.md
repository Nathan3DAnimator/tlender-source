# Tlender 0.33
@date 2026-11-20
@summary Mocap rebuilt on RGB MoCap: its code lives inside Tlender and the Mocap tab is its workflow (ExMR, FlowHMR, GVHMR, several people, contacts, face, export), with the body fitted to the picture. Also: importing RGB MoCap's FBX and a Retarget window to pass the motion to any character.

These are the release notes of version 0.33: video mocap rebuilt on top of RGB MoCap and retargeting to any character.

## RGB MoCap inside Tlender {#mocap-engine}
@kind novo
RGB MoCap's code (MIT) ships in Tlender's package. It uses the runtimes and models of your RGB MoCap installation,
downloading nothing again and leaving that installation untouched: Tlender sets up an engine folder next to it. In
Preferences > AI > Mocap the installation is found by itself; there you have the status, the model manager (download,
import the ones that need registration) and "Install engine" for those without RGB MoCap yet. PC only, NVIDIA GPU.

## The new Mocap tab {#mocap-tab}
@kind novo
RGB MoCap's own workflow: open a video, choose the range and the model (ExMR, FlowHMR or GVHMR, with their options),
find the people (one or several, ticking who goes in) and click Reconstruct 3D. Contact correction removes foot and hand
sliding; the contacts show on the timeline and can be edited before "Apply Correction". The face can be tracked and goes
to a mesh's shape keys. The result enters the scene as the same armature as RGB MoCap's FBX (one per person), and Export
writes FBX or BVH as it does.

## Body fitted to the picture {#mocap-fit}
@kind melhoria
"Fit to the picture" (on) re-places the body in every frame by the body's points in the picture, keeping the model's
pose. Measured on a webcam video against a two-camera capture: the body's world error fell from 13.5 cm (RGB MoCap's
result) to 9 cm. The camera preview draws the bones over the video, and "Camera in the scene" makes the video's camera
with the video as its background.

## Import RGB MoCap's FBX {#fbx-rgbmocap}
@kind novo
The FBX exported by RGB MoCap comes in with its skeleton recognized and the character map ready, the T or A rest, the
reference frame and the right fps. The face animation (ARKit .txt or Live Link Face CSV) goes to shape keys through
File > Import.

## Retarget window {#retarget-window}
@kind novo
File > Import of a mocap FBX or BVH opens the Retarget window by itself: source and target side by side, each body part
on a silhouette (green mapped, yellow doubtful, red missing), click to fix, a live preview equal to the bake, "In place",
a per-bone offset and baking to a new action or layer, from one action or several. The retarget math is now RGB MoCap's:
on the same Mixamo character it lands 1.4 cm from its result (13 cm before).

## Removed {#mocap-old}
@kind melhoria
The old six-step tab and the "Body by FlowHMR (external)" bridge left the PC (the old tab stays in Tlender Mobile).
