# Tlender 0.10
@date 2026-10-29
@summary Crowds built with nodes, per-bone simulation, World skies and fog fixed, DLSS without a black screen, lighter rain and a new-version notice you won't miss.

These are the release notes of version 0.10. Each item says what changed and, for optimizations, the numbers before and now.

## Crowds: the Crowd workspace {#crowd}
@kind novo
A new **Crowd** workspace builds crowds with nodes. Each agent type can be a character with its animations or an object,
with weights and scale, color and time variation. Agents are spread over an area, a mesh or along a curve with a minimum
spacing, and stay on the ground following its relief. They go to a target, follow a path, walk in a direction or wander,
walking or running.
- Each type has its own anim graph: idle, walk and run by speed, with blends between them.
- The animations' root motion moves the agents without snapping back when the cycle repeats, and playback follows the
  speed so the feet don't slide.
- Agents avoid each other, repellers (which also mark where agents are not spawned) and walls.
- Thousands of agents play in real time in the viewport, with cache and bake, and render on the CPU, the GPU and
  Real-Time.
- The Demonstration template comes with a ready scene.

| Agents | Simulation step |
|---|---|
| 1,000 | 0.77 ms |
| 5,000 | 1.93 ms |
| 10,000 | 3.67 ms |

## Per-bone simulation {#bone-sim}
@kind novo
New **Bone Simulation** tab in the Properties. Each bone has its own simulation: spring/jiggle for fat, belly and
breasts; chain for tails, hair, ropes and ears; hanging for earrings and bags; or collider only. It has presets,
collision with the body and angle limits.
- Copy the physics between bones: Copy/Paste, Copy to Selected and the X mirror.
- The simulation runs on top of the **Animated** layer (the keys): animate first and turn the simulation on later.
- Keyable influence, an option to show only the animation, bake to keys on a layer of its own and undo the bake.
- The simulation restarts at the start of the timeline and gives the same result when you scrub.

## Rain: real-time wetness and running drops {#rain}
@kind novo
Rain wetness shows every frame in Real-Time and in the rendered viewport. What comes into the rain gets wet little by
little, what gets covered dries (Drying Time), and the drops hitting surfaces leave splashes. Glass and walls get drops
that stay and drops that run down leaving a trail, and the glass is seen through them. The drops come from the rain
itself or from the new Rain Drops node. There are two new material presets: Glass with Raindrops and Wall with Raindrops.

## Moving and animating with rain on {#rain-move}
@kind desempenho
Moving objects, animating and playing with the rain on no longer stalls. The rain map is updated only where it changed,
on a thread, and Real-Time no longer converts the scene on every move.

| With rain on | Before | Now |
|---|---|---|
| Moving a box | 459 ms | 2.4 ms |
| Moving in Real-Time | 649 ms | 8.5 ms |
| Playing in Real-Time, per frame | 680 ms | 5.6 ms |
| Playing with a rain preset's sky (wind-blown clouds), per frame | 461 ms | 8.5 ms |

## World skies fixed {#sky}
@kind correcao
The sky presets now show real clouds, from a few clouds to a covered sky. Storm and rain are dark, clouds show down to
the horizon and the day/night cycle starts in daylight. The result is the same in Ray Tracing (CPU and GPU) and
Real-Time. Material Preview shows the World's sky and turns on Scene World when you pick a preset.

| Sky above 20° with clouds | Before | Now |
|---|---|---|
| Noon | 0% | 25% |
| Sunset | 5% | 28% |
| Partly cloudy | 100% (flat) | 61% |

## Light volumetric fog in Real-Time {#fog}
@kind desempenho
The World's Volume becomes a froxel volumetric fog in Real-Time, Unreal style, with the lights and shadows. Before, that
engine ignored it. Material Preview shows the height fog. The fog costs 2.3 ms per frame at 1080p and 0.3 ms at 640×360.

## DLSS and TSR without a black screen {#dlss}
@kind correcao
DLSS (Super Resolution and Ray Reconstruction) in the Real-Time engine no longer turns the image black. The viewport
shows which upscaler is running and, when DLSS can't run, says why and falls back to TSR.

## Fewer trails when moving the camera {#ghosting}
@kind melhoria
While the camera moves, the image has fewer trails and looks less "faceted", especially near lights. Diffuse light keeps
its history when only the camera moves, and reflections no longer smear. The table shows the per-frame error against a
reference image.

| Moving camera | Before | Now |
|---|---|---|
| Native | 4.5% | 3.4% |
| TSR at 50% | 4.9% | 3.8% |
| Automatic resolution changing | 6.0% | 3.5% |
| DLSS SR | black | 3.6% |
| Indirect light only | 23.8% | 9.4% |

## GPU hang with rain {#device-lost}
@kind correcao
Rotating an object with rain on could hang the graphics card (VK_ERROR_DEVICE_LOST): the rain freed buffers of a frame
the GPU was still going to use. This is fixed.

## No console window {#console}
@kind melhoria
Tlender opens without the console window. The log goes to `logs/tlender.log`, next to the `crashes` folder. For
debugging, `tlender.exe --console` shows the console.

## Calmer opening animation {#intro}
@kind melhoria
The opening animation is calmer and takes about 5.9 seconds. Each stage (simulation, modeling, texturing and animation)
has its own time and its name under the mark. The brush paints the T stroke by stroke, with clouds of paint, and the
color only shows where it passes. The program keeps loading behind it, and a click or a key skips the animation.

## New-version notice that stands out {#update}
@kind melhoria
When there is a new version, the splash screen shows a card in the accent color with the version, a summary of what's new
and the Update and Later buttons. A badge stays in the status bar until you update or skip that version.
