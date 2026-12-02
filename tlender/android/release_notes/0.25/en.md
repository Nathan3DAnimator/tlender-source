# Tlender Mobile 0.25
@date 2026-11-22
@summary Real-Time renders always at the best quality, Playblast through the Real-Time engine, much faster playback of heavy characters, Sync to Audio at the scene's pace, a camera view that no longer switches cameras by itself and a virtual camera from the phone.

These are the notes of version 0.25 of Tlender Mobile: bug report #166, suggestion #167 and a focus on the render engines for animation, the same as Tlender 0.43 on the PC.

## Real-Time renders at the best quality {#render-final}
@kind melhoria
F12 and Ctrl+F12 with the Real-Time engine now always render at the highest quality: the whole mesh (no cluster levels of
detail), the whole images (no virtual textures) and no time limit per frame (all of the final render's frames, indirect light
on every pixel and the full resolution). Before, the render came out worse than the viewport. In animations, the characters'
meshes no longer flicker from one frame to the next because of the levels of detail. If you want a quick render you can still
set a time in Render > Real-Time > Final Render Time.

## Playblast through the Real-Time engine {#playblast}
@kind novo
With the view in Rendered and the Real-Time engine, the Playblast records the Real-Time image itself (lights, shadows,
reflections and the scene's motion blur), as a movie or as images. The other engines still go through Material Preview.

## Virtual camera from the phone {#vcam}
@kind novo
A phone with Tlender Mobile controls the camera filming the PC's scene, like Unreal's virtual camera: turning the phone turns
the camera, the on-screen joysticks move, lift and turn it, and a bar changes the zoom. The camera's image shows on the phone,
behind the controls. It follows the camera cuts of Ctrl+B (or a chosen camera), records keys while playing and Esc puts
everything back. With Google's ARCore the phone also sends its position: walking with it moves the camera. The controls,
their sizes, what each joystick does and extra buttons (focus, aperture, depth of field, frame by frame, next camera) are in
Preferences > Virtual Camera. On the PC: Window > Virtual Camera (phone) > Wait for the phone; on the phone: Window > Virtual
Camera (phone) > Control the PC's camera.

## Much faster playback of heavy characters {#play}
@kind desempenho
In a character scene with subdivided clothes, hair, many materials and mocap, playback went from 36 to more than 300 frames per
second on screen, without the hitches: smooth normals use every core, each material's index is no longer rebuilt every frame
and the movies left in the image list (no material using them) are no longer read during playback.

## Sync to Audio at the scene's pace {#sync}
@kind correcao
With playback set to "Sync to Audio", the timeline moves at the scene's frame rate even when the program draws fewer frames per
second: frames are skipped, as in Blender. Before, with sound in the scene and a slow program, the sound was pulled back every
frame and playback got slower. "Play Every Frame" now comes from the scene (a choice made in another file no longer sticks).

## Sliders and number fields without jitter {#sliders}
@kind correcao
Dragging a slider or a number field made the value jitter and jump back, and sometimes move twice as far as the mouse did
(especially now that the screen runs past 300 frames per second). The drag now reads the system's own cursor every frame and
the value follows the mouse exactly.

## Viewport depth of field with MSAA {#dof-msaa}
@kind correcao
With the window's anti-aliasing on (MSAA 4x), turning on the camera's depth of field in the viewport could take the graphics
card down and close the program. Depth of field now works with any MSAA.

## The camera view no longer switches cameras {#camera}
@kind correcao
With two cameras in the scene, adding or moving an object while looking through the camera switched the view to the other
camera (report #166). The scene now keeps its camera, as in Blender: View > Cameras > Active Camera with a camera selected and the new
Set Active Object as Camera (in the same menu) choose it, and selecting or adding other objects changes nothing.

## The app no longer closes when Android opens it again {#reabrir}
@kind correcao
Right after an update, or when Android recreated the app's screen because something in the system changed, Tlender Mobile
could start twice at the same time and close by itself (report #170). It now notices it and opens again clean, once.

## Files saved in this version {#formato}
@kind melhoria
.tlend files saved in 0.25 keep the scene's camera and do not open in earlier versions of Tlender Mobile. Older files still open.
