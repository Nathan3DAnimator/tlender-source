# Tlender Mobile 0.16
@date 2026-11-20
@summary Retarget to any character: the mocap's motion and face (from RGB MoCap's FBX or another clip) going to shape keys or bones, with profiles saved per rig, and the retarget right on real rigs.

These are the release notes of Tlender Mobile version 0.16: mocap motion on any character.

## Import RGB MoCap's FBX {#fbx-rgbmocap}
@kind novo
The FBX exported by RGB MoCap comes in with its skeleton recognized and the map ready, the T or A rest, the reference
frame and the right fps. The face animation (ARKit .txt or Live Link Face CSV) goes to shape keys through File > Import.

## Retarget to any character {#retarget}
@kind novo
**Retarget** opens by itself when a motion is imported, from the Animation menu and as an editor in the editors' menu.
Source and target side by side with the body parts on silhouettes (green, yellow, red), tap to fix, a preview equal to
the bake, "In place", a per-bone offset and baking to an action or a layer. The **face** links each of the 52
expressions to a shape key or a bone/control, with "test" and an automatic map. **Profiles** keep body, face and
options per rig and are applied by themselves to the next character with the same rig.

## Retarget right on real rigs {#retarget-rigs}
@kind correcao
The retarget math is now RGB MoCap's (1.4 cm from its result on a Mixamo character; 13 cm before). Rigs that did not work
now do: Auto-Rig Pro in FBX, rigs with a dress, game rigs, IK legs with a pole (the knee no longer jumps with the leg
straight) and rigs that stretch their limbs (switched to FK by themselves).

## Fixes {#fixes}
@kind correcao
- The Episode window no longer closes the app when the episode list opens.
- The updater asks for versions through Tlender's own cached server: GitHub's request limit no longer gets in the way.
