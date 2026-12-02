# Tlender Mobile 0.20
@date 2026-11-21
@summary The mocap face on characters with only a jaw, eyes and eyelids; the Retarget keeps the rig's Limit Rotation and Limit Location.

These are the release notes of version 0.20 of Tlender Mobile: the mocap face on any character and the rig's limits.

## Face on characters with parts {#rosto-partes}
@kind novo
A character with only part of a face (jaw, eyes and eyelids as bones, no lips or shape keys) gets the mocap face on what
it has: the mouth opens with the jaw, the eyes look left and right and up and down as in the video, and the eyelids blink
and squint. The eyelids' closing angle is measured on the rig itself. Expression shape keys together with eyes on bones
(as in the series' characters) work too. What the character lacks goes to the nearest part (closing the mouth with the
jaw, the middle of the brow with its sides).

## Rig limits in the Retarget {#limites-rig}
@kind novo
When a bone of the character has **Limit Rotation** or **Limit Location** (in local space), the Retarget, the bake and the
face write the keys inside those limits, as the rig would: no key goes past a limit and the bones below make up for what
the one above could not do. A face panel slider stops at its end, and an eye stops where its control allows.
