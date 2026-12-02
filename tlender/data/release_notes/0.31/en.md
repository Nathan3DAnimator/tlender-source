# Tlender 0.31
@date 2026-11-20
@summary Mocap on your characters: Apply prepares any human rig by itself, the character holds steady (no shaking, no wandering), Auto-Rig Pro faces go through their controls, the tongue is detected and the polish gets a layer of its own. Also: no more body spins, tracking 3 times faster, check with Claude and two cameras (webcam and phone). Since the beta: feet on the floor without hops, legs out of the frame that no longer pull and (on the PC) the body by FlowHMR.

These are the release notes for version 0.31: the video mocap applied onto a real character (an Auto-Rig Pro rig), fixed where it broke.

## Apply onto any character {#mocap-any-rig}
@kind melhoria
A character just imported (an Auto-Rig Pro .blend, for example) already shows in the Apply step as a "human rig" and is
prepared when applied, with no need to go through Pose > Prepare Character first.

## A steady character {#mocap-steady}
@kind correcao
With a single camera the character's hips wandered tens of meters while standing still and the body shook from frame to
frame. Now the place on the floor follows the video only when the hips and a leg show, and a lag-free filter removes the
shake and the one-frame pops while keeping the gestures (about 8 times less shake). The spine no longer bends over to
reach the video's hands, and when the face shows, the head follows the face tracking.

## Faces on Auto-Rig Pro rigs {#mocap-arp-face}
@kind correcao
The face went onto the bones by a point fit that twisted the mouth and knit the brows on Auto-Rig Pro rigs. Now the 52
expressions go straight onto the face controls (jaw, lips, mouth corners, lids, brows, cheeks, eyes and tongue), and
applying the face takes about 1 second.

## Tongue {#mocap-tongue}
@kind novo
The face mocap now detects the tongue out (tongueOut) from the image of the mouth and takes it to the character's tongue
bones. It is approximate: it works best with the mouth open and good light.

## Two layers for the polish {#mocap-layers}
@kind novo
Apply makes the mocap's layer (the base, editable: add or delete keys on it) and, above it, an empty polish layer already
active, to change poses without spoiling the mocap. The base can have fewer keys (only where the motion needs them,
without the video's shake), which makes it easier to edit.

## No more body spins {#mocap-no-spin}
@kind correcao
With one camera the character sometimes spun all the way round or twisted its torso for a few frames (mostly when the
actor came close to the camera and only the face and the shoulders showed). These spins that come and go are now
undone, the spine bends like a real spine and the arms no longer pop between the video's frames. A leg that shows in
the middle of the picture (sitting in a chair with a leg raised, for example) is now followed.

## Tracking 3 times faster {#mocap-faster}
@kind melhoria
The face is tracked at the same time as the body, reading the video once, and searching for the face in the frames
where it is lost is now light: a 35-second video that took about a minute and a half now takes about 30 seconds. 4K
videos read more than twice as fast.

## Check with Claude {#mocap-claude}
@kind novo
In the Track step, with one camera, the **Check with Claude** option sends up to 96 downscaled frames of the video to
Claude (Anthropic), which says which way the actor faces and which parts of the body show. The mocap uses this to keep
the character from turning its back and from making up limbs outside the frame. It needs the internet and your Claude
API key (the field shows in the tab; billed to your Anthropic account).

## Two cameras: webcam and phone {#mocap-two-cams}
@kind correcao
Phone videos recorded upright (portrait) came in on their side; they now come in the right way up. Two cameras without
useful sound (the webcam's microphone off) sync by the actor's movement, the calibration works even when one camera
does not show the feet, and a leg only one camera sees follows that camera instead of hanging loose.

## Feet on the floor without hops {#mocap-feet}
@kind melhoria
The mocap cleanup now uses the contact ideas of RGBMocap, each one measured before going in: the hips' height follows a
smooth curve that keeps still feet on the floor (in the one camera test, hips that wandered 4.4 m while standing still
now move 2.8 m), each locked foot eases in and out outside the stance and without a jolt, and a real jump (both feet in
the air) stays as it is instead of turning into a contact.

## Legs out of the frame no longer pull {#mocap-guess}
@kind correcao
With one camera, the 3D network guesses where the knees and feet are even when they are out of the picture, and those
guesses pulled the legs anywhere. Now a bone's 3D guess only counts when the network says it really sees it.

## Body by FlowHMR (external) {#mocap-flowhmr}
@kind novo
The Track step, with one camera, can use FlowHMR: a whole-body temporal model (Apache 2.0) that looks at the whole video
at once and shakes much less than the frame by frame networks. It runs outside Tlender, in a Python environment of your
own with PyTorch and an NVIDIA card: the `tools/flowhmr_setup.ps1` script installs what is public and explains what
needs a registration (SAM 3D Body and the SMPL-H model). Then set the folder in Preferences > AI > FlowHMR and tick
"Body by FlowHMR (external)" in the Mocap tab. It takes a few minutes per video. PC only.
