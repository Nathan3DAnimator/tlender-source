# Tlender 0.23
@date 2026-11-12
@summary Natural drag posing on any rig, everything animatable with drivers, camera cuts and a smooth timeline in heavy scenes.

These are the release notes of version 0.23, the largest so far: everything added since 0.22.

## Natural drag posing, on any rig {#pose-drag}
@kind novo
Drag a hand, a foot, the hips or the head and the whole body follows. Tlender recognizes where the rig came from
(Auto-Rig Pro, Rigify, AdvancedSkeleton, Mixamo/HumanIK, Unreal/MetaHuman, VRoid, Character Creator, Daz, Biped, CAT,
MakeHuman and others) and poses through the rig's own controls, IK limbs included. Legs and arms turn at the hip and the
shoulder, a planted foot lets the heel rise, dragging the hips squats without turning the body, and a solve that would
jump is redone from the previous pose: no unreal twists and no flipping knees. An unrecognized rig is defined in 7
clicks (Define step by step).

## Everything animatable, with drivers {#animate-everything}
@kind novo
Any field with a value takes keyframes and drivers: numbers, checkboxes, lists, colors, material and World node inputs,
modifiers, camera, light and render. I inserts a key over the field, Alt+I deletes it, Ctrl+D adds a driver, and the
right-click menu has the rest. Fields get Blender's colors (yellow, green, orange, purple), the curves show in the Dope
Sheet and the Graph Editor, and they round-trip through .blend with Blender's data paths.

## Camera cuts {#camera-cuts}
@kind novo
Ctrl+B in the timeline (and in the Dope Sheet, Graph Editor and NLA) binds the active camera to the marker on the current
frame. The scene switches cameras at the markers during playback, while scrubbing, in the camera view and in the render,
as in Blender. The cuts round-trip through .blend.

## Smooth timeline in heavy scenes {#smooth-timeline}
@kind desempenho
Scrubbing no longer leaves parts of a character behind: meshes with modifiers move on the same frame as the rig. Modifier
stacks got much faster (linked duplicates, Solidify, unchanged stacks), and a heavy animated scene went from 17 to 55-72
frames per second. Opening that scene is faster too: the materials' textures are read together, and the first frame
dropped from 25-31 s to 10-17 s.

## Interface profiles {#interface-profiles}
@kind novo
Tlender can take the keys, mouse, names, menus and panels of another program (Blender, Maya, Unreal Engine, Cinema 4D,
Houdini, Source Filmmaker), switched from the selector at the top of the window. The Maya profile has the Shelf, Channel
Box, Hotbox, marking menus, Attribute Editor, separate pivots and construction history. Command search finds commands by
other programs' names, and Quick Setup asks which program you come from.

## Pose and motion {#motion}
@kind novo
Character definition with an automatic analyzer, a mapping screen, Retarget by roles, BVH, a skeleton library, Motion
Check, time locks, an editable trail, live face and body capture (VMC), Portuguese lip sync, pose correctives, weight
layers, voxel bind and a playback cache for rigs.

## Production {#production}
@kind novo
Shots and takes with a render queue that resumes where it stopped, the episode panel, references with namespaces and
command-line rendering (`--render`, `--queue`, `--shots`, `--bake`). Python scripts (with Python installed), the Text
Editor and the Python Console.

## Simulation and effects {#sim-vfx}
@kind novo
GPU whitewater, an FFT ocean with boat wakes, one-click VFX recipes, directed smoke (target shape and velocity brush),
fire as a light source, tearing cloth, crowds fleeing fire and water, GPU SDF colliders and gas flipbooks for games.

## Modeling and Geometry Nodes {#modeling}
@kind novo
Geometry Nodes with the Spreadsheet, Wrangle, repeat and simulation zones, and .blend round-trip. 3D Text, Loft, Spline
Wrap, studio deformers (Nonlinear, Cluster, Soft Mod, Delta Mush, Wire), Decimate, Remesh, Shrinkwrap, Lattice, sculpt
layers, Polypaint, the Lookdev tab and the Texture Graph.

## Files {#files}
@kind melhoria
Layered USD, MaterialX and OpenPBR; more complete Alembic and USD; Blender 2.7x .blend files and faster heavy .blend
files; export to the Rivora Engine (.rasset); After Effects and OpenTimelineIO.

## Render and color {#render}
@kind novo
ACES 1.3 and 2.0 views, Deep EXR, Cryptomatte, Principled BSDF thin film, the volume pass, simulation motion blur and
footage rolling shutter.

## Fixes {#fixes}
@kind correcao
Deleting the meta-rig after generating the rig no longer closes the program. The phone's "Typing:" strip no longer shows
on PC. Dragging over several checkboxes, the Text Editor after Run Script, undoing shape keys, Light Linking in Real-time
and the Compositor's alpha were fixed. The package carries the licenses of the libraries it uses in the `licenses`
folder.
