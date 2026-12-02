#include "dof_view.h"

#include <math.h>
#include <string.h>

#include "overlay.h"
#include "render.h"

bool dof_view_params(const Scene* s, const View3D* v, int pw, DofViewParams* out) {
    memset(out, 0, sizeof *out);
    out->camera = -1;
    if (!v->camera_view || pw <= 0) return false;
    bool shows = v->shading == VP_MATERIAL || (v->shading == VP_SOLID && v->shade.dof);
    if (!shows || shading_xray(&v->shade, v->shading, v->xray)) return false;
    int ci = render_find_camera(s);
    if (ci < 0 || ci >= s->object_count) return false;
    const Object* o = &s->objects[ci];
    const CameraSettings* c = &o->cam;
    if (o->type != OBJ_CAMERA || !c->use_dof || c->type == CAM_PANO || !(c->fstop > 0.0f)) return false;
    float focus = scene_camera_focus(s, o);
    if (!(focus > 1e-6f)) focus = 1e-6f;
    // pixels per unit on the image plane: tangent (perspective) or meter (orthographic), along x
    float half = fabsf(v->proj.m[0]) * (float)pw * 0.5f;
    float n = c->fstop;
    if (c->type == CAM_ORTHO) { // lens radius 1 / 2N m: the diameter (1 / N) |d / F - 1| on the image plane
        float k = half / n;
        out->coc0 = -k;
        out->coc_d = k / focus;
    } else { // the thin lens: diameter on the sensor (f^2 / N) (d - F) / (d (F - f)), / f per tangent
        float f = o->cam_lens_mm * 1e-3f;
        float fs = focus > f * 1.0001f ? focus : f * 1.0001f;
        float k = f / n * half / (fs - f);
        out->coc0 = k;
        out->coc_inv = -k * fs;
    }
    out->focus = focus;
    out->blades = c->blades;
    out->rotation = c->blade_rotation;
    out->ratio = c->aperture_ratio > 1e-4f ? c->aperture_ratio : 1.0f;
    out->camera = ci;
    return true;
}

float dof_view_coc(const DofViewParams* p, float d) {
    if (d < 1e-4f) d = 1e-4f;
    return p->coc0 + p->coc_d * d + p->coc_inv / d;
}
