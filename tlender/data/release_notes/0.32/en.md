# Tlender 0.32
@date 2026-11-20
@summary Mocap with RGB MoCap as the engine: the Mocap tab runs FlowHMR or ExMR from an RGB MoCap installation and Tlender re-places the body in every frame by the picture, with the body's place about 40% more accurate than RGB MoCap with the same model.

These are the release notes of version 0.32: one camera mocap with whole-body temporal models.

## RGB MoCap as the engine {#mocap-rgbmocap}
@kind novo
If you have RGB MoCap installed (with the models downloaded in its Model Manager), set its folder in Preferences > AI >
FlowHMR. In the Mocap tab's Track step, with one camera, tick "Body by FlowHMR (external)" and choose the temporal model:
FlowHMR or ExMR. The tab runs the model through that installation, with a still camera and, if you want, its contact
correction ("Post-process"). The first time a 30-second video takes a few minutes; the next times, under one. PC only,
with an NVIDIA card.

## Body re-placed by the picture {#mocap-fit-picture}
@kind melhoria
Temporal models get the pose right, but the body's place and turn in the world drift over the video. With "Fit to the
picture" (on), Tlender finds the camera from the body's points in the picture and re-places the body in every frame,
keeping the model's pose. Measured on a webcam video against a two-camera capture: the body's error in the world went
from 16 cm (RGB MoCap's FlowHMR) to 9 cm, and from 14 cm (ExMR) to 10 cm, with no added shake.
