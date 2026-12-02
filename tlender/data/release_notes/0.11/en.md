# Tlender 0.11
@date 2026-10-29
@summary Storms with lightning, rain and snow that follow everything, background tracking, complete crowds, Real-Time at ~1 s per frame and Blender rigs as in Blender.

These are the release notes of version 0.11. Each item says what changed and, for optimizations, the numbers before and now.

## Storms and lightning in the World {#storm}
@kind novo
The World now has real storms: cumulonimbus with a flat, dark base, defined towers, an anvil spread by the upper wind,
an overshooting top, a shelf cloud, mammatus and distant rain shafts. They work by day and at night and move with the
wind, which now has gusts and changes with height.
- Realistic lightning, random or placed at a frame: the branched channel comes down as a stepped leader and flickers
  with its return strokes, or stays inside the cloud as a flash only.
- Lightning lights the clouds and the scene for real in the three renderers, with shadows cast away from the strike.
- You control everything: frequency, seed, area, branching, duration, return strokes, glow in the clouds and the scene.
- The World panel is now in sections (Sky, Clouds, Wind, Storm, Lightning, Rain) with weather presets: Clear Sky, Storm
  by Day, at Night and at Sunset, Distant Supercell and Squall Line.

## Sky: horizon fixed {#sky-edge}
@kind correcao
Fixed the smeared band of clouds on the horizon, at the World's edges, during playback. Overcast skies got relief on
their base.

## Rain and snow that follow everything {#rain-snow}
@kind novo
- An animated character in the rain carries the drops and the water in the same frame. They used to lag behind and take
  a while to catch up.
- Whoever leaves a shelter stays wet, drips and dries little by little, with drying and porosity per object and
  following the rain's density.
- Drops stick to the object, run with gravity and the motion's inertia, and fall when they come off.
- Splashes take the surface's shape and the drop's angle.
- New nodes: **Wet Shader** (goes at the end of the shader chain, with a mask output) and **Snowy Shader**.
- Rain follows the force fields.
- Snow: fluttering flakes, wind, a cover gathering on surfaces and the Light Snow, Snow and Blizzard presets.

## Motion tracking in the background {#tracking}
@kind melhoria
Everything Automatic, tracking, the camera solve and the scene reconstruction run in the background. The program stays
free, the progress shows in the header and you can cancel.
- The scene reconstruction is much more faithful: dense depth maps, a complete mesh with the small holes closed and the
  footage's colors (three times more surface). Quality from Draft to Maximum in Scene > Reconstruction.
- The unknown focal length is also found in upright phone videos.

## Tracking: camera, background and orientation fixed {#tracking-fix}
@kind correcao
- The camera no longer stands still at the start of the clip when the good tracks only begin midway. The solver solves
  the whole clip, and frames it can't solve show in Solve with the reason.
- The footage behind the camera lines up with the 3D: without the lens distortion and on the right frame.
- In the Rendered view, in any engine, the background is sharp and doesn't go through DLSS/TSR or the denoiser.
- The scene set up stands as in Blender: the floor on the XY plane, Z up and the camera looking ahead.

## Complete crowds {#crowd}
@kind novo
- A navmesh with flow fields: agents reach one or several goals around walls, mazes and hills, avoiding or forbidding
  areas.
- ORCA (RVO2) avoidance between agents.
- Foot IK: feet step on ramps and stairs and the hips lower.
- Per-material colors varying per agent (skin tones, hair, palettes) in the viewport and every renderer.
- Shadows in Solid mode, mesh LODs and impostors for tens of thousands of agents with a smooth viewport.
- Disk bake (opens without simulating) and crowd export to Alembic and USD.
- The crowd now moves in the Real-Time viewport.

## Real-Time at ~1 s per frame {#realtime}
@kind desempenho
F12 and each Ctrl+F12 frame in Real-Time take about 1 second, with the new **Final Render Time** setting (1 s by
default; 0 = no limit). The render fits its internal resolution and frame count to the time on its own, keeps the scene
and the light cache between animation frames and writes the files in the background.

| Real-Time | Before | Now |
|---|---|---|
| F12 and each Ctrl+F12 frame | 8 to 13 s | ~1 s |

## DLSS without white dots {#dlss}
@kind correcao
DLSS Ray Reconstruction in the Real-Time viewport no longer shows the white and colored dots (fireflies): about 85%
fewer with a still camera and 65% fewer while moving.

## Blender rigs as in Blender {#blend-rigs}
@kind melhoria
- Drivers with a Generator modifier (Rigify's IK/FK switch), bone inheritance modes (scale, Hinge, Local Location,
  Relative Parenting), Euler orders and constraint mix modes.
- Exact Stretch To and Preserve Volume (dual quaternions, on the GPU too): rigs that blew up on import now come in right.
- Rigify and Auto Rig Pro rigs match Blender within 0.3 mm.
- Shape keys work on meshes with a Mirror or Subdivision before the Armature, with drivers and animation.

| Character with a rig imported from Blender | Before | Now |
|---|---|---|
| Evaluation per frame | 47 ms | 15 ms |

## Bone simulation: VRM and collision {#bone-sim}
@kind melhoria
- **VRM** spring bones: opening a .vrm (or a glTF with VRMC_springBone, VRM 1.0 and 0.x) brings hair, clothes and
  accessories with the Bone Simulation ready and the body's colliders. The simulation goes back to glTF/VRM on export.
- The jiggle spring collides with the whole bone, not only its tip.
- After the bake, the bones' constraints no longer add up over the keys.
- Selecting bones in the viewport is an undo step, as in Blender: undoing the bake no longer changes the active bone.

## Number fields like Blender's {#limits}
@kind melhoria
The slider and dragging stop at the usual limit, but typing (or math, or pasting) goes past it: 200000 samples, a 250%
resolution, 10 subdivision levels. Only the limits that make no sense to cross remain (negative counts, negative radii,
0 to 1 factors). Values past the slider are saved and opened again.

## GPU hang with rain confirmed fixed {#device-lost}
@kind correcao
The graphics card hang (VK_ERROR_DEVICE_LOST) when turning on the rain with an animated character, reported in versions
0.08 and 0.09, no longer happens.
