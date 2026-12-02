#include "fileio.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "animprop.h"
#include "animgraph.h"
#include "autorig.h"
#include "charmap.h"
#include "i18n.h"
#include "imagelib.h"
#include "io_gltf_internal.h"
#include "io_obj_internal.h"
#include "modifier_types.h"
#include "picker.h"
#include "platform.h"
#include "tasks.h"
#include "skin_layers.h"
#include "shots.h"
#include "takes.h"
#include "text3d.h"
#include "pose_interp.h"
#include "shapekey.h"
#include "sculpt.h"
#include "sculpt_layers.h"
#include "texio.h"
#include "destruction.h"
#include "foliage.h"
#include "comp_nodes.h"
#include "material_instance.h"
#include "geonodes.h"
#include "texgraph.h"
#include "geometry.h"
#include "mesh_attr.h"
#include "tlend_engine.h"
#include "volume_object.h"
#include "gpencil_draw.h"
#include "gpencil_material.h"
#include "sequencer.h"
#include "rigphys.h"
#include "pipeline.h"
#include "clip_io.h"
#include "mask.h"
#include "nla.h"
#include "channel_set.h"
#include "history.h"
#include "usd_layers.h"
#include "drawover.h"
#include "mocap_take.h"
#include "scene_set.h"
#include "scene_embed.h"
#include "shgroup.h"
#include "crashlog.h"
#include "assetfind.h"
#include "extdata.h"
#include "io_common.h"
#include "packfile.h"
#include "platform_files.h"

#define TLEND_MAGIC "TLENDER"
#define TLEND_VERSION 108 // v2: "render" line and light radius; v3: render device and denoiser; v4: animation;
                         // v5: materials and node trees, material slots, UVs, smooth shading, light paths;
                         // v6: image files of Image Texture nodes, light types (sun, spot, area);
                         // v7: render engine and Render X settings ("renderx" line);
                         // v8: vertex groups, armatures (bones, pose, bone keys), empties, parents, Armature modifier
                         // v9: 3D cursor, modifier names, node labels
                         // v10: UV seams and pinned UVs of each mesh
                         // v11: actions (F-curves), animation layers, AnimGraphs, markers, preview range, bone
                         //      constraints / colors / shapes / collections / locks (v4-v10 keys become actions)
                         // v12: X-axis symmetry of each armature ("mirror" line: Edit Mode, Pose Mode, Relative)
                         // v13: mesh picking: optional lines "meshpick" (armature), "pick" (bone control) and
                         //      "pickfaces" (faces assigned by hand), read only where present
                         // v14: the "rig" block: custom properties, drivers, object constraints, constraint spaces and the
                         //      data of Child Of, Armature, Transformation, Track To, Locked Track, Limit Distance, Maintain
                         //      Volume, Action and Spline IK
                         // v15: B-Bones ("bbone" line after a bone's "rig" when not the defaults; B-Bone display)
                         // v16: auto-rig: optional lines "autorig" (armature: generated, the meta-rig's rig object),
                         //      "rigmod" (a meta bone's module), "rigtag" (a generated bone's layer and module) and
                         //      "picker" (its character picker button), after the bone's "bbone"
                         // v17: Mesh Sequence Cache modifier: optional lines "meshcache" (on, interpolation, axes, name),
                         //      "cachepath" and "cacheobj" (the .abc file and the Alembic object) after "modifier"
                         // v18: smooth shading per face of the mesh (Blender's sharp_face), sharp edges and auto smooth:
                         //      optional lines "shade" (none / all / mixed, auto smooth, angle, sharp edge count), "sf"
                         //      (a digit per face when mixed) and "h" (sharp edges as vertex pairs) after "pickfaces";
                         //      v5-v17 files: every face follows the object's "slots" smooth flag
                         // v19: the image list ("images" block after the rig block: name, color space, file or generated
                         //      image); each block or line read by version >= or as an optional line
                         // v20: custom bone shapes and colors: optional lines "bshape" (offsets, flags, wire width),
                         //      "bsobj" / "bsxf" (the shape object and the bone it is drawn at) and "bcolor" (the pose
                         //      bone color and the custom colors) after a bone's "picker"; "loose" (loose edges) after the
                         //      "pins" of a mesh
                         // v21: modeling: optional lines "wnormal" (the Weighted Normal: mode, weight, threshold, Keep
                         //      Sharp, Face Influence), "fs" (a face strength digit per face, when any is not Medium) and
                         //      "uvmap" (removed / the UV map's name) after a mesh's "shade"
                         // v22: transform settings: optional lines "cursorrot" (the 3D cursor's rotation) and "pivot" (pivot
                         //      point, Only Locations, transform orientation) after "cursor"
                         // v25: timeline options: optional line "tlopts" (keys of every object, Limit to Frame Range)
                         //      after the markers
                         // v26: the IK solver of an IK constraint ("cik" after its "cn"; IK
                         //      constraints without it open with the FABRIK of before), a bone's IK settings ("boneik" after its
                         //      shape lines) and the character picker layout
                         // v27: color management and render output: optional lines "colormgmt" (look, gamma), "output"
                         //      (file format and its options, video) and "outpath" after "renderx"
                         // v28: UDIM tiles: optional lines "imgtiles N active" + N "tile" lines (number, generated, its
                         //      parameters and the label) after an image's "imgpath"
                         // v31: Auto Merge Vertices: optional line "automerge" (on, Split Edges & Faces, distance) after
                         //      "pivot" (v29, v30 and v32+ are the other sessions' of the modeling wave)
                         // v33: shape keys: optional block "shapekeys" (mode, active, Key name) + per key "sk" (value, range,
                         //      relative key, mute, lock, interpolation, position, name), "skg" (vertex group) and "o" (the
                         //      offsets from the Basis as vertex/x/y/z) after a mesh's "uvmap"; v29-v32 belong to other
                         //      sessions (tools, modifiers, merge, curves)
                         // v37: hair objects: the optional "hairs N" block (hair.h text form: "hr" settings, "hsurf",
                         //      "hdgroup", "hdimage", "hdyn", "hio" instanced objects, "hm" modifiers, "hg" guides with their
                         //      points) after the curves, a "hair <id>" line after a hair object's "slots"; v34-v36 and v38+
                         //      belong to the other sessions of the wave (sculpt, retopo, particles, overlays, fixes)
                         // v35: retopology: optional lines "retopo" (overlay, projection, mirror, the automatic settings, the
                         //      guide count), "retopotarget <name>" and one "rg n x y z ..." per guide after "snap" (v34 is
                         //      the sculpting session's)
                         // v32: curve objects: the "curves N" block (curve.h text form) before "objects", a "curve <id>"
                         //      line after a curve object's "slots"; their evaluated meshes are not saved (made on load)
                         // v29: hard surface: optional lines "ecrease N" / "ebweight N" + a line of "a b value" triples (edge
                         //      creases and bevel weights) after a mesh's "uvmap", and "snap" (snapping settings) after "pivot"
                         // v30: modifier stacks: optional lines "mods N" + per modifier "md <type> <flags> <name>" and "mp
                         //      <settings by Blender's names>" after an object's Mesh Sequence Cache lines, "display <type>
                         //      <hide_render>"; edge creases and bevel weights ("crease N" / "bweight N" + a line of
                         //      vertex pairs and values) after a mesh's "uvmap". v29 is the edit tools' session
                         // v34: sculpt: optional lines "sculptset" + "sbrush <id> ..." (tool settings, brushes not at their
                         //      defaults) after "snap", and per mesh after its shape keys "smask" (masked vertices),
                         //      "sfset" (face sets in runs, color seed), "shide" (hidden faces in runs), "sremesh" (voxel
                         //      remesh settings) and the "mres" ... "mrend" block (multires levels)
                         // v38: viewport shading, overlays and gizmos of the saved view: optional line "viewopts" (key=value
                         //      words, overlay.h) after "view"; v34-v37 belong to the other sessions of the wave
                         // v39: texturing (texpaint.h, texio.c): the optional block "texpaint <projects> <next uid> <hash>
                         //      <binary file>" ... "tpend" before "end" (projects, texture sets, channels, layers, effects as
                         //      text; the painted blocks and the baked maps in "<name>.tltex" next to the file)
                         // v36: particles (particles.h, physics.h): optional lines "gravity x y z use" after "snap", "pfield <field
                         //      by Blender's names>" and "pcoll <collision>" after an object's modifier stack, and the block
                         //      "particles <settings> <systems>" after the image list ("pset"/"psp"/"pexpr" per settings, "psys"/"psname"/
                         //      "pcache"/"pcpath" per system). v34, v35, v37-v39 belong to the other sessions of the wave
                         // v40: collections (collection.h): the optional block "collections" after the particles (the tree,
                         //      the object links, the instancing empties, the hair instancing a collection); the "o" line keeps
                         //      the object's own eye; v39 belongs to another session of the wave
                         // v41: hair shading and dynamics: optional lines "hdyn2" (the strand solver: bend, inertia, stretch, own
                         //      surface collision and distance) and "hmat" (material mode) after a hair's "hdyn"; the new nodes go by
                         //      idname. v39-v40 belong to the other sessions of the wave
                         // v42: rigid bodies (rigidbody.h): optional line "prigid <ob.rigid_body by Blender's names>" after an
                         //      object's "pcoll", and after the collections the block "rigidworld <world>" ["rwdir <bake folder>"]
                         //      "rcons <n>" + n lines "rc <constraint>". v43-v48 belong to the other sessions of the physics wave
                         // v46: liquids: the Liquid modifier (domain, flow, effector) in the stack, its settings by name in its
                         //      "mp" line (liquid.h); v42-v45 and v48 belong to the other sessions of the physics wave
                         // v47: deformable terrain: the Deformable Terrain modifier ("md GRANULAR_TERRAIN" and its settings by
                         //      name in "mp"; older versions skip it); a disk bake is found again next to the file
                         //      ("<file>_granular/<object>/"). v42-v46 and v48 belong to the other sessions of the physics wave
                         // v43: destruction and foliage (destruction.h, foliage.h): the optional blocks "destruction" (fractured
                         //      objects: fracture and glue settings, pieces, glue records) and "foliage" (plants) after the texturing;
                         //      v42 belongs to another session of the wave
                         // v45: fire and smoke (volume_object.h, smoke.h): the optional block "volumes N" after the hairs (per
                         //      volume "vol" settings, "volpath", "volsmoke" with the domain settings by name), a "volume <id>"
                         //      line after a volume object's "slots", "psmoke <settings>" (emitter / collider) after "pcoll", and an
                         //      Attribute node's name ("attrname") after its "label". v42-v44 belong to the other sessions of the wave
                         // v48: named mesh attributes (mesh_attr.h): optional "mattr N" + per attribute "ma <domain> <comps> <color>
                         //      <count> <name>" and "md <values>" after a mesh's sculpt data; the simulation materials' nodes
                         //      (by idname) and the optional "attrname <name>" after the label of an Attribute / Color Attribute node
                         // v53: motion blur: optional line "mblur" (on, shutter, position, steps, rolling shutter type and
                         //      duration, the Vector pass, the 17 points of the shutter curve) after "outpath"; v49-v52 and
                         //      v54-v58 belong to the other sessions of the wave
                         // v54: the World (world.h): optional "world <sampling> <map resolution> <has tree> <name>" after the
                         //      materials, then its tree as a "material" block; Environment Texture nodes' "image" line. v49-v53 and
                         //      v55-v58 belong to the other sessions of the wave
                         // v56: lighting (light.h): optional line "plight <settings by name>" after an object's "psmoke" (temperature,
                         //      exposure, normalize, shadows, portal, spread, light group, light / shadow linking, IES, gobo, solo,
                         //      aim target), and after the rigid body world the block "lighting <mix> <live> <unit> <world group>
                         //      <groups> <files>" + "lgroup <exposure> <tint> <mute> <solo> <name>" and "lfile <kind> <path>" lines.
                         //      v49-v55 and v57-v58 belong to the other sessions of the wave
                         // v57: the scene's compositing tree (compositor.h): the optional block "compositing <use> <tree>" + the tree
                         //      (as a material's; the Image and File Output nodes' "image" line) after the foliage. v49-v56 belong
                         //      to the other sessions of the wave
                         // v58: the Real-Time engine (rt_settings.h): engine 2 in "renderx" and the optional "realtime <settings>"
                         //      line after "mblur"; v49-v57 belong to the other sessions of the wave
                         // v59: the hair dynamics' realistic (GPU) solver: optional "hdyn3" (shape stiffness at the tip, friction,
                         //      volume, surface friction, air, GPU, disk bake, baked) and "hbake <folder>" after a hair's "hmat";
                         //      v49-v58 belong to the other sessions of the wave
                         // v67: Retopology: the optional "retopomesh <name>" line after "retopotarget" (the retopo mesh);
                         //      v60-v66 belong to the other sessions of the wave 0.07
                         // v64: the sequencer (sequencer.h, sequencer_io.c): the optional block "sequencer ..." (sounds with paths
                         //      relative to the file, sound strips with their volume / pan keys, channels) after the compositing
                         //      tree, and the optional "outaudio" line (the movie's audio). v60-v63 belong to the other sessions
                         // v72: the Animation Timeline (animtools.h): optional "mkown <character>" after a marker's "mk", and
                         //      "athumb <base64 PNG>" after an action's curves (the pose library's square preview)
                         // v82: the texturing (texio.c): a fill source's image channel (R, G, B, A of packed maps) as a 5th number
                         //      of its "tpesr" line (before: the color); v72-v81 belong to the other sessions of the wave
                         // v71: movies and image sequences (video_in.h): optional "imgsrc <source> <frames> <start> <offset>
                         //      <cyclic> <auto refresh>" after an image's "imgpath" (and "imgtiles"); reference images
                         //      (refimage.h): optional "pempty <display> <show backgrounds>" and per used slot "pref <slot> <settings>"
                         //      + "prefpath <path>" after an object's "plight"; v60-v70 belong to the other sessions of the wave
                         // v73: the rig panel (rig_panel.h): optional "bcp <shown> <row>" after each bone collection's "bcn"; the face
                         //      modules of the auto-rig are new RigModule types (the "rigmod" line); v72 belongs to another session
                         // v76: the simulation nodes (simnodes.h): optional "simnodes 1" + a tree after the sequencer; every
                         //      simulation node has an "image" line (its object, material or path); v72-v91 belong to the
                         //      other sessions of the 0.08 wave
                         // v81: rotoscoping (mask.h, mask_io.c): the optional block "masks ..." after the sequencer (masks, layers,
                         //      tracks, seeds, splines, points with their keys); the automatic mattes in "<file>.tlroto" beside the
                         //      file. v72-v80 and v82-v91 belong to the other sessions of the wave 0.08
                         // v60: the camera (camera.h): optional "pcamera <settings by name>" and "pcamfocus <object>" after a
                         //      camera's "plight"; "film <pixel filter> <width> <denoiser prefilter>" and "safeareas <8 values>" after
                         //      "realtime". Files before v60 whose resolution scale is the old default 50% open at 100% (Blender's)
                         // v74: the rig physics (rigphys.h): optional "armdyn <settings>" after an armature's "mirror" / "meshpick"
                         //      lines and "bonedyn" / "bonetis" after a bone's "boneik" (only when not the defaults); the
                         //      Muscles & Fat modifier goes through the stack ("TL_TISSUE"). v72, v73 and v75+ belong to the
                         //      other sessions of the wave 0.08
                         // v70: DLSS per render engine (dlss_settings.h): the optional "dlss <viewport final quality final_quality start_sample> x 3"
                         //      line after "realtime"; v60-v69 belong to the other sessions of the 0.07 wave
                         // v85: the sky and the rain (sky.h, rain.h): the optional "rain <settings>" line after "safeareas"
                         //      (the Sky nodes go by idname with their settings as inputs); v72-v84 belong to the other sessions
                         // v86: the Bone Simulation tab (rigphys.h): optional "bonesim <mode, jiggle, influence>" among a
                         //      bone's "bonedyn" / "bonetis" lines and "armsim <influence> <show animated> <baked> <layer>"
                         //      after an armature's "armdyn" (only when not the defaults)
                         // v87: rigs from .blend files (the wave 0.11's import session; other sessions of the wave may
                         //      have taken v87 too): optional "boneinh <inherit scale> <hinge> <no local location>
                         //      <relative parenting> <rotation order>" after a bone's "boneik", "cxb <Blender's constraint
                         //      options>" after a constraint's "cx" lines, "drg <order> <factorised> <additive> <coefficients>"
                         //      after a driver's variables (the Generator) and "modpv 1" after an object's "modifier" line
                         //      (Preserve Volume); each only when not the defaults
                         // v69: the Real-Time engine's MegaLights, screen traces and virtual textures: the optional "realtime2"
                         //      line after "realtime"; v60-v68 and v70 belong to the other sessions of the wave
                         // v79: the pipeline (pipeline.h): the optional block "pipeline ... pend" after the sequencer (linked
                         //      .tlend files by department, the linked objects with their overrides and library hashes); the meshes
                         //      only linked objects use without overrides are written empty (stubs: the library gives them back on
                         //      load). v72-v78 and v80+ belong to the other sessions of the 0.08 wave
                         // v78: the Burn and Wet Layer modifiers (burn.h; their settings by name on the modifier's "mp" line) and
                         //      the terrain's splash / spike_limit settings; v72-v77 belong to the other sessions of the wave 0.08
                         // v80: motion tracking (movieclip.h, clip_io.c): optional "tracking ..." ... "trackingend" (the clips, trackers,
                         //      lens, reconstructions, stabilization, look) and "viewlayers" (render_layers.h) after the
                         //      sequencer; "prlayer <shadow catcher> <holdout>" after an object's camera lines
                         // v84 (R2): volumetrics: the optional "rtvol <10 values>" (Real-Time volumes, fog froxels, depth of field,
                         //      motion blur) and "volfog <settings by name>" (the fog) lines after "realtime2", "plvol <settings>"
                         //      (a lamp's volumetric light) after an object's "plight"; v72-v91 belong to the other sessions of the 0.08 wave
                         // v83: the Real-Time engine's cluster LOD hierarchy (Nanite) and final render percentage: the optional
                         //      "realtime3 <nanite> <error px> <final %>" line after "realtime2"; v72-v82 and v84+ belong to the other sessions
                         // v86 (wave 0.10, the rain): the optional "rain2 <dry time> <drops> <drop size>" line after "rain"
                         // v86 (wave 0.10, crowd): the crowd nodes (crowd.h): the optional "crowdnodes 1" + the tree after the
                         //      masks (their agents are runtime: simulated again)
                         // v87 (wave 0.11, the storm): the World's weather (storm.h): the optional "storm <key> <value>..." line
                         //      and its "skey <frame> <azimuth> <distance> <intensity> <kind> <seed>" lines after the World
                         // v87 (wave 0.11, Real-Time): the final render's time limit: the optional "realtime4 <seconds>" line after
                         //      "realtime3"
                         // v87 (wave 0.11, rain and snow): the optional "rain3 <settings by name>" line after "rain2" (snow,
                         //      force fields, splashes, the moving objects' own wetness and drops) and "orain <mode> <drying>
                         //      <porosity>" after an object's "prlayer" (ObjectRain, only when not the default)
                         // v88 (0.13, the video editor): the sequencer's picture strips: a "sstrip" with flag 64 is followed by its
                         //      "svis <type> <settings by name>" line (sequencer_io.c) and its opacity keys; the "sequencer" line
                         //      ends with Post Processing > Sequencer
                         // v89 (0.16): the optional face controls board of an armature after its picker ("faceboard <n>",
                         //      per item "fbi <mode> <placed> <x> <y> <w> <h> <range>", "fbb <bone>", "fbl <label>")
                         // v90 (0.20): Film > Transparent at the end of the "film" line; "apose <role> <owner>" after a
                         //      pose action's "athumb" (the Pose Library); "pkopt <no sil> <no links> <rgba>" before an
                         //      armature's "pickers" (the picker's silhouette and lines); "psplat 1 <scale>" after an object's "pempty"
                         //      (Gaussian splats)
                         // v91 (0.23): the Voxel Fluid modifier ("md TL_VOXEL_FLUID", its settings by name in "mp")
                         // v92 (0.23): the Armature modifier's Preserve Volume mixed per vertex by a group ("moddqb")
                         // v92 (plan F1, I11): channel sets after the markers / "tlopts", only when there are any:
                         //      "chsets <count> <active>", per set "chset <kind> <items> <name>" and per item
                         //      "ci <channel>" (-1: the whole control), "cio <object>", "cib <bone>", "cip <property>"
                         // v92 (plan F2, M4a / I13): the NLA at the end of the file, only when there are tracks: "nla
                         //      <tracks>", "nlat", "nlas", "nlam", "nlasnd" (save_nla)
                         // v94 (tudo animável): "sceneact <action>" after the actions (the scene's own curves:
                         //      render settings, the World's nodes; animprop.h); drivers may belong to the scene
                         //      (object -2) and curves / drivers name any animatable property by its Blender path
                         // v93 (plan F4-6, M5d): the sequencer's meta strips (flag 128, "smeta" and the nested strips)
                         //      and scene strips (flag 256, "sscene"): sequencer_io.c
                         // v94 (0.23): the camera bound to a marker ("mkcam <camera>" after its "mk" / "mkown"; Ctrl+B)
                         // v95 (drivers do .blend): after a driver's "drg", "drx <use_self> <fmods> <vars> <var flags...>"
                         //      (bits of use_self: +2 invalid, +4 cut as an int, then "<lo> <hi>" at the end, +8 as a
                         //      boolean: Driver.round, optional, ignored by older readers)
                         //      and one "drf" per F-modifier of its curve (rig.h: DriverFMod); up to 16 variables, the
                         //      Context Property type (4) and the Euler orders / swing axes of Transform Channel
                         //      and (hair do .blend): a hair's .blend particle system after its guides
                         //      ("hpsys" ... "hpsysend": hair_psys.c)
                         // v96 (fur do .blend): "hpsyss <levels> <render levels> <boundary> <creases> <limit> <simple>"
                         //      in a hair's particle system block: the emitter's Subdivision before it (older versions
                         //      skip the line)
                         // v97 (materiais, same release): after each material's tree "minst <parent index>" and one
                         //      "movr <name>" per overridden parameter (material instances, material_instance.h)
                         // v97 (cenas e View Layers): the scene's embedded scenes ("sceneembeds <count> <active>" and one
                         //      "sembed" + "sembedn" per embed, scene_embed.h) at the end of a scene, and after the
                         //      file's "end" the other scenes of the file ("tlscenes <count> <active> <next uid>", one
                         //      "tlslot <uid> <share> <name>" per scene, then per parked scene "tlscene <uid>" + a whole
                         //      .tlend of it up to its "end", then "tlscenes_end"): a file with one scene ends at "end"
                         //      as before
                         // v106 (plan F7, Grease Pencil; notas-dev/grease-pencil.md): the optional blocks "gpencils <n>"
                         //      (gpencil.h's text) and "gptool" after the volumes, "gpencil <slot>" after a Grease Pencil
                         //      object's "slots" line, "gpmat" after a Grease Pencil material's tree; object type 8
                         // v98 (mocap MC1): the scene's mocap takes before "end": "mocaptakes <count> <active>" and one
                         //      "mocaptake <name>	<path of the .tlmocap>" per take (relative to the file's folder when
                         //      inside it; mocap_take.h); older versions skip them
                         //      Rivora Engine export only (tlend_engine.h, Q19): "evalmeshes <n>" before "end" (per object
                         //      "evalmesh <object> <nv> <nf>" + a mesh block's v / f / t lines and "vgroups": the stack but
                         //      the Armature) and up to 4 "bake <output> <color space> <file>" after a node's lines (the
                         //      reader skips both; a Tlender of before 2026-11-19 stops at a "bake" line)
                         // v99 (external data, #159/#160): the paths of files inside the file's folder are "//sub/x.png"
                         //      (textures, image list, reference images, Alembic caches, volumes, fonts; io_path_store),
                         //      "extpaths <absolute> <autopack>" after "outpath" when not 0 0, and after the scenes
                         //      "tlassets <n>" + "fa <size> <hash> <path>" per file (fingerprints for the search of missing
                         //      files, assetfind.h) and "tlpacked <n>" + per packed file "pf <size> <hash> <path>", its
                         //      bytes and a newline, then "tlpacked_end" (packfile.h)
                         // v100 (#166): "scenecam <camera>" after "safeareas" when the scene has its camera (Scene.camera)
                         // v101: "bonesel 0" after a bone's "boneinh" when the bone is not Selectable (Bone.hide_select);
                         //       the "film" line's 5th number: the temporal denoise of Ctrl+F12 (RenderSettings.denoise_temporal)
                         // v102: "cxlim 0" after a Limit Location / Rotation / Scale's "cxu" when its Affect Transform is off
                         //       (BoneConstraint.limit_transform; on without the line, also in older files)
                         // v103: the key's pins: "mlpins" after a mask seed with the pins' radii (optional), and the
                         //       mattes' sidecar TLROTO2 with 16-bit frames (the matting's continuous alpha)
                         // v104: the key's image plane (keyplane.h): "okeyplane <shading> <cast> <receive> <distance>
                         //       <layer>\t<mask>" after an object's "orain" when it is a plane, "okparea <plane>" when the
                         //       object is an area of one (both optional)
                         // v105: the key's PBR maps (keyplane.h, A5): "okpbr <normal strength>\t<folder>" after "okeyplane"
                         //       when the plane has a folder of baked maps or a strength other than 1 (optional); the
                         //       plane's shading 2 = lit by the scene with the maps (older versions read it as lit)
                         // v106: Grease Pencil (the grease-pencil branch; described above, with v98)
                         // v107: shader node groups (shgroup.h): optional "shgroups <n>" before "materials", the groups
                         //       inside others first, each "shgroup <name>", "sgin" / "sgout <type> <flags> <default x4>
                         //       <min> <max> <identifier> <name>" per socket and its tree; a group's node (instance,
                         //       Group Input / Output) has "group <name>" right after its "node" line
                         // v108: the join of v106 (Grease Pencil) and v107 (shader node groups), two branches never
                         //       published: nothing new, both kinds of blocks; all of them are optional lines told by
                         //       their label, so the 106 and 107 files of either branch open (notas-dev/tlend-versao-108.md)

static void set_err(char* err, size_t cap, const char* fmt, ...) {
    if (!err || !cap) return;
    va_list a;
    va_start(a, fmt);
    vsnprintf(err, cap, fmt, a);
    va_end(a);
}

static void clean_name(char* dst, size_t cap, const char* src) {
    snprintf(dst, cap, "%s", src);
    for (char* c = dst; *c; c++)
        if (*c == '\n' || *c == '\r') *c = ' ';
}

static void save_tree(FILE* f, const NodeTree* t);
static bool read_line(FILE* f, char** buf, size_t* cap);

// v107: the shader node groups, the ones inside others first (so each is complete when another one reads it).
static void save_shader_groups(FILE* f, const Scene* s) {
    int n = shgroup_count(s);
    int* order = n ? malloc(sizeof *order * (size_t)n) : NULL;
    if (!order) return;
    shgroups_sorted(s, order);
    fprintf(f, "shgroups %d\n", n);
    for (int i = 0; i < n; i++) {
        const ShGroup* g = shgroup_at(s, order[i]);
        char name[SHG_NAME_LEN];
        clean_name(name, sizeof name, g->name);
        fprintf(f, "shgroup %s\n", name);
        for (int side = 0; side < 2; side++)
            for (int k = 0; k < (side ? g->nout : g->nin); k++) {
                const ShGroupSocket* q = side ? &g->out[k] : &g->in[k];
                char ident[SHG_IDENT_LEN], sock[SHG_NAME_LEN];
                clean_name(ident, sizeof ident, q->ident);
                for (char* c = ident; *c; c++)
                    if (*c == ' ') *c = '_';
                clean_name(sock, sizeof sock, q->name);
                fprintf(f, "%s %d %u %.9g %.9g %.9g %.9g %.9g %.9g %s %s\n", side ? "sgout" : "sgin", q->type,
                        (unsigned)q->flags, q->def[0], q->def[1], q->def[2], q->def[3], q->min, q->max, ident, sock);
            }
        save_tree(f, g->tree);
    }
    free(order);
}

// v33: shape keys after a mesh's last line: "shapekeys count active relative eval_time lock edit_mode name", then per key
// "sk value min max relative mute lock interp pos offsets name", "skg group" and "o" with vertex/offset quads.
static void save_shapekeys(FILE* f, const Mesh* m) {
    const ShapeKeys* sk = m->sk;
    char name[TL_SHAPEKEY_NAME_LEN];
    clean_name(name, sizeof name, sk->name);
    fprintf(f, "shapekeys %d %d %d %.9g %d %d %s\n", sk->count, sk->active, sk->use_relative ? 1 : 0, sk->eval_time,
            sk->show_only ? 1 : 0, sk->edit_mode ? 1 : 0, name);
    for (int i = 0; i < sk->count; i++) {
        const ShapeKey* k = &sk->keys[i];
        clean_name(name, sizeof name, k->name);
        fprintf(f, "sk %.9g %.9g %.9g %d %d %d %d %.9g %u %s\n", k->value, k->slider_min, k->slider_max, k->relative,
                k->mute ? 1 : 0, k->lock_shape ? 1 : 0, k->interp, k->pos, k->n, name);
        clean_name(name, sizeof name, k->vgroup);
        fprintf(f, "skg %s\no", name);
        for (uint32_t e = 0; e < k->n; e++) fprintf(f, " %u %.9g %.9g %.9g", k->vi[e], k->d[e].x, k->d[e].y, k->d[e].z);
        fputc('\n', f);
    }
}


static void save_tree(FILE* f, const NodeTree* t);
// The Rivora Engine export (tlend_engine.h) while scene_save_file_engine writes: the bake lines and the evaluated meshes
static const TlendEngineExtras* s_engine;

// Material block: name, then its node tree (nodes by Blender idname, inputs by index, links).
static void save_material(FILE* f, const Material* m) {
    char name[TL_MAT_NAME_LEN];
    clean_name(name, sizeof name, m->name);
    fprintf(f, "material %s\n", name);
    save_tree(f, m->tree);
    if (m->instance_of > 0) { // material_instance.h: "minst <parent index>", then one "movr <name>" per override
        fprintf(f, "minst %d\n", m->instance_of - 1);
        for (int i = 0; i < m->override_count; i++) {
            char ov[NODE_LABEL_LEN];
            clean_name(ov, sizeof ov, m->overrides[i]);
            fprintf(f, "movr %s\n", ov);
        }
    }
    if (m->is_gpencil) { // v106: a Grease Pencil material (gpencil_material.h)
        const MaterialGpStyle* g = &m->gp;
        fprintf(f, "gpmat %d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", g->show_stroke, g->show_fill, g->stroke_mode,
                g->stroke_rgba[0], g->stroke_rgba[1], g->stroke_rgba[2], g->stroke_rgba[3], g->fill_rgba[0], g->fill_rgba[1],
                g->fill_rgba[2], g->fill_rgba[3]);
    }
}

// A node tree (a material's, or the scene's compositing tree since v57): nodes by Blender idname, inputs by index, links.
static void save_tree_nodes(FILE* f, const NodeTree* t, const NodeTree* source);
static void save_tree(FILE* f, const NodeTree* t) {
    // The Rivora Engine export has no node groups: the tree goes flattened (shgroup.h)
    NodeTree* flat = NULL;
    const NodeTree* w = s_engine ? shgroup_view(t, &flat) : t;
    save_tree_nodes(f, w, t);
    free(flat);
}

// The node of `source` that node i of its flattened copy t is (the source's nodes that are not groups come first, in
// their order), -1 for one that came from inside a group.
static int source_node(const NodeTree* t, const NodeTree* source, int i) {
    if (t == source) return i;
    for (int k = 0; k < source->node_count; k++)
        if (!node_type_is_shgroup(source->nodes[k].type) && i-- == 0) return k;
    return -1;
}

static void save_tree_nodes(FILE* f, const NodeTree* t, const NodeTree* source) {
    fprintf(f, "tree %d %d %d %.9g %.9g %.9g\n", t->node_count, t->link_count, t->active, t->view_x, t->view_y, t->zoom);
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        const NodeDef* d = node_def(n->type);
        fprintf(f, "node %s %.9g %.9g %u %d %d %d %d %d\n", d->idname, n->x, n->y, n->panels_open, n->prop[0], n->prop[1],
                n->prop[2], n->prop[3], d->nin);
        if (node_type_is_shgroup(n->type)) { // v107: by the group's name (the types are the process's)
            const ShGroup* g = shgroup_of_type(n->type);
            char gname[SHG_NAME_LEN];
            clean_name(gname, sizeof gname, g ? g->name : "");
            fprintf(f, "group %s\n", gname);
        }
        for (int k = 0; k < d->nin; k++)
            fprintf(f, "in %.9g %.9g %.9g %.9g\n", n->in[k][0], n->in[k][1], n->in[k][2], n->in[k][3]);
        fprintf(f, "value %.9g %.9g %.9g %.9g\n", n->value[0], n->value[1], n->value[2], n->value[3]);
        fprintf(f, "ramp %d", n->ramp_count);
        for (int k = 0; k < n->ramp_count; k++)
            fprintf(f, " %.9g %.9g %.9g %.9g %.9g", n->ramp[k][0], n->ramp[k][1], n->ramp[k][2], n->ramp[k][3], n->ramp[k][4]);
        fputc('\n', f);
        if (node_type_uses_image(n->type) || n->type == CMP_NODE_IMAGE || n->type == CMP_NODE_FILE_OUTPUT ||
            (n->type >= SIM_NODE_FIRST && !node_type_is_shgroup(n->type)) ||
            n->type == CMP_NODE_MASK || n->type == CMP_NODE_CRYPTOMATTE)
        {
            char stored[TL_IMAGE_PATH_LEN + 8]; // v99: a texture inside the .tlend's folder as "//sub/x.png" (#160)
            if (node_type_uses_image(n->type) || n->type == CMP_NODE_IMAGE) io_path_store(n->image, stored, sizeof stored);
            else snprintf(stored, sizeof stored, "%s", n->image);
            fprintf(f, "image %s\n", stored); // UTF-8 path or a name (the simulation nodes: their object, v76)
        }
        char label[NODE_LABEL_LEN];
        clean_name(label, sizeof label, n->label);
        fprintf(f, "label %s\n", label); // the rest of the line; empty: the node type's name
        // v45 / v48: the Attribute (a mesh attribute or a volume grid) / Color Attribute nodes' name (Node.image)
        if ((n->type == NODE_ATTRIBUTE || n->type == NODE_COLOR_ATTRIBUTE) && n->image[0]) fprintf(f, "attrname %s\n", n->image);
        if (n->type == NODE_SKY && n->image[0]) fprintf(f, "skysun %s\n", n->image); // v85: the Sky node's sun object
        // v98 (Q19 of the Rivora Engine): "bake <output> <color space> <file>", only in the Rivora Engine export
        const TlendBakeNode* bk = s_engine ? tlend_engine_bake_of(s_engine, source, source_node(t, source, i)) : NULL;
        for (int k = 0; bk && k < bk->count; k++) fprintf(f, "bake %d %d %s\n", bk->sock[k], bk->colorspace[k], bk->file[k]);
    }
    for (int i = 0; i < t->link_count; i++)
        fprintf(f, "link %d %d %d %d\n", t->links[i].from, t->links[i].from_sock, t->links[i].to, t->links[i].to_sock);
}

static bool read_line(FILE* f, char** buf, size_t* cap);
static bool read_optional_line(FILE* f, char** line, size_t* cap, const char* tag);
static bool read_name_line(FILE* f, char** line, size_t* cap, const char* tag, char* out, size_t out_cap);
static bool read_optional_line(FILE* f, char** line, size_t* cap, const char* tag);

static bool load_tree(FILE* f, int version, char** line, size_t* cap, NodeTree* t, const char* what, char* err, size_t err_cap);
// M2a: a geometry node group's tree is being read: its idnames are looked up among the geometry nodes first (Blender's
// "NodeGroupInput" is also a compositor node)
static bool s_geo_tree_loading;
// v107: the scene being read, where the "group <name>" of a node is looked up
static Scene* s_loading_scene;

// The node type of a group's node by the group's name and the node's role. A group the file does not have before this
// tree (a damaged file), or one that would hold itself, gives an empty group: the node stays, so the links keep their
// node numbers.
static const NodeDef* load_group_def(const NodeTree* t, const char* name, int role) {
    Scene* s = s_loading_scene;
    if (!s) return NULL;
    int gi = shgroup_find(s, name);
    const ShGroup* host = shgroup_at(s, shgroup_of_tree(s, t));
    if (gi >= 0 && role == SHG_ROLE_INSTANCE && shgroup_would_cycle(host, shgroup_at(s, gi))) {
        tl_log(TL_LOG_WARN, TR("O grupo de nós '%s' ficaria dentro dele mesmo: um grupo vazio entrou no lugar."), name);
        gi = -1;
    } else if (gi < 0) {
        tl_log(TL_LOG_WARN, TR("O grupo de nós '%s' não está no arquivo: um grupo vazio entrou no lugar."), name);
    }
    if (gi < 0) gi = shgroup_new(s, name);
    const ShGroup* g = shgroup_at(s, gi);
    return g ? node_def(shgroup_node_type(g, role)) : NULL;
}

static bool load_material(FILE* f, int version, char** line, size_t* cap, Material* m, char* err, size_t err_cap) {
    if (!read_line(f, line, cap) || strncmp(*line, "material ", 9) != 0) {
        set_err(err, err_cap, TR("Material inválido."));
        return false;
    }
    if (!material_init(m, *line + 9)) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    if (!load_tree(f, version, line, cap, m->tree, m->name, err, err_cap)) return false;
    if (read_optional_line(f, line, cap, "minst")) { // an instance (material_instance.h): checked by the sync
        int p = -1;
        if (sscanf(*line, "minst %d", &p) == 1 && p >= 0) m->instance_of = p + 1;
        while (read_optional_line(f, line, cap, "movr"))
            if (m->override_count < MAT_MAX_OVERRIDES)
                snprintf(m->overrides[m->override_count++], NODE_LABEL_LEN, "%s", (*line)[4] == ' ' ? *line + 5 : "");
    }
    if (version >= 106 && read_optional_line(f, line, cap, "gpmat")) {
        MaterialGpStyle* g = &m->gp;
        int stroke = 1, fill = 0, mode = 0;
        material_gp_style_default(g);
        if (sscanf(*line, "gpmat %d %d %d %f %f %f %f %f %f %f %f", &stroke, &fill, &mode, &g->stroke_rgba[0],
                   &g->stroke_rgba[1], &g->stroke_rgba[2], &g->stroke_rgba[3], &g->fill_rgba[0], &g->fill_rgba[1],
                   &g->fill_rgba[2], &g->fill_rgba[3]) != 11) {
            set_err(err, err_cap, TR("Material inválido."));
            return false;
        }
        g->show_stroke = stroke != 0;
        g->show_fill = fill != 0;
        g->stroke_mode = GP_STROKE_LINE;
        m->is_gpencil = true;
    }
    return true;
}

// what: the material's name (or "Compositing") for the errors.
static bool load_tree(FILE* f, int version, char** line, size_t* cap, NodeTree* t, const char* what, char* err, size_t err_cap) {
    nodetree_init(t);
    int nn = 0, nl = 0, active = -1;
    float vx = 0, vy = 0, zoom = 1;
    if (!read_line(f, line, cap) || sscanf(*line, "tree %d %d %d %f %f %f", &nn, &nl, &active, &vx, &vy, &zoom) != 6 ||
        nn < 0 || nn > NT_MAX_NODES || nl < 0 || nl > NT_MAX_LINKS) {
        set_err(err, err_cap, TR("Árvore de nodes inválida no material '%s'."), what);
        return false;
    }
    t->view_x = vx;
    t->view_y = vy;
    t->zoom = zoom > 0.05f && zoom < 20.0f ? zoom : 1.0f;
    for (int i = 0; i < nn; i++) {
        char idname[64] = "";
        float x = 0, y = 0;
        unsigned panels = 0;
        int p[4] = { 0 }, nin = 0;
        if (!read_line(f, line, cap) || sscanf(*line, "node %63s %f %f %u %d %d %d %d %d", idname, &x, &y, &panels, &p[0],
                                               &p[1], &p[2], &p[3], &nin) != 9) {
            set_err(err, err_cap, TR("Node inválido no material '%s'."), what);
            return false;
        }
        // v107: a node group's node is told by the "group" line (the compositor has a "NodeGroupInput" too)
        static const char* const group_idname[3] = { "ShaderNodeGroup", "NodeGroupInput", "NodeGroupOutput" };
        const NodeDef* d = NULL;
        for (int role = 0; role < 3 && !d; role++)
            if (strcmp(idname, group_idname[role]) == 0 && read_optional_line(f, line, cap, "group"))
                d = load_group_def(t, (*line)[5] == ' ' ? *line + 6 : "", role);
        if (!d && s_geo_tree_loading) d = geonode_def_by_idname(idname); // M2a: a geometry tree's own first
        if (!d) d = node_def_by_idname(idname);
        if (!d || nin < 0 || nin > NODE_MAX_IN) {
            set_err(err, err_cap, TR("Tipo de node desconhecido: %s."), idname);
            return false;
        }
        int ni = nodetree_add_node(t, d->type, x, y);
        Node* n = &t->nodes[ni];
        n->panels_open = panels;
        for (int k = 0; k < SVM_PROPS; k++)
            if (k < d->nprops) n->prop[k] = p[k] >= 0 && p[k] < d->props[k].count ? p[k] : d->props[k].def;
        if ((d->type == NODE_VALUE || d->type == NODE_RGB) && d->nprops <= MATPARAM_PROP) // a material parameter's mark
            n->prop[MATPARAM_PROP] = p[MATPARAM_PROP] == 1;
        for (int k = 0; k < nin; k++) {
            float v[4];
            if (!read_line(f, line, cap) || sscanf(*line, "in %f %f %f %f", &v[0], &v[1], &v[2], &v[3]) != 4) {
                set_err(err, err_cap, TR("Entrada inválida no material '%s'."), what);
                return false;
            }
            if (k < d->nin) memcpy(n->in[k], v, sizeof v);
        }
        if (d->type == NODE_BUMP && nin < 5) n->in[4][0] = 1.0f; // saved before the Filter Width: the full pixel
        if (d->type == NODE_TEX_NOISE && nin == 6) { // before v75: 3D fBM; Vector, Scale, Detail, Roughness, Lacunarity, Distortion
            float old[6][4];
            memcpy(old, n->in, sizeof old);
            static const int to[6] = { 0, 2, 3, 4, 5, 8 };
            for (int k = 0; k < 6; k++) memcpy(n->in[to[k]], old[k], sizeof old[k]);
            n->in[1][0] = 0.0f; // W
            n->in[6][0] = 0.0f; // Offset
            n->in[7][0] = 1.0f; // Gain
            n->prop[2] = p[0] != 0; // Normalize was the only property
            n->prop[0] = 2;
            n->prop[1] = NOISE_FBM;
        }
        if (!read_line(f, line, cap) ||
            sscanf(*line, "value %f %f %f %f", &n->value[0], &n->value[1], &n->value[2], &n->value[3]) != 4 ||
            !read_line(f, line, cap) || strncmp(*line, "ramp ", 5) != 0) {
            set_err(err, err_cap, TR("Node inválido no material '%s'."), what);
            return false;
        }
        char* q = *line + 5;
        char* end = NULL;
        long rc = strtol(q, &end, 10);
        if (end == q || rc < 0 || rc > RAMP_MAX_STOPS) {
            set_err(err, err_cap, TR("Rampa de cor inválida no material '%s'."), what);
            return false;
        }
        n->ramp_count = (int)rc;
        for (int k = 0; k < n->ramp_count * 5; k++) {
            q = end;
            n->ramp[k / 5][k % 5] = strtof(q, &end);
            if (end == q) {
                set_err(err, err_cap, TR("Rampa de cor inválida no material '%s'."), what);
                return false;
            }
        }
        if ((version >= 6 && node_type_uses_image(n->type)) || n->type == CMP_NODE_IMAGE || n->type == CMP_NODE_FILE_OUTPUT ||
            (n->type >= SIM_NODE_FIRST && !node_type_is_shgroup(n->type)) || n->type == CMP_NODE_MASK ||
            n->type == CMP_NODE_CRYPTOMATTE) {
            if (!read_line(f, line, cap) || strncmp(*line, "image", 5) != 0) {
                set_err(err, err_cap, TR("Imagem inválida no material '%s'."), what);
                return false;
            }
            if (node_type_uses_image(n->type) || n->type == CMP_NODE_IMAGE) // v99: "//" = the .tlend's folder (#160)
                io_path_load((*line)[5] == ' ' ? *line + 6 : "", n->image, sizeof n->image);
            else snprintf(n->image, sizeof n->image, "%s", (*line)[5] == ' ' ? *line + 6 : "");
        }
        if (version >= 9) {
            if (!read_line(f, line, cap) || strncmp(*line, "label", 5) != 0) {
                set_err(err, err_cap, TR("Node inválido no material '%s'."), what);
                return false;
            }
            snprintf(n->label, sizeof n->label, "%s", (*line)[5] == ' ' ? *line + 6 : "");
        }
        if ((n->type == NODE_ATTRIBUTE || n->type == NODE_COLOR_ATTRIBUTE) && read_optional_line(f, line, cap, "attrname"))
            snprintf(n->image, sizeof n->image, "%s", (*line)[8] == ' ' ? *line + 9 : "");
        if (n->type == NODE_SKY && read_optional_line(f, line, cap, "skysun"))
            snprintf(n->image, sizeof n->image, "%s", (*line)[6] == ' ' ? *line + 7 : "");
        while (read_optional_line(f, line, cap, "bake")) {} // the Rivora Engine export's baked images (the Engine reads them)
    }
    for (int i = 0; i < nl; i++) {
        int a, b, c, d;
        if (!read_line(f, line, cap) || sscanf(*line, "link %d %d %d %d", &a, &b, &c, &d) != 4) {
            set_err(err, err_cap, TR("Ligação inválida no material '%s'."), what);
            return false;
        }
        nodetree_link(t, a, b, c, d); // invalid links are dropped
    }
    t->active = active >= 0 && active < t->node_count ? active : -1;
    return true;
}
// --- Animation (v11): actions, layers, AnimGraphs, bone rigging ------------------------------------------------------

#define KEY_LINE_MAX 256 // a "k" line: 9 floats in %.9g (at most 15 characters each), 5 small numbers and the spaces
static int key_line(char* out, const BezKey* b) {
    int n = snprintf(out, KEY_LINE_MAX, "k %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d %d %d %.9g %.9g %.9g\n", b->frame, b->value,
                     b->lx, b->ly, b->rx, b->ry, b->interp, b->easing, b->hl, b->hr, b->type, b->back, b->amplitude, b->period);
    return n < 0 ? 0 : n < KEY_LINE_MAX ? n : KEY_LINE_MAX - 1;
}

static void save_keys(FILE* f, const FCurve* c) {
    char line[KEY_LINE_MAX];
    for (int k = 0; k < c->count; k++) fwrite(line, 1, (size_t)key_line(line, &c->keys[k]), f);
}

// The keys of many curves as text on the thread pool, then written in order: the same bytes as save_keys one curve
// after the other. A baked or mocap animation has millions of keys and the printf of their floats was most of a save
// (3,3 s for a scene of 1,3 million keys / 143 MB, the autosave holding the interface that long).
typedef struct KeysText {
    const FCurve* const* curves;
    char** text;
    size_t* len;
} KeysText;

static void keys_text_job(void* arg, int i) {
    KeysText* j = arg;
    const FCurve* c = j->curves[i];
    j->text[i] = NULL;
    j->len[i] = 0;
    if (c->count <= 0) return;
    char* t = malloc((size_t)c->count * KEY_LINE_MAX);
    if (!t) return; // written by save_keys instead
    size_t at = 0;
    for (int k = 0; k < c->count; k++) at += (size_t)key_line(t + at, &c->keys[k]);
    j->text[i] = t;
    j->len[i] = at;
}

#define KEYS_BATCH 512 // curves formatted together (bounds the text held at once)

static void save_name_line(FILE* f, const char* tag, const char* name) {
    char clean[256];
    clean_name(clean, sizeof clean, name);
    fprintf(f, "%s %s\n", tag, clean);
}

// Actions in slot order; act_id[slot] gets the index in the file (-1 for free slots).
static void save_actions(FILE* f, const Scene* s, int* act_id) {
    int n = 0;
    for (int i = 0; i < s->action_cap; i++) act_id[i] = s->actions[i].used ? n++ : -1;
    fprintf(f, "actions %d\n", n);
    for (int i = 0; i < s->action_cap; i++) {
        const Action* a = &s->actions[i];
        if (!a->used) continue;
        char name[TL_ACTION_NAME_LEN];
        clean_name(name, sizeof name, a->name);
        fprintf(f, "action %d %d %.9g %.9g %d %d %s\n", a->curve_count, a->manual_range ? 1 : 0, a->range_start,
                a->range_end, a->cyclic ? 1 : 0, a->is_pose ? 1 : 0, name);
        for (int c0 = 0; c0 < a->curve_count; c0 += KEYS_BATCH) {
            int nb = a->curve_count - c0 < KEYS_BATCH ? a->curve_count - c0 : KEYS_BATCH;
            const FCurve* curves[KEYS_BATCH];
            char* text[KEYS_BATCH];
            size_t len[KEYS_BATCH];
            long long keys = 0;
            for (int q = 0; q < nb; q++) {
                curves[q] = &a->curves[c0 + q];
                text[q] = NULL;
                len[q] = 0;
                keys += curves[q]->count;
            }
            KeysText job = { curves, text, len };
            if (keys >= 4096) tl_parallel_for(nb, keys_text_job, &job); // a small action: one curve after the other
            for (int q = 0; q < nb; q++) {
                const FCurve* cu = curves[q];
                int flags = (cu->mute ? 1 : 0) | (cu->lock ? 2 : 0) | (cu->hide ? 4 : 0);
                fprintf(f, "fc %d %d %d %d %d %.9g %.9g %.9g\n", cu->channel, cu->count, cu->pre, cu->post, flags,
                        cu->noise_strength, cu->noise_scale, cu->noise_phase);
                save_name_line(f, "fb", cu->bone);
                save_name_line(f, "fp", cu->prop);
                if (text[q]) fwrite(text[q], 1, len[q], f);
                else save_keys(f, cu);
                free(text[q]);
            }
        }
        if (a->thumb_png && a->thumb_png_size > 0) { // v72: the pose library's preview (base64 PNG)
            char* b64 = gltf_base64_encode(a->thumb_png, (size_t)a->thumb_png_size);
            if (b64) fprintf(f, "athumb %s\n", b64);
            free(b64);
        }
        if (a->is_pose && (a->pose_owner[0] || a->pose_role)) { // v90: the Pose Library's owner and role
            char owner[TL_ACTION_NAME_LEN];
            clean_name(owner, sizeof owner, a->pose_owner);
            fprintf(f, "apose %d %s\n", a->pose_role, owner);
        }
    }
}

static void save_layers(FILE* f, const Scene* s) {
    fprintf(f, "layers %d %d\n", s->layer_count, s->layer_active);
    for (int l = 0; l < s->layer_count; l++) {
        const AnimLayer* L = &s->layers[l];
        char name[TL_LAYER_NAME_LEN];
        clean_name(name, sizeof name, L->name);
        fprintf(f, "layer %d %d %d %d %d %d %d %.9g %.6g %.6g %.6g %d %s\n", L->mode, L->rot_mode, L->scale_mode, L->mute ? 1 : 0,
                L->solo ? 1 : 0, L->lock ? 1 : 0, L->ghost ? 1 : 0, L->weight, L->color[0], L->color[1], L->color[2],
                L->weight_curve.count, name);
        save_keys(f, &L->weight_curve);
    }
}

// v92 (optional line, plan items M4a and I13): the NLA. "nla <tracks>", per track "nlat <object> <mute> <solo> <lock>
// <strips> <name>", per strip "nlas <action> <start> <end> <action start> <action end> <scale> <repeat> <blend in>
// <blend out> <influence> <blend> <extend> <mute> <reversed> <own influence> <influence keys> <time warp> <cyclic>
// <time keys> <enter> <sound volume> <name>", the keys of the two curves, then the optional "nlam <x> <y> <z> <bone>"
// (the matched bone and its offset) and "nlasnd <path>" (the clip's sound).
static void save_nla(FILE* f, const Scene* s, const int* act_id) {
    int n = nla_track_total(s);
    if (!n) return;
    fprintf(f, "nla %d\n", n);
    for (int i = 0; i < n; i++) {
        const NlaTrack* t = nla_track_c(s, i);
        char name[TL_NLA_NAME_LEN];
        clean_name(name, sizeof name, t->name);
        fprintf(f, "nlat %d %d %d %d %d %s\n", t->object, t->mute ? 1 : 0, t->solo ? 1 : 0, t->lock ? 1 : 0, t->count, name);
        for (int k = 0; k < t->count; k++) {
            const NlaStrip* st = &t->strips[k];
            clean_name(name, sizeof name, st->name);
            fprintf(f, "nlas %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d %d %d %d %d %d %d %d %.9g %s\n",
                    st->action >= 0 && st->action < s->action_cap ? act_id[st->action] : -1, st->start, st->end, st->act_start,
                    st->act_end, st->scale, st->repeat, st->blend_in, st->blend_out, st->influence, st->blend, st->extend,
                    st->mute ? 1 : 0, st->reversed ? 1 : 0, st->use_influence ? 1 : 0, st->influence_curve.count,
                    st->use_time ? 1 : 0, st->time_cyclic ? 1 : 0, st->time_curve.count, st->enter, st->sound_volume, name);
            save_keys(f, &st->influence_curve);
            save_keys(f, &st->time_curve);
            if (st->match_bone[0]) {
                char bone[TL_CURVE_BONE_LEN];
                clean_name(bone, sizeof bone, st->match_bone);
                fprintf(f, "nlam %.9g %.9g %.9g %s\n", st->match_offset[0], st->match_offset[1], st->match_offset[2], bone);
            }
            if (st->sound[0]) {
                char snd[TL_NLA_SOUND_LEN];
                clean_name(snd, sizeof snd, st->sound);
                fprintf(f, "nlasnd %s\n", snd);
            }
        }
    }
}

static void save_graphs(FILE* f, const Scene* s, const int* act_id, int* graph_id) {
    int n = 0;
    for (int i = 0; i < s->graph_cap; i++) graph_id[i] = s->graphs[i].used ? n++ : -1;
    fprintf(f, "graphs %d\n", n);
#define ACT(a) ((a) >= 0 && (a) < s->action_cap ? act_id[(a)] : -1)
    for (int gi = 0; gi < s->graph_cap; gi++) {
        const AnimGraph* g = &s->graphs[gi];
        if (!g->used) continue;
        char name[AG_GRAPH_NAME_LEN];
        clean_name(name, sizeof name, g->name);
        fprintf(f, "graph %d %d %d %d %.9g %.9g %.9g %s\n", g->node_count, g->link_count, g->param_count, g->active, g->view_x,
                g->view_y, g->zoom, name);
        for (int p = 0; p < g->param_count; p++) {
            const AgParam* par = &g->params[p];
            fprintf(f, "gp %d %.9g %.9g %.9g %d %d %.9g\n", par->type, par->value, par->min, par->max, par->key_up,
                    par->key_down, par->rate);
            save_name_line(f, "gpn", par->name);
        }
        for (int i = 0; i < g->node_count; i++) {
            const AgNode* nd = &g->nodes[i];
            fprintf(f, "gn %s %.9g %.9g %d %d %d %d %d", ag_node_def(nd->type)->idname, nd->x, nd->y, ACT(nd->action),
                    nd->ival[0], nd->ival[1], nd->ival[2], nd->ival[3]);
            for (int k = 0; k < 8; k++) fprintf(f, " %.9g", nd->fval[k]);
            fprintf(f, " %d %d\n", nd->nin, nd->sample_count);
            fprintf(f, "gi");
            for (int k = 0; k < AG_MAX_IN; k++) fprintf(f, " %.9g", nd->in[k]);
            fputc('\n', f);
            for (int k = 0; k < nd->sample_count; k++)
                fprintf(f, "gs %d %.9g %.9g\n", ACT(nd->sample_action[k]), nd->sample_pos[k][0], nd->sample_pos[k][1]);
            save_name_line(f, "gl", nd->label);
            save_name_line(f, "g1", nd->bone);
            save_name_line(f, "g2", nd->bone2);
            save_name_line(f, "g3", nd->bone3);
        }
        for (int i = 0; i < g->link_count; i++)
            fprintf(f, "gk %d %d %d\n", g->links[i].from, g->links[i].to, g->links[i].to_sock);
        for (int m = 0; m < AG_MAX_SM; m++) {
            const AgStateMachine* sm = &g->sms[m];
            if (!sm->used) continue;
            fprintf(f, "gsm %d %d %d %d %.9g %.9g %.9g\n", m, sm->state_count, sm->entry, sm->trans_count, sm->view_x,
                    sm->view_y, sm->zoom);
            save_name_line(f, "gsmn", sm->name);
            for (int st = 0; st < sm->state_count; st++) {
                fprintf(f, "gst %.9g %.9g %.9g\n", sm->states[st].x, sm->states[st].y, sm->states[st].speed);
                save_name_line(f, "gstn", sm->states[st].name);
            }
            for (int t = 0; t < sm->trans_count; t++) {
                const AgTransition* tr = &sm->trans[t];
                fprintf(f, "gtr %d %d %.9g %d %d %.9g %d %d", tr->from, tr->to, tr->duration, tr->blend, tr->use_exit_time ? 1 : 0,
                        tr->exit_time, tr->interruptible ? 1 : 0, tr->cond_count);
                for (int c = 0; c < tr->cond_count; c++)
                    fprintf(f, " %d %d %.9g", tr->conds[c].param, tr->conds[c].op, tr->conds[c].value);
                fputc('\n', f);
            }
        }
        fprintf(f, "gend\n");
    }
#undef ACT
}

static void save_con(FILE* f, const BoneConstraint* k) {
    fprintf(f, "con %d %d %.9g %.9g %.9g %d %d %d %d %d %d %d %d %d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %d %.9g\n", k->type,
            k->enabled ? 1 : 0, k->influence, k->head_tail, k->pole_angle, k->chain, k->iterations, k->use_tail ? 1 : 0,
            k->stretch ? 1 : 0, k->axis[0], k->axis[1], k->axis[2], k->invert[0], k->invert[1], k->invert[2],
            k->offset ? 1 : 0, k->min[0], k->min[1], k->min[2], k->max[0], k->max[1], k->max[2], k->track, k->volume);
    save_name_line(f, "ct", k->target);
    save_name_line(f, "cp", k->pole);
    save_name_line(f, "cn", k->name);
    if (k->type == CON_IK) // v26: the solver and the Standard IK's goals
        fprintf(f, "cik %d %d %d %.9g %.9g\n", k->ik_solver, k->ik_use_location ? 1 : 0, k->ik_use_rotation ? 1 : 0, k->ik_weight,
                k->ik_orient_weight);
}

static void save_bone_rig(FILE* f, const Bone* b) {
    fprintf(f, "rig %d %d %d %d %d %d %d %d %d %d %d %.9g %d %u %d\n", b->lock_loc[0], b->lock_loc[1], b->lock_loc[2],
            b->lock_rot[0], b->lock_rot[1], b->lock_rot[2], b->lock_scale[0], b->lock_scale[1], b->lock_scale[2], b->color,
            b->shape, b->shape_scale, b->shape_wire ? 1 : 0, b->collections, b->con_count);
    for (int c = 0; c < b->con_count; c++) save_con(f, &b->cons[c]);
}


// --- Rig primitives (v14): constraint spaces and the newer types' data, custom properties, drivers, object constraints

static void save_long_line(FILE* f, const char* tag, const char* text) {
    char clean[TL_DRIVER_EXPR_LEN + 8];
    clean_name(clean, sizeof clean, text);
    fprintf(f, "%s %s\n", tag, clean);
}

static void save_con_ext(FILE* f, const BoneConstraint* k) {
    fprintf(f, "cx %d %d\n", k->owner_space, k->target_space);
    save_name_line(f, "cxt", k->target_obj);
    switch (k->type) {
    case CON_CHILD_OF:
        fprintf(f, "cxc %u %d", k->childof.channels, k->childof.set_inverse ? 1 : 0);
        for (int i = 0; i < 16; i++) fprintf(f, " %.9g", k->childof.inverse.m[i]);
        fputc('\n', f);
        break;
    case CON_TRANSFORMATION:
    case CON_TRACK_TO:
    case CON_LOCKED_TRACK:
        fprintf(f, "cxx %d %d %d %d %d %d %d %d %d", k->xform.from, k->xform.to, k->xform.map[0], k->xform.map[1],
                k->xform.map[2], k->xform.extrapolate ? 1 : 0, k->xform.mix, k->xform.up, k->xform.target_z ? 1 : 0);
        for (int i = 0; i < 3; i++)
            fprintf(f, " %.9g %.9g %.9g %.9g", k->xform.from_min[i], k->xform.from_max[i], k->xform.to_min[i], k->xform.to_max[i]);
        fputc('\n', f);
        break;
    case CON_LIMIT_DISTANCE: fprintf(f, "cxl %.9g %d\n", k->dist.distance, k->dist.mode); break;
    case CON_MAINTAIN_VOLUME: fprintf(f, "cxv %d %d\n", k->vol.free_axis, k->vol.mode); break;
    case CON_ACTION:
        fprintf(f, "cxa %d %d %.9g %.9g %.9g %.9g\n", k->act.channel, k->act.mix, k->act.min, k->act.max, k->act.frame_start,
                k->act.frame_end);
        save_name_line(f, "cxan", k->act.action);
        break;
    case CON_CAMERA_SOLVER: // the active clip, or the clip by name
        fprintf(f, "cxsv %d\n", k->solver.active_clip ? 1 : 0);
        save_name_line(f, "cxsvc", k->solver.clip);
        break;
    case CON_ARMATURE:
    case CON_SPLINE_IK: {
        fprintf(f, "cxs %d %d %d %d", k->list.y_scale, k->list.xz_scale, k->list.even ? 1 : 0, k->list.use_ctrl_rot ? 1 : 0);
        for (int i = 0; i < TL_CON_LIST_MAX; i++) fprintf(f, " %.9g", k->list.weight[i]);
        fputc('\n', f);
        char names[TL_CON_LIST_LEN];
        snprintf(names, sizeof names, "%s", k->list.names);
        for (char* p = names; *p; p++)
            if (*p == '\n') *p = '|';
        save_long_line(f, "cxsn", names);
        break;
    }
    default: break;
    }
    // v87: Blender's own options (armature.h), only when not the defaults
    if (k->euler_order || k->mix || (k->power > 0.0f && k->power != 1.0f) || k->uniform || k->scale_add || k->wrap_limit ||
        k->remove_shear || k->rest_length || k->stretch_keep || k->volume_mode || k->bulge_min_on || k->bulge_max_on)
        fprintf(f, "cxb %d %d %.9g %d %d %d %d %.9g %d %d %d %d %.9g %.9g %.9g\n", k->euler_order, k->mix, k->power, k->uniform,
                k->scale_add, k->wrap_limit, k->remove_shear, k->rest_length, k->stretch_keep, k->volume_mode, k->bulge_min_on,
                k->bulge_max_on, k->bulge_min, k->bulge_max, k->bulge_smooth);
    if (k->ui_flag) fprintf(f, "cxu %d %d\n", k->ui_flag, k->ui_expand); // a .blend's panel state (12/11/2026)
    bool limit = k->type == CON_LIMIT_LOCATION || k->type == CON_LIMIT_ROTATION || k->type == CON_LIMIT_SCALE;
    if (limit && !k->limit_transform) fprintf(f, "cxlim 0\n"); // v102: Affect Transform off
    if (k->space_obj[0]) { // the Custom space's object and bone
        save_name_line(f, "cxs", k->space_obj);
        save_name_line(f, "cxsb", k->space_bone);
    }
}

// v19: the image list (imagelib.h): "images N", then per image "img <color space>", "imgname <name>", "imgpath <path
// or generated key>". Images that only the nodes name are added again on load (imagelib_sync), as in older files.
static void save_images(FILE* f, const Scene* s) {
    if (!s->image_count) return;
    fprintf(f, "images %d\n", s->image_count);
    for (int i = 0; i < s->image_count; i++) {
        const SceneImage* im = &s->images[i];
        char stored[TL_IMAGE_PATH_LEN + 8];
        io_path_store(im->path, stored, sizeof stored); // v99: "//" inside the .tlend's folder
        fprintf(f, "img %d\nimgname %s\nimgpath %s\n", im->colorspace, im->name, stored);
        if (im->tile_count > 0) { // v28
            fprintf(f, "imgtiles %d %d\n", im->tile_count, im->active_tile);
            for (int k = 0; k < im->tile_count; k++) {
                const SceneImageTile* t = &im->tiles[k];
                char label[IMAGE_TILE_LABEL_LEN];
                clean_name(label, sizeof label, t->label);
                fprintf(f, "tile %d %d %d %d %d %.9g %.9g %.9g %.9g %d %s\n", t->number, t->generated ? 1 : 0, t->gen.type,
                        t->gen.width, t->gen.height, t->gen.color[0], t->gen.color[1], t->gen.color[2], t->gen.color[3],
                        t->gen.id, label);
            }
        }
        int src = imagelib_source(im);
        if (src == IMAGE_SOURCE_SEQUENCE || src == IMAGE_SOURCE_MOVIE) // v71
            fprintf(f, "imgsrc %d %d %d %d %d %d\n", src, im->user.frames, im->user.start, im->user.offset,
                    im->user.cyclic ? 1 : 0, im->user.auto_refresh ? 1 : 0);
    }
}

static bool read_optional_line(FILE* f, char** line, size_t* cap, const char* tag);

// v71: an object's reference images (refimage.h): "pempty <display> <show backgrounds>" when not the default, then per
// slot in use "pref <slot> <depth> <side> <frame method> <flags> <alpha> <offset x y> <rotation> <scale> <frames>
// <start> <offset> <cyclic> <auto refresh>" and "prefpath <path>".
static void save_refs(FILE* f, const Object* o) {
    if (o->empty_display || o->show_ref_images) fprintf(f, "pempty %d %d\n", o->empty_display, o->show_ref_images ? 1 : 0);
    if (o->show_splats) fprintf(f, "psplat 1 %.9g\n", o->splat_scale > 0.0f ? o->splat_scale : 1.0f); // v90: Gaussian splats
    for (int k = 0; k < TL_REF_IMAGES; k++) {
        const RefImage* r = &o->ref[k];
        bool used = o->type == OBJ_CAMERA ? (r->flags & REF_USED) != 0 : k == 0 && object_is_image_empty(o);
        if (!used) continue;
        fprintf(f, "pref %d %d %d %d %d %.9g %.9g %.9g %.9g %.9g %d %d %d %d %d\n", k, r->depth, r->side, r->frame_method,
                r->flags, r->alpha, r->offset[0], r->offset[1], r->rotation, r->scale, r->user.frames, r->user.start,
                r->user.offset, r->user.cyclic ? 1 : 0, r->user.auto_refresh ? 1 : 0);
        char clean[TL_IMAGE_PATH_LEN], stored[TL_IMAGE_PATH_LEN + 8];
        clean_name(clean, sizeof clean, r->path);
        io_path_store(clean, stored, sizeof stored);
        fprintf(f, "prefpath %s\n", stored);
    }
}

static void load_refs(FILE* f, char** line, size_t* cap, Object* o) {
    if (read_optional_line(f, line, cap, "pempty")) {
        int d = 0, show = 0;
        sscanf(*line, "pempty %d %d", &d, &show);
        o->empty_display = (uint8_t)(d == EMPTY_DISPLAY_IMAGE ? EMPTY_DISPLAY_IMAGE : EMPTY_DISPLAY_AXES);
        o->show_ref_images = show != 0;
    }
    if (read_optional_line(f, line, cap, "psplat")) { // v90: Gaussian splats
        int on = 0;
        float sc = 1.0f;
        sscanf(*line, "psplat %d %f", &on, &sc);
        o->show_splats = on != 0;
        o->splat_scale = sc > 0.0f ? sc : 1.0f;
    }
    while (read_optional_line(f, line, cap, "pref")) {
        int k = -1, depth = 0, side = 0, fm = 0, flags = 0, frames = 100, start = 1, offset = 0, cyc = 0, ar = 1;
        float alpha = 1.0f, ox = 0, oy = 0, rot = 0, scale = 1;
        int n = sscanf(*line, "pref %d %d %d %d %d %f %f %f %f %f %d %d %d %d %d", &k, &depth, &side, &fm, &flags, &alpha,
                       &ox, &oy, &rot, &scale, &frames, &start, &offset, &cyc, &ar);
        char path[TL_IMAGE_PATH_LEN] = "";
        if (read_optional_line(f, line, cap, "prefpath")) io_path_load((*line)[8] ? *line + 9 : "", path, sizeof path);
        if (n < 10 || k < 0 || k >= TL_REF_IMAGES) continue;
        RefImage* r = &o->ref[k];
        memset(r, 0, sizeof *r);
        snprintf(r->path, sizeof r->path, "%s", path);
        r->depth = (uint8_t)(depth >= 0 && depth <= 2 ? depth : 0);
        r->side = (uint8_t)(side >= 0 && side <= 2 ? side : 0);
        r->frame_method = (uint8_t)(fm >= 0 && fm <= 2 ? fm : 0);
        r->flags = (uint16_t)flags;
        r->alpha = alpha;
        r->offset[0] = ox;
        r->offset[1] = oy;
        r->rotation = rot;
        r->scale = scale;
        r->user.frames = frames;
        r->user.start = start;
        r->user.offset = offset;
        r->user.cyclic = cyc != 0;
        r->user.auto_refresh = ar != 0;
    }
}

// I19: a mesh's skin layers and locked groups, in the optional blocks of the end of the file (nothing is written for a mesh
// without them, so the file of a scene that does not use them stays as it was): "skin <layers> <active> <locked>",
// "skl <group> ..." (the locked groups) when there are any, then per layer "sl <enabled> <opacity> <has mask>
// <groups with weights> <name>", "sm <n> <vertex weight>..." (the mask's non-zero values) when it has one and per
// group "sw <group> <n> <vertex weight>...".
static void save_skin(FILE* f, const Mesh* m, int file_id) {
    const SkinLayers* sl = m->skl;
    if (!sl) return;
    int nl = 0;
    for (int g = 0; g < m->vgroup_count; g++) nl += skin_group_locked(m, g) ? 1 : 0;
    if (!sl->count && !nl) return;
    bool ok = sl->group_count == m->vgroup_count && (!sl->count || sl->vert_count == m->vert_count);
    int layers = ok ? sl->count : 0;
    if (!layers && !nl) return;
    fprintf(f, "meshskin %d\nskin %d %d %d\n", file_id, layers, sl->active, nl);
    if (nl) {
        fprintf(f, "skl");
        for (int g = 0; g < m->vgroup_count; g++)
            if (skin_group_locked(m, g)) fprintf(f, " %d", g);
        fputc('\n', f);
    }
    for (int i = 0; i < layers; i++) {
        const SkinLayer* l = &sl->layers[i];
        char name[TL_VGROUP_NAME_LEN];
        clean_name(name, sizeof name, l->name);
        int ng = 0;
        for (int g = 0; g < sl->group_count; g++) ng += l->w[g] ? 1 : 0;
        fprintf(f, "sl %d %.9g %d %d %s\n", l->enabled ? 1 : 0, l->opacity, l->mask ? 1 : 0, ng, name);
        if (l->mask) {
            uint32_t nz = 0;
            for (uint32_t v = 0; v < sl->vert_count; v++) nz += l->mask[v] > 0.0f ? 1 : 0;
            fprintf(f, "sm %u", nz);
            for (uint32_t v = 0; v < sl->vert_count; v++)
                if (l->mask[v] > 0.0f) fprintf(f, " %u %.9g", v, l->mask[v]);
            fputc('\n', f);
        }
        for (int g = 0; g < sl->group_count; g++) {
            if (!l->w[g]) continue;
            uint32_t nz = 0;
            for (uint32_t v = 0; v < sl->vert_count; v++) nz += l->w[g][v] > 0.0f ? 1 : 0;
            fprintf(f, "sw %d %u", g, nz);
            for (uint32_t v = 0; v < sl->vert_count; v++)
                if (l->w[g][v] > 0.0f) fprintf(f, " %u %.9g", v, l->w[g][v]);
            fputc('\n', f);
        }
    }
}

// "<n> <vertex weight>..." after `skip` characters of the line into out (vert_count floats, zeroed first)
static bool load_skin_pairs(const char* p, uint32_t nv, float* out) {
    char* end = NULL;
    unsigned long n = strtoul(p, &end, 10);
    if (end == p) return false;
    p = end;
    for (unsigned long k = 0; k < n; k++) {
        unsigned long v = strtoul(p, &end, 10);
        if (end == p || v >= nv) return false;
        p = end;
        float w = strtof(p, &end);
        if (end == p) return false;
        p = end;
        out[v] = w < 0.0f ? 0.0f : w > 1.0f ? 1.0f : w;
    }
    return true;
}

static bool load_skin(FILE* f, char** line, size_t* cap, Mesh* m) {
    int layers = 0, active = 0, nl = 0;
    if (sscanf(*line, "skin %d %d %d", &layers, &active, &nl) != 3 || layers < 0 || layers > 4096 || nl < 0) return false;
    if (nl) {
        if (!read_line(f, line, cap) || strncmp(*line, "skl", 3) != 0) return false;
        char* p = *line + 3;
        for (int k = 0; k < nl; k++) {
            char* end = NULL;
            long g = strtol(p, &end, 10);
            if (end == p || g < 0 || g >= m->vgroup_count) return false;
            p = end;
            skin_group_set_locked(m, (int)g, true);
        }
    }
    if (!layers) return true;
    if (!skin_layers_enable(m)) return false;
    for (int i = 0; i < layers; i++) {
        int en = 1, has_mask = 0, ng = 0, used = 0;
        float op = 1.0f;
        if (!read_line(f, line, cap) || sscanf(*line, "sl %d %f %d %d %n", &en, &op, &has_mask, &ng, &used) < 4 || used == 0 || ng < 0 ||
            ng > m->vgroup_count)
            return false;
        int li = 0;
        if (i > 0) {
            skin_layer_set_active(m, i - 1);
            li = skin_layer_add(m, *line + used);
            if (li != i) return false;
        } else {
            skin_layer_rename(m, 0, *line + used);
            for (int g = 0; g < m->vgroup_count; g++) { // the base layer starts from the groups: the file says what it holds
                free(m->skl->layers[0].w[g]);
                m->skl->layers[0].w[g] = NULL;
            }
        }
        SkinLayer* l = &m->skl->layers[li];
        l->enabled = en != 0;
        l->opacity = op < 0.0f ? 0.0f : op > 1.0f ? 1.0f : op;
        if (has_mask) {
            if (!read_line(f, line, cap) || strncmp(*line, "sm ", 3) != 0) return false;
            l->mask = calloc(m->vert_count ? m->vert_count : 1, sizeof(float));
            if (!l->mask || !load_skin_pairs(*line + 3, m->vert_count, l->mask)) return false;
        }
        for (int k = 0; k < ng; k++) {
            int g = -1, skip = 0;
            if (!read_line(f, line, cap) || sscanf(*line, "sw %d %n", &g, &skip) < 1 || skip == 0 || g < 0 || g >= m->vgroup_count || l->w[g])
                return false;
            l->w[g] = calloc(m->vert_count ? m->vert_count : 1, sizeof(float));
            if (!l->w[g] || !load_skin_pairs(*line + skip, m->vert_count, l->w[g])) return false;
        }
    }
    m->skl->active = active >= 0 && active < layers ? active : layers - 1;
    return true;
}

// I28: the reader of a 3D text's lines over this file's reader (text3d_read)
typedef struct TextLineCtx {
    FILE* f;
    char** line;
    size_t* cap;
} TextLineCtx;
static bool text_next_line(void* user, char* out, size_t cap) {
    TextLineCtx* c = user;
    if (!read_line(c->f, c->line, c->cap)) return false;
    snprintf(out, cap, "%s", *c->line);
    return true;
}

// mesh_attrs_read's line reader over this file's reader
typedef struct AttrLineCtx {
    FILE* f;
    char** line;
    size_t* cap;
} AttrLineCtx;
static bool attr_read_line(void* user, char** out) {
    AttrLineCtx* c = user;
    if (!read_line(c->f, c->line, c->cap)) return false;
    *out = *c->line;
    return true;
}

// v36: particles (particles.h): "particles <settings> <systems>", then per settings "pset <name>", "psp <settings by
// Blender's names>" and "pexpr <expression>" (the rest of the line), per system "psys <uid> <object> <settings>
// <seed> <viewport> <render> <gpu>", "psname <name>", "pcache <start> <end> <baked> <disk> <budget MB>" and "pcpath
// <folder>". The expression writes its line breaks as "\n". The simulation is not saved (a disk bake stays in its
// folder).
static void save_particles(FILE* f, const Scene* s) {
    const ParticleData* d = &s->particles;
    if (!d->count) return;
    int* sid = malloc(sizeof *sid * (size_t)(d->settings_cap > 0 ? d->settings_cap : 1));
    if (!sid) return;
    int ns = 0;
    for (int i = 0; i < d->settings_cap; i++) sid[i] = d->settings[i].used ? ns++ : -1;
    fprintf(f, "particles %d %d\n", ns, d->count);
    char* params = malloc(16384);
    for (int i = 0; params && i < d->settings_cap; i++) {
        const ParticleSettings* ps = &d->settings[i];
        if (!ps->used) continue;
        char name[TL_PSYS_NAME_LEN];
        clean_name(name, sizeof name, ps->name);
        particle_settings_params(ps, params, 16384);
        // the expression stays on one line: a line break is written as the two characters "\n" (the expression
        // language has no backslash)
        char expr[TL_PART_EXPR_LEN * 2];
        int e = 0;
        for (const char* c = ps->expression; *c && e < (int)sizeof expr - 2; c++) {
            if (*c == '\r') continue;
            if (*c == '\n') {
                expr[e++] = '\\';
                expr[e++] = 'n';
            } else
                expr[e++] = *c;
        }
        expr[e] = 0;
        fprintf(f, "pset %s\npsp %s\npexpr %s\n", name, params, expr);
    }
    for (int i = 0; i < d->count; i++) {
        const ParticleSystem* sys = &d->systems[i];
        char name[TL_PSYS_NAME_LEN], path[TL_PART_PATH_LEN];
        clean_name(name, sizeof name, sys->name);
        clean_name(path, sizeof path, sys->cache.path);
        fprintf(f, "psys %u %d %d %d %d %d %d\npsname %s\n", sys->uid, sys->object,
                sys->settings >= 0 && sys->settings < d->settings_cap ? sid[sys->settings] : -1, sys->seed,
                sys->show_viewport ? 1 : 0, sys->show_render ? 1 : 0, sys->use_gpu ? 1 : 0, name);
        fprintf(f, "pcache %d %d %d %d %d\npcpath %s\n", sys->cache.frame_start, sys->cache.frame_end, sys->cache.baked ? 1 : 0,
                sys->cache.use_disk_cache ? 1 : 0, sys->cache.budget_mb, path);
        if (sys->collide_with_count > 0) { // v40: the systems it collides with (by uid)
            fprintf(f, "pcolsys %d", sys->collide_with_count);
            for (int k = 0; k < sys->collide_with_count && k < TL_PART_MAX_COLLIDE; k++) fprintf(f, " %u", sys->collide_with[k]);
            fputc('\n', f);
        }
    }
    free(params);
    free(sid);
}

static bool load_particles(FILE* f, char** line, size_t* cap, Scene* s) {
    int ns = 0, nsys = 0;
    if (sscanf(*line, "particles %d %d", &ns, &nsys) != 2 || ns < 0 || nsys < 0 || ns > 100000 || nsys > 100000) return false;
    int* slot = malloc(sizeof *slot * (size_t)(ns ? ns : 1));
    if (!slot) return false;
    for (int i = 0; i < ns; i++) {
        if (!read_line(f, line, cap) || strncmp(*line, "pset", 4) != 0) goto fail;
        int k = particles_add_settings(s, (*line)[4] ? *line + 5 : "ParticleSettings");
        if (k < 0) goto fail;
        snprintf(s->particles.settings[k].name, TL_PSYS_NAME_LEN, "%s", (*line)[4] ? *line + 5 : "ParticleSettings");
        slot[i] = k;
        if (!read_line(f, line, cap) || strncmp(*line, "psp", 3) != 0) goto fail;
        particle_settings_set_params(&s->particles.settings[k], (*line)[3] ? *line + 4 : "");
        if (!read_line(f, line, cap) || strncmp(*line, "pexpr", 5) != 0) goto fail;
        char* ex = s->particles.settings[k].expression;
        int e = 0;
        for (const char* c = (*line)[5] ? *line + 6 : ""; *c && e < TL_PART_EXPR_LEN - 1; c++) {
            if (c[0] == '\\' && c[1] == 'n') {
                ex[e++] = '\n';
                c++;
            } else
                ex[e++] = *c;
        }
        ex[e] = 0;
    }
    for (int i = 0; i < nsys; i++) {
        unsigned uid = 0;
        int ob = -1, set = -1, seed = 0, vp = 1, rn = 1, gpu = 1;
        if (!read_line(f, line, cap) || sscanf(*line, "psys %u %d %d %d %d %d %d", &uid, &ob, &set, &seed, &vp, &rn, &gpu) != 7)
            goto fail;
        ParticleSystem sys;
        memset(&sys, 0, sizeof sys);
        sys.uid = uid;
        sys.object = ob;
        sys.settings = set >= 0 && set < ns ? slot[set] : -1;
        sys.seed = seed;
        sys.show_viewport = vp != 0;
        sys.show_render = rn != 0;
        sys.use_gpu = gpu != 0;
        if (!read_line(f, line, cap) || strncmp(*line, "psname", 6) != 0) goto fail;
        snprintf(sys.name, sizeof sys.name, "%s", (*line)[6] ? *line + 7 : "ParticleSystem");
        int baked = 0, disk = 0;
        if (!read_line(f, line, cap) || sscanf(*line, "pcache %d %d %d %d %d", &sys.cache.frame_start, &sys.cache.frame_end, &baked,
                                               &disk, &sys.cache.budget_mb) != 5)
            goto fail;
        sys.cache.baked = baked != 0 && disk != 0; // a memory bake is not in the file: simulated again
        sys.cache.use_disk_cache = disk != 0;
        if (!read_line(f, line, cap) || strncmp(*line, "pcpath", 6) != 0) goto fail;
        snprintf(sys.cache.path, sizeof sys.cache.path, "%s", (*line)[6] ? *line + 7 : "");
        if (read_optional_line(f, line, cap, "pcolsys")) {
            const char* q = *line + 7;
            char* e;
            long nc = strtol(q, &e, 10);
            q = e;
            for (long k = 0; k < nc && sys.collide_with_count < TL_PART_MAX_COLLIDE; k++) {
                unsigned long u = strtoul(q, &e, 10);
                if (e == q) break;
                q = e;
                sys.collide_with[sys.collide_with_count++] = (uint32_t)u;
            }
        }
        if (sys.settings < 0 || ob < 0 || ob >= s->object_count || s->objects[ob].type != OBJ_MESH) continue;
        ParticleData* d = &s->particles;
        if (d->count == d->cap) {
            int c = d->cap ? d->cap * 2 : 4;
            ParticleSystem* n = realloc(d->systems, sizeof *n * (size_t)c);
            if (!n) goto fail;
            d->systems = n;
            d->cap = c;
        }
        d->systems[d->count++] = sys;
        if (sys.uid > d->next_uid) d->next_uid = sys.uid;
    }
    free(slot);
    particles_count_users(s);
    for (int i = 0; i < s->particles.settings_cap; i++) // settings no system uses (a datablock without users) go
        if (s->particles.settings[i].used && s->particles.settings[i].users == 0) s->particles.settings[i].used = false;
    return true;
fail:
    free(slot);
    return false;
}

// v28: the tiles of a UDIM image ("imgtiles N active", then N "tile" lines), after its "imgpath".
static bool load_image_tiles(FILE* f, char** line, size_t* cap, SceneImage* im) {
    int n = 0, active = 0;
    if (sscanf(*line, "imgtiles %d %d", &n, &active) != 2 || n < 0 || n > IMAGE_UDIM_MAX - IMAGE_UDIM_FIRST + 1)
        return false;
    SceneImageTile* tiles = n ? calloc((size_t)n, sizeof *tiles) : NULL;
    if (n && !tiles) return false;
    for (int k = 0; k < n; k++) {
        SceneImageTile* t = &tiles[k];
        int gen = 0, used = 0;
        if (!read_line(f, line, cap) ||
            sscanf(*line, "tile %d %d %d %d %d %f %f %f %f %d %n", &t->number, &gen, &t->gen.type, &t->gen.width,
                   &t->gen.height, &t->gen.color[0], &t->gen.color[1], &t->gen.color[2], &t->gen.color[3], &t->gen.id,
                   &used) < 10) {
            free(tiles);
            return false;
        }
        t->generated = gen != 0;
        if (used > 0) snprintf(t->label, sizeof t->label, "%s", *line + used);
        if (t->gen.type < 0 || t->gen.type >= IMAGE_GEN_COUNT) t->gen.type = IMAGE_GEN_BLANK;
        if (t->gen.width < 1 || t->gen.width > IMAGE_GEN_MAX_SIZE) t->gen.width = 1024;
        if (t->gen.height < 1 || t->gen.height > IMAGE_GEN_MAX_SIZE) t->gen.height = 1024;
        if (k > 0 && t->number <= tiles[k - 1].number) { // the list is sorted and unique
            free(tiles);
            return false;
        }
    }
    if (!im) { // a repeated image: its first copy keeps its tiles
        free(tiles);
        return true;
    }
    free(im->tiles);
    im->tiles = tiles;
    im->tile_count = n;
    im->active_tile = active >= 0 && active < n ? active : 0;
    return true;
}

static bool load_images(FILE* f, char** line, size_t* cap, Scene* s, int count, int version) {
    if (count < 0 || count > 1000000) return false;
    for (int i = 0; i < count; i++) {
        int cs = 0;
        char name[TL_NAME_LEN], path[TL_IMAGE_PATH_LEN];
        if (!read_line(f, line, cap) || sscanf(*line, "img %d", &cs) != 1) return false;
        if (!read_name_line(f, line, cap, "imgname", name, sizeof name)) return false;
        if (!read_name_line(f, line, cap, "imgpath", path, sizeof path)) return false;
        {
            char stored[TL_IMAGE_PATH_LEN];
            snprintf(stored, sizeof stored, "%s", path);
            io_path_load(stored, path, sizeof path);
        }
        int before = s->image_count;
        int k = imagelib_add(s, path, name, cs); // a repeated path keeps the first image
        if (k < 0 && path[0]) return false;
        if (version >= 28 && read_optional_line(f, line, cap, "imgtiles") &&
            !load_image_tiles(f, line, cap, k >= before ? &s->images[k] : NULL))
            return false;
        if (read_optional_line(f, line, cap, "imgsrc") && k >= before) { // v71: a movie or image sequence
            int src = 0, frames = 0, start = 1, offset = 0, cyc = 0, ar = 1;
            if (sscanf(*line, "imgsrc %d %d %d %d %d %d", &src, &frames, &start, &offset, &cyc, &ar) >= 1 &&
                (src == IMAGE_SOURCE_SEQUENCE || src == IMAGE_SOURCE_MOVIE)) {
                SceneImage* im = &s->images[k];
                im->source = src;
                im->user.frames = frames;
                im->user.start = start;
                im->user.offset = offset;
                im->user.cyclic = cyc != 0;
                im->user.auto_refresh = ar != 0;
            }
        }
    }
    return true;
}

static void save_rig(FILE* f, const Scene* s, const int* arm_id) {
    const RigData* r = &s->rig;
    int nb = 0;
    for (int i = 0; i < s->armature_cap; i++)
        if (s->armatures[i].used)
            for (int b = 0; b < s->armatures[i].bone_count; b++) nb += s->armatures[i].bones[b].con_count;
    fprintf(f, "rig %d %d %d %d\n", r->prop_count, r->driver_count, r->ocon_count, nb);
    for (int i = 0; i < r->prop_count; i++) {
        const CustomProp* p = &r->props[i];
        fprintf(f, "pr %d %d %.9g %.9g %.9g %.9g %.9g %.9g\n", p->object, p->type, p->value, p->def, p->min, p->max,
                p->soft_min, p->soft_max);
        save_name_line(f, "prb", p->bone);
        save_name_line(f, "prn", p->name);
        save_name_line(f, "prd", p->desc);
        uint32_t dl = 0;
        const uint8_t* data = rig_prop_data(s, p, &dl);
        if (!prop_type_is_number(p->type) || p->group[0] || p->pflags || p->sub_ui || p->idflag || dl) {
            // the .blend's kinds (texts, arrays, groups, lists, references), optional lines (no version change)
            fprintf(f, "prx %d %d %d %d %d %.17g %u\n", p->sub, p->pflags | p->sub_ui << 8, p->idflag, p->idcode,
                    p->list_len, p->exact, dl);
            save_name_line(f, "prg", p->group);
            if (dl) {
                fputs("prh ", f);
                for (uint32_t k = 0; k < dl; k++) fprintf(f, "%02x", data[k]);
                fputc('\n', f);
            }
        }
        if (p->step != 0.0f || p->precision) fprintf(f, "prs %.9g %d\n", p->step, p->precision); // a .blend's UI step
    }
    for (int i = 0; i < r->driver_count; i++) {
        const Driver* d = &r->drivers[i];
        fprintf(f, "dr %d %d %d %d %d %d %d %d %d\n", d->object, d->channel, d->type, d->enabled ? 1 : 0, d->use_curve ? 1 : 0,
                d->var_count, d->curve.count, d->curve.pre, d->curve.post);
        save_name_line(f, "drb", d->bone);
        save_name_line(f, "drp", d->prop);
        save_long_line(f, "dre", d->expr);
        save_keys(f, &d->curve);
        for (int v = 0; v < d->var_count; v++) {
            const DriverVar* var = &d->vars[v];
            fprintf(f, "dv %d %d", var->type, var->rot_mode);
            for (int t = 0; t < 2; t++)
                fprintf(f, " %d %d %d %d", var->t[t].object, var->t[t].channel, var->t[t].transform, var->t[t].space);
            fputc('\n', f);
            save_name_line(f, "dvn", var->name);
            for (int t = 0; t < 2; t++) {
                save_name_line(f, "dvb", var->t[t].bone);
                save_name_line(f, "dvp", var->t[t].prop);
            }
        }
        if (d->gen_order) { // v87: the curve's Generator
            fprintf(f, "drg %d %d %d", d->gen_order, d->gen_factorised ? 1 : 0, d->gen_additive ? 1 : 0);
            for (int k = 0; k < 2 * TL_DRIVER_GEN_MAX; k++) fprintf(f, " %.9g", d->gen_coef[k]);
            fputc('\n', f);
        }
        bool vflags = false;
        for (int v = 0; v < d->var_count; v++) vflags |= d->vars[v].flags != 0;
        if (d->use_self || d->invalid || d->fmod_count || vflags || d->round) { // v95: Use Self (+2: invalid), the variables' flags, the curve's F-modifiers
            // +4 / +8: the value cut as an int (its range at the end of the line) / as a boolean (Driver.round); older
            // readers ignore both
            int bits = (d->use_self ? 1 : 0) | (d->invalid ? 2 : 0) | (d->round == DROUND_INT ? 4 : d->round == DROUND_BOOL ? 8 : 0);
            fprintf(f, "drx %d %d %d", bits, d->fmod_count, d->var_count);
            for (int v = 0; v < d->var_count; v++) fprintf(f, " %d", d->vars[v].flags);
            if (d->round == DROUND_INT) fprintf(f, " %.9g %.9g", d->round_lo, d->round_hi);
            fputc('\n', f);
            for (int k = 0; k < d->fmod_count; k++) {
                const DriverFMod* m = &d->fmod[k];
                fprintf(f, "drf %d %d %d %d %d %d %d %d %.9g", m->type, m->mute, m->additive, m->use_range, m->use_influence, m->order,
                        m->mode, m->use, m->influence);
                for (int i = 0; i < 4; i++) fprintf(f, " %.9g", m->range[i]);
                for (int i = 0; i < 8; i++) fprintf(f, " %.9g", m->p[i]);
                fprintf(f, " %d", m->env_count);
                for (int i = 0; i < m->env_count; i++) fprintf(f, " %.9g %.9g %.9g", m->env[i][0], m->env[i][1], m->env[i][2]);
                fputc('\n', f);
            }
        }
    }
    for (int i = 0; i < r->ocon_count; i++) {
        fprintf(f, "oc %d\n", r->ocons[i].object);
        save_con(f, &r->ocons[i].c);
        save_con_ext(f, &r->ocons[i].c);
    }
    for (int i = 0; i < s->armature_cap; i++) {
        const Armature* a = &s->armatures[i];
        if (!a->used) continue;
        for (int b = 0; b < a->bone_count; b++)
            for (int c = 0; c < a->bones[b].con_count; c++) {
                fprintf(f, "cb %d %d %d\n", arm_id[i], b, c);
                save_con_ext(f, &a->bones[b].cons[c]);
            }
    }
    fprintf(f, "rigend\n");
}

// I22: the Pose Interpolators (pose_interp.h), after the rig block, only when there are any: "poseinterps <n>", then per
// interpolator "pi <object> <enabled> <radius> <bones> <poses>", "pin <name>", per driver bone "pib <name>" and per pose
// "pip <enabled> <q of each bone: w x y z>", "pipn <name>", "pipk <key name>" (empty: a neutral pose).
static void save_pose_interps(FILE* f, const Scene* s) {
    const RigData* r = &s->rig;
    if (!r->interp_count) return;
    fprintf(f, "poseinterps %d\n", r->interp_count);
    for (int i = 0; i < r->interp_count; i++) {
        const PoseInterp* pi = &r->interps[i];
        char name[TL_POSE_INTERP_NAME];
        clean_name(name, sizeof name, pi->name);
        fprintf(f, "pi %d %d %.9g %d %d\npin %s\n", pi->object, pi->enabled ? 1 : 0, pi->radius, pi->bone_count, pi->pose_count, name);
        for (int k = 0; k < pi->bone_count; k++) {
            char bn[TL_BONE_NAME_LEN];
            clean_name(bn, sizeof bn, pi->bones[k]);
            fprintf(f, "pib %s\n", bn);
        }
        for (int p = 0; p < pi->pose_count; p++) {
            const PoseInterpPose* ps = &pi->poses[p];
            fprintf(f, "pip %d", ps->enabled ? 1 : 0);
            for (int k = 0; k < pi->bone_count; k++) fprintf(f, " %.9g %.9g %.9g %.9g", ps->q[k][0], ps->q[k][1], ps->q[k][2], ps->q[k][3]);
            char pn[TL_POSE_INTERP_NAME], kn[TL_SHAPEKEY_NAME_LEN];
            clean_name(pn, sizeof pn, ps->name);
            clean_name(kn, sizeof kn, ps->key);
            fprintf(f, "\npipn %s\npipk %s\n", pn, kn);
        }
    }
}

static bool load_pose_interps(FILE* f, char** line, size_t* cap, Scene* s) {
    int n = 0;
    if (sscanf(*line, "poseinterps %d", &n) != 1 || n < 0 || n > 100000) return false;
    for (int i = 0; i < n; i++) {
        int object = -1, en = 1, nb = 0, np = 0;
        float radius = 0.8f;
        if (!read_line(f, line, cap) || sscanf(*line, "pi %d %d %f %d %d", &object, &en, &radius, &nb, &np) != 5 || nb < 0 ||
            nb > TL_POSE_INTERP_DRIVERS || np < 0 || np > TL_POSE_INTERP_POSES)
            return false;
        if (!read_line(f, line, cap) || strncmp(*line, "pin", 3) != 0) return false;
        int idx = pose_interp_add(s, object, (*line)[3] == ' ' ? *line + 4 : "");
        if (idx < 0) return false;
        PoseInterp* pi = &s->rig.interps[idx];
        pi->enabled = en != 0;
        pi->radius = radius > 1e-3f ? radius : 0.8f;
        for (int k = 0; k < nb; k++) {
            if (!read_line(f, line, cap) || strncmp(*line, "pib ", 4) != 0) return false;
            snprintf(pi->bones[k], sizeof pi->bones[k], "%s", *line + 4);
        }
        pi->bone_count = nb;
        if (np) {
            pi->poses = calloc((size_t)np, sizeof *pi->poses);
            if (!pi->poses) return false;
            pi->pose_cap = np;
        }
        for (int p = 0; p < np; p++) {
            PoseInterpPose* ps = &pi->poses[p];
            if (!read_line(f, line, cap) || strncmp(*line, "pip ", 4) != 0) return false;
            char* c = *line + 4;
            char* end = NULL;
            ps->enabled = strtol(c, &end, 10) != 0;
            if (end == c) return false;
            c = end;
            for (int k = 0; k < nb; k++)
                for (int j = 0; j < 4; j++) {
                    ps->q[k][j] = strtof(c, &end);
                    if (end == c) return false;
                    c = end;
                }
            if (!read_line(f, line, cap) || strncmp(*line, "pipn", 4) != 0) return false;
            snprintf(ps->name, sizeof ps->name, "%s", (*line)[4] == ' ' ? *line + 5 : "");
            if (!read_line(f, line, cap) || strncmp(*line, "pipk", 4) != 0) return false;
            snprintf(ps->key, sizeof ps->key, "%s", (*line)[4] == ' ' ? *line + 5 : "");
            pi->pose_count = p + 1;
        }
    }
    return true;
}

// P4: the cut list (shots.h), an optional block after the render layers, only when the scene has shots: "shots <count>
// <active> <use>", then per shot "shot <start> <end> <enabled>", "shotn <name>", "shotc <camera>" and "shott <take>".
static void save_shots(FILE* f, const Scene* s) {
    const ShotList* l = s->shots;
    if (!l || !l->count) return;
    fprintf(f, "shots %d %d %d\n", l->count, l->active, l->use ? 1 : 0);
    for (int i = 0; i < l->count; i++) {
        const Shot* sh = &l->shots[i];
        char name[TL_SHOT_NAME_LEN], cam[TL_NAME_LEN], take[TL_SHOT_NAME_LEN];
        clean_name(name, sizeof name, sh->name);
        clean_name(cam, sizeof cam, sh->camera);
        clean_name(take, sizeof take, sh->take);
        fprintf(f, "shot %d %d %d\nshotn %s\nshotc %s\nshott %s\n", sh->start, sh->end, sh->enabled ? 1 : 0, name, cam, take);
    }
}

static bool load_shots(FILE* f, char** line, size_t* cap, Scene* s) {
    int n = 0, active = 0, use = 1;
    if (sscanf(*line, "shots %d %d %d", &n, &active, &use) != 3 || n < 0 || n > TL_MAX_SHOTS) return false;
    ShotList* l = shots_ensure(s);
    if (!l) return false;
    l->count = 0;
    for (int i = 0; i < n; i++) {
        Shot* sh = &l->shots[i];
        memset(sh, 0, sizeof *sh);
        int en = 1;
        if (!read_line(f, line, cap) || sscanf(*line, "shot %d %d %d", &sh->start, &sh->end, &en) != 3) return false;
        sh->enabled = en != 0;
        if (!read_line(f, line, cap) || strncmp(*line, "shotn", 5) != 0) return false;
        snprintf(sh->name, sizeof sh->name, "%s", (*line)[5] == ' ' ? *line + 6 : "");
        if (!read_line(f, line, cap) || strncmp(*line, "shotc", 5) != 0) return false;
        snprintf(sh->camera, sizeof sh->camera, "%s", (*line)[5] == ' ' ? *line + 6 : "");
        if (!read_line(f, line, cap) || strncmp(*line, "shott", 5) != 0) return false;
        snprintf(sh->take, sizeof sh->take, "%s", (*line)[5] == ' ' ? *line + 6 : "");
        l->count = i + 1;
    }
    l->active = active >= 0 && active < n ? active : 0;
    l->use = use != 0;
    return true;
}

// I37: the takes (takes.h), an optional block of the end of the file, only when the scene has takes: "takes <count>
// <active>", then per take "take <enabled> <samples> <percent> <overrides>", "taken <name>", "takec <camera>" and per
// override "tov <kind> <slot> <hide>", "tovo <object>", "tovm <material>".
static void save_takes(FILE* f, const Scene* s) {
    const TakeList* l = s->takes;
    if (!l || !l->count) return;
    fprintf(f, "takes %d %d\n", l->count, l->active);
    for (int i = 0; i < l->count; i++) {
        const Take* t = &l->takes[i];
        char name[TL_TAKE_NAME_LEN], cam[TL_NAME_LEN];
        clean_name(name, sizeof name, t->name);
        clean_name(cam, sizeof cam, t->camera);
        fprintf(f, "take %d %d %d %d\ntaken %s\ntakec %s\n", t->enabled ? 1 : 0, t->samples, t->percent, t->ov_count, name, cam);
        for (int k = 0; k < t->ov_count; k++) {
            const TakeOverride* ov = &t->ov[k];
            char on[TL_NAME_LEN], mn[TL_MAT_NAME_LEN];
            clean_name(on, sizeof on, ov->object);
            clean_name(mn, sizeof mn, ov->material);
            fprintf(f, "tov %d %d %d\ntovo %s\ntovm %s\n", (int)ov->kind, (int)ov->slot, ov->hide ? 1 : 0, on, mn);
        }
    }
}

static bool load_takes(FILE* f, char** line, size_t* cap, Scene* s) {
    int n = 0, active = 0;
    if (sscanf(*line, "takes %d %d", &n, &active) != 2 || n < 0 || n > TL_MAX_TAKES) return false;
    TakeList* l = takes_ensure(s);
    if (!l) return false;
    l->count = 0;
    l->applied = -1;
    for (int i = 0; i < n; i++) {
        Take* t = &l->takes[i];
        memset(t, 0, sizeof *t);
        int en = 1, nov = 0;
        if (!read_line(f, line, cap) || sscanf(*line, "take %d %d %d %d", &en, &t->samples, &t->percent, &nov) != 4 || nov < 0 || nov > TL_TAKE_OVERRIDES) return false;
        t->enabled = en != 0;
        if (!read_line(f, line, cap) || strncmp(*line, "taken", 5) != 0) return false;
        snprintf(t->name, sizeof t->name, "%s", (*line)[5] == ' ' ? *line + 6 : "");
        if (!read_line(f, line, cap) || strncmp(*line, "takec", 5) != 0) return false;
        snprintf(t->camera, sizeof t->camera, "%s", (*line)[5] == ' ' ? *line + 6 : "");
        for (int k = 0; k < nov; k++) {
            TakeOverride* ov = &t->ov[k];
            int kind = 0, slot = 0, hide = 0;
            if (!read_line(f, line, cap) || sscanf(*line, "tov %d %d %d", &kind, &slot, &hide) != 3) return false;
            ov->kind = (uint8_t)kind, ov->slot = (int16_t)slot, ov->hide = hide != 0;
            if (!read_line(f, line, cap) || strncmp(*line, "tovo", 4) != 0) return false;
            snprintf(ov->object, sizeof ov->object, "%s", (*line)[4] == ' ' ? *line + 5 : "");
            if (!read_line(f, line, cap) || strncmp(*line, "tovm", 4) != 0) return false;
            snprintf(ov->material, sizeof ov->material, "%s", (*line)[4] == ' ' ? *line + 5 : "");
            t->ov_count = k + 1;
        }
        l->count = i + 1;
    }
    l->active = active >= 0 && active < n ? active : 0;
    return true;
}

// MI31: the objects' rotate and scale pivots (object_pivot.h), an optional block of the end of the file, only when an
// object has them: "objpivots <count>", then per object "opv <object> rp(3) rpt(3) sp(3) spt(3)".
static void save_pivots(FILE* f, const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) n += object_has_pivots(&s->objects[i]) ? 1 : 0;
    if (!n) return;
    fprintf(f, "objpivots %d\n", n);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!object_has_pivots(o)) continue;
        const vec3* v[4] = { &o->rot_pivot, &o->rot_pivot_t, &o->scale_pivot, &o->scale_pivot_t };
        fprintf(f, "opv %d", i);
        for (int k = 0; k < 4; k++) fprintf(f, " %.9g %.9g %.9g", v[k]->x, v[k]->y, v[k]->z);
        fprintf(f, "\n");
    }
}

static bool load_pivots(FILE* f, char** line, size_t* cap, Scene* s) {
    int n = 0;
    if (sscanf(*line, "objpivots %d", &n) != 1 || n < 0 || n > s->object_count) return false;
    for (int k = 0; k < n; k++) {
        int i = -1;
        float v[12];
        if (!read_line(f, line, cap) ||
            sscanf(*line, "opv %d %f %f %f %f %f %f %f %f %f %f %f %f", &i, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
                   &v[7], &v[8], &v[9], &v[10], &v[11]) != 13 ||
            i < 0 || i >= s->object_count)
            return false;
        Object* o = &s->objects[i];
        o->rot_pivot = v3(v[0], v[1], v[2]);
        o->rot_pivot_t = v3(v[3], v[4], v[5]);
        o->scale_pivot = v3(v[6], v[7], v[8]);
        o->scale_pivot_t = v3(v[9], v[10], v[11]);
    }
    return true;
}

// I26: the modifiers limited to a selection and the instanced ones, an optional block of the end of the file, only when
// one has them: "modsel <count>", then per item "msel <object> <place in the object's stack> <instance> <invert>
// <group>" (the group's name to the end of the line, "" none).
static void save_modsel(FILE* f, const Scene* s) {
    int n = 0;
    for (int k = 0; k < s->mods.count; k++) n += s->mods.items[k].sel_group[0] || s->mods.items[k].instance;
    if (!n) return;
    fprintf(f, "modsel %d\n", n);
    for (int o = 0; o < s->object_count; o++) {
        int idx[TL_MOD_MAX_PER_OBJECT];
        int mn = mods_of_object(s, o, idx, TL_MOD_MAX_PER_OBJECT);
        for (int k = 0; k < mn; k++) {
            const Modifier* md = &s->mods.items[idx[k]];
            if (!md->sel_group[0] && !md->instance) continue;
            char g[TL_MOD_NAME_LEN];
            clean_name(g, sizeof g, md->sel_group);
            fprintf(f, "msel %d %d %u %d %s\n", o, k, (unsigned)md->instance, md->sel_invert ? 1 : 0, g);
        }
    }
}

// I30: the sculpt layers of a mesh ("slayers ..." first line already read; sculpt_layers.h has the format)
static bool load_slayers(FILE* f, char** line, size_t* cap, Scene* s, const int* slot_of, int mesh_count) {
    int fm = -1, count = 0, active = -1, rec = 0;
    unsigned verts = 0;
    if (sscanf(*line, "slayers %d %d %d %d %u", &fm, &count, &active, &rec, &verts) != 5 || fm < 0 || fm >= mesh_count ||
        count < 0 || count > SCULPT_LAYERS_MAX)
        return false;
    int slot = slot_of ? slot_of[fm] : -1;
    Mesh* m = slot >= 0 ? &s->meshes[slot] : NULL;
    SculptLayers* l = sculpt_layers_new(verts);
    if (!l) return false;
    bool ok = true;
    for (int i = 0; i < count && ok; i++) {
        float w = 1.0f;
        int en = 1, used = 0;
        ok = read_line(f, line, cap) && sscanf(*line, "sl %f %d %n", &w, &en, &used) >= 2;
        if (!ok) break;
        char* nm = *line + used;
        size_t nl = strlen(nm);
        while (nl && (nm[nl - 1] == '\n' || nm[nl - 1] == '\r')) nm[--nl] = 0;
        SculptLayer* it = sculpt_layers_append(l, nm, w, en != 0);
        ok = it && read_line(f, line, cap) && strncmp(*line, "sld ", 4) == 0;
        if (!ok) break;
        char* q = *line + 4;
        unsigned long nd = strtoul(q, &q, 10);
        for (unsigned long k = 0; k < nd && ok; k++) {
            unsigned long v = strtoul(q, &q, 10);
            float x = strtof(q, &q), y = strtof(q, &q), z = strtof(q, &q);
            if (v < verts) it->d[v] = v3(x, y, z);
            else ok = false;
        }
    }
    if (!ok) {
        sculpt_layers_unref(l);
        return false;
    }
    if (m) sculpt_layers_install(m, l, active, rec != 0); // a mesh whose vertices changed: the layers are dropped
    else sculpt_layers_unref(l);
    return true;
}

static bool load_modsel(FILE* f, char** line, size_t* cap, Scene* s) {
    int n = 0;
    if (sscanf(*line, "modsel %d", &n) != 1 || n < 0) return false;
    for (int j = 0; j < n; j++) {
        int o = -1, k = -1, inv = 0, used = 0;
        unsigned inst = 0;
        if (!read_line(f, line, cap) || sscanf(*line, "msel %d %d %u %d %n", &o, &k, &inst, &inv, &used) < 4 || o < 0 ||
            o >= s->object_count || k < 0)
            return false;
        int idx[TL_MOD_MAX_PER_OBJECT];
        int mn = mods_of_object(s, o, idx, TL_MOD_MAX_PER_OBJECT);
        if (k >= mn) continue; // a modifier this reader doesn't know
        Modifier* md = &s->mods.items[idx[k]];
        char* g = *line + used;
        size_t gl = strlen(g);
        while (gl && (g[gl - 1] == '\n' || g[gl - 1] == '\r')) g[--gl] = 0;
        snprintf(md->sel_group, sizeof md->sel_group, "%s", used ? g : "");
        md->sel_invert = inv != 0;
        md->instance = inst;
    }
    for (int k = 0; k < s->mods.count; k++) s->mods.items[k].inst_hash = 0; // made equal on the first sync
    mods_sync_instances(s);
    return true;
}

// MI29: the construction history (history.h), an optional block of the end of the file, only when a mesh has one:
// "meshhist <count>", then per mesh "mhist <file mesh> <type> <number> <broken> <nodes> <out key hex>" and
// "mhp <size> <radius> <depth> <minor> <segments> <rings> <subdivisions>", per node "hn <kind> <select mode> <number>
// <in verts> <in faces> <sel> <region> <tweaks> <call bytes> <layout> <ref vertex> <ref vertex>", "hc <the HsCall's bytes in hex>", "hs <selected
// vertices>", "hr <region faces>", "ht <vertex dx dy dz>...".
static void save_history(FILE* f, const Scene* s, const int* file_id) {
    const HistorySet* hs = s->history;
    int n = 0;
    for (int i = 0; hs && i < hs->count; i++) n += history_of_c(s, hs->items[i].mesh) && file_id[hs->items[i].mesh] >= 0;
    if (!n) return;
    fprintf(f, "meshhist %d\n", n);
    for (int i = 0; i < hs->count; i++) {
        const MeshHistory* h = &hs->items[i];
        if (!history_of_c(s, h->mesh) || file_id[h->mesh] < 0) continue;
        const PrimParams* p = &h->prim;
        fprintf(f, "mhist %d %d %u %d %d %016llx\nmhp %.9g %.9g %.9g %.9g %d %d %d\n", file_id[h->mesh], h->prim_type,
                (unsigned)h->prim_number, h->broken ? 1 : 0, h->count, (unsigned long long)h->out_key, p->size, p->radius,
                p->depth, p->minor_radius, p->segments, p->rings, p->subdivisions);
        for (int k = 0; k < h->count; k++) {
            const HistNode* nd = &h->nodes[k];
            fprintf(f, "hn %d %d %u %u %u %u %u %u %u %d %u %u\nhc ", nd->kind, nd->select_mode, (unsigned)nd->number, nd->in_verts,
                    nd->in_faces, nd->sel_count, nd->region_count, nd->tcount, (unsigned)sizeof nd->call, HIST_CALL_LAYOUT,
                    nd->ref_v[0], nd->ref_v[1]);
            const unsigned char* b = (const unsigned char*)&nd->call;
            for (size_t c = 0; c < sizeof nd->call; c++) fprintf(f, "%02x", b[c]);
            fprintf(f, "\nhs");
            for (uint32_t j = 0; j < nd->sel_count; j++) fprintf(f, " %u", nd->sel[j]);
            fprintf(f, "\nhr");
            for (uint32_t j = 0; j < nd->region_count; j++) fprintf(f, " %u", nd->region[j]);
            fprintf(f, "\nht");
            for (uint32_t j = 0; j < nd->tcount; j++) fprintf(f, " %u %.9g %.9g %.9g", nd->tv[j], nd->td[j].x, nd->td[j].y, nd->td[j].z);
            fprintf(f, "\n");
        }
    }
}

// Reads a list of n unsigned numbers after the tag ("hs 1 2 3").
static bool hist_read_u32(const char* line, const char* tag, uint32_t n, uint32_t** out) {
    size_t tl = strlen(tag);
    if (strncmp(line, tag, tl) != 0) return false;
    *out = malloc(sizeof **out * (n + 1));
    if (!*out) return false;
    const char* q = line + tl;
    for (uint32_t i = 0; i < n; i++) {
        char* end;
        unsigned long v = strtoul(q, &end, 10);
        if (end == q) return false;
        (*out)[i] = (uint32_t)v;
        q = end;
    }
    return true;
}

static bool load_history(FILE* f, char** line, size_t* cap, Scene* s, const int* slot_of, int mesh_count) {
    int n = 0;
    if (sscanf(*line, "meshhist %d", &n) != 1 || n < 0) return false;
    for (int i = 0; i < n; i++) {
        int fm = -1, type = 0, broken = 0, count = 0;
        unsigned number = 1;
        unsigned long long key = 0;
        PrimParams p;
        if (!read_line(f, line, cap) || sscanf(*line, "mhist %d %d %u %d %d %llx", &fm, &type, &number, &broken, &count, &key) != 6 ||
            fm < 0 || fm >= mesh_count || type < 0 || type >= PRIM_COUNT || count < 0 || count > TL_HIST_MAX_NODES)
            return false;
        if (!read_line(f, line, cap) || sscanf(*line, "mhp %f %f %f %f %d %d %d", &p.size, &p.radius, &p.depth, &p.minor_radius,
                                                &p.segments, &p.rings, &p.subdivisions) != 7)
            return false;
        MeshHistory* h = history_start(s, slot_of[fm], (PrimitiveType)type, &p);
        if (!h) return false;
        h->prim_number = (uint16_t)number;
        h->broken = broken != 0;
        h->out_key = key;
        h->nodes = count ? calloc((size_t)count, sizeof *h->nodes) : NULL;
        if (count && !h->nodes) return false;
        h->cap = count;
        for (int k = 0; k < count; k++) {
            HistNode* nd = &h->nodes[k];
            int kind = 0, mode = 0, layout = 0;
            unsigned num = 0, iv = 0, ifc = 0, sc = 0, rc = 0, tc = 0, size = 0, r0 = UINT32_MAX, r1 = UINT32_MAX;
            if (!read_line(f, line, cap) || sscanf(*line, "hn %d %d %u %u %u %u %u %u %u %d %u %u", &kind, &mode, &num, &iv, &ifc, &sc, &rc,
                                                    &tc, &size, &layout, &r0, &r1) != 12)
                return false;
            nd->ref_v[0] = r0, nd->ref_v[1] = r1;
            nd->kind = (uint8_t)kind, nd->select_mode = (uint8_t)mode, nd->number = (uint16_t)num;
            nd->in_verts = iv, nd->in_faces = ifc;
            if (!read_line(f, line, cap) || strncmp(*line, "hc", 2) != 0) return false;
            // the operator's settings: only from a build with the same HsCall (else the history can't be redone)
            const char* hex = (*line)[2] == ' ' ? *line + 3 : *line + 2;
            if (size == sizeof nd->call && layout == HIST_CALL_LAYOUT && strlen(hex) >= 2 * sizeof nd->call) {
                unsigned char* b = (unsigned char*)&nd->call;
                for (size_t c = 0; c < sizeof nd->call; c++) {
                    unsigned v = 0;
                    if (sscanf(hex + 2 * c, "%2x", &v) != 1) return false;
                    b[c] = (unsigned char)v;
                }
            } else if (kind == HIST_OP) {
                h->broken = true;
            }
            if (!read_line(f, line, cap) || !hist_read_u32(*line, "hs", sc, &nd->sel)) return false;
            nd->sel_count = sc;
            if (!read_line(f, line, cap) || !hist_read_u32(*line, "hr", rc, &nd->region)) return false;
            nd->region_count = rc;
            if (!read_line(f, line, cap) || strncmp(*line, "ht", 2) != 0) return false;
            nd->tv = malloc(sizeof *nd->tv * (tc + 1));
            nd->td = malloc(sizeof *nd->td * (tc + 1));
            if (!nd->tv || !nd->td) return false;
            const char* q = *line + 2;
            for (unsigned j = 0; j < tc; j++) {
                int used = 0;
                if (sscanf(q, " %u %f %f %f%n", &nd->tv[j], &nd->td[j].x, &nd->td[j].y, &nd->td[j].z, &used) != 4) return false;
                q += used;
            }
            nd->tcount = tc;
            h->count = k + 1;
        }
    }
    return true;
}

// v15: the B-Bone settings of a bone ("bbone" line + the two custom handle names), only when not Blender's defaults.
static void save_bone_bbone(FILE* f, const Bone* b) {
    Bone def;
    memset(&def, 0, sizeof def);
    bone_bbone_defaults(&def);
    bool plain = b->bbone_segments == def.bbone_segments && b->bbone_mapping == def.bbone_mapping &&
                 b->bbone_x == def.bbone_x && b->bbone_z == def.bbone_z &&
                 memcmp(&b->bbone_rest, &def.bbone_rest, sizeof def.bbone_rest) == 0 &&
                 memcmp(&b->bbone_pose, &def.bbone_pose, sizeof def.bbone_pose) == 0 && !b->bbone_handle_type[0] &&
                 !b->bbone_handle_type[1] && !b->bbone_handle[0][0] && !b->bbone_handle[1][0] && !b->bbone_handle_scale[0] &&
                 !b->bbone_handle_scale[1] && !b->bbone_handle_ease[0] && !b->bbone_handle_ease[1] &&
                 !b->bbone_inherit_end_roll && !b->bbone_scale_easing;
    if (plain) return;
    BBoneCurve rest = b->bbone_rest, pose = b->bbone_pose;
    fprintf(f, "bbone %d %d %.9g %.9g %d %d %d %d %d %d %d %d", b->bbone_segments, b->bbone_mapping, b->bbone_x, b->bbone_z,
            b->bbone_handle_type[0], b->bbone_handle_type[1], b->bbone_handle_scale[0], b->bbone_handle_scale[1],
            b->bbone_handle_ease[0] ? 1 : 0, b->bbone_handle_ease[1] ? 1 : 0, b->bbone_inherit_end_roll ? 1 : 0,
            b->bbone_scale_easing ? 1 : 0);
    for (int k = 0; k < TL_BBONE_PROPS; k++) fprintf(f, " %.9g", *bbone_curve_value(&rest, k));
    for (int k = 0; k < TL_BBONE_PROPS; k++) fprintf(f, " %.9g", *bbone_curve_value(&pose, k));
    fputc('\n', f);
    save_name_line(f, "bbh0", b->bbone_handle[0]);
    save_name_line(f, "bbh1", b->bbone_handle[1]);
}

// v16: the auto-rig lines of a bone, each only when it has something: its meta-rig module, its tags on a generated
// rig and its picker button.
static void save_bone_autorig(FILE* f, const Bone* b) {
    const RigModule* m = &b->rigmod;
    if (m->type) {
        char target[TL_BONE_NAME_LEN];
        clean_name(target, sizeof target, m->target);
        fprintf(f, "rigmod %d %d %d %d %d %.9g %s\n", m->type, m->twist, m->segments, m->pivot, m->flags, m->stretch_max,
                target);
    }
    if (b->rig_role)
        fprintf(f, "rigtag %d %d %d %d %d\n", b->rig_role, b->rig_kind, b->rig_index, b->rig_mtype, b->rig_module);
    if (b->rig_role || b->picker_custom)
        fprintf(f, "picker %d %.9g %.9g\n", b->picker_custom ? 1 : 0, b->picker[0], b->picker[1]);
}

static bool vec3_same(vec3 a, vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

// v20: a bone's custom shape (only when not the defaults) and its pose bone and custom colors (only when used).
static void save_bone_shape(FILE* f, const Bone* b) {
    Bone def;
    memset(&def, 0, sizeof def);
    bone_shape_defaults(&def);
    bool plain = !b->shape_object[0] && !b->shape_xform[0] && vec3_same(b->shape_offset, def.shape_offset) &&
                 vec3_same(b->shape_rotation, def.shape_rotation) && vec3_same(b->shape_scale_xyz, def.shape_scale_xyz) &&
                 b->shape_bone_length == def.shape_bone_length && b->shape_wireframe == def.shape_wireframe &&
                 b->shape_wire_width == def.shape_wire_width;
    if (!plain) {
        fprintf(f, "bshape %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d %.9g\n", b->shape_offset.x, b->shape_offset.y,
                b->shape_offset.z, b->shape_rotation.x, b->shape_rotation.y, b->shape_rotation.z, b->shape_scale_xyz.x,
                b->shape_scale_xyz.y, b->shape_scale_xyz.z, b->shape_bone_length ? 1 : 0, b->shape_wireframe ? 1 : 0,
                b->shape_wire_width);
        save_name_line(f, "bsobj", b->shape_object);
        save_name_line(f, "bsxf", b->shape_xform);
    }
    if (b->pose_color || b->color == TL_BONE_COLOR_CUSTOM) {
        fprintf(f, "bcolor %d %d", b->color, b->pose_color);
        for (int k = 0; k < 9; k++) fprintf(f, " %.9g", b->color_custom[k / 3][k % 3]);
        for (int k = 0; k < 9; k++) fprintf(f, " %.9g", b->pose_color_custom[k / 3][k % 3]);
        fputc('\n', f);
    }
}

// v26: the character picker's layout of an armature (picker.h), only when it has one: "pickers <count> <grid>", then
// per button "pkb <view> <shape> <own color> <x> <y> <w> <h> <r> <g> <b>", "pkl <label>" and "pkn <bones, | between>".
static void save_face_board(FILE* f, const Armature* a); // v89, next to its load_face_board

static void save_picker(FILE* f, const Armature* a) {
    const float* sc = a->picker_sil_color;
    if (a->picker_no_sil || a->picker_no_links || sc[3] > 0.0f) // v90: the silhouette and the lines to the bones
        fprintf(f, "pkopt %d %d %.9g %.9g %.9g %.9g\n", a->picker_no_sil ? 1 : 0, a->picker_no_links ? 1 : 0, sc[0], sc[1],
                sc[2], sc[3]);
    if (!a->picker_count) return;
    fprintf(f, "pickers %d %.9g\n", a->picker_count, a->picker_grid);
    for (int i = 0; i < a->picker_count; i++) {
        const PickerButton* p = &a->picker[i];
        fprintf(f, "pkb %d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", p->view, p->shape, p->own_color ? 1 : 0, p->x, p->y, p->w,
                p->h, p->color[0], p->color[1], p->color[2]);
        save_name_line(f, "pkl", p->label);
        char names[TL_PICKER_BONES_LEN];
        snprintf(names, sizeof names, "%s", p->bones);
        for (char* c = names; *c; c++)
            if (*c == '\n') *c = '|';
        save_long_line(f, "pkn", names);
    }
}

// v26: the IK settings of a bone (locks, limits, stiffness, stretch), only when not Blender's defaults.
static void save_bone_ik(FILE* f, const Bone* b) {
    bool plain = !b->ik_lock && !b->ik_limit && !b->ik_stretch && !b->ik_stiffness[0] && !b->ik_stiffness[1] && !b->ik_stiffness[2];
    for (int k = 0; k < 3; k++) plain = plain && b->ik_min[k] == -TL_PI && b->ik_max[k] == TL_PI;
    if (plain) return;
    fprintf(f, "boneik %d %d", b->ik_lock, b->ik_limit);
    for (int k = 0; k < 3; k++) fprintf(f, " %.9g %.9g %.9g", b->ik_min[k], b->ik_max[k], b->ik_stiffness[k]);
    fprintf(f, " %.9g\n", b->ik_stretch);
}

// The vertices and faces of a mesh ("v", "f" and "t" lines): formatted in blocks over the pool (each number the
// shortest text that reads back as the same float), then written in order. fprintf per number took seconds on meshes
// of millions of faces (the autosave too).
#define GEO_BLOCK 32768

typedef struct GeoJob {
    const Mesh* m;
    IomBuf* bufs;
    uint32_t vblocks;
} GeoJob;

static void geo_block(void* arg, int c) {
    GeoJob* j = arg;
    const Mesh* m = j->m;
    IomBuf* b = &j->bufs[c];
    if ((uint32_t)c < j->vblocks) {
        uint32_t a = (uint32_t)c * GEO_BLOCK, e = a + GEO_BLOCK < m->vert_count ? a + GEO_BLOCK : m->vert_count;
        for (uint32_t k = a; k < e; k++) {
            char* o = iom_buf_need(b, 4 * 40);
            if (!o) return;
            char* s = o;
            *o++ = 'v';
            *o++ = ' ';
            o = iom_put_g(o, m->co[k].x);
            *o++ = ' ';
            o = iom_put_g(o, m->co[k].y);
            *o++ = ' ';
            o = iom_put_g(o, m->co[k].z);
            *o++ = ' ';
            *o++ = m->vsel[k] ? '1' : '0';
            *o++ = '\n';
            b->len += (size_t)(o - s);
        }
        return;
    }
    uint32_t a = (uint32_t)(c - (int)j->vblocks) * GEO_BLOCK, e = a + GEO_BLOCK < m->face_count ? a + GEO_BLOCK : m->face_count;
    for (uint32_t k = a; k < e; k++) {
        uint32_t n = m->face_size[k], s0 = m->face_start[k];
        char* o = iom_buf_need(b, (size_t)n * 100 + 64);
        if (!o) return;
        char* s = o;
        *o++ = 'f';
        *o++ = ' ';
        o = iom_put_uint(o, n);
        for (uint32_t i = 0; i < n; i++) {
            *o++ = ' ';
            o = iom_put_uint(o, m->loops[s0 + i]);
        }
        *o++ = '\n';
        *o++ = 't'; // material slot and UVs of the face
        *o++ = ' ';
        o = iom_put_uint(o, m->face_mat ? m->face_mat[k] : 0);
        for (uint32_t i = 0; i < n; i++) {
            const float* uv = m->uv ? m->uv[s0 + i] : NULL;
            *o++ = ' ';
            o = iom_put_g(o, uv ? uv[0] : 0.0f);
            *o++ = ' ';
            o = iom_put_g(o, uv ? uv[1] : 0.0f);
        }
        *o++ = '\n';
        b->len += (size_t)(o - s);
    }
}

static bool write_mesh_geometry(FILE* f, const Mesh* m) {
    GeoJob j = { m, NULL, (m->vert_count + GEO_BLOCK - 1) / GEO_BLOCK };
    int blocks = (int)(j.vblocks + (m->face_count + GEO_BLOCK - 1) / GEO_BLOCK);
    if (!blocks) return true;
    j.bufs = calloc((size_t)blocks, sizeof *j.bufs);
    if (!j.bufs) return false;
    if (blocks > 1) tl_parallel_for(blocks, geo_block, &j);
    else geo_block(&j, 0);
    bool ok = true;
    for (int c = 0; c < blocks; c++) {
        ok = ok && !j.bufs[c].fail && fwrite(j.bufs[c].data, 1, j.bufs[c].len, f) == j.bufs[c].len;
        iom_buf_free(&j.bufs[c]);
    }
    free(j.bufs);
    return ok;
}


// v40: collections (collection.h): "collections <count> <active> <links>", then per collection (the Scene Collection
// first) "col <parent> <color> <exclude> <hide> <monitor> <render> <select> <expanded> <offset xyz>" and "coln <name>",
// the links as "cl <collection> <object>..." lines (up to 64 pairs each), the instancing empties "oinst <object> <type>
// <collection>" and the hair instancing a collection "hcoll <hair> <pick> <16 weights>" + "hcn <collection name>".
// Files without the block put every object in "Collection" (what the Outliner showed before).
// v42: the rigid body world (Blender's names) and its constraints, when there is anything to keep.
static void save_rigid(FILE* f, const Scene* s) {
    const RigidWorld* w = &s->rigid;
    RigidWorld def;
    rigid_world_defaults(&def);
    char params[4096];
    rigid_world_params(w, params, sizeof params);
    char defp[4096];
    rigid_world_params(&def, defp, sizeof defp);
    if (!w->constraint_count && !rigid_body_count(s) && strcmp(params, defp) == 0 && !w->bake_dir[0]) return;
    fprintf(f, "rigidworld %s\n", params);
    if (w->bake_dir[0]) fprintf(f, "rwdir %s\n", w->bake_dir);
    fprintf(f, "rcons %d\n", w->constraint_count);
    for (int i = 0; i < w->constraint_count; i++) {
        rigid_constraint_params(&w->constraints[i], params, sizeof params);
        fprintf(f, "rc %s\n", params);
    }
}

static bool load_rigid(FILE* f, char** line, size_t* cap, Scene* s) {
    rigid_world_set_params(&s->rigid, (*line)[10] ? *line + 11 : "");
    if (read_optional_line(f, line, cap, "rwdir")) snprintf(s->rigid.bake_dir, sizeof s->rigid.bake_dir, "%s", (*line)[5] ? *line + 6 : "");
    int n = 0;
    if (!read_line(f, line, cap) || sscanf(*line, "rcons %d", &n) != 1 || n < 0 || n > 10000000) return false;
    for (int i = 0; i < n; i++) {
        if (!read_line(f, line, cap) || strncmp(*line, "rc ", 3) != 0) return false;
        int k = rigid_constraint_add(s, RBC_FIXED, -1, -1, mat4_identity());
        if (k < 0) return false;
        RigidConstraint* c = &s->rigid.constraints[k];
        rigid_constraint_set_params(c, *line + 3);
        if (c->object1 >= s->object_count) c->object1 = -1;
        if (c->object2 >= s->object_count) c->object2 = -1;
        if (c->owner >= s->object_count) c->owner = -1;
    }
    return true;
}

// v56: the scene's lighting (light.h), when there is anything to keep.
static void save_lighting(FILE* f, const Scene* s) {
    const SceneLighting* L = &s->lighting;
    SceneLighting d;
    scene_lighting_defaults(&d);
    if (!L->group_count && !L->file_count && L->mix_mode == d.mix_mode && L->live_viewport == d.live_viewport && L->unit == d.unit &&
        !L->world_group)
        return;
    fprintf(f, "lighting %d %d %d %d %d %d\n", L->mix_mode, L->live_viewport ? 1 : 0, L->unit, L->world_group, L->group_count,
            L->file_count);
    for (int g = 0; g < L->group_count; g++) {
        const LightGroup* lg = &L->groups[g];
        char name[TL_LIGHT_NAME_LEN];
        clean_name(name, sizeof name, lg->name);
        fprintf(f, "lgroup %.9g %.9g %.9g %.9g %d %d %s\n", lg->exposure, lg->tint[0], lg->tint[1], lg->tint[2], lg->mute ? 1 : 0,
                lg->solo ? 1 : 0, name);
    }
    for (int i = 0; i < L->file_count; i++) {
        char path[TL_LIGHT_PATH_LEN];
        clean_name(path, sizeof path, L->files[i].path);
        fprintf(f, "lfile %d %s\n", L->files[i].kind, path);
    }
}

static bool load_lighting(FILE* f, char** line, size_t* cap, Scene* s) {
    SceneLighting* L = &s->lighting;
    int mix = 0, live = 1, unit = 0, world = 0, ng = 0, nf = 0;
    if (sscanf(*line, "lighting %d %d %d %d %d %d", &mix, &live, &unit, &world, &ng, &nf) != 6 || ng < 0 ||
        ng > TL_MAX_LIGHT_GROUPS || nf < 0 || nf > TL_MAX_LIGHT_FILES)
        return false;
    L->mix_mode = mix >= LMIX_OFF && mix <= LMIX_LIGHTS ? mix : LMIX_OFF;
    L->live_viewport = live != 0;
    L->unit = unit >= 0 && unit < LUNIT_COUNT ? unit : LUNIT_WATT;
    L->world_group = world >= 0 && world <= ng ? world : 0;
    L->group_count = 0;
    for (int g = 0; g < ng; g++) {
        LightGroup* lg = &L->groups[g];
        int mute = 0, solo = 0, used = 0;
        memset(lg, 0, sizeof *lg);
        if (!read_line(f, line, cap) ||
            sscanf(*line, "lgroup %f %f %f %f %d %d %n", &lg->exposure, &lg->tint[0], &lg->tint[1], &lg->tint[2], &mute, &solo, &used) < 6)
            return false;
        lg->mute = mute != 0;
        lg->solo = solo != 0;
        snprintf(lg->name, sizeof lg->name, "%s", used ? *line + used : "Lightgroup");
        L->group_count++;
    }
    L->file_count = 0;
    for (int i = 0; i < nf; i++) {
        int kind = 0, used = 0;
        if (!read_line(f, line, cap) || sscanf(*line, "lfile %d %n", &kind, &used) < 1) return false;
        LightFile* lf = &L->files[L->file_count++];
        lf->kind = (uint8_t)(kind == LIGHT_FILE_GOBO ? LIGHT_FILE_GOBO : LIGHT_FILE_IES);
        snprintf(lf->path, sizeof lf->path, "%s", used ? *line + used : "");
    }
    return true;
}

static void save_collections(FILE* f, const Scene* s, const int* hair_id) {
    const SceneCollections* c = &s->colls;
    if (c->count <= 0) return;
    fprintf(f, "collections %d %d %d\n", c->count, c->active, c->link_count);
    for (int i = 0; i < c->count; i++) {
        const Collection* k = &c->items[i];
        fprintf(f, "col %d %d %d %d %d %d %d %d %.9g %.9g %.9g\n", k->parent, k->color, k->exclude ? 1 : 0, k->hide ? 1 : 0,
                k->hide_viewport ? 1 : 0, k->hide_render ? 1 : 0, k->hide_select ? 1 : 0, k->expanded ? 1 : 0, k->instance_offset.x,
                k->instance_offset.y, k->instance_offset.z);
        save_name_line(f, "coln", k->name);
    }
    for (int l = 0; l < c->link_count; l += 64) {
        fprintf(f, "cl");
        for (int k = l; k < c->link_count && k < l + 64; k++) fprintf(f, " %d %d", c->links[k].collection, c->links[k].object);
        fputc('\n', f);
    }
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->instance_type != OBJ_INSTANCE_NONE || o->instance_collection >= 0)
            fprintf(f, "oinst %d %d %d\n", i, o->instance_type, o->instance_collection);
    }
    for (int i = 0; i < s->object_count; i++) { // Lattice objects (optional line, plan item M7b)
        const Object* o = &s->objects[i];
        if (o->lattice_u) fprintf(f, "olatt %d %d %d %d %d\n", i, o->lattice_u, o->lattice_v, o->lattice_w, o->lattice_interp);
    }
    for (int i = 0; hair_id && i < s->hair_cap; i++) {
        const Hair* h = &s->hairs[i];
        if (!h->used || hair_id[i] < 0) continue;
        bool weights = false;
        for (int k = 0; k < HAIR_MAX_INSTANCE_OBJECTS; k++) weights |= h->inst_weight[k] != 1.0f;
        if (!h->inst_collection[0] && h->inst_pick == HAIR_PICK_RANDOM && !weights) continue;
        fprintf(f, "hcoll %d %d", hair_id[i], h->inst_pick);
        for (int k = 0; k < HAIR_MAX_INSTANCE_OBJECTS; k++) fprintf(f, " %.9g", h->inst_weight[k]);
        fputc('\n', f);
        save_name_line(f, "hcn", h->inst_collection);
    }
}

static bool load_collections(FILE* f, char** line, size_t* cap, Scene* s, const int* hair_of, int hair_count) {
    int n = 0, active = 0, nlinks = 0;
    if (sscanf(*line, "collections %d %d %d", &n, &active, &nlinks) != 3 || n < 1 || n > 1000000 || nlinks < 0 ||
        nlinks > 100000000)
        return false;
    colls_free(&s->colls);
    if (!scene_colls_ensure(s)) return false;
    for (int i = 0; i < n; i++) {
        int parent, color, ex, hi, hv, hr, hs, open;
        vec3 off;
        if (!read_line(f, line, cap) || sscanf(*line, "col %d %d %d %d %d %d %d %d %f %f %f", &parent, &color, &ex, &hi, &hv,
                                               &hr, &hs, &open, &off.x, &off.y, &off.z) != 11)
            return false;
        if (!read_line(f, line, cap) || strncmp(*line, "coln", 4) != 0) return false;
        int k = i == 0 ? 0 : scene_coll_new(s, 0, (*line)[4] ? *line + 5 : "Collection");
        if (k != i) return false;
        Collection* c = &s->colls.items[k];
        if (i == 0) parent = -1;
        c->parent = i == 0 ? -1 : (parent >= 0 && parent < n && parent != i ? parent : 0);
        c->color = (int8_t)(color >= -1 && color < COLL_COLOR_COUNT ? color : -1);
        c->exclude = ex != 0, c->hide = hi != 0, c->hide_viewport = hv != 0, c->hide_render = hr != 0, c->hide_select = hs != 0;
        c->expanded = open != 0;
        c->instance_offset = off;
        if (i > 0 && (*line)[4]) snprintf(c->name, sizeof c->name, "%s", *line + 5); // the file's name, as saved
    }
    for (int i = 1; i < n; i++) // a parent cycle (a damaged file) falls back to the Scene Collection
        if (scene_coll_depth(s, i) >= TL_COLL_MAX_DEPTH * 4) s->colls.items[i].parent = 0;
    s->colls.active = active >= 0 && active < n ? active : 0;
    int got = 0;
    while (got < nlinks) {
        if (!read_line(f, line, cap) || strncmp(*line, "cl", 2) != 0) return false;
        const char* q = *line + 2;
        for (;;) {
            char* e1;
            long c = strtol(q, &e1, 10);
            if (e1 == q) break;
            char* e2;
            long o = strtol(e1, &e2, 10);
            if (e2 == e1) return false;
            q = e2;
            got++;
            if (c >= 0 && c < n && o >= 0 && o < s->object_count) scene_coll_link(s, (int)c, (int)o);
        }
    }
    while (read_optional_line(f, line, cap, "oinst")) {
        int o = -1, type = 0, c = -1;
        if (sscanf(*line, "oinst %d %d %d", &o, &type, &c) != 3) return false;
        if (o < 0 || o >= s->object_count) continue;
        s->objects[o].instance_type = (uint8_t)(type == OBJ_INSTANCE_COLLECTION ? type : OBJ_INSTANCE_NONE);
        s->objects[o].instance_collection = c >= 0 && c < n ? c : -1;
    }
    while (read_optional_line(f, line, cap, "olatt")) { // a Lattice object's resolution and interpolation
        int o = -1, u = 0, v = 0, w = 0, interp = 0;
        if (sscanf(*line, "olatt %d %d %d %d %d", &o, &u, &v, &w, &interp) != 5) return false;
        if (o < 0 || o >= s->object_count || u < 1 || v < 1 || w < 1 || u > 64 || v > 64 || w > 64) continue;
        s->objects[o].lattice_u = (uint8_t)u, s->objects[o].lattice_v = (uint8_t)v, s->objects[o].lattice_w = (uint8_t)w;
        s->objects[o].lattice_interp = (uint8_t)(interp & 63);
    }
    while (read_optional_line(f, line, cap, "hcoll")) {
        int hid = -1, pick = 0, used = 0;
        if (sscanf(*line, "hcoll %d %d %n", &hid, &pick, &used) < 2) return false;
        float w[HAIR_MAX_INSTANCE_OBJECTS];
        const char* q = *line + used;
        for (int k = 0; k < HAIR_MAX_INSTANCE_OBJECTS; k++) {
            char* e;
            w[k] = strtof(q, &e);
            if (e == q) w[k] = 1.0f;
            q = e;
        }
        if (!read_line(f, line, cap) || strncmp(*line, "hcn", 3) != 0) return false;
        if (hid < 0 || hid >= hair_count || !hair_of || hair_of[hid] < 0) continue;
        Hair* h = &s->hairs[hair_of[hid]];
        h->inst_pick = (uint8_t)(pick == HAIR_PICK_WEIGHTED ? pick : HAIR_PICK_RANDOM);
        memcpy(h->inst_weight, w, sizeof w);
        snprintf(h->inst_collection, sizeof h->inst_collection, "%s", (*line)[3] ? *line + 4 : "");
        hair_changed(h);
    }
    return true;
}

// v97: the embedded scenes (scene_embed.h): "sceneembeds <count> <active>", then per embed "sembed <uid> <mode> <space>
// <flags> <frame offset> <loc xyz> <rot xyz> <scale xyz> <opacity>" and the names: "sembedn <name>", "sembeds <scene>",
// "sembedf <follow>" (each only when not empty). The 0.27 portals (removed) wrote mode 4 and the lines "sembedo",
// "sembedp", "sembedx": such an embed is read and dropped (its surfaces stay as plain objects), with a warning.
static void save_embeds(FILE* f, const Scene* s) {
    const SceneEmbeds* l = s->embeds;
    if (!l || l->count <= 0) return;
    fprintf(f, "sceneembeds %d %d\n", l->count, l->active);
    for (int i = 0; i < l->count; i++) {
        const SceneEmbed* e = &l->items[i];
        int flags = (e->enabled ? 1 : 0) | (e->show_viewport ? 2 : 0) | (e->show_render ? 4 : 0) | (e->animate ? 8 : 0);
        fprintf(f, "sembed %u %d %d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", e->scene_uid, e->mode, e->space,
                flags, e->frame_offset, e->loc.x, e->loc.y, e->loc.z, e->rot.x, e->rot.y, e->rot.z, e->scale.x, e->scale.y,
                e->scale.z, e->opacity);
        const char* names[3] = { e->name, e->scene_name, e->follow };
        static const char* const tags[3] = { "sembedn", "sembeds", "sembedf" };
        for (int k = 0; k < 3; k++) {
            if (!names[k][0]) continue;
            char clean[TL_EMBED_NAME_LEN];
            clean_name(clean, sizeof clean, names[k]);
            fprintf(f, "%s %s\n", tags[k], clean);
        }
    }
}

#define EMBED_MODE_PORTAL_027 4 // the removed Portal mode of 0.27
static _Thread_local int tl_portals_dropped; // this load's portal embeds dropped (scene_load_file warns)

static bool load_embeds(FILE* f, char** line, size_t* cap, Scene* s) {
    int n = 0, active = 0;
    if (sscanf(*line, "sceneembeds %d %d", &n, &active) != 2 || n < 0 || n > TL_MAX_EMBEDS) return false;
    free(s->embeds);
    s->embeds = calloc(1, sizeof *s->embeds);
    if (!s->embeds) return false;
    int kept = 0;
    for (int i = 0; i < n; i++) {
        SceneEmbed* e = &s->embeds->items[i];
        scene_embed_default(e, EMBED_INSTANCE);
        unsigned uid = 0;
        int mode = 0, space = 0, flags = 0, off = 0;
        if (!read_line(f, line, cap) ||
            sscanf(*line, "sembed %u %d %d %d %d %f %f %f %f %f %f %f %f %f %f", &uid, &mode, &space, &flags, &off, &e->loc.x,
                   &e->loc.y, &e->loc.z, &e->rot.x, &e->rot.y, &e->rot.z, &e->scale.x, &e->scale.y, &e->scale.z, &e->opacity) != 15)
            return false;
        e->scene_uid = uid;
        bool portal = mode == EMBED_MODE_PORTAL_027;
        e->mode = (uint8_t)(mode >= 0 && mode < EMBED_MODE_COUNT ? mode : EMBED_INSTANCE);
        e->space = (uint8_t)(space >= 0 && space < EMBED_SPACE_COUNT ? space : EMBED_SPACE_WORLD);
        e->enabled = (flags & 1) != 0;
        e->show_viewport = (flags & 2) != 0;
        e->show_render = (flags & 4) != 0;
        e->animate = (flags & 8) != 0;
        e->frame_offset = off;
        read_optional_line(f, line, cap, "sembedo"); // 0.27 portal: depth, linked shape, passage (ignored)
        char portal_names[2][TL_EMBED_NAME_LEN];
        char* names[5] = { e->name, e->scene_name, e->follow, portal_names[0], portal_names[1] };
        static const char* const tags[5] = { "sembedn", "sembeds", "sembedf", "sembedp", "sembedx" };
        for (int k = 0; k < 5; k++)
            if (read_optional_line(f, line, cap, tags[k])) snprintf(names[k], TL_EMBED_NAME_LEN, "%s", (*line)[7] ? *line + 8 : "");
        if (portal) { // dropped: the slot is read again by the next embed
            tl_portals_dropped++;
            if (active > kept) active--;
            continue;
        }
        if (kept != i) s->embeds->items[kept] = *e;
        kept++;
    }
    for (int i = kept; i < n; i++) memset(&s->embeds->items[i], 0, sizeof s->embeds->items[i]);
    s->embeds->count = kept;
    s->embeds->active = active >= 0 && active < kept ? active : 0;
    return true;
}

static bool save_doc(FILE* f, const Scene* s, const View3D* v, const char* path, char* tex_err, size_t tex_err_cap);
static bool save_scene_set(FILE* f, const Scene* s, const View3D* v, const char* path, char* err, size_t err_cap);
static bool read_line(FILE* f, char** buf, size_t* cap);

// The Rivora Engine export's evaluated meshes (tlend_engine.h): "evalmeshes <n>", then per object "evalmesh <object> <nv>
// <nf>" + the v / f / t lines of a mesh block and its "vgroups" (the Engine reads them as a mesh block).
static bool save_evalmeshes(FILE* f, const TlendEngineExtras* x) {
    int n = 0;
    for (int i = 0; i < x->eval_count; i++) n += x->eval[i] != NULL;
    if (!n) return true;
    fprintf(f, "evalmeshes %d\n", n);
    for (int i = 0; i < x->eval_count; i++) {
        const Mesh* em = x->eval[i];
        if (!em) continue;
        Mesh m = *em; // a slim result may lack the selection the geometry lines carry
        bool* vsel = NULL;
        if (!m.vsel && m.vert_count) {
            vsel = calloc(m.vert_count, sizeof *vsel);
            if (!vsel) return false;
            m.vsel = vsel;
        }
        fprintf(f, "evalmesh %d %u %u\n", i, m.vert_count, m.face_count);
        bool ok = write_mesh_geometry(f, &m);
        free(vsel);
        if (!ok) return false;
        fprintf(f, "vgroups %d %d\n", m.vgroup_count, m.vgroup_active);
        for (int g = 0; g < m.vgroup_count; g++) {
            char gname[TL_VGROUP_NAME_LEN];
            clean_name(gname, sizeof gname, m.vgroups[g].name);
            uint32_t nz = 0;
            for (uint32_t k = 0; m.vgroups[g].w && k < m.vert_count; k++) nz += m.vgroups[g].w[k] > 0.0f ? 1 : 0;
            fprintf(f, "vg %u %s\nw", nz, gname);
            for (uint32_t k = 0; m.vgroups[g].w && k < m.vert_count; k++)
                if (m.vgroups[g].w[k] > 0.0f) fprintf(f, " %u %.9g", k, m.vgroups[g].w[k]);
            fputc('\n', f);
        }
    }
    return true;
}

// v99: after the scenes, the fingerprints of the files the scene uses ("tlassets": the search of missing files finds
// them renamed or moved, assetfind.h) and the bytes of its packed files ("tlpacked", packfile.h). Automatically Pack
// packs every file first. The paths as the scenes store them ("//" inside the folder).
static bool save_external(FILE* f, const Scene* s, const char* path, char* err, size_t err_cap) {
    Scene* ms = (Scene*)s; // walked, not changed (Automatically Pack only fills the packed files' table)
    if (s->autopack) extdata_pack_all(ms, NULL);
    ExtList l = { 0 };
    extdata_list(ms, &l);
    IoPathBase prev = io_path_base_push(path, !s->absolute_paths);
    bool ok = true;
    uint64_t* fsz = l.count ? calloc((size_t)l.count, sizeof *fsz) : NULL;
    uint64_t* fqh = l.count ? calloc((size_t)l.count, sizeof *fqh) : NULL;
    int na = 0, np = 0;
    for (int i = 0; fsz && fqh && i < l.count; i++) {
        if (l.files[i].packed) np++;
        else if (l.files[i].present && assetfind_fingerprint(l.files[i].path, &fsz[i], &fqh[i])) na++;
    }
    char stored[PACKFILE_PATH_LEN + 8];
    if (na) {
        fprintf(f, "tlassets %d\n", na);
        for (int i = 0; i < l.count; i++) {
            if (l.files[i].packed || !fqh[i]) continue;
            io_path_store(l.files[i].path, stored, sizeof stored);
            fprintf(f, "fa %llu %016llx %s\n", (unsigned long long)fsz[i], (unsigned long long)fqh[i], stored);
        }
    }
    if (np) {
        int written = 0;
        PackedInfo* pis = calloc((size_t)np, sizeof *pis);
        for (int i = 0; pis && i < l.count && written < np; i++)
            if (l.files[i].packed && packfile_find(l.files[i].path, &pis[written])) written++;
        fprintf(f, "tlpacked %d\n", written);
        for (int i = 0; pis && ok && i < written; i++) {
            io_path_store(pis[i].path, stored, sizeof stored);
            fprintf(f, "pf %llu %016llx %s\n", (unsigned long long)pis[i].size, (unsigned long long)pis[i].hash, stored);
            if (!packfile_copy_into(f, pis[i].cache, pis[i].size)) {
                set_err(err, err_cap, TR("Não foi possível ler um arquivo empacotado (a cópia na pasta de cache sumiu)."));
                ok = false;
            }
            fputc('\n', f);
        }
        if (ok) fprintf(f, "tlpacked_end\n");
        if (!pis) ok = false;
        free(pis);
    }
    io_path_base_pop(&prev);
    free(fsz);
    free(fqh);
    extdata_list_free(&l);
    return ok;
}

static bool load_external(FILE* f, const char* path, char* err, size_t err_cap) {
    char* line = NULL;
    size_t cap = 0;
    bool ok = true;
    IoPathBase prev = io_path_base_push(path, true);
    char abs[PACKFILE_PATH_LEN];
    if (read_optional_line(f, &line, &cap, "tlassets")) {
        int n = 0;
        if (sscanf(line, "tlassets %d", &n) != 1 || n < 0 || n > 10000000) ok = false;
        for (int i = 0; ok && i < n; i++) {
            unsigned long long sz = 0, qh = 0;
            int at = 0;
            if (!read_line(f, &line, &cap) || sscanf(line, "fa %llu %llx %n", &sz, &qh, &at) < 2 || !at) {
                ok = false;
                break;
            }
            io_path_load(line + at, abs, sizeof abs);
            assetfind_note(abs, sz, qh);
        }
    }
    if (ok && read_optional_line(f, &line, &cap, "tlpacked")) {
        int n = 0;
        char dir[1024] = "";
        bool have_dir = packfile_cache_dir(dir, sizeof dir);
        if (sscanf(line, "tlpacked %d", &n) != 1 || n < 0 || n > 1000000) ok = false;
        for (int i = 0; ok && i < n; i++) {
            unsigned long long sz = 0, h = 0;
            int at = 0;
            if (!read_line(f, &line, &cap) || sscanf(line, "pf %llu %llx %n", &sz, &h, &at) < 2 || !at) {
                ok = false;
                break;
            }
            io_path_load(line + at, abs, sizeof abs);
            const char* base = abs;
            for (const char* c = abs; *c; c++)
                if (*c == '/' || *c == '\\') base = c + 1;
            char cache[PACKFILE_PATH_LEN];
            snprintf(cache, sizeof cache, "%s/%016llx_%s", dir, h, base);
            uint64_t have = 0;
            bool is_dir = false;
            bool cached = have_dir && tl_file_stat(cache, &have, NULL, &is_dir) && !is_dir && have == sz;
            bool got = cached;
            if (cached || !have_dir) { // the copy of an earlier opening (or no cache folder): the bytes skipped
#ifdef _WIN32
                if (_fseeki64(f, (long long)sz, SEEK_CUR) != 0) ok = false;
#else
                if (fseeko(f, (off_t)sz, SEEK_CUR) != 0) ok = false;
#endif
            } else {
                got = packfile_write_from(f, sz, cache);
                if (!got && feof(f)) ok = false;
            }
            int nl = fgetc(f);
            if (nl != '\n') ok = false;
            if (ok && got) packfile_add_cached(abs, cache, sz, h);
        }
        if (ok && (!read_line(f, &line, &cap) || strcmp(line, "tlpacked_end") != 0)) ok = false;
        if (!ok) set_err(err, err_cap, TR("Os arquivos empacotados deste arquivo estão danificados."));
    }
    io_path_base_pop(&prev);
    free(line);
    return ok;
}

bool scene_save_file_engine(const Scene* s, const View3D* v, const char* path, const TlendEngineExtras* x, char* err,
                            size_t err_cap) {
    s_engine = x;
    bool ok = scene_save_file(s, v, path, err, err_cap);
    s_engine = NULL;
    return ok;
}

bool scene_save_file(const Scene* s, const View3D* v, const char* path, char* err, size_t err_cap) {
    // Write to a temporary file first so a failed save never truncates the previous file.
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) {
        set_err(err, err_cap, TR("Não foi possível criar o arquivo."));
        return false;
    }
    char tex_err[256] = "";
    bool tex_ok = save_doc(f, s, v, path, tex_err, sizeof tex_err);
    if (tex_ok && s->scenes && s->scenes->count > 1) tex_ok = save_scene_set(f, s, v, path, tex_err, sizeof tex_err); // v97
    // v99: fingerprints and packed files (not in the Rivora Engine export: its reader stops at the scenes)
    if (tex_ok && !s_engine) tex_ok = save_external(f, s, path, tex_err, sizeof tex_err);
    bool ok = !ferror(f);
    if (fclose(f) != 0) ok = false;
    if (!ok || !tex_ok) {
        tl_remove_file(tmp);
        set_err(err, err_cap, tex_ok ? TR("Erro ao gravar o arquivo.") : tex_err);
        return false;
    }
    if (!tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        set_err(err, err_cap, TR("Não foi possível substituir o arquivo."));
        return false;
    }
    char merr[256] = "";
    if (!mask_save_mattes(s->masks, path, merr, sizeof merr)) { // v81: the automatic mattes beside the file
        set_err(err, err_cap, merr);
        return false;
    }
    return true;
}

// One scene from the magic line to its "end" (tex_err: why the painted textures could not be written).
static bool save_doc_body(FILE* f, const Scene* s, const View3D* v, const char* path, char* tex_err, size_t tex_err_cap);
static bool save_doc(FILE* f, const Scene* s, const View3D* v, const char* path, char* tex_err, size_t tex_err_cap) {
    // v99: "//" inside the file's folder (#160); the Rivora Engine export keeps its paths absolute, as its reader expects
    IoPathBase prev = io_path_base_push(path, !s->absolute_paths && !s_engine);
    bool ok = save_doc_body(f, s, v, path, tex_err, tex_err_cap);
    io_path_base_pop(&prev);
    return ok;
}

static bool save_doc_body(FILE* f, const Scene* s, const View3D* v, const char* path, char* tex_err, size_t tex_err_cap) {
    fprintf(f, "%s %d\n", TLEND_MAGIC, TLEND_VERSION);
    fprintf(f, "view %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d\n", v->target.x, v->target.y, v->target.z, v->dist, v->yaw,
            v->pitch, v->fov, v->ortho ? 1 : 0, v->show_grid ? 1 : 0);
    { // v38: the view's shading, overlays and gizmos
        char opts[4096];
        view_options_write(v, opts, sizeof opts);
        fprintf(f, "viewopts %s\n", opts);
    }
    const RenderSettings* r = &s->render;
    fprintf(f, "render %d %d %d %d %d %.9g %d %.6g %.6g %.6g %.9g %d %d\n", r->res_x, r->res_y, r->res_percent, r->samples,
            r->max_bounces, r->exposure, r->view_transform, r->world_color[0], r->world_color[1], r->world_color[2],
            r->world_strength, r->device, r->denoise);
    fprintf(f, "anim %d %d %d %.9g\n", s->frame_start, s->frame_end, s->frame_current, s->fps);
    fprintf(f, "lightpaths %d %d %d %d %d %d %.9g %d\n", r->diffuse_bounces, r->glossy_bounces, r->transmission_bounces,
            r->volume_bounces, r->transparent_bounces, r->world_volume, r->volume_step, r->volume_max_steps);
    // the 7th field (the Ray Tracing's adaptive sampling) is optional and written only when on: a file without it
    // saves byte for byte as before
    fprintf(f, "renderx %d %d %.9g %d %.9g %d%s\n", r->engine, r->x_min_samples, r->x_threshold, r->x_gi_cache,
            r->x_cache_radius, r->x_cache_passes, r->adaptive ? " 1" : "");
    if (!r->light_tree) fprintf(f, "ltree 0\n"); // the light tree, written only when off
    // v27: color management and output (optional lines)
    fprintf(f, "colormgmt %d %.9g\n", r->look, r->gamma);
    const OutputSettings* oo = &r->out;
    fprintf(f, "output %d %d %d %d %d %d %d %d %d %d %d %.9g %d %d %d %d %d %d %d %d\n", oo->file_format, oo->color_mode,
            oo->color_depth, oo->compression, oo->quality, oo->exr_codec, oo->tiff_codec, oo->jpeg2k_codec,
            oo->cineon_log ? 1 : 0, oo->cineon_black, oo->cineon_white, oo->cineon_gamma, oo->use_file_extension ? 1 : 0,
            oo->use_overwrite ? 1 : 0, oo->video_container, oo->video_codec, oo->video_quality, oo->video_speed,
            oo->video_bitrate, oo->video_gop);
    fprintf(f, "outpath %s\n", oo->filepath);
    if (s->absolute_paths || s->autopack) fprintf(f, "extpaths %d %d\n", s->absolute_paths ? 1 : 0, s->autopack ? 1 : 0); // v99
    // v53: motion blur (optional line)
    fprintf(f, "mblur %d %.9g %d %d %d %.9g %d", r->motion_blur ? 1 : 0, r->mb_shutter, r->mb_position, r->mb_steps, r->mb_rolling,
            r->mb_rolling_duration, r->pass_vector ? 1 : 0);
    for (int k = 0; k < MB_CURVE_POINTS; k++) fprintf(f, " %.9g", r->mb_curve[k]);
    // R5 (older versions stop at the curve); only when the scene has it: files without it are written as before
    if (r->rolling_readout > 0.0f) fprintf(f, " rshutter %.9g %d", r->rolling_readout, r->rolling_axis);
    if (r->mb_extra) fprintf(f, " mbextra 1"); // S35, only when on (as rshutter)
    fprintf(f, "\n");
    const RtSettings* rt = &r->rt; // v58: the Real-Time engine (optional line)
    fprintf(f, "realtime %d %d %d %d %d %.9g %d %.9g %d %d %d %.9g %.9g\n", rt->gi, rt->shadows, rt->denoise,
            rt->indirect_full, rt->bloom, rt->bloom_intensity, rt->auto_exposure, rt->exposure_speed,
            rt->screen_percentage, rt->final_frames, rt->spec_bounces, rt->trace_roughness, rt->cache_cell);
    fprintf(f, "film %d %.9g %d %d %d\n", r->filter_type, r->filter_width, r->denoise_prefilter,
            r->film_transparent ? 1 : 0, r->denoise_temporal ? 1 : 0); // v60, the transparent film v90, the temporal denoise v101
    {
        const SafeAreas* sa = &s->safe_areas;
        fprintf(f, "safeareas %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", sa->title[0], sa->title[1], sa->action[0], sa->action[1],
                sa->title_center[0], sa->title_center[1], sa->action_center[0], sa->action_center[1]);
    }
    if (s->camera[0]) save_name_line(f, "scenecam", s->camera); // v100: the scene's camera (#166)
    if (s->rain.enabled || s->rain.intensity > 0.0f) { // v85: the rain (rain.h; optional line)
        const RainSettings* rn = &s->rain;
        fprintf(f, "rain %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d\n",
                rn->enabled, rn->intensity, rn->drop_size, rn->wind_dir, rn->wind_speed, rn->radius, rn->brightness,
                rn->streak_length, rn->area, rn->resolution, rn->start_frame, rn->wet_time, rn->puddle_time, rn->wetness,
                rn->puddles, rn->puddle_depth, rn->puddle_scale, rn->splashes, rn->drips, rn->streaks, rn->ripples, rn->mist,
                rn->wet_all, rn->static_map, rn->seed);
        fprintf(f, "rain2 %.9g %.9g %.9g\n", rn->dry_time, rn->drops, rn->drop_scale); // v86
        char r3[1024];
        rain_settings_params(rn, r3, sizeof r3);
        fprintf(f, "rain3 %s\n", r3); // v87: snow, fields, splashes, moving objects (by name)
    }
    fprintf(f, "dlss"); // v70: DLSS per engine (optional line)
    for (int e = 0; e < DLSS_ENGINES; e++)
        fprintf(f, " %d %d %d %d %d", r->dlss[e].viewport, r->dlss[e].final, r->dlss[e].quality, r->dlss[e].final_quality,
                r->dlss[e].start_sample);
    fprintf(f, "\n");
    fprintf(f, "realtime2 %d %d %d %d %d\n", rt->megalights, rt->ml_candidates, rt->screen_traces, rt->vt, // v69
            rt->vt_pool_mb);
    fprintf(f, "rtvol %d %d %d %d %d %.9g %d %d %d %d\n", rt->volumes, rt->vol_steps, rt->vol_resolution, rt->fog_px, // v84
            rt->fog_slices, rt->fog_range, rt->dof, rt->dof_samples, rt->motion_blur, rt->mb_samples);
    {
        char params[1024];
        fog_settings_params(&r->fog, params, sizeof params);
        fprintf(f, "volfog %s\n", params); // v84
    }
    fprintf(f, "realtime3 %d %.9g %d\n", rt->nanite, rt->nanite_error, rt->final_percent); // v83: LOD hierarchy, final percentage
    fprintf(f, "realtime4 %.9g\n", rt->final_time); // v87: the final render's time limit
    fprintf(f, "cursor %.9g %.9g %.9g\n", s->cursor.x, s->cursor.y, s->cursor.z);
    fprintf(f, "cursorrot %.9g %.9g %.9g\n", s->cursor_rot.x, s->cursor_rot.y, s->cursor_rot.z);
    fprintf(f, "pivot %d %d %d\n", s->pivot_point, s->pivot_only_loc ? 1 : 0, s->orientation);
    if (s->auto_merge || s->auto_merge_split || s->auto_merge_dist != 0.001f)
        fprintf(f, "automerge %d %d %.9g\n", s->auto_merge ? 1 : 0, s->auto_merge_split ? 1 : 0, s->auto_merge_dist);
    fprintf(f, "snap %d %d %d %d %d %d %.9g\n", s->snap.on ? 1 : 0, s->snap.elements, s->snap.target, s->snap.align_rot ? 1 : 0,
            s->snap.backface ? 1 : 0, s->snap.self ? 1 : 0, s->snap.increment);
    if (s->sculpt) sculpt_settings_write(s->sculpt, f); // v34
    if (!s->use_gravity || s->gravity.x != 0.0f || s->gravity.y != 0.0f || s->gravity.z != -9.81f) // v36
        fprintf(f, "gravity %.9g %.9g %.9g %d\n", s->gravity.x, s->gravity.y, s->gravity.z, s->use_gravity ? 1 : 0);
    { // v35: retopology (target, settings, guides) when anything differs from a new scene
        const SceneRetopo* rt = &s->retopo;
        SceneRetopo def;
        scene_retopo_defaults(&def);
        bool same = !rt->target[0] && !rt->mesh[0] && !rt->guide_count && rt->all_visible == def.all_visible && rt->overlay == def.overlay && rt->offset == def.offset &&
                    rt->alpha == def.alpha && rt->project == def.project && rt->mirror_x == def.mirror_x &&
                    rt->auto_faces == def.auto_faces && rt->auto_adaptive == def.auto_adaptive &&
                    rt->auto_pure_quads == def.auto_pure_quads && rt->auto_sharp_angle == def.auto_sharp_angle &&
                    rt->auto_detect_sharp == def.auto_detect_sharp && rt->auto_keep_boundary == def.auto_keep_boundary &&
                    rt->auto_use_seams == def.auto_use_seams && rt->auto_use_materials == def.auto_use_materials &&
                    rt->auto_symmetry == def.auto_symmetry && rt->auto_curvature == def.auto_curvature &&
                    rt->auto_guide_strength == def.auto_guide_strength && rt->auto_smooth == def.auto_smooth;
        if (!same) {
            fprintf(f, "retopo %d %.9g %.9g %d %d %d %.9g %d %.9g %d %d %d %d %d %.9g %.9g %d %u %d\n", rt->overlay ? 1 : 0,
                    rt->offset, rt->alpha, rt->project ? 1 : 0, rt->mirror_x ? 1 : 0, rt->auto_faces, rt->auto_adaptive,
                    rt->auto_pure_quads ? 1 : 0, rt->auto_sharp_angle, rt->auto_detect_sharp ? 1 : 0,
                    rt->auto_keep_boundary ? 1 : 0, rt->auto_use_seams ? 1 : 0, rt->auto_use_materials ? 1 : 0,
                    rt->auto_symmetry, rt->auto_curvature, rt->auto_guide_strength, rt->auto_smooth, rt->guide_count,
                    rt->all_visible ? 1 : 0);
            char tname[TL_RETOPO_NAME_LEN];
            clean_name(tname, sizeof tname, rt->target);
            fprintf(f, "retopotarget %s\n", tname);
            if (rt->mesh[0]) { // v67: the retopo mesh (selecting it in the workspace edits it)
                clean_name(tname, sizeof tname, rt->mesh);
                fprintf(f, "retopomesh %s\n", tname);
            }
            for (uint32_t g = 0; g < rt->guide_count; g++) {
                fprintf(f, "rg %u", rt->guide_start[g + 1] - rt->guide_start[g]);
                for (uint32_t i = rt->guide_start[g]; i < rt->guide_start[g + 1]; i++)
                    fprintf(f, " %.9g %.9g %.9g", rt->guide_pts[i].x, rt->guide_pts[i].y, rt->guide_pts[i].z);
                fprintf(f, "\n");
            }
        }
    }
    fprintf(f, "timeline %d %d %d\n", s->use_preview ? 1 : 0, s->preview_start, s->preview_end);
    fprintf(f, "markers %d\n", s->marker_count);
    for (int i = 0; i < s->marker_count; i++) {
        char mname[TL_NAME_LEN];
        clean_name(mname, sizeof mname, s->markers[i].name);
        fprintf(f, "mk %d %d %s\n", s->markers[i].frame, s->markers[i].select ? 1 : 0, mname);
        if (s->markers[i].owner[0]) save_name_line(f, "mkown", s->markers[i].owner); // v72: a character's marker
        if (s->markers[i].camera[0]) save_name_line(f, "mkcam", s->markers[i].camera); // v94: a camera marker
    }
    if (s->keys_no_selonly || s->lock_frame_range || s->lock_markers) // v25, only when not the defaults (3rd: Lock Markers)
        fprintf(f, "tlopts %d %d %d\n", s->keys_no_selonly ? 1 : 0, s->lock_frame_range ? 1 : 0, s->lock_markers ? 1 : 0);
    if (s->chsets && s->chsets->count) { // v92: channel sets (channel_set.h)
        const ChannelSets* cs = s->chsets;
        fprintf(f, "chsets %d %d\n", cs->count, cs->active);
        for (int i = 0; i < cs->count; i++) {
            const ChannelSet* set = &cs->sets[i];
            char sname[TL_CHSET_NAME_LEN];
            clean_name(sname, sizeof sname, set->name);
            fprintf(f, "chset %d %d %s\n", set->kind, set->count, sname);
            for (int k = 0; k < set->count; k++) {
                fprintf(f, "ci %d\n", set->items[k].channel);
                save_name_line(f, "cio", set->items[k].object);
                save_name_line(f, "cib", set->items[k].bone);
                save_name_line(f, "cip", set->items[k].prop);
            }
        }
    }

    int* file_id = malloc(sizeof *file_id * (size_t)(s->mesh_cap > 0 ? s->mesh_cap : 1)); // slot -> index in the file
    if (!file_id) {
        set_err(tex_err, tex_err_cap, TR("Memória insuficiente."));
        return false;
    }
    int mesh_count = 0;
    uint8_t* evaluated = calloc((size_t)(s->mesh_cap > 0 ? s->mesh_cap : 1), 1); // curve evaluations: not saved
    for (int i = 0; i < s->object_count && evaluated; i++)
        if (s->objects[i].type == OBJ_CURVE && s->objects[i].mesh >= 0) evaluated[s->objects[i].mesh] = 1;
    for (int i = 0; i < s->mesh_cap; i++) file_id[i] = s->meshes[i].used && !(evaluated && evaluated[i]) ? mesh_count++ : -1;
    fprintf(f, "meshes %d\n", mesh_count);
    for (int i = 0; i < s->mesh_cap; i++) {
        const Mesh* m = &s->meshes[i];
        if (!m->used || file_id[i] < 0) continue;
        // A mesh in Edit Mode with shape keys: saved as leaving Edit Mode would leave it (the Basis and the keys)
        Mesh edited;
        bool flushed = m->sk && m->sk->edit_key >= 0;
        if (flushed) {
            mesh_copy(&edited, m);
            shapekeys_edit_end(&edited);
            m = &edited;
        }
        // A mesh only linked objects use, without overrides: an empty stub (the library gives it back on load)
        Mesh stub;
        bool stubbed = !flushed && pipeline_mesh_stub(s, i);
        if (stubbed) {
            mesh_reset(&stub);
            m = &stub;
        }
        fprintf(f, "mesh %u %u\n", m->vert_count, m->face_count);
        if (!write_mesh_geometry(f, m)) {
            if (flushed) mesh_free(&edited);
            free(file_id);
            set_err(tex_err, tex_err_cap, TR("Memória insuficiente."));
            return false;
        }
        // Vertex groups: the non-zero weights only, as vertex/weight pairs.
        fprintf(f, "vgroups %d %d\n", m->vgroup_count, m->vgroup_active);
        for (int g = 0; g < m->vgroup_count; g++) {
            char gname[TL_VGROUP_NAME_LEN];
            clean_name(gname, sizeof gname, m->vgroups[g].name);
            uint32_t nz = 0;
            for (uint32_t k = 0; k < m->vert_count; k++) nz += m->vgroups[g].w[k] > 0.0f ? 1 : 0;
            fprintf(f, "vg %u %s\nw", nz, gname);
            for (uint32_t k = 0; k < m->vert_count; k++)
                if (m->vgroups[g].w[k] > 0.0f) fprintf(f, " %u %.9g", k, m->vgroups[g].w[k]);
            fputc('\n', f);
        }
        // UV seams (vertex pairs) and pinned UVs (loop indices)
        fprintf(f, "seams %u\ns", mesh_seam_count(m));
        for (uint32_t e = 0; e < m->edge_count; e++)
            if (mesh_edge_seam(m, e)) fprintf(f, " %u %u", m->edges[e][0], m->edges[e][1]);
        uint32_t pins = 0;
        for (uint32_t l = 0; l < m->loop_count; l++) pins += m->lflag[l] & MESH_LOOP_UV_PIN ? 1 : 0;
        fprintf(f, "\npins %u\np", pins);
        for (uint32_t l = 0; l < m->loop_count; l++)
            if (m->lflag[l] & MESH_LOOP_UV_PIN) fprintf(f, " %u", l);
        fputc('\n', f);
        if (m->loose_count) { // v20: loose edges (vertex pairs)
            fprintf(f, "loose %u\nle", m->loose_count);
            for (uint32_t e = 0; e < m->loose_count; e++) fprintf(f, " %u %u", m->loose[e][0], m->loose[e][1]);
            fputc('\n', f);
        }
        if (mesh_pick_face_count(m, NULL)) { // faces assigned by hand to bones (mesh picking), by bone name
            fprintf(f, "pickfaces %d\n", m->pick_name_count);
            for (int k = 0; k < m->pick_name_count; k++) {
                char pname[TL_VGROUP_NAME_LEN];
                clean_name(pname, sizeof pname, m->pick_names[k]);
                uint32_t nf = 0;
                for (uint32_t fi = 0; fi < m->face_count; fi++) nf += m->face_pick[fi] == k + 1 ? 1 : 0;
                fprintf(f, "pn %u %s\npf", nf, pname);
                for (uint32_t fi = 0; fi < m->face_count; fi++)
                    if (m->face_pick[fi] == k + 1) fprintf(f, " %u", fi);
                fputc('\n', f);
            }
        }
        uint32_t nsmooth = mesh_smooth_face_count(m), nsharp = mesh_sharp_count(m);
        if (nsmooth || nsharp || m->auto_smooth) { // smooth shading: the faces (none, all or a digit each), sharp edges
            int mode = nsmooth == 0 ? 0 : nsmooth == m->face_count ? 1 : 2;
            fprintf(f, "shade %d %d %.9g %u\n", mode, m->auto_smooth ? 1 : 0, m->auto_smooth_angle * 180.0f / TL_PI, nsharp);
            if (mode == 2) {
                fputs("sf ", f);
                for (uint32_t fi = 0; fi < m->face_count; fi++) fputc(mesh_face_smooth(m, fi) ? '1' : '0', f);
                fputc('\n', f);
            }
            if (nsharp) {
                fputc('h', f);
                for (uint32_t e = 0; e < m->edge_count; e++)
                    if (mesh_edge_sharp(m, e)) fprintf(f, " %u %u", m->edges[e][0], m->edges[e][1]);
                fputc('\n', f);
            }
        }
        // v21: Weighted Normal, face strengths (a digit each, when any is not Medium), the UV map
        if (m->wn.on)
            fprintf(f, "wnormal %d %d %.9g %d %d\n", m->wn.mode, m->wn.weight, m->wn.thresh, m->wn.keep_sharp ? 1 : 0,
                    m->wn.face_influence ? 1 : 0);
        bool strengths = false;
        for (uint32_t fi = 0; fi < m->face_count && !strengths; fi++) strengths = mesh_face_strength(m, fi) != MESH_STRENGTH_MEDIUM;
        if (strengths) {
            fputs("fs ", f);
            for (uint32_t fi = 0; fi < m->face_count; fi++) fputc('0' + (int)mesh_face_strength(m, fi), f);
            fputc('\n', f);
        }
        if (m->no_uv || strcmp(mesh_uv_name(m), "UVMap") != 0) {
            char uname[TL_VGROUP_NAME_LEN];
            clean_name(uname, sizeof uname, mesh_uv_name(m));
            fprintf(f, "uvmap %d %s\n", m->no_uv ? 0 : 1, uname);
        }
        // v29: edge creases and bevel weights (vertex pairs with their value)
        for (int kind = 0; kind < 2; kind++) {
            uint32_t ne = 0;
            for (uint32_t e = 0; e < m->edge_count; e++)
                ne += (kind ? mesh_edge_bweight(m, e) : mesh_edge_crease(m, e)) != 0.0f;
            if (!ne) continue;
            fprintf(f, "%s %u\n", kind ? "ebweight" : "ecrease", ne);
            for (uint32_t e = 0; e < m->edge_count; e++) {
                float val = kind ? mesh_edge_bweight(m, e) : mesh_edge_crease(m, e);
                if (val != 0.0f) fprintf(f, " %u %u %.6g", m->edges[e][0], m->edges[e][1], val);
            }
            fputc('\n', f);
        }
        if (m->sk && m->sk->count) save_shapekeys(f, m); // v33
        sculpt_data_write(m, f);                           // v34
        mesh_attrs_write(f, m);                            // v48: named attributes ("mattr")
        if (flushed) mesh_free(&edited);
    }

    if (!s_engine) save_shader_groups(f, s); // v107
    fprintf(f, "materials %d\n", s->material_count);
    for (int i = 0; i < s->material_count; i++) save_material(f, &s->materials[i]);
    // v54: the World (world.h): its settings and name, then its tree as a material block
    {
        char wname[WORLD_NAME_LEN];
        clean_name(wname, sizeof wname, s->world.name[0] ? s->world.name : "World");
        fprintf(f, "world %d %d %d %s\n", s->world.sampling, s->world.map_resolution, s->world.tree ? 1 : 0, wname);
        if (s->world.tree) {
            Material wm;
            memset(&wm, 0, sizeof wm);
            snprintf(wm.name, sizeof wm.name, "%s", wname);
            wm.tree = s->world.tree;
            save_material(f, &wm);
        }
        storm_write(f, &s->world.storm); // v87
    }

    int* act_id = malloc(sizeof *act_id * (size_t)(s->action_cap > 0 ? s->action_cap : 1));
    int* graph_id = malloc(sizeof *graph_id * (size_t)(s->graph_cap > 0 ? s->graph_cap : 1));
    if (!act_id || !graph_id) {
        free(act_id);
        free(graph_id);
        free(file_id);
        set_err(tex_err, tex_err_cap, TR("Memória insuficiente."));
        return false;
    }
    save_actions(f, s, act_id);
    if (s->scene_anim_action >= 0 && s->scene_anim_action < s->action_cap && act_id[s->scene_anim_action] >= 0)
        fprintf(f, "sceneact %d\n", act_id[s->scene_anim_action]); // v94: the scene's own curves (animprop.h)
    save_layers(f, s);
    save_graphs(f, s, act_id, graph_id);

    int* arm_id = malloc(sizeof *arm_id * (size_t)(s->armature_cap > 0 ? s->armature_cap : 1));
    if (!arm_id) {
        free(file_id);
        set_err(tex_err, tex_err_cap, TR("Memória insuficiente."));
        return false;
    }
    int arm_count = 0;
    for (int i = 0; i < s->armature_cap; i++) arm_id[i] = s->armatures[i].used ? arm_count++ : -1;
    fprintf(f, "armatures %d\n", arm_count);
    for (int i = 0; i < s->armature_cap; i++) {
        const Armature* a = &s->armatures[i];
        if (!a->used) continue;
        fprintf(f, "armature %d %d %d %d %d %d %d\n", a->bone_count, a->active, a->rest_position ? 1 : 0, a->display,
                a->show_names ? 1 : 0, a->show_axes ? 1 : 0, a->in_front ? 1 : 0);
        fprintf(f, "collections %d %d %d\n", a->collection_count, a->collection_active, a->show_shapes ? 1 : 0);
        for (int c = 0; c < a->collection_count; c++) {
            fprintf(f, "bc %d\n", a->collections[c].visible ? 1 : 0);
            save_name_line(f, "bcn", a->collections[c].name);
            fprintf(f, "bcp %d %d\n", a->collections[c].panel_show ? 1 : 0, a->collections[c].panel_row); // v73
        }
        fprintf(f, "mirror %d %d %d\n", a->use_mirror_x ? 1 : 0, a->pose_mirror_x ? 1 : 0, a->pose_mirror_relative ? 1 : 0);
        if (a->mesh_pick) fprintf(f, "meshpick 1\n");
        rigphys_write_armature(f, a);
        if (a->autorig_rig || a->autorig_target[0]) {
            char tname[TL_BONE_NAME_LEN];
            clean_name(tname, sizeof tname, a->autorig_target);
            fprintf(f, "autorig %d %s\n", a->autorig_rig ? 1 : 0, tname);
        }
        save_picker(f, a);
        save_face_board(f, a);
        if (a->charmap) charmap_write_lines(f, a->charmap); // the character definition (AM1), only when it has one
        for (int b = 0; b < a->bone_count; b++) {
            const Bone* bone = &a->bones[b];
            char bname[TL_BONE_NAME_LEN];
            clean_name(bname, sizeof bname, bone->name);
            fprintf(f, "bone %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d %d %d %d %.9g %.9g %.9g %.9g %s\n", bone->parent,
                    bone->head.x, bone->head.y, bone->head.z, bone->tail.x, bone->tail.y, bone->tail.z, bone->roll,
                    bone->connected ? 1 : 0, bone->deform ? 1 : 0, bone->hide ? 1 : 0, bone->select ? 1 : 0,
                    bone->select_head ? 1 : 0, bone->select_tail ? 1 : 0, bone->env_dist, bone->rad_head,
                    bone->rad_tail, bone->env_weight, bname);
            fprintf(f, "pose %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", bone->loc.x, bone->loc.y, bone->loc.z,
                    bone->quat[0], bone->quat[1], bone->quat[2], bone->quat[3], bone->scale.x, bone->scale.y,
                    bone->scale.z);
            save_bone_rig(f, bone);
            if (bone->pick_bone[0]) save_name_line(f, "pick", bone->pick_bone);
            save_bone_bbone(f, bone);
            save_bone_autorig(f, bone);
            save_bone_shape(f, bone);
            save_bone_ik(f, bone);
            if (bone->inherit_scale || bone->hinge || bone->no_local_location || bone->relative_parent || bone->rot_order) // v87
                fprintf(f, "boneinh %d %d %d %d %d\n", bone->inherit_scale, bone->hinge, bone->no_local_location, bone->relative_parent,
                        bone->rot_order);
            if (bone->hide_select) fprintf(f, "bonesel 0\n"); // v101: Selectable off
            rigphys_write_bone(f, bone);
        }
    }

    // v32: curves
    int* curve_id = malloc(sizeof *curve_id * (size_t)(s->curve_cap > 0 ? s->curve_cap : 1));
    int curve_count = 0;
    for (int i = 0; i < s->curve_cap && curve_id; i++) curve_id[i] = s->curves[i].used ? curve_count++ : -1;
    fprintf(f, "curves %d\n", curve_id ? curve_count : 0);
    for (int i = 0; i < s->curve_cap && curve_id; i++)
        if (s->curves[i].used) curve_write_text(f, &s->curves[i]);
    // v37: hair (only when there is some: the block is optional)
    int* hair_id = malloc(sizeof *hair_id * (size_t)(s->hair_cap > 0 ? s->hair_cap : 1));
    int hair_count = 0;
    for (int i = 0; i < s->hair_cap && hair_id; i++) hair_id[i] = s->hairs[i].used ? hair_count++ : -1;
    if (hair_id && hair_count) {
        fprintf(f, "hairs %d\n", hair_count);
        for (int i = 0; i < s->hair_cap; i++)
            if (s->hairs[i].used) hair_write_text(f, &s->hairs[i]);
    }
    // v45: volume objects' data (only when there are some)
    int* vol_id = malloc(sizeof *vol_id * (size_t)(s->volume_cap > 0 ? s->volume_cap : 1));
    int vol_count = 0;
    for (int i = 0; i < s->volume_cap && vol_id; i++) vol_id[i] = s->volumes[i].used ? vol_count++ : -1;
    if (vol_id && vol_count) {
        fprintf(f, "volumes %d\n", vol_count);
        for (int i = 0; i < s->volume_cap; i++)
            if (s->volumes[i].used) volume_write_text(f, &s->volumes[i]);
    }
    // v106: Grease Pencil data (only when there is some) and the Draw Mode's settings
    int* gp_id = malloc(sizeof *gp_id * (size_t)(s->gpencil_cap > 0 ? s->gpencil_cap : 1));
    int gp_count = 0;
    for (int i = 0; i < s->gpencil_cap && gp_id; i++) gp_id[i] = s->gpencils[i].used ? gp_count++ : -1;
    if (gp_id && gp_count) {
        fprintf(f, "gpencils %d\n", gp_count);
        for (int i = 0; i < s->gpencil_cap; i++)
            if (s->gpencils[i].used) gp_data_write_text(f, &s->gpencils[i]);
    }
    if (s->gp_tool) {
        const GpToolSettings* t = s->gp_tool;
        fprintf(f, "gptool %d %.9g %.9g %d %d %.9g %d %d %d %d %.9g", t->tool, t->radius_px, t->strength,
                t->pressure_radius, t->pressure_strength, t->erase_radius_px, t->erase_mode, t->placement, t->plane,
                t->additive, t->spacing_px);
        // Onda 2's fields, then the eraser's "Active Layer", at the end of the line (gpencil_draw.h)
        fprintf(f, " %d %.9g %.9g %.9g %d %.9g %d %.9g %d", t->use_stabilizer, t->stabilizer_radius_px,
                t->stabilizer_factor, t->active_smooth, t->use_postprocess, t->post_smooth, t->post_smooth_steps, t->simplify_px,
                t->erase_active_only);
        const GpFillSettings* fl = &t->fill; // then the Fill tool's
        fprintf(f, " %.9g %d %.9g %.9g %d %d %d %d %d\n", fl->precision, fl->dilate_px, fl->thickness_px, fl->gap_px,
                fl->gap_mode, fl->collide, fl->show_aids, fl->layers, fl->simplify);
    }

    fprintf(f, "objects %d active %d\n", s->object_count, s->active);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        char name[TL_NAME_LEN];
        snprintf(name, sizeof name, "%s", o->name);
        for (char* c = name; *c; c++)
            if (*c == '\n' || *c == '\r') *c = ' ';
        fprintf(f,
                "o %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.6g %.6g %.6g %d %d %.9g %.9g %.6g %.6g %.6g %.9g %s\n",
                (int)o->type, o->mesh >= 0 && o->type != OBJ_CURVE ? file_id[o->mesh] : -1, o->loc.x, o->loc.y, o->loc.z, o->rot.x, o->rot.y,
                o->rot.z, o->scale.x, o->scale.y, o->scale.z, o->color[0], o->color[1], o->color[2], o->hide ? 0 : 1, // the own eye (v40)
                o->selected ? 1 : 0, o->cam_lens_mm, o->light_power_w, o->light_color[0], o->light_color[1],
                o->light_color[2], o->light_radius, name);
        // the first value is the shading of v5-v17 (an object's; v18 keeps it per face of the mesh): its majority
        const Mesh* om = o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
        int smooth = om && mesh_smooth_face_count(om) * 2 > om->face_count;
        fprintf(f, "slots %d %d %d", smooth, o->active_slot, o->slot_count);
        for (int k = 0; k < o->slot_count; k++) fprintf(f, " %d", o->mat_slots[k]);
        fputc('\n', f);
        if (o->type == OBJ_LIGHT)
            fprintf(f, "light %d %.9g %.9g %.9g %d %.9g %.9g\n", o->light_type, o->light_spot_size, o->light_spot_blend,
                    o->light_angle, o->light_shape, o->light_size, o->light_size_y);
        if (o->type == OBJ_ARMATURE)
            fprintf(f, "arm %d\n", o->armature >= 0 && o->armature < s->armature_cap ? arm_id[o->armature] : -1);
        if (o->type == OBJ_EMPTY) fprintf(f, "empty %.9g\n", o->empty_size);
        if (o->type == OBJ_CURVE)
            fprintf(f, "curve %d\n", curve_id && o->curve >= 0 && o->curve < s->curve_cap ? curve_id[o->curve] : -1);
        if (o->type == OBJ_HAIR)
            fprintf(f, "hair %d\n", hair_id && o->hair >= 0 && o->hair < s->hair_cap ? hair_id[o->hair] : -1);
        if (o->type == OBJ_VOLUME)
            fprintf(f, "volume %d\n", vol_id && o->volume >= 0 && o->volume < s->volume_cap ? vol_id[o->volume] : -1);
        if (o->type == OBJ_GPENCIL)
            fprintf(f, "gpencil %d\n", gp_id && o->gpencil >= 0 && o->gpencil < s->gpencil_cap ? gp_id[o->gpencil] : -1);
        // Parent (object index, type, inverse matrix, bone name) and the Armature modifier.
        char bone[TL_NAME_LEN];
        clean_name(bone, sizeof bone, o->parent_bone);
        fprintf(f, "parent %d %d", o->parent, o->parent_type);
        for (int k = 0; k < 16; k++) fprintf(f, " %.9g", o->parent_inv.m[k]);
        fprintf(f, " %s\n", bone);
        char mod_name[TL_NAME_LEN];
        clean_name(mod_name, sizeof mod_name, o->deform_name);
        fprintf(f, "modifier %d %d %s\n", o->deform_modifier ? 1 : 0, o->deform_armature, mod_name);
        if (o->deform_preserve_volume) fputs("modpv 1\n", f); // v87: the Armature modifier's Preserve Volume
        if (o->deform_preserve_volume && o->deform_dq_blend[0]) { // v92: its mix per vertex with the plain matrices (I20)
            char group[TL_VGROUP_NAME_LEN];
            clean_name(group, sizeof group, o->deform_dq_blend);
            fprintf(f, "moddqb %s\n", group);
        }
        if (o->cache_modifier) { // v17: the Mesh Sequence Cache
            clean_name(mod_name, sizeof mod_name, o->cache_name);
            fprintf(f, "meshcache %d %d %d %d %s\n", o->cache_on ? 1 : 0, o->cache_interpolate ? 1 : 0, o->cache_forward,
                    o->cache_up, mod_name);
            char cpath[TL_CACHE_PATH_LEN];
            clean_name(cpath, sizeof cpath, o->cache_path);
            char cstored[TL_CACHE_PATH_LEN + 8];
            io_path_store(cpath, cstored, sizeof cstored);
            fprintf(f, "cachepath %s\n", cstored); // UTF-8, the rest of the line
            clean_name(cpath, sizeof cpath, o->cache_object);
            fprintf(f, "cacheobj %s\n", cpath);
        }
        // v30: display, render visibility and the modifier stack
        if (o->display_type != DISPLAY_SOLID || o->hide_render) fprintf(f, "display %d %d\n", o->display_type, o->hide_render ? 1 : 0);
        int midx[TL_MOD_MAX_PER_OBJECT];
        int mn = mods_of_object(s, i, midx, TL_MOD_MAX_PER_OBJECT);
        if (mn) {
            fprintf(f, "mods %d\n", mn);
            for (int k = 0; k < mn; k++) {
                const Modifier* md = &s->mods.items[midx[k]];
                char mname[TL_MOD_NAME_LEN];
                clean_name(mname, sizeof mname, md->name);
                fprintf(f, "md %s %u %s\n", modifier_type_info(md->type)->id, md->flags, mname);
                char params[4096];
                modifier_params(md, params, sizeof params);
                fprintf(f, "mp %s\n", params);
            }
        }
        // v36: force field and collision (by Blender's names)
        if (o->field.type != FIELD_NONE) {
            char params[2048];
            phys_field_params(&o->field, params, sizeof params);
            fprintf(f, "pfield %s\n", params);
        }
        PhysCollision cdef;
        phys_collision_defaults(&cdef);
        if (memcmp(&cdef, &o->collision, sizeof cdef) != 0) {
            char params[1024];
            phys_collision_params(&o->collision, params, sizeof params);
            fprintf(f, "pcoll %s\n", params);
        }
        if (o->rigid.type != RB_NONE) { // v42
            char params[1024];
            rigid_body_params(&o->rigid, params, sizeof params);
            fprintf(f, "prigid %s\n", params);
        }
        if (o->smoke.emit || o->smoke.collide) { // v45
            char params[2048];
            smoke_object_params(&o->smoke, params, sizeof params);
            fprintf(f, "psmoke %s\n", params);
        }
        if (!light_settings_is_default(&o->lx)) { // v56
            char params[1024];
            light_settings_params(&o->lx, params, sizeof params);
            fprintf(f, "plight %s\n", params);
        }
        if (!light_volumetric_is_default(&o->lx.vol)) { // v84
            char params[512];
            light_volumetric_params(&o->lx.vol, params, sizeof params);
            fprintf(f, "plvol %s\n", params);
        }
        save_refs(f, o); // v71
        if (o->type == OBJ_CAMERA) { // v60
            char params[1024];
            camera_settings_write(&o->cam, params, sizeof params);
            fprintf(f, "pcamera %s\n", params);
            if (o->cam.focus_object[0]) fprintf(f, "pcamfocus %s\n", o->cam.focus_object);
            if (o->cam.focus_object[0] && o->cam.focus_bone[0]) fprintf(f, "pcamfocusb %s\n", o->cam.focus_bone); // its bone
        }
        if (o->is_shadow_catcher || o->is_holdout) fprintf(f, "prlayer %d %d\n", o->is_shadow_catcher, o->is_holdout); // v80
        {
            ObjectRain od;
            object_rain_default(&od);
            if (od.mode != o->rain.mode || od.dry_time != o->rain.dry_time || od.porosity != o->rain.porosity) // v87 (rain.h)
                fprintf(f, "orain %d %.9g %.9g\n", o->rain.mode, o->rain.dry_time, o->rain.porosity);
        }
        if (o->keyplane.on) // v104: the key's image plane
            fprintf(f, "okeyplane %d %d %d %.9g %d\t%s\n", o->keyplane.shading, o->keyplane.cast_shadow ? 1 : 0,
                    o->keyplane.receive_shadow ? 1 : 0, o->keyplane.distance, o->keyplane.layer, o->keyplane.mask);
        if (o->keyplane.on && (o->keyplane.pbr_dir[0] || o->keyplane.pbr_normal != 1.0f)) // v105: its PBR maps
            fprintf(f, "okpbr %.9g\t%s\n", o->keyplane.pbr_normal, o->keyplane.pbr_dir);
        if (o->keyplane_area[0]) fprintf(f, "okparea %s\n", o->keyplane_area); // v104: an area of a key plane
        // AnimGraph (its index in the file, on/off) and the action of each layer
        fprintf(f, "anim %d %d %d", o->anim_graph >= 0 && o->anim_graph < s->graph_cap ? graph_id[o->anim_graph] : -1,
                o->anim_graph_on ? 1 : 0, s->layer_count);
        for (int l = 0; l < s->layer_count; l++)
            fprintf(f, " %d", o->layer_action[l] >= 0 && o->layer_action[l] < s->action_cap ? act_id[o->layer_action[l]] : -1);
        fputc('\n', f);
    }
    save_rig(f, s, arm_id);
    save_images(f, s);
    save_particles(f, s);
    save_collections(f, s, hair_id);
    save_rigid(f, s); // v42
    save_lighting(f, s); // v56
    bool tex_ok = texio_save(f, s, path, tex_err, tex_err_cap); // v39
    destruction_save(f, s); // v43
    foliage_save(f, s);     // v43
    if (s->comp_tree || !s->use_compositing) { // v57
        fprintf(f, "compositing %d %d\n", s->use_compositing ? 1 : 0, s->comp_tree ? 1 : 0);
        if (s->comp_tree) save_tree(f, s->comp_tree);
    }
    seq_save_tlend(f, s, path); // v64: the sequencer, the movie's audio settings
    if (s->sim_tree) { // v76: the simulation nodes (simnodes.h)
        fprintf(f, "simnodes 1\n");
        save_tree(f, s->sim_tree);
    }
    pipeline_save_tlend(f, s, path); // v79: the linked files and the overrides of their objects
    tracking_save_tlend(f, s, path); // v80: the movie clips and their tracking, the render layers
    if (s->masks) mask_save_tlend(f, s->masks); // v81: the rotoscoping masks (the mattes go to "<file>.tlroto")
    if (s->crowd_tree) { // v86: the crowd nodes (crowd.h)
        fprintf(f, "crowdnodes 1\n");
        save_tree(f, s->crowd_tree);
    }
    save_nla(f, s, act_id); // v92, optional: the NLA tracks and strips (nla.h)
    if (s->sim_gpu_colliders) fprintf(f, "simgpucol 1\n"); // optional (no version bump): Scene.sim_gpu_colliders (S2)
    // Optional blocks at the very end, each written only when used. A reader that does not know one stops there and
    // opens the rest of the file as always, so these do not bump the version: new ones go after the last.
    for (int i = 0; i < s->mesh_cap; i++) { // I19: "meshskin <mesh>" + the mesh's skin layers and locked groups
        const Mesh* m = &s->meshes[i];
        if (!m->used || file_id[i] < 0 || !m->skl) continue;
        save_skin(f, m, file_id[i]); // nothing at all for a mesh with nothing to say
    }
    save_pose_interps(f, s); // I22
    save_shots(f, s);        // P4
    save_takes(f, s);        // I37
    for (int i = 0; i < s->curve_cap && curve_id; i++) { // I28: "curvetext <curve>" + the text of a 3D text curve
        if (!s->curves[i].used || curve_id[i] < 0 || !s->curves[i].text) continue;
        fprintf(f, "curvetext %d\n", curve_id[i]);
        text3d_write(f, s->curves[i].text);
    }
    save_pivots(f, s);       // MI31
    save_history(f, s, file_id); // MI29
    usd_link_write(f, s->usd_link); // P6
    for (int i = 0; i < geogroup_count(s); i++) { // M2a: "geogroup <name>" + the tree of a geometry node group
        const GeoGroup* g = &s->geo_groups->items[i];
        char name[GEO_GROUP_NAME_LEN];
        clean_name(name, sizeof name, g->name);
        fprintf(f, "geogroup %s\n", name);
        save_tree(f, g->tree);
    }
    for (int i = 0; s->geo_groups && i < s->geo_groups->bake_count; i++) { // M2b: "geobake <id>" + a baked geometry
        const GeoBake* bk = &s->geo_groups->bakes[i];
        bool used = false;
        for (int k = 0; k < s->mods.count && !used; k++)
            used = s->mods.items[k].type == MOD_GEOMETRY_NODES && s->mods.items[k].nodes.bake == bk->id;
        if (!used) continue; // a bake no modifier uses any more (kept for undo only)
        fprintf(f, "geobake %d\n", bk->id);
        geometry_write(f, bk->geo);
    }
    for (int i = 0; i < texgraph_count(s); i++) { // I33: "texgraph <size> <seed> <format> <name>" + the graph's tree
        const TexGraph* g = &s->tex_graphs->items[i];
        char name[TEXG_NAME_LEN];
        clean_name(name, sizeof name, g->name);
        fprintf(f, "texgraph %d %d %d %s\n", g->size, g->seed, g->format, name);
        save_tree(f, g->tree);
        if (g->view_size != 0) fprintf(f, "texgraphv %d\n", g->view_size); // the live images' viewport size (0: automatic)
    }
    save_modsel(f, s); // I26
    for (int i = 0; i < s->mesh_cap; i++) // I30: "slayers <mesh> ..." + the mesh's sculpt layers
        if (s->meshes[i].used && file_id[i] >= 0) sculpt_layers_write(&s->meshes[i], file_id[i], f);
    if (s->sculpt && (s->sculpt->paint_color[0] != 1.0f || s->sculpt->paint_color[1] != 1.0f || s->sculpt->paint_color[2] != 1.0f))
        fprintf(f, "polypaint %.9g %.9g %.9g\n", s->sculpt->paint_color[0], s->sculpt->paint_color[1], s->sculpt->paint_color[2]); // I31
    drawover_write(f, s->drawover); // AN-D: the 2D drawings over the view by frame, only when there are any (drawover.h)
    save_embeds(f, s); // v97: the embedded scenes
    mocap_refs_write(f, s->mocap_takes, path); // v98 (MC1): the mocap takes
    if (s_engine && s_engine->scene == s && !save_evalmeshes(f, s_engine)) { // v98 (Q19): the Rivora Engine export's
        free(file_id), free(evaluated), free(curve_id), free(hair_id), free(vol_id), free(arm_id), free(act_id), free(graph_id);
        free(gp_id);
        set_err(tex_err, tex_err_cap, TR("Memória insuficiente."));
        return false;
    }
    free(file_id);
    free(evaluated);
    free(curve_id);
    free(hair_id);
    free(vol_id);
    free(gp_id);
    free(arm_id);
    free(act_id);
    free(graph_id);
    fprintf(f, "end\n");
    return tex_ok;
}

// v97: the other scenes of the file after the live scene's "end" (scene_set.h). Each parked scene is a whole .tlend;
// its painted textures and masks' mattes go beside the file under "<file>.scene<uid>" (the sidecars' names).
static bool save_scene_set(FILE* f, const Scene* s, const View3D* v, const char* path, char* err, size_t err_cap) {
    const SceneSet* set = s->scenes;
    fprintf(f, "tlscenes %d %d %u\n", set->count, set->active, set->next_uid);
    for (int i = 0; i < set->count; i++) {
        char name[TL_SCENE_NAME_LEN];
        clean_name(name, sizeof name, set->slots[i].name);
        fprintf(f, "tlslot %u %u %s\n", set->slots[i].uid, set->slots[i].share, name);
    }
    for (int i = 0; i < set->count; i++) {
        const Scene* p = set->slots[i].parked;
        if (!p || i == set->active) continue;
        char sub[1200];
        snprintf(sub, sizeof sub, "%s.scene%u", path, set->slots[i].uid);
        fprintf(f, "tlscene %u\n", set->slots[i].uid);
        if (!save_doc(f, p, v, sub, err, err_cap)) return false;
        char merr[256] = "";
        if (!mask_save_mattes(p->masks, sub, merr, sizeof merr)) {
            snprintf(err, err_cap, "%s", merr);
            return false;
        }
    }
    fprintf(f, "tlscenes_end\n");
    return true;
}

// Reads one line of any length into *buf. Returns false at end of file. (fgets: fgetc locks the stream per
// character, seconds on files of millions of lines.)
static bool read_line(FILE* f, char** buf, size_t* cap) {
    if (!*buf) {
        *cap = 4096;
        *buf = malloc(*cap);
    }
    size_t len = 0;
    (*buf)[0] = '\0';
    for (;;) {
        if (!fgets(*buf + len, (int)(*cap - len > 0x7fffffff ? 0x7fffffff : *cap - len), f)) break;
        len += strlen(*buf + len);
        if (len && (*buf)[len - 1] == '\n') break;
        if (len + 1 < *cap) continue; // the last line, without a newline (or a NUL in the file)
        *cap *= 2;
        *buf = realloc(*buf, *cap);
    }
    bool any = len > 0;
    while (len && ((*buf)[len - 1] == '\n' || (*buf)[len - 1] == '\r')) len--;
    // \r inside a line (old files written with CRLF in the middle) is dropped as before
    size_t w = 0;
    for (size_t r = 0; r < len; r++)
        if ((*buf)[r] != '\r') (*buf)[w++] = (*buf)[r];
    (*buf)[w] = '\0';
    return any;
}

// --- Animation loading (v11), and the keys of v4-v10 turned into actions ---------------------------------------------

typedef struct LegacyKey {
    float frame;
    vec3 loc, rot, scale;
    float rot_w;
    int channels, interp;
} LegacyKey;

typedef struct LegacyBoneKeys {
    int arm;                       // armature slot
    char bone[TL_BONE_NAME_LEN];
    LegacyKey* keys;
    int count;
} LegacyBoneKeys;

// v4-v10 keys (a whole transform group per key) as curves of the object's base action.
static void legacy_to_action(Scene* s, int object, const char* bone, const LegacyKey* keys, int n) {
    if (n <= 0) return;
    Action* act = anim_object_action(s, object, 0, true);
    if (!act) return;
    int nch = bone && bone[0] ? 10 : 9;
    for (int k = 0; k < n; k++) {
        const LegacyKey* key = &keys[k];
        for (int ch = 0; ch < nch; ch++) {
            int group = ch < 3 ? KEY_LOC : (ch < 6 || ch == 9) ? KEY_ROT : KEY_SCALE;
            if (!(key->channels & group)) continue;
            float v = ch < 3 ? v3_get(key->loc, ch)
                      : ch < 6 ? v3_get(key->rot, ch - 3)
                      : ch < 9 ? v3_get(key->scale, ch - 6)
                               : key->rot_w;
            FCurve* c = action_ensure_curve(act, bone ? bone : "", ch, NULL);
            if (c) fcurve_insert_ex(c, key->frame, v, key->interp, KEYTYPE_KEYFRAME);
        }
    }
}

static bool read_legacy_key(const char* line, LegacyKey* key, bool bone) {
    memset(key, 0, sizeof *key);
    int n = sscanf(line, "kf %f %d %d %f %f %f %f %f %f %f %f %f %f", &key->frame, &key->channels, &key->interp, &key->loc.x,
                   &key->loc.y, &key->loc.z, &key->rot.x, &key->rot.y, &key->rot.z, &key->scale.x, &key->scale.y,
                   &key->scale.z, &key->rot_w);
    return n == (bone ? 13 : 12) && key->channels >= 1 && key->channels <= KEY_ALL && key->interp >= INTERP_BEZIER &&
           key->interp <= INTERP_CONSTANT;
}

// A line "<tag> <rest>": the rest (possibly empty) into out.
static bool read_name_line(FILE* f, char** line, size_t* cap, const char* tag, char* out, size_t out_cap) {
    if (!read_line(f, line, cap)) return false;
    size_t tl = strlen(tag);
    char after = (*line)[tl];
    if (strncmp(*line, tag, tl) != 0 || (after != ' ' && after != '\0')) return false;
    snprintf(out, out_cap, "%s", after ? *line + tl + 1 : "");
    return true;
}

// An optional line (v13+): when the next line starts with tag it is read into *line, otherwise the file stays where it
// was. New data goes in such lines so other additions to the format can sit next to them.
static bool read_optional_line(FILE* f, char** line, size_t* cap, const char* tag) {
    long pos = ftell(f);
    if (pos < 0) return false;
    if (read_line(f, line, cap)) {
        size_t tl = strlen(tag);
        char after = (*line)[tl];
        if (strncmp(*line, tag, tl) == 0 && (after == ' ' || after == '\0')) return true;
    }
    fseek(f, pos, SEEK_SET);
    return false;
}

static bool load_keys(FILE* f, char** line, size_t* cap, FCurve* c, int count) {
    if (count < 0 || count > 10000000) return false;
    if (count) {
        c->keys = calloc((size_t)count, sizeof *c->keys);
        if (!c->keys) return false;
        c->cap = count;
    }
    for (int k = 0; k < count; k++) {
        BezKey* b = &c->keys[k];
        int interp = 0, easing = 0, hl = 0, hr = 0, type = 0;
        if (!read_line(f, line, cap) ||
            sscanf(*line, "k %f %f %f %f %f %f %d %d %d %d %d %f %f %f", &b->frame, &b->value, &b->lx, &b->ly, &b->rx, &b->ry,
                   &interp, &easing, &hl, &hr, &type, &b->back, &b->amplitude, &b->period) != 14 ||
            interp < 0 || interp >= INTERP_COUNT || easing < 0 || easing >= EASE_COUNT || hl < 0 || hl >= HANDLE_COUNT ||
            hr < 0 || hr >= HANDLE_COUNT || type < 0 || type >= KEYTYPE_COUNT)
            return false;
        b->interp = (uint8_t)interp;
        b->easing = (uint8_t)easing;
        b->hl = (uint8_t)hl;
        b->hr = (uint8_t)hr;
        b->type = (uint8_t)type;
        c->count++;
    }
    // The handles as saved (an imported curve keeps Blender's, smoothed by its Continuous Acceleration); keys out of
    // order (an older or edited file) are sorted and their automatic handles recomputed
    bool sorted = true;
    for (int k = 1; k < c->count && sorted; k++) sorted = c->keys[k].frame > c->keys[k - 1].frame;
    if (!sorted) fcurve_sort(c);
    return true;
}

static bool load_actions(FILE* f, char** line, size_t* cap, Scene* s, int* act_of, int nact) {
    for (int i = 0; i < nact; i++) {
        int nc = 0, manual = 0, cyclic = 0, pose = 0, used = 0;
        float r0 = 0, r1 = 0;
        if (!read_line(f, line, cap) ||
            sscanf(*line, "action %d %d %f %f %d %d %n", &nc, &manual, &r0, &r1, &cyclic, &pose, &used) != 6 || nc < 0)
            return false;
        int slot = scene_add_action(s, *line + used);
        if (slot < 0) return false;
        act_of[i] = slot;
        Action* a = &s->actions[slot];
        snprintf(a->name, sizeof a->name, "%s", *line + used); // as saved (unique already)
        a->manual_range = manual != 0;
        a->range_start = r0;
        a->range_end = r1;
        a->cyclic = cyclic != 0;
        a->is_pose = pose != 0;
        for (int c = 0; c < nc; c++) {
            int ch = 0, count = 0, pre = 0, post = 0, flags = 0;
            float ns = 0, nsc = 1, nph = 0;
            char bone[TL_CURVE_BONE_LEN], prop[TL_CURVE_PROP_LEN];
            if (!read_line(f, line, cap) ||
                sscanf(*line, "fc %d %d %d %d %d %f %f %f", &ch, &count, &pre, &post, &flags, &ns, &nsc, &nph) != 8 || ch < 0 ||
                ch >= CH_COUNT || pre < 0 || pre >= EXTRAP_COUNT || post < 0 || post >= EXTRAP_COUNT)
                return false;
            if (!read_name_line(f, line, cap, "fb", bone, sizeof bone) || !read_name_line(f, line, cap, "fp", prop, sizeof prop))
                return false;
            FCurve* cu = action_ensure_curve(a, bone, ch, prop);
            if (!cu || cu->count) return false; // a duplicate curve
            cu->pre = (uint8_t)pre;
            cu->post = (uint8_t)post;
            cu->mute = (flags & 1) != 0;
            cu->lock = (flags & 2) != 0;
            cu->hide = (flags & 4) != 0;
            cu->noise_strength = ns;
            cu->noise_scale = nsc;
            cu->noise_phase = nph;
            if (!load_keys(f, line, cap, cu, count)) return false;
        }
        if (read_optional_line(f, line, cap, "athumb")) { // v72
            const char* b = *line + 7;
            size_t n = strlen(b), len = 0;
            while (n && (b[n - 1] == '\n' || b[n - 1] == '\r' || b[n - 1] == ' ')) n--;
            uint8_t* png = gltf_base64_decode(b, n, &len);
            if (png && len) action_set_thumb(a, png, (int)len);
            free(png);
        }
        if (read_optional_line(f, line, cap, "apose")) { // v90: the Pose Library's owner and role
            int role = 0, at = 0;
            if (sscanf(*line, "apose %d %n", &role, &at) >= 1) {
                a->pose_role = role >= 0 && role < POSE_ROLE_COUNT ? role : POSE_ROLE_ANIMATION;
                if (at > 0) {
                    snprintf(a->pose_owner, sizeof a->pose_owner, "%s", *line + at);
                    size_t n = strlen(a->pose_owner);
                    while (n && (a->pose_owner[n - 1] == '\n' || a->pose_owner[n - 1] == '\r')) a->pose_owner[--n] = '\0';
                }
            }
        }
    }
    return true;
}

static bool load_layers(FILE* f, char** line, size_t* cap, Scene* s) {
    int n = 0, active = 0;
    if (!read_line(f, line, cap) || sscanf(*line, "layers %d %d", &n, &active) != 2 || n < 1 || n > TL_MAX_ANIM_LAYERS)
        return false;
    anim_layers_free(s);
    memset(s->layers, 0, sizeof s->layers);
    s->layer_count = 0;
    for (int l = 0; l < n; l++) {
        AnimLayer* L = &s->layers[l];
        int mode = 0, rot = 0, sc = 0, mute = 0, solo = 0, lock = 0, ghost = 0, wkeys = 0, used = 0;
        if (!read_line(f, line, cap) ||
            sscanf(*line, "layer %d %d %d %d %d %d %d %f %f %f %f %d %n", &mode, &rot, &sc, &mute, &solo, &lock, &ghost,
                   &L->weight, &L->color[0], &L->color[1], &L->color[2], &wkeys, &used) != 12 ||
            mode < 0 || mode >= LAYER_MODE_COUNT)
            return false;
        snprintf(L->name, sizeof L->name, "%s", *line + used);
        L->mode = l == 0 ? LAYER_OVERRIDE : mode;
        L->rot_mode = rot == LAYER_ROT_QUATERNION ? LAYER_ROT_QUATERNION : LAYER_ROT_COMPONENT;
        L->scale_mode = sc == LAYER_SCALE_ADD ? LAYER_SCALE_ADD : LAYER_SCALE_MULTIPLY;
        L->mute = mute != 0;
        L->solo = solo != 0;
        L->lock = lock != 0;
        L->ghost = ghost != 0;
        fcurve_init(&L->weight_curve, "", CH_PROP, "weight");
        s->layer_count = l + 1;
        if (!load_keys(f, line, cap, &L->weight_curve, wkeys)) return false;
    }
    s->layer_active = active >= 0 && active < n ? active : 0;
    return true;
}

// The "nla" block (see save_nla); *line holds its first line. The objects are already loaded.
static bool load_nla(FILE* f, char** line, size_t* cap, Scene* s, const int* act_of, int nact) {
    int nt = 0;
    if (sscanf(*line, "nla %d", &nt) != 1 || nt < 0 || nt > 1000000) return false;
    for (int i = 0; i < nt; i++) {
        int object = -1, mute = 0, solo = 0, lock = 0, ns = 0, used = 0;
        if (!read_line(f, line, cap) || sscanf(*line, "nlat %d %d %d %d %d %n", &object, &mute, &solo, &lock, &ns, &used) != 5 ||
            ns < 0 || ns > 1000000)
            return false;
        // A track of an object the file doesn't have is read and dropped
        int ti = object >= 0 && object < s->object_count ? nla_track_add(s, object, used ? *line + used : "") : -1;
        if (ti >= 0) {
            NlaTrack* t = nla_track(s, ti);
            t->mute = mute != 0;
            t->solo = solo != 0;
            t->lock = lock != 0;
        }
        for (int k = 0; k < ns; k++) {
            NlaStrip st;
            int action = -1, smute = 0, rev = 0, uinf = 0, ikeys = 0, utime = 0, cyc = 0, tkeys = 0;
            nla_strip_init(&st, "");
            used = 0;
            if (!read_line(f, line, cap) ||
                sscanf(*line, "nlas %d %f %f %f %f %f %f %f %f %f %d %d %d %d %d %d %d %d %d %d %f %n", &action, &st.start, &st.end,
                       &st.act_start, &st.act_end, &st.scale, &st.repeat, &st.blend_in, &st.blend_out, &st.influence, &st.blend,
                       &st.extend, &smute, &rev, &uinf, &ikeys, &utime, &cyc, &tkeys, &st.enter, &st.sound_volume, &used) != 21 ||
                st.blend < 0 || st.blend >= NLA_BLEND_COUNT || st.extend < 0 || st.extend >= NLA_EXTEND_COUNT || st.enter < 0 ||
                st.enter >= NLA_ENTER_COUNT)
                return false;
            snprintf(st.name, sizeof st.name, "%s", used ? *line + used : "");
            st.action = action >= 0 && action < nact ? act_of[action] : -1;
            st.mute = smute != 0;
            st.reversed = rev != 0;
            st.use_influence = uinf != 0;
            st.use_time = utime != 0;
            st.time_cyclic = cyc != 0;
            if (!(st.scale > 0.0f)) st.scale = 1.0f;
            if (!(st.repeat > 0.0f)) st.repeat = 1.0f;
            if (!(st.end > st.start)) nla_strip_update_end(&st);
            bool ok = load_keys(f, line, cap, &st.influence_curve, ikeys) && load_keys(f, line, cap, &st.time_curve, tkeys);
            if (ok && read_optional_line(f, line, cap, "nlam")) {
                used = 0;
                ok = sscanf(*line, "nlam %f %f %f %n", &st.match_offset[0], &st.match_offset[1], &st.match_offset[2], &used) == 3;
                if (ok) snprintf(st.match_bone, sizeof st.match_bone, "%s", used ? *line + used : "");
            }
            if (ok && read_optional_line(f, line, cap, "nlasnd"))
                snprintf(st.sound, sizeof st.sound, "%s", strlen(*line) > 7 ? *line + 7 : "");
            if (!ok) {
                nla_strip_free(&st);
                return false;
            }
            if (ti < 0 || nla_strip_insert(s, ti, &st) < 0) nla_strip_free(&st); // overlapping strips of a damaged file
        }
    }
    return true;
}

static bool load_graphs(FILE* f, char** line, size_t* cap, Scene* s, const int* act_of, int nact, int* graph_of, int ng) {
#define ACT_OF(a) ((a) >= 0 && (a) < nact ? act_of[(a)] : -1)
    for (int gi = 0; gi < ng; gi++) {
        int nn = 0, nl = 0, np = 0, active = -1, used = 0;
        float vx = 0, vy = 0, zoom = 1;
        if (!read_line(f, line, cap) ||
            sscanf(*line, "graph %d %d %d %d %f %f %f %n", &nn, &nl, &np, &active, &vx, &vy, &zoom, &used) != 7 || nn < 0 ||
            nn > AG_MAX_NODES || nl < 0 || nl > AG_MAX_LINKS || np < 0 || np > AG_MAX_PARAMS)
            return false;
        char name[AG_GRAPH_NAME_LEN];
        snprintf(name, sizeof name, "%s", *line + used);
        int slot = scene_add_graph(s, name);
        if (slot < 0) return false;
        graph_of[gi] = slot;
        AnimGraph* g = &s->graphs[slot];
        animgraph_init(g, name);
        g->view_x = vx;
        g->view_y = vy;
        g->zoom = zoom > 0.05f && zoom < 20.0f ? zoom : 1.0f;
        for (int p = 0; p < np; p++) {
            AgParam* par = &g->params[p];
            if (!read_line(f, line, cap) ||
                sscanf(*line, "gp %d %f %f %f %d %d %f", &par->type, &par->value, &par->min, &par->max, &par->key_up,
                       &par->key_down, &par->rate) != 7 ||
                par->type < 0 || par->type >= AGP_TYPE_COUNT)
                return false;
            if (!read_name_line(f, line, cap, "gpn", par->name, sizeof par->name)) return false;
            g->param_count = p + 1;
        }
        for (int i = 0; i < nn; i++) {
            AgNode* nd = &g->nodes[i];
            memset(nd, 0, sizeof *nd);
            char idname[64] = "";
            int action = -1, nin = 0, ns = 0;
            if (!read_line(f, line, cap) ||
                sscanf(*line, "gn %63s %f %f %d %d %d %d %d %f %f %f %f %f %f %f %f %d %d", idname, &nd->x, &nd->y, &action,
                       &nd->ival[0], &nd->ival[1], &nd->ival[2], &nd->ival[3], &nd->fval[0], &nd->fval[1], &nd->fval[2],
                       &nd->fval[3], &nd->fval[4], &nd->fval[5], &nd->fval[6], &nd->fval[7], &nin, &ns) != 18)
                return false;
            const AgNodeDef* d = ag_node_def_by_idname(idname);
            if (!d || nin < 0 || nin > AG_MAX_IN || ns < 0 || ns > AG_MAX_SAMPLES) return false;
            nd->type = d->type;
            nd->action = ACT_OF(action);
            nd->nin = nin;
            nd->sample_count = ns;
            if (!read_line(f, line, cap) || strncmp(*line, "gi", 2) != 0) return false;
            char* p = *line + 2;
            for (int k = 0; k < AG_MAX_IN; k++) {
                char* end = NULL;
                nd->in[k] = strtof(p, &end);
                if (end == p) return false;
                p = end;
            }
            for (int k = 0; k < AG_MAX_SAMPLES; k++) nd->sample_action[k] = -1;
            for (int k = 0; k < ns; k++) {
                int sa = -1;
                if (!read_line(f, line, cap) ||
                    sscanf(*line, "gs %d %f %f", &sa, &nd->sample_pos[k][0], &nd->sample_pos[k][1]) != 3)
                    return false;
                nd->sample_action[k] = ACT_OF(sa);
            }
            if (!read_name_line(f, line, cap, "gl", nd->label, sizeof nd->label) ||
                !read_name_line(f, line, cap, "g1", nd->bone, sizeof nd->bone) ||
                !read_name_line(f, line, cap, "g2", nd->bone2, sizeof nd->bone2) ||
                !read_name_line(f, line, cap, "g3", nd->bone3, sizeof nd->bone3))
                return false;
            g->node_count = i + 1;
        }
        for (int i = 0; i < nl; i++) {
            int a = 0, b = 0, sock = 0;
            if (!read_line(f, line, cap) || sscanf(*line, "gk %d %d %d", &a, &b, &sock) != 3) return false;
            if (a < 0 || a >= nn || b < 0 || b >= nn || sock < 0 || sock >= AG_MAX_IN) continue;
            AgLink l = { (int16_t)a, (int16_t)b, (int16_t)sock };
            g->links[g->link_count++] = l;
        }
        for (;;) { // state machines, until "gend"
            if (!read_line(f, line, cap)) return false;
            if (strcmp(*line, "gend") == 0) break;
            int slot_m = 0, nst = 0, entry = 0, nt = 0;
            float smx = 0, smy = 0, smz = 1;
            if (sscanf(*line, "gsm %d %d %d %d %f %f %f", &slot_m, &nst, &entry, &nt, &smx, &smy, &smz) != 7 || slot_m < 0 ||
                slot_m >= AG_MAX_SM || nst < 0 || nst > AG_MAX_STATES || nt < 0 || nt > AG_MAX_TRANS)
                return false;
            AgStateMachine* m = &g->sms[slot_m];
            memset(m, 0, sizeof *m);
            m->used = true;
            m->active_state = m->active_trans = -1;
            m->view_x = smx;
            m->view_y = smy;
            m->zoom = smz > 0.05f && smz < 20.0f ? smz : 1.0f;
            if (!read_name_line(f, line, cap, "gsmn", m->name, sizeof m->name)) return false;
            for (int st = 0; st < nst; st++) {
                AgState* S = &m->states[st];
                if (!read_line(f, line, cap) || sscanf(*line, "gst %f %f %f", &S->x, &S->y, &S->speed) != 3) return false;
                if (!read_name_line(f, line, cap, "gstn", S->name, sizeof S->name)) return false;
            }
            m->state_count = nst;
            m->entry = entry >= 0 && entry < nst ? entry : 0;
            for (int t = 0; t < nt; t++) {
                AgTransition* tr = &m->trans[t];
                int ue = 0, intr = 0, nc = 0, used2 = 0;
                if (!read_line(f, line, cap) ||
                    sscanf(*line, "gtr %d %d %f %d %d %f %d %d %n", &tr->from, &tr->to, &tr->duration, &tr->blend, &ue,
                           &tr->exit_time, &intr, &nc, &used2) != 8 ||
                    nc < 0 || nc > AG_MAX_CONDS || tr->to < 0 || tr->to >= nst || tr->from >= nst || tr->from < -1)
                    return false;
                tr->use_exit_time = ue != 0;
                tr->interruptible = intr != 0;
                tr->blend = tr->blend >= 0 && tr->blend < AGB_COUNT ? tr->blend : AGB_LINEAR;
                const char* q = *line + used2;
                for (int c = 0; c < nc; c++) {
                    int n2 = 0;
                    if (sscanf(q, "%d %d %f %n", &tr->conds[c].param, &tr->conds[c].op, &tr->conds[c].value, &n2) != 3)
                        return false;
                    q += n2;
                }
                tr->cond_count = nc;
            }
            m->trans_count = nt;
        }
        g->active = active >= 0 && active < g->node_count ? active : -1;
        for (int i = 0; i < g->node_count; i++) // a state machine node keeps one input per state
            if (g->nodes[i].type == AGN_STATE_MACHINE) {
                AgStateMachine* m = animgraph_node_sm(g, i);
                g->nodes[i].nin = m ? m->state_count : 0;
            }
    }
#undef ACT_OF
    return true;
}

static bool load_con(FILE* f, char** line, size_t* cap, BoneConstraint* k) {
    memset(k, 0, sizeof *k);
    int en = 0, tail = 0, str = 0, ax[3], inv[3], off = 0;
    if (!read_line(f, line, cap) ||
        sscanf(*line, "con %d %d %f %f %f %d %d %d %d %d %d %d %d %d %d %d %f %f %f %f %f %f %d %f", &k->type, &en,
               &k->influence, &k->head_tail, &k->pole_angle, &k->chain, &k->iterations, &tail, &str, &ax[0], &ax[1], &ax[2],
               &inv[0], &inv[1], &inv[2], &off, &k->min[0], &k->min[1], &k->min[2], &k->max[0], &k->max[1], &k->max[2],
               &k->track, &k->volume) != 24 ||
        k->type <= CON_NONE || k->type >= CON_COUNT)
        return false;
    k->enabled = en != 0;
    k->use_tail = tail != 0;
    k->stretch = str != 0;
    k->offset = off != 0;
    for (int a = 0; a < 3; a++) {
        k->axis[a] = ax[a] != 0;
        k->invert[a] = inv[a] != 0;
    }
    if (!read_name_line(f, line, cap, "ct", k->target, sizeof k->target) ||
        !read_name_line(f, line, cap, "cp", k->pole, sizeof k->pole) || !read_name_line(f, line, cap, "cn", k->name, sizeof k->name))
        return false;
    // v26: the IK solver ("cik"); an IK constraint without the line is from an older file and keeps the FABRIK
    k->ik_use_location = true;
    k->ik_weight = k->ik_orient_weight = 1.0f;
    if (read_optional_line(f, line, cap, "cik")) {
        int solver = 0, loc = 1, rot = 0;
        if (sscanf(*line, "cik %d %d %d %f %f", &solver, &loc, &rot, &k->ik_weight, &k->ik_orient_weight) != 5) return false;
        k->ik_solver = (uint8_t)(solver == IK_SOLVER_FABRIK ? IK_SOLVER_FABRIK : IK_SOLVER_STANDARD);
        k->ik_use_location = loc != 0;
        k->ik_use_rotation = rot != 0;
    } else if (k->type == CON_IK) {
        k->ik_solver = IK_SOLVER_FABRIK;
    }
    // Before v14 every constraint worked in the armature's space (limits in the channels' space); a v14 file sets
    // the spaces and the newer types' data in its "rig" block.
    bool limit = k->type == CON_LIMIT_LOCATION || k->type == CON_LIMIT_ROTATION || k->type == CON_LIMIT_SCALE;
    k->owner_space = limit ? CON_SPACE_LOCAL : CON_SPACE_POSE;
    k->target_space = CON_SPACE_POSE;
    k->limit_transform = limit; // Affect Transform (a v14+ file's "rig" block may turn it off, v102)
    if (k->type == CON_CHILD_OF) {
        k->childof.channels = CHILDOF_ALL;
        k->childof.inverse = mat4_identity();
    }
    return true;
}

static bool load_bone_rig(FILE* f, char** line, size_t* cap, Bone* b) {
    int l[9], color = 0, shape = 0, wire = 0, ncon = 0;
    unsigned coll = 0;
    if (!read_line(f, line, cap) ||
        sscanf(*line, "rig %d %d %d %d %d %d %d %d %d %d %d %f %d %u %d", &l[0], &l[1], &l[2], &l[3], &l[4], &l[5], &l[6], &l[7],
               &l[8], &color, &shape, &b->shape_scale, &wire, &coll, &ncon) != 15 ||
        ncon < 0 || ncon > TL_BONE_MAX_CONSTRAINTS)
        return false;
    for (int k = 0; k < 3; k++) {
        b->lock_loc[k] = l[k] != 0;
        b->lock_rot[k] = l[3 + k] != 0;
        b->lock_scale[k] = l[6 + k] != 0;
    }
    b->color = color >= 0 && color < TL_BONE_COLORS ? color : 0;
    b->shape = shape >= 0 && shape < BSHAPE_COUNT ? shape : 0;
    b->shape_wire = wire != 0;
    b->collections = coll;
    for (int c = 0; c < ncon; c++) {
        if (!load_con(f, line, cap, &b->cons[c])) return false;
        b->con_count = c + 1;
    }
    return true;
}

// v87: the optional "cxb" line of save_con_ext. False on a broken line.
static bool load_con_blender(FILE* f, char** line, size_t* cap, BoneConstraint* k) {
    if (!read_optional_line(f, line, cap, "cxb")) return true;
    int v[10];
    float x[5];
    if (sscanf(*line, "cxb %d %d %f %d %d %d %d %f %d %d %d %d %f %f %f", &v[0], &v[1], &x[0], &v[2], &v[3], &v[4], &v[5], &x[1],
               &v[6], &v[7], &v[8], &v[9], &x[2], &x[3], &x[4]) != 15)
        return false;
    k->euler_order = (uint8_t)(v[0] >= 0 && v[0] < 7 ? v[0] : 0);
    k->mix = (uint8_t)(v[1] >= 0 && v[1] < 7 ? v[1] : 0);
    k->power = x[0];
    k->uniform = v[2] != 0, k->scale_add = v[3] != 0, k->wrap_limit = v[4] != 0, k->remove_shear = v[5] != 0;
    k->rest_length = x[1];
    k->stretch_keep = (uint8_t)(v[6] >= 0 && v[6] <= 2 ? v[6] : 0);
    k->volume_mode = (uint8_t)(v[7] >= 0 && v[7] <= 3 ? v[7] : 0);
    k->bulge_min_on = v[8] != 0, k->bulge_max_on = v[9] != 0;
    k->bulge_min = x[2], k->bulge_max = x[3], k->bulge_smooth = x[4];
    return true;
}

static bool load_con_ext_body(FILE* f, char** line, size_t* cap, BoneConstraint* k);

static bool load_con_ext(FILE* f, char** line, size_t* cap, BoneConstraint* k) {
    if (!load_con_ext_body(f, line, cap, k) || !load_con_blender(f, line, cap, k)) return false;
    if (read_optional_line(f, line, cap, "cxu")) {
        int u = 0, x = 0;
        if (sscanf(*line, "cxu %d %d", &u, &x) != 2) return false;
        k->ui_flag = (uint8_t)u;
        k->ui_expand = (uint16_t)x;
    }
    bool limit = k->type == CON_LIMIT_LOCATION || k->type == CON_LIMIT_ROTATION || k->type == CON_LIMIT_SCALE;
    k->limit_transform = limit; // v102: on unless "cxlim 0" (files before it: on, Tlender's default)
    if (read_optional_line(f, line, cap, "cxlim")) {
        int on = 1;
        if (sscanf(*line, "cxlim %d", &on) != 1) return false;
        k->limit_transform = limit && on != 0;
    }
    if (read_optional_line(f, line, cap, "cxs")) {
        snprintf(k->space_obj, sizeof k->space_obj, "%s", (*line)[3] ? *line + 4 : "");
        if (!read_name_line(f, line, cap, "cxsb", k->space_bone, sizeof k->space_bone)) return false;
    }
    return true;
}

static bool load_con_ext_body(FILE* f, char** line, size_t* cap, BoneConstraint* k) {
    int os = 0, ts = 0;
    if (!read_line(f, line, cap) || sscanf(*line, "cx %d %d", &os, &ts) != 2 || os < 0 || os >= CON_SPACE_COUNT || ts < 0 ||
        ts >= CON_SPACE_COUNT || !read_name_line(f, line, cap, "cxt", k->target_obj, sizeof k->target_obj))
        return false;
    k->owner_space = (uint8_t)os;
    k->target_space = (uint8_t)ts;
    switch (k->type) {
    case CON_CHILD_OF: {
        unsigned ch = 0;
        int set = 0, used = 0;
        if (!read_line(f, line, cap) || sscanf(*line, "cxc %u %d %n", &ch, &set, &used) != 2) return false;
        const char* q = *line + used;
        for (int i = 0; i < 16; i++) {
            char* end = NULL;
            k->childof.inverse.m[i] = strtof(q, &end);
            if (end == q) return false;
            q = end;
        }
        k->childof.channels = (uint16_t)(ch & CHILDOF_ALL);
        k->childof.set_inverse = set != 0;
        return true;
    }
    case CON_TRANSFORMATION:
    case CON_TRACK_TO:
    case CON_LOCKED_TRACK: {
        int v[9], used = 0;
        if (!read_line(f, line, cap) ||
            sscanf(*line, "cxx %d %d %d %d %d %d %d %d %d %n", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8],
                   &used) != 9)
            return false;
        k->xform.from = (uint8_t)(v[0] % 3);
        k->xform.to = (uint8_t)(v[1] % 3);
        for (int i = 0; i < 3; i++) k->xform.map[i] = (uint8_t)(v[2 + i] % 3);
        k->xform.extrapolate = v[5] != 0;
        k->xform.mix = (uint8_t)(v[6] >= 0 && v[6] < MIX_COUNT ? v[6] : MIX_ADD);
        k->xform.up = (uint8_t)(v[7] % 3);
        k->xform.target_z = v[8] != 0;
        const char* q = *line + used;
        for (int i = 0; i < 3; i++) {
            float* dst[4] = { &k->xform.from_min[i], &k->xform.from_max[i], &k->xform.to_min[i], &k->xform.to_max[i] };
            for (int j = 0; j < 4; j++) {
                char* end = NULL;
                *dst[j] = strtof(q, &end);
                if (end == q) return false;
                q = end;
            }
        }
        return true;
    }
    case CON_LIMIT_DISTANCE: {
        int mode = 0;
        if (!read_line(f, line, cap) || sscanf(*line, "cxl %f %d", &k->dist.distance, &mode) != 2) return false;
        k->dist.mode = (uint8_t)(mode >= 0 && mode <= LIMITDIST_ON_SURFACE ? mode : 0);
        return true;
    }
    case CON_MAINTAIN_VOLUME: {
        int ax = 1, mode = 0;
        if (!read_line(f, line, cap) || sscanf(*line, "cxv %d %d", &ax, &mode) != 2) return false;
        k->vol.free_axis = (uint8_t)(ax >= 0 && ax < 3 ? ax : 1);
        k->vol.mode = (uint8_t)(mode >= 0 && mode <= VOLUME_SINGLE_AXIS ? mode : 0);
        return true;
    }
    case CON_ACTION: {
        int ch = 0, mix = 0;
        if (!read_line(f, line, cap) ||
            sscanf(*line, "cxa %d %d %f %f %f %f", &ch, &mix, &k->act.min, &k->act.max, &k->act.frame_start, &k->act.frame_end) != 6 ||
            !read_name_line(f, line, cap, "cxan", k->act.action, sizeof k->act.action))
            return false;
        k->act.channel = (uint8_t)(ch >= 0 && ch < CONCH_COUNT ? ch : 0);
        k->act.mix = (uint8_t)(mix >= 0 && mix < ACTMIX_COUNT ? mix : ACTMIX_BEFORE_SPLIT);
        return true;
    }
    case CON_CAMERA_SOLVER: {
        int active = 1;
        if (!read_line(f, line, cap) || sscanf(*line, "cxsv %d", &active) != 1 ||
            !read_name_line(f, line, cap, "cxsvc", k->solver.clip, sizeof k->solver.clip))
            return false;
        k->solver.active_clip = active != 0;
        return true;
    }
    case CON_ARMATURE:
    case CON_SPLINE_IK: {
        int y = 0, xz = 0, even = 0, rot = 0, used = 0;
        if (!read_line(f, line, cap) || sscanf(*line, "cxs %d %d %d %d %n", &y, &xz, &even, &rot, &used) != 4) return false;
        const char* q = *line + used;
        for (int i = 0; i < TL_CON_LIST_MAX; i++) {
            char* end = NULL;
            k->list.weight[i] = strtof(q, &end);
            if (end == q) return false;
            q = end;
        }
        k->list.y_scale = (uint8_t)(y >= 0 && y <= SPLINE_Y_BONE_ORIGINAL ? y : SPLINE_Y_FIT_CURVE);
        k->list.xz_scale = (uint8_t)(xz >= 0 && xz <= SPLINE_XZ_VOLUME ? xz : 0);
        k->list.even = even != 0;
        k->list.use_ctrl_rot = rot != 0;
        char names[TL_CON_LIST_LEN];
        if (!read_name_line(f, line, cap, "cxsn", names, sizeof names)) return false;
        for (char* p = names; *p; p++)
            if (*p == '|') *p = '\n';
        memcpy(k->list.names, names, sizeof names);
        return true;
    }
    default: return true;
    }
}

// The "rig" block (v14), after the objects. Object indices are the file's.
static bool load_rig(FILE* f, char** line, size_t* cap, Scene* s, const int* arm_of, int arm_count) {
    int np = 0, nd = 0, noc = 0, nbc = 0;
    if (sscanf(*line, "rig %d %d %d %d", &np, &nd, &noc, &nbc) != 4 || np < 0 || nd < 0 || noc < 0 || nbc < 0) return false;
    RigData* r = &s->rig;
    int no = s->object_count;
    if (np) {
        r->props = calloc((size_t)np, sizeof *r->props);
        if (!r->props) return false;
        r->prop_cap = np;
    }
    for (int i = 0; i < np; i++) {
        CustomProp* p = &r->props[r->prop_count];
        if (!read_line(f, line, cap) || sscanf(*line, "pr %d %d %f %f %f %f %f %f", &p->object, &p->type, &p->value, &p->def,
                                               &p->min, &p->max, &p->soft_min, &p->soft_max) != 8 ||
            !read_name_line(f, line, cap, "prb", p->bone, sizeof p->bone) ||
            !read_name_line(f, line, cap, "prn", p->name, sizeof p->name) ||
            !read_name_line(f, line, cap, "prd", p->desc, sizeof p->desc))
            return false;
        uint8_t* pending = NULL;
        uint32_t pending_len = 0;
        if (read_optional_line(f, line, cap, "prx")) { // texts, arrays, groups... of a .blend
            int sub = 0, pf = 0, idf = 0, idc = 0, ll = 0;
            unsigned dl = 0;
            double ex = 0;
            if (sscanf(*line, "prx %d %d %d %d %d %lf %u", &sub, &pf, &idf, &idc, &ll, &ex, &dl) != 7 ||
                !read_name_line(f, line, cap, "prg", p->group, sizeof p->group))
                return false;
            p->sub = (uint8_t)sub;
            p->pflags = (uint8_t)pf;
            p->sub_ui = (uint8_t)(pf >> 8);
            p->idflag = (uint16_t)idf;
            p->idcode = (uint16_t)idc;
            p->list_len = ll < 0 ? 0 : ll;
            p->exact = ex;
            if (dl) {
                if (!read_line(f, line, cap) || strncmp(*line, "prh ", 4) != 0 || strlen(*line + 4) < (size_t)dl * 2) return false;
                uint8_t* bytes = malloc(dl);
                if (!bytes) return false;
                const char* h = *line + 4;
                for (unsigned k = 0; k < dl; k++) {
                    unsigned v = 0;
                    sscanf(h + 2 * k, "%2x", &v);
                    bytes[k] = (uint8_t)v;
                }
                pending = bytes;
                pending_len = dl;
            }
        }
        if (read_optional_line(f, line, cap, "prs")) {
            int prec = 0;
            if (sscanf(*line, "prs %f %d", &p->step, &prec) != 2) return false;
            p->precision = (uint8_t)prec;
        }
        if (p->type < 0 || p->type >= PROP_TYPE_COUNT) p->type = PROP_FLOAT;
        bool owner_ok = (p->object >= 0 && p->object < no) || p->object == TL_OWNER_SCENE;
        if (owner_ok) r->prop_count++; // a bad owner is dropped
        if (pending) {
            p->data_len = 0;
            bool ok = !owner_ok || rig_prop_set_data(s, r->prop_count - 1, pending, pending_len);
            free(pending);
            if (!ok) return false;
        }
    }
    if (nd) {
        r->drivers = calloc((size_t)nd, sizeof *r->drivers);
        if (!r->drivers) return false;
        r->driver_cap = nd;
    }
    for (int i = 0; i < nd; i++) {
        Driver* d = &r->drivers[r->driver_count];
        int en = 1, uc = 0, nv = 0, nk = 0, pre = 0, post = 0;
        memset(d, 0, sizeof *d);
        if (!read_line(f, line, cap) ||
            sscanf(*line, "dr %d %d %d %d %d %d %d %d %d", &d->object, &d->channel, &d->type, &en, &uc, &nv, &nk, &pre, &post) != 9 ||
            nv < 0 || nv > TL_DRIVER_VARS || d->channel < 0 || d->channel >= CH_COUNT ||
            !read_name_line(f, line, cap, "drb", d->bone, sizeof d->bone) ||
            !read_name_line(f, line, cap, "drp", d->prop, sizeof d->prop) ||
            !read_name_line(f, line, cap, "dre", d->expr, sizeof d->expr))
            return false;
        fcurve_init(&d->curve, "", CH_LOC_X, NULL);
        // the extrapolation before the keys: their automatic handles are recomputed with it (flat ends only when constant)
        d->curve.pre = (uint8_t)(pre >= 0 && pre < EXTRAP_COUNT ? pre : 0);
        d->curve.post = (uint8_t)(post >= 0 && post < EXTRAP_COUNT ? post : 0);
        if (!load_keys(f, line, cap, &d->curve, nk)) return false;
        d->enabled = en != 0;
        d->use_curve = uc != 0;
        if (d->type < 0 || d->type >= DRIVER_TYPE_COUNT) d->type = DRIVER_SUM;
        for (int v = 0; v < nv; v++) {
            DriverVar* var = &d->vars[v];
            int t0[4], t1[4];
            if (!read_line(f, line, cap) ||
                sscanf(*line, "dv %d %d %d %d %d %d %d %d %d %d", &var->type, &var->rot_mode, &t0[0], &t0[1], &t0[2], &t0[3],
                       &t1[0], &t1[1], &t1[2], &t1[3]) != 10 ||
                !read_name_line(f, line, cap, "dvn", var->name, sizeof var->name))
                return false;
            int* tv[2] = { t0, t1 };
            for (int t = 0; t < 2; t++) {
                DriverTarget* tg = &var->t[t];
                tg->object = (tv[t][0] >= 0 && tv[t][0] < no) || tv[t][0] == TL_OWNER_SCENE ? tv[t][0] : -1; // v94: the scene
                tg->channel = tv[t][1] >= 0 && tv[t][1] < CH_COUNT ? tv[t][1] : CH_LOC_X;
                tg->transform = tv[t][2] >= 0 && tv[t][2] < DT_COUNT ? tv[t][2] : DT_LOC_X;
                tg->space = tv[t][3] >= 0 && tv[t][3] < DSPACE_COUNT ? tv[t][3] : DSPACE_WORLD;
                if (!read_name_line(f, line, cap, "dvb", tg->bone, sizeof tg->bone) ||
                    !read_name_line(f, line, cap, "dvp", tg->prop, sizeof tg->prop))
                    return false;
            }
            if (var->type < 0 || var->type >= DVAR_TYPE_COUNT) var->type = DVAR_SINGLE_PROP;
            if (var->rot_mode < 0 || var->rot_mode >= DROT_COUNT) var->rot_mode = DROT_EULER;
            d->var_count = v + 1;
        }
        if (read_optional_line(f, line, cap, "drg")) { // v87
            int go = 0, gf = 0, ga = 0;
            float* gc = d->gen_coef;
            if (sscanf(*line, "drg %d %d %d %f %f %f %f %f %f %f %f", &go, &gf, &ga, &gc[0], &gc[1], &gc[2], &gc[3], &gc[4], &gc[5],
                       &gc[6], &gc[7]) != 3 + 2 * TL_DRIVER_GEN_MAX)
                return false;
            d->gen_order = (uint8_t)(go >= 0 && go <= TL_DRIVER_GEN_MAX ? go : 0);
            d->gen_factorised = gf != 0;
            d->gen_additive = ga != 0;
        }
        if (read_optional_line(f, line, cap, "drx")) { // v95
            int us = 0, nf = 0, nvf = 0, pos = 0;
            if (sscanf(*line, "drx %d %d %d%n", &us, &nf, &nvf, &pos) != 3 || nf < 0 || nf > TL_DRIVER_FMODS) return false;
            d->use_self = (us & 1) != 0;
            d->invalid = (us & 2) != 0;
            const char* q = *line + pos;
            for (int v = 0; v < nvf; v++) {
                int fl = 0, used = 0;
                if (sscanf(q, " %d%n", &fl, &used) != 1) return false;
                q += used;
                if (v < d->var_count) d->vars[v].flags = (uint8_t)fl;
            }
            d->round = (us & 4) ? DROUND_INT : (us & 8) ? DROUND_BOOL : DROUND_NONE;
            if (d->round == DROUND_INT && sscanf(q, " %f %f", &d->round_lo, &d->round_hi) != 2) d->round_lo = d->round_hi = 0.0f;
            for (int k = 0; k < nf; k++) {
                DriverFMod* m = &d->fmod[k];
                int t, mu, ad, ur, ui, od, md, us2, ne, used = 0;
                if (!read_line(f, line, cap) ||
                    sscanf(*line, "drf %d %d %d %d %d %d %d %d %f%n", &t, &mu, &ad, &ur, &ui, &od, &md, &us2, &m->influence, &used) != 9)
                    return false;
                q = *line + used;
                float* vals[12] = { &m->range[0], &m->range[1], &m->range[2], &m->range[3], &m->p[0], &m->p[1], &m->p[2], &m->p[3],
                                    &m->p[4], &m->p[5], &m->p[6], &m->p[7] };
                for (int i = 0; i < 12; i++) {
                    if (sscanf(q, " %f%n", vals[i], &used) != 1) return false;
                    q += used;
                }
                if (sscanf(q, " %d%n", &ne, &used) != 1 || ne < 0 || ne > TL_DRIVER_ENV_MAX) return false;
                q += used;
                for (int i = 0; i < ne; i++)
                    for (int j = 0; j < 3; j++) {
                        if (sscanf(q, " %f%n", &m->env[i][j], &used) != 1) return false;
                        q += used;
                    }
                m->type = (uint8_t)(t >= 0 && t < DFM_COUNT ? t : DFM_GENERATOR);
                m->mute = mu != 0;
                m->additive = ad != 0;
                m->use_range = ur != 0;
                m->use_influence = ui != 0;
                m->order = (uint8_t)(od >= 0 && od <= 7 ? od : 1);
                m->mode = (uint8_t)md;
                m->use = (uint8_t)us2;
                m->env_count = (uint8_t)ne;
            }
            d->fmod_count = (uint8_t)nf;
        }
        if ((d->object >= 0 && d->object < no) || (d->object == TL_OWNER_SCENE && d->channel == CH_PROP)) r->driver_count++;
        else fcurve_free(&d->curve);
    }
    if (noc) {
        r->ocons = calloc((size_t)noc, sizeof *r->ocons);
        if (!r->ocons) return false;
        r->ocon_cap = noc;
    }
    for (int i = 0; i < noc; i++) {
        ObjConstraint* oc = &r->ocons[r->ocon_count];
        if (!read_line(f, line, cap) || sscanf(*line, "oc %d", &oc->object) != 1 || !load_con(f, line, cap, &oc->c) ||
            !load_con_ext(f, line, cap, &oc->c))
            return false;
        if (oc->object >= 0 && oc->object < no && constraint_allowed_on_object(oc->c.type)) r->ocon_count++;
    }
    for (int i = 0; i < nbc; i++) {
        int ai = -1, b = -1, c = -1;
        if (!read_line(f, line, cap) || sscanf(*line, "cb %d %d %d", &ai, &b, &c) != 3) return false;
        BoneConstraint* k = NULL;
        if (ai >= 0 && ai < arm_count && arm_of[ai] >= 0) {
            Armature* a = &s->armatures[arm_of[ai]];
            if (b >= 0 && b < a->bone_count && c >= 0 && c < a->bones[b].con_count) k = &a->bones[b].cons[c];
        }
        if (!k || !load_con_ext(f, line, cap, k)) return false;
    }
    return read_line(f, line, cap) && strcmp(*line, "rigend") == 0;
}

// v15: the optional "bbone" line of a bone (with its handle names); the next line is left alone when it is not one.
static bool load_bone_bbone(FILE* f, char** line, size_t* cap, Bone* b) {
    long pos = ftell(f);
    if (!read_line(f, line, cap) || strncmp(*line, "bbone ", 6) != 0) {
        fseek(f, pos, SEEK_SET);
        return true;
    }
    int v[12], used = 0;
    if (sscanf(*line, "bbone %d %d %f %f %d %d %d %d %d %d %d %d%n", &v[0], &v[1], &b->bbone_x, &b->bbone_z, &v[2], &v[3], &v[4],
               &v[5], &v[6], &v[7], &v[8], &v[9], &used) != 12)
        return false;
    const char* p = *line + used;
    BBoneCurve* curves[2] = { &b->bbone_rest, &b->bbone_pose };
    for (int c = 0; c < 2; c++)
        for (int k = 0; k < TL_BBONE_PROPS; k++) {
            int n = 0;
            if (sscanf(p, "%f%n", bbone_curve_value(curves[c], k), &n) != 1) return false;
            p += n;
        }
    b->bbone_segments = v[0] < 1 ? 1 : (v[0] > TL_BBONE_MAX_SEGMENTS ? TL_BBONE_MAX_SEGMENTS : v[0]);
    b->bbone_mapping = v[1] == BBMAP_CURVED ? BBMAP_CURVED : BBMAP_STRAIGHT;
    for (int s = 0; s < 2; s++) {
        b->bbone_handle_type[s] = v[2 + s] >= BBHANDLE_AUTO && v[2 + s] <= BBHANDLE_TANGENT ? v[2 + s] : BBHANDLE_AUTO;
        b->bbone_handle_scale[s] = (uint8_t)(v[4 + s] & 7);
        b->bbone_handle_ease[s] = v[6 + s] != 0;
    }
    b->bbone_inherit_end_roll = v[8] != 0;
    b->bbone_scale_easing = v[9] != 0;
    return read_name_line(f, line, cap, "bbh0", b->bbone_handle[0], sizeof b->bbone_handle[0]) &&
           read_name_line(f, line, cap, "bbh1", b->bbone_handle[1], sizeof b->bbone_handle[1]);
}

// v16: the optional auto-rig lines of a bone (save_bone_autorig). False on a broken line.
static bool load_bone_autorig(FILE* f, char** line, size_t* cap, Bone* b) {
    if (read_optional_line(f, line, cap, "rigmod")) {
        int v[5], used = 0;
        float st = 1.0f;
        if (sscanf(*line, "rigmod %d %d %d %d %d %f%n", &v[0], &v[1], &v[2], &v[3], &v[4], &st, &used) != 6) return false;
        RigModule* m = &b->rigmod;
        m->type = (uint8_t)(v[0] > 0 && v[0] < RMOD_COUNT ? v[0] : 0); // a newer file's unknown modules are dropped
        m->twist = (uint8_t)(v[1] >= 0 && v[1] < RTWIST_COUNT ? v[1] : 0);
        m->segments = (uint8_t)(v[2] < 1 ? 1 : v[2] > 32 ? 32 : v[2]);
        m->pivot = (uint8_t)(v[3] < 0 ? 0 : v[3] > 255 ? 255 : v[3]);
        m->flags = (uint16_t)v[4];
        m->stretch_max = st;
        const char* t = *line + used;
        snprintf(m->target, sizeof m->target, "%s", *t == ' ' ? t + 1 : t);
    }
    if (read_optional_line(f, line, cap, "rigtag")) {
        int v[5];
        if (sscanf(*line, "rigtag %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4]) != 5) return false;
        b->rig_role = (uint8_t)v[0];
        b->rig_kind = (uint8_t)v[1];
        b->rig_index = (uint8_t)v[2];
        b->rig_mtype = (uint8_t)v[3];
        b->rig_module = (int16_t)v[4];
    }
    if (read_optional_line(f, line, cap, "picker")) {
        int custom = 0;
        if (sscanf(*line, "picker %d %f %f", &custom, &b->picker[0], &b->picker[1]) != 3) return false;
        b->picker_custom = custom != 0;
    }
    return true;
}

// v20: the optional custom shape and color lines of a bone (save_bone_shape). False on a broken line.
static bool load_bone_shape(FILE* f, char** line, size_t* cap, Bone* b) {
    if (read_optional_line(f, line, cap, "bshape")) {
        float v[10];
        int len = 1, wire = 0;
        if (sscanf(*line, "bshape %f %f %f %f %f %f %f %f %f %d %d %f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
                   &v[7], &v[8], &len, &wire, &v[9]) != 12)
            return false;
        b->shape_offset = v3(v[0], v[1], v[2]);
        b->shape_rotation = v3(v[3], v[4], v[5]);
        b->shape_scale_xyz = v3(v[6], v[7], v[8]);
        b->shape_bone_length = len != 0;
        b->shape_wireframe = wire != 0;
        b->shape_wire_width = v[9];
        if (!read_name_line(f, line, cap, "bsobj", b->shape_object, sizeof b->shape_object) ||
            !read_name_line(f, line, cap, "bsxf", b->shape_xform, sizeof b->shape_xform))
            return false;
    }
    if (read_optional_line(f, line, cap, "bcolor")) {
        int col = 0, pcol = 0, used = 0;
        if (sscanf(*line, "bcolor %d %d%n", &col, &pcol, &used) != 2) return false;
        const char* p = *line + used;
        for (int k = 0; k < 18; k++) {
            char* end = NULL;
            float x = strtof(p, &end);
            if (end == p) return false;
            p = end;
            (k < 9 ? b->color_custom : b->pose_color_custom)[(k % 9) / 3][k % 3] = x;
        }
        b->color = col == TL_BONE_COLOR_CUSTOM || (col >= 0 && col < TL_BONE_COLORS) ? col : 0;
        b->pose_color = pcol == TL_BONE_COLOR_CUSTOM || (pcol >= 0 && pcol < TL_BONE_COLORS) ? pcol : 0;
    }
    return true;
}

// v89: the rigger's face controls board of an armature (FaceBoardItem), only when it has one.
static void save_face_board(FILE* f, const Armature* a) {
    if (!a->face_board_count) return;
    fprintf(f, "faceboard %d\n", a->face_board_count);
    for (int i = 0; i < a->face_board_count; i++) {
        const FaceBoardItem* it = &a->face_board[i];
        fprintf(f, "fbi %d %d %.9g %.9g %.9g %.9g %.9g\n", it->mode, it->placed ? 1 : 0, it->x, it->y, it->w, it->h, it->range);
        save_name_line(f, "fbb", it->bone);
        save_name_line(f, "fbl", it->label);
    }
}

// v89: the optional face controls board (save_face_board). False on a broken block.
static bool load_face_board(FILE* f, char** line, size_t* cap, Armature* a) {
    int count = 0;
    if (!read_optional_line(f, line, cap, "faceboard")) return true;
    if (sscanf(*line, "faceboard %d", &count) != 1 || count < 0 || count > TL_FACE_BOARD_MAX) return false;
    for (int i = 0; i < count; i++) {
        FaceBoardItem* it = &a->face_board[i];
        memset(it, 0, sizeof *it);
        int mode = 0, placed = 0;
        if (!read_line(f, line, cap) ||
            sscanf(*line, "fbi %d %d %f %f %f %f %f", &mode, &placed, &it->x, &it->y, &it->w, &it->h, &it->range) != 7)
            return false;
        it->mode = (uint8_t)mode;
        it->placed = placed != 0;
        if (!read_name_line(f, line, cap, "fbb", it->bone, sizeof it->bone) ||
            !read_name_line(f, line, cap, "fbl", it->label, sizeof it->label))
            return false;
    }
    a->face_board_count = count;
    return true;
}

// The optional character definition of an armature (charmap.h, plan item AM1): "charmap <lines> ..." and its lines.
// False on a broken block.
static bool load_charmap(FILE* f, char** line, size_t* cap, Armature* a) {
    if (!read_optional_line(f, line, cap, "charmap")) return true;
    int lines = 0;
    CharMap* m = armature_charmap_ensure(a);
    if (!m || !charmap_parse_header(m, *line, &lines) || lines > 100000) return false;
    for (int i = 0; i < lines; i++)
        if (!read_line(f, line, cap) || !charmap_parse_line(m, *line)) return false;
    return true;
}

// v26: the optional picker layout of an armature (save_picker). False on a broken block.
static bool load_picker(FILE* f, char** line, size_t* cap, Armature* a) {
    int count = 0;
    float grid = 0.0f;
    if (read_optional_line(f, line, cap, "pkopt")) { // v90
        int ns = 0, nl = 0;
        float c[4] = { 0, 0, 0, 0 };
        if (sscanf(*line, "pkopt %d %d %f %f %f %f", &ns, &nl, &c[0], &c[1], &c[2], &c[3]) == 6) {
            a->picker_no_sil = ns != 0;
            a->picker_no_links = nl != 0;
            for (int k = 0; k < 4; k++) a->picker_sil_color[k] = clampf(c[k], 0.0f, 1.0f);
        }
    }
    if (!read_optional_line(f, line, cap, "pickers")) return true;
    if (sscanf(*line, "pickers %d %f", &count, &grid) != 2 || count < 0 || count > 100000) return false;
    a->picker_grid = grid;
    for (int i = 0; i < count; i++) {
        int view = 0, shape = 0, own = 0;
        float v[7];
        if (!read_line(f, line, cap) || sscanf(*line, "pkb %d %d %d %f %f %f %f %f %f %f", &view, &shape, &own, &v[0], &v[1],
                                               &v[2], &v[3], &v[4], &v[5], &v[6]) != 10)
            return false;
        int k = picker_add(a, view, v[0], v[1], v[2], v[3], shape);
        if (k < 0) return false;
        PickerButton* p = &a->picker[k];
        p->own_color = own != 0;
        memcpy(p->color, v + 4, sizeof p->color);
        char names[TL_PICKER_BONES_LEN];
        if (!read_name_line(f, line, cap, "pkl", p->label, sizeof p->label) ||
            !read_name_line(f, line, cap, "pkn", names, sizeof names))
            return false;
        for (char* c = names; *c; c++)
            if (*c == '|') *c = '\n';
        snprintf(p->bones, sizeof p->bones, "%s", names);
    }
    return true;
}

// v26: the optional IK line of a bone (save_bone_ik). False on a broken line.
static bool load_bone_ik(FILE* f, char** line, size_t* cap, Bone* b) {
    if (!read_optional_line(f, line, cap, "boneik")) return true;
    int lock = 0, limit = 0;
    float v[10];
    if (sscanf(*line, "boneik %d %d %f %f %f %f %f %f %f %f %f %f", &lock, &limit, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5],
               &v[6], &v[7], &v[8], &v[9]) != 12)
        return false;
    b->ik_lock = (uint8_t)(lock & 7);
    b->ik_limit = (uint8_t)(limit & 7);
    for (int k = 0; k < 3; k++) {
        b->ik_min[k] = v[k * 3];
        b->ik_max[k] = v[k * 3 + 1];
        b->ik_stiffness[k] = v[k * 3 + 2];
    }
    b->ik_stretch = v[9];
    return true;
}

static bool load_doc(FILE* f, Scene* out, View3D* v, const char* path, char* err, size_t err_cap);

// v107: one "shgroup" block: the name, the interface and the tree.
static bool load_shader_group(FILE* f, int version, char** line, size_t* cap, Scene* out, char* err, size_t err_cap) {
    char name[SHG_NAME_LEN];
    if (!read_optional_line(f, line, cap, "shgroup")) {
        set_err(err, err_cap, TR("Grupos de nós inválidos."));
        return false;
    }
    snprintf(name, sizeof name, "%s", (*line)[7] == ' ' ? *line + 8 : "");
    ShGroupSocket sock[2][SHG_MAX_OUT > SHG_MAX_IN ? SHG_MAX_OUT : SHG_MAX_IN];
    int count[2] = { 0, 0 };
    for (int side = 0; side < 2; side++) {
        const char* tag = side ? "sgout" : "sgin";
        while (read_optional_line(f, line, cap, tag)) {
            ShGroupSocket k;
            memset(&k, 0, sizeof k);
            int type = 0, at = 0;
            unsigned flags = 0;
            if (sscanf(*line + strlen(tag), " %d %u %f %f %f %f %f %f %15s %n", &type, &flags, &k.def[0], &k.def[1],
                       &k.def[2], &k.def[3], &k.min, &k.max, k.ident, &at) < 9 || at <= 0 || type < 0 || type > SOCK_SHADER ||
                count[side] >= (side ? SHG_MAX_OUT : SHG_MAX_IN)) {
                set_err(err, err_cap, TR("Grupos de nós inválidos."));
                return false;
            }
            k.type = (uint8_t)type;
            k.flags = (uint16_t)flags;
            snprintf(k.name, sizeof k.name, "%s", *line + strlen(tag) + at);
            if (!k.name[0]) snprintf(k.name, sizeof k.name, "Socket");
            sock[side][count[side]++] = k;
        }
    }
    int gi = shgroup_append_loaded(out, name, sock[0], count[0], sock[1], count[1]);
    ShGroup* g = shgroup_at(out, gi);
    if (!g) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    return load_tree(f, version, line, cap, g->tree, g->name, err, err_cap);
}

static bool load_scene_set(FILE* f, Scene* out, const char* path, char* err, size_t err_cap);

bool scene_load_file(Scene* out, View3D* v, const char* path, char* err, size_t err_cap) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        set_err(err, err_cap, TR("Não foi possível abrir o arquivo."));
        return false;
    }
    tl_portals_dropped = 0;
    packfile_stamp_begin(); // v99: the packed files this load registers (an opened file keeps only its own)
    bool ok = load_doc(f, out, v, path, err, err_cap);
    if (ok && !load_scene_set(f, out, path, err, err_cap)) { // v97: the other scenes of the file
        scene_clear(out);
        ok = false;
    }
    if (ok) load_external(f, path, err, err_cap); // v99: fingerprints and packed files (damaged: a warning in err)
    packfile_stamp_end();
    fclose(f);
    if (ok && out->pipe && out->pipe->lib_count) pipeline_resolve_loaded(out, path); // the linked files, read now
    for (int i = 0; ok && out->scenes && i < out->scenes->count; i++) {
        Scene* p = out->scenes->slots[i].parked;
        char sub[1200];
        snprintf(sub, sizeof sub, "%s.scene%u", path, out->scenes->slots[i].uid);
        if (p && p->pipe && p->pipe->lib_count) pipeline_resolve_loaded(p, sub);
    }
    if (ok && tl_portals_dropped > 0) // a warning on success: the caller may show it (app_open_path)
        set_err(err, err_cap, TR("Os portais deste arquivo foram removidos do Tlender (as superfícies ficam como objetos comuns)"));
    return ok;
}

// One scene from the magic line to its "end" (the file stays open after it).
static bool load_doc_body(FILE* f, Scene* out, View3D* v, const char* path, char* err, size_t err_cap);
static bool load_doc(FILE* f, Scene* out, View3D* v, const char* path, char* err, size_t err_cap) {
    IoPathBase prev = io_path_base_push(path, true); // v99: "//" = the folder the file is read from (#160)
    Scene* outer = s_loading_scene;                  // v107: an embedded scene is read while another one is
    s_loading_scene = out;
    bool ok = load_doc_body(f, out, v, path, err, err_cap);
    s_loading_scene = outer;
    io_path_base_pop(&prev);
    return ok;
}

static bool load_doc_body(FILE* f, Scene* out, View3D* v, const char* path, char* err, size_t err_cap) {
    scene_init_empty(out);
    char* line = NULL;
    size_t cap = 0;
    bool ok = false;
    int* slot_of = NULL;
    int* arm_of = NULL; // armature in the file -> slot
    int* curve_of = NULL; // v32: curve in the file -> slot
    int* hair_of = NULL;  // v37: hair in the file -> slot
    int hair_count = 0;
    int* vol_of = NULL; // v45: volume in the file -> slot
    int vol_count = 0;
    int* gp_of = NULL; // v106: Grease Pencil data in the file -> slot
    int gp_count = 0;
    int curve_count = 0;
    int arm_count = 0;
    int mesh_count = 0;
    int* act_of = NULL; // action in the file -> slot (v11)
    int nact = 0;
    int* graph_of = NULL;
    int ngraph = 0;
    LegacyBoneKeys* legacy = NULL; // v8-v10 bone keys, made actions once the objects exist
    int legacy_count = 0;

#define FAIL(...) do { set_err(err, err_cap, __VA_ARGS__); goto done; } while (0)

    int version = 0;
    char magic[16] = "";
    if (!read_line(f, &line, &cap) || sscanf(line, "%15s %d", magic, &version) != 2 || strcmp(magic, TLEND_MAGIC) != 0)
        FAIL(TR("Este não é um arquivo do Tlender."));
    if (version > TLEND_VERSION) FAIL(TR("Arquivo de uma versão mais nova do Tlender (%d)."), version);

    if (!read_line(f, &line, &cap)) FAIL(TR("Arquivo incompleto."));
    {
        float tx, ty, tz, dist, yaw, pitch, fov;
        int ortho, grid;
        if (sscanf(line, "view %f %f %f %f %f %f %f %d %d", &tx, &ty, &tz, &dist, &yaw, &pitch, &fov, &ortho, &grid) != 9)
            FAIL(TR("Linha 'view' inválida."));
        if (v) {
            v->target = v3(tx, ty, tz);
            v->dist = dist > 0.0f ? dist : 10.0f;
            v->yaw = yaw;
            v->pitch = clampf(pitch, -TL_PI * 0.5f, TL_PI * 0.5f);
            v->fov = fov > 0.05f && fov < 3.0f ? fov : TL_DEG2RAD(40.0f);
            v->ortho = ortho != 0;
            v->auto_ortho = false;
            v->view_name = NULL;
            v->show_grid = grid != 0;
        }
        // v38: the view's shading, overlays and gizmos (any version: optional, key=value)
        if (read_optional_line(f, &line, &cap, "viewopts") && v) view_options_parse(v, line + 8);
    }

    if (version >= 2) {
        RenderSettings* r = &out->render;
        int expected = version >= 3 ? 13 : 11;
        if (!read_line(f, &line, &cap) ||
            sscanf(line, "render %d %d %d %d %d %f %d %f %f %f %f %d %d", &r->res_x, &r->res_y, &r->res_percent,
                   &r->samples, &r->max_bounces, &r->exposure, &r->view_transform, &r->world_color[0], &r->world_color[1],
                   &r->world_color[2], &r->world_strength, &r->device, &r->denoise) != expected)
            FAIL(TR("Linha 'render' inválida."));
        if (r->device != RENDER_CPU) r->device = RENDER_GPU;
        r->denoise = r->denoise != 0;
        if (r->res_x < 1 || r->res_y < 1 || r->res_percent < 1 || r->res_percent > 32767 || r->samples < 1 ||
            r->max_bounces < 0 || r->view_transform < 0 || r->view_transform >= VIEW_COUNT)
            FAIL(TR("Configurações de renderização fora do intervalo."));
    }
    if (version >= 4) {
        if (!read_line(f, &line, &cap) ||
            sscanf(line, "anim %d %d %d %f", &out->frame_start, &out->frame_end, &out->frame_current, &out->fps) != 4 ||
            out->frame_end < out->frame_start || out->fps <= 0.0f)
            FAIL(TR("Linha 'anim' inválida."));
        if (out->frame_current < out->frame_start) out->frame_current = out->frame_start;
        if (out->frame_current > out->frame_end) out->frame_current = out->frame_end;
    }
    if (version >= 5) {
        RenderSettings* r = &out->render;
        if (!read_line(f, &line, &cap) ||
            sscanf(line, "lightpaths %d %d %d %d %d %d %f %d", &r->diffuse_bounces, &r->glossy_bounces,
                   &r->transmission_bounces, &r->volume_bounces, &r->transparent_bounces, &r->world_volume,
                   &r->volume_step, &r->volume_max_steps) != 8 ||
            r->diffuse_bounces < 0 || r->glossy_bounces < 0 || r->transmission_bounces < 0 || r->volume_bounces < 0 ||
            r->transparent_bounces < 0 || r->volume_step <= 0.0f || r->volume_max_steps < 1)
            FAIL(TR("Linha 'lightpaths' inválida."));
    }
    if (version >= 7) {
        RenderSettings* r = &out->render;
        int nrx = 0;
        if (!read_line(f, &line, &cap) ||
            (nrx = sscanf(line, "renderx %d %d %f %d %f %d %d", &r->engine, &r->x_min_samples, &r->x_threshold,
                          &r->x_gi_cache, &r->x_cache_radius, &r->x_cache_passes, &r->adaptive)) < 6 ||
            r->x_min_samples < 1 || r->x_threshold < 0.0f || r->x_cache_radius < 1.0f || r->x_cache_passes < 1)
            FAIL(TR("Linha 'renderx' inválida."));
        if (r->engine != RENDER_ENGINE_X && r->engine != RENDER_ENGINE_REALTIME) r->engine = RENDER_ENGINE_RT;
        r->x_gi_cache = r->x_gi_cache != 0;
        r->adaptive = nrx >= 7 && r->adaptive != 0; // before it: the Ray Tracing without adaptive sampling
        // the light tree: on unless a "ltree 0" line says otherwise (written only when off; older files: on)
        int lt = 1;
        if (read_optional_line(f, &line, &cap, "ltree") && sscanf(line, "ltree %d", &lt) == 1) r->light_tree = lt != 0;
        else r->light_tree = 1;
    }
    { // v27 color management and output (optional lines: older files never have them, v17 copies may)
        RenderSettings* r = &out->render;
        if (read_optional_line(f, &line, &cap, "colormgmt")) {
            int look = 0;
            float gamma = 1.0f;
            if (sscanf(line, "colormgmt %d %f", &look, &gamma) == 2 && look >= 0 && look < LOOK_COUNT && gamma > 0.0f) {
                r->look = look;
                r->gamma = gamma;
            }
        }
        if (read_optional_line(f, &line, &cap, "output")) {
            OutputSettings* o = &r->out;
            int log = 0, ext = 1, ow = 1;
            sscanf(line, "output %d %d %d %d %d %d %d %d %d %d %d %f %d %d %d %d %d %d %d %d", &o->file_format,
                   &o->color_mode, &o->color_depth, &o->compression, &o->quality, &o->exr_codec, &o->tiff_codec,
                   &o->jpeg2k_codec, &log, &o->cineon_black, &o->cineon_white, &o->cineon_gamma, &ext, &ow,
                   &o->video_container, &o->video_codec, &o->video_quality, &o->video_speed, &o->video_bitrate,
                   &o->video_gop);
            o->cineon_log = log != 0;
            o->use_file_extension = ext != 0;
            o->use_overwrite = ow != 0;
            output_settings_validate(o);
        }
        if (read_optional_line(f, &line, &cap, "outpath")) {
            const char* p = line + 7;
            if (*p == ' ') p++;
            snprintf(r->out.filepath, sizeof r->out.filepath, "%s", p);
        }
        if (read_optional_line(f, &line, &cap, "extpaths")) { // v99: Make Paths Absolute, Automatically Pack
            int ab = 0, ap = 0;
            sscanf(line, "extpaths %d %d", &ab, &ap);
            out->absolute_paths = ab != 0;
            out->autopack = ap != 0;
        }
        if (read_optional_line(f, &line, &cap, "mblur")) { // v53
            int on = 0, pos = 0, steps = 1, roll = 0, vec = 0, used = 0;
            float sh = 0.5f, dur = 0.1f;
            const char* p = line;
            if (sscanf(p, "mblur %d %f %d %d %d %f %d%n", &on, &sh, &pos, &steps, &roll, &dur, &vec, &used) == 7) {
                r->motion_blur = on != 0;
                r->mb_shutter = sh >= 0.0f ? sh : 0.0f;
                r->mb_position = pos >= MB_POSITION_START && pos <= MB_POSITION_END ? pos : MB_POSITION_CENTER;
                r->mb_steps = steps >= 1 && steps <= 3 ? steps : 1;
                r->mb_rolling = roll == MB_ROLLING_TOP ? MB_ROLLING_TOP : MB_ROLLING_NONE;
                r->mb_rolling_duration = dur >= 0.0f && dur <= 1.0f ? dur : 0.1f;
                r->pass_vector = vec != 0;
                r->mb_extra = strstr(line, " mbextra 1") != NULL; // S35
                const char* rp = strstr(line, " rshutter ");
                float rr = 0.0f;
                int ra = 0;
                if (rp && sscanf(rp, " rshutter %f %d", &rr, &ra) == 2) {
                    r->rolling_readout = rr > 0.0f && rr < 4.0f ? rr : 0.0f;
                    r->rolling_axis = ra >= 0 && ra <= 3 ? ra : 0;
                }
                p += used;
                for (int k = 0; k < MB_CURVE_POINTS; k++) {
                    float y;
                    int n = 0;
                    if (sscanf(p, " %f%n", &y, &n) != 1) break;
                    r->mb_curve[k] = y >= 0.0f ? y : 0.0f;
                    p += n;
                }
            }
        }
        if (read_optional_line(f, &line, &cap, "realtime")) { // v58
            RtSettings t;
            rt_settings_default(&t);
            if (sscanf(line, "realtime %d %d %d %d %d %f %d %f %d %d %d %f %f", &t.gi, &t.shadows, &t.denoise, &t.indirect_full,
                       &t.bloom, &t.bloom_intensity, &t.auto_exposure, &t.exposure_speed, &t.screen_percentage,
                       &t.final_frames, &t.spec_bounces, &t.trace_roughness, &t.cache_cell) == 13 &&
                t.final_frames >= 1 && t.spec_bounces >= 1 && t.cache_cell >= 1.0f && t.screen_percentage >= 0 &&
                t.screen_percentage <= 100)
                r->rt = t;
        }
        if (read_optional_line(f, &line, &cap, "film")) { // v60
            int ft = PIXEL_FILTER_BLACKMAN_HARRIS, pf = DENOISE_PREFILTER_ACCURATE;
            float fw = 1.5f;
            int ftr = 0, tmp = 1;
            if (sscanf(line, "film %d %f %d %d %d", &ft, &fw, &pf, &ftr, &tmp) >= 3) {
                r->film_transparent = ftr != 0; // v90
                r->denoise_temporal = tmp != 0; // v101 (before it: on, the default)
                r->filter_type = ft >= PIXEL_FILTER_BOX && ft <= PIXEL_FILTER_BLACKMAN_HARRIS ? ft : PIXEL_FILTER_BLACKMAN_HARRIS;
                r->filter_width = fw >= 0.01f && fw <= 500.0f ? fw : 1.5f; // Blender: 0.01..10 on the slider, up to 500 typed
                r->denoise_prefilter = pf >= DENOISE_PREFILTER_NONE && pf <= DENOISE_PREFILTER_ACCURATE ? pf : DENOISE_PREFILTER_ACCURATE;
            }
        }
        if (read_optional_line(f, &line, &cap, "safeareas")) { // v60
            SafeAreas* sa = &out->safe_areas;
            sscanf(line, "safeareas %f %f %f %f %f %f %f %f", &sa->title[0], &sa->title[1], &sa->action[0], &sa->action[1],
                   &sa->title_center[0], &sa->title_center[1], &sa->action_center[0], &sa->action_center[1]);
        }
        if (read_optional_line(f, &line, &cap, "scenecam")) // v100: the scene's camera (#166)
            snprintf(out->camera, sizeof out->camera, "%s", line + 9);
        if (read_optional_line(f, &line, &cap, "rain")) { // v85: the rain
            RainSettings* rn = &out->rain;
            rain_settings_default(rn);
            int en = 0, wa = 1, st = 0;
            sscanf(line, "rain %d %f %f %f %f %f %f %f %f %d %f %f %f %f %f %f %f %f %f %f %f %f %d %d %d", &en, &rn->intensity,
                   &rn->drop_size, &rn->wind_dir, &rn->wind_speed, &rn->radius, &rn->brightness, &rn->streak_length, &rn->area,
                   &rn->resolution, &rn->start_frame, &rn->wet_time, &rn->puddle_time, &rn->wetness, &rn->puddles, &rn->puddle_depth,
                   &rn->puddle_scale, &rn->splashes, &rn->drips, &rn->streaks, &rn->ripples, &rn->mist, &wa, &st, &rn->seed);
            rn->enabled = en != 0, rn->wet_all = wa != 0, rn->static_map = st != 0;
            if (read_optional_line(f, &line, &cap, "rain2")) // v86: drying, the drops on the walls and windows
                sscanf(line, "rain2 %f %f %f", &rn->dry_time, &rn->drops, &rn->drop_scale);
            if (read_optional_line(f, &line, &cap, "rain3")) rain_settings_set_params(rn, line + 5); // v87
        }
        // The resolution scale was 50% by default before v60 (for the CPU renderer); Blender's is 100%: the old default
        // opens at 100% (the user never chose it, and the renders looked soft).
        if (version < 60 && r->res_percent == 50) r->res_percent = 100;
        if (read_optional_line(f, &line, &cap, "dlss")) { // v70: 5 values per engine
            DlssSettings t[DLSS_ENGINES];
            int v[DLSS_ENGINES * 5], nv = 0;
            const char* p = line + 4;
            char* end = NULL;
            while (nv < DLSS_ENGINES * 5) {
                long x = strtol(p, &end, 10);
                if (end == p) break;
                v[nv++] = (int)x;
                p = end;
            }
            if (nv == DLSS_ENGINES * 5) {
                bool ok = true;
                for (int e = 0; e < DLSS_ENGINES; e++) {
                    t[e].viewport = v[e * 5];
                    t[e].final = v[e * 5 + 1];
                    t[e].quality = v[e * 5 + 2];
                    t[e].final_quality = v[e * 5 + 3];
                    t[e].start_sample = v[e * 5 + 4];
                    ok = ok && t[e].viewport >= 0 && t[e].viewport <= 2 && t[e].final >= 0 && t[e].final <= 2 && t[e].quality >= 0 &&
                         t[e].quality < 5 && t[e].final_quality >= 0 && t[e].final_quality < 5 && t[e].start_sample >= 1;
                }
                if (ok) memcpy(r->dlss, t, sizeof t);
            }
        }
        if (read_optional_line(f, &line, &cap, "realtime2")) { // v69: MegaLights, screen traces, virtual textures
            RtSettings* t = &r->rt;
            int ml, cand, st, vt, pool;
            if (sscanf(line, "realtime2 %d %d %d %d %d", &ml, &cand, &st, &vt, &pool) == 5 && ml >= 0 && ml <= 2 &&
                cand >= 1 && cand <= 64 && pool >= 16) {
                t->megalights = ml, t->ml_candidates = cand, t->screen_traces = st != 0, t->vt = vt != 0, t->vt_pool_mb = pool;
            }
        }
        if (read_optional_line(f, &line, &cap, "rtvol")) { // v84: volumetrics, depth of field and motion blur
            RtSettings* t = &r->rt;
            int vo, st, res, px, sl, dof, ds, mb, ms;
            float range;
            if (sscanf(line, "rtvol %d %d %d %d %d %f %d %d %d %d", &vo, &st, &res, &px, &sl, &range, &dof, &ds, &mb, &ms) == 10 &&
                st >= 4 && st <= 1024 && res >= 8 && res <= 512 && px >= 2 && px <= 64 && sl >= 8 && sl <= 256 && range > 0.0f &&
                ds >= 1 && ds <= 256 && ms >= 1 && ms <= 256) {
                t->volumes = vo != 0, t->vol_steps = st, t->vol_resolution = res, t->fog_px = px, t->fog_slices = sl;
                t->fog_range = range, t->dof = dof != 0, t->dof_samples = ds, t->motion_blur = mb != 0, t->mb_samples = ms;
            }
        }
        if (read_optional_line(f, &line, &cap, "volfog")) fog_settings_parse(&r->fog, line[6] ? line + 7 : ""); // v84
        if (read_optional_line(f, &line, &cap, "realtime3")) { // v83: the cluster LOD hierarchy, the final render's percentage
            RtSettings* t = &r->rt;
            int nan, pct;
            float er;
            if (sscanf(line, "realtime3 %d %f %d", &nan, &er, &pct) == 3 && er > 0.0f && pct >= 25 && pct <= 100) {
                t->nanite = nan != 0, t->nanite_error = er, t->final_percent = pct;
            }
        }
        if (read_optional_line(f, &line, &cap, "realtime4")) { // v87: the final render's time limit (without it: the default)
            float ft;
            if (sscanf(line, "realtime4 %f", &ft) == 1 && ft >= 0.0f && ft <= 3600.0f) r->rt.final_time = ft;
            if (version < 100 && r->rt.final_time == 1.0f) r->rt.final_time = 0.0f; // the old default: no limit now
        }
    }
    if (version >= 9 && (!read_line(f, &line, &cap) ||
                         sscanf(line, "cursor %f %f %f", &out->cursor.x, &out->cursor.y, &out->cursor.z) != 3))
        FAIL(TR("Linha 'cursor' inválida."));
    if (read_optional_line(f, &line, &cap, "cursorrot")) // v22 (optional: also in files rewritten by tests)
        sscanf(line, "cursorrot %f %f %f", &out->cursor_rot.x, &out->cursor_rot.y, &out->cursor_rot.z);
    if (read_optional_line(f, &line, &cap, "pivot")) { // v22
        int p = PIVOT_MEDIAN, only = 0, o = ORIENT_GLOBAL;
        if (sscanf(line, "pivot %d %d %d", &p, &only, &o) == 3) {
            out->pivot_point = p >= 0 && p < PIVOT_COUNT ? p : PIVOT_MEDIAN;
            out->pivot_only_loc = only != 0;
            out->orientation = o >= 0 && o < ORIENT_COUNT ? o : ORIENT_GLOBAL;
        }
    }
    if (read_optional_line(f, &line, &cap, "automerge")) { // v31
        int on = 0, split = 0;
        float d = 0.001f;
        if (sscanf(line, "automerge %d %d %f", &on, &split, &d) == 3) {
            out->auto_merge = on != 0;
            out->auto_merge_split = split != 0;
            out->auto_merge_dist = d >= 0.0f ? d : 0.001f;
        }
    }
    if (read_optional_line(f, &line, &cap, "snap")) { // v29
        int on = 0, el = SNAP_INCREMENT, tg = SNAP_CLOSEST, al = 0, bf = 0, sf = 0;
        float inc = 1.0f;
        if (sscanf(line, "snap %d %d %d %d %d %d %f", &on, &el, &tg, &al, &bf, &sf, &inc) == 7) {
            out->snap.on = on != 0;
            out->snap.elements = (uint8_t)(el & 63);
            out->snap.target = (uint8_t)(tg >= 0 && tg <= SNAP_ACTIVE ? tg : SNAP_CLOSEST);
            out->snap.align_rot = al != 0;
            out->snap.backface = bf != 0;
            out->snap.self = sf != 0;
            out->snap.increment = inc > 0.0f ? inc : 1.0f;
        }
    }
    for (;;) { // v34: sculpt settings and brushes (optional)
        bool set = read_optional_line(f, &line, &cap, "sculptset");
        if (!set && !read_optional_line(f, &line, &cap, "sbrush")) break;
        SculptSettings* ss = sculpt_settings_get(out);
        if (!ss || !sculpt_settings_read_line(ss, line)) FAIL(TR("Ajustes de sculpt inválidos."));
    }
    if (read_optional_line(f, &line, &cap, "gravity")) { // v36
        int use = 1;
        vec3 g = out->gravity;
        if (sscanf(line, "gravity %f %f %f %d", &g.x, &g.y, &g.z, &use) == 4) {
            out->gravity = g;
            out->use_gravity = use != 0;
        }
    }
    if (read_optional_line(f, &line, &cap, "retopo")) { // v35
        SceneRetopo* rt = &out->retopo;
        int ov = 1, pr = 1, mi = 0, pq = 1, ds = 1, kb = 1, us = 0, um = 0, sym = 0, sm = 20, faces = 5000, av = 1;
        unsigned guides = 0;
        float off = 0.05f, al = 0.45f, ad = 0.0f, sa = 0.61f, cu = 0.5f, gs = 0.8f;
        if (sscanf(line, "retopo %d %f %f %d %d %d %f %d %f %d %d %d %d %d %f %f %d %u %d", &ov, &off, &al, &pr, &mi, &faces,
                   &ad, &pq, &sa, &ds, &kb, &us, &um, &sym, &cu, &gs, &sm, &guides, &av) >= 17) {
            rt->all_visible = av != 0;
            rt->overlay = ov != 0;
            rt->offset = off >= 0.0f ? off : 0.0f;
            rt->alpha = clampf(al, 0.0f, 1.0f);
            rt->project = pr != 0;
            rt->mirror_x = mi != 0;
            rt->auto_faces = faces >= 4 ? faces : 5000;
            rt->auto_adaptive = clampf(ad, 0.0f, 1.0f);
            rt->auto_pure_quads = pq != 0;
            rt->auto_sharp_angle = sa;
            rt->auto_detect_sharp = ds != 0;
            rt->auto_keep_boundary = kb != 0;
            rt->auto_use_seams = us != 0;
            rt->auto_use_materials = um != 0;
            rt->auto_symmetry = (uint8_t)(sym & 7);
            rt->auto_curvature = clampf(cu, 0.0f, 1.0f);
            rt->auto_guide_strength = clampf(gs, 0.0f, 1.0f);
            rt->auto_smooth = sm >= 0 ? sm : 20;
        }
        if (read_optional_line(f, &line, &cap, "retopotarget")) {
            const char* nm = line + strlen("retopotarget");
            while (*nm == ' ') nm++;
            snprintf(rt->target, sizeof rt->target, "%s", nm);
            size_t L = strlen(rt->target);
            while (L && (rt->target[L - 1] == '\n' || rt->target[L - 1] == '\r')) rt->target[--L] = '\0';
        }
        if (read_optional_line(f, &line, &cap, "retopomesh")) { // v67
            const char* nm = line + strlen("retopomesh");
            while (*nm == ' ') nm++;
            snprintf(rt->mesh, sizeof rt->mesh, "%s", nm);
            size_t L = strlen(rt->mesh);
            while (L && (rt->mesh[L - 1] == '\n' || rt->mesh[L - 1] == '\r')) rt->mesh[--L] = '\0';
        }
        for (unsigned g = 0; g < guides && read_optional_line(f, &line, &cap, "rg"); g++) {
            char* p = line + 2;
            long n = strtol(p, &p, 10);
            if (n < 2 || n > 1000000) continue;
            vec3* pts = malloc(sizeof *pts * (size_t)n);
            if (!pts) continue;
            long k = 0;
            for (; k < n; k++) {
                char* e;
                pts[k].x = strtof(p, &e);
                if (e == p) break;
                pts[k].y = strtof(e, &p);
                pts[k].z = strtof(p, &e);
                p = e;
            }
            if (k == n) scene_retopo_add_guide(rt, pts, (uint32_t)n);
            free(pts);
        }
    }
    if (version >= 11) {
        int up = 0, nm = 0;
        if (!read_line(f, &line, &cap) ||
            sscanf(line, "timeline %d %d %d", &up, &out->preview_start, &out->preview_end) != 3)
            FAIL(TR("Linha 'timeline' inválida."));
        out->use_preview = up != 0;
        if (!read_line(f, &line, &cap) || sscanf(line, "markers %d", &nm) != 1 || nm < 0 || nm > 1000000)
            FAIL(TR("Marcadores inválidos."));
        if (nm) {
            out->markers = calloc((size_t)nm, sizeof *out->markers);
            if (!out->markers) FAIL(TR("Memória insuficiente."));
            out->marker_cap = nm;
        }
        for (int i = 0; i < nm; i++) {
            TimeMarker* mk = &out->markers[i];
            int sel = 0, used = 0;
            if (!read_line(f, &line, &cap) || sscanf(line, "mk %d %d %n", &mk->frame, &sel, &used) != 2)
                FAIL(TR("Marcadores inválidos."));
            mk->select = sel != 0;
            snprintf(mk->name, sizeof mk->name, "%s", used ? line + used : "");
            if (read_optional_line(f, &line, &cap, "mkown")) // v72
                snprintf(mk->owner, sizeof mk->owner, "%s", line + 6);
            if (read_optional_line(f, &line, &cap, "mkcam")) // v94
                snprintf(mk->camera, sizeof mk->camera, "%s", line + 6);
            out->marker_count++;
        }
        int no_selonly = 0, lock_range = 0, lock_markers = 0;
        if (version >= 25 && read_optional_line(f, &line, &cap, "tlopts") &&
            sscanf(line, "tlopts %d %d %d", &no_selonly, &lock_range, &lock_markers) >= 2) {
            out->keys_no_selonly = no_selonly != 0;
            out->lock_frame_range = lock_range != 0;
            out->lock_markers = lock_markers != 0; // a 3rd number (Lock Markers): older files have two
        }
        if (read_optional_line(f, &line, &cap, "chsets")) { // v92: channel sets
            int ns = 0, active = -1;
            if (sscanf(line, "chsets %d %d", &ns, &active) != 2 || ns < 0 || ns > 100000) FAIL(TR("Conjuntos de canais inválidos."));
            for (int i = 0; i < ns; i++) {
                int kind = 0, items = 0, used = 0;
                if (!read_line(f, &line, &cap) || sscanf(line, "chset %d %d %n", &kind, &items, &used) != 2 || items < 0 ||
                    items > 10000000)
                    FAIL(TR("Conjuntos de canais inválidos."));
                int si = channel_set_add(out, used ? line + used : "", kind);
                if (si < 0) FAIL(TR("Memória insuficiente."));
                for (int k = 0; k < items; k++) {
                    int ch = 0;
                    char obj[TL_NAME_LEN], bone[TL_CURVE_BONE_LEN], prop[TL_CURVE_PROP_LEN];
                    if (!read_line(f, &line, &cap) || sscanf(line, "ci %d", &ch) != 1 || ch < CHSET_ALL || ch >= CH_COUNT ||
                        !read_name_line(f, &line, &cap, "cio", obj, sizeof obj) ||
                        !read_name_line(f, &line, &cap, "cib", bone, sizeof bone) ||
                        !read_name_line(f, &line, &cap, "cip", prop, sizeof prop))
                        FAIL(TR("Conjuntos de canais inválidos."));
                    channel_set_add_item(channel_set_get(out, si), obj, bone, ch, prop);
                }
            }
            channel_set_set_active(out, active);
        }
    }

    if (!read_line(f, &line, &cap) || sscanf(line, "meshes %d", &mesh_count) != 1 || mesh_count < 0 ||
        !scene_reserve_meshes(out, mesh_count))
        FAIL(TR("Linha 'meshes' inválida."));
    slot_of = malloc(sizeof *slot_of * (mesh_count ? mesh_count : 1));
    for (int i = 0; i < mesh_count; i++) {
        task_step(0.85f * (float)i / (float)mesh_count); // the meshes are most of a big file (and their rebuild)
        if (task_cancelled()) FAIL(TR("Abertura cancelada.")); // M6d
        unsigned nv = 0, nf = 0;
        if (!read_line(f, &line, &cap) || sscanf(line, "mesh %u %u", &nv, &nf) != 2) FAIL(TR("Malha %d inválida."), i);
        int slot = scene_alloc_mesh(out);
        if (slot < 0) FAIL(TR("Malhas demais no arquivo."));
        slot_of[i] = slot;
        Mesh* m = &out->meshes[slot];
        for (unsigned k = 0; k < nv; k++) {
            float x, y, z;
            int sel = 0;
            if (!read_line(f, &line, &cap) || line[0] != 'v') FAIL(TR("Vértice inválido na malha %d."), i);
            const char* q = line + 1;
            // a coordinate that is not a finite number is a damaged file (a NaN vertex grew a fur over an endless surface)
            if (!(q = iom_parse_float(q, &x)) || !(q = iom_parse_float(q, &y)) || !(q = iom_parse_float(q, &z)) || !isfinite(x) ||
                !isfinite(y) || !isfinite(z))
                FAIL(TR("Vértice inválido na malha %d."), i);
            q = iom_skip_space(q);
            sel = *q == '1';
            uint32_t idx = mesh_add_vert(m, v3(x, y, z));
            m->vsel[idx] = sel != 0;
        }
        uint32_t* verts = NULL;
        uint32_t verts_cap = 0;
        for (unsigned k = 0; k < nf; k++) {
            if (!read_line(f, &line, &cap) || line[0] != 'f') {
                free(verts);
                FAIL(TR("Face inválida na malha %d."), i);
            }
            char* p = line + 1;
            char* end = NULL;
            unsigned long n = strtoul(p, &end, 10);
            if (end == p || n < 3 || n > 1000000) {
                free(verts);
                FAIL(TR("Face inválida na malha %d."), i);
            }
            if (n > verts_cap) {
                verts_cap = (uint32_t)n;
                verts = realloc(verts, sizeof *verts * verts_cap);
            }
            for (unsigned long j = 0; j < n; j++) {
                p = end;
                unsigned long idx = strtoul(p, &end, 10);
                if (end == p || idx >= nv) {
                    free(verts);
                    FAIL(TR("Índice de vértice inválido na malha %d."), i);
                }
                verts[j] = (uint32_t)idx;
            }
            mesh_add_face(m, verts, (uint32_t)n);
            if (version >= 5) { // material slot and UVs
                if (!read_line(f, &line, &cap) || line[0] != 't') {
                    free(verts);
                    FAIL(TR("UVs inválidas na malha %d."), i);
                }
                p = line + 1;
                long slot_i = strtol(p, &end, 10);
                if (end == p || slot_i < 0 || slot_i >= TL_MAX_SLOTS) {
                    free(verts);
                    FAIL(TR("Slot de material inválido na malha %d."), i);
                }
                uint32_t fi = m->face_count - 1;
                m->face_mat[fi] = (uint16_t)slot_i;
                for (unsigned long j = 0; j < n * 2; j++) {
                    p = end;
                    float uvv = 0.0f;
                    const char* q = iom_parse_float(p, &uvv);
                    end = (char*)q;
                    if (!q) {
                        free(verts);
                        FAIL(TR("UVs inválidas na malha %d."), i);
                    }
                    m->uv[m->face_start[fi] + j / 2][j % 2] = uvv;
                }
            }
        }
        free(verts);
        if (version >= 8) {
            int ng = 0, gactive = 0;
            if (!read_line(f, &line, &cap) || sscanf(line, "vgroups %d %d", &ng, &gactive) != 2 || ng < 0 || ng > 65535)
                FAIL(TR("Grupos de vértices inválidos na malha %d."), i);
            for (int g = 0; g < ng; g++) {
                unsigned nz = 0;
                int used = 0;
                if (!read_line(f, &line, &cap) || sscanf(line, "vg %u %n", &nz, &used) != 1 || used == 0)
                    FAIL(TR("Grupos de vértices inválidos na malha %d."), i);
                int gi = mesh_vgroup_add(m, line + used);
                if (gi < 0) FAIL(TR("Memória insuficiente."));
                if (!read_line(f, &line, &cap) || line[0] != 'w') FAIL(TR("Grupos de vértices inválidos na malha %d."), i);
                char* p = line + 1;
                for (unsigned k = 0; k < nz; k++) {
                    char* end = NULL;
                    unsigned long vi = strtoul(p, &end, 10);
                    if (end == p || vi >= nv) FAIL(TR("Grupos de vértices inválidos na malha %d."), i);
                    p = end;
                    float w = strtof(p, &end);
                    if (end == p) FAIL(TR("Grupos de vértices inválidos na malha %d."), i);
                    p = end;
                    mesh_set_weight(m, gi, (uint32_t)vi, w);
                }
            }
            m->vgroup_active = gactive >= 0 && gactive < ng ? gactive : 0;
        }
        mesh_rebuild(m);
        if (version >= 10) { // seams (after the rebuild: they live on the edges) and pins
            unsigned ns = 0, np = 0;
            if (!read_line(f, &line, &cap) || sscanf(line, "seams %u", &ns) != 1 || !read_line(f, &line, &cap) ||
                line[0] != 's')
                FAIL(TR("Seams inválidas na malha %d."), i);
            uint32_t (*pairs)[2] = malloc(sizeof *pairs * (ns ? ns : 1));
            if (!pairs) FAIL(TR("Memória insuficiente."));
            char* p = line + 1;
            for (unsigned k = 0; k < ns * 2; k++) {
                char* end = NULL;
                unsigned long vi = strtoul(p, &end, 10);
                if (end == p || vi >= nv) {
                    free(pairs);
                    FAIL(TR("Seams inválidas na malha %d."), i);
                }
                pairs[k / 2][k % 2] = (uint32_t)vi;
                p = end;
            }
            mesh_set_seam_pairs(m, (const uint32_t(*)[2])pairs, ns, true);
            free(pairs);
            if (!read_line(f, &line, &cap) || sscanf(line, "pins %u", &np) != 1 || !read_line(f, &line, &cap) ||
                line[0] != 'p')
                FAIL(TR("Pins de UV inválidos na malha %d."), i);
            p = line + 1;
            for (unsigned k = 0; k < np; k++) {
                char* end = NULL;
                unsigned long li = strtoul(p, &end, 10);
                if (end == p || li >= m->loop_count) FAIL(TR("Pins de UV inválidos na malha %d."), i);
                m->lflag[li] |= MESH_LOOP_UV_PIN;
                p = end;
            }
        }
        unsigned nloose = 0;
        if (version >= 20 && read_optional_line(f, &line, &cap, "loose") && sscanf(line, "loose %u", &nloose) == 1) {
            if (!read_line(f, &line, &cap) || line[0] != 'l' || line[1] != 'e') FAIL(TR("Arestas soltas inválidas na malha %d."), i);
            char* p = line + 2;
            for (unsigned k = 0; k < nloose; k++) {
                char* end = NULL;
                unsigned long va = strtoul(p, &end, 10);
                if (end == p) FAIL(TR("Arestas soltas inválidas na malha %d."), i);
                p = end;
                unsigned long vb = strtoul(p, &end, 10);
                if (end == p || va >= nv || vb >= nv) FAIL(TR("Arestas soltas inválidas na malha %d."), i);
                p = end;
                mesh_add_loose_edge(m, (uint32_t)va, (uint32_t)vb);
            }
        }
        int npick = 0;
        if (version >= 13 && read_optional_line(f, &line, &cap, "pickfaces") && sscanf(line, "pickfaces %d", &npick) == 1) {
            for (int k = 0; k < npick; k++) { // faces assigned by hand to a bone (mesh picking)
                unsigned nf = 0;
                int used = 0;
                if (!read_line(f, &line, &cap) || sscanf(line, "pn %u %n", &nf, &used) != 1 || used == 0)
                    FAIL(TR("Seleção pela malha inválida na malha %d."), i);
                char pname[TL_VGROUP_NAME_LEN];
                snprintf(pname, sizeof pname, "%s", line + used);
                if (!read_line(f, &line, &cap) || line[0] != 'p' || line[1] != 'f')
                    FAIL(TR("Seleção pela malha inválida na malha %d."), i);
                char* p = line + 2;
                for (unsigned q = 0; q < nf; q++) {
                    char* end = NULL;
                    unsigned long fi = strtoul(p, &end, 10);
                    if (end == p || fi >= m->face_count) FAIL(TR("Seleção pela malha inválida na malha %d."), i);
                    if (!mesh_pick_set_face(m, (uint32_t)fi, pname)) FAIL(TR("Memória insuficiente."));
                    p = end;
                }
            }
        }
        int smode = 0, sauto = 0;
        float sangle = 30.0f;
        unsigned nsharp = 0;
        if (version >= 18 && read_optional_line(f, &line, &cap, "shade") &&
            sscanf(line, "shade %d %d %f %u", &smode, &sauto, &sangle, &nsharp) == 4) { // smooth shading
            if (smode == 1) mesh_set_smooth(m, true);
            if (smode == 2) {
                if (!read_line(f, &line, &cap) || strncmp(line, "sf ", 3) != 0 || strlen(line + 3) < m->face_count)
                    FAIL(TR("Sombreamento inválido na malha %d."), i);
                for (uint32_t fi = 0; fi < m->face_count; fi++) m->fflag[fi] = line[3 + fi] == '1' ? MESH_FACE_SMOOTH : 0;
            }
            if (nsharp) {
                if (!read_line(f, &line, &cap) || line[0] != 'h') FAIL(TR("Sombreamento inválido na malha %d."), i);
                uint32_t (*pairs)[2] = malloc(sizeof *pairs * nsharp);
                if (!pairs) FAIL(TR("Memória insuficiente."));
                char* p = line + 1;
                for (unsigned k = 0; k < nsharp * 2; k++) {
                    char* end = NULL;
                    unsigned long vi = strtoul(p, &end, 10);
                    if (end == p || vi >= nv) {
                        free(pairs);
                        FAIL(TR("Sombreamento inválido na malha %d."), i);
                    }
                    pairs[k / 2][k % 2] = (uint32_t)vi;
                    p = end;
                }
                mesh_set_sharp_pairs(m, (const uint32_t(*)[2])pairs, nsharp, true);
                free(pairs);
            }
            m->auto_smooth = sauto != 0;
            m->auto_smooth_angle = sangle * TL_PI / 180.0f;
            mesh_shading_changed(m);
        }
        int wmode = 0, wweight = 50, wkeep = 0, winfl = 0;
        float wthresh = 0.01f;
        bool wn_line = version >= 21 && read_optional_line(f, &line, &cap, "wnormal");
        if (wn_line && sscanf(line, "wnormal %d %d %f %d %d", &wmode, &wweight, &wthresh, &wkeep, &winfl) != 5)
            FAIL(TR("Weighted Normal inválido na malha %d."), i);
        if (version >= 21 && read_optional_line(f, &line, &cap, "fs")) { // face strengths
            if (strlen(line + 3) < m->face_count) FAIL(TR("Weighted Normal inválido na malha %d."), i);
            for (uint32_t fi = 0; fi < m->face_count; fi++)
                mesh_set_face_strength(m, fi, (MeshFaceStrength)(line[3 + fi] == '0' ? 0 : line[3 + fi] == '2' ? 2 : 1));
        }
        if (wn_line) {
            MeshWeightedNormal wn = { true, (uint8_t)wmode, wkeep != 0, winfl != 0, wweight, wthresh };
            mesh_set_wnormal(m, &wn);
        }
        int uv_on = 1, uv_used = 0;
        if (version >= 21 && read_optional_line(f, &line, &cap, "uvmap") && sscanf(line, "uvmap %d %n", &uv_on, &uv_used) == 1 &&
            uv_used) {
            snprintf(m->uv_name, sizeof m->uv_name, "%s", line + uv_used);
            if (!uv_on) m->no_uv = true;
        }
        for (int kind = 0; kind < 2 && version >= 29; kind++) { // edge creases, then bevel weights
            unsigned ne = 0;
            const char* tag = kind ? "ebweight" : "ecrease";
            if (!read_optional_line(f, &line, &cap, tag)) continue;
            if (sscanf(line + strlen(tag), "%u", &ne) != 1 || !read_line(f, &line, &cap))
                FAIL(TR("Dados de aresta inválidos na malha %d."), i);
            uint32_t (*pairs)[2] = malloc(sizeof *pairs * (ne + 1));
            float* vals = malloc(sizeof *vals * (ne + 1));
            if (!pairs || !vals) {
                free(pairs);
                free(vals);
                FAIL(TR("Memória insuficiente."));
            }
            char* p = line;
            unsigned k = 0;
            for (; k < ne; k++) {
                char* end = NULL;
                unsigned long a = strtoul(p, &end, 10);
                if (end == p) break;
                p = end;
                unsigned long b = strtoul(p, &end, 10);
                if (end == p) break;
                p = end;
                float val = strtof(p, &end);
                if (end == p || a >= nv || b >= nv) break;
                p = end;
                pairs[k][0] = (uint32_t)a;
                pairs[k][1] = (uint32_t)b;
                vals[k] = val;
            }
            if (kind) mesh_set_edge_bweight_pairs(m, (const uint32_t(*)[2])pairs, vals, k);
            else mesh_set_edge_crease_pairs(m, (const uint32_t(*)[2])pairs, vals, k);
            free(pairs);
            free(vals);
            if (k != ne) FAIL(TR("Dados de aresta inválidos na malha %d."), i);
        }
        if (read_optional_line(f, &line, &cap, "shapekeys")) { // v33: shape keys
            int nk = 0, active = 0, rel = 1, lock = 0, emode = 0, used = 0;
            float et = 0.0f;
            if (sscanf(line, "shapekeys %d %d %d %f %d %d %n", &nk, &active, &rel, &et, &lock, &emode, &used) < 6 || nk < 0 ||
                nk > 1000000)
                FAIL(TR("Shape keys inválidas na malha %d."), i);
            ShapeKeys* sk = shapekeys_ensure(m);
            if (!sk) FAIL(TR("Memória insuficiente."));
            if (used) snprintf(sk->name, sizeof sk->name, "%s", line + used);
            for (int k = 0; k < nk; k++) {
                float val = 0, lo = 0, hi = 1, pos = 0;
                int r = 0, mute = 0, lk = 0, interp = 0, kused = 0;
                unsigned n = 0;
                if (!read_line(f, &line, &cap) ||
                    sscanf(line, "sk %f %f %f %d %d %d %d %f %u %n", &val, &lo, &hi, &r, &mute, &lk, &interp, &pos, &n, &kused) < 9 ||
                    n > nv)
                    FAIL(TR("Shape keys inválidas na malha %d."), i);
                int ki = shapekey_add(m, kused ? line + kused : "", false);
                if (ki < 0) FAIL(TR("Memória insuficiente."));
                ShapeKey* kb = &sk->keys[ki];
                snprintf(kb->name, sizeof kb->name, "%s", kused ? line + kused : ""); // as saved
                kb->value = val;
                kb->slider_min = lo;
                kb->slider_max = hi;
                kb->relative = r >= 0 && r < nk ? r : 0;
                kb->mute = mute != 0;
                kb->lock_shape = lk != 0;
                kb->interp = (uint8_t)(interp >= 0 && interp < SK_INTERP_COUNT ? interp : 0);
                kb->pos = pos;
                kb->n = 0;
                if (!read_line(f, &line, &cap) || strncmp(line, "skg", 3) != 0) FAIL(TR("Shape keys inválidas na malha %d."), i);
                snprintf(kb->vgroup, sizeof kb->vgroup, "%s", line[3] == ' ' ? line + 4 : "");
                if (!read_line(f, &line, &cap) || line[0] != 'o') FAIL(TR("Shape keys inválidas na malha %d."), i);
                free(kb->vi);
                free(kb->d);
                kb->vi = malloc(sizeof *kb->vi * (n ? n : 1));
                kb->d = malloc(sizeof *kb->d * (n ? n : 1));
                if (!kb->vi || !kb->d) FAIL(TR("Memória insuficiente."));
                kb->cap = n ? n : 1;
                char* p = line + 1;
                for (unsigned e = 0; e < n; e++) {
                    char* end = NULL;
                    unsigned long v = strtoul(p, &end, 10);
                    if (end == p || v >= nv || (e && v <= kb->vi[e - 1])) FAIL(TR("Shape keys inválidas na malha %d."), i);
                    p = end;
                    float d[3];
                    for (int c = 0; c < 3; c++) {
                        d[c] = strtof(p, &end);
                        if (end == p) FAIL(TR("Shape keys inválidas na malha %d."), i);
                        p = end;
                    }
                    kb->vi[e] = (uint32_t)v;
                    kb->d[e] = v3(d[0], d[1], d[2]);
                    kb->n = e + 1;
                }
            }
            sk->active = active >= 0 && active < sk->count ? active : 0;
            sk->use_relative = rel != 0;
            sk->eval_time = et;
            sk->show_only = lock != 0;
            sk->edit_mode = emode != 0;
            shapekeys_touch(m);
        }
        for (;;) { // v34: the mesh's sculpt data (mask, face sets, hidden faces, remesh settings, multires)
            static const char* const tags[] = { "smask", "sfset", "shide", "sremesh", "mres" };
            bool got = false;
            for (int k = 0; k < 5 && !got; k++) got = read_optional_line(f, &line, &cap, tags[k]);
            if (!got) break;
            if (!sculpt_data_read_line(m, line, f)) FAIL(TR("Dados de sculpt inválidos na malha %d."), i);
        }
        int nattr = 0; // v48: named attributes (mesh_attr.h)
        if (read_optional_line(f, &line, &cap, "mattr") && sscanf(line, "mattr %d", &nattr) == 1 && nattr > 0) {
            AttrLineCtx ac = { f, &line, &cap };
            if (!mesh_attrs_read(m, nattr, attr_read_line, &ac)) FAIL(TR("Atributos inválidos na malha %d."), i);
        }
    }

    if (read_optional_line(f, &line, &cap, "shgroups")) { // v107: the shader node groups, before the trees using them
        int ng = 0;
        if (sscanf(line, "shgroups %d", &ng) != 1 || ng < 0 || ng > 100000) FAIL(TR("Grupos de nós inválidos."));
        for (int i = 0; i < ng; i++)
            if (!load_shader_group(f, version, &line, &cap, out, err, err_cap)) goto done;
    }
    if (version >= 5) {
        int nm = 0;
        if (!read_line(f, &line, &cap) || sscanf(line, "materials %d", &nm) != 1 || nm < 0 || !scene_reserve_materials(out, nm))
            FAIL(TR("Linha 'materials' inválida."));
        for (int i = 0; i < nm; i++) {
            out->material_count = i + 1; // freed by scene_clear on failure
            if (!load_material(f, version, &line, &cap, &out->materials[i], err, err_cap)) goto done;
        }
        if (out->render.world_volume >= nm) out->render.world_volume = -1;
    }
    if (read_optional_line(f, &line, &cap, "world")) { // v54
        int samp = 0, mres = 0, has = 0, pos = 0;
        if (sscanf(line, "world %d %d %d %n", &samp, &mres, &has, &pos) < 3) FAIL(TR("Linha 'world' inválida."));
        out->world.sampling = samp >= 0 && samp <= WORLD_SAMPLING_NONE ? samp : WORLD_SAMPLING_AUTO;
        out->world.map_resolution = mres >= 0 && mres <= WORLD_MAP_MAX ? mres : 0;
        snprintf(out->world.name, sizeof out->world.name, "%s", pos > 0 ? line + pos : "World");
        if (has) {
            Material wm;
            memset(&wm, 0, sizeof wm);
            if (!load_material(f, version, &line, &cap, &wm, err, err_cap)) {
                material_free(&wm);
                goto done;
            }
            out->world.tree = wm.tree; // the material's tree becomes the World's
        }
        if (read_optional_line(f, &line, &cap, "storm")) { // v87: the World's weather and its keyed strikes
            storm_read_line(line, &out->world.storm);
            while (read_optional_line(f, &line, &cap, "skey")) storm_read_line(line, &out->world.storm);
        }
    }

    if (version >= 11) {
        if (!read_line(f, &line, &cap) || sscanf(line, "actions %d", &nact) != 1 || nact < 0 || nact > 10000000)
            FAIL(TR("Linha 'actions' inválida."));
        act_of = malloc(sizeof *act_of * (size_t)(nact ? nact : 1));
        if (!act_of) FAIL(TR("Memória insuficiente."));
        for (int i = 0; i < nact; i++) act_of[i] = -1;
        if (!load_actions(f, &line, &cap, out, act_of, nact)) FAIL(TR("Actions (keyframes) inválidas."));
        if (read_optional_line(f, &line, &cap, "sceneact")) { // v94: the scene's own curves (animprop.h)
            int sa = -1;
            if (sscanf(line, "sceneact %d", &sa) == 1 && sa >= 0 && sa < nact) out->scene_anim_action = act_of[sa];
        }
        if (!load_layers(f, &line, &cap, out)) FAIL(TR("Camadas de animação inválidas."));
        if (!read_line(f, &line, &cap) || sscanf(line, "graphs %d", &ngraph) != 1 || ngraph < 0 || ngraph > 100000)
            FAIL(TR("Linha 'graphs' inválida."));
        graph_of = malloc(sizeof *graph_of * (size_t)(ngraph ? ngraph : 1));
        if (!graph_of) FAIL(TR("Memória insuficiente."));
        for (int i = 0; i < ngraph; i++) graph_of[i] = -1;
        if (!load_graphs(f, &line, &cap, out, act_of, nact, graph_of, ngraph)) FAIL(TR("AnimGraph inválido."));
    }

    if (version >= 8) {
        int na = 0;
        if (!read_line(f, &line, &cap) || sscanf(line, "armatures %d", &na) != 1 || na < 0 || !scene_reserve_armatures(out, na))
            FAIL(TR("Linha 'armatures' inválida."));
        arm_of = malloc(sizeof *arm_of * (size_t)(na ? na : 1));
        if (!arm_of) FAIL(TR("Memória insuficiente."));
        arm_count = na;
        for (int i = 0; i < na; i++) arm_of[i] = -1;
        for (int i = 0; i < na; i++) {
            int nb = 0, act = -1, rest = 0, disp = 0, names = 0, axes = 0, front = 0;
            if (!read_line(f, &line, &cap) ||
                sscanf(line, "armature %d %d %d %d %d %d %d", &nb, &act, &rest, &disp, &names, &axes, &front) != 7 || nb < 0)
                FAIL(TR("Armature %d inválida."), i);
            int ai = scene_alloc_armature(out);
            if (ai < 0) FAIL(TR("Memória insuficiente."));
            arm_of[i] = ai;
            Armature* a = &out->armatures[ai];
            a->rest_position = rest != 0;
            a->display = disp == ARM_STICK || (disp == ARM_BBONE && version >= 15) ? disp : ARM_OCTAHEDRAL;
            a->show_names = names != 0;
            a->show_axes = axes != 0;
            a->in_front = front != 0;
            if (version >= 11) {
                int nc = 0, cact = 0, shapes = 0;
                if (!read_line(f, &line, &cap) || sscanf(line, "collections %d %d %d", &nc, &cact, &shapes) != 3 || nc < 0 ||
                    nc > TL_MAX_BONE_COLLECTIONS)
                    FAIL(TR("Armature %d inválida."), i);
                a->show_shapes = shapes != 0;
                for (int c = 0; c < nc; c++) {
                    int vis = 1;
                    char cname[TL_BONE_NAME_LEN];
                    if (!read_line(f, &line, &cap) || sscanf(line, "bc %d", &vis) != 1 ||
                        !read_name_line(f, &line, &cap, "bcn", cname, sizeof cname))
                        FAIL(TR("Armature %d inválida."), i);
                    int ci = armature_collection_add(a, cname);
                    if (ci >= 0) a->collections[ci].visible = vis != 0;
                    int pshow = 1, prow = 0;
                    if (version >= 73 && read_optional_line(f, &line, &cap, "bcp") && sscanf(line, "bcp %d %d", &pshow, &prow) == 2 &&
                        ci >= 0) {
                        a->collections[ci].panel_show = pshow != 0;
                        a->collections[ci].panel_row = (int16_t)prow;
                    }
                }
                a->collection_active = cact >= 0 && cact < a->collection_count ? cact : 0;
            }
            if (version >= 12) { // optional: read only when the next line is it
                long at = ftell(f);
                int ex = 0, px = 0, rel = 0;
                if (read_line(f, &line, &cap) && sscanf(line, "mirror %d %d %d", &ex, &px, &rel) == 3) {
                    a->use_mirror_x = ex != 0;
                    a->pose_mirror_x = px != 0;
                    a->pose_mirror_relative = rel != 0;
                } else {
                    fseek(f, at, SEEK_SET);
                }
            }
            int pick_on = 0;
            if (version >= 13 && read_optional_line(f, &line, &cap, "meshpick") && sscanf(line, "meshpick %d", &pick_on) == 1)
                a->mesh_pick = pick_on != 0;
            if (read_optional_line(f, &line, &cap, "armdyn") && !rigphys_read_line(line, a, NULL))
                FAIL(TR("Física da armature %d inválida."), i);
            if (read_optional_line(f, &line, &cap, "armsim") && !rigphys_read_line(line, a, NULL)) // v86
                FAIL(TR("Física da armature %d inválida."), i);
            int generated = 0, tn = 0;
            if (version >= 16 && read_optional_line(f, &line, &cap, "autorig") &&
                sscanf(line, "autorig %d%n", &generated, &tn) == 1) {
                a->autorig_rig = generated != 0;
                snprintf(a->autorig_target, sizeof a->autorig_target, "%s", line[tn] == ' ' ? line + tn + 1 : "");
            }
            if (version >= 26 && !load_picker(f, &line, &cap, a)) FAIL(TR("Seletor de personagem inválido na armature %d."), i);
            if (version >= 89 && !load_face_board(f, &line, &cap, a)) FAIL(TR("Controles faciais inválidos na armature %d."), i);
            if (!load_charmap(f, &line, &cap, a)) FAIL(TR("Definição de personagem inválida na armature %d."), i);
            for (int b = 0; b < nb; b++) {
                int parent = -1, conn = 0, deform = 1, hide = 0, sel = 0, selh = 0, selt = 0, used = 0;
                vec3 head, tail;
                float roll = 0, env = 0, rh = 0, rt = 0, ew = 0;
                if (!read_line(f, &line, &cap) ||
                    sscanf(line, "bone %d %f %f %f %f %f %f %f %d %d %d %d %d %d %f %f %f %f %n", &parent, &head.x, &head.y,
                           &head.z, &tail.x, &tail.y, &tail.z, &roll, &conn, &deform, &hide, &sel, &selh, &selt, &env, &rh,
                           &rt, &ew, &used) != 18 || used == 0)
                    FAIL(TR("Osso inválido na armature %d."), i);
                int bi = armature_add_bone(a, line + used, head, tail);
                if (bi < 0) FAIL(TR("Memória insuficiente."));
                Bone* bone = &a->bones[bi];
                snprintf(bone->name, sizeof bone->name, "%s", line + used); // as saved (unique already)
                bone->parent = parent >= 0 && parent < nb ? parent : -1;
                bone->roll = roll;
                bone->connected = conn != 0 && bone->parent >= 0;
                bone->deform = deform != 0;
                bone->hide = hide != 0;
                bone->select = sel != 0;
                bone->select_head = selh != 0;
                bone->select_tail = selt != 0;
                bone->env_dist = env;
                bone->rad_head = rh;
                bone->rad_tail = rt;
                bone->env_weight = ew;
                if (!read_line(f, &line, &cap) ||
                    sscanf(line, "pose %f %f %f %f %f %f %f %f %f %f", &bone->loc.x, &bone->loc.y, &bone->loc.z,
                           &bone->quat[0], &bone->quat[1], &bone->quat[2], &bone->quat[3], &bone->scale.x, &bone->scale.y,
                           &bone->scale.z) != 10)
                    FAIL(TR("Osso inválido na armature %d."), i);
                if (version >= 11) {
                    if (!load_bone_rig(f, &line, &cap, bone)) FAIL(TR("Osso inválido na armature %d."), i);
                    if (version >= 13 && read_optional_line(f, &line, &cap, "pick"))
                        snprintf(bone->pick_bone, sizeof bone->pick_bone, "%s", line[4] ? line + 5 : "");
                    if (version >= 15 && !load_bone_bbone(f, &line, &cap, bone)) FAIL(TR("Osso inválido na armature %d."), i);
                    if (version >= 16 && !load_bone_autorig(f, &line, &cap, bone)) FAIL(TR("Osso inválido na armature %d."), i);
                    if (version >= 20 && !load_bone_shape(f, &line, &cap, bone)) FAIL(TR("Osso inválido na armature %d."), i);
                    if (version >= 26 && !load_bone_ik(f, &line, &cap, bone)) FAIL(TR("Osso inválido na armature %d."), i);
                    if (version >= 87 && read_optional_line(f, &line, &cap, "boneinh")) {
                        int inh[5] = { 0, 0, 0, 0, 0 };
                        if (sscanf(line, "boneinh %d %d %d %d %d", &inh[0], &inh[1], &inh[2], &inh[3], &inh[4]) < 4)
                            FAIL(TR("Osso inválido na armature %d."), i);
                        bone->inherit_scale = (uint8_t)(inh[0] >= 0 && inh[0] < BONE_INHERIT_SCALE_COUNT ? inh[0] : 0);
                        bone->hinge = inh[1] != 0;
                        bone->no_local_location = inh[2] != 0;
                        bone->relative_parent = inh[3] != 0;
                        bone->rot_order = (uint8_t)(inh[4] >= 0 && inh[4] < 7 ? inh[4] : 0);
                    }
                    if (version >= 101 && read_optional_line(f, &line, &cap, "bonesel")) bone->hide_select = true; // Selectable off
                    while (read_optional_line(f, &line, &cap, "bonedyn") || read_optional_line(f, &line, &cap, "bonesim") ||
                           read_optional_line(f, &line, &cap, "bonetis"))
                        if (!rigphys_read_line(line, NULL, bone)) FAIL(TR("Física do osso '%s' inválida."), bone->name);
                    continue;
                }
                int nkeys = 0;
                if (!read_line(f, &line, &cap) || sscanf(line, "keys %d", &nkeys) != 1 || nkeys < 0 || nkeys > 1000000)
                    FAIL(TR("Keyframes inválidos no osso '%s'."), bone->name);
                if (!nkeys) continue;
                LegacyBoneKeys* lk = realloc(legacy, sizeof *lk * (size_t)(legacy_count + 1));
                if (!lk) FAIL(TR("Memória insuficiente."));
                legacy = lk;
                lk = &legacy[legacy_count++];
                lk->arm = ai;
                snprintf(lk->bone, sizeof lk->bone, "%s", bone->name);
                lk->count = 0;
                lk->keys = calloc((size_t)nkeys, sizeof *lk->keys);
                if (!lk->keys) FAIL(TR("Memória insuficiente."));
                for (int k = 0; k < nkeys; k++) {
                    if (!read_line(f, &line, &cap) || !read_legacy_key(line, &lk->keys[k], true))
                        FAIL(TR("Keyframes inválidos no osso '%s'."), bone->name);
                    lk->count++;
                }
            }
            a->active = act >= 0 && act < a->bone_count ? act : -1;
            armature_update(a);
        }
    }

    // v32: the curves (an optional block before the objects)
    if (read_optional_line(f, &line, &cap, "curves")) { // in any version (files rewritten by tests with an older header)
        if (sscanf(line, "curves %d", &curve_count) != 1 || curve_count < 0 || !scene_reserve_curves(out, curve_count))
            FAIL(TR("Curvas inválidas."));
        curve_of = malloc(sizeof *curve_of * (size_t)(curve_count ? curve_count : 1));
        if (!curve_of) FAIL(TR("Memória insuficiente."));
        for (int i = 0; i < curve_count; i++) {
            int ci = scene_alloc_curve(out);
            curve_of[i] = ci;
            if (ci < 0 || !curve_read_text(f, &out->curves[ci])) {
                FAIL(TR("Curva %d inválida."), i);
            }
        }
    }
    // v37: the hairs (an optional block after the curves)
    if (read_optional_line(f, &line, &cap, "hairs")) {
        if (sscanf(line, "hairs %d", &hair_count) != 1 || hair_count < 0 || !scene_reserve_hairs(out, hair_count))
            FAIL(TR("Hair inválido."));
        hair_of = malloc(sizeof *hair_of * (size_t)(hair_count ? hair_count : 1));
        if (!hair_of) FAIL(TR("Memória insuficiente."));
        for (int i = 0; i < hair_count; i++) {
            int hi = scene_alloc_hair(out);
            hair_of[i] = hi;
            if (hi < 0 || !hair_read_text(f, &out->hairs[hi])) FAIL(TR("Hair %d inválido."), i);
            out->hairs[hi].refcount = 0;
        }
    }
    // v45: the volume objects' data (an optional block after the hairs)
    if (read_optional_line(f, &line, &cap, "volumes")) {
        if (sscanf(line, "volumes %d", &vol_count) != 1 || vol_count < 0 || !scene_reserve_volumes(out, vol_count))
            FAIL(TR("Volume inválido."));
        vol_of = malloc(sizeof *vol_of * (size_t)(vol_count ? vol_count : 1));
        if (!vol_of) FAIL(TR("Memória insuficiente."));
        for (int i = 0; i < vol_count; i++) {
            int vi = scene_alloc_volume(out);
            vol_of[i] = vi;
            if (vi < 0 || !volume_read_text(f, &out->volumes[vi])) FAIL(TR("Volume %d inválido."), i);
            out->volumes[vi].refcount = 0;
        }
    }
    // v106: Grease Pencil data and the Draw Mode's settings
    if (version >= 106 && read_optional_line(f, &line, &cap, "gpencils")) {
        if (sscanf(line, "gpencils %d", &gp_count) != 1 || gp_count < 0 || gp_count > 100000 ||
            !scene_reserve_gpencils(out, gp_count))
            FAIL(TR("Grease Pencil inválido."));
        gp_of = malloc(sizeof *gp_of * (size_t)(gp_count ? gp_count : 1));
        if (!gp_of) FAIL(TR("Memória insuficiente."));
        for (int i = 0; i < gp_count; i++) {
            int gi = scene_alloc_gpencil(out);
            gp_of[i] = gi;
            if (gi < 0 || !gp_data_read_text(f, &out->gpencils[gi])) FAIL(TR("Grease Pencil inválido."));
            out->gpencils[gi].refcount = 0;
        }
    }
    if (version >= 106 && read_optional_line(f, &line, &cap, "gptool")) {
        GpToolSettings* t = scene_gp_tool(out);
        if (!t) FAIL(TR("Memória insuficiente."));
        int tool, pr, ps, em, place, plane, additive;
        float radius, strength, erase, spacing;
        int used = 0;
        if (sscanf(line, "gptool %d %f %f %d %d %f %d %d %d %d %f%n", &tool, &radius, &strength, &pr, &ps, &erase, &em, &place,
                   &plane, &additive, &spacing, &used) == 11) {
            t->tool = (uint8_t)(tool >= 0 && tool < GP_TOOL_COUNT ? tool : GP_TOOL_DRAW);
            if (radius > 0.0f && radius < 10000.0f) t->radius_px = radius;
            if (strength >= 0.0f && strength <= 1.0f) t->strength = strength;
            t->pressure_radius = pr != 0;
            t->pressure_strength = ps != 0;
            if (erase > 0.0f && erase < 10000.0f) t->erase_radius_px = erase;
            t->erase_mode = (uint8_t)(em >= 0 && em < GP_ERASE_MODE_COUNT ? em : GP_ERASE_POINT);
            t->placement = (uint8_t)(place >= 0 && place < GP_PLACE_COUNT ? place : GP_PLACE_ORIGIN);
            t->plane = (uint8_t)(plane >= 0 && plane < GP_PLANE_COUNT ? plane : GP_PLANE_FRONT);
            t->additive = additive != 0;
            if (spacing >= 0.0f && spacing < 1000.0f) t->spacing_px = spacing;
            // Onda 2's fields (a line without them keeps the defaults, and so does a value out of its range)
            int stabilize, post, steps, active_only = 0, tail_used = 0;
            float reach, factor, active, smooth, simplify;
            int tail = sscanf(line + used, "%d %f %f %f %d %f %d %f %d%n", &stabilize, &reach, &factor, &active, &post, &smooth,
                              &steps, &simplify, &active_only, &tail_used);
            // the Fill tool's 9 go on from there (the same rule)
            int dilate, mode, collide, aids, layers, level;
            float precision, thickness, gap;
            if (tail == 9 && tail_used > 0 &&
                sscanf(line + used + tail_used, "%f %d %f %f %d %d %d %d %d", &precision, &dilate, &thickness, &gap, &mode,
                       &collide, &aids, &layers, &level) == 9) {
                GpFillSettings* fl = &t->fill;
                if (precision >= 0.05f && precision <= 8.0f) fl->precision = precision;
                if (dilate >= -40 && dilate <= 40) fl->dilate_px = dilate;
                if (thickness >= 1.0f && thickness <= 500.0f) fl->thickness_px = thickness;
                if (gap >= 0.0f && gap <= 100.0f) fl->gap_px = gap;
                if (mode >= 0 && mode < GP_FILL_EXTEND_COUNT) fl->gap_mode = (uint8_t)mode;
                fl->collide = collide == 1;
                fl->show_aids = aids == 1;
                if (layers >= 0 && layers < GP_FILL_LAYERS_COUNT) fl->layers = (uint8_t)layers;
                if (level >= 0 && level <= 10) fl->simplify = (uint8_t)level;
            }
            if (tail >= 8) {
                t->erase_active_only = tail >= 9 && active_only == 1;
                t->use_stabilizer = stabilize != 0;
                if (reach >= 10.0f && reach <= 200.0f) t->stabilizer_radius_px = reach;
                if (factor >= 0.5f && factor <= 0.99f) t->stabilizer_factor = factor;
                if (active >= 0.0f && active <= 1.0f) t->active_smooth = active;
                t->use_postprocess = post != 0;
                if (smooth >= 0.0f && smooth <= 2.0f) t->post_smooth = smooth;
                if (steps >= 1 && steps <= 3) t->post_smooth_steps = (uint8_t)steps;
                if (simplify >= 0.0f && simplify <= 10.0f) t->simplify_px = simplify;
            }
        }
    }
    int count = 0, active = -1;
    if (!read_line(f, &line, &cap) || sscanf(line, "objects %d active %d", &count, &active) != 2 || count < 0 ||
        !scene_reserve_objects(out, count))
        FAIL(TR("Linha 'objects' inválida."));
    task_step(0.85f);
    if (task_cancelled()) FAIL(TR("Abertura cancelada."));
    for (int i = 0; i < count; i++) {
        int type = 0, mesh = -1, visible = 1, selected = 0, consumed = 0;
        vec3 loc, rot, scale;
        float col[3], lens, power, lcol[3], radius = 0.1f;
        if (!read_line(f, &line, &cap)) FAIL(TR("Objeto %d inválido."), i);
        int fields = sscanf(line, "o %d %d %f %f %f %f %f %f %f %f %f %f %f %f %d %d %f %f %f %f %f %n", &type, &mesh, &loc.x,
                            &loc.y, &loc.z, &rot.x, &rot.y, &rot.z, &scale.x, &scale.y, &scale.z, &col[0], &col[1], &col[2],
                            &visible, &selected, &lens, &power, &lcol[0], &lcol[1], &lcol[2], &consumed);
        if (fields != 21) FAIL(TR("Objeto %d inválido."), i);
        if (version >= 2) { // light radius comes right before the name
            int more = 0;
            if (sscanf(line + consumed, "%f %n", &radius, &more) != 1) FAIL(TR("Objeto %d inválido."), i);
            consumed += more;
        }
        if (type == OBJ_CURVE && version < 32) FAIL(TR("Tipo de objeto inválido."));
        if (type == OBJ_HAIR && version < 37) FAIL(TR("Tipo de objeto inválido."));
        if (type == OBJ_VOLUME && version < 45) FAIL(TR("Tipo de objeto inválido."));
        if (type == OBJ_GPENCIL && version < 106) FAIL(TR("Tipo de objeto inválido."));
        if (type < OBJ_MESH || type >= (version >= 8 ? OBJ_TYPE_COUNT : OBJ_LIGHT + 1)) FAIL(TR("Tipo de objeto inválido."));
        if (type == OBJ_MESH && (mesh < 0 || mesh >= mesh_count)) FAIL(TR("Objeto %d aponta para uma malha inexistente."), i);
        const char* name = line + consumed;
        Object* o = scene_new_object(out, (ObjectType)type, NULL, loc); // the file's name, as saved
        if (!o) FAIL(TR("Objetos demais no arquivo."));
        snprintf(o->name, sizeof o->name, "%s", name[0] ? name : "Object");
        o->rot = rot;
        o->scale = scale;
        memcpy(o->color, col, sizeof col);
        o->visible = visible != 0;
        o->hide = visible == 0; // the own eye (v40: collections may hide it too)
        o->selected = selected != 0;
        o->cam_lens_mm = lens;
        o->light_power_w = power;
        memcpy(o->light_color, lcol, sizeof lcol);
        o->light_radius = radius >= 0.0f ? radius : 0.0f;
        o->mesh = type == OBJ_MESH ? slot_of[mesh] : -1;
        if (o->mesh >= 0) out->meshes[o->mesh].refcount++;
        if (version >= 5) {
            int smooth = 0, act = 0, ns = 0, used = 0;
            if (!read_line(f, &line, &cap) || sscanf(line, "slots %d %d %d %n", &smooth, &act, &ns, &used) != 3 || ns < 0 ||
                ns > TL_MAX_SLOTS)
                FAIL(TR("Slots de material inválidos no objeto %d."), i);
            if (version < 18 && smooth && o->mesh >= 0) mesh_set_smooth(&out->meshes[o->mesh], true); // was per object
            o->slot_count = ns;
            o->active_slot = act >= 0 && act < ns ? act : 0;
            const char* q = line + used;
            for (int k = 0; k < ns; k++) {
                char* end = NULL;
                long mi = strtol(q, &end, 10);
                if (end == q) FAIL(TR("Slots de material inválidos no objeto %d."), i);
                o->mat_slots[k] = mi >= 0 && mi < out->material_count ? (int)mi : -1;
                q = end;
            }
        }
        if (version >= 6 && type == OBJ_LIGHT) {
            int lt = 0, shape = 0;
            float spot = 0, blend = 0, angle = 0, sx = 0, sy = 0;
            if (!read_line(f, &line, &cap) ||
                sscanf(line, "light %d %f %f %f %d %f %f", &lt, &spot, &blend, &angle, &shape, &sx, &sy) != 7 ||
                lt < LIGHT_POINT || lt > LIGHT_AREA || shape < AREA_SQUARE || shape > AREA_ELLIPSE)
                FAIL(TR("Luz inválida no objeto %d."), i);
            o->light_type = lt;
            o->light_spot_size = spot;
            o->light_spot_blend = blend;
            o->light_angle = angle;
            o->light_shape = shape;
            o->light_size = sx;
            o->light_size_y = sy;
        }
        if (version >= 8) {
            if (type == OBJ_ARMATURE) {
                int ai = -1;
                if (!read_line(f, &line, &cap) || sscanf(line, "arm %d", &ai) != 1 || ai < 0 || ai >= arm_count)
                    FAIL(TR("Objeto %d aponta para uma armature inexistente."), i);
                o->armature = arm_of[ai];
                out->armatures[o->armature].refcount++;
            }
            if (type == OBJ_EMPTY &&
                (!read_line(f, &line, &cap) || sscanf(line, "empty %f", &o->empty_size) != 1 || !(o->empty_size >= 0.0f)))
                FAIL(TR("Objeto %d inválido."), i);
            if (type == OBJ_CURVE) {
                int ci = -1;
                if (!read_line(f, &line, &cap) || sscanf(line, "curve %d", &ci) != 1 || ci < 0 || ci >= curve_count) {
                    FAIL(TR("Objeto %d aponta para uma curva inexistente."), i);
                }
                o->curve = curve_of[ci];
                out->curves[o->curve].refcount++;
            }
            if (type == OBJ_HAIR) {
                int hi = -1;
                if (!read_line(f, &line, &cap) || sscanf(line, "hair %d", &hi) != 1 || hi < 0 || hi >= hair_count)
                    FAIL(TR("Objeto %d aponta para um hair inexistente."), i);
                o->hair = hair_of[hi];
                out->hairs[o->hair].refcount++;
            }
            if (type == OBJ_VOLUME) {
                int vi = -1;
                if (!read_line(f, &line, &cap) || sscanf(line, "volume %d", &vi) != 1 || vi < 0 || vi >= vol_count)
                    FAIL(TR("Objeto %d aponta para um volume inexistente."), i);
                o->volume = vol_of[vi];
                out->volumes[o->volume].refcount++;
            }
            if (type == OBJ_GPENCIL) {
                int gi = -1;
                if (!read_line(f, &line, &cap) || sscanf(line, "gpencil %d", &gi) != 1 || gi < 0 || gi >= gp_count)
                    FAIL(TR("Grease Pencil inválido."));
                o->gpencil = gp_of[gi];
                out->gpencils[o->gpencil].refcount++;
            }
            int parent = -1, ptype = 0, used = 0, mod = 0, def = -1;
            float* pm = o->parent_inv.m;
            if (!read_line(f, &line, &cap) ||
                sscanf(line, "parent %d %d %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %n", &parent, &ptype, &pm[0],
                       &pm[1], &pm[2], &pm[3], &pm[4], &pm[5], &pm[6], &pm[7], &pm[8], &pm[9], &pm[10], &pm[11], &pm[12],
                       &pm[13], &pm[14], &pm[15], &used) != 18)
                FAIL(TR("Parentesco inválido no objeto %d."), i);
            o->parent = parent >= 0 && parent < count && parent != i ? parent : -1; // validated again below
            o->parent_type = ptype == PARENT_BONE ? PARENT_BONE : PARENT_OBJECT;
            snprintf(o->parent_bone, sizeof o->parent_bone, "%s", used ? line + used : "");
            used = 0;
            if (!read_line(f, &line, &cap) || sscanf(line, "modifier %d %d %n", &mod, &def, &used) < 2)
                FAIL(TR("Modificador inválido no objeto %d."), i);
            o->deform_modifier = mod != 0 && type == OBJ_MESH;
            o->deform_armature = def >= 0 && def < count ? def : -1;
            if (version >= 9 && used > 0 && line[used]) snprintf(o->deform_name, sizeof o->deform_name, "%s", line + used);
            if (version >= 87 && read_optional_line(f, &line, &cap, "modpv")) o->deform_preserve_volume = type == OBJ_MESH;
            if (version >= 92 && read_optional_line(f, &line, &cap, "moddqb") && strlen(line) > 7)
                snprintf(o->deform_dq_blend, sizeof o->deform_dq_blend, "%s", line + 7);
            int con = 0, cint = 0, cfw = 0, cup = 0;
            used = 0;
            if (version >= 17 && read_optional_line(f, &line, &cap, "meshcache") &&
                sscanf(line, "meshcache %d %d %d %d %n", &con, &cint, &cfw, &cup, &used) >= 4) {
                o->cache_modifier = type == OBJ_MESH;
                o->cache_on = con != 0;
                o->cache_interpolate = cint != 0;
                o->cache_forward = (int8_t)(cfw >= 0 && cfw < 6 ? cfw : 5);
                o->cache_up = (int8_t)(cup >= 0 && cup < 6 ? cup : 1);
                snprintf(o->cache_name, sizeof o->cache_name, "%s", used > 0 ? line + used : "MeshSequenceCache");
                if (read_optional_line(f, &line, &cap, "cachepath"))
                    io_path_load(line[9] ? line + 10 : "", o->cache_path, sizeof o->cache_path);
                if (read_optional_line(f, &line, &cap, "cacheobj"))
                    snprintf(o->cache_object, sizeof o->cache_object, "%s", line[8] ? line + 9 : "");
            }
            int dtype = 0, hrender = 0;
            if (read_optional_line(f, &line, &cap, "display") && sscanf(line, "display %d %d", &dtype, &hrender) == 2) {
                o->display_type = (uint8_t)(dtype >= 0 && dtype <= DISPLAY_BOUNDS ? dtype : 0);
                o->hide_render = hrender != 0;
            }
            int nmods = 0;
            if (read_optional_line(f, &line, &cap, "mods") && sscanf(line, "mods %d", &nmods) == 1) {
                if (nmods < 0 || nmods > TL_MOD_MAX_PER_OBJECT) FAIL(TR("Modificadores inválidos no objeto %d."), i);
                for (int k = 0; k < nmods; k++) {
                    char tid[64] = "";
                    unsigned flags = 0;
                    int used = 0;
                    if (!read_line(f, &line, &cap) || sscanf(line, "md %63s %u %n", tid, &flags, &used) < 2)
                        FAIL(TR("Modificadores inválidos no objeto %d."), i);
                    int t = modifier_type_from_id(tid);
                    Modifier md;
                    modifier_defaults(&md, t >= 0 ? t : 0);
                    md.object = i;
                    md.flags = flags;
                    if (used > 0 && line[used]) snprintf(md.name, sizeof md.name, "%s", line + used);
                    if (!read_line(f, &line, &cap) || strncmp(line, "mp", 2) != 0) FAIL(TR("Modificadores inválidos no objeto %d."), i);
                    modifier_set_params(&md, line[2] ? line + 3 : "");
                    if (t < 0 || type != OBJ_MESH || t == MOD_WEIGHTED_NORMAL) continue; // a type this version doesn't know
                    if (t == MOD_ARMATURE && !o->deform_modifier) continue;
                    if (t == MOD_MESH_SEQUENCE_CACHE && !o->cache_modifier) continue;
                    if (!mods_append_loaded(out, &md)) FAIL(TR("Memória insuficiente"));
                }
            }
        }
        // v36: force field and collision
        if (read_optional_line(f, &line, &cap, "pfield")) phys_field_set_params(&o->field, line[6] ? line + 7 : "");
        if (read_optional_line(f, &line, &cap, "pcoll")) phys_collision_set_params(&o->collision, line[5] ? line + 6 : "");
        if (read_optional_line(f, &line, &cap, "prigid")) { // v42
            rigid_body_defaults(&o->rigid, RB_ACTIVE);
            rigid_body_set_params(&o->rigid, line[6] ? line + 7 : "");
        }
        if (read_optional_line(f, &line, &cap, "psmoke")) { // v45
            smoke_object_defaults(&o->smoke);
            smoke_object_set_params(&o->smoke, line[6] ? line + 7 : "");
        }
        if (read_optional_line(f, &line, &cap, "plight")) light_settings_set_params(&o->lx, line[6] ? line + 7 : ""); // v56
        if (read_optional_line(f, &line, &cap, "plvol")) light_volumetric_parse(&o->lx.vol, line[5] ? line + 6 : ""); // v84
        load_refs(f, &line, &cap, o); // v71
        if (read_optional_line(f, &line, &cap, "pcamera")) camera_settings_parse(&o->cam, line[7] ? line + 8 : ""); // v60
        if (read_optional_line(f, &line, &cap, "pcamfocus")) { // v60
            const char* p = line + 9;
            if (*p == ' ') p++;
            snprintf(o->cam.focus_object, sizeof o->cam.focus_object, "%s", p);
        }
        if (read_optional_line(f, &line, &cap, "pcamfocusb")) // the focus object's bone (Blender's focus_subtarget)
            snprintf(o->cam.focus_bone, sizeof o->cam.focus_bone, "%s", line[10] ? line + 11 : "");
        if (read_optional_line(f, &line, &cap, "prlayer")) { // v80: shadow catcher, holdout
            int sc = 0, ho = 0;
            sscanf(line, "prlayer %d %d", &sc, &ho);
            o->is_shadow_catcher = sc != 0, o->is_holdout = ho != 0;
        }
        if (read_optional_line(f, &line, &cap, "orain")) { // v87: under the rain
            int md = 0;
            sscanf(line, "orain %d %f %f", &md, &o->rain.dry_time, &o->rain.porosity);
            o->rain.mode = (uint8_t)(md >= OBJ_RAIN_AUTO && md <= OBJ_RAIN_DRY ? md : OBJ_RAIN_AUTO);
        }
        if (read_optional_line(f, &line, &cap, "okeyplane")) { // v104: the key's image plane
            int sh = 0, cs = 1, rc = 1, ly = -1;
            float dist = 3.0f;
            keyplane_default(&o->keyplane);
            if (sscanf(line, "okeyplane %d %d %d %f %d", &sh, &cs, &rc, &dist, &ly) >= 4) {
                o->keyplane.on = true;
                o->keyplane.shading = (uint8_t)(sh >= 0 && sh < KP_SHADE_COUNT ? sh : KP_SHADE_LIT);
                o->keyplane.cast_shadow = cs != 0;
                o->keyplane.receive_shadow = rc != 0;
                o->keyplane.distance = dist > 1e-3f ? dist : 3.0f;
                o->keyplane.layer = ly;
                const char* tab = strchr(line, '\t');
                snprintf(o->keyplane.mask, sizeof o->keyplane.mask, "%s", tab ? tab + 1 : "");
            }
        }
        if (read_optional_line(f, &line, &cap, "okpbr")) { // v105: the key plane's PBR maps
            float st = 1.0f;
            if (sscanf(line, "okpbr %f", &st) == 1 && st > 0 && st <= 10) o->keyplane.pbr_normal = st;
            const char* tab = strchr(line, '\t');
            snprintf(o->keyplane.pbr_dir, sizeof o->keyplane.pbr_dir, "%s", tab ? tab + 1 : "");
        }
        if (read_optional_line(f, &line, &cap, "okparea")) // v104: an area of a key plane
            snprintf(o->keyplane_area, sizeof o->keyplane_area, "%s", line[7] ? line + 8 : "");
        if (version >= 11) {
            int gi = -1, on = 0, nl = 0, used = 0;
            if (!read_line(f, &line, &cap) || sscanf(line, "anim %d %d %d %n", &gi, &on, &nl, &used) != 3 || nl < 0 ||
                nl > TL_MAX_ANIM_LAYERS)
                FAIL(TR("Animação inválida no objeto %d."), i);
            o->anim_graph = gi >= 0 && gi < ngraph ? graph_of[gi] : -1;
            o->anim_graph_on = on != 0 && o->anim_graph >= 0;
            const char* q = line + used;
            for (int l = 0; l < nl; l++) {
                char* end = NULL;
                long ai = strtol(q, &end, 10);
                if (end == q) FAIL(TR("Animação inválida no objeto %d."), i);
                q = end;
                if (l < out->layer_count) o->layer_action[l] = ai >= 0 && ai < nact ? act_of[ai] : -1;
            }
        } else if (version >= 4) {
            int nkeys = 0;
            if (!read_line(f, &line, &cap) || sscanf(line, "keys %d", &nkeys) != 1 || nkeys < 0 || nkeys > 1000000)
                FAIL(TR("Keyframes inválidos no objeto %d."), i);
            LegacyKey* keys = calloc((size_t)(nkeys ? nkeys : 1), sizeof *keys);
            if (!keys) FAIL(TR("Memória insuficiente."));
            for (int k = 0; k < nkeys; k++)
                if (!read_line(f, &line, &cap) || !read_legacy_key(line, &keys[k], false)) {
                    free(keys);
                    FAIL(TR("Keyframe inválido no objeto %d."), i);
                }
            legacy_to_action(out, out->object_count - 1, "", keys, nkeys);
            free(keys);
        }
    }
    // v8-v10 bone keys: into the action of the (first) object of their armature.
    for (int k = 0; k < legacy_count; k++)
        for (int i = 0; i < out->object_count; i++)
            if (out->objects[i].type == OBJ_ARMATURE && out->objects[i].armature == legacy[k].arm) {
                legacy_to_action(out, i, legacy[k].bone, legacy[k].keys, legacy[k].count);
                break;
            }
    // v14: the rig block (custom properties, drivers, object constraints, the constraints' spaces), when present.
    if (version >= 14) {
        long at = ftell(f);
        if (read_line(f, &line, &cap) && strncmp(line, "rig ", 4) == 0) {
            if (!load_rig(f, &line, &cap, out, arm_of, arm_count)) FAIL(TR("Dados de rig inválidos."));
        } else {
            fseek(f, at, SEEK_SET);
        }
    }
    // v19: the image list, when present; older files (and images only nodes name) get it from the nodes.
    if (version >= 19 && read_optional_line(f, &line, &cap, "images")) {
        int count = 0;
        if (sscanf(line, "images %d", &count) != 1 || !load_images(f, &line, &cap, out, count, version))
            FAIL(TR("Lista de imagens inválida."));
    }
    // v36: particles, when present
    if (read_optional_line(f, &line, &cap, "particles") && !load_particles(f, &line, &cap, out))
        FAIL(TR("Partículas inválidas."));
    // v40: collections, when present; older files: every object in "Collection" (the Outliner of before)
    if (read_optional_line(f, &line, &cap, "collections")) {
        if (!load_collections(f, &line, &cap, out, hair_of, hair_count)) FAIL(TR("Coleções inválidas."));
    } else {
        colls_free(&out->colls);
        scene_colls_default(out);
    }
    // v42: rigid body world and constraints
    if (read_optional_line(f, &line, &cap, "rigidworld") && !load_rigid(f, &line, &cap, out)) FAIL(TR("Corpos rígidos inválidos."));
    // v56: light groups, the mixer and the lights' files
    if (read_optional_line(f, &line, &cap, "lighting") && !load_lighting(f, &line, &cap, out)) FAIL(TR("Iluminação inválida."));
    scene_colls_update(out);
    // v39: texturing, when present (texio.c; its binary file next to this one)
    if (read_optional_line(f, &line, &cap, "texpaint") && !texio_load(f, &line, &cap, out, path, NULL, 0))
        FAIL(TR("Texturização inválida."));
    // v43: destruction, when present (destruction.c)
    if (read_optional_line(f, &line, &cap, "destruction") && !destruction_load(f, &line, &cap, out))
        FAIL(TR("Destruição inválida."));
    if (read_optional_line(f, &line, &cap, "foliage") && !foliage_load(f, &line, &cap, out)) FAIL(TR("Vegetação inválida."));
    // v57: the compositing tree, when present
    if (read_optional_line(f, &line, &cap, "compositing")) {
        int use = 1, has = 0;
        if (sscanf(line, "compositing %d %d", &use, &has) != 2) FAIL(TR("Composição inválida."));
        out->use_compositing = use != 0;
        if (has) {
            out->comp_tree = malloc(sizeof *out->comp_tree);
            if (!out->comp_tree) FAIL(TR("Memória insuficiente."));
            if (!load_tree(f, version, &line, &cap, out->comp_tree, "Compositing", err, err_cap)) goto done;
        }
    }
    // v64: the sequencer (sounds and strips) and the movie's audio settings
    if (read_optional_line(f, &line, &cap, "sequencer") && !seq_load_tlend(f, &line, &cap, out, path)) FAIL(TR("Sequenciador inválido."));
    if (read_optional_line(f, &line, &cap, "outaudio")) seq_parse_output_audio(line, &out->render.out);
    // v76: the simulation nodes, when present
    if (read_optional_line(f, &line, &cap, "simnodes")) {
        out->sim_tree = malloc(sizeof *out->sim_tree);
        if (!out->sim_tree) FAIL(TR("Memória insuficiente."));
        if (!load_tree(f, version, &line, &cap, out->sim_tree, "Simulation", err, err_cap)) goto done;
    }
    // v79: the pipeline (linked files, the linked objects and their overrides); the libraries are read after the file
    if (read_optional_line(f, &line, &cap, "pipeline") && !pipeline_load_tlend(f, &line, &cap, out, path)) FAIL(TR("Pipeline inválido."));
    // v80: the movie clips with their tracking, and the render layers
    if (read_optional_line(f, &line, &cap, "tracking") && !tracking_load_tlend(f, &line, &cap, out, path))
        FAIL(TR("Dados de tracking inválidos."));
    if (read_optional_line(f, &line, &cap, "viewlayers") && !viewlayers_load_tlend(f, &line, &cap, out))
        FAIL(TR("Camadas de render inválidas."));
    // v81: the rotoscoping masks, and their automatic mattes from the sidecar
    if (read_optional_line(f, &line, &cap, "masks")) {
        if (!scene_masks(out) || !mask_load_tlend(f, &line, &cap, out->masks)) FAIL(TR("Máscaras inválidas."));
        mask_load_mattes(out->masks, path);
    }
    // v86: the crowd nodes, when present
    if (read_optional_line(f, &line, &cap, "crowdnodes")) {
        out->crowd_tree = malloc(sizeof *out->crowd_tree);
        if (!out->crowd_tree) FAIL(TR("Memória insuficiente."));
        if (!load_tree(f, version, &line, &cap, out->crowd_tree, "Crowd", err, err_cap)) goto done;
    }
    // v92: the NLA tracks and strips, when present
    if (read_optional_line(f, &line, &cap, "nla") && !load_nla(f, &line, &cap, out, act_of, nact)) FAIL(TR("NLA inválido."));
    // optional (written only when on): the colliders as signed distance grids made on the GPU (sim_sdf.h, S2)
    if (read_optional_line(f, &line, &cap, "simgpucol")) out->sim_gpu_colliders = atoi(line + 9) != 0;
    // The optional blocks of the end (see the writer)
    while (read_optional_line(f, &line, &cap, "meshskin")) { // I19
        int k = atoi(line + 8);
        if (k < 0 || k >= mesh_count || !read_line(f, &line, &cap) || strncmp(line, "skin ", 5) != 0 ||
            !load_skin(f, &line, &cap, &out->meshes[slot_of[k]]))
            FAIL(TR("Camadas de pesos inválidas na malha %d."), k);
    }
    if (read_optional_line(f, &line, &cap, "poseinterps") && !load_pose_interps(f, &line, &cap, out)) FAIL(TR("Pose Interpolators inválidos.")); // I22
    if (read_optional_line(f, &line, &cap, "shots") && !load_shots(f, &line, &cap, out)) FAIL(TR("Shots inválidos.")); // P4
    if (read_optional_line(f, &line, &cap, "takes") && !load_takes(f, &line, &cap, out)) FAIL(TR("Takes inválidos.")); // I37
    while (read_optional_line(f, &line, &cap, "curvetext")) { // I28
        int k = atoi(line + 9);
        TextData td;
        TextLineCtx tc = { f, &line, &cap };
        if (k < 0 || k >= curve_count || !curve_of || curve_of[k] < 0 || !read_line(f, &line, &cap) || !text3d_read(&td, line, text_next_line, &tc))
            FAIL(TR("Texto 3D inválido."));
        Curve* cu = &out->curves[curve_of[k]];
        free(cu->text);
        cu->text = malloc(sizeof *cu->text);
        if (!cu->text) FAIL(TR("Memória insuficiente."));
        *cu->text = td; // the splines came with the curve: nothing is rebuilt (the font may not be on this machine)
    }
    if (read_optional_line(f, &line, &cap, "objpivots") && !load_pivots(f, &line, &cap, out)) FAIL(TR("Pivôs inválidos.")); // MI31
    if (read_optional_line(f, &line, &cap, "meshhist") && !load_history(f, &line, &cap, out, slot_of, mesh_count))
        FAIL(TR("Histórico de construção inválido.")); // MI29
    if (read_optional_line(f, &line, &cap, "usdlink")) { // P6
        TextLineCtx tc = { f, &line, &cap };
        usd_link_free(out->usd_link);
        out->usd_link = usd_link_read(line, text_next_line, &tc);
        if (!out->usd_link) FAIL(TR("Vínculo com o arquivo USD inválido."));
    }
    while (read_optional_line(f, &line, &cap, "geogroup")) { // M2a: a geometry node group
        char gname[GEO_GROUP_NAME_LEN];
        snprintf(gname, sizeof gname, "%s", line[8] == ' ' ? line + 9 : "");
        NodeTree* gt = malloc(sizeof *gt);
        if (!gt) FAIL(TR("Memória insuficiente."));
        s_geo_tree_loading = true;
        bool tok = load_tree(f, version, &line, &cap, gt, gname, err, err_cap);
        s_geo_tree_loading = false;
        if (!tok || !geogroup_append_loaded(out, gname, gt)) {
            free(gt);
            if (tok) FAIL(TR("Memória insuficiente."));
            goto done;
        }
    }
    while (read_optional_line(f, &line, &cap, "geobake")) { // M2b: a baked geometry of a Geometry Nodes modifier
        int id = atoi(line + 7);
        TextLineCtx tc = { f, &line, &cap };
        Geometry* g = id > 0 ? geometry_read(text_next_line, &tc) : NULL;
        bool stored = g && geobake_store(out, g, id) == id;
        geometry_unref(g);
        if (!stored) FAIL(TR("Geometria assada inválida."));
    }
    while (read_optional_line(f, &line, &cap, "texgraph")) { // I33: a texture graph
        int size = 1024, seed = 0, fmt = 0, at = 0;
        char gname[TEXG_NAME_LEN] = "";
        if (sscanf(line + 8, " %d %d %d %n", &size, &seed, &fmt, &at) >= 3 && at > 0) snprintf(gname, sizeof gname, "%s", line + 8 + at);
        NodeTree* gt = malloc(sizeof *gt);
        if (!gt) FAIL(TR("Memória insuficiente."));
        bool tok = load_tree(f, version, &line, &cap, gt, gname, err, err_cap);
        if (!tok || !texgraph_append_loaded(out, gname, size, seed, fmt, gt)) {
            free(gt);
            if (tok) FAIL(TR("Memória insuficiente."));
            goto done;
        }
        if (read_optional_line(f, &line, &cap, "texgraphv")) // the live images' viewport size
            out->tex_graphs->items[out->tex_graphs->count - 1].view_size = atoi(line + 9);
    }
    if (read_optional_line(f, &line, &cap, "modsel") && !load_modsel(f, &line, &cap, out))
        FAIL(TR("Seleção ou instância de modificador inválida.")); // I26
    while (read_optional_line(f, &line, &cap, "slayers")) // I30
        if (!load_slayers(f, &line, &cap, out, slot_of, mesh_count)) FAIL(TR("Camadas de escultura inválidas."));
    if (read_optional_line(f, &line, &cap, "polypaint")) { // I31: the Paint brush's color
        float c[3];
        SculptSettings* ss = sculpt_settings_get(out);
        if (ss && sscanf(line, "polypaint %f %f %f", &c[0], &c[1], &c[2]) == 3) memcpy(ss->paint_color, c, sizeof c);
    }
    if (read_optional_line(f, &line, &cap, "drawover")) { // AN-D: the 2D drawings over the view
        TextLineCtx tc = { f, &line, &cap };
        Drawover* d = malloc(sizeof *d);
        if (!d) FAIL(TR("Memória insuficiente."));
        char first[160];
        snprintf(first, sizeof first, "%s", line);
        if (!drawover_read(d, first, text_next_line, &tc)) {
            free(d);
            FAIL(TR("Desenhos 2D inválidos."));
        }
        drawover_free(out->drawover);
        free(out->drawover);
        out->drawover = d;
    }
    if (read_optional_line(f, &line, &cap, "sceneembeds") && !load_embeds(f, &line, &cap, out)) // v97
        FAIL(TR("Cenas incorporadas inválidas."));
    if (read_optional_line(f, &line, &cap, "mocaptakes")) { // v98 (MC1): the mocap takes (mocap_take.h)
        int mt_active = 0, mt_count = mocap_refs_parse_header(line, &mt_active);
        if (mt_count < 0) FAIL(TR("Lista de takes de mocap inválida."));
        for (int i = 0; i < mt_count; i++)
            if (!read_optional_line(f, &line, &cap, "mocaptake") || !mocap_refs_parse_line(&out->mocap_takes, line, path))
                FAIL(TR("Lista de takes de mocap inválida."));
        if (out->mocap_takes)
            out->mocap_takes->active = mt_active >= 0 && mt_active < out->mocap_takes->count ? mt_active : 0;
    }
    imagelib_sync(out);
    // Relations: a bone parent needs an armature, the modifier an armature object; cycles are cut on evaluation.
    for (int i = 0; i < out->object_count; i++) {
        Object* o = &out->objects[i];
        if (o->parent >= 0 && o->parent_type == PARENT_BONE && out->objects[o->parent].type != OBJ_ARMATURE)
            o->parent_type = PARENT_OBJECT;
        if (o->deform_armature >= 0 && out->objects[o->deform_armature].type != OBJ_ARMATURE) o->deform_armature = -1;
    }
    if (version >= 4) anim_evaluate_scene(out, (float)out->frame_current);
    out->active = active >= 0 && active < out->object_count ? active : -1;
    free(curve_of);
    curve_of = NULL;
    for (int i = 0; i < out->curve_cap; i++)
        if (out->curves[i].used && out->curves[i].refcount <= 0) curve_free(&out->curves[i]);
    for (int i = 0; i < out->hair_cap; i++)
        if (out->hairs[i].used && out->hairs[i].refcount <= 0) hair_free(&out->hairs[i]);
    // Meshes and armatures no object uses are dropped.
    for (int i = 0; i < out->mesh_cap; i++)
        if (out->meshes[i].used && out->meshes[i].refcount <= 0) mesh_free(&out->meshes[i]);
    for (int i = 0; i < out->armature_cap; i++)
        if (out->armatures[i].used && out->armatures[i].refcount <= 0) armature_free(&out->armatures[i]);
    scene_update_curves(out); // the curve objects' evaluated meshes (not in the file)
    scene_update_world(out);
    // the scene's end (what this version does not read before it is skipped): the file's other scenes may follow (v97)
    while (read_line(f, &line, &cap))
        if (strcmp(line, "end") == 0) break;
    ok = true;

#undef FAIL
done:
    free(line);
    free(hair_of);
    free(vol_of);
    free(gp_of);
    free(slot_of);
    free(arm_of);
    free(act_of);
    free(graph_of);
    for (int k = 0; k < legacy_count; k++) free(legacy[k].keys);
    free(legacy);
    if (!ok) scene_clear(out);
    return ok;
}

// v97: the other scenes after the live scene's "end": the slots, then each parked scene's whole .tlend. A file
// without them (one scene, an older version) ends at "end".
static bool load_scene_set(FILE* f, Scene* out, const char* path, char* err, size_t err_cap) {
    char* line = NULL;
    size_t cap = 0;
    bool ok = true;
    if (!read_optional_line(f, &line, &cap, "tlscenes")) {
        free(line);
        return true;
    }
    int count = 0, active = 0;
    unsigned next_uid = 1;
    if (sscanf(line, "tlscenes %d %d %u", &count, &active, &next_uid) != 3 || count < 1 || count > TL_MAX_SCENES || active < 0 ||
        active >= count) {
        free(line);
        set_err(err, err_cap, TR("Lista de cenas inválida."));
        return false;
    }
    SceneSet* set = scene_set_ensure(out);
    if (!set) {
        free(line);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    set->count = 0;
    for (int i = 0; ok && i < count; i++) {
        unsigned uid = 0, share = 0;
        int at = 0;
        if (!read_line(f, &line, &cap) || sscanf(line, "tlslot %u %u %n", &uid, &share, &at) < 2 || !at) {
            ok = false;
            break;
        }
        if (set->count >= set->cap) {
            int nc = set->cap ? set->cap * 2 : 4;
            SceneSlot* ns = realloc(set->slots, sizeof *ns * (size_t)nc);
            if (!ns) {
                ok = false;
                break;
            }
            memset(ns + set->cap, 0, sizeof *ns * (size_t)(nc - set->cap));
            set->slots = ns;
            set->cap = nc;
        }
        SceneSlot* sl = &set->slots[set->count++];
        memset(sl, 0, sizeof *sl);
        sl->uid = uid;
        sl->share = share;
        snprintf(sl->name, sizeof sl->name, "%s", line + at);
    }
    set->active = active < set->count ? active : 0;
    set->next_uid = next_uid;
    for (int i = 0; i < set->count; i++)
        if (set->slots[i].uid >= set->next_uid) set->next_uid = set->slots[i].uid + 1;
    while (ok && read_optional_line(f, &line, &cap, "tlscene")) {
        unsigned uid = (unsigned)strtoul(line + 8, NULL, 10);
        int k = scene_set_find_uid(set, uid);
        Scene* p = malloc(sizeof *p);
        char sub[1200];
        snprintf(sub, sizeof sub, "%s.scene%u", path, uid);
        if (!p || k < 0 || k == set->active || set->slots[k].parked || !load_doc(f, p, NULL, sub, err, err_cap)) {
            free(p);
            ok = false;
            break;
        }
        scene_runtime_drop(p); // parked: nothing of it runs
        set->slots[k].parked = p;
    }
    if (ok && !read_optional_line(f, &line, &cap, "tlscenes_end")) ok = false;
    // every slot but the live one has its parked data (a Linked Copy at least its settings)
    for (int i = 0; ok && i < set->count; i++)
        if (i != set->active && !set->slots[i].parked) {
            Scene* p = malloc(sizeof *p);
            if (!p) ok = false;
            else {
                scene_init_empty(p);
                set->slots[i].parked = p;
            }
        }
    free(line);
    if (!ok && (!err || !err[0])) set_err(err, err_cap, TR("Lista de cenas inválida."));
    return ok;
}
