# Tlender 0.34
@date 2026-11-20
@summary Mocap rebuilt on RGB MoCap, inside Tlender: several videos and angles, people, contacts, face, 3D figure and root motion; and a new Retarget, as an editor, to take the mocap's body and face to any character (shape keys or bones), with profiles saved per rig.

These are the release notes of version 0.34: video mocap rebuilt on RGB MoCap and retargeting to any character.

## RGB MoCap inside Tlender {#mocap-engine}
@kind novo
RGB MoCap's code (MIT) ships in the package and uses the runtimes and models of your RGB MoCap installation, downloading
nothing again and leaving that installation untouched. In Preferences > AI > Mocap: the installation found by itself,
the model manager (download, and import the ones that need registration) and "Install engine". PC only, NVIDIA GPU.

## The new Mocap tab {#mocap-tab}
@kind novo
RGB MoCap's workflow: open one or **several videos** (each as "New person" or "Another angle of" another video, synced
by itself), turn the video if it is sideways or upside down, choose the model (ExMR, FlowHMR, GVHMR), find the people
and click Reconstruct 3D. The bar shows the step, the percentage and the time left. Contact correction removes foot and
hand sliding (contacts editable on the timeline); the face goes to shape keys; Export writes FBX or BVH. The result
enters the scene as RGB MoCap's armature with a **3D figure** of the person's body, and **Root motion** chooses whether
it travels through the world or stays in place (in the scene and in the Export).

## More accurate {#mocap-quality}
@kind melhoria
"Fit to the picture" re-places the body in every frame by the picture's points; with two angles, the cameras are fused.
Measured on a webcam + phone take against both cameras: the body's world error fell from 13.5 cm (RGB MoCap) to 9 cm
with the webcam and 7.1 cm with both angles fused. The video preview follows the scene in real time and draws the bones
over it.

## Import RGB MoCap's FBX {#fbx-rgbmocap}
@kind novo
The FBX exported by RGB MoCap comes in with its skeleton recognized and the map ready, the T or A rest, the reference
frame and the right fps; the face animation (ARKit .txt or Live Link Face CSV) goes to shape keys.

## Retarget to any character {#retarget}
@kind novo
**Retarget** is now an editor (in the editors' menu, Animation group, in an area or a floating window; also Window >
Retarget... and the button on the Mocap tab). Source and target side by side with the body parts on silhouettes (green,
yellow, red), click to fix, a preview equal to the bake, "In place", a per-bone offset and baking to an action or a
layer. The **face** links each of the 52 expressions to a shape key or a bone/control, with "test" and an automatic
map. **Profiles** keep body, face and options per rig and are applied by themselves to the next character with the same
rig.

## Retarget right on real rigs {#retarget-rigs}
@kind correcao
The retarget math is now RGB MoCap's (1.4 cm from its result on a Mixamo character; 13 cm before). Rigs that did not work
now do: Auto-Rig Pro in FBX, rigs with a dress, game rigs, rigs that copy another rig, IK legs with a pole (the knee no
longer jumps with the leg straight) and rigs that stretch their limbs (switched to FK by themselves).

## Fixes {#fixes}
@kind correcao
- The Episode window no longer closes the program when the episode list opens.
- The updater asks for versions through Tlender's own cached server: GitHub's request limit no longer gets in the way.
- The old six-step tab and the "Body by FlowHMR (external)" bridge left the PC (they stay in Tlender Mobile).
