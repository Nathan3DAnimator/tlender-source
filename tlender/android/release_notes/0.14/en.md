# Tlender Mobile 0.14
@date 2026-11-19
@summary Mocap with real videos: what the video doesn't show stays still instead of thrashing, and the face got a 3D preview and the mesh over the video.

These are the release notes for Tlender Mobile 0.14: fixes to the video mocap made with real webcam recordings.

## What the video doesn't show stays still {#mocap-presence}
@kind correcao
On a webcam that shows only the upper body, the legs (and sometimes an arm) are out of the frame, and the neural
networks made those parts up on the image's edge: the skeleton thrashed. Now each part follows the video only while it
really shows. A part that never shows stays in T-pose (straight legs, feet on the floor). If it leaves for a short while
(up to 2 s), it holds the last pose seen (or, before it shows up, the first). If it leaves for longer, it eases back to
the T-pose. In Track > Fine tuning > "Parts out of the frame" you can choose to always hold the pose seen or always the
T-pose.

## Upper-body videos recognized {#mocap-role}
@kind correcao
A webcam video with a big face and the arms in action was taken as "face only", and the body was not even tracked. Now
it becomes "Both": body and face.

## 3D face preview {#mocap-face-preview}
@kind novo
The Track step shows a 3D head with the 52 ARKit expressions driven by what was tracked, turning as the head in the
video does ("Still head" turns that off). "Mesh on the video" draws the eyes, irises, brows, lips and the face's outline
over the video, so you see right away whether the tracking fits. On a face-only video the preview is shown large.

## More honest body lines {#mocap-overlay}
@kind melhoria
Over the video, the body lines that don't count as seen (points the network guessed outside the frame) are faint, and on
a face-only video they are hidden.
