# Tlender 0.08
@date 2026-10-29
@summary Real-time Nanite, sky and rain, tracking and rotoscoping, Rigging tab, Simulation tab, themes, automatic updates and much more.

These are the release notes of version 0.08. Each item says what changed and, for the optimizations, the numbers before
and now.

## Real-time: Nanite, fast F12 and view modes {#realtime}
@kind new
The Real-time engine gained cluster levels of detail, like Nanite: heavy meshes and rigged characters draw fewer
triangles far from the camera, without seams. F12 reuses the scene the viewport already has ready, and the final
render resolution can go below 100% with TSR filling in the rest.
- View modes like Unreal's: Clusters, Triangles, Levels of Detail, Lighting Only, Radiance Cache, Light Complexity,
  MegaLights, Virtual Textures and more, in the shading popover.
- DLSS and TSR in the viewport and in F12.

| Heavy scene (6.75 M triangles) | Before | Now |
|---|---|---|
| Triangles drawn | 3.94 M tri | 1.42 M tri |
| 64-frame F12 | 66.6 s | 9.1 s |

## Volumetric fog, volumetric lights, DOF and motion blur in Real-time {#volumetrics}
@kind new
A height fog like Unreal's, with density, color, noise and wind, in all three engines. Each light can have its own
volumetric beam (like Cinema 4D's visible lights), in the fog or on its own. Real-time now shows volumes, smoke and
fire, depth of field and motion blur, in the viewport and in F12.
- World tab > Volumetric Fog; light properties > Volumetric Light.

## Sky and rain {#sky-rain}
@kind new
A full sky with atmosphere, sun, moon, stars and volumetric clouds, with time of day, seasons and wind, and 13 presets
(dawn, sunset, starry night, storm...). The rain reacts to the scene: it wets only what is exposed (under a roof stays
dry), gathers puddles where water really stops, runs down and drips from roof edges, with splashes and ripples in the
puddles.
- World tab > Sky and Rain; Add > Simulation > Sky and Weather.
- New nodes: Sky, Sky Texture, Rain Info, Wet Surface and Rain Ripples.

## Motion tracking and scene reconstruction {#tracking}
@kind new
A Motion Tracking tab with the Clip Editor: it tracks the footage, solves the camera (also with an unknown lens), builds
the 3D scene with the animated camera, reconstructs a mesh of the environment, estimates the footage's sun and sky and
builds the compositing so the 3D blends with the footage, with matching shadow, grain and blur.
- The Do Everything button does all of it at once.
- Render layers: render only the characters, only the shadow (shadow catcher) or the occlusion.

## Rotoscoping {#rotoscoping}
@kind new
A Rotoscoping tab with spline masks (Bézier and B-spline, per-point feather, shape and point keys, motion blur), planar
tracking like Mocha's (for when something passes in front) and automatic rotoscoping: a box or a few clicks on the
object and it is cut out and followed through the footage. With SAM 2.1 installed, the automatic mode uses Meta's model
on the GPU.
- The Mask node brings the mask into the compositor; export as PNG or EXR.

## Animation Timeline and playblast {#animation}
@kind new
A timeline dedicated to animators, with AnimBot's tools: tween, ease and push sliders, nudging keys, inbetweens,
stagger, overlap, key reducer, smart key, keys on twos, key colors, locators and per-character markers. The pose
library shows square thumbnails through the camera. Playblast records the view to video or images, without overlays.

| 240-frame playblast at 1080p | Before | Now |
|---|---|---|
| H.264 video | 100 s | 6 s |

## Rigging tab, rig panel and facial rig {#rigging}
@kind new
A Rigging tab. The Rig Panel shows the bone collections in rows you arrange, with the IK/FK switch below. The auto-rig
gained face modules (jaw, lips with zip, eyelids that blink over the eyeball, brows, cheeks, nose, tongue), placement by
markers clicked on the mesh, face weights and the 52 ARKit shape keys.
- New Face Controls editor, with joysticks and sliders.

## Bone physics, muscles and fat {#rig-physics}
@kind new
Bones that sway and collide with other bones and with the mesh (a cape hitting the body, ignoring the part of the mesh
the bone itself moves), stable even in extreme cases. The Muscles & Fat modifier bulges muscles when they flex and makes
fat jiggle, with presets.

| 512 dynamic bones colliding | Before | Now |
|---|---|---|
| Per frame | 389 ms | 47 ms |

## Simulation tab with nodes {#simulation}
@kind new
A Simulation tab like EmberGen and LiquiGen: build gases, liquids, terrain and particles with nodes (shapes, emitters,
forces, colliders, combustion, whitewater) and they create and keep the simulation objects. 50 ready templates. The gas
and liquid material is edited in the Shader Editor.

## Faster simulations in large scenes {#sim-performance}
@kind perf
Smoke and liquids in a whole house with several rooms, doors and windows: the walls become colliders only once, the
domain grows without reallocating every step and the bake writes the files in parallel with the simulation.

| House on fire, 4.8 M cells, 250 frames | Before | Now |
|---|---|---|
| Bake to disk | 350 s | 28.7 s |
| Playback | 13.7 s | 6 s |

## Wetting and burning; terrain with splashes {#burn-wet}
@kind new
The Burn modifier spreads fire over the mesh: it chars and turns black, or consumes it like paper until it disappears,
with an orange and white ember edge, and it feeds the smoke. The Wet Layer puts a wet material on top of where the
liquid passed, drying over time. The deformable terrain no longer stretches when something rises and splashes soil when
something falls in.

## Texturing like Substance Painter {#texturing}
@kind improved
Drag a material from the shelf onto the mesh without leaving paint mode, with the region highlighted (texture set,
color ID, UV island or mesh part). Smart materials work (they bake the mesh maps on their own when missing). Import PBR
materials downloaded from the internet (images, folder or .zip, with ORM and ARM maps).

## Subsurface, 4D Noise and fire {#shading}
@kind new
Real subsurface scattering (random walk, like Cycles), in the Principled and in the Subsurface Scattering node, also in
the Texturing tab. Noise Texture gained 1D, 2D and 4D and Blender's types. The shader fire is now orange and yellow, and
the flames' smoke has adjustable shadow, own light and smoke from heat.

## Animated fur and Blender hair {#fur}
@kind perf
Characters with fur animate in Real-time without converting the scene every frame, and the hair and particles of .blend
files (Curves and the old system) are imported.

| Character with 1 M strands in Real-time | Before | Now |
|---|---|---|
| Update per frame | 7.1 s | 0.3 ms |

## Pipeline: links between files {#pipeline}
@kind new
File > Link and Pipeline: each department works in its own file (Modeling, Texturing, Rigging, Animation, FX, Lighting,
Render) linked to the others. When the model changes a little, UVs, weights and shape keys are transferred; animation can
use a light version of the mesh.

## Solid view: alpha, channels and DOF; image formats {#viewport-solid}
@kind new
In Solid with Texture, the images' alpha clips, and a box shows a single channel of the material (base color, roughness,
metallic, normal...). Through the camera, the view shows the same depth of field as the render. Tlender opens every
image format Blender does: TIFF, OpenEXR (every codec), WebP, JPEG 2000, DDS, PSD, TGA, BMP, Iris, DPX, Cineon, HDR, and
AVIF/HEIF through Windows.

## Smoothness: no stutters and no waiting for kernels {#fluidity}
@kind perf
Changing a light, the sun or a material value while rendering no longer rebuilds the scene: only the part that changed
goes to the GPU. The kernels of every engine compile on startup. Render Animation works again with any engine and
format, and there is a button next to Render Image.

| Rendered viewport, 1.59 M-triangle scene | Before | Now |
|---|---|---|
| Dragging the sun strength | 4 FPS | 120 FPS |
| Maximizing the view (worst frame) | 435 ms | 38 ms |

## Interaction: math, numbers in G/R/S and continuous grab {#interaction}
@kind improved
Math in any field (1m + 30cm, pi/2 rad); numbers typed during G/R/S (R Z 90); #frame in a field creates a driver; the
mouse wraps around the area during a drag; Shift+click selects a range in the Outliner and dragging over checkboxes
toggles many; the wheel zooms inside the camera view without leaving it.

## Themes and interface presets {#themes}
@kind new
14 themes (Blender's and those of Maya, Unreal, Houdini, Cinema 4D, Source Filmmaker...) and presets that switch theme,
shortcuts, navigation and tabs to feel like those programs. A theme editor and an interface edit mode to hide items and
reorder bars.

## Manual: reference of every node {#node-manual}
@kind new
Help > Manual > Nodes: every node of the Shader Editor, World, Compositor and AnimGraph, drawn as in the editor, with the
explanation of each input and output, a preview and an example. F1 over a node opens its page.

## Splash screen and a new icon {#splash}
@kind new
On opening, Tlender shows a splash screen like Blender's: the image with the version, New File, Open and Recover Last
Session on the left, the recent files on the right and links to the notes, the manual, the bug report and suggestions
below. A click outside it or Esc closes it.
- Help > Splash Screen opens it again; the "Show when Tlender opens" box (and Preferences > Interface) turns it off.
- File > Open Recent lists the last files opened or saved.
- The program has its own icon on the window, the taskbar and in Explorer.

![The splash screen, with the new version notice above it](splash.png)

## Release notes {#release-notes}
@kind new
Help > Release Notes (below the Manual) shows what changed in each version, with images and text. The first time a new
version opens, the splash screen shows a notice above it, with a button to the notes and one to close it.
- For optimizations, a table with Before and Now also shows the gain.
- Click an image to see it at its original size.

## Automatic updates {#updater}
@kind new
On opening, Tlender looks for a new version in the GitHub releases (never the betas). When it finds one, it asks:
Update, Close or Never Remind. Update downloads the package, checks the project's signature and installs it when Tlender
closes, opening the new version. Help > Check for Updates does the same search right away.
> A package that does not match the signature is never installed.

## Reports and suggestions to the developers {#reports}
@kind new
The bug report and the crash report can go straight to the project's GitHub, and Help > Send a Suggestion sends an idea
with your name. Before leaving the computer, the text loses your user name, home folder, computer name and e-mails;
without internet it waits in a queue and goes next time.

## Stability {#stability}
@kind fix
A general review with automated tests that click through the interface and open damaged files found and fixed crashes
and hangs: GPU out of memory (terrain, hair, texturing), F3 in Pose Mode, damaged .blend, .usdc and glTF files, undo in
the middle of a paint stroke, dynamic hair after editing the body and Connect Vertex Path (J) on a large mesh.
