# Tlender 0.22
@date 2026-11-10
@summary Voxel liquids and gases, Minecraft style, and Tlender closes at once, without freezing.

These are the release notes of version 0.22: the voxel fluid simulation and a fix to closing the program on PC.

## Voxel liquids and gases, Minecraft style {#voxel-fluids}
@kind novo
A new simulation in the Physics tab, **Voxels**: water, lava, smoke and gases simulated block by block, like in
Minecraft. A box becomes the block world (its mesh shows the blocks of every frame, with the sloped top of Minecraft's
water), other meshes become sources, and every visible mesh inside the box is solid. Water follows Minecraft's rules:
the source never runs out, each flowing block loses one level up to 7 blocks, falls straight down, looks for the
nearest drop and two sources make a third (infinite water). The mass rule keeps the volume and fills a basin level. Gas
rises (or sinks, if heavy), spreads and fades. Everything is deterministic, plays in real time (64³ blocks at ~10 ms
per frame), stays in the cache and can be baked. Ready-made in Add > Simulation > Voxels (cascade, filling pool, lava,
smoke, heavy gas, hot spring, infinite water) and in Object > Quick Effects.

## Closing without freezing {#close-no-freeze}
@kind correcao
After an update, Tlender prepares the Real-Time engine's GPU kernels in the background, and the driver can take minutes
on it. If you closed the program meanwhile, the window stayed frozen at "Not responding" for up to a minute and a half,
waiting for the driver to finish. Now the window goes away as soon as you close it and the program exits in a few
seconds. The kernels already prepared stay saved, and the rest are prepared the next time you open it.
