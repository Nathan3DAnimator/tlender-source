# Tlender Mobile 0.13
@date 2026-11-19
@summary Video motion capture: body, hands and face from videos, the webcam, the phone or several cameras at once, applied to any character. Export to the Rivora Engine, Blender-style box select and textures that update by themselves.

These are the release notes for Tlender Mobile 0.13: the PC's 0.29 news, with the same code.

## Video mocap {#mocap}
@kind novo
The new **Mocap** tab goes from video to animation in 6 steps: Sources, Sync, Calibrate, Track, Clean and Apply. "Do
everything" runs all six; any step can be redone without losing the others. Body, hands and face work together or on
their own. The neural networks (all with commercial licenses) are downloaded on first use.

## Several cameras, the phone and a drone {#mocap-sources}
@kind novo
Drag videos into the tab, use the webcam or film with your phone: the phone becomes a camera of the PC over Wi-Fi by
reading a QR code. Several angles at once (phones, cameras, a flying drone) are synced on their own by sound, light and
motion, and the cameras are calibrated from the actor's own body. With 4 cameras and a drone the skeleton's error is about
2.3 cm. A single camera works too, even live (about 80 frames per second).

## Face onto shape keys, bones or controls {#mocap-face}
@kind novo
The face comes out as the 52 ARKit expressions and goes onto the character the way it was built: shape keys (ARKit names
or others), real face bones, mixed rigs and rigs with controls. The type is detected automatically and the map can be
tuned with a curve per expression.

## Hands and fingers {#mocap-hands}
@kind novo
The fingers are tracked with the hand, from one or several cameras, and go onto the character's fingers.

## Cleanup and applying onto any character {#mocap-apply}
@kind novo
The cleanup keeps fast hits, locks the feet on the floor (the foot slides 9 times less), fixes the balance and bridges a
bad stretch. Apply writes a new animation layer, onto the ready skeleton "Mocap Tlender" or any character with a character
definition (Mixamo, Unreal, CC, auto-rig, Rigify), keeping the proportions and the feet's contacts.

## Export to the Rivora Engine (.tlend) {#tlend-engine}
@kind novo
File > Export > Rivora Engine (.tlend) writes the file with what the Rivora Engine can't rebuild by itself: the meshes with
their modifiers applied (Bevel, Boolean, Geometry Nodes...), and the nodes that depend on the mesh (AO, Bevel, Wireframe)
and the Tlender's own materials (Water, Soil, Lava...) baked into images.

## Box select like Blender's {#box-select}
@kind correcao
Box, lasso and circle select only took an object when they went over its pivot. Now any visible part of the object counts;
an object hidden behind another is only taken with X-ray on.

## Textures that update by themselves {#texture-reload}
@kind melhoria
A texture exported again by another program (Substance, Photoshop...) updates in Tlender by itself, without reopening the
file.

## Bone colors only in Pose Mode {#bone-colors}
@kind melhoria
In Object Mode the rig shows in the neutral color, so the mode shows at a glance. To see the colors outside Pose Mode,
turn on "Bone colors outside Pose Mode" in the bone overlays.

## Opening without "not responding" {#startup}
@kind correcao
On the first start after an update, the device spent about 19 s compiling the GPU modules without reading touches, and
Android said the app was not responding. Now the liquid simulator is built in the background, the modules are kept on the
device right after opening and touches are read while it opens.
