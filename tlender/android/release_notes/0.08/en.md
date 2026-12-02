# Tlender Mobile 0.08
@date 2026-11-13
@summary One-to-one .blend (drivers, hair, cameras and cuts), the Texture Graph live in materials, at 16 bits, texture Bake and "#frame" in any field.

These are the release notes of Tlender Mobile 0.08: the PC's 0.24 news, with the same code.

## Blender's .blend one to one {#blend}
@kind melhoria
Opening and saving the .blend matches Blender: every driver of a rig (those on the Armature data, bone Euler rotation,
bone hide, constraint properties, context variables), particle hair strand by strand and the new hair (Curves), camera
cuts from any scene and the Sequencer's Scene strips, complete cameras (panoramic, depth of field, Movie Clips and Camera
Solver), custom properties of every type, every UV map, attributes and custom normals. Hair is now exported to the .blend
too.

## The Texture Graph live in materials, at 16 bits {#texgraph}
@kind novo
Every Output of a Texture Graph shows in the Image Texture node's image picker: the material uses the texture straight,
without exporting, and changes with the graph, which can be animated with keyframes and drivers. Graph textures and 16-bit
PNGs reach the render with their 16 bits, and the graph is made without freezing the screen.

## Texture Bake {#texgraph-bake}
@kind novo
The Texture Graph's Bake... button writes the Outputs to 16-bit PNG files: static or animated in a loop.

## "#frame" in any field {#field-expressions}
@kind melhoria
Typing "#frame" or another expression into any animatable field adds a driver to it, as in Blender.
