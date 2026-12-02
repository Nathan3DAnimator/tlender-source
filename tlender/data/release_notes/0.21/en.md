# Tlender 0.21
@date 2026-11-04
@summary Node text fits its boxes again when the interface is above 100%.

These are the release notes of version 0.21: a fix to the node editors, together with Tlender Mobile 0.04.

## Node text at the right size {#node-text-scale}
@kind correcao
With Windows' scale above 100%, or the interface's Resolution or Font Size above the default, the text of the nodes
(Shader Editor, World, Compositor, simulation and crowd nodes, AnimGraph) came out bigger than their boxes and spilled
over them. Now the text follows only the editor's zoom, the same size as the boxes and fields.
