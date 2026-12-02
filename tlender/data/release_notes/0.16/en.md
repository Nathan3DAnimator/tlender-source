# Tlender 0.16
@date 2026-11-03
@summary The reports of Nov 2: crashes fixed, mesh picking by the rig's controls, a face board for any rig, crowds that avoid animated objects and Blender links.

These are the release notes of version 0.16, made from the reports and suggestions you sent on Nov 2. Thanks to
everyone who sent them!

## Mesh picking by the rig's controls {#mesh-pick-controls}
@kind melhoria
The report "Mesh picking button": clicking the mesh selected the bone attached to it, not the control that moves it.
- Without a control chosen by the rigger, Tlender finds it in the rig itself: the active IK leads to the IK control, the
  IK/FK switch picks the chain in use, constraints and parents lead from the deform bone to the control, and hidden
  helper bones go up to the shown control (never to the root).
- Changing the IK/FK switch changes what the click selects. In Properties > Armature > Mesh Picking, each bone shows
  "Automatic (current control)".
- Tested on an Auto-Rig Pro rig: arm, hand, head, fingers, spine and foot lead to the right controls.

## A face board for any rig {#face-board}
@kind novo
The report "Facial rig problems": the Face Controls editor only worked with rigs generated in Tlender.
- With any active armature, Detect from Rig puts the shown controls under the head on the board, where they are on the
  face seen from the front; Add Selected puts the bones selected in Pose Mode.
- Edit: click selects (Shift adds), drag moves and Remove takes items off the board. The board is saved in the file.

## Crowds and animated objects {#crowd-moving}
@kind melhoria
The report "Crowd doesn't react to animations": agents walked through objects moving in the set.
- Animated meshes (with an action, or children of something animated) become moving obstacles: agents predict their
  way, go round, slow down or wait at the edge until the object has passed, then go on.
- It works even without the Avoid and Walls nodes; the object no longer stays stuck as a still wall where it started.

## Blender links {#blend-links}
@kind novo
The report and the suggestion about scenes built with linked assets: the house came without its furniture.
- Collections linked from other .blend files now come from their libraries and show at each instance.
- When a library moved, Tlender looks for it by name in the file's folder and the one above. On import, the new
  Libraries Folder (like Blender's Find Missing Files) tells where else to look, subfolders too.
- What is not found is named in the import report.

## Assign a material to parts of an object {#material-assign}
@kind novo
The report "No button to assign a material": in Edit Mode, under the material slots, Assign (the selected faces use the
active slot), Select and Deselect (the slot's faces), as in Blender.

## Fixes {#fixes}
@kind correcao
- The program closed when showing the Modifiers tab of an object with a collapsed modifier (and collapsed constraints
  too).
- The program could close on exit after using node previews in the Shader Editor (heap corruption).
- Every user's crash reports now go to the developers without asking (only the text and the minidump, never the scene);
  it can be turned off in Preferences.
- The Character Picker no longer draws the rig over its buttons and the Pose Library.
