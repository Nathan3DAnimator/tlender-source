# Tlender Mobile 0.22
@date 2026-11-21
@summary Animatronic rigs and rigs from other tools now match Blender: pistons, wires that drag during playback, driven eyes; the Retarget recognizes many more characters (Valorant, FNAF, Poppy, Mario, Woody); 5 files that closed the program now open; cameras and area lights easy to select.

These are the notes for Tlender Mobile 0.22: third-party rigs working the way they do in Blender.

## Animatronic rigs that match Blender {#rigs-blender}
@kind correcao
Of NovaBandit's 15 FNAF 2 characters, 14 now move exactly as in Blender in any pose (4 before). Parts attached to the pistons
(which use IK toward each other) were up to 2.5 m out of place; wires whose bones each point at the next one bent up to 0.7 m;
a mesh's second Armature modifier was ignored when the first one was empty; eyes changed size wrongly because the driver's
curve used an old rule for Bezier handles (now the current Blender one, on every animation curve); and a driver pointing at a
bone that does not exist now runs once and then leaves the value alone, as in Blender. On the Puppet, the two IKs of the same arm
are solved one after the other, as in Blender (from 88 cm down to 2 cm).

## Wires that drag during playback {#fios-play}
@kind melhoria
On rigs with wire "physics" (each wire bone pointing at the next one, switched by the WirePhysics control), the wire trails
behind the hand while the animation plays, as in Blender; stopped or scrubbing the timeline, it stays where it settles.

## The Retarget recognizes more characters {#retarget-personagens}
@kind melhoria
The skeleton is now recognized on many more rigs: the Valorant agents (bones imported without their real length), the FNAF 1
rigs whose "Shoulder" is the arm, the FNAF 2 humans, Mario, Woody (standing with Y up), Kissy Missy and Withered Huggy (legs in
many pieces), BoxyBoo, Pianosaurus, Roxanne, Mimic, Plushtrap and the animatronics with thighs named something else or the hips
beside the spine. Wires and cables are no longer taken for legs or fingers, and creatures that walk on all fours (CatNap,
Yarnaby) keep their front legs as legs. In a survey of 254 rigs, 56 got better.

## Files that closed the program {#crashes-abrir}
@kind correcao
Five rigs closed Tlender when opened (custom properties in lists of groups, and library actions read before the objects), and
the Einar rig froze while opening (a Surface Deform whose target also has a Surface Deform): all of them open now.

## Cameras and lights easy to select {#selecionar-luzes}
@kind correcao
An area light was only selected near its center, even with its square (or disk) drawn much larger, and a camera by a fixed frame
that was not the one shown. Now a click counts on the same lines you see: the area light's square or disk and its inside, the
spot's cone, the sun's line and the camera's frame for its lens, sensor and display size.
