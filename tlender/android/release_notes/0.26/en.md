# Tlender Mobile 0.26
@date 2026-11-22
@summary Moving and rotating bones with Child Of without jumping, bone simulation chains that no longer spin by themselves and the end of a crash in the driver editor.

These are the notes of version 0.26 of Tlender Mobile: bug reports #177, #178 and #179, the same as Tlender 0.44 on the PC.

## G and R on bones with constraints {#childof}
@kind correcao
Moving (G) or rotating (R) a bone with Child Of in Pose Mode, like the head of a rig with a space switch, made the bone jump
away from the mouse when the Child Of target had already been moved: the constraints were applied twice. Now the bone stays
under the mouse, as in Blender (report #178).

## Bone simulation chains settle {#bonesim}
@kind correcao
A chain of many short bones with Dynamic Chain and Heavy Chain (like wires or cables on a character's head) spun nonstop,
even with the character still, and some links flipped sideways from one frame to the next. The chain now loses the energy the
simulation created by itself, falls and comes to rest; when swinging it whips as expected without the bones twisting around
themselves (report #179).

## Driver editor without crashing {#drivers}
@kind correcao
Opening the Add Variable menu in the driver editor closed the program: the Context Property type had no name. It now shows in
the menu and a context variable shows only the path of the scene property. In the keymap editor, the Movie Clip Editor
context also got its missing name (report #177).
