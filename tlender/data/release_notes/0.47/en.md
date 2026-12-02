# Tlender 0.47
@date 2026-11-24
@summary Tlender's source code is now open (GPL v3), and the episode editor starts with no folder picked.

These are the release notes for version 0.47.

## Open source {#codigo-aberto}
@kind novo
Tlender's source code is now public, at github.com/Nathan3DAnimator/tlender-source, under the GPL-3.0-or-later license
(the same family as Blender's), with an extra permission for NVIDIA DLSS, DirectML and ARCore. Anyone can read, build and
study the program. The DLSS SDK can't be included (NVIDIA's license doesn't allow it), so a script downloads its files
straight from NVIDIA's repository at build time. A build of the public code sends no reports or usage data; updates
still come only from the official releases, signed by the author.

## Episode editor with no folder picked {#episodios}
@kind correcao
The episode editor opened pointing at a folder that only existed on the author's computer, and showed "the series folder
was not found". It now starts with no folder: pick the series folder once and it is remembered in the program's
settings.

