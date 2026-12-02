# Tlender 0.26
@date 2026-11-14
@summary Cleaner, faster rendering: a sharp view without DLSS, light tree, Realtime without white dots, glass eyes and fur from .blend; toolbars in columns, modifier-key hints and node arranging.

These are the release notes for version 0.26: the three renderers with less noise and a more faithful image, the fur of
characters from Blender and an interface that is easier to arrange.

## A sharp Rendered view without DLSS {#pt-sharp}
@kind correcao
Without DLSS, Ray Tracing and Render X showed a blurry view: the Pixel Size preference could be at 8 (1/8 of the
resolution). It goes back to Automatic, which now renders every pixel like Blender, the options say what they do and the
view tells you when it is at a reduced resolution. The image shows the fine noise that clears up, like other programs.

## Light tree {#pt-lighttree}
@kind desempenho
Scenes with many lights come out much cleaner: with 257 lights, noise drops 4.5× at 64 samples for about 10% more time. This applies to Ray Tracing and Render X.

## Realtime without white dots {#rt-fireflies}
@kind correcao
With DLSS or TSR, scenes with many small lights were full of white dots, especially with the camera moving. Direct light
now goes through the engine's filter before DLSS Ray Reconstruction, which also receives each ray's distance: in a test
scene the dots dropped from 1937 to 50 per frame with the camera moving, and from 123 to 16 standing still.

## Glass eyes and emission in Realtime {#rt-glass}
@kind correcao
Behind glass (an eye's cornea), Realtime now follows the ray like Ray Tracing: the iris shows its real colors and
streaks instead of a black disc. Reflections and refractions show real procedural emission.

## Fur from .blend {#blend-fur}
@kind novo
Characters with particle fur from Blender (like Foxy) arrive with their fur: the same number of strands, length and
color, Subdivision applied before the particles and the fur's drivers going back and forth in .blend. In Realtime the
strands now spread over the whole body instead of one patch.

## Toolbars in columns {#ui-columns}
@kind melhoria
Toolbar categories can sit side by side: drag a category next to another and they rearrange, like the windows. The
default has 3 columns, and you can go back to the default.

## Shift, Ctrl and Alt shortcuts in the status bar {#ui-modifiers}
@kind novo
Holding Shift, Ctrl, Alt (or a combination), the status bar shows what you can do with them in the editor and mode under
the mouse, taken from the active shortcut profile.

## Arrange nodes {#nodes-arrange}
@kind novo
In every node editor, the Arrange button makes the graph readable at once (columns by the order of the nodes, no
crossing links), with undo. Keys for the selected ones: Shift+O arrange all, Ctrl+Shift+O the selected, Shift+Alt+H in a
row, Shift+Alt+V in a column (Ctrl+Shift+Alt+V in the Maya profile), Ctrl+Alt+H/V distribute and Shift+Alt+J stack.

## Anonymous usage data {#usage}
@kind novo
On first launch, a window asks permission to send anonymous usage data: only the country and state where the program is
opened, with a random identifier created on the device. No IP or personal data is stored. The Allow and Not now buttons
carry the same weight, and the choice can be changed in Preferences > Interface. Without permission, nothing is sent.

## Update size {#update-size}
@kind correcao
When downloading an update, the window always showed the size of the whole package. It now shows the size of what is
actually downloaded (only the files that changed).
