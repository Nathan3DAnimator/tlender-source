# Tlender 0.12
@date 2026-10-29
@summary Auto Rig Pro rigs matching Blender, the armature selected by its bone shapes, Properties back in the editor list and GPU kernels compiling on more threads.

These are the release notes of version 0.12, with the fixes for the reports and suggestions sent from the program.

## Auto Rig Pro rigs matching Blender {#arp}
@kind correcao
The legs and arms of Auto Rig Pro rigs bent the wrong way as soon as you moved the controls. Auto Rig Pro turns the IK
pole with a driver, and that driver wasn't imported. It is now, and the rigs tested match Blender in any pose.

| Rig (Auto Rig Pro) | Before | Now |
|---|---|---|
| Woman-3: largest difference in a pose | 36 cm | 0.4 mm |
| Tiger: largest difference in a pose | 37 cm | 0.36 mm |

## Selecting the armature by its bone shapes {#armature-pick}
@kind melhoria
In Object Mode, clicking any bone shape selects the armature: custom shapes, controls and the bone's body. Before, you
had to click right on the bone's line, and the click almost always picked the mesh. A bone inside the body still stays
behind the mesh, as in Blender.

## Properties back in the editor list {#editor-menu}
@kind correcao
The editor type menu opened from an area on the right was cut off, and the column with the Outliner and Properties
ended off screen. The menu now always fits in the window, and the editors are split into smaller groups: General, Data,
Nodes, Animation, Video, Texturing and Help.

## Orbit around the selection in Edit Mode {#orbit}
@kind correcao
In Edit Mode on a rigged character, orbiting around the selection and framing the selection use the vertices where the
view shows them (deformed by the rig), not the undeformed mesh.

## GPU kernels compiling on more threads {#kernels}
@kind melhoria
Compiling the GPU kernels, which happens on the first start after an update, now uses 3 to 8 threads depending on the
CPU and the free memory. It was always 3 before. On PCs with many cores, the first start should be shorter.
