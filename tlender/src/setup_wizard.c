// The quick setup (setup_wizard.h): the list of programs and the steps of the window.
#include "setup_wizard.h"

#include "i18n.h"
#include "interface_preset.h"

static const struct {
    const char* name;
    int preset;
} PROGRAMS[] = {
    { "Blender", UIP_BLENDER },       { "Maya", UIP_MAYA },       { "Unreal Engine", UIP_UNREAL }, { "Cinema 4D", UIP_CINEMA4D },
    { "Houdini", UIP_HOUDINI },       { "Source Filmmaker", UIP_SFM }, { N_("Nenhum: é o meu primeiro programa 3D"), UIP_BLENDER },
};
#define PROGRAM_COUNT ((int)(sizeof PROGRAMS / sizeof PROGRAMS[0]))

int setup_program_count(void) { return PROGRAM_COUNT; }
const char* setup_program_name(int program) { return program >= 0 && program < PROGRAM_COUNT ? PROGRAMS[program].name : ""; }
int setup_program_preset(int program) { return program >= 0 && program < PROGRAM_COUNT ? PROGRAMS[program].preset : UIP_BLENDER; }

int setup_program_of_preset(int preset) {
    for (int i = 0; i < PROGRAM_COUNT; i++)
        if (PROGRAMS[i].preset == preset) return i;
    return 0;
}

bool setup_first_run(const char* last_version, bool setup_done) { return !setup_done && (!last_version || !last_version[0]); }

void setup_open(SetupWizard* w, int preset_now) {
    w->stage = SETUP_CHOOSE;
    w->program = setup_program_of_preset(preset_now);
    w->step = 0;
}

int setup_choose(SetupWizard* w, int program) {
    if (program < 0 || program >= PROGRAM_COUNT) program = 0;
    w->program = program;
    w->stage = SETUP_TOUR;
    w->step = 0;
    return PROGRAMS[program].preset;
}

void setup_skip(SetupWizard* w) { w->stage = SETUP_CLOSED; }

bool setup_next(SetupWizard* w) {
    if (w->stage != SETUP_TOUR) return false;
    if (++w->step >= SETUP_TOUR_STEPS) {
        w->step = 0;
        w->stage = SETUP_CLOSED;
        return false;
    }
    return true;
}

bool setup_back(SetupWizard* w) {
    if (w->stage != SETUP_TOUR || w->step <= 0) return false;
    w->step--;
    return true;
}

const char* setup_step_title(int step) {
    static const char* const titles[SETUP_TOUR_STEPS] = { N_("Olhar em volta"), N_("Selecionar e mover"), N_("Achar um comando"), N_("Os painéis"),
                                                          N_("Mudar depois") };
    return step >= 0 && step < SETUP_TOUR_STEPS ? titles[step] : "";
}
