# Tlender Mobile 0.07
@date 2026-11-12
@summary Natural drag posing on any rig, everything animatable with drivers, camera cuts and a smooth timeline in heavy scenes.

These are the release notes of Tlender Mobile 0.07: what the PC got since 0.06, with the same code.

## Natural drag posing, on any rig {#pose-drag}
@kind novo
Drag a hand, a foot, the hips or the head and the whole body follows. Tlender recognizes where the rig came from
(Auto-Rig Pro, Rigify, Mixamo, Unreal/MetaHuman, VRoid, Character Creator, Daz and others) and poses through the rig's own
controls, IK limbs included. Legs and arms turn at the hip and the shoulder, a planted foot lets the heel rise and
dragging the hips squats without turning the body: no unreal twists and no flipping knees.

## Everything animatable, with drivers {#animate-everything}
@kind novo
Any field with a value takes keyframes and drivers: numbers, checkboxes, lists, colors, material and World node inputs,
modifiers, camera, light and render. On the phone, a long press on the field opens the menu with Insert Keyframe and Add
Driver. The curves show in the Dope Sheet and the Graph Editor and round-trip through .blend.

## Camera cuts {#camera-cuts}
@kind novo
The timeline's Marker menu (or Ctrl+B with a keyboard) binds the active camera to the marker on the current frame. The
scene switches cameras at the markers during playback, while scrubbing, in the camera view and in the render, as in
Blender.

## Smooth timeline in heavy scenes {#smooth-timeline}
@kind desempenho
Scrubbing no longer leaves parts of a character behind, modifier stacks got much faster and a scene's textures are read
together when it opens.

## More from the PC {#more}
@kind novo
Interface profiles (Maya, Unreal Engine, Cinema 4D, Houdini, Source Filmmaker), character definition and Retarget, shots
and takes, Geometry Nodes with Wrangle and zones, 3D Text, studio deformers, new simulations (ocean, whitewater, VFX
recipes, tearing cloth), layered USD, ACES, Deep EXR and Cryptomatte.

## Fixes {#fixes}
@kind correcao
Deleting the meta-rig after generating the rig no longer closes the program, and undo now restores shape keys. The app
carries the licenses of the libraries it uses.
