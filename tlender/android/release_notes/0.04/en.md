# Tlender Mobile 0.04
@date 2026-11-04
@summary Updating from the app works, the opening animation came to the phone and node text fits its boxes.

These are the release notes of Tlender Mobile 0.04: updating from the app itself, the animated opening and readable
nodes on the phone.

## Update from the app {#mobile-update}
@kind correcao
Updating from Tlender Mobile failed with "The update was not downloaded: could not read the package": the phone could
not check the downloaded package's signature. Now it downloads, checks it and opens Android's installer (the first time,
Android asks for permission to install apps from this source). If you have 0.03 or older, install this version once from
the release page; the next ones arrive through the app.

## Opening animation {#mobile-intro}
@kind novo
The animation of the Tlender mark that opens the program on the PC (the particles, the mesh, the paint and the ring, with
each stage's name) now also plays when Tlender Mobile opens, full screen while the app loads. A tap skips it.

## Node text at the right size {#node-text-scale}
@kind correcao
On the phone the text of the nodes (materials, world, compositor, simulation, crowd, AnimGraph) came out about three
times bigger than their boxes and broke the nodes' layout. Now the text follows the editor's zoom, the same size as the
boxes and fields.
