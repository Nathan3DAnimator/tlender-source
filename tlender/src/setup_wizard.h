// The quick setup (plan item MI47): "which program do you come from?" at the first opening and in Help > Quick
// Setup, then a tour of five steps. Picking a program turns its interface profile on; skipping leaves Tlender as it
// is (the Blender profile on a fresh install). Pure data (no ImGui); ui_setup.c draws the window.
#pragma once
#include <stdbool.h>

#define SETUP_TOUR_STEPS 5
typedef enum SetupStage { SETUP_CLOSED = 0, SETUP_CHOOSE, SETUP_TOUR } SetupStage;
typedef struct SetupWizard {
    int stage;   // SetupStage
    int program; // the program picked (index in the list), -1
    int step;    // of the tour, 0 .. SETUP_TOUR_STEPS - 1
} SetupWizard;

// The programs offered, each with the interface preset it turns on (UiPreset, interface_preset.h). The last one is
// "none: this is my first 3D program" (Tlender's own interface).
int setup_program_count(void);
const char* setup_program_name(int program); // msgid
int setup_program_preset(int program);
int setup_program_of_preset(int preset);     // the row to start on for the profile in use

// The window opens by itself only on a fresh install (no version ever ran) that didn't see it yet.
bool setup_first_run(const char* last_version, bool setup_done);
void setup_open(SetupWizard* w, int preset_now);
// The program is picked: the tour begins. Returns the preset to switch to.
int setup_choose(SetupWizard* w, int program);
void setup_skip(SetupWizard* w); // closes; nothing changes
// The tour: next past the last step closes (false: closed); back stops at the first step.
bool setup_next(SetupWizard* w);
bool setup_back(SetupWizard* w);
const char* setup_step_title(int step); // msgid
