# Tlender Mobile 0.02
@date 2026-11-04
@summary Pose Library, circle select, transparent film, anti-aliasing, mechanical rigs, picker silhouette, .blend links and Gaussian splats.

These are the release notes of Tlender Mobile 0.02: what is new in the PC's 0.20 and video in textures. Thanks for the suggestions!

## Circle select (C) {#circle-select}
@kind novo
As in Blender: C in the viewport shows a circle that paints the selection while dragging with the left button; Shift or
the middle button erase, the wheel or +/- change its size and right click, Esc or Enter leave. It works on vertices,
edges and faces (every object in Edit Mode), bones (the circle takes the bone's body) and objects. Also in Select >
Circle Select. (Suggestion #106.)

## Transparent film {#film-transparent}
@kind novo
Render > Film and Pixels > Transparent, like Blender's Film > Transparent: the World still lights the scene but is not
seen behind it. It works in Ray Tracing, Render X and Real-Time, in the final render and the Rendered view; the render
window shows a checkerboard behind it, and PNG, EXR, TIFF and WebP in RGBA keep the alpha. Blender files with the option
on open with it. (Suggestion #90.)

## Viewport anti-aliasing {#viewport-aa}
@kind melhoria
The viewport's and the interface's edges are now smoothed (4x multisampling by default). Preferences > Viewport >
Quality > Anti-Aliasing offers Off, 2x, 4x or 8x; the change takes effect when Tlender opens again. (Suggestions #79
and #80.)

## Pose Library {#pose-library}
@kind novo
A new editor, in the Animation workspace next to the Graph Editor (and under Animation in the editor menu): the stored
poses as thumbnails through the scene camera. It shows every pose of the file or only the selected character's, filters
by origin (Animation, a shot's pose, or Rigging, shipped with the rig) and by name, and applies with a blend, flipped and
on the selected bones only. Right click selects the pose's bones, renames it, changes its origin and links it to the
character. (Suggestion #102.)

## Silhouette in the character picker {#picker-silhouette}
@kind melhoria
The Character Picker shows the character's silhouette behind the buttons (front and side) and a thin line from each
button to the bone it moves. The Display button turns both on and off and changes the silhouette's color, saved with the
rig. Buttons got the Triangle and Hexagon shapes. The Face Controls board shows the real head instead of the ellipse.
(Suggestion #101.)

## Ready mechanical rigs {#mech-rigs}
@kind novo
Add > Armature > Mechanical: Piston (a cylinder and a rod that stretch and turn between two controls), Gears (turning the
first one turns the others by the ratio of their teeth), Chain (links along a curve with four controls) and Cable (a
flexible tube with three controls). All made of ordinary constraints and drivers, for the rigger to edit. (Suggestion
#92.)

## An organized editor menu {#editor-menu}
@kind melhoria
Preferences > Customize > Editor Menu: the editor type menu can stay as always, go by function (Animators, Modeling,
Texturing, VFX, Simulation, General) or your own way, with your groups, names and order. An editor left out of every
group shows under Others, so nothing disappears. (Suggestion #81.)

## .blend links: objects and overrides {#blend-links}
@kind melhoria
Blender scenes with objects linked straight from another .blend now bring those objects, and characters with a Library
Override (the linked rig posed in the scene) arrive with the library's mesh and armature and with the pose, place and
animation made in the scene. Libraries are looked for as the linked collections of 0.16. (Suggestion #82.)

## Gaussian splats {#gaussian-splats}
@kind novo
Import > PLY reads Gaussian Splatting (3DGS) files: each point becomes a splat with its color, opacity, size and rotation,
drawn in the viewport back to front and blended with the meshes by depth. Object Properties > Gaussian Splats turns them
on and off and changes their size. The color that changes with the view angle is still left out, and the final render
doesn't show splats yet. (Suggestion #73.)

## Video in textures {#mobile-video}
@kind novo
The Image Texture node, the reference images and the Image Editor now play videos on Android too (MP4, MOV, MKV, WebM...
whatever the device decodes), along with the timeline, as on the PC. (Suggestion #77.)

## Circle select on the Touch Bar {#mobile-circle}
@kind novo
The Touch Bar's C button turns on the circle select: the finger paints the selection, Shift (on the bar) erases and Esc
leaves.

## Where reports come from {#report-origin}
@kind melhoria
The bug, crash and suggestion windows now say that the state and the country you are in go along, approximate (without
the IP or the city).

## Faster animation with textures {#anim-speed}
@kind desempenho
Playing the timeline and moving rig controls got much lighter, above all with the viewport in Solid > Texture: the
deformed character now uses GPU skinning with textures too. The Animation Timeline, the Dope Sheet, the Graph Editor and
the Character Picker are also much faster with large rigs. (Report #107.)

## FPS with the device sideways {#mobile-fps}
@kind desempenho
With the phone or tablet held sideways, Tlender rebuilt the screen's images every frame and the FPS dropped a lot (on
the emulator, from 60 to 9). Now it is the same as upright. (Low FPS on the S23 Ultra.)

## Sending reports and automatic updates {#mobile-net}
@kind correcao
Sending a bug, a crash or a suggestion from Tlender Mobile gave an error: now it goes through as on the PC. And automatic
updates work: Tlender Mobile finds the new version, downloads it, checks its signature and opens Android's installer (the
first time Android asks to allow installing apps from Tlender).

## The interface on a phone {#mobile-ui}
@kind melhoria
The interface fits the small screen: upright, the Outliner and the Properties go under the viewport (before they were
squeezed beside it); sideways, the side column is wide enough for the Properties' numbers. Workspace tabs that don't fit
become a button with the list, the splash fits the screen (its buttons in two rows when needed) and buttons with long
labels no longer run into their neighbors.

## Real-Time close to the model {#rt-near}
@kind correcao
Getting close to a character in the Real-Time Rendered view dropped the FPS a lot: every pixel covered traces its own
light. Automatic Viewport Resolution now lowers the internal resolution at once (before it took about 2 seconds) and
raises it again when you move away (before it could stay stuck at half). With a fixed resolution the GPU can't keep up
with, the Real-Time panel says so and offers a Use Automatic button. Indirect lighting also got a little lighter.
(Report #88.)
