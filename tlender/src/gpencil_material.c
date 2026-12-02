// Grease Pencil materials (gpencil_material.h).
#include "gpencil_material.h"

#include <string.h>

#include "scene.h"

void material_gp_style_default(MaterialGpStyle* st) {
    memset(st, 0, sizeof *st);
    st->show_stroke = true;
    st->show_fill = false;
    st->stroke_mode = GP_STROKE_LINE;
    st->stroke_rgba[3] = 1.0f;
    st->fill_rgba[0] = st->fill_rgba[1] = st->fill_rgba[2] = 0.8f;
    st->fill_rgba[3] = 1.0f;
}

int scene_add_gp_material(Scene* s, const char* base, const float stroke_rgba[4], const float* fill_rgba) {
    int i = scene_add_material(s, base);
    if (i < 0) return -1;
    Material* m = &s->materials[i];
    m->is_gpencil = true;
    material_gp_style_default(&m->gp);
    if (stroke_rgba) memcpy(m->gp.stroke_rgba, stroke_rgba, sizeof m->gp.stroke_rgba);
    if (fill_rgba) {
        memcpy(m->gp.fill_rgba, fill_rgba, sizeof m->gp.fill_rgba);
        m->gp.show_fill = true;
    }
    return i;
}

int scene_find_gp_material(const Scene* s, const char* name) {
    for (int i = 0; i < s->material_count; i++)
        if (s->materials[i].is_gpencil && strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}
