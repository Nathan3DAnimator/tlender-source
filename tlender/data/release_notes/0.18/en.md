# Tlender 0.18
@date 2026-11-04
@summary F with edges without faces in Edit Mode, and updates that download only the files that changed.

These are the release notes of version 0.18. Thanks to everyone who sent reports and suggestions!

## F with edges without faces {#fill-loose}
@kind correcao
Extruding a vertex of the cube and pressing F with the new edge and an edge of the cube did nothing: edges without
faces were left out of the Edit Mode tools. Now F makes the face (here, the triangle), and the other tools also see
the selected edges without faces.

## Smaller updates {#delta-update}
@kind melhoria
When updating, Tlender compares the installed files with the signed list of the new version and downloads only the
changed and new ones instead of the whole package (what doesn't change, like the DLSS libraries and the SAM 2 models,
stays). Every file is checked; if anything doesn't match, it downloads the whole package as before. It works from the
next update after this version.
