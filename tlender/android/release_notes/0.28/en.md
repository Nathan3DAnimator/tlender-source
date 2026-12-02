# Tlender Mobile 0.28
@date 2026-11-23
@summary Limits that stop G/R/S, clearly visible selected bones, physics chains that don't jump when colliding, and fur that follows the hands.

These are the release notes for Tlender Mobile 0.28, the same as Tlender 0.46 for PC.

## Limits that stop G, R, S and the gizmo {#limites}
@kind correcao
With a Limit Location, Rotation or Scale on a bone or object, dragging past the limit let the value go past it, even
though the bone stood still at the limit; to come back you had to drag the whole excess back. The three limits now have
the **Affect Transform** option (Blender's), on by default: G, R, S, the gizmo and typed values stop the value at the
limit, and moving back answers at once. An older scene with the value already past the limit comes back with no delay on
the first drag, and X mirror respects the limits of the bone on the other side. Turned off, the value goes past and only
the result is clamped, as in Blender's default. The option comes and goes with .blend files.

## Clearly visible selected bones {#selecao}
@kind melhoria
It wasn't always clear which bone or control was selected. In Pose and Edit Mode the selected bones' wires are thicker
(custom control shapes too, which didn't change before) and, with theme colors, the selected bone is lighter and the
active one lighter still. The wires seen through meshes get thicker as well.

## Physics chains that don't jump when colliding {#colisao}
@kind correcao
A wire on Dynamic Chain (Heavy Chain) colliding with meshes jumped from side to side and, being a chain, the whole chain
went wild; next to a still sphere it kept whirling around it. The push out of the mesh became speed and bounced, and it
also whipped the link above. Now the contact removes the speed into what was hit and has some friction, the part of a
link near a head already touching the body may stay touching, and long links and fast moves are tested at more points.
On a character with two wires colliding with the body:

| Measure | Before | Now |
|---|---|---|
| Links turning more than 60° from one frame to the next | 420 | 0 |
| Largest turn of a link in one frame | 175° | 55° |

The simulation costs the same.

## Fur that follows the hands {#fur}
@kind correcao
The fur of a mesh with a Subdivision before its Armature (the hands of several .blend characters) stayed where the mesh
rests, in the air, while the hand moved. The fur now follows that mesh's pose in the viewport, in Real-time and in the
render.

## Export to Rivora Engine {#rasset}
@kind correcao
When exporting to Rivora Engine (.rasset), parts parented to a bone (Parent > Bone, directly or through objects above)
come out attached to the bone, and meshes disabled in the render and the rig's control shapes are left out.
