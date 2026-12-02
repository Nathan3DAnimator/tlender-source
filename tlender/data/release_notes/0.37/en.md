# Tlender 0.37
@date 2026-11-21
@summary Retarget onto every auto-rig and own rigs, in IK and FK of hands and feet, with Configure Rig; a modular face on shape keys and bones (slider panel); the bone physics on the mesh while playing and the bake on the timeline; the mocap's video in the Image Editor.

These are the release notes of version 0.37: the Retarget on any rig and the bone physics with the animation.

## Retarget on every auto-rig {#retarget-autorigs}
@kind novo
The Retarget recognizes and maps by itself Auto-Rig Pro, Rigify (new, legacy and FBX), Mixamo, MetaHuman, the Unreal Mannequin, Character Creator / iClone / AccuRIG, Daz Genesis 8 and 9, VRoid / VRM, Maya's HumanIK and Unity's Humanoid names. Studio rigs of their own too: limbs in numbered pieces (`Arm1`,
`Arm2`, `Leg1`, `Leg2`), Portuguese and Spanish names, and accessories (hat, hair, clothes, wings, weapons) are never taken
for an arm or a leg.

## IK and FK of hands and feet {#retarget-ikfk}
@kind novo
Hands and feet go through the IK (the IK control and the pole) or through the FK, each limb its own way (e.g. feet in IK,
hands in FK). A rig with only IK, where the hand is the IK target itself, always goes through the IK. A space switch
("IK Parent") is no longer taken for an IK/FK switch.

## Configure Rig {#configurar-rig}
@kind novo
For a rig of no auto-rig, the Retarget's **Configure Rig** part: per limb, the mode (automatic, FK or IK), the FK bones,
the IK control, the pole and the IK/FK switch, and the body control. "Fill automatically" finds what it can; everything
goes to the profile and is applied by itself on the next character with the same rig.

## Modular face {#rosto-modular}
@kind novo
Own expressions beyond ARKit's 52 (an ear, a snout, a non-human face), in groups, linked to shape keys and bones; each
source expression moves one or several of the character's, with a weight (many to many). Shape keys in Portuguese
(boca, olho, sobrancelha, sorriso...) go into the automatic map, with the preset "Studio characters (Portuguese)". When a
driver moves the shape key from a slider on a panel beside the head, the face goes through the slider.

## The bone physics with the animation {#fisica-ossos}
@kind correcao
The bone physics reached the mesh only after the bake (the deform bones copying a control with physics stayed in the
animated pose). It now follows while playing. In Pose Mode with the timeline stopped a bone with physics shows its
animation, to pose and animate it; playing, the physics follows those keys. **Bake to Keys** writes into the timeline's
action (a key per frame), with Undo Bake; "New layer" stays.

## Videos and the mocap in the Image Editor {#videos}
@kind melhoria
Videos and image sequences are decoded while playing only when in sight (an Image Editor or a textured view): no lag as
before. On the Mocap tab, **Show the Video in the Image Editor** shows the video following the timeline, to compare while
polishing.
