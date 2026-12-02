# Introduction {#intro}
Tlender is a 3D editor inspired by Blender, focused on basic modeling, rigging, animation and fast rendering. This chapter covers the interface, files and how to configure the program.

## Welcome to Tlender {#welcome}
@tags start getting started about
Tlender follows Blender's conventions: the same keymap, the same defaults (units in meters, Z up, primitives of the same size) and the same Cycles light conventions. Blender users will feel at home; newcomers can read this manual in order.
What you can do:
- Model with primitives, Edit Mode and extrusion, and unwrap UVs (by hand or automatically).
- Build materials with Blender's nodes and render on the GPU or the CPU, with a denoiser.
- Rig with armatures, automatic weights, Weight Paint and bone constraints (IK, copy, limit).
- Animate with keyframes, the Dope Sheet, the Graph Editor, Maya-style animation layers and an AnimGraph with state machines.
New here? Follow [getting started](#start-here).
> Press {key:HELP} over any editor to open its page in this manual.
@see manual interface viewport-navigation

## Using this manual {#manual}
@tags help documentation search f1
The manual lives inside the program: Help > Manual, or {key:HELP} with the mouse over an editor (opens that editor's page; in the 3D Viewport, the page of the current mode).
- The left column lists chapters and topics. Click a chapter to see its overview, or its arrow to open the list.
- The search field ({key:DOC_SEARCH}) looks through titles, text and shortcuts, ignoring accents and case. Several words find the pages that contain all of them. Clicking a result opens the page at the match, highlighted in yellow.
- {key:DOC_BACK} and {key:DOC_FORWARD} (or the arrow buttons and the mouse's side buttons) go back and forward in the history.
- A- and A+ change the text size. The bar between the columns can be dragged.
- The Manual is an editor like the others: put it in an area of any workspace (editor type button) or in a floating window.
> The shortcuts in this manual are those of your keymap: if you change a shortcut in the Preferences, the manual shows the new one.
@see shortcuts preferences

## The interface {#interface}
@tags window menus top bar workspaces status
At the top are the menu bar (File, Edit, Window, Render, Help) and the workspace tabs. The 3D Viewport menus are in its header, next to the mode selector, and change with the mode: View, Select, Add and Object in Object Mode; Mesh, Vertex, Edge, Face and UV in a mesh's Edit Mode; Armature, Pose, Curve, Sculpt (with Mask and Face Sets) and Texturing in the other modes. In a narrow view they gather into one button (≡). Each workspace is an arrangement of areas for one task:
| Workspace | Used for |
|---|---|
| Layout | Modeling and setting up the scene: 3D Viewport, Outliner, Properties and Timeline. |
| Shading | Materials: Shader Editor next to a view in Material Preview. |
| UV Editing | UV Editor next to the 3D Viewport (enters Edit Mode). |
| Animation | Dope Sheet, Graph Editor, Animation Layers and Character Picker. |
| AnimGraph | The AnimGraph editor, to build animation logic. |
Tabs can be added, renamed, reordered and deleted (see Workspace tabs). {key:WORKSPACE_NEXT} and {key:WORKSPACE_PREV} switch workspaces. At the bottom, the status bar shows, as in Blender, what each mouse button and the main keys do in the editor under the mouse (it changes as you move from one editor to another, hold Shift, Ctrl or Alt, and during G/R/S, walk navigation and an area corner drag), and on the right the scene statistics (objects, vertices, faces, triangles and FPS). What runs in the background (compiling the GPU kernels, automatic weights, the denoiser) shows there too, next to the statistics: its name, the progress bar, an X to cancel when it can stop and "(+N)" when more tasks run; click it to see the list of all of them. Nothing floats over the editors.
Everywhere, as in Blender: holding Shift while dragging makes the motion 10 times finer (number fields, sliders, color wheels, G/R/S and the gizmos, nodes, keyframes, UVs, the brushes' F/Shift+F), from where it was pressed, with no jump; the middle mouse button pans every 2D editor (Ctrl + middle drag zooms) and scrolls the lists (Outliner, Properties, Manual, Asset Browser); and in any open menu or dropdown you just type to search its items (submenus included), with Up/Down, Enter and Esc.
Holding Shift, Ctrl or Alt (or several), the status bar lists the shortcuts of the keymap in use with exactly those modifiers that work in the editor and mode under the mouse (the editor's or the mode's first, then the view's and the window's), as Blender does.
@see areas workspaces

## Number fields and math {#number-fields}
@tags math expression units sum multiply driver frame continuous grab drag toggle
As in Blender, every number field (a click types the value; dragging changes it) takes math:
| Type | Result |
|---|---|
| 2*3, 10 - 2.5, 90/4, 2**3 | 6, 7.5, 22.5, 8 |
| sqrt(2), sin(pi/2), max(1, 4), round(2.6) | Python's functions: min, max, abs, floor, ceil, round, sqrt, pow, exp, log, sin, cos, tan, asin, acos, atan, atan2, radians, degrees, clamp, lerp... |
| 1m + 30cm, 1m 30cm, 1ft 6in | 1.3 m and 0.4572 m (quantities side by side add up) |
| 2cm (in a field in mm) | 20 mm: a number without a unit is in the field's unit |
| 45d, 45°, pi/2 rad | degrees; rad converts radians |
| 1min 30s, 500ms, 2lb, 36km/h | time, mass and velocity in the fields of those quantities |
| frame * 2 | the current frame |
Invalid math (division by zero, a unit of another kind) leaves the value as it was and shows the error in the status bar.
- **Quick drivers**: typing # and an expression in an animatable field (location, rotation, scale, influence, property, shape key) makes a driver with it, as in Blender: #frame follows the frame, #frame/24 the seconds, #sin(frame/10) oscillates. The field turns purple; the driver is edited in the Drivers Editor.
- **Drag toggle**: pressing a checkbox (or the Outliner's eye, camera or arrow, the on/off buttons) and dragging over the others gives them all the first one's state.
- **Continuous grab**: while dragging (G/R/S, the manipulators, navigation, nodes, keyframes, UVs), the mouse that reaches the area's edge comes back from the opposite side and the motion goes on. Turn it off in Preferences > Navigation > Keyboard and Mouse > Continuous Grab.
@see transform drivers preferences

## Areas and floating windows {#areas}
@tags split join maximize layout editor type floating window
The screen is divided into areas, each showing an editor. Everything can be rearranged:
- Drag the gap between two areas to resize them.
- The editor type button (at the left of each header) changes the area's editor and has split, maximize, close and restore-default-layout options.
- Right-click the gap to join the two areas or swap their contents.
- The corners of every area are action zones, as in Blender: over a corner the cursor becomes a crosshair. Drag from the corner into the area to split it (the line follows the mouse; a horizontal drag makes a vertical split and vice versa) or into the neighboring area to join the two (the neighbor darkens under an arrow and goes away). If the neighbor's edge is longer, it is split first so they line up.
- Shift+drag a corner copies the area into a new floating window; Ctrl+drag swaps the area's contents with the area where the mouse is released. Right-click or Esc cancels.
- The editor type menu is laid out in columns, as in Blender: General, Animation, Scripting and Data. With the mouse over an area, {key:AREA_TYPE_VIEW3D} (3D Viewport), {key:AREA_TYPE_SHADER} (shader), {key:AREA_TYPE_GRAPH} (graph), {key:AREA_TYPE_PROPERTIES} (Properties), {key:AREA_TYPE_OUTLINER} (Outliner), {key:AREA_TYPE_IMAGE} (image / UV) and {key:AREA_TYPE_DOPESHEET} (Dope Sheet / timeline) switch its editor.
- {key:AREA_MAXIMIZE} maximizes the area under the mouse (again: restores).
- Window > New Floating Window opens any editor in a window floating over the areas, in every workspace. "Duplicate Area into New Window" (in the editor menu) copies the current area. Windows move by their title bar.
- Menus, popovers and dropdowns close with any mouse button outside them (the middle and side buttons too) and when the mouse moves away from them.
Each workspace's layout is saved in the preferences and comes back the same next time.
@see interface quick-favorites

## Workspace tabs {#workspaces}
@tags tabs workspaces new tab rename duplicate reorder delete layout
The tabs at the top are workspaces, as in Blender, and every one of them can change:
- The + after the tabs adds a tab: a copy of the current one (Duplicate Current) or one of the built-in tabs (Layout, Shading, UV Editing, Animation, 2D Animation, AnimGraph, Hard Surface, Sculpting, Retopology, Texturing, Lighting, Compositing, Video Editing, Rigging). The new tab goes right after the current one.
- Double-click a tab to rename it (Enter confirms, Esc cancels). Repeated names get .001, as in Blender.
- Drag a tab onto another to move it there.
- Right click a tab: Duplicate, Rename, Reset to Default Areas, Add Tab, Reorder to Front, Move Left, Move Right, Move to the end, and Delete (the last tab stays).
- Each tab keeps the kind of the built-in tab it came from: a copy of Sculpting enters Sculpt Mode like it, a copy of Retopology turns on the retopology tools.
- {key:WORKSPACE_NEXT} and {key:WORKSPACE_PREV} go from one tab to the next.
- {key:MODE_POSE_TOGGLE} in the 3D view opens the active object's mode pie (Object, Edit, Pose, Sculpt, Weight Paint, Texture Paint: the ones it has), as in Blender: a quick tap keeps the pie open for a click; holding, pointing and letting go picks. In Pose Mode it goes back to Object Mode.
The tabs, their areas and the active tab are part of the preferences (userpref.ini), not of the .tlend.
@see interface areas interface-defaults

## Saving and restoring the interface {#interface-defaults}
@tags save preferences defaults factory restore startup layout theme interface autosave
The interface (tabs, areas, theme, scale, shortcuts and the other preferences) is saved apart from the scene, as in Blender. File > Defaults (and the menu at the bottom of the Preferences):
- Save Preferences: writes userpref.ini now. With Auto-Save Preferences on (the default) every change is written by itself; off, the changes wait until you save (the button shows * while something is unsaved).
- Revert to Saved Preferences: drops what wasn't saved and goes back to userpref.ini.
- Save User Defaults: the current interface becomes your default (startup.ini, next to userpref.ini).
- Load User Defaults: back to the default you saved.
- Load Factory Settings: back to Tlender's original tabs, theme and preferences, after a confirmation. As in Blender, userpref.ini only changes when you save the preferences.
These commands never change the scene or the .tlend file.
@see preferences workspaces

## Quick Favorites and command search {#quick-favorites}
@tags favorites q shortcuts menu search commands f3 operator
As in Blender, {key:QUICK_FAVORITES} opens the Quick Favorites of the editor under the mouse. Each editor has its own list, and the 3D Viewport has one per mode (Object, Mesh Edit, Armature Edit, Pose, Weight Paint).
- To add: right-click an item of any menu (or a button that has a shortcut) > Add to Quick Favorites. On an item of a menu such as Add, UV, Snap or Edge you can also add the whole menu, which shows as a submenu.
- To remove: right-click the item inside the favorites menu > Remove from Quick Favorites.
- Preferences > Favorites shows every list, with buttons to move up, move down and remove. The lists live in userpref.ini.
{key:SEARCH_MENU} searches every command: the shortcuts that work in the editor under the mouse and the menu items. Type part of the name and Enter runs it; right-click a result to add it to the favorites.
@see areas shortcuts preferences

## Files, auto save and recovery {#files}
@tags save open new tlend file recover autosave
Scenes are saved in the .tlend format (text). Files from older versions still open.
| Shortcut | Action |
|---|---|
| {key:FILE_NEW} | New scene (asks to save changes). |
| {key:FILE_OPEN} | Open a .tlend file. You can also drag the file onto the executable. |
| {key:FILE_SAVE} | Save. Writing is atomic: a crash halfway does not damage the file. |
| {key:FILE_SAVE_AS} | Save under another name. |
Auto Save writes the scene every few minutes to autosave.tlend (the interval is in the Preferences). After a crash, use File > Recover.
@see undo preferences file-format import-export

## Pipeline: linking files by department {#pipeline}
@tags pipeline link append library override studio department modeling texture rig animation fx lighting render reload version proxy layer reference asset
File > Link... (Ctrl+Alt+O) links a .tlend from another department into this file, like Blender's Link + Library Overrides: the objects come from there and follow the changes of the source file. File > Append... copies the objects without a link.
- Each file has a department (File > Pipeline: Modeling, Texturing, Rigging, Animation, FX and simulation, Lighting, Render and compositing, or General). It decides what the file may override on linked objects; the permissions table can be changed by hand.
| Department | Overrides |
|---|---|
| Modeling | geometry, UVs, materials, transform, modifiers |
| Texturing | UVs, materials |
| Rigging | weights, shape keys, modifiers (Armature), parenting, properties, pose |
| Animation | transform, pose, actions, the rigger's properties |
| FX and simulation | modifiers, physics |
| Lighting | materials, lights, cameras |
| Render and compositing | materials, lights, cameras, modifiers |
- The usual flow: Modeling > Texture and Rig (in parallel, each links the model) > Animation (links the rig) > FX > Lighting (links the animation, and the texture as a layer) > Render. Each department works in its own file and the result comes together at the end.
- Saving keeps only what is the file's own: linked meshes without overrides become empty stubs (the animation file of a heavy character stays small) and the overrides (pose, actions, UVs, weights, materials...) stay in the file. Opening reads the libraries again and puts the overrides back on top.
- When the source file changes (the modeler edited the mesh), the link goes Out of date; Reload reads it again keeping the overrides. With the same topology, UVs, weights, shape keys and face materials carry over exactly; with another topology, by the nearest surface point (Blender's Data Transfer), without redoing the work. A large change (half the vertices, a part that moved a lot) marks a Conflict: check the object.
- Changes that aren't the department's (a UV changed in the animation file) are not kept: they go back to the library's at the next reload.
- As a layer: the objects that already exist (from another link) get only what the file's role brings (texture: UVs and materials; rig: weights and shape keys; animation: pose, transform and actions); the others come in new.
- Light proxy (the default when the animation links a rig or a model): reduced meshes (with the weights and shape keys, the deformation stays on the GPU) and simple materials; the full mesh stays in the source file for lighting and render.
- Relative path: the link writes //folder/file.tlend relative to this file (save it first); the absolute path is kept as a fallback.
- File > Pipeline: the department and the permissions, the pipeline's stages, the linked files (role, state Up to date / Out of date / Conflict / Not found, version, objects; Reload, Change file, Make local, Remove), Reload all, Reload automatically and, for the active object, what it overrides with Give back (back to the source file's).
- Linked files are watched (their own libraries too: the rig linked to the model): saving one of them warns in the status bar, or reloads automatically.
- A linked object only enters the modes its department allows (Pose Mode for animation, Weight Paint for rigging, Edit Mode for the texture's UVs); linked bones are edited in the rig file.
> Links in a cycle (a links b, b links a) are refused. Files without a pipeline open as before.
@see files import-export collections
## Splash screen and recent files {#splash}
@tags splash start startup recent new open recover version
On opening, Tlender shows the splash screen, like Blender's: the image with the version, New File, Open and Recover Last Session on the left, the recent files on the right and, below, the release notes, the manual, the bug report and suggestions. A click outside it or Esc closes it.
- Help > Splash Screen opens it again. The "Show when Tlender opens" box (also in Preferences > Interface > Splash, Updates and Reports) turns it off.
- Opening a file from the command line (or dragging it onto the executable) skips the splash, like Blender.
- File > Open Recent lists the last 10 files opened or saved; Clear the List empties it. A file that went missing shows dimmed on the splash.
- When a new version opens for the first time, a notice appears above the splash with See the Notes and an X to close it; it does not come back in that version.
@see release-notes files updates

## Release notes {#release-notes}
@tags news changelog version update what changed notes
Help > Release Notes shows what changed in each version: the versions on the left (the one you use has a dot) and the page on the right, with the summary, the count by kind (New, Improvement, Performance, Fix) and each item with text and images of the interface.
- Click an image to see it at its original size.
- For optimizations, tables with the Before and Now columns get a Gain column (how many times better or worse).
- The notes follow the interface language (without a translation, the Portuguese ones).
> The notes are in the data/release_notes folder next to the program, one folder per version.
@see splash updates

## Updates {#updates}
@tags update new version github release download install
On opening, Tlender looks for a new version in the project's GitHub releases (Release versions only; with **Use Tlender Beta Version** ticked in Preferences > Interface, also the Betas, which end in _b, when newer than yours; unticked on a Beta, it offers going back to the Release). When it finds one, a card in the theme's accent color shows on the splash screen (the version, a summary of what changed and the buttons) and a "Tlender X available" badge stays in the status bar until you update or skip that version (click: the update window; the x: skips the version). Without the splash, the window asks:
| Button | What it does |
|---|---|
| Update | Downloads the package (with a progress bar), checks the project's signature and installs it when Tlender closes; it opens again in the new version. |
| Later | Closes it for now; the status bar badge stays. |
| Skip This Version | No more reminders about that version (only about a newer one). |
| Never Remind | Stops looking on startup. |
- Help > Check for Updates looks right away; with a new version, the item becomes "Update to Tlender X...".
- Once downloaded, "Restart Now" closes Tlender (asking to save) and installs it.
- The replaced files are kept until the install finishes: if something fails (a file in use), everything goes back as it was and the notice shows next time.
> A package whose signature does not match is never installed. Without the project's key in the build, Update opens the release page to download it by hand.
@see release-notes reports preferences

## Bug reports, crash reports and suggestions {#reports}
@tags bug crash error report suggestion github send privacy
Help > Report a Bug opens a window with a title, what happened, the steps and images (the window capture goes in by itself; paste with Ctrl+V or drag files). The report is saved in the bugReport folder next to the program. When Tlender crashes, a report goes to the crashes folder and, the next time, a notice shows where it is.
- With sending configured, "Also send to the developers (GitHub)" sends the report; in the crash notice, "Send the report to the developers" sends the crash text. Tick "Include the minidump (.dmp)" (up to 3 MB only) and "Include the scene saved at the crash" (only if you can share it) to send them too. "Always send" sends the text and the minidump next times without asking, never the scene.
- Help > Send Suggestion sends an idea with your name.
- Before sending, the Send to the Developers window shows exactly what goes: the text, the files with their size and what is left out by the server's limits. Nothing leaves until you click Send.
- The text loses your user name, home folder (it becomes %USERPROFILE%), computer name and e-mails. Uploads go through a server of the project: no key of yours is used.
- Without internet (or with the server busy), the item waits in a queue and is sent next time (Preferences > Interface shows how many are waiting). An upload the server refuses is not tried again and the error is shown.
@see updates preferences

## Import and export {#import-export}
@tags import export blend blender fbx obj gltf usd alembic ply stl convert version
File > Import and File > Export have two groups of formats: default ones (interchange formats any 3D program reads, FBX, glTF, USD, Alembic, OBJ, PLY and STL; see each one's topic) and special ones (a specific program's native file: Blender's .blend).
- Import > Special Importers > Blender (.blend): pick the file; the window shows the Blender version that saved it (detected from the file itself), what it holds and the options (materials and nodes, animation, armatures, select the imported objects). The Blender scene is added to the current scene, converted to Tlender; repeated names get .001. It is one undo step.
  - Blender 2.70 to 2.79 files open too: the 20 layers become "Collection N" collections (those the scene did not show stay hidden), groups become collections, Cycles lamps take the Emission node's strength and color (Hemi becomes Sun), and Blender Internal materials become an approximated Principled: color, specular, hardness as roughness, mirror as metallic, transparency (alpha or glass with IOR), emission and the image textures mapped to the color (Blender Internal procedural textures are left out). Lights follow Blender's own conversion (Blender Internal ×100, area ×π/4, sun size as angle). The report says what was converted or discarded. Files older than 2.70 are still refused.
  - Data linked from other .blend files (Blender's Link) is read from the libraries: instanced collections, single objects, library overrides (the mesh follows the override's rig through its parent or its Armature modifier) and materials and actions linked by themselves. The library is looked for at the stored path, by name in the window's Libraries folder and next to the file; missing ones appear in the report.
- Export > Special Exporters > Blender (.blend): the window asks for the file, the target Blender version and what to include. The file is written in that version's native format; the window warns about what that version cannot hold.
- Importing, opening and exporting a big file show the progress bar in the corner. Importing and opening have a cancel button (or Esc): cancelling leaves the scene as it was, with no undo step.
- The default formats open a window with the options the format uses (scale, axes, materials, armatures, animation, frame range, image paths...), with Blender's defaults for it. Importing goes into the current scene and is one undo step.
- Animation layers and the AnimGraph do not exist in Blender: with "Bake Layers and AnimGraph" the result becomes one action per object.
> Open the exported file in the chosen version or a newer one. An older Blender may not open it.
- After Effects (.jsx), in File > Export > special formats: a script that, run in After Effects (File > Scripts > Run Script File), makes a comp of the render's size, fps and range, with the render camera (position, point of interest, roll and zoom from the lens) and a 3D null per selected object (position), with a key per frame. Scale: 100 px per meter; x right, y down and z into the screen.
- OpenTimelineIO (.otio), in File > Import and Export > special formats: the sequencer's timeline for video editors (Resolve, Premiere, Avid, Hiero). Each channel with movies, images or sounds becomes a track (Video or Audio) of clips and gaps, with each clip's in point and file; strips without a file (effects, color, text) are left out. Importing puts the clips on new channels above the used ones.
@see files bake anim-layers import-fbx import-gltf import-usd import-abc import-obj blend-materials

## FBX {#import-fbx}
@tags fbx autodesk maya 3ds max unity unreal motionbuilder import export ascii binary skin cluster bind pose mixamo
File > Import / Export > Default importers > FBX (.fbx): Autodesk's interchange format (Maya, 3ds Max, MotionBuilder), read by Unity, Unreal and almost every 3D program. Tlender reads and writes FBX 7.x the way Blender does: a file opened in both programs gives the same objects, bones and animation.
### Import
- Binary (7.1 to 7.7, compressed arrays) and ASCII. Units and axes come from the file itself (turn off the file's axes option to choose forward and up); the scale multiplies the file's.
- Objects with the hierarchy and the full FBX transform (pivots, pre and post rotation, rotation order); meshes with n-gons, the first UV map, a material per face and smoothing (from the smoothing layer or the normals: Tlender shades per object).
- Phong/Lambert materials become a Principled BSDF (color, roughness from the shininess, metallic, alpha, emission) with their textures; embedded images are extracted to the file.fbm folder next to the file.
- Cameras (lens and film), point, sun and spot lights (area becomes point, as in Blender).
- Armatures: bones come from the LimbNodes and the clusters' bind pose (head, tail and roll built like Blender's importer does), clusters become vertex groups and the mesh gets an Armature modifier.
- Animation: one action per stack, layer and object (named Object|Stack), a linear key on every key of the file; the scene's frame rate becomes the file's.
- The report lists what Tlender has no place for: blend shapes, vertex colors, area lights, curves of other properties.
### Export
- Binary 7.4 (default) or ASCII. Default axes -Z forward and Y up, centimeters with the scale on the root objects (Blender's "All Local").
- Selected only / visible only, materials and textures (paths Auto, Absolute, Relative, Copy or Embed inside the file), cameras, lights, triangulate.
- Armatures: a node per bone, the bind pose and a Skin with one cluster per bone on every deformed mesh. Applying the deformation writes the deformed mesh, without a skin.
- Animation: the transform of every object and bone on every frame of the range (layers, AnimGraph, constraints and drivers included); without baking, only on the keyed frames.
> FBX has no B-Bones, constraints or drivers: the exported pose is the evaluated one. Constraints that stretch bones with a non-uniform scale (Spline IK) come out approximated.
@see import-export bake anim-layers

## glTF 2.0 {#import-gltf}
@tags gltf glb khronos web three babylon godot unity jpeg import export vrm vroid spring bones
File > Import / Export > Default Importers > glTF 2.0 (.glb/.gltf/.vrm). It follows Blender's glTF importer and exporter, with the same defaults: glTF is Y up and Tlender Z up, converted as Blender does.
- Import: .glb, .gltf with separate .bin and textures, and .gltf with everything embedded. Nodes and hierarchy, meshes (one face per triangle; primitives become material slots), UVs, metallic-roughness materials (roughness in the green and metallic in the blue of one texture, KHR_texture_transform, samplers, opaque/clip/blend alpha, emission with strength, transmission, IOR, coat, sheen and specular), cameras, lights (KHR_lights_punctual, 683 lm/W like Blender), skins (armatures rebuilt the way Blender does, weights in vertex groups and an Armature modifier) and animations (one action per animation and object; STEP, LINEAR and CUBICSPLINE with its tangents).
- Embedded images (in the .glb or as data URIs) are extracted to the "<file>_textures" folder next to the file (or to Tlender's folder in %APPDATA% when that one can't be written). Tlender reads PNG and JPEG (baseline and progressive).
- "Merge Duplicate Vertices" (off, as in Blender) joins the vertices with the same position, normal and weights (glTF splits them to keep the UV per vertex). "Smooth from the File's Normals" shades smooth the objects whose normals are smooth.
- The first animation plays; an object it doesn't move plays the first one that moves it. The others stay in the action list (Action Editor).
- Export: Binary (.glb, the default), Separate (.gltf + .bin + textures) or Embedded (.gltf). Armatures go with the bones in their rest pose (or the current pose when nothing animates them), skinned meshes in world space with up to 4 weights per vertex, textures copied or embedded as "Image Paths" says. Cameras and lights are off, as in Blender: turn them on in the window.
- Animation is sampled on every frame (LINEAR), one glTF animation per action, over the action's range. With "Bake" the layers and the AnimGraph go too; constraints and drivers always do (glTF has none).
- VRM (.vrm, a .glb): the spring bones (VRMC_springBone of VRM 1.0 and secondaryAnimation of VRM 0.x) become the Bone Simulation: each joint is a Dynamic Chain with the stiffness, gravity, drag and radius converted (the same equilibrium and the same frequency at 60 frames per second); the last joint of a spring is only its tip. The colliders (spheres and capsules) become collider bones: the bone itself when the shape is its capsule, else a "<bone>_collider" bone under it. On export the simulated bones go back as VRMC_springBone (one spring per chain, a "<bone>_end" joint at the tip when there is none) and the collider bones as capsules; a Jiggle goes as a chain (VRM has no head spring).
> glTF has no B-Bones, area lights, shape keys or shear: B-Bones become plain bones, area lights are left out and a parent scaled unevenly doesn't pass exactly to its children. The window warns about what was left out.
@see import-export files bake anim-layers

## Rivora Engine (.rasset) {#export-rasset}
@tags real engine rasset game engine export skeleton animation
File > Export > Special exporters > Rivora Engine (.rasset): the exchange format with the Rivora Engine (version 1). One file, read in place by the engine, with everything the scene (or only the selected / visible objects) has:
- Nodes: each object with its parent and local transform; meshes as triangles split by material, with normals, UVs and the source vertex of each one.
- Skeletons: each armature with its bones in the rest pose; the mesh it deforms carries up to 4 weights per vertex (deform bones only). Apply deformation writes the already deformed mesh, without a skin.
- Metallic-roughness materials (the Principled BSDF's values) with the images inside the file, lights (power in W) and cameras (lens, sensor, clipping, depth of field).
- Animation: the transform of every object and bone on each frame of the range, played in order (layers, AnimGraph, springs, constraints and drivers included). What does not change keeps a single frame.
- The Tlender's axes and units: Z up, meters, linear colors. The full description of the format is in the project notes (formato-rasset).
> Version 1 has no shape keys nor B-Bones (they become plain bones), and a parent with uneven scale does not pass exactly to its children. The window warns about what was left out.
@see import-export import-gltf bake

## USD {#import-usd}
@tags usd usda usdc usdz pixar omniverse houdini nvidia apple ar import export skel
File > Import / Export > Default Importers > Universal Scene Description (.usd*): Pixar's format, as text (.usda), binary (.usdc) or a package with the textures (.usdz). A .usd file is read by its contents. Read and written by Tlender itself, without Pixar's library, like Blender's importer and exporter.
- Import: the file's composed scene goes into the current one. Sublayers, references and payloads to local files (also inside the .usdz), inherits and the variants selected in the file are followed; instances become plain copies. With "Use the File's Axes and Unit", the upAxis (Y becomes Z) and the metersPerUnit (without it, centimeters, as in USD) go to the top objects.
- Each Xform becomes an empty and each mesh, camera, light or skeleton an object; an Xform with a single such child (without a transform of its own) becomes that object, named after the child, as in Blender. Animated transforms (timeSamples) become keys.
- Meshes: polygons, the UV (st, per corner, vertex or face, with indices), smooth or flat from the normals and a slot per material of the GeomSubsets. UsdPreviewSurface materials with UsdUVTexture textures (channels, UsdTransform2d, color or data) become Principled BSDF. Shapes (Cube, Sphere, Cylinder, Cone, Plane) become meshes.
- Lights: sphere (point; spot with the ShapingAPI), disk, rectangle and distant, with the power as in Blender (intensity x pi, sun x 4) times 2^exposure. Cameras by focal length and aperture.
- UsdSkel: the Skeleton becomes an armature (bones from the bindTransforms), the weights become vertex groups with the Armature modifier and the SkelAnimation an action.
- Export: Z up and meters like Blender ("/root" with an Xform per object and the mesh, camera, light or skeleton inside it). The variant picks the file (Binary .usdc, the default, Text .usda or Package .usdz, with the images inside); a different .usda/.usdc/.usdz extension is replaced.
- Materials become UsdPreviewSurface with the textures (copied next to the file, or inside the .usdz); armatures become a Skeleton with the weights (linear skinning only: no B-Bones), or the already deformed mesh with "Apply Armature Deformation".
- With Animation, every frame of the range becomes a sample: layers, AnimGraph, constraints and drivers come out in the result.
- The report says what was approximated or ignored (other shaders, PointInstancers, meshes with vertex animation, invisible prims...).
- Mesh attributes: colors (color3f/color4f, displayColor too), other UV maps (texCoord2f on the corners), floats and vectors make the round trip as primvars (vertex, corner or face). Objects sharing a mesh (Alt+D) write the mesh once and the others reference its prim; on import, a prim that references another shares its mesh.
- Caches (cloth, soft body, rope, liquid, particles): with Animation and "Apply armature deformation", each frame writes the simulated mesh's points (and its topology, when it changes, as in a liquid); particles become a Points prim per emitter (widths = diameters). Importing with Animation, a mesh or Points with animated points gets the Mesh Sequence Cache modifier, which reads the USD file at each frame, as with Alembic.
> Control shapes, constraints, drivers and the character picker do not exist in USD: only the evaluated result goes into the file.
@see import-export bake usd-layers

## USD in layers and MaterialX {#usd-layers}
@tags usd layers sublayers over non destructive editing materialx mtlx standard surface openpbr hydra omniverse
A scene imported from a USD file stays linked to it: Tlender remembers which prim each object and each material came from. So the scene can be edited and only the edits saved, as in a studio pipeline, without flattening the stage.
- File > Export > USD with "Only the edits, as a layer over the source file" (shown when the scene came from a USD) writes a new layer whose subLayers point at the source file. The source file and its layers are not rewritten.
- The layer says what changed with `over`: moved objects (xformOp:transform), hidden ones (visibility), deleted ones (active = false), another material of the stage on an object (material:binding) and the edited values of a UsdPreviewSurface or MaterialX material. New objects go to a layer of their own ("_novos1"), also listed in the subLayers.
- Saving into the same layer again merges the new edits with the earlier ones. Saving over the source file is refused. The window shows how many edits of each kind there are.
- Not written to the layer (the report says how many): animated transforms, a new parent, a material change on objects with several slots and new materials. The link is saved in the .tlend; it follows the objects by name.
- MaterialX: in Properties > Material, "Export .mtlx..." writes the active slot's material as a MaterialX document (Standard Surface), with the images (channel, normal map, UV transform), and "Import .mtlx..." reads the materials of a document and puts the first on the active slot. Each input of the Principled BSDF has its own in the model, so the material makes the round trip unchanged.
- Exporting USD with "MaterialX (besides UsdPreviewSurface)" also gives each material its MaterialX network (outputs:mtlx:surface), which Hydra, Houdini and Omniverse read. On import, a material that only has the MaterialX network becomes a Principled BSDF from it.
- OpenPBR (the "OpenPBR" choice next to "Export .mtlx..." and in the USD export with MaterialX): the industry's exchange material model (open_pbr_surface). The Principled BSDF follows OpenPBR closely: sheen becomes fuzz, the thin film in nanometers becomes micrometers with thin_film_weight, Specular IOR Level x 2 becomes specular_weight. The anisotropic rotation has no input in OpenPBR (the report says "approximated"). A material exported and read back renders the same.
@see import-usd import-export

## Alembic {#import-abc}
@tags alembic abc cache ogawa houdini maya simulation character mesh sequence cache modifier import export
File > Import / Export > Default Importers > Alembic (.abc). Alembic stores animation caches: the transform hierarchy, meshes with the vertices of every frame, and cameras. Tlender reads and writes Ogawa files (today's format); old HDF5 files are refused with a message (convert them with abcconvert).
- Import follows Blender's importer: each Xform holding a mesh or camera becomes one object named after the Xform; an Xform without geometry becomes an Empty. The file's axes (Y up by default) and the window's scale become Tlender's. Animated transforms become linear keys at every sample (one action per object) and the scene plays the file's frame range.
- Meshes: faces in Blender's order, the "uv" UV map, smooth shading unless the file's normals are flat, and face sets become slots with empty materials named after them (equal names share one material). SubD comes in as a smooth mesh. Points, curves and lights are left out (the report says how many).
- Meshes with animated vertices or topology (simulations, characters exported as a cache) get the Mesh Sequence Cache modifier: the mesh is read from the file at every frame, the file kept open and memory-mapped. Only the vertices are read while the topology stays; where it changes (fluids, Build) the frame's whole mesh is built. Between two samples the vertices are interpolated.
- The modifier is in the Modifiers tab of the Properties editor: on/off (the header's check box), file (Browse), the object in the file, Vertex Interpolation and how many samples there are. It is saved in the .tlend; if the .abc file goes missing the stored mesh shows. While the cache is on, an Armature modifier on the same object waits.
- Export writes one Xform per object (under its parent's when the parent is written too) with its mesh or camera inside, every frame of the range (time = frame / fps; the step works too). Meshes deformed by an armature (or a cache) are written every frame with "Apply Deform"; the others once. UVs, normals of flat-shaded meshes, face sets named after the materials and Triangulate are options. Armatures and lights go as transforms, as in Blender.
- Mesh attributes (rgb/rgba colors, other UV maps, floats and vectors) make the round trip as geometry parameters (.arbGeomParams). Shape keys relative to the Basis go in Tlender's own parameters (the Basis and each key's offsets, with its name and value) and come back as shape keys on a still mesh; on an animated mesh they stay in the cache.
- Simulation caches: cloth, soft body, rope and liquid are written every frame (the simulated mesh); particles become a Points object per emitter (P, id and the radius). Importing a Points gives a point cloud with the Mesh Sequence Cache; its panel opens USD files too.
> Blender turns the file's time into frames with the scene's rate: use the same frame rate (fps) on both sides.
@see import-export timeline armatures properties

## OBJ, PLY and STL {#import-obj}
@tags obj mtl wavefront ply stl 3d printing mesh import export scanner texture
File > Import / Export > Default Importers > Wavefront (.obj), Stanford PLY (.ply) and STL (.stl). All three carry meshes only; the defaults are Blender's (OBJ with -Z forward and Y up; PLY and STL with Y and Z), and the axis rotation and the scale go on the object, as in Blender.
### Wavefront OBJ (.obj + .mtl)
- Import: one object per "o" (Variant: also per "g", everything in a single object, or the "g" groups as vertex groups). Each object takes only the vertices it uses, in file order; n-gons, negative indices and lines continued with \ are read. Faces with repeated vertices are fixed and duplicate faces removed, like Blender's Validate Meshes.
- Materials: one slot per "usemtl", in order of appearance; the .mtl becomes a Principled BSDF the way Blender converts it (Kd, Ks, Ns, Ni, d/Tr, Ke, illum and the PBR extension Pr, Pm, Ps, Pc, Pcr, aniso). Textures map_Kd, map_Pr/map_Ns, map_Pm/map_refl, map_d, map_Ke and map_Bump/bump/norm, with -o, -s and -bm; paths with spaces. Data maps come in as Non-Color.
- Shading: from the file's "vn" normals when the faces have them (what Blender shows), else from "s"; Tlender shades per object, by the majority of the faces.
- Export: one "o" per object, vertices in world space with the axes and scale, normals (face normals of flat objects, vertex normals of smooth ones) and UVs without repeats, faces grouped by material, "s 0/1". The .mtl goes along (Variant: standard materials with Ns/Ka or PBR with Pr/Pm...), image paths by the chosen mode (Copy puts the images next to it). Triangulate, selected only and animation (one file per frame: name1.obj, name2.obj...) are options.
### Stanford PLY (.ply)
- Import: ASCII and binary (little and big endian), any number type; x/y/z, normals nx/ny/nz (shading), UVs (s/t, u/v, texture_u/v or a per-face "texcoord" list). Faces with repeated vertices or vertices outside the file are dropped, as in Blender. Merge Duplicate Vertices: Blender's Merge by Distance (0.0001).
- Export: a single mesh with every object in world space; vertices split where the UV or normal changes. Variant: binary (default) or ASCII.
### STL (.stl)
- Import: binary or ASCII, told apart by the file size (a binary file whose header starts with "solid" is read as binary too). Equal vertices are welded (Merge Duplicate Vertices off keeps the triangles apart) and degenerate triangles dropped. Every "solid" part of an ASCII file goes into the same object.
- Export: the triangles of every object in one file, with each facet's normal. Variant: binary (default) or ASCII.
> Tlender keeps no vertex colors and no loose edges: the report says how many were left out (OBJ "l" lines, PLY "edge" elements, PLY and OBJ colors).
@see import-export shading uv-editor

## Undo and redo {#undo}
@tags ctrl z history undo redo
{key:UNDO} undoes and {key:REDO} redoes. Up to 64 steps are kept, each with the whole scene (objects, meshes, materials, armatures, animation, layers, AnimGraphs and the mode). The status bar shows the name of the undone step.
Clicks that change nothing (a click on a manipulator without dragging, for example) do not create steps.

## Duplicate, copy and paste {#duplicate-copy}
@tags shift d alt d ctrl c ctrl v duplicate copy paste copybuffer clone linked instance field value
As in Blender, Shift+D duplicates in the editor under the mouse and starts moving the copy right away: a click or Enter confirms, Esc or a right click cancels the move only (the copy stays). Ctrl+C and Ctrl+V copy and paste. Each operation is one undo step.
| Where | Shift+D | Ctrl+C / Ctrl+V |
|---|---|---|
| 3D Viewport, Object Mode | {key:DUPLICATE} duplicates the objects (mesh, armature and actions copied; the children of a parent duplicated with them follow the copy). {key:DUPLICATE_LINKED} duplicates linked: the copy uses the same mesh. | {key:COPY_OBJECTS} / {key:PASTE_OBJECTS}: the selected objects go to a buffer (copybuffer.tlend in the preferences folder), so pasting also works in another running Tlender. The pasted objects stay in place, named .001. |
| Mesh Edit Mode | {key:EDIT_DUPLICATE}: the selected vertices, edges and faces, with UVs, weights, seams and slots. | — |
| Armature Edit Mode | {key:EDIT_DUPLICATE}: the selected bones ("Bone.001"); a .L/.R pair gets the same number and follows X-Axis Mirror. | — |
| Pose Mode | — | {key:POSE_COPY} / {key:POSE_PASTE}; {key:POSE_PASTE_FLIPPED} pastes mirrored. |
| Outliner | — | {key:OUTLINER_COPY} / {key:OUTLINER_PASTE}: the same object buffer. |
| Shader Editor | {key:NODE_DUPLICATE}; {key:NODE_DUPLICATE_KEEP_INPUTS} keeps the input links. | {key:NODE_COPY} / {key:NODE_PASTE}: between materials, pasted at the mouse. |
| AnimGraph | {key:AGE_DUPLICATE} | {key:AGE_COPY} / {key:AGE_PASTE}: between graphs (parameters go by name). |
| Dope Sheet, Graph Editor, timeline | {key:AE_DUPLICATE} duplicates the keyframes and moves them (in the Graph Editor, time and value). Over the markers row it duplicates the markers. | {key:AE_COPY} / {key:AE_PASTE} at the current frame; {key:AE_PASTE_FLIPPED} pastes mirrored. |
| UV Editor | — | {key:UVE_COPY} / {key:UVE_PASTE}: the UVs of the selected islands go to the islands with the same faces. |
| Character picker | {key:PKR_DUPLICATE} | — |
| Properties, constraints | {key:PROPS_CON_DUPLICATE} with the mouse over the panel duplicates the constraint. The header's arrow has Duplicate and Copy to Selected. | — |
Property fields: with the mouse over a number, Ctrl+C copies the value as text and Ctrl+V pastes it (from any program); Ctrl+Alt+C and Ctrl+Alt+V copy and paste the whole vector ("[1, 2, 3]"). Over a color, Ctrl+C copies "[r, g, b, a]". Materials: the arrow next to the slots has Copy Material, Paste Material and Copy Material to Selected.
@see undo outliner edit-mode bones-edit shader-editor animgraph-editor graph-editor uv-editor

## Asset Browser {#asset-browser}
@tags asset assets library content browser shelf substance unreal favorites collections thumbnail drag import
@keymap ASSETS
The Asset Browser (the editor button of any area, {key:AREA_TYPE_ASSETS}, or the drawer {key:ASSET_DRAWER}) shows the assets of the libraries, like Unreal's Content Browser. In the Shading workspace it sits beside the Shader Editor.
- On the left, the sources: Favorites, the libraries with their folders (dragging an asset onto a folder moves it; onto another library, copies it) and the Collections (+ makes one; dropping an asset on a collection adds it).
- At the top: Add (new folder, import files, mark the selection, the active material or the pose as an asset), Import, Save All, back / forward / parent folder and the clickable path.
- Filters picks the types (each active type becomes a chip; a click on the chip removes it); the search takes words in any case and accent and Unreal's syntax: -word, "phrase", A | B, parentheses, NOT, Type=Material, Tag=metal, Name=, Path=, Author=, Lib=, Ext=, Fav=1, Collection=, +exact, start..., ...end and comparisons like Size>2MB, width>=2048 or triangles<5000. With text, the search covers the folder and its subfolders.
- The grid (or the list) shows the subfolders first and the assets with their thumbnail, the colored type strip and the name. Ctrl+wheel or the footer's control change the size. A click selects, Ctrl toggles, Shift selects a range; the star marks a favorite; resting the mouse shows the details (type, path, size, date, tags, metadata).
- A double click or Enter applies: objects and models go to the 3D cursor, materials to the active object, images become a texture of the material. Dragging onto the 3D Viewport drops on the surface under the mouse (on an object: the material, image or pose go to it), onto the Shader Editor makes the node (image) or applies the material, onto a material slot or an Outliner row applies there.
- The right click opens Apply, Rename ({key:RENAME}), favorite, collections, Copy to another library (with its dependencies), Regenerate Thumbnail, Dependencies and References, Show in Folder and Delete.
- Dragging files from Windows into the browser imports them into the open folder; dragging an object from the Outliner into the grid marks it as an asset.
- The Shelf style (the Settings button, or the Shelf's own button to go back) shows the browser like Substance Painter's shelf: categories on the left (Materials, Smart Materials, Smart Masks, Brushes, Alphas, Textures, Procedurals, Filters, Environments, Models, Animation, those with a type), the library, the type filter, the search and a compact grid.
@see asset-libraries duplicate-copy import-export

## Asset Libraries and Packs {#asset-libraries}
@tags asset library pack tlpack project user built-in mark compact migrate
A library is a folder. Its assets live in a pack (library.tlpack): files are stored in hashed blocks, and an identical block is stored once (the same texture in a hundred materials takes the space of one), compressed when that helps. Writes are incremental and atomic: a crash halfway leaves the previous version. The loose files of the folder (images, models, .tlend) show up as assets too, and its subfolders as folders.
- Project: the Assets folder next to the open .tlend (made with the first asset written there).
- User Library: the Library folder of Tlender's settings, or another one in Preferences > Save & Load > Asset Libraries, where more folders can be added.
- Built-in: primitives, ready materials (plastics, metals, glass, procedurals) and a studio HDRI, read-only.
- Mark as Asset (Edit menu, the viewport's and the Outliner's context menus, the material slot menu, the pose library, the Dope Sheet's action) stores the selection, the material, the pose or the action in the folder open in the browser (or the user library). The materials' images go with them and become texture assets (dependencies).
- Types: Object, Material, Texture, HDRI, Action, Pose and 3D Model (.blend, FBX, glTF, USD, Alembic, OBJ, PLY, STL; a .gltf takes its .bin and textures, an .obj its .mtl and maps). Other modules register their own types.
- Thumbnails are made in the background (images read on a thread, objects and materials rendered by the path tracer, the texturing materials by the thumbnails' own renderer) and stored in the pack; read-only libraries' go to the cache.
- Ids are stable: renaming or moving keeps the id, and a loose file that moves leaves a redirector. Copying to another library (migrating) takes the dependencies.
- Favorites and collections belong to the user and work across every library. A library's menu in the tree shows the pack's size and Compact the Pack (frees the space of deleted assets).
@see asset-browser preferences

## Preferences {#preferences}
@tags settings theme language scale shortcuts keyboard keymap navigation fps vsync
Edit > Preferences ({key:PREFERENCES}). Everything is saved in %APPDATA%\Tlender\userpref.ini.
- Interface: scale, theme, tooltips and the language (Português, English, Español), which switches at once. Theme and Customize: the color editor and the presets of other programs (see Themes and interface presets).
- Viewport: grid, on-screen FPS, V-Sync and frame rate limit, gizmo size of the manipulators, the Rendered viewport's pixel size (Quality), GPU skinning and influences per vertex.
- Navigation: sensitivity, invert zoom, orbit around selection, zoom to mouse position, emulate numpad and 3-button mouse, and the continuous grab (during a drag the mouse that reaches the edge comes back from the other side).
- Keymap: every shortcut, with search, conflict warnings and a restore-default button.
- Favorites: the Quick Favorites lists of every editor, to reorder and remove.
- Auto Save: on/off and the interval.
- Preferences and Interface: Auto-Save Preferences and the user and factory defaults (see Saving and restoring the interface). The menu at the bottom of the window has the same commands.
@see shortcuts files

## Themes and interface presets {#themes}
@tags theme colors maya unreal houdini cinema 4d c4d sfm source filmmaker modo xsi keymap shortcuts layout customize hide eyedropper xml
Preferences > Theme and Preferences > Customize give Tlender the look, the shortcuts and the tabs you want.
- Built-in themes: Blender Dark (default), Blender Light, Deep Dark, Blender 2.7x, Minimal Dark, White (print friendly), High Contrast, and those of other programs: Maya, Unreal Engine, Houdini, Cinema 4D, Source Filmmaker, Modo and Softimage XSI. The colors approximate each program's default dark interface (backgrounds, fields, text, the selection color and the viewport's selection colors).
- Theme editor: every color, in groups (Interface, Panels and lists, Buttons and fields, Icons, Timeline and animation, Node editor, 3D Viewport), with a search. Each color has the picker (with alpha), the eyedropper (click anywhere in the window to pick the color; Esc cancels) and a button back to the preset's color. Changed colors are highlighted and saved as edits on top of the preset.
- Light theme: the base of the style (dark text on light backgrounds).
- Import Blender theme (.xml): reads a theme exported by Blender (Preferences > Themes) and keeps a copy in Tlender's themes folder (%APPDATA%\Tlender\themes), listed under Your themes. Export theme writes an .xml Blender opens too. Save as theme keeps the current theme under a name.
- Interface presets (Customize): Blender (default), Maya, Unreal Engine, Cinema 4D, Houdini and Source Filmmaker. Pick what to apply (Theme, Shortcuts, Navigation, Tabs and areas) and click Apply. A window asks whether to keep it: with no answer in 20 seconds the previous interface comes back. Blender (default) goes back to the original. In Shortcuts, Keymap from... changes only the shortcuts and the navigation.
- Navigation (Preferences > Navigation > Navigation style): Blender (middle mouse), Alt + mouse (Maya, Cinema 4D: Alt + left orbits, Alt + middle pans, Alt + right zooms), Space or Alt + mouse (Houdini), and Right-button fly (Unreal, SFM: hold the right button and fly with W/A/S/D, E/Q up and down, Shift faster; a click without moving opens the context menu).
- Maya: Q/W/E/R select, move, rotate, scale; F frames the selection and A everything; S inserts a keyframe; Space maximizes the area; Alt+V plays; comma and period step between keyframes; 4/5/6/7 wireframe, solid, material, rendered; F8 Edit Mode; F9/F10/F11 vertex, edge, face; Ctrl+D duplicates; P parents; Z and Shift+Z undo and redo.
- Unreal Engine: Q/W/E/R; F focuses; G game view (overlays); Alt+2/3/4/5 wireframe, solid, rendered, material; Alt+G/H/J/K perspective, front, top, side; F11 maximizes; Ctrl+Space the asset drawer; Ctrl+D or Ctrl+W duplicate; H hides and Ctrl+H shows.
- Cinema 4D: E/R/T move, rotate, scale; 9 select; D extrudes; S or O frames the selection, H the scene; F1–F4 perspective, top, right, front; Shift+C the commands (F3); Shift+R renders; F8 plays; F9 keyframe; Alt+G groups into a collection.
- Houdini: S/T/R/E select, move, rotate, scale; H frames everything and G the selection; Tab adds; W toggles wireframe; Space or Alt + mouse navigates (Ctrl+Up plays).
- Source Filmmaker: Q/W/E/R; F frames the selection; F2/F3 switch the area to the Dope Sheet (Motion Editor) and the Graph Editor; Space plays; the right button flies.
- The shortcuts of every preset are checked free of conflicts. The actions a preset takes off a key stay in the menus, the search (F3) and Preferences > Shortcuts.
- Editing the interface: with Interface edit mode on (Customize), hidden items show dimmed and a strip at the bottom of the window says so. A right click on a menu item hides or shows it (outside the mode too), a right click on a toolbar button hides it or moves it inside its group, and the eye on a panel's header hides the panel. Hidden items lists everything hidden, with Show and Show all. Toolbars lists every toolbar seen so far, with the eye and arrows to reorder. Tabs renames, reorders, deletes and adds tabs.
- Your presets: Save the current interface keeps the theme, the shortcuts, the navigation, the tabs and the customization in a file (%APPDATA%\Tlender\presets\interface); Apply brings it back, with the same confirmation.
@see preferences interface-defaults workspaces viewport-navigation shortcuts

## Maya mode {#maya-mode}
@tags maya mode profile icons shelf tool box attribute editor hotbox hypershade
The Maya profile (the selector at the top, right of the menu bar) makes Tlender look like Maya. What it brings besides the theme, the shortcuts and the window's strips:
- Profile icons: the Shelf, the Tool Box and the tools use drawings of their own in Maya's colorful style (made for Tlender, none copied). An icon the profile has no drawing for keeps Tlender's. Preferences > Customize > Profile Icons turns them on and off and says how many icons come from the profile. The other profiles, Blender's included, use the usual icons.
- The Shelf shows its buttons as icons (the name shows on hovering); the profile's drawings cover every button of the Shelf and of the Tool Box, the modeling, sculpting and painting tools included.
- Attribute Editor: the Properties show the active object as tabs per node, as in Maya: the transform (the object), the shape (its data), one input per modifier (the last to run first) and one material per material of the slots. Each tab uses the same fields as the Properties. "Tlender Tabs", at the bottom, goes back to the usual tabs in that panel (Render, Scene, World...); "Back to the Attribute Editor" comes back.
- Hotbox: hold Space (a tap still maximizes the panel). Around the mouse come the menu bar's menus, the active menu set's (its name in the center) and the other sets. Open a menu, rest on an item and let Space go: the item runs. Outside the menus there are five zones (Views above, Show on the right, Panels below, Selection on the left, Shading in the center): pressing the left button in one opens its marking menu. Esc closes without running anything.
- Materials tab (Hypershade): the Shader Editor has the materials browser on its left. Create makes a material of a type (Standard Surface, Lambert, Blinn, Phong; all on the Principled BSDF) and selects it; every material of the scene is a swatch (a click shows its nodes when the active object has it). The right button on a swatch opens the material's marking menu: up assigns it to the selection, right shows its nodes, down selects the objects that use it, left duplicates it. All without leaving the tab. In the object's marking menu (right button in the view), the south-east direction is Assign New Material, with the four types.
@see themes workspaces

## Sidebar (N) {#sidebar}
@tags sidebar side panel n tabs item tool view properties resize
The 3D Viewport, the Image Editor, the UV Editor, the Shader Editor and the Graph Editor share the same sidebar on the right, as in Blender:
- Closed, a small + on the right edge, just under the header, shows it is there: click it to open, or drag it inwards and it opens with the dragged width. {key:SIDEBAR} (and the N of each editor) opens and closes it.
- Open, it has the tab title, an X to close it, the content (scrolls with the wheel) and the vertical tabs on the right edge. Drag the left border to change its width.
- 3D Viewport: Item (the transform of the active object, of the active bone in Pose Mode or the median of the selection in Edit Mode, and the dimensions), Tool (the active tool, pivot, orientation, snapping and Auto Merge) and View (field of view, distance, target and the 3D cursor). The modes that keep their settings here come first: Sculpt (the brush), Retopo (target, overlay and automatic retopology) and Rig (the rig properties and modules). In Sculpt Mode and in the Retopology workspace the sidebar opens by itself on the mode tab.
- The navigation gizmo stays to the left of the open sidebar.
- Image Editor: Image. UV Editor: Image (the selector, the background and the UDIM grid) and UV (the median of the selected UVs, editable). Shader Editor: Node (the label and settings of the active node). Graph Editor: F-Curve (the extrapolation of the active curve and the frame, value, interpolation, easing, handles and type of the active keyframe).
@see areas interface viewport-navigation

# Getting started {#first-steps}
A short tutorial with the five tasks of someone starting out: model, add a material, make a rig, animate a cycle and render a movie. Do them in order or go straight to the one you need.

## Start here {#start-here}
@tags tutorial beginner first start example project learn
![The screen on opening: the 3D view in the middle, the object list and the Properties on the right and the timeline at the bottom.](inicio-tela.png)
- 3D view: where you see and edit the scene. A new scene has a cube, a camera and a light.
- Object list (top right): everything in the scene. Clicking a name selects the object.
- Properties (below the list): tabs with icons; rest the mouse on an icon to read the tab's name.
- Timeline (bottom): the frames of the animation.
The shortcuts work with the mouse over the 3D view. {key:UNDO} undoes.
To see a finished result, open an example project (the splash screen has these two as well). They open without a name: use Save As to keep your copy, and the original does not change.
- [Open the example: mug](example:mug), with model, material, light and camera.
- [Open the example: bouncing ball](example:bounce), an animation cycle.
The five tasks: [model](#start-model), [material](#start-material), [rig](#start-rig), [animate](#start-animate) and [render a movie](#start-render).
@see interface viewport-navigation selection transform

## 1. Modeling a mug {#start-model}
@tags tutorial model mug cylinder torus solidify thickness beginner
![The cylinder without its top, the Solidify modifier giving the thickness and the torus as the handle.](inicio-modelar.png)
- Click the cube and press {key:DELETE}.
- {key:ADD_MENU} > Mesh > Cylinder.
- {key:TOGGLE_EDIT} enters Edit Mode. {key:SELECT_FACE} selects faces: click the top cap and press {key:DELETE}, which deletes the face. {key:TOGGLE_EDIT} goes back.
- In the Properties, Modifiers tab > Add Modifier > Generate > Solidify. Set Thickness to 0.12.
- Handle: {key:ADD_MENU} > Mesh > Torus. With the mouse over the view, type each of these and confirm each one with Enter: {key:SCALE} 0.6; {key:ROTATE} X 90; {key:GRAB} X 1.55.
> The handle can stay a separate object. To join the two into one, first apply the Solidify (Apply, in the modifier's menu), click the handle, Shift + click the mug's body and press {key:JOIN}.
Next task: [add a material](#start-material).
@see edit-mode transform selection

## 2. Adding a material {#start-material}
@tags tutorial material color texture assign beginner
![The Material tab with the Base Color changed and the view in Material Preview.](inicio-material.png)
- Click the object and open the Material tab of the Properties.
- If there is no material, click New.
- Under Surface, change the Base Color.
- To see roughness and metal, click Material Preview, among the shading buttons at the top of the 3D view.
A second color on some faces:
- In the Material tab, click + (new slot) and then New; pick the other Base Color.
- {key:TOGGLE_EDIT}, then {key:SELECT_FACE}; click the faces (Shift adds).
- Click Assign and go back with {key:TOGGLE_EDIT}. The Assign button only shows in Edit Mode.
Next task: [make a rig](#start-rig).
@see viewport-shading edit-mode

## 3. Making a rig {#start-rig}
@tags tutorial rig skeleton armature auto rig human automatic weights pose beginner
![The Human meta-rig with In Front on, so the bones show through the mesh.](inicio-rig.png)
Have a character made of a single mesh, standing at the world origin, facing -Y.
- {key:ADD_MENU} > Armature > Human.
- In the Data tab of the Properties, turn In Front on to see the bones through the mesh.
- {key:TOGGLE_EDIT}: select the bone ends and move them with {key:GRAB} onto the character's joints. {key:TOGGLE_EDIT} goes back.
- In the Data tab, click Generate Rig.
- Click the mesh, then Shift + click the generated rig (the order matters: the rig last).
- {key:PARENT_SET} > With Automatic Weights. The status bar says whether it worked or what is missing.
- With the rig selected, {key:MODE_POSE_TOGGLE} > Pose Mode. Select a control and turn it with {key:ROTATE}: the mesh follows.
Next task: [animate a cycle](#start-animate).
@see bones-edit pose-mode weight-paint

## 4. Animating a short cycle {#start-animate}
@tags tutorial animate cycle repeat loop keyframe bounce extrapolation beginner
![The timeline with the keyframes of the cube that goes up and down.](inicio-animar.png)
This cycle makes an object go up and down forever (with a pose the steps are the same, in Pose Mode).
- On the timeline, set End = 25.
- Go to frame 1, select the object and, with the mouse over the 3D view, press {key:INSERT_KEY}.
- Go to frame 13, move with {key:GRAB} Z 2 and Enter, and press {key:INSERT_KEY}.
- On the timeline, click the key of frame 1 to select it; right click > Copy.
- Go to frame 25; right click > Paste.
- On the timeline, right click > Select All; right click > Extrapolation > Cycle.
- Set End back to 24 and press {key:PLAY} to play. Frame 25 repeats frame 1, so it stays outside the range.
> The timeline only goes up to End: that is why it stays at 25 while you paste the last key.
See it done: [open the example: bouncing ball](example:bounce). Next task: [render a movie](#start-render).
@see timeline keyframes interpolation

## 5. Rendering a movie {#start-render}
@tags tutorial render video movie mp4 avi animation record folder beginner
![The Render tab: the summary of what will be written and the button to record a movie.](inicio-render.png)
- Open the Render tab of the Properties. Below the buttons there is a summary: how many frames, in which format and where. A new scene writes PNG images, one per frame.
- Click Record an MP4 Movie (on Android the button records AVI).
- In the Output tab, check the folder, Start, End and the resolution.
- Render menu > Render Animation..., check the summary and click Render. {key:RENDER_ANIMATION} starts right away, without asking. Esc stops the render.
- At the end, the render window shows what was written: on Windows, the Open Folder button; on Android, Save a Copy...
To practice without building a scene: [open the example: bouncing ball](example:bounce).
@see camera-view welcome

# 3D Viewport {#viewport}
The 3D Viewport is where the scene is viewed and edited. This chapter covers navigation, selection and transforms.

## Navigating the view {#viewport-navigation}
@tags orbit zoom pan view numpad camera navigation mouse
| Mouse or key | Action |
|---|---|
| Middle button | Orbit. |
| Shift + middle button | Pan. |
| Wheel | Zoom. |
| {key:VIEW_FRONT} / {key:VIEW_RIGHT} / {key:VIEW_TOP} | Front, right and top views (with Ctrl: back, left, bottom). |
| {key:VIEW_PERSP_ORTHO} | Toggle perspective / orthographic. |
| {key:VIEW_ORBIT_LEFT} / {key:VIEW_ORBIT_RIGHT} / {key:VIEW_ORBIT_UP} / {key:VIEW_ORBIT_DOWN} | Orbit in steps. |
| {key:VIEW_SELECTED} | Frame the selection. |
| {key:VIEW_ALL} | Frame everything. |
| {key:VIEW_CAMERA} | Look through the camera. |
The axis gizmo in the top right corner also rotates the view (click an axis to align). The buttons below it zoom and pan by dragging. Without a numpad or a middle button, turn on the emulations in Preferences > Navigation.
@see walk camera-view selection

## Walk navigation {#walk}
@tags walk wasd fly first person
{key:WALK} (Blender's Walk; on an ABNT2 keyboard, Shift + the key left of 1) captures the mouse and moves through the scene like a game:
| Key | Action |
|---|---|
| Mouse | Look around. |
| W / A / S / D | Move forward, left, back and right (flying where you look). |
| E or Space / Q | Up / down. |
| Shift / Alt | Run / walk slowly. |
| Wheel | Changes the speed. |
| Click or Enter | Confirm the new view. |
| Right-click or Esc | Back to the previous view. |
Looking through the camera ({key:VIEW_CAMERA}), Walk moves the camera itself. On confirm, auto keying records the position and the change becomes an undo step.
@see viewport-navigation camera-view

## Selecting {#selection}
@tags click box select all invert cycle x-ray
- Click selects; Shift + click adds to or removes from the selection.
- Drag on empty space (Select tool) for box selection.
- Ctrl + right drag draws a lasso and adds what is inside to the selection; with Shift it removes (objects, mesh and bones). A click without dragging is still Extrude to Cursor in a mesh being edited.
- {key:SELECT_ALL} selects all, {key:DESELECT_ALL} deselects and {key:SELECT_INVERT} inverts.
- Clicking again at the same spot switches to the object behind (useful with overlapping objects or bones inside the mesh).
- With X-ray on ({key:XRAY}) meshes become transparent and what is hidden behind can be selected.
The active object (the last one clicked) is drawn in a lighter orange: it is the one the Properties show.
@see transform outliner

## Move, rotate and scale {#transform}
@tags g r s transform axis plane snap trackball clear
{key:GRAB} moves, {key:ROTATE} rotates and {key:SCALE} scales the selection following the mouse. While transforming:
| Key | Action |
|---|---|
| {key:MODAL_AXIS_X} / {key:MODAL_AXIS_Y} / {key:MODAL_AXIS_Z} | Constrain to an axis of the chosen orientation (again: Global, or Local when the chosen one is Global; again: free). |
| {key:MODAL_PLANE_X} / {key:MODAL_PLANE_Y} / {key:MODAL_PLANE_Z} | Constrain to the plane of the other two axes. |
| Ctrl | Snap: 0.1 m, 5° or 0.1 scale. |
| Numbers (0-9, ., -) | Types the value: G 2 moves 2 m, R 90 rotates 90° more, S 0.5 scales by half; - flips the sign and / inverts it (1/x). With an axis, the value goes on it; free, Tab moves to Y and Z. The mouse stops counting while there are numbers. |
| Tab / Ctrl+Tab | The next or the previous value. |
| Backspace / Ctrl+Backspace | Deletes a character / the whole value (all deleted: the mouse counts again). |
| = or an operator (+ * ( ) | Expression mode: the whole math with units (=1m+30cm, 90*2, sqrt(2)); X, Y and Z become letters. |
| G / R / S | Switch transform midway; R R becomes trackball. |
| Click or {key:MODAL_CONFIRM} | Confirm. |
| Right-click or {key:MODAL_CANCEL} | Cancel. |
{key:CLEAR_LOCATION}, {key:CLEAR_ROTATION} and {key:CLEAR_SCALE} reset location, rotation and scale. Children of a selected object move with their parent.
@see manipulators pivot cursor3d

## Manipulators {#manipulators}
@tags gizmo tool move rotate scale transform global local
The toolbar on the left of the view has Select, Move, Rotate, Scale and Transform (all three). With one of them active, the manipulator appears at the center of the selection:
- Move: arrows (one axis), squares (one plane) and the center ball (free, in the view plane).
- Rotate: one ring per axis, the white ring (around the view direction) and the inside (trackball).
- Scale: axes with boxes, planes, center ball and outer ring (uniform).
Ctrl snaps while dragging. Shift + dragging an arrow or box uses its plane. While dragging only the active handle is shown, with the angle or distance.
The manipulator sits at the pivot point and uses the orientation chosen in the header (see Pivot point and orientations). The size is in Preferences > Viewport > Gizmo Size.
@see transform pivot preferences

## Pivot point and orientations {#pivot}
@tags pivot center origin individual median bounding box cursor active orientation global local normal gimbal view parent axes only locations
The pivot point is the center of rotations and scales. Pick it with the button next to the orientation in the view header, or with {key:PIVOT_MENU} (a menu at the mouse):
| Pivot | Rotates and scales about |
|---|---|
| Bounding Box Center | The center of the box around the selection. |
| 3D Cursor | The 3D cursor. |
| Individual Origins | Each object's origin; in Edit Mode, the center of each island of selected faces (or edges); for bones, each one's head. |
| Median Point | The median of the selected elements (the default). |
| Active Element | The active object, bone or element (in Edit Mode, the last one clicked). |
"Only Locations" (Object and Pose Mode) makes rotating and scaling move only the positions: objects and bones keep their rotation and scale.
The orientation picks the axes of the manipulators and of {key:MODAL_AXIS_X} / {key:MODAL_AXIS_Y} / {key:MODAL_AXIS_Z}. Pick it in the header menu or with {key:ORIENT_MENU}:
| Orientation | Axes |
|---|---|
| Global | The world's. |
| Local | The active object's; with several objects (or bones in Pose Mode), each one uses its own. |
| Normal | In Edit Mode, the selection's (face normal, edge direction); for bones, their direction; in Object Mode, the active object's. With Individual Origins, each island uses its own normal. |
| Gimbal | The axes of the object's XYZ Euler rotation (turning about one leaves the other angles alone). |
| View | Right, up and toward the viewer. |
| Cursor | The 3D cursor's rotation. |
| Parent | The object's (or the active bone's) parent's; without a parent, the world's. |
The UV Editor has its own pivot in its header: bounding box center (default), median point or individual origins (each UV island).
@see transform manipulators cursor3d

## Pivot apart from the origin (Maya style) {#pivot-maya}
@tags pivot maya center pivot bake insert origin rotate scale separate axis cinema 4d
Each object can have a rotate pivot and a scale pivot apart from its origin, like Maya's rotatePivot and scalePivot. Without a pivot (the default), everything works as before.
- **Object > Pivot > Center Pivot** puts both pivots at the center of the geometry's bounding box. The origin, the mesh and the location, rotation and scale values do not change (unlike Set Origin, which moves the origin).
- With a single object (Median Point, Bounding Box or Active Element pivot) or with Individual Origins, {key:ROTATE} turns about the rotate pivot and {key:SCALE} scales from the scale pivot; the origin does not move. With the 3D Cursor pivot it turns about the cursor as always.
- **Affect Only Pivots** (same menu): {key:GRAB} and the manipulator move the pivots where you release, and the object goes back in place. One or the other: turning this on turns "Affect Only Origins" off.
- **Bake Pivot** moves the pivot's compensations into the object's location; **Reset Pivot** puts the pivots back on the origin. In both, the object does not move.
- Apply Transform and Set Origin on an object with pivots leave the pivots at the same place in the world.
The pivots are saved in the .tlend in an optional block at the end of the file, only when some object has one: an older Tlender opens the rest of the file and ignores them.
@see pivot transform

## Construction history (Maya style) {#construction-history}
@tags history construction maya inputs polycylinder parametric nodes redo radius delete history cinema 4d
With construction history a mesh keeps how it was made and its parameters stay editable, like Maya's INPUTS. Off by default: nothing changes until you turn it on.
- **Object > Construction History > Record Construction History** turns recording on. From then on each new primitive (Add > Mesh) gets the generator node (polyCylinder1, polyCube1...) and the Edit Mode operations done on it (Bevel, Inset, Extrude Along Normals, Loop Cut, Subdivide, Poke, Triangulate and the other Edit Mode ones, except Knife and Rip) become nodes (polyBevel1, polyExtrudeFace1...). Moving vertices with G / R / S becomes a polyTweak node.
- **History Nodes...** opens the window with the active object's nodes. Changing the generator's radius, height or segments or a node's setting (Bevel width, Inset thickness, Extrude distance) redoes the whole mesh: the following operations follow the new shape. Each change is an undo step.
- **Delete Node** takes a node out and redoes the rest. If a node after it no longer fits (the vertex count changes, for instance changing the segments with operations after), the change is refused and nothing changes.
- An operation that doesn't enter the history and changes the topology (Knife, Join, delete...) stops the history: the nodes stay only for reference. A mesh with shape keys or vertex groups is not redone (they would be lost).
- **Delete History** (Object > Delete History) removes the construction history and applies the modifiers; the mesh stays as it is.
The history is saved in the .tlend in an optional block at the end of the file, only when some mesh has one: an older Tlender opens the mesh as it is.
@see pivot-maya

## 3D cursor {#cursor3d}
@tags cursor snap shift s origin
The 3D cursor (the red and white ring) marks where new objects are created.
- Shift + right-click places the cursor on the surface under the mouse, turned like the view (the Cursor orientation uses this rotation).
- {key:SNAP_MENU} opens the Snap menu: cursor to selected, to active or to world origin; selection to cursor (with or without keeping the offset).
- {key:CURSOR_RESET} returns the cursor to the origin and frames everything.
In Edit Mode, {key:ADD_MENU} adds the primitive into the edited mesh, at the cursor.
@see add-objects

## Viewport shading {#viewport-shading}
@tags solid rendered wireframe material preview matcap studio flat cavity shadow outline x-ray color background hdri pie
The four buttons at the right of the view header choose the shading, as in Blender (each 3D view has its own):
| Mode | What it shows |
|---|---|
| Wireframe | Only the edges. With X-ray (the default) nothing hides the edges behind. |
| Solid | The meshes with studio lighting, a MatCap or flat, without materials. |
| Material Preview | The result of each material's output, as the render makes it (shader mixes, procedural and image textures, emission, glass, dithered transparency, normal maps and bump: the same node program, per pixel on the GPU) lit by an HDRI, rasterized: fast, no path tracing. The first time the materials compile in the background (a few seconds) and plain colors show until then. |
| Rendered | The real renderer, refining while you stop moving. |
- {key:SHADING_PIE} opens the shading pie at the mouse: drag toward an item and release the key, or click. The items: the four modes, toggle X-ray and toggle overlays.
- {key:SHADING_WIRE_TOGGLE} toggles between wireframe and the shading before it.
- {key:XRAY} toggles the X-ray of the current mode (Wireframe has its own).
The arrow right of the buttons opens the mode's options:
- Lighting (Solid): Studio (five lights fixed to the camera, with specular highlights from the materials' metallic and roughness), MatCap (a painted sphere looked up by the screen normal; Flip mirrors it) or Flat (the color alone). The thumbnails pick the light or the MatCap.
- Color (Solid): Material (each slot's base color), Object, Attribute (the mesh's first color attribute, the one simulations and importers write; white without any), Single, Random (from the object's name), Texture and UV Grid.
- Texture (Solid): Image Alpha as in Blender — Clip (not drawn below the Threshold, 0.1), Dithered or None (opaque) — and Channel: instead of the image, what reaches an input of the main shader, read from the node tree (Base Color, Metallic, Roughness, Normal, Emission, Alpha, AO, Specular, Transmission, Coat, Subsurface, Height), with textures, procedurals and mixes; data (metallic, roughness) show without the color curve.
- Background: Theme, World (the world color) or Viewport (a color of its own).
- Options: backface culling, X-ray with opacity, shadow (from a directional light), cavity (World darkens the crevices, Screen uses the normals' curvature, or both), object outline (with its color) and specular lighting.
- Depth of Field (Solid): looking through the camera, its blur, the same as the final render's.
- Material Preview: the HDRI (Forest, Studio, City, Courtyard, Interior, Night, Sunrise and Sunset), rotation, strength, the world's opacity behind the objects and blur.
- Material Preview > Scene World: lights with the scene's world (World tab) instead of the HDRI (the world is evaluated on a grid and becomes the preview's gradient and light lobes). Volume-only materials show as volumes.
> Each view's options go into the file (.tlend) with the saved view.
@see viewport-overlays viewport-gizmos rendered-viewport texture-view smooth-shading

## Viewport overlays {#viewport-overlays}
@tags overlay outline selection grid floor axes statistics origins extras relationship wireframe face orientation normals crease seam
The button with two circles toggles every overlay ({key:OVERLAYS_TOGGLE}); the arrow next to it opens the popover, like Blender's Viewport Overlays:
- Guides: floor, X, Y and Z axes, text info, statistics (objects, vertices, edges, faces and triangles; in Edit Mode, the mesh's selection) and the 3D cursor.
- Objects: extras (cameras, lights and empties), relationship lines, outline selected and origins (of the selected objects or of all).
- Outline Selected: selected objects get an orange outline around their silhouette (the active one lighter), drawn in screen space and fainter where another object is in front. The list picks Outline Only (the default), Edges (every edge of the object, the former look) or both. Its width is in Preferences > Viewport > Outline Width.
- Geometry: wireframe over the shading (with a threshold: below 1 it hides the edges between nearly flat faces, also in Wireframe shading; and opacity), fade inactive geometry (Edit Mode) and face orientation (faces seen from behind in red).
- Bones and Pose Mode: the bone overlays' options.
- Mesh Edit Mode: faces and centers, the edge marks (seams, sharp, crease and bevel weight, in Blender's colors) and the vertex, split and face normals with their size.
With the overlays off the view shows only the shading (neither the bones nor the Edit Mode mesh), as in Blender. In the Rendered viewport the overlays stay over the image and hide behind the surfaces.
@see viewport-shading viewport-gizmos bone-overlays edit-mode

## Viewport gizmos {#viewport-gizmos}
@tags gizmo manipulator navigation move rotate scale light camera lens size
The button with the axes toggles every gizmo; the arrow opens the popover:
- Navigate: the navigation gizmo and the zoom, pan, camera and perspective buttons.
- Active Tools: the manipulator of the Move, Rotate, Scale or Transform tool.
- Active Object: the gizmos of the active light and camera. Light size: drag the yellow ring around the light (a point or spot light's radius, an area light's size). Lens: drag the diamond above the camera's frame (the focal length). Ctrl rounds, right click or Esc cancels.
- Object Gizmos: Move, Rotate and Scale show the manipulator even with the Select tool.
@see viewport-overlays manipulators

## The camera {#camera-view}
@tags camera lens focal length framing view sensor shift orthographic panoramic fisheye equirectangular clipping passepartout guides thirds golden safe areas
- {key:VIEW_CAMERA} looks through the scene camera (with its roll, shift and projection); the frame border selects the camera.
- Looking through the camera, the mouse wheel (and Ctrl + middle drag) zooms the frame in or out without leaving the camera or moving it, and Shift + middle drag moves the frame in the view; {key:VIEW_ALL} fits the frame again. Orbiting leaves the camera, as in Blender.
- {key:CAMERA_TO_VIEW} puts the camera at the current view.
- Walk navigation inside the camera moves the camera.
In the Properties (camera Data tab), as in Blender:
- Lens: Type (Perspective, Orthographic, Panoramic), focal length in mm or field of view, orthographic scale, Shift X/Y and the Clip range (start and end: what is outside does not show to the camera).
- Panoramic: Equirectangular (with the latitude and longitude range), Fisheye Equidistant, Fisheye Equisolid and Mirror Ball, as the ones of Cycles.
- Camera: the sensor and camera presets of Blender (Full frame, APS-C, Super 35, Alexa, RED...), the Sensor Fit (Auto, Horizontal, Vertical) and the size.
- Viewport Display: size, limits, name, passepartout (opacity), safe areas and the composition guides (thirds, golden ratio, golden and harmony triangles, center, diagonals).
| Where | What it turns on |
|---|---|
| Overlays > Camera | guides, safe areas and name; focus plane and limits |
| Gizmos > Camera > Focus | drag the focus in the view |
The render uses the scene camera; without a camera, add one with {key:ADD_MENU} > Camera.
@see camera-dof render-settings walk

## Depth of field {#camera-dof}
@tags dof focus blur bokeh aperture fstop f-stop blades anamorphic focus plane purple eyedropper hyperfocal circle of confusion
Turn Depth of Field on in the camera Properties (the panel header):
- Focus Object: the camera focuses at its distance along the view axis; without one, the Focus Distance.
- The eyedropper next to the distance: click a surface in the view and it becomes sharp. The one of the object picks the focus object.
- F-Stop: the smaller, the blurrier (the aperture is the lens / (2 × f-stop), as in Cycles).
- Blades and Rotation: the shape of the bokeh (0 = round); Ratio above 1: the oval bokeh of an anamorphic lens.
- The panel shows the sharp range (where the blur stays under the Circle of Confusion; 0.03 mm on full frame).
In the viewport, the selected camera (or the one of the camera view) shows the translucent purple focus plane at the focus distance: it cuts the objects where the image is sharp. The near and far limits of the depth of field show in lilac.
- Drag the purple dot (on the axis of the camera) to move the focus; Ctrl steps 0.1 m, Shift is fine, right click or Esc cancels.
- Overlays > Camera turns the plane and the limits on and off; Gizmos > Camera > Focus, the dot.
- The Rendered viewport shows the blur while looking through the camera.
- Solid view shows the same blur when looking through the camera with the Depth of Field option (shading popover), and Material Preview always: computed on the GPU from the camera's circle of confusion, at half resolution and composited with the sharp image (not with X-ray).
> The blur is the one of Cycles on the CPU and the GPU, also for the orthographic and panoramic cameras.
@see camera-view rendered-viewport

# Objects and modeling {#modeling}
Creating objects, organizing the scene and editing meshes.

## Adding and organizing objects {#add-objects}
@tags add primitive cube sphere duplicate delete hide rename
{key:ADD_MENU} opens the Add menu, with search (just type): meshes (plane, cube, UV sphere, ico sphere, cylinder, cone and torus), curves, camera, lights, armature, empty and lattice (the Lattice modifier's cage). Everything is created at the 3D cursor.
| Shortcut | Action |
|---|---|
| {key:DUPLICATE} | Duplicate and start moving. |
| {key:DELETE} | Delete the selection. |
| {key:HIDE} / {key:UNHIDE} | Hide the selection / show everything again. |
| {key:RENAME} | Rename the active item (object, bone or node) in a field at the mouse. |
Repeated names get .001, .002..., as in Blender.
@see outliner parenting cursor3d curves

## Outliner {#outliner}
@tags tree list hierarchy collection visibility search filter isolate duplicate rename
The Outliner lists the collections and, inside them, the objects as a tree: children sit inside their parent and bones inside the armature.
- Header: the Search field (Ctrl+F) shows only what has the words in its name (the collections and the parents of the matches open by themselves); the funnel opens the filter; the button beside it adds a collection inside the active collection.
- Filter: the restriction toggles shown (Exclude from View Layer, Selectable, Hide in Viewport, Disable in Viewports, Disable in Renders), object children, bones and the object types (meshes, armatures, empties, lights, cameras, others). Each Outliner has its own.
- A click selects (on a collection, it becomes the active collection, where new objects go), Ctrl+click adds or removes, Shift+click selects the objects between the last clicked one (or the active one) and this one, hidden and disabled ones included; Ctrl+Shift+click adds the range to the selection.
- Double-click or {key:RENAME} renames (objects, bones and collections).
- Toggles: a click turns them on or off; Ctrl+click isolates (only that collection, its parents and its children stay; again: everything back); Shift+click applies to the children too. On an object's eye, Ctrl+click isolates the object. Pressing a toggle and dragging over the other rows gives them all the same state (Blender's drag toggle).
- Shift+click on a collection's arrow opens or closes everything inside it.
- Dragging an object onto another parents it; dropping it on a collection moves it there (with Ctrl, also links it); dropping it on the empty space clears its parent. When the dragged object is selected, the other selected ones go along. Dragging a collection onto another puts it inside (with the other selected collections). Dragging near the edge scrolls the list.
- Right click a collection: New Collection, Duplicate Collection (with copies of the objects), Duplicate Linked (the same objects), Rename, Delete, Delete Hierarchy, Select/Deselect Objects, Expand/Collapse All, Instance to Scene, Set Color, Visibility (isolate, show or hide with children, render) and Exclude from View Layer.
- Right click an object: Select, Select Hierarchy, Deselect, Duplicate, Duplicate Linked, Copy, Paste, Rename, Delete, Delete Hierarchy, Hide/Show, Isolate, Move to Collection, Link to Collection and Mark as Asset. On the empty space: New Collection, Paste, Show All and Expand/Collapse All.
- With the mouse over it: {key:OUTLINER_SELECT_ALL} selects all, {key:OUTLINER_DESELECT_ALL} deselects, {key:OUTLINER_DELETE} deletes the selected objects and collections (the objects of a deleted collection go to the one above) and {key:OUTLINER_COLL_NEW} adds a collection.
- {key:OUTLINER_HIDE} hides the selected and {key:OUTLINER_UNHIDE} reveals everything; {key:OUTLINER_SHOW_ACTIVE} scrolls to the active object and {key:OUTLINER_SHOW_ALL} back to the top. Everything can be undone.
- Box select: drag on the empty space below the rows, or press {key:OUTLINER_BOX_SELECT} and drag anywhere in the list (right click or Esc cancels). It takes objects and collections; Shift adds, Ctrl removes, no key replaces the selection.
@see parenting properties collections

## Collections {#collections}
@tags collection group view layer exclude instance collection move link color
Collections group objects as in Blender: a tree that starts at the Scene Collection, with collections inside collections. An object can be in several at once; an object in none stays in the Scene Collection.
| Shortcut | Action |
|---|---|
| {key:COLL_MOVE} | Moves the selected objects to a collection (or to a new one). In Edit Mode, M is still Merge. |
| {key:COLL_LINK} | Also links the selected objects to a collection, without taking them out of the others. |
| {key:COLL_NEW} | Makes a new collection with the selected objects. |
- Visibility (in the Outliner): excluding from the view layer takes the collection out of the whole scene (nothing shows or renders); hiding is only in the viewport; disabling in renders takes it out of the render only; not selectable blocks clicks. They apply to the collections inside too.
- Properties > Object > Collections: the object's collections, + to link it to another and X to take it out of one.
- Collection instance: Add > Collection Instance makes an empty that shows and renders the objects of a collection (Blender: Instancing > Collection). On any empty: Properties > Object > Instancing, with the Instance Offset (the point of the collection that sits at the empty's origin). A collection inside an instanced one also shows (up to 8 levels).
- Particles and hair can scatter the objects of a collection (Properties > Particles > Render > Collection; hair > Scattered objects > Collection).
- .blend imports and exports the tree (colors, visibility, instances) in the 6 versions; .tlend keeps it all since v40 (older files open with everything in Collection).
@see outliner particles hair

## Properties {#properties}
@tags tabs render scene object modifiers data bone material
The Properties editor shows settings in tabs in the icon column on the left: Render and Scene at the top; then Object, Modifiers, Data (mesh, camera, light, armature or empty), Bone, Bone Constraints and Material. Tabs the active object does not use are not shown.
- Number fields: one click types a value; press and drag changes it. While dragging, the cursor hides and stays put (it never hits the screen's edge), the field turns darker and, on release, the cursor comes back where it was.
- Green fields are animated; yellow ones have a keyframe on the current frame.
- The path at the top ("Cube > Data") shows what is being edited.
- With the mouse over the editor, {key:PROPS_TAB_NEXT} and {key:PROPS_TAB_PREV} go to the next or previous tab.
- In the Modifiers tab, "Add Modifier" opens Blender's menu grouped by kind (Edit, Generate, Deform, Normals, Physics), with type-to-search.
@see keyframes bone-constraints render-settings

## Edit Mode {#edit-mode}
@tags edit vertex edge face extrude mesh tab modeling
{key:TOGGLE_EDIT} enters and leaves Edit Mode for the active mesh.
| Shortcut | Action |
|---|---|
| {key:SELECT_VERTEX} / {key:SELECT_EDGE} / {key:SELECT_FACE} | Vertex, edge or face selection. |
| {key:EXTRUDE} | Extrude the selection (and move): faces as a region, edges into faces, vertices into loose edges. |
| {key:GRAB} / {key:ROTATE} / {key:SCALE} | Transform the selection. |
| {key:ADD_MENU} | Add a primitive inside this mesh. |
| {key:EDGE_MENU} | Edge menu: mark and clear seams and sharp edges. |
| {key:UV_MENU} | UV menu: unwrap and projections. |
| {key:SELECT_LINKED_PICK} / {key:DESELECT_LINKED_PICK} | Select (or deselect) the linked part under the mouse; seams split the parts. |
| {key:SELECT_LINKED} | Select everything linked to the selection. |
Meshes support n-gons. Vertex groups receive the selected vertices from the Data > Vertex Groups panel.
@see mesh-tools uv-unwrap vertex-groups smooth-shading loop-select

## Editing Several Objects {#multi-edit}
@tags several objects multi object editing tab selected together meshes curves armatures
With several meshes selected (or curves, or armatures), {key:TOGGLE_EDIT} puts all of them in Edit Mode, as in Blender 2.8+. The active object stays active; the others come along and show the edit overlay.
- A click selects the nearest element in any of the objects (that object becomes the active one); a click without Shift clears the others' selection. The box, {key:SELECT_ALL}, {key:SELECT_LINKED} and loops work on all of them.
- {key:GRAB} / {key:ROTATE} / {key:SCALE} and the manipulators transform everyone's selection about one pivot (Individual Origins: each island about its own center).
- {key:EXTRUDE}, {key:EDIT_DUPLICATE}, {key:DELETE}, Bevel, Inset, Merge, UV Unwrap, seams, shading and the hard surface operators run on each object with a selection; Loop Cut, Knife and Poly Build work on the object under the mouse.
- One {key:UNDO} undoes the operation on all of them; the status bar adds up the meshes' counts; leaving the mode takes all of them out.
- A mesh used by two objects (Duplicate Linked) goes in once.
@see edit-mode mesh-tools hide-isolate

## Hide and Isolate {#hide-isolate}
@tags hide show reveal isolate local view numpad slash h alt shift
Blender's ways of looking at one part alone:
| Shortcut | Where | What it does |
|---|---|---|
| {key:LOCAL_VIEW} | Any mode | Local View: only the selected objects (in Edit Mode, the ones in it) in this 3D view, framed. Again: everything and the view come back. Only this view changes. |
| {key:EDIT_HIDE} / {key:EDIT_HIDE_UNSELECTED} / {key:EDIT_REVEAL} | Edit Mode | Hide the selection / the rest / show everything (selected): mesh vertices, edges and faces, curve points and bones, in every object in the mode. |
| {key:HIDE} / {key:HIDE_UNSELECTED} / {key:UNHIDE} | Object Mode | Hide the selected objects / the others / show them all. |
| {key:POSE_HIDE} / {key:POSE_HIDE_OTHERS} / {key:POSE_UNHIDE} | Pose Mode | The bones. |
| {key:SCULPT_HIDE_FSET} / {key:SCULPT_ISOLATE_FSET} | Sculpt | Hide or isolate the face set. |
- What is hidden in Edit Mode doesn't show and can't be selected; operators leave it alone. Object Mode shows the whole mesh. Hiding is saved in the file and in undo, and the hidden faces are Sculpt's (as in Blender).
- In the Outliner, Ctrl+click on the eye isolates a collection or an object; in the Graph Editor, Shift+H isolates curves; in the Light Editor, Solo isolates lights.
- Also in View > Local View and in the Object / Mesh / Curve / Armature > Show/Hide menus.
@see multi-edit outliner sculpt-mask

## Edit Mode tools {#mesh-tools}
@tags toolbar active tool manipulator gizmo handle extrude region normals individual cursor inset bevel loop cut offset edge loop knife bisect poly build spin smooth randomize edge slide vertex slide shrink fatten push pull shear to sphere rip edge extend vertices
In a mesh's Edit Mode, in any workspace (Layout, UV Editing, Hard Surface...), the 3D view's toolbar gets Blender's modeling tools below Select / Move / Rotate / Scale / Transform. The chosen tool stays active and shows its gizmo, as in Blender: dragging the gizmo runs the operation with a live preview and releasing the button confirms (the Adjust Last Operation panel still applies). Clicking or dragging away from the gizmo selects.
- Buttons with a small corner triangle hold a group (Extrude, Loop Cut, Knife, Smooth, Slide, Shrink, Shear, Rip): right click, or holding the button, lists the group's other tools. The active tool's settings are in a strip at the top of the view.
- The toolbar's categories (Select, Transform, Extrude and create, Cut, Edges and borders, Deform, Clean up and join; in Object Mode, the Modeling ones) sit side by side in columns, 3 by default. Each category has a grip (a dash) on top: drag it to another place in a column or to the side of a column (a new column), and a line shows where it will land, like docking the areas. Right click on the grip picks 1 to 4 columns or goes back to the default. The arrangement is kept in the preferences.
| Tool | Gizmo | How to use |
|---|---|---|
| Extrude Region | A + on the normal (or three on X/Y/Z) | Drag the +: extrudes and moves along it. Vertices become edges, edges become faces. |
| Extrude Along Normals / Individual | Handle on the normal | Drag the handle: extrudes and pushes along the normals (each face on its own for Individual). |
| Extrude to Cursor | — | Click: the selection is extruded to the mouse (nothing selected: a new vertex). Also Ctrl+right click. |
| Inset Faces | Ring around the selection | Drag the ring. |
| Bevel | Handle on the normal | Drag the handle; the wheel changes the segments. |
| Loop Cut / Offset Edge Loop Cut | The ring under the mouse | Click and drag to cut and slide; Offset: drag to open a loop on each side of the selected edges. |
| Knife / Bisect | — | Knife: clicks; Bisect: drag a line (cuts the selected faces by its plane). |
| Poly Build | The element under the mouse | Drag a vertex (moves) or an edge (extrudes); Ctrl+click makes faces and vertices; Shift+click deletes. |
| Spin | Dial at the 3D cursor with two + | Drag a +: the angle follows the mouse around the cursor (Ctrl: 5° steps). Steps and axes in the tool's strip. |
| Smooth / Randomize | Handle on the normal | Drag to the right. |
| Edge Slide / Vertex Slide | Handle / ring | Drag: the edges slide over the neighbor faces; the vertex, along the edge the mouse heads to. |
| Shrink-Fatten / Push-Pull | Handle on the normal | Along the normals; or toward the selection's center. |
| Shear / To Sphere | Four bars / — | Drag a bar (shears in the view); To Sphere: drag to the right. |
| Rip Region / Rip Edge | Ring | Drag: the faces on the mouse's side come loose; or the vertices extend along the nearest edge ({key:MESH_RIP_EDGE}). |
- {key:EXTRUDE} follows the select mode, as in Blender: in vertex mode one vertex (or vertices with no edge between them) becomes a loose edge; with edges and faces, the faces extrude together as a region, edges off them become faces and lone vertices become edges. Extruding a whole sheet (no border with unselected faces) closes a shell: the original stays, flipped.
- The Hard Surface workspace keeps its extra column beside it (Bridge, Grid Fill, Poke, Subdivide, Crease, LoopTools, Merge...).
- The toolbars on the left (the main one, the Edit Mode one, the modeling extras, Sculpt and Retopology) sit side by side and apart, with the tool groups split by a thin line; a toolbar taller than the view scrolls with the mouse wheel. {key:TOOLBAR} hides the toolbars.
@see edit-mode hard-surface merge

## Select Loops {#loop-select}
@tags edge loop ring alt click select loops boundary region face loop pole
As in Blender, in Edit Mode:
| Shortcut | Action |
|---|---|
| Alt+click | Selects the edge loop of the edge under the mouse (in face mode, the face loop). |
| Shift+Alt+click | Adds the loop; on a selected loop, removes it. |
| Ctrl+Alt+click | Selects the edge ring (the parallel edges across the quads). |
| Shift+Ctrl+Alt+click | Adds or removes the ring. |
- The loop goes through vertices of 4 edges and stops at poles (3, 5 or more edges), n-gons and triangles; on a boundary it follows the boundary up to the corners. Clicking again on a boundary edge whose loop is all selected selects the whole boundary (and the next click goes back to the side). An edge of an n-gon (a cylinder's cap) selects its rim.
- The ring goes through quads only and stops at boundaries and n-gons.
- With Emulate 3 Button Mouse in the Preferences, Alt+click navigates: loops go to double click (Shift adds, Alt removes, Ctrl is the ring), as in Blender.
- Mesh > Select Loops (also Edit and the context menu): Edge Loops and Edge Rings (from the selected edges), Select Loop Inner-Region (the faces enclosed by the selected edges, the smaller side) and Select Boundary Loop (the edges around the selected faces; face mode switches to edge mode).
> Tlender's selection lives on the vertices: a ring in edge mode also shows the edges joining the ring's edges.
@see edit-mode

## Smooth shading {#smooth-shading}
@tags shade smooth flat auto smooth angle sharp edge normals
Smooth shading belongs to each face of the mesh, as in Blender: a smooth face interpolates its corner normals (the mesh looks round), a flat face shows its own normal. It applies in the viewport (Solid, X-ray, Texture, Weight Paint, Edit Mode, the mesh deformed by the armature) and in the render.
| Command | Where | What it does |
|---|---|---|
| Shade Smooth / Shade Flat | Object (and the context menu) | Every face of the selected objects. |
| Shade Auto Smooth | Object | Smooth faces, but the edges between faces further apart than the angle (30°, as in Blender) stay sharp, also while the mesh moves. |
| Shade Smooth by Angle | Object, Face | Smooth faces and the edges over the angle marked sharp (once). |
| Shade Smooth / Shade Flat | Edit Mode > Mesh > Face | Only the selected faces. |
| Mark / Clear Sharp | {key:EDGE_MENU} (Edge) | Smoothing does not cross the edge. |
- In Properties > Object > Viewport Display: Shading (Flat, Smooth or Mixed), Auto Smooth and its angle.
- Normals as Blender's: each smooth corner takes the mean of the smooth faces around its vertex, weighted by the corner angle, split by flat faces and sharp edges. A single sharp edge inside a smooth region changes nothing; it has to close a path.
- In the render, light coming from below the flat triangle near the terminator still lights the smooth face, and the shadow ray leaves from the smooth surface (Cycles' Shadow Terminator Geometry Offset): the terminator comes out smooth, without dark steps.
- Import: .blend brings the smooth faces, the sharp edges and Auto Smooth (on the mesh in 4.0, from the Smooth by Angle modifier in 4.1+); FBX, glTF, OBJ and PLY decide face by face from the file's normals.
> Older .tlend files open with every face of a smooth object smooth.
@see edit-mode viewport-shading weighted-normal

## Weighted Normal {#weighted-normal}
@tags weighted normal hard surface bevel modifier area angle face strength
Blender's Weighted Normal modifier, for hard surface modeling: every corner gets a normal made of the faces around its vertex, weighted by area (and/or corner angle). Large faces shade flat and narrow bevels shade smooth, without the smudges of plain smooth shading.
- Object > Weighted Normal (right below Shade Smooth, also in the context menu) turns it on or off on the selected objects, with Blender's defaults. Its settings are in Properties > Modifiers > WeightedNormal; Object > Viewport Display has the checkbox too.
| Setting | What it does |
|---|---|
| Weighting Mode | Face Area, Corner Angle, or Face Area and Angle. |
| Weight | 50: plain weighting by the value; above it the largest values win (100: only the largest face); below it, the opposite. |
| Threshold | Values closer than this count as equal (the same weight). |
| Keep Sharp | Sharp edges and flat faces still split the shading (weights per fan). |
| Face Influence | Only the strongest faces around a vertex count: Edit Mode > Mesh > Face > Face Strength (Weak, Medium, Strong). |
- Works with flat or smooth faces (the normals apply to every corner), in the viewport, in Edit Mode, on the mesh deformed by an armature (computed on the CPU) and in the render.
- .blend: imports and exports the modifier (4.0 gets the Auto Smooth it requires) and the face strengths.
> A common workflow: bevel the edges, Shade Auto Smooth, then Weighted Normal.
@see smooth-shading edit-mode

## Shape keys {#shape-keys}
@tags shape key blend shape morph corrective basis relative absolute expression facial blend propagate
Shape keys store alternative shapes of the same mesh (expressions, correctives), as in Blender. The first key (Basis) is the reference; in Relative mode every other key adds value × group weight × (key − relative key).
| Command | Where | What it does |
|---|---|---|
| + / − | Properties > Data > Shape Keys | The first + creates the Basis; the next ones, keys with the Basis' shape (value 1, as in Blender 5). |
| Value, range, group, Relative To | Below the list | The value stays inside the range; the vertex group weights the key; Relative To picks what it is measured from. |
| New Combined, Duplicate, Flip, Make Basis, Apply to Basis, Apply / Delete All, Copy from Objects | The list's arrow | Blender's operators. |
| Shape Key Lock (pin) | Next to Relative | Shows the active key alone. |
| Blend from Shape, Propagate | Edit Mode > Mesh > Shape Keys | The selected vertices move toward another key, or stay where they are in every key. |
- In Edit Mode you edit the active key; when you leave, the keys relative to it follow the change (if no vertex was added). A key's lock keeps it from being edited.
- The values are animatable: {key:INSERT_KEY} with the mouse over the value (or the diamond) keys Blender's path key_blocks["name"].value; the Dope Sheet has the Shape Key Editor mode and the Graph Editor shows the curves.
- Drivers: right-click the value > Add Driver (a corrective driven by a bone's rotation is the typical case); other drivers' variables can read the values.
- Performance: each key stores only the vertices it changes; the mix runs on the GPU with the skinning; undo does not copy the keys. Measured on 2 M vertices with 50 keys: changing a value costs 0.001 ms of CPU.
- Duplicating (Shift+D), copying and pasting geometry carry the keys along; Absolute mode interpolates the keys by the Evaluation Time (Linear, Cardinal, B-Spline, Catmull-Rom).
@see edit-mode drivers dope-sheet skinning

## Curves {#curves}
@tags curve spline bezier nurbs poly path circle bevel extrude tube cable taper profile fill convert
Curve objects like Blender's: Bezier, Poly and NURBS splines, evaluated into a mesh that shows in the viewport, the render, picking and the exporters. {key:ADD_MENU} > Curve: Bezier, Circle, NURBS Curve, NURBS Circle and Path, with Blender's defaults, at the 3D cursor.
| Panel (Properties > Data) | Settings |
|---|---|
| Shape | 2D/3D dimensions, viewport and render resolution, fill (2D: None, Back, Front, Both; 3D: Full, Back, Front, Half), twist method (Minimum, Tangent, Z-Up) and twist smoothing. |
| Geometry | Offset, extrude, taper object (Override, Multiply or Add mode) and map taper. |
| Bevel | Round (depth and resolution) or Object (the profile is another curve), and fill caps. |
| Active Spline | Type, cyclic, NURBS order and endpoint, resolution, smooth, tilt and radius interpolation. |
- Each point's radius thickens the bevel and its tilt turns the profile around the curve ({key:CURVE_TILT} and {key:CLEAR_SCALE} in Edit Mode).
- Object > Convert: Convert to Mesh (the evaluated mesh becomes a mesh object) and Convert to Curve (loose edges and face borders become Poly splines).
- Fast in big scenes: each spline is evaluated on a thread and kept; editing a point redoes only its spline and, if the vertex count doesn't change, the mesh is updated in place.
- Duplicate ({key:DUPLICATE}) copies the curve data.
- .tlend saves curves; .blend imports and exports curve objects (Blender 4.0 to 5.3) with bevel and taper objects and materials; FBX, glTF, USD, Alembic, OBJ, PLY and STL export the evaluated mesh, like Blender.
> Blender's custom bevel profile (Profile) comes in as Round; custom NURBS knots are recomputed.
@see curve-edit add-objects

## Editing curves {#curve-edit}
@tags edit mode curve handle vector aligned free auto extrude subdivide segment cyclic tilt radius
{key:TOGGLE_EDIT} on a curve enters its Edit Mode: the points, the Bezier handles (colored by type, as in Blender) and the NURBS control polygon.
| Shortcut | Action |
|---|---|
| Click / {key:SELECT_ALL} / box | Selects points and handles. |
| {key:SELECT_LINKED_PICK} / {key:SELECT_LINKED} | Selects the spline under the mouse / the splines with something selected ({key:DESELECT_LINKED_PICK} deselects). |
| {key:GRAB} / {key:ROTATE} / {key:SCALE} | Moves, rotates and scales points (with their handles) and handles alone. |
| {key:EXTRUDE} | Extends the selected end with a new point and starts moving it. |
| Ctrl+right click | A new point after the selected end (or a new spline). |
| {key:EDIT_DUPLICATE} | Duplicates the selected points into a new spline and starts moving. |
| {key:CURVE_HANDLE_MENU} | Handle type: Automatic, Vector, Aligned, Free, Auto Clamped, toggle free/aligned. |
| {key:CURVE_CYCLIC} | Closes or opens the spline. |
| {key:CURVE_MAKE_SEGMENT} | Joins the ends of two splines (or closes one). |
| {key:CURVE_TILT} / {key:CLEAR_SCALE} | Tilt / radius of the points, by dragging (Ctrl snaps). |
| {key:DELETE} | Delete vertices or segments. |
- Curve, Control Points and Segments menus: Subdivide, Switch Direction, Set Spline Type (converts between Poly, Bezier and NURBS like Blender), Smooth, Show Handles and Show Normals.
@see curves edit-mode transform

## Grease Pencil {#grease-pencil}
@tags grease pencil drawing 2d shapes box rectangle circle ellipse straight line polyline polygon arc curve bezier strokes layers keyframes onion skin eraser pen pressure bucket fill filling color paint area
2D drawing in 3D space, animated by drawing keyframes (like Blender's Grease Pencil).

**To start drawing** there are two ways:
- The **2D Animation tab** (next to Animation), like the one of Blender's 2D Animation template: a big view, the Dope Sheet with the layers below, the Outliner and Properties on the right. Entering it puts an active Grease Pencil in Draw Mode. On a scene without a Grease Pencil, the view shows **Create 2D Project**: one click sets up, **in the current scene** (nothing is deleted or replaced and it does not ask to save), the front camera "Camera 2D" (made the scene camera), the white background in the view (the scene's world stays as it is), the object "Stroke" with the layers "Fills" and "Lines", the materials "Solid Stroke", "Red Stroke" and "Solid Fill", Auto Keying on and Draw Mode. One {key:UNDO} takes it all back. To start from scratch, **2D Animation** on the splash screen opens a new file like Blender's template (no cube, white world). Saved tabs from before get the new tab and keep all of theirs.
- In any scene, {key:ADD_MENU} > Grease Pencil > Blank makes the "GPencil" object at the 3D cursor and stays in Object Mode (as Blender). Click the **Enter Draw Mode** button at the bottom of the view (or {key:MODE_POSE_TOGGLE}, the right button, or the mode selector). {key:TOGGLE_EDIT} enters **Edit Mode**, to select strokes.

An object with nothing drawn on the current frame shows as a mark with a pencil at its origin; a click on it selects it.

| Action | How |
|---|---|
| Draw | Drag with the left button, the pen or one finger. |
| Cancel the stroke | {key:MODAL_CANCEL} or the right button while drawing. With the eraser they stop the drag (what was erased stays; undo to get it back). |
| Erase | {key:GP_ERASE} (again goes back to drawing), Ctrl while drawing, or the pen's eraser end. **Point** mode cuts the stroke at the circle; **Stroke** removes the whole stroke. It erases every unlocked and visible layer; with **Active Layer** on (in the header, with the eraser, or in the right button menu), only that one. |
| Box erase | {key:GP_BOX_ERASE}, then drag a rectangle; {key:MODAL_CANCEL} or the right button cancel. In **Point** mode the points inside the box go and the stroke splits (no new point at the border; a closed stroke opens); in **Stroke** mode every stroke with a point inside goes whole. Same layer rule, one undo step. |
| Box, Circle, Line, Polyline, Arc and Curve | On the left toolbar, the shape button (hold or right click it to choose; also in the view's right-click menu). Drag: **Shift** makes a square or a circle and snaps lines, arcs and polylines to 45°; **Alt** draws from the center (Box, Circle, Line and Arc). The Curve takes neither. On release the shape **waits**: drag the handles (the middle one of an Arc, the two middle ones of a Curve); **G** moves, **R** rotates and **S** scales (click, Enter or the same key keeps it; Esc undoes only that adjustment); Up and Down arrows change the subdivisions (also in the header); {key:GP_RADIUS} and {key:GP_STRENGTH} change radius and strength. **Polyline:** each click places a point (drag before releasing to adjust it) and the last segment follows the pointer. **E** (Line, Arc, Curve and Polyline) begins one more piece at the end: click where it ends. **Enter** and the middle button confirm what you see, including the piece that follows the pointer. These also confirm, keeping only what was placed: a click away from the handles (which starts another shape; on a Polyline it places a point), changing the tool or the frame, and navigating, which still navigates (wheel, Numpad view keys, Home, Shift or Ctrl + middle button, the navigation gizmo). **Esc**, **Q** or the right button cancel. A click without dragging does nothing (on a Polyline it is the first point). The stroke comes out as previewed (Box and Circle closed), with one undo step per shape. |
| Fill (bucket) | The **Fill** tool (bucket, on the left toolbar or the right-click menu) makes **one closed stroke** with the active material when you click inside an area surrounded by strokes, on the drawing plane, one undo step. The material needs **Fill**: otherwise the view offers **New fill material**. The outline is made of the strokes whose material shows the **Stroke**, on the layers picked in **Layers** (Visible, Active, Layer Above, Layer Below, All Above, All Below; a hidden layer never counts). It works on what the view shows: the whole area must be visible. **Precision** raises the resolution; **Dilate** (1 px) takes the color under the lines (negative leaves a margin); **Thickness** is the line radius of the new stroke ({key:GP_RADIUS} and the brackets {key:GP_SMALLER} {key:GP_BIGGER} change it too); **Simplify** drops points. The status says why nothing was filled: click on a line, open area, area too small, plane edge on, or a locked or hidden layer. Islands inside the area are covered (no holes). The new stroke goes to the active layer, over the ones already there: to keep the color under the lines, fill on a layer below (the "Fills" one in the 2D project). With Auto Keying on a frame without a key, the new key starts empty unless **Additive Drawing** is on. Esc or the right button, before releasing the click, cancel. |
| Gap Closure | For an outline with openings. When the Fill tool finds the area open, the button **Close gaps at 10 px and fill** shows at the bottom of the view and repeats the same click (20, 40, 80 and 100 px if needed). In **Fill options** (or the right-click menu), **Gap Closure** has the **Size** in view pixels (0 is off; it does not change with the zoom), the mode **Extend** (prolongs each loose end along its direction) or **Radius** (joins each loose end to the nearest end within the size), **Strokes Collision** (an extension stops at the first stroke it meets) and **Visual Aids**: the closing lines show in cyan while the Fill tool is picked; the first click opens the adjustment (wheel or PageUp / PageDown change the size, **S** toggles Extend / Radius, **D** the collision) and the next click fills; Esc, the right button or **Cancel** leave without filling. The closing lines are not added to the drawing. |
| Radius / strength | {key:GP_RADIUS} / {key:GP_STRENGTH}: move the mouse and click. {key:GP_SMALLER} and {key:GP_BIGGER} shrink and grow the radius. |
| Color and material | {key:GP_MATERIAL_MENU}, or the swatch in the header. |
| Layer | {key:GP_LAYER_MENU}, or the box in the header. |
| Keyframe menu | {key:GP_KEY_MENU}: insert blank, duplicate or delete the active keyframe. |
| Insert Blank Keyframe | {key:GP_BLANK_FRAME} |
| Right click menu | Radius, strength, tool, color, layer, keyframes and **Leave Draw Mode** (nothing that deletes or moves the object). |

- The keys are Blender's. As in Blender, **B** is the box eraser and the Draw tool has no key (use the left toolbar or {key:GP_ERASE} again). Erasing with **E** is a Tlender extra.
- **Draw Mode header**: color and material, radius, strength (the mode, with the eraser), active layer, **Drawing Plane** and **Stroke Placement**, **Auto Keying** and the **Brush** menu. The left toolbar has Draw, Erase, Fill, the shapes button and Interpolate. With the Fill tool the header shows the color, Thickness, Layers and **Fill options**. At the bottom of the view: the active layer and the keyframe the next stroke goes to.
- **Color**: the swatch shows the color as the stroke looks. Changing a material's color repaints **every** stroke made with it (the menu says how many). To draw in another color without changing what is done, use **New Color (new material)**; there is also a **fill-only material**.
- **Warnings**: with the drawing plane seen edge-on, a notice offers **Face the Plane** or **Draw on the View Plane**. If a stroke ends up hidden behind a mesh, **Show In Front** turns on the object's **In Front** (also in Properties > Data): the strokes then show over the meshes in the view. With **Active Layer** on, the eraser tells when the strokes there are on another layer. Without Auto Keying, the status says when the stroke or the eraser changed another frame's keyframe.
- On touch (Tlender Mobile), Draw Mode has its own touch bar: **Draw**, **Erase**, **Fill** (tap inside the area: it fills when the finger lifts; two fingers navigate without filling; **Radius -/+** changes the Thickness), **Rectangle**, **Circle**, **Line**, **Polyline**, **Arc** and **Curve** (one finger or the pen drags the shape and its handles, which are bigger for a finger; on a Polyline each tap places a point, and you can drag before lifting to adjust it; while the shape waits, **Confirm**, **Cancel** and **Subdiv -/+** show at the start of the bar, with **Extend** for Line, Arc and Curve: tap it, then where the new piece ends; the bar's Shift and Alt work during the drag; two fingers confirm what was placed and navigate), **Box** (tap it and drag the rectangle with one finger or the pen; tap **Box** again to give up; two or three fingers navigate and the box stays armed), the color, **Radius -/+**, **Strength -/+**, **Layer**, **< Frame** and **Frame >**, **Blank**, **Duplicate**, **Keyframes** and **Leave Mode**; then Esc, Ctrl (erases while held), Undo, Redo and the views. Keys that do nothing in the mode are not shown.
- The pen's pressure changes the radius and the strength (Brush menu). Two or three fingers navigate the view and the stroke just begun is dropped. One undo step per stroke.
- **Stroke** (Brush menu, as in Blender): drawing uses every sample of the pen, the finger and the mouse, not only one per screen frame. **Stabilize Stroke** (off; Radius 40 px, Factor 0.9) makes the stroke trail the pointer; **Active Smoothing** (0.35) smooths the tip while you draw; **Post Processing** (on), on release, applies **Smooth** (0) over its **Iterations**, and **Simplify** (0.4 px) removes the points that change neither the shape nor the pressure. The stabilizer has no shortcut.
- **Drawing Plane**: View, Front X-Z (the default), Side, Top or Cursor, through the object's origin or the 3D Cursor.
- **Frames**: with no keyframe up to the current frame, the first stroke makes one. With Auto Keying on, drawing on another frame makes a new keyframe (blank, or a copy with **Additive Drawing**); without it the stroke goes into the shown one. Each keyframe holds until the next. While nothing plays, onion skins show the keyframe before (green) and after (purple).
- **Render**: the strokes are composited over the image of every engine (F12, Ctrl+F12 and --render), without onion skins; with a transparent film the alpha follows. Panoramic cameras do not show the strokes.
- **Timeline and Dope Sheet**: Grease Pencil keyframes show along with the others (the Dope Sheet has a row per object and one per layer, the top one first; the padlock locks and the eye hides the layer). Click selects (Shift adds), drag or {key:AE_GRAB} moves, {key:AE_DELETE} deletes; the right button has **Keyframe Type**, **Insert Blank Keyframe** and **Duplicate Active Keyframe**. In Draw Mode, {key:GP_KEY_MENU} and {key:GP_BLANK_FRAME} over the timeline act on the drawing. A key dropped on another replaces it; a locked layer's keys don't change. The Up and Down arrows jump through them too. The Action Editor, the Graph Editor and channel sets don't show them; scaling keys doesn't apply to them yet.
- **Duplicating, copying and pasting keyframes** (Timeline and Dope Sheet): {key:AE_DUPLICATE} duplicates the selected keys and the copies follow the mouse (click or Enter confirms; Esc or the right button cancels). {key:AE_COPY} copies and {key:AE_PASTE} pastes with the first copied key on the current frame, keeping the spacing; a key already on a target frame is replaced. **Copy** and **Paste** are in the right button menu too. Keys copied from **one** layer go to the **active layer** of the active object; from **two or more**, each goes to the layer with the same name in the object it came from (or in the active one when that object isn't shown), and what has no destination is left out, with a message. Locked layers can be copied from but never receive copies. Pasted keys come unselected. Copying only curve keys (no Grease Pencil key) forgets the Grease Pencil keys copied before. A copy shares the drawing with the original until one of the two is edited, and is forgotten when another file is created or opened.
- **Edit Mode (selecting whole strokes)**: {key:TOGGLE_EDIT} enters and leaves it (from Draw Mode it goes back to Draw Mode); there is also the **Edit Mode** button at the bottom of the view, the right button and the mode selector. {key:MODE_POSE_TOGGLE} goes to Draw Mode. **Click** a stroke to select it alone; **Shift** + click adds or removes; a click on nothing deselects all. **Drag** makes a box (also {key:SELECT_BOX}): a stroke with any point inside is selected whole; **Shift** adds and **Ctrl** removes. {key:SELECT_ALL} selects all, {key:DESELECT_ALL} deselects and {key:SELECT_INVERT} inverts. It works on the current frame's strokes of the visible, unlocked layers. The selected ones get an orange line (a fill with no stroke, its outline), and the bottom of the view says how many there are. Each change of the selection is one undo step. On touch: tap a stroke, drag one finger for the box, navigate with two fingers; on the bar, **Shift** adds, **A** selects all, there are **Deselect all**, **Invert** and **Draw**, and **Tab** leaves. **Move, rotate and scale**: {key:GRAB}, {key:ROTATE} and {key:SCALE} transform the selected strokes about their median point (a free Move goes in the view's plane: in the front view, the Front drawing plane). As with objects: X, Y and Z lock to an axis (again: the other set of axes; once more: free), Shift + axis locks to the plane, a value can be typed, Ctrl moves in steps and snapping works with Move, taking the median point to the target. A click or Enter confirms (one undo step); Esc or the right button puts everything back exactly as it was. The strokes' thickness does not change, and another keyframe sharing the same drawing stays as it was. All three are in the right-button menu too. On touch: select, tap **G**, **R** or **S** on the bar, drag one finger (it moves like a touchpad) and lift it to confirm; **Esc** on the bar cancels. Duplicating and deleting strokes is not available yet; neither is selecting points and segments.
- **Delete, duplicate and material (Edit Mode)**: {key:GPE_DELETE_MENU} opens the **Delete** menu with **Delete Strokes** (the selected ones) and **Delete Active Frame** (the drawing keyframe the active layer shows, with all its strokes). {key:GPE_DUPLICATE} **duplicates** the selected strokes and the copies follow the mouse, as with {key:GRAB}: click or Enter confirms; Esc or the right button leave the copies where the originals are. The copies end up selected, on top of the originals. To **change the material** of the selected strokes: in **Properties > Material**, pick the slot and click **Assign** (**Select** and **Deselect** select or deselect the strokes of that material); or right button > **Assign Material**. Duplicate, Delete and Assign Material are also in the right-button menu. Each action is one undo step, and locked or hidden layers are left out. On a phone, the touch bar has **Duplicate** (drag a finger to move the copies and lift it to confirm), **Material** (pick the material and tap Assign) and **X** (the Delete menu).
- **Interpolate (in-between)**: on a frame **between two keyframes** of the layer, {key:GP_INTERPOLATE} in Draw Mode shows the in-between drawing right away in a **Breakdown** keyframe. Move the mouse sideways (half the view's width = 100%) or use the wheel (1% a notch) to change the **Shift**; the text under the view shows the Shift and the position between the two keyframes. Click, **Enter** or **Confirm** apply it (one undo step, "Interpolate"); **Esc**, the right button or **Cancel** put everything back. The **Interpolate** tool (left toolbar or right button) does the same by dragging, and releasing confirms; from a menu the in-between waits and only a drag changes the Shift. In **Edit Mode**, {key:GPE_INTERPOLATE} takes only the strokes **selected in both keyframes** (go to each one and select). Strokes are paired **by order** (1st with 1st); the stroke with fewer points is resampled; position, radius, opacity, softness and fill opacity are interpolated; material and cyclic come from the previous keyframe. Extra strokes of the **previous** keyframe are copied unchanged and extra ones of the **next** are left out (the status says how many). Running it again on a Breakdown makes it again; any other keyframe on the frame is not replaced. **Interpolate Options** (header with the tool, or right button): **Active Layer** or **All Layers** (locked and hidden ones are left out), **Flip** (automatic avoids crossed strokes), **Exclude Breakdowns**, **Smooth** and **Iterations**. When there is no keyframe before and after, or only another layer has them, the status says what to do. On a phone, tap **Interpolate** on the bar, drag a finger sideways and tap **Confirm** or **Cancel**.
- **Interpolate Sequence (many frames at once)**: {key:GP_INTERP_SEQ} in Draw Mode, or {key:GPE_INTERP_SEQ} in Edit Mode (only the strokes selected in both keyframes), makes **Breakdown** keyframes between the two neighboring keyframes at once, at a **linear** pace, with no Shift to adjust. The **previous** keyframe is the one shown on the current frame (standing on it also works; the frames before it do not change) and the **next** one is the first after it. **Sequence step** (in **Interpolate Options**) puts a keyframe every so many frames, counted from the previous one (1 = every frame). The other options (layers, flip, exclude Breakdowns, smooth) work as in the single in-between, and each keyframe comes out as it would be there. With **Exclude Breakdowns**, ignored Breakdowns that fall on a frame of the step are replaced and the others stay. All of it is one undo step, "Interpolate Sequence". When the two keyframes are on neighboring frames (as right after a sequence) or the Step is longer than the span, nothing changes and the status says so. It is also on the right button, on the Edit Mode left toolbar, on the header with the **Interpolate** tool and, on a phone, on the **Sequence** button of the touch bar (a waiting in-between is discarded first).
- **Properties > Data**: **In Front**; the **Layers** list (add, remove, move up and down; onion skin, padlock and eye icons), the active layer's name, opacity and, under **Layer Adjustments**, **Tint Color** and **Tint Factor** (a color mixed over the strokes; not the pencil's color, and with factor 0 it changes nothing); and **Onion Skin** (Frames, Keyframes or Selected mode, how many before and after, opacity, fade, colors and filter by keyframe type). The view's overlays menu turns the onion skin on and off in that view.
- **Properties > Material**: **Stroke** and **Fill**, each with show and color (with alpha), the notice of how many strokes the material paints and **New Material for the Next Strokes**.
- Not there yet: in Edit Mode, copying and pasting strokes, and point editing; stroke sculpting, modifiers, and import or export (the exporters skip the object).
@see add-objects viewport-overlays

## Hair and scattering objects {#hair}
@tags hair fur strands guides children curves interpolate clump frizz curl noise braid trim scatter instances rocks trees density poisson dynamics physics
A hair object grows on a mesh (the surface): {key:ADD_MENU} > Hair with the mesh active: Empty Hair, Fur, Long Hair and Scatter Objects (the objects selected along with the surface are the ones scattered). The hair is a child of the surface and follows its deformation (armature, shape keys).
- **Guides**: a few editable curves attached to triangles of the surface (groomed in Sculpt Mode). **Generated strands**: millions of children spread on the surface, each one interpolating the 4 closest guides (like Blender's Interpolate Hair Curves), made on the GPU at each change and drawn as lines; the render uses the same strands, as ribbons facing the camera.
| Panel (Properties > Data) | Settings |
|---|---|
| Surface | The mesh, Reattach Guides (after editing the mesh) and Generate: Strands or Objects (scatter). |
| Distribution | Count or Density (per m²), minimum distance (Poisson disk), seed, mask by a vertex group or by the red of an image at the UVs, invert. |
| Strands | Generate Children (off: the guides are the hair), root and tip radius, viewport and render segments, Viewport Display (the share drawn), level of detail, show guides and color. |
| Guides | Grow Guides along the normals and Delete Guides. |
| Hair Modifiers | The stack, in order: Length, Clump, Frizz, Curl, Noise, Braid and Trim, each one on in the viewport and in the render. |
| Scattered Objects | The objects (one picked per point), scale and random scale, random tilt, align to normal and random spin. |
| Dynamics | Solver Realistic strands (GPU), the default, Strands (inertia) or Spring; stiffness, bending, inertia, hair-hair friction, volume, collision with the surface and the scene, cache and bake (topic Hair dynamics). |
- Speed: the children's table (roots, guides and weights, 64 bytes per strand) is made once per change; each frame only the GPU makes the points again (1 million strands of 9 points in a few milliseconds), reading the surface already deformed by the GPU skinning. Still, nothing is made again. Use Viewport Display and the level of detail in scenes with tens of millions.
- Hair Material (Strands panel): Own (the material of the hair's slot; no material: the hair's color), From the Surface (each strand uses the material of the face it grows from) or Surface Color (the hair's material with the surface's color at the root). Topic Hair Materials.
- .tlend saves the hair (guides, settings, modifiers, scattered objects and dynamics); the dynamics uses the particles' physics (fields and collision) and has a solver interface for the advanced physics to come.
> The render ribbons are triangles (2 per segment): 1 million strands of 6 segments take about 1.3 GB.
@see hair-sculpt hair-dynamics hair-shading curves skinning force-fields collision

## Grooming hair (Sculpt Mode) {#hair-sculpt}
@tags sculpt grooming comb delete add density snake hook grow shrink pinch puff smooth slide symmetry brush
{key:TOGGLE_EDIT} (or the mode selector) on a hair object enters its Sculpt Mode: the guides show over the strands and the header's brushes work where the hair is seen, on the posed surface.
| Brush | What it does |
|---|---|
| Comb | Drags the points with the mouse, keeping the length. |
| Delete | Removes the guides under the brush. |
| Add | New guides on the surface under the mouse, with the length and shape of their neighbors (Interpolate) or straight. |
| Density | Adds guides without going under the minimum distance; with Ctrl it removes the ones too close. |
| Snake Hook | Pulls the tip and the rest follows. |
| Grow/Shrink | Lengthens (Ctrl: shortens) the guides. |
| Pinch | Gathers the guides at the brush's center (Ctrl: spreads). |
| Puff | Raises the guides along the normal (Ctrl: flattens). |
| Smooth | Removes kinks. |
| Slide | Moves the roots along the surface. |
- {key:BRUSH_RADIUS} / {key:BRUSH_STRENGTH}: radius and strength with the mouse; the X Symmetry button repeats the brush on the other side (the mirrored circle shows faint).
- Each stroke is one undo step; while a stroke adds or deletes guides, the generated strands wait for its end.
- Header menus: Select (All, None, Invert, Random) picks the guides the brushes move; Curves has Snap to Nearest Surface (attaches the roots again after the mesh changed), the list of brushes and Delete Guides.
@see hair weight-paint

## Hair dynamics {#hair-dynamics}
@tags dynamics physics hair simulation gpu real time bake cache collision volume friction wind inertia stiffness realistic strands tressfx
Turn on the Dynamics panel (Properties > hair Data) and press play: the guides are simulated every frame and the generated strands follow the simulated guides.
| Solver | What it is |
|---|---|
| Realistic strands (GPU) | The default. On the GPU (with the reference on the CPU, the same code): strands of points with their rest shape (strong at the root), bending and twist kept in the frame carried from the root (curls keep their shape), fixed length, hair-hair friction and volume preservation on a grid (strands do not pile up), collision with the own surface through a distance field of the deformed mesh every frame and with the objects with Collision, the scene's force fields and air drag. Stable with large steps. |
| Strands (inertia) | The previous one, on the CPU: inertia, bending, collision with the surface and the scene. |
| Spring (simple) | Older files: no inertia. |
- Settings: Stiffness (back to the rest shape), Tip Stiffness (the tip's relative to the root's), Bending, Inertia (1: the hair lags and swings when the head turns; 0: rides along rigidly), Damping, Gravity, Iterations, Substeps, Max Stretch, Hair-Hair Friction, Volume, Air Drag, Collide with Surface (distance and friction) and Simulate on the GPU.
- Real time: every played frame is kept in the cache (the timeline's bar); going back to a kept frame does not simulate again, and a jump forward simulates the frames between. When the next frame is not cached, playback shows every frame (as Blender does) instead of skipping.
- **Bake**: simulates the scene's range from the first frame and keeps every frame (in memory, or on disk with Bake to Disk: one file per frame in `<file>_hair/<object>/`); then the hair plays the bake and its settings are locked until Free Bake. Bake is also in Physics > Scene simulations (Bake All).
- The panel shows where the last frame ran (GPU or CPU) and how long it took.
@see hair hair-sculpt force-fields collision

## Hair materials and presets {#hair-shading}
@tags hair fur material shader principled hair chiang huang melanin toon anime stylized hair info particle info water drop rain spark preset surface color
Rendered strands are ribbons with the coordinate along and across the strand; the Shader Editor's hair nodes ({key:ADD_MENU} > Shader / Input) use it the way Cycles uses curves.
| Node | What it does |
|---|---|
| Principled Hair BSDF | Cycles': the Chiang model (round fiber, R/TT/TRT with longitudinal and azimuthal roughness, coat, IOR, cuticle offset) or Huang (elliptical fiber with the aspect ratio, a weight per lobe, near or far field). Parametrization: Direct Coloring, Melanin Concentration (with the redness and the tint) or Absorption Coefficient; Random Color and Random Roughness per strand. Matches Cycles 5.1 within ~2% (Chiang) and ~1% (Huang). |
| Hair BSDF | Cycles' old Hair BSDF (Kajiya-Kay): Reflection or Transmission, with roughness U/V and offset. |
| Hair Toon BSDF | Stylized (Tlender only): root-to-tip color, bands with softness, a shifted ring highlight (anime's "angel ring") and a second one, and a rim. |
| Hair Info | Is Strand, Intercept (0 at the root, 1 at the tip), Length, Thickness, Tangent Normal, Random, Root UV and Surface Color (the color of the surface's material at the root). |
| Particle Info | Index, Random, Age, Lifetime, Location, Size, Velocity and Angular Velocity of Sphere particles (in the render and the rendered viewport). |
- **Hair Material**: Own, From the Surface or Surface Color (the hair's Strands panel). In the viewport each strand shows its material's color (Shading > Color Material).
- **Presets** (Properties > Material > Preset... or the menu next to the slots, and the Shader Editor's Preset... button): Realistic Water, Stylized Water, Raindrop, Spark and the hair looks (brown, blond, red, animal fur, anime, painted). The Rain and Sparks particle presets already use the raindrop and the spark.
- .blend: Principled Hair, Hair BSDF, Hair Info and Particle Info are imported and exported (4.0 to 5.3); the Hair Toon BSDF is Tlender's own.
@see hair hair-sculpt particles shader-editor

## Animated fur and Blender hair {#hair-fur}
@tags fur hair character animated armature skinning real time rendered viewport performance millions strands import blender curves particles emitter legacy
A character with fur (hair on a mesh deformed by an armature) plays in every view without taking the strands through the CPU:
- **Solid / Material Preview**: the strands are made on the GPU from the surface's GPU skinning; standing still, only the draw.
- **Real-Time**: the hair is a dynamic object of the engine, with its own acceleration level. Every frame the body, the guides or the camera change, the GPU makes the strands and the ribbons facing the camera and refits the level: nothing is converted again (before, every frame converted the whole scene). Up to 2 M ribbon triangles per hair: with more strands, the first ones (an even sample), wider. With the hair's LOD on, far from the camera (over 3 m) only a share of the strands stays, wider. The ribbons cast and receive shadows through the rays.
- **Rendered (Ray Tracing, Render X)**: the viewport uses up to 4 M ribbon triangles per hair (1 M while playing, when every frame builds the scene again); F12 uses every strand.
- **Dynamics** (the realistic strands solver on the GPU) works in playback together with the armature.
### Importing from Blender
File > Import > Blender (.blend):
- **Curves objects** (the new hair of Blender 3.3+): the guide curves, attached to the surface (the Surface object of the Curves), with the root and tip radius. The hair node groups of Blender become the hair's settings: Interpolate Hair Curves (children, density, viewport amount, seed), Generate Hair Curves (grown guides, approximated), Clump, Frizz, Curl, Noise, Trim and Braid Hair Curves (hair modifiers) and Set Hair Curve Profile (radius). Surface Deform and Attach Hair Curves to Surface are not needed: the hair follows its surface by itself. Other groups show in the report.
- **Particle systems** (the legacy ones): Hair becomes a hair object on the emitter mesh with each parent strand as a guide (where Blender has it), the children (Interpolated; Simple is approximated), clump, kink (Curl, Braid; the others approximated), roughness, radius, display and render steps and the slot's material. Emitter becomes a particle system with its settings (count, start, end, lifetime, velocities, physics, size, mass, drag, render as object).
- Appending a scene (import or paste) brings its particle systems along.
@see hair hair-dynamics realtime import-export particles

## Hard surface modeling {#hard-surface}
@tags hard surface bevel inset loop cut knife bisect bridge fill grid fill dissolve rip split separate extrude spin poke triangulate subdivide crease bevel weight looptools edge flow snapping adjust last operation f9
The Hard Surface workspace (at the top, next to AnimGraph) opens a big 3D viewport in Edit Mode. The usual toolbar has Blender's tools with gizmos (Extrude, Inset, Bevel, Loop Cut, Knife, Spin, Slide, Shrink...; topic Edit Mode tools, in every workspace) and beside it is the extra column, also in Edit Mode of every workspace: Bridge, Grid Fill, Poke, Subdivide, Limited Dissolve, Crease, Bevel Weight, LoopTools and Edge Flow. The same tools are in Mesh > Hard surface, the Edge menu ({key:EDGE_MENU}) and the context menu.
- In Edit Mode the toolbar also has Merge ({key:MERGE_MENU}), the interactive Merge by Distance, Target Weld and Auto Merge. In Object Mode it shows the non-destructive booleans (difference {key:BOOL_DIFFERENCE}, union, intersect), the drawn cut ({key:BOXCUT}), the most used modifiers (Mirror, Bevel, Solidify, Array, Subdivision Surface, Weighted Normal), Join ({key:JOIN}), Merge Meshes and Add Bézier Curve.
- **Adjust Last Operation** ({key:MESH_REDO_PANEL}): the panel at the bottom left of the view shows the last operation's settings (segments, width, profile, cuts...); changing a value redoes it right away. It lasts until the next change to the scene.
- The operations work on the selection's region only: on a mesh of millions of triangles they cost what the region costs (plus one rebuild of the mesh), and the panel keeps only that region.
| Tool | Shortcut | While it runs |
|---|---|---|
| Bevel edges / vertices | {key:MESH_BEVEL} / {key:MESH_BEVEL_VERTS} | Mouse: width. Wheel: segments. P: profile. M: width type. C: clamp overlap. H: harden normals. V: vertices. Shift: slow, Ctrl: steps. |
| Inset | {key:MESH_INSET} | Mouse: thickness (Ctrl: depth). I: individual. B: boundary. O: outset. E: even offset. |
| Loop Cut and Slide | {key:MESH_LOOPCUT} | Hover: the cut shows in yellow. Wheel: number of cuts. Click cuts and the mouse slides the loop (E even, F flip); right click leaves it centered. |
| Knife | {key:MESH_KNIFE} | Clicks add points, snapping to vertices (green) and edges (red; Ctrl: the midpoint, cyan). Z: cut through. C: 45° angles. Clicking the first point closes the cut (a loop inside a face makes a face). Enter cuts. |
| Edge / Vertex Slide | {key:GRAB} twice | Edges: slide over the neighbor faces. One vertex: slides along the edge nearest the mouse. |
| Shrink/Fatten | {key:MESH_SHRINK_FATTEN} | Along the normals with an even thickness (Alt: uneven). |
| Crease / Bevel Weight | {key:MESH_CREASE} | The per-edge value (0 to 1) Subdivision and the Bevel modifier use. |
| Fill | {key:MESH_FILL} | A face over the selected loop (or an edge between two vertices). |
| Connect Vertex Path | {key:MESH_CONNECT} | Cuts the faces between the selected vertices. |
| Rip | {key:MESH_RIP} | Tears the faces on the mouse's side away and moves them. |
| Split / Separate | {key:MESH_SPLIT} / {key:MESH_SEPARATE} | Split: the faces get their own vertices. Separate: selection, by material or by loose parts. |
| Vertex, Face, Extrude menus | {key:MESH_VERTEX_MENU}, {key:MESH_FACE_MENU}, {key:MESH_EXTRUDE_MENU} | Extrude along normals and individual faces, Poke, Triangulate, Grid Fill... |
- Also: Bridge Edge Loops (two loops, or two opposite faces: they become a tunnel), Grid Fill, Dissolve vertices/edges/faces/limited ({key:MESH_DISSOLVE} by select mode), Triangulate ({key:MESH_TRIANGULATE}), Tris to Quads ({key:MESH_TRIS_TO_QUADS}), Subdivide, Spin (at the 3D cursor, view axis), Poke, Duplicate ({key:EDIT_DUPLICATE}), Bisect. Mesh > Normals ({key:MESH_NORMALS_MENU}): Flip (the selected faces turn to the other side), Recalculate Outside ({key:MESH_NORMALS}) and Inside ({key:MESH_NORMALS_INSIDE}): each connected part of the selection gets its faces wound alike, facing out of or into its volume.
- LoopTools and Set Edge Flow (the hard surface modelers' favorite add-ons): Circle, Relax, Space, Flatten and Edge Flow; Connect Ring (3ds Max / Maya's Swift Loop) cuts a loop through the selected edges of a ring.
- Selection: {key:MESH_SELECT_SIMILAR} (similar by normal, area, material, length, crease...), {key:MESH_SELECT_MORE} / {key:MESH_SELECT_LESS}, {key:SELECT_LINKED} and {key:SELECT_LINKED_PICK} (stopping at seams), sharp edges, linked flat faces, checker deselect.
- **Snapping** ({key:SNAP_TOGGLE}, the magnet at the top of the view): when moving (G), the selection snaps to the vertex, edge, edge center, face or perpendicular under the mouse (Increment: Ctrl's steps); the point that snaps can be the closest, the center, the median or the active; Align Rotation to Target turns objects by the face normal. Ctrl during a transform inverts snapping. The settings are saved in the file.
> Shortcuts as in Blender; Alt+S in Edit Mode is Shrink/Fatten (Clear Scale stays in Object and Pose Mode).
@keymap MESH
@see weighted-normal edit-mode smooth-shading

## Modifiers {#modifiers}
@tags modifiers stack mirror bevel solidify array subdivision weld triangulate screw displace apply non destructive
Every object has a modifier stack, as in Blender: the stored mesh does not change, and each modifier works on the result of the one above it, from top to bottom. The stack is in Properties > Modifiers.
| Modifier | What it does |
|---|---|
| Mirror | Mirrors in X/Y/Z (around the object or another object), with bisect, merge at the seam, clipping and swapped .L/.R groups. |
| Bevel | Bevels edges (all, by angle or by bevel weight), with segments, profile, clamp overlap and Harden Normals. |
| Boolean | Difference, union or intersection with another object; Exact and Fast solvers. Smart Bevel (like Maya's and 3ds Max 2027's): a Bevel Width above 0 bevels, right after the cut, the edges where the cut meets the object, with Segments, Profile and Harden Normals; first the very short edges of the seam (under half the width) are joined, so the bevel makes no faces without area. |
| Solidify | Adds thickness, with rim, rim only, offset and high quality normals. |
| Array | Copies by relative, constant or object offset; count or length; merge and caps. |
| Subdivision Surface | Catmull-Clark like the OpenSubdiv in Blender (viewport and render levels, creases, limit surface) or Simple. |
| Weld | Merges close vertices (all or connected only). |
| Triangulate | Quads and n-gons into triangles (the Blender methods, minimum vertices). |
| Screw | Spins the profile around an axis, with screw offset, iterations and merge. |
| Displace | Moves along the normal or X/Y/Z, with strength, midlevel and vertex group. |
| Mask | Shows only the vertices of a group (or of the groups of an armature's selected bones), with threshold and invert. |
| Surface Deform | The mesh follows another object's surface (clothes on a body): Bind keeps each vertex's place on the target's nearest faces at rest; Falloff, Strength and vertex group. |
| Mesh Deform | A closed cage deforms the mesh inside it: Bind keeps each vertex's weights on the cage's vertices (mean value coordinates). |
| Decimate | Reduces the faces while keeping the shape. Collapse: Ratio (0.5 leaves half of the triangles; Triangulate leaves only triangles); Un-Subdivide: every two Iterations undo one level; Planar: joins faces and edges under the Angle Limit. The panel shows the face count. |
| Remesh | Rebuilds the mesh in quads over its volume. Voxel (Voxel Size), Blocks and Smooth (Octree Depth and Scale; Remove Disconnected with Threshold); Smooth Shading. UVs and groups do not go through: it is a new surface. |
| Shrinkwrap | Brings the vertices onto the Target: Nearest Surface Point, Project (along the normal or the checked axes, Positive/Negative, Limit, Cull Faces) or Nearest Vertex. Offset with the Snap Mode (On Surface, Inside, Outside, Outside Surface, Above Surface) and vertex group. |
| Lattice | Deforms the mesh by the cage of a Lattice object ({key:ADD_MENU} > Lattice, or "Create a lattice around the object" in the panel). The cage's points are moved in the Lattice object's Edit Mode; Resolution U/V/W and Interpolation (Linear, Cardinal, B-Spline) are in the panel, with Strength and vertex group. |
| Nonlinear | Six deformations along an axis in one modifier (Mode): Bend (Curvature is the angle between the two bounds; the axis becomes an arc of the same length), Twist (Start and End Angle), Flare (Start and End Flare of the cross-section, plus Curve for a bulge or a waist), Squash and Stretch (a positive Factor stretches and thins, a negative one squashes and fattens keeping the middle's volume; Expansion and Max Expand Position), Sine and Wave (Amplitude, Wavelength, Phase, Dropoff; Wave is circular and uses Min and Max Radius). Low and High Bound say where it acts along the axis; outside them the mesh follows rigidly. Handle: an object (an Empty, for instance) whose axes and origin the deformer uses; moving, rotating or scaling the handle changes the deformation. Envelope and a vertex group dose the effect. With the default settings nothing moves. |
| Cluster | The vertices of a group follow a handle (another object) by each one's weight: move, rotate or scale the handle and they go along. "Create Handle" puts an Empty in the middle of the group's vertices, already bound; picking an object in the Handle field binds it as it is. "Bind Again As It Is" makes the handle's current place the rest (the mesh goes back to its input shape). Envelope doses the effect. |
| Soft Mod | The handle pulls the mesh around the Falloff Center, the strength falling off up to the Falloff Radius by the Falloff Curve (Smooth, Linear, Sphere, Root, Sharp, Constant), with no vertex group needed: good for silhouette tweaks. The center starts at the handle's origin. Envelope and a vertex group dose the effect. |
| Delta Mush | Smooths what the modifiers above did (an Armature with rough weights, for instance) and puts the detail of the mesh at rest back on top: bends and twists come out clean without the mesh losing its shape. Smoothing Iterations and Smoothing Step say how much it smooths; Detail Put Back 1 brings all the detail (0 leaves the mesh just smoothed); Pin Border Vertices holds the open borders. Put it after the Armature; it needs the same vertices as the object's mesh (nothing that makes vertices before it). A mesh that was not deformed, or only moved rigidly, comes out as it went in. |
| Wire | A curve pulls the mesh near it (eyebrows, lips, cloth folds). Curve: the curve object you edit or animate; Base Curve: another curve with the same splines and points that keeps the shape at rest ("Create Base Curve" copies the curve and hides the copy). Every vertex closer than the Dropoff Distance to the base curve follows the nearest point of the curve: it moves with it, turns with the curve's direction (Rotation) and can move away or closer (Scale); the strength falls off by the Falloff Curve. Envelope and a vertex group dose the effect. |
| Proximity Wrap | The mesh follows the surface of another mesh (the Driver Mesh) by nearness, with no weights to paint and no binding data: clothes and accessories over the body. Picking the driver binds it as it is; "Bind Again As It Is" makes the rest again. Mode: Keep the Offset (each vertex keeps its distance and side of the surface), Snap (it goes onto the surface) and Rigid per Piece (each connected part of the mesh moves whole, undeformed: buttons, plates). Dropoff Distance limits the reach (0: the whole mesh follows); Smoothing Iterations smooth the motion. The driver must keep the vertices of its own mesh (Armature, shape keys and deformers are fine; a Subdivision on it is not). |
| Tension | Writes, as vertex attributes, how much the mesh squashes or stretches against its rest (the idea of Maya's dgaTension): "tension" (squashed positive, stretched negative), "tension_squash" and "tension_stretch" (0 to 1), for wrinkles and wear with the Attribute node in the material. Strength, Smooth and vertex group. Use it after the deformers (Armature, Nonlinear...): the mesh must reach it with the object's vertices. It is under Edit. |
- Add Modifier opens the grouped menu of Blender. Each panel has the Edit Mode, Viewport and Render buttons, the menu (Apply, Duplicate, Copy to Selected, Move to First/Last) and the X. Armature, Mesh Sequence Cache and Weighted Normal are in the stack too.
- With the mouse over a panel: {key:MOD_APPLY} applies, {key:PROPS_CON_DUPLICATE} duplicates, {key:MOD_DELETE} removes, {key:MOD_COPY} copies and {key:MOD_PASTE} pastes (also on another object).
- Off in the render: F12 uses the Subdivision render levels and skips what is disabled there.
- Creases and bevel weights are on the edges: {key:EDGE_MENU} > Crease / Bevel Weight in Edit Mode.
- Fast on big meshes: each stage of the stack keeps its result; changing the 3rd modifier does not redo the 1st and 2nd, and moving the object (or the camera) evaluates nothing. Only what reads a moved object (Boolean, Mirror and Array by object) is redone.
- Exporting FBX, glTF, USD, Alembic, OBJ, PLY and STL: "Apply Modifiers" (on, as in Blender) writes the evaluated mesh. The .blend keeps the whole stack, and importing a Blender .blend brings the same modifiers with their settings.
> Duplicating an object takes its stack along; a Boolean cutter duplicated with its target keeps cutting the copy.
- Drag the dotted grip on the right of the header to change the order of the modifier in the stack.
- On Cage (the header's first button, on the modifiers that keep their input's vertices: Subdivision, Mirror, Array, Solidify, Displace, Triangulate, Armature, Shrinkwrap, Lattice, Nonlinear, Cluster, Soft Mod, Delta Mush, Wire, Proximity Wrap): in Edit Mode the vertices, edges and faces show and are selected on the modifier's result, as in Blender. It turns Edit Mode on too; a modifier before it that doesn't keep the vertices (Bevel, Boolean) turns the cage off.
- Number fields have Blender's < > arrows at their ends (with the mouse over them): a click adds or takes one step (integers by 1).
- Only on Selection (like the sub-object selection that goes up the stack in 3ds Max): the stack's deformers (Displace, Shrinkwrap, Lattice, Surface/Mesh Deform and the studio ones) and the Bevel can act only on a vertex group, picked at the end of the panel; each vertex moves by its weight in the group (the Bevel bevels only the edges with both ends in the group) and <-> inverts it. "Use the Edit Mode Selection" writes the selected vertices into the modifier's group (made with the modifier's name and " Sel"). The Armature and the Subdivision don't have this option.
- Instanced modifier (3ds Max): in the panel's menu, "Copy as Instance to Selected" puts the same modifier on the other selected meshes with shared settings: changing one changes all (the name, the Edit Mode/Viewport/Render buttons and the selection stay each object's). "Make Unique" takes one out of the instance. Duplicate, Copy and Copy to Selected make independent copies; simulations (Cloth, Soft Body, Rope...) and the modifiers bound per object (Cluster, Soft Mod, Proximity Wrap) can't be instanced. The selection and the instances are saved in the .tlend.
@see booleans weighted-normal smooth-shading

## Booleans and drawn cuts {#booleans}
@tags boolean bool tool boxcutter drawn cut difference union intersect slice inset cutter hard surface
Object > Boolean brings Bool Tool and a drawn cut like the one in BoxCutter. The active object is the target and the other selected ones are the cutters.
| Command | Shortcut | What it does |
|---|---|---|
| Difference / Union / Intersect / Slice (brush) | {key:BOOL_DIFFERENCE}, {key:BOOL_UNION}, {key:BOOL_INTERSECT}, {key:BOOL_SLICE} | Adds a Boolean modifier to the target; the cutters show as wire and are hidden in the render, still editable. |
| Difference / Union / Intersect / Slice (auto) | {key:BOOL_AUTO_DIFFERENCE}, {key:BOOL_AUTO_UNION}, {key:BOOL_AUTO_INTERSECT}, {key:BOOL_AUTO_SLICE} | Cuts and applies at once; the cutters are deleted. |
| Drawn cut | {key:BOXCUT} | Draws the cut on the surface. |
- Drawn cut: click the surface (the plane of the cut), drag the rectangle or circle (polygon: one click per point and Enter), then move the mouse for the depth and click. Tab changes the mode (Difference, Union, Slice, Inset), 1/2/3 the shape, Ctrl snaps, right click cancels.
- The cutter becomes a child object of the target: move, rotate or edit it and the cut follows. While setting the depth the cut uses the Fast solver, and Exact on release.
- Slice duplicates the target with an Intersect (the slice is its own object); Inset gives the cutter thickness (Solidify).
- The Exact solver uses exact arithmetic for the intersections and only sends the faces near the cutter through the cut: on a 1 million triangle mesh with a small cutter, ~0.1 s.
@see modifiers

## Parenting {#parenting}
@tags parent child ctrl p alt p hierarchy
Select the children and last the parent (the active one) and press {key:PARENT_SET}:
- Object: the child follows the parent, keeping its current position.
- Object (Keep Transform) and Object (Without Inverse).
- Bone: the child follows the armature's active bone.
- Armature Deform: with empty groups, envelope weights or automatic weights (see Skinning).
{key:PARENT_CLEAR} clears the parent (or keeps the transform, or only clears the inverse). You can also parent by dragging in the Outliner. Cycles are refused.
@see skinning outliner

## Lights {#lights}
@tags light point sun spot area power watts shadow
Lights follow Cycles' conventions, so the same scene has the same brightness:
- Point and Spot: power in W; the radius softens shadows. The spot has a cone angle and blend.
- Sun: strength in W/m²; only the direction matters, and the angle softens shadows.
- Area: square, rectangle, disk or ellipse, emitting from the front only (local -Z).
Meshes with an emissive material light the scene too. Lights are not visible to camera rays, as in Blender.
@see render-engines shader-editor

## Merging vertices and meshes {#merge}
@tags merge weld target remove doubles distance center cursor collapse first last auto merge join ctrl j seam borders
In Edit Mode, {key:MERGE_MENU} opens the Merge menu (also Mesh > Merge and the context menu):
| Item | What it does |
|---|---|
| At Center | The selected vertices become one, at their mean. |
| At Cursor | One, at the 3D cursor. |
| Collapse | Each island of selected edges becomes one vertex at its center. |
| At First / At Last | One, where the first (or last) clicked vertex is. It needs vertices selected by clicking (the selection history). |
| By Distance | Merges the selected vertices closer than the distance (Blender's Merge by Distance: the same survivors, at the center of each group). |
| By Distance (interactive) | The same as a tool ({key:MERGE_DISTANCE}): moving the mouse right grows the distance (Shift: fine; wheel: scale; Ctrl: 1-2-5), each vertex that will merge shows linked to its target and the header shows "N vertices → M". U toggles Unselected, C toggles Centered; click or Enter confirms, Esc cancels. |
| Target Weld | Drag a vertex onto another (in edge mode, an edge onto another) and release: it merges into the target, which stays where it is ({key:TARGET_WELD}). It stays on until Esc or a right click; navigation works meanwhile. |
Faces left with fewer than 3 corners, or that become a copy of another, go away, as in Blender; edges without faces stay as loose edges. After each operation the panel at the bottom left of the view (Adjust Last Operation) changes the type and the options and runs it again:
- UVs: Keep (each corner its own, Blender's default), Average (Blender's UVs option) or Correct (each corner reads its own face's UV map at the new place: the seams stay).
- Mix Weights (the vertex groups take the mean; Blender keeps the survivor's), Sharp Edges (a seam between faces shaded apart stays sharp), Mark Seams (the welded edges become seams), Unselected (merge into the unselected ones too).
Auto Merge: the button at the top right of the Edit Mode header (and Merge > Auto Merge). After a move, rotate or scale the selected vertices merge into those left close to them (the distance is in the button's menu). With Split Edges & Faces, a vertex landing on an edge splits it and an edge across a face cuts it. It is saved with the scene.
In Object Mode, {key:JOIN} (Join) puts the selected meshes into the active one, as in Blender: the vertices in the active's space, materials added to its slots (an object without materials brings an empty slot), UV maps and groups by name, the children moved to the active. In the panel, Weld Borders welds the open borders that touch. Merge Meshes ({key:MERGE_MESHES}) does the same with a preview: the seams that will be welded show linked; B toggles Open Borders Only, N limits by the normal angle (back-to-back surfaces stay apart), S marks seams, C welds at the middle.
> Everything runs in parallel: merging a 1 million vertex mesh by distance takes about 0.2 s, and the interactive tool's preview updates every frame.
@see edit-mode smooth-shading

## Retopology {#retopology}
@tags retopo retopology quad draw poly build polypen polystrips contours strokes patches tweak relax guides target high poly low poly overlay project surface mirror symmetry retopoflow topogun 3d coat
The Retopology workspace (at the top, after Hard Surface) rebuilds the mesh of a dense model (a sculpt, a scan) with clean quads. Select the model and open the workspace: it becomes the **target**. **New Retopo Mesh** (in the Retopology panel, on the right of the view) makes an empty object over the target, already in Edit Mode, with the Quad Draw tool on. Everything you create or move lands on the target's surface (or on any visible object, with Draw on All Visible Objects).
- **Retopology Overlay**: the edited mesh shows over the target, its faces see-through (Opacity) and pulled toward the camera (Offset), as Blender's Retopology overlay.
- **Project onto Surface**: moving with {key:GRAB}, {key:ROTATE} or {key:SCALE} keeps the vertices on the target (Blender's Face Project). **X Mirror** keeps the vertices near X = 0 on the plane and gives the mesh a Mirror modifier with clipping.
| Tool | How to use |
|---|---|
| Quad Draw | Click on the surface: a point, connected to the previous one. Near a border: the cyan preview shows the quad a click extends to the mouse (its corners weld to nearby vertices). Shift+click: the quad (or triangle) of the points around. Ctrl+click on an edge: inserts a loop. Ctrl+Shift+click: deletes the vertex or the face. Drag a vertex: it moves on the surface and welds when dropped on another. Shift+drag: relaxes. |
| PolyStrips | Drag: a strip of quads follows the stroke, as wide as the circle; its ends weld to a strip already there. |
| Contours | Drag across a cylindrical part (arm, leg, finger): a ring around it. With a ring selected, the next one is bridged to it with quads. Ctrl+wheel: the ring's vertices. |
| Strokes | With nothing selected the stroke becomes a chain of vertices; with a chain or border selected, it makes the grid of quads up to the new stroke (the new border stays selected for the next one). |
| Tweak / Relax | Brushes: drag or evenly space the vertices under the circle, always on the surface. |
| Patches | Closes the selected boundary loop with quads: a grid when the 4 opposite sides are equal, otherwise rings and a ladder (one triangle when the count is odd). |
| Project / Relax Selection | Move the selection (or everything) onto the surface, or relax it on it. |
- The sizes (brush radius, strip width, stroke spacing, weld) are in screen pixels: the size in the world follows the zoom. Esc leaves the tool (the usual Edit Mode tools come back).
> Inspired by the tools retopology artists like best: Blender's Poly Build and Retopology overlay, RetopoFlow (Contours, PolyStrips, Strokes, Patches, PolyPen, Tweak, Relax), Maya's Quad Draw (Auto-weld, Shift to fill, Ctrl for loops), TopoGun and 3D-Coat.
@see auto-retopology hard-surface edit-mode merge

## Automatic retopology {#auto-retopology}
@tags automatic retopology remesh quadriflow instant meshes zremesher quad remesher quads guides adaptive density hard edges symmetry materials seams
**Retopologize** (in the Retopology panel or the workspace's bar) makes a new all-quad mesh over the target, in the background: the notice in the corner shows the progress and can cancel. The result becomes the object "<target>_auto" and the panel shows the report: faces, percentage of quads, irregular vertices (valence other than 4), deviation from right angles and distance to the target.
- **Target Faces**: how many faces the result should have (a second pass corrects it when it misses by more than 10%).
- **Adaptive Density**: 0 keeps the quads the same size; more makes smaller quads where the surface curves.
- **Pure Quads**: off, a few triangles and pentagons stay (quad dominant), with fewer irregular vertices.
- **Detect Hard Edges** (and the Angle), **Keep Borders**, **Use Seams** and **Use Materials**: those lines become edge loops of the result (the corners stay pinned).
- **Symmetry** X, Y and Z: the result comes out mirrored on the object's axis.
- **Follow Curvature**: the edge flow follows the curvature directions (around arms and cylinders).
- **Guides**: with the Guides tool, draw curves on the target; the edge flow follows them (like ZRemesher's). Guide Strength sets how much. Undo Guide and Clear are in the panel; the guides are saved in the file.
- **Smoothing**: relaxation passes of the result on the surface.
> The method is Instant Meshes' / QuadriFlow's: direction and position fields smoothed on a hierarchy, the quad grid taken from them, triangle and pentagon pairs undone, one Catmull-Clark split to end with quads only and the final relaxation. It runs on every core: a sculpt of 1 million triangles takes a few seconds.
@see retopology
# Sculpt {#sculpt}
Sculpt meshes like digital clay: Blender 5.x's brushes, masks, face sets, voxel remesh (ZBrush's DynaMesh), dynamic topology and multires levels, fast on meshes of millions of triangles.

## Sculpt Mode and the Sculpting tab {#sculpt-mode}
@tags sculpt sculpting zbrush mode tab brush pen pressure tablet
With a mesh active, pick Sculpt Mode in the header's mode selector, in Object > Sculpt Mode or in the {key:MODE_POSE_TOGGLE} mode pie. The Sculpting tab enters the mode by itself.
- Drag with the left button to sculpt. Ctrl inverts the brush (lowers instead of raising) and Shift smooths with the current brush's size.
- {key:SCULPT_RADIUS} changes the radius and {key:SCULPT_STRENGTH} the strength: move the mouse and click (right click cancels).
- Navigation stays the same: the middle button orbits, Shift pans, the wheel zooms.
- With a pen (Windows Ink) the pressure changes the radius and strength; turn it on or off with the buttons next to the radius and the strength.
- The toolbar on the left has every brush, the gestures and the mesh filter. The sidebar ({key:SIDEBAR}) shows the settings of the brush, symmetry, remesh and multires.
- X/Y/Z symmetry in the header (X on by default, as in Blender) and radial symmetry in the sidebar.
- Each stroke is one undo step, which keeps only the parts of the mesh that changed.
@keymap SCULPT
@see sculpt-brushes sculpt-mask sculpt-remesh

## Brushes {#sculpt-brushes}
@tags brush draw clay strips layer inflate crease smooth flatten scrape pinch grab snake hook thumb pose rotate cloth boundary
| Brush | What it does |
|---|---|
| Draw / Draw Sharp | Raises (or lowers) the surface; the sharp one makes fine cuts and folds. |
| Clay / Clay Strips / Clay Thumb | Adds clay in flat layers; the strips are the most used brush to build volume (a square tip, as in Blender 5.x: Add raises, Ctrl or Subtract digs). |
| Layer | A layer of fixed height that doesn't go past it in the same stroke. |
| Inflate / Blob | Inflates along the normals; the blob makes spherical shapes. |
| Crease | Lowers and pinches at once: skin and cloth folds. |
| Smooth | Smooths (also with Shift on any brush). |
| Flatten / Fill / Scrape / Multiplane Scrape | Bring the surface to the average plane, fill the valleys, scrape the peaks or cut hard edges. |
| Pinch | Pulls the vertices to the center: sharp edges. |
| Grab / Elastic Deform / Snake Hook / Thumb / Nudge / Rotate | Move parts of the mesh: grab drags, elastic preserves the volume, the hook pulls horns and tentacles. |
| Pose | Poses the part of the mesh from the clicked point, like a bone. |
| Slide Relax, Move Topological | Slide vertices on the surface or drag only the connected part. |
| Boundary | Deforms the mesh's open boundaries. |
| Cloth | Simulates cloth under the brush: folds and drags. |
| Simplify | Joins triangles with dynamic topology. |
| Mask / Draw Face Sets | Paint the mask or a new face set. |
| Displacement Eraser / Smear | Work on the detail of the multires levels. |
Shortcuts of the most used ones: {key:SCULPT_DRAW} Draw, {key:SCULPT_CLAY_STRIPS} Clay Strips, {key:SCULPT_GRAB} Grab, {key:SCULPT_SMOOTH} Smooth, {key:SCULPT_MASK} Mask.
@see sculpt-stroke sculpt-mode

## Stroke, falloff and texture {#sculpt-stroke}
@tags stroke spacing stabilize airbrush anchored line falloff curve texture alpha auto masking
In the sidebar:
- Stroke: Space (a dab every percent of the diameter), Dots, Drag Dot, Airbrush, Anchored (the radius follows the distance to the first point) and Line. Stabilize Stroke keeps the dab behind the mouse, for clean lines.
- Falloff: Blender's curves (Smooth, Sphere, Sharp, Constant...) or a Custom one, with draggable points; Hardness starts the falloff farther from the center.
- Texture (alpha): a PNG/JPEG image or a noise, rings or dots, mapped on the view plane, the area plane, tiled or random.
- Auto-masking: only the connected part, the start's face set, away from the boundaries, by cavity or by the normal.
- Radius in the Scene: the radius in meters instead of pixels (it doesn't change with the zoom).
@see sculpt-brushes

## Mask, face sets and visibility {#sculpt-mask}
@tags mask face set polygroup hide isolate expand group
The mask protects what must not change (it shows dark) and face sets are colored groups of faces, like ZBrush's polygroups.
- {key:SCULPT_MASK_MENU} opens the Mask menu: invert ({key:SCULPT_MASK_INVERT}), clear ({key:SCULPT_MASK_CLEAR}), smooth, sharpen, grow, shrink, contrast, from cavity and from a face set.
- {key:SCULPT_FSET_MENU} opens the Face Sets menu: from the mask ({key:SCULPT_FSET_FROM_MASK}), from the visible, from the Edit Mode selection, by loose parts, normals, materials, seams or sharp edges.
- {key:SCULPT_HIDE_FSET} hides the face set under the mouse, {key:SCULPT_ISOLATE_FSET} isolates it and {key:SCULPT_SHOW_ALL} shows everything.
- {key:SCULPT_MASK_EXPAND} and {key:SCULPT_FSET_EXPAND}: the mask or the face set grows along the surface from the mouse; move the mouse, F changes the falloff, Ctrl inverts, click confirms.
- The opacity of the mask and the face sets is in Overlays, in the sidebar.
@see sculpt-tools

## Gestures and filters {#sculpt-tools}
@tags box lasso trim line project filter mesh inflate smooth scale sphere random
The tools at the bottom of the toolbar work by shapes drawn on the screen:
- Box or lasso Mask, Hide and Face Set ({key:SCULPT_BOX_MASK} is the box mask). Ctrl on release undoes the effect (unmasks, shows).
- Box or lasso Trim: a prism of the shape is removed from (or added to) the mesh with the exact boolean.
- Line Project: one side of the line is flattened onto it.
- Mesh Filter: drag sideways to apply the filter to the whole mesh (inflate, smooth, scale, sphere, random, relax, sharpen, enhance details...). The mask protects.
@see sculpt-mask sculpt-remesh

## Remesh and dynamic topology {#sculpt-remesh}
@tags remesh voxel dynamesh dyntopo dynamic topology detail triangles
- Voxel Remesh ({key:SCULPT_REMESH}): rebuilds the mesh with even quads of the voxel size, keeping the volume, the mask and the face sets. {key:SCULPT_VOXEL_SIZE} sets the size with the mouse over a grid on the surface. It is ZBrush's DynaMesh: after stretching the mesh a lot, a remesh spreads the polygons again.
- Dynamic topology ({key:SCULPT_DYNTOPO}): the brush splits long edges and joins short ones while sculpting, so the detail appears where you paint. The detail is relative to the screen (pixels), constant (in meters) or by the brush size; {key:SCULPT_DETAIL_SIZE} sets it with the mouse. Detail Flood Fill takes the whole mesh to the constant detail.
- Dynamic topology triangulates the mesh and doesn't work with shape keys or multires.
@see sculpt-multires

## Multires {#sculpt-multires}
@tags multires subdivision levels zbrush subdiv rebuild detail
ZBrush's subdivision levels and Blender's Multiresolution modifier: each level keeps its detail.
- Subdivide adds a Catmull-Clark level (or Simple, or Linear) above the highest.
- {key:SCULPT_MULTIRES_DOWN} goes down a level to change the big shape; {key:SCULPT_MULTIRES_UP} goes up again with the kept detail.
- Rebuild Subdivisions finds the lower levels of a mesh that came already subdivided.
- Apply Base, Delete Higher, Delete Lower and Apply the Current Level are in the Multires panel.
@see sculpt-remesh

## Sculpt layers {#sculpt-layers}
@tags layers sculpt zbrush 3d layers weight record rec merge
Like ZBrush's 3D Layers: each layer keeps what was sculpted on it, and its weight says how much of it shows.
- Sculpt Layers panel (Sculpt Mode sidebar): New Layer makes a layer and starts recording on it; the next strokes go into it.
- On each row: the box turns the layer on or off (off, the shape goes back to how it was before it), REC picks the layer that records (click again to sculpt the mesh under the layers) and the slider changes the weight from 0 to 1 (typed, from -10 to 10).
- Merge into the Mesh keeps the layer's shape in the mesh and takes the layer off the list; Delete takes the layer and its shape away.
- Undo brings the weights and the shape back together. The layers are saved in the .tlend; changing the vertex count (dynamic topology, remesh) drops them.
@see sculpt-multires

## Polypaint and selection sets {#sculpt-polypaint}
@tags polypaint paint color vertex sculpt zbrush selection sets visible mask
Like ZBrush's Polypaint and selection sets.
- The Paint (Polypaint) brush, on the Sculpt Mode brush bar, paints the vertex color on the sculpture with the brush panel's Color, using the radius, strength and falloff of the other brushes; Ctrl goes back to white. It paints the active color attribute when it is per vertex; otherwise it makes the "Color" attribute (white) and makes it active. The shape doesn't change.
- Overlays > Show the Color (Polypaint) shows the color on the sculpture (turned on by itself when the Paint brush is picked). Outside Sculpt the color shows like any color attribute (Vertex Paint, Color Attribute node).
- Selection sets: hide what you don't need (gestures and visibility menus), give a name and use Save the Visible Ones. Later, Show makes only those faces visible again and Mask the Rest masks everything outside them. Each set is a face attribute "selset_<name>", so it goes into undo and the .tlend.
@see sculpt-mask

# UV and textures {#uv}
Unwrapping meshes to apply textures.

## Seams and unwrapping {#uv-unwrap}
@tags uv seam unwrap projection u menu
In Edit Mode, select the faces and press {key:UV_MENU}:
- Unwrap: opens the mesh along its seams (conformal LSCM, or with less stretch). Options are in the submenu.
- Smart Unwrap: picks the seams by itself (see the next topic).
- Smart UV Project: Blender's angle-based projection.
- Cube, cylinder, sphere and view projections; Reset UVs.
- Seams from Islands: marks seams on the borders of the current islands.
{key:EDGE_MENU} marks and clears seams on the selected edges (drawn in red). Each operation is an undo step, and the status bar shows islands, seams, distortion and time.
@see uv-auto uv-editor uv-maps

## UV Maps {#uv-maps}
@tags uv map uvmap add remove no uv seam mark clear
Properties > Data > UV Maps shows the mesh's UV map (one per mesh, "UVMap" by default; double-click renames):
- Remove (trash): the mesh has no UV map. The UVs, pins and UV selection go; the seams stay on the mesh. The render and the Texture view use zero UVs, the exporters (FBX, glTF, USD, Alembic, OBJ, PLY, .blend) write no UVs and the UV Editor says there is no map.
- Add (+): creates the map with each face over the whole square, as Blender does. Unwrapping ({key:UV_MENU}) a mesh without a map also adds one.
- Mark Seam / Clear Seam: in the {key:UV_MENU} menu, in {key:EDGE_MENU}, in Edit Mode's context menu (selected edges) and in the UV Editor's UV menu (the UV edges whose two corners are selected), next to Seams from Islands.
@see uv-unwrap uv-editor

## Smart Unwrap (automatic seams) {#uv-auto}
@tags automatic seams smart distortion
Smart Unwrap cuts the mesh into clean islands: seams follow edge loops, stay hidden (at the back and bottom, in creases) and borders come out straight. Each island is accepted only if it opens without folds, without overlap and with distortion under the limit.
Options (submenu): crease angle, maximum distortion, margin, keep the seams you already marked, and straighten quad grids. It works on the selected faces only.
> Mark a few seams by hand where they matter and turn on "Keep marked seams": the automatic unwrap completes the rest.
@see uv-unwrap

## UV Editor {#uv-editor}
@tags uv editor island pin pack stretch selection
The UV Editing workspace shows the UV Editor next to the 3D view (enters Edit Mode). It shows the faces selected in the view.
| Shortcut | Action |
|---|---|
| Wheel / middle button | Zoom / pan. {key:UVE_FRAME_ALL} frames the 0–1 square, {key:UVE_FRAME_SELECTED} the selection. |
| Click / drag | Select / box (Shift adds, Ctrl removes). |
| {key:UVE_GRAB} / {key:UVE_ROTATE} / {key:UVE_SCALE} | Transform (X/Y constrain, Ctrl snaps). |
| {key:UVE_SELECT_LINKED_PICK} / {key:UVE_SELECT_LINKED} | Select the island under the mouse / linked islands. |
| {key:UVE_PIN} / {key:UVE_UNPIN} | Pin / unpin (pins hold the island in the next unwrap). |
| {key:UVE_PACK} | Pack islands. |
| {key:UVE_AVERAGE} | Average island scale. |
| {key:UVE_MINIMIZE} | Minimize stretch. |
| {key:UVE_UNWRAP_MENU} | Unwrap menu. |
The header has the selection modes (vertex, edge, face, island), the Image menu (no background, the material's image, UV Grid or the chosen image; Use in the Active Object's Material) and the stretch display by area or angle.
The header's image selector, as in Blender, picks any image of the scene (arrow with the list and search), makes a new one or opens a file. The chosen image stays pinned in the editor and the material does not change; to put it in the material's Image Texture node, use Image > Use in the Active Object's Material.
- Live Unwrap (UV menu > Live Unwrap): with the option on, moving, rotating or scaling a pinned UV unwraps its island again right away, with the pins where they are; islands without pins and the ones whose pins did not move stay as they were. Releasing confirms (one undo step); the right button or Esc gives the whole island back. Pin two or more points and drag one to stretch, turn or straighten the island.
- More shortcuts equal to Blender's: {key:UVE_MARK_SEAM} marks a seam on the selected edges, {key:UVE_SELECT_PINNED} selects the pinned UVs, {key:UVE_DESELECT_LINKED_PICK} deselects the island under the mouse, {key:UVE_MODE_VERTEX} / {key:UVE_MODE_EDGE} / {key:UVE_MODE_FACE} / {key:UVE_MODE_ISLAND} change the select mode, {key:UVE_MERGE_MENU} opens Merge (At Center), {key:UVE_ALIGN_MENU} Align and {key:UVE_MIRROR_MENU} Mirror.
@see uv-unwrap texture-view image-editor

## Textures in the viewport {#texture-view}
@tags texture uv grid solid color
In Solid shading, the Color popover (arrow next to the shading buttons) chooses:
- Object: the object color.
- Texture: the material's image (the active Image Texture node); without an image, the material color; a missing file shows magenta.
- UV Grid: a checker with A1–H8 labels to check stretch and island orientation.
Each 3D view has its own setting.
@see viewport-shading uv-editor

## Image Editor and the image list {#image-editor}
@tags image texture library list new open generated grid channel alpha pixel
@keymap IMAGE
The scene keeps a list of images (like Blender's bpy.data.images): every image an Image Texture node uses is added by itself (also the ones the importers bring), and so are the ones opened or made here. Each image has a unique name (brick.png, brick.png.001), a file, a color space and its number of users (the nodes using it).
The Image Editor (pick it in any area's editor button or in Window > New Floating Window) shows one image of the list:
- The header's selector: the arrow opens the list with search and thumbnails; the field renames the image; the buttons make a New image, Open a file (PNG or JPEG) or take the image out of the editor (X).
- New image, as in Blender: name, width, height, color, alpha and generated type (Blank, UV Grid, Color Grid). Generated images have no file and are saved in the scene; Image > Save as PNG writes the image and makes it use the file.
- Channels: color and alpha (over a checkerboard), color only, alpha only or one channel.
- The footer shows the size, the zoom and the pixel under the mouse (X from the left, Y from the bottom, RGBA).
- Image > Replace changes the file (the nodes follow), Reload reads it again, Use in the Active Object's Material puts the image in the active Image Texture node, Delete Image takes it out of the nodes, Delete Unused Images cleans up the list.
- The sidebar ({key:IME_SIDEBAR}) shows the name, source, file, color space (it applies to every node of the image), users and resolution.
@see image-textures uv-editor texture-view udim

## Image formats {#image-formats}
@tags open formats png jpeg tga targa bmp tiff tif psd photoshop dds bc7 bc6h dxt webp jpeg 2000 jp2 j2k exr openexr dwaa b44 pxr24 hdr radiance dpx cineon iris sgi avif heif gif
Images open in the same formats as in Blender, through Tlender's own readers (no libraries), wherever an image is asked for: the Image Texture node, the Image Editor, references, texturing, gobos and sequences.
| Format | What it reads |
|---|---|
| PNG, JPEG | every depth, palette, 16-bit PNG |
| Targa, BMP, Iris / SGI | with and without RLE, 8 and 16 bits, grey, palette, alpha |
| TIFF | uncompressed, LZW, Deflate, PackBits, JPEG; predictors; 8, 16 and 32 bits, float; tiles; CMYK |
| Photoshop (PSD, PSB) | the composite image (8, 16 and 32 bits; RLE) |
| DDS | BC1 to BC7 (BC6H as float), uncompressed; the first face and mipmap |
| WebP | lossy (VP8) and lossless (VP8L), with alpha; the first frame of an animation |
| JPEG 2000 (JP2, J2K) | the whole Part 1: tiles, layers, precincts, 5/3 and 9/7, RCT/ICT, sYCC, palette |
| OpenEXR | scanline and tiles, multi-part and layers; NONE, RLE, ZIPS, ZIP, PIZ, PXR24, B44, B44A, DWAA and DWAB |
| Radiance HDR, DPX, Cineon | as floats, as Blender shows them |
| AVIF, HEIF, GIF, ICO, JPEG XR | through Windows' codecs (AVIF and HEIF need the HEIF and AV1 extensions from the Microsoft Store) |
- The open dialogs list all these extensions.
- 16-bit integer images become 8 bits; EXR, HDR, float TIFF, DPX, Cineon and BC6H stay float (scene light).
> The pixels are checked against what Blender 5.1 and its OpenImageIO read from the same files.
@see image-editor image-textures udim

## UDIM images (tiles) {#udim}
@tags udim tile tiles uvtile 1001 texture grid pack
A UDIM image (source UDIM Tiles, as in Blender) is a set of images, one per tile: tile 1001 covers UVs 0 to 1, 1002 covers 1 to 2 in U, 1011 covers 1 to 2 in V (number = 1001 + column + 10 × row; up to 10 columns and 1000 tiles). The path has a token in place of the number: name.<UDIM>.png (1001, 1002...) or name_<UVTILE>.png (u1_v1, u2_v1...).
- Opening a file like skin.1001.png finds the other tiles in its folder and makes the image skin.<UDIM>.png, as Blender does (a file numbered outside 1001–2000 in the folder turns detection off).
- New Image with Tiled makes a generated image with only tile 1001.
- In the Image Editor, the tiles are laid out side by side where their UVs are, with each one's number (or label); the footer gives the tile and the pixel under the mouse. In the sidebar ({key:IME_SIDEBAR}): Source switches between Single Image and UDIM Tiles, and the UDIM Tiles panel lists the tiles (a click picks the active one), adds tiles (number, count, label and fill: Blank, UV Grid or Color Grid, color, size), removes them, fills the active tile and edits its label.
- Image > Save as PNG writes one file per tile (name.1001.png, name.1002.png...); a name without a number gets .<UDIM>.
- In the render (CPU and GPU) the Image Texture reads the tile under the UVs, with the interpolation and extension inside the tile, as Cycles does: outside the image's tiles it is magenta; UVs between -1 and 0 read the first column/row (Cycles truncates).
- The viewport with Texture color and the Rendered viewport show every tile.
- In the UV Editor, each tile of the image shows in its square, with its border and number (the active tile highlighted). Without a UDIM image, View > UDIM Grid shows a grid of columns × rows. UV > Pack To: Closest UDIM (the tile nearest to the islands' center) or Active UDIM.
- Formats: .blend imports and exports the tile list and labels (packed tiles are written next to the file); USD reads and writes <UDIM> in the texture path (a .usdz holds one file per tile); FBX, glTF and OBJ use tile 1001.
@see image-editor uv-editor image-textures

## Movies and image sequences {#video-images}
@tags video movie mp4 mov avi mkv sequence frames offset cyclic reference background empty image rotoscoping
An image can be a movie or an image sequence (Source Movie / Image Sequence, as in Blender): the frame shown follows the timeline in the viewport (Solid with the Texture color, Material Preview, Rendered), in the Image Editor and in the render (F12; Ctrl+F12 renders the right frame of each animation frame).
- Open (in the image selector, the Image Texture node or the Image Editor) takes movies (MP4, MOV, AVI, MKV, WebM... whatever Windows decodes: H.264, H.265, Motion JPEG...) and the first file of a sequence (shot_0001.png with numbered neighbors in its folder becomes an Image Sequence). PNG, JPEG, EXR and HDR work as frames.
- Frames, Start Frame, Offset, Cyclic and Auto Refresh (Blender's node panel): scene frame Start Frame shows the movie's frame 1; Offset adds to the frame number; Cyclic repeats the Frames. Match Movie / Sequence Length sets the file's frames.
- In a sequence with gaps, a missing number shows the file before it.
- Frames are decoded on a thread per file and kept in a cache (1 GB); while playing the next frames are already decoded, and dragging the playhead does not freeze the interface (the previous image stays until the new one arrives).
- References for animating and modeling: Add > Image > Reference puts an empty with the image or movie aligned to the view (opacity, depth Default / Front / Back, side, only in orthographic or perspective views, only axis aligned); Background stays behind everything and only shows in orthographic views aligned to it. On a camera, Properties > Data > Background Images shows images or movies seen through the camera ({key:VIEW_CAMERA}), behind or in front of the scene, with opacity, frame method (Stretch / Fit / Crop), offset, rotation, scale and flips. Each reference has its own Frames and Offset. References do not render.
- Formats: the .tlend keeps the source and frames; the .blend imports and exports the source (Movie / Image Sequence), the node's ImageUser, the image empty and the camera's background images.
@see image-editor image-textures camera-view

# Texturing {#texturing}
Painting a model's textures in layers, as in Substance 3D Painter: texture sets per material, PBR channels, paint and fill layers with masks and effects, smart materials and smart masks, and the export to game and render engines.

## Texture Paint mode and the Texturing workspace {#texture-paint}
@tags texturing substance painter paint texture brush layer channel texture set workspace
With a mesh active, the Texturing workspace enters Texture Paint mode (also in the mode selector and the {key:MODE_POSE_TOGGLE} mode pie). The first time, the object gets a project: one texture set per material slot (2048 px, the PBR Metallic/Roughness channels) and a fill layer at the bottom. The materials get Image Texture nodes linked to the Principled BSDF, so the render, Material Preview and the exporters see the painting.
- The workspace has the 3D view and the 2D view side by side, the Shelf below and, on the right, the Layers (with the texture set list) over the Properties.
- The tools are in the left toolbar: Paint ({key:TP_TOOL_PAINT}), Eraser ({key:TP_TOOL_ERASER}), Projection ({key:TP_TOOL_PROJECTION}), Polygon Fill ({key:TP_TOOL_POLYFILL}), Smudge ({key:TP_TOOL_SMUDGE}), Clone ({key:TP_TOOL_CLONE}) and the Color Picker ({key:TP_TOOL_PICKER}).
- The brush paints every enabled channel at once (the brush material, in the Properties) and crosses UV seams without marks.
- {key:TP_SIZE} changes the size and {key:TP_FLOW} the flow with the mouse; {key:TP_SIZE_DOWN} and {key:TP_SIZE_UP} make it smaller and larger. With a pen, the pressure changes the size and/or the flow.
- Shift+click draws a straight line from the end of the last stroke. {key:TP_SYMMETRY} toggles X symmetry.
- {key:TP_CHANNEL_CYCLE} shows one channel at a time (and back to the material), {key:TP_MATERIAL_VIEW} goes back to the material and {key:TP_MASK_VIEW} shows the active layer's mask.
- Each stroke is one undo step, which keeps only the texture blocks that changed.
@keymap TEXPAINT
@see texture-layers texture-shelf texture-export

## Tools and brushes {#texture-tools}
@tags brush flow opacity hardness spacing alpha stencil projection polygon fill smudge clone picker occlusion
- Flow is how much each dab deposits and the stroke opacity is the most a stroke reaches (as in Substance): going over the same stroke again does not build up past it.
- Hardness, spacing, angle (or follow path) and the size, flow, angle and position jitters are in the Properties.
- Only what the view sees: the brush does not go through the mesh. Paint back faces and Angle fade change that.
- Alpha: the brush's shape, chosen in the Shelf (double-click an alpha to put it on the brush).
- Projection: a fixed image on the screen (the stencil) is painted onto the mesh; S + drag moves the stencil, its scale and rotation are in the Properties.
- Polygon Fill: a click fills the triangle, polygon, UV island, mesh part or the whole texture set.
- Clone: Ctrl+click sets the source; the stroke copies from there with the same offset.
- Color Picker: picks the values of every channel under the click for the brush.
@see texture-paint

## Layers, masks and effects {#texture-layers}
@tags layer fill paint folder instance mask effect generator filter levels color selection anchor blending opacity
Each texture set's layer stack, top to bottom, as in Substance.
- Paint layer ({key:TP_ADD_PAINT_LAYER}): keeps what is painted. Fill layer ({key:TP_ADD_FILL_LAYER}): values, images or procedurals in every channel, with UV, triplanar, planar, spherical or cylindrical projection. Folders group layers ({key:TP_GROUP_LAYERS}) and instances repeat another layer.
- Each channel of each layer has its own blending mode (Substance's: Multiply, Overlay, Soft Light, Normal Map Combine...) and opacity.
- Masks: black (hides everything) or white (shows everything). Click the mask icon to paint on it; white reveals the layer.
- Effects in the content or the mask: fill, paint, generator (edge wear, dirt, dust... from the mesh maps), filter, levels, color selection (from the ID map) and anchor point.
- Drag layers to reorder them (onto the middle of a folder: into it). Right-click a layer to make a smart material or a smart mask from it.
- {key:TP_DUPLICATE_LAYER} duplicates and {key:TP_DELETE_LAYER} deletes the active layer.
- Color Selection: Pick color on the mesh and then a click takes the ID color under the mouse (Add color adds another); the right click on a layer has Add mask with color selection, which arms the eyedropper. Shift+click on the mask icon turns the mask off and on, Alt+click shows the mask alone. Folders have masks too (a smart material's), painted like the others.
@see texture-shelf texture-bake texture-drop

## Shelf and library {#texture-shelf}
@tags shelf library smart material smart mask alpha brush procedural filter generator texture import
The Shelf is the Asset Browser in the Shelf style, with only the texturing types: materials, smart materials, smart masks, brushes, alphas, textures (the libraries' images), generators, procedurals and filters, with the "Texturing (built-in)" library and your own. It has search, categories and thumbnails made in the background.
- Material thumbnails look like Substance's: a close sphere for materials and a rounded cube with a groove and a recess for smart materials and masks (edge wear and cavity dirt show), in a soft-light studio made by code, with height, normal, occlusion, roughness and metal in the reflections. Each takes about 100 to 300 ms on a worker thread, with no noise.
- Drag an item onto the layer list or the 3D view, or double-click it: a material becomes a fill layer, a smart material a folder of layers, a smart mask goes on the active layer, an alpha or brush goes to the brush, a generator or filter becomes a mask effect.
- Import Alpha... puts an image into the Asset Browser's target library (or the user library). Create Smart Material, Create Smart Mask, Save as Material and Save Brush also write there, as assets.
@see texture-layers asset-browser asset-libraries

## Dragging assets onto the mesh and IDs {#texture-drop}
@tags drag drop asset smart material id color selection mask island uv part highlight import pbr zip sbsar spsm
Dragging a material, a smart material or a texture from the Shelf (or the Asset Browser) onto the mesh in Texture Paint mode applies it where the mouse is, without leaving the mode, like Substance. While dragging, the region that will take it is highlighted in orange and the label next to the mouse says where ("Drop on: ...").
- Drop on (in the 3D view header) picks the region: Automatic (the ID color under the mouse when the ID map has several colors, else the texture set), Texture set (the material slot under the mouse, made active), ID color, UV island or Mesh part.
- With ID color the new layer gets a mask with a Color Selection of that color (Substance's "Add mask with color selection"); with UV island or Mesh part, a black mask painted white on the region (like Polygon Fill).
- Smart masks, generators and filters go onto the active layer; alphas and brushes into the brush.
- Smart materials, smart masks and generators read the mesh maps: if the texture set has none yet they are baked on their own (the Bake on its own when missing option, in the bake dialog).
- Import material... (in the Shelf) brings a downloaded PBR material: the channel images (BaseColor/Albedo/Diffuse, Roughness or inverted Gloss, Metallic, OpenGL or DirectX Normal, Height/Displacement, AO, Emissive, Opacity), packed maps (Unreal's and Substance's ORM, Poly Haven's ARM, Unity's MaskMap), their folder (pick a single image) or the download's .zip (ambientCG, Poly Haven, Quixel, textures exported from Substance). The material goes to the library with the images inside and onto the active texture set.
- Substance .sbsar, .spsm and .spmsk files need Adobe's Substance Engine, which Tlender doesn't have: export the material's textures from Substance and import the folder.
@see texture-shelf texture-layers texture-bake

## 2D view {#texture-2d-view}
@tags 2d view uv texture tiles udim paint flat
The active texture set's texture in UV space, with the UV wireframe. It shows the material (the base color), a channel or the mask, like the 3D view.
- The wheel zooms at the mouse and the middle button pans; Frame shows every tile.
- Painting in the 2D view paints the texels directly (no occlusion or symmetry).
- Texture sets with UDIM tiles show each tile in its place.
@see texture-paint

## Baking the mesh maps {#texture-bake}
@tags bake mesh maps normal occlusion curvature position thickness id high poly
Texturing > Bake Mesh Maps (or the button in the texture set panel) makes the maps the generators, smart materials and color selection use: normal, object space normal, ID, ambient occlusion, curvature, position, thickness, height, bent normal and opacity. An optional high poly object gives the normal and height details. Without baked maps the generators use neutral values.
- The state stays in sight: the Bake Maps button in the 3D view's header (orange while the texture set has no maps), a notice at the top of the view with Bake Now, a mark on each texture set of the layer list (a check or a warning, click to bake) and the Mesh Maps panel in the Properties (first in the column while they are missing), with the maps there are, the resolution, the high poly and the time of the last bake.
- The window picks the maps (All/None; the ones already baked have a mark), the resolution, antialiasing, AO rays, the high poly and whether only the active texture set is baked.
- The bake runs on a thread: the progress bar shows the texture set and tile being baked, and Esc cancels (the texture sets that finished keep their new maps).
- Resolution: From the texture set (its own, up to 4096) or fixed. With a high poly, Frontal distance and Rear distance say how far the rays look out of and into the low poly (Substance's Max Frontal / Rear). ID colors: Automatic (the high poly's material colors, or the loose parts of the mesh itself), material color, object, face set or loose part.
- The curvature catches the mesh's sharp edges across UV seams too (the angle between the faces), so the edge wear shows on hard surface parts baked without a high poly.
- Painted cage (as Substance Painter's): with a high poly, the Painted cage (group) field names a vertex group of the low poly; where it has weight the rays reach farther, up to the Cage reach (4 times by default) at weight 1. Paint the Cage makes the "Cage" group when missing and opens Weight Paint on it.
- Bake again when the mesh changes (Auto Rebake): the maps are made again by themselves a moment after the low poly, the high poly, the UVs or the cage change (only the texture sets that already had maps).
@see texture-layers

## Transfer to another UV map {#texture-transfer}
@tags transfer uv map redo layout seam mari painting layers
Texturing > Transfer to Another UV Map moves all of the project's painting (the painted layers and masks of every texture set) from the current UV map to another UV map of the mesh (a corner attribute of 2 components, like the ones USD and Alembic bring). The other map becomes the mesh's UV map and the current one is kept in its place: transferring again goes back.
- Each texel of the new map finds the same surface point in the old map and reads the painting there only from the texels of the same island; near the edges the surface goes on for one and a half texels and the rest is spread past the islands. So no new seam shows (the jump at a seam stays below the difference between two neighboring texels).
- Fills, generators and filters follow the new map on their own. The baked mesh maps belong to the old map: bake again (or leave Auto Rebake on). UDIM texture sets are not transferred yet.
@see texture-bake

## Exporting textures {#texture-export}
@tags export textures preset unreal unity gltf blender arnold redshift vray godot exr packing dilation udim realengine
Texturing > Export Textures ({key:TP_EXPORT}) writes the maps of every texture set with a preset: PBR Metallic/Roughness, Blender, Unreal (packed channels), Unity HDRP and URP, glTF, Arnold, Redshift, V-Ray, Specular/Glossiness, Godot, linear EXR and the mesh maps.
- The names follow the preset's pattern ($mesh_$textureSet_BaseColor), with the UDIM tile number when there are tiles.
- Dilation extends the colors beyond the UV islands (none, 8 or 16 texels, or infinite) so no seams show in the mipmaps.
- The resolution can be the texture set's or another one.
- Rivora Engine (packed): the base color with the alpha, and one RGBA with the normal's X and Y (OpenGL), the roughness and the metallic, the same layout the Rivora Engine bakes its materials in; and the emission.
@see import-export

## Texture Graph {#texture-graph}
@tags graph textures procedural nodes designer generator filter blend output export png exr seed thumbnail
The Texture Graph editor (Nodes group; Shift+F3 goes through it) makes procedural textures with nodes, as a material authoring program does. Each node gives a whole image and shows its thumbnail above it; the nodes are the same procedurals, generators and filters of the Texturing layers, with the same parameters, plus Uniform Color, Blend and Output.
- The graphs belong to the scene: the header's selector chooses one, New makes one (a uniform color linked into a Base Color output), Duplicate copies it, the field next to it renames it. They go into the .tlend file and into undo.
- Links carry images: an image output only links into an image input. The parameters are fields of the node. Filters need a linked image; generators use neutral mesh maps.
- Blend puts the foreground over the background by a mode (copy, add, subtract, multiply, maximum, minimum, screen, overlay), with the opacity and the mask (its first channel).
- Output: the use (base color, normal, roughness, metallic, height, occlusion, emission, opacity, other) gives the file's name, <graph>_<use>; a name given to the node (F2) is used instead of the use.
- Header: the maps' size (256 to 4096), the seed (added to each node's), the format (PNG 8 or 16 bit, OpenEXR half or float) and Export..., which asks for the folder and writes every Output. In EXR the base color and the emission are linearized; the other maps are written as they are.
- Ctrl+Shift+click on a node shows its image big in the editor's corner (again: it goes away).
@see texture-layers texture-export

# Materials {#shading}
Materials with Blender's nodes.

## Shader Editor {#shader-editor}
@tags nodes material principled bsdf shader link search recent history
The Shader Editor (Shading workspace) edits the active material's node tree. All 61 Blender node types are available: Principled BSDF, Emission, Mix Shader, textures, Color Ramp, Math, Mapping, volumes and more.
- {key:NODE_ADD} opens the Add menu with node search. With nothing typed, the 6 most recently used nodes are on top; while typing, the recent ones come first among the results.
- Drag from one socket to another to link. Dropping a link on empty space opens the search already filtered and creates the node linked. With nothing typed, the top shows 3 recent nodes that take the link and 3 that fit it best (same type first, then a conversion).
- The search history is kept in userpref.ini (the [node_editor] section).
- Drag the background for box selection; {key:NODE_DELETE} deletes, {key:NODE_DELETE_RECONNECT} deletes reconnecting; {key:NODE_DUPLICATE} duplicates; double-click a node header to rename it.
- The header has the View, Add and Node menus (with Node Wrangler), the shader type (Object: the active object's material, also of hair, curves and Volume objects; World: the world's tree) and picks the slot and the material (New, Duplicate).
- Previews above the nodes: side panel, Options tab.
- Arrange (a button in the header of every node editor: Shader, Compositor, Simulation, Crowd, Geometry Nodes and Texture Graph; also in Node > Arrange and the arrow beside the button) lays the whole graph out legibly: each node in a column by its links (the output on the right), fewer crossings, lined up with the sockets they feed, no overlaps; separate graphs go one under the other and unlinked nodes in a row below. {key:NODE_ARRANGE_ALL} arranges everything, {key:NODE_ARRANGE_SELECTED} only the selected nodes. For the selected nodes: {key:NODE_ALIGN_ROW} aligns them in a row, {key:NODE_ALIGN_COLUMN} in a column, {key:NODE_DISTRIBUTE_X} and {key:NODE_DISTRIBUTE_Y} spread them with equal gaps horizontally and vertically, {key:NODE_STACK} pushes them against each other. Each one is an undo step.
@see material-library node-navigation node-previews color-ramp node-wrangler image-textures world world-volumes node-reference

## Making Materials: Library, Layers, Parameters and Instances {#material-library}
@tags library materials presets thumbnails search layers mask opacity parameters instances substance unreal drop textures tips
The quick way to make any material without wiring nodes by hand (everything stays editable in the Shader Editor):
- **Material Library** (the Shader Editor's Library button, Library... in the Material tab, the slot menu): the ready-made materials with a rendered sphere, by group (Basics, Metals, Glass, Skin and Organic, Stylized, Fabrics, Liquids, Terrain, Nature and Buildings, Hair, Effects) and a search that ignores accents (metal, glass, skin, toon...). A click puts the material in the active slot; the window stays open to try another.
- **Layers** (Material tab > Surface): the material is a stack of layers, each one over the ones below, as in Substance. "+ Layer" adds a new shader; "From Library" adds a ready-made material (rust, coat, snow...). Each layer has its shader and its fields, a mask (Noise, Stains, Image, Facing Up, By Height, By View Angle, Color Attribute), the opacity, the mask's threshold, softness and invert, the scale; the arrows move it up and down, the X removes it. Underneath they are plain Mix Shader nodes (they render the same and go to the .blend); any tree made of Mix Shaders shows as layers.
- **Parameters**: right-click an input (on the node or in the Material tab) > Expose as Parameter. A Value/RGB node named after the input comes in, and its value shows in the Material tab's Parameters section: the simple panel of a complex material.
- **Instances** (Material tab > Create Instance): a new material that follows the base material. Changing the base's nodes changes every instance; each instance only changes its checked parameters (the box beside each one). Make Independent lets the instance go. Variations of one look without copying the tree, like Unreal's Material Instances.
- **Dropping textures**: drag images from the Explorer onto the Shader Editor. Names that say what they are (albedo, roughness, normal, height...) go to the Principled BSDF as Node Wrangler's Principled Texture Setup does; an image with an unknown name goes to the Base Color.
- **Tips**: resting the mouse on a node's header, an input or an output (or a field of the Material tab) shows the manual's explanation.
@see shader-editor node-wrangler node-reference image-textures

## Navigating the node editor {#node-navigation}
@tags navigate zoom pan pen touch touchpad trackpad pinch wheel mouse frame
As Blender's View2D:
| Action | Input |
|---|---|
| Pan | middle mouse drag, or Shift+middle |
| Zoom | mouse wheel; Ctrl+middle drag (right/up zooms in) |
| Scroll sideways | Ctrl+wheel, or the horizontal wheel |
| Scroll up/down | Shift+wheel |
| Touchpad | two fingers pan; pinch zooms |
| Touch screen | one finger is the mouse; two fingers pan; pinch zooms |
| Frame all / selected | {key:NODE_FRAME_ALL} / {key:NODE_FRAME_SELECTED} |
| Zoom in / out | {key:NODE_ZOOM_IN} / {key:NODE_ZOOM_OUT} |
- The navigation Preferences apply: Emulate 3 Button Mouse (Alt+left acts as the middle button: Alt+drag pans, Ctrl+Alt+drag zooms — the way to navigate with a pen), Invert Zoom Direction, Zoom to Mouse Position (off: the zoom is at the middle of the editor, as in Blender) and Zoom Sensitivity (dragging).
- Pen: a tap clicks, dragging drags, the barrel button right-clicks.
@see shader-editor preferences

## Color Ramp {#color-ramp}
@tags color ramp stops gradient drag flip distribute
The Color Ramp node, on the node and in the Properties' Material tab:
- Clicking the band picks the nearest stop (within 50 px); dragging moves the stop (past the others); Ctrl+click adds a stop there, with the color the ramp had there. Each drag is one undo step.
- + adds between the active stop and its neighbor; − removes the active one (at least one stays); the arrow opens Flip Color Ramp, Distribute Stops from Left, Distribute Stops Evenly and Reset Color Ramp.
- Below the band: the active stop's index and position, and its color (with alpha; click for the picker).
- Interpolation: Linear, Ease, Constant, B-Spline and Cardinal (up to 16 stops).
@see shader-editor

## Node Wrangler {#node-wrangler}
@tags node wrangler ctrl t texture mapping principled merge lazy connect preview swap
The most used operators of Blender's Node Wrangler add-on, with the same shortcuts (menu: {key:NW_MENU}, or Node > Node Wrangler):
- Ctrl+Shift+click a node: previews it (links its output to an Emission node "Emission Viewer" in the Material Output's Surface; clicking again moves to the next output; a shader goes directly and the viewer goes away).
- {key:NW_TEXTURE_SETUP}: Image + Mapping + Texture Coordinate on the first free input of the selected nodes (on a procedural texture, only Mapping with Generated).
- {key:NW_PRINCIPLED_SETUP}: pick several images; by their file names (color/diffuse/albedo, rough/gloss, metal, normal (OpenGL), bump, disp/height, spec, emission, alpha, ao) they go to the active Principled BSDF's inputs, with Normal Map, Bump, Displacement on the output and one Mapping for all.
- Alt+right drag from a node to another: links the likeliest output and input; Shift+Alt: choosing the sockets; Ctrl+Shift: mixes the two.
- {key:NW_MERGE_MIX}, {key:NW_MERGE_ADD}, {key:NW_MERGE_MULTIPLY}, {key:NW_MERGE_SUBTRACT}, {key:NW_MERGE_DIVIDE}: merge the selected nodes (colors with Mix, values with Math, shaders with Mix/Add Shader). With Ctrl+Alt always Mix; with Ctrl+Shift always Math.
- {key:NW_SWAP_LINKS} swaps links; {key:NW_DETACH_OUTPUTS} detaches outputs; {key:NW_DELETE_UNUSED} deletes unused nodes; {key:NW_LINK_ACTIVE} links the active node to the selected ones; Alt+arrows change the mix factor; {key:NW_CLEAR_LABEL} clears labels; {key:NW_RESET_NODES} resets the values.
@keymap NODE
@see shader-editor image-textures

## Image textures {#image-textures}
@tags image png jpeg texture srgb list selector
The Image Texture node reads PNG and JPEG files. The image field is Blender's selector: the arrow lists the scene's images (with search) to put in the node; the name renames the image; the buttons make a new one, open a file or unlink the image (X). Settings: Linear or Closest interpolation; Repeat, Extend, Clip or Mirror extension; sRGB or Non-Color color space (for normal and roughness maps); associated alpha. The image shows in the viewport with the Texture color, in the Image Editor and behind the UV Editor.
@see image-editor texture-view shader-editor

## Normal maps, bump and displacement {#normal-maps}
@tags normal map bump displacement tangent height
- Normal Map: connect a Non-Color Image Texture to Color and the output to the Principled BSDF's Normal. Tangent space (the default: follows the object's UV), object, world and the "Blender" spaces (Y and Z flipped). Strength 0 keeps the surface normal, 1 is the whole map. The DirectX convention (Blender 5.1+) flips green.
- Bump: Height becomes a normal; Distance scales the effect; Filter Width (0.1 as in Blender 4.1+) is how far apart, in pixels, the height is sampled.
- Displacement: connect a Displacement node (Height, Midlevel, Scale) or a Vector Displacement to the Material Output's Displacement input. Like Blender's default ("Bump Only"), the surface does not move: the displacement becomes the shading normal of the whole material.
- Normal, Vector Rotate and the Curves (RGB, Vector and Float) work as in Blender. Bevel and Ambient Occlusion are approximated (the input normal; occlusion 1).
@see image-textures shader-editor blend-materials

## Materials imported from Blender {#blend-materials}
@tags blend import materials textures packed groups nodes pack unpack path image missing
When a .blend is imported (File > Import > Special importers > Blender) each material comes with its whole tree, linked as in Blender:
- Images packed in the .blend are written to the <file>_textures folder next to the .blend (without write access: to %APPDATA%\Tlender\textures); importing again reuses the files.
- Relative paths (//) are resolved from the .blend's folder. An image that is not at its stored path (downloaded models keep the author's path) is looked up by name next to the .blend and in a textures folder; the report counts the ones found and the missing ones (those render magenta, as in Blender).
- Node groups are expanded inside the material (nested ones too), with each instance's values. Muted nodes are left out and their links go through them; reroutes and frames do not become nodes.
- Up to 256 nodes per material: what reaches the Material Output comes first.
- Each image's alpha mode comes along (Straight, Premultiplied, Channel Packed, None, on the Image Texture node) and the color comes out as in Cycles: only color images with Straight alpha have their color multiplied by alpha; Non-Color and Channel Packed give the file's color (masks stored in PNGs with transparency).
- Color Attribute and attributes other than the UV map give zero (Tlender meshes have no color attributes yet), like a missing attribute in Cycles.
@see import-export normal-maps image-textures

## World {#world}
@tags world background hdri hdr exr environment environment texture equirectangular mirror ball sampling importance map light sky
The World tab of the Properties (the globe, after Scene) shows the scene's world as in Blender: a node tree whose World Output gives the light coming from every direction (Surface) and the medium filling the space (Volume).
- Surface: Background (color and strength), Emission, Mix and Add Shader. Plug textures into the color: Environment Texture (an HDRI .hdr or .exr image, equirectangular or mirror ball), Gradient, Noise, Texture Coordinate (Generated is the direction), Mapping (to turn the HDRI), Light Path (one color for the camera and another for the light) and the others.
- Edit in Shader Editor (or the Object / World selector in the Shader Editor's header) shows the whole tree; the Add menu offers only the world's nodes.
- Settings > Sampling: Automatic (default) or Manual (Map Resolution) sample the world as a light through its importance map, as Cycles: an HDRI with a sun renders without noise; None only sees it through the rays leaving the scene.
- Viewport Display > Color: the Solid view's World background.
- HDR images: .hdr (Radiance) and OpenEXR (no compression, RLE, ZIP, ZIPS and PIZ) are read as floating point; the render keeps them as RGBE (0.4% precision).
- An old file (only the world color) opens with the default tree: Background with the color and strength it had.
> A one-color world renders as before, at no cost; a node world uses the kernel with nodes.
@see world-volumes shader-editor viewport-shading render-settings

## Subsurface {#subsurface}
@tags subsurface sss skin wax marble milk jade random walk skin burley bssrdf radius scattering translucent
Light that enters the material, scatters inside it and leaves somewhere else (skin, wax, marble, milk, leaves): Cycles 5.x's random walk, the same on the CPU, the GPU and in Render X.
- In the Principled BSDF: Subsurface Weight turns it on (0 = off, 1 = the whole diffuse part becomes subsurface), Radius (the mean distance per channel: red larger than blue for skin), Scale (multiplies the radius: in meters at the scene's scale), IOR (only in Random Walk (Skin)) and Anisotropy. The color is the Base Color. Method (on the node): Random Walk (Blender's default: enters through the rough surface and walks inside the mesh), Random Walk (Skin) (half the light enters directly, like skin; the radius works as in Blender's dipole) and Christensen-Burley.
- The Subsurface Scattering node (Add > Shader) does only the subsurface (BSSRDF output), with Color, Scale, Radius, IOR, Roughness, Anisotropy and Normal, to mix with other shaders.
- The mesh must be closed and have the right size: the light walks inside it. Thin meshes let the light through (ears, leaves against the sun); other meshes inside do not block the walk.
- It only costs in the scenes that use it: the GPU kernel has a variant with subsurface, compiled the first time a scene asks for it.
- In Material Preview subsurface shows as the diffuse color (without the light going through); in the Texturing tab the Scattering channel is the Subsurface Weight, and the texture set's panel has the material's method, radius, scale, IOR and anisotropy.
@see shader-editor noise-texture texture-layers

## Noise Texture {#noise-texture}
@tags noise texture 4d w animate fbm multifractal hybrid ridged hetero terrain musgrave detail roughness lacunarity gain distortion
Blender 4.1+'s Noise Texture: fractal Perlin noise, with the same outputs as Cycles.
- Dimensions: 1D (W only), 2D (the vector's X and Y), 3D (the default) and 4D (the vector and W). In 4D, animating W changes the noise without it moving in space (smoke, water, fire).
- Type: fBM (the default), Multifractal, Hybrid Multifractal, Ridged Multifractal and Hetero Terrain (the old Musgrave node, which comes in this way when an old .blend has it). Offset only shows in the last three, Gain in the ridged and hybrid ones.
- Detail (octaves, fractional too), Roughness, Lacunarity, Distortion and Normalize (fBM in 0 to 1).
- .tlend files from before (the 3D fBM noise) open the same.
@see shader-editor subsurface

## Node previews {#node-previews}
@tags preview thumbnail node sphere plane background
In the Shader Editor's side panel ({key:NODE_SIDEBAR}), Options tab: Show Previews makes each node show a thumbnail of its output above it, as in Blender 4.x. The Size (in pixels) and the surface shaders' shape (Sphere or Plane) are there.
- Each kind of node shows what makes sense: textures (Image Texture, Noise Texture...), Color Ramp, colors, values, vectors and converters show as a flat image in the plane's coordinates; surface shaders (Principled BSDF, Diffuse, Glass, Mix Shader...) on a sphere lit by a key and a fill light; volume shaders (Principled Volume, Absorption, Scatter, Fire, Smoke, Explosion, or a mix of them) as a box with the volume in it; and the World's nodes as a panorama of every direction.
- The previews stay behind the nodes (they never hide a neighbor) and Frame All ({key:NODE_FRAME_ALL}) includes them.
- The previews are made in the background on the CPU (a spinning circle in the corner meanwhile) and kept by what goes into the node: changing a value redoes only the previews it reaches; moving or renaming nodes redoes nothing.
@see shader-editor

## World and volumes {#world-volumes}
@tags world volume fog smoke density material preview
The World Output has a Volume too: a Principled Volume (or Absorption, Scatter) linked to it fills the scene with fog (World tab).
Volumes on meshes: Principled Volume, Volume Scatter and Volume Absorption. Constant density is computed analytically; density driven by textures uses ray marching (Max Steps in the render settings).
In Material Preview, a mesh whose material only has a Volume shows as a volume (the material is evaluated on a grid over the object's box, with textures, and ray marched in the view, over and behind the meshes); Volume objects and smoke domains show too.
@see world render-settings

## Sky {#sky}
@tags sky atmosphere nishita hillaire scattering rayleigh mie sun moon stars night day time of day latitude volumetric clouds wind coverage sunrise sunset dusk cloudy overcast storm preset unreal
Tlender's physical sky, like Unreal's Sky Atmosphere and Volumetric Clouds: the Earth's atmosphere (Rayleigh and Mie scattering, ozone) lit by the sun and the moon, the stars and a layer of volumetric clouds, in a World node. It works in the three engines (Ray Tracing, Render X and Real-Time) and in Material Preview.
- World tab > Sky: the presets (Sunrise, Morning, Noon, Afternoon, Sunset, Dusk, Starry Night, Full Moon, Partly Cloudy, Overcast, Storm, Rain and Day and Night Cycle) build the tree Sky > Background > World Output. Also in Add > Simulation > Sky.
- Sky node: Single scattering (Blender's Nishita model) or Multiple (light scattered many times: brighter horizon and twilight). Sun position: Manual (elevation and rotation), Time of Day (hour, day of the year, latitude and the north's direction; Time Speed in hours per second animates the day during playback) or Object (the sky follows a Sun light: rotate the light to move the sun).
- Sun: a disc with limb darkening, size and intensity. With Sun Position: Object, the Sun light gets the atmosphere's color (orange near the horizon, off at night) and the disc is only seen by the camera (no doubled sun). Create Sun That Follows the Sky makes that light.
- Moon and night: the moon is a sphere lit by the sun, so its phase comes from its position (Moon Phase 0 new, 0.5 full); it lights the night sky. Stars (brightness and density) appear as the sun goes down; Night Brightness controls the moon, the stars and the night sky's glow.
- Clouds: a volumetric layer (Perlin and Worley noises, as game engines do) with Coverage, Density, Altitude, Thickness, Scale, Detail, Whiteness (storm clouds are dark) and the wind (direction and speed): they move with the timeline. Lit by the sun and the moon with multiple scattering; distant ones fade into the horizon's haze; they hide the sun, the moon and the stars behind them. Quality: Low to Ultra (the sky's resolution and the raymarch steps).
- Sky Texture: Blender's node (Single / Multiple Scattering; Preetham and Hosek / Wilkie become Multiple), with the same parameters and the same brightness as Cycles; it opens from .blend files.
> The sky is computed once into an image (a few milliseconds without clouds, ~0.1 to 1 s with clouds) and made again only when something changes: the sun, the time or the clouds with wind. The sun disc, the moon and the stars are drawn on the fly (sharp at any zoom).
@see world rain storm render-settings

## Storm and Lightning {#storm}
@tags storm cumulonimbus anvil shelf cloud mammatus rain shafts virga lightning thunderstorm flash wind gust shear weather preset night
The World's weather: wind with gusts and shear, real storm clouds and lightning that lights the sky and the scene. It works with the Sky node in the three engines (Ray Tracing CPU and GPU, Render X and Real-Time) and in the rendered viewport.
- World tab > Sky and Weather Presets: under Weather, Clear Sky, Partly Cloudy, Overcast, Rain, Storm, Storm by Day, Storm at Night, Storm at Sunset, Distant Supercell and Squall Line. The nearby storms also turn the Rain on.
- Wind: the Sky node's direction and speed move the clouds and the storms; Gusts and Gust Interval vary the wind near the ground; Shear (how much stronger the wind is at 10 km) and Turn with Height make the high layers move differently, tilt the towers and spread the anvils.
- Storm (turned on in its header): cumulonimbus cells at the chosen Distance and Direction (one, or a line of cells), with a flat, dark base, a tower with defined edges (Definition), Top at the tropopause, Intensity and Base Darkness. Anvil (reach, thickness, overshooting top), Shelf Cloud along the gust front, Mammatus under the anvil and Rain Shafts under the base (density, width, Virga: rain that evaporates before the ground). The cells move with the wind (Motion).
- Storm Lightning (turned on in its header): at random by Frequency and Seed around the cells, or placed by hand at a frame (Strike at Current Frame: direction, distance, intensity, type). Cloud-to-ground: the branched channel comes down as a stepped leader and flickers with its Return Strokes; Intra-cloud: only the flash lighting the cloud from inside. Intensity, Color, Branching, Duration, Channel Width, Glow in the Clouds and Flash Size.
- Light the Scene: the lights Raio.1 to Raio.4 follow the strikes and light the objects for real; the strike's direction gives the shadows'. Scene Brightness: the irradiance at the peak, like a sun's strength.
> Storm clouds are baked with the sky (like the other clouds); the lightning is drawn by the kernel at the scene's time, so playing doesn't bake the sky again. In the viewport the strikes of each 20 s interval go in at once. The rain and other systems read the wind, the gusts and the storm's intensity through the weather API.
@see sky rain world

## Rain {#rain}
@tags rain wet puddle splash drip drop running water roof corrugated fiber cement weather storm easy rain unreal ripple
Tlender's rain, like Unreal's Easy Rain: drops falling around the camera that hit the surfaces and splash, the ground getting wet where the rain reaches it (below a roof it stays dry), puddles where water really gathers, water running down slopes and dripping from edges (the drips of a corrugated fiber cement roof), ripples on the puddles. In real time in every view and in the final render.
- World tab > Rain: turn it on in the panel's header. Presets: Drizzle, Light Rain, Moderate Rain, Heavy Rain and Rainstorm (each also sets a rain sky). Also in Add > Simulation > Weather.
- Drops: Intensity (mm/h), Drop Size (bigger ones fall faster), wind (direction and speed: tilts the rain and wets the walls facing the wind), Drop Radius around the camera, Brightness, Streak Length, Splashes and Drips.
- Surfaces: Wet Every Material (every material darkens, gets glossy and gets puddles and ripples) or only the ones that use the rain's nodes; Wetness and Time to Get Wet, Puddles and Time to Fill (counted from the Start Frame), Puddle Depth and Relief Scale (where puddles form on flat ground), Running Water and Ripples.
- Map: the rain "sees" the scene from above, along its fall, in a height map over the Area (0: the visible meshes); from it come the puddles (the filled depressions), the water's flow and the drips (where much water leaves an edge). Made again when the scene changes; Static Map only on request (Remake the Map).
- Nodes: Rain Info (Wetness, Puddle, Water Flow, Running Water, Exposed to Rain, Normal with the ripples), Wet Surface (a dry color, roughness and normal made wet, with the water coat: connect to the Principled BSDF; Extra Wetness reads the meshes' "wetness" attribute) and Rain Ripples (the rings' texture).
- Materials: Preset > Asphalt in the Rain, Fiber Cement Roof, Concrete in the Rain and Stone Pavers in the Rain, Glass with Raindrops and Wall with Raindrops.
- With everything moving: moving objects, animating and playing with the rain on doesn't stall. The map is updated only around what changed (a few milliseconds); a big change (the Area, the wind, the whole street) is made again in the background while the map of before stays in use. In Real-Time and in the rendered viewport the rain is updated every frame without converting the scene.
- Wetting and drying over time: while playing, what comes into the rain gets wet little by little (Time to Get Wet) and what it no longer reaches (a roof passing over it) dries in Drying Time; the drops' splashes leave wet dots that fade. Editing without playing shows the scene as if it had always been like that.
- Drops on walls and windows: with Wet Every Material, the glass and walls the rain reaches get drops that stay and drops running down in the world with a trail (the glass is seen through them). The Rain Drops node does the same on any material, without the rain.
- Moving objects (Own Wetness): a character with an armature or something animated carries its own wetness: it gets wet where the rain reaches it (faster in a dense rain and when porous), comes out from under the rain wet and dripping and dries little by little (the Object Drying, or the rain's Drying Time; slower when porous, faster while it moves). The drops on it stick, grow and run with gravity and with its acceleration (whoever starts running leaves the drops behind, whoever stops throws them forward), leaving a trail; the ones that come off fall. Everything follows the deformed mesh in the same frame and is simulated frame by frame: a jump on the timeline simulates the frames between, going back shows what was done. Each object chooses (Rain panel, the active object): Automatic, Own Wetness, By the Map or Never Wet, and its Porosity.
- Splashes by the surface: the crowns take the ground's shape and the drop's angle: round where it falls straight, stretched and thrown forward on a ramp or a wall hit slanted, bigger on water (Splash Size).
- Force fields: with Force Fields on, the rain and the snow follow the scene's fields (wind, turbulence, vortex...), integrated along the fall.
- Snow (Type: Snow, or the Light Snow, Snow and Blizzard presets): flakes falling at ~1 m/s fluttering (Sway), carried by the wind; the snow gathers on the surfaces it reaches facing up (Cover, Cover Time, Max Angle, Min Height), with Snow on Every Material or through the Snowy Shader node. On the moving objects it gathers on their upper parts and falls off with a jolt.
- Wet Shader and Snowy Shader nodes: put them at the end of a shader chain (the Shader comes in, comes out wet or snowed on, with a Mask output); without the rain, Factor makes the effect (Material Preview).
> For the drips of a corrugated roof, model the corrugation in the mesh: the water runs along the valleys and drips at their ends.
@see sky world

## Simulation materials {#sim-materials}
@tags water ocean lake wave foam fabric cloth cotton denim silk velvet wool weave soil dirt mud puddle sand grain sparkle snow ice rock bark tree leaf vein lava crack wet wetness brick stone cobblestone fiber magic attribute simulation
Nodes for the materials of simulations and nature ({key:NODE_ADD} > Shader, Texture and Color). The shaders are made of the existing BSDFs (Principled, Glass, Glossy, Translucent, Emission) with their own texture and bump: simple inputs, good defaults, the same image on the CPU and the GPU, and no cost in renders that do not use them.
| Shader | What it does |
|---|---|
| Water | Glass with the IOR of water (1.333), ocean waves and ripples in the bump (Scale, Height, Direction, Time to animate), foam on the crests (Amount) or from a mask (link a foam attribute). The Volume output absorbs by depth; without it, the glass itself tints what is seen through it. |
| Stylized Water | Color bands from shallow to deep by the view angle, foam cells drifting with Time, a fresnel highlight. |
| Fabric | Cotton, Denim, Silk, Velvet or Wool: the weave (plain, twill, satin, basket) colors the threads and makes the bump, the fuzz is the Principled sheen, silk is anisotropic, Translucency lets light through. |
| Soil | Two colors, scattered pebbles and Wetness. |
| Mud | Wet (darker and glossy), smooth puddles where it is wettest and cracks of dry plates as it dries. |
| Sand | Grains of varied color, wind ripples, sparkles (grains that are mirrors) and Wetness. |
| Snow | Subsurface, soft bump and sparkles. |
| Ice | Clear transmission, frost patches and fine cracks. |
| Rock | Two colors, strata and cracks. |
| Tree Bark | Fibers and cracks along the axis of the trunk. |
| Leaf | Veins from the UV map, translucent on both sides. |
| Lava | Dark crust over glowing cracks (blackbody by Temperature); Heat spreads the glow and Flow animates it. It lights the render. |
- Textures: Brick and Magic (the ones of Blender, matching Cycles), Weave, Cracks, Stones, Grains (with the Facet for sparkles), Ocean (sharp-crested waves; Tileable repeats every 1 / Scale) and Fibers.
- Wetness (Color): darkens, smooths and coats any color with water: link Color, Roughness and Coat into a Principled.
- Simulation attributes: the Attribute node reads a mesh attribute by name (wetness, foam, speed, age... written by the simulations) or a vertex group; Color Attribute reads a color attribute (empty: the first one). Link the result into Wetness, the Foam Mask and so on.
- Presets: Material > Preset... (groups Liquids, Fabrics, Terrain, Nature and buildings).
- .blend: Brick and Magic import and export; the others are only in Tlender (left out of exports, like Hair Toon).
@see shader-editor hair-shading world-volumes

## Node reference {#node-reference}
@tags nodes reference list all explanation example shader world compositor animgraph inputs outputs
Every node of every node editor in Tlender (Shader, World, Compositor and AnimGraph), drawn as in the editor and grouped by category. Click a node to open its explanation: what it does, each input, output and property (with its default value), tips and a drawn usage example. Shaders and textures show the rendered preview of the node and of the example's result.
- The tabs pick the editor; the Filter nodes field searches the name, Blender's name (idname) and the words of the explanation.
- The manual's search finds nodes too: they are listed below the topics.
- {key:HELP} with the mouse over a node in the Shader Editor, the Compositor or the AnimGraph opens its explanation here.
- Click an open node again to close it; Collapse all closes every one.
> The list comes from the program's node tables: a new node shows up by itself (its text lives in docs/nodes_pt.md, nodes_en.md and nodes_es.md).
@see shader-editor compositor-nodes animgraph-editor sim-materials world

# Lighting {#lighting}
Tools for lighting artists: the Lighting workspace, the Light Editor, placing lights on surfaces, linking, light groups with live remix, IES, gobos, portals and ready-made rigs.

## The Lighting workspace {#lighting-tab}
@tags lighting workspace lights rendered viewport exposure false color heatmap
The Lighting workspace opens a large 3D view already in Rendered shading, the Light Editor below it and the Outliner and Properties on the right.
- The view's toolbar has Place Highlight, Place Along Normal, Aim and Orbit Light (see Placing lights), Light from View, Aim Selection and False Color.
- False color switches the view transform to the False Color of color management (an exposure scale) and shows its legend; press it again to go back.
- The sidebar (N) has a Lighting tab with the active light: type, power in the chosen unit, temperature, exposure, group and linking.
- The rendered viewport shows each light's contribution: with Solo on some light, only the soloed lights shine.
@see light-editor light-placement rendered-viewport color-management

## Light Editor {#light-editor}
@tags light editor table mixer batch solo temperature kelvin lumens lux ev candela unit
The Light Editor is a table with every light in the scene (also an editor for any area: Light Editor, in the Data group).
- Columns: enabled, solo, name, type, color, temperature in K, intensity, exposure, size and group.
- Intensity shows in the unit chosen in the header: watts, lumens (683 lm/W), candelas or EV. The value is always stored in watts, as in Blender.
- Select several rows (Ctrl and Shift) and changing a field changes all the selected ones at once.
- The filter searches by name; the + button adds lights, presets and rigs.
- The Groups and mixer tab lists the light groups with gain (exposure), tint, mute and solo; the Linking tab shows what each light lights and what casts its shadows.
@see light-groups light-linking lighting-tab

## Placing lights {#light-placement}
@tags highlight diffuse aim orbit surface reflection place light
The placement tools move the active light by clicking on an object's surface:
- Place Highlight: the light goes where the specular highlight shows at the clicked point, seen from the camera (the view reflected about the normal).
- Place Along Normal: the light moves out along the point's normal, at the same distance, and points at it.
- Aim: the light stays where it is and points at the clicked point (the target is kept).
- Orbit Light: dragging turns the light around its target, keeping the distance.
Dragging shows a preview; releasing confirms in one undo step, right click or Esc cancels. Aim Selection points the selected lights at the active object (or the 3D cursor); Light from View puts the active light where the view is, looking where it looks.
@see lighting-tab transform

## Temperature, units and spread {#light-temperature}
@tags temperature kelvin blackbody exposure normalize spread area shadow
- Temperature: with Use temperature, the light's color comes from a blackbody at the temperature in K (Blender's curve, luminance 1) times the color.
- Exposure: multiplies the power by 2^exposure.
- Normalize (area, point with a radius, sun): off, the power is not divided by the light's size (Blender 4.2+'s Normalize).
- Spread (area light): narrows the emission cone like a softbox grid. Sampling only picks the part of the light that reaches the point, as Cycles does.
- Cast shadows: off, the light shines through everything.
@see lights light-editor

## Light linking and shadow linking {#light-linking}
@tags light linking shadow linking receivers blockers include exclude collection shadow
As in Cycles 4.0+, each light (or emissive mesh) can choose what it lights and what casts its shadows:
- Receivers: a collection. Include = the light only lights its objects; Exclude = it lights everything but them.
- Blockers: a collection. Include = only its objects cast this light's shadows; Exclude = everything but them.
- In the light's Object tab (Lighting) or in Light Editor > Linking; Light Only the Selection and Shadows Only From the Selection make a collection with the selected objects and use it.
The kernel keeps up to 32 different linking combinations in a scene; CPU and GPU give the same image.
@see light-editor collections

## Light groups and remix {#light-groups}
@tags light groups aov passes remix mixer gain tint live contribution channel
Light groups (Cycles' Light Groups) split the image into channels, one per group (or one per light), to remix later without rendering again:
- Make the groups in Light Editor > Groups and mixer and choose each light's group (and the world's).
- Mixer mode: Off, One Channel per Group or One Channel per Light (up to 16 channels).
- Each channel's gain in EV, tint, mute and solo change the image right away, in the rendered viewport and in the render window (F12), without restarting the samples.
- Live (in the Lighting workspace): in the rendered viewport each light becomes a channel, so changing a light's color, power or temperature, or turning it on and off, only remixes too.
The channels plus the rest (what is in no group) add up to the original image. The compositor session uses the same channels.
@see light-editor rendered-viewport render-output

## IES, gobos and portals {#light-ies}
@tags ies photometric profile gobo cookie mask window blinds leaves portal world sky
- IES profile: pick an .ies (LM-63) file on a point, spot or area light. The intensity follows the profile (bicubic interpolation, as Cycles); Normalize IES divides by the maximum.
- Gobo: an image that cuts the light (spot, area and sun). There are ready patterns (window, blinds, leaves, dots, ring, softbox, stripes) or any image; scale and rotation.
- Portal: an area light marked as a portal does not emit: it guides the world light's samples through a window or a door, for interiors with less noise.
@see lights world-volumes

## Presets and rigs {#light-rigs}
@tags rig three point rembrandt butterfly split loop product portrait outdoor softbox stripbox octabox ring fresnel window practical sun
Add > Light (and the + button of the Lighting workspace) has:
- Presets: Softbox, Stripbox, Octabox, Ring, Fresnel, Window, Practical light, Golden sun, Noon sun and Sky portal.
- Studio rigs, built around the selected objects (or the cursor) and facing the view: Three-point, Rembrandt, Butterfly, Split, Loop, Product, Portrait and Outdoor. Each rig becomes a collection, and the lights of each role (key, fill, rim...) go into their own light group.
@see light-groups add-objects

# Rendering {#render}
Rendering images and animations.

## Render engines {#render-engines}
@tags ray tracing render x cycles redshift engine gpu cpu
Render Engine (Render tab):
- Ray Tracing: unbiased path tracing with Cycles' conventions. The quality reference.
- Render X: inspired by Redshift. Uses an irradiance cache for indirect light, adaptive sampling and a Gaussian filter: much faster indoors, with a small bias.
- Realtime: inspired by Unreal Engine 5. Renders in milliseconds on the GPU (indirect light from a radiance cache, denoiser and TSR): for the viewport and quick renders.
Ray Tracing and Render X run on the GPU (hardware ray tracing) or the CPU and give the same image on both.
> The first time a kind of material is rendered on the GPU, the kernel is compiled ("Compiling the GPU kernel" appears). This happens in the background and is cached: next time it is instant.
@see render-settings render-x realtime

## Render settings {#render-settings}
@tags samples resolution denoiser exposure filmic bounces
In the Render tab:
- Device (GPU or CPU), Samples and Viewport Samples.
- Light Paths: number of bounces.
- Denoiser (Open Image Denoise): removes noise at the end of the render.
- Color management: view transform (AgX, Filmic...), look, exposure and gamma (adjustable on the finished image).
- Resolution X, Y and the percentage (100% as in Blender).
- Film: the pixel filter of Cycles (Blackman-Harris of 1.5 px, Gaussian or Box) and its width; for Ray Tracing and Render X.
- Denoiser prefilter: Accurate (the default of Blender: cleans the albedo and normal guides first and keeps the detail of the textures), Fast or None.
- Render window: the wheel zooms, the middle button pans, Home fits and Numpad 1 shows 1:1 (sharp pixels).
@see color-management render-output render-x

## Render X {#render-x}
@tags cache irradiance adaptive noise threshold
Render X settings:
- Min Samples and Noise Threshold: each pixel stops sampling when its noise falls below the threshold (0 turns it off).
- Irradiance Cache: Cache Radius (cell size on screen) and Cache Passes (more passes, more ready cells and a faster render).
The cache is off in scenes with volumes.
@see render-engines

## Realtime {#realtime}
@tags realtime real-time unreal lumen nanite tsr bloom exposure viewport fast game megalights restir virtual textures animation lights ghosting trail
The Realtime engine renders the whole scene in a few milliseconds on the GPU (it needs hardware ray tracing), inspired by Unreal Engine 5. It is the engine for the rendered viewport and for quick animation renders.
- Visibility: triangles are grouped into clusters, and the GPU culls the ones outside the screen or hidden behind others (Hi-Z), with nothing on the CPU.
- Materials: every node material of the scene in a single shader, compiled once and kept. Nothing is precomputed per scene: opening a file or changing a material shows on the next frame.
- Direct light from every light with ray traced shadows; indirect light (global illumination) from one path per pixel and a world-space radiance cache, like Lumen; sharp reflections and glass follow the path.
- Temporal and spatial denoiser, TSR (a smaller internal resolution rebuilt at the screen's, with antialiasing), bloom and auto exposure; color management (AgX, looks) is the scene's.
Settings (Render tab, with the Realtime engine):
- Global Illumination, Ray Traced Shadows, Real-Time Denoiser.
- Viewport Resolution: 0 = automatic (keeps ~60 FPS); 50–100% fixes the internal resolution.
- Final Render Frames: how many frames F12 and each Ctrl+F12 frame accumulate (more: less noise).
- Final Render Time (1 s): F12 and each Ctrl+F12 frame stop accumulating at this time (at least 8 frames, the indirect light per 2x2 block and, when needed, a lower internal resolution the TSR rebuilds); 0 = every frame.
- Specular Bounces and Reflection Roughness: how far the path goes through glass and mirrors before using the cache.
- Bloom, Auto Exposure and its speed.
- Screen Traces: while the view changes, the first bounce of the indirect light reads the last frame's image (an immediate response); still, the cache takes over.
- MegaLights (Automatic: from 9 lights on; Off; Always) and Candidates: each pixel draws lights, reuses those of the last frame and of its neighbors (ReSTIR) and traces a single shadow, so dozens of lights cost about what a few do.
- Virtual Textures and the Pool: images of 1 megapixel or more stay in RAM and only the 128 x 128 tiles the camera sees go to the GPU, into a pool of fixed size; a tile that has not arrived yet shows in a reduced version.
A scene that moves: moving objects, playing the animation (characters with armatures and shape keys deform on the GPU, edited and simulated meshes through the CPU), moving and changing lights, adding, deleting and hiding objects update only what changed, on the next frame, without converting the scene again. Each object's motion vectors and the shorter history of what moves leave less trail. Changing materials, particles, hair, volumes or the render settings converts the scene again (seconds in a heavy scene).
> The first time, the node shader compiles in the background (up to 2 minutes); meanwhile the viewport shows simplified materials. After that it is kept.
> Volumes, volumetric fog, volumetric lights, depth of field and motion blur: see Volumetric fog and volumetric lights.
@see render-engines rendered-viewport render-output

## Motion blur {#motion-blur}
@tags motion blur shutter rolling vector steps blurred
Render > Motion Blur (Render tab), like Blender's Motion Blur with Cycles' options:
- Position: the shutter opens on the frame (Start), around it (Center, the default) or closes on it (End).
- Shutter: how many frames it stays open (0.5 = half a frame).
- Motion Steps: positions evaluated over the shutter (1 = 3 positions, 2 = 5, 3 = 7). More steps follow fast curves and deformations.
- Shutter Curve: how it opens and closes (drag the points or use the presets Smooth, Sphere, Root, Sharp, Linear, Max).
- Rolling Shutter: the image's rows are read from top to bottom, as phone cameras do; Duration blends it with the usual blur.
- Sensor read-out (without Motion Blur): the footage's rolling shutter, with no blur. It is the time the sensor takes to read the image, in frames, and the Read-out direction (top to bottom on a phone held sideways; along the columns on an upright phone). Each line of the render sees the scene at the moment it was read, and the 3D fits the footage line by line. Import RealScan and Setup Tracking Scene fill both with the take's values.
What blurs: the camera, the objects' transforms (rotations too: a spinning object keeps its shape) and the pose's deformations (armature, shape keys). Simulations are not evaluated between frames: liquids use the surface's velocity; other simulated objects stay sharp.
- Simulations and Instances (off by default): also blurs what a simulation or an instancer moves. Hair on a moving surface (the strands are made again at each position of the shutter); particles, both the spheres and the instanced objects, by each one's velocity; collection instances, which follow the Empty and the object; the liquids' foam stays where it is. In volumes the gas is read from where it was: it needs a velocity grid, which Tlender's smoke and fire give on the frame that was just simulated (a frame read from the cache or from a bake comes out without blur) and VDB files bring as "velocity". In Realtime it applies to the final render (F12): the scene is converted again at the moment of each accumulated frame, which makes F12 slower.
It works in Ray Tracing and Render X, on the GPU and the CPU, in the final render and the rendered viewport; for Realtime, see Volumetric fog and volumetric lights.
> Vector pass: the motion of each pixel in pixels per frame (for the compositor's Vector Blur). As in Cycles, only with motion blur off.
@see render-settings render-output

## Volumetric fog and volumetric lights {#volumetrics}
@tags fog volumetric haze mist volumetric light beam god rays visible light cinema 4d unreal froxels volumes smoke fire realtime dof depth blur
Volumetric Fog (World tab > Volumetric Fog) is a medium that fills the scene, like Unreal's Exponential Height Fog with Volumetric Fog: it scatters the light of the lamps (with shadows: the beams through the gaps) and of the World, and dims what is far away. It works in Ray Tracing, Render X and Realtime.
- Density: the extinction per meter at the base height; Height and Height Falloff: the fog thins going up (0: the same at every height).
- Color (albedo), Anisotropy (positive: halos around the lights) and Emission.
- Start and Distance: no fog closer than Start or farther than Distance, measured from the camera.
- Noise, Noise Scale and Wind: wisps that move with the wind.
Volumetric light (light properties, like Cinema 4D's visible lights):
- In Fog: how much of this lamp's light the fog scatters (0 takes the lamp out of the fog).
- Own volume: a visible beam of this light only, without any fog: a sphere of the Range; in a spot, inside the cone; in an area light, in front of it. Intensity, Edge Softness, Anisotropy, Noise and Volumetric Shadows (objects cut the beam). It adds light and does not darken what is behind it.
In the path tracers the fog is a real medium (sampled without ray marching) and follows the Volume bounces; the lights' own volumes use one equiangular sample and one shadow per camera and mirror ray.
In Realtime (Render > Volumes, fog, DOF and motion blur):
- Fog by froxels (cells aligned with the view and reprojected over time, like Unreal's): Froxels (4, 8 or 16 px), Slices and Fog Range (beyond it, the fog without shadows).
- Volumes: Volume objects, VDB, simulated smoke and fire and meshes with a Principled Volume, ray marched with their own shadows and the World's light. Samples and Resolution. Up to 8 volumes (the nearest to the camera); each one is lit by its 3 strongest lights.
- Depth of field: the camera's; in the viewport by gathering with circle of confusion tiles, in the final render by lens samples (like the path tracers).
- Motion blur: the scene's (Render > Motion Blur); in the viewport while the animation plays, by velocity tiles; in the final render, the scene evaluated at each accumulated frame's time (like the path tracers).
> The first time, the volumes' node shader compiles in the background; meanwhile the volumes use the materials' constant values.
@see world realtime motion-blur camera-dof smoke volume-objects

## Rendered viewport {#rendered-viewport}
@tags rendered viewport progressive preview
In Rendered shading, the view shows the real render. Each change starts with large pixels and refines to full resolution; the previous image stays on screen until the new one has a sample, so nothing flickers while navigating. Moving only the camera reuses the scene.
- Lights (power, color, size, place, temperature, linking), material values (colors, roughness, a texture's scale), the World's color, the bounces and the pixel filter only rewrite the render's data on the GPU: nothing is converted again, even in a heavy scene. Moving a lamp, the sun, a camera or an empty too.
- A change that needs the scene again (meshes, objects with geometry, a new link in a material, the engine) is redone at once in a light scene; in a heavy one, while a slider or a transform is dragged, the image catches up every so often and again on release, and the interface doesn't freeze. When redoing it takes a while, the loading bar shows.
- Resizing an area (dragging its border, maximizing) doesn't redo the scene: only the image.
- Every engine's GPU kernels (Ray Tracing, Render X, Real-Time, Material Preview) compile when the program opens, in the background, and are kept on disk: the next time they load in moments. While a scene's exact kernel compiles, it renders with a ready kernel that has everything it uses.
- The resolution comes from Preferences > Viewport > Quality > Pixel Size (Automatic: every pixel; 2x on a display scaled 175% or more). Exposure and the view transform only redo the tonemap.
@see viewport-shading

## Rendering images and animations {#render-output}
@tags f12 render image animation png sequence save video mp4 path output
| Shortcut | Action |
|---|---|
| {key:RENDER_IMAGE} | Renders the image through the scene camera. |
| {key:RENDER_VIEW} | Shows or hides the result window. |
| {key:RENDER_ANIMATION} | Renders the animation in the Output tab's format: an image per frame or a movie. |
| Properties > Render | The Render Image and Render Animation buttons, side by side. |
| {key:IME_SAVE_AS} | With the mouse over the result window: Save Image, with the format and its options. |
Esc stops the render. The Output tab (Properties) has the resolution, the frame range, the path and the file format, like Blender's:
- Path: // is the .tlend file's folder (Documents for an unsaved scene); the last run of # becomes the frame number (//render/#### = render/0001.png). Without #, the number goes at the end.
- The ... button next to the path picks the folder the frames are written in (the name prefix stays; inside the .tlend's folder the path stays relative, //...).
- File Extensions adds .png, .exr...; with Overwrite off, frames whose file exists are skipped.
- Movies: //render/ becomes render/0001-0250.mp4.
Above the camera line, the Render tab says how many frames the animation writes and where; with image output, the Record an MP4 Movie button switches the format (AVI on Android). From the menu, Render Animation shows the same summary and asks first (Cancel or Esc writes nothing); {key:RENDER_ANIMATION} and the tab's button start right away. When it ends, the result window shows the path, with Open Folder on the PC and Save a Copy (movies) on Android.
@see output-formats color-management render-settings

## Output formats {#output-formats}
@tags deep cryptomatte png jpeg exr openexr multilayer tiff bmp targa hdr iris dpx cineon jpeg2000 webp ffmpeg mp4 h264 avi video
Blender's image formats, all written by Tlender itself:
| Format | Options |
|---|---|
| PNG | BW/RGB/RGBA, 8 or 16 bits, compression |
| JPEG | BW/RGB, quality |
| BMP, Targa, Targa Raw, Iris | 8 bits |
| TIFF | 8 or 16 bits; none, Deflate, LZW, Pack Bits |
| OpenEXR, OpenEXR MultiLayer | half or float; None, RLE, ZIPS, ZIP, PIZ codecs |
| Radiance HDR | float (RGBE) |
| DPX, Cineon | 8 to 16 bits (DPX), log (Cineon) |
| JPEG 2000 | JP2 or J2K, 8/12/16 bits; quality 100 = lossless |
| WebP | lossless |
With OpenEXR or OpenEXR MultiLayer, **Deep EXR** in Output writes a `_deep.exr` file beside each image: each pixel keeps one sample per object it sees, with its depth (Z), to merge renders by depth and cut objects out in compositing (Nuke and others read it). Flattened, the deep image is the render itself. A pixel's color is shared among its samples by coverage (an object does not have its own color yet) and volumes are a single sample.
With OpenEXR MultiLayer, **Cryptomatte** shows in Output: tick Object, Material or Asset to write the ID passes to the file (each pixel keeps the objects that cover it, with the coverage), in the open format Blender and Nuke read. Levels is how many objects each pixel keeps (6 is enough for almost every scene). In the Compositor, the Cryptomatte node uses the same passes of the render. Curves, hair, particles, volumes and collection instances are not in the passes yet.
PNG, JPEG, TIFF and the other 8-16-bit formats save the image as shown (through the view transform); EXR, HDR, DPX and Cineon save the scene-linear values, like Blender.
FFmpeg Video writes a movie: MPEG-4 with H.264 or H.265 (through Windows' Media Foundation) and AVI with Motion JPEG, PNG or uncompressed always work; the other containers and codecs (Matroska, WebM, QuickTime, Ogg, AV1, VP9, ProRes...) need an ffmpeg.exe in the PATH. Quality (lossless to lowest, or constant bitrate), speed and keyframe interval.
> H.265 needs Windows' HEVC Video Extensions.
@see render-output

## Color management {#color-management}
@tags aces agx filmic khronos pbr neutral raw standard look contrast punchy exposure gamma tonemap ocio
Render tab > Color Management (also in the result window):
- View Transform: AgX (the default of Blender 4+ and of new scenes), Filmic, Khronos PBR Neutral, Standard, Raw, Filmic Log, False Color, ACES 1.3 and ACES 2.0. They are Blender's (the LUTs of its OCIO config), with the same result. The two ACES views are the official ACES output transforms for an sRGB monitor, as in Blender 5: they have no looks, and very saturated colors may differ from Blender by up to 3 levels of 255.
- Look: AgX's contrasts (Punchy, Greyscale, Very High... Very Low Contrast, Base Contrast) or Filmic's (for the other views).
- Exposure (in stops, before the view) and Gamma (after it).
Changing the view does not render again: it only redoes the shown image.
@see render-settings rendered-viewport

## Compositing {#compositor}
@tags compositing compositor post render post processing nodes viewer backdrop file output
The Compositing tab is Blender's post render: the rendered image goes through the scene's node tree (Render Layers > ... > Group Output) before it is shown and saved.
- Open the Compositing tab (a large Compositor, the Timeline, the Image Editor with the Viewer and the Properties) and click Use Nodes: the default tree appears, Render Layers linked to the Group Output and to a Viewer.
- {key:RENDER_IMAGE} renders and composites; {key:RENDER_ANIMATION} saves every frame composited (and the File Output nodes save their images). Properties > Output > Post Processing > Compositing turns it on and off.
- Changing a value recomputes only what depends on it (each node keeps its result), without rendering again; the last evaluation's time is in the header.
- The Compositor's backdrop and the Image Editor (Image > Compositor Viewer) show the Viewer node. Ctrl+Shift+click on a node links its output to the Viewer (again: the next output).
- Editing is the Shader Editor's: {key:NODE_ADD} adds (Input, Output, Color, Filter, Keying, Mask, Transform, Utilities...), Node Wrangler, F2 renames, N shows the active node's panel.
- Opening a .blend (4.2 to 5.x) brings the scene's compositing tree; the .tlend file keeps it.
@see compositor-nodes render-output color-management shader-editor

## Compositor nodes {#compositor-nodes}
@tags glare bloom fog glow streaks ghosts color balance lift gamma gain cdl defocus bokeh blur lens distortion vignette denoise keying chroma kuwahara pixelate dilate erode transform crop alpha over curves
Blender 5.x's compositor nodes, with the same names, inputs and results:
| Group | Nodes |
|---|---|
| Input | Render Layers (Image, Alpha, Depth, Normal, Albedo, Noisy, Vector), Image, RGB, Value, Bokeh Image |
| Output | Group Output, Composite, Viewer, File Output |
| Color | Mix, Alpha Over, RGB Curves, Color Balance (Lift/Gamma/Gain, ASC-CDL, white point), Hue/Saturation/Value, Bright/Contrast, Exposure, Gamma, Invert, Color Ramp, RGB to BW, Posterize, Set Alpha, Tonemap |
| Filter | Blur, Bokeh Blur, Defocus (by depth), Glare (Bloom, Fog Glow, Streaks, Ghosts, Simple Star, Sun Beams), Denoise (OIDN), Filter, Dilate/Erode, Kuwahara, Pixelate, Vector Blur |
| Keying and mask | Keying, Chroma Key, Ellipse Mask, Box Mask |
| Transform | Transform, Scale, Translate, Rotate, Crop, Flip, Lens Distortion |
| Utilities | Math, Separate/Combine Color, Z Combine, Switch, Split, Normalize, Map Range, Clamp |
- Vignette: Ellipse Mask + Blur, multiplied over the image.
- Vector Blur uses the render's vector pass when it has one; without it, the image passes through.
@see compositor

## Motion tracking {#motion-tracking}
@tags tracking camera tracker match move solver clip movie video marker klt solve reconstruction floor orientation lens distortion focal syntheyes pftrack 3dequalizer stabilization object
The Movie Clip Editor ({key:AREA_TYPE_CLIP}, Motion Tracking tab) tracks a video and recreates its camera, like Blender's Movie Clip Editor, so the 3D blends with the footage.
- Clip > Open Clip ({key:CLIP_OPEN}): a video (MP4, MOV, MKV, AVI...) or an image sequence. The scene takes the clip's frames, rate and resolution.
- **Everything automatic** (in the header): tracks, solves the camera, finds the floor, sets up the scene (camera, clip as background, keys), adds the floor plane (shadow catcher), reconstructs the environment, estimates the light and prepares the compositing. It runs in the background: the program stays free, the header and the corner notice show the step and the progress, and Cancel stops it. The result enters the scene at once (one undo step). Automatic tracking, Solve and Reconstruct Scene run in the background too.
- Manual trackers: Ctrl+click adds a tracker, click selects (Shift adds), dragging moves the marker (a keyframe on that frame), dragging on empty space or {key:CLIP_BOX_SELECT} is a box selection. {key:CLIP_TRACK_FORWARD} / {key:CLIP_TRACK_BACKWARD} track the selection, {key:CLIP_TRACK_STEP_FWD} / {key:CLIP_TRACK_STEP_BACK} one frame, {key:CLIP_CLEAR_AFTER} / {key:CLIP_CLEAR_BEFORE} clear the path, {key:CLIP_JOIN} joins, {key:CLIP_HIDE} hides, {key:CLIP_LOCK} locks, {key:CLIP_DELETE} deletes.
- Automatic tracking: detects good corners (Shi-Tomasi) spread over the frame and tracks the whole clip with the affine model, refilling lost ones and tracking later-born ones backwards.
- **Dense tracking** (Track tab, next to Automatic tracking): instead of the pattern trackers, thousands of small points (about 1,500 alive on a grid) tracked frame to frame as in RealScan: each point goes forward and back (it is dropped when it does not come back within 0.35 px) and is checked against an anchor (the pattern of an earlier frame), which takes the drift out. It gives a more accurate camera (on a synthetic video, from 0.16% to 0.09% of the path from the image alone); Solve takes longer with so many points.
- **Tracking Take (ARCore)** (Window > Tracking Take (ARCore)...): on Tlender Mobile, Open the camera (ARCore) shows the quality live (tracking, ARCore points, frames per second, motion blur, speed, brightness; green good, orange fair, red poor) and Record records the take in the RealScan's format: the H.264 video of ARCore's image, each frame's pose, lens and rolling shutter, the IMU, the depth (on phones that have it) and the planes. Send to the PC sends the take over Wi-Fi to the PC that is in Receive takes from the phone (same window, on the PC; it only accepts phones on the local network, shows the sender's IP, refuses takes above the Limit per take (8 GB by default) and stops receiving when the window closes). On the PC, Open as a clip (or Clip > Open Clip... and a take's tomada.json or video) sets the lens and the rolling shutter, and Solve starts from ARCore's poses: the camera comes out in meters, with the right gravity.
- **ARCore Scene** (the clip editor's Scene tab, on a clip opened from an ARCore take and solved): the floor ARCore found sets the world (the up axis, the origin and the meters: 1 unit = 1 meter); the floor, the walls and the tables become shadow catchers (ARCore Floor, ARCore Walls, ARCore Tables); and, when the take carries the light estimate (luz.bin, as the RealScan records it), an ARCore Sun with the main light's direction, color and strength and the world with ARCore's HDRI. In Reconstruction, ARCore Depth (on) builds the mesh from the take's depth, metric and dense where the footage has little texture. Everything Automatic uses the take's floor, planes and light by itself.
- The tracker: pyramidal Lucas-Kanade with Blender's motion models (Loc, Loc Scale, Loc Rot, Loc Rot Scale, Affine, Perspective), normalized correlation (stops below the minimum) and a prepass for large motions.
- Solve ({key:CLIP_SOLVE}): incremental reconstruction (essential matrix, triangulation, bundle adjustment) refining the focal length and radial distortion; with an unknown focal length (0 mm) the solver searches it. A still camera that rotates (tripod) is detected. Each tracker's dot is its 3D point reprojected: green under 0.5 px, cyan under 1, orange under 2 and red above (the tracker's error). Trackers that drift leave the solution by themselves. The solver starts from a pair of frames and grows frame by frame backward and forward until it covers the whole clip; the frames it can't solve (few trackers, or trackers that don't reach the solved part) show in Solve as "Unsolved frames" with the reason, and the camera holds still there.
- A camera that stands still or only turns: the solver goes into tripod mode (no parallax: the points have no depth) and says so in the message and in Solve, with the turn. If it turns less than 5°, or the parallax is too weak for the focal length (the focal sweep gives almost the same error for every one), the focal length is not estimated: the clip keeps the one it had (the one entered in Camera; unknown stays unknown, and the solver uses 35 mm as a guess). Enter the phone's or the lens's focal length in Camera, or film moving the camera.
- Rolling shutter and lens (as in the RealScan): a phone reads its sensor line by line, and with the camera turning each line sees the scene at its own moment. The solver uses the clip's read-out time (Camera > rolling shutter, which comes from the RealScan) on each point, at the line it landed on; without one, the solver tries times from 8 to 33 ms in the four reading directions (a phone held sideways: top to bottom; upright: the video's columns) and keeps the one that fits clearly better, written into the clip and said in the message (the render uses the same one, see the footage's rolling shutter). With the Brown lens, the solver uses the clip's tangential distortion p1 p2 on each point (and refines k1 k2 k3); p1 p2 stay as they are, since from the image alone they get mixed up with the focal length.
- Solution quality (as in the RealScan): the error-per-frame graph sits under the clip (View > Error graph), a bar per solved frame, green under 0.5 px, cyan under 1, orange under 2 and red above, with the 0.5 px line; frames with no camera have a red tick and excluded ones a dark red background. Click or drag on it to go to the frame; Shift+drag marks the In-Out stretch. The 3D points reprojected on the clip use the same colors. In Solve > Solution quality: the worst frame, how many go over 0.5 px, In and Out (or In at frame / Out at frame), **Exclude In-Out stretch** (the frames stay out of the solution and the camera goes through them interpolated; solve again), Include In-Out stretch, Include all frames, and **Exclude points above the limit** (hides the trackers with a mean error above N px and solves again; {key:CLIP_REVEAL} shows them). The excluded stretches are saved in the file.
- Objects: in Solve > Objects, a new object gets its own trackers and solves its motion as seen by the camera.
- Orientation: Automatic (as in Blender, Z up and the floor on the XY plane: the up comes from what is horizontal in the footage, the camera's right and its path, and the first camera looks ahead, along +Y; the floor, when it has points, gives the origin and the height, with the camera at 1.6 m), or Floor (3+ selected trackers), Origin, X / Y axis.
- The camera set up shows the video as its background image without the lens distortion (Background Images > Undistorted), on the right frame, and also in the Rendered view (In Rendered): sharp at the view's resolution, behind the render where there are only shadow catchers or nothing, after the upscaler and the denoiser.
- The panel's Scene tab ({key:CLIP_SIDEBAR}): Set Up Scene, Floor Plane, Reconstruct Scene (a dense mesh of the surfaces with the video's colors; see below), Footage Light (sun from the shadows' direction, sky as an HDRI, grain, blur and color balance) and Compositing.
- Reconstruction (Scene tab > Reconstruction): depth maps on keyframes spread over the solve, each compared with neighbors picked among all the solved frames (a few degrees of baseline), by a plane sweep with normalized correlation and semi-global aggregation (smooth parts take the depth around them); only the depths other maps confirm stay (the dense cloud), fused in a distance grid (TSDF) with the small holes closed, the surface extracted, the loose pieces removed and the colors blended from the views that see each point. Quality (Draft, Medium, High, Maximum) fills Keyframes (density), Depth Map Width, Depth Planes, Neighbors and Mesh Resolution; Smoothing, Fill Holes, Noise Cleanup, Confirming Views and Correlation Min tune the rest.
@see render-layers compositor

## Render layers {#render-layers}
@tags view layer render layer holdout shadow catcher shadow only characters only occlusion ao passes compositing tracking
Render layers (the Clip Editor's Scene tab, or the tracking compositing tree) split the render: Everything, Objects Only (the characters without the floor), Shadow Only (the shadow they cast on the floor) and Occlusion.
- Object > Visibility: Shadow Catcher (only receives shadows: the video's floor) and Holdout (cuts a hole in the render, what is in front in the video).
- The passes go to the compositor's Render Layers node: Object Matte, Catcher Matte, Shadow and AO.
- The Merge with Clip node (Clip category) puts the render over the footage: distorts it by the clip's lens, adds the footage's blur and grain, matches the color and darkens the footage by the shadow. The Movie Clip, Movie Distortion and Stabilize 2D nodes are there too.
@see motion-tracking compositor-nodes
## Cutout on Camera {#keyplane}
@tags image plane cutout key footage camera tracking light shadow reflection floor area spline matte compositing card pbr albedo normal roughness metallic moge marigold
The rotoscoping's cutout (the pins, see Automatic rotoscoping) becomes a physical plane in front of the tracking camera: the filmed person enters the 3D scene, the 3D light lights them, they cast and receive shadows, show in reflections, and the 3D objects pass in front of or behind them by their distance.
- Clip Editor > Scene tab > **Cutout on Camera** (or Solve > Cutout -> Plane on Camera): pick the mask and the layer (All layers: the whole mask) and click Cutout -> Plane on Camera. The plane is fixed to the tracking camera (its child), fills the frame and shows the video of the mask's clip frame by frame, without the lens distortion (like the camera's background), with the mask's alpha.
- **Distance**: from the camera to the person; whatever is closer passes in front of them. The first distance comes from the floor: where the cutout's lowest point (the foot) touches the tracking floor (z = 0); **Distance from the Floor** measures it again at the current frame.
- **Shading**: Lit (Principled: the 3D light lights the footage, which already has the place's light) or Footage Colors (shadeless: the camera and the reflections see the video's colors, the light doesn't count twice). **Receives Shadows** (Footage Colors): the 3D objects' shadows darken the video. **Casts Shadows**: the person's silhouette casts a shadow on the 3D objects and the floor.
- **Areas fixed in the scene**: Add Floor Area makes a closed curve on the floor (where the camera sees it) that adds to the plane's alpha, so the video's floor shows too. The curve stays put in the world and is projected by the solved camera at each frame; edit its points in the 3D viewport (Tab) and use Snap Area to Floor to put them back at z = 0. The areas don't render.
- The plane's video is the material's image "keyplane:<object>" (Image Texture); the Material Output has the Emission property (Lights the Scene, Only Seen, Only Seen, with Shadows), which any material can use.
- **PBR maps** (Lit by the Scene): the cutout becomes a real material, with Albedo (the color without the footage's light), Normal (the surface's facing at each pixel), Roughness and Metallic. In PBR maps pick the engines: Normal = MoGe-2 (downloaded in Preferences > AI > Key Models; also on the phone) or Own (the silhouette inflated); Materials (the albedo and the material) = Marigold (PC only: run tools/fetch_marigold.ps1, which downloads the official weights and exports them, and install the folder in Preferences > AI) or Own (the image divided by the light estimated on the normals, with constant Roughness and Metallic). Marigold's metallic is optional (Marigold Metallic): it takes glossy plastic for metal, so the default is the Metallic value. Choose the Folder, the range (Start, End, Every N frames: the ones between use the last one's maps) and click Make PBR Maps: each frame writes f<frame>_albedo/_normal/_roughness/_metallic.png (16 bits; Also in EXR) and the plane switches to Lit by the Scene (PBR Maps), a Principled with the maps (the normal through a Normal Map, with the Normal Strength) and the mask's alpha, which the 3D lights light again.
- The .tlend file keeps the plane and the areas (v104) and the PBR maps' folder (v105).
@see roto-auto motion-tracking render-layers
## Rotoscoping {#rotoscoping}
@tags roto rotoscoping mask spline bezier b-spline feather layer blend keyframe shape point planar track mocha silhouette nuke roto brush homography clip movie corner pin
The Rotoscoping editor (Rotoscoping workspace) draws masks over a clip: pick a movie, an image sequence or an image in the header (Open), and the mask follows the timeline's frame. The masks are Blender's (Mask), with what Silhouette, Mocha and Nuke's Roto add. {key:ROTO_SIDEBAR} opens the side panel (Cut, Mask, Shape and Track tabs; it opens on Cut).
- Tools (left toolbar): Select ({key:ROTO_TOOL_SELECT}), Draw Bézier ({key:ROTO_TOOL_BEZIER}: clicks add points, dragging pulls the handles, clicking the first point closes the shape, Enter or right click ends it open), Draw B-spline ({key:ROTO_TOOL_BSPLINE}: control points of a smooth curve), Feather ({key:ROTO_TOOL_FEATHER}: drag from a point outwards or inwards) and Automatic ({key:ROTO_TOOL_AUTO}).
- Select: click a point (Shift adds), drag to move; dragging on the empty canvas makes a box (Shift adds, Ctrl removes; {key:ROTO_BOX_SELECT}); Ctrl+click on a shape inserts a point without changing the curve, away from it adds a point to the active shape; Shift+drag on a selected point sets its feather (as in Blender). The selected points show their handles: dragging a handle makes it Aligned.
- {key:ROTO_GRAB} / {key:ROTO_ROTATE} / {key:ROTO_SCALE} transform the selection (click or Enter confirms, right click or Esc cancels); {key:ROTO_FEATHER_SCALE} scales the feather; {key:ROTO_DELETE} deletes; {key:ROTO_CYCLIC} closes or opens the shape; {key:ROTO_HANDLE_TYPE} sets the handle type (Free, Auto, Vector, Aligned); {key:ROTO_SELECT_ALL} / {key:ROTO_DESELECT_ALL} / {key:ROTO_SELECT_INVERT} / {key:ROTO_SELECT_LINKED} select.
- Variable feather: every point has its own width (positive softens outwards, negative inwards), interpolated smoothly along the curve; the layer's Falloff (Smooth, Sphere, Root, Inverse Square, Sharp, Linear, Constant) shapes the gradient.
- Animation: {key:ROTO_KEY_SHAPE} keys the shape (every point of the active layer), {key:ROTO_KEY_POINTS} only the selected points, {key:ROTO_KEY_CLEAR} removes the key. An animated point keys itself when edited. Keys interpolate smoothly (Catmull-Rom); the footer shows the layer's keyframes, the tracked frames (blue) and the automatic mattes (green), and dragging on it changes the frame.
- Layers (Mask tab): shapes or automatic, with opacity, blend (Merge Add, Merge Subtract, Add, Subtract, Lighten, Darken, Multiply, Replace, Difference, as in Blender), Invert, Holes (the layer's overlapping shapes cut a hole), color, shown in the view and in the render, lock.
- Display ({key:ROTO_OVERLAY}): the outlines only, the outlines with the colored mask over them, or the mask in black and white.
- Planar tracking (Track menu, Track tab): {key:ROTO_TRACK_FWD} follows forward the plane inside the active layer's shapes (like Mocha), {key:ROTO_TRACK_BACK} backward, {key:ROTO_TRACK_STEP} one frame. Every frame gets a homography (perspective, rotation, scale, position) and the layer's shapes go along; changing light and partial occlusions are tolerated, and every frame is checked against the reference frame so it doesn't drift. Fix the shape on a frame and track again from there. Reference Here moves the frame the shapes are stored in without moving them.
- Compositing: the Mask node (Add > Mask in the Compositor) picks the mask and rasterizes it at the render size (or a fixed size), with feather and motion blur (samples and shutter). Link an Image node with the clip and use Set Alpha or Mix with the mask as the factor.
- Export (Cut > Use the cut, or Mask tab > Export; Choose the folder... opens the browser; the default is the RGBA cutout as 16-bit PNG): the mask as 8 or 16-bit PNG or OpenEXR (float), one file per frame of the mask's range (# becomes the frame number).
- The .tlend file keeps the masks (v81); the automatic mattes go to a .tlroto file beside it.
@see roto-auto compositor-nodes

## Automatic rotoscoping {#roto-auto}
@tags automatic roto brush segmentation grabcut propagate optical flow matting hair sam magic wand object select cutout key pin pins trimap vitmatte alpha no green screen
The Cut with pins tool ({key:ROTO_TOOL_AUTO}, the editor's default) cuts out an object by itself, like After Effects' Roto Brush:
- **Cut** (the side panel opens on it) takes five steps, each marked when done, and the line at the top of the view says the next one: 1. **Video**: Open video... (makes the mask, the automatic layer and picks the pins); 2. **Mark the object**: click the object (the right button marks the background or removes the pin under the mouse; Object / Background picks what a click marks, on the phone also on the toolbar), Pin size, Clear this frame's pins; a new box replaces only the box, the pins stay; 3. **Propagate through the video** (<< and >>, with how many frames are cut); 4. **Quality**: Fast (only the segmentation and the soft edge), Good (the fine edge with ViTMatte-S, the default) or Best (with ViTMatte-B); when the model is missing, the warning says which, with Download and Use Fast; 5. **Use the cut**: Export the cutout and the Cutout in the camera (the plane held by the camera, the same panel as the Clip Editor's). Advanced holds the segmentation, the fine edge and the settings; Shape from the cut converts into an animated shape.
- Drag a box around the object: the frame's matte is computed at once (in an automatic layer, made when missing). Click on the object to add a part that was left out; Ctrl+click (or Alt+click) marks the background. Clicks alone, without the box, work too.
- {key:ROTO_AUTO_FWD} propagates the matte forward to the end of the mask's range, {key:ROTO_AUTO_BACK} backward; the progress bar can cancel (Esc). Fix a frame with more clicks and propagate again from there.
- How it works (no model download): GrabCut with a graph cut (color models of the object and of the background) at a working resolution and again at full resolution near the edge; the edge becomes a soft alpha through an image-guided filter (hair, fur, blur); from frame to frame, optical flow carries the matte and a graph cut in a band around it finds the new edge.
- With SAM 2 (Meta, a video segmentation model) installed, it does the segmentation and the propagation: it follows the object through the memory of the previous frames (shape, color, what the object is), goes through occlusions (the frame where the object disappears stays empty and it comes back when the object reappears) and the edge goes through the same soft-edge filter. A later frame with a new box or clicks becomes another reference (a correction). It runs on the GPU (DirectML, any DirectX 12 card) or on the CPU; it loads once (a few seconds).
- Cut > Advanced > Segmentation: Auto (SAM 2 when installed, else the own path), SAM 2 or Own. The line below says the model and where it runs, or what is missing. The files (ONNX Runtime, DirectML and the model, ~220 MB) come from the tools/fetch_sam2.ps1 script and sit in the sam2 folder next to the program.
- Cut > Advanced (the own path's fields only show when it runs): working resolution, iterations, edge smoothness, the previous frame's weight, the search and refine bands, the soft edges' radius and detail.
- **Pins** (the key without a green screen): each click is a circle that includes everything inside it (right button or Ctrl+click: excludes, the background; on the phone, Object / Background on the toolbar); the whole circle counts, not only its center. Ctrl+mouse wheel changes the radius (of the pin under the mouse, or of the next ones; also in Pin Radius), dragging a pin moves it and Shift+click deletes it; the frame is computed again at once.
- **Fine edge** (Cut > Quality; Advanced > Fine edge): after the segmentation, an uncertainty band (a trimap) around the edge, narrow on a clean edge and wide where there is hair, fur or where the segmentation was unsure, and inside it the continuous alpha, kept in 16 bits. Automatic uses ViTMatte (a matting network, Apache 2.0) when installed, else the own path (the object's and the background's colors carried into the band and the guided filter); Off keeps the soft edge of before. ViTMatte (~100 MB; B, the high quality one, ~370 MB) is downloaded by the tab's button or in Preferences > AI > Key Models, only from the official source and checked by its SHA-256; on the phone the key uses the own path. In Quality: the band's width and the detail's reach.
- Convert to Animated Shape turns the mattes into a Bézier shape keyed at every frame (the points matched from frame to frame), to adjust by hand like any shape.
@see rotoscoping

# Rigging {#rigging}
Armatures, weights and constraints: everything a character needs to move.

## Armatures {#armatures}
@tags armature skeleton bones add rig
{key:ADD_MENU} > Armature creates an armature with one bone at the 3D cursor. An armature is an object with bones; each bone has a head, a tail and a roll.
In Object Mode, the armature's Data tab has: pose or rest position, display as Octahedral, Stick or B-Bone, names, axes, "In Front" and the Bone Collections.
@see bones-edit pose-mode skinning

## Editing bones {#bones-edit}
@tags extrude bone edit mode armature connected roll
With the armature active, {key:TOGGLE_EDIT} enters its Edit Mode:
| Shortcut | Action |
|---|---|
| {key:EXTRUDE} | Extrudes a new bone from the selected tail. |
| {key:ADD_MENU} | Adds a bone at the cursor. |
| {key:DELETE} | Deletes the selected bones. |
| {key:BONE_PARENT_SET} | Sets the parent bone (connected or keeping the offset). |
| {key:BONE_PARENT_CLEAR} | Clears the parent bone. |
| {key:GRAB} / {key:ROTATE} / {key:SCALE} | Moves joints; rotating spins the roll. |
Use names ending in .L and .R (Arm.L, Arm.R): the mirror tools (paste flipped, select mirror) use these names. Renaming a bone renames the vertex groups and constraints that use it.
@see armatures pose-mode mirror

## Skinning {#skinning}
@tags automatic weights deform mesh ctrl p armature modifier envelope
To make the mesh follow the armature: select the mesh, then the armature (active), and press {key:PARENT_SET} > Armature Deform:
- With Empty Groups: one group per bone, without weights.
- With Envelope Weights: from each bone's envelope.
- With Automatic Weights: Blender's "heat" method. Loose pieces (eyes, buttons) go to the nearest bone and the weights add up to 1 on each vertex.
On big meshes automatic weights run in the background: a notice in the bottom right corner shows the progress and can cancel. The mesh gets the Armature modifier (Modifiers tab).
If the mesh is active instead of the armature, the deform entries show disabled with a line about the order. If the automatic weights fail, the status bar says why (no bone with Deform, mesh without vertices).
@see weight-paint vertex-groups parenting rig-performance

## Vertex groups {#vertex-groups}
@tags vertex group weight assign remove
Data tab > Vertex Groups of a mesh. Each deforming bone uses the group with its name.
- Search by name, double-click to rename, a menu to remove vertices and delete all groups.
- In Edit Mode: Assign and Remove (the selected vertices, with the chosen weight), Select and Deselect.
- Each group's vertex count shows in the list.
@see weight-paint skinning

## Weight Paint {#weight-paint}
@tags weight paint brush weight influence
With the deformed mesh active, {key:MODE_POSE_TOGGLE} opens the mode pie (Weight Paint). Colors go from blue (0) to red (1).
- Drag to paint on the active group. Brush modes: Mix, Add, Subtract and Blur.
- {key:BRUSH_RADIUS} changes the radius and {key:BRUSH_STRENGTH} the strength (move the mouse and click).
- Ctrl + click on a bone selects the bone and its group.
- Ctrl + right-click samples the weight from the surface.
- Auto Normalize keeps the sum at 1 between deforming bones; Front Faces Only paints only vertices facing the view.
- Weights (in the header): Limit Total leaves each vertex with its largest weights (up to the limit, 4 by default) and Normalize All makes the weights sum to 1; turn on Deform Bone Groups Only to leave the other groups alone.
The deformation updates at once: paint with the character posed to see the result.
- Weights menu (in the view's header, next to View), like Blender's, on the active group: Normalize All, Normalize (the largest weight becomes 1), Mirror (to the other side of X, in the group of the mirrored name .L / .R), Invert, Clean (removes the weights up to the limit), Quantize, Levels (offset and gain), Smooth, Limit Total, Set Weight (the brush's on every vertex) and Automatic Weights from Bones. Each item is one undo step; the same commands exist by name (`paint.weight_normalize`, `paint.weight_mirror`...).
@see vertex-groups pose-mode

## Lip Sync {#lip-sync}
@tags lip sync speech voice viseme phoneme dubbing mouth script portuguese
Data tab of the face mesh > Lip Sync. The recorded line and its text become keys on the mouth's shape keys. It is the program's one lip sync engine and it works in Brazilian Portuguese.
- Speech Sound: the line's audio file (up to 2 minutes; one line at a time gives the best result). The Line's Text: what is said, as in the script. Write numbers in words; commas and periods mark the pauses.
- Start Frame: the scene's frame where the sound starts (the same as the sound strip in the sequencer). Strength scales the opening.
- Make the Visemes' Keys: the text becomes phonemes by the rules of pronunciation, the phonemes are placed on the sound (the program measures the sound every 10 ms and finds where each phoneme fits, learning from the recording itself) and each phoneme becomes its mouth shape (viseme).
- The keys are ordinary keyframes on the shape key values, on the active animation layer: they show in the Dope Sheet and the Graph Editor and can be moved, deleted and adjusted like any animation.
- On which shape keys: the mesh's viseme keys, when there are any (viseme_PP, viseme_FF, viseme_DD, viseme_kk, viseme_CH, viseme_SS, viseme_nn, viseme_RR, viseme_aa, viseme_E, viseme_ih, viseme_oh, viseme_ou); else the face's ARKit shapes (jawOpen, mouthPucker, mouthFunnel...), each viseme as a mix of them; with neither, the viseme keys are made empty for you to shape each mouth, and the keys are already on them.
- Lips that must close (p, b, m, f, v) are already closed when the sound starts; vowels open more when the voice is louder.
The alignment was measured against the times of a synthetic Windows voice in Portuguese (mean error of 33 ms at the start of each phoneme); with a recorded voice, noise or background music the error may be larger.
@see shape-keys pose-correctives

## Live Capture {#live-capture}
@tags live capture mocap face body vmc osc arkit 52 shapes webcam phone tracker take record latency retarget
Window > Live Capture... Receives the VMC protocol (OSC messages over UDP), what face and body trackers send: VSeeFace, XR Animator, Warudo and the phone apps that speak VMC. The face comes as the 52 ARKit shapes (jawOpen, eyeBlinkLeft...) and the body as humanoid bones.
- UDP Port (39539, VMC's usual one) and Connect: only then is the port opened. In the tracker, send to this computer's IP and that port. Disconnect closes the port.
- With the first packet that has a body, the object "Live Capture" appears: the sender's skeleton, in the T pose, with a character definition.
- Character (body): a skeleton with a character definition (Pose and Motion); it follows live through the retarget by roles. Face: a mesh with shape keys named as ARKit's; the values follow live.
- Record keeps every frame that arrives; Stop and Create Keys makes ordinary keys on a new animation layer, from the current frame: on the source skeleton, on the character and on the face's shape keys. Undo goes back.
- The delay shown is Tlender's part, from the packet's arrival to the pose; the tracker's and the network's delay are not in it.
- Tlender does not track the webcam image by itself: use a tracker that sends VMC.
@see lip-sync retarget

## Correctives by Pose {#pose-correctives}
@tags corrective pose shape key pose interpolator rbf sculpt in pose elbow shoulder
Data tab of a mesh > Correctives by Pose. A corrective is a shape key that fixes the deformation in one pose (the elbow that thins, the shoulder that caves in) and should be on only in that pose.
- Sculpting in the pose: pose the character and, in Object Mode with its mesh active, use Copy to Sculpt in the Pose. The copy (name.pose) is the mesh as it is now, with the pose, the shape keys and the modifiers applied. Sculpt or edit on it how the pose should look, without making or deleting vertices.
- Apply as Corrective: select the sculpted copy, the character last (active), still in the same pose. The difference becomes a shape key of the character. As the key acts before the Armature modifier, the program undoes the pose's deformation at each vertex: with the key at 1 in that pose the mesh equals the sculpted one (also with Preserve Volume).
- Pose Interpolator: links keys to poses. New Pose Interpolator, then Add the Active Bone for each bone whose rotation defines the pose (the forearm for the elbow; up to 8 bones). Neutral Pose keeps the pose where nothing should be on (the rest pose). Pose of the Active Key keeps the pose as it is now for the active shape key.
- At every frame the program compares the rotation of those bones with the stored poses (radial basis functions): each key is 1 at its pose and 0 at the others, and passes smoothly between them. Bending the other way or about another axis does not turn the corrective on.
- Radius: how far around the pose the key stays on. The number next to each pose is its value now. The arrow updates the pose with the bones as they are.
- If the character already has an interpolator with bones, Apply as Corrective stores the pose for the new key (and makes the neutral rest pose, when there is none).
The interpolator writes the value of the keys it controls; keys outside it keep their own keyframes and drivers.
@see shape-keys weight-layers

## Weight Layers {#weight-layers}
@tags weight layers skin layers skinning lock group transfer weights copy weights voxel bind geodesic mirror
Data tab of a mesh > Weight Layers. With nothing turned on, the weights work as always.
- Use Layers: the current weights become the Base layer. Each layer has its own weights, a switch, an opacity and an optional mask. The upper layers cover the lower ones where they have weight: a layer with weight 1 on a vertex takes the whole vertex; with weight 0.4, 0.6 is left for the layers below; with no weight, the layer below shows. The vertex groups always hold the result (what deforms, what goes to the file and to the exporters).
- The list shows the top layer first. Click to pick the active layer, double-click to rename; next to it, the opacity. The buttons make an empty layer above the active one, remove, duplicate and move.
- The Weight Paint brush and the whole Weights menu (Mirror, Smooth, Normalize, Clean, Levels, Limit Total, Automatic Weights) act on the active layer. Mirror on a layer makes the other side's group in it, leaving the other layers alone.
- Mask of the active layer: From the Active Group (the layer only acts where that group has weight), From the Selection (only on the selected vertices) or No Mask. A layer with a mask shows [M] in the list.
- Turning Use Layers off flattens everything: the layers go and the groups keep the result.
- Lock group (the padlock next to the Vertex Groups list): the brush and the weight tools leave a locked group alone; with Auto Normalize, the other groups only fill what the locked one leaves.
- Transfer from the Other Mesh: with two meshes selected, the other one's weights come to the active one by the closest point of its surface, with the groups matched by name (missing ones are created). Use it to take the weights of a body to its clothes or to another resolution of the mesh.
- Copy Vertex and Paste on Selected (Edit Mode): with a single vertex selected, Copy keeps its weights; Paste gives those weights to the selected vertices.
- Voxel Bind from Bones (also in Weights, in the Weight Paint header, and in Set Parent > With Voxel Bind): redoes the weights by measuring the distance from each bone through the inside of the mesh, in a voxel grid. A bone does not reach a surface it only sees across empty space: the other leg, an arm resting against the body. Voxel Resolution (64 by default; more voxels tell closer parts apart), Falloff and Max Influences. On an open mesh only the shell is used.
If the mesh gains or loses vertices (Edit Mode), the groups follow as always and the layers are rebuilt as a single Base layer with the result.
@see vertex-groups weight-paint

## Vertex Paint {#vertex-paint}
@tags vertex paint color attribute vertex colors brush painting
With a mesh active, {key:MODE_POSE_TOGGLE} opens the mode pie (Vertex Paint). The brush paints the mesh's active color attribute (Properties > Mesh Data > Color Attributes); without one, the mode makes "Color", white on the corners.
- Tools: Draw (blend modes Mix, Add, Subtract, Multiply, Lighten, Darken, Erase Alpha, Add Alpha), Blur, Average and Smear.
- {key:BRUSH_RADIUS} changes the radius and {key:BRUSH_STRENGTH} the strength; {key:PAINT_SAMPLE} or Ctrl + right-click samples the color from the surface; {key:VPAINT_SET_COLOR} fills everything with the color.
- Front Faces Only paints only what faces the view; Face Mask paints only the faces selected in Edit Mode; Accumulate adds up the dabs of one stroke.
- The colors reach the materials through the Color Attribute node (empty: the active attribute) and show in Solid > Color > Attribute, Material Preview and the render. The modifiers (Mirror, Subdivision, Solidify...) carry the colors along.
- The color attributes of .blend files (painted in Blender's Vertex Paint) come in on import.
@see viewport-shading modifiers blend-materials

## Pose Mode {#pose-mode}
@tags pose bones animate rotate posing
With the armature active, {key:MODE_POSE_TOGGLE} opens the mode pie with Pose Mode; in Pose Mode it goes back to Object Mode (in Edit Mode, {key:TOGGLE_EDIT} goes back to Pose).
- Click selects bones; the bones' wires show through the mesh.
- {key:GRAB}, {key:ROTATE}, {key:SCALE}: only bones without a selected ancestor transform.
- {key:CLEAR_LOCATION} / {key:CLEAR_ROTATION} / {key:CLEAR_SCALE} return to rest.
- {key:POSE_INSERT_KEY} inserts keyframes, {key:POSE_DELETE_KEY} removes them, {key:POSE_KEY_MENU} opens the keying menu.
- Transform Locks (Bone tab) keep an axis from changing.
@see keyframes pose-tools bone-constraints bone-display mirror mesh-pick

## Bone constraints {#bone-constraints}
@tags constraint ik copy limit damped track stretch pole chain child of armature transformation action volume distance space
Bone Constraints tab (in Pose Mode, for the active bone) > Add Bone Constraint:
| Constraint | What it does |
|---|---|
| Inverse Kinematics | The chain (Chain Length, default 2) reaches the target; Pole Target and Pole Angle orient the knee or elbow. |
| Spline IK | The chain follows a curve through the control bones (spine, neck, tail). |
| Copy Location / Rotation / Scale / Transforms | Copies from the target, per axis, with optional offset. |
| Child Of | The target becomes a parent: Set Inverse keeps the bone where it is and from then on it follows the target (space switching). Location, rotation and scale channels can be picked. |
| Armature | Several parent bones with weights (the mean of their deformations, as for a vertex). |
| Transformation | Maps a range of a target channel (location, rotation or scale) onto a range of an owner channel. |
| Action | A target channel picks a frame of an action, whose pose mixes into the bone's. |
| Damped Track / Track To / Locked Track | Points an axis at the target (Track To with an up axis; Locked Track turns only about the locked axis). |
| Stretch To | Points at the target and stretches to it, preserving volume. |
| Limit Location / Rotation / Scale | Limits per axis (they start with no limits; turn on each axis). |
| Limit Distance | Keeps the owner inside, outside or on the surface of a sphere around the target. |
| Maintain Volume | The other two axes scale against the free axis. |
- The target can be a bone of this armature, of another armature, or an object (Target Object).
- Owner Space and Target Space, as in Blender: World, Pose, Local with Parent and Local. The new constraints start with Blender's defaults; the limits start in Local.
- Each constraint has an Influence (with a keyframe button, and it can have a driver), can be disabled and reordered.
- Inverse Kinematics has two solvers: Standard, Blender's (the default, and what .blend files import as: the pole turns the chain so the root bone's X/Z axes, by the Pole Angle, face it; Iterations 500; Position and Rotation with weights), and FABRIK, Tlender's older one (pole by the chain's bend; older files open with it). With Standard, the Bone tab > Inverse Kinematics of each chain bone has Lock IK per axis, Stiffness, Limit (minimum and maximum) and IK Stretch (a bone stretches only with Stretch on in the constraint and IK Stretch above zero), as in Blender. A perfectly straight chain does not bend without a pole (as in Blender).
- The stack works like the modifier stack: Add Bone Constraint opens the grouped menu of Blender (Transform, Tracking, Relationship, with search); each panel has the arrow, the type icon, the editable name, the eye (enable/disable), the menu (Apply, Duplicate, Copy, Copy to Selected, Move to First/Last, Remove), the X and the dotted grip on the right to drag the panel to another place in the stack. Influence is at the bottom of the panel, as in Blender, and the header turns red when the target is missing.
- With the mouse over a panel: {key:MOD_APPLY} applies (the effect goes into the bone channels and the constraint is removed), {key:PROPS_CON_DUPLICATE} duplicates, {key:MOD_DELETE} removes, {key:MOD_COPY} copies and {key:MOD_PASTE} pastes (on another bone or object).
@see ik-fk object-constraints spline-ik drivers rig-evaluation pose-mode

## Object constraints {#object-constraints}
@tags constraint object child of space switching copy track limit
Object Constraints tab (the icon below Modifiers) > Add Object Constraint: the bone constraint types that work on whole objects (Child Of, Copy, Transformation, Action, Track To, Locked Track, Damped Track, Stretch To, the limits, Limit Distance and Maintain Volume).
- The target is an object or a bone of an armature (pick the armature in Target Object, then the bone).
- Spaces: World or Local (relative to the parent).
- A prop that changes hands: Child Of the right hand and Child Of the left, switching the influences with keyframes or drivers, and Set Inverse at each switch.
- The panels are the same as the bone constraints: the grouped Add menu, the eye, the menu (Apply, Duplicate, Copy, Copy to Selected, Move), X, dragging by the grip and the shortcuts over a panel. Copy to Selected copies to the selected objects.
@see bone-constraints parenting

## Spline IK {#spline-ik}
@tags spline ik curve spine neck tail controls twist volume
A constraint on the last bone of a chain (spine, neck, tail). Instead of a curve object, the curve is a Bezier through the heads of the control bones in the list (root to tip, up to 8).
- Chain Length: how many bones, from the tip up.
- Controls' Tangents and Twist: each control's Y axis sets the curve's direction, and turning a control about Y twists the chain gradually. Off, the curve goes smoothly through the controls, without twist.
- Y Scale Mode: Fit Curve (the bones stretch to cover the curve), None or Bone Original. Even Divisions splits the curve evenly.
- XZ Scale Mode: None, Bone Original, Inverse Scale or Volume Preservation (the bone thins when it stretches).
- The controls usually don't deform and are children of a root bone; the deform chain is their child or the root's.
@see bone-constraints rig-evaluation

## Custom properties {#custom-properties}
@tags custom property ik fk switch control animator
Named properties on objects and bones, like Blender's: Properties > Object (or Bone, in Pose Mode) > Custom Properties > New Property.
- Float, integer or boolean; default value, min/max (the value is clamped to them), soft min/max (the slider's range) and description (shown as the tooltip). The gear edits, the X removes.
- They are animatable: keyframes like any channel (with auto-keying, changing the value keys it).
- They are controls for the animator: a driver reads the property and moves a constraint's influence (IK/FK switch, space switching) or a channel.
- The viewport's sidebar ({key:SIDEBAR}) shows the properties of the bones selected in Pose Mode (and the object's), so the animator can use them without opening the tabs.
- The names con0, con1... belong to the constraints' influences.
@see drivers ik-fk keyframes

## Drivers {#drivers}
@tags driver variable property transform distance rotation corrective
A driver computes a channel's value from others, as in Blender (without Python). Right-click any animatable field (location, rotation, scale of objects and bones, constraint influence, Armature weight, custom property):
- Add Driver (all axes or one), Remove Driver, Open in the Drivers Editor.
- Copy As New Driver, then Paste Driver on another field: the second field follows the first.
- Driven fields turn purple.
- Typing # and an expression in the field (#frame, #frame/24, #sin(frame/10)) makes an expression driver on it (see Number fields and math).
The editor is in the Graph Editor, Drivers mode: the list on the left, and on the right the type (Average, Sum, Minimum, Maximum or Expression), the variables and the curve.
| Variable | Reads |
|---|---|
| Single Property | A channel or property of an object or bone (the value as keyed). |
| Transform Channel | Location, rotation (XYZ Euler, quaternion or swing and Y twist) or scale, in World, Transform (the channels), Local or Pose space. |
| Rotational Difference | The angle between the rotations of two targets. |
| Distance | The distance between two targets. |
Map Through the Curve: the driver's curve takes the variables' value (x) to the result (y); Ctrl+click adds points. Errors (a channel that doesn't exist, an invalid expression) show in red and the channel stays as it was.
@see driver-expressions custom-properties rig-evaluation

## Driver expressions {#driver-expressions}
@tags expression formula python operator function frame pi error
The Expression type takes Blender's "simple expressions", compiled once (no text is read on each frame):
- Numbers, the variables' names, frame (the current frame), pi, True and False.
- Operators with Python's precedence: ** (above unary minus: -2 ** 2 = -4), * / // %, + -, chained comparisons (a < b < c), not, and, or, and a if cond else b.
- Functions: min, max, abs, floor, ceil, trunc, int, round, sqrt, pow, exp, log, sin, cos, tan, asin, acos, atan, atan2, radians, degrees, fmod, sign, clamp(x, min, max), lerp(a, b, t) and smoothstep(a, b, x).
- The error shows the column: "Unknown variable 'x' (column 3)". A division by zero in the chosen branch is an error; in the other branch of an if it isn't (1 / x if x else 0 works).
@see drivers

## Evaluation order and cycles {#rig-evaluation}
@tags order evaluation dependency cycle circular performance graph
Objects, bones and drivers are evaluated in a single order, computed when the rig's structure changes (parents, targets, poles, chains, drivers) and kept. An IK or Spline IK chain is evaluated at once.
- Only what changed is evaluated again: moving a control re-evaluates it and what depends on it; when nothing moves, nothing is computed.
- Drivers that only read properties are evaluated first, in a batch.
- A dependency cycle (two bones following each other, drivers reading each other) doesn't freeze: it shows in red in the Bone Constraints tab, the Drivers Editor and the sidebar, and the cycle is cut.
@see bone-constraints drivers tips

## IK and FK {#ik-fk}
@tags ik fk switch visual apply
Bone tab > Pose Tools:
- IK to FK: the pose solved by the IK becomes the bones' channels and the IK turns off.
- FK to IK: the IK target moves to the chain's tip and the IK turns on.
- Apply Visual Transform: the pose with constraints becomes the channels of the selected bones.
To switch IK/FK in the middle of an animation, keyframe the constraint's Influence.
@see bone-constraints bake

## Bone display {#bone-display}
@tags color shape control collection hide bones custom widget rigify wireframe theme
- Bone tab > Viewport Display: Bone Color and, in Pose Mode, Pose Bone Color (as in Blender 4: one of the 20 themes or Custom, with the normal, select and active colors; outside Edit Mode the pose bone color wins over the bone's).
- Control Shape: Tlender's built-in shapes (circle, square, diamond, arrows...), with shape size and "Shape only".
- Custom shape (Blender's): Object picks a mesh or an empty drawn in place of the bone in Pose and Object Mode. The object is usually hidden and draws anyway (Rigify's widgets). Override Transform draws the shape at another bone's pose; Translation, Rotation and Scale offset it; "Scale to Bone Length" sizes the shape by the bone's length; Wireframe draws only the edges (else the faces solid with their outline); Wire Width thickens the lines.
- Edge-only meshes (loose edges) work as shapes and draw as wires.
- Shapes are used for clicking too: the bone is selected by its drawn shape (its lines and, for solid ones, its faces).
- Symmetrize uses the mirrored object (WGT-hand.L to WGT-hand.R) when it exists; renaming the object carries the shapes along and deleting it removes the shape from the bones.
- Bone Collections (armature Data tab): group bones and show or hide each collection.
- In Pose Mode: {key:POSE_HIDE} hides the selected, {key:POSE_HIDE_OTHERS} hides the others, {key:POSE_UNHIDE} shows all.
@see armatures picker bbones import-export

## Bendy Bones {#bbones}
@tags b-bone bbone bend segments curve ease handle spine arm twist mapping
A bone with more than 1 segment is a Bendy Bone (B-Bone): it bends along a Bézier from its head to its tail and the mesh deforms with it, segment by segment. It keeps spines, arms, tails and mouths smooth with few control bones.
- Bone tab > Bendy Bones: Segments (1 to 32), Display Size, Vertex Mapping (Straight or Curved, for strongly bent bones) and the shape.
- The shape has Curve In/Out X and Z, Roll In/Out, Scale In/Out (X and Z thicken, Y changes the segments' length), Ease In/Out and the Inherit End Roll and Scale Easing options.
- In Edit Mode these are the rest values; in Pose Mode they are the pose values, added to the rest ones (the scales multiply). The pose values take keyframes (Insert Shape Keyframe, or autokey).
- Handles: Automatic uses the connected parent (start) and the connected child (end), like a smooth chain. Absolute, Relative and Tangent use a chosen handle bone; "Use Scale" multiplies the scale and the ease by the handle's local scale.
- Armature > Display As B-Bone shows a box per segment, bent in the pose and in Edit Mode; clicking selects by the bent shape. A B-Bone's custom shapes follow the curve.
- {key:POSE_BBONE_SIZE} in Pose Mode (and {key:BONE_BBONE_SIZE} in Edit Mode) changes the display size of the selected bones.
> The values, the segment matrices and the deformation are the same as Blender's. Where each vertex sits on the bone is cached: every frame only blends the two neighbouring segments.
@see bone-display skinning pose-mode

## X symmetry (mirror) {#mirror}
@tags mirror symmetry symmetrize x left right l r auto name flip names extrude forked relative
Bones pair up by name: "Arm.L" and "Arm.R" (also _L/_R, -L/-R, Left/Right). Bones without a side in their name (Spine, Head) are central and have no pair. With an armature in Edit or Pose Mode, the mirror button at the top right of the viewport header turns X symmetry on; the arrow next to it opens the options.
In Edit Mode (the armature's X-Axis Mirror, {key:ARM_MIRROR_X}):
- {key:GRAB}, {key:ROTATE}, {key:SCALE} and the manipulators also move the bone on the other side, with the roll flipped. When both sides move, the active bone leads.
- {key:EXTRUDE} extrudes both sides; {key:BONE_EXTRUDE_FORKED} (Extrude Forked) grows a "_L"/"_R" pair from any tip, even with the mirror off.
- {key:ADD_MENU} off the X axis adds a "Bone.L"/"Bone.R" pair; {key:DELETE} deletes pairs together; {key:BONE_PARENT_SET} and {key:BONE_PARENT_CLEAR} apply to the pair (the child's mirror goes under the parent's mirror, or under the same central parent); renaming a bone renames its pair.
- The Head, Tail and Roll fields of the Bone tab update the pair too.
In Pose Mode (the pose's X-Axis Mirror, {key:POSE_MIRROR_X}):
- Transforming a bone gives the mirrored pose to its pair in the same move (one undo step). {key:POSE_INSERT_KEY}, auto keying and {key:CLEAR_LOCATION}/{key:CLEAR_ROTATION}/{key:CLEAR_SCALE} apply to both.
- Relative: the pair only gets the change, from the pose it already had (useful when the sides differ).
- The math is exact even when the rests of a pair aren't mirror images (the same roll on both, for example): the mirror goes through each bone's rest.
Tools (Armature menu, Pose menu and the button's arrow):
| Tool | What it does |
|---|---|
| Symmetrize ({key:ARM_SYMMETRIZE}) | Creates or updates the opposite side of the selected bones: position, roll, parent, connection, deform, constraints (targets and poles mirrored, limits flipped, pole angle), shape, color, collections and locks. With both sides selected it copies from -X to +X. |
| Auto-Name Left/Right | Adds .L (+X side) or .R (-X side) to the selected bones, by the head (by the tail when the head is on the axis). |
| Flip Names | The selected bones swap .L and .R; vertex groups and animation curves follow. |
> In Tlender the character faces -Y, as in Blender: the +X side is its left.
@see bones-edit pose-mode mirror-animation pose-tools

## Bone overlays {#bone-overlays}
@tags overlay bones in front through xray fade geometry transparent
The Bones section of the Overlays popover (the button with two circles in the top right corner of the viewport) holds the bone overlays, per 3D viewport:
- Show Bones: when off, armatures are hidden from the view and take no clicks (in the armature's Edit Mode they still show).
- Bones in Front of Mesh: bones show through the meshes, the hidden parts more transparent (Hidden Opacity), and they win the click, like each armature's "In Front" but without changing the rig. It works in Object, Pose, Weight Paint and armature Edit Mode.
- Fade Geometry: in Pose Mode, meshes fade toward the background so the bones stand out.
> The armature Data tab's "In Front" still exists: it draws the whole bones on top, in every view.
@see viewport-overlays bone-display mesh-pick pose-mode

## Mesh picking {#mesh-pick}
@tags select mesh click body control bone picking rig animator highlight region detect
In Pose Mode, clicking the mesh selects the control bone that moves that part of the body, without hunting for the bone.
- Hovering highlights the bone's region in blue.
- Shift + click adds to the selection; clicking the same spot again goes to the next bone that moves that face.
- When a visible bone is under the mouse (in front of the mesh, or with In Front / Bones in Front of Mesh on), the bone wins.
- Dragging the region with the Move, Rotate or Scale tool selects the control and transforms it right away.
- The mesh button in the Pose Mode header (or {key:POSE_MESH_PICK}) turns mesh picking on and off for the animator.
### Setting up the rig
In the armature Data tab, Mesh Picking panel:
- Select Bones by Clicking the Mesh: turns the feature on for this rig (saved in the file).
- Each face goes to the deform bone with the largest weight summed over its vertices; meshes parented to a bone go to it whole.
- Control Bone: the bone a click on each deform bone's region selects ("(itself)" selects the bone itself).
- Detect Controls: follows Copy Transforms, Copy Rotation, Child Of and non-deform parents (DEF > MCH > CTRL) and fills in the controls.
- To fix a region by hand: in the mesh's Edit Mode, select the faces and, in the mesh Data tab, choose the bone and click Assign (Automatic gives the faces back to the weights).
@see bone-overlays pose-mode skinning bone-constraints

## Rig performance {#rig-performance}
@tags slow lag fast gpu skinning profiler check rig validator influences limit proxy animator fps heavy
Large rigs and heavy meshes run without stalling:
- GPU skinning: the viewport deforms the meshes on the graphics card and only the bone matrices go up each frame. The deformed copy on the CPU (mesh picking, render, painting) is computed only when something asks for it. Preferences > Viewport > Armature Deformation turns it on and off and picks the influences per vertex (4, 8 or all).
- On the GPU each vertex follows only its largest weights, renormalized; render and selection use all of them. Check Rig points out the vertices over the limit.
- The rig is evaluated again only where something changed: idle, nothing is redone; moving a control redoes only what depends on it, and the mesh deforms again only when a deform bone changes. With several characters, playback evaluates the graph in parallel.
### Rig Profiler
Armature Data tab > Rig Profiler: while the panel is open, every bone (FK), constraint and driver is timed. The list shows the most expensive first (ms per evaluation and how many times it ran); click a row to select the bone or open the driver. Reset starts the measurement over.
### Check Rig
Armature Data tab > Check Rig looks for: dependency cycles, constraints without a target, drivers with errors, controls deforming the mesh, deform bones without weights, non-uniform scale on deform bones, vertices over the influence limit, weights that don't sum to 1 and groups without a deform bone.
- Errors in red, warnings in yellow. Click an item to select the bone, open the driver or select the vertices.
- Fix (and Fix All): limits and normalizes the weights, turns off deform on controls and on bones without weights, removes groups without a bone. Each fix is one undo step.
### For the animator
In the bones button of the view's header, While Animating:
- Full Mesh, Reduced Mesh (about 1/8 of the triangles) or Bones Only: what this view shows of the deformed meshes during playback and Pose Mode transforms.
- Skip Deformation While Dragging: the meshes stay still while you drag bones and update on release.
@see skinning weight-paint rig-evaluation bone-overlays preferences

## Bone dynamics {#bone-dynamics}
@tags dynamics bones jiggle spring wiggle cape hair tail chain collision capsule swing inertia physics rig
Bones with Dynamics (Bone Simulation tab, next to Bone Constraints) swing by themselves: the bone's tail is simulated in world space while its head follows the parent, like Wiggle Bones and Spring Magic. Use it for capes, hair, tails, ears, antennas and chains.
- Stiffness pulls the bone back to the animated pose (1 follows the animation, 0 hangs loose like a chain); Damping and Air Drag take the speed away; Gravity and Wind (force fields) push; Angle Limit is the cone around the animated direction.
- Inertia: 1 keeps the motion in world space, so when the character walks, jumps or turns the cape lags and swings; 0 follows the parent rigidly.
- Collision: each dynamic bone is a capsule (Radius). Collide with Bones hits the other bones' capsules (the ones already touching at rest, like the parent, are ignored); Obstacle gives a capsule to a bone without dynamics (body, legs, head). Collide with Meshes hits the body itself (the meshes the armature deforms, even when the cape is the same mesh as the body: each chain ignores the triangles weighted to its own bones) and the objects with Collision.
- Preset: Soft, Cape, Hair, Tail, Antenna (spring) and Heavy Chain, on the selected bones.
- Properties > Physics, with the armature active: Bone Physics turns it on for the selected bones and shows Substeps (more = more stable), Collision Iterations, Gravity, Wind, Time Scale, what it collides with, the Margin, the Ignored Weight, Show Capsules, the presets and the list of dynamic bones.
- Cache and bake like the other simulations: every frame played stays in the cache (playing, going back and jumping give the same pose), Bake freezes the range. A very large jump (a teleport) restarts the chain at the animated pose, and nothing blows up: a bone never moves more than half its length per substep and keeps its length.
> Constraints on dynamic bones (except the first of each chain) don't apply: the simulation starts from the bone's curves over its parent.
@see bone-simulation muscles-fat rig-performance collision force-fields rigid-bodies

## Muscles and fat {#muscles-fat}
@tags muscle fat soft tissue jiggle flex biceps breasts belly flabby athlete volume skin slide ziva
The Muscles & Fat modifier (Deform, after the Armature; or Properties > Physics > Muscles and Fat on the mesh) makes muscles that bulge when flexing and fat that jiggles, driven by the armature's bones. It runs on the GPU with the skinning.
- Each deform bone has Muscle and Fat in the Bone Simulation tab. Muscle: Volume (how much it bulges contracted), Flex (how much the child bone bending toward the muscle's side contracts it), Activation (tension without bending, keyable: Insert Activation Keyframe, or I with the mouse over it), Preserve Volume (stretched it thins, contracted it shortens), Skin Slide, Center, Length, Side (around the bone) and Spread.
- Fat: Jiggle, Frequency (high is firm, low is soft), Damping, Sag (how much it falls when the body lies down or turns upside down), Max Offset, and the region: Center, Radius and Offset to the side. The fat lags when the bone accelerates, overshoots and settles.
- Presets: Athlete, Fat, Flabby, Breasts, Belly and Muscle Only, on the selected bones (or all the deforming ones). The modifier has the global factors (Muscles, Fat, Skin Slide), the fat's Substeps and Show Regions.
- The fat is simulated with cache and bake like the other simulations.
@see bone-dynamics skinning rig-performance

## Bone simulation {#bone-simulation}
@tags simulation bone jiggle spring fat belly breast chain tail hair rope ears antenna hanging earring bag collider influence animated layer bake keys copy mirror
The Bone Simulation tab (Properties, next to Bone and Bone Constraints) shows the simulation of the active bone. Each bone has its own: different bones of the same rig simulate different things at the same time.
- Simulates: None, Spring (jiggle), Dynamic Chain, Hanging or Collider Only. The Spring also puts the bone's head on a spring around the animated head (Frequency, Spring Damping, Range, Sag): it lags, overshoots and settles, for fat, belly and breasts. The Chain and Hanging simulate the tail with the head pinned to the parent (tail, hair, rope, ears, antenna; earring, bag, pendant). Collider Only gives the bone a capsule that pushes the others.
- Preset: those of the chosen kind (Spring: Fat, Belly, Chest, Firm Spring; Chain: Soft, Tail, Hair, Rope, Ears, Antenna, Cape, Heavy Chain; Hanging: Earring, Bag, Pendant). Motion, Collision (with the body and the colliders) and Angle Limit as in Bone Physics; Muscle and Fat is in the same tab.
- Copy Physics: Copy / Paste / Paste Flipped, Copy to Selected (Blender's Copy to Selected: from the active bone onto the other selected ones; with Also on the X Mirrors the .L/.R pair of each gets the mirrored settings) and To the Mirrored Side. Pick All, Only the Simulation or Only Muscle and Fat. Each bone's influence is not copied (it belongs to the animation).
- Layers: Animated is the base, the keys. The simulation runs on top of it: the animated pose is the target and the rest of the springs. Simulate turns it on and off without touching the keys; Influence (keyable: I over it or the key button) blends animated and simulated on the whole armature, and each bone has its own (Influence, keyable, at the top). The Simulation's eye, or Animated Only, shows only the keys to animate calmly (the cache is kept).
- Bake to Keys: simulates the scene range from the first frame and records the pose of the simulated bones (and of those below them) as keys on a new animation layer ("Simulation: <armature>", Override in quaternions); Animated does not change and the solver stays off. The layer's weight is the bake's influence; Undo Bake deletes the layer and simulates again. The keys already hold the pose after the constraints: those bones' constraints do not add up again over them (with the layer at half weight they count by half; with the layer off, in full, as in the Animated).
- The simulation restarts from the animated pose at the scene's first frame; playing, scrubbing the timeline or jumping always give the same poses (per-frame cache). Restart forgets the cache. Solver (armature) has the substeps, gravity, collisions and cache.
- VRM spring bones (.vrm and glTF with VRMC_springBone) come in as Dynamic Chains and go back out with the glTF exporter (see glTF 2.0).
@see bone-dynamics muscles-fat anim-layers mirror import-gltf

## Auto-rig: meta-rig and Generate Rig {#autorig}
@tags autorig auto rig rigify mgear meta-rig metarig module generate regenerate guide human quadruped arm leg spine finger tail eye
The auto-rig builds a complete rig from a guide skeleton, the meta-rig, like Blender's Rigify and Maya's mGear.
- Add > Armature has built-in meta-rigs: Human, Basic Human, Quadruped, Arm, Leg, Spine, Tail / Tentacle, Basic Bones, Face and Human with Face (see Face rig). Fit the bones to the character in Edit Mode (X-Axis Mirror helps).
- Each bone may have a module (Bone tab > Rig Module). The module covers the bone and its chain of connected children; bones without a module become basic controls.
| Module | What it generates |
|---|---|
| Spine | Torso, hips and chest at the pivot, a Spline IK through them, FK controls (IK_FK switches), B-Bones. |
| Neck and Head | FK controls; Isolate lets the head follow the root instead of the neck. |
| Arm / Leg | IK/FK with snapping, pole, stretchy IK with a limit (IK_Stretch), space switching, twist by B-Bones or twist bones; the leg has foot roll (Roll, Heel, Tip, Ball). |
| Finger | FK with Curl (bends the whole finger); optional IK. |
| Tail / Tentacle | FK and a Spline IK through three controls. |
| Basic Bone | A control and its DEF bone. |
| Eye / Aim | The eye aims at a target, under a shared target ("eyes"). |
- In the meta-rig's Edit Mode the viewport paints each chain in its module's color with its name and shows warnings: a chain too short, a roll that doesn't follow the bend (Recalculate Roll fixes it), a straight elbow or knee with no pole to deduce.
- Generate Rig: armature Data tab (Auto-Rig panel) or the Object / Armature / Pose menus. It creates the armature "RIG-<meta-rig>" with controls (no prefix), DEF- (the deforming ones) and MCH- (mechanism), collections per module and side ("Arm.L (IK)", "Fingers", "Torso"...), colors per side and control shapes. The R side comes from the L one by Symmetrize.
- The DEF bones play the role of Rigify's ORG bones: they blend IK and FK and child modules attach to them (one bone less per meta-rig bone). Every MCH has a reason (listed in the code).
- Regenerating keeps the rig object: meshes stay bound (modifier and parents), the DEF bones' groups keep their weights, the controls' actions keep their keys (by name), and the pose, property values and the picker buttons you moved stay. With no change, nothing is replaced.
- After generating: select the mesh, then the rig, and {key:PARENT_SET} > With Automatic Weights. Mesh picking already comes on with the right controls.
> The Spline IK modules (spine, tail) place the DEF joints at even divisions of the curve: with the meta-rig's proportions the rest pose wouldn't be exact.
@see autorig-animator mirror bbones mesh-pick drivers skinning

## Auto-rig: animator tools {#autorig-animator}
@tags ik fk snap space switch curl foot roll stretch isolate picker sidebar n panel rig
On a generated rig, the sidebar ({key:SIDEBAR}, Pose Mode) shows the options of the selected controls' module.
- IK / FK: 0 is IK, 1 is FK (animatable). IK -> FK puts the FK controls on the current pose and switches to FK; FK -> IK puts the IK control and the pole on the FK pose (zeroing the foot roll) and switches to IK. Neither makes the pose jump.
- Snap: Switch Only, Switch + Key at the Frame or Switch + Key on the Range (one frame at a time, like Rigify). The IK_FK property gets constant keys.
- IK / Pole Space: World, Root, Torso, Chest, Head (arm), Hips (leg), Hand / Foot (pole). With Keep the place, the control stays where it is on screen; with auto keying it keys the old space and pose on the previous frame and the new ones on the current frame.
- IK Stretch, Curl, Isolate Rotation and the foot roll (Foot Roll: negative on the heel, up to 30° on the ball, then on the toe tip; Heel, Toe Tip and Ball add) are animatable properties.
- Select the module's controls, or those of the left / center / right side (Shift adds), and the collections' visibility.
- The Character Picker shows only the rig's controls, where the bones are seen from the front. Turn on Edit to arrange the buttons (see Character picker); Armature Data > Reset Picker Layout puts them back and discards the edited layout.
@see autorig picker pose-mode custom-properties

## Rig panel {#rig-panel}
@tags rig panel rig layers rigify bone collections visibility rows side by side ik fk n sidebar rigging
The rig panel (the 3D view's sidebar {key:SIDEBAR} > Rig Panel tab) shows the armature's bone collections in rows, like Rigify's Rig Layers, and the IK / FK switch below.
- Each collection is a button: click shows or hides its bones; Shift + click leaves only it visible (again: all); Ctrl + click selects its bones (Shift adds); double-click renames; right-click opens the menu (rename, select, isolate, beside the previous one, move, remove from the panel).
- Which collections appear: Properties > Armature Data > Bone Collections, the panel icon on each row or "Show in Rig Panel" of the active collection (with "Beside the Previous").
- Edit Layout (the icon at the top of the panel): arrows to move in reading order and the whole row up or down, "beside the previous" (off: the collection starts a new row), remove from the panel; below, the collections left out to put back and New Collection.
- Automatic layout: a row per group, .L beside .R, DEF and MCH left out, the root last (a generated rig's layout).
- Below: on an auto-rig rig, the options of the selected controls' modules (IK / FK with snapping, stretch, spaces, blink, sticky lips...); on other rigs, the selected bones' properties (the IK_FK of an imported Rigify).
- The layout is saved in the .tlend (v73) and in the .blend as Rigify's rigify_ui_row (0 = not in the panel); regenerating the rig keeps it.
@see autorig-animator rigging-workspace custom-properties

## Face rig {#face-rig}
@tags face facial eyelids lips mouth jaw tongue brow cheek nose eyes blink sticky zip landmarks markers arkit facs shape keys correctives weights faceit rigify advanced skeleton mgear
The auto-rig has face modules (Add > Armature > Face or Human with Face; or Face > Add Face Guides on an existing meta-rig).
| Module | What it makes |
|---|---|
| Jaw | The control (the circle at the chin) and the DEF bone. |
| Lips | On the mouth bone: the lip.T / lip.B chains of both sides (middle to corner). The upper lip stays with the head, the lower one follows the jaw, the corners half way. Sticky (the lips stick as the jaw opens, the middle lets go first) and Zip (closes from the corner in, per side). |
| Eyelids | The upper one (inner to outer corner) and the lower one (the same name with .B). Blink closes the eye by turning the lids about the eye's center: they follow the eye's curvature. Blink_Line sets where they meet; Follow makes them follow the eye's rotation. |
| Brow, Cheek, Nose | A master and a tweak per point; the points follow the master, less at the ends. The cheek follows the mouth corner. |
| Tongue | FK with Curl. |
Every face point has a tweak control ("Face (tweaks)" collection); the DEF bones run from point to point, so the skin follows everything without steps.
- Place by Markers (sidebar > Face, or Armature Data > Face): click 13 points on the mesh (chin, jaw hinge, the lips' middles, mouth corner, nose, the left eye's corners and center, brow, cheek). The guides fit them (the right side is mirrored) and the skin guides snap onto the surface. Backspace goes back one marker, Esc cancels.
- Mirror Guides: the right side becomes the mirror of the left.
- Face Weights: the face DEF bones by distance, with the upper and lower lips and lids kept apart by the line where they meet (the mouth opens without stretching the upper lip); inside the eye, the eye bone. The head makes room.
- Mirror Weights: the right side's vertices take the left's weights (.L to .R), Blender's Mirror Vertex Group.
- Generate ARKit Shape Keys: the 52 ARKit (FACS) shape keys from the face rig's poses, at value 0. With drivers, each gets a property named after it on the mesh object. The list previews each pose on the rig.
- Corrective: an empty shape key driven by the active bone's rotation (axis and angle): 0 at rest, 1 at the angle. Sculpt the shape in Edit Mode with the key active.
@see autorig face-controls shape-keys drivers rig-panel

## Face controls {#face-controls}
@tags face controls board joystick bonnie gui 2d panel sliders arkit
The Face Controls editor (the Rigging tab, or Animation in the editor menu) shows the face's controls on a board, like Bonnie's or Joystick 'n Sliders' joysticks:
- Rig tab: a joystick per control (brows, gaze, cheeks, nose, the lips' corners and middles, mouth, jaw) and sliders (blink, tongue, sticky lips, zip). Drag the knob (Ctrl: steps of 0.1); double-click goes back to rest. With auto keying, releasing keys it. Reset Face and Insert Keyframe work on all.
- ARKit Shape Keys tab: the mesh's 52 shape keys by region, as sliders (the property driving each one, when it has one).
@see face-rig rigging-workspace keyframes

## Pose library {#pose-library}
@tags pose library stored poses thumbnail apply flipped selected bones pipeline rigger animator
The Pose Library editor (Animation workspace, or Animation in the editor menu) shows the poses stored in the file as thumbnails seen through the scene camera:
- Store pose: in Pose Mode, the pose of the selected bones (all of them, if none) becomes a library pose, with its owner character and its origin: Animation (a shot's pose, made by the animator) or Rigging (a pose of the character, shipped with the rig).
- Show: All in the file, or Selected (only the active character's poses: the ones stored from it or that name its bones). The origin filter and the name search help with big libraries.
- Apply: click the thumbnail. Blend, Flipped and Selected bones only (when bones are selected, only they take the pose).
- Right click: apply flipped, select the pose's bones, rename, change the origin, refresh the thumbnail, delete.
@see picker face-controls keyframes

## Rigging tab {#rigging-workspace}
@tags rigging tab workspace rigger
The Rigging tab gathers what the rigger uses: the 3D view with the rig panel open in its sidebar, the Timeline, the Outliner, the Face Controls and Properties. Entering it opens the sidebar on the Rig Panel.
@see rig-panel face-rig face-controls workspaces

# Animation {#animation}
Keyframes, animation editors, layers and tools to animate faster.

## Keyframes {#keyframes}
@tags keyframe insert delete auto keying k menu record
| Shortcut | Action |
|---|---|
| {key:INSERT_KEY} | Keyframe location, rotation and scale of the selected objects (in Pose Mode: {key:POSE_INSERT_KEY}, of the bones). |
| {key:DELETE_KEY} | Removes the keyframes on the current frame. |
| {key:KEY_MENU} | Keying menu: location, rotation or scale only, everything, only already animated channels, or visual (with constraints). |
| {key:KEY_NEXT} / {key:KEY_PREV} | Next / previous keyframe. |
| {key:FRAME_NEXT} / {key:FRAME_PREV} | Next / previous frame. |
| {key:PLAY} | Play and pause. |
Auto Keying (the round button in the Timeline): every transform inserts keyframes. In its options, "Only animated channels" records only curves that already exist.
Keyframes go to the active layer (see Animation Layers).
@see timeline dope-sheet anim-layers

## Animate any property {#animate-properties}
@tags animate property field checkbox dropdown list enum color material node modifier camera light world render driver yellow green purple orange path data path
Every field with a value can be animated and driven, as in Blender: numbers, checkboxes, lists (dropdowns), colors, the inputs of the material and World nodes, modifiers, the camera, the light and the render settings.
| Over the field | Action |
|---|---|
| I | Inserts a keyframe (every element of a vector or color). |
| Alt+I | Deletes the keyframe on the current frame. |
| Shift+Alt+I | Clears the keyframes (removes the curves). |
| Ctrl+D | Adds a driver and opens the driver editor. |
| Ctrl+Alt+D | Removes the driver. |
| Right click | Insert Keyframes / Single Keyframe, Delete, Clear, Add Driver, Open in Driver Editor, Remove Driver, Copy As New Driver, Paste Driver and Copy Data Path. |
- The field's color tells its state: yellow on a frame with a keyframe, green animated, orange when the value was changed and has no keyframe yet, purple driven.
- Checkboxes and lists get constant keyframes (the value switches at once on the key's frame), as in Blender.
- With Auto Keying on, changing the field records the keyframe by itself.
- The curves show in the Dope Sheet and the Graph Editor under the property's name; those of the camera, light, modifiers and materials belong to the object, those of the render and the World to a "Scene" row.
- Each curve keeps Blender's data path (data.energy, hide_render, modifiers["Subdivision"].levels, material_slots[0].material.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value...). Exporting and importing .blend files puts the curves and drivers in the right place in Blender (camera, light, material tree, scene, World).
- In the driver editor, the Single Property variable takes the Scene as a target and a typed Path: paste what "Copy Data Path" copied.
> A driver variable reading a list gets Tlender's item number; Blender numbers some items differently (the light type, the area shape, Display As).
@see keyframes drivers dope-sheet

## Timeline {#timeline}
@tags timeline play frame marker camera cut bind ctrl+b preview speed ping pong playhead box selection seconds follow
The Timeline shows the keyframes of the selected objects and bones, in a row right under the ruler.
- The ruler on top (the darker band with the numbers) controls the playhead: click or drag there to change frames.
- Cached playback: the thin green line under the ruler marks the frames whose rigs are already computed. With the program idle it fills by itself; playing those frames does not compute IK or constraints again (only the bone matrices are kept, the mesh is deformed as always). Changing a key clears the line and only the frames the key reaches are computed again. Turn it off in Preferences > Animation > Cached playback.
- In the lower part, click a diamond to select the keys on that frame (Shift adds or removes, Ctrl + click away from keys selects everything before or after the playhead); clicking empty space deselects. Dragging from a key moves the selection; dragging on empty space draws a selection box (Shift adds, Ctrl removes).
- {key:AE_GRAB} / {key:AE_SCALE} move and scale, {key:AE_DUPLICATE} duplicates, {key:AE_COPY} / {key:AE_PASTE} copy and paste, {key:TL_DELETE_KEYS} deletes, {key:AE_SELECT_LEFT} / {key:AE_SELECT_RIGHT} select before / after the current frame; right-click changes the interpolation and the type.
- The button with the loop icon turns the preview range on; Start and End then show the preview's. FPS and the playback buttons ({key:FRAME_START}, {key:FRAME_END}).
- {key:TL_MARKER_ADD} adds a marker (drag to move; right-click to rename, jump to or delete).
- Camera cuts (as Blender's Bind Camera to Markers): with the mouse over the timeline, the Dope Sheet, the Graph Editor or the NLA, {key:AE_MARKER_CAMERA} binds the active camera (or the selected camera, or the scene's) to the marker on the current frame; when there is no marker there, one is made. The marker shows the camera icon and its name. From that frame on the scene films through that camera until the next marker with a camera (before the first one, the first one's camera counts): while playing, while dragging the playhead, in the camera view (Numpad 0), in F12 and in animation renders. Move, rename and delete work as on any marker. Marker menu: Add, Move, Delete, Rename, Bind Camera to Markers and Unbind Camera from Markers (the selected ones lose their camera). A camera hidden from the render is left out of the cut; the shots (Output > Shots) come before the markers. Goes to and from the .blend (TimeMarker.camera).
- View menu (checkboxes as in Blender): Show Markers, Show Seconds ({key:AE_TOGGLE_SECONDS}: ruler in seconds + frames), Sync Visible Range (the animation editors with the option show the same frames), Only Keyframes from Selected Channels (off: the keys of every object; also used to jump between keys) and the framing commands.
- Playback menu: Sync (Sync to Audio, Frame Dropping or Play Every Frame), Audio (volume, mute, scrubbing), Limit to Frame Range (the playhead stays in the preview range), Follow Current Frame (the editors page along with the playhead), loop / ping-pong / once, speed, preview range, stepped preview (blocking) and Set Start / End Frame at the current frame.
- The arrow next to the record button (auto keying): Add & Replace or Replace (only changes keys already on the frame), Only Insert Available and Only Insert Needed.
- Navigation, as in Blender: the wheel zooms the time around the mouse (the frame under it stays put), Ctrl + wheel scrolls through time; the middle button pans the view and Ctrl + middle drag zooms.
@see keyframes dope-sheet

## Animation Timeline {#anim-timeline}
@tags animation timeline animbot tween machine breakdown slider nudge inbetween retime stagger overlap follow through key reducer smart key locator aim space switch temp pivot marker character colors
The Animation Timeline (the Animation workspace's editor) is the timeline with the tools animators use most in Maya's AnimBot, aTools and Tween Machine and in Blender's Animaide, in a bar right under the header. Under the usual row of keys there is a row per animated target (the selected objects or bones): click a key to select that target's keys on the frame and drag to move them.
The tools work on the selected keys; with no selection, on the keys of the current frame (the slider makes a key on the frame where the curve has none).
- Blend slider: pick the mode and drag the bar (a click sets one value; Ctrl steps 10%; right click or Esc cancels; past 100% overshoots). Tween (between the previous and the next key, like Tween Machine), Blend to Neighbor, Blend to Default (the rest value), Push / Pull (relative to the line between the neighbors), Ease (an S curve between the neighbors), Time Offset (the curve's own values earlier or later) and Scale Average.
- Keys: < and > nudge the keys N frames ({key:ATL_NUDGE_LEFT} / {key:ATL_NUDGE_RIGHT} with the mouse over the timeline); +Inbetween and −Inbetween insert or remove frames after the current one ({key:ATL_INBETWEEN_ADD} / {key:ATL_INBETWEEN_REMOVE}; removing only takes free frames); Smart Key ({key:ATL_SMART_KEY}) puts a key on every animated curve without changing its shape; Reduce removes the keys the curve can lose within the tolerance (a percentage of each curve's range); On Twos remakes the keys every N frames (Stepped: constant, for blocking); Euler removes the 360° jumps.
- Time: Retime stretches or shrinks the span of the selected keys (Ripple takes the keys after it along); Stagger makes each target start N frames after the previous one (in cyclic actions the keys wrap in the cycle); Overlap delays each bone's rotation in the chain behind its parent (quick follow-through).
- Poses: copy, paste and paste flipped (in Pose Mode) and Mirror Animation.
- Key colors: the diamonds are Blender's keyframe types (keyframe, breakdown, hold, extreme, jitter). A click gives the keys the color; Shift + click selects the keys of that color.
- View: onion skin, motion paths and the temporary pivot (rotate and scale around the 3D cursor, put at the selection; Shift + right click moves the cursor; click again for the pivot you had).
- Locator: the active bone (or the object) follows a locator (an "LOC_..." empty) baked in world space over the playback range: move the locator to animate in world space (a quick space switch). Aim makes a locator in front of the bone and the bone points at it. Bake Back records the final motion on the target's own keys and deletes the locator.
- Markers: Marker (for everyone) or Character's (only the active character's, in green); Character Only shows only the general ones and the active character's.
- Playblast: records the view without overlays as a movie or images (see the Playblast topic).
@see timeline playblast pose-tools picker

## Playblast {#playblast}
@tags playblast viewport render animation video preview mp4 png output
Playblast (Render > Playblast..., View > Playblast... or the button in the Animation Timeline) records the animation as the 3D view draws it, without overlays or gizmos, frame by frame: Blender's Viewport Render Animation.
- Format: the Output tab's (images or movie), Movie (MPEG-4 H.264, with the scene's sound) or PNG Images. The files go to the Output tab's path.
- Through the Scene Camera: the image is the camera's frame at the Output resolution (times the percentage); without a camera, the view as it is.
- Preview Range (when on) and Open when done (opens the movie or the first image in the system's program).
- Solid, Wireframe and Material Preview record as they look; a Rendered view records as Material Preview. Esc cancels.
@see anim-timeline render-output

## Sequencer and Audio {#sequencer}
@tags sound audio sequencer vse strip waveform cut split mixer volume pan fade scrub sync lip sync mp3 wav flac channel solo mute video editing
The Sequencer ({key:AREA_TYPE_SEQUENCER}, the Video Editing workspace) puts sounds on the timeline, like Blender's Video Sequencer: channels from the bottom up, the ruler on top (click or drag to change the frame, hearing the sound) and the sound strips with their name, length and waveform.
- Add > Sound ({key:SEQ_ADD_SOUND}) or drop audio files on the window: WAV, FLAC, MP3, AAC (.m4a/.aac), WMA and, with Windows' Web Media Extensions, Ogg Vorbis and Opus. The sound goes at the current frame, on a free channel.
- A click selects (Shift adds), a drag moves (whole frames; the other strips' edges and the current frame snap within 10 px, Ctrl inverts, {key:SEQ_SNAP_TOGGLE} turns snapping on or off), dragging a handle (the strip's ends) trims, dragging on the empty area boxes. Overlaps go up to the next free channel.
- {key:SEQ_CUT} splits at the current frame (soft: both halves still reach the whole sound through their handles), {key:SEQ_CUT_HARD} splits hard (each half keeps only its side). Both halves play exactly the sound of the whole strip.
- {key:SEQ_GRAB} moves, {key:SEQ_DUPLICATE} duplicates and moves, {key:SEQ_DELETE} deletes, {key:SEQ_MUTE} / {key:SEQ_UNMUTE} / {key:SEQ_MUTE_UNSELECTED} mute, {key:SEQ_LOCK} / {key:SEQ_UNLOCK} lock, {key:SEQ_SELECT_ALL} / {key:SEQ_DESELECT_ALL} / {key:SEQ_SELECT_INVERT} select, {key:SEQ_BOX_SELECT} boxes, {key:SEQ_FRAME_ALL} frames everything.
- The wheel zooms the frames, Ctrl+wheel scrolls sideways, Shift+wheel scrolls the channels, the middle button pans the view and Ctrl+middle button zooms.
- The icons of each channel: mute, lock and solo (with any channel soloed, only the soloed channels play).
- The side panel ({key:SEQ_SIDEBAR}): in the Strip tab, name, channel, time and trims, Volume and Pan with keyframes (the diamond next to them; {key:SEQ_INSERT_KEY} keys the selected strips' volume at the current frame), fade in and out ({key:SEQ_FADE}: half a second), sound offset and the file. In the Audio tab, the scene's volume, mute, scrubbing and sync, the output device with its meters and the mixdown.
- Playback: Sync to Audio (the default: the frame follows the sound and drops frames when the scene is heavy), Frame Dropping or Play Every Frame (the timeline's Playback menu). With Scrubbing, dragging the playhead (or stepping with the arrows) plays one frame of sound.
- The timeline shows the sounds' waveform along the bottom, to match the mouth (lip sync); turn it off in the Sequencer's View > Waveform in the Timeline or in the timeline's Playback menu.
@see timeline audio-export

## Video Editing {#video-editing}
@tags video editor vse movie image sequence color text effect transition cross wipe fade opacity blend alpha over transform crop adjustment layer preview render mp4 editing
The Sequencer also edits video, like Blender's Video Sequencer: movies, images, colors, texts and effects on channels, with the Sequencer Preview (Video Editing tab) showing the edit's frame.
- Add ({key:SEQ_ADD_SOUND} in the Sequencer): Movie (the movie's sound comes in as a strip on the channel above), Image, Image Sequence (the numbered files), Color, Text and Adjustment Layer. Movies and images come in fitted to the scene's frame (Scale to Fit: the transform's scale, as in Blender).
- Meta and scene strips: Strip > Make Meta groups the selected picture strips into one (effects take their inputs along; sounds stay out); moving the meta moves its strips, and Strip > UnMeta puts them back where they show. Add > Scene adds the scene seen through a camera (the scene camera or another) or through the sequencer; the preview does not draw the scene yet. Metas and scenes go in and out of .blend files and are kept in the .tlend.
- Transition (Cross, Gamma Cross, Wipe) and Effect (Add, Subtract, Multiply, Alpha Over, Alpha Under, Color Mix, with two strips selected; Glow, Gaussian Blur, Speed Control, with one; Multicam Selector shows a channel). An effect follows its inputs: it spans where they overlap and moves with them.
- Each strip has, in the sidebar ({key:SEQ_SIDEBAR}): Compositing (the blend mode, Blender's 26, and the Opacity with keyframes; the fades of {key:SEQ_FADE} fade the picture), Transform (position in pixels, scale, rotation, origin, mirror; Scale to Frame redoes the scale), Crop (pixels of each edge), Color (saturation, multiply, reverse frames) and its type's settings (the color, the text with size, location, anchor, wrapping, shadow and box, the effect's inputs and factor, the wipe's type and angle...).
- As in Blender, what is under a strip that blends Replace does not show, and an effect's inputs show only through the effect. The picture stays in the sequencer's color space (sRGB), without the view transform.
- The Sequencer Preview (switch an area's editor, or use the Video Editing tab) shows the current frame at 100%, 50% or 25% size; while a movie decodes it shows the frame it already has.
- Rendering: with picture strips and Post Processing > Sequencer on (Output tab), {key:RENDER_IMAGE} shows the edit's frame and {key:RENDER_ANIMATION} writes the edit (images or a movie with the strips' sound), no camera needed.
- The .tlend file keeps everything (paths relative to it).
@see sequencer audio-export render-output

## Exporting the Sound {#audio-export}
@tags mixdown wav export audio video mp4 aac pcm ffmpeg blend
- Render > Render Audio writes the mixdown of the scene's frame range to a WAV (rate and channels from the Output tab).
- The {key:RENDER_ANIMATION} movie carries the sound: in the Output tab, FFmpeg Video > Audio picks the codec (AAC by default), the channels, the rate and the bitrate. Media Foundation's MP4 writes AAC (44100 or 48000 Hz), Tlender's AVI writes PCM and ffmpeg.exe, when it is in the PATH, writes the others.
- The .tlend file keeps the sounds with paths relative to it (//sounds/voice.wav). Importing and exporting .blend carry the sound strips, the sounds, the channels and the scene audio.
@see sequencer render-output

## Actions {#actions}
@tags action clip action editor cyclic
An object's keyframes live in an action. Each object has one action per animation layer, chosen in Properties > Object > Animation.
In the Dope Sheet, the Action Editor mode shows a single action: switch action, create a New one (a copy of the current) or unlink it. Check Cyclic so the clip loops in the AnimGraph, and use Manual Range to set its start and end.
Actions are the AnimGraph's clips: Idle, Walk, Run...
@see dope-sheet animgraph-overview

## Dope Sheet {#dope-sheet}
@tags dope sheet channels keyframes move scale copy paste
The Dope Sheet shows the keyframes of each channel on a time grid: the Summary row, objects, bones and each curve.
| Shortcut | Action |
|---|---|
| Click / drag | Select / box (Shift adds). |
| {key:AE_GRAB} / {key:AE_SCALE} | Move / scale in time. |
| {key:AE_DUPLICATE} | Duplicate. |
| {key:AE_COPY} / {key:AE_PASTE} / {key:AE_PASTE_FLIPPED} | Copy / paste / paste flipped (.L ↔ .R). |
| {key:AE_MIRROR} | Mirror by the current frame. |
| {key:AE_INTERP_MENU} / {key:AE_HANDLE_MENU} / {key:AE_KEYTYPE_MENU} | Interpolation / handle type / keyframe type. |
| {key:AE_EASING_MENU} / {key:AE_EXTRAP_MENU} | Easing / extrapolation. |
| {key:AE_SNAP} | Snap to whole frames. |
| {key:AE_SMOOTH} / {key:AE_CLEAN} | Smooth / clean redundant keyframes. |
| {key:AE_FRAME_ALL} / {key:AE_FRAME_SELECTED} | Frame all / the selection. |
"Only Show Selected" shows only the selected objects and bones; "All Layers" shows the keys of every layer. The ruler on top moves the playhead; Ctrl + click away from keys selects everything before or after it. The buttons at the right of each channel mute and lock; the channel list is the same as the Graph Editor's.
- Navigation, as in Blender: the wheel zooms the time around the mouse, Ctrl + wheel scrolls through time, Shift + wheel (or the wheel over the list on the left) scrolls the channels; the middle button pans the time and the channels, Ctrl + middle drag zooms.
@see graph-editor interpolation actions

## Animation channels {#anim-channels}
@tags channels list curves select hide visibility rename delete group bone
The list on the left of the Dope Sheet and the Graph Editor has a row per object, bone (Blender's group) and curve, with the curve's color.
| Gesture | Action |
|---|---|
| Click | Selects only that channel (on a bone, also the bone when "Only Show Selected" is off; on an object, the object). |
| Ctrl + click | Adds the channel to the selection or removes it. |
| Shift + click | Selects from the active channel to this one. |
| Ctrl + Shift + click | On a bone: selects only its curves. |
| Double-click | Selects the channel's keys (Shift adds); on objects and bones, renames. |
| Drag | Box over the channels (Shift adds, Ctrl removes). |
| {key:AE_SELECT_ALL} / {key:AE_DESELECT_ALL} / {key:AE_SELECT_INVERT} | Select, deselect or invert the channels (with the mouse over the list). |
| {key:AE_DELETE} | Deletes the selected curves (with the mouse over the list). |
| {key:AE_HIDE} / {key:AE_HIDE_UNSELECTED} / {key:AE_REVEAL} | Graph Editor: hide the selected / the others / show all. |
The arrow opens or closes the object or the bone. In the Graph Editor the checkbox on the left shows or hides the curve in the graph (on a bone or object, all of its curves); on the right, M mutes and L locks the curve. The visibility is saved in the file.
@see graph-editor dope-sheet

## Graph Editor {#graph-editor}
@tags graph curves f-curve handles tween buffer normalize selection hide visibility
The Graph Editor shows the animation curves (value × time). The ruler on top moves the playhead.
- Navigation: the wheel zooms time and value; Ctrl + wheel scrolls through time; Shift + wheel scrolls the value; the middle button pans; Ctrl + middle drag zooms (horizontally the time, vertically the value).
- Click a keyframe or a handle to select it; the target under the mouse gets an outline before the click. Keyframes and handles win over the curve, with a generous margin.
- Clicking the curve (without dragging) selects the whole curve; dragging from it draws a box. The box and moving only start after a few pixels of drag, so a shaky click stays a click.
- Drag a selected keyframe or handle to move it (Shift locks the direction). Ctrl + click on a curve adds a keyframe there.
- The list on the left selects curves by name and has a visibility checkbox per curve, bone and object (see Animation channels). {key:AE_HIDE} hides the selected curves, {key:AE_HIDE_UNSELECTED} hides the others (leaving only the selected one) and {key:AE_REVEAL} shows them all again, as in Blender.
- Only Selected Curves: draws only the selected curves (click a curve, a keyframe or the channel). With none selected, draws them all.
- Normalize shows each curve on -1..1 as Blender does: the curve's range (including how far Bezier and Back segments go past the keys) is scaled and centered, so curves with different values move up and down to the same place. While you drag keys the scale stays frozen (the key follows the mouse) and is recalculated on release; turn Auto off to keep it frozen. With the preview range on, only the keys inside it count.
- Handles shows the handles of the selected keyframes.
- Tween: moves the selected keyframes between the previous neighbor (0) and the next (1); beyond that it overshoots.
- Store Buffer and Swap: keep a copy of the curves (in gray) to compare and swap, like Maya's buffer curves.
- Curves menu (or right-click): interpolation, easing, handles, type, extrapolation, smooth, decimate, clean, Euler filter, snap, mirror and noise (camera shake). The View menu has the Timeline's options and Hide / Reveal Curves.
The Dope Sheet shortcuts work here too.
- Bake Sound to F-Curves... (Curves menu, or right click over the curves): the loudness of a frequency band of a sound file becomes keys, one per frame, on a location, rotation or scale channel of the active object, from the scene's first frame to its last (like Blender's Bake Sound to F-Curves and Cinema 4D's Sound Effector). Lowest and Highest Frequency (a band-pass), Attack and Release (how long the envelope takes to rise and fall), Amplitude, Offset and Add to the Current Value. Baking again replaces the keys of the range.
@see interpolation dope-sheet anim-channels

## Interpolation, handles and extrapolation {#interpolation}
@tags bezier linear constant easing handle extrapolation cycles keyframe type
- Interpolation: Bézier, Linear, Constant and Robert Penner's easings (Sine, Quadratic, Cubic, Quartic, Quintic, Exponential, Circular, Back, Bounce, Elastic), each with ease in, out or both.
- Handle Type: Auto Clamped (default, no overshoot), Auto, Vector, Aligned and Free.
- Keyframe Type: Keyframe, Breakdown, Moving Hold, Extreme and Jitter (only color and size change).
- Extrapolation: Constant, Linear, Cycles, Cycles with Offset (a walk that moves forward) and Ping-Pong.
- Animating a cycle: set End = 25 on the timeline, key the pose on frames 1 and 13, copy the keys of frame 1 to frame 25 (right click > Copy and, on frame 25, Paste), select the keys and pick right click > Extrapolation > Cycle (on the timeline, the Dope Sheet or the Graph Editor); then set End back to 24. The action's Cyclic box only affects the AnimGraph. Step by step: [animating a short cycle](#start-animate).
@see graph-editor dope-sheet

## Animation layers {#anim-layers}
@tags layer additive override weight mute solo maya merge extract
Like Maya's anim layers. The Animation Layers editor (Animation workspace) shows the stack:
- BaseAnimation: the bottom layer.
- Additive: adds offsets to the animation below (fix an arm without touching the original keys).
- Override: replaces the animation below by the weight.
- Weight: 0 to 1, with a keyframe button (the weight can be animated).
- M / S / L: mute, solo and lock (a locked layer takes no keys).
- Rotation per component or as quaternion; multiplicative or additive scale.
- Members: Add Selected, Remove Selected and Select Members.
- Merge merges the active layer into the one below; Extract moves the selection's curves to a new layer.
Keyframes go to the active layer, and the value recorded already accounts for the other layers: the bone stays exactly where you put it.
@see keyframes actions

## NLA editor {#nla-editor}
@tags nla non linear track strip clip action push down blend replace combine add subtract multiply repeat scale influence solo mute time warp inertialization match bone sound
The NLA editor (editor menu, Animation group) builds an object's animation from clips: each track is a row, each strip plays an action over a range of frames. The tracks form a stack, the top one last, and the whole stack sits below the animation layers: the object's active action (the orange row) plays on top of it.
- Push Down: the action of the active layer becomes a strip on a new track and the object is free to get another action. An additive layer becomes a Combine or Add strip, an Override layer a Replace one, with the layer's weight as the influence.
- Track and Strip: make an empty track and a strip of an action at the current frame.
- Click selects the strip, dragging moves it in time (it stops at its neighbors) and dropping it on another track of the same object changes tracks. Right click: Duplicate, Split at the current frame, Edit on the base layer (the action becomes the active one again so you can edit its keys) and Delete.
- On each track: name, mute, solo, lock, move up, move down and delete.
- In the strip's panel: action, start, action range, Scale (slower or faster), Repeat, Reversed and Muted.
- Blend: Replace, Combine (location adds, scale multiplies, rotation rotates), Add, Subtract and Multiply.
- Extrapolation: outside the strip it holds its first and last frame, only the last one, or nothing.
- Blend In and Blend Out: frames over which the influence rises and falls by itself. With Animated influence you set the value and can key it.
- Studio clip: Enter type Inertialization (the strip enters at full influence and the difference to the pose before fades over the Blend In, without mixing two poses), Time Warp (a curve says which frame of the action plays on each scene frame), Match bone (the clip is offset so the chosen bone, a foot for instance, starts where the clip before left it) and Sound (a sound file that plays with the clip).
.blend files with NLA are imported and exported with their tracks and strips.
@see anim-layers actions keyframes

## Pose tools {#pose-tools}
@tags copy paste mirror breakdown push relax tween pose
In Pose Mode:
| Shortcut | Action |
|---|---|
| {key:POSE_COPY} / {key:POSE_PASTE} | Copy / paste the pose of the selected bones. |
| {key:POSE_PASTE_FLIPPED} | Paste flipped (.L ↔ .R). |
| {key:POSE_BREAKDOWN} | Breakdowner: move the mouse from the previous pose (0) to the next (1). |
| {key:POSE_PUSH} | Push: exaggerates the pose relative to its neighbors. |
| {key:POSE_RELAX} | Relax: brings the pose toward its neighbors' average. |
| {key:POSE_SELECT_MIRROR} | Selects the mirrored bones. |
In the sliding tools, Ctrl steps by 10%, click confirms and right-click cancels. The Pose menu also has copy/paste, IK/FK, apply visual transform and bake.
@see picker anim-layers

## Mirror animation {#mirror-animation}
@tags mirror animation whole action left right half cycle walk run loop offset flip
Mirrors a whole action at once (Paste Flipped does a single pose): Pose > Animation > Mirror Animation, the Dope Sheet's right-click menu, or the arrow next to the action in the Action Editor. It works on the active layer's action.
- The curves of the .L bones go to the .R bones and back; the channels that change sign on the other side (location X, quaternion Y and Z) are flipped, handles included. Central bones only flip.
- Interpolations, easings, key types, extrapolation and the noise modifier stay. Properties (constraint influence, AnimGraph parameters) only change sides.
- Mirroring twice gives the original animation back.
Options:
| Option | What it does |
|---|---|
| All / Selected Only | Every bone, or only the selected ones and their mirrors. |
| Include Object and Root | The motion of the object itself and of the central root bones is mirrored too. |
| New Action / Change This Action | Creates "Name.mirrored" (and puts it on the layer when the original was there) or changes the action in place. |
| Offset | Frames added to every key, wrapping around within the action's range. "Half Cycle" uses half the range: in a walk or run cycle, the left step becomes the right one. |
> Bones whose rest isn't the mirror image of their pair's (the same roll on both sides, for example) are resampled every frame through the exact conversion; the status bar tells how many.
@see pose-tools mirror actions

## Character picker and pose library {#picker}
@tags picker selector pose library buttons
The Character Picker draws the armature's bones as buttons: click selects (Shift adds) and enters Pose Mode. Front and Side views, All, Mirror and Key (keyframe the selected).
The Pose Library, below: Store Pose keeps the pose of the selected bones; pick a pose, set Blend (0–1) and Flipped and apply it to the selected bones. The poses show as square previews seen from the scene camera's direction (the 3D view's when there is none) with the character framed, made in the background: a click applies, the arrow in the corner (or the refresh button at the top, for all) makes the preview again, and the right click has Apply Flipped, Refresh Preview and Delete.
### Editing the layout
Turn on Edit (on any rig, generated or not): the automatic layout becomes buttons you arrange, and it is saved in the .tlend file.
- Click a button to select it (Shift adds); drag on empty space to box select. Drag a selected button to move all the selected ones; the small square at the active button's corner resizes it. With Grid on, places and sizes snap to the grid (its step is next to it).
- Button makes one button that selects all the selected bones; One per Bone makes one each; Label makes a text.
- Below, the active button: Label, Shape (rounded, rectangle, circle, diamond or label only), Size, Own Color (else the bone's side color) and its bones (remove one, Add Selected, Replace with Selected).
- Delete, Mirror (.L / .R: the button on the other side gets the mirrored place, the size, shape and label; it is made when missing), Align (left, center, right, top, middle, bottom) and Distribute (even gaps). Front and Side have their own buttons.
- Reset goes back to the automatic layout. Every change is an undo step; renaming a bone renames it in the buttons.
@keymap PICKER
@see pose-tools

## Onion skin and motion paths {#onion-motion}
@tags onion skin ghost path trajectory motion path
The animation overlays button in the 3D view header:
- Onion skin (ghosts): draws the armature on frames before and after (how many, every how many frames, or at the neighboring keyframes), with adjustable opacity.
- Motion Paths: the trajectory of the selected objects or bones, with a point every frame (bigger at keyframes).
- With the pose tools on (Preferences > Animation > Pose and Motion) and Edit Paths on, the same button shows three more tools. Smoothing Brush: dragging over the path smooths the keyframe points under the brush (each point goes toward the middle of its neighbors, by the chosen Strength) and that frame's key changes on the active layer; the first and the last keyframe stay; each stroke is one undo step. Time handle: Alt + dragging a keyframe point sideways takes the key to an earlier or later frame (a frame every 10 pixels), without passing the neighboring keys; right click or Esc cancels. Zoetrope: the character's poses at the neighboring frames drawn side by side (how many Poses, every how many frames and the Distance between them), to read the spacing of the motion.
@see viewport-shading

## Bake action {#bake}
@tags bake constraints visual keys
The Pose > Bake Action menu records a keyframe every frame from the visual result: constraints, IK and AnimGraph become ordinary keys. Choose the frame range, the step, selected bones or all, and whether constraints should be removed. Keys go to the active layer.
@see ik-fk anim-layers

## Character definition {#character-definition}
@tags character definition charmap roles bones map tlmap analyze rig humanoid quadruped chains tail vrm mixamo rigify retarget pose by dragging optional t pose a pose reference pose joint limits knee elbow masses center of mass
An optional tool: it only shows with Preferences > Animation > Pose and Motion > Character Tools on. Off, nothing of it shows or runs, and the usual animation (keyframes, Graph Editor, Dope Sheet, NLA, the rig's IK and FK) stays exactly as it is.
The character definition says what each bone of a rig is (hips, spine, arm, shin...), whatever the rig calls it. It is the base of the tools that work on "a character" in any rig. It lives in the armature's Data tab, in the Character Definition panel:
- Analyze Rig: finds the roles by itself. First from the names (Tlender's auto-rig, Rigify, Mixamo, the Unreal mannequin, VRoid, Character Creator, 3ds Max Biped, Daz, SMPL and common words), then from the shape of the skeleton (the hips are where two mirrored legs and the spine meet, the chest where the arms leave, the hand where the fingers branch) and from the rest pose (the side by X; a lying spine is a quadruped).
- In a control rig (Tlender's auto-rig, Rigify) the role stays on the deforming bone and the FK control that moves it is noted with it.
- Recognized rig systems: the Tlender finds where a rig came from by the bones only that system makes, and knows how to pose it: Tlender's auto-rig, Rigify and Auto-Rig Pro (Blender add-ons), AdvancedSkeleton (Maya), Mixamo and HumanIK (Maya, MotionBuilder, Rokoko and other capture tools), the Unreal mannequin and MetaHuman, VRoid / VRM, Character Creator / iClone / AccuRig, Daz Genesis, Biped and CAT (3ds Max), SMPL, Valve / Source and MakeHuman / MPFB. The panel shows the Rig system. On a control rig (Auto-Rig Pro, Rigify, AdvancedSkeleton) the pose goes to its FK controls, the body moves by the control that carries everything, and a limb in IK (by the rig's own IK/FK switch, as Auto-Rig Pro's ik_fk_switch) is moved through its IK handle and pole. A control rig of another system is found by its constraints: the Tlender follows the deforming bone's constraints to the control that animates it.
- Define step by step (in the correspondence screen and in the Pose by dragging tab): for a rig that was not recognized. The screen asks for one bone at a time (hips, chest, head, arm, hand, thigh and foot of one side): click it in the 3D view (Pose Mode) or in the list. The Tlender fills in the bones between the picked ones (spine, neck, clavicle, forearm, shin and the twists), the other side by the mirror and the fingers. Skip this one leaves a step without a bone; Cancel guide goes back to the map before. Prepare character opens the guide by itself when main roles are missing.
- The report shows the class (humanoid, near human, quadruped, non-human or mechanical), how it was found, how many of the 15 main roles have a bone and which are missing. Roles and Bones lists them, with the confidence of each.
- The class says which motion the rig can take. Humanoid: every main role, a person's proportions and no extra limb; a person's motion fits directly. Near human: a biped with something missing (hands, a head), with extra limbs (four arms, a tail, wings) or with arms and legs outside a person's proportions; it fits with adjustments. Quadruped: a horizontal spine with legs in front and behind. Non-human: three or more pairs of legs (a spider, an insect) or only chains (a snake, tentacles); the legs become the chains leg_1, leg_2... front to back. Mechanical: bones named after machine parts (piston, gear, chain, cable).
- Check Rig: the armature's Check Rig panel also shows the Character Definition section, with the class, the reason for it and the list of what to look at: a main role that is missing (with the reason and the candidate bone), a bone that no longer exists, a role in doubt, a role on one side only, a rest pose that is neither T nor A, hands without fingers, extra limbs and a map without joint limits. Clicking an item selects the bone. Drop the Bones That Do Not Exist from the Map fixes the roles that point at deleted bones.
- What is left in long chains becomes a named generic chain: tail, a quadruped's front legs, tentacles, wings, ears.
- Save Map and Load Map write and read a .tlmap file, to reuse on rigs with the same names. Remove Definition deletes the map.
- Correspondence Screen (a button in the panel): opens a window with the character's silhouette (a person seen from the front, or a quadruped seen from the side) and a dot per role, in the color of its confidence: green is sure, yellow is in doubt, red is a main role without a bone, gray is an optional role without a bone. The fingers sit on two hands beside the body. To fix a role, drag a bone from the list on the right onto the dot, or click the dot and use Use Active Bone (the bone selected in the 3D view or in the list); double-clicking a bone in the list also gives it to the selected role. Clear Role takes the bone away. A role picked this way is marked as picked by hand and does not change when the rig is analyzed again.
- On the same screen: Mirror L > R and Mirror R > L copy the roles of one side to the other (by the bone's name or, without a side in the name, by its place), Put in T Pose, Save Map and Load Map, and Remember for Rigs with the Same Names, which keeps the map in the settings folder: a rig without a map that has the same bone names gets that map when it is analyzed, in any project.
- Known skeletons: Tlender knows the joints of the skeletons motion usually comes in: Kimodo SOMA (30 joints), SMPL and SMPL-X, Mixamo, the Unreal Engine 5 mannequin and the CMU BVH files. When a rig without a map is one of them, Analyze Rig uses the skeleton's ready map instead of guessing (in SOMA, LeftLeg is the thigh; in Mixamo, it is the shin). On the correspondence screen, Known Skeleton and Apply give the ready map by hand, for a rig with extra bones. They are only tables of names: no file of these skeletons comes with Tlender, and SMPL and SMPL-X, which are licensed for research, only serve to read files you already have.
- Preview with a Test Motion (on the correspondence screen and in the Retarget panel): puts beside the character a dummy with the SOMA skeleton stepping on the spot, makes it the retarget's source and switches the preview on. Play the animation and watch the character copy the dummy: a swapped role shows at once. The dummy is an ordinary object, which you delete when you want, and the preview is switched off in the Retarget panel.
- A VRM imported with the option on arrives with the file's humanoid map.
- Reference pose: the panel says which pose the rig rests in (T, A or another, from the angle of the arms) and keeps, for each role, the bone's orientation in the T pose. Put in T Pose poses the bones of the map with the arms straight and horizontal and the legs straight down; Put in A Pose does the same with the arms 45 degrees below. In a control rig the FK controls take the pose (a limb in IK does not follow; switch it to FK first). It is a plain pose: it can be undone, keyed and edited.
- Joint limits: Human Limits gives each role a person's range of motion, measured against the T pose in three angles (flexion, abduction and twist): knee and elbow bend one way only, from 0 to 150 degrees. With a bone that has a role active, the range of its joint shows for editing, with the current angle beside it. The panel says how many joints are outside their limits, and Limit the Pose brings those joints back inside without touching the rest. The limits do not act by themselves: the pose only changes when you ask. The bone's IK limits remain a separate thing.
- Masses and center of mass: Default Masses gives each body part its share of the mass (tables of measures of the human body); Masses from the Mesh measures it from the volume of the mesh the bones deform. With masses, the panel shows the center of mass of the current pose, in the armature's space.
The map is saved in the .tlend with the armature. It is information only: it changes neither the evaluation of the rig, nor the keys, nor the file of who does not use it.
@see autorig pose-tools picker pose-drag retarget

## Pose by dragging {#pose-drag}
@tags pose by dragging handles pins full body ik fbik feet on the floor mirror reset region fingers fist drag hand foot hips chest head elbow knee optional auto key
Optional tool: it only shows with Preferences > Animation > Pose and motion > Character tools on. Off, there is no tab, handle or shortcut of it, and Pose Mode is exactly what it always was.
With it you pose the character by dragging a hand, a foot, the hips, the chest or the head, and the whole body follows. What comes out is a plain pose: rotations on the bones (and the place of the hips), the same you would make turning bone by bone, and with Auto Key on plain keyframes on the active layer, editable in the Graph Editor, the Dope Sheet and the NLA.
- Enter Pose Mode and open the Pose by Dragging tab of the 3D view's side panel (N). If the rig has no character definition yet, Prepare Character analyzes the rig and gives it the human limits and the default masses (once; it stays on the rig).
- Check Pose by Dragging: the handles show over the character. The left side in a warm tone, the right in a cool one, the middle in yellow. The smaller handles are the elbow and knee hints.
- Dragging a handle moves that part and the body gives what it takes. Alt + drag turns the handle in place (a hand, a foot, the head to look, the hips). Right click or Esc cancels and the pose comes back. Every drag is one undo step.
- Clicking a handle pins or releases it (it turns into a square). A pinned handle stays in place while the others are dragged; a pinned hand, foot or head keeps its orientation too. Pin Both Feet and Release All are in the tab.
- Elbow or knee hint: drag it to choose which way the limb bends; the hand or the foot stays where it is.
- Feet on the Floor (on): a foot that is on the floor stays planted while another part is dragged, the hips come down when the leg does not reach and no foot goes below the Floor Height.
- Steady Torso (on): dragging a foot or a hand, the hips and the chest keep the direction they had and the limb bends; a foot past the leg's reach stops at the leg's limit instead of turning the body, and a hand only turns the torso as much as it needs to arrive. On a control rig the tool is also lighter: the whole rig is only evaluated again when a control depends on what was just written.
- Live Mirror: the handle of the other side follows, mirrored in X.
- Joint Limits (on): the limits of the Character Definition hold. With a foot planted and the limits on, crouching straight down stops when the ankle reaches its limit, as a person's does; take the hips a little back or turn the limits off.
- Balance: keeps the center of mass over the planted feet. Fingers Follow: the fingers give way too when the hand is dragged.
- Mirror Pose: copies one side to the other or flips the whole pose.
- Reset by Region (whole body, arm, leg, spine, neck and head, the fingers of each hand): to the Reference pose (T pose), to the rig's Rest or to the Previous Key (the pose of the last keyframe before the current frame).
- Fingers: Open Hand, Relaxed, Fist, Point, Pinch and Grab, for one hand or both, with a Weight (0.5 of Fist is half a fist).
- On a control rig (Tlender's auto-rig, an imported Rigify) the pose goes to the controls, and so do the Auto Key keys: the FK controls of a limb that is in FK, the IK control and the pole of a limb that is in IK, the torso for the hips. The inner bones of the rig get no keys. The Control Rig section of the tab has: Respect the Rig's IK (on: a limb in IK stays in IK and the tool moves its IK control and pole, without changing the rig's mode), Bake on the Bones (the deform bones take the pose and the keys too, so the pose stands without the rig) and Switch Limbs to FK (puts in FK what the rig has in IK, keeping the pose). On the auto-rig, a spine that is on its curve (IK_FK 0 on the torso) stays as it is and the body adjusts through the torso, the arms and the legs; with the spine in FK it gives way too. On Rigify, Auto-Rig Pro and AdvancedSkeleton rigs a limb in IK is moved through the rig's own IK handle (foot_ik.L, c_foot_ik.l, IKLeg_L...) and its pole.
- Character Picker and Rig Panel: with the tool on, Alt + click on a button of the Character Picker pins or releases the handle of that control (an FK control, the IK control of a hand or a foot, the pole, the torso) and the pinned button gets a dark frame; a click without Alt selects as always. The Rig Panel tab has the Pose by Dragging Handles checkbox and, on a control rig, Respect the Rig's IK. The handles show in the color the rig gives the control.
- Where the tool shows in each interface mode (only with the pose tools on and an armature in Pose Mode): a button in the 3D view's toolbar (T), which in the Maya profile is the Tool Box; in the Maya profile, buttons at the end of the Shelf's Animation tab (Pose by Dragging, Pin Both Feet, Release All) and, in the Channel Box, the handle picked (which one, Pinned, and where it is); an entry at the end of the Pose menu; and, in every profile, a right click on a handle opens its menu (Pin or Release, Mirror This Side to the Other, Reset the Region to the Reference Pose, Pin Both Feet, Release All). The animation menus, buttons and shortcuts that were there stay where they were.
- Locks in Time (in the same tab): pick the foot or the hand in Pin, the Start, the End and the Transition, and Lock over the Range holds that part where it is at the Start frame until the End frame, with the body adjusting frame by frame (the joint limits hold); a foot that slid stays still. Reach: after dragging the hand or the foot at a frame, Reach takes that change to the frames around it, fading smoothly out to the Radius. Both write plain keys on an additive layer named Locks, made when there is none: the layer's weight blends the correction with the animation below, which does not change, and deleting the layer undoes it. On a control rig the keys go to the controls.
The face stays out: the jaw and the eyes are not part of it, the head only turns. The pins and the options are for the session and do not go to the file.
@see character-definition pose-tools anim-layers keyframes

## Retarget {#retarget}
@tags retarget retargeting animation another character mocap capture source target roles chains scale hips feet hands foot contact sliding layer preview optional
An optional tool: it only shows with Preferences > Animation > Pose and Motion > Character Tools on. Off, the panel does not exist and nothing of it runs.
Retargeting puts one character's animation on another, even when the rigs have different bone names, bone orientations, proportions and numbers of bones. Both need a character definition (Analyze Rig). The Retarget panel is in the armature's Data tab, below Character Definition; the panel's armature is the target.
- Source: pick the armature that has the motion (an imported clip, another character). If it has no character definition, Analyze the Source makes one.
- How it works: each bone of the target takes the turn the source's bone of the same role made from the T pose, so each rig's rest pose (T or A) and the roll of its bones do not matter. The spine, the neck and chains with the same name (a tail) work with different numbers of bones: the turn is spread along the chain. The hips move in proportion to each character's hip height.
- Feet by Reach (on): after the rotations, the feet go exactly to where the source's feet are, at the target's scale, and the legs adjust. This is what keeps the feet in place when the legs have other proportions.
- Hands: As the Rotation Leaves Them; Reach from the Shoulder (the default: the hand stays in the same direction and at the same fraction of the arm's reach as in the source); Place in Space (for hands that touch the floor or an object).
- Hold Feet in Contact (on): a foot that is low and still is held where it landed for as long as the contact lasts, and does not slide. When it leaves the floor, what is left fades in a few frames.
- Do Not Cross the Floor (on): no ankle goes below the height it has with the foot on the floor.
- Fingers: retargets the fingers when both rigs have them. Joint Limits: makes the target's limits hold while the feet and the hands are adjusted (off by default, so the clip comes in as it is).
- Preview: shows the target in the retargeted pose of the current frame, without keys; change the frame or play the animation to see it. Switching it off gives back the pose it had. Put the Source Beside moves the source object beside the target, to see the two together.
- Switch the Rig to FK (only on a control rig): before writing, switches to FK the limbs and the spine the rig has in IK, keeping the pose, so that every joint takes the motion. Off, the rig stays as it is: the limbs in IK are moved through their IK controls, and what the rig does not let be posed (the auto-rig's spine in its curve mode) stays as it was; the panel's report says how many joints were left out.
- Retarget to a New Layer: writes the range from Start to End (every Step frames) on a new animation layer named after the source. They are plain rotation keys (and location keys on the hips), editable in the Graph Editor and the Dope Sheet; the layer's weight blends the result with what is below, and deleting the layer undoes it all. On a control rig (Tlender's auto-rig, Rigify) the keys go to the controls.
With equal proportions the result is the source's, joint by joint. With different proportions the feet and the hands stay on their targets and the joints in between (knees, elbows) stay where the lengths of the target's bones allow.
@see character-definition pose-drag anim-layers keyframes bvh

## BVH (Motion Capture) {#bvh}
@tags bvh mocap motion capture import export clip json contacts feet retarget drop file optional
An optional tool: it only shows with Preferences > Animation > Pose and Motion > Character Tools on. Off, the BVH entries do not exist.
BVH is the text format of motion capture clips: a skeleton and a row of numbers per frame. With the tools on, File > Import and File > Export get the entry BVH Motion Capture (.bvh), the Retarget panel gets Import BVH and Export BVH, and a .bvh file can be dropped on the window.
- Import: the clip becomes a new armature, named after the file, with a bone per joint and plain keys (rotation on every joint, location on the joints that have position channels). The file usually comes in centimeters and Y up; Tlender converts it to meters and Z up (the scale is guessed from the skeleton's size).
- With a character that has a character definition as the target (the active armature, or the Retarget panel's): if the clip is of another rig, the clip's armature is analyzed, becomes the retarget's source and the clip is retargeted onto the character on a new layer; if the clip is of the same rig (its joints are named as the character's bones), the keys go straight to it, on a new layer. All of it is one undo step.
- JSON beside the file: a file with the same name and the .json extension brings what a BVH does not hold: fps, number of frames, source skeleton and the feet's contacts per frame. When it exists, the retarget uses those contacts to hold the feet.
- Export: writes the armature's animation over the scene's range, a joint per bone (on a control rig, only the deforming bones), in centimeters and Y up, with the JSON beside it. Reading it back gives the same joints in the same places.
A BVH keeps only the joints and their turns: the tip and the roll of each bone are not in the file, and the bones of the imported armature point at the child joint.
@see retarget character-definition anim-layers motion-check

## Video mocap (Mocap tab) {#mocap}
@tags mocap motion capture video webcam phone drone camera sync calibrate track clean apply face body fingers hands qr code take tlmocap skeleton retarget arkit
The Mocap tab takes the motion of the body, the fingers and the face from ordinary videos: files, the PC's webcam and phones running Tlender Mobile, one or several at once (more cameras, better). A 6-step assistant sits in the bar at the top; each step's number turns green when done, blue while it runs, yellow when an earlier step changed and red when it failed. The default does everything by itself: a step runs the first time it is opened, and Do everything runs from the start to the cleanup. Every step can be redone without losing the others; the fine tuning stays folded.
- 1. Sources: drag videos onto the tab or use Add videos. Webcam opens the device's camera and Record records; Phones shows a QR code: point the phone's camera at it (Tlender Mobile opens and becomes a camera of this PC over Wi-Fi, already on the same clock). Each source is a card with a thumbnail and the role Body, Face or Both, suggested by itself (a big face = Face). The first time, the AI networks are downloaded (Download models); they never come in the package.
- 2. Sync: the sources on a timeline with the sound's waveform and the person's motion, lined up by the sound, the light (a flash) and the motion, with each one's confidence. Dragging a source fixes it by hand; Mark clap lines them all up at the cursor's instant (a clap, a slate).
- 3. Calibrate: with 2 or more fixed cameras they are found from the actor's own body, no chart; the 3D view shows the cameras around them. The actor's height gives the scale (automatic: 1.75 m). With a single camera the floor and the depth come from the tracking.
- 4. Track: the skeleton over each video and in 3D, the fingers (several cameras) and the face's ARKit shapes. The bar below paints each span green (good), yellow (fair) or red (bad), and the reason shows on hover: occlusion, out of frame, blurry or dark, nobody in frame, few cameras.
- 5. Cleanup: smooths without blurring the hits, locks the feet on the floor and the still hands, and lets nothing go through the floor. For a bad span, drag on the bar with Shift (on touch, just drag) and use Redo this span only, Bridge over the span or Smooth the span. Before and after shows both.
- 6. Apply: the body onto the ready skeleton Mocap Tlender or onto a character with a character definition (retarget), the face onto a mesh with the ARKit shapes, on a new animation layer. Save the take keeps the original (.tlmocap: sources, sync and results) to apply it again to another character.
- On Tlender Mobile it is the same tab, made for touch: the phone records, becomes a camera of a PC (by the QR code or by the address) and runs the same steps.
@see retarget character-definition live-capture anim-layers

## Motion Check {#motion-check}
@tags motion check check motion foot sliding joint popping foot through the floor limit exceeded fix layer correction go to frame optional
An optional tool: it only shows with Preferences > Animation > Pose and Motion > Character Tools on. Off, the panel does not exist.
The Motion Check panel is in the armature's Data tab, below Retarget. Check Motion plays the scene's range through the character definition and lists what looks wrong:
- Foot Sliding: a foot on the floor moving along it (cm/s). A step taken low and fast does not count.
- Joint Popping: a joint that turns a lot in a single frame and comes back, or whose quaternion changes sign (the same pose written with the opposite sign, which makes the interpolation go the long way round).
- Foot Through the Floor: the ankle below the height it has with the foot on the floor (cm).
- Joint Limit Exceeded: a joint beyond its limit in the Character Definition (degrees), for instance a knee bending backward.
Clicking an item goes to its worst frame and selects the bone. Fix (on each item) and Fix All write the correction as plain keys on an additive layer named Correction, made when there is none: the sliding foot is held where it landed for as long as it stays on the floor, the foot through the floor comes up (the body with it), the popping joint goes from the frame before to the frame after without the jump, and the joint beyond its limit comes back inside it. The animation below does not change; taking the layer's weight down or deleting it undoes the corrections.
@see character-definition retarget anim-layers

# AnimGraph {#animgraph}
The AnimGraph builds animation from clips and rules, like the animation graphs of game engines.

## What is the AnimGraph {#animgraph-overview}
@tags animgraph graph states logic locomotion
An AnimGraph is a node graph that computes an armature's pose every frame: it plays clips (actions), blends, switches state from parameters and applies IK, look at and springs.
- Create one in Properties > Object > Animation > AnimGraph (+) and turn on "AnimGraph Active".
- On the timeline the result is deterministic: jumping to a frame gives the same pose as playing up to it. Parameters can have keyframes.
- In the live preview, the graph runs in real time and you change parameters with controls and keys.
Turning "AnimGraph Active" off returns the armature to rest plus its own keys.
@see animgraph-editor animgraph-nodes

## AnimGraph editor {#animgraph-editor}
@tags editor nodes link add animgraph
The AnimGraph workspace shows the editor. On the left are the Parameters and Details tabs; the graph is in the middle.
| Shortcut | Action |
|---|---|
| {key:AGE_ADD} or right-click | Adds a node (with search). |
| {key:AGE_DELETE} | Deletes the selected nodes. |
| {key:AGE_DUPLICATE} | Duplicates. |
| {key:AGE_SELECT_ALL} | Selects all. |
| {key:AGE_FRAME_ALL} | Frames the graph (or the state machine). |
| {key:AGE_ENTER} | Enters or leaves the active state machine. |
Drag from an output to an input to link; plug the final pose into the Output Pose. During playback each node shows its current weight and time and active links light up.
@see animgraph-nodes state-machines animgraph-params

## AnimGraph nodes {#animgraph-nodes}
@tags clip blend space blend additive mirror ik look spring value
| Group | Nodes |
|---|---|
| Pose sources | Play Clip, Clip at Time, Random Clip, Blend Space 1D and 2D (clips synced by phase), Keyed Animation, Rest Pose. |
| Blends | Blend Poses, by bool, by index, Layered Blend per Bone (an arm waving over a run), Make Additive and Apply Additive, State Machine. |
| Procedural | Mirror Pose, Time Speed, Two Bone IK, Look At, Transform Bone, Spring (jiggle, in world space). |
| Values | Parameter, Math, Map Range, Compare, Logic, Graph Time, Smooth Value, Oscillator. |
The Details panel shows the active node's settings (clip, bones, axes, speed, loop, mirror...).
@see state-machines animgraph-params

## State machines {#state-machines}
@tags state transition condition crossfade inertialization any state
A State Machine switches poses by rules. Enter it with {key:AGE_ENTER} or a double-click.
- Each state has a clip (or the node input of the same name) and a speed. One of them is the Entry State.
- Transitions connect states: conditions on parameters (all must hold), exit time, blend duration and whether it can be interrupted.
- Any State: transitions that leave from any state (jump, die...).
- Blend: crossfade (both poses evaluated) or inertialization (only the new state, and the difference decays: cheaper and no foot sliding).
During playback, the active state lights up and the running transition shows its progress.
@see animgraph-params animgraph-editor

## Parameters and live preview {#animgraph-params}
@tags parameter float int bool trigger key live record
Parameters tab: create Float, Integer, Boolean or Trigger parameters and use them in nodes (Parameter node) and in conditions.
- A parameter's value can have keyframes (button beside it): the graph follows the timeline. An animated value shows in green, and changing it inserts a keyframe on the current frame.
- Settings: range (min/max) and the + and - keys for live control.
- The header's play button starts the live preview: the graph runs in real time and the keys change the parameters.
- The record button, with the timeline playing, turns the live values into keyframes.
@see animgraph-overview state-machines

# Particles and physics {#physics}
Particle systems, force fields and collision.

## Particle systems {#particles}
@tags particles system emitter rain sparks dust explosion smoke swarm snow fountain preset millions gpu
A particle system emits points from a mesh (the emitter), like Blender's particle system. Each system is a Particle System item in the emitter's modifier stack, and its settings are in Properties > Particles.
- Add > Particles creates an emitter set up for an effect: Rain, Sparks, Dust, Explosion, Smoke (points), Swarm, Snow and Fountain. On an existing object: Particles tab > + and pick a Preset.
- Emission: number of particles, start and end frames, lifetime and random lifetime. Particle n is born at start + (end - start) x n / number, always at the same place and time: the simulation is deterministic.
- Source: vertices, faces (by area with Even Distribution) or volume; Jittered spreads them evenly, Random draws them.
- Velocity: along the normal, the tangent, the object's axes, the emitter's own motion and random (m/s).
- Newtonian physics: mass, size, drag, brownian, damping, charge and the integrator (Euler, Midpoint, RK4, Verlet); Timestep (0.04 s per frame, as in Blender) and subframes. None: the particles follow the emitter. Swarm: separation, alignment, cohesion, goal and predator rules.
- Rotation: initial orientation, random, phase and angular velocity.
- Viewport display: Point, Rendered (what the render shows), Circle, Cross, Axes, Sphere (of the particle size) and Object (the render's object or collection, even when the render is something else); color by material, velocity or age; display percentage. Objects are instanced on the GPU; above the Triangle Budget the viewport shows only part of the particles.
- Render: Spheres (Halo, of the particle size, with the material of the chosen slot), Object (a copy of the object at each particle) or Collection (one object of the collection at each particle: in sequence, Pick Random, or Use Count with how many times each object comes; Whole Collection puts the whole collection at each particle). Object Rotation and Object Scale keep the object's own rotation and scale, as in Blender. Turn Show Emitter off to see only the particles in the render.
- Particle Collisions: the particles push each other (topic below).
- Simulate on the GPU (on): the viewport simulates and draws millions of particles on the graphics card, without going through the CPU. Swarm and the expression run on the CPU.
| Physics | What it is |
|---|---|
| Newtonian | Scene gravity, force fields, drag and collisions. |
| None | They stay attached to the emitter. |
| Swarm | They fly in a flock (boids), avoiding collisions. |
> The numbers match Blender 5.1's under the same conditions (gravity, integrators, fields, bounces).
@see particle-modules force-fields particle-cache collision

## Modules and expression {#particle-modules}
@tags modules niagara turbulence curl noise vortex attractor wind drag speed limit ground kill box size color life expression wrangle houdini
Modules are forces and rules of this system only, in order, like Niagara's modules: Properties > Particles > Modules > Add Module. Positions are in the emitter's space.
| Module | What it does |
|---|---|
| Turbulence | Curl noise (swirls without sources or sinks): strength, scale, speed and octaves. |
| Vortex | Spins around an axis and pulls toward it. |
| Attractor | Pulls toward a point, with a radius. |
| Wind | Drags toward the wind's speed, with gusts. |
| Drag | Slows down (linear and quadratic). |
| Speed Limit | Maximum and minimum. |
| Ground | A plane in Z that bounces, with friction, or kills. |
| Kill Box | Kills inside or outside a box. |
| Size / Color over Life | From birth to death, in every display mode and in the render: spheres and instanced objects without a material take the module's color; in a material, Particle Info > Color or Object Info > Color read it. |
| Expression | Turns the Expression panel on. |
- Expression: one assignment per line, like Houdini's POP Wrangle: `vz = vz + 2 * sin(t)`. It writes px py pz vx vy vz size and also reads age, life, id, t and rand. It runs on the CPU after each step.
@see particles

## Force fields {#force-fields}
@tags force field wind vortex magnetic harmonic charge lennard jones turbulence drag falloff gravity
Add > Force Field creates an empty with a field, as in Blender; on any object, Properties > Physics > Force Field.
| Type | What it does |
|---|---|
| Force | Pushes (positive strength) or pulls (negative) from the center; with 1/r² like gravitation. |
| Wind | Blows along the object's Z, from its plane. |
| Vortex | Spins around the object's Z. |
| Magnetic | Deflects moving particles. |
| Harmonic | A spring to the center, with damping and rest length. |
| Charge | Attracts or repels by the particles' charge. |
| Lennard-Jones | Repels up close, attracts from afar. |
| Turbulence | Noise with a size. |
| Drag | Slows down, linear and quadratic. |
- Falloff: Sphere, Tube or Cone, power, minimum and maximum distances, Z direction (both sides, +Z only or -Z only), noise and flow.
- The weights of each type are on the system: Particles > Field Weights (gravity too).
- The scene's gravity (-9.81 m/s² on Z) is in Physics > Scene Gravity.
@see collision particles

## Collision {#collision}
@tags collision bounce damping friction permeability stickiness kill collider
A mesh with the Collision modifier (Properties > Physics > Collision) makes particles bounce off it.
- Damping (0: a perfect bounce), friction, their random versions, permeability (chance to pass through), stickiness and Kill Particles.
- On the system: Integration and Collision > Collide with collision objects, Collide by size (the radius is the particle's size) and Die on hit.
- The mesh counts as it is at the frame (deformed, animated).
@see force-fields particles particle-collision

## Particle collisions {#particle-collision}
@tags collision between particles self collision stack pile sphere radius shape object elasticity friction stickiness dem pbd
With Properties > Particles > Particle Collisions on, the particles of the system push each other and pile up. It is a position-based contact solver (like FleX and the Houdini contacts) on a grid made again every substep, the same on the CPU and the GPU, and deterministic.
- Sphere shape: the radius is the particle size times a factor, or a Custom Radius.
- Object Shape: the particle collides by the shape of the instanced object (or of a chosen Shape Object; in a collection, each particle by its own object). The shape becomes a set of spheres (Spheres per Shape, up to 64): more spheres follow the surface better and cost more. The panel shows the shapes' mean error. With Rotation on, the particles turn with the contacts.
- Elasticity (0: they stop, 1: a full bounce), Friction, Damping, Stickiness (the particles stay together) and Iterations (more = firmer piles).
- Collide with Systems: the systems earlier in the list become obstacles of this one (they don't feel this one). With them the simulation runs on the CPU.
- Works with mesh colliders, the cache and the bake, on the CPU and on the GPU.
@see particles collision particle-cache

## Cache and bake {#particle-cache}
@tags cache bake memory disk frames jump determinism checkpoint
Each frame's state is kept: going back on the timeline doesn't simulate again. With many particles, the memory (Cache > Memory) keeps one frame every so often and the ones in between are simulated again from the one before: the result is identical.
- Changing a setting, the emitter, a field or a collider clears the cache: the next frame shown simulates again.
- Bake freezes the system: every frame of the cache range, in memory or in a folder (Disk Cache: next to the .tlend file, in <file>_particles). Free Bake simulates again.
- On the GPU, the state and its checkpoints stay on the card; the render (F12) reads the frame from the GPU.
@see particles

## Liquids {#liquids}
@tags liquid water fluid flip apic mantaflow liquigen domain emitter collider whitewater foam spray bubbles viscosity honey lava surface tension dam break
Water and other liquids simulated in real time (FLIP/APIC on the GPU, or on the CPU), like Blender's Fluid of type Liquid. A mesh becomes a **Domain** (the box the liquid lives in; its mesh becomes the liquid's surface at every frame), a **Flow** (where the liquid comes from or leaves through) or an **Effector** (an obstacle, which may move or be a character with an armature).
- Physics > Liquid turns it on for a mesh: the scene's first becomes the Domain, the next ones Flows; change the type in the panel.
- Add > Simulation > Liquids has ready-made scenes (dam break, droplet, ball splash, waterfall, fountain, honey, lava, mercury, toothpaste, goo, caustics pool, boat wake, crossing streams, wall splat, cube fill, waves). Object > Quick Effects > Quick Liquid turns the selected meshes into water inside a domain.
- Play the timeline (Space): each frame simulates and stays in the cache; going back shows the cache, jumping ahead simulates the frames between. Changing a setting outdates the cache until it simulates again. Bake keeps every frame (memory or disk).
- A bake to disk writes each frame as soon as it is simulated (on a thread, while the next frames simulate), without keeping the whole bake in memory until the end; on the GPU, the start of each substep and the first conjugate gradient chunk go in one submission (fewer waits on a busy GPU).
- Flow: Geometry fills once at the start frame, Inflow emits every step (with an initial velocity, along the normal or the object's motion), Outflow drains. Effector: Invert makes it a container; Planar for thin objects; Floats for an active rigid body (the buoyancy goes back to it).
- Liquid Kind (Water, Oil, Honey, Goo, Lava, Toothpaste, Mercury) sets viscosity, surface tension and FLIP/APIC at once.
- Whitewater: spray, foam and bubbles are born where air is trapped, at wave crests and where there is energy; they show as white points in the view and go out in the PLY.
- Display shows the mesh, the particles (coloured by velocity, viscosity or age) or both.
- Export and import: particles and whitewater as PLY (position, velocity and type), the surface as OpenVDB (level set + velocity), sequences of the cache range; every frame's mesh goes out with File > Export > Alembic. Import Particles (PLY) puts the points in as the start frame's liquid; Import VDB as Mesh makes a mesh of a level set or density.
- Moving the domain, a flow or an effector (G/R/S or the manipulator) doesn't simulate in the middle of the drag: the current frame goes along with the domain. On release the liquid is simulated again a slice at a time between UI frames (the Simulating task shows in the corner), without freezing. After a bake the liquid stays with its domain: moving or rotating the domain carries the bake along, without simulating.
- Effector > Adhesion: the liquid near the object sticks to it, goes along with its motion and runs off slowly. The object gets the "wetness" attribute (1 where the water touches it, drying over the Drying Time), which the material reads with the Attribute node; every cached frame keeps its own.
- With an object selected, Add > Simulation > Liquids builds the scene where it is (the domain's base at the object's base).
> The resolution is the number of cells along the domain's longest side. 64 is quick for trying; 128 to 256 gives fine splashes (millions of particles on the GPU).
@see physics collision force-fields particle-cache
## Voxel fluids {#voxel-fluids}
@tags voxel voxels blocks minecraft water lava gas smoke steam infinite source levels mass cellular automaton cubes
Liquids and gases simulated block by block, like in Minecraft. A mesh becomes the **Domain** (the box of blocks; its mesh becomes the blocks of every frame, drawn like Minecraft's water: sloped top, the faces between blocks of the same fluid hidden), a **Source** (makes or removes fluid where it is) or an **Obstacle** (solid blocks).
- Physics > Voxels turns it on for a mesh: the scene's first becomes the Domain, the next ones Sources; change the type in the panel.
- Add > Simulation > Voxels has ready-made scenes (block cascade, filling pool, block lava, block smoke, heavy gas, hot spring, infinite water). Object > Quick Effects > Quick Voxel Liquid/Gas turns the selected meshes into sources inside a domain.
- Block World: Block Size in meters (Max Blocks caps the longest side). With **Every Mesh Is Solid**, every visible mesh inside the domain becomes solid blocks (the block's center inside it; parts thinner than a block, like planes and thin walls, hold the fluid too). Walls: the open sides let the fluid out (the gas leaves by the top).
- Liquid, **Levels (Minecraft)** rule: the source never runs out; each flowing block loses one level per block (Reach: water 7, lava 3), falls straight down and only spreads sideways over something solid, heading for the nearest drop (Drop Search: water 4, lava 2). Infinite Sources: a block between two sources, over the ground, becomes a source. Removing the source dries the water up.
- Liquid, **Mass** rule: each block holds an amount that falls, evens out with its neighbours and goes up when squeezed: the volume is kept and a basin fills level.
- Gas: a density per block that rises (positive Buoyancy: smoke, steam) or sinks (negative: heavy gas), spreads and fades (Dissipation per second). Solids and liquid hold the gas; liquid entering a block pushes its gas up.
- Updates per Second: the pace of the liquid and the gas (Minecraft's water: 4; lava 2/3). Every update is in integers and deterministic: the same result on any machine.
- Source: Makes liquid or gas; Always (source blocks that never run out where the object is, animated too), Fill Once (at the start frame: with Levels, a lake of sources) or Drain (empties the blocks).
- Materials: the domain's 1st is the liquid's, the 2nd the gas's. The "density" attribute (Attribute node) holds the liquid's height and the gas's density: the presets drive the gas's alpha with it.
- Play the timeline (Space): each frame simulates and stays in the cache (exact); going back shows the cache, jumping ahead simulates the frames between, changing a setting outdates it. Bake freezes every frame.
> 0.25 m blocks in a domain of a few meters simulate at once; 64³ blocks play at ~10 ms per frame.
@see liquids smoke physics
## Rigid bodies {#rigid-bodies}
@tags rigid body physics fall stack domino bounce friction mass density passive active animated collision shape world cache bake
Objects that fall, bounce, stack and push each other. Object > Rigid Body > Add Active (or Properties > Physics > Rigid Body) and a ground with Add Passive; press Space. The settings and numbers are Blender's (Rigid Body World and the Rigid Body panel), on Tlender's own solver built for many bodies.
- Type: Active (moved by the simulation) or Passive (still, or Animated: follows its own animation or the armature and pushes the active ones). Turning Dynamic off keeps an active body still until it is turned on in the animation.
- Shape: Box, Sphere, Capsule, Cylinder, Cone, Convex Hull, Mesh (for passive bodies with concave shapes; Deforming follows the deformed mesh) and Compound (the children with rigid bodies, or the mesh in convex pieces).
- Friction and Bounciness (combined by multiplication, as in Bullet), Margin, Collision Collections (only bodies sharing a collection collide), Deactivation and Damping.
- Calculate Mass: the mass from the shape's volume and a density from Blender's table (Concrete, Steel, Wood...).
- Rigid Body World (in the panel): Substeps per Frame (10, as Blender), Iterations, Speed, frame range, Sleep at Rest (resting bodies cost nothing), Scaled Inertia, cache memory and the Show Collision Shapes and Show Contacts overlays.
- Every frame played is cached: going back on the timeline does not simulate again and jumping forward simulates the frames in between. Bake stores every frame (in memory or in a folder, with Bake to Disk); Bake to Keyframes (Object > Rigid Body) replaces the simulation with keys.
- Apply Transformation leaves the objects where the simulation put them.
- Add > Simulation > Rigid Bodies has ready-made scenes: Dominoes, Box Stack, Falling Spheres, Demolition, Hanging Chain and Chain. Object > Quick Effects > Fall with Physics drops the selected objects onto a ground.
@see rigid-constraints collision

## Rigid body constraints and chains {#rigid-constraints}
@tags rigid body constraint joint hinge point slider piston spring motor break glue chain link
A constraint holds two rigid bodies together: Properties > Physics > Rigid Body Constraint on an empty (or Object > Rigid Body > Connect with the selected bodies, which creates the empties).
- Blender's types: Fixed, Point, Hinge (turns around Z), Slider (moves along X), Piston, Generic (limits per axis), Generic Spring (springs per axis, Blender 2.7 or 2.8) and Motor (linear and angular target velocity with a max impulse).
- Limits in meters and degrees in the empty's space; Disable Collisions between the two bodies.
- Breakable: the constraint lets go when the impulse goes over the Threshold. Quick Effects > Glue with Breaking holds the selected objects this way.
- Connect: Selected to Active, or Chain by Distance (each body to the nearest one).
- Chain (Object > Rigid Body > Chain): links from the cursor downwards, between two selected objects (pinned to them if they have rigid bodies, trimmed at their surfaces) or along a selected curve. Each link sits at 90° to its neighbour with its tip inside the neighbour's hole: the link joint lets the tip slide in the hole, limits the twist and the tilt and has the friction of metal, so the chain does not spin by itself, come apart or pass through itself; the links weigh like steel by their size and thickness.
@see rigid-bodies
## Deformable terrain {#deformable-terrain}
@tags terrain sand earth mud snow gravel granular mpm trail footprint rut sink creature heightfield deformable
With Properties > Physics > Deformable Terrain (or Add > Simulation > Terrain), a mesh becomes a terrain of sand, wet sand, earth, mud, snow or gravel that sinks, flows and keeps the marks of what touches it: objects with Collision, rigid bodies and characters deformed by an armature.
- The terrain stays a heightfield (a height per column over the mesh, which it deforms). Where something touches it, the top layer (Active Depth) wakes up as particles (MLS-MPM on the GPU, or the CPU), in tiles of 8×8 columns; once what woke stops moving it goes back into the heightfield. Mass is conserved: the grains become height where they landed.
- Materials: sand (Drucker-Prager), earth and wet sand (with cohesion), mud (viscoplastic: flows slowly and keeps ruts), snow (packs and breaks) and gravel. Friction, Cohesion and Wetness change the behavior; Grain Size is the resolution (smaller grains = more particles).
- Trails mode (light): no particles; what presses sinks the terrain to its bottom, a share of the volume goes to the rim (Compaction), the rest packs, and Elasticity gives some back when released. Good for footprints and wheels in big scenes.
- Display: the loose grains show over the terrain (Loose, All or None); in the render (F12) they are spheres with the terrain's material.
- The terrain's material reads the attribute image "granular:<object>:attrs" (R disturbance, G trail depth, B age, A wetness) through a Non-Color Image Texture node; the preset already builds disturbed color, wetness and relief with it.
- It simulates while the timeline plays and keeps the frames in the cache (Cache > Memory); a jump simulates the frames in between. Bake writes every frame (in memory, or next to the .tlend in <file>_granular).
- Dynamic rigid bodies that fall on or rest on the terrain get the sand's push back (two-way): the weight of the sand on them and its support under them.
- Creature Coming Out of the Ground: the preset makes a terrain and a rigged creature that rises from inside it.
- Adhesion: mud (0.7), wet earth and snow stick to the objects that go in and out of them, stay on their surface and fall off little by little; dry sand and gravel don't stick.
- Moving the terrain or a collider doesn't simulate in the middle of the drag; on release the terrain is built again and simulated a slice at a time, without freezing. A baked terrain carries its bake along when it is moved. With an object selected, Add > Simulation > Terrain makes the terrain under it (larger than the object).
- Splashes: what falls fast on the terrain throws material up and out (Splashes, from the Splash Minimum Speed on); in the Trails mode they are clods that fly and fall back, adding to the ground where they land (mass is kept); in the Particles mode the grains beside the impact are thrown by the simulation itself.
- Spike Limit: the terrain's surface rises no more than this above its neighborhood. Material carried up by an object coming out of the ground (mud stuck to a creature) or flying shows as loose grains and mounds on top, without stretching the terrain's mesh into a column; when it falls it becomes ground again.
@see collision particle-cache
## Burning and the wet layer {#burn-wet}
@tags burn fire flame ember char charcoal paper consume ash wet wetness water dry layer material rain
Properties > Physics > Burn (or Object > Quick Effects > Burn / Burn Like Paper, or Add > Simulation > Burn and Wet) puts the Burn modifier on a mesh: a fire front travels over the surface from where it starts.
- Ignition: near an object (an empty, a torch: it lights everything within the Radius along its path), a vertex group (weight above one half lights at the start), the flames of the fire simulations (what the flame touches lights, above the Flame Threshold) and the embers of other burning objects (within the Catch Distance: fire goes from one object to the next).
- The front moves at the Speed (m/s), faster upward (Climb), with a Noise that makes it irregular; each point burns for the Fuel (seconds; the Fuel Group gives the amount per vertex, 0 does not burn). What is wet (the liquids' wetness attribute or the wet layer) burns slowly or not at all (Wetness Resistance).
- Char: a scorched ring darkens ahead of the front, the ember glows white and orange at the front (Ember Width, Ember Temperature: blackbody) and what burnt stays black, keeping its shape. Consume Like Paper: a ring darkens, the glowing rim eats the object (Consume Delay), the edge Curls up and the consumed faces leave the mesh until nothing is left.
- Look: with Burnt Layer over the Materials, the Burnt node is laid over every material of the object (char and scorch colors, ember strength, edge noise); in the render, the Rendered viewport and the Real-Time engine. The "char", "ember", "burn" and "temperature" attributes stay on the mesh for your own materials (the Burn Info node).
- Fire and smoke: with Feed the Fire the front emits fuel, heat and flame into the scene's smoke domains; Fire Domain Around It makes one. The Burning Paper and Charring Log presets come with the domain.
- The state is an ignition time per vertex: going back on the timeline shows the earlier frames without redoing anything; changing the settings starts over.
- Wet Layer (Properties > Physics > Wet Layer, or Object > Quick Effects > Wet Layer / Soak): where the surface is wet (the Attribute, the liquids' "wetness"), a Wet Material of your choice is mixed over the materials, or the water film: it darkens (Darken), shines (Roughness) and can have a Tint (muddy water). It dries over the Dry Time after the water leaves; Wet Everywhere makes the whole object wet. Edge and Noise break up the stain's edge.
- Nodes: Wet Layer (a shader over another by the wetness), Burnt (the shader with char, embers and the consumed part) and Burn Info (the attributes).
@see liquids smoke deformable-terrain
## Destruction {#destruction}
@tags destruction fracture voronoi cell fracture break pieces glue damage cluster glass wood concrete stone metal bricks debris explode dynamic
Properties > Physics > Fracture breaks a mesh into Voronoi pieces (like Blender's Cell Fracture, hundreds of times faster) and glues the pieces with constraints that break by impulse. The pieces become rigid body objects in a collection of their own; the whole object is hidden.
- Material: Stone / Concrete (noise on the interior faces and edges), Glass (radial shards and rings around the impact), Wood (splinters along the Grain), Metal (few pieces and a dent at the impact) and Plain (flat cells).
- Points: Volume (inside the mesh), Bounding Box, Vertices or Impact (concentrated at the impact point). Pieces, Seed, Point Noise and Margin (the gap between the pieces). Recursion breaks the biggest again (or the smallest, or those near the impact).
- The interior faces use the Interior slot with a material of their own (stone, glass, wood or metal) and planar UVs. Open meshes are closed first; a sheet (a plane) gets a thickness.
- Break Here: click a point of the surface and the object fractures from it (the impact goes there).
- Glue and Connections: Strength (impulse per m² of contact), Clusters (big chunks that come off first; inside them the glue is Cluster Strength times stronger), Damage Spread and Impact Damage (the glue around a break weakens), Sleep Until Hit (the pieces become dynamic only when something touches them), Anchor at the Base (the bottom pieces stay passive), Dynamic Fracture (the object stays whole until an impact above the Breaking Impulse; then the pieces take its place with its velocity) and Debris (chips thrown at each break).
- The simulation runs with the timeline, caches every frame and a jump simulates the frames in between. The break events are public for smoke and particles.
- Add > Simulation > Destruction: Brick Wall, Concrete Wall, Glass, Wooden Log, Metal Plate, and with a ball on a chain that already hits them: Wall and Wrecking Ball, Window and Ball (under Foliage: Tree and Wrecking Ball). Object > Quick Effects: Fracture, Explode, Shatter, Splinter.
@see foliage particle-cache

## Foliage {#foliage}
@tags foliage tree bush grass plant wind branch leaf sway break gust collision forest
Add > Simulation > Foliage makes trees, bushes and grass that sway in the wind. Any mesh becomes a plant in Properties > Physics > Foliage (its skeleton is detected from its shape: bands of height from its lowest part).
- Every branch is a rod with the wood's bending spring (Elasticity and Stiffness: a firm trunk, soft tips), the inertia of what is above it, and Damping. The leaves are cards that flutter (Leaf Flutter).
- The wind comes from the scene's force fields (Wind, Turbulence...), with Gusts. Colliders push the branches (a character walking through a bush).
- Branches Break: a branch whose bending moment passes the Wood Strength comes off and falls. Leaves come loose in strong wind (Leaf Hold Force) and float down. Destroy breaks every branch off at once; Destroying Impact does it when a rigid body hits the plant, and Destructible Trunk when that object's dynamic fracture breaks.
- Generator: Height, Radius, Levels, Branches, Angle, Length, Taper, Leaves per Twig, Leaf Size, Gnarl and Seed (the same seed makes the same plant).
- For forests every plant is simulated in parallel; LOD Distance simulates the plants far from the camera with less detail.
@see destruction force-fields
## Grass fields {#grass-field}
@tags grass field lawn meadow blade gpu wind gust trample bend lod density millions large area shadow
Add > Simulation > Foliage > Grass (10 x 10 m) or Grass Field (100 x 100 m with hills) makes a ground with the Grass Field modifier; Lawn, Tall Grass and Dry Grass are other looks. Object > Quick Effects > Grass on Selected covers any mesh, and Properties > Physics > Grass Field turns it on or off on a mesh.
- The blades are made and animated on the GPU every frame: millions of them over large areas. Near, all of them with 5 segments; farther, a share of them (LOD Distance and LOD Falloff), wider so they cover the ground and with fewer segments; only the tiles the camera sees are drawn, up to Max in View.
- Density (blades per m²), Height, Width, Lean and their variations; Clumping gathers the density in patches. Density by mask: a Vertex Group or an Image's red channel on the UVs (Invert).
- Color: from the root to the tip, per blade Color Variation and Dry Patches in the Dry Color.
- Wind: the field's own Breeze (speed and Direction) plus the scene's force fields (Wind, Vortex, Turbulence...) by the Field Response, with Gusts traveling with the wind and each blade's Sway.
- Interaction: objects that pass through the grass push it and lay it down (All Objects or Colliders Only); it stands back up in Recover Time.
- Viewport shadows: the blades cast and receive Solid's shadow. In the render (F12, Rendered view) the blades the camera sees become triangles with the same level of detail (Render Detail), up to the Render Budget; each blade is a hair strand (Hair Info: Intercept, Random, Surface Color = the blade's color). Render Material: empty uses the settings' colors.
@see foliage force-fields
## Fire, smoke and explosions {#smoke}
@tags fire smoke explosion embergen domain emitter collider fuel flame vorticity turbulence gpu
A Volume object that simulates is the domain: the smoke only exists inside its box. Any mesh, empty or curve can emit (Properties > Physics > Smoke Emitter) or block the gas (Smoke Collider). The simulation runs on the GPU when there is one (the same as the CPU's) and moves with the timeline: every frame played stays in the cache, jumping ahead simulates the frames in between.
- Add > Simulation > Fire and Smoke: the presets (candle, torch, fire jet, stove flame, campfire, ground fire, oil fire, game fire, magic fire, aerial, artillery, game, magic and gas explosions, muzzle flash, dry ice, chimney, wispy smoke, steam jet, impact dust, volcanic eruption, nebula), made at the 3D cursor with the domain, the emitter and the material.
- Object > Quick Effects > Quick Smoke, Quick Fire, Quick Explosion: the selected objects become emitters and the domain is made around them.
- The domain's Fire and Smoke panel has EmberGen's four controls (Detail, Combustion, Turbulence, Dissipation), the fire's and the smoke's color; the next panels have every setting: voxel, adaptive domain (the grid follows the smoke), closed walls, combustion (ignition, burn, heat, flame, smoke, gas expansion), buoyancy, cooling and dissipation, vorticity and noise.
- The emitter: its shape (the mesh, an exact primitive, the object's particles or the curve), what it emits (density, temperature, fuel, flame), the velocity (along the normal, from the motion, initial), noise and when (frames and bursts). Fuel above the ignition temperature burns into flame, heat, smoke and expansion (the explosions).
- Cache: the frame range and the memory. Bake writes an OpenVDB per frame (density, temperature, fuel, flame; 16 bits by default) next to the file, and the scene reads from there until Free Bake. Export Frame as VDB writes only the current frame.
- Heavy scenes (a house on fire, with walls, doors and windows): the still walls are voxelized once and merged into one collider, the adaptive box grows with room ahead (it reallocates a few times, reusing the GPU memory) and the bake writes the VDB files on several threads while the GPU simulates the next frames. The test house (4.8 million cells, 250 frames) bakes in about 30 s on an RTX 3060.
- The Fire, Smoke and Explosion volume nodes (Shader Editor > Add > Shader) give the ready look: the density, the smoke color, the flame as a blackbody (or blue, green, purple) and the glow of hot smoke. The flame goes from red at the edge to orange and yellow in the middle (1300 K to 2800 K in Fire). The flames' smoke has three options: Smoke Shadow (how much it darkens and casts shadow), Smoke Ambient (its own light, so it shows in a dark scene) and Smoke From Heat (the hot air above the flames turns into smoke even where the simulation made little). Volume Info reads the grids.
- Moving an emitter or the domain doesn't simulate in the middle of the drag: the current frame stays (with the domain) and on release the smoke is simulated again a slice at a time between UI frames. The bake lives in the domain's space: moving the domain carries it along. With an object selected, Add > Simulation > Fire and Smoke builds the effect where it is.
@see volume-objects force-fields particles

## Volume objects and OpenVDB {#volume-objects}
@tags volume vdb openvdb grid sequence embergen import export density flipbook sixway games
A Volume object shows an OpenVDB file (.vdb, or a sequence: one file per frame, as EmberGen and Blender write them) or the result of a smoke simulation. In the Physics tab, OpenVDB File picks the file; Sequence, start frame, offset and mode (clip, extend, repeat, ping-pong) follow Blender's rules.
- The grids are read by name (density, temperature, flame or flames, fuel); any other is available to the Attribute node (by name) in the render.
- In the 3D viewport the volume is drawn in real time (self-shadowed, the scene's light, the objects inside it cut it); in Rendered and with F12 the path tracer samples the sparse grids (the same on the CPU and the GPU).
- The volume's material uses the volume nodes: Principled Volume multiplies the density and the temperature by the grids, as Cycles does.
- NanoVDB: File > Export > OpenVDB with the "NanoVDB (.nvdb)" variant writes each frame in the flat format GPU renderers read, with the float and vector grids. OpenVDB 13 files (the one in Blender 5.3) are read like the earlier ones.
- Flipbooks for games: the "Flipbook EXR (vectors and six-way)" variant writes, per object, the atlas of the frames seen from the front (<name>.exr, linear straight color and alpha), the motion vectors (<name>_mv.exr: the gas velocity seen from the front, in tiles per frame, x to the right and y up, spread a little past the smoke), Unity's two six-way textures (<name>_6way_a.exr: R right, G top, B back, A alpha; <name>_6way_b.exr: R left, G bottom, B front, A emission) and a <name>.json with the grid, the frames and the fps. An engine blends two frames by moving each one along the vectors instead of just cross-fading them. A simulation's vectors come from the solver: it is simulated again from the start for them; a bake or a file without the velocity grid has no vectors (the report says so). The "Flipbook (PNG atlas)" variant stays the same.
- Importing flipbooks: File > Import > OpenVDB also opens a flipbook (the .json, or an .exr/.png atlas whose name gives the grid, like smoke_8x8.png). The frames become an image sequence in a <name>_quadros folder next to it and go on a standing plane facing -Y, with a material that shows the color as emission and uses the alpha; the plane plays one tile per scene frame, looping, from the scene's start.
@see smoke

## Simulation nodes and the Simulation workspace {#simulation-nodes}
@tags simulation nodes embergen liquigen gas fire smoke liquid water terrain sand mud particles emitter force collider template
The Simulation workspace builds simulations with nodes, like EmberGen and LiquiGen: the 3D view (Material Preview), the Simulation Nodes, the timeline with the cache and the Properties. The tree is not a new solver: it makes and keeps the objects the simulations already use (the gas's Volume domain, the liquid's box, the terrain's plane, the emitters, the force field empties and the materials).
- Start from a template (header > Templates, or the Fire, Liquid, Terrain and Particles buttons of an empty tree): the Fire and smoke, Liquids and Terrain presets become trees with the same objects and settings; Import from scene makes the nodes of the simulations the scene already has.
- The flow: Shapes (Primitive shape, Object, Particles) go into Emitters (Gas emitter, Liquid emitter, Drain, Particle emitter), which go into a Simulation (gas, liquid, deformable terrain, particles); Forces, Colliders and Modifiers (Combustion, Dissipation, Turbulence, Whitewater, Liquid surface) go into it too; the Simulation goes out to Material and Export.
- Each kind of link has a color and only links into the right kind (a liquid emitter doesn't go into the gas); the Shapes, Emitters, Forces, Colliders and Modifiers inputs take many links (the tall socket).
- The nodes hold the "what" (the settings) and the objects the "where": move, rotate and scale the shapes, the domain and the fields in the 3D view. Clicking a node selects its object, and selecting the object makes the node active. Deleting a node that made an object deletes the object.
- Live preview: changing a value changes the object right away; the cache falls behind and the simulation is made again in the background, frame by frame, as in the Physics tab. A setting changed in the Properties comes back to the node; what no node shows stays as the Properties have it.
- The simulation node shows its state (elements, cached frames, memory, GPU) and has Bake, Free, Reset and Physics (selects the domain for the Physics tab). Bake all, in the header, bakes every simulation of the scene.
- Material: picks the domain's material (the gas or the liquid's surface); New makes a ready one (fire, water, sand) and Edit opens the Shader Editor on it, where the Fire, Smoke, Explosion, Water and other nodes give the look.
- Export: writes every frame of the scene range as OpenVDB (gas, the liquid's surface) or PLY (the liquid's particles, with or without whitewater) at the node's path (// = the .tlend's folder, # = the frame's digits).
- Forces are force fields of the scene: a force linked to a simulation pushes every simulation and particle system of the scene; unlinked, it pushes nothing.
- The .tlend file keeps the tree (v76); {key:NODE_ADD} adds nodes by category, N shows the active node's settings and hovering a node's title tells what it does.
@see smoke liquids deformable-terrain particles force-fields shader-editor

## Crowds and the Crowd workspace {#crowd-nodes}
@tags crowd agents characters people walk run idle avoid repeller walls path target root motion anim graph nodes
The Crowd workspace builds crowds with nodes: the 3D view, the Crowd nodes beside the AnimGraph editor, the timeline with the cache and the Properties. A crowd is made from the scene's characters and objects, copying nothing: each agent plays its type's animations, walks on the ground and steers around the others, the repellers and the walls.
- Start with the Demonstration (the empty tree, or header > Templates): a scene with terrain, walls, a fountain, a target and a path, two characters with Idle, Walk and Run and two crowds. The other templates make only the nodes, with the active object as the agent.
- The flow: Agent types (each with its Crowd anim graph), Distribute, Ground and the behaviors (Movement, Avoid each other, Repeller, Walls and obstacles) go into a Crowd Simulation. Each simulation is a crowd; several can share the same characters.
- Agent types: a character is an armature with the meshes it deforms or that are its children; an object (a suitcase, a cart) walks without animation. The weight is each type's share; scale, color, hue and a random time vary each agent. The forward (+X) and up (+Z) axes say how the character sits in the file.
- Crowd anim graph: Tlender's AnimGraph run per agent, with the parameters speed, moving, turn and random. New makes Idle <-> Locomotion by speed with a 1D blend space of walk and run; Edit opens the graph in the AnimGraph editor beside it.
- Root motion: the root bone that walks in the clips is found and its speed measured; the clip plays in place and its motion moves the agent, added cycle after cycle: when the animation repeats the agent never snaps back. With Follow the speed the playback speeds up or slows down to the agent's real speed, so the feet don't slide.
- Avoidance: each agent anticipates meeting its neighbors and steers away early; repellers (sphere or box, animated too) let nobody start or enter; walls are seen by rays ahead and the agent slides along them without going through. The Ground keeps the agents on the terrain, following its relief.
- Play: the crowd is simulated with the timeline (every frame cached, the timeline's bar shows them), jumps to any frame and is the same every time it runs. Bake keeps the range and freezes the crowd until Free. In the viewport thousands of agents are drawn on the GPU from the types' pose caches; the render (CPU, GPU and Real-Time) uses the same poses.
- The .tlend file keeps the tree (v86); the crowd is simulated again when it opens.
@see animgraph-overview animgraph-editor simulation-nodes

## Cloth {#cloth}
@tags cloth garment flag curtain tablecloth sewing pressure cushion pin self collision wind gpu
The Cloth modifier simulates the mesh as cloth, with the settings of Blender's Cloth (Properties > Physics > Cloth). It runs on the GPU when there is one (Vertex Block Descent, the same method on the CPU) and follows the timeline: every frame played stays in the cache; going back shows the cache, jumping ahead simulates the frames in between.
- Preset: Cotton, Denim, Leather, Rubber and Silk (Blender's) and Wool, Canvas, Chiffon, Knit, Nylon, Velvet and Cushion.
- Stiffness and Damping: tension, compression, shear and bending, as in Blender; Weft / Warp makes the cloth softer along one direction of the UV map (knit T-shirts).
- Shape: the Pin Group holds the painted vertices (Weight Paint) to the mesh's animation (characters, poles); Sewing pulls the mesh's loose edges together (a garment's patterns); Shrink shrinks or inflates; Long Range Attachments keep hanging cloth from stretching more than its material.
- Collisions: the objects with Collision (a character's own meshes, deformed by the armature) push the cloth out by the Distance; the collider's Collision panel has the thickness, friction and damping for cloth. Self Collision keeps folds from passing through each other. No edge stretches more than 35% (strain limit), even with the cloth held by friction on a collider; over the corners of tables and boxes the cloth slides without stretching.
- Pressure: inflates a closed cloth (cushions, balloons).
- Cache: the range, Bake (the whole range, locks the settings until Free Bake), Clear Cache and Apply Current Shape (the simulated shape becomes the mesh: freezes the pose).
- Add > Simulation > Cloth: Flag (with wind), Curtain (with pleats), Tablecloth and Cloth over Object; Object > Quick Effects > Garment on Character (select the garments and, last, the body).
@see soft-bodies ropes collision force-fields

## Soft Bodies {#soft-bodies}
@tags soft body jelly rubber flesh balloon foam volume goal
The Soft Body modifier makes the mesh soft and elastic: Jelly, Rubber, Flesh, Water Balloon and Foam (Preset). The settings follow Blender's Soft Body (mass, friction, goal, edges) plus Tlender's Volume: Keep Shape (shape matching clusters pulling the mesh back to its shape) and Keep Volume (inner pressure).
- Goal: with the vertex group, the mesh follows the animation with the painted strength (flesh held by the bones).
- Collisions: with the objects that have Collision, and self collision.
- Add > Simulation > Soft Bodies makes a jelly or a ball over a floor; Quick Effects > Soft Body on Selected.
@see cloth collision

## Ropes, Cables and Hoses {#ropes}
@tags rope cable hose string wire line curve
The Rope modifier simulates the mesh's loose edges as ropes and shows a tube around them (Tube Sides 0: the lines only). Rope, Cable, Hose and String change the stretch, bending and twist stiffness, the radius and the mass per meter.
- Attachment: the vertex group pins points; Start Attached To / End Attached To make the ends follow other objects.
- Collisions: with the objects that have Collision, by the rope's radius. The rope stretches at most 5% and resists bending even when straight (a cable or a hose stays firm instead of swinging like a string); the tube follows the rope without sudden turns.
- Add > Simulation > Ropes makes a rope at the 3D cursor held by one end; Quick Effects > Rope from Curve turns each selected curve's line into a rope.
@see cloth collision

# Reference {#reference}
Tables and details to look up.

## Text Editor {#text-editor}
@tags text editor script python run alt+p syntax colors complete text automation
The Text Editor (editor menu, Help group) writes and runs Python scripts. It needs Python 3.10 or newer installed on the computer; without it the editor opens and edits but does not run.
- New (Alt+N), Open (Alt+O), Save (Alt+S), Save As and Close. The texts are .py files on disk; they are not part of the scene file.
- Run Script (Alt+P): runs the text. What it prints shows in the Python Console; on an error the line is marked in red and the program carries on as usual.
- Syntax colors, line numbers, automatic indentation after a colon, Tab becomes four spaces.
- Ctrl+Space completes the word before the cursor (for example tlender.ops.obj).
- Inside the script, import tlender gives the commands (tlender.ops), the scene's data (tlender.data), events (tlender.handlers) and menus and panels of your own (tlender.ui).
- A script stuck in an endless loop stops when Esc is held for a second.
- **Examples** opens the scripts that come with the program (stairs from measures, batch rename, spread objects, bouncing ball, scene report) as copies: the ones that make a panel put it in the sidebar (N), Scripts tab.
- Script panels (tlender.ui.panel) have text, command button, function button, property, slider, separator and fields of their own: number, checkbox, text (text_field) and choice list, read with value("key"). same_line() puts the next item on the same line and tlender.ui.language() tells the interface's language.
@see python-console shortcuts

## Extensions {#extensions}
@tags extension extensions addon plugin install zip folder manifest enable disable remove python security example
An extension is a Python script that you install and that stays in the program. In Preferences > Extensions:
- **Install .zip...** or **Install Folder...**: the extension is checked and copied. Installing runs nothing and it arrives **turned off**. Nothing is downloaded from the internet.
- To turn it on, tick the box and confirm the warning: **turning it on runs the extension's code on your computer**, which can read, change and delete files, use the network and open programs. Only turn on what comes from someone you trust. While on, it runs every time Tlender opens.
- Unticking the box turns it off: its menus, panels and events go away. **Remove** deletes the installed folder.
- Opening a scene file never turns an extension on. An extension that closes the program while loading is turned off the next time it opens. The variable TLENDER_EXTENSIONS=none starts with none.
- The package has at its root (or inside a single folder, in a zip) the file tlender_extension.json with the fields name, version and author; description, id and main (main.py by default) are optional. The function unregister(), if there is one, is called when it is turned off.
- Packages with paths outside their own folder, with folder links, with more than 500 files, a file over 16 MB, more than 48 MB unpacked or a zip over 24 MB are refused whole.
- There is an example extension in the data/script_examples/extensao_exemplo folder, next to the program.
- Python scripts do not run in Tlender Mobile yet.
@see text-editor python-console

## Python Console {#python-console}
@tags console python command line interactive tab complete history result script
The Python Console (editor menu, Help group) runs one line of Python at a time and shows the result.
- Type and press Enter. An expression shows its value; the variables are kept between lines.
- The tlender module is already there: tlender.ops.object.add(type="cube"), tlender.data.objects[0].location.
- Tab completes; the up and down arrows bring the earlier lines.
- Blocks (for, def, if) go on in the next lines with the "..." prompt; an empty line ends the block.
- Clear erases what is on screen; Restart forgets the variables.
- The output of the scripts run from the Text Editor shows here too.
@see text-editor shortcuts

## Simulation bakes: queue, background and disk cache {#sim-bakes}
@tags bake queue background cache disk tlsim simulation resume continue interrupted memory budget cloth soft body rope
A bake stores every frame of a simulation so it is not simulated again. In Physics > Scene Simulations:
- **Bake in the background** adds the bake of every simulation to the queue; **Queue**, beside each simulation, adds only that one. The queue runs a little on every interface frame: the window keeps responding, the scene stays at the frame you are on and the progress shows in the corner (with cancel). **Stop the queue** interrupts it.
- Cloth, soft bodies and ropes write each frame, as soon as it ends, to a **.tlsim** file at `<file>_sim/<TYPE>/<object>.<modifier>.tlsim`, next to the .tlend. If the bake is interrupted (Stop the queue, cancel, closing the program, a power cut), asking for the bake again **continues from the last whole frame**, without simulating again what is already in the file, and the result is the same as a bake that never stopped. Changing a setting, the mesh or what the simulation receives (a moved collider) makes the bake start over.
- When the scene is opened again, a whole bake in the .tlsim is shown straight from the file: nothing is simulated, in the viewport and in the render (also with `tlender.exe --render`). A partial bake does not count as a bake; it only serves to continue.
- A scene that was not saved yet: the bake stays in a temporary folder and moves to `<file>_sim/` when the scene is saved for the first time. Renaming the object or the modifier after the bake means the file is no longer found on reopening.
- **Free Bake** (and Free All Bakes) removes the file together with the bake.
- The frames read from the files stay in memory within one limit for the whole program (Preferences > Save & Load > Simulation bakes > Bake memory, 1024 MB): the ones shown longest ago leave first and are read from disk again when they come back. The "Bakes in memory" line of the panel shows the use.
- The other simulations (smoke, liquids, terrain, hair, rigid bodies, crowds, particles) enter the queue with a bake in one go, with the progress bar, and keep writing in their own formats.
- Without opening the window: `tlender.exe --bake scene.tlend` bakes every simulation that writes a .tlsim (see Rendering from the command line). A bake made this way shows as done when the scene is opened in the program.
@see cloth soft-bodies ropes command-line

## GPU SDF Colliders {#sim-gpu-colliders}
@tags collider colliders sdf gpu distance grid character skinning smoke liquid hair obstacle simulation
In Physics > Simulations of the scene, the **GPU SDF Colliders** box makes the smoke, the liquid and the hair (the GPU solvers) get their colliders as signed distance grids made on the GPU, instead of each simulation voxelizing the mesh on the CPU.
- A character deformed only by the Armature modifier goes from the GPU skinning straight into the grid: only the bone matrices are uploaded each frame and the deformed mesh is not computed on the CPU. The grid also carries the surface's velocity, so a moving arm pushes the smoke and the water.
- A rigid object: its vertices are uploaded once and then only its matrix. A mesh with other modifiers, shape keys, Preserve Volume or Muscles & Fat: the vertices the CPU deformed are uploaded each frame and the grid is still made on the GPU.
- Smoke: the objects with Collide and the Mesh shape. Liquid: the plain Effectors (inverted ones, thin planes, sticky ones and floating bodies stay on the CPU). Hair: the objects with Collision, when every simulated hair uses the realistic solver on the GPU.
- An open mesh: where it does not close, it becomes a shell one cell thick (in the liquid, the effector's Surface Thickness).
- Up to 8 colliders per simulation become grids; the others stay on the CPU. The deformable terrain still voxelizes its colliders on the CPU.
- Off (the default), nothing changes: each simulation voxelizes its colliders on the CPU as before. The option is saved with the scene.
@see smoke liquids hair-dynamics sim-bakes

## Directed simulation: shape target, hold the frame and the velocity brush {#sim-directed}
@tags directed simulation shape target letter logo smoke hold frame velocity brush stroke force wind keys art direction
In the smoke domain panel (Physics), the **Directed Simulation** section lets you direct the smoke instead of only waiting for what the physics does. It works with the GPU solver.
- **Shape Target**: pick a mesh (a letter, a face, a logo). The smoke outside it is carried into the shape, spreads through all of it and stays there. **Gathering Speed** is how fast it is carried (at most about one cell per step); **Stick to the Shape** takes the velocity of the gas away inside the shape and at its surface (below 0.8 the smoke escapes and comes back, and its amount grows). **Starts at Frame** and **Full Weight at Frame** bring the shape in little by little; **Lets Go at Frame** makes the shape release the smoke (0: never).
- The smoke is neither made nor lost when it is gathered: what the emitter gave is what fills the shape. For the shape to show, emit for a few frames and let it gather.
- **Hold the Frame**: until the chosen frame the motion of the smoke is locked (the emitter keeps emitting); at that frame it is let go and follows the physics. **Hold Amount** at 1 locks it completely; lower, it only slows down.
- **Velocity Brush**: click **Paint the Direction in the 3D View** and drag with the left button in the view, best with the timeline playing. The stroke lies on the plane that faces the view through the center of the domain. When you release, it becomes an animated force: an Empty called "Traço de velocidade" with a Wind field that travels along the stroke, with one key of location, rotation and scale per frame. The simulation runs again and follows the stroke. With the timeline stopped, the stroke is spread over the **Frames with the Timeline Stopped**. Esc or the right button discard the stroke; one Ctrl+Z undoes the force.
- The keys of the stroke are ordinary animation: move, delete and adjust them in the Dope Sheet and the Graph Editor, and change the **Stroke Strength** and the **Stroke Reach** in the force field of the Empty. Outside the frames of the stroke the scale of the Empty is zero, and a force field scaled to zero does nothing.
@see smoke sim-gpu-colliders

## Production cloth: tearing, cutting and internal springs {#cloth-tear}
@tags cloth tear tearing rip cut cutting knife curve path weld internal springs cushion production
The Cloth panel (Physics) has two sections for production clothes and fabric.
- **Tear and Cut**: pick in **Tear Curve** a curve (or any object with edges) placed over the cloth; the cloth edges under it become the path. A **Tear Group** works too: the edges between the vertices of the group. Nothing changes on the cloth while it is whole.
- **Tearing Gap**: a place of the path opens when its two sides are pulled further apart than this distance; the tear runs along the path as the force reaches it. A smaller value tears more easily; 0 does not tear by force.
- **Cut at Frame**: from that frame on the whole path is cut at once, as with a knife. Use it with the gap at 0 for a clean cut at the right frame.
- Tearing works with the timeline playing, with an animated character, on the CPU and on the GPU, and it is kept in the cache: going back to an earlier frame shows the cloth whole and going forward shows the tear again. The line under the fields says how many places the path has and how many are open.
- The path is taken from where the curve lies over the cloth; moving the curve starts the simulation over. A path that ends in the middle of the cloth leaves its inner end whole.
- **Internal Springs** (as in Blender): in a closed mesh, each vertex is tied by a spring to the vertex across the volume, and the piece keeps its body without pressure. **Maximum Length** limits the distance (0: no limit), **Maximum Diversion** is the angle around the inward normal in which the other side is searched, **Internal Stiffness** is the strength of the springs, in the same unit as Tension.
@see cloth sim-bakes

## Crowd flees fire and water {#crowd-flee}
@tags crowd flee fire water wave danger smoke liquid navmesh panic preset runs
The **Flee Danger** node (Crowd Nodes > Add > Behavior) ties the crowd to the scene's simulations: it reads the temperature of the fire and smoke domains and the level of the liquid domains, with nothing to set up by hand.
- Link the node to the Behaviors of the Crowd Simulation. With a **Navmesh**, the danger makes the way more expensive and the crowd goes around the fire before reaching it (**Navmesh Cost**). Close to the danger (**Reaction Distance** and **Sensitivity**), the agent runs away (**Flee Speed**) and keeps going for a while after it is behind (**Calm Down Time**); then it goes back to what it was doing.
- **Dangerous Temperature** and **Dangerous Depth** say what counts as danger. It works with a crowd that stands still, with no Movement node.
- Two presets in Templates: **Crowd Flees the Fire** (the crowd walks to the way out with a fire in its path) and **Crowd Flees the Wave** (the crowd standing on dry ground and a wave coming). They use the active character as the agent (or make one) and build the smoke or liquid domain as well.
- The reading happens on every simulated frame and costs about 1 ms; the liquid is read from the last frame it kept (one frame late). When jumping frames on the timeline, the crowd reads the simulations of the frame the scene is at.
@see crowd-nodes smoke liquids

## Shots and the Episode's Render Queue {#shots}
@tags shots cut cameras episode render queue movie render queue accumulation motion blur final video sequencer
Output tab > Shots. A shot is a stretch of the scene (first and last frame) filmed by one camera: the shot list is the episode's cut. A scene without shots works as always, with a single camera.
- New Shot makes a shot after the last one, filmed by the active camera. On each row: the switch (it goes into the render queue), the name (also the name of the folder and of the files), the frames, the camera, go to the shot and remove.
- The Cut Follows the Shots: at each frame, the camera of the render (F12, animation, command line) and of the camera view is the one of the shot that holds the frame. Outside the shots the usual camera stands.
- Render the Shots in a Queue: writes the queue beside the saved scene (scene.fila.txt) and runs it in another process, leaving the program free. Each shot goes into its folder (<output folder>/<shot>/<shot>_0001.png...). If the render stops (the program is closed, the power goes), running it again continues from the frame where it stopped.
- Sub-frames per Frame (accumulation): each frame is the average of several renders spread over the Motion Blur shutter. It gives motion blur and anti-aliasing in time with any engine; each sub-frame is a whole render, so the time multiplies.
- Final Video (.mp4): when every frame is done, the shots are joined in the order of the cut into a video beside the scene (without sound: add the sound in the Sequencer).
- Rendered Shots to the Sequencer: each shot with finished frames becomes an image sequence strip in the Sequencer, at the frame where it starts, to edit the episode with sound and transitions.
- From the command line: `tlender.exe --render scene.tlend --shots --accum 8 --video "//episode.mp4"` (or the same line in a queue file, with `--queue`).
@see command-line motion-blur

## Takes {#takes}
@tags takes take system variations camera materials visibility render cinema 4d
Output tab > Takes. A take is a variation of the same scene: another camera, other materials, objects hidden from or shown in the render and, if wanted, other samples and another resolution percentage. The scene as it is is the main version; nothing changes in it while no take is applied.
- New Take keeps what the scene shows now: the current camera and, of the selected objects (all, with none selected), the material of each slot and the render visibility. Set the variation up (swap materials, hide objects, pick the camera), click New Take and bring the scene back with Undo.
- On each take: the switch (it goes into the queue of every take), the name (also the folder and the files), the camera, Apply (the take's overrides take effect in the scene, as one undo step), Capture (rewrites the take with what the scene shows now) and remove; below, samples and percentage of the take only (0 uses the scene's).
- In the render queue: `tlender.exe --render scene.tlend --takes` renders each enabled take into its folder (<output folder>/<take>/<take>_0001.png...) and continues from where it stopped; `--take "name"` renders the scene with one take only.
- A shot may pick its take (on the shot's row, in Shots): the shot is rendered with that take's materials and visibility.
The overrides keep the names of the object and of the material: renaming follows; a deleted object or material is skipped with a notice.
@see shots command-line

## Lookdev: turntable, variants and A/B {#lookdev}
@tags lookdev turntable turn camera variants takes compare a/b snapshot render side by side
The Lookdev tab (in the + of the tabs; not among the default tabs) gathers what is used to approve a material or a model: the 3D view with the timeline, the Image Editor and Properties. The view's sidebar opens on the Lookdev tab:
- Turntable: with the active object, Create Turntable puts an Empty "Turntable <object>" at its center, its Z rotation going linearly from 0 to 360 degrees over Frames (from the scene's first frame), and a camera parented to it that frames the object from the Elevation. The scene's range becomes the turn. To render: make the turntable's camera active and use Render Animation. Creating again reuses the Empty and the camera.
- Variants: the scene's takes (Takes panel: material per slot, camera, visibility); a click applies the variant.
- A/B Compare: after a render (F12), Keep the Render as A (or B) keeps the image with the applied take's name. Split picks where A ends; Compare Side by Side writes A on the left and B on the right, with a white line between, to a PNG in the temporary folder and opens it in the Image Editor; the mean difference shows in the panel. Images A and B are not saved in the .tlend.
@see takes

## Episode Panel {#episode}
@tags episode series scenes shots state playblast preview notes script folders read only
Window > Episode... Lists the scenes of an episode of the series from its folders, read only: the program does not write, move or delete anything in those folders.
- The Series' Folder: where the years are (for example D:/Projetos/.../Serie). Pick the Year and the Episode; Refresh reads the folders again.
- The program expects, in the episode's folder: the script (NN_Roteiro.docx), Shots/Scene_XX.blend (each scene's layout), Preview/Scene_XX.mp4 (the preview), Animacao/Scene_XX_vNN.blend and Scene_XX_vNN_playblast_....mp4 (the animation versions and the playblasts), and the folders Characters, Maps and Audios.
- For each scene: the state (Layout, Preview, Animation vNN, Playblast vNN: how far the scene went), the layout file, the preview, the latest animation version with the number of versions, and the playblast. View opens the movie in the system's player. When the newest playblast is of an earlier version, the panel says so.
- Notes: click a scene and write. The notes are kept in the program's settings folder (one file per episode), not in the series' folder.
- At the top: how many scenes are in each state, the script and how many characters, sets and audio files the episode has. At the bottom: the other movies of the Preview folder (the episode's layout and animation).
@see shots

## References with Namespaces {#references}
@tags reference namespace link character twice local edit override proxy maya references
File > Link... A reference is a link to another .tlend file: its objects, materials and actions come into the scene and keep coming from the source file (see Pipeline).
- Namespace: the prefix of the reference's names. With the namespace hero, the file's object Body comes in as hero:Body, the material Skin as hero:Skin. Suggest fills in a free namespace from the file's name.
- The same file can be referenced more than once, each time with a different namespace: two of the same character in the scene, each with its rig, its mesh and its edits. Without a namespace, a file can only be linked once.
- Recorded edits: what you change on a reference (position, pose, animation, materials, according to the file's department) is kept as a difference from the source file. When the source file is saved again, Reload brings the new character and applies your edits again, on each reference separately.
- Light proxy: the reference comes in with reduced meshes and simple materials for light animation; the source file keeps the full mesh.
- Removing a reference leaves the others of the same file alone.
@see pipeline
## Shaping the gas and the post-simulation look {#smoke-shaping}
@tags disturbance shredding explosion turbulent front detail post simulation look gain contrast erosion smoke fire
In the fire and smoke domain's panel (Physics), two groups of settings shape the gas. All of them start off: an old scene simulates and renders as before.
- **Disturbance** (Turbulence panel): small random pushes that break up the smooth surface of the gas without changing where it goes. It is what makes the front of an explosion turbulent instead of a smooth ball. **Disturbance Size** is the size of the blocks of the push (use 2 to 4 voxels); **Front Only** at 1 keeps the effect to the edge of the gas moving into clear air (the explosion's shell) and at 0 spreads it all over the gas. The value is an acceleration in m/s²: for an explosion start at 10. The turbulent front mixes with the air and the ball grows a little (16 to 21% in the reference test).
- **Shredding** (Turbulence panel): pushes the gas along the change of heat, gathering where the edge is sharp and stretching where it is soft. It pulls flames and hot smoke into tongues. Also in m/s²: start at 20.
- Both work in the GPU solver and in the CPU one, with the same result, and changing them simulates again.
- **Post-Simulation Look** (its own panel): changes what the renders read, without simulating again. **Smoke Gain** and **Flame Gain** multiply the density and the flame; **Smoke Contrast** above 1 makes the thin smoke go first and leaves the dense core; **Erosion** takes smoke away with a noise of the **Erosion Size**, leaving ragged edges. The gains also show in the Solid view; the contrast and the erosion show in the renders (Ray Tracing, Render X and Realtime).
@see smoke sim-directed

## Fire as a light source and volumes lit by several lights in the viewport {#fire-light}
@tags fire campfire light scene character realtime volume viewport lights several explosion emission
- **Ray Tracing and Render X**: the fire already lights the scene by itself. What the volume emits reaches the surfaces through the light's bounces, with no option.
- **Realtime**: turn on **Fire Light > Light the Scene** in the volume's panel (the fire and smoke domain or an OpenVDB file). What the volume emits is summed into a few lights (**Fire Lights**, 1 to 8; 4 by default) placed where the flame is, with its color and strength, less what the smoke around it absorbs. Those lights light the character, the floor, the fog and the smoke itself, with shadows. The value is a gain: 1 is what the volume emits; 0 turns it off (the default).
- The lights are made again when the scene is converted, so they follow the simulation frame by frame. More lights follow the shape of the fire better.
- Measured in the test scene (a dark room lit only by the fire): with a fire that only emits, the light on the character is within 14% of Ray Tracing's; with the simulated Campfire preset, Realtime comes out about 60% brighter, because the smoke's absorption is an estimate. Lower the gain if you need the two engines to match.
- **Volumes in the viewport** (Solid and Material Preview): the smoke is now lit by up to four lights of the scene, each with its own shadow inside the volume. The first visible light stays as before; the next ones come in by how strongly they reach the volume.
@see smoke volume-objects realtime

## Stylized and magic: toon volume, magic trail and divine light {#stylized-vfx}
@tags toon cartoon bands volume fire smoke stylized magic trail divine light god rays shafts crepuscular
Three features for stylized effects. None changes a scene that already exists.
- **Toon volume**: in the fire and smoke domain, **Post-Simulation Look** panel, **Toon Bands** (2 to 8; 0 turns it off). The smoke, the flame and the temperature then have only that many levels, in flat bands as in a cartoon. It applies in the viewport, in Realtime and in the renders, and does not simulate again: the number of bands can change with the simulation done. With few bands (2 or 3) and the fire color Purple, Blue or Green, it looks like a game or anime fire.
- **Magic trail**: select an animated object (a mesh or a curve) and use Object > Quick Effects > **Magic Trail** (or Add > Simulation > Fire and Smoke). The object becomes the emitter of a cool fire that fades in about a second, and the domain is made around the whole path of the animation (from the scene's first frame to its last). Play the timeline: the object leaves the trail where it passes. The color is the magic fire's (Purple); change it in Fire Color. For the trail to light the scene in Realtime, turn on Fire Light.
- **Divine light**: in the Lighting tab, under Light Presets, **Divine Light** adds a warm spot that shines through leaves (a gobo) with its own light volume on: the shafts show in the air with no fog needed, and objects cut the shafts. Adjust the density, the range and the noise in the light's Volumetric Light panel.
@see smoke smoke-shaping fire-light lighting

## 3D Text, Loft and Spline Wrap {#text3d}
@tags 3d text letters font extrude bevel chamfer loft sections surface spline wrap bend along curve cinema 4d
Three motion graphics tools, in the Add > Curve menu (Object Mode):
- 3D Text: a curve with the outlines of a text in a system font (Arial on Windows, by default), already 0.1 m deep with a small chamfer. In the Data tab, the Text panel changes the text (several lines), the font (a .ttf or .otf file), the size, the character and line spacing and the alignment. Depth and chamfer are those of any curve: Geometry > Extrude and Bevel. Convert > Mesh turns the text into a mesh.
- Loft through the Selected Curves: select two or more curves (the sections), in order, the last one active; a mesh "Loft" is made that passes through all of them, smooth between one and the next. Closed sections (circles) get caps at the ends.
- Spline Wrap: bends the mesh along a curve. Select the curve, then the mesh (active) and use Spline Wrap on the Active Mesh, or add the Spline Wrap modifier (Deform group). Settings: the curve, the mesh's axis that follows the curve, Keep the Length (the mesh travels on the curve at its own size) or stretch the mesh between From and To, the offset along the curve (animate it to make the mesh run along the curve), envelope and vertex group.
@see modifiers

## Whitewater on the GPU and foam shader {#liquid-whitewater-gpu}
@tags whitewater foam spray bubbles gpu liquid water shader material attribute foam dam wave
- **Whitewater on the GPU** (the liquid domain, Whitewater panel): makes the spray, the foam and the bubbles on the GPU, where the liquid's particles already are. Without it, every frame the particles go back from the GPU to the CPU so the whitewater is made there; with it, nothing of the liquid goes back: only the result (the position and kind of each whitewater particle, already compressed for the cache). The method is the same as on the CPU (trapped air, wave crests and energy), and the whitewater comes out the same. It starts off; it applies when the liquid's solver is on the GPU.
- The Cache panel's statistics show where the whitewater was made and its time in the last frame.
- **Foam Shader** (same panel): replaces the domain's material with **Water with Foam**, which turns to white foam where the surface has the `foam` attribute (the whitewater near it), and puts the **Foam** material in a new slot of the domain, which the whitewater's spheres render with. Both materials are also in Properties > Material > Preset..., in the Liquids group. Pressing it again reuses the materials and the slot.
@see liquids sim-gpu-colliders

## FFT ocean, boat wake and FLIP tank {#ocean}
@tags ocean sea waves fft tessendorf spectrum phillips pierson moskowitz jonswap wind foam horizon lod boat wake kelvin tank flip
- **Add > Simulation > Liquids > Ocean**: a plane becomes a sea that reaches the horizon. The waves are those of a wind spectrum (Pierson-Moskowitz by default; JONSWAP for a sea with a short fetch; Phillips, the classic one), with the depth's dispersion, choppy crests and foam where the surface folds. The Liquid modifier's type is **Ocean**; nothing is simulated: each frame is computed on the spot, in a few milliseconds.
- **Ocean panel**: Spectrum, Wind (m/s) and Wind Direction, Fetch (JONSWAP), Depth, Choppiness, Amplitude, Cut Waves Shorter Than, Foam and Foam Coverage, **Repeat Every** (the sea repeats exactly after that time: good for loops) and Seed.
- **Tile and Horizon**: the waves come from a tile that repeats (Block Size, the FFT's Resolution). The mesh is a disc around the scene's camera (**Follow the Camera**) with rings ever more spaced out to the **Radius to the Horizon**: near it has detail; far away, the waves smaller than the spacing are smoothed instead of turning into noise.
- **Wake**: every liquid collider moving at the sea's level leaves the Kelvin wake (the 19.5° wedge behind the boat, with the transverse and the divergent waves; it follows the path, even a curved one) and a band of foam. Adjust Wake Height and Wake Duration.
- The mesh has the `foam` attribute (the foam of the crests and of the wake): with the **Water with Foam** material (the Ocean's default) the foam shows in the renders.
- **Boat on the Ocean** and **Boat on the Ocean with a FLIP Tank** (same menu): the boat crosses the sea at 8 m/s. In the tank version, a flattened liquid domain (30 x 12 m) lies on its path with **Tank in the Ocean** on (the domain's Advanced panel): the ocean opens a hole for it and goes flat near its edges, and inside the tank the FLIP water splashes around the hull, with whitewater and the foam shader. The tank is calm: the ocean's waves do not come into it.
@see liquids liquid-whitewater-gpu

## One-click VFX recipes {#vfx-recipes}
@tags recipe vfx one click explosion debris building collapse demolition sea parts moses fire column boat ocean ready scene
In **Add > Simulation > VFX Recipes**, each item makes a whole scene with what the program already has: the effect, the ground when it needs one, a light if the scene has none, the scene's camera framing the effect (the first camera is moved; one is made when there is none) and the frame range. Just play the timeline and render.
- **Explosion with Debris**: a ground explosion (with the turbulent front and the Fire Light) throws a fractured concrete block in pieces, with chips at every break.
- **Collapsing Building**: a fractured building whose glue cannot hold its own weight; the floors come down and a ring of dust spreads along the ground.
- **The Sea Parts**: two invisible walls leave the middle of a pool and push the water to the sides, opening a dry corridor; with spray, foam and bubbles (whitewater on the GPU) and the foam shader.
- **Fire Column**: a 9 m jet of fire with the turbulent front and the Fire Light.
- **Boat on the Ocean**: the ocean to the horizon and a boat crossing it, leaving its wake.
- Explosion with Debris and Collapsing Building are this phase's versions: fracture by material, fracture on impact and the destruction's automatic debris and dust come later and will complete these two recipes.
@see smoke liquids ocean destruction

## Geometry Nodes {#geometry-nodes}
@tags geometry nodes procedural modifier node group tree input output
Procedural modeling with nodes, like Blender's Geometry Nodes: a node group of type Geometry takes the object's mesh and gives another back.
- The Geometry Nodes modifier (Properties > Modifiers > Add > Generate) evaluates a group. New makes a group with the Group Input linked to the Group Output: the mesh passes as it came. Duplicate makes a copy for this modifier only; the picker changes the group (the number in parentheses says how many modifiers use it). Edit Nodes opens the editor.
- The Geometry Nodes editor (editor menu, Nodes group; Shift+F3 from the Shader Editor) shows the group of the active object's active modifier. Without a modifier, New adds one with a new group.
- Geometry flows through the teal sockets and links only into another geometry socket. With nothing linked to the Group Output the result is an empty mesh; a problem in the tree lets the mesh pass and the modifier's panel says why.
- The groups are kept in the .tlend file (and in undo) even when no modifier uses them; deleting a group leaves its modifiers empty.
- The geometry that flows through the tree has components: mesh, curves, point cloud, instances and volume. Each has named attributes on its domains (point, edge, face and face corner on a mesh; point and spline on curves; point on a point cloud; instance on instances), of the types Float, Integer, Boolean, Vector and Color. Read on another domain, a value is the average of its neighbours (a boolean turns a face or edge on only when all its points are on, and a point when any face of it is). At the output everything becomes one mesh: instances realized, curves as loose edges, points as loose vertices, and the point, corner and face attributes go to the mesh (the edge ones do not).
- Bake (in the modifier's panel) stores the whole result, with every component and attribute, in the .tlend file: the tree is no longer evaluated until you click Delete Bake.
- Spreadsheet (editor menu, Data group): the values of the active object's evaluated geometry, like Blender's Spreadsheet. On the left the components and domains with how many elements each has; on the right the table with the index, the position and every attribute of the chosen domain. It shows what the object's last Geometry Nodes modifier gave (or the Viewer, when on); without one, the evaluated mesh.
- Preview per node: Ctrl+Shift+click on a node of the Geometry Nodes editor links its geometry output into a Viewer node; the viewport and the Spreadsheet then show that geometry (the render keeps the Group Output). Ctrl+Shift+click on another node changes the preview; on the Viewer itself, turns it on and off.
- Fields: Position, Index, Normal and Named Attribute (and Math, Vector Math, Noise Texture, Combine XYZ, Separate XYZ and Value, the same nodes as the Shader Editor's) are functions evaluated on each element of the geometry that reads them. Set Position moves the points by a field; Store Named Attribute stores a field as an attribute (which the materials' Attribute node reads by name). The Noise Texture with nothing in Vector uses the position. Fields run in parallel on every core.
- Lazy evaluation: only the nodes the output (or the Viewer) asks for run; each geometry node keeps its result with a hash of everything it depends on, and a change recomputes only what comes after it.
- Wrangle (expression): a node that runs a short expression on each point (or edge, face, corner, spline, instance), such as @P.z += noise(@P * 4) - 0.5. It reads and writes @P and attributes (@name), reads @N, @index, @count and the inputs A, B and V; the expression is compiled and runs in blocks on all cores (a million points with noise in tens of milliseconds). An error shows its column in the modifier panel.
- Primitives: Grid, Cube, UV Sphere, Ico Sphere, Cylinder, Cone, Mesh Line, Mesh Circle, Curve Line and Curve Circle make geometry from nothing (the Cone stands on z = 0, as in Blender). Curve to Mesh sweeps a profile along the curves; Extrude Mesh (vertices, edges, faces one by one or as regions, with the Top and Side fields), Subdivide Mesh, Subdivision Surface and Mesh Boolean change the mesh.
- Instances and points: Instance on Points places a geometry on each point (rotation and scale per point, without copying the geometry); Realize Instances replaces the instances by real copies; Distribute Points on Faces scatters points at random by Density (the same Seed gives the same points).
- Switch picks between two values (numbers and vectors per element; geometry, evaluating only the one picked). Capture Attribute keeps a field's value in the geometry to read later, even if it changes.
- Repeat zone (Repeat Input and Output, which come together from the Add menu): the nodes between the two run Iterations times, one pass's geometry going into the next; the Iteration output counts the passes.
- Simulation zone (Simulation Input and Output): the state goes from one frame to the next, from the scene's start frame (Delta Time: the time between frames). The computed frames are kept and show in the Simulation tab, under Scene simulations; Clear caches (or changing the tree) starts again from the first frame, and Skip leaves the state as it was.
- Ten reference graphs (tools/geonodes_ref.py) were built in Blender 5.3 and in Tlender: the counts, the box, the center, the area, the volume and a stored attribute give the same result.
- .blend files: Import .blend reads the geometry node groups of the Geometry Nodes modifiers (the nodes Tlender has, with values, settings, links and zones); a node with no equivalent is left out and named in the import report. Export .blend (Blender 5.3) writes the groups and the modifiers; the Wrangle, Tlender's own, is left out with a warning. The ten reference graphs make the whole trip: made in Blender, imported, exported again and opened in Blender they give the same numbers.
@see modifiers

## Rendering from the command line {#command-line}
@tags command line render without window queue batch terminal export bake simulation --render --bake --queue --export automate
Tlender renders and exports without opening its window, from a terminal or a .bat file:
- tlender.exe --render scene.tlend renders the scene's current frame into its output path (Output panel).
- --frame 12 picks a frame; --frames 1-48 a range; --anim the scene's range.
- --output "//out/shot_####" changes the output path (// is the file's folder; # becomes the frame number). --samples and --percent change the samples and the resolution percentage. --device cpu or gpu changes the device.
- --keep skips the frames that already have a file; --overwrite makes them again. With neither, the scene's Overwrite option decides.
- tlender.exe --bake scene.tlend bakes the simulations that write a .tlsim (cloth, soft bodies and ropes), each frame into the file as soon as it ends. --sim CLOTH picks a type (CLOTH, SOFTBODY, ROPE; the other types, such as SMOKE, LIQUID or RIGID, only enter when asked for with --sim and write in their own formats); --name "Sheet > Cloth" picks one simulation by the name shown in Physics > Scene Simulations; --free removes the bakes instead of making them. Interrupted, running the same command again continues from the last whole frame.
- tlender.exe --queue queue.txt runs several jobs, one per line (--render or --bake), with the same options. The rendered frames are written to queue.txt.feito and the simulated frames stay in the .tlsim files: if the queue is interrupted, running the same command again continues where it stopped.
- tlender.exe --export scene.tlend out.glb exports the scene (.glb .gltf .fbx .obj .ply .stl .usd .usda .usdc .abc).
- --log file.txt writes the progress to a file. The program ends with 0 when it worked, 1 when something failed, 2 when the command line is wrong and 3 when it stopped before the end.
- The output has to be an image per frame (not a movie), and the scene's Denoiser is not applied here.
@see shortcuts text-editor sim-bakes

## AI through MCP (Claude Code, Claude Desktop) {#mcp}
@tags ai artificial intelligence mcp model context protocol claude assistant server token api reference automate chat agent
Tlender can be used by an AI program (Claude Code, Claude Desktop, a code editor with AI) through MCP, the Model Context Protocol: the AI reads the scene, makes and edits objects, materials, modifiers and keys, runs operators, renders and looks at the view.
- Turn it on in Preferences > AI > Enable the MCP Server. It stays off until you turn it on, listens only on this computer (127.0.0.1, port 47823) and asks for a token in every request.
- The AI Can: Only Read the Scene (the default) or Read and Edit. Each AI action becomes an undo step named "AI: ...", so Ctrl+Z undoes what it did. Edits only happen in Object Mode.
- Modeling by the AI: it makes meshes from vertices and faces, extrudes, insets, bevels and cuts, unwraps the UVs, sets the World's color, strength and sky, and photographs its own work from several angles to check it, one undo step per action. The AI's World tools open no files: for an HDRI, load the image into the scene first. A sky preset also changes the exposure, and undo restores neither the exposure nor the transparent background.
- Allow Python Scripts unlocks the run_python tool (Python code inside Tlender): turn it on only if you trust the AI program.
- Claude Code: in Connect an AI Client, Copy Claude Code Command and paste it in a terminal (claude mcp add --transport http tlender http://127.0.0.1:47823/mcp --header "Authorization: Bearer <token>").
- Claude Desktop and the others that only start a program: Copy Configuration (stdio) and paste it into the client's configuration file. tlender_mcp.exe, next to Tlender, links the client to the server and reads the port and the token from the preferences.
- Accept Local Network Connections lets another device of your network connect (always with the token). New Token makes the old one stop working.
- The API reference (operators with their arguments, keyboard actions, data paths, nodes with their inputs, modifiers with their settings, formats and examples) comes from the program itself: the AI looks things up with the search_api tool before acting. Write the API Reference writes tlender_api.md and tlender_api.json; from the command line, tlender.exe --api-reference folder.
- What the AI did shows in the section's log (and in mcp_log.txt in the configuration folder, when ticked).
@see command-line text-editor

## Keyboard shortcuts {#shortcuts}
@tags shortcuts keys keymap list all
Every shortcut in the program, from your current keymap (change them in Preferences > Keymap). The manual's search also finds shortcuts by name or key.
@keymap ALL

## The .tlend format {#file-format}
@tags file format version tlend
A .tlend is a text file with the whole scene: objects, meshes (with UVs, seams and vertex groups), materials and nodes, armatures, actions, animation layers, AnimGraphs, markers, custom properties, drivers, object constraints and render settings. The current version is 14; files from versions 1 to 13 open normally (old keyframes become actions).
@see files

## Performance tips {#tips}
@tags slow fast performance gpu
- The first render of a kind of material on the GPU compiles the kernel; then it is cached.
- In the rendered viewport, moving the camera is cheap; moving objects restarts the render.
- Automatic weights on big meshes run in the background: keep working.
- Heavy rig: keep GPU skinning on, run Check Rig before handing it over and use Reduced Mesh or Bones Only in the view while animating.
- Render X is much faster indoors (indirect light); Ray Tracing is the unbiased reference.
- Use stepped preview and the preview range to review blocking without waiting for the whole scene.
@see render-engines rendered-viewport rig-performance

## What is still missing {#limitations}
@tags missing limitations future
Some Blender features do not exist yet: NLA, drivers, retargeting between rigs, Spline IK and object constraints, subsurface (renders as diffuse), JPEG/EXR, .blend import and modifiers other than Armature. Tlender grows with each version.
