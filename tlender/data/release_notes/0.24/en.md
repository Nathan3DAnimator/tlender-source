# Tlender 0.24
@date 2026-11-13
@summary One-to-one .blend (drivers, hair, cameras and cuts), the Texture Graph live in materials, at 16 bits and on the GPU, texture Bake and "#frame" in any field.

These are the release notes of version 0.24: opening and saving Blender's .blend just like Blender, and the Texture Graph
straight in materials.

## .blend drivers just like Blender {#blend-drivers}
@kind melhoria
A Blender rig's drivers now all come in: those on the Armature data (Rigify's "rubber tweak"), bone Euler rotation, bone
hide, constraint mute and any constraint property, context variables, Use Self, up to 16 variables, the math functions of
expressions and the driver curve's modifiers. In a real scene with 370 drivers, all 370 come in and evaluate as in Blender
(146 did before). Export writes the same drivers and Blender reads them as valid.

## .blend hair strand by strand {#blend-hair}
@kind melhoria
Blender's particle hair comes out the same, strand by strand: Interpolated and Simple children, clump, roughness (random
and endpoint included), kink, twist, length, vertex groups and the Cycles radius. The new hair (Curves) with Interpolate
and Generate Hair Curves too. And Tlender now exports hair to the .blend, opening the same in Blender 4.0 to 5.3.

## .blend cameras and camera cuts {#blend-cameras}
@kind melhoria
Camera cuts (markers bound to cameras) come from any scene, cameras in excluded or linked collections included, and the
Sequencer's Scene strips with their own camera become shots. Cameras come complete: the 7 panoramic types, shift, sensor,
depth of field with a focus object or bone, Movie Clips and the tracking's Camera Solver, and the World's sky. All of it
round-trips through the .blend.

## The rest of the .blend one to one {#blend-rest}
@kind melhoria
Custom properties of every type come and go (strings, arrays, groups, links to other data), on objects, bones, meshes,
materials and armatures. Meshes bring every UV map, the attributes (colors and others) and custom normals; the Edge Split
modifier, constraints' Custom space, Array fitted to a curve and text blocks too. The import report says item by item what
was left out and why.

## The Texture Graph live in materials {#texgraph-live}
@kind novo
Every Output of a Texture Graph shows in the Image Texture node's image picker ("Texture Graphs" section): the material
uses the texture straight, without exporting, and changes with the graph. The graph's node values take keyframes and
drivers, so animated textures are possible.

## 16 bits and heavy graphs without stalls {#texgraph-16bit}
@kind novo
Graph textures and 16-bit PNGs reach the render with their 16 bits (they became 8 before). The graph runs on the GPU: an
animated 4096 graph plays at 60 frames per second; without a GPU it is made in the background and the viewport never
waits. The viewport size can be smaller than the render's (Automatic, up to 2048).

## Texture Bake {#texgraph-bake}
@kind novo
The Texture Graph's Bake... button writes the Outputs to files (16-bit PNG by default): static, from the current frame, or
animated, a looping image sequence. Materials that used the graph then use the files.

## Math and "#frame" in any field {#field-expressions}
@kind melhoria
Typing "#frame", "#sin(frame/10)" or another expression into any animatable field adds a driver to it, as in Blender
(before, only the transform fields). Math ("30+20", "1m + 30cm") still works in every field.
