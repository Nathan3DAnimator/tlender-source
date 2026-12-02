// DLSS in the Real-Time engine: see dlss_rt.h.
#include "dlss_rt.h"
#include "platform.h"
#include "rt_engine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct DlssRt {
    DlssMode mode;
    DlssQuality quality;
    DlssFeature* feat;
    int in_w, in_h, out_w, out_h;
    bool failed; // NGX refused the feature or an evaluation: TSR until the size changes
    int evaluations;
    double last_t; // the previous evaluation (its frame time goes to DLSS)
    char error[160];
};

int dlss_rt_evaluations(const DlssRt* d) { return d ? d->evaluations : 0; }

bool dlss_rt_engine_hook(void* user, const RtUpscaleInputs* in) {
    DlssRtFrame f;
    memset(&f, 0, sizeof f);
    f.cmd = in->cmd;
    // the resources at their real size, the render subrect iw x ih (declaring the bigger images as iw x ih gave a black
    // output)
    int w = in->img_w > 0 ? in->img_w : in->iw, h = in->img_h > 0 ? in->img_h : in->ih;
    f.color = (DlssImage){ in->color, in->color_view, VK_FORMAT_R16G16B16A16_SFLOAT, w, h };
    f.depth = (DlssImage){ in->depth, in->depth_view, VK_FORMAT_R32_SFLOAT, w, h };
    f.hw_depth = (DlssImage){ in->hw_depth, in->hw_depth_view, VK_FORMAT_D32_SFLOAT, w, h };
    f.motion = (DlssImage){ in->motion, in->motion_view, VK_FORMAT_R32G32B32A32_SFLOAT, w, h };
    f.diffuse = (DlssImage){ in->albedo, in->albedo_view, VK_FORMAT_R16G16B16A16_SFLOAT, w, h };
    f.specular = (DlssImage){ in->albedo_spec, in->albedo_spec_view, VK_FORMAT_R16G16B16A16_SFLOAT, w, h };
    f.normal = (DlssImage){ in->normal, in->normal_view, VK_FORMAT_R16G16B16A16_SFLOAT, w, h };
    if (in->hit_diffuse) f.hit_diffuse = (DlssImage){ in->hit_diffuse, in->hit_diffuse_view, VK_FORMAT_R16G16B16A16_SFLOAT, w, h };
    if (in->hit_specular) f.hit_specular = (DlssImage){ in->hit_specular, in->hit_specular_view, VK_FORMAT_R16G16B16A16_SFLOAT, w, h };
    f.output = (DlssImage){ in->output, in->output_view, VK_FORMAT_R16G16B16A16_SFLOAT, in->ow, in->oh };
    f.iw = in->iw, f.ih = in->ih, f.ow = in->ow, f.oh = in->oh;
    f.jitter_x = in->jitter_x, f.jitter_y = in->jitter_y;
    memcpy(f.world_to_view, in->world_to_view, sizeof f.world_to_view);
    memcpy(f.view_to_clip, in->view_to_clip, sizeof f.view_to_clip);
    f.reset = in->reset;
    return dlss_rt_upscale((DlssRt*)user, &f);
}

DlssRt* dlss_rt_create(DlssMode mode, DlssQuality q) {
    DlssRt* d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->mode = mode;
    d->quality = q;
    return d;
}

DlssMode dlss_rt_mode(const DlssRt* d) { return d ? d->mode : DLSS_MODE_SR; }
const char* dlss_rt_error(const DlssRt* d) { return d ? d->error : ""; }

void dlss_rt_free(DlssRt* d, VkDevice device) {
    if (!d) return;
    if (d->feat) {
        if (device) vkDeviceWaitIdle(device);
        dlss_feature_free(d->feat);
    }
    free(d);
}

void dlss_rt_matrices(const float gl_wv[16], const float vk_vc[16], float wv[16], float vc[16]) {
    memcpy(wv, gl_wv, sizeof(float) * 16);
    for (int c = 0; c < 4; c++) wv[c * 4 + 2] = -wv[c * 4 + 2]; // -Z forward -> +Z forward (the third row)
    float fx = fabsf(vk_vc[0]), fy = fabsf(vk_vc[5]), n = 0.01f, fa = 10000.0f;
    memset(vc, 0, sizeof(float) * 16);
    vc[0] = fx;
    vc[5] = fy;
    if (vk_vc[11] == 0.0f) { // orthographic
        vc[10] = 1.0f / (fa - n);
        vc[14] = -n / (fa - n);
        vc[15] = 1.0f;
    } else {
        vc[10] = fa / (fa - n);
        vc[11] = 1.0f;
        vc[14] = -n * fa / (fa - n);
    }
}

bool dlss_rt_upscale(DlssRt* d, const DlssRtFrame* f) {
    if (!d || !f || !f->cmd || f->iw < 1 || f->ih < 1 || f->ow < 1 || f->oh < 1) return false;
    if (!dlss_available(d->mode)) {
        snprintf(d->error, sizeof d->error, "%s", dlss_status());
        return false;
    }
    if (!d->feat || d->in_w != f->iw || d->in_h != f->ih || d->out_w != f->ow || d->out_h != f->oh) {
        if (d->feat) { // the engine waits for its frames before a size change; the old feature is not in flight
            dlss_feature_free(d->feat);
            d->feat = NULL;
        }
        d->in_w = f->iw;
        d->in_h = f->ih;
        d->out_w = f->ow;
        d->out_h = f->oh;
        d->failed = false;
        unsigned flags = DLSS_FLAG_HDR | DLSS_FLAG_MV_LOW_RES | (d->mode == DLSS_MODE_SR ? DLSS_FLAG_DEPTH_INVERTED | DLSS_FLAG_AUTO_EXPOSURE : 0);
        d->feat = dlss_feature_create(f->cmd, d->mode, d->quality, f->iw, f->ih, f->ow, f->oh, flags);
        if (!d->feat) {
            d->failed = true;
            snprintf(d->error, sizeof d->error, "%s", dlss_status());
        } else {
            d->error[0] = 0;
        }
        return false; // the creation runs in this command buffer; the next frame evaluates
    }
    if (d->failed) return false;
    DlssEval e;
    memset(&e, 0, sizeof e);
    e.color = f->color;
    e.output = f->output;
    e.depth = d->mode == DLSS_MODE_RR ? f->depth : f->hw_depth;
    e.motion = f->motion;
    e.diffuse_albedo = f->diffuse;
    e.specular_albedo = f->specular;
    e.normal_roughness = f->normal;
    e.diffuse_hit = f->hit_diffuse;
    e.specular_hit = f->hit_specular;
    // the engine's motion is UV now - UV before; DLSS wants the render-size pixels to the previous position
    e.mv_scale_x = -(float)f->iw;
    e.mv_scale_y = -(float)f->ih;
    e.jitter_x = f->jitter_x;
    e.jitter_y = f->jitter_y;
    e.pre_exposure = 1.0f;
    double now = tl_time_seconds();
    float dt = d->last_t > 0.0 ? (float)((now - d->last_t) * 1000.0) : 16.7f;
    d->last_t = now;
    e.frame_ms = f->frame_ms > 0.0f ? f->frame_ms : dt < 1.0f ? 1.0f : dt > 200.0f ? 200.0f : dt;
    e.reset = f->reset;
    dlss_rt_matrices(f->world_to_view, f->view_to_clip, e.world_to_view, e.view_to_clip);
    if (!dlss_evaluate(f->cmd, d->feat, &e)) {
        d->failed = true;
        snprintf(d->error, sizeof d->error, "%s", dlss_status());
        return false;
    }
    d->error[0] = 0;
    d->evaluations++;
    return true;
}
