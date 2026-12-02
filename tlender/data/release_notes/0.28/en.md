# Tlender 0.28
@date 2026-11-14
@summary No more waiting for GPU kernels: an image right away in F12 and the Rendered view, background compiling, a cache per kernel and a real progress bar. Portals were removed.

These are the release notes for version 0.28: the wait for GPU kernels to compile is almost gone.

## An image right away {#kernels-preview}
@kind desempenho
F12 and the Rendered view show the image almost at once (in the test scene, from 34.8 s to 0.6 s) with a preview of
simplified materials while the full kernel finishes, and switch to it on their own, with no black screen. The final
image is the same as if you had waited.

## Kernels in the background, kept {#kernels-cache}
@kind desempenho
Kernels compile in the background without blocking anything, starting with what the open scene uses. They are kept one
by one: the second launch has everything ready in 0.3 s, and after an update only what changed recompiles. The cache
takes less space (118 MB instead of 296 MB) and cleans itself. On the first launch of this version the old cache is
removed and everything compiles once, in the background.

## Realtime compiles faster {#kernels-realtime}
@kind desempenho
Realtime compiles only the node groups the scene uses: from F12 to the image, from 128 s to 56 s in a scene with many
nodes.

## A real progress bar {#kernels-bar}
@kind correcao
The "Compiling GPU kernels" bar used to sit still. It now moves with the actual time and says what is compiling and how
much is left (for example, "scene kernel: 86%, ~2 s left").

## Portals removed {#portals-removed}
@kind melhoria
The portals between scenes from 0.27 were removed. Files saved with portals still open: the portal goes away, with a
warning. Several scenes, View Layers and a scene inside a scene stay.
