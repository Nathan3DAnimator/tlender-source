# Tlender 0.27
@date 2026-11-14
@summary Any kind of material with a library and layers, new shaders (Toon, Metallic, Refraction, thin film, dispersion), several scenes per file, portals between scenes and MCP to connect Tlender to an AI.

These are the release notes for version 0.27: fuller, easier materials, several scenes in one file with portals between
them, and the connection to AI assistants.

## New shaders {#shaders}
@kind novo
Toon BSDF, Metallic (with the F82 edge color or a truly physical metal) and Refraction. Glass gained anisotropy and thin
film (the rainbow of soap bubbles and coated lenses), Principled gained dispersion (the rainbow of diamonds), and the
Layer Shader stacks materials like MaterialX. They work in all three renderers, and scenes that do not use them do not
get slower.

## Material library {#mat-library}
@kind novo
Ready-made materials with thumbnails and search (metals, glass, skin, fabric, toon and more): one click puts the
material on the object or as a layer over the current material.

## Layered materials {#mat-layers}
@kind novo
Build a material as a stack of layers with masks, like in Substance: Tlender generates the nodes underneath, which stay
editable in the Shader Editor.

## Material parameters and instances {#mat-instances}
@kind novo
Expose the values that matter in a material and create instances of it: variations that follow the base material without
duplicating the nodes. Dragging an image into the editor creates the right texture node, and every input has a tip
explaining what it does.

## Several scenes per file {#scenes}
@kind novo
Create new scenes, copy the settings, make a Linked Copy (the same objects) or a Full Copy, and switch from the selector
at the top. The scene not in view computes nothing and takes no GPU memory, so it does not weigh. Each scene has its own
View Layers, and scenes go back and forth in .blend.

## Scene inside a scene {#scene-embed}
@kind novo
Embed one scene in another as an overlay (an interface on top), as a shadow catcher for compositing, or as an instance
with a transform.

## Portals between scenes {#portals}
@kind novo
A portal links two scenes through a surface of any shape that exists on both sides. Through the portal you see the other
scene in Ray Tracing, Render X and Realtime; an object crossing it shows cut on both sides, with no pop; and the
viewport camera passes from one scene to the other. For now, an object's physics does not keep simulating after it
crosses.

## AI connection (MCP) {#mcp}
@kind novo
In Preferences > AI, Tlender can take an AI assistant through MCP: it reads the scene, creates and edits objects and
materials, runs commands and renders to see the result. It comes off; it only accepts connections from the same
computer, with a key; you choose whether the AI only reads or also edits, and each of its actions goes into undo. An API
reference generated from the program itself helps the AI find the right command the first time.
