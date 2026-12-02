# Tlender Mobile 0.24
@date 2026-11-22
@summary Textures, sounds and videos inside the .tlend, relative paths (//) to send the project folder, a smart search when a file is missing, a "Saved" notice on save and Blender 2.79 files.

These are the notes of Tlender Mobile 0.24: the users' suggestions (#159, #160, #165 and #83), the same as the PC's Tlender 0.42.

## Pack the files into the .tlend {#empacotar}
@kind novo
File > External Data > Pack Resources keeps a copy of every texture, sound, video, volume and font the scene uses inside the
.tlend: the file opens on another computer without the folders. Unpack Resources takes them back out with Blender's options
(in the file's folder, in //textures, //sounds, //videos..., or in the original location, creating or overwriting, or just
removing the copy). "Automatically Pack Resources" packs everything on every save. In the Image Editor: Image > Pack.

## Relative paths (//) {#relativos}
@kind novo
Files inside the .tlend's folder are now saved as //folder/file, as in Blender: the whole project folder can be moved or sent
and everything still finds its textures. Files outside the folder keep their full path. File > External Data > Make Paths
Absolute goes back to the old way.

## Smart search for missing files {#procura}
@kind novo
When you open a scene and a texture, sound or video is not on this computer, the External Data window opens and searches by
itself: by content (it finds the file even renamed, by the signature the .tlend records), by the project's folders (the
folder moved to another drive), by name, by another extension (a .png that became a .jpg) and by similar names ("Pele Final"
and "pele_final (2)"). The ones found for certain come checked; "Use the found ones" replaces them all at once (and can be
undone). Also in File > External Data > Find Missing Files, with "Search Another Folder".

## "Saved" notice {#salvo}
@kind melhoria
On save (Ctrl+S or the button) a "Saved: file.tlend" notice with a check mark shows at the bottom of the window (red when the file could not be
saved).

## Blender 2.79 files {#blender-279}
@kind novo
.blend files from Blender 2.79 open: layers and groups become collections, Blender Internal materials become approximate
Principled ones (specular, hardness, mirror, glass, alpha, emission and textures) and lights come with the right strength.
Files from Blender 2.80 to 3.6 were checked against those Blenders; area lights of files older than 4.0 now have the strength
Blender 4 gives them.

## Files saved with this version {#formato}
@kind melhoria
.tlend files saved with Mobile 0.24 (and the PC's 0.42) do not open in earlier Tlender versions (the format gained relative paths and packed files).
Older files still open.
