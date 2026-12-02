// Tlender without a window (plan items I48 and S6): rendering, baking the simulations, a queue that picks up where it
// stopped, and exporting, from the command line.
//
//   tlender.exe --render cena.tlend                       the scene's current frame, into its output path
//   tlender.exe --render cena.tlend --frames 1-48         a range (--frame 12: one; --anim: the scene's range)
//       --output "//saida/plano_####"   the output path, as the Output panel takes it (// = beside the .tlend)
//       --samples 64  --percent 50      instead of the scene's
//       --device cpu|gpu                instead of the scene's (the Real-Time engine is always on the GPU)
//       --overwrite | --keep            render or skip the frames whose file exists (default: the scene's setting)
//       --shots                         the scene's shots (shots.h, P4), one after the other: each shot's frames, filmed by
//                                       its camera, into <output folder>/<shot>/<shot>_####
//       --take "Noite"                  the scene with this take applied (takes.h, I37: its camera, materials, visibility)
//       --takes                         every enabled take, one after the other, each into <output folder>/<take>/<take>_####
//                                       (with --shots: a shot that names a take is rendered with it)
//       --accum 8                       8 sub-frames per frame, spread over the shutter and averaged (motion blur and
//                                       temporal anti-aliasing by accumulation; each sub-frame is a whole render)
//       --video "//episodio.mp4"        when every frame is done, they are joined into a movie (.mp4 H.264, .avi Motion
//                                       JPEG), the shots in the order of the cut
//   tlender.exe --bake cena.tlend                         the bake of every simulation that writes a .tlsim
//       --sim CLOTH   --name "Pano > Cloth"   only the simulations of this type / with this name
//       --free                          removes the bakes instead (and what an interrupted one left)
//   tlender.exe --queue fila.txt        one command per line (--render or --bake, with the options above). The rendered
//                                       frames are written to fila.txt.feito as it goes and each simulated frame goes
//                                       into its .tlsim, so an interrupted queue continues from where it stopped
//   tlender.exe --export cena.tlend saida.glb             .glb .gltf .fbx .obj .ply .stl .usd .usda .usdc .abc
//   tlender.exe --python script.py [cena.tlend]           a Python script (script.h) on that file, or on the startup
//                                       scene; it saves and renders with the operators (file.save, render.image)
//   --log arquivo.txt                   the progress lines also go to a file
// Exit code: 0 done, 1 something failed, 2 the command line is wrong, 3 stopped before the end.
//
// Pure of the window: no GLFW, no ImGui. The tests call the same functions.
#pragma once
#include <stdbool.h>
#include <stddef.h>

enum { CLI_OK = 0, CLI_FAILED = 1, CLI_USAGE = 2, CLI_STOPPED = 3 };

typedef struct CliJob {
    char scene[1024];
    bool frames_given;     // --frame / --frames / --anim (else the scene's current frame)
    bool anim;             // the scene's own range
    int frame_start, frame_end;
    char output[1024];     // "" = the scene's
    int samples, percent;  // 0 = the scene's
    int device;            // -1 the scene's, 0 CPU, 1 GPU
    int overwrite;         // -1 the scene's, 0 keep existing files, 1 render them again
    bool shots;            // --shots: every enabled shot of the scene, each into its folder
    char take[64];         // --take: the take applied before rendering ("" = none)
    char scene_name[64];   // --scene: the file's scene to render (scene_set.h; "" = the one saved as shown)
    char view_layer[64];   // --view-layer: the view layer to render (render_layers.h; "" = the active one)
    bool takes;            // --takes: every enabled take, each into its folder
    int accum;             // --accum: sub-frames per frame (0 or 1: none)
    char video[1024];      // --video: the movie made of the frames at the end ("" = none)
    bool bake;             // --bake: the scene's simulations instead of a render
    bool bake_free;        // --free
    char sim[16];          // --sim: a simulation type id ("" = every type that writes a .tlsim)
    char name[128];        // --name: an instance ("" = all)
} CliJob;

typedef struct CliStats {
    int rendered;   // frames rendered and written in this run
    int skipped;    // frames that were already done
    int failed;
    bool stopped;   // the stop request (cli_stop_after) ended it
    int baked;      // --bake: frames simulated in this run
    int resumed;    // --bake: simulated frames an earlier run left on disk, not simulated again
    int bakes_done; // --bake: simulations whose bake is whole now
    int shots;      // --shots: shots whose frames are all done now
    int takes;      // --takes: takes whose frames are all done now
    int video_frames; // --video: frames written into the movie
} CliStats;

// True when the command line asks for windowless work (--render, --bake, --queue, --export, --python, --help).
bool cli_wanted(int argc, char** argv);
int cli_main(int argc, char** argv);

// The pieces (for the tests and cli_main).
void cli_job_default(CliJob* j);
// "--render a.tlend --frames 1-3 ..." (argv without the program's name) into a job. False and why.
bool cli_job_parse(int argc, char** argv, CliJob* j, char* err, size_t cap);
// A line of a queue file split as a command line (quotes keep spaces). Returns the count; argv points into buf.
int cli_split_line(char* buf, char** argv, int cap);
// Renders the job's frames. done_path: the queue's record ("" or NULL for a plain --render), key: what names this job
// in it. Returns CLI_*.
int cli_render_job(const CliJob* j, const char* done_path, unsigned key, CliStats* st);
// Bakes the job's simulations a frame at a time into their .tlsim files (sim_bake.h): what an earlier run left is not
// simulated again. Returns CLI_*.
int cli_bake_job(const CliJob* j, CliStats* st);
int cli_queue_run(const char* queue_path, CliStats* st);
int cli_export(const char* scene_path, const char* out_path);
// Runs a Python script without a window; scene_path NULL: the startup scene. CLI_OK / CLI_FAILED (also without Python).
int cli_python(const char* script_path, const char* scene_path);
// Stops after this many more frames, as an interruption would (tests; TLENDER_CLI_STOP_AFTER does the same). < 0: never.
void cli_stop_after(int frames);
void cli_shutdown(void); // the GPU device, when one was made
