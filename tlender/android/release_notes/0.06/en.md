# Tlender Mobile 0.06
@date 2026-11-10
@summary Voxel liquids and gases, Minecraft style.

These are the release notes of version 0.06 of Tlender Mobile: the voxel fluid simulation, the same as on PC.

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
