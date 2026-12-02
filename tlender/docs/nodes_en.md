# Tlender node reference (English). Format in src/docs_nodes.h.
# Each node: @node <idname>, a paragraph of what it does, in/out/prop for the sockets that need explaining, tips (-),
# notes (>) and an @example (Node:output > Node:input; ...). Sockets without their own line use the "@node *" ones.
# The keys (socket names, property labels) are the same in the three languages: properties go by their Portuguese label.

@node *
in Vector: The coordinates where the node is read. Unlinked: the object's Generated coordinates (procedural textures) or the UV map (images).
in Normal: The normal used for shading. Unlinked, the surface normal; link a Normal Map or a Bump for detail.
in Tangent: The direction of the anisotropy on the surface. Unlinked, the surface tangent (from the UVs).
in Color: The color.
in Roughness: The roughness: 0 is mirror smooth, 1 is matte.
in IOR: The index of refraction (glass 1.5; water 1.333; diamond 2.42).
in Fac: The factor: 0 changes nothing, 1 applies the whole effect.
in Factor: The factor: 0 changes nothing, 1 applies the whole effect.
in Strength: The strength.
in Scale: The scale of the pattern: higher values make the pattern smaller and more repeated.
in Density: The density of the medium: higher values make the volume more opaque.
in Anisotropy: The direction of the scattering: negative scatters backward, 0 evenly, positive forward.
in Distortion: Warps the coordinates with noise before reading the pattern.
in Detail: How many layers (octaves) of fine detail are added.
in Randomness: How far the cells move away from a regular grid (0 = grid, 1 = random).
in Bump: Strength of the bump the material makes by itself.
in Wetness: Wetness: darkens the color, makes the surface smooth with a water sheen.
in Time: The animation time: link a key or a driver to animate.
in Shader: A shader (BSDF, emission or volume).
in Shader_001: The second shader.
in Image: The input image.
in Alpha: The alpha (opacity): 0 transparent, 1 opaque.
in Mask: The mask: where the effect applies (1) or not (0).
in Value: The input value.
in X: The X component.
in Y: The Y component.
in Z: The Z component.
in Emission Strength: The strength of the emitted light.
in Emission Color: The color of the emitted light.
in Absorption Color: The color absorbed by the medium (light going through loses this color).
in Temperature: The temperature in Kelvin.
in Pose: The incoming pose (from a clip, blend or another pose node).
in Alfa: How much the node counts: 0 leaves the incoming pose as it is, 1 applies the whole effect.
in Interpolation: How pixels are read after transforming: Nearest (blocks), Bilinear (smooth), Bicubic (sharper) or Anisotropic.
in Extension X: What shows outside the image horizontally: Clip (transparent), Extend (repeats the edge) or Repeat (tiles).
in Extension Y: What shows outside the image vertically: Clip, Extend or Repeat.
in Sun Position: The position of the sun in the image (0 to 1 in X and Y).
in Size: The size of the effect.
in Type: The kind of operation (the options are below).
out BSDF: The surface shader: link it to the Material Output's Surface or to a Mix/Add Shader.
out Volume: The volume shader: link it to the Material Output's Volume input.
out Color: The resulting color.
out Fac: The resulting value (usually 0 to 1), good for masks and for the Color Ramp.
out Vector: The resulting vector.
out Value: The resulting value.
out Result: The result.
out Image: The resulting image.
out Alpha: The resulting alpha (opacity).
out Normal: The resulting normal: link it to a shader's Normal input.
out Height: The height of the pattern: link it to a Bump or to Displacement.
out Random: A random number from 0 to 1 per cell (or per element), to vary color or size.
out Distance: The distance to the nearest point or edge.
out Mask: The resulting mask (0 to 1).
out Pose: The computed pose, for another pose node or for the Output Pose.
prop Distribuição: The microfacet model: Multiscatter GGX keeps the energy on rough surfaces (no darkening), GGX is the classic one.
prop Interpolação: How the points between samples are computed.
prop Extensão: What happens outside the range.
prop Emissão: What the material's emission does: Lights the Scene (as in Blender, the surface is a light), Only Seen (seen by the camera and in reflections, lighting nothing) or Only Seen, with Shadows (and the lights' shadows darken it: the footage of Cutout on Camera).
prop Espaço de cor: sRGB for colors (photos, color textures); Non-Color for data (normals, roughness, masks).
prop Tipo: The node's type (the options are next to it).
prop Modo: The color space or the operating mode.
prop Operação: The operation computed (the options are next to it).
prop Limitar: Clamps the result between 0 and 1.
prop Espaço: The space the vectors are in.
prop Eixo: The axis the pattern stretches along.
prop Inverter: Inverts the direction of the effect.

# ---------------------------------------------------------------- Shader: Input

@node ShaderNodeTexCoord
@tags coordinates uv generated object camera window reflection mapping
Gives the coordinates of the shaded point in several spaces, to link into textures' Vector (almost always through a Mapping).
out Generated: Coordinates from 0 to 1 inside the object's box (undeformed): the default of procedural textures.
out Normal: The normal in object space.
out UV: The mesh's UV map (the default of images).
out Object: The position in object space (in meters): the texture follows the object and does not stretch with the box.
out Camera: The position in camera space.
out Window: The position on screen (0 to 1), for effects pinned to the image.
out Reflection: The reflected direction, for fake environment maps.
@example ShaderNodeTexCoord:Object > ShaderNodeTexNoise:Vector; ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeNewGeometry
@tags geometry position normal tangent incoming backfacing
Gives geometric data of the shaded point in world space.
out Position: The position of the point in the world.
out Normal: The shading normal (smooth or flat).
out Tangent: The surface tangent.
out True Normal: The triangle's geometric normal, without smoothing.
out Incoming: The direction the ray comes from (toward the camera, for camera rays).
out Backfacing: 1 when the ray hits the back face, 0 on the front: good for two-sided materials.
out Pointiness: how pointed the surface is: 0.5 where flat, more on edges that stick out, less in inner corners (as in Cycles; computed per vertex, so the mesh needs vertices where the wear shows). Through a Color Ramp it makes edge wear.
@example ShaderNodeNewGeometry:Backfacing > ShaderNodeMixShader:Fac; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader_001

@node ShaderNodeObjectInfo
@tags object info random index location color
Gives data of the object the material belongs to: vary the color of copies sharing a material with Random.
out Location: The object's origin in the world.
out Color: The object's color (Properties > Object > Viewport Display); on a particle, its color.
out Object Index: The object's index (pass index).
out Random: A number from 0 to 1, different per object and fixed over the frames.
@example ShaderNodeObjectInfo:Random > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeLightPath
@tags light path ray camera shadow diffuse depth tricks
Tells which kind of ray is shading the point (1 yes, 0 no), for tricks like a light invisible to the camera or glass that lets the shadow through.
out Is Camera Ray: 1 for rays leaving the camera (what is seen directly).
out Is Shadow Ray: 1 for shadow rays (checking whether the light arrives).
out Is Diffuse Ray: 1 after a diffuse bounce.
out Is Glossy Ray: 1 after a glossy bounce (reflections).
out Is Singular Ray: 1 after a perfectly smooth bounce (mirror, smooth glass).
out Is Reflection Ray: 1 after a reflection.
out Is Transmission Ray: 1 after going through a surface (glass).
out Ray Length: The length of the ray up to this point (thickness inside glass, for example).
out Ray Depth: How many bounces the path made.
out Diffuse Depth: How many diffuse bounces.
out Glossy Depth: How many glossy bounces.
out Transparent Depth: How many transparent surfaces it went through.
out Transmission Depth: How many transmissions (glass) it went through.
@example ShaderNodeLightPath:Is Camera Ray > ShaderNodeMixShader:Fac; ShaderNodeBsdfTransparent:BSDF > ShaderNodeMixShader:Shader; ShaderNodeEmission:Emission > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeFresnel
@tags fresnel edge angle reflection
Gives the fraction of light a dielectric reflects at the viewing angle (0 facing, up to 1 at the edges): mix glass or gloss by hand.
in IOR: The index of refraction giving the curve.
out Fac: The Fresnel reflectance at the viewing angle.
@example ShaderNodeFresnel:Fac > ShaderNodeMixShader:Fac; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfAnisotropic:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeLayerWeight
@tags layer weight fresnel facing edge rim
Gives factors that depend on the viewing angle, for layered materials (varnish, rim effects).
in Blend: Shifts the curve: higher values make the edge wider.
out Fresnel: A Fresnel with Blend in place of the IOR.
out Facing: 0 looking straight at it, 1 grazing: good for rim light.
@example ShaderNodeLayerWeight:Facing > ShaderNodeMixShader:Fac; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeMixShader:Shader; ShaderNodeEmission:Emission > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeRGB
@tags color constant rgb
A constant color, picked in the node itself, to link into several inputs at once.
out Color: The picked color.
@example ShaderNodeRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeValue
@tags value number constant
A constant number, edited in the node, to link into several inputs (one control for several textures).
out Value: The chosen number.
@example ShaderNodeValue:Value > ShaderNodeTexNoise:Scale; ShaderNodeTexNoise:Fac > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeUVMap
@tags uv map coordinates
Gives the coordinates of the mesh's UV map (Tlender has one UV map per mesh).
out UV: The UV coordinates.
@example ShaderNodeUVMap:UV > ShaderNodeTexChecker:Vector; ShaderNodeTexChecker:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeAttribute
@tags attribute wetness foam velocity age vertex group simulation
Reads a mesh attribute by name (the ones simulations write: wetness, foam, velocity, age, depth...), a vertex group, or the UV map. A missing attribute reads zero.
prop Fonte: By name (the field under the node) or the UV map.
out Color: The attribute as a color.
out Vector: The attribute as a vector.
out Fac: The attribute as a number (the average of a color).
out Alpha: The attribute's alpha (1 when it has none).
- On a Volume object, the same node reads a grid by name (density, temperature, flame...).
@example ShaderNodeAttribute:Fac > TlShaderNodeWetness:Wetness; TlShaderNodeWetness:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeWetness:Roughness > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVertexColor
@tags color attribute vertex color
Reads a color attribute of the mesh by name (empty: the first color attribute).
out Color: The attribute's color.
out Alpha: The attribute's alpha.
@example ShaderNodeVertexColor:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeAmbientOcclusion
@tags ambient occlusion ao dirt corners
In Blender it computes ambient occlusion with rays. In Tlender it is an approximation: AO is always 1 and the color goes through as it is.
prop Interior: Measures the occlusion inside the surface (Blender uses it for thin objects).
prop Só local: Only the object itself occludes.
in Color: The color that comes out multiplied by the occlusion.
in Distance: How far the rays look for obstacles.
out Color: The input color times the occlusion.
out AO: The occlusion: 1 open, 0 closed.
@example ShaderNodeAmbientOcclusion:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBevel
@tags bevel rounded edges
In Blender it rounds sharp edges in the shading. In Tlender the normal goes through as it is (use the Bevel modifier on the geometry).
in Radius: The rounding radius.
out Normal: The rounded normal.
@example ShaderNodeBevel:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeWireframe
@tags wireframe edges
In Blender it gives 1 near the triangles' edges. In Tlender it always gives 0.
prop Tamanho em pixels: The width in screen pixels, not in world units.
in Size: The line width.
out Fac: 1 on the edges, 0 elsewhere.
@example ShaderNodeWireframe:Fac > ShaderNodeMixShader:Fac; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeEmission:Emission > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeHairInfo
@tags hair strand root tip intercept curves info
Gives data of the shaded hair strand: vary the color from root to tip and between strands.
out Is Strand: 1 on hair strands, 0 on surfaces.
out Intercept: The position along the strand: 0 at the root, 1 at the tip.
out Length: The strand's length.
out Thickness: The strand's thickness at the point.
out Tangent Normal: The strand's normal facing the camera.
out Random: A number from 0 to 1 per strand.
out Root UV: The UV of the surface where the strand grows (read the skin texture at the root).
out Surface Color: The color of the surface's material at the root (the hair's Surface Color mode).
@example ShaderNodeHairInfo:Intercept > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfHairPrincipled:Color; ShaderNodeBsdfHairPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeParticleInfo
@tags particle age lifetime velocity index color
Gives data of the particle being drawn (spheres and instanced objects): the color by age, for example.
out Index: The particle's number.
out Random: A number from 0 to 1 per particle.
out Age: The age in frames.
out Lifetime: The lifetime in frames (Age / Lifetime goes from 0 to 1).
out Location: The particle's position.
out Size: The particle's size.
out Velocity: The velocity.
out Angular Velocity: The rotation speed.
out Color: The color of the Color over Life module (else the object's).
@example ShaderNodeParticleInfo:Color > ShaderNodeEmission:Color; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVolumeInfo
@tags volume smoke fire density temperature flame grid
Reads the grids of a Volume object (a smoke simulation or a VDB file).
out Color: The smoke color grid.
out Density: The density.
out Flame: The flame (0 to 1).
out Temperature: The temperature.
@example ShaderNodeVolumeInfo:Density > ShaderNodeVolumePrincipled:Density; ShaderNodeVolumePrincipled:Volume > ShaderNodeOutputMaterial:Volume

# ---------------------------------------------------------------- Shader: Shader

@node ShaderNodeBsdfPrincipled
@tags principled pbr material metal plastic glass skin subsurface coat varnish emission
The general purpose shader, the same as Blender 4.x/5.x: a physical layered material (diffuse or metallic base, specular, transmission, subsurface, coat, sheen and emission) that covers almost every real material with few controls.
in Base Color: The surface color (diffuse on dielectrics, the reflection color on metals).
in Metallic: 0 = dielectric (plastic, wood, skin), 1 = metal. Values in between only at transitions (rust, dirt).
in Roughness: The roughness of the reflection: 0 mirror, 0.5 satin plastic, 1 matte.
in IOR: The dielectric's index of refraction (the facing reflection and the transmission's refraction).
in Alpha: The opacity: 0 makes the surface invisible (leaf cut-outs, hair cards).
in Diffuse Roughness: The diffuse roughness (Oren-Nayar): makes materials like clay and cloth flatter when facing.
in Subsurface Weight: How much light enters and scatters inside (skin, wax, marble, milk).
in Subsurface Radius: How far the light travels inside, per channel (red farther in skin).
in Subsurface Scale: Multiplies the radius: the scattering size in meters.
in Subsurface IOR: The index of refraction of the subsurface layer.
in Subsurface Anisotropy: The direction of the scattering inside the material.
in Specular IOR Level: Adjusts the strength of dielectric reflections (0.5 = the physical IOR; 0 removes the reflection).
in Specular Tint: Tints the dielectric reflection (artistic effects; physically it is white).
in Anisotropic: Stretches the reflection in one direction (brushed metal, hair).
in Anisotropic Rotation: Rotates the anisotropy direction (0 to 1 = one turn).
in Transmission Weight: How much light goes through as glass: 1 with Roughness 0 is clear glass.
in Coat Weight: A varnish layer on top (car paint, varnished wood).
in Coat Roughness: The varnish's roughness.
in Coat IOR: The varnish's index of refraction.
in Coat Tint: The varnish's color (tints what is below).
in Coat Normal: The varnish's normal (a bump only on the top layer).
in Sheen Weight: A velvety sheen at the edges (cloth, peach).
in Sheen Roughness: The width of the sheen.
in Sheen Tint: The color of the sheen.
in Emission Color: The color of the light the surface emits.
in Emission Strength: The emission strength (0 off; 1 = the emitted color as it is). The surface becomes a light and lights the scene.
in Thin Film Thickness: The thickness of a thin film in nanometers (soap bubble, oil): iridescent colors.
in Thin Film IOR: The film's index of refraction.
in Transmission Dispersion Scale: How much the transmission splits the colors (0 = none, 1 = the Abbe number as is): prism rainbows and a diamond's fire.
in Transmission Dispersion Abbe Number: The material's Abbe number: lower = more dispersion (diamond 55, common glass 50 to 60, flint glass 30, plastics 30 to 50).
- For metal: Metallic 1 and the color in Base Color. For glass: Transmission 1 and Roughness 0.
- Data textures (roughness, metallic) use the Non-Color color space.
prop Método da subsuperfície: How light travels inside: Random Walk (the default: follows the light inside the mesh), Random Walk (Skin) (for skin, uses the Subsurface IOR) or Christensen-Burley (shorter, softer scattering).
prop Método da subsuperfície: Random Walk (the default, accurate), Random Walk (Skin) (for skin: uses the Subsurface IOR) or Christensen-Burley (faster, softer).
@example ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeTexNoise:Fac > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfDiffuse
@tags diffuse lambert oren nayar matte
Pure diffuse reflection (Lambert; Oren-Nayar with roughness): fully matte surfaces like chalk or paper.
in Roughness: 0 is Lambert; above that, Oren-Nayar (flatter when facing, like clay).
@example ShaderNodeBsdfDiffuse:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfAnisotropic
@tags glossy mirror metal reflection anisotropic
Specular reflection (GGX): mirrors and metals on its own; mixed, the gloss layer of other materials.
in Anisotropy: Stretches the reflection along the tangent (brushed metal).
in Rotation: Rotates the anisotropy direction.
@example ShaderNodeBsdfAnisotropic:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfGlass
@tags glass refraction transparent water
Glass: reflects and refracts by the Fresnel, with the color tinting what goes through.
in Color: The glass color (multiplies the reflected and refracted light).
in Anisotropy: Stretches the highlight and the refraction blur along the tangent (brushed glass, scratched plastic).
in Rotation: Rotates the direction of the anisotropy.
in Thin Film Thickness: The thickness of a thin film over the glass, in nanometers: iridescent colors in the reflection.
in Thin Film IOR: The film's index of refraction.
@example ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfRefraction
@tags refraction glass lens water transmission
Only the refracted part of glass, without reflection or Fresnel: light passes whole, tinted by the color. Mix it with a Glossy through a Fresnel to build your own glass.
in Color: The color that tints the light passing through.
@example ShaderNodeBsdfRefraction:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfToon
@tags toon cartoon anime cel npr stylized
Cartoon shading: the light inside a cone is flat and cuts sharply at its edge (or softly, with Smooth). Diffuse for the shadow bands, Glossy for a blob-shaped highlight.
in Color: The color of the lit band.
in Size: The size of the light cone (1 = 90 degrees): bigger = more lit area (Diffuse) or a bigger highlight (Glossy).
in Smooth: The width of the transition between light and shadow (0 = a sharp cut).
prop Componente: Diffuse (the light around the normal) or Glossy (around the reflection).
- For an anime look, add a Toon Diffuse of Size 0.5 to a Toon Glossy of Size 0.05 and use simple lights.
@example ShaderNodeBsdfToon:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfMetallic
@tags metal metallic gold copper silver aluminium conductor
A real metal: it reflects with a conductor's Fresnel. F82 Tint uses the color facing you and the edge color; Physical Conductor uses the metal's measured IOR and extinction (n and k tables).
in Base Color: The metal's color seen head-on (F82 Tint).
in Edge Tint: The metal's color seen at a grazing angle, near the edge (F82 Tint).
in IOR: The real part of the complex index of refraction, per R, G, B channel (Physical Conductor).
in Extinction: The imaginary part (k) of the index, per channel (Physical Conductor): how much the metal absorbs.
in Anisotropy: Stretches the highlight along the tangent (brushed metal).
in Rotation: Rotates the direction of the anisotropy.
in Thin Film Thickness: The thickness of a film over the metal, in nanometers (it does not change the metal yet: see the engine note).
in Thin Film IOR: The film's index of refraction.
prop Fresnel: F82 Tint (colors) or Physical Conductor (IOR and extinction).
@example ShaderNodeBsdfMetallic:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeLayer
@tags layer coat varnish stack materialx
Puts one shader over another as a real layer: the bottom one only gets the light the top one lets through, with no extra energy. A Glossy or a Sheen on top becomes a varnish or velvet over any material; an opaque shader on top covers the bottom one where Coverage says.
in Coverage: Where the top layer exists (0 = only the bottom, 1 = the whole layer). Plug a mask for scratches, dust or peeling paint.
in Top: The top shader (varnish, sheen, film or another material).
in Bottom: The bottom shader, darkened by what the top one reflects.
out Shader: The stacked material (plug it into the Material Output or another layer).
- Unlike Mix Shader, which splits the surface between two materials, a layer stacks them: varnish over wood, wax over skin, dust over metal.
@example ShaderNodeBsdfAnisotropic:BSDF > TlShaderNodeLayer:Top; ShaderNodeBsdfDiffuse:BSDF > TlShaderNodeLayer:Bottom; TlShaderNodeLayer:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfTranslucent
@tags translucent leaf paper lampshade
Diffuse light going through the surface (leaves, paper, lampshades): the lit back side shows on the front.
@example ShaderNodeBsdfTranslucent:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfTransparent
@tags transparent invisible cutout alpha
Lets light through without bending it, tinted by the color: white is invisible. Mix with another shader by a mask for cut-outs.
in Color: The color that filters the light (white = fully transparent).
@example ShaderNodeTexChecker:Fac > ShaderNodeMixShader:Fac; ShaderNodeBsdfTransparent:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfSheen
@tags sheen velvet cloth
The velvety sheen of microfibers (velvet, dust): light scattered at the edges. Add it to a diffuse base.
in Roughness: The width of the sheen at the edges.
@example ShaderNodeBsdfSheen:BSDF > ShaderNodeAddShader:Shader_001; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeAddShader:Shader; ShaderNodeAddShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeEmission
@tags emission light glow neon lamp
Makes the surface emit light: the mesh becomes a light that lights the scene (with light sampling, as in Cycles).
in Strength: The strength: 1 shows the color as it is; above that it glows and lights more.
out Emission: The emission shader.
@example ShaderNodeBlackbody:Color > ShaderNodeEmission:Color; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeMixShader
@tags mix shader mask combine
Mixes two shaders by the factor: 0 only the first, 1 only the second. The total energy is kept.
in Fac: How much of the second shader: link a mask (texture, Fresnel, Layer Weight).
in Shader: The shader used where the factor is 0.
in Shader_001: The shader used where the factor is 1.
out Shader: The mix.
@example ShaderNodeLayerWeight:Fresnel > ShaderNodeMixShader:Fac; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfAnisotropic:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeAddShader
@tags add shader sum
Adds two shaders: the light of both together (can go above 1: use it to add emission to a material).
in Shader: The first shader.
in Shader_001: The second shader.
out Shader: The sum.
@example ShaderNodeBsdfDiffuse:BSDF > ShaderNodeAddShader:Shader; ShaderNodeEmission:Emission > ShaderNodeAddShader:Shader_001; ShaderNodeAddShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVolumePrincipled
@tags volume principled smoke fog fire blackbody
The general purpose volume: scattering, absorption, emission and the blackbody glow (fire) in one node, for smoke and fog.
in Color: The scattering color (the color of lit smoke).
in Density: How much medium per meter: 1 is a thick fog; link the density grid of a Volume object.
in Blackbody Intensity: How much of the temperature becomes blackbody light (fire).
in Blackbody Tint: Tints the blackbody light.
in Temperature: The blackbody temperature in Kelvin (1000 dark orange, 6500 white).
@example ShaderNodeVolumePrincipled:Volume > ShaderNodeOutputMaterial:Volume

@node ShaderNodeVolumeAbsorption
@tags absorption volume colored glass liquid
A medium that only absorbs light (no scattering): liquids and thick colored glass. Use it with a glass on the Surface.
in Color: The color left after the absorption.
@example ShaderNodeVolumeAbsorption:Volume > ShaderNodeOutputMaterial:Volume; ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVolumeScatter
@tags scatter volume fog mist
A medium that scatters light (fog, dust, clouds): light beams become visible.
in Color: The color of the scattered light.
@example ShaderNodeVolumeScatter:Volume > ShaderNodeOutputMaterial:Volume

@node ShaderNodeBsdfHairPrincipled
@tags hair principled chiang huang melanin fur
The physical hair and fur shader (Cycles' Chiang and Huang models): reflection, transmission and secondary reflection along the strand.
prop Modelo: Chiang (round fiber, the classic) or Huang (elliptical fiber, with the near field; good for animal fur).
prop Parametrização: How the color is set: Direct Coloring (the Color), Melanin Concentration (natural hair) or Absorption Coefficient.
in Color: The hair color (with direct coloring).
in Melanin: How much melanin: 0 platinum blonde, 0.5 light brown, 1 black.
in Melanin Redness: The share of pheomelanin: makes the hair red.
in Tint: A color applied on top (dyed hair).
in Absorption Coefficient: The absorption per channel (with the absorption parametrization).
in Aspect Ratio: The ratio of the elliptical cross section (Huang): 1 is round.
in Roughness: The roughness along the strand (the spread of the highlights).
in Radial Roughness: The roughness around the strand.
in Coat: A coat that makes fur shinier (animal fur).
in IOR: The fiber's index of refraction (1.55 for human hair).
in Offset: The tilt of the cuticles: shifts the highlights along the strand.
in Random Color: Melanin variation between strands.
in Random Roughness: Roughness variation between strands.
in Random: The per-strand random number (unlinked, the strand's own).
in R lobe: The strength of the primary reflection (the white highlight).
in TT lobe: The strength of the transmission (light going through the strand).
in TRT lobe: The strength of the secondary reflection (the colored highlight).
@example ShaderNodeBsdfHairPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfHair
@tags hair kajiya simple
The simple hair shader (Blender's Kajiya-Kay): reflection or transmission along the strand, cheaper and less physical.
prop Componente: Reflection (the strand's highlight) or Transmission (light going through).
in Offset: Shifts the highlight along the strand.
in RoughnessU: The roughness along the strand.
in RoughnessV: The roughness around the strand.
in Tangent: The strand's direction (unlinked: the strand's own).
@example ShaderNodeBsdfHair:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBsdfHairToon
@tags hair toon anime stylized cel bands highlight ring
Stylized hair (anime, cel shading), Tlender's own: color bands from root to tip, two ring highlights shifted along the strand and a lit rim.
in Root Color: The color at the root.
in Tip Color: The color at the tip.
in Gradient: How fast the color goes from root to tip.
in Bands: How many light and shadow bands (cel shading).
in Softness: The softness between the bands.
in Highlight Color: The color of the main highlight (the ring).
in Highlight Shift: Shifts the ring along the strand.
in Highlight Width: The width of the ring.
in Secondary Color: The color of the second highlight.
in Secondary Shift: Shifts the second highlight.
in Secondary Width: The width of the second highlight.
in Rim Color: The color of the lit rim.
in Rim Strength: The strength of the rim.
in Rim Width: The width of the rim.
> Tlender only: it does not go to .blend files.
@example ShaderNodeHairInfo:Random > TlShaderNodeBsdfHairToon:Gradient; TlShaderNodeBsdfHairToon:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeVolumeFire
@tags fire flame volume smoke blackbody
Tlender's fire volume: smoke density and color and the flame by temperature (blackbody), reading a Volume object's grids.
prop Cor do fogo: The flame's palette: Natural, Hot, Explosion, Blue, Green or Purple.
in Smoke Color: The smoke color.
in Flame Strength: The strength of the flame's light.
in Flame Tint: Tints the flame.
in Temperature Min: The temperature where the flame starts (dark).
in Temperature Max: The temperature of the brightest flame.
in Smoke Glow: The glow of hot smoke near the fire.
> Tlender only: it does not go to .blend files.
in Smoke Shadow: How much the smoke darkens and casts shadow (gray absorption by density); 0 keeps the smoke light only.
in Smoke Ambient: The smoke's own light, in its color: shows the smoke in dark scenes.
in Smoke From Heat: Turns hot air into smoke above the flames (the temperature grid adds density).
@example TlShaderNodeVolumeFire:Volume > ShaderNodeOutputMaterial:Volume

@node TlShaderNodeVolumeSmoke
@tags smoke volume steam cloud
Tlender's smoke volume: the same controls as Fire, set for smoke without flame (steam, chimney).
prop Cor do fogo: The palette if the smoke has a flame.
in Smoke Color: The smoke color.
in Flame Strength: The flame strength (0 for smoke).
in Flame Tint: Tints the flame.
in Temperature Min: The temperature where the flame starts.
in Temperature Max: The temperature of the brightest flame.
in Smoke Glow: The glow of hot smoke.
> Tlender only: it does not go to .blend files.
in Smoke Shadow: How much the smoke darkens and casts shadow (gray absorption by density); 0 keeps the smoke light only.
in Smoke Ambient: The smoke's own light, in its color: shows the smoke in dark scenes.
in Smoke From Heat: Turns hot air into smoke (the temperature grid adds density).
@example TlShaderNodeVolumeSmoke:Volume > ShaderNodeOutputMaterial:Volume

@node TlShaderNodeVolumeExplosion
@tags explosion volume fire smoke
Tlender's explosion volume: dark, dense smoke and a strong, hot flame.
prop Cor do fogo: The flame's palette (Explosion by default).
in Smoke Color: The smoke color.
in Flame Strength: The flame strength.
in Flame Tint: Tints the flame.
in Temperature Min: The temperature where the flame starts.
in Temperature Max: The temperature of the brightest flame.
in Smoke Glow: The glow of hot smoke.
> Tlender only: it does not go to .blend files.
in Smoke Shadow: How much the smoke darkens and casts shadow (gray absorption by density); 0 keeps the smoke light only.
in Smoke Ambient: The smoke's own light, in its color: shows the smoke in dark scenes.
in Smoke From Heat: Turns hot air into smoke above the fireball (the temperature grid adds density).
@example TlShaderNodeVolumeExplosion:Volume > ShaderNodeOutputMaterial:Volume

# ---------------------------------------------------------------- Shader: Texture

@node ShaderNodeTexImage
@tags image texture png jpg exr photo map udim video
Reads an image (PNG, JPEG, EXR, HDR, video, sequence or UDIM) at the coordinates, usually the UV map.
prop Interpolação: Linear (smooth between pixels) or Closest (hard pixels, for pixel art).
prop Extensão: Outside the 0–1 square: Repeat (tiles), Extend (repeats the edge), Clip (transparent) or Mirror.
prop Modo do alfa: How the file's alpha is handled: Straight, Premultiplied, Channel Packed (the alpha is data) or None.
in Vector: The image's coordinates; unlinked, the UV map.
out Color: The pixel's color.
out Alpha: The pixel's alpha.
- The image field has the arrow with the scene's images, New and Open.
- Normal maps, roughness and masks: Non-Color color space.
@example ShaderNodeTexCoord:UV > ShaderNodeMapping:Vector; ShaderNodeMapping:Vector > ShaderNodeTexImage:Vector; ShaderNodeTexImage:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexEnvironment
@tags environment hdri world sky panorama equirectangular
Reads a panoramic image (HDRI) by direction: the sky and the light of the World.
prop Interpolação: Linear, Closest, Cubic or Smart (the last two read as Linear).
prop Projeção: Equirectangular (latitude-longitude, the common one) or Mirror Ball.
in Vector: The direction; unlinked, the one of the ray that left the scene. Rotate the sky with a Mapping.
out Color: The color in the direction.
out Alpha: The alpha in the direction.
@example ShaderNodeTexEnvironment:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node ShaderNodeTexNoise
@tags noise perlin fbm clouds dirt procedural
Fractal Perlin noise: smooth, organic variation for dirt, clouds, roughness and to warp other textures.
prop Normalizar: Keeps the result between 0 and 1 with any Detail.
in Detail: How many octaves: 0 is a smooth noise, 15 has fine detail.
in Roughness: How much each fine octave weighs: higher makes the noise grainier.
in Lacunarity: How much the scale grows from one octave to the next.
in Distortion: Warps the noise with another noise (liquid, marble look).
out Fac: The noise in gray.
out Color: Independent noise per channel (color).
prop Dimensões: How many dimensions the noise is read in: 1D (W only), 2D (X and Y), 3D (the default) or 4D (the vector and W).
in W: The fourth coordinate (1D and 4D): animating W makes the noise change in place, without sliding over the surface.
in Offset: Shifts the ridge level in the Hybrid Multifractal, Ridged Multifractal and Hetero Terrain types.
in Gain: The octave gain in Hybrid and Ridged Multifractal: higher makes the fine detail stronger.
@example ShaderNodeTexNoise:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexVoronoi
@tags voronoi cells worley stones scales
Voronoi (Worley) cells: the distance to the nearest cell, with a color and a position per cell. Stones, scales, cracks, bubbles.
prop Característica: F1 (the nearest cell) or F2 (the second nearest: edges between cells).
prop Métrica: How the distance is measured: Euclidean (round), Manhattan (diamonds) or Chebychev (squares).
out Distance: The distance to the cell's point: 0 at the center.
out Color: A random color per cell.
out Position: The position of the cell's point.
@example ShaderNodeTexVoronoi:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexChecker
@tags checker checkerboard test
A two-color checkerboard, to test UVs and scales.
in Color1: The color of one kind of square.
in Color2: The color of the other.
out Color: The checker's color.
out Fac: 1 on one kind of square, 0 on the other (a mask).
@example ShaderNodeTexChecker:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexGradient
@tags gradient ramp radial spherical
A gradient from 0 to 1 along the coordinates (linear, radial, spherical...), for gradients and masks.
prop Tipo: The shape: Linear, Quadratic, Easing, Diagonal, Spherical, Quadratic Sphere or Radial.
out Color: The gradient in gray.
out Fac: The gradient (0 to 1).
@example ShaderNodeTexGradient:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexWave
@tags wave bands rings wood stripes
Sine bands or rings, with noise distortion: wood, stripes, waves.
prop Tipo: Bands (straight) or Rings (circles).
prop Direção: The axis of the bands or rings.
prop Perfil: The wave shape: Sine, Saw or Triangle.
in Detail Scale: The scale of the distortion noise.
in Detail Roughness: The roughness of the distortion noise.
in Phase Offset: Shifts the waves (animate it to make them move).
out Color: The waves in gray.
out Fac: The waves (0 to 1).
@example ShaderNodeTexWave:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexWhiteNoise
@tags white noise random per face
A random number per input point, with no continuity: with per-cell or per-object coordinates it becomes a random color per element.
out Value: A number from 0 to 1.
out Color: A random color.
@example ShaderNodeObjectInfo:Location > ShaderNodeTexWhiteNoise:Vector; ShaderNodeTexWhiteNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexBrick
@tags brick wall masonry mortar
Bricks with mortar and offset rows, like Blender's.
prop Frequência do deslocamento: Every how many rows the offset repeats.
prop Frequência do achatamento: Every how many rows the squash repeats.
in Color1: One brick color.
in Color2: The other color (each brick is between the two).
in Mortar: The mortar color.
in Mortar Size: The mortar width.
in Mortar Smooth: Softens the edge between brick and mortar.
in Bias: Pulls the bricks' color toward Color 1 (negative) or Color 2 (positive).
in Brick Width: The brick width.
in Row Height: The row height.
in Offset: The rows' offset (0.5 = half a brick).
in Squash: Squashes the bricks of the rows picked by the frequency.
out Color: The color of bricks and mortar.
out Fac: 1 on the mortar, 0 on the bricks (a mask).
@example ShaderNodeTexBrick:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexMagic
@tags magic psychedelic interference
A psychedelic interference pattern (Blender's Magic): printed fabric, abstract effects.
prop Profundidade: How many iterations: more gives a more complex pattern.
out Color: The pattern's color.
out Fac: The pattern in gray.
@example ShaderNodeTexMagic:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexWeave
@tags weave fabric threads warp twill satin plain
A fabric weave (Tlender's): round threads going over and under, with twisted fibers and a color per thread.
prop Padrão da trama: Plain (one over one), Twill (diagonal, denim), Satin (long floats, sheen) or Basket.
in Scale: How many threads per UV unit.
in Thread Width: The thread width (the rest is gap).
in Warp Color: The color of the warp threads (lengthwise).
in Weft Color: The color of the weft threads (crosswise).
in Fibers: The twisted fibers inside the thread.
in Randomness: The color and height variation between threads.
out Color: The threads' color.
out Height: The height (for a Bump).
out Warp: 1 where the warp is on top, 0 where the weft is.
@example TlShaderNodeTexWeave:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeTexWeave:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexCracks
@tags cracks dry mud soil ice crackle
Cracks between plates (Tlender's): Voronoi with the exact distance to the edge and a second level of fine cracks.
in Width: The crack width.
in Detail: How much of the fine cracks shows inside the plates.
in Curl: How much the plates curl up at the edges (dry mud).
out Fac: 1 on the cracks, 0 on the plates.
out Height: The plates' height (for a Bump).
out Random: A number per plate.
out Distance: The distance to the nearest crack.
@example TlShaderNodeTexCracks:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexStones
@tags stones cobblestone gravel pebbles mortar
Rounded stones with mortar between them (Tlender's): pavements, stone walls, gravel.
in Mortar Size: The mortar width.
in Roundness: The stones' roundness.
out Fac: 1 on the mortar, 0 on the stones.
out Height: The height (domed stones).
out Random: A number per stone.
out Color: A color per stone.
@example TlShaderNodeTexStones:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexGrains
@tags grains sand snow sparkle glitter
Grains (Tlender's): sand, snow, sugar. Facet tilts each grain's normal for sparkles that twinkle.
in Grain Size: The size of the grain inside its cell.
out Height: The grains' height.
out Random: A number per grain.
out Facet: A vector per grain (from -1 to 1): tilt a normal with it for sparkles.
out Gap: 1 in the gaps between grains.
@example TlShaderNodeTexGrains:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexOcean
@tags ocean waves sea water gerstner foam
Ocean waves (Tlender's): a sum of directional sharp-crested waves, with foam on the crests.
prop Repetível: Fits the waves so the texture repeats every 1 / Scale (seamless tiles).
in Direction: The main direction of the waves.
in Spread: How much the waves spread around the direction.
in Choppiness: How sharp the crest is.
in Waves: How many waves are added (1 to 16).
in Time: The time: animate it so the sea moves.
out Height: The water height (for a Bump).
out Foam: The foam on the crests.
@example TlShaderNodeTexOcean:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfGlass:Normal; ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexFibers
@tags fibers wood grain bark hair
Fibers stretched along an axis (Tlender's): wood grain, bark, coarse fabric.
in Stretch: How much the fibers stretch along the axis.
in Roughness: How much the fine octaves weigh.
out Fac: The fibers.
out Ridges: Fine ridges between the fibers.
@example TlShaderNodeTexFibers:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: simulation materials (Tlender)

@node TlShaderNodeWater
@tags water sea lake ocean foam waves volume
Realistic water (Tlender's): glass with water's IOR, waves and ripples in the bump, foam on the crests and absorption by depth.
in Color: The color the water tints by depth.
in Density: How fast the color appears with depth.
in Wave Scale: The scale of the waves.
in Wave Height: The waves' height in the bump.
in Ripples: The fine ripples on top.
in Wave Direction: The direction of the waves.
in Foam: How much of the crests gets foam.
in Foam Color: The foam color.
in Foam Mask: A foam mask (link a liquid's foam attribute).
out Volume: The absorption for the Output's Volume input (without it, the glass tints by the ray length).
@example TlShaderNodeWater:BSDF > ShaderNodeOutputMaterial:Surface; TlShaderNodeWater:Volume > ShaderNodeOutputMaterial:Volume

@node TlShaderNodeWaterToon
@tags stylized water toon cartoon bands foam
Stylized water (Tlender's): bands from the shallow to the deep color by angle, a Fresnel highlight and cell foam.
in Shallow Color: The water color seen from the side (shallow).
in Deep Color: The water color seen from above (deep).
in Bands: How many color bands.
in Highlight: The highlight at the edges.
in Foam Color: The foam color.
in Foam: How much foam.
in Foam Scale: The size of the foam patches.
in Foam Mask: A foam mask (an attribute).
@example TlShaderNodeWaterToon:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeFabric
@tags fabric cotton denim silk velvet wool clothes
Fabric (Tlender's): the weave in the bump, fuzz at the edges and translucency, with presets per type.
prop Tipo: Cotton, Denim, Silk, Velvet or Wool: changes the weave pattern, the sheen and the fuzz.
in Color: The main fabric color.
in Secondary Color: The color of the weft threads (on denim, the white threads).
in Weave Scale: The weave scale in UV.
in Weave Strength: The strength of the weave's bump.
in Fuzz: The fuzz (velvety sheen at the edges).
in Translucency: How much light goes through.
@example TlShaderNodeFabric:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSoil
@tags soil dirt ground pebbles
Soil (Tlender's): two colors mixed by noise, pebbles and wetness.
in Color 2: The second soil color.
in Pebbles: How much of the ground has pebbles.
in Pebble Scale: The size of the pebbles.
in Pebble Color: The color of the pebbles.
@example ShaderNodeAttribute:Fac > TlShaderNodeSoil:Wetness; TlShaderNodeSoil:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeMud
@tags mud clay puddles cracks
Mud (Tlender's): wet with puddles where there is moisture and cracked where it dries.
in Puddles: How much of the ground becomes puddles.
in Puddle Scale: The size of the puddles.
in Cracks: The cracks that show as the mud dries.
in Crack Scale: The size of the cracked plates.
@example ShaderNodeAttribute:Fac > TlShaderNodeMud:Wetness; TlShaderNodeMud:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSand
@tags sand beach desert dunes sparkle
Sand (Tlender's): grains with sparkle, wind ripples and wetness.
in Color Variation: The color variation between grains.
in Grain Scale: The size of the grains.
in Sparkle: How many grains sparkle.
in Ripples: The strength of the wind ripples.
in Ripple Scale: The size of the ripples.
in Ripple Direction: The direction of the ripples.
@example TlShaderNodeSand:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSnow
@tags snow ice white sparkle
Snow (Tlender's): white with subsurface, sparkling grains and a soft bump.
in Subsurface: How much light enters the snow.
in Subsurface Scale: How far the light travels inside the snow.
in Sparkle: How many grains sparkle.
in Grain Scale: The size of the grains.
@example TlShaderNodeSnow:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeIce
@tags ice frozen frost cracks
Ice (Tlender's): glass with ice's IOR, matte frost and inner cracks.
in Frost: The frost (a matte white layer).
in Cracks: The cracks in the ice.
@example TlShaderNodeIce:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeRock
@tags rock stone strata cracks
Rock (Tlender's): two colors, strata (layers), cracks and a strong bump.
in Color 2: The second rock color.
in Strata: The horizontal layers.
in Cracks: The cracks.
@example TlShaderNodeRock:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBark
@tags tree bark trunk wood
Tree bark (Tlender's): fibers stretched along the axis with deep cracks.
prop Eixo: The trunk's axis (the fibers run along it).
in Color 2: The second bark color.
in Stretch: How much the fibers stretch.
in Cracks: The depth of the cracks.
@example TlShaderNodeBark:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeLeaf
@tags leaf vegetation veins translucent
Leaf (Tlender's): colored translucency, veins from the UVs and a waxy sheen.
in Translucent Color: The color of the light going through the leaf.
in Translucency: How much light goes through.
in Veins: The strength of the veins.
in Vein Scale: How many veins.
in Vector: The veins' coordinates (unlinked, the UV map: the leaf needs UVs following its shape).
@example TlShaderNodeLeaf:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeLava
@tags lava magma volcano emission
Lava (Tlender's): a dark cracked crust with the magma glowing in the cracks (blackbody). It is a light in the scene.
in Crust Color: The color of the cold crust.
in Temperature: The magma's temperature (the blackbody color).
in Heat: How much of the surface is molten.
in Strength: The strength of the magma's light.
in Crack Width: The width of the cracks.
in Flow: The flow time: animate it so the lava moves.
@example TlShaderNodeLava:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Color

@node ShaderNodeMix
@tags mix color vector float multiply screen overlay
Mixes two values (numbers, vectors or colors) by the factor, with the color blend modes (Multiply, Screen, Overlay...).
prop Tipo de dado: What is mixed: Float, Vector or Color (shows the inputs of that type).
prop Modo: The color blend mode (Mix, Add, Multiply, Screen, Overlay...).
prop Limitar fator: Clamps the factor between 0 and 1.
prop Limitar resultado: Clamps the resulting color between 0 and 1.
in Factor: How much of B: 0 only A, 1 only B (by the mode).
in A_Float: The first number.
in B_Float: The second number.
in A_Vector: The first vector.
in B_Vector: The second vector.
in A_Color: The bottom color.
in B_Color: The top color (applied by the mode).
out Result_Float: The mixed number.
out Result_Vector: The mixed vector.
out Result_Color: The mixed color.
- In the Compositor, it mixes images pixel by pixel.
@example ShaderNodeTexNoise:Fac > ShaderNodeMix:Factor; ShaderNodeMix:Result_Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeInvert
@tags invert negative color
Inverts the color (1 − color), mixed by the factor.
in Color: The color to invert.
out Color: The inverted color.
@example ShaderNodeTexNoise:Color > ShaderNodeInvert:Color; ShaderNodeInvert:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeHueSaturation
@tags hue saturation value hsv
Adjusts a color's hue, saturation and value.
in Hue: Rotates the hue: 0.5 does not change it; 0 and 1 go all the way around.
in Saturation: Multiplies the saturation: 1 no change, 0 gray.
in Value: Multiplies the brightness: 1 no change.
in Color: The color to adjust.
out Color: The adjusted color.
@example ShaderNodeTexChecker:Color > ShaderNodeHueSaturation:Color; ShaderNodeHueSaturation:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBrightContrast
@tags brightness contrast
Adjusts the brightness (adds) and the contrast (pushes away from mid gray).
in Color: The color to adjust.
in Bright: Adds to the brightness.
in Contrast: Raises (positive) or lowers the contrast.
out Color: The adjusted color.
@example ShaderNodeTexNoise:Color > ShaderNodeBrightContrast:Color; ShaderNodeBrightContrast:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeGamma
@tags gamma power curve
Raises the color to a power (gamma): values above 1 darken the midtones.
in Color: The color.
in Gamma: The exponent.
out Color: The color with the gamma.
@example ShaderNodeTexGradient:Color > ShaderNodeGamma:Color; ShaderNodeGamma:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeRGBCurve
@tags rgb curves color grading tone
Per-channel color curves (as in a photo editor): one combined curve and one for each R, G and B channel.
prop Extensão: Outside the points: Extend Horizontal (keeps the end value) or Extend Extrapolated (continues the slope).
in Color: The color to adjust.
out Color: The color through the curves.
@example ShaderNodeTexNoise:Color > ShaderNodeRGBCurve:Color; ShaderNodeRGBCurve:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetness
@tags wet wetness rain water darken
Wets a material (Tlender's): darkens and saturates the color, smooths the roughness and adds a water coat by the wetness.
in Color: The material's dry color.
in Roughness: The dry roughness.
in Wetness: The wetness (0 dry, 1 soaked): link the wetness attribute.
in Porosity: How much the material soaks up water (porous darkens more).
out Color: The wet color.
out Roughness: The wet roughness.
out Coat: The weight of the water coat (link it to Coat Weight).
@example TlShaderNodeWetness:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeWetness:Roughness > ShaderNodeBsdfPrincipled:Roughness; TlShaderNodeWetness:Coat > ShaderNodeBsdfPrincipled:Coat Weight; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Vector

@node ShaderNodeMapping
@tags mapping move rotate scale coordinates texture
Moves, rotates and scales coordinates: place and repeat a texture.
prop Tipo: Point (moves, rotates and scales), Texture (the inverse: moves the texture), Vector (no moving) or Normal.
in Vector: The input coordinates (from a Texture Coordinate).
in Location: The offset.
in Rotation: The rotation in degrees on each axis.
in Scale: The scale on each axis: 2 repeats the texture twice.
out Vector: The transformed coordinates: link them to a texture's Vector.
@example ShaderNodeTexCoord:Generated > ShaderNodeMapping:Vector; ShaderNodeMapping:Vector > ShaderNodeTexChecker:Vector; ShaderNodeTexChecker:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBump
@tags bump height normal detail
Turns a height (a gray texture) into a bumpy normal, without changing the geometry.
prop Inverter: Inverts the bump (what rose sinks).
in Strength: The bump strength.
in Distance: The height's scale in world units.
in Height: The height (a gray texture).
in Filter Width: The distance of the samples in pixels (Blender 4.1+).
out Normal: The bumpy normal: link it to a shader's Normal.
@example ShaderNodeTexNoise:Fac > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeNormalMap
@tags normal map texture blue tangent directx opengl
Converts the color of a normal texture (bluish) into a shading normal.
prop Espaço: Tangent space (the common one, follows the UVs), object, world or Blender's ones.
prop Convenção: OpenGL (green up, Blender's) or DirectX (green down, Unreal/Substance).
in Strength: The bump strength.
in Color: The color of the normal texture (an image in Non-Color).
@example ShaderNodeTexImage:Color > ShaderNodeNormalMap:Color; ShaderNodeNormalMap:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeDisplacement
@tags displacement height
Displaces the surface by the height along the normal. In Tlender (like Blender's "Bump Only") it becomes the shading normal of the whole material.
prop Espaço: Object (follows the object's scale) or World.
in Height: The height (a texture).
in Midlevel: The height that does not displace (0.5 for 0-to-1 textures).
in Scale: Multiplies the displacement.
out Displacement: The displacement: link it to the Material Output's Displacement.
@example ShaderNodeTexNoise:Fac > ShaderNodeDisplacement:Height; ShaderNodeDisplacement:Displacement > ShaderNodeOutputMaterial:Displacement; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorDisplacement
@tags vector displacement
Displaces by a vector (a vector displacement texture), in tangent, object or world space.
prop Espaço: The space of the texture's vector.
in Vector: The displacement vector (an image).
in Midlevel: The value that does not displace.
in Scale: Multiplies the displacement.
out Displacement: The displacement: link it to the Material Output's Displacement.
@example ShaderNodeTexImage:Color > ShaderNodeVectorDisplacement:Vector; ShaderNodeVectorDisplacement:Displacement > ShaderNodeOutputMaterial:Displacement

@node ShaderNodeNormal
@tags normal direction dot product
A direction picked in the node and its dot product with the input normal (fake lighting, masks by direction).
in Normal: The normal compared with the direction.
out Normal: The picked direction.
out Dot: The dot product: 1 when the normal points to the direction, −1 the opposite way.
@example ShaderNodeNormal:Dot > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorRotate
@tags vector rotate turn
Rotates a vector around a center: by axis and angle, by an X/Y/Z axis or by Euler.
prop Tipo: Axis Angle, X Axis, Y Axis, Z Axis or Euler XYZ.
prop Inverter: Rotates the other way.
in Vector: The vector to rotate.
in Center: The point it rotates around.
in Axis: The axis (with Axis Angle).
in Angle: The angle.
in Rotation: The rotations in X, Y and Z (with Euler).
out Vector: The rotated vector.
@example ShaderNodeTexCoord:Object > ShaderNodeVectorRotate:Vector; ShaderNodeVectorRotate:Vector > ShaderNodeTexWave:Vector; ShaderNodeTexWave:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorCurve
@tags vector curves per axis
Passes each component of a vector through a curve (X, Y and Z).
prop Extensão: Outside the points: Extend Horizontal or Extend Extrapolated.
in Vector: The vector.
out Vector: The vector through the curves.
@example ShaderNodeTexCoord:Generated > ShaderNodeVectorCurve:Vector; ShaderNodeVectorCurve:Vector > ShaderNodeTexNoise:Vector; ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Converter

@node ShaderNodeValToRGB
@tags color ramp gradient colormap
Turns a number from 0 to 1 into a color through a ramp of editable stops: colors masks and noises.
prop Interpolação: Between the stops: Linear, Ease, Constant (hard bands), B-Spline or Cardinal.
in Fac: The position on the ramp (0 to 1).
out Color: The ramp's color at that position.
out Alpha: The ramp's alpha at that position.
- Click the band to pick a stop; drag to move it; Ctrl+click adds one.
@example ShaderNodeTexVoronoi:Distance > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeMath
@tags math add multiply power sine minimum maximum compare
A math operation on numbers (add, multiply, power, sine, minimum, compare...): the Swiss army knife of materials.
prop Operação: The operation; some use only the first value, others the third (Multiply Add, Compare, Snap...).
prop Limitar: Clamps the result between 0 and 1.
in Value: The first value.
in Value_001: The second value.
in Value_002: The third value (only in some operations).
out Value: The result.
- In the Compositor, it computes on every pixel.
@example ShaderNodeTexNoise:Fac > ShaderNodeMath:Value; ShaderNodeMath:Value > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorMath
@tags vector math cross product normalize distance
An operation on vectors (add, dot and cross product, normalize, distance, reflect...).
prop Operação: The operation; the ones that give a number (length, distance, dot product) come out in Value.
in Vector: The first vector.
in Vector_001: The second vector.
in Vector_002: The third vector (Multiply Add, Snap...).
in Scale: The scalar (in the Scale operation).
out Vector: The resulting vector.
out Value: The resulting number (length, distance, dot product).
@example ShaderNodeTexCoord:Object > ShaderNodeVectorMath:Vector; ShaderNodeVectorMath:Value > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeMapRange
@tags map range remap normalize steps smoothstep
Takes a value from one range to another (From Min/Max to To Min/Max), with linear, stepped or smooth interpolation.
prop Interpolação: Linear, Stepped (by Steps), Smooth Step or Smoother Step.
prop Limitar: Clamps the result to the output range.
in Value: The input value.
in From Min: The start of the input range.
in From Max: The end of the input range.
in To Min: The output value at the start.
in To Max: The output value at the end.
in Steps: How many steps (with Stepped interpolation).
out Result: The remapped value.
@example ShaderNodeTexNoise:Fac > ShaderNodeMapRange:Value; ShaderNodeMapRange:Result > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeClamp
@tags clamp minimum maximum
Clamps a value between a minimum and a maximum.
prop Tipo: Min Max (clamps) or Range (accepts a minimum above the maximum, swapping the two).
in Value: The value.
in Min: The minimum.
in Max: The maximum.
out Result: The clamped value.
@example ShaderNodeTexNoise:Fac > ShaderNodeClamp:Value; ShaderNodeClamp:Result > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeSeparateXYZ
@tags separate xyz components
Splits a vector into X, Y and Z.
in Vector: The vector.
out X: The X component.
out Y: The Y component.
out Z: The Z component.
@example ShaderNodeTexCoord:Generated > ShaderNodeSeparateXYZ:Vector; ShaderNodeSeparateXYZ:Z > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeCombineXYZ
@tags combine xyz vector
Joins three numbers into a vector.
out Vector: The vector (X, Y, Z).
@example ShaderNodeValue:Value > ShaderNodeCombineXYZ:X; ShaderNodeCombineXYZ:Vector > ShaderNodeTexNoise:Vector; ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeSeparateColor
@tags separate color channels rgb hsv hsl
Splits a color into three channels: RGB, HSV or HSL.
prop Modo: RGB (red, green, blue), HSV (hue, saturation, value) or HSL.
in Color: The color.
out Red: The 1st channel (red; hue in HSV/HSL).
out Green: The 2nd channel (green; saturation).
out Blue: The 3rd channel (blue; value or lightness).
- Use it with packed textures (ORM: occlusion, roughness and metallic in R, G and B).
@example ShaderNodeTexImage:Color > ShaderNodeSeparateColor:Color; ShaderNodeSeparateColor:Green > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeSeparateColor:Blue > ShaderNodeBsdfPrincipled:Metallic; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeCombineColor
@tags combine color channels rgb hsv
Joins three channels into a color (RGB, HSV or HSL).
prop Modo: RGB, HSV or HSL.
in Red: The 1st channel (red; hue in HSV/HSL).
in Green: The 2nd channel (green; saturation).
in Blue: The 3rd channel (blue; value or lightness).
out Color: The color.
@example ShaderNodeTexNoise:Fac > ShaderNodeCombineColor:Red; ShaderNodeCombineColor:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeRGBToBW
@tags rgb to bw gray luminance
Turns a color into gray by its luminance.
in Color: The color.
out Val: The gray (the luminance).
@example ShaderNodeTexImage:Color > ShaderNodeRGBToBW:Color; ShaderNodeRGBToBW:Val > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBlackbody
@tags blackbody temperature kelvin light fire
The color of a blackbody's light by its temperature in Kelvin: 1500 candle, 3000 warm bulb, 6500 daylight.
out Color: The color (with luminance 1).
@example ShaderNodeBlackbody:Color > ShaderNodeEmission:Color; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeFloatCurve
@tags float curve value curve
Passes a number through an editable curve.
prop Extensão: Outside the points: Extend Horizontal or Extend Extrapolated.
in Factor: How much of the curve is applied.
in Value: The input value.
out Value: The value through the curve.
@example ShaderNodeTexNoise:Fac > ShaderNodeFloatCurve:Value; ShaderNodeFloatCurve:Value > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Output and World

@node ShaderNodeOutputMaterial
@tags material output surface volume displacement
The end of the material's tree: what arrives here is what renders.
in Surface: The surface shader.
in Volume: The shader of the volume inside the mesh (smoke, colored glass absorption).
in Displacement: The displacement (it becomes a shading bump in Tlender).
in Thickness: The object's thickness (EEVEE's; kept for .blend files).
@example ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeSubsurfaceScattering
@tags subsurface sss skin wax marble milk jade bssrdf
Subsurface scattering on its own: light enters the surface, travels inside and leaves at another point (skin, wax, marble, milk). The Principled does the same with Subsurface Weight.
prop Método: Random Walk (the default: follows the light inside the mesh), Random Walk (Skin) (for skin) or Christensen-Burley (shorter, softer scattering).
in Color: The material's color after scattering.
in Scale: Multiplies the Radius: the scattering size in meters.
in Radius: How far light travels inside per channel (R, G, B): in skin, red goes farthest.
in IOR: The index of refraction where light enters (Random Walk (Skin) only).
in Roughness: The roughness of the surface where light enters.
in Anisotropy: The scattering direction inside the material: positive keeps going forward.
out BSSRDF: The subsurface shader: connect it to the Material Output's Surface or to a Mix Shader.
- The mesh must be closed and have thickness; the radius is in meters, so the object's scale matters.
@example ShaderNodeSubsurfaceScattering:BSSRDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetLayer
@tags wet water rain layer wetness
Wet Layer (Tlender only): puts a wet version of the material on top where there is moisture. It is what the Wet Layer modifier plugs into the material output.
in Shader: The dry material.
in Wet Shader: A material of its own for the wet part; unlinked, the dry one darkened and smooth.
in Wetness: Moisture (0 dry, 1 soaked); unlinked, the mesh's "wetness" attribute.
in Strength: How much the layer counts.
in Darken: How much the color darkens when wet.
in Roughness: The roughness of the water on top.
in Tint: Tints the wet part.
in Edge: The width of the soft transition between dry and wet.
in Noise: How much a noise breaks up that edge.
in Noise Scale: The scale of that noise.
in Vector: The noise coordinates (unlinked, the object's).
out Shader: The material with the layer: connect it to the Material Output's Surface.
> Tlender only: not saved to .blend.
@example ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeWetLayer:Shader; TlShaderNodeWetLayer:Shader > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBurnLayer
@tags burn burnt fire char ember paper
Burn Layer (Tlender only): char, scorched edge, glowing embers and, in Consume mode, the transparent hole, on top of the material. It is what the Burn modifier plugs into the material output.
in Shader: The material before burning.
in Char: How charred the point is (unlinked, the "char" attribute).
in Ember: The ember, the glowing part (unlinked, the "ember" attribute).
in Burn: How consumed it is: 1 becomes a transparent hole (unlinked, the "burn" attribute).
in Char Color: The color of the char.
in Scorch Color: The color of the scorched edge, before the char.
in Char Roughness: The roughness of the char.
in Ember Temperature: The ember temperature in Kelvin (the color comes from the blackbody).
in Ember Strength: The intensity of the ember's light.
in Edge Noise: How much a noise breaks up the burn edge.
in Noise Scale: The scale of that noise.
in Vector: The noise coordinates (unlinked, the object's).
out Shader: The burnt material: connect it to the Material Output's Surface.
> Tlender only: not saved to .blend.
@example TlShaderNodeBurnInfo:Char > TlShaderNodeBurnLayer:Char; ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeBurnLayer:Shader; TlShaderNodeBurnLayer:Shader > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBurnInfo
@tags burn char ember wetness attributes
The attributes the Burn modifier writes on the mesh, to build your own burn material.
out Char: How charred the point is (0 to 1).
out Ember: The ember: how much the point still glows (0 to 1).
out Burn: How consumed the point is (0 to 1).
out Temperature: The point's temperature in Kelvin.
out Wetness: The point's moisture ("wetness" attribute), from the liquid or the wet layer.
> Tlender only.
@example TlShaderNodeBurnInfo:Ember > ShaderNodeEmission:Strength; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexSky
@tags sky sun atmosphere world blue nishita
Blender's sky: the sky color from the atmosphere (Rayleigh, Mie and ozone) with the sun disc, for the World background.
prop Tipo do céu: Single or Multiple Scattering (Blender 5's default); Preetham and Hosek / Wilkie become Multiple.
in Sun Disc: Shows the sun disc in the sky.
in Sun Size: The sun's angular diameter.
in Sun Intensity: Multiplies the sun's brightness.
in Sun Elevation: The sun's height above the horizon (below 0: night).
in Sun Rotation: The sun's direction around the Z axis.
in Altitude: The viewer's altitude in meters.
in Air: Air density (Rayleigh): the blue of the sky.
in Aerosol Density: Dust and haze density (Mie): the halo around the sun.
in Ozone: Ozone density: the blue of the sky at twilight.
in Turbidity: Air turbidity (older models only).
in Ground Albedo: The color reflected by the ground (older models only).
out Color: The sky color in the ray's direction: connect it to the Background's Color.
- The brightness is physical: with a high sun, lower the scene exposure.
@example ShaderNodeTexSky:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node TlShaderNodeSky
@tags sky sun moon stars clouds day night time world
Tlender's full sky: atmosphere, sun, moon, stars and volumetric clouds, with time of day and wind. The presets are in the World tab > Sky.
prop Espalhamento: Single or Multiple (more light in the sky and at the horizon).
prop Posição do sol: Manual (Elevation and Rotation), Time of Day (from the hour, day of year and latitude) or Object (follows a Sun light in the scene).
prop Qualidade das nuvens: Low to Ultra: more cloud steps and more time to bake the sky.
in Sun Elevation: The sun's height above the horizon (Manual mode).
in Sun Rotation: The sun's direction around the Z axis (Manual mode).
in Time of Day: The hour (0 to 24) in Time of Day mode.
in Day of Year: The day of the year (1 to 365): the sun's height changes with the seasons.
in Latitude: The place's latitude (São Paulo: −23.55°).
in North: The direction of north around the Z axis.
in Time Speed: How many hours pass per second of animation (0: still).
in Sun Disc: Shows the sun disc.
in Sun Size: The sun's angular diameter.
in Sun Intensity: Multiplies the sun's brightness.
in Altitude: The viewer's altitude in meters.
in Air: Air density (Rayleigh): the blue of the sky.
in Aerosol Density: Dust and haze density (Mie): the halo around the sun.
in Ozone: Ozone density: the blue of the sky at twilight.
in Moon: Shows the moon.
in Moon Phase: The moon phase (0 new, 0.5 full, 1 new again).
in Moon Size: The moon's angular diameter.
in Moon Intensity: The moon's brightness.
in Stars: Star brightness (they show only at night).
in Star Density: How many stars.
in Night Brightness: The brightness of the night sky.
in Clouds: Turns on the volumetric clouds.
in Coverage: How much of the sky the clouds cover.
in Cloud Density: Cloud density: higher makes the clouds darker and more opaque.
in Cloud Altitude: The height of the cloud base, in meters.
in Cloud Thickness: The thickness of the cloud layer, in meters.
in Cloud Scale: The size of the cloud shapes.
in Cloud Detail: The fine detail of the cloud edges.
in Wind Direction: Where the wind carries the clouds.
in Wind Speed: The wind speed: the clouds move with the animation.
in Cloud Albedo: How white the clouds are (how much light they scatter).
out Color: The sky color in the ray's direction: connect it to the Background's Color.
- The sky is baked into an image and rebuilt only when a setting changes; with wind, on every frame played.
> Tlender only: the Sky Texture is Blender's equivalent.
@example TlShaderNodeSky:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node TlShaderNodeRainInfo
@tags rain wet puddle water drip streaks
What the scene's rain (World tab > Rain) says about this point: whether it is wet, has a puddle, water running and whether the rain reaches it.
in Normal: The normal used for the puddle ripples (unlinked, the surface's).
out Wetness: How wet the point is (0 to 1), counting the time to get wet.
out Puddle: The water puddle at the point (where water collects).
out Flow: How much water runs there (downhill, roof edges).
out Streaks: Water rivulets running down slopes and walls.
out Exposed: 1 where the rain falls, 0 under a roof.
out Normal: The normal with the drops' ripples in the puddles.
> Tlender only.
@example TlShaderNodeRainInfo:Puddle > ShaderNodeBsdfPrincipled:Coat Weight; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetSurface
@tags wet rain water puddle coat
Wet Surface: turns the dry color, roughness and normal into the rain-wet ones (darker, smoother and with a water film), to plug into a Principled.
in Color: The dry color.
in Roughness: The dry roughness.
in Normal: The dry normal (unlinked, the surface's).
in Porosity: How much water the material absorbs: porous darkens more (concrete, soil).
in Wetness: Extra moisture, added to the rain's and to the "wetness" attribute.
out Color: The wet color.
out Roughness: The wet roughness.
out Normal: The wet normal.
out Coat: The coat weight: the water film.
out Coat Roughness: The roughness of the water film.
out Coat Normal: The normal of the film, with the puddle ripples.
out Wetness: How wet the point is.
out Puddle: The puddle at the point.
> Tlender only.
@example ShaderNodeTexNoise:Color > TlShaderNodeWetSurface:Color; TlShaderNodeWetSurface:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeWetSurface:Roughness > ShaderNodeBsdfPrincipled:Roughness; TlShaderNodeWetSurface:Coat > ShaderNodeBsdfPrincipled:Coat Weight; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexRainRipples
@tags rain ripples drops puddle rings
Rain Ripples: rings that appear and fade in the puddles, animated by the scene time.
in Normal: The base normal (unlinked, the surface's).
in Scale: The size of the rings.
in Intensity: How many drops fall (the ring density).
in Strength: The bump strength.
out Height: The height of the ripples.
out Normal: The normal with the ripples: connect it to a shader's Normal.
> Tlender only.
@example TlShaderNodeTexRainRipples:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexRainDrops
@tags rain drops glass window wall running wet trail condensation
Rain Drops: raindrops on a surface, as on a window: small drops that stay and bigger ones running down irregular paths, holding and slipping, leaving a wet trail with tiny drops. They always run down in world space (-Z projected on the surface): on a flat surface none runs. Animated by the scene time.
in Normal: The base normal (unlinked, the surface's).
in Size: The size of the drops' cells, in meters (a running drop's radius is about 40% of it).
in Density: How many small drops stay on the surface.
in Running: How many bigger drops run down.
in Speed: The speed of the running drops (1: about 5 cm/s with the stops).
in Trail: How much water the running drops leave behind.
in Strength: The strength of the drops' normal.
in Time: Seconds added to the scene time (different windows with drops at different moments).
in Factor: How much of the surface has drops (connect Rain Info's Exposed to Rain).
out Height: The height of the drops' water.
out Drops: Where there are drops.
out Trail: The wet trail of the drops that ran down.
out Wetness: The water on the surface: drops and trails.
out Normal: The normal through the drops: connect it to a Glass BSDF's Normal (the drops' refraction) or to a Principled BSDF's Coat Normal (walls).
> Tlender only. With the rain on and Wet Every Material, the walls and windows the rain reaches already get these drops (World > Rain > Drops on Walls and Windows).
@example TlShaderNodeTexRainDrops:Normal > ShaderNodeBsdfGlass:Normal; ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetShader
@tags wet rain water damp soaked film drops puddle dark gloss
Wet Shader: put it at the end of a shader chain: the Shader comes in and the same shader comes out wet. The diffuse parts get darker (the water fills the pores), the glossy ones smoother, a water film sits on top and, on walls and glass, drops. Only the lobes of the Shader that comes in change: the material's other nodes stay as they are. With By the Rain, the wetness is the rain's at the point (what it reaches, the puddles, the moving objects' own wetness and simulated drops) times Factor; without the rain in the scene (or in the Material Preview), Factor is the wetness. It works in Render X, Ray Tracing, Real-Time and the rendered viewport.
in Shader: The dry shader (a Principled BSDF, a mix...).
in Factor: How wet (with the rain: scales its wetness; without it: the wetness).
in Porosity: How much darker the diffuse gets when wet (0.5: the rain's; cloth and soil more, plastic less).
in Wet Roughness: The glossy parts' roughness when soaked.
in Water Film: The strength of the water film on top (the water's reflection).
in Drops: Drops on walls and glass (and, on the moving objects, the simulated drops).
in Drop Size: The drops' size, in meters.
out Shader: The wet shader: connect it to the Material Output's Surface.
out Mask: Where it is wet (0 to 1): to mix other things by the wetness.
prop Pela chuva: On: the rain's wetness times Factor; off: Factor.
> Tlender only: not exported to .blend.
@example ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeWetShader:Shader; TlShaderNodeWetShader:Shader > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSnowShader
@tags snow snowfall winter white cover accumulation ice
Snowy Shader: put it at the end of a shader chain: the Shader comes in and comes out with the snow on top where it gathers (a white, rough diffuse with the crystals' glints). Only the lobes of the Shader that comes in change. With By the Snow and the snow on (World > Rain > Type: Snow), the cover is the snow's at the point (the surfaces it reaches, facing up, growing over time; on the moving objects, the snow gathered on them) times Factor; without it, Factor covers the surfaces facing up within Angle.
in Shader: The shader underneath.
in Factor: How much snow (with the snow: scales the cover; without it: the cover).
in Color: The snow's color.
in Angle: Surfaces steeper than this keep no snow (without the scene's snow).
out Shader: The shader with the snow: connect it to the Material Output's Surface.
out Mask: Where there is snow (0 to 1).
prop Pela neve: On: the scene's snow cover times Factor; off: Factor by the Angle.
> Tlender only: not exported to .blend.
@example ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeSnowShader:Shader; TlShaderNodeSnowShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeOutputWorld
@tags world output background sky
The end of the World's tree: the scene's background and the light coming from it.
in Surface: The background shader (a Background).
in Volume: A volume filling the whole scene (fog).
@example ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node ShaderNodeBackground
@tags background world sky ambient light
The light of the World's background: the color (or an HDRI) seen in the back and lighting the scene.
in Color: The sky's color (link an Environment Texture for an HDRI).
in Strength: The strength of the sky's light.
out Background: The background shader: link it to the World Output's Surface.
@example ShaderNodeTexGradient:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

# ---------------------------------------------------------------- Compositor

@node CompositorNodeRLayers
@tags render layers passes image depth normal render
The rendered image (F12) and its passes: the start of the compositing tree.
out Image: The render's image.
out Alpha: The render's alpha.
out Depth: The depth (distance to the camera), for Defocus and Z Combine.
out Normal: The normal of the first hit.
out DiffCol: The diffuse color (albedo) without lighting.
out Noisy Image: The image before the denoiser.
out Vector: The motion vectors (Output > Passes > Vector), for Vector Blur.
out Denoising Normal: The denoiser's guide normal.
out Denoising Albedo: The denoiser's guide albedo.
out AO: Ambient occlusion (Render Layers > AO).
out Shadow Catcher: The shadow objects cast on the shadow catchers (1 = no shadow), to darken the background footage.
out TlObjectMatte: The matte of the rendered objects (without shadow catchers and holdouts).
out TlCatcherMatte: The matte of the shadow catchers: where they cover the image.
out TlVolume: The Volume pass: what smoke, fire and fog emit and scatter, as seen from the camera (turn on Output > Volume pass). The image minus it is the rest of the scene.
@example CompositorNodeRLayers:Image > NodeGroupOutput:Image

@node CompositorNodeImage
@tags image file photo background
An image file (or one of the scene) for compositing: backgrounds, textures, logos.
out Image: The image.
out Alpha: The image's alpha.
@example CompositorNodeImage:Image > CompositorNodeAlphaOver:Background; CompositorNodeRLayers:Image > CompositorNodeAlphaOver:Foreground; CompositorNodeAlphaOver:Image > NodeGroupOutput:Image

@node CompositorNodeRGB
@tags color constant
A constant color (over the whole image).
out Color: The picked color.
@example CompositorNodeRGB:Color > CompositorNodeAlphaOver:Background; CompositorNodeRLayers:Image > CompositorNodeAlphaOver:Foreground; CompositorNodeAlphaOver:Image > NodeGroupOutput:Image

@node CompositorNodeBokehImage
@tags bokeh image blades aperture
Makes the bokeh shape (the lens aperture) for the Bokeh Blur.
in Flaps: The number of aperture blades.
in Angle: The shape's rotation.
in Roundness: The roundness of the blades (1 = circle).
in Catadioptric Size: The hole in the middle (catadioptric lenses: ring bokeh).
in Color Shift: The chromatic aberration at the edge.
out Image: The bokeh shape.
@example CompositorNodeBokehImage:Image > CompositorNodeBokehBlur:Bokeh; CompositorNodeRLayers:Image > CompositorNodeBokehBlur:Image; CompositorNodeBokehBlur:Image > NodeGroupOutput:Image

@node NodeGroupOutput
@tags group output composite final result
The compositing result (Blender 5.x): the image F12 shows and Ctrl+F12 writes.
in Image: The final image.
@example CompositorNodeRLayers:Image > NodeGroupOutput:Image

@node CompositorNodeViewer
@tags viewer preview backdrop
Shows an image in the Compositor's backdrop and in the Image Editor, without changing the result. Ctrl+Shift+click a node links its output here.
in Image: The image to view.
@example CompositorNodeRLayers:Depth > CompositorNodeNormalize:Value; CompositorNodeNormalize:Value > CompositorNodeViewer:Image

@node CompositorNodeOutputFile
@tags file output write exr png frames
Writes the incoming image to a file on each render (the path is in the node; #### is the frame), in the Output tab's format.
in Image: The image written.
@example CompositorNodeRLayers:Image > CompositorNodeOutputFile:Image

@node CompositorNodeAlphaOver
@tags alpha over combine layers
Puts one image over another by the top one's alpha.
in Background: The bottom image.
in Foreground: The top image (with alpha).
in Straight Alpha: The top image has straight (not premultiplied) alpha.
@example CompositorNodeImage:Image > CompositorNodeAlphaOver:Background; CompositorNodeRLayers:Image > CompositorNodeAlphaOver:Foreground; CompositorNodeAlphaOver:Image > NodeGroupOutput:Image

@node CompositorNodeCurveRGB
@tags rgb curves color contrast
Per-channel color curves on the image, with black and white levels.
prop Extensão: Outside the points: Extend Horizontal or Extend Extrapolated.
in Black Level: The color that becomes black.
in White Level: The color that becomes white.
@example CompositorNodeRLayers:Image > CompositorNodeCurveRGB:Image; CompositorNodeCurveRGB:Image > NodeGroupOutput:Image

@node CompositorNodeColorBalance
@tags color balance lift gamma gain cdl color correction white point
Color correction: Lift/Gamma/Gain (shadows, midtones, highlights), Offset/Power/Slope (ASC-CDL) or white point (temperature and tint).
in Base Lift: Brightens or darkens the shadows.
in Color Lift: The shadows' color.
in Base Gamma: The midtones.
in Color Gamma: The midtones' color.
in Base Gain: The highlights.
in Color Gain: The highlights' color.
in Base Offset: Adds to the whole image.
in Color Offset: The color added.
in Base Power: The exponent.
in Color Power: The exponent per channel.
in Base Slope: Multiplies the image.
in Color Slope: The multiplication per channel.
in Input Temperature: The color temperature of the scene's light.
in Input Tint: The green-magenta shift of the scene's light.
in Output Temperature: The temperature the image should have.
in Output Tint: The green-magenta shift the image should have.
@example CompositorNodeRLayers:Image > CompositorNodeColorBalance:Image; CompositorNodeColorBalance:Image > NodeGroupOutput:Image

@node CompositorNodeHueSat
@tags hue saturation value hsv
Adjusts the image's hue, saturation and value.
in Hue: Rotates the hue (0.5 no change).
in Saturation: Multiplies the saturation.
in Value: Multiplies the brightness.
@example CompositorNodeRLayers:Image > CompositorNodeHueSat:Image; CompositorNodeHueSat:Image > NodeGroupOutput:Image

@node CompositorNodeBrightContrast
@tags brightness contrast
Adjusts the image's brightness and contrast.
in Brightness: Adds to the brightness.
in Contrast: Raises or lowers the contrast.
@example CompositorNodeRLayers:Image > CompositorNodeBrightContrast:Image; CompositorNodeBrightContrast:Image > NodeGroupOutput:Image

@node CompositorNodeExposure
@tags exposure stops ev
Changes the exposure in stops: +1 doubles the light, −1 halves it.
in Exposure: The exposure stops.
@example CompositorNodeRLayers:Image > CompositorNodeExposure:Image; CompositorNodeExposure:Image > NodeGroupOutput:Image

@node CompositorNodeInvert
@tags invert negative alpha
Inverts the image's color and/or alpha.
in Color: The image to invert.
in Invert Color: Inverts the colors.
in Invert Alpha: Inverts the alpha.
out Color: The inverted image.
@example CompositorNodeRLayers:Image > CompositorNodeInvert:Color; CompositorNodeInvert:Color > NodeGroupOutput:Image

@node CompositorNodeRGBToBW
@tags black and white gray luminance
Turns the image into gray by luminance.
out Val: The image in gray.
@example CompositorNodeRLayers:Image > CompositorNodeRGBToBW:Image; CompositorNodeRGBToBW:Val > NodeGroupOutput:Image

@node CompositorNodePosterize
@tags posterize levels bands
Reduces the number of tones per channel (poster effect).
in Steps: How many tones per channel.
@example CompositorNodeRLayers:Image > CompositorNodePosterize:Image; CompositorNodePosterize:Image > NodeGroupOutput:Image

@node CompositorNodeSetAlpha
@tags set alpha mask cutout
Replaces the image's alpha with a mask.
in Alpha: The new alpha (a mask).
in Type: Apply Mask (multiplies the alpha) or Replace Alpha.
@example CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeEllipseMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeTonemap
@tags tone map hdr tonemap photoreceptor
Compresses an HDR image (with values above 1) for the screen: Simple (Reinhard) or Photoreceptor.
in Key: The wanted mid gray (Simple).
in Balance: Balances lights and shadows (Simple).
in Gamma: The output gamma (Simple).
in Intensity: The brightness (Photoreceptor).
in Contrast: The contrast (Photoreceptor).
in Light Adaptation: Adapts each pixel to the local light.
in Chromatic Adaptation: Corrects the light's color.
@example CompositorNodeRLayers:Image > CompositorNodeTonemap:Image; CompositorNodeTonemap:Image > NodeGroupOutput:Image

@node CompositorNodeBlur
@tags blur gaussian
Blurs the image (gaussian, box, tent...), with a size in pixels in X and Y.
in Size: The blur radius in pixels, in X and in Y.
in Extend Bounds: Grows the image so the blur goes past the edge.
in Separable: Blurs in X then in Y (faster; the same result with separable types).
@example CompositorNodeRLayers:Image > CompositorNodeBlur:Image; CompositorNodeBlur:Image > NodeGroupOutput:Image

@node CompositorNodeBokehBlur
@tags bokeh blur lens
Blurs with a bokeh shape (from a Bokeh Image).
in Bokeh: The bokeh shape.
in Size: The blur size.
in Mask: Where to blur.
in Extend Bounds: Grows the image so the blur goes past the edge.
@example CompositorNodeBokehImage:Image > CompositorNodeBokehBlur:Bokeh; CompositorNodeRLayers:Image > CompositorNodeBokehBlur:Image; CompositorNodeBokehBlur:Image > NodeGroupOutput:Image

@node CompositorNodeDefocus
@tags defocus dof depth of field focus
Depth of field in compositing: blurs by depth, with the blade shape and the f-stop.
in Z: The depth (the Depth pass) or a blur radius directly.
in bokeh: The bokeh shape (number of blades or circle).
in angle: The blades' rotation.
in f_stop: The aperture: lower blurs more (128 hardly blurs).
in blur_max: The maximum radius in pixels.
in use_zbuffer: Uses the camera's depth (with the camera's focus); off, Z is the radius.
in z_scale: Multiplies Z when it is the radius.
@example CompositorNodeRLayers:Image > CompositorNodeDefocus:Image; CompositorNodeRLayers:Depth > CompositorNodeDefocus:Z; CompositorNodeDefocus:Image > NodeGroupOutput:Image

@node CompositorNodeGlare
@tags glare bloom streaks ghosts star sun beams
Glows of the bright parts: Bloom, Streaks (lens star), Ghosts, Fog Glow, Simple Star and Sun Beams.
in Type: The kind of glare.
in Quality: High, Medium or Low (the resolution of the computation).
in Highlights Threshold: The brightness from which a pixel glows.
in Highlights Smoothness: Softens the threshold.
in Clamp Highlights: Limits the highlights' brightness.
in Maximum Highlights: The highlights' maximum brightness.
in Strength: The strength of the added glare.
in Saturation: The glare's saturation.
in Tint: The glare's color.
in Size: The size of Bloom and Fog Glow.
in Streaks: How many streaks.
in Streaks Angle: The rotation of the streaks.
in Iterations: The passes (longer streaks and ghosts).
in Fade: How much the streaks fade along.
in Color Modulation: The color aberration in streaks and ghosts.
in Diagonal Star: The simple star on the diagonals.
in Jitter: Variation in the sun beams.
out Glare: The glare alone.
out Highlights: The glowing highlights alone.
@example CompositorNodeRLayers:Image > CompositorNodeGlare:Image; CompositorNodeGlare:Image > NodeGroupOutput:Image

@node CompositorNodeDenoise
@tags denoise noise oidn
Removes noise with Open Image Denoise, guided by the albedo and the normal.
in Albedo: The guide albedo (the Denoising Albedo pass).
in Normal: The guide normal (the Denoising Normal pass).
in HDR: The image has values above 1.
in Prefilter: None, Fast or Accurate: filters the guides first.
in Quality: OIDN's quality (Follow Scene, High, Balanced, Fast).
@example CompositorNodeRLayers:Noisy Image > CompositorNodeDenoise:Image; CompositorNodeRLayers:Denoising Albedo > CompositorNodeDenoise:Albedo; CompositorNodeRLayers:Denoising Normal > CompositorNodeDenoise:Normal; CompositorNodeDenoise:Image > NodeGroupOutput:Image

@node CompositorNodeFilter
@tags filter sharpen soften laplace sobel edges
3x3 convolution filters: soften, sharpen, edge detection (Laplace, Sobel, Prewitt, Kirsch) and shadow.
@example CompositorNodeRLayers:Image > CompositorNodeFilter:Image; CompositorNodeFilter:Image > NodeGroupOutput:Image

@node CompositorNodeDilateErode
@tags dilate erode mask grow shrink feather
Grows (positive) or shrinks (negative) a mask, by steps, threshold, distance or with feather.
in Mask: The mask.
in Size: How much it grows (positive) or shrinks (negative), in pixels.
in Falloff Size: The width of the transition (Threshold).
in Falloff: The feather curve.
out Mask: The dilated or eroded mask.
@example CompositorNodeRLayers:Alpha > CompositorNodeDilateErode:Mask; CompositorNodeDilateErode:Mask > NodeGroupOutput:Image

@node CompositorNodeKuwahara
@tags kuwahara oil painting artistic filter
Kuwahara filter: gives the image an oil painting look (classic, or anisotropic following the edges).
in Size: The size of the brush strokes.
in Uniformity: How much the strokes align (anisotropic).
in Sharpness: The sharpness of the edges (anisotropic).
in Eccentricity: The elongation of the strokes (anisotropic).
in High Precision: More precise computation in the classic one (large images).
@example CompositorNodeRLayers:Image > CompositorNodeKuwahara:Image; CompositorNodeKuwahara:Image > NodeGroupOutput:Image

@node CompositorNodePixelate
@tags pixelate pixel art blocks
Pixelates the image into blocks.
in Color: The image.
in Size: The block size in pixels.
out Color: The pixelated image.
@example CompositorNodeRLayers:Image > CompositorNodePixelate:Color; CompositorNodePixelate:Color > NodeGroupOutput:Image

@node CompositorNodeVecBlur
@tags vector blur motion blur movement
Motion blur from the render's motion vectors (cheaper than the render's motion blur).
in Speed: The motion vectors (Vector pass).
in Depth: The depth, to sort what is in front.
in Samples: How many samples along the motion.
in Shutter: The shutter time (frames).
@example CompositorNodeRLayers:Image > CompositorNodeVecBlur:Image; CompositorNodeRLayers:Vector > CompositorNodeVecBlur:Speed; CompositorNodeRLayers:Depth > CompositorNodeVecBlur:Depth; CompositorNodeVecBlur:Image > NodeGroupOutput:Image

@node CompositorNodeKeying
@tags keying chroma key green screen cutout
Keys out a colored background (green or blue screen) with pre and post processing and despill.
in Key Color: The background color to key out.
in Preprocess Blur Size: Blurs the image first (removes the background's noise).
in Key Balance: The balance between the other channels in the computation.
in Black Level: Below this, the matte becomes 0.
in White Level: Above this, the matte becomes 1.
in Edge Search Size: Where to look for the edges.
in Edge Tolerance: The edges' tolerance.
in Garbage Matte: Areas always keyed out.
in Core Matte: Areas always kept.
in Postprocess Blur Size: Blurs the matte.
in Postprocess Dilate Size: Grows or shrinks the matte.
in Postprocess Feather Size: The matte's feather.
in Feather Falloff: The feather curve.
in Despill Strength: How much of the background color's spill is removed.
in Despill Balance: The balance of the despill.
out Matte: The matte (1 on what stays).
out Edges: The edges found.
@example CompositorNodeImage:Image > CompositorNodeKeying:Image; CompositorNodeKeying:Image > NodeGroupOutput:Image

@node CompositorNodeChromaMatte
@tags chroma key cutout color
Keys out a color by the hue angle around it.
in Key Color: The color to key out.
in Minimum: The angle fully keyed out.
in Maximum: The angle where the key ends.
in Falloff: The softness of the key.
out Matte: The matte.
@example CompositorNodeImage:Image > CompositorNodeChromaMatte:Image; CompositorNodeChromaMatte:Image > NodeGroupOutput:Image

@node CompositorNodeEllipseMask
@tags ellipse mask circle vignette
Draws an ellipse in a mask (adding, subtracting, multiplying or inverting).
in Operation: How the ellipse combines with the input mask.
in Mask: The input mask.
in Value: The ellipse's value.
in Position: The center (0 to 1).
in Size: The width and height (fraction of the image).
in Rotation: The rotation.
@example CompositorNodeEllipseMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeBoxMask
@tags box mask rectangle
Draws a rectangle in a mask.
in Operation: How the rectangle combines with the input mask.
in Mask: The input mask.
in Value: The rectangle's value.
in Position: The center (0 to 1).
in Size: The width and height (fraction of the image).
in Rotation: The rotation.
@example CompositorNodeBoxMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeTransform
@tags transform move rotate scale
Moves, rotates and scales the image at once.
in X: The offset in X (pixels).
in Y: The offset in Y (pixels).
in Angle: The rotation.
in Scale: The scale.
@example CompositorNodeRLayers:Image > CompositorNodeTransform:Image; CompositorNodeTransform:Image > NodeGroupOutput:Image

@node CompositorNodeScale
@tags scale resize size
Resizes the image: relative, absolute, to the scene size or to the render size.
in Type: Relative (factor), Absolute (pixels), Scene Size or Render Size.
in X: The factor or the width.
in Y: The factor or the height.
in Frame Type: At render size: Stretch, Fit or Crop.
@example CompositorNodeImage:Image > CompositorNodeScale:Image; CompositorNodeScale:Image > NodeGroupOutput:Image

@node CompositorNodeTranslate
@tags translate move offset
Moves the image in pixels.
in X: The offset in X.
in Y: The offset in Y.
@example CompositorNodeRLayers:Image > CompositorNodeTranslate:Image; CompositorNodeTranslate:Image > NodeGroupOutput:Image

@node CompositorNodeRotate
@tags rotate rotation
Rotates the image around its center.
in Angle: The angle.
@example CompositorNodeRLayers:Image > CompositorNodeRotate:Image; CompositorNodeRotate:Image > NodeGroupOutput:Image

@node CompositorNodeCrop
@tags crop cut
Crops a rectangle of the image.
in X: The left edge (pixels).
in Y: The bottom edge (pixels).
in Width: The width.
in Height: The height.
in Alpha Crop: Keeps the size and makes the rest transparent.
@example CompositorNodeRLayers:Image > CompositorNodeCrop:Image; CompositorNodeCrop:Image > NodeGroupOutput:Image

@node CompositorNodeFlip
@tags flip mirror
Mirrors the image horizontally and/or vertically.
in Flip X: Mirrors horizontally.
in Flip Y: Mirrors vertically.
@example CompositorNodeRLayers:Image > CompositorNodeFlip:Image; CompositorNodeFlip:Image > NodeGroupOutput:Image

@node CompositorNodeLensdist
@tags lens distortion barrel pincushion chromatic aberration
Lens distortion (barrel or pincushion) and chromatic aberration.
in Distortion: Positive gives barrel, negative pincushion.
in Dispersion: The chromatic aberration (channels split at the edges).
in Jitter: Smooths the dispersion with random samples.
in Fit: Scales so the image covers the frame.
@example CompositorNodeRLayers:Image > CompositorNodeLensdist:Image; CompositorNodeLensdist:Image > NodeGroupOutput:Image

@node CompositorNodeSeparateColor
@tags separate color channels rgb hsv ycbcr yuv
Splits the image into channels: RGB, HSV, HSL, YCbCr or YUV, and the alpha.
prop Modo: The channels' space.
prop Modo YCbCr: The YCbCr standard (ITU 601, ITU 709 or JPEG).
out Red: The 1st channel.
out Green: The 2nd channel.
out Blue: The 3rd channel.
out Alpha: The alpha.
@example CompositorNodeRLayers:Image > CompositorNodeSeparateColor:Image; CompositorNodeSeparateColor:Red > NodeGroupOutput:Image

@node CompositorNodeCombineColor
@tags combine color channels
Joins channels into an image (RGB, HSV, HSL, YCbCr or YUV) with alpha.
prop Modo: The channels' space.
prop Modo YCbCr: The YCbCr standard.
in Red: The 1st channel.
in Green: The 2nd channel.
in Blue: The 3rd channel.
@example CompositorNodeRLayers:Alpha > CompositorNodeCombineColor:Red; CompositorNodeCombineColor:Image > NodeGroupOutput:Image

@node CompositorNodeZcombine
@tags z combine depth merge renders
Joins two images by what is closer to the camera on each pixel.
in A: The first image.
in Depth A: The first one's depth.
in B: The second image.
in Depth B: The second one's depth.
in Use Alpha: Mixes by the alpha of the front image.
in Anti-Alias: Smooths the edge between the two.
out Result: The combined image.
out Depth: The combined depth.
@example CompositorNodeRLayers:Image > CompositorNodeZcombine:A; CompositorNodeRLayers:Depth > CompositorNodeZcombine:Depth A; CompositorNodeZcombine:Result > NodeGroupOutput:Image

@node CompositorNodeSwitch
@tags switch choose
Picks one of two images by a checkbox.
in Switch: On picks the On image.
in Off: The image when off.
in On: The image when on.
@example CompositorNodeRLayers:Image > CompositorNodeSwitch:On; CompositorNodeSwitch:Image > NodeGroupOutput:Image

@node CompositorNodeSplit
@tags split before after compare
Shows two images split by a line (compare before and after).
in Position: The line's point (0 to 1).
in Rotation: The line's angle.
in Image: The first image.
in Image_001: The second image.
@example CompositorNodeRLayers:Image > CompositorNodeSplit:Image; CompositorNodeRLayers:Noisy Image > CompositorNodeSplit:Image_001; CompositorNodeSplit:Image > NodeGroupOutput:Image

@node CompositorNodeMovieClip
@tags clip movie video tracking background plate
A movie clip's frame (Clip Editor) at the scene's current frame, with its 2D stabilization.
out Image: The clip frame.
out Alpha: The clip's alpha.
out Offset X: The 2D stabilization's horizontal offset at this frame.
out Offset Y: The 2D stabilization's vertical offset at this frame.
out Scale: The 2D stabilization's scale at this frame.
out Angle: The 2D stabilization's rotation at this frame.
@example CompositorNodeMovieClip:Image > NodeGroupOutput:Image

@node CompositorNodeMovieDistortion
@tags lens distortion tracking clip
Removes or applies the clip's lens distortion (from the camera solved in tracking): remove it to work, then put it back before merging with the footage.
in Image: The image.
in Type: Undistort or Distort.
out Image: The image with the distortion removed or applied.
@example CompositorNodeRLayers:Image > CompositorNodeMovieDistortion:Image; CompositorNodeMovieDistortion:Image > NodeGroupOutput:Image

@node CompositorNodeStabilize
@tags stabilize shake tracking clip
Stabilizes the image with the clip's 2D stabilization (the stabilization trackers in the Clip Editor).
in Image: The image.
in Interpolation: How pixels are read after moving: Nearest, Bilinear or Bicubic.
in Invert: Does the inverse: puts the shake back (to match a stabilized render to the original footage).
out Image: The stabilized image.
@example CompositorNodeMovieClip:Image > CompositorNodeStabilize:Image; CompositorNodeStabilize:Image > NodeGroupOutput:Image

@node TlCompositorNodeTrackComposite
@tags tracking merge footage shadow grain compositing
Merge with Clip (Tlender only): puts the render over the tracked footage with the clip's lens distortion, blur, grain and color, and darkens the footage by the objects' shadow. Tracking's Do Everything builds the tree with it.
in Image: The render (Render Layers > Image).
in Matte: The objects' matte (unlinked, the render's alpha).
in Shadow: The shadow on the shadow catchers (1 = no shadow).
in Plate: The background footage (Movie Clip).
in Shadow Strength: How much the shadow darkens the footage.
in Grain: The grain measured in the footage, added to the render (0: no grain).
in Blur: The blur measured in the footage, applied to the render.
in Color Match: How much the render's color is matched to the footage.
in Distort: Applies the clip's lens distortion to the render.
out Image: The render merged with the footage.
> Tlender only.
@example CompositorNodeRLayers:Image > TlCompositorNodeTrackComposite:Image; CompositorNodeMovieClip:Image > TlCompositorNodeTrackComposite:Plate; TlCompositorNodeTrackComposite:Image > NodeGroupOutput:Image

@node CompositorNodeMask
@tags mask rotoscoping roto matte
The rotoscoping mask (Rotoscope editor) at the current frame, as a gray image.
in Size Source: Scene (the render size) or Fixed (Width and Height).
in Size X: The width in pixels with Fixed size.
in Size Y: The height in pixels with Fixed size.
in Feather: Uses the shapes' feather.
in Motion Blur: Blurs moving shapes over the shutter.
in Motion Blur Samples: How many samples in time.
in Motion Blur Shutter: The shutter opening, in frames.
out Mask: The mask (0 to 1).
@example CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeCryptomatteV2
@tags cryptomatte matte id object material asset mask cutout select eyedropper
The matte of objects, materials or assets chosen by name, taken from the render's ID passes (Cryptomatte), with antialiased edges.
in Image: The image that comes out cut by the matte.
in Layer: Where the names come from: Object, Material or Asset (the topmost parent object).
out Image: The image times the matte (with alpha).
out Matte: The matte (0 to 1).
out Pick: One color per object, to see what the eyedropper picks.
- The names stay in the node's list: tick them in the list, type them separated by commas, or use the eyedropper and click the object on the Compositor's backdrop (Ctrl + click removes).
- It needs a render (F12); the same passes go to the multilayer EXR with Output > Cryptomatte on.
@example CompositorNodeRLayers:Image > CompositorNodeCryptomatteV2:Image; CompositorNodeCryptomatteV2:Image > NodeGroupOutput:Image

@node CompositorNodeNormalize
@tags normalize depth range
Brings the image's values to 0 to 1 (from the lowest to the highest): view the depth.
in Value: The values (a pass like the depth).
out Value: The values from 0 to 1.
@example CompositorNodeRLayers:Depth > CompositorNodeNormalize:Value; CompositorNodeNormalize:Value > CompositorNodeViewer:Image

# ---------------------------------------------------------------- AnimGraph

@node AnimGraph.Output
@tags output pose result animgraph
The end of the graph: the pose arriving here is the armature's on every frame (before the constraints).
in Pose: The final pose.
@example AnimGraph.Clip:Pose > AnimGraph.Output:Pose

@node AnimGraph.Clip
@tags play clip action animation loop
Plays an action with its own clock: rate, loop, start, mirror and "in place" (removes the root's horizontal motion) are in the node.
in Multiplicador: Multiplies the rate (link a parameter to speed up and slow down).
@example AnimGraph.Clip:Pose > AnimGraph.Output:Pose

@node AnimGraph.ClipAtTime
@tags clip at time fixed pose scrub
The pose of an action at a chosen time (in frames, or 0 to 1 of the range with "normalized"): aiming, poses driven by parameters.
in Tempo: The time read from the action.
@example AnimGraph.Parameter:Value > AnimGraph.ClipAtTime:Tempo; AnimGraph.ClipAtTime:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendSpace1D
@tags blend space 1d locomotion walk run speed
Clips placed on a line (idle, walk, run) and blended by the X position, with synced phases so the steps don't slide.
in X: The position on the line (for example the speed).
@example AnimGraph.Parameter:Value > AnimGraph.BlendSpace1D:X; AnimGraph.BlendSpace1D:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendSpace2D
@tags blend space 2d direction speed strafe
Clips placed on a plane and blended by the (X, Y) position: direction and speed of locomotion.
in X: The horizontal position (for example the direction).
in Y: The vertical position (for example the speed).
@example AnimGraph.Parameter:Value > AnimGraph.BlendSpace2D:X; AnimGraph.Parameter#2:Value > AnimGraph.BlendSpace2D:Y; AnimGraph.BlendSpace2D:Pose > AnimGraph.Output:Pose

@node AnimGraph.RandomClip
@tags random clip idle variation
Picks a clip of the list at random (by each one's weight) every time the current one ends: idle variations.
@example AnimGraph.RandomClip:Pose > AnimGraph.Output:Pose

@node AnimGraph.Keyed
@tags keyed animation layers keys
The object's own keyframed animation (the layers), as a pose of the graph.
@example AnimGraph.Keyed:Pose > AnimGraph.Output:Pose

@node AnimGraph.RestPose
@tags rest pose
The armature's rest pose.
@example AnimGraph.RestPose:Pose > AnimGraph.Output:Pose

@node AnimGraph.Blend
@tags blend poses alpha
Blends two poses by alpha (rotations by quaternion).
in A: The pose when alpha is 0.
in B: The pose when alpha is 1.
in Alfa: How much of B.
@example AnimGraph.Clip:Pose > AnimGraph.Blend:A; AnimGraph.Clip#2:Pose > AnimGraph.Blend:B; AnimGraph.Parameter:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendByBool
@tags blend by bool condition
Switches between two poses by a boolean, with a smooth transition (the blend time is in the node).
in Ativo: The boolean (a parameter): non-zero picks True.
in Verdadeiro: The pose when active.
in Falso: The pose when not.
@example AnimGraph.Parameter:Value > AnimGraph.BlendByBool:Ativo; AnimGraph.Clip:Pose > AnimGraph.BlendByBool:Verdadeiro; AnimGraph.RestPose:Pose > AnimGraph.BlendByBool:Falso; AnimGraph.BlendByBool:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendByInt
@tags blend by int index pick pose
Picks one of several poses by index, with a smooth transition. Add or remove inputs in the node.
in Índice: Which pose (0 is the first pose input).
@example AnimGraph.Parameter:Value > AnimGraph.BlendByInt:Índice; AnimGraph.BlendByInt:Pose > AnimGraph.Output:Pose

@node AnimGraph.LayeredBlend
@tags layered blend bones upper body
Puts one pose over another only on a branch of bones (from the bone picked in the node): wave while walking, shoot while running.
in Base: The whole body's pose.
in Camada: The pose applied on the branch.
in Peso: How much of the layer.
@example AnimGraph.Clip:Pose > AnimGraph.LayeredBlend:Base; AnimGraph.Clip#2:Pose > AnimGraph.LayeredBlend:Camada; AnimGraph.LayeredBlend:Pose > AnimGraph.Output:Pose

@node AnimGraph.ApplyAdditive
@tags apply additive breathing recoil
Adds an additive pose (a pose's difference to a reference) on top of the base: breathing, gun recoil.
in Base: The base pose.
in Aditivo: The additive pose (from a Make Additive).
in Alfa: How much of the additive.
@example AnimGraph.Clip:Pose > AnimGraph.ApplyAdditive:Base; AnimGraph.MakeAdditive:Pose > AnimGraph.ApplyAdditive:Aditivo; AnimGraph.ApplyAdditive:Pose > AnimGraph.Output:Pose

@node AnimGraph.MakeAdditive
@tags make additive difference reference
Makes an additive pose: the pose minus the reference (what it changes), for Apply Additive.
in Pose: The pose.
in Referência: The reference pose (usually the rest pose or the first frame).
@example AnimGraph.Clip:Pose > AnimGraph.MakeAdditive:Pose; AnimGraph.RestPose:Pose > AnimGraph.MakeAdditive:Referência; AnimGraph.MakeAdditive:Pose > AnimGraph.ApplyAdditive:Aditivo; AnimGraph.ApplyAdditive:Pose > AnimGraph.Output:Pose

@node AnimGraph.StateMachine
@tags state machine transitions states conditions
States (one pose input each) and transitions with conditions on the parameters, by crossfade or inertialization. Click Open to edit it.
- An "Any State" state leads to a state from anywhere (die, jump).
@example AnimGraph.StateMachine:Pose > AnimGraph.Output:Pose

@node AnimGraph.Mirror
@tags mirror pose left right
Swaps the pose's left and right sides (.L and .R), with the exact math for bones without a symmetric rest.
@example AnimGraph.Clip:Pose > AnimGraph.Mirror:Pose; AnimGraph.Mirror:Pose > AnimGraph.Output:Pose

@node AnimGraph.Speed
@tags time speed rate slow motion
Changes the time speed of everything before it (slow motion).
in Taxa: The speed: 1 normal, 0.5 half.
@example AnimGraph.Clip:Pose > AnimGraph.Speed:Pose; AnimGraph.Speed:Pose > AnimGraph.Output:Pose

@node AnimGraph.TwoBoneIK
@tags two bone ik arm leg reach target
Bends a two-bone limb (arm, leg) so its tip reaches a target: a bone or the X/Y/Z point. The pole (a bone) aims the elbow.
in X: The target's X (when there is no target bone), in armature space.
in Y: The target's Y.
in Z: The target's Z.
@example AnimGraph.Clip:Pose > AnimGraph.TwoBoneIK:Pose; AnimGraph.TwoBoneIK:Pose > AnimGraph.Output:Pose

@node AnimGraph.LookAt
@tags look at aim head eyes
Points an axis of a bone (head, eyes) at a target, with an optional angle limit.
in X: The target's X (when there is no target bone).
in Y: The target's Y.
in Z: The target's Z.
@example AnimGraph.Clip:Pose > AnimGraph.LookAt:Pose; AnimGraph.LookAt:Pose > AnimGraph.Output:Pose

@node AnimGraph.TransformBone
@tags transform bone rotation location offset
Adds (or replaces) rotation and location on a bone: procedural tweaks driven by parameters.
in Rotação X: The rotation in X (degrees).
in Rotação Y: The rotation in Y (degrees).
in Rotação Z: The rotation in Z (degrees).
in Local X: The location in X.
in Local Y: The location in Y.
in Local Z: The location in Z.
@example AnimGraph.Oscillator:Value > AnimGraph.TransformBone:Rotação Z; AnimGraph.RestPose:Pose > AnimGraph.TransformBone:Pose; AnimGraph.TransformBone:Pose > AnimGraph.Output:Pose

@node AnimGraph.Spring
@tags spring jiggle wobble tail ear hair
A chain of bones that lags and wobbles like a spring (tail, ears, ponytail): stiffness, damping and gravity in the node.
@example AnimGraph.Clip:Pose > AnimGraph.Spring:Pose; AnimGraph.Spring:Pose > AnimGraph.Output:Pose

@node AnimGraph.Parameter
@tags parameter variable control
The value of a graph parameter (number, integer, boolean or trigger), which has keys on the timeline or changes in live preview.
out Value: The parameter's value.
@example AnimGraph.Parameter:Value > AnimGraph.BlendSpace1D:X; AnimGraph.BlendSpace1D:Pose > AnimGraph.Output:Pose

@node AnimGraph.Value
@tags value constant number
A constant number.
out Value: The number.
@example AnimGraph.Value:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.Math
@tags math add multiply sine
An operation on two numbers (add, multiply, minimum, power, sine, clamp 0-1...).
in A: The first number.
in B: The second number.
out Value: The result.
@example AnimGraph.Parameter:Value > AnimGraph.Math:A; AnimGraph.Math:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.MapRange
@tags map range remap
Takes a value from one range to another (with an optional clamp).
in Valor: The value.
in De mín.: The start of the input range.
in De máx.: The end of the input range.
in Para mín.: The output at the start.
in Para máx.: The output at the end.
out Value: The remapped value.
@example AnimGraph.Parameter:Value > AnimGraph.MapRange:Valor; AnimGraph.MapRange:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.Compare
@tags compare condition greater less equal
Compares A with B (>, <, =, ≠, ≥, ≤) and gives 1 or 0: drives a Blend by Bool.
in A: The first value.
in B: The second value.
out Value: 1 when the comparison is true.
@example AnimGraph.Parameter:Value > AnimGraph.Compare:A; AnimGraph.Compare:Value > AnimGraph.BlendByBool:Ativo; AnimGraph.BlendByBool:Pose > AnimGraph.Output:Pose

@node AnimGraph.Logic
@tags logic and or not boolean
AND, OR, NOT and exclusive OR of two booleans (non-zero is true).
in A: The first boolean.
in B: The second boolean.
out Value: The result (1 or 0).
@example AnimGraph.Parameter:Value > AnimGraph.Logic:A; AnimGraph.Logic:Value > AnimGraph.BlendByBool:Ativo; AnimGraph.BlendByBool:Pose > AnimGraph.Output:Pose

@node AnimGraph.Time
@tags graph time seconds frames
The graph's time in seconds or in frames.
out Value: The time.
@example AnimGraph.Time:Value > AnimGraph.ClipAtTime:Tempo; AnimGraph.ClipAtTime:Pose > AnimGraph.Output:Pose

@node AnimGraph.Smooth
@tags smooth value spring damp
Follows the input value with a critically damped spring: removes a parameter's jumps.
in Valor: The value followed.
in Tempo (s): How long it takes to catch up.
out Value: The smoothed value.
@example AnimGraph.Parameter:Value > AnimGraph.Smooth:Valor; AnimGraph.Smooth:Value > AnimGraph.BlendSpace1D:X; AnimGraph.BlendSpace1D:Pose > AnimGraph.Output:Pose

@node AnimGraph.Oscillator
@tags oscillator sine wave triangle square
A wave over time (sine, triangle or square): swings and repeated motions.
in Frequência: Cycles per second.
in Amplitude: The wave's height.
in Fase: Shifts the wave in time.
out Value: The wave's value.
@example AnimGraph.Oscillator:Value > AnimGraph.TransformBone:Rotação Z; AnimGraph.RestPose:Pose > AnimGraph.TransformBone:Pose; AnimGraph.TransformBone:Pose > AnimGraph.Output:Pose

# ---------------------------------------------------------------- Simulation

@node TlSimNodeShapePrimitive
@tags shape primitive sphere box cylinder cone torus capsule emitter collider
Makes an object with a simple shape for an emitter or a collider to use. The object belongs to the node: move, rotate and scale it in the 3D view; deleting the node deletes the object.
in _shape: The shape: Sphere, Box, Cylinder, Cone, Torus or Capsule. The gas uses the exact shape, without going through the mesh.
out Shape: The shape, for an Emitter or a Collider.
- Several shapes can go into the same emitter.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeShapeObject
@tags shape object mesh curve scene emitter collider
Uses a mesh or curve already in the scene as a shape. The object stays yours: the node only points at it, so animation, armatures and modifiers apply.
out Shape: The object's shape, for an Emitter or a Collider.
- An animated character as the shape of a Collider pushes smoke, liquid and terrain.
@example TlSimNodeShapeObject:Shape > TlSimNodeCollider:Shapes; TlSimNodeCollider:Collider > TlSimNodeLiquid:Colliders; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeShapeParticles
@tags shape particles system spheres gas sparks trail
An object's particles as a shape: gas comes out of a small sphere around each living particle (smoke trails, burning sparks).
in particle_radius: The radius of the sphere around each particle.
out Shape: The particles' spheres, for an Emitter.
@example TlSimNodeShapeParticles:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeGasEmitter
@tags emitter gas smoke fire flame fuel heat temperature burst explosion
Emits smoke, heat, fuel and flame inside the linked shapes, at every step of the gas simulation.
in Shapes: The shapes the gas comes out of.
in mode: How what is emitted joins what is already in the cell: Add, Maximum or Set.
in density: How much smoke per second.
in temperature: How much heat (heat rises and lifts the smoke).
in fuel: Fuel: burns where it passes the Combustion node's ignition, turning into flame, heat and smoke.
in flame: Flame emitted directly (no fuel).
in velocity_normal: Speed out of the shape's surface.
in velocity_factor: How much of the object's own velocity goes into the gas (a moving object drags the smoke).
in velocity: A fixed initial velocity, in m/s.
in velocity_influence: How much the velocities above replace the gas's in the cell.
in surface_thickness: The thickness of the emitted shell when the shape is an open mesh.
in noise: How much the emission varies in space (patches instead of a smooth block).
in noise_scale: The size of the noise patches.
in expansion: Pushes the gas outward as it is emitted (a puff, the start of an explosion).
in frame_start: The first frame it emits.
in frame_end: The last frame (0 = until the end).
in burst_interval: Emits in bursts every so many seconds (0 = nonstop).
in burst_duration: How long each burst lasts.
out Emitter: The emitter, for a Gas simulation.
- Fuel with Expansion and a short burst gives an explosion.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeCombustion:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquidEmitter
@tags emitter liquid water fill fountain faucet inflow viscosity
Puts liquid into the simulation from the linked shapes: fills the volume once (a block of water that falls) or emits nonstop (a faucet, a fountain).
in Shapes: The shapes the liquid comes out of.
in flow_behavior: Continuous (emits every step) or Fill once (only on the first frame).
in flow_source: From the shape's volume or only its surface.
in surface_distance: The thickness of the shell when the source is the surface.
in use_initial_velocity: Turns on the initial velocity below.
in initial_velocity: The velocity the liquid comes out with, in m/s.
in normal_factor: Speed out of the shape's surface.
in source_factor: How much of the object's velocity goes into the liquid.
in flow_viscosity: This liquid's viscosity (0 = the simulation's): honey and lava come out thick from one source and water from another.
in flow_lifetime: How many seconds each liquid particle lives (0 = forever).
out Emitter: The emitter, for a Liquid simulation.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeLiquidEmitter:Shapes; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquidDrain
@tags drain outflow sink liquid remove
Removes from the simulation the liquid that enters the linked shapes (a drain, the edge of an overflowing pool).
in Shapes: The shapes that remove the liquid.
in flow_source: Through the shape's volume or only its surface.
in surface_distance: The thickness of the shell when the source is the surface.
out Emitter: The drain, linked into the Liquid simulation's emitters input.
- A fountain and a drain together keep the liquid running without filling the domain.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeLiquidDrain:Shapes; TlSimNodeLiquidDrain:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeParticleEmitter
@tags emitter particles sparks rain count lifetime
Puts a particle system on each linked mesh and keeps it with these settings.
in Shapes: The meshes that emit.
in count: How many particles in total.
in frame_start: The frame they start being born.
in frame_end: The frame they stop being born.
in lifetime: How many frames each particle lives.
in lifetime_random: How much the lifetime varies from one particle to another.
in normal_factor: The speed out of the surface.
in factor_random: A random velocity added.
in particle_size: The particles' size.
in size_random: How much the size varies.
out Emitter: The emitter, for a Particles simulation.
@example TlSimNodeShapeObject:Shape > TlSimNodeParticleEmitter:Shapes; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters; TlSimNodeForceWind:Force > TlSimNodeParticles:Forces

@node TlSimNodeForceNoise
@tags force noise turbulence shake field
A turbulence force field: an empty that stirs the gas, liquid, terrain and particles around it.
in strength: The strength of the stirring.
in size: The size of the swirls.
in flow: How much the field carries the medium along (like a flow) instead of only accelerating it.
in seed: Changes the turbulence pattern.
out Force: The force, for a simulation's Forces input.
- The same force can go into several simulations.
@example TlSimNodeForceNoise:Force > TlSimNodeGas:Forces; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeForceWind
@tags force wind blow direction field
A constant force along the Z direction of the empty the node makes: rotate the empty in the 3D view to change the direction.
in strength: The wind's strength.
in flow: How much the wind carries the medium along (like an air current).
in noise: Random variation of the wind (gusts).
out Force: The force, for a simulation's Forces input.
@example TlSimNodeForceWind:Force > TlSimNodeGas:Forces; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeForceVortex
@tags force vortex swirl tornado spin field
Spins what is around the empty's Z axis: tornados, smoke swirls, water spinning down a drain.
in strength: The strength of the spin (negative spins the other way).
in flow: How much the vortex carries the medium along.
out Force: The force, for a simulation's Forces input.
@example TlSimNodeForceVortex:Force > TlSimNodeGas:Forces; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeForcePoint
@tags force point attract repel explosion field
A force from the empty's point: repels (positive strength) or attracts (negative).
in strength: The strength; negative attracts.
in falloff_power: How much the force falls off with distance (0 = the same everywhere, 2 = like gravity).
in use_max_distance: Limits the force to a distance.
in distance_max: The maximum distance.
out Force: The force, for a simulation's Forces input.
@example TlSimNodeForcePoint:Force > TlSimNodeParticles:Forces; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters

@node TlSimNodeForceDrag
@tags force drag air resistance brake field
Slows movement near the empty, like air resistance.
in damping: The linear part of the drag (proportional to the speed).
in strength: The quadratic part (grows with the square of the speed: slows fast things more).
out Force: The force, for a simulation's Forces input.
@example TlSimNodeForceDrag:Force > TlSimNodeParticles:Forces; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters

@node TlSimNodeCollider
@tags collider obstacle block container float adhesion
The linked shapes block the gas, liquid, terrain and particles. Shapes animated or deformed by an armature push the medium.
in Shapes: The shapes that collide.
in _friction: How much the medium sticks as it slides along the surface.
in _thickness: Extra thickness around the surface.
in _adhesion: How much the liquid sticks and runs down slowly (and wets the surface).
in _buoyancy: The shape is a rigid body that floats: the liquid pushes it and it pushes the liquid.
in _invert: The shape is a container: the liquid stays inside it.
in _planar: The shape is thin (a sheet, a plane): it collides on both sides.
out Collider: The collider, for a simulation's Colliders input.
@example TlSimNodeShapeObject:Shape > TlSimNodeCollider:Shapes; TlSimNodeCollider:Collider > TlSimNodeLiquid:Colliders; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters

@node TlSimNodeCombustion
@tags combustion burn ignition flame smoke explosion fuel
How fuel burns in the gas: the ignition temperature, the burning speed and what it produces.
in ignition_temperature: The temperature from which the fuel burns.
in burn_rate: How much fuel burns per second.
in heat_release: The heat the burning releases.
in flame_gain: How much flame the burning produces.
in smoke_gain: How much smoke the burning produces.
in expansion: How much the gas expands as it burns (high = explosion).
out Modifier: The modifier, for the Gas simulation's Modifiers input.
@example TlSimNodeCombustion:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeDissipation
@tags dissipation fade cool smoke flame decay
How much smoke, heat, flame and fuel fade per second.
in temperature_cooling: How much the heat cools per second.
in smoke_dissipation: How much smoke fades per second.
in flame_dissipation: How much flame fades per second (high = short flames).
in fuel_dissipation: How much unburned fuel fades.
in velocity_damping: Slows the gas's movement.
out Modifier: The modifier, for the Gas simulation's Modifiers input.
@example TlSimNodeDissipation:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeTurbulence
@tags turbulence vorticity noise curl detail gas
The gas's fine detail: vorticity enhances the swirls and a curl noise creates them where there is smoke or heat.
in vorticity: Enhances the swirls the simulation already has.
in noise_strength: The noise's strength.
in noise_scale: The noise's size.
in noise_speed: How fast the noise changes over time.
in noise_octaves: Layers of noise detail.
in noise_mask: How much the noise stays only where there is smoke or heat (1) or acts in the whole domain (0).
out Modifier: The modifier, for the Gas simulation's Modifiers input.
@example TlSimNodeTurbulence:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeWhitewater
@tags whitewater foam spray bubbles waves crests
Spray, foam and bubbles where the liquid breaks: white particles emitted by trapped air and wave crests.
in ww_spray: Emits spray (in the air).
in ww_foam: Emits foam (on the surface).
in ww_bubbles: Emits bubbles (inside the liquid).
in ww_trapped_air_rate: How much is emitted where the liquid traps air (turbulence).
in ww_wave_crest_rate: How much is emitted at wave crests.
in ww_lifetime_min: The minimum lifetime of each particle.
in ww_lifetime_max: The maximum lifetime.
in ww_max: The maximum number of particles, in millions.
out Modifier: The modifier, for the Liquid simulation's Modifiers input.
@example TlSimNodeWhitewater:Modifier > TlSimNodeLiquid:Modifiers; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquidSurface
@tags surface mesh liquid smooth resolution
The liquid's surface mesh, made every frame from the particles.
in mesh_on: Makes the mesh (off: particles only).
in mesh_scale: The mesh's resolution, in times the simulation grid.
in mesh_radius: Each particle's radius when building the surface (larger = fuller, smoother surface).
in mesh_smooth: Surface smoothing passes.
in mesh_smooth_vertices: Vertex relaxing passes.
in mesh_dilate: Inflates (positive) or shrinks the surface.
out Modifier: The modifier, for the Liquid simulation's Modifiers input.
@example TlSimNodeLiquidSurface:Modifier > TlSimNodeLiquid:Modifiers; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeGas
@tags simulation gas fire smoke explosion domain volume voxel
Simulates fire, smoke and explosions in a domain: a Volume object the node makes (move and scale the box in the 3D view). Emitters put the gas in, forces and colliders move it, modifiers say how it burns and fades.
in Emitters: The gas emitters.
in Forces: The force fields.
in Colliders: The colliders.
in Modifiers: Combustion, Dissipation and Turbulence.
in voxel_size: The size of each cell, in meters (smaller = more detail and slower).
in max_resolution: The cell limit on the longest side.
in adaptive: The grid follows only where there is gas (faster).
in closed_walls: Which walls of the domain hold the gas in.
in device: Where to simulate: Automatic (GPU when there is one), CPU or GPU.
in buoyancy_heat: How much heat makes the gas rise.
in buoyancy_density: How much smoke weighs and sinks.
in gravity_scale: Multiplies the scene's gravity.
in wind: A constant wind in the whole domain.
in time_scale: Speeds up or slows down the simulation.
in substeps: Steps per frame (more = more stable with fast gas).
in fire_color: The flame color in the material: Natural, Hot, Explosion, Blue, Green or Purple.
in smoke_color: The smoke color in the material.
in frame_start: The first simulated frame.
in frame_end: The last simulated frame.
out Simulation: The simulation, for a Material or an Export.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquid
@tags simulation liquid water honey lava flip apic domain viscosity
Simulates liquids (water, honey, lava...) with FLIP/APIC inside a box the node makes: move and scale the domain in the 3D view.
in Emitters: The liquid emitters and drains.
in Forces: The force fields.
in Colliders: The colliders.
in Modifiers: Whitewater and Liquid surface.
in resolution: Cells on the domain's longest side.
in borders: Which walls of the domain hold the liquid in.
in use_gpu: Simulates on the GPU.
in flip_ratio: The mix between FLIP (livelier, splashes) and APIC (calmer).
in particles_per_axis: Particles per cell on each axis.
in use_viscosity: Turns on viscosity (honey, lava, toothpaste).
in viscosity: The viscosity in m²/s (water: 0.000001).
in surface_tension: Pulls the surface into round drops.
in time_scale: Speeds up or slows down the simulation.
in display: What the view shows: Surface, Particles or Both.
in frame_start: The first simulated frame.
in frame_end: The last simulated frame.
out Simulation: The simulation, for a Material or an Export.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeLiquidEmitter:Shapes; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeTerrain
@tags terrain deformable sand soil mud snow gravel trails mpm
A sand, soil, mud or snow terrain that sinks, pushes and flows where the colliders touch it (a creature coming out of the ground, footprints in the snow). The node makes the terrain.
in Forces: The force fields.
in Colliders: What touches the terrain.
in material: Sand, Wet sand, Soil, Mud, Snow or Gravel (sets everything below).
in mode: Particles (the terrain really moves) or Trails (only marks the surface, much lighter).
in cell_size: The size of the cells, in meters.
in friction_angle: The angle at which the material stops flowing.
in cohesion: How much the grains stick together (clods, standing walls).
in wetness: The wetness (darkens it and makes it more cohesive).
in adhesion: How much the material sticks to what comes out of it (mud on the legs).
in active_depth: How deep the terrain wakes up when something touches it.
in elasticity: In Trails mode: how much the mark springs back.
in compaction: In Trails mode: how much the material compacts instead of moving aside.
in frame_start: The first simulated frame.
in frame_end: The last simulated frame.
out Simulation: The simulation, for a Material or an Export.
@example TlSimNodeShapeObject:Shape > TlSimNodeCollider:Shapes; TlSimNodeCollider:Collider > TlSimNodeTerrain:Colliders; TlSimNodeTerrain:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeParticles
@tags simulation particles physics newtonian mass drag gravity
The physics of the linked emitters' particles (millions, on the GPU).
in Emitters: The particle emitters.
in Forces: The force fields.
in Colliders: The colliders.
in physics_type: None (particles stay where they are born) or Newtonian.
in mass: Each particle's mass.
in drag_factor: Air resistance.
in brownian_factor: A random motion (dust, pollen).
in damping: Slows the velocity.
in ew.gravity: How much the scene's gravity acts.
in subframes: Extra steps between frames (fast particles collide better).
out Simulation: The simulation.
@example TlSimNodeShapeObject:Shape > TlSimNodeParticleEmitter:Shapes; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters; TlSimNodeParticles:Simulation > TlSimNodeExport:Simulation

@node TlSimNodeMaterial
@tags material shader domain shader editor output
The material of the simulation's domain (gas or liquid). Open it in the Shader Editor to edit the fire, smoke or water nodes.
in Simulation: The simulation whose domain gets the material.
@example TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters

@node TlSimNodeExport
@tags export openvdb vdb ply files output
Writes the simulation's frames to files for other programs (EmberGen, LiquiGen, Houdini, Blender).
in Simulation: The simulation written.
in _format: OpenVDB (gas and the liquid's surface), particle PLY or PLY with whitewater.
- The path accepts // (the .tlend's folder) and #### (the frame number).
@example TlSimNodeLiquid:Simulation > TlSimNodeExport:Simulation; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters

# ---------------------------------------------------------------- Crowd

@node TlCrowdNodeAgent
@tags crowd agent character armature object weight variation scale color time axis root motion
An agent type of the crowd: a character (an armature with its meshes and actions) or any object (a suitcase, a cart). Several crowds can use the same character; the agents are made from it, nothing is copied into the scene.
in Anim Graph: This type's crowd anim graph (idle / walk / run states). Without one the agent stays in the rest pose.
in weight: This type's share among the simulation's types (weights 1 and 3: a quarter and three quarters).
in radius: The personal radius (m): the room avoidance and the walls keep around the agent.
in root_motion: Uses the clips' root motion (the root bone that walks) to move the agent; off, the speed moves it and the clip plays in place.
in scale_min: The smallest random scale.
in scale_max: The largest random scale.
in speed_mult: Multiplies the Movement's speeds for this type.
in color_var: How much each agent's color gets lighter or darker.
in hue_var: How much each agent's hue turns (clothes of different colors).
in time_offset: Up to how many seconds each agent starts its clips ahead (nobody walks in lockstep).
in forward: The axis the character faces in the file (default +X).
in up: The character's up axis (default +Z).
in Materials: This type's Material Variations (skin, clothes, hair: each agent's colors).
out Agent: The type, for the Agents input of a Crowd Simulation.
- The clips become a pose cache: every frame of every clip is deformed once; the viewport blends the poses on the GPU and the render uses the same ones.
- The root motion is taken out of the poses (the clip plays in place) and kept: when the cycle repeats the agent keeps walking, never snapping back.
@example TlCrowdNodeAnimGraph:Anim Graph > TlCrowdNodeAgent:Anim Graph; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeAnimGraph
@tags crowd anim graph animgraph states idle walk run blend space transition speed feet sliding
An agent type's AnimGraph: Tlender's own AnimGraph (state machine, conditioned transitions, blend spaces, random clips), run per agent. The crowd sets the parameters speed (m/s), moving, turn (rad/s) and random (0..1, fixed per agent).
in fit_speed: The playback follows the agent's real speed (rate = speed / the clip's speed), so the feet don't slide.
in rate_min: The lowest playback rate when following the speed.
in rate_max: The highest playback rate.
out Anim Graph: The graph, for an Agent type's Anim Graph input.
- New makes a locomotion graph with the character's actions found by name (idle / walk / run, parado / andar / correr): Idle <-> Locomotion by speed and a 1D blend space of walk and run at their root motion speeds.
- Edit opens the graph in the AnimGraph editor (the Crowd workspace has one).
@example TlCrowdNodeAnimGraph:Anim Graph > TlCrowdNodeAgent:Anim Graph; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeDistribute
@tags crowd distribute scatter area mesh surface curve path count spacing seed orientation
Where the agents start: in a rectangular area, on a mesh's surface or along a curve (with a width), with a minimum spacing between them.
in mode: Area, Mesh surface or Along curve.
in count: How many agents.
in spacing: The smallest distance between two agents at the start (m).
in seed: Another seed, other places.
in center: The area's center.
in size: The area's size (X and Y).
in width: The width of the band around the curve.
in facing: Where they face at the start: Random, Along the movement, Fixed angle or Along the curve.
in angle: The fixed angle (from +X).
out Distribution: The distribution, for the simulation's Distribution input.
- Nobody starts inside a Repeller with Don't spawn inside.
@example TlCrowdNodeDistribute:Distribution > TlCrowdNodeSimulation:Distribution; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeGround
@tags crowd ground terrain relief raycast project align normal step
The terrain: every agent starts and walks on the chosen mesh, following its relief (a ray down at every step).
in align: How much the agent tilts with the ground's normal (0: always upright).
in offset: A height added.
in step: The highest step the agent climbs at once.
out Ground: The ground, for the simulation's Ground input.
@example TlCrowdNodeGround:Ground > TlCrowdNodeSimulation:Ground; TlCrowdNodeDistribute:Distribution > TlCrowdNodeSimulation:Distribution

@node TlCrowdNodeMove
@tags crowd movement direction target path wander speed run acceleration turn arrive
Where the agents walk and how fast: in a direction, to a target (any object, animated too), along a path (a curve, each agent in its lane) or wandering.
in mode: Direction, Target, Path or Wander.
in direction: The direction (Direction mode).
in speed: The walking speed (m/s).
in speed_var: The speed's variation between agents.
in run_share: The share of the agents that run.
in run_speed: The runners' speed.
in accel: The acceleration (braking is twice as fast).
in turn: How much the agent turns per second.
in arrive: The distance where it slows down and stops (target, end of the path).
in wander: A smooth random drift of the heading.
out Behavior: The behavior, for the simulation's Behaviors input.
- The speed goes to the anim graph's speed parameter: idle, walk and run switch by themselves.
@example TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeAvoid
@tags crowd avoid collision neighbors anticipation separation rvo orca
The agents anticipate meeting their neighbors (the time to the collision) and steer away early, keeping a distance.
in neighbor_dist: How far each agent looks at its neighbors.
in horizon: How many seconds ahead it reacts.
in strength: The avoidance's strength.
in separation: The push between agents that nearly touch.
in max_neighbors: How many neighbors each agent considers.
in method: ORCA (RVO2: each agent picks the velocity nearest the one it wants out of its neighbors' velocity obstacles, by linear programming; the default) or Predictive Forces (the 0.10 avoidance).
out Behavior: The behavior.
@example TlCrowdNodeAvoid:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeRepeller
@tags crowd repeller avoid fountain obstacle forbidden zone spawn sphere box
An object where no agent starts and that every agent steers around when walking or running (a fountain, a stage, a closed area). The object may be animated.
in shape: Sphere (the radius) or Box (the object's size and rotation).
in radius: The sphere's radius (0: the object's size).
in margin: The distance where the avoidance starts.
in strength: The avoidance's strength.
in no_spawn: No agent starts inside.
in steer: The agents steer around it and never enter.
out Behavior: The behavior.
@example TlCrowdNodeRepeller:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeObstacles
@tags crowd walls obstacles rays raycast building collision slide
Walls and obstacles: every agent casts rays ahead into the scene (a collection's meshes, or every visible one but the ground, the agents and the repellers), steers away early and, if it still hits, slides along the wall without going through.
in look_ahead: How far the rays look (m).
in margin: The distance it keeps from the wall.
in strength: The avoidance's strength.
in height: The rays' height above the feet (ramps and steps below it don't count).
out Behavior: The behavior.
@example TlCrowdNodeObstacles:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeSimulation
@tags crowd simulation agents cache bake range substeps viewport render
A crowd: the agent types, where they start, the ground and the behaviors. It is simulated frame by frame with the timeline (a memory cache, the timeline's bar), jumps to any frame, is drawn in the viewport and rendered by the path tracers and the Real-Time engine.
in Agents: The agent types (many).
in Distribution: Where they start.
in Ground: The terrain.
in Behaviors: Movement, Avoid each other, Repellers, Walls and obstacles (many).
in start: The first frame (the agents start in it).
in end: The last frame simulated.
in substeps: Steps per frame (fast, dense crowds).
in seed: The crowd's seed.
in show_viewport: Shows in the viewport.
in show_render: Shows in the render.
in display: The share of the agents drawn in the viewport (huge scenes).
in lod1: From this distance to the view, the lighter mesh (LOD 1).
in lod2: From this one, the lighter still (LOD 2).
in impostors: The far agents as impostors: a card with the character seen from 16 angles, at the clip's frame.
in impostor_dist: From this distance on, impostors.
in disk: The bake goes to files in the node's folder ('//': the .tlend's folder); on opening, the crowd is read from them without simulating. Free deletes the files.
- Bake keeps every frame and freezes the crowd until Free; Reset starts over.
@example TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents; TlCrowdNodeDistribute:Distribution > TlCrowdNodeSimulation:Distribution; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeNavmesh
@tags crowd navmesh navigation flow field path maze wall relief ramp step slope goal
The crowd's walkable ground as a grid (the navmesh): per cell the Ground's height and slope, blocked where it is too steep, where a wall rises between a step and the Clearance Height, in the repellers and in the forbidden regions. Each goal gets a flow field: the cost of walking from any cell to it (the relief, the regions and the nearness of the walls count) and a direction per cell, straight at the goal where it is in sight. The agents follow the field and arrive around walls, mazes and hills, up the ramps.
in cell: The size of a cell (m). Smaller: narrower passages, more memory and time.
in agent_radius: The agents' radius: passages narrower than it cost a lot (taken only when there is no other way).
in slope: The steepest walkable ground.
in step: The highest step between two neighboring cells.
in height: The clearance height: a wall below it (above a step) blocks the cell.
in choice: Which goal each agent picks: The Nearest (by the path's cost, over the goal's weight) or Drawn by Weight.
in wall_cost: How much more walking near the walls costs (the agents keep to the middle).
in wall_dist: How far from the walls that cost reaches.
in padding: The margin around the ground's area (or the distribution's and the goals').
in repellers: The repellers block the navmesh too.
in show: Shows the navmesh in the viewport (green walkable, orange tight or costly, red the walls, blue the goals).
in show_flow: Shows each goal's flow arrows.
out Behavior: The behavior, for the simulation's Behaviors.
- With a Movement in Target mode, the Movement's target is the navmesh's first goal; Navigation goals add others.
- With the navmesh, the walls it knows also push the agents (the Walls and obstacles node still works).
@example TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavGoal:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeNavGoal
@tags crowd goal navigation destination region arrive wander weight navmesh
A destination of the agents through the navmesh: an object (its point, with a radius) or a mesh (with Radius 0: its area seen from above). Several goals split the crowd by weight or by distance (the Navmesh node picks). An animated goal is followed: its flow field is made again when it changes cells.
in weight: The goal's weight: more agents go to it.
in radius: The arrival radius (m); 0 with a mesh: the mesh's area.
in arrive: What they do on arrival: Stop, or Wander There (without leaving the area).
out Behavior: The behavior, for the simulation's Behaviors.
- Without a Movement node, the agents walk to the goals at the Movement's default speed.
@example TlCrowdNodeNavGoal:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeNavRegion
@tags crowd region navigation cost forbidden lawn area avoid navmesh
An area of the ground (a mesh seen from above, like a plane, or an empty's box) the agents avoid: Higher Cost multiplies the cost of crossing it (they go around when it pays), Forbidden blocks it (nobody enters or starts in it).
in mode: Higher Cost or Forbidden.
in cost: How many times more crossing it costs.
out Behavior: The behavior, for the simulation's Behaviors.
@example TlCrowdNodeNavRegion:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeFootIK
@tags crowd ik feet foot ground step ramp slope hips legs plant terrain
The characters' feet planted on the ground: the simulation finds the ground under each foot, and the legs (the thigh, shin and foot chains found in the armature) are solved by a two-bone IK down to it; the hips go down to the lower foot and a planted foot tilts with the ground. It works in the viewport (up to its distance), in the render and in the export.
in weight: How much of the IK is applied.
in pelvis: How far the hips may go down (m).
in align: How much a planted foot tilts with the ground.
in lift: How far a foot may go up (m).
in distance: How far from the view the IK is done in the viewport (farther, the legs as animated).
out Behavior: The behavior, for the simulation's Behaviors.
@example TlCrowdNodeFootIK:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeGround:Ground > TlCrowdNodeSimulation:Ground

@node TlCrowdNodeFlee
@tags crowd flee danger fire smoke water wave liquid temperature level navmesh run panic simulation
The crowd runs from the fire and the water of the scene's simulations. Every frame the node reads the temperature of the fire and smoke domains and the level of the liquid domains and builds a map of danger on the ground. With a Navmesh, the danger becomes cost and the paths go around the fire; close to the danger, the agent runs away from it and, once it is behind, goes back to what it was doing. It also works in a crowd that stands still, with no Movement node.
in fire: Run from fire and hot smoke (Fire and smoke domains).
in temperature: The gas temperature from which it is dangerous (1 is a flame).
in water: Run from water (Liquid domains).
in depth: The depth of water over the ground from which it is dangerous (m).
in distance: From how many meters the danger is seen.
in sense: How early the agent reacts: 1 reacts as soon as it sees the danger, 0 only when it is in it.
in speed: The running speed while fleeing (m/s).
in calm: For how many seconds it keeps running after the danger is behind.
in cost: How much the danger raises the cost of the way in the navmesh (0: the paths do not change).
out Behavior: The behavior, for the simulation's Behaviors.
@example TlCrowdNodeFlee:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeMatVar
@tags crowd variation material color skin clothes hair palette hue saturation value seed random
A material's colors varying per agent, the same in the viewport, the path tracers (CPU and GPU) and the Real-Time engine: skin tones, hair colors, a palette or a hue, saturation and value spread. Each agent's color comes from its seed; the material stays the same (a texture is tinted).
in mode: Hue, Saturation and Value; Skin Tones; Hair Colors; or Palette.
in hue: How much the hue varies (1: the whole circle).
in saturation: How much the saturation varies.
in value: How much the value (light / dark) varies.
in mix: How much the palette's color (skin, hair, palette) replaces the material's.
in seed: Another seed, other colors.
in count: How many palette colors.
in color1: A palette color.
in color2: A palette color.
in color3: A palette color.
in color4: A palette color.
out Variation: The variation, for an Agent type's Material Variations input.
- Without a material, the variation applies to every material of the type without a variation of its own.
@example TlCrowdNodeMatVar:Variation > TlCrowdNodeAgent:Materials; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

# ---------------------------------------------------------------- Geometry (Geometry Nodes)
@node Geo.NodeGroupInput
@tags geometry nodes input group modifier mesh
The geometry that reaches the Geometry Nodes modifier: the object's mesh after the modifiers above it in the stack. It is where every geometry tree starts.
out Geometry: The input geometry, for the nodes that change it or straight into the Group Output.
- A new group (New in the modifier or in the Geometry Nodes editor) already has the Input linked to the Output: the mesh passes as it came.
@example Geo.NodeGroupInput:Geometry > Geo.NodeGroupOutput:Geometry

@node Geo.NodeGroupOutput
@tags geometry nodes output group modifier result
What the Geometry Nodes modifier gives back: the geometry linked here becomes the object's evaluated mesh (what the viewport, the render and the exporters see).
in Geometry: The final geometry.
- With nothing linked the result is an empty mesh, as in Blender.
@example Geo.NodeGroupInput:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeViewer
@tags geometry viewer preview spreadsheet debug
Shows the geometry linked into it in the viewport and the Spreadsheet in place of the modifier's result, to see what a node in the middle of the tree does. Ctrl+Shift+click on a node links its first geometry output into the Viewer (and makes one when the tree has none); Ctrl+Shift+click on the Viewer itself turns it on and off.
in Geometry: The geometry shown.
prop Mostrar na viewport: Off, the viewport shows the Group Output again.
- The render (F12) always uses the Group Output.
@example Geo.NodeGroupInput:Geometry > GeometryNodeTransform:Geometry; GeometryNodeTransform:Geometry > GeometryNodeViewer:Geometry

@node GeometryNodeTransform
@tags geometry transform move rotate scale translation rotation
Moves, rotates and scales the whole geometry: the points of the mesh, the curves and the point cloud, the instances' transforms and the volumes' boxes. The order is Blender's: scale, then rotation (XYZ Euler), then translation.
in Geometry: The geometry.
in Translation: How far to move (m).
in Rotation: The rotation in degrees (X, Y, Z).
in Scale: The scale on each axis.
out Geometry: The transformed geometry.
- With the values at rest (0, 0, 1) the geometry passes as it came, without a copy.
@example Geo.NodeGroupInput:Geometry > GeometryNodeTransform:Geometry; GeometryNodeTransform:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeJoinGeometry
@tags geometry join merge combine
Joins the geometries linked into the input into one, in the order the links were made: the meshes become one mesh, the curves, points, instances and volumes add up. An attribute missing from a part is zero there.
in Geometry: The geometries (many links).
out Geometry: The joined geometry.
@example Geo.NodeGroupInput:Geometry > GeometryNodeTransform:Geometry; GeometryNodeTransform:Geometry > GeometryNodeJoinGeometry:Geometry

@node GeometryNodeInputPosition
@tags geometry field position point
A field: the position of each element of the geometry that reads it — of the points; of the edges, faces and splines, the center (the average of the points); of the instances, the origin.
out Position: Each element's position.
@example GeometryNodeInputPosition:Position > GeometryNodeSetPosition:Position; GeometryNodeSetPosition:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInputIndex
@tags geometry field index number
A field: the number of each element in its domain, from zero (0, 1, 2...).
out Index: The index.
@example GeometryNodeInputIndex:Index > GeometryNodeStoreNamedAttribute:Value; GeometryNodeStoreNamedAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInputNormal
@tags geometry field normal direction surface
A field: the normal of each element — of the faces; of the vertices, the average of the faces around weighted by the corner angle; of the edges and corners, the average of the vertices. Outside a mesh: +Z.
out Normal: The normal (length 1).
@example GeometryNodeInputNormal:Normal > GeometryNodeSetPosition:Offset; GeometryNodeSetPosition:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInputNamedAttribute
@tags geometry field attribute name read named attribute
A field: reads an attribute of the geometry by name, on the domain of whoever asks (a face attribute read on the points becomes the average of the faces). Without the attribute, zero and Exists false.
prop Tipo de dado: Float, Integer, Boolean, Vector or Color.
out Attribute: The value (Float, Integer, Boolean).
out Attribute_001: The value (Vector, Color).
out Exists: True (1) when the geometry has the attribute.
- The name goes in the node's text field.
@example GeometryNodeInputNamedAttribute:Attribute > GeometryNodeStoreNamedAttribute:Value; GeometryNodeStoreNamedAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSetPosition
@tags geometry set position move offset field
Changes the position of the points (of the mesh, the curves, the point cloud) and the instances' origins: each selected element goes to Position plus Offset, both evaluated per element.
in Geometry: The geometry.
in Selection: Which elements change (a field; 1 all).
in Position: The new position (a field); unlinked, the current position.
in Offset: Added to the position (a field).
out Geometry: The geometry with the points moved.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSetPosition:Geometry; GeometryNodeSetPosition:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeStoreNamedAttribute
@tags geometry store named attribute field save
Stores a field as an attribute of the geometry: evaluated on the chosen domain, with the chosen name and type, on each component that has that domain. Where the Selection is false the old value stays (or zero).
prop Tipo de dado: Float, Integer, Boolean, Vector or Color.
prop Domínio: Point, Edge, Face, Face Corner, Spline or Instance.
in Geometry: The geometry.
in Selection: Where to store (a field; 1 everywhere).
in Value: The value (Float, Integer, Boolean).
in Value_001: The value (Vector, Color).
out Geometry: The geometry with the attribute.
- Point, corner and face attributes reach the object's mesh: the materials' Attribute node reads them by name.
@example Geo.NodeGroupInput:Geometry > GeometryNodeStoreNamedAttribute:Geometry; GeometryNodeStoreNamedAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node TlenderGeometryNodeWrangle
@tags geometry wrangle expression code script per element point attribute noise
Runs a short expression on each element of the chosen domain, compiled before it runs and spread over all cores. Reads and writes the position (@P) and attributes (@name); reads the normal (@N), the element's number (@index), how many there are (@count) and the inputs A, B and V. Example: @P.z += noise(@P * 4) - 0.5 moves each point by the noise.
prop Domínio: Point, Edge, Face, Face Corner, Spline or Instance (@P is written only on Point and Instance).
in Geometry: The geometry.
in Selection: Which elements change (a field; 1 all).
in A: A number (a field) the expression reads as A.
in B: A number (a field) the expression reads as B.
in V: A vector (a field) the expression reads as V.
out Geometry: The geometry with the points and attributes changed.
- Statements separated by semicolons: variable = value, @attribute = value, and also += -= *= /= and one component (.x .y .z or .r .g .b).
- Numbers and vectors: vec(x, y, z) makes a vector; a number with a vector counts on the three components. Comparisons, && || ! and the ternary (c ? a : b) give 1 or 0.
- Functions: sin, cos, tan, asin, acos, atan, atan2, sqrt, abs, sign, floor, ceil, fract, exp, log, pow, min, max, clamp, mix, length, normalize, dot, cross, distance, vec, noise (the Noise Texture, Fac), vnoise (its Color as a vector) and rand (a number between 0 and 1 from a number or vector). PI is the constant.
- A new attribute is Float or Vector by the first value it gets; an existing one keeps its type. Errors say the column and let the mesh pass.
- Blender has no such node: in a .blend file it shows in the report of unsupported nodes.
@example Geo.NodeGroupInput:Geometry > TlenderGeometryNodeWrangle:Geometry; TlenderGeometryNodeWrangle:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInstanceOnPoints
@tags geometria instancia instanciar pontos instance on points copiar espalhar
Places an instance of the Instance geometry on each selected point (of the mesh, point cloud and curves), with each point's rotation and scale. The output holds only the instances; the points' attributes go to them.
in Points: The points where the instances go.
in Selection: Which points get an instance (a field; 1 all).
in Instance: The instanced geometry (shared, not copied).
in Rotation: Each instance's rotation (XYZ Euler, a field).
in Scale: Each instance's scale (a field).
out Instances: The instances.
@example GeometryNodeMeshLine:Mesh > GeometryNodeInstanceOnPoints:Points; GeometryNodeInstanceOnPoints:Instances > Geo.NodeGroupOutput:Geometry

@node GeometryNodeDistributePointsOnFaces
@tags geometria distribuir pontos faces scatter espalhar aleatorio densidade semente
Scatters points at random over the mesh's selected faces: on average Density points per square meter, each triangle with its own random sequence from the Seed. The same seed gives the same points.
prop Método: Random (Poisson Disk not yet).
in Mesh: The mesh.
in Selection: On which faces (a field; 1 all).
in Density: Points per square meter.
in Seed: Changes the places drawn.
out Points: The point cloud.
out Normal: The normal of each point's face (a field).
out Rotation: The rotation that takes +Z to the normal (a field, XYZ Euler).
- The points are not Blender's (another draw); the average count is the same.
@example GeometryNodeMeshGrid:Mesh > GeometryNodeDistributePointsOnFaces:Mesh; GeometryNodeDistributePointsOnFaces:Points > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshGrid
@tags geometria malha primitiva grade grid plano
A flat grid of quads in the XY plane, centered on the origin.
in Size X: The width.
in Size Y: The length.
in Vertices X: Vertices along X.
in Vertices Y: Vertices along Y.
out Mesh: The grid.
@example GeometryNodeMeshGrid:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCube
@tags geometria malha primitiva cubo caixa box
A box centered on the origin, with as many vertices as wanted on each side.
in Size: The size in X, Y and Z.
in Vertices X: Vertices along X.
in Vertices Y: Vertices along Y.
in Vertices Z: Vertices along Z.
out Mesh: The box.
@example GeometryNodeMeshCube:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshUVSphere
@tags geometria malha primitiva esfera uv sphere
A sphere of segments (around) and rings (pole to pole).
in Segments: The divisions around.
in Rings: The divisions pole to pole.
in Radius: The radius.
out Mesh: The sphere.
@example GeometryNodeMeshUVSphere:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshIcoSphere
@tags geometria malha primitiva icoesfera ico sphere triangulos
A sphere of even triangles: Subdivisions 1 is the icosahedron (poles on the Z axis, as Blender's); each level splits the triangles in four.
in Radius: The radius.
in Subdivisions: 1 the icosahedron; each level more splits each triangle in four.
out Mesh: The sphere.
@example GeometryNodeMeshIcoSphere:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCylinder
@tags geometria malha primitiva cilindro cylinder
A cylinder standing on the Z axis, centered on the origin.
prop Tipo de tampa: None, N-Gon (one face) or Triangle Fan (a vertex at the center).
in Vertices: Vertices around.
in Side Segments: Rings of faces on the side.
in Radius: The radius.
in Depth: The height.
out Mesh: The cylinder.
@example GeometryNodeMeshCylinder:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCone
@tags geometria malha primitiva cone tronco cone
A cone standing on the Z axis with its base at z = 0 (as Blender's): a zero Radius Top makes a tip; above zero, a frustum.
prop Tipo de tampa: None, N-Gon (one face) or Triangle Fan (a vertex at the center).
in Vertices: Vertices around.
in Side Segments: Rings of faces on the side.
in Radius Top: The radius at the top (0: the tip).
in Radius Bottom: The radius at the bottom.
in Depth: The height.
out Mesh: The cone.
@example GeometryNodeMeshCone:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshLine
@tags geometria malha primitiva linha line vertices arestas
Vertices in a line joined by edges: the first at the Start, each one the Offset after the previous.
in Count: How many vertices.
in Start Location: Where the first one is.
in Offset: The step from one to the next.
out Mesh: The line.
@example GeometryNodeMeshLine:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCircle
@tags geometria malha primitiva circulo circle anel
A ring of vertices in the XY plane.
prop Tipo de tampa: None, N-Gon (one face) or Triangle Fan (a vertex at the center).
in Vertices: Vertices around.
in Radius: The radius.
out Mesh: The circle.
@example GeometryNodeMeshCircle:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCurvePrimitiveLine
@tags geometria curva primitiva linha reta line
A straight two point curve, from Start to End.
in Start: The first point.
in End: The last point.
out Curve: The curve.
@example GeometryNodeCurvePrimitiveLine:Curve > GeometryNodeCurveToMesh:Curve; GeometryNodeCurveToMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCurvePrimitiveCircle
@tags geometria curva primitiva circulo circle fechada perfil
A closed circle curve in the XY plane (a good profile for Curve to Mesh).
in Resolution: How many points.
in Radius: The radius.
out Curve: The curve.
@example GeometryNodeCurvePrimitiveCircle:Curve > GeometryNodeCurveToMesh:Profile Curve; GeometryNodeCurveToMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCurveToMesh
@tags geometria curva malha varrer sweep perfil tubo curve to mesh
Sweeps the Profile Curve along each curve and makes a mesh: the profile's X goes along the curve's normal, Y along the binormal (the normal carried from point to point without twist). Without a profile, the mesh is the curve's edges.
in Curve: The curves the profile follows.
in Profile Curve: The section (each of its curves becomes a tube).
in Scale: The profile's scale at each point (a field).
in Fill Caps: Closes the ends of an open curve when the profile is closed.
out Mesh: The mesh.
@example GeometryNodeCurvePrimitiveCircle:Curve > GeometryNodeCurveToMesh:Curve; GeometryNodeCurveToMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeExtrudeMesh
@tags geometria malha extrudar extrude faces arestas vertices
Extrudes the selected vertices, edges or faces by the Offset (unlinked, the normal) times the Offset Scale. Faces: one by one (Individual) or as regions (the borders get sides; the inner vertices only move).
prop Modo: Vertices (a new edge each), Edges (a quad each) or Faces.
in Mesh: The mesh.
in Selection: What to extrude (a field on the mode's domain).
in Offset: Where to (a field; unlinked, the normal).
in Offset Scale: How far (multiplies the Offset; a field).
in Individual: Each face alone instead of regions.
out Mesh: The extruded mesh.
out Top: The top faces (a face field; Faces mode).
out Side: The side faces (a face field; Faces mode).
@example Geo.NodeGroupInput:Geometry > GeometryNodeExtrudeMesh:Mesh; GeometryNodeExtrudeMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSubdivideMesh
@tags geometria malha subdividir subdivide dividir faces
Splits each face into quads (once per level) without smoothing: the shape stays the same.
in Mesh: The mesh.
in Level: How many times.
out Mesh: The subdivided mesh.
- The attributes don't go through the subdivision yet.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSubdivideMesh:Mesh; GeometryNodeSubdivideMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSubdivisionSurface
@tags geometria malha subdivisao suavizar catmull clark subsurf
Subdivides and smooths (Catmull-Clark), as the Subdivision Surface modifier, on the limit surface.
in Mesh: The mesh.
in Level: How many times.
out Mesh: The smoothed mesh.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSubdivisionSurface:Mesh; GeometryNodeSubdivisionSurface:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshBoolean
@tags geometria malha booleano boolean uniao diferenca intersecao cortar
Intersection, union or difference of closed meshes, with the Boolean modifier's exact solver.
prop Operação: Intersect, Union or Difference (Mesh 1 minus the others).
in Mesh 1: The first mesh.
in Mesh 2: The others (several links joined).
out Mesh: The result.
@example GeometryNodeMeshCube:Mesh > GeometryNodeMeshBoolean:Mesh 1; GeometryNodeMeshBoolean:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSwitch
@tags geometria chave switch escolher condicao se
Passes on the True input when the Switch is on, else the False one. For numbers and vectors it takes fields (chooses per element); for geometry, only the chosen one is evaluated.
prop Tipo: Float, Vector or Geometry.
in Switch: The switch (a field for numbers and vectors).
in False: The number with the switch off.
in True: The number with the switch on.
in False_001: The vector with the switch off.
in True_001: The vector with the switch on.
in False_002: The geometry with the switch off.
in True_002: The geometry with the switch on.
out Output: The chosen number.
out Output_001: The chosen vector.
out Output_002: The chosen geometry.
@example GeometryNodeSwitch:Output_002 > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCaptureAttribute
@tags geometria capturar atributo capture guardar campo
Evaluates a field on the geometry (on the chosen domain) and keeps the value in it: the Attribute output reads that value even after the geometry changes (a normal captured before moving the points stays the one from before).
prop Tipo de dado: Float or Vector.
prop Domínio: Where to evaluate and keep: Point, Edge, Face, Face Corner, Spline or Instance.
in Geometry: The geometry.
in Value: The field (Float).
in Value_001: The field (Vector).
out Geometry: The geometry with the value kept.
out Attribute: The kept value (Float).
out Attribute_001: The kept value (Vector).
@example Geo.NodeGroupInput:Geometry > GeometryNodeCaptureAttribute:Geometry; GeometryNodeCaptureAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeRealizeInstances
@tags geometria realizar instancias realize copias reais
Replaces the instances by real copies of their geometries (moved by each one's transform), joined with the rest of the geometry.
in Geometry: The geometry with instances.
out Geometry: The geometry without instances.
- The instances' attributes don't reach the copies yet.
@example GeometryNodeInstanceOnPoints:Instances > GeometryNodeRealizeInstances:Geometry; GeometryNodeRealizeInstances:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeRepeatInput
@tags geometria repeticao repeat zona loop laco iteracao
The start of a repeat zone (comes with the Repeat Output, paired): the nodes between the two run Iterations times, and each pass's geometry goes into the next.
in Iterations: How many passes (0: the geometry passes).
in Item_0: The first pass's geometry.
out Iteration: The pass's number, from 0.
out Item_0: This pass's geometry.
@example Geo.NodeGroupInput:Geometry > GeometryNodeRepeatInput:Item_0

@node GeometryNodeRepeatOutput
@tags geometria repeticao repeat zona loop saida
The end of a repeat zone: takes each pass's geometry and, after the last one, passes it on.
in Item_0: The geometry at the pass's end.
out Item_0: The geometry after all the passes.
@example GeometryNodeRepeatOutput:Item_0 > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSimulationInput
@tags geometria simulacao simulation zona quadro tempo estado
The start of a simulation zone (comes with the Simulation Output): on the scene's first frame the geometry that comes in; on the next ones, what the zone gave on the frame before. The computed frames are kept (Simulation tab, Scene simulations; Clear caches starts again).
in Item_0: The first frame's geometry.
out Delta Time: The time since the previous frame in seconds (0 on the first).
out Item_0: The previous frame's state.
- Changing the tree starts again from the first frame; a jump ahead computes the frames in between.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSimulationInput:Item_0

@node GeometryNodeSimulationOutput
@tags geometria simulacao simulation zona saida estado pular
The end of a simulation zone: this frame's state, kept for the next one.
in Skip: On: the state stays as it was (the zone doesn't run).
in Item_0: The new state.
out Item_0: This frame's state.
@example GeometryNodeSimulationOutput:Item_0 > Geo.NodeGroupOutput:Geometry
