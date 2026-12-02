# Tlender 0.09
@date 2026-10-29
@summary An opening animation, Tlender opens almost twice as fast, the compositor crash with Motion Tracking fixed and progress in Everything Automatic.

These are the release notes of version 0.09. Each item says what changed and, for optimizations, the numbers before and now.

## Opening animation {#intro}
@kind novo
While the program loads, the Tlender mark forms on the screen, with no background, telling what the program does:
particles fly in and become the vertices (simulation), edges join them into a wireframe that turns to the front
(modeling), clay rises through the T and a brush paints its colors on (texturing), and the ring is drawn along its path
with keyframes and a timeline (animation), shedding sparks. Then a shine and the program appears.
- A click skips the animation.
- Preferences > Interface > Opening animation turns it on and off.
![The phases of the opening animation](abertura.png)

## Tlender opens faster {#startup}
@kind desempenho
The time to the first screen dropped almost by half. DLSS now starts in the background (until it is ready, the
viewport denoiser is OIDN), the icons are drawn in parallel, the viewport pipelines are kept in a cache on disk, the
smoke's GPU device is only made when a smoke simulation runs, and the render's tables are built while the graphics card
starts. The main window only shows with its first frame ready.

| Step | Before | Now |
|---|---|---|
| To the first screen | 4.3 s | 2.5 s |
| Icons | 202 ms | 27 ms |
| Volume and smoke view | 190 ms | 1.5 ms |
| First frame | 290 ms | 60 ms |

## Compositor crash with Motion Tracking {#compositor-crash}
@kind correcao
After Motion Tracking's Everything Automatic, scrolling the timeline could close the program: the compositor was still
reading the clip's frames on a thread while the timeline changed them. Now the change only cancels the composition in
progress, which starts again with the new frames.

## Everything Automatic with progress {#tracking-progress}
@kind melhoria
Motion Tracking's Everything Automatic shows its progress bar moving the whole time, with the step it is on ("2 of 5:
solving the camera and lens"), and the window no longer freezes while the camera is solved. Esc cancels.

## Manual of the simulation nodes {#sim-manual}
@kind melhoria
The manual's node reference gained the Simulation family: the 24 nodes of the Simulation workspace, each with every
input explained and an example. F1 over a node in the editor opens its page.

## Damaged Ogg audio files {#ogg}
@kind correcao
A damaged Ogg file could take 5 to 10 seconds to be refused by the Windows decoder. Tlender now checks the file's pages
first: it uses only the good part and refuses a file with none at once.

## Scattered VDB volumes {#vdb}
@kind correcao
A VDB grid with parts very far from each other (a stray piece far away, for example) was left out of the render. Now it
renders normally, on the CPU and on the GPU.
