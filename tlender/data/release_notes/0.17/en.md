# Tlender 0.17
@date 2026-11-04
@summary Edit Mode's F like Blender's, selectable edges without faces, the option to get the Beta versions, R and S in the Graph Editor and the reports of Nov 3.

These are the release notes of version 0.17, made from the reports and suggestions you sent on Nov 3. Thanks to
everyone who sent them!

## F fills like in Blender {#fill}
@kind melhoria
The report "Edit Mode doesn't support F to Fill" and the request to make F work like Blender's.
- One boundary edge: F makes the face with the boundary edges next to it and leaves the edge in front selected, so the
  next F keeps closing the hole (like Blender's F2).
- Several closed loops at once: a face on each (several holes with a single F).
- Two separate edges or chains: the face between them, joining their ends without crossing. A chain and a vertex off
  it: the face goes through the vertex.
- Nets of edges with branches: a face in each closed space, without covering the outer outline, all facing the same
  way.
- Two or more selected faces become one, and F no longer makes a face on top of one that already exists.

## Edges without faces in Edit Mode {#loose-edges}
@kind melhoria
Edges that belong to no face (made with F on two vertices or by extruding vertices) are now edited like the others.
- Select them with a click, box, L and Alt+click (which takes the whole chain of loose edges).
- They show the selection color when selected, and F uses them to make faces.

## Use Tlender Beta Version {#beta-channel}
@kind novo
In Preferences > Interface, the option Use Tlender Beta Version.
- Ticked: Tlender also offers the Beta versions (the ones ending in _b) when they are newer than yours.
- Unticked: Release versions only. If you are on a Beta, it offers going back to the Release.
- Changing the option checks again right away.

## Rotate and scale keys in the Graph Editor {#graph-rotate-scale}
@kind novo
The report "R in the Graph Editor": R rotates and S scales the selected keys and handles, like in Blender, around the
pivot chosen in the header (bounding box center, 2D cursor or individual centers). Click or Enter confirms; right click
or Esc cancels.

## GG on a vertex slides any way {#vertex-slide}
@kind melhoria
The report about GG on a vertex: it only slid along the first edge. Now the edge follows the mouse's direction, like
Blender's Vertex Slide.

## Scrolling headers {#header-scroll}
@kind melhoria
On small screens, a header wider than its area scrolls sideways with the wheel or the middle mouse button, like in
Blender.

## Fixes {#fixes}
@kind correcao
- Dragging a key over another deleted the one below; now both stay while you drag and only the one you dropped takes
  the frame (Timeline, Dope Sheet and Graph Editor).
- The program could close in the Texturing tab (ID selection).
