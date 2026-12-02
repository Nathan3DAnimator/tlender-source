# Tlender 0.39
@date 2026-11-21
@summary Heavy animation scenes play 4 times faster, with no hitches from autosave and undo; G and R through the camera and G/S with X and Y in the Graph Editor work like Blender; in mocap, feet that don't slide, correct fingers and a pelvis without flicks.

These are the notes for version 0.39: heavy animation scenes run fast and mocap comes out cleaner.

## Fast playback in heavy scenes {#play-rapido}
@kind desempenho
A scene with a character full of modifiers and a mocap baked frame by frame played at 8 frames per second and now plays at 33.
A camera's background movie is only read while some view looks through that camera (playback used to wait for the movie on
every frame); work split across the cores no longer waits for cores that have nothing to do; and a Mirror before the Armature
(a body with face shape keys) only updates the positions, 12 times faster.

## No hitches while working {#sem-travadas}
@kind desempenho
Saving a scene with over a million keys took 3.3 seconds and autosave froze the program that long every 2 minutes: it now takes
0.45 second, the file is the same, and autosave waits for a second when you are not moving. Each undo step copied every key of
the scene (80 to 400 ms on every action and gigabytes of memory in a long session): the steps now share the curves that did not
change.

## G and R through the camera {#camera-g-r}
@kind correcao
Looking through the camera (Numpad 0) with the camera selected, G moves the camera following the mouse and R rolls it around the
middle of the view, like Blender (G barely moved and R did not turn before). G then Z Z moves forward and back. The other 3D views
that look through the camera follow it when it moves in another view or by the animation.

## X and Y in the Graph Editor {#graph-x-y}
@kind melhoria
In the Graph Editor, G X moves the keys only in time and G Y only in value; S X scales only in time and S Y only in value, like
Blender (a red or green line shows the axis). During G, R or S, X no longer deletes the keys.

## Feet that don't slide in mocap {#pes-mocap}
@kind correcao
When a video's mocap walks a few centimeters above the floor, the Retarget found no foot planted and the character slid along
(30 to 50 cm on every step). Now the whole take is put on its floor and a contact is recognized even while the video's foot creeps
slowly: the foot stays still on its stance (about 2 cm) and travels fully on the steps.

## Correct fingers in the Retarget {#dedos-retarget}
@kind correcao
On rigs whose finger joints add the rotation of another bone (a joint copying a curl control, the tip copying the middle joint),
the Retarget keyed the joints on the control, which turns the whole finger, and the tip bent up to 100 degrees too far. Now each
joint gets its own rotation, less what the constraint adds, and the controls between the hand and the finger go back to rest.

## Pelvis without flicks in mocap {#pelve-mocap}
@kind melhoria
A frame (or up to three) where the mocap's pelvis jumps down, up or to the side and comes back is fixed when the result enters the
scene, and the whole body follows; real fast moves, such as a turn or a crouch, are left alone.

## Crash when opening a video in mocap {#crash-video-mocap}
@kind correcao
The program could close when the Mocap tab looked at a video's rotation while the view showed the same video.

## Retarget on characters made of rigid parts {#retarget-pecas}
@kind melhoria
Characters made of parts hung from bones (like animatronics, where every part of the mesh is a child of a bone and only the wires
have weights) now have their skeleton recognized by the Retarget: it used to see only the wires and found not even the hips. Of
NovaBandit's 15 FNAF 2 characters, all 15 are recognized (9 before).
