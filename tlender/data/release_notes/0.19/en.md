# Tlender 0.19
@date 2026-11-04
@summary The Animation Timeline reorganized: tools in color-coded groups with icons and a column of names.

These are the release notes of version 0.19. Thanks to everyone who sent reports and suggestions!

## An organized Animation Timeline {#animtl-groups}
@kind melhoria
The Animation Timeline's tools were all mixed up in three rows of buttons. Now they sit in a single row, in groups with
a color and a name: Blend (violet), Keys (blue), Time (orange), Pose (green), Type (pink), View (teal), Markers
(yellow) and Output (red, the Playblast). Each tool became an icon in its group's color, and toggles that are on are
filled with that color. The loose fields and checkboxes (Retime, Stagger and Overlap frames, the reducer's tolerance,
keys every N frames, Stepped, Cycle...) moved to each group's ▾ menu, and each tool's tooltip shows the value it will
use. In narrow areas the group names hide and each group moves whole to the next row. (Suggestion #85.)

## A column of names next to the keys {#animtl-names}
@kind melhoria
To the left of the keys there is now a column with the current frame, the Summary row, each animated bone or object
with its icon, and the Markers. Before, the name was drawn over the keys. Clicking a name selects all the keys of that
bone or object (Shift adds); clicking Summary selects them all.
