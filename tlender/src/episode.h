// The episode panel's data (plan item I49): what an episode's folder of the series holds, read without writing
// anything in it. The folder is <series>/<year>/<number>/ with:
//   NN_Roteiro.docx          the script
//   Shots/Scene_XX.blend     each scene's layout file (.blend1 backups and Base.blend are not scenes)
//   Preview/Scene_XX.mp4     the scene's preview movie (other movies there are listed as the episode's own)
//   Animacao/Scene_XX_vNN.blend and Scene_XX_vNN_playblast_*.mp4   the animation versions and their playblasts
//   Characters/, Maps/, Audios/   counted
// A scene's state is how far it went: layout, preview, animation (its latest version), playblast (of that version).
// Only directory listings are made here: no file of the series is opened, changed or created. The notes the user
// writes about a scene are kept in the program's own settings folder (episode_notes_*), never in the series' folders.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TL_EP_NAME_LEN 64
#define TL_EP_FILE_LEN 260

typedef enum EpisodeState { EP_STATE_NONE = 0, EP_STATE_LAYOUT, EP_STATE_PREVIEW, EP_STATE_ANIMATION, EP_STATE_PLAYBLAST, EP_STATE_COUNT } EpisodeState;
const char* episode_state_label(int state); // msgid ("Layout", "Prévia", "Animação", "Playblast")

typedef struct EpisodeShot {
    char name[TL_EP_NAME_LEN];         // "Scene_01"
    int number;                        // 1
    int state;                         // EpisodeState
    char layout[TL_EP_FILE_LEN];       // file name in Shots/ ("": none)
    char preview[TL_EP_FILE_LEN];      // file name in Preview/
    int anim_version;                  // the latest version in Animacao/ (0: none)
    int anim_versions;                 // how many versions there are
    char anim[TL_EP_FILE_LEN];         // the latest version's file name in Animacao/
    char playblast[TL_EP_FILE_LEN];    // the newest playblast of the latest version, in Animacao/
    int playblast_version;             // the version of the newest playblast of any version (0: none)
    int64_t playblast_mtime;           // that playblast's time
    int64_t mtime;                     // the newest file of the scene (seconds since 1970)
} EpisodeShot;

typedef struct Episode {
    char dir[1024];
    char script[TL_EP_FILE_LEN];       // "05_Roteiro.docx" ("": none)
    EpisodeShot* shots;                // by number
    int count;
    int characters, maps, audios;      // files in those folders (folders inside them are not counted)
    char (*movies)[TL_EP_FILE_LEN];    // the episode's own movies in Preview/ (layout, animation edits)
    int movie_count;
} Episode;

// Reads the episode's folder. False (with the reason, msgid) when the folder cannot be read.
bool episode_scan(const char* dir, Episode* out, char* err, size_t err_cap);
void episode_free(Episode* e);
// The numbered folders of a folder (the years of the series, the episodes of a year), sorted. Returns the count.
int episode_numbered_dirs(const char* dir, int* out, int cap);
// The full path of a file of the episode ("Shots", "Preview" or "Animacao" + the file's name).
void episode_file_path(const Episode* e, const char* folder, const char* file, char* out, size_t cap);

// The user's notes about a scene, in the program's settings folder (notes_dir: that folder; one small text file per
// episode, named by a hash of the episode's path). Loading a scene without a note gives "".
bool episode_note_load(const char* notes_dir, const char* episode_dir, const char* shot, char* out, size_t cap);
bool episode_note_save(const char* notes_dir, const char* episode_dir, const char* shot, const char* text);
